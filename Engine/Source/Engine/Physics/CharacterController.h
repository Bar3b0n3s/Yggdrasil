#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsTypes.h"

#include <glm/glm.hpp>

#include <cstdint>

// The character controller (Architecture §9.6): a JPH::CharacterVirtual moved with ExtendedUpdate (stair stepping, floor
// sticking). A CharacterVirtual is not in the broad phase, so the controller creates an inner body, a kinematic capsule of
// the controller's size on the controller's layer, as the world's next body (PhysicsWorld::CreateBody, so the world's
// bookkeeping, limits and collision groups cover it), and places it at the character after every update and teleport:
// raycasts, overlaps and sensors see the character through that inner body (§9.2: sensors set
// mCollideKinematicVsNonDynamic). A CharacterContactListener records the character's own contacts into
// the world's ContactBuffer (ContactEvent::FromCharacter, BodyA the inner body), so the character's entity and the other
// body receive collision events with the same sorting and exit rules as bodies (§9.4).
//
// Characters and Dynamic bodies (M34, Docs/Decisions/0049-m34-characters-input.md decisions 1 to 3, World Tree's brief
// 11; M48, Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decisions 3 and 4, Skerries' brief
// S19). The inner body's object layer has the Character kind (PhysicsLayers.h), so the solver never resolves a contact
// between it and another body but a sensor: placed rather than swept, it would push a Dynamic body with infinite mass.
// A character pushes Dynamic bodies only through CharacterVirtual's own contacts, with at most Mass * 9.81 N. A Dynamic
// body lighter than its Mass supports the character standing on it: the walkable surface of the character's ground
// holds it on top, lifting it as the body rises and pushing an overlap out within the update, a displacement that never
// becomes the character's velocity. Otherwise such a body never moves the character: it cannot push it (its steep faces
// included) or carry it up a surface of its own (but the one the character stands on, which it walks across, and, while
// the character stands on a light body, another light body's walkable surface, which it walks onto), gives it none of
// its velocity as its ground (so standing on one never launches or carries it), is never a stair (the character pushes
// it along instead of climbing it) and carries at most its own weight from the character. The p9s-s19 record
// (Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md; brief S19 on engine 0.9.0) keeps the surface and stair rules
// to loose light bodies. A light body is held when any live joint, whatever its type and settings (a slider's free
// travel and a distance joint's slack included), joins it to the world or to a Static or Kinematic body, directly or
// through joined Dynamic bodies: a rope bridge's plank or a hinged ramp, and also a tethered crate or a cart on a rail.
// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3E; Skerries' briefs S13 and S19): a light body is also held
// when the water holds it up with room for the character: its last buoyancy application (PhysicsWorld::ApplyBuoyancy)
// submerged part of it, and the water it would displace whole (BuoyancyScale * Density * its total volume, in kg) is at
// least its mass plus the character's Mass: a raft or a dinghy, not a floating barrel or plank too small to float the
// character. A light body that joints join, directly or through joined Dynamic bodies, to a body the water holds (a plank
// fixed on a floating hull) is held too, as one joined to the world is. The character walks up a held light body's
// walkable slopes and steps onto its edges within StepHeight from any ground, as onto a heavy body, and every other rule
// above holds for it. A light body joined only to Dynamic bodies (to other light bodies, or to a hub whose translation is
// locked) is loose. Characters still block each other through their inner bodies.
// What that leaves (§9.6, Docs/Backlog.md §6): a light body moving into a character is stopped by the character's push,
// and passes into the capsule only when it outruns the character's look-ahead within one tick or is driven harder than
// the push; a light body that is not yet the character's ground (one it steps onto, or one rising into it from below
// while it stands elsewhere) passes into the capsule until an update stands on it; a heavy body shoves the character,
// and overlaps it only when it is pinned or under the body.
//
// ECS-agnostic, like PhysicsWorld; Scene/PhysicsSystem owns one per CharacterControllerComponent and drives it from
// PreStep. Main thread only. Determinism: the same calls in the same order give the same results; the inner body is
// created as the world's next body at Create, so a caller that creates characters and bodies in canonical order (§5.1)
// gets the same inner body handle every run (§9.6: the inner body ID comes from the canonical body-ID sequence).
//
// Surfaces (M36, Docs/Decisions/0053-m36-contact-surfaces.md decision 4; World Tree's briefs 15 and 16). The ground state
// names the body and the collider the character stands on (Jolt's ground body and sub-shape of the update, no query), and a
// collider surface's velocity (PhysicsWorld::SetColliderSurfaces) carries a grounded character: a conveyor belt moves it
// whatever InheritGroundVelocity says, which stays about ground that really moves. Only the surface velocity's part along
// the ground carries it (projected onto the plane of the ground normal), as a body takes it only through friction, so a
// belt whose velocity leaves its surface neither lifts the character nor presses it in (the lead's decision on the W36.2
// review, ADR 0053).
//
// Pushes and the squeeze (M36 W36.2, ADR 0053 decisions 11 and 12; World Tree's brief 16). A Kinematic body, or a Dynamic
// body not lighter than the character, that moves into the character pushes it along the contact's normal at the body's
// velocity, through CharacterVirtual's moving contact planes: while the body is within the character's look-ahead (0.1 m)
// at its update, so up to about 6 m/s at 60 Hz with no overlap; a faster one overlaps the character for one tick and pushes
// it out at the next update, and one beyond about 0.1 m plus Radius a tick can pass through it (Docs/Backlog.md §6). A
// character such a body cannot move out of the way (pinned under a press, against a wall by a piston) is squeezed: after its
// update, the body's push this step would leave it more than CharacterSqueezeTolerance inside the character's padded
// capsule (GetSqueeze). The engine makes no escape and deals no damage: the game decides.
//
// Free moves (M48, Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3; Skerries' brief
// S17). An Update in CharacterMoveMode::Free gives a character in the air the whole desired velocity, its vertical part
// included, with no gravity and no floor sticking, so a script swims, climbs, glides or holds a ledge by asking for it
// every fixed step; on the ground it is a Walk update, so a swimmer reaching the bottom stands and a climber steps off
// at the top.
//
// Riding (M55, Docs/Decisions/0075-m55-riding-and-seating.md decision 3B; Skerries' brief S13). With RideGround, a
// character grounded on a rideable body rides it: a Kinematic body that is not a character's inner body, a Dynamic body not
// lighter than the character, or a lighter one that joints or the water hold (above); never a Static body, a sensor,
// another character or a loose light body. "Grounded" is the update's own test, on that body: Jolt's OnGround with it as
// the ground of the last update, and the character not leaving it faster than 0.1 m/s, relative to the body itself when the
// last update rode it and ended on it (the character's velocity is then the deck's frame's), else relative to the body's
// velocity at the character (none for a light body, whose velocity an update never gives); a teleport (SetPose) since the
// last update rides nothing. The update runs wholly in the ridden body's frame: the recorder's OnAdjustBodyVelocity,
// through which Jolt reads every body velocity it uses, reports every moving body (Dynamic or Kinematic, not a character's
// inner body) with the ridden body's velocity at it taken off, so the ridden body is at rest and so is whatever moves with it
// (cargo, a jointed hatch, a cabin carried along). Its velocity reaches none of the character's contact planes, its
// supporting contact, its ground velocity, its pushes or its squeeze: the character walks against the deck and its cargo as
// they stand before the step, they never push or squeeze it, and InheritGroundVelocity adds nothing; a collider surface's
// velocity still carries it. A Static body keeps its zero velocity, so a jetty the deck passes is met as at rest (the
// unswept ride's limit, Docs/Backlog.md §6). After the world step, Ride moves the character rigidly with the body's pose
// change over the step (its base b becomes P1 P0^-1 b, P0 the body's pose after the update, P1 its pose now) and turns its
// rotation by that change's turn about the up axis, unswept, when the update rode the body and ended on it or in the air (not
// on another ground). A ride that ended in the air (a jump, a step off the deck) gives the character the ride's velocity at
// its base over the step: its vertical part joins the character's velocity once, and its horizontal part is kept as air
// momentum, added to the horizontal velocity of every later update in the air (through the clamp to MaxCharacterSpeed)
// until an update ends on walkable ground (grounded as above, by the ground's velocity), the character is teleported
// (SetPose) or makes a free move, which takes the desired velocity whole. A rider's velocity (GetVelocity) is relative to the
// body it rides, and so is its ground velocity (GetGroundState) on it.
//
// Frozen by the M11 contract (Docs/Decisions/0014-m11-decisions.md decision 8); M34 changes what it documents of Mass,
// Update and the inner body, reviewed as a change to a frozen interface (ADR 0049 decision 1); M36 adds the ground's body,
// collider and surface velocity and the squeeze, reviewed as such a change too (ADR 0053 decisions 4 and 12); M48 adds
// CharacterMoveMode, Update's mode and GetLastMove and changes what it documents of light bodies, reviewed as such a
// change too (ADR 0066 decisions 3 and 4 and its W48.1 record); the p9s-s19 record of ADR 0067 changes what it documents
// of light bodies that joints hold, with no signature changed; M55 adds CharacterControllerDescription::RideGround,
// CharacterRide, Ride, GetRide and SetRideGround and changes what Mass, CharacterGroundState::GroundVelocity, Update, SetPose
// and GetVelocity document, and what it documents of light bodies the water holds, reviewed as such a change too
// (Docs/Decisions/0075-m55-riding-and-seating.md decisions 3B and 3E); M54 appends CharacterGroundState::GroundLayer,
// reviewed as a change to a frozen interface (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H).

