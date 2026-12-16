#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/NavModifierComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// The navigation bake's input (M30, Docs/Decisions/0045-m30-navigation.md decision 6): a pure function of a scene that
// gathers what navigation.bake voxelizes, in world space and canonical order, and its hash, which the baked NavMesh stores
// and project.validate recomputes (NAV_MESH_STALE). One function, so the bake and the staleness check read the same input.
//   - The scene's Navigation component: the first, in canonical order, on an effectively enabled entity (a second one is
//     SCENE_DUPLICATE_UNIQUE_COMPONENT's to report), its settings checked against the component's ranges.
//   - The geometry: the bodies ComposePhysicsBodies (PhysicsComposition.h) plans for the scene, in its canonical order,
//     that are creatable, Static (a Static RigidBody or an implicit static body, never a Kinematic or Dynamic one), not
//     sensors, and on a layer the component's Layers names (every layer when empty). Each body's colliders are described by
//     DescribePhysicsBodyShape and triangulated first-party, in its collider order, then placed at the owner's world pose
//     (its world position and rotation; every scale is in the description):
//       - a box: its 12 triangles;
//       - a sphere: a UV sphere of NavBakeSphereSegments longitudes and NavBakeSphereRings latitudes, a capsule: two such
//         hemispheres joined by a cylinder, its vertices on the surface (DetMath's sines and cosines, so every configuration
//         places them alike);
//       - a mesh collider: its mesh's triangles, convex or not (a convex collider's hull is the mesh itself for a convex mesh;
//         a non-convex mesh marked Convex keeps its hollows here, Docs/Backlog.md §6);
//       - a terrain collider: its height field's cells, two triangles each split as Asset/TerrainGeometry.h splits them.
//     Triangles face outward (counter-clockwise seen from outside, so a floor's normal points up); a collider whose
//     placement mirrors it (a negative scale) has its triangles' winding turned back. A body whose shape cannot be described
//     (PHYSICS_INVALID_SHAPE, which the validator reports and a play session never creates) adds no triangle and is listed
//     in SkippedBodies.
//   - M49 (Docs/Decisions/0068-m49-scatter.md decision 3H), after the bodies: every effectively enabled Foliage's colliders
//     (PhysicsComposition.h's DescribeFoliageColliders, the play session's foliage bodies) on its CollisionLayer (an unknown
//     name reads as layer 0) when the component's Layers read it, in canonical order of the Foliage entities, then cell,
//     layer and instance order, triangulated and placed at the entity's world pose as a body's colliders are. A Foliage
//     whose Instances do not load or whose colliders cannot be described adds no triangle and is listed in SkippedBodies.
//   - The modifiers: every effectively enabled entity's NavModifier, in canonical order: its box's four corners in the XZ
//     plane (the entity's world position, its world rotation's yaw, its world scale's magnitude times HalfExtents) and its
//     vertical extent.
//   - The links (M51, Docs/Decisions/0070-m51-tiled-navigation.md decision 3D): every effectively enabled entity's NavLink,
//     in canonical order: its start at the entity's world position, its end at End through the entity's world transform,
//     and its fields (Radius, Bidirectional, Cost, AgentTypes, Kind), checked against the component's ranges.
//   - The passages (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3C): every effectively enabled entity's
//     NavPassage, in canonical order: its box as a NavModifier's (four yawed corners in the XZ plane and its vertical extent)
//     and its Cost, checked against the component's range. Its Open, Key and ClosedByObstacles are run-time state the bake
//     never reads.
//   - The islands (M51's W51.4, Docs/Decisions/0070-m51-tiled-navigation.md decision 3C): in a world scene, every effectively
//     enabled entity whose SubScene names a scene has its island placed under it in a bake-only copy of the scene, by
//     PlaceSubScene (Scene/SubScenes.h) from the island's saved scene asset as an export loads it (ids derived from the anchor,
//     the anchor's transform, the island's Navigation left out), and everything above is read from the copy: the islands'
//     static colliders, modifiers, links and (M73) passages join the world's in canonical order, so the world's one mesh covers its islands
//     and a saved island edit moves the hash. A scene without such an anchor is read as it is, so its input is unchanged.
//     NavigationBakeScene is that placement, which project.validate also reads for the islands' links (NAV_LINK_INVALID).
// Determinism: canonical order throughout, IEEE operations and DetMath only, so the input, and its hash, are identical in
// every configuration. Main thread (the scene and the asset manager).

