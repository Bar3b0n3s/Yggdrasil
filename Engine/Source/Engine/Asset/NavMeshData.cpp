#include "EnginePCH.h"
#include "Engine/Asset/NavMeshData.h"

#include "Engine/Asset/CookedFormat.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/BinaryReader.h"
#include "Engine/Core/BinaryWriter.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <set>
#include <string_view>
#include <utility>

// The navigation mesh's formats (NavMeshData.h; Docs/Decisions/0045-m30-navigation.md decision 4,
// Docs/Decisions/0070-m51-tiled-navigation.md decision 3B; M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3B):
// the payload, its validation and the `.navmesh` source file that navigation.bake writes and NavMeshImporter reads.

namespace Engine {

	namespace Utils {

		// The source header: the magic and the uint32 version.
		constexpr size_t NavMeshSourceHeaderBytes = NavMeshSourceMagic.size() + sizeof(uint32_t);
		// The version 1 payload of engine 0.9.0 (ADR 0045 decision 4) and the version 2 payload of M51 (without passages), which
		// sources may still hold.
		constexpr uint32_t NavMeshSourceVersion1 = 1;
		constexpr uint32_t NavMeshSourceVersion2 = 2;
		// The fewest bytes a tile, a link table entry and a tile link take in the payload (a tile's fixed fields and empty
		// arrays; an entry's entity and an empty Kind), checked against the bytes left before a count is allocated.
		constexpr uint64_t MinNavMeshTileBytes = 2 * sizeof(int32_t) + 6 * sizeof(float) + 6 * sizeof(uint32_t);
		constexpr uint64_t MinNavMeshLinkBytes = sizeof(uint64_t) + sizeof(uint32_t);
		constexpr uint64_t NavMeshTileLinkBytes = 7 * sizeof(float) + 2 * sizeof(uint8_t) + sizeof(uint32_t);
		// M73's version 3 parts: a passage table entry, a tile's passage count and a tile link's passage.
		constexpr uint64_t NavMeshPassageBytes = sizeof(uint64_t) + 10 * sizeof(float);
		constexpr uint64_t NavMeshTilePassagesBytes = sizeof(uint32_t);
		constexpr uint64_t NavMeshTileLinkPassageBytes = sizeof(uint16_t);
		// The most tiles an agent type holds: one polygon bit at least is left of Detour's reference bits.
		constexpr uint64_t MaxNavMeshAgentTiles = uint64_t{ 1 } << MaxNavReferenceBits;

		[[nodiscard]] static bool IsFiniteIn(float value, float minimum, float maximum)
		{
			return std::isfinite(value) && value >= minimum && value <= maximum;
		}

		[[nodiscard]] static bool IsFinite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// Detour's bits for `count` items: ilog2(nextPow2(count)) (dtNavMesh::init), for a count of at least 1.
		[[nodiscard]] static uint32_t GetReferenceBits(uint64_t count)
		{
			return static_cast<uint32_t>(std::bit_width(std::bit_ceil(count))) - 1;
		}

		// The agent's own fields, before its tiles are read.
		[[nodiscard]] static Status ValidateAgentSettings(const NavMeshAgent& agent)
		{
			if (!IsFiniteIn(agent.Radius, MinNavAgentRadius, MaxNavAgentRadius))
				return MakeError(ErrorCode::Validation, "its Radius is {}; an agent's radius is in [{}, {}] metres", agent.Radius, MinNavAgentRadius, MaxNavAgentRadius);
			if (!IsFiniteIn(agent.Height, MinNavAgentHeight, MaxNavAgentHeight))
				return MakeError(ErrorCode::Validation, "its Height is {}; an agent's height is in [{}, {}] metres", agent.Height, MinNavAgentHeight, MaxNavAgentHeight);
			if (!IsFiniteIn(agent.MaxSlope, 0.0f, MaxNavAgentSlope))
				return MakeError(ErrorCode::Validation, "its MaxSlope is {}; an agent's maximum slope is in [0, {}] degrees", agent.MaxSlope, MaxNavAgentSlope);
			if (!IsFiniteIn(agent.MaxStep, 0.0f, MaxNavAgentStep))
				return MakeError(ErrorCode::Validation, "its MaxStep is {}; an agent's maximum step is in [0, {}] metres", agent.MaxStep, MaxNavAgentStep);
			if (!IsFiniteIn(agent.CellSize, MinNavCellSize, MaxNavCellSize) || !IsFiniteIn(agent.CellHeight, MinNavCellSize, MaxNavCellSize))
			{
				return MakeError(ErrorCode::Validation, "its cells are {} x {} metres; each is in [{}, {}]", agent.CellSize, agent.CellHeight, MinNavCellSize,
					MaxNavCellSize);
			}
			if (agent.TileCells != 0 && agent.TileCells != NavTileCells)
				return MakeError(ErrorCode::Validation, "its tiles are {} cells a side; a mesh's tiles are {} cells (or 0, a version 1 mesh's one tile)", agent.TileCells, NavTileCells);
			return {};
		}

