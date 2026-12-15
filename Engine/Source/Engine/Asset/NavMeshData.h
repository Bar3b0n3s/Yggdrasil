#pragma once

#include "Engine/Asset/Asset.h"
#include "Engine/Asset/AssetType.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Navigation meshes (M30, Docs/Decisions/0045-m30-navigation.md decision 4; M51, Docs/Decisions/0070-m51-tiled-navigation.md
// decisions 3A and 3B; M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3B): a scene's baked navigation mesh as
// an asset (AssetType::NavMesh, format version 3). `navigation.bake`
// (EditorCore/Navigation/NavigationBake.h) builds one mesh per agent type of the scene's Navigation component with Recast and
// writes the source file, `<scene>.navmesh`, committed with the scene it was baked for; NavMeshImporter (version 1) cooks it,
// and the Navigation component's NavMesh references it, so a play session builds Detour's mesh from it (Navigation module)
// and the debug view draws its polygons. Data only, and a first-party format: Detour's own tile data is built from it at load
// with dtCreateNavMeshData, never trusted as bytes, and ValidateNavMeshData checks everything dtCreateNavMeshData, Detour's
// tile joins and its queries read, so no payload that passes it makes Detour read outside its arrays.
//   - The world tile grid (M51 decision 3A, the interface M65 joins scenes' meshes on): a tile is NavTileCells cells of the
//     agent type's CellSize a side, and tile (X, Z) covers [X * W, (X + 1) * W) x [Z * W, (Z + 1) * W) of the baked scene's
//     world space, anchored at its origin (GetNavTileBounds), so a scene baked alone in world space gives the tiles a bake of
//     a larger world gives where no other geometry reaches them.
//   - One NavMeshAgent per agent type, in the component's order: the agent type it was baked for (name, radius, height,
//     maximum slope and step), its cells, and its tiles in grid order (Z, then X), each Recast's rcPolyMesh and
//     rcPolyMeshDetail of that tile (built with a border, so an edge on the tile's border that continues into the next tile is
//     a portal). Tiles without polygons are not stored.
//   - Vertices are cell coordinates: vertex i of a tile sits at its BoundsMin + (x * CellSize, y * CellHeight, z * CellSize)
//     for its three uint16 values (x, y, z) = Vertices[3i .. 3i + 2].
//   - A polygon is 2 * VerticesPerPolygon uint16 values: its vertex indices (at least three, then NavMeshNullIndex for the
//     unused slots) and, for its edge from vertex j to vertex j + 1, the index of the polygon across it, NavMeshNullIndex for a
//     border edge, or a portal, NavMeshPortalFlag | side, on an edge along the tile's border at that side (Recast's sides:
//     NavMeshPortalMinusX, NavMeshPortalPlusZ, NavMeshPortalPlusX, NavMeshPortalMinusZ), which Detour joins to the polygons of
//     the next tile across it. Areas holds each polygon's area: NavMeshWalkableArea, or 1 + i for AreaCosts[i], the cost of a
//     NavModifier's area.
//   - The detail mesh: four uint32 per polygon (its first detail vertex, its vertex count, its first detail triangle and its
//     triangle count), DetailVertices in world space (three floats each; a polygon's detail vertices start with copies of its
//     own vertices) and four bytes per detail triangle (three indices into the polygon's detail vertices, then Recast's edge
//     flags).
//   - Off-mesh links (M51 decision 3D): a tile holds each NavLink of its agent type whose start lies in it, as a NavMeshTileLink
//     (its ends, the radius within which each end finds the mesh, its direction, its area and its entry of the mesh's Links
//     table, which names the NavLink's entity and Kind for the scripts a path tells of its crossings).
//   - A version 1 mesh (engine 0.9.0's, one tile per agent type without a border) reads as one ungridded tile per agent type
//     (TileCells 0): its own bounds, no portal and no link. It answers every query as engine 0.9.0 does, so a game that does
//     not rebake keeps its hashes (M51 decision 3F).
//   - Passages (M73 decision 3B, frozen for the carving extra by decision 3J item 1): the mesh's passage table, one
//     NavMeshPassage per NavPassage the bake read (its entity and its baked box), sorted by UUID, an entry's index its place;
//     a tile's PolygonPassages, empty or one value per polygon (0 none, else 1 + the passage's index), and each tile link's
//     Passage (likewise), so the run time switches a passage's polygons and links without a rebake. The bake keeps every
//     polygon inside one passage's box (Asset/NavMeshPassages.h). An entry no polygon or link names is valid (the bake
//     reports it in emptyPassages).
//   - InputHash is the bake input's XXH64 (Scene/NavigationBakeInput.h's HashNavigationBakeInput: the static geometry, the
//     modifiers, the links and the Navigation component's settings), which project.validate recomputes to report
//     NAV_MESH_STALE.
//
// The source file is the 8-byte source header ("ENAV" then the uint32 version, little-endian) followed by the payload of its
// version: navigation.bake writes version 3 (M73), and ReadNavMeshSource reads 1, 2 and 3; a version 1 or 2 source reads with
// no passages. The cooked artifact (§6.8) carries the version 3 payload after its CookedHeader, whichever version its source
// is.

