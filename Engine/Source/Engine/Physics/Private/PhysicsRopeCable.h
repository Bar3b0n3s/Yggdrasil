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

	// The load path's pull on one of its runs along the body it lies on (PhysicsWorld::State::PullRopeRuns, decision 3D): a force
	// along Direction (unit, world space) on the cable between the nodes either side of the run, its points First and Last
	// (Entry and Exit its own), in the shape of the run moved with its spans straight: the run's points by s, the spans' by s
	// times their share of the arc from their node. Force (N) is the load path's mean pull over the way to the run's statics,
	// which lie Reach (m) along Direction from where the step began.
	struct RopeRunPull
	{
		uint32_t First = 0;
		uint32_t Entry = 0;
		uint32_t Exit = 0;
		uint32_t Last = 0;
		glm::vec3 Direction = glm::vec3(0.0f);
		float Force = 0.0f;
		float Reach = 0.0f;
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
		// The load path's pulls on its runs (the caller's for the step's BeginStep).
		std::span<const RopeRunPull> Pulls{};
	};

	// Which of a cable's ends the body a contact touches holds, if either.
	enum class RopeContactEnd : uint8_t
	{
		None,
		Start,
		End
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
		// The caller's index of what it touches (its own table of bodies), and the end its body holds: that body touches
		// nothing on the half of a link nearer that end's pinned point.
		uint32_t Target = 0;
		RopeContactEnd HoldsEnd = RopeContactEnd::None;
		// The load path's press on the body here (N): its share of the press of the sticking run its load path holds on the body
		// (PhysicsRopeRun), the run's mean tension times its turning (Theta); 0 off one. The run's contacts share one friction
		// cone, Friction times the run's press (Coulomb's rule, decision 3D): the run's capstan holds the cable along it, so
		// the cone holds the cable's slide across it, at a contact whose point lies within a radius of the surface.
		float Press = 0.0f;
		// Whether the link's first and second points' own spheres touch this body (GatherRopeContacts): only a contact whose body
		// touches the link's pinned point holds that point's own depth, which the free point never undoes (the W70.4 physics
		// review's finding 2).
		bool TouchesA = false;
		bool TouchesB = false;
		// The depth (m, >= 0) the contact allows its point (GatherRopeContacts): a cable squashed between two bodies, held from
		// opposite sides, keeps the depth it lies at in each, so neither pushes it (the W70.4 pinch fixes); 0 otherwise.
		float Squash = 0.0f;
		// Results: the impulse (N s, world space) the cable gave the surface over the step, whether the cable pressed on it in any
		// substep, the held point's distance from the plane (moved with the surface) less the radius after the step, and the
		// cable's mass (kg) whose weight it held: the free points it pressed (a link's nearer one), each point counted once, for
		// the first contact in order that pressed it.
		glm::vec3 Impulse = glm::vec3(0.0f);
		bool Touching = false;
		float Gap = 0.0f;
		float Held = 0.0f;
	};

	// Where two cable links touched in a substep: the points along each (0 to 1) and the normal from b's toward a's.
	struct RopeLinkTouch
	{
		float AlongA = 0.0f;
		float AlongB = 0.0f;
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
	};

	// What a step gave: the impulses (N s, world space) the cable applies to its pinned ends over the step, each bounded by
	// the cable's weight and drag over it, and whether the ends took the taut share (the load path pulling between two pinned
	// ends: the bodies the cable touches then take the weight its contacts held, the load path's runs its tension's press).
	struct RopeCableStepResult
	{
		glm::vec3 StartImpulse = glm::vec3(0.0f);
		glm::vec3 EndImpulse = glm::vec3(0.0f);
		bool Taut = false;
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
		// Moves a point of a freshly formed cable to `point` (relative to the anchor), at rest: its previous position with it and
		// no velocity (the world's ClearRopeFormation, which moves the points formed inside a body out of it).
		void PlacePoint(size_t index, const glm::vec3& point);
		// Sets the material to `settings` (its Length and spacing), splitting or merging the first link as the winch moved it.
		// A new SegmentLength first re-spaces the cable along its material (Respace), so no point moves.
		void UpdateMaterial(const PhysicsRopeSettings& settings);

		// A world step of `input.DeltaTime`: BeginStep (the previous points become this step's start; the rest lengths,
		// masses and reaches, the load path's pulls' shapes), then Substep for each of RopeSubsteps (the pulls, gravity, drag,
		// the links, bending, the attachments, the body contacts), then EndStep (velocities, the end impulses). `contacts` stays the caller's for the step.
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
		// The long-range attachments' reaches at the material (m): the farthest point `index` lies from the start (its material
		// from the start) and from a pinned end (its material from the end, and the end attachment's slack).
		[[nodiscard]] float GetStartReach(size_t index) const;
		[[nodiscard]] float GetEndReach(size_t index) const;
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
		// The material the winch added at the start since the cable's last step (m, negative reeling in): the first link's rest
		// length moves to its new length through the step's substeps, so a cable paid out follows it at its speed instead of
		// falling free and being caught at each step's start.
		float m_Growth = 0.0f;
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
		// Each point's contact that held it in the step (its index in m_Contacts, -1 for none): the first in order that pressed it.
		std::vector<int32_t> m_HeldBy{};
		// The step's pulls (RopeCableStepInput::Pulls), each with its shape over its points from First to Last (m_PullShapes from
		// Offset: 1 from Entry to Exit, each span's share of the arc from its node at the step's start) and its mass along that
		// shape (sum m phi^2 over the free points).
		struct ShapedPull
		{
			RopeRunPull Pull{};
			size_t Offset = 0;
			float Mass = 0.0f;
		};
		std::vector<ShapedPull> m_RunPulls{};
		std::vector<float> m_PullShapes{};
		float m_Substep = 0.0f;
		float m_DragFactor = 0.0f;
		float m_BendFactor = 0.0f;
		float m_RingDecay = 0.0f;
		// The load path's strain the links take, and how far the first link's rest length lags its step-end length at the
		// step's start (the winch's growth at the rest lengths' scale; ramped to 0 by the last substep).
		float m_Strain = 0.0f;
		float m_FirstLag = 0.0f;
		glm::vec3 m_StartVelocity = glm::vec3(0.0f);
		glm::vec3 m_EndVelocity = glm::vec3(0.0f);
		float m_DragImpulse = 0.0f;
		glm::vec3 m_DragMomentum = glm::vec3(0.0f);
		glm::vec3 m_StartImpulse = glm::vec3(0.0f);
		glm::vec3 m_EndImpulse = glm::vec3(0.0f);
		// What the ring's decay took from the points over the step, given to each pinned end of a slack cable by its share of the
		// line between them.
		glm::vec3 m_StartDecay = glm::vec3(0.0f);
		glm::vec3 m_EndDecay = glm::vec3(0.0f);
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

	// The largest capstan exponent mu theta a wrap's hold and its sliding factor use (the W70.2 review's finding 9): e^20 is
	// 4.9e8, a hold no float load exceeds, and its square stays finite in the load path's row, where mu (up to MaxPhysicsFriction
	// 1,000 combined) times a wrap's theta would overflow a float.
	inline constexpr float MaxRopeCapstanExponent = 20.0f;

	// The capstan's stick and slip (decision 3C as amended at the W70.2 review, PhysicsWorld::State::UpdateRopeCapstan): a sticking
	// run slips once its heavier side's tension passes e^(mu theta) times its lighter side's by this fraction; a sliding run
	// sticks when the material's flow across it turns against its direction, or after RopeStickSteps steps in a row of flowing
	// slower than RopeStickSpeed (m/s) without speeding up (a slide coming to rest; one starting from rest speeds up every step).
	inline constexpr float RopeSlipMargin = 1.0e-3f;
	inline constexpr float RopeStickSpeed = 1.0e-3f;
	inline constexpr uint8_t RopeStickSteps = 3;

	// The load path's material excess (PhysicsRopeRecord::MaterialExcess, decision 3C as amended by the transients and
	// material-excess commits) returns to its cable's span by span (the segments joined by sliding runs), each through its first
	// segment while its cable moves along it (its runs slide; a lone segment while no sticking run bounds it, or the winch moves
	// the first), with this time constant (s), by at most RopeSettleStep (m) a step and never by more than changes that segment's
	// tension by RopeSettleTension of the larger of its tension and the cable's weight (material the segment can lose while it
	// stays slack apart), so it moves the load quasi-statically. A layout's carry never leaves more than RopeExcessCap of Length
	// (the backstop: the excess is the model's geometric error, a few centimetres an event while the cable's links are resolved
	// and slide freely, more after a whip, while a frictional run holds it or as a slack span's sticking run hops its edges).
	inline constexpr float RopeSettleTime = 1.0f;
	inline constexpr float RopeSettleStep = 1.0e-3f;
	inline constexpr float RopeSettleTension = 0.01f;
	inline constexpr float RopeExcessCap = 0.03f;

	// One side of a rope wrap's node (decision 3C): the node's neighbours on a rope's load path (world space), the rest of
	// that span's length (the parts that do not move with the node), the span's material, its stiffness EA and its material
	// weighted by its sliding runs' capstan factors (sum w l, the load path row's compliance: the side's stiffness is
	// EA / Compliance; 0 takes Material). A sticking node splits its rope's path: each side then has one neighbour (`Single`).
	struct RopeNodeSide
	{
		glm::dvec3 Before = glm::dvec3(0.0);
		glm::dvec3 After = glm::dvec3(0.0);
		bool Single = false;
		double Fixed = 0.0;
		double Material = 0.0;
		double Stiffness = 0.0;
		double Compliance = 0.0;
	};

	// Where a rope wrap's node sits: the minimum of its sides' summed stretch energy, sum of EA / (2 l)
	// max(0, |p - Before| + |p - After| + Fixed - l)^2, by Newton steps in double from `from` (at most MaxRopeNodeSteps,
	// stopping under a micrometre); a side closer than a micrometre to the node is left out. Double, IEEE-exact.
	[[nodiscard]] glm::dvec3 PlaceRopeNode(const glm::dvec3& from, std::span<const RopeNodeSide> sides);

	// A run pull's shape over the points from `first` to `last` (RopeRunPull), into `shape` (last - first + 1 values): 1 from
	// `entry` to `exit`, each span's points their share of the arc from the node at its far end along `points`, 0 at the nodes.
	void ComputeRopePullShape(std::span<const glm::vec3> points, uint32_t first, uint32_t entry, uint32_t exit, uint32_t last, std::span<float> shape);

	// The grid point nearest `position` on RopeCableAnchorGrid, per axis.
	[[nodiscard]] glm::dvec3 GetRopeCableAnchorFor(const glm::dvec3& position);

	// `count` points (2 or more) of the catenary of `length` from `start` to `end` hanging along `down` (unit), spaced by arc
	// length from the start at `arcs` (the first 0, the last `length`): straight when `length` is at most the ends' distance
	// (the points then spread over the distance), a V when the ends are one above the other. Double, DetMath only.
	void FormRopeCatenary(const glm::dvec3& start, const glm::dvec3& end, double length, const glm::dvec3& down, std::span<const double> arcs,
		std::span<glm::dvec3> points);

}
