#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/PhysicsJoint.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Constraints/Constraint.h>

#include <array>
#include <cstdint>
#include <optional>

// The engine's couplings (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3C): a gear between two hinges and a rack and
// pinion between a hinge and a slider, as one Jolt user constraint (EConstraintSubType::User1). Private to the Physics
// module; PhysicsWorldJoints.cpp makes them for PhysicsJointType::Gear and RackAndPinion.
//
// Why the engine's own: Jolt's GearConstraint and RackAndPinionConstraint are final, correct their drift from each hinge's
// wrapped angle (exact only for whole-number ratios from a common zero, GearConstraint.cpp:128), and Jolt's
// GearConstraintPart applies the second body's impulse without the ratio (GearConstraintPart.h:55, :169), so a gear of a
// ratio other than 1 would not carry its torque. The coupling:
//   - copies the coupled joints' frames in their bodies' centre-of-mass space (never pointers to Jolt's hinge or slider),
//     and measures each hinge's angle as HingeConstraint::GetCurrentAngle does and each slider's position as
//     SliderConstraint::GetCurrentPosition does;
//   - counts each hinge's whole turns: at its velocity setup (which reads positions only: Jolt's setup runs beside the job
//     that applies forces to the velocities) on the branch nearest its last count, which the position step left at the
//     pose of the step's end; at each position iteration, at the integrated pose, on the branch nearest the setup's angle
//     plus the relative angular velocity about the axis that its velocity solve last read, each body's clamped to its
//     MaxAngularVelocity as Jolt's integration clamps it, times the step (a hinge turning
//     more than half a turn a step, or crossing +-pi inside a step, keeps its count); the count is an int64 and the
//     whole-turn term of the error is evaluated in double from it, never reduced modulo a turn, so nothing accumulates;
//   - solves the relative form: each hinge's angular velocity relative to its connected body (its frame), each slider's
//     velocity relative to its frame's, over its two to four bodies, each unique body's Jacobian accumulated before the
//     effective mass is formed (a body that is both frames, or a frame that is the other joint's body, is one body), so it
//     is exact on a moving frame; bilateral, so torque flows both ways; Baumgarte on the error measured at the position
//     step, as Jolt's parts do;
//   - links every Dynamic body of it into one island and solves in one split of two bodies, else in the non-parallel split;
//   - writes only its own state inside its own calls, as Jolt's constraints do (deterministic for every thread count).

namespace Engine::Detail {

	// What a coupling copies of one coupled joint (PhysicsWorldJoints.cpp fills it from the joint's record): Jolt's body 1
	// (the joint's connected body, or Jolt's fixed world body) and body 2 (the joint's body), and its frames in their
	// centre-of-mass space. The bodies are non-owning back-references, as Jolt's own constraints hold them: the world destroys
	// a coupling before any of its bodies (PhysicsWorld::State::DestroyJointsOf, HasBody) and before either joint it copies.
	struct PhysicsCoupledJoint
	{
		bool IsSlider = false;
		JPH::Body* Body1 = nullptr;
		JPH::Body* Body2 = nullptr;
		// The hinge's or slider's axis in body 1's space (unit).
		JPH::Vec3 LocalAxis1 = JPH::Vec3::sAxisX();
		// Hinge: the inverse of the initial rotation from body 1 to body 2 (Jolt's RotationEulerConstraintPart::
		// sGetInvInitialOrientationXZ of the frames' axes and normals).
		JPH::Quat InvInitialOrientation = JPH::Quat::sIdentity();
		// Slider: the frames' points relative to each body's centre of mass.
		JPH::Vec3 LocalPoint1 = JPH::Vec3::sZero();
		JPH::Vec3 LocalPoint2 = JPH::Vec3::sZero();
	};

	// A gear (the second joint a hinge) or a rack and pinion (the second joint a slider). `ratio` is
	// PhysicsJointCouplingSettings::Ratio (a gear's turn of the first hinge per turn of the second; a rack's metres per turn).
	class PhysicsJointCoupling final : public JPH::Constraint
	{
	public:
		JPH_OVERRIDE_NEW_DELETE

		// Meshes where the joints are now (Zero and Last from their readings, no turns), or continues `phase`.
		PhysicsJointCoupling(const PhysicsCoupledJoint& first, const PhysicsCoupledJoint& second, float ratio, const std::optional<PhysicsJointCouplingPhase>& phase);

