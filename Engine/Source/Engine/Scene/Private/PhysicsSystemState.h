#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Time.h"
#include "Engine/Core/UUID.h"
#include "Engine/Physics/CharacterController.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/PhysicsRope.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Physics/PhysicsVehicle.h"
#include "Engine/Physics/PhysicsWorld.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/WheeledVehicleComponent.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/PhysicsRopes.h"
#include "Engine/Scene/PhysicsStateSink.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/PhysicsVehicles.h"

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The state of a PhysicsSystem (Architecture §9.2 to §9.6), shared by the system's .cpp files: PhysicsSystem.cpp
// (composition, sync, events, exits, body control, observability, and the characters' lifecycle within the step),
// PhysicsSystemQueries.cpp (queries and bounds), PhysicsSystemCharacters.cpp (MoveCharacter and GetCharacterState), from
// M36 PhysicsSystemSurfaces.cpp (the collider surfaces), from M37 PhysicsSystemJoints.cpp (joints), from M44
// PhysicsSystemVehicles.cpp (vehicles), from M47 PhysicsSystemBuoyancy.cpp (buoyancy), from M49 PhysicsSystemFoliage.cpp
// (the foliage bodies) and from M70 PhysicsSystemRopes.cpp (ropes).
// Private to Scene, so it changes without the contract owner's review (Docs/Decisions/0014-m11-decisions.md decision 17).
// The entry structs are at namespace scope, not nested: Clang with libstdc++ cannot default-construct a nested struct with
// default member initializers inside its enclosing class (ADR 0012 decision 24).

namespace Engine {

	// Which parts of an entity's local transform a body's shape bakes in.
	enum class PhysicsShapeInputParts : uint8_t
	{
		Scale,         // the owner and its ancestors: their scales make the owner's world scale
		ScaleRotation, // the same below a non-uniformly scaled ancestor, where a rotation changes the world scale too
		Whole          // an entity below the owner, down to a collider: its whole transform places the collider
	};

	// One entity whose local transform a body's shape was built from (§9.2 "scale is baked into the shape"): PreStep compares
	// the parts that matter bit for bit and rebuilds the shape when one changed (PhysicsSystem.h, rebuild triggers).
	struct PhysicsShapeInput
	{
		entt::entity Entity = entt::null;
		PhysicsShapeInputParts Parts = PhysicsShapeInputParts::Whole;
		TransformComponent Local{};
	};

	// The asset version of a mesh, or of an M26 terrain's heightfield, a body's shape was built from (§7.5 hot reload: a new
	// version rebuilds the shape; ADR 0037 decision 21: so does an edit or a reimport of a heightfield).
	struct PhysicsAssetInput
	{
		AssetHandle Asset{};
		uint64_t Version = 0;
	};

	// One created body: what contacts and query hits resolve its handle and sub-shape user data through (§9.2).
	struct PhysicsBodyEntry
	{
		BodyHandle Handle{};
		UUID Owner{};
		PhysicsBodyOrigin Origin = PhysicsBodyOrigin::RigidBody;
		// The collider entities in sub-shape user data order (PhysicsBodyPlan::Colliders).
		std::vector<UUID> Colliders{};
		Ref<const PhysicsShape> Shape{};
		// Dynamic bodies: the owner's local Translation and Rotation that PostStep last wrote (or that the body was created
		// from); PreStep teleports the body when they differ bit for bit (§9.3, PhysicsSystem.h).
		glm::vec3 WrittenTranslation = glm::vec3(0.0f);
		glm::quat WrittenRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		// Static bodies: the owner's world matrix the body was created or last teleported at; PreStep teleports the body when
		// it differs bit for bit. WrittenTranslation and WrittenRotation then hold the owner's local values of that placement,
		// which PreStep writes back when a Transform is written beyond the physics range.
		glm::mat4 PlacedMatrix = glm::mat4(1.0f);
		// What the body was built from, compared at each rebuild to choose between nothing, PhysicsWorld::SetShape and a new
		// body: the plan, the settings (BodyDescription without its shape, pose and velocities), the shape description and
		// the transforms and the mesh and heightfield versions baked into it.
		PhysicsBodyPlan Plan{};
		BodyDescription Settings{};
		BodyShapeDescription ShapeDescription{};
		std::vector<PhysicsShapeInput> ShapeInputs{};
		std::vector<PhysicsAssetInput> AssetInputs{};
		// M36: whether the world holds a non-empty list of collider surfaces for the body (SendSurfaces).
		bool HasSurfaces = false;
		// M54: whether it holds a non-empty list of terrain layer surfaces (SendSurfaces).
		bool HasLayerSurfaces = false;
	};

	// M65 (decision 3E): a body CreateBody's first half prepared (PhysicsSystem::State::PrepareBody): its plan (the
	// composition's, which outlives it), its shape and description, the settings its entry keeps, the world's description
	// and the owner's world matrix.
	struct PendingBody
	{
		const PhysicsBodyPlan* Plan = nullptr;
		Ref<const PhysicsShape> Shape{};
		BodyShapeDescription ShapeDescription{};
		BodyDescription Settings{};
		BodyDescription Body{};
		glm::mat4 World = glm::mat4(1.0f);
	};

	// M47: one buoyant owner's runtime state (PhysicsSystem::State::Buoyancy): the planes and settings its body was last
	// applied with (the wake rule compares both bit for bit) and that application's report.
	struct PhysicsBuoyancyEntry
	{
		std::vector<PhysicsFluidPlane> Planes{};
		PhysicsBuoyancySettings Settings{};
		PhysicsBuoyancyReport Report{};
	};

	// The velocity and the mode (M48) of a character's last MoveCharacter, which the next PreStep's item 5 consumes.
	struct PhysicsCharacterMove
	{
		glm::vec3 Velocity = glm::vec3(0.0f);
		CharacterMoveMode Mode = CharacterMoveMode::Walk;
	};

	// One created character (§9.6).
	struct PhysicsCharacterEntry
	{
		UUID Owner{};
		Scope<CharacterController> Controller{};
		// The owner's local Translation and Rotation that PostStep last wrote (as for Dynamic bodies).
		glm::vec3 WrittenTranslation = glm::vec3(0.0f);
		glm::quat WrittenRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		// What the controller was created from (its Pose aside), compared at each rebuild, and the component's GravityFactor,
		// read at every update.
		CharacterControllerDescription Description{};
		float GravityFactor = 1.0f;
	};

	// Whether a body pair touches as solids or through a sensor (§9.4: OnCollision* or OnTrigger*).
	enum class PhysicsPairKind : uint8_t
	{
		Collision,
		Trigger
	};

	// An active pair (§9.4), keyed by its two owners, never by body handle, so it survives the rebuild of either body.
	// M20 (Docs/Decisions/0031-m20-contract.md decision 2): a collider pair, the pair of a scripted gathered collider with the
	// partner's body owner, is keyed by (the collider entity, the partner's body owner, kind): Collider is the collider entity,
	// and Low and High are the collider entity and the partner, the lower UUID first. A body pair's Collider is the null UUID,
	// so body pairs keep their order among themselves.
	struct PhysicsPairKey
	{
		UUID Low{};
		UUID High{};
		PhysicsPairKind Kind = PhysicsPairKind::Collision;
		UUID Collider{};

		[[nodiscard]] bool IsColliderPair() const { return Collider.IsValid(); }

		auto operator<=>(const PhysicsPairKey&) const = default;
	};

	// One sub-shape contact of a pair as Jolt reports it (§9.4 step 1): the two bodies' handle values and SubShapeID values,
	// the lower handle first, and whether a character's listener reported it.
	struct PhysicsSubShapeKey
	{
		uint32_t BodyA = 0;
		uint32_t SubShapeA = 0;
		uint32_t BodyB = 0;
		uint32_t SubShapeB = 0;
		bool FromCharacter = false;

		auto operator<=>(const PhysicsSubShapeKey&) const = default;
	};

