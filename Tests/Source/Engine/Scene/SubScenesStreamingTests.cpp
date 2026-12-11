#include "TestsPCH.h"
#include "Engine/Scene/SubScenes.h"

#include "Engine/Asset/AssetLoaderRegistry.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Asset/BuiltinTextures.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/RuntimeAssetManager.h"
#include "Engine/Asset/ScriptData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/AssetPipeline/PakWriter.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Jobs/MainThreadQueue.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/ScriptTestFixture.h"
#include "Support/WaitUntil.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3D): an island's preparation on jobs between its request and its
// activation tick, the wait at that tick, its failures and cancellations, the world pause, and the activation's batch of bodies
// (decision 3E). The names are the Roadmap's M65 acceptance, verbatim.

namespace Engine {

	namespace {

		constexpr AssetHandle QuayIsland{ 0x65b0e0001 };
		constexpr AssetHandle FarIsland{ 0x65b0e0002 };
		constexpr AssetHandle HillHandle{ 0x65b0e0003 };
		constexpr AssetHandle DamagedIsland{ 0x65b0e0010 };
		// W65.3's eviction case: two islands, a mesh only the first draws (with its material and that material's texture), a mesh
		// both draw and a mesh the world draws too.
		constexpr AssetHandle KelpIsland{ 0x65b0e0020 };
		constexpr AssetHandle ReefIsland{ 0x65b0e0021 };
		constexpr AssetHandle KelpMesh{ 0x65b0e0022 };
		constexpr AssetHandle KelpMaterial{ 0x65b0e0023 };
		constexpr AssetHandle KelpTexture{ 0x65b0e0024 };
		constexpr AssetHandle SharedMesh{ 0x65b0e0025 };
		constexpr AssetHandle WorldMesh{ 0x65b0e0026 };
		// The W65.4 review's finding 5: a mesh whose slot's default material draws a texture of its own.
		constexpr AssetHandle SlotTexture{ 0x65b0e0027 };
		constexpr AssetHandle SlotMaterial{ 0x65b0e0028 };
		constexpr AssetHandle SlotMesh{ 0x65b0e0029 };
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the world a scene transition goes to; a world a
		// transition that does not happen would have gone to, with a start island of a mesh of its own.
		constexpr AssetHandle CoveScene{ 0x67b0e0001 };
		constexpr AssetHandle GrottoScene{ 0x67b0e0002 };
		constexpr AssetHandle CaveIsland{ 0x67b0e0003 };
		constexpr AssetHandle CaveMesh{ 0x67b0e0004 };
		constexpr AssetHandle LeaverScript{ 0x67b0e0005 };

		// A gate a test's job waits at until the test opens it (never by time); it opens when it goes, so no job outlives it.
		class JobGate
		{
		public:
			JobGate() = default;
			~JobGate() { Open(); }

			JobGate(const JobGate&) = delete;
			JobGate& operator=(const JobGate&) = delete;

			void Open()
			{
				{
					std::scoped_lock lock(m_Mutex);
					m_Open = true;
				}
				m_Opened.notify_all();
			}

			void Wait()
			{
				std::unique_lock lock(m_Mutex);
				m_Opened.wait(lock, [this]()
				{
					return m_Open;
				});
			}
		private:
			std::mutex m_Mutex;
			std::condition_variable m_Opened;
			bool m_Open = false;
		};

		// A job system of one worker that a blocker job holds until its gate opens, so every job submitted after it waits.
		struct HeldJobs
		{
			MainThreadQueue Queue;
			JobSystem Jobs{ 1, Queue };
			JobGate Gate;
			JobHandle<bool> Blocker{};

			HeldJobs()
			{
				Blocker = Jobs.Submit([this]() -> Result<bool>
				{
					Gate.Wait();
					return true;
				});
			}
		};

		// Opens a gate when it goes: declared after the session, so the session's end (which waits for its jobs) never waits for a
		// held one.
		struct OpenOnExit
		{
			JobGate& Gate;
			~OpenOnExit() { Gate.Open(); }
		};

		// A 17 x 17 heightfield rising along +X.
		Ref<HeightfieldData> MakeRamp()
		{
			Ref<HeightfieldData> heightfield = CreateRef<HeightfieldData>(MakeFlatHeightfield(17));
			for (uint32_t z = 0; z < 17; ++z)
			{
				for (uint32_t x = 0; x < 17; ++x)
					heightfield->Heights[x + 17 * z] = static_cast<uint16_t>(x * 1000u);
			}
			return heightfield;
		}

