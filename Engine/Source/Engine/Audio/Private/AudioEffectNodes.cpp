#include "EnginePCH.h"
#include "Engine/Audio/Private/AudioEffectNodes.h"

#include "Engine/Audio/Private/MiniaudioSupport.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <numbers>
#include <span>
#include <string_view>

namespace Engine {

	namespace {

		// A state whose magnitude is below this is a denormal in the making: flushed to 0 (ADR 0076 decision 3B).
		constexpr double DenormalFloor = 1.0e-30;
		// 1 / (2 Q) for Q = 1 / sqrt(2) (a Butterworth section).
		constexpr double HalfSqrt2 = 0.70710678118654752440;
		// verblib's internal wet gain of 1 (its "unity"): verblib_set_wet multiplies its argument by verblib_scalewet.
		constexpr float VerblibUnityWet = 1.0f / verblib_scalewet;

		// The input and output channel counts of every node: the mixing format's.
		constexpr std::array<ma_uint32, 1> StereoBus{ AudioChannelCount };
		constexpr std::array<ma_uint32, 2> StereoBusPair{ AudioChannelCount, AudioChannelCount };

		bool AllFinite(const float* samples, size_t count)
		{
			for (size_t index = 0; index < count; ++index)
			{
				if (!std::isfinite(samples[index]))
					return false;
			}
			return true;
		}

		void Silence(float* samples, uint32_t frames)
		{
			std::fill_n(samples, static_cast<size_t>(frames) * AudioChannelCount, 0.0f);
		}

		// The frames a 1:1 node processes in one call: what it was given and has room for (they are equal unless miniaudio's
		// cache holds a remainder).
		uint32_t TakeFrameCount(ma_uint32* frameCountIn, ma_uint32* frameCountOut)
		{
			const ma_uint32 frames = std::min(*frameCountIn, *frameCountOut);
			*frameCountIn = frames;
			*frameCountOut = frames;
			return frames;
		}

		template<typename TOwner>
		TOwner& GetOwner(ma_node* node)
		{
			// The node's ma_node* (a void*) is its header's ma_node_base, the header's first member (AudioNodeHeader).
			return *static_cast<AudioNodeHeader<TOwner>*>(node)->Owner;
		}

		template<typename TOwner>
		Status InitializeNode(ma_node_graph& graph, const ma_node_vtable& vtable, std::span<const ma_uint32> outputChannels,
			AudioNodeHeader<TOwner>& header, TOwner& owner, std::string_view name)
		{
			header.Owner = &owner;
			ma_node_config config = ma_node_config_init();
			config.vtable = &vtable;
			config.pInputChannels = StereoBus.data();
			config.pOutputChannels = outputChannels.data();
			config.initialState = ma_node_state_started;
			if (const ma_result result = ma_node_init(&graph, &config, nullptr, &header.Base); result != MA_SUCCESS)
				return std::unexpected(MakeMiniaudioError(result, std::format("cannot create the audio {} node", name)));
			return {};
		}

		// Linear interpolation of a reverb's settings, `done` of `total` frames from `from` to `to` (`to` at the end).
		AudioReverbSettings InterpolateReverb(const AudioReverbSettings& from, const AudioReverbSettings& to, uint64_t done, uint64_t total)
		{
			if (done >= total)
				return to;
			const float fraction = static_cast<float>(static_cast<double>(done) / static_cast<double>(total));
			const auto mix = [fraction](float a, float b)
			{
				return a + (b - a) * fraction;
			};
			return AudioReverbSettings{ .RoomSize = mix(from.RoomSize, to.RoomSize),
				.Damping = mix(from.Damping, to.Damping),
				.Width = mix(from.Width, to.Width),
				.Wet = mix(from.Wet, to.Wet) };
		}

	}

	// --- AudioFilterProcessor ------------------------------------------------------------------------------------------

	double AudioFilterProcessor::Section::GetEdge() const
	{
		return m_Kind == Kind::LowPass ? static_cast<double>(MaxAudioFilterHz) : static_cast<double>(MinAudioFilterHz);
	}

