#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A play session's navigation (M30, Docs/Decisions/0045-m30-navigation.md decisions 10 and 11; World Tree's brief 1; M51,
// Docs/Decisions/0070-m51-tiled-navigation.md decision 3F): the run-time form of a scene's baked NavMesh
// (Asset/NavMeshData.h) and the queries the Navigation script namespace calls.
//   - One Detour navigation mesh and query per agent type, built at Create from the validated payload, never from trusted
//     bytes: each tile's data by dtCreateNavMeshData (every polygon's flags 1, its links as Detour's off-mesh connections).
//     A version 1 mesh's one ungridded tile goes through Detour's single-tile init, as engine 0.9.0 built it, so it keeps
//     its references and answers every query as 0.9.0 does; a gridded mesh's tiles are added on the world grid (origin 0,
//     tiles of NavTileCells cells) in payload order, so Detour joins their portals and links in one order. An agent type
//     without tiles (a bake over nothing walkable) has no Detour mesh: its queries find nothing. Each agent type's filter
//     (Detour's, virtual under DT_VIRTUAL_QUERYFILTER) costs a NavModifier's or a link's area 1 + i at AreaCosts[i] times
//     its length, the walkable area at 1.
//   - Across tiles the walks follow Detour's rules: Raycast leaves a polygon at a tile's border by the link whose part of
//     the edge holds its crossing, and FindRandomPointAround measures each link's part of its edge; neither follows an
//     off-mesh link, which only FindPath takes.
//   - Queries read only the mesh and their arguments and keep no state between calls (the query objects' node pools are
//     reset by each search), so equal calls on equal meshes give equal results in every configuration: Detour and these
//     functions use exactly rounded float operations only (precise floating point, Recast's and Detour's audit in ADR
//     0045 decision 2), the order of every search is the mesh's own (polygon indices, Detour's BV tree), and a random
//     point is drawn first-party from the caller's Random, never through Detour's frand callback.
//   - A position is "on the mesh" through its closest point: the point of the agent's surface (its detail mesh) nearest to
//     it in 3D within a search distance, ties going to the polygon Detour's BV tree visits first. Every search box is
//     clipped to the mesh's bounds before Detour sees it, so a far position never makes Detour walk an unbounded range of
//     tiles.
//   - Crafted payloads cannot hang a query: A* is bounded by the node pool (MaxNavigationQueryNodes; M62: a gridded agent
//     type's sized to its mesh, at most MaxNavigationPoolNodes), the corridor and the corners by their caps, Raycast's walk
//     across polygons by the agent's polygon count (of every tile), and M62's MoveAlongSurface by Detour's small node pool.
//   - Passages (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decisions 3D and 3J): the mesh's passage table with
//     each entry's run-time state (open, and the key that passes it closed), which the session's sync sets
//     (SetPassageStates); every passage open with an empty key until then. Detour's flags: NavPolyWalkableFlag on every
//     polygon and link, NavPolyPassageFlag also on a passage's (the filter's fast path; a mesh without passages answers
//     every query bit for bit as before). The filter has two modes. Walking (the searches, Raycast's walk, MoveAlongSurface,
//     FindRandomPointAround's spread, IsReachable) passes a passage's polygon or link when it is open and not avoided, or
//     closed, keyed and not avoided (the query's Access, MakePassageAccess). Locating (every end and closest point:
//     FindPath's, Raycast's and MoveAlongSurface's starts, FindPath's goal, FindClosestPoint, FindRandomPoint's draw)
//     ignores passages, so a goal behind a closed passage is found and is unreachable (Complete false, Cut false); of two
//     polygons equally near, one the walk passes wins over one it does not, so a point on a closed passage's edge is
//     located on the ground beside it. A walk whose start lies in a passage it does not pass (decision 3D as the W73.2
//     and W73.3 reviews amended it) goes by what borders the passage's polygons joined to the start's (across Detour's
//     links; never an off-mesh link, never the passage's own polygons) on the start's side of the passage's door plane (the
//     plane through the box's centre across its thinner horizontal axis, its X axis when the two are equal; a start on the
//     plane takes that axis' side), within NavigationEndpointSearchDistance (2 m) of the start, three ways:
//       - an exit, the nearest such point of a polygon the walk passes: the walk begins there with every passage filtered,
//         so a start in front of a closed door never crosses it, and never leaves through a wall;
//       - no exit, but a bordering polygon there that the walk does not pass (another closed or avoided passage, ground
//         below MinY): the walk is confined to the start's polygon, so a citizen locked between two doors stays there:
//         FindPath gives the start's point alone, neither Complete nor Cut (a goal in that polygon: the path to it),
//         listing no passage either way; IsReachable is true only for a goal in that polygon; Raycast is blocked where
//         it starts (not Clear, Point the start's point, Fraction 0); MoveAlongSurface stays at the start's point; and
//         FindRandomPointAround draws in that polygon only;
//       - no bordering polygon at all on the start's side within 2 m (a start more than 2 m from its side's end of a long
//         passage, or a side that borders nothing): the walk passes the start's passage, leaving it either way.
//     MinY holds in both modes.
//   - The reachability graph (decision 3J item 6), per agent type and two-level, which IsReachable walks breadth first:
//     per tile (by its user id, its payload index) the tile's nodes (each group of non-passage ground polygons joined by
//     Detour's links within the tile, each passage's polygons joined within it, each off-mesh link stored in it) and the
//     directed edges between them; a top level of the directed edges between tiles' nodes (Detour's portal links and the
//     off-mesh links that land in another tile). Built in O(polygons + links); RebuildReachabilityTile rebuilds one tile's
//     level and the top level's edges that touch it, the carving extra's hook (phase 16).
// Not thread-safe (the query objects are scratch state): the main thread, like the scene it serves.

