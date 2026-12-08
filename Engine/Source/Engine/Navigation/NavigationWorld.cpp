#include "EnginePCH.h"
#include "Engine/Navigation/NavigationWorld.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Random.h"
#include "Engine/Navigation/NavigationRuntime.h"

#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <DetourStatus.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The run-time navigation mesh and its queries (NavigationWorld.h; Docs/Decisions/0045-m30-navigation.md decisions 10 and
// 11; Docs/Decisions/0070-m51-tiled-navigation.md decision 3F).

namespace Engine {

	namespace Utils {

		// The engine's query filter (M51, Docs/Decisions/0070-m51-tiled-navigation.md decision 3F; Detour's virtual filter,
		// DT_VIRTUAL_QUERYFILTER): Detour's own flags and area costs, and the query's MinY, which passes a ground polygon only
		// when its lowest detail height is at least MinY and an off-mesh link only when its lower end is. Pure: equal calls
		// answer alike. Its agent type's bookkeeping it reads (documented back-references, Architecture §4.7): the filter is a
		// member of the agent type it reads, which never moves (NavigationWorld::Agent is neither copied nor moved).
		class NavigationQueryFilter final : public dtQueryFilter
		{
		public:
			void Bind(const std::vector<float>& lowestHeights, const std::vector<uint32_t>& firstPolygons)
			{
				m_LowestHeights = &lowestHeights;
				m_FirstPolygons = &firstPolygons;
			}

			// Set by each query from its options before Detour reads the filter.
			void SetMinY(const std::optional<float>& minY) { m_MinY = minY; }

			bool passFilter(const dtPolyRef ref, const dtMeshTile* tile, const dtPoly* poly) const override
			{
				if (!dtQueryFilter::passFilter(ref, tile, poly))
					return false;
				if (!m_MinY.has_value())
					return true;
				return GetLowestHeight(*tile, *poly) >= *m_MinY;
			}

			// The lowest height of `poly`'s surface: a ground polygon's lowest detail height (FirstPolygons by the tile's user
			// id, its payload index), an off-mesh link's lower end.
			[[nodiscard]] float GetLowestHeight(const dtMeshTile& tile, const dtPoly& poly) const
			{
				if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
					return std::min(tile.verts[poly.verts[0] * 3 + 1], tile.verts[poly.verts[1] * 3 + 1]);
				return (*m_LowestHeights)[(*m_FirstPolygons)[tile.header->userId] + static_cast<size_t>(&poly - tile.polys)];
			}
		private:
			const std::vector<float>* m_LowestHeights = nullptr;
			const std::vector<uint32_t>* m_FirstPolygons = nullptr;
			std::optional<float> m_MinY{};
		};

	}

	struct NavigationWorld::Agent
	{
		NavigationAgentType Type{};
		// A mesh on the world grid (format 2); false for a version 1 mesh's one ungridded tile, which answers as engine 0.9.0
		// does (FindPath's ends, ADR 0079 decision 1, item 1(a)).
		bool Gridded = false;
		glm::vec3 BoundsMin{ 0.0f }; // the union of its tiles' bounds
		glm::vec3 BoundsMax{ 0.0f };
		Utils::NavigationQueryFilter Filter{};
		// Null for an agent type without polygons.
		dtNavMesh* Mesh = nullptr;
		dtNavMeshQuery* Query = nullptr;
		// Per tile of the payload, in its order: the reference of its polygon 0, and the index of its first polygon among the
		// agent's (the polygons of every tile in payload order, ground polygons only).
		std::vector<dtPolyRef> TileBases{};
		std::vector<uint32_t> FirstPolygons{};
		int PolygonCount = 0;
		// Each polygon's area in XZ (its triangle fan, never below zero), and the running sum in polygon order.
		std::vector<double> Areas{};
		std::vector<double> CumulativeAreas{};
		// M51: each polygon's lowest detail height (the filter's MinY), and for RandomPoint with MinY the polygons in order of
		// their lowest height (ties in polygon order) with those heights and the running sum of their areas in that order.
		std::vector<float> LowestHeights{};
		std::vector<uint32_t> PolygonsByHeight{};
		std::vector<float> SortedHeights{};
		std::vector<double> CumulativeAreasByHeight{};
		// Whether Detour joined each link of the mesh's table at both ends (IsLinkConnected).
		std::vector<uint8_t> ConnectedLinks{};
		// FindPath's corridor (scratch, MaxNavigationPathPolygons).
		std::vector<dtPolyRef> Corridor{};
		// FindRandomPointAround's reached flags (scratch, one per polygon, all clear between calls: each call clears the ones
		// it set, so its cost follows the polygons it reaches, not the world's).
		std::vector<uint8_t> Reached{};

		Agent() = default;
		~Agent()
		{
			// The query refers to the mesh: freed first. Both accept null.
			dtFreeNavMeshQuery(Query);
			dtFreeNavMesh(Mesh);
		}

		Agent(const Agent&) = delete;
		Agent& operator=(const Agent&) = delete;
		Agent(Agent&&) = delete;
		Agent& operator=(Agent&&) = delete;
	};

	namespace Utils {

		// A position on the mesh: its polygon and the point.
		struct NavigationSurfacePoint
		{
			dtPolyRef Ref = 0;
			glm::vec3 Point{ 0.0f };
		};

		// MoveAlongSurface's buffer of the polygons Detour's walk visits: one more than the walk's node pool (Detour's tiny
		// pool of 64 nodes, dtNavMeshQuery::init), so the walk never reports it too small.
		inline constexpr size_t NavigationMoveVisitCapacity = 65;
		// M62: how far in XZ a detour's corner may lie from the mesh's closest point to it and still count as walkable (metres).
		inline constexpr float NavigationDetourCornerTolerance = 0.01f;

		// Whether a query takes `position` (the queries' ENGINE_CORE_ASSERTs; FindPath's detour checks its corners with it).
		[[nodiscard]] static bool IsNavigationQueryPosition(const glm::vec3& position)
		{
			return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z)
				&& !glm::any(glm::greaterThan(glm::abs(position), glm::vec3(MaxNavigationCoordinate)));
		}

		// Read only by the queries' ENGINE_CORE_ASSERTs: a MinY is finite and within MaxNavigationCoordinate, and (M62) every
		// obstacle's values are finite.
		[[maybe_unused]] [[nodiscard]] static bool IsQueryOptions(const NavigationQueryOptions& options)
		{
			if (options.MinY.has_value() && !(std::isfinite(*options.MinY) && std::abs(*options.MinY) <= MaxNavigationCoordinate))
				return false;
			return std::all_of(options.Obstacles.begin(), options.Obstacles.end(), [](const NavigationObstacle& obstacle)
			{
				const float values[] = { obstacle.Center.x, obstacle.Center.y, obstacle.MinY, obstacle.MaxY, obstacle.Radius, obstacle.AxisX.x, obstacle.AxisX.y,
					obstacle.AxisZ.x, obstacle.AxisZ.y, obstacle.HalfExtents.x, obstacle.HalfExtents.y };
				return std::all_of(std::begin(values), std::end(values), [](float value)
				{
					return std::isfinite(value);
				});
			});
		}

		[[nodiscard]] static glm::vec3 ToVector(const float* values)
		{
			return glm::vec3(values[0], values[1], values[2]);
		}

		// Collects the polygon whose closest point (Detour's closestPointOnPoly, on the detail surface) is nearest to a
		// position in 3D, the first one visited winning a tie.
		class NearestPolygonQuery final : public dtPolyQuery
		{
		public:
			NearestPolygonQuery(const dtNavMeshQuery& query, const glm::vec3& position)
				: m_Query(query), m_Position(position)
			{
			}

			void process(const dtMeshTile* /*tile*/, dtPoly** /*polys*/, dtPolyRef* refs, int count) override
			{
				for (int index = 0; index < count; ++index)
				{
					float closest[3] = {};
					if (dtStatusFailed(m_Query.closestPointOnPoly(refs[index], &m_Position.x, closest, nullptr)))
						continue;
					const float distance = dtVdistSqr(&m_Position.x, closest);
					if (distance < m_DistanceSquared)
					{
						m_DistanceSquared = distance;
						m_Nearest = { .Ref = refs[index], .Point = ToVector(closest) };
					}
				}
			}

			[[nodiscard]] float GetDistanceSquared() const { return m_DistanceSquared; }
			[[nodiscard]] const NavigationSurfacePoint& GetNearest() const { return m_Nearest; }
		private:
			const dtNavMeshQuery& m_Query;
			glm::vec3 m_Position{ 0.0f };
			float m_DistanceSquared = FLT_MAX;
			NavigationSurfacePoint m_Nearest{};
		};

