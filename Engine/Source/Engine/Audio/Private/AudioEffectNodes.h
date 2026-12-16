#pragma once

#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <extras/nodes/ma_reverb_node/verblib.h>
#include <miniaudio.h>

#include <array>
#include <atomic>
#include <cstdint>

// M56's first-party nodes of the audio graph (Architecture §10.1 "Effects"; Docs/Decisions/0076-m56-audio-effects-and-ambience.md
// decisions 3B to 3D), miniaudio custom nodes behind Audio/Private like every miniaudio type (ADR 0015 decision 1):
//   - AudioFilterNode: one input, one output: a group's filter, on its dry chain or on its send chain;
//   - AudioVoiceNode: one input (its voice's ma_sound), two outputs: the voice's own filter and (M72,
//     Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3B) its gain, output 0 the filtered and scaled
//     signal to its group, output 1 the same signal to its group's send bus at the voice's send level (the output bus's
//     volume, one atomic float, set at once), so the gain reaches the reverb send with the dry signal;
//   - AudioReverbNode: one input (the four send chains), one output (Master), processed continuously so its tail plays
//     out: verblib's Freeverb (Vendor/miniaudio/extras/nodes/ma_reverb_node/verblib.h, VENDOR.md "Reverb (M56)").
//
// The hand-off (ADR 0076 decision 3C, M40's rule of ADR 0057 decisions 2 and 3). The main thread never writes what a node's
// processing reads, but for single atomics (an output bus's volume). It keeps each node's wanted command (Request, Reset)
// and Flush hands the command, if it changed, to the node's AudioEffectMailbox; the engine flushes every node at the start
// of each pull and in each Update (AudioEngine.cpp FlushEffects), so at most one command per node per pull and per Update
// reaches the mixing thread, the last one winning. The node takes the latest whole command at the start of its process
// call, so the mixing thread never reads a half-written coefficient set (a torn biquad can go unstable).
//
// Ramps count the node's processed frames (exact while the engine pulls its own frames, within a device period while a
// device reads). A filter's cutoff moves geometrically, and a reverb's settings linearly, per block of AudioEffectBlockFrames
// processed frames, each block at the value its end reaches. A voice's gain (M72) moves linearly per frame over
// AudioEffectRampFrames from the gain it has reached, frame n of the ramp at from + (to - from) x n / AudioEffectRampFrames
// and the ramp's last frame exactly at its target; a gain of 1 with no ramp in progress copies exactly.
//
// Failure: a node whose output holds a non-finite sample clears its state and writes silence for that call, counting it in
// the engine's effect resets (AudioEngineStats::EffectResets). The reverb checks verblib's own output, before its wet
// scales it, so a non-finite input resets it at a wet of 0 too.
//
// Thread safety: Create, Request, Reset, Flush and the destructor on the main thread; the process callbacks on the thread
// that reads the graph. Not copyable or movable: miniaudio keeps each node's address.

namespace Engine {

	// Frames between two coefficient updates of a ramp (ADR 0076 decision 3B: per 32-frame block).
	inline constexpr uint32_t AudioEffectBlockFrames = 32;

	// A single-writer, single-reader triple buffer: Publish (one thread) hands over a whole value, Take (another thread)
	// returns the latest value published since its last take. Lock-free and wait-free; a value published twice before a take
	// is taken once, the last one winning.
	template<typename T>
	class AudioEffectMailbox
	{
	public:
		// The writer's thread only.
		void Publish(const T& value)
		{
			m_Slots[m_Back] = value;
			const uint8_t previous = m_Middle.exchange(static_cast<uint8_t>(m_Back | FreshBit), std::memory_order_acq_rel);
			m_Back = static_cast<uint8_t>(previous & IndexMask);
		}