namespace Engine {

	// An agent type's limits (the Navigation component's ranges, and the checks of ValidateNavMeshData).
	inline constexpr uint32_t MaxNavAgentTypes = 4;
	inline constexpr size_t MaxNavAgentNameLength = 64; // bytes of UTF-8
	inline constexpr float MinNavAgentRadius = 0.05f;   // metres
	inline constexpr float MaxNavAgentRadius = 10.0f;
	inline constexpr float MinNavAgentHeight = 0.1f; // metres
	inline constexpr float MaxNavAgentHeight = 20.0f;
	inline constexpr float MaxNavAgentSlope = 85.0f; // degrees, from 0
	inline constexpr float MaxNavAgentStep = 10.0f;  // metres, from 0
	// The bake's voxels (the Navigation component's CellSize and CellHeight), in metres.
	inline constexpr float MinNavCellSize = 0.01f;
	inline constexpr float MaxNavCellSize = 10.0f;
	// The largest cost a NavModifier or a NavLink gives its area (Detour's filter multiplies a path's length inside it), and
	// the most areas a mesh holds: Detour has 64 area ids, of which 0 is Recast's null area and 63 its walkable area.
	inline constexpr float MaxNavAreaCost = 10000.0f;
	inline constexpr uint32_t MaxNavMeshAreaCosts = 62;
	inline constexpr uint8_t NavMeshWalkableArea = 63;
	// Detour's polygons: 3 to 6 vertices (DT_VERTS_PER_POLYGON), vertex indices and counts below 0xffff, which marks an
	// unused slot or a border edge. Detour stores a polygon's neighbour as its index + 1 and reads DT_EXT_LINK (0x8000) as a
	// link to another tile (dtCreateNavMeshData, connectIntLinks), so a tile holds at most 0x7fff polygons and every
	// neighbour index is below 0x7fff (static_asserted beside Detour, Navigation/NavigationRuntime.cpp).
	inline constexpr uint32_t NavMeshMinVerticesPerPolygon = 3;
	inline constexpr uint32_t NavMeshMaxVerticesPerPolygon = 6;
	inline constexpr uint16_t NavMeshNullIndex = 0xffff;
	inline constexpr uint32_t MaxNavMeshVertices = 0xfffe;
	inline constexpr uint32_t MaxNavMeshPolygons = 0x7fff;
	// A portal (M51): Recast's flag on an edge along the tile's border that continues into the next tile, with the border's
	// side in its low bits (rcBuildPolyMesh's sides, which dtCreateNavMeshData turns into Detour's): the edge's two vertices
	// both lie on that border and differ along it, and no other value with the flag is a neighbour.
	inline constexpr uint16_t NavMeshPortalFlag = 0x8000;
	inline constexpr uint16_t NavMeshPortalMinusX = 0; // x = 0
	inline constexpr uint16_t NavMeshPortalPlusZ = 1;  // z = TileCells
	inline constexpr uint16_t NavMeshPortalPlusX = 2;  // x = TileCells
	inline constexpr uint16_t NavMeshPortalMinusZ = 3; // z = 0
	// The detail mesh: Detour stores a polygon's extra detail vertices and its triangle count in a byte each, and every
	// polygon's extra detail vertices together in a uint16 range.
	inline constexpr uint32_t MaxNavMeshDetailVerticesPerPolygon = 255; // beyond the polygon's own
	inline constexpr uint32_t MaxNavMeshDetailTrianglesPerPolygon = 255;
	inline constexpr uint32_t MaxNavMeshExtraDetailVertices = 0xffff;
	// A detail triangle's fourth byte flags each of its edges (bits 0, 2 and 4 for the edges from its vertex 0, 1 and 2) that
	// lies on its polygon's boundary (Recast's flags, Detour's DT_DETAIL_EDGE_BOUNDARY). Detour's closest point to a
	// position outside a polygon walks only the flagged edges of the polygon's detail triangles and reads its result
	// unchecked, so every polygon has at least one detail triangle and at least one flagged edge.
	inline constexpr uint8_t NavMeshDetailBoundaryEdges = 0x15;
	inline constexpr uint32_t MaxNavMeshDetailVertices = 1U << 20;
	inline constexpr uint32_t MaxNavMeshDetailTriangles = 1U << 20;
	// Detour quantizes positions inside a tile's bounds to uint16 steps of CellSize on all three axes (its BV tree and its
	// polygon queries), and converts a detail vertex's offset from BoundsMin to int on the way, so a tile's bounds span at
	// most MaxNavMeshBoundsCells cells of CellSize along each axis (Y included), lie within MaxNavMeshCoordinate of the
	// origin, and every detail vertex lies within the bounds grown by MaxNavMeshDetailMarginCells cells (CellSize along X
	// and Z, CellHeight along Y): Recast's detail mesh rises up to a cell or two above the polygon mesh's vertices.
	inline constexpr uint32_t MaxNavMeshBoundsCells = 65534;
	inline constexpr float MaxNavMeshCoordinate = 1.0e9f; // metres, as MaxPhysicsCoordinate
	inline constexpr uint32_t MaxNavMeshDetailMarginCells = 16;
	// The world tile grid (M51 decision 3A): a tile is NavTileCells cells a side (an engine constant, so no Navigation field
	// and no scene's hash moves), and every gridded tile lies within MaxNavTileReach metres of the origin along X and Z, where
	// float keeps a vertex on a border within Detour's 1 cm join of its neighbour's.
	inline constexpr uint32_t NavTileCells = 256;
	inline constexpr float MaxNavTileReach = 16384.0f; // metres
	// Detour's 32-bit polygon references keep at least 10 bits for the tile's salt (dtNavMesh::init), so an agent type's tile
	// bits (ilog2 of the next power of two of its tile count) and polygon bits (of its largest tile's polygons and links) add
	// up to at most MaxNavReferenceBits.
	inline constexpr uint32_t MaxNavReferenceBits = 22;
	// Off-mesh links (M51 decision 3D): at most MaxNavMeshLinks entries in a mesh's table and MaxNavMeshTileLinks in a tile;
	// a link's Kind is 1 to MaxNavLinkKindLength bytes of UTF-8 and its Radius in [MinNavLinkRadius, MaxNavLinkRadius]
	// metres. Detour stores a tile's links as polygons of two vertices after the tile's own, in uint16 indices, so a tile's
	// vertices and two per link stay below NavMeshNullIndex.
	inline constexpr uint32_t MaxNavMeshLinks = 65535;
	inline constexpr uint32_t MaxNavMeshTileLinks = 1024;
	inline constexpr size_t MaxNavLinkKindLength = 32;
	inline constexpr float MinNavLinkRadius = 0.05f;
	inline constexpr float MaxNavLinkRadius = 10.0f;
	// Passages (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decisions 3A and 3B): at most MaxNavMeshPassages entries
	// in a mesh's table; a NavPassage's Key is 0 to MaxNavPassageKeyLength bytes of UTF-8 (empty: no key passes it closed), and
	// a NavAccess holds at most MaxNavAccessEntries keys, avoided keys and avoided passages, each key 1 to
	// MaxNavPassageKeyLength bytes. Detour's flags (decision 3J item 5): NavPolyWalkableFlag on every polygon and link,
	// NavPolyPassageFlag also on a passage's, the other 14 bits reserved for the carving extra.
	inline constexpr uint32_t MaxNavMeshPassages = 4096;
	inline constexpr size_t MaxNavPassageKeyLength = 32;
	inline constexpr size_t MaxNavAccessEntries = 32;
	inline constexpr uint16_t NavPolyWalkableFlag = 0x1;
	inline constexpr uint16_t NavPolyPassageFlag = 0x2;
	// The source file's magic, its first four bytes.
	inline constexpr std::array<char, 4> NavMeshSourceMagic = { 'E', 'N', 'A', 'V' };

