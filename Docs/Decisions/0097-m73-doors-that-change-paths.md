# 0097 — M73 Doors that change paths

- **Status:** accepted, the milestone's plan and record, in phase 14 of the Updraft and Ninth Bell program (ADR 0091).
  - **The record.** M73's builder amends this record on `milestone/m73` as each wave lands, in "The W73.1 record" to "The W73.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - **What it freezes for the carving extra** (decision 3J): navmesh format 3's passage fields and index semantics, the area ids, the Detour flag bits, the run-time per-tile passage tables and the two-level reachability graph, and the passages' semantics, on which the owner's navmesh-carving extra (phase 16, provisionally M86; ADR 0091) builds without moving a passage index. The bake's colouring and centroid assignment are frozen as the non-carving bake's, so a rebake keeps its passage indices; a carving agent type's tiles carry per-tile (area, passage) classes instead (carving's planned departure, decision 3J items 2 and 3).
  - Lead-owned.
- **Date:** 2026-12-14.
- **Decided by:**
  - the product owner: the program's rule, every item of every brief delivered in full with nothing sent to `Docs/Backlog.md` (2026-12-14); navmesh carving as a separate extra in phase 16 that builds on this milestone's format (N04 item 6's alternative); phase 14 gated without hardening, the program's one hardened gate at phase 16's last lander (ADR 0091, "The owner's answers");
  - the lead: the waves, the design defaults below, the research's open questions (decision 4), the proposed train order (M73 first; the ledger fixes it), the IdSeed block 7000-7099; recorded by the lead.
- **Base:** main `f33b9b52`, engine 0.14.0 (`Engine/Source/Engine/Core/BuildId.h:48`): phase 13's gated tree. Every value this record calls today's was read at `f33b9b52`.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11, 12 and 17; ADR 0051;
  - ADR 0091 (the program, its owner's answers and its phase 14 reservation ledger);
  - ADR 0045 (M30's navigation), ADR 0070 (M51's tiles, links and `MinY`), ADR 0083 (M62's crowd), ADR 0087 decision 4.7 (one world mesh); ADR 0042 decision 1 and ADR 0060 decision 1 (carving and DetourCrowd out: the carving half is now the owner's phase 16 extra, ADR 0091);
  - Architecture §5.3, §5.7 step 4d, §6.13, §11.3, §11.5, §13.7, §15.5 and §15.6.
- **Brief:** Ninth Bell's N04 (`git show game/ninthbell:Projects/NinthBell/Design/EngineTasks/N04-DoorsThatChangePaths.md`, found on 0.12.0 at `d09eb189`) and the parts of `Design.md` it cites (§4 the town, §5 the citizens, §9 "Meddle").
- **Research:** `bin/Reviews/P14/research/occlusion-passages.md` (r14-audio-nav), its N04 section and "Across the group", re-verified at `f33b9b52`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** 25 citizens walk timed routines through a town of about 45 buildings (16 full, 8 small, about 20 shuttered; a 300 m core in a 1 km x 600 m valley, one seamless world, `Design.md` §4); the player locks a door, jams a lock, moves a ladder, pushes a handcart into a lane (§9 "Meddle"); a citizen then takes another way and arrives late, or finds none and its beat's precondition fails into an authored branch (§5). The storekeeper holds the shuttered houses' keys, the housekeeper the workshop's. Expected:
  1. passages (a door, gate or bridge marked at the bake) that scripts switch at run time, path queries and the crowd following from the next fixed step, without a rebake;
  2. per-query permissions (a key): passages named or flagged in `FindPath`'s options and per `NavAgent`;
  3. unreachable reported: with every way closed `FindPath` says so;
  4. agents re-plan: a moving agent whose corridor crosses a passage that closes can find out (an event or a query);
  5. deterministic: passage states are simulation state, in the state hash, paths and crowd motion identical in Debug, Release and Dist;
  6. carving round arbitrary obstacles would also solve this; the door switch is what the game needs.
  How the game will check it: the inn (front door locked at 10:00, the innkeeper's 10:15 errand takes the back door and arrives late; both locked, the precondition fails and the branch runs); the housekeeper passes the locked workshop door, the stationmaster cannot; a replay of a morning with three doors locked and unlocked verifies in Debug, Release and Dist; the cost of switching a passage in a town of about 45 buildings, measured.
- **What the engine has today** (each checked at `f33b9b52`; no navigation file changed since the brief's `d09eb189`):
  - **Format 2** (`Engine/Source/Engine/Asset/NavMeshData.h:215`): per agent type, tiles of `NavTileCells` 256 cells (`:120`), each Recast's poly mesh and detail mesh with one area a polygon (`NavMeshWalkableArea` 63 or `1 + i` for `AreaCosts[i]`, `:41-42`), tile links naming the mesh's link table (`:139-159`). At most `MaxNavMeshAreaCosts` 62 cost areas (`:78`). The reader is fuzzed ("NavMeshData: 10,000 seeded mutations of a payload never crash", `Tests/Source/Engine/Asset/NavMeshDataTests.cpp:941`; `Tests/Data/Fuzz/Targets.json`); `ReadNavMeshSource` reads versions 1 and 2 (`NavMeshData.h:309-314`); the cooked payload is the newest version and the caches rebuild an artifact at another one (`NavMeshDataTests.cpp:305-308`).
  - **The bake** (`Editor/Source/EditorCore/Navigation/NavMeshBuilder.cpp`): NotWalkable boxes before the erosion, HeightBands after it, Cost boxes last (`:309-317`), each through `rcMarkConvexPolyArea` (`:184`), which skips null spans (`Vendor/Recast/Source/RecastArea.cpp:426`); regions never merge across areas (`Vendor/Recast/Source/RecastRegion.cpp:585-587`), so polygons never span two areas; cost areas are the distinct costs, numbered from 1, then the two band areas (`NavMeshBuilder.cpp:748-779`), the bake failing past 62 (`:763`). The input hash (`Scene/NavigationBakeInput.cpp:688`) writes the links block only when links exist (`:663`), so `NavigationBakeInputVersion` stays 1 (`NavigationBakeInput.h:72`); a modifier's yawed box corners at `NavigationBakeInput.cpp:318-344`; a world's islands join the input with ids derived from their anchors (`NavigationBakeInput.h:50-56`). The result reports per-agent counts and `UnconnectedLinks` (`EditorCore/Navigation/NavigationBake.h:36-57`).
  - **Run time** (`Navigation/NavigationWorld.{h,cpp}`): one Detour mesh and query per agent type; every polygon's and link's Detour flags 1 (`NavigationWorld.cpp:366`, `:417`); a first-party virtual filter adding `MinY` from per-polygon side tables indexed by `FirstPolygons[tile userId] + polygon` (`:41-75`, `:89-104`); `FindPath` locates both ends through that filter (`FindNearest`, `:634-650`; `:1046-1050`), lists link crossings (`:1084-1091`), and reports `Complete` and M62's `Cut` (`NavigationWorld.h:130-145`), so "no way" is `Complete` false with `Cut` false. `NavigationQueryOptions` holds `MinY` and `Obstacles` (`:114-118`). Detour's flags are opaque to it, stored and read by the filter only.
  - **Components:** `NavModifier` and `NavLink` are bake input only and not script-visible (`Scene/Registration/NavigationRegistration.cpp:159-188`); `NavObstacle` never changes the mesh (`Scene/Components/NavObstacleComponent.h:18-23`); `NavAgent` moves `Engine`, `Character` or `Report` (`NavigationRegistration.cpp:199-231`). Navigation is a category of 5 (`Scene/Components/BuiltinComponents.h:178`); 94 components in 22 categories (`Docs/Reference/Components.md`).
  - **The crowd** (`Session/NavigationAgents.{h,cpp}`, §5.7 step 4d, a world phase, `Session/PlaySession.cpp:2464-2469`): returns at once without a `NavAgent` (`NavigationAgents.cpp:107`); an `Engine` agent moves by one `MoveAlongSurface` under its `MinY` (`:193-217`). The session builds the world at its start and at each scene replacement (`PlaySession.cpp:2290`, `:1402`, `:1438`).
  - **Scripts:** `Navigation.FindPath` returns four values; options parsed in `Scripting/Bindings/Navigation.cpp:96-151`, `AroundObstacles` refused by every query but `FindPath` (`:113-114`). 30 callbacks (`Asset/ScriptData.cpp:64-77`; `Scripting/Bindings/Script.cpp:600-660`); `OnLocaleChanged`'s broadcast in execution order is the dispatch shape a passage event can take (`Scripting/ScriptEngine.h:235-247`). `IScriptHost::GetNavigation` exists (`Scripting/ScriptHost.h:260`).
  - **Vendored:** `Vendor/Detour` holds Detour only (v1.6.0); `DetourTileCache/` and `DetourCrowd/` were removed (`Vendor/Detour/VENDOR.md`, "Removed").
  - **Coverage:** FeatureTest's `Navigation`, `NavigationLinks` and `NavigationCrowd` scenes and replays (IdSeeds 2701-2702, 4801-4802, 5901-5902); Perf's `navigation/150Agents/tickMs`, `navigation/Bake1600m/seconds`, `navigation/Crowd200/tickMs` (`Scripts/Lib/perf.py:106-119`); `Tests/Automation/test_navigation.py`.
  - **Backlog:** §2's Navigation row (`Docs/Backlog.md:104`: carving and DetourCrowd out, no run-time rebake); §6 `:501` (no run-time rebakes) and `:509` (an obstacle that closes the only way leaves the path across it).
- **The phase 14 milestones M73 meets:** M72 (sound through walls, ADR 0096) shares no file but the appended lists; a door that is both holds a `NavPassage` and M72's `AudioPortal` (decision 4.14). M71 (fingerprints, ADR 0095) owns `PlaySession`'s hash and replay format; M73's new hashed state is component data only, so M71's per-entity field walk covers it with no part of its own. M73 lands first (ADR 0091's train) and takes no adaptation.
- **Corrections to the brief** (to the Ninth Bell session through the product owner at the phase's end):
  1. **"`FindPath` already returns whether it reaches the goal":** yes, and since M62 a fourth value tells a cap's cut from an unreachable goal: "no way" is `complete == false and cut == false`. From 0.15.0 `Navigation.IsReachable` answers the precondition without a search.
  2. **"An area, a link or a polygon flag":** a per-door identity fits neither Detour's areas (62 a mesh, shared with `Cost` boxes and links) nor its 16 flag bits; the mesh stores a passage index per polygon (format 3) and a flag bit marks passage polygons.
  3. **A doorway is walkable today because a door leaf is a moving body**, which the bake never reads (static bodies only); a static door baked closed cuts the mesh for good. Put the `NavPassage` on a static marker in the doorway (or the frame), and keep the leaf a dynamic or kinematic body.
  4. **What a closed passage stops:** an `Engine` agent at the door (its surface move); a `Character` agent only by the leaf's collider; a `Report` agent by its script.
  5. **Timing:** a switch reaches the crowd in the tick's NavigationAgents phase and every query from the next fixed step; an `OnNavPassageChanged` handler sees the new state at once.
  6. **Meddling verbs:** "jam a lock" sets the passage's `Key` to empty (no key passes it closed); "move a ladder" closes a passage whose entity holds the ladder's `NavLink`; "a handcart blocks a lane" is a `ClosedByObstacles` passage under the cart's `Box` `NavObstacle`.
  7. **Item 6, carving,** is the owner's separate extra in phase 16 (ADR 0091), building on 0.15.0's format; the draft program's "M72" is void.

## Decisions

### 1. Scope

N04 in full, as one milestone M73, first in phase 14's proposed train (M73, M72, M71, M68, M69, M70; ADR 0091's ledger fixes it). Every item maps to its delivery:
- **Item 1:** the `NavPassage` component (A), navmesh format 3 with a passage index per polygon and link (B), the bake's marking that never lets a polygon straddle a doorway (C), the sync in §5.7 step 4d (E) and the filter (D); no rebake.
- **Item 2:** `NavigationQueryOptions`' `Keys`, `Avoid`, `AvoidPassages` and `Access` (F) and the `NavAccess` component, which an `Engine` agent's moves read and `Access` passes to any query (A, E).
- **Item 3:** ends located whatever the passages' state, so a goal behind a closed passage is `Complete` false and `Cut` false (D); `Navigation.IsReachable`, a search-free answer (D, F).
- **Item 4:** `OnNavPassageChanged`, `FindPath`'s fifth value (the passages its path crosses) and `Navigation.IsPassageOpen` (E, F).
- **Item 5:** passage state is component data, in the state hash; the sync reads it in canonical order; `NavigationPassages.replay` verified in the four runs (E, K; decision 6).
- **Item 6:** carving is the owner's phase 16 extra (ADR 0091); M73 delivers `ClosedByObstacles` (a passage closed while a `Box` `NavObstacle` covers it) and freezes what carving builds on (J).
- The two validation codes, the navigation view, FeatureTest in every mode, the Python cases, Perf's `navigation/Town45/switchTickMs`, the documents.

**Out:** nothing of N04. `NavLink` and `NavModifier` stay unreadable by scripts (§2's row, not an N04 item); engine path following stays as §2 has it (not asked). No `Docs/Backlog.md` row is added as deferred work or an accepted limit.

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 14 | M73 | Doors that change paths | Ninth Bell N04 | **first** in phase 14's proposed train: no adaptation at its merge; it appends first in every list it shares | phase 14's batch gate: the last lander's `CI.py --require-clang-cl` (no hardening, ADR 0091) | ~7, +0.5 at risk (W73.1 ~2.5, W73.2 ~3, +0.5 at risk, W73.3 ~1.5) |

One builder, on `milestone/m73` in its own worktree, works the waves in order; one independent review per wave. No contract. Each wave lands with its coverage, so no gate goes red at a checkpoint (a component with gates 1 and 4, a function or callback with gates 2 and 3, a code with its gate 6 fixture).
- **W73.1, format 3 and the bake (~2.5):** `NavMeshData` format 3 (tables, validation, reader and writer, cooked version 3, the fuzz case's seeds); `Asset/NavMeshPassages` (colouring and assignment, J); the `NavPassage` component; the bake input's passage block; the builder's marking, colouring and assignment and the links' passages; `navigation.bake`'s `passages` and `emptyPassages`; `NAV_PASSAGE_EMPTY` with its fixture; FeatureTest's `NavigationPassages.jsonl` (7001) first form (the scene baked with its passages, a case reading and writing the proxy fields, gates 1 and 4 in every mode); FeatureTest's three meshes rebaked at version 3 with every replay at its kept hash; the unit cases; `test_navigation.py`'s bake case.
- **W73.2, run time, session and scripts (~3, +0.5 at risk):** `NavigationWorld`'s per-tile passage tables, flags, walk and locate filters, access masks, crossings, the reachability graph and `IsReachable` (with `MinY`), `IsPassageOpen`; `Scene/NavigationPassages` (the effective state); §5.7 step 4d's sync, guard and `OnNavPassageChanged`; `Engine` agents under `NavAccess`; the `NavAccess` component; the bindings, `Engine.d.luau`, the bindings fuzz family; `NAV_ACCESS_UNKNOWN_KEY` with its fixture; the suite extended to the brief's checks in every mode (gates 2 to 4).
- **W73.3, coverage, view, Perf and documents (~1.5):** the navigation view's passages; the recording suite and `NavigationPassages.replay` (`NavigationPassagesReplay.jsonl`, 7002); the Python play, validation and view cases; Perf's metric; Architecture, the Roadmap, the Backlog, the skills, the references.

### 3. Design defaults: M73 Doors that change paths

**What M73 adds:** two components, navmesh format 3, a pure passage module in Asset, a Scene evaluation of passage state, a passage sync inside §5.7 step 4d, two script functions, a fifth `FindPath` value, four option keys, one callback, two validation codes, two `navigation.bake` result fields, one perf metric, two FeatureTest scaffolds, scenes' suites and a replay.

**What it does not add:** a `PlaySessionPhase`, settings section, automation method or MCP tool, stats field, state-hash block, `IScriptHost` member, enum, golden, pass, pipeline, fuzz target, module, vendored library or project upgrade. It touches no renderer, physics, audio or `ProjectSettings` file, `PlaySession.h`, `RegisterBindings.cpp` (the `Navigation` module exists, `Scripting/RegisterBindings.cpp:54`) or `RegisterMethods.cpp`.

**A. Components** (`Scene/Components/NavPassageComponent.h`, `NavAccessComponent.h`; `Scene/Registration/NavigationRegistration.cpp`; ADR 0042's rule: new components, so no existing scene's canonical form moves):
- **`NavPassage`** (version 1, category Navigation after `NavObstacle`, requires Transform, script-visible): "A doorway, gate or bridge the next bake marks in the navigation mesh, which scripts open and close at run time: a closed passage is a wall to paths and the crowd, except for the queries and agents that hold its Key."
  - `HalfExtents` Vec3 `[0.75, 1.25, 0.5]`, each [0.01, 10000] m: the box along the entity's axes, scaled, turned by its yaw only (`NavModifier`'s rule, `NavigationBakeInput.cpp:318-344`); bake input; `Scriptable = false` (`Reflection/FieldInfo.h:49`: a script write would change nothing until a rebake).
  - `Cost` Float `1`, [1, `MaxNavAreaCost`]: how many times its length a path through the passage costs; bake input; `Scriptable = false`.
  - `Open` Bool `true`; `Key` String `""` (0 to `MaxNavPassageKeyLength` 32 bytes; empty: no key passes it closed); `ClosedByObstacles` Bool `false` (also closed while a `Box` `NavObstacle` covers its baked box). Script-writable run-time state.
- **`NavAccess`** (version 1, category Navigation after `NavPassage`, requires Transform, script-visible): "The passages the entity may use and avoid: an Engine NavAgent's moves follow it, and a query's options take it with Access."
  - `Keys` Array<String> `[]` (closed passages holding one of these keys pass); `Avoid` Array<String> `[]` (passages holding one of these keys never pass, open or not); `AvoidPassages` Array<EntityRef> `[]` (these passages never pass). Each at most `MaxNavAccessEntries` 32 entries, keys 1 to 32 bytes (a component `Validate`, as `NavAgent`'s `AgentType`, `NavigationRegistration.cpp:87-97`).
  - A component, not `NavAgent` fields: fields would move every scene holding a `NavAgent` and `NavigationCrowd.replay`'s hash.

**B. Navmesh format 3** (`Asset/NavMeshData.{h,cpp}`; `FormatVersion` 3, the source's newest; `ReadNavMeshSource` reads 1, 2 and 3; the cooked payload is version 3):
- `NavMeshData::Passages` (after `Links`): `NavMeshPassage {UUID Entity; std::array<glm::vec2, 4> Corners; float MinY, MaxY}`, the baked yawed box (as `NavBakeModifier`, `NavigationBakeInput.h:88-97`), sorted by UUID, unique, at most `MaxNavMeshPassages` 4,096. The box is stored so `ClosedByObstacles` tests the geometry the polygons were baked from, the view draws it, and carving re-assigns polygons (J).
- `NavMeshTile::PolygonPassages`: empty or one `uint16` a polygon (0 none, else 1 + the table index), after the detail triangles (`uint32` count: 0 or the polygon count).
- `NavMeshTileLink::Passage` (`uint16`, 0 none), after `Link`.
- `ValidateNavMeshData` adds: the table sorted by UUID without duplicates, within 4,096, each box finite, within `MaxNavMeshCoordinate`, `MinY <= MaxY`; a tile's passage count 0 or its polygon count; every index at most the table's size. An entry no polygon or link names is valid (the bake reports it). `DeserializeNavMeshPayload` checks each count against its limit and the bytes left before it allocates, as today; versions 1 and 2 read with no passages.

**C. The bake** (`Scene/NavigationBakeInput.{h,cpp}`, `EditorCore/Navigation/NavMeshBuilder.cpp`, `NavigationBake.{h,cpp}`, `EditorCore/Automation/NavigationMethods.cpp`):
- **Input:** `NavBakePassage {Entity, Corners, MinY, MaxY, Cost}` of every effectively enabled `NavPassage` in canonical order (a world's islands' with their derived ids, as links); `SerializeNavigationBakeInput` appends a tagged passages block only when passages exist (M51's links precedent, `NavigationBakeInput.cpp:663`), so every committed mesh stays current and no `NAV_MESH_STALE` appears; `NavigationBakeInputVersion` stays 1. A passage's `Cost` joins the distinct costs (`NavMeshBuilder.cpp:748-779`).
- **Marking, per tile, after the Cost boxes:** every passage box meeting the tile is marked with `rcMarkConvexPolyArea` with a temporary colour area, so the last mark wins: NotWalkable (before the erosion, null spans never re-marked) over Passage over Cost and HeightBands. Colours come from `ColourNavPassages` (J): passages whose boxes, grown by one cell, touch take different colours, greedily in UUID order; colour ids count down from 62, above every cost and band id (which count up from 1), and the two never meet. A passage inside a HeightBands box takes one id per band parity, so its polygons split by band as today's do. A tile that needs more ids than the mesh's costs leave fails the bake with Validation naming the tile and its passages (the hint: fewer distinct costs, or passages apart).
- **Assignment, after `rcBuildPolyMesh`** (regions, so polygons, never span two areas): `AssignNavPassagePolygons` (J) gives each polygon of a colour id the passage of that colour whose box holds its centroid in XZ (the mean of its vertices), else the nearest such box (ties by UUID); its final area is the passage's cost area (walkable at cost 1); other polygons keep theirs. A `NavLink` whose entity holds a `NavPassage` takes its index.
- **Result:** `NavigationBakeAgentSummary::Passages` (polygons marked) and `NavigationBakeResult::EmptyPassages` (passages that marked no polygon and no link for any agent type), `navigation.bake`'s `agents[].passages` and `emptyPassages` (`EntitySummary`s, islands' as `skippedBodies` name them).
- **The file:** the bake writes version 3 for every mesh; a scene without passages bakes the polygons, areas, detail and links it baked before (a pinned case), so a rebaked mesh answers every query as its version 2 did.

**D. Run time** (`Navigation/NavigationWorld.{h,cpp}`):
- **At `Create`**, per agent type: the passage table (a copy), a per-tile passage table (one `uint16` a polygon, keyed by the tile's `userId`, J) and a per-link table; Detour flags `NavPolyWalkableFlag` (0x1) on every polygon and link and `NavPolyPassageFlag` (0x2) also on passage polygons and links (the filter's fast path; other bits reserved, J); every passage open with an empty key until the first sync. A **reachability graph** (J), **two-level**: per tile, a per-tile function keyed by the tile's `userId` builds the tile's nodes (its groups of non-passage ground polygons joined by Detour links both ways within the tile, each passage's joined polygons in it, each off-mesh link starting in it) and the directed edges between them; a top level holds the directed edges between tiles' nodes (Detour's portal links across tile borders and off-mesh links landing in another tile). Built in O(polygons + links), tiles in `userId` order and polygons in order within a tile; a tile change rebuilds its tile's level and the top level's edges that touch it, so phase 16's carving rebuilds a tile without rebuilding the graph (the carving research's coordination request 1, `bin/Reviews/P14/research/carving.md`).
- **State:** `SetPassageStates(states) -> changes` (open and key per table entry; returns the entries whose open or key changed, in table order) and `GetPassageCount`, `GetPassage`, `FindPassage(UUID)`, `IsPassageOpen(index)`, `GetPassageKey(index)`; a key-to-passages index rebuilt when a key changes.
- **Access:** `MakePassageAccess(keys, avoidKeys, avoidPassages) -> NavigationPassageAccess` (allow and avoid bit sets over the table, from the key index: O(entries x passages holding them)); `NavigationQueryOptions::Access` points at one (null: no key, nothing avoided).
- **The filter's two modes.** **Walking** (search, `Raycast`, `MoveAlongSurface`, `FindRandomPointAround`'s spread, reachability): a flagged polygon or link passes when its passage is (open and not avoided) or (closed, keyed and not avoided); everything else as today (`MinY` included). **Locating** (both ends of `FindPath`, `Raycast` and `MoveAlongSurface`, `FindClosestPoint`, `FindRandomPoint`'s draw): passage state ignored, `MinY` kept. So a goal inside a locked room is found and is unreachable (`Complete` false, `Cut` false) instead of snapping to the nearest open polygon; a start in a closed doorway leaves it either way (Detour never filters the start polygon).
- **`FindPath`** lists the passages its corridor crosses, in corridor order, each once a run: `NavigationPassageCrossing {Corner (the last straight-path corner before it), Passage (index), Open}`, from the corridor and the straight path's polygon references (as link crossings, `NavigationWorld.cpp:1084-1091`); a link on a passage counts.
- **`IsReachable(agent, from, to, options) -> std::optional<bool>`:** both ends located (nullopt without a point within `NavigationEndpointSearchDistance`), then a breadth-first walk of the graph under the access masks (the start node always entered); with `MinY`, a breadth-first walk of polygons under the walking filter instead (the graph does not hold heights). `Obstacles` is refused (asserted; FindPath's only, as today). It agrees with `FindPath`'s `Complete` wherever no cap cuts the search.
- **A mesh without passages** answers every query bit for bit as before: no flag 0x2, no table lookup.

**E. The session** (`Scene/NavigationPassages.{h,cpp}` new; `Session/NavigationAgents.{h,cpp}`; `Session/PlaySession.cpp`; Scene does not include Navigation, `Scripts/ModuleRules.json`):
- **`EvaluateNavPassages(const Scene&, std::span<const NavMeshPassage>, std::vector<NavPassageState>&) -> size_t`** (Scene): per table entry, the entity by UUID (counted in `EntitiesVisited`, M43's rule); absent, pending destruction, or its `NavPassage` not effectively enabled: open, empty key; else `Open && !(ClosedByObstacles && a Box NavObstacle of an effectively enabled entity overlaps the entry's baked box in XZ, separating axes of the two yawed rectangles, with overlapping vertical spans)`, from `CollectNavObstacles` (`Scene/NavigationObstacles.h:49`), collected once a call and only when an entry holds `ClosedByObstacles`. A `Cylinder` obstacle (a walker) never closes a passage. Float arithmetic only.
- **§5.7 step 4d** (`PlaySession.cpp:2464-2469`), in Play and Simulate, a world phase: first **the sync** (`SyncNavigationPassages`: evaluate, `SetPassageStates`), when the session's mesh holds passages; then, in Play, `OnNavPassageChanged(passage, open)` for each change in table order, through `ScriptEngine::DispatchNavPassageChanges` (frozen `ScriptEngine.h`, a reviewed change): every started, enabled instance not pending destruction whose behaviour defines it, in (ExecutionOrder, canonical entity, slot) order from a snapshot taken before the first call (`OnLocaleChanged`'s shape, `ScriptEngine.h:235-247`), unstarted instances not holding it (their `OnStart` reads the state); then the crowd, each `Engine` agent's `MoveAlongSurface` under its `MinY` and its entity's `NavAccess`. The guard becomes "no passage in the mesh and no `NavAgent`".
- **Starts:** the session's start and every scene replacement sync once when they build the world (`PlaySession.cpp:2290`, `:1402`, `:1438`), before the first startup callback, without an event.
- **Timing:** a write in a tick's scripts reaches the crowd in that tick's step 4d and every query from then on (the brief's "from the next fixed step"); a handler sees the new state; the world pause holds the sync and its events until the world resumes, queries meanwhile reading the last synced state.
- **Hash:** `NavPassage` and `NavAccess` are scene components, so switches and keys are in the state hash; the world's tables are derived from them as they stood at the tick's step 4d sync. A later write (an `OnNavPassageChanged` handler, a physics callback in step 6, the frame phase) reaches queries at the next step 4d (timing), so a checkpoint may hold a write the world has not synced yet: deterministic, since the sync is a function of the hashed components at step 4d, but the hash covers the components, not the synced tables. No hash block, no replay format change; M71's per-entity walk covers both components.

**F. Script API** (`Scripting/Bindings/Navigation.cpp`, `Scripting/Bindings/Script.cpp`, `Asset/ScriptData.cpp`; `Resources/Scripting/Engine.d.luau` regenerated):
- **`NavigationQueryOptions`** gains `Keys: {string}?`, `Avoid: {string}?`, `AvoidPassages: {Entity}?` (each at most 32 entries, keys 1 to 32 bytes) and `Access: Entity?` (that entity's `NavAccess`, added to the given ones; nothing without one). `FindPath`, `Raycast`, `RandomPoint` (its spread round a center) and `IsReachable` take them; `ClosestPoint` refuses them (it locates; the W62.2 review's rule for `AroundObstacles`).
- **`Navigation.FindPath`** returns a fifth value `{NavigationPassageCrossing}?` (alias `{Corner: number, Passage: Entity, Key: string, Open: boolean}`: corners[Corner] is where the path enters it; nil when it crosses none); the four values before it unchanged.
- **`Navigation.IsReachable(from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> boolean?`** (nil when either end is more than 2 m from the mesh or there is no mesh); **`Navigation.IsPassageOpen(passage: Entity) -> boolean?`** (the synced state; nil for an entity the mesh has no passage of). Both pure/read, every mode.
- **Callback** `OnNavPassageChanged(self: ScriptInstance, passage: Entity, open: boolean) -> ()`, appended after `OnSubSceneUnloaded` (`Script.cpp:657`) and in the reserved names (`ScriptData.cpp:77`): delivered when a passage's synced open state or key changes.
- **Proxies:** `NavPassage` (`Open`, `Key`, `ClosedByObstacles`), `NavAccess` (`Keys`, `Avoid`, `AvoidPassages`), from the registry.
- The bindings fuzz family `Navigation` (`Tests/Source/Engine/Session/ScriptBindingFuzzTests.cpp:184-186`) gains the four keys, `IsReachable`, `IsPassageOpen` and the proxies' writes.

**G. Automation and editor:** no new method (M62's precedent: `entity.*`, `edit.batch`, `component.schema`, `prefab.*`; queries through `script.eval`); `navigation.bake`'s two result fields (C). The navigation view (`Scene/NavigationDebugDraw.{h,cpp}`, edit and play) draws each passage polygon's edges and links in its state's colour (`NavigationDebugPassageOpenColor` green, `...ClosedColor` red; state from `EvaluateNavPassages`, so play shows it within a tick) and each passage's baked box outline, as a `Box` obstacle's (`NavigationDebugDraw.cpp:138-152`); absolute float lines, which M68's one rebase brings into render space where they enter the snapshot, with no M68 hunk in `NavigationDebugDraw.*` (M73's). The inspector is generic.

**H. Validation** (`Scene/NavigationValidation.{h,cpp}`, `ProjectValidator.cpp`, `Tests/Data/Generate/MakeValidationFixtures.py`, `Tests/Data/Validation/`), appended after `RENDER_VOLUMETRIC_FOG_EMPTY` (`ProjectValidator.cpp:325`) in the ledger's order:
- **`NAV_PASSAGE_EMPTY`** (Warning, not fixable): a `NavPassage` the scene's loaded mesh holds no polygon or link of for any agent type (a doorway narrower than twice the agent radius, a box off the floor, or added since the bake, with `NAV_MESH_STALE`); a world's islands' passages checked as the bake places them and reported on the anchor (`NAV_LINK_INVALID`'s rule). Fixture: a navmesh baked over nothing and a passage (with `NAV_MESH_STALE`).
- **`NAV_ACCESS_UNKNOWN_KEY`** (Warning, not fixable): a `NavAccess` key (in `Keys` or `Avoid`) that no `NavPassage` of the scene (a world's islands' included) holds, or an `AvoidPassages` entry naming no `NavPassage`.
- Ranges and lengths are the components' type rules (`COMPONENT_FIELD_OUT_OF_RANGE`); a moved or new box is `NAV_MESH_STALE`.

**I. Perf** (`Scripts/Perf.py`'s `navigation` part, beside `navigation_crowd`, `:2407`; `Scripts/Lib/perf.py`; `Tests/Automation/test_perf.py`; warning-only, a `--renderer none` editor):
- **`navigation/Town45/switchTickMs`, budget 1.5 ms (Release; UNVERIFIED until W73.3 measures it):** a generated town in Perf's copy (`Assets/Perf/NavigationTown45.scene`): 45 box buildings with doorways in a 300 m core, 55 door passages (10 back doors, keys "House1".."House45" and "Inn"), baked with `navigation.bake`; 25 `Engine` agents running FeatureTest's `Errand` behaviour (`IsReachable`, then `FindPath` with their `Access`, re-planning in `OnNavPassageChanged` when a passage their path crosses changes) and a `Doors` behaviour switching three passages every 30 ticks; the median over 8 one-tick lockstep `play.step` calls (`render` None) at the switching ticks after a warm-up: the whole tick with its sync, events, reachability and re-plans.
- `BUDGETS` takes it after `volumetric/StormUltra/gpuCostMs` (`Scripts/Lib/perf.py:119`), pinned relative to the entry before (`budgets.index(...) + 1`); `CAPTURE_PARTS` unchanged (16).

**J. What M73 freezes for the carving extra** (the owner's phase 16 extra rebuilds tiles round obstacles with DetourTileCache, whose layers keep an area a cell and whose `dtTileCacheMeshProcess::process(params, polyAreas, polyFlags)` sets each rebuilt polygon's area and flags: upstream v1.6.0, not vendored, UNVERIFIED in this repository). Changing any of these after M73 needs a reviewed change recorded in ADR 0091's ledger:
1. **Format 3's passage fields:** the table (`Entity`, the baked box, sorted by UUID; index = position), `PolygonPassages` (0 none, else 1 + index) and `NavMeshTileLink::Passage`. Carving's format 4 appends its tile layers and colour tables after them and reads 1 to 3.
2. **The colouring:** `ColourNavPassages(tile bounds, cell size, the passages meeting the tile, free ids)` in `Asset/NavMeshPassages.{h,cpp}`: pure, greedy in UUID order, ids from 62 down, one per band parity inside HeightBands; the marking happens on the compact heightfield before the regions. It is the **non-carving bake's**, frozen so that a rebake keeps its passage indices. A carving agent type's tiles do not call it: they carry per-tile (area, passage) classes in their layers (carving's format 4), which removes the 62-id budget for them; that is carving's planned departure at its §4.5 step 2 (`research/carving.md`), so phase 16 needs no ledger amendment for it.
3. **The assignment:** `AssignNavPassagePolygons(polygons' colour areas and vertices, colour -> passages, the boxes, the costs' areas) -> (passage per polygon, final area per polygon)`: pure, the centroid rule with the nearest-box fallback; the **non-carving bake's**, frozen with the colouring. A carving tile maps each rebuilt polygon's class to its passage exactly (regions never span classes), with no centroid test.
4. **Area ids:** costs from 1 up, the two band areas after them, colours from 62 down (temporary, the non-carving bake's), 63 walkable; a passage polygon's final area its cost's.
5. **Detour flags:** 0x1 every polygon and link, 0x2 passage polygons and links; the other 14 bits unused and reserved for carving.
6. **Run-time tables per tile:** the passage index per polygon keyed by the tile's `userId`, so a rebuilt tile replaces its own vector; the reachability graph two-level (3D): each tile's nodes (ground groups, passage polygons, links) built by one per-tile function keyed by the tile's `userId`, a top level of the edges between tiles, so a tile change rebuilds its tile's level and the top level's edges that touch it. (M51's flat `LowestHeights` and area sums are carving's to restructure.)
7. **Semantics:** `Open`, `Key`, `ClosedByObstacles`, the access masks, locating versus walking, `OnNavPassageChanged`; carving decides only whether an obstacle also carves, never what a passage means.
8. **The bake input's passages block** (its tag and layout; carving appends its own) and `navigation.bake`'s `passages` and `emptyPassages`.

What carving relies on is items 1 and 4 to 8: the table and index semantics, the area ids, the flags, the per-tile tables and graph, and the semantics; items 2 and 3 bind the non-carving bake, whose rebake keeps its passage indices.

**K. FeatureTest** (every gate in each mode; IdSeed block 7000-7099):
- **`Scaffold/NavigationPassages.jsonl`** (IdSeed **7001**, `Renderer` none): `Assets/Scenes/NavigationPassages.scene` baked by the scaffold's `navigation.bake`: an inn of two rooms with a front and a back door (`Key` "Inn"), a cellar under it reached by a ladder `NavLink` on a passage (`Key` "Cellar"), a workshop door (`Key` "Workshop", `Open` false, `Cost` 2), a footbridge passage (`ClosedByObstacles` true) and a pushable handcart (Dynamic body, `Box` `NavObstacle`); the innkeeper (Engine agent, `Errand` behaviour), the housekeeper (`NavAccess {Keys = {"Workshop"}, AvoidPassages = {Footbridge}}`), the stationmaster (`NavAccess {Avoid = {"Cellar"}}`), a `Doors` behaviour locking and unlocking on `Fire` (front), `Jump` (back) and `Attack` (workshop). Scripts `Assets/Scripts/NavigationPassages/Errand.luau`, `Doors.luau`. Suite `Assets/Tests/NavigationPassages/NavigationPassages.test.luau` (Editor, Release, Dist; `Isolation` Case): the brief's checks (Acceptance), `ClosedByObstacles` with the cart pushed on and off, the ladder's passage closing its link, every field off its default (gates 1, 4), every new function, option key and the callback (gates 2, 3). W73.1 lands the scene and the proxy case; W73.2 the rest.
- **`Scaffold/NavigationPassagesReplay.jsonl`** (IdSeed **7002**): the recording suite `Assets/Tests/Record/NavigationPassages.test.luau` (Editor) and `test.run {record}` into `Assets/Tests/Replays/NavigationPassages.replay`: a morning of 900 ticks with the three doors locked and unlocked by input, the errand re-planning; its expectations at the end; the input check fails it without its input.
- Listed in `Scaffolds.json` after `GoldenVolumetricHardCone.jsonl` (6301), before `Suites.jsonl`, in the train's order; `Suites.jsonl` binds the two suites.
- FeatureTest's `Navigation`, `NavigationLinks` and `NavigationCrowd` meshes rebake at version 3 (polygons unchanged; their replays verify at their kept hashes).

**L. Python** (`Tests/Automation/test_navigation.py`): the bake's `passages` and `emptyPassages`; in play, `entity.update` of a passage's `Open`, `play.step`, then `script.eval` of `FindPath`, `IsReachable` and `IsPassageOpen`; `project.validate`'s two codes; with `require_gpu()`, the navigation view's annotated `viewport.screenshot` showing an open and a closed passage in their colours (M62's overlay case, `:367`).

**M. Documents:**
- **Architecture:** §5.3 (two rows after `NavObstacle`), §5.7 step 4d (the sync, the event, the guard), §6.13 (format 3, the passages' bake, the run time's two filter modes, the reachability graph, what carving builds on), §11.3 (the callback), §11.5 (`Navigation`'s functions and options), §13.7 (the codes), §15.5 (the scene and replay), §18's M73 row.
- **`Docs/Backlog.md`:** §2's Navigation row (`:104`): run-time passages done in M73; carving the owner's phase 16 extra (ADR 0091), no longer "out"; §6 `:509`: a lane an obstacle closes is closed where a `ClosedByObstacles` passage marks it; `:501` stays true (no rebake); §1's M73 row's landed note.
- **The skills:** game-building's `navigation.md` (the door pattern: a static marker with the passage, the leaf a body; keys; the handcart; the ladder; the bake's colour budget; M72 adds the `AudioPortal` at its merge), luau-gameplay's `navigation.md` (the options, the fifth value, `IsReachable` before `FindPath`, the re-plan pattern, the timing), game-debugging's validation-code table.
- **ADRs:** ADR 0083 and ADR 0070 status notes at the landing (format 3; the filter's modes).
- **Header comments** of `NavMeshData.h`, `NavigationWorld.h`, `NavigationAgents.h`, `NavigationBakeInput.h`, `NavigationDebugDraw.h`, `ScriptEngine.h`.
- **The generated references:** `Docs/Reference/*` (`Components.md`, `ScriptAPI.md`, `Validation.md`, `Automation.md`, `Methods.json` with `navigation.bake`'s result fields, the schemas), `Engine.d.luau`. `Tools/MCP/catalog.json` holds the tools' input schemas only, so `navigation.bake`'s result fields leave it unchanged (only M71 changes it this phase); `GenerateDocs.py --check` confirms it.

### 4. The research's questions, decided

1. **Carving (the research's owner question 1, its LIMIT?):** the owner's separate extra in phase 16, building on M73 (the owner's answer; the lead's placement, `planning-notes.md`). M73 delivers `ClosedByObstacles` and freezes 3J. No Backlog row.
2. **A passage index per polygon** (format 3) over an area per passage (62 ids against about 55 town doors and shared with costs) or the index in Detour's flags (16 bits, coupled to Detour): the side table is the filter's existing pattern; one flag bit is its fast path.
3. **The bake splits the doorway** (passages marked before the regions); marking polygons at run time is rejected: they straddle a doorway, so a closed door would close a slab of each room.
4. **Ends are located whatever the passages' state;** closed passages are walls to walking, never to locating (the research's rule).
5. **`IsReachable` takes `MinY`** through a polygon walk (the research refused it): a departure, so no option leaves the query without an answer.
6. **`AvoidPassages` and `Access`** are added to the research's `Keys` and `Avoid`: a passage without a key (the footbridge) can be avoided by name, and "per `NavAgent`" (item 2) reaches queries without copying lists.
7. **The box and the cost are hidden from scripts** (`Scriptable = false`; the research had them read-only): `FieldMeta` has no script-only read-only flag, and a script has the entity's `Transform`.
8. **The event fires on a change of the open state or of the key** (the research: open only): a rekeyed closed door stops a key holder, which item 4 must tell; it is a broadcast in execution order (the research's shape), so each citizen's behaviour re-plans.
9. **The baked box is stored in the table** (the research stored the entity only): `ClosedByObstacles` tests the geometry the polygons came from, the view draws it, and carving re-assigns polygons.
10. **Passages inside HeightBands keep their bands** (one colour id per parity): a gap in the research's precedence rule closed.
11. **An entity the scene does not hold is open** (the research's rule), as its baked polygons are walkable: an unloaded island's passages and a destroyed marker; a disabled `NavPassage` likewise.
12. **`NavAccess` is a component,** not `NavAgent` fields (ADR 0042's rule; `NavigationCrowd.replay` keeps its hash).
13. **The bake writes version 3 always;** committed version 2 meshes read as today until rebaked; FeatureTest's three rebake at W73.1 with their replays' hashes kept. The carving research's coordination request 2 (write format 3 only when passages exist, so that committed meshes keep their bytes; `bin/Reviews/P14/research/carving.md`, "Coordination requests") is declined: one format a bake writes is simpler, and FeatureTest's meshes are regenerated anyway; the games' version 2 meshes read unchanged.
14. **A door that is both** a path and a sound opening holds a `NavPassage` and M72's `AudioPortal` (the research's "Across the group"): their states differ (an unlocked closed door blocks sound but not walkers; a raised bridge closes paths and is no opening) and so do their boxes; one shared component would couple two milestones' formats.
15. **`Character` agents are not filtered:** their walk is physics; the leaf's collider stops them (correction 4).
16. **No automation method:** M62's precedent; the queries and states are one `script.eval` away, the components `entity.*`'s.

### 5. Approvals

None. No library is downloaded or vendored (Recast and Detour v1.6.0 as vendored); DetourTileCache is the carving extra's, not M73's.

### 6. Determinism, platforms and goldens

- **Determinism.** Passage state is component data in the hash; the sync reads it from hashed components in table (UUID) order; the overlap test is float arithmetic only; the graph and its walks follow polygon indices and UUIDs; the event's order is the table's and the execution order's; nothing reads the wall clock. `NavigationPassages.replay` pins it in the editor's Debug and Release and the exported Release and Dist runs.
- **No committed hash moves:** existing scenes hold no passage, so step 4d's guard and the flag's fast path leave them untouched; `NavAccess` is a new component; FeatureTest's three meshes rebake to identical polygons. Every committed replay verifies at its kept hash.
- **`project.upgrade`:** none (no settings section, no component version). The untracked showcase games read their version 2 meshes as before.
- **Goldens:** none added or moved (78; the six editor-UI images byte-identical: no golden scene draws a passage).
- **Fuzz:** no new target (55): the `NavMeshData` target's seeds gain a format 3 payload with passages, tile passages and link passages, so the unit suite's seeded case covers the new reader now; its long fuzz is phase 16's hardened gate (ADR 0091). The bindings fuzz family grows (F).
- **The next hardened gate's subjects:** `NavigationPassages.scene` in the soak (its doors cycle), the new units in the sharded ASan run, the suite in the ASan feature run.
- **Platforms.** Windows only is verified; nothing platform-specific.

### 7. Process

- **One builder** in its own worktree, the three waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Frozen headers.** `ScriptEngine.h` gains the dispatch member only, a reviewed change; `PlaySession.h` and `ScriptHost.h` do not change.
- **Checkpoint commits** run their targeted checks: the `NavMeshData`, `NavMeshPassages`, `NavigationBakeInput`, `NavMeshBuilder`, `NavigationBake`, `NavigationWorld`, `NavigationPassages`, `NavigationAgents`, `ScriptNavigation`, `NavigationDebugDraw`, `ProjectValidator` and registration cases; the bindings and `NavMeshData` fuzz cases; `test_navigation.py`; `Scaffold.py` and `--check`; the feature suite in Debug and Release; the determinism suite's navigation replays; at W73.3, whose suite runs in Release and Dist and whose replay the exported runs verify, `Test.py --suite feature --config Release`, then `--suite export --config Release,Dist`, then `--suite determinism` (each with `--require-gpu`), so the determinism suite reads current exported reports; `MakeValidationFixtures.py --check`; `GenerateDocs.py --check`. The GPU only for the feature runs and W73.3's overlay case, under the machine locks.
- **The landing.** Phase 14's one batch, M73 first: its merge meets nothing on the tree and takes no adaptation; it appends first in `BuiltinComponents.h`, `ProjectValidator.cpp`, the callback lists, `Scaffolds.json`, Perf's three files and the documents, and runs the navigation unit cases, `test_navigation.py`, the feature suite in Debug and Release, then the export suite (Release, Dist), then the determinism suite (`--require-gpu`). M70, the last lander, sets 0.15.0, regenerates FeatureTest (every replay at its kept hash), renders the editor-UI images, regenerates the references and runs the gate.
- **The gate:** the last lander's `CI.py --require-clang-cl` from the landing worktree, after the merge review's findings are fixed (ADR 0091).

### 8. Reservation needs

Today's values are read at `f33b9b52`. ADR 0091's phase 14 ledger is the rule.

| Allocation | Today (`f33b9b52`) | M73 |
|---|---|---|
| ADR | 0090, M67 | 0097 |
| Components, categories | 94 in 22; Navigation's 5 end at `NavObstacle` (`BuiltinComponents.h:178`) | **+2** `NavPassage`, `NavAccess` after `NavObstacle`: 96, 22 |
| Registry enums | 53 | none |
| Validation codes | 102 (`Docs/Reference/Validation.md`; the list ends `RENDER_VOLUMETRIC_FOG_EMPTY`, `ProjectValidator.cpp:325`) | **+2** `NAV_PASSAGE_EMPTY`, `NAV_ACCESS_UNKNOWN_KEY`: 104; +2 fixtures |
| Settings sections | 13 | none |
| Script API | 23 namespaces (ADR 0088's count, kept by the ledger: 21 module tables and the `Color` and `Quat` types); `Navigation` 5 functions (`Navigation.cpp:357-382`) | `Navigation` **+2** (`IsReachable`, `IsPassageOpen`); `FindPath` +1 value; `NavigationQueryOptions` +4 keys; **+1** alias `NavigationPassageCrossing`; +2 proxies |
| Callbacks | 30 (`ScriptData.cpp:64-77`) | **+1** `OnNavPassageChanged`: 31 |
| `IScriptHost`; `ScriptEngine` | `GetNavigation` (`ScriptHost.h:260`) | none; `ScriptEngine` +1 dispatch member (frozen, reviewed) |
| Methods, MCP tools | 129, 87 | none; `navigation.bake` result **+2** fields (`agents[].passages`, `emptyPassages`) |
| Formats | NavMesh `FormatVersion` 2 (`NavMeshData.h:215`), source 1 and 2 read; `NavigationBakeInputVersion` 1 | **3** (source and cooked; 1 to 3 read); bake input version 1 with a tagged passages block |
| Engine constants | `MaxNavMeshLinks` 65,535, `MaxNavMeshAreaCosts` 62 (`NavMeshData.h:78`, `:130`) | +`MaxNavMeshPassages` 4,096, `MaxNavPassageKeyLength` 32, `MaxNavAccessEntries` 32, `NavPolyWalkableFlag` 0x1, `NavPolyPassageFlag` 0x2 |
| `PlaySessionPhase`; state-hash blocks | §5.7 step 4d `NavigationAgents` | none (the sync is inside step 4d) |
| Stats; passes, pipelines, layouts, snapshot | 67 view fields; 45, 58, 109, 41 | none |
| Goldens | 78 | none |
| Perf | 36 budgets (`Scripts/Lib/perf.py:106-119`), 47 metrics, 16 parts (ADR 0090 decision 8) | **+1** `navigation/Town45/switchTickMs` (1.5) in `navigation`, after `volumetric/StormUltra/gpuCostMs`: 37, 48, 16 |
| Fuzz targets | 55 (`Tests/Data/Fuzz/Targets.json`) | none; `NavMeshData`'s seeds +format 3; bindings family `Navigation` grows |
| FeatureTest | 158 scaffolds (highest IdSeed 6401), 152 suites, 43 replays, 153 scenes | **+2 scaffolds (7001, 7002), +2 suites, +1 replay, +1 scene**: 160, 7002, 154, 44, 154 on its branch |
| Soak subjects (next hardened gate) | per ADR 0090 | +1 |
| `EngineVersionString` | 0.14.0 | none (0.15.0 is M70's) |

**Contended files and M73's regions** (line numbers at `f33b9b52`; ADR 0091's ledger is the rule):
- **Appended first in train order:** `Scene/Components/BuiltinComponents.h` (after `NavObstacleComponent`, `:178`); `EditorCore/Project/ProjectValidator.cpp` (two codes after `:325`, their infos after `:748`, checks in `CheckNavigation`, `:1928`); `Asset/ScriptData.cpp` (`:77`) and `Scripting/Bindings/Script.cpp` (after `:657-659`); `Scripting/ScriptEngine.{h,cpp}` (the dispatch beside `NotifyLocaleChanged`); `Session/PlaySession.cpp` (§5.7 step 4d `:2464-2469`; the world's creation `:1402`, `:1438`, `:2290`), with M71 appending after; `Scaffolds.json` (7001, 7002 after 6301), `Suites.jsonl`; `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `Tests/Automation/test_perf.py`; `Tests/Data/Generate/MakeValidationFixtures.py`; `Tests/Data/Scenes/AllComponents.scene`; Architecture, the Roadmap, the Backlog, the skills; the generated references, regenerated, never merged.
- **M73's alone (navigation, the ledger):** `Asset/NavMeshData.{h,cpp}`, `Asset/NavMeshPassages.{h,cpp}` (new); `Navigation/*`; `Session/NavigationAgents.{h,cpp}`; `Scene/NavigationBakeInput.*`, `NavigationValidation.*`, `NavigationDebugDraw.*` (M68's render-space rebase reaches its lines where they enter the snapshot, not in the file), `NavigationPassages.*` (new), `NavigationObstacles.*` (read only); `Scene/Components/NavPassageComponent.h`, `NavAccessComponent.h`; `Scene/Registration/NavigationRegistration.cpp`; `EditorCore/Navigation/*`, `EditorCore/Automation/NavigationMethods.cpp`; `Scripting/Bindings/Navigation.cpp`; their tests and `ScriptBindingFuzzTests.cpp`'s family; `test_navigation.py`; FeatureTest's navigation scaffolds.
- **None:** the renderer's files, `PhysicsSystem*`, `PhysicsWorld*`, `AudioSystem*`, `Project/ProjectSettings.*`, `PlaySession.h`, `ScriptHost.h`, `RegisterBindings.cpp`, `RegisterMethods.cpp`, `ModuleRules.json`, the premake files, `Dependencies.lua`, `Vendor/`, `Core/BuildId.h`.

## Acceptance

The Roadmap's M73 acceptance, each a named test or check (new unless marked):
- "NavMeshData: the artifact names its type and format version, and its loader is registered" (amended: version 3)
- "NavMeshData: a version 3 payload and source round-trip their passages byte for byte"
- "NavMeshData: version 1 and 2 sources read with no passages and answer as before" (a test-local version 2 writer, as `WriteVersion1Source`, `NavMeshDataTests.cpp:184`)
- "NavMeshData: passage tables, polygon passages and link passages outside the format's rules are refused"
- "NavMeshData: 10,000 seeded mutations of a payload never crash" (kept; seeds with format 3)
- "NavMeshPassages: touching passages take different colours in UUID order, counting down from the free area ids"
- "NavMeshPassages: a coloured polygon goes to the passage whose box holds its centroid, else to the nearest box"
- "NavigationBakeInput: passages are read in canonical order and hashed in a block of their own, so a scene without them hashes as before"
- "NavMeshBuilder: a doorway passage's polygons lie inside its box and no polygon straddles its edge"
- "NavMeshBuilder: two touching passages stay apart, and a passage across a tile border keeps its one index"
- "NavMeshBuilder: NotWalkable wins over a passage, a passage over a Cost box, and a passage in a HeightBands box keeps its bands"
- "NavMeshBuilder: a NavLink on a passage's entity carries its index"
- "NavMeshBuilder: a tile needing more passage colours than its free area ids fails the bake, naming the tile and its passages"
- "NavMeshBuilder: a scene without passages bakes the polygons, areas, detail and links it baked before"
- "NavigationBake: the result counts each agent type's passage polygons and names the passages that marked nothing"
- "NavigationWorld: a closed passage walls FindPath, Raycast, MoveAlongSurface and RandomPoint's spread, and opening it lets them through"
- "NavigationWorld: a key passes a closed passage, and Avoid and AvoidPassages keep a query out of an open one"
- "NavigationWorld: a goal behind a closed passage is unreachable, not cut, and its end is not moved"
- "NavigationWorld: a start inside a closed passage leaves it either way"
- "NavigationWorld: FindPath lists the passages its corridor crosses in order, with the corner before each"
- "NavigationWorld: a link on a passage closes with it"
- "NavigationWorld: IsReachable agrees with FindPath under keys, avoidances, one-way links and MinY" (seeded pairs)
- "NavigationWorld: the reachability graph built tile by tile, and one tile's level rebuilt with its top-level edges, equals the graph built whole" (a multi-tile mesh with passages and links across tile borders)
- "NavigationWorld: a mesh without passages answers every query as before"
- "NavigationPassages: a passage's state follows Open, and ClosedByObstacles closes it under a Box NavObstacle but not a Cylinder"
- "NavigationPassages: a passage whose entity is absent, pending destruction or disabled is open"
- "PlaySession: NavigationAgents syncs the passages before the crowd, without a NavAgent too, and not while the world is paused"
- "NavigationAgents: OnNavPassageChanged reaches every started behaviour that defines it in execution order, the changes in table order, for an open state or a key"
- "NavigationAgents: an Engine agent stops at a closed passage and passes it with its NavAccess key"
- "NavigationAgents: a session's start and a scene replacement sync the passages without an event"
- "NavigationAgents: a write to Open reaches the crowd in its tick and every query after it"
- "ScriptNavigation: Keys, Avoid, AvoidPassages and Access reach the walking queries, ClosestPoint refuses them, and FindPath's fifth value lists the passages it crosses"
- "ScriptNavigation: IsReachable and IsPassageOpen answer from the session's synced passages"
- "ScriptNavigation: invalid arguments and unknown agent types raise before any query" (amended: the four keys' limits)
- "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (kept; the `Navigation` family grown)
- "NavigationRegistration: NavPassage and NavAccess follow NavObstacle in Navigation, their ranges and lengths enforced"
- "ProjectValidator: NAV_PASSAGE_EMPTY reports a passage the scene's mesh holds nothing of, an island's on its anchor"
- "ProjectValidator: NAV_ACCESS_UNKNOWN_KEY reports a key and a passage no NavPassage of the scene answers"
- "NavigationDebugDraw: a passage's polygons are drawn in its state's colour and its box outlined"
- the `NavigationPassages` suite in the editor, Release and Dist (gates 1 to 4 for every new entry); `NavigationPassages.replay` verified by the determinism suite in Debug, Release and the exported Release and Dist runs, and failing without its input; every committed replay at its kept hash; every golden byte-identical (78).
- `test_navigation.py` passes (the bake, play, validation and, with a device, view cases); gate 6's two fixtures.
- Perf.py's `navigation/Town45/switchTickMs` within 1.5 ms (warning-only), measured on the gate machine and recorded in the W73.3 record.
- Each regression case run alone against the code without its fix and shown to fail (ADR 0023).

**N04's "How the game will check it":**
- **The inn: the front door locked at 10:00, the 10:15 errand takes the back door and arrives late; both locked, the precondition fails and the branch runs.** The suite's "the front door locked, the innkeeper's errand takes the back door and arrives later" and "both inn doors locked, the errand is unreachable and its branch runs" (`IsReachable` false; `FindPath` `Complete` false and `Cut` false), on "NavigationWorld: a goal behind a closed passage is unreachable, not cut…" and "…FindPath lists the passages its corridor crosses…". The game's clock and branch are the game's.
- **The housekeeper passes the locked workshop door; the stationmaster cannot.** The suite's "the housekeeper walks through the locked workshop door and the stationmaster stops at it" (`NavAccess`, `Access`), on "NavigationAgents: an Engine agent stops at a closed passage and passes it with its NavAccess key" and "NavigationWorld: a key passes a closed passage…".
- **A replay of a morning with three doors locked and unlocked verifies in Debug, Release and Dist.** `NavigationPassages.replay` (three doors by input, the errand re-planning in `OnNavPassageChanged`) in the determinism suite's four runs and the export suite's.
- **The cost of switching a passage in a town of about 45 buildings, measured.** `navigation/Town45/switchTickMs`: 45 buildings, 55 passages, 25 agents, three switches every 30 ticks, the whole switching tick.

## Risks

- **The bake's area budget.** Colours share the 62 ids with the costs and bands a tile holds; greedy colouring keeps a tile to a few, and the failure names the tile and its passages. A doorway narrower than twice the agent radius erodes away, as today; `NAV_PASSAGE_EMPTY` names a passage that marked nothing.
- **Polygon assignment at the box's edge.** Contour simplification moves vertices; the centroid rule with the nearest-box fallback assigns every coloured polygon, and the builder's cases pin a doorway, touching passages and a tile border.
- **Unreachable searches.** An A* to a goal behind a closed door explores the start's whole region (up to the 65,535-node pool in a large town); `IsReachable` first is the documented pattern, which the Perf scene and FeatureTest's `Errand` use.
- **The graph's agreement with the search.** Two answers to one question must agree wherever no cap cuts the search; the seeded agreement case covers keys, avoidances, one-way links and `MinY`. The graph is two-level (per tile, then the edges between tiles), so the tile-by-tile case also pins that a tile's rebuild leaves the graph equal to one built whole (the carving extra's need; W73.2 keeps its +0.5 at risk).
- **Fuzzed reader change.** Format 3 changes the `NavMeshData` target's reader; the unit suite's seeded case covers it now, its long fuzz waits for phase 16's hardened gate.
- **Contention.** `PlaySession.cpp` (4d and the world's creation) with M71 appending after; the callback lists and `ScriptEngine.h` with any phase 14 callback after.
- **Gates.** CPU except the Python overlay case; the feature, export and determinism suites +1 scene and +1 replay (run at W73.3 and at the landing in Release and Dist, so a Dist failure shows before M71's merge); about 41 unit cases; no Debug gpu case.

## Before milestone completion

- [ ] W73.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W73.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W73.3 committed, with the measured `navigation/Town45/switchTickMs`; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: phase 14's batch, M73 first in the ledger's train, reviewed in the merge review; its appends first; the merge review's findings fixed; the last lander's `CI.py --require-clang-cl` green from the landing worktree; main fast-forwarded and pushed (ADR 0091).
- [ ] Architecture, the Roadmap, the skills, the Backlog (§1, §2's Navigation row, §6 `:509`), ADR 0070's and ADR 0083's status notes and the generated references describe what landed; decision 3J's freeze recorded in ADR 0091's ledger for the carving extra.
- [ ] N04's "How the game will check it" met in the cases, suite, replay and metric above, and reported to the Ninth Bell session through the product owner, with the corrections above.
