#include "TestsPCH.h"

#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Core/Hash.h"
#include "Engine/Core/Random.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsEngine.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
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
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// The play session's joints (M37, Docs/Decisions/0054-m37-joints.md decisions 3 to 6 and 9; Architecture §9.10;
// PhysicsSystem.h's M37 paragraph): joints made after their bodies, the authored pose as a hinge's zero, kept frames across
// body rebuilds and frames formed again, in-place changes, CollideConnected, breaking and mending, every body removal
// path, PHYSICS_JOINT_INVALID at run time, the state hash's joint part, two histories stepping alike, and random joints and
// edits never reaching a Jolt assert. Through PlaySession (lockstep ticks, Play mode). M69 (Docs/Decisions/0093-m69-joints-ii.md
// decisions 3D and 3E): the couplings' kept phase (formed after their hinges, kept across a body made again, gone and back
// with their joints, slipped and mended, re-meshed at a teleport), a path's attachment and a pulley's formed length, and the
// M37 cases extended to the twelve types.

namespace Engine {

	namespace {

		// Records pair events and joint breaks in the order they arrive.
		class JointListener final : public IPhysicsEventListener
		{
		public:
			void OnPhysicsEvent(const PhysicsEvent& event) override { Log.emplace_back(event); }
			void OnPhysicsJointBreak(const PhysicsJointBreak& jointBreak) override { Log.emplace_back(jointBreak); }

			[[nodiscard]] std::vector<PhysicsJointBreak> GetBreaks() const
			{
				std::vector<PhysicsJointBreak> breaks;
				for (const auto& entry : Log)
				{
					if (const PhysicsJointBreak* jointBreak = std::get_if<PhysicsJointBreak>(&entry))
						breaks.push_back(*jointBreak);
				}
				return breaks;
			}

			// Whether a collision began between `a` and `b`.
			[[nodiscard]] bool HasCollisionEnter(UUID a, UUID b) const
			{
				return std::any_of(Log.begin(), Log.end(), [a, b](const auto& entry)
				{
					const PhysicsEvent* event = std::get_if<PhysicsEvent>(&entry);
					return event != nullptr && event->Type == PhysicsEventType::CollisionEnter && event->Self == a && event->Other == b;
				});
			}

			std::vector<std::variant<PhysicsEvent, PhysicsJointBreak>> Log{};
		};