	// One entry of a mesh's passage table (M73): the NavPassage it was baked from and its baked box (NavBakePassage's, the yawed
	// box its polygons were marked from), so ClosedByObstacles tests the geometry the bake used and the view draws it.
	struct NavMeshPassage
	{
		UUID Entity{};
		std::array<glm::vec2, 4> Corners{}; // (x, z), going around: +X +Z, +X -Z, -X -Z, -X +Z in its yawed axes
		float MinY = 0.0f;
		float MaxY = 0.0f;

		bool operator==(const NavMeshPassage&) const = default;
	};

	// One entry of a mesh's link table: the NavLink it was baked from, which a path's crossing names.
	struct NavMeshLink
	{
		UUID Entity{};
		std::string Kind{}; // 1 to MaxNavLinkKindLength bytes ("Jump", "Leap", "Drop")

		bool operator==(const NavMeshLink&) const = default;
	};

	// One off-mesh link of a tile, which Detour stores as a polygon of its two ends: its start lies in the tile (Detour's
	// classifier: BoundsMin <= x < BoundsMax along X and Z), its end in the tile or one of its eight neighbours.
	struct NavMeshTileLink
	{
		glm::vec3 Start{ 0.0f };
		glm::vec3 End{ 0.0f };
		float Radius = 0.5f;                // how far each end looks for a polygon (metres, horizontally; the agent's step vertically)
		bool Bidirectional = true;          // a one-way link is walked from Start to End only
		uint8_t Area = NavMeshWalkableArea; // NavMeshWalkableArea or 1 + i for AreaCosts[i], as a polygon's
		uint32_t Link = 0;                  // its entry of NavMeshData::Links
		uint16_t Passage = 0;               // M73: 0 none, else 1 + the entry of NavMeshData::Passages of its NavLink's entity

