#include "EnginePCH.h"
#include "Engine/Physics/PhysicsWorld.h"

#include "Engine/Core/Assert.h"
#include "Engine/Physics/Private/PhysicsConversions.h"
#include "Engine/Physics/Private/PhysicsEngineState.h"
#include "Engine/Physics/Private/PhysicsJointCoupling.h"
#include "Engine/Physics/Private/PhysicsJointPath.h"
#include "Engine/Physics/Private/PhysicsWorldState.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Math/Trigonometry.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Constraints/ConeConstraint.h>
#include <Jolt/Physics/Constraints/ConstraintPart/RotationEulerConstraintPart.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/MotorSettings.h>
#include <Jolt/Physics/Constraints/PathConstraint.h>
#include <Jolt/Physics/Constraints/PathConstraintPathHermite.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/PulleyConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SpringSettings.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <iterator>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// The physics world's joints (M37, Docs/Decisions/0054-m37-joints.md decision 2; PhysicsWorld.h's joints section). Every
// value is checked before it reaches Jolt (§9.1): the asserts content could reach (equal hinge or slider limits without a
// spring, hinge limits outside [-pi, pi], slider limits of the wrong sign, axes that are not unit, invalid motor settings,
// a position drive without a spring) are refused or made safe here. Jolt's frames are relative to each body's centre of
// mass (EConstraintSpace::LocalToBodyCOM); the world's are relative to the body origin, so they are converted with the
// shape's centre of mass at creation, and SetShape tells the joints when it moves.
//
// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3B): the point, swing-twist, cone, six-DOF, path and pulley joints on
// Jolt's constraints, every assert content could reach refused first (swing and twist limits, the cone's half angle, a
// six-DOF axis's limits, a path's degenerate points and normals, a pulley's lengths, invalid motors); a target path
// position is clamped to a non-looping path, and PathConstraint::GetConstraintSettings (unimplemented) is never called. The
// gear and rack and pinion are the engine's couplings (Physics/Private/PhysicsJointCoupling.h), destroyed before any joint
// they name. Joint tuning on every type: Jolt's step overrides, the hinge's and slider's limit springs, one-way motors.

namespace Engine {

	namespace Utils {

		// How far an axis may be from perpendicular to its normal (the cosine of the angle between them).
		constexpr float PerpendicularTolerance = 1.0e-3f;

		[[nodiscard]] static bool IsKnownJointType(PhysicsJointType type)
		{
			return std::to_underlying(type) <= std::to_underlying(PhysicsJointType::RackAndPinion);
		}

		[[nodiscard]] static bool IsCoupling(PhysicsJointType type)
		{
			return type == PhysicsJointType::Gear || type == PhysicsJointType::RackAndPinion;
		}

		[[nodiscard]] static bool IsKnownMotor(PhysicsJointMotor motor)
		{
			return motor == PhysicsJointMotor::Off || motor == PhysicsJointMotor::Velocity || motor == PhysicsJointMotor::Position;
		}

		[[nodiscard]] static bool IsKnownDirection(PhysicsJointMotorDirection direction)
		{
			return std::to_underlying(direction) <= std::to_underlying(PhysicsJointMotorDirection::Negative);
		}

		// The types whose frames read Axis and Normal (the others read Point alone; a coupling reads no frame).
		[[nodiscard]] static bool HasAxes(PhysicsJointType type)
		{
			switch (type)
			{
				case PhysicsJointType::Hinge:
				case PhysicsJointType::Slider:
				case PhysicsJointType::Fixed:
				case PhysicsJointType::SwingTwist:
				case PhysicsJointType::Cone:
				case PhysicsJointType::SixDof:
					return true;
				default:
					return false;
			}
		}

		// The live body `body` names in `system`, or null (the invalid handle, a destroyed body, another world's).
		[[nodiscard]] static JPH::Body* FindLiveBody(const JPH::PhysicsSystem& system, BodyHandle body)
		{
			const std::optional<JPH::BodyID> id = Detail::ToJoltBodyID(body);
			if (!id.has_value())
				return nullptr;
			return system.GetBodyLockInterfaceNoLock().TryGetBody(*id);
		}

		// InvalidArgument unless `frame` is usable: its point finite and within MaxPhysicsCoordinate and, for a type with
		// axes, its axis and normal unit and perpendicular.
		[[nodiscard]] static Status CheckFrame(const PhysicsJointFrame& frame, PhysicsJointType type, std::string_view side)
		{
			if (!Detail::IsFinite(frame.Point) || !IsWithinPhysicsRange(frame.Point))
			{
				return MakeError(ErrorCode::InvalidArgument, "the {} frame's point ({}, {}, {}) is not finite or beyond {} m", side, frame.Point.x, frame.Point.y,
					frame.Point.z, MaxPhysicsCoordinate);
			}
			if (!HasAxes(type))
				return {};
			if (!Detail::IsUnitVector(frame.Axis) || !Detail::IsUnitVector(frame.Normal))
				return MakeError(ErrorCode::InvalidArgument, "the {} frame's axis and normal must be unit vectors", side);
			if (std::abs(glm::dot(frame.Axis, frame.Normal)) > PerpendicularTolerance)
				return MakeError(ErrorCode::InvalidArgument, "the {} frame's normal must be perpendicular to its axis", side);
			return {};
		}

		// A hinge's limits in Jolt's range: clamped to [-pi, 0] and [0, pi] (a limit converted from 180 degrees can round
		// above pi), or the whole turn without limits.
		[[nodiscard]] static std::pair<float, float> GetHingeLimits(const PhysicsJointSettings& settings)
		{
			if (!settings.UseLimits)
				return { -JPH::JPH_PI, JPH::JPH_PI };
			return { std::clamp(settings.LowerLimit, -JPH::JPH_PI, 0.0f), std::clamp(settings.UpperLimit, 0.0f, JPH::JPH_PI) };
		}

		// A slider's limits, or none (Jolt's -FLT_MAX and FLT_MAX).
		[[nodiscard]] static std::pair<float, float> GetSliderLimits(const PhysicsJointSettings& settings)
		{
			if (!settings.UseLimits)
				return { -FLT_MAX, FLT_MAX };
			return { settings.LowerLimit, settings.UpperLimit };
		}

		// InvalidArgument unless the spring `frequency` and `damping` are in [0, MaxPhysicsJointSpring].
		[[nodiscard]] static Status CheckSpring(std::string_view name, float frequency, float damping)
		{
			if (frequency < 0.0f || frequency > MaxPhysicsJointSpring || damping < 0.0f || damping > MaxPhysicsJointSpring)
			{
				return MakeError(ErrorCode::InvalidArgument, "{}'s frequency and damping must be in [0, {}] (got {} and {})", name, MaxPhysicsJointSpring, frequency,
					damping);
			}
			return {};
		}

		// InvalidArgument unless a motor's mode, targets and drive are valid (PhysicsJointSettings' motor members).
		[[nodiscard]] static Status CheckMotor(PhysicsJointMotor motor, float targetVelocity, float targetPosition, float maxForce, float frequency, float damping)
		{
			if (!IsKnownMotor(motor))
				return MakeError(ErrorCode::InvalidArgument, "unknown motor {}", std::to_underlying(motor));
			if (std::abs(targetVelocity) > MaxPhysicsJointMotorTarget || std::abs(targetPosition) > MaxPhysicsJointMotorTarget)
			{
				return MakeError(ErrorCode::InvalidArgument, "the motor's targets ({} and {}) must be at most {} in magnitude", targetVelocity, targetPosition,
					MaxPhysicsJointMotorTarget);
			}
			if (maxForce < 0.0f || maxForce > MaxPhysicsJointMotorForce)
				return MakeError(ErrorCode::InvalidArgument, "the motor's force or torque must be in [0, {}] (got {})", MaxPhysicsJointMotorForce, maxForce);
			if (frequency < MinPhysicsJointMotorFrequency || frequency > MaxPhysicsJointSpring)
				return MakeError(ErrorCode::InvalidArgument, "MotorFrequency must be in [{}, {}] Hz (got {})", MinPhysicsJointMotorFrequency, MaxPhysicsJointSpring, frequency);
			if (damping < 0.0f || damping > MaxPhysicsJointSpring)
				return MakeError(ErrorCode::InvalidArgument, "MotorDamping must be in [0, {}] (got {})", MaxPhysicsJointSpring, damping);
			return {};
		}

		// InvalidArgument unless a ratio's magnitude is in [minimum, MaxPhysicsJointRatio].
		[[nodiscard]] static Status CheckRatio(std::string_view name, float ratio, float minimum)
		{
			if (!(std::abs(ratio) >= minimum && std::abs(ratio) <= MaxPhysicsJointRatio))
				return MakeError(ErrorCode::InvalidArgument, "{} must be {} to {} in magnitude (got {})", name, minimum, MaxPhysicsJointRatio, ratio);
			return {};
		}