namespace Engine {

	class Random;
	struct NavMeshData;
	struct NavMeshLink;
	struct NavMeshPassage;

	// The positions a query takes: finite and at most this far from the origin on every axis (metres, as
	// MaxPhysicsCoordinate). Callers check script arguments against it; the world asserts it.
	inline constexpr float MaxNavigationCoordinate = 1.0e9f;
	// The longest search distance or radius a query takes (metres): ClosestPoint's maxDistance, RandomPoint's radius.
	inline constexpr float MaxNavigationSearchDistance = 1.0e4f;
	// How far FindPath and Raycast look for the polygon under each end (metres, ClosestPoint's distance), and ClosestPoint's
	// default distance: an entity's origin may sit up to its height above the floor it stands on.
	inline constexpr float NavigationEndpointSearchDistance = 2.0f;
	// A* visits at most this many polygons per FindPath (Detour's node pool per agent type) on a version 1 mesh, and at least
	// this many on a gridded one (M62, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3E: a gridded agent type's pool is
	// sized to the nodes its search can take, at most MaxNavigationPoolNodes); a search that runs out ends at the polygon
	// closest to the goal so far, as an unreachable goal does, and reports the cut (NavigationPath::Cut).
	inline constexpr uint32_t MaxNavigationQueryNodes = 8192;
	// M62: the largest node pool of a gridded agent type, Detour's (its 16-bit node indices).
	inline constexpr uint32_t MaxNavigationPoolNodes = 65535;
	// The polygons of one FindPath corridor; a longer corridor ends where it is cut, as an unreachable goal does.
	inline constexpr uint32_t MaxNavigationPathPolygons = 4096;
	// M62 (decision 3E): the obstacles FindPath with Obstacles detours round at most.
	inline constexpr uint32_t MaxNavigationObstacleDetours = 16;
	// The draws RandomPoint makes around a center before it settles for the drawn polygon's point nearest the center.
	inline constexpr uint32_t MaxNavigationRandomPointAttempts = 8;

	// The shape of a NavigationObstacle (M62, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3B; the Scene's
	// NavObstacleShape, which Navigation does not include).
	enum class NavigationObstacleShape : uint8_t
	{
		Cylinder,
		Box
	};

