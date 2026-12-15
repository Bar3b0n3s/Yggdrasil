#include "EnginePCH.h"
#include "Engine/Scene/AudioSystem.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioOcclusionComponent.h"
#include "Engine/Scene/Components/AudioReverbZoneComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/AudioSourceEffectsComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/AudioClipRegistry.h"
#include "Engine/Scene/Private/AudioSourceRuntime.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <utility>
#include <vector>

// Scene is a simulation-path module (§4.12): nothing here uses a CRT transcendental function. Audio is not simulated
// state, so nothing here reaches the state hash either; AudioSourceRuntime is a runtime-only component.

namespace Engine {

	namespace {

		// The speed of sound in air in metres per second (the engine's Doppler model uses the same): a world position that
		// moves this fast or faster in one frame jumped (ComputeVelocity).
		constexpr double MaxSourceSpeed = 343.3;

	}

	namespace Utils {

		static bool IsFiniteVector(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		static bool IsValidAudioGroup(AudioGroup group)
		{
			return std::to_underlying(group) < AudioGroupCount;
		}

		static bool IsEffectivelyEnabled(ConstEntity entity)
		{
			return !entity.HasComponent<HierarchyDisabledTag>();
		}

		// Where the entity is heard: its rendered world matrix at the scene's interpolation alpha (ComputeRenderedWorldMatrix,
		// §5.2), over the world matrices the frame phase computed (TransformSystem::Update runs before AudioSystem::Update,
		// §5.7; the chain walk for an entity it did not see yet). Physics and FixedUpdate scripts move entities only inside
		// the fixed steps, of which a frame runs 0 to MaxStepsPerFrame; the rendered pose moves with the frame's time, so a
		// body at a constant speed is heard at that speed on every frame, where it is drawn. Outside the frame phase (Start,
		// the AudioSource methods called from the fixed step) and outside play the alpha is 1: the current world matrix.
		static glm::mat4 GetHeardWorldMatrix(ConstEntity entity)
		{
			return ComputeRenderedWorldMatrix(entity, entity.GetScene()->GetInterpolationAlpha());
		}

		// Whether the entity or an ancestor has InterpolationResetTag (§5.2): its rendered pose is its current world pose this
		// frame, because it was teleported, created or enabled since the last fixed step, or written outside the fixed steps.
		static bool HasInterpolationReset(ConstEntity entity)
		{
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (current.HasComponent<InterpolationResetTag>())
					return true;
			}
			return false;
		}

		// Whether a pose sampled now (`reset`: HasInterpolationReset) continues the one sampled last (`hadPosition`,
		// `wasReset`) as motion. A pose that stops interpolating jumped to the entity's current pose (a teleport, a respawn, a
		// write at the automation safe point): measured across that jump, its Doppler shift would chirp every voice for a
		// frame. A pose that stays reset is being written outside the fixed steps on every frame (a camera that follows a
		// body in a script's OnLateUpdate, a mover in OnUpdate), which is motion.
		static bool ContinuesPose(bool hadPosition, bool wasReset, bool reset)
		{
			return hadPosition && (!reset || wasReset);
		}

		// `axis` normalized, or `fallback` for a zero or non-finite axis (a degenerate world matrix written by a runtime system).
		static glm::vec3 NormalizeOr(const glm::vec3& axis, const glm::vec3& fallback)
		{
			const float length = glm::length(axis);
			if (!std::isfinite(length) || length <= 0.0f)
				return fallback;
			return axis / length;
		}

		// The entity's forward axis (-Z, §5.2) in world space, normalized.
		static glm::vec3 GetWorldForward(const glm::mat4& world)
		{
			return NormalizeOr(-glm::vec3(world[2]), glm::vec3(0.0f, 0.0f, -1.0f));
		}

		// The velocity of a rendered world position that moved from `previous` over `deltaSeconds`; zero without a previous
		// position (see ContinuesPose) or for a zero delta (§10.2: "velocity from the transform delta"), and zero for a move
		// at or above the speed of sound, which is a jump rather than motion (a camera cut or a respawn that ContinuesPose
		// cannot tell: an entity written outside the fixed steps on every frame, or one teleported in a fixed step followed
		// by another in the same frame): its Doppler shift would chirp every voice for a frame.
		static glm::vec3 ComputeVelocity(const glm::vec3& position, const glm::vec3& previous, bool hasPrevious, double deltaSeconds)
		{
			if (!hasPrevious || deltaSeconds <= 0.0)
				return glm::vec3(0.0f);
			const glm::vec3 velocity = (position - previous) / static_cast<float>(deltaSeconds);
			if (!IsFiniteVector(velocity))
				return glm::vec3(0.0f);
			const double speedSquared = glm::dot(glm::dvec3(velocity), glm::dvec3(velocity));
			if (speedSquared >= MaxSourceSpeed * MaxSourceSpeed)
				return glm::vec3(0.0f);
			return velocity;
		}

		// `value` when it is finite and at least `minimum`, else `minimum` (or `fallback` for a non-finite value).
		static float ClampFiniteAbove(float value, float minimum, float fallback)
		{
			if (!std::isfinite(value))
				return fallback;
			return std::max(value, minimum);
		}

		// M56: a filter cutoff in the engine's range: off for 0, a negative or a non-finite value, else MinAudioFilterHz to
		// MaxAudioFilterHz.
		static float ClampCutoff(float cutoff)
		{
			if (!std::isfinite(cutoff) || cutoff <= 0.0f)
				return 0.0f;
			return std::clamp(cutoff, MinAudioFilterHz, MaxAudioFilterHz);
		}

		// The engine settings of an AudioSource and its AudioSourceEffects (M56; null without one) (§10.2). Registry
		// validation keeps authored values in range; values a runtime system wrote directly are clamped into the engine's
		// ranges (AudioTypes.h) instead of failing every update.
		static AudioVoiceSettings MakeVoiceSettings(const AudioSourceComponent& source, const AudioSourceEffectsComponent* effects)
		{
			AudioVoiceSettings settings;
			settings.Group = IsValidAudioGroup(source.Group) ? source.Group : AudioGroup::Sfx;
			settings.Volume = ClampFiniteAbove(source.Volume, 0.0f, 0.0f);
			settings.Pitch = ClampFiniteAbove(source.Pitch, MinAudioPitch, 1.0f);
			settings.Loop = source.Loop;
			settings.Spatial = source.Spatial;
			AudioSpatialization& spatialization = settings.Spatialization;
			spatialization.Model = std::to_underlying(source.Attenuation) <= std::to_underlying(Attenuation::Exponential) ? source.Attenuation : Attenuation::Inverse;
			spatialization.MinDistance = ClampFiniteAbove(source.MinDistance, MinAudioDistance, 1.0f);
			spatialization.MaxDistance = ClampFiniteAbove(source.MaxDistance, spatialization.MinDistance, std::max(50.0f, spatialization.MinDistance));
			spatialization.Rolloff = ClampFiniteAbove(source.Rolloff, 0.0f, 1.0f);
			spatialization.DopplerFactor = ClampFiniteAbove(source.DopplerFactor, 0.0f, 1.0f);
			if (effects != nullptr)
			{
				settings.Filter = AudioFilterSettings{ .LowPass = ClampCutoff(effects->LowPass), .HighPass = ClampCutoff(effects->HighPass) };
				settings.ReverbSend = std::isfinite(effects->ReverbSend) ? std::clamp(effects->ReverbSend, 0.0f, MaxAudioReverbSend) : 1.0f;
			}
			return settings;
		}

