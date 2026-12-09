#include "TestsPCH.h"
#include "Engine/Session/PlaySession.h"

#include "Engine/Asset/DocumentData.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Jobs/MainThreadQueue.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Native/NativeApi.h"
#include "Engine/Native/NativeModule.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptPerformanceStats.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"
#include "Support/SubSceneTestWorld.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <tuple>
#include <vector>

// The play session's sub-scenes (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3C): start islands, a
// crossing's one hash in every frame grouping, Scene.Load and Scene.Reload with islands, and a native system's entities
// made inside an island (Support/SubSceneTestWorld.h).

namespace Engine {

	namespace {

		// At the world's tick 2, a native system makes Shell under the island's Quay and Driftwood at the world's root.
		void SpawnOnTheQuay(INativeStepContext& context)
		{
			if (context.GetTick() != 2)
				return;
			const NativeEntity quay = context.FindEntity("/Landfall/Quay");
			CHECK(context.IsValid(quay));
			CHECK(context.IsValid(context.CreateEntity("Shell", quay)));
			CHECK(context.IsValid(context.CreateEntity("Driftwood", NativeEntity{})));
		}

		void RegisterSpawningModule(INativeRegistrar& registrar)
		{
			registrar.AddSystem({ .Name = "SpawnOnTheQuay", .Description = "Makes an entity on the island's quay once.", .Run = &SpawnOnTheQuay });
		}

	}

	TEST_SUITE("Session")
	{
		// Decision 3C: a Manual anchor with LoadOnStart and a Distance anchor whose Source is in range are placed with the start
		// document, before the bodies and scripts exist, so their entities are created and started with the world's (one start
		// flush, canonical order), then their anchors' OnSubSceneLoaded runs, with the island's bodies queryable; ActivationTick 0.
		TEST_CASE("PlaySession: islands loaded at the start are created and started with the world")
		{
			Test::SubSceneSessionWorld world;
			world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
			world.PublishIsland(Test::SubSceneSecondIsland, "Assets/Scenes/Far.scene", [](Scene& island)
			{
				island.CreateEntity("FarGull").AddComponent<ScriptComponent>(Test::MakeSubSceneScript(Test::SubSceneTraceScript));
			});
			const Entity boat = world.Fixture.GetScene().CreateEntity("Boat");
			world.AddAnchor("Landfall", Test::SubSceneIsland, SubSceneComponent{ .LoadOnStart = true });
			world.AddAnchor("Near", Test::SubSceneSecondIsland, SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .LoadDistance = 10.0f });
			world.AddAnchor("Late", Test::SubSceneSecondIsland, SubSceneComponent{ .Mode = SubSceneMode::Manual }, false);
			const Scope<PlaySession> session = world.Start();
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(*session));
			CHECK(session->GetTick() == 0);
			CHECK(Test::GetSessionSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(Test::GetSessionSubScene(*session, "/Landfall").ActivationTick == 0);
			CHECK(Test::GetSessionSubScene(*session, "/Near").State == SubSceneState::Loaded);
			CHECK(Test::GetSessionSubScene(*session, "/Late").State == SubSceneState::Unloaded);
			const std::vector<std::string> expected = {
				"Landfall:create@0",
				"Quay:create@0",
				"Gull:create@0",
				"Near:create@0",
				"FarGull:create@0",
				"Landfall:start@0",
				"Quay:start@0",
				"Gull:start@0",
				"Near:start@0",
				"FarGull:start@0",
				"Landfall:loaded:hit@0",
				"Near:loaded:hit@0",
			};
			CHECK(Test::ReadSubSceneTrace(session->GetScene()) == expected);
			const ScriptPerformanceStats stats = *session->GetScripts()->GetHost().GetPerformanceStats();
			CHECK(stats.SubScenesLoaded == 2);
			CHECK(stats.SubSceneEntities == 3);
		}

