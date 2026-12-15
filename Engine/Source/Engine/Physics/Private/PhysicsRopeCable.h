#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/PhysicsRope.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

// A rope's cable (M70, Docs/Decisions/0094-m70-ropes.md decision 3D; Architecture §9.14): the line's shape, a first-party
// extended position-based simulation (XPBD) in RopeSubsteps small steps, one Gauss-Seidel pass each over gravity, cross-flow
// drag against per-point air, the links' stretch (compliance l / EA at the load path's strain; a link pulls and never pushes),
// bending, long-range attachments to both ends (each point no farther from a pinned end than its rest distance along the cable,
// so the cable is inextensible whatever the pass count), its body contacts (planes with Coulomb friction, the touched Dynamic
// body taking the particles' impulse) and, after every rope's own constraints in each substep, its rope contacts (separations
// at the two radii, with friction, weighted by the particles' masses). Its ends follow their attachments. What the cable gives a
// pinned end: while the load path is taut it carries the line's mean tension (a vertical hoist's load path pulls m g + W / 2,
// the stretch of the cable's mean strain) and each end takes half the cable's weight and drag; otherwise what its corrections
// measured (its own weight, drag and inertia), bounded by its weight and drag over the step. When taut it lies along the load
// path, whose force is the constraint's (PhysicsRopeConstraint.h).
//
// Points are float offsets from the cable's anchor, a double point on RopeCableAnchorGrid: set to the grid point nearest the
// start, moved by whole grid steps when the start leaves RopeCableAnchorGrid of it on an axis, every point then re-expressed in
// double and rounded once. Relative to it a cable steps as at home whatever its distance from the world origin.
//
// Its material: Length spread over links of Spacing (SegmentLength, or Length / (MaxRopePoints - 1) when that is longer), the
// first link at the start holding the rest; the winch's changes grow or shrink that first link, which splits into two above
// 1.5 spacings and merges with the next below 0.5, its position and velocity interpolated, so the rest lengths move
// continuously and nothing jumps.
//
// A step is BeginStep, then for each of RopeSubsteps a Substep, the world's rope contacts and a FinishSubstep, then EndStep. Pure: no Jolt,
// no world. Deterministic: IEEE-exact arithmetic with sqrt and DetMath only, points and contacts in index order. Main thread.

namespace Engine::Detail {

	// One end of a cable over a step: whether it is pinned to an attachment and where that attachment was at the step's start
	// and is at its end (world space, double).
	struct RopeCableEnd
	{
		bool Pinned = false;
		glm::dvec3 From = glm::dvec3(0.0);
		glm::dvec3 To = glm::dvec3(0.0);
	};

	// What a cable steps with.
	struct RopeCableStepInput
	{
		float DeltaTime = 0.0f;
		glm::vec3 Gravity = glm::vec3(0.0f);
		RopeCableEnd Start{};
		RopeCableEnd End{};
		// The load path's length and its start tension (N) after Jolt's step: the cable's rest length is
		// max(Length (1 + Tension / Stiffness), PathLength) while the end is pinned, so it never fights its pinned ends.
		float PathLength = 0.0f;
		float Tension = 0.0f;
		// Whether the load path pulls (its row in force with a tension): the load path then carries the line's mean tension, and
		// each pinned end takes half the cable's weight and drag instead of what the cable's corrections measured.
		bool Taut = false;
	};

	// One contact of a cable with a body over a step, found before the substeps (Physics/PhysicsWorldRopes.cpp): a plane a
	// point of the cable keeps at least Radius above, moving with the surface. A point's own contact (a sphere at it) holds that
	// point; a link's (a capsule) holds the link's point nearest the contact point, found again each substep as the cable slides
	// over the edge or corner it touches between two points.
	struct RopeBodyContact
	{
		// The link (from point Link to Link + 1) and where on it, 0 to 1: a point's own contact is at 0 or 1 for good.
		uint32_t Link = 0;
		float Along = 0.0f;
		bool AtPoint = false;
		// A surface point at the step's start (relative to the cable's anchor), the normal from the surface toward the cable
		// (unit), and the surface point's velocity (m/s).
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
		glm::vec3 SurfaceVelocity = glm::vec3(0.0f);
		// The combined friction sqrt(f_rope f_surface).
		float Friction = 0.0f;
		// The caller's index of what it touches (its own table of bodies).
		uint32_t Target = 0;
		// Results: the impulse (N s, world space) the cable gave the surface over the step, whether the cable pressed on it in any
		// substep, and the held point's distance from the plane (moved with the surface) less the radius after the step.
		glm::vec3 Impulse = glm::vec3(0.0f);
		bool Touching = false;
		float Gap = 0.0f;
	};

	// Where two cable links touched in a substep: the points along each (0 to 1) and the normal from b's toward a's.
	struct RopeLinkTouch
	{
		float AlongA = 0.0f;
		float AlongB = 0.0f;
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
	};