	// A run-time obstacle in world space (M62, decisions 3B and 3E; a NavObstacle as the crowd and FindPath read it): its XZ
	// footprint and its vertical span. Every value finite.
	struct NavigationObstacle
	{
		NavigationObstacleShape Shape = NavigationObstacleShape::Cylinder;
		glm::vec2 Center{ 0.0f }; // the footprint's centre (x, z)
		float MinY = 0.0f;        // the vertical span, MinY <= MaxY
		float MaxY = 0.0f;
		float Radius = 0.0f;           // Cylinder: the footprint's radius, above 0
		glm::vec2 AxisX{ 1.0f, 0.0f }; // Box: its yawed axes in XZ, unit and perpendicular
		glm::vec2 AxisZ{ 0.0f, 1.0f };
		glm::vec2 HalfExtents{ 0.0f }; // Box: the footprint's half sizes along AxisX and AxisZ, above 0

		bool operator==(const NavigationObstacle&) const = default;
	};

	// M73 (decision 3D): which passages a query's walk passes beside their state, one byte per entry of the mesh's passage
	// table (NavigationWorld::MakePassageAccess): Allowed, a closed passage whose key the query holds; Avoided, a passage it
	// never passes, open or not. Empty vectors (or a null Access) allow and avoid nothing.
	struct NavigationPassageAccess
	{
		std::vector<uint8_t> Allowed{};
		std::vector<uint8_t> Avoided{};
	};

	// M73: a passage's run-time state, as the session's sync sets it (Scene/NavigationPassages.h).
	struct NavigationPassageState
	{
		bool Open = true;
		std::string Key{}; // empty: no key passes it closed

		bool operator==(const NavigationPassageState&) const = default;
	};

	// M73: one entry's new state (NavigationWorld::UpdatePassageStates): Key a view the caller keeps alive for the call.
	struct NavigationPassageUpdate
	{
		size_t Passage = 0;
		bool Open = true;
		std::string_view Key{};
	};

	// A query's options (M51, Docs/Decisions/0070-m51-tiled-navigation.md decision 3G; the tide): MinY, when set, leaves out
	// every polygon whose detail surface dips below it, and an off-mesh link whose ends do, so no point or corner a query
	// returns lies below it.
	//
	// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3E; Navigation.FindPath {AroundObstacles = true}): Obstacles,
	// read by FindPath only, are run-time obstacles the path goes round: after the straight path, each segment that crosses
	// an obstacle's footprint grown by the agent type's radius (their vertical spans overlapping the segment's ends' heights
	// widened by the agent type's height) is replaced by the shorter way round the grown outline (a box's corners, a
	// cylinder's circumscribed octagon), each corner lifted onto the mesh (its closest point within
	// NavigationEndpointSearchDistance) and each new segment found clear by Raycast under MinY; else the other way round;
	// else the segment stays. A segment's end within the grown footprint but outside the obstacle's own (a start beside it,
	// a goal next to it, a path re-planned from a way round) goes round from, or to, the outline's edge nearest it; an end
	// inside the obstacle's own footprint takes no detour, and an end on a corner of the grown outline keeps a leg that runs
	// outside that corner. Beside a cylinder, a leg whose two ends lie within one side of its grown octagon takes no detour,
	// and the leg from an end inside the octagon to its first corner is not checked against the cylinder, so either may
	// pass inside the cylinder by up to about 8 % of its radius; the crowd's separation keeps the agents out of it (an
	// accepted limit, Docs/Backlog.md §6). At most MaxNavigationObstacleDetours detours a path, within its corner cap, never
	// splitting a link crossing's two corners.
	struct NavigationQueryOptions
	{
		std::optional<float> MinY{};                     // metres; finite and within MaxNavigationCoordinate (asserted)
		std::span<const NavigationObstacle> Obstacles{}; // every value finite (asserted); empty: no detour
		// M73 (decision 3D): the walk's keys and avoidances; null: no key, nothing avoided. Its vectors are empty or the passage
		// table's size (asserted).
		const NavigationPassageAccess* Access = nullptr;
	};

	// One off-mesh link a path crosses (M51 decision 3F): Corners[Corner] is its start and Corners[Corner + 1] its end (the
	// link's ends as Detour snapped them onto the mesh), Link its entry of the mesh's link table (NavigationWorld::GetLink).
	struct NavigationLinkCrossing
	{
		size_t Corner = 0;
		uint32_t Link = 0;

		bool operator==(const NavigationLinkCrossing&) const = default;
	};

