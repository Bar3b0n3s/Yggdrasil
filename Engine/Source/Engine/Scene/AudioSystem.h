#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/AudioClipData.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/AudioPropagation.h"
#include "Engine/Scene/AudioReverbZones.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Components to voices (Architecture §10.2): the AudioSystem of one play session, the listener rule and the audio
// validation codes. Frozen by the M12 contract (Docs/Decisions/0015-m12-decisions.md); PlaySession owns one AudioSystem per
// session scene, replaced at each Scene.Load and Scene.Reload (none in Simulate mode, §5.6, and none without an AudioEngine;
// M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3F: an island's sources are that scene's), and calls it
// at the points the contract wired (Session/PlaySession.cpp).

namespace Engine {

	class AssetManager;
	class ConstEntity;
	class Entity;
	class PhysicsSystem;
	class Scene;

	// The voice priorities AudioSystem starts voices with (AudioVoiceDescription::Priority; the stealing rule of
	// AudioEngine.h): Sfx and Ui voices are stolen before music, so a burst of effects never silences the soundtrack.
	inline constexpr int32_t AudioSystemEffectPriority = 0; // Sfx and Ui sources and one-shots
	inline constexpr int32_t AudioSystemMusicPriority = 1;  // Music sources and one-shots (M40), and the session's music

	// One-shot requests (AudioSystem::PlayOneShot) one system admits between two Updates, that is in one frame (§5.7: the
	// frame's fixed steps, Update and LateUpdate all run before its AudioUpdate phase; requests made while no frame runs,
	// such as evaluations in a paused session, count toward the next frame). A later request in the frame fails with
	// InvalidState before any voice starts; a script gets it as a located error (Scripting/ScriptLimits.h). The voice pool
	// itself never holds more than MaxAudioVoices voices, and the system keeps only the handles of live one-shot voices.
	inline constexpr uint32_t MaxAudioOneShotsPerFrame = 1024;

	// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decisions 3F and 3H): the latest a source starts into its clip,
	// in seconds (AudioSourceEffects.StartOffset's range; AudioSource:Play's offset).
	inline constexpr float MaxAudioStartOffsetSeconds = 3600.0f;

	// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3C): a one-shot's options
	// (AudioSystem::PlayOneShot; Audio.PlayOneShot's OneShotOptions). Pitch: a multiplier of the clip's speed (finite, at
	// least MinAudioPitch; nullopt is 1); the voice plays at its pitch times its group's, the product clamped to MinAudioPitch
	// to MaxAudioPitch, as an AudioSource's Pitch. Occluded: whether a spatial one-shot is heard through walls (AudioSystem's
	// "Occlusion"; nullopt follows the project's switch, AudioOcclusionModel::Enabled); a non-spatial one never is. Filter:
	// the voice's own filter (cutoffs 0 or MinAudioFilterHz to MaxAudioFilterHz). Send: its reverb send, a multiplier of its
	// group's (0 to MaxAudioReverbSend). The defaults play a one-shot as before M72: at pitch 1, unfiltered, at its group's
	// send, occluded only where the project enables occlusion.
	struct AudioOneShotOptions
	{
		std::optional<float> Pitch{};
		std::optional<bool> Occluded{};
		AudioFilterSettings Filter{};
		float Send = 1.0f;
	};

	// The ranges of AudioOneShotOptions (InvalidArgument outside them), checked by PlayOneShot and by Audio.PlayOneShot before
	// the mixer, so a call is refused alike with or without an audio engine. Pure.
	[[nodiscard]] Status ValidateAudioOneShotOptions(const AudioOneShotOptions& options);

