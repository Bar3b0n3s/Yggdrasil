#include "EnginePCH.h"
#include "Engine/Physics/Private/PhysicsRopeConstraint.h"

#include "Engine/Core/Assert.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyManager.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/IslandBuilder.h>
#include <Jolt/Physics/LargeIslandSplitter.h>

#include <algorithm>
#include <cmath>

namespace Engine::Detail {

	namespace {

		// A segment shorter than this keeps its last direction, so no division by zero reaches Debug's floating-point traps.
		constexpr float MinSegmentLength = 1.0e-6f;

		// The point's arm from its body's centre of mass, world space (none on the fixed body, whose point is world space).
		[[nodiscard]] JPH::Vec3 GetArm(const RopePathPoint& point)
		{
			if (point.Body == &JPH::Body::sFixedToWorld)
				return JPH::Vec3::sZero();
			return point.Body->GetRotation() * point.LocalPoint;
		}

		// The vector from `from` to `to`: the difference of their bodies' centres of mass (the fixed body's point standing for
		// its own) plus the difference of their arms. Two nearby centres far from the origin subtract exactly, so only small
		// vectors are rounded: the path's segments keep their precision at the map's corner.
		[[nodiscard]] JPH::Vec3 GetSegmentDelta(const RopePathPoint& from, const RopePathPoint& to)
		{
			const auto centre = [](const RopePathPoint& point)
			{
				return point.Body == &JPH::Body::sFixedToWorld ? point.LocalPoint : JPH::Vec3(point.Body->GetCenterOfMassPosition());
			};
			return (centre(to) - centre(from)) + (GetArm(to) - GetArm(from));
		}

		void AddUnique(std::vector<JPH::Body*>& bodies, JPH::Body* body)
		{
			if (std::find(bodies.begin(), bodies.end(), body) == bodies.end())
				bodies.push_back(body);
		}

	}

	RopeConstraint::RopeConstraint(const JPH::ConstraintSettings& settings, const RopePathPoint& start, const RopePathPoint& end, float length, float stiffness,
		float dampingRatio)
		: JPH::Constraint(settings)
	{
		m_UnreadSettings.SetEmbedded();
		SetPath(start, end, {});
		SetMaterial(length, stiffness, dampingRatio);
	}

	void RopeConstraint::SetPath(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs)
	{
		ENGINE_CORE_ASSERT(start.Body != nullptr && end.Body != nullptr, "RopeConstraint::SetPath: a path's ends need bodies");
		m_Start = start;
		m_End = end;
		m_Runs.assign(runs.begin(), runs.end());
		m_Directions.resize(m_Runs.size() + 1, JPH::Vec3(0.0f, -1.0f, 0.0f));
		m_Rows.clear();
	}

	void RopeConstraint::SetMaterial(float length, float stiffness, float dampingRatio)
	{
		m_Length = length;
		m_Stiffness = stiffness;
		m_DampingRatio = dampingRatio;
	}

	void RopeConstraint::ComputeSegmentDeltas(std::vector<JPH::Vec3>& deltas) const
	{
		const size_t segments = m_Runs.size() + 1;
		deltas.resize(segments);
		for (size_t segment = 0; segment < segments; ++segment)
		{
			const RopePathPoint& from = segment == 0 ? m_Start : m_Runs[segment - 1].Exit;
			const RopePathPoint& to = segment + 1 == segments ? m_End : m_Runs[segment].Entry;
			deltas[segment] = GetSegmentDelta(from, to);
		}
	}

	float RopeConstraint::ComputePathLength() const
	{
		std::vector<JPH::Vec3> deltas;
		ComputeSegmentDeltas(deltas);
		float length = 0.0f;
		for (const JPH::Vec3& delta : deltas)
			length += delta.Length();
		for (const RopePathRun& run : m_Runs)
			length += run.Arc;
		return length;
	}

	float RopeConstraint::GetStartImpulse() const
	{
		return m_Rows.empty() ? 0.0f : -m_Rows.front().TotalLambda;
	}

	float RopeConstraint::GetMaxImpulse() const
	{
		// A row's segments carry w_k lambda; every weight is 1 while the path holds one row.
		float largest = 0.0f;
		for (const Row& row : m_Rows)
			largest = std::max(largest, -row.TotalLambda);
		return largest;
	}

