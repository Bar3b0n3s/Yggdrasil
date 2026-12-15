#include "EditorPCH.h"
#include "EditorCore/Navigation/NavMeshBuilder.h"

#include "Engine/Asset/NavMeshPassages.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Engine/Scene/NavigationBakeInput.h"

#include <Recast.h>
#include <RecastAlloc.h>
#include <RecastAssert.h>

static_assert(Engine::MaxNavBakeHeightCells == RC_SPAN_MAX_HEIGHT, "a bake's height in cells is Recast's span height limit");

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The navigation bake's builder (NavMeshBuilder.h; Docs/Decisions/0045-m30-navigation.md decision 7,
// Docs/Decisions/0070-m51-tiled-navigation.md decision 3C, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3C).

namespace Engine {

	// A tile's heightfield is its NavTileCells and a border of at most ceil(MaxNavAgentRadius / MinNavCellSize) + 3 cells on
	// each side, within the largest grid a bake voxelizes.
	static_assert(NavTileCells + 2 * (static_cast<int>(MaxNavAgentRadius / MinNavCellSize) + 1 + NavBakeTileBorderMarginCells) <= MaxNavBakeGridCells,
		"a tile's heightfield with its widest border stays within MaxNavBakeGridCells");

	// Process-level state (Architecture §3 rule 5): installed and removed by the ProcessContext's Navigation step on the main
	// thread; the counter is changed by every thread that allocates through Recast.
	static std::atomic<bool> s_AreNavMeshBuildHooksInstalled{ false };
	static std::atomic<size_t> s_LiveNavMeshBuildAllocations{ 0 };

	namespace Utils {

		// rcAllocFunc: the C runtime's heap, as Recast's default, counted.
		static void* AllocateForRecast(size_t size, rcAllocHint /*hint*/)
		{
			void* memory = std::malloc(size);
			if (memory != nullptr)
				s_LiveNavMeshBuildAllocations.fetch_add(1, std::memory_order_relaxed);
			return memory;
		}

		// rcFreeFunc: frees what AllocateForRecast returned (Recast never frees null, but a null pointer is ignored).
		static void FreeForRecast(void* memory)
		{
			if (memory == nullptr)
				return;
			s_LiveNavMeshBuildAllocations.fetch_sub(1, std::memory_order_relaxed);
			std::free(memory);
		}

		// A Recast context that keeps the error lines Recast logs (its progress lines and timers are not needed), so a failed
		// step's error quotes Recast's reason. One per tile job.
		class NavMeshBuildContext final : public rcContext
		{
		public:
			NavMeshBuildContext()
				: rcContext(true)
			{
				enableTimer(false);
			}

			[[nodiscard]] const std::string& GetErrors() const { return m_Errors; }
		protected:
			void doResetLog() override { m_Errors.clear(); }
			void doLog(const rcLogCategory category, const char* message, const int length) override
			{
				if (category != RC_LOG_ERROR || message == nullptr || length <= 0)
					return;
				if (!m_Errors.empty())
					m_Errors += "; ";
				m_Errors.append(message, static_cast<size_t>(length));
			}
		private:
			std::string m_Errors;
		};

		// Recast's working objects, each freed by its own function on every path.
		struct HeightfieldDeleter
		{
			void operator()(rcHeightfield* heightfield) const { rcFreeHeightField(heightfield); }
		};
		struct CompactHeightfieldDeleter
		{
			void operator()(rcCompactHeightfield* heightfield) const { rcFreeCompactHeightfield(heightfield); }
		};
		struct ContourSetDeleter
		{
			void operator()(rcContourSet* contours) const { rcFreeContourSet(contours); }
		};
		struct PolyMeshDeleter
		{
			void operator()(rcPolyMesh* mesh) const { rcFreePolyMesh(mesh); }
		};
		struct PolyMeshDetailDeleter
		{
			void operator()(rcPolyMeshDetail* mesh) const { rcFreePolyMeshDetail(mesh); }
		};

		// The input's geometry as Recast reads it, the area ids of its Cost modifiers', links' and (M73) passages' costs, and its
		// HeightBands boxes' two areas.
		struct BuildGeometry
		{
			std::vector<float> Vertices{}; // x, y, z per vertex
			std::vector<int> Triangles{};  // 3 per triangle
			std::vector<glm::vec3> Normals{};
			float BoundsMin[3] = { 0.0f, 0.0f, 0.0f };
			float BoundsMax[3] = { 0.0f, 0.0f, 0.0f };
			std::map<float, uint8_t> CostAreas{}; // a cost's area id (1 + its index among the sorted distinct costs)
			std::array<uint8_t, 2> BandAreas{};   // after the costs' areas, each costing 1 (when the input has HeightBands)
		};

		// What every tile job of one agent type reads: shared and immutable (Ref<const AgentBakeData>), so a job takes it by
		// value without copying the geometry.
		struct AgentBakeData
		{
			std::string Name{};
			float CellSize = 0.2f;
			float CellHeight = 0.1f;
			int WalkableHeight = 0;
			int WalkableClimb = 0;
			int WalkableRadius = 0;
			int Border = 0;
			int MinRegionCells = 0;
			Ref<const BuildGeometry> Geometry{}; // the input's, shared by every agent type
			std::vector<unsigned char> Areas{};  // per triangle: Recast's walkable area for this agent type, or its null area
			std::vector<NavBakeModifier> NotWalkable{};
			std::vector<NavBakeModifier> Bands{};  // HeightBands boxes (M51), canonical order
			std::vector<NavBakeModifier> Costly{}; // ascending cost, canonical order among equal costs
			std::map<float, uint8_t> CostAreas{};
			std::array<uint8_t, 2> BandAreas{}; // the bands' two areas, alternating (with Bands only)
			// M73: the mesh's passage table (sorted by UUID), per entry whether its box meets a HeightBands box (so it takes a
			// colour per band parity) and its final area (its cost's), and the lowest area id the costs and bands leave free.
			std::vector<NavMeshPassage> Passages{};
			std::vector<uint8_t> PassageBanded{};
			std::vector<uint8_t> PassageAreas{};
			uint8_t LowestFreeArea = 1;
		};

		// One tile's job: its grid place and the triangles that meet its bounds grown by the border, in input order.
		struct TileBakeJob
		{
			int64_t X = 0;
			int64_t Z = 0;
			std::vector<int> Triangles{};
		};

		// A failed Recast step: OutOfMemory when Recast logged running out of memory (every step logs each of its failed
		// allocations as "Out of memory"), Validation otherwise (the input's, such as too many vertices).
		[[nodiscard]] static Error MakeStepError(std::string_view step, std::string_view agent, const NavMeshBuildContext& context)
		{
			const std::string reason = context.GetErrors().empty() ? std::string("Recast gave no reason") : context.GetErrors();
			const ErrorCode code = reason.find("Out of memory") != std::string::npos ? ErrorCode::OutOfMemory : ErrorCode::Validation;
			return Error(code, std::format("baking the agent type '{}': Recast's {} failed: {}", agent, step, reason));
		}

		[[nodiscard]] static Error MakeAllocationError(std::string_view what, std::string_view agent)
		{
			return Error(ErrorCode::OutOfMemory, std::format("baking the agent type '{}': Recast could not allocate its {}", agent, what));
		}