		// Every float of `settings`, for the finite check.
		[[nodiscard]] static std::vector<std::pair<std::string_view, float>> CollectFloats(const PhysicsJointSettings& settings)
		{
			std::vector<std::pair<std::string_view, float>> values = {
				{ "LowerLimit", settings.LowerLimit },
				{ "UpperLimit", settings.UpperLimit },
				{ "LimitFrequency", settings.LimitFrequency },
				{ "LimitDamping", settings.LimitDamping },
				{ "MaxFriction", settings.MaxFriction },
				{ "MotorTargetVelocity", settings.MotorTargetVelocity },
				{ "MotorTargetPosition", settings.MotorTargetPosition },
				{ "MotorMaxForce", settings.MotorMaxForce },
				{ "MotorFrequency", settings.MotorFrequency },
				{ "MotorDamping", settings.MotorDamping },
				{ "NormalHalfConeAngle", settings.SwingTwist.NormalHalfConeAngle },
				{ "PlaneHalfConeAngle", settings.SwingTwist.PlaneHalfConeAngle },
				{ "TwistMinAngle", settings.SwingTwist.TwistMinAngle },
				{ "TwistMaxAngle", settings.SwingTwist.TwistMaxAngle },
				{ "MotorTargetRotation", settings.SwingTwist.MotorTargetRotation.x },
				{ "MotorTargetRotation", settings.SwingTwist.MotorTargetRotation.y },
				{ "MotorTargetRotation", settings.SwingTwist.MotorTargetRotation.z },
				{ "MotorTargetRotation", settings.SwingTwist.MotorTargetRotation.w },
				{ "MotorTargetAngularVelocity", settings.SwingTwist.MotorTargetAngularVelocity.x },
				{ "MotorTargetAngularVelocity", settings.SwingTwist.MotorTargetAngularVelocity.y },
				{ "MotorTargetAngularVelocity", settings.SwingTwist.MotorTargetAngularVelocity.z },
				{ "HalfConeAngle", settings.Cone.HalfConeAngle },
				{ "MotorMaxTorque", settings.SixDof.MotorMaxTorque },
				{ "Ratio", settings.Pulley.Ratio },
				{ "MinLength", settings.Pulley.MinLength },
				{ "MaxLength", settings.Pulley.MaxLength },
				{ "Ratio", settings.Coupling.Ratio },
			};
			for (const PhysicsJointSixDofAxis& axis : settings.SixDof.Axes)
			{
				for (const float value : { axis.Lower, axis.Upper, axis.LimitFrequency, axis.LimitDamping, axis.MaxFriction, axis.MotorTargetVelocity, axis.MotorTargetPosition })
					values.emplace_back("a six-DOF axis's setting", value);
			}
			return values;
		}

		// InvalidArgument unless `settings` is valid for `type` (PhysicsJointSettings).
		[[nodiscard]] static Status CheckSettings(PhysicsJointType type, const PhysicsJointSettings& settings)
		{
			for (const auto& [name, value] : CollectFloats(settings))
			{
				if (!Detail::IsFinite(value))
					return MakeError(ErrorCode::InvalidArgument, "{} is not finite", name);
			}
			if (settings.VelocitySteps > MaxPhysicsJointSolverSteps || settings.PositionSteps > MaxPhysicsJointSolverSteps)
			{
				return MakeError(ErrorCode::InvalidArgument, "the solver steps must be at most {} (got {} and {})", MaxPhysicsJointSolverSteps, settings.VelocitySteps,
					settings.PositionSteps);
			}
			if (!IsKnownDirection(settings.MotorDirection))
				return MakeError(ErrorCode::InvalidArgument, "unknown motor direction {}", std::to_underlying(settings.MotorDirection));

			switch (type)
			{
				case PhysicsJointType::Hinge:
				case PhysicsJointType::Slider:
				{
					ENGINE_TRY(CheckSpring("the limits' spring", settings.LimitFrequency, settings.LimitDamping));
					if (settings.UseLimits)
					{
						if (settings.LowerLimit > 0.0f || settings.UpperLimit < 0.0f)
							return MakeError(ErrorCode::InvalidArgument, "the limits must be LowerLimit <= 0 <= UpperLimit (got {} and {})", settings.LowerLimit, settings.UpperLimit);
						const auto [lower, upper] = type == PhysicsJointType::Hinge ? GetHingeLimits(settings) : GetSliderLimits(settings);
						if (lower == upper && !(settings.LimitFrequency > 0.0f))
						{
							return MakeError(ErrorCode::InvalidArgument,
								"equal limits ({}) without a spring hold the joint still: a fixed joint is the joint that does not move", lower);
						}
					}
					if (settings.MaxFriction < 0.0f)
						return MakeError(ErrorCode::InvalidArgument, "MaxFriction must be >= 0 (got {})", settings.MaxFriction);
					return CheckMotor(settings.Motor, settings.MotorTargetVelocity, settings.MotorTargetPosition, settings.MotorMaxForce, settings.MotorFrequency,
						settings.MotorDamping);
				}
				case PhysicsJointType::Distance:
				{
					if (settings.LowerLimit < 0.0f || settings.LowerLimit > settings.UpperLimit || settings.UpperLimit > MaxPhysicsCoordinate)
					{
						return MakeError(ErrorCode::InvalidArgument, "the distances must be 0 <= minimum <= maximum <= {} m (got {} and {})", MaxPhysicsCoordinate,
							settings.LowerLimit, settings.UpperLimit);
					}
					return CheckSpring("the spring", settings.LimitFrequency, settings.LimitDamping);
				}
				case PhysicsJointType::Fixed:
				case PhysicsJointType::Point:
					return {};
				case PhysicsJointType::SwingTwist:
				{
					const PhysicsJointSwingTwistSettings& swingTwist = settings.SwingTwist;
					if (swingTwist.SwingType != PhysicsJointSwingType::Cone && swingTwist.SwingType != PhysicsJointSwingType::Pyramid)
						return MakeError(ErrorCode::InvalidArgument, "unknown swing type {}", std::to_underlying(swingTwist.SwingType));
					for (const float halfAngle : { swingTwist.NormalHalfConeAngle, swingTwist.PlaneHalfConeAngle })
					{
						if (halfAngle < 0.0f || halfAngle > JPH::JPH_PI)
							return MakeError(ErrorCode::InvalidArgument, "a swing half angle must be in [0, pi] (got {})", halfAngle);
					}
					if (swingTwist.TwistMinAngle < -JPH::JPH_PI || swingTwist.TwistMaxAngle > JPH::JPH_PI || swingTwist.TwistMinAngle > swingTwist.TwistMaxAngle)
					{
						return MakeError(ErrorCode::InvalidArgument, "the twist limits must be -pi <= TwistMinAngle <= TwistMaxAngle <= pi (got {} and {})",
							swingTwist.TwistMinAngle, swingTwist.TwistMaxAngle);
					}
					if (settings.MaxFriction < 0.0f)
						return MakeError(ErrorCode::InvalidArgument, "MaxFriction must be >= 0 (got {})", settings.MaxFriction);
					const glm::vec3& velocity = swingTwist.MotorTargetAngularVelocity;
					const float fastest = std::max({ std::abs(velocity.x), std::abs(velocity.y), std::abs(velocity.z) });
					ENGINE_TRY(CheckMotor(swingTwist.SwingMotor, fastest, 0.0f, settings.MotorMaxForce, settings.MotorFrequency, settings.MotorDamping));
					return CheckMotor(swingTwist.TwistMotor, fastest, 0.0f, settings.MotorMaxForce, settings.MotorFrequency, settings.MotorDamping);
				}
				case PhysicsJointType::Cone:
				{
					if (settings.Cone.HalfConeAngle < 0.0f || settings.Cone.HalfConeAngle > JPH::JPH_PI)
						return MakeError(ErrorCode::InvalidArgument, "the cone's half angle must be in [0, pi] (got {})", settings.Cone.HalfConeAngle);
					return {};
				}
				case PhysicsJointType::SixDof:
				{
					const PhysicsJointSixDofSettings& sixDof = settings.SixDof;
					if (sixDof.SwingType != PhysicsJointSwingType::Cone && sixDof.SwingType != PhysicsJointSwingType::Pyramid)
						return MakeError(ErrorCode::InvalidArgument, "unknown swing type {}", std::to_underlying(sixDof.SwingType));
					for (size_t index = 0; index < sixDof.Axes.size(); ++index)
					{
						const PhysicsJointSixDofAxis& axis = sixDof.Axes[index];
						const bool rotation = index >= 3;
						if (std::to_underlying(axis.Mode) > std::to_underlying(PhysicsJointAxisMode::Fixed))
							return MakeError(ErrorCode::InvalidArgument, "six-DOF axis {} has an unknown mode {}", index, std::to_underlying(axis.Mode));
						if (axis.Mode == PhysicsJointAxisMode::Limited)
						{
							if (axis.Lower > axis.Upper)
								return MakeError(ErrorCode::InvalidArgument, "six-DOF axis {}'s Lower {} is above its Upper {}", index, axis.Lower, axis.Upper);
							const float bound = rotation ? JPH::JPH_PI : MaxPhysicsCoordinate;
							if (axis.Lower < -bound || axis.Upper > bound)
								return MakeError(ErrorCode::InvalidArgument, "six-DOF axis {}'s limits ({} and {}) must be within +-{}", index, axis.Lower, axis.Upper, bound);
						}
						ENGINE_TRY(CheckSpring("a six-DOF axis's limit spring", axis.LimitFrequency, axis.LimitDamping));
						if (axis.MaxFriction < 0.0f)
							return MakeError(ErrorCode::InvalidArgument, "six-DOF axis {}'s MaxFriction must be >= 0 (got {})", index, axis.MaxFriction);
						if (!IsKnownDirection(axis.MotorDirection))
							return MakeError(ErrorCode::InvalidArgument, "six-DOF axis {} has an unknown motor direction {}", index, std::to_underlying(axis.MotorDirection));
						ENGINE_TRY(CheckMotor(axis.Motor, axis.MotorTargetVelocity, axis.MotorTargetPosition, rotation ? sixDof.MotorMaxTorque : settings.MotorMaxForce,
							settings.MotorFrequency, settings.MotorDamping));
					}
					return {};
				}
				case PhysicsJointType::Path:
				{
					if (std::to_underlying(settings.Path.Rotation) > std::to_underlying(PhysicsJointPathRotation::Fixed))
						return MakeError(ErrorCode::InvalidArgument, "unknown path rotation {}", std::to_underlying(settings.Path.Rotation));
					if (settings.MaxFriction < 0.0f)
						return MakeError(ErrorCode::InvalidArgument, "MaxFriction must be >= 0 (got {})", settings.MaxFriction);
					return CheckMotor(settings.Motor, settings.MotorTargetVelocity, settings.MotorTargetPosition, settings.MotorMaxForce, settings.MotorFrequency,
						settings.MotorDamping);
				}
				case PhysicsJointType::Pulley:
				{
					const PhysicsJointPulleySettings& pulley = settings.Pulley;
					ENGINE_TRY(CheckRatio("a pulley's Ratio", pulley.Ratio, MinPhysicsJointRatio));
					if (pulley.Ratio < 0.0f)
						return MakeError(ErrorCode::InvalidArgument, "a pulley's Ratio must be positive (got {})", pulley.Ratio);
					if (pulley.MinLength < 0.0f || pulley.MinLength > MaxPhysicsCoordinate || pulley.MaxLength > MaxPhysicsCoordinate
						|| (pulley.MaxLength < 0.0f && pulley.MaxLength != -1.0f))
					{
						return MakeError(ErrorCode::InvalidArgument, "a pulley's lengths must be 0 <= MinLength and MaxLength -1 or in [0, {}] m (got {} and {})",
							MaxPhysicsCoordinate, pulley.MinLength, pulley.MaxLength);
					}
					return {};
				}
				case PhysicsJointType::Gear:
					return CheckRatio("a gear's Ratio", settings.Coupling.Ratio, MinPhysicsJointRatio);
				case PhysicsJointType::RackAndPinion:
					return CheckRatio("a rack's metres per turn", settings.Coupling.Ratio, MinPhysicsRackMetresPerTurn);
			}
			return MakeError(ErrorCode::InvalidArgument, "unknown joint type {}", std::to_underlying(type));
		}