	// The validation codes of the audio system (§13.7), reported by EditorCore's ProjectValidator through
	// FindAudioSceneIssues.
	// Warning, not fixable: spatial AudioSources in a scene without a primary AudioListener and without a primary camera
	// (§10.2); they are heard from the origin.
	inline constexpr std::string_view AudioNoListenerCode = "AUDIO_NO_LISTENER";
	// Warning, fixable: several active primary AudioListeners; the first in canonical order is used (§5.3, §10.2). The fix
	// clears Primary on every later one.
	inline constexpr std::string_view AudioMultiplePrimaryListenersCode = "AUDIO_MULTIPLE_PRIMARY_LISTENERS";

	// Where the scene is heard from (SelectAudioListener).
	enum class AudioListenerSource : uint8_t
	{
		None,     // no listener and no primary camera: the origin, looking down -Z
		Listener, // the first active primary AudioListener in canonical order
		Camera    // the primary camera (the first active CameraComponent with Primary in canonical order)
	};

	struct AudioListenerSelection
	{
		AudioListenerSource Source = AudioListenerSource::None;
		UUID Entity{}; // the listener's or the camera's entity; invalid for None
		// Active AudioListeners with Primary (more than one raises AUDIO_MULTIPLE_PRIMARY_LISTENERS).
		uint32_t PrimaryListenerCount = 0;

		bool operator==(const AudioListenerSelection&) const = default;
	};

	// The listener rule of §10.2 over the scene's effectively enabled entities (HierarchyDisabledTag and DisabledTag
	// excluded) in canonical order. Pure; main thread (it reads the scene).
	[[nodiscard]] AudioListenerSelection SelectAudioListener(const Scene& scene);

	// One audio validation finding.
	struct AudioSceneIssue
	{
		std::string Code{}; // AudioNoListenerCode or AudioMultiplePrimaryListenersCode
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{}; // AUDIO_MULTIPLE_PRIMARY_LISTENERS: one issue per extra primary listener (each fixable); AUDIO_NO_LISTENER:
					   // the first spatial AudioSource in canonical order
		std::string Message{};
		std::string Hint{};
		bool AutoFixable = false;
	};

	// The audio checks of §13.7 over `scene` (enabled entities, canonical order). Pure; main thread.
	[[nodiscard]] std::vector<AudioSceneIssue> FindAudioSceneIssues(const Scene& scene);

	// The AudioEngine registration of a loaded clip (§10.1): Name is `handle` as 16 lowercase hex digits, Version `version`,
	// Format Pcm16 for AudioClipEncoding::Pcm16 (with its rate and channels) and Encoded otherwise, Stream as cooked, and
	// Bytes an aliasing pointer to clip->Bytes that keeps the AudioClipData alive. Asserts a non-null clip and a valid
	// handle. Pure.
	[[nodiscard]] AudioClipSource MakeAudioClipSource(AssetHandle handle, uint64_t version, const AssetRef<AudioClipData>& clip);

	struct AudioSystemSpecification
	{
		// The context's audio engine (a documented back-reference that outlives the system); never null (asserted).
		AudioEngine* Audio = nullptr;
		// The context's asset manager, through which clips load (GetOrPlaceholder<AudioClipData>, so a missing or failed clip
		// plays the silent clip and records its diagnostic once, §7.2, §10.4). Null: every clip is missing (silent), with one
		// warning per clip.
		AssetManager* Assets = nullptr;
		// M72 (decision 3G; AudioSystem's "Occlusion"): the session's physics, whose colliders occlude, and its occlusion model
		// (built from the project's Audio and Physics sections), documented back-references that outlive the system (the
		// session destroys the system before either). Either null leaves every voice unoccluded.
		const PhysicsSystem* Physics = nullptr;
		const AudioOcclusionModel* Occlusion = nullptr;
	};

