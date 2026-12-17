#include "TestsPCH.h"
#include "Engine/Scripting/ScriptEngine.h"

#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptError.h"
#include "Engine/Session/PlaySession.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// OnRopeBreak (M70, Docs/Decisions/0094-m70-ropes.md decision 3I; Architecture §9.14, §11.3) in a real PlaySession: a rope's
// break reaches every behaviour of the rope's entity after the step's joint breaks, with the rope already written Broken and the
// tension that broke it, and an instance that has not started holds it until after its OnStart.

namespace Engine {

	namespace {

		// Records each break as a "Trace:<entity>:<what>@<tick>" entity, in the order the callbacks run.
		constexpr std::string_view RopeTraceSource = R"(
local T = {}
local function record(self, what)
	Scene.CreateEntity("Trace:" .. self.Entity.Name .. ":" .. what .. "@" .. Time.GetTick())
end
function T:OnJointBreak(force, torque)
	record(self, "joint")
end
function T:OnRopeBreak(tension)
	local rope = self.Entity.Rope
	assert(rope ~= nil and rope.Broken, "the rope is written Broken before its callback")
	assert(tension > 100, "the tension that broke the rope: " .. tension)
	record(self, "rope")
end
return Script.Define("RopeTrace", T)
)";

		std::vector<std::string> RopeTrace(Scene& scene)
		{
			std::vector<std::string> result;
			for (const UUID id : scene.GetCanonicalOrder())
			{
				const Entity entity = scene.FindEntityByID(id);
				if (entity && entity.GetName().starts_with("Trace:"))
					result.push_back(entity.GetName().substr(6));
			}
			return result;
		}

		std::string DescribeRopeErrors(const ScriptErrorStream& errors)
		{
			std::string result;
			for (const ScriptError& error : errors.GetErrors())
				result += std::format("{}:{} {}\n", error.Script, error.Line, error.Message);
			return result;
		}

		// The OnRopeBreak session in `mode`: a plank welded to the world and a load on a hoist's rope, both thrown down at 5 m/s so
		// the first step breaks the weld (above 1 N) and the rope (above 100 N); the plank's behaviour hears the joint's break and
		// the hoist's two behaviours the rope's. With `snapshots`, its script API coverage is added to them.
		void RunRopeBreakSession(RunModes mode, std::vector<ScriptApiCoverage>* snapshots)
		{
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			const AssetHandle handle(0x2b4601);
			REQUIRE(fixture.AddScript(handle, "Assets/Scripts/RopeTrace.luau", std::string(RopeTraceSource)));
			ScriptSlot script{};
			script.Script.SetHandle(handle);

			Scene& editScene = fixture.GetScene();
			Entity plank = Test::AddBoxBody(editScene, "Plank", glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(0.5f, 0.05f, 0.25f), BodyType::Dynamic);
			plank.AddComponent<FixedJointComponent>(FixedJointComponent{ .BreakForce = 1.0f });
			plank.AddComponent<ScriptComponent>(ScriptComponent{ { script } });
			Entity hoist = Test::AddBoxBody(editScene, "Hoist", glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
			Entity load = Test::AddBoxBody(editScene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			for (Entity thrown : { plank, load })
			{
				Test::PatchRigidBody(thrown, [](RigidBodyComponent& body)
				{
					body.Mass = 50.0f;
					body.InitialLinearVelocity = glm::vec3(0.0f, -5.0f, 0.0f);
				});
			}
			hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = load.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
				.Length = 10.0f,
				.BreakForce = 100.0f });
			hoist.AddComponent<ScriptComponent>(ScriptComponent{ { script, script } });

			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.Seed = 7;
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.ScriptRunMode = mode;
			specification.TestMode = true;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, editScene);
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			Scope<PlaySession> session = std::move(*started);
			session->SetExtractionEnabled(false);
			Scene& scene = session->GetScene();

