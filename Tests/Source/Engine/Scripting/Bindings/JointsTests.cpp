#include "TestsPCH.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PointJointComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <string_view>
#include <vector>

// The joint proxies' methods (M37, Docs/Decisions/0054-m37-joints.md decision 8; Architecture §11.5): each type's reading,
// force and torque from a real PhysicsSystem stepped by hand, their errors (no joint in force, no physics) and their coverage
// in each run mode. M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3F): the eight new types' 22 reads.

namespace Engine {

	namespace {

		// A door on a hinge to the world, a carriage on a slider, a bob on a rope from a static post, a plank welded to the
		// world, and a weld authored broken. M69: a ball on a point joint under a hook; an arm on a swing-twist joint to the
		// world, its twist motor turning it at 90 deg/s while it droops into its 5 degree swing cone; a rod falling into its 30
		// degree cone; a slab on a six-DOF joint, its X axis driven at 1 m/s and every other axis fixed; a cart driven at 1 m/s
		// along a straight 4 m path; two equal weights on a pulley; a motored gear turning a pendulum arm's gear at ratio -1; a
		// motored pinion lifting a rack on a vertical slider, 1 m a turn; and a path joint authored broken.
		class JointBindingFixture
		{
		public:
			explicit JointBindingFixture(RunModes mode = RunModes::Editor, bool physics = true)
				: Script({ .Mode = mode, .TestMode = true }), m_Physics(physics)
			{
				Scene& scene = Script.GetScene();
				Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(0.5f, 2.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
				door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f),
					.Axis = glm::vec3(0.0f, 1.0f, 0.0f),
					.Motor = JointMotorMode::Velocity,
					.MotorTargetVelocity = 90.0f });
				Entity carriage = Test::AddBoxBody(scene, "Carriage", glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
				carriage.AddComponent<SliderJointComponent>(SliderJointComponent{ .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 1.0f });
				Entity post = Test::AddBoxBody(scene, "Post", glm::vec3(10.0f, 5.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
				Entity bob = Test::AddSphereBody(scene, "Bob", glm::vec3(10.0f, 3.0f, 0.0f), 0.1f, BodyType::Dynamic);
				bob.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = post.GetUUID(), .MinDistance = 0.0f, .MaxDistance = 2.0f });
				Entity plank = Test::AddBoxBody(scene, "Plank", glm::vec3(15.0f, 2.0f, 0.0f), glm::vec3(0.5f, 0.05f, 0.25f), BodyType::Dynamic);
				plank.AddComponent<FixedJointComponent>(FixedJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f) });
				Entity loose = Test::AddBoxBody(scene, "Loose", glm::vec3(20.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
				loose.AddComponent<FixedJointComponent>(FixedJointComponent{ .Broken = true });

				Entity hook = Test::AddBoxBody(scene, "Hook", glm::vec3(30.0f, 5.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
				Entity ball = Test::AddSphereBody(scene, "Ball", glm::vec3(30.0f, 3.0f, 0.0f), 0.1f, BodyType::Dynamic);
				ball.AddComponent<PointJointComponent>(PointJointComponent{ .ConnectedBody = hook.GetUUID(), .Anchor = glm::vec3(0.0f, 2.0f, 0.0f) });
				Entity arm = Test::AddBoxBody(scene, "Arm", glm::vec3(35.5f, 3.0f, 0.0f), glm::vec3(0.5f, 0.05f, 0.05f), BodyType::Dynamic);
				arm.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f),
					.NormalHalfConeAngle = 5.0f,
					.PlaneHalfConeAngle = 5.0f,
					.TwistMinAngle = -90.0f,
					.TwistMaxAngle = 90.0f,
					.TwistMotor = JointMotorMode::Velocity,
					.MotorTargetAngularVelocity = glm::vec3(90.0f, 0.0f, 0.0f) });
				Entity rod = Test::AddBoxBody(scene, "Rod", glm::vec3(40.5f, 3.0f, 0.0f), glm::vec3(0.5f, 0.05f, 0.05f), BodyType::Dynamic);
				rod.AddComponent<ConeJointComponent>(ConeJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f), .HalfConeAngle = 30.0f });
				Entity slab = Test::AddBoxBody(scene, "Slab", glm::vec3(45.5f, 3.0f, 0.0f), glm::vec3(0.5f, 0.05f, 0.25f), BodyType::Dynamic);
				SixDofJointComponent slide{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f) };
				slide.TranslationX = SixDofTranslationAxis{ .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 1.0f };
				slide.TranslationY = SixDofTranslationAxis{ .Mode = SixDofAxisMode::Fixed };
				slide.TranslationZ = SixDofTranslationAxis{ .Mode = SixDofAxisMode::Fixed };
				slide.RotationX = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
				slide.RotationY = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
				slide.RotationZ = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
				slab.AddComponent<SixDofJointComponent>(slide);
				Entity cart = Test::AddBoxBody(scene, "Cart", glm::vec3(50.0f, 3.0f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
				PathJointComponent track{ .Anchor = glm::vec3(-0.2f, 0.0f, 0.0f) };
				track.Points = { PathJointPoint{ .Position = glm::vec3(-0.2f, 0.0f, 0.0f), .Tangent = glm::vec3(4.0f, 0.0f, 0.0f) },
					PathJointPoint{ .Position = glm::vec3(3.8f, 0.0f, 0.0f), .Tangent = glm::vec3(4.0f, 0.0f, 0.0f) } };
				track.Rotation = PathJointRotation::Fixed;
				track.Motor = JointMotorMode::Velocity;
				track.MotorTargetVelocity = 1.0f;
				cart.AddComponent<PathJointComponent>(track);
				Entity counterweight = Test::AddBoxBody(scene, "Counterweight", glm::vec3(62.0f, 2.0f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
				Entity load = Test::AddBoxBody(scene, "Load", glm::vec3(60.0f, 2.0f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
				load.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = counterweight.GetUUID(),
					.FixedPoint = glm::vec3(0.0f, 2.0f, 0.0f),
					.ConnectedFixedPoint = glm::vec3(2.0f, 2.0f, 0.0f) });
				Entity driver = Test::AddSphereBody(scene, "Driver", glm::vec3(70.0f, 2.0f, 0.0f), 0.2f, BodyType::Dynamic);
				driver.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 0.0f, 1.0f), .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 90.0f });
				Entity driven = Test::AddBoxBody(scene, "Driven", glm::vec3(71.3f, 2.0f, 0.0f), glm::vec3(0.3f, 0.05f, 0.05f), BodyType::Dynamic);
				driven.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-0.3f, 0.0f, 0.0f), .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
				Entity gearMesh = scene.CreateEntity("GearMesh");
				gearMesh.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = driver.GetUUID(), .ConnectedHinge = driven.GetUUID() });
				Entity pinion = Test::AddSphereBody(scene, "Pinion", glm::vec3(80.0f, 3.0f, 0.0f), 0.2f, BodyType::Dynamic);
				pinion.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 0.0f, 1.0f), .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 90.0f });
				Entity rack = Test::AddBoxBody(scene, "Rack", glm::vec3(80.5f, 2.0f, 0.0f), glm::vec3(0.05f, 0.5f, 0.05f), BodyType::Dynamic);
				rack.AddComponent<SliderJointComponent>(SliderJointComponent{ .Axis = glm::vec3(0.0f, 1.0f, 0.0f) });
				Entity rackMesh = scene.CreateEntity("RackMesh");
				rackMesh.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = pinion.GetUUID(), .Slider = rack.GetUUID(), .MetresPerTurn = 1.0f });
				Entity stuck = Test::AddBoxBody(scene, "Stuck", glm::vec3(90.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
				stuck.AddComponent<PathJointComponent>(PathJointComponent{ .Broken = true });
			}
			~JointBindingFixture()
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

		void CheckJointBinding(Test::ScriptTestFixture& fixture, std::string_view source)
		{
			const auto result = fixture.Evaluate(source);
			if (!result)
				INFO(result.error().ToString());
			REQUIRE(result);
			CHECK(result->Value.Get() == true);
		}

	}

	namespace Test {

		// The joint proxies' methods in `mode` (ScriptApiRegistryTests.cpp's coverage scenario): each type's reading, force and
		// torque half a second into the motions of JointBindingFixture's joints, the eight M69 types' included.
		void RunJointsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			JointBindingFixture fixture(mode);
			REQUIRE(fixture.Start());
			fixture.Step(30);
			CheckJointBinding(fixture.Script, R"(
local door = Scene.FindByName("Door").HingeJoint
local carriage = Scene.FindByName("Carriage").SliderJoint
local bob = Scene.FindByName("Bob").DistanceJoint
local plank = Scene.FindByName("Plank").FixedJoint
-- Half a second at 90 deg/s and 1 m/s.
assert(math.abs(door:GetAngle() - 45) < 2, "the door turned about 45 degrees: " .. door:GetAngle())
assert(door:GetForce() > 0 and door:GetTorque() > 0, "the hinge carries the door")
assert(math.abs(carriage:GetPosition() - 0.5) < 0.05, "the carriage slid about half a metre: " .. carriage:GetPosition())
assert(carriage:GetForce() > 0 and carriage:GetTorque() >= 0)
assert(math.abs(bob:GetDistance() - 2) < 0.05, "the rope is taut: " .. bob:GetDistance())
assert(bob:GetForce() > 0)
assert(plank:GetForce() > 0 and plank:GetTorque() > 0, "the weld carries the plank")
return true
)");
			CheckJointBinding(fixture.Script, R"(
local ball = Scene.FindByName("Ball").PointJoint
local arm = Scene.FindByName("Arm").SwingTwistJoint
local rod = Scene.FindByName("Rod").ConeJoint
local slab = Scene.FindByName("Slab").SixDofJoint
local cart = Scene.FindByName("Cart").PathJoint
local load = Scene.FindByName("Load").PulleyJoint
local mesh = Scene.FindByName("GearMesh").GearJoint
local rack = Scene.FindByName("RackMesh").RackAndPinionJoint
assert(ball:GetForce() > 0, "the point joint holds the ball")
-- Half a second at 90 deg/s about the twist axis, drooping into the swing cone.
local twist = arm:GetTwistAngle()
local swingY, swingZ = arm:GetSwingAngles()
assert(math.abs(twist) > 30 and math.abs(twist) < 60, "the arm twisted about 45 degrees: " .. twist)
assert(math.abs(swingY) < 7 and math.abs(swingZ) > 1 and math.abs(swingZ) < 7, "the arm droops into its swing cone: " .. swingY .. ", " .. swingZ)
assert(arm:GetForce() > 0 and arm:GetTorque() > 0, "the swing-twist joint carries the arm")
assert(math.abs(rod:GetAngle() - 30) < 5, "the rod rests on its cone: " .. rod:GetAngle())
assert(rod:GetForce() > 0 and rod:GetTorque() > 0, "the cone holds the rod")
local move = slab:GetTranslation()
local turn = slab:GetRotation()
assert(move.x > 0.3 and move.x < 0.6 and math.abs(move.y) < 0.01 and math.abs(move.z) < 0.01, "the slab slid about half a metre along X: " .. tostring(move))
assert(vector.magnitude(turn) < 1, "the slab's rotation is fixed: " .. tostring(turn))
assert(slab:GetForce() > 0 and slab:GetTorque() > 0, "the six-DOF joint carries the slab")
local along = cart:GetPathPosition()
assert(along > 0.3 and along < 0.6, "the cart rode about half a metre: " .. along)
assert(math.abs(cart:GetPathLength() - 4) < 1e-3, "the path is 4 m long: " .. cart:GetPathLength())
assert(cart:GetForce() > 0 and cart:GetTorque() > 0, "the path carries the cart")
assert(math.abs(load:GetLength() - 4) < 0.05, "the rope keeps its length: " .. load:GetLength())
assert(load:GetForce() > 0, "the rope holds both weights")
assert(math.abs(mesh:GetError()) < 1, "the gears mesh: " .. mesh:GetError())
assert(mesh:GetTorque() > 0, "the coupling carries the arm's weight")
assert(math.abs(rack:GetError()) < 0.01, "the rack meshes: " .. rack:GetError())
assert(rack:GetForce() > 0, "the coupling lifts the rack")
return true
)");
			const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("JointBindings: each joint type reads its angle, position or distance, its force and its torque after the last step")
		{
			for (const RunModes mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				CAPTURE(static_cast<int>(mode));
				std::vector<ScriptApiCoverage> snapshots;
				Test::RunJointsBindingsCoverage(mode, snapshots);
				REQUIRE(snapshots.size() == 1);
				for (const auto& member : snapshots.front().Members)
				{
					const bool joint = member.Owner == "HingeJoint" || member.Owner == "SliderJoint" || member.Owner == "DistanceJoint" || member.Owner == "FixedJoint";
					if (joint && member.Kind == ScriptApiMemberKind::Method)
					{
						CAPTURE(member.Owner);
						CAPTURE(member.Member);
						CHECK(member.Calls > 0);
					}
				}
			}
		}

		TEST_CASE("JointBindings: each new joint type reads its readings, force and torque after the last step")
		{
			for (const RunModes mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				CAPTURE(static_cast<int>(mode));
				std::vector<ScriptApiCoverage> snapshots;
				Test::RunJointsBindingsCoverage(mode, snapshots);
				REQUIRE(snapshots.size() == 1);
				size_t methods = 0;
				for (const auto& member : snapshots.front().Members)
				{
					const bool joint = member.Owner == "PointJoint" || member.Owner == "SwingTwistJoint" || member.Owner == "ConeJoint" || member.Owner == "SixDofJoint"
						|| member.Owner == "PathJoint" || member.Owner == "PulleyJoint" || member.Owner == "GearJoint" || member.Owner == "RackAndPinionJoint";
					if (joint && member.Kind == ScriptApiMemberKind::Method)
					{
						CAPTURE(member.Owner);
						CAPTURE(member.Member);
						CHECK(member.Calls > 0);
						++methods;
					}
				}
				// Decision 3F's 22 reads.
				CHECK(methods == 22);
			}
		}

		TEST_CASE("JointBindings: a joint not in force and a session without physics raise instead of reading")
		{
			JointBindingFixture fixture;
			REQUIRE(fixture.Start());
			fixture.Step(1);
			CheckJointBinding(fixture.Script, R"(
local loose = Scene.FindByName("Loose").FixedJoint
local ok, message = pcall(function() return loose:GetForce() end)
assert(not ok and string.find(message, "entity has no joint in force", 1, true), message)
ok, message = pcall(function() return loose:GetTorque() end)
assert(not ok and string.find(message, "entity has no joint in force", 1, true), message)
-- M69: a new type's read, authored broken.
ok, message = pcall(function() return Scene.FindByName("Stuck").PathJoint:GetPathPosition() end)
assert(not ok and string.find(message, "entity has no joint in force", 1, true), message)
-- A joint written broken is not in force from the next physics pre-step on.
Scene.FindByName("Door").HingeJoint.Broken = true
return true
)");
			fixture.Step(1);
			CheckJointBinding(fixture.Script, R"(
local ok, message = pcall(function() return Scene.FindByName("Door").HingeJoint:GetAngle() end)
assert(not ok and string.find(message, "entity has no joint in force", 1, true), message)
return true
)");

			JointBindingFixture edit(RunModes::Editor, false);
			REQUIRE(edit.Start());
			CheckJointBinding(edit.Script, R"(
local ok, message = pcall(function() return Scene.FindByName("Door").HingeJoint:GetAngle() end)
assert(not ok and string.find(message, "physics is unavailable", 1, true), message)
ok, message = pcall(function() return Scene.FindByName("GearMesh").GearJoint:GetError() end)
assert(not ok and string.find(message, "physics is unavailable", 1, true), message)
return true
)");
		}
	}

}