namespace Engine {

	class AssetManager;
	class PhysicsLayerTable;
	class Scene;
	class UUIDGenerator;

	// The tessellation of spheres and capsules (see the file comment).
	inline constexpr uint32_t NavBakeSphereSegments = 16;
	inline constexpr uint32_t NavBakeSphereRings = 8; // latitude bands of a whole sphere; a capsule's hemispheres take half each
	// The version of the hash's layout (HashNavigationBakeInput), raised whenever what the bake reads or how it is laid out
	// changes, so every committed mesh reads as stale until baked again.
	inline constexpr uint32_t NavigationBakeInputVersion = 1;
	// M73 (decision 3J item 8): the tag that opens the hash's passages block ("PASS", little-endian), written only when the input
	// has passages, so a scene without them hashes as before and NavigationBakeInputVersion stays 1.
	inline constexpr uint32_t NavBakePassagesTag = 0x53534150;

	// One NavLink, in world space (M51).
	struct NavBakeLink
	{
		UUID Entity{};
		glm::vec3 Start{ 0.0f };
		glm::vec3 End{ 0.0f };
		float Radius = 0.5f;
		bool Bidirectional = true;
		float Cost = 1.0f;
		std::vector<std::string> AgentTypes{}; // empty: every agent type
		std::string Kind{};
	};

	// One NavModifier's box, in world space.
	struct NavBakeModifier
	{
		UUID Entity{};
		NavModifierKind Kind = NavModifierKind::NotWalkable;
		float Cost = 1.0f;
		// The corners in the XZ plane (x, z), going around the box: +X +Z, +X -Z, -X -Z, -X +Z in its yawed axes.
		std::array<glm::vec2, 4> Corners{};
		float MinY = 0.0f;
		float MaxY = 0.0f;
	};

	// One NavPassage's box, in world space (M73): the box a NavModifier's HalfExtents would make, and its cost.
	struct NavBakePassage
	{
		UUID Entity{};
		std::array<glm::vec2, 4> Corners{}; // as NavBakeModifier's
		float MinY = 0.0f;
		float MaxY = 0.0f;
		float Cost = 1.0f;
	};

	struct NavigationBakeInput
	{
		UUID NavigationEntity{};        // the entity that holds the Navigation component
		NavigationComponent Settings{}; // a copy; its NavMesh is never read by the bake or the hash
		std::vector<glm::vec3> Vertices{};
		std::vector<uint32_t> Indices{}; // 3 per triangle, each below Vertices.size()
		std::vector<NavBakeModifier> Modifiers{};
		std::vector<NavBakeLink> Links{};       // M51, in canonical order
		std::vector<NavBakePassage> Passages{}; // M73, in canonical order
		// Owners of bodies whose shape could not be described, in canonical order, then (M49) the Foliage entities whose colliders
		// could not be, in canonical order.
		std::vector<UUID> SkippedBodies{};
	};

	// One island a world scene's bake gathers (M51's W51.4): its anchor, its scene and what its placement made in the copy.
	struct NavBakeIsland
	{
		UUID Anchor{};
		std::string Path{};           // the island scene's path (AssetManager::GetReferencePath of the anchor's SubScene Scene)
		std::vector<UUID> Entities{}; // the placed entities, in the island's canonical order (SubScenePlacement::Entities)
		std::vector<UUID> Roots{};    // the island's roots, the anchor's last children in the copy, in root order
	};