	// What a step gave: the impulses (N s, world space) the cable applies to its pinned ends over the step, each bounded by
	// the cable's weight and drag over it, and the fastest point's speed.
	struct RopeCableStepResult
	{
		glm::vec3 StartImpulse = glm::vec3(0.0f);
		glm::vec3 EndImpulse = glm::vec3(0.0f);
		float MaxSpeed = 0.0f;
	};

	class RopeCable
	{
	public:
		// The cable at rest from `start` to `end` (world space): `points` when given (2 to MaxRopePoints, world space), else
		// the catenary of `settings.Length` through the ends in the plane of `gravity` (straight when Length is at most their
		// distance; with a free end (`end` null) hanging straight along gravity). Sets the anchor nearest the start.
		void Form(const glm::dvec3& start, const glm::dvec3* end, const PhysicsRopeSettings& settings, const glm::vec3& gravity,
			std::span<const glm::dvec3> points = {});
		// Moves the anchor by whole grid steps when `start` (world space) is farther than RopeCableAnchorGrid from it on an
		// axis, re-expressing every point.
		void Reanchor(const glm::dvec3& start);
		// Sets the material to `settings` (its Length and spacing), splitting or merging the first link as the winch moved it.
		// A new SegmentLength first re-spaces the cable along its material (Respace), so no point moves.
		void UpdateMaterial(const PhysicsRopeSettings& settings);

		// A world step of `input.DeltaTime`: BeginStep (the previous points become this step's start; the rest lengths,
		// masses and reaches), then Substep for each of RopeSubsteps (gravity, drag, the links, bending, the attachments, the
		// body contacts), then EndStep (velocities, the end impulses). `contacts` stays the caller's for the step.
		void BeginStep(const RopeCableStepInput& input, const PhysicsRopeSettings& settings, std::span<RopeBodyContact> contacts);
		void Substep(uint32_t substep);
		// After the rope contacts of a substep: the velocities.
		void FinishSubstep();
		[[nodiscard]] RopeCableStepResult EndStep();
		// The three of them with no rope contacts (a cable on its own, the units).
		[[nodiscard]] RopeCableStepResult Step(const RopeCableStepInput& input, const PhysicsRopeSettings& settings, std::span<RopeBodyContact> contacts = {});
		// Zeroes every velocity (a cable going to sleep).
		void Stop();
		// A step a sleeping cable takes: its points stay, and they are the previous points too.
		void Hold();

		// Within a substep, after every cable's Substep: keeps link `linkA` of `a` and link `linkB` of `b` (`b` may be `a`)
		// at least the two radii apart, with friction sqrt(f_a f_b), the correction weighted by the particles' inverse
		// masses; `offset` is b's anchor less a's (a near rope's, rounded once). `side` (unit, or zero when unknown) is the
		// direction from b's link to a's when the step began: links whose centrelines crossed since are pushed back along it,
		// so a link never passes through another however far it moves in a substep. Where they touched, or nothing.
		[[nodiscard]] static std::optional<RopeLinkTouch> SolveLinkPair(RopeCable& a, uint32_t linkA, RopeCable& b, uint32_t linkB, const glm::vec3& offset,
			const glm::vec3& side);
		// The vector from link `linkB` of `b` to link `linkA` of `a` between their closest points now (`offset` as above).
		[[nodiscard]] static glm::vec3 MeasureLinkPair(const RopeCable& a, uint32_t linkA, const RopeCable& b, uint32_t linkB, const glm::vec3& offset);
		// Each contact's gap and held point (Along, for a link's contact) at the points now, its surface `elapsed` seconds on;
		// Touching where the gap is negative (a cable laid on a body, before its first step).
		void MeasureContacts(std::span<RopeBodyContact> contacts, float elapsed) const;

		// One air velocity (m/s, world space) per point; a mismatched count is the caller's error (PhysicsWorld refuses it).
		void SetAir(std::span<const glm::vec3> air);