	void AudioFilterProcessor::Section::SetCutoff(double cutoff)
	{
		// RBJ's cookbook at Q = 1/sqrt(2), normalized by a0.
		m_Cutoff = cutoff;
		const double omega = 2.0 * std::numbers::pi_v<double> * cutoff / static_cast<double>(AudioSampleRate);
		const SinCosResult<double> sinCos = DetMath::SinCos(omega);
		const double alpha = sinCos.Sin * HalfSqrt2;
		const double a0 = 1.0 + alpha;
		if (m_Kind == Kind::LowPass)
		{
			m_B0 = (1.0 - sinCos.Cos) * 0.5 / a0;
			m_B1 = (1.0 - sinCos.Cos) / a0;
		}
		else
		{
			m_B0 = (1.0 + sinCos.Cos) * 0.5 / a0;
			m_B1 = -(1.0 + sinCos.Cos) / a0;
		}
		m_B2 = m_B0;
		m_A1 = -2.0 * sinCos.Cos / a0;
		m_A2 = (1.0 - alpha) / a0;
	}

	void AudioFilterProcessor::Section::ClearHistory()
	{
		m_Z1 = {};
		m_Z2 = {};
	}

	void AudioFilterProcessor::Section::Activate()
	{
		m_Active = true;
		ClearHistory();
		SetCutoff(GetEdge());
	}

	void AudioFilterProcessor::Section::Deactivate()
	{
		m_Active = false;
		m_Ramping = false;
		m_OffAtEnd = false;
		ClearHistory();
	}

	void AudioFilterProcessor::Section::Set(float cutoff)
	{
		m_Ramping = false;
		m_OffAtEnd = false;
		ClearHistory();
		if (cutoff == 0.0f)
		{
			m_Active = false;
			return;
		}
		m_Active = true;
		SetCutoff(static_cast<double>(cutoff));
	}

	void AudioFilterProcessor::Section::Apply(float target, uint64_t rampFrames)
	{
		if (target == 0.0f)
		{
			if (!m_Active)
				return;
			if (rampFrames == 0)
			{
				Deactivate();
				return;
			}
			m_From = m_Cutoff;
			m_To = GetEdge();
			m_OffAtEnd = true;
		}
		else
		{
			if (!m_Active)
				Activate();
			if (rampFrames == 0)
			{
				m_Ramping = false;
				m_OffAtEnd = false;
				SetCutoff(static_cast<double>(target));
				return;
			}
			m_From = m_Cutoff;
			m_To = static_cast<double>(target);
			m_OffAtEnd = false;
		}
		m_Ramping = true;
		m_RampFrames = rampFrames;
		m_RampDone = 0;
		m_BlockLeft = 0;
	}

	void AudioFilterProcessor::Section::Run(float* samples, uint32_t frames)
	{
		// Transposed direct form II, per channel, in double.
		for (uint32_t frame = 0; frame < frames; ++frame)
		{
			for (uint32_t channel = 0; channel < AudioChannelCount; ++channel)
			{
				float& sample = samples[static_cast<size_t>(frame) * AudioChannelCount + channel];
				const double input = static_cast<double>(sample);
				const double output = m_B0 * input + m_Z1[channel];
				m_Z1[channel] = m_B1 * input - m_A1 * output + m_Z2[channel];
				m_Z2[channel] = m_B2 * input - m_A2 * output;
				sample = static_cast<float>(output);
			}
		}
	}