	// A sub-shape contact's state, and the pairs it counts in. Jolt reports OnContactRemoved for the contacts of bodies that
	// fall asleep (ContactListener "as soon as a body goes to sleep the contacts between that body and all other bodies will
	// receive an OnContactRemoved callback"), although they still touch: such a contact stays, dormant, until a step that
	// began with one of its bodies awake does not report it again (PhysicsSystem.cpp).
	struct PhysicsSubShapeContact
	{
		// The body pair it counts in.
		PhysicsPairKey Pair{};
		// M20: the collider pairs it counts in (at most one for each side whose collider is a scripted gathered collider),
		// sorted.
		std::vector<PhysicsPairKey> ColliderPairs{};
		// The body owners and the collider entities of its two sides, its BodyA's, then its BodyB's (PhysicsSubShapeKey's
		// order), as its records, or the resolution after a shape was replaced in place, last named them.
		std::array<UUID, 2> Owners{};
		std::array<UUID, 2> Colliders{};
		// The first point, the normal from its BodyA's side towards its BodyB's, and the relative speed of its last touching
		// record (of its Added record while it has not touched): the enter contact of a pair it starts without a record of
		// that step (a collider pair whose collider became a scripted gathered collider, or that a resolution moved it to).
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
		float RelativeSpeed = 0.0f;
		bool Dormant = false;
		// M20 (Docs/Decisions/0031-m20-contract.md decision 3): it touched (an Added record that touched, or a Touched record
		// since). A contact that has not touched counts for its pairs but cannot start them.
		bool Touching = true;
	};

	// M37: what decides whether a joint's plan must be composed again (PhysicsSystem.h's M37 paragraph): the fields that
	// change which bodies it joins or whether it is valid. Compared exactly. M69 (Docs/Decisions/0093-m69-joints-ii.md
	// decision 3D): the limit spring (equal limits are valid with one), the twist limits, the six-DOF axes' modes and limits,
	// a path's points, a pulley's fixed points and lengths, and a coupling's names.
	struct PhysicsJointKey
	{
		PhysicsJointType Type = PhysicsJointType::Hinge;
		UUID ConnectedBody{};
		glm::vec3 Anchor = glm::vec3(0.0f);
		glm::vec3 Axis = glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec3 ConnectedAnchor = glm::vec3(0.0f);
		bool UseLimits = false;
		float LowerLimit = 0.0f;
		float UpperLimit = 0.0f;
		float LimitFrequency = 0.0f;
		float TwistMinAngle = 0.0f;
		float TwistMaxAngle = 0.0f;
		std::array<std::array<float, 3>, 6> SixDofLimits{}; // each axis's mode, lower and upper limit
		std::vector<PhysicsJointPathPoint> PathPoints{};
		bool Looping = false;
		glm::vec3 FixedPoint = glm::vec3(0.0f);
		glm::vec3 ConnectedFixedPoint = glm::vec3(0.0f);
		float MinLength = 0.0f;
		float MaxLength = 0.0f;
		std::array<UUID, 2> Coupled{};

		bool operator==(const PhysicsJointKey&) const = default;
	};

	// M37: what a joint in force was made from: a hinge's, slider's or fixed joint's kept frames are formed again when it
	// differs, and a distance joint, which keeps no frames and reads both anchors at each creation, is made again. M69: a
	// point's, swing-twist's, cone's and six-DOF's kept frames as a hinge's; a path's kept path when its points change too; a
	// pulley's kept fixed points (its anchors are read at each creation, as a distance joint's) when its fixed points change
	// too; a coupling's kept phase when its names, its ratio or either named joint's kept frames change.
	struct PhysicsJointFormation
	{
		PhysicsJointType Type = PhysicsJointType::Hinge;
		UUID Body{};
		UUID Connected{};
		PhysicsBodyOrigin ConnectedOrigin = PhysicsBodyOrigin::RigidBody;
		UUID ConnectedBody{};
		glm::vec3 Anchor = glm::vec3(0.0f);
		glm::vec3 Axis = glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec3 ConnectedAnchor = glm::vec3(0.0f);
		// The joint's entity and its ancestors up to its body's owner, inclusive.
		std::vector<UUID> Chain{};
		// M69:
		std::vector<PhysicsJointPathPoint> PathPoints{};
		bool Looping = false;
		glm::vec3 FixedPoint = glm::vec3(0.0f);
		glm::vec3 ConnectedFixedPoint = glm::vec3(0.0f);
		std::array<UUID, 2> Coupled{};
		float Ratio = 0.0f;
		// A coupling: its named joints' kept frames (each joint's Frame and ConnectedFrame) when it meshed.
		std::array<PhysicsJointFrame, 4> CoupledFrames{};

		bool operator==(const PhysicsJointFormation&) const = default;
	};

	// M37: one joint entity the session knows (Scene/PhysicsSystemJoints.cpp): its last plan, its live joint and its kept
	// frames. M69: and each new type's kept state (decision 3D's "Kept state").
	struct PhysicsJointEntry
	{
		UUID Entity{};
		// The plan the last joint composition gave it, and the key it read.
		PhysicsJointPlan Plan{};
		PhysicsJointKey PlannedKey{};
		// The live joint (invalid while it is not in force) and the bodies it joins (the connected one invalid for the world).
		JointHandle Handle{};
		BodyHandle Body{};
		BodyHandle Connected{};
		// The settings the live joint has.
		PhysicsJointSettings Settings{};
		// The kept frames (hinge, slider and fixed joints) on the joint's body and on the connected body, relative to their
		// origins, set only by a creation that succeeded; and what they (or a distance joint in force) were formed from.
		bool HasFrames = false;
		PhysicsJointFrame Frame{};
		PhysicsJointFrame ConnectedFrame{};
		PhysicsJointFormation Formation{};
		// M69: a path joint's kept path (its points in the connected body's space, set at its first creation, and Jolt's path
		// fraction it rode at, copied after every step and before every destruction).
		bool HasPath = false;
		PhysicsJointPath Path{};
		// M69: a pulley's kept fixed points (world space, set at its first creation) and, for a MaxLength of -1, the length it
		// was formed at.
		bool HasFixedPoints = false;
		std::array<glm::vec3, 2> FixedPoints{};
		std::optional<float> FormedLength{};
		// M69: a coupling's kept phase (copied after every step and before every destruction, passed back at every
		// re-creation; absent until it first meshes, and dropped to mesh again) and the joints it couples now.
		std::optional<PhysicsJointCouplingPhase> Phase{};
		std::array<JointHandle, 2> CoupledHandles{};
	};

	// M44: a wheel entity's local Translation and Rotation before the session first placed it (PhysicsSystem.h's M44
	// paragraph, "Kept frames"): what a frame of it is formed from once the engine has written its Transform.
	struct PhysicsWheelAuthoredPose
	{
		glm::vec3 Translation = glm::vec3(0.0f);
		glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	};

	// M44: one vehicle entity the session knows (Scene/PhysicsSystemVehicles.cpp): its last plan, its live vehicle, what that was
	// made of, and its wheels' kept frames.
	struct PhysicsVehicleEntry
	{
		UUID Entity{};
		// The plan the last vehicle composition gave it, and the WheeledVehicle it read, without its driver input
		// (StripPhysicsVehicleInput).
		PhysicsVehiclePlan Plan{};
		WheeledVehicleComponent PlannedVehicle{};
		// The live vehicle (invalid while it is not in force), its body, its wheels' entities in the world's wheel order, and
		// the description it was made of (the wheels with their frames, the settings in force and the cast).
		VehicleHandle Handle{};
		BodyHandle Body{};
		std::vector<UUID> WheelEntities{};
		std::vector<PhysicsVehicleWheelDescription> Wheels{};
		PhysicsVehicleSettings Settings{};
		PhysicsVehicleCast Cast = PhysicsVehicleCast::Cylinder;
		// The driver input applied at the last PreStep (item 4b); unset until the first after a creation.
		std::optional<PhysicsVehicleInput> LastInput{};
		// The kept frames by wheel entity, set only by a creation that succeeded, and kept while the wheel belongs to this
		// vehicle (through any chain, with its components removed and added back, disabled), its WheeledVehicle removed and
		// added back included: dropped when the wheel's entity is destroyed or it comes to belong to another vehicle.
		std::map<UUID, PhysicsVehicleWheelFrame> Frames{};
		// The motion of the live vehicle the session destroyed with its body in this pass (a RigidBody change creating the body
		// again), for its creation again on the new body (PhysicsWorld::RestoreVehicleMotion), with its wheels' entities;
		// dropped at the end of every synchronization.
		std::vector<UUID> CarriedWheels{};
		std::optional<PhysicsVehicleState> Carried{};
	};