		[[nodiscard]] const glm::dvec3& GetAnchor() const { return m_Anchor; }
		[[nodiscard]] const std::vector<glm::vec3>& GetPoints() const { return m_Points; }
		[[nodiscard]] const std::vector<glm::vec3>& GetPreviousPoints() const { return m_Previous; }
		[[nodiscard]] const std::vector<glm::vec3>& GetVelocities() const { return m_Velocities; }
		[[nodiscard]] const std::vector<glm::vec3>& GetAir() const { return m_Air; }
		// The point's world position: the anchor plus the point in double.
		[[nodiscard]] glm::dvec3 GetWorldPoint(size_t index) const;
		// The cable's length now, along its points, and from its start to point `index`.
		[[nodiscard]] float ComputeLength() const;
		[[nodiscard]] float ComputeLengthTo(size_t index) const;
		// The material (m, unstretched) from point `index` to the end: (last - index) spacings, the whole Length at the start.
		// A winch's change at the start and its split or merged first link keep every other point's.
		[[nodiscard]] float GetMaterialFromEnd(size_t index) const;
		// The material of the first link (the winch's), and the spacing of the others.
		[[nodiscard]] float GetFirstMaterial() const { return m_FirstMaterial; }
		[[nodiscard]] float GetSpacing() const { return m_Spacing; }
		[[nodiscard]] float GetRadius() const { return m_Radius; }
		[[nodiscard]] float GetFriction() const { return m_Friction; }
		// The cable's state for a state hash: the anchor, the point count, each point's position, previous position, velocity
		// and air bits, the material.
		void AppendState(std::vector<std::byte>& bytes) const;
	private:
		// Splits or merges the first link until its material is within [0.5, 1.5] spacings (or the cable has one link).
		void FitFirstLink();
		// Re-spaces the cable for `segmentLength` at its Length: the new points at their material arcs (the first link's
		// material, then a spacing each), each point's position, previous position, velocity and air interpolated along the old
		// points' arcs, so the cable keeps its shape and motion.
		void Respace(float segmentLength);
		[[nodiscard]] glm::vec3 ToLocal(const glm::dvec3& world) const;
		// `contact`'s gap and held point at the points now, its surface `elapsed` seconds on.
		void MeasureContact(RopeBodyContact& contact, float elapsed) const;
		// What a correction of free point `point` by `move` gives the pinned point `pinned` (its reaction).
		void React(size_t pinned, size_t point, const glm::vec3& move);
	private:
		glm::dvec3 m_Anchor = glm::dvec3(0.0);
		std::vector<glm::vec3> m_Points{};
		std::vector<glm::vec3> m_Previous{};
		std::vector<glm::vec3> m_Velocities{};
		std::vector<glm::vec3> m_Air{};
		float m_Length = 0.0f;
		// The SegmentLength the spacing was made from (the spacing grows beyond it on a cable of more than MaxRopePoints).
		float m_SegmentLength = 0.5f;
		float m_Spacing = 0.5f;
		float m_FirstMaterial = 0.0f;
		float m_Radius = 0.005f;
		float m_Friction = 0.5f;

		// The step under way (BeginStep to EndStep).
		RopeCableStepInput m_Input{};
		PhysicsRopeSettings m_Settings{};
		std::span<RopeBodyContact> m_Contacts{};
		std::vector<float> m_RestLengths{};
		std::vector<float> m_LinkLengths{};
		std::vector<float> m_Masses{};
		std::vector<float> m_InverseMasses{};
		std::vector<float> m_FromStart{};
		std::vector<glm::vec3> m_Before{};
		float m_Substep = 0.0f;
		float m_DragFactor = 0.0f;
		float m_BendFactor = 0.0f;
		float m_RingDecay = 0.0f;
		glm::vec3 m_StartVelocity = glm::vec3(0.0f);
		glm::vec3 m_EndVelocity = glm::vec3(0.0f);
		float m_DragImpulse = 0.0f;
		glm::vec3 m_DragMomentum = glm::vec3(0.0f);
		glm::vec3 m_StartImpulse = glm::vec3(0.0f);
		glm::vec3 m_EndImpulse = glm::vec3(0.0f);
	};

	// Appends `value`'s bytes to `bytes` least significant first, the state hash's byte order on every host.
	template<typename T>
	void AppendRopeHashValue(std::vector<std::byte>& bytes, T value)
	{
		static_assert(std::is_unsigned_v<T>, "AppendRopeHashValue takes an unsigned integer (a float's bits through std::bit_cast)");
		for (uint32_t shift = 0; shift < 8 * sizeof(T); shift += 8)
			bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
	}

	// The most Newton steps a rope wrap's node takes to its place.
	inline constexpr uint32_t MaxRopeNodeSteps = 8;

	// One side of a rope wrap's node (decision 3C): the node's neighbours on a rope's load path (world space), the rest of
	// that span's length (the parts that do not move with the node), the span's material and its stiffness EA. A sticking
	// node splits its rope's path: each side then has one neighbour (`Single`).
	struct RopeNodeSide
	{
		glm::dvec3 Before = glm::dvec3(0.0);
		glm::dvec3 After = glm::dvec3(0.0);
		bool Single = false;
		double Fixed = 0.0;
		double Material = 0.0;
		double Stiffness = 0.0;
	};

	// Where a rope wrap's node sits: the minimum of its sides' summed stretch energy, sum of EA / (2 l)
	// max(0, |p - Before| + |p - After| + Fixed - l)^2, by Newton steps in double from `from` (at most MaxRopeNodeSteps,
	// stopping under a micrometre); a side closer than a micrometre to the node is left out. Double, IEEE-exact.
	[[nodiscard]] glm::dvec3 PlaceRopeNode(const glm::dvec3& from, std::span<const RopeNodeSide> sides);

	// The grid point nearest `position` on RopeCableAnchorGrid, per axis.
	[[nodiscard]] glm::dvec3 GetRopeCableAnchorFor(const glm::dvec3& position);

	// `count` points (2 or more) of the catenary of `length` from `start` to `end` hanging along `down` (unit), spaced by arc
	// length from the start at `arcs` (the first 0, the last `length`): straight when `length` is at most the ends' distance
	// (the points then spread over the distance), a V when the ends are one above the other. Double, DetMath only.
	void FormRopeCatenary(const glm::dvec3& start, const glm::dvec3& end, double length, const glm::dvec3& down, std::span<const double> arcs,
		std::span<glm::dvec3> points);

}