		// M56: `seconds` of a clip at `sampleRate` in its frames, rounded half up; 0 for a negative or non-finite value, and at
		// most MaxAudioStartOffsetSeconds (an offset a runtime system wrote past it is clamped, so the frame always fits).
		static uint64_t SecondsToFrames(double seconds, uint32_t sampleRate)
		{
			if (!std::isfinite(seconds) || seconds <= 0.0)
				return 0;
			const double clamped = std::min(seconds, static_cast<double>(MaxAudioStartOffsetSeconds));
			return static_cast<uint64_t>(std::floor(clamped * static_cast<double>(sampleRate) + 0.5));
		}

		// M56 (AudioSystem.h "Sources"): the frame of `clip` a source's voice starts at: `offsetSeconds` (PlayAt), else
		// RandomStartOffset's Hash64(entity UUID, clip handle) modulo the clip's frames, else StartOffset; modulo the clip's
		// frames for a looping source. Nullopt for a once-played source whose frame is at or past the clip's end.
		static std::optional<uint64_t> ComputeStartFrame(UUID entity, AssetHandle clipHandle, const AudioClipData& clip, bool loop,
			const AudioSourceEffectsComponent* effects, std::optional<double> offsetSeconds)
		{
			const uint64_t length = clip.FrameCount;
			uint64_t frame = 0;
			if (offsetSeconds.has_value())
				frame = SecondsToFrames(*offsetSeconds, clip.SampleRate);
			else if (effects != nullptr && effects->RandomStartOffset)
				frame = length > 0 ? Hash64(entity.GetValue(), clipHandle.GetValue()) % length : 0;
			else if (effects != nullptr)
				frame = SecondsToFrames(static_cast<double>(effects->StartOffset), clip.SampleRate);
			if (frame == 0)
				return 0;
			if (length == 0)
				return std::nullopt;
			if (loop)
				return frame % length;
			if (frame >= length)
				return std::nullopt;
			return frame;
		}

		// The stealing priority of a source's voice, decided by its group when the voice starts (AudioSystem.h).
		static int32_t GetSourcePriority(AudioGroup group)
		{
			return group == AudioGroup::Music ? AudioSystemMusicPriority : AudioSystemEffectPriority;
		}

		// M72 (AudioSystem.h "Occlusion"): `settings` with `propagation` applied (none: unchanged): its filter's low-pass the
		// lower non-zero of its own and the propagation's, its gain the propagation's, both in the engine's ranges.
		static void ApplyOcclusion(AudioVoiceSettings& settings, const std::optional<AudioPropagation>& propagation)
		{
			if (!propagation.has_value())
				return;
			const float lowPass = ClampCutoff(propagation->LowPass);
			if (lowPass > 0.0f && (settings.Filter.LowPass <= 0.0f || lowPass < settings.Filter.LowPass))
				settings.Filter.LowPass = lowPass;
			settings.Gain = std::isfinite(propagation->Gain) ? std::clamp(propagation->Gain, 0.0f, 1.0f) : 0.0f;
		}

		// M72: where an occluded voice is heard: on a portal path at the propagation's position without velocity (the sound
		// comes from the doorway's direction, which does not move with the source); otherwise at `transform`.
		static AudioVoiceTransform ApplyOcclusion(AudioVoiceTransform transform, const std::optional<AudioPropagation>& propagation)
		{
			if (propagation.has_value() && !propagation->Direct && IsFiniteVector(propagation->Position))
			{
				transform.Position = propagation->Position;
				transform.Velocity = glm::vec3(0.0f);
			}
			return transform;
		}

	}

	struct AudioSystem::State
	{
		State(AudioEngine& audio, AssetManager* assets)
			: Audio(&audio), Clips(&audio, assets, "AudioSystem")
		{
		}

		Scene* TargetScene = nullptr; // documented back-reference
		AudioEngine* Audio = nullptr; // documented back-reference
		AudioListenerSelection Listener{};
		// The listener entity of the last Start or Update, its rendered world position and whether that pose was reset
		// (Utils::ContinuesPose), for the listener's velocity.
		UUID ListenerEntity{};
		glm::vec3 ListenerPosition{ 0.0f };
		bool HasListenerPosition = false;
		bool ListenerPoseReset = false;
		// The clips this system registered with the engine (Scene/Private/AudioClipRegistry.h), dropped when the system is
		// destroyed.
		AudioClipRegistry Clips;
		// A one-shot voice: its handle; M72: its settings before occlusion, its position, whether it is occluded, the
		// propagation it plays and the settings and pose last given to it, so the occlusion pass sends only changes.
		struct OneShotVoice
		{
			AudioVoiceHandle Voice{};
			AudioVoiceSettings Settings{};
			glm::vec3 Position{ 0.0f };
			bool Occluded = false;
			std::optional<AudioPropagation> Propagation{};
			AudioVoiceSettings Applied{};
			AudioVoiceTransform AppliedTransform{};
		};
		// The one-shot voices started and not yet seen to end (at most MaxAudioVoices: PruneOneShots runs before each one is
		// added), and the one-shot requests admitted since the last Update (MaxAudioOneShotsPerFrame).
		std::vector<OneShotVoice> OneShots;
		uint32_t OneShotRequests = 0;
		// The sources of the current Start or Update, in canonical order (M43: the AudioSource view, Scene::CollectCanonical),
		// kept to reuse its capacity.
		std::vector<entt::entity> Sources;
		// SetPaused (play-mode pause).
		bool Paused = false;
		// SetWorldPaused (M35, Docs/Decisions/0050-m35-pause-entity-state.md decision 3): the world's voices are held, every
		// group's but Music and Ui since M40 (Docs/Decisions/0057-m40-music.md decision 14).
		bool WorldPaused = false;
		// Mix initialization can precede voice startup; either path restores the captured host mix on destruction.
		bool MixInitialized = false;
		bool Started = false;
		// The engine's mix InitializeMix recorded (M56: volumes, filters and sends), restored at destruction.
		AudioMix RecordedMix = MakeDefaultAudioMix();
		// M56 (AudioSystem.h "Reverb"): where the listener was heard at the last Start or Update, the zones of the last
		// blend (canonical order, kept to reuse their capacity) and the blend.
		glm::vec3 HeardPosition{ 0.0f };
		std::vector<entt::entity> Zones;
		std::vector<AudioReverbZoneSample> ZoneSamples;
		AudioReverbBlend Reverb{};
		// M72 (AudioSystem.h "Occlusion"): the specification's physics and occlusion model (documented back-references; either
		// null: nothing is occluded); the listener side of the model, whether it was built since the last Update began and at
		// which structure revision of the scene; whether a failed propagation was reported.
		const PhysicsSystem* Physics = nullptr;
		const AudioOcclusionModel* Occlusion = nullptr;
		AudioPropagationGraph Graph;
		bool GraphBuilt = false;
		uint64_t GraphStructureRevision = 0;
		bool OcclusionErrorLogged = false;

		// The registry signals of AudioSystem.h (connected by the constructor, disconnected by the destructor). A source
		// created after Start gets a runtime that the next Update starts when it is PlayOnStart (AudioSourceRuntime::Enabled);
		// removing the component or destroying the entity (the destroy flush) removes the runtime, and removing the runtime
		// releases its voice, whichever of the two components EnTT destroys first.
		void OnSourceConstructed(entt::registry& registry, entt::entity entity);
		void OnSourceDestroyed(entt::registry& registry, entt::entity entity);
		void OnRuntimeDestroyed(entt::registry& registry, entt::entity entity);

