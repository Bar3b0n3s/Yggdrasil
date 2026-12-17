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

		// The point's body's centre of mass in double (the fixed body's: the point itself, World).
		[[nodiscard]] glm::dvec3 GetCentre(const RopePathPoint& point)
		{
			if (point.Body == &JPH::Body::sFixedToWorld)
				return point.World;
			const JPH::RVec3 centre = point.Body->GetCenterOfMassPosition();
			return glm::dvec3(centre.GetX(), centre.GetY(), centre.GetZ());
		}

		// The vector from `from` to `to`: the difference of their centres in double (exact for two float positions, and a rope
		// wrap's node keeps its double place), rounded once, plus the difference of their arms, so only small vectors are
		// rounded: the path's segments keep their precision at the map's corner.
		[[nodiscard]] JPH::Vec3 GetSegmentDelta(const RopePathPoint& from, const RopePathPoint& to)
		{
			const glm::dvec3 centres = GetCentre(to) - GetCentre(from);
			const JPH::Vec3 rounded(static_cast<float>(centres.x), static_cast<float>(centres.y), static_cast<float>(centres.z));
			return rounded + (GetArm(to) - GetArm(from));
		}

		// The point in world space, double: its centre plus its arm.
		[[nodiscard]] glm::dvec3 GetWorldPoint(const RopePathPoint& point)
		{
			const JPH::Vec3 arm = GetArm(point);
			return GetCentre(point) + glm::dvec3(arm.GetX(), arm.GetY(), arm.GetZ());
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
		const float material = length;
		SetPath(start, end, {}, std::span<const float>(&material, 1));
		SetMaterial(stiffness, dampingRatio);
	}

	void RopeConstraint::SetPath(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs, std::span<const float> materials)
	{
		ENGINE_CORE_ASSERT(start.Body != nullptr && end.Body != nullptr, "RopeConstraint::SetPath: a path's ends need bodies");
		ENGINE_CORE_ASSERT(materials.size() == runs.size() + 1, "RopeConstraint::SetPath: one material per segment");
		const bool sameLayout = runs.size() == m_Runs.size();
		m_Start = start;
		m_End = end;
		m_Runs.assign(runs.begin(), runs.end());
		m_Materials.assign(materials.begin(), materials.end());
		m_Length = 0.0f;
		for (const float material : m_Materials)
			m_Length += material;
		m_Directions.resize(m_Runs.size() + 1, JPH::Vec3(0.0f, -1.0f, 0.0f));
		if (!sameLayout)
			m_Rows.clear();
	}

	void RopeConstraint::SetMaterial(float stiffness, float dampingRatio)
	{
		m_Stiffness = stiffness;
		m_DampingRatio = dampingRatio;
	}

	void RopeConstraint::AddLength(float delta)
	{
		m_Materials.front() = std::max(m_Materials.front() + delta, 1.0e-4f);
		m_Length = 0.0f;
		for (const float material : m_Materials)
			m_Length += material;
	}

	void RopeConstraint::SetRunPoint(size_t run, const glm::dvec3& point)
	{
		ENGINE_CORE_ASSERT(run < m_Runs.size(), "RopeConstraint::SetRunPoint: no run {}", run);
		if (run >= m_Runs.size())
			return;
		m_Runs[run].Entry = MakeFixedRopePathPoint(point);
		m_Runs[run].Exit = m_Runs[run].Entry;
	}

	void RopeConstraint::GetNodes(std::vector<glm::dvec3>& nodes) const
	{
		nodes.clear();
		nodes.push_back(GetWorldPoint(m_Start));
		for (const RopePathRun& run : m_Runs)
		{
			nodes.push_back(GetWorldPoint(run.Entry));
			nodes.push_back(GetWorldPoint(run.Exit));
		}
		nodes.push_back(GetWorldPoint(m_End));
	}

	void RopeConstraint::ComputeSegmentDeltas(std::vector<JPH::Vec3>& deltas) const
	{
		ComputeSegmentDeltas(m_Start, m_End, m_Runs, deltas);
	}

	void RopeConstraint::ComputeSegmentDeltas(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs, std::vector<JPH::Vec3>& deltas)
	{
		const size_t segments = runs.size() + 1;
		deltas.resize(segments);
		for (size_t segment = 0; segment < segments; ++segment)
		{
			const RopePathPoint& from = segment == 0 ? start : runs[segment - 1].Exit;
			const RopePathPoint& to = segment + 1 == segments ? end : runs[segment].Entry;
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
		return length + m_Start.Fold + m_End.Fold;
	}

	void RopeConstraint::ComputeSegmentLengths(std::vector<float>& lengths) const
	{
		ComputeSegmentLengths(m_Start, m_End, m_Runs, lengths);
	}

	void RopeConstraint::ComputeSegmentLengths(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs, std::vector<float>& lengths)
	{
		std::vector<JPH::Vec3> deltas;
		ComputeSegmentDeltas(start, end, runs, deltas);
		lengths.resize(deltas.size());
		for (size_t segment = 0; segment < deltas.size(); ++segment)
			lengths[segment] = deltas[segment].Length() + (segment < runs.size() ? runs[segment].Arc : 0.0f);
		if (!lengths.empty())
		{
			lengths.front() += start.Fold;
			lengths.back() += end.Fold;
		}
	}

	float RopeConstraint::ComputeRunChord(const RopePathRun& run)
	{
		return GetSegmentDelta(run.Entry, run.Exit).Length();
	}

	void RopeConstraint::ComputeSegmentRates(std::vector<float>& rates) const
	{
		const size_t segments = m_Runs.size() + 1;
		rates.assign(segments, 0.0f);
		for (size_t segment = 0; segment < segments && segment < m_Directions.size(); ++segment)
		{
			const RopePathPoint& from = segment == 0 ? m_Start : m_Runs[segment - 1].Exit;
			const RopePathPoint& to = segment + 1 == segments ? m_End : m_Runs[segment].Entry;
			const JPH::Vec3 relative = to.Body->GetPointVelocityCOM(GetArm(to)) - from.Body->GetPointVelocityCOM(GetArm(from));
			rates[segment] = m_Directions[segment].Dot(relative);
		}
	}

	std::vector<float> RopeConstraint::GetSegmentTensions(float stepDelta) const
	{
		const size_t segments = m_Runs.size() + 1;
		std::vector<float> tensions(segments, 0.0f);
		std::vector<float> lengths;
		ComputeSegmentLengths(lengths);
		// Span by span (the segments joined by sliding runs), as SetupVelocityConstraint lays the rows out.
		size_t first = 0;
		while (first < segments)
		{
			std::vector<float> weights;
			float weight = 1.0f;
			float error = 0.0f;
			float compliance = 0.0f;
			size_t segment = first;
			for (;;)
			{
				weights.push_back(weight);
				error += lengths[segment] - m_Materials[segment];
				compliance += weight * m_Materials[segment];
				if (segment + 1 == segments || !m_Runs[segment].Slips)
					break;
				weight *= m_Runs[segment].Capstan;
				++segment;
			}
			// The row Jolt solved for this span, when it did.
			const Row* solved = nullptr;
			if (m_Solved)
			{
				for (const Row& row : m_Rows)
				{
					if (row.Active && row.First == first && row.End == segment + 1)
						solved = &row;
				}
			}
			float pull = 0.0f;
			if (solved != nullptr)
				pull = stepDelta > 0.0f ? -solved->TotalLambda / stepDelta : 0.0f;
			else if (error > 0.0f && compliance > 0.0f)
				pull = m_Stiffness / compliance * error;
			for (size_t index = 0; index < weights.size(); ++index)
				tensions[first + index] = pull * weights[index];
			first = segment + 1;
		}
		return tensions;
	}

	bool RopeConstraint::HasDynamicBody() const
	{
		bool anyDynamic = m_Start.Body->IsDynamic() || m_End.Body->IsDynamic();
		for (const RopePathRun& run : m_Runs)
			anyDynamic = anyDynamic || run.Entry.Body->IsDynamic();
		return anyDynamic;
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
		const JPH::Vec3 angular = arm.Cross(direction);
		for (Entry& entry : row.Entries)
		{
			if (entry.Body == &body)
			{
				entry.VelocityLinear += direction;
				entry.VelocityAngular += angular;
				entry.Linear += direction * weight;
				entry.Angular += angular * weight;
				return;
			}
		}
		row.Entries.push_back(Entry{ .Body = &body, .VelocityLinear = direction, .VelocityAngular = angular, .Linear = direction * weight, .Angular = angular * weight });
	}

	void RopeConstraint::RefreshDirections()
	{
		std::vector<JPH::Vec3> deltas;
		ComputeSegmentDeltas(deltas);
		m_Directions.resize(deltas.size(), JPH::Vec3(0.0f, -1.0f, 0.0f));
		for (size_t segment = 0; segment < deltas.size(); ++segment)
		{
			const float length = deltas[segment].Length();
			if (length > MinSegmentLength)
				m_Directions[segment] = deltas[segment] / length;
		}
		m_StartDirection = m_Directions.front();
		m_EndDirection = -m_Directions.back();
	}

	void RopeConstraint::SetupVelocityConstraint(float deltaTime)
	{
		m_Solved = true;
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

		m_SegmentLengths.assign(segments, 0.0f);
		for (size_t segment = 0; segment < segments; ++segment)
			m_SegmentLengths[segment] = lengths[segment] + (segment < m_Runs.size() ? m_Runs[segment].Arc : 0.0f);
		m_SegmentLengths.front() += m_Start.Fold;
		m_SegmentLengths.back() += m_End.Fold;

		// The previous rows' impulses carry over as the warm start when the rows keep their layout.
		std::vector<std::pair<size_t, float>> previous;
		previous.reserve(m_Rows.size());
		for (const Row& row : m_Rows)
			previous.emplace_back(row.First, row.TotalLambda);
		m_Rows.clear();

		// One row per span: the segments joined by sliding runs (a sticking run ends a span). Its constraint is the span's stretch
		// C = sum (L - l), so material slides across its runs freely (the ADR's decision 3C as amended at the W70.2 review,
		// finding 2: a row of sum w (L - l) resisted a slide that keeps the material, so every frictional slide chattered). Its
		// impulse goes along sum w J, each segment weighted by the capstan factors e^(+-mu theta) of the sliding runs before it, so
		// segment k carries w_k times the row's force, the first segment's tension; its stiffness EA / sum w l (the stretch
		// sum w_k lambda l_k / EA is C), its effective mass from J M^-1 (sum w J)^T.
		size_t first = 0;
		while (first < segments)
		{
			Row row;
			row.First = first;
			float weight = 1.0f;
			size_t segment = first;
			float error = 0.0f;
			float compliance = 0.0f;
			for (;;)
			{
				row.Weights.push_back(weight);
				const RopePathPoint& from = segment == 0 ? m_Start : m_Runs[segment - 1].Exit;
				const RopePathPoint& to = segment + 1 == segments ? m_End : m_Runs[segment].Entry;
				AddEntry(row, *to.Body, GetArm(to), m_Directions[segment], weight);
				AddEntry(row, *from.Body, GetArm(from), -m_Directions[segment], weight);
				const float material = m_Materials[segment];
				error += m_SegmentLengths[segment] - material;
				compliance += weight * material;
				if (segment + 1 == segments || !m_Runs[segment].Slips)
					break;
				weight *= m_Runs[segment].Capstan;
				++segment;
			}
			row.End = segment + 1;

			float inverseEffectiveMass = 0.0f;
			for (Entry& entry : row.Entries)
			{
				if (!entry.Body->IsDynamic())
					continue;
				const JPH::MotionProperties& motion = *entry.Body->GetMotionPropertiesUnchecked();
				entry.InverseInertiaAngular = motion.MultiplyWorldSpaceInverseInertiaByVector(entry.Body->GetRotation(), entry.Angular);
				inverseEffectiveMass += motion.GetInverseMass() * entry.VelocityLinear.Dot(entry.Linear) + entry.VelocityAngular.Dot(entry.InverseInertiaAngular);
			}
			if (inverseEffectiveMass > 0.0f && compliance > 0.0f)
			{
				// Catto's soft constraint (Jolt's SpringPart in stiffness mode): implicit, so stable at any stiffness and step.
				const float stiffness = m_Stiffness / compliance;
				const float damping = 2.0f * m_DampingRatio * std::sqrt(stiffness / inverseEffectiveMass);
				row.Softness = 1.0f / (deltaTime * (damping + deltaTime * stiffness));
				row.Bias = deltaTime * stiffness * row.Softness * error;
				row.EffectiveMass = 1.0f / (inverseEffectiveMass + row.Softness);
				row.Active = true;
				for (const auto& [rowStart, lambda] : previous)
				{
					if (rowStart == row.First)
						row.TotalLambda = lambda;
				}
			}
			m_Rows.push_back(std::move(row));
			first = segment + 1;
		}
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
				velocity += entry.VelocityLinear.Dot(motion.GetLinearVelocity()) + entry.VelocityAngular.Dot(motion.GetAngularVelocity());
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
