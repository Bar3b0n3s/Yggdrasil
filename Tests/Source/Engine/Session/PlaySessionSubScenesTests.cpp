#include "TestsPCH.h"
#include "Engine/Session/PlaySession.h"

#include "Engine/Asset/DocumentData.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptError.h"
#include "Engine/Scripting/ScriptPerformanceStats.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// The play session's sub-scenes (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3C, 3E): start islands,
// a crossing's one hash in every frame grouping, Scene.Load and Scene.Reload with islands, the callbacks' place in the start
// flush, and SubScene:Load and :Unload at the world's clock.

namespace Engine {

	namespace {

		constexpr AssetHandle IslandHandle{ 0x50b5ce1001 };
		constexpr AssetHandle SecondIslandHandle{ 0x50b5ce1002 };
		constexpr AssetHandle SecondWorldHandle{ 0x50b5ce1003 };
		constexpr AssetHandle TraceScript{ 0x50b5ce1004 };
		constexpr AssetHandle AnchorScript{ 0x50b5ce1005 };

		// Records each lifecycle callback as a root "Trace:<entity>:<callback>@<tick>" entity, in the order they run.
		constexpr std::string_view TraceSource = R"(
local T = {}
local function record(self, what)
	Scene.CreateEntity("Trace:" .. self.Entity.Name .. ":" .. what .. "@" .. Time.GetTick())
end
function T:OnCreate() record(self, "create") end
function T:OnStart() record(self, "start") end
function T:OnDestroy() record(self, "destroy") end
function T:OnSubSceneLoaded()
	assert(self.Entity.SubScene.State == "Loaded")
	local quay = Physics.Raycast(vector.create(0, 10, 0), vector.create(0, -1, 0), 50)
	record(self, "loaded:" .. (if quay then "hit" else "miss"))
end
function T:OnSubSceneUnloaded() record(self, "unloaded") end
return Script.Define("Trace", T)
)";

		std::vector<std::string> ReadTrace(const Scene& scene)
		{
			std::vector<std::string> trace;
			for (const UUID id : scene.GetCanonicalOrder())
			{
				const ConstEntity entity = scene.FindEntityByID(id);
				if (entity.IsValid() && entity.GetName().starts_with("Trace:"))
					trace.push_back(entity.GetName().substr(6));
			}
			return trace;
		}

		std::string DescribeErrors(const PlaySession& session)
		{
			std::string text;
			for (const ScriptError& error : session.GetScriptErrors().GetErrors())
				text += std::format("{}:{} {} {}\n", error.Script, error.Line, error.Callback, error.Message);
			return text;
		}

		ScriptComponent MakeScript(AssetHandle handle)
		{
			ScriptSlot slot{};
			slot.Script.SetHandle(handle);
			return ScriptComponent{ { slot } };
		}

		// The world: a script fixture whose edit scene holds the anchors, with the trace behaviour and islands published.
		struct SessionWorld
		{
			Test::ScriptTestFixture Fixture{ { .Mode = RunModes::Editor, .TestMode = true } };

			SessionWorld()
			{
				REQUIRE(Fixture.AddScript(TraceScript, "Assets/Scripts/Trace.luau", std::string(TraceSource)));
			}

			// Publishes the island `build` makes as the scene `handle`.
			void PublishIsland(AssetHandle handle, std::string path, const std::function<void(Scene&)>& build)
			{
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(handle.GetValue());
				const Scope<Scene> island = Scene::Create({ .Name = "Island", .Seed = 0, .Registry = &Fixture.GetTypes(), .IdGenerator = &ids, .Runtime = false });
				build(*island);
				Result<Json> document = SceneSerializer::ToJson(*island);
				REQUIRE(document.has_value());
				const Ref<SceneData> data = CreateRef<SceneData>();
				data->Document = CreateRef<const Json>(std::move(*document));
				Fixture.GetAssetManager().Publish(handle, data, std::move(path));
			}

			Entity AddAnchor(std::string_view name, AssetHandle island, SubSceneComponent subScene = {}, bool traced = true)
			{
				const Entity anchor = Fixture.GetScene().CreateEntity(name);
				subScene.Scene.SetHandle(island);
				anchor.AddComponent<SubSceneComponent>(subScene);
				if (traced)
					anchor.AddComponent<ScriptComponent>(MakeScript(TraceScript));
				return anchor;
			}

			[[nodiscard]] PlaySessionSpecification MakeSpecification()
			{
				PlaySessionSpecification specification{};
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.Seed = 23;
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.TestMode = true;
				return specification;
			}

			[[nodiscard]] Scope<PlaySession> Start()
			{
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(MakeSpecification(), Fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				(*started)->SetExtractionEnabled(false);
				return std::move(*started);
			}
		};

