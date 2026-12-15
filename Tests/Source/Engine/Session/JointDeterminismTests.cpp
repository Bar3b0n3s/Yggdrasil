#include "TestsPCH.h"

#include "Engine/Session/PlaySession.h"

#include "Engine/Physics/PhysicsEngine.h"
#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PointJointComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/TestTimeout.h"

#include <array>
#include <format>
#include <numbers>
#include <optional>
#include <string_view>
#include <vector>

// Joint determinism through the play session's state hash (M37, Docs/Decisions/0054-m37-joints.md decision 5; Architecture
// §9.7, §9.10): a chain, a motored hinge, a limited slider and a breaking weld stepped 600 times end in one state at Jolt
// thread counts 0, 1 and 8, and in the committed state in every configuration (the Debug and Release unit runs). M69
// (Docs/Decisions/0093-m69-joints-ii.md decision 6): the mechanisms (a sacristy lock's gear train and tumblers, a funicular,
// a sluice and a four-point sling) the same way.

namespace Engine {

	namespace {

		// The machines' state hash after MachineTicks ticks, recorded from M37's W37.1 and verified equal in Debug and
		// Release. A change of physics or of the scene that legitimately changes the simulation updates it with the reason in
		// the change's review (§13.6 "Re-recording"). Re-committed by M69's W69.2 (Docs/Decisions/0093-m69-joints-ii.md decision 6):
		// the four M37 joints' new fields (their defaults) enter the scene's canonical JSON; at their defaults the joints' Jolt
		// settings are what they were.
		constexpr uint64_t CommittedMachinesHash = 0x1ef3d8f52c26e602;
		// M69's mechanisms' state hash after MachineTicks ticks, recorded at W69.2 and verified equal in Debug and Release.
		// Re-committed at W69.3 (Docs/Decisions/0093-m69-joints-ii.md, the W69.3 record): a swing-twist joint's constraint
		// space became its frame (Jolt's plane axis Axis x Normal), so the bucket's unequal half angles limit the swing about
		// the axes the component names.
		constexpr uint64_t CommittedMechanismsHash = 0x4baa132557372ab1;

		constexpr uint32_t MachineTicks = 600;