		bool operator==(const NavMeshTileLink&) const = default;
	};

	// One tile of an agent type's mesh (see the file comment).
	struct NavMeshTile
	{
		int32_t X = 0;
		int32_t Z = 0;
		// The tile's bounds: along X and Z its grid bounds (GetNavTileBounds), or an ungridded tile's own; along Y its
		// polygons' heights.
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
		uint32_t VerticesPerPolygon = NavMeshMaxVerticesPerPolygon;
		std::vector<uint16_t> Vertices{};        // 3 per vertex
		std::vector<uint16_t> Polygons{};        // 2 * VerticesPerPolygon per polygon
		std::vector<uint8_t> Areas{};            // 1 per polygon
		std::vector<uint32_t> DetailMeshes{};    // 4 per polygon
		std::vector<float> DetailVertices{};     // 3 per detail vertex
		std::vector<uint8_t> DetailTriangles{};  // 4 per detail triangle
		std::vector<uint16_t> PolygonPassages{}; // M73: empty, or 1 per polygon: 0 none, else 1 + its entry of NavMeshData::Passages
		std::vector<NavMeshTileLink> Links{};    // in the order they were baked

		[[nodiscard]] size_t GetVertexCount() const { return Vertices.size() / 3; }
		[[nodiscard]] size_t GetPolygonCount() const { return Areas.size(); }

		bool operator==(const NavMeshTile&) const = default;
	};

