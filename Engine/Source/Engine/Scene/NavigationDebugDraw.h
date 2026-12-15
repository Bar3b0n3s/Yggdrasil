#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>

// The navigation view (M30, Docs/Decisions/0045-m30-navigation.md decision 12; World Tree's brief 1, "a debug view of the
// mesh in the scene view and in viewport.screenshot captures"): the baked navigation mesh of a scene as the edges of its
// polygons, so an agent sees what was baked. A view that shows it (RenderViewFlags::Navigation: the screenshot annotation
// "navMesh", the editor's viewport option) gets the lines through AppendRenderAnnotations (Scene/RenderAnnotations.h), which
// appends them to the snapshot's AnnotationDraw after the colliders, as debug lines drawn by the Overlays declaration's two
// DebugLines pipelines. Built from the scene's components and the mesh asset, in edit and play alike. In play, a mesh
// reimported mid-session (asset.reimport, or its file changed on disk) shows here at once, while the session's queries keep
// the mesh they were built from until the next Scene.Load or Scene.Reload (PlaySession::GetNavigation). The mesh is static
// data without a pose, so the snapshot's interpolation alpha does not apply to it: every edge is drawn at its colour. M73
// (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3G): a mesh's passages are drawn in their state's colour,
// evaluated from the scene's NavPassages at each call (Scene/NavigationPassages.h), so a play view shows a door's switch
// within a tick. Its lines are world positions in floats, as every annotation's; a render-space rebase applies where the
// annotations enter the snapshot, not here (decision 3G).

namespace Engine {

	class AssetManager;
	class DebugDrawList;
	class Scene;

	// How far above its vertices a navigation mesh's edge is drawn (metres), so the floor it lies on does not hide it.
	inline constexpr float NavigationDebugLift = 0.05f;
	// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3H): an off-mesh link is drawn as an arc of this many segments,
	// rising NavigationDebugArcRise of its length (at least NavigationDebugArcMinimumHeight metres) above the line between
	// its ends at its middle, with a two-line arrowhead at its end when it is one-way.
	inline constexpr uint32_t NavigationDebugArcSegments = 8;
	inline constexpr float NavigationDebugArcRise = 0.25f;
	inline constexpr float NavigationDebugArcMinimumHeight = 0.5f;
	// The colour of an authored NavLink's arc (linear RGBA), drawn whether or not a bake joined it.
	inline constexpr glm::vec4 NavigationDebugAuthoredLinkColor{ 1.0f, 1.0f, 1.0f, 1.0f };
	// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3H): a NavAgent is drawn as a circle of this many segments at its
	// radius with a line of its Velocity over a second, a cylinder NavObstacle as such a circle at its radius and a box one as
	// its outline, each NavigationDebugLift above its entity's position, in these colours (linear RGBA).
	inline constexpr uint32_t NavigationDebugCircleSegments = 16;
	inline constexpr glm::vec4 NavigationDebugAgentColor{ 0.2f, 1.0f, 0.3f, 1.0f };
	inline constexpr glm::vec4 NavigationDebugObstacleColor{ 1.0f, 0.2f, 0.2f, 1.0f };
	// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3G): an open passage's and a closed passage's colour
	// (linear RGBA), for its polygons' edges, its links and its baked box's outline.
	inline constexpr glm::vec4 NavigationDebugPassageOpenColor{ 0.1f, 0.9f, 0.1f, 1.0f };
	inline constexpr glm::vec4 NavigationDebugPassageClosedColor{ 0.95f, 0.05f, 0.05f, 1.0f };

	// The colour of agent type `agent`'s edges (linear RGBA): cyan, orange, magenta and yellow for the four agent types a
	// mesh may hold; a border edge (no polygon across it) at full opacity, an edge between two polygons at 40 %.
	[[nodiscard]] glm::vec4 GetNavigationDebugColor(size_t agent, bool border);

	// What a host that draws the navigation view frame after frame (an editor viewport) keeps between its calls of
	// AppendNavigationDebugDraw, so the lines a mesh loses to the list's cap are logged once, not every frame (ADR 0079
	// decision 1, item 1(b)): the mesh whose dropped lines it last logged (an invalid handle for a scene without one).
	struct NavigationDebugDrawLog
	{
		std::optional<AssetHandle> LoggedMesh{};
	};

	// Appends the NavMesh of `scene`'s first Navigation component (canonical order) on an effectively enabled entity, and
	// the scene's NavLinks, as debug lines (duration 0, DepthMode Tested), the links first, so a mesh whose polygon edges
	// pass the list's MaxCommands still shows its links (ADR 0079 decision 1, item 1(b)): each baked link of each agent
	// type's tiles as an arc in its agent type's colour (GetNavigationDebugColor, opaque), or (M73) in its passage's state
	// colour when it lies on one (NavigationDebugPassageOpenColor or NavigationDebugPassageClosedColor), with an arrowhead
	// when one-way, in agent, tile and link order; then (M51) every effectively enabled NavLink of the scene, in canonical
	// order, as a white arc from the entity to its End (NavigationDebugAuthoredLinkColor), with its arrowhead when one-way,
	// so a link the bake did not join shows; then (M62) every effectively enabled NavAgent and NavObstacle of the scene, in
	// canonical order, an agent's before an obstacle on the same entity: an agent's circle at its radius (its Radius, else
	// its agent type's in the mesh, the first one's for an empty AgentType, else NavAgentFallbackRadius;
	// NavigationDebugAgentColor) and the line of its Velocity over a second, an obstacle's outline
	// (NavigationDebugObstacleColor), with or without a mesh; then (M73) each entry of the mesh's passage table, in its
	// (UUID) order, as the twelve edges of its baked box (its quad at MinY and at MaxY, then the four verticals, from its
	// first corner), each NavigationDebugLift above, in its state's colour; then the edges of every agent type's polygons
	// in GetNavigationDebugColor: one line per edge, an edge shared by two polygons of a tile drawn once (from the polygon
	// of the lower index), a portal to a tile the agent type holds drawn once, from the lower of the two tiles in grid order
	// (M51), as an edge between two polygons, and a portal to a tile it does not hold drawn as a border, each end
	// NavigationDebugLift above its vertex, in agent, tile, polygon and edge order; (M73) an edge whose drawing polygon, or
	// else the polygon of its tile across it, lies on a passage takes that passage's state colour, opaque (a portal's is
	// its lower tile's polygon's). A passage's state is EvaluateNavPassages' (Scene/NavigationPassages.h) for the scene at
	// the call: open, or closed by its Open or by ClosedByObstacles, whatever its Key. The mesh's part is left out for a
	// scene without such a component, without a NavMesh, or whose mesh does not load (NAV_MESH_NOT_BAKED reports it).
	// Returns the number of lines appended, those the list drops past its MaxCommands included. When it drops any, they are
	// logged at Warn with their count and the mesh: at each call without `log`, and with one only for a mesh other than its
	// LoggedMesh, which it then records. Arithmetic and square roots only. Main thread.
	size_t AppendNavigationDebugDraw(const Scene& scene, AssetManager& assets, DebugDrawList& debug, NavigationDebugDrawLog* log = nullptr);

}
