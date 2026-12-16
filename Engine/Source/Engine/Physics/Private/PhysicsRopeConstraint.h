#pragma once

#include "Engine/Core/Base.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Constraints/Constraint.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

// A rope's load path (M70, Docs/Decisions/0094-m70-ropes.md decision 3C; Architecture §9.14): a Jolt user constraint
// (EConstraintSubType::User2; M69's couplings take User1) that holds a rope's end bodies at its length through every body the
// path runs over, solved implicitly inside Jolt's solver with every body's real mass, so a 10 kg hook under a 2,250 kg body
// holds its length as exactly as two bodies of one mass would.
//
// The path is the start's attachment, the wrap runs (each an entry and an exit point on one body with the arc between them
// along the cable), and the end's attachment; L is the sum of its straight segments and arcs. Each span (the segments joined
// by slipping runs) is one unilateral soft row: active while it is longer than its material, pulling only, its stiffness
// Stiffness / material, its damping 2 zeta sqrt(k m_eff) from the row's effective mass at each setup, solved through Jolt's
// soft-constraint form (Catto's implicit spring: softness 1 / (dt (c + dt k)), bias dt k softness C). A run's arc moves the
// Jacobian nowhere: the derivative of a tangent segment plus a fixed arc is the segment's direction, so each body under a
// run takes u_in at its entry and -u_out at its exit, and each end its segment's direction.
//
// Private to the Physics module (Jolt types). The world (Physics/PhysicsWorldRopes.cpp) owns each one in a Scope, embedded
// (SetEmbedded) so the system's references never delete it, and removes it from the system before any body it names. Main
// thread between steps; Jolt's solver calls the solver interface on its worker threads, the non-parallel split keeping a
// rope over several bodies on one.

namespace Engine::Detail {

	// One point of a load path on a body: the body (Jolt's fixed body for a world point) and the point relative to its centre
	// of mass (Jolt's constraint space; world space for the fixed body).
	struct RopePathPoint
	{
		JPH::Body* Body = nullptr;
		JPH::Vec3 LocalPoint = JPH::Vec3::sZero();
		// On the fixed body: the world point in double (a world end, a rope wrap's node), which the segments read.
		glm::dvec3 World = glm::dvec3(0.0);
		// A path's start or end only: the cable folded along its body between the attachment and this point (the length of its
		// points' polyline), counted in its segment's length as a run's arc is, so the path holds the cable its fold holds. 0
		// without a fold and at a run.
		float Fold = 0.0f;
	};

	// A point of a load path on the fixed body at `point` (world space).
	[[nodiscard]] inline RopePathPoint MakeFixedRopePathPoint(const glm::dvec3& point)
	{
		return RopePathPoint{ .Body = &JPH::Body::sFixedToWorld,
			.LocalPoint = JPH::Vec3(static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z)),
			.World = point };
	}

	// A wrap run of the load path: where the cable meets a body (or a rope wrap's node, on the fixed body) and leaves it, the
	// arc between them along the cable (0 at an edge or a node), and its capstan state.
	struct RopePathRun
	{
		RopePathPoint Entry{};
		RopePathPoint Exit{};
		float Arc = 0.0f;
		// Whether material crosses the run (it slides), and the factor the tension of the segment after it has to the one
		// before it while it slides: e^(mu theta) when material slides toward the segment after it, e^(-mu theta) the other
		// way, 1 for a frictionless one. A sticking run splits the path into two spans.
		bool Slips = true;
		float Capstan = 1.0f;
	};

	// The settings object a RopeConstraint hands Jolt's debug paths (GetConstraintSettings), which the engine never reads.
	class RopeConstraintSettings final : public JPH::ConstraintSettings
	{
	};

	class RopeConstraint final : public JPH::Constraint
	{
	public:
		// A rope from `start` to `end` of `length` metres of material with `stiffness` (EA, N) and `dampingRatio`.
		RopeConstraint(const JPH::ConstraintSettings& settings, const RopePathPoint& start, const RopePathPoint& end, float length, float stiffness,
			float dampingRatio);

		// The path's ends and runs, between steps, and each segment's material (one more than the runs, summing to the path's
		// material; a segment owns the arc of the run after it). The runs' bodies are linked into the rope's island while it is
		// active. A path of another layout starts without a warm start.
		void SetPath(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs, std::span<const float> materials);
		// The stiffness EA and the stretch's damping ratio.
		void SetMaterial(float stiffness, float dampingRatio);
		// Adds `delta` metres of material to the first segment (the winch's, at the start), never leaving it under a tenth of a
		// millimetre.
		void AddLength(float delta);
		// Moves run `run`'s entry and exit to the world point `point` on the fixed body (a rope wrap's node, placed before a step).
		void SetRunPoint(size_t run, const glm::dvec3& point);
		[[nodiscard]] std::span<const float> GetMaterials() const { return m_Materials; }
		// The world positions of the path's nodes now, double: the start, each run's entry and exit, the end (each a centre of
		// mass plus its arm).
		void GetNodes(std::vector<glm::dvec3>& nodes) const;

		[[nodiscard]] const RopePathPoint& GetStart() const { return m_Start; }
		[[nodiscard]] const RopePathPoint& GetEnd() const { return m_End; }
		[[nodiscard]] std::span<const RopePathRun> GetRuns() const { return m_Runs; }
		// The path's length now (its segments and arcs), from the bodies' current poses.
		[[nodiscard]] float ComputePathLength() const;
		// Every segment's direction from the bodies' poses now (a segment of no length keeps its last).
		void RefreshDirections();
		// The unit direction of the path's first segment (from the start) and its last (from the end), from the last setup or
		// RefreshDirections.
		[[nodiscard]] JPH::Vec3 GetStartDirection() const { return m_StartDirection; }
		[[nodiscard]] JPH::Vec3 GetEndDirection() const { return m_EndDirection; }
		// Each segment's tension (N, >= 0) from the start: a span Jolt solved in its last update (since ClearSolved) carries its
		// row's impulse over `stepDelta` times the segment's weight; a span it did not (its bodies all static or kinematic, or
		// the rope asleep) its spring's pull EA / sum w l times its stretch sum (L - l) as the path lies now, times the weight.
		[[nodiscard]] std::vector<float> GetSegmentTensions(float stepDelta) const;
		// Before Jolt's update: no span solved yet.
		void ClearSolved() { m_Solved = false; }
		// Each segment's length along the path now (its straight part and the arc of the run after it), from the bodies' poses.
		void ComputeSegmentLengths(std::vector<float>& lengths) const;
		// The same for the path from `start` through `runs` to `end`.
		static void ComputeSegmentLengths(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs, std::vector<float>& lengths);
		// The straight distance between a run's entry and exit now, from their bodies' poses: the least cable it can hold.
		[[nodiscard]] static float ComputeRunChord(const RopePathRun& run);
		// Each segment's rate of length now (m/s): its ends' velocities (each its body's at its point) along its direction from
		// the last setup or RefreshDirections.
		void ComputeSegmentRates(std::vector<float>& rates) const;

		// Whether any body of the path (its ends' and its runs') is Dynamic: a path of Static and Kinematic bodies only is never
		// active (IsActive), so Jolt never solves it.
		[[nodiscard]] bool HasDynamicBody() const;

		[[nodiscard]] JPH::EConstraintSubType GetSubType() const override { return JPH::EConstraintSubType::User2; }
		[[nodiscard]] bool IsActive() const override;
		void NotifyShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass) override;
		void ResetWarmStart() override;
		void SetupVelocityConstraint(float deltaTime) override;
		void WarmStartVelocityConstraint(float warmStartImpulseRatio) override;
		bool SolveVelocityConstraint(float deltaTime) override;
		bool SolvePositionConstraint(float deltaTime, float baumgarte) override;
		void BuildIslands(uint32_t constraintIndex, JPH::IslandBuilder& builder, JPH::BodyManager& bodies) override;
		[[nodiscard]] unsigned int BuildIslandSplits(JPH::LargeIslandSplitter& splitter) const override;