	void AudioFilterProcessor::Section::Process(float* samples, uint32_t frames)
	{
		uint32_t done = 0;
		while (done < frames && m_Active)
		{
			if (m_Ramping && m_BlockLeft == 0)
			{
				if (m_RampDone >= m_RampFrames)
				{
					m_Ramping = false;
					if (m_OffAtEnd)
					{
						// The rest of the call copies exactly.
						Deactivate();
						break;
					}
				}
				else
				{
					// The next block runs at the cutoff its end reaches on the geometric ramp.
					const uint64_t step = std::min<uint64_t>(AudioEffectBlockFrames, m_RampFrames - m_RampDone);
					m_RampDone += step;
					m_BlockLeft = static_cast<uint32_t>(step);
					const double fraction = static_cast<double>(m_RampDone) / static_cast<double>(m_RampFrames);
					SetCutoff(m_RampDone >= m_RampFrames ? m_To : m_From * DetMath::Pow(m_To / m_From, fraction));
				}
			}
			const uint32_t count = m_Ramping ? std::min(frames - done, m_BlockLeft) : frames - done;
			Run(samples + static_cast<size_t>(done) * AudioChannelCount, count);
			if (m_Ramping)
				m_BlockLeft -= count;
			done += count;
		}
		for (uint32_t channel = 0; channel < AudioChannelCount; ++channel)
		{
			if (std::abs(m_Z1[channel]) < DenormalFloor)
				m_Z1[channel] = 0.0;
			if (std::abs(m_Z2[channel]) < DenormalFloor)
				m_Z2[channel] = 0.0;
		}
	}

	void AudioFilterProcessor::Set(const AudioFilterSettings& settings)
	{
		m_LowPass.Set(settings.LowPass);
		m_HighPass.Set(settings.HighPass);
	}

	void AudioFilterProcessor::Apply(const AudioFilterSettings& target, uint64_t rampFrames)
	{
		m_LowPass.Apply(target.LowPass, rampFrames);
		m_HighPass.Apply(target.HighPass, rampFrames);
	}

	bool AudioFilterProcessor::IsBypassed() const
	{
		return !m_LowPass.IsActive() && !m_HighPass.IsActive();
	}

	bool AudioFilterProcessor::Process(const float* input, float* output, uint32_t frames)
	{
		const size_t samples = static_cast<size_t>(frames) * AudioChannelCount;
		if (output != input)
			std::memcpy(output, input, samples * sizeof(float));
		if (IsBypassed())
			return true;
		m_LowPass.Process(output, frames);
		m_HighPass.Process(output, frames);
		if (AllFinite(output, samples))
			return true;
		m_LowPass.ClearHistory();
		m_HighPass.ClearHistory();
		Silence(output, frames);
		return false;
	}

	// --- AudioFilterNode -----------------------------------------------------------------------------------------------

	AudioFilterNode::~AudioFilterNode()
	{
		if (m_Initialized)
			ma_node_uninit(&m_Header.Base, nullptr);
	}

	Result<Scope<AudioFilterNode>> AudioFilterNode::Create(ma_node_graph& graph, const AudioFilterSettings& settings, std::atomic<uint64_t>& resets)
	{
		static constexpr ma_node_vtable VTable{ &AudioFilterNode::OnProcess, nullptr, 1, 1, 0 };
		Scope<AudioFilterNode> node = CreateScope<AudioFilterNode>();
		node->m_Resets = &resets;
		node->m_Wanted.Target = settings;
		node->m_Filter.Set(settings);
		ENGINE_TRY(InitializeNode<AudioFilterNode>(graph, VTable, StereoBus, node->m_Header, *node, "filter"));
		node->m_Initialized = true;
		return node;
	}

	void AudioFilterNode::Request(const AudioFilterSettings& settings, uint64_t rampFrames)
	{
		if (settings == m_Wanted.Target)
			return;
		m_Wanted.Target = settings;
		m_Wanted.RampFrames = rampFrames;
		m_Pending = true;
	}

	void AudioFilterNode::Reset(const AudioFilterSettings& settings)
	{
		m_Wanted.Target = settings;
		m_Wanted.RampFrames = 0;
		++m_Wanted.ResetGeneration;
		m_Pending = true;
	}

	void AudioFilterNode::Flush()
	{
		if (!m_Pending)
			return;
		m_Pending = false;
		m_Mailbox.Publish(m_Wanted);
	}