		// The tile's bounds and array sizes, before any index is read. A version 1 agent's tile without polygons (`allowEmpty`)
		// passes when its bounds and arrays do.
		[[nodiscard]] static Status ValidateTileShape(const NavMeshAgent& agent, const NavMeshTile& tile, bool allowEmpty)
		{
			if (!IsFinite(tile.BoundsMin) || !IsFinite(tile.BoundsMax) || glm::any(glm::greaterThan(tile.BoundsMin, tile.BoundsMax)))
				return MakeError(ErrorCode::Validation, "its bounds are not finite, or their minimum exceeds their maximum");
			if (glm::any(glm::greaterThan(glm::abs(tile.BoundsMin), glm::vec3(MaxNavMeshCoordinate)))
				|| glm::any(glm::greaterThan(glm::abs(tile.BoundsMax), glm::vec3(MaxNavMeshCoordinate))))
			{
				return MakeError(ErrorCode::Validation, "its bounds reach beyond {} metres of the origin", MaxNavMeshCoordinate);
			}
			for (int axis = 0; axis < 3; ++axis)
			{
				const double cells = (static_cast<double>(tile.BoundsMax[axis]) - static_cast<double>(tile.BoundsMin[axis])) / static_cast<double>(agent.CellSize);
				if (cells > static_cast<double>(MaxNavMeshBoundsCells))
				{
					return MakeError(ErrorCode::Validation, "its bounds span {} cells of {} metres along {}; a mesh spans at most {}", cells, agent.CellSize, "XYZ"[axis],
						MaxNavMeshBoundsCells);
				}
			}
			const size_t polygons = tile.GetPolygonCount();
			if (polygons == 0 && !allowEmpty)
				return MakeError(ErrorCode::Validation, "it holds no polygon; a tile without polygons is not stored");
			if (polygons > 0 && (tile.BoundsMax.x <= tile.BoundsMin.x || tile.BoundsMax.z <= tile.BoundsMin.z))
				return MakeError(ErrorCode::Validation, "its bounds have no width along X or Z, though it has polygons");
			if (tile.VerticesPerPolygon < NavMeshMinVerticesPerPolygon || tile.VerticesPerPolygon > NavMeshMaxVerticesPerPolygon)
			{
				return MakeError(ErrorCode::Validation, "its polygons have {} vertex slots; a polygon has {} to {}", tile.VerticesPerPolygon,
					NavMeshMinVerticesPerPolygon, NavMeshMaxVerticesPerPolygon);
			}
			if (tile.Vertices.size() % 3 != 0 || tile.GetVertexCount() > MaxNavMeshVertices)
				return MakeError(ErrorCode::Validation, "it holds {} vertex coordinates; a mesh holds 3 per vertex and at most {} vertices", tile.Vertices.size(), MaxNavMeshVertices);
			if (polygons > MaxNavMeshPolygons)
				return MakeError(ErrorCode::Validation, "it holds {} polygons; a mesh holds at most {}", polygons, MaxNavMeshPolygons);
			if (tile.Polygons.size() != polygons * 2 * tile.VerticesPerPolygon)
			{
				return MakeError(ErrorCode::Validation, "it holds {} polygon values for {} polygons of {} slots; each polygon takes {}", tile.Polygons.size(), polygons,
					tile.VerticesPerPolygon, 2 * tile.VerticesPerPolygon);
			}
			if (tile.DetailMeshes.size() != polygons * 4)
				return MakeError(ErrorCode::Validation, "it holds {} detail-mesh values for {} polygons; each polygon takes 4", tile.DetailMeshes.size(), polygons);
			if (tile.DetailVertices.size() % 3 != 0 || tile.DetailVertices.size() / 3 > MaxNavMeshDetailVertices)
			{
				return MakeError(ErrorCode::Validation, "it holds {} detail vertex coordinates; a mesh holds 3 per detail vertex and at most {} detail vertices",
					tile.DetailVertices.size(), MaxNavMeshDetailVertices);
			}
			if (tile.DetailTriangles.size() % 4 != 0 || tile.DetailTriangles.size() / 4 > MaxNavMeshDetailTriangles)
			{
				return MakeError(ErrorCode::Validation, "it holds {} detail triangle bytes; a mesh holds 4 per detail triangle and at most {} detail triangles",
					tile.DetailTriangles.size(), MaxNavMeshDetailTriangles);
			}
			if (agent.IsGridded())
			{
				// A gridded tile's polygons lie inside it: Recast's vertices of a tile built with a border are at most TileCells
				// along X and Z, and a portal names its border by those coordinates.
				for (size_t vertex = 0; vertex < tile.GetVertexCount(); ++vertex)
				{
					const uint16_t* cell = tile.Vertices.data() + vertex * 3;
					if (cell[0] > agent.TileCells || cell[2] > agent.TileCells)
						return MakeError(ErrorCode::Validation, "vertex {} lies at cell ({}, {}), outside the tile's {} cells", vertex, cell[0], cell[2], agent.TileCells);
				}
			}
			const glm::dvec3 cell(agent.CellSize, agent.CellHeight, agent.CellSize);
			const glm::dvec3 lowest = glm::dvec3(tile.BoundsMin) - cell * static_cast<double>(MaxNavMeshDetailMarginCells);
			const glm::dvec3 highest = glm::dvec3(tile.BoundsMax) + cell * static_cast<double>(MaxNavMeshDetailMarginCells);
			for (size_t index = 0; index < tile.DetailVertices.size(); ++index)
			{
				const float coordinate = tile.DetailVertices[index];
				if (!std::isfinite(coordinate))
					return MakeError(ErrorCode::Validation, "detail vertex {}'s coordinate {} is not finite", index / 3, index % 3);
				const size_t axis = index % 3;
				if (static_cast<double>(coordinate) < lowest[static_cast<int>(axis)] || static_cast<double>(coordinate) > highest[static_cast<int>(axis)])
				{
					return MakeError(ErrorCode::Validation, "detail vertex {}'s coordinate {} is {}, more than {} cells outside the bounds", index / 3, axis, coordinate,
						MaxNavMeshDetailMarginCells);
				}
			}
			return {};
		}

		// Whether the edge from `a` to `b` (vertex indices of `tile`) lies on the border at `side` of a tile of `tileCells`
		// cells and has length along it (dtNavMesh::connectExtLinks divides by its extent along the border).
		[[nodiscard]] static bool IsOnTileBorder(const NavMeshTile& tile, uint16_t a, uint16_t b, uint16_t side, uint32_t tileCells)
		{
			const uint16_t* first = tile.Vertices.data() + static_cast<size_t>(a) * 3;
			const uint16_t* second = tile.Vertices.data() + static_cast<size_t>(b) * 3;
			switch (side)
			{
				case NavMeshPortalMinusX:
					return first[0] == 0 && second[0] == 0 && first[2] != second[2];
				case NavMeshPortalPlusZ:
					return first[2] == tileCells && second[2] == tileCells && first[0] != second[0];
				case NavMeshPortalPlusX:
					return first[0] == tileCells && second[0] == tileCells && first[2] != second[2];
				case NavMeshPortalMinusZ:
					return first[2] == 0 && second[2] == 0 && first[0] != second[0];
				default:
					return false;
			}
		}