	// M44: a wheel entity's local Translation and Rotation from its wheel's pose (PostStep writes them, in PhysicsSystem.cpp).
	struct PhysicsWheelPose
	{
		UUID Entity{};
		glm::vec3 Translation = glm::vec3(0.0f);
		glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	};

	// M49: one layer's part of what a Foliage's bodies are made of (PhysicsFoliageKey): its collider fields, and the asset
	// version of a Mesh collider's mesh (0 for any other).
	struct PhysicsFoliageLayerKey
	{
		AssetHandle Mesh{};
		FoliageCollider Collider = FoliageCollider::None;
		float Radius = 0.0f;
		float Height = 0.0f;
		glm::vec3 HalfExtents = glm::vec3(0.0f);
		glm::vec3 Offset = glm::vec3(0.0f);
		uint64_t MeshVersion = 0;

		bool operator==(const PhysicsFoliageLayerKey&) const = default;
	};

	// M49: what a Foliage's bodies are made of, compared at each synchronization (Scene/PhysicsSystemFoliage.cpp): any
	// difference makes them again. The instances asset and its version, the layers' collider fields, the resolved
	// CollisionLayer, the material and the entity's world scale (baked into the colliders).
	struct PhysicsFoliageKey
	{
		AssetHandle Instances{};
		uint64_t Version = 0;
		std::vector<PhysicsFoliageLayerKey> Layers{};
		uint32_t Layer = 0;
		float Friction = 0.0f;
		float Restitution = 0.0f;
		glm::vec3 WorldScale = glm::vec3(1.0f);

		bool operator==(const PhysicsFoliageKey&) const = default;
	};

	// M49: one foliage body: a cell of its owner's instances (FoliageColliderCell::Key).
	struct PhysicsFoliageBody
	{
		glm::ivec2 Cell = glm::ivec2(0);
		BodyHandle Handle{};
	};

	// M49: one Foliage entity the session knows: what its bodies were made of and where they stand.
	struct PhysicsFoliageEntry
	{
		PhysicsFoliageKey Key{};
		// In cell order; empty when no layer collides or when the last making was refused (its diagnostic raised; made again
		// when the key changes).
		std::vector<PhysicsFoliageBody> Bodies{};
		// The owner's world matrix the bodies were made or last teleported at (compared bit for bit).
		glm::mat4 PlacedMatrix = glm::mat4(1.0f);
		// The cell bodies the last making needed when it was refused for MaxBodies, 0 otherwise: such a Foliage is made again at
		// every synchronization at which they fit beside the bodies the world holds (the W49.2 CPU review's finding 2).
		uint32_t RefusedCells = 0;
	};

	// M70: what a rope's kept start anchor was formed from (PhysicsSystem.h's M70 paragraph): it is formed again when this
	// differs. The resolved start body, the authored Anchor, and the rope's entity and its ancestors up to its start body's
	// owner, inclusive.
	struct PhysicsRopeStartFormation
	{
		UUID Body{};
		PhysicsBodyOrigin BodyOrigin = PhysicsBodyOrigin::RigidBody;
		glm::vec3 Anchor = glm::vec3(0.0f);
		std::vector<UUID> Chain{};

		bool operator==(const PhysicsRopeStartFormation&) const = default;
	};

	// M70: what a rope's kept end anchor was formed from: the end's resolution, the authored ConnectedBody and ConnectedAnchor.
	struct PhysicsRopeEndFormation
	{
		PhysicsRopeEnd End = PhysicsRopeEnd::World;
		UUID Connected{};
		PhysicsBodyOrigin ConnectedOrigin = PhysicsBodyOrigin::RigidBody;
		UUID ConnectedBody{};
		glm::vec3 ConnectedAnchor = glm::vec3(0.0f);

		bool operator==(const PhysicsRopeEndFormation&) const = default;
	};

	// M70: one rope entity the session knows (Scene/PhysicsSystemRopes.cpp): its last plan, its live rope and its kept anchors.
	struct PhysicsRopeEntry
	{
		UUID Entity{};
		// The plan the last rope composition gave it, the ConnectedBody it read and whether its Length lay within [MinLength,
		// MaxLength] (HasValidRopeLength, the composition's "length" reason).
		PhysicsRopePlan Plan{};
		UUID PlannedConnectedBody{};
		bool PlannedLengthValid = false;
		// The live rope (invalid while it is not in force), the start's body it holds (invalid once RemoveBody freed it, until the
		// next synchronization re-targets it), the start's anchor in force, the end in force and the settings in force.
		RopeHandle Handle{};
		BodyHandle Body{};
		glm::vec3 StartInForce = glm::vec3(0.0f);
		PhysicsRopeEndDescription End{};
		PhysicsRopeSettings Settings{};
		// The kept anchors (the start in its body's space; the end in its body's space, or a world point), each formed when the rope
		// is first synchronized or its formation changed, and what they were formed from.
		bool HasStartAnchor = false;
		bool HasEndAnchor = false;
		glm::vec3 StartAnchor = glm::vec3(0.0f);
		glm::vec3 EndAnchor = glm::vec3(0.0f);
		PhysicsRopeStartFormation StartFormation{};
		PhysicsRopeEndFormation EndFormation{};
		// The ConnectedBody whose entity this session's plan last resolved (its body, or the entity disabled), whether the end
		// was held, free or broken: a rope whose connected entity was destroyed in play keeps its rope with the end free
		// (decision 3E), where a ConnectedBody naming no entity from the start is PHYSICS_ROPE_INVALID's "connected".
		UUID SeenEnd{};
	};

	// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3A): the components whose signals mark an entity, in the
	// order their registry names are listed (PhysicsSystem.cpp, MarkComponentNames).
	enum class PhysicsMarkComponent : uint8_t
	{
		RigidBody,
		BoxCollider,
		SphereCollider,
		CapsuleCollider,
		MeshCollider,
		CharacterController,
		MeshRenderer,
		TerrainCollider,
		Terrain,
		MassProperties
	};

	// M65: one mark, in the order the signals came: the entity, the component and how it changed.
	struct PhysicsMark
	{
		UUID Entity{};
		PhysicsMarkComponent Component = PhysicsMarkComponent::RigidBody;
		PhysicsCompositionCause Cause = PhysicsCompositionCause::Written;
	};

	// M65 (decision 3B): what a composition works on: the subtrees it composes (in canonical order of their roots), every
	// entity of them, the entities whose composition inputs changed (a composed body of theirs is described again, as the
	// whole pass describes again a body whose owner or collider was signalled), the owners whose shapes the finders name,
	// and the composition's cause.
	struct PhysicsCompositionWork
	{
		std::vector<UUID> Roots{};
		// Lookups, and iterations whose order never reaches output (the stale bodies are sorted, the shape changes a set).
		std::unordered_set<UUID> Entities{};
		std::set<UUID> Dirty{};
		std::set<UUID> ShapeChanges{};
		PhysicsCompositionEvent Cause{};
	};

