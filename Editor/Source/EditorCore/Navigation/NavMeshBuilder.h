#pragma once

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <cstddef>
#include <cstdint>

// The navigation bake's builder (M30, Docs/Decisions/0045-m30-navigation.md decision 7; M51,
// Docs/Decisions/0070-m51-tiled-navigation.md decision 3C): Recast, which only this file's translation unit includes
// (Scripts/ModuleRules.json), so the editor's bake is the only code that links it and the Runtime never does. BuildNavMesh
// turns a scene's bake input (Scene/NavigationBakeInput.h) into the NavMesh asset's payload, one mesh per agent type on the
// world tile grid (NavMeshData.h: NavTileCells cells of CellSize a side, anchored at the origin), each tile built by Recast's
// steps in order:
//   1. The walkable triangles, marked first-party: a triangle is walkable when its normal's Y (cross(b - a, c - a),
//      normalized) is at least DetMath::Cos of the agent type's MaxSlope, so a slope of exactly MaxSlope is walkable and a
//      MaxSlope of 0 walks flat ground (rcMarkWalkableTriangles compares strictly, with the C runtime's cosf, and the bake
//      never calls it: Vendor/Recast/VENDOR.md's audit).
//   2. The voxels: per tile whose bounds grown by a border of ceil(Radius / CellSize) + NavBakeTileBorderMarginCells cells
//      (Recast's tiled rule) meet the input's triangles, a heightfield of NavTileCells + 2 x border columns a side over the
//      tile and its border, from the lowest to the highest of those triangles' heights on the world's CellHeight lattice
//      (anchored at 0, so a tile's heights follow only its own geometry), the triangles that meet it rasterized in input
//      order with the agent type's step as the span-merge threshold, then Recast's three span filters (low-hanging obstacles,
//      ledges, low headroom) and the compact heightfield.
//   3. The modifiers: each NotWalkable box cut out (rcMarkConvexPolyArea with the null area) before the walkable area is
//      eroded by the agent type's radius, so agents keep their radius from it as from a wall; then (M51) each HeightBands
//      box's walkable spans in bands of NavHeightBandStep metres of world height, alternating the mesh's two band areas,
//      so the regions and polygons follow the height contours; then each Cost box, in ascending order of cost (canonical
//      order among equal costs), so the highest cost wins where boxes overlap, as area 1 + i of the mesh's AreaCosts, the
//      distinct costs (the Cost boxes', the links' and M73's passages') sorted, the bands' two areas after them; then (M73,
//      Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3C) each NavPassage's box meeting the tile in its colour
//      (Asset/NavMeshPassages.h's ColourNavPassages: touching passages apart, ids from 62 down; a tile that needs more ids
//      than the costs and bands leave fails, naming the tile and its passages), marked first-party by the columns and spans
//      rcMarkConvexPolyArea would mark, a HeightBands box's odd band in the passage's second colour, so NotWalkable wins over
//      a passage and a passage over the Cost boxes and the bands.
//   4. The mesh: the distance field and the watershed regions (the border's spans left out, MinRegionArea / CellSize^2 cells
//      as the smallest region, NavBakeMergeRegionCells as the size below which regions merge), the contours (which remove
//      the border; NavBakeMaxEdgeError cells of simplification, edges at most NavBakeMaxEdgeLength metres), the polygons
//      (NavMeshMaxVerticesPerPolygon vertices each; an edge on the tile's border that continues into the next tile is a
//      portal) and the detail mesh (samples NavBakeDetailSampleCells cells apart, NavBakeDetailMaxErrorCells cells of height
//      error). A tile left without polygons is not stored. M73: each polygon of a passage's colour goes to that passage
//      (AssignNavPassagePolygons: the box that holds its centroid, else the nearest), its area its passage's cost's, and the
//      tile's PolygonPassages holds them (empty when no polygon holds one).
//   5. The links (M51 decision 3D): each NavLink in its start's tile for each agent type it serves, the tiles built into a
//      NavigationWorld, and only the links Detour joined at both ends kept (the link table renumbered); the others are left
//      out, so navigation.bake reports them. A link whose entity holds a NavPassage carries that passage's index (M73).
// Tiles are independent, so they are built as jobs (values in and out, one Recast context each), on the job system given
// or inline without one, and assembled in grid order (Z, then X): equal inputs build byte-identical meshes whatever the
// number of workers. The agent type's settings in voxels: walkable height ceil(Height / CellHeight), climb
// floor(MaxStep / CellHeight), radius ceil(Radius / CellSize). An agent type over an input without triangles gets a mesh
// without tiles. Equal inputs build equal meshes in every configuration of one compiler (Recast's precise floating point),
// so two bakes write byte-identical files. Recast converts floats to int cells without range checks, so the builder refuses
// what it cannot address first, measured in double: a coordinate that is not finite, an input past the grid's reach or its
// tile budget or taller than MaxNavBakeHeightCells, a modifier beyond MaxNavBakeModifierReachCells.
//
// Recast's process-level hooks (decision 2; Architecture §3 rule 5), the counterpart of Detour's
// (Engine/Navigation/NavigationRuntime.h): the editor (ApplicationSpecification::NavMeshBuildHooks) and the Tests main
// (ProcessContextSpecification::NavMeshBuildHooks) hand InstallNavMeshBuildHooks and RemoveNavMeshBuildHooks to the
// ProcessContext's Navigation step, which calls them after Detour's and before Detour's teardown.
//   - Allocator: rcAlloc and rcFree go to the C runtime's heap, as Recast's defaults do, through a counting hook, so the
//     removal asserts that no Recast allocation outlived a bake.
//   - Assert: a failed rcAssert is a programmer error (the bake's input is checked first-party before Recast reads it),
//     reported to the engine's assert handler with Recast's file and line. The editor has no Dist build, so Recast's
//     asserts are always compiled.