		// Polygon `polygon`'s vertices, neighbours and area (ValidateTileShape passed).
		[[nodiscard]] static Status ValidatePolygon(const NavMeshAgent& agent, const NavMeshTile& tile, size_t polygon, size_t areaCostCount)
		{
			const size_t slots = tile.VerticesPerPolygon;
			const uint16_t* values = tile.Polygons.data() + polygon * 2 * slots;
			const size_t vertices = tile.GetVertexCount();
			size_t used = slots;
			for (size_t slot = 0; slot < slots; ++slot)
			{
				const uint16_t vertex = values[slot];
				if (vertex == NavMeshNullIndex)
				{
					if (slot < NavMeshMinVerticesPerPolygon)
						return MakeError(ErrorCode::Validation, "polygon {} has {} vertices; a polygon has at least {}", polygon, slot, NavMeshMinVerticesPerPolygon);
					if (used == slots)
						used = slot;
				}
				else if (used != slots)
				{
					return MakeError(ErrorCode::Validation, "polygon {}'s slot {} names vertex {} after an unused slot", polygon, slot, vertex);
				}
				else if (vertex >= vertices)
				{
					return MakeError(ErrorCode::Validation, "polygon {}'s vertex {} is {} of {}", polygon, slot, vertex, vertices);
				}
			}
			for (size_t slot = 0; slot < slots; ++slot)
			{
				const uint16_t neighbour = values[slots + slot];
				if (slot >= used)
				{
					if (neighbour != NavMeshNullIndex)
						return MakeError(ErrorCode::Validation, "polygon {}'s unused slot {} has the neighbour {}", polygon, slot, neighbour);
					continue;
				}
				if (neighbour == NavMeshNullIndex)
					continue;
				if ((neighbour & NavMeshPortalFlag) == 0)
				{
					if (neighbour >= tile.GetPolygonCount())
						return MakeError(ErrorCode::Validation, "polygon {}'s edge {} has the neighbour {} of {} polygons", polygon, slot, neighbour, tile.GetPolygonCount());
					continue;
				}
				// A portal: only in a gridded tile, on an edge along its side's border.
				const uint16_t side = static_cast<uint16_t>(neighbour & ~NavMeshPortalFlag);
				if (!agent.IsGridded() || !IsNavMeshPortal(neighbour))
				{
					return MakeError(ErrorCode::Validation, "polygon {}'s edge {} has the neighbour {:#06x}, neither a polygon nor a portal of a gridded tile", polygon, slot,
						neighbour);
				}
				if (!IsOnTileBorder(tile, values[slot], values[(slot + 1) % used], side, agent.TileCells))
				{
					return MakeError(ErrorCode::Validation, "polygon {}'s edge {} is a portal of side {} that does not run along that border of the tile", polygon, slot,
						side);
				}
			}
			const uint8_t area = tile.Areas[polygon];
			if (area != NavMeshWalkableArea && (area == 0 || area > areaCostCount))
			{
				return MakeError(ErrorCode::Validation, "polygon {}'s area is {}; an area is {} or one of the {} area costs (1 to {})", polygon, area,
					NavMeshWalkableArea, areaCostCount, areaCostCount);
			}
			return {};
		}

		// Polygon `polygon`'s detail mesh (ValidatePolygon passed); adds its extra detail vertices to `extraVertices`.
		[[nodiscard]] static Status ValidateDetailMesh(const NavMeshTile& tile, size_t polygon, size_t& extraVertices)
		{
			const uint32_t* detail = tile.DetailMeshes.data() + polygon * 4;
			const uint64_t vertexBase = detail[0];
			const uint64_t vertexCount = detail[1];
			const uint64_t triangleBase = detail[2];
			const uint64_t triangleCount = detail[3];
			const uint32_t own = GetNavMeshPolygonVertexCount(tile, polygon);
			if (vertexCount < own || vertexCount - own > MaxNavMeshDetailVerticesPerPolygon)
			{
				return MakeError(ErrorCode::Validation, "polygon {}'s detail mesh has {} vertices; it has the polygon's {} and at most {} more", polygon, vertexCount, own,
					MaxNavMeshDetailVerticesPerPolygon);
			}
			if (vertexBase + vertexCount > tile.DetailVertices.size() / 3)
			{
				return MakeError(ErrorCode::Validation, "polygon {}'s detail vertices {} to {} are outside the {} detail vertices", polygon, vertexBase,
					vertexBase + vertexCount, tile.DetailVertices.size() / 3);
			}
			if (triangleCount > MaxNavMeshDetailTrianglesPerPolygon || triangleBase + triangleCount > tile.DetailTriangles.size() / 4)
			{
				return MakeError(ErrorCode::Validation, "polygon {}'s detail triangles {} to {} are outside the {} detail triangles, or more than {}", polygon,
					triangleBase, triangleBase + triangleCount, tile.DetailTriangles.size() / 4, MaxNavMeshDetailTrianglesPerPolygon);
			}
			bool boundary = false;
			for (uint64_t triangle = triangleBase; triangle < triangleBase + triangleCount; ++triangle)
			{
				for (size_t corner = 0; corner < 3; ++corner)
				{
					const uint8_t index = tile.DetailTriangles[static_cast<size_t>(triangle) * 4 + corner];
					if (index >= vertexCount)
						return MakeError(ErrorCode::Validation, "polygon {}'s detail triangle {} names vertex {} of {}", polygon, triangle, index, vertexCount);
				}
				boundary = boundary || (tile.DetailTriangles[static_cast<size_t>(triangle) * 4 + 3] & NavMeshDetailBoundaryEdges) != 0;
			}
			if (!boundary)
				return MakeError(ErrorCode::Validation, "polygon {}'s detail mesh has no triangle with an edge on the polygon's boundary", polygon);
			extraVertices += static_cast<size_t>(vertexCount - own);
			if (extraVertices > MaxNavMeshExtraDetailVertices)
				return MakeError(ErrorCode::Validation, "the detail meshes have more than {} vertices beyond their polygons'", MaxNavMeshExtraDetailVertices);
			return {};
		}

		// Whether `point` lies in the half-open XZ box [minimum, maximum) (Detour's classifyOffMeshPoint).
		[[nodiscard]] static bool IsInsideXZ(const glm::vec3& point, const glm::vec2& minimum, const glm::vec2& maximum)
		{
			return point.x >= minimum.x && point.x < maximum.x && point.z >= minimum.y && point.z < maximum.y;
		}