		[[nodiscard]] JPH::EConstraintSubType GetSubType() const override { return JPH::EConstraintSubType::User1; }
		void NotifyShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass) override;
		void ResetWarmStart() override;
		[[nodiscard]] bool IsActive() const override;
		void SetupVelocityConstraint(float deltaTime) override;
		void WarmStartVelocityConstraint(float warmStartImpulseRatio) override;
		bool SolveVelocityConstraint(float deltaTime) override;
		bool SolvePositionConstraint(float deltaTime, float baumgarte) override;
		void BuildIslands(JPH::uint32 constraintIndex, JPH::IslandBuilder& builder, JPH::BodyManager& bodyManager) override;
		[[nodiscard]] JPH::uint BuildIslandSplits(JPH::LargeIslandSplitter& splitter) const override;
#ifdef JPH_DEBUG_RENDERER
		void DrawConstraint(JPH::DebugRenderer* renderer) const override;
#endif
		// Never called: the world keeps what it made a coupling from (PhysicsWorldJoints.cpp).
		[[nodiscard]] JPH::Ref<JPH::ConstraintSettings> GetConstraintSettings() const override;

		// The phase (PhysicsJointCouplingPhase).
		[[nodiscard]] const PhysicsJointCouplingPhase& GetPhase() const { return m_Phase; }
		// The ratio, changeable in place: the coupling then meshes again where its joints are, at its next setup.
		void SetRatio(float ratio);
		// Makes the coupling mesh again where its joints are at its next velocity setup (a body of it was placed).
		void MarkRemesh() { m_Phase.Remesh = true; }
		// Whether `body` is one of its bodies (a coupled joint's body or connected body).
		[[nodiscard]] bool HasBody(const JPH::BodyID& body) const;
		// The error now: radians (gear) or metres (rack and pinion), from the bodies' poses on the branch nearest the last
		// count; 0 while it is about to mesh again.
		[[nodiscard]] float MeasureError() const;
		// The torque (gear, N m on the first hinge's body) or force (rack and pinion, N along the slider) of the last
		// collision step, from its accumulated impulse over `collisionStepDelta`.
		[[nodiscard]] float GetLoad(float collisionStepDelta) const;
		[[nodiscard]] bool IsRack() const { return m_Joints[1].IsSlider; }
	private:
		// One unique body's share of the Jacobian and its mass-weighted copies.
		struct BodyTerm
		{
			JPH::Body* Body = nullptr;
			JPH::Vec3 Linear = JPH::Vec3::sZero();
			JPH::Vec3 Angular = JPH::Vec3::sZero();
			JPH::Vec3 InverseMassLinear = JPH::Vec3::sZero();
			JPH::Vec3 InverseInertiaAngular = JPH::Vec3::sZero();
		};

		// The second joint's factor in the constraint: -Ratio (gear) or -2 pi / Ratio (rack and pinion, radians per metre).
		[[nodiscard]] float GetSecondFactor() const;
		// Reads the joints' Jacobians at the bodies' poses now into m_Terms and forms the effective mass.
		void CalculateTerms();
		// The error in radians from the readings `reading1`, `reading2` and the whole turns `turns1`, `turns2`.
		[[nodiscard]] float CalculateError(float reading1, int64_t turns1, float reading2, int64_t turns2) const;
		// Every unique body of the coupling other than Jolt's fixed world body, in the order first joint's body 2, body 1,
		// then the second's.
		[[nodiscard]] uint32_t CollectBodies(std::array<JPH::Body*, 4>& bodies) const;

		std::array<PhysicsCoupledJoint, 2> m_Joints{};
		float m_Ratio = -1.0f;
		PhysicsJointCouplingPhase m_Phase{};
		// The step's base for its position iterations: the turns and wrapped angles the setup committed.
		std::array<int64_t, 2> m_StepTurns{};
		std::array<float, 2> m_StepAngle{};
		// Each hinge's relative angular velocity about its axis, as the velocity solve last read it (rad/s).
		std::array<float, 2> m_StepVelocity{};
		std::array<BodyTerm, 4> m_Terms{};
		uint32_t m_TermCount = 0;
		float m_EffectiveMass = 0.0f;
		float m_TotalLambda = 0.0f;
	};

}
