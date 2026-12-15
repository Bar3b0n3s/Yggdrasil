#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The navigation checks of one scene (M30, Docs/Decisions/0045-m30-navigation.md decision 9): what project.validate reports
// about a scene's navigation mesh. The codes are appended after main's in both of ProjectValidator.cpp's code tables in
// landing order (ADR 0042's phase-5 ledger: NAV_MESH_NOT_BAKED then NAV_MESH_STALE, after every other lander's), each with its
// Tests/Data/Validation/<CODE>/ fixture and its row in the game-debugging skill's validation-codes page.

namespace Engine {

	class AssetManager;
	class PhysicsLayerTable;
	class Scene;

	// Warning, not fixable: the scene's Navigation component has no NavMesh, or its NavMesh does not load; every query finds
	// nothing.
	inline constexpr std::string_view NavMeshNotBakedCode = "NAV_MESH_NOT_BAKED";
	// Warning, not fixable: the scene's static colliders, NavModifiers, NavLinks (M51), NavPassages (M73: their boxes and costs)
	// or Navigation settings, or a world scene's saved SubScene islands (M51's W51.4), changed after its navigation mesh was
	// baked (the bake input's hash differs from the one the mesh stores), or its input can no longer be read.
	inline constexpr std::string_view NavMeshStaleCode = "NAV_MESH_STALE";
	// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3I; ADR 0060's phase 9 ledger: appended after M50's codes in
	// both of ProjectValidator.cpp's tables, an array of its own). Warning, not fixable: a NavLink names an agent type the
	// scene's Navigation component lacks, lies beyond the navigation grid's reach (16,384 m from the origin along X or Z), has
	// ends more than one tile apart along X or Z, or, with the scene's mesh baked and current, is held by the mesh for none of
	// its agent types (the bake could not join an end to the mesh). A world scene's islands' NavLinks, which its bake gathers,
	// are checked as it places them and reported on their anchors (the merge review of phase 9's landing, finding 1).
	inline constexpr std::string_view NavLinkInvalidCode = "NAV_LINK_INVALID";
	inline constexpr std::array<std::string_view, 1> NavLinkDiagnosticCodes = { NavLinkInvalidCode };
	// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3G; ADR 0060's phase 11 ledger: appended after M54's codes in both of
	// ProjectValidator.cpp's tables, the first of phase 11's, an array of its own). Warning, not fixable: a NavAgent the
	// NavigationAgents phase cannot move as it says (FindNavigationSceneIssues).
	inline constexpr std::string_view NavAgentInvalidCode = "NAV_AGENT_INVALID";
	inline constexpr std::array<std::string_view, 1> NavAgentDiagnosticCodes = { NavAgentInvalidCode };
	// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3H; ADR 0091's phase 14 ledger: appended after M64's
	// RENDER_VOLUMETRIC_FOG_EMPTY in both of ProjectValidator.cpp's tables, the first of phase 14's, an array of its own).
	// Warning, not fixable: a NavPassage the scene's loaded mesh holds no polygon or link of for any agent type (a doorway
	// narrower than twice an agent type's radius, a box off the floor, or one added since the bake, with NAV_MESH_STALE), so it
	// switches nothing. A world scene's islands' NavPassages, which its bake gathers, are checked as it places them and reported
	// on their anchors (NAV_LINK_INVALID's rule).
	inline constexpr std::string_view NavPassageEmptyCode = "NAV_PASSAGE_EMPTY";
	// M73 (decision 3H), after NAV_PASSAGE_EMPTY. Warning, not fixable: a NavAccess names a key (in Keys or Avoid) that no
	// NavPassage of the scene holds, or an AvoidPassages entity that holds no NavPassage, so it passes or avoids nothing; a
	// world's islands' passages, which its bake gathers, count, and its islands' NavAccesses are checked as it places them and
	// reported on their anchors. An island scene alone is not checked: its keys may name its worlds' passages.
	inline constexpr std::string_view NavAccessUnknownKeyCode = "NAV_ACCESS_UNKNOWN_KEY";
	inline constexpr std::array<std::string_view, 2> NavPassageDiagnosticCodes = { NavPassageEmptyCode, NavAccessUnknownKeyCode };

	// M62: what an island's agents need of the worlds that name it (ADR 0079 decision 1 item 2): a Navigation component the
	// bake reads, or one holding a named agent type.
	enum class NavAgentWorldNeed : uint8_t
	{
		Navigation,
		AgentType
	};

	// M62: how NAV_AGENT_INVALID checks an island's agents, which walk the mesh of the world that places the island: nullopt
	// when the worlds that name it meet `need` (for AgentType, holding `agentType`), else how they lack it, which the finding's
	// message appends.
	using NavAgentWorldCheck = std::function<std::optional<std::string>(NavAgentWorldNeed need, std::string_view agentType)>;