	bool RopeConstraint::IsActive() const
	{
		if (!JPH::Constraint::IsActive())
			return false;
		bool anyActive = false;
		bool anyDynamic = false;
		const auto visit = [&anyActive, &anyDynamic](const JPH::Body* body)
		{
			anyActive = anyActive || body->IsActive();
			anyDynamic = anyDynamic || body->IsDynamic();
		};
		visit(m_Start.Body);
		visit(m_End.Body);
		for (const RopePathRun& run : m_Runs)
			visit(run.Entry.Body);
		return anyActive && anyDynamic;
	}

	void RopeConstraint::NotifyShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass)
	{
		const auto move = [&body, deltaCenterOfMass](RopePathPoint& point)
		{
			if (point.Body->GetID() == body)
				point.LocalPoint -= deltaCenterOfMass;
		};
		move(m_Start);
		move(m_End);
		for (RopePathRun& run : m_Runs)
		{
			move(run.Entry);
			move(run.Exit);
		}
	}

	void RopeConstraint::ResetWarmStart()
	{
		for (Row& row : m_Rows)
			row.TotalLambda = 0.0f;
	}

	void RopeConstraint::AddEntry(Row& row, JPH::Body& body, JPH::Vec3Arg arm, JPH::Vec3Arg direction, float weight)
	{
		if (body.IsStatic())
			return;
		const JPH::Vec3 linear = direction * weight;
		const JPH::Vec3 angular = arm.Cross(linear);
		for (Entry& entry : row.Entries)
		{
			if (entry.Body == &body)
			{
				entry.Linear += linear;
				entry.Angular += angular;
				return;
			}
		}
		row.Entries.push_back(Entry{ .Body = &body, .Linear = linear, .Angular = angular });
	}

	void RopeConstraint::SetupVelocityConstraint(float deltaTime)
	{
		std::vector<JPH::Vec3> deltas;
		ComputeSegmentDeltas(deltas);
		const size_t segments = m_Runs.size() + 1;
		m_Directions.resize(segments, JPH::Vec3(0.0f, -1.0f, 0.0f));
		std::vector<float> lengths(segments, 0.0f);
		for (size_t segment = 0; segment < segments; ++segment)
		{
			const JPH::Vec3 delta = deltas[segment];
			const float length = delta.Length();
			lengths[segment] = length;
			if (length > MinSegmentLength)
				m_Directions[segment] = delta / length;
		}
		m_StartDirection = m_Directions.front();
		m_EndDirection = -m_Directions.back();

		// The previous rows' impulses carry over as the warm start when the rows keep their layout.
		std::vector<float> previous;
		previous.reserve(m_Rows.size());
		for (const Row& row : m_Rows)
			previous.push_back(row.TotalLambda);
		m_Rows.clear();

		// One row over every segment, each weighing 1: a path whose runs all slide without friction.
		Row row;
		float pathLength = 0.0f;
		for (size_t segment = 0; segment < segments; ++segment)
		{
			const RopePathPoint& from = segment == 0 ? m_Start : m_Runs[segment - 1].Exit;
			const RopePathPoint& to = segment + 1 == segments ? m_End : m_Runs[segment].Entry;
			AddEntry(row, *to.Body, GetArm(to), m_Directions[segment], 1.0f);
			AddEntry(row, *from.Body, GetArm(from), -m_Directions[segment], 1.0f);
			pathLength += lengths[segment];
		}
		for (const RopePathRun& run : m_Runs)
			pathLength += run.Arc;

		float inverseEffectiveMass = 0.0f;
		for (Entry& entry : row.Entries)
		{
			if (!entry.Body->IsDynamic())
				continue;
			const JPH::MotionProperties& motion = *entry.Body->GetMotionPropertiesUnchecked();
			entry.InverseInertiaAngular = motion.MultiplyWorldSpaceInverseInertiaByVector(entry.Body->GetRotation(), entry.Angular);
			inverseEffectiveMass += motion.GetInverseMass() * entry.Linear.LengthSq() + entry.InverseInertiaAngular.Dot(entry.Angular);
		}
		if (inverseEffectiveMass > 0.0f && m_Length > 0.0f)
		{
			// Catto's soft constraint (Jolt's SpringPart in stiffness mode): implicit, so stable at any stiffness and step.
			const float stiffness = m_Stiffness / m_Length;
			const float damping = 2.0f * m_DampingRatio * std::sqrt(stiffness / inverseEffectiveMass);
			const float error = pathLength - m_Length;
			row.Softness = 1.0f / (deltaTime * (damping + deltaTime * stiffness));
			row.Bias = deltaTime * stiffness * row.Softness * error;
			row.EffectiveMass = 1.0f / (inverseEffectiveMass + row.Softness);
			row.Active = true;
		}
		if (row.Active && previous.size() == 1)
			row.TotalLambda = previous.front();
		m_Rows.push_back(std::move(row));
	}

	void RopeConstraint::ApplyImpulse(const Row& row, float lambda)
	{
		for (const Entry& entry : row.Entries)
		{
			if (!entry.Body->IsDynamic())
				continue;
			JPH::MotionProperties& motion = *entry.Body->GetMotionPropertiesUnchecked();
			motion.AddLinearVelocityStep((lambda * motion.GetInverseMass()) * entry.Linear);
			motion.AddAngularVelocityStep(lambda * entry.InverseInertiaAngular);
		}
	}

	void RopeConstraint::WarmStartVelocityConstraint(float warmStartImpulseRatio)
	{
		for (Row& row : m_Rows)
		{
			if (!row.Active)
			{
				row.TotalLambda = 0.0f;
				continue;
			}
			row.TotalLambda *= warmStartImpulseRatio;
			ApplyImpulse(row, row.TotalLambda);
		}
	}

	bool RopeConstraint::SolveVelocityConstraint(float /*deltaTime*/)
	{
		bool applied = false;
		for (Row& row : m_Rows)
		{
			if (!row.Active)
				continue;
			float velocity = 0.0f;
			for (const Entry& entry : row.Entries)
			{
				const JPH::MotionProperties& motion = *entry.Body->GetMotionPropertiesUnchecked();
				velocity += entry.Linear.Dot(motion.GetLinearVelocity()) + entry.Angular.Dot(motion.GetAngularVelocity());
			}
			const float lambda = -row.EffectiveMass * (velocity + row.Softness * row.TotalLambda + row.Bias);
			const float total = std::min(row.TotalLambda + lambda, 0.0f);
			const float change = total - row.TotalLambda;
			row.TotalLambda = total;
			if (change != 0.0f)
			{
				ApplyImpulse(row, change);
				applied = true;
			}
		}
		return applied;
	}

	bool RopeConstraint::SolvePositionConstraint(float /*deltaTime*/, float /*baumgarte*/)
	{
		// Every row is soft: its spring closes its error, as Jolt's soft constraints skip the position step.
		return false;
	}

	void RopeConstraint::BuildIslands(uint32_t constraintIndex, JPH::IslandBuilder& builder, JPH::BodyManager& bodies)
	{
		std::vector<JPH::Body*> path;
		AddUnique(path, m_Start.Body);
		for (const RopePathRun& run : m_Runs)
			AddUnique(path, run.Entry.Body);
		AddUnique(path, m_End.Body);

		std::vector<JPH::BodyID> asleep;
		for (JPH::Body* body : path)
		{
			if (body->IsDynamic() && !body->IsActive())
				asleep.push_back(body->GetID());
		}
		if (!asleep.empty())
			bodies.ActivateBodies(asleep.data(), static_cast<int>(asleep.size()));

		const JPH::Body* first = nullptr;
		for (JPH::Body* body : path)
		{
			if (!body->IsDynamic())
				continue;
			if (first == nullptr)
				first = body;
			else
				builder.LinkBodies(first->GetIndexInActiveBodiesInternal(), body->GetIndexInActiveBodiesInternal());
		}
		ENGINE_CORE_ASSERT(first != nullptr, "RopeConstraint::BuildIslands: an active rope has a Dynamic body");
		if (first != nullptr)
			builder.LinkConstraint(constraintIndex, first->GetIndexInActiveBodiesInternal());
	}

	unsigned int RopeConstraint::BuildIslandSplits(JPH::LargeIslandSplitter& splitter) const
	{
		if (m_Runs.empty())
			return splitter.AssignSplit(m_Start.Body, m_End.Body);
		// A row over several bodies is solved apart from the parallel splits, as Jolt's vehicles are.
		unsigned int split = JPH::LargeIslandSplitter::cNonParallelSplitIdx;
		const auto assign = [&splitter, &split](const JPH::Body* body)
		{
			if (body->IsDynamic())
				split = splitter.AssignToNonParallelSplit(body);
		};
		assign(m_Start.Body);
		for (const RopePathRun& run : m_Runs)
			assign(run.Entry.Body);
		assign(m_End.Body);
		return split;
	}

#ifdef JPH_DEBUG_RENDERER
	void RopeConstraint::DrawConstraint(JPH::DebugRenderer* /*renderer*/) const
	{
	}
#endif

	JPH::Ref<JPH::ConstraintSettings> RopeConstraint::GetConstraintSettings() const
	{
		return JPH::Ref<JPH::ConstraintSettings>(&m_UnreadSettings);
	}

}