	void AudioFilterNode::OnProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut)
	{
		AudioFilterNode& self = GetOwner<AudioFilterNode>(node);
		const uint32_t frames = TakeFrameCount(frameCountIn, frameCountOut);
		AudioFilterCommand command;
		if (self.m_Mailbox.Take(command))
		{
			if (command.ResetGeneration != self.m_AppliedReset)
			{
				self.m_AppliedReset = command.ResetGeneration;
				self.m_Filter.Set(command.Target);
			}
			else
			{
				self.m_Filter.Apply(command.Target, command.RampFrames);
			}
		}
		if (!self.m_Filter.Process(framesIn[0], framesOut[0], frames))
			self.m_Resets->fetch_add(1, std::memory_order_relaxed);
	}

	// --- AudioVoiceNode ------------------------------------------------------------------------------------------------

	AudioVoiceNode::~AudioVoiceNode()
	{
		if (m_Initialized)
			ma_node_uninit(&m_Header.Base, nullptr);
	}

	Result<Scope<AudioVoiceNode>> AudioVoiceNode::Create(ma_node_graph& graph, const AudioFilterSettings& settings, float send, float gain,
		std::atomic<uint64_t>& resets)
	{
		static constexpr ma_node_vtable VTable{ &AudioVoiceNode::OnProcess, nullptr, 1, 2, 0 };
		Scope<AudioVoiceNode> node = CreateScope<AudioVoiceNode>();
		node->m_Resets = &resets;
		node->m_Wanted.Filter = settings;
		node->m_Wanted.Gain = gain;
		node->m_Filter.Set(settings);
		node->m_Gain = gain;
		node->m_GainFrom = gain;
		node->m_GainTo = gain;
		ENGINE_TRY(InitializeNode<AudioVoiceNode>(graph, VTable, StereoBusPair, node->m_Header, *node, "voice"));
		node->m_Initialized = true;
		node->SetSend(send);
		return node;
	}

	void AudioVoiceNode::SetSend(float send)
	{
		[[maybe_unused]] const ma_result result = ma_node_set_output_bus_volume(&m_Header.Base, 1, send);
		ENGINE_CORE_VERIFY(result == MA_SUCCESS, "Setting a voice's reverb send failed");
	}

	void AudioVoiceNode::Request(const AudioFilterSettings& settings, uint64_t rampFrames)
	{
		if (settings == m_Wanted.Filter)
			return;
		m_Wanted.Filter = settings;
		m_Wanted.FilterRampFrames = rampFrames;
		++m_Wanted.FilterGeneration;
		m_Pending = true;
	}

	void AudioVoiceNode::RequestGain(float gain)
	{
		if (gain == m_Wanted.Gain)
			return;
		m_Wanted.Gain = gain;
		m_Pending = true;
	}

	void AudioVoiceNode::Flush()
	{
		if (!m_Pending)
			return;
		m_Pending = false;
		m_Mailbox.Publish(m_Wanted);
	}

	void AudioVoiceNode::OnProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut)
	{
		AudioVoiceNode& self = GetOwner<AudioVoiceNode>(node);
		const uint32_t frames = TakeFrameCount(frameCountIn, frameCountOut);
		AudioVoiceCommand command;
		if (self.m_Mailbox.Take(command))
		{
			if (command.FilterGeneration != self.m_AppliedFilter)
			{
				self.m_AppliedFilter = command.FilterGeneration;
				self.m_Filter.Apply(command.Filter, command.FilterRampFrames);
			}
			if (command.Gain != self.m_GainTo)
			{
				// M72: a new ramp from the gain reached, so a change during a ramp never jumps.
				self.m_GainFrom = self.m_Gain;
				self.m_GainTo = command.Gain;
				self.m_GainDone = 0;
				self.m_GainRamping = true;
			}
		}
		if (!self.m_Filter.Process(framesIn[0], framesOut[0], frames))
			self.m_Resets->fetch_add(1, std::memory_order_relaxed);
		// M72: the gain before the split, so the send carries the scaled signal.
		self.ApplyGain(framesOut[0], frames);
		// The send output carries the same signal; miniaudio applies its volume (the send level) as it reads it.
		std::memcpy(framesOut[1], framesOut[0], static_cast<size_t>(frames) * AudioChannelCount * sizeof(float));
	}

	void AudioVoiceNode::ApplyGain(float* samples, uint32_t frames)
	{
		uint32_t frame = 0;
		while (m_GainRamping && frame < frames)
		{
			// Frame n of the ramp at from + (to - from) x n / AudioEffectRampFrames; the last one exactly at the target.
			++m_GainDone;
			if (m_GainDone >= AudioEffectRampFrames)
			{
				m_Gain = m_GainTo;
				m_GainRamping = false;
			}
			else
			{
				const double fraction = static_cast<double>(m_GainDone) / static_cast<double>(AudioEffectRampFrames);
				m_Gain = static_cast<float>(static_cast<double>(m_GainFrom) + (static_cast<double>(m_GainTo) - static_cast<double>(m_GainFrom)) * fraction);
			}
			for (uint32_t channel = 0; channel < AudioChannelCount; ++channel)
				samples[static_cast<size_t>(frame) * AudioChannelCount + channel] *= m_Gain;
			++frame;
		}
		// A gain of 1 copies exactly.
		if (frame >= frames || m_Gain == 1.0f)
			return;
		const size_t first = static_cast<size_t>(frame) * AudioChannelCount;
		const size_t end = static_cast<size_t>(frames) * AudioChannelCount;
		for (size_t index = first; index < end; ++index)
			samples[index] *= m_Gain;
	}

	// --- AudioReverbNode -----------------------------------------------------------------------------------------------

	AudioReverbNode::AudioReverbNode() = default;

	AudioReverbNode::~AudioReverbNode()
	{
		if (m_Initialized)
			ma_node_uninit(&m_Header.Base, nullptr);
	}

	Result<Scope<AudioReverbNode>> AudioReverbNode::Create(ma_node_graph& graph, const AudioReverbSettings& settings, std::atomic<uint64_t>& resets)
	{
		// Processed continuously: the tail plays out after the input stops.
		static constexpr ma_node_vtable VTable{ &AudioReverbNode::OnProcess, nullptr, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING };
		Scope<AudioReverbNode> node = CreateScope<AudioReverbNode>();
		node->m_Resets = &resets;
		node->m_Verb = CreateScope<verblib>();
		if (verblib_initialize(node->m_Verb.get(), AudioSampleRate, AudioChannelCount) == 0)
			return MakeError(ErrorCode::Unsupported, "the reverb does not support {} channels at {} Hz", AudioChannelCount, AudioSampleRate);
		node->m_Wanted.Target = settings;
		node->Restart(settings);
		ENGINE_TRY(InitializeNode<AudioReverbNode>(graph, VTable, StereoBus, node->m_Header, *node, "reverb"));
		node->m_Initialized = true;
		return node;
	}

	void AudioReverbNode::Request(const AudioReverbSettings& settings, uint64_t rampFrames)
	{
		if (settings == m_Wanted.Target)
			return;
		m_Wanted.Target = settings;
		m_Wanted.RampFrames = rampFrames;
		m_Pending = true;
	}

	void AudioReverbNode::Reset()
	{
		m_Wanted.RampFrames = 0;
		++m_Wanted.ResetGeneration;
		m_Pending = true;
	}

	void AudioReverbNode::Flush()
	{
		if (!m_Pending)
			return;
		m_Pending = false;
		m_Mailbox.Publish(m_Wanted);
	}

	void AudioReverbNode::ApplyToVerblib(const AudioReverbSettings& settings)
	{
		verblib* verb = m_Verb.get();
		if (m_Current.RoomSize != settings.RoomSize)
			verblib_set_room_size(verb, settings.RoomSize);
		if (m_Current.Damping != settings.Damping)
			verblib_set_damping(verb, settings.Damping);
		if (m_Current.Width != settings.Width)
			verblib_set_width(verb, settings.Width);
		m_Current = settings;
	}

	void AudioReverbNode::Restart(const AudioReverbSettings& settings)
	{
		// verblib_initialize clears every buffer and sets its defaults; then dry 0, wet at its unity and the settings.
		verblib* verb = m_Verb.get();
		[[maybe_unused]] const int initialized = verblib_initialize(verb, AudioSampleRate, AudioChannelCount);
		ENGINE_CORE_VERIFY(initialized != 0, "verblib accepted the mixing format once and refuses it now");
		verblib_set_dry(verb, 0.0f);
		verblib_set_wet(verb, VerblibUnityWet);
		verblib_set_room_size(verb, settings.RoomSize);
		verblib_set_damping(verb, settings.Damping);
		verblib_set_width(verb, settings.Width);
		m_Current = settings;
		m_From = settings;
		m_To = settings;
		m_Ramping = false;
		m_RampFrames = 0;
		m_RampDone = 0;
		m_BlockLeft = 0;
	}

	bool AudioReverbNode::Process(const float* input, float* output, uint32_t frames)
	{
		bool finite = true;
		uint32_t done = 0;
		while (done < frames)
		{
			if (m_Ramping && m_BlockLeft == 0)
			{
				if (m_RampDone >= m_RampFrames)
				{
					m_Ramping = false;
				}
				else
				{
					const uint64_t step = std::min<uint64_t>(AudioEffectBlockFrames, m_RampFrames - m_RampDone);
					m_RampDone += step;
					m_BlockLeft = static_cast<uint32_t>(step);
					ApplyToVerblib(InterpolateReverb(m_From, m_To, m_RampDone, m_RampFrames));
				}
			}
			const uint32_t count = m_Ramping ? std::min(frames - done, m_BlockLeft) : frames - done;
			const size_t offset = static_cast<size_t>(done) * AudioChannelCount;
			verblib_process(m_Verb.get(), input + offset, output + offset, count);
			const float wet = m_Current.Wet;
			float* block = output + offset;
			const size_t samples = static_cast<size_t>(count) * AudioChannelCount;
			// verblib's own output, checked before the wet scales it: a non-finite input leaves its buffers non-finite, which a
			// wet of 0 would hide until the wet rises.
			finite = finite && AllFinite(block, samples);
			if (wet == 0.0f)
			{
				std::fill_n(block, samples, 0.0f);
			}
			else
			{
				for (size_t index = 0; index < samples; ++index)
					block[index] *= wet;
			}
			if (m_Ramping)
				m_BlockLeft -= count;
			done += count;
		}
		return finite;
	}

	void AudioReverbNode::OnProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut)
	{
		AudioReverbNode& self = GetOwner<AudioReverbNode>(node);
		const uint32_t frames = TakeFrameCount(frameCountIn, frameCountOut);
		AudioReverbCommand command;
		if (self.m_Mailbox.Take(command))
		{
			if (command.ResetGeneration != self.m_AppliedReset)
			{
				self.m_AppliedReset = command.ResetGeneration;
				self.Restart(command.Target);
			}
			else if (command.RampFrames == 0)
			{
				self.ApplyToVerblib(command.Target);
				self.m_From = command.Target;
				self.m_To = command.Target;
				self.m_Ramping = false;
			}
			else
			{
				self.m_From = self.m_Current;
				self.m_To = command.Target;
				self.m_RampFrames = command.RampFrames;
				self.m_RampDone = 0;
				self.m_BlockLeft = 0;
				self.m_Ramping = true;
			}
		}
		if (!self.Process(framesIn[0], framesOut[0], frames) || !AllFinite(framesOut[0], static_cast<size_t>(frames) * AudioChannelCount))
		{
			self.Restart(self.m_To);
			Silence(framesOut[0], frames);
			self.m_Resets->fetch_add(1, std::memory_order_relaxed);
		}
	}

}