		// Stops `voice` when it is alive and nulls it.
		void ReleaseVoice(AudioVoiceHandle& voice);
		// Drops the handles of one-shot voices that ended or were stolen, keeping the others in start order.
		void PruneOneShots();
		// Whether a voice of `group` is held by the system's pauses: the play-mode pause, or the world pause in every group
		// but the two that play on under it (Music and Ui: the Sfx and Ambience groups, and any group added later).
		[[nodiscard]] bool IsHeld(AudioGroup group) const
		{
			return Paused || (WorldPaused && group != AudioGroup::Music && group != AudioGroup::Ui);
		}
		// Pauses or resumes every voice of the system by IsHeld and the sources' own Pause (SetPaused, SetWorldPaused).
		void ApplyPauses();
		// The runtime of `entity`'s source, added when missing.
		[[nodiscard]] AudioSourceRuntime& GetRuntime(Entity entity);
		// Starts the voice of the source on `entity` at its start frame (Utils::ComputeStartFrame, over `offsetSeconds` when
		// given), at `transform`; nothing for a null Clip ("null plays nothing") or a once-played start frame past the clip's
		// end. Errors: those of AcquireClip and AudioEngine::PlayVoice.
		[[nodiscard]] Status StartSourceVoice(Entity entity, const AudioSourceComponent& source, AudioSourceRuntime& runtime,
			const AudioVoiceTransform& transform, std::optional<double> offsetSeconds = std::nullopt);
		// The pose of the source on `entity` with the given world matrix and velocity.
		[[nodiscard]] static AudioVoiceTransform MakeSourceTransform(const glm::mat4& world, const glm::vec3& velocity);
		// The validated source of an AudioSource method's entity. Errors: InvalidArgument for an invalid entity, one of another
		// scene or one without an AudioSourceComponent.
		[[nodiscard]] Result<AudioSourceComponent*> FindSource(Entity entity) const;
		// Sets the engine's listener from SelectAudioListener (see "Listener" in AudioSystem.h).
		void UpdateListener(double deltaSeconds);
		// One source's part of Update.
		void UpdateSource(Entity entity, AudioSourceComponent& source, double deltaSeconds);
		// M56: blends the effectively enabled zones at HeardPosition and sets the engine's reverb over `rampFrames`.
		void UpdateReverb(uint64_t rampFrames);
		// Play and PlayAt (M56): the source restarted at its start frame, over `offsetSeconds` when given.
		[[nodiscard]] Status PlaySource(Entity entity, std::optional<double> offsetSeconds);
		// M72 (AudioSystem.h "Occlusion"): whether voices can be occluded at all (the specification named physics and a model).
		[[nodiscard]] bool CanOcclude() const { return Physics != nullptr && Occlusion != nullptr; }
		// M72: whether the source on `entity` is occluded: a spatial one, by its AudioOcclusion's Occluded, else the model's switch.
		[[nodiscard]] bool IsOccluded(ConstEntity entity, const AudioSourceComponent& source) const;
		// M72: the propagation from `position` to the listener's heard position, `owner`'s body and the listener's left out, over
		// the graph (built again when it is not current); nullopt when it fails (one warning per system). Needs CanOcclude.
		[[nodiscard]] std::optional<AudioPropagation> ComputeOcclusion(const glm::vec3& position, UUID owner);
		// M72: the occlusion pass of Update over its Sources and the tracked one-shots (the one-shots' settings and poses with it).
		void UpdateOcclusion();
	};

	void AudioSystem::State::OnSourceConstructed(entt::registry& registry, entt::entity entity)
	{
		if (AudioSourceRuntime* runtime = registry.try_get<AudioSourceRuntime>(entity))
		{
			ReleaseVoice(runtime->Voice);
			*runtime = AudioSourceRuntime{};
			return;
		}
		registry.emplace<AudioSourceRuntime>(entity);
	}

	void AudioSystem::State::OnSourceDestroyed(entt::registry& registry, entt::entity entity)
	{
		registry.remove<AudioSourceRuntime>(entity);
	}

	void AudioSystem::State::OnRuntimeDestroyed(entt::registry& registry, entt::entity entity)
	{
		ReleaseVoice(registry.get<AudioSourceRuntime>(entity).Voice);
	}

	void AudioSystem::State::ReleaseVoice(AudioVoiceHandle& voice)
	{
		if (Audio->IsVoiceAlive(voice))
		{
			if (const Status stopped = Audio->StopVoice(voice); !stopped)
				ENGINE_CORE_WARN("AudioSystem: stopping a voice failed: {}", stopped.error().ToString());
		}
		voice = AudioVoiceHandle();
	}

	void AudioSystem::State::PruneOneShots()
	{
		std::erase_if(OneShots, [this](const OneShotVoice& oneShot)
		{
			return !Audio->IsVoiceAlive(oneShot.Voice);
		});
	}

	AudioSourceRuntime& AudioSystem::State::GetRuntime(Entity entity)
	{
		return TargetScene->GetRegistry().get_or_emplace<AudioSourceRuntime>(entity.GetHandle());
	}

	AudioVoiceTransform AudioSystem::State::MakeSourceTransform(const glm::mat4& world, const glm::vec3& velocity)
	{
		return AudioVoiceTransform{ .Position = glm::vec3(world[3]), .Direction = Utils::GetWorldForward(world), .Velocity = velocity };
	}

	Status AudioSystem::State::StartSourceVoice(Entity entity, const AudioSourceComponent& source, AudioSourceRuntime& runtime,
		const AudioVoiceTransform& transform, std::optional<double> offsetSeconds)
	{
		ReleaseVoice(runtime.Voice);
		runtime.Clip = source.Clip.GetHandle();
		if (!runtime.Clip.IsValid())
			return {};

		ENGINE_TRY_ASSIGN(const AudioClipHandle clip, Clips.Acquire(runtime.Clip));
		const AudioSourceEffectsComponent* effects = entity.TryGetComponent<AudioSourceEffectsComponent>();
		AudioVoiceDescription description;
		description.Clip = clip;
		description.Settings = Utils::MakeVoiceSettings(source, effects);
		// M56: the start frame in the clip's own frames, from the clip the voice plays (the placeholder's for a missing one).
		const ResolvedAudioClip resolved = Clips.Resolve(runtime.Clip);
		const std::optional<uint64_t> startFrame = resolved.Data != nullptr
			? Utils::ComputeStartFrame(entity.GetUUID(), runtime.Clip, *resolved.Data, description.Settings.Loop, effects, offsetSeconds)
			: std::optional<uint64_t>(0);
		if (!startFrame.has_value())
		{
			runtime.Settings = description.Settings;
			return {};
		}
		description.StartFrame = *startFrame;
		// M72 (see "Occlusion"): an occluded voice starts muffled.
		const bool finite = Utils::IsFiniteVector(transform.Position) && Utils::IsFiniteVector(transform.Velocity);
		runtime.Occlusion = finite && IsOccluded(entity, source) ? ComputeOcclusion(transform.Position, entity.GetUUID()) : std::nullopt;
		Utils::ApplyOcclusion(description.Settings, runtime.Occlusion);
		if (finite)
			description.Transform = Utils::ApplyOcclusion(transform, runtime.Occlusion);
		description.Priority = Utils::GetSourcePriority(description.Settings.Group);
		description.StartPaused = IsHeld(description.Settings.Group) || runtime.Paused;
		description.Owner = entity.GetUUID().GetValue();
		ENGINE_TRY_ASSIGN(runtime.Voice, Audio->PlayVoice(description));
		runtime.Settings = description.Settings;
		return {};
	}