			Test::RunTicks(*session, 1);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeRopeErrors(session->GetScriptErrors()));
			const std::vector<std::string> trace = RopeTrace(scene);
			// The weld's break first, then each of the hoist's two behaviours hears the rope's, in the same tick.
			REQUIRE(trace.size() == 3);
			const std::string tick = trace[0].substr(trace[0].find('@'));
			CHECK(trace[0] == "Plank:joint" + tick);
			CHECK(trace[1] == "Hoist:rope" + tick);
			CHECK(trace[2] == "Hoist:rope" + tick);
			CHECK(scene.FindEntityByID(hoist.GetUUID()).GetComponent<RopeComponent>().Broken);

			// A broken rope breaks once: nothing more is heard.
			Test::RunTicks(*session, 30);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeRopeErrors(session->GetScriptErrors()));
			const std::vector<std::string> later = RopeTrace(scene);
			CHECK(std::count_if(later.begin(), later.end(), [](const std::string& entry)
			{
				return entry.starts_with("Hoist:rope");
			}) == 2);
			if (snapshots != nullptr)
			{
				const auto coverage = session->GetScripts()->GetApi().GetCoverage(mode);
				REQUIRE(coverage);
				snapshots->push_back(*coverage);
			}
		}

	}

	namespace Test {

		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): OnRopeBreak in a play session, for the Behaviour scenario
		// (ScriptInstanceLifecycleTests.cpp's RunBehaviourCallbacksCoverage).
		void RunRopeBreakCallbackCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			RunRopeBreakSession(mode, &snapshots);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ScriptEngine: OnRopeBreak reaches the rope entity's behaviours after the step's joint breaks")
		{
			for (const RunModes mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				CAPTURE(static_cast<int>(mode));
				RunRopeBreakSession(mode, nullptr);
			}
		}

		// An instance that has not started yet (added by another behaviour in the tick its rope breaks, before the physics) holds
		// OnRopeBreak, as it holds OnJointBreak: it arrives after its OnStart, at the next fixed step's start flush, once (the W70.3
		// session review's finding 3).
		TEST_CASE("ScriptEngine: an instance that has not started holds OnRopeBreak until after its OnStart")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle held(0x2b4602);
			REQUIRE(fixture.AddScript(held, "Assets/Scripts/HeldRopeBreak.luau", R"(
local T = {}
function T:OnStart() Scene.CreateEntity("Trace:start") end
function T:OnRopeBreak(tension) Scene.CreateEntity("Trace:break") end
return Script.Define("HeldRopeBreak", T)
)"));
			const AssetHandle spawner(0x2b4603);
			REQUIRE(fixture.AddScript(spawner, "Assets/Scripts/RopeSpawner.luau", R"(
local S = {}
function S:OnFixedUpdate()
	if Time.GetTick() == 0 then
		Scene.FindByName("Hoist"):AddComponent("Script", {Scripts = {{Script = Assets.Load("Assets/Scripts/HeldRopeBreak.luau"), Fields = {}, ExecutionOrder = 0}}})
	end
end
return Script.Define("RopeSpawner", S)
)"));
			// A load thrown down at 5 m/s on a hoist's rope that its first step breaks (above 100 N), at tick 0's PostStep.
			Scene& editScene = fixture.GetScene();
			Entity hoist = Test::AddBoxBody(editScene, "Hoist", glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
			Entity load = Test::AddBoxBody(editScene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = load.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
				.Length = 10.0f,
				.BreakForce = 100.0f });
			Test::PatchRigidBody(load, [](RigidBodyComponent& body)
			{
				body.Mass = 50.0f;
				body.InitialLinearVelocity = glm::vec3(0.0f, -5.0f, 0.0f);
			});
			ScriptSlot slot{};
			slot.Script.SetHandle(spawner);
			editScene.CreateEntity("Spawner").AddComponent<ScriptComponent>(ScriptComponent{ { slot } });

			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.Seed = 7;
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.ScriptRunMode = RunModes::Editor;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, editScene);
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			Scope<PlaySession> session = std::move(*started);
			session->SetExtractionEnabled(false);
			Test::RunTicks(*session, 3);
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), DescribeRopeErrors(session->GetScriptErrors()));
			CHECK(session->GetScene().FindEntityByPath("/Hoist").GetComponent<RopeComponent>().Broken);
			// The break of tick 0 waited for the instance's OnStart, at tick 1's start flush, which then delivered it once.
			CHECK(RopeTrace(session->GetScene()) == std::vector<std::string>{ "start", "break" });
		}
	}

}