	// M73 (decision 3D): a passage a path's corridor crosses: Passage its entry of the passage table, Corners[Corner] the last
	// corner before the path enters it, and whether it was open (its synced state) when the path was found.
	struct NavigationPassageCrossing
	{
		size_t Corner = 0;
		uint16_t Passage = 0;
		bool Open = true;

		bool operator==(const NavigationPassageCrossing&) const = default;
	};

	// FindPath's result: the path's corners, from the start's point on the mesh to its end, whether it ends at the goal, the
	// links it crosses, (M62) whether a cap cut it and (M73) the passages it crosses.
	struct NavigationPath
	{
		std::vector<glm::vec3> Corners{}; // at least one
		// True when the corners end at the goal's point on the mesh, a path of exactly the corner cap included; false for the
		// partial path to the reachable point closest to an unreachable goal, and for a path cut at a cap (the corners, the
		// corridor or the node pool).
		bool Complete = false;
		// In path order; a link whose end a corner cap cut off is not listed.
		std::vector<NavigationLinkCrossing> Crossings{};
		// M62 (decision 3E): true when a cap cut the path: the search ran out of its node pool (Detour's DT_OUT_OF_NODES), the
		// corridor its MaxNavigationPathPolygons (DT_BUFFER_TOO_SMALL), or the corners the call's cap; false for a complete
		// path and for one to an unreachable goal, so a false Complete with a true Cut means "plan on from the path's end".
		bool Cut = false;
		// M73: the passages its corridor crosses, in corridor order, each once a run of its polygons (or its link), up to the
		// last corner kept.
		std::vector<NavigationPassageCrossing> Passages{};
	};

	// M73 (decision 3J item 6): the reachability graph of an agent type, as DescribeReachability lists it for comparisons.
	enum class NavigationReachabilityNodeKind : uint8_t
	{
		Ground,  // a group of non-passage ground polygons joined within its tile
		Passage, // a passage's polygons joined within its tile
		Link     // an off-mesh link stored in the tile
	};

	struct NavigationReachabilityNode
	{
		NavigationReachabilityNodeKind Kind = NavigationReachabilityNodeKind::Ground;
		uint16_t Passage = 0; // 0 none, else 1 + its entry of the passage table

		bool operator==(const NavigationReachabilityNode&) const = default;
	};

	// One tile's level: its nodes, each of its polygons' node (ground polygons, then its off-mesh links' polygons, in Detour's
	// order) and its directed edges (from, to), sorted, each once.
	struct NavigationReachabilityTile
	{
		int32_t X = 0;
		int32_t Z = 0;
		std::vector<NavigationReachabilityNode> Nodes{};
		std::vector<uint32_t> PolygonNodes{};
		std::vector<std::pair<uint32_t, uint32_t>> Edges{};

		bool operator==(const NavigationReachabilityTile&) const = default;
	};

	// A top-level edge, between nodes of two tiles (by their payload index).
	struct NavigationReachabilityEdge
	{
		uint32_t FromTile = 0;
		uint32_t FromNode = 0;
		uint32_t ToTile = 0;
		uint32_t ToNode = 0;

		auto operator<=>(const NavigationReachabilityEdge&) const = default;
	};

	struct NavigationReachabilityGraph
	{
		std::vector<NavigationReachabilityTile> Tiles{}; // in payload order
		std::vector<NavigationReachabilityEdge> Edges{}; // sorted, each once

		bool operator==(const NavigationReachabilityGraph&) const = default;
	};

	// An agent type of the mesh, as it was baked (Navigation.GetAgentTypes).
	struct NavigationAgentType
	{
		std::string Name{};
		float Radius = 0.0f;
		float Height = 0.0f;
		float MaxSlope = 0.0f; // degrees
		float MaxStep = 0.0f;
	};

	// Raycast's result: how far a straight walk along the surface gets toward the target.
	struct NavigationRaycast
	{
		bool Clear = false;       // nothing blocks the walk: it reaches the target's XZ
		glm::vec3 Point{ 0.0f };  // where the walk ends, on the surface: the target's point when Clear, else the blocking edge
		glm::vec3 Normal{ 0.0f }; // the blocking edge's horizontal unit normal, facing the walk; zero when Clear
		// Of the way from where the walk begins (the start's point, or its passage's exit) to the target, in XZ: 1 when Clear.
		float Fraction = 0.0f;
	};