	Result<AudioSourceComponent*> AudioSystem::State::FindSource(Entity entity) const
	{
		if (!entity.IsValid() || entity.GetScene() != TargetScene)
			return MakeError(ErrorCode::InvalidArgument, "the entity is not in this play session's scene");
		AudioSourceComponent* source = entity.TryGetComponent<AudioSourceComponent>();
		if (source == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "'{}' has no AudioSource", TargetScene->GetEntityPath(entity));
		return source;
	}

	void AudioSystem::State::UpdateListener(double deltaSeconds)
	{
		Listener = SelectAudioListener(*TargetScene);
		AudioListenerPose pose;
		if (Listener.Source == AudioListenerSource::None)
		{
			ListenerEntity = UUID();
			HasListenerPosition = false;
		}
		else
		{
			const ConstEntity entity = TargetScene->FindEntityByID(Listener.Entity);
			const glm::mat4 world = Utils::GetHeardWorldMatrix(entity);
			const bool reset = Utils::HasInterpolationReset(entity);
			pose.Position = glm::vec3(world[3]);
			pose.Forward = Utils::GetWorldForward(world);
			pose.Up = Utils::NormalizeOr(glm::vec3(world[1]), glm::vec3(0.0f, 1.0f, 0.0f));
			const bool continues = Utils::ContinuesPose(HasListenerPosition && ListenerEntity == Listener.Entity, ListenerPoseReset, reset);
			pose.Velocity = Utils::ComputeVelocity(pose.Position, ListenerPosition, continues, deltaSeconds);
			ListenerEntity = Listener.Entity;
			ListenerPosition = pose.Position;
			HasListenerPosition = Utils::IsFiniteVector(pose.Position);
			ListenerPoseReset = reset;
		}
		HeardPosition = pose.Position;
		if (const Status set = Audio->SetListener(pose); !set)
		{
			// A degenerate pose (a non-finite or collapsed world matrix written by a runtime system): heard from the origin.
			ENGINE_CORE_WARN("AudioSystem: the listener's pose is unusable, hearing from the origin: {}", set.error().ToString());
			HeardPosition = glm::vec3(0.0f);
			if (const Status origin = Audio->SetListener(AudioListenerPose{}); !origin)
				ENGINE_CORE_WARN("AudioSystem: resetting the listener failed: {}", origin.error().ToString());
		}
	}

	void AudioSystem::State::UpdateReverb(uint64_t rampFrames)
	{
		// M43's rule: the AudioReverbZone view in canonical order, counted in the scene's EntitiesVisited.
		TargetScene->CollectCanonical<AudioReverbZoneComponent>(Zones);
		TargetScene->AddEntitiesVisited(Zones.size());
		ZoneSamples.clear();
		for (const entt::entity handle : Zones)
		{
			const ConstEntity entity(handle, TargetScene);
			if (!Utils::IsEffectivelyEnabled(entity))
				continue;
			const AudioReverbZoneComponent& zone = entity.GetComponent<AudioReverbZoneComponent>();
			ZoneSamples.push_back(AudioReverbZoneSample{ .Entity = entity.GetUUID(),
				.Priority = zone.Priority,
				.Weight = ComputeAudioReverbZoneWeight(zone, Utils::GetHeardWorldMatrix(entity), HeardPosition),
				.Settings = GetAudioReverbZoneSettings(zone) });
		}
		Reverb = BlendAudioReverbZones(ZoneSamples, Reverb.Settings);
		if (const Status set = Audio->SetReverb(Reverb.Settings, rampFrames); !set)
			ENGINE_CORE_WARN("AudioSystem: setting the listener's reverb failed: {}", set.error().ToString());
	}

	void AudioSystem::State::UpdateSource(Entity entity, AudioSourceComponent& source, double deltaSeconds)
	{
		AudioSourceRuntime& runtime = GetRuntime(entity);
		// A voice that reached the end of a non-looping clip was released by the engine.
		if (!runtime.Voice.IsNull() && !Audio->IsVoiceAlive(runtime.Voice))
		{
			runtime.Voice = AudioVoiceHandle();
			runtime.Paused = false;
		}

		if (!Utils::IsEffectivelyEnabled(entity))
		{
			ReleaseVoice(runtime.Voice);
			runtime.Paused = false;
			runtime.Enabled = false;
			runtime.HasPosition = false;
			runtime.Occlusion = std::nullopt;
			return;
		}

		const glm::mat4 world = Utils::GetHeardWorldMatrix(entity);
		const glm::vec3 position(world[3]);
		const bool finitePosition = Utils::IsFiniteVector(position);
		const bool reset = Utils::HasInterpolationReset(entity);
		const bool continues = Utils::ContinuesPose(runtime.HasPosition, runtime.PoseReset, reset);
		const glm::vec3 velocity = finitePosition ? Utils::ComputeVelocity(position, runtime.Position, continues, deltaSeconds) : glm::vec3(0.0f);
		runtime.Position = finitePosition ? position : runtime.Position;
		runtime.HasPosition = runtime.HasPosition || finitePosition;
		runtime.PoseReset = reset;
		const AudioVoiceTransform transform = MakeSourceTransform(world, velocity);

		// A new source, or one whose entity was enabled again: PlayOnStart starts it. A changed Clip restarts a playing voice.
		const bool start = (!runtime.Enabled && source.PlayOnStart) || (!runtime.Voice.IsNull() && source.Clip.GetHandle() != runtime.Clip);
		runtime.Enabled = true;
		if (start)
		{
			if (const Status started = StartSourceVoice(entity, source, runtime, transform); !started)
			{
				ENGINE_CORE_WARN("AudioSystem: the AudioSource of '{}' cannot play: {}", TargetScene->GetEntityPath(entity), started.error().ToString());
			}
			return;
		}
		if (runtime.Voice.IsNull())
			return;

		// M72: the occlusion this Update's pass computed (see "Occlusion").
		AudioVoiceSettings settings = Utils::MakeVoiceSettings(source, entity.TryGetComponent<AudioSourceEffectsComponent>());
		Utils::ApplyOcclusion(settings, runtime.Occlusion);
		if (settings != runtime.Settings)
		{
			const bool groupChanged = settings.Group != runtime.Settings.Group;
			if (const Status applied = Audio->SetVoiceSettings(runtime.Voice, settings); !applied)
				ENGINE_CORE_WARN("AudioSystem: updating the AudioSource of '{}' failed: {}", TargetScene->GetEntityPath(entity), applied.error().ToString());
			else
				runtime.Settings = settings;
			// A source that moved between a held group and one that plays on while the world is paused follows the world
			// pause's rule.
			if (groupChanged && WorldPaused && runtime.Settings.Group == settings.Group)
			{
				if (const Status held = Audio->SetVoicePaused(runtime.Voice, IsHeld(settings.Group) || runtime.Paused); !held)
					ENGINE_CORE_WARN("AudioSystem: pausing a voice failed: {}", held.error().ToString());
			}
		}
		if (settings.Spatial && finitePosition)
		{
			if (const Status moved = Audio->SetVoiceTransform(runtime.Voice, Utils::ApplyOcclusion(transform, runtime.Occlusion)); !moved)
				ENGINE_CORE_WARN("AudioSystem: moving the AudioSource of '{}' failed: {}", TargetScene->GetEntityPath(entity), moved.error().ToString());
		}
	}