		// The marked box of `modifier` as rcMarkConvexPolyArea reads it: its four corners at its bottom.
		static void MarkModifier(rcContext& context, const NavBakeModifier& modifier, unsigned char area, rcCompactHeightfield& heightfield)
		{
			float corners[12] = {};
			for (size_t corner = 0; corner < modifier.Corners.size(); ++corner)
			{
				corners[corner * 3 + 0] = modifier.Corners[corner].x;
				corners[corner * 3 + 1] = modifier.MinY;
				corners[corner * 3 + 2] = modifier.Corners[corner].y;
			}
			rcMarkConvexPolyArea(&context, corners, 4, modifier.MinY, modifier.MaxY, area, heightfield);
		}

		// Calls `mark(span)` for each walkable span of `heightfield` that rcMarkConvexPolyArea would mark for the box of
		// `corners` from `boxMinY` to `boxMaxY`: the columns whose centre lies inside it (the crossing rule, IsInsideNavBox) and
		// the spans whose floor cell lies in its vertical range, null spans left out (M51's HeightBands; M73's passages).
		template<typename Mark>
		static void ForEachBoxSpan(const std::array<glm::vec2, 4>& corners, float boxMinY, float boxMaxY, rcCompactHeightfield& heightfield, Mark&& mark)
		{
			glm::vec2 low = corners[0];
			glm::vec2 high = corners[0];
			for (const glm::vec2& corner : corners)
			{
				low = glm::min(low, corner);
				high = glm::max(high, corner);
			}
			int minX = static_cast<int>((low.x - heightfield.bmin[0]) / heightfield.cs);
			const int minY = static_cast<int>((boxMinY - heightfield.bmin[1]) / heightfield.ch);
			int minZ = static_cast<int>((low.y - heightfield.bmin[2]) / heightfield.cs);
			int maxX = static_cast<int>((high.x - heightfield.bmin[0]) / heightfield.cs);
			const int maxY = static_cast<int>((boxMaxY - heightfield.bmin[1]) / heightfield.ch);
			int maxZ = static_cast<int>((high.y - heightfield.bmin[2]) / heightfield.cs);
			if (maxX < 0 || minX >= heightfield.width || maxZ < 0 || minZ >= heightfield.height)
				return;
			minX = std::max(minX, 0);
			maxX = std::min(maxX, heightfield.width - 1);
			minZ = std::max(minZ, 0);
			maxZ = std::min(maxZ, heightfield.height - 1);
			for (int z = minZ; z <= maxZ; ++z)
			{
				for (int x = minX; x <= maxX; ++x)
				{
					const rcCompactCell& cell = heightfield.cells[x + z * heightfield.width];
					const float centerX = heightfield.bmin[0] + (static_cast<float>(x) + 0.5f) * heightfield.cs;
					const float centerZ = heightfield.bmin[2] + (static_cast<float>(z) + 0.5f) * heightfield.cs;
					for (unsigned int span = cell.index; span < cell.index + cell.count; ++span)
					{
						const rcCompactSpan& compact = heightfield.spans[span];
						if (heightfield.areas[span] == RC_NULL_AREA || static_cast<int>(compact.y) < minY || static_cast<int>(compact.y) > maxY)
							continue;
						if (!IsInsideNavBox(corners, glm::vec2(centerX, centerZ)))
							continue;
						mark(span);
					}
				}
			}
		}

		// M51 (decision 3E): a HeightBands box's walkable spans, after the erosion and before the Cost boxes, in bands of
		// NavHeightBandStep metres of world height (anchored at 0), alternating `areas`: the columns and the vertical range
		// rcMarkConvexPolyArea would mark, each span's band from its floor's world height.
		static void MarkHeightBands(const NavBakeModifier& modifier, const std::array<uint8_t, 2>& areas, rcCompactHeightfield& heightfield)
		{
			ForEachBoxSpan(modifier.Corners, modifier.MinY, modifier.MaxY, heightfield, [&areas, &heightfield](unsigned int span)
			{
				const double floor = static_cast<double>(heightfield.bmin[1]) + static_cast<double>(heightfield.spans[span].y) * static_cast<double>(heightfield.ch);
				const int64_t band = static_cast<int64_t>(std::floor(floor / static_cast<double>(NavHeightBandStep)));
				heightfield.areas[span] = areas[static_cast<size_t>(band & 1)];
			});
		}

		// M73 (decision 3C): a passage's walkable spans, after the Cost boxes, in its colour (Asset/NavMeshPassages.h): the
		// columns and the vertical range rcMarkConvexPolyArea would mark, a span of a HeightBands box's odd band (`bandAreas[1]`)
		// in its Odd colour, every other in its Even one, so its polygons keep their bands. NotWalkable's null spans are never
		// marked, so NotWalkable wins over a passage, and a passage over a Cost box and the bands.
		static void MarkPassage(const NavMeshPassage& passage, NavPassageColour colour, const std::array<uint8_t, 2>& bandAreas, bool bands,
			rcCompactHeightfield& heightfield)
		{
			ForEachBoxSpan(passage.Corners, passage.MinY, passage.MaxY, heightfield, [colour, &bandAreas, bands, &heightfield](unsigned int span)
			{
				heightfield.areas[span] = bands && heightfield.areas[span] == bandAreas[1] ? colour.Odd : colour.Even;
			});
		}