	class NavigationWorld
	{
	public:
		// One agent type's Detour mesh and query; opaque (NavigationWorld.cpp).
		struct Agent;

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class NavigationWorld;
		};

		explicit NavigationWorld(ConstructionKey key);
		~NavigationWorld();

		NavigationWorld(const NavigationWorld&) = delete;
		NavigationWorld& operator=(const NavigationWorld&) = delete;
		NavigationWorld(NavigationWorld&&) = delete;
		NavigationWorld& operator=(NavigationWorld&&) = delete;

		// Builds Detour's mesh and query for every agent type of `mesh`. Requires the Navigation step of the process context
		// (Detour's allocator, NavigationRuntime.h; asserted). Errors: Validation from ValidateNavMeshData (the payload is
		// checked again, so no caller can hand Detour unvalidated data) or when Detour refuses an agent's data (naming it);
		// OutOfMemory when Detour cannot allocate. Nothing is kept on failure.
		[[nodiscard]] static Result<Scope<NavigationWorld>> Create(const NavMeshData& mesh);

		// The agent types, in the mesh's order (the Navigation component's).
		[[nodiscard]] size_t GetAgentCount() const;
		[[nodiscard]] std::string_view GetAgentName(size_t agent) const; // agent below GetAgentCount(), asserted
		// Agent type `agent`'s name and settings as baked (below GetAgentCount(), asserted).
		[[nodiscard]] const NavigationAgentType& GetAgentType(size_t agent) const;
		// The index of the agent type named `name` (exact, case-sensitive), or nullopt.
		[[nodiscard]] std::optional<size_t> FindAgent(std::string_view name) const;

		// The mesh's link table (M51): the NavLink entity and Kind of each link a tile holds.
		[[nodiscard]] size_t GetLinkCount() const;
		[[nodiscard]] const NavMeshLink& GetLink(uint32_t link) const; // link below GetLinkCount(), asserted
		// Whether Detour joined link `link` (below GetLinkCount(), asserted) at both ends for agent type `agent`: its tile
		// stored it, each end found a polygon within its radius horizontally and within the agent's step and one CellHeight
		// (Recast's detail lift) vertically, and the polygons link back to it (the start's always, the end's when it is
		// bidirectional). The bake keeps only joined links (decision 3D), so a baked mesh's paths take no other.
		[[nodiscard]] bool IsLinkConnected(size_t agent, uint32_t link) const;

		// M73 (decision 3D): the mesh's passage table (in UUID order) and each entry's state.
		[[nodiscard]] size_t GetPassageCount() const;
		[[nodiscard]] const NavMeshPassage& GetPassage(size_t passage) const; // passage below GetPassageCount(), asserted
		[[nodiscard]] std::span<const NavMeshPassage> GetPassages() const;    // the whole table, never resized after Create
		// The entry of `entity`'s passage, or nullopt.
		[[nodiscard]] std::optional<size_t> FindPassage(UUID entity) const;
		[[nodiscard]] bool IsPassageOpen(size_t passage) const;             // asserted below GetPassageCount()
		[[nodiscard]] std::string_view GetPassageKey(size_t passage) const; // asserted below GetPassageCount()
		// Sets every entry's state (`states` holds GetPassageCount() entries, asserted) and returns the entries whose open state
		// or key changed, in table order. The key index (which passages each key passes) follows the keys.
		[[nodiscard]] std::vector<size_t> SetPassageStates(std::span<const NavigationPassageState> states);
		// Sets the states `updates` name (their entries below GetPassageCount() and strictly increasing, asserted; the others
		// kept) and returns the entries whose open state or key changed, in that order; the key index rebuilt once when a key
		// changed. The session's sync hands it only the entries whose state it found changed.
		[[nodiscard]] std::vector<size_t> UpdatePassageStates(std::span<const NavigationPassageUpdate> updates);
		// The access of a query or an agent holding `keys`, avoiding the passages of the keys `avoidKeys` and the passages of
		// `avoidPassages`' entities: Allowed the passages whose (non-empty) key is one of `keys`, Avoided those whose key is one
		// of `avoidKeys` or whose entity is one of `avoidPassages`; entities the table lacks and unknown keys add nothing.
		// O(entries + the passages holding them).
		[[nodiscard]] NavigationPassageAccess MakePassageAccess(std::span<const std::string> keys, std::span<const std::string> avoidKeys,
			std::span<const UUID> avoidPassages) const;

