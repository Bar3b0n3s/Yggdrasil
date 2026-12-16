#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentRegistration.h"

#include <string_view>
#include <type_traits>

// The Joints category (M37, Docs/Decisions/0054-m37-joints.md decision 1; ADR 0052's phase-6 ledger: a sixteenth category
// after Navigation, in landing order): HingeJoint, SliderJoint, DistanceJoint and FixedJoint, each joining the body of the
// RigidBody at or above its entity to another body or the world (Architecture §5.3, §9.10). One component per type, so each
// has only the fields it uses; each excludes the others (M37's four; M69's twelve, each excluding the other eleven), so an entity holds at most one joint. Field bounds keep every
// value Jolt receives valid (§9.1): angles within a turn, non-negative frictions, forces and distances, a motor's
// frequency above 0, and springs and targets bounded so the solver's constants stay finite (the world's bounds,
// Physics/PhysicsJoint.h). What spans fields or entities (a zero Axis, equal limits, a MinDistance above MaxDistance, ends
// that make no body) is PHYSICS_JOINT_INVALID's (Scene/PhysicsJoints.h), never a write error, so a script may set the
// fields of a joint in any order.
//
// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3A): PointJoint, SwingTwistJoint, ConeJoint, SixDofJoint, PathJoint,
// PulleyJoint, GearJoint and RackAndPinionJoint after FixedJoint, with the enums JointMotorDirection, JointSwingType,
// SixDofAxisMode and PathJointRotation and the structs SixDofTranslationAxis, SixDofRotationAxis and PathJointPoint; every
// joint excludes the eleven others through one helper (ExcludesOtherJoints), so one joint per entity stays; the four M37
// components gain the joint tuning (version 1 kept: an added field with a default needs no migration). Common fields after
// each component's own: CollideConnected, BreakForce and BreakTorque where it carries them, Broken, VelocitySteps and
// PositionSteps.

namespace Engine {

	namespace Utils {

		// The farthest anchor and slider limit, the longest distance (MaxPhysicsCoordinate), the fastest motor target and the
		// strongest motor, and the spring bounds, as registry bounds.
		constexpr double MaxJointCoordinate = static_cast<double>(MaxPhysicsCoordinate);
		constexpr double MaxJointMotorTarget = static_cast<double>(MaxPhysicsJointMotorTarget);
		constexpr double MaxJointMotorForce = static_cast<double>(MaxPhysicsJointMotorForce);
		constexpr double MinJointMotorFrequency = static_cast<double>(MinPhysicsJointMotorFrequency);
		constexpr double MaxJointSpring = static_cast<double>(MaxPhysicsJointSpring);

		// The descriptions the joint components share.
		constexpr std::string_view ConnectedBodyDescription =
			"The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own "
			"colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.";
		constexpr std::string_view AnchorDescription = "The joint's point in this entity's space, in metres (its scale applies).";
		constexpr std::string_view CollideConnectedDescription =
			"Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event "
			"between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.";
		constexpr std::string_view BreakForceDescription =
			"The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never "
			"breaks.";
		constexpr std::string_view BreakTorqueDescription =
			"The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.";
		constexpr std::string_view BrokenDescription =
			"Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until "
			"Broken is set false again, which mends it where it was first made.";
		constexpr std::string_view MotorDescription = "What the motor does: Off, drive to a target velocity, or drive to a target through a spring.";
		constexpr std::string_view MotorFrequencyDescription =
			"The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default).";
		constexpr std::string_view MotorDampingDescription =
			"The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped.";
		// M69:
		constexpr double MaxJointSolverSteps = static_cast<double>(MaxPhysicsJointSolverSteps);
		constexpr double MinJointRatio = static_cast<double>(MinPhysicsJointRatio);
		constexpr double MaxJointRatio = static_cast<double>(MaxPhysicsJointRatio);
		constexpr std::string_view VelocityStepsDescription =
			"The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear "
			"train firmer, at a cost for its whole island (an island takes the largest of its joints').";
		constexpr std::string_view PositionStepsDescription = "The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.";
		constexpr std::string_view LimitFrequencyDescription =
			"The frequency of the spring that softens the limits, in hertz: 0 holds them rigidly; above 0 the joint gives past a limit and "
			"springs back, and equal limits hold it to that pose like a spring.";
		constexpr std::string_view LimitDampingDescription = "The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped.";
		constexpr std::string_view MotorDirectionDescription =
			"Which way the motor may push: Both, or only the Positive or Negative way, so it drives the joint one way and lets it go the other.";
		constexpr std::string_view SwingTwistAnchorDescription =
			"The joint's point in this entity's space, in metres (its scale applies); the entity's X axis is its twist axis, and "
			"PlaneHalfConeAngle limits its swing about the entity's Y axis and NormalHalfConeAngle about its Z axis.";

		// Every joint component, in BuiltinComponents order: each excludes the others, so an entity holds at most one joint.
		template<typename... Joints>
		struct JointComponentList
		{
		};
		using JointComponents = JointComponentList<HingeJointComponent, SliderJointComponent, DistanceJointComponent, FixedJointComponent, PointJointComponent,
			SwingTwistJointComponent, ConeJointComponent, SixDofJointComponent, PathJointComponent, PulleyJointComponent, GearJointComponent,
			RackAndPinionJointComponent>;