		[[nodiscard]] static JPH::EMotorState ToJoltMotorState(PhysicsJointMotor motor)
		{
			switch (motor)
			{
				case PhysicsJointMotor::Off:      return JPH::EMotorState::Off;
				case PhysicsJointMotor::Velocity: return JPH::EMotorState::Velocity;
				case PhysicsJointMotor::Position: return JPH::EMotorState::Position;
			}

			ENGINE_CORE_ASSERT(false, "Unknown PhysicsJointMotor {}", std::to_underlying(motor));
			return JPH::EMotorState::Off;
		}

		[[nodiscard]] static JPH::ESwingType ToJoltSwingType(PhysicsJointSwingType type)
		{
			return type == PhysicsJointSwingType::Pyramid ? JPH::ESwingType::Pyramid : JPH::ESwingType::Cone;
		}

		[[nodiscard]] static JPH::EPathRotationConstraintType ToJoltPathRotation(PhysicsJointPathRotation rotation)
		{
			switch (rotation)
			{
				case PhysicsJointPathRotation::Free:           return JPH::EPathRotationConstraintType::Free;
				case PhysicsJointPathRotation::AroundTangent:  return JPH::EPathRotationConstraintType::ConstrainAroundTangent;
				case PhysicsJointPathRotation::AroundNormal:   return JPH::EPathRotationConstraintType::ConstrainAroundNormal;
				case PhysicsJointPathRotation::AroundBinormal: return JPH::EPathRotationConstraintType::ConstrainAroundBinormal;
				case PhysicsJointPathRotation::ToPath:         return JPH::EPathRotationConstraintType::ConstrainToPath;
				case PhysicsJointPathRotation::Fixed:          return JPH::EPathRotationConstraintType::FullyConstrained;
			}
			return JPH::EPathRotationConstraintType::Free;
		}

		// A motor's settings: the position drive's spring and its force and torque limits, [-max, max] narrowed by
		// `direction` (a linear motor reads the force, an angular one the torque).
		[[nodiscard]] static JPH::MotorSettings MakeMotorSettings(float maxForce, float frequency, float damping, PhysicsJointMotorDirection direction)
		{
			JPH::MotorSettings motor;
			motor.mSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, frequency, damping);
			const float lower = direction == PhysicsJointMotorDirection::Positive ? 0.0f : -maxForce;
			const float upper = direction == PhysicsJointMotorDirection::Negative ? 0.0f : maxForce;
			motor.SetForceLimits(lower, upper);
			motor.SetTorqueLimits(lower, upper);
			return motor;
		}

		[[nodiscard]] static JPH::MotorSettings MakeMotorSettings(const PhysicsJointSettings& settings)
		{
			return MakeMotorSettings(settings.MotorMaxForce, settings.MotorFrequency, settings.MotorDamping, settings.MotorDirection);
		}

		// `point` (relative to the body's origin) relative to its centre of mass, Jolt's constraint space.
		[[nodiscard]] static JPH::Vec3 ToCenterOfMassSpace(const JPH::Body& body, const glm::vec3& point)
		{
			return Detail::ToJolt(point) - body.GetShape()->GetCenterOfMass();
		}

		// A unit quaternion from `rotation` (the identity for a zero one), normalized in double: a finite float quaternion's
		// squared length can overflow a float (a component beyond about 1.8e19), which would make it a zero quaternion.
		[[nodiscard]] static JPH::Quat ToUnitRotation(const glm::quat& rotation)
		{
			const double x = rotation.x;
			const double y = rotation.y;
			const double z = rotation.z;
			const double w = rotation.w;
			const double length = std::sqrt(x * x + y * y + z * z + w * w);
			if (!(length > 1.0e-6))
				return JPH::Quat::sIdentity();
			return JPH::Quat(static_cast<float>(x / length), static_cast<float>(y / length), static_cast<float>(z / length), static_cast<float>(w / length));
		}

