#include "TestsPCH.h"

#include "Engine/Physics/PhysicsWorld.h"

#include "Engine/Core/Hash.h"
#include "Engine/Physics/PhysicsJoint.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

// The physics world's joints (M37, Docs/Decisions/0054-m37-joints.md decision 2; Architecture §9.10): each type against an
// analytic case (a pendulum's period, a motor reaching its target, limits holding, a weld reading its load), what CreateJoint
// refuses before Jolt sees it, a body's joints destroyed with it, SetShape moving a joint's centre-of-mass offset,
// CollideConnected in both of Jolt's collision passes, and one state reached through two creation orders. ECS-agnostic:
// bodies and joints are created directly. M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3B): the point, swing-twist,
// cone, six-DOF, path and pulley joints, joint tuning (soft limits, one-way motors, solver steps), and the refusals and
// orders extended to every type; the couplings are in PhysicsJointCouplingTests.cpp.

namespace Engine {

	namespace {

		constexpr float FixedDelta = 1.0f / 60.0f;
		constexpr float Gravity = 9.81f;

		Scope<PhysicsWorld> CreateWorld()
		{
			Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		Ref<const PhysicsShape> CreateShape(const PhysicsShapeGeometry& geometry, const glm::vec3& offset = glm::vec3(0.0f))
		{
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = geometry, .Position = offset } } });
			REQUIRE_MESSAGE(shape.has_value(), shape.error().ToString());
			return std::move(*shape);
		}

		// A body of `geometry` at `position` without damping (so analytic cases hold), of `type`.
		BodyHandle CreateBody(PhysicsWorld& world, const PhysicsShapeGeometry& geometry, const glm::vec3& position, PhysicsMotionType type = PhysicsMotionType::Dynamic,
			float mass = 1.0f, PhysicsMotionQuality quality = PhysicsMotionQuality::Discrete)
		{
			BodyDescription description;
			description.Shape = CreateShape(geometry);
			description.MotionType = type;
			description.Pose.Position = position;
			description.Mass = mass;
			description.LinearDamping = 0.0f;
			description.AngularDamping = 0.0f;
			description.AllowSleeping = false;
			description.MotionQuality = quality;
			Result<BodyHandle> body = world.CreateBody(description);
			REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
			return *body;
		}

		// A frame at `point` with `axis` and a normal perpendicular to it.
		PhysicsJointFrame MakeFrame(const glm::vec3& point, const glm::vec3& axis = glm::vec3(1.0f, 0.0f, 0.0f), const glm::vec3& normal = glm::vec3(0.0f, 1.0f, 0.0f))
		{
			return PhysicsJointFrame{ .Point = point, .Axis = axis, .Normal = normal };
		}

		JointHandle CreateJoint(PhysicsWorld& world, const PhysicsJointDescription& description)
		{
			Result<JointHandle> joint = world.CreateJoint(description);
			REQUIRE_MESSAGE(joint.has_value(), joint.error().ToString());
			return *joint;
		}

		void StepWorld(PhysicsWorld& world, uint32_t steps)
		{
			for (uint32_t step = 0; step < steps; ++step)
				REQUIRE(world.Step(FixedDelta, 1).has_value());
		}

		// Whether `contacts` holds a record between `a` and `b`, in either order.
		bool HasContact(const std::vector<ContactEvent>& contacts, BodyHandle a, BodyHandle b)
		{
			return std::any_of(contacts.begin(), contacts.end(), [a, b](const ContactEvent& event)
			{
				return (event.BodyA == a && event.BodyB == b) || (event.BodyA == b && event.BodyB == a);
			});
		}

		// M69: a weightless body (GravityFactor 0) of `geometry` at `position`, without damping.
		BodyHandle CreateWeightlessBody(PhysicsWorld& world, const PhysicsShapeGeometry& geometry, const glm::vec3& position, float mass = 1.0f)
		{
			BodyDescription description;
			description.Shape = CreateShape(geometry);
			description.Pose.Position = position;
			description.Mass = mass;
			description.LinearDamping = 0.0f;
			description.AngularDamping = 0.0f;
			description.GravityFactor = 0.0f;
			description.AllowSleeping = false;
			Result<BodyHandle> body = world.CreateBody(description);
			REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
			return *body;
		}

		// M69: a looping path of four points on a circle of `radius` about the origin in the XZ plane, counter-clockwise seen
		// from above, its tangents a quarter circle's (so the Hermite curve is near a circle) and its normals up.
		PhysicsJointPath MakeCirclePath(float radius)
		{
			const float tangent = radius * 1.5708f;
			PhysicsJointPath path;
			path.Looping = true;
			path.Points = { PhysicsJointPathPoint{ .Position = glm::vec3(radius, 0.0f, 0.0f), .Tangent = glm::vec3(0.0f, 0.0f, -tangent), .Normal = glm::vec3(0.0f, 1.0f, 0.0f) },
				PhysicsJointPathPoint{ .Position = glm::vec3(0.0f, 0.0f, -radius), .Tangent = glm::vec3(-tangent, 0.0f, 0.0f), .Normal = glm::vec3(0.0f, 1.0f, 0.0f) },
				PhysicsJointPathPoint{ .Position = glm::vec3(-radius, 0.0f, 0.0f), .Tangent = glm::vec3(0.0f, 0.0f, tangent), .Normal = glm::vec3(0.0f, 1.0f, 0.0f) },
				PhysicsJointPathPoint{ .Position = glm::vec3(0.0f, 0.0f, radius), .Tangent = glm::vec3(tangent, 0.0f, 0.0f), .Normal = glm::vec3(0.0f, 1.0f, 0.0f) } };
			return path;
		}

		// XXH64 of each body's pose and velocities (float bit patterns), in the order given.
		uint64_t HashBodies(const PhysicsWorld& world, const std::vector<BodyHandle>& bodies)
		{
			XXH64Hasher hasher(0);
			for (const BodyHandle body : bodies)
			{
				const PhysicsPose pose = world.GetPose(body);
				for (const float value : { pose.Position.x, pose.Position.y, pose.Position.z, pose.Rotation.x, pose.Rotation.y, pose.Rotation.z, pose.Rotation.w })
					hasher.UpdateU64(std::bit_cast<uint32_t>(value));
				const glm::vec3 linear = world.GetLinearVelocity(body);
				const glm::vec3 angular = world.GetAngularVelocity(body);
				for (const float value : { linear.x, linear.y, linear.z, angular.x, angular.y, angular.z })
					hasher.UpdateU64(std::bit_cast<uint32_t>(value));
			}
			return hasher.Digest();
		}

		// A chain of four boxes hanging from a static beam on hinges, distance joints and a weld, its joints created in
		// `forward` order or in reverse, each with the priority of its place in the forward order; the bodies' hash after
		// 120 steps.
		uint64_t RunChain(bool forward)
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle beam = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(2.0f, 0.1f, 0.1f) }, glm::vec3(0.0f, 5.0f, 0.0f),
				PhysicsMotionType::Static);
			std::vector<BodyHandle> links;
			for (int link = 0; link < 4; ++link)
			{
				links.push_back(CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f, 0.25f, 0.1f) },
					glm::vec3(0.0f, 4.5f - 0.6f * static_cast<float>(link), 0.0f)));
			}
			std::vector<PhysicsJointDescription> joints;
			joints.push_back(PhysicsJointDescription{ .Type = PhysicsJointType::Hinge,
				.Body = links[0],
				.ConnectedBody = beam,
				.Frame = MakeFrame(glm::vec3(0.0f, 0.25f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)),
				.ConnectedFrame = MakeFrame(glm::vec3(0.0f, -0.25f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)) });
			// Links 1 and 2 on distance joints held at their 0.1 m (rods, always in force, so each joint shares a body with the next
			// and the solve order shows in the result), link 3 welded where it hangs.
			for (size_t link = 1; link < links.size(); ++link)
			{
				const bool weld = link == 3;
				joints.push_back(PhysicsJointDescription{ .Type = weld ? PhysicsJointType::Fixed : PhysicsJointType::Distance,
					.Body = links[link],
					.ConnectedBody = links[link - 1],
					.Frame = MakeFrame(glm::vec3(0.0f, weld ? 0.3f : 0.25f, 0.0f)),
					.ConnectedFrame = MakeFrame(glm::vec3(0.0f, weld ? -0.3f : -0.25f, 0.0f)),
					.Settings = PhysicsJointSettings{ .LowerLimit = 0.1f, .UpperLimit = 0.1f } });
			}
			for (size_t index = 0; index < joints.size(); ++index)
				joints[index].Priority = static_cast<uint32_t>(index);
			if (!forward)
				std::reverse(joints.begin(), joints.end());
			for (const PhysicsJointDescription& joint : joints)
				static_cast<void>(CreateJoint(*world, joint));
			// A kick, so the chain swings and every joint works.
			world->SetLinearVelocity(links[3], glm::vec3(2.0f, 0.0f, 1.0f));
			StepWorld(*world, 120);
			return HashBodies(*world, links);
		}

		// M69: every new type in one island (a box swinging on a point joint from a static beam, carrying a swing-twist, a cone
		// and a six-DOF link, a cart on a path, two pulley weights, and a gear pair and a rack on hinges and a slider), the plain
		// joints created in `forward` order or in reverse and the couplings after them in the same order, each with the
		// priority of its place in the forward order; the bodies' hash after 120 steps.
		uint64_t RunMechanism(bool forward)
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle beam = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(4.0f, 0.1f, 0.1f) }, glm::vec3(0.0f, 6.0f, 0.0f), PhysicsMotionType::Static);
			const BoxShapeGeometry link{ .HalfExtents = glm::vec3(0.1f, 0.25f, 0.1f) };
			std::vector<BodyHandle> bodies;
			for (int index = 0; index < 4; ++index)
				bodies.push_back(CreateBody(*world, link, glm::vec3(0.0f, 5.5f - 0.6f * static_cast<float>(index), 0.0f)));
			const BodyHandle cart = CreateWeightlessBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(2.0f, 1.0f, 0.0f));
			const BodyHandle weightA = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(-3.0f, 3.0f, 0.0f), PhysicsMotionType::Dynamic, 2.0f);
			const BodyHandle weightB = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(-2.0f, 3.0f, 0.0f));
			const BodyHandle gearA = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.2f }, glm::vec3(3.0f, 3.0f, 0.0f));
			const BodyHandle gearB = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.3f }, glm::vec3(3.0f, 2.0f, 0.0f));
			const BodyHandle rack = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f, 0.05f, 0.05f) }, glm::vec3(3.0f, 1.0f, 0.0f));
			for (const BodyHandle body : { cart, weightA, weightB, gearA, gearB, rack })
				bodies.push_back(body);

			const glm::vec3 z(0.0f, 0.0f, 1.0f);
			const glm::vec3 x(1.0f, 0.0f, 0.0f);
			std::vector<PhysicsJointDescription> joints;
			joints.push_back({ .Type = PhysicsJointType::Point, .Body = bodies[0], .ConnectedBody = beam, .Frame = MakeFrame(glm::vec3(0.0f, 0.25f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, -0.25f, 0.0f)) });
			PhysicsJointDescription swingTwist{ .Type = PhysicsJointType::SwingTwist, .Body = bodies[1], .ConnectedBody = bodies[0], .Frame = MakeFrame(glm::vec3(0.0f, 0.3f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), x), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, -0.3f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), x) };
			swingTwist.Settings.SwingTwist.TwistMinAngle = -0.2f;
			swingTwist.Settings.SwingTwist.TwistMaxAngle = 0.3f;
			joints.push_back(swingTwist);
			PhysicsJointDescription cone{ .Type = PhysicsJointType::Cone, .Body = bodies[2], .ConnectedBody = bodies[1], .Frame = MakeFrame(glm::vec3(0.0f, 0.3f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), x), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, -0.3f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), x) };
			cone.Settings.Cone.HalfConeAngle = 0.4f;
			joints.push_back(cone);
			PhysicsJointDescription sixDof{ .Type = PhysicsJointType::SixDof, .Body = bodies[3], .ConnectedBody = bodies[2], .Frame = MakeFrame(glm::vec3(0.0f, 0.3f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, -0.3f, 0.0f)) };
			for (size_t axis = 0; axis < 6; ++axis)
				sixDof.Settings.SixDof.Axes[axis].Mode = axis == 0 ? PhysicsJointAxisMode::Limited : PhysicsJointAxisMode::Fixed;
			sixDof.Settings.SixDof.Axes[0].Lower = -0.05f;
			sixDof.Settings.SixDof.Axes[0].Upper = 0.05f;
			joints.push_back(sixDof);
			PhysicsJointDescription path{ .Type = PhysicsJointType::Path, .Body = cart, .Frame = MakeFrame(glm::vec3(0.0f)) };
			path.Path = MakeCirclePath(2.0f);
			for (PhysicsJointPathPoint& point : path.Path.Points)
				point.Position.y += 1.0f;
			path.Settings.Motor = PhysicsJointMotor::Velocity;
			path.Settings.MotorTargetVelocity = 1.0f;
			joints.push_back(path);
			PhysicsJointDescription pulley{ .Type = PhysicsJointType::Pulley, .Body = weightB, .ConnectedBody = weightA, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f)) };
			pulley.FixedPoints = { glm::vec3(-2.0f, 5.0f, 0.0f), glm::vec3(-3.0f, 5.0f, 0.0f) };
			pulley.Settings.Pulley.Ratio = 1.5f;
			joints.push_back(pulley);
			joints.push_back({ .Type = PhysicsJointType::Hinge, .Body = gearA, .Frame = MakeFrame(glm::vec3(0.0f), z, x), .ConnectedFrame = MakeFrame(glm::vec3(3.0f, 3.0f, 0.0f), z, x), .Settings = PhysicsJointSettings{ .Motor = PhysicsJointMotor::Velocity, .MotorTargetVelocity = 3.0f } });
			joints.push_back({ .Type = PhysicsJointType::Hinge, .Body = gearB, .Frame = MakeFrame(glm::vec3(0.0f), z, x), .ConnectedFrame = MakeFrame(glm::vec3(3.0f, 2.0f, 0.0f), z, x) });
			joints.push_back({ .Type = PhysicsJointType::Slider, .Body = rack, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(3.0f, 1.0f, 0.0f)) });
			for (size_t index = 0; index < joints.size(); ++index)
				joints[index].Priority = static_cast<uint32_t>(index);
			const size_t plainCount = joints.size();

			std::vector<JointHandle> handles(plainCount);
			std::vector<size_t> order(plainCount);
			for (size_t index = 0; index < plainCount; ++index)
				order[index] = forward ? index : plainCount - 1 - index;
			for (const size_t index : order)
				handles[index] = CreateJoint(*world, joints[index]);
			PhysicsJointDescription gear{ .Type = PhysicsJointType::Gear, .Priority = static_cast<uint32_t>(plainCount) };
			gear.Coupled = { handles[6], handles[7] };
			gear.Settings.Coupling.Ratio = -1.5f;
			PhysicsJointDescription rackAndPinion{ .Type = PhysicsJointType::RackAndPinion, .Priority = static_cast<uint32_t>(plainCount + 1) };
			rackAndPinion.Coupled = { handles[7], handles[8] };
			rackAndPinion.Settings.Coupling.Ratio = 0.5f;
			if (forward)
			{
				static_cast<void>(CreateJoint(*world, gear));
				static_cast<void>(CreateJoint(*world, rackAndPinion));
			}
			else
			{
				static_cast<void>(CreateJoint(*world, rackAndPinion));
				static_cast<void>(CreateJoint(*world, gear));
			}
			world->SetLinearVelocity(bodies[3], glm::vec3(2.0f, 0.0f, 1.0f));
			StepWorld(*world, 120);
			return HashBodies(*world, bodies);
		}

	}

	TEST_SUITE("Physics")
	{
		TEST_CASE("PhysicsWorld: a hinge pendulum swings with the period of the analytic pendulum")
		{
			// A 0.05 m sphere 1 m below a hinge to the world about Z, pushed sideways at the bottom: a physical pendulum of
			// period 2 pi sqrt(I / (m g L)), I = 2/5 m r^2 + m L^2, times 1 + theta^2 / 16 for its amplitude of about 0.1 rad.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle bob = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.05f }, glm::vec3(0.0f, -1.0f, 0.0f));
			static_cast<void>(CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = bob, .Frame = MakeFrame(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)) }));
			world->SetLinearVelocity(bob, glm::vec3(0.3f, 0.0f, 0.0f));

			// The times x crosses 0 going from positive to negative, interpolated within the step.
			std::vector<double> crossings;
			float previous = world->GetPose(bob).Position.x;
			for (uint32_t step = 1; step <= 600 && crossings.size() < 3; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const float x = world->GetPose(bob).Position.x;
				if (previous > 0.0f && x <= 0.0f)
				{
					const double fraction = static_cast<double>(previous) / static_cast<double>(previous - x);
					crossings.push_back((static_cast<double>(step) - 1.0 + fraction) * static_cast<double>(FixedDelta));
				}
				previous = x;
			}
			REQUIRE(crossings.size() == 3);
			const double inertiaOverMassLength = (0.4 * 0.05 * 0.05 + 1.0) / 1.0;
			const double expected = 2.0 * std::numbers::pi * std::sqrt(inertiaOverMassLength / static_cast<double>(Gravity)) * (1.0 + 0.0096 / 16.0);
			CHECK(crossings[1] - crossings[0] == doctest::Approx(expected).epsilon(0.01));
			CHECK(crossings[2] - crossings[1] == doctest::Approx(expected).epsilon(0.01));
			// The bob stays 1 m from the pivot.
			CHECK(glm::length(world->GetPose(bob).Position) == doctest::Approx(1.0).epsilon(0.005));
		}

		TEST_CASE("PhysicsWorld: a hinge's velocity motor reaches its target velocity and its position motor its target angle")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			// A box turning about the vertical axis through its centre, so gravity puts no torque on it.
			const BodyHandle wheel = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f, 0.1f, 0.1f) }, glm::vec3(0.0f, 2.0f, 0.0f));
			const JointHandle hinge = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = wheel, .Frame = MakeFrame(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .Settings = PhysicsJointSettings{ .Motor = PhysicsJointMotor::Velocity, .MotorTargetVelocity = 1.5f, .MotorMaxForce = 1000.0f } });
			StepWorld(*world, 30);
			CHECK(world->GetAngularVelocity(wheel).y == doctest::Approx(1.5).epsilon(0.01));
			CHECK(world->GetPose(wheel).Position.y == doctest::Approx(2.0).epsilon(0.001));

			// In place: a position drive to 0.5 rad, from wherever it turned to.
			REQUIRE(world->SetJointSettings(hinge, PhysicsJointSettings{ .Motor = PhysicsJointMotor::Position, .MotorTargetPosition = 0.5f }).has_value());
			StepWorld(*world, 240);
			const PhysicsJointState reading = world->GetJointState(hinge);
			CHECK(reading.Value == doctest::Approx(0.5).epsilon(0.01));
			CHECK(std::abs(world->GetAngularVelocity(wheel).y) < 0.05f);
			// Where the joint is: both points at the pivot, the axis vertical as the world holds it.
			CHECK(glm::length(reading.Point - glm::vec3(0.0f, 2.0f, 0.0f)) < 0.002f);
			CHECK(glm::length(reading.ConnectedPoint - glm::vec3(0.0f, 2.0f, 0.0f)) < 1.0e-5f);
			CHECK(reading.Axis.y == doctest::Approx(1.0).epsilon(1.0e-5));
		}

		TEST_CASE("PhysicsWorld: a hinge's limits hold its angle and a motor's target is clamped to them")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			// A bar hinged about Z at its left end: gravity turns its free end down (a negative angle) until the lower limit.
			const BodyHandle bar = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.05f, 0.05f) }, glm::vec3(1.0f, 3.0f, 0.0f));
			const JointHandle hinge = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = bar, .Frame = MakeFrame(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = -0.3f, .UpperLimit = 0.4f } });
			StepWorld(*world, 180);
			CHECK(world->GetJointState(hinge).Value == doctest::Approx(-0.3).epsilon(0.03));

			// A position target beyond the upper limit drives it to the limit.
			REQUIRE(world->SetJointSettings(hinge,
							 PhysicsJointSettings{ .UseLimits = true,
								 .LowerLimit = -0.3f,
								 .UpperLimit = 0.4f,
								 .Motor = PhysicsJointMotor::Position,
								 .MotorTargetPosition = 1.2f,
								 .MotorMaxForce = 10000.0f,
								 .MotorFrequency = 8.0f })
					.has_value());
			StepWorld(*world, 240);
			CHECK(world->GetJointState(hinge).Value == doctest::Approx(0.4).epsilon(0.03));
		}

		TEST_CASE("PhysicsWorld: a slider moves its body only along its axis, driven by its motor until its limit")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle carriage = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(0.0f, 2.0f, 0.0f));
			const JointHandle slider = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Slider, .Body = carriage, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 2.0f, 0.0f)), .Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = -1.0f, .UpperLimit = 0.5f, .Motor = PhysicsJointMotor::Velocity, .MotorTargetVelocity = 2.0f, .MotorMaxForce = 1000.0f } });
			StepWorld(*world, 6);
			CHECK(world->GetLinearVelocity(carriage).x == doctest::Approx(2.0).epsilon(0.02));
			StepWorld(*world, 114);
			const PhysicsPose pose = world->GetPose(carriage);
			CHECK(world->GetJointState(slider).Value == doctest::Approx(0.5).epsilon(0.02));
			CHECK(pose.Position.x == doctest::Approx(0.5).epsilon(0.02));
			// Gravity never moves it off the rail, and it never turns.
			CHECK(pose.Position.y == doctest::Approx(2.0).epsilon(0.001));
			CHECK(std::abs(pose.Rotation.w) == doctest::Approx(1.0).epsilon(0.0001));
		}

		TEST_CASE("PhysicsWorld: a distance joint keeps its body between its minimum and maximum distance, and a spring lets it stretch")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle rigid = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(0.0f, 4.0f, 0.0f));
			const BodyHandle springy = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(3.0f, 4.0f, 0.0f));
			const JointHandle rope = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Distance, .Body = rigid, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 5.0f, 0.0f)), .Settings = PhysicsJointSettings{ .LowerLimit = 0.0f, .UpperLimit = 2.0f } });
			const JointHandle elastic = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Distance, .Body = springy, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(3.0f, 5.0f, 0.0f)), .Settings = PhysicsJointSettings{ .LowerLimit = 0.0f, .UpperLimit = 2.0f, .LimitFrequency = 1.0f, .LimitDamping = 0.2f } });
			float longestRigid = 0.0f;
			float longestSpringy = 0.0f;
			for (int step = 0; step < 240; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				longestRigid = std::max(longestRigid, world->GetJointState(rope).Value);
				longestSpringy = std::max(longestSpringy, world->GetJointState(elastic).Value);
			}
			// The rope stops the falling bob within a few centimetres of its length, as Jolt's position correction allows.
			CHECK(longestRigid < 2.05f);
			CHECK(world->GetJointState(rope).Value == doctest::Approx(2.0).epsilon(0.01));
			// The spring lets the rope stretch past its maximum on the fall.
			CHECK(longestSpringy > 2.1f);
			// The taut rope carries the bob's weight.
			CHECK(world->GetJointState(rope).Force == doctest::Approx(Gravity).epsilon(0.03));
		}

		TEST_CASE("PhysicsWorld: a fixed joint welds two bodies, and reads the force and torque of the load it carries")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			// A 10 kg box welded to the world 1 m to the side of its centre: it carries m g and a torque of m g times 1 m.
			const BodyHandle load = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(1.0f, 3.0f, 0.0f), PhysicsMotionType::Dynamic,
				10.0f);
			const JointHandle weld = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Fixed, .Body = load, .Frame = MakeFrame(glm::vec3(-1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 3.0f, 0.0f)) });
			CHECK(world->GetJointState(weld).Force == 0.0f);
			StepWorld(*world, 60);
			const PhysicsJointState reading = world->GetJointState(weld);
			CHECK(reading.Force == doctest::Approx(10.0f * Gravity).epsilon(0.01));
			CHECK(reading.Torque == doctest::Approx(10.0f * Gravity).epsilon(0.02));
			CHECK(reading.Value == 0.0f);
			CHECK(world->GetPose(load).Position.y == doctest::Approx(3.0).epsilon(0.002));

			// Two Dynamic bodies welded together fall onto the ground as one.
			const BodyHandle ground = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(20.0f, 0.5f, 20.0f) }, glm::vec3(0.0f, -0.5f, 0.0f),
				PhysicsMotionType::Static);
			static_cast<void>(ground);
			const BodyHandle left = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(5.0f, 2.0f, 0.0f));
			const BodyHandle right = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(6.0f, 2.5f, 0.0f));
			static_cast<void>(CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Fixed, .Body = right, .ConnectedBody = left, .Frame = MakeFrame(glm::vec3(-0.5f, -0.25f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.5f, 0.25f, 0.0f)) }));
			StepWorld(*world, 120);
			const glm::vec3 offset = glm::conjugate(world->GetPose(left).Rotation) * (world->GetPose(right).Position - world->GetPose(left).Position);
			CHECK(offset.x == doctest::Approx(1.0).epsilon(0.01));
			CHECK(offset.y == doctest::Approx(0.5).epsilon(0.02));
		}

		TEST_CASE("PhysicsWorld: destroying a body destroys its joints first, and their handles go invalid")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle a = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(0.0f, 2.0f, 0.0f));
			const BodyHandle b = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(1.0f, 2.0f, 0.0f));
			const JointHandle between = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Distance, .Body = b, .ConnectedBody = a, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f)), .Settings = PhysicsJointSettings{ .LowerLimit = 1.0f, .UpperLimit = 1.0f } });
			const JointHandle toWorld = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Fixed, .Body = a, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 2.0f, 0.0f)) });
			StepWorld(*world, 10);
			CHECK(world->GetJointCount() == 2);

			world->DestroyBody(a);
			CHECK_FALSE(world->IsJointValid(between));
			CHECK_FALSE(world->IsJointValid(toWorld));
			CHECK(world->GetJointCount() == 0);
			CHECK(world->GetJointState(between).Force == 0.0f);
			// A handle that names no live joint is ignored, and the world keeps stepping its free body.
			world->DestroyJoint(between);
			REQUIRE_FALSE(world->SetJointSettings(between, {}).has_value());
			const float before = world->GetPose(b).Position.y;
			StepWorld(*world, 30);
			CHECK(world->GetPose(b).Position.y < before - 0.5f);
		}

		TEST_CASE("PhysicsWorld: a joint's bodies never collide while CollideConnected is false, continuous casts included")
		{
			for (const bool collide : { false, true })
			{
				CAPTURE(collide);
				Scope<PhysicsWorld> world = CreateWorld();
				static_cast<void>(CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(20.0f, 0.5f, 20.0f) }, glm::vec3(0.0f, -0.5f, 0.0f),
					PhysicsMotionType::Static));
				// Two overlapping boxes resting on the ground, joined loosely.
				const BodyHandle a = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) }, glm::vec3(0.0f, 0.5f, 0.0f));
				const BodyHandle b = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) }, glm::vec3(0.6f, 0.5f, 0.0f));
				const JointHandle loose = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Distance, .Body = b, .ConnectedBody = a, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f)), .Settings = PhysicsJointSettings{ .CollideConnected = collide, .LowerLimit = 0.0f, .UpperLimit = 10.0f } });
				// A LinearCast bullet at 200 m/s towards a thin static wall it is joined to (its continuous cast would hit it).
				const BodyHandle wall = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.05f, 2.0f, 2.0f) }, glm::vec3(10.0f, 3.0f, 10.0f),
					PhysicsMotionType::Static);
				const BodyHandle bullet = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(5.0f, 3.0f, 10.0f), PhysicsMotionType::Dynamic, 1.0f,
					PhysicsMotionQuality::LinearCast);
				static_cast<void>(CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Distance, .Body = bullet, .ConnectedBody = wall, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f)), .Settings = PhysicsJointSettings{ .CollideConnected = collide, .LowerLimit = 0.0f, .UpperLimit = 100.0f } }));
				world->SetLinearVelocity(bullet, glm::vec3(200.0f, 0.0f, 0.0f));

				std::vector<ContactEvent> contacts;
				for (int step = 0; step < 5; ++step)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					std::vector<ContactEvent> stepContacts = world->DrainContactEvents();
					contacts.insert(contacts.end(), stepContacts.begin(), stepContacts.end());
				}
				CHECK(HasContact(contacts, a, b) == collide);
				CHECK(HasContact(contacts, bullet, wall) == collide);
				// Without the collision the bullet flew through the wall; with it, the wall stopped it.
				CHECK((world->GetPose(bullet).Position.x > 10.5f) == !collide);

				// Switched in place, the resting boxes collide afresh at the next step (or stop colliding).
				REQUIRE(world->SetJointSettings(loose, PhysicsJointSettings{ .CollideConnected = !collide, .LowerLimit = 0.0f, .UpperLimit = 10.0f }).has_value());
				std::vector<ContactEvent> switched;
				for (int step = 0; step < 3; ++step)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					std::vector<ContactEvent> stepContacts = world->DrainContactEvents();
					switched.insert(switched.end(), stepContacts.begin(), stepContacts.end());
				}
				const bool added = std::any_of(switched.begin(), switched.end(), [a, b](const ContactEvent& event)
				{
					return event.Kind == ContactEventKind::Added && ((event.BodyA == a && event.BodyB == b) || (event.BodyA == b && event.BodyB == a));
				});
				CHECK(added == !collide);
			}
		}

		TEST_CASE("PhysicsWorld: joint descriptions and settings Jolt would assert on are refused, and nothing reaches Jolt")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle a = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(0.0f, 2.0f, 0.0f));
			const BodyHandle b = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) }, glm::vec3(1.0f, 2.0f, 0.0f));
			const PhysicsJointDescription valid{ .Type = PhysicsJointType::Hinge,
				.Body = a,
				.ConnectedBody = b,
				.Frame = MakeFrame(glm::vec3(0.5f, 0.0f, 0.0f)),
				.ConnectedFrame = MakeFrame(glm::vec3(-0.5f, 0.0f, 0.0f)) };
			const auto refused = [&world](PhysicsJointDescription description)
			{
				const Result<JointHandle> joint = world->CreateJoint(description);
				return !joint.has_value() && joint.error().GetCode() == ErrorCode::InvalidArgument;
			};

			PhysicsJointDescription description = valid;
			// M69: an unknown type beyond the twelve.
			description.Type = static_cast<PhysicsJointType>(99);
			CHECK(refused(description));
			description = valid;
			description.Body = BodyHandle(12345);
			CHECK(refused(description));
			description = valid;
			description.ConnectedBody = BodyHandle(12345);
			CHECK(refused(description));
			description = valid;
			description.ConnectedBody = a;
			CHECK(refused(description));
			description = valid;
			description.Frame.Axis = glm::vec3(0.0f);
			CHECK(refused(description));
			description = valid;
			description.ConnectedFrame.Axis = glm::vec3(2.0f, 0.0f, 0.0f);
			CHECK(refused(description));
			description = valid;
			description.Frame.Normal = glm::vec3(1.0f, 0.0f, 0.0f);
			CHECK(refused(description));
			description = valid;
			description.Frame.Point = glm::vec3(2.0f * MaxPhysicsCoordinate, 0.0f, 0.0f);
			CHECK(refused(description));
			// Equal limits without a spring ("better use a fixed constraint"), on a hinge and on a slider.
			description = valid;
			description.Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = 0.0f, .UpperLimit = 0.0f };
			CHECK(refused(description));
			description.Type = PhysicsJointType::Slider;
			CHECK(refused(description));
			// Limits of the wrong sign.
			description = valid;
			description.Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = 0.2f, .UpperLimit = 0.5f };
			CHECK(refused(description));
			// A position drive without a spring, a negative damping or force, a target or a spring beyond the bounds.
			description = valid;
			description.Settings.MotorFrequency = 0.0f;
			CHECK(refused(description));
			description = valid;
			description.Settings.MotorDamping = -1.0f;
			CHECK(refused(description));
			description = valid;
			description.Settings.MotorMaxForce = -1.0f;
			CHECK(refused(description));
			description = valid;
			description.Settings.MotorTargetVelocity = 2.0f * MaxPhysicsJointMotorTarget;
			CHECK(refused(description));
			description = valid;
			description.Settings.MaxFriction = -1.0f;
			CHECK(refused(description));
			description = valid;
			description.Settings.MotorTargetPosition = std::numeric_limits<float>::quiet_NaN();
			CHECK(refused(description));
			description = valid;
			description.Settings.Motor = static_cast<PhysicsJointMotor>(7);
			CHECK(refused(description));
			// A distance joint's minimum above its maximum, a negative one, and a spring beyond the bound.
			description = valid;
			description.Type = PhysicsJointType::Distance;
			description.Settings = PhysicsJointSettings{ .LowerLimit = 2.0f, .UpperLimit = 1.0f };
			CHECK(refused(description));
			description.Settings = PhysicsJointSettings{ .LowerLimit = -1.0f, .UpperLimit = 1.0f };
			CHECK(refused(description));
			description.Settings = PhysicsJointSettings{ .LowerLimit = 0.0f, .UpperLimit = 1.0f, .LimitFrequency = 2.0f * MaxPhysicsJointSpring };
			CHECK(refused(description));

			// M69: tuning on every type: steps beyond Jolt's override, an unknown motor direction, a limit spring beyond the bound.
			for (const PhysicsJointType type : { PhysicsJointType::Hinge, PhysicsJointType::Point, PhysicsJointType::Cone, PhysicsJointType::Fixed })
			{
				CAPTURE(type);
				description = valid;
				description.Type = type;
				description.Settings.VelocitySteps = 256;
				CHECK(refused(description));
				description.Settings.VelocitySteps = 0;
				description.Settings.PositionSteps = 300;
				CHECK(refused(description));
				description.Settings.PositionSteps = 0;
				description.Settings.MotorDirection = static_cast<PhysicsJointMotorDirection>(5);
				CHECK(refused(description));
			}
			description = valid;
			description.Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = -0.5f, .UpperLimit = 0.5f, .LimitFrequency = -1.0f };
			CHECK(refused(description));
			// Swing-twist: a half angle beyond pi or negative, crossed twist limits, twist beyond pi, an unknown swing type, an
			// invalid motor.
			const auto refusedSwingTwist = [&refused, &valid](auto&& change)
			{
				PhysicsJointDescription swingTwist = valid;
				swingTwist.Type = PhysicsJointType::SwingTwist;
				change(swingTwist.Settings);
				return refused(swingTwist);
			};
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.SwingTwist.NormalHalfConeAngle = 3.5f;
			}));
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.SwingTwist.PlaneHalfConeAngle = -0.1f;
			}));
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.SwingTwist.TwistMinAngle = 0.5f;
				settings.SwingTwist.TwistMaxAngle = 0.2f;
			}));
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.SwingTwist.TwistMaxAngle = 3.5f;
			}));
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.SwingTwist.SwingType = static_cast<PhysicsJointSwingType>(4);
			}));
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.SwingTwist.TwistMotor = PhysicsJointMotor::Position;
				settings.MotorFrequency = 0.0f;
			}));
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.SwingTwist.MotorTargetRotation.x = std::numeric_limits<float>::infinity();
			}));
			CHECK(refusedSwingTwist([](PhysicsJointSettings& settings)
			{
				settings.MaxFriction = -1.0f;
			}));
			// Cone: a half angle outside [0, pi].
			description = valid;
			description.Type = PhysicsJointType::Cone;
			description.Settings.Cone.HalfConeAngle = 3.5f;
			CHECK(refused(description));
			description.Settings.Cone.HalfConeAngle = -0.5f;
			CHECK(refused(description));
			// Six-DOF: a Limited axis crossed, a rotation limit beyond pi, an unknown mode, an invalid motor.
			description = valid;
			description.Type = PhysicsJointType::SixDof;
			description.Settings.SixDof.Axes[1] = PhysicsJointSixDofAxis{ .Mode = PhysicsJointAxisMode::Limited, .Lower = 0.3f, .Upper = 0.1f };
			CHECK(refused(description));
			description.Settings.SixDof.Axes[1] = {};
			description.Settings.SixDof.Axes[4] = PhysicsJointSixDofAxis{ .Mode = PhysicsJointAxisMode::Limited, .Lower = -0.5f, .Upper = 3.5f };
			CHECK(refused(description));
			description.Settings.SixDof.Axes[4] = PhysicsJointSixDofAxis{ .Mode = static_cast<PhysicsJointAxisMode>(7) };
			CHECK(refused(description));
			description.Settings.SixDof.Axes[4] = PhysicsJointSixDofAxis{ .Motor = PhysicsJointMotor::Velocity, .MotorDirection = static_cast<PhysicsJointMotorDirection>(9) };
			CHECK(refused(description));
			description.Settings.SixDof.Axes[4] = {};
			description.Settings.SixDof.MotorMaxTorque = -1.0f;
			CHECK(refused(description));
			description.Settings.SixDof.MotorMaxTorque = 1000.0f;
			description.Settings.SixDof.SwingType = static_cast<PhysicsJointSwingType>(3);
			CHECK(refused(description));
			description.Settings.SixDof.SwingType = PhysicsJointSwingType::Cone;
			description.Settings.SixDof.Axes[2] = PhysicsJointSixDofAxis{ .Mode = PhysicsJointAxisMode::Limited, .Lower = -0.1f, .Upper = 0.1f, .LimitFrequency = 2.0f * MaxPhysicsJointSpring };
			CHECK(refused(description));
			description.Settings.SixDof.Axes[2] = PhysicsJointSixDofAxis{ .MaxFriction = -1.0f };
			CHECK(refused(description));
			// Path: too few points, coinciding neighbours, a looping path whose ends coincide, a zero tangent, a normal along the
			// tangent, a normal and a tangent that vanish between two samples, an unknown rotation.
			description = valid;
			description.Type = PhysicsJointType::Path;
			description.ConnectedBody = {};
			description.Path = MakeCirclePath(1.0f);
			const PhysicsJointPath circle = description.Path;
			description.Path.Points.resize(1);
			CHECK(refused(description));
			description.Path = circle;
			description.Path.Points[1].Position = description.Path.Points[0].Position + glm::vec3(1.0e-4f, 0.0f, 0.0f);
			CHECK(refused(description));
			description.Path = circle;
			description.Path.Points.push_back(description.Path.Points[0]);
			CHECK(refused(description));
			description.Path = circle;
			description.Path.Points[2].Tangent = glm::vec3(0.0f);
			CHECK(refused(description));
			description.Path = circle;
			description.Path.Points[0].Normal = glm::vec3(0.0f, 0.0f, -1.0f);
			description.Path.Points[0].Tangent = glm::vec3(0.0f, 0.0f, -1.0f);
			CHECK(refused(description));
			// A straight span whose normals (0, 1, 0) and (0, -63, 0) cancel exactly at 1/64 of it, between the samples at 0 and
			// 1/32 (where the normal is (0, 1, 0) and (0, -1, 0)): Jolt would normalize a zero binormal there.
			description.Path = PhysicsJointPath{ .Points = { PhysicsJointPathPoint{ .Position = glm::vec3(0.0f), .Tangent = glm::vec3(1.0f, 0.0f, 0.0f), .Normal = glm::vec3(0.0f, 1.0f, 0.0f) },
													 PhysicsJointPathPoint{ .Position = glm::vec3(1.0f, 0.0f, 0.0f), .Tangent = glm::vec3(1.0f, 0.0f, 0.0f), .Normal = glm::vec3(0.0f, -63.0f, 0.0f) } } };
			CHECK(refused(description));
			CHECK_FALSE(ValidatePhysicsJointPath(description.Path).has_value());
			// A straight span whose tangent stops at 0.3 of it (a cusp: 8.11 (t - 0.3)^2 along X), between the samples at 9/32
			// and 10/32 where it is 3 mm and 1 mm long.
			description.Path = PhysicsJointPath{ .Points = { PhysicsJointPathPoint{ .Position = glm::vec3(0.0f), .Tangent = glm::vec3(0.72972973f, 0.0f, 0.0f) },
													 PhysicsJointPathPoint{ .Position = glm::vec3(1.0f, 0.0f, 0.0f), .Tangent = glm::vec3(3.97297297f, 0.0f, 0.0f) } } };
			CHECK(refused(description));
			// A 1 cm span 1 km from the origin whose tangent's least length (2 microns) is below the float evaluation's rounding
			// there: Jolt's tangent would point backwards along part of it.
			description.Path = PhysicsJointPath{ .Points = { PhysicsJointPathPoint{ .Position = glm::vec3(1000.0f, 0.0f, 0.0f), .Tangent = glm::vec3(0.0300253f, 0.0f, 0.0f) },
													 PhysicsJointPathPoint{ .Position = glm::vec3(1000.01f, 0.0f, 0.0f), .Tangent = glm::vec3(0.0300253f, 0.0f, 0.0f) } } };
			CHECK(refused(description));
			// A fraction or a point that is not finite, a point beyond MaxPhysicsCoordinate, a tangent or a normal longer than it.
			description.Path = circle;
			description.Path.Fraction = std::numeric_limits<float>::quiet_NaN();
			CHECK_FALSE(ValidatePhysicsJointPath(description.Path).has_value());
			description.Path = circle;
			description.Path.Points[1].Position.y = std::numeric_limits<float>::infinity();
			CHECK_FALSE(ValidatePhysicsJointPath(description.Path).has_value());
			description.Path = circle;
			description.Path.Points[1].Position.y = 2.0f * MaxPhysicsCoordinate;
			CHECK_FALSE(ValidatePhysicsJointPath(description.Path).has_value());
			description.Path = circle;
			description.Path.Points[1].Tangent *= 2.0f * MaxPhysicsCoordinate;
			CHECK_FALSE(ValidatePhysicsJointPath(description.Path).has_value());
			description.Path = circle;
			description.Path.Points[1].Normal = glm::vec3(0.0f, 2.0f * MaxPhysicsCoordinate, 0.0f);
			CHECK_FALSE(ValidatePhysicsJointPath(description.Path).has_value());
			CHECK(ValidatePhysicsJointPath(circle).has_value());
			description.Path = circle;
			description.Settings.Path.Rotation = static_cast<PhysicsJointPathRotation>(9);
			CHECK(refused(description));
			// A negative friction force, an invalid motor.
			description.Settings.Path.Rotation = PhysicsJointPathRotation::Free;
			description.Settings.MaxFriction = -1.0f;
			CHECK(refused(description));
			description.Settings.MaxFriction = 0.0f;
			description.Settings.Motor = PhysicsJointMotor::Position;
			description.Settings.MotorFrequency = 0.0f;
			CHECK(refused(description));
			// Pulley: a ratio out of range, MinLength above MaxLength, above the length now for -1, a fixed point not finite.
			description = valid;
			description.Type = PhysicsJointType::Pulley;
			description.FixedPoints = { glm::vec3(1.0f, 4.0f, 0.0f), glm::vec3(0.0f, 4.0f, 0.0f) };
			description.Settings.Pulley = PhysicsJointPulleySettings{ .Ratio = 0.0f };
			CHECK(refused(description));
			description.Settings.Pulley = PhysicsJointPulleySettings{ .Ratio = 2000.0f };
			CHECK(refused(description));
			description.Settings.Pulley = PhysicsJointPulleySettings{ .MinLength = 3.0f, .MaxLength = 2.0f };
			CHECK(refused(description));
			description.Settings.Pulley = PhysicsJointPulleySettings{ .MinLength = 30.0f };
			CHECK(refused(description));
			description.Settings.Pulley = PhysicsJointPulleySettings{ .MaxLength = -2.0f };
			CHECK(refused(description));
			description.Settings.Pulley = PhysicsJointPulleySettings{ .Ratio = -2.0f };
			CHECK(refused(description));
			description.Settings.Pulley = PhysicsJointPulleySettings{ .MinLength = 2.0f * MaxPhysicsCoordinate };
			CHECK(refused(description));
			description.Settings.Pulley = PhysicsJointPulleySettings{ .MaxLength = 2.0f * MaxPhysicsCoordinate };
			CHECK(refused(description));
			description.Settings.Pulley = {};
			description.FixedPoints[1].x = std::numeric_limits<float>::quiet_NaN();
			CHECK(refused(description));
			CHECK(world->GetJointCount() == 0);
			// A pulley formed at its length now (MaxLength -1) refuses a MinLength above that length in place, changing nothing.
			description.FixedPoints[1].x = 0.0f;
			const JointHandle pulley = CreateJoint(*world, description);
			const float formed = world->GetJointState(pulley).Value;
			PhysicsJointSettings above = description.Settings;
			above.Pulley.MinLength = formed + 1.0f;
			CHECK_FALSE(world->SetJointSettings(pulley, above).has_value());
			above.Pulley.MinLength = formed - 0.5f;
			CHECK(world->SetJointSettings(pulley, above).has_value());
			world->DestroyJoint(pulley);
			CHECK(world->GetJointCount() == 0);

			// Couplings: a dead joint, the wrong types, the same joint twice, two joints on one body, a ratio too small.
			const JointHandle hingeA = CreateJoint(*world, valid);
			PhysicsJointDescription onB = valid;
			onB.Body = b;
			onB.ConnectedBody = {};
			onB.ConnectedFrame = MakeFrame(glm::vec3(1.0f, 2.0f, 0.0f));
			const JointHandle hingeB = CreateJoint(*world, onB);
			PhysicsJointDescription secondOnB = onB;
			secondOnB.Type = PhysicsJointType::Slider;
			const JointHandle sliderB = CreateJoint(*world, secondOnB);
			const auto refusedCoupling = [&refused](PhysicsJointType type, JointHandle first, JointHandle second, float ratio)
			{
				PhysicsJointDescription coupling{ .Type = type };
				coupling.Coupled = { first, second };
				coupling.Settings.Coupling.Ratio = ratio;
				return refused(coupling);
			};
			CHECK(refusedCoupling(PhysicsJointType::Gear, hingeA, JointHandle(999), -1.0f));
			CHECK(refusedCoupling(PhysicsJointType::Gear, hingeA, sliderB, -1.0f));
			CHECK(refusedCoupling(PhysicsJointType::RackAndPinion, hingeA, hingeB, 0.1f));
			CHECK(refusedCoupling(PhysicsJointType::RackAndPinion, sliderB, sliderB, 0.1f));
			CHECK(refusedCoupling(PhysicsJointType::Gear, hingeA, hingeA, -1.0f));
			CHECK(refusedCoupling(PhysicsJointType::RackAndPinion, hingeB, sliderB, 0.1f));
			CHECK(refusedCoupling(PhysicsJointType::Gear, hingeA, hingeB, 1.0e-4f));
			CHECK(refusedCoupling(PhysicsJointType::Gear, hingeA, hingeB, -2000.0f));
			CHECK(refusedCoupling(PhysicsJointType::RackAndPinion, hingeA, sliderB, 1.0e-5f));
			CHECK(world->GetJointCount() == 3);
			world->DestroyJoint(hingeA);
			world->DestroyJoint(hingeB);
			world->DestroyJoint(sliderB);
			CHECK(world->GetJointCount() == 0);

			// A hinge's limits beyond a turn are clamped to Jolt's range, and the valid description is created.
			description = valid;
			description.Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = -4.0f, .UpperLimit = 4.0f };
			const JointHandle joint = CreateJoint(*world, description);
			CHECK(world->IsJointValid(joint));
			REQUIRE_FALSE(world->SetJointSettings(joint, PhysicsJointSettings{ .UseLimits = true }).has_value());
			StepWorld(*world, 10);
		}

		TEST_CASE("PhysicsWorld: SetShape moves a joint's centre-of-mass offset, so the joint still holds the body at its origin")
		{
			// A sphere hanging on a 1 m rope from its origin. Its new shape moves the centre of mass 0.5 m from the origin: the
			// rope still holds the origin, which stays within 1 m of the pivot while the centre of mass swings under it.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle bob = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.25f }, glm::vec3(0.0f, 2.0f, 0.0f));
			const JointHandle rope = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Distance, .Body = bob, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 3.0f, 0.0f)), .Settings = PhysicsJointSettings{ .LowerLimit = 0.0f, .UpperLimit = 1.0f } });
			StepWorld(*world, 30);
			REQUIRE(world->SetShape(bob, CreateShape(SphereShapeGeometry{ .Radius = 0.25f }, glm::vec3(0.5f, 0.0f, 0.0f))).has_value());
			REQUIRE(world->IsJointValid(rope));
			float farthest = 0.0f;
			for (int step = 0; step < 180; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				farthest = std::max(farthest, glm::length(world->GetPose(bob).Position - glm::vec3(0.0f, 3.0f, 0.0f)));
			}
			CHECK(farthest < 1.03f);
			CHECK(world->GetJointState(rope).Value == doctest::Approx(1.0).epsilon(0.02));
		}

		TEST_CASE("PhysicsWorld: joints given the same priorities step identically whatever order they were created in")
		{
			// Jolt solves an island's constraints by (priority, index), and its index follows the add-and-remove history; unique
			// priorities make the order a function of the joints alone (Docs/Decisions/0054-m37-joints.md decision 5).
			const uint64_t forward = RunChain(true);
			const uint64_t reverse = RunChain(false);
			CHECK(forward == reverse);
			// M69: every new type and the couplings.
			CHECK(RunMechanism(true) == RunMechanism(false));
		}

		TEST_CASE("PhysicsWorld: a point joint pendulum swings with the period of the analytic pendulum")
		{
			// A 0.05 m sphere 1 m below a point joint to the world, pushed sideways at the bottom: a physical pendulum of period
			// 2 pi sqrt(I / (m g L)), I = 2/5 m r^2 + m L^2, times 1 + theta^2 / 16 for its amplitude of about 0.1 rad.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle bob = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.05f }, glm::vec3(0.0f, -1.0f, 0.0f));
			const JointHandle joint = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Point, .Body = bob, .Frame = MakeFrame(glm::vec3(0.0f, 1.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f)) });
			world->SetLinearVelocity(bob, glm::vec3(0.3f, 0.0f, 0.0f));
			std::vector<double> crossings;
			float previous = world->GetPose(bob).Position.x;
			for (uint32_t step = 1; step <= 600 && crossings.size() < 3; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const float x = world->GetPose(bob).Position.x;
				if (previous > 0.0f && x <= 0.0f)
				{
					const double fraction = static_cast<double>(previous) / static_cast<double>(previous - x);
					crossings.push_back((static_cast<double>(step) - 1.0 + fraction) * static_cast<double>(FixedDelta));
				}
				previous = x;
			}
			REQUIRE(crossings.size() == 3);
			const double expected = 2.0 * std::numbers::pi * std::sqrt((0.4 * 0.05 * 0.05 + 1.0) / static_cast<double>(Gravity)) * (1.0 + 0.0096 / 16.0);
			CHECK(crossings[1] - crossings[0] == doctest::Approx(expected).epsilon(0.01));
			CHECK(crossings[2] - crossings[1] == doctest::Approx(expected).epsilon(0.01));
			// The bob stays 1 m from the pivot; the joint carries its weight plus the swing's pull.
			CHECK(glm::length(world->GetPose(bob).Position) == doctest::Approx(1.0).epsilon(0.005));
			CHECK(world->GetJointState(joint).Force == doctest::Approx(Gravity).epsilon(0.05));
		}

		TEST_CASE("PhysicsWorld: a swing-twist joint holds its body within its swing cones and twist limits, and its motors drive it to a target rotation")
		{
			// A weightless box held at its centre (so only rotation is free), twist axis X, frame Y and Z: kicked about every axis,
			// its twist stays within [-0.3, 0.2] rad and its swing within the cone of half angles 0.5 (about Y) and 0.4 (about Z).
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle box = CreateWeightlessBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.4f, 0.2f, 0.1f) }, glm::vec3(0.0f, 2.0f, 0.0f));
			PhysicsJointDescription description{ .Type = PhysicsJointType::SwingTwist, .Body = box, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 2.0f, 0.0f)) };
			description.Settings.SwingTwist = PhysicsJointSwingTwistSettings{ .NormalHalfConeAngle = 0.4f, .PlaneHalfConeAngle = 0.5f, .TwistMinAngle = -0.3f, .TwistMaxAngle = 0.2f };
			const JointHandle joint = CreateJoint(*world, description);
			float widestTwist = 0.0f;
			float lowestTwist = 0.0f;
			glm::vec2 widestSwing(0.0f);
			for (const glm::vec3 kick : { glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(-3.0f, 0.0f, 0.0f), glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.0f, 0.0f, -3.0f) })
			{
				world->SetAngularVelocity(box, kick);
				for (int step = 0; step < 60; ++step)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const PhysicsJointState reading = world->GetJointState(joint);
					widestTwist = std::max(widestTwist, reading.Twist);
					lowestTwist = std::min(lowestTwist, reading.Twist);
					widestSwing = glm::max(widestSwing, glm::abs(reading.Swing));
				}
			}
			// Each kick reached its limit, and none was passed by more than Jolt's position correction allows.
			CHECK(widestTwist == doctest::Approx(0.2).epsilon(0.1));
			CHECK(lowestTwist == doctest::Approx(-0.3).epsilon(0.1));
			CHECK(widestSwing.x == doctest::Approx(0.5).epsilon(0.1));
			CHECK(widestSwing.y == doctest::Approx(0.4).epsilon(0.1));
			// The point holds.
			CHECK(glm::length(world->GetPose(box).Position - glm::vec3(0.0f, 2.0f, 0.0f)) < 0.01f);

			// Both motors drive it to a target rotation in place: a twist of 0.1 rad and a swing of 0.3 rad about Y.
			description.Settings.SwingTwist.SwingMotor = PhysicsJointMotor::Position;
			description.Settings.SwingTwist.TwistMotor = PhysicsJointMotor::Position;
			description.Settings.SwingTwist.MotorTargetRotation = glm::angleAxis(0.3f, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(0.1f, glm::vec3(1.0f, 0.0f, 0.0f));
			description.Settings.MotorFrequency = 4.0f;
			REQUIRE(world->SetJointSettings(joint, description.Settings).has_value());
			StepWorld(*world, 240);
			const PhysicsJointState reading = world->GetJointState(joint);
			CHECK(reading.Twist == doctest::Approx(0.1).epsilon(0.05));
			CHECK(reading.Swing.x == doctest::Approx(0.3).epsilon(0.05));
			CHECK(std::abs(reading.Swing.y) < 0.01f);
			// And a velocity drive about X turns it to its twist limit and holds it there.
			description.Settings.SwingTwist.SwingMotor = PhysicsJointMotor::Off;
			description.Settings.SwingTwist.TwistMotor = PhysicsJointMotor::Velocity;
			description.Settings.SwingTwist.MotorTargetAngularVelocity = glm::vec3(-1.0f, 0.0f, 0.0f);
			REQUIRE(world->SetJointSettings(joint, description.Settings).has_value());
			StepWorld(*world, 120);
			CHECK(world->GetJointState(joint).Twist == doctest::Approx(-0.3).epsilon(0.1));
			// A finite target rotation whose float length would overflow, (1e30, 0, 0, 0): normalized, a half turn about X, which
			// the twist motor drives towards until its limit holds it, every reading finite.
			description.Settings.SwingTwist.TwistMotor = PhysicsJointMotor::Position;
			description.Settings.SwingTwist.MotorTargetAngularVelocity = glm::vec3(0.0f);
			description.Settings.SwingTwist.MotorTargetRotation = glm::quat(0.0f, 1.0e30f, 0.0f, 0.0f);
			REQUIRE(world->SetJointSettings(joint, description.Settings).has_value());
			StepWorld(*world, 120);
			const PhysicsJointState held = world->GetJointState(joint);
			CHECK(std::isfinite(held.Twist));
			CHECK(std::isfinite(held.Swing.x));
			CHECK(std::isfinite(held.Swing.y));
			CHECK((held.Twist < -0.25f || held.Twist > 0.15f));
			const glm::vec3 boxPosition = world->GetPose(box).Position;
			CHECK((std::isfinite(boxPosition.x) && std::isfinite(boxPosition.y) && std::isfinite(boxPosition.z)));
		}

		TEST_CASE("PhysicsWorld: a cone joint keeps its body's axis within its half angle")
		{
			// A 1 m rod hanging from a cone joint at its top whose axis points down, half angle 0.3 rad, kicked hard sideways and
			// around: its axis (down the rod) stays within the cone, up to Jolt's position correction.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle rod = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.05f, 0.5f, 0.05f) }, glm::vec3(0.0f, 2.5f, 0.0f));
			PhysicsJointDescription description{ .Type = PhysicsJointType::Cone, .Body = rod, .Frame = MakeFrame(glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)) };
			description.Settings.Cone.HalfConeAngle = 0.3f;
			const JointHandle joint = CreateJoint(*world, description);
			world->SetLinearVelocity(rod, glm::vec3(4.0f, 0.0f, 2.0f));
			float widest = 0.0f;
			for (int step = 0; step < 240; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const float angle = world->GetJointState(joint).Value;
				widest = std::max(widest, angle);
				// The rod's axis is the direction from the pivot to its centre.
				const glm::vec3 hanging = glm::normalize(world->GetPose(rod).Position - glm::vec3(0.0f, 3.0f, 0.0f));
				CHECK(glm::dot(hanging, glm::vec3(0.0f, -1.0f, 0.0f)) == doctest::Approx(std::cos(angle)).epsilon(0.01));
			}
			CHECK(widest > 0.29f);
			CHECK(widest < 0.34f);
			// Narrowed in place, it closes on the axis.
			description.Settings.Cone.HalfConeAngle = 0.05f;
			REQUIRE(world->SetJointSettings(joint, description.Settings).has_value());
			StepWorld(*world, 120);
			CHECK(world->GetJointState(joint).Value < 0.07f);
		}

		TEST_CASE("PhysicsWorld: a six-DOF joint frees, limits and fixes each axis by its mode, and its translation limits give by their spring")
		{
			// Two weightless boxes each held to the world by a six-DOF joint: translation X free, Y fixed, Z limited to
			// [-0.1, 0.1]; rotation X fixed, Y free, Z limited to [-0.2, 0.2]. Each is kicked along and about every axis; the
			// second's Z limit gives by a 2 Hz spring.
			Scope<PhysicsWorld> world = CreateWorld();
			PhysicsJointSixDofSettings modes;
			modes.SwingType = PhysicsJointSwingType::Pyramid;
			modes.Axes[0].Mode = PhysicsJointAxisMode::Free;
			modes.Axes[1].Mode = PhysicsJointAxisMode::Fixed;
			modes.Axes[2] = PhysicsJointSixDofAxis{ .Mode = PhysicsJointAxisMode::Limited, .Lower = -0.1f, .Upper = 0.1f };
			modes.Axes[3].Mode = PhysicsJointAxisMode::Fixed;
			modes.Axes[4].Mode = PhysicsJointAxisMode::Free;
			modes.Axes[5] = PhysicsJointSixDofAxis{ .Mode = PhysicsJointAxisMode::Limited, .Lower = -0.2f, .Upper = 0.2f };
			std::array<BodyHandle, 2> boxes{};
			std::array<JointHandle, 2> joints{};
			for (size_t index = 0; index < 2; ++index)
			{
				const glm::vec3 position(3.0f * static_cast<float>(index), 2.0f, 0.0f);
				boxes[index] = CreateWeightlessBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) }, position);
				PhysicsJointDescription description{ .Type = PhysicsJointType::SixDof, .Body = boxes[index], .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(position) };
				description.Settings.SixDof = modes;
				if (index == 1)
				{
					description.Settings.SixDof.Axes[2].LimitFrequency = 2.0f;
					description.Settings.SixDof.Axes[2].LimitDamping = 0.1f;
				}
				joints[index] = CreateJoint(*world, description);
				world->SetLinearVelocity(boxes[index], glm::vec3(1.0f, 1.0f, 2.0f));
				world->SetAngularVelocity(boxes[index], glm::vec3(1.0f, 1.0f, 2.0f));
			}
			std::array<float, 2> farthestZ{};
			float widestRotationZ = 0.0f;
			for (int step = 0; step < 60; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				for (size_t index = 0; index < 2; ++index)
					farthestZ[index] = std::max(farthestZ[index], world->GetJointState(joints[index]).Translation.z);
				widestRotationZ = std::max(widestRotationZ, std::abs(world->GetJointState(joints[0]).Rotation.z));
			}
			const PhysicsJointState reading = world->GetJointState(joints[0]);
			// Free: it travelled on; fixed: it stayed; limited: it stopped at its limit.
			CHECK(reading.Translation.x == doctest::Approx(1.0).epsilon(0.05));
			CHECK(std::abs(reading.Translation.y) < 0.002f);
			CHECK(farthestZ[0] == doctest::Approx(0.1).epsilon(0.1));
			CHECK(std::abs(reading.Rotation.x) < 0.01f);
			CHECK(std::abs(reading.Rotation.y) > 0.5f);
			CHECK(widestRotationZ == doctest::Approx(0.2).epsilon(0.15));
			// The spring let the second box past its limit, and pulled it back within it.
			CHECK(farthestZ[1] > 0.13f);
			StepWorld(*world, 120);
			CHECK(world->GetJointState(joints[1]).Translation.z < 0.11f);

			// A translation motor along the free X axis drives it to a target position.
			PhysicsJointSettings driven{};
			driven.SixDof = modes;
			driven.SixDof.Axes[0].Motor = PhysicsJointMotor::Position;
			driven.SixDof.Axes[0].MotorTargetPosition = -0.5f;
			driven.MotorFrequency = 3.0f;
			REQUIRE(world->SetJointSettings(joints[0], driven).has_value());
			StepWorld(*world, 240);
			CHECK(world->GetJointState(joints[0]).Translation.x == doctest::Approx(-0.5).epsilon(0.05));
		}

		TEST_CASE("PhysicsWorld: a path joint's motor drives its body around a looping path to a position in metres along it")
		{
			// A weightless ball on a looping path of four points on a 2 m circle, its velocity motor at 3 m/s for one lap and a
			// half, then its position motor to 4 m along the path from its first point.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle ball = CreateWeightlessBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(2.0f, 1.0f, 0.0f));
			PhysicsJointDescription description{ .Type = PhysicsJointType::Path, .Body = ball, .Frame = MakeFrame(glm::vec3(0.0f)) };
			description.Path = MakeCirclePath(2.0f);
			for (PhysicsJointPathPoint& point : description.Path.Points)
				point.Position.y = 1.0f;
			description.Settings.Motor = PhysicsJointMotor::Velocity;
			description.Settings.MotorTargetVelocity = 3.0f;
			description.Settings.MotorMaxForce = 100.0f;
			const JointHandle joint = CreateJoint(*world, description);
			// It attached at the path's first point, and the path is about a circle's length.
			const PhysicsJointState start = world->GetJointState(joint);
			const float length = start.PathLength;
			CHECK(length == doctest::Approx(2.0 * std::numbers::pi * 2.0).epsilon(0.03));
			CHECK(start.Value == doctest::Approx(0.0).epsilon(0.001));

			float travelled = 0.0f;
			float previous = start.Value;
			const auto stepAndTrack = [&](int steps)
			{
				for (int step = 0; step < steps; ++step)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const float now = world->GetJointState(joint).Value;
					float delta = now - previous;
					if (delta < -0.5f * length)
						delta += length;
					previous = now;
					travelled += delta;
				}
			};
			stepAndTrack(static_cast<int>(1.5f * length / 3.0f / FixedDelta));
			CHECK(travelled == doctest::Approx(1.5f * length).epsilon(0.05));
			// It rides the path: its distance from the centre stays the circle's.
			const glm::vec3 position = world->GetPose(ball).Position;
			CHECK(glm::length(glm::vec2(position.x, position.z)) == doctest::Approx(2.0).epsilon(0.03));
			CHECK(position.y == doctest::Approx(1.0).epsilon(0.01));

			description.Settings.Motor = PhysicsJointMotor::Position;
			description.Settings.MotorTargetPosition = 4.0f + 2.0f * length; // wrapped by the length
			description.Settings.MotorFrequency = 2.0f;
			description.Settings.MotorDamping = 1.0f;
			REQUIRE(world->SetJointSettings(joint, description.Settings).has_value());
			stepAndTrack(300);
			const PhysicsJointState reading = world->GetJointState(joint);
			CHECK(reading.Value == doctest::Approx(4.0).epsilon(0.02));
			// The ball is at the path point it rides.
			CHECK(glm::length(reading.Point - reading.ConnectedPoint) < 0.01f);

			// A non-looping path of 3 m along X: a position target beyond either end is clamped to it, so the ball stops there.
			const BodyHandle bead = CreateWeightlessBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(10.0f, 1.0f, 0.0f));
			PhysicsJointDescription straight{ .Type = PhysicsJointType::Path, .Body = bead, .Frame = MakeFrame(glm::vec3(0.0f)) };
			straight.Path.Points = { PhysicsJointPathPoint{ .Position = glm::vec3(10.0f, 1.0f, 0.0f), .Tangent = glm::vec3(1.5f, 0.0f, 0.0f) },
				PhysicsJointPathPoint{ .Position = glm::vec3(11.5f, 1.0f, 0.0f), .Tangent = glm::vec3(1.5f, 0.0f, 0.0f) },
				PhysicsJointPathPoint{ .Position = glm::vec3(13.0f, 1.0f, 0.0f), .Tangent = glm::vec3(1.5f, 0.0f, 0.0f) } };
			straight.Settings = PhysicsJointSettings{ .Motor = PhysicsJointMotor::Position, .MotorTargetPosition = 3.0f + 5.0f, .MotorMaxForce = 100.0f, .MotorFrequency = 2.0f };
			const JointHandle rail = CreateJoint(*world, straight);
			CHECK(world->GetJointState(rail).PathLength == doctest::Approx(3.0).epsilon(0.001));
			StepWorld(*world, 240);
			CHECK(world->GetJointState(rail).Value == doctest::Approx(3.0).epsilon(0.01));
			CHECK(world->GetPose(bead).Position.x == doctest::Approx(13.0).epsilon(0.002));
			straight.Settings.MotorTargetPosition = -5.0f;
			REQUIRE(world->SetJointSettings(rail, straight.Settings).has_value());
			StepWorld(*world, 240);
			CHECK(std::abs(world->GetJointState(rail).Value) < 0.03f);
			CHECK(world->GetPose(bead).Position.x == doctest::Approx(10.0).epsilon(0.003));
		}

		TEST_CASE("PhysicsWorld: a pulley holds its first length plus ratio times its second between its minimum and maximum")
		{
			// Two balls hanging from fixed points 2 m above them on one rope, ratio 2 on the joint's body's side (a block and
			// tackle): its length L1 + 2 L2 = 6 m is its maximum (-1, the length at creation). The 3 kg connected ball outweighs
			// the 1 kg ball through the ratio, so it sinks and the other rises at half its speed, the length held at 6 m.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle heavy = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(-1.0f, 2.0f, 0.0f), PhysicsMotionType::Dynamic, 3.0f);
			const BodyHandle light = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(1.0f, 2.0f, 0.0f), PhysicsMotionType::Dynamic, 1.0f);
			PhysicsJointDescription description{ .Type = PhysicsJointType::Pulley, .Body = light, .ConnectedBody = heavy, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f)) };
			description.FixedPoints = { glm::vec3(1.0f, 4.0f, 0.0f), glm::vec3(-1.0f, 4.0f, 0.0f) };
			description.Settings.Pulley = PhysicsJointPulleySettings{ .Ratio = 2.0f, .MinLength = 0.0f, .MaxLength = -1.0f };
			const JointHandle joint = CreateJoint(*world, description);
			CHECK(world->GetJointState(joint).Value == doctest::Approx(6.0).epsilon(0.001));
			float longest = 0.0f;
			for (int step = 0; step < 60; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				longest = std::max(longest, world->GetJointState(joint).Value);
			}
			CHECK(longest < 6.02f);
			CHECK(world->GetJointState(joint).Value == doctest::Approx(6.0).epsilon(0.005));
			const float sunk = 2.0f - world->GetPose(heavy).Position.y;
			const float risen = world->GetPose(light).Position.y - 2.0f;
			CHECK(sunk > 0.1f);
			CHECK(risen == doctest::Approx(0.5f * sunk).epsilon(0.05));
			CHECK(world->GetJointState(joint).Force > 0.0f);

			// A minimum the rope's length cannot go below: a second pair formed at 6 m with MinLength 5.5 and MaxLength 20, both
			// balls thrown up at 3 m/s, would shorten it by about 1.4 m in free flight, but it stops at MinLength.
			const BodyHandle heavy2 = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(9.0f, 2.0f, 0.0f), PhysicsMotionType::Dynamic, 3.0f);
			const BodyHandle light2 = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(11.0f, 2.0f, 0.0f), PhysicsMotionType::Dynamic, 1.0f);
			PhysicsJointDescription floor = description;
			floor.Body = light2;
			floor.ConnectedBody = heavy2;
			floor.FixedPoints = { glm::vec3(11.0f, 4.0f, 0.0f), glm::vec3(9.0f, 4.0f, 0.0f) };
			floor.Settings.Pulley = PhysicsJointPulleySettings{ .Ratio = 2.0f, .MinLength = 5.5f, .MaxLength = 20.0f };
			const JointHandle floored = CreateJoint(*world, floor);
			world->SetLinearVelocity(heavy2, glm::vec3(0.0f, 3.0f, 0.0f));
			world->SetLinearVelocity(light2, glm::vec3(0.0f, 3.0f, 0.0f));
			float shortest = 6.0f;
			for (int step = 0; step < 60; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				shortest = std::min(shortest, world->GetJointState(floored).Value);
			}
			// Jolt's pulley acts once a limit is passed at a step's start, so the fall onto the minimum overshoots by a step's
			// approach (Jolt's design) before it is pushed back.
			CHECK(shortest < 5.5f);
			CHECK(shortest > 5.2f);
		}

		TEST_CASE("PhysicsWorld: a setting Jolt fixes at construction makes the joint again on its handle, where its bodies are")
		{
			// A pulley's ratio, a path's rotation and a swing-twist's swing type, each changed in place: the handle and the joint
			// count stay, and the joint goes on under the new setting from where its bodies are.
			Scope<PhysicsWorld> world = CreateWorld();

			// Pulley: two 1 kg balls 2 m below their fixed points, formed at ratio 2 (6 m, its maximum). At ratio 1 the length
			// reads 4 m, so the rope is slack until both fall to 6 m and hang there balanced; the ratio-2 rope would keep that sum
			// at 4 m or less.
			const BodyHandle left = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(-1.0f, 2.0f, 0.0f));
			const BodyHandle right = CreateBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(1.0f, 2.0f, 0.0f));
			PhysicsJointDescription pulley{ .Type = PhysicsJointType::Pulley, .Body = right, .ConnectedBody = left, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f)) };
			pulley.FixedPoints = { glm::vec3(1.0f, 4.0f, 0.0f), glm::vec3(-1.0f, 4.0f, 0.0f) };
			pulley.Settings.Pulley = PhysicsJointPulleySettings{ .Ratio = 2.0f, .MinLength = 0.0f, .MaxLength = -1.0f };
			const JointHandle rope = CreateJoint(*world, pulley);
			pulley.Settings.Pulley.Ratio = 1.0f;
			REQUIRE(world->SetJointSettings(rope, pulley.Settings).has_value());
			CHECK(world->IsJointValid(rope));
			CHECK(world->GetJointCount() == 1);
			CHECK(world->GetJointState(rope).Value == doctest::Approx(4.0).epsilon(0.001));
			StepWorld(*world, 60);
			CHECK(world->GetJointState(rope).Value == doctest::Approx(6.0).epsilon(0.01));

			// Path: a weightless ball riding a circle with its rotation free, spun about Y; made Fixed in place, it attaches where
			// it rides and its rotation is held still.
			const BodyHandle ball = CreateWeightlessBody(*world, SphereShapeGeometry{ .Radius = 0.1f }, glm::vec3(12.0f, 0.0f, 0.0f));
			PhysicsJointDescription path{ .Type = PhysicsJointType::Path, .Body = ball, .Frame = MakeFrame(glm::vec3(0.0f)) };
			path.Path = MakeCirclePath(2.0f);
			for (PhysicsJointPathPoint& point : path.Path.Points)
				point.Position.x += 10.0f;
			path.Settings.Motor = PhysicsJointMotor::Velocity;
			path.Settings.MotorTargetVelocity = 2.0f;
			const JointHandle rail = CreateJoint(*world, path);
			StepWorld(*world, 30);
			world->SetAngularVelocity(ball, glm::vec3(0.0f, 5.0f, 0.0f));
			StepWorld(*world, 10);
			CHECK(std::abs(world->GetAngularVelocity(ball).y) > 4.0f);
			const float riding = world->GetJointState(rail).PathFraction;
			path.Settings.Path.Rotation = PhysicsJointPathRotation::Fixed;
			REQUIRE(world->SetJointSettings(rail, path.Settings).has_value());
			CHECK(world->GetJointCount() == 2);
			CHECK(world->GetJointState(rail).PathFraction == doctest::Approx(riding).epsilon(0.01));
			StepWorld(*world, 10);
			CHECK(glm::length(world->GetAngularVelocity(ball)) < 0.1f);
			CHECK(world->GetJointState(rail).PathFraction > riding);

			// Swing type: a weightless box driven to a swing of 0.38 rad about both Y and Z within half angles of 0.4 rad. The
			// Cone's ellipse (here a circle) stops it at a swing of 0.4 rad in all, about 0.285 rad about each; the Pyramid, made
			// in place, lets it reach the corner.
			const BodyHandle box = CreateWeightlessBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) }, glm::vec3(20.0f, 2.0f, 0.0f));
			PhysicsJointDescription swing{ .Type = PhysicsJointType::SwingTwist, .Body = box, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(20.0f, 2.0f, 0.0f)) };
			const float half = std::tan(0.19f);
			swing.Settings.SwingTwist = PhysicsJointSwingTwistSettings{ .SwingType = PhysicsJointSwingType::Cone,
				.NormalHalfConeAngle = 0.4f,
				.PlaneHalfConeAngle = 0.4f,
				.SwingMotor = PhysicsJointMotor::Position,
				.MotorTargetRotation = glm::quat(1.0f, 0.0f, half, half) };
			swing.Settings.MotorFrequency = 4.0f;
			const JointHandle bail = CreateJoint(*world, swing);
			StepWorld(*world, 180);
			const glm::vec2 cone = world->GetJointState(bail).Swing;
			CHECK(cone.x < 0.32f);
			CHECK(cone.y < 0.32f);
			swing.Settings.SwingTwist.SwingType = PhysicsJointSwingType::Pyramid;
			REQUIRE(world->SetJointSettings(bail, swing.Settings).has_value());
			CHECK(world->GetJointCount() == 3);
			StepWorld(*world, 180);
			const glm::vec2 pyramid = world->GetJointState(bail).Swing;
			CHECK(pyramid.x == doctest::Approx(0.38).epsilon(0.05));
			CHECK(pyramid.y == doctest::Approx(0.38).epsilon(0.05));

			// Six-DOF swing type: a weightless box whose rotation about Y is Limited to [-0.1, 0.4], driven to -0.3. Jolt's Cone
			// makes those limits symmetric ([-0.4, 0.4]), so it reaches -0.3; the Pyramid, made in place, holds it at -0.1.
			const BodyHandle drawer = CreateWeightlessBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) }, glm::vec3(30.0f, 2.0f, 0.0f));
			PhysicsJointDescription sixDof{ .Type = PhysicsJointType::SixDof, .Body = drawer, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(30.0f, 2.0f, 0.0f)) };
			for (PhysicsJointSixDofAxis& axis : sixDof.Settings.SixDof.Axes)
				axis.Mode = PhysicsJointAxisMode::Fixed;
			sixDof.Settings.SixDof.Axes[4] = PhysicsJointSixDofAxis{ .Mode = PhysicsJointAxisMode::Limited, .Lower = -0.1f, .Upper = 0.4f, .Motor = PhysicsJointMotor::Position, .MotorTargetPosition = -0.3f };
			sixDof.Settings.SixDof.Axes[5] = PhysicsJointSixDofAxis{ .Mode = PhysicsJointAxisMode::Limited, .Lower = -0.4f, .Upper = 0.4f };
			sixDof.Settings.MotorFrequency = 4.0f;
			const JointHandle slide = CreateJoint(*world, sixDof);
			StepWorld(*world, 180);
			CHECK(world->GetJointState(slide).Rotation.y == doctest::Approx(-0.3).epsilon(0.05));
			sixDof.Settings.SixDof.SwingType = PhysicsJointSwingType::Pyramid;
			REQUIRE(world->SetJointSettings(slide, sixDof.Settings).has_value());
			CHECK(world->GetJointCount() == 4);
			StepWorld(*world, 180);
			CHECK(world->GetJointState(slide).Rotation.y == doctest::Approx(-0.1).epsilon(0.1));
		}

		TEST_CASE("PhysicsWorld: soft hinge and slider limits give by their spring, and equal soft limits hold like a spring")
		{
			// Two bars hinged about Z at their left ends, falling onto a lower limit of -0.3 rad: the rigid one stops there, the
			// soft one (2 Hz) sinks past it and comes back.
			Scope<PhysicsWorld> world = CreateWorld();
			std::array<BodyHandle, 2> bars{};
			std::array<JointHandle, 2> hinges{};
			for (size_t index = 0; index < 2; ++index)
			{
				const float x = 3.0f * static_cast<float>(index);
				bars[index] = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.05f, 0.05f) }, glm::vec3(x + 1.0f, 3.0f, 0.0f));
				hinges[index] = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = bars[index], .Frame = MakeFrame(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(x, 3.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = -0.3f, .UpperLimit = 0.4f, .LimitFrequency = index == 1 ? 2.0f : 0.0f, .LimitDamping = 0.2f } });
			}
			std::array<float, 2> lowest{};
			for (int step = 0; step < 120; ++step)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				for (size_t index = 0; index < 2; ++index)
					lowest[index] = std::min(lowest[index], world->GetJointState(hinges[index]).Value);
			}
			CHECK(lowest[0] > -0.33f);
			CHECK(lowest[1] < -0.4f);

			// Equal soft limits hold the bar like a spring about 0: it sags under its weight and settles, never falling free.
			REQUIRE(world->SetJointSettings(hinges[1], PhysicsJointSettings{ .UseLimits = true, .LowerLimit = 0.0f, .UpperLimit = 0.0f, .LimitFrequency = 3.0f, .LimitDamping = 1.0f }).has_value());
			StepWorld(*world, 240);
			const float sag = world->GetJointState(hinges[1]).Value;
			CHECK(sag < -0.005f);
			CHECK(sag > -0.3f);
			StepWorld(*world, 60);
			CHECK(world->GetJointState(hinges[1]).Value == doctest::Approx(sag).epsilon(0.02));

			// A slider along Y with equal soft limits carries its weight on its spring: the stiffer, the less it sinks.
			std::array<float, 2> sinks{};
			for (size_t index = 0; index < 2; ++index)
			{
				const glm::vec3 position(10.0f + 2.0f * static_cast<float>(index), 3.0f, 0.0f);
				const BodyHandle weight = CreateBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) }, position);
				const JointHandle slider = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Slider, .Body = weight, .Frame = MakeFrame(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(position, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .Settings = PhysicsJointSettings{ .UseLimits = true, .LowerLimit = 0.0f, .UpperLimit = 0.0f, .LimitFrequency = index == 0 ? 2.0f : 4.0f, .LimitDamping = 1.0f } });
				StepWorld(*world, 240);
				sinks[index] = -world->GetJointState(slider).Value;
			}
			// A spring of frequency f holds a weight m g at m g / (m (2 pi f)^2) = g / (2 pi f)^2.
			CHECK(sinks[0] == doctest::Approx(Gravity / std::pow(2.0 * std::numbers::pi * 2.0, 2.0)).epsilon(0.1));
			CHECK(sinks[1] == doctest::Approx(Gravity / std::pow(2.0 * std::numbers::pi * 4.0, 2.0)).epsilon(0.1));
		}

		TEST_CASE("PhysicsWorld: a one-way motor drives its joint one way only and lets it go the other")
		{
			// Weightless carriages on sliders along X, each with a velocity motor.
			Scope<PhysicsWorld> world = CreateWorld();
			const auto makeCarriage = [&world](float x, PhysicsJointMotorDirection direction, float target)
			{
				const glm::vec3 position(x, 2.0f, 0.0f);
				const BodyHandle carriage = CreateWeightlessBody(*world, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) }, position);
				const JointHandle slider = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Slider, .Body = carriage, .Frame = MakeFrame(glm::vec3(0.0f)), .ConnectedFrame = MakeFrame(position), .Settings = PhysicsJointSettings{ .Motor = PhysicsJointMotor::Velocity, .MotorTargetVelocity = target, .MotorMaxForce = 100.0f, .MotorDirection = direction } });
				return std::pair{ carriage, slider };
			};
			// Positive only: it drives towards +1 m/s, never towards -1 m/s.
			const auto [forward, forwardSlider] = makeCarriage(0.0f, PhysicsJointMotorDirection::Positive, 1.0f);
			const auto [backward, backwardSlider] = makeCarriage(2.0f, PhysicsJointMotorDirection::Positive, -1.0f);
			// Negative only, target 0: it can only push back, so it stops a forward motion and lets a backward one run.
			const auto [braked, brakedSlider] = makeCarriage(10.0f, PhysicsJointMotorDirection::Negative, 0.0f);
			const auto [free, freeSlider] = makeCarriage(-10.0f, PhysicsJointMotorDirection::Negative, 0.0f);
			world->SetLinearVelocity(braked, glm::vec3(2.0f, 0.0f, 0.0f));
			world->SetLinearVelocity(free, glm::vec3(-2.0f, 0.0f, 0.0f));
			StepWorld(*world, 60);
			CHECK(world->GetLinearVelocity(forward).x == doctest::Approx(1.0).epsilon(0.01));
			CHECK(std::abs(world->GetLinearVelocity(backward).x) < 1.0e-4f);
			CHECK(std::abs(world->GetLinearVelocity(braked).x) < 1.0e-3f);
			CHECK(world->GetLinearVelocity(free).x == doctest::Approx(-2.0).epsilon(0.001));
			static_cast<void>(forwardSlider);
			static_cast<void>(backwardSlider);
			static_cast<void>(brakedSlider);
			static_cast<void>(freeSlider);

			// A hinge too: a positive-only velocity motor turns a wheel up to its target, and lets a faster spin run on.
			const BodyHandle wheel = CreateWeightlessBody(*world, SphereShapeGeometry{ .Radius = 0.3f }, glm::vec3(0.0f, 5.0f, 0.0f));
			const JointHandle hinge = CreateJoint(*world, PhysicsJointDescription{ .Type = PhysicsJointType::Hinge, .Body = wheel, .Frame = MakeFrame(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .ConnectedFrame = MakeFrame(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .Settings = PhysicsJointSettings{ .Motor = PhysicsJointMotor::Velocity, .MotorTargetVelocity = 2.0f, .MotorMaxForce = 100.0f, .MotorDirection = PhysicsJointMotorDirection::Positive } });
			StepWorld(*world, 30);
			CHECK(world->GetAngularVelocity(wheel).z == doctest::Approx(2.0).epsilon(0.01));
			world->SetAngularVelocity(wheel, glm::vec3(0.0f, 0.0f, 5.0f));
			StepWorld(*world, 30);
			CHECK(world->GetAngularVelocity(wheel).z == doctest::Approx(5.0).epsilon(0.001));
			static_cast<void>(hinge);
		}

		TEST_CASE("PhysicsWorld: per-joint solver steps keep a long chain under a heavy load from stretching")
		{
			// Ten 1 kg links 0.2 m apart on point joints from the world, a 100 kg load on the last, let go: at Jolt's default steps
			// the chain stretches under the load by a quarter of its length; with its joints' steps raised, it holds its length.
			const auto stretch = [](uint32_t velocitySteps, uint32_t positionSteps)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				BodyHandle previous{};
				std::vector<BodyHandle> links;
				for (int link = 0; link < 11; ++link)
				{
					const bool load = link == 10;
					const glm::vec3 position(0.0f, 10.0f - 0.2f * static_cast<float>(link + 1), 0.0f);
					const BodyHandle body = CreateBody(*world, SphereShapeGeometry{ .Radius = load ? 0.09f : 0.05f }, position, PhysicsMotionType::Dynamic, load ? 100.0f : 1.0f);
					PhysicsJointDescription description{ .Type = PhysicsJointType::Point, .Body = body, .ConnectedBody = previous, .Frame = MakeFrame(glm::vec3(0.0f, 0.1f, 0.0f)), .ConnectedFrame = MakeFrame(previous.IsValid() ? glm::vec3(0.0f, -0.1f, 0.0f) : glm::vec3(0.0f, 9.9f, 0.0f)) };
					description.Settings.VelocitySteps = velocitySteps;
					description.Settings.PositionSteps = positionSteps;
					static_cast<void>(CreateJoint(*world, description));
					links.push_back(body);
					previous = body;
				}
				float longest = 0.0f;
				for (int step = 0; step < 180; ++step)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					longest = std::max(longest, glm::length(world->GetPose(links.back()).Position - glm::vec3(0.0f, 10.0f, 0.0f)));
				}
				return longest - 2.2f;
			};
			const float loose = stretch(0, 0);
			const float firm = stretch(200, 50);
			CAPTURE(loose);
			CAPTURE(firm);
			CHECK(loose > 0.3f);
			CHECK(firm < 0.03f);
		}
	}

}