		// The reader's thread only: true, with the latest value in `value`, when a value was published since the last take.
		[[nodiscard]] bool Take(T& value)
		{
			if ((m_Middle.load(std::memory_order_acquire) & FreshBit) == 0)
				return false;
			const uint8_t previous = m_Middle.exchange(m_Front, std::memory_order_acq_rel);
			m_Front = static_cast<uint8_t>(previous & IndexMask);
			value = m_Slots[m_Front];
			return true;
		}
	private:
		static constexpr uint8_t IndexMask = 0x3;
		static constexpr uint8_t FreshBit = 0x4;

		std::array<T, 3> m_Slots{};
		std::atomic<uint8_t> m_Middle{ 1 }; // the middle slot's index, and FreshBit while it holds an untaken value
		uint8_t m_Back = 0;                 // the writer's slot
		uint8_t m_Front = 2;                // the reader's slot
	};

	// What a filter is told: the settings it goes to over RampFrames of its processed frames (0: at once), and a reset
	// generation: a generation other than the last one the node applied clears its history and takes Target at once.
	struct AudioFilterCommand
	{
		AudioFilterSettings Target{};
		uint64_t RampFrames = 0;
		uint32_t ResetGeneration = 0;

		bool operator==(const AudioFilterCommand&) const = default;
	};

	// What a voice's node is told (M72): its filter, as AudioFilterCommand without a reset (FilterGeneration counts the
	// filter requests, so a command that changes only the gain never restarts the filter's ramp), and the gain it goes to over
	// AudioEffectRampFrames.
	struct AudioVoiceCommand
	{
		AudioFilterSettings Filter{};
		uint64_t FilterRampFrames = 0;
		uint32_t FilterGeneration = 0;
		float Gain = 1.0f;

		bool operator==(const AudioVoiceCommand&) const = default;
	};

	// What the reverb is told, as AudioFilterCommand.
	struct AudioReverbCommand
	{
		AudioReverbSettings Target{};
		uint64_t RampFrames = 0;
		uint32_t ResetGeneration = 0;

		bool operator==(const AudioReverbCommand&) const = default;
	};

	// A low-pass and a high-pass second-order section (RBJ biquads at Q = 1/sqrt(2), coefficients from Core/DetMath, so the
	// same input gives the same output in every configuration) over interleaved stereo frames, low-pass first. A section that
	// is off copies exactly; turned on, it ramps from MaxAudioFilterHz (low-pass) or MinAudioFilterHz (high-pass) with a clear
	// history, and turned off, it ramps to that edge and then copies, its history cleared. Denormal states are flushed after
	// every call. A value type; not thread-safe (one owner at a time).
	class AudioFilterProcessor
	{
	public:
		// Takes `settings` at once with a clear history.
		void Set(const AudioFilterSettings& settings);
		// Ramps from the current state to `target` over `rampFrames` processed frames (at once for 0).
		void Apply(const AudioFilterSettings& target, uint64_t rampFrames);
		// Filters `frames` interleaved stereo frames of `input` into `output` (which may be `input`). Returns false when the
		// output held a non-finite sample: the output is then silent and the history clear.
		[[nodiscard]] bool Process(const float* input, float* output, uint32_t frames);
		// Both sections off: Process is an exact copy.
		[[nodiscard]] bool IsBypassed() const;
	private:
		enum class Kind : uint8_t
		{
			LowPass,
			HighPass
		};

		class Section
		{
		public:
			explicit Section(Kind kind)
				: m_Kind(kind)
			{
			}