		// The tile's links (ValidateTileShape passed); marks each named entry in `named` (one per entry of the mesh's table).
		[[nodiscard]] static Status ValidateTileLinks(const NavMeshData& mesh, const NavMeshAgent& agent, const NavMeshTile& tile, std::vector<uint8_t>& named)
		{
			if (tile.Links.empty())
				return {};
			if (!agent.IsGridded())
				return MakeError(ErrorCode::Validation, "it holds {} links; a version 1 mesh's tile holds none", tile.Links.size());
			if (tile.Links.size() > MaxNavMeshTileLinks)
				return MakeError(ErrorCode::Validation, "it holds {} links; a tile holds at most {}", tile.Links.size(), MaxNavMeshTileLinks);
			if (tile.GetVertexCount() + 2 * tile.Links.size() > NavMeshNullIndex)
			{
				return MakeError(ErrorCode::Validation, "its {} vertices and the two ends of each of its {} links pass {} vertex indices", tile.GetVertexCount(),
					tile.Links.size(), NavMeshNullIndex);
			}
			const NavTileBounds around = { .Min = GetNavTileBounds(int64_t{ tile.X } - 1, int64_t{ tile.Z } - 1, agent.CellSize).Min,
				.Max = GetNavTileBounds(int64_t{ tile.X } + 1, int64_t{ tile.Z } + 1, agent.CellSize).Max };
			const glm::vec2 tileMin(tile.BoundsMin.x, tile.BoundsMin.z);
			const glm::vec2 tileMax(tile.BoundsMax.x, tile.BoundsMax.z);
			for (size_t index = 0; index < tile.Links.size(); ++index)
			{
				const NavMeshTileLink& link = tile.Links[index];
				if (!IsFinite(link.Start) || !IsFinite(link.End) || glm::any(glm::greaterThan(glm::abs(link.Start), glm::vec3(MaxNavMeshCoordinate)))
					|| glm::any(glm::greaterThan(glm::abs(link.End), glm::vec3(MaxNavMeshCoordinate))))
				{
					return MakeError(ErrorCode::Validation, "link {}'s ends are not finite or reach beyond {} metres of the origin", index, MaxNavMeshCoordinate);
				}
				if (!IsInsideXZ(link.Start, tileMin, tileMax))
					return MakeError(ErrorCode::Validation, "link {} starts at ({}, {}), outside the tile", index, link.Start.x, link.Start.z);
				if (!IsInsideXZ(link.End, around.Min, around.Max))
					return MakeError(ErrorCode::Validation, "link {} ends at ({}, {}), beyond the tile's neighbours", index, link.End.x, link.End.z);
				if (!IsFiniteIn(link.Radius, MinNavLinkRadius, MaxNavLinkRadius))
					return MakeError(ErrorCode::Validation, "link {}'s radius is {}; a link's radius is in [{}, {}] metres", index, link.Radius, MinNavLinkRadius, MaxNavLinkRadius);
				if (link.Area != NavMeshWalkableArea && (link.Area == 0 || link.Area > mesh.AreaCosts.size()))
				{
					return MakeError(ErrorCode::Validation, "link {}'s area is {}; an area is {} or one of the {} area costs", index, link.Area, NavMeshWalkableArea,
						mesh.AreaCosts.size());
				}
				if (link.Link >= mesh.Links.size())
					return MakeError(ErrorCode::Validation, "link {} names entry {} of a link table of {}", index, link.Link, mesh.Links.size());
				if (link.Passage > mesh.Passages.size())
					return MakeError(ErrorCode::Validation, "link {}'s passage is {}; a passage is 0 or 1 + an entry of a passage table of {}", index, link.Passage, mesh.Passages.size());
				if (named[link.Link] != 0)
					return MakeError(ErrorCode::Validation, "link {} names entry {}, which another link of the agent type names", index, link.Link);
				named[link.Link] = 1;
			}
			return {};
		}

		// Tile `index` of `agent` (ValidateAgentSettings passed): its place on the grid, its shape, polygons, detail meshes and
		// links.
		[[nodiscard]] static Status ValidateTile(const NavMeshData& mesh, const NavMeshAgent& agent, size_t index, std::vector<uint8_t>& named)
		{
			const NavMeshTile& tile = agent.Tiles[index];
			if (agent.IsGridded())
			{
				if (index > 0)
				{
					const NavMeshTile& previous = agent.Tiles[index - 1];
					if (std::pair(tile.Z, tile.X) <= std::pair(previous.Z, previous.X))
						return MakeError(ErrorCode::Validation, "it follows tile ({}, {}); tiles are in grid order (Z, then X), each once", previous.X, previous.Z);
				}
				const NavTileBounds bounds = GetNavTileBounds(tile.X, tile.Z, agent.CellSize);
				if (glm::any(glm::greaterThan(glm::abs(bounds.Min), glm::vec2(MaxNavTileReach))) || glm::any(glm::greaterThan(glm::abs(bounds.Max), glm::vec2(MaxNavTileReach))))
					return MakeError(ErrorCode::Validation, "its grid bounds reach beyond {} metres of the origin", MaxNavTileReach);
				if (tile.BoundsMin.x != bounds.Min.x || tile.BoundsMin.z != bounds.Min.y || tile.BoundsMax.x != bounds.Max.x || tile.BoundsMax.z != bounds.Max.y)
				{
					return MakeError(ErrorCode::Validation, "its bounds along X and Z are [{}, {}] x [{}, {}], not its grid bounds [{}, {}] x [{}, {}]", tile.BoundsMin.x,
						tile.BoundsMax.x, tile.BoundsMin.z, tile.BoundsMax.z, bounds.Min.x, bounds.Max.x, bounds.Min.y, bounds.Max.y);
				}
			}
			else if (index > 0 || tile.X != 0 || tile.Z != 0)
			{
				return MakeError(ErrorCode::Validation, "a version 1 mesh's agent type holds one tile, at (0, 0)");
			}
			ENGINE_TRY(ValidateTileShape(agent, tile, false));
			size_t extraVertices = 0;
			for (size_t polygon = 0; polygon < tile.GetPolygonCount(); ++polygon)
			{
				ENGINE_TRY(ValidatePolygon(agent, tile, polygon, mesh.AreaCosts.size()));
				ENGINE_TRY(ValidateDetailMesh(tile, polygon, extraVertices));
			}
			// M73: none, or a passage (0 or 1 + an entry of the table) per polygon.
			if (!tile.PolygonPassages.empty() && tile.PolygonPassages.size() != tile.GetPolygonCount())
				return MakeError(ErrorCode::Validation, "it holds {} polygon passages for {} polygons; a tile holds none or one per polygon", tile.PolygonPassages.size(), tile.GetPolygonCount());
			for (size_t polygon = 0; polygon < tile.PolygonPassages.size(); ++polygon)
			{
				if (tile.PolygonPassages[polygon] > mesh.Passages.size())
				{
					return MakeError(ErrorCode::Validation, "polygon {}'s passage is {}; a passage is 0 or 1 + an entry of a passage table of {}", polygon,
						tile.PolygonPassages[polygon], mesh.Passages.size());
				}
			}
			return ValidateTileLinks(mesh, agent, tile, named);
		}

		// M73: the passage table, sorted by UUID without duplicates, each box finite and within MaxNavMeshCoordinate of the origin.
		[[nodiscard]] static Status ValidatePassages(const NavMeshData& mesh)
		{
			if (mesh.Passages.size() > MaxNavMeshPassages)
				return MakeError(ErrorCode::Validation, "the mesh has {} passages; a mesh has at most {}", mesh.Passages.size(), MaxNavMeshPassages);
			for (size_t index = 0; index < mesh.Passages.size(); ++index)
			{
				const NavMeshPassage& passage = mesh.Passages[index];
				if (index > 0 && passage.Entity.GetValue() <= mesh.Passages[index - 1].Entity.GetValue())
				{
					return MakeError(ErrorCode::Validation, "passage {} ({}) follows {}; the passage table is sorted by UUID, each entity once", index,
						passage.Entity.ToString(), mesh.Passages[index - 1].Entity.ToString());
				}
				bool inside = std::isfinite(passage.MinY) && std::isfinite(passage.MaxY) && std::abs(passage.MinY) <= MaxNavMeshCoordinate
					&& std::abs(passage.MaxY) <= MaxNavMeshCoordinate;
				for (const glm::vec2& corner : passage.Corners)
				{
					inside = inside && std::isfinite(corner.x) && std::isfinite(corner.y) && std::abs(corner.x) <= MaxNavMeshCoordinate
						&& std::abs(corner.y) <= MaxNavMeshCoordinate;
				}
				if (!inside)
					return MakeError(ErrorCode::Validation, "passage {}'s box is not finite or reaches beyond {} metres of the origin", index, MaxNavMeshCoordinate);
				if (passage.MinY > passage.MaxY)
					return MakeError(ErrorCode::Validation, "passage {}'s box spans {} to {} metres; its MinY is at most its MaxY", index, passage.MinY, passage.MaxY);
			}
			return {};
		}