	// One agent type's baked mesh (see the file comment).
	struct NavMeshAgent
	{
		// The agent type it was baked for (NavAgentType of the Navigation component at bake time).
		std::string Name{};
		float Radius = 0.4f;
		float Height = 1.8f;
		float MaxSlope = 45.0f; // degrees
		float MaxStep = 0.4f;
		// The voxels.
		float CellSize = 0.2f;
		float CellHeight = 0.1f;
		// NavTileCells for a mesh on the world grid; 0 for a version 1 mesh's one ungridded tile, which keeps its own bounds,
		// holds no portal and no link and is never joined.
		uint32_t TileCells = NavTileCells;
		std::vector<NavMeshTile> Tiles{}; // in grid order (Z, then X); each holds polygons

		[[nodiscard]] bool IsGridded() const { return TileCells != 0; }
		// The polygons of every tile.
		[[nodiscard]] size_t GetPolygonCount() const;

		bool operator==(const NavMeshAgent&) const = default;
	};

	// A loaded navigation mesh (AssetType::NavMesh). Plain data; immutable once loaded.
	struct NavMeshData : Asset
	{
		static constexpr AssetType StaticType = AssetType::NavMesh;
		// The cooked payload layout below and the newest source file version (M51: tiles, portals and links; M73: passages;
		// versions 1 and 2 are still read from a source).
		static constexpr uint16_t FormatVersion = 3;

		NavMeshData()
			: Asset(StaticType)
		{
		}

		uint64_t InputHash = 0;
		std::vector<float> AreaCosts{};         // area 1 + i costs AreaCosts[i]
		std::vector<NavMeshLink> Links{};       // the link table, which the tiles' links name by index
		std::vector<NavMeshPassage> Passages{}; // M73: the passage table, sorted by UUID, which polygons and links name by index
		std::vector<NavMeshAgent> Agents{};     // 1 to MaxNavAgentTypes, names unique
	};

	// A tile's bounds along X and Z (GetNavTileBounds): the half-open box [Min, Max).
	struct NavTileBounds
	{
		glm::vec2 Min{ 0.0f }; // (x, z)
		glm::vec2 Max{ 0.0f };
	};

	// The width of a tile of the world grid for cells of `cellSize` metres: NavTileCells * cellSize, in double.
	[[nodiscard]] double GetNavTileWidth(float cellSize);

	// Tile (x, z)'s bounds along X and Z for cells of `cellSize`: [x * W, (x + 1) * W) and [z * W, (z + 1) * W) (W =
	// GetNavTileWidth), each computed in double and rounded to float once, so the bake, the validation and the run-time world
	// give neighbours bounds that meet bit for bit. Pure.
	[[nodiscard]] NavTileBounds GetNavTileBounds(int64_t x, int64_t z, float cellSize);

	// The grid coordinate (along one axis) of the tile whose half-open bounds (GetNavTileBounds) hold `coordinate`, for cells
	// of `cellSize`. Pure; `coordinate` finite and within MaxNavTileReach of the origin (asserted), so the tile's coordinate
	// converts to int64 (callers check external input first, in double).
	[[nodiscard]] int64_t FindNavTileCoordinate(float coordinate, float cellSize);