namespace Engine {

	class JobSystem;
	struct NavigationBakeInput;

	// The bake's fixed Recast settings (see the file comment), and the largest grid it voxelizes: a tile's heightfield of at
	// most 4,096 x 4,096 columns (a tile's NavTileCells and its widest border, static_asserted beside the builder) keeps
	// Recast's memory within a few hundred megabytes per worker, and 8,191 cells from bottom to top (819 metres at the default
	// 0.1-metre cells) is Recast's span height limit (RC_SPAN_MAX_HEIGHT, static_asserted beside the builder), checked over the
	// whole input. A modifier's corners and vertical extent lie within 2^30 cells of the input's minimum, which Recast's int
	// cells hold.
	inline constexpr int NavBakeMergeRegionCells = 400;
	inline constexpr float NavBakeMaxEdgeError = 1.3f;
	inline constexpr float NavBakeMaxEdgeLength = 12.0f;
	inline constexpr float NavBakeDetailSampleCells = 6.0f;
	inline constexpr float NavBakeDetailMaxErrorCells = 1.0f;
	inline constexpr int NavBakeTileBorderMarginCells = 3;
	// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3E): a HeightBands box's bands, each NavHeightBandStep metres of
	// world height (anchored at 0), alternate two areas of cost 1, which a mesh with bands holds after its costs' areas.
	inline constexpr float NavHeightBandStep = 0.25f;
	inline constexpr size_t NavHeightBandAreas = 2;
	inline constexpr int MaxNavBakeGridCells = 4096;
	inline constexpr int MaxNavBakeHeightCells = 8191;
	inline constexpr double MaxNavBakeModifierReachCells = 1073741824.0;
	// The most tiles the input's bounds, grown by an agent type's border, span on the grid (Detour's tile and polygon
	// references share 22 bits, so a mesh never holds more).
	inline constexpr uint64_t MaxNavBakeTiles = uint64_t{ 1 } << MaxNavReferenceBits;
	// The most vertices and triangles a bake input holds (Recast counts them in int).
	inline constexpr size_t MaxNavBakeTriangles = 1U << 24;

	// The navigation mesh of `input` (see the file comment): one NavMeshAgent per agent type of input.Settings, in its
	// order, on the world grid (TileCells NavTileCells), the area costs of its Cost modifiers, and InputHash =
	// HashNavigationBakeInput(input), (M73) its passage table (the input's passages sorted by UUID), its tiles built as jobs of
	// `jobs` (inline without it). The result passes
	// ValidateNavMeshData. Errors: Validation when the input holds more than MaxNavBakeTriangles triangles, when a vertex or a
	// modifier's box or cost is not finite, when its bounds grown by an agent type's border reach past MaxNavTileReach of the
	// origin or span more than MaxNavBakeTiles tiles (the hint names a larger CellSize), or more than MaxNavBakeHeightCells
	// from bottom to top (a larger CellHeight), when a modifier lies more than MaxNavBakeModifierReachCells cells from the
	// bounds (naming its entity), when its modifiers have more than MaxNavMeshAreaCosts distinct costs, (M73) when it holds more
	// than MaxNavMeshPassages NavPassages, a passage's box or cost is not finite or its box lies beyond the bake's grid (naming
	// its entity), or a tile's passages need more colours than the area ids its costs and bands leave (naming the tile, its
	// agent type and its passages, with a hint), when a Recast step
	// fails for a reason of the input's (naming the step and the agent type, with Recast's message; the first failing tile in
	// grid order) and when the built mesh is outside the format's limits (ValidateNavMeshData's message: too many vertices or
	// polygons in a tile, Detour's reference bits; the hint names a larger CellSize); OutOfMemory when Recast cannot allocate
	// its working data (one of its objects, the heightfield's columns, or an allocation a step logs as out of memory).
	// Recast's working data is freed on every path. Any thread that may wait for `jobs` (Recast's hooks are thread-safe); an
	// input with links needs the process context's Navigation step too (step 5's NavigationWorld, whose Detour hooks are).
	[[nodiscard]] Result<NavMeshData> BuildNavMesh(const NavigationBakeInput& input, JobSystem* jobs = nullptr);

	// Sets Recast's allocator and assert hooks. A second call without RemoveNavMeshBuildHooks is a programmer error
	// (asserted). Main thread, before any bake.
	void InstallNavMeshBuildHooks();

	// Asserts (ENGINE_CORE_ASSERT: a leak corrupts nothing, so it never ends a process whose asserts are compiled out) that
	// no Recast allocation is live, then puts Recast's default hooks back. Does nothing when not installed. Main thread.
	void RemoveNavMeshBuildHooks();

	// Whether InstallNavMeshBuildHooks ran without a RemoveNavMeshBuildHooks since.
	[[nodiscard]] bool AreNavMeshBuildHooksInstalled();

	// The number of Recast allocations not yet freed (rcAlloc minus rcFree of non-null blocks). Thread-safe.
	[[nodiscard]] size_t GetLiveNavMeshBuildAllocationCount();

}