		[[nodiscard]] static Status ValidateAgent(const NavMeshData& mesh, const NavMeshAgent& agent)
		{
			ENGINE_TRY(ValidateAgentSettings(agent));
			if (agent.Tiles.size() > MaxNavMeshAgentTiles)
				return MakeError(ErrorCode::Validation, "it holds {} tiles; an agent type holds at most {}", agent.Tiles.size(), MaxNavMeshAgentTiles);
			std::vector<uint8_t> named(mesh.Links.size(), 0);
			uint64_t largest = 0;
			for (size_t index = 0; index < agent.Tiles.size(); ++index)
			{
				const NavMeshTile& tile = agent.Tiles[index];
				ENGINE_TRY(WithContext(ValidateTile(mesh, agent, index, named), std::format("tile ({}, {})", tile.X, tile.Z)));
				largest = std::max<uint64_t>(largest, tile.GetPolygonCount() + tile.Links.size());
			}
			if (!agent.Tiles.empty())
			{
				const uint32_t tileBits = GetReferenceBits(agent.Tiles.size());
				const uint32_t polygonBits = GetReferenceBits(largest);
				if (tileBits + polygonBits > MaxNavReferenceBits)
				{
					return std::unexpected(Error(ErrorCode::Validation,
						std::format("its {} tiles take {} bits and its largest tile's {} polygons and links {} bits of Detour's polygon references, which hold {}",
							agent.Tiles.size(), tileBits, largest, polygonBits, MaxNavReferenceBits))
							.WithHint("raise the Navigation component's CellSize, so the mesh needs fewer tiles and polygons"));
				}
			}
			return {};
		}

		// One tile's fields and arrays after its grid place and bounds (both formats' polygon mesh layout).
		static void WritePolygonMesh(BinaryWriter& writer, const NavMeshTile& tile)
		{
			for (const glm::vec3& bound : { tile.BoundsMin, tile.BoundsMax })
			{
				for (glm::length_t axis = 0; axis < 3; ++axis)
					writer.WriteF32(bound[axis]);
			}
			writer.WriteU32(tile.VerticesPerPolygon);
			writer.WriteU32(static_cast<uint32_t>(tile.GetVertexCount()));
			for (const uint16_t value : tile.Vertices)
				writer.WriteU16(value);
			writer.WriteU32(static_cast<uint32_t>(tile.GetPolygonCount()));
			for (const uint16_t value : tile.Polygons)
				writer.WriteU16(value);
			for (const uint8_t area : tile.Areas)
				writer.WriteU8(area);
			for (const uint32_t value : tile.DetailMeshes)
				writer.WriteU32(value);
			writer.WriteU32(static_cast<uint32_t>(tile.DetailVertices.size() / 3));
			for (const float value : tile.DetailVertices)
				writer.WriteF32(value);
			writer.WriteU32(static_cast<uint32_t>(tile.DetailTriangles.size() / 4));
			for (const uint8_t value : tile.DetailTriangles)
				writer.WriteU8(value);
		}

		// The payload of a valid mesh (no assertion: the callers assert).
		[[nodiscard]] static Buffer WritePayload(BinaryWriter& writer, const NavMeshData& mesh)
		{
			writer.WriteU64(mesh.InputHash);
			writer.WriteU32(static_cast<uint32_t>(mesh.AreaCosts.size()));
			for (const float cost : mesh.AreaCosts)
				writer.WriteF32(cost);
			writer.WriteU32(static_cast<uint32_t>(mesh.Links.size()));
			for (const NavMeshLink& link : mesh.Links)
			{
				writer.WriteU64(link.Entity.GetValue());
				writer.WriteString(link.Kind);
			}
			writer.WriteU32(static_cast<uint32_t>(mesh.Passages.size()));
			for (const NavMeshPassage& passage : mesh.Passages)
			{
				writer.WriteU64(passage.Entity.GetValue());
				for (const glm::vec2& corner : passage.Corners)
				{
					writer.WriteF32(corner.x);
					writer.WriteF32(corner.y);
				}
				writer.WriteF32(passage.MinY);
				writer.WriteF32(passage.MaxY);
			}
			writer.WriteU32(static_cast<uint32_t>(mesh.Agents.size()));
			for (const NavMeshAgent& agent : mesh.Agents)
			{
				writer.WriteString(agent.Name);
				for (const float value : { agent.Radius, agent.Height, agent.MaxSlope, agent.MaxStep, agent.CellSize, agent.CellHeight })
					writer.WriteF32(value);
				writer.WriteU32(agent.TileCells);
				writer.WriteU32(static_cast<uint32_t>(agent.Tiles.size()));
				for (const NavMeshTile& tile : agent.Tiles)
				{
					writer.WriteI32(tile.X);
					writer.WriteI32(tile.Z);
					WritePolygonMesh(writer, tile);
					writer.WriteU32(static_cast<uint32_t>(tile.PolygonPassages.size()));
					for (const uint16_t passage : tile.PolygonPassages)
						writer.WriteU16(passage);
					writer.WriteU32(static_cast<uint32_t>(tile.Links.size()));
					for (const NavMeshTileLink& link : tile.Links)
					{
						for (const glm::vec3& end : { link.Start, link.End })
						{
							for (glm::length_t axis = 0; axis < 3; ++axis)
								writer.WriteF32(end[axis]);
						}
						writer.WriteF32(link.Radius);
						writer.WriteU8(link.Bidirectional ? 1 : 0);
						writer.WriteU8(link.Area);
						writer.WriteU32(link.Link);
						writer.WriteU16(link.Passage);
					}
				}
			}
			return writer.TakeBuffer();
		}

		// `count` elements of `elementBytes` each must fit in what is left of `reader` (checked before any allocation).
		[[nodiscard]] static Status CheckRemaining(const BinaryReader& reader, uint64_t count, uint64_t elementBytes, std::string_view what)
		{
			const uint64_t needed = count * elementBytes;
			if (needed > reader.GetRemaining())
				return MakeError(ErrorCode::Parse, "a navigation mesh payload's {} need {} bytes, {} are left", what, needed, reader.GetRemaining());
			return {};
		}

