#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string_view>

// The vocabulary of the audio module (Architecture §10), shared by the AudioEngine, the AudioSource component (Scene), the
// AudioSystem and automation: the mixing format, the voice limit, the mixer groups, the distance-attenuation models and the
// poses a listener and a spatial voice are heard at; since M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md
// decisions 3A and 3E) the Ambience group, the filters, the reverb and the session's mix (§10.1 "Effects"); since M72
// (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3A) the largest pitch and the mix's group pitches.
// Header-only; frozen by the M12 contract (Docs/Decisions/0015-m12-decisions.md), M56's and M72's additions reviewed. No
// miniaudio type appears here or in any other public audio header (§3 rule 3).

namespace Engine {

	// The engine's mixing format (§10.1): ma_engine always runs at 48 kHz, 2 channels (f32), in every mode, and the
	// engine-owned device plays that format (miniaudio converts to the native one).
	inline constexpr uint32_t AudioSampleRate = 48000;
	inline constexpr uint32_t AudioChannelCount = 2;
	// The voice pool (§10.1: a HandlePool<Voice> of 64 ma_sounds).
	inline constexpr uint32_t MaxAudioVoices = 64;
	// Clips up to this length decode at load (MA_SOUND_FLAG_DECODE); longer ones stream (MA_SOUND_FLAG_STREAM) through the
	// AudioVfs (§10.1). AudioImporter's Auto mode applies it (§7.4: "Stream setting defaults to true above 10 s").
	inline constexpr double MaxDecodedClipSeconds = 10.0;
	// The smallest attenuation distance, in metres (AudioSource MinDistance and MaxDistance, ADR 0006 decision 9), so a
	// distance model never divides zero by zero.
	inline constexpr float MinAudioDistance = 0.01f;
	// The smallest playback pitch, a multiplier of the clip's speed (AudioSource Pitch).
	inline constexpr float MinAudioPitch = 0.01f;
	// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3A): the largest pitch a voice plays at, its
	// own pitch times its group's (AudioEngine.h "Group pitch"), and the largest group pitch. miniaudio turns a voice's
	// resampling ratio into a 32-bit fixed-point rate, which this bound keeps in range (AudioEngine.h "Pitch and Doppler
	// bounds").
	inline constexpr float MaxAudioPitch = 16.0f;

	// Registry enum "Attenuation" (§5.3, §10.2): how a spatial sound's volume falls off with distance. Moved here from
	// Scene/Components/AudioSourceComponent.h by the M12 contract, so the ECS-agnostic engine and the component share one
	// type; names and values unchanged (the component and its registration still use it). None keeps the sound positioned
	// (panned and Doppler-shifted) without any distance falloff: the engine maps it to miniaudio's inverse model with a
	// rolloff of 0, because miniaudio's own "none" model turns spatialization off entirely.
	enum class Attenuation : uint8_t
	{
		None,
		Inverse,
		Linear,
		Exponential
	};

	// Registry enum "AudioGroup" (§10.1): the mixer group a voice plays in. The groups are ma_sound_groups under the Master
	// group (Master -> Music, Sfx, Ui, Ambience, each through its filter); Master is their common parent, not a group a voice
	// plays in. Moved here from Scene/Components/AudioSourceComponent.h like Attenuation. M56 appends Ambience (environmental
	// loops with their own volume; written by name, so no scene changes; ADR 0076 decision 3A).
	enum class AudioGroup : uint8_t
	{
		Music,
		Sfx,
		Ui,
		Ambience
	};

	// The number of AudioGroup values, for per-group arrays indexed by std::to_underlying(group).
	inline constexpr uint32_t AudioGroupCount = 4;

	// "None", "Inverse", "Linear", "Exponential" (the registry spelling); "Unknown" for a value outside the enum.
	[[nodiscard]] constexpr std::string_view AttenuationToString(Attenuation attenuation)
	{
		switch (attenuation)
		{
			case Attenuation::None:        return "None";
			case Attenuation::Inverse:     return "Inverse";
			case Attenuation::Linear:      return "Linear";
			case Attenuation::Exponential: return "Exponential";
		}
		return "Unknown";
	}

	// "Music", "Sfx", "Ui", "Ambience" (the registry spelling); "Unknown" for a value outside the enum.
	[[nodiscard]] constexpr std::string_view AudioGroupToString(AudioGroup group)
	{
		switch (group)
		{
			case AudioGroup::Music:    return "Music";
			case AudioGroup::Sfx:      return "Sfx";
			case AudioGroup::Ui:       return "Ui";
			case AudioGroup::Ambience: return "Ambience";
		}
		return "Unknown";
	}

