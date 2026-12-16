#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Physics/PhysicsTypes.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <numbers>
#include <optional>
#include <vector>

// The vocabulary of the physics world's joints (M37, Docs/Decisions/0054-m37-joints.md decision 2; Architecture §9.10):
// Jolt's hinge, slider, distance and fixed constraints between two bodies of a PhysicsWorld, or a body and the world, in
// engine types. PhysicsWorld's joint section (PhysicsWorld.h) creates, changes, measures and destroys them; Scene/PhysicsSystem
// makes them from the HingeJoint, SliderJoint, DistanceJoint and FixedJoint components. Plain value types;
// thread-compatible.
//
// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3B) appends Jolt's point, swing-twist, cone, six-DOF, path and pulley
// constraints, and the engine's own couplings: a gear between two hinges and a rack and pinion between a hinge and a slider
// (Physics/Private/PhysicsJointCoupling.h), which count each hinge's whole turns exactly. Each new member says which types
// read it. Joint tuning (every type): per-joint solver steps, soft hinge and slider limits, one-way motors.
//
// Units are Jolt's: radians, metres, newtons and newton metres. Frames are given in each body's own space, relative to the
// body's origin (its PhysicsPose, not its centre of mass), so they survive a body's shape change; the world's frame is
// world space.

namespace Engine {

	// One joint of a PhysicsWorld: a value the world hands out in creation order, never reused while the world lives, so a
	// handle of a destroyed joint never names another one. The default handle is invalid.
	class JointHandle
	{
	public:
		static constexpr uint32_t InvalidValue = 0;

		constexpr JointHandle() = default;
		explicit constexpr JointHandle(uint32_t value)
			: m_Value(value)
		{
		}

		[[nodiscard]] constexpr uint32_t GetValue() const { return m_Value; }
		[[nodiscard]] constexpr bool IsValid() const { return m_Value != InvalidValue; }

		constexpr auto operator<=>(const JointHandle&) const = default;
	private:
		uint32_t m_Value = InvalidValue;
	};

	// Which Jolt constraint a joint is. Registry enum "JointType" (physics.jointInfo's type, Scene/Registration/
	// JointsRegistration.cpp).
	enum class PhysicsJointType : uint8_t
	{
		Hinge,    // one rotation about an axis (JPH::HingeConstraint)
		Slider,   // one translation along an axis (JPH::SliderConstraint)
		Distance, // the distance between two points within limits (JPH::DistanceConstraint)
		Fixed,    // no relative motion (JPH::FixedConstraint)
		// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3B), appended so no value moves:
		Point,        // the two points held together, every rotation free: a ball and socket (JPH::PointConstraint)
		SwingTwist,   // a ball and socket whose swing and twist are limited and motorized (JPH::SwingTwistConstraint)
		Cone,         // a ball and socket whose axis stays within a cone (JPH::ConeConstraint)
		SixDof,       // each of the three translations and three rotations free, limited or fixed (JPH::SixDOFConstraint)
		Path,         // Body's point rides a Hermite path held by ConnectedBody (JPH::PathConstraint)
		Pulley,       // two bodies hanging from two fixed points on one rope (JPH::PulleyConstraint)
		Gear,         // the engine's coupling of two hinges' angles at a ratio (Physics/Private/PhysicsJointCoupling.h)
		RackAndPinion // the engine's coupling of a hinge's angle and a slider's position (the same coupling)
	};

	// A hinge's or slider's motor (Jolt's EMotorState without PositionAndVelocity). M69: also a path's, a swing-twist's
	// swing and twist motors and each six-DOF axis's.
	enum class PhysicsJointMotor : uint8_t
	{
		Off,      // no drive; MaxFriction resists the motion instead
		Velocity, // drives to MotorTargetVelocity with at most MotorMaxForce
		Position  // drives to MotorTargetPosition through a spring of MotorFrequency and MotorDamping, with at most MotorMaxForce
	};

	// M69: which way a motor may push (registry enum "JointMotorDirection"): Jolt's motor force or torque limits
	// (MotorSettings::SetForceLimits, SetTorqueLimits), so a one-way motor drives its joint one way and lets it go the other.
	enum class PhysicsJointMotorDirection : uint8_t
	{
		Both,     // [-max, max]: M37's motor
		Positive, // [0, max]: it only pushes the positive way
		Negative  // [-max, 0]: it only pushes the negative way
	};