		// A ground; a static beam with a chain of four links on distance joints, kicked sideways; a trap door on a hinge to the
		// world with limits and a position motor, a box on it; a slider piston with limits and a velocity motor; and a plank
		// welded to the world that a heavy ball breaks.
		void BuildMachines(Scene& scene)
		{
			static_cast<void>(Test::AddGround(scene));
			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(0.0f, 6.0f, 0.0f), glm::vec3(1.0f, 0.1f, 0.1f), BodyType::Static);
			Entity previous = beam;
			for (int link = 0; link < 4; ++link)
			{
				Entity entity = Test::AddBoxBody(scene, std::format("Link{}", link), glm::vec3(0.0f, 5.5f - 0.6f * static_cast<float>(link), 0.0f),
					glm::vec3(0.1f, 0.25f, 0.1f), BodyType::Dynamic);
				entity.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = previous.GetUUID(),
					.Anchor = glm::vec3(0.0f, 0.25f, 0.0f),
					.ConnectedAnchor = glm::vec3(0.0f, link == 0 ? -0.1f : -0.25f, 0.0f),
					.MinDistance = 0.0f,
					.MaxDistance = link == 0 ? 0.25f : 0.15f });
				if (link == 3)
					Test::PatchRigidBody(entity, [](RigidBodyComponent& body)
					{
						body.InitialLinearVelocity = glm::vec3(3.0f, 0.0f, 1.0f);
					});
				previous = entity;
			}

			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(1.0f, 0.05f, 0.5f), BodyType::Dynamic);
			Test::PatchRigidBody(door, [](RigidBodyComponent& body)
			{
				body.Mass = 5.0f;
			});
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-1.0f, 0.0f, 0.0f),
				.Axis = glm::vec3(0.0f, 0.0f, 1.0f),
				.UseLimits = true,
				.LowerAngle = -80.0f,
				.UpperAngle = 0.0f,
				.Motor = JointMotorMode::Position,
				.MotorTargetAngle = -60.0f,
				.MotorMaxTorque = 20.0f });
			static_cast<void>(Test::AddBoxBody(scene, "Crate", glm::vec3(5.5f, 2.3f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic));

			Entity piston = Test::AddBoxBody(scene, "Piston", glm::vec3(-5.0f, 1.0f, 0.0f), glm::vec3(0.5f, 0.25f, 0.25f), BodyType::Dynamic);
			piston.AddComponent<SliderJointComponent>(SliderJointComponent{ .UseLimits = true,
				.LowerLimit = -1.0f,
				.UpperLimit = 1.5f,
				.Motor = JointMotorMode::Velocity,
				.MotorTargetVelocity = 1.5f,
				.MotorMaxForce = 200.0f });
			static_cast<void>(Test::AddBoxBody(scene, "Block", glm::vec3(-3.5f, 0.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic));

			Entity plank = Test::AddBoxBody(scene, "Plank", glm::vec3(0.0f, 2.0f, 5.0f), glm::vec3(1.0f, 0.05f, 0.25f), BodyType::Dynamic);
			plank.AddComponent<FixedJointComponent>(FixedJointComponent{ .Anchor = glm::vec3(-1.0f, 0.0f, 0.0f), .BreakForce = 400.0f, .BreakTorque = 300.0f });
			Entity ball = Test::AddSphereBody(scene, "Ball", glm::vec3(0.5f, 4.0f, 5.0f), 0.3f, BodyType::Dynamic);
			Test::PatchRigidBody(ball, [](RigidBodyComponent& body)
			{
				body.Mass = 20.0f;
			});
		}

		// M69: a sphere gear of `radius` at `position` on `hinge`, its Axis set to Z, to the world.
		Entity AddMechanismGear(Scene& scene, std::string_view name, const glm::vec3& position, float radius, const HingeJointComponent& hinge = {})
		{
			Entity gear = Test::AddSphereBody(scene, name, position, radius, BodyType::Dynamic);
			HingeJointComponent component = hinge;
			component.Axis = glm::vec3(0.0f, 0.0f, 1.0f);
			gear.AddComponent<HingeJointComponent>(component);
			return gear;
		}

		// M69: the sacristy lock (a crank driven by its motor through five gears to three tumbler wheels with limits, the
		// couplings at 20 velocity steps), a funicular (a drum with a velocity motor, a rack and pinion to a car on an inclined
		// slider between its stations, a counterweight on a pulley with the car), a sluice (a hand wheel's motor raising a gate
		// through a rack) and a four-point sling (a hook on a point joint under a crane, a spreader under it, four legs on point
		// joints to a stretcher, kicked sideways).
		void BuildMechanisms(Scene& scene)
		{
			static_cast<void>(Test::AddGround(scene));
			// The sacristy lock.
			const std::array<float, 5> ratios = { -1.5f, -2.0f / 3.0f, -0.75f, -4.0f / 3.0f, -1.25f };
			std::vector<Entity> gears{ AddMechanismGear(scene, "Crank", glm::vec3(0.0f, 2.0f, 0.0f), 0.2f,
				HingeJointComponent{ .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 90.0f, .MotorMaxTorque = 50.0f }) };
			for (size_t index = 0; index < ratios.size(); ++index)
			{
				gears.push_back(AddMechanismGear(scene, std::format("Gear{}", index), glm::vec3(0.5f * static_cast<float>(index + 1), 2.0f, 0.0f), 0.2f));
				Entity mesh = scene.CreateEntity(std::format("Mesh{}", index));
				mesh.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = gears.back().GetUUID(), .ConnectedHinge = gears[index].GetUUID(), .Ratio = ratios[index], .VelocitySteps = 20 });
			}
			for (size_t index = 0; index < 3; ++index)
			{
				Entity tumbler = AddMechanismGear(scene, std::format("Tumbler{}", index), glm::vec3(0.5f * static_cast<float>(index + 3), 1.2f, 0.0f), 0.15f,
					HingeJointComponent{ .UseLimits = true, .LowerAngle = -90.0f, .UpperAngle = 90.0f });
				Entity mesh = scene.CreateEntity(std::format("TumblerMesh{}", index));
				mesh.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = tumbler.GetUUID(), .ConnectedHinge = gears[index + 3].GetUUID(), .Ratio = -0.2f, .VelocitySteps = 20 });
			}

			// The funicular: a drum of 0.3 m winding the car up a 1-in-2 slope.
			Entity drum = AddMechanismGear(scene, "Drum", glm::vec3(10.0f, 4.0f, 0.0f), 0.3f,
				HingeJointComponent{ .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 45.0f, .MotorMaxTorque = 500.0f });
			Entity car = Test::AddBoxBody(scene, "Car", glm::vec3(11.0f, 2.0f, 0.0f), glm::vec3(0.4f, 0.2f, 0.3f), BodyType::Dynamic);
			car.AddComponent<SliderJointComponent>(SliderJointComponent{ .Axis = glm::vec3(2.0f, 1.0f, 0.0f), .UseLimits = true, .LowerLimit = -1.0f, .UpperLimit = 2.0f });
			Entity winch = scene.CreateEntity("Winch");
			winch.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = drum.GetUUID(), .Slider = car.GetUUID(), .MetresPerTurn = 2.0f * std::numbers::pi_v<float> * 0.3f });
			Entity counterweight = Test::AddSphereBody(scene, "Counterweight", glm::vec3(8.5f, 2.0f, 0.0f), 0.2f, BodyType::Dynamic);
			Test::PatchRigidBody(counterweight, [](RigidBodyComponent& body)
			{
				body.Mass = 3.0f;
			});
			counterweight.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = car.GetUUID(),
				.FixedPoint = glm::vec3(0.0f, 2.5f, 0.0f),
				.ConnectedFixedPoint = glm::vec3(3.5f, 2.5f, 0.0f) });

			// The sluice: a hand wheel raising a gate 0.2 m a turn.
			Entity wheel = AddMechanismGear(scene, "Wheel", glm::vec3(20.0f, 3.0f, 0.0f), 0.25f,
				HingeJointComponent{ .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 120.0f, .MotorMaxTorque = 200.0f });
			Entity gate = Test::AddBoxBody(scene, "Gate", glm::vec3(20.8f, 1.0f, 0.0f), glm::vec3(0.4f, 0.5f, 0.05f), BodyType::Dynamic);
			gate.AddComponent<SliderJointComponent>(SliderJointComponent{ .Axis = glm::vec3(0.0f, 1.0f, 0.0f), .UseLimits = true, .LowerLimit = -0.2f, .UpperLimit = 1.0f });
			Entity sluice = scene.CreateEntity("Sluice");
			sluice.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = wheel.GetUUID(), .Slider = gate.GetUUID(), .MetresPerTurn = 0.2f });

			// The sling: crane, hook, spreader, four legs, stretcher.
			Entity crane = Test::AddBoxBody(scene, "Crane", glm::vec3(30.0f, 7.0f, 0.0f), glm::vec3(0.2f), BodyType::Static);
			Entity hook = Test::AddSphereBody(scene, "Hook", glm::vec3(30.0f, 6.5f, 0.0f), 0.1f, BodyType::Dynamic);
			hook.AddComponent<PointJointComponent>(PointJointComponent{ .ConnectedBody = crane.GetUUID(), .Anchor = glm::vec3(0.0f, 0.3f, 0.0f) });
			Entity spreader = Test::AddBoxBody(scene, "Spreader", glm::vec3(30.0f, 6.0f, 0.0f), glm::vec3(0.8f, 0.05f, 0.3f), BodyType::Dynamic);
			spreader.AddComponent<PointJointComponent>(PointJointComponent{ .ConnectedBody = hook.GetUUID(), .Anchor = glm::vec3(0.0f, 0.5f, 0.0f) });
			Entity stretcher = Test::AddBoxBody(scene, "Stretcher", glm::vec3(30.0f, 4.0f, 0.0f), glm::vec3(0.9f, 0.05f, 0.35f), BodyType::Dynamic);
			Test::PatchRigidBody(stretcher, [](RigidBodyComponent& body)
			{
				body.Mass = 20.0f;
				body.InitialLinearVelocity = glm::vec3(1.0f, 0.0f, 0.5f);
			});
			for (int corner = 0; corner < 4; ++corner)
			{
				const glm::vec3 offset((corner & 1) != 0 ? 0.7f : -0.7f, 0.0f, (corner & 2) != 0 ? 0.25f : -0.25f);
				Entity leg = Test::AddBoxBody(scene, std::format("Leg{}", corner), glm::vec3(30.0f, 5.0f, 0.0f) + offset, glm::vec3(0.02f, 0.9f, 0.02f), BodyType::Dynamic);
				leg.AddComponent<PointJointComponent>(PointJointComponent{ .ConnectedBody = spreader.GetUUID(), .Anchor = glm::vec3(0.0f, 0.95f, 0.0f) });
				Entity foot = scene.CreateEntity(std::format("Foot{}", corner), leg);
				foot.AddComponent<PointJointComponent>(PointJointComponent{ .ConnectedBody = stretcher.GetUUID(), .Anchor = glm::vec3(0.0f, -0.95f, 0.0f) });
			}

			// The W69.2 review: every other new type in the same run. A bucket on a swing-twist bail, a pendulum within a cone, a
			// drawer on a six-DOF joint driven out on its one free axis, and a cart driven along a looping path.
			Entity bucket = Test::AddBoxBody(scene, "Bucket", glm::vec3(40.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			bucket.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .Anchor = glm::vec3(0.0f, 0.8f, 0.0f), .NormalHalfConeAngle = 10.0f, .PlaneHalfConeAngle = 50.0f });
			Test::PatchRigidBody(bucket, [](RigidBodyComponent& body)
			{
				body.InitialAngularVelocity = glm::vec3(1.0f, 2.0f, 0.5f);
			});
			Entity pendulum = Test::AddBoxBody(scene, "Pendulum", glm::vec3(44.0f, 2.5f, 0.0f), glm::vec3(0.05f, 0.5f, 0.05f), BodyType::Dynamic);
			pendulum.AddComponent<ConeJointComponent>(ConeJointComponent{ .Anchor = glm::vec3(0.0f, 0.5f, 0.0f), .Axis = glm::vec3(0.0f, -1.0f, 0.0f), .HalfConeAngle = 20.0f });
			Test::PatchRigidBody(pendulum, [](RigidBodyComponent& body)
			{
				body.InitialLinearVelocity = glm::vec3(2.0f, 0.0f, 1.0f);
			});
			Entity drawer = Test::AddBoxBody(scene, "Drawer", glm::vec3(48.0f, 1.0f, 0.0f), glm::vec3(0.3f, 0.1f, 0.3f), BodyType::Dynamic);
			SixDofJointComponent slide;
			slide.TranslationX = SixDofTranslationAxis{ .Mode = SixDofAxisMode::Fixed };
			slide.TranslationY = SixDofTranslationAxis{ .Mode = SixDofAxisMode::Fixed };
			slide.TranslationZ = SixDofTranslationAxis{ .Mode = SixDofAxisMode::Limited, .LowerLimit = 0.0f, .UpperLimit = 0.4f, .Motor = JointMotorMode::Velocity, .MotorTargetVelocity = 0.3f };
			slide.RotationX = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
			slide.RotationY = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
			slide.RotationZ = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
			drawer.AddComponent<SixDofJointComponent>(slide);
			Entity cart = Test::AddBoxBody(scene, "Cart", glm::vec3(55.0f, 0.5f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
			PathJointComponent track;
			track.Points = { PathJointPoint{ .Position = glm::vec3(0.0f), .Tangent = glm::vec3(0.0f, 0.0f, -3.14f) },
				PathJointPoint{ .Position = glm::vec3(-2.0f, 0.0f, -2.0f), .Tangent = glm::vec3(-3.14f, 0.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(-4.0f, 0.0f, 0.0f), .Tangent = glm::vec3(0.0f, 0.0f, 3.14f) },
				PathJointPoint{ .Position = glm::vec3(-2.0f, 0.0f, 2.0f), .Tangent = glm::vec3(3.14f, 0.0f, 0.0f) } };
			track.Looping = true;
			track.Rotation = PathJointRotation::ToPath;
			track.Motor = JointMotorMode::Velocity;
			track.MotorTargetVelocity = 2.0f;
			cart.AddComponent<PathJointComponent>(track);
			Test::PatchRigidBody(cart, [](RigidBodyComponent& body)
			{
				body.GravityFactor = 0.0f;
			});
		}

		// M69: the mechanisms' hash after MachineTicks ticks with `workerThreads` Jolt threads.
		uint64_t RunMechanisms(uint32_t workerThreads)
		{
			const Test::ScopedWorkerThreadCount threads(workerThreads);
			Test::SceneTestFixture fixture;
			BuildMechanisms(fixture.GetScene());
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture, 1234));
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			Test::RunTicks(**session, MachineTicks);
			// Every joint and coupling is in force at the end (the scene is valid; none breaks).
			for (const std::string_view path : { "/Mesh4", "/TumblerMesh2", "/Winch", "/Sluice", "/Counterweight", "/Leg3/Foot3" })
			{
				CAPTURE(path);
				const std::optional<PhysicsJointReport> report = (*session)->GetPhysics().GetJointInfo((*session)->GetScene().FindEntityByPath(path).GetUUID());
				REQUIRE(report.has_value());
				CHECK(report->Created);
			}
			return (*session)->ComputeStateHash();
		}

		// The machines' hash after MachineTicks ticks with `workerThreads` Jolt threads; `broke`, when given, receives whether
		// the weld broke. It REQUIREs, so callers keep it out of CHECK expressions.
		uint64_t RunMachines(uint32_t workerThreads, bool* broke = nullptr)
		{
			const Test::ScopedWorkerThreadCount threads(workerThreads);
			Test::SceneTestFixture fixture;
			BuildMachines(fixture.GetScene());
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture, 1234));
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			Test::RunTicks(**session, MachineTicks);
			if (broke != nullptr)
				*broke = (*session)->GetScene().FindEntityByPath("/Plank").GetComponent<FixedJointComponent>().Broken;
			return (*session)->ComputeStateHash();
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("PhysicsJoints: a chain, a motored hinge, a limited slider and a breaking weld end in one state with 0, 1 and 8 Jolt threads")
		{
			Test::SetTestCaseTimeLimit(240.0);
			bool broke = false;
			const uint64_t none = RunMachines(0, &broke);
			const uint64_t one = RunMachines(1);
			const uint64_t eight = RunMachines(8);
			const uint64_t again = RunMachines(0);
			CHECK(broke);
			CHECK(one == none);
			CHECK(eight == none);
			CHECK(again == none);
		}

		TEST_CASE("PhysicsJoints: the machines' state hash equals the committed constant in every configuration")
		{
			Test::SetTestCaseTimeLimit(120.0);
			// One committed value for every configuration (§9.1: a configuration-dependent result is a bug).
			const uint64_t hash = RunMachines(PhysicsEngine::GetWorkerThreadCount());
			INFO("machines hash: ", std::format("{:016x}", hash));
			CHECK(hash == CommittedMachinesHash);
		}

		TEST_CASE("PhysicsJoints: a sacristy lock, a funicular, a sluice and a sling end in one state with 0, 1 and 8 Jolt threads")
		{
			Test::SetTestCaseTimeLimit(240.0);
			const uint64_t none = RunMechanisms(0);
			const uint64_t one = RunMechanisms(1);
			const uint64_t eight = RunMechanisms(8);
			const uint64_t again = RunMechanisms(0);
			CHECK(one == none);
			CHECK(eight == none);
			CHECK(again == none);
		}

		TEST_CASE("PhysicsJoints: the mechanisms' state hash equals the committed constant in every configuration")
		{
			Test::SetTestCaseTimeLimit(120.0);
			const uint64_t hash = RunMechanisms(PhysicsEngine::GetWorkerThreadCount());
			INFO("mechanisms hash: ", std::format("{:016x}", hash));
			CHECK(hash == CommittedMechanismsHash);
		}
	}

}