		// Decision 3C, risks: a boat sailing past two Distance anchors loads and unloads both; three frame groupings give one
		// state hash, the islands' activation ticks included.
		TEST_CASE("PlaySession: a crossing that loads and unloads islands ends at one state hash in every frame grouping")
		{
			const auto sail = [](uint32_t grouping)
			{
				Test::SubSceneSessionWorld world;
				REQUIRE(world.Fixture.AddScript(Test::SubSceneAnchorScript, "Assets/Scripts/Sail.luau", R"(
local S = {}
function S:OnFixedUpdate(dt)
	self.Entity.Transform.Translation = vector.create(Time.GetTick() * 2, 0, 0)
end
return Script.Define("Sail", S)
)"));
				world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
				world.PublishIsland(Test::SubSceneSecondIsland, "Assets/Scenes/Far.scene", [](Scene& island)
				{
					island.CreateEntity("FarGull").AddComponent<ScriptComponent>(Test::MakeSubSceneScript(Test::SubSceneTraceScript));
				});
				const Entity boat = world.Fixture.GetScene().CreateEntity("Boat");
				boat.AddComponent<ScriptComponent>(Test::MakeSubSceneScript(Test::SubSceneAnchorScript));
				world.AddAnchor("Landfall", Test::SubSceneIsland,
					SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .Center = glm::vec3(100.0f, 0.0f, 0.0f), .LoadDistance = 40.0f, .UnloadDistance = 60.0f, .ActivationDelayTicks = 7 });
				world.AddAnchor("Ridgeback", Test::SubSceneSecondIsland,
					SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .Center = glm::vec3(250.0f, 0.0f, 0.0f), .LoadDistance = 40.0f, .UnloadDistance = 60.0f, .ActivationDelayTicks = 3 });
				const Scope<PlaySession> session = world.Start();
				std::vector<uint32_t> loaded;
				for (uint32_t frame = 0; frame < 240 / grouping; ++frame)
				{
					for (uint32_t step = 0; step < grouping; ++step)
					{
						session->FixedStep();
						loaded.push_back(static_cast<uint32_t>(Test::GetSessionSubScene(*session, "/Landfall").State == SubSceneState::Loaded)
							+ 2 * static_cast<uint32_t>(Test::GetSessionSubScene(*session, "/Ridgeback").State == SubSceneState::Loaded));
					}
					session->FrameUpdate(FrameTime{ .DeltaTime = 1.0 / 60.0, .UnscaledDeltaTime = 1.0 / 60.0, .Alpha = 1.0, .FrameIndex = frame });
				}
				REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(*session));
				CHECK(Test::GetSessionSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
				CHECK(Test::GetSessionSubScene(*session, "/Ridgeback").State == SubSceneState::Unloaded);
				return std::tuple(loaded, Test::ReadSubSceneTrace(session->GetScene()), session->ComputeStateHash());
			};
			const auto [alone, aloneTrace, aloneHash] = sail(1);
			for (const uint32_t grouping : { 2u, 5u })
			{
				CAPTURE(grouping);
				const auto [grouped, groupedTrace, groupedHash] = sail(grouping);
				CHECK(grouped == alone);
				CHECK(groupedTrace == aloneTrace);
				CHECK(groupedHash == aloneHash);
			}
			CHECK(std::ranges::find(alone, 1u) != alone.end());
			CHECK(std::ranges::find(alone, 2u) != alone.end());
		}

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decisions 3D and 6): the crossing of M50's case with islands prepared on
		// jobs: inline (no job system), on an inline job system and on four workers, under three frame groupings, one state hash.
		TEST_CASE("PlaySession: a crossing with prepared islands ends at one state hash in every frame grouping and job count")
		{
			const auto sail = [](uint32_t grouping, JobSystem* jobs)
			{
				Test::SubSceneSessionWorld world;
				REQUIRE(world.Fixture.AddScript(Test::SubSceneAnchorScript, "Assets/Scripts/Sail.luau", R"(
local S = {}
function S:OnFixedUpdate(dt)
	self.Entity.Transform.Translation = vector.create(Time.GetTick() * 2, 0, 0)
end
return Script.Define("Sail", S)
)"));
				world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
				world.PublishIsland(Test::SubSceneSecondIsland, "Assets/Scenes/Far.scene", [](Scene& island)
				{
					static_cast<void>(Test::AddBoxBody(island, "Reef", glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(3.0f, 0.5f, 3.0f), BodyType::Static));
					static_cast<void>(Test::AddBoxBody(island, "Buoy", glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic));
				});
				const Entity boat = world.Fixture.GetScene().CreateEntity("Boat");
				boat.AddComponent<ScriptComponent>(Test::MakeSubSceneScript(Test::SubSceneAnchorScript));
				world.AddAnchor("Landfall", Test::SubSceneIsland,
					SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .Center = glm::vec3(100.0f, 0.0f, 0.0f), .LoadDistance = 40.0f, .UnloadDistance = 60.0f, .ActivationDelayTicks = 7 });
				world.AddAnchor("Ridgeback", Test::SubSceneSecondIsland,
					SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .Center = glm::vec3(250.0f, 0.0f, 0.0f), .LoadDistance = 40.0f, .UnloadDistance = 60.0f, .ActivationDelayTicks = 3 });
				PlaySessionSpecification specification = world.MakeSpecification();
				specification.Jobs = jobs;
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				PlaySession& session = **started;
				session.SetExtractionEnabled(false);
				std::vector<uint32_t> loaded;
				for (uint32_t frame = 0; frame < 240 / grouping; ++frame)
				{
					for (uint32_t step = 0; step < grouping; ++step)
					{
						session.FixedStep();
						loaded.push_back(static_cast<uint32_t>(Test::GetSessionSubScene(session, "/Landfall").State == SubSceneState::Loaded)
							+ 2 * static_cast<uint32_t>(Test::GetSessionSubScene(session, "/Ridgeback").State == SubSceneState::Loaded));
					}
					session.FrameUpdate(FrameTime{ .DeltaTime = 1.0 / 60.0, .UnscaledDeltaTime = 1.0 / 60.0, .Alpha = 1.0, .FrameIndex = frame });
				}
				REQUIRE_MESSAGE(session.GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(session));
				return std::tuple(loaded, Test::ReadSubSceneTrace(session.GetScene()), session.ComputeStateHash());
			};
			const auto [alone, aloneTrace, aloneHash] = sail(1, nullptr);
			CHECK(std::ranges::find(alone, 1u) != alone.end());
			CHECK(std::ranges::find(alone, 2u) != alone.end());
			MainThreadQueue queue;
			JobSystem inlineJobs(0, queue);
			JobSystem workers(4, queue);
			for (JobSystem* jobs : { static_cast<JobSystem*>(nullptr), &inlineJobs, &workers })
			{
				for (const uint32_t grouping : { 1u, 2u, 5u })
				{
					CAPTURE(grouping);
					CAPTURE(jobs != nullptr ? static_cast<int>(jobs->GetWorkerCount()) : -1);
					const auto [grouped, groupedTrace, groupedHash] = sail(grouping, jobs);
					CHECK(grouped == alone);
					CHECK(groupedTrace == aloneTrace);
					CHECK(groupedHash == aloneHash);
				}
			}
		}

		// Decisions 3C and 4.1: Scene.Reload and Scene.Load replace the world with its islands: the new scene's start islands are
		// placed again with the same ids, and a request pending in the old scene goes with it.
		TEST_CASE("PlaySession: Scene.Load replaces the world with its islands")
		{
			Test::SubSceneSessionWorld world;
			world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
			world.PublishIsland(Test::SubSceneSecondIsland, "Assets/Scenes/Far.scene", [](Scene& island)
			{
				static_cast<void>(island.CreateEntity("FarGull"));
			});
			world.AddAnchor("Landfall", Test::SubSceneIsland, SubSceneComponent{ .LoadOnStart = true });
			world.AddAnchor("Pending", Test::SubSceneSecondIsland, SubSceneComponent{ .ActivationDelayTicks = 50 }, false);
			// The second world: its own start island.
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(91);
			const Scope<Scene> second = Scene::Create({ .Name = "Second", .Seed = 0, .Registry = &world.Fixture.GetTypes(), .IdGenerator = &ids, .Runtime = false });
			SubSceneComponent secondAnchor{ .LoadOnStart = true };
			secondAnchor.Scene.SetHandle(Test::SubSceneSecondIsland);
			const Entity secondRidgeback = second->CreateEntity("Ridgeback");
			secondRidgeback.AddComponent<SubSceneComponent>(secondAnchor);
			secondRidgeback.AddComponent<ScriptComponent>(Test::MakeSubSceneScript(Test::SubSceneTraceScript));
			const Ref<SceneData> secondData = CreateRef<SceneData>();
			secondData->Document = CreateRef<const Json>(*SceneSerializer::ToJson(*second));
			world.Fixture.GetAssetManager().Publish(Test::SubSceneSecondWorld, secondData, "Assets/Scenes/Second.scene");

			const Scope<PlaySession> session = world.Start();
			const UUID quay = session->GetScene().FindEntityByPath("/Landfall/Quay").GetUUID();
			Test::RunTicks(*session, 2);
			Test::EvaluateInSubSceneSession(*session, R"(Scene.FindByPath("/Pending").SubScene:Load())");
			Test::RunTicks(*session, 1);
			REQUIRE(Test::GetSessionSubScene(*session, "/Pending").State == SubSceneState::Preparing);
			Test::EvaluateInSubSceneSession(*session, "Scene.Reload()");
			Test::RunTicks(*session, 1);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(*session));
			CHECK(Test::GetSessionSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Quay").GetUUID() == quay);
			// The new scene's start island delivered its anchor's OnSubSceneLoaded in the new scene's startup flush, after the
			// island's OnStart (the lead's W50.1 review, finding 3a).
			const std::vector<std::string> reloaded = Test::ReadSubSceneTrace(session->GetScene());
			const auto quayStart = std::ranges::find_if(reloaded, [](const std::string& entry)
			{
				return entry.starts_with("Quay:start@");
			});
			const auto landfallLoaded = std::ranges::find_if(reloaded, [](const std::string& entry)
			{
				return entry.starts_with("Landfall:loaded:hit@");
			});
			CHECK(quayStart != reloaded.end());
			CHECK(landfallLoaded != reloaded.end());
			CHECK(quayStart < landfallLoaded);
			CHECK(Test::GetSessionSubScene(*session, "/Pending").State == SubSceneState::Unloaded);
			Test::RunTicks(*session, 60);
			CHECK(Test::GetSessionSubScene(*session, "/Pending").State == SubSceneState::Unloaded);

			Test::EvaluateInSubSceneSession(*session, R"(Scene.Load(Assets.Load("Assets/Scenes/Second.scene")))");
			Test::RunTicks(*session, 1);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(*session));
			CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall").IsValid());
			CHECK_FALSE(session->GetScene().FindEntityByID(quay).IsValid());
			CHECK(Test::GetSessionSubScene(*session, "/Ridgeback").State == SubSceneState::Loaded);
			CHECK(session->GetScene().FindEntityByPath("/Ridgeback/FarGull").IsValid());
			const std::vector<std::string> loaded = Test::ReadSubSceneTrace(session->GetScene());
			CHECK(std::ranges::any_of(loaded, [](const std::string& entry)
			{
				return entry.starts_with("Ridgeback:loaded:miss@");
			}));
		}

		// The lead's W50.2 review decisions (finding 1): every play-time creation path joins the parent's island, a native system's
		// CreateEntity (NativeWorld, through PlaySession::CreateEntity) as a script's does, so an entity a native system makes under
		// an island's member leaves with the island at its unload; one it makes at the world's root stays.
		TEST_CASE("PlaySession: an entity a native system creates under an island's entity leaves with the island")
		{
			Test::SubSceneSessionWorld world;
			world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
			world.AddAnchor("Landfall", Test::SubSceneIsland, SubSceneComponent{ .LoadOnStart = true }, false);
			Result<Ref<const NativeModuleTypes>> types = BuildNativeModuleTypes({ .ApiVersion = NativeApiVersion, .Register = &RegisterSpawningModule }, nullptr);
			REQUIRE_MESSAGE(types.has_value(), (types ? "" : types.error().ToString()));
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Native = std::move(*types);
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 4);
			REQUIRE_FALSE(session.GetFatalError().has_value());
			Scene& scene = session.GetScene();
			const UUID shell = scene.FindEntityByPath("/Landfall/Quay/Shell").GetUUID();
			const UUID driftwood = scene.FindEntityByPath("/Driftwood").GetUUID();
			REQUIRE(shell.IsValid());
			REQUIRE(driftwood.IsValid());
			// The shell, moved to the world's root, still goes with the island: it is the island's member.
			REQUIRE(scene.SetParent(scene.FindEntityByID(shell), Entity()).has_value());
			Test::EvaluateInSubSceneSession(session, R"(Scene.FindByPath("/Landfall").SubScene:Unload())");
			Test::RunTicks(session, 1);
			CHECK(Test::GetSessionSubScene(session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK_FALSE(scene.FindEntityByID(shell).IsValid());
			CHECK(scene.FindEntityByID(driftwood).IsValid());
		}
	}

}