		[[nodiscard]] static Status CheckCount(uint64_t count, uint64_t limit, std::string_view what)
		{
			if (count > limit)
				return MakeError(ErrorCode::Parse, "a navigation mesh payload names {} {}; at most {} are allowed", count, what, limit);
			return {};
		}

		// A polygon mesh's bounds and arrays (WritePolygonMesh's layout).
		[[nodiscard]] static Status ReadPolygonMesh(BinaryReader& reader, NavMeshTile& tile)
		{
			for (glm::vec3* bound : { &tile.BoundsMin, &tile.BoundsMax })
			{
				for (glm::length_t axis = 0; axis < 3; ++axis)
				{
					ENGINE_TRY_ASSIGN((*bound)[axis], reader.ReadF32());
				}
			}
			ENGINE_TRY_ASSIGN(tile.VerticesPerPolygon, reader.ReadU32());
			ENGINE_TRY(CheckCount(tile.VerticesPerPolygon, NavMeshMaxVerticesPerPolygon, "vertex slots per polygon"));

			ENGINE_TRY_ASSIGN(const uint32_t vertices, reader.ReadU32());
			ENGINE_TRY(CheckCount(vertices, MaxNavMeshVertices, "vertices"));
			ENGINE_TRY(CheckRemaining(reader, vertices, 3 * sizeof(uint16_t), "vertices"));
			tile.Vertices.resize(static_cast<size_t>(vertices) * 3);
			for (uint16_t& value : tile.Vertices)
			{
				ENGINE_TRY_ASSIGN(value, reader.ReadU16());
			}

			ENGINE_TRY_ASSIGN(const uint32_t polygons, reader.ReadU32());
			ENGINE_TRY(CheckCount(polygons, MaxNavMeshPolygons, "polygons"));
			const uint64_t polygonBytes = 2 * uint64_t{ tile.VerticesPerPolygon } * sizeof(uint16_t) + sizeof(uint8_t) + 4 * sizeof(uint32_t);
			ENGINE_TRY(CheckRemaining(reader, polygons, polygonBytes, "polygons"));
			tile.Polygons.resize(static_cast<size_t>(polygons) * 2 * tile.VerticesPerPolygon);
			for (uint16_t& value : tile.Polygons)
			{
				ENGINE_TRY_ASSIGN(value, reader.ReadU16());
			}
			tile.Areas.resize(polygons);
			for (uint8_t& area : tile.Areas)
			{
				ENGINE_TRY_ASSIGN(area, reader.ReadU8());
			}
			tile.DetailMeshes.resize(static_cast<size_t>(polygons) * 4);
			for (uint32_t& value : tile.DetailMeshes)
			{
				ENGINE_TRY_ASSIGN(value, reader.ReadU32());
			}

			ENGINE_TRY_ASSIGN(const uint32_t detailVertices, reader.ReadU32());
			ENGINE_TRY(CheckCount(detailVertices, MaxNavMeshDetailVertices, "detail vertices"));
			ENGINE_TRY(CheckRemaining(reader, detailVertices, 3 * sizeof(float), "detail vertices"));
			tile.DetailVertices.resize(static_cast<size_t>(detailVertices) * 3);
			for (float& value : tile.DetailVertices)
			{
				ENGINE_TRY_ASSIGN(value, reader.ReadF32());
			}

			ENGINE_TRY_ASSIGN(const uint32_t detailTriangles, reader.ReadU32());
			ENGINE_TRY(CheckCount(detailTriangles, MaxNavMeshDetailTriangles, "detail triangles"));
			ENGINE_TRY(CheckRemaining(reader, detailTriangles, 4, "detail triangles"));
			tile.DetailTriangles.resize(static_cast<size_t>(detailTriangles) * 4);
			for (uint8_t& value : tile.DetailTriangles)
			{
				ENGINE_TRY_ASSIGN(value, reader.ReadU8());
			}
			return {};
		}

		// An agent's name and settings, the fields both formats begin it with.
		[[nodiscard]] static Status ReadAgentSettings(BinaryReader& reader, NavMeshAgent& agent)
		{
			ENGINE_TRY_ASSIGN(agent.Name, reader.ReadString());
			for (float* value : { &agent.Radius, &agent.Height, &agent.MaxSlope, &agent.MaxStep, &agent.CellSize, &agent.CellHeight })
			{
				ENGINE_TRY_ASSIGN(*value, reader.ReadF32());
			}
			return {};
		}

		// A gridded tile of a version 2 or 3 payload (`passages`: version 3's, with its polygon and link passages).
		[[nodiscard]] static Result<NavMeshTile> ReadTile(BinaryReader& reader, bool passages)
		{
			NavMeshTile tile;
			ENGINE_TRY_ASSIGN(tile.X, reader.ReadI32());
			ENGINE_TRY_ASSIGN(tile.Z, reader.ReadI32());
			ENGINE_TRY(ReadPolygonMesh(reader, tile));
			if (passages)
			{
				ENGINE_TRY_ASSIGN(const uint32_t polygonPassages, reader.ReadU32());
				ENGINE_TRY(CheckCount(polygonPassages, MaxNavMeshPolygons, "polygon passages"));
				ENGINE_TRY(CheckRemaining(reader, polygonPassages, sizeof(uint16_t), "polygon passages"));
				tile.PolygonPassages.resize(polygonPassages);
				for (uint16_t& passage : tile.PolygonPassages)
				{
					ENGINE_TRY_ASSIGN(passage, reader.ReadU16());
				}
			}
			ENGINE_TRY_ASSIGN(const uint32_t links, reader.ReadU32());
			ENGINE_TRY(CheckCount(links, MaxNavMeshTileLinks, "links of a tile"));
			ENGINE_TRY(CheckRemaining(reader, links, NavMeshTileLinkBytes + (passages ? NavMeshTileLinkPassageBytes : 0), "links of a tile"));
			tile.Links.resize(links);
			for (NavMeshTileLink& link : tile.Links)
			{
				for (glm::vec3* end : { &link.Start, &link.End })
				{
					for (glm::length_t axis = 0; axis < 3; ++axis)
					{
						ENGINE_TRY_ASSIGN((*end)[axis], reader.ReadF32());
					}
				}
				ENGINE_TRY_ASSIGN(link.Radius, reader.ReadF32());
				ENGINE_TRY_ASSIGN(const uint8_t bidirectional, reader.ReadU8());
				if (bidirectional > 1)
					return MakeError(ErrorCode::Parse, "a navigation mesh payload's link direction is {}; it is 0 (one way) or 1 (both)", bidirectional);
				link.Bidirectional = bidirectional == 1;
				ENGINE_TRY_ASSIGN(link.Area, reader.ReadU8());
				ENGINE_TRY_ASSIGN(link.Link, reader.ReadU32());
				if (passages)
				{
					ENGINE_TRY_ASSIGN(link.Passage, reader.ReadU16());
				}
			}
			return tile;
		}