	// The audio of one play scene (§10.2). Not copyable or movable; main thread only (§4.11).
	//
	// Sources. Every AudioSourceComponent of an effectively enabled entity may own one voice (a private runtime component,
	// AudioSourceRuntime of §5.3, defined in Scene/Private): created by Play, by PlayOnStart (at Start for the scene's sources,
	// at the first Update after the component exists for sources created later, through the scene registry's construct
	// signal) and released by Stop, by the voice reaching the end of a non-looping clip, by the component or entity being
	// destroyed (the destroy flush, §5.7 step 8, through the destroy signal) and by the entity becoming effectively
	// disabled (a PlayOnStart source starts again when it is enabled again). Every Update applies the component's fields to
	// its voice (Volume, Pitch, Loop, Spatial, MinDistance, MaxDistance, Attenuation, Rolloff, DopplerFactor, Group; a
	// changed Clip restarts a playing voice with the new clip) and, for spatial sources, the entity's pose as it is drawn:
	// the position and forward axis (-Z, §5.2) of its rendered world matrix at the scene's interpolation alpha
	// (ComputeRenderedWorldMatrix; the current world matrix at alpha 1), and its velocity from that position's delta over
	// the frame's delta, so a body that physics moves in fixed steps is heard at its speed on every frame whatever the
	// number of steps the frame ran. The velocity is 0 for a zero delta, on the first frame, on the frame the pose stops
	// interpolating (the entity or an ancestor gained InterpolationResetTag: teleported, created or enabled, or first
	// written outside the fixed steps; a pose written outside them on every frame keeps its velocity) and for a move at or
	// above the speed of sound in one frame (a jump). Clips load through the asset manager and are registered with the
	// engine once per (handle, version) (MakeAudioClipSource); they are unregistered when the system is destroyed.
	// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3G): a source's AudioSourceEffects reaches its voice
	// with the other fields at every Update (its filter, a change ramping over AudioEffectRampFrames, and its reverb send),
	// and every start (Start, a pending PlayOnStart, Play, PlayAt, a changed Clip) seeks the voice to its start frame in the
	// clip's own frames: PlayAt's offset, else RandomStartOffset's Hash64(the entity's UUID, the clip's handle) modulo the
	// clip's frames, else StartOffset times the clip's rate, rounded; modulo the clip's frames for a looping source. A
	// once-played source whose frame is at or past its clip's end starts no voice (no error). A random offset draws from no
	// Random, so no hash or replay moves; an island's copies (M50) differ through their derived ids.
	//
	// Reverb (M56, decision 3G). Every Update, before the frame's pulls, blends the scene's effectively enabled
	// AudioReverbZones (canonical order, counted in EntitiesVisited, M43's rule) at the listener's heard position (the pose
	// of "Listener") with BlendAudioReverbZones (Scene/AudioReverbZones.h) and sets the engine's reverb over
	// AudioEffectRampFrames (Start: at once). An island's zones are entities of the session's scene: they join the blend at
	// the Update after their activation and leave it at their unload's destroy flush. Presentation only: it follows the
	// frame's interpolation alpha, so no script reads it; test runs (Test.GetReverb) and audio.stats do.
	//
	// Listener. Every Update sets the engine's listener from SelectAudioListener: the entity's rendered position, forward
	// (-Z) and up (+Y) axes and velocity, by the rules of the sources, or the origin pose for AudioListenerSource::None.
	//
	// One-shots (§11.5 Audio.PlayOneShot). Non-spatial without a position, spatial at the position (default
	// AudioSpatialization) otherwise; group Sfx unless one is given; the priority of their group, as a source's (M40,
	// Docs/Decisions/0057-m40-music.md decision 13: AudioSystemMusicPriority in the Music group, so a stinger is never stolen
	// by effects, AudioSystemEffectPriority otherwise); at their options' pitch, filter and send (M72, AudioOneShotOptions);
	// occluded as its options say (see "Occlusion"); released when they end.
	// At most MaxAudioOneShotsPerFrame requests per frame. The handles of one-shot voices that ended or were stolen are
	// dropped at every request and every Update, so the system tracks at most MaxAudioVoices of them.
	//
	// Pause and stop (§10.2). SetPaused(true) pauses every voice of the system (sources and one-shots; new voices start
	// paused) and SetPaused(false) resumes them where they were; both are idempotent. M35's SetWorldPaused(true) does the
	// same for the world's voices, those of every group but Music and Ui (the Sfx and Ambience groups'; M40,
	// Docs/Decisions/0057-m40-music.md decision 14, amending ADR 0050 decision 3: music and stingers sound under a pause
	// menu, and a group added later is held unless it is listed as playing on), whose group (a source's Group field as last
	// applied, a one-shot's group) decides, and SetWorldPaused(false) resumes them; a voice is paused while either pause or
	// its source's own Pause holds it. Destroying the system is Stop: every voice it started is released, its clips
	// unregistered, the engine's mix restored (see "Mixer") and the reverb set dry.
	//
	// Mixer (§11.5 Audio.SetGroupVolume and GetGroupVolume, bound to scripts in M13; M56's SetGroupFilter and SetGroupSend;
	// M72's SetGroupPitch). The mix a game sets belongs to its session: InitializeMix records the engine's whole AudioMix
	// (every group's volume, filter, send and pitch) and sets the default one (MakeDefaultAudioMix, its filters' and the
	// reverb's state cleared), so every session (and every FeatureTest capture) starts from the same mix whatever the editor
	// or an earlier session left; the setters set the engine's group; destroying the system restores the recorded mix
	// (nothing before InitializeMix), so Stop leaves the editor's mixer as it was. A scene replacement hands the recorded mix
	// to the new scene's system (TakeMix, AdoptMix; M28), so the mix lasts the whole session: a group's pitch, and a pitch
	// ramp in progress, go on through Scene.Load and Scene.Reload. The Master volume is the host's
	// (AudioEngine::SetMasterVolume) and never the session's.
	//
	// Occlusion (M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3G; Architecture §10.2 "Sound
	// through walls"). An occluded voice is a spatial one whose source's AudioOcclusion says Occluded (a one-shot's options'
	// Occluded), or, without that, the model's Enabled; non-spatial voices, and the session's music, never are, and without
	// the specification's Physics and Occlusion none is. Every Update, after the listener and the reverb, one pass (the
	// profiler zone "AudioSystem::UpdateOcclusion") builds the model's AudioPropagationGraph once at the listener's heard
	// position with the heard poses (AudioPoseRule::Heard), then computes each occluded voice's AudioPropagation from its
	// heard position, its own body and the listener's left out; each source's settings update then plays it: its filter's
	// low-pass the lower non-zero of its AudioSourceEffects' and the propagation's, its Gain (AudioVoiceSettings::Gain, ramped
	// by the voice node over AudioEffectRampFrames) the propagation's, and, on a portal path, its position the propagation's
	// (the doorway's direction at the path's length) with no velocity. A voice that starts (a source's start, a one-shot) is
	// given its propagation in its description, so its first frame is already muffled: from the graph of the last Update (or
	// Start), built again when the scene's structure changed since. A one-shot keeps its position and is refreshed by the pass
	// while it plays. The propagation is presentation, like the heard poses: never hashed and never read by scripts (the
	// gameplay queries compute their own from the simulation's transforms); Test.GetAudioSource and audio.stats read it
	// through GetVoiceOcclusion. A propagation that fails (a point beyond MaxPhysicsCoordinate) leaves its voice unoccluded,
	// with one warning per system.
	class AudioSystem
	{
	public:
		// Connects to `scene`'s construct and destroy signals of AudioSourceComponent; starts nothing (Start does). `scene`
		// is a documented back-reference that outlives the system (the session destroys the system first).
		AudioSystem(Scene& scene, const AudioSystemSpecification& specification);
		~AudioSystem();

