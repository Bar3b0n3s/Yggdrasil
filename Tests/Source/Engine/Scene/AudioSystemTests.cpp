#include "TestsPCH.h"

#include "Engine/Scene/AudioSystem.h"

#include "Engine/Asset/AssetDiagnostic.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Jobs/MainThreadQueue.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioOccluderComponent.h"
#include "Engine/Scene/Components/AudioOcclusionComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/AudioReverbZoneComponent.h"
#include "Engine/Scene/Components/AudioRoomComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/AudioSourceEffectsComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SessionMusic.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AudioTestData.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Components to voices (Architecture §10.2, §10.4; Docs/Decisions/0015-m12-decisions.md decision 12). The listener rule,
// the validation checks and MakeAudioClipSource need no engine. The tests that play run a device-less AudioEngine with
// deterministic decoding over clips served from memory.

namespace Engine {

	namespace {

		// An asset manager over in-memory clips; procedural built-ins (the silent clip) come from the base.
		class ClipAssetManager final : public AssetManager
		{
		public:
			ClipAssetManager()
				: m_Jobs(0, m_MainThreadQueue)
			{
			}

			void Publish(AssetHandle handle, AssetRef<Asset> asset)
			{
				m_Assets.insert_or_assign(handle, std::move(asset));
				BumpVersion(handle);
			}

			Result<AssetRef<Asset>> Load(AssetHandle handle) override
			{
				if (IsBuiltinAssetHandle(handle))
					return GetProceduralBuiltin(handle);
				const auto found = m_Assets.find(handle);
				if (found == m_Assets.end())
					return MakeError(ErrorCode::NotFound, "no asset {}", handle);
				return found->second;
			}

			JobHandle<AssetRef<Asset>> LoadAsync(AssetHandle handle) override
			{
				return m_Jobs.Submit([result = Load(handle)]()
				{
					return result;
				});
			}

			AssetState GetState(AssetHandle handle) const override { return m_Assets.contains(handle) ? AssetState::Loaded : AssetState::Unloaded; }
			const AssetMetadata* GetMetadata(AssetHandle /*handle*/) const override { return nullptr; }

			AssetType GetAssetType(AssetHandle handle) const override
			{
				const auto found = m_Assets.find(handle);
				return found != m_Assets.end() ? found->second->GetAssetType() : AssetType::None;
			}

			std::optional<AssetHandle> Resolve(std::string_view /*reference*/) const override { return std::nullopt; }
			std::string GetReferencePath(AssetHandle handle) const override { return std::format("Assets/Audio/{}.wav", handle); }
			void WaitIdle() override {}
		private:
			MainThreadQueue m_MainThreadQueue;
			JobSystem m_Jobs;
			std::map<AssetHandle, AssetRef<Asset>> m_Assets;
		};

		// One test's runtime scene, audio engine and clips. Not copyable or movable.
		class AudioSceneFixture
		{
		public:
			AudioSceneFixture()
				: m_Scene(1, true)
			{
				Result<Scope<AudioEngine>> engine = AudioEngine::Create({ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, m_Vfs);
				REQUIRE_MESSAGE(engine.has_value(), engine.error().ToString());
				m_Engine = std::move(*engine);
			}

			AudioSceneFixture(const AudioSceneFixture&) = delete;
			AudioSceneFixture& operator=(const AudioSceneFixture&) = delete;

			[[nodiscard]] Scene& GetScene() { return m_Scene.GetScene(); }
			[[nodiscard]] AudioEngine& GetEngine() { return *m_Engine; }
			[[nodiscard]] ClipAssetManager& GetAssets() { return m_Assets; }
			[[nodiscard]] AudioSystemSpecification GetSpecification() { return { .Audio = m_Engine.get(), .Assets = &m_Assets }; }
			// M72: the specification of an AudioSystem over `session`'s scene, occluded by its physics and `model`.
			[[nodiscard]] AudioSystemSpecification GetSpecification(PlaySession& session, const AudioOcclusionModel& model)
			{
				return { .Audio = m_Engine.get(), .Assets = &m_Assets, .Physics = &session.GetPhysics(), .Occlusion = &model };
			}

			// M72: a play session of the fixture's scene for its physics only (no audio engine: the test's own AudioSystem plays
			// over the session's scene), one tick in.
			[[nodiscard]] Scope<PlaySession> StartPhysicsSession()
			{
				Result<Scope<PlaySession>> session = Test::StartPhysicsSession(m_Scene, Test::MakePhysicsSessionSpecification(m_Scene));
				REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
				Test::RunTicks(**session, 1);
				return std::move(*session);
			}

			// Publishes `seconds` of a 440 Hz, 48 kHz mono tone as the clip `handle`.
			AssetHandle AddToneClip(uint64_t handle, double seconds = 1.0)
			{
				const Test::TestToneSpecification tone{ .SampleRate = 48000,
					.ChannelCount = 1,
					.FrameCount = static_cast<uint64_t>(seconds * 48000.0),
					.Frequency = 440.0,
					.Amplitude = 0.5 };
				const Ref<AudioClipData> clip = CreateRef<AudioClipData>();
				clip->Encoding = AudioClipEncoding::Pcm16;
				clip->SampleRate = tone.SampleRate;
				clip->ChannelCount = tone.ChannelCount;
				clip->FrameCount = tone.FrameCount;
				clip->Bytes = Test::MakeTonePcm16Bytes(tone);
				m_Assets.Publish(AssetHandle(handle), clip);
				return AssetHandle(handle);
			}

			// An entity at `position` with an AudioSource of `clip`.
			Entity AddSource(std::string_view name, AssetHandle clip, const glm::vec3& position, bool playOnStart = true, bool spatial = true)
			{
				Entity entity = GetScene().CreateEntity(name);
				entity.Patch<TransformComponent>([&position](TransformComponent& transform)
				{
					transform.Translation = position;
				});
				AudioSourceComponent source;
				source.Clip.SetHandle(clip);
				source.PlayOnStart = playOnStart;
				source.Spatial = spatial;
				source.Loop = true;
				source.Attenuation = Attenuation::None;
				entity.AddComponent<AudioSourceComponent>(source);
				return entity;
			}

			// A primary AudioListener at the origin, looking down -Z.
			Entity AddListener(std::string_view name = "Listener", bool primary = true)
			{
				Entity entity = GetScene().CreateEntity(name);
				entity.AddComponent<AudioListenerComponent>(AudioListenerComponent{ .Primary = primary });
				return entity;
			}

			// TransformSystem::Update, then AudioSystem::Update with 1/60 s, then one tick of frames pulled.
			std::vector<float> Frame(AudioSystem& system, uint64_t frames = 800)
			{
				return Frame(GetScene(), system, frames);
			}

			// Frame over `scene` (M72: a play session's).
			std::vector<float> Frame(Scene& scene, AudioSystem& system, uint64_t frames = 800)
			{
				TransformSystem::Update(scene);
				system.Update(1.0 / 60.0);
				std::vector<float> samples(static_cast<size_t>(frames) * AudioChannelCount);
				const Status read = m_Engine->ReadFrames(samples);
				REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
				return samples;
			}
		private:
			Test::SceneTestFixture m_Scene;
			VirtualFileSystem m_Vfs;
			ClipAssetManager m_Assets;
			Scope<AudioEngine> m_Engine;
		};