	struct PhysicsPair
	{
		// The sub-shape contacts it counts (its reference count is their number); their state is in State::Contacts.
		std::set<PhysicsSubShapeKey> Contacts;
		// The enter was dispatched (to the sides that are flagged), and the exit not yet. A collider pair's callbacks go to its
		// collider's side only.
		bool Active = false;
		bool EnteredLow = false;
		bool EnteredHigh = false;
		// PreStep destroyed a body of the pair, which lost every contact, or a collider pair's collider stopped being a
		// scripted gathered collider: PostStep ends it with a synthesized exit unless a contact re-established it.
		bool Unconfirmed = false;
		// M20 (decision 3): one of its contacts touched since the pair began. An inactive pair enters at the PostStep that
		// sets it; an inactive one that had set it before had its enter dropped (PhysicsSystem.h) and waits for the flush.
		bool Touched = false;
		uint64_t SinceTick = 0;
		// The collider entities of the first sub-shape pair that touched (§9.4 contact.Collider and OtherCollider), on the Low
		// and High sides.
		UUID LowCollider{};
		UUID HighCollider{};
		// A collider pair's: the owner of its collider's body (PhysicsEvent::SelfBody), as its contacts last named it.
		UUID ColliderBody{};
	};

	struct PhysicsSystem::State
	{
		// --- M43: the owner lists (Docs/Decisions/0061-m43-static-scenery.md decision 3) ------------------------------
		// A tick visits only the moving bodies and the bodies whose transforms changed: the scene's world-change list
		// (Scene::OpenWorldChangeList) and what it collected since the last PreStep (`ChangedTransformsAll`: every entity,
		// when it overflowed); the lists derived from Bodies and Characters, made again when a body or character was created,
		// removed or reshaped (`OwnerListsStale`), each kept in canonical order of its live entities until the structure
		// revision moves: the owners of kinematic bodies, of dynamic bodies and of characters; the body owners; the bodies
		// (handle values) that bake each shape-input entity in, and the bodies with asset inputs, with the asset manager's
		// version revision at which their asset inputs were last all found current (AssetManager::GetVersionRevision; none
		// before the first check).
		uint32_t WorldChanges = 0;
		std::vector<entt::entity> ChangedTransforms;
		bool ChangedTransformsAll = false;
		bool OwnerListsStale = true;
		std::optional<uint64_t> OwnerListsStructure{};
		std::vector<entt::entity> KinematicOwners;
		std::vector<entt::entity> WriteBackOwners; // dynamic bodies' and characters' owners
		std::vector<entt::entity> CharacterOwners;
		std::set<UUID> BodyOwners;
		std::map<entt::entity, std::vector<uint32_t>> ShapeInputBodies;
		std::vector<uint32_t> AssetInputBodies;
		std::optional<uint64_t> AssetInputsCurrentAt{};

		// --- Composition, sync and events -----------------------------------------------------------------------------
		PhysicsSystemSpecification Specification{};
		PhysicsLayerTable Layers{};
		Scope<PhysicsWorld> World;
		// The created bodies by BodyHandle value: lookups only (output order comes from the scene's canonical order, §5.1).
		std::map<uint32_t, PhysicsBodyEntry> Bodies;
		// The shapes of mesh colliders (§9.2), shared by the bodies.
		PhysicsMeshShapeCache MeshShapes;
		IPhysicsEventListener* Listener = nullptr; // not owned
		std::vector<PhysicsEvent> LastEvents;
		std::vector<PhysicsDiagnostic> Diagnostics;

		// The body handle value of each (owner, origin), the body each collider entity was gathered into (when it is not the
		// owner), and the owner of each character's inner body.
		std::map<std::pair<UUID, PhysicsBodyOrigin>, uint32_t> BodiesByOwner;
		std::map<UUID, uint32_t> GatheredColliders;
		std::map<uint32_t, UUID> InnerBodies;
		// The pairs (body pairs and M20's collider pairs), the sub-shape contacts with their state and pairs, the sub-shape
		// contacts of each body handle value and the pairs of each owner, a collider pair under its collider and its partner
		// (indexes kept in step with Pairs).
		std::map<PhysicsPairKey, PhysicsPair> Pairs;
		std::map<PhysicsSubShapeKey, PhysicsSubShapeContact> Contacts;
		std::map<uint32_t, std::set<PhysicsSubShapeKey>> ContactsByBody;
		std::map<UUID, std::set<PhysicsPairKey>> PairsByOwner;
		// M20 (Docs/Decisions/0031-m20-contract.md decision 2): the contacts of each gathered collider entity (a side's
		// collider that is not its body's owner), scripted or not, and the collider pairs of each collider entity.
		std::map<UUID, std::set<PhysicsSubShapeKey>> GatheredContacts;
		std::map<UUID, std::set<PhysicsPairKey>> ColliderPairsByCollider;
		// The bodies whose shape or collider table PreStep replaced in place (ReplaceShape): Jolt keeps reporting a contact
		// that persists under its sub-shape IDs, so PostStep resolves the colliders of their contacts again.
		std::set<uint32_t> ReattributedBodies;
		// Dormant contacts a body of which was awake when the coming step began (PreStep end).
		std::set<PhysicsSubShapeKey> EligibleDormantContacts;
		// Every diagnostic raised, by (code, severity, entity, component, subject), and those raised since the listener last heard
		// them.
		std::set<std::tuple<std::string, DiagnosticSeverity, UUID, std::string, std::string>> RaisedDiagnostics;
		std::vector<PhysicsDiagnostic> PendingListenerDiagnostics;

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decisions 3A and 3B): what PreStep and SynchronizeBodies compose
		// from. The marks the physics components' signals (and MeshRenderer's) made since the last look, in their order; the
		// scene's structure change list (Scene::OpenStructureChangeList) and whether a DisabledTag changed since (its signals,
		// so SynchronizeBodies composes at the round a toggle made, as a signal made it compose before); per entity, the
		// composition inputs its last composition read from it (CaptureCompositionInputs: none for an entity without them);
		// the creatable plans whose body or character the world refused (a creation, re-creation or reshape that failed),
		// which make every composition whole while one is kept; the cause record; the world tick of the last PreStep.
		std::vector<PhysicsMark> Marks;
		std::unordered_set<UUID> MarkedEntities; // the entities Marks holds (lookups only)
		uint32_t StructureChanges = 0;
		bool TogglesPending = false;
		// M65 (the W65.1 review's finding 1): the owners whose body, character or foliage FlushDestroyed removed while they
		// stayed in the scene (disabled), composed at the next look if present; and whether the last look saw any change.
		std::set<UUID> FlushedOwners;
		bool LookedAtChanges = false;
		std::unordered_map<UUID, std::vector<std::byte>> ComposedInputs; // lookups only
		std::set<std::pair<UUID, PhysicsBodyOrigin>> RefusedPlans;
		// M65 (decision 3E): the entities of the islands placed since the last composition (AddPlacedIsland), whose new bodies
		// that composition creates in one batch per run of consecutive creations (CreateBodyBatch); emptied after it and at
		// each PreStep's end. Lookups only.
		std::unordered_set<UUID> BatchOwners;
		PhysicsCompositionStats CompositionStats{};
		uint64_t CurrentTick = 0;
		// Entities that became pending destruction or effectively disabled since the last flush (FlushDestroyed visits them).
		std::set<UUID> FlushCandidates;
		// max(1, ceil(60 / FixedHz)) (§9.3).
		uint32_t CollisionSteps = 1;
		// Whether callbacks are running (the step hooks assert it is clear).
		bool Dispatching = false;

		// Scene/PhysicsSystem.cpp.
		void ConnectSignals();
		void DisconnectSignals();
		// M65: a signal of the physics component `Component` that changed it as `Cause` (a mark).
		template<PhysicsMarkComponent Component, PhysicsCompositionCause Cause>
		void OnMark(entt::registry& registry, entt::entity entity);
		// M65: connects the three signals of `Component` as marks (OnMark).
		template<typename Component, PhysicsMarkComponent Mark>
		void ConnectMarkSignals(entt::registry& registry);
		void OnToggled(entt::registry& registry, entt::entity entity);
		void OnEntityLeavingPlay(entt::registry& registry, entt::entity entity);

