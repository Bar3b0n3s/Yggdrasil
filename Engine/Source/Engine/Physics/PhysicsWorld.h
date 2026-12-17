#pragma once

#include "Engine/Core/Aabb.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Physics/ContactBuffer.h"
#include "Engine/Physics/PhysicsBuoyancy.h"
#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/PhysicsQueries.h"
#include "Engine/Physics/PhysicsRope.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Physics/PhysicsVehicle.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// The physics world (Architecture §9.1): one Jolt PhysicsSystem with its temporary allocator, layer filters and contact
// listener, one per play session, owned by Scene/PhysicsSystem. It knows nothing about entities or the ECS: its API is
// expressed in engine types (bodies by BodyHandle, shapes as PhysicsShape, poses and vectors as glm), and the 64-bit user
// data of each body is where its owner keeps the entity's UUID (§9.2).
//
// Nothing invalid reaches Jolt (§9.1): every call checks its values (finite, in range, a live handle of this world, the
// right motion type) and refuses bad ones with a Result or, for the void mutators, ignores them after an assert in Debug
// and Release (callers validate external input first, as Scene/PhysicsSystem does; an assert is never the only guard).
// Content errors carry a PHYSICS_* code at the start of their message (Physics/PhysicsDiagnostics.h). Settings Jolt would
// assert on are made safe instead (BodyDescription), and two bodies whose shapes both hold a triangle mesh never meet:
// Jolt has no mesh-versus-mesh collision and asserts on such a pair, which a mesh sensor and a Kinematic mesh body could
// otherwise form (sensors detect kinematic bodies), so the world's filters drop it before the narrow phase. M26 (ADR 0037
// decision 21): a terrain's height field counts as a mesh here, since Jolt collides it with convex shapes only, so it never
// meets a mesh or another height field either.
//
// Determinism (§9.1): with JPH_CROSS_PLATFORM_DETERMINISTIC, the precise floating-point model and the same calls in the
// same order, the world's state after Step is identical in every configuration and for every worker thread count
// (PhysicsEngine::SetWorkerThreadCount). Bodies get Jolt's body IDs in creation order, so a caller that creates them in
// canonical order (§5.1) gets the same handles every run. Contact callbacks arrive in a non-deterministic order; the buffer
// is drained unsorted and the consumer sorts.
//
// Threading: main thread only (§4.11); Step runs Jolt's jobs on the process's JobSystemThreadPool and returns when they are
// done. Not copyable or movable. Every live world counts in PhysicsEngine::GetLiveWorldCount, every live body in
// GetLiveBodyCount; destroying the world destroys its bodies.
//
// Frozen by the M11 contract (Docs/Decisions/0014-m11-decisions.md decision 3). M20, which owns the contact path in phase 1,
// adds GetSubShapeCollider and the touching test of speculative contacts (Physics/ContactBuffer.h,
// Docs/Decisions/0031-m20-contract.md decisions 2 and 3). M36, which owns the contact path in phase 6, appends the collider
// surfaces (PhysicsColliderSurface, SetColliderSurfaces; Docs/Decisions/0053-m36-contact-surfaces.md decision 2) and
// bounds BodyDescription::Friction by MaxPhysicsFriction (the W36.1 review's finding 1); M37 appends the joints section
// (Docs/Decisions/0054-m37-joints.md decision 2); M44 appends BodyDescription::MassOverride and the centres of mass and
// vehicles sections (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3); M47 appends ApplyBuoyancy
// (Physics/PhysicsBuoyancy.h; Docs/Decisions/0065-m47-water.md decision 3); M49 adds CreateBodies after CreateBody
// (Docs/Decisions/0068-m49-scatter.md decision 3G); M55 documents ApplyBuoyancy's float capacity
// (Docs/Decisions/0075-m55-riding-and-seating.md decision 3E); M54 appends the layer surfaces (PhysicsLayerSurface,
// SetLayerSurfaces, GetSubShapeLayer; Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H); M72 appends
// CastOcclusion to the queries (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3F); M69
// appends GetJointCouplingPhase to the joints section and extends its types (Physics/PhysicsJoint.h;
// Docs/Decisions/0093-m69-joints-ii.md decision 3B); M70 appends SetBodyMass and the ropes section
// (Physics/PhysicsRope.h; Docs/Decisions/0094-m70-ropes.md decisions 3B and 3H); each reviewed as a change to a frozen
// interface.

namespace Engine {

	// What a world is created with.
	struct PhysicsWorldSpecification
	{
		// Metres per second squared (PhysicsSettings.Gravity). Finite, each component at most MaxPhysicsGravity in magnitude.
		glm::vec3 Gravity = glm::vec3(0.0f, -9.81f, 0.0f);
		// The project's layers and collision matrix (§9.2), copied into the world's filters.
		PhysicsLayerTable Layers{};
		PhysicsWorldLimits Limits{};
	};

	// The checks PhysicsWorld::Create makes of `limits`, for a caller that creates its world later and must not fail then
	// (Scene/Physics2DSystem's Create, which makes its world at the first 2D body). Errors: InvalidArgument for a MaxBodies of
	// 0 or above Jolt's limit (8,388,608 bodies), a MaxBodyPairs or MaxContactConstraints of 0, or a TempAllocatorBytes of 0
	// or above 2^32 - 1.
	[[nodiscard]] Status ValidatePhysicsWorldLimits(const PhysicsWorldLimits& limits);