		// The polygon's area in XZ: its triangle fan (dtTriArea2D, positive for Recast's winding), never below zero, so a
		// polygon of repeated or collinear vertices weighs nothing.
		[[nodiscard]] static double GetPolygonArea(const dtMeshTile& tile, const dtPoly& polygon)
		{
			double area = 0.0;
			const float* first = &tile.verts[polygon.verts[0] * 3];
			for (int corner = 2; corner < static_cast<int>(polygon.vertCount); ++corner)
				area += static_cast<double>(dtTriArea2D(first, &tile.verts[polygon.verts[corner - 1] * 3], &tile.verts[polygon.verts[corner] * 3]));
			return std::max(area, 0.0);
		}

		// The polygon's index among `agent`'s (FirstPolygons): its tile's first polygon (by the tile's user id, its payload
		// index) plus its index in the tile. A ground polygon only.
		[[nodiscard]] static size_t GetPolygonIndex(const NavigationWorld::Agent& agent, const dtMeshTile& tile, const dtPoly& polygon)
		{
			return agent.FirstPolygons[tile.header->userId] + static_cast<size_t>(&polygon - tile.polys);
		}

		// The reference of `agent`'s polygon `index` (below PolygonCount).
		[[nodiscard]] static dtPolyRef GetPolygonRef(const NavigationWorld::Agent& agent, size_t index)
		{
			const auto next = std::upper_bound(agent.FirstPolygons.begin(), agent.FirstPolygons.end(), static_cast<uint32_t>(index));
			const size_t tile = static_cast<size_t>(next - agent.FirstPolygons.begin()) - 1;
			return agent.TileBases[tile] | static_cast<dtPolyRef>(index - agent.FirstPolygons[tile]);
		}

		// The part of `polygon`'s edge that `link` crosses, as Detour's getPortalPoints measures it: the whole edge for a link
		// inside a tile, the link's share of it (its bmin and bmax, in 255ths) for a link across a tile's border.
		static void GetLinkPortal(const dtMeshTile& tile, const dtPoly& polygon, const dtLink& link, float* left, float* right)
		{
			const float* a = &tile.verts[polygon.verts[link.edge] * 3];
			const float* b = &tile.verts[polygon.verts[(link.edge + 1) % polygon.vertCount] * 3];
			dtVcopy(left, a);
			dtVcopy(right, b);
			if (link.side != 0xff && (link.bmin != 0 || link.bmax != 255))
			{
				const float scale = 1.0f / 255.0f;
				dtVlerp(left, a, b, static_cast<float>(link.bmin) * scale);
				dtVlerp(right, a, b, static_cast<float>(link.bmax) * scale);
			}
		}

		// Whether a straight walk from `start` toward `end` that leaves its polygon at `fraction` of the way crosses the part of
		// the edge from `left` to `right` that `link` covers (dtNavMeshQuery::raycast's rule at a tile's border: a link inside
		// a tile, or one over the whole edge, always does).
		[[nodiscard]] static bool IsCrossingInsideLink(const dtLink& link, const float* left, const float* right, const glm::vec3& start, const glm::vec3& end,
			float fraction)
		{
			if (link.side == 0xff || (link.bmin == 0 && link.bmax == 255))
				return true;
			const float scale = 1.0f / 255.0f;
			const int axis = (link.side == 0 || link.side == 4) ? 2 : ((link.side == 2 || link.side == 6) ? 0 : -1);
			if (axis < 0)
				return false;
			float low = left[axis] + (right[axis] - left[axis]) * (static_cast<float>(link.bmin) * scale);
			float high = left[axis] + (right[axis] - left[axis]) * (static_cast<float>(link.bmax) * scale);
			if (low > high)
				std::swap(low, high);
			const float crossing = start[axis] + (end[axis] - start[axis]) * fraction;
			return crossing >= low && crossing <= high;
		}

		// The lowest height of ground polygon `polygon`'s surface as Detour's queries read it: its own vertices and every
		// vertex of its detail triangles (a polygon vertex or one of its extra detail vertices).
		[[nodiscard]] static float GetLowestDetailHeight(const dtMeshTile& tile, int polygon)
		{
			const dtPoly& poly = tile.polys[polygon];
			const dtPolyDetail& detail = tile.detailMeshes[polygon];
			float lowest = FLT_MAX;
			for (int corner = 0; corner < static_cast<int>(poly.vertCount); ++corner)
				lowest = std::min(lowest, tile.verts[poly.verts[corner] * 3 + 1]);
			for (int triangle = 0; triangle < static_cast<int>(detail.triCount); ++triangle)
			{
				const unsigned char* indices = &tile.detailTris[(detail.triBase + static_cast<unsigned int>(triangle)) * 4];
				for (int corner = 0; corner < 3; ++corner)
				{
					const unsigned char index = indices[corner];
					const float height = index < poly.vertCount ? tile.verts[poly.verts[index] * 3 + 1]
																: tile.detailVerts[(detail.vertBase + index - poly.vertCount) * 3 + 1];
					lowest = std::min(lowest, height);
				}
			}
			return lowest;
		}