		[[nodiscard]] bool IsPresent(UUID entity) const;
		// M65 (decision 3B): the marks and structure changes since the last look composed: nothing when none changes what the
		// composition reads (each ignored mark counted, its controller's in-place settings applied), else their units, or the
		// whole scene after "everything", while a refusal is kept, or when the bodies would reach MaxBodies. Returns whether it
		// composed.
		bool ComposeChanges(std::set<UUID>& woken);
		// The whole scene composed (the setup's and every whole composition): ComposePhysicsBodies, then ApplyComposition with
		// `work`'s cause and dirty entities.
		void ComposeWhole(const PhysicsCompositionWork& work, std::set<UUID>& woken);
		// The units of `work` composed and spliced into the kept composition (the units form of ComposePhysicsBodies), then
		// ApplyComposition; false, composing nothing, when the splice would refuse a body for MaxBodies.
		[[nodiscard]] bool ComposeUnits(PhysicsCompositionWork& work, std::set<UUID>& woken);
		// The bodies and characters brought in step with `composition`, as the whole pass did: the diagnostics raised, the
		// stale bodies removed (sorted), then, in canonical order, each creatable plan's body or character created,
		// re-created (settings, description) or reshaped (`work`'s dirty entities' bodies described again); then the joints,
		// vehicles and foliage. Unless `whole`, only the plans and bodies of `work`'s entities and of its ShapeChanges' owners
		// (the rest are as the composition wants them).
		void ApplyComposition(PhysicsComposition composition, const PhysicsCompositionWork& work, bool whole, std::set<UUID>& woken);
		// M65: the composition inputs of `entity` (decision 3A), as bytes compared bit for bit: empty when it holds none.
		[[nodiscard]] std::vector<std::byte> CaptureCompositionInputs(ConstEntity entity) const;
		// M65: a character's in-place settings (GravityFactor, InheritGroundVelocity, RideGround) from its component, which
		// need no composition.
		void ApplyCharacterSettings(ConstEntity owner);
		// M65: whether the subtree of `root` holds a component the composition reads plans from, or an entity whose inputs it
		// recorded.
		[[nodiscard]] bool HoldsComposedEntity(ConstEntity root) const;
#if defined(ENGINE_DEBUG)
		// M65 (decision 3B): the Debug full-composition check after an incremental composition (PhysicsSystem.cpp).
		void VerifyComposition(const std::set<std::pair<UUID, PhysicsBodyOrigin>>& refused) const;
#endif
		// The bodies of `owners` reshaped (ReplaceShape), in canonical order of the owners when `canonical` (a look saw a change,
		// where a whole pass reshaped in plan order), else in UUID order.
		void RefreshShapes(const std::set<UUID>& owners, bool canonical, std::set<UUID>& woken);
		// The owners of the bodies whose shapes changed: of every body (`owners` null), or of the bodies of `owners`. A present
		// owner's shape inputs are captured again and compared, entities included (a reparent above the owner or between it
		// and a collider); any other compares the inputs it has.
		[[nodiscard]] std::set<UUID> FindShapeChanges(const std::unordered_set<UUID>* owners) const;
		// Whether the shape inputs of `entry` changed (captured again for a present owner) or an asset input did.
		[[nodiscard]] bool IsShapeChanged(const PhysicsBodyEntry& entry) const;
		// Whether an asset input of `entry` (a mesh collider's mesh, a terrain's heightfield) has another version now.
		[[nodiscard]] bool HasAssetInputChanged(const PhysicsBodyEntry& entry) const;
		// M43: the owners of the bodies whose shape inputs were written since the last PreStep or whose asset inputs changed
		// version, as FindShapeChanges finds them over every body; the asset inputs are compared only after the asset
		// manager's version revision moved (AssetInputsCurrentAt). M65: `written` set when a written transform named one.
		[[nodiscard]] std::set<UUID> FindWrittenShapeChanges(bool& written);
		// M65: the world-change list's entries since the last take appended to ChangedTransforms (PreStep empties it at its
		// end), so a composition at a start flush round sees what PreStep will.
		void TakeWorldChanges();
		// M43: the owner lists made again when stale or when the structure revision moved since.
		void RefreshOwnerLists();
		// M43: `owners` set to the live, distinct handles of `ids`, in canonical order.
		void CollectOwnerHandles(const std::vector<UUID>& ids, std::vector<entt::entity>& owners) const;
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3B): the bodies-and-characters part of
		// `owner` through `sink` (PhysicsStateSink.h): each of its bodies in BodyOrigins order (Owner, Pose position and
		// rotation, State linear and angular velocity and sleep byte), then its character (Owner, Pose, State velocity, zero
		// angular velocity, a 0 sleep byte and its air momentum); nothing for an owner with neither.
		void AppendBodiesPart(UUID owner, PhysicsStateSink& sink) const;
		[[nodiscard]] std::vector<PhysicsShapeInput> CaptureShapeInputs(const PhysicsBodyPlan& plan) const;
		[[nodiscard]] std::vector<PhysicsAssetInput> CaptureAssetInputs(const PhysicsBodyPlan& plan) const;
		[[nodiscard]] bool CreateBody(const PhysicsBodyPlan& plan, std::optional<std::pair<glm::vec3, glm::vec3>> velocities);
		// CreateBody in two halves (M65, decision 3E: an island's bodies in one batch): the shape, the checks and the body's
		// description, a refusal raised (nullopt); then the entry of the body the world made.
		[[nodiscard]] std::optional<PendingBody> PrepareBody(const PhysicsBodyPlan& plan, std::optional<std::pair<glm::vec3, glm::vec3>> velocities);
		void AddCreatedBody(PendingBody pending, BodyHandle handle);
		// The new bodies of `plans` (consecutive creations of one composition, in canonical order) through one
		// PhysicsWorld::CreateBodies; when the world refuses the batch, each in turn as CreateBody would. `refused` receives the
		// plans refused.
		void CreateBodyBatch(std::span<const PhysicsBodyPlan* const> plans, std::set<std::pair<UUID, PhysicsBodyOrigin>>& refused);
		void AssignPlan(PhysicsBodyEntry& entry, const PhysicsBodyPlan& plan);
		void RemoveBody(uint32_t handle, std::set<UUID>& woken);
		[[nodiscard]] bool ReplaceShape(PhysicsBodyEntry& entry, const PhysicsBodyPlan& plan, std::set<UUID>& woken);
		[[nodiscard]] bool CreateCharacter(const PhysicsBodyPlan& plan, std::optional<glm::vec3> velocity);
		void RemoveCharacter(UUID owner, std::set<UUID>& woken);
		void WakeOwners(const std::set<UUID>& owners);
		void CollectPartners(UUID owner, std::set<UUID>& partners) const;

		// Records a new contact `key` in the body pair `pair` (which exists) and in the indexes, and returns its state.
		PhysicsSubShapeContact& AddContact(const PhysicsSubShapeKey& key, const PhysicsPairKey& pair);
		// Removes a contact from its pairs and the indexes; the pairs stay, for PostStep's transitions.
		void EraseContact(const PhysicsSubShapeKey& key);
		// Removes a pair: a body pair with its contacts; a collider pair from its contacts, which stay in their body pair.
		void ErasePair(const PhysicsPairKey& key);
		void PurgeBodyContacts(uint32_t handle, std::set<UUID>& partners);
		// M20: sets the owners and colliders of a contact's sides, moving it between the gathered colliders' contacts and
		// unlinking it from the collider pairs of a side's previous collider.
		void SetContactSides(const PhysicsSubShapeKey& key, PhysicsSubShapeContact& contact, const std::array<UUID, 2>& owners,
			const std::array<UUID, 2>& colliders);
		// M20: counts the contact in the collider pair `pair` (which exists), or no longer.
		void LinkColliderPair(const PhysicsSubShapeKey& key, PhysicsSubShapeContact& contact, const PhysicsPairKey& pair);
		void UnlinkColliderPair(const PhysicsSubShapeKey& key, PhysicsSubShapeContact& contact, const PhysicsPairKey& pair);
		// M20 (decision 2): whether `entity` is a scripted gathered collider: present (IsPresent), its colliders gathered into
		// another owner's body (GatheredColliders), and its Script component naming a script. The system reads the component
		// alone, never the script or a VM.
		[[nodiscard]] bool IsScriptedGatheredCollider(UUID entity) const;

		// Records a diagnostic once per (code, severity, entity, subject) and logs it, unless `alreadyLogged` (the world's own
		// PHYSICS_LIMIT_EXCEEDED warning near a limit, PhysicsWorldLimits; the body limit's refusals after the first).
		void RaiseDiagnostic(PhysicsDiagnostic diagnostic, bool alreadyLogged = false);
		// The diagnostic of a body or character that `error` refused, on the component (and `field`, when given) at fault: a
		// RigidBody plan's `fieldComponent` when given (M44: MassProperties), else the RigidBody.
		void RaiseBodyError(const PhysicsBodyPlan& plan, const Error& error, std::string_view field = {}, std::string_view fieldComponent = {});
		// M44: the diagnostic of a Dynamic body that PhysicsShape::CheckDynamicBody refused with `settings`' mass, degrees of
		// freedom and mass override, on the MassProperties when only its override causes the refusal (GetDynamicBodyFault).
		void RaiseDynamicBodyError(const PhysicsBodyPlan& plan, const PhysicsShape& shape, const BodyDescription& settings, const Error& error);
		void DeliverPendingDiagnostics();

		[[nodiscard]] const PhysicsBodyEntry* FindOwnedBody(UUID owner, PhysicsBodyOrigin origin) const;
		[[nodiscard]] PhysicsBodyEntry* FindOwnedBody(UUID owner, PhysicsBodyOrigin origin);
		// The entry of the body `handle` that an index (BodiesByOwner, GatheredColliders) names; verified to exist.
		[[nodiscard]] const PhysicsBodyEntry* FindBody(uint32_t handle) const;
		[[nodiscard]] PhysicsBodyEntry* FindBody(uint32_t handle);
		[[nodiscard]] Result<PhysicsBodyEntry*> FindRigidBody(UUID entity);
		[[nodiscard]] Result<const PhysicsBodyEntry*> FindRigidBody(UUID entity) const;

		// --- Characters, queries and bounds --------------------------------------------------------------------------
		// The created characters by owner UUID. Their lifecycle (CreateCharacter, RemoveCharacter, the teleports and updates
		// of PreStep step 5 and the write-back of PostStep) is in PhysicsSystem.cpp, because the step phases and the rebuilds
		// own it; InnerBodies maps each character's inner body to its owner.
		std::map<UUID, PhysicsCharacterEntry> Characters;
		// M48 (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md, the W48.2 record): each character's
		// pending move by owner (MoveCharacter), until PreStep's item 5 consumes it. Kept apart from the character's entry,
		// so a field write that creates the character again in the same PreStep's items 1-2 keeps the tick's move.
		std::map<UUID, PhysicsCharacterMove> PendingMoves;

		// The owner of the character whose inner body is `body` (InnerBodies); the invalid UUID when `body` is no character's.
		[[nodiscard]] UUID FindCharacterOwner(BodyHandle body) const;
		// The script-facing state of `controller`'s character after its last update (PhysicsSystemCharacters.cpp), its ground
		// collider resolved through ResolveHit.
		[[nodiscard]] PhysicsCharacterState MakeCharacterState(const CharacterController& controller) const;
		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3D): whether `entity` is present (valid, not effectively
		// disabled) and holds a CharacterController whose character the physics has not made yet (a controller added this tick,
		// or one it refuses), which answers as a character in the air (PhysicsSystemCharacters.cpp).
		[[nodiscard]] bool AwaitsCharacter(UUID entity) const;

		// The query helpers (PhysicsSystemQueries.cpp):
		//   - ResolveHit: the collider entity and the body owner of a world hit on collider index `collider` of `body`: the
		//     body's entry (Bodies) and its collider table, or, for a character's inner body, the character's entity for both;
		//     nullopt for a body the system does not know, or one whose owner or collider entity is pending destruction or
		//     disabled (IsPresent).
		//   - FindOwnedBodyHandle: the body `owner` owns, as PhysicsSystem::GetBodyInfo chooses it (its RigidBody, character
		//     or implicit static body, before its implicit sensor body); the invalid handle when it owns none.
		[[nodiscard]] std::optional<PhysicsOverlapHit> ResolveHit(BodyHandle body, uint32_t collider) const;
		[[nodiscard]] BodyHandle FindOwnedBodyHandle(UUID owner) const;

		// --- Collider surfaces (M36, Docs/Decisions/0053-m36-contact-surfaces.md decision 3; PhysicsSystemSurfaces.cpp) ----
		// The entities whose ColliderSurface was added, changed or removed since the last PreStep (the component's signals,
		// which never make a composition mark, so a surface write never recomposes the scene).
		std::set<UUID> DirtySurfaces;

		void OnSurfaceChanged(entt::registry& registry, entt::entity entity);
		// The surfaces of `entry`'s solid colliders whose entity has a ColliderSurface, in collider order: its Friction and
		// Restitution, and its SurfaceVelocity turned from the entity's axes into the body's (the owner's inverse world rotation
		// times the entity's world rotation; the velocity itself for the owner's own colliders). None for a sensor body.
		[[nodiscard]] std::vector<PhysicsColliderSurface> CollectSurfaces(const PhysicsBodyEntry& entry) const;
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): the layer surfaces of `entry`'s solid TerrainColliders:
		// each layer that names a Surface, its Friction and Restitution, in collider then layer order. None for a sensor body.
		[[nodiscard]] std::vector<PhysicsLayerSurface> CollectLayerSurfaces(const PhysicsBodyEntry& entry) const;
		// Sends `entry`'s surfaces to the world (PhysicsWorld::SetColliderSurfaces) when it has some or had some; M54: and its
		// layer surfaces (PhysicsWorld::SetLayerSurfaces) the same way.
		void SendSurfaces(PhysicsBodyEntry& entry);
		// PreStep, after its rebuilds: sends the surfaces of every body that holds a collider of a DirtySurfaces entity, in
		// body handle order, and empties the set.
		void RefreshSurfaces();
		// The created solid body (a RigidBody's or an implicit static body, never a sensor's) that holds the colliders of
		// `entity`, which is present (IsPresent): its RigidBody's or implicit static body when the entity owns one holding its
		// own colliders, else the body they were gathered into; null when the entity has no solid collider in a created body.
		[[nodiscard]] const PhysicsBodyEntry* FindColliderBody(UUID entity) const;
		// --- Joints (M37, Scene/PhysicsSystemJoints.cpp; PhysicsSystem.h's M37 paragraph) -------------------------------
		// The last Rebuild's body composition (the joints' input), the joint entities by UUID (so every walk is in UUID
		// order), what changed since the joints were last synchronized, and the last PostStep's breaks.
		PhysicsComposition Composition{};
		std::map<UUID, PhysicsJointEntry> Joints;
		// A joint component changed, or a body was created or removed: SynchronizeJoints has work.
		bool JointsChanged = false;
		// The bodies were composed again or a joint component was added or removed: the joint plan is composed again.
		bool JointPlansStale = false;
		// The joint entities whose components changed (their plan is composed again when their key changed).
		std::set<UUID> ChangedJoints;
		std::vector<PhysicsJointBreak> LastJointBreaks;

		void OnJointChanged(entt::registry& registry, entt::entity entity);
		void OnJointAddedOrRemoved(entt::registry& registry, entt::entity entity);
		void ConnectJointSignals(entt::registry& registry);
		void DisconnectJointSignals(entt::registry& registry);
		// Brings the joints in step with the scene and the bodies (PhysicsSystem.h's M37 paragraph); nothing unless
		// JointsChanged. M69: the plain joints first, then the couplings.
		void SynchronizeJoints();
		// M69: the coupling pass's work on one coupling entity `id` (`entity`, read as `fields`): in force while both named
		// joints are, made with its kept phase, formed again when its formation moved.
		void SynchronizeCoupling(UUID id, ConstEntity entity, PhysicsJointEntry& entry, const PhysicsJointFields& fields, bool& inForceChanged);
		// A composition's hook: keeps `composition` (the pass's bodies) for the joints' plans and synchronizes every joint over it.
		void SynchronizeJointsAfterRebuild(PhysicsComposition composition);
		// Destroys every live joint of the body `handle` (RemoveBody, before the body) and marks the joints for the next
		// synchronization.
		void RemoveBodyJoints(BodyHandle handle);
		// The break pass at the start of PostStep: fills LastJointBreaks.
		void BreakJoints(uint64_t tick);
		// Delivers LastJointBreaks to the listener (the end of PostStep).
		void DispatchJointBreaks();
		// FlushDestroyed's part: the joints of `candidates` that left play (a destroyed entity's entry goes, a disabled one's
		// keeps its frames).
		void RemoveLeavingJoints(const std::set<UUID>& candidates);
		// The joint part of the state hash (AppendStateHash): AppendJointPart for every joint with kept state, in canonical
		// order of its live entity.
		void AppendJointHash(PhysicsStateSink& sink) const;
		// M71: the joint part of `owner`, AppendJointEntryHash of its entry; nothing without kept state.
		void AppendJointPart(UUID owner, PhysicsStateSink& sink) const;
		// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3E, through M71's sink since the landing): one joint entity's part,
		// a function of its entry: its UUID (Owner), then (State) its kept frames (the hinge, slider, fixed, point, swing-twist,
		// cone and six-DOF joints), its kept path and fraction, its kept fixed points and formed length, or its phase (the
		// world's while in force, so a placement since the step shows).
		void AppendJointEntryHash(UUID entity, const PhysicsJointEntry& entry, PhysicsStateSink& sink) const;
		// Whether any joint has kept state (the hash's joint part is not empty). M69: any kept frames, path, fixed points or phase.
		[[nodiscard]] bool HasKeptJointFrames() const;
		// Destroys every live joint (the session's end, before the bodies); the world's destructor would too.
		void DestroyAllJoints();
		// M69: copies each coupling's phase and each path joint's fraction in force from the world into its entry (after
		// every step and before any destruction), so a joint made again continues where it was.
		void KeepJointStates();
		// M69: destroys the live joint of `entry` (keeping every joint's state first) and forgets the handles of the couplings
		// the world destroyed with it.
		void DestroyJoint(PhysicsJointEntry& entry);

		// --- Vehicles (M44, Scene/PhysicsSystemVehicles.cpp; PhysicsSystem.h's M44 paragraph) --------------------------------
		// The vehicle entities by UUID (every walk in UUID order) and what changed since the vehicles were last synchronized.
		std::map<UUID, PhysicsVehicleEntry> Vehicles;
		// A WheeledVehicle or VehicleWheel changed, a body was created or removed, or a vehicle left play: SynchronizeVehicles
		// has work.
		bool VehiclesChanged = false;
		// The bodies were composed again, or a vehicle component was added or removed: the vehicle plan is composed again.
		bool VehiclePlansStale = false;
		// A body was created or removed, or a vehicle left play: the vehicles in force are checked against their bodies.
		bool VehicleBodiesChanged = false;
		// The entities whose vehicle components changed: a vehicle whose fields beyond its driver input are as planned
		// changes nothing but its input; any other change composes the plan again.
		std::set<UUID> ChangedVehicles;
		// Every wheel entity a kept frame was formed for, with its local pose of that moment, before the engine wrote its
		// Transform: a frame formed for it later (it joins another vehicle) is formed from this pose, never from one the engine
		// wrote. Dropped when the wheel's entity is destroyed; hashed after the vehicles.
		std::map<UUID, PhysicsWheelAuthoredPose> AuthoredWheelPoses;

		void OnVehicleChanged(entt::registry& registry, entt::entity entity);
		void OnVehicleAddedOrRemoved(entt::registry& registry, entt::entity entity);
		void ConnectVehicleSignals(entt::registry& registry);
		void DisconnectVehicleSignals(entt::registry& registry);
		// Brings the vehicles in step with the scene and the bodies (PhysicsSystem.h's M44 paragraph); nothing unless
		// VehiclesChanged, and nothing beyond the comparison for a write of driver input alone.
		void SynchronizeVehicles();
		// Rebuild's hook, after the joints': synchronizes every vehicle over the pass's body composition (Composition).
		void SynchronizeVehiclesAfterRebuild();
		// Destroys the live vehicle of the body `handle` (RemoveBody, before its joints and the body), keeping its motion for a
		// creation again in the same pass, and marks the vehicles for the next synchronization.
		void RemoveBodyVehicles(BodyHandle handle);
		// M43's rule for a per-tick pass (ADR 0060's ledger, "Rules for every pass a later lander adds"): `owners` set to the
		// live entities of the vehicle entries (Vehicles' keys), in canonical order (CollectOwnerHandles), so items 4b, the
		// wheel poses and the hash's vehicle part visit the vehicles alone, never the whole canonical order.
		void CollectVehicleOwners(std::vector<entt::entity>& owners) const;
		// PreStep's item 4b: each live vehicle's driver input from its WheeledVehicle, in canonical order of the vehicles
		// (CollectVehicleOwners, the visits added to Scene::AddEntitiesVisited), waking a sleeping body whose Throttle is not 0
		// or whose input differs from the last applied one.
		void ApplyVehicleInput();
		// PostStep's wheel poses: each present wheel entity of a live vehicle, in canonical order of the vehicles
		// (CollectVehicleOwners, the visits added to Scene::AddEntitiesVisited) and then wheel order, with the local Translation
		// and Rotation its wheel's pose gives it (PhysicsSystem.cpp writes those that differ bit for bit and marks them written).
		[[nodiscard]] std::vector<PhysicsWheelPose> CollectWheelPoses() const;
		// FlushDestroyed's part: the vehicles of `candidates` that left play (a destroyed entity's entry goes, a disabled one's
		// keeps its frames), a destroyed wheel's frames and authored pose, and the plans composed again at the next
		// synchronization (a wheel may have left).
		void RemoveLeavingVehicles(const std::set<UUID>& candidates);
		// The vehicle part of the state hash (AppendStateHash), after the joint part: AppendVehiclePart for every vehicle in
		// canonical order of its live entity, then AppendWheelPosePart for every placed wheel in UUID order.
		void AppendVehicleHash(PhysicsStateSink& sink) const;
		// M71: the vehicle part of `owner` (Owner, State each kept frame with its wheel's UUID and, while in force, the
		// engine's state); nothing without kept frames.
		void AppendVehiclePart(UUID owner, PhysicsStateSink& sink) const;
		// M71: the placed wheel `wheel`'s authored pose (Owner, Pose its local translation and rotation); nothing without one.
		void AppendWheelPosePart(UUID wheel, PhysicsStateSink& sink) const;
		// Whether any vehicle has kept frames or any placed wheel an authored pose (the hash's vehicle part is not empty).
		[[nodiscard]] bool HasKeptVehicleFrames() const;
		// Destroys every live vehicle (the session's end, before the joints and the bodies); the world's destructor would too.
		void DestroyAllVehicles();
		// The solver priorities of every constraint in force (§9.10, §9.11): the joints take their entities' ranks in UUID order
		// from 0, then the vehicles theirs, then (M70) the ropes theirs, so no two share a priority; called whenever a set in force
		// changes.
		void RankConstraints();

		// --- Buoyancy (M47, Docs/Decisions/0065-m47-water.md decision 3; Scene/PhysicsSystemBuoyancy.cpp) -----------------
		// Per owner holding a Buoyancy, by UUID: the fluid planes and settings its body was last applied with (runtime state,
		// never hashed; the wake rule compares them bit for bit) and the report of that application (physics.bodyInfo's
		// buoyancy).
		std::map<UUID, PhysicsBuoyancyEntry> Buoyancy;

		// PreStep item 4c: floats every effectively enabled Buoyancy's Dynamic body, in canonical order of the owners, on the
		// planes its colliders' waters give at `step`'s world time; reports one that cannot float (PHYSICS_BUOYANCY_INVALID).
		void ApplyBuoyancyItem(const SimStep& step);

		// --- Foliage (M49, Docs/Decisions/0068-m49-scatter.md decision 3G; Scene/PhysicsSystemFoliage.cpp) --------------------
		// The Foliage entities the session knows, by UUID, and the owner of each foliage body by its handle value: kept apart
		// from Bodies and BodiesByOwner (a foliage body has no composition plan and no collider table), so a contact or a
		// query hit on one resolves to its owner through FindFoliageOwner.
		std::map<UUID, PhysicsFoliageEntry> Foliage;
		std::map<uint32_t, UUID> FoliageBodies;
		// A Foliage changed, was added or removed: SynchronizeFoliage visits every Foliage.
		bool FoliageChanged = false;
		// The structure revision and the asset manager's version revision of the last visit of every Foliage (none before the
		// first): a move of either visits every Foliage again.
		std::optional<uint64_t> FoliageStructure{};
		std::optional<uint64_t> FoliageAssets{};

		void OnFoliageChanged(entt::registry& registry, entt::entity entity);
		void ConnectFoliageSignals(entt::registry& registry);
		void DisconnectFoliageSignals(entt::registry& registry);
		// Brings the foliage bodies in step with the scene (PhysicsSystem.h's M49 paragraph): every Foliage, in canonical order,
		// when `all`, a Foliage changed, or the structure or an asset version moved; otherwise CollectFoliageVisits'. A Foliage
		// whose key changed, or refused for MaxBodies whose bodies now fit, gets its bodies made again, one whose world matrix
		// alone changed has them teleported. The visits are added to Scene::AddEntitiesVisited; a visit of every Foliage that an
		// asset event alone caused counts CollectFoliageVisits' as the pass without it would (M43's rule: the count is a
		// rendering session's and a headless one's alike). Bodies removed wake their partners into `woken`.
		void SynchronizeFoliage(bool all, bool transforms, std::set<UUID>& woken);
		// SynchronizeFoliage's work for one Foliage entity `handle` (live): nothing while it is leaving play (pending destruction
		// or disabled: it keeps what it has until FlushDestroyed); its bodies made again when its key changed, else teleported
		// when its world matrix changed (a pose beyond the physics range is not applied: the bodies stay), or made again when
		// they were refused for MaxBodies and now fit.
		void SynchronizeFoliageOwner(entt::entity handle, std::set<UUID>& woken);
		// The Foliage entities a synchronization without a full visit visits, in canonical order: those refused for MaxBodies
		// whose bodies now fit and, when `transforms` (PreStep), those whose world matrix changed (ChangedTransforms).
		[[nodiscard]] std::vector<entt::entity> CollectFoliageVisits(bool transforms) const;
		// The bodies of the Foliage of `handle` at `world`, on project layer `layer`: none when no layer collides, and none, with
		// the diagnostic raised, when its instances do not load, a cell's shape is refused, they do not fit MaxBodies beside the
		// bodies the world holds (PHYSICS_LIMIT_EXCEEDED, `refusedCells` their number) or the world refuses one.
		[[nodiscard]] std::vector<PhysicsFoliageBody> MakeFoliageBodies(entt::entity handle, uint32_t layer, const glm::mat4& world, uint32_t& refusedCells);
		// Whether `cells` more bodies fit beside the bodies the world holds (MaxBodies).
		[[nodiscard]] bool FoliageFits(size_t cells) const;
		// Destroys `owner`'s foliage bodies (their contacts purged, their partners added to `woken`) and forgets its entry.
		void RemoveFoliage(UUID owner, std::set<UUID>& woken);
		// The owner of the foliage body `body`; the invalid UUID when `body` is no foliage body.
		[[nodiscard]] UUID FindFoliageOwner(BodyHandle body) const;
		// The foliage part of the state hash (AppendStateHash), after the vehicle part: AppendFoliagePart for every owner with
		// foliage bodies, in canonical order.
		void AppendFoliageHash(PhysicsStateSink& sink) const;
		// M71: the foliage part of `owner`: each of its bodies in cell order (Owner, State its cell, Pose its position and
		// rotation); nothing without foliage bodies.
		void AppendFoliagePart(UUID owner, PhysicsStateSink& sink) const;
		// Destroys every foliage body (the session's end, before the other bodies).
		void DestroyAllFoliage();

		// --- Ropes (M70, Docs/Decisions/0094-m70-ropes.md decision 3F; Scene/PhysicsSystemRopes.cpp) -----------------------------
		// The rope entities by UUID (every walk in UUID order), what changed since the ropes were last synchronized, the last
		// PostStep's breaks and the air source (not owned).
		std::map<UUID, PhysicsRopeEntry> Ropes;
		// A Rope changed, or a body was created or removed: SynchronizeRopes has work.
		bool RopesChanged = false;
		// The bodies were composed again, a Rope was added or removed, or a rope or its end left play: the plan is composed again.
		bool RopePlansStale = false;
		// The rope entities whose Rope changed (their plan is composed again when their ConnectedBody changed).
		std::set<UUID> ChangedRopes;
		std::vector<PhysicsRopeBreak> LastRopeBreaks;
		const IPhysicsAirSource* AirSource = nullptr; // not owned

		void OnRopeChanged(entt::registry& registry, entt::entity entity);
		void OnRopeAddedOrRemoved(entt::registry& registry, entt::entity entity);
		void ConnectRopeSignals(entt::registry& registry);
		void DisconnectRopeSignals(entt::registry& registry);
		// Brings the ropes in step with the scene and the bodies (PhysicsSystem.h's M70 paragraph); nothing unless RopesChanged.
		void SynchronizeRopes();
		// A composition's hook, after the foliage: synchronizes every rope over the pass's body composition (Composition).
		void SynchronizeRopesAfterRebuild();
		// The bookkeeping of RemoveBody for the body `handle`, before the world frees its rope ends (PhysicsWorld::DestroyBody):
		// the ropes it holds lose it, and are marked for the next synchronization.
		void RemoveBodyRopes(BodyHandle handle);
		// M43's rule for a per-tick pass: `owners` set to the live entities of the rope entries, in canonical order.
		void CollectRopeOwners(std::vector<entt::entity>& owners) const;
		// PreStep's item 4d: each rope in force, in canonical order, runs its winch (writing Length when it moved) and takes its
		// air at `step`'s world time.
		void ApplyRopeItem(const SimStep& step);
		// The break pass of PostStep, after the joints': fills LastRopeBreaks and writes Broken.
		void BreakRopes(uint64_t tick);
		// PostStep: each rope entity's RopeStateComponent written (its rope in force) or removed (not in force).
		void WriteRopeStates();
		// Delivers LastRopeBreaks to the listener (the end of PostStep, after the joint breaks).
		void DispatchRopeBreaks();
		// FlushDestroyed's part: the ropes of `candidates` that left play go (a destroyed entity's entry too), and the plans are
		// composed again at the next synchronization (an end may have left).
		void RemoveLeavingRopes(const std::set<UUID>& candidates);
		// Whether any rope is in force (the hash's rope part is not empty).
		[[nodiscard]] bool HasRopesInForce() const;
		// The rope part of the state hash (AppendStateHash), after the foliage part: AppendRopePart for every rope in force,
		// in canonical order of its live entity.
		void AppendRopeHash(PhysicsStateSink& sink) const;
		// M70 through M71's sink (Docs/Decisions/0094-m70-ropes.md decision 3G, the landing): the rope part of `owner`, nothing
		// unless its rope is in force: its UUID (Owner), then (State) the bits of its kept start and end anchors and the
		// world's rope state as PhysicsWorld::AppendRopeState lays it out, the cable's anchor and points among it; under a Pose
		// sink only the cable's place, its anchor (on RopeCableAnchorGrid, so exact in float) and its points (relative to it),
		// through Pose and with no other read.
		void AppendRopePart(UUID owner, PhysicsStateSink& sink) const;
		// Destroys every live rope (the session's end, before the vehicles, joints and bodies); the world's destructor would too.
		void DestroyAllRopes();
		// The entity of the rope `handle` holds in force; the invalid UUID when none does.
		[[nodiscard]] UUID FindRopeEntity(RopeHandle handle) const;
	};

}