	// M69: how a swing-twist or six-DOF joint limits its swing (Jolt's ESwingType; registry enum "JointSwingType").
	enum class PhysicsJointSwingType : uint8_t
	{
		Cone,   // an elliptic cone of the two half angles (symmetric limits about Y and Z)
		Pyramid // each of the two swing angles within its own limits
	};

	// M69: what a six-DOF axis allows (registry enum "SixDofAxisMode").
	enum class PhysicsJointAxisMode : uint8_t
	{
		Free,    // no limit
		Limited, // within its lower and upper limit
		Fixed    // no motion
	};

	// M69: what a path joint does with its body's rotation (Jolt's EPathRotationConstraintType; registry enum
	// "PathJointRotation").
	enum class PhysicsJointPathRotation : uint8_t
	{
		Free,           // every rotation free
		AroundTangent,  // it turns only about the path's tangent
		AroundNormal,   // it turns only about the path's normal
		AroundBinormal, // it turns only about the path's binormal
		ToPath,         // it keeps its rotation relative to the path's frame where it rides
		Fixed           // it keeps its rotation relative to ConnectedBody
	};

	// A frame on one side of a joint, in that side's body space relative to the body origin (world space for the world):
	// a point and two perpendicular unit axes. Axis is the hinge's or slider's axis (a fixed joint's X axis); Normal is
	// perpendicular to it and fixes the hinge's angle 0 (a fixed joint's Y axis). A distance joint reads Point alone. M69: a
	// swing-twist's and a six-DOF's Axis and Normal are their X (twist) and Y axes, the frame's Z Axis x Normal, and their
	// limits, motor targets and readings are about those axes (a swing-twist gives Jolt Axis x Normal as its plane axis, so
	// Jolt's constraint space is the frame); a cone's Axis is its twist axis; point, path and pulley joints read Point alone;
	// a coupling reads no frame.
	struct PhysicsJointFrame
	{
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Axis = glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);