namespace Engine {

	class PhysicsWorld;

	// The fastest a character moves, in m/s: CharacterController::Update clamps the velocity of every step to this length
	// (the terminal speed of a long fall), and Scene/PhysicsSystem::MoveCharacter refuses a desired velocity with a larger
	// component. Far beyond any game's character, and small enough that a step's movement stays well inside Jolt's world
	// bounds whatever the gravity.
	inline constexpr float MaxCharacterSpeed = 500.0f;

	// M36 W36.2 (Docs/Decisions/0053-m36-contact-surfaces.md decision 12): how far, in metres, a body that pushes a character
	// may end its step inside the character's padded capsule before the character counts as squeezed (GetSqueeze). Below one
	// tick of a press at 1 m/s (1.6 cm at 60 Hz), above what Jolt's solver leaves of a push it follows (its tolerances are a
	// millimetre).
	inline constexpr float CharacterSqueezeTolerance = 0.01f;

	// M48 (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3): how an Update moves the
	// character (see Update).
	enum class CharacterMoveMode : uint8_t
	{
		Walk, // every update before M48: in the air the desired vertical part is ignored and gravity acts
		Free  // a free move: in the air the whole desired velocity, with no gravity and no floor sticking; Walk on the ground
	};

	// What a controller is created with (CharacterControllerComponent, §5.3). Every float finite.
	struct CharacterControllerDescription
	{
		// The capsule: total height and radius in metres, Radius > 0 and Height > 2 * Radius (a capsule with a cylinder),
		// else PHYSICS_INVALID_SHAPE.
		float Height = 1.8f;
		float Radius = 0.3f;
		// The steepest walkable slope, degrees in [0, 90].
		float MaxSlopeAngle = 45.0f;
		// The highest step climbed without jumping (ExtendedUpdate's walk-stairs step up), metres >= 0.
		float StepHeight = 0.3f;
		// Kilograms in (0, MaxPhysicsMass]: how hard the character pushes Dynamic bodies (at most Mass * 9.81 N, M34), which
		// Dynamic bodies are light for it (a mass below Mass: they support the character standing on them, M48, and never
		// push, launch or carry it, but M55's ride of a held one; the character pushes such a body aside rather than climb it
		// unless joints or the water hold it, the p9s-s19 record and M55; see the file comment), and the weight it puts on a
		// Dynamic body it stands on (at most that body's own weight, and capped per update so no body's velocity can overflow,
		// see Update).
		float Mass = 70.0f;
		// The project layer of the character and its inner body (< the world's layer count).
		uint32_t Layer = 0;
		// The character's base (the bottom of its capsule) and its rotation (unit; only the rotation about the up axis is
		// meaningful).
		PhysicsPose Pose{};
		// The owner's data, also the inner body's user data (PhysicsWorld::GetUserData): Scene/PhysicsSystem stores the
		// entity's UUID.
		uint64_t UserData = 0;
		// The inner body's collision group (BodyDescription::CollisionGroup), which the character's own collision honours
		// too: Update ignores every body of the same non-zero group. Scene/PhysicsSystem passes the owner's UUID, so the
		// trigger colliders attached to the character (a pickup radius, §5.3) never report it.
		uint64_t CollisionGroup = 0;
		// M19 (Docs/Decisions/0030-m19-contract.md decision 36, P-CARRY; CharacterControllerComponent::InheritGroundVelocity):
		// while grounded, the character also moves with the horizontal velocity of what it stands on (see Update), so a
		// platform moving at v carries it v * t in t seconds. Off by default: the character then keeps only the ground's
		// vertical velocity, as before, and, from M36, a collider surface's horizontal velocity (see Update).
		bool InheritGroundVelocity = false;
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3A; CharacterControllerComponent::RideGround): while
		// grounded on a rideable body the character rides it, moved and turned with it over each step, and keeps its
		// velocity in the air after a jump or a step off (see the file comment's "Riding"). Off by default.
		bool RideGround = false;
	};

	// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3B): what the character rode (CharacterController::GetRide).
	struct CharacterRide
	{
		// The body whose pose change over the last world step moved the character (Ride); invalid when none moved it. It may
		// have been destroyed since.
		BodyHandle Body{};
		// m/s, horizontal: the air momentum a ride that ended in the air left the character, which every update in the air
		// adds until it ends (see the file comment's "Riding"); zero when it has none.
		glm::vec3 AirMomentum = glm::vec3(0.0f);
	};

	// The ground state after an update.
	struct CharacterGroundState
	{
		bool IsGrounded = false;                              // standing on walkable ground (Jolt's EGroundState::OnGround)
		glm::vec3 GroundNormal = glm::vec3(0.0f, 1.0f, 0.0f); // unit; (0, 1, 0) when not grounded
		// The velocity of what the character stands on (a moving platform), M36: with the surface velocity of the collider it
		// stands on (PhysicsWorld::SetColliderSurfaces, in world space at the update, its part along the ground alone), which
		// a Dynamic body lighter than the character never gives; M55: nor a body the update rode, which it saw at rest, so a
		// rider's ground velocity is relative to its deck (a surface velocity alone).
		glm::vec3 GroundVelocity = glm::vec3(0.0f);
		// M36: the body the character stands on (Jolt's ground body of the update: another character's inner body when it stands
		// on one) and the collider of it (ColliderShapeDescription::UserData, as a contact on that sub-shape names it); the
		// invalid handle and 0 when not grounded. The body may have been destroyed since the update.
		BodyHandle GroundBody{};
		uint32_t GroundCollider = 0;
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): the terrain layer of the cell the character stands
		// on (its ground sub-shape's, PhysicsWorld::GetSubShapeLayer's rule), or NoTerrainLayer when not grounded or on
		// anything but a height field with cell layers.
		uint32_t GroundLayer = NoTerrainLayer;
	};

	// M36 W36.2: whether the last update found the character squeezed, and by which body (GetSqueeze).
	struct CharacterSqueeze
	{
		bool IsSqueezed = false;
		// The squeezing body of the lowest body handle when several squeeze it (a deterministic choice; a handle follows the
		// canonical creation order only among the bodies created together, a body created again in play takes a higher
		// one); invalid otherwise. It may have been destroyed since the update.
		BodyHandle Body{};
	};

	class CharacterController
	{
	public:
		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class CharacterController;
		};

		// Use Create.
		explicit CharacterController(ConstructionKey key);
		// Removes the inner body from the world.
		~CharacterController();

		CharacterController(const CharacterController&) = delete;
		CharacterController& operator=(const CharacterController&) = delete;

		// A controller in `world` (a documented back-reference: the world must outlive the controller) with its inner body,
		// and the CharacterContactListener over the world's ContactBuffer. Errors: InvalidArgument for a non-finite value,
		// a value outside its range or a layer outside the world's table; Validation "PHYSICS_INVALID_SHAPE: ..." for a
		// capsule without a cylinder (Height <= 2 * Radius) or one Jolt refuses; InvalidState "PHYSICS_LIMIT_EXCEEDED: ..."
		// when the world cannot hold another body.
		[[nodiscard]] static Result<Scope<CharacterController>> Create(PhysicsWorld& world, const CharacterControllerDescription& description);

		// One step of the character (§9.6, run in PreStep before the world steps): the velocity for the step is the
		// horizontal part of `desiredVelocity` plus a vertical part, which is, while grounded, the ground's vertical velocity
		// plus the desired vertical part (a jump when positive) and, in the air, the previous vertical velocity plus
		// `gravity` * `deltaTime` (the desired vertical part is ignored); M19 (Docs/Decisions/0030-m19-contract.md decision
		// 36): with CharacterControllerDescription::InheritGroundVelocity and while grounded, plus the horizontal part of the
		// ground's velocity (Jolt's ground velocity, updated first: a kinematic platform's velocity, a rotating body's surface
		// velocity at the contact); M36 (ADR 0053 decision 4): the ground's velocity includes the surface velocity of the collider
		// the character stands on (turned by its body's current rotation, its part along the ground alone: projected onto the
		// plane of the ground normal; none on a light body), and while grounded its horizontal part is added whatever
		// InheritGroundVelocity says, so a conveyor belt carries the character; that velocity is clamped to MaxCharacterSpeed.
		// "Grounded" is Jolt's OnGround while the character does not move away from the ground faster than 0.1 m/s (else
		// the step after a jump would cancel it); the ground's velocity is none when the ground is a Dynamic body lighter than
		// the character (M34), whose walkable surface holds the character on top through its contacts instead (M48, see the
		// file comment). Then ExtendedUpdate with stick-to-floor (down to StepHeight) and ExtendedUpdate's walk-stairs step
		// (up to StepHeight), never onto a Dynamic body lighter than the character that no joint holds (the p9s-s19 record,
		// see the file comment), over `deltaTime` seconds, which moves the character and its inner body and records its
		// contacts; its body filter ignores the inner body and every body of the character's CollisionGroup. The weight the
		// update puts on a Dynamic body the character stands on (Mass times the gravity's part along the ground's normal
		// times `deltaTime`, at the contact; at most that body's own weight when it is lighter than the character) is capped
		// at 1e10 N s. An update that would carry the character beyond MaxPhysicsCoordinate leaves it where it was with no
		// velocity (a warning is logged once per controller), so the character always stays where the world places bodies.
		// `deltaTime` > 0 and every vector finite (asserted; Scene/PhysicsSystem validates script input first).
		// M48 (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3): `mode` Walk is all of the
		// above. A Free update that is not grounded (as above) is a free move: the step's velocity is the whole of
		// `desiredVelocity`, its vertical part included, clamped to MaxCharacterSpeed, with no gravity and with stick-to-floor
		// off for the update; the walk-stairs step stays. The velocity is then the one asked for, so a Walk update in the air
		// after it continues from it plus gravity. A grounded Free update is exactly a Walk one (an upward part leaves the
		// ground as a jump does).
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3B): with RideGround, an update grounded on a rideable
		// body rides it (the file comment's "Riding"): the body's velocity is none to it (so the ground's vertical and
		// horizontal velocity above are its surface velocity's alone), and the update records the body's pose and the
		// character's for Ride. A Walk update in the air adds the air momentum to the step's horizontal velocity, before the
		// clamp; a free move ends it, and so does an update that ends grounded.
		void Update(float deltaTime, const glm::vec3& desiredVelocity, const glm::vec3& gravity, CharacterMoveMode mode = CharacterMoveMode::Walk);
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3B): the ride of the last Update, called once after the
		// world step that followed it (Scene/PhysicsSystem's PostStep, before the character's write-back). When that update
		// rode a body that still exists and ended on it (grounded on it, as Update tests) or in the air, moves the character
		// and its inner body rigidly with the body's pose change since the update and turns its rotation by the change's turn
		// about the up axis (the normalized (w, 0, y, 0) of the change's quaternion; none for a half turn about a horizontal
		// axis), unswept; a ride that ended in the air gives the take-off (the file comment's "Riding"). A pose beyond
		// MaxPhysicsCoordinate is not applied. Otherwise, and when called again before another Update, nothing moves. Either
		// way GetRide reads the outcome until the next Ride.
		void Ride();

		// The character's base position and rotation.
		[[nodiscard]] PhysicsPose GetPose() const;
		// Teleports the character and its inner body; velocity and ground state are kept until the next Update. `pose`
		// satisfies IsPlaceablePhysicsPose (asserted; the call is ignored otherwise). M55: a teleport ends the air momentum,
		// drops a ride Ride has not applied yet, and the next Update rides nothing.
		void SetPose(const PhysicsPose& pose);
		// The velocity of the last Update (world space, m/s): its step velocity, so M55's rider's is relative to the body it
		// rides (its walk), and a take-off's velocity adds the ride's vertical part (Ride).
		[[nodiscard]] glm::vec3 GetVelocity() const;
		// Sets the velocity the next Update starts from (Scene/PhysicsSystem uses it for teleports that zero it).
		void SetVelocity(const glm::vec3& velocity);
		// The ground state of the last Update (its ground's surface velocity as that update turned it).
		[[nodiscard]] CharacterGroundState GetGroundState() const;
		// M36 W36.2: the squeeze of the last Update (see the file comment). A body pushes the character when it is Kinematic, or
		// Dynamic and not lighter than the character, and its velocity at a contact of the update moves it towards the character
		// faster than 1 mm/s; it squeezes the character when, at the character's position after the update, its push over the
		// step (that speed times the step) would leave it more than CharacterSqueezeTolerance inside the character's padded
		// capsule: the update could not move the character ahead of it, so it is held by something else (the floor under a
		// press, a wall behind a piston). A body the character merely touches, one at rest (a resting ram the character is carried
		// into), one moving away, a static wall the character walks into, a corner or a steep face never squeezes; a press's first
		// contact, while it is still above the character's head, does not either. Read with one extra shape query of the
		// character's capsule against the pushing bodies alone, only in an update that met one. A teleport keeps the last
		// update's value.
		[[nodiscard]] CharacterSqueeze GetSqueeze() const;
		// M48: how the last Update moved the character: Free for a free move (a Free update while the character was not
		// grounded as the update began: on walkable ground and not leaving it faster than 0.1 m/s, see Update), Walk otherwise;
		// Walk before the first update. GetGroundState is the ground after the update, so the update in which a free mover
		// lands reads Free beside a grounded state. A teleport keeps it.
		[[nodiscard]] CharacterMoveMode GetLastMove() const;
		// The kinematic inner body (§9.6) that raycasts, overlaps and sensors see; its object layer has the Character kind
		// (M34), so no other body meets it in the solver.
		[[nodiscard]] BodyHandle GetInnerBody() const;
		[[nodiscard]] uint64_t GetUserData() const;
		// Sets CharacterControllerDescription::InheritGroundVelocity in place, for the next Update on: a per-update switch, so
		// the character, its ground state and its inner body stay (Docs/Decisions/0030-m19-contract.md decision 36).
		void SetInheritGroundVelocity(bool inherit);
		// M55: the body the last Ride moved the character with (invalid when it moved none) and the air momentum now (see the
		// file comment's "Riding").
		[[nodiscard]] CharacterRide GetRide() const;
		// M55: sets CharacterControllerDescription::RideGround in place, for the next Update on, as SetInheritGroundVelocity
		// does. Turned off, the air momentum and a ride Ride has not applied yet are kept.
		void SetRideGround(bool ride);
	private:
		// The CharacterVirtual, its listener and the world back-reference (Physics/CharacterController.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

}