		// One tile of one agent type (the file comment's steps 2 to 4 over the tile and its border): a tile without polygons
		// when nothing walkable is left in it.
		[[nodiscard]] static Result<NavMeshTile> BuildTile(const AgentBakeData& data, const TileBakeJob& job)
		{
			NavMeshTile tile;
			tile.X = static_cast<int32_t>(job.X);
			tile.Z = static_cast<int32_t>(job.Z);
			const NavTileBounds bounds = GetNavTileBounds(job.X, job.Z, data.CellSize);

			// The triangles meeting the tile, their areas, and their heights on the world's CellHeight lattice (anchored at 0), so
			// a tile's height cells follow only its own geometry: the same tile bakes the same bytes beside any other geometry.
			std::vector<int> triangles;
			std::vector<unsigned char> areas;
			triangles.reserve(job.Triangles.size() * 3);
			areas.reserve(job.Triangles.size());
			float lowest = FLT_MAX;
			float highest = -FLT_MAX;
			for (const int triangle : job.Triangles)
			{
				for (int corner = 0; corner < 3; ++corner)
				{
					const int vertex = data.Geometry->Triangles[static_cast<size_t>(triangle) * 3 + static_cast<size_t>(corner)];
					triangles.push_back(vertex);
					const float y = data.Geometry->Vertices[static_cast<size_t>(vertex) * 3 + 1];
					lowest = std::min(lowest, y);
					highest = std::max(highest, y);
				}
				areas.push_back(data.Areas[static_cast<size_t>(triangle)]);
			}
			const double cellHeight = data.CellHeight;
			const double bottomCell = std::floor(static_cast<double>(lowest) / cellHeight);
			const double heightCells = std::max(std::ceil(static_cast<double>(highest) / cellHeight) - bottomCell, 1.0);
			const double width = GetNavTileWidth(data.CellSize);
			const double border = static_cast<double>(data.Border) * static_cast<double>(data.CellSize);
			const float heightfieldMin[3] = { static_cast<float>(static_cast<double>(job.X) * width - border), static_cast<float>(bottomCell * cellHeight),
				static_cast<float>(static_cast<double>(job.Z) * width - border) };
			const float heightfieldMax[3] = { static_cast<float>(static_cast<double>(job.X + 1) * width + border),
				static_cast<float>((bottomCell + heightCells) * cellHeight), static_cast<float>(static_cast<double>(job.Z + 1) * width + border) };
			const int columns = static_cast<int>(NavTileCells) + 2 * data.Border;

			NavMeshBuildContext context;
			const std::unique_ptr<rcHeightfield, HeightfieldDeleter> solid(rcAllocHeightfield());
			if (solid == nullptr)
				return std::unexpected(MakeAllocationError("heightfield", data.Name));
			// rcCreateHeightfield fails only when it cannot allocate the columns.
			if (!rcCreateHeightfield(&context, *solid, columns, columns, heightfieldMin, heightfieldMax, data.CellSize, data.CellHeight))
				return std::unexpected(MakeAllocationError("heightfield's columns", data.Name));
			if (!rcRasterizeTriangles(&context, data.Geometry->Vertices.data(), static_cast<int>(data.Geometry->Vertices.size() / 3), triangles.data(), areas.data(),
					static_cast<int>(areas.size()), *solid, data.WalkableClimb))
			{
				return std::unexpected(MakeStepError("rcRasterizeTriangles", data.Name, context));
			}
			rcFilterLowHangingWalkableObstacles(&context, data.WalkableClimb, *solid);
			rcFilterLedgeSpans(&context, data.WalkableHeight, data.WalkableClimb, *solid);
			rcFilterWalkableLowHeightSpans(&context, data.WalkableHeight, *solid);
			const std::unique_ptr<rcCompactHeightfield, CompactHeightfieldDeleter> compact(rcAllocCompactHeightfield());
			if (compact == nullptr)
				return std::unexpected(MakeAllocationError("compact heightfield", data.Name));
			if (!rcBuildCompactHeightfield(&context, data.WalkableHeight, data.WalkableClimb, *solid, *compact))
				return std::unexpected(MakeStepError("rcBuildCompactHeightfield", data.Name, context));

			// 3. The modifiers: holes before the erosion, costs after it, the highest cost last.
			for (const NavBakeModifier& modifier : data.NotWalkable)
				MarkModifier(context, modifier, RC_NULL_AREA, *compact);
			if (!rcErodeWalkableArea(&context, data.WalkableRadius, *compact))
				return std::unexpected(MakeStepError("rcErodeWalkableArea", data.Name, context));
			for (const NavBakeModifier& modifier : data.Bands)
				MarkHeightBands(modifier, data.BandAreas, *compact);
			for (const NavBakeModifier& modifier : data.Costly)
				MarkModifier(context, modifier, data.CostAreas.at(modifier.Cost), *compact);
			// M73: the passages last, each in its colour, touching passages in different ones.
			std::vector<NavPassageColour> colours;
			if (!data.Passages.empty())
			{
				const NavPassageColourRequest request{ .Min = glm::vec2(heightfieldMin[0], heightfieldMin[2]),
					.Max = glm::vec2(heightfieldMax[0], heightfieldMax[2]),
					.CellSize = data.CellSize,
					.LowestFreeArea = data.LowestFreeArea };
				Result<std::vector<NavPassageColour>> coloured = ColourNavPassages(request, data.Passages, data.PassageBanded);
				if (!coloured.has_value())
				{
					return std::unexpected(Error(coloured.error())
							.WithContext(std::format("baking tile ({}, {}) of the agent type '{}'", job.X, job.Z, data.Name))
							.WithHint("give the scene's NavModifiers, NavLinks and NavPassages fewer distinct costs, or move touching passages apart"));
				}
				colours = std::move(*coloured);
				for (size_t index = 0; index < colours.size(); ++index)
				{
					if (colours[index].IsColoured())
						MarkPassage(data.Passages[index], colours[index], data.BandAreas, !data.Bands.empty(), *compact);
				}
			}

			// 4. The regions (the border's spans are left out of them and only shape the tile's own), contours (which remove the
			// border), polygons (whose edges on the tile's border that continue into it are portals) and detail mesh.
			if (!rcBuildDistanceField(&context, *compact))
				return std::unexpected(MakeStepError("rcBuildDistanceField", data.Name, context));
			if (!rcBuildRegions(&context, *compact, data.Border, data.MinRegionCells, NavBakeMergeRegionCells))
				return std::unexpected(MakeStepError("rcBuildRegions", data.Name, context));
			const std::unique_ptr<rcContourSet, ContourSetDeleter> contours(rcAllocContourSet());
			if (contours == nullptr)
				return std::unexpected(MakeAllocationError("contour set", data.Name));
			if (!rcBuildContours(&context, *compact, NavBakeMaxEdgeError, static_cast<int>(NavBakeMaxEdgeLength / data.CellSize), *contours))
				return std::unexpected(MakeStepError("rcBuildContours", data.Name, context));
			const std::unique_ptr<rcPolyMesh, PolyMeshDeleter> polygons(rcAllocPolyMesh());
			if (polygons == nullptr)
				return std::unexpected(MakeAllocationError("polygon mesh", data.Name));
			if (!rcBuildPolyMesh(&context, *contours, static_cast<int>(NavMeshMaxVerticesPerPolygon), *polygons))
				return std::unexpected(MakeStepError("rcBuildPolyMesh", data.Name, context));
			if (polygons->npolys == 0)
				return tile;
			const std::unique_ptr<rcPolyMeshDetail, PolyMeshDetailDeleter> detail(rcAllocPolyMeshDetail());
			if (detail == nullptr)
				return std::unexpected(MakeAllocationError("detail mesh", data.Name));
			if (!rcBuildPolyMeshDetail(&context, *polygons, *compact, data.CellSize * NavBakeDetailSampleCells, data.CellHeight * NavBakeDetailMaxErrorCells, *detail))
				return std::unexpected(MakeStepError("rcBuildPolyMeshDetail", data.Name, context));

			// The tile's grid bounds along X and Z, exactly (Recast's own are the heightfield's less its border, rounded on the
			// way), and its polygons' heights along Y.
			const rcPolyMesh& mesh = *polygons;
			tile.BoundsMin = glm::vec3(bounds.Min.x, mesh.bmin[1], bounds.Min.y);
			tile.BoundsMax = glm::vec3(bounds.Max.x, mesh.bmax[1], bounds.Max.y);
			tile.VerticesPerPolygon = static_cast<uint32_t>(mesh.nvp);
			tile.Vertices.assign(mesh.verts, mesh.verts + static_cast<size_t>(mesh.nverts) * 3);
			tile.Polygons.assign(mesh.polys, mesh.polys + static_cast<size_t>(mesh.npolys) * 2 * static_cast<size_t>(mesh.nvp));
			tile.Areas.assign(mesh.areas, mesh.areas + mesh.npolys);
			// M73: each coloured polygon to its passage (the centroid rule), its final area its passage's cost's.
			if (!colours.empty())
			{
				std::vector<glm::vec2> centroids(static_cast<size_t>(mesh.npolys), glm::vec2(0.0f));
				for (int polygon = 0; polygon < mesh.npolys; ++polygon)
				{
					const uint32_t count = GetNavMeshPolygonVertexCount(tile, static_cast<size_t>(polygon));
					glm::vec2 sum(0.0f);
					for (uint32_t slot = 0; slot < count; ++slot)
					{
						const size_t vertex = tile.Polygons[static_cast<size_t>(polygon) * 2 * tile.VerticesPerPolygon + slot];
						const glm::vec3 position = tile.BoundsMin
							+ glm::vec3(static_cast<float>(tile.Vertices[vertex * 3]) * data.CellSize, 0.0f, static_cast<float>(tile.Vertices[vertex * 3 + 2]) * data.CellSize);
						sum += glm::vec2(position.x, position.z);
					}
					centroids[static_cast<size_t>(polygon)] = sum / static_cast<float>(count);
				}
				NavPassageAssignment assignment = AssignNavPassagePolygons(tile.Areas, centroids, colours, data.Passages, data.PassageAreas);
				tile.Areas = std::move(assignment.Areas);
				const bool held = std::any_of(assignment.Passages.begin(), assignment.Passages.end(), [](uint16_t passage)
				{
					return passage != 0;
				});
				if (held)
					tile.PolygonPassages = std::move(assignment.Passages);
			}
			const rcPolyMeshDetail& details = *detail;
			tile.DetailMeshes.assign(details.meshes, details.meshes + static_cast<size_t>(details.nmeshes) * 4);
			tile.DetailVertices.assign(details.verts, details.verts + static_cast<size_t>(details.nverts) * 3);
			tile.DetailTriangles.assign(details.tris, details.tris + static_cast<size_t>(details.ntris) * 4);
			return tile;
		}