	bool AudioSystem::State::IsOccluded(ConstEntity entity, const AudioSourceComponent& source) const
	{
		if (!CanOcclude() || !source.Spatial)
			return false;
		if (const AudioOcclusionComponent* occlusion = entity.TryGetComponent<AudioOcclusionComponent>())
			return occlusion->Occluded;
		return Occlusion->Enabled;
	}

	std::optional<AudioPropagation> AudioSystem::State::ComputeOcclusion(const glm::vec3& position, UUID owner)
	{
		ENGINE_CORE_ASSERT(CanOcclude(), "AudioSystem: occlusion needs the session's physics and model");
		// The listener side once per Update (or Start); a voice started between two Updates reuses it unless the scene's
		// structure changed since (a room or portal created or destroyed).
		if (!GraphBuilt || GraphStructureRevision != TargetScene->GetStructureRevision())
		{
			Graph.Build(*TargetScene, *Occlusion, HeardPosition, AudioPoseRule::Heard);
			GraphBuilt = true;
			GraphStructureRevision = TargetScene->GetStructureRevision();
		}
		Result<AudioPropagation> propagation = Graph.Compute(*Physics, position, { owner, ListenerEntity });
		if (!propagation.has_value())
		{
			if (!OcclusionErrorLogged)
				ENGINE_CORE_WARN("AudioSystem: a voice plays unoccluded, its propagation failed: {}", propagation.error().ToString());
			OcclusionErrorLogged = true;
			return std::nullopt;
		}
		return *propagation;
	}

	void AudioSystem::State::UpdateOcclusion()
	{
		// The graph of the last Update was built at that Update's listener; this pass builds it again when a voice needs it.
		GraphBuilt = false;
		if (!CanOcclude())
			return;
		ENGINE_PROFILE_SCOPE("AudioSystem::UpdateOcclusion");
		entt::registry& registry = TargetScene->GetRegistry();
		for (const entt::entity handle : Sources)
		{
			AudioSourceRuntime* runtime = registry.try_get<AudioSourceRuntime>(handle);
			if (runtime == nullptr)
				continue;
			runtime->Occlusion = std::nullopt;
			const ConstEntity entity(handle, TargetScene);
			const AudioSourceComponent* source = entity.IsValid() ? entity.TryGetComponent<AudioSourceComponent>() : nullptr;
			if (source == nullptr || !Audio->IsVoiceAlive(runtime->Voice) || !Utils::IsEffectivelyEnabled(entity) || !IsOccluded(entity, *source))
				continue;
			const glm::vec3 position(Utils::GetHeardWorldMatrix(entity)[3]);
			if (Utils::IsFiniteVector(position))
				runtime->Occlusion = ComputeOcclusion(position, entity.GetUUID());
		}
		// The one-shots keep their position: only the listener and the walls between move.
		for (OneShotVoice& oneShot : OneShots)
		{
			if (!oneShot.Occluded || !Audio->IsVoiceAlive(oneShot.Voice))
				continue;
			oneShot.Propagation = ComputeOcclusion(oneShot.Position, UUID());
			AudioVoiceSettings settings = oneShot.Settings;
			Utils::ApplyOcclusion(settings, oneShot.Propagation);
			if (settings != oneShot.Applied)
			{
				if (const Status applied = Audio->SetVoiceSettings(oneShot.Voice, settings); !applied)
					ENGINE_CORE_WARN("AudioSystem: occluding a one-shot failed: {}", applied.error().ToString());
				else
					oneShot.Applied = settings;
			}
			const AudioVoiceTransform transform = Utils::ApplyOcclusion(AudioVoiceTransform{ .Position = oneShot.Position }, oneShot.Propagation);
			if (transform != oneShot.AppliedTransform)
			{
				if (const Status moved = Audio->SetVoiceTransform(oneShot.Voice, transform); !moved)
					ENGINE_CORE_WARN("AudioSystem: moving a one-shot failed: {}", moved.error().ToString());
				else
					oneShot.AppliedTransform = transform;
			}
		}
	}

	AudioListenerSelection SelectAudioListener(const Scene& scene)
	{
		AudioListenerSelection selection;
		// M43: the AudioListener view in canonical order, collected at each call (a handful of entities), so the selection is
		// never stale and costs nothing in a scene without listeners.
		std::vector<entt::entity> listeners;
		scene.CollectCanonical<AudioListenerComponent>(listeners);
		for (const entt::entity handle : listeners)
		{
			const ConstEntity entity(handle, &scene);
			if (!Utils::IsEffectivelyEnabled(entity) || !entity.GetComponent<AudioListenerComponent>().Primary)
				continue;
			if (selection.PrimaryListenerCount == 0)
			{
				selection.Source = AudioListenerSource::Listener;
				selection.Entity = entity.GetUUID();
			}
			++selection.PrimaryListenerCount;
		}
		if (selection.PrimaryListenerCount == 0)
		{
			if (const ConstEntity camera = FindPrimaryCamera(scene); camera.IsValid())
			{
				selection.Source = AudioListenerSource::Camera;
				selection.Entity = camera.GetUUID();
			}
		}
		return selection;
	}

	std::vector<AudioSceneIssue> FindAudioSceneIssues(const Scene& scene)
	{
		std::vector<AudioSceneIssue> issues;
		std::vector<ConstEntity> primaries;
		ConstEntity firstSpatial;
		uint32_t spatialCount = 0;
		// M43: the AudioListener and AudioSource views, each in canonical order.
		std::vector<entt::entity> holders;
		scene.CollectCanonical<AudioListenerComponent>(holders);
		for (const entt::entity handle : holders)
		{
			const ConstEntity entity(handle, &scene);
			if (Utils::IsEffectivelyEnabled(entity) && entity.GetComponent<AudioListenerComponent>().Primary)
				primaries.push_back(entity);
		}
		scene.CollectCanonical<AudioSourceComponent>(holders);
		for (const entt::entity handle : holders)
		{
			const ConstEntity entity(handle, &scene);
			if (!Utils::IsEffectivelyEnabled(entity) || !entity.GetComponent<AudioSourceComponent>().Spatial)
				continue;
			if (spatialCount == 0)
				firstSpatial = entity;
			++spatialCount;
		}

		for (size_t index = 1; index < primaries.size(); ++index)
		{
			AudioSceneIssue issue;
			issue.Code = std::string(AudioMultiplePrimaryListenersCode);
			issue.Severity = DiagnosticSeverity::Warning;
			issue.Entity = primaries[index].GetUUID();
			issue.Message = std::format("'{}' is a primary AudioListener after '{}'; the scene is heard from the first in scene order",
				scene.GetEntityPath(primaries[index]), scene.GetEntityPath(primaries.front()));
			issue.Hint = std::format("clear Primary on '{}', or fix it to keep only the first listener primary", scene.GetEntityPath(primaries[index]));
			issue.AutoFixable = true;
			issues.push_back(std::move(issue));
		}

		if (primaries.empty() && spatialCount > 0 && !FindPrimaryCamera(scene).IsValid())
		{
			AudioSceneIssue issue;
			issue.Code = std::string(AudioNoListenerCode);
			issue.Severity = DiagnosticSeverity::Warning;
			issue.Entity = firstSpatial.GetUUID();
			issue.Message = std::format("{} spatial AudioSource(s), starting with '{}', but no primary AudioListener and no primary camera: "
										"they are heard from the origin",
				spatialCount, scene.GetEntityPath(firstSpatial));
			issue.Hint = "add an entity with an AudioListener (entity.create {components: {AudioListener: {}}}) or a primary camera";
			issue.AutoFixable = false;
			issues.push_back(std::move(issue));
		}
		return issues;
	}