		[[nodiscard]] static Result<NavMeshAgent> ReadAgent(BinaryReader& reader, bool passages)
		{
			NavMeshAgent agent;
			ENGINE_TRY(ReadAgentSettings(reader, agent));
			ENGINE_TRY_ASSIGN(agent.TileCells, reader.ReadU32());
			ENGINE_TRY_ASSIGN(const uint32_t tiles, reader.ReadU32());
			ENGINE_TRY(CheckCount(tiles, MaxNavMeshAgentTiles, "tiles of an agent type"));
			ENGINE_TRY(CheckRemaining(reader, tiles, MinNavMeshTileBytes + (passages ? NavMeshTilePassagesBytes : 0), "tiles"));
			agent.Tiles.reserve(tiles);
			for (uint32_t index = 0; index < tiles; ++index)
			{
				ENGINE_TRY_ASSIGN(NavMeshTile tile, WithContext(ReadTile(reader, passages), std::format("reading tile {}", index)));
				agent.Tiles.push_back(std::move(tile));
			}
			return agent;
		}

		// A version 1 agent (engine 0.9.0's layout: its settings, its bounds and one polygon mesh) as one ungridded tile at
		// (0, 0), checked by version 1's rules (its bounds and arrays, even without polygons), or none without polygons.
		[[nodiscard]] static Result<NavMeshAgent> ReadVersion1Agent(BinaryReader& reader)
		{
			NavMeshAgent agent;
			ENGINE_TRY(ReadAgentSettings(reader, agent));
			agent.TileCells = 0;
			NavMeshTile tile;
			ENGINE_TRY(ReadPolygonMesh(reader, tile));
			ENGINE_TRY(WithContext(ValidateAgentSettings(agent), std::format("agent '{}'", agent.Name)));
			ENGINE_TRY(WithContext(ValidateTileShape(agent, tile, true), std::format("agent '{}'", agent.Name)));
			if (tile.GetPolygonCount() > 0)
				agent.Tiles.push_back(std::move(tile));
			return agent;
		}

		// The payload of `version` (1, 2 or 3), then ValidateNavMeshData.
		[[nodiscard]] static Result<NavMeshData> ReadPayload(std::span<const std::byte> payload, uint32_t version)
		{
			BinaryReader reader(payload);
			NavMeshData mesh;
			ENGINE_TRY_ASSIGN(mesh.InputHash, reader.ReadU64());
			ENGINE_TRY_ASSIGN(const uint32_t areaCosts, reader.ReadU32());
			ENGINE_TRY(CheckCount(areaCosts, MaxNavMeshAreaCosts, "area costs"));
			mesh.AreaCosts.resize(areaCosts);
			for (float& cost : mesh.AreaCosts)
			{
				ENGINE_TRY_ASSIGN(cost, reader.ReadF32());
			}
			if (version != NavMeshSourceVersion1)
			{
				ENGINE_TRY_ASSIGN(const uint32_t links, reader.ReadU32());
				ENGINE_TRY(CheckCount(links, MaxNavMeshLinks, "links"));
				ENGINE_TRY(CheckRemaining(reader, links, MinNavMeshLinkBytes, "links"));
				mesh.Links.resize(links);
				for (NavMeshLink& link : mesh.Links)
				{
					ENGINE_TRY_ASSIGN(const uint64_t entity, reader.ReadU64());
					link.Entity = UUID(entity);
					ENGINE_TRY_ASSIGN(link.Kind, reader.ReadString());
				}
			}
			// M73: version 3's passage table.
			const bool passages = version != NavMeshSourceVersion1 && version != NavMeshSourceVersion2;
			if (passages)
			{
				ENGINE_TRY_ASSIGN(const uint32_t count, reader.ReadU32());
				ENGINE_TRY(CheckCount(count, MaxNavMeshPassages, "passages"));
				ENGINE_TRY(CheckRemaining(reader, count, NavMeshPassageBytes, "passages"));
				mesh.Passages.resize(count);
				for (NavMeshPassage& passage : mesh.Passages)
				{
					ENGINE_TRY_ASSIGN(const uint64_t entity, reader.ReadU64());
					passage.Entity = UUID(entity);
					for (glm::vec2& corner : passage.Corners)
					{
						ENGINE_TRY_ASSIGN(corner.x, reader.ReadF32());
						ENGINE_TRY_ASSIGN(corner.y, reader.ReadF32());
					}
					ENGINE_TRY_ASSIGN(passage.MinY, reader.ReadF32());
					ENGINE_TRY_ASSIGN(passage.MaxY, reader.ReadF32());
				}
			}
			ENGINE_TRY_ASSIGN(const uint32_t agents, reader.ReadU32());
			ENGINE_TRY(CheckCount(agents, MaxNavAgentTypes, "agent types"));
			mesh.Agents.reserve(agents);
			for (uint32_t index = 0; index < agents; ++index)
			{
				ENGINE_TRY_ASSIGN(NavMeshAgent agent,
					WithContext(version == NavMeshSourceVersion1 ? ReadVersion1Agent(reader) : ReadAgent(reader, passages), std::format("reading agent {}", index)));
				mesh.Agents.push_back(std::move(agent));
			}
			if (!reader.IsAtEnd())
				return MakeError(ErrorCode::Parse, "a navigation mesh payload has {} trailing bytes", reader.GetRemaining());
			ENGINE_TRY(ValidateNavMeshData(mesh));
			return mesh;
		}

	}

	size_t NavMeshAgent::GetPolygonCount() const
	{
		size_t polygons = 0;
		for (const NavMeshTile& tile : Tiles)
			polygons += tile.GetPolygonCount();
		return polygons;
	}

	double GetNavTileWidth(float cellSize)
	{
		return static_cast<double>(NavTileCells) * static_cast<double>(cellSize);
	}

	NavTileBounds GetNavTileBounds(int64_t x, int64_t z, float cellSize)
	{
		const double width = GetNavTileWidth(cellSize);
		return NavTileBounds{ .Min = glm::vec2(static_cast<float>(static_cast<double>(x) * width), static_cast<float>(static_cast<double>(z) * width)),
			.Max = glm::vec2(static_cast<float>(static_cast<double>(x + 1) * width), static_cast<float>(static_cast<double>(z + 1) * width)) };
	}