		// Every coordinate Recast reads is finite: the bake input refuses a placement that is not, naming its entity, and an
		// input built otherwise is refused here.
		[[nodiscard]] static Status CheckFinite(const NavigationBakeInput& input)
		{
			for (size_t vertex = 0; vertex < input.Vertices.size(); ++vertex)
			{
				const glm::vec3& position = input.Vertices[vertex];
				if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
					return MakeError(ErrorCode::Validation, "the bake input's vertex {} is not finite ({}, {}, {})", vertex, position.x, position.y, position.z);
			}
			for (const NavBakeModifier& modifier : input.Modifiers)
			{
				// A NotWalkable box's Cost is never read.
				bool finite = (modifier.Kind != NavModifierKind::Cost || std::isfinite(modifier.Cost)) && std::isfinite(modifier.MinY) && std::isfinite(modifier.MaxY);
				for (const glm::vec2& corner : modifier.Corners)
					finite = finite && std::isfinite(corner.x) && std::isfinite(corner.y);
				if (!finite)
					return MakeError(ErrorCode::Validation, "the NavModifier of {} has a box or a cost that is not finite", modifier.Entity.ToString());
			}
			for (const NavBakePassage& passage : input.Passages)
			{
				bool finite = std::isfinite(passage.Cost) && std::isfinite(passage.MinY) && std::isfinite(passage.MaxY);
				for (const glm::vec2& corner : passage.Corners)
					finite = finite && std::isfinite(corner.x) && std::isfinite(corner.y);
				if (!finite)
					return MakeError(ErrorCode::Validation, "the NavPassage of {} has a box or a cost that is not finite", passage.Entity.ToString());
			}
			for (const NavBakeLink& link : input.Links)
			{
				const bool finite = std::isfinite(link.Start.x) && std::isfinite(link.Start.y) && std::isfinite(link.Start.z) && std::isfinite(link.End.x)
					&& std::isfinite(link.End.y) && std::isfinite(link.End.z) && std::isfinite(link.Radius) && std::isfinite(link.Cost);
				if (!finite)
					return MakeError(ErrorCode::Validation, "the NavLink of {} has an end, a radius or a cost that is not finite", link.Entity.ToString());
				// Measured in double before a tile coordinate is computed (FindNavTileCoordinate's int64 conversion).
				const auto inReach = [](float value)
				{
					return std::abs(static_cast<double>(value)) <= static_cast<double>(MaxNavTileReach);
				};
				if (!inReach(link.Start.x) || !inReach(link.Start.z) || !inReach(link.End.x) || !inReach(link.End.z))
				{
					return std::unexpected(
						Error(ErrorCode::Validation,
							std::format("the NavLink of {} lies beyond {} metres of the origin along X or Z, past the navigation grid's reach", link.Entity.ToString(), MaxNavTileReach))
							.WithHint("move the NavLink and its End to the walkable geometry within 16,384 m of the origin"));
				}
			}
			return {};
		}

