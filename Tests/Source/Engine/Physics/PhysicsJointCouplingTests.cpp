#include "TestsPCH.h"

#include "Engine/Physics/PhysicsWorld.h"

#include "Engine/Physics/PhysicsJoint.h"
#include "Support/TestTimeout.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

// The physics world's couplings (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3C; Physics/Private/PhysicsJointCoupling.h):
// gears and racks against their analytic motion (phase over thousands of turns and a 35-minute loop, whole turns at any speed,
// a moving frame, a shared light plate, the reflected inertia a crank feels, a jam, a rack's travel) and their destruction
// before the joints they name. ECS-agnostic: bodies and joints are created directly. Each test tracks the hinges' unwrapped
// angles itself, in double, from their wrapped readings and their bodies' angular velocities.

namespace Engine {

	namespace {

		constexpr float FixedDelta = 1.0f / 60.0f;
		constexpr double TwoPi = 2.0 * std::numbers::pi;
		const glm::vec3 AxisZ(0.0f, 0.0f, 1.0f);
		const glm::vec3 AxisX(1.0f, 0.0f, 0.0f);

		Scope<PhysicsWorld> CreateWorld()
		{
			Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		BodyHandle CreateBody(PhysicsWorld& world, const PhysicsShapeGeometry& geometry, const glm::vec3& position, float mass,
			PhysicsMotionType type = PhysicsMotionType::Dynamic, float maxAngularVelocity = 2000.0f)
		{
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = geometry } } });
			REQUIRE_MESSAGE(shape.has_value(), shape.error().ToString());
			BodyDescription description;
			description.Shape = std::move(*shape);
			description.MotionType = type;
			description.Pose.Position = position;
			description.Mass = mass;
			description.LinearDamping = 0.0f;
			description.AngularDamping = 0.0f;
			description.MaxAngularVelocity = maxAngularVelocity;
			description.AllowSleeping = false;
			Result<BodyHandle> body = world.CreateBody(description);
			REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
			return *body;
		}

		JointHandle CreateJoint(PhysicsWorld& world, const PhysicsJointDescription& description)
		{
			Result<JointHandle> joint = world.CreateJoint(description);
			REQUIRE_MESSAGE(joint.has_value(), joint.error().ToString());
			return *joint;
		}

		// A gear: a sphere turning about Z through its centre, hinged to `frame` (the world when invalid) where it is, `frame`
		// unrotated at `framePosition`.
		struct Gear
		{
			BodyHandle Body{};
			JointHandle Hinge{};
		};

		Gear CreateGear(PhysicsWorld& world, const glm::vec3& position, float radius, float mass, const PhysicsJointSettings& settings = {}, BodyHandle frame = {},
			const glm::vec3& framePosition = glm::vec3(0.0f), float maxAngularVelocity = 2000.0f)
		{
			Gear gear;
			gear.Body = CreateBody(world, SphereShapeGeometry{ .Radius = radius }, position, mass, PhysicsMotionType::Dynamic, maxAngularVelocity);
			gear.Hinge = CreateJoint(world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = gear.Body, .ConnectedBody = frame, .Frame = PhysicsJointFrame{ .Point = glm::vec3(0.0f), .Axis = AxisZ, .Normal = AxisX }, .ConnectedFrame = PhysicsJointFrame{ .Point = position - framePosition, .Axis = AxisZ, .Normal = AxisX }, .Settings = settings });
			return gear;
		}

		JointHandle CreateCoupling(PhysicsWorld& world, PhysicsJointType type, JointHandle first, JointHandle second, float ratio, uint32_t velocitySteps = 0)
		{
			PhysicsJointDescription description{ .Type = type };
			description.Coupled = { first, second };
			description.Settings.Coupling.Ratio = ratio;
			description.Settings.VelocitySteps = velocitySteps;
			return CreateJoint(world, description);
		}

		PhysicsJointSettings VelocityMotor(float target, float maxTorque = 1.0e5f)
		{
			return PhysicsJointSettings{ .Motor = PhysicsJointMotor::Velocity, .MotorTargetVelocity = target, .MotorMaxForce = maxTorque };
		}

		// A hinge's unwrapped angle, tracked from its wrapped readings after each step: the branch nearest the last angle plus
		// its relative angular velocity over the step.
		struct UnwrappedAngle
		{
			double Angle = 0.0;
			float Last = 0.0f;

			void Update(float wrapped, float velocity)
			{
				const double moved = static_cast<double>(wrapped) - static_cast<double>(Last);
				const double turns = std::floor((static_cast<double>(velocity) * static_cast<double>(FixedDelta) - moved) / TwoPi + 0.5);
				Angle += moved + TwoPi * turns;
				Last = wrapped;
			}
		};

		// The relative angular velocity of `gear` about Z against its frame (the world when invalid).
		float GetRelativeSpin(const PhysicsWorld& world, const Gear& gear, BodyHandle frame = {})
		{
			const glm::vec3 spin = world.GetAngularVelocity(gear.Body) - (frame.IsValid() ? world.GetAngularVelocity(frame) : glm::vec3(0.0f));
			const glm::vec3 axis = frame.IsValid() ? world.GetPose(frame).Rotation * AxisZ : AxisZ;
			return glm::dot(spin, axis);
		}

		// A train of gears tracked each step, and its phase errors: gear i against gear i - 1 at ratios[i - 1].
		struct Train
		{
			std::vector<Gear> Gears;
			std::vector<UnwrappedAngle> Angles;
			std::vector<float> Ratios;
			BodyHandle Frame{};

			void Track(const PhysicsWorld& world)
			{
				for (size_t index = 0; index < Gears.size(); ++index)
					Angles[index].Update(world.GetJointState(Gears[index].Hinge).Value, GetRelativeSpin(world, Gears[index], Frame));
			}

			// The largest |theta_i - ratio theta_(i-1)| from where the train meshed (every angle 0 there).
			[[nodiscard]] double GetWorstPhase() const
			{
				double worst = 0.0;
				for (size_t index = 1; index < Gears.size(); ++index)
				{
					const double error = Angles[index].Angle - static_cast<double>(Ratios[index - 1]) * Angles[index - 1].Angle;
					worst = std::max(worst, std::abs(error));
				}
				return worst;
			}
		};

	}

	TEST_SUITE("Physics")
	{
		TEST_CASE("PhysicsWorld: a gear pair at ratio -1.5 stays in phase across 5,000 turns")
		{
			// Gear A turns -1.5 times per turn of gear B, which a motor drives at 100 rad/s: B wraps at a half turn of A, which
			// Jolt's own drift fix (exact only for whole-number ratios) would chase as an error of pi.
			Scope<PhysicsWorld> world = CreateWorld();
			Train train;
			train.Gears = { CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.3f, 1.0f, VelocityMotor(100.0f)), CreateGear(*world, glm::vec3(1.0f, 2.0f, 0.0f), 0.2f, 1.0f) };
			train.Angles.resize(2);
			train.Ratios = { -1.5f };
			const JointHandle gear = CreateCoupling(*world, PhysicsJointType::Gear, train.Gears[1].Hinge, train.Gears[0].Hinge, -1.5f);
			const auto turns = static_cast<int>(5000.0 * TwoPi / 100.0 / static_cast<double>(FixedDelta)) + 1;
			double worst = 0.0;
			for (int step = 0; step < turns; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
				if (step >= 30)
					worst = std::max(worst, train.GetWorstPhase());
			}
			CHECK(train.Angles[0].Angle / TwoPi > 5000.0);
			CAPTURE(worst);
			CHECK(worst < 1.0e-3);
			// The coupling's own error and its count of A's (the first joint's) whole turns agree.
			CHECK(std::abs(world->GetJointState(gear).Value) < 1.0e-3f);
			const PhysicsJointCouplingPhase phase = world->GetJointCouplingPhase(gear);
			CHECK(static_cast<double>(phase.Turns1) == doctest::Approx(std::floor(train.Angles[1].Angle / TwoPi + 0.5)).epsilon(1.0e-9));
		}

		TEST_CASE("PhysicsWorld: a six-gear train stays within 1e-3 rad of phase over a 35-minute loop")
		{
			// 126,000 ticks at 60 Hz, the first gear driven at 20 rad/s, each next one turning at its ratio of the one before. A
			// Debug build steps them in 75 to 135 s on a loaded machine, past the default limit, hence the generous one.
			Test::SetTestCaseTimeLimit(600.0);
			Scope<PhysicsWorld> world = CreateWorld();
			Train train;
			train.Ratios = { -1.5f, -2.0f / 3.0f, -0.75f, -4.0f / 3.0f, -1.25f };
			train.Gears.push_back(CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.25f, 1.0f, VelocityMotor(20.0f)));
			for (size_t index = 0; index < train.Ratios.size(); ++index)
				train.Gears.push_back(CreateGear(*world, glm::vec3(0.6f * static_cast<float>(index + 1), 2.0f, 0.0f), 0.25f, 1.0f));
			train.Angles.resize(train.Gears.size());
			for (size_t index = 1; index < train.Gears.size(); ++index)
				static_cast<void>(CreateCoupling(*world, PhysicsJointType::Gear, train.Gears[index].Hinge, train.Gears[index - 1].Hinge, train.Ratios[index - 1]));
			double worst = 0.0;
			for (int step = 0; step < 126000; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
				if (step >= 60)
					worst = std::max(worst, train.GetWorstPhase());
			}
			// The driver turned 35 minutes at 20 rad/s.
			CHECK(train.Angles[0].Angle == doctest::Approx(20.0 * 2100.0).epsilon(0.001));
			CAPTURE(worst);
			CHECK(worst < 1.0e-3);
		}

		TEST_CASE("PhysicsWorld: a coupling counts its hinges' whole turns at 1,000 rad/s")
		{
			// 1,000 rad/s is 2.65 turns a step at 60 Hz: a count that took the branch nearest the last angle would lose turns
			// every step and drive the gears out of phase.
			Scope<PhysicsWorld> world = CreateWorld();
			Train train;
			train.Gears = { CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.3f, 1.0f, VelocityMotor(1000.0f)), CreateGear(*world, glm::vec3(1.0f, 2.0f, 0.0f), 0.3f, 1.0f) };
			train.Angles.resize(2);
			train.Ratios = { -0.5f };
			const JointHandle gear = CreateCoupling(*world, PhysicsJointType::Gear, train.Gears[1].Hinge, train.Gears[0].Hinge, -0.5f);
			double worst = 0.0;
			for (int step = 0; step < 240; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
				if (step >= 30)
					worst = std::max(worst, train.GetWorstPhase());
			}
			CHECK(GetRelativeSpin(*world, train.Gears[0]) == doctest::Approx(1000.0).epsilon(0.001));
			CAPTURE(worst);
			CHECK(worst < 1.0e-3);
			const PhysicsJointCouplingPhase phase = world->GetJointCouplingPhase(gear);
			CHECK(static_cast<double>(phase.Turns2) == doctest::Approx(std::floor(train.Angles[0].Angle / TwoPi + 0.5)).epsilon(1.0e-9));
			CHECK(phase.Turns2 > 600);
		}

		TEST_CASE("PhysicsWorld: a coupling's position step keeps the phase when a hinge crosses ±π inside a step")
		{
			// The driver at 360 rad/s (6 rad a step) crosses +-pi during every step's integration, the other at 180 rad/s every other
			// step: the position step, which measures them after it, must count that turn, or its error would be off by 2 pi.
			Scope<PhysicsWorld> world = CreateWorld();
			Train train;
			train.Gears = { CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.3f, 1.0f, VelocityMotor(360.0f)), CreateGear(*world, glm::vec3(1.0f, 2.0f, 0.0f), 0.3f, 1.0f) };
			train.Angles.resize(2);
			// At -0.5 the two hinges cross +-pi at different steps, so a missed turn on one is never cancelled by the other's.
			train.Ratios = { -0.5f };
			static_cast<void>(CreateCoupling(*world, PhysicsJointType::Gear, train.Gears[1].Hinge, train.Gears[0].Hinge, -0.5f));
			double worst = 0.0;
			for (int step = 0; step < 630; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
				if (step >= 30)
					worst = std::max(worst, train.GetWorstPhase());
			}
			CHECK(train.Angles[0].Angle / TwoPi > 550.0);
			CAPTURE(worst);
			CHECK(worst < 1.0e-3);
		}

		TEST_CASE("PhysicsWorld: a gear pair on a swinging frame couples the gears' turns relative to the frame")
		{
			// A 4 kg plate swinging on a hinge 1 m above it carries two gears hinged to it about Z, the axis it swings about; a
			// motor drives one relative to the plate. In world angular velocities the plate's swing would enter the coupling.
			Scope<PhysicsWorld> world = CreateWorld();
			const glm::vec3 platePosition(0.0f, 2.0f, 0.0f);
			const BodyHandle plate = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f, 0.1f, 0.05f) }, platePosition, 4.0f);
			static_cast<void>(CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = plate, .Frame = PhysicsJointFrame{ .Point = glm::vec3(0.0f, 1.0f, 0.0f), .Axis = AxisZ, .Normal = AxisX }, .ConnectedFrame = PhysicsJointFrame{ .Point = glm::vec3(0.0f, 3.0f, 0.0f), .Axis = AxisZ, .Normal = AxisX } }));
			Train train;
			train.Frame = plate;
			train.Gears = { CreateGear(*world, glm::vec3(-0.3f, 2.0f, 0.0f), 0.15f, 1.0f, VelocityMotor(5.0f, 100.0f), plate, platePosition),
				CreateGear(*world, glm::vec3(0.3f, 2.0f, 0.0f), 0.15f, 1.0f, {}, plate, platePosition) };
			train.Angles.resize(2);
			train.Ratios = { -1.0f };
			static_cast<void>(CreateCoupling(*world, PhysicsJointType::Gear, train.Gears[1].Hinge, train.Gears[0].Hinge, -1.0f));
			world->SetAngularVelocity(plate, glm::vec3(0.0f, 0.0f, 4.0f));
			world->SetLinearVelocity(plate, glm::vec3(4.0f, 0.0f, 0.0f));
			double worst = 0.0;
			float fastestSwing = 0.0f;
			for (int step = 0; step < 600; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
				fastestSwing = std::max(fastestSwing, std::abs(world->GetAngularVelocity(plate).z));
				worst = std::max(worst, train.GetWorstPhase());
			}
			CHECK(fastestSwing > 2.0f);
			CHECK(train.Angles[0].Angle > 40.0);
			CAPTURE(worst);
			CHECK(worst < 1.0e-3);
		}

		TEST_CASE("PhysicsWorld: two equal gears on one light swinging plate stay in phase")
		{
			// Both gears' frames are one plate a tenth of a gear's inertia, the three turning about one axis (the gears on the
			// plate's shaft, the plate on the world's), the plate swinging back and forth on its hinge's spring (a Position motor
			// to angle 0) while the gears spin against each other: the plate is one body of the coupling's effective mass, its two
			// shares summed; counted as two bodies the effective mass would be nearly twice too large, and each velocity iteration
			// would overshoot.
			Scope<PhysicsWorld> world = CreateWorld();
			const glm::vec3 axisPoint(0.0f, 2.0f, 0.0f);
			// Gears: 1 kg spheres of 0.2 m, inertia 0.016; the plate: 0.1 kg, 0.4 by 0.04 m about Z, inertia 0.00135.
			const BodyHandle plate = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f, 0.02f, 0.02f) }, axisPoint, 0.1f);
			static_cast<void>(CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = plate, .Frame = PhysicsJointFrame{ .Point = glm::vec3(0.0f), .Axis = AxisZ, .Normal = AxisX }, .ConnectedFrame = PhysicsJointFrame{ .Point = axisPoint, .Axis = AxisZ, .Normal = AxisX }, .Settings = PhysicsJointSettings{ .Motor = PhysicsJointMotor::Position, .MotorMaxForce = 100.0f, .MotorFrequency = 2.0f, .MotorDamping = 0.0f } }));
			Train train;
			train.Frame = plate;
			train.Gears = { CreateGear(*world, axisPoint, 0.2f, 1.0f, {}, plate, axisPoint), CreateGear(*world, axisPoint, 0.2f, 1.0f, {}, plate, axisPoint) };
			train.Angles.resize(2);
			train.Ratios = { -1.0f };
			static_cast<void>(CreateCoupling(*world, PhysicsJointType::Gear, train.Gears[1].Hinge, train.Gears[0].Hinge, -1.0f));
			world->SetAngularVelocity(plate, glm::vec3(0.0f, 0.0f, 4.0f));
			world->SetAngularVelocity(train.Gears[0].Body, glm::vec3(0.0f, 0.0f, 7.0f));
			world->SetAngularVelocity(train.Gears[1].Body, glm::vec3(0.0f, 0.0f, 1.0f));
			double worst = 0.0;
			float fastestSwing = 0.0f;
			for (int step = 0; step < 600; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
				fastestSwing = std::max(fastestSwing, std::abs(world->GetAngularVelocity(plate).z));
				if (step >= 1)
					worst = std::max(worst, train.GetWorstPhase());
			}
			CHECK(fastestSwing > 1.0f);
			CHECK(std::abs(train.Angles[0].Angle) > 5.0);
			// The summed shares keep it within a few 1e-6 rad; counted apart they let it slip to about 1e-3.
			CAPTURE(worst);
			CHECK(worst < 1.0e-4);
		}

		TEST_CASE("PhysicsWorld: a crank driving a gear train accelerates as the train's reflected inertia gives")
		{
			// A crank turned by 1 N m drives gear 1 at -1.5 times its turns and gear 2 at -2/3 of gear 1's: the crank feels
			// I_crank + 1.5^2 I_1 + 1 I_2, so after 1 s it spins at 1 / that rad/s.
			Scope<PhysicsWorld> world = CreateWorld();
			const Gear crank = CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, 2.0f);
			const Gear first = CreateGear(*world, glm::vec3(1.0f, 2.0f, 0.0f), 0.3f, 1.0f);
			const Gear second = CreateGear(*world, glm::vec3(2.0f, 2.0f, 0.0f), 0.25f, 3.0f);
			static_cast<void>(CreateCoupling(*world, PhysicsJointType::Gear, first.Hinge, crank.Hinge, -1.5f));
			static_cast<void>(CreateCoupling(*world, PhysicsJointType::Gear, second.Hinge, first.Hinge, -2.0f / 3.0f));
			for (int step = 0; step < 60; ++step)
			{
				world->AddTorque(crank.Body, glm::vec3(0.0f, 0.0f, 1.0f));
				REQUIRE(world->Step(FixedDelta, 1).has_value());
			}
			const double inertia = 0.4 * (2.0 * 0.2 * 0.2 + 1.5 * 1.5 * 1.0 * 0.3 * 0.3 + 1.0 * 3.0 * 0.25 * 0.25);
			CHECK(world->GetAngularVelocity(crank.Body).z == doctest::Approx(1.0 / inertia).epsilon(0.01));
			CHECK(world->GetAngularVelocity(first.Body).z == doctest::Approx(-1.5 / inertia).epsilon(0.01));
			CHECK(world->GetAngularVelocity(second.Body).z == doctest::Approx(1.0 / inertia).epsilon(0.01));
		}

		TEST_CASE("PhysicsWorld: a gear welded to the world stops its train and the crank under a constant torque")
		{
			// A crank and five 1 kg gears at the sacristy lock's ratios, the last welded to the world where it stands (the wedge),
			// and 50 N m on the crank from rest for 10 s: the jam holds, the crank creeping back within a milliradian by the end; its
			// first give, before the train's impulses meet the weld, shrinks as the couplings' velocity steps rise.
			const auto jam = [](uint32_t velocitySteps, float& peak, float& settled)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const std::array<float, 5> ratios = { -1.5f, -2.0f / 3.0f, -0.75f, -4.0f / 3.0f, -1.25f };
				std::vector<Gear> gears{ CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.3f, 1.0f) };
				JointHandle crankMesh{};
				for (size_t index = 0; index < ratios.size(); ++index)
				{
					gears.push_back(CreateGear(*world, glm::vec3(0.7f * static_cast<float>(index + 1), 2.0f, 0.0f), 0.3f, 1.0f));
					const JointHandle mesh = CreateCoupling(*world, PhysicsJointType::Gear, gears.back().Hinge, gears[index].Hinge, ratios[index], velocitySteps);
					crankMesh = index == 0 ? mesh : crankMesh;
				}
				const glm::vec3 last = world->GetPose(gears.back().Body).Position;
				static_cast<void>(CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Fixed, .Body = gears.back().Body, .Frame = PhysicsJointFrame{}, .ConnectedFrame = PhysicsJointFrame{ .Point = last } }));
				peak = 0.0f;
				settled = 0.0f;
				for (int step = 0; step < 600; ++step)
				{
					world->AddTorque(gears.front().Body, glm::vec3(0.0f, 0.0f, 50.0f));
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const float creep = std::abs(world->GetJointState(gears.front().Hinge).Value);
					peak = std::max(peak, creep);
					settled = creep;
				}
				for (const Gear& gear : gears)
					CHECK(std::abs(world->GetAngularVelocity(gear.Body).z) < 0.01f);
				// The crank's mesh holds its 50 N m: 1.5 times its torque on the first gear (the coupling's own reading).
				CHECK(world->GetJointState(crankMesh).Torque == doctest::Approx(50.0 / 1.5).epsilon(0.02));
			};
			std::array<float, 3> peaks{};
			std::array<float, 3> settled{};
			jam(0, peaks[0], settled[0]);
			jam(20, peaks[1], settled[1]);
			jam(60, peaks[2], settled[2]);
			CAPTURE(peaks[0]);
			CAPTURE(peaks[1]);
			CAPTURE(peaks[2]);
			for (const float creep : settled)
				CHECK(creep < 1.0e-3f);
			CHECK(peaks[1] < 0.1f);
			CHECK(peaks[2] < peaks[1]);
			CHECK(peaks[1] < peaks[0]);
		}

		TEST_CASE("PhysicsWorld: a rack travels MetresPerTurn along its slider for each turn of its pinion")
		{
			// A pinion turning 1 turn/s about Z drives a rack on a slider along X at 0.3 m a turn: 3 turns, 0.9 m. Torque flows
			// both ways: the rack driven by its own motor turns the pinion back.
			Scope<PhysicsWorld> world = CreateWorld();
			const Gear pinion = CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.05f, 1.0f, VelocityMotor(static_cast<float>(TwoPi)));
			const BodyHandle rack = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.05f, 0.05f) }, glm::vec3(0.0f, 1.5f, 0.0f), 2.0f);
			const JointHandle slider = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Slider, .Body = rack, .Frame = PhysicsJointFrame{}, .ConnectedFrame = PhysicsJointFrame{ .Point = glm::vec3(0.0f, 1.5f, 0.0f) } });
			const JointHandle coupling = CreateCoupling(*world, PhysicsJointType::RackAndPinion, pinion.Hinge, slider, 0.3f);
			UnwrappedAngle angle;
			for (int step = 0; step < 180; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				angle.Update(world->GetJointState(pinion.Hinge).Value, GetRelativeSpin(*world, pinion));
			}
			CHECK(angle.Angle / TwoPi == doctest::Approx(3.0).epsilon(0.01));
			CHECK(static_cast<double>(world->GetJointState(slider).Value) == doctest::Approx(0.3 * angle.Angle / TwoPi).epsilon(1.0e-3));
			const PhysicsJointState reading = world->GetJointState(coupling);
			CHECK(std::abs(reading.Value) < 1.0e-4f);
			CHECK(reading.Point.y == doctest::Approx(2.0).epsilon(1.0e-3));
			CHECK(reading.ConnectedPoint.y == doctest::Approx(1.5).epsilon(1.0e-3));

			// The pinion's motor off, the rack driven back at 0.6 m/s by a slider motor: the pinion turns -2 turns a second.
			REQUIRE(world->SetJointSettings(pinion.Hinge, {}).has_value());
			REQUIRE(world->SetJointSettings(slider, PhysicsJointSettings{ .Motor = PhysicsJointMotor::Velocity, .MotorTargetVelocity = -0.6f, .MotorMaxForce = 1.0e4f }).has_value());
			for (int step = 0; step < 60; ++step)
				REQUIRE(world->Step(FixedDelta, 1).has_value());
			CHECK(world->GetAngularVelocity(pinion.Body).z == doctest::Approx(-2.0 * TwoPi).epsilon(0.01));
			CHECK(world->GetJointState(coupling).Force > 0.0f);
		}

		TEST_CASE("PhysicsWorld: a coupling keeps its turn count when a gear's MaxAngularVelocity holds it below its train's speed")
		{
			// A 10 kg crank of 0.3 m driven at 12 rad/s and a 1 kg gear of 0.1 m at ratio -25, its MaxAngularVelocity the
			// RigidBody component's default 47.12 rad/s: the solve brings the gear near -300 rad/s, but the integration turns it
			// at its clamp, so a prediction from the solve's own velocity would count a whole turn too many at every step. The
			// gear lags while it is held; with the motor off the train slows until the clamp lets go, and the coupling closes the
			// lag. Throughout, the coupling's count and error agree with the test's own unwrapped angles.
			Scope<PhysicsWorld> world = CreateWorld();
			Train train;
			train.Gears = { CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.3f, 10.0f, VelocityMotor(12.0f)),
				CreateGear(*world, glm::vec3(1.0f, 2.0f, 0.0f), 0.1f, 1.0f, {}, {}, glm::vec3(0.0f), 47.12f) };
			train.Angles.resize(2);
			train.Ratios = { -25.0f };
			const JointHandle gear = CreateCoupling(*world, PhysicsJointType::Gear, train.Gears[1].Hinge, train.Gears[0].Hinge, -25.0f);
			const auto phaseNow = [&train]()
			{
				return train.Angles[1].Angle - static_cast<double>(train.Ratios[0]) * train.Angles[0].Angle;
			};
			const auto turnsNow = [&train]()
			{
				return static_cast<int64_t>(std::floor(train.Angles[1].Angle / TwoPi + 0.5));
			};
			for (int step = 0; step < 240; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
			}
			// Held back by its clamp, the gear lags its train by whole turns, and the coupling reads that lag as it is.
			CHECK(std::abs(phaseNow()) > 1.0);
			CHECK(world->GetJointCouplingPhase(gear).Turns1 == turnsNow());
			CHECK(static_cast<double>(world->GetJointState(gear).Value) == doctest::Approx(phaseNow()).epsilon(1.0e-4));

			REQUIRE(world->SetJointSettings(train.Gears[0].Hinge, {}).has_value());
			for (int step = 0; step < 240; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
			}
			CHECK(world->GetJointCouplingPhase(gear).Turns1 == turnsNow());
			CAPTURE(phaseNow());
			CHECK(std::abs(phaseNow()) < 1.0e-3);
			CHECK(std::abs(world->GetJointState(gear).Value) < 1.0e-3f);
		}

		TEST_CASE("PhysicsWorld: a coupling meshes again where its gears are when its ratio changes or a body of it is placed")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const Gear a = CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, 1.0f, VelocityMotor(2.0f));
			const Gear b = CreateGear(*world, glm::vec3(1.0f, 2.0f, 0.0f), 0.2f, 1.0f);
			const JointHandle mesh = CreateCoupling(*world, PhysicsJointType::Gear, b.Hinge, a.Hinge, -1.0f);
			for (int step = 0; step < 30; ++step)
				REQUIRE(world->Step(FixedDelta, 1).has_value());

			// The ratio changed in place: the coupling meshes at its next step where the gears then are, with no turns counted.
			PhysicsJointSettings settings{};
			settings.Coupling.Ratio = -2.0f;
			REQUIRE(world->SetJointSettings(mesh, settings).has_value());
			CHECK(world->GetJointCouplingPhase(mesh).Remesh);
			CHECK(world->GetJointState(mesh).Value == 0.0f);
			const float readingB = world->GetJointState(b.Hinge).Value;
			const float readingA = world->GetJointState(a.Hinge).Value;
			REQUIRE(world->Step(FixedDelta, 1).has_value());
			PhysicsJointCouplingPhase phase = world->GetJointCouplingPhase(mesh);
			CHECK_FALSE(phase.Remesh);
			CHECK(phase.Zero1 == readingB);
			CHECK(phase.Zero2 == readingA);
			CHECK(phase.Turns1 == 0);
			CHECK(phase.Turns2 == 0);
			// The train then holds -2 from there.
			Train train;
			train.Gears = { a, b };
			train.Angles = { UnwrappedAngle{ .Angle = 0.0, .Last = readingA }, UnwrappedAngle{ .Angle = 0.0, .Last = readingB } };
			train.Ratios = { -2.0f };
			train.Track(*world);
			double worst = 0.0;
			for (int step = 0; step < 180; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				train.Track(*world);
				if (step >= 60)
					worst = std::max(worst, train.GetWorstPhase());
			}
			CHECK(GetRelativeSpin(*world, b) == doctest::Approx(-4.0).epsilon(0.01));
			CAPTURE(worst);
			CHECK(worst < 1.0e-3);

			// Gear b placed 2 rad further about its axis: the coupling meshes there at its next step rather than turning the
			// train back.
			const PhysicsPose pose = world->GetPose(b.Body);
			world->SetPose(b.Body, PhysicsPose{ .Position = pose.Position, .Rotation = glm::angleAxis(2.0f, AxisZ) * pose.Rotation }, true);
			CHECK(world->GetJointCouplingPhase(mesh).Remesh);
			const float placedB = world->GetJointState(b.Hinge).Value;
			REQUIRE(world->Step(FixedDelta, 1).has_value());
			phase = world->GetJointCouplingPhase(mesh);
			CHECK_FALSE(phase.Remesh);
			CHECK(phase.Zero1 == placedB);
			CHECK(phase.Turns1 == 0);
		}

		TEST_CASE("PhysicsWorld: destroying a coupled joint or its body destroys the coupling first, and its handle goes invalid")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const Gear a = CreateGear(*world, glm::vec3(0.0f, 2.0f, 0.0f), 0.2f, 1.0f, VelocityMotor(2.0f));
			const Gear b = CreateGear(*world, glm::vec3(1.0f, 2.0f, 0.0f), 0.2f, 1.0f);
			const Gear c = CreateGear(*world, glm::vec3(2.0f, 2.0f, 0.0f), 0.2f, 1.0f);
			const JointHandle ab = CreateCoupling(*world, PhysicsJointType::Gear, b.Hinge, a.Hinge, -1.0f);
			const JointHandle bc = CreateCoupling(*world, PhysicsJointType::Gear, c.Hinge, b.Hinge, -1.0f);
			for (int step = 0; step < 10; ++step)
				REQUIRE(world->Step(FixedDelta, 1).has_value());
			CHECK(world->GetJointCount() == 5);

			// A's hinge: the coupling naming it goes first, the other stays.
			world->DestroyJoint(a.Hinge);
			CHECK_FALSE(world->IsJointValid(ab));
			CHECK(world->IsJointValid(bc));
			CHECK(world->GetJointCount() == 3);
			CHECK(world->GetJointCouplingPhase(ab) == PhysicsJointCouplingPhase{});
			// C's body: its hinge and the coupling over it go.
			world->DestroyBody(c.Body);
			CHECK_FALSE(world->IsJointValid(bc));
			CHECK_FALSE(world->IsJointValid(c.Hinge));
			CHECK(world->GetJointCount() == 1);
			for (int step = 0; step < 10; ++step)
				REQUIRE(world->Step(FixedDelta, 1).has_value());
			// A coupling over a body destroyed through its frame: a gear hinged to a plate goes with the plate.
			const BodyHandle plate = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f, 0.1f, 0.1f) }, glm::vec3(0.0f, 5.0f, 0.0f), 1.0f, PhysicsMotionType::Kinematic);
			const Gear d = CreateGear(*world, glm::vec3(-0.3f, 5.0f, 0.0f), 0.1f, 1.0f, {}, plate, glm::vec3(0.0f, 5.0f, 0.0f));
			const JointHandle bd = CreateCoupling(*world, PhysicsJointType::Gear, d.Hinge, b.Hinge, 2.0f);
			world->DestroyBody(plate);
			CHECK_FALSE(world->IsJointValid(bd));
			CHECK_FALSE(world->IsJointValid(d.Hinge));
			CHECK(world->IsJointValid(b.Hinge));
			for (int step = 0; step < 10; ++step)
				REQUIRE(world->Step(FixedDelta, 1).has_value());
		}
	}

}
