#pragma once

#include "Engine/Core/Base.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Constraints/Constraint.h>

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
	};

	// A wrap run of the load path: where the cable meets a body and leaves it, the arc between them along the cable (0 at an
	// edge), and its material state.
	struct RopePathRun
	{
		RopePathPoint Entry{};
		RopePathPoint Exit{};
		float Arc = 0.0f;
		// Whether material crosses the run (it slides) and the factor e^(mu theta) a sliding run's tension changes by in its
		// direction (the capstan); 1 for a frictionless one.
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

		// The path's ends and runs, between steps. The runs' bodies are linked into the rope's island while it is active.
		void SetPath(const RopePathPoint& start, const RopePathPoint& end, std::span<const RopePathRun> runs);
		void SetMaterial(float length, float stiffness, float dampingRatio);

		[[nodiscard]] const RopePathPoint& GetStart() const { return m_Start; }
		[[nodiscard]] const RopePathPoint& GetEnd() const { return m_End; }
		[[nodiscard]] std::span<const RopePathRun> GetRuns() const { return m_Runs; }
		// The path's length now (its segments and arcs), from the bodies' current poses.
		[[nodiscard]] float ComputePathLength() const;
		// The unit direction of the path's first segment (from the start) and its last (from the end), from the last setup.
		[[nodiscard]] JPH::Vec3 GetStartDirection() const { return m_StartDirection; }
		[[nodiscard]] JPH::Vec3 GetEndDirection() const { return m_EndDirection; }
		// The impulse (N s, >= 0) the first span and the largest span applied in the last collision step.
		[[nodiscard]] float GetStartImpulse() const;
		[[nodiscard]] float GetMaxImpulse() const;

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
		// One body's part of a row: its linear and angular Jacobian, and the angular part through its inverse inertia.
		struct Entry
		{
			JPH::Body* Body = nullptr;
			JPH::Vec3 Linear = JPH::Vec3::sZero();
			JPH::Vec3 Angular = JPH::Vec3::sZero();
			JPH::Vec3 InverseInertiaAngular = JPH::Vec3::sZero();
		};

		// One span: its entries (each body once), segments' weights folded in, and its soft row.
		struct Row
		{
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
		// Adds `body`'s part to `row`: the segment's `direction` times `weight` at `arm` from its centre of mass (world space).
		static void AddEntry(Row& row, JPH::Body& body, JPH::Vec3Arg arm, JPH::Vec3Arg direction, float weight);
		static void ApplyImpulse(const Row& row, float lambda);
	private:
		// Embedded, so Jolt's references never delete it.
		mutable RopeConstraintSettings m_UnreadSettings{};
		RopePathPoint m_Start{};
		RopePathPoint m_End{};
		std::vector<RopePathRun> m_Runs{};
		float m_Length = 1.0f;
		float m_Stiffness = 1.0f;
		float m_DampingRatio = 0.0f;
		std::vector<Row> m_Rows{};
		// The last directions of every segment (a zero-length one keeps its last), from the start.
		std::vector<JPH::Vec3> m_Directions{};
		JPH::Vec3 m_StartDirection = JPH::Vec3(0.0f, -1.0f, 0.0f);
		JPH::Vec3 m_EndDirection = JPH::Vec3(0.0f, 1.0f, 0.0f);
	};

}