	AudioClipSource MakeAudioClipSource(AssetHandle handle, uint64_t version, const AssetRef<AudioClipData>& clip)
	{
		ENGINE_CORE_ASSERT(clip != nullptr, "MakeAudioClipSource needs a loaded clip");
		ENGINE_CORE_ASSERT(handle.IsValid(), "MakeAudioClipSource needs a valid handle");
		AudioClipSource source;
		source.Name = handle.ToString();
		source.Version = version;
		source.Format = clip->Encoding == AudioClipEncoding::Pcm16 ? AudioClipFormat::Pcm16 : AudioClipFormat::Encoded;
		// The aliasing constructor: the engine holds the clip's bytes, and through them the whole AudioClipData, never a copy.
		source.Bytes = Ref<const Buffer>(clip, &clip->Bytes);
		if (source.Format == AudioClipFormat::Pcm16)
		{
			source.SampleRate = clip->SampleRate;
			source.ChannelCount = clip->ChannelCount;
		}
		source.Stream = clip->Stream;
		return source;
	}

	AudioSystem::AudioSystem(Scene& scene, const AudioSystemSpecification& specification)
	{
		ENGINE_CORE_VERIFY(specification.Audio != nullptr, "AudioSystem needs the context's audio engine");
		m_State = CreateScope<State>(*specification.Audio, specification.Assets);
		State& state = *m_State;
		state.TargetScene = &scene;
		state.Physics = specification.Physics;
		state.Occlusion = specification.Occlusion;
		entt::registry& registry = scene.GetRegistry();
		// Connecting the runtime's destroy signal also creates its pool, so the AudioSource handlers never create a pool
		// while EnTT iterates the pools of an entity it destroys.
		registry.on_destroy<AudioSourceRuntime>().connect<&State::OnRuntimeDestroyed>(state);
		registry.on_construct<AudioSourceComponent>().connect<&State::OnSourceConstructed>(state);
		registry.on_destroy<AudioSourceComponent>().connect<&State::OnSourceDestroyed>(state);
	}

	AudioSystem::~AudioSystem()
	{
		State& state = *m_State;
		entt::registry& registry = state.TargetScene->GetRegistry();
		registry.on_construct<AudioSourceComponent>().disconnect(&state);
		registry.on_destroy<AudioSourceComponent>().disconnect(&state);
		registry.on_destroy<AudioSourceRuntime>().disconnect(&state);

		// Stop (§10.2): every voice of the session is released, then its clips, then the session's mix is undone.
		for (auto [entity, runtime] : registry.view<AudioSourceRuntime>().each())
			state.ReleaseVoice(runtime.Voice);
		registry.clear<AudioSourceRuntime>();
		for (State::OneShotVoice& oneShot : state.OneShots)
			state.ReleaseVoice(oneShot.Voice);
		state.Clips.Clear();
		if (state.MixInitialized)
		{
			if (const Status restored = state.Audio->SetMix(state.RecordedMix); !restored)
				ENGINE_CORE_WARN("AudioSystem: restoring the mix failed: {}", restored.error().ToString());
		}
		// M56: the listener's reverb is this scene's; without the system it is dry at once (only its Wet changes, the room
		// kept).
		AudioReverbSettings dry = state.Audio->GetReverb();
		dry.Wet = 0.0f;
		if (const Status dried = state.Audio->SetReverb(dry, 0); !dried)
			ENGINE_CORE_WARN("AudioSystem: drying the reverb failed: {}", dried.error().ToString());
	}

	void AudioSystem::InitializeMix()
	{
		State& state = *m_State;
		if (state.MixInitialized)
			return;
		// The session's mix (see "Mixer"): the engine's mix is recorded and every session starts from the default one, its
		// filters' and the reverb's state cleared (AudioEngine::SetMix).
		state.RecordedMix = state.Audio->GetMix();
		if (const Status reset = state.Audio->SetMix(MakeDefaultAudioMix()); !reset)
			ENGINE_CORE_WARN("AudioSystem: resetting the mix failed: {}", reset.error().ToString());
		state.MixInitialized = true;
	}

	std::optional<AudioMix> AudioSystem::TakeMix()
	{
		State& state = *m_State;
		if (!state.MixInitialized)
			return std::nullopt;
		state.MixInitialized = false;
		return state.RecordedMix;
	}

	void AudioSystem::AdoptMix(const AudioMix& recorded)
	{
		State& state = *m_State;
		state.RecordedMix = recorded;
		state.MixInitialized = true;
	}

	void AudioSystem::Start()
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(!state.Started, "AudioSystem::Start runs once per session");
		InitializeMix();
		state.Started = true;
		state.UpdateListener(0.0);
		// M56: the listener's reverb from the session's first frame, at once.
		state.UpdateReverb(0);

