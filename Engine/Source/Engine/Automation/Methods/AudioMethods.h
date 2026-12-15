#pragma once

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioTypes.h"
#include "Engine/Automation/Methods/AutomationTypes.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <cstdint>
#include <string>
#include <vector>

// audio.stats (Architecture §13.5 observe domain: "voices with clip, position, volume, group"; in the Runtime subset), shared
// by the Editor and the Runtime (Engine/Automation/Methods, ADR 0012 decision 12). Frozen by the M12 contract
// (Docs/Decisions/0015-m12-decisions.md). Conventions as in MethodRegistry.h; the params are the shared NoParams.

namespace Engine {

	class AutomationMethodContext;
	class MethodRegistry;
	class TypeRegistry;

	// Registry struct "AudioVoiceSummary": one live voice of the host's AudioEngine.
	struct AudioVoiceSummary
	{
		std::string Voice{}; // the voice handle's value (Handle::GetValue) as 16 lowercase hex digits
		// The clip the voice plays: {id, path, type} through the host's asset manager when its registration name is an asset
		// handle (always, for AudioSystem and previews); the id alone otherwise.
		AssetSummary Clip{};
		// The AudioSource entity of the play scene that owns the voice (AudioVoiceInfo::Owner); empty for one-shots, previews
		// and an owner the play scene no longer has.
		EntitySummary Entity{};
		AudioGroup Group = AudioGroup::Sfx; // registry enum "AudioGroup"
		float Volume = 1.0f;
		float Pitch = 1.0f;
		bool Loop = false;
		bool Spatial = false;
		std::vector<float> Position{}; // [x, y, z] in metres for a spatial voice; empty for a non-spatial one
		bool Paused = false;
		bool Streamed = false;
		int32_t Priority = 0;
		uint32_t CursorFrames = 0; // the clip's own frames played so far (saturating, AutomationTypes.h)
		uint32_t LengthFrames = 0; // the clip's length in its own frames; 0 when not known yet
		// M40 (Docs/Decisions/0057-m40-music.md decision 7): the voice's level now, a multiplier of its volume
		// (AudioVoiceInfo::FadeVolume; 1 for a voice that never faded).
		float FadeVolume = 1.0f;
		// M40 (decision 12): the clip that follows the voice's clip (AudioVoiceInfo::NextClip, an intro's loop; empty for a
		// voice without one), and whether the voice plays it now (cursorFrames and lengthFrames are then its).
		AssetSummary Next{};
		bool InNext = false;
		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3I): the voice's own filter (Hz, 0 off), its reverb
		// send (a multiplier of its group's) and the clip frame it started at.
		float LowPass = 0.0f;
		float HighPass = 0.0f;
		float Send = 1.0f;
		uint32_t StartFrame = 0; // saturating, AutomationTypes.h
		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3J): the pitch it plays at, its own times
		// its group's within MinAudioPitch to MaxAudioPitch, before Doppler (AudioVoiceInfo::EffectivePitch).
		float EffectivePitch = 1.0f;
		// M72 (decision 3J): whether the play session's AudioSystem occludes the voice (AudioSystem::GetVoiceOcclusion) and, while
		// it does, the gain and low-pass (Hz, 0 none) its propagation gives it, the length of the path it is heard along
		// (metres) and the AudioPortal that path enters the listener's room through (empty for the direct path); 1, 0, 0 and
		// empty for a voice that is not occluded.
		bool Occluded = false;
		float OcclusionGain = 1.0f;
		float OcclusionLowPass = 0.0f;
		float OcclusionDistance = 0.0f;
		EntitySummary OcclusionPortal{};
	};

	// Registry struct "AudioMusicSummary" (M40, decision 7): the play session's music (Scene/SessionMusic.h). Empty (no clip,
	// volume 0, loop false, no voices) without a request and outside a Play session.
	struct AudioMusicSummary
	{
		// The current request (Audio.GetMusic): its clip, intro (empty for none), volume and loop.
		AssetSummary Clip{};
		AssetSummary Intro{};
		float Volume = 0.0f;
		bool Loop = false;
		// The current request's voice handle as 16 lowercase hex digits (AudioVoiceSummary::Voice); empty when it ended or
		// could not start.
		std::string Voice{};
		// The voices fading out to their release, oldest first.
		std::vector<std::string> FadingVoices{};
	};

	// Registry struct "AudioGroupVolume": one mixer group's linear volume; M56: its filter (Hz, 0 off; the request) and its
	// reverb send; M72: its pitch (the request, never a ramp's progress).
	struct AudioGroupVolume
	{
		AudioGroup Group = AudioGroup::Sfx;
		float Volume = 1.0f;
		float LowPass = 0.0f;
		float HighPass = 0.0f;
		float Send = 0.0f;
		float Pitch = 1.0f;
	};

	// Registry struct "AudioReverbZoneWeight" (M56): a zone of the listener's reverb and its weight at the listener.
	struct AudioReverbZoneWeight
	{
		EntitySummary Entity{};
		float Weight = 0.0f;
	};

	// Registry struct "AudioReverbSummary" (M56): the engine's reverb (the target it goes to) and the zones the play session's
	// AudioSystem blended at its last update (empty outside play).
	struct AudioReverbSummary
	{
		float RoomSize = 0.5f;
		float Damping = 0.5f;
		float Width = 1.0f;
		float Wet = 0.0f;
		std::vector<AudioReverbZoneWeight> Zones{};
	};

	// audio.stats {} (NoParams): the host's audio engine as AudioEngine::GetStats, GetVoices and the group volumes report it.
	struct AudioStatsResult
	{
		AudioDeviceState DeviceState = AudioDeviceState::None; // registry enum "AudioDeviceState"
		std::string DeviceName{};                              // empty without a device
		AudioTimeSource TimeSource = AudioTimeSource::Host;    // registry enum "AudioTimeSource"
		uint32_t SampleRate = AudioSampleRate;
		float MasterVolume = 1.0f;
		std::vector<AudioGroupVolume> Groups{}; // Music, Sfx, Ui, Ambience
		uint32_t VoiceCount = 0;
		uint32_t VoiceCapacity = MaxAudioVoices;
		uint32_t StolenVoices = 0;               // since the engine started (saturating)
		uint32_t PulledFrames = 0;               // frames the engine pulled itself (saturating)
		uint32_t DeviceReadFrames = 0;           // frames the device read from the engine (saturating)
		std::vector<AudioVoiceSummary> Voices{}; // by start order (oldest first)
		AudioMusicSummary Music{};               // M40: the play session's music
		// M56: how many times an effect node found a non-finite sample and reset since the engine started (saturating), and the
		// reverb.
		uint32_t EffectResets = 0;
		AudioReverbSummary Reverb{};
	};

	namespace Automation {

		// audio.stats. Works in Edit mode (previews only) and while playing (the session's voices with their entities, the
		// play scene's, and the session's music). Errors: Unsupported "this host has no audio engine" when
		// AutomationMethodContext::GetAudioEngine is null.
		[[nodiscard]] Result<AudioStatsResult> AudioStats(AutomationMethodContext& context, const NoParams& params);

	}

	// Registers the enums AudioDeviceState and AudioTimeSource and the structs above (AudioGroup is the components' enum,
	// registered with them).
	void RegisterAudioMethodTypes(TypeRegistry& registry);

	// Registers audio.stats: read-only, AllowedInBatch, available in the Runtime (§13.5 Runtime subset), not a tool (§13.8:
	// reached through engine_call).
	void RegisterAudioMethods(MethodRegistry& methods);

}
