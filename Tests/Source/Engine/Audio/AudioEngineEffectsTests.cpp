#include "TestsPCH.h"

#include "Engine/Audio/AudioEngine.h"

#include "Engine/Core/Hash.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Support/AudioTestData.h"
#include "Support/WaitUntil.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The audio engine's effects (Architecture §10.1, §10.4; Roadmap M56; Docs/Decisions/0076-m56-audio-effects-and-ambience.md):
// the filters, the reverb sends, the reverb, start frames and the mix. Every case runs a device-less engine
// (AudioDeviceKind::None) or miniaudio's Null backend as a real device, with deterministic decoding (§15.1 T1).

namespace Engine {

	namespace {

		// A test's engine, which releases every live voice before the engine goes (AudioEngine.h "Teardown").
		class EffectsTestEngine
		{
		public:
			explicit EffectsTestEngine(Scope<AudioEngine> engine)
				: m_Engine(std::move(engine))
			{
			}

			~EffectsTestEngine()
			{
				for (const AudioVoiceInfo& voice : m_Engine->GetVoices())
					CHECK(m_Engine->StopVoice(voice.Voice).has_value());
			}

			EffectsTestEngine(const EffectsTestEngine&) = delete;
			EffectsTestEngine& operator=(const EffectsTestEngine&) = delete;

			[[nodiscard]] AudioEngine& operator*() const { return *m_Engine; }
			[[nodiscard]] AudioEngine* operator->() const { return m_Engine.get(); }
		private:
			Scope<AudioEngine> m_Engine;
		};