	// The invariants every producer guarantees and every reader re-checks on untrusted data (the file comment's layout):
	//   - 1 to MaxNavAgentTypes agents with unique names of 1 to MaxNavAgentNameLength bytes; at most MaxNavMeshAreaCosts
	//     area costs, each finite and in [1, MaxNavAreaCost]; at most MaxNavMeshLinks links, each Kind of 1 to
	//     MaxNavLinkKindLength bytes; (M73) at most MaxNavMeshPassages passages, sorted by UUID without duplicates, each box's
	//     corners and vertical extent finite and within MaxNavMeshCoordinate of the origin, with MinY <= MaxY;
	//   - per agent: Radius, Height, MaxSlope and MaxStep finite and in their ranges; CellSize and CellHeight finite and in
	//     [MinNavCellSize, MaxNavCellSize]; TileCells NavTileCells or 0; an ungridded agent (0) holds at most one tile, at
	//     (0, 0), without a portal or a link; a gridded one holds its tiles strictly in grid order, each with its grid bounds
	//     along X and Z (GetNavTileBounds) within MaxNavTileReach of the origin; its tile bits and polygon bits at most
	//     MaxNavReferenceBits (the hint names a larger CellSize);
	//   - per tile: at least one polygon; its bounds finite, within MaxNavMeshCoordinate of the origin with BoundsMin <=
	//     BoundsMax, at most MaxNavMeshBoundsCells cells of CellSize along each axis, and wider than zero along X and Z;
	//     VerticesPerPolygon in [3, 6]; array sizes that agree (Vertices a multiple of 3 and at most MaxNavMeshVertices
	//     vertices, 2 * VerticesPerPolygon uint16 per polygon, at most MaxNavMeshPolygons polygons, 4 DetailMeshes values per
	//     polygon, DetailVertices a multiple of 3 and DetailTriangles of 4, within their limits); a gridded tile's vertices at
	//     most TileCells along X and Z;
	//   - every polygon: its first three vertex indices below the vertex count, then indices below it until the first
	//     NavMeshNullIndex and only NavMeshNullIndex after; each used edge's neighbour NavMeshNullIndex, a polygon's index or,
	//     in a gridded tile, a portal on an edge whose two vertices lie on that side's border and differ along it (an unused
	//     slot's neighbour NavMeshNullIndex); its area NavMeshWalkableArea or in [1, AreaCosts.size()];
	//   - every polygon's detail mesh: at least as many detail vertices as the polygon has vertices and at most
	//     MaxNavMeshDetailVerticesPerPolygon more, its vertex and triangle ranges inside DetailVertices and DetailTriangles,
	//     1 to MaxNavMeshDetailTrianglesPerPolygon triangles, at least one of them flagging an edge as the polygon's boundary
	//     (NavMeshDetailBoundaryEdges), each triangle's three indices below its vertex count; the extra detail vertices of all
	//     polygons together at most MaxNavMeshExtraDetailVertices; every detail vertex finite and within the bounds grown by
	//     MaxNavMeshDetailMarginCells cells;
	//   - (M73) a tile's PolygonPassages empty or one per polygon, each value at most Passages.size();
	//   - every tile link (at most MaxNavMeshTileLinks a tile, and the tile's vertices plus two per link below
	//     NavMeshNullIndex): its ends finite and within MaxNavMeshCoordinate; its start in the tile's bounds by Detour's
	//     classifier (BoundsMin <= x < BoundsMax along X and Z), its end in the tile's or a neighbour's; Radius in
	//     [MinNavLinkRadius, MaxNavLinkRadius]; Area NavMeshWalkableArea or in [1, AreaCosts.size()]; Link below Links.size(),
	//     and each entry at most once in an agent type; (M73) Passage at most Passages.size().
	// Pure. Errors: Validation naming the first violation ("agent 'Small': tile (0, -1): polygon 12's vertex 3 is 70 of 64").
	[[nodiscard]] Status ValidateNavMeshData(const NavMeshData& mesh);

	// The payload (FormatVersion 3), little-endian, floats as their bits:
	//     uint64 InputHash
	//     uint32 AreaCostCount; AreaCostCount x f32
	//     uint32 LinkCount; per link: uint64 Entity; string Kind (uint32 byte length, UTF-8)
	//     uint32 PassageCount; per passage: uint64 Entity; 4 x (f32 x, f32 z) Corners; f32 MinY, MaxY (version 3)
	//     uint32 AgentCount; per agent:
	//         string Name; f32 Radius, Height, MaxSlope, MaxStep, CellSize, CellHeight; uint32 TileCells
	//         uint32 TileCount; per tile:
	//             int32 X, Z; f32x3 BoundsMin; f32x3 BoundsMax; uint32 VerticesPerPolygon;
	//             uint32 VertexCount; 3 x VertexCount x uint16
	//             uint32 PolygonCount; 2 x VerticesPerPolygon x PolygonCount x uint16; PolygonCount x uint8 (areas);
	//                 4 x PolygonCount x uint32 (detail meshes)
	//             uint32 DetailVertexCount; 3 x DetailVertexCount x f32
	//             uint32 DetailTriangleCount; 4 x DetailTriangleCount x uint8
	//             uint32 PolygonPassageCount (0 or PolygonCount); PolygonPassageCount x uint16 (version 3)
	//             uint32 LinkCount; per link: f32x3 Start; f32x3 End; f32 Radius; uint8 Bidirectional; uint8 Area; uint32 Link;
	//                 uint16 Passage (version 3)
	// Version 2's payload is the same without the three parts marked version 3.
	// Asserts ValidateNavMeshData. Pure; equal meshes give equal bytes in every configuration (no padding), so two bakes that
	// build equal meshes write byte-identical files.
	[[nodiscard]] Buffer SerializeNavMeshPayload(const NavMeshData& mesh);