		// M72: two rooms along +Z, Near (z -5 to 5) and Far (z 5.2 to 15.2), the stone wall between them at z = 5.1 a Custom
		// occluder at half the level and 800 Hz, its doorway "Door" an AudioPortal at x = `doorX` (closed: Openness 0), and the
		// primary listener at (0, 1, 0) in Near.
		void AddTwoRooms(AudioSceneFixture& fixture, float doorX)
		{
			Scene& scene = fixture.GetScene();
			for (const auto& [name, z] : { std::pair<std::string_view, float>{ "Near", 0.0f }, std::pair<std::string_view, float>{ "Far", 10.2f } })
			{
				Entity room = scene.CreateEntity(name);
				room.Patch<TransformComponent>([z](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 1.5f, z);
				});
				room.AddComponent<AudioRoomComponent>(AudioRoomComponent{ .HalfExtents = glm::vec3(5.0f, 3.0f, 5.0f) });
			}
			Entity wall = Test::AddBoxBody(scene, "Wall", glm::vec3(0.0f, 1.5f, 5.1f), glm::vec3(5.0f, 3.0f, 0.1f), BodyType::Static);
			wall.AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Custom, .Transmission = 0.5f, .LowPass = 800.0f });
			Entity door = scene.CreateEntity("Door");
			door.Patch<TransformComponent>([doorX](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(doorX, 1.0f, 5.1f);
			});
			door.AddComponent<AudioPortalComponent>(AudioPortalComponent{ .Openness = 0.0f });
			Entity listener = fixture.AddListener();
			listener.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 1.0f, 0.0f);
			});
		}

		// M72: the session scene's root entity `name` (valid, required).
		Entity FindInScene(Scene& scene, std::string_view name)
		{
			Entity entity = scene.FindEntityByPath(std::format("/{}", name));
			REQUIRE(entity.IsValid());
			return entity;
		}

		void SetOpenness(Scene& scene, float openness)
		{
			FindInScene(scene, "Door").Patch<AudioPortalComponent>([openness](AudioPortalComponent& portal)
			{
				portal.Openness = openness;
			});
		}

		// M72: the engine's snapshot of the voice of the root source `name` (required).
		AudioVoiceInfo GetSourceInfo(Scene& scene, const AudioSystem& system, std::string_view name)
		{
			const std::optional<AudioVoiceInfo> info = system.GetSourceVoice(FindInScene(scene, name));
			REQUIRE(info.has_value());
			return *info;
		}

		// M72: the energy of a capture's two channels, panning aside.
		double MeasureEnergy(const std::vector<float>& samples)
		{
			const AudioLevels levels = MeasureAudioLevels(samples);
			return static_cast<double>(levels.RmsLeft) * levels.RmsLeft + static_cast<double>(levels.RmsRight) * levels.RmsRight;
		}

		// Every issue's code, in report order.
		std::vector<std::string> GetCodes(const std::vector<AudioSceneIssue>& issues)
		{
			std::vector<std::string> codes;
			for (const AudioSceneIssue& issue : issues)
				codes.push_back(issue.Code);
			return codes;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("AudioSystem: listener sources name themselves")
		{
			CHECK(AudioListenerSourceToString(AudioListenerSource::None) == "None");
			CHECK(AudioListenerSourceToString(AudioListenerSource::Listener) == "Listener");
			CHECK(AudioListenerSourceToString(AudioListenerSource::Camera) == "Camera");
			CHECK(AudioSystemEffectPriority < AudioSystemMusicPriority);
			CHECK(AudioNoListenerCode == "AUDIO_NO_LISTENER");
			CHECK(AudioMultiplePrimaryListenersCode == "AUDIO_MULTIPLE_PRIMARY_LISTENERS");
		}

		TEST_CASE("AudioSystem: PlayOnStart sources start with the session and others wait for Play")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity autoplay = fixture.AddSource("Autoplay", clip, glm::vec3(0.0f, 0.0f, -2.0f), true);
			const Entity manual = fixture.AddSource("Manual", clip, glm::vec3(0.0f, 0.0f, -2.0f), false);
			TransformSystem::Update(fixture.GetScene());
			{
				AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
				system.Start();
				CHECK(system.IsPlaying(autoplay));
				CHECK_FALSE(system.IsPlaying(manual));
				CHECK(fixture.GetEngine().GetStats().LiveVoices == 1);
				REQUIRE(system.Play(manual).has_value());
				CHECK(system.IsPlaying(manual));
				CHECK(fixture.GetEngine().GetStats().LiveVoices == 2);
				const std::vector<float> frames = fixture.Frame(system);
				CHECK(MeasureAudioLevels(frames).Peak > 0.0f);
				REQUIRE(system.Stop(autoplay).has_value());
				CHECK_FALSE(system.IsPlaying(autoplay));
				// Stop of a source that does not play changes nothing.
				CHECK(system.Stop(autoplay).has_value());
			}
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);
		}

		TEST_CASE("AudioSystem: a spatial source to the listener's right is louder on the right")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			fixture.AddSource("Right", clip, glm::vec3(10.0f, 0.0f, 0.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			fixture.Frame(system);
			const AudioLevels levels = MeasureAudioLevels(fixture.Frame(system, 4800));
			CHECK(levels.RmsRight > levels.RmsLeft);
			CHECK(system.GetListener().Source == AudioListenerSource::Listener);
		}

		TEST_CASE("AudioSystem: captured PCM of a fixed scene is bit-identical across runs")
		{
			const auto captureOnce = []()
			{
				AudioSceneFixture fixture;
				const AssetHandle music = fixture.AddToneClip(0xa001, 3.0);
				const AssetHandle effect = fixture.AddToneClip(0xa002, 0.25);
				fixture.AddListener();
				fixture.AddSource("Music", music, glm::vec3(0.0f), true, false);
				const Entity moving = fixture.AddSource("Moving", effect, glm::vec3(-5.0f, 0.0f, -3.0f));
				TransformSystem::Update(fixture.GetScene());
				AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
				system.Start();
				fixture.GetEngine().StartCapture();
				for (int frame = 0; frame < 120; ++frame)
				{
					moving.Patch<TransformComponent>([](TransformComponent& transform)
					{
						transform.Translation.x += 0.1f;
					});
					fixture.Frame(system);
					if (frame == 60)
						CHECK(system.PlayOneShot(effect, glm::vec3(2.0f, 0.0f, 0.0f), 0.5f).has_value());
				}
				return fixture.GetEngine().StopCapture();
			};
			const AudioCapture first = captureOnce();
			const AudioCapture second = captureOnce();
			CHECK(first.GetFrameCount() == 120 * 800);
			CHECK(MeasureAudioLevels(first.Samples).Peak > 0.0f);
			CHECK(first.Samples == second.Samples);
		}

		TEST_CASE("AudioSystem: a missing clip yields a diagnostic and silence")
		{
			AudioSceneFixture fixture;
			fixture.AddListener();
			const AssetHandle missing(0xdead);
			const Entity source = fixture.AddSource("Missing", missing, glm::vec3(0.0f, 0.0f, -1.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			// GetOrPlaceholder logs the missing clip once, at Error (§7.2).
			const Test::ExpectLog logged(LogLevel::Error, missing.ToString());
			system.Start();
			// The silent clip plays in its place (§7.2), so the source counts as playing.
			CHECK(system.IsPlaying(source));
			const std::vector<float> frames = fixture.Frame(system, 4800);
			CHECK(MeasureAudioLevels(frames).Peak == 0.0f);
			const std::span<const AssetDiagnostic> diagnostics = fixture.GetAssets().GetDiagnostics();
			REQUIRE(diagnostics.size() == 1);
			CHECK(diagnostics.front().Code == AssetMissingCode);
			CHECK(diagnostics.front().Asset == missing);
			const std::vector<AudioVoiceInfo> voices = fixture.GetEngine().GetVoices();
			REQUIRE(voices.size() == 1);
			CHECK(voices.front().ClipName == BuiltinAssetHandles::SilentClip.ToString());
		}

		TEST_CASE("AudioSystem: the listener is the first primary AudioListener, else the primary camera")
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			CHECK(SelectAudioListener(scene) == AudioListenerSelection{});

			Entity camera = scene.CreateEntity("Camera");
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			AudioListenerSelection selection = SelectAudioListener(scene);
			CHECK(selection.Source == AudioListenerSource::Camera);
			CHECK(selection.Entity == camera.GetUUID());

			Entity secondary = scene.CreateEntity("Secondary");
			secondary.AddComponent<AudioListenerComponent>(AudioListenerComponent{ .Primary = false });
			CHECK(SelectAudioListener(scene).Source == AudioListenerSource::Camera);

			Entity first = scene.CreateEntity("First");
			first.AddComponent<AudioListenerComponent>();
			Entity second = scene.CreateEntity("Second");
			second.AddComponent<AudioListenerComponent>();
			selection = SelectAudioListener(scene);
			CHECK(selection.Source == AudioListenerSource::Listener);
			CHECK(selection.Entity == first.GetUUID());
			CHECK(selection.PrimaryListenerCount == 2);

			// A disabled listener does not count.
			first.SetActive(false);
			TransformSystem::Update(scene);
			selection = SelectAudioListener(scene);
			CHECK(selection.Entity == second.GetUUID());
			CHECK(selection.PrimaryListenerCount == 1);
		}

		TEST_CASE("AudioSystem: several primary listeners raise AUDIO_MULTIPLE_PRIMARY_LISTENERS")
		{
			Test::SceneTestFixture fixture(1, false);
			Scene& scene = fixture.GetScene();
			Entity first = scene.CreateEntity("First");
			first.AddComponent<AudioListenerComponent>();
			CHECK(FindAudioSceneIssues(scene).empty());
			Entity second = scene.CreateEntity("Second");
			second.AddComponent<AudioListenerComponent>();
			Entity third = scene.CreateEntity("Third");
			third.AddComponent<AudioListenerComponent>();
			const std::vector<AudioSceneIssue> issues = FindAudioSceneIssues(scene);
			CHECK(GetCodes(issues) == std::vector<std::string>{ std::string(AudioMultiplePrimaryListenersCode), std::string(AudioMultiplePrimaryListenersCode) });
			REQUIRE(issues.size() == 2);
			CHECK(issues[0].Entity == second.GetUUID());
			CHECK(issues[1].Entity == third.GetUUID());
			CHECK(issues[0].Severity == DiagnosticSeverity::Warning);
			CHECK(issues[0].AutoFixable);
		}

		TEST_CASE("AudioSystem: group volumes belong to the session and destroying the system restores the engine's")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			// What the editor (or an earlier session) left on the engine.
			REQUIRE(engine.SetGroupVolume(AudioGroup::Music, 0.25f).has_value());
			REQUIRE(engine.SetGroupVolume(AudioGroup::Ui, 0.5f).has_value());
			REQUIRE(engine.SetMasterVolume(0.75f).has_value());
			{
				AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
				system.Start();
				// Every session starts from the same mix; the Master volume stays the host's.
				for (const AudioGroup group : { AudioGroup::Music, AudioGroup::Sfx, AudioGroup::Ui })
				{
					CAPTURE(std::string(AudioGroupToString(group)));
					CHECK(system.GetGroupVolume(group) == 1.0f);
					CHECK(engine.GetGroupVolume(group) == 1.0f);
				}
				CHECK(engine.GetMasterVolume() == 0.75f);
				REQUIRE(system.SetGroupVolume(AudioGroup::Sfx, 0.5f).has_value());
				CHECK(system.GetGroupVolume(AudioGroup::Sfx) == 0.5f);
				CHECK(engine.GetGroupVolume(AudioGroup::Sfx) == 0.5f);
				const Status refused = system.SetGroupVolume(AudioGroup::Music, -1.0f);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::InvalidArgument);
			}
			// Stop leaves the editor's mixer as it was.
			CHECK(engine.GetGroupVolume(AudioGroup::Music) == 0.25f);
			CHECK(engine.GetGroupVolume(AudioGroup::Sfx) == 1.0f);
			CHECK(engine.GetGroupVolume(AudioGroup::Ui) == 0.5f);
			CHECK(engine.GetMasterVolume() == 0.75f);
		}

		TEST_CASE("AudioSystem: mixer initialization is idempotent and restores without starting voices")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			REQUIRE(engine.SetGroupVolume(AudioGroup::Music, 0.75f));
			{
				AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
				system.InitializeMix();
				CHECK(system.GetGroupVolume(AudioGroup::Music) == 1.0f);
				REQUIRE(system.SetGroupVolume(AudioGroup::Music, 0.25f));
				system.InitializeMix();
				CHECK(system.GetGroupVolume(AudioGroup::Music) == 0.25f);
			}
			CHECK(engine.GetGroupVolume(AudioGroup::Music) == 0.75f);
		}

		// M28 (Docs/Decisions/0043-m28-game-services.md decision 9): a scene replacement hands the session's mix from the replaced
		// scene's system to the new one, so the volumes stay as the session set them and come back once, at the session's end.
		TEST_CASE("AudioSystem: a mix handed over is restored by the system that adopts it, not by the one that gave it")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			REQUIRE(engine.SetGroupVolume(AudioGroup::Music, 0.75f));
			std::optional<AudioMix> handed;
			{
				AudioSystem replaced(fixture.GetScene(), fixture.GetSpecification());
				replaced.InitializeMix();
				REQUIRE(replaced.SetGroupVolume(AudioGroup::Music, 0.25f));
				handed = replaced.TakeMix();
				REQUIRE(handed.has_value());
				CHECK(handed->Volumes[static_cast<size_t>(AudioGroup::Music)] == 0.75f);
				CHECK_FALSE(replaced.TakeMix().has_value());
			}
			CHECK(engine.GetGroupVolume(AudioGroup::Music) == 0.25f);
			{
				AudioSystem adopting(fixture.GetScene(), fixture.GetSpecification());
				adopting.AdoptMix(*handed);
				CHECK(adopting.GetGroupVolume(AudioGroup::Music) == 0.25f);
				// The adopted mix counts as initialized: InitializeMix keeps the session's volume.
				adopting.InitializeMix();
				CHECK(adopting.GetGroupVolume(AudioGroup::Music) == 0.25f);
			}
			CHECK(engine.GetGroupVolume(AudioGroup::Music) == 0.75f);
			// A system that never initialized the mix hands nothing over.
			AudioSystem idle(fixture.GetScene(), fixture.GetSpecification());
			CHECK_FALSE(idle.TakeMix().has_value());
		}

		TEST_CASE("AudioSystem: spatial sources without a listener or a camera raise AUDIO_NO_LISTENER")
		{
			Test::SceneTestFixture fixture(1, false);
			Scene& scene = fixture.GetScene();
			Entity flat = scene.CreateEntity("Flat");
			AudioSourceComponent nonSpatial;
			nonSpatial.Spatial = false;
			flat.AddComponent<AudioSourceComponent>(nonSpatial);
			CHECK(FindAudioSceneIssues(scene).empty());

			Entity spatial = scene.CreateEntity("Spatial");
			spatial.AddComponent<AudioSourceComponent>();
			const std::vector<AudioSceneIssue> issues = FindAudioSceneIssues(scene);
			REQUIRE(GetCodes(issues) == std::vector<std::string>{ std::string(AudioNoListenerCode) });
			CHECK(issues[0].Entity == spatial.GetUUID());
			CHECK_FALSE(issues[0].AutoFixable);

			Entity camera = scene.CreateEntity("Camera");
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			CHECK(FindAudioSceneIssues(scene).empty());
		}

		TEST_CASE("AudioSystem: component fields reach the voice at every update")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Source", clip, glm::vec3(0.0f, 0.0f, -4.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			AudioSourceComponent& component = source.GetComponent<AudioSourceComponent>();
			component.Volume = 0.25f;
			component.Pitch = 1.5f;
			component.Group = AudioGroup::Music;
			component.MinDistance = 2.0f;
			component.MaxDistance = 8.0f;
			component.Attenuation = Attenuation::Linear;
			component.DopplerFactor = 0.0f;
			fixture.Frame(system);
			const std::vector<AudioVoiceInfo> voices = fixture.GetEngine().GetVoices();
			REQUIRE(voices.size() == 1);
			const AudioVoiceInfo& voice = voices.front();
			CHECK(voice.Owner == source.GetUUID().GetValue());
			// The stealing priority is decided by the group when the voice starts (it began in Sfx).
			CHECK(voice.Priority == AudioSystemEffectPriority);
			CHECK(voice.Settings.Volume == 0.25f);
			CHECK(voice.Settings.Pitch == 1.5f);
			CHECK(voice.Settings.Group == AudioGroup::Music);
			const AudioSpatialization expected{
				.Model = Attenuation::Linear, .MinDistance = 2.0f, .MaxDistance = 8.0f, .Rolloff = 1.0f, .DopplerFactor = 0.0f
			};
			CHECK(voice.Settings.Spatialization == expected);
			CHECK(voice.Transform.Position == glm::vec3(0.0f, 0.0f, -4.0f));
			// A changed clip restarts the playing voice with the new clip, now with the Music group's priority.
			const AssetHandle other = fixture.AddToneClip(0xa002);
			component.Clip.SetHandle(other);
			fixture.Frame(system);
			const std::vector<AudioVoiceInfo> restarted = fixture.GetEngine().GetVoices();
			REQUIRE(restarted.size() == 1);
			CHECK(restarted.front().ClipName == other.ToString());
			CHECK(restarted.front().Priority == AudioSystemMusicPriority);
			// From the clip's start: one frame of playback, as the first voice had after its first frame.
			CHECK(restarted.front().CursorFrames <= voice.CursorFrames);
			// A null clip plays nothing ("null plays nothing", the AudioSource registration).
			component.Clip.SetHandle(AssetHandle());
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetVoices().empty());
			CHECK_FALSE(system.IsPlaying(source));
		}

		TEST_CASE("AudioSystem: destroying or disabling a source's entity releases its voice")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity destroyed = fixture.AddSource("Destroyed", clip, glm::vec3(0.0f));
			const Entity disabled = fixture.AddSource("Disabled", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			REQUIRE(fixture.GetEngine().GetStats().LiveVoices == 2);
			fixture.GetScene().DestroyEntity(destroyed);
			fixture.GetScene().FlushPendingDestroys();
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 1);
			disabled.SetActive(false);
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);
			CHECK_FALSE(system.IsPlaying(disabled));
			// Enabled again, a PlayOnStart source starts again.
			disabled.SetActive(true);
			fixture.Frame(system);
			CHECK(system.IsPlaying(disabled));
		}

		TEST_CASE("AudioSystem: pause holds every voice and resume continues it")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Source", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			REQUIRE(system.PlayOneShot(clip, std::nullopt).has_value());
			fixture.Frame(system);
			system.SetPaused(true);
			CHECK(system.IsPaused());
			const std::vector<AudioVoiceInfo> before = fixture.GetEngine().GetVoices();
			REQUIRE(before.size() == 2);
			const std::vector<float> silence = fixture.Frame(system);
			CHECK(MeasureAudioLevels(silence).Peak == 0.0f);
			const std::vector<AudioVoiceInfo> paused = fixture.GetEngine().GetVoices();
			for (size_t index = 0; index < before.size(); ++index)
			{
				CHECK(paused[index].Paused);
				CHECK(paused[index].CursorFrames == before[index].CursorFrames);
			}
			// A voice started while paused starts paused.
			REQUIRE(system.PlayOneShot(clip, std::nullopt).has_value());
			CHECK(fixture.GetEngine().GetVoices().back().Paused);
			system.SetPaused(false);
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetVoices().front().CursorFrames == before.front().CursorFrames + 800);
			// The script-level Pause survives the session's resume.
			REQUIRE(system.Pause(source).has_value());
			system.SetPaused(true);
			system.SetPaused(false);
			CHECK_FALSE(system.IsPlaying(source));
			REQUIRE(system.Resume(source).has_value());
			CHECK(system.IsPlaying(source));
		}

		// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 3), amended by M40 (Docs/Decisions/0057-m40-music.md
		// decision 14, the owner's answer 4 of ADR 0052): the world pause holds the world's voices, every group's but Music and
		// Ui (the Sfx and Ambience groups'), so a menu, its music and a stinger still sound; a voice is paused while either
		// pause or its own Pause holds it.
		TEST_CASE("AudioSystem: the world pause holds the Sfx and Ambience groups")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Source", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			const Result<AudioVoiceHandle> effect = system.PlayOneShot(clip, std::nullopt);
			const Result<AudioVoiceHandle> click = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Ui);
			const Result<AudioVoiceHandle> stinger = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Music);
			const Result<AudioVoiceHandle> surf = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Ambience);
			REQUIRE(effect.has_value());
			REQUIRE(click.has_value());
			REQUIRE(stinger.has_value());
			REQUIRE(surf.has_value());
			fixture.Frame(system);
			const auto isPaused = [&fixture](AudioVoiceHandle voice)
			{
				const Result<AudioVoiceInfo> info = fixture.GetEngine().GetVoiceInfo(voice);
				REQUIRE(info.has_value());
				return info->Paused;
			};
			const auto sourceVoice = [&fixture, &source]()
			{
				for (const AudioVoiceInfo& voice : fixture.GetEngine().GetVoices())
				{
					if (voice.Owner == source.GetUUID().GetValue())
						return voice;
				}
				FAIL("the source has no voice");
				return AudioVoiceInfo{};
			};
			REQUIRE(sourceVoice().Settings.Group == AudioGroup::Sfx);

			system.SetWorldPaused(true);
			CHECK(system.IsWorldPaused());
			CHECK_FALSE(system.IsPaused());
			CHECK(sourceVoice().Paused);
			CHECK(isPaused(*effect));
			CHECK(isPaused(*surf));
			CHECK_FALSE(isPaused(*click));
			CHECK_FALSE(isPaused(*stinger));
			const uint64_t heldCursor = sourceVoice().CursorFrames;
			const uint64_t surfCursor = fixture.GetEngine().GetVoiceInfo(*surf)->CursorFrames;
			const uint64_t clickCursor = fixture.GetEngine().GetVoiceInfo(*click)->CursorFrames;
			const uint64_t stingerCursor = fixture.GetEngine().GetVoiceInfo(*stinger)->CursorFrames;
			fixture.Frame(system);
			CHECK(sourceVoice().CursorFrames == heldCursor);
			CHECK(fixture.GetEngine().GetVoiceInfo(*surf)->CursorFrames == surfCursor);
			CHECK(fixture.GetEngine().GetVoiceInfo(*click)->CursorFrames == clickCursor + 800);
			CHECK(fixture.GetEngine().GetVoiceInfo(*stinger)->CursorFrames == stingerCursor + 800);
			// Voices started while the world is paused: the Sfx and Ambience groups' start held, the Music and Ui groups' play.
			const Result<AudioVoiceHandle> lateSurf = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Ambience);
			REQUIRE(lateSurf.has_value());
			CHECK(isPaused(*lateSurf));
			const Result<AudioVoiceHandle> lateEffect = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Sfx);
			const Result<AudioVoiceHandle> lateStinger = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Music);
			const Result<AudioVoiceHandle> lateClick = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Ui);
			REQUIRE(lateEffect.has_value());
			REQUIRE(lateStinger.has_value());
			REQUIRE(lateClick.has_value());
			CHECK(isPaused(*lateEffect));
			CHECK_FALSE(isPaused(*lateStinger));
			CHECK_FALSE(isPaused(*lateClick));
			// A source moved into the Music or the Ui group plays on at the next update, and moved back into Sfx it holds
			// again; its own Pause still holds it after the resume.
			source.Patch<AudioSourceComponent>([](AudioSourceComponent& component)
			{
				component.Group = AudioGroup::Music;
			});
			fixture.Frame(system);
			CHECK_FALSE(sourceVoice().Paused);
			source.Patch<AudioSourceComponent>([](AudioSourceComponent& component)
			{
				component.Group = AudioGroup::Sfx;
			});
			fixture.Frame(system);
			CHECK(sourceVoice().Paused);
			source.Patch<AudioSourceComponent>([](AudioSourceComponent& component)
			{
				component.Group = AudioGroup::Ui;
			});
			fixture.Frame(system);
			CHECK_FALSE(sourceVoice().Paused);
			source.Patch<AudioSourceComponent>([](AudioSourceComponent& component)
			{
				component.Group = AudioGroup::Sfx;
			});
			fixture.Frame(system);
			CHECK(sourceVoice().Paused);

			// The play-mode pause holds every voice, whatever the world pause.
			system.SetPaused(true);
			system.SetWorldPaused(false);
			CHECK(isPaused(*effect));
			CHECK(isPaused(*click));
			system.SetPaused(false);
			CHECK_FALSE(isPaused(*effect));
			CHECK_FALSE(isPaused(*surf));
			CHECK_FALSE(isPaused(*lateEffect));
			CHECK_FALSE(sourceVoice().Paused);
			REQUIRE(system.Pause(source).has_value());
			system.SetWorldPaused(true);
			system.SetWorldPaused(false);
			CHECK_FALSE(system.IsPlaying(source));
			// Resuming the source while the world is paused leaves it held by the world pause, then the resume releases it.
			system.SetWorldPaused(true);
			REQUIRE(system.Resume(source).has_value());
			CHECK(sourceVoice().Paused);
			system.SetWorldPaused(false);
			CHECK_FALSE(sourceVoice().Paused);
			CHECK(system.IsPlaying(source));
		}

		TEST_CASE("AudioSystem: PlayOneShot is non-spatial without a position and plays in the Sfx group by default")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001, 0.1);
			fixture.AddListener();
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			const Result<AudioVoiceHandle> flat = system.PlayOneShot(clip, std::nullopt);
			REQUIRE_MESSAGE(flat.has_value(), flat.error().ToString());
			const Result<AudioVoiceInfo> flatInfo = fixture.GetEngine().GetVoiceInfo(*flat);
			REQUIRE(flatInfo.has_value());
			CHECK_FALSE(flatInfo->Settings.Spatial);
			CHECK(flatInfo->Settings.Group == AudioGroup::Sfx);
			CHECK(flatInfo->Settings.Volume == 1.0f);
			CHECK_FALSE(flatInfo->Settings.Loop);
			CHECK(flatInfo->Owner == 0);
			CHECK(flatInfo->Priority == AudioSystemEffectPriority);

			const Result<AudioVoiceHandle> placed = system.PlayOneShot(clip, glm::vec3(1.0f, 2.0f, 3.0f), 0.5f, AudioGroup::Ui);
			REQUIRE(placed.has_value());
			const Result<AudioVoiceInfo> placedInfo = fixture.GetEngine().GetVoiceInfo(*placed);
			REQUIRE(placedInfo.has_value());
			CHECK(placedInfo->Settings.Spatial);
			CHECK(placedInfo->Settings.Group == AudioGroup::Ui);
			CHECK(placedInfo->Settings.Volume == 0.5f);
			CHECK(placedInfo->Transform.Position == glm::vec3(1.0f, 2.0f, 3.0f));

			CHECK_FALSE(system.PlayOneShot(AssetHandle(), std::nullopt).has_value());
			CHECK_FALSE(system.PlayOneShot(clip, std::nullopt, -1.0f).has_value());
			// One-shots end on their own: 0.1 s.
			fixture.Frame(system, 4800);
			fixture.Frame(system);
			CHECK_FALSE(fixture.GetEngine().IsVoiceAlive(*flat));
		}

		// M40 (Docs/Decisions/0057-m40-music.md decision 13; World Tree's brief 20): a stinger played as a Music one-shot is
		// never stolen by the effects of a full pool, as a Music source is not.
		TEST_CASE("AudioSystem: a Music one-shot starts at music priority")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			// The stinger is the oldest voice, so at effect priority it would be the first one stolen (the W40.2 review).
			const Result<AudioVoiceHandle> stinger = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Music);
			const Result<AudioVoiceHandle> effect = system.PlayOneShot(clip, std::nullopt);
			const Result<AudioVoiceHandle> click = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Ui);
			REQUIRE(effect.has_value());
			REQUIRE(stinger.has_value());
			REQUIRE(click.has_value());
			const auto priorityOf = [&fixture](AudioVoiceHandle voice)
			{
				const Result<AudioVoiceInfo> info = fixture.GetEngine().GetVoiceInfo(voice);
				REQUIRE(info.has_value());
				return info->Priority;
			};
			CHECK(priorityOf(*stinger) == AudioSystemMusicPriority);
			CHECK(priorityOf(*effect) == AudioSystemEffectPriority);
			CHECK(priorityOf(*click) == AudioSystemEffectPriority);
			// A full pool: a new effect steals the oldest effect, never the stinger.
			while (fixture.GetEngine().GetVoices().size() < MaxAudioVoices)
				REQUIRE(system.PlayOneShot(clip, std::nullopt).has_value());
			const uint64_t stolen = fixture.GetEngine().GetStats().StolenVoices;
			REQUIRE(system.PlayOneShot(clip, std::nullopt).has_value());
			CHECK(fixture.GetEngine().GetStats().StolenVoices == stolen + 1);
			CHECK_FALSE(fixture.GetEngine().IsVoiceAlive(*effect));
			CHECK(fixture.GetEngine().IsVoiceAlive(*stinger));
		}

		TEST_CASE("AudioSystem: one-shot requests are bounded per frame and the next frame admits them again")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001, 0.1);
			fixture.AddListener();
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			// Each request starts a voice, stealing the oldest one-shot once the pool is full.
			for (uint32_t index = 0; index < MaxAudioOneShotsPerFrame; ++index)
			{
				const Result<AudioVoiceHandle> started = system.PlayOneShot(clip, std::nullopt);
				REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			}
			CHECK(fixture.GetEngine().GetStats().StartedVoices == MaxAudioOneShotsPerFrame);
			CHECK(fixture.GetEngine().GetStats().LiveVoices == MaxAudioVoices);

			// Arguments are checked first; a valid request past the limit starts nothing and names the limit.
			const Result<AudioVoiceHandle> invalid = system.PlayOneShot(clip, std::nullopt, -1.0f);
			REQUIRE_FALSE(invalid.has_value());
			CHECK(invalid.error().GetCode() == ErrorCode::InvalidArgument);
			const Result<AudioVoiceHandle> refused = system.PlayOneShot(clip, glm::vec3(1.0f, 0.0f, 0.0f));
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::InvalidState);
			CHECK(refused.error().ToString().find(std::format("at most {} one-shots start per frame", MaxAudioOneShotsPerFrame)) != std::string::npos);
			CHECK(fixture.GetEngine().GetStats().StartedVoices == MaxAudioOneShotsPerFrame);

			// The next frame's Update opens a new window.
			fixture.Frame(system);
			const Result<AudioVoiceHandle> next = system.PlayOneShot(clip, std::nullopt);
			REQUIRE_MESSAGE(next.has_value(), next.error().ToString());
			CHECK(fixture.GetEngine().GetStats().StartedVoices == MaxAudioOneShotsPerFrame + 1);
			CHECK(fixture.GetEngine().GetStats().LiveVoices == MaxAudioVoices);
		}

		TEST_CASE("AudioSystem: sources created during play with PlayOnStart start at the next update")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);
			const Entity spawned = fixture.AddSource("Spawned", clip, glm::vec3(0.0f));
			CHECK_FALSE(system.IsPlaying(spawned));
			fixture.Frame(system);
			CHECK(system.IsPlaying(spawned));
		}

		TEST_CASE("AudioSystem: a source's velocity comes from its world-position delta")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Moving", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetVoices().front().Transform.Velocity == glm::vec3(0.0f));
			source.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(1.0f, 0.0f, 0.0f);
			});
			fixture.Frame(system);
			// One metre in 1/60 s.
			CHECK(fixture.GetEngine().GetVoices().front().Transform.Velocity.x == doctest::Approx(60.0f));
			// A zero delta reports no velocity.
			system.Update(0.0);
			CHECK(fixture.GetEngine().GetVoices().front().Transform.Velocity == glm::vec3(0.0f));
		}

		TEST_CASE("AudioSystem: a source or listener that jumps faster than sound has no velocity")
		{
			// A teleport, a respawn or a camera cut is a jump, not motion: its velocity would Doppler-shift every voice for a
			// frame. A position that moves at or above the speed of sound (343.3 m/s) in one frame reports no velocity.
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			const Entity listener = fixture.AddListener();
			const Entity source = fixture.AddSource("Jumping", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			fixture.Frame(system);
			// 5 m in 1/60 s is 300 m/s: motion.
			source.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(5.0f, 0.0f, 0.0f);
			});
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetVoices().front().Transform.Velocity.x == doctest::Approx(300.0f));
			// 10 m more in 1/60 s is 600 m/s: a jump.
			source.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(15.0f, 0.0f, 0.0f);
			});
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetVoices().front().Transform.Velocity == glm::vec3(0.0f));
			// The listener is held to the same rule: 100 m in one frame.
			listener.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, 100.0f);
			});
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetListener().Position == glm::vec3(0.0f, 0.0f, 100.0f));
			CHECK(fixture.GetEngine().GetListener().Velocity == glm::vec3(0.0f));
			// The frame after a jump measures from the new position.
			listener.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, 101.0f);
			});
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetListener().Velocity.z == doctest::Approx(60.0f));
		}

		TEST_CASE("AudioSystem: a spatial source is heard at its rendered pose and that pose's velocity")
		{
			// Physics and FixedUpdate scripts move entities only inside fixed steps, of which a frame runs 0 to
			// MaxStepsPerFrame: the world pose of a moving body stands still on some frames and jumps on others. The rendered
			// pose (§5.2) moves with the frame's time, so the voice is heard where the body is drawn and at its speed
			// (Docs/Decisions/0016-m8-m11-m12-integration.md decision 8).
			AudioSceneFixture fixture;
			Scene& scene = fixture.GetScene();
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			Entity source = fixture.AddSource("Body", clip, glm::vec3(0.0f));
			TransformSystem::Update(scene);
			AudioSystem system(scene, fixture.GetSpecification());
			system.Start();

			// A fixed step moved the body from x = 0 (the interpolation snapshot's previous pose) to x = 1; the frame's alpha
			// is 0.25, so it is drawn at x = 0.25, a quarter metre on in 1/60 s.
			source.AddComponent<PreviousWorldTransformComponent>(PreviousWorldTransformComponent{ .Matrix = glm::mat4(1.0f) });
			source.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(1.0f, 0.0f, 0.0f);
			});
			scene.SetInterpolationAlpha(0.25f);
			fixture.Frame(system);
			AudioVoiceInfo voice = fixture.GetEngine().GetVoices().front();
			CHECK(voice.Transform.Position.x == doctest::Approx(0.25f));
			CHECK(voice.Transform.Velocity.x == doctest::Approx(15.0f));
			// The next frame runs no step: the world pose stands still and the drawn one moves on by another quarter metre.
			scene.SetInterpolationAlpha(0.5f);
			fixture.Frame(system);
			voice = fixture.GetEngine().GetVoices().front();
			CHECK(voice.Transform.Position.x == doctest::Approx(0.5f));
			CHECK(voice.Transform.Velocity.x == doctest::Approx(15.0f));

			// Teleported (InterpolationResetTag, PlaySession::MarkTeleported): drawn and heard at its current pose, with no
			// velocity, although 2.5 m in 1/60 s is slower than sound.
			source.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.0f, 0.0f, 0.0f);
			});
			source.AddComponent<InterpolationResetTag>();
			fixture.Frame(system);
			voice = fixture.GetEngine().GetVoices().front();
			CHECK(voice.Transform.Position.x == doctest::Approx(3.0f));
			CHECK(voice.Transform.Velocity == glm::vec3(0.0f));
			// Written outside the fixed steps on the next frame as well (a script's OnUpdate): a pose that stays reset moves.
			source.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.5f, 0.0f, 0.0f);
			});
			fixture.Frame(system);
			voice = fixture.GetEngine().GetVoices().front();
			CHECK(voice.Transform.Position.x == doctest::Approx(3.5f));
			CHECK(voice.Transform.Velocity.x == doctest::Approx(30.0f));
		}

		TEST_CASE("AudioSystem: the listener is heard from its rendered pose, and its ancestor's teleport stops its velocity")
		{
			AudioSceneFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity rig = scene.CreateEntity("Rig");
			Entity ear = scene.CreateEntity("Ear", rig);
			ear.AddComponent<AudioListenerComponent>(AudioListenerComponent{ .Primary = true });
			TransformSystem::Update(scene);
			AudioSystem system(scene, fixture.GetSpecification());
			system.Start();

			// A fixed step moved the rig from z = 0 to z = 2; at alpha 0.5 the ear is drawn at z = 1, a metre on in 1/60 s.
			rig.AddComponent<PreviousWorldTransformComponent>(PreviousWorldTransformComponent{ .Matrix = glm::mat4(1.0f) });
			ear.AddComponent<PreviousWorldTransformComponent>(PreviousWorldTransformComponent{ .Matrix = glm::mat4(1.0f) });
			rig.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, 2.0f);
			});
			scene.SetInterpolationAlpha(0.5f);
			fixture.Frame(system);
			AudioListenerPose pose = fixture.GetEngine().GetListener();
			CHECK(pose.Position.z == doctest::Approx(1.0f));
			CHECK(pose.Velocity.z == doctest::Approx(60.0f));
			scene.SetInterpolationAlpha(0.75f);
			fixture.Frame(system);
			pose = fixture.GetEngine().GetListener();
			CHECK(pose.Position.z == doctest::Approx(1.5f));
			CHECK(pose.Velocity.z == doctest::Approx(30.0f));

			// The rig is teleported 2.5 m on: the ear's pose stops interpolating with its ancestor's and has no velocity.
			rig.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, 4.0f);
			});
			rig.AddComponent<InterpolationResetTag>();
			fixture.Frame(system);
			pose = fixture.GetEngine().GetListener();
			CHECK(pose.Position.z == doctest::Approx(4.0f));
			CHECK(pose.Velocity == glm::vec3(0.0f));
		}

		TEST_CASE("AudioSystem: destroying the system releases every voice and clip")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			fixture.AddSource("Source", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			{
				AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
				system.Start();
				REQUIRE(system.PlayOneShot(clip, std::nullopt).has_value());
				CHECK(fixture.GetEngine().GetStats().LiveVoices == 2);
				CHECK(fixture.GetEngine().GetStats().RegisteredClips == 1);
			}
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);
			CHECK(fixture.GetEngine().GetStats().RegisteredClips == 0);
		}

		TEST_CASE("AudioSystem: MakeAudioClipSource names the clip by its handle and keeps the data alive")
		{
			Ref<AudioClipData> pcm = CreateRef<AudioClipData>(CreateSilentAudioClip());
			const AudioClipSource source = MakeAudioClipSource(AssetHandle(0x1234), 3, pcm);
			CHECK(source.Name == "0000000000001234");
			CHECK(source.Version == 3);
			CHECK(source.Format == AudioClipFormat::Pcm16);
			CHECK(source.SampleRate == 48000);
			CHECK(source.ChannelCount == 1);
			CHECK_FALSE(source.Stream);
			REQUIRE(source.Bytes != nullptr);
			CHECK(source.Bytes.get() == &pcm->Bytes);
			pcm.reset();
			CHECK(source.Bytes->size() == 4800 * sizeof(int16_t));

			const Ref<AudioClipData> encoded = CreateRef<AudioClipData>();
			encoded->Encoding = AudioClipEncoding::Vorbis;
			encoded->Stream = true;
			encoded->Bytes = Buffer(16);
			const AudioClipSource streamed = MakeAudioClipSource(AssetHandle(0x99), 1, encoded);
			CHECK(streamed.Format == AudioClipFormat::Encoded);
			CHECK(streamed.Stream);
		}

		TEST_CASE("AudioSystem: disabled listeners, cameras and sources do not count for the audio checks")
		{
			Test::SceneTestFixture fixture(1, false);
			Scene& scene = fixture.GetScene();
			Entity spatial = scene.CreateEntity("Spatial");
			spatial.AddComponent<AudioSourceComponent>();
			Entity camera = scene.CreateEntity("Camera");
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			CHECK(FindAudioSceneIssues(scene).empty());
			// A disabled camera does not listen.
			camera.SetActive(false);
			CHECK(GetCodes(FindAudioSceneIssues(scene)) == std::vector<std::string>{ std::string(AudioNoListenerCode) });
			// Neither does a disabled listener, nor a secondary one.
			Entity group = scene.CreateEntity("Group");
			group.SetActive(false);
			Entity disabledEar = scene.CreateEntity("DisabledEar", group);
			disabledEar.AddComponent<AudioListenerComponent>();
			Entity secondaryEar = scene.CreateEntity("SecondaryEar");
			secondaryEar.AddComponent<AudioListenerComponent>(AudioListenerComponent{ .Primary = false });
			CHECK(GetCodes(FindAudioSceneIssues(scene)) == std::vector<std::string>{ std::string(AudioNoListenerCode) });
			CHECK(SelectAudioListener(scene) == AudioListenerSelection{});
			// A disabled spatial source is not heard at all.
			spatial.SetActive(false);
			CHECK(FindAudioSceneIssues(scene).empty());
			// Enabling the group brings its listener back, as the only primary one.
			group.SetActive(true);
			const AudioListenerSelection selection = SelectAudioListener(scene);
			CHECK(selection.Source == AudioListenerSource::Listener);
			CHECK(selection.Entity == disabledEar.GetUUID());
			CHECK(selection.PrimaryListenerCount == 1);
		}

		TEST_CASE("AudioSystem: the AudioSource methods check their entity")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Source", clip, glm::vec3(0.0f), false);
			const Entity silent = fixture.GetScene().CreateEntity("Silent");
			Test::SceneTestFixture other(2, true);
			const Entity stranger = other.GetScene().CreateEntity("Stranger");
			stranger.AddComponent<AudioSourceComponent>();
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();

			for (const Entity entity : { silent, stranger, Entity() })
			{
				const Status played = system.Play(entity);
				REQUIRE_FALSE(played.has_value());
				CHECK(played.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK_FALSE(system.Stop(entity).has_value());
				CHECK_FALSE(system.IsPlaying(entity));
			}
			// Stop, Pause and Resume of a source that does not play change nothing.
			CHECK(system.Stop(source).has_value());
			CHECK(system.Pause(source).has_value());
			CHECK(system.Resume(source).has_value());
			CHECK_FALSE(system.IsPlaying(source));
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);

			// A disabled source refuses Play and Resume.
			source.SetActive(false);
			const Status disabled = system.Play(source);
			REQUIRE_FALSE(disabled.has_value());
			CHECK(disabled.error().GetCode() == ErrorCode::InvalidState);
			const Status resumed = system.Resume(source);
			REQUIRE_FALSE(resumed.has_value());
			CHECK(resumed.error().GetCode() == ErrorCode::InvalidState);
			source.SetActive(true);

			// Play restarts a playing source from the start.
			REQUIRE(system.Play(source).has_value());
			fixture.Frame(system);
			REQUIRE(system.Play(source).has_value());
			const std::vector<AudioVoiceInfo> voices = fixture.GetEngine().GetVoices();
			REQUIRE(voices.size() == 1);
			CHECK(voices.front().CursorFrames == 0);
			CHECK(voices.front().Owner == source.GetUUID().GetValue());
		}

		TEST_CASE("AudioSystem: removing the AudioSource releases its voice and adding one plays it on start")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Source", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			REQUIRE(system.IsPlaying(source));
			source.RemoveComponent<AudioSourceComponent>();
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);

			AudioSourceComponent again;
			again.Clip.SetHandle(clip);
			again.PlayOnStart = true;
			again.Spatial = false;
			source.AddComponent<AudioSourceComponent>(again);
			CHECK_FALSE(system.IsPlaying(source));
			fixture.Frame(system);
			CHECK(system.IsPlaying(source));
			const std::vector<AudioVoiceInfo> voices = fixture.GetEngine().GetVoices();
			REQUIRE(voices.size() == 1);
			CHECK_FALSE(voices.front().Settings.Spatial);
		}

		TEST_CASE("AudioSystem: a disabled PlayOnStart source starts when its entity is enabled")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Source", clip, glm::vec3(0.0f));
			source.SetActive(false);
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			CHECK_FALSE(system.IsPlaying(source));
			fixture.Frame(system);
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 0);
			source.SetActive(true);
			fixture.Frame(system);
			CHECK(system.IsPlaying(source));
		}

		TEST_CASE("AudioSystem: the primary camera listens when there is no listener, with its pose and velocity")
		{
			AudioSceneFixture fixture;
			Entity camera = fixture.GetScene().CreateEntity("Camera");
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			camera.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(1.0f, 2.0f, 3.0f);
			});
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			CHECK(system.GetListener().Source == AudioListenerSource::Camera);
			CHECK(system.GetListener().Entity == camera.GetUUID());
			AudioListenerPose pose = fixture.GetEngine().GetListener();
			CHECK(pose.Position == glm::vec3(1.0f, 2.0f, 3.0f));
			CHECK(pose.Forward == glm::vec3(0.0f, 0.0f, -1.0f));
			CHECK(pose.Up == glm::vec3(0.0f, 1.0f, 0.0f));
			CHECK(pose.Velocity == glm::vec3(0.0f));

			// Half a metre along +X in 1/60 s; a quarter turn about +Y looks down -X.
			camera.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.x += 0.5f;
				transform.Rotation = TransformSystem::QuaternionFromEulerDegrees(glm::vec3(0.0f, 90.0f, 0.0f));
			});
			fixture.Frame(system);
			pose = fixture.GetEngine().GetListener();
			CHECK(pose.Position == glm::vec3(1.5f, 2.0f, 3.0f));
			CHECK(pose.Velocity.x == doctest::Approx(30.0f));
			CHECK(pose.Forward.x == doctest::Approx(-1.0f));
			CHECK(pose.Forward.z == doctest::Approx(0.0f).epsilon(1e-6));

			// A listener takes over from the camera; its first frame has no velocity.
			const Entity listener = fixture.AddListener();
			fixture.Frame(system);
			CHECK(system.GetListener().Entity == listener.GetUUID());
			CHECK(fixture.GetEngine().GetListener().Position == glm::vec3(0.0f));
			CHECK(fixture.GetEngine().GetListener().Velocity == glm::vec3(0.0f));
		}

		TEST_CASE("AudioSystem: without an asset manager every clip plays the silent clip with one warning each")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			fixture.AddSource("First", clip, glm::vec3(0.0f));
			fixture.AddSource("Second", clip, glm::vec3(0.0f));
			TransformSystem::Update(fixture.GetScene());
			const Test::ExpectLog warned(LogLevel::Warn, clip.ToString());
			{
				AudioSystem system(fixture.GetScene(), AudioSystemSpecification{ .Audio = &fixture.GetEngine(), .Assets = nullptr });
				system.Start();
				const std::vector<AudioVoiceInfo> voices = fixture.GetEngine().GetVoices();
				REQUIRE(voices.size() == 2);
				for (const AudioVoiceInfo& voice : voices)
					CHECK(voice.ClipName == BuiltinAssetHandles::SilentClip.ToString());
				CHECK(fixture.GetEngine().GetStats().RegisteredClips == 1);
				CHECK(MeasureAudioLevels(fixture.Frame(system)).Peak == 0.0f);
			}
			CHECK(warned.GetMatchCount() == 1);
		}

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): Start and Update walk the AudioSource view in canonical
		// order, so voices start in canonical order whatever order the components were added in, and an update visits the
		// sources only (the scene's EntitiesVisited).
		TEST_CASE("AudioSystem: sources start in canonical order whatever order their components were added in, and an update visits only them")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			Scene& scene = fixture.GetScene();
			Entity first = scene.CreateEntity("First");
			Entity second = scene.CreateEntity("Second");
			Entity third = scene.CreateEntity("Third");
			for (int index = 0; index < 8; ++index)
				static_cast<void>(scene.CreateEntity("Prop"));
			AudioSourceComponent source;
			source.Clip.SetHandle(clip);
			source.PlayOnStart = true;
			source.Loop = true;
			third.AddComponent<AudioSourceComponent>(source);
			first.AddComponent<AudioSourceComponent>(source);
			second.AddComponent<AudioSourceComponent>(source);
			TransformSystem::Update(scene);
			AudioSystem system(scene, fixture.GetSpecification());
			system.Start();
			std::vector<AudioVoiceInfo> voices = fixture.GetEngine().GetVoices();
			REQUIRE(voices.size() == 3);
			CHECK(voices[0].Owner == first.GetUUID().GetValue());
			CHECK(voices[1].Owner == second.GetUUID().GetValue());
			CHECK(voices[2].Owner == third.GetUUID().GetValue());

			TransformSystem::Update(scene);
			const uint64_t visited = scene.GetEntitiesVisited();
			system.Update(1.0 / 60.0);
			CHECK(scene.GetEntitiesVisited() - visited == 3);

			// Sources added during play start at the next update, in canonical order too: Late before Later, the reverse of the
			// order their components were added in.
			Entity late = scene.CreateEntity("Late");
			Entity later = scene.CreateEntity("Later");
			later.AddComponent<AudioSourceComponent>(source);
			late.AddComponent<AudioSourceComponent>(source);
			fixture.Frame(system);
			voices = fixture.GetEngine().GetVoices();
			REQUIRE(voices.size() == 5);
			CHECK(voices[3].Owner == late.GetUUID().GetValue());
			CHECK(voices[4].Owner == later.GetUUID().GetValue());
		}

		// M43: the listener rule and the audio checks read the AudioListener and AudioSource views in canonical order, so a
		// reparent that changes the order changes which listener is first, whatever order the components were added in.
		TEST_CASE("AudioSystem: the first primary listener and the extra listeners follow canonical order after a reparent")
		{
			Test::SceneTestFixture fixture(1, false);
			Scene& scene = fixture.GetScene();
			Entity first = scene.CreateEntity("First");
			Entity second = scene.CreateEntity("Second");
			second.AddComponent<AudioListenerComponent>();
			first.AddComponent<AudioListenerComponent>();
			AudioListenerSelection selection = SelectAudioListener(scene);
			CHECK(selection.Entity == first.GetUUID());
			CHECK(selection.PrimaryListenerCount == 2);
			std::vector<AudioSceneIssue> issues = FindAudioSceneIssues(scene);
			REQUIRE(issues.size() == 1);
			CHECK(issues[0].Entity == second.GetUUID());

			// Second to the front of the roots, then First below it: Second comes first.
			REQUIRE(scene.SetParent(second, Entity{}, 0u).has_value());
			REQUIRE(scene.SetParent(first, second).has_value());
			selection = SelectAudioListener(scene);
			CHECK(selection.Entity == second.GetUUID());
			issues = FindAudioSceneIssues(scene);
			REQUIRE(issues.size() == 1);
			CHECK(issues[0].Entity == first.GetUUID());

			// Spatial sources without any listener or camera: AUDIO_NO_LISTENER names the first in canonical order.
			Test::SceneTestFixture silent(1, false);
			Scene& unheard = silent.GetScene();
			Entity early = unheard.CreateEntity("Early");
			Entity tail = unheard.CreateEntity("Tail");
			AudioSourceComponent spatial;
			spatial.Spatial = true;
			tail.AddComponent<AudioSourceComponent>(spatial);
			early.AddComponent<AudioSourceComponent>(spatial);
			issues = FindAudioSceneIssues(unheard);
			REQUIRE(issues.size() == 1);
			CHECK(issues[0].Code == AudioNoListenerCode);
			CHECK(issues[0].Entity == early.GetUUID());
		}

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3G): the listener's reverb, the sources' effects
		// and start frames, the session's mix.

		TEST_CASE("AudioSystem: the listener's reverb follows the zones at its rendered pose at every update")
		{
			AudioSceneFixture fixture;
			const Entity listener = fixture.AddListener();
			// A Cave box 10 x 6 x 10 m centred 20 m ahead, its fade 2 m; an OpenAir sphere everywhere around, of a lower
			// priority, so the cave wins inside and the open air fills the rest.
			Entity cave = fixture.GetScene().CreateEntity("Cave");
			cave.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, -20.0f);
			});
			cave.AddComponent<AudioReverbZoneComponent>(AudioReverbZoneComponent{ .Shape = AudioZoneShape::Box, .BlendDistance = 2.0f, .Preset = AudioReverbPreset::Cave, .Priority = 1 });
			Entity open = fixture.GetScene().CreateEntity("Open");
			open.AddComponent<AudioReverbZoneComponent>(AudioReverbZoneComponent{ .Shape = AudioZoneShape::Sphere, .Radius = 100.0f, .BlendDistance = 0.0f, .Preset = AudioReverbPreset::OpenAir });
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			const AudioReverbSettings openAir = GetAudioReverbPreset(AudioReverbPreset::OpenAir);
			const AudioReverbSettings caveReverb = GetAudioReverbPreset(AudioReverbPreset::Cave);
			// On the beach: the open air at once from Start.
			CHECK(system.GetReverb().Settings == openAir);
			CHECK(system.GetReverb().Zones == std::vector<AudioZoneWeight>{ { open.GetUUID(), 1.0f } });
			CHECK(fixture.GetEngine().GetReverb() == openAir);
			const auto moveTo = [&fixture, &system, &listener](float z)
			{
				listener.Patch<TransformComponent>([z](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 0.0f, z);
				});
				fixture.Frame(system);
			};
			// 1 m inside the cave's face: half the cave, the open air the other half.
			moveTo(-16.0f);
			CHECK(system.GetReverb().Settings.Wet == doctest::Approx(0.5f * caveReverb.Wet + 0.5f * openAir.Wet));
			CHECK(system.GetReverb().Zones == std::vector<AudioZoneWeight>{ { cave.GetUUID(), 0.5f }, { open.GetUUID(), 1.0f } });
			// Deep inside: the cave alone; the engine goes there over AudioEffectRampFrames.
			moveTo(-20.0f);
			CHECK(system.GetReverb().Settings == caveReverb);
			CHECK(fixture.GetEngine().GetReverb() == caveReverb);
			// The blend is measured where things are drawn, not where they are: a fixed step moved the listener from z = -12 to
			// z = -20, so at alpha 0.5 it is heard at z = -16, 1 m inside the cave's face again.
			Scene& scene = fixture.GetScene();
			listener.AddComponent<PreviousWorldTransformComponent>(
				PreviousWorldTransformComponent{ .Matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -12.0f)) });
			scene.SetInterpolationAlpha(0.5f);
			fixture.Frame(system);
			CHECK(system.GetReverb().Zones == std::vector<AudioZoneWeight>{ { cave.GetUUID(), 0.5f }, { open.GetUUID(), 1.0f } });
			CHECK(system.GetReverb().Settings.Wet == doctest::Approx(0.5f * caveReverb.Wet + 0.5f * openAir.Wet));
			// And the zone at its own: the cave moved from z = -21 to z = -20 is drawn at z = -20.5, its face at z = -15.5, so
			// the listener is 0.5 m inside, a quarter of the way through the 2 m fade.
			cave.AddComponent<PreviousWorldTransformComponent>(
				PreviousWorldTransformComponent{ .Matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -21.0f)) });
			fixture.Frame(system);
			CHECK(system.GetReverb().Zones == std::vector<AudioZoneWeight>{ { cave.GetUUID(), 0.25f }, { open.GetUUID(), 1.0f } });
			CHECK(system.GetReverb().Settings.Wet == doctest::Approx(0.25f * caveReverb.Wet + 0.75f * openAir.Wet));
			scene.SetInterpolationAlpha(1.0f);
			fixture.Frame(system);
			CHECK(system.GetReverb().Settings == caveReverb);
			// A disabled zone leaves the blend at the next update.
			cave.SetActive(false);
			fixture.Frame(system);
			CHECK(system.GetReverb().Settings == openAir);
			// Outside every zone the wet goes to 0, the rest held.
			open.SetActive(false);
			fixture.Frame(system);
			CHECK(system.GetReverb().Settings == AudioReverbSettings{ .RoomSize = openAir.RoomSize, .Damping = openAir.Damping, .Width = openAir.Width, .Wet = 0.0f });
			CHECK(system.GetReverb().Zones.empty());
		}

		TEST_CASE("AudioSystem: AudioSourceEffects' filter and send reach the voice at every update")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Drip", clip, glm::vec3(0.0f, 0.0f, -2.0f));
			source.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .LowPass = 800.0f, .HighPass = 50.0f, .ReverbSend = 2.0f });
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			const auto settings = [&system, &source]()
			{
				const std::optional<AudioVoiceInfo> info = system.GetSourceVoice(source);
				REQUIRE(info.has_value());
				return info->Settings;
			};
			CHECK(settings().Filter == AudioFilterSettings{ .LowPass = 800.0f, .HighPass = 50.0f });
			CHECK(settings().ReverbSend == 2.0f);
			source.Patch<AudioSourceEffectsComponent>([](AudioSourceEffectsComponent& effects)
			{
				effects.LowPass = 0.0f;
				effects.ReverbSend = 0.0f;
			});
			fixture.Frame(system);
			CHECK(settings().Filter == AudioFilterSettings{ .HighPass = 50.0f });
			CHECK(settings().ReverbSend == 0.0f);
			// A value a runtime system wrote out of range is clamped into the engine's.
			source.Patch<AudioSourceEffectsComponent>([](AudioSourceEffectsComponent& effects)
			{
				effects.LowPass = 5.0f;
				effects.HighPass = 90000.0f;
				effects.ReverbSend = 9.0f;
			});
			fixture.Frame(system);
			CHECK(settings().Filter == AudioFilterSettings{ .LowPass = MinAudioFilterHz, .HighPass = MaxAudioFilterHz });
			CHECK(settings().ReverbSend == MaxAudioReverbSend);
			// Without the component the voice is unfiltered at its group's send.
			source.RemoveComponent<AudioSourceEffectsComponent>();
			fixture.Frame(system);
			CHECK(settings().Filter == AudioFilterSettings{});
			CHECK(settings().ReverbSend == 1.0f);
		}

		TEST_CASE("AudioSystem: StartOffset starts a voice at its frame, modulo the clip for a loop, and past a once-played clip's end starts none")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001, 1.0);
			fixture.AddListener();
			const auto addOffset = [&fixture, clip](std::string_view name, float offset, bool loop)
			{
				Entity entity = fixture.AddSource(name, clip, glm::vec3(0.0f, 0.0f, -2.0f));
				entity.Patch<AudioSourceComponent>([loop](AudioSourceComponent& source)
				{
					source.Loop = loop;
				});
				entity.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .StartOffset = offset });
				return entity;
			};
			const Entity quarter = addOffset("Quarter", 0.25f, true);
			const Entity wrapped = addOffset("Wrapped", 1.5f, true);
			const Entity late = addOffset("Late", 0.5f, false);
			const Entity past = addOffset("Past", 2.0f, false);
			// An offset a runtime system wrote past the field's range plays as MaxAudioStartOffsetSeconds: 172,800,000 frames,
			// 28,800 into a looping 0.7 s clip (33,600 frames).
			Entity huge = addOffset("Huge", 1.0e30f, true);
			const AssetHandle shortClip = fixture.AddToneClip(0xa002, 0.7);
			huge.Patch<AudioSourceComponent>([shortClip](AudioSourceComponent& source)
			{
				source.Clip.SetHandle(shortClip);
			});
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			const auto startFrame = [&system](const Entity& entity)
			{
				const std::optional<AudioVoiceInfo> info = system.GetSourceVoice(entity);
				REQUIRE(info.has_value());
				CHECK(info->CursorFrames == info->StartFrame);
				return info->StartFrame;
			};
			CHECK(startFrame(quarter) == 12000);
			CHECK(startFrame(wrapped) == 24000);
			CHECK(startFrame(late) == 24000);
			CHECK(startFrame(huge) == 28800);
			CHECK_FALSE(system.IsPlaying(past));
			CHECK_FALSE(system.GetSourceVoice(past).has_value());
			CHECK(fixture.GetEngine().GetStats().LiveVoices == 4);
			// Play restarts at the offset again.
			fixture.Frame(system);
			REQUIRE(system.Play(quarter).has_value());
			CHECK(startFrame(quarter) == 12000);
		}

		TEST_CASE("AudioSystem: RandomStartOffset is a function of the entity's UUID and its clip alone")
		{
			const auto run = []()
			{
				AudioSceneFixture fixture;
				const AssetHandle clip = fixture.AddToneClip(0xa001, 1.0);
				fixture.AddListener();
				std::vector<std::pair<UUID, uint64_t>> frames;
				std::vector<Entity> surf;
				for (int copy = 0; copy < 3; ++copy)
				{
					Entity entity = fixture.AddSource(std::format("Surf{}", copy), clip, glm::vec3(0.0f, 0.0f, -2.0f));
					// StartOffset is ignored under RandomStartOffset.
					entity.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .StartOffset = 0.5f, .RandomStartOffset = true });
					surf.push_back(entity);
				}
				TransformSystem::Update(fixture.GetScene());
				AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
				system.Start();
				for (const Entity& entity : surf)
				{
					const std::optional<AudioVoiceInfo> info = system.GetSourceVoice(entity);
					REQUIRE(info.has_value());
					CHECK(info->StartFrame == Hash64(entity.GetUUID().GetValue(), clip.GetValue()) % 48000);
					frames.emplace_back(entity.GetUUID(), info->StartFrame);
				}
				return frames;
			};
			const std::vector<std::pair<UUID, uint64_t>> first = run();
			REQUIRE(first.size() == 3);
			CHECK(first[0].second != first[1].second);
			CHECK(first[1].second != first[2].second);
			CHECK(first[0].second != first[2].second);
			// Another session of the same scene (the same ids) starts every copy at the same phase.
			CHECK(run() == first);
		}

		TEST_CASE("AudioSystem: PlayAt starts the voice at its offset over the source's own offsets")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001, 1.0);
			fixture.AddListener();
			const Entity source = fixture.AddSource("Bell", clip, glm::vec3(0.0f, 0.0f, -2.0f), false);
			source.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .StartOffset = 0.5f, .RandomStartOffset = true });
			TransformSystem::Update(fixture.GetScene());
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			const auto startFrame = [&system, &source]()
			{
				const std::optional<AudioVoiceInfo> info = system.GetSourceVoice(source);
				REQUIRE(info.has_value());
				return info->StartFrame;
			};
			REQUIRE(system.PlayAt(source, 0.1).has_value());
			CHECK(startFrame() == 4800);
			REQUIRE(system.PlayAt(source, 1.25).has_value());
			CHECK(startFrame() == 12000);
			REQUIRE(system.Play(source).has_value());
			CHECK(startFrame() == Hash64(source.GetUUID().GetValue(), clip.GetValue()) % 48000);
			CHECK(system.PlayAt(source, -0.5).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(system.PlayAt(source, std::numeric_limits<double>::infinity()).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(system.PlayAt(source, static_cast<double>(MaxAudioStartOffsetSeconds) + 0.5).error().GetCode() == ErrorCode::InvalidArgument);
			REQUIRE(system.PlayAt(source, static_cast<double>(MaxAudioStartOffsetSeconds)).has_value());
			CHECK(startFrame() == 0);
		}

		TEST_CASE("AudioSystem: an update visits the scene's sources and zones only, in canonical order")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa001);
			fixture.AddListener();
			Scene& scene = fixture.GetScene();
			fixture.AddSource("Drip", clip, glm::vec3(0.0f, 0.0f, -2.0f));
			fixture.AddSource("Surf", clip, glm::vec3(0.0f, 0.0f, -4.0f));
			Entity first = scene.CreateEntity("First");
			Entity second = scene.CreateEntity("Second");
			Entity off = scene.CreateEntity("Off");
			for (int index = 0; index < 6; ++index)
				static_cast<void>(scene.CreateEntity("Prop"));
			// Two half-weighted zones of one priority, their components added in the reverse of canonical order, and a disabled
			// one, which the walk visits but the blend leaves out.
			const AudioReverbZoneComponent half{ .Shape = AudioZoneShape::Sphere, .Radius = 4.0f, .BlendDistance = 8.0f, .Preset = AudioReverbPreset::Hall };
			second.AddComponent<AudioReverbZoneComponent>(half);
			first.AddComponent<AudioReverbZoneComponent>(half);
			off.AddComponent<AudioReverbZoneComponent>(half);
			off.SetActive(false);
			TransformSystem::Update(scene);
			AudioSystem system(scene, fixture.GetSpecification());
			system.Start();
			TransformSystem::Update(scene);
			const uint64_t visited = scene.GetEntitiesVisited();
			system.Update(1.0 / 60.0);
			CHECK(scene.GetEntitiesVisited() - visited == 2 + 3);
			CHECK(system.GetReverb().Zones == std::vector<AudioZoneWeight>{ { first.GetUUID(), 0.5f }, { second.GetUUID(), 0.5f } });
			// The first takes half, the second half of the rest.
			CHECK(system.GetReverb().Settings.Wet == doctest::Approx(0.75f * GetAudioReverbPreset(AudioReverbPreset::Hall).Wet));
		}

		TEST_CASE("AudioSystem: the session's filters and sends are restored when the system is destroyed and handed over with its volumes")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			// What the editor left on the engine.
			REQUIRE(engine.SetGroupFilter(AudioGroup::Sfx, { .LowPass = 3000.0f }, 0));
			REQUIRE(engine.SetGroupSend(AudioGroup::Music, 0.5f));
			REQUIRE(engine.SetGroupVolume(AudioGroup::Ui, 0.5f));
			const AudioMix editor = engine.GetMix();
			Entity cave = fixture.GetScene().CreateEntity("Cave");
			cave.AddComponent<AudioReverbZoneComponent>(AudioReverbZoneComponent{ .Shape = AudioZoneShape::Sphere, .Radius = 50.0f });
			TransformSystem::Update(fixture.GetScene());
			std::optional<AudioMix> handed;
			{
				AudioSystem replaced(fixture.GetScene(), fixture.GetSpecification());
				replaced.Start();
				CHECK(engine.GetMix() == MakeDefaultAudioMix());
				CHECK(engine.GetReverb() == GetAudioReverbPreset(AudioReverbPreset::Cave));
				REQUIRE(replaced.SetGroupFilter(AudioGroup::Ambience, { .LowPass = 400.0f }, 0.5));
				CHECK(replaced.GetGroupFilter(AudioGroup::Ambience) == AudioFilterSettings{ .LowPass = 400.0f });
				REQUIRE(replaced.SetGroupSend(AudioGroup::Sfx, 0.25f));
				CHECK(replaced.GetGroupSend(AudioGroup::Sfx) == 0.25f);
				CHECK(replaced.SetGroupFilter(AudioGroup::Sfx, {}, -1.0).error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(replaced.SetGroupFilter(static_cast<AudioGroup>(AudioGroupCount), {}, 0.0).error().GetCode() == ErrorCode::InvalidArgument);
				handed = replaced.TakeMix();
				REQUIRE(handed.has_value());
				CHECK(*handed == editor);
			}
			// The session's mix stays through the hand-over; the replaced scene's reverb goes dry.
			CHECK(engine.GetGroupFilter(AudioGroup::Ambience) == AudioFilterSettings{ .LowPass = 400.0f });
			CHECK(engine.GetGroupSend(AudioGroup::Sfx) == 0.25f);
			CHECK(engine.GetReverb().Wet == 0.0f);
			{
				AudioSystem adopting(fixture.GetScene(), fixture.GetSpecification());
				adopting.AdoptMix(*handed);
				adopting.Start();
				CHECK(engine.GetGroupFilter(AudioGroup::Ambience) == AudioFilterSettings{ .LowPass = 400.0f });
			}
			// The session's end restores the editor's mix, filters and sends included.
			CHECK(engine.GetMix() == editor);
			CHECK(engine.GetReverb().Wet == 0.0f);
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3A; N03 item 6): a group's pitch is part of
		// the session's mix, kept across Scene.Load and Scene.Reload with a ramp in progress.
		TEST_CASE("AudioSystem: TakeMix and AdoptMix keep the groups' pitches across a scene replacement, and the system's end restores the recorded ones")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			const AssetHandle clip = fixture.AddToneClip(0xa101, 2.0);
			fixture.AddListener();
			// What the editor left on the engine: the Ui group at 2.
			REQUIRE(engine.SetGroupPitch(AudioGroup::Ui, 2.0f, 0));
			const AudioMix editor = engine.GetMix();
			REQUIRE(editor.Pitches[std::to_underlying(AudioGroup::Ui)] == 2.0f);

			std::optional<AudioMix> handed;
			{
				AudioSystem replaced(fixture.GetScene(), fixture.GetSpecification());
				replaced.Start();
				// Every session starts at pitch 1.
				CHECK(engine.GetMix() == MakeDefaultAudioMix());
				CHECK(replaced.GetGroupPitch(AudioGroup::Ui) == 1.0f);
				// The ninth bell: Ambience to a quarter over three seconds; Sfx at once.
				REQUIRE(replaced.SetGroupPitch(AudioGroup::Ambience, 0.25f, 3.0));
				REQUIRE(replaced.SetGroupPitch(AudioGroup::Sfx, 0.5f, 0.0));
				CHECK(replaced.GetGroupPitch(AudioGroup::Ambience) == 0.25f);
				CHECK(replaced.GetGroupPitch(AudioGroup::Sfx) == 0.5f);
				CHECK(replaced.SetGroupPitch(AudioGroup::Sfx, 0.5f, -1.0).error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(replaced.SetGroupPitch(AudioGroup::Sfx, 0.5f, std::numeric_limits<double>::infinity()).error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(replaced.SetGroupPitch(AudioGroup::Sfx, 0.001f, 0.0).error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(replaced.SetGroupPitch(static_cast<AudioGroup>(AudioGroupCount), 1.0f, 0.0).error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(replaced.GetGroupPitch(static_cast<AudioGroup>(AudioGroupCount)) == 1.0f);
				// One second of the three-second ramp.
				fixture.Frame(replaced, 48000);
				handed = replaced.TakeMix();
				REQUIRE(handed.has_value());
				CHECK(*handed == editor);
			}
			// The session's pitches stay through the hand-over, the ramp in progress included.
			CHECK(engine.GetGroupPitch(AudioGroup::Ambience) == 0.25f);
			CHECK(engine.GetGroupPitch(AudioGroup::Sfx) == 0.5f);
			{
				AudioSystem adopting(fixture.GetScene(), fixture.GetSpecification());
				adopting.AdoptMix(*handed);
				adopting.Start();
				CHECK(adopting.GetGroupPitch(AudioGroup::Ambience) == 0.25f);
				// The ramp goes on: a voice of the group started now plays at its pitch a third of the way down.
				Entity hum = fixture.AddSource("Hum", clip, glm::vec3(0.0f), false, false);
				hum.Patch<AudioSourceComponent>([](AudioSourceComponent& source)
				{
					source.Group = AudioGroup::Ambience;
				});
				REQUIRE(adopting.Play(hum));
				const std::optional<AudioVoiceInfo> started = adopting.GetSourceVoice(hum);
				REQUIRE(started.has_value());
				CHECK(started->EffectivePitch == doctest::Approx(0.75f).epsilon(0.001));
				// The rest of the ramp: two more seconds end exactly at the target.
				fixture.Frame(adopting, 96000);
				fixture.Frame(adopting);
				const std::optional<AudioVoiceInfo> ended = adopting.GetSourceVoice(hum);
				REQUIRE(ended.has_value());
				CHECK(ended->EffectivePitch == 0.25f);
			}
			// The session's end restores the editor's pitches.
			CHECK(engine.GetMix() == editor);
			CHECK(engine.GetGroupPitch(AudioGroup::Ui) == 2.0f);
			CHECK(engine.GetGroupPitch(AudioGroup::Ambience) == 1.0f);
		}

		// M72 (decision 3C; N03 item 6's "welcome" one-shot pitch, and Backlog §2's filters and sends on one-shots).
		TEST_CASE("AudioSystem: a one-shot plays at its options' pitch, filter and send")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa102, 1.0);
			fixture.AddListener();
			AudioSystem system(fixture.GetScene(), fixture.GetSpecification());
			system.Start();
			REQUIRE(system.SetGroupPitch(AudioGroup::Sfx, 0.5f, 0.0));
			const AudioOneShotOptions options{ .Pitch = 0.5f, .Filter = { .LowPass = 800.0f, .HighPass = 40.0f }, .Send = 2.0f };
			const Result<AudioVoiceHandle> bell = system.PlayOneShot(clip, glm::vec3(0.0f, 0.0f, -2.0f), 1.0f, AudioGroup::Sfx, options);
			REQUIRE_MESSAGE(bell.has_value(), bell.error().ToString());
			const Result<AudioVoiceInfo> info = fixture.GetEngine().GetVoiceInfo(*bell);
			REQUIRE(info.has_value());
			CHECK(info->Settings.Pitch == 0.5f);
			CHECK(info->EffectivePitch == 0.25f);
			CHECK(info->Settings.Filter == AudioFilterSettings{ .LowPass = 800.0f, .HighPass = 40.0f });
			CHECK(info->Settings.ReverbSend == 2.0f);
			// The default options play as before: pitch 1, unfiltered, at the group's send (in Ui, at its group's pitch 1).
			const Result<AudioVoiceHandle> plain = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Ui);
			REQUIRE(plain.has_value());
			const Result<AudioVoiceInfo> plainInfo = fixture.GetEngine().GetVoiceInfo(*plain);
			REQUIRE(plainInfo.has_value());
			CHECK(plainInfo->Settings.Pitch == 1.0f);
			CHECK(plainInfo->Settings.Filter == AudioFilterSettings{});
			CHECK(plainInfo->Settings.ReverbSend == 1.0f);
			// A 1 s clip at a quarter of its speed still sounds in its second second, and its cursor advances at a quarter.
			fixture.Frame(system, 48000);
			fixture.Frame(system, 24000);
			const Result<AudioVoiceInfo> later = fixture.GetEngine().GetVoiceInfo(*bell);
			REQUIRE(later.has_value());
			CHECK(static_cast<double>(later->CursorFrames) == doctest::Approx(18000.0).epsilon(0.02));
			CHECK_FALSE(fixture.GetEngine().IsVoiceAlive(*plain));
			// Options out of range are refused before any voice starts.
			const uint32_t voices = fixture.GetEngine().GetStats().LiveVoices;
			CHECK(system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Sfx, { .Pitch = 0.0f }).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Sfx, { .Pitch = std::numeric_limits<float>::quiet_NaN() }).error().GetCode()
				== ErrorCode::InvalidArgument);
			CHECK(system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Sfx, { .Filter = { .LowPass = 5.0f } }).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Sfx, { .Filter = { .HighPass = 30000.0f } }).error().GetCode()
				== ErrorCode::InvalidArgument);
			CHECK(system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Sfx, { .Send = 5.0f }).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(fixture.GetEngine().GetStats().LiveVoices == voices);
			// A pitch above the engine's bound is accepted and played at it.
			const Result<AudioVoiceHandle> fast = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Ui, { .Pitch = 40.0f });
			REQUIRE(fast.has_value());
			CHECK(fixture.GetEngine().GetVoiceInfo(*fast)->EffectivePitch == MaxAudioPitch);
		}

		// M72 (decision 3G): the occlusion pass and each source's settings update.
		TEST_CASE("AudioSystem: an occluded source takes the lower low-pass and the path's gain, and a portal path moves it to the doorway")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa201, 2.0);
			AddTwoRooms(fixture, 3.0f);
			Entity talker = fixture.AddSource("Talker", clip, glm::vec3(0.0f, 1.0f, 10.0f));
			talker.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .LowPass = 2000.0f });
			Scope<PlaySession> session = fixture.StartPhysicsSession();
			Scene& scene = session->GetScene();
			AudioOcclusionModel model;
			model.Enabled = true;
			AudioSystem system(scene, fixture.GetSpecification(*session, model));
			system.Start();

			// The door shut: through the wall, at its level and the lower of the two low-passes.
			fixture.Frame(scene, system);
			AudioVoiceInfo info = GetSourceInfo(scene, system, "Talker");
			CHECK(info.Settings.Gain == 0.5f);
			CHECK(info.Settings.Filter.LowPass == 800.0f);
			CHECK(info.Transform.Position == glm::vec3(0.0f, 1.0f, 10.0f));
			std::optional<AudioPropagation> occlusion = system.GetVoiceOcclusion(info.Voice);
			REQUIRE(occlusion.has_value());
			CHECK(occlusion->Direct);
			CHECK(occlusion->Distance == doctest::Approx(10.0f));
			CHECK_FALSE(occlusion->Portal.IsValid());
			// The source's own low-pass when it is the lower.
			FindInScene(scene, "Talker").Patch<AudioSourceEffectsComponent>([](AudioSourceEffectsComponent& effects)
			{
				effects.LowPass = 500.0f;
			});
			fixture.Frame(scene, system);
			CHECK(GetSourceInfo(scene, system, "Talker").Settings.Filter.LowPass == 500.0f);
			FindInScene(scene, "Talker").Patch<AudioSourceEffectsComponent>([](AudioSourceEffectsComponent& effects)
			{
				effects.LowPass = 2000.0f;
			});

			// The door ajar, louder than the wall: heard from the doorway's direction at the path's length, unmuffled.
			SetOpenness(scene, 0.8f);
			fixture.Frame(scene, system);
			info = GetSourceInfo(scene, system, "Talker");
			CHECK(info.Settings.Gain == 0.8f);
			CHECK(info.Settings.Filter.LowPass == 2000.0f);
			const glm::dvec3 listener(0.0, 1.0, 0.0);
			const glm::dvec3 doorway(3.0, 1.0, static_cast<double>(5.1f));
			const glm::dvec3 source(0.0, 1.0, 10.0);
			const double length = glm::distance(listener, doorway) + glm::distance(doorway, source);
			const glm::dvec3 heard = listener + glm::normalize(doorway - listener) * length;
			CHECK(info.Transform.Position.x == doctest::Approx(heard.x).epsilon(1.0e-5));
			CHECK(info.Transform.Position.y == doctest::Approx(heard.y).epsilon(1.0e-5));
			CHECK(info.Transform.Position.z == doctest::Approx(heard.z).epsilon(1.0e-5));
			CHECK(info.Transform.Velocity == glm::vec3(0.0f));
			occlusion = system.GetVoiceOcclusion(info.Voice);
			REQUIRE(occlusion.has_value());
			CHECK_FALSE(occlusion->Direct);
			CHECK(occlusion->Portal == FindInScene(scene, "Door").GetUUID());
			CHECK(occlusion->Distance == doctest::Approx(length).epsilon(1.0e-5));

			// The door shut again: back through the wall, where the talker is.
			SetOpenness(scene, 0.0f);
			fixture.Frame(scene, system);
			info = GetSourceInfo(scene, system, "Talker");
			CHECK(info.Settings.Gain == 0.5f);
			CHECK(info.Transform.Position == glm::vec3(0.0f, 1.0f, 10.0f));
		}

		// M72 (decision 3G): a one-shot's propagation is in its description, then the pass refreshes it.
		TEST_CASE("AudioSystem: an occluded spatial one-shot is muffled from its first frame and refreshed while it plays")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			const AssetHandle clip = fixture.AddToneClip(0xa202, 2.0);
			AddTwoRooms(fixture, 3.0f);
			Scope<PlaySession> session = fixture.StartPhysicsSession();
			Scene& scene = session->GetScene();
			AudioOcclusionModel model;
			AudioSystem system(scene, fixture.GetSpecification(*session, model));
			system.Start();
			fixture.Frame(scene, system);

			// Opted in by its options with the project's switch off: muffled before any frame plays.
			const Result<AudioVoiceHandle> chime =
				system.PlayOneShot(clip, glm::vec3(0.0f, 1.0f, 10.0f), 1.0f, AudioGroup::Sfx, { .Occluded = true, .Filter = { .LowPass = 3000.0f } });
			REQUIRE_MESSAGE(chime.has_value(), chime.error().ToString());
			Result<AudioVoiceInfo> info = engine.GetVoiceInfo(*chime);
			REQUIRE(info.has_value());
			CHECK(info->Settings.Gain == 0.5f);
			CHECK(info->Settings.Filter == AudioFilterSettings{ .LowPass = 800.0f });
			REQUIRE(system.GetVoiceOcclusion(*chime).has_value());
			CHECK(system.GetVoiceOcclusion(*chime)->Direct);
			// Its first frames are at the gain, never ramped from 1: half the level of the same chime unoccluded and unfiltered,
			// or less (the low-pass), from the first tick's frames.
			engine.StartCapture();
			fixture.Frame(scene, system);
			const double muffled = MeasureEnergy(engine.StopCapture().Samples);
			CHECK(muffled > 0.0);

			// The door opens while it plays: the pass refreshes it to the doorway's path, at its own filter.
			SetOpenness(scene, 1.0f);
			fixture.Frame(scene, system);
			info = engine.GetVoiceInfo(*chime);
			REQUIRE(info.has_value());
			CHECK(info->Settings.Gain == 1.0f);
			CHECK(info->Settings.Filter == AudioFilterSettings{ .LowPass = 3000.0f });
			CHECK(info->Transform.Position != glm::vec3(0.0f, 1.0f, 10.0f));
			REQUIRE(system.GetVoiceOcclusion(*chime).has_value());
			CHECK(system.GetVoiceOcclusion(*chime)->Portal == FindInScene(scene, "Door").GetUUID());
			// Through the open door it is louder than it started.
			for (uint32_t tick = 0; tick < 4; ++tick)
				fixture.Frame(scene, system);
			engine.StartCapture();
			fixture.Frame(scene, system);
			CHECK(MeasureEnergy(engine.StopCapture().Samples) > muffled * 2.0);

			// Occluded = false, and nil with the switch off, play as before: no propagation, gain 1, at the position.
			const Result<AudioVoiceHandle> clear = system.PlayOneShot(clip, glm::vec3(0.0f, 1.0f, 10.0f), 1.0f, AudioGroup::Sfx, { .Occluded = false });
			const Result<AudioVoiceHandle> plain = system.PlayOneShot(clip, glm::vec3(0.0f, 1.0f, 10.0f));
			REQUIRE(clear.has_value());
			REQUIRE(plain.has_value());
			for (const AudioVoiceHandle voice : { *clear, *plain })
			{
				CHECK_FALSE(system.GetVoiceOcclusion(voice).has_value());
				CHECK(engine.GetVoiceInfo(voice)->Settings.Gain == 1.0f);
				CHECK(engine.GetVoiceInfo(voice)->Transform.Position == glm::vec3(0.0f, 1.0f, 10.0f));
			}
			// With the switch on, nil follows it.
			model.Enabled = true;
			SetOpenness(scene, 0.0f);
			fixture.Frame(scene, system);
			const Result<AudioVoiceHandle> switched = system.PlayOneShot(clip, glm::vec3(0.0f, 1.0f, 10.0f));
			REQUIRE(switched.has_value());
			CHECK(engine.GetVoiceInfo(*switched)->Settings.Gain == 0.5f);
			CHECK_FALSE(system.GetVoiceOcclusion(*clear).has_value());
		}

		// M72 (the W72.3 record's departure (b), the W72.3 review's finding 2): a source's start carries its propagation in its
		// description, as a one-shot's does, so its first frame is muffled before any Update refreshes it.
		TEST_CASE("AudioSystem: an occluded source starts muffled, before its first frame plays")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa206, 2.0);
			AddTwoRooms(fixture, 3.0f);
			Entity talker = fixture.AddSource("Talker", clip, glm::vec3(0.0f, 1.0f, 10.0f));
			talker.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .LowPass = 2000.0f });
			static_cast<void>(fixture.AddSource("Later", clip, glm::vec3(1.0f, 1.0f, 10.0f), false));
			Scope<PlaySession> session = fixture.StartPhysicsSession();
			Scene& scene = session->GetScene();
			AudioOcclusionModel model;
			model.Enabled = true;
			AudioSystem system(scene, fixture.GetSpecification(*session, model));

			// PlayOnStart: muffled as Start plays it, before any Update.
			system.Start();
			AudioVoiceInfo info = GetSourceInfo(scene, system, "Talker");
			CHECK(info.Settings.Gain == 0.5f);
			CHECK(info.Settings.Filter.LowPass == 800.0f);
			REQUIRE(system.GetVoiceOcclusion(info.Voice).has_value());
			CHECK(system.GetVoiceOcclusion(info.Voice)->Direct);
			// A later Play, between two Updates: muffled as it starts too.
			REQUIRE(system.Play(FindInScene(scene, "Later")).has_value());
			info = GetSourceInfo(scene, system, "Later");
			CHECK(info.Settings.Gain == 0.5f);
			CHECK(info.Settings.Filter.LowPass == 800.0f);
		}

		// M72 (the W72.3 record's departure (c), the W72.3 review's finding 2): a propagation the cast refuses (a point beyond
		// MaxPhysicsCoordinate) leaves its voice as it would play unoccluded, and warns once per system, never every frame.
		TEST_CASE("AudioSystem: a voice whose propagation fails plays unoccluded with one warning")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			const AssetHandle clip = fixture.AddToneClip(0xa207, 2.0);
			Entity listener = fixture.AddListener();
			listener.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(MaxPhysicsCoordinate - 100.0f, 1.0f, 0.0f);
			});
			Scope<PlaySession> session = fixture.StartPhysicsSession();
			Scene& scene = session->GetScene();
			AudioOcclusionModel model;
			model.Enabled = true;
			model.MaxDistance = 2000.0f;
			AudioSystem system(scene, fixture.GetSpecification(*session, model));
			system.Start();
			fixture.Frame(scene, system);

			const Test::ExpectLog warned(LogLevel::Warn, "its propagation failed");
			// Finite, within MaxDistance of the listener, beyond the cast's range.
			const glm::vec3 beyond(MaxPhysicsCoordinate + 100.0f, 1.0f, 0.0f);
			const Result<AudioVoiceHandle> first = system.PlayOneShot(clip, beyond);
			const Result<AudioVoiceHandle> second = system.PlayOneShot(clip, beyond);
			REQUIRE(first.has_value());
			REQUIRE(second.has_value());
			for (uint32_t tick = 0; tick < 3; ++tick)
				fixture.Frame(scene, system);
			for (const AudioVoiceHandle voice : { *first, *second })
			{
				const Result<AudioVoiceInfo> info = engine.GetVoiceInfo(voice);
				REQUIRE(info.has_value());
				CHECK(info->Settings.Gain == 1.0f);
				CHECK(info->Settings.Filter.LowPass == 0.0f);
				CHECK(info->Transform.Position == beyond);
				CHECK_FALSE(system.GetVoiceOcclusion(voice).has_value());
			}
			CHECK(warned.GetMatchCount() == 1);
		}

		// M72 (decision 3E, AudioOcclusion; decision 4.2: the switch off by default).
		TEST_CASE("AudioSystem: AudioOcclusion overrides the project's switch for its source both ways, and with the switch off every voice's settings are as before")
		{
			AudioSceneFixture fixture;
			const AssetHandle clip = fixture.AddToneClip(0xa203, 2.0);
			AddTwoRooms(fixture, 3.0f);
			Entity optedIn = fixture.AddSource("OptedIn", clip, glm::vec3(-1.0f, 1.0f, 10.0f));
			optedIn.AddComponent<AudioOcclusionComponent>(AudioOcclusionComponent{ .Occluded = true });
			Entity plain = fixture.AddSource("Plain", clip, glm::vec3(1.0f, 1.0f, 10.0f));
			plain.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .LowPass = 2000.0f, .ReverbSend = 0.5f });

			// Before M72's occlusion (no physics, no model), the plain source's voice.
			Scope<PlaySession> session = fixture.StartPhysicsSession();
			Scene& scene = session->GetScene();
			AudioVoiceSettings before;
			AudioVoiceTransform beforeTransform;
			{
				AudioSystem unoccluded(scene, fixture.GetSpecification());
				unoccluded.Start();
				fixture.Frame(scene, unoccluded);
				const AudioVoiceInfo info = GetSourceInfo(scene, unoccluded, "Plain");
				before = info.Settings;
				beforeTransform = info.Transform;
			}

			AudioOcclusionModel model;
			AudioSystem system(scene, fixture.GetSpecification(*session, model));
			system.Start();
			fixture.Frame(scene, system);
			// The switch off: the opted-in source is occluded, the plain one plays exactly as before.
			CHECK(GetSourceInfo(scene, system, "OptedIn").Settings.Gain == 0.5f);
			AudioVoiceInfo info = GetSourceInfo(scene, system, "Plain");
			CHECK(info.Settings == before);
			CHECK(info.Settings.Gain == 1.0f);
			CHECK(info.Transform == beforeTransform);
			CHECK_FALSE(system.GetVoiceOcclusion(info.Voice).has_value());

			// The switch on: the plain source is occluded too.
			model.Enabled = true;
			fixture.Frame(scene, system);
			info = GetSourceInfo(scene, system, "Plain");
			CHECK(info.Settings.Gain == 0.5f);
			CHECK(info.Settings.Filter.LowPass == 800.0f);
			CHECK(system.GetVoiceOcclusion(info.Voice).has_value());
			// An AudioOcclusion opts a source out of it (the brief's opt-out) and the other back out of its opt-in.
			FindInScene(scene, "Plain").AddComponent<AudioOcclusionComponent>();
			FindInScene(scene, "OptedIn").Patch<AudioOcclusionComponent>([](AudioOcclusionComponent& occlusion)
			{
				occlusion.Occluded = false;
			});
			fixture.Frame(scene, system);
			info = GetSourceInfo(scene, system, "Plain");
			CHECK(info.Settings == before);
			CHECK_FALSE(system.GetVoiceOcclusion(info.Voice).has_value());
			info = GetSourceInfo(scene, system, "OptedIn");
			CHECK(info.Settings.Gain == 1.0f);
			CHECK(info.Settings.Filter.LowPass == 0.0f);
			CHECK_FALSE(system.GetVoiceOcclusion(info.Voice).has_value());
		}

		// M72 (decision 3G): only spatial voices are occluded.
		TEST_CASE("AudioSystem: non-spatial voices and the session's music are never occluded")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			const AssetHandle clip = fixture.AddToneClip(0xa204, 2.0);
			AddTwoRooms(fixture, 3.0f);
			Entity radio = fixture.AddSource("Radio", clip, glm::vec3(0.0f, 1.0f, 10.0f), true, false);
			radio.AddComponent<AudioOcclusionComponent>(AudioOcclusionComponent{ .Occluded = true });
			Scope<PlaySession> session = fixture.StartPhysicsSession();
			Scene& scene = session->GetScene();
			AudioOcclusionModel model;
			model.Enabled = true;
			AudioSystem system(scene, fixture.GetSpecification(*session, model));
			system.Start();
			SessionMusic music(SessionMusicSpecification{ .Audio = &engine, .Assets = &fixture.GetAssets() });
			REQUIRE(music.Play(MusicRequest{ .Clip = clip }));
			const Result<AudioVoiceHandle> chime = system.PlayOneShot(clip, std::nullopt, 1.0f, AudioGroup::Sfx, { .Occluded = true });
			REQUIRE(chime.has_value());
			for (uint32_t tick = 0; tick < 3; ++tick)
			{
				fixture.Frame(scene, system);
				music.Update();
			}

			const AudioVoiceInfo info = GetSourceInfo(scene, system, "Radio");
			CHECK_FALSE(info.Settings.Spatial);
			CHECK(info.Settings.Gain == 1.0f);
			CHECK(info.Settings.Filter.LowPass == 0.0f);
			CHECK_FALSE(system.GetVoiceOcclusion(info.Voice).has_value());
			CHECK(engine.GetVoiceInfo(*chime)->Settings.Gain == 1.0f);
			CHECK_FALSE(system.GetVoiceOcclusion(*chime).has_value());
			const MusicVoices voices = music.GetVoices();
			REQUIRE(voices.CurrentInfo.has_value());
			CHECK(voices.CurrentInfo->Settings.Gain == 1.0f);
			CHECK(voices.CurrentInfo->Settings.Filter.LowPass == 0.0f);
			CHECK_FALSE(system.GetVoiceOcclusion(voices.Current.Voice).has_value());
		}

		// M72 (N03's inn: muffled through the closed door, clear through the open one).
		TEST_CASE("AudioSystem: a source behind a closed door captures a lower RMS than through the open door")
		{
			AudioSceneFixture fixture;
			AudioEngine& engine = fixture.GetEngine();
			const AssetHandle clip = fixture.AddToneClip(0xa205, 4.0);
			// The doorway in line between the listener and the talker, so both paths pan alike.
			AddTwoRooms(fixture, 0.0f);
			Entity talker = fixture.AddSource("Talker", clip, glm::vec3(0.0f, 1.0f, 10.0f));
			talker.AddComponent<AudioOcclusionComponent>(AudioOcclusionComponent{ .Occluded = true });
			Scope<PlaySession> session = fixture.StartPhysicsSession();
			Scene& scene = session->GetScene();
			AudioOcclusionModel model;
			AudioSystem system(scene, fixture.GetSpecification(*session, model));
			system.Start();
			const auto capture = [&]()
			{
				// The gain's and the filter's ramps settle within AudioEffectRampFrames (three ticks), then ten ticks are measured.
				for (uint32_t tick = 0; tick < 4; ++tick)
					fixture.Frame(scene, system);
				engine.StartCapture();
				for (uint32_t tick = 0; tick < 10; ++tick)
					fixture.Frame(scene, system);
				return MeasureEnergy(engine.StopCapture().Samples);
			};
			const double closed = capture();
			SetOpenness(scene, 1.0f);
			const double open = capture();
			SetOpenness(scene, 0.0f);
			const double closedAgain = capture();
			CHECK(closed > 0.0);
			// Half the level, and a 440 Hz tone low-passed at 800 Hz: below a quarter of the energy.
			CHECK(closed < open * 0.25);
			CHECK(closedAgain == doctest::Approx(closed).epsilon(0.01));
		}
	}

}