#ifdef JPH_DEBUG_RENDERER
		// The engine's debug view draws ropes (Scene/RopeDebugDraw); Jolt's draws nothing for one.
		void DrawConstraint(JPH::DebugRenderer* renderer) const override;
#endif
		// A base settings object the engine never reads (the constraint's own, embedded).
		[[nodiscard]] JPH::Ref<JPH::ConstraintSettings> GetConstraintSettings() const override;
	private:
		// One body's part of a row: the Jacobian of the span's stretch (Velocity: unweighted, the rate of sum (L - l)), the
		// direction its impulse goes along (Linear, Angular: each segment's part times its capstan weight, so segment k carries w_k
		// times the row's force), and that angular part through its inverse inertia.
		struct Entry
		{
			JPH::Body* Body = nullptr;
			JPH::Vec3 VelocityLinear = JPH::Vec3::sZero();
			JPH::Vec3 VelocityAngular = JPH::Vec3::sZero();
			JPH::Vec3 Linear = JPH::Vec3::sZero();
			JPH::Vec3 Angular = JPH::Vec3::sZero();
			JPH::Vec3 InverseInertiaAngular = JPH::Vec3::sZero();
		};

		// One span: its segments (the first and one past the last) and their weights, its entries (each body once), and its soft
		// row.
		struct Row
		{
			size_t First = 0;
			size_t End = 0;
			std::vector<float> Weights{};
			std::vector<Entry> Entries{};
			float EffectiveMass = 0.0f;
			float Softness = 0.0f;
			float Bias = 0.0f;
			// <= 0: the row pulls only.
			float TotalLambda = 0.0f;
			bool Active = false;
		};

		// Each segment's vector now, from the start: its bodies' centres of mass subtracted, then their arms added, so the
		// segments keep their precision far from the origin.
		void ComputeSegmentDeltas(std::vector<JPH::Vec3>& deltas) const;
		static void ComputeSegmentDeltas(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs, std::vector<JPH::Vec3>& deltas);
		// Adds `body`'s part to `row`: the segment's `direction` at `arm` from its centre of mass (world space), unweighted for the
		// velocity and times `weight` for the impulse.
		static void AddEntry(Row& row, JPH::Body& body, JPH::Vec3Arg arm, JPH::Vec3Arg direction, float weight);
		static void ApplyImpulse(const Row& row, float lambda);
	private:
		// Embedded, so Jolt's references never delete it.
		mutable RopeConstraintSettings m_UnreadSettings{};
		RopePathPoint m_Start{};
		RopePathPoint m_End{};
		std::vector<RopePathRun> m_Runs{};
		float m_Length = 1.0f;
		std::vector<float> m_Materials{};
		std::vector<float> m_SegmentLengths{};
		float m_Stiffness = 1.0f;
		float m_DampingRatio = 0.0f;
		std::vector<Row> m_Rows{};
		// Whether Jolt set the rows up in its update since ClearSolved.
		bool m_Solved = false;
		// The last directions of every segment (a zero-length one keeps its last), from the start.
		std::vector<JPH::Vec3> m_Directions{};
		JPH::Vec3 m_StartDirection = JPH::Vec3(0.0f, -1.0f, 0.0f);
		JPH::Vec3 m_EndDirection = JPH::Vec3(0.0f, 1.0f, 0.0f);
	};

}