		// The quay island: a static quay, a crate falling onto it, a rock with a mesh collider and a terrain of the ramp.
		void BuildQuay(Scene& island)
		{
			static_cast<void>(Test::AddBoxBody(island, "Quay", glm::vec3(0.0f), glm::vec3(5.0f, 0.5f, 5.0f), BodyType::Static));
			static_cast<void>(Test::AddBoxBody(island, "Crate", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic));
			const Entity rock = island.CreateEntity("Rock");
			rock.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(8.0f, 0.0f, 0.0f);
				transform.Scale = glm::vec3(2.0f);
			});
			MeshColliderComponent collider;
			collider.Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			rock.AddComponent<MeshColliderComponent>(collider);
			const Entity ground = island.CreateEntity("Ground");
			ground.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-20.0f, -2.0f, -8.0f);
			});
			TerrainComponent terrain;
			terrain.Heightfield.SetHandle(HillHandle);
			terrain.Size = glm::vec2(16.0f, 16.0f);
			terrain.HeightScale = 2.0f;
			ground.AddComponent<TerrainComponent>(terrain);
			ground.AddComponent<TerrainColliderComponent>();
		}

		// The far island: one gull.
		void BuildFar(Scene& island)
		{
			static_cast<void>(island.CreateEntity("FarGull"));
		}

		Json MakeIslandDocument(const TypeRegistry& registry, uint64_t seed, const std::function<void(Scene&)>& build)
		{
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(seed);
			const Scope<Scene> island = Scene::Create({ .Name = "Island", .Seed = 0, .Registry = &registry, .IdGenerator = &ids, .Runtime = false });
			build(*island);
			Result<Json> document = SceneSerializer::ToJson(*island);
			REQUIRE_MESSAGE(document.has_value(), (document ? "" : document.error().ToString()));
			return std::move(*document);
		}

		void PublishIsland(Test::InMemoryAssetManager& assets, AssetHandle handle, Json document, std::string path)
		{
			const Ref<SceneData> data = CreateRef<SceneData>();
			data->Document = CreateRef<const Json>(std::move(document));
			assets.Publish(handle, data, std::move(path));
		}

		// One test's world: a script fixture whose edit scene is the world, with both islands and the ramp published.
		struct StreamingWorld
		{
			Test::ScriptTestFixture Fixture{ { .Mode = RunModes::Editor, .TestMode = true } };

			StreamingWorld()
			{
				Fixture.GetAssetManager().Publish(HillHandle, MakeRamp(), "Assets/Terrain/Ramp.heightfield");
				PublishIsland(Fixture.GetAssetManager(), QuayIsland, MakeIslandDocument(Fixture.GetTypes(), 0x65b01, BuildQuay), "Assets/Scenes/Quay.scene");
				PublishIsland(Fixture.GetAssetManager(), FarIsland, MakeIslandDocument(Fixture.GetTypes(), 0x65b02, BuildFar), "Assets/Scenes/Far.scene");
			}

			Entity AddAnchor(std::string_view name, AssetHandle island, SubSceneComponent subScene = {})
			{
				const Entity anchor = Fixture.GetScene().CreateEntity(name);
				subScene.Scene.SetHandle(island);
				anchor.AddComponent<SubSceneComponent>(subScene);
				return anchor;
			}

			[[nodiscard]] PlaySessionSpecification MakeSpecification(JobSystem* jobs)
			{
				PlaySessionSpecification specification{};
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.Seed = 29;
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.TestMode = true;
				specification.Jobs = jobs;
				return specification;
			}

			[[nodiscard]] Scope<PlaySession> Start(const PlaySessionSpecification& specification)
			{
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, Fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				(*started)->SetExtractionEnabled(false);
				return std::move(*started);
			}
		};

		const SubSceneComponent& GetSubScene(PlaySession& session, std::string_view path)
		{
			const Entity anchor = session.GetScene().FindEntityByPath(path);
			REQUIRE(anchor.IsValid());
			return anchor.GetComponent<SubSceneComponent>();
		}

		// SubScene:Load or :Unload of the anchor at `path`, between ticks.
		void RequestFromScript(PlaySession& session, std::string_view path, bool load)
		{
			const std::string source = std::format("Scene.FindByPath(\"{}\").SubScene:{}()", path, load ? "Load" : "Unload");
			const Result<ScriptEvaluation> evaluated = session.GetScripts()->Evaluate(source, {});
			REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
		}

		// Records the activation waits that began, and lets a held job go at the first.
		class WaitObserver final : public IPlaySessionObserver
		{
		public:
			explicit WaitObserver(JobGate* gate = nullptr)
				: m_Gate(gate)
			{
			}

			void OnPhase(PlaySession& /*session*/, PlaySessionPhase /*phase*/, uint64_t /*tick*/) override {}

			void OnSubSceneWait(PlaySession& session, UUID anchor) override
			{
				Waits.push_back(anchor);
				PreparedAtWait = session.GetSubScenes().IsPrepared(anchor);
				if (m_Gate != nullptr)
					m_Gate->Open();
			}

			std::vector<UUID> Waits{};
			bool PreparedAtWait = false;
		private:
			JobGate* m_Gate = nullptr; // not owned
		};

		// An entity of `scene` drawing `mesh` with `materials`.
		void AddDrawn(Scene& scene, std::string_view name, AssetHandle mesh, std::vector<AssetHandle> materials = {})
		{
			MeshRendererComponent renderer;
			renderer.Mesh.SetHandle(mesh);
			for (const AssetHandle material : materials)
				renderer.Materials.emplace_back().SetHandle(material);
			scene.CreateEntity(name).AddComponent<MeshRendererComponent>(renderer);
		}

		// The profiler zones named `name` among those recorded since `since`.
		size_t CountZones(uint64_t since, std::string_view name)
		{
			const std::vector<ProfileZone> zones = Profiler::CollectZones(since);
			return static_cast<size_t>(std::ranges::count_if(zones, [name](const ProfileZone& zone)
			{
				return zone.Name == name;
			}));
		}

		// M67: publishes the cave's mesh (released: registered, not loaded), its island and the grotto, whose start island it is.
		void PublishGrotto(StreamingWorld& world)
		{
			Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
			assets.Publish(CaveMesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), "Assets/Models/Cave.mesh");
			REQUIRE(assets.Release(CaveMesh).has_value());
			PublishIsland(assets, CaveIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b06, [](Scene& island)
			{
				AddDrawn(island, "Stalagmite", CaveMesh);
			}),
				"Assets/Scenes/Cave.scene");
			PublishIsland(assets, GrottoScene, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b07, [](Scene& grotto)
			{
				SubSceneComponent subScene{ .LoadOnStart = true };
				subScene.Scene.SetHandle(CaveIsland);
				grotto.CreateEntity("Cave").AddComponent<SubSceneComponent>(subScene);
			}),
				"Assets/Scenes/Grotto.scene");
		}

	}

	TEST_SUITE("Scene")
	{
		// Decision 3D: the same island under the same anchor and request, prepared inline (no job system), on an inline job
		// system and on four workers, is placed at its activation tick with the same entities, bodies and state hash.
		TEST_CASE("SubScenes: an island prepared on jobs is placed at its activation tick as a synchronous preparation places it")
		{
			const auto run = [](JobSystem* jobs)
			{
				StreamingWorld world;
				world.AddAnchor("Landfall", QuayIsland, SubSceneComponent{ .ActivationDelayTicks = 6 });
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(jobs));
				Test::RunTicks(*session, 2);
				RequestFromScript(*session, "/Landfall", true);
				const uint32_t activation = GetSubScene(*session, "/Landfall").ActivationTick;
				std::optional<uint64_t> loadedAt;
				for (int tick = 0; tick < 12; ++tick)
				{
					const uint64_t worldTick = session->GetWorldTick();
					Test::RunTicks(*session, 1);
					if (!loadedAt.has_value() && GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded)
						loadedAt = worldTick;
				}
				REQUIRE(loadedAt.has_value());
				CHECK(*loadedAt == activation);
				CHECK(session->GetScene().FindEntityByPath("/Landfall/Crate").IsValid());
				CHECK(session->GetPhysics().GetStats().BodyCount == 4);
				// Inline, every stage ran at the start; on workers a stall is wall time, which the state never reads.
				if (jobs == nullptr || jobs->IsInline())
					CHECK(session->GetSubScenes().GetStreamingStats(session->GetScene()).Stalls == 0);
				return std::pair(*loadedAt, session->ComputeStateHash());
			};
			const auto [inlineTick, inlineHash] = run(nullptr);
			MainThreadQueue queue;
			JobSystem inlineJobs(0, queue);
			JobSystem workers(4, queue);
			for (JobSystem* jobs : { &inlineJobs, &workers })
			{
				CAPTURE(jobs->GetWorkerCount());
				const auto [tick, hash] = run(jobs);
				CHECK(tick == inlineTick);
				CHECK(hash == inlineHash);
			}
		}

		// Decision 3D, the held-job case: a test job holds the only worker, so the island's read waits behind it until the
		// activation tick's wait begins and lets it go (never by time); the activation waits for it, counts one stall, and the
		// session reaches the hash of a session whose preparation was ready.
		TEST_CASE("SubScenes: an activation whose preparation is not done waits for it, and the state hash equals a ready one's")
		{
			const auto run = [](HeldJobs* held)
			{
				StreamingWorld world;
				world.AddAnchor("Landfall", QuayIsland, SubSceneComponent{ .ActivationDelayTicks = 3 });
				WaitObserver observer(held != nullptr ? &held->Gate : nullptr);
				PlaySessionSpecification specification = world.MakeSpecification(held != nullptr ? &held->Jobs : nullptr);
				specification.Observer = &observer;
				const Scope<PlaySession> session = world.Start(specification);
				std::optional<OpenOnExit> opener;
				if (held != nullptr)
					opener.emplace(OpenOnExit{ held->Gate });
				Test::RunTicks(*session, 1);
				RequestFromScript(*session, "/Landfall", true);
				Test::RunTicks(*session, 2);
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
				CHECK(observer.Waits.empty());
				Test::RunTicks(*session, 30);
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
				const SubSceneStreamingStats stats = session->GetSubScenes().GetStreamingStats(session->GetScene());
				if (held != nullptr)
				{
					REQUIRE(observer.Waits.size() == 1);
					CHECK(observer.Waits.front() == session->GetScene().FindEntityByPath("/Landfall").GetUUID());
					CHECK_FALSE(observer.PreparedAtWait);
					CHECK(stats.Stalls == 1);
					CHECK(stats.MaxStallMilliseconds >= stats.LastStallMilliseconds);
				}
				else
				{
					CHECK(observer.Waits.empty());
					CHECK(stats.Stalls == 0);
				}
				return session->ComputeStateHash();
			};
			const uint64_t ready = run(nullptr);
			HeldJobs held;
			CHECK(run(&held) == ready);
		}

		// Decision 3D's rule: the wait drains the main-thread queue (the asset manager's, through AssetManager::WaitFor), which
		// runs every task posted before it; a task that would touch the session (an editor reload's MarkModified) takes effect
		// after the tick.
		TEST_CASE("SubScenes: the activation tick's wait drains the main-thread queue, and a task that would touch the session runs after the tick")
		{
			Test::SceneTestFixture fixture;
			MainThreadQueue queue;
			JobSystem managerJobs(0, queue);
			AssetLoaderRegistry loaders;
			RegisterBuiltinLoaders(loaders);
			RuntimeAssetManager manager(
				RuntimeAssetManagerSpecification{ .Jobs = &managerJobs, .MainThread = &queue, .Registry = &fixture.GetRegistry(), .Loaders = &loaders });
			{
				const Json document = MakeIslandDocument(fixture.GetRegistry(), 0x65b03, [](Scene& island)
				{
					static_cast<void>(Test::AddBoxBody(island, "Quay", glm::vec3(0.0f), glm::vec3(5.0f, 0.5f, 5.0f), BodyType::Static));
				});
				Result<Buffer> cooked = CookDocument(AssetType::Scene, document, 1);
				REQUIRE(cooked.has_value());
				PakWriter writer;
				REQUIRE(writer.Add(PakWriterEntry{ .Handle = QuayIsland, .Type = "Scene", .Path = "Assets/Scenes/Quay.scene", .Data = std::move(*cooked) }).has_value());
				Result<Ref<const PakReader>> pak = PakReader::OpenMemory(writer.Build(), "Game.pak");
				REQUIRE(pak.has_value());
				REQUIRE(manager.AddPak(*pak).has_value());
			}
			Scene& world = fixture.GetScene();
			const Entity boat = world.CreateEntity("Boat");
			boat.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(100.0f, 0.0f, 0.0f);
			});
			const Entity anchor = world.CreateEntity("Landfall");
			SubSceneComponent subScene{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .LoadDistance = 10.0f, .UnloadDistance = 20.0f, .ActivationDelayTicks = 3 };
			subScene.Scene.SetHandle(QuayIsland);
			anchor.AddComponent<SubSceneComponent>(subScene);

			// Where each phase of the session runs, and whether the session reads as modified in the tick's later phases.
			struct PhaseObserver final : public IPlaySessionObserver
			{
				void OnPhase(PlaySession& session, PlaySessionPhase phase, uint64_t tick) override
				{
					Tick = tick;
					if (phase == PlaySessionPhase::DestroyFlush && session.IsModified())
						ModifiedInTick = tick;
				}
				uint64_t Tick = 0;
				std::optional<uint64_t> ModifiedInTick{};
			} observer;
			MainThreadQueue sessionQueue;
			JobSystem sessionJobs(0, sessionQueue);
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture, 31, PlayMode::Simulate);
			specification.Assets = &manager;
			specification.Jobs = &sessionJobs;
			specification.Observer = &observer;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world);
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);

			Test::RunTicks(session, 1);
			session.GetScene().FindEntityByPath("/Boat").Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f);
			});
			// The phase reads the world matrices as the last transform update left them.
			for (int tick = 0; tick < 3 && GetSubScene(session, "/Landfall").State != SubSceneState::Preparing; ++tick)
				Test::RunTicks(session, 1);
			REQUIRE(GetSubScene(session, "/Landfall").State == SubSceneState::Preparing);
			const uint32_t activation = GetSubScene(session, "/Landfall").ActivationTick;
			// The island's scene loaded on the manager's inline job; its publication waits in the queue no frame drains here.
			CHECK(manager.GetState(QuayIsland) == AssetState::Loading);
			// An editor reload's publication marks a session modified (EditorPlayController::OnAssetReload): queued behind it.
			std::optional<uint64_t> ranInTick;
			queue.Post([&session, &observer, &ranInTick]()
			{
				ranInTick = observer.Tick;
				session.MarkModified();
			});
			while (session.GetWorldTick() < activation)
				Test::RunTicks(session, 1);
			CHECK(manager.GetState(QuayIsland) == AssetState::Loading);
			CHECK_FALSE(ranInTick.has_value());

			Test::RunTicks(session, 1);
			CHECK(GetSubScene(session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(manager.GetState(QuayIsland) == AssetState::Loaded);
			REQUIRE(ranInTick.has_value());
			CHECK(*ranInTick == activation);
			CHECK_FALSE(observer.ModifiedInTick.has_value());
			CHECK(session.IsModified());
			CHECK(queue.GetPendingCount() == 0);
		}

		// The W65.2 review's finding 1 (gate 9, §15.6): the load observer counts the run's own loads, which FeatureTestRunner
		// marks as those inside its Advance calls. An island's scene publication drained in a host frame before the activation
		// tick, or by the activation's wait inside the tick, is counted the same: once, at the activation; and a host's
		// LoadAsync publication (a thumbnail's) that the wait drains is never counted.
		TEST_CASE("SubScenes: an activation counts its island's loads once for the load observer, and its wait's drains count none")
		{
			const auto run = [](bool hostFrameDrains)
			{
				Test::SceneTestFixture fixture;
				MainThreadQueue queue;
				JobSystem managerJobs(0, queue);
				AssetLoaderRegistry loaders;
				RegisterBuiltinLoaders(loaders);
				RuntimeAssetManager manager(
					RuntimeAssetManagerSpecification{ .Jobs = &managerJobs, .MainThread = &queue, .Registry = &fixture.GetRegistry(), .Loaders = &loaders });
				{
					PakWriter writer;
					for (const auto& [handle, path] : { std::pair(QuayIsland, "Assets/Scenes/Quay.scene"), std::pair(FarIsland, "Assets/Scenes/Far.scene") })
					{
						Result<Buffer> cooked = CookDocument(AssetType::Scene, MakeIslandDocument(fixture.GetRegistry(), handle.GetValue(), BuildFar), 1);
						REQUIRE(cooked.has_value());
						REQUIRE(writer.Add(PakWriterEntry{ .Handle = handle, .Type = "Scene", .Path = path, .Data = std::move(*cooked) }).has_value());
					}
					Result<Ref<const PakReader>> pak = PakReader::OpenMemory(writer.Build(), "Game.pak");
					REQUIRE(pak.has_value());
					REQUIRE(manager.AddPak(*pak).has_value());
				}
				Scene& world = fixture.GetScene();
				const Entity boat = world.CreateEntity("Boat");
				boat.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(100.0f, 0.0f, 0.0f);
				});
				SubSceneComponent subScene{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .LoadDistance = 10.0f, .UnloadDistance = 20.0f, .ActivationDelayTicks = 3 };
				subScene.Scene.SetHandle(QuayIsland);
				world.CreateEntity("Landfall").AddComponent<SubSceneComponent>(subScene);
				MainThreadQueue sessionQueue;
				JobSystem sessionJobs(0, sessionQueue);
				PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture, 31, PlayMode::Simulate);
				specification.Assets = &manager;
				specification.Jobs = &sessionJobs;
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world);
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				PlaySession& session = **started;
				session.SetExtractionEnabled(false);
				// The run's own work, as FeatureTestRunner::Advance marks it: the ticks.
				bool advancing = false;
				std::vector<AssetHandle> counted;
				manager.SetLoadObserver([&advancing, &counted](AssetHandle handle)
				{
					if (advancing)
						counted.push_back(handle);
				});
				const auto advance = [&session, &advancing](uint32_t ticks)
				{
					advancing = true;
					Test::RunTicks(session, ticks);
					advancing = false;
				};

				advance(1);
				session.GetScene().FindEntityByPath("/Boat").Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f);
				});
				for (int tick = 0; tick < 3 && GetSubScene(session, "/Landfall").State != SubSceneState::Preparing; ++tick)
					advance(1);
				REQUIRE(GetSubScene(session, "/Landfall").State == SubSceneState::Preparing);
				CHECK(manager.GetState(QuayIsland) == AssetState::Loading); // its publication is queued
				// A thumbnail's load, started by the host between two ticks.
				JobHandle<AssetRef<Asset>> thumbnail = manager.LoadAsync(FarIsland);
				if (hostFrameDrains)
					CHECK(queue.Drain() == 2); // a host frame: outside the run's work
				const uint32_t activation = GetSubScene(session, "/Landfall").ActivationTick;
				while (session.GetWorldTick() <= activation)
					advance(1);
				CHECK(GetSubScene(session, "/Landfall").State == SubSceneState::Loaded);
				CHECK(manager.GetState(FarIsland) == AssetState::Loaded);
				CHECK(thumbnail.Take().has_value());
				manager.SetLoadObserver({});
				return counted;
			};
			CHECK(run(false) == std::vector<AssetHandle>{ QuayIsland });
			CHECK(run(true) == std::vector<AssetHandle>{ QuayIsland });
		}

		// Decision 3D: a null Scene fails at the request; a document the strict read refuses, and a read the job system cancelled
		// as it shut down, fail at the activation tick, as their preparations found them, whatever the disk.
		TEST_CASE("SubScenes: a damaged island file fails at the activation tick, and a null Scene at the request")
		{
			SUBCASE("a null Scene and a damaged file")
			{
				StreamingWorld world;
				Json damaged = MakeIslandDocument(world.Fixture.GetTypes(), 0x65b04, BuildFar);
				damaged["Entities"][0]["Components"]["Transform"]["Scale"] = "large";
				PublishIsland(world.Fixture.GetAssetManager(), DamagedIsland, std::move(damaged), "Assets/Scenes/Damaged.scene");
				world.AddAnchor("Nowhere", AssetHandle(), SubSceneComponent{ .ActivationDelayTicks = 4 });
				world.AddAnchor("Wreck", DamagedIsland, SubSceneComponent{ .ActivationDelayTicks = 4 });
				MainThreadQueue queue;
				JobSystem workers(4, queue);
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(&workers));
				Test::RunTicks(*session, 1);
				Test::ExpectLog nowhere(LogLevel::Error, "names no scene");
				Test::ExpectLog wreck(LogLevel::Error, "'/Wreck' failed to load its island");
				RequestFromScript(*session, "/Nowhere", true);
				RequestFromScript(*session, "/Wreck", true);
				const uint32_t activation = GetSubScene(*session, "/Wreck").ActivationTick;
				Test::RunTicks(*session, 1);
				CHECK(GetSubScene(*session, "/Nowhere").State == SubSceneState::Failed);
				CHECK(nowhere.GetMatchCount() == 1);
				while (session->GetWorldTick() < activation)
				{
					Test::RunTicks(*session, 1);
					CHECK(GetSubScene(*session, "/Wreck").State == SubSceneState::Preparing);
				}
				CHECK(wreck.GetMatchCount() == 0);
				Test::RunTicks(*session, 1);
				CHECK(GetSubScene(*session, "/Wreck").State == SubSceneState::Failed);
				CHECK(wreck.GetMatchCount() == 1);
			}
			SUBCASE("a read the job system cancelled")
			{
				StreamingWorld world;
				world.AddAnchor("Landfall", FarIsland, SubSceneComponent{ .ActivationDelayTicks = 4 });
				MainThreadQueue queue;
				std::optional<JobSystem> jobs(std::in_place, 1, queue);
				JobGate gate;
				JobHandle<bool> blocker = jobs->Submit([&gate]() -> Result<bool>
				{
					gate.Wait();
					return true;
				});
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(&*jobs));
				Test::RunTicks(*session, 1);
				RequestFromScript(*session, "/Landfall", true);
				const uint32_t activation = GetSubScene(*session, "/Landfall").ActivationTick;
				Test::RunTicks(*session, 1);
				// The island's read waits behind the blocker; a probe after it. The job system shuts down on another thread: it
				// cancels both queued jobs, then waits for the blocker, which the gate lets go once the probe reads cancelled.
				JobHandle<bool> probe = jobs->Submit([]() -> Result<bool>
				{
					return true;
				});
				std::thread stopper([&jobs]()
				{
					jobs.reset();
				});
				const bool cancelled = Test::WaitUntil([&probe]()
				{
					return probe.IsReady();
				});
				gate.Open();
				stopper.join();
				REQUIRE(cancelled);
				Result<bool> probed = probe.Take();
				REQUIRE_FALSE(probed.has_value());
				CHECK(probed.error().GetCode() == ErrorCode::Cancelled);
				CHECK(blocker.Take().has_value());

				Test::ExpectLog failed(LogLevel::Error, "'/Landfall' failed to load its island");
				while (session->GetWorldTick() < activation)
					Test::RunTicks(*session, 1);
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
				CHECK(failed.GetMatchCount() == 0);
				Test::RunTicks(*session, 1);
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Failed);
				CHECK(failed.GetMatchCount() == 1);
			}
		}

		// Decision 3D's cancellation: an unload while Preparing keeps the preparation's jobs until they end and releases them at a
		// later phase on the main thread; a Scene changed while Preparing starts another; a transition and the session's end wait
		// for the jobs of their system's preparations.
		TEST_CASE("SubScenes: an unload while preparing, a transition and the session's end release the preparation on the main thread")
		{
			SUBCASE("an unload while preparing, and a Scene changed while preparing")
			{
				StreamingWorld world;
				world.AddAnchor("Landfall", QuayIsland, SubSceneComponent{ .ActivationDelayTicks = 3 });
				HeldJobs held;
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(&held.Jobs));
				const OpenOnExit opener{ held.Gate };
				Test::RunTicks(*session, 1);
				RequestFromScript(*session, "/Landfall", true);
				Test::RunTicks(*session, 1);
				SubSceneStreamingStats stats = session->GetSubScenes().GetStreamingStats(session->GetScene());
				CHECK(stats.Preparing == 1);
				CHECK(stats.Prepared == 0);
				RequestFromScript(*session, "/Landfall", false);
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
				stats = session->GetSubScenes().GetStreamingStats(session->GetScene());
				CHECK(stats.Preparing == 0);
				CHECK(stats.Releasing == 1);
				held.Gate.Open();
				CHECK(Test::WaitUntil([&session]()
				{
					Test::RunTicks(*session, 1);
					return session->GetSubScenes().GetStreamingStats(session->GetScene()).Releasing == 0;
				}));
				CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall/Quay").IsValid());

				// A Scene changed while Preparing: the far island's preparation replaces the quay's.
				RequestFromScript(*session, "/Landfall", true);
				Test::RunTicks(*session, 1);
				session->GetScene().FindEntityByPath("/Landfall").Patch<SubSceneComponent>([](SubSceneComponent& subScene)
				{
					subScene.Scene.SetHandle(FarIsland);
				});
				Test::RunTicks(*session, 10);
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
				CHECK(session->GetScene().FindEntityByPath("/Landfall/FarGull").IsValid());
				CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall/Quay").IsValid());
			}
			SUBCASE("a transition and the session's end")
			{
				StreamingWorld world;
				world.AddAnchor("Landfall", QuayIsland, SubSceneComponent{ .ActivationDelayTicks = 50 });
				HeldJobs held;
				Scope<PlaySession> session = world.Start(world.MakeSpecification(&held.Jobs));
				const OpenOnExit opener{ held.Gate };
				Test::RunTicks(*session, 1);
				RequestFromScript(*session, "/Landfall", true);
				Test::RunTicks(*session, 1);
				// Scene.Reload replaces the scene and its sub-scene system, which waits for the held read: the gate opens on another
				// thread, whatever the order.
				std::thread opening([&held]()
				{
					held.Gate.Open();
				});
				const Result<ScriptEvaluation> reloaded = session->GetScripts()->Evaluate("Scene.Reload()", {});
				REQUIRE(reloaded.has_value());
				Test::RunTicks(*session, 1);
				opening.join();
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
				CHECK(session->GetSubScenes().GetStreamingStats(session->GetScene()).Preparing == 0);

				// The session's end with a preparation running: its system waits for the jobs and releases them.
				RequestFromScript(*session, "/Landfall", true);
				Test::RunTicks(*session, 1);
				CHECK(session->GetSubScenes().GetStreamingStats(session->GetScene()).Preparing == 1);
				session.reset();
			}
		}

		// Decision 3D: the world pause holds the SubScenes phase, its starts and activations, but a preparation already started
		// runs on: its stages advance in the paused ticks, so the activation after the resume does not wait.
		TEST_CASE("SubScenes: a paused world holds an activation while its preparation runs on")
		{
			StreamingWorld world;
			world.AddAnchor("Landfall", QuayIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
			HeldJobs held;
			WaitObserver observer;
			PlaySessionSpecification specification = world.MakeSpecification(&held.Jobs);
			specification.Observer = &observer;
			const Scope<PlaySession> session = world.Start(specification);
			const OpenOnExit opener{ held.Gate };
			Test::RunTicks(*session, 1);
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 1);
			const UUID anchor = session->GetScene().FindEntityByPath("/Landfall").GetUUID();
			REQUIRE_FALSE(session->GetSubScenes().IsPrepared(anchor));
			REQUIRE(session->RequestWorldPause(true).has_value());
			Test::RunTicks(*session, 1);
			held.Gate.Open();
			CHECK(Test::WaitUntil([&session, anchor]()
			{
				Test::RunTicks(*session, 1);
				return session->GetSubScenes().IsPrepared(anchor);
			}));
			Test::RunTicks(*session, 5);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall/Quay").IsValid());
			REQUIRE(session->RequestWorldPause(false).has_value());
			Test::RunTicks(*session, 3);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(observer.Waits.empty());
			CHECK(session->GetSubScenes().GetStreamingStats(session->GetScene()).Stalls == 0);
		}

		// Decisions 3B and 3E: the activation's composition is by units (the island's roots), creates the island's new bodies in
		// one PhysicsWorld::CreateBodies batch, and composes nothing whole; the unload removes the bodies at the destroy flush
		// and composes nothing.
		TEST_CASE("PhysicsSystem: an island's activation composes only its subtrees and creates its bodies in one batch, and its unload composes nothing")
		{
			StreamingWorld world;
			static_cast<void>(Test::AddBoxBody(world.Fixture.GetScene(), "Pier", glm::vec3(0.0f, -5.0f, 0.0f), glm::vec3(20.0f, 0.5f, 20.0f), BodyType::Static));
			world.AddAnchor("Landfall", QuayIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
			MainThreadQueue queue;
			JobSystem workers(4, queue);
			const Scope<PlaySession> session = world.Start(world.MakeSpecification(&workers));
			Test::RunTicks(*session, 1);
			CHECK(session->GetPhysics().GetStats().BodyCount == 1);
			RequestFromScript(*session, "/Landfall", true);
			const uint32_t activation = GetSubScene(*session, "/Landfall").ActivationTick;
			while (session->GetWorldTick() < activation)
				Test::RunTicks(*session, 1);
			const PhysicsCompositionStats before = session->GetPhysics().GetCompositionStats();

			REQUIRE(Profiler::IsInitialized());
			const uint64_t since = Profiler::GetTimeNs();
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(CountZones(since, "PhysicsSystem::ComposeUnits") == 1);
			CHECK(CountZones(since, "PhysicsSystem::Compose") == 0);
			CHECK(CountZones(since, "PhysicsSystem::CreateBodies") == 1);
			const PhysicsCompositionStats& placed = session->GetPhysics().GetCompositionStats();
			CHECK(placed.Compositions == before.Compositions + 1);
			CHECK(placed.WholeCompositions == before.WholeCompositions);
			// The island's four roots with bodies: the quay, the crate, the rock and the ground.
			CHECK(placed.LastUnits == 4);
			CHECK(session->GetPhysics().GetStats().BodyCount == 5);
			for (const std::string_view path : { "/Landfall/Quay", "/Landfall/Crate", "/Landfall/Rock", "/Landfall/Ground" })
			{
				CAPTURE(path);
				CHECK(session->GetPhysics().GetBodyInfo(session->GetScene().FindEntityByPath(path).GetUUID()).has_value());
			}

			RequestFromScript(*session, "/Landfall", false);
			const uint64_t unloading = Profiler::GetTimeNs();
			Test::RunTicks(*session, 3);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK(session->GetPhysics().GetStats().BodyCount == 1);
			CHECK(session->GetPhysics().GetCompositionStats().Compositions == placed.Compositions);
			CHECK(CountZones(unloading, "PhysicsSystem::Rebuild") == 0);
		}

		// Decision 3G (the ledger): the kelp island's preparation loads its mesh, its material and that material's texture (the
		// material's render dependency, W65.3), the mesh it shares with the reef island and the mesh the world draws too, all
		// registered but Unloaded before. Its unload releases at the next ReleaseStreamedAssets only what nothing else uses; the
		// shared mesh goes with the reef island's unload, and the world's never. A released asset loads again at its version,
		// and a session that releases ends at the state hash of one that never does, inline and on four workers.
		TEST_CASE("SubScenes: an unload releases the assets only its island loaded and keeps those the world or another island uses")
		{
			const auto run = [](JobSystem* jobs, bool release)
			{
				StreamingWorld world;
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				const Ref<MaterialData> material = CreateRef<MaterialData>();
				material->BaseColorMap.SetHandle(KelpTexture);
				assets.Publish(KelpTexture, CreateRef<TextureData>(GenerateBuiltinTexture(BuiltinTexture::Checker)), "Assets/Textures/Kelp.png");
				assets.Publish(KelpMaterial, material, "Assets/Materials/Kelp.material");
				for (const AssetHandle mesh : { KelpMesh, SharedMesh, WorldMesh })
					assets.Publish(mesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), std::format("Assets/Models/{}.mesh", mesh));
				PublishIsland(assets, KelpIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x65b03, [](Scene& island)
				{
					AddDrawn(island, "Kelp", KelpMesh, { KelpMaterial });
					AddDrawn(island, "Shared", SharedMesh);
					AddDrawn(island, "Statue", WorldMesh);
				}),
					"Assets/Scenes/Kelp.scene");
				PublishIsland(assets, ReefIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x65b04, [](Scene& island)
				{
					AddDrawn(island, "Coral", SharedMesh);
				}),
					"Assets/Scenes/Reef.scene");
				const std::array<AssetHandle, 5> streamed = { KelpMesh, KelpMaterial, KelpTexture, SharedMesh, WorldMesh };
				for (const AssetHandle handle : streamed)
					REQUIRE(assets.Release(handle).has_value());
				AddDrawn(world.Fixture.GetScene(), "Statue", WorldMesh);
				world.AddAnchor("Kelp", KelpIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
				world.AddAnchor("Reef", ReefIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(jobs));
				const auto state = [&assets](AssetHandle handle)
				{
					return assets.GetState(handle);
				};
				const auto settle = [&session, release]()
				{
					Test::RunTicks(*session, 4);
					return release ? session->ReleaseStreamedAssets() : 0;
				};

				RequestFromScript(*session, "/Kelp", true);
				RequestFromScript(*session, "/Reef", true);
				CHECK(settle() == 0);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Loaded);
				REQUIRE(GetSubScene(*session, "/Reef").State == SubSceneState::Loaded);
				for (const AssetHandle handle : streamed)
					CHECK(state(handle) == AssetState::Loaded);

				RequestFromScript(*session, "/Kelp", false);
				const uint32_t first = settle();
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Unloaded);
				if (release)
				{
					CHECK(first == 3);
					CHECK(state(KelpMesh) == AssetState::Unloaded);
					CHECK(state(KelpMaterial) == AssetState::Unloaded);
					CHECK(state(KelpTexture) == AssetState::Unloaded);
					CHECK(state(SharedMesh) == AssetState::Loaded); // the reef island draws it
					CHECK(state(WorldMesh) == AssetState::Loaded);  // the world's document lists it
					CHECK(assets.GetVersion(KelpMesh) == 1);
				}

				// Loaded again: its released assets load at their versions, and the next unload releases them again.
				RequestFromScript(*session, "/Kelp", true);
				CHECK(settle() == 0);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Loaded);
				CHECK(state(KelpTexture) == AssetState::Loaded);
				CHECK(assets.GetVersion(KelpTexture) == 1);
				RequestFromScript(*session, "/Reef", false);
				const uint32_t second = settle();
				CHECK(state(SharedMesh) == AssetState::Loaded); // the kelp island draws it now
				RequestFromScript(*session, "/Kelp", false);
				const uint32_t third = settle();
				if (release)
				{
					CHECK(second == 0);
					CHECK(third == 4);
					CHECK(state(SharedMesh) == AssetState::Unloaded);
					CHECK(state(WorldMesh) == AssetState::Loaded);
					CHECK(session->GetReleasedAssetCount() == 7);
				}
				CHECK(session->GetReleasedAssetCount() == (release ? 7 : 0));
				return session->ComputeStateHash();
			};
			MainThreadQueue queue;
			JobSystem workers(4, queue);
			const uint64_t kept = run(nullptr, false);
			CHECK(run(nullptr, true) == kept);
			CHECK(run(&workers, true) == kept);

			// The kelp island's mesh, material and texture, published and released (registered, not loaded).
			const auto publishKelp = [](StreamingWorld& world)
			{
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				const Ref<MaterialData> material = CreateRef<MaterialData>();
				material->BaseColorMap.SetHandle(KelpTexture);
				assets.Publish(KelpTexture, CreateRef<TextureData>(GenerateBuiltinTexture(BuiltinTexture::Checker)), "Assets/Textures/Kelp.png");
				assets.Publish(KelpMaterial, material, "Assets/Materials/Kelp.material");
				for (const AssetHandle mesh : { KelpMesh, SharedMesh, WorldMesh })
					assets.Publish(mesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), std::format("Assets/Models/{}.mesh", mesh));
				PublishIsland(assets, KelpIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x65b03, [](Scene& island)
				{
					AddDrawn(island, "Kelp", KelpMesh, { KelpMaterial });
				}),
					"Assets/Scenes/Kelp.scene");
				PublishIsland(assets, ReefIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x65b04, [](Scene& island)
				{
					AddDrawn(island, "Coral", SharedMesh);
				}),
					"Assets/Scenes/Reef.scene");
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh, WorldMesh })
					REQUIRE(assets.Release(handle).has_value());
			};

			// The W65.3 review's finding 1: what the world draws keeps its render dependencies. The world and a start island draw
			// the kelp material, and the lantern mesh whose slot's default material draws a texture; the island's preparation loads
			// them and their dependencies first, at the session's creation, so all are streamed. At the island's unload the
			// material and the mesh are the world's, and their render dependencies stay loaded too: the kelp material's texture
			// (the walk's first level), the lantern's default material (the first) and that material's texture (the second, the
			// W65.4 review's finding 5). Only the island's own mesh is released.
			{
				StreamingWorld world;
				publishKelp(world);
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				const Ref<MaterialData> slotMaterial = CreateRef<MaterialData>();
				slotMaterial->BaseColorMap.SetHandle(SlotTexture);
				const Ref<MeshData> slotMesh = CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube));
				if (slotMesh->Slots.empty())
					slotMesh->Slots.emplace_back();
				slotMesh->Slots[0].DefaultMaterial = SlotMaterial;
				assets.Publish(SlotTexture, CreateRef<TextureData>(GenerateBuiltinTexture(BuiltinTexture::Checker)), "Assets/Textures/Lantern.png");
				assets.Publish(SlotMaterial, slotMaterial, "Assets/Materials/Lantern.material");
				assets.Publish(SlotMesh, slotMesh, "Assets/Models/Lantern.mesh");
				for (const AssetHandle handle : { SlotTexture, SlotMaterial, SlotMesh })
					REQUIRE(assets.Release(handle).has_value());
				PublishIsland(assets, KelpIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x65b05, [](Scene& island)
				{
					AddDrawn(island, "Kelp", KelpMesh, { KelpMaterial });
					AddDrawn(island, "Lantern", SlotMesh);
				}),
					"Assets/Scenes/Kelp.scene");
				AddDrawn(world.Fixture.GetScene(), "Banner", WorldMesh, { KelpMaterial });
				AddDrawn(world.Fixture.GetScene(), "Lantern", SlotMesh);
				world.AddAnchor("Kelp", KelpIsland, SubSceneComponent{ .LoadOnStart = true });
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(nullptr));
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Loaded);
				REQUIRE(assets.GetState(KelpTexture) == AssetState::Loaded);
				REQUIRE(assets.GetState(SlotTexture) == AssetState::Loaded);
				RequestFromScript(*session, "/Kelp", false);
				Test::RunTicks(*session, 2);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Unloaded);
				CHECK(session->ReleaseStreamedAssets() == 1);
				CHECK(assets.GetState(KelpMesh) == AssetState::Unloaded);
				CHECK(assets.GetState(KelpMaterial) == AssetState::Loaded);
				CHECK(assets.GetState(KelpTexture) == AssetState::Loaded);
				CHECK(assets.GetState(SlotMesh) == AssetState::Loaded);
				CHECK(assets.GetState(SlotMaterial) == AssetState::Loaded);
				CHECK(assets.GetState(SlotTexture) == AssetState::Loaded);
			}

			// Finding 3a: a preparation cancelled while Preparing (an unload before its activation tick) and an island whose
			// anchor is destroyed while Loaded queue their streamed assets, which the next ReleaseStreamedAssets releases.
			{
				StreamingWorld world;
				publishKelp(world);
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				world.AddAnchor("Kelp", KelpIsland, SubSceneComponent{ .ActivationDelayTicks = 8 });
				world.AddAnchor("Reef", ReefIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(nullptr));
				RequestFromScript(*session, "/Reef", true);
				Test::RunTicks(*session, 4);
				REQUIRE(GetSubScene(*session, "/Reef").State == SubSceneState::Loaded);
				RequestFromScript(*session, "/Kelp", true);
				Test::RunTicks(*session, 2);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Preparing);
				REQUIRE(assets.GetState(KelpMesh) == AssetState::Loaded); // prepared inline at its start
				RequestFromScript(*session, "/Kelp", false);
				const Result<ScriptEvaluation> destroyed = session->GetScripts()->Evaluate("Scene.FindByPath(\"/Reef\"):Destroy()", {});
				REQUIRE_MESSAGE(destroyed.has_value(), (destroyed ? "" : destroyed.error().ToString()));
				Test::RunTicks(*session, 2);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Unloaded);
				REQUIRE_FALSE(session->GetScene().FindEntityByPath("/Reef").IsValid());
				CHECK(session->ReleaseStreamedAssets() == 4);
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh })
					CHECK(assets.GetState(handle) == AssetState::Unloaded);
			}

			// Findings 2a, 2b and 3b: an asset Loading when its round starts (the editor's sibling artifact of a source importing)
			// is the island's; one still Loading when the release comes stays queued, and so does one whose release is refused
			// for now (InvalidState), each released by a later call once it can be.
			{
				StreamingWorld world;
				publishKelp(world);
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				REQUIRE(assets.Load(KelpTexture).has_value());
				assets.HoldLoading(KelpTexture, true);
				world.AddAnchor("Kelp", KelpIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
				const Scope<PlaySession> session = world.Start(world.MakeSpecification(nullptr));
				RequestFromScript(*session, "/Kelp", true);
				Test::RunTicks(*session, 4);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Loaded);
				RequestFromScript(*session, "/Kelp", false);
				Test::RunTicks(*session, 1);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Unloaded);
				assets.RefuseRelease(KelpMesh, ErrorCode::InvalidState);
				CHECK(session->ReleaseStreamedAssets() == 1); // the material alone
				CHECK(assets.GetState(KelpMaterial) == AssetState::Unloaded);
				CHECK(assets.GetState(KelpTexture) == AssetState::Loading);
				CHECK(assets.GetState(KelpMesh) == AssetState::Loaded);
				CHECK(session->ReleaseStreamedAssets() == 0); // both still kept, both still queued
				assets.HoldLoading(KelpTexture, false);
				assets.RefuseRelease(KelpMesh, std::nullopt);
				CHECK(session->ReleaseStreamedAssets() == 2);
				CHECK(assets.GetState(KelpTexture) == AssetState::Unloaded);
				CHECK(assets.GetState(KelpMesh) == AssetState::Unloaded);
				CHECK(session->GetReleasedAssetCount() == 3);
			}
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A, ADR 0087 decision 3G amended): a session's end
		// releases what its islands streamed (a start island's, a Manual island's still preparing), keeping what the world
		// references, so the next session over the same manager streams its start island's assets again and its unload
		// releases them; both sessions, as a host's, share one owner record. The released assets reload at their versions, so
		// the two sessions' state hashes are equal at the same tick. The W67.1 review's finding 1: a release refused at the end
		// (InvalidState: its source importing) leaves that asset loaded in no ledger and uncounted, so the next session finds it
		// loaded and does not stream it; and an end while a preparation's read waits on the jobs takes the jobs first.
		TEST_CASE("SubScenes: a session's end releases what its islands streamed, so the next session's start island releases its own")
		{
			const auto run = [](JobSystem* jobs, bool refuse)
			{
				StreamingWorld world;
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				const Ref<MaterialData> material = CreateRef<MaterialData>();
				material->BaseColorMap.SetHandle(KelpTexture);
				assets.Publish(KelpTexture, CreateRef<TextureData>(GenerateBuiltinTexture(BuiltinTexture::Checker)), "Assets/Textures/Kelp.png");
				assets.Publish(KelpMaterial, material, "Assets/Materials/Kelp.material");
				for (const AssetHandle mesh : { KelpMesh, SharedMesh, WorldMesh })
					assets.Publish(mesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), std::format("Assets/Models/{}.mesh", mesh));
				PublishIsland(assets, KelpIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b01, [](Scene& island)
				{
					AddDrawn(island, "Kelp", KelpMesh, { KelpMaterial });
					AddDrawn(island, "Statue", WorldMesh);
				}),
					"Assets/Scenes/Kelp.scene");
				PublishIsland(assets, ReefIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b02, [](Scene& island)
				{
					AddDrawn(island, "Coral", SharedMesh);
				}),
					"Assets/Scenes/Reef.scene");
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh, WorldMesh })
					REQUIRE(assets.Release(handle).has_value());
				AddDrawn(world.Fixture.GetScene(), "Statue", WorldMesh);
				world.AddAnchor("Kelp", KelpIsland, SubSceneComponent{ .LoadOnStart = true });
				world.AddAnchor("Reef", ReefIsland, SubSceneComponent{ .ActivationDelayTicks = 1000 });
				SubSceneAssetOwners owners;
				PlaySessionSpecification specification = world.MakeSpecification(jobs);
				specification.SubSceneOwners = &owners;

				// Session A: the start island streams its mesh, material and texture and the world's mesh; the reef's preparation,
				// complete but before its activation tick, streams the shared mesh.
				Scope<PlaySession> first = world.Start(specification);
				CHECK(owners.GetSystemCount() == 1);
				REQUIRE(GetSubScene(*first, "/Kelp").State == SubSceneState::Loaded);
				Test::RunTicks(*first, 2);
				const uint64_t hash = first->ComputeStateHash();
				RequestFromScript(*first, "/Reef", true);
				const UUID reef = first->GetScene().FindEntityByPath("/Reef").GetUUID();
				CHECK(Test::WaitUntil([&first, reef]()
				{
					Test::RunTicks(*first, 1);
					return first->GetSubScenes().IsPrepared(reef);
				}));
				REQUIRE(GetSubScene(*first, "/Reef").State == SubSceneState::Preparing);
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh, WorldMesh })
					CHECK(assets.GetState(handle) == AssetState::Loaded);
				// The kelp mesh's release refused for now: it stays loaded, in no ledger, and is not counted.
				if (refuse)
					assets.RefuseRelease(KelpMesh, ErrorCode::InvalidState);
				const AssetState kelpMesh = refuse ? AssetState::Loaded : AssetState::Unloaded;
				const uint32_t ended = refuse ? 3 : 4;
				CHECK(first->ReleaseAllStreamedAssets() == ended);
				CHECK(first->GetReleasedAssetCount() == ended);
				CHECK(owners.GetSystemCount() == 0);
				CHECK(owners.TakeEndReleases() == ended);
				for (const AssetHandle handle : { KelpMaterial, KelpTexture, SharedMesh })
					CHECK(assets.GetState(handle) == AssetState::Unloaded);
				CHECK(assets.GetState(KelpMesh) == kelpMesh);
				CHECK(assets.GetState(WorldMesh) == AssetState::Loaded); // the world's document lists it
				CHECK(first->ReleaseAllStreamedAssets() == 0);
				first.reset();

				// Session B over the same manager: its start island finds its assets unloaded, streams them and releases them at its
				// unload, at their versions; its state equals A's at the same tick.
				const Scope<PlaySession> second = world.Start(specification);
				REQUIRE(GetSubScene(*second, "/Kelp").State == SubSceneState::Loaded);
				CHECK(assets.GetState(KelpTexture) == AssetState::Loaded);
				CHECK(assets.GetVersion(KelpTexture) == 1);
				Test::RunTicks(*second, 2);
				CHECK(second->ComputeStateHash() == hash);
				RequestFromScript(*second, "/Kelp", false);
				Test::RunTicks(*second, 1);
				REQUIRE(GetSubScene(*second, "/Kelp").State == SubSceneState::Unloaded);
				CHECK(second->ReleaseStreamedAssets() == ended - 1);
				for (const AssetHandle handle : { KelpMaterial, KelpTexture })
					CHECK(assets.GetState(handle) == AssetState::Unloaded);
				CHECK(assets.GetState(KelpMesh) == kelpMesh);
				CHECK(assets.GetState(WorldMesh) == AssetState::Loaded);
				CHECK(second->ReleaseAllStreamedAssets() == 0);

				// A start that fails after its start island was placed (its script VM refused: no memory) ends its ledger.
				PlaySessionSpecification refused = specification;
				refused.Project.Scripting.MemoryLimitMB = 0;
				CHECK_FALSE(PlaySession::CreateFromScene(refused, world.Fixture.GetScene()).has_value());
				CHECK(owners.GetSystemCount() == 0);
				CHECK(owners.TakeEndReleases() == ended - 1);
				for (const AssetHandle handle : { KelpMaterial, KelpTexture })
					CHECK(assets.GetState(handle) == AssetState::Unloaded);
				CHECK(assets.GetState(KelpMesh) == kelpMesh);
				return hash;
			};
			MainThreadQueue queue;
			JobSystem workers(4, queue);
			const uint64_t hash = run(nullptr, false);
			CHECK(run(&workers, false) == hash);
			CHECK(run(nullptr, true) == hash);

			// A session that ends while a Manual island's read waits behind a held job: the end takes the preparation's jobs (the
			// gate opens on another thread, whatever the order), so nothing is left releasing, and releases the far island's
			// scene asset, which only that preparation loaded (the anchor names it in the session alone, not in the world).
			{
				StreamingWorld world;
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				REQUIRE(assets.Release(FarIsland).has_value());
				world.AddAnchor("Landfall", QuayIsland, SubSceneComponent{ .ActivationDelayTicks = 50 });
				SubSceneAssetOwners owners;
				HeldJobs held;
				PlaySessionSpecification specification = world.MakeSpecification(&held.Jobs);
				specification.SubSceneOwners = &owners;
				const Scope<PlaySession> session = world.Start(specification);
				const OpenOnExit opener{ held.Gate };
				Test::RunTicks(*session, 1);
				session->GetScene().FindEntityByPath("/Landfall").Patch<SubSceneComponent>([](SubSceneComponent& subScene)
				{
					subScene.Scene.SetHandle(FarIsland);
				});
				RequestFromScript(*session, "/Landfall", true);
				Test::RunTicks(*session, 1);
				const SubSceneStreamingStats preparing = session->GetSubScenes().GetStreamingStats(session->GetScene());
				CHECK(preparing.Preparing == 1);
				CHECK(preparing.Prepared == 0);
				std::thread opening([&held]()
				{
					held.Gate.Open();
				});
				CHECK(session->ReleaseAllStreamedAssets() == 1);
				opening.join();
				CHECK(session->GetSubScenes().GetStreamingStats(session->GetScene()).Releasing == 0);
				CHECK(owners.GetSystemCount() == 0);
				CHECK(assets.GetState(FarIsland) == AssetState::Unloaded);
			}
		}

		// M67 (decision 3A): a scene transition's outgoing ledger passes to the incoming scene's, whose next release keeps what
		// its start islands use (the shared mesh, which the incoming system then releases at its own island's unload) and
		// releases the rest. On engine 0.13.0 the outgoing ledger went with its system and nothing was released.
		TEST_CASE("SubScenes: a scene transition hands the old scene's island assets the new scene's islands use to its ledger and releases the rest")
		{
			const auto run = [](JobSystem* jobs)
			{
				StreamingWorld world;
				Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
				const Ref<MaterialData> material = CreateRef<MaterialData>();
				material->BaseColorMap.SetHandle(KelpTexture);
				assets.Publish(KelpTexture, CreateRef<TextureData>(GenerateBuiltinTexture(BuiltinTexture::Checker)), "Assets/Textures/Kelp.png");
				assets.Publish(KelpMaterial, material, "Assets/Materials/Kelp.material");
				for (const AssetHandle mesh : { KelpMesh, SharedMesh })
					assets.Publish(mesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), std::format("Assets/Models/{}.mesh", mesh));
				PublishIsland(assets, KelpIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b03, [](Scene& island)
				{
					AddDrawn(island, "Kelp", KelpMesh, { KelpMaterial });
					AddDrawn(island, "Shared", SharedMesh);
				}),
					"Assets/Scenes/Kelp.scene");
				PublishIsland(assets, ReefIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b04, [](Scene& island)
				{
					AddDrawn(island, "Coral", SharedMesh);
				}),
					"Assets/Scenes/Reef.scene");
				// The cove, the scene the transition goes to: a start island that draws the shared mesh.
				PublishIsland(assets, CoveScene, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b05, [](Scene& cove)
				{
					SubSceneComponent subScene{ .LoadOnStart = true };
					subScene.Scene.SetHandle(ReefIsland);
					cove.CreateEntity("Reef").AddComponent<SubSceneComponent>(subScene);
				}),
					"Assets/Scenes/Cove.scene");
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh })
					REQUIRE(assets.Release(handle).has_value());
				world.AddAnchor("Kelp", KelpIsland, SubSceneComponent{ .LoadOnStart = true });
				SubSceneAssetOwners owners;
				PlaySessionSpecification specification = world.MakeSpecification(jobs);
				specification.SubSceneOwners = &owners;
				const Scope<PlaySession> session = world.Start(specification);
				REQUIRE(GetSubScene(*session, "/Kelp").State == SubSceneState::Loaded);
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh })
					REQUIRE(assets.GetState(handle) == AssetState::Loaded);

				const Result<ScriptEvaluation> loaded = session->GetScripts()->Evaluate("Scene.Load(Assets.Load(\"Assets/Scenes/Cove.scene\"))", {});
				REQUIRE_MESSAGE(loaded.has_value(), (loaded ? "" : loaded.error().ToString()));
				Test::RunTicks(*session, 1);
				REQUIRE(GetSubScene(*session, "/Reef").State == SubSceneState::Loaded);
				CHECK_FALSE(session->GetScene().FindEntityByPath("/Kelp").IsValid());
				CHECK(owners.GetSystemCount() == 1);
				CHECK(owners.TakeEndReleases() == 0); // a hand-off releases nothing itself
				CHECK(session->ReleaseStreamedAssets() == 3);
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture })
					CHECK(assets.GetState(handle) == AssetState::Unloaded);
				CHECK(assets.GetState(SharedMesh) == AssetState::Loaded); // the cove's island draws it

				// The shared mesh is the new scene's ledger's now: its island's unload releases it.
				RequestFromScript(*session, "/Reef", false);
				Test::RunTicks(*session, 1);
				REQUIRE(GetSubScene(*session, "/Reef").State == SubSceneState::Unloaded);
				CHECK(session->ReleaseStreamedAssets() == 1);
				CHECK(assets.GetState(SharedMesh) == AssetState::Unloaded);
				CHECK(session->GetReleasedAssetCount() == 4);

				// A session that ends with a transition pending (asked for with the session's quit, so no frame consumes it) ends the
				// pending scene's ledger too: its start island's mesh is released.
				PublishGrotto(world);
				const Result<ScriptEvaluation> left =
					session->GetScripts()->Evaluate("Scene.Load(Assets.Load(\"Assets/Scenes/Grotto.scene\"))\nApplication.Quit(0)", {});
				REQUIRE_MESSAGE(left.has_value(), (left ? "" : left.error().ToString()));
				REQUIRE(assets.GetState(CaveMesh) == AssetState::Loaded); // the pending scene's start island placed
				CHECK(owners.GetSystemCount() == 2);
				CHECK(session->ReleaseAllStreamedAssets() == 1);
				CHECK(assets.GetState(CaveMesh) == AssetState::Unloaded);
				CHECK(owners.GetSystemCount() == 0);
			};
			run(nullptr);
			MainThreadQueue queue;
			JobSystem workers(4, queue);
			run(&workers);

			// A transition that does not happen (the fixed step that asks for it also quits, so the frame's end drops it) hands the
			// pending scene's start island's ledger back to the current scene's, whose next release releases the cave's mesh.
			StreamingWorld world;
			Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
			PublishGrotto(world);
			const Result<AssetRef<ScriptData>> leaver = world.Fixture.AddScript(LeaverScript, "Assets/Scripts/Leaver.luau", R"(local Leaver = {}
function Leaver.OnFixedUpdate(self)
	if Time.GetTick() == 2 then
		Scene.Load(Assets.Load("Assets/Scenes/Grotto.scene"))
		Application.Quit(0)
	end
end
return Script.Define("Leaver", Leaver))");
			REQUIRE_MESSAGE(leaver.has_value(), (leaver ? "" : leaver.error().ToString()));
			ScriptSlot slot;
			slot.Script.SetHandle(LeaverScript);
			world.Fixture.GetScene().CreateEntity("Leaver").AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			SubSceneAssetOwners owners;
			PlaySessionSpecification specification = world.MakeSpecification(nullptr);
			specification.SubSceneOwners = &owners;
			const Scope<PlaySession> session = world.Start(specification);
			Test::RunTicks(*session, 3);
			REQUIRE(session->GetQuitRequest().has_value());
			CHECK(owners.GetSystemCount() == 1);
			CHECK_FALSE(session->GetScene().FindEntityByPath("/Cave").IsValid());
			CHECK(assets.GetState(CaveMesh) == AssetState::Loaded);
			CHECK(session->ReleaseStreamedAssets() == 1);
			CHECK(assets.GetState(CaveMesh) == AssetState::Unloaded);
		}

		// M67 (decision 3A's rules 1 and 2 between two live sessions of one owner record): the first session's island streams
		// the kelp's mesh, material and texture, the shared mesh and the world's mesh; the second session's island, placed while
		// the first is live, finds the shared mesh loaded. The first island's unload releases the kelp's own three, passes the
		// shared mesh to the second session's ledger and keeps the mesh the second session's world draws; the second island's
		// unload then releases the shared mesh.
		TEST_CASE("SubScenes: a release passes an asset another live session's island uses to that session's ledger, and keeps one another live session's world draws")
		{
			StreamingWorld world;
			Test::InMemoryAssetManager& assets = world.Fixture.GetAssetManager();
			const Ref<MaterialData> material = CreateRef<MaterialData>();
			material->BaseColorMap.SetHandle(KelpTexture);
			assets.Publish(KelpTexture, CreateRef<TextureData>(GenerateBuiltinTexture(BuiltinTexture::Checker)), "Assets/Textures/Kelp.png");
			assets.Publish(KelpMaterial, material, "Assets/Materials/Kelp.material");
			for (const AssetHandle mesh : { KelpMesh, SharedMesh, WorldMesh })
				assets.Publish(mesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), std::format("Assets/Models/{}.mesh", mesh));
			PublishIsland(assets, KelpIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b08, [](Scene& island)
			{
				AddDrawn(island, "Kelp", KelpMesh, { KelpMaterial });
				AddDrawn(island, "Shared", SharedMesh);
				AddDrawn(island, "Statue", WorldMesh);
			}),
				"Assets/Scenes/Kelp.scene");
			PublishIsland(assets, ReefIsland, MakeIslandDocument(world.Fixture.GetTypes(), 0x67b09, [](Scene& island)
			{
				AddDrawn(island, "Coral", SharedMesh);
			}),
				"Assets/Scenes/Reef.scene");
			for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh, WorldMesh })
				REQUIRE(assets.Release(handle).has_value());
			// The second session's world: the reef's anchor and a statue of the world's mesh.
			const Json cove = MakeIslandDocument(world.Fixture.GetTypes(), 0x67b0a, [](Scene& scene)
			{
				SubSceneComponent subScene{ .ActivationDelayTicks = 2 };
				subScene.Scene.SetHandle(ReefIsland);
				scene.CreateEntity("Reef").AddComponent<SubSceneComponent>(subScene);
				AddDrawn(scene, "Statue", WorldMesh);
			});
			world.AddAnchor("Kelp", KelpIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
			SubSceneAssetOwners owners;
			PlaySessionSpecification specification = world.MakeSpecification(nullptr);
			specification.SubSceneOwners = &owners;
			const Scope<PlaySession> first = world.Start(specification);
			Result<Scope<PlaySession>> created = PlaySession::Create(specification, cove);
			REQUIRE_MESSAGE(created.has_value(), (created ? "" : created.error().ToString()));
			const Scope<PlaySession> second = std::move(*created);
			CHECK(owners.GetSystemCount() == 2);

			RequestFromScript(*first, "/Kelp", true);
			Test::RunTicks(*first, 4);
			REQUIRE(GetSubScene(*first, "/Kelp").State == SubSceneState::Loaded);
			RequestFromScript(*second, "/Reef", true);
			Test::RunTicks(*second, 4);
			REQUIRE(GetSubScene(*second, "/Reef").State == SubSceneState::Loaded);
			for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture, SharedMesh, WorldMesh })
				REQUIRE(assets.GetState(handle) == AssetState::Loaded);

			RequestFromScript(*first, "/Kelp", false);
			Test::RunTicks(*first, 1);
			REQUIRE(GetSubScene(*first, "/Kelp").State == SubSceneState::Unloaded);
			CHECK(first->ReleaseStreamedAssets() == 3);
			for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture })
				CHECK(assets.GetState(handle) == AssetState::Unloaded);
			CHECK(assets.GetState(SharedMesh) == AssetState::Loaded); // the reef's island draws it: the second session's now
			CHECK(assets.GetState(WorldMesh) == AssetState::Loaded);  // the second session's world draws it

			RequestFromScript(*second, "/Reef", false);
			Test::RunTicks(*second, 1);
			REQUIRE(GetSubScene(*second, "/Reef").State == SubSceneState::Unloaded);
			CHECK(second->ReleaseStreamedAssets() == 1);
			CHECK(assets.GetState(SharedMesh) == AssetState::Unloaded);
			CHECK(assets.GetState(WorldMesh) == AssetState::Loaded);
			CHECK(first->ReleaseAllStreamedAssets() == 0);
			CHECK(second->ReleaseAllStreamedAssets() == 0);
			CHECK(owners.GetSystemCount() == 0);
		}
	}

}