		AudioSystem(const AudioSystem&) = delete;
		AudioSystem& operator=(const AudioSystem&) = delete;

		// Idempotently acquire/reset the session mix before script callbacks can read or write it. Starts no voices.
		// Start calls this for standalone users; PlaySession calls it before OnCreate/OnStart. Destruction restores it
		// even if startup never reaches Start. The host must retire the previous mixer owner before this call.
		void InitializeMix();
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 9): the session's mix across a scene replacement. TakeMix hands
		// over the volumes InitializeMix recorded before the session (nullopt when it never ran) and leaves the engine's current
		// group volumes, the session's, in place: this system then restores nothing when it is destroyed. AdoptMix makes `recorded`
		// this system's recorded volumes without touching the engine's, as if InitializeMix had recorded them, so the new
		// scene's system restores them at the session's end and a volume a script set before Scene.Load or Scene.Reload holds.
		[[nodiscard]] std::optional<AudioMix> TakeMix();
		void AdoptMix(const AudioMix& recorded);

		// Session setup (§5.6: "PlayOnStart audio starts"): initializes the mix if needed, plays every
		// PlayOnStart source of an effectively enabled entity, in canonical order, and sets the listener. Called once, at the
		// end of PlaySession::Activate (also called by Create).
		void Start();

		// §5.7 frame phase step 3 (PlaySessionPhase::AudioUpdate), after the frame's TransformSystem::Update: listener, source
		// fields, positions, directions and velocities, pending PlayOnStart sources, released finished voices.
		// `deltaSeconds` is the frame's (scaled) delta, finite and >= 0 (asserted).
		void Update(double deltaSeconds);