		// `Self` excludes `Joint` unless it is `Joint` (whose builder it then leaves alone).
		template<typename Self, typename Joint>
		static void ExcludeJoint([[maybe_unused]] ComponentBuilder<Self>& builder)
		{
			if constexpr (!std::is_same_v<Self, Joint>)
				builder.template Excludes<Joint>();
		}

		template<typename Self, typename... Joints>
		static void ExcludeJoints(ComponentBuilder<Self>& builder, JointComponentList<Joints...> /*joints*/)
		{
			(ExcludeJoint<Self, Joints>(builder), ...);
		}

		// `builder` excluding every joint component but its own.
		template<typename Self>
		static ComponentBuilder<Self>& ExcludesOtherJoints(ComponentBuilder<Self>& builder)
		{
			ExcludeJoints(builder, JointComponents{});
			return builder;
		}

	}

	namespace Utils {

		// M69: the common fields of a joint component after its own (CollideConnected, BreakForce or BreakTorque where it carries
		// them, Broken, VelocitySteps and PositionSteps).
		template<typename T>
		static void AddCommonJointFields(ComponentBuilder<T>& builder, bool force, bool torque)
		{
			builder.Field("CollideConnected", &T::CollideConnected, CollideConnectedDescription);
			if constexpr (requires { &T::BreakForce; })
			{
				if (force)
					builder.Field("BreakForce", &T::BreakForce, BreakForceDescription, { .Min = 0.0, .Unit = "N" });
			}
			if constexpr (requires { &T::BreakTorque; })
			{
				if (torque)
					builder.Field("BreakTorque", &T::BreakTorque, BreakTorqueDescription, { .Min = 0.0, .Unit = "N m" });
			}
			builder.Field("Broken", &T::Broken, BrokenDescription)
				.Field("VelocitySteps", &T::VelocitySteps, VelocityStepsDescription, { .Min = 0.0, .Max = MaxJointSolverSteps })
				.Field("PositionSteps", &T::PositionSteps, PositionStepsDescription, { .Min = 0.0, .Max = MaxJointSolverSteps });
		}

