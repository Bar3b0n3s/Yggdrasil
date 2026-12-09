#pragma once

#include "Engine/Asset/Asset.h"
#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsTypes.h"

#include <glm/glm.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// The physics composition rules (Architecture §5.3 "Physics composition rules", §9.2): which bodies a scene's components
// make, which colliders each body is built from, and what cannot be simulated as authored. One pure function, used by
// the play session's PhysicsSystem (which creates the bodies) and by the project validator and collider debug draw (which
// report and draw them), so the rules exist once.
//
// The rules, over effectively enabled entities only (HierarchyDisabledTag excluded; an edit scene, which has no such tag,
// is read through DisabledTag on the entity and its ancestors):
//   - An entity with a RigidBody owns a body (PhysicsBodyOrigin::RigidBody) of its Type. Its own colliders, and the solid
//     colliders of descendants that have no RigidBody or CharacterController of their own (and none between them and the
//     owner), form the body's shape: one collider alone, or a StaticCompoundShape (§5.3 "Solid colliders", "Shared static
//     bodies"). Its colliders must agree on IsTrigger (PHYSICS_MIXED_TRIGGER); when they are all triggers the body is a
//     sensor, which a Dynamic body cannot be (PHYSICS_DYNAMIC_TRIGGER). A sensor of Type Static is planned Kinematic:
//     triggers are Kinematic and kept active, so they also detect sleeping bodies (§9.2; Jolt's static sensors see only
//     active ones), and it follows its entity through MoveKinematic every PreStep like an implicit sensor body.
//     Descendants' trigger colliders never join it. A RigidBody left without any collider (a level root whose children
//     are all triggers, a collider removed at run time) is listed but makes no body: Jolt needs a shape, and the body
//     would collide with nothing.
//   - An entity with a CharacterController owns a character (PhysicsBodyOrigin::Character, §9.6) whose shape is its capsule.
//     Solid colliders on it and on its collider-only descendants form no body (the capsule is the character's shape).
//   - Solid colliders with no RigidBody on their entity or an ancestor (and no CharacterController above them) form an
//     implicit static body owned by their entity (PhysicsBodyOrigin::ImplicitStatic), one per entity: its own solid
//     colliders, plus those of collider-only descendants below it, exactly as a RigidBody would gather them.
//   - Trigger colliders on an entity without its own RigidBody form an implicit sensor body owned by that entity
//     (PhysicsBodyOrigin::ImplicitSensor): Kinematic, following the entity's world pose through MoveKinematic every
//     PreStep (§5.3 "Trigger colliders"). Only the entity's own trigger colliders belong to it.
//   - Implicit bodies are on the layer of the nearest ancestor RigidBody, else on layer 0 ("Default"): collider
//     components have no layer of their own (Docs/Decisions/0014-m11-decisions.md decision 10).
//   - M26 (Docs/Decisions/0037-m26-contract.md decision 21): a TerrainCollider is a solid collider (PhysicsColliderType::
//     Terrain) when its entity's Terrain has a Heightfield; without one it makes no collider, and so no body of its own (its
//     TERRAIN_NO_HEIGHTFIELD warning is the project validator's). It joins bodies as any solid collider does: a Dynamic
//     RigidBody refuses it (PHYSICS_NONCONVEX_DYNAMIC, a height field being no convex shape). The one departure from the
//     layer rule above: the implicit static body its own entity owns and that holds it is on the TerrainCollider's Layer
//     (and the session gives that body the TerrainCollider's Friction and Restitution); under a RigidBody or an ancestor's
//     implicit body the three are unused.
//   - Every body's collision group (PhysicsBodyPlan::CollisionGroup) is the UUID of the nearest entity at or above its
//     owner that has a RigidBody or a CharacterController: the owner itself for RigidBody and Character bodies, the body
//     or character a trigger is attached to for an implicit sensor body, none for implicit static bodies. Bodies of one
//     group never collide (BodyDescription::CollisionGroup), so a trigger attached to a moving ball or the pickup radius
//     of a character never reports its own body or character (§5.3 "a trigger attached to a moving ball ... just works").
//   - A body's colliders are ordered: the owner's own, in BuiltinComponents order (BoxCollider, SphereCollider,
//     CapsuleCollider, MeshCollider, then M26's TerrainCollider), then each gathered descendant in canonical order (§5.1),
//     each in component order.
//     A collider's index in that order is its sub-shape user data (§9.2 "Collider identity in compounds").
//   - Bodies are listed in canonical order of their owners; an owner of both an implicit static and an implicit sensor body
//     lists the static one first. This is the order the session creates them in (§9.2 "Bodies are created in canonical
//     order"), so body handles are deterministic.
//
// Determinism: a pure function of the scene and its arguments; canonical order throughout. Main thread (the scene).
//
// Frozen by the M11 contract (Docs/Decisions/0014-m11-decisions.md decision 10); M26, which owns PhysicsComposition in
// phase 3 (ADR 0028's phase-3 ledger), appends the TerrainCollider (stream T-B); M49, which owns it in phase 9 (ADR 0060's
// phase 9 ledger), appends PhysicsBodyOrigin::Foliage and the foliage colliders (Docs/Decisions/0068-m49-scatter.md
// decisions 3G and 3H); M65, which owns it in phase 12 (ADR 0060's phase 12 ledger), adds the units form
// (Docs/Decisions/0087-m65-island-streaming.md decision 3B); each reviewed as a change to a frozen interface.