		EffectsTestEngine CreateEffectsEngine(const VirtualFileSystem& vfs, AudioDeviceKind device = AudioDeviceKind::None)
		{
			Result<Scope<AudioEngine>> engine = AudioEngine::Create({ .Device = device, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(engine.has_value(), engine.error().ToString());
			return EffectsTestEngine(std::move(*engine));
		}

		// `seconds` of a tone, 16-bit PCM in a WAV file at `sampleRate`.
		Test::TestToneSpecification MakeEffectsTone(double frequency, double seconds, uint32_t sampleRate = 48000, uint32_t channels = 1,
			double amplitude = 0.5)
		{
			return Test::TestToneSpecification{ .SampleRate = sampleRate,
				.ChannelCount = channels,
				.FrameCount = static_cast<uint64_t>(seconds * static_cast<double>(sampleRate)),
				.Frequency = frequency,
				.Amplitude = amplitude };
		}

		AudioClipHandle RegisterWavClip(AudioEngine& engine, std::string name, const Test::TestToneSpecification& tone, bool stream = false)
		{
			Result<AudioClipHandle> clip = engine.RegisterClip({ .Name = std::move(name),
				.Format = AudioClipFormat::Encoded,
				.Bytes = CreateRef<const Buffer>(Test::MakeToneWav(tone)),
				.Stream = stream });
			REQUIRE_MESSAGE(clip.has_value(), clip.error().ToString());
			return *clip;
		}

		AudioClipHandle RegisterPcmClip(AudioEngine& engine, std::string name, const Test::TestToneSpecification& tone)
		{
			Result<AudioClipHandle> clip = engine.RegisterClip({ .Name = std::move(name),
				.Format = AudioClipFormat::Pcm16,
				.Bytes = CreateRef<const Buffer>(Test::MakeTonePcm16Bytes(tone)),
				.SampleRate = tone.SampleRate,
				.ChannelCount = tone.ChannelCount });
			REQUIRE_MESSAGE(clip.has_value(), clip.error().ToString());
			return *clip;
		}

		AudioVoiceHandle PlayEffectsVoice(AudioEngine& engine, const AudioVoiceDescription& description)
		{
			Result<AudioVoiceHandle> voice = engine.PlayVoice(description);
			REQUIRE_MESSAGE(voice.has_value(), voice.error().ToString());
			return *voice;
		}

		// Pulls `frames` frames into `capture` (appended).
		void PullInto(AudioEngine& engine, uint64_t frames, std::vector<float>& capture)
		{
			std::vector<float> samples(static_cast<size_t>(frames) * AudioChannelCount);
			const Status read = engine.ReadFrames(samples);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			capture.insert(capture.end(), samples.begin(), samples.end());
		}

		// The digest of interleaved samples: XXH64 of their bytes.
		uint64_t DigestSamples(std::span<const float> samples)
		{
			return XXH64(std::as_bytes(samples));
		}

		// The fixed capture of "voices without effects mix exactly as before effects existed": four voices in three groups
		// (a looping stream with a fade, a pitched spatial voice, a looping 22,050 Hz PCM voice paused and resumed, a quiet
		// interface voice stopped half-way), group and master volumes, a moved and re-set voice, pulled in tick-sized and odd
		// pulls. W56.1 recorded its digest on the base (main de62c070) before any effect existed. M72: `prepare` acts on the
		// engine before its clips and voices (group pitches that end at 1).
		std::vector<float> CaptureEffectFreeMix(const std::function<void(AudioEngine&)>& prepare = {})
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			if (prepare)
				prepare(*engine);
			const AudioClipHandle music = RegisterWavClip(*engine, "00000000000000b1", MakeEffectsTone(220.0, 3.0, 44100, 2, 0.4), true);
			const AudioClipHandle step = RegisterWavClip(*engine, "00000000000000b2", MakeEffectsTone(660.0, 2.0));
			const AudioClipHandle hum = RegisterPcmClip(*engine, "00000000000000b3", MakeEffectsTone(110.0, 0.5, 22050, 1, 0.3));
			const AudioClipHandle click = RegisterWavClip(*engine, "00000000000000b4", MakeEffectsTone(1760.0, 1.0, 48000, 1, 0.2));
			REQUIRE(engine->SetGroupVolume(AudioGroup::Music, 0.8f).has_value());
			REQUIRE(engine->SetGroupVolume(AudioGroup::Sfx, 0.9f).has_value());
			REQUIRE(engine->SetMasterVolume(0.7f).has_value());
			REQUIRE(engine->SetListener({ .Position = glm::vec3(0.5f, 0.0f, 0.0f), .Forward = glm::vec3(0.0f, 0.0f, -1.0f) }).has_value());

			PlayEffectsVoice(*engine,
				{ .Clip = music,
					.Settings = { .Group = AudioGroup::Music, .Volume = 0.6f, .Loop = true },
					.Fade = { .From = 0.0f, .To = 1.0f, .Frames = 4800 } });
			const AudioVoiceHandle spatial = PlayEffectsVoice(*engine,
				{ .Clip = step,
					.Settings = { .Group = AudioGroup::Sfx, .Pitch = 1.25f, .Spatial = true, .Spatialization = { .MinDistance = 1.0f, .MaxDistance = 30.0f } },
					.Transform = { .Position = glm::vec3(3.0f, 0.0f, -4.0f) } });
			const AudioVoiceHandle looping = PlayEffectsVoice(*engine, { .Clip = hum, .Settings = { .Group = AudioGroup::Sfx, .Volume = 0.7f, .Loop = true } });
			const AudioVoiceHandle interfaceVoice = PlayEffectsVoice(*engine, { .Clip = click, .Settings = { .Group = AudioGroup::Ui, .Volume = 0.3f } });

			std::vector<float> capture;
			for (int tick = 0; tick < 20; ++tick)
				PullInto(*engine, 800, capture);
			PullInto(*engine, 333, capture);
			REQUIRE(engine->SetVoiceTransform(spatial, { .Position = glm::vec3(-2.0f, 1.0f, -1.0f), .Velocity = glm::vec3(1.0f, 0.0f, 0.0f) }).has_value());
			REQUIRE(engine->SetVoicePaused(looping, true).has_value());
			PullInto(*engine, 1000, capture);
			REQUIRE(engine->SetVoiceSettings(spatial, { .Group = AudioGroup::Sfx, .Volume = 0.5f, .Pitch = 0.9f, .Spatial = true }).has_value());
			REQUIRE(engine->SetVoicePaused(looping, false).has_value());
			REQUIRE(engine->StopVoice(interfaceVoice).has_value());
			for (int tick = 0; tick < 30; ++tick)
				PullInto(*engine, 800, capture);
			PullInto(*engine, 4321, capture);
			return capture;
		}

		// A streamed float WAV of 4,800 frames at 0.5 with a NaN at frame 100 and an infinity at frame 200: bytes that never went
		// through an import, which a stream decodes while it plays (a decoded clip is refused at registration).
		AudioClipHandle RegisterNonFiniteStream(AudioEngine& engine, std::string name)
		{
			std::vector<float> samples(4800, 0.5f);
			samples[100] = std::numeric_limits<float>::quiet_NaN();
			samples[200] = std::numeric_limits<float>::infinity();
			Result<AudioClipHandle> clip = engine.RegisterClip({ .Name = std::move(name),
				.Format = AudioClipFormat::Encoded,
				.Bytes = CreateRef<const Buffer>(Test::MakeFloatWav(samples, 48000, 1)),
				.Stream = true });
			REQUIRE_MESSAGE(clip.has_value(), clip.error().ToString());
			return *clip;
		}

		// Pulls `frames` frames into a new capture.
		std::vector<float> PullFresh(AudioEngine& engine, uint64_t frames)
		{
			std::vector<float> capture;
			PullInto(engine, frames, capture);
			return capture;
		}

		// The left channel's RMS of the frames `from` to `to` of `samples` (to the end for nullopt).
		float MeasureLeftRms(std::span<const float> samples, uint64_t from, std::optional<uint64_t> to = std::nullopt)
		{
			const uint64_t end = to.value_or(samples.size() / AudioChannelCount);
			const size_t offset = static_cast<size_t>(from) * AudioChannelCount;
			return MeasureAudioLevels(samples.subspan(offset, static_cast<size_t>(end - from) * AudioChannelCount)).RmsLeft;
		}

		// `a` minus `b`, sample by sample: of two captures of one scene that differ only in the reverb's wet level, the
		// reverb's own output (the dry signal is the same in both).
		std::vector<float> Subtract(std::span<const float> a, std::span<const float> b)
		{
			REQUIRE(a.size() == b.size());
			std::vector<float> difference(a.size());
			for (size_t index = 0; index < a.size(); ++index)
				difference[index] = a[index] - b[index];
			return difference;
		}

		bool AllSilent(std::span<const float> samples)
		{
			return std::ranges::all_of(samples, [](float sample)
			{
				return sample == 0.0f;
			});
		}

		template<typename T>
		std::optional<ErrorCode> ErrorCodeOf(const Result<T>& result)
		{
			if (result.has_value())
				return std::nullopt;
			return result.error().GetCode();
		}

		// What a filter case plays: a looping tone of Frequency in Sfx, through its voice's filter and its group's.
		struct FilterRun
		{
			double Frequency = 100.0;
			AudioFilterSettings VoiceFilter{};
			AudioFilterSettings GroupFilter{};
		};

		// The left RMS of one second of a FilterRun after 0.1 s of settling.
		float MeasureFilteredRms(const FilterRun& run)
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c1", MakeEffectsTone(run.Frequency, 1.0));
			REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, run.GroupFilter, 0).has_value());
			PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true, .Filter = run.VoiceFilter } });
			const std::vector<float> capture = PullFresh(*engine, 4800 + 48000);
			return MeasureLeftRms(capture, 4800);
		}

		// 1.1 s of looping 5 kHz voices, one in each of `groups`, with the Sfx group's filter `sfxFilter` and the reverb at
		// `wet` (its other settings the defaults).
		std::vector<float> CaptureGroups(std::initializer_list<AudioGroup> groups, const AudioFilterSettings& sfxFilter, float wet)
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c2", MakeEffectsTone(5000.0, 1.0));
			REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, sfxFilter, 0).has_value());
			REQUIRE(engine->SetReverb({ .Wet = wet }, 0).has_value());
			for (const AudioGroup group : groups)
				PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Group = group, .Loop = true } });
			return PullFresh(*engine, 4800 + 48000);
		}

		// The reverb's output over one second of a looping 300 Hz voice at `voiceSend`, in Sfx (or in Ambience for
		// `ambience`), the Sfx group's send at `groupSend`: the capture at wet 1 less the one at wet 0 (room size 0.8).
		std::vector<float> CaptureReverbShare(float voiceSend, float groupSend, bool ambience = false)
		{
			const auto capture = [voiceSend, groupSend, ambience](float wet)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c3", MakeEffectsTone(300.0, 1.0));
				REQUIRE(engine->SetReverb({ .RoomSize = 0.8f, .Wet = wet }, 0).has_value());
				REQUIRE(engine->SetGroupSend(AudioGroup::Sfx, groupSend).has_value());
				const AudioGroup group = ambience ? AudioGroup::Ambience : AudioGroup::Sfx;
				PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Group = group, .Loop = true, .ReverbSend = voiceSend } });
				return PullFresh(*engine, 48000);
			};
			return Subtract(capture(1.0f), capture(0.0f));
		}

	}

	TEST_SUITE("Audio")
	{
		TEST_CASE("AudioEngine: voices without effects mix exactly as before effects existed")
		{
			const std::vector<float> capture = CaptureEffectFreeMix();
			REQUIRE(capture.size() == static_cast<size_t>(20 * 800 + 333 + 1000 + 30 * 800 + 4321) * AudioChannelCount);
			CHECK(MeasureLeftRms(capture, 0) > 0.01f);
			// Recorded on the base, main de62c070, before any effect node existed (ADR 0076 decision 3B "Bit identity"; the
			// base's capture held no negative zero, which a sum with the new nodes' silence would turn positive).
			CHECK(DigestSamples(capture) == 0x18ae6f35196215f7ull);
		}

		TEST_CASE("AudioEngine: a 500 Hz low-pass keeps a 100 Hz tone within 1 dB and cuts a 5 kHz tone by more than 20 dB, and a high-pass does the reverse")
		{
			// 1 dB is a ratio of 10^(-1/20), about 0.891 (10^(1/20) about 1.122); 20 dB a ratio of 0.1. On a voice's filter, then
			// on its group's.
			const AudioFilterSettings lowPass{ .LowPass = 500.0f };
			const AudioFilterSettings highPass{ .HighPass = 500.0f };
			for (const bool onVoice : { true, false })
			{
				CAPTURE(onVoice);
				const auto measure = [onVoice](double frequency, const AudioFilterSettings& filter)
				{
					return MeasureFilteredRms(onVoice ? FilterRun{ .Frequency = frequency, .VoiceFilter = filter }
													  : FilterRun{ .Frequency = frequency, .GroupFilter = filter });
				};
				const float low = measure(100.0, {});
				const float high = measure(5000.0, {});
				REQUIRE(low > 0.1f);
				REQUIRE(high > 0.1f);
				const float lowThroughLowPass = measure(100.0, lowPass) / low;
				const float highThroughHighPass = measure(5000.0, highPass) / high;
				CHECK(lowThroughLowPass > 0.891f);
				CHECK(lowThroughLowPass < 1.122f);
				CHECK(measure(5000.0, lowPass) / high < 0.1f);
				CHECK(highThroughHighPass > 0.891f);
				CHECK(highThroughHighPass < 1.122f);
				CHECK(measure(100.0, highPass) / low < 0.1f);
			}
		}

		TEST_CASE("AudioEngine: a group's filter reaches every voice of the group, its reverb send included, and no other group")
		{
			const AudioFilterSettings lowPass{ .LowPass = 500.0f };
			const std::vector<float> filteredDry = CaptureGroups({ AudioGroup::Sfx, AudioGroup::Sfx }, lowPass, 0.0f);
			const std::vector<float> openDry = CaptureGroups({ AudioGroup::Sfx, AudioGroup::Sfx }, {}, 0.0f);
			const float openRms = MeasureLeftRms(openDry, 4800);
			REQUIRE(openRms > 0.1f);
			CHECK(MeasureLeftRms(filteredDry, 4800) / openRms < 0.1f);

			// The reverb's share: the same scene at wet 1 less the scene at wet 0.
			const std::vector<float> filteredReverb = Subtract(CaptureGroups({ AudioGroup::Sfx, AudioGroup::Sfx }, lowPass, 1.0f), filteredDry);
			const std::vector<float> openReverb = Subtract(CaptureGroups({ AudioGroup::Sfx, AudioGroup::Sfx }, {}, 1.0f), openDry);
			const float openReverbRms = MeasureLeftRms(openReverb, 4800);
			REQUIRE(openReverbRms > 0.001f);
			CHECK(MeasureLeftRms(filteredReverb, 4800) / openReverbRms < 0.1f);

			// An Ambience voice, dry and through the reverb, is untouched by the Sfx group's filter, to the bit.
			CHECK(CaptureGroups({ AudioGroup::Ambience }, lowPass, 0.0f) == CaptureGroups({ AudioGroup::Ambience }, {}, 0.0f));
			CHECK(CaptureGroups({ AudioGroup::Ambience }, lowPass, 1.0f) == CaptureGroups({ AudioGroup::Ambience }, {}, 1.0f));
		}

		TEST_CASE("AudioEngine: a filter's cutoff moves over its ramp's frames")
		{
			const auto capture = [](bool filtered)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c4", MakeEffectsTone(5000.0, 1.0));
				PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true } });
				std::vector<float> samples = PullFresh(*engine, 4800);
				if (filtered)
				{
					// Down to 200 Hz over one second, then off again over 0.1 s; the getter reads the request at once.
					REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, { .LowPass = 200.0f }, 48000).has_value());
					CHECK(engine->GetGroupFilter(AudioGroup::Sfx) == AudioFilterSettings{ .LowPass = 200.0f });
				}
				PullInto(*engine, 48000, samples);
				if (filtered)
					REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, {}, 4800).has_value());
				PullInto(*engine, 4800 + 9600, samples);
				return samples;
			};
			const std::vector<float> filtered = capture(true);
			const std::vector<float> open = capture(false);
			const float openRms = MeasureLeftRms(open, 4800, 9600);
			REQUIRE(openRms > 0.1f);
			// Ten windows of the ramp: the cutoff falls geometrically, so the 5 kHz tone falls in each.
			std::vector<float> windows;
			for (uint64_t window = 0; window < 10; ++window)
				windows.push_back(MeasureLeftRms(filtered, 4800 + window * 4800, 9600 + window * 4800));
			CHECK(windows.front() / openRms > 0.7f);
			for (size_t window = 1; window < windows.size(); ++window)
				CHECK(windows[window] < windows[window - 1]);
			CHECK(windows.back() / openRms < 0.1f);
			// Ramped off over 4,800 frames, the section copies exactly from then on.
			const auto offStart = static_cast<std::ptrdiff_t>((4800 + 48000 + 4800) * AudioChannelCount);
			CHECK(std::equal(filtered.begin() + offStart, filtered.end(), open.begin() + offStart, open.end()));
			CHECK_FALSE(std::equal(filtered.begin(), filtered.begin() + offStart, open.begin(), open.begin() + offStart));

			// A playing voice's filter change ramps over AudioEffectRampFrames (2,400 frames) rather than stepping.
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c4", MakeEffectsTone(5000.0, 1.0));
			const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true } });
			PullFresh(*engine, 4800);
			REQUIRE(engine->SetVoiceSettings(voice, { .Loop = true, .Filter = { .LowPass = 200.0f } }).has_value());
			const std::vector<float> ramp = PullFresh(*engine, 4800);
			std::vector<float> voiceWindows;
			for (uint64_t window = 0; window < 5; ++window)
				voiceWindows.push_back(MeasureLeftRms(ramp, window * 480, (window + 1) * 480));
			for (size_t window = 1; window < voiceWindows.size(); ++window)
				CHECK(voiceWindows[window] < voiceWindows[window - 1]);
			const float settled = MeasureLeftRms(ramp, AudioEffectRampFrames + 32, 4800);
			CHECK(voiceWindows.front() > 4.0f * settled);
			CHECK(settled / openRms < 0.1f);
		}

		TEST_CASE("AudioEngine: two effect settings before a pull leave exactly the last")
		{
			const auto capture = [](bool twice)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c5", MakeEffectsTone(1500.0, 1.0));
				const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true } });
				std::vector<float> samples = PullFresh(*engine, 1000);
				if (twice)
				{
					REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, { .LowPass = 300.0f }, 0).has_value());
					REQUIRE(engine->SetReverb({ .RoomSize = 0.2f, .Wet = 0.8f }, 0).has_value());
					REQUIRE(engine->SetVoiceSettings(voice, { .Loop = true, .Filter = { .HighPass = 2000.0f } }).has_value());
					// An Update without a pull hands these to the nodes' mailboxes, so each node holds two commands at its next
					// take: the triple buffer gives it the last.
					engine->Update(0.0, 0.0);
				}
				REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, { .LowPass = 3000.0f, .HighPass = 50.0f }, 2400).has_value());
				REQUIRE(engine->SetReverb({ .RoomSize = 0.9f, .Damping = 0.1f, .Wet = 0.4f }, 1200).has_value());
				REQUIRE(engine->SetVoiceSettings(voice, { .Loop = true, .Filter = { .HighPass = 100.0f } }).has_value());
				PullInto(*engine, 9600, samples);
				return samples;
			};
			CHECK(capture(true) == capture(false));

			// A reset (SetMix) and a request after it in the mailbox before one take: the request carries the reset's
			// generation, so the filter takes it at once and clears its history, as a SetMix with it would.
			const auto reset = [](bool requestAfter)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c5", MakeEffectsTone(1500.0, 1.0));
				PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true } });
				REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, { .HighPass = 900.0f }, 0).has_value());
				std::vector<float> samples = PullFresh(*engine, 1000);
				AudioMix mix = MakeDefaultAudioMix();
				const AudioFilterSettings last{ .LowPass = 2000.0f, .HighPass = 60.0f };
				if (requestAfter)
				{
					mix.Filters[std::to_underlying(AudioGroup::Sfx)] = { .LowPass = 400.0f };
					REQUIRE(engine->SetMix(mix).has_value());
					engine->Update(0.0, 0.0);
					REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, last, 4800).has_value());
					engine->Update(0.0, 0.0);
				}
				else
				{
					mix.Filters[std::to_underlying(AudioGroup::Sfx)] = last;
					REQUIRE(engine->SetMix(mix).has_value());
				}
				PullInto(*engine, 4800, samples);
				return samples;
			};
			CHECK(reset(true) == reset(false));
		}

		TEST_CASE("AudioEngine: a burst of effect settings while a Null-backend device reads never outputs a non-finite sample")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs, AudioDeviceKind::Null);
			REQUIRE(engine->GetTimeSource() == AudioTimeSource::Device);
			const AudioClipHandle high = RegisterWavClip(*engine, "00000000000000c6", MakeEffectsTone(5000.0, 1.0, 48000, 1, 0.9));
			const AudioClipHandle low = RegisterWavClip(*engine, "00000000000000c7", MakeEffectsTone(60.0, 1.0, 48000, 1, 0.9));
			const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = high, .Settings = { .Loop = true } });
			PlayEffectsVoice(*engine, { .Clip = low, .Settings = { .Group = AudioGroup::Ambience, .Loop = true } });
			engine->StartCapture();
			const uint64_t start = engine->GetStats().DeviceReadFrames;
			// The main thread sets the extremes as fast as it can, each handed over at the Update after it, while the device
			// thread mixes: at once and over a few frames, filters from one edge to the other, the reverb at its limits.
			const AudioFilterSettings closed{ .LowPass = MinAudioFilterHz, .HighPass = MaxAudioFilterHz };
			const AudioFilterSettings open{ .LowPass = MaxAudioFilterHz, .HighPass = MinAudioFilterHz };
			uint64_t round = 0;
			double now = 0.0;
			const bool read = Test::WaitUntil([&]()
			{
				for (int burst = 0; burst < 50; ++burst, ++round)
				{
					const bool even = (round % 2) == 0;
					CHECK(engine->SetGroupFilter(AudioGroup::Sfx, even ? closed : open, round % 3).has_value());
					CHECK(engine->SetGroupFilter(AudioGroup::Ambience, even ? open : AudioFilterSettings{}, round % 5).has_value());
					const AudioVoiceSettings settings{ .Loop = true, .Filter = even ? open : closed, .ReverbSend = even ? MaxAudioReverbSend : 0.0f };
					CHECK(engine->SetVoiceSettings(voice, settings).has_value());
					const AudioReverbSettings reverb{ .RoomSize = even ? 1.0f : 0.0f,
						.Damping = even ? 0.0f : 1.0f,
						.Width = even ? 0.0f : 1.0f,
						.Wet = even ? 1.0f : 0.0f };
					CHECK(engine->SetReverb(reverb, round % 7).has_value());
					CHECK(engine->SetGroupSend(AudioGroup::Sfx, even ? 1.0f : 0.0f).has_value());
					now += 0.001;
					engine->Update(now, 0.0);
				}
				return engine->GetStats().DeviceReadFrames >= start + 48000;
			});
			const AudioCapture capture = engine->StopCapture();
			REQUIRE(read);
			CHECK(round >= 50);
			CHECK(engine->GetStats().EffectResets == 0);
			CHECK(std::isfinite(capture.DevicePeak));
			CHECK(capture.DevicePeak > 0.0f);
			// A section that went unstable grows without bound; the loudest settings (send 4 into a room of size 1) stay far below.
			CHECK(capture.DevicePeak < 1000.0f);
		}

		TEST_CASE("AudioEngine: the reverb at wet 0 adds exact silence and an impulse leaves a tail after its dry end")
		{
			// A 0.1 s burst (4,800 frames of a 1 kHz tone) once in Sfx, the reverb a large, bright room at `wet`.
			const auto capture = [](float wet, float send)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle click = RegisterPcmClip(*engine, "00000000000000c8", MakeEffectsTone(1000.0, 0.1));
				REQUIRE(engine->SetReverb({ .RoomSize = 0.9f, .Damping = 0.2f, .Width = 1.0f, .Wet = wet }, 0).has_value());
				REQUIRE(engine->SetGroupSend(AudioGroup::Sfx, send).has_value());
				PlayEffectsVoice(*engine, { .Clip = click });
				return PullFresh(*engine, 48000);
			};
			const std::vector<float> dry = capture(0.0f, 1.0f);
			CHECK(dry == capture(0.0f, 0.0f));
			CHECK(MeasureLeftRms(dry, 0, 2400) > 0.1f);
			// After the burst's 4,800 frames (its last at output frame 4,800, the resampler's latency) the dry mix is exact
			// silence; the reverb's is not, most of a second later still.
			CHECK(AllSilent(std::span<const float>(dry).subspan(4801 * AudioChannelCount)));
			const std::vector<float> wet = capture(0.5f, 1.0f);
			const float early = MeasureLeftRms(wet, 4800, 9600);
			const float middle = MeasureLeftRms(wet, 16800, 21600);
			const float late = MeasureLeftRms(wet, 40800, 45600);
			CHECK(early > 1.0e-4f);
			CHECK(late > 1.0e-6f);
			// The tail decays (it first builds up while the room's echoes overlap).
			CHECK(late < middle);
		}

		TEST_CASE("AudioEngine: a voice's send scales its share of the reverb and a group's send its group's")
		{
			const float full = MeasureLeftRms(CaptureReverbShare(1.0f, 1.0f), 0);
			REQUIRE(full > 0.001f);
			CHECK(MeasureLeftRms(CaptureReverbShare(0.5f, 1.0f), 0) / full == doctest::Approx(0.5f).epsilon(0.01));
			CHECK(MeasureLeftRms(CaptureReverbShare(1.0f, 0.5f), 0) / full == doctest::Approx(0.5f).epsilon(0.01));
			CHECK(MeasureLeftRms(CaptureReverbShare(2.0f, 0.25f), 0) / full == doctest::Approx(0.5f).epsilon(0.01));
			CHECK(AllSilent(CaptureReverbShare(0.0f, 1.0f)));
			// The Sfx group's send leaves an Ambience voice's share as it was.
			const std::vector<float> ambience = CaptureReverbShare(1.0f, 0.0f, true);
			CHECK(MeasureLeftRms(ambience, 0) > 0.001f);
			CHECK(ambience == CaptureReverbShare(1.0f, 1.0f, true));
		}

		TEST_CASE("AudioEngine: a voice's start frame is its first mixed frame, decoded or streamed")
		{
			for (const bool stream : { false, true })
			{
				CAPTURE(stream);
				const auto capture = [stream](uint64_t startFrame, uint64_t frames)
				{
					VirtualFileSystem vfs;
					const EffectsTestEngine engine = CreateEffectsEngine(vfs);
					const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000c9", MakeEffectsTone(440.0, 1.0), stream);
					const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip, .StartFrame = startFrame });
					const Result<AudioVoiceInfo> before = engine->GetVoiceInfo(voice);
					REQUIRE(before.has_value());
					CHECK(before->StartFrame == startFrame);
					CHECK(before->CursorFrames == startFrame);
					std::vector<float> samples = PullFresh(*engine, frames);
					const Result<AudioVoiceInfo> after = engine->GetVoiceInfo(voice);
					REQUIRE(after.has_value());
					CHECK(after->CursorFrames == startFrame + frames);
					CHECK(after->StartFrame == startFrame);
					return samples;
				};
				// The voice mixes as one started at frame 0 mixes, its frames shifted by its start frame: from its second
				// output frame on, since every voice's first output frame is its resampler's silence (miniaudio's linear
				// resampler outputs its zero history first, then frame n of the clip at output frame n + 1).
				const std::vector<float> whole = capture(0, 7000 + 4800);
				const std::vector<float> offset = capture(7000, 4800);
				const auto stereoFrame = static_cast<std::ptrdiff_t>(AudioChannelCount);
				const auto from = static_cast<std::ptrdiff_t>(7000 * AudioChannelCount);
				CHECK(std::equal(offset.begin(), offset.begin() + stereoFrame, whole.begin(), whole.begin() + stereoFrame));
				CHECK(std::equal(offset.begin() + stereoFrame, offset.end(), whole.begin() + from + stereoFrame, whole.end()));
				CHECK(offset[static_cast<size_t>(stereoFrame)] != 0.0f);
			}

			// A clip at another rate starts at its own frame.
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const AudioClipHandle slow = RegisterPcmClip(*engine, "00000000000000ca", MakeEffectsTone(440.0, 1.0, 22050));
			const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = slow, .StartFrame = 11025 });
			PullFresh(*engine, 4800);
			const Result<AudioVoiceInfo> info = engine->GetVoiceInfo(voice);
			REQUIRE(info.has_value());
			CHECK(info->CursorFrames == 11025 + 2205);
		}

		TEST_CASE("AudioEngine: GetMix and SetMix carry every group's volume, filter and send, the Ambience group's included")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			CHECK(engine->GetMix() == MakeDefaultAudioMix());
			CHECK(MakeDefaultAudioMix().Sends == std::array<float, AudioGroupCount>{ 0.0f, 1.0f, 0.0f, 1.0f });
			const AudioMix mix{ .Volumes = { 0.5f, 0.6f, 0.7f, 0.8f },
				.Filters = { AudioFilterSettings{ .LowPass = 1000.0f },
					AudioFilterSettings{ .HighPass = 20.0f },
					AudioFilterSettings{},
					AudioFilterSettings{ .LowPass = 800.0f, .HighPass = 40.0f } },
				.Sends = { 0.1f, 0.2f, 0.3f, 0.4f } };
			REQUIRE(engine->SetMix(mix).has_value());
			CHECK(engine->GetMix() == mix);
			CHECK(engine->GetGroupVolume(AudioGroup::Ambience) == 0.8f);
			CHECK(engine->GetGroupFilter(AudioGroup::Ambience) == AudioFilterSettings{ .LowPass = 800.0f, .HighPass = 40.0f });
			CHECK(engine->GetGroupSend(AudioGroup::Ambience) == 0.4f);
			REQUIRE(engine->SetGroupVolume(AudioGroup::Ambience, 0.25f).has_value());
			REQUIRE(engine->SetGroupSend(AudioGroup::Ui, 0.75f).has_value());
			REQUIRE(engine->SetGroupFilter(AudioGroup::Music, {}, 0).has_value());
			const AudioMix changed = engine->GetMix();
			CHECK(changed.Volumes[std::to_underlying(AudioGroup::Ambience)] == 0.25f);
			CHECK(changed.Sends[std::to_underlying(AudioGroup::Ui)] == 0.75f);
			CHECK(changed.Filters[std::to_underlying(AudioGroup::Music)] == AudioFilterSettings{});

			// The Ambience group's volume reaches its voices.
			const auto measure = [](float volume)
			{
				VirtualFileSystem voiceVfs;
				const EffectsTestEngine mixed = CreateEffectsEngine(voiceVfs);
				const AudioClipHandle clip = RegisterWavClip(*mixed, "00000000000000cb", MakeEffectsTone(440.0, 1.0));
				AudioMix ambience = MakeDefaultAudioMix();
				ambience.Volumes[std::to_underlying(AudioGroup::Ambience)] = volume;
				REQUIRE(mixed->SetMix(ambience).has_value());
				PlayEffectsVoice(*mixed, { .Clip = clip, .Settings = { .Group = AudioGroup::Ambience, .Loop = true } });
				return MeasureLeftRms(PullFresh(*mixed, 9600), 0);
			};
			const float unity = measure(1.0f);
			REQUIRE(unity > 0.1f);
			CHECK(measure(0.5f) / unity == doctest::Approx(0.5f).epsilon(0.001));
		}

		TEST_CASE("AudioEngine: SetMix clears the filters' and the reverb's state, so a capture after it is bit-identical across runs")
		{
			AudioMix mix = MakeDefaultAudioMix();
			mix.Filters[std::to_underlying(AudioGroup::Sfx)] = { .LowPass = 1000.0f, .HighPass = 80.0f };
			mix.Filters[std::to_underlying(AudioGroup::Ambience)] = { .LowPass = 2000.0f };
			const AudioReverbSettings reverb{ .RoomSize = 0.85f, .Damping = 0.3f, .Width = 1.0f, .Wet = 0.5f };
			const auto capture = [&mix, &reverb](bool history)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle loud = RegisterWavClip(*engine, "00000000000000cc", MakeEffectsTone(3000.0, 1.0, 48000, 1, 0.9));
				const AudioClipHandle quiet = RegisterWavClip(*engine, "00000000000000cd", MakeEffectsTone(300.0, 1.0));
				if (history)
				{
					// A session before: the filters and the reverb full of another sound when it ends.
					REQUIRE(engine->SetMix(mix).has_value());
					REQUIRE(engine->SetReverb(reverb, 0).has_value());
					const AudioVoiceHandle earlier = PlayEffectsVoice(*engine, { .Clip = loud, .Settings = { .Loop = true } });
					const AudioVoiceHandle ambient = PlayEffectsVoice(*engine, { .Clip = loud, .Settings = { .Group = AudioGroup::Ambience, .Loop = true } });
					PullFresh(*engine, 9600);
					REQUIRE(engine->StopVoice(earlier).has_value());
					REQUIRE(engine->StopVoice(ambient).has_value());
				}
				REQUIRE(engine->SetReverb(reverb, 0).has_value());
				REQUIRE(engine->SetMix(mix).has_value());
				PlayEffectsVoice(*engine, { .Clip = quiet, .Settings = { .Loop = true } });
				PlayEffectsVoice(*engine, { .Clip = quiet, .Settings = { .Group = AudioGroup::Ambience, .Loop = true } });
				return PullFresh(*engine, 9600);
			};
			const std::vector<float> fresh = capture(false);
			CHECK(MeasureLeftRms(fresh, 0) > 0.01f);
			CHECK(capture(true) == fresh);
		}

		// The W56.2 record (the lead's question on W56.1's observation): miniaudio's sound node converts a source that is not
		// 32-bit float on the mixing thread and drops the read that reaches a once-played clip's end, so a 16-bit sound effect
		// lost its last frames, and one shorter than the node's processing cache (512 frames) played nothing. The engine
		// registers a Pcm16 clip as float: every frame plays, as the same samples decoded from a WAV file play.
		TEST_CASE("AudioEngine: a once-played sound effect shorter than the mixer's processing cache plays every frame")
		{
			for (const uint64_t frames : { 480ull, 1000ull })
			{
				CAPTURE(frames);
				const Test::TestToneSpecification click{ .SampleRate = 48000, .ChannelCount = 1, .FrameCount = frames, .Frequency = 1000.0, .Amplitude = 0.5 };
				const auto capture = [&click](bool pcm)
				{
					VirtualFileSystem vfs;
					const EffectsTestEngine engine = CreateEffectsEngine(vfs);
					const AudioClipHandle clip = pcm ? RegisterPcmClip(*engine, "00000000000000cf", click) : RegisterWavClip(*engine, "00000000000000cf", click);
					PlayEffectsVoice(*engine, { .Clip = clip });
					return PullFresh(*engine, 4800);
				};
				const std::vector<float> effect = capture(true);
				const std::vector<float> decoded = capture(false);
				// The whole click, bit for bit as the decoded file's, and nothing after it (the resampler's one frame of latency
				// aside).
				CHECK(MeasureLeftRms(effect, 0, frames) > 0.1f);
				CHECK(MeasureLeftRms(effect, frames - 100, frames) > 0.1f);
				CHECK(std::ranges::equal(effect, decoded));
				CHECK(AllSilent(std::span<const float>(effect).subspan(static_cast<size_t>(frames + 1) * AudioChannelCount)));
			}
		}

		// Decision 3B's failure path (the review of W56.1, its finding 4): a stream decoded while it plays (bytes that never went
		// through an import) can hold NaN and Inf. A filter or the reverb that meets one in its output clears its state, writes
		// silence for that call and counts it, and the next calls play again.
		TEST_CASE("AudioEngine: an effect node whose output holds a non-finite sample silences that call, resets and counts it")
		{
			for (const bool onVoice : { false, true })
			{
				CAPTURE(onVoice);
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterNonFiniteStream(*engine, "00000000000000d1");
				const AudioFilterSettings lowPass{ .LowPass = 1000.0f };
				if (!onVoice)
					REQUIRE(engine->SetGroupFilter(AudioGroup::Sfx, lowPass, 0).has_value());
				REQUIRE(engine->SetReverb({ .Wet = 0.5f }, 0).has_value());
				PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true, .Filter = onVoice ? lowPass : AudioFilterSettings{} } });
				const std::vector<float> samples = PullFresh(*engine, 4800);
				CHECK(engine->GetStats().EffectResets > 0);
				CHECK(std::ranges::all_of(samples, [](float sample)
				{
					return std::isfinite(sample);
				}));
				// The non-finite samples are at frames 100 and 200 of the first 480-frame call; the filter and the reverb play
				// the calls after it.
				CHECK(MeasureLeftRms(samples, 960, 4800) > 0.1f);
			}
		}

		// The review of W56.1, its finding 5: the reverb checks verblib's own output, before its wet scales it, so a non-finite
		// input at a wet of 0 resets it there and then; its buffers never hold the NaN until the wet rises.
		TEST_CASE("AudioEngine: the reverb resets on a non-finite input at a wet of 0, so its tail is clean when the wet rises")
		{
			// A looping tone in Sfx, a once-played stream with NaN and Inf passing through while the reverb is dry, then the wet
			// rising over 2,400 frames; the reverb's own output is the capture with the rise less the capture without it.
			const auto capture = [](bool rise, uint64_t& resetsWhileDry)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle tone = RegisterWavClip(*engine, "00000000000000d2", MakeEffectsTone(300.0, 1.0));
				const AudioClipHandle bad = RegisterNonFiniteStream(*engine, "00000000000000d3");
				PlayEffectsVoice(*engine, { .Clip = tone, .Settings = { .Loop = true } });
				PlayEffectsVoice(*engine, { .Clip = bad });
				PullFresh(*engine, 9600);
				resetsWhileDry = engine->GetStats().EffectResets;
				if (rise)
					REQUIRE(engine->SetReverb({ .RoomSize = 0.8f, .Wet = 0.5f }, AudioEffectRampFrames).has_value());
				return PullFresh(*engine, 960);
			};
			uint64_t resetsWhileDry = 0;
			uint64_t unused = 0;
			const std::vector<float> reverb = Subtract(capture(true, resetsWhileDry), capture(false, unused));
			CHECK(resetsWhileDry > 0);
			// The ramp's first call already carries the tone's reverb: it is not the silenced call of a late reset.
			CHECK(MeasureLeftRms(reverb, 0, 480) > 1.0e-5f);
			CHECK(MeasureLeftRms(reverb, 480, 960) > MeasureLeftRms(reverb, 0, 480));
		}

		TEST_CASE("AudioEngine: invalid filters, sends, reverbs and start frames are InvalidArgument")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const auto filterCode = [&engine](const AudioFilterSettings& filter, AudioGroup group = AudioGroup::Sfx, uint64_t ramp = 0)
			{
				return ErrorCodeOf(engine->SetGroupFilter(group, filter, ramp));
			};
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const float infinity = std::numeric_limits<float>::infinity();
			CHECK(filterCode({ .LowPass = 5.0f }) == ErrorCode::InvalidArgument);
			CHECK(filterCode({ .LowPass = 25000.0f }) == ErrorCode::InvalidArgument);
			CHECK(filterCode({ .LowPass = -1.0f }) == ErrorCode::InvalidArgument);
			CHECK(filterCode({ .HighPass = nan }) == ErrorCode::InvalidArgument);
			CHECK(filterCode({ .HighPass = infinity }) == ErrorCode::InvalidArgument);
			CHECK(filterCode({}, static_cast<AudioGroup>(AudioGroupCount)) == ErrorCode::InvalidArgument);
			CHECK(filterCode({}, AudioGroup::Sfx, AudioEngine::MaxFadeFrames + 1) == ErrorCode::InvalidArgument);
			CHECK(filterCode({ .LowPass = MinAudioFilterHz, .HighPass = MaxAudioFilterHz }) == std::nullopt);
			CHECK(filterCode({}, AudioGroup::Ambience, AudioEngine::MaxFadeFrames) == std::nullopt);
			const AudioFilterSettings edges{ .LowPass = MinAudioFilterHz, .HighPass = MaxAudioFilterHz };
			CHECK(engine->GetGroupFilter(AudioGroup::Sfx) == edges);

			CHECK(ErrorCodeOf(engine->SetGroupSend(AudioGroup::Sfx, -0.1f)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetGroupSend(AudioGroup::Sfx, 1.5f)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetGroupSend(AudioGroup::Sfx, nan)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetGroupSend(static_cast<AudioGroup>(AudioGroupCount), 0.5f)) == ErrorCode::InvalidArgument);
			CHECK(engine->GetGroupSend(AudioGroup::Sfx) == 1.0f);

			CHECK(ErrorCodeOf(engine->SetReverb({ .RoomSize = 1.5f }, 0)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetReverb({ .Damping = -0.5f }, 0)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetReverb({ .Width = nan }, 0)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetReverb({ .Wet = 2.0f }, 0)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetReverb({}, AudioEngine::MaxFadeFrames + 1)) == ErrorCode::InvalidArgument);
			CHECK(engine->GetReverb() == AudioReverbSettings{});

			// A mix is checked whole before any of it is applied.
			AudioMix badMix = MakeDefaultAudioMix();
			badMix.Volumes[std::to_underlying(AudioGroup::Sfx)] = 0.5f;
			badMix.Sends[std::to_underlying(AudioGroup::Ambience)] = 2.0f;
			CHECK(ErrorCodeOf(engine->SetMix(badMix)) == ErrorCode::InvalidArgument);
			badMix = MakeDefaultAudioMix();
			badMix.Volumes[std::to_underlying(AudioGroup::Music)] = -1.0f;
			CHECK(ErrorCodeOf(engine->SetMix(badMix)) == ErrorCode::InvalidArgument);
			badMix = MakeDefaultAudioMix();
			badMix.Filters[std::to_underlying(AudioGroup::Ui)] = { .HighPass = 1.0f };
			CHECK(ErrorCodeOf(engine->SetMix(badMix)) == ErrorCode::InvalidArgument);
			CHECK(engine->GetGroupVolume(AudioGroup::Sfx) == 1.0f);
			CHECK(engine->GetMix().Filters[std::to_underlying(AudioGroup::Sfx)] == edges);

			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000ce", MakeEffectsTone(440.0, 0.5));
			CHECK(ErrorCodeOf(engine->PlayVoice({ .Clip = clip, .Settings = { .Filter = { .LowPass = 3.0f } } })) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->PlayVoice({ .Clip = clip, .Settings = { .ReverbSend = MaxAudioReverbSend + 0.5f } })) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->PlayVoice({ .Clip = clip, .Settings = { .ReverbSend = -1.0f } })) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->PlayVoice({ .Clip = clip, .StartFrame = 24000 })) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->PlayVoice({ .Clip = clip, .StartFrame = 24010 })) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->PlayVoice({ .Clip = clip, .Next = clip, .StartFrame = 1 })) == ErrorCode::InvalidArgument);
			CHECK(engine->GetVoices().empty());
			const AudioVoiceHandle last = PlayEffectsVoice(*engine, { .Clip = clip, .StartFrame = 23999 });
			CHECK(ErrorCodeOf(engine->SetVoiceSettings(last, { .Filter = { .HighPass = 30000.0f } })) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetVoiceSettings(last, { .ReverbSend = nan })) == ErrorCode::InvalidArgument);
			CHECK(engine->GetVoices().size() == 1);
		}

		// --- M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decisions 3A and 3B) -----------------------

		TEST_CASE("AudioEngine: a group's pitch ramps linearly over the frames its setter names and multiplies every voice of the group")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000d1", MakeEffectsTone(220.0, 10.0));
			const AudioVoiceHandle plain = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true } });
			const AudioVoiceHandle fast = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Pitch = 1.5f, .Loop = true } });
			const AudioVoiceHandle music = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Group = AudioGroup::Music, .Loop = true } });
			const auto cursor = [&engine](AudioVoiceHandle voice)
			{
				return static_cast<double>(engine->GetVoiceInfo(voice)->CursorFrames);
			};
			const double plainStart = cursor(plain);
			const double fastStart = cursor(fast);
			const double musicStart = cursor(music);
			// The Sfx group to a quarter over one second, pulled a tick at a time: each chunk of a pull (at most 480 frames)
			// plays at the ramp's pitch at its first frame.
			REQUIRE(engine->SetGroupPitch(AudioGroup::Sfx, 0.25f, 48000).has_value());
			CHECK(engine->GetGroupPitch(AudioGroup::Sfx) == 0.25f);
			double expected = 0.0;
			uint64_t pulled = 0;
			for (int tick = 0; tick < 75; ++tick)
			{
				for (uint64_t chunk : { 480ull, 320ull })
				{
					const double pitch = 1.0 + (0.25 - 1.0) * static_cast<double>(std::min<uint64_t>(pulled, 48000)) / 48000.0;
					expected += static_cast<double>(chunk) * pitch;
					pulled += chunk;
				}
				PullFresh(*engine, 800);
				if (tick == 29)
				{
					// Mid-ramp: the voices' pitches are their own times the group's, at the last chunk's first frame.
					const double group = 1.0 - 0.75 * (23680.0 / 48000.0);
					CHECK(engine->GetVoiceInfo(plain)->EffectivePitch == doctest::Approx(group).epsilon(1.0e-6));
					CHECK(engine->GetVoiceInfo(fast)->EffectivePitch == doctest::Approx(1.5 * group).epsilon(1.0e-6));
					CHECK(engine->GetVoiceInfo(music)->EffectivePitch == 1.0f);
				}
			}
			// A source's cursor advance over the pulled frames is the frames times its pitch times the group's, within a chunk's
			// step: a pitch reaching the voice at most a chunk (480 frames) late moves it by at most 480 x the ramp's span x
			// its own pitch (the resampler's read-ahead lags it by a few frames).
			const double chunkStep = 480.0 * (1.0 - 0.25);
			CHECK(std::abs(cursor(plain) - plainStart - expected) <= chunkStep);
			CHECK(std::abs(cursor(fast) - fastStart - 1.5 * expected) <= 1.5 * chunkStep);
			CHECK(cursor(music) - musicStart == doctest::Approx(60000.0).epsilon(0.0002));
			// The ramp ends exactly at its target.
			CHECK(engine->GetVoiceInfo(plain)->EffectivePitch == 0.25f);
			CHECK(engine->GetVoiceInfo(fast)->EffectivePitch == 0.375f);
			CHECK(engine->GetVoiceInfo(plain)->Settings.Pitch == 1.0f);

			// A change during a ramp starts from the pitch reached and counts its own frames from the call: back up to 1 over
			// 48,000 frames, then, 24,000 frames in (at 0.625), to 0.5 over 9,600.
			REQUIRE(engine->SetGroupPitch(AudioGroup::Sfx, 1.0f, 48000).has_value());
			for (int tick = 0; tick < 30; ++tick)
				PullFresh(*engine, 800);
			REQUIRE(engine->SetGroupPitch(AudioGroup::Sfx, 0.5f, 9600).has_value());
			PullFresh(*engine, 480);
			// The first chunk after the call plays at the pitch reached, never a jump to the earlier target or back to its start.
			const float reached = static_cast<float>(0.25 + 0.75 * (24000.0 / 48000.0));
			CHECK(engine->GetVoiceInfo(plain)->EffectivePitch == reached);
			CHECK(engine->GetVoiceInfo(fast)->EffectivePitch == doctest::Approx(1.5 * reached).epsilon(1.0e-6));
			// Mid-way through the new ramp (4,800 of its 9,600 frames at the last chunk's first frame), then exactly at its target.
			PullFresh(*engine, 4800);
			CHECK(engine->GetVoiceInfo(plain)->EffectivePitch == doctest::Approx(reached + (0.5 - reached) * (4800.0 / 9600.0)).epsilon(1.0e-6));
			PullFresh(*engine, 4800);
			CHECK(engine->GetVoiceInfo(plain)->EffectivePitch == 0.5f);
			CHECK(engine->GetVoiceInfo(fast)->EffectivePitch == 0.75f);
		}

		TEST_CASE("AudioEngine: a voice plays at its pitch times its group's, between MinAudioPitch and MaxAudioPitch")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000d2", MakeEffectsTone(220.0, 4.0));
			REQUIRE(engine->SetGroupPitch(AudioGroup::Sfx, 4.0f, 0).has_value());
			REQUIRE(engine->SetGroupPitch(AudioGroup::Ui, MinAudioPitch, 0).has_value());
			REQUIRE(engine->SetGroupPitch(AudioGroup::Music, 2.0f, 0).has_value());
			// 8 x 4 plays at 16, reported as asked; 0.5 x 0.01 plays at MinAudioPitch.
			const AudioVoiceHandle high = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Pitch = 8.0f, .Loop = true } });
			CHECK(engine->GetVoiceInfo(high)->Settings.Pitch == 8.0f);
			CHECK(engine->GetVoiceInfo(high)->EffectivePitch == MaxAudioPitch);
			const AudioVoiceHandle low = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Group = AudioGroup::Ui, .Pitch = 0.5f, .Loop = true } });
			CHECK(engine->GetVoiceInfo(low)->EffectivePitch == MinAudioPitch);
			// A chained voice (an intro and its loop) plays at its pitch times its group's, the intro and the loop alike.
			const AudioClipHandle intro = RegisterWavClip(*engine, "00000000000000d3", MakeEffectsTone(330.0, 0.5));
			const AudioClipHandle loop = RegisterWavClip(*engine, "00000000000000d4", MakeEffectsTone(440.0, 2.0));
			const AudioVoiceHandle chained = PlayEffectsVoice(*engine,
				{ .Clip = intro, .Settings = { .Group = AudioGroup::Music, .Pitch = 0.75f, .Loop = true }, .Next = loop });
			CHECK(engine->GetVoiceInfo(chained)->EffectivePitch == 1.5f);
			PullFresh(*engine, 9600);
			const AudioVoiceInfo inIntro = *engine->GetVoiceInfo(chained);
			CHECK_FALSE(inIntro.InNext);
			CHECK(static_cast<double>(inIntro.CursorFrames) == doctest::Approx(14400.0).epsilon(0.001));
			PullFresh(*engine, 9600);
			const AudioVoiceInfo inLoop = *engine->GetVoiceInfo(chained);
			CHECK(inLoop.InNext);
			// 28,800 frames of the chain: the intro's 24,000, then 4,800 of the loop.
			CHECK(static_cast<double>(inLoop.CursorFrames) == doctest::Approx(4800.0).epsilon(0.005));
			CHECK(inLoop.EffectivePitch == 1.5f);
			// A voice moved to another group takes that group's pitch at once.
			REQUIRE(engine->SetVoiceSettings(high, { .Group = AudioGroup::Music, .Pitch = 8.0f, .Loop = true }).has_value());
			CHECK(engine->GetVoiceInfo(high)->EffectivePitch == MaxAudioPitch);
			REQUIRE(engine->SetVoiceSettings(high, { .Group = AudioGroup::Ambience, .Pitch = 3.0f, .Loop = true }).has_value());
			CHECK(engine->GetVoiceInfo(high)->EffectivePitch == 3.0f);
		}

		TEST_CASE("AudioEngine: a group at pitch 1 mixes bit for bit as before group pitch, and a group pitch ramp's capture is bit-identical across runs")
		{
			// Groups set to 1, and a group without voices pitched: the effect-free mix's digest, recorded before group pitch
			// existed (W56.1, main de62c070), is unchanged.
			const std::vector<float> atOne = CaptureEffectFreeMix([](AudioEngine& engine)
			{
				for (const AudioGroup group : { AudioGroup::Music, AudioGroup::Sfx, AudioGroup::Ui })
					REQUIRE(engine.SetGroupPitch(group, 1.0f, 0).has_value());
				REQUIRE(engine.SetGroupPitch(AudioGroup::Ambience, 0.5f, 4800).has_value());
			});
			CHECK(DigestSamples(atOne) == 0x18ae6f35196215f7ull);
			// Every group ramped down and back to 1 (over frame counts that no chunk divides), before the voices start: the
			// ramps end exactly at 1, so the voices mix as before.
			const std::vector<float> returned = CaptureEffectFreeMix([](AudioEngine& engine)
			{
				for (const AudioGroup group : { AudioGroup::Music, AudioGroup::Sfx, AudioGroup::Ui, AudioGroup::Ambience })
					REQUIRE(engine.SetGroupPitch(group, 0.37f, 4801).has_value());
				PullFresh(engine, 5000);
				for (const AudioGroup group : { AudioGroup::Music, AudioGroup::Sfx, AudioGroup::Ui, AudioGroup::Ambience })
					REQUIRE(engine.SetGroupPitch(group, 1.0f, 7333).has_value());
				PullFresh(engine, 8000);
			});
			CHECK(DigestSamples(returned) == 0x18ae6f35196215f7ull);

			// A ramp under voices, pulled in tick-sized and odd pulls, is the same capture in every run.
			const auto ramped = []()
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle music = RegisterWavClip(*engine, "00000000000000d5", MakeEffectsTone(220.0, 3.0, 44100, 2, 0.4), true);
				const AudioClipHandle hum = RegisterPcmClip(*engine, "00000000000000d6", MakeEffectsTone(110.0, 0.5, 22050, 1, 0.3));
				PlayEffectsVoice(*engine, { .Clip = music, .Settings = { .Group = AudioGroup::Music, .Volume = 0.6f, .Loop = true } });
				PlayEffectsVoice(*engine, { .Clip = hum, .Settings = { .Group = AudioGroup::Ambience, .Pitch = 1.3f, .Loop = true } });
				REQUIRE(engine->SetGroupPitch(AudioGroup::Music, 0.25f, 3 * 48000).has_value());
				REQUIRE(engine->SetGroupPitch(AudioGroup::Ambience, 0.5f, 47999).has_value());
				std::vector<float> capture;
				for (int tick = 0; tick < 100; ++tick)
					PullInto(*engine, 800, capture);
				PullInto(*engine, 4321, capture);
				REQUIRE(engine->SetGroupPitch(AudioGroup::Ambience, 2.0f, 333).has_value());
				for (int tick = 0; tick < 100; ++tick)
					PullInto(*engine, 777, capture);
				return capture;
			};
			const std::vector<float> first = ramped();
			CHECK(MeasureLeftRms(first, 0) > 0.01f);
			CHECK(first == ramped());
		}

		TEST_CASE("AudioEngine: SetMix sets every group's pitch at once and GetMix returns the targets")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			CHECK(engine->GetMix().Pitches == MakeDefaultAudioMix().Pitches);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000d7", MakeEffectsTone(220.0, 2.0));
			const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Loop = true } });
			REQUIRE(engine->SetGroupPitch(AudioGroup::Sfx, 0.5f, 48000).has_value());
			PullFresh(*engine, 9600);
			// GetMix reports the targets, never a ramp's progress.
			AudioMix mix = engine->GetMix();
			CHECK(mix.Pitches[std::to_underlying(AudioGroup::Sfx)] == 0.5f);
			CHECK(engine->GetVoiceInfo(voice)->EffectivePitch > 0.5f);
			// SetMix takes every pitch at once, ending the ramp: the next chunk plays at it.
			mix.Pitches = { 2.0f, 3.0f, 0.5f, 0.25f };
			REQUIRE(engine->SetMix(mix).has_value());
			CHECK(engine->GetMix().Pitches == mix.Pitches);
			PullFresh(*engine, 480);
			CHECK(engine->GetVoiceInfo(voice)->EffectivePitch == 3.0f);
			PullFresh(*engine, 48000);
			CHECK(engine->GetVoiceInfo(voice)->EffectivePitch == 3.0f);
			// A pitch out of range refuses the whole mix before any of it applies.
			for (const float pitch : { 0.0f, MinAudioPitch * 0.5f, MaxAudioPitch * 1.5f, std::numeric_limits<float>::quiet_NaN() })
			{
				AudioMix bad = MakeDefaultAudioMix();
				bad.Volumes[0] = 0.25f;
				bad.Pitches[std::to_underlying(AudioGroup::Ambience)] = pitch;
				CHECK(ErrorCodeOf(engine->SetMix(bad)) == ErrorCode::InvalidArgument);
			}
			CHECK(engine->GetMix() == mix);
			// The default mix: every group at 1.
			REQUIRE(engine->SetMix(MakeDefaultAudioMix()).has_value());
			PullFresh(*engine, 480);
			CHECK(engine->GetVoiceInfo(voice)->EffectivePitch == 1.0f);
		}

		TEST_CASE("AudioEngine: SetGroupPitch refuses an unknown group, a pitch outside MinAudioPitch to MaxAudioPitch and a ramp beyond MaxFadeFrames")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const float infinity = std::numeric_limits<float>::infinity();
			CHECK(ErrorCodeOf(engine->SetGroupPitch(static_cast<AudioGroup>(AudioGroupCount), 1.0f, 0)) == ErrorCode::InvalidArgument);
			for (const float pitch : { 0.0f, -1.0f, MinAudioPitch * 0.99f, MaxAudioPitch * 1.01f, nan, infinity })
				CHECK(ErrorCodeOf(engine->SetGroupPitch(AudioGroup::Sfx, pitch, 0)) == ErrorCode::InvalidArgument);
			CHECK(ErrorCodeOf(engine->SetGroupPitch(AudioGroup::Sfx, 0.5f, AudioEngine::MaxFadeFrames + 1)) == ErrorCode::InvalidArgument);
			CHECK(engine->GetGroupPitch(AudioGroup::Sfx) == 1.0f);
			// The bounds themselves, and the longest ramp, are accepted.
			CHECK(engine->SetGroupPitch(AudioGroup::Sfx, MinAudioPitch, 0).has_value());
			CHECK(engine->SetGroupPitch(AudioGroup::Ui, MaxAudioPitch, AudioEngine::MaxFadeFrames).has_value());
			CHECK(engine->GetGroupPitch(AudioGroup::Sfx) == MinAudioPitch);
			CHECK(engine->GetGroupPitch(AudioGroup::Ui) == MaxAudioPitch);
		}

		TEST_CASE("AudioEngine: while the device reads, a group pitch ramp steps at each Update by the frames it read")
		{
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs, AudioDeviceKind::Null);
			REQUIRE(engine->GetTimeSource() == AudioTimeSource::Device);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000d8", MakeEffectsTone(220.0, 1.0));
			const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Pitch = 2.0f, .Loop = true } });
			// The ramp counts the device's frames from the call: its mark lies between these two reads.
			const uint64_t markLow = engine->GetStats().DeviceReadFrames;
			REQUIRE(engine->SetGroupPitch(AudioGroup::Sfx, 0.5f, 48000).has_value());
			const uint64_t markHigh = engine->GetStats().DeviceReadFrames;
			const auto groupPitch = [](uint64_t frames)
			{
				return 1.0 - 0.5 * static_cast<double>(std::min<uint64_t>(frames, 48000)) / 48000.0;
			};
			float previous = 2.0f;
			double now = 0.0;
			const bool ended = Test::WaitUntil([&]()
			{
				const uint64_t before = engine->GetStats().DeviceReadFrames;
				now += 0.001;
				engine->Update(now, 0.0);
				const uint64_t after = engine->GetStats().DeviceReadFrames;
				const float pitch = engine->GetVoiceInfo(voice)->EffectivePitch;
				// Stepped by the frames read since the ramp began, as of this Update (once per voice per Update).
				CHECK(pitch >= static_cast<float>(2.0 * groupPitch(after - markLow)) * 0.99999f);
				CHECK(pitch <= static_cast<float>(2.0 * groupPitch(before - std::min(before, markHigh))) * 1.00001f);
				// Never back up: each Update's pitch is at most the one before, whatever the scheduling.
				CHECK(pitch <= previous);
				previous = pitch;
				return pitch == 1.0f;
			});
			REQUIRE(ended);
			// It ended exactly at the target.
			CHECK(previous == 1.0f);
			CHECK(engine->GetGroupPitch(AudioGroup::Sfx) == 0.5f);
		}

		TEST_CASE("AudioEngine: a voice's gain ramps over AudioEffectRampFrames before the send split, and a gain of 1 copies exactly")
		{
			// A once-played 1 kHz tone; `gain` at its start, then (when given) a change to `to` at frame 4,800 and back to 1 at
			// frame 14,400 (pull boundaries, where the node takes its command).
			const auto capture = [](float startGain, std::optional<float> to, float wet = 0.0f)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000d9", MakeEffectsTone(1000.0, 1.0));
				REQUIRE(engine->SetReverb({ .RoomSize = 0.8f, .Wet = wet }, 0).has_value());
				const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip, .Settings = { .Gain = startGain } });
				std::vector<float> samples;
				PullInto(*engine, 4800, samples);
				if (to.has_value())
					REQUIRE(engine->SetVoiceSettings(voice, { .Gain = *to }).has_value());
				PullInto(*engine, 9600, samples);
				if (to.has_value())
					REQUIRE(engine->SetVoiceSettings(voice, { .Gain = 1.0f }).has_value());
				PullInto(*engine, 24000, samples);
				return samples;
			};
			const std::vector<float> unity = capture(1.0f, std::nullopt);
			const std::vector<float> changed = capture(1.0f, 0.3f);
			REQUIRE(unity.size() == changed.size());
			const auto ramp = [](double from, double to, uint64_t frame)
			{
				return static_cast<float>(from + (to - from) * static_cast<double>(frame) / static_cast<double>(AudioEffectRampFrames));
			};
			const double low = static_cast<double>(0.3f);
			for (size_t index = 0; index < unity.size(); ++index)
			{
				const uint64_t frame = index / AudioChannelCount;
				float expected = unity[index];
				if (frame >= 4800 && frame < 4800 + AudioEffectRampFrames)
					expected = unity[index] * ramp(1.0, low, frame - 4800 + 1);
				else if (frame >= 4800 + AudioEffectRampFrames && frame < 14400)
					expected = unity[index] * 0.3f;
				else if (frame >= 14400 && frame < 14400 + AudioEffectRampFrames)
					expected = unity[index] * ramp(low, 1.0, frame - 14400 + 1);
				if (changed[index] != expected)
				{
					FAIL_CHECK("frame " << frame << ": " << changed[index] << " != " << expected);
					break;
				}
			}
			// After the ramp back the voice copies exactly: bit for bit the unity capture.
			const size_t settled = static_cast<size_t>(14400 + AudioEffectRampFrames) * AudioChannelCount;
			CHECK(std::equal(unity.begin() + static_cast<std::ptrdiff_t>(settled), unity.end(), changed.begin() + static_cast<std::ptrdiff_t>(settled)));
			CHECK(MeasureLeftRms(unity, 16800) > 0.01f);
			// The gain applies before the send split: the reverb's share scales with it (a voice started at its gain, unramped).
			const std::vector<float> share = Subtract(capture(1.0f, std::nullopt, 1.0f), unity);
			const std::vector<float> quieter = Subtract(capture(0.25f, std::nullopt, 1.0f), capture(0.25f, std::nullopt));
			REQUIRE(MeasureLeftRms(share, 0) > 0.001f);
			CHECK(MeasureLeftRms(quieter, 0) / MeasureLeftRms(share, 0) == doctest::Approx(0.25f).epsilon(0.001));

			// A change during a ramp starts from the gain reached: 1 to 0.3 at frame 4,800, then to 0.6 at frame 6,000, 1,200
			// frames into the first ramp.
			const std::vector<float> retargeted = [&]()
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000d9", MakeEffectsTone(1000.0, 1.0));
				const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip });
				std::vector<float> samples;
				PullInto(*engine, 4800, samples);
				REQUIRE(engine->SetVoiceSettings(voice, { .Gain = 0.3f }).has_value());
				PullInto(*engine, 1200, samples);
				REQUIRE(engine->SetVoiceSettings(voice, { .Gain = 0.6f }).has_value());
				PullInto(*engine, 8400, samples);
				return samples;
			}();
			REQUIRE(retargeted.size() <= unity.size());
			const double reached = static_cast<double>(ramp(1.0, low, 1200));
			for (size_t index = static_cast<size_t>(6000) * AudioChannelCount; index < retargeted.size(); ++index)
			{
				const uint64_t frame = index / AudioChannelCount;
				const float gain = frame < 6000 + AudioEffectRampFrames ? ramp(reached, static_cast<double>(0.6f), frame - 6000 + 1) : 0.6f;
				if (retargeted[index] != unity[index] * gain)
				{
					FAIL_CHECK("retargeted frame " << frame << ": " << retargeted[index] << " != " << unity[index] * gain);
					break;
				}
			}

			// A gain-only command leaves a filter's ramp alone: a low-pass to 800 Hz from frame 4,800 and a gain to 0.5 at frame
			// 5,280, mid-way through the filter's ramp, sound as the filter alone times the gain's ramp, bit for bit.
			const auto filtered = [](bool gainChange)
			{
				VirtualFileSystem vfs;
				const EffectsTestEngine engine = CreateEffectsEngine(vfs);
				const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000d9", MakeEffectsTone(1000.0, 1.0));
				const AudioVoiceHandle voice = PlayEffectsVoice(*engine, { .Clip = clip });
				std::vector<float> samples;
				PullInto(*engine, 4800, samples);
				REQUIRE(engine->SetVoiceSettings(voice, { .Filter = { .LowPass = 800.0f } }).has_value());
				PullInto(*engine, 480, samples);
				if (gainChange)
					REQUIRE(engine->SetVoiceSettings(voice, { .Filter = { .LowPass = 800.0f }, .Gain = 0.5f }).has_value());
				PullInto(*engine, 9600, samples);
				return samples;
			};
			const std::vector<float> filterOnly = filtered(false);
			const std::vector<float> filterAndGain = filtered(true);
			REQUIRE(filterOnly.size() == filterAndGain.size());
			for (size_t index = 0; index < filterOnly.size(); ++index)
			{
				const uint64_t frame = index / AudioChannelCount;
				float expected = filterOnly[index];
				if (frame >= 5280 && frame < 5280 + AudioEffectRampFrames)
					expected = filterOnly[index] * ramp(1.0, static_cast<double>(0.5f), frame - 5280 + 1);
				else if (frame >= 5280 + AudioEffectRampFrames)
					expected = filterOnly[index] * 0.5f;
				if (filterAndGain[index] != expected)
				{
					FAIL_CHECK("filtered frame " << frame << ": " << filterAndGain[index] << " != " << expected);
					break;
				}
			}

			// Out of range: InvalidArgument.
			VirtualFileSystem vfs;
			const EffectsTestEngine engine = CreateEffectsEngine(vfs);
			const AudioClipHandle clip = RegisterWavClip(*engine, "00000000000000da", MakeEffectsTone(440.0, 0.5));
			for (const float gain : { -0.1f, 1.5f, std::numeric_limits<float>::quiet_NaN() })
				CHECK(ErrorCodeOf(engine->PlayVoice({ .Clip = clip, .Settings = { .Gain = gain } })) == ErrorCode::InvalidArgument);
			CHECK(engine->GetVoices().empty());
		}
	}

}