		bool operator==(const PhysicsJointFrame&) const = default;
	};

	// M69: a swing-twist joint's own settings (PhysicsJointSettings::SwingTwist). Angles in radians: each half angle in
	// [0, pi], the twist limits in [-pi, pi] with TwistMinAngle <= TwistMaxAngle. The swing and twist motors share
	// PhysicsJointSettings' MotorMaxForce (a torque), MotorFrequency and MotorDamping; MaxFriction is the friction torque.
	struct PhysicsJointSwingTwistSettings
	{
		PhysicsJointSwingType SwingType = PhysicsJointSwingType::Cone;
		// The most the twist axis swings about the frame's Z axis (Frame.Axis x Frame.Normal) and about its Y axis (Frame.Normal).
		float NormalHalfConeAngle = std::numbers::pi_v<float> / 4.0f;
		float PlaneHalfConeAngle = std::numbers::pi_v<float> / 4.0f;
		float TwistMinAngle = -std::numbers::pi_v<float> / 4.0f;
		float TwistMaxAngle = std::numbers::pi_v<float> / 4.0f;
		PhysicsJointMotor SwingMotor = PhysicsJointMotor::Off;
		PhysicsJointMotor TwistMotor = PhysicsJointMotor::Off;
		// The Position motors' target: Body's frame's rotation relative to ConnectedBody's (normalized when used; a zero one
		// is the identity). The Velocity motors' target in rad/s about the frame's X, Y and Z axes, each at most
		// MaxPhysicsJointMotorTarget in magnitude.
		glm::quat MotorTargetRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		glm::vec3 MotorTargetAngularVelocity = glm::vec3(0.0f);

		bool operator==(const PhysicsJointSwingTwistSettings&) const = default;
	};

	// M69: a cone joint's own settings: the half angle in radians, in [0, pi], within which Body's axis stays of ConnectedBody's.
	struct PhysicsJointConeSettings
	{
		float HalfConeAngle = std::numbers::pi_v<float> / 4.0f;

		bool operator==(const PhysicsJointConeSettings&) const = default;
	};

	// M69: one axis of a six-DOF joint, along or about the frame's X, Y or Z axis. A Limited axis holds Lower <= Upper
	// (metres, or radians within [-pi, pi]; Jolt's Cone swing type makes the Y and Z rotation limits symmetric, from Upper);
	// a translation axis's limits give by a spring of LimitFrequency (Hz, 0 rigid) and LimitDamping, each in
	// [0, MaxPhysicsJointSpring] (Jolt springs no rotation limit, so a rotation axis ignores them). MaxFriction (N or N m,
	// >= 0) resists the motion while the motor is Off. The motor drives to MotorTargetVelocity (m/s or rad/s) or
	// MotorTargetPosition (m or rad), each at most MaxPhysicsJointMotorTarget in magnitude, pushing as MotorDirection allows.
	struct PhysicsJointSixDofAxis
	{
		PhysicsJointAxisMode Mode = PhysicsJointAxisMode::Free;
		float Lower = 0.0f;
		float Upper = 0.0f;
		float LimitFrequency = 0.0f;
		float LimitDamping = 0.0f;
		float MaxFriction = 0.0f;
		PhysicsJointMotor Motor = PhysicsJointMotor::Off;
		PhysicsJointMotorDirection MotorDirection = PhysicsJointMotorDirection::Both;
		float MotorTargetVelocity = 0.0f;
		float MotorTargetPosition = 0.0f;

		bool operator==(const PhysicsJointSixDofAxis&) const = default;
	};

	// M69: a six-DOF joint's own settings. Axes: translation X, Y, Z, then rotation X, Y, Z, in the frames' space (X the twist
	// axis). The translation motors push with at most PhysicsJointSettings::MotorMaxForce (N) and the rotation motors with at
	// most MotorMaxTorque (N m), in [0, MaxPhysicsJointMotorForce]; both share MotorFrequency and MotorDamping. The rotation
	// axes' Position targets compose one target orientation, Rot(Y) Rot(Z) Rot(X) (the twist about X first, then the swing),
	// with Jolt's trigonometry.
	struct PhysicsJointSixDofSettings
	{
		PhysicsJointSwingType SwingType = PhysicsJointSwingType::Cone;
		std::array<PhysicsJointSixDofAxis, 6> Axes{};
		float MotorMaxTorque = 1000.0f;

		bool operator==(const PhysicsJointSixDofSettings&) const = default;
	};

	// M69: a path joint's own settings. Its motor is PhysicsJointSettings' (Motor, MotorTargetVelocity in m/s along the path,
	// MotorTargetPosition in metres along the path from its first point, MotorMaxForce, MotorFrequency, MotorDamping and
	// MotorDirection) and MaxFriction its friction force. A target position is clamped to a non-looping path's length and
	// wrapped by a looping path's.
	struct PhysicsJointPathSettings
	{
		PhysicsJointPathRotation Rotation = PhysicsJointPathRotation::Free;

		bool operator==(const PhysicsJointPathSettings&) const = default;
	};

	// M69: a pulley's own settings: its length is ConnectedBody's segment (from ConnectedFrame.Point to the connected fixed
	// point) plus Ratio times Body's segment (from Frame.Point to Body's fixed point), held within [MinLength, MaxLength].
	// Ratio in [MinPhysicsJointRatio, MaxPhysicsJointRatio]; 0 <= MinLength <= MaxLength (metres, at most
	// MaxPhysicsCoordinate), MaxLength -1 meaning the length when the joint is created (Jolt's convention).
	struct PhysicsJointPulleySettings
	{
		float Ratio = 1.0f;
		float MinLength = 0.0f;
		float MaxLength = -1.0f;

		bool operator==(const PhysicsJointPulleySettings&) const = default;
	};

	// M69: a coupling's own settings. Gear: Ratio is the first hinge's turn per turn of the second (each about its own axis,
	// negative when they turn opposite ways); rack and pinion: Ratio is the slider's travel in metres along its axis per turn of
	// the hinge. Its magnitude in [MinPhysicsJointRatio, MaxPhysicsJointRatio] (a rack's at least MinPhysicsRackMetresPerTurn).
	struct PhysicsJointCouplingSettings
	{
		float Ratio = -1.0f;

		bool operator==(const PhysicsJointCouplingSettings&) const = default;
	};

	// What a joint does besides joining its frames, changeable in place (PhysicsWorld::SetJointSettings). Each member says
	// which types read it; the others ignore it. Every float finite.
	struct PhysicsJointSettings
	{
		// Every type: whether the two bodies still collide with each other; false keeps them apart, so no contact and no
		// collision event is ever reported between them while the joint lives. M69: a coupling's two bodies are its first
		// and second joint's bodies (two meshing gears, a pinion and its rack).
		bool CollideConnected = false;
		// Hinge and slider: whether LowerLimit and UpperLimit hold. Hinge limits in radians, LowerLimit in [-pi, 0] and
		// UpperLimit in [0, pi] (values beyond are clamped to Jolt's range); slider limits in metres, LowerLimit <= 0 <=
		// UpperLimit. Equal limits are refused unless LimitFrequency is above 0 (a spring that holds a pose; a FixedJoint is
		// the joint that does not move). Distance: LowerLimit and UpperLimit are the minimum and maximum distance in metres,
		// 0 <= LowerLimit <= UpperLimit, always in force (UseLimits ignored).
		bool UseLimits = false;
		float LowerLimit = 0.0f;
		float UpperLimit = 0.0f;
		// Distance, and (M69) hinge and slider: the spring that softens the limits, Hz (0: rigid) and damping ratio, each in
		// [0, MaxPhysicsJointSpring].
		float LimitFrequency = 0.0f;
		float LimitDamping = 0.0f;
		// Hinge and slider: the friction torque (N m) or force (N) resisting the motion while the motor is Off, >= 0. M69: a
		// swing-twist's friction torque and a path's friction force.
		float MaxFriction = 0.0f;
		// Hinge and slider: the motor. Targets in rad/s or m/s and rad or m, each at most MaxPhysicsJointMotorTarget in
		// magnitude (a position target is clamped to the limits while UseLimits holds, as Jolt clamps it); MotorMaxForce the
		// torque (N m) or force (N) it may apply, in [0, MaxPhysicsJointMotorForce]; the position drive's spring in Hz, in
		// [MinPhysicsJointMotorFrequency, MaxPhysicsJointSpring], and its damping ratio in [0, MaxPhysicsJointSpring]. M69:
		// a path's motor; a swing-twist's and six-DOF's motors read MotorMaxForce, MotorFrequency and MotorDamping.
		PhysicsJointMotor Motor = PhysicsJointMotor::Off;
		float MotorTargetVelocity = 0.0f;
		float MotorTargetPosition = 0.0f;
		float MotorMaxForce = 1000.0f;
		float MotorFrequency = 2.0f;
		float MotorDamping = 1.0f;
		// M69, every type: the joint's solver velocity and position steps (Jolt's step overrides, at most
		// MaxPhysicsJointSolverSteps; 0 is the world's 10 and 2). An island takes the largest of its joints and contacts.
		uint32_t VelocitySteps = 0;
		uint32_t PositionSteps = 0;
		// M69, hinge, slider and path: which way the motor may push.
		PhysicsJointMotorDirection MotorDirection = PhysicsJointMotorDirection::Both;
		// M69: each type's own settings, read only by that type.
		PhysicsJointSwingTwistSettings SwingTwist{};
		PhysicsJointConeSettings Cone{};
		PhysicsJointSixDofSettings SixDof{};
		PhysicsJointPathSettings Path{};
		PhysicsJointPulleySettings Pulley{};
		PhysicsJointCouplingSettings Coupling{};

		bool operator==(const PhysicsJointSettings&) const = default;
	};

	// M69: one point of a path joint's Hermite path (Jolt's PathConstraintPathHermite::Point), in ConnectedBody's space
	// relative to its origin (world space for the world): the position, the tangent along the path (its length shapes the
	// curve) and the normal across it (interpolated between points; it fixes the path's frame).
	struct PhysicsJointPathPoint
	{
		glm::vec3 Position = glm::vec3(0.0f);
		glm::vec3 Tangent = glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);

		bool operator==(const PhysicsJointPathPoint&) const = default;
	};

	// M69: a path joint's path. At least 2 points, each finite and within MaxPhysicsCoordinate, its tangent and normal at most
	// MaxPhysicsCoordinate long, consecutive points at least MinPhysicsJointPathSpacing apart (and a looping path's last and
	// first); everywhere along each span (not only at samples: Jolt normalizes the curve's tangent, the interpolated normal's
	// cross product with it and their result at whatever fraction the body rides) the tangent and the interpolated normal
	// must have a direction and must not lie along each other, the tangent certified against the float evaluation's rounding
	// at the span's coordinates. Fraction is Jolt's path fraction (the span index
	// plus the place within it) the body attached at last, a hint where it attaches now: at every creation the body attaches
	// at the point of the path nearest Frame.Point.
	struct PhysicsJointPath
	{
		std::vector<PhysicsJointPathPoint> Points{};
		bool Looping = false;
		float Fraction = 0.0f;

		bool operator==(const PhysicsJointPath&) const = default;
	};

	// M69: a coupling's phase (Physics/Private/PhysicsJointCoupling.h): each coupled joint's reading where the coupling meshed
	// (Zero1 the first joint's angle in radians; Zero2 the second's angle, or a slider's position in metres), its last
	// measured wrapped angle (or position) and its whole turns since (a slider's Turns2 stays 0), and whether a placed body
	// makes it mesh again at its next velocity setup. The first joint is the coupling's Hinge, the second its ConnectedHinge
	// or Slider.
	struct PhysicsJointCouplingPhase
	{
		float Zero1 = 0.0f;
		float Zero2 = 0.0f;
		float Last1 = 0.0f;
		float Last2 = 0.0f;
		int64_t Turns1 = 0;
		int64_t Turns2 = 0;
		bool Remesh = false;

		bool operator==(const PhysicsJointCouplingPhase&) const = default;
	};

	// Everything a joint is created from.
	struct PhysicsJointDescription
	{
		PhysicsJointType Type = PhysicsJointType::Hinge;
		// The joint's body (required, live) and the body it is joined to (the invalid handle joins it to the world). They
		// differ. M69: a coupling's bodies are its joints' (Coupled), so it reads neither.
		BodyHandle Body{};
		BodyHandle ConnectedBody{};
		// The joint's frame on Body and on ConnectedBody (Point within MaxPhysicsCoordinate; Axis and Normal unit and
		// perpendicular, within PhysicsUnitRotationTolerance). A hinge's angle and a slider's position are 0 where the two
		// frames coincide; a hinge turns Body about Axis, positive by the right-hand rule, and a slider moves it along Axis.
		PhysicsJointFrame Frame{};
		PhysicsJointFrame ConnectedFrame{};
		PhysicsJointSettings Settings{};
		// The solver order among joints (Jolt's constraint priority; higher solves later). Scene/PhysicsSystem gives each
		// joint its entity's rank in UUID order, so the order is a function of the scene and never of the world's history.
		uint32_t Priority = 0;
		// M69, path: the path, in ConnectedBody's space.
		PhysicsJointPath Path{};
		// M69, pulley: the fixed points in world space, Body's segment's then ConnectedBody's (finite, within
		// MaxPhysicsCoordinate).
		std::array<glm::vec3, 2> FixedPoints{};
		// M69, gear and rack and pinion: the live joints it couples, a hinge first, then a hinge (gear) or a slider (rack and
		// pinion), on two different bodies; and the phase it keeps (absent: it meshes where the joints are now).
		std::array<JointHandle, 2> Coupled{};
		std::optional<PhysicsJointCouplingPhase> Phase{};
	};

	// A joint's reading after the last step (PhysicsWorld::GetJointState).
	struct PhysicsJointState
	{
		// Hinge: the angle in radians in (-pi, pi], Body's rotation about the axis from where the frames coincide; slider: the
		// position in metres along the axis; distance: the distance in metres between the two points; fixed: 0. M69: a
		// cone's angle in radians between the two axes; a path's position in metres along the path from its first point; a
		// pulley's length (PhysicsJointPulleySettings); a gear's phase error in radians (the first hinge's turn from where it
		// meshed minus Ratio times the second's) and a rack's in metres (the hinge's turns times Ratio minus the slider's
		// travel, from where it meshed); 0 for point, swing-twist and six-DOF joints, and for a coupling about to mesh again.
		float Value = 0.0f;
		// The force (N) and torque (N m) the joint applied in the last collision step: the length of its linear impulses
		// (the point and the limit parts) and of its angular ones (the rotation and the limit parts, never the motor's or the
		// friction's), divided by that collision step's duration. 0 before the first step and for a joint created since.
		// M69: a gear's torque on its first hinge's body and a rack's force along its slider.
		float Force = 0.0f;
		float Torque = 0.0f;
		// Where the joint is now, in world space: its point on Body and on ConnectedBody (apart while the solver has not
		// closed a gap, or a distance joint's two ends), and a hinge's or slider's axis as ConnectedBody holds it (zero for a
		// distance or fixed joint). What the debug view draws in play. M69: a swing-twist's, cone's and six-DOF's twist axis
		// (X) as ConnectedBody holds it; a path's point on Body and the path point it rides; a pulley's two body points; a
		// coupling's two joints' points on their bodies.
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 ConnectedPoint = glm::vec3(0.0f);
		glm::vec3 Axis = glm::vec3(0.0f);
		// M69: swing-twist and six-DOF: the rotation of Body's frame in ConnectedBody's split into its twist about X and its
		// swing about Y and Z (Jolt's Quat::GetSwingTwist; each angle 2 atan2 of its component over w), radians.
		float Twist = 0.0f;
		glm::vec2 Swing = glm::vec2(0.0f);
		// M69: six-DOF: Body's frame point in ConnectedBody's frame (metres along its X, Y and Z axes) and its rotation's twist
		// and swings (radians about X, Y and Z).
		glm::vec3 Translation = glm::vec3(0.0f);
		glm::vec3 Rotation = glm::vec3(0.0f);
		// M69: path: Jolt's fraction where Body rides now, and the path's length in metres.
		float PathFraction = 0.0f;
		float PathLength = 0.0f;
	};

	// The bounds the world checks a joint's settings against (PhysicsJointSettings); the joint components' registry
	// ranges are the same.
	//   - The fastest motor target, rad/s or m/s, and the farthest position target, rad or m (a hinge's is clamped to
	//     [-pi, pi] anyway): far beyond any game, so the motor's impulses stay finite.
	inline constexpr float MaxPhysicsJointMotorTarget = 1.0e6f;
	//   - The strongest motor, N m or N (the components' MotorMaxTorque and MotorMaxForce).
	inline constexpr float MaxPhysicsJointMotorForce = 1.0e12f;
	//   - The softest position drive, Hz: Jolt needs a spring with a frequency above 0.
	inline constexpr float MinPhysicsJointMotorFrequency = 0.001f;
	//   - The largest spring frequency (Hz) and damping ratio: far stiffer than a 60 Hz step can follow, and small enough
	//     that the spring's constants stay finite.
	inline constexpr float MaxPhysicsJointSpring = 1000.0f;
	// M69:
	//   - The most solver steps a joint asks for (Jolt keeps an override below 256).
	inline constexpr uint32_t MaxPhysicsJointSolverSteps = 255;
	//   - The smallest and largest magnitude of a pulley's or a coupling's ratio.
	inline constexpr float MinPhysicsJointRatio = 0.001f;
	inline constexpr float MaxPhysicsJointRatio = 1000.0f;
	//   - The smallest magnitude of a rack and pinion's metres per turn.
	inline constexpr float MinPhysicsRackMetresPerTurn = 0.0001f;
	//   - How close two consecutive points of a path (and a looping path's ends) may be, in metres: Jolt asserts on a looping
	//     path whose ends coincide.
	inline constexpr float MinPhysicsJointPathSpacing = 1.0e-3f;
	//   - The samples of each span of a path its length is measured at (its arc-length table).
	inline constexpr uint32_t PhysicsJointPathSamplesPerSpan = 32;

	// M69: InvalidArgument unless `path` is a path CreateJoint accepts (PhysicsJointPath's rules), naming what is wrong. The
	// joint composition (Scene/PhysicsJoints.h) checks authored paths with it; the world checks again at creation.
	[[nodiscard]] Status ValidatePhysicsJointPath(const PhysicsJointPath& path);

	// The constant factors between degrees and radians the joints convert with (no CRT transcendental on the simulation
	// path, §9.1).
	inline constexpr float JointDegreesToRadians = std::numbers::pi_v<float> / 180.0f;
	inline constexpr float JointRadiansToDegrees = 180.0f / std::numbers::pi_v<float>;

}