		// §5.6 "PlayOnStart audio starts", in canonical order (M43: over the AudioSource view; starting a voice changes no
		// entity).
		state.TargetScene->CollectCanonical<AudioSourceComponent>(state.Sources);
		for (const entt::entity handle : state.Sources)
		{
			const Entity entity(handle, state.TargetScene);
			const AudioSourceComponent* source = entity.IsValid() ? entity.TryGetComponent<AudioSourceComponent>() : nullptr;
			if (source == nullptr)
				continue;
			AudioSourceRuntime& runtime = state.GetRuntime(entity);
			runtime.Enabled = Utils::IsEffectivelyEnabled(entity);
			if (!runtime.Enabled)
				continue;
			const glm::mat4 world = Utils::GetHeardWorldMatrix(entity);
			runtime.Position = glm::vec3(world[3]);
			runtime.HasPosition = Utils::IsFiniteVector(runtime.Position);
			runtime.PoseReset = Utils::HasInterpolationReset(entity);
			if (!source->PlayOnStart)
				continue;
			if (const Status started = state.StartSourceVoice(entity, *source, runtime, State::MakeSourceTransform(world, glm::vec3(0.0f))); !started)
			{
				ENGINE_CORE_WARN("AudioSystem: the AudioSource of '{}' cannot play: {}", state.TargetScene->GetEntityPath(entity),
					started.error().ToString());
			}
		}
	}

	void AudioSystem::Update(double deltaSeconds)
	{
		ENGINE_CORE_ASSERT(std::isfinite(deltaSeconds) && deltaSeconds >= 0.0, "AudioSystem::Update needs a finite delta >= 0, got {}", deltaSeconds);
		State& state = *m_State;
		state.UpdateListener(deltaSeconds);
		// M56 (see "Reverb"): before the frame's pulls (PlaySession's AudioUpdate phase pulls after this Update).
		state.UpdateReverb(AudioEffectRampFrames);
		state.PruneOneShots();
		state.OneShotRequests = 0;
		// M43: the AudioSource view in canonical order, counted in the scene's EntitiesVisited; a source's update changes no
		// entity, so the list taken first is the order the whole-scene walk visited.
		state.TargetScene->CollectCanonical<AudioSourceComponent>(state.Sources);
		state.TargetScene->AddEntitiesVisited(state.Sources.size());
		// M72 (see "Occlusion"): every occluded voice's propagation, before the sources' settings updates that apply it.
		state.UpdateOcclusion();
		for (const entt::entity handle : state.Sources)
		{
			const Entity entity(handle, state.TargetScene);
			if (AudioSourceComponent* source = entity.IsValid() ? entity.TryGetComponent<AudioSourceComponent>() : nullptr)
				state.UpdateSource(entity, *source, deltaSeconds);
		}
	}

	void AudioSystem::State::ApplyPauses()
	{
		const auto apply = [this](AudioVoiceHandle voice, bool voicePaused)
		{
			if (!Audio->IsVoiceAlive(voice))
				return;
			if (const Status set = Audio->SetVoicePaused(voice, voicePaused); !set)
				ENGINE_CORE_WARN("AudioSystem: pausing a voice failed: {}", set.error().ToString());
		};
		for (auto [entity, runtime] : TargetScene->GetRegistry().view<AudioSourceRuntime>().each())
			apply(runtime.Voice, IsHeld(runtime.Settings.Group) || runtime.Paused);
		for (const OneShotVoice& oneShot : OneShots)
			apply(oneShot.Voice, IsHeld(oneShot.Settings.Group));
	}

	void AudioSystem::SetPaused(bool paused)
	{
		State& state = *m_State;
		if (state.Paused == paused)
			return;
		state.Paused = paused;
		state.ApplyPauses();
	}

	bool AudioSystem::IsPaused() const
	{
		return m_State->Paused;
	}

	void AudioSystem::SetWorldPaused(bool paused)
	{
		State& state = *m_State;
		if (state.WorldPaused == paused)
			return;
		state.WorldPaused = paused;
		state.ApplyPauses();
	}

	bool AudioSystem::IsWorldPaused() const
	{
		return m_State->WorldPaused;
	}

	Status AudioSystem::Play(Entity entity)
	{
		return m_State->PlaySource(entity, std::nullopt);
	}

	Status AudioSystem::PlayAt(Entity entity, double offsetSeconds)
	{
		if (!std::isfinite(offsetSeconds) || offsetSeconds < 0.0 || offsetSeconds > static_cast<double>(MaxAudioStartOffsetSeconds))
			return MakeError(ErrorCode::InvalidArgument, "a start offset must be 0 to {} seconds, got {}", MaxAudioStartOffsetSeconds, offsetSeconds);
		return m_State->PlaySource(entity, offsetSeconds);
	}

	Status AudioSystem::State::PlaySource(Entity entity, std::optional<double> offsetSeconds)
	{
		ENGINE_TRY_ASSIGN(const AudioSourceComponent* source, FindSource(entity));
		if (!Utils::IsEffectivelyEnabled(entity))
			return MakeError(ErrorCode::InvalidState, "'{}' is disabled; enable it before playing its AudioSource", TargetScene->GetEntityPath(entity));
		AudioSourceRuntime& runtime = GetRuntime(entity);
		runtime.Paused = false;
		runtime.Enabled = true;
		const glm::mat4 world = Utils::GetHeardWorldMatrix(entity);
		if (!runtime.HasPosition)
		{
			runtime.Position = glm::vec3(world[3]);
			runtime.HasPosition = Utils::IsFiniteVector(runtime.Position);
			runtime.PoseReset = Utils::HasInterpolationReset(entity);
		}
		return StartSourceVoice(entity, *source, runtime, MakeSourceTransform(world, glm::vec3(0.0f)), offsetSeconds);
	}

	Status AudioSystem::Stop(Entity entity)
	{
		State& state = *m_State;
		ENGINE_TRY(state.FindSource(entity));
		AudioSourceRuntime& runtime = state.GetRuntime(entity);
		state.ReleaseVoice(runtime.Voice);
		runtime.Paused = false;
		return {};
	}

	Status AudioSystem::Pause(Entity entity)
	{
		State& state = *m_State;
		ENGINE_TRY(state.FindSource(entity));
		AudioSourceRuntime& runtime = state.GetRuntime(entity);
		if (runtime.Paused || !state.Audio->IsVoiceAlive(runtime.Voice))
			return {};
		ENGINE_TRY(state.Audio->SetVoicePaused(runtime.Voice, true));
		runtime.Paused = true;
		return {};
	}

	Status AudioSystem::Resume(Entity entity)
	{
		State& state = *m_State;
		ENGINE_TRY(state.FindSource(entity));
		if (!Utils::IsEffectivelyEnabled(entity))
			return MakeError(ErrorCode::InvalidState, "'{}' is disabled; enable it before resuming its AudioSource", state.TargetScene->GetEntityPath(entity));
		AudioSourceRuntime& runtime = state.GetRuntime(entity);
		if (!runtime.Paused || !state.Audio->IsVoiceAlive(runtime.Voice))
			return {};
		ENGINE_TRY(state.Audio->SetVoicePaused(runtime.Voice, state.IsHeld(runtime.Settings.Group)));
		runtime.Paused = false;
		return {};
	}

	bool AudioSystem::IsPlaying(ConstEntity entity) const
	{
		const State& state = *m_State;
		if (!entity.IsValid() || entity.GetScene() != state.TargetScene)
			return false;
		const AudioSourceRuntime* runtime = std::as_const(*state.TargetScene).GetRegistry().try_get<AudioSourceRuntime>(entity.GetHandle());
		return runtime != nullptr && !runtime->Paused && state.Audio->IsVoiceAlive(runtime->Voice);
	}

	Status ValidateAudioOneShotOptions(const AudioOneShotOptions& options)
	{
		if (options.Pitch.has_value() && (!std::isfinite(*options.Pitch) || *options.Pitch < MinAudioPitch))
			return MakeError(ErrorCode::InvalidArgument, "the one-shot's pitch must be finite and at least {}, got {}", MinAudioPitch, *options.Pitch);
		const std::array<std::pair<std::string_view, float>, 2> cutoffs{ { { "low-pass", options.Filter.LowPass }, { "high-pass", options.Filter.HighPass } } };
		for (const auto& [name, cutoff] : cutoffs)
		{
			if (!std::isfinite(cutoff) || (cutoff != 0.0f && (cutoff < MinAudioFilterHz || cutoff > MaxAudioFilterHz)))
			{
				return MakeError(ErrorCode::InvalidArgument, "the one-shot's {} cutoff must be 0 (off) or {} to {} Hz, got {}", name, MinAudioFilterHz,
					MaxAudioFilterHz, cutoff);
			}
		}
		if (!std::isfinite(options.Send) || options.Send < 0.0f || options.Send > MaxAudioReverbSend)
			return MakeError(ErrorCode::InvalidArgument, "the one-shot's reverb send must be 0 to {}, got {}", MaxAudioReverbSend, options.Send);
		return {};
	}

	Result<AudioVoiceHandle> AudioSystem::PlayOneShot(AssetHandle clip, const std::optional<glm::vec3>& position, float volume, AudioGroup group,
		const AudioOneShotOptions& options)
	{
		State& state = *m_State;
		if (!clip.IsValid())
			return MakeError(ErrorCode::InvalidArgument, "PlayOneShot needs an audio clip");
		if (!std::isfinite(volume) || volume < 0.0f)
			return MakeError(ErrorCode::InvalidArgument, "the one-shot's volume must be finite and at least 0, got {}", volume);
		if (position.has_value() && !Utils::IsFiniteVector(*position))
			return MakeError(ErrorCode::InvalidArgument, "the one-shot's position must be finite");
		if (!Utils::IsValidAudioGroup(group))
			return MakeError(ErrorCode::InvalidArgument, "unknown audio group {}", std::to_underlying(group));
		ENGINE_TRY(ValidateAudioOneShotOptions(options));
		// A request costs a voice start (and usually a steal) whatever its outcome, so every admitted one counts.
		if (state.OneShotRequests >= MaxAudioOneShotsPerFrame)
			return MakeError(ErrorCode::InvalidState, "at most {} one-shots start per frame; this frame's further requests are refused", MaxAudioOneShotsPerFrame);
		++state.OneShotRequests;

		ENGINE_TRY_ASSIGN(const AudioClipHandle registered, state.Clips.Acquire(clip));
		AudioVoiceDescription description;
		description.Clip = registered;
		description.Settings.Group = group;
		description.Settings.Volume = volume;
		description.Settings.Spatial = position.has_value();
		// M72 (decision 3C): the options' pitch, filter and send.
		description.Settings.Pitch = options.Pitch.value_or(1.0f);
		description.Settings.Filter = options.Filter;
		description.Settings.ReverbSend = options.Send;
		// M72 (see "Occlusion"): a spatial one-shot occluded by its options, else the project's switch, starts muffled.
		State::OneShotVoice oneShot{ .Settings = description.Settings, .Position = position.value_or(glm::vec3(0.0f)) };
		oneShot.Occluded = position.has_value() && state.CanOcclude() && options.Occluded.value_or(state.Occlusion->Enabled);
		if (oneShot.Occluded)
			oneShot.Propagation = state.ComputeOcclusion(oneShot.Position, UUID());
		Utils::ApplyOcclusion(description.Settings, oneShot.Propagation);
		if (position.has_value())
			description.Transform = Utils::ApplyOcclusion(AudioVoiceTransform{ .Position = *position }, oneShot.Propagation);
		// M40 (decision 13): a one-shot's priority follows its group, as a source's does.
		description.Priority = Utils::GetSourcePriority(group);
		description.StartPaused = state.IsHeld(group);
		ENGINE_TRY_ASSIGN(oneShot.Voice, state.Audio->PlayVoice(description));
		oneShot.Applied = description.Settings;
		oneShot.AppliedTransform = description.Transform;
		// The new voice may have stolen a tracked one-shot; ended and stolen voices leave the list before it grows.
		state.PruneOneShots();
		state.OneShots.push_back(oneShot);
		return oneShot.Voice;
	}

	Status AudioSystem::SetGroupVolume(AudioGroup group, float volume)
	{
		if (!Utils::IsValidAudioGroup(group))
			return MakeError(ErrorCode::InvalidArgument, "unknown audio group {}", std::to_underlying(group));
		if (!std::isfinite(volume) || volume < 0.0f)
			return MakeError(ErrorCode::InvalidArgument, "the {} volume must be finite and at least 0, got {}", AudioGroupToString(group), volume);
		return m_State->Audio->SetGroupVolume(group, volume);
	}

	float AudioSystem::GetGroupVolume(AudioGroup group) const
	{
		return m_State->Audio->GetGroupVolume(group);
	}

	Status AudioSystem::SetGroupFilter(AudioGroup group, const AudioFilterSettings& filter, double seconds)
	{
		if (!Utils::IsValidAudioGroup(group))
			return MakeError(ErrorCode::InvalidArgument, "unknown audio group {}", std::to_underlying(group));
		if (!std::isfinite(seconds) || seconds < 0.0)
			return MakeError(ErrorCode::InvalidArgument, "the {} filter's ramp must be finite and at least 0 seconds, got {}", AudioGroupToString(group), seconds);
		const double frames = std::floor(seconds * static_cast<double>(AudioSampleRate) + 0.5);
		if (frames > static_cast<double>(AudioEngine::MaxFadeFrames))
			return MakeError(ErrorCode::InvalidArgument, "the {} filter's ramp of {} seconds is too long", AudioGroupToString(group), seconds);
		return m_State->Audio->SetGroupFilter(group, filter, static_cast<uint64_t>(frames));
	}

	AudioFilterSettings AudioSystem::GetGroupFilter(AudioGroup group) const
	{
		return Utils::IsValidAudioGroup(group) ? m_State->Audio->GetGroupFilter(group) : AudioFilterSettings{};
	}

	Status AudioSystem::SetGroupSend(AudioGroup group, float send)
	{
		return m_State->Audio->SetGroupSend(group, send);
	}

	float AudioSystem::GetGroupSend(AudioGroup group) const
	{
		return Utils::IsValidAudioGroup(group) ? m_State->Audio->GetGroupSend(group) : 0.0f;
	}

	Status AudioSystem::SetGroupPitch(AudioGroup group, float pitch, double seconds)
	{
		if (!Utils::IsValidAudioGroup(group))
			return MakeError(ErrorCode::InvalidArgument, "unknown audio group {}", std::to_underlying(group));
		if (!std::isfinite(seconds) || seconds < 0.0)
			return MakeError(ErrorCode::InvalidArgument, "the {} pitch's ramp must be finite and at least 0 seconds, got {}", AudioGroupToString(group), seconds);
		const double frames = std::floor(seconds * static_cast<double>(AudioSampleRate) + 0.5);
		if (frames > static_cast<double>(AudioEngine::MaxFadeFrames))
			return MakeError(ErrorCode::InvalidArgument, "the {} pitch's ramp of {} seconds is too long", AudioGroupToString(group), seconds);
		return m_State->Audio->SetGroupPitch(group, pitch, static_cast<uint64_t>(frames));
	}

	float AudioSystem::GetGroupPitch(AudioGroup group) const
	{
		return Utils::IsValidAudioGroup(group) ? m_State->Audio->GetGroupPitch(group) : 1.0f;
	}

	const AudioReverbBlend& AudioSystem::GetReverb() const
	{
		return m_State->Reverb;
	}

	std::optional<AudioVoiceInfo> AudioSystem::GetSourceVoice(ConstEntity entity) const
	{
		const State& state = *m_State;
		if (!entity.IsValid() || entity.GetScene() != state.TargetScene)
			return std::nullopt;
		const AudioSourceRuntime* runtime = std::as_const(*state.TargetScene).GetRegistry().try_get<AudioSourceRuntime>(entity.GetHandle());
		if (runtime == nullptr)
			return std::nullopt;
		Result<AudioVoiceInfo> info = state.Audio->GetVoiceInfo(runtime->Voice);
		if (!info.has_value())
			return std::nullopt;
		return std::move(*info);
	}

	const AudioListenerSelection& AudioSystem::GetListener() const
	{
		return m_State->Listener;
	}

	std::optional<AudioPropagation> AudioSystem::GetVoiceOcclusion(AudioVoiceHandle voice) const
	{
		const State& state = *m_State;
		if (voice.IsNull() || !state.Audio->IsVoiceAlive(voice))
			return std::nullopt;
		for (const auto [entity, runtime] : std::as_const(*state.TargetScene).GetRegistry().view<const AudioSourceRuntime>().each())
		{
			if (runtime.Voice == voice)
				return runtime.Occlusion;
		}
		for (const State::OneShotVoice& oneShot : state.OneShots)
		{
			if (oneShot.Voice == voice)
				return oneShot.Propagation;
		}
		return std::nullopt;
	}

	std::string_view AudioListenerSourceToString(AudioListenerSource source)
	{
		switch (source)
		{
			case AudioListenerSource::None:     return "None";
			case AudioListenerSource::Listener: return "Listener";
			case AudioListenerSource::Camera:   return "Camera";
		}

		ENGINE_CORE_ASSERT(false, "Unknown AudioListenerSource {}", std::to_underlying(source));
		return "Unknown";
	}

}