		// Play-mode pause (§10.2; PlaySession::SetPaused).
		void SetPaused(bool paused);
		[[nodiscard]] bool IsPaused() const;
		// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 3): the world pause's hold on the world's voices, the Sfx
		// and Ambience groups' since M40 (decision 14) and M56 (PlaySession while its world is paused with the sounds choice
		// Pause; see "Pause and stop").
		void SetWorldPaused(bool paused);
		[[nodiscard]] bool IsWorldPaused() const;

		// The AudioSource methods of §11.5 (bound to scripts in M13), for an effectively enabled entity of this system's scene
		// with an AudioSourceComponent. Play restarts a playing source from the start; Stop releases its voice; Pause and
		// Resume keep its cursor (a paused source stays paused across SetPaused(false)). Errors: InvalidArgument for an entity
		// without an AudioSourceComponent or of another scene; InvalidState for a disabled entity (Play, Resume); the engine's
		// errors (Play; a missing clip plays the silent clip, §7.2). Stop, Pause and Resume of a source that does not play
		// succeed and change nothing.
		[[nodiscard]] Status Play(Entity entity);
		[[nodiscard]] Status Stop(Entity entity);
		[[nodiscard]] Status Pause(Entity entity);
		[[nodiscard]] Status Resume(Entity entity);
		// True while the source's voice exists and is not paused by Pause (SetPaused does not change it).
		[[nodiscard]] bool IsPlaying(ConstEntity entity) const;
		// M56 (§11.5 AudioSource:Play(offset)): Play, the voice starting `offsetSeconds` into its clip (rounded to its frame,
		// modulo the clip for a looping source; past a once-played clip's end no voice starts), over the source's own
		// offsets. Errors: as Play; InvalidArgument for an offset that is not finite, below 0 or above
		// MaxAudioStartOffsetSeconds.
		[[nodiscard]] Status PlayAt(Entity entity, double offsetSeconds);
		// M56: the engine's snapshot of the voice of the source on `entity` (its handle, cursor, length, start frame and
		// effects), nullopt without one (Test.GetAudioSource).
		[[nodiscard]] std::optional<AudioVoiceInfo> GetSourceVoice(ConstEntity entity) const;