	// One navigation validation finding.
	struct NavigationSceneIssue
	{
		// NavMeshNotBakedCode, NavMeshStaleCode, NavLinkInvalidCode, NavAgentInvalidCode or (M73) NavPassageEmptyCode or
		// NavAccessUnknownKeyCode
		std::string Code{};
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		// The Navigation component's entity (for NAV_LINK_INVALID the NavLink's, or an island's link's anchor; for
		// NAV_AGENT_INVALID the NavAgent's; for NAV_PASSAGE_EMPTY the NavPassage's, or an island's passage's anchor; for
		// NAV_ACCESS_UNKNOWN_KEY the NavAccess's, or an island's access's anchor)
		UUID Entity{};
		std::string Component = "Navigation";
		std::string Field = "NavMesh";
		std::string Message{};
		std::string Hint{};

		bool operator==(const NavigationSceneIssue&) const = default;
	};

	// M30 W30.2 (Docs/Decisions/0045-m30-navigation.md decisions 11 and 12): the NavMesh of the Navigation component the bake
	// reads (the first, in canonical order, on an effectively enabled entity), which the play session builds its navigation
	// from and the navigation view draws; the null handle without such a component or with a null NavMesh. Main thread.
	[[nodiscard]] AssetHandle FindSceneNavMesh(const Scene& scene);

	// The navigation checks over `scene`, on the Navigation component the bake reads (the first, in canonical order, on an
	// effectively enabled entity; none without one): NAV_MESH_NOT_BAKED when its NavMesh is null or does not load as a NavMesh
	// through `assets`; otherwise NAV_MESH_STALE when CollectNavigationBakeInput with `layers` fails (an unknown layer,
	// settings out of range) or its HashNavigationBakeInput differs from the mesh's InputHash. Without `layers` (the project's
	// physics layers give no table, which the validator reports itself) the staleness check is skipped. Then (M51)
	// NAV_LINK_INVALID for each NavLink the bake reads, in canonical order (effectively enabled in NavigationBakeScene's scene,
	// so in a world whose islands are placed a link under an anchor's Proxy is left out), the first of: an agent type the
	// Navigation component lacks (Field AgentTypes, with the names close to it), an end beyond the navigation grid's reach,
	// MaxNavTileReach along X or Z (Field End), ends more than one tile apart along X or Z on the grid of its CellSize (Field
	// End), and, when the mesh loaded and neither of the mesh's codes was reported, an entity the mesh's link table does not
	// name. Then, in a world scene (M51's W51.4), the same for each island's NavLinks as NavigationBakeScene places them, in
	// canonical order of the anchors and then of each island, against the world's Navigation and mesh: each on its anchor
	// (Component SubScene, Field Scene), the message naming the island's scene and the link's path in it. The islands are
	// placed once for the staleness check and the links; a placement that fails leaves the islands' links unchecked
	// (NAV_MESH_STALE names it when the mesh loads). Then (M73), when the mesh loaded, NAV_PASSAGE_EMPTY for each NavPassage the
	// bake reads (as its links are read: the world's own, in canonical order, then each island's on its anchor) whose entity the
	// mesh's passage table names for no polygon and no link of any agent type (Component NavPassage, Field HalfExtents; an
	// island's on its anchor's SubScene Scene), whether or not the mesh is stale. Then (M62) NAV_AGENT_INVALID for each NavAgent of an effectively enabled
	// entity, in canonical order, whether or not the scene holds a Navigation component, the first of: an Engine agent in a
	// scene without that Navigation component (Field Move); an AgentType it lacks (Field AgentType, with the names close to
	// it); a Character agent without a CharacterController (Field Move), which the phase leaves out; an Engine agent whose
	// Transform the physics writes, a CharacterController or a Dynamic RigidBody's (Field Move); a NavObstacle on its entity,
	// which the crowd leaves out (Component NavObstacle, no field). With `islandWorlds` (an island: a scene that worlds name)
	// the first two ask it instead of the scene's own Navigation, so an island without one reports nothing for it. Then (M73)
	// NAV_ACCESS_UNKNOWN_KEY for each NavAccess of an effectively enabled entity, in canonical order, the first of: a Keys
	// entry (Field Keys), an Avoid entry (Field Avoid) that no NavPassage of the scene holds, its islands' as
	// NavigationBakeScene places them included, and an AvoidPassages entity that holds no NavPassage (Field AvoidPassages);
	// not in an island (`islandWorlds` given), whose keys may name its worlds' passages. Loads the mesh, the islands and the
	// colliders' meshes and heightfields; main thread.
	[[nodiscard]] std::vector<NavigationSceneIssue> FindNavigationSceneIssues(const Scene& scene, AssetManager& assets, const PhysicsLayerTable* layers,
		const NavAgentWorldCheck& islandWorlds = {});

}
