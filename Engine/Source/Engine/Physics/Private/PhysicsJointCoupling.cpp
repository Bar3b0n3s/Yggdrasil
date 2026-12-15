#include "EnginePCH.h"
#include "Engine/Physics/Private/PhysicsJointCoupling.h"

#include "Engine/Core/Assert.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyManager.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/IslandBuilder.h>
#include <Jolt/Physics/LargeIslandSplitter.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Engine {

	namespace {

		// The base settings Jolt's Constraint is made from: enabled, priority 0 and no step overrides (the world sets them
		// after creation, as for every joint).
		class CouplingBaseSettings final : public JPH::ConstraintSettings
		{
		public:
			CouplingBaseSettings() = default;
		};

	}

	namespace Utils {

		constexpr double TwoPi = 2.0 * std::numbers::pi;
		// The most whole turns one unwrap may add: far beyond any speed a step reaches, and small enough that the count and
		// the double error term stay exact (Docs/Decisions/0093-m69-joints-ii.md decision 3C).
		constexpr double MaxTurnsPerUnwrap = 1.0e9;

		// The whole turns that put `angle` (wrapped, radians) nearest `predicted` (an angle near the last wrapped one, radians,
		// relative to the same count): round((predicted - angle) / 2 pi), by floor (exact, no CRT transcendental, §9.1).
		[[nodiscard]] static int64_t NearestTurns(double predicted, float angle)
		{
			const double turns = std::floor((predicted - static_cast<double>(angle)) / TwoPi + 0.5);
			return static_cast<int64_t>(std::clamp(turns, -MaxTurnsPerUnwrap, MaxTurnsPerUnwrap));
		}

		// The hinge's angle as JPH::HingeConstraint::GetCurrentAngle measures it, radians in (-pi, pi].
		[[nodiscard]] static float MeasureHingeAngle(const Detail::PhysicsCoupledJoint& joint)
		{
			const JPH::Quat rotation1 = joint.Body1->GetRotation();
			const JPH::Quat difference = joint.Body2->GetRotation() * joint.InvInitialOrientation * rotation1.Conjugated();
			return difference.GetRotationAngle(rotation1 * joint.LocalAxis1);
		}

		// The slider's position as JPH::SliderConstraint::GetCurrentPosition measures it, metres.
		[[nodiscard]] static float MeasureSliderPosition(const Detail::PhysicsCoupledJoint& joint)
		{
			const JPH::Quat rotation1 = joint.Body1->GetRotation();
			const JPH::Vec3 r1 = rotation1 * joint.LocalPoint1;
			const JPH::Vec3 r2 = joint.Body2->GetRotation() * joint.LocalPoint2;
			const JPH::Vec3 u = JPH::Vec3(joint.Body2->GetCenterOfMassPosition() - joint.Body1->GetCenterOfMassPosition()) + r2 - r1;
			return u.Dot(rotation1 * joint.LocalAxis1);
		}

		[[nodiscard]] static float MeasureJoint(const Detail::PhysicsCoupledJoint& joint)
		{
			return joint.IsSlider ? MeasureSliderPosition(joint) : MeasureHingeAngle(joint);
		}

		[[nodiscard]] static bool IsWorld(const JPH::Body* body)
		{
			return body == &JPH::Body::sFixedToWorld;
		}

		// `body`'s angular velocity as Jolt will integrate it: a Dynamic body's clamped to its MaxAngularVelocity as
		// MotionProperties::ClampAngularVelocity clamps it in the integration job, after the velocity steps and before the
		// rotation is integrated (the same formula); any other body's as it is.
		[[nodiscard]] static JPH::Vec3 GetIntegratedAngularVelocity(const JPH::Body& body)
		{
			const JPH::Vec3 velocity = body.GetAngularVelocity();
			if (!body.IsDynamic())
				return velocity;
			const float maximum = body.GetMotionProperties()->GetMaxAngularVelocity();
			const float lengthSquared = velocity.LengthSq();
			return lengthSquared > maximum * maximum ? velocity * (maximum / std::sqrt(lengthSquared)) : velocity;
		}

	}

	namespace Detail {

		PhysicsJointCoupling::PhysicsJointCoupling(const PhysicsCoupledJoint& first, const PhysicsCoupledJoint& second, float ratio,
			const std::optional<PhysicsJointCouplingPhase>& phase)
			: JPH::Constraint(CouplingBaseSettings()), m_Joints{ first, second }, m_Ratio(ratio)
		{
			ENGINE_CORE_ASSERT(!first.IsSlider, "PhysicsJointCoupling: the first joint is a hinge");
			if (phase.has_value())
			{
				m_Phase = *phase;
				return;
			}
			m_Phase.Zero1 = Utils::MeasureJoint(m_Joints[0]);
			m_Phase.Zero2 = Utils::MeasureJoint(m_Joints[1]);
			m_Phase.Last1 = m_Phase.Zero1;
			m_Phase.Last2 = m_Phase.Zero2;
		}

		void PhysicsJointCoupling::NotifyShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass)
		{
			// A slider's points are relative to the centres of mass, as Jolt's own slider keeps them; a hinge's angle reads
			// rotations alone.
			for (PhysicsCoupledJoint& joint : m_Joints)
			{
				if (!joint.IsSlider)
					continue;
				if (joint.Body1->GetID() == body)
					joint.LocalPoint1 -= deltaCenterOfMass;
				else if (joint.Body2->GetID() == body)
					joint.LocalPoint2 -= deltaCenterOfMass;
			}
		}

		void PhysicsJointCoupling::ResetWarmStart()
		{
			m_TotalLambda = 0.0f;
		}

		bool PhysicsJointCoupling::IsActive() const
		{
			// Jolt's two-body rule over every body: enabled, one of its bodies awake and one of them Dynamic.
			if (!JPH::Constraint::IsActive())
				return false;
			std::array<JPH::Body*, 4> bodies{};
			const uint32_t count = CollectBodies(bodies);
			bool anyActive = false;
			bool anyDynamic = false;
			for (uint32_t index = 0; index < count; ++index)
			{
				anyActive = anyActive || bodies[index]->IsActive();
				anyDynamic = anyDynamic || bodies[index]->IsDynamic();
			}
			return anyActive && anyDynamic;
		}

		float PhysicsJointCoupling::GetSecondFactor() const
		{
			if (m_Joints[1].IsSlider)
				return -static_cast<float>(Utils::TwoPi) / m_Ratio;
			return -m_Ratio;
		}

		uint32_t PhysicsJointCoupling::CollectBodies(std::array<JPH::Body*, 4>& bodies) const
		{
			uint32_t count = 0;
			for (const PhysicsCoupledJoint& joint : m_Joints)
			{
				for (JPH::Body* body : { joint.Body2, joint.Body1 })
				{
					if (Utils::IsWorld(body) || std::find(bodies.begin(), bodies.begin() + count, body) != bodies.begin() + count)
						continue;
					bodies[count++] = body;
				}
			}
			return count;
		}

		void PhysicsJointCoupling::CalculateTerms()
		{
			std::array<JPH::Body*, 4> bodies{};
			m_TermCount = CollectBodies(bodies);
			for (uint32_t index = 0; index < m_TermCount; ++index)
				m_Terms[index] = BodyTerm{ .Body = bodies[index] };
			const auto term = [this](const JPH::Body* body) -> BodyTerm*
			{
				for (uint32_t index = 0; index < m_TermCount; ++index)
				{
					if (m_Terms[index].Body == body)
						return &m_Terms[index];
				}
				return nullptr; // the world
			};

			// C' = (w2 - w1) . a for the hinge, times 1, plus the second joint's rate times GetSecondFactor(): each body's share
			// summed onto the body, so a body that appears twice is one body of the effective mass (decision 3C).
			const std::array<float, 2> factors = { 1.0f, GetSecondFactor() };
			for (size_t jointIndex = 0; jointIndex < m_Joints.size(); ++jointIndex)
			{
				const PhysicsCoupledJoint& joint = m_Joints[jointIndex];
				const float factor = factors[jointIndex];
				BodyTerm* term1 = term(joint.Body1);
				BodyTerm* term2 = term(joint.Body2);
				const JPH::Quat rotation1 = joint.Body1->GetRotation();
				const JPH::Vec3 axis = rotation1 * joint.LocalAxis1;
				if (!joint.IsSlider)
				{
					if (term2 != nullptr)
						term2->Angular += factor * axis;
					if (term1 != nullptr)
						term1->Angular -= factor * axis;
					continue;
				}
				// The slider's rate: d/dt ((x2 + r2 - x1 - r1) . n) with n turning with body 1 (SliderConstraint's position).
				const JPH::Vec3 r1 = rotation1 * joint.LocalPoint1;
				const JPH::Vec3 r2 = joint.Body2->GetRotation() * joint.LocalPoint2;
				const JPH::Vec3 u = JPH::Vec3(joint.Body2->GetCenterOfMassPosition() - joint.Body1->GetCenterOfMassPosition()) + r2 - r1;
				if (term2 != nullptr)
				{
					term2->Linear += factor * axis;
					term2->Angular += factor * r2.Cross(axis);
				}
				if (term1 != nullptr)
				{
					term1->Linear -= factor * axis;
					term1->Angular -= factor * (r1 + u).Cross(axis);
				}
			}

			float inverseEffectiveMass = 0.0f;
			for (uint32_t index = 0; index < m_TermCount; ++index)
			{
				BodyTerm& entry = m_Terms[index];
				if (!entry.Body->IsDynamic())
					continue;
				const JPH::MotionProperties& motion = *entry.Body->GetMotionProperties();
				entry.InverseMassLinear = motion.GetInverseMass() * motion.LockTranslation(entry.Linear);
				entry.InverseInertiaAngular = motion.MultiplyWorldSpaceInverseInertiaByVector(entry.Body->GetRotation(), entry.Angular);
				inverseEffectiveMass += entry.Linear.Dot(entry.InverseMassLinear) + entry.Angular.Dot(entry.InverseInertiaAngular);
			}
			m_EffectiveMass = inverseEffectiveMass > 0.0f ? 1.0f / inverseEffectiveMass : 0.0f;
		}

		float PhysicsJointCoupling::CalculateError(float reading1, int64_t turns1, float reading2, int64_t turns2) const
		{
			// The whole turns in double from the integer counts, never reduced modulo a turn: the double's rounding of the turn
			// terms stays below the float error's precision for counts up to about 2^29 turns, far beyond any loop a session runs.
			const double ratio = static_cast<double>(m_Ratio);
			const double angle1 = static_cast<double>(reading1 - m_Phase.Zero1) + Utils::TwoPi * static_cast<double>(turns1);
			if (m_Joints[1].IsSlider)
			{
				// Rack and pinion: the pinion's angle against 2 pi / MetresPerTurn times the rack's travel.
				const double travel = static_cast<double>(reading2 - m_Phase.Zero2);
				return static_cast<float>(angle1 - Utils::TwoPi * travel / ratio);
			}
			const double angle2 = static_cast<double>(reading2 - m_Phase.Zero2) + Utils::TwoPi * static_cast<double>(turns2);
			return static_cast<float>(angle1 - ratio * angle2);
		}

		void PhysicsJointCoupling::SetupVelocityConstraint(float /*deltaTime*/)
		{
			// Positions only (Jolt's setup runs beside the job that applies forces to the velocities).
			const float reading1 = Utils::MeasureJoint(m_Joints[0]);
			const float reading2 = Utils::MeasureJoint(m_Joints[1]);
			if (m_Phase.Remesh)
			{
				// It meshes where its joints are now (a placed body, a changed ratio).
				m_Phase.Zero1 = reading1;
				m_Phase.Zero2 = reading2;
				m_Phase.Turns1 = 0;
				m_Phase.Turns2 = 0;
				m_Phase.Remesh = false;
			}
			else
			{
				// Nothing moved the bodies since the last position iteration counted them, so the branch nearest it is the turn.
				m_Phase.Turns1 += Utils::NearestTurns(m_Phase.Last1, reading1);
				if (!m_Joints[1].IsSlider)
					m_Phase.Turns2 += Utils::NearestTurns(m_Phase.Last2, reading2);
			}
			m_Phase.Last1 = reading1;
			m_Phase.Last2 = reading2;
			m_StepTurns = { m_Phase.Turns1, m_Phase.Turns2 };
			m_StepAngle = { reading1, reading2 };
			m_StepVelocity = { 0.0f, 0.0f };
			CalculateTerms();
		}

		void PhysicsJointCoupling::WarmStartVelocityConstraint(float warmStartImpulseRatio)
		{
			m_TotalLambda *= warmStartImpulseRatio;
			if (m_TotalLambda == 0.0f)
				return;
			for (uint32_t index = 0; index < m_TermCount; ++index)
			{
				BodyTerm& entry = m_Terms[index];
				if (!entry.Body->IsDynamic())
					continue;
				JPH::MotionProperties& motion = *entry.Body->GetMotionProperties();
				motion.AddLinearVelocityStep(m_TotalLambda * entry.InverseMassLinear);
				motion.AddAngularVelocityStep(m_TotalLambda * entry.InverseInertiaAngular);
			}
		}

		bool PhysicsJointCoupling::SolveVelocityConstraint(float /*deltaTime*/)
		{
			bool applied = false;
			if (m_EffectiveMass != 0.0f)
			{
				float rate = 0.0f;
				for (uint32_t index = 0; index < m_TermCount; ++index)
				{
					const BodyTerm& entry = m_Terms[index];
					rate += entry.Linear.Dot(entry.Body->GetLinearVelocity()) + entry.Angular.Dot(entry.Body->GetAngularVelocity());
				}
				const float lambda = -m_EffectiveMass * rate;
				if (lambda != 0.0f)
				{
					m_TotalLambda += lambda;
					for (uint32_t index = 0; index < m_TermCount; ++index)
					{
						BodyTerm& entry = m_Terms[index];
						if (!entry.Body->IsDynamic())
							continue;
						JPH::MotionProperties& motion = *entry.Body->GetMotionProperties();
						motion.AddLinearVelocityStep(lambda * entry.InverseMassLinear);
						motion.AddAngularVelocityStep(lambda * entry.InverseInertiaAngular);
					}
					applied = true;
				}
			}
			// Each hinge's relative angular velocity about its axis now, as the integration will turn its bodies (each clamped to
			// its MaxAngularVelocity first): the position iterations' prediction of its turn over the step (velocities are
			// readable only here). The solve's own velocity would mispredict a body its clamp holds back by a whole turn.
			for (size_t jointIndex = 0; jointIndex < m_Joints.size(); ++jointIndex)
			{
				const PhysicsCoupledJoint& joint = m_Joints[jointIndex];
				if (joint.IsSlider)
					continue;
				const JPH::Vec3 axis = joint.Body1->GetRotation() * joint.LocalAxis1;
				m_StepVelocity[jointIndex] = (Utils::GetIntegratedAngularVelocity(*joint.Body2) - Utils::GetIntegratedAngularVelocity(*joint.Body1)).Dot(axis);
			}
			return applied;
		}

		bool PhysicsJointCoupling::SolvePositionConstraint(float deltaTime, float baumgarte)
		{
			// The integrated pose's readings, each hinge on the branch nearest the setup's angle plus its velocity over the step:
			// committed, so the next setup counts from the pose this step ends at.
			const float reading1 = Utils::MeasureJoint(m_Joints[0]);
			const float reading2 = Utils::MeasureJoint(m_Joints[1]);
			const auto predicted = [this, deltaTime](size_t index)
			{
				return static_cast<double>(m_StepAngle[index]) + static_cast<double>(m_StepVelocity[index]) * static_cast<double>(deltaTime);
			};
			m_Phase.Turns1 = m_StepTurns[0] + Utils::NearestTurns(predicted(0), reading1);
			if (!m_Joints[1].IsSlider)
				m_Phase.Turns2 = m_StepTurns[1] + Utils::NearestTurns(predicted(1), reading2);
			m_Phase.Last1 = reading1;
			m_Phase.Last2 = reading2;

			const float error = CalculateError(reading1, m_Phase.Turns1, reading2, m_Phase.Turns2);
			if (error == 0.0f)
				return false;
			CalculateTerms();
			if (m_EffectiveMass == 0.0f)
				return false;
			// Baumgarte: lambda = -K^-1 beta C (Jolt's parts' rule, the step's 1 / dt cancelled by the position step's dt).
			const float lambda = -m_EffectiveMass * baumgarte * error;
			for (uint32_t index = 0; index < m_TermCount; ++index)
			{
				BodyTerm& entry = m_Terms[index];
				if (!entry.Body->IsDynamic())
					continue;
				entry.Body->AddPositionStep(lambda * entry.InverseMassLinear);
				entry.Body->AddRotationStep(lambda * entry.InverseInertiaAngular);
			}
			return true;
		}

		void PhysicsJointCoupling::BuildIslands(JPH::uint32 constraintIndex, JPH::IslandBuilder& builder, JPH::BodyManager& bodyManager)
		{
			std::array<JPH::Body*, 4> bodies{};
			const uint32_t count = CollectBodies(bodies);
			// Wake every Dynamic body (as Jolt's two-body constraints do), then link them all into one island.
			std::array<JPH::BodyID, 4> sleeping{};
			int sleepingCount = 0;
			for (uint32_t index = 0; index < count; ++index)
			{
				if (bodies[index]->IsDynamic() && !bodies[index]->IsActive())
					sleeping[static_cast<size_t>(sleepingCount++)] = bodies[index]->GetID();
			}
			if (sleepingCount > 0)
				bodyManager.ActivateBodies(sleeping.data(), sleepingCount);

			const JPH::Body* first = nullptr;
			for (uint32_t index = 0; index < count; ++index)
			{
				const JPH::Body* body = bodies[index];
				if (!body->IsDynamic())
					continue;
				if (first == nullptr)
					first = body;
				else
					builder.LinkBodies(first->GetIndexInActiveBodiesInternal(), body->GetIndexInActiveBodiesInternal());
			}
			ENGINE_CORE_ASSERT(first != nullptr, "PhysicsJointCoupling: an active coupling has a Dynamic body");
			if (first != nullptr)
				builder.LinkConstraint(constraintIndex, first->GetIndexInActiveBodiesInternal());
		}

		JPH::uint PhysicsJointCoupling::BuildIslandSplits(JPH::LargeIslandSplitter& splitter) const
		{
			std::array<JPH::Body*, 4> bodies{};
			const uint32_t count = CollectBodies(bodies);
			if (count == 2)
				return splitter.AssignSplit(bodies[0], bodies[1]);
			// Three or four bodies: one thread solves it (Jolt's VehicleConstraint does the same).
			JPH::uint split = 0;
			for (uint32_t index = 0; index < count; ++index)
				split = splitter.AssignToNonParallelSplit(bodies[index]);
			return split;
		}

