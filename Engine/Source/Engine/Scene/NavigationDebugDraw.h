#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>

// The navigation view (M30, Docs/Decisions/0045-m30-navigation.md decision 12; World Tree's brief 1, "a debug view of the
// mesh in the scene view and in viewport.screenshot captures"): the baked navigation mesh of a scene as the edges of its
// polygons, so an agent sees what was baked. A view that shows it (RenderViewFlags::Navigation: the screenshot annotation
// "navMesh", the editor's viewport option) gets the lines through AppendRenderAnnotations (Scene/RenderAnnotations.h), which
// appends them to the snapshot's AnnotationDraw after the colliders, as debug lines drawn by the Overlays declaration's two
// DebugLines pipelines. Built from the scene's components and the mesh asset, in edit and play alike. In play, a mesh
// reimported mid-session (asset.reimport, or its file changed on disk) shows here at once, while the session's queries keep
// the mesh they were built from until the next Scene.Load or Scene.Reload (PlaySession::GetNavigation). The mesh is static
// data without a pose, so the snapshot's interpolation alpha does not apply to it: every edge is drawn at its colour.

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

	// The colour of agent type `agent`'s edges (linear RGBA): cyan, orange, magenta and yellow for the four agent types a
	// mesh may hold; a border edge (no polygon across it) at full opacity, an edge between two polygons at 40 %.
	[[nodiscard]] glm::vec4 GetNavigationDebugColor(size_t agent, bool border);

	// Appends the edges of every agent type's polygons of the NavMesh of `scene`'s first Navigation component
	// (canonical order) on an effectively enabled entity, as debug lines (duration 0, DepthMode Tested) in
	// GetNavigationDebugColor: one line per edge, an edge shared by two polygons of a tile drawn once (from the polygon
	// of the lower index), a portal to a tile the agent type holds drawn once, from the lower of the two tiles in grid
	// order (M51), as an edge between two polygons, and a portal to a tile it does not hold drawn as a border, each end
	// NavigationDebugLift above its vertex, in agent, tile, polygon and edge order; then each baked link of each agent
	// type's tiles as an arc in its agent type's colour (opaque), with an arrowhead when one-way, in agent, tile and
	// link order; then (M51) every effectively enabled NavLink of the scene, in canonical order, as a white arc from
	// the entity to its End (NavigationDebugAuthoredLinkColor), with its arrowhead when one-way, so a link the bake did
	// not join shows. The mesh's part is left out for a scene without such a component, without a NavMesh, or whose
	// mesh does not load (NAV_MESH_NOT_BAKED reports it). Returns the number of lines appended (the list drops those
	// past its MaxCommands, counting them). Arithmetic and square roots only. Main thread.
	size_t AppendNavigationDebugDraw(const Scene& scene, AssetManager& assets, DebugDrawList& debug);

}