	// How a spatial voice is attenuated and Doppler-shifted (§10.2): the AudioSource fields of the same names, applied with
	// ma_sound_set_attenuation_model, _set_min_distance, _set_max_distance, _set_rolloff and _set_doppler_factor. Valid
	// values (AudioEngine checks them, InvalidArgument otherwise): every float finite; MinAudioDistance <= MinDistance <=
	// MaxDistance; Rolloff >= 0; DopplerFactor >= 0 (0 disables the Doppler shift).
	struct AudioSpatialization
	{
		Attenuation Model = Attenuation::Inverse;
		float MinDistance = 1.0f;  // metres: full volume within it
		float MaxDistance = 50.0f; // metres: no further attenuation beyond it
		float Rolloff = 1.0f;      // how quickly the model falls off (1 is the model's own rate)
		float DopplerFactor = 1.0f;

		bool operator==(const AudioSpatialization&) const = default;
	};

	// Where the scene is heard from (§10.2; ma_engine_listener_set_position, _set_direction, _set_world_up and
	// _set_velocity of listener 0): world space, right-handed, +Y up, metres and metres per second (§5.2 conventions). Forward
	// and Up need not be normalized; both must be finite and non-zero and must not be parallel (AudioEngine::SetListener
	// checks it). The default hears from the origin looking down -Z, like a camera without a transform.
	struct AudioListenerPose
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 Forward{ 0.0f, 0.0f, -1.0f };
		glm::vec3 Up{ 0.0f, 1.0f, 0.0f };
		glm::vec3 Velocity{ 0.0f };

		bool operator==(const AudioListenerPose&) const = default;
	};

	// --- Effects (M56, §10.1 "Effects"; ADR 0076 decisions 3B and 3E) ---------------------------------------------------

	// A filter's cutoffs, in Hz: 0 is off, any other cutoff is MinAudioFilterHz to MaxAudioFilterHz. A section turned on or
	// off ramps from or to the edge on its side (MaxAudioFilterHz for a low-pass, MinAudioFilterHz for a high-pass).
	inline constexpr float MinAudioFilterHz = 10.0f;
	inline constexpr float MaxAudioFilterHz = 20000.0f;
	// The largest send of a voice: a multiplier of its group's send (AudioVoiceSettings::ReverbSend, AudioSourceEffects).
	inline constexpr float MaxAudioReverbSend = 4.0f;
	// The ramp of an effect change that names none, in frames at 48 kHz (50 ms): a voice's filter (SetVoiceSettings) and the
	// listener's reverb (AudioSystem's zones).
	inline constexpr uint64_t AudioEffectRampFrames = 2400;

	// A low-pass and a high-pass second-order section (Butterworth, Q = 1/sqrt(2)), low-pass first; 0 Hz is a section off.
	// Valid cutoffs (AudioEngine checks them, InvalidArgument otherwise): finite, 0 or MinAudioFilterHz to MaxAudioFilterHz.
	struct AudioFilterSettings
	{
		float LowPass = 0.0f;  // Hz
		float HighPass = 0.0f; // Hz

		bool operator==(const AudioFilterSettings&) const = default;
	};

	// The reverb (verblib's Freeverb): every value finite, 0 to 1. RoomSize is the decay, Damping the high frequencies' loss,
	// Width the stereo spread and Wet the level of the reverb's output (0 is exact silence).
	struct AudioReverbSettings
	{
		float RoomSize = 0.5f;
		float Damping = 0.5f;
		float Width = 1.0f;
		float Wet = 0.0f;

		bool operator==(const AudioReverbSettings&) const = default;
	};

	// The session's mix (§10.2; M28's mix with M56's effects): each group's linear volume (finite, >= 0), filter and reverb
	// send (finite, 0 to 1: how much of the group reaches the reverb), indexed by std::to_underlying(group). M72 (ADR 0096
	// decision 3A) appends each group's pitch (finite, MinAudioPitch to MaxAudioPitch; 1 unless set, so a mix built
	// without it keeps every group at its clips' speed): a multiplier of every voice of the group (AudioEngine.h "Group
	// pitch").
	struct AudioMix
	{
		std::array<float, AudioGroupCount> Volumes{};
		std::array<AudioFilterSettings, AudioGroupCount> Filters{};
		std::array<float, AudioGroupCount> Sends{};
		std::array<float, AudioGroupCount> Pitches{ 1.0f, 1.0f, 1.0f, 1.0f };

		bool operator==(const AudioMix&) const = default;
	};

	// The engine's mix at creation and a session's at its start: every volume 1, every filter off, the sends Music 0, Sfx 1,
	// Ui 0, Ambience 1 (the world's sounds echo, music and the interface stay dry), and every pitch 1.
	[[nodiscard]] constexpr AudioMix MakeDefaultAudioMix()
	{
		return AudioMix{ .Volumes = { 1.0f, 1.0f, 1.0f, 1.0f }, .Filters = {}, .Sends = { 0.0f, 1.0f, 0.0f, 1.0f }, .Pitches = { 1.0f, 1.0f, 1.0f, 1.0f } };
	}

}