namespace Engine {

	class AssetManager;
	class ConstEntity;
	class Scene;
	class TypeRegistry;
	struct FoliageComponent;
	struct FoliageData;

	// Why a body exists.
	enum class PhysicsBodyOrigin : uint8_t
	{
		RigidBody,      // the owner's RigidBodyComponent
		ImplicitStatic, // solid colliders without a RigidBody above them (§5.3)
		ImplicitSensor, // trigger colliders on an entity without its own RigidBody (§5.3)
		Character,      // the owner's CharacterControllerComponent (§9.6); its body is the controller's inner body
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3G): one 32 m cell of a Foliage's instance colliders, a static
		// compound body the play session makes beside the composition's (Scene/PhysicsSystemFoliage.cpp). The composition never
		// plans one, and physics.bodyInfo of a Foliage's entity reports its composed body, never a cell's.
		Foliage
	};

	// The collider component a collider comes from.
	enum class PhysicsColliderType : uint8_t
	{
		Box,
		Sphere,
		Capsule,
		Mesh,
		// M26 (C-TERR; Docs/Decisions/0037-m26-contract.md decision 21): a TerrainCollider, its entity's Terrain as a height
		// field. Always solid.
		Terrain
	};

	// One collider of a body.
	struct PhysicsColliderPlan
	{
		UUID Entity{}; // the entity that holds the collider component (the owner, or a gathered descendant)
		PhysicsColliderType Type = PhysicsColliderType::Box;
		bool IsTrigger = false;
	};

	// One body the scene makes.
	struct PhysicsBodyPlan
	{
		UUID Owner{}; // the entity whose world pose the body has (and, for Dynamic bodies, writes back, §9.3)
		PhysicsBodyOrigin Origin = PhysicsBodyOrigin::RigidBody;
		// RigidBody.Type for RigidBody bodies, except Kinematic for a sensor RigidBody of Type Static; Static for implicit
		// static bodies; Kinematic for implicit sensor bodies and characters' inner bodies.
		PhysicsMotionType MotionType = PhysicsMotionType::Static;
		bool IsSensor = false;
		// The resolved project layer index (an unknown name resolves to 0 with PHYSICS_UNKNOWN_LAYER).
		uint32_t Layer = 0;
		// The nearest entity at or above the owner with a RigidBody or a CharacterController (see the rules above); the
		// invalid UUID for none. The session passes its value as BodyDescription::CollisionGroup (and
		// CharacterControllerDescription::CollisionGroup).
		UUID CollisionGroup{};
		// The colliders in sub-shape user data order (index = user data); empty for characters.
		std::vector<PhysicsColliderPlan> Colliders{};
		// False when an Error diagnostic of the composition refuses the body (PHYSICS_MIXED_TRIGGER,
		// PHYSICS_DYNAMIC_TRIGGER, PHYSICS_NONCONVEX_DYNAMIC, PHYSICS_ALL_DOFS_LOCKED, or PHYSICS_LIMIT_EXCEEDED for the
		// bodies beyond the limit), and, without a diagnostic, for a RigidBody without colliders: it is listed, so
		// validators and debug draw see it, but never created (and never counts against the limit).
		bool IsCreatable = true;
	};

	struct PhysicsComposition
	{
		std::vector<PhysicsBodyPlan> Bodies{};
		// The composition's diagnostics (every code but PHYSICS_INVALID_SHAPE, which needs the shapes built, and
		// PHYSICS_ADJACENT_STATIC_BODIES, which needs their bounds: PhysicsValidation.h), sorted by (entity UUID, code,
		// subject).
		std::vector<PhysicsDiagnostic> Diagnostics{};
	};

	// The bodies of `scene` under the rules above, with layer names resolved against `layers` and at most `maxBodies` bodies
	// creatable (characters included; the rest are listed with IsCreatable false and one PHYSICS_LIMIT_EXCEEDED Error, Subject
	// "bodies", on each refused owner). Reports PHYSICS_MIXED_TRIGGER, PHYSICS_DYNAMIC_TRIGGER, PHYSICS_NONCONVEX_DYNAMIC,
	// PHYSICS_ALL_DOFS_LOCKED, PHYSICS_UNKNOWN_LAYER, PHYSICS_NONUNIFORM_SCALE (a sphere or capsule collider whose entity's
	// world scale is not uniform; the world scale is TransformSystem::GetWorldScale), PHYSICS_DYNAMIC_UNDER_MOVING_PARENT
	// (a Dynamic RigidBody with an ancestor that owns a Kinematic or Dynamic RigidBody or a CharacterController) and
	// PHYSICS_LIMIT_EXCEEDED. Works on edit and runtime scenes; reads world poses by walking the parent chain, so it needs no
	// TransformSystem::Update first.
	[[nodiscard]] PhysicsComposition ComposePhysicsBodies(const Scene& scene, const PhysicsLayerTable& layers,
		uint32_t maxBodies = PhysicsWorldLimits::DefaultMaxBodies);

	// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3B): the units form, which composes only what changed. `kept`
	// is a composition of `scene` (ComposePhysicsBodies', or this form's) before its latest changes, and `roots` the live
	// entities whose subtrees those changes can alter: none below another, and none below an entity that holds a RigidBody,
	// a CharacterController or a solid collider (whose plans gather descendants or carry state to them), so each subtree is
	// walked from the state the whole walk starts from; the caller widens each changed entity to its topmost such ancestor.
	// Returns what ComposePhysicsBodies(scene, layers, maxBodies) returns, composing the roots' subtrees alone: their plans and
	// diagnostics, made as the whole walk makes them, take the place of `kept`'s for every entity of the subtrees, `kept`'s
	// plans of owners no longer in the scene and its diagnostics of entities no longer in it are dropped, and the rest of
	// `kept` stays, all in canonical order. nullopt, composing nothing, when the result would refuse a body for `maxBodies` or
	// `kept` refused one: the limit follows canonical order across the scene, so the caller composes the whole scene.
	// `unitEntities` receives every entity of the roots' subtrees. Main thread (the scene).
	[[nodiscard]] std::optional<PhysicsComposition> ComposePhysicsBodies(const Scene& scene, const PhysicsLayerTable& layers, const PhysicsComposition& kept,
		std::span<const UUID> roots, std::unordered_set<UUID>& unitEntities, uint32_t maxBodies = PhysicsWorldLimits::DefaultMaxBodies);

	// The key of a cached collider shape (§9.2; M65, Docs/Decisions/0087-m65-island-streaming.md decision 3E, adds terrains):
	// the asset and its AssetManager::GetVersion, what else the shape is built from, and the scale's bits, so two scales that
	// differ in any bit get separate shapes.
	struct PhysicsShapeKey
	{
		PhysicsColliderType Type = PhysicsColliderType::Mesh; // Mesh or Terrain
		AssetHandle Asset{};                                  // the mesh, or the Terrain's Heightfield
		uint64_t Version = 0;
		bool Convex = false;                // a mesh's MeshCollider.Convex
		std::array<uint32_t, 2> SizeBits{}; // a terrain's Size
		uint32_t HeightScaleBits = 0;       // a terrain's HeightScale
		// A terrain's cell layers (HasNamedTerrainLayer): its layer count (at most MaxTerrainLayers) and its two splat maps
		// with their versions; 0 and none when no layer names a surface.
		uint32_t LayerCount = 0;
		std::array<AssetHandle, 2> SplatMaps{};
		std::array<uint64_t, 2> SplatVersions{};
		std::array<uint32_t, 3> ScaleBits{};

		auto operator<=>(const PhysicsShapeKey&) const = default;
	};

	// M65 (decision 3E): a terrain or mesh collider shape an island's preparation built on a job (PreparePhysicsShapes), which
	// the session's shape cache takes at the island's activation tick (PhysicsMeshShapeCache::Insert). Key's versions are 0:
	// Insert completes them from the assets the manager holds then.
	struct PreparedPhysicsShape
	{
		PhysicsShapeKey Key{};
		// The assets it was built from, in the key's order (the mesh or heightfield, then the splat maps it read), each with the
		// loaded object it read; null for a splat map that did not load, which weighs nothing (as on the main thread).
		std::vector<std::pair<AssetHandle, AssetRef<Asset>>> Sources{};
		Ref<const PhysicsShape> Shape{};
	};

	// M65 (decision 3E): the terrain and mesh collider shapes of an island's document `document` (ReadSubSceneDocument's: migrated,
	// "Entities" in canonical order) placed under an anchor whose world matrix is `anchorWorld` (TransformSystem::
	// ComputeWorldMatrix) and whose own and ancestors' local scales mirror the axes `anchorMirror` (an odd count of negative
	// components): each MeshCollider's (or its MeshRenderer's) mesh and each TerrainCollider's height field, at the scale
	// DescribePhysicsBodyShape bakes for a collider whose entity owns its body (the entity's world scale: the same products in
	// the same order as the main thread's, so the key matches bit for bit; a collider gathered by another owner gets another
	// scale, which the cache then builds on the main thread), from `assets` (the loaded data of the document's assets by
	// handle). A collider whose mesh or heightfield is not in `assets`, whose component does not read, or whose shape Jolt
	// refuses is passed by: the main thread builds and reports it. In canonical order; repeated keys once. Pure: any thread
	// once the PhysicsEngine is initialized.
	[[nodiscard]] std::vector<PreparedPhysicsShape> PreparePhysicsShapes(const TypeRegistry& registry, const Json& document, const glm::mat4& anchorWorld,
		const glm::bvec3& anchorMirror, const std::map<AssetHandle, AssetRef<Asset>>& assets);

	// The shapes of mesh and terrain colliders, built once per key (PhysicsShapeKey) and shared (§9.2: "Mesh shapes are
	// cached per (mesh handle, version, scale)"): each entry is a PhysicsShape of one collider (the mesh's vertex positions as
	// a ConvexHullShapeGeometry when convex, its triangles as a MeshShapeGeometry otherwise; M65: a terrain's
	// HeightFieldShapeGeometry) at that scale, which bodies place through SharedShapeGeometry, so rebuilding a compound never
	// rebuilds its meshes' BVHs or a terrain's height field and a hot reload (a new version, §7.5) builds new ones. The play
	// session's PhysicsSystem owns one; the validator and the collider visualization use none. Main thread; not copyable.
	class PhysicsMeshShapeCache
	{
	public:
		PhysicsMeshShapeCache();
		~PhysicsMeshShapeCache();

		PhysicsMeshShapeCache(const PhysicsMeshShapeCache&) = delete;
		PhysicsMeshShapeCache& operator=(const PhysicsMeshShapeCache&) = delete;

		// The shape of `mesh` at its current AssetManager::GetVersion in `assets` (loaded with GetOrPlaceholder, so a
		// missing mesh records ASSET_MISSING and gives the placeholder cube's shape), as a convex hull when `convex` and a
		// triangle mesh otherwise, at `scale` (compared bit for bit), built with PhysicsShape::Create on first use. Errors:
		// PhysicsShape::Create's (Validation "PHYSICS_INVALID_SHAPE: ..."), which are not cached.
		[[nodiscard]] Result<Ref<const PhysicsShape>> GetOrCreate(AssetManager& assets, AssetHandle mesh, bool convex, const glm::vec3& scale);
		// M65 (decision 3E): the height field of `entity`'s TerrainCollider (its Terrain's Heightfield at its current version,
		// laid out as DescribePhysicsBodyShape lays it out, its cell layers from the splat maps when a layer names a surface)
		// at `scale`, built on first use. Errors: DescribePhysicsBodyShape's for a terrain collider (PHYSICS_INVALID_SHAPE
		// located at the entity), and PhysicsShape::Create's, which are not cached.
		[[nodiscard]] Result<Ref<const PhysicsShape>> GetOrCreateTerrain(AssetManager& assets, ConstEntity entity, const glm::vec3& scale);
		// M65 (decision 3E): takes the shapes an island's preparation built: each whose every source the manager still holds as
		// the object the job read (Load gives the same object; a null source still fails to load), keyed at those assets'
		// current versions, unless that key is cached already. A source loaded again or reloaded since passes the shape by,
		// so the main thread builds it from what the manager holds and a prepared shape never changes what a body is. Returns
		// the shapes taken.
		size_t Insert(AssetManager& assets, std::span<const PreparedPhysicsShape> prepared);
		// Drops every entry that no body holds any more (its shape referenced by the cache alone): the system calls it after
		// the rebuilds of a PreStep, so replaced versions and scales do not accumulate.
		void Prune();
		void Clear();
		// The number of entries.
		[[nodiscard]] size_t GetSize() const;
	private:
		// The entries by key (Scene/PhysicsComposition.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

	// The shape description of `plan` (a plan ComposePhysicsBodies returned for `scene`, not a character): each collider's
	// geometry from its component (BoxCollider.HalfExtents, SphereCollider.Radius, CapsuleCollider.Radius and HalfHeight;
	// a MeshCollider's mesh, or the entity's MeshRenderer mesh when its Mesh is null, as a ConvexHullShapeGeometry of the
	// vertex positions when Convex and a MeshShapeGeometry otherwise), placed relative to the owner: the collider's
	// Offset and Rotation in its entity's space, then that entity's transform relative to the owner, with every world scale
	// on the way baked in (the scale is taken along the collider's axes, which is exact for uniform scales and for
	// rotations that map axes onto axes). Spheres and capsules under a non-uniform scale use its largest component
	// (PHYSICS_NONUNIFORM_SCALE is ComposePhysicsBodies'). UserData is the collider's index in plan.Colliders. Meshes load
	// through `assets` (AssetManager::GetOrPlaceholder, so a missing mesh records ASSET_MISSING and uses the placeholder
	// cube); null `assets` makes every mesh collider an error. With `meshShapes` (the session's cache), a mesh collider is
	// instead a SharedShapeGeometry of meshShapes->GetOrCreate(*assets, mesh, Convex, its baked scale) with a Scale of 1,
	// so no vertex is copied. M26 (Docs/Decisions/0037-m26-contract.md decision 21): a terrain collider is a
	// HeightFieldShapeGeometry of its Terrain's Heightfield, loaded through `assets` (AssetManager::Load), its heights the
	// samples' local heights (Asset/TerrainGeometry.h's GetTerrainSamplePosition at the Terrain's Size and HeightScale) and
	// its cells Size / (Resolution - 1), placed at its entity's origin like a mesh; M65 (decision 3E): with `meshShapes`, a
	// SharedShapeGeometry of meshShapes->GetOrCreateTerrain(*assets, entity, its baked scale) with a Scale of 1. Errors: Validation
	// "PHYSICS_INVALID_SHAPE: ..." naming the collider entity for a mesh collider without a mesh (no Mesh and no MeshRenderer
	// mesh, or no asset manager), for a terrain collider whose heightfield does not load as a heightfield (or without an
	// asset manager), for a relative transform that cannot be decomposed (TransformSystem::DecomposeMatrix fails) and for a
	// cached mesh shape Jolt refuses. Other shapes Jolt refuses are found by PhysicsShape::Create on the result.
	[[nodiscard]] Result<BodyShapeDescription> DescribePhysicsBodyShape(const Scene& scene, const PhysicsBodyPlan& plan, AssetManager* assets,
		PhysicsMeshShapeCache* meshShapes = nullptr);

	// "RigidBody", "ImplicitStatic", "ImplicitSensor", "Character" or "Foliage".
	[[nodiscard]] std::string_view PhysicsBodyOriginToString(PhysicsBodyOrigin origin);

	// --- M49: the foliage colliders (Docs/Decisions/0068-m49-scatter.md decisions 3G and 3H; Architecture §9.13) -----------
	// What a Foliage's instances collide as, for the play session's foliage bodies (Scene/PhysicsSystemFoliage.cpp) and the
	// navigation bake input (Scene/NavigationBakeInput.h), so the two read one rule:
	//   - One body per FoliageCellSize square of the instances' local XZ (GetFoliageCell, the drawing's cells) that holds a
	//     collider of any layer, in key order (X, then Z); its colliders in layer order, then each layer's instance order.
	//   - A collider for each instance of a layer the component defines whose Mesh is set and whose Collider is not None: a
	//     Capsule of ColliderRadius and ColliderHeight in all (a sphere of the radius when the height is at most twice it) or
	//     a Box of ColliderHalfExtents, centred at ColliderOffset in the instance's frame, or the layer mesh's level 0
	//     triangles in the instance's frame (Mesh: never convex, so static only).
	//   - Each placed relative to the Foliage entity's origin with its world scale baked in, as DescribePhysicsBodyShape bakes
	//     an owner's: the world scale times the instance's matrix (GetFoliageInstanceMatrix) times the collider's offset, taken
	//     along the collider's axes; a capsule or a sphere takes the largest component of its scale.

	// The low bits of a foliage collider's user data: its instance's index within its layer (MaxFoliageInstances fits). The
	// layer index sits above them.
	inline constexpr uint32_t FoliageColliderIndexBits = 18;

	// A foliage collider's user data, its body's sub-shape user data (PhysicsShape.h): its layer and its instance's index.
	[[nodiscard]] constexpr uint32_t MakeFoliageColliderUserData(uint32_t layer, uint32_t index)
	{
		return (layer << FoliageColliderIndexBits) | index;
	}

	// One foliage body's colliders: those of the instances in the cell Key (GetFoliageCell).
	struct FoliageColliderCell
	{
		glm::ivec2 Key = glm::ivec2(0);
		BodyShapeDescription Shape{};
	};

	// Whether a layer of `foliage` gives its instances a collider: a Mesh set and a Collider other than None.
	[[nodiscard]] bool HasFoliageColliders(const FoliageComponent& foliage);

	// The colliders of the Foliage of `entity`, whose Instances asset holds `instances`, by cell under the rules above (none
	// when no layer collides). A Mesh collider's mesh loads through `assets` (GetOrPlaceholder, as a MeshCollider's); with
	// `meshShapes` (the session's cache) it is a SharedShapeGeometry of meshShapes->GetOrCreate(*assets, mesh, false, 1)
	// scaled by its placement, so the instances share one BVH, else a MeshShapeGeometry of the mesh's triangles. Errors:
	// Validation "PHYSICS_INVALID_SHAPE: ..." located at `entity` for a Mesh collider without an asset manager, for an
	// instance whose placement cannot be decomposed and for a cached mesh shape Jolt refuses. Other shapes Jolt refuses are
	// found by PhysicsShape::Create on a cell's shape.
	[[nodiscard]] Result<std::vector<FoliageColliderCell>> DescribeFoliageColliders(ConstEntity entity, const FoliageData& instances, AssetManager* assets,
		PhysicsMeshShapeCache* meshShapes = nullptr);

	// The checks of DescribeFoliageColliders and of the shapes it leads to, building no geometry (project.validate's, so a
	// Mesh layer's triangles are never copied per instance; the W49.3 review's finding 3): every instance's placement
	// decomposes; a Capsule's (or its sphere's) and a Box's size at the instance's scale is at least
	// PhysicsShape::MinColliderSize; a Mesh layer's mesh (loaded through `assets`, GetOrPlaceholder) has a largest extent
	// within [MinColliderSize, MaxColliderSize] at scale 1, where play builds its shared shape, and at each instance's largest
	// scale, where the navigation bake's uncached shapes are made. Errors as DescribeFoliageColliders', the first instance or
	// layer refused.
	[[nodiscard]] Status CheckFoliageColliders(ConstEntity entity, const FoliageData& instances, AssetManager& assets);

}