		// M69's structs and components, after FixedJoint.
		static void RegisterJointsII(TypeRegistry& registry)
		{
			registry.Struct<SixDofTranslationAxis>("SixDofTranslationAxis", "One translation axis of a SixDofJoint: its mode, limits, friction and motor.")
				.Field("Mode", &SixDofTranslationAxis::Mode, "Whether the axis is Free, Limited or Fixed.")
				.Field("LowerLimit", &SixDofTranslationAxis::LowerLimit,
					"The lowest position along the axis while Limited, in metres from where the joint was made; above UpperLimit the joint is invalid.",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("UpperLimit", &SixDofTranslationAxis::UpperLimit, "The highest position along the axis while Limited, in metres.",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("LimitFrequency", &SixDofTranslationAxis::LimitFrequency, LimitFrequencyDescription, { .Min = 0.0, .Max = MaxJointSpring, .Unit = "Hz" })
				.Field("LimitDamping", &SixDofTranslationAxis::LimitDamping, LimitDampingDescription, { .Min = 0.0, .Max = MaxJointSpring })
				.Field("MaxFriction", &SixDofTranslationAxis::MaxFriction, "The friction force, in newtons, that resists motion along the axis while its motor is Off.",
					{ .Min = 0.0, .Unit = "N" })
				.Field("Motor", &SixDofTranslationAxis::Motor, MotorDescription)
				.Field("MotorDirection", &SixDofTranslationAxis::MotorDirection, MotorDirectionDescription)
				.Field("MotorTargetVelocity", &SixDofTranslationAxis::MotorTargetVelocity, "The velocity a Velocity motor drives to, in metres per second.",
					{ .Min = -MaxJointMotorTarget, .Max = MaxJointMotorTarget, .Unit = "m/s" })
				.Field("MotorTargetPosition", &SixDofTranslationAxis::MotorTargetPosition, "The position a Position motor drives to, in metres from where the joint was made.",
					{ .Min = -MaxJointMotorTarget, .Max = MaxJointMotorTarget, .Unit = "m" });
			registry.Struct<SixDofRotationAxis>("SixDofRotationAxis", "One rotation axis of a SixDofJoint: its mode, limits, friction and motor.")
				.Field("Mode", &SixDofRotationAxis::Mode, "Whether the axis is Free, Limited or Fixed.")
				.Field("LowerAngle", &SixDofRotationAxis::LowerAngle,
					"The lowest angle about the axis while Limited, in degrees; above UpperAngle the joint is invalid. With the Cone swing type, the Y "
					"and Z limits are symmetric, from UpperAngle.",
					{ .Min = -180.0, .Max = 180.0, .Unit = "deg" })
				.Field("UpperAngle", &SixDofRotationAxis::UpperAngle, "The highest angle about the axis while Limited, in degrees.", { .Min = -180.0, .Max = 180.0, .Unit = "deg" })
				.Field("MaxFriction", &SixDofRotationAxis::MaxFriction, "The friction torque, in newton metres, that resists turning about the axis while its motor is Off.",
					{ .Min = 0.0, .Unit = "N m" })
				.Field("Motor", &SixDofRotationAxis::Motor, MotorDescription)
				.Field("MotorDirection", &SixDofRotationAxis::MotorDirection, MotorDirectionDescription)
				.Field("MotorTargetVelocity", &SixDofRotationAxis::MotorTargetVelocity, "The angular velocity a Velocity motor drives to, in degrees per second.",
					{ .Min = -MaxJointMotorTarget, .Max = MaxJointMotorTarget, .Unit = "deg/s" })
				.Field("MotorTargetAngle", &SixDofRotationAxis::MotorTargetAngle,
					"The angle a Position motor drives to, in degrees; the three rotation axes' targets make one orientation (the twist about X, then "
					"the swing about Y and Z).",
					{ .Min = -180.0, .Max = 180.0, .Unit = "deg" });
			registry.Struct<PathJointPoint>("PathJointPoint", "One point of a PathJoint's path, in the joint entity's space as it is when the joint is first made.")
				.Field("Position", &PathJointPoint::Position, "The point, in metres.", { .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("Tangent", &PathJointPoint::Tangent, "The direction along the path at the point; its length shapes the curve (a Hermite tangent). Not zero.")
				.Field("Normal", &PathJointPoint::Normal, "The direction across the path at the point (up, for a track); not along the tangent.");

			auto point = RegisterComponent<PointJointComponent>(registry, "PointJoint",
				"Holds a point of the body of the RigidBody at or above the entity to another body or the world, every rotation free: a ball and "
				"socket, like a sling's leg or a chain link.");
			ExcludesOtherJoints(point.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("ConnectedBody", &PointJointComponent::ConnectedBody, ConnectedBodyDescription)
				.Field("Anchor", &PointJointComponent::Anchor, "The ball's centre in this entity's space, in metres (its scale applies).",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" });
			AddCommonJointFields(point, true, false);

			auto swingTwist = RegisterComponent<SwingTwistJointComponent>(registry, "SwingTwistJoint",
				"A ball and socket whose swing and twist are limited and can be motorized, like a shoulder or a bucket's bail. The entity's X "
				"axis is the twist axis; PlaneHalfConeAngle limits its swing about the entity's Y axis and NormalHalfConeAngle about its Z "
				"axis (Jolt's plane axis is the entity's Z).");
			ExcludesOtherJoints(swingTwist.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("ConnectedBody", &SwingTwistJointComponent::ConnectedBody, ConnectedBodyDescription)
				.Field("Anchor", &SwingTwistJointComponent::Anchor, SwingTwistAnchorDescription, { .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("SwingType", &SwingTwistJointComponent::SwingType, "How the swing is limited: an elliptic Cone or a Pyramid of the two half angles.")
				.Field("NormalHalfConeAngle", &SwingTwistJointComponent::NormalHalfConeAngle, "The most the twist axis swings about the entity's Z axis, in degrees.",
					{ .Min = 0.0, .Max = 180.0, .Unit = "deg" })
				.Field("PlaneHalfConeAngle", &SwingTwistJointComponent::PlaneHalfConeAngle, "The most the twist axis swings about the entity's Y axis, in degrees.",
					{ .Min = 0.0, .Max = 180.0, .Unit = "deg" })
				.Field("TwistMinAngle", &SwingTwistJointComponent::TwistMinAngle,
					"The smallest twist about the twist axis, in degrees from the authored pose; above TwistMaxAngle the joint is invalid.",
					{ .Min = -180.0, .Max = 180.0, .Unit = "deg" })
				.Field("TwistMaxAngle", &SwingTwistJointComponent::TwistMaxAngle, "The largest twist about the twist axis, in degrees from the authored pose.",
					{ .Min = -180.0, .Max = 180.0, .Unit = "deg" })
				.Field("MaxFrictionTorque", &SwingTwistJointComponent::MaxFrictionTorque, "The friction torque, in newton metres, that resists turning while the motors are Off.",
					{ .Min = 0.0, .Unit = "N m" })
				.Field("SwingMotor", &SwingTwistJointComponent::SwingMotor, "What the swing motor does: Off, drive to a target angular velocity, or to MotorTargetRotation.")
				.Field("TwistMotor", &SwingTwistJointComponent::TwistMotor, "What the twist motor does: Off, drive to a target angular velocity, or to MotorTargetRotation.")
				.Field("MotorTargetRotation", &SwingTwistJointComponent::MotorTargetRotation,
					"The rotation Position motors drive to, relative to the authored pose, in the joint's frame (X the twist axis); normalized when used.")
				.Field("MotorTargetAngularVelocity", &SwingTwistJointComponent::MotorTargetAngularVelocity,
					"The angular velocity Velocity motors drive to, in degrees per second about the joint's X, Y and Z axes.",
					{ .Min = -MaxJointMotorTarget, .Max = MaxJointMotorTarget, .Unit = "deg/s" })
				.Field("MotorMaxTorque", &SwingTwistJointComponent::MotorMaxTorque, "The most torque each motor applies, in newton metres.",
					{ .Min = 0.0, .Max = MaxJointMotorForce, .Unit = "N m" })
				.Field("MotorFrequency", &SwingTwistJointComponent::MotorFrequency, MotorFrequencyDescription, { .Min = MinJointMotorFrequency, .Max = MaxJointSpring, .Unit = "Hz" })
				.Field("MotorDamping", &SwingTwistJointComponent::MotorDamping, MotorDampingDescription, { .Min = 0.0, .Max = MaxJointSpring });
			AddCommonJointFields(swingTwist, true, true);

			auto cone = RegisterComponent<ConeJointComponent>(registry, "ConeJoint",
				"A ball and socket whose axis stays within a cone of where the other body holds it, twisting freely, like a pendulum in a cone or "
				"a lamp on a chain.");
			ExcludesOtherJoints(cone.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("ConnectedBody", &ConeJointComponent::ConnectedBody, ConnectedBodyDescription)
				.Field("Anchor", &ConeJointComponent::Anchor, "The ball's centre in this entity's space, in metres (its scale applies).",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("Axis", &ConeJointComponent::Axis, "The cone's axis in this entity's space. Normalized when used; a zero axis makes the joint invalid.")
				.Field("HalfConeAngle", &ConeJointComponent::HalfConeAngle, "The most the axis swings from where the other body holds it, in degrees.",
					{ .Min = 0.0, .Max = 180.0, .Unit = "deg" });
			AddCommonJointFields(cone, true, true);

			auto sixDof = RegisterComponent<SixDofJointComponent>(registry, "SixDofJoint",
				"Joins the body with each of its three translations and three rotations free, limited or fixed, each with its own motor, like a "
				"drawer, a crane's trolley or a shock absorber. Its axes are the entity's X (the twist axis), Y and Z.");
			ExcludesOtherJoints(sixDof.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("ConnectedBody", &SixDofJointComponent::ConnectedBody, ConnectedBodyDescription)
				.Field("Anchor", &SixDofJointComponent::Anchor, "The joint's point in this entity's space, in metres (its scale applies).",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("SwingType", &SixDofJointComponent::SwingType, "How the Y and Z rotation limits combine: an elliptic Cone (symmetric) or a Pyramid.")
				.Field("TranslationX", &SixDofJointComponent::TranslationX, "Translation along the entity's X axis.")
				.Field("TranslationY", &SixDofJointComponent::TranslationY, "Translation along the entity's Y axis.")
				.Field("TranslationZ", &SixDofJointComponent::TranslationZ, "Translation along the entity's Z axis.")
				.Field("RotationX", &SixDofJointComponent::RotationX, "Rotation about the entity's X axis (the twist).")
				.Field("RotationY", &SixDofJointComponent::RotationY, "Rotation about the entity's Y axis.")
				.Field("RotationZ", &SixDofJointComponent::RotationZ, "Rotation about the entity's Z axis.")
				.Field("MotorMaxForce", &SixDofJointComponent::MotorMaxForce, "The most force each translation motor applies, in newtons.",
					{ .Min = 0.0, .Max = MaxJointMotorForce, .Unit = "N" })
				.Field("MotorMaxTorque", &SixDofJointComponent::MotorMaxTorque, "The most torque each rotation motor applies, in newton metres.",
					{ .Min = 0.0, .Max = MaxJointMotorForce, .Unit = "N m" })
				.Field("MotorFrequency", &SixDofJointComponent::MotorFrequency, MotorFrequencyDescription, { .Min = MinJointMotorFrequency, .Max = MaxJointSpring, .Unit = "Hz" })
				.Field("MotorDamping", &SixDofJointComponent::MotorDamping, MotorDampingDescription, { .Min = 0.0, .Max = MaxJointSpring });
			AddCommonJointFields(sixDof, true, true);

			auto path = RegisterComponent<PathJointComponent>(registry, "PathJoint",
				"Makes a point of the body ride a Hermite path held by another body or the world, like a mine cart on its track; the path is fixed "
				"where it stands when the joint is first made, and the body attaches at the path point nearest its anchor.");
			ExcludesOtherJoints(path.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("ConnectedBody", &PathJointComponent::ConnectedBody,
					"The entity whose body holds the path: the body of the RigidBody at or above it, else the static body its colliders belong to; null "
					"fixes the path in the world.")
				.Field("Anchor", &PathJointComponent::Anchor,
					"The point of this body that rides the path, in this entity's space, in metres (its scale applies). The motor's spring forms from "
					"the body's effective mass at this point, its rotation included, so an anchor far from the centre of a light body softens a "
					"Position motor a lot: keep it near the centre.",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("Points", &PathJointComponent::Points,
					"The path's points in this entity's space: at least 2, consecutive ones (and a looping path's ends) at least 1 mm apart, every "
					"tangent nonzero and every normal across its tangent.")
				.Field("Looping", &PathJointComponent::Looping, "Whether the path closes from its last point back to its first.")
				.Field("Rotation", &PathJointComponent::Rotation, "What the joint does with the body's rotation.")
				.Field("MaxFrictionForce", &PathJointComponent::MaxFrictionForce, "The friction force, in newtons, that resists riding the path while the motor is Off.",
					{ .Min = 0.0, .Unit = "N" })
				.Field("Motor", &PathJointComponent::Motor, MotorDescription)
				.Field("MotorDirection", &PathJointComponent::MotorDirection, MotorDirectionDescription)
				.Field("MotorTargetVelocity", &PathJointComponent::MotorTargetVelocity, "The speed a Velocity motor drives along the path, in metres per second.",
					{ .Min = -MaxJointMotorTarget, .Max = MaxJointMotorTarget, .Unit = "m/s" })
				.Field("MotorTargetPosition", &PathJointComponent::MotorTargetPosition,
					"The place a Position motor drives to, in metres along the path from its first point; wrapped by a looping path's length, clamped "
					"to another's.",
					{ .Min = -MaxJointMotorTarget, .Max = MaxJointMotorTarget, .Unit = "m" })
				.Field("MotorMaxForce", &PathJointComponent::MotorMaxForce, "The most force the motor applies, in newtons.",
					{ .Min = 0.0, .Max = MaxJointMotorForce, .Unit = "N" })
				.Field("MotorFrequency", &PathJointComponent::MotorFrequency, MotorFrequencyDescription, { .Min = MinJointMotorFrequency, .Max = MaxJointSpring, .Unit = "Hz" })
				.Field("MotorDamping", &PathJointComponent::MotorDamping, MotorDampingDescription, { .Min = 0.0, .Max = MaxJointSpring });
			AddCommonJointFields(path, true, true);

			auto pulley = RegisterComponent<PulleyJointComponent>(registry, "PulleyJoint",
				"Hangs the body and another one on one rope over two fixed points, like a funicular's car and its counterweight or a block and "
				"tackle: the connected side's segment plus Ratio times this body's stays within MinLength and MaxLength.");
			ExcludesOtherJoints(pulley.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("ConnectedBody", &PulleyJointComponent::ConnectedBody, ConnectedBodyDescription)
				.Field("Anchor", &PulleyJointComponent::Anchor, "Where the rope holds this body, in this entity's space, in metres (its scale applies).",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("ConnectedAnchor", &PulleyJointComponent::ConnectedAnchor,
					"Where the rope holds the other body, in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null.",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("FixedPoint", &PulleyJointComponent::FixedPoint,
					"The fixed point this body's segment runs to, in this entity's space, in metres; fixed in the world where it stands when the joint is "
					"first made.",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("ConnectedFixedPoint", &PulleyJointComponent::ConnectedFixedPoint,
					"The fixed point the other body's segment runs to, in this entity's space, in metres; fixed in the world where it stands when the "
					"joint is first made.",
					{ .Min = -MaxJointCoordinate, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("Ratio", &PulleyJointComponent::Ratio, "How many times this body's segment counts in the length: 2 for a block and tackle on this side.",
					{ .Min = MinJointRatio, .Max = MaxJointRatio })
				.Field("MinLength", &PulleyJointComponent::MinLength,
					"The shortest the rope's length gets, in metres; above a MaxLength that is not -1 the joint is invalid.", { .Min = 0.0, .Max = MaxJointCoordinate, .Unit = "m" })
				.Field("MaxLength", &PulleyJointComponent::MaxLength, "The longest the rope's length gets, in metres; -1 is its length when the joint is first made.",
					{ .Min = -1.0, .Max = MaxJointCoordinate, .Unit = "m" });
			AddCommonJointFields(pulley, true, false);

			auto gear = RegisterComponent<GearJointComponent>(registry, "GearJoint",
				"Couples two HingeJoints so the first turns Ratio times as far as the second, carrying torque both ways, like two meshing gears: a "
				"jammed gear stops the train and a crank feels its load. Put it on its own entity, usually a child of the mechanism.");
			ExcludesOtherJoints(gear.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("Hinge", &GearJointComponent::Hinge, "The entity of this gear's HingeJoint.")
				.Field("ConnectedHinge", &GearJointComponent::ConnectedHinge, "The entity of the other gear's HingeJoint, on another body.")
				.Field("Ratio", &GearJointComponent::Ratio,
					"Hinge's turns per turn of ConnectedHinge, each about its own hinge's Axis: negative when they turn opposite ways (two meshing "
					"gears: -teethConnected / teethThis).",
					{ .Min = -MaxJointRatio, .Max = MaxJointRatio, .MinMagnitude = MinJointRatio });
			AddCommonJointFields(gear, false, true);

			auto rack = RegisterComponent<RackAndPinionJointComponent>(registry, "RackAndPinionJoint",
				"Couples a HingeJoint (the pinion) to a SliderJoint (the rack) so the rack travels MetresPerTurn for each turn of the pinion, carrying "
				"force both ways, like a sluice gate's hand wheel or a funicular's drum and car. Put it on its own entity, usually a child of the "
				"mechanism.");
			ExcludesOtherJoints(rack.Category("Joints").Version(1).Requires<TransformComponent>())
				.Field("Hinge", &RackAndPinionJointComponent::Hinge, "The entity of the pinion's HingeJoint.")
				.Field("Slider", &RackAndPinionJointComponent::Slider, "The entity of the rack's SliderJoint, on another body.")
				.Field("MetresPerTurn", &RackAndPinionJointComponent::MetresPerTurn,
					"The rack's travel along its slider's Axis, in metres, for each turn of the pinion about its hinge's Axis: 2 pi R for a drum of "
					"radius R; negative turns it the other way.",
					{ .Min = -MaxJointRatio, .Max = MaxJointRatio, .MinMagnitude = static_cast<double>(MinPhysicsRackMetresPerTurn), .Unit = "m" });
			AddCommonJointFields(rack, true, false);
		}

	}

	void RegisterJointsComponents(TypeRegistry& registry)
	{
		registry.Enum<JointMotorMode>("JointMotorMode",
					"What a joint's motor does: a HingeJoint's, SliderJoint's or PathJoint's, a SwingTwistJoint's swing and twist motors, and each "
					"SixDofJoint axis's.")
			.Entry(JointMotorMode::Off, "Off", "No drive: the joint moves freely, against its friction (MaxFrictionTorque or MaxFrictionForce).")
			.Entry(JointMotorMode::Velocity, "Velocity", "Drives the joint at its target velocity, with at most its motor's torque or force.")
			.Entry(JointMotorMode::Position, "Position",
				"Drives the joint to its target angle, position or rotation through a spring of MotorFrequency and MotorDamping, with at most "
				"its motor's torque or force.");

		registry.Enum<PhysicsJointType>("JointType", "Which joint component a joint is (physics.jointInfo's type).")
			.Entry(PhysicsJointType::Hinge, "Hinge", "A HingeJoint: the body turns about an axis.")
			.Entry(PhysicsJointType::Slider, "Slider", "A SliderJoint: the body moves along an axis.")
			.Entry(PhysicsJointType::Distance, "Distance", "A DistanceJoint: the distance between two points stays within limits.")
			.Entry(PhysicsJointType::Fixed, "Fixed", "A FixedJoint: the two bodies move as one.")
			.Entry(PhysicsJointType::Point, "Point", "A PointJoint: a ball and socket, every rotation free.")
			.Entry(PhysicsJointType::SwingTwist, "SwingTwist", "A SwingTwistJoint: a ball and socket whose swing and twist are limited and motorized.")
			.Entry(PhysicsJointType::Cone, "Cone", "A ConeJoint: a ball and socket whose axis stays within a cone.")
			.Entry(PhysicsJointType::SixDof, "SixDof", "A SixDofJoint: each translation and rotation free, limited or fixed.")
			.Entry(PhysicsJointType::Path, "Path", "A PathJoint: the body rides a path.")
			.Entry(PhysicsJointType::Pulley, "Pulley", "A PulleyJoint: two bodies on one rope over two fixed points.")
			.Entry(PhysicsJointType::Gear, "Gear", "A GearJoint: two hinges turning at a ratio.")
			.Entry(PhysicsJointType::RackAndPinion, "RackAndPinion", "A RackAndPinionJoint: a hinge's turns moving a slider.");

		// M69's enums.
		registry.Enum<JointMotorDirection>("JointMotorDirection", "Which way a joint's motor may push.")
			.Entry(JointMotorDirection::Both, "Both", "The motor pushes either way.")
			.Entry(JointMotorDirection::Positive, "Positive", "The motor only pushes the positive way, and lets the joint go the other.")
			.Entry(JointMotorDirection::Negative, "Negative", "The motor only pushes the negative way, and lets the joint go the other.");
		registry.Enum<JointSwingType>("JointSwingType", "How a SwingTwistJoint or SixDofJoint limits its swing.")
			.Entry(JointSwingType::Cone, "Cone", "Within an elliptic cone of the two half angles (symmetric about Y and Z).")
			.Entry(JointSwingType::Pyramid, "Pyramid", "Each swing angle, about Y and about Z, within its own limits.");
		registry.Enum<SixDofAxisMode>("SixDofAxisMode", "What one axis of a SixDofJoint allows.")
			.Entry(SixDofAxisMode::Free, "Free", "The axis moves freely.")
			.Entry(SixDofAxisMode::Limited, "Limited", "The axis moves between its lower and upper limit.")
			.Entry(SixDofAxisMode::Fixed, "Fixed", "The axis does not move.");
		registry.Enum<PathJointRotation>("PathJointRotation", "What a PathJoint does with its body's rotation.")
			.Entry(PathJointRotation::Free, "Free", "Every rotation is free.")
			.Entry(PathJointRotation::AroundTangent, "AroundTangent", "The body turns only about the path's tangent.")
			.Entry(PathJointRotation::AroundNormal, "AroundNormal", "The body turns only about the path's normal.")
			.Entry(PathJointRotation::AroundBinormal, "AroundBinormal", "The body turns only about the path's binormal.")
			.Entry(PathJointRotation::ToPath, "ToPath", "The body keeps its rotation relative to the path's frame where it rides, as a cart on a track.")
			.Entry(PathJointRotation::Fixed, "Fixed", "The body keeps its rotation relative to ConnectedBody.");

		Utils::ExcludesOtherJoints(RegisterComponent<HingeJointComponent>(registry, "HingeJoint",
									   "Joins the body of the RigidBody at or above the entity to another body or the world so it only turns about an axis, like a "
									   "door or a trap door, with optional limits, motor and breaking.")
									   .Category("Joints")
									   .Version(1)
									   .Requires<TransformComponent>())
			.Field("ConnectedBody", &HingeJointComponent::ConnectedBody, Utils::ConnectedBodyDescription)
			.Field("Anchor", &HingeJointComponent::Anchor, "The hinge's pivot in this entity's space, in metres (its scale applies).",
				{ .Min = -Utils::MaxJointCoordinate, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("Axis", &HingeJointComponent::Axis,
				"The axis the body turns about, in this entity's space; positive angles turn it by the right-hand rule. Normalized when used; a "
				"zero axis makes the joint invalid.")
			.Field("UseLimits", &HingeJointComponent::UseLimits, "Whether the angle stays between LowerAngle and UpperAngle.")
			.Field("LowerAngle", &HingeJointComponent::LowerAngle, "The smallest angle, in degrees from the authored pose, while UseLimits holds.",
				{ .Min = -180.0, .Max = 0.0, .Unit = "deg" })
			.Field("UpperAngle", &HingeJointComponent::UpperAngle,
				"The largest angle, in degrees from the authored pose, while UseLimits holds; equal limits without a LimitFrequency make the "
				"joint invalid (use a FixedJoint).",
				{ .Min = 0.0, .Max = 180.0, .Unit = "deg" })
			.Field("MaxFrictionTorque", &HingeJointComponent::MaxFrictionTorque,
				"The friction torque, in newton metres, that resists turning while the motor is Off.", { .Min = 0.0, .Unit = "N m" })
			.Field("Motor", &HingeJointComponent::Motor, Utils::MotorDescription)
			.Field("MotorTargetVelocity", &HingeJointComponent::MotorTargetVelocity, "The angular velocity a Velocity motor drives to, in degrees per second.",
				{ .Min = -Utils::MaxJointMotorTarget, .Max = Utils::MaxJointMotorTarget, .Unit = "deg/s" })
			.Field("MotorTargetAngle", &HingeJointComponent::MotorTargetAngle,
				"The angle a Position motor drives to, in degrees from the authored pose; clamped to the limits while UseLimits holds.",
				{ .Min = -180.0, .Max = 180.0, .Unit = "deg" })
			.Field("MotorMaxTorque", &HingeJointComponent::MotorMaxTorque, "The most torque the motor applies, in newton metres.",
				{ .Min = 0.0, .Max = Utils::MaxJointMotorForce, .Unit = "N m" })
			.Field("MotorFrequency", &HingeJointComponent::MotorFrequency, Utils::MotorFrequencyDescription,
				{ .Min = Utils::MinJointMotorFrequency, .Max = Utils::MaxJointSpring, .Unit = "Hz" })
			.Field("MotorDamping", &HingeJointComponent::MotorDamping, Utils::MotorDampingDescription, { .Min = 0.0, .Max = Utils::MaxJointSpring })
			.Field("CollideConnected", &HingeJointComponent::CollideConnected, Utils::CollideConnectedDescription)
			.Field("BreakForce", &HingeJointComponent::BreakForce, Utils::BreakForceDescription, { .Min = 0.0, .Unit = "N" })
			.Field("BreakTorque", &HingeJointComponent::BreakTorque, Utils::BreakTorqueDescription, { .Min = 0.0, .Unit = "N m" })
			.Field("Broken", &HingeJointComponent::Broken, Utils::BrokenDescription)
			.Field("LimitFrequency", &HingeJointComponent::LimitFrequency, Utils::LimitFrequencyDescription, { .Min = 0.0, .Max = Utils::MaxJointSpring, .Unit = "Hz" })
			.Field("LimitDamping", &HingeJointComponent::LimitDamping, Utils::LimitDampingDescription, { .Min = 0.0, .Max = Utils::MaxJointSpring })
			.Field("MotorDirection", &HingeJointComponent::MotorDirection, Utils::MotorDirectionDescription)
			.Field("VelocitySteps", &HingeJointComponent::VelocitySteps, Utils::VelocityStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps })
			.Field("PositionSteps", &HingeJointComponent::PositionSteps, Utils::PositionStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps });

		Utils::ExcludesOtherJoints(RegisterComponent<SliderJointComponent>(registry, "SliderJoint",
									   "Joins the body of the RigidBody at or above the entity to another body or the world so it only moves along an axis without "
									   "turning, like a piston or a rail, with optional limits, motor and breaking.")
									   .Category("Joints")
									   .Version(1)
									   .Requires<TransformComponent>())
			.Field("ConnectedBody", &SliderJointComponent::ConnectedBody, Utils::ConnectedBodyDescription)
			.Field("Anchor", &SliderJointComponent::Anchor, Utils::AnchorDescription,
				{ .Min = -Utils::MaxJointCoordinate, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("Axis", &SliderJointComponent::Axis,
				"The axis the body moves along, in this entity's space; positive positions move it along the axis. Normalized when used; a "
				"zero axis makes the joint invalid.")
			.Field("UseLimits", &SliderJointComponent::UseLimits, "Whether the position stays between LowerLimit and UpperLimit.")
			.Field("LowerLimit", &SliderJointComponent::LowerLimit, "The smallest position, in metres from the authored pose, while UseLimits holds.",
				{ .Min = -Utils::MaxJointCoordinate, .Max = 0.0, .Unit = "m" })
			.Field("UpperLimit", &SliderJointComponent::UpperLimit,
				"The largest position, in metres from the authored pose, while UseLimits holds; equal limits without a LimitFrequency make the "
				"joint invalid (use a FixedJoint).",
				{ .Min = 0.0, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("MaxFrictionForce", &SliderJointComponent::MaxFrictionForce, "The friction force, in newtons, that resists sliding while the motor is Off.",
				{ .Min = 0.0, .Unit = "N" })
			.Field("Motor", &SliderJointComponent::Motor, Utils::MotorDescription)
			.Field("MotorTargetVelocity", &SliderJointComponent::MotorTargetVelocity, "The velocity a Velocity motor drives to, in metres per second.",
				{ .Min = -Utils::MaxJointMotorTarget, .Max = Utils::MaxJointMotorTarget, .Unit = "m/s" })
			.Field("MotorTargetPosition", &SliderJointComponent::MotorTargetPosition,
				"The position a Position motor drives to, in metres from the authored pose; clamped to the limits while UseLimits holds.",
				{ .Min = -Utils::MaxJointMotorTarget, .Max = Utils::MaxJointMotorTarget, .Unit = "m" })
			.Field("MotorMaxForce", &SliderJointComponent::MotorMaxForce, "The most force the motor applies, in newtons.",
				{ .Min = 0.0, .Max = Utils::MaxJointMotorForce, .Unit = "N" })
			.Field("MotorFrequency", &SliderJointComponent::MotorFrequency, Utils::MotorFrequencyDescription,
				{ .Min = Utils::MinJointMotorFrequency, .Max = Utils::MaxJointSpring, .Unit = "Hz" })
			.Field("MotorDamping", &SliderJointComponent::MotorDamping, Utils::MotorDampingDescription, { .Min = 0.0, .Max = Utils::MaxJointSpring })
			.Field("CollideConnected", &SliderJointComponent::CollideConnected, Utils::CollideConnectedDescription)
			.Field("BreakForce", &SliderJointComponent::BreakForce, Utils::BreakForceDescription, { .Min = 0.0, .Unit = "N" })
			.Field("BreakTorque", &SliderJointComponent::BreakTorque, Utils::BreakTorqueDescription, { .Min = 0.0, .Unit = "N m" })
			.Field("Broken", &SliderJointComponent::Broken, Utils::BrokenDescription)
			.Field("LimitFrequency", &SliderJointComponent::LimitFrequency, Utils::LimitFrequencyDescription, { .Min = 0.0, .Max = Utils::MaxJointSpring, .Unit = "Hz" })
			.Field("LimitDamping", &SliderJointComponent::LimitDamping, Utils::LimitDampingDescription, { .Min = 0.0, .Max = Utils::MaxJointSpring })
			.Field("MotorDirection", &SliderJointComponent::MotorDirection, Utils::MotorDirectionDescription)
			.Field("VelocitySteps", &SliderJointComponent::VelocitySteps, Utils::VelocityStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps })
			.Field("PositionSteps", &SliderJointComponent::PositionSteps, Utils::PositionStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps });

		Utils::ExcludesOtherJoints(RegisterComponent<DistanceJointComponent>(registry, "DistanceJoint",
									   "Keeps a point of the body of the RigidBody at or above the entity between a minimum and a maximum distance from a point of "
									   "another body or of the world, like a rope, a chain link or a rod, with an optional spring and breaking.")
									   .Category("Joints")
									   .Version(1)
									   .Requires<TransformComponent>())
			.Field("ConnectedBody", &DistanceJointComponent::ConnectedBody, Utils::ConnectedBodyDescription)
			.Field("Anchor", &DistanceJointComponent::Anchor, Utils::AnchorDescription,
				{ .Min = -Utils::MaxJointCoordinate, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("ConnectedAnchor", &DistanceJointComponent::ConnectedAnchor,
				"The other end's point in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null.",
				{ .Min = -Utils::MaxJointCoordinate, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("MinDistance", &DistanceJointComponent::MinDistance,
				"The shortest the distance between the anchors gets, in metres; above MaxDistance the joint is invalid.",
				{ .Min = 0.0, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("MaxDistance", &DistanceJointComponent::MaxDistance, "The longest the distance between the anchors gets, in metres.",
				{ .Min = 0.0, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("Frequency", &DistanceJointComponent::Frequency,
				"The frequency of the spring that softens the limits, in hertz: 0 is rigid, low values stretch like an elastic rope.",
				{ .Min = 0.0, .Max = Utils::MaxJointSpring, .Unit = "Hz" })
			.Field("Damping", &DistanceJointComponent::Damping, "The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped.",
				{ .Min = 0.0, .Max = Utils::MaxJointSpring })
			.Field("CollideConnected", &DistanceJointComponent::CollideConnected, Utils::CollideConnectedDescription)
			.Field("BreakForce", &DistanceJointComponent::BreakForce, Utils::BreakForceDescription, { .Min = 0.0, .Unit = "N" })
			.Field("Broken", &DistanceJointComponent::Broken, Utils::BrokenDescription)
			.Field("VelocitySteps", &DistanceJointComponent::VelocitySteps, Utils::VelocityStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps })
			.Field("PositionSteps", &DistanceJointComponent::PositionSteps, Utils::PositionStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps });

		Utils::ExcludesOtherJoints(RegisterComponent<FixedJointComponent>(registry, "FixedJoint",
									   "Welds the body of the RigidBody at or above the entity to another body or the world in the pose they have when it is first "
									   "made, a weld that may break.")
									   .Category("Joints")
									   .Version(1)
									   .Requires<TransformComponent>())
			.Field("ConnectedBody", &FixedJointComponent::ConnectedBody, Utils::ConnectedBodyDescription)
			.Field("Anchor", &FixedJointComponent::Anchor, "The weld's point in this entity's space, in metres (its scale applies).",
				{ .Min = -Utils::MaxJointCoordinate, .Max = Utils::MaxJointCoordinate, .Unit = "m" })
			.Field("CollideConnected", &FixedJointComponent::CollideConnected, Utils::CollideConnectedDescription)
			.Field("BreakForce", &FixedJointComponent::BreakForce, Utils::BreakForceDescription, { .Min = 0.0, .Unit = "N" })
			.Field("BreakTorque", &FixedJointComponent::BreakTorque, Utils::BreakTorqueDescription, { .Min = 0.0, .Unit = "N m" })
			.Field("Broken", &FixedJointComponent::Broken, Utils::BrokenDescription)
			.Field("VelocitySteps", &FixedJointComponent::VelocitySteps, Utils::VelocityStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps })
			.Field("PositionSteps", &FixedJointComponent::PositionSteps, Utils::PositionStepsDescription, { .Min = 0.0, .Max = Utils::MaxJointSolverSteps });

		Utils::RegisterJointsII(registry);
	}

}