	// Everything a body is created from (Jolt's BodyCreationSettings, §9.2 "Body settings"). Every float finite. Settings
	// that Jolt asserts on are made safe before they reach it (§9.1), as each member says: AllowedDofs and Mass act on
	// Dynamic bodies only, and starting velocities are clamped.
	struct BodyDescription
	{
		// Required.
		Ref<const PhysicsShape> Shape{};
		PhysicsMotionType MotionType = PhysicsMotionType::Dynamic;
		// The body origin's world pose: Position within MaxPhysicsCoordinate, Rotation unit.
		PhysicsPose Pose{};
		// The project layer (< the table's layer count); the object layer adds the kind (§9.2).
		uint32_t Layer = 0;
		// A Jolt sensor (§9.2 "Triggers"): MotionType must be Kinematic (or Static, which Jolt allows but which only sees
		// active bodies; Scene/PhysicsSystem never creates those), else PHYSICS_DYNAMIC_TRIGGER. Its object layer kind is
		// Sensor, and it is kept active (never sleeps), so it detects sleeping bodies.
		bool IsSensor = false;
		// Jolt's mCollideKinematicVsNonDynamic: sensors set it so they detect kinematic platforms and character inner bodies
		// (§9.2, §9.6).
		bool CollideKinematicVsNonDynamic = false;
		// LinearCast is Discrete for a shape without an inner radius (Jolt asserts on casting one); SetShape decides again.
		PhysicsMotionQuality MotionQuality = PhysicsMotionQuality::Discrete;
		// Dynamic bodies: at least one, else PHYSICS_ALL_DOFS_LOCKED. Every other body gets PhysicsDofs::All whatever this
		// holds (Jolt asserts on a Kinematic body that cannot move).
		PhysicsDofs AllowedDofs = PhysicsDofs::All;
		// Dynamic bodies, kg, in (0, MaxPhysicsMass]: overrides the shape's mass, inertia scaled to it (as EOverrideMassProperties::
		// CalculateInertia computes it, made exactly symmetric, and with a little isotropic inertia added to a needle-thin
		// shape whose smallest principal moment is far below its largest, which Jolt's eigen decomposition cannot handle;
		// given as MassAndInertiaProvided; PhysicsShape::CheckDynamicBody's rules apply). Ignored otherwise: a Kinematic body gets fixed mass properties instead of its shape's
		// (EOverrideMassProperties::MassAndInertiaProvided, 1 kg with a unit sphere's inertia; Jolt never uses a kinematic
		// body's mass in contacts), so a triangle mesh, whose MeshShape has no mass, is valid on it; a Static body has none.
		float Mass = 1.0f;
		float Friction = 0.5f;       // [0, MaxPhysicsFriction]
		float Restitution = 0.0f;    // [0, 1]
		float LinearDamping = 0.05f; // >= 0
		float AngularDamping = 0.05f;
		// Clamped to [-1000, 1000], and the maximum velocities to 1e6, so no velocity can grow until Jolt's squared lengths
		// overflow.
		float GravityFactor = 1.0f;
		float MaxLinearVelocity = 500.0f;  // m/s, >= 0
		float MaxAngularVelocity = 47.12f; // rad/s, >= 0
		bool AllowSleeping = true;
		// Jolt's mEnhancedInternalEdgeRemoval (§9.2 "Seams"): set on rolling bodies.
		bool EnhancedInternalEdgeRemoval = false;
		// M21's milestone review (Docs/Decisions/0032-m21-contract.md decision 8): Dynamic bodies of the 2D world, whose
		// circles are spheres (Physics2DWorld.h): each sphere of the shape turns about Z as a disc of its radius, its own
		// moment about Z m r^2 / 2 instead of a sphere's 2 m r^2 / 5 (m its share of Mass, as Jolt shares Mass by volume);
		// the other moments, the centre of mass and every contact are the shape's. Added after PhysicsShape::CheckDynamicBody's
		// inertia limit, which it exceeds by at most a quarter (far below what Jolt's decomposition takes), so the edit-time
		// check and the world refuse the same bodies. SetShape keeps it. Ignored for other bodies.
		bool SpheresAsDiscs = false;
		// The world-space velocities the body starts with (Dynamic and Kinematic; Static bodies ignore them), clamped to
		// MaxLinearVelocity and MaxAngularVelocity as Jolt's BodyInterface::SetLinearVelocity clamps (Jolt asserts on a
		// longer starting velocity).
		glm::vec3 LinearVelocity = glm::vec3(0.0f);
		glm::vec3 AngularVelocity = glm::vec3(0.0f);
		// The owner's data, returned by GetUserData: Scene/PhysicsSystem stores the owning entity's UUID.
		uint64_t UserData = 0;
		// Bodies whose CollisionGroup is the same non-zero value never collide, and sensors never report them to each other
		// (a Jolt GroupFilter the world installs; queries are not affected); 0 is no group. Scene/PhysicsSystem gives every
		// body its plan's group (PhysicsBodyPlan::CollisionGroup: the nearest body or character owner at or above it), so a
		// trigger attached to a moving body or a character never reports that body or character (§5.3).
		uint64_t CollisionGroup = 0;
		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3; §9.2 "Body settings"): Dynamic bodies only (ignored
		// otherwise). A non-zero CenterOfMassOffset wraps the body's Jolt shape in an OffsetCenterOfMassShape, whose mass
		// properties are the shape's translated by the offset (the parallel axis theorem, as Jolt's wrapper gives them); the
		// result is scaled to Mass, then InertiaScale scales it (S^1/2 I S^1/2), then Mass's rules above make it safe and
		// limit it (PhysicsShape::CheckDynamicBody's overload with the override refuses the same bodies). The body's origin
		// and every collider stay where they are; only the centre of mass and the inertia move. SetShape keeps it and wraps
		// the new shape. The default (a zero offset, a unit scale) creates exactly the body it did before M44. Errors:
		// InvalidArgument for a value that is not finite or out of PhysicsMassOverride's range.
		PhysicsMassOverride MassOverride{};
	};

	// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 2): the longest surface velocity a collider may have, in m/s
	// (PhysicsColliderSurface::SurfaceVelocity's length). A ColliderSurface bounds each component of its velocity by
	// MaxCharacterSpeed (500 m/s) in its entity's axes, which turned into its body's axes is at most 866 m/s long.
	inline constexpr float MaxSurfaceSpeed = 1000.0f;

	// M36: the surface of one collider of a body (§9.2 "Collider surfaces", Scene's ColliderSurfaceComponent): what contacts
	// with that collider use instead of the body's friction and restitution, and the velocity its surface moves at while the
	// body does not (a conveyor belt). Every float finite.
	struct PhysicsColliderSurface
	{
		// The collider (ColliderShapeDescription::UserData of a collider of the body's shape, as contacts name it).
		uint32_t Collider = 0;
		float Friction = 0.5f;    // [0, MaxPhysicsFriction]
		float Restitution = 0.0f; // [0, 1]
		// m/s in the body's axes (each contact turns it by the body's rotation at that moment), at most MaxSurfaceSpeed long.
		glm::vec3 SurfaceVelocity = glm::vec3(0.0f);
	};

	// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H; §9.2 "Collider surfaces"): the surface of one terrain
	// layer of one height field collider of a body: what contacts, wheels and the character's ground on the cells of that
	// layer (HeightFieldShapeGeometry::CellLayers) use instead of the collider's surface, with no surface velocity. Every
	// float finite.
	struct PhysicsLayerSurface
	{
		uint32_t Collider = 0;    // ColliderShapeDescription::UserData of a height field collider of the body's shape
		uint32_t Layer = 0;       // below MaxHeightFieldCellLayers
		float Friction = 0.5f;    // [0, MaxPhysicsFriction]
		float Restitution = 0.0f; // [0, 1]
	};

	// Counts of a world, for stats.get (§13.7) and the limit diagnostics.
	struct PhysicsWorldStats
	{
		uint32_t BodyCount = 0;
		uint32_t ActiveBodyCount = 0;
		uint32_t BodyPairCount = 0;
		uint32_t ContactConstraintCount = 0;
	};

	class PhysicsWorld
	{
	public:
		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class PhysicsWorld;
		};

		// Use Create.
		explicit PhysicsWorld(ConstructionKey key);
		// Destroys every body still in the world.
		~PhysicsWorld();

		PhysicsWorld(const PhysicsWorld&) = delete;
		PhysicsWorld& operator=(const PhysicsWorld&) = delete;

		// A world with `specification` (§9.1: PhysicsSystem::Init with the limits, a TempAllocatorImpl of
		// Limits.TempAllocatorBytes, the gravity, the layer filters over the table, the contact listener over the world's
		// ContactBuffer). Errors: InvalidState when the PhysicsEngine is not initialized (ProcessContext's Physics step);
		// InvalidArgument for a gravity component that is not finite or above MaxPhysicsGravity in magnitude, or a zero
		// limit.
		[[nodiscard]] static Result<Scope<PhysicsWorld>> Create(const PhysicsWorldSpecification& specification);