#ifdef JPH_DEBUG_RENDERER
		void PhysicsJointCoupling::DrawConstraint(JPH::DebugRenderer* /*renderer*/) const
		{
			// The engine draws its joints itself (Scene/JointDebugDraw.h); Jolt's debug renderer is never used.
		}
#endif

		JPH::Ref<JPH::ConstraintSettings> PhysicsJointCoupling::GetConstraintSettings() const
		{
			return nullptr;
		}

		void PhysicsJointCoupling::SetRatio(float ratio)
		{
			m_Ratio = ratio;
			m_Phase.Remesh = true;
		}

		bool PhysicsJointCoupling::HasBody(const JPH::BodyID& body) const
		{
			for (const PhysicsCoupledJoint& joint : m_Joints)
			{
				if ((!Utils::IsWorld(joint.Body1) && joint.Body1->GetID() == body) || joint.Body2->GetID() == body)
					return true;
			}
			return false;
		}

		float PhysicsJointCoupling::MeasureError() const
		{
			if (m_Phase.Remesh)
				return 0.0f;
			const float reading1 = Utils::MeasureJoint(m_Joints[0]);
			const float reading2 = Utils::MeasureJoint(m_Joints[1]);
			const int64_t turns1 = m_Phase.Turns1 + Utils::NearestTurns(m_Phase.Last1, reading1);
			const int64_t turns2 = m_Joints[1].IsSlider ? 0 : m_Phase.Turns2 + Utils::NearestTurns(m_Phase.Last2, reading2);
			const float error = CalculateError(reading1, turns1, reading2, turns2);
			// A rack's error in metres: the pinion's travel at MetresPerTurn less the rack's.
			return m_Joints[1].IsSlider ? error * m_Ratio / static_cast<float>(Utils::TwoPi) : error;
		}

		float PhysicsJointCoupling::GetLoad(float collisionStepDelta) const
		{
			if (!(collisionStepDelta > 0.0f))
				return 0.0f;
			// The impulse acts on the first hinge with factor 1 (a torque) and on a rack with factor 2 pi / MetresPerTurn (a force).
			const float scale = m_Joints[1].IsSlider ? std::abs(GetSecondFactor()) : 1.0f;
			return std::abs(m_TotalLambda) * scale / collisionStepDelta;
		}

	}

}