		// The input's height in cells, measured in double first: Recast computes every span's height by converting floats to
		// int without a range check, so a tall input is refused before it reaches the rasterizer.
		[[nodiscard]] static Status CheckHeight(const BuildGeometry& geometry, const NavigationComponent& settings)
		{
			const double layers = (static_cast<double>(geometry.BoundsMax[1]) - geometry.BoundsMin[1]) / settings.CellHeight;
			if (layers > MaxNavBakeHeightCells)
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the scene's static colliders span {:.0f} cells of {} metres from bottom to top; a bake voxelizes at most {}", std::ceil(layers),
						settings.CellHeight, MaxNavBakeHeightCells))
						.WithHint("raise the Navigation component's CellHeight, or leave high or deep geometry out of its Layers"));
			}
			return {};
		}

		// The tiles an agent type's bake covers: the input's bounds grown by its border, on the grid (first and last tile along
		// X and Z, inclusive).
		struct TileRange
		{
			int64_t MinX = 0;
			int64_t MinZ = 0;
			int64_t MaxX = 0;
			int64_t MaxZ = 0;
		};

		[[nodiscard]] static TileRange GetTileRange(float minX, float minZ, float maxX, float maxZ, double border, float cellSize)
		{
			return TileRange{ .MinX = FindNavTileCoordinate(static_cast<float>(static_cast<double>(minX) - border), cellSize),
				.MinZ = FindNavTileCoordinate(static_cast<float>(static_cast<double>(minZ) - border), cellSize),
				.MaxX = FindNavTileCoordinate(static_cast<float>(static_cast<double>(maxX) + border), cellSize),
				.MaxZ = FindNavTileCoordinate(static_cast<float>(static_cast<double>(maxZ) + border), cellSize) };
		}

		// The grid's limits (M51 decision 3C), measured before a tile is built: the tiles the input's bounds grown by the
		// agent type's border meet lie within MaxNavTileReach of the origin, and there are at most MaxNavBakeTiles of them.
		[[nodiscard]] static Status CheckTileGrid(const BuildGeometry& geometry, const AgentBakeData& data)
		{
			const double border = static_cast<double>(data.Border) * static_cast<double>(data.CellSize);
			// Measured in double first: a far input's tile coordinates would overflow FindNavTileCoordinate's float.
			for (const int axis : { 0, 2 })
			{
				const double low = static_cast<double>(geometry.BoundsMin[axis]) - border;
				const double high = static_cast<double>(geometry.BoundsMax[axis]) + border;
				if (low < -static_cast<double>(MaxNavTileReach) || high > static_cast<double>(MaxNavTileReach))
				{
					return std::unexpected(Error(ErrorCode::Validation,
						std::format("the scene's static colliders, with the border of the agent type '{}', reach from {} to {} metres along {}; a navigation mesh's "
									"tiles lie within {} metres of the origin",
							data.Name, low, high, axis == 0 ? 'X' : 'Z', MaxNavTileReach))
							.WithHint("keep the walkable geometry within 16,384 m of the origin, or leave far geometry out of the Navigation component's Layers"));
				}
			}
			const TileRange range = GetTileRange(geometry.BoundsMin[0], geometry.BoundsMin[2], geometry.BoundsMax[0], geometry.BoundsMax[2], border, data.CellSize);
			const NavTileBounds first = GetNavTileBounds(range.MinX, range.MinZ, data.CellSize);
			const NavTileBounds last = GetNavTileBounds(range.MaxX, range.MaxZ, data.CellSize);
			if (first.Min.x < -MaxNavTileReach || first.Min.y < -MaxNavTileReach || last.Max.x > MaxNavTileReach || last.Max.y > MaxNavTileReach)
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the scene's static colliders, with the border of the agent type '{}', meet tiles that reach past {} metres of the origin", data.Name,
						MaxNavTileReach))
						.WithHint("keep the walkable geometry within 16,384 m of the origin, or leave far geometry out of the Navigation component's Layers"));
			}
			const uint64_t columns = static_cast<uint64_t>(range.MaxX - range.MinX + 1);
			const uint64_t rows = static_cast<uint64_t>(range.MaxZ - range.MinZ + 1);
			if (columns * rows > MaxNavBakeTiles)
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the scene's static colliders span {} x {} tiles of {} metres; a bake covers at most {} tiles", columns, rows,
						GetNavTileWidth(data.CellSize), MaxNavBakeTiles))
						.WithHint("raise the Navigation component's CellSize, or leave far geometry out of its Layers"));
			}
			return {};
		}

		// Recast marks a modifier's box (rcMarkConvexPolyArea) by converting its corners and its vertical extent to int cells
		// from the heightfield's minimum without a range check, as the bake's own marking of HeightBands and (M73) passages does:
		// a modifier or passage more than MaxNavBakeModifierReachCells cells from the input's bounds (which hold every tile's
		// heightfield but for its border and its height lattice) is refused, naming its entity.
		[[nodiscard]] static Status CheckModifierReach(const NavigationBakeInput& input, const BuildGeometry& geometry)
		{
			const auto inReach = [](double value, float origin, float cell)
			{
				return std::abs((value - origin) / cell) <= MaxNavBakeModifierReachCells;
			};
			const NavigationComponent& settings = input.Settings;
			for (const NavBakeModifier& modifier : input.Modifiers)
			{
				bool reached = inReach(modifier.MinY, geometry.BoundsMin[1], settings.CellHeight) && inReach(modifier.MaxY, geometry.BoundsMin[1], settings.CellHeight);
				for (const glm::vec2& corner : modifier.Corners)
				{
					reached = reached && inReach(corner.x, geometry.BoundsMin[0], settings.CellSize) && inReach(corner.y, geometry.BoundsMin[2], settings.CellSize);
				}
				if (!reached)
				{
					return std::unexpected(Error(ErrorCode::Validation,
						std::format("the NavModifier of {} reaches more than {} cells from the scene's static colliders, beyond the bake's grid", modifier.Entity.ToString(),
							MaxNavBakeModifierReachCells))
							.WithHint("move the NavModifier to the walkable geometry it changes, or shrink it"));
				}
			}
			for (const NavBakePassage& passage : input.Passages)
			{
				bool reached = inReach(passage.MinY, geometry.BoundsMin[1], settings.CellHeight) && inReach(passage.MaxY, geometry.BoundsMin[1], settings.CellHeight);
				for (const glm::vec2& corner : passage.Corners)
					reached = reached && inReach(corner.x, geometry.BoundsMin[0], settings.CellSize) && inReach(corner.y, geometry.BoundsMin[2], settings.CellSize);
				if (!reached)
				{
					return std::unexpected(Error(ErrorCode::Validation,
						std::format("the NavPassage of {} reaches more than {} cells from the scene's static colliders, beyond the bake's grid", passage.Entity.ToString(),
							MaxNavBakeModifierReachCells))
							.WithHint("move the NavPassage to the doorway it marks, or shrink it"));
				}
			}
			return {};
		}

		// M73: the mesh's passage table (the input's passages sorted by UUID), and what every agent type's tiles read of it.
		struct PassageBakeData
		{
			std::vector<NavMeshPassage> Table{};
			std::vector<uint8_t> Banded{}; // per entry: its box meets a HeightBands box (the XZ quads and the vertical spans)
			std::vector<uint8_t> Areas{};  // per entry: its final area (NavMeshWalkableArea at cost 1, else its cost's)
			uint8_t LowestFreeArea = 1;    // the mesh's area costs + 1
		};

		[[nodiscard]] static PassageBakeData MakePassageBakeData(const NavigationBakeInput& input, const BuildGeometry& geometry, size_t areaCosts)
		{
			std::vector<const NavBakePassage*> sorted;
			for (const NavBakePassage& passage : input.Passages)
				sorted.push_back(&passage);
			std::sort(sorted.begin(), sorted.end(), [](const NavBakePassage* a, const NavBakePassage* b)
			{
				return a->Entity.GetValue() < b->Entity.GetValue();
			});
			PassageBakeData data;
			data.LowestFreeArea = static_cast<uint8_t>(areaCosts + 1);
			for (const NavBakePassage* passage : sorted)
			{
				data.Table.push_back(NavMeshPassage{ .Entity = passage->Entity, .Corners = passage->Corners, .MinY = passage->MinY, .MaxY = passage->MaxY });
				bool banded = false;
				for (const NavBakeModifier& modifier : input.Modifiers)
				{
					banded = banded
						|| (modifier.Kind == NavModifierKind::HeightBands && passage->MinY <= modifier.MaxY && modifier.MinY <= passage->MaxY
							&& DoNavBoxesOverlap(passage->Corners, modifier.Corners));
				}
				data.Banded.push_back(banded ? 1 : 0);
				data.Areas.push_back(passage->Cost == 1.0f ? NavMeshWalkableArea : geometry.CostAreas.at(passage->Cost));
			}
			return data;
		}

		// One agent type's shared bake data (the file comment's step 1: its walkable triangles; its voxel settings and
		// modifiers in marking order; M73's passages).
		[[nodiscard]] static Ref<const AgentBakeData> MakeAgentBakeData(const NavigationBakeInput& input, const Ref<const BuildGeometry>& geometry, const NavAgentType& type,
			const PassageBakeData& passages)
		{
			const NavigationComponent& settings = input.Settings;
			Ref<AgentBakeData> data = CreateRef<AgentBakeData>();
			data->Name = type.Name;
			data->CellSize = settings.CellSize;
			data->CellHeight = settings.CellHeight;
			data->WalkableHeight = static_cast<int>(std::ceil(type.Height / settings.CellHeight));
			data->WalkableClimb = static_cast<int>(std::floor(type.MaxStep / settings.CellHeight));
			data->WalkableRadius = static_cast<int>(std::ceil(type.Radius / settings.CellSize));
			data->Border = data->WalkableRadius + NavBakeTileBorderMarginCells;
			data->MinRegionCells = static_cast<int>(settings.MinRegionArea / (settings.CellSize * settings.CellSize));
			data->Geometry = geometry;
			// 1. The walkable triangles: cos(MaxSlope) through DetMath, never Recast's cosf; a slope of exactly MaxSlope is
			// walkable, so a MaxSlope of 0 walks flat ground.
			const float walkableThreshold = DetMath::Cos(type.MaxSlope / 180.0f * glm::pi<float>());
			data->Areas.assign(geometry->Normals.size(), RC_NULL_AREA);
			for (size_t triangle = 0; triangle < geometry->Normals.size(); ++triangle)
			{
				if (geometry->Normals[triangle].y >= walkableThreshold)
					data->Areas[triangle] = RC_WALKABLE_AREA;
			}
			for (const NavBakeModifier& modifier : input.Modifiers)
			{
				if (modifier.Kind == NavModifierKind::NotWalkable)
					data->NotWalkable.push_back(modifier);
				else if (modifier.Kind == NavModifierKind::Cost)
					data->Costly.push_back(modifier);
				else if (modifier.Kind == NavModifierKind::HeightBands)
					data->Bands.push_back(modifier);
			}
			std::stable_sort(data->Costly.begin(), data->Costly.end(), [](const NavBakeModifier& a, const NavBakeModifier& b)
			{
				return a.Cost < b.Cost;
			});
			data->CostAreas = geometry->CostAreas;
			data->BandAreas = geometry->BandAreas;
			data->Passages = passages.Table;
			data->PassageBanded = passages.Banded;
			data->PassageAreas = passages.Areas;
			data->LowestFreeArea = passages.LowestFreeArea;
			return data;
		}

		// The jobs of an agent type's tiles: each tile whose bounds grown by the border meet a triangle (its XZ box), with the
		// triangles in input order, in grid order.
		[[nodiscard]] static std::vector<TileBakeJob> MakeTileJobs(const AgentBakeData& data)
		{
			const double border = static_cast<double>(data.Border) * static_cast<double>(data.CellSize);
			std::map<std::pair<int64_t, int64_t>, std::vector<int>> tiles; // (Z, X)
			const BuildGeometry& geometry = *data.Geometry;
			const size_t triangleCount = geometry.Triangles.size() / 3;
			for (size_t triangle = 0; triangle < triangleCount; ++triangle)
			{
				glm::vec2 low(FLT_MAX);
				glm::vec2 high(-FLT_MAX);
				for (size_t corner = 0; corner < 3; ++corner)
				{
					const size_t vertex = static_cast<size_t>(geometry.Triangles[triangle * 3 + corner]);
					const glm::vec2 point(geometry.Vertices[vertex * 3], geometry.Vertices[vertex * 3 + 2]);
					low = glm::min(low, point);
					high = glm::max(high, point);
				}
				const TileRange range = GetTileRange(low.x, low.y, high.x, high.y, border, data.CellSize);
				for (int64_t z = range.MinZ; z <= range.MaxZ; ++z)
					for (int64_t x = range.MinX; x <= range.MaxX; ++x)
						tiles[{ z, x }].push_back(static_cast<int>(triangle));
			}
			std::vector<TileBakeJob> jobs;
			jobs.reserve(tiles.size());
			for (auto& [key, triangles] : tiles)
				jobs.push_back(TileBakeJob{ .X = key.second, .Z = key.first, .Triangles = std::move(triangles) });
			return jobs;
		}

		// The area of a link of `cost` (M51 decision 3D): the walkable area for a cost of 1, else its cost's area, shared with
		// the Cost boxes.
		[[nodiscard]] static uint8_t GetLinkArea(const BuildGeometry& geometry, float cost)
		{
			return cost == 1.0f ? NavMeshWalkableArea : geometry.CostAreas.at(cost);
		}

		// Whether `link` serves `agent` (its AgentTypes names it, or is empty).
		[[nodiscard]] static bool ServesAgent(const NavBakeLink& link, const std::string& agent)
		{
			return link.AgentTypes.empty() || std::find(link.AgentTypes.begin(), link.AgentTypes.end(), agent) != link.AgentTypes.end();
		}

		// The links (M51 decision 3D): the table (one entry per NavLink, in canonical order), then each link in its start's
		// tile for each agent type it serves, where that tile holds polygons and its end lies in the tile or a neighbour
		// (otherwise it is left out, so it is reported), with (M73) the passage of its entity, if the passage table holds one.
		// Errors: Validation when a tile would hold more links or link ends than its caps (naming the NavLink).
		[[nodiscard]] static Status PlaceLinks(const NavigationBakeInput& input, const BuildGeometry& geometry, NavMeshData& mesh)
		{
			for (const NavBakeLink& link : input.Links)
				mesh.Links.push_back(NavMeshLink{ .Entity = link.Entity, .Kind = link.Kind });
			const auto findPassage = [&mesh](UUID entity) -> uint16_t
			{
				const auto found = std::lower_bound(mesh.Passages.begin(), mesh.Passages.end(), entity.GetValue(), [](const NavMeshPassage& passage, uint64_t value)
				{
					return passage.Entity.GetValue() < value;
				});
				return found != mesh.Passages.end() && found->Entity == entity ? static_cast<uint16_t>(found - mesh.Passages.begin() + 1) : uint16_t{ 0 };
			};
			for (NavMeshAgent& agent : mesh.Agents)
			{
				for (size_t index = 0; index < input.Links.size(); ++index)
				{
					const NavBakeLink& link = input.Links[index];
					if (!ServesAgent(link, agent.Name))
						continue;
					const int64_t x = FindNavTileCoordinate(link.Start.x, agent.CellSize);
					const int64_t z = FindNavTileCoordinate(link.Start.z, agent.CellSize);
					// The tiles are in grid order (Z, then X).
					const auto tile = std::lower_bound(agent.Tiles.begin(), agent.Tiles.end(), std::pair(z, x), [](const NavMeshTile& candidate, const std::pair<int64_t, int64_t>& key)
					{
						return std::pair<int64_t, int64_t>(candidate.Z, candidate.X) < key;
					});
					if (tile == agent.Tiles.end() || tile->X != x || tile->Z != z)
						continue;
					const int64_t endX = FindNavTileCoordinate(link.End.x, agent.CellSize);
					const int64_t endZ = FindNavTileCoordinate(link.End.z, agent.CellSize);
					if (std::abs(endX - x) > 1 || std::abs(endZ - z) > 1)
						continue;
					// The link cap; a tile whose vertices and links' ends pass 0xffff indices is ValidateNavMeshData's, which names them.
					if (tile->Links.size() >= MaxNavMeshTileLinks)
					{
						return std::unexpected(Error(ErrorCode::Validation,
							std::format("the NavLink of {} starts in tile ({}, {}) of the agent type '{}', which holds the most links a tile holds ({})", link.Entity.ToString(),
								x, z, agent.Name, MaxNavMeshTileLinks))
								.WithHint("spread the links over more tiles, or raise the Navigation component's CellSize"));
					}
					tile->Links.push_back(NavMeshTileLink{ .Start = link.Start,
						.End = link.End,
						.Radius = link.Radius,
						.Bidirectional = link.Bidirectional,
						.Area = GetLinkArea(geometry, link.Cost),
						.Link = static_cast<uint32_t>(index),
						.Passage = findPassage(link.Entity) });
				}
			}
			return {};
		}

		// Keeps the links Detour joined at both ends (NavigationWorld::IsLinkConnected), the world rebuilt after a removal until
		// every link left is joined (removing a link should never unjoin another, as each link's budget is its own, so the
		// second build only confirms it), then drops the table's entries no tile names and renumbers the rest in order.
		// Errors: those of NavigationWorld::Create.
		[[nodiscard]] static Status KeepConnectedLinks(NavMeshData& mesh)
		{
			for (;;)
			{
				ENGINE_TRY_ASSIGN(const Scope<NavigationWorld> world, NavigationWorld::Create(mesh));
				bool removed = false;
				for (size_t agent = 0; agent < mesh.Agents.size(); ++agent)
				{
					for (NavMeshTile& tile : mesh.Agents[agent].Tiles)
					{
						const size_t before = tile.Links.size();
						std::erase_if(tile.Links, [&world, agent](const NavMeshTileLink& link)
						{
							return !world->IsLinkConnected(agent, link.Link);
						});
						removed = removed || tile.Links.size() != before;
					}
				}
				if (!removed)
					break;
			}
			std::vector<uint32_t> renumbered(mesh.Links.size(), std::numeric_limits<uint32_t>::max());
			for (const NavMeshAgent& agent : mesh.Agents)
				for (const NavMeshTile& tile : agent.Tiles)
					for (const NavMeshTileLink& link : tile.Links)
						renumbered[link.Link] = 0;
			std::vector<NavMeshLink> kept;
			for (size_t index = 0; index < mesh.Links.size(); ++index)
			{
				if (renumbered[index] == std::numeric_limits<uint32_t>::max())
					continue;
				renumbered[index] = static_cast<uint32_t>(kept.size());
				kept.push_back(std::move(mesh.Links[index]));
			}
			mesh.Links = std::move(kept);
			for (NavMeshAgent& agent : mesh.Agents)
				for (NavMeshTile& tile : agent.Tiles)
					for (NavMeshTileLink& link : tile.Links)
						link.Link = renumbered[link.Link];
			return {};
		}

		// rcAssertFailFunc: a failed Recast assert is a programmer error, reported to the engine's assert handler (which ends
		// the process) with Recast's file and line.
		static void OnRecastAssertFailed(const char* expression, const char* file, int line)
		{
			Detail::ReportAssertFailure(AssertKind::Assert, false, expression != nullptr ? expression : "",
				std::format("Recast: assertion failed ({}:{})", file != nullptr ? file : "(unknown file)", line), std::source_location::current());
		}

	}

	Result<NavMeshData> BuildNavMesh(const NavigationBakeInput& input, JobSystem* jobs)
	{
		const size_t triangleCount = input.Indices.size() / 3;
		if (triangleCount > MaxNavBakeTriangles || input.Vertices.size() > MaxNavBakeTriangles * 3)
		{
			return MakeError(ErrorCode::Validation, "the scene's static colliders make {} triangles of {} vertices; a bake reads at most {} triangles", triangleCount,
				input.Vertices.size(), MaxNavBakeTriangles);
		}
		// M51 (the W51.2 review, the lead's decision): a step below one cell of height. Each tile's heights round apart from its
		// neighbours' by float rounding or a cell, which Detour joins within twice the step, and a link's start is stored
		// within the step of the tile's detail heights, which Recast lifts a cell: both hold from one CellHeight of step.
		for (const NavAgentType& type : input.Settings.AgentTypes)
		{
			if (type.MaxStep < input.Settings.CellHeight)
			{
				// Lowering the CellHeight is a remedy only for a step a CellHeight can reach (MinNavCellSize).
				const std::string hint = type.MaxStep >= MinNavCellSize
					? std::format("raise the agent type's MaxStep to at least {} m, or lower the CellHeight to at most {} m", input.Settings.CellHeight, type.MaxStep)
					: std::format("raise the agent type's MaxStep to at least {} m", input.Settings.CellHeight);
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the agent type '{}' steps {} metres, below the Navigation component's CellHeight of {} metres", type.Name, type.MaxStep,
						input.Settings.CellHeight))
						.WithHint(hint));
			}
		}
		if (input.Links.size() > MaxNavMeshLinks)
		{
			return std::unexpected(
				Error(ErrorCode::Validation, std::format("the scene has {} NavLinks; a navigation mesh holds at most {}", input.Links.size(), MaxNavMeshLinks))
					.WithHint("remove NavLinks"));
		}
		if (input.Passages.size() > MaxNavMeshPassages)
		{
			return std::unexpected(
				Error(ErrorCode::Validation, std::format("the scene has {} NavPassages; a navigation mesh holds at most {}", input.Passages.size(), MaxNavMeshPassages))
					.WithHint("remove NavPassages"));
		}

		ENGINE_TRY(Utils::CheckFinite(input));
		Utils::BuildGeometry geometry;
		geometry.Vertices.reserve(input.Vertices.size() * 3);
		for (const glm::vec3& vertex : input.Vertices)
			geometry.Vertices.insert(geometry.Vertices.end(), { vertex.x, vertex.y, vertex.z });
		geometry.Triangles.reserve(triangleCount * 3);
		geometry.Normals.reserve(triangleCount);
		for (size_t triangle = 0; triangle < triangleCount; ++triangle)
		{
			const uint32_t a = input.Indices[triangle * 3];
			const uint32_t b = input.Indices[triangle * 3 + 1];
			const uint32_t c = input.Indices[triangle * 3 + 2];
			ENGINE_CORE_ASSERT(a < input.Vertices.size() && b < input.Vertices.size() && c < input.Vertices.size(),
				"The bake input's triangle {} names a vertex past its {}", triangle, input.Vertices.size());
			geometry.Triangles.insert(geometry.Triangles.end(), { static_cast<int>(a), static_cast<int>(b), static_cast<int>(c) });
			// Recast's calcTriNormal: cross(b - a, c - a), normalized (a degenerate triangle's normal is zero, never walkable).
			const glm::vec3 normal = glm::cross(input.Vertices[b] - input.Vertices[a], input.Vertices[c] - input.Vertices[a]);
			const float length = std::sqrt(glm::dot(normal, normal));
			geometry.Normals.push_back(length > 0.0f ? normal / length : glm::vec3(0.0f));
		}
		if (!input.Vertices.empty())
			rcCalcBounds(geometry.Vertices.data(), static_cast<int>(input.Vertices.size()), geometry.BoundsMin, geometry.BoundsMax);

		NavMeshData mesh;
		mesh.InputHash = HashNavigationBakeInput(input);
		bool bands = false;
		for (const NavBakeModifier& modifier : input.Modifiers)
		{
			if (modifier.Kind == NavModifierKind::Cost)
				geometry.CostAreas.emplace(modifier.Cost, uint8_t{ 0 });
			bands = bands || modifier.Kind == NavModifierKind::HeightBands;
		}
		for (const NavBakeLink& link : input.Links)
		{
			if (link.Cost != 1.0f)
				geometry.CostAreas.emplace(link.Cost, uint8_t{ 0 });
		}
		// M73: a passage's cost joins the distinct costs.
		for (const NavBakePassage& passage : input.Passages)
		{
			if (passage.Cost != 1.0f)
				geometry.CostAreas.emplace(passage.Cost, uint8_t{ 0 });
		}
		// The HeightBands boxes' two areas take two of the mesh's area costs (M51 decision 3E).
		const size_t areaCosts = geometry.CostAreas.size() + (bands ? NavHeightBandAreas : 0);
		if (areaCosts > MaxNavMeshAreaCosts)
		{
			return MakeError(ErrorCode::Validation, "the scene's NavModifiers, NavLinks and NavPassages have {} distinct costs{}; a navigation mesh holds at most {}",
				geometry.CostAreas.size(), bands ? std::format(" and its HeightBands boxes {} areas", NavHeightBandAreas) : std::string(), MaxNavMeshAreaCosts);
		}
		for (auto& [cost, area] : geometry.CostAreas)
		{
			mesh.AreaCosts.push_back(cost);
			area = static_cast<uint8_t>(mesh.AreaCosts.size());
		}
		if (bands)
		{
			for (uint8_t& area : geometry.BandAreas)
			{
				mesh.AreaCosts.push_back(1.0f);
				area = static_cast<uint8_t>(mesh.AreaCosts.size());
			}
		}

		const Utils::PassageBakeData passages = Utils::MakePassageBakeData(input, geometry, mesh.AreaCosts.size());
		mesh.Passages = passages.Table;
		const Ref<const Utils::BuildGeometry> shared = CreateRef<const Utils::BuildGeometry>(std::move(geometry));
		std::vector<Ref<const Utils::AgentBakeData>> agents;
		for (const NavAgentType& type : input.Settings.AgentTypes)
			agents.push_back(Utils::MakeAgentBakeData(input, shared, type, passages));
		if (!shared->Triangles.empty())
		{
			ENGINE_TRY(Utils::CheckHeight(*shared, input.Settings));
			for (const Ref<const Utils::AgentBakeData>& data : agents)
				ENGINE_TRY(Utils::CheckTileGrid(*shared, *data));
			ENGINE_TRY(Utils::CheckModifierReach(input, *shared));
		}

		// Every agent type's tiles as jobs (inline without a job system), then each agent type's results in grid order: the
		// first failure in that order is the bake's, whatever finished first.
		std::vector<std::vector<JobHandle<NavMeshTile>>> handles(agents.size());
		std::vector<std::vector<Result<NavMeshTile>>> inlineResults(agents.size());
		for (size_t agent = 0; agent < agents.size(); ++agent)
		{
			for (Utils::TileBakeJob& job : Utils::MakeTileJobs(*agents[agent]))
			{
				if (jobs == nullptr)
				{
					inlineResults[agent].push_back(Utils::BuildTile(*agents[agent], job));
					continue;
				}
				handles[agent].push_back(jobs->Submit([data = agents[agent], job = std::move(job)]() -> Result<NavMeshTile>
				{
					return Utils::BuildTile(*data, job);
				}));
			}
		}
		std::optional<Error> failure;
		for (size_t agent = 0; agent < agents.size(); ++agent)
		{
			const NavAgentType& type = input.Settings.AgentTypes[agent];
			NavMeshAgent& baked = mesh.Agents.emplace_back();
			baked.Name = type.Name;
			baked.Radius = type.Radius;
			baked.Height = type.Height;
			baked.MaxSlope = type.MaxSlope;
			baked.MaxStep = type.MaxStep;
			baked.CellSize = input.Settings.CellSize;
			baked.CellHeight = input.Settings.CellHeight;
			baked.TileCells = NavTileCells;
			std::vector<Result<NavMeshTile>>& results = inlineResults[agent];
			for (JobHandle<NavMeshTile>& handle : handles[agent])
				results.push_back(handle.Take());
			for (Result<NavMeshTile>& tile : results)
			{
				if (!tile.has_value())
				{
					if (!failure.has_value())
						failure = std::move(tile.error());
					continue;
				}
				if (tile->GetPolygonCount() > 0)
					baked.Tiles.push_back(std::move(*tile));
			}
		}
		if (failure.has_value())
			return std::unexpected(std::move(*failure));
		if (!input.Links.empty())
		{
			ENGINE_TRY(Utils::PlaceLinks(input, *shared, mesh));
			// Detour builds the tiles from the payload, which must hold its rules first (a tile's polygons, the reference
			// bits).
			if (const Status placed = ValidateNavMeshData(mesh); placed.has_value())
				ENGINE_TRY(Utils::KeepConnectedLinks(mesh));
		}
		const Status valid = ValidateNavMeshData(mesh);
		if (!valid.has_value())
		{
			// The reference bits' refusal names its own hint.
			if (!valid.error().GetHint().empty())
				return std::unexpected(Error(valid.error()).WithContext("the baked navigation mesh is outside the NavMesh format's limits"));
			return std::unexpected(Error(valid.error())
					.WithContext("the baked navigation mesh is outside the NavMesh format's limits")
					.WithHint("raise the Navigation component's CellSize, or split the scene's walkable area"));
		}
		return mesh;
	}

	void InstallNavMeshBuildHooks()
	{
		ENGINE_CORE_ASSERT(!s_AreNavMeshBuildHooksInstalled.load(), "InstallNavMeshBuildHooks called twice without RemoveNavMeshBuildHooks");
		rcAllocSetCustom(&Utils::AllocateForRecast, &Utils::FreeForRecast);
		rcAssertFailSetCustom(&Utils::OnRecastAssertFailed);
		s_AreNavMeshBuildHooksInstalled.store(true);
	}

	void RemoveNavMeshBuildHooks()
	{
		if (!s_AreNavMeshBuildHooksInstalled.load())
			return;
		const size_t live = s_LiveNavMeshBuildAllocations.load();
		ENGINE_CORE_ASSERT(live == 0, "RemoveNavMeshBuildHooks with {} live Recast allocation(s): a navigation bake leaked its working data", live);
		rcAssertFailSetCustom(nullptr);
		// Null restores Recast's default allocator (RecastAlloc.cpp).
		rcAllocSetCustom(nullptr, nullptr);
		s_AreNavMeshBuildHooksInstalled.store(false);
	}

	bool AreNavMeshBuildHooksInstalled()
	{
		return s_AreNavMeshBuildHooksInstalled.load();
	}

	size_t GetLiveNavMeshBuildAllocationCount()
	{
		return s_LiveNavMeshBuildAllocations.load();
	}

}