	// Reads a payload written by SerializeNavMeshPayload: every count is checked against its limit and the bytes left before
	// anything is allocated, then ValidateNavMeshData. Never asserts on data (fuzzed: the fuzz target NavMeshData,
	// "NavMeshData: 10,000 seeded mutations of a payload never crash"). Errors: Parse for truncation, a count above its limit
	// or trailing bytes; Validation from ReadString's UTF-8 check and from ValidateNavMeshData.
	[[nodiscard]] Result<NavMeshData> DeserializeNavMeshPayload(std::span<const std::byte> payload);

	// The source file of `mesh`: the source header (NavMeshSourceMagic, then uint32 FormatVersion) followed by
	// SerializeNavMeshPayload. What navigation.bake writes. Asserts ValidateNavMeshData.
	[[nodiscard]] Buffer WriteNavMeshSource(const NavMeshData& mesh);

	// Reads a source file (the importer's input, external input): the magic, then the version, then its payload: version 3
	// through DeserializeNavMeshPayload; version 2 (M51's) by the same reader without the passages' parts, so with no
	// passages; version 1 (engine 0.9.0's layout, ADR 0045 decision 4: per agent its bounds and one
	// polygon mesh) as one ungridded tile per agent type at (0, 0) with the agent's bounds (none for an agent without
	// polygons), its bounds and arrays checked by version 1's rules first. Errors: Parse for a missing or wrong magic;
	// UnsupportedVersion for another version (naming it); those of the payload's reader.
	[[nodiscard]] Result<NavMeshData> ReadNavMeshSource(std::span<const std::byte> source);

	// The complete cooked artifact (CookedHeader + payload, §6.8) of `mesh`, produced by a source of version
	// `importerVersion`. Asserts ValidateNavMeshData (through SerializeNavMeshPayload).
	[[nodiscard]] Buffer CookNavMesh(const NavMeshData& mesh, uint32_t importerVersion);

	// The mesh of a cooked artifact (both asset managers' loader for AssetType::NavMesh, RegisterBuiltinLoaders):
	// ReadCookedArtifact with AssetType::NavMesh and FormatVersion, then the payload. Errors: as ReadCookedArtifact and
	// DeserializeNavMeshPayload.
	[[nodiscard]] Result<AssetRef<NavMeshData>> LoadCookedNavMesh(std::span<const std::byte> cooked);

	// The world position of `tile`'s vertex `index` (below GetVertexCount(), asserted) for `agent`'s cells: BoundsMin +
	// (x * CellSize, y * CellHeight, z * CellSize). Pure; IEEE-exact operations only.
	[[nodiscard]] glm::vec3 GetNavMeshVertexPosition(const NavMeshAgent& agent, const NavMeshTile& tile, size_t index);

	// The number of vertices of `tile`'s polygon `polygon` (below GetPolygonCount(), asserted): the indices before its first
	// NavMeshNullIndex. Pure.
	[[nodiscard]] uint32_t GetNavMeshPolygonVertexCount(const NavMeshTile& tile, size_t polygon);

	// Whether `neighbour`, a polygon's neighbour value, is a portal (NavMeshPortalFlag with a side of 0 to 3).
	[[nodiscard]] constexpr bool IsNavMeshPortal(uint16_t neighbour)
	{
		return (neighbour & NavMeshPortalFlag) != 0 && neighbour != NavMeshNullIndex && (neighbour & ~NavMeshPortalFlag) <= NavMeshPortalMinusZ;
	}

}