		Scope<PlaySession> StartSession(Test::SceneTestFixture& fixture, IPhysicsEventListener* listener = nullptr)
		{
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture));
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			if (listener != nullptr)
				(*session)->GetPhysics().SetEventListener(listener);
			return std::move(*session);
		}

		Entity Find(PlaySession& session, std::string_view path)
		{
			Entity entity = session.GetScene().FindEntityByPath(path);
			REQUIRE(entity.IsValid());
			return entity;
		}

		PhysicsJointReport GetJoint(PlaySession& session, std::string_view path)
		{
			const std::optional<PhysicsJointReport> report = session.GetPhysics().GetJointInfo(Find(session, path).GetUUID());
			REQUIRE(report.has_value());
			return *report;
		}

		// The world rotation angle of `path` about Y, in degrees, from its world rotation (a door turning about Y).
		float GetYawDegrees(PlaySession& session, std::string_view path)
		{
			const glm::quat rotation = TransformSystem::GetWorldRotation(Find(session, path));
			return glm::degrees(2.0f * std::atan2(rotation.y, rotation.w));
		}

		// A 1 m x 2 m door at x = 0.5 hinged about Y on its left edge (x = 0), to the world, with a position motor.
		Entity AddDoor(Scene& scene, float targetAngle)
		{
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(0.5f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f),
				.Axis = glm::vec3(0.0f, 1.0f, 0.0f),
				.UseLimits = true,
				.LowerAngle = -90.0f,
				.UpperAngle = 90.0f,
				.Motor = JointMotorMode::Position,
				.MotorTargetAngle = targetAngle,
				.MotorFrequency = 2.0f });
			return door;
		}

		// A 10 kg box at (1, 3, 0) welded to the world 1 m to its left.
		Entity AddWeldedLoad(Scene& scene, float breakForce)
		{
			Entity load = Test::AddBoxBody(scene, "Load", glm::vec3(1.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			Test::PatchRigidBody(load, [](RigidBodyComponent& body)
			{
				body.Mass = 10.0f;
			});
			load.AddComponent<FixedJointComponent>(FixedJointComponent{ .Anchor = glm::vec3(-1.0f, 0.0f, 0.0f), .BreakForce = breakForce });
			return load;
		}

		// The digest of the physics block alone (PhysicsSystem::AppendStateHash).
		uint64_t HashPhysics(const PlaySession& session)
		{
			XXH64Hasher hasher(0);
			session.GetPhysics().AppendStateHash(hasher);
			return hasher.Digest();
		}

		// A chain of three links on a hinge, a distance joint held at its length (a rod) and a weld, under a static beam: each joint
		// shares a body with the next, so the order Jolt solves them in shows in the result.
		void AddChain(Scene& scene)
		{
			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(2.0f, 0.1f, 0.1f), BodyType::Static);
			Entity previous = beam;
			for (int link = 0; link < 3; ++link)
			{
				Entity entity = Test::AddBoxBody(scene, std::format("Link{}", link), glm::vec3(0.0f, 4.5f - 0.6f * static_cast<float>(link), 0.0f),
					glm::vec3(0.1f, 0.25f, 0.1f), BodyType::Dynamic);
				if (link == 0)
					entity.AddComponent<HingeJointComponent>(HingeJointComponent{ .ConnectedBody = previous.GetUUID(), .Anchor = glm::vec3(0.0f, 0.3f, 0.0f), .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
				else if (link == 1)
					entity.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = previous.GetUUID(),
						.Anchor = glm::vec3(0.0f, 0.25f, 0.0f),
						.ConnectedAnchor = glm::vec3(0.0f, -0.25f, 0.0f),
						.MinDistance = 0.1f,
						.MaxDistance = 0.1f });
				else
					entity.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = previous.GetUUID() });
				Test::PatchRigidBody(entity, [](RigidBodyComponent& body)
				{
					body.InitialLinearVelocity = glm::vec3(1.0f, 0.0f, 0.5f);
				});
				previous = entity;
			}
		}

		// M69: a 1 kg sphere gear of `radius` turning about Z on a HingeJoint to `frame` (the world when invalid), with
		// `hinge` patched in.
		Entity AddGear(Scene& scene, std::string_view name, const glm::vec3& position, float radius, UUID frame = {},
			const std::function<void(HingeJointComponent&)>& hinge = {})
		{
			Entity gear = Test::AddSphereBody(scene, name, position, radius, BodyType::Dynamic);
			HingeJointComponent component{ .ConnectedBody = frame, .Axis = glm::vec3(0.0f, 0.0f, 1.0f) };
			if (hinge)
				hinge(component);
			gear.AddComponent<HingeJointComponent>(component);
			return gear;
		}

		// M69: a GearJoint coupling `first`'s hinge to `second`'s at `ratio`, on an entity of its own.
		Entity AddGearCoupling(Scene& scene, std::string_view name, Entity first, Entity second, float ratio)
		{
			Entity coupling = scene.CreateEntity(name);
			coupling.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = first.GetUUID(), .ConnectedHinge = second.GetUUID(), .Ratio = ratio });
			return coupling;
		}

		// M69: a hinge's angle in radians, unwrapped from its readings after each tick (the branch nearest the last reading:
		// the gears here turn well under half a turn a tick).
		struct HingeTurns
		{
			double Angle = 0.0;
			float Last = 0.0f;

			void Update(float degrees)
			{
				const float radians = degrees * JointDegreesToRadians;
				double moved = static_cast<double>(radians) - static_cast<double>(Last);
				moved -= 2.0 * std::numbers::pi * std::floor(moved / (2.0 * std::numbers::pi) + 0.5);
				Angle += moved;
				Last = radians;
			}
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("PhysicsSystem: joints are made after their bodies, and a hinge's authored pose is its angle 0")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(AddDoor(fixture.GetScene(), 0.0f));
			Scope<PlaySession> session = StartSession(fixture);
			const PhysicsJointReport door = GetJoint(*session, "/Door");
			CHECK(door.Created);
			CHECK_FALSE(door.Broken);
			CHECK(door.Type == PhysicsJointType::Hinge);
			CHECK(door.Body == Find(*session, "/Door").GetUUID());
			CHECK_FALSE(door.Connected.IsValid());
			CHECK(door.Motor == PhysicsJointMotor::Position);
			CHECK(door.Angle == doctest::Approx(0.0).epsilon(1.0e-4));
			Test::RunTicks(*session, 30);
			// Gravity puts no torque on a door turning about Y, so it stays at its zero.
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(0.0).epsilon(1.0e-3));
			CHECK(Test::GetWorldPosition(*session, "/Door").y == doctest::Approx(1.0).epsilon(1.0e-3));
		}

		TEST_CASE("PhysicsJoints: a distance-joint pendulum swings at its analytic period")
		{
			// A small ball on a rigid 2 m rod (MinDistance = MaxDistance) from a static beam, pushed sideways at the bottom: the
			// rod holds the ball's centre, so it swings as a simple pendulum of period 2 pi sqrt(L / g), times 1 + theta^2 / 16 for
			// its amplitude of about 0.07 rad.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(1.0f, 0.1f, 0.1f), BodyType::Static);
			Entity bob = Test::AddSphereBody(scene, "Bob", glm::vec3(0.0f, 3.0f, 0.0f), 0.05f, BodyType::Dynamic);
			Test::PatchRigidBody(bob, [](RigidBodyComponent& body)
			{
				body.LinearDamping = 0.0f;
				body.AngularDamping = 0.0f;
				body.AllowSleeping = false;
				body.InitialLinearVelocity = glm::vec3(0.3f, 0.0f, 0.0f);
			});
			bob.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = beam.GetUUID(), .MinDistance = 2.0f, .MaxDistance = 2.0f });
			Scope<PlaySession> session = StartSession(fixture);

			// The times x crosses 0 going from positive to negative, interpolated within the tick.
			std::vector<double> crossings;
			float previous = Test::GetWorldPosition(*session, "/Bob").x;
			for (uint64_t tick = 1; tick <= 900 && crossings.size() < 3; ++tick)
			{
				Test::RunTicks(*session, 1);
				const float x = Test::GetWorldPosition(*session, "/Bob").x;
				if (previous > 0.0f && x <= 0.0f)
				{
					const double fraction = static_cast<double>(previous) / static_cast<double>(previous - x);
					crossings.push_back((static_cast<double>(tick) - 1.0 + fraction) / 60.0);
				}
				previous = x;
			}
			REQUIRE(crossings.size() == 3);
			const double amplitude = 0.3 / std::sqrt(9.81 * 2.0);
			const double expected = 2.0 * std::numbers::pi * std::sqrt(2.0 / 9.81) * (1.0 + amplitude * amplitude / 16.0);
			CHECK(crossings[1] - crossings[0] == doctest::Approx(expected).epsilon(0.01));
			CHECK(crossings[2] - crossings[1] == doctest::Approx(expected).epsilon(0.01));
			CHECK(GetJoint(*session, "/Bob").Distance == doctest::Approx(2.0).epsilon(0.005));
		}

		TEST_CASE("PhysicsJoints: a motored hinge reaches its target angle and stays within its limits")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(AddDoor(fixture.GetScene(), 45.0f));
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 240);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(45.0).epsilon(0.02));
			// A target beyond the limits drives it to the limit and no further, either way, and a push against the limit holds.
			float largest = 0.0f;
			float smallest = 0.0f;
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.LowerAngle = -30.0f;
				hinge.UpperAngle = 60.0f;
				hinge.MotorTargetAngle = 150.0f;
			});
			for (int tick = 0; tick < 240; ++tick)
			{
				Test::RunTicks(*session, 1);
				largest = std::max(largest, GetJoint(*session, "/Door").Angle);
			}
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(60.0).epsilon(0.02));
			CHECK(largest < 61.0f);
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.MotorTargetAngle = -150.0f;
			});
			for (int tick = 0; tick < 240; ++tick)
			{
				Test::RunTicks(*session, 1);
				smallest = std::min(smallest, GetJoint(*session, "/Door").Angle);
			}
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(-30.0).epsilon(0.02));
			CHECK(smallest > -31.0f);
			static_cast<void>(session->GetPhysics().AddAngularImpulse(Find(*session, "/Door").GetUUID(), glm::vec3(0.0f, -50.0f, 0.0f)));
			Test::RunTicks(*session, 30);
			CHECK(GetJoint(*session, "/Door").Angle > -31.0f);
		}

		TEST_CASE("PhysicsJoints: a velocity-motored slider stops at its limits")
		{
			Test::SceneTestFixture fixture;
			Entity piston = Test::AddBoxBody(fixture.GetScene(), "Piston", glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.5f, 0.25f, 0.25f), BodyType::Dynamic);
			piston.AddComponent<SliderJointComponent>(SliderJointComponent{ .UseLimits = true,
				.LowerLimit = -0.5f,
				.UpperLimit = 1.5f,
				.Motor = JointMotorMode::Velocity,
				.MotorTargetVelocity = 2.0f,
				.MotorMaxForce = 500.0f });
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 10);
			CHECK(session->GetPhysics().GetLinearVelocity(Find(*session, "/Piston").GetUUID()).value_or(glm::vec3(0.0f)).x == doctest::Approx(2.0).epsilon(0.02));
			Test::RunTicks(*session, 110);
			CHECK(GetJoint(*session, "/Piston").Position == doctest::Approx(1.5).epsilon(0.01));
			CHECK(Test::GetWorldPosition(*session, "/Piston").x == doctest::Approx(1.5).epsilon(0.01));
			// Gravity never moves it off its rail.
			CHECK(Test::GetWorldPosition(*session, "/Piston").y == doctest::Approx(2.0).epsilon(0.001));
			Find(*session, "/Piston").Patch<SliderJointComponent>([](SliderJointComponent& slider)
			{
				slider.MotorTargetVelocity = -2.0f;
			});
			Test::RunTicks(*session, 120);
			CHECK(GetJoint(*session, "/Piston").Position == doctest::Approx(-0.5).epsilon(0.02));
			CHECK(Test::GetWorldPosition(*session, "/Piston").x == doctest::Approx(-0.5).epsilon(0.02));
		}

		TEST_CASE("PhysicsJoints: a joint keeps its zero and its limits when its body is created again")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(AddDoor(fixture.GetScene(), 45.0f));
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 240);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(45.0).epsilon(0.02));
			CHECK(GetYawDegrees(*session, "/Door") == doctest::Approx(45.0).epsilon(0.02));

			// A RigidBody change makes the body again: the joint comes back at its kept frames, still reading 45 degrees.
			Test::PatchRigidBody(Find(*session, "/Door"), [](RigidBodyComponent& body)
			{
				body.Mass = 2.0f;
			});
			Test::RunTicks(*session, 1);
			CHECK(GetJoint(*session, "/Door").Created);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(45.0).epsilon(0.02));
			// Its zero is where it was authored: a target of 0 turns it back to its authored pose.
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.MotorTargetAngle = 0.0f;
			});
			Test::RunTicks(*session, 240);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(0.0).epsilon(0.5));
			CHECK(std::abs(GetYawDegrees(*session, "/Door")) < 0.5f);
			// And its limits are where they were: a target beyond the upper limit (90 degrees from the authored pose) stops there.
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.MotorTargetAngle = 120.0f;
				hinge.UpperAngle = 60.0f;
			});
			Test::PatchRigidBody(Find(*session, "/Door"), [](RigidBodyComponent& body)
			{
				body.Mass = 3.0f;
			});
			Test::RunTicks(*session, 240);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(60.0).epsilon(0.02));
			CHECK(GetYawDegrees(*session, "/Door") == doctest::Approx(60.0).epsilon(0.02));
		}

		TEST_CASE("PhysicsSystem: a new Anchor forms a joint's frames again from that moment's poses")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(AddDoor(fixture.GetScene(), 30.0f));
			Scope<PlaySession> session = StartSession(fixture);
			// Turned to 30 degrees, a new Anchor forms the frames again from that pose: it is the new zero, where the motor holds
			// it.
			Test::RunTicks(*session, 240);
			CHECK(GetYawDegrees(*session, "/Door") == doctest::Approx(30.0).epsilon(0.03));
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Anchor = glm::vec3(-0.5f, 0.5f, 0.0f);
				hinge.MotorTargetAngle = 0.0f;
			});
			Test::RunTicks(*session, 120);
			CHECK(std::abs(GetJoint(*session, "/Door").Angle) < 0.5f);
			CHECK(GetYawDegrees(*session, "/Door") == doctest::Approx(30.0).epsilon(0.03));
		}

		TEST_CASE("PhysicsSystem: a motor target written every tick drives the live joint")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(AddDoor(fixture.GetScene(), 0.0f));
			Scope<PlaySession> session = StartSession(fixture);
			// A target that sweeps from 0 to 60 degrees over a second, written before every tick, as a script's OnFixedUpdate.
			for (int tick = 0; tick < 60; ++tick)
			{
				Find(*session, "/Door").Patch<HingeJointComponent>([tick](HingeJointComponent& hinge)
				{
					hinge.MotorTargetAngle = static_cast<float>(tick);
				});
				Test::RunTicks(*session, 1);
			}
			Test::RunTicks(*session, 180);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(59.0).epsilon(0.02));
			// The motor's target velocity and mode change in place as well.
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = -30.0f;
			});
			Test::RunTicks(*session, 60);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(29.0).epsilon(0.05));
		}

		TEST_CASE("PhysicsJoints: a weld breaks above its BreakForce and holds below it")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(AddWeldedLoad(fixture.GetScene(), 150.0f));
			Scope<PlaySession> session = StartSession(fixture);
			// The weld carries the 10 kg load's 98.1 N, below its 150 N (its first steps' peak included): it holds.
			Test::RunTicks(*session, 120);
			CHECK(session->GetPhysics().GetLastJointBreaks().empty());
			CHECK(GetJoint(*session, "/Load").Created);
			CHECK(GetJoint(*session, "/Load").Force == doctest::Approx(98.1).epsilon(0.02));
			CHECK_FALSE(Find(*session, "/Load").GetComponent<FixedJointComponent>().Broken);
			CHECK(Test::GetWorldPosition(*session, "/Load").y == doctest::Approx(3.0).epsilon(0.002));
			// At 50 N, below its load, it breaks at the next step, and the load falls.
			Find(*session, "/Load").Patch<FixedJointComponent>([](FixedJointComponent& weld)
			{
				weld.BreakForce = 50.0f;
			});
			Test::RunTicks(*session, 1);
			REQUIRE(session->GetPhysics().GetLastJointBreaks().size() == 1);
			CHECK(session->GetPhysics().GetLastJointBreaks()[0].Force == doctest::Approx(98.1).epsilon(0.02));
			CHECK(Find(*session, "/Load").GetComponent<FixedJointComponent>().Broken);
			Test::RunTicks(*session, 30);
			CHECK(Test::GetWorldPosition(*session, "/Load").y < 2.5f);
		}

		TEST_CASE("PhysicsSystem: a broken joint writes Broken, its break reaches the listener after the pair events, and Broken written false mends it")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddWeldedLoad(scene, 150.0f));
			// A weld that breaks at the first step, and a trigger a ball starts inside, which enters at the same PostStep.
			Entity flimsy = Test::AddBoxBody(scene, "Flimsy", glm::vec3(10.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			flimsy.AddComponent<FixedJointComponent>(FixedJointComponent{ .BreakForce = 0.01f });
			Entity zone = Test::AddBoxBody(scene, "Zone", glm::vec3(20.0f, 3.0f, 0.0f), glm::vec3(1.0f), std::nullopt);
			zone.Patch<BoxColliderComponent>([](BoxColliderComponent& box)
			{
				box.IsTrigger = true;
			});
			static_cast<void>(Test::AddSphereBody(scene, "Ball", glm::vec3(20.0f, 3.0f, 0.0f), 0.25f, BodyType::Dynamic));

			JointListener listener;
			Scope<PlaySession> session = StartSession(fixture, &listener);
			Test::RunTicks(*session, 1);
			const std::vector<PhysicsJointBreak> first = listener.GetBreaks();
			REQUIRE(first.size() == 1);
			CHECK(first[0].Joint == Find(*session, "/Flimsy").GetUUID());
			CHECK(first[0].Tick == 0);
			CHECK(first[0].Force > 0.01f);
			// The break is delivered after every pair event of its PostStep.
			REQUIRE(listener.Log.size() >= 2);
			CHECK(std::holds_alternative<PhysicsEvent>(listener.Log.front()));
			CHECK(std::holds_alternative<PhysicsJointBreak>(listener.Log.back()));
			CHECK(session->GetPhysics().GetLastJointBreaks().size() == 1);
			CHECK(Find(*session, "/Flimsy").GetComponent<FixedJointComponent>().Broken);
			CHECK_FALSE(GetJoint(*session, "/Flimsy").Created);
			CHECK(GetJoint(*session, "/Flimsy").Broken);

			// The load's weld carries about 98 N, below its 150 N: it holds.
			Test::RunTicks(*session, 60);
			CHECK(session->GetPhysics().GetLastJointBreaks().empty());
			CHECK(GetJoint(*session, "/Load").Created);
			CHECK(GetJoint(*session, "/Load").Force == doctest::Approx(98.1).epsilon(0.02));
			CHECK(Test::GetWorldPosition(*session, "/Load").y == doctest::Approx(3.0).epsilon(0.002));
			// At 50 N it breaks at the next step, and the load falls.
			Find(*session, "/Load").Patch<FixedJointComponent>([](FixedJointComponent& weld)
			{
				weld.BreakForce = 50.0f;
			});
			Test::RunTicks(*session, 1);
			const std::span<const PhysicsJointBreak> broke = session->GetPhysics().GetLastJointBreaks();
			REQUIRE(broke.size() == 1);
			CHECK(broke[0].Joint == Find(*session, "/Load").GetUUID());
			CHECK(broke[0].Force == doctest::Approx(98.1).epsilon(0.02));
			CHECK(broke[0].Tick == 61);
			CHECK(Find(*session, "/Load").GetComponent<FixedJointComponent>().Broken);
			CHECK(listener.GetBreaks().size() == 2);
			Test::RunTicks(*session, 10);
			const float fallen = Test::GetWorldPosition(*session, "/Load").y;
			CHECK(fallen < 2.9f);

			// Broken written false mends it at its kept frames: the solver pulls the load back to where it was welded.
			Find(*session, "/Load").Patch<FixedJointComponent>([](FixedJointComponent& weld)
			{
				weld.Broken = false;
				weld.BreakForce = 0.0f;
			});
			// Jolt's position correction closes the gap gradually (Docs/Backlog.md §6): it is less than half as wide 300 ticks later.
			Test::RunTicks(*session, 300);
			CHECK(GetJoint(*session, "/Load").Created);
			const glm::vec3 mended = Test::GetWorldPosition(*session, "/Load");
			CHECK(mended.y > fallen);
			CHECK(3.0f - mended.y < 0.5f * (3.0f - fallen));
			CHECK(mended.x == doctest::Approx(1.0).epsilon(0.01));
		}

		TEST_CASE("PhysicsSystem: a joint's two bodies collide only while CollideConnected is set, with no collision event between them before")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			Entity a = Test::AddBoxBody(scene, "A", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Entity b = Test::AddBoxBody(scene, "B", glm::vec3(0.6f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			b.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = a.GetUUID(), .MinDistance = 0.0f, .MaxDistance = 10.0f });
			JointListener listener;
			Scope<PlaySession> session = StartSession(fixture, &listener);
			Test::RunTicks(*session, 30);
			const UUID first = Find(*session, "/A").GetUUID();
			const UUID second = Find(*session, "/B").GetUUID();
			CHECK_FALSE(listener.HasCollisionEnter(first, second));
			CHECK_FALSE(listener.HasCollisionEnter(second, first));
			// The boxes still overlap: nothing pushed them apart.
			CHECK(Test::GetWorldPosition(*session, "/B").x - Test::GetWorldPosition(*session, "/A").x < 0.7f);

			Find(*session, "/B").Patch<DistanceJointComponent>([](DistanceJointComponent& joint)
			{
				joint.CollideConnected = true;
			});
			Test::RunTicks(*session, 30);
			CHECK(listener.HasCollisionEnter(first, second));
			CHECK(Test::GetWorldPosition(*session, "/B").x - Test::GetWorldPosition(*session, "/A").x > 0.95f);
		}

		TEST_CASE("PhysicsJoints: every path that removes a jointed body removes its joints first")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			Entity b = Test::AddBoxBody(scene, "B", glm::vec3(1.5f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			b.AddComponent<FixedJointComponent>();
			Entity a = Test::AddBoxBody(scene, "A", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			a.AddComponent<HingeJointComponent>(HingeJointComponent{ .ConnectedBody = b.GetUUID(), .Anchor = glm::vec3(0.75f, 0.0f, 0.0f), .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 10);
			REQUIRE(GetJoint(*session, "/A").Created);
			REQUIRE(GetJoint(*session, "/B").Created);

			SUBCASE("a RigidBody change makes the body and its joints again")
			{
				Test::PatchRigidBody(Find(*session, "/A"), [](RigidBodyComponent& body)
				{
					body.Mass = 2.0f;
				});
				Test::RunTicks(*session, 30);
				CHECK(GetJoint(*session, "/A").Created);
				// A swings about the hinge, 0.75 m from its centre, at B's left edge, wherever B's weld lets B sag.
				const std::optional<PhysicsBodyReport> holder = session->GetPhysics().GetBodyInfo(Find(*session, "/B").GetUUID());
				REQUIRE(holder.has_value());
				const glm::vec3 hinge = holder->Pose.Position + holder->Pose.Rotation * glm::vec3(-0.75f, 0.0f, 0.0f);
				CHECK(glm::length(Test::GetWorldPosition(*session, "/A") - hinge) == doctest::Approx(0.75).epsilon(0.02));
			}
			SUBCASE("a body refused after an edit loses its joints until it is accepted again")
			{
				const Test::ExpectLog refused(LogLevel::Error, "PHYSICS_ALL_DOFS_LOCKED");
				Test::PatchRigidBody(Find(*session, "/A"), [](RigidBodyComponent& body)
				{
					body.LockTranslation = glm::bvec3(true);
					body.LockRotation = glm::bvec3(true);
				});
				Test::RunTicks(*session, 30);
				CHECK_FALSE(GetJoint(*session, "/A").Created);
				CHECK(GetJoint(*session, "/B").Created);
				Test::PatchRigidBody(Find(*session, "/A"), [](RigidBodyComponent& body)
				{
					body.LockTranslation = glm::bvec3(false);
					body.LockRotation = glm::bvec3(false);
				});
				Test::RunTicks(*session, 30);
				CHECK(GetJoint(*session, "/A").Created);
			}
			SUBCASE("a disabled body's joints go at the flush and come back at their kept frames")
			{
				Find(*session, "/A").SetActive(false);
				Test::RunTicks(*session, 30);
				CHECK_FALSE(GetJoint(*session, "/A").Created);
				Find(*session, "/A").SetActive(true);
				Test::RunTicks(*session, 30);
				CHECK(GetJoint(*session, "/A").Created);
				// The connected end disabled takes the joint away too, without a diagnostic.
				Find(*session, "/B").SetActive(false);
				Test::RunTicks(*session, 30);
				CHECK_FALSE(GetJoint(*session, "/A").Created);
				CHECK_FALSE(GetJoint(*session, "/B").Created);
				Find(*session, "/B").SetActive(true);
				Test::RunTicks(*session, 30);
				CHECK(GetJoint(*session, "/A").Created);
				CHECK(GetJoint(*session, "/B").Created);
			}
			SUBCASE("a destroyed body's joints go at the flush")
			{
				const UUID id = Find(*session, "/A").GetUUID();
				session->GetScene().DestroyEntity(Find(*session, "/A"));
				Test::RunTicks(*session, 30);
				CHECK_FALSE(session->GetPhysics().GetJointInfo(id).has_value());
				CHECK(GetJoint(*session, "/B").Created);
				// A destroyed connected end leaves its joint naming no entity.
				Entity c = Test::AddBoxBody(session->GetScene(), "C", glm::vec3(-2.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
				c.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = Find(*session, "/B").GetUUID() });
				Test::RunTicks(*session, 10);
				CHECK(GetJoint(*session, "/C").Created);
				const Test::ExpectLog dangling(LogLevel::Error, "PHYSICS_JOINT_INVALID");
				session->GetScene().DestroyEntity(Find(*session, "/B"));
				Test::RunTicks(*session, 30);
				CHECK_FALSE(GetJoint(*session, "/C").Created);
			}
			SUBCASE("a coupling goes before the joints it names, whichever path removes them")
			{
				// M69: two gears meshed, then one gear's body made again, the other's entity destroyed, and the session's end.
				Scene& runtime = session->GetScene();
				Entity first = AddGear(runtime, "First", glm::vec3(4.0f, 3.0f, 0.0f), 0.2f, UUID(), [](HingeJointComponent& hinge)
				{
					hinge.Motor = JointMotorMode::Velocity;
					hinge.MotorTargetVelocity = 90.0f;
				});
				Entity second = AddGear(runtime, "Second", glm::vec3(5.0f, 3.0f, 0.0f), 0.2f);
				static_cast<void>(AddGearCoupling(runtime, "Mesh", second, first, -1.0f));
				Test::RunTicks(*session, 10);
				REQUIRE(GetJoint(*session, "/Mesh").Created);
				Test::PatchRigidBody(Find(*session, "/Second"), [](RigidBodyComponent& body)
				{
					body.Mass = 2.0f;
				});
				Test::RunTicks(*session, 10);
				CHECK(GetJoint(*session, "/Mesh").Created);
				// Its named hinge gone, the coupling names nothing: one PHYSICS_JOINT_INVALID ("hinge"), as M37's joint whose
				// connected entity is destroyed reports.
				const Test::ExpectLog dangling(LogLevel::Error, "PHYSICS_JOINT_INVALID");
				session->GetScene().DestroyEntity(Find(*session, "/Second"));
				Test::RunTicks(*session, 10);
				CHECK_FALSE(GetJoint(*session, "/Mesh").Created);
				CHECK(GetJoint(*session, "/First").Created);
				const uint32_t worlds = PhysicsEngine::GetLiveWorldCount();
				session.reset();
				CHECK(PhysicsEngine::GetLiveWorldCount() == worlds - 1);
			}
			SUBCASE("the session's end destroys the joints before the bodies")
			{
				// PhysicsWorld::DestroyBody destroys a body's joints first ("PhysicsWorld: destroying a body destroys its joints
				// first, and their handles go invalid"), and the session destroys every joint before its bodies: its end leaves
				// none of its three bodies and no world behind.
				const uint32_t bodies = PhysicsEngine::GetLiveBodyCount();
				const uint32_t worlds = PhysicsEngine::GetLiveWorldCount();
				REQUIRE(bodies >= 3);
				REQUIRE(worlds >= 1);
				session.reset();
				CHECK(PhysicsEngine::GetLiveBodyCount() == bodies - 3);
				CHECK(PhysicsEngine::GetLiveWorldCount() == worlds - 1);
			}
		}

		TEST_CASE("PhysicsSystem: a joint that cannot be made raises PHYSICS_JOINT_INVALID once, and its body simulates unjoined")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f) });
			Test::RecordingPhysicsListener listener;
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			Scope<PlaySession> session = StartSession(fixture, &listener);
			Test::RunTicks(*session, 30);
			const std::span<const PhysicsDiagnostic> diagnostics = session->GetPhysics().GetDiagnostics();
			const auto found = std::count_if(diagnostics.begin(), diagnostics.end(), [](const PhysicsDiagnostic& diagnostic)
			{
				return diagnostic.Code == PhysicsJointInvalidCode && diagnostic.Subject == "axis";
			});
			CHECK(found == 1);
			CHECK(invalid.GetMatchCount() == 1);
			CHECK_FALSE(GetJoint(*session, "/Door").Created);
			CHECK(Test::GetWorldPosition(*session, "/Door").y < 2.0f);
			// Mended by a valid axis, the joint is made where the body is now, and holds it.
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Axis = glm::vec3(0.0f, 0.0f, 1.0f);
			});
			Test::RunTicks(*session, 1);
			const float y = Test::GetWorldPosition(*session, "/Door").y;
			Test::RunTicks(*session, 30);
			CHECK(GetJoint(*session, "/Door").Created);
			CHECK(Test::GetWorldPosition(*session, "/Door").y == doctest::Approx(y).epsilon(0.002));
		}

		TEST_CASE("PhysicsSystem: the state hash's joint part holds each joint's kept frames, and nothing without a joint")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(Test::AddBoxBody(fixture.GetScene(), "Post", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.25f), BodyType::Static));
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 1);
			const uint64_t without = HashPhysics(*session);
			// A static post welded to the world moves nothing: what the joint adds to the block is its kept frames.
			Find(*session, "/Post").AddComponent<FixedJointComponent>(FixedJointComponent{ .Anchor = glm::vec3(0.0f, 0.5f, 0.0f) });
			Test::RunTicks(*session, 1);
			REQUIRE(GetJoint(*session, "/Post").Created);
			const uint64_t with = HashPhysics(*session);
			CHECK(with != without);
			// Broken, the joint keeps its frames (it mends at them), so the part stays.
			Find(*session, "/Post").Patch<FixedJointComponent>([](FixedJointComponent& weld)
			{
				weld.Broken = true;
			});
			Test::RunTicks(*session, 1);
			CHECK_FALSE(GetJoint(*session, "/Post").Created);
			CHECK(HashPhysics(*session) == with);
			// Removed, its frames go.
			Find(*session, "/Post").RemoveComponent<FixedJointComponent>();
			Test::RunTicks(*session, 1);
			CHECK(HashPhysics(*session) == without);

			// M69: each new type's kept state, on static bodies (nothing moves): a point joint's frames, a path's points and
			// fraction, a pulley's fixed points and formed length, a coupling's phase over two static gears.
			Scene& runtime = session->GetScene();
			Entity left = Test::AddBoxBody(runtime, "Left", glm::vec3(-2.0f, 1.0f, 0.0f), glm::vec3(0.25f), BodyType::Static);
			Entity right = Test::AddBoxBody(runtime, "Right", glm::vec3(2.0f, 1.0f, 0.0f), glm::vec3(0.25f), BodyType::Static);
			left.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
			right.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
			Test::RunTicks(*session, 1);
			const uint64_t hinges = HashPhysics(*session);
			const auto addsAndGoes = [&session, hinges](const std::function<void(Entity)>& add, const std::function<void(Entity)>& remove, std::string_view path)
			{
				CAPTURE(path);
				add(Find(*session, path));
				Test::RunTicks(*session, 1);
				REQUIRE(GetJoint(*session, path).Created);
				CHECK(HashPhysics(*session) != hinges);
				remove(Find(*session, path));
				Test::RunTicks(*session, 1);
				CHECK(HashPhysics(*session) == hinges);
			};
			Entity mesh = runtime.CreateEntity("Mesh");
			static_cast<void>(mesh);
			addsAndGoes([&left, &right](Entity entity)
			{
				entity.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = left.GetUUID(), .ConnectedHinge = right.GetUUID(), .Ratio = -2.0f });
			}, [](Entity entity)
			{
				entity.RemoveComponent<GearJointComponent>();
			}, "/Mesh");
			addsAndGoes([](Entity entity)
			{
				entity.AddComponent<PointJointComponent>();
			}, [](Entity entity)
			{
				entity.RemoveComponent<PointJointComponent>();
			}, "/Post");
			addsAndGoes([](Entity entity)
			{
				entity.AddComponent<PathJointComponent>();
			}, [](Entity entity)
			{
				entity.RemoveComponent<PathJointComponent>();
			}, "/Post");
			addsAndGoes([&left](Entity entity)
			{
				entity.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = left.GetUUID(), .FixedPoint = glm::vec3(0.0f, 2.0f, 0.0f), .ConnectedFixedPoint = glm::vec3(-2.0f, 2.0f, 0.0f) });
			}, [](Entity entity)
			{
				entity.RemoveComponent<PulleyJointComponent>();
			}, "/Post");
			// A coupling broken keeps nothing: mended, it meshes where its gears are.
			Find(*session, "/Mesh").AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = left.GetUUID(), .ConnectedHinge = right.GetUUID(), .Ratio = -2.0f });
			Test::RunTicks(*session, 1);
			const uint64_t meshed = HashPhysics(*session);
			CHECK(meshed != hinges);
			Find(*session, "/Mesh").Patch<GearJointComponent>([](GearJointComponent& gear)
			{
				gear.Broken = true;
			});
			Test::RunTicks(*session, 1);
			CHECK_FALSE(GetJoint(*session, "/Mesh").Created);
			CHECK(HashPhysics(*session) == hinges);
		}

		TEST_CASE("PhysicsJoints: one state reached through two histories steps identically")
		{
			// History B removes the first link's joint and adds it back before the first step, so Jolt holds it last; the
			// joints' priorities (their entities' ranks in UUID order) keep the solve order, so both reach one state.
			const auto run = [](bool readd)
			{
				Test::SceneTestFixture fixture;
				AddChain(fixture.GetScene());
				// M69: a driven gear meshed with another, whose coupling history B also removes and adds back.
				Entity driver = AddGear(fixture.GetScene(), "Driver", glm::vec3(3.0f, 2.0f, 0.0f), 0.2f, UUID(), [](HingeJointComponent& hinge)
				{
					hinge.Motor = JointMotorMode::Velocity;
					hinge.MotorTargetVelocity = 200.0f;
				});
				Entity driven = AddGear(fixture.GetScene(), "Driven", glm::vec3(3.6f, 2.0f, 0.0f), 0.2f);
				static_cast<void>(AddGearCoupling(fixture.GetScene(), "Mesh", driven, driver, -1.5f));
				Scope<PlaySession> session = StartSession(fixture);
				if (readd)
				{
					Entity mesh = Find(*session, "/Mesh");
					const GearJointComponent gear = mesh.GetComponent<GearJointComponent>();
					mesh.RemoveComponent<GearJointComponent>();
					session->GetPhysics().SynchronizeBodies();
					mesh.AddComponent<GearJointComponent>(gear);
					// The joint made first (the smallest entity UUID): Jolt moves the last joint into its place when it goes, and
					// holds it last when it comes back.
					Entity first = Find(*session, "/Link0");
					for (const std::string_view path : { "/Link1", "/Link2" })
					{
						if (Find(*session, path).GetUUID() < first.GetUUID())
							first = Find(*session, path);
					}
					if (first.HasComponent<HingeJointComponent>())
					{
						const HingeJointComponent hinge = first.GetComponent<HingeJointComponent>();
						first.RemoveComponent<HingeJointComponent>();
						session->GetPhysics().SynchronizeBodies();
						first.AddComponent<HingeJointComponent>(hinge);
					}
					else if (first.HasComponent<DistanceJointComponent>())
					{
						const DistanceJointComponent rod = first.GetComponent<DistanceJointComponent>();
						first.RemoveComponent<DistanceJointComponent>();
						session->GetPhysics().SynchronizeBodies();
						first.AddComponent<DistanceJointComponent>(rod);
					}
					else
					{
						const FixedJointComponent weld = first.GetComponent<FixedJointComponent>();
						first.RemoveComponent<FixedJointComponent>();
						session->GetPhysics().SynchronizeBodies();
						first.AddComponent<FixedJointComponent>(weld);
					}
				}
				Test::RunTicks(*session, 120);
				return session->ComputeStateHash();
			};
			const uint64_t once = run(false);
			const uint64_t twice = run(true);
			CHECK(once == twice);
		}

		TEST_CASE("PhysicsSystem: random joints and edits never reach a Jolt assert")
		{
			// Random joints of every type with every field drawn wild, between random bodies, and random edits each tick: the
			// world refuses what Jolt would assert on (a PHYSICS_JOINT_INVALID diagnostic), and nothing else happens. M69: the
			// twelve types, a coupling naming any body's entity (whatever joint it holds, if any).
			Random random(0x10147);
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			std::vector<Entity> bodies;
			for (int index = 0; index < 8; ++index)
			{
				const BodyType type = index % 4 == 0 ? BodyType::Static : (index % 4 == 1 ? BodyType::Kinematic : BodyType::Dynamic);
				bodies.push_back(Test::AddBoxBody(scene, std::format("Body{}", index), glm::vec3(static_cast<float>(index), 2.0f, 0.0f), glm::vec3(0.3f), type));
			}
			const auto pick = [&random](int64_t last)
			{
				return static_cast<int>(random.RangeInt(0, last));
			};
			const auto wild = [&random, &pick]()
			{
				const int kind = pick(5);
				if (kind == 0)
					return 0.0f;
				if (kind == 1)
					return static_cast<float>(-random.RangeDouble(0.0, 1.0e6));
				if (kind == 2)
					return static_cast<float>(random.RangeDouble(0.0, 1.0e12));
				return static_cast<float>(random.RangeDouble(-2.0, 2.0));
			};
			const auto connect = [&pick, &bodies]()
			{
				const int chosen = pick(static_cast<int64_t>(bodies.size()));
				return chosen == static_cast<int>(bodies.size()) ? UUID() : bodies[static_cast<size_t>(chosen)].GetUUID();
			};
			// M69: a path of 1 to 3 points drawn wild (degenerate ones among them), and a whole number of solver steps, at times
			// past Jolt's 255.
			const auto wildPoints = [&pick, &wild]()
			{
				std::vector<PathJointPoint> points;
				const int count = 1 + pick(2);
				for (int index = 0; index < count; ++index)
				{
					points.push_back(PathJointPoint{ .Position = glm::vec3(wild(), wild(), wild()),
						.Tangent = pick(3) == 0 ? glm::vec3(0.0f) : glm::vec3(wild(), wild(), wild()),
						.Normal = glm::vec3(wild(), wild(), wild()) });
				}
				return points;
			};
			const auto wildSteps = [&pick]()
			{
				return static_cast<uint32_t>(pick(300));
			};
			const auto addJoint = [&random, &pick, &wild, &connect, &wildPoints, &wildSteps](Entity entity)
			{
				switch (pick(11))
				{
					case 0:
						entity.AddComponent<HingeJointComponent>(HingeJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.Axis = glm::vec3(wild(), wild(), wild()),
							.UseLimits = random.NextBool(),
							.LowerAngle = -std::abs(wild()),
							.UpperAngle = std::abs(wild()),
							.MaxFrictionTorque = wild(),
							.Motor = static_cast<JointMotorMode>(pick(2)),
							.MotorTargetVelocity = wild(),
							.MotorTargetAngle = wild(),
							.MotorMaxTorque = wild(),
							.MotorFrequency = wild(),
							.MotorDamping = wild(),
							.CollideConnected = random.NextBool(),
							.BreakForce = std::abs(wild()),
							.BreakTorque = std::abs(wild()),
							.LimitFrequency = std::abs(wild()),
							.LimitDamping = wild(),
							.MotorDirection = static_cast<JointMotorDirection>(pick(2)),
							.VelocitySteps = wildSteps(),
							.PositionSteps = wildSteps() });
						break;
					case 1:
						entity.AddComponent<SliderJointComponent>(SliderJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.Axis = glm::vec3(wild(), wild(), wild()),
							.UseLimits = random.NextBool(),
							.LowerLimit = -std::abs(wild()),
							.UpperLimit = std::abs(wild()),
							.MaxFrictionForce = wild(),
							.Motor = static_cast<JointMotorMode>(pick(2)),
							.MotorTargetVelocity = wild(),
							.MotorTargetPosition = wild(),
							.MotorMaxForce = wild(),
							.MotorFrequency = wild(),
							.MotorDamping = wild(),
							.LimitFrequency = std::abs(wild()),
							.LimitDamping = wild(),
							.MotorDirection = static_cast<JointMotorDirection>(pick(2)),
							.VelocitySteps = wildSteps() });
						break;
					case 2:
						entity.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.ConnectedAnchor = glm::vec3(wild(), wild(), wild()),
							.MinDistance = wild(),
							.MaxDistance = wild(),
							.Frequency = wild(),
							.Damping = wild(),
							.BreakForce = std::abs(wild()) });
						break;
					case 3:
						entity.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.BreakForce = std::abs(wild()),
							.BreakTorque = std::abs(wild()) });
						break;
					// M69: the eight new types, every field drawn wild.
					case 4:
						entity.AddComponent<PointJointComponent>(PointJointComponent{ .ConnectedBody = connect(), .Anchor = glm::vec3(wild(), wild(), wild()), .BreakForce = std::abs(wild()), .PositionSteps = wildSteps() });
						break;
					case 5:
						entity.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.SwingType = static_cast<JointSwingType>(pick(1)),
							.NormalHalfConeAngle = wild() * 200.0f,
							.PlaneHalfConeAngle = wild() * 200.0f,
							.TwistMinAngle = wild() * 200.0f,
							.TwistMaxAngle = wild() * 200.0f,
							.MaxFrictionTorque = wild(),
							.SwingMotor = static_cast<JointMotorMode>(pick(2)),
							.TwistMotor = static_cast<JointMotorMode>(pick(2)),
							.MotorTargetRotation = glm::quat(wild(), wild(), wild(), wild()),
							.MotorTargetAngularVelocity = glm::vec3(wild(), wild(), wild()),
							.MotorMaxTorque = wild(),
							.MotorFrequency = wild(),
							.MotorDamping = wild(),
							.BreakTorque = std::abs(wild()) });
						break;
					case 6:
						entity.AddComponent<ConeJointComponent>(ConeJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.Axis = glm::vec3(wild(), wild(), wild()),
							.HalfConeAngle = wild() * 200.0f });
						break;
					case 7:
					{
						const auto translation = [&pick, &wild]()
						{
							return SixDofTranslationAxis{ .Mode = static_cast<SixDofAxisMode>(pick(2)),
								.LowerLimit = wild(),
								.UpperLimit = wild(),
								.LimitFrequency = wild(),
								.LimitDamping = wild(),
								.MaxFriction = wild(),
								.Motor = static_cast<JointMotorMode>(pick(2)),
								.MotorDirection = static_cast<JointMotorDirection>(pick(2)),
								.MotorTargetVelocity = wild(),
								.MotorTargetPosition = wild() };
						};
						const auto rotation = [&pick, &wild]()
						{
							return SixDofRotationAxis{ .Mode = static_cast<SixDofAxisMode>(pick(2)),
								.LowerAngle = wild() * 200.0f,
								.UpperAngle = wild() * 200.0f,
								.MaxFriction = wild(),
								.Motor = static_cast<JointMotorMode>(pick(2)),
								.MotorDirection = static_cast<JointMotorDirection>(pick(2)),
								.MotorTargetVelocity = wild(),
								.MotorTargetAngle = wild() * 200.0f };
						};
						entity.AddComponent<SixDofJointComponent>(SixDofJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.SwingType = static_cast<JointSwingType>(pick(1)),
							.TranslationX = translation(),
							.TranslationY = translation(),
							.TranslationZ = translation(),
							.RotationX = rotation(),
							.RotationY = rotation(),
							.RotationZ = rotation(),
							.MotorMaxForce = wild(),
							.MotorMaxTorque = wild(),
							.MotorFrequency = wild(),
							.MotorDamping = wild() });
						break;
					}
					case 8:
						entity.AddComponent<PathJointComponent>(PathJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.Points = wildPoints(),
							.Looping = random.NextBool(),
							.Rotation = static_cast<PathJointRotation>(pick(5)),
							.MaxFrictionForce = wild(),
							.Motor = static_cast<JointMotorMode>(pick(2)),
							.MotorDirection = static_cast<JointMotorDirection>(pick(2)),
							.MotorTargetVelocity = wild(),
							.MotorTargetPosition = wild() * 100.0f,
							.MotorMaxForce = wild(),
							.MotorFrequency = wild(),
							.MotorDamping = wild() });
						break;
					case 9:
						entity.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = connect(),
							.Anchor = glm::vec3(wild(), wild(), wild()),
							.ConnectedAnchor = glm::vec3(wild(), wild(), wild()),
							.FixedPoint = glm::vec3(wild(), wild(), wild()),
							.ConnectedFixedPoint = glm::vec3(wild(), wild(), wild()),
							.Ratio = wild(),
							.MinLength = wild(),
							.MaxLength = pick(1) == 0 ? -1.0f : wild() });
						break;
					case 10:
						// Small ratios too (the W69.1 review's watch item: a light second body at |Ratio| near 0.01).
						entity.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = connect(), .ConnectedHinge = connect(), .Ratio = random.NextBool() ? wild() : static_cast<float>(random.RangeDouble(-0.012, 0.012)), .BreakTorque = std::abs(wild()) });
						break;
					default:
						entity.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = connect(), .Slider = connect(), .MetresPerTurn = wild(), .BreakForce = std::abs(wild()) });
						break;
				}
			};
			const auto removeJoints = [](Entity entity)
			{
				if (entity.HasComponent<HingeJointComponent>())
					entity.RemoveComponent<HingeJointComponent>();
				if (entity.HasComponent<SliderJointComponent>())
					entity.RemoveComponent<SliderJointComponent>();
				if (entity.HasComponent<DistanceJointComponent>())
					entity.RemoveComponent<DistanceJointComponent>();
				if (entity.HasComponent<FixedJointComponent>())
					entity.RemoveComponent<FixedJointComponent>();
				// M69.
				if (entity.HasComponent<PointJointComponent>())
					entity.RemoveComponent<PointJointComponent>();
				if (entity.HasComponent<SwingTwistJointComponent>())
					entity.RemoveComponent<SwingTwistJointComponent>();
				if (entity.HasComponent<ConeJointComponent>())
					entity.RemoveComponent<ConeJointComponent>();
				if (entity.HasComponent<SixDofJointComponent>())
					entity.RemoveComponent<SixDofJointComponent>();
				if (entity.HasComponent<PathJointComponent>())
					entity.RemoveComponent<PathJointComponent>();
				if (entity.HasComponent<PulleyJointComponent>())
					entity.RemoveComponent<PulleyJointComponent>();
				if (entity.HasComponent<GearJointComponent>())
					entity.RemoveComponent<GearJointComponent>();
				if (entity.HasComponent<RackAndPinionJointComponent>())
					entity.RemoveComponent<RackAndPinionJointComponent>();
			};
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			const Test::ExpectLog locked(LogLevel::Error, "PHYSICS_");
			Scope<PlaySession> session = StartSession(fixture);
			Scene& runtime = session->GetScene();
			// Added in the runtime scene directly, past the registry's ranges, as only the world's own checks stand there.
			for (const Entity body : bodies)
				addJoint(runtime.FindEntityByID(body.GetUUID()));
			for (int tick = 0; tick < 120; ++tick)
			{
				const std::vector<UUID> order(runtime.GetCanonicalOrder().begin(), runtime.GetCanonicalOrder().end());
				Entity entity = runtime.FindEntityByID(order[static_cast<size_t>(pick(static_cast<int64_t>(order.size()) - 1))]);
				if (entity.IsValid() && entity.HasComponent<RigidBodyComponent>())
				{
					switch (pick(4))
					{
						case 0:
							removeJoints(entity);
							addJoint(entity);
							break;
						case 1:
							removeJoints(entity);
							break;
						case 2:
							entity.SetActive(!entity.IsActiveSelf());
							break;
						case 3:
							Test::PatchRigidBody(entity, [&pick](RigidBodyComponent& body)
							{
								body.Type = static_cast<BodyType>(pick(2));
								body.LockRotation = glm::bvec3(pick(3) == 0);
								body.LockTranslation = body.LockRotation;
							});
							break;
						default:
							if (tick % 40 == 39)
								runtime.DestroyEntity(entity);
							break;
					}
				}
				Test::RunTicks(*session, 1);
			}
			CHECK(session->GetTick() == 120);
		}

		TEST_CASE("PhysicsJoints: a coupling formed after its hinges meshes where its gears are and keeps that phase")
		{
			// Gear A turns on its own for half a second; the GearJoint added then meshes B with A where both stand, so B's turns
			// from that moment are -2 times A's.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddGear(scene, "A", glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, UUID(), [](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = 120.0f;
			}));
			static_cast<void>(AddGear(scene, "B", glm::vec3(1.0f, 2.0f, 0.0f), 0.2f));
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 30);
			REQUIRE(std::abs(GetJoint(*session, "/A").Angle) > 10.0f);
			static_cast<void>(AddGearCoupling(session->GetScene(), "Mesh", Find(*session, "/B"), Find(*session, "/A"), -2.0f));
			Test::RunTicks(*session, 1);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 0.05f);
			HingeTurns a{ .Last = GetJoint(*session, "/A").Angle * JointDegreesToRadians };
			HingeTurns b{ .Last = GetJoint(*session, "/B").Angle * JointDegreesToRadians };
			for (int tick = 0; tick < 240; ++tick)
			{
				Test::RunTicks(*session, 1);
				a.Update(GetJoint(*session, "/A").Angle);
				b.Update(GetJoint(*session, "/B").Angle);
			}
			CHECK(a.Angle > 6.0);
			CHECK(b.Angle == doctest::Approx(-2.0 * a.Angle).epsilon(1.0e-3));
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 0.05f);
		}

		TEST_CASE("PhysicsJoints: a coupled gear's body created again keeps the train's phase and its counted turns")
		{
			// Two gears hinged to a static frame, meshed and driven through two turns: the frame's body made again (a RigidBody
			// change) makes both hinges and the coupling again, the coupling from its kept phase, so the physics block (every
			// body untouched, the frame's pose exact) hashes as before, turns and all.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity frame = Test::AddBoxBody(scene, "Frame", glm::vec3(0.0f, 2.0f, -1.0f), glm::vec3(1.0f, 0.5f, 0.1f), BodyType::Static);
			Entity a = AddGear(scene, "A", glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, frame.GetUUID(), [](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = 180.0f;
			});
			Entity b = AddGear(scene, "B", glm::vec3(0.6f, 2.0f, 0.0f), 0.2f, frame.GetUUID());
			static_cast<void>(AddGearCoupling(scene, "Mesh", b, a, -1.5f));
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 300);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			const uint64_t before = HashPhysics(*session);
			Test::PatchRigidBody(Find(*session, "/Frame"), [](RigidBodyComponent& body)
			{
				body.Friction = 0.25f;
			});
			session->GetPhysics().SynchronizeBodies();
			REQUIRE(GetJoint(*session, "/A").Created);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			CHECK(HashPhysics(*session) == before);
			// And it keeps meshing from there.
			Test::RunTicks(*session, 60);
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 0.05f);
		}

		TEST_CASE("PhysicsJoints: a coupling whose named joint is not in force is not in force, and returns with it")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity a = AddGear(scene, "A", glm::vec3(0.0f, 2.0f, 0.0f), 0.2f);
			Entity b = AddGear(scene, "B", glm::vec3(1.0f, 2.0f, 0.0f), 0.2f);
			// B weightless, so it stays where its hinge left it while the hinge is broken.
			Test::PatchRigidBody(b, [](RigidBodyComponent& body)
			{
				body.GravityFactor = 0.0f;
			});
			static_cast<void>(AddGearCoupling(scene, "Mesh", b, a, -1.0f));
			Test::RecordingPhysicsListener listener;
			Scope<PlaySession> session = StartSession(fixture, &listener);
			Test::RunTicks(*session, 2);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			// B's hinge broken: the coupling is not in force, without a diagnostic; mended, both return.
			Find(*session, "/B").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Broken = true;
			});
			Test::RunTicks(*session, 2);
			CHECK_FALSE(GetJoint(*session, "/B").Created);
			CHECK_FALSE(GetJoint(*session, "/Mesh").Created);
			Find(*session, "/B").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Broken = false;
			});
			Test::RunTicks(*session, 2);
			CHECK(GetJoint(*session, "/B").Created);
			CHECK(GetJoint(*session, "/Mesh").Created);
			// B's hinge broken again while A turns half a turn alone: mended, the coupling meshes where the gears are then, with
			// no error to make up (its phase from before would turn the train back by that half turn).
			Find(*session, "/B").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Broken = true;
			});
			Find(*session, "/A").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = 180.0f;
			});
			Test::RunTicks(*session, 60);
			Find(*session, "/A").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Off;
			});
			Find(*session, "/B").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Broken = false;
			});
			Test::RunTicks(*session, 1);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 5.0f);
			// A's entity disabled and enabled again: the same.
			Find(*session, "/A").SetActive(false);
			Test::RunTicks(*session, 2);
			CHECK_FALSE(GetJoint(*session, "/Mesh").Created);
			Find(*session, "/A").SetActive(true);
			Test::RunTicks(*session, 2);
			CHECK(GetJoint(*session, "/Mesh").Created);

			// The W69.2 review's finding 1. (a) B's hinge broken by the physics: B given its weight and a strong angular damping
			// (its body made again) while A's motor turns the pair, then B's hinge a BreakForce below that weight, so it breaks
			// at that tick's step; nothing is written until B is mended a quarter turn of A later (B, damped, has stopped
			// meanwhile), and the coupling meshes where the gears are then.
			Test::PatchRigidBody(Find(*session, "/B"), [](RigidBodyComponent& body)
			{
				body.GravityFactor = 1.0f;
				body.AngularDamping = 20.0f;
			});
			Find(*session, "/A").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = 180.0f;
			});
			Test::RunTicks(*session, 10);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			Find(*session, "/B").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.BreakForce = 0.01f;
			});
			Test::RunTicks(*session, 30);
			REQUIRE(Find(*session, "/B").GetComponent<HingeJointComponent>().Broken);
			CHECK_FALSE(GetJoint(*session, "/Mesh").Created);
			Find(*session, "/B").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.BreakForce = 0.0f;
				hinge.Broken = false;
			});
			Test::RunTicks(*session, 1);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 5.0f);
			Find(*session, "/A").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Off;
			});
			const auto turnA = [&session]()
			{
				Find(*session, "/A").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
				{
					hinge.Motor = JointMotorMode::Velocity;
					hinge.MotorTargetVelocity = 180.0f;
				});
				Test::RunTicks(*session, 30);
				Find(*session, "/A").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
				{
					hinge.Motor = JointMotorMode::Off;
				});
			};
			// (b) The coupling's own entity disabled while A turns a quarter turn, then enabled: the same.
			Find(*session, "/Mesh").SetActive(false);
			Test::RunTicks(*session, 1);
			const std::optional<PhysicsJointReport> disabled = session->GetPhysics().GetJointInfo(Find(*session, "/Mesh").GetUUID());
			CHECK((!disabled.has_value() || !disabled->Created));
			turnA();
			Find(*session, "/Mesh").SetActive(true);
			Test::RunTicks(*session, 1);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 5.0f);
			CHECK(session->GetPhysics().GetDiagnostics().empty());
		}

		TEST_CASE("PhysicsJoints: a gear coupling slips above its BreakTorque, and mended meshes where its gears then are")
		{
			// A drives B, which a wedge (a FixedJoint on a child of B) holds: the coupling's torque passes its BreakTorque, so it
			// slips (Broken, OnJointBreak) and A runs on alone. Mended after the wedge is gone, it meshes where the gears are then:
			// no error to make up, and B follows A from there.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity a = AddGear(scene, "A", glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, UUID(), [](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = 90.0f;
				hinge.MotorMaxTorque = 50.0f;
			});
			Entity b = AddGear(scene, "B", glm::vec3(1.0f, 2.0f, 0.0f), 0.2f);
			Entity wedge = scene.CreateEntity("Wedge", b);
			wedge.AddComponent<FixedJointComponent>();
			Entity mesh = AddGearCoupling(scene, "Mesh", b, a, -1.0f);
			mesh.Patch<GearJointComponent>([](GearJointComponent& gear)
			{
				gear.BreakTorque = 5.0f;
			});
			JointListener listener;
			Scope<PlaySession> session = StartSession(fixture, &listener);
			Test::RunTicks(*session, 60);
			CHECK(Find(*session, "/Mesh").GetComponent<GearJointComponent>().Broken);
			REQUIRE(listener.GetBreaks().size() == 1);
			CHECK(listener.GetBreaks()[0].Joint == Find(*session, "/Mesh").GetUUID());
			CHECK(listener.GetBreaks()[0].Torque > 5.0f);
			CHECK(std::abs(GetJoint(*session, "/A").Angle) > 20.0f);
			// The wedge out and the gear mended: it meshes where A and B stand now.
			Find(*session, "/B/Wedge").RemoveComponent<FixedJointComponent>();
			Find(*session, "/Mesh").Patch<GearJointComponent>([](GearJointComponent& gear)
			{
				gear.Broken = false;
				gear.BreakTorque = 0.0f;
			});
			Test::RunTicks(*session, 1);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 0.5f);
			HingeTurns aTurns{ .Last = GetJoint(*session, "/A").Angle * JointDegreesToRadians };
			HingeTurns bTurns{ .Last = GetJoint(*session, "/B").Angle * JointDegreesToRadians };
			for (int tick = 0; tick < 120; ++tick)
			{
				Test::RunTicks(*session, 1);
				aTurns.Update(GetJoint(*session, "/A").Angle);
				bTurns.Update(GetJoint(*session, "/B").Angle);
			}
			CHECK(aTurns.Angle > 2.0);
			CHECK(bTurns.Angle == doctest::Approx(-aTurns.Angle).epsilon(0.01));
		}

		TEST_CASE("PhysicsJoints: a teleported gear re-meshes where it is placed and the train does not turn back")
		{
			// A, driven at 1 rad/s, is placed 200 degrees further about its hinge: the coupling meshes again there, so over the
			// next 120 ticks A turns as its motor drives it (2 rad) and B with it; counting from before the placement, the
			// coupling would turn the train back by most of a turn.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddGear(scene, "A", glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, UUID(), [](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = glm::degrees(1.0f);
				hinge.MotorMaxTorque = 20.0f;
			}));
			Entity b = AddGear(scene, "B", glm::vec3(1.0f, 2.0f, 0.0f), 0.2f);
			static_cast<void>(b);
			Scope<PlaySession> session = StartSession(fixture);
			static_cast<void>(AddGearCoupling(session->GetScene(), "Mesh", Find(*session, "/B"), Find(*session, "/A"), -1.0f));
			Test::RunTicks(*session, 30);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			const glm::quat turned = glm::angleAxis(glm::radians(200.0f), glm::vec3(0.0f, 0.0f, 1.0f)) * TransformSystem::GetWorldRotation(Find(*session, "/A"));
			REQUIRE(session->GetPhysics().Teleport(Find(*session, "/A").GetUUID(), Test::GetWorldPosition(*session, "/A"), turned).has_value());
			HingeTurns a{ .Last = GetJoint(*session, "/A").Angle * JointDegreesToRadians };
			HingeTurns bTurns{ .Last = GetJoint(*session, "/B").Angle * JointDegreesToRadians };
			for (int tick = 0; tick < 120; ++tick)
			{
				Test::RunTicks(*session, 1);
				a.Update(GetJoint(*session, "/A").Angle);
				bTurns.Update(GetJoint(*session, "/B").Angle);
			}
			CHECK(a.Angle == doctest::Approx(2.0).epsilon(0.05));
			CHECK(bTurns.Angle == doctest::Approx(-a.Angle).epsilon(0.05));
		}

		TEST_CASE("PhysicsJoints: a path joint attaches its body at the path point nearest its anchor at every creation")
		{
			// A weightless ball of 0.3 m beside a straight 4 m track in the world (points at x = 0, 2, 4), its anchor 0.2 m off the
			// track over x = 1: it attaches at the track's point at x = 1, 1 m along it. Its rotation held (Rotation Fixed), so
			// the motor's pull at that point cannot spin it (Jolt's path motor forms its spring from the body's mass at that
			// point, rotation included, so a far point on a light body softens it). Driven to 3 m and made again there (a
			// RigidBody change), it rides on from where it is.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity ball = Test::AddSphereBody(scene, "Ball", glm::vec3(1.0f, 2.0f, 0.2f), 0.3f, BodyType::Dynamic);
			Test::PatchRigidBody(ball, [](RigidBodyComponent& body)
			{
				body.GravityFactor = 0.0f;
			});
			Entity track = scene.CreateEntity("Track", ball);
			PathJointComponent path;
			path.Anchor = glm::vec3(0.0f);
			path.Points = { PathJointPoint{ .Position = glm::vec3(-1.0f, 0.0f, -0.2f), .Tangent = glm::vec3(2.0f, 0.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(1.0f, 0.0f, -0.2f), .Tangent = glm::vec3(2.0f, 0.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(3.0f, 0.0f, -0.2f), .Tangent = glm::vec3(2.0f, 0.0f, 0.0f) } };
			path.Rotation = PathJointRotation::Fixed;
			track.AddComponent<PathJointComponent>(path);
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 1);
			const PhysicsJointReport attached = GetJoint(*session, "/Ball/Track");
			REQUIRE(attached.Created);
			CHECK(attached.PathLength == doctest::Approx(4.0).epsilon(0.01));
			CHECK(attached.PathPosition == doctest::Approx(1.0).epsilon(0.01));
			Find(*session, "/Ball/Track").Patch<PathJointComponent>([](PathJointComponent& joint)
			{
				joint.Motor = JointMotorMode::Position;
				joint.MotorTargetPosition = 3.0f;
				joint.MotorFrequency = 3.0f;
			});
			Test::RunTicks(*session, 180);
			CHECK(GetJoint(*session, "/Ball/Track").PathPosition == doctest::Approx(3.0).epsilon(0.02));
			const glm::vec3 there = Test::GetWorldPosition(*session, "/Ball");
			Test::PatchRigidBody(Find(*session, "/Ball"), [](RigidBodyComponent& body)
			{
				body.Mass = 2.0f;
			});
			session->GetPhysics().SynchronizeBodies();
			const PhysicsJointReport again = GetJoint(*session, "/Ball/Track");
			REQUIRE(again.Created);
			CHECK(again.PathPosition == doctest::Approx(3.0).epsilon(0.02));
			Test::RunTicks(*session, 30);
			CHECK(glm::length(Test::GetWorldPosition(*session, "/Ball") - there) < 0.05f);
		}

		TEST_CASE("PhysicsJoints: a pulley whose MaxLength is -1 keeps the length it was formed at")
		{
			// Two balls on one rope over two fixed points 2 m above them: formed at 4 m. Thrown up (the rope slack) and its body
			// made again while it is (a RigidBody change), the rope's maximum stays 4 m, so the balls hang back at it.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity left = Test::AddSphereBody(scene, "Left", glm::vec3(-1.0f, 2.0f, 0.0f), 0.1f, BodyType::Dynamic);
			Entity right = Test::AddSphereBody(scene, "Right", glm::vec3(1.0f, 2.0f, 0.0f), 0.1f, BodyType::Dynamic);
			right.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = left.GetUUID(),
				.FixedPoint = glm::vec3(0.0f, 2.0f, 0.0f),
				.ConnectedFixedPoint = glm::vec3(-2.0f, 2.0f, 0.0f) });
			// A second pair made with MaxLength 5 and written -1 in play: -1 keeps the maximum in force, 5 m, through a body
			// made again while its rope is slack.
			Entity left5 = Test::AddSphereBody(scene, "Left5", glm::vec3(9.0f, 2.0f, 0.0f), 0.1f, BodyType::Dynamic);
			Entity right5 = Test::AddSphereBody(scene, "Right5", glm::vec3(11.0f, 2.0f, 0.0f), 0.1f, BodyType::Dynamic);
			right5.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = left5.GetUUID(),
				.FixedPoint = glm::vec3(0.0f, 2.0f, 0.0f),
				.ConnectedFixedPoint = glm::vec3(-2.0f, 2.0f, 0.0f),
				.MaxLength = 5.0f });
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 60);
			CHECK(GetJoint(*session, "/Right").Length == doctest::Approx(4.0).epsilon(0.005));
			CHECK(GetJoint(*session, "/Right5").Length == doctest::Approx(5.0).epsilon(0.005));
			Find(*session, "/Right5").Patch<PulleyJointComponent>([](PulleyJointComponent& pulley)
			{
				pulley.MaxLength = -1.0f;
			});
			Test::RunTicks(*session, 2);
			REQUIRE(session->GetPhysics().SetLinearVelocity(Find(*session, "/Left5").GetUUID(), glm::vec3(0.0f, 4.0f, 0.0f)).has_value());
			REQUIRE(session->GetPhysics().SetLinearVelocity(Find(*session, "/Right5").GetUUID(), glm::vec3(0.0f, 4.0f, 0.0f)).has_value());
			Test::RunTicks(*session, 10);
			REQUIRE(GetJoint(*session, "/Right5").Length < 4.5f);
			Test::PatchRigidBody(Find(*session, "/Right5"), [](RigidBodyComponent& body)
			{
				body.Mass = 1.5f;
			});
			Test::RunTicks(*session, 120);
			CHECK(GetJoint(*session, "/Right5").Length == doctest::Approx(5.0).epsilon(0.005));
			REQUIRE(session->GetPhysics().SetLinearVelocity(Find(*session, "/Left").GetUUID(), glm::vec3(0.0f, 4.0f, 0.0f)).has_value());
			REQUIRE(session->GetPhysics().SetLinearVelocity(Find(*session, "/Right").GetUUID(), glm::vec3(0.0f, 4.0f, 0.0f)).has_value());
			Test::RunTicks(*session, 10);
			REQUIRE(GetJoint(*session, "/Right").Length < 3.5f);
			Test::PatchRigidBody(Find(*session, "/Right"), [](RigidBodyComponent& body)
			{
				body.Mass = 1.5f;
			});
			Test::RunTicks(*session, 120);
			CHECK(GetJoint(*session, "/Right").Length == doctest::Approx(4.0).epsilon(0.005));
		}

		TEST_CASE("PhysicsJoints: a joint component swapped for another type in one tick is made as the new type")
		{
			// The W69.2 review's finding 1: a distance joint removed and a point joint added on the same entity in one tick, with
			// the same ConnectedBody, is made as a point joint from the poses then. Its settings never reach the distance
			// constraint in place, which would pull the bob onto the post's centre (a zero-length rope).
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity post = Test::AddBoxBody(scene, "Post", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
			Entity bob = Test::AddSphereBody(scene, "Bob", glm::vec3(1.0f, 3.0f, 0.0f), 0.1f, BodyType::Dynamic);
			bob.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = post.GetUUID(), .MinDistance = 0.5f, .MaxDistance = 1.0f });
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 2);
			REQUIRE(GetJoint(*session, "/Bob").Created);
			Entity live = Find(*session, "/Bob");
			const glm::vec3 there = Test::GetWorldPosition(*session, "/Bob");
			live.RemoveComponent<DistanceJointComponent>();
			live.AddComponent<PointJointComponent>(PointJointComponent{ .ConnectedBody = Find(*session, "/Post").GetUUID() });
			Test::RunTicks(*session, 60);
			const PhysicsJointReport point = GetJoint(*session, "/Bob");
			REQUIRE(point.Created);
			CHECK(point.Type == PhysicsJointType::Point);
			CHECK(glm::length(Test::GetWorldPosition(*session, "/Bob") - there) < 0.05f);
		}

		TEST_CASE("PhysicsJoints: a path the world refuses in its connected body's space is reported as the path's")
		{
			// The W69.2 review's finding 4: points 2 mm apart in an entity scaled 0.4 pass the composition (in the entity's space)
			// but are 0.8 mm apart in the world, below MinPhysicsJointPathSpacing: the session names the subject "path".
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity ball = Test::AddSphereBody(scene, "Ball", glm::vec3(0.0f, 2.0f, 0.0f), 0.1f, BodyType::Dynamic);
			Entity track = scene.CreateEntity("Track", ball);
			track.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(0.4f);
			});
			PathJointComponent path;
			path.Points = { PathJointPoint{ .Position = glm::vec3(0.0f), .Tangent = glm::vec3(0.002f, 0.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(0.002f, 0.0f, 0.0f), .Tangent = glm::vec3(0.002f, 0.0f, 0.0f) } };
			track.AddComponent<PathJointComponent>(path);
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 1);
			CHECK_FALSE(GetJoint(*session, "/Ball/Track").Created);
			const auto& diagnostics = session->GetPhysics().GetDiagnostics();
			REQUIRE(diagnostics.size() == 1);
			CHECK(diagnostics[0].Subject == "path");
		}

		TEST_CASE("PhysicsJoints: a coupling's ratio written in play meshes it again where its gears are")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity a = AddGear(scene, "A", glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, UUID(), [](HingeJointComponent& hinge)
			{
				hinge.Motor = JointMotorMode::Velocity;
				hinge.MotorTargetVelocity = 90.0f;
			});
			Entity b = AddGear(scene, "B", glm::vec3(1.0f, 2.0f, 0.0f), 0.2f);
			static_cast<void>(AddGearCoupling(scene, "Mesh", b, a, -1.0f));
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 30);
			Find(*session, "/Mesh").Patch<GearJointComponent>([](GearJointComponent& gear)
			{
				gear.Ratio = -2.0f;
			});
			Test::RunTicks(*session, 1);
			REQUIRE(GetJoint(*session, "/Mesh").Created);
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 1.0f);
			HingeTurns aTurns{ .Last = GetJoint(*session, "/A").Angle * JointDegreesToRadians };
			HingeTurns bTurns{ .Last = GetJoint(*session, "/B").Angle * JointDegreesToRadians };
			for (int tick = 0; tick < 60; ++tick)
			{
				Test::RunTicks(*session, 1);
				aTurns.Update(GetJoint(*session, "/A").Angle);
				bTurns.Update(GetJoint(*session, "/B").Angle);
			}
			CHECK(bTurns.Angle == doctest::Approx(-2.0 * aTurns.Angle).epsilon(0.02));
			CHECK(std::abs(GetJoint(*session, "/Mesh").Error) < 0.1f);
		}

		TEST_CASE("PhysicsJoints: a swing-twist's motor target written every tick changes the joint in place")
		{
			// A weightless box on a swing-twist joint whose twist motor's target angular velocity a script would write each
			// tick: written here each tick, +60 deg/s for 30 ticks, then -60 deg/s; the twist follows each (made again every tick,
			// the joint would restart its motor from rest each time and lag).
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity box = Test::AddBoxBody(scene, "Box", glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
			Test::PatchRigidBody(box, [](RigidBodyComponent& body)
			{
				body.GravityFactor = 0.0f;
			});
			box.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .TwistMinAngle = -90.0f, .TwistMaxAngle = 90.0f, .TwistMotor = JointMotorMode::Velocity });
			Scope<PlaySession> session = StartSession(fixture);
			const auto drive = [&session](float speed, int ticks)
			{
				for (int tick = 0; tick < ticks; ++tick)
				{
					Find(*session, "/Box").Patch<SwingTwistJointComponent>([speed](SwingTwistJointComponent& joint)
					{
						joint.MotorTargetAngularVelocity = glm::vec3(speed, 0.0f, 0.0f);
					});
					Test::RunTicks(*session, 1);
				}
			};
			drive(60.0f, 30);
			CHECK(GetJoint(*session, "/Box").Twist == doctest::Approx(30.0).epsilon(0.05));
			drive(-60.0f, 30);
			CHECK(std::abs(GetJoint(*session, "/Box").Twist) < 1.5f);
		}

		TEST_CASE("PhysicsSystem: a DistanceJoint's new Anchor or ConnectedAnchor applies at the next synchronization")
		{
			// The W37.1 review's finding 1: a distance joint keeps no frames, so a new anchor must make it again.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity post = Test::AddBoxBody(scene, "Post", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
			Entity bob = Test::AddSphereBody(scene, "Bob", glm::vec3(0.0f, 3.0f, 0.0f), 0.1f, BodyType::Dynamic);
			bob.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = post.GetUUID(), .MinDistance = 0.0f, .MaxDistance = 2.0f });
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 30);
			CHECK(Test::GetWorldPosition(*session, "/Bob").y == doctest::Approx(3.0).epsilon(0.005));

			// The rope's top 1 m lower on the post: the bob falls 1 m to the rope's end.
			Find(*session, "/Bob").Patch<DistanceJointComponent>([](DistanceJointComponent& rope)
			{
				rope.ConnectedAnchor = glm::vec3(0.0f, -1.0f, 0.0f);
			});
			Test::RunTicks(*session, 90);
			const PhysicsJointReport lowered = GetJoint(*session, "/Bob");
			CHECK(lowered.Created);
			CHECK(glm::length(lowered.ConnectedPoint - glm::vec3(0.0f, 4.0f, 0.0f)) < 1.0e-3f);
			CHECK(Test::GetWorldPosition(*session, "/Bob").y == doctest::Approx(2.0).epsilon(0.01));

			// The rope tied 0.5 m above the bob's centre: it hangs 0.5 m lower.
			Find(*session, "/Bob").Patch<DistanceJointComponent>([](DistanceJointComponent& rope)
			{
				rope.Anchor = glm::vec3(0.0f, 0.5f, 0.0f);
			});
			Test::RunTicks(*session, 90);
			const PhysicsJointReport tied = GetJoint(*session, "/Bob");
			CHECK(tied.Created);
			CHECK(Test::GetWorldPosition(*session, "/Bob").y == doctest::Approx(1.5).epsilon(0.01));
			CHECK(glm::length(tied.Point - (Test::GetWorldPosition(*session, "/Bob") + glm::vec3(0.0f, 0.5f, 0.0f))) < 0.01f);
		}

		TEST_CASE("PhysicsSystem: a joint whose connected end leaves play keeps it until the flush, and raises its reason after it")
		{
			// The W37.1 review's finding 2, stepped by hand so that the joint can be read between PostStep and the flush: a
			// box welded to a static post that is disabled during a tick, and one welded to a mast that is destroyed while
			// another change recomposes the scene in the same tick.
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			Entity post = Test::AddBoxBody(scene, "Post", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
			Entity a = Test::AddBoxBody(scene, "A", glm::vec3(1.0f, 5.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			a.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = post.GetUUID() });
			Entity mast = Test::AddBoxBody(scene, "Mast", glm::vec3(10.0f, 5.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
			Entity c = Test::AddBoxBody(scene, "C", glm::vec3(11.0f, 5.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			c.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = mast.GetUUID() });
			Entity other = Test::AddBoxBody(scene, "Other", glm::vec3(20.0f, 5.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			const UUID aId = a.GetUUID();
			const UUID cId = c.GetUUID();
			TransformSystem::Update(scene);
			PhysicsSystemSpecification specification;
			specification.RuntimeScene = &scene;
			Result<Scope<PhysicsSystem>> created = PhysicsSystem::Create(specification);
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			PhysicsSystem& physics = **created;
			uint64_t tick = 0;
			const auto step = [&scene, &physics, &tick]()
			{
				const SimStep simStep = SimStep::FromTick(tick, 1.0 / 60.0);
				TransformSystem::Update(scene);
				physics.PreStep(simStep);
				physics.Step(simStep);
				physics.PostStep(simStep);
			};
			const auto flush = [&scene, &physics, &tick]()
			{
				physics.FlushDestroyed(tick);
				scene.FlushPendingDestroys();
				++tick;
			};
			const auto isInForce = [&physics](UUID joint)
			{
				const std::optional<PhysicsJointReport> report = physics.GetJointInfo(joint);
				return report.has_value() && report->Created;
			};
			const auto countReasons = [&physics, cId]()
			{
				const std::span<const PhysicsDiagnostic> diagnostics = physics.GetDiagnostics();
				return std::count_if(diagnostics.begin(), diagnostics.end(), [cId](const PhysicsDiagnostic& diagnostic)
				{
					return diagnostic.Code == PhysicsJointInvalidCode && diagnostic.Entity == cId;
				});
			};
			for (int index = 0; index < 5; ++index)
			{
				step();
				flush();
			}
			REQUIRE(isInForce(aId));
			REQUIRE(isInForce(cId));

			// Disabled during a tick, as a script in the fixed step would: the joint holds through that tick's step, as the
			// post's body does, and goes at the flush.
			scene.FindEntityByID(post.GetUUID()).SetActive(false);
			step();
			CHECK(isInForce(aId));
			flush();
			step();
			CHECK_FALSE(isInForce(aId));
			flush();

			// Destroyed while another change recomposes the scene: the same, and its reason ("connected": it names no entity)
			// is raised only after the flush.
			const Test::ExpectLog dangling(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			scene.DestroyEntity(scene.FindEntityByID(mast.GetUUID()));
			Test::PatchRigidBody(scene.FindEntityByID(other.GetUUID()), [](RigidBodyComponent& body)
			{
				body.Mass = 3.0f;
			});
			step();
			CHECK(isInForce(cId));
			CHECK(countReasons() == 0);
			flush();
			step();
			CHECK_FALSE(isInForce(cId));
			CHECK(countReasons() == 1);
			flush();
			CHECK(dangling.GetMatchCount() == 1);
		}

		TEST_CASE("PhysicsSystem: a new ConnectedBody forms a hinge's frames again from that moment's poses")
		{
			// The W37.1 review's finding 4 (a): the door turned to 30 degrees on the world, then hinged to a static post: its
			// zero is the pose of that moment.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddDoor(scene, 30.0f));
			static_cast<void>(Test::AddBoxBody(scene, "Post", glm::vec3(-1.0f, 1.0f, 0.0f), glm::vec3(0.1f), BodyType::Static));
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 240);
			CHECK(GetJoint(*session, "/Door").Angle == doctest::Approx(30.0).epsilon(0.03));
			const UUID post = Find(*session, "/Post").GetUUID();
			Find(*session, "/Door").Patch<HingeJointComponent>([post](HingeJointComponent& hinge)
			{
				hinge.ConnectedBody = post;
				hinge.MotorTargetAngle = 0.0f;
			});
			Test::RunTicks(*session, 120);
			const PhysicsJointReport door = GetJoint(*session, "/Door");
			CHECK(door.Created);
			CHECK(door.Connected == post);
			CHECK(std::abs(door.Angle) < 0.5f);
			CHECK(GetYawDegrees(*session, "/Door") == doctest::Approx(30.0).epsilon(0.03));
		}

		TEST_CASE("PhysicsSystem: a joint on a child of its body keeps its frames on the body, and a reparent forms them again")
		{
			// The W37.1 review's finding 4 (b) and (c): the hinge on "Pivot", a child of the door's body at its left edge.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(0.5f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
			Entity pivot = scene.CreateEntity("Pivot");
			REQUIRE(scene.SetParent(pivot, door).has_value());
			pivot.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-0.5f, 0.0f, 0.0f);
			});
			pivot.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 1.0f, 0.0f),
				.Motor = JointMotorMode::Position,
				.MotorTargetAngle = 30.0f,
				.MotorFrequency = 2.0f });
			Entity mount = scene.CreateEntity("Mount");
			REQUIRE(scene.SetParent(mount, door).has_value());
			Scope<PlaySession> session = StartSession(fixture);
			const PhysicsJointReport made = GetJoint(*session, "/Door/Pivot");
			CHECK(made.Created);
			CHECK(made.Body == Find(*session, "/Door").GetUUID());
			CHECK(glm::length(made.Point - glm::vec3(0.0f, 1.0f, 0.0f)) < 1.0e-3f);
			Test::RunTicks(*session, 240);
			CHECK(GetJoint(*session, "/Door/Pivot").Angle == doctest::Approx(30.0).epsilon(0.03));

			// The body created again (a RigidBody change) gets the joint back at its kept frames: the angle stays.
			Test::PatchRigidBody(Find(*session, "/Door"), [](RigidBodyComponent& body)
			{
				body.Mass = 2.0f;
			});
			Test::RunTicks(*session, 30);
			CHECK(GetJoint(*session, "/Door/Pivot").Angle == doctest::Approx(30.0).epsilon(0.03));

			// Moved under "Mount", keeping its world place, the joint entity's chain to its body changed: the frames are formed
			// again, and the pose of that moment is the new zero.
			Find(*session, "/Door/Pivot").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.MotorTargetAngle = 0.0f;
			});
			REQUIRE(session->GetScene().SetParent(Find(*session, "/Door/Pivot"), Find(*session, "/Door/Mount")).has_value());
			Test::RunTicks(*session, 120);
			CHECK(std::abs(GetJoint(*session, "/Door/Mount/Pivot").Angle) < 0.5f);
			CHECK(GetYawDegrees(*session, "/Door") == doctest::Approx(30.0).epsilon(0.03));
		}

		TEST_CASE("PhysicsSystem: an axis the entity's scale makes vanish raises Subject frame, and values the world refuses Subject refused")
		{
			// The W37.1 review's finding 4 (d) and (e).
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// (d) Axis (1e-5, 0, 0) on a child scaled 0.01: long enough for the composition, but 1e-7 in the world.
			Entity body = Test::AddBoxBody(scene, "Body", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			Entity tiny = scene.CreateEntity("Tiny");
			REQUIRE(scene.SetParent(tiny, body).has_value());
			tiny.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(0.01f);
			});
			tiny.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(1.0e-5f, 0.0f, 0.0f) });
			// (e) An anchor past MaxPhysicsCoordinate in the world, which the registry's range allows on the entity.
			Entity far = Test::AddBoxBody(scene, "Far", glm::vec3(1000.0f, 3.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			far.AddComponent<FixedJointComponent>(FixedJointComponent{ .Anchor = glm::vec3(MaxPhysicsCoordinate, 0.0f, 0.0f) });
			// (e) A hinge whose settings a write past the registry's range makes the world refuse in place.
			static_cast<void>(AddDoor(scene, 0.0f));
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 2);
			CHECK(GetJoint(*session, "/Door").Created);
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.MotorFrequency = 0.0f;
			});
			Test::RunTicks(*session, 2);

			const auto subjectsOf = [&session](std::string_view path)
			{
				const UUID id = Find(*session, path).GetUUID();
				std::vector<std::string> subjects;
				for (const PhysicsDiagnostic& diagnostic : session->GetPhysics().GetDiagnostics())
				{
					if (diagnostic.Code == PhysicsJointInvalidCode && diagnostic.Entity == id)
						subjects.push_back(diagnostic.Subject);
				}
				return subjects;
			};
			CHECK(subjectsOf("/Body/Tiny") == std::vector<std::string>{ "frame" });
			CHECK(subjectsOf("/Far") == std::vector<std::string>{ "refused" });
			CHECK(subjectsOf("/Door") == std::vector<std::string>{ "refused" });
			CHECK_FALSE(GetJoint(*session, "/Body/Tiny").Created);
			CHECK_FALSE(GetJoint(*session, "/Far").Created);
			CHECK_FALSE(GetJoint(*session, "/Door").Created);
			CHECK(invalid.GetMatchCount() == 3);
		}

		TEST_CASE("PhysicsSystem: a joint the world refused is made from the poses of the moment it is fixed")
		{
			// The W37.1 review's finding 12: a refused creation keeps no frames. The door, authored broken, falls unjoined; mended
			// with a motor frequency written past the registry's range, its creation is refused where it is then; it falls on;
			// fixed, the joint is made where the door is at that moment and holds it there, rather than pulling it back to
			// where the refused creation would have put it.
			Test::SceneTestFixture fixture;
			Entity door = AddDoor(fixture.GetScene(), 0.0f);
			door.Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Broken = true;
			});
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 20);
			const Test::ExpectLog refused(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.Broken = false;
				hinge.MotorFrequency = 0.0f;
			});
			Test::RunTicks(*session, 20);
			CHECK_FALSE(GetJoint(*session, "/Door").Created);
			CHECK(refused.GetMatchCount() == 1);
			Find(*session, "/Door").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
			{
				hinge.MotorFrequency = 2.0f;
			});
			Test::RunTicks(*session, 1);
			const float held = Test::GetWorldPosition(*session, "/Door").y;
			Test::RunTicks(*session, 30);
			CHECK(GetJoint(*session, "/Door").Created);
			CHECK(Test::GetWorldPosition(*session, "/Door").y == doctest::Approx(held).epsilon(0.002));
			CHECK(refused.GetMatchCount() == 1);
		}

		TEST_CASE("PhysicsSystem: a DistanceJoint is made whatever its entity's scale")
		{
			// The W37.1 review's finding 10: a distance joint has no axis, so two nested X scales of 1e-4 (1e-8 in the world)
			// refuse nothing.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity bob = Test::AddSphereBody(scene, "Bob", glm::vec3(0.0f, 3.0f, 0.0f), 0.1f, BodyType::Dynamic);
			Entity thin = scene.CreateEntity("Thin");
			REQUIRE(scene.SetParent(thin, bob, {}, false).has_value());
			Entity thinner = scene.CreateEntity("Thinner");
			REQUIRE(scene.SetParent(thinner, thin, {}, false).has_value());
			for (Entity scaled : { thin, thinner })
			{
				scaled.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Scale = glm::vec3(1.0e-4f, 1.0f, 1.0f);
				});
			}
			thinner.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedAnchor = glm::vec3(0.0f, 5.0f, 0.0f), .MaxDistance = 2.0f });
			Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 30);
			CHECK(GetJoint(*session, "/Bob/Thin/Thinner").Created);
			CHECK(session->GetPhysics().GetDiagnostics().empty());
			CHECK(Test::GetWorldPosition(*session, "/Bob").y == doctest::Approx(3.0).epsilon(0.005));
		}

		TEST_CASE("PhysicsSystem: Broken written true removes the joint without a break event")
		{
			// The W37.1 review's finding 4 (f).
			Test::SceneTestFixture fixture;
			static_cast<void>(AddWeldedLoad(fixture.GetScene(), 1000.0f));
			JointListener listener;
			Scope<PlaySession> session = StartSession(fixture, &listener);
			Test::RunTicks(*session, 10);
			REQUIRE(GetJoint(*session, "/Load").Created);
			Find(*session, "/Load").Patch<FixedJointComponent>([](FixedJointComponent& weld)
			{
				weld.Broken = true;
			});
			Test::RunTicks(*session, 30);
			CHECK_FALSE(GetJoint(*session, "/Load").Created);
			CHECK(GetJoint(*session, "/Load").Broken);
			CHECK(listener.GetBreaks().empty());
			CHECK(session->GetPhysics().GetLastJointBreaks().empty());
			// Unjoined, it falls.
			CHECK(Test::GetWorldPosition(*session, "/Load").y < 2.5f);
		}
	}

}