		// The path from `from` to `to` for agent type `agent` (below GetAgentCount()), each a position within
		// MaxNavigationCoordinate (asserted): nullopt when either end has no point on the mesh within
		// NavigationEndpointSearchDistance; otherwise the corners from the start's point to the goal's point (Complete), or
		// to the point of the corridor's last polygon closest to the goal when the goal is unreachable or the corridor's
		// MaxNavigationPathPolygons or the search's node pool cuts the search (not Complete; M62: Cut). At most
		// `maxCorners` corners (at least 1, asserted): a longer path ends at its `maxCorners`-th corner (not Complete). A
		// gridded mesh's first corner, and the last of a path within the cap, are those points on the detail surface, an end
		// on a polygon's edge (every point of a tile's border) included, and the path is Complete when its last corner is the
		// end Detour reached at the goal's polygon (ADR 0079 decision 1, item 1(a)); a version 1 mesh's are Detour's, as
		// engine 0.9.0 returned them (a goal Detour moved onto its polygon's coarse edge not Complete).
		// The path lists each off-mesh link it crosses (Detour's straight path flags the corner that starts one). M62: Cut tells
		// a path a cap cut (the node pool, the corridor, the corners) from one to an unreachable goal, and with the options'
		// Obstacles the path goes round them (NavigationQueryOptions), within the corner cap. M73: a start in a passage the
		// walk does not pass searches from where its walk begins (the file comment), the path's first corner the start's point
		// and its second that point (under a cap of 1, the start's point alone, Cut); the crossings count both. A confined
		// walk's path (the file comment) is the start's point alone, neither Complete nor Cut, unless the goal lies in the
		// start's polygon, and lists no passage.
		[[nodiscard]] std::optional<NavigationPath> FindPath(size_t agent, const glm::vec3& from, const glm::vec3& to, size_t maxCorners,
			const NavigationQueryOptions& options = {});

		// The point of agent type `agent`'s surface closest to `position` (3D distance), or nullopt when none lies within
		// `maxDistance` (in (0, MaxNavigationSearchDistance], asserted).
		[[nodiscard]] std::optional<glm::vec3> FindClosestPoint(size_t agent, const glm::vec3& position, float maxDistance, const NavigationQueryOptions& options = {});

		// A straight walk along agent type `agent`'s surface from `from`'s point on the mesh (within
		// NavigationEndpointSearchDistance) toward `to`'s XZ, polygon to polygon, as Detour's raycast walks: nullopt when
		// `from` has no point on the mesh; otherwise where it ends and what blocks it (NavigationRaycast). M73: a start in a
		// passage the walk does not pass walks from that passage's exit on its side (the file comment); a confined walk is
		// not Clear, its Point the start's point and its Fraction 0.
		[[nodiscard]] std::optional<NavigationRaycast> Raycast(size_t agent, const glm::vec3& from, const glm::vec3& to, const NavigationQueryOptions& options = {});

		// M73: a start in a passage the walk does not pass first steps toward where its walk begins (the file comment), at
		// most the move's length in XZ, through that passage for this move only; the rest of the move goes on from there. A
		// confined walk ends at the start's point.
		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3C; the crowd's Engine move): a move along agent type
		// `agent`'s surface from `from`'s point on the mesh (its polygon the nearest within NavigationEndpointSearchDistance
		// that the options pass) toward `to`'s XZ, each a position within MaxNavigationCoordinate (asserted), as Detour's
		// moveAlongSurface walks: the polygons the walk crosses the options pass, a wall stops it and the move slides along it,
		// never across an off-mesh link. The end stands on the detail surface of the polygon it ends in (Detour's getPolyHeight;
		// that polygon's closest point when the end lies on its boundary). nullopt when `from` has no point on the mesh.
		[[nodiscard]] std::optional<glm::vec3> MoveAlongSurface(size_t agent, const glm::vec3& from, const glm::vec3& to, const NavigationQueryOptions& options = {});