		// The six-DOF rotation axes' Position targets as one orientation: Rot(Y) Rot(Z) Rot(X) (PhysicsJointSixDofSettings).
		[[nodiscard]] static JPH::Quat MakeSixDofTargetOrientation(const PhysicsJointSixDofSettings& settings)
		{
			const float x = std::clamp(settings.Axes[3].MotorTargetPosition, -JPH::JPH_PI, JPH::JPH_PI);
			const float y = std::clamp(settings.Axes[4].MotorTargetPosition, -JPH::JPH_PI, JPH::JPH_PI);
			const float z = std::clamp(settings.Axes[5].MotorTargetPosition, -JPH::JPH_PI, JPH::JPH_PI);
			return (JPH::Quat::sRotation(JPH::Vec3::sAxisY(), y) * JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), z) * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), x)).Normalized();
		}

		// A six-DOF axis's limits in Jolt's form: free (-FLT_MAX, FLT_MAX), fixed (FLT_MAX, -FLT_MAX) or its own.
		[[nodiscard]] static std::pair<float, float> GetSixDofLimits(const PhysicsJointSixDofAxis& axis)
		{
			switch (axis.Mode)
			{
				case PhysicsJointAxisMode::Free:    return { -FLT_MAX, FLT_MAX };
				case PhysicsJointAxisMode::Limited: return { axis.Lower, axis.Upper };
				case PhysicsJointAxisMode::Fixed:   return { FLT_MAX, -FLT_MAX };
			}
			return { -FLT_MAX, FLT_MAX };
		}

		// The pulley's length now: ConnectedBody's segment plus Ratio times Body's (Jolt's body 1 and 2).
		[[nodiscard]] static float GetPulleyLength(const JPH::Body& connected, const JPH::Body& body, const PhysicsJointDescription& description, float ratio)
		{
			const JPH::RVec3 point1 = connected.GetCenterOfMassTransform() * ToCenterOfMassSpace(connected, description.ConnectedFrame.Point);
			const JPH::RVec3 point2 = body.GetCenterOfMassTransform() * ToCenterOfMassSpace(body, description.Frame.Point);
			const float length1 = JPH::Vec3(point1 - Detail::ToJolt(description.FixedPoints[1])).Length();
			const float length2 = JPH::Vec3(point2 - Detail::ToJolt(description.FixedPoints[0])).Length();
			return length1 + ratio * length2;
		}

		// Applies the settings of `record` to its constraint in place: limits first, so a target is clamped to the new ones.
		static void ApplySettings(Detail::PhysicsJointRecord& record)
		{
			const PhysicsJointSettings& settings = record.Settings;
			JPH::Constraint& base = record.GetConstraint();
			base.SetNumVelocityStepsOverride(settings.VelocitySteps);
			base.SetNumPositionStepsOverride(settings.PositionSteps);
			const JPH::SpringSettings limitSpring(JPH::ESpringMode::FrequencyAndDamping, settings.LimitFrequency, settings.LimitDamping);
			switch (record.Type)
			{
				case PhysicsJointType::Hinge:
				{
					auto& hinge = static_cast<JPH::HingeConstraint&>(base);
					const auto [lower, upper] = GetHingeLimits(settings);
					hinge.SetLimits(lower, upper);
					hinge.SetLimitsSpringSettings(limitSpring);
					hinge.SetMaxFrictionTorque(settings.MaxFriction);
					hinge.GetMotorSettings() = MakeMotorSettings(settings);
					hinge.SetMotorState(ToJoltMotorState(settings.Motor));
					hinge.SetTargetAngularVelocity(settings.MotorTargetVelocity);
					hinge.SetTargetAngle(std::clamp(settings.MotorTargetPosition, -JPH::JPH_PI, JPH::JPH_PI));
					return;
				}
				case PhysicsJointType::Slider:
				{
					auto& slider = static_cast<JPH::SliderConstraint&>(base);
					const auto [lower, upper] = GetSliderLimits(settings);
					slider.SetLimits(lower, upper);
					slider.SetLimitsSpringSettings(limitSpring);
					slider.SetMaxFrictionForce(settings.MaxFriction);
					slider.GetMotorSettings() = MakeMotorSettings(settings);
					slider.SetMotorState(ToJoltMotorState(settings.Motor));
					slider.SetTargetVelocity(settings.MotorTargetVelocity);
					slider.SetTargetPosition(settings.MotorTargetPosition);
					return;
				}
				case PhysicsJointType::Distance:
				{
					auto& distance = static_cast<JPH::DistanceConstraint&>(base);
					distance.SetDistance(settings.LowerLimit, settings.UpperLimit);
					distance.SetLimitsSpringSettings(limitSpring);
					return;
				}
				case PhysicsJointType::Fixed:
				case PhysicsJointType::Point:
					return;
				case PhysicsJointType::SwingTwist:
				{
					auto& swingTwist = static_cast<JPH::SwingTwistConstraint&>(base);
					const PhysicsJointSwingTwistSettings& own = settings.SwingTwist;
					// Each step keeps TwistMinAngle <= TwistMaxAngle (Jolt asserts on every limit update).
					swingTwist.SetTwistMinAngle(-JPH::JPH_PI);
					swingTwist.SetTwistMaxAngle(own.TwistMaxAngle);
					swingTwist.SetTwistMinAngle(own.TwistMinAngle);
					swingTwist.SetNormalHalfConeAngle(own.NormalHalfConeAngle);
					swingTwist.SetPlaneHalfConeAngle(own.PlaneHalfConeAngle);
					swingTwist.SetMaxFrictionTorque(settings.MaxFriction);
					swingTwist.GetSwingMotorSettings() = MakeMotorSettings(settings.MotorMaxForce, settings.MotorFrequency, settings.MotorDamping, PhysicsJointMotorDirection::Both);
					swingTwist.GetTwistMotorSettings() = MakeMotorSettings(settings.MotorMaxForce, settings.MotorFrequency, settings.MotorDamping, PhysicsJointMotorDirection::Both);
					swingTwist.SetSwingMotorState(ToJoltMotorState(own.SwingMotor));
					swingTwist.SetTwistMotorState(ToJoltMotorState(own.TwistMotor));
					swingTwist.SetTargetAngularVelocityCS(Detail::ToJolt(own.MotorTargetAngularVelocity));
					swingTwist.SetTargetOrientationCS(ToUnitRotation(own.MotorTargetRotation));
					return;
				}
				case PhysicsJointType::Cone:
					static_cast<JPH::ConeConstraint&>(base).SetHalfConeAngle(settings.Cone.HalfConeAngle);
					return;
				case PhysicsJointType::SixDof:
				{
					auto& sixDof = static_cast<JPH::SixDOFConstraint&>(base);
					const PhysicsJointSixDofSettings& own = settings.SixDof;
					std::array<float, 6> lower{};
					std::array<float, 6> upper{};
					for (size_t index = 0; index < own.Axes.size(); ++index)
						std::tie(lower[index], upper[index]) = GetSixDofLimits(own.Axes[index]);
					sixDof.SetTranslationLimits(JPH::Vec3(lower[0], lower[1], lower[2]), JPH::Vec3(upper[0], upper[1], upper[2]));
					sixDof.SetRotationLimits(JPH::Vec3(lower[3], lower[4], lower[5]), JPH::Vec3(upper[3], upper[4], upper[5]));
					for (int index = 0; index < 6; ++index)
					{
						const auto axis = static_cast<JPH::SixDOFConstraint::EAxis>(index);
						const PhysicsJointSixDofAxis& ownAxis = own.Axes[static_cast<size_t>(index)];
						if (index < 3)
							sixDof.SetLimitsSpringSettings(axis, JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, ownAxis.LimitFrequency, ownAxis.LimitDamping));
						sixDof.SetMaxFriction(axis, ownAxis.MaxFriction);
						sixDof.GetMotorSettings(axis) = MakeMotorSettings(index < 3 ? settings.MotorMaxForce : own.MotorMaxTorque, settings.MotorFrequency, settings.MotorDamping,
							ownAxis.MotorDirection);
						sixDof.SetMotorState(axis, ToJoltMotorState(ownAxis.Motor));
					}
					sixDof.SetTargetVelocityCS(JPH::Vec3(own.Axes[0].MotorTargetVelocity, own.Axes[1].MotorTargetVelocity, own.Axes[2].MotorTargetVelocity));
					sixDof.SetTargetAngularVelocityCS(JPH::Vec3(own.Axes[3].MotorTargetVelocity, own.Axes[4].MotorTargetVelocity, own.Axes[5].MotorTargetVelocity));
					sixDof.SetTargetPositionCS(JPH::Vec3(own.Axes[0].MotorTargetPosition, own.Axes[1].MotorTargetPosition, own.Axes[2].MotorTargetPosition));
					sixDof.SetTargetOrientationCS(MakeSixDofTargetOrientation(own));
					return;
				}
				case PhysicsJointType::Path:
				{
					auto& path = static_cast<JPH::PathConstraint&>(base);
					path.SetMaxFrictionForce(settings.MaxFriction);
					path.GetPositionMotorSettings() = MakeMotorSettings(settings);
					path.SetPositionMotorState(ToJoltMotorState(settings.Motor));
					path.SetTargetVelocity(settings.MotorTargetVelocity);
					path.SetTargetPathFraction(record.PathTable.ToFraction(settings.MotorTargetPosition));
					return;
				}
				case PhysicsJointType::Pulley:
					static_cast<JPH::PulleyConstraint&>(base).SetLength(settings.Pulley.MinLength, record.PulleyMaxLength);
					return;
				case PhysicsJointType::Gear:
				case PhysicsJointType::RackAndPinion:
					return;
			}
		}

		// Whether changing a joint's settings from `before` to `after` needs its Jolt constraint made again: what Jolt fixes at
		// construction (a pulley's ratio, a path's rotation, a swing type).
		[[nodiscard]] static bool NeedsRemake(PhysicsJointType type, const PhysicsJointSettings& before, const PhysicsJointSettings& after)
		{
			switch (type)
			{
				case PhysicsJointType::Pulley:     return before.Pulley.Ratio != after.Pulley.Ratio;
				case PhysicsJointType::Path:       return before.Path.Rotation != after.Path.Rotation;
				case PhysicsJointType::SwingTwist: return before.SwingTwist.SwingType != after.SwingTwist.SwingType;
				case PhysicsJointType::SixDof:     return before.SixDof.SwingType != after.SixDof.SwingType;
				default:                           return false;
			}
		}

		// The Hermite path of `path` for Jolt (embedded: the record owns it).
		[[nodiscard]] static Scope<JPH::PathConstraintPathHermite> MakeHermitePath(const PhysicsJointPath& path)
		{
			Scope<JPH::PathConstraintPathHermite> hermite = CreateScope<JPH::PathConstraintPathHermite>();
			hermite->SetEmbedded();
			for (const PhysicsJointPathPoint& point : path.Points)
				hermite->AddPoint(Detail::ToJolt(point.Position), Detail::ToJolt(point.Tangent), Detail::ToJolt(point.Normal));
			hermite->SetIsLooping(path.Looping);
			return hermite;
		}

		// Jolt's constraint for `record`'s description between `connected` (Jolt's body 1) and `body` (its body 2), its frames
		// relative to the centres of mass, with its settings applied. A path joint's Hermite path must be in the record.
		[[nodiscard]] static JPH::Ref<JPH::Constraint> MakeConstraint(Detail::PhysicsJointRecord& record, JPH::Body& connected, JPH::Body& body)
		{
			const PhysicsJointDescription& description = record.Description;
			const PhysicsJointSettings& own = record.Settings;
			const PhysicsJointFrame& frame1 = description.ConnectedFrame;
			const PhysicsJointFrame& frame2 = description.Frame;
			const JPH::Vec3 point1 = ToCenterOfMassSpace(connected, frame1.Point);
			const JPH::Vec3 point2 = ToCenterOfMassSpace(body, frame2.Point);
			const JPH::Vec3 axis1 = Detail::ToJolt(frame1.Axis).Normalized();
			const JPH::Vec3 axis2 = Detail::ToJolt(frame2.Axis).Normalized();
			const JPH::Vec3 normal1 = Detail::ToJolt(frame1.Normal).Normalized();
			const JPH::Vec3 normal2 = Detail::ToJolt(frame2.Normal).Normalized();

			JPH::Ref<JPH::Constraint> constraint;
			switch (description.Type)
			{
				case PhysicsJointType::Hinge:
				{
					JPH::HingeConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = point1;
					settings.mHingeAxis1 = axis1;
					settings.mNormalAxis1 = normal1;
					settings.mPoint2 = point2;
					settings.mHingeAxis2 = axis2;
					settings.mNormalAxis2 = normal2;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Slider:
				{
					JPH::SliderConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = point1;
					settings.mSliderAxis1 = axis1;
					settings.mNormalAxis1 = normal1;
					settings.mPoint2 = point2;
					settings.mSliderAxis2 = axis2;
					settings.mNormalAxis2 = normal2;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Distance:
				{
					JPH::DistanceConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = point1;
					settings.mPoint2 = point2;
					settings.mMinDistance = own.LowerLimit;
					settings.mMaxDistance = own.UpperLimit;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Fixed:
				{
					JPH::FixedConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = point1;
					settings.mAxisX1 = axis1;
					settings.mAxisY1 = normal1;
					settings.mPoint2 = point2;
					settings.mAxisX2 = axis2;
					settings.mAxisY2 = normal2;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Point:
				{
					JPH::PointConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = point1;
					settings.mPoint2 = point2;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::SwingTwist:
				{
					JPH::SwingTwistConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPosition1 = point1;
					// Jolt's constraint space is (twist, plane x twist, plane): its plane axis is the frame's Z, so the space is the
					// frame (X, Y, Z), PlaneHalfConeAngle limits the swing about Y, NormalHalfConeAngle about Z, and the motor target
					// and the readings are the frame's rotation.
					settings.mTwistAxis1 = axis1;
					settings.mPlaneAxis1 = axis1.Cross(normal1);
					settings.mPosition2 = point2;
					settings.mTwistAxis2 = axis2;
					settings.mPlaneAxis2 = axis2.Cross(normal2);
					settings.mSwingType = ToJoltSwingType(own.SwingTwist.SwingType);
					settings.mNormalHalfConeAngle = own.SwingTwist.NormalHalfConeAngle;
					settings.mPlaneHalfConeAngle = own.SwingTwist.PlaneHalfConeAngle;
					settings.mTwistMinAngle = own.SwingTwist.TwistMinAngle;
					settings.mTwistMaxAngle = own.SwingTwist.TwistMaxAngle;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Cone:
				{
					JPH::ConeConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = point1;
					settings.mTwistAxis1 = axis1;
					settings.mPoint2 = point2;
					settings.mTwistAxis2 = axis2;
					settings.mHalfConeAngle = own.Cone.HalfConeAngle;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::SixDof:
				{
					JPH::SixDOFConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPosition1 = point1;
					settings.mAxisX1 = axis1;
					settings.mAxisY1 = normal1;
					settings.mPosition2 = point2;
					settings.mAxisX2 = axis2;
					settings.mAxisY2 = normal2;
					settings.mSwingType = ToJoltSwingType(own.SixDof.SwingType);
					for (int index = 0; index < 6; ++index)
					{
						const auto [lower, upper] = GetSixDofLimits(own.SixDof.Axes[static_cast<size_t>(index)]);
						settings.SetLimitedAxis(static_cast<JPH::SixDOFConstraintSettings::EAxis>(index), lower, upper);
					}
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Path:
				{
					// The body attaches at the path point nearest its anchor (Frame.Point), the kept fraction the hint; the path is
					// in the connected body's space relative to its origin (Jolt's path position is relative to body 1's origin).
					const JPH::RVec3 anchor = body.GetCenterOfMassTransform() * point2;
					const JPH::RMat44 connectedOrigin = connected.GetWorldTransform();
					const JPH::Vec3 anchorInPath = JPH::Vec3(connectedOrigin.InversedRotationTranslation() * anchor);
					JPH::PathConstraintSettings settings;
					settings.mPath = record.Path.get();
					settings.mPathPosition = JPH::Vec3::sZero();
					settings.mPathRotation = JPH::Quat::sIdentity();
					settings.mPathFraction = record.Path->GetClosestPoint(anchorInPath, description.Path.Fraction);
					settings.mRotationConstraintType = ToJoltPathRotation(own.Path.Rotation);
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Pulley:
				{
					JPH::PulleyConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mBodyPoint1 = point1;
					settings.mBodyPoint2 = point2;
					settings.mFixedPoint1 = Detail::ToJolt(description.FixedPoints[1]);
					settings.mFixedPoint2 = Detail::ToJolt(description.FixedPoints[0]);
					settings.mRatio = own.Pulley.Ratio;
					settings.mMinLength = own.Pulley.MinLength;
					settings.mMaxLength = record.PulleyMaxLength;
					constraint = settings.Create(connected, body);
					break;
				}
				case PhysicsJointType::Gear:
				case PhysicsJointType::RackAndPinion:
					ENGINE_CORE_ASSERT(false, "MakeConstraint: a coupling is the engine's own constraint");
					break;
			}
			return constraint;
		}

		// What a coupling copies of the joint `record` (a hinge or a slider) on `connected` and `body`.
		[[nodiscard]] static Detail::PhysicsCoupledJoint MakeCoupledJoint(const Detail::PhysicsJointRecord& record, JPH::Body& connected, JPH::Body& body)
		{
			const PhysicsJointFrame& frame1 = record.Description.ConnectedFrame;
			const PhysicsJointFrame& frame2 = record.Description.Frame;
			Detail::PhysicsCoupledJoint joint;
			joint.IsSlider = record.Type == PhysicsJointType::Slider;
			joint.Body1 = &connected;
			joint.Body2 = &body;
			joint.LocalAxis1 = Detail::ToJolt(frame1.Axis).Normalized();
			joint.InvInitialOrientation = JPH::RotationEulerConstraintPart::sGetInvInitialOrientationXZ(Detail::ToJolt(frame1.Normal).Normalized(), joint.LocalAxis1,
				Detail::ToJolt(frame2.Normal).Normalized(), Detail::ToJolt(frame2.Axis).Normalized());
			joint.LocalPoint1 = ToCenterOfMassSpace(connected, frame1.Point);
			joint.LocalPoint2 = ToCenterOfMassSpace(body, frame2.Point);
			return joint;
		}

		// Wakes `id` unless it is the world, a static body or not live (a static body cannot wake).
		static void WakeBody(JPH::PhysicsSystem& system, const JPH::BodyID& id)
		{
			if (id.IsInvalid())
				return;
			const JPH::Body* body = system.GetBodyLockInterfaceNoLock().TryGetBody(id);
			if (body != nullptr && !body->IsStatic())
				system.GetBodyInterface().ActivateBody(id);
		}

		// Wakes every body of `record`'s joint: its two, or (M69) a coupling's two to four.
		static void WakeJointBodies(JPH::PhysicsSystem& system, const std::map<uint32_t, Detail::PhysicsJointRecord>& joints, const Detail::PhysicsJointRecord& record)
		{
			WakeBody(system, record.Body);
			WakeBody(system, record.ConnectedBody);
			if (record.Coupling == nullptr)
				return;
			for (const JointHandle coupled : record.Description.Coupled)
			{
				if (const auto found = joints.find(coupled.GetValue()); found != joints.end())
					WakeBody(system, found->second.ConnectedBody);
			}
		}

		// Makes Jolt collide `id` afresh at the next step (BodyInterface::InvalidateContactCache) when whether a joint keeps it
		// apart from another body changed: Jolt reuses a resting pair's cached contacts (none, while a joint kept it apart; the
		// old ones, after a joint begins to) as long as the two bodies keep their relative pose.
		static void RefreshContacts(JPH::PhysicsSystem& system, const JPH::BodyID& id)
		{
			if (!id.IsInvalid() && system.GetBodyLockInterfaceNoLock().TryGetBody(id) != nullptr)
				system.GetBodyInterface().InvalidateContactCache(id);
		}

		// The length of a 3-vector or of the vector of up to three of a constraint's lambdas.
		[[nodiscard]] static float GetLength(float x, float y, float z)
		{
			return std::sqrt(x * x + y * y + z * z);
		}

		// `rotation` split into its twist about X and its swing about Y and Z, radians (PhysicsJointState::Twist and Swing).
		[[nodiscard]] static glm::vec3 SplitSwingTwist(JPH::QuatArg rotation)
		{
			JPH::Quat swing;
			JPH::Quat twist;
			rotation.GetSwingTwist(swing, twist);
			if (twist.GetW() < 0.0f)
				twist = -twist;
			if (swing.GetW() < 0.0f)
				swing = -swing;
			return glm::vec3(2.0f * JPH::ATan2(twist.GetX(), twist.GetW()), 2.0f * JPH::ATan2(swing.GetY(), swing.GetW()), 2.0f * JPH::ATan2(swing.GetZ(), swing.GetW()));
		}

	}

	bool Detail::IsHeldByJoints(const std::map<uint32_t, PhysicsJointRecord>& joints, const std::map<uint32_t, PhysicsRopeRecord>& ropes,
		const JPH::BodyLockInterface& locks, const JPH::BodyID& body)
	{
		// The Dynamic bodies reached through joints so far, `body` first; each is walked once, in the order reached.
		std::vector<JPH::BodyID> reached{ body };
		for (size_t next = 0; next < reached.size(); ++next)
		{
			const JPH::BodyID current = reached[next];
			for (const auto& [handle, record] : joints)
			{
				// M69: a coupling holds nothing of its own (its joints do).
				if (record.Coupling != nullptr || (record.Body != current && record.ConnectedBody != current))
					continue;
				// M69: a pulley hangs both its bodies from fixed points in the world.
				if (record.Type == PhysicsJointType::Pulley)
					return true;
				const JPH::BodyID other = record.Body == current ? record.ConnectedBody : record.Body;
				if (other.IsInvalid())
					return true; // joined to the world
				if (std::find(reached.begin(), reached.end(), other) != reached.end())
					continue;
				const JPH::BodyLockRead lock(locks, other);
				if (!lock.SucceededAndIsInBroadPhase())
					continue;
				if (!lock.GetBody().IsDynamic())
					return true; // joined to a Static or Kinematic body
				reached.push_back(other);
			}
			// M70 (Docs/Decisions/0094-m70-ropes.md decision 3F): then the attached ropes, each joining its start's body and its
			// end's (GetRopeHoldingEdge; the world for a world point), walked as the joints are.
			for (const auto& [handle, record] : ropes)
			{
				static_cast<void>(handle);
				JPH::BodyID other;
				if (!GetRopeHoldingEdge(record, current, other))
					continue;
				if (other.IsInvalid())
					return true; // tied to the world
				if (std::find(reached.begin(), reached.end(), other) != reached.end())
					continue;
				const JPH::BodyLockRead lock(locks, other);
				if (!lock.SucceededAndIsInBroadPhase())
					continue;
				if (!lock.GetBody().IsDynamic())
					return true; // tied to a Static or Kinematic body
				reached.push_back(other);
			}
		}
		return false;
	}

	void PhysicsWorld::State::RemoveJoint(std::map<uint32_t, Detail::PhysicsJointRecord>::iterator found, bool wake)
	{
		Detail::PhysicsJointRecord& record = found->second;
		System->RemoveConstraint(&record.GetConstraint());
		if (!record.Settings.CollideConnected && !record.ConnectedBody.IsInvalid())
		{
			JointedPairs.Remove(record.Body, record.ConnectedBody);
			Utils::RefreshContacts(*System, record.Body);
		}
		if (wake)
			Utils::WakeJointBodies(*System, Joints, record);
		Joints.erase(found);
	}

	void PhysicsWorld::State::DestroyCouplingsOf(uint32_t joint)
	{
		for (auto coupling = Joints.begin(); coupling != Joints.end();)
		{
			const Detail::PhysicsJointRecord& record = coupling->second;
			const bool names = record.Coupling != nullptr
				&& (record.Description.Coupled[0].GetValue() == joint || record.Description.Coupled[1].GetValue() == joint);
			if (!names)
			{
				++coupling;
				continue;
			}
			const auto next = std::next(coupling);
			RemoveJoint(coupling, true);
			coupling = next;
		}
	}

	void PhysicsWorld::State::DestroyJointsOf(const JPH::BodyID& body)
	{
		// M69: the couplings over the body first, then its joints.
		bool removed = false;
		for (const bool couplings : { true, false })
		{
			for (auto joint = Joints.begin(); joint != Joints.end();)
			{
				const Detail::PhysicsJointRecord& record = joint->second;
				const bool isCoupling = record.Coupling != nullptr;
				const bool touches = isCoupling ? record.Coupling->HasBody(body) : record.Body == body || record.ConnectedBody == body;
				if (isCoupling != couplings || !touches)
				{
					++joint;
					continue;
				}
				// The other body of a plain joint wakes; the destroyed body is about to go.
				const JPH::BodyID other = record.Body == body ? record.ConnectedBody : record.Body;
				const auto next = std::next(joint);
				RemoveJoint(joint, false);
				Utils::WakeBody(*System, other);
				joint = next;
				removed = true;
			}
		}
		if (removed)
			System->SetSimShapeFilter(JointedPairs.IsEmpty() ? nullptr : &JointedPairFilter);
	}

	void PhysicsWorld::State::NotifyJointsShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass)
	{
		for (auto& [handle, record] : Joints)
		{
			const bool touches = record.Coupling != nullptr ? record.Coupling->HasBody(body) : record.Body == body || record.ConnectedBody == body;
			if (touches)
				record.GetConstraint().NotifyShapeChanged(body, deltaCenterOfMass);
		}
	}

	void PhysicsWorld::State::NotifyJointsPlaced(const JPH::BodyID& body)
	{
		for (auto& [handle, record] : Joints)
		{
			if (record.Coupling != nullptr && record.Coupling->HasBody(body))
				record.Coupling->MarkRemesh();
		}
	}

	void PhysicsWorld::State::DestroyAllJoints()
	{
		// M69: the couplings first (each holds its joints' bodies, as the joints do).
		for (const bool couplings : { true, false })
		{
			for (auto& [handle, record] : Joints)
			{
				if ((record.Coupling != nullptr) == couplings)
					System->RemoveConstraint(&record.GetConstraint());
			}
		}
		Joints.clear();
		JointedPairs = Detail::PhysicsJointedPairs{};
		System->SetSimShapeFilter(nullptr);
	}

	Result<JointHandle> PhysicsWorld::CreateJoint(const PhysicsJointDescription& description)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(Detail::IsPhysicsMainThread(), "PhysicsWorld::CreateJoint called off the main thread");
		if (!Utils::IsKnownJointType(description.Type))
			return MakeError(ErrorCode::InvalidArgument, "unknown joint type {}", std::to_underlying(description.Type));
		ENGINE_TRY(Utils::CheckSettings(description.Type, description.Settings));

		Detail::PhysicsJointRecord record;
		record.Description = description;
		record.Type = description.Type;
		record.Settings = description.Settings;

		if (Utils::IsCoupling(description.Type))
		{
			// M69: the coupling's joints, live, of the right types, distinct and on two bodies.
			const auto first = state.Joints.find(description.Coupled[0].GetValue());
			const auto second = state.Joints.find(description.Coupled[1].GetValue());
			if (first == state.Joints.end() || second == state.Joints.end())
				return MakeError(ErrorCode::InvalidArgument, "a coupling names a joint that is not live ({} and {})", description.Coupled[0].GetValue(), description.Coupled[1].GetValue());
			const PhysicsJointType secondType = description.Type == PhysicsJointType::Gear ? PhysicsJointType::Hinge : PhysicsJointType::Slider;
			if (first->second.Type != PhysicsJointType::Hinge || second->second.Type != secondType)
			{
				return MakeError(ErrorCode::InvalidArgument, "a {} couples a hinge and a {}", description.Type == PhysicsJointType::Gear ? "gear" : "rack and pinion",
					description.Type == PhysicsJointType::Gear ? "hinge" : "slider");
			}
			if (first == second)
				return MakeError(ErrorCode::InvalidArgument, "a coupling names joint {} twice", description.Coupled[0].GetValue());
			if (first->second.Body == second->second.Body)
				return MakeError(ErrorCode::InvalidArgument, "a coupling's two joints are on one body");
			const auto bodiesOf = [&state](const Detail::PhysicsJointRecord& joint, JPH::Body*& connected, JPH::Body*& body)
			{
				const JPH::BodyLockInterfaceNoLock& locks = state.System->GetBodyLockInterfaceNoLock();
				body = locks.TryGetBody(joint.Body);
				connected = joint.ConnectedBody.IsInvalid() ? &JPH::Body::sFixedToWorld : locks.TryGetBody(joint.ConnectedBody);
			};
			JPH::Body* connected1 = nullptr;
			JPH::Body* body1 = nullptr;
			JPH::Body* connected2 = nullptr;
			JPH::Body* body2 = nullptr;
			bodiesOf(first->second, connected1, body1);
			bodiesOf(second->second, connected2, body2);
			ENGINE_CORE_VERIFY(connected1 != nullptr && body1 != nullptr && connected2 != nullptr && body2 != nullptr, "a live joint's bodies are live");
			record.Coupling = CreateScope<Detail::PhysicsJointCoupling>(Utils::MakeCoupledJoint(first->second, *connected1, *body1),
				Utils::MakeCoupledJoint(second->second, *connected2, *body2), description.Settings.Coupling.Ratio, description.Phase);
			record.Coupling->SetEmbedded();
			record.Body = first->second.Body;
			record.ConnectedBody = second->second.Body;
		}
		else
		{
			JPH::Body* body = Utils::FindLiveBody(*state.System, description.Body);
			if (body == nullptr)
				return MakeError(ErrorCode::InvalidArgument, "the joint's body 0x{:08x} names no live body of this world", description.Body.GetValue());
			JPH::Body* connected = &JPH::Body::sFixedToWorld;
			if (description.ConnectedBody.IsValid())
			{
				connected = Utils::FindLiveBody(*state.System, description.ConnectedBody);
				if (connected == nullptr)
					return MakeError(ErrorCode::InvalidArgument, "the connected body 0x{:08x} names no live body of this world", description.ConnectedBody.GetValue());
				if (connected == body)
					return MakeError(ErrorCode::InvalidArgument, "a joint joins two bodies, and both of its ends are 0x{:08x}", description.Body.GetValue());
			}
			ENGINE_TRY(Utils::CheckFrame(description.Frame, description.Type, "joint's"));
			ENGINE_TRY(Utils::CheckFrame(description.ConnectedFrame, description.Type, "connected"));
			if (description.Type == PhysicsJointType::Path)
			{
				ENGINE_TRY(ValidatePhysicsJointPath(description.Path));
				record.Path = Utils::MakeHermitePath(description.Path);
				record.PathTable = Detail::PhysicsJointPathTable(description.Path);
			}
			if (description.Type == PhysicsJointType::Pulley)
			{
				for (const glm::vec3& point : description.FixedPoints)
				{
					if (!Detail::IsFinite(point) || !IsWithinPhysicsRange(point))
						return MakeError(ErrorCode::InvalidArgument, "a pulley's fixed point is not finite or beyond {} m", MaxPhysicsCoordinate);
				}
				const PhysicsJointPulleySettings& pulley = description.Settings.Pulley;
				record.PulleyMaxLength = pulley.MaxLength >= 0.0f ? pulley.MaxLength : Utils::GetPulleyLength(*connected, *body, description, pulley.Ratio);
				if (!(pulley.MinLength <= record.PulleyMaxLength))
				{
					return MakeError(ErrorCode::InvalidArgument, "a pulley's MinLength {} is above its MaxLength {} (its length now, for -1)", pulley.MinLength,
						record.PulleyMaxLength);
				}
			}
			record.Constraint = Utils::MakeConstraint(record, *connected, *body);
			record.Body = body->GetID();
			record.ConnectedBody = description.ConnectedBody.IsValid() ? connected->GetID() : JPH::BodyID();
		}

		Utils::ApplySettings(record);
		record.GetConstraint().SetConstraintPriority(description.Priority);
		state.System->AddConstraint(&record.GetConstraint());
		if (!record.Settings.CollideConnected && !record.ConnectedBody.IsInvalid())
		{
			state.JointedPairs.Add(record.Body, record.ConnectedBody);
			state.System->SetSimShapeFilter(&state.JointedPairFilter);
			Utils::RefreshContacts(*state.System, record.Body);
		}
		Utils::WakeJointBodies(*state.System, state.Joints, record);

		const JointHandle handle(state.NextJoint++);
		state.Joints.emplace(handle.GetValue(), std::move(record));
		return handle;
	}

	void PhysicsWorld::DestroyJoint(JointHandle joint)
	{
		State& state = *m_State;
		if (!state.Joints.contains(joint.GetValue()))
			return;
		// M69: every coupling that names it first.
		state.DestroyCouplingsOf(joint.GetValue());
		state.RemoveJoint(state.Joints.find(joint.GetValue()), true);
		state.System->SetSimShapeFilter(state.JointedPairs.IsEmpty() ? nullptr : &state.JointedPairFilter);
	}

	bool PhysicsWorld::IsJointValid(JointHandle joint) const
	{
		return m_State->Joints.contains(joint.GetValue());
	}

	Status PhysicsWorld::SetJointSettings(JointHandle joint, const PhysicsJointSettings& settings)
	{
		State& state = *m_State;
		const auto found = state.Joints.find(joint.GetValue());
		if (found == state.Joints.end())
			return MakeError(ErrorCode::InvalidArgument, "joint {} names no live joint of this world", joint.GetValue());
		Detail::PhysicsJointRecord& record = found->second;
		ENGINE_TRY(Utils::CheckSettings(record.Type, settings));
		// A pulley's MaxLength of -1 keeps the length it was formed at.
		const float pulleyMaxLength = settings.Pulley.MaxLength >= 0.0f ? settings.Pulley.MaxLength : record.PulleyMaxLength;
		if (record.Type == PhysicsJointType::Pulley && !(settings.Pulley.MinLength <= pulleyMaxLength))
			return MakeError(ErrorCode::InvalidArgument, "a pulley's MinLength {} is above its MaxLength {}", settings.Pulley.MinLength, pulleyMaxLength);

		if (!record.ConnectedBody.IsInvalid() && settings.CollideConnected != record.Settings.CollideConnected)
		{
			if (settings.CollideConnected)
				state.JointedPairs.Remove(record.Body, record.ConnectedBody);
			else
				state.JointedPairs.Add(record.Body, record.ConnectedBody);
			state.System->SetSimShapeFilter(state.JointedPairs.IsEmpty() ? nullptr : &state.JointedPairFilter);
			Utils::RefreshContacts(*state.System, record.Body);
		}
		const bool remake = Utils::NeedsRemake(record.Type, record.Settings, settings);
		if (record.Coupling != nullptr && settings.Coupling.Ratio != record.Settings.Coupling.Ratio)
			record.Coupling->SetRatio(settings.Coupling.Ratio);
		record.Settings = settings;
		record.PulleyMaxLength = record.Type == PhysicsJointType::Pulley ? pulleyMaxLength : record.PulleyMaxLength;
		if (remake)
		{
			// M69: Jolt fixes this at construction: the constraint is made again on the same handle and priority (a path
			// attaches again at the point nearest its anchor, from the fraction it rides at as the hint).
			const JPH::TwoBodyConstraint& old = record.GetTwoBodyConstraint();
			JPH::Body* connected = old.GetBody1();
			JPH::Body* body = old.GetBody2();
			const uint32_t priority = old.GetConstraintPriority();
			if (record.Type == PhysicsJointType::Path)
				record.Description.Path.Fraction = static_cast<const JPH::PathConstraint&>(old).GetPathFraction();
			record.Description.Settings = settings;
			state.System->RemoveConstraint(record.Constraint.GetPtr());
			record.Constraint = Utils::MakeConstraint(record, *connected, *body);
			record.Constraint->SetConstraintPriority(priority);
			state.System->AddConstraint(record.Constraint.GetPtr());
		}
		Utils::ApplySettings(record);
		Utils::WakeJointBodies(*state.System, state.Joints, record);
		return {};
	}

	void PhysicsWorld::SetJointPriority(JointHandle joint, uint32_t priority)
	{
		if (const auto found = m_State->Joints.find(joint.GetValue()); found != m_State->Joints.end())
			found->second.GetConstraint().SetConstraintPriority(priority);
	}

	PhysicsJointState PhysicsWorld::GetJointState(JointHandle joint) const
	{
		const State& state = *m_State;
		const auto found = state.Joints.find(joint.GetValue());
		if (found == state.Joints.end())
			return {};
		const Detail::PhysicsJointRecord& record = found->second;
		PhysicsJointState reading;

		if (record.Coupling != nullptr)
		{
			// M69: the coupling's error and load; its points are its joints' points on their bodies.
			reading.Value = record.Coupling->MeasureError();
			const float load = record.Coupling->GetLoad(state.CollisionStepDelta);
			if (record.Coupling->IsRack())
				reading.Force = load;
			else
				reading.Torque = load;
			const auto pointOf = [&state](JointHandle coupled)
			{
				const auto joint = state.Joints.find(coupled.GetValue());
				if (joint == state.Joints.end())
					return glm::vec3(0.0f);
				const JPH::TwoBodyConstraint& constraint = joint->second.GetTwoBodyConstraint();
				return Detail::ToGlm((constraint.GetBody2()->GetCenterOfMassTransform() * constraint.GetConstraintToBody2Matrix()).GetTranslation());
			};
			reading.Point = pointOf(record.Description.Coupled[0]);
			reading.ConnectedPoint = pointOf(record.Description.Coupled[1]);
			return reading;
		}

		const JPH::TwoBodyConstraint& constraint = record.GetTwoBodyConstraint();
		float linear = 0.0f;
		float angular = 0.0f;
		// The frames where the bodies hold them now (Jolt's constraint-to-body matrices are relative to the centres of mass).
		const JPH::Mat44 connectedFrame = constraint.GetBody1()->GetCenterOfMassTransform() * constraint.GetConstraintToBody1Matrix();
		const JPH::Mat44 bodyFrame = constraint.GetBody2()->GetCenterOfMassTransform() * constraint.GetConstraintToBody2Matrix();
		reading.Point = Detail::ToGlm(bodyFrame.GetTranslation());
		reading.ConnectedPoint = Detail::ToGlm(connectedFrame.GetTranslation());
		switch (record.Type)
		{
			case PhysicsJointType::Hinge:
			case PhysicsJointType::Slider:
			case PhysicsJointType::SwingTwist:
			case PhysicsJointType::Cone:
			case PhysicsJointType::SixDof:
				reading.Axis = Detail::ToGlm(connectedFrame.GetAxisX().Normalized());
				break;
			default:
				break;
		}
		switch (record.Type)
		{
			case PhysicsJointType::Hinge:
			{
				const auto& hinge = static_cast<const JPH::HingeConstraint&>(constraint);
				reading.Value = hinge.GetCurrentAngle();
				linear = hinge.GetTotalLambdaPosition().Length();
				const JPH::Vector<2> rotation = hinge.GetTotalLambdaRotation();
				angular = Utils::GetLength(rotation[0], rotation[1], hinge.GetTotalLambdaRotationLimits());
				break;
			}
			case PhysicsJointType::Slider:
			{
				const auto& slider = static_cast<const JPH::SliderConstraint&>(constraint);
				reading.Value = slider.GetCurrentPosition();
				const JPH::Vector<2> position = slider.GetTotalLambdaPosition();
				linear = Utils::GetLength(position[0], position[1], slider.GetTotalLambdaPositionLimits());
				angular = slider.GetTotalLambdaRotation().Length();
				break;
			}
			case PhysicsJointType::Distance:
			{
				const auto& distance = static_cast<const JPH::DistanceConstraint&>(constraint);
				reading.Value = (bodyFrame.GetTranslation() - connectedFrame.GetTranslation()).Length();
				linear = std::abs(distance.GetTotalLambdaPosition());
				break;
			}
			case PhysicsJointType::Fixed:
			{
				const auto& fixed = static_cast<const JPH::FixedConstraint&>(constraint);
				linear = fixed.GetTotalLambdaPosition().Length();
				angular = fixed.GetTotalLambdaRotation().Length();
				break;
			}
			case PhysicsJointType::Point:
				linear = static_cast<const JPH::PointConstraint&>(constraint).GetTotalLambdaPosition().Length();
				break;
			case PhysicsJointType::SwingTwist:
			{
				const auto& swingTwist = static_cast<const JPH::SwingTwistConstraint&>(constraint);
				const glm::vec3 split = Utils::SplitSwingTwist(swingTwist.GetRotationInConstraintSpace());
				reading.Twist = split.x;
				reading.Swing = glm::vec2(split.y, split.z);
				linear = swingTwist.GetTotalLambdaPosition().Length();
				angular = Utils::GetLength(swingTwist.GetTotalLambdaTwist(), swingTwist.GetTotalLambdaSwingY(), swingTwist.GetTotalLambdaSwingZ());
				break;
			}
			case PhysicsJointType::Cone:
			{
				const auto& cone = static_cast<const JPH::ConeConstraint&>(constraint);
				const float cosine = std::clamp(connectedFrame.GetAxisX().Normalized().Dot(bodyFrame.GetAxisX().Normalized()), -1.0f, 1.0f);
				reading.Value = JPH::ACos(cosine);
				linear = cone.GetTotalLambdaPosition().Length();
				angular = std::abs(cone.GetTotalLambdaRotation());
				break;
			}
			case PhysicsJointType::SixDof:
			{
				const auto& sixDof = static_cast<const JPH::SixDOFConstraint&>(constraint);
				reading.Translation = Detail::ToGlm(connectedFrame.Inversed3x3().Multiply3x3(bodyFrame.GetTranslation() - connectedFrame.GetTranslation()));
				reading.Rotation = Utils::SplitSwingTwist(sixDof.GetRotationInConstraintSpace());
				reading.Twist = reading.Rotation.x;
				reading.Swing = glm::vec2(reading.Rotation.y, reading.Rotation.z);
				linear = sixDof.GetTotalLambdaPosition().Length();
				angular = sixDof.GetTotalLambdaRotation().Length();
				break;
			}
			case PhysicsJointType::Path:
			{
				const auto& path = static_cast<const JPH::PathConstraint&>(constraint);
				reading.PathFraction = path.GetPathFraction();
				reading.PathLength = record.PathTable.GetLength();
				reading.Value = record.PathTable.ToMetres(reading.PathFraction);
				// The path point it rides at, in world space.
				JPH::Vec3 position;
				JPH::Vec3 tangent;
				JPH::Vec3 normal;
				JPH::Vec3 binormal;
				path.GetPath()->GetPointOnPath(reading.PathFraction, position, tangent, normal, binormal);
				reading.ConnectedPoint = Detail::ToGlm(connectedFrame * position);
				const JPH::Vector<2> position2 = path.GetTotalLambdaPosition();
				linear = Utils::GetLength(position2[0], position2[1], path.GetTotalLambdaPositionLimits());
				const JPH::Vector<2> hinge = path.GetTotalLambdaRotationHinge();
				angular = std::max(Utils::GetLength(hinge[0], hinge[1], 0.0f), path.GetTotalLambdaRotation().Length());
				break;
			}
			case PhysicsJointType::Pulley:
			{
				const auto& pulley = static_cast<const JPH::PulleyConstraint&>(constraint);
				reading.Value = Utils::GetPulleyLength(*constraint.GetBody1(), *constraint.GetBody2(), record.Description, record.Settings.Pulley.Ratio);
				linear = std::abs(pulley.GetTotalLambdaPosition());
				break;
			}
			case PhysicsJointType::Gear:
			case PhysicsJointType::RackAndPinion:
				break;
		}
		if (state.CollisionStepDelta > 0.0f)
		{
			reading.Force = linear / state.CollisionStepDelta;
			reading.Torque = angular / state.CollisionStepDelta;
		}
		return reading;
	}

	uint32_t PhysicsWorld::GetJointCount() const
	{
		return static_cast<uint32_t>(m_State->Joints.size());
	}

	PhysicsJointCouplingPhase PhysicsWorld::GetJointCouplingPhase(JointHandle joint) const
	{
		const auto found = m_State->Joints.find(joint.GetValue());
		if (found == m_State->Joints.end() || found->second.Coupling == nullptr)
			return {};
		return found->second.Coupling->GetPhase();
	}

}