			void Set(float cutoff);
			void Apply(float target, uint64_t rampFrames);
			void Process(float* samples, uint32_t frames);
			void ClearHistory();
			[[nodiscard]] bool IsActive() const { return m_Active; }
		private:
			[[nodiscard]] double GetEdge() const;
			void SetCutoff(double cutoff);
			void Activate();
			void Deactivate();
			void Run(float* samples, uint32_t frames);
		private:
			Kind m_Kind = Kind::LowPass;
			bool m_Active = false;
			bool m_Ramping = false;
			bool m_OffAtEnd = false; // the ramp in progress turns the section off at its end
			double m_Cutoff = 0.0;   // the cutoff of the coefficients in use
			double m_From = 0.0;
			double m_To = 0.0;
			uint64_t m_RampFrames = 0;
			uint64_t m_RampDone = 0;  // frames of the ramp whose coefficients were set
			uint32_t m_BlockLeft = 0; // frames left at the current coefficients of the ramp
			double m_B0 = 1.0;
			double m_B1 = 0.0;
			double m_B2 = 0.0;
			double m_A1 = 0.0;
			double m_A2 = 0.0;
			std::array<double, AudioChannelCount> m_Z1{};
			std::array<double, AudioChannelCount> m_Z2{};
		};
	private:
		Section m_LowPass{ Kind::LowPass };
		Section m_HighPass{ Kind::HighPass };
	};

	// What miniaudio holds of a first-party node: ma_node_base first, so the node's ma_node* points to the header, and the
	// object that processes it. Standard layout.
	template<typename TOwner>
	struct AudioNodeHeader
	{
		ma_node_base Base{};
		TOwner* Owner = nullptr;
	};

	// A group's filter (see the top of this file).
	class AudioFilterNode
	{
	public:
		// Use Create.
		AudioFilterNode() = default;
		~AudioFilterNode();

		AudioFilterNode(const AudioFilterNode&) = delete;
		AudioFilterNode& operator=(const AudioFilterNode&) = delete;

		// An unattached node of `graph`, filtering with `settings`. `resets` (a documented back-reference) is the engine's
		// effect-reset counter, which outlives the node. Errors: as MakeMiniaudioError.
		[[nodiscard]] static Result<Scope<AudioFilterNode>> Create(ma_node_graph& graph, const AudioFilterSettings& settings,
			std::atomic<uint64_t>& resets);

		[[nodiscard]] ma_node* GetNode() { return &m_Header.Base; }