		// A random point of agent type `agent`'s surface, uniform over its polygons' area: one draw of random.NextDouble()
		// picks the polygon (by cumulative area in polygon order, so polygons of zero area are never picked) and two of
		// random.NextFloat() the point in it (Detour's dtRandomPointInConvexPoly), lifted onto the detail surface. nullopt
		// (no draw) when the agent has no polygon of positive area. With MinY, the polygon is picked among those at or above
		// it by their cumulative area in order of their lowest height (ties in polygon order): one NextDouble and two
		// binary searches, then the same two NextFloat.
		[[nodiscard]] std::optional<glm::vec3> FindRandomPoint(size_t agent, Random& random, const NavigationQueryOptions& options = {});

		// A random point within `radius` (in (0, MaxNavigationSearchDistance], asserted) of `center` in XZ, on polygons
		// reachable from `center`'s by walking: the polygon of the closest point within `radius` of `center` (nullopt, no draw,
		// when there is none), then every polygon reached across an edge that comes within `radius` of `center` in XZ, never
		// across an off-mesh link (ADR 0070 decision 3F). Each
		// attempt draws as FindRandomPoint does over those polygons; the first point within `radius` in XZ is the result,
		// and after MaxNavigationRandomPointAttempts the last drawn polygon's point closest to `center`. nullopt (no draw)
		// when the reached polygons have no area. M73: the spread starts where the walk begins (the file comment); a confined
		// walk reaches its start's polygon only.
		[[nodiscard]] std::optional<glm::vec3> FindRandomPointAround(size_t agent, const glm::vec3& center, float radius, Random& random,
			const NavigationQueryOptions& options = {});

		// M73 (decision 3D): whether agent type `agent` can walk from `from`'s point on the mesh to `to`'s, each located as
		// FindPath locates them (within NavigationEndpointSearchDistance, passages ignored): nullopt when either has no point;
		// otherwise a breadth-first walk of the reachability graph under the options' Access from where the walk begins (a
		// start in a passage the walk does not pass begins on its side of the door, as every walk does; a confined walk
		// reaches only its start's polygon, the file comment), or with MinY (which the graph does not hold) of the polygons
		// under the walking filter. It agrees with FindPath's Complete wherever no cap cuts the search. The options' Obstacles
		// are FindPath's only (asserted empty).
		[[nodiscard]] std::optional<bool> IsReachable(size_t agent, const glm::vec3& from, const glm::vec3& to, const NavigationQueryOptions& options = {});

		// M73 (decision 3J item 6): rebuilds tile (x, z)'s level of agent type `agent`'s reachability graph and the top level's
		// edges that touch it (its own and its eight neighbours'), as Create built them; a tile the agent type lacks changes
		// nothing. The carving extra's hook, for a tile Detour rebuilt.
		void RebuildReachabilityTile(size_t agent, int32_t x, int32_t z);
		// The agent type's reachability graph, for comparisons (an agent type without tiles: an empty one).
		[[nodiscard]] NavigationReachabilityGraph DescribeReachability(size_t agent) const;
	private:
		// M62: FindPath's detours round its options' obstacles (NavigationQueryOptions; NavigationWorld.cpp).
		void DetourObstacles(size_t agent, NavigationPath& path, size_t maxCorners, const NavigationQueryOptions& options);

		std::vector<Scope<Agent>> m_Agents{};
		std::vector<NavMeshLink> m_Links{};
		// M73: the passage table, each entry's state (open as a byte the filter reads, and its key), the passage of each link of
		// the link table (0 none, else 1 + its entry) and, per key, its entries in table order. Never resized after Create:
		// the agents' filters read them (documented back-references).
		std::vector<NavMeshPassage> m_Passages{};
		std::vector<uint8_t> m_PassageOpen{};
		std::vector<std::string> m_PassageKeys{};
		std::vector<uint16_t> m_LinkPassages{};
		std::vector<std::pair<std::string, std::vector<uint16_t>>> m_KeyIndex{}; // sorted by key

		// M73: the key index rebuilt from m_PassageKeys.
		void RebuildKeyIndex();
	};

}
