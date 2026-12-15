#include "TestsPCH.h"

#include "Engine/Scene/PhysicsJoints.h"

#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/RigidBody2DComponent.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Scene.h"
#include "Support/PhysicsTestScene.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

// The joint composition rules (M37, Docs/Decisions/0054-m37-joints.md decisions 3 and 9; Architecture §5.3, §9.10): which
// bodies a joint joins, PHYSICS_JOINT_INVALID with one reason per joint, the component read in the world's units and the
// frames' conversions.

namespace Engine {

	namespace {

		PhysicsJointComposition Compose(const Scene& scene)
		{
			return ComposePhysicsJoints(scene, ComposePhysicsBodies(scene, PhysicsLayerTable()));
		}

		const PhysicsJointPlan* FindJoint(const PhysicsJointComposition& composition, UUID entity)
		{
			for (const PhysicsJointPlan& plan : composition.Joints)
			{
				if (plan.Entity == entity)
					return &plan;
			}
			return nullptr;
		}

		// The subjects of the PHYSICS_JOINT_INVALID diagnostics on `entity`.
		std::vector<std::string> InvalidSubjects(const PhysicsJointComposition& composition, UUID entity)
		{
			std::vector<std::string> subjects;
			for (const PhysicsDiagnostic& diagnostic : composition.Diagnostics)
			{
				if (diagnostic.Entity == entity && diagnostic.Code == PhysicsJointInvalidCode)
					subjects.push_back(diagnostic.Subject);
			}
			return subjects;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("PhysicsJoints: a joint joins the RigidBody at or above its entity to its ConnectedBody's body or to the world")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// A level of static colliders without a RigidBody (implicit static bodies), a cage with a Dynamic RigidBody and two
			// rope entities below it, and a door joined to the world.
			Entity level = scene.CreateEntity("Level");
			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(2.0f, 0.1f, 0.1f), std::nullopt, level);
			Entity cage = Test::AddBoxBody(scene, "Cage", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Entity left = scene.CreateEntity("Left", cage);
			Entity right = scene.CreateEntity("Right", cage);
			left.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = beam.GetUUID() });
			right.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = beam.GetUUID() });
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(3.0f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 1.0f, 0.0f) });

			const PhysicsJointComposition composition = Compose(scene);
			CHECK(composition.Diagnostics.empty());
			REQUIRE(composition.Joints.size() == 3);
			// Canonical order of the joints' entities.
			CHECK(composition.Joints[0].Entity == left.GetUUID());
			CHECK(composition.Joints[1].Entity == right.GetUUID());
			CHECK(composition.Joints[2].Entity == door.GetUUID());
			for (const PhysicsJointPlan* rope : { FindJoint(composition, left.GetUUID()), FindJoint(composition, right.GetUUID()) })
			{
				REQUIRE(rope != nullptr);
				CHECK(rope->Type == PhysicsJointType::Distance);
				CHECK(rope->IsCreatable);
				CHECK(rope->Body == cage.GetUUID());
				CHECK(rope->Connected == beam.GetUUID());
				CHECK(rope->ConnectedOrigin == PhysicsBodyOrigin::ImplicitStatic);
			}
			const PhysicsJointPlan* hinge = FindJoint(composition, door.GetUUID());
			REQUIRE(hinge != nullptr);
			CHECK(hinge->Type == PhysicsJointType::Hinge);
			CHECK(hinge->Body == door.GetUUID());
			CHECK_FALSE(hinge->Connected.IsValid());

			// A collider gathered into an ancestor's implicit static body names that body; a disabled joint is not listed, and
			// one whose connected entity is disabled is listed not creatable, without a diagnostic.
			Entity bolt = Test::AddBoxBody(scene, "Bolt", glm::vec3(0.0f, 0.2f, 0.0f), glm::vec3(0.05f), std::nullopt, beam);
			left.Patch<DistanceJointComponent>([&bolt](DistanceJointComponent& joint)
			{
				joint.ConnectedBody = bolt.GetUUID();
			});
			door.SetActive(false);
			Entity hook = Test::AddBoxBody(scene, "Hook", glm::vec3(5.0f, 5.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
			right.Patch<DistanceJointComponent>([&hook](DistanceJointComponent& joint)
			{
				joint.ConnectedBody = hook.GetUUID();
			});
			hook.SetActive(false);
			const PhysicsJointComposition changed = Compose(scene);
			CHECK(changed.Diagnostics.empty());
			REQUIRE(changed.Joints.size() == 2);
			CHECK(changed.Joints[0].Connected == beam.GetUUID());
			CHECK(changed.Joints[0].ConnectedOrigin == PhysicsBodyOrigin::ImplicitStatic);
			CHECK(changed.Joints[0].IsCreatable);
			CHECK_FALSE(changed.Joints[1].IsCreatable);
			CHECK(FindJoint(changed, door.GetUUID()) == nullptr);
		}

		TEST_CASE("PhysicsJoints: each joint that cannot be made gets one PHYSICS_JOINT_INVALID naming its reason")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity body = Test::AddBoxBody(scene, "Body", glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Entity other = Test::AddBoxBody(scene, "Other", glm::vec3(2.0f, 2.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);

			// No RigidBody at or above; a RigidBody without collider; under a CharacterController; under a RigidBody2D.
			Entity loose = scene.CreateEntity("Loose");
			loose.AddComponent<FixedJointComponent>();
			Entity bare = scene.CreateEntity("Bare");
			bare.AddComponent<RigidBodyComponent>();
			bare.AddComponent<FixedJointComponent>();
			Entity character = scene.CreateEntity("Character");
			character.AddComponent<CharacterControllerComponent>();
			Entity riding = scene.CreateEntity("Riding", character);
			riding.AddComponent<FixedJointComponent>();
			Entity flat = scene.CreateEntity("Flat");
			flat.AddComponent<RigidBody2DComponent>();
			Entity flatJoint = scene.CreateEntity("FlatJoint", flat);
			flatJoint.AddComponent<FixedJointComponent>();
			// ConnectedBody naming no entity, an entity without a body, a character, or the joint's own body.
			Entity dangling = scene.CreateEntity("Dangling", body);
			dangling.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = UUID(0xdead) });
			Entity empty = scene.CreateEntity("Empty");
			Entity toEmpty = scene.CreateEntity("ToEmpty", body);
			toEmpty.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = empty.GetUUID() });
			Entity toCharacter = scene.CreateEntity("ToCharacter", body);
			toCharacter.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = character.GetUUID() });
			Entity same = scene.CreateEntity("Same", body);
			same.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = body.GetUUID() });
			// A zero axis, equal limits, a minimum above the maximum.
			Entity zeroAxis = scene.CreateEntity("ZeroAxis", other);
			zeroAxis.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f) });
			Entity locked = scene.CreateEntity("Locked", other);
			locked.AddComponent<SliderJointComponent>(SliderJointComponent{ .UseLimits = true, .LowerLimit = 0.0f, .UpperLimit = 0.0f });
			Entity lockedHinge = scene.CreateEntity("LockedHinge", other);
			lockedHinge.AddComponent<HingeJointComponent>(HingeJointComponent{ .UseLimits = true, .LowerAngle = 0.0f, .UpperAngle = 0.0f });
			Entity inverted = scene.CreateEntity("Inverted", other);
			inverted.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .MinDistance = 2.0f, .MaxDistance = 1.0f });
			// Valid: equal limits without UseLimits, a minimum equal to the maximum, neither end Dynamic.
			Entity unlimited = scene.CreateEntity("Unlimited", other);
			unlimited.AddComponent<HingeJointComponent>(HingeJointComponent{ .UseLimits = false, .LowerAngle = 0.0f, .UpperAngle = 0.0f });
			Entity rod = scene.CreateEntity("Rod", other);
			rod.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .MinDistance = 1.0f, .MaxDistance = 1.0f });
			Entity anchored = Test::AddBoxBody(scene, "Anchored", glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(0.5f), BodyType::Static);
			anchored.AddComponent<FixedJointComponent>();
			// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3D): equal limits held by a spring are valid; a cone's zero axis, a
			// six-DOF's crossed Limited axis, crossed twist limits, a degenerate path, a pulley's crossed lengths; couplings naming no
			// hinge, no slider, one joint twice or two joints on one body.
			Entity springHeld = scene.CreateEntity("SpringHeld", other);
			springHeld.AddComponent<HingeJointComponent>(HingeJointComponent{ .UseLimits = true, .LowerAngle = 0.0f, .UpperAngle = 0.0f, .LimitFrequency = 2.0f });
			Entity coneAxis = scene.CreateEntity("ConeAxis", other);
			coneAxis.AddComponent<ConeJointComponent>(ConeJointComponent{ .Axis = glm::vec3(0.0f) });
			Entity crossedAxis = scene.CreateEntity("CrossedAxis", other);
			crossedAxis.AddComponent<SixDofJointComponent>(SixDofJointComponent{ .TranslationY = SixDofTranslationAxis{ .Mode = SixDofAxisMode::Limited, .LowerLimit = 0.5f, .UpperLimit = 0.1f } });
			Entity crossedTwist = scene.CreateEntity("CrossedTwist", other);
			crossedTwist.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .TwistMinAngle = 30.0f, .TwistMaxAngle = 10.0f });
			Entity degeneratePath = scene.CreateEntity("DegeneratePath", other);
			degeneratePath.AddComponent<PathJointComponent>(PathJointComponent{ .Points = { PathJointPoint{} } });
			Entity crossedPulley = scene.CreateEntity("CrossedPulley", other);
			crossedPulley.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = body.GetUUID(), .MinLength = 3.0f, .MaxLength = 2.0f });
			// The W69.2 review's finding 3: a MaxLength that is neither -1 nor at least 0.
			Entity shortPulley = scene.CreateEntity("ShortPulley", other);
			shortPulley.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = body.GetUUID(), .MaxLength = -0.5f });
			Entity hingeOnOther = scene.CreateEntity("HingeOnOther", other);
			hingeOnOther.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
			Entity hingeOnBody = scene.CreateEntity("HingeOnBody", body);
			hingeOnBody.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
			Entity secondHingeOnBody = scene.CreateEntity("SecondHingeOnBody", body);
			secondHingeOnBody.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
			Entity sliderOnBody = scene.CreateEntity("SliderOnBody", body);
			sliderOnBody.AddComponent<SliderJointComponent>();
			Entity noHinge = scene.CreateEntity("NoHinge");
			noHinge.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = empty.GetUUID(), .ConnectedHinge = hingeOnBody.GetUUID() });
			Entity noConnectedHinge = scene.CreateEntity("NoConnectedHinge");
			noConnectedHinge.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = hingeOnOther.GetUUID(), .ConnectedHinge = sliderOnBody.GetUUID() });
			Entity noSlider = scene.CreateEntity("NoSlider");
			noSlider.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = hingeOnOther.GetUUID(), .Slider = hingeOnBody.GetUUID() });
			Entity twice = scene.CreateEntity("Twice");
			twice.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = hingeOnOther.GetUUID(), .ConnectedHinge = hingeOnOther.GetUUID() });
			Entity oneBody = scene.CreateEntity("OneBody");
			oneBody.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = hingeOnBody.GetUUID(), .ConnectedHinge = secondHingeOnBody.GetUUID() });
			Entity meshing = scene.CreateEntity("Meshing");
			meshing.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = hingeOnOther.GetUUID(), .ConnectedHinge = hingeOnBody.GetUUID() });
			Entity rack = scene.CreateEntity("Rack");
			rack.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = hingeOnOther.GetUUID(), .Slider = sliderOnBody.GetUUID() });
			// A coupling over a joint that cannot be made is not creatable, without a diagnostic of its own.
			Entity overInvalid = scene.CreateEntity("OverInvalid");
			overInvalid.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = zeroAxis.GetUUID(), .ConnectedHinge = hingeOnBody.GetUUID() });

			const PhysicsJointComposition composition = Compose(scene);
			const auto expect = [&composition](Entity entity, std::string_view subject)
			{
				CAPTURE(entity.GetName());
				const std::vector<std::string> subjects = InvalidSubjects(composition, entity.GetUUID());
				REQUIRE(subjects.size() == 1);
				CHECK(subjects[0] == subject);
				const PhysicsJointPlan* plan = FindJoint(composition, entity.GetUUID());
				REQUIRE(plan != nullptr);
				CHECK_FALSE(plan->IsCreatable);
			};
			expect(loose, "body");
			expect(bare, "body");
			expect(riding, "character");
			expect(flatJoint, "2d");
			expect(dangling, "connected");
			expect(toEmpty, "connected");
			expect(toCharacter, "character");
			expect(same, "same");
			expect(zeroAxis, "axis");
			expect(locked, "limits");
			expect(lockedHinge, "limits");
			expect(inverted, "distance");
			expect(coneAxis, "axis");
			expect(crossedAxis, "limits");
			expect(crossedTwist, "twist");
			expect(degeneratePath, "path");
			expect(crossedPulley, "pulley");
			expect(shortPulley, "pulley");
			const auto shortFound = std::find_if(composition.Diagnostics.begin(), composition.Diagnostics.end(), [&shortPulley](const PhysicsDiagnostic& diagnostic)
			{
				return diagnostic.Entity == shortPulley.GetUUID();
			});
			REQUIRE(shortFound != composition.Diagnostics.end());
			CHECK(shortFound->Component == "PulleyJoint");
			CHECK(shortFound->Field == "MaxLength");
			expect(noHinge, "hinge");
			expect(noConnectedHinge, "hinge");
			expect(noSlider, "slider");
			expect(twice, "coupled");
			expect(oneBody, "coupled");
			CHECK(InvalidSubjects(composition, overInvalid.GetUUID()).empty());
			REQUIRE(FindJoint(composition, overInvalid.GetUUID()) != nullptr);
			CHECK_FALSE(FindJoint(composition, overInvalid.GetUUID())->IsCreatable);
			for (const Entity valid : { unlimited, rod, anchored, springHeld, meshing, rack })
			{
				CAPTURE(valid.GetName());
				CHECK(InvalidSubjects(composition, valid.GetUUID()).empty());
				const PhysicsJointPlan* plan = FindJoint(composition, valid.GetUUID());
				REQUIRE(plan != nullptr);
				CHECK(plan->IsCreatable);
			}
			// The diagnostic names the component, its field and the entity, and is an Error.
			const auto found = std::find_if(composition.Diagnostics.begin(), composition.Diagnostics.end(), [&zeroAxis](const PhysicsDiagnostic& diagnostic)
			{
				return diagnostic.Entity == zeroAxis.GetUUID();
			});
			REQUIRE(found != composition.Diagnostics.end());
			CHECK(found->Component == "HingeJoint");
			CHECK(found->Field == "Axis");
			CHECK(found->Severity == DiagnosticSeverity::Error);
			CHECK_FALSE(found->AutoFixable);
			CHECK(std::is_sorted(composition.Diagnostics.begin(), composition.Diagnostics.end(), [](const PhysicsDiagnostic& a, const PhysicsDiagnostic& b)
			{
				return std::tie(a.Entity, a.Code, a.Subject) < std::tie(b.Entity, b.Code, b.Subject);
			}));
		}

		TEST_CASE("PhysicsJoints: a joint whose body a body diagnostic refused gets no second diagnostic")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// A Dynamic body with every degree of freedom locked is refused with PHYSICS_ALL_DOFS_LOCKED.
			Entity locked = Test::AddBoxBody(scene, "Locked", glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Test::PatchRigidBody(locked, [](RigidBodyComponent& body)
			{
				body.LockTranslation = glm::bvec3(true);
				body.LockRotation = glm::bvec3(true);
			});
			locked.AddComponent<HingeJointComponent>();
			Entity free = Test::AddBoxBody(scene, "Free", glm::vec3(2.0f, 2.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			free.AddComponent<FixedJointComponent>(FixedJointComponent{ .ConnectedBody = locked.GetUUID() });

			const PhysicsJointComposition composition = Compose(scene);
			CHECK(composition.Diagnostics.empty());
			REQUIRE(composition.Joints.size() == 2);
			CHECK_FALSE(composition.Joints[0].IsCreatable);
			CHECK_FALSE(composition.Joints[1].IsCreatable);
		}

		TEST_CASE("PhysicsJoints: a joint component is read in the world's units")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hinge = scene.CreateEntity("Hinge");
			hinge.AddComponent<HingeJointComponent>(HingeJointComponent{ .UseLimits = true,
				.LowerAngle = -90.0f,
				.UpperAngle = 45.0f,
				.MaxFrictionTorque = 3.0f,
				.Motor = JointMotorMode::Position,
				.MotorTargetVelocity = 180.0f,
				.MotorTargetAngle = 30.0f,
				.MotorMaxTorque = 50.0f,
				.CollideConnected = true,
				.BreakForce = 10.0f,
				.BreakTorque = 20.0f,
				.Broken = true });
			const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(hinge);
			REQUIRE(fields.has_value());
			const float pi = std::numbers::pi_v<float>;
			CHECK(fields->Type == PhysicsJointType::Hinge);
			CHECK(fields->Settings.LowerLimit == doctest::Approx(-pi / 2.0f));
			CHECK(fields->Settings.UpperLimit == doctest::Approx(pi / 4.0f));
			CHECK(fields->Settings.MotorTargetVelocity == doctest::Approx(pi));
			CHECK(fields->Settings.MotorTargetPosition == doctest::Approx(pi / 6.0f));
			CHECK(fields->Settings.MaxFriction == 3.0f);
			CHECK(fields->Settings.MotorMaxForce == 50.0f);
			CHECK(fields->Settings.Motor == PhysicsJointMotor::Position);
			CHECK(fields->Settings.CollideConnected);
			CHECK(fields->BreakForce == 10.0f);
			CHECK(fields->BreakTorque == 20.0f);
			CHECK(fields->Broken);

			Entity rope = scene.CreateEntity("Rope");
			rope.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedAnchor = glm::vec3(1.0f, 2.0f, 3.0f),
				.MinDistance = 0.5f,
				.MaxDistance = 2.0f,
				.Frequency = 3.0f,
				.Damping = 0.5f });
			const std::optional<PhysicsJointFields> distance = ReadPhysicsJoint(rope);
			REQUIRE(distance.has_value());
			CHECK(distance->Type == PhysicsJointType::Distance);
			CHECK(distance->ConnectedAnchor == glm::vec3(1.0f, 2.0f, 3.0f));
			CHECK(distance->Settings.LowerLimit == 0.5f);
			CHECK(distance->Settings.UpperLimit == 2.0f);
			CHECK(distance->Settings.LimitFrequency == 3.0f);
			CHECK(distance->Settings.LimitDamping == 0.5f);
			CHECK(distance->BreakTorque == 0.0f);

			CHECK_FALSE(ReadPhysicsJoint(scene.CreateEntity("None")).has_value());
			WritePhysicsJointBroken(rope, true);
			CHECK(rope.GetComponent<DistanceJointComponent>().Broken);

			// M69: the new types' degrees become radians, their torques MotorMaxForce, a coupling's names and ratio its own.
			Entity bail = scene.CreateEntity("Bail");
			bail.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .NormalHalfConeAngle = 90.0f,
				.PlaneHalfConeAngle = 45.0f,
				.TwistMinAngle = -180.0f,
				.TwistMaxAngle = 30.0f,
				.MaxFrictionTorque = 2.0f,
				.TwistMotor = JointMotorMode::Velocity,
				.MotorTargetAngularVelocity = glm::vec3(180.0f, 0.0f, 0.0f),
				.MotorMaxTorque = 7.0f,
				.VelocitySteps = 12 });
			const std::optional<PhysicsJointFields> swingTwist = ReadPhysicsJoint(bail);
			REQUIRE(swingTwist.has_value());
			CHECK(swingTwist->Type == PhysicsJointType::SwingTwist);
			CHECK(swingTwist->Settings.SwingTwist.NormalHalfConeAngle == doctest::Approx(std::numbers::pi / 2.0));
			CHECK(swingTwist->Settings.SwingTwist.TwistMinAngle == doctest::Approx(-std::numbers::pi));
			CHECK(swingTwist->Settings.SwingTwist.TwistMotor == PhysicsJointMotor::Velocity);
			CHECK(swingTwist->Settings.SwingTwist.MotorTargetAngularVelocity.x == doctest::Approx(std::numbers::pi));
			CHECK(swingTwist->Settings.MaxFriction == 2.0f);
			CHECK(swingTwist->Settings.MotorMaxForce == 7.0f);
			CHECK(swingTwist->Settings.VelocitySteps == 12);
			Entity drawer = scene.CreateEntity("Drawer");
			drawer.AddComponent<SixDofJointComponent>(SixDofJointComponent{ .TranslationX = SixDofTranslationAxis{ .Mode = SixDofAxisMode::Limited, .UpperLimit = 0.4f, .MotorDirection = JointMotorDirection::Negative },
				.RotationZ = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed, .MotorTargetAngle = 90.0f },
				.MotorMaxTorque = 9.0f });
			const std::optional<PhysicsJointFields> sixDof = ReadPhysicsJoint(drawer);
			REQUIRE(sixDof.has_value());
			CHECK(sixDof->Settings.SixDof.Axes[0].Mode == PhysicsJointAxisMode::Limited);
			CHECK(sixDof->Settings.SixDof.Axes[0].Upper == 0.4f);
			CHECK(sixDof->Settings.SixDof.Axes[0].MotorDirection == PhysicsJointMotorDirection::Negative);
			CHECK(sixDof->Settings.SixDof.Axes[5].Mode == PhysicsJointAxisMode::Fixed);
			CHECK(sixDof->Settings.SixDof.Axes[5].MotorTargetPosition == doctest::Approx(std::numbers::pi / 2.0));
			CHECK(sixDof->Settings.SixDof.MotorMaxTorque == 9.0f);
			Entity mesh = scene.CreateEntity("Mesh");
			mesh.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = bail.GetUUID(), .ConnectedHinge = drawer.GetUUID(), .Ratio = -1.5f, .BreakTorque = 3.0f });
			const std::optional<PhysicsJointFields> gear = ReadPhysicsJoint(mesh);
			REQUIRE(gear.has_value());
			CHECK(gear->Type == PhysicsJointType::Gear);
			CHECK(gear->Coupled == std::array<UUID, 2>{ bail.GetUUID(), drawer.GetUUID() });
			CHECK(gear->Settings.Coupling.Ratio == -1.5f);
			CHECK(gear->BreakTorque == 3.0f);
			CHECK(gear->BreakForce == 0.0f);
			WritePhysicsJointBroken(mesh, true);
			CHECK(mesh.GetComponent<GearJointComponent>().Broken);

			// The W69.2 review's finding 3: the four M37 joints' new fields, and the cone's, path's, pulley's and rack and pinion's
			// mappings, each read and written broken.
			Entity soft = scene.CreateEntity("Soft");
			soft.AddComponent<HingeJointComponent>(HingeJointComponent{ .LimitFrequency = 3.0f,
				.LimitDamping = 0.5f,
				.MotorDirection = JointMotorDirection::Positive,
				.VelocitySteps = 7,
				.PositionSteps = 4 });
			const std::optional<PhysicsJointFields> softHinge = ReadPhysicsJoint(soft);
			REQUIRE(softHinge.has_value());
			CHECK(softHinge->Settings.LimitFrequency == 3.0f);
			CHECK(softHinge->Settings.LimitDamping == 0.5f);
			CHECK(softHinge->Settings.MotorDirection == PhysicsJointMotorDirection::Positive);
			CHECK(softHinge->Settings.VelocitySteps == 7);
			CHECK(softHinge->Settings.PositionSteps == 4);
			Entity piston = scene.CreateEntity("Piston");
			piston.AddComponent<SliderJointComponent>(SliderJointComponent{ .LimitFrequency = 3.0f,
				.LimitDamping = 0.5f,
				.MotorDirection = JointMotorDirection::Negative,
				.VelocitySteps = 7,
				.PositionSteps = 4 });
			const std::optional<PhysicsJointFields> softSlider = ReadPhysicsJoint(piston);
			REQUIRE(softSlider.has_value());
			CHECK(softSlider->Settings.LimitFrequency == 3.0f);
			CHECK(softSlider->Settings.LimitDamping == 0.5f);
			CHECK(softSlider->Settings.MotorDirection == PhysicsJointMotorDirection::Negative);
			CHECK(softSlider->Settings.VelocitySteps == 7);
			CHECK(softSlider->Settings.PositionSteps == 4);
			Entity tether = scene.CreateEntity("Tether");
			tether.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .VelocitySteps = 9, .PositionSteps = 5 });
			Entity weld = scene.CreateEntity("Weld");
			weld.AddComponent<FixedJointComponent>(FixedJointComponent{ .VelocitySteps = 11, .PositionSteps = 6 });
			const std::optional<PhysicsJointFields> tetherFields = ReadPhysicsJoint(tether);
			const std::optional<PhysicsJointFields> weldFields = ReadPhysicsJoint(weld);
			REQUIRE(tetherFields.has_value());
			REQUIRE(weldFields.has_value());
			CHECK(tetherFields->Settings.VelocitySteps == 9);
			CHECK(tetherFields->Settings.PositionSteps == 5);
			CHECK(weldFields->Settings.VelocitySteps == 11);
			CHECK(weldFields->Settings.PositionSteps == 6);

			Entity rod = scene.CreateEntity("Rod");
			rod.AddComponent<ConeJointComponent>(ConeJointComponent{ .Axis = glm::vec3(0.0f, -1.0f, 0.0f), .HalfConeAngle = 30.0f });
			const std::optional<PhysicsJointFields> cone = ReadPhysicsJoint(rod);
			REQUIRE(cone.has_value());
			CHECK(cone->Type == PhysicsJointType::Cone);
			CHECK(cone->Axis == glm::vec3(0.0f, -1.0f, 0.0f));
			CHECK(cone->Settings.Cone.HalfConeAngle == doctest::Approx(pi / 6.0f));

			Entity cart = scene.CreateEntity("Cart");
			PathJointComponent track{ .Looping = true,
				.Rotation = PathJointRotation::ToPath,
				.MaxFrictionForce = 4.0f,
				.Motor = JointMotorMode::Position,
				.MotorDirection = JointMotorDirection::Negative,
				.MotorTargetVelocity = 1.5f,
				.MotorTargetPosition = 2.5f,
				.MotorMaxForce = 60.0f,
				.MotorFrequency = 3.0f,
				.MotorDamping = 0.75f };
			track.Points = { PathJointPoint{ .Position = glm::vec3(0.0f), .Tangent = glm::vec3(1.0f, 0.0f, 0.0f), .Normal = glm::vec3(0.0f, 1.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(2.0f, 0.0f, 0.0f), .Tangent = glm::vec3(0.0f, 0.0f, 1.0f), .Normal = glm::vec3(0.0f, 1.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(1.0f, 0.0f, 2.0f), .Tangent = glm::vec3(-1.0f, 0.0f, 0.0f), .Normal = glm::vec3(0.0f, 0.0f, 1.0f) } };
			cart.AddComponent<PathJointComponent>(track);
			const std::optional<PhysicsJointFields> path = ReadPhysicsJoint(cart);
			REQUIRE(path.has_value());
			CHECK(path->Type == PhysicsJointType::Path);
			REQUIRE(path->PathPoints.size() == 3);
			CHECK(path->PathPoints[2].Position == glm::vec3(1.0f, 0.0f, 2.0f));
			CHECK(path->PathPoints[1].Tangent == glm::vec3(0.0f, 0.0f, 1.0f));
			CHECK(path->PathPoints[2].Normal == glm::vec3(0.0f, 0.0f, 1.0f));
			CHECK(path->Looping);
			CHECK(path->Settings.Path.Rotation == PhysicsJointPathRotation::ToPath);
			CHECK(path->Settings.MaxFriction == 4.0f);
			CHECK(path->Settings.Motor == PhysicsJointMotor::Position);
			CHECK(path->Settings.MotorDirection == PhysicsJointMotorDirection::Negative);
			CHECK(path->Settings.MotorTargetVelocity == 1.5f);
			CHECK(path->Settings.MotorTargetPosition == 2.5f);
			CHECK(path->Settings.MotorMaxForce == 60.0f);
			CHECK(path->Settings.MotorFrequency == 3.0f);
			CHECK(path->Settings.MotorDamping == 0.75f);

			Entity load = scene.CreateEntity("Load");
			load.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .Anchor = glm::vec3(0.0f, 0.1f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.2f, 0.0f),
				.FixedPoint = glm::vec3(0.0f, 3.0f, 0.0f),
				.ConnectedFixedPoint = glm::vec3(2.0f, 3.0f, 0.0f),
				.Ratio = 2.0f,
				.MinLength = 1.0f,
				.MaxLength = 6.0f });
			const std::optional<PhysicsJointFields> pulley = ReadPhysicsJoint(load);
			REQUIRE(pulley.has_value());
			CHECK(pulley->Type == PhysicsJointType::Pulley);
			CHECK(pulley->Anchor == glm::vec3(0.0f, 0.1f, 0.0f));
			CHECK(pulley->ConnectedAnchor == glm::vec3(0.0f, 0.2f, 0.0f));
			CHECK(pulley->FixedPoint == glm::vec3(0.0f, 3.0f, 0.0f));
			CHECK(pulley->ConnectedFixedPoint == glm::vec3(2.0f, 3.0f, 0.0f));
			CHECK(pulley->Settings.Pulley.Ratio == 2.0f);
			CHECK(pulley->Settings.Pulley.MinLength == 1.0f);
			CHECK(pulley->Settings.Pulley.MaxLength == 6.0f);

			Entity winch = scene.CreateEntity("Winch");
			winch.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = soft.GetUUID(), .Slider = piston.GetUUID(), .MetresPerTurn = 0.25f, .BreakForce = 30.0f });
			const std::optional<PhysicsJointFields> rack = ReadPhysicsJoint(winch);
			REQUIRE(rack.has_value());
			CHECK(rack->Type == PhysicsJointType::RackAndPinion);
			CHECK(rack->Coupled == std::array<UUID, 2>{ soft.GetUUID(), piston.GetUUID() });
			CHECK(rack->Settings.Coupling.Ratio == 0.25f);
			CHECK(rack->BreakForce == 30.0f);
			CHECK(rack->BreakTorque == 0.0f);

			// Written broken, each of them.
			for (Entity entity : { soft, piston, tether, weld, rod, cart, load, winch, bail, drawer })
			{
				const std::string name(entity.GetName());
				CAPTURE(name);
				WritePhysicsJointBroken(entity, true);
				const std::optional<PhysicsJointFields> broken = ReadPhysicsJoint(entity);
				REQUIRE(broken.has_value());
				CHECK(broken->Broken);
			}
		}

		TEST_CASE("PhysicsJoints: a joint's world frame bakes in its entity's transform, and body frames convert both ways")
		{
			// An entity at (1, 2, 3) turned 90 degrees about Y and scaled 2: its Anchor (1, 0, 0) lies at (1, 2, 1) and its X
			// axis along -Z.
			const glm::quat turn = glm::angleAxis(std::numbers::pi_v<float> / 2.0f, glm::vec3(0.0f, 1.0f, 0.0f));
			const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f)) * glm::mat4_cast(turn) * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
			PhysicsJointFields fields;
			fields.Type = PhysicsJointType::Hinge;
			fields.Anchor = glm::vec3(1.0f, 0.0f, 0.0f);
			fields.Axis = glm::vec3(3.0f, 0.0f, 0.0f);
			const std::optional<PhysicsJointFrame> frame = MakePhysicsJointWorldFrame(world, fields);
			REQUIRE(frame.has_value());
			CHECK(frame->Point.x == doctest::Approx(1.0));
			CHECK(frame->Point.y == doctest::Approx(2.0));
			CHECK(frame->Point.z == doctest::Approx(1.0));
			CHECK(frame->Axis.z == doctest::Approx(-1.0));
			CHECK(glm::length(frame->Normal) == doctest::Approx(1.0));
			CHECK(std::abs(glm::dot(frame->Axis, frame->Normal)) < 1.0e-6f);

			const PhysicsPose pose{ .Position = glm::vec3(1.0f, 2.0f, 3.0f), .Rotation = turn };
			const PhysicsJointFrame local = ToPhysicsJointBodyFrame(pose, *frame);
			CHECK(local.Point.x == doctest::Approx(2.0));
			CHECK(local.Axis.x == doctest::Approx(1.0));
			const PhysicsJointFrame back = ToPhysicsJointWorldFrame(pose, local);
			CHECK(back.Point.z == doctest::Approx(1.0));
			CHECK(back.Axis.z == doctest::Approx(-1.0));

			// A zero axis has no frame.
			fields.Axis = glm::vec3(0.0f);
			CHECK_FALSE(MakePhysicsJointWorldFrame(world, fields).has_value());

			// M69: a swing-twist's and six-DOF's axis is the entity's X axis and their normal its Y axis made perpendicular to
			// it (Gram-Schmidt), so a sheared entity still gives an orthonormal frame; a coupling has no frame.
			const glm::mat4 sheared = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f))
				* glm::mat4(glm::vec4(1.0f, 0.0f, 0.0f, 0.0f), glm::vec4(0.5f, 1.0f, 0.0f, 0.0f), glm::vec4(0.0f, 0.0f, 1.0f, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
			for (const PhysicsJointType type : { PhysicsJointType::SwingTwist, PhysicsJointType::SixDof })
			{
				CAPTURE(type);
				PhysicsJointFields swing;
				swing.Type = type;
				const std::optional<PhysicsJointFrame> made = MakePhysicsJointWorldFrame(sheared, swing);
				REQUIRE(made.has_value());
				CHECK(made->Axis.x == doctest::Approx(1.0));
				CHECK(std::abs(glm::dot(made->Axis, made->Normal)) < 1.0e-6f);
				CHECK(glm::length(made->Normal) == doctest::Approx(1.0));
				CHECK(made->Normal.y == doctest::Approx(1.0));
				// The W69.2 review's finding 5: scaled down to 1e-5, the normal is still the entity's Y axis, not the fallback
				// (world Z), which would swap the swing limits' axes.
				const std::optional<PhysicsJointFrame> tiny = MakePhysicsJointWorldFrame(sheared * glm::scale(glm::mat4(1.0f), glm::vec3(1.0e-5f)), swing);
				REQUIRE(tiny.has_value());
				CHECK(tiny->Normal.y == doctest::Approx(1.0));
			}
			PhysicsJointFields gear;
			gear.Type = PhysicsJointType::Gear;
			CHECK_FALSE(MakePhysicsJointWorldFrame(world, gear).has_value());
		}
	}

}