		// The main thread's side: the wanted settings, from now on over `rampFrames`; Reset takes `settings` at once and clears
		// the history. Either is handed over at the next Flush. Request does nothing when `settings` is what the node goes to
		// already.
		void Request(const AudioFilterSettings& settings, uint64_t rampFrames);
		void Reset(const AudioFilterSettings& settings);
		void Flush();
		[[nodiscard]] const AudioFilterSettings& GetTarget() const { return m_Wanted.Target; }
	private:
		static void OnProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut);
	private:
		AudioNodeHeader<AudioFilterNode> m_Header{};
		bool m_Initialized = false;
		// Main thread.
		AudioFilterCommand m_Wanted{};
		bool m_Pending = false;
		// Shared.
		AudioEffectMailbox<AudioFilterCommand> m_Mailbox{};
		std::atomic<uint64_t>* m_Resets = nullptr;
		// The mixing thread (main thread before the node is attached).
		AudioFilterProcessor m_Filter{};
		uint32_t m_AppliedReset = 0;
	};

	// A voice's filter and send split (see the top of this file).
	class AudioVoiceNode
	{
	public:
		// Use Create.
		AudioVoiceNode() = default;
		~AudioVoiceNode();

		AudioVoiceNode(const AudioVoiceNode&) = delete;
		AudioVoiceNode& operator=(const AudioVoiceNode&) = delete;

		// An unattached node of `graph`, filtering with `settings` and scaling by `gain` (M72; unramped), its send output at
		// `send`. Errors: as AudioFilterNode.
		[[nodiscard]] static Result<Scope<AudioVoiceNode>> Create(ma_node_graph& graph, const AudioFilterSettings& settings, float send, float gain,
			std::atomic<uint64_t>& resets);

		[[nodiscard]] ma_node* GetNode() { return &m_Header.Base; }

		// The send level: output 1's volume, set at once (one atomic).
		void SetSend(float send);
		// As AudioFilterNode.
		void Request(const AudioFilterSettings& settings, uint64_t rampFrames);
		// M72: the gain the voice goes to over AudioEffectRampFrames (handed over at the next Flush with the filter); nothing
		// when it is the gain the node goes to already.
		void RequestGain(float gain);
		void Flush();
	private:
		static void OnProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut);
		// The mixing thread: scales `frames` interleaved stereo frames by the gain, stepping its ramp per frame.
		void ApplyGain(float* samples, uint32_t frames);
	private:
		AudioNodeHeader<AudioVoiceNode> m_Header{};
		bool m_Initialized = false;
		AudioVoiceCommand m_Wanted{};
		bool m_Pending = false;
		AudioEffectMailbox<AudioVoiceCommand> m_Mailbox{};
		std::atomic<uint64_t>* m_Resets = nullptr;
		// The mixing thread (main thread before the node is attached): the filter, the filter request last applied, and the
		// gain (its value now, the ramp's start and target, and the ramp's frames done).
		AudioFilterProcessor m_Filter{};
		uint32_t m_AppliedFilter = 0;
		float m_Gain = 1.0f;
		float m_GainFrom = 1.0f;
		float m_GainTo = 1.0f;
		uint64_t m_GainDone = 0;
		bool m_GainRamping = false;
	};

	// The engine's one reverb (see the top of this file). verblib's dry level is 0 and its wet level its unity (an internal
	// gain of 1); the node scales verblib's output by its own Wet, so a wet of 0 writes exact silence while verblib keeps
	// processing its input (its tail never holds stale sound). Room size, damping and width reach verblib through its
	// setters inside the process call.
	class AudioReverbNode
	{
	public:
		// Use Create.
		AudioReverbNode();
		~AudioReverbNode();

		AudioReverbNode(const AudioReverbNode&) = delete;
		AudioReverbNode& operator=(const AudioReverbNode&) = delete;

		// An unattached reverb of `graph` at `settings`, its state clear. Errors: as AudioFilterNode; Unsupported when verblib
		// refuses the mixing format.
		[[nodiscard]] static Result<Scope<AudioReverbNode>> Create(ma_node_graph& graph, const AudioReverbSettings& settings,
			std::atomic<uint64_t>& resets);

		[[nodiscard]] ma_node* GetNode() { return &m_Header.Base; }

		// As AudioFilterNode; Reset keeps the wanted settings and clears the state (verblib's buffers and any ramp).
		void Request(const AudioReverbSettings& settings, uint64_t rampFrames);
		void Reset();
		void Flush();
		[[nodiscard]] const AudioReverbSettings& GetTarget() const { return m_Wanted.Target; }
	private:
		static void OnProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut);
		// The mixing thread: clears verblib's state and takes `settings` at once.
		void Restart(const AudioReverbSettings& settings);
		// Returns false when verblib's output (before the wet scales it) held a non-finite sample.
		[[nodiscard]] bool Process(const float* input, float* output, uint32_t frames);
		void ApplyToVerblib(const AudioReverbSettings& settings);
	private:
		AudioNodeHeader<AudioReverbNode> m_Header{};
		bool m_Initialized = false;
		AudioReverbCommand m_Wanted{};
		bool m_Pending = false;
		AudioEffectMailbox<AudioReverbCommand> m_Mailbox{};
		std::atomic<uint64_t>* m_Resets = nullptr;
		// The mixing thread: verblib (about 0.4 MB, on the heap), the settings in use and the ramp in progress.
		Scope<verblib> m_Verb;
		uint32_t m_AppliedReset = 0;
		AudioReverbSettings m_Current{};
		AudioReverbSettings m_From{};
		AudioReverbSettings m_To{};
		uint64_t m_RampFrames = 0;
		uint64_t m_RampDone = 0;
		uint32_t m_BlockLeft = 0;
		bool m_Ramping = false;
	};

}