		// §11.5 Audio.PlayOneShot(clip, position?, volume?, group?, options?) (see "One-shots"; M72: `options`). Errors:
		// InvalidArgument for a null clip handle, a volume that is not finite or below 0, a non-finite position, or options
		// outside AudioOneShotOptions' ranges; InvalidState once MaxAudioOneShotsPerFrame requests with valid arguments were
		// admitted since the last Update (each counts, whether or not its voice started); the engine's errors (a full pool of
		// higher-priority voices). A missing clip, or an asset of another type, plays the silent clip and records its
		// diagnostic once (§7.2).
		[[nodiscard]] Result<AudioVoiceHandle> PlayOneShot(AssetHandle clip, const std::optional<glm::vec3>& position, float volume = 1.0f,
			AudioGroup group = AudioGroup::Sfx, const AudioOneShotOptions& options = {});

		// §11.5 Audio.SetGroupVolume(group, volume) (see "Mixer"): the engine's linear volume of `group` for the rest of the
		// session. Errors: InvalidArgument for a volume that is not finite or below 0.
		[[nodiscard]] Status SetGroupVolume(AudioGroup group, float volume);
		// §11.5 Audio.GetGroupVolume(group): the engine's current volume of `group` (1 immediately after InitializeMix).
		[[nodiscard]] float GetGroupVolume(AudioGroup group) const;
		// M56, §11.5 Audio.SetGroupFilter(group, filter): the engine's filter of `group` for the rest of the session, reached
		// over `seconds` (rounded to frames at 48 kHz). Errors: InvalidArgument for an unknown group, a ramp that is not
		// finite, below 0 or longer than AudioEngine::MaxFadeFrames frames, and the engine's (a cutoff out of range).
		[[nodiscard]] Status SetGroupFilter(AudioGroup group, const AudioFilterSettings& filter, double seconds);
		// The filter `group` goes to (AudioEngine::GetGroupFilter; off immediately after InitializeMix).
		[[nodiscard]] AudioFilterSettings GetGroupFilter(AudioGroup group) const;
		// M56, §11.5 Audio.SetGroupSend and GetGroupSend: the engine's reverb send of `group` (0 to 1). Errors: the engine's.
		[[nodiscard]] Status SetGroupSend(AudioGroup group, float send);
		[[nodiscard]] float GetGroupSend(AudioGroup group) const;
		// M72, §11.5 Audio.SetGroupPitch(group, pitch, seconds): the engine's pitch of `group` for the rest of the session
		// (AudioEngine.h "Group pitch"), reached linearly over `seconds` (rounded to frames at 48 kHz). Errors: InvalidArgument
		// for an unknown group, a ramp that is not finite, below 0 or longer than AudioEngine::MaxFadeFrames frames, and the
		// engine's (a pitch outside MinAudioPitch to MaxAudioPitch).
		[[nodiscard]] Status SetGroupPitch(AudioGroup group, float pitch, double seconds);
		// The pitch `group` goes to (AudioEngine::GetGroupPitch; 1 immediately after InitializeMix).
		[[nodiscard]] float GetGroupPitch(AudioGroup group) const;
		// M56 (see "Reverb"): the listener's reverb of the last Start or Update, and the zones it blends.
		[[nodiscard]] const AudioReverbBlend& GetReverb() const;

		// The listener the last Start or Update used.
		[[nodiscard]] const AudioListenerSelection& GetListener() const;
		// M72 (see "Occlusion"): the propagation the occluded voice `voice` (a source's or a one-shot's of this system) plays
		// now, as its start or the last Update computed it; nullopt for a voice that is not occluded, not this system's or gone.
		[[nodiscard]] std::optional<AudioPropagation> GetVoiceOcclusion(AudioVoiceHandle voice) const;
	private:
		// The scene and engine back-references, the signal connections, the registered clips by (handle, version), the
		// one-shot voices and this frame's request count, the pause state, the group volumes InitializeMix recorded and the
		// last listener (AudioSystem.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

	// "None", "Listener", "Camera"; "Unknown" outside the enum (asserted).
	[[nodiscard]] std::string_view AudioListenerSourceToString(AudioListenerSource source);

}
