#include "TestsPCH.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <string_view>
#include <vector>

// The Rope proxy's methods (M70, Docs/Decisions/0094-m70-ropes.md decision 3I; Architecture §11.5): its readings from a real
// PhysicsSystem stepped by hand, its contacts, its errors (no rope in force, no physics) and its coverage in each run mode.

namespace Engine {

	namespace {

		// A 50 kg load hanging 10 m under a Kinematic hoist, a 4 m line hanging free from a low post onto the ground, and with
		// `loose` a rope without a body (PHYSICS_ROPE_INVALID, logged).
		class RopeBindingFixture
		{
		public:
			explicit RopeBindingFixture(RunModes mode = RunModes::Editor, bool physics = true, bool loose = false)
				: Script({ .Mode = mode, .TestMode = true }), m_Physics(physics)
			{
				Scene& scene = Script.GetScene();
				static_cast<void>(Test::AddGround(scene));
				Entity hoist = Test::AddBoxBody(scene, "Hoist", glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
				Entity load = Test::AddBoxBody(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
				Test::PatchRigidBody(load, [](RigidBodyComponent& body)
				{
					body.Mass = 50.0f;
				});
				hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = load.GetUUID(),
					.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
					.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
					.Length = 10.0f });
				Entity post = Test::AddBoxBody(scene, "Post", glm::vec3(10.0f, 1.0f, 0.0f), glm::vec3(0.1f), std::nullopt);
				post.AddComponent<RopeComponent>(RopeComponent{ .Anchor = glm::vec3(0.0f, -0.1f, 0.0f), .Attached = false, .Length = 4.0f });
				if (loose)
					scene.CreateEntity("Loose").AddComponent<RopeComponent>();
			}
			~RopeBindingFixture()
			{
				Script.Stop();
				Script.Physics = nullptr;
			}
			Status Start()
			{
				if (m_Physics)
				{
					ENGINE_TRY_ASSIGN(System, PhysicsSystem::Create({ .RuntimeScene = &Script.GetScene(), .Gravity = glm::vec3(0.0f, -10.0f, 0.0f), .Assets = Script.GetAssets() }));
					Script.Physics = System.get();
				}
				return Script.Start();
			}
			// Steps the physics `ticks` times, as the play session's phases would.
			void Step(uint64_t ticks)
			{
				for (uint64_t tick = 0; tick < ticks; ++tick)
				{
					const SimStep step = SimStep::FromTick(m_Tick++, 1.0 / 60.0);
					System->PreStep(step);
					System->Step(step);
					System->PostStep(step);
				}
			}
			Test::ScriptTestFixture Script;
			Scope<PhysicsSystem> System{};
		private:
			bool m_Physics = true;
			uint64_t m_Tick = 0;
		};

		void CheckRopeBinding(Test::ScriptTestFixture& fixture, std::string_view source)
		{
			const auto result = fixture.Evaluate(source);
			if (!result)
				INFO(result.error().ToString());
			REQUIRE(result);
			CHECK(result->Value.Get() == true);
		}

	}

	namespace Test {

		// The Rope proxy's methods in `mode` (ScriptApiRegistryTests.cpp's coverage scenario): every reading two seconds after the
		// load and the line were let go.
		void RunRopesBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			RopeBindingFixture fixture(mode);
			REQUIRE(fixture.Start());
			fixture.Step(120);
			CheckRopeBinding(fixture.Script, R"(
local hoist = Scene.FindByName("Hoist").Rope
local line = Scene.FindByName("Post").Rope
-- The hoist holds the 50 kg load and its own 1 kg cable at 10 m/s^2.
local tension = hoist:GetTension()
assert(tension > 450 and tension < 560, "the hoist's tension: " .. tension)
assert(math.abs(hoist:GetPathLength() - 10) < 0.05, "the path: " .. hoist:GetPathLength())
assert(hoist:GetWinchSpeed() == 0)
local start = hoist:GetStartPosition()
assert(math.abs(start.y - 19.5) < 0.001 and math.abs(start.x) < 0.001, "the start: " .. tostring(start))
local finish = hoist:GetEndPosition()
assert(math.abs(finish.y - 9.5) < 0.1, "the end: " .. tostring(finish))
assert(vector.magnitude(hoist:GetStartVelocity()) < 0.001)
assert(vector.magnitude(hoist:GetEndVelocity()) < 0.5)
assert(hoist:GetStartForce().y < -400, "the start is pulled down: " .. tostring(hoist:GetStartForce()))
assert(hoist:GetEndForce().y > 400, "the end is pulled up: " .. tostring(hoist:GetEndForce()))
assert(not hoist:IsTouching())
assert(#hoist:GetContacts() == 0)
local points = hoist:GetPoints()
assert(#points >= 2 and vector.magnitude(points[1] - start) < 0.01, "the cable starts at the start")
-- The free line hangs from the post onto the ground and lies on it.
assert(line:GetTension() == 0)
assert(line:IsTouching())
local contacts = line:GetContacts()
assert(#contacts > 0)
local ground = Scene.FindByName("Ground")
local touchesGround = false
for _, contact in contacts do
	assert(contact.Distance >= 0 and contact.Distance <= 4.01, "the distance along the line: " .. contact.Distance)
	assert(vector.magnitude(contact.Normal) > 0.99)
	assert(contact.Wrap == false or contact.Wrap == true)
	if contact.Entity == ground then touchesGround = true end
end
assert(touchesGround, "the line touches the ground")
return true
)");
			const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("RopeBindings: every Rope method reads the rope after the last physics step, and a rope not in force raises")
		{
			for (const RunModes mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				CAPTURE(static_cast<int>(mode));
				std::vector<ScriptApiCoverage> snapshots;
				Test::RunRopesBindingsCoverage(mode, snapshots);
				REQUIRE(snapshots.size() == 1);
				for (const auto& member : snapshots.front().Members)
				{
					if (member.Owner == "Rope" && member.Kind == ScriptApiMemberKind::Method)
					{
						CAPTURE(member.Member);
						CHECK(member.Calls > 0);
					}
				}
			}

			// A rope the composition refuses (no body) is not in force; one written Broken still is, its end free; without physics
			// (an edit evaluation) every method raises.
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_ROPE_INVALID");
			RopeBindingFixture fixture(RunModes::Editor, true, true);
			REQUIRE(fixture.Start());
			fixture.Step(1);
			CheckRopeBinding(fixture.Script, R"(
local loose = Scene.FindByName("Loose").Rope
for _, read in { "GetTension", "GetPathLength", "GetWinchSpeed", "GetStartPosition", "GetEndPosition", "GetStartVelocity",
		"GetEndVelocity", "GetStartForce", "GetEndForce", "IsTouching", "GetContacts", "GetPoints" } do
	local ok, message = pcall(function() return loose[read](loose) end)
	assert(not ok and string.find(message, "entity has no rope in force", 1, true), read .. ": " .. tostring(message))
end
Scene.FindByName("Hoist").Rope.Broken = true
return true
)");
			fixture.Step(1);
			CheckRopeBinding(fixture.Script, R"(
local hoist = Scene.FindByName("Hoist").Rope
assert(hoist:GetTension() == 0, "a broken rope's end hangs free")
return true
)");

			RopeBindingFixture edit(RunModes::Editor, false);
			REQUIRE(edit.Start());
			CheckRopeBinding(edit.Script, R"(
local ok, message = pcall(function() return Scene.FindByName("Hoist").Rope:GetTension() end)
assert(not ok and string.find(message, "physics is unavailable", 1, true), message)
return true
)");
		}
	}

}