	int64_t FindNavTileCoordinate(float coordinate, float cellSize)
	{
		ENGINE_CORE_ASSERT(std::isfinite(coordinate) && std::abs(static_cast<double>(coordinate)) <= static_cast<double>(MaxNavTileReach),
			"FindNavTileCoordinate's coordinate {} is finite and within the grid's reach", coordinate);
		int64_t tile = static_cast<int64_t>(std::floor(static_cast<double>(coordinate) / GetNavTileWidth(cellSize)));
		// The bounds are rounded to float: the tile whose float bounds hold the coordinate, one either side of the quotient's.
		if (coordinate < GetNavTileBounds(tile, 0, cellSize).Min.x)
			--tile;
		else if (coordinate >= GetNavTileBounds(tile, 0, cellSize).Max.x)
			++tile;
		return tile;
	}

	Status ValidateNavMeshData(const NavMeshData& mesh)
	{
		if (mesh.Agents.empty() || mesh.Agents.size() > MaxNavAgentTypes)
			return MakeError(ErrorCode::Validation, "the mesh has {} agent types; a mesh has 1 to {}", mesh.Agents.size(), MaxNavAgentTypes);
		if (mesh.AreaCosts.size() > MaxNavMeshAreaCosts)
			return MakeError(ErrorCode::Validation, "the mesh has {} area costs; a mesh has at most {}", mesh.AreaCosts.size(), MaxNavMeshAreaCosts);
		for (size_t index = 0; index < mesh.AreaCosts.size(); ++index)
		{
			if (!Utils::IsFiniteIn(mesh.AreaCosts[index], 1.0f, MaxNavAreaCost))
				return MakeError(ErrorCode::Validation, "area {}'s cost is {}; a cost is in [1, {}]", index + 1, mesh.AreaCosts[index], MaxNavAreaCost);
		}
		if (mesh.Links.size() > MaxNavMeshLinks)
			return MakeError(ErrorCode::Validation, "the mesh has {} links; a mesh has at most {}", mesh.Links.size(), MaxNavMeshLinks);
		ENGINE_TRY(Utils::ValidatePassages(mesh));
		for (size_t index = 0; index < mesh.Links.size(); ++index)
		{
			const std::string& kind = mesh.Links[index].Kind;
			if (kind.empty() || kind.size() > MaxNavLinkKindLength)
				return MakeError(ErrorCode::Validation, "link {}'s Kind has {} bytes; a Kind has 1 to {}", index, kind.size(), MaxNavLinkKindLength);
		}
		std::set<std::string_view> names;
		for (size_t index = 0; index < mesh.Agents.size(); ++index)
		{
			const NavMeshAgent& agent = mesh.Agents[index];
			if (agent.Name.empty() || agent.Name.size() > MaxNavAgentNameLength)
				return MakeError(ErrorCode::Validation, "agent {}'s name has {} bytes; a name has 1 to {}", index, agent.Name.size(), MaxNavAgentNameLength);
			if (!names.insert(agent.Name).second)
				return MakeError(ErrorCode::Validation, "two agent types are named '{}'", agent.Name);
			ENGINE_TRY(WithContext(Utils::ValidateAgent(mesh, agent), std::format("agent '{}'", agent.Name)));
		}
		return {};
	}

	Buffer SerializeNavMeshPayload(const NavMeshData& mesh)
	{
		ENGINE_CORE_ASSERT(ValidateNavMeshData(mesh).has_value(), "Serializing an invalid navigation mesh");
		BinaryWriter writer;
		return Utils::WritePayload(writer, mesh);
	}

	Result<NavMeshData> DeserializeNavMeshPayload(std::span<const std::byte> payload)
	{
		return Utils::ReadPayload(payload, NavMeshData::FormatVersion);
	}

	Buffer WriteNavMeshSource(const NavMeshData& mesh)
	{
		ENGINE_CORE_ASSERT(ValidateNavMeshData(mesh).has_value(), "Writing the source of an invalid navigation mesh");
		BinaryWriter writer;
		for (const char character : NavMeshSourceMagic)
			writer.WriteU8(static_cast<uint8_t>(character));
		writer.WriteU32(NavMeshData::FormatVersion);
		return Utils::WritePayload(writer, mesh);
	}

	Result<NavMeshData> ReadNavMeshSource(std::span<const std::byte> source)
	{
		BinaryReader reader(source);
		for (const char expected : NavMeshSourceMagic)
		{
			const Result<uint8_t> character = reader.ReadU8();
			if (!character.has_value() || *character != static_cast<uint8_t>(expected))
				return MakeError(ErrorCode::Parse, "not a navigation mesh source: the file does not start with \"ENAV\"");
		}
		ENGINE_TRY_ASSIGN(const uint32_t version, reader.ReadU32());
		if (version < Utils::NavMeshSourceVersion1 || version > NavMeshData::FormatVersion)
		{
			return MakeError(ErrorCode::UnsupportedVersion, "navigation mesh source version {}; this build reads versions {} to {}", version, Utils::NavMeshSourceVersion1,
				NavMeshData::FormatVersion);
		}
		return Utils::ReadPayload(source.subspan(Utils::NavMeshSourceHeaderBytes), version);
	}

	Buffer CookNavMesh(const NavMeshData& mesh, uint32_t importerVersion)
	{
		const Buffer payload = SerializeNavMeshPayload(mesh);
		return WriteCookedArtifact(AssetType::NavMesh, NavMeshData::FormatVersion, importerVersion, payload);
	}

	Result<AssetRef<NavMeshData>> LoadCookedNavMesh(std::span<const std::byte> cooked)
	{
		ENGINE_TRY_ASSIGN(const CookedArtifactView artifact, ReadCookedArtifact(cooked, AssetType::NavMesh, NavMeshData::FormatVersion));
		ENGINE_TRY_ASSIGN(NavMeshData mesh, DeserializeNavMeshPayload(artifact.Payload));
		return AssetRef<NavMeshData>(CreateRef<NavMeshData>(std::move(mesh)));
	}

	glm::vec3 GetNavMeshVertexPosition(const NavMeshAgent& agent, const NavMeshTile& tile, size_t index)
	{
		ENGINE_CORE_ASSERT(index < tile.GetVertexCount(), "Vertex {} of a tile of {}", index, tile.GetVertexCount());
		const uint16_t* vertex = tile.Vertices.data() + index * 3;
		return tile.BoundsMin
			+ glm::vec3(static_cast<float>(vertex[0]) * agent.CellSize, static_cast<float>(vertex[1]) * agent.CellHeight,
				static_cast<float>(vertex[2]) * agent.CellSize);
	}

	uint32_t GetNavMeshPolygonVertexCount(const NavMeshTile& tile, size_t polygon)
	{
		ENGINE_CORE_ASSERT(polygon < tile.GetPolygonCount(), "Polygon {} of a tile of {}", polygon, tile.GetPolygonCount());
		const uint16_t* values = tile.Polygons.data() + polygon * 2 * tile.VerticesPerPolygon;
		uint32_t count = 0;
		while (count < tile.VerticesPerPolygon && values[count] != NavMeshNullIndex)
			++count;
		return count;
	}

}