		// Whether `polygon` (of `tile`) holds a link to `target`.
		[[nodiscard]] static bool HasLinkTo(const dtNavMesh& mesh, dtPolyRef polygon, dtPolyRef target)
		{
			const dtMeshTile* tile = nullptr;
			const dtPoly* poly = nullptr;
			if (dtStatusFailed(mesh.getTileAndPolyByRef(polygon, &tile, &poly)))
				return false;
			for (unsigned int link = poly->firstLink; link != DT_NULL_LINK; link = tile->links[link].next)
			{
				if (tile->links[link].ref == target)
					return true;
			}
			return false;
		}

	}

	namespace {

		// The ground polygons and their areas of `tile` (payload tile `index`, built from `source`), appended to `agent`'s
		// bookkeeping; widens its bounds.
		void AddTileBookkeeping(NavigationWorld::Agent& agent, const dtNavMesh& mesh, const dtMeshTile& tile, const NavMeshTile& source, bool first)
		{
			ENGINE_CORE_VERIFY(tile.header != nullptr && tile.header->offMeshBase == static_cast<int>(source.GetPolygonCount()),
				"Detour's tile holds every polygon of the payload's tile");
			agent.TileBases.push_back(mesh.getPolyRefBase(&tile));
			agent.FirstPolygons.push_back(static_cast<uint32_t>(agent.PolygonCount));
			for (int polygon = 0; polygon < tile.header->offMeshBase; ++polygon)
			{
				const double area = Utils::GetPolygonArea(tile, tile.polys[polygon]);
				agent.Areas.push_back(area);
				agent.CumulativeAreas.push_back((agent.CumulativeAreas.empty() ? 0.0 : agent.CumulativeAreas.back()) + area);
				agent.LowestHeights.push_back(Utils::GetLowestDetailHeight(tile, polygon));
			}
			agent.PolygonCount += tile.header->offMeshBase;
			agent.BoundsMin = first ? source.BoundsMin : glm::min(agent.BoundsMin, source.BoundsMin);
			agent.BoundsMax = first ? source.BoundsMax : glm::max(agent.BoundsMax, source.BoundsMax);
		}

		// The payload index of `source`'s tile at (x, z), or nullopt (the tiles are in grid order).
		[[nodiscard]] std::optional<size_t> FindTile(const NavMeshAgent& source, int64_t x, int64_t z)
		{
			const auto found = std::lower_bound(source.Tiles.begin(), source.Tiles.end(), std::pair(z, x), [](const NavMeshTile& tile, const std::pair<int64_t, int64_t>& key)
			{
				return std::pair<int64_t, int64_t>(tile.Z, tile.X) < key;
			});
			if (found == source.Tiles.end() || found->X != x || found->Z != z)
				return std::nullopt;
			return static_cast<size_t>(found - source.Tiles.begin());
		}

		// The climb Detour reads for `source`'s tiles: a gridded tile's heightfield starts at its own triangles' lowest cell, so
		// the same height can round apart by float rounding, or a cell, in two tiles' Detour vertices, and Detour joins a portal
		// only within twice the climb (overlapSlabs): a gridded agent type's climb is at least one CellHeight, so one of a
		// smaller step (a payload the bake did not make: the bake refuses it) keeps its joins, and the links' reach follows
		// the same climb. A version 1 tile keeps engine 0.9.0's climb.
		[[nodiscard]] float GetDetourClimb(const NavMeshAgent& source)
		{
			return source.IsGridded() ? std::max(source.MaxStep, source.CellHeight) : source.MaxStep;
		}

		// Detour's off-mesh connections, as dtNavMeshCreateParams reads them, each end lifted by Lift (see GatherDetourLinks).
		struct DetourLinks
		{
			float Lift = 0.0f;
			std::vector<float> Vertices{}; // start, then end
			std::vector<float> Radii{};
			std::vector<unsigned short> Flags{};
			std::vector<unsigned char> Areas{};
			std::vector<unsigned char> Directions{};
			std::vector<unsigned int> UserIds{};

			void Add(const glm::vec3& start, const glm::vec3& end, const NavMeshTileLink& link)
			{
				Vertices.insert(Vertices.end(), { start.x, start.y + Lift, start.z, end.x, end.y + Lift, end.z });
				Radii.push_back(link.Radius);
				Flags.push_back(1);
				Areas.push_back(link.Area);
				Directions.push_back(link.Bidirectional ? 1 : 0);
				UserIds.push_back(link.Link);
			}
		};

		// The off-mesh connections Detour reads when it builds tile `index`: the tile's own links, which it stores (each starts
		// inside it); its eight neighbours' links, of which it budgets a link for each end that lands in it; and, for each own
		// link that ends outside it, the same link reversed (its start outside, so not stored), which budgets the third link a
		// stored connection takes in its own tile when it lands in another (dtNavMesh::connectExtOffMeshLinks allocates the
		// connection's link to its end in the connection's tile).
		[[nodiscard]] DetourLinks GatherDetourLinks(const NavMeshAgent& source, size_t index)
		{
			const NavMeshTile& tile = source.Tiles[index];
			// dtCreateNavMeshData stores a link only when its start lies within the climb of the tile's detail heights, which lie
			// up to two cells above the authored surface (the rasterizer rounds a span's top up a cell, and rcBuildPolyMeshDetail
			// lifts its vertices another): every end Detour reads is lifted by one and a half CellHeights, so for a climb of at
			// least one cell (the bake refuses a smaller step) a start on the walkable surface passes with half a cell to spare
			// and cannot tie, and MarkConnectedLinks measures each end's reach from there.
			DetourLinks links;
			links.Lift = 1.5f * source.CellHeight;
			for (const NavMeshTileLink& link : tile.Links)
				links.Add(link.Start, link.End, link);
			for (const NavMeshTileLink& link : tile.Links)
			{
				const bool landsInside = link.End.x >= tile.BoundsMin.x && link.End.x < tile.BoundsMax.x && link.End.z >= tile.BoundsMin.z && link.End.z < tile.BoundsMax.z;
				if (!landsInside)
					links.Add(link.End, link.Start, link);
			}
			for (int64_t z = int64_t{ tile.Z } - 1; z <= int64_t{ tile.Z } + 1; ++z)
			{
				for (int64_t x = int64_t{ tile.X } - 1; x <= int64_t{ tile.X } + 1; ++x)
				{
					if (x == tile.X && z == tile.Z)
						continue;
					if (const std::optional<size_t> neighbour = FindTile(source, x, z))
					{
						for (const NavMeshTileLink& link : source.Tiles[*neighbour].Links)
							links.Add(link.Start, link.End, link);
					}
				}
			}
			return links;
		}

		// Detour's data of payload tile `index` of `source` (dtCreateNavMeshData), owned by the caller (dtFree).
		[[nodiscard]] Result<std::pair<unsigned char*, int>> CreateTileData(const NavMeshAgent& source, size_t index)
		{
			const NavMeshTile& tile = source.Tiles[index];
			const size_t polygonCount = tile.GetPolygonCount();
			const std::vector<unsigned short> flags(polygonCount, 1);
			const DetourLinks links = GatherDetourLinks(source, index);
			dtNavMeshCreateParams parameters{};
			parameters.verts = tile.Vertices.data();
			parameters.vertCount = static_cast<int>(tile.GetVertexCount());
			parameters.polys = tile.Polygons.data();
			parameters.polyFlags = flags.data();
			parameters.polyAreas = tile.Areas.data();
			parameters.polyCount = static_cast<int>(polygonCount);
			parameters.nvp = static_cast<int>(tile.VerticesPerPolygon);
			parameters.detailMeshes = tile.DetailMeshes.data();
			parameters.detailVerts = tile.DetailVertices.data();
			parameters.detailVertsCount = static_cast<int>(tile.DetailVertices.size() / 3);
			parameters.detailTris = tile.DetailTriangles.data();
			parameters.detailTriCount = static_cast<int>(tile.DetailTriangles.size() / 4);
			if (!links.Radii.empty())
			{
				parameters.offMeshConVerts = links.Vertices.data();
				parameters.offMeshConRad = links.Radii.data();
				parameters.offMeshConFlags = links.Flags.data();
				parameters.offMeshConAreas = links.Areas.data();
				parameters.offMeshConDir = links.Directions.data();
				parameters.offMeshConUserID = links.UserIds.data();
				parameters.offMeshConCount = static_cast<int>(links.Radii.size());
			}
			parameters.userId = static_cast<unsigned int>(index);
			parameters.tileX = tile.X;
			parameters.tileY = tile.Z;
			parameters.walkableHeight = source.Height;
			parameters.walkableRadius = source.Radius;
			parameters.walkableClimb = GetDetourClimb(source);
			for (int axis = 0; axis < 3; ++axis)
			{
				parameters.bmin[axis] = tile.BoundsMin[axis];
				parameters.bmax[axis] = tile.BoundsMax[axis];
			}
			parameters.cs = source.CellSize;
			parameters.ch = source.CellHeight;
			parameters.buildBvTree = true;

			// After ValidateNavMeshData, dtCreateNavMeshData fails only to allocate.
			unsigned char* data = nullptr;
			int size = 0;
			if (!dtCreateNavMeshData(&parameters, &data, &size))
				return MakeError(ErrorCode::OutOfMemory, "Detour could not allocate the navigation mesh of agent type '{}'", source.Name);
			return std::pair(data, size);
		}

		[[nodiscard]] Error MakeDetourError(dtStatus status, std::string_view agent)
		{
			if (dtStatusDetail(status, DT_OUT_OF_MEMORY))
				return Error(ErrorCode::OutOfMemory, std::format("Detour could not allocate the navigation mesh of agent type '{}'", agent));
			return Error(ErrorCode::Validation, std::format("Detour refused the navigation mesh of agent type '{}' (status {:#x})", agent, status));
		}

		// Marks in `agent.ConnectedLinks` (one entry per link of a table of `linkCount`) each link Detour joined at both ends:
		// a stored connection whose polygon links to a land polygon at its start (edge 0) and at its end (edge 1), whose start
		// polygon links back to it, and, bidirectional, whose end polygon does too, each end's land point (where Detour moved
		// the connection's vertex) within `reach` of the lifted end vertically. Detour checks the radius in XZ, but its search
		// clamps the vertical window to the tile's bounds, so it lands an end that hangs high above the tile's top polygons.
		void MarkConnectedLinks(NavigationWorld::Agent& agent, size_t linkCount, float reach)
		{
			agent.ConnectedLinks.assign(linkCount, 0);
			const dtNavMesh& mesh = *agent.Mesh;
			for (int slot = 0; slot < mesh.getMaxTiles(); ++slot)
			{
				const dtMeshTile* tile = mesh.getTile(slot);
				if (tile == nullptr || tile->header == nullptr)
					continue;
				const dtPolyRef base = mesh.getPolyRefBase(tile);
				for (int connection = 0; connection < tile->header->offMeshConCount; ++connection)
				{
					const dtOffMeshConnection& link = tile->offMeshCons[connection];
					const dtPolyRef self = base | static_cast<dtPolyRef>(link.poly);
					const dtPoly& poly = tile->polys[link.poly];
					dtPolyRef start = 0;
					dtPolyRef end = 0;
					for (unsigned int next = poly.firstLink; next != DT_NULL_LINK; next = tile->links[next].next)
					{
						const dtLink& candidate = tile->links[next];
						if (candidate.edge == 0)
							start = candidate.ref;
						else if (candidate.edge == 1)
							end = candidate.ref;
					}
					const float startLand = tile->verts[poly.verts[0] * 3 + 1];
					const float endLand = tile->verts[poly.verts[1] * 3 + 1];
					const bool reached = std::abs(link.pos[1] - startLand) <= reach && std::abs(link.pos[4] - endLand) <= reach;
					const bool joined = start != 0 && end != 0 && reached && Utils::HasLinkTo(mesh, start, self)
						&& ((link.flags & DT_OFFMESH_CON_BIDIR) == 0 || Utils::HasLinkTo(mesh, end, self));
					if (joined && link.userId < linkCount)
						agent.ConnectedLinks[link.userId] = 1;
				}
			}
		}

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3E): the nodes a gridded agent type's A* can take, its node
		// pool: Detour's findPath keeps one node per polygon and the tile side it entered it across (its node state, a border
		// link's side / 2, 0 inside a tile), so one per polygon of every tile (off-mesh connections included) and one more per
		// polygon and other side a border link enters it across; at least MaxNavigationQueryNodes, so a mesh whose search
		// never ran out keeps its pool, and at most MaxNavigationPoolNodes. A search that completed under the smaller pool
		// is the same under the larger: Detour allocates nodes in order and finds one by its polygon and state.
		[[nodiscard]] uint32_t CountSearchNodes(const dtNavMesh& mesh)
		{
			size_t polygons = 0;
			std::vector<uint64_t> entered;
			for (int slot = 0; slot < mesh.getMaxTiles(); ++slot)
			{
				const dtMeshTile* tile = mesh.getTile(slot);
				if (tile == nullptr || tile->header == nullptr)
					continue;
				polygons += static_cast<size_t>(tile->header->polyCount);
				for (int polygon = 0; polygon < tile->header->polyCount; ++polygon)
				{
					for (unsigned int next = tile->polys[polygon].firstLink; next != DT_NULL_LINK; next = tile->links[next].next)
					{
						const dtLink& link = tile->links[next];
						if (link.ref != 0 && link.side != 0xff && (link.side >> 1) != 0)
							entered.push_back((static_cast<uint64_t>(link.ref) << 8) | static_cast<uint64_t>(link.side >> 1));
					}
				}
			}
			std::sort(entered.begin(), entered.end());
			entered.erase(std::unique(entered.begin(), entered.end()), entered.end());
			const size_t nodes = polygons + entered.size();
			return static_cast<uint32_t>(std::clamp(nodes, size_t{ MaxNavigationQueryNodes }, size_t{ MaxNavigationPoolNodes }));
		}

		// Builds `agent`'s Detour mesh and query from `source` (validated, with tiles): a version 1 mesh's one ungridded tile
		// through the single-tile init, as engine 0.9.0 did (its own origin and width, so the same references); a gridded
		// mesh's tiles on the world grid (origin 0, tiles W wide, the payload's tile count and largest tile's polygons and links,
		// which Detour rounds up to powers of two for its reference bits), added in payload order.
		[[nodiscard]] Status BuildDetourMesh(const NavMeshAgent& source, size_t linkCount, NavigationWorld::Agent& agent)
		{
			agent.Mesh = dtAllocNavMesh();
			if (agent.Mesh == nullptr)
				return MakeError(ErrorCode::OutOfMemory, "Detour could not allocate the navigation mesh of agent type '{}'", source.Name);
			dtNavMesh& mesh = *agent.Mesh;
			if (!source.IsGridded())
			{
				ENGINE_TRY_ASSIGN(const auto created, CreateTileData(source, 0));
				// With DT_TILE_FREE_DATA the mesh owns the data once its tile is added; a failed init leaves it with the caller.
				const dtStatus initialized = mesh.init(created.first, created.second, DT_TILE_FREE_DATA);
				if (dtStatusFailed(initialized))
				{
					dtFree(created.first);
					return std::unexpected(MakeDetourError(initialized, source.Name));
				}
				const dtMeshTile* tile = std::as_const(mesh).getTile(0);
				ENGINE_CORE_VERIFY(tile != nullptr, "Detour's single tile exists after init");
				AddTileBookkeeping(agent, mesh, *tile, source.Tiles[0], true);
			}
			else
			{
				size_t largest = 0;
				for (const NavMeshTile& tile : source.Tiles)
					largest = std::max(largest, tile.GetPolygonCount() + tile.Links.size());
				dtNavMeshParams parameters{};
				const float width = static_cast<float>(GetNavTileWidth(source.CellSize));
				parameters.tileWidth = width;
				parameters.tileHeight = width;
				parameters.maxTiles = static_cast<int>(source.Tiles.size());
				parameters.maxPolys = static_cast<int>(largest);
				const dtStatus initialized = mesh.init(&parameters);
				if (dtStatusFailed(initialized))
					return std::unexpected(MakeDetourError(initialized, source.Name));
				for (size_t index = 0; index < source.Tiles.size(); ++index)
				{
					ENGINE_TRY_ASSIGN(const auto created, CreateTileData(source, index));
					const dtStatus status = mesh.addTile(created.first, created.second, DT_TILE_FREE_DATA, 0, nullptr);
					if (dtStatusFailed(status))
					{
						dtFree(created.first);
						return std::unexpected(MakeDetourError(status, source.Name));
					}
				}
				// The bookkeeping after every tile is joined (the tiles' links do not change their ground polygons).
				for (size_t index = 0; index < source.Tiles.size(); ++index)
				{
					const NavMeshTile& tile = source.Tiles[index];
					const dtMeshTile* built = mesh.getTileAt(tile.X, tile.Z, 0);
					ENGINE_CORE_VERIFY(built != nullptr, "Detour holds every tile of the payload");
					AddTileBookkeeping(agent, mesh, *built, tile, index == 0);
				}
			}
			// RandomPoint's order by lowest height, ties in polygon order.
			agent.PolygonsByHeight.resize(agent.LowestHeights.size());
			for (size_t polygon = 0; polygon < agent.PolygonsByHeight.size(); ++polygon)
				agent.PolygonsByHeight[polygon] = static_cast<uint32_t>(polygon);
			std::stable_sort(agent.PolygonsByHeight.begin(), agent.PolygonsByHeight.end(), [&agent](uint32_t a, uint32_t b)
			{
				return agent.LowestHeights[a] < agent.LowestHeights[b];
			});
			double total = 0.0;
			for (const uint32_t polygon : agent.PolygonsByHeight)
			{
				agent.SortedHeights.push_back(agent.LowestHeights[polygon]);
				total += agent.Areas[polygon];
				agent.CumulativeAreasByHeight.push_back(total);
			}
			agent.Filter.Bind(agent.LowestHeights, agent.FirstPolygons);
			// A link's ends reach the climb Detour reads (GetDetourClimb) and a cell vertically: a land point lies between the
			// authored surface and a cell above it, so a surface end lifted one and a half cells lies within one and a half
			// cells of it.
			MarkConnectedLinks(agent, linkCount, GetDetourClimb(source) + source.CellHeight);

			agent.Query = dtAllocNavMeshQuery();
			const uint32_t nodes = source.IsGridded() ? CountSearchNodes(*agent.Mesh) : MaxNavigationQueryNodes;
			if (agent.Query == nullptr || dtStatusFailed(agent.Query->init(agent.Mesh, static_cast<int>(nodes))))
				return MakeError(ErrorCode::OutOfMemory, "Detour could not allocate the navigation query of agent type '{}'", source.Name);
			agent.Corridor.resize(MaxNavigationPathPolygons);
			agent.Reached.assign(static_cast<size_t>(agent.PolygonCount), 0);
			return {};
		}

		// The point of `agent`'s surface nearest to `position` within `maxDistance` (NavigationWorld::FindClosestPoint), with
		// its polygon. The search box is clipped to the mesh's bounds before Detour sees it.
		[[nodiscard]] std::optional<Utils::NavigationSurfacePoint> FindNearest(const NavigationWorld::Agent& agent, const glm::vec3& position, float maxDistance)
		{
			if (agent.Query == nullptr)
				return std::nullopt;
			const glm::vec3 low = glm::max(position - glm::vec3(maxDistance), agent.BoundsMin);
			const glm::vec3 high = glm::min(position + glm::vec3(maxDistance), agent.BoundsMax);
			if (glm::any(glm::greaterThan(low, high)))
				return std::nullopt;
			const glm::vec3 center = (low + high) * 0.5f;
			const glm::vec3 halfExtents = (high - low) * 0.5f;
			Utils::NearestPolygonQuery nearest(*agent.Query, position);
			if (dtStatusFailed(agent.Query->queryPolygons(&center.x, &halfExtents.x, &agent.Filter, &nearest)))
				return std::nullopt;
			if (nearest.GetNearest().Ref == 0 || nearest.GetDistanceSquared() > maxDistance * maxDistance)
				return std::nullopt;
			return nearest.GetNearest();
		}

		// `polygon`'s point closest to `position`, on the detail surface (Detour's closestPointOnPoly); `position` itself
		// when Detour refuses the reference (never for the mesh's own polygons).
		[[nodiscard]] glm::vec3 ClosestPointOnPolygon(const NavigationWorld::Agent& agent, dtPolyRef polygon, const glm::vec3& position)
		{
			float closest[3] = {};
			if (dtStatusFailed(agent.Query->closestPointOnPoly(polygon, &position.x, closest, nullptr)))
				return position;
			return Utils::ToVector(closest);
		}

		// A uniform point of `polygon` (two draws: s, then t), lifted onto its detail surface.
		[[nodiscard]] glm::vec3 DrawPointInPolygon(const NavigationWorld::Agent& agent, dtPolyRef polygon, Random& random)
		{
			const dtMeshTile* tile = nullptr;
			const dtPoly* poly = nullptr;
			agent.Mesh->getTileAndPolyByRefUnsafe(polygon, &tile, &poly);
			float vertices[DT_VERTS_PER_POLYGON * 3] = {};
			float areas[DT_VERTS_PER_POLYGON] = {};
			const int count = poly->vertCount;
			for (int corner = 0; corner < count; ++corner)
				dtVcopy(&vertices[corner * 3], &tile->verts[poly->verts[corner] * 3]);
			const float s = random.NextFloat();
			const float t = random.NextFloat();
			float point[3] = {};
			dtRandomPointInConvexPoly(vertices, count, areas, s, t, point);
			return ClosestPointOnPolygon(agent, polygon, Utils::ToVector(point));
		}

		// The index of the entry of `cumulative` (non-decreasing, its last entry `total` > 0) that a draw of `random` picks:
		// the first whose running sum exceeds NextDouble() * total, so an entry that adds nothing is never picked.
		[[nodiscard]] size_t PickByArea(const std::vector<double>& cumulative, Random& random)
		{
			const double total = cumulative.back();
			const double target = random.NextDouble() * total;
			size_t index = static_cast<size_t>(std::upper_bound(cumulative.begin(), cumulative.end(), target) - cumulative.begin());
			if (index < cumulative.size())
				return index;
			// The product rounded up to the total: the last entry that adds area.
			index = cumulative.size() - 1;
			while (index > 0 && cumulative[index - 1] == cumulative[index])
				--index;
			return index;
		}

		// PickByArea over the entries of `cumulative` from `first` on (their area, the running sum less the one before
		// `first`, greater than 0): one NextDouble, then the first entry whose running sum exceeds it.
		[[nodiscard]] size_t PickByAreaFrom(const std::vector<double>& cumulative, size_t first, Random& random)
		{
			const double below = first == 0 ? 0.0 : cumulative[first - 1];
			const double target = below + random.NextDouble() * (cumulative.back() - below);
			size_t index = static_cast<size_t>(std::upper_bound(cumulative.begin() + static_cast<std::ptrdiff_t>(first), cumulative.end(), target) - cumulative.begin());
			if (index < cumulative.size())
				return index;
			index = cumulative.size() - 1;
			while (index > first && cumulative[index - 1] == cumulative[index])
				--index;
			return index;
		}

	}

	namespace {

		// M62 (decision 3E): an obstacle's footprint grown by `radius`, a convex polygon counter-clockwise in (x, z) as Detour's
		// polygons: a box's four corners, or the octagon circumscribing a cylinder's grown circle.
		[[nodiscard]] std::vector<glm::vec2> GetGrownOutline(const NavigationObstacle& obstacle, float radius)
		{
			if (obstacle.Shape == NavigationObstacleShape::Box)
			{
				const glm::vec2 alongX = obstacle.AxisX * (obstacle.HalfExtents.x + radius);
				const glm::vec2 alongZ = obstacle.AxisZ * (obstacle.HalfExtents.y + radius);
				return { obstacle.Center - alongX - alongZ, obstacle.Center + alongX - alongZ, obstacle.Center + alongX + alongZ,
					obstacle.Center - alongX + alongZ };
			}
			// The vertices at (radius + the cylinder's) / cos(22.5 degrees) from the centre, every 45 degrees.
			constexpr float Secant = 1.0823922f;
			constexpr float Diagonal = 0.70710678f;
			const float reach = (obstacle.Radius + radius) * Secant;
			constexpr std::array<glm::vec2, 8> Directions = { glm::vec2(1.0f, 0.0f), glm::vec2(Diagonal, Diagonal), glm::vec2(0.0f, 1.0f),
				glm::vec2(-Diagonal, Diagonal), glm::vec2(-1.0f, 0.0f), glm::vec2(-Diagonal, -Diagonal), glm::vec2(0.0f, -1.0f), glm::vec2(Diagonal, -Diagonal) };
			std::vector<glm::vec2> outline;
			outline.reserve(Directions.size());
			for (const glm::vec2& direction : Directions)
				outline.push_back(obstacle.Center + direction * reach);
			return outline;
		}

		// Whether `point` lies strictly inside the obstacle's own footprint in XZ: a box's rectangle at its half extents, a
		// cylinder's circle at its radius.
		[[nodiscard]] bool IsInsideFootprint(const NavigationObstacle& obstacle, const glm::vec2& point)
		{
			const glm::vec2 offset = point - obstacle.Center;
			if (obstacle.Shape == NavigationObstacleShape::Box)
				return std::abs(glm::dot(offset, obstacle.AxisX)) < obstacle.HalfExtents.x && std::abs(glm::dot(offset, obstacle.AxisZ)) < obstacle.HalfExtents.y;
			return glm::dot(offset, offset) < obstacle.Radius * obstacle.Radius;
		}

		// The edge of the convex counter-clockwise `outline` nearest `point`, which lies on or inside it: the edge of the
		// largest signed distance (none is positive), the first of equals.
		[[nodiscard]] size_t GetNearestEdge(const std::vector<glm::vec2>& outline, const glm::vec2& point)
		{
			size_t nearest = 0;
			float best = -std::numeric_limits<float>::infinity();
			for (size_t edge = 0; edge < outline.size(); ++edge)
			{
				const glm::vec2 start = outline[edge];
				const glm::vec2 side = outline[(edge + 1) % outline.size()] - start;
				const float distance = glm::dot(glm::vec2(side.y, -side.x), point - start) / glm::length(side);
				if (distance > best)
				{
					best = distance;
					nearest = edge;
				}
			}
			return nearest;
		}

		// The edges by which the segment from `a` to `b` enters and leaves the convex counter-clockwise `outline` of `obstacle`
		// (Cyrus-Beck). An end on or inside the outline but outside the obstacle's own footprint (an agent narrower than its
		// agent type, a path re-planned from a way round) counts as entering, or leaving, through the outline's edge nearest it
		// (the W62.2 review, finding 1). nullopt when the segment misses or grazes the outline, enters and leaves it by the same
		// edge, or has an end inside the footprint itself (an agent standing in the obstacle, or carrying it).
		struct OutlineCrossing
		{
			size_t Enter = 0;
			size_t Leave = 0;
		};

		[[nodiscard]] std::optional<OutlineCrossing> CrossOutline(const std::vector<glm::vec2>& outline, const NavigationObstacle& obstacle, const glm::vec2& a,
			const glm::vec2& b)
		{
			constexpr float Graze = 1.0e-4f;
			if (IsInsideFootprint(obstacle, a) || IsInsideFootprint(obstacle, b))
				return std::nullopt;
			const glm::vec2 along = b - a;
			float enter = 0.0f;
			float leave = 1.0f;
			std::optional<size_t> enterEdge;
			std::optional<size_t> leaveEdge;
			bool startsInside = true;
			bool endsInside = true;
			for (size_t edge = 0; edge < outline.size(); ++edge)
			{
				const glm::vec2 start = outline[edge];
				const glm::vec2 side = outline[(edge + 1) % outline.size()] - start;
				const glm::vec2 outward(side.y, -side.x);
				const float denominator = glm::dot(outward, along);
				const float numerator = glm::dot(outward, a - start);
				startsInside = startsInside && numerator <= 0.0f;
				endsInside = endsInside && glm::dot(outward, b - start) <= 0.0f;
				if (denominator == 0.0f)
				{
					if (numerator >= 0.0f)
						return std::nullopt; // parallel to the edge, outside it or on it
					continue;
				}
				const float at = -numerator / denominator;
				if (denominator < 0.0f)
				{
					if (at > enter)
					{
						enter = at;
						enterEdge = edge;
					}
				}
				else if (at < leave)
				{
					leave = at;
					leaveEdge = edge;
				}
			}
			if (!enterEdge.has_value() && startsInside)
				enterEdge = GetNearestEdge(outline, a);
			if (!leaveEdge.has_value() && endsInside)
				leaveEdge = GetNearestEdge(outline, b);
			if (!enterEdge.has_value() || !leaveEdge.has_value() || *enterEdge == *leaveEdge || leave - enter <= Graze)
				return std::nullopt;
			return OutlineCrossing{ .Enter = *enterEdge, .Leave = *leaveEdge };
		}

		// One way round `outline` for a segment that enters it by edge `enter` and leaves by edge `leave`: forward, the vertices
		// from the end of the entering edge to the start of the leaving one; else backward, from the start of the entering edge
		// to the end of the leaving one.
		[[nodiscard]] std::vector<glm::vec2> GetWayRound(const std::vector<glm::vec2>& outline, size_t enter, size_t leave, bool forward)
		{
			const size_t count = outline.size();
			std::vector<glm::vec2> way;
			if (forward)
			{
				for (size_t vertex = (enter + 1) % count;; vertex = (vertex + 1) % count)
				{
					way.push_back(outline[vertex]);
					if (vertex == leave)
						break;
				}
			}
			else
			{
				for (size_t vertex = enter;; vertex = (vertex + count - 1) % count)
				{
					way.push_back(outline[vertex]);
					if (vertex == (leave + 1) % count)
						break;
				}
			}
			return way;
		}

		[[nodiscard]] float GetWayLength(const glm::vec2& from, const std::vector<glm::vec2>& way, const glm::vec2& to)
		{
			float length = glm::length(way.front() - from) + glm::length(to - way.back());
			for (size_t corner = 1; corner < way.size(); ++corner)
				length += glm::length(way[corner] - way[corner - 1]);
			return length;
		}

	}

	// M62 (decision 3E): the detours of `path` (agent type `agentIndex`, at most `maxCorners` corners) round `options`'
	// obstacles, in their order: each segment that is not a link crossing and that crosses an obstacle's grown footprint, its
	// vertical span overlapping the segment's (an end within the grown footprint but outside the obstacle's own counts as
	// crossing it there, CrossOutline), takes the shorter way round whose corners lie on the mesh (each the closest point
	// within NavigationEndpointSearchDistance, within NavigationDetourCornerTolerance of the corner in XZ) and whose segments
	// a Raycast finds clear, else the other way, else stays. The new corners shift the crossings after them.
	void NavigationWorld::DetourObstacles(size_t agentIndex, NavigationPath& path, size_t maxCorners, const NavigationQueryOptions& options)
	{
		const NavigationAgentType& type = m_Agents[agentIndex]->Type;
		const NavigationQueryOptions walk{ .MinY = options.MinY };
		uint32_t detours = 0;
		for (const NavigationObstacle& obstacle : options.Obstacles)
		{
			if (detours >= MaxNavigationObstacleDetours)
				return;
			const std::vector<glm::vec2> outline = GetGrownOutline(obstacle, type.Radius);
			for (size_t segment = 0; segment + 1 < path.Corners.size() && detours < MaxNavigationObstacleDetours; ++segment)
			{
				const bool link = std::any_of(path.Crossings.begin(), path.Crossings.end(), [segment](const NavigationLinkCrossing& crossing)
				{
					return crossing.Corner == segment;
				});
				if (link)
					continue;
				const glm::vec3 from = path.Corners[segment];
				const glm::vec3 to = path.Corners[segment + 1];
				const float low = std::min(from.y, to.y);
				const float high = std::max(from.y, to.y) + type.Height;
				if (obstacle.MaxY < low || obstacle.MinY > high)
					continue;
				const glm::vec2 a(from.x, from.z);
				const glm::vec2 b(to.x, to.z);
				const std::optional<OutlineCrossing> crossing = CrossOutline(outline, obstacle, a, b);
				if (!crossing.has_value())
					continue;
				std::array<std::vector<glm::vec2>, 2> ways = { GetWayRound(outline, crossing->Enter, crossing->Leave, true),
					GetWayRound(outline, crossing->Enter, crossing->Leave, false) };
				// An end on a vertex of the outline is not a corner of its own way.
				for (std::vector<glm::vec2>& way : ways)
				{
					std::erase_if(way, [a, b](const glm::vec2& corner)
					{
						return corner == a || corner == b;
					});
				}
				// An end on the vertex the entering and leaving edges share: the leg already runs outside that corner, so it keeps no
				// detour (the W62.3 review, finding 1).
				if (ways[0].empty() || ways[1].empty())
					continue;
				if (GetWayLength(a, ways[1], b) < GetWayLength(a, ways[0], b))
					std::swap(ways[0], ways[1]);
				for (const std::vector<glm::vec2>& way : ways)
				{
					if (path.Corners.size() + way.size() > maxCorners)
						continue;
					// Each corner lifted onto the mesh at the height of the segment where it lies across it.
					std::vector<glm::vec3> corners;
					const glm::vec2 run = b - a;
					const float runLength = glm::dot(run, run);
					for (const glm::vec2& corner : way)
					{
						const float at = runLength > 0.0f ? std::clamp(glm::dot(corner - a, run) / runLength, 0.0f, 1.0f) : 0.0f;
						const glm::vec3 guess(corner.x, from.y + (to.y - from.y) * at, corner.y);
						if (!Utils::IsNavigationQueryPosition(guess))
							break;
						const std::optional<glm::vec3> lifted = FindClosestPoint(agentIndex, guess, NavigationEndpointSearchDistance, walk);
						if (!lifted.has_value() || glm::length(glm::vec2(lifted->x - corner.x, lifted->z - corner.y)) > Utils::NavigationDetourCornerTolerance)
							break;
						corners.push_back(*lifted);
					}
					if (corners.size() != way.size())
						continue;
					bool clear = true;
					glm::vec3 previous = from;
					for (size_t corner = 0; corner <= corners.size() && clear; ++corner)
					{
						const glm::vec3 next = corner < corners.size() ? corners[corner] : to;
						const std::optional<NavigationRaycast> ray = Raycast(agentIndex, previous, next, walk);
						clear = ray.has_value() && ray->Clear;
						previous = next;
					}
					if (!clear)
						continue;
					path.Corners.insert(path.Corners.begin() + static_cast<std::ptrdiff_t>(segment + 1), corners.begin(), corners.end());
					for (NavigationLinkCrossing& shifted : path.Crossings)
					{
						if (shifted.Corner > segment)
							shifted.Corner += corners.size();
					}
					segment += corners.size();
					++detours;
					break;
				}
			}
		}
	}

	NavigationWorld::NavigationWorld(ConstructionKey /*key*/)
	{
	}

	NavigationWorld::~NavigationWorld() = default;

	Result<Scope<NavigationWorld>> NavigationWorld::Create(const NavMeshData& mesh)
	{
		ENGINE_CORE_ASSERT(IsNavigationRuntimeInitialized(), "NavigationWorld::Create needs the process context's Navigation step");
		ENGINE_TRY(WithContext(ValidateNavMeshData(mesh), "while building the navigation world"));
		Scope<NavigationWorld> world = CreateScope<NavigationWorld>(ConstructionKey{});
		world->m_Links = mesh.Links;
		world->m_Agents.reserve(mesh.Agents.size());
		for (const NavMeshAgent& source : mesh.Agents)
		{
			Scope<Agent> agent = CreateScope<Agent>();
			agent->Type = NavigationAgentType{ .Name = source.Name, .Radius = source.Radius, .Height = source.Height, .MaxSlope = source.MaxSlope, .MaxStep = source.MaxStep };
			agent->Gridded = source.IsGridded();
			agent->ConnectedLinks.assign(mesh.Links.size(), 0);
			for (size_t cost = 0; cost < mesh.AreaCosts.size(); ++cost)
				agent->Filter.setAreaCost(static_cast<int>(1 + cost), mesh.AreaCosts[cost]);
			if (!source.Tiles.empty())
				ENGINE_TRY(WithContext(BuildDetourMesh(source, mesh.Links.size(), *agent), "while building the navigation world"));
			world->m_Agents.push_back(std::move(agent));
		}
		return world;
	}

	size_t NavigationWorld::GetAgentCount() const
	{
		return m_Agents.size();
	}

	std::string_view NavigationWorld::GetAgentName(size_t agent) const
	{
		return GetAgentType(agent).Name;
	}

	const NavigationAgentType& NavigationWorld::GetAgentType(size_t agent) const
	{
		ENGINE_CORE_ASSERT(agent < m_Agents.size(), "Navigation agent index {} of {}", agent, m_Agents.size());
		return m_Agents[agent]->Type;
	}

	std::optional<size_t> NavigationWorld::FindAgent(std::string_view name) const
	{
		for (size_t index = 0; index < m_Agents.size(); ++index)
			if (m_Agents[index]->Type.Name == name)
				return index;
		return std::nullopt;
	}

	size_t NavigationWorld::GetLinkCount() const
	{
		return m_Links.size();
	}

	const NavMeshLink& NavigationWorld::GetLink(uint32_t link) const
	{
		ENGINE_CORE_ASSERT(link < m_Links.size(), "Navigation link {} of {}", link, m_Links.size());
		return m_Links[link];
	}

	bool NavigationWorld::IsLinkConnected(size_t agent, uint32_t link) const
	{
		ENGINE_CORE_ASSERT(agent < m_Agents.size(), "Navigation agent index {} of {}", agent, m_Agents.size());
		ENGINE_CORE_ASSERT(link < m_Links.size(), "Navigation link {} of {}", link, m_Links.size());
		return m_Agents[agent]->ConnectedLinks[link] != 0;
	}

	std::optional<NavigationPath> NavigationWorld::FindPath(size_t agentIndex, const glm::vec3& from, const glm::vec3& to, size_t maxCorners,
		const NavigationQueryOptions& options)
	{
		ENGINE_CORE_ASSERT(agentIndex < m_Agents.size(), "Navigation agent index {} of {}", agentIndex, m_Agents.size());
		ENGINE_CORE_ASSERT(Utils::IsNavigationQueryPosition(from) && Utils::IsNavigationQueryPosition(to), "FindPath's ends are finite and in range");
		ENGINE_CORE_ASSERT(maxCorners >= 1, "FindPath returns at least one corner");
		ENGINE_CORE_ASSERT(Utils::IsQueryOptions(options), "FindPath's MinY is finite and in range");
		Agent& agent = *m_Agents[agentIndex];
		agent.Filter.SetMinY(options.MinY);
		const std::optional<Utils::NavigationSurfacePoint> start = FindNearest(agent, from, NavigationEndpointSearchDistance);
		if (!start.has_value())
			return std::nullopt;
		const std::optional<Utils::NavigationSurfacePoint> goal = FindNearest(agent, to, NavigationEndpointSearchDistance);
		if (!goal.has_value())
			return std::nullopt;

		int corridorSize = 0;
		const dtStatus searched = agent.Query->findPath(start->Ref, goal->Ref, &start->Point.x, &goal->Point.x, &agent.Filter, agent.Corridor.data(), &corridorSize,
			static_cast<int>(agent.Corridor.size()));
		if (dtStatusFailed(searched) || corridorSize <= 0)
			return std::nullopt;
		bool complete = agent.Corridor[static_cast<size_t>(corridorSize) - 1] == goal->Ref && !dtStatusDetail(searched, DT_PARTIAL_RESULT);
		// M62 (decision 3E): the search ran out of its node pool, or the corridor of its polygons, before the goal.
		const bool searchCut = !complete && (dtStatusDetail(searched, DT_OUT_OF_NODES) || dtStatusDetail(searched, DT_BUFFER_TOO_SMALL));
		// An unreachable goal (or a search cut by a cap): the corridor's last polygon is the closest to it reached.
		const glm::vec3 end = complete ? goal->Point : ClosestPointOnPolygon(agent, agent.Corridor[static_cast<size_t>(corridorSize) - 1], goal->Point);

		// One corner more than the cap (ADR 0079 decision 1, item 1(a)): Detour stops at a full buffer before it flags the
		// corner that filled it as the end when the end coincides with it (a goal at the start, under a cap of 1), so a path
		// within the cap ends with the corner Detour flags as its end, and a longer one is cut at the cap below. The first
		// corners are the same whatever the buffer (Detour only merges an equal point into the last one).
		const size_t capacity = maxCorners + 1;
		std::vector<float> corners(capacity * 3);
		std::vector<unsigned char> flags(capacity);
		std::vector<dtPolyRef> entered(capacity);
		int found = 0;
		const dtStatus straightened = agent.Query->findStraightPath(&start->Point.x, &end.x, agent.Corridor.data(), corridorSize, corners.data(), flags.data(),
			entered.data(), &found, static_cast<int>(capacity), 0);
		if (dtStatusFailed(straightened) || found <= 0)
			return std::nullopt;
		const int cornerCount = std::min(found, static_cast<int>(maxCorners));

		NavigationPath path;
		path.Corners.reserve(static_cast<size_t>(cornerCount));
		for (int corner = 0; corner < cornerCount; ++corner)
		{
			path.Corners.push_back(Utils::ToVector(&corners[static_cast<size_t>(corner) * 3]));
			// A corner that starts an off-mesh link (M51): the link's table entry by its connection's user id; listed only when
			// its end, the next corner, is on the path too.
			if ((flags[static_cast<size_t>(corner)] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) == 0 || corner + 1 >= cornerCount)
				continue;
			const dtOffMeshConnection* link = agent.Mesh->getOffMeshConnectionByRef(entered[static_cast<size_t>(corner)]);
			if (link != nullptr && link->userId < m_Links.size())
				path.Crossings.push_back(NavigationLinkCrossing{ .Corner = static_cast<size_t>(corner), .Link = link->userId });
		}
		if (!agent.Gridded)
		{
			// A version 1 mesh answers as engine 0.9.0 does (ADR 0070 decision 12, its query digest): Detour reports a full
			// corner buffer even when the corner that filled it is the end (the review of W30.2), so the path reaches its goal
			// when its last corner is the goal's point as Detour returned it.
			path.Complete = complete && path.Corners.back() == end;
			path.Cut = !path.Complete && (searchCut || found > cornerCount);
			if (!options.Obstacles.empty())
				DetourObstacles(agentIndex, path, maxCorners, options);
			return path;
		}
		// ADR 0079 decision 1, item 1(a): Detour clamps the ends onto their polygons (closestPointOnPolyBoundary), and its
		// point-in-polygon test can put an end on a polygon's edge, every point of a tile's border among them, outside, moving
		// it onto the coarse edge between the polygon's vertices, off the detail surface. So the corner Detour flags as the
		// start takes the start's point on the surface, the corner it flags as the end (the last of a path within the cap)
		// takes `end`, and the path reaches its goal when Detour ended it at the goal's polygon. Interior ends come back from
		// Detour as given, so their corners do not change; a crossing's corners (Detour flags a link's start as a link's) keep
		// Detour's points.
		if ((flags[0] & DT_STRAIGHTPATH_START) != 0)
			path.Corners.front() = start->Point;
		const bool ended = (flags[static_cast<size_t>(cornerCount) - 1] & DT_STRAIGHTPATH_END) != 0;
		if (ended)
			path.Corners.back() = end;
		path.Complete = complete && ended;
		// M62: a cap cut it, the search's or the corners' (Detour found more corners than the cap keeps).
		path.Cut = !path.Complete && (searchCut || found > cornerCount);
		if (!options.Obstacles.empty())
			DetourObstacles(agentIndex, path, maxCorners, options);
		return path;
	}

	std::optional<glm::vec3> NavigationWorld::FindClosestPoint(size_t agentIndex, const glm::vec3& position, float maxDistance, const NavigationQueryOptions& options)
	{
		ENGINE_CORE_ASSERT(agentIndex < m_Agents.size(), "Navigation agent index {} of {}", agentIndex, m_Agents.size());
		ENGINE_CORE_ASSERT(Utils::IsNavigationQueryPosition(position), "FindClosestPoint's position is finite and in range");
		ENGINE_CORE_ASSERT(maxDistance > 0.0f && maxDistance <= MaxNavigationSearchDistance, "FindClosestPoint's distance is in range");
		ENGINE_CORE_ASSERT(Utils::IsQueryOptions(options), "FindClosestPoint's MinY is finite and in range");
		Agent& agent = *m_Agents[agentIndex];
		agent.Filter.SetMinY(options.MinY);
		const std::optional<Utils::NavigationSurfacePoint> nearest = FindNearest(agent, position, maxDistance);
		if (!nearest.has_value())
			return std::nullopt;
		return nearest->Point;
	}

	std::optional<NavigationRaycast> NavigationWorld::Raycast(size_t agentIndex, const glm::vec3& from, const glm::vec3& to, const NavigationQueryOptions& options)
	{
		ENGINE_CORE_ASSERT(agentIndex < m_Agents.size(), "Navigation agent index {} of {}", agentIndex, m_Agents.size());
		ENGINE_CORE_ASSERT(Utils::IsNavigationQueryPosition(from) && Utils::IsNavigationQueryPosition(to), "Raycast's ends are finite and in range");
		ENGINE_CORE_ASSERT(Utils::IsQueryOptions(options), "Raycast's MinY is finite and in range");
		Agent& agent = *m_Agents[agentIndex];
		agent.Filter.SetMinY(options.MinY);
		const std::optional<Utils::NavigationSurfacePoint> start = FindNearest(agent, from, NavigationEndpointSearchDistance);
		if (!start.has_value())
			return std::nullopt;

		// Detour's raycast walk (dtNavMeshQuery::raycast without costs), bounded: a line crosses a convex polygon once, so a
		// walk that would visit more polygons than the mesh holds is a cycle in crafted data, ended as a blocked walk.
		const glm::vec3 origin = start->Point;
		dtPolyRef current = start->Ref;
		float farthest = 0.0f;
		NavigationRaycast result;
		for (int visited = 1;; ++visited)
		{
			const dtMeshTile* tile = nullptr;
			const dtPoly* poly = nullptr;
			agent.Mesh->getTileAndPolyByRefUnsafe(current, &tile, &poly);
			float vertices[DT_VERTS_PER_POLYGON * 3] = {};
			const int count = poly->vertCount;
			for (int corner = 0; corner < count; ++corner)
				dtVcopy(&vertices[corner * 3], &tile->verts[poly->verts[corner] * 3]);
			float entering = 0.0f;
			float leaving = 0.0f;
			int enteringEdge = -1;
			int leavingEdge = -1;
			if (!dtIntersectSegmentPoly2D(&origin.x, &to.x, vertices, count, entering, leaving, enteringEdge, leavingEdge))
				break; // the walk cannot enter the polygon: it stops where it is
			farthest = std::max(farthest, leaving);
			if (leavingEdge == -1)
			{
				// The target lies inside the polygon.
				result.Clear = true;
				result.Fraction = 1.0f;
				result.Point = ClosestPointOnPolygon(agent, current, to);
				return result;
			}
			dtPolyRef next = 0;
			for (unsigned int link = poly->firstLink; link != DT_NULL_LINK; link = tile->links[link].next)
			{
				const dtLink& candidate = tile->links[link];
				if (static_cast<int>(candidate.edge) != leavingEdge)
					continue;
				const dtMeshTile* nextTile = nullptr;
				const dtPoly* nextPoly = nullptr;
				agent.Mesh->getTileAndPolyByRefUnsafe(candidate.ref, &nextTile, &nextPoly);
				// Detour's rules: never into an off-mesh link, only into a polygon the filter passes, and across a tile's border
				// only by the link whose part of the edge holds the crossing.
				if (nextPoly->getType() == DT_POLYTYPE_OFFMESH_CONNECTION || !agent.Filter.passFilter(candidate.ref, nextTile, nextPoly))
					continue;
				if (!Utils::IsCrossingInsideLink(candidate, &vertices[leavingEdge * 3], &vertices[((leavingEdge + 1) % count) * 3], origin, to, leaving))
					continue;
				next = candidate.ref;
				break;
			}
			if (next == 0)
			{
				// A wall: the leaving edge's horizontal normal, facing the walk.
				const float* a = &vertices[leavingEdge * 3];
				const float* b = &vertices[((leavingEdge + 1) % count) * 3];
				const float dx = b[0] - a[0];
				const float dz = b[2] - a[2];
				const float length = std::sqrt(dx * dx + dz * dz);
				if (length > 0.0f)
					result.Normal = glm::vec3(dz / length, 0.0f, -dx / length);
				break;
			}
			if (visited >= agent.PolygonCount)
				break;
			current = next;
		}
		result.Fraction = std::clamp(farthest, 0.0f, 1.0f);
		result.Point = ClosestPointOnPolygon(agent, current, origin + (to - origin) * result.Fraction);
		return result;
	}

	std::optional<glm::vec3> NavigationWorld::MoveAlongSurface(size_t agentIndex, const glm::vec3& from, const glm::vec3& to, const NavigationQueryOptions& options)
	{
		ENGINE_CORE_ASSERT(agentIndex < m_Agents.size(), "Navigation agent index {} of {}", agentIndex, m_Agents.size());
		ENGINE_CORE_ASSERT(Utils::IsNavigationQueryPosition(from) && Utils::IsNavigationQueryPosition(to), "MoveAlongSurface's ends are finite and in range");
		ENGINE_CORE_ASSERT(Utils::IsQueryOptions(options), "MoveAlongSurface's MinY is finite and in range");
		Agent& agent = *m_Agents[agentIndex];
		agent.Filter.SetMinY(options.MinY);
		const std::optional<Utils::NavigationSurfacePoint> start = FindNearest(agent, from, NavigationEndpointSearchDistance);
		if (!start.has_value())
			return std::nullopt;

		// Detour's walk keeps its polygons in its small node pool (64 nodes), so its path from the start's polygon to the end's
		// holds at most 64 and never fills a buffer one longer: the last polygon it lists holds the end.
		std::array<dtPolyRef, Utils::NavigationMoveVisitCapacity> visited{};
		int visitedCount = 0;
		float moved[3] = {};
		const dtStatus status = agent.Query->moveAlongSurface(start->Ref, &start->Point.x, &to.x, &agent.Filter, moved, visited.data(), &visitedCount,
			static_cast<int>(visited.size()));
		if (dtStatusFailed(status) || visitedCount <= 0)
			return start->Point;
		const dtPolyRef last = visited[static_cast<size_t>(visitedCount) - 1];
		glm::vec3 end = Utils::ToVector(moved);
		float height = 0.0f;
		if (dtStatusSucceed(agent.Query->getPolyHeight(last, &end.x, &height)))
		{
			end.y = height;
			return end;
		}
		// The end lies on the polygon's boundary, where Detour's point-in-polygon test fails: its closest point.
		return ClosestPointOnPolygon(agent, last, end);
	}

	std::optional<glm::vec3> NavigationWorld::FindRandomPoint(size_t agentIndex, Random& random, const NavigationQueryOptions& options)
	{
		ENGINE_CORE_ASSERT(agentIndex < m_Agents.size(), "Navigation agent index {} of {}", agentIndex, m_Agents.size());
		ENGINE_CORE_ASSERT(Utils::IsQueryOptions(options), "FindRandomPoint's MinY is finite and in range");
		Agent& agent = *m_Agents[agentIndex];
		agent.Filter.SetMinY(options.MinY);
		if (agent.Mesh == nullptr)
			return std::nullopt;
		if (!options.MinY.has_value())
		{
			if (agent.CumulativeAreas.back() <= 0.0)
				return std::nullopt;
			const size_t polygon = PickByArea(agent.CumulativeAreas, random);
			return DrawPointInPolygon(agent, Utils::GetPolygonRef(agent, polygon), random);
		}
		// The polygons at or above MinY: a suffix of the order by lowest height.
		const size_t first = static_cast<size_t>(std::lower_bound(agent.SortedHeights.begin(), agent.SortedHeights.end(), *options.MinY) - agent.SortedHeights.begin());
		if (first == agent.SortedHeights.size())
			return std::nullopt;
		const double below = first == 0 ? 0.0 : agent.CumulativeAreasByHeight[first - 1];
		if (agent.CumulativeAreasByHeight.back() - below <= 0.0)
			return std::nullopt;
		const size_t polygon = agent.PolygonsByHeight[PickByAreaFrom(agent.CumulativeAreasByHeight, first, random)];
		return DrawPointInPolygon(agent, Utils::GetPolygonRef(agent, polygon), random);
	}

	std::optional<glm::vec3> NavigationWorld::FindRandomPointAround(size_t agentIndex, const glm::vec3& center, float radius, Random& random,
		const NavigationQueryOptions& options)
	{
		ENGINE_CORE_ASSERT(agentIndex < m_Agents.size(), "Navigation agent index {} of {}", agentIndex, m_Agents.size());
		ENGINE_CORE_ASSERT(Utils::IsNavigationQueryPosition(center), "FindRandomPointAround's center is finite and in range");
		ENGINE_CORE_ASSERT(radius > 0.0f && radius <= MaxNavigationSearchDistance, "FindRandomPointAround's radius is in range");
		ENGINE_CORE_ASSERT(Utils::IsQueryOptions(options), "FindRandomPointAround's MinY is finite and in range");
		Agent& agent = *m_Agents[agentIndex];
		agent.Filter.SetMinY(options.MinY);
		const std::optional<Utils::NavigationSurfacePoint> start = FindNearest(agent, center, radius);
		if (!start.has_value())
			return std::nullopt;

		// The polygons reached from the start's across an edge within the radius, breadth first in Detour's link order, as
		// Detour's findRandomPointAroundCircle walks: never into an off-mesh link, and across a tile's border by the part of
		// the edge its link covers.
		const float radiusSquared = radius * radius;
		std::vector<uint8_t>& reachedFlags = agent.Reached;
		std::vector<dtPolyRef> reached{ start->Ref };
		std::vector<size_t> reachedIndices;
		{
			const dtMeshTile* tile = nullptr;
			const dtPoly* poly = nullptr;
			agent.Mesh->getTileAndPolyByRefUnsafe(start->Ref, &tile, &poly);
			reachedIndices.push_back(Utils::GetPolygonIndex(agent, *tile, *poly));
			reachedFlags[reachedIndices.back()] = 1;
		}
		for (size_t next = 0; next < reached.size(); ++next)
		{
			const dtMeshTile* tile = nullptr;
			const dtPoly* poly = nullptr;
			agent.Mesh->getTileAndPolyByRefUnsafe(reached[next], &tile, &poly);
			for (unsigned int link = poly->firstLink; link != DT_NULL_LINK; link = tile->links[link].next)
			{
				const dtLink& candidate = tile->links[link];
				if (candidate.ref == 0)
					continue;
				const dtMeshTile* neighbourTile = nullptr;
				const dtPoly* neighbourPoly = nullptr;
				agent.Mesh->getTileAndPolyByRefUnsafe(candidate.ref, &neighbourTile, &neighbourPoly);
				if (neighbourPoly->getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
					continue;
				const size_t neighbour = Utils::GetPolygonIndex(agent, *neighbourTile, *neighbourPoly);
				if (reachedFlags[neighbour] != 0)
					continue;
				float a[3] = {};
				float b[3] = {};
				Utils::GetLinkPortal(*tile, *poly, candidate, a, b);
				float along = 0.0f;
				if (dtDistancePtSegSqr2D(&center.x, a, b, along) > radiusSquared)
					continue;
				if (!agent.Filter.passFilter(candidate.ref, neighbourTile, neighbourPoly))
					continue;
				reachedFlags[neighbour] = 1;
				reached.push_back(candidate.ref);
				reachedIndices.push_back(neighbour);
			}
		}
		for (const size_t polygon : reachedIndices)
			reachedFlags[polygon] = 0;

		std::vector<double> cumulative;
		cumulative.reserve(reached.size());
		double total = 0.0;
		for (const size_t polygon : reachedIndices)
		{
			total += agent.Areas[polygon];
			cumulative.push_back(total);
		}
		if (total <= 0.0)
			return std::nullopt;
		dtPolyRef drawn = 0;
		for (uint32_t attempt = 0; attempt < MaxNavigationRandomPointAttempts; ++attempt)
		{
			drawn = reached[PickByArea(cumulative, random)];
			const glm::vec3 point = DrawPointInPolygon(agent, drawn, random);
			const float dx = point.x - center.x;
			const float dz = point.z - center.z;
			if (dx * dx + dz * dz <= radiusSquared)
				return point;
		}
		// Every drawn point fell outside the circle: the last polygon came within the radius, so its point closest to the
		// center does too.
		return ClosestPointOnPolygon(agent, drawn, center);
	}

}