	// A scene as its navigation bake reads it (M51's W51.4, decision 3C; the file comment's islands): for a world scene (an
	// effectively enabled Navigation and an effectively enabled entity whose SubScene names a scene), a bake-only copy of it
	// with each such anchor's island placed under it, in canonical order of the anchors; for any other scene, the scene
	// itself. One placement serves the input and project.validate's checks of the islands' links. Main thread.
	class NavigationBakeScene
	{
	public:
		~NavigationBakeScene();

		// Moved, never assigned: an assignment would free a copy's id generator before the copy.
		NavigationBakeScene(NavigationBakeScene&& other) noexcept;
		NavigationBakeScene& operator=(NavigationBakeScene&& other) = delete;

		// The scene the bake reads: the copy, or the scene itself.
		[[nodiscard]] const Scene& GetScene() const;

		// The islands placed in the copy, in canonical order of their anchors; none for a scene read as it is.
		[[nodiscard]] std::span<const NavBakeIsland> GetIslands() const { return m_Islands; }

		// `scene`, which outlives the result, as its bake reads it. Errors, naming the anchor for a world scene: the copy's
		// read, its island's load error, Validation for an island asset that is not a scene, and PlaceSubScene's errors.
		[[nodiscard]] static Result<NavigationBakeScene> Create(const Scene& scene, AssetManager& assets);
	private:
		NavigationBakeScene();
	private:
		const Scene* m_Source = nullptr; // back-reference: the scene Create was given, which outlives this
		Scope<UUIDGenerator> m_Ids{};    // the copy's id generator, which outlives the copy (declared first)
		Scope<Scene> m_Copy{};           // null: the scene is read as it is
		std::vector<NavBakeIsland> m_Islands{};
	};

	// The bake input of `scene` (see the file comment), its layer names resolved against `layers` and its colliders' meshes
	// and heightfields loaded through `assets`. Errors: NotFound when no effectively enabled entity holds a Navigation
	// component (the hint names the component); Validation naming the Navigation entity for settings outside the component's
	// ranges (an agent type count, name or size, a cell size, MinRegionArea) and for a layer name the project does not
	// define, naming the body's owner, the NavModifier's or the NavLink's entity for a placement that is not finite (a world
	// transform that overflows float's range, which Recast cannot voxelize), and naming the NavLink's entity for its Radius,
	// Cost or Kind outside the component's ranges; (M73) naming the NavPassage's entity for a placement that is not finite and
	// for a Cost outside the component's range. In a world scene, NavigationBakeScene::Create's errors.
	[[nodiscard]] Result<NavigationBakeInput> CollectNavigationBakeInput(const Scene& scene, const PhysicsLayerTable& layers, AssetManager& assets);
	// The same over a scene NavigationBakeScene::Create placed already, so a caller that also reads the islands places them once.
	[[nodiscard]] Result<NavigationBakeInput> CollectNavigationBakeInput(const NavigationBakeScene& scene, const PhysicsLayerTable& layers, AssetManager& assets);

	// The bytes the hash covers, little-endian, floats as their bits: NavigationBakeInputVersion; the settings (each agent
	// type's name, radius, height, maximum slope and step; the layer names; CellSize, CellHeight and MinRegionArea); the
	// vertices and the indices; the modifiers (kind, a Cost box's cost, corners, vertical extent); and, only when the input
	// has links (M51), their block (each link's entity, ends, radius, direction, cost, agent types and kind), so a scene
	// without links hashes as before; then, only when the input has passages (M73), their tagged block (NavBakePassagesTag, the
	// count, then each passage's entity, corners, vertical extent and cost), so a scene without passages hashes as before. Not
	// the Navigation entity, the skipped bodies, NavMesh, a NotWalkable or HeightBands box's Cost or a passage's run-time state,
	// which the bake never reads. Pure.
	[[nodiscard]] Buffer SerializeNavigationBakeInput(const NavigationBakeInput& input);

	// XXH64 of SerializeNavigationBakeInput: the NavMesh asset's InputHash. Pure.
	[[nodiscard]] uint64_t HashNavigationBakeInput(const NavigationBakeInput& input);

}