		// A quay with a static collider under the trace behaviour, and a gull with the trace behaviour.
		void BuildQuay(Scene& island)
		{
			Entity quay = Test::AddBoxBody(island, "Quay", glm::vec3(0.0f), glm::vec3(5.0f, 0.5f, 5.0f), BodyType::Static);
			quay.AddComponent<ScriptComponent>(MakeScript(TraceScript));
			island.CreateEntity("Gull").AddComponent<ScriptComponent>(MakeScript(TraceScript));
		}

		void Evaluate(PlaySession& session, std::string_view source)
		{
			const Result<ScriptEvaluation> evaluated = session.GetScripts()->Evaluate(source, {});
			REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
		}

		const SubSceneComponent& GetSubScene(PlaySession& session, std::string_view path)
		{
			const Entity anchor = session.GetScene().FindEntityByPath(path);
			REQUIRE(anchor.IsValid());
			return anchor.GetComponent<SubSceneComponent>();
		}

	}

	namespace Test {

		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E): SubScene:Load and :Unload and both callbacks in
		// a play session in `mode`, for the coverage scenarios (ScriptApiRegistryTests.cpp and ScriptInstanceLifecycleTests.cpp's
		// RunBehaviourCallbacksCoverage): the anchor's OnStart loads its island, OnSubSceneLoaded unloads it.
		void RunSubSceneCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			SessionWorld world;
			REQUIRE(world.Fixture.AddScript(AnchorScript, "Assets/Scripts/SubSceneCoverage.luau", R"(
local C = {}
function C:OnStart() self.Entity.SubScene:Load() end
function C:OnSubSceneLoaded() self.Entity.SubScene:Unload() end
function C:OnSubSceneUnloaded() Scene.CreateEntity("Trace:coverage:unloaded") end
return Script.Define("SubSceneCoverage", C)
)"));
			world.PublishIsland(IslandHandle, "Assets/Scenes/Quay.scene", BuildQuay);
			const Entity anchor = world.AddAnchor("Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 }, false);
			anchor.AddComponent<ScriptComponent>(MakeScript(AnchorScript));
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.ScriptRunMode = mode;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 4);
			REQUIRE_MESSAGE(session.GetScriptErrors().GetErrors().empty(), DescribeErrors(session));
			CHECK(session.GetScene().FindEntityByPath("/Trace:coverage:unloaded").IsValid());
			const auto coverage = session.GetScripts()->GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	TEST_SUITE("Session")
	{
		// Decision 3C: a Manual anchor with LoadOnStart and a Distance anchor whose Source is in range are placed with the start
		// document, before the bodies and scripts exist, so their entities are created and started with the world's (one start
		// flush, canonical order), then their anchors' OnSubSceneLoaded runs, with the island's bodies queryable; ActivationTick 0.
		TEST_CASE("PlaySession: islands loaded at the start are created and started with the world")
		{
			SessionWorld world;
			world.PublishIsland(IslandHandle, "Assets/Scenes/Quay.scene", BuildQuay);
			world.PublishIsland(SecondIslandHandle, "Assets/Scenes/Far.scene", [](Scene& island)
			{
				island.CreateEntity("FarGull").AddComponent<ScriptComponent>(MakeScript(TraceScript));
			});
			const Entity boat = world.Fixture.GetScene().CreateEntity("Boat");
			world.AddAnchor("Landfall", IslandHandle, SubSceneComponent{ .LoadOnStart = true });
			world.AddAnchor("Near", SecondIslandHandle, SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .LoadDistance = 10.0f });
			world.AddAnchor("Late", SecondIslandHandle, SubSceneComponent{ .Mode = SubSceneMode::Manual }, false);
			const Scope<PlaySession> session = world.Start();
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeErrors(*session));
			CHECK(session->GetTick() == 0);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(GetSubScene(*session, "/Landfall").ActivationTick == 0);
			CHECK(GetSubScene(*session, "/Near").State == SubSceneState::Loaded);
			CHECK(GetSubScene(*session, "/Late").State == SubSceneState::Unloaded);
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
			CHECK(ReadTrace(session->GetScene()) == expected);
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
				SessionWorld world;
				REQUIRE(world.Fixture.AddScript(AnchorScript, "Assets/Scripts/Sail.luau", R"(
local S = {}
function S:OnFixedUpdate(dt)
	self.Entity.Transform.Translation = vector.create(Time.GetTick() * 2, 0, 0)
end
return Script.Define("Sail", S)
)"));
				world.PublishIsland(IslandHandle, "Assets/Scenes/Quay.scene", BuildQuay);
				world.PublishIsland(SecondIslandHandle, "Assets/Scenes/Far.scene", [](Scene& island)
				{
					island.CreateEntity("FarGull").AddComponent<ScriptComponent>(MakeScript(TraceScript));
				});
				const Entity boat = world.Fixture.GetScene().CreateEntity("Boat");
				boat.AddComponent<ScriptComponent>(MakeScript(AnchorScript));
				world.AddAnchor("Landfall", IslandHandle,
					SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .Center = glm::vec3(100.0f, 0.0f, 0.0f), .LoadDistance = 40.0f, .UnloadDistance = 60.0f, .ActivationDelayTicks = 7 });
				world.AddAnchor("Ridgeback", SecondIslandHandle,
					SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .Center = glm::vec3(250.0f, 0.0f, 0.0f), .LoadDistance = 40.0f, .UnloadDistance = 60.0f, .ActivationDelayTicks = 3 });
				const Scope<PlaySession> session = world.Start();
				std::vector<uint32_t> loaded;
				for (uint32_t frame = 0; frame < 240 / grouping; ++frame)
				{
					for (uint32_t step = 0; step < grouping; ++step)
					{
						session->FixedStep();
						loaded.push_back(static_cast<uint32_t>(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded)
							+ 2 * static_cast<uint32_t>(GetSubScene(*session, "/Ridgeback").State == SubSceneState::Loaded));
					}
					session->FrameUpdate(FrameTime{ .DeltaTime = 1.0 / 60.0, .UnscaledDeltaTime = 1.0 / 60.0, .Alpha = 1.0, .FrameIndex = frame });
				}
				REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeErrors(*session));
				CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
				CHECK(GetSubScene(*session, "/Ridgeback").State == SubSceneState::Unloaded);
				return std::tuple(loaded, ReadTrace(session->GetScene()), session->ComputeStateHash());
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

		// Decisions 3C and 4.1: Scene.Reload and Scene.Load replace the world with its islands: the new scene's start islands are
		// placed again with the same ids, and a request pending in the old scene goes with it.
		TEST_CASE("PlaySession: Scene.Load replaces the world with its islands")
		{
			SessionWorld world;
			world.PublishIsland(IslandHandle, "Assets/Scenes/Quay.scene", BuildQuay);
			world.PublishIsland(SecondIslandHandle, "Assets/Scenes/Far.scene", [](Scene& island)
			{
				static_cast<void>(island.CreateEntity("FarGull"));
			});
			world.AddAnchor("Landfall", IslandHandle, SubSceneComponent{ .LoadOnStart = true });
			world.AddAnchor("Pending", SecondIslandHandle, SubSceneComponent{ .ActivationDelayTicks = 50 }, false);
			// The second world: its own start island.
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(91);
			const Scope<Scene> second = Scene::Create({ .Name = "Second", .Seed = 0, .Registry = &world.Fixture.GetTypes(), .IdGenerator = &ids, .Runtime = false });
			SubSceneComponent secondAnchor{ .LoadOnStart = true };
			secondAnchor.Scene.SetHandle(SecondIslandHandle);
			second->CreateEntity("Ridgeback").AddComponent<SubSceneComponent>(secondAnchor);
			const Ref<SceneData> secondData = CreateRef<SceneData>();
			secondData->Document = CreateRef<const Json>(*SceneSerializer::ToJson(*second));
			world.Fixture.GetAssetManager().Publish(SecondWorldHandle, secondData, "Assets/Scenes/Second.scene");

			const Scope<PlaySession> session = world.Start();
			const UUID quay = session->GetScene().FindEntityByPath("/Landfall/Quay").GetUUID();
			Test::RunTicks(*session, 2);
			Evaluate(*session, R"(Scene.FindByPath("/Pending").SubScene:Load())");
			Test::RunTicks(*session, 1);
			REQUIRE(GetSubScene(*session, "/Pending").State == SubSceneState::Preparing);
			Evaluate(*session, "Scene.Reload()");
			Test::RunTicks(*session, 1);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeErrors(*session));
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Quay").GetUUID() == quay);
			CHECK(GetSubScene(*session, "/Pending").State == SubSceneState::Unloaded);
			Test::RunTicks(*session, 60);
			CHECK(GetSubScene(*session, "/Pending").State == SubSceneState::Unloaded);

			Evaluate(*session, R"(Scene.Load(Assets.Load("Assets/Scenes/Second.scene")))");
			Test::RunTicks(*session, 1);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeErrors(*session));
			CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall").IsValid());
			CHECK_FALSE(session->GetScene().FindEntityByID(quay).IsValid());
			CHECK(GetSubScene(*session, "/Ridgeback").State == SubSceneState::Loaded);
			CHECK(session->GetScene().FindEntityByPath("/Ridgeback/FarGull").IsValid());
		}

		// Decision 3C: in the activation tick the island's OnCreate runs in the SubScenes phase, its OnStart in the start flush
		// that follows, then the anchor's OnSubSceneLoaded (the island's bodies queryable), all before that tick's OnFixedUpdate;
		// at the unload the anchor's OnSubSceneUnloaded runs in the start flush, before the island's OnDestroy at the destroy
		// flush.
		TEST_CASE("ScriptEngine: OnSubSceneLoaded runs after the island's OnStart and OnSubSceneUnloaded before its OnDestroy")
		{
			SessionWorld world;
			world.PublishIsland(IslandHandle, "Assets/Scenes/Quay.scene", BuildQuay);
			world.AddAnchor("Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 2 });
			const Scope<PlaySession> session = world.Start();
			Test::RunTicks(*session, 1);
			Evaluate(*session, R"(Scene.FindByPath("/Landfall").SubScene:Load())");
			Test::RunTicks(*session, 3);
			Evaluate(*session, R"(Scene.FindByPath("/Landfall").SubScene:Unload())");
			Test::RunTicks(*session, 1);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeErrors(*session));
			const std::vector<std::string> expected = {
				"Landfall:create@0",
				"Landfall:start@0",
				"Quay:create@3",
				"Gull:create@3",
				"Quay:start@3",
				"Gull:start@3",
				"Landfall:loaded:hit@3",
				"Landfall:unloaded@4",
				"Gull:destroy@4",
				"Quay:destroy@4",
			};
			CHECK(ReadTrace(session->GetScene()) == expected);
		}

		// Decision 3E: SubScene:Load sets Preparing and ActivationTick = the world's clock + ActivationDelayTicks (the running tick
		// in a fixed step, the next one between ticks), SubScene:Unload sets Unloading or cancels; State and ActivationTick are
		// read-only to scripts; outside a play session the calls are refused.
		TEST_CASE("SubSceneBindings: Load and Unload set the state and the activation tick the simulation fixes")
		{
			SessionWorld world;
			world.PublishIsland(IslandHandle, "Assets/Scenes/Quay.scene", BuildQuay);
			world.AddAnchor("Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 4 }, false);
			const Scope<PlaySession> session = world.Start();
			Test::RunTicks(*session, 5);
			Evaluate(*session, R"(
local anchor = Scene.FindByPath("/Landfall").SubScene
anchor:Load()
assert(anchor.State == "Preparing", anchor.State)
assert(anchor.ActivationTick == 9, tostring(anchor.ActivationTick))
anchor:Load()
assert(anchor.ActivationTick == 9)
assert(not pcall(function() anchor.State = "Loaded" end))
assert(not pcall(function() anchor.ActivationTick = 3 end))
anchor:Unload()
assert(anchor.State == "Unloaded")
anchor:Unload()
assert(anchor.State == "Unloaded")
anchor:Load()
)");
			Test::RunTicks(*session, 4);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			Evaluate(*session, R"(
local anchor = Scene.FindByPath("/Landfall").SubScene
anchor:Unload()
assert(anchor.State == "Unloading")
anchor:Load()
assert(anchor.State == "Loaded", "a load while Unloading keeps the island")
)");
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Quay").IsValid());

			// An anchor without a scene fails its load at the first SubScenes phase after the request, logged once.
			world.AddAnchor("Nowhere", AssetHandle(), SubSceneComponent{}, false);
			Scope<PlaySession> second = world.Start();
			Evaluate(*second, R"(Scene.FindByPath("/Nowhere").SubScene:Load())");
			{
				const Test::ExpectLog failed(LogLevel::Error, "names no scene");
				Test::RunTicks(*second, 1);
				CHECK(failed.GetMatchCount() == 1);
			}
			CHECK(GetSubScene(*second, "/Nowhere").State == SubSceneState::Failed);

			// An edit evaluation (no session) refuses the requests.
			Test::ScriptTestFixture edit({ .ReadOnly = true });
			SubSceneComponent subScene{};
			subScene.Scene.SetHandle(IslandHandle);
			edit.GetScene().CreateEntity("Landfall").AddComponent<SubSceneComponent>(subScene);
			REQUIRE(edit.Start().has_value());
			const Result<ScriptEvaluation> refused = edit.Evaluate(R"(
assert(not pcall(function() Scene.FindByPath("/Landfall").SubScene:Load() end))
assert(not pcall(function() Scene.FindByPath("/Landfall").SubScene:Unload() end))
assert(Scene.FindByPath("/Landfall").SubScene.State == "Unloaded")
)");
			REQUIRE_MESSAGE(refused.has_value(), (refused ? "" : refused.error().ToString()));
		}
	}

}