		// --- Bodies ---------------------------------------------------------------------------------------------------
		// Creates and adds a body (activated unless it is Static; a Static body wakes the sleeping bodies it overlaps), with
		// BodyDescription's safety rules applied (a Kinematic body takes any shape, triangle meshes included, and every degree
		// of freedom; starting velocities are clamped; a body holding a mesh never meets another one, see the file comment).
		// Errors, with nothing created: InvalidArgument for a missing shape, a non-finite value, a non-unit rotation, a value
		// outside its documented range or a layer outside the table; Validation "PHYSICS_DYNAMIC_TRIGGER: ..." for a Dynamic
		// sensor, and PhysicsShape::CheckDynamicBody's errors for a Dynamic body (its Mass, its degrees of freedom, a mesh,
		// an inertia too large); InvalidState "PHYSICS_LIMIT_EXCEEDED: ..." when the world holds Limits.MaxBodies bodies.
		[[nodiscard]] Result<BodyHandle> CreateBody(const BodyDescription& description);
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3G): creates and adds a body for each of `descriptions`, all or
		// none, with CreateBody's checks and safety rules, made in the order given (so their handles are the ones a CreateBody
		// call for each in turn would return), but joining the broad phase together: the Static ones as one batch and the
		// others as another (Jolt's AddBodiesPrepare and AddBodiesFinalize), so the tree Jolt's queries walk holds each batch
		// as one subtree per broad-phase layer, where bodies added one at a time each stack a node on its root until the next
		// Step rebuilds it. Then the bodies that are not Static are activated in the order given (Jolt's active list in the
		// order a CreateBody call for each in turn gives), and then each Static body, asleep, wakes the sleeping bodies it
		// overlaps, in the order given. The handles in the order of `descriptions`; none for none. Errors, with nothing
		// created: CreateBody's for the first description refused (with "body <i> of a batch of <n>" as context when there are
		// several), and InvalidState "PHYSICS_LIMIT_EXCEEDED: ..." when the world cannot hold all of them beside its bodies
		// (Limits.MaxBodies). CreateBody is CreateBodies of its one description.
		[[nodiscard]] Result<std::vector<BodyHandle>> CreateBodies(std::span<const BodyDescription> descriptions);
		// Removes and destroys a body and wakes the bodies around it, after destroying its joints (M37: the joints section
		// below; the bodies they joined it to are woken too). Jolt reports the Removed records of its contacts at the
		// next step, with the destroyed (stale) handle; a consumer that already closed those pairs ignores them
		// (Scene/PhysicsSystem synthesizes the exits itself, §9.4). A handle that names no live body of this world is a
		// programmer error (asserted) and ignored.
		void DestroyBody(BodyHandle body);
		// Whether `body` names a live body of this world.
		[[nodiscard]] bool IsBodyValid(BodyHandle body) const;
		// The body's description data the world keeps: GetUserData is BodyDescription::UserData; GetMotionType its motion
		// type; IsSensor its sensor flag; GetLayer its project layer. `body` live (asserted; the invalid answers 0, Static,
		// false, 0 otherwise).
		[[nodiscard]] uint64_t GetUserData(BodyHandle body) const;
		[[nodiscard]] PhysicsMotionType GetMotionType(BodyHandle body) const;
		[[nodiscard]] bool IsSensor(BodyHandle body) const;
		[[nodiscard]] uint32_t GetLayer(BodyHandle body) const;
		// The body's shape (the one it was created with, or the last SetShape).
		[[nodiscard]] Ref<const PhysicsShape> GetShape(BodyHandle body) const;
		// Replaces the body's shape (a compound rebuilt after a child collider changed, §9.2), keeping its handle, pose,
		// velocities and contacts' bookkeeping to Jolt (its contacts are re-evaluated at the next step, and Jolt reports the
		// sub-shape contacts that ended and began as usual). A Dynamic body keeps its Mass, its inertia recomputed from the
		// new shape and scaled to it; other bodies keep the mass properties CreateBody gave them (never the shape's, so a
		// Kinematic body may take a mesh). M37: the body's joints keep their frames, which are relative to the body's origin;
		// the world moves their centre-of-mass offsets (Jolt's NotifyShapeChanged) by the difference of the body's two Jolt
		// shapes' centres of mass, M44's wrappers included. M44: a Dynamic body keeps its MassOverride, and the new shape is
		// wrapped as CreateBody wraps it. Errors: InvalidArgument for a dead handle or a missing shape; for a Dynamic body,
		// PhysicsShape::CheckDynamicBody's errors with its Mass, degrees of freedom and mass override.
		[[nodiscard]] Status SetShape(BodyHandle body, const Ref<const PhysicsShape>& shape);
		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3H; §9.2): changes a Dynamic body's mass in place, keeping its handle,
		// pose, velocities, contacts, joints, vehicle and ropes: the record's Mass and MassOverride are stored, the shape is
		// wrapped again only when the CenterOfMassOffset changed, the conditioned mass properties are set (as SetShape sets them),
		// the body is woken, and its joints and ropes are told of a moved centre of mass. Errors, with nothing changed:
		// InvalidArgument for a handle of no live Dynamic body, and PhysicsShape::CheckDynamicBody's errors for the mass and
		// override (a Mass outside (0, MaxPhysicsMass], an override out of range, an inertia too large).
		[[nodiscard]] Status SetBodyMass(BodyHandle body, float mass, const PhysicsMassOverride& massOverride);
		// The collider index (ColliderShapeDescription::UserData) of the sub-shape `subShape`, a Jolt SubShapeID value as a
		// ContactEvent's SubShapeA or SubShapeB reports it, on the body's current shape (§9.2 "Collider identity in compounds"):
		// what a contact record on that sub-shape would name now. Scene/PhysicsSystem resolves its contacts again with it after
		// SetShape, since Jolt keeps reporting a contact that persists under its sub-shape ID while the collider behind that ID
		// may have changed (M20, Docs/Decisions/0031-m20-contract.md decision 2). `body` live (asserted; 0 otherwise).
		[[nodiscard]] uint32_t GetSubShapeCollider(BodyHandle body, uint32_t subShape) const;

		// --- Collider surfaces (M36, §9.2 "Collider surfaces"; Docs/Decisions/0053-m36-contact-surfaces.md decision 2) -----
		// Replaces the surfaces of `body`'s colliders with `surfaces` (in any order). A contact combines its two sides as Jolt
		// combines bodies, each side's value its collider's surface or else its body's: friction as the geometric mean
		// sqrt(f1 f2), restitution as the larger value, and the relative surface velocity R2 v2 - R1 v1 (each body's rotation
		// at that moment times its side's SurfaceVelocity, none for a side without a surface), which Jolt applies through the
		// contact's friction (so a surface whose combined friction is 0 carries nothing). The contact listener sets them in
		// every contact it is told of (added or persisted, the continuous collision pass's included); a contact neither of
		// whose colliders has a surface keeps exactly what Jolt combined, so bodies without surfaces simulate bit for bit as
		// before. A sensor's contacts never act, so its surfaces change nothing. Each collider whose surface changed (its
		// values against the previous list, a collider not listed counting as the body's friction and restitution with no
		// velocity) wakes the bodies around it (its sub-shape bounds), so what sleeps on a stopped belt rides it once it
		// starts; a list that changes nothing wakes nothing. The list stays until the next call or DestroyBody; SetShape keeps
		// the entries whose collider the new shape still has. Errors, with nothing changed: InvalidArgument for a handle of no
		// live body, a non-finite value, a Friction outside [0, MaxPhysicsFriction], a Restitution outside [0, 1], a
		// SurfaceVelocity longer than MaxSurfaceSpeed, a Collider the body's shape does not have, or a Collider listed twice.
		[[nodiscard]] Status SetColliderSurfaces(BodyHandle body, std::span<const PhysicsColliderSurface> surfaces);
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): replaces the layer surfaces of `body`'s height field
		// colliders with `surfaces` (in any order). A contact on a cell whose layer (its height field's CellLayers) has an entry
		// for its collider takes that entry's Friction and Restitution as its side's value in the collider surface's place
		// (combined as above, with no surface velocity); a wheel's ground friction and the character's ground the same. Cells
		// of layers without an entry, and fields without cell layers, keep the collider's surface or the body's material, so a
		// body without layer surfaces simulates bit for bit as before. A collider whose entries changed wakes the bodies around
		// it, as SetColliderSurfaces does. The list stays until the next call or DestroyBody; SetShape keeps the entries whose
		// collider the new shape still has. Errors, with nothing changed: InvalidArgument for a handle of no live body, a
		// non-finite value, a Friction outside [0, MaxPhysicsFriction], a Restitution outside [0, 1], a Layer at or past
		// MaxHeightFieldCellLayers, a Collider the body's shape does not have, or a (Collider, Layer) listed twice.
		[[nodiscard]] Status SetLayerSurfaces(BodyHandle body, std::span<const PhysicsLayerSurface> surfaces);
		// M54: the terrain layer of the sub-shape `subShape` (a Jolt SubShapeID value, as GetSubShapeCollider takes it) on the
		// body's current shape: its height field cell's layer when the field has cell layers, else NoTerrainLayer
		// (PhysicsShape.h), as for an ID that names no sub-shape of the shape. `body` live (asserted; NoTerrainLayer otherwise).
		[[nodiscard]] uint32_t GetSubShapeLayer(BodyHandle body, uint32_t subShape) const;

		// --- Poses and motion (§9.3) ----------------------------------------------------------------------------------
		// The body origin's world pose (Jolt's position and rotation; the centre of mass is internal).
		[[nodiscard]] PhysicsPose GetPose(BodyHandle body) const;
		// Teleports the body (SetPositionAndRotation) and, when `activate`, wakes it, or for a Static body the bodies around
		// its old and new place (a static body cannot wake); velocities are kept (§9.3: "keeping its velocity unless the
		// script also set it"). The pose satisfies IsPlaceablePhysicsPose (asserted; the call is ignored otherwise).
		void SetPose(BodyHandle body, const PhysicsPose& pose, bool activate);
		// Kinematic bodies: moves the body so it reaches `target` at the end of a step of `deltaTime` seconds (> 0), with the
		// velocities that carry resting bodies along (Jolt's MoveKinematic; §9.3 moving platforms, implicit sensor bodies).
		void MoveKinematic(BodyHandle body, const PhysicsPose& target, float deltaTime);
		// Dynamic bodies (others: asserted and ignored). Forces and torques act during the next step and are then cleared;
		// impulses change the velocity at once, clamped to the body's maximum velocity. Each wakes the body. Step scales down
		// what a body's forces and torques would add to its velocities in one step beyond 1e9 m/s or rad/s (a huge force on a
		// tiny body), so no velocity overflows inside Jolt.
		void AddForce(BodyHandle body, const glm::vec3& force);
		void AddForceAtPosition(BodyHandle body, const glm::vec3& force, const glm::vec3& position);
		void AddTorque(BodyHandle body, const glm::vec3& torque);
		void AddImpulse(BodyHandle body, const glm::vec3& impulse);
		void AddAngularImpulse(BodyHandle body, const glm::vec3& angularImpulse);
		// World-space velocities (m/s, rad/s) of Kinematic and Dynamic bodies; zero for Static ones. Setting one wakes the
		// body and clamps the velocity to the body's maximum, as Jolt's BodyInterface does (Static bodies: asserted and
		// ignored).
		[[nodiscard]] glm::vec3 GetLinearVelocity(BodyHandle body) const;
		void SetLinearVelocity(BodyHandle body, const glm::vec3& velocity);
		[[nodiscard]] glm::vec3 GetAngularVelocity(BodyHandle body) const;
		void SetAngularVelocity(BodyHandle body, const glm::vec3& velocity);
		// Whether a non-static body is asleep (inactive); Static bodies are never active and report true.
		[[nodiscard]] bool IsSleeping(BodyHandle body) const;
		void WakeUp(BodyHandle body);

		// --- Queries (§9.5; main thread, between steps) ---------------------------------------------------------------
		// The closest hit of `ray` (Jolt's CastRay through the NarrowPhaseQuery), or nullopt. Backface hits are ignored
		// (rays starting inside a convex shape hit it at distance 0).
		[[nodiscard]] std::optional<PhysicsQueryHit> Raycast(const PhysicsRay& ray, const PhysicsQueryFilter& filter) const;
		// Every hit along `ray`, one per body sub-shape, in no particular order (the caller sorts).
		[[nodiscard]] std::vector<PhysicsQueryHit> RaycastAll(const PhysicsRay& ray, const PhysicsQueryFilter& filter) const;
		// The first hit of `shape` (a primitive: box, sphere or capsule) swept from `start` along the unit `direction` up to
		// `maxDistance` (> 0) (Jolt's CastShape; §11.5 Physics.SphereCast), or nullopt. A shape that already overlaps
		// something at `start` hits it at distance 0.
		[[nodiscard]] std::optional<PhysicsQueryHit> ShapeCast(const PhysicsShapeGeometry& shape, const PhysicsPose& start, const glm::vec3& direction,
			float maxDistance, const PhysicsQueryFilter& filter) const;
		// Every body sub-shape overlapping `shape` (a primitive) at `pose` (Jolt's CollideShape), one entry per sub-shape, in
		// no particular order.
		[[nodiscard]] std::vector<PhysicsOverlap> Overlap(const PhysicsShapeGeometry& shape, const PhysicsPose& pose, const PhysicsQueryFilter& filter) const;
		// The world AABB of the body's whole shape; nullopt for a dead handle.
		[[nodiscard]] std::optional<Aabb> GetBodyBounds(BodyHandle body) const;
		// The world AABB of the body's sub-shapes whose user data is `collider` (§9.5 GetColliderBounds: a collider's own
		// shape, whether a standalone body or part of a compound); nullopt when the body is dead or has no such collider.
		[[nodiscard]] std::optional<Aabb> GetSubShapeBounds(BodyHandle body, uint32_t collider) const;
		// M72 (decision 3F): the colliders between `from` and `to` (finite points, asserted) for sound through walls: two
		// CastRays with Jolt's default settings (back faces of triangles ignored, convex shapes solid), from -> to and to ->
		// from, every hit collected; sensors, character bodies, layers outside the filter's and its ignored bodies are not
		// seen. One entry per (body, collider) crossed, with its front-face crossings each way (the hits of one collider
		// within 0.1 mm of each other along the ray counted once: a ray through an edge or vertex its triangles share
		// pierces one surface), sorted by body handle then collider; empty when the points are equal.
		[[nodiscard]] std::vector<PhysicsOcclusionCrossing> CastOcclusion(const glm::vec3& from, const glm::vec3& to, const PhysicsOcclusionFilter& filter) const;

		// --- Stepping (§9.3) ------------------------------------------------------------------------------------------
		// Advances the world by `deltaTime` seconds (> 0, finite) in `collisionSteps` (>= 1) collision steps (Jolt's
		// PhysicsSystem::Update). Scene/PhysicsSystem passes max(1, ceil(60 / FixedHz)), computed in integers, which is §9.3's
		// max(1, ceil(fixedDt * 60)) without the floating-point rounding of 1/FixedHz * 60. Contact records go to the
		// world's ContactBuffer. Errors: InvalidArgument for a bad delta or step count; InvalidState
		// "PHYSICS_LIMIT_EXCEEDED: ..." when Jolt reports a full body pair cache, manifold cache or contact constraint
		// buffer (the step still ran; contacts beyond the limit were dropped).
		[[nodiscard]] Status Step(float deltaTime, uint32_t collisionSteps);
		[[nodiscard]] glm::vec3 GetGravity() const;
		// Errors: InvalidArgument for a gravity component that is not finite or above MaxPhysicsGravity in magnitude.
		[[nodiscard]] Status SetGravity(const glm::vec3& gravity);
		// The contact records the listeners appended since the last drain (ContactBuffer::Drain).
		[[nodiscard]] std::vector<ContactEvent> DrainContactEvents();
		// The buffer the world's listeners append to; CharacterController's listener appends here too (§9.6).
		[[nodiscard]] ContactBuffer& GetContactBuffer();

		[[nodiscard]] const PhysicsLayerTable& GetLayers() const;
		[[nodiscard]] const PhysicsWorldLimits& GetLimits() const;
		[[nodiscard]] PhysicsWorldStats GetStats() const;

		// --- Joints (M37, Docs/Decisions/0054-m37-joints.md decision 2; Physics/PhysicsJoint.h; Physics/PhysicsWorldJoints.cpp)
		// Jolt constraints between two bodies or a body and the world. Jolt holds raw body pointers in a constraint, so the
		// world never leaves one behind a body: DestroyBody destroys the body's joints first (their handles go invalid, and
		// the bodies they joined are woken), SetShape tells them that the body's centre of mass moved, and destroying the
		// world destroys every joint before its bodies. A joint between two bodies whose CollideConnected is false keeps
		// them apart in both of Jolt's collision passes: the body-pair hook drops the pair before the narrow phase
		// (Physics/Private/PhysicsEdgeRemoval.h) and a simulation shape filter drops it from continuous collision casts, so no
		// contact or contact record is ever made between them; whenever that changes (a joint made, destroyed or switched by
		// SetJointSettings), the pair's cached contacts are dropped (Jolt's InvalidateContactCache), so it collides afresh at
		// the next step. Jolt solves a joint only while one of its bodies is Dynamic and awake. Main thread, between steps.
		//
		// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3B): a coupling (a gear or a rack and pinion) couples two live
		// joints, and its bodies are theirs (each joint's body and connected body, two to four), so the world destroys every
		// coupling that names a joint before the joint: DestroyJoint of a hinge or slider, DestroyBody and the world's
		// destructor all do. A coupling counts each hinge's whole turns once per collision step, so its phase never drifts
		// whatever its ratio and however fast a hinge turns; SetPose of a body of a coupling makes it mesh again where its
		// joints then are, at its next step (a placed body would otherwise unwrap from the angle before the placement).
		//
		// Creates a joint (Jolt's constraint in the bodies' space, its frames converted from the origins to the centres of
		// mass) and wakes its bodies. Errors, with nothing created: InvalidArgument for an unknown type or motor, a Body that
		// names no live body, a ConnectedBody that is neither invalid nor live, the same body twice, a frame point that is
		// not finite or beyond MaxPhysicsCoordinate, an axis or normal that is not unit or not perpendicular to its axis, a
		// setting that is not finite or outside PhysicsJointSettings' range, or a hinge's or slider's equal limits while
		// UseLimits holds and LimitFrequency is 0. M69: an unknown motor direction, swing type, axis mode or path rotation;
		// solver steps above MaxPhysicsJointSolverSteps; swing or twist limits outside [0, pi] or [-pi, pi], or crossed; a cone
		// half angle outside [0, pi]; a six-DOF Limited axis whose Lower is above its Upper, or a rotation limit outside
		// [-pi, pi]; a path PhysicsJointPath refuses; a pulley ratio outside [MinPhysicsJointRatio, MaxPhysicsJointRatio], a
		// fixed point not finite or beyond MaxPhysicsCoordinate, or lengths that are not 0 <= MinLength <= MaxLength once a
		// MaxLength of -1 is the length now; a coupling that names a dead joint, a joint of the wrong type, the same joint
		// twice or two joints whose bodies are one, or a ratio of too small or too large a magnitude.
		[[nodiscard]] Result<JointHandle> CreateJoint(const PhysicsJointDescription& description);
		// Destroys a joint and wakes its bodies. A handle that names no live joint of this world (one destroyed with a body
		// included) is ignored. M69: the couplings that name it are destroyed first.
		void DestroyJoint(JointHandle joint);
		// Whether `joint` names a live joint of this world.
		[[nodiscard]] bool IsJointValid(JointHandle joint) const;
		// Applies `settings` to a live joint in place (its limits, friction, motor, spring and CollideConnected; its type,
		// bodies and frames stay) and wakes its bodies. Errors: InvalidArgument for a dead handle or invalid settings (as
		// CreateJoint), with nothing changed. M69: a setting Jolt cannot change in place (a pulley's ratio, a path's rotation,
		// a swing-twist's or six-DOF's swing type) makes the joint's Jolt constraint again on the same handle, and a
		// coupling's ratio meshes it again where its joints are.
		[[nodiscard]] Status SetJointSettings(JointHandle joint, const PhysicsJointSettings& settings);
		// Sets a live joint's solver priority (PhysicsJointDescription::Priority); a dead handle is ignored.
		void SetJointPriority(JointHandle joint, uint32_t priority);
		// The joint's reading after the last step (PhysicsJointState); zero for a dead handle.
		[[nodiscard]] PhysicsJointState GetJointState(JointHandle joint) const;
		// The number of live joints.
		[[nodiscard]] uint32_t GetJointCount() const;
		// M69: a live coupling's phase (PhysicsJointCouplingPhase), what its owner keeps to make it again where it was; zero for
		// a dead handle or a joint of another type.
		[[nodiscard]] PhysicsJointCouplingPhase GetJointCouplingPhase(JointHandle joint) const;

		// --- Centres of mass (M44, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3) --------------------------------
		// The world position of the body's centre of mass (Jolt's GetCenterOfMassPosition: its colliders' centre of mass,
		// plus BodyDescription::MassOverride's offset for a Dynamic body), for physics.bodyInfo. `body` live (asserted; the
		// origin otherwise).
		[[nodiscard]] glm::vec3 GetCenterOfMassPosition(BodyHandle body) const;

		// --- Vehicles (M44, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3; Physics/PhysicsVehicle.h;
		// Physics/PhysicsWorldVehicles.cpp) ---------------------------------------------------------------------------------
		// Jolt's wheeled vehicles: each a VehicleConstraint with a WheeledVehicleController on one Dynamic body, added to the
		// system as a constraint and a step listener, whose wheels cast for the ground with the body's object layer (so they
		// meet what the body meets; sensors and the body itself never) at every collision step. Jolt holds a raw pointer to
		// the body in a vehicle, so the world never leaves one behind its body: DestroyBody destroys the body's vehicle before
		// its joints and the body (its handle goes invalid), SetShape keeps it (its wheels are attached relative to the body's
		// origin), and destroying the world destroys every vehicle before every joint and body. A wheel's grip combines each
		// tyre curve's value with the ground's friction by the geometric mean: the friction of the ground collider's surface
		// (SetColliderSurfaces), else of its body (Detail::ResolveGroundFriction, the one place a terrain layer's surface will
		// join). Nothing Jolt would assert on reaches it: every description and setting is checked first. A vehicle runs in
		// Jolt's step-listener jobs, which write only its own state and body, so its state is the same for every worker thread
		// count. Main thread, between steps.
		//
		// Creates a vehicle on `description.Body` and wakes it. Errors, with nothing created: InvalidArgument for a Body that
		// names no live Dynamic body or one that holds a vehicle, no wheel or more than MaxPhysicsVehicleWheels, an unknown
		// cast or transmission mode, a value that is not finite or outside PhysicsVehicle.h's range (a wheel's Up or Forward
		// not unit, or the two parallel; SuspensionMinLength above SuspensionMaxLength; MinRpm above MaxRpm; a gear ratio of
		// the wrong sign; ShiftUpRpm not above ShiftDownRpm, or in Auto not below MaxRpm; a limited-slip ratio in (0, 1]), a
		// curve whose X does not increase strictly or that has more than MaxPhysicsVehicleCurveKeys keys, a differential or bar
		// naming a wheel the vehicle lacks or one wheel twice, more differentials, bars or gears than their caps, no driven
		// differential (one that names a wheel), or driven differentials whose EngineTorqueRatio, summed in float in list order,
		// are not within 1e-6 of 1 (Jolt's own check).
		[[nodiscard]] Result<VehicleHandle> CreateVehicle(const PhysicsVehicleDescription& description);
		// Destroys a vehicle (its constraint and step listener removed) and wakes its body. A handle that names no live
		// vehicle of this world (one destroyed with its body included) is ignored.
		void DestroyVehicle(VehicleHandle vehicle);
		// Whether `vehicle` names a live vehicle of this world.
		[[nodiscard]] bool IsVehicleValid(VehicleHandle vehicle) const;
		// The live vehicle on `body`, or the invalid handle.
		[[nodiscard]] VehicleHandle FindVehicle(BodyHandle body) const;
		// Sets a live vehicle's driver input (PhysicsVehicleInput, each value clamped to its range; Manual's gear and clutch
		// through Jolt's VehicleTransmission::Set, the gear clamped to the gear counts). It does not wake the body (the caller
		// decides; Jolt only keeps a vehicle awake while its wheels spin). A dead handle or a value that is not finite is a
		// programmer error (asserted) and ignored.
		void SetVehicleInput(VehicleHandle vehicle, const PhysicsVehicleInput& input);
		// Applies `settings` to a live vehicle in place (Jolt's writable engine, transmission and differentials, the anti-roll
		// bars' stiffness, and SetMaxPitchRollAngle) and wakes its body. Its RPM is clamped to the new range and its gear to the
		// new counts; a gear change in progress ends first when the transmission's mode or times change (so a clutch release
		// never divides by a new time of 0 and a Manual transmission never keeps an Auto shift's timers); an Auto transmission
		// without reverse gears drops a stored negative Forward. A bar's wheels never change in place: Jolt keeps each wheel's
		// last anti-roll impulse while no bar covers it, so a vehicle whose bars name other wheels is made again (Scene/
		// PhysicsSystem does). Errors: InvalidArgument for a dead handle, invalid settings (as CreateVehicle, against the
		// vehicle's wheel count) or bars whose (LeftWheel, RightWheel) pairs differ from the vehicle's, in order; Unsupported
		// when a gear change in progress would end through a Jolt VehicleTransmission state layout other than the one this
		// build writes (the vendored Jolt's: a gear and four floats); each with nothing changed.
		[[nodiscard]] Status SetVehicleSettings(VehicleHandle vehicle, const PhysicsVehicleSettings& settings);
		// Sets a live vehicle's solver priority (PhysicsVehicleDescription::Priority); a dead handle is ignored.
		void SetVehiclePriority(VehicleHandle vehicle, uint32_t priority);
		// The vehicle's reading after the last step (PhysicsVehicleState); empty for a dead handle. A wheel's ground is read
		// by its body ID, never through Jolt's per-step pointer, so a ground destroyed since reads as no body and collider.
		[[nodiscard]] PhysicsVehicleState GetVehicleState(VehicleHandle vehicle) const;
		// The engine RPM, transmission state (gear, clutch friction, the three timers) and wheels (angular velocity, angle,
		// steer angle, suspension length) of a live vehicle, Jolt's VehicleEngine::SaveState and VehicleTransmission::SaveState
		// bytes then each wheel's four floats' bits, appended to `bytes` for a state hash; nothing for a dead handle. Never
		// Jolt's VehicleConstraint::SaveState, whose body IDs and step counter depend on the world's history.
		void AppendVehicleState(VehicleHandle vehicle, std::vector<std::byte>& bytes) const;
		// Restores a live vehicle's engine RPM, gear, clutch and each wheel's angular velocity and angle (wheels past the
		// vehicle's count are ignored; the timers of a gear change are not carried, so it starts with none in progress): what a
		// vehicle made again on the same body carries over (Scene/PhysicsSystem). A dead handle or a value that is not finite is
		// ignored after an assert.
		void RestoreVehicleMotion(VehicleHandle vehicle, const PhysicsVehicleState& state);
		// The number of live vehicles.
		[[nodiscard]] uint32_t GetVehicleCount() const;

		// --- Buoyancy (M47, Docs/Decisions/0065-m47-water.md decision 3; Physics/PhysicsBuoyancy.h; Physics/PhysicsWorldBuoyancy.cpp)
		// Floats a Dynamic body on fluid planes, one per collider. Main thread, between steps.
		//
		// `planes` holds one plane per collider, indexed by the collider index each sub-shape's user data holds
		// (GetSubShapeCollider); a sub-shape whose index is at or past planes.size() is out of water. The walk descends the
		// body's decorated shapes (a rotated and translated shape, any decorator) to its leaf shape or to its compound's
		// sub-shapes; each takes Jolt's Shape::GetSubmergedVolume at its centre-of-mass transform against its own plane (exact
		// for a box, a sphere and a convex mesh; a capsule's is its bounding box's, Jolt 5.6.0's ConvexShape volume), and
		// the total and submerged volumes and the centres of buoyancy are summed (CompoundShape::GetSubmergedVolume's loop, one
		// plane each). Then Jolt's Body::ApplyBuoyancyImpulse overload that takes those volumes, under the body's lock, with
		// the buoyancy B = BuoyancyScale * Density * V_total * invMass, so that Jolt's fluid density B / (V_total * invMass) is
		// the water's scaled and the force is BuoyancyScale * rho * g * V_submerged against the world's gravity, times the body's
		// GravityFactor as Jolt scales it (as it scales the body's weight, so a body's draft does not depend on its
		// GravityFactor, and a body with GravityFactor 0 feels no buoyancy); the fluid velocity is the planes' velocities
		// weighted by their colliders' submerged volumes. The result gives the volumes, each plane's among them. A body with
		// nothing submerged gets no impulse. It wakes no body: the caller wakes one whose water changed (PreStep's wake rule).
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3E): each application records the body's float capacity,
		// the water it would displace whole (BuoyancyScale * Density * its total volume, in kg) when it submerged part of it,
		// else 0, so an application on no plane clears it; a character's held test reads it (CharacterController.h: a light
		// body whose capacity is at least its mass plus the character's is held by the water).
		// Errors, with nothing applied: InvalidArgument for a handle that names no live body, a body that is not Dynamic, a
		// body that cannot translate (every translation axis locked, so Jolt's inverse mass is 0 and its buoyancy would divide
		// by it), a plane in water with a non-finite member, a point beyond MaxPhysicsCoordinate or a normal that is not unit,
		// settings outside their bounds (PhysicsBuoyancySettings), or a non-finite or non-positive deltaTime.
		[[nodiscard]] Result<PhysicsBuoyancyResult> ApplyBuoyancy(BodyHandle body, std::span<const PhysicsFluidPlane> planes,
			const PhysicsBuoyancySettings& settings, float deltaTime);

		// --- Ropes (M70, Docs/Decisions/0094-m70-ropes.md decision 3B; Physics/PhysicsRope.h; Physics/PhysicsWorldRopes.cpp)
		// Cables between two bodies, a body and a world point, or a body and a free end: each a load path (a Jolt user
		// constraint over its end bodies) and a cable (the line's shape, stepped after Jolt's update relative to its own
		// anchor). Jolt holds raw body pointers in a load path, so the world never leaves one behind a body: DestroyBody frees
		// the body's rope ends first (a connected end hangs free; a start waits for SetRopeStart, the cable kept), SetShape and
		// SetBodyMass tell them of a moved centre of mass, SetPose forms a rope's cable again between its ends (a teleport), and
		// destroying the world removes every rope before anything else. CollideConnected false keeps the end bodies apart as a
		// joint's pair. Step solves the load paths inside Jolt's update by priority and then the cables, in priority order.
		// Every value is checked before Jolt sees it (finite, in PhysicsRope.h's ranges, live handles, two different bodies, a
		// point within MaxPhysicsCoordinate): InvalidArgument with nothing changed. Main thread, between steps.
		//
		// Creates a rope, its cable at rest (PhysicsRopeDescription::Points or the catenary), and wakes its bodies. Attaching
		// never yanks: a path longer than Length sets Length to it (at most MaxLength), which GetRopeState reports. Errors, with
		// nothing created: InvalidArgument for a Body that names no live body, a ConnectedBody that is neither invalid nor live
		// or is Body, a point not finite or beyond MaxPhysicsCoordinate, settings out of range (a Length outside [MinLength,
		// MaxLength] included), a layer outside the table, or Points of one or more than MaxRopePoints.
		[[nodiscard]] Result<RopeHandle> CreateRope(const PhysicsRopeDescription& description);
		// Destroys a rope and wakes its bodies. A handle that names no live rope of this world is ignored.
		void DestroyRope(RopeHandle rope);
		// Whether `rope` names a live rope of this world.
		[[nodiscard]] bool IsRopeValid(RopeHandle rope) const;
		// Applies `settings` in place (the length, the winch, the material, the solver steps) and wakes the rope and its bodies.
		// A new SegmentLength re-spaces the cable along its material without moving it. Errors: InvalidArgument for a dead
		// handle or invalid settings (as CreateRope), with nothing changed.
		[[nodiscard]] Status SetRopeSettings(RopeHandle rope, const PhysicsRopeSettings& settings);
		// Attaches, detaches or re-targets the connected end. An end that attaches where the cable's end already is (a body made
		// again) keeps the cable; one that attaches elsewhere forms it again between the ends, under the attach rule. Errors:
		// InvalidArgument for a dead handle or an invalid end (as CreateRope), with nothing changed.
		[[nodiscard]] Status SetRopeEnd(RopeHandle rope, const PhysicsRopeEndDescription& end);
		// Re-targets the start to `body` at `anchor` (the start's body made again, or a start DestroyBody freed), keeping the
		// cable when the start is where its first point is, else forming it again between the ends under the attach rule.
		// Errors: InvalidArgument for a dead handle, a body that is not live or is the connected end's, or an anchor not finite
		// or beyond MaxPhysicsCoordinate, with nothing changed.
		[[nodiscard]] Status SetRopeStart(RopeHandle rope, BodyHandle body, const glm::vec3& anchor);
		// Sets a live rope's solver priority (PhysicsRopeDescription::Priority); a dead handle is ignored.
		void SetRopePriority(RopeHandle rope, uint32_t priority);
		// The air's velocity (m/s, world space) at each cable point, in GetRopePoints' order, for the cable's drag until the next
		// call; a change wakes a sleeping cable. Errors: InvalidArgument for a dead handle, a count other than the points', or a
		// velocity that is not finite or longer than MaxPhysicsCoordinate.
		[[nodiscard]] Status SetRopeAir(RopeHandle rope, std::span<const glm::vec3> air);
		// The winch over `deltaTime` (> 0): its speed ramps toward WinchSpeed at WinchAcceleration, and the length moves by it,
		// stopped at MinLength and MaxLength (the speed then 0), in place, waking the rope and its bodies when it moves. Reeling
		// in against a start's tension (the last step's PhysicsRopeState::Tension) above a non-zero WinchMaxForce stalls it: its
		// speed ramps toward 0 while the tension exceeds it. The new Length. Errors: InvalidArgument for a dead handle or a delta
		// that is not finite and positive, with nothing changed.
		[[nodiscard]] Result<float> StepRopeWinch(RopeHandle rope, float deltaTime);
		// The rope's reading after the last step (PhysicsRopeState); zero for a dead handle.
		[[nodiscard]] PhysicsRopeState GetRopeState(RopeHandle rope) const;
		// The cable's points now and after the step before (relative to GetRopeCableAnchor), from the start to the end; empty for
		// a dead handle. Always the same count: a winch's insertion splits both.
		[[nodiscard]] std::vector<glm::vec3> GetRopePoints(RopeHandle rope) const;
		[[nodiscard]] std::vector<glm::vec3> GetRopePreviousPoints(RopeHandle rope) const;
		// The cable's anchor (world space, on RopeCableAnchorGrid); zero for a dead handle.
		[[nodiscard]] glm::dvec3 GetRopeCableAnchor(RopeHandle rope) const;
		// The rope's simulation state for a state hash, appended to `bytes`: the winch's speed, the attachment, the
		// sleep state and the cable's (its anchor, points, previous points, velocities, air and material); nothing for a dead
		// handle. Never the load path's warm start or anything that depends on body IDs.
		void AppendRopeState(RopeHandle rope, std::vector<std::byte>& bytes) const;
		// The number of live ropes.
		[[nodiscard]] uint32_t GetRopeCount() const;
	private:
		// The Jolt objects (Physics/Private/PhysicsWorldState.h, shared by the world's .cpp files and CharacterController).
		struct State;
	private:
		Scope<State> m_State;
	private:
		friend class CharacterController;
	};

}
