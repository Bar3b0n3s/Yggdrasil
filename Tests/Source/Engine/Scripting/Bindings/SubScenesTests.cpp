#include "TestsPCH.h"
#include "Engine/Scripting/ScriptEngine.h"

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

// The SubScene proxy's methods and the anchors' callbacks (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision
// 3E) in a real play session (Support/SubSceneTestWorld.h), and their coverage scenario.

namespace Engine {

	namespace Test {

		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E): SubScene:Load and :Unload and both callbacks in
		// a play session in `mode`, for the coverage scenarios (ScriptApiRegistryTests.cpp and ScriptInstanceLifecycleTests.cpp's
		// RunBehaviourCallbacksCoverage): the anchor's OnStart loads its island, OnSubSceneLoaded unloads it.
		void RunSubSceneCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			Test::SubSceneSessionWorld world;
			REQUIRE(world.Fixture.AddScript(Test::SubSceneAnchorScript, "Assets/Scripts/SubSceneCoverage.luau", R"(
local C = {}
function C:OnStart() self.Entity.SubScene:Load() end
function C:OnSubSceneLoaded() self.Entity.SubScene:Unload() end
function C:OnSubSceneUnloaded() Scene.CreateEntity("Trace:coverage:unloaded") end
return Script.Define("SubSceneCoverage", C)
)"));
			world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
			const Entity anchor = world.AddAnchor("Landfall", Test::SubSceneIsland, SubSceneComponent{ .ActivationDelayTicks = 1 }, false);
			anchor.AddComponent<ScriptComponent>(Test::MakeSubSceneScript(Test::SubSceneAnchorScript));
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.ScriptRunMode = mode;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 4);
			REQUIRE_MESSAGE(session.GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(session));
			CHECK(session.GetScene().FindEntityByPath("/Trace:coverage:unloaded").IsValid());
			const auto coverage = session.GetScripts()->GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	TEST_SUITE("Scripting")
	{
		// Decision 3C: in the activation tick the island's OnCreate runs in the SubScenes phase, its OnStart in the start flush
		// that follows, then the anchor's OnSubSceneLoaded (the island's bodies queryable), all before that tick's OnFixedUpdate;
		// at the unload the anchor's OnSubSceneUnloaded runs in the start flush, before the island's OnDestroy at the destroy
		// flush.
		TEST_CASE("ScriptEngine: OnSubSceneLoaded runs after the island's OnStart and OnSubSceneUnloaded before its OnDestroy")
		{
			Test::SubSceneSessionWorld world;
			world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
			world.AddAnchor("Landfall", Test::SubSceneIsland, SubSceneComponent{ .ActivationDelayTicks = 2 });
			const Scope<PlaySession> session = world.Start();
			Test::RunTicks(*session, 1);
			Test::EvaluateInSubSceneSession(*session, R"(Scene.FindByPath("/Landfall").SubScene:Load())");
			Test::RunTicks(*session, 3);
			Test::EvaluateInSubSceneSession(*session, R"(Scene.FindByPath("/Landfall").SubScene:Unload())");
			Test::RunTicks(*session, 1);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(*session));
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
			CHECK(Test::ReadSubSceneTrace(session->GetScene()) == expected);
		}

		// Decision 3E: SubScene:Load sets Preparing and ActivationTick = the world's clock + ActivationDelayTicks (the running tick
		// in a fixed step, the next one between ticks), SubScene:Unload sets Unloading or cancels; State and ActivationTick are
		// read-only to scripts; outside a play session the calls are refused.
		TEST_CASE("SubSceneBindings: Load and Unload set the state and the activation tick the simulation fixes")
		{
			Test::SubSceneSessionWorld world;
			world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Quay.scene", Test::BuildSubSceneQuay);
			world.AddAnchor("Landfall", Test::SubSceneIsland, SubSceneComponent{ .ActivationDelayTicks = 4 }, false);
			const Scope<PlaySession> session = world.Start();
			Test::RunTicks(*session, 5);
			Test::EvaluateInSubSceneSession(*session, R"(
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
			CHECK(Test::GetSessionSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			Test::RunTicks(*session, 1);
			CHECK(Test::GetSessionSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			Test::EvaluateInSubSceneSession(*session, R"(
local anchor = Scene.FindByPath("/Landfall").SubScene
anchor:Unload()
assert(anchor.State == "Unloading")
anchor:Load()
assert(anchor.State == "Loaded", "a load while Unloading keeps the island")
)");
			Test::RunTicks(*session, 1);
			CHECK(Test::GetSessionSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Quay").IsValid());

			// An anchor without a scene fails its load at the first SubScenes phase after the request, logged once.
			world.AddAnchor("Nowhere", AssetHandle(), SubSceneComponent{}, false);
			Scope<PlaySession> second = world.Start();
			Test::EvaluateInSubSceneSession(*second, R"(Scene.FindByPath("/Nowhere").SubScene:Load())");
			{
				const Test::ExpectLog failed(LogLevel::Error, "names no scene");
				Test::RunTicks(*second, 1);
				CHECK(failed.GetMatchCount() == 1);
			}
			CHECK(Test::GetSessionSubScene(*second, "/Nowhere").State == SubSceneState::Failed);

			// A host without a session refuses them, Unsupported (IScriptHost::RequestSubScene's default), before any state changes.
			Test::ScriptTestFixture host;
			SubSceneComponent hosted{};
			hosted.Scene.SetHandle(Test::SubSceneIsland);
			host.GetScene().CreateEntity("Landfall").AddComponent<SubSceneComponent>(hosted);
			REQUIRE(host.Start().has_value());
			const Result<ScriptEvaluation> unsupported = host.Evaluate(R"(
local ok, message = pcall(function() Scene.FindByPath("/Landfall").SubScene:Load() end)
assert(not ok and string.find(tostring(message), "play session", 1, true), tostring(message))
assert(Scene.FindByPath("/Landfall").SubScene.State == "Unloaded")
)");
			REQUIRE_MESSAGE(unsupported.has_value(), (unsupported ? "" : unsupported.error().ToString()));

			// An edit evaluation (no session) refuses the requests.
			Test::ScriptTestFixture edit({ .ReadOnly = true });
			SubSceneComponent subScene{};
			subScene.Scene.SetHandle(Test::SubSceneIsland);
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
