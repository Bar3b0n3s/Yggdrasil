# 0070 — M51 Tiled navigation

- **Status:** accepted, the milestone's plan and record, in phase 9 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M51's builder amends this record on `milestone/m51` as each wave lands, in "The W51.1 record" to "The W51.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - **Amends** ADR 0045 decisions 4 (format 2: tiles, portals, links), 7 (the tiled bake), 10 (the queries across tiles) and 15 (its first limit), and `Vendor/Detour/VENDOR.md`'s build configuration (`DT_VIRTUAL_QUERYFILTER`, decision 3F).
  - Lead-owned.
- **Date:** 2026-11-26.
- **Decided by:**
  - the product owner: the program, M51's phase, design default and gate (ADR 0060 decisions 2, 4 and 7), the re-recorded `Navigation.replay` (the owner's answer 3), no carving (answer 6) and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's questions (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `998121a2`, engine 0.9.0, with phase 9's setup (`Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md`) to land before the fork. None of the setup's items touches navigation: its asset references by path (item 8) reach no navigation method, and the version stays 0.9.0 until phase 9's last lander (its decision 4). Every value this record calls today's was read at `998121a2`. Line numbers are at `998121a2`; the setup and phase 9's documents commit move some, and the builder re-reads its regions on the fork base.
- **Authority:**
  - Roadmap "Rules for every milestone";
  - ADR 0023; ADR 0028 decisions 10, 11 and 17;
  - ADR 0060 decisions 1, 2, 4, 6, 7 and 9, and the owner's answers 3, 6 and 8;
  - ADR 0045 (M30, the navigation this extends); ADR 0042 decision 1;
  - Architecture §2.2, §5.3, §6.13, §8.10, §11.5, §13.5, §13.7 and §15.
- **Brief:** Skerries' S14 (`Projects/Skerries/Design/EngineTasks/S14-WildlifeNavigation.md`), part 1: item 1 (tiles), item 2 (off-mesh links) and the tide of its 2026-11-23 notes. Items 3 and 4 (crowds, obstacles) are M62's (phase 11).
- **Research:** `bin/Reviews/P8/research/life.md`, its S14 section (N1) and "Across the group". Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief** (S14 part 1):
  - meshes larger than one tile, S06's islands each baking their own (`S14-WildlifeNavigation.md:26`);
  - off-mesh links (a jump, a drop) placed in the editor and through automation, with a cost, which paths use and scripts are told about to play the leap (`:27-28`); all deterministic in the fixed step (`:31`);
  - the notes: the sea floor walkable like the beach, to be left out below a height or the water surface (`:45-47`; with the tide, a run-time exclusion, ADR 0060 decision 9); the world scene at the 4,096-cell limit, 1,700 m at 0.42 m cells (`:51-54`); goats that cannot leap ledges (`:55-57`);
  - its checks (`:35-38`): a goat paths along all of Ridgeback leaping two ledges by links; sixty crabs scatter without overlapping; a goat walks round the parked buggy; their replays verify everywhere.
- **What the engine has today** (each checked at `998121a2`):
  - **One tile per agent type.** `NavigationWorld` builds each agent's Detour mesh with the single-tile `init(data, size, DT_TILE_FREE_DATA)` (`Engine/Source/Engine/Navigation/NavigationWorld.cpp:178`), verifies `getTile(0)` holds every polygon (`:190-193`) and addresses polygon i as `Base | i` (`:36`, `:454`) or by `decodePolyIdPoly` (`:471`, `:480`, `:503`).
  - **The bake** voxelizes one heightfield over the whole input, at most `MaxNavBakeGridCells` 4,096 cells along X and Z (`Editor/Source/EditorCore/Navigation/NavMeshBuilder.h:61`, `NavMeshBuilder.cpp:286-310`), without a border (`:227`).
  - **The asset** (`Asset/NavMeshData.h`, `FormatVersion` 1, `:129`): 1 to 4 agents (`:48`), each one polygon and detail mesh; every neighbour must be a polygon index (`NavMeshData.cpp:140-143`), so no portal flag passes (ADR 0045 decision 4); the source reader takes version 1 only (`:409-411`); `NavMeshImporter::Version` 1 (`AssetPipeline/Importers/NavMeshImporter.h:24`). The fuzz target `NavMeshData` (one of 53 in `Tests/Data/Fuzz/Targets.json`; `Tests/Source/Engine/Asset/NavMeshDataTests.cpp:510`) builds a world and runs every query on each accepted payload.
  - **The components** `Navigation` and `NavModifier` (`Scene/Components/NavigationComponent.h:35-43`, `NavModifierComponent.h:23-28`), hidden from scripts (`Scene/Registration/NavigationRegistration.cpp:92`, `:112`; ADR 0045 decision 5); `NavModifierKind` is `NotWalkable` or `Cost` (`:71-73`). The Navigation category holds those two (`Scene/Components/BuiltinComponents.h:137`) of 73 components (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:50`).
  - **The bake input** hashes `NavigationBakeInputVersion` 1, the settings, the geometry and the modifiers, each modifier's kind as a byte (`Scene/NavigationBakeInput.h:54`, `.cpp:392-434`).
  - **The queries** `FindPath`, `ClosestPoint`, `Raycast`, `RandomPoint` (`Scripting/Bindings/Navigation.cpp:179-200`; `Resources/Scripting/Engine.d.luau:2423-2433`). `Raycast` and `RandomPoint`'s walk around a center are first-party walks over Detour's links (`NavigationWorld.cpp:372-445`, `:457-521`).
  - **The session** builds the world from the scene's first enabled `Navigation` at load (`Session/PlaySession.cpp:214-237`, `:1152`, `:1914`): no phase, no hash block; `IScriptHost::GetNavigation` exists (`Scripting/ScriptHost.h:245`).
  - **Detour** v1.6.0 without DetourCrowd and DetourTileCache (`Vendor/Detour/VENDOR.md:40-43`), no `DT_*` define for the library or a consumer (`:71-74`; `Dependencies.lua:517-529`; `Scripts/CheckBuildConfig.py:169-174`). Its tiled API is vendored: `init(const dtNavMeshParams*)`, `addTile`, `removeTile`, off-mesh connections, `getOffMeshConnectionByRef` (`Vendor/Detour/Include/DetourNavMesh.h:350`, `:370`, `:377`, `:224-244`, `:467`).
  - **No tracked demo holds a `Navigation`** (Rolling Ball, Tetris, Breakout, NativeTest). FeatureTest's `Navigation.scene` does (`Scaffold/Navigation.jsonl`, IdSeed 2701; `CellSize` 0.25), with `Navigation.replay` (`NavigationReplay.jsonl`, 2702) and `navigation/150Agents/tickMs` (budget 8.0, `Scripts/Lib/perf.py:58`).
- **What Detour does across tiles** (read in the vendored sources; corrections to the research's notes):
  - **The reference budget.** With 32-bit references, `maxTiles` and `maxPolys` take `ilog2(nextPow2)` bits each and `init` fails under 10 salt bits (`Vendor/Detour/Source/DetourNavMesh.cpp:255-261`): tile bits plus polygon bits at most 22 (UNVERIFIED in the research, verified here). `maxTiles` is fixed at `init` (`:232-251`).
  - **Portals.** Built with a border, Recast marks an open edge on the tile's border `0x8000 | side` (`Vendor/Recast/Source/RecastMesh.cpp:1255-1283`), which `dtCreateNavMeshData` turns into an external link (`DetourNavMeshBuilder.cpp:527-541`). `addTile` matches neighbours' portals within 1 cm (`DetourNavMesh.cpp:331`, `:337`) and stores each link's part of the edge as `roundf` of a ratio divided by the edge's extent along the border (`:432-446`): a portal without that extent divides by zero.
  - **A border edge carries several links,** each over a part of it. Detour's raycast takes the one whose part holds the crossing (`DetourNavMeshQuery.cpp:2582-2636`); its circle walks clamp the edge to the part and skip off-mesh connections (`:2318-2336`, `:3180-3191`). The engine's walks take the first link on the edge (`NavigationWorld.cpp:412-425`; the research's "would already follow links across tiles", `life.md:531`, holds inside a tile only) and read the edge's vertices for every link (`:483-484`): an off-mesh connection's link to its land polygon has edge `0xff` (`DetourNavMesh.cpp:512`, `:609`), so `FindRandomPointAround` would read past `dtPoly::verts`.
  - **Off-mesh links are tile data.** `dtCreateNavMeshData` stores those that start inside the tile's bounds and within its detail heights ± climb, and budgets the tile's links for every end of the list it is given that lands in it (`DetourNavMeshBuilder.cpp:336-385`). `addTile` snaps each end to the nearest polygon within (`rad`, climb, `rad`), moving the end onto it (`DetourNavMesh.cpp:473-486`, `:573-585`), and silently makes no link where the budget is spent (`:489-519`).
  - **The filter** takes flags and area costs only; a first-party one needs `DT_VIRTUAL_QUERYFILTER` (`Include/DetourNavMeshQuery.h:26-31`, `:44-85`).
- **Corrections to the brief** (each goes to the Skerries session through the product owner at the phase's end):
  - **The sea floor** is already left out by a `NotWalkable` NavModifier box from the waterline down, cut before the erosion (ADR 0060 decision 9; `NavMeshBuilder.cpp:203-207`). Only the tide needs a run-time exclusion: `MinY` and `HeightBands` (decisions 3E and 3G).
  - **The components stay hidden from scripts** (ADR 0045 decision 5), `NavLink` too: a path tells the script each link it crosses, with its entity and `Kind`.
  - **"Each island baking its own" waits for M65** (ADR 0060 decision 4): in phase 9 a session's navigation is its world's one mesh, which the world's bake builds over each `SubScene` anchor's island (M51's merge over M50, phase 9's ledger); M51's world grid is what lets islands bake their own tiles for M65 to join: an island baked alone in world space gives the tiles the world's bake gives.
  - **Crowds and obstacles** (items 3 and 4) are M62's: the crab and buggy checks wait for phase 11.
  - **The leap is the script's.** The engine reports where a path crosses a link and moves nothing across it.
  - **A link starts and ends on the mesh:** within its `Radius` horizontally and the agent type's `MaxStep` vertically of a polygon, at most one tile apart; the bake leaves out and reports one that does not. Its corners are the snapped ends.
  - **Fine cells again.** The 4,096-cell cap becomes Detour's reference budget per agent type: the 1,700 m world at 0.25 m cells (X −200 to 1,500, Z −1,400 to 300, `:51-52`) is 28 × 27 tiles of 64 m on the origin-anchored grid, 756 tiles (10 bits), which leaves 4,096 polygons a tile.

## Decisions

### 1. Scope

S14 part 1 as one milestone, M51, in phase 9 (ADR 0060 decision 2). It delivers:
- navmesh format 2: each agent type's mesh as tiles on one world grid, with portals and off-mesh links; version 1 still read, and answered as today;
- the tiled bake, tiles built as jobs and assembled in grid order;
- the run-time mesh on tiles, its walks following Detour's cross-tile rules;
- `NavLink` off-mesh links, read by the bake and reported by `Navigation.FindPath`;
- the tide: a `MinY` query option and `HeightBands` NavModifier boxes;
- `Navigation.GetAgentTypes()`;
- a validation code, a perf metric and FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing unless noted):
- joining several scenes' meshes in one session (a scene's tiles added and removed at a tick): M65's, on M51's grid (ADR 0060 decision 4; scheduled, so no new row);
- crowds, avoidance and dynamic obstacles: M62's (§2's navigation row, `Docs/Backlog.md:88`, stays scheduled); carving and DetourCrowd: out (ADR 0060 decision 1);
- rebaking only the tiles whose input changed;
- 64-bit polygon references (`DT_POLYREF64`), until a world passes the 22-bit budget;
- queries that exclude areas by cost or type (the research's `AvoidCosts`): `MinY` answers the brief's either-or;
- a scene-view handle that drags a link's end; links that move at run time (a drawbridge is a rebake).

**Accepted at landing** (§6):
- `MinY` leaves out whole polygons whose detail surface dips below it, so on a plain slope the cut lies up to a polygon's width above the line; inside a `HeightBands` box within a band (0.25 m) and a cell.
- A mesh's tiles lie within 16,384 m of the origin, where float keeps a border vertex inside Detour's 1 cm join; an agent type takes at most 22 bits of tile and polygon references.
- A link spans at most one tile in X and Z, and is left out (reported) when an end finds no polygon.
- A version 1 mesh keeps one tile and its old limits until rebaked.
- The tile is 256 cells, an engine constant: its width follows the scene's `CellSize`.
- The engine reports link crossings; scripts move an entity across.

### 2. Structure: one milestone, three waves and an adaptation at its merge

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 9 | M51 | Tiled navigation | S14 part 1 | third in phase 9's fixed train order (M53, M50, M51, M49, M52; ADR 0060's phase 9 ledger), after M53 and M50, before M49; adds the world bake's sub-scene islands at its merge (W51.4) | the batch's `CI.py --require-clang-cl` | ~7.5 (W51.1 ~3, W51.2 ~2.5, W51.3 ~1.5, W51.4 ~0.5 at the merge), +0.5 at risk |

One builder, on `milestone/m51` in `D:/Engine/.claude/worktrees/m51`, works the waves in order:
- **W51.1, tiles (Asset, EditorCore, Navigation):**
  - its first checkpoint fixes the grid and format 2 (`NavMeshData.h`: tiles, portals, links, the grid constants, validation, the version 1 reader, the fuzz seeds), M65's interface (3A, 3B), with the version 1 query digest recorded from the base before any query code changes;
  - the tiled bake (3C); the run-time mesh on tiles with the walks' cross-tile rules and `DT_VIRTUAL_QUERYFILTER` with the engine's filter (3F); the navigation view's tiles;
  - `Scaffold.py`: FeatureTest's `Navigation.navmesh` rebaked as format 2 and `Navigation.replay` re-recorded, with its reason;
  - the unit cases.
- **W51.2, links and the tide:** `NavLink` with its bake input, bake, connection check and `navigation.bake` fields (3D); `HeightBands` (3E); the run-time links and `FindPath`'s crossings; `MinY` on the four queries; `GetAgentTypes` (3G); `NAV_LINK_INVALID` with its fixture (3I); the view's links; the unit and script cases.
- **W51.3, coverage, tools and documents:** FeatureTest's `NavigationLinks` scaffolds, suite and replay; `test_navigation.py`; Perf.py's bake metric; Architecture, the Roadmap, the Backlog, the skills, `VENDOR.md`; the generated references.
- **W51.4, the world's islands (at M51's merge into `landing/phase9`, over M50; ~0.5):** the bake input's gathering of each anchor's island (3C), its unit case and its `test_navigation.py` case, an adaptation commit reviewed in the merge review.

No contract (ADR 0060 decision 7: M47 alone had one). M51's record is this ADR, 0070.

### 3. Design defaults: M51 Tiled navigation

**3A. The world tile grid (the interface M65 uses).**
- `NavTileCells` = 256 (`Asset/NavMeshData.h`), an engine constant: a tile is `NavTileCells × CellSize` metres a side (51.2 m at 0.2 m, 64 m at 0.25 m). No `Navigation` field, so no scene re-hashes.
- Tile (X, Z) covers [X·W, (X+1)·W) × [Z·W, (Z+1)·W) of the baked scene's world space, anchored at its origin. One function, `GetNavTileBounds(x, z, cellSize)` (double, rounded to float once), serves the bake, the validation and the run-time world, so neighbours' bounds meet bit for bit.
- An island authored in world space under an identity anchor (research `scale.md:719`) therefore bakes the tiles a world bake gives where no other geometry reaches them. M65 joins such meshes when agent types match by name and settings and tiles do not overlap: its rules, not M51's.
- Tiles lie within `MaxNavTileReach` = 16,384 m of the origin (validated).

**3B. Format 2 (`NavMeshData::FormatVersion` 2).**
- **Payload:** `InputHash`, `AreaCosts`, a link table `Links` (`{Entity UUID, Kind}`, at most `MaxNavMeshLinks` 65,535; `Kind` 1 to 32 bytes); per agent its name and settings, `CellSize`, `CellHeight`, `TileCells` and its `Tiles` in grid order (Z, then X); per `NavMeshTile` `{X, Z (int32), BoundsMin, BoundsMax}`, today's polygon and detail arrays, and its links `{Start, End (f32×3), Radius (f32), Bidirectional (u8), Area (u8), Link (u32)}`, at most `MaxNavMeshTileLinks` 1,024. Tiles without polygons are not stored. Little-endian, no padding.
- **Validation** (`ValidateNavMeshData`, all that Detour reads across tiles):
  - per tile, today's polygon and detail checks (`NavMeshData.cpp:37-207`);
  - tiles strictly in grid order, their XZ bounds equal to `GetNavTileBounds`, within the reach;
  - a neighbour `0x8000 | side` (Recast's sides 0 to 3) only on an edge whose two vertices lie on that border (x = 0, z = `TileCells`, x = `TileCells`, z = 0) and differ along it; no other value with bit 15;
  - links: finite; `Start` in its tile's XZ bounds by Detour's classifier (`bmin <= x < bmax`, `DetourNavMeshBuilder.cpp:243-269`); `End` in the 3 × 3 tiles around it; `Radius` in [0.05, 10]; `Area` walkable or a listed cost; `Link` below the table's size;
  - per agent: `ilog2(nextPow2(tiles)) + ilog2(nextPow2(the largest tile's polygons and links)) <= 22`, refused with a hint (a larger `CellSize`).
- **Version 1** is read by `ReadNavMeshSource` only: each agent as one tile at (0, 0) with its own bounds and `TileCells` 0 (ungridded: no portal, no link, never joined). The cooked payload is always 2.
- **The importer stays at version 1:** the caches rebuild an artifact at another payload version under the same key (`Asset/CookedFormat.h:24-28`), as M45's irradiance volume did, so no `.meta` moves.
- **Fuzz:** the `NavMeshData` case gains format 2 seeds (tiles, portals, links) and keeps a version 1 source; every accepted payload still builds a world and runs every query, `MinY` included.

**3C. The tiled bake** (`EditorCore/Navigation/NavMeshBuilder.{h,cpp}`).
- Per agent type, each tile whose bounds grown by the border meet the input's triangles: a heightfield of `(NavTileCells + 2·border)²` columns, border `ceil(Radius / CellSize) + 3` cells (Recast's tiled rule), over the input's whole Y range (every tile quantizes heights alike), the meeting triangles in input order, then ADR 0045 decision 7's steps with `rcBuildRegions(..., border, ...)`; `rcBuildContours` removes the border and `rcBuildPolyMesh` marks the portals (`RecastContour.cpp:837-850`, `RecastMesh.cpp:1255-1283`).
- Tiles are jobs (`Core/Jobs/JobSystem.h`; values in and out, one `rcContext` each; inline without workers), assembled in grid order: equal inputs write byte-identical files whatever the worker count.
- Limits: the 4,096 cap applies to a tile's heightfield; the input spans at most 2^22 tiles within the reach; the height limit (`MaxNavBakeHeightCells`) stays the input's. Each refusal names its limit and a larger `CellSize`.
- **The world's islands (at M51's merge, the later of M50 and M51; phase 9's ledger, cross-check finding 1).** `CollectNavigationBakeInput` (`Scene/NavigationBakeInput.cpp:305-389`) reads a bake-only copy of the scene in which every effectively enabled `SubScene` anchor with a `Scene` has its island placed by M50's `PlaceSubScene` (derived ids, the anchor's transform, the settings rule that leaves the island's `Navigation` out), from the islands' saved documents as the export loads them; the rest of the function reads the copy. So the world's one tiled mesh covers its islands and play needs no change (one mesh, the world's); the input hash follows the islands' geometry, modifiers and links, so a saved island edit makes the world's mesh `NAV_MESH_STALE` through the same function (`NavigationValidation.cpp:86-93`), and a world without anchors hashes as before. M49's foliage colliders and M51's links on the islands join the world's input with them. M65 later replaces the gathering by each island's own tiles, joined at the activation tick. An adaptation commit of about 0.5 session (W51.4) at the merge, with its unit case and a `test_navigation.py` case.

**3D. Off-mesh links: `NavLink`.**
- **Component** `NavLink`, version 1, category Navigation after `NavModifier`, requires Transform, not script-visible (the bake's input). Fields:
  - `End` (vec3, (0, 0, 2) m, in the entity's space; the start is the entity's position);
  - `Bidirectional` (true);
  - `Radius` (0.5 m, [0.05, 10]): how far each end looks for the mesh;
  - `Cost` (1, [1, 10,000]): a multiplier of the link's length, an area cost shared with `Cost` boxes (62 areas);
  - `AgentTypes` (names; empty: every agent type);
  - `Kind` (string, "Jump", 1 to 32 bytes): reported to scripts ("Leap", "Drop").
- **The bake input** collects each effectively enabled `NavLink` in canonical order (`NavBakeLink {Entity, Start, End, Radius, Bidirectional, Cost, AgentTypes, Kind}`, world space) and hashes them in a block after the modifiers, written only when there are links: a scene without links hashes as before, so the games' committed meshes stay current (`NavigationBakeInputVersion` stays 1).
- **The bake** stores each link in its start's tile for each listed agent type, builds the world on the tiles (3F), keeps the links Detour connected at both ends and rebuilds the payload without the others.
- **`navigation.bake`'s result** gains each agent's `tiles` and `links` and the top-level `unconnectedLinks` (entities), appended to M30's wire format (`EditorCore/Automation/NavigationMethods.h:25-41`, `Navigation/NavigationBake.h:36-52`).

**3E. The tide's surface: `NavModifierKind::HeightBands`.**
- Appended (value 2). Walkable as around it; after the erosion and before the `Cost` boxes, the bake marks the box's walkable spans in bands of `NavHeightBandStep` = 0.25 m of world height, alternating two area ids of cost 1, so Recast's regions and polygons follow the band contours. A `Cost` box inside wins.
- A mesh with bands holds two more area costs (60 distinct `Cost` values at most then). The modifier hash already writes the kind (`NavigationBakeInput.cpp:419-432`), so the value moves no scene.

**3F. The run-time world on tiles** (`Navigation/NavigationWorld.{h,cpp}`).
- **Tiles.** Per agent: `init(dtNavMeshParams{orig 0, W, W, maxTiles, maxPolys})` from the payload's counts (next powers of two), then `addTile` in payload order. Each tile's Detour data is built with every link stored in it and its eight neighbours, so Detour budgets the links that land in it; its `userId` is its payload index. A version 1 agent is initialized as the single-tile `init` does (its own origin and width, one tile), so it keeps today's references.
- **Bookkeeping by (tile, polygon):** a global index in payload order for the areas, the cumulative areas and each polygon's lowest detail height. `Raycast`'s bound becomes the agent's ground polygons.
- **The walks follow Detour's rules:** at a border `Raycast` takes the link whose part of the edge holds the crossing; `FindRandomPointAround` measures the link's part and skips off-mesh connections (`DetourNavMeshQuery.cpp:2318-2336`, `:2582-2636`, `:3180-3191`).
- **The filter.** `DT_VIRTUAL_QUERYFILTER` is defined for Detour and every consumer (`Vendor/Detour/premake5.lua`, `UseDetour()`); the engine's `NavigationQueryFilter` (private) keeps today's flags and area costs and, with `MinY`, passes a polygon only when its lowest detail height is at least `MinY`; `Utils::PassesFilter`'s copy (`NavigationWorld.cpp:116-119`) gives way to the virtual call. `CheckBuildConfig.py` compares the family as it does (its comment reworded); the vendor cache compiles Detour once under its new key.
- **Version 1 answers as 0.9.0 does:** one tile, the same references, polygon order and filter results, so a game that does not rebake keeps its hashes (ADR 0060 decision 6). A digest of every query over a version 1 mesh, recorded at the base, pins it.
- **Links:** `FindPath` reads `findStraightPath`'s off-mesh flags and references (`DetourNavMeshQuery.cpp:1930-1931`) and resolves each through `getOffMeshConnectionByRef`'s `userId` into the link table; `NavigationPath` gains `Crossings {Corner, Link}`. `IsLinkConnected(agent, link)` tells the bake what Detour connected.
- `NavigationWorld::Create(const NavMeshData&)` is unchanged, so `PlaySession` is untouched (M50's in phase 9).

**3G. The script API** (`Scripting/Bindings/Navigation.cpp`; no namespace, no `RegisterBindings.cpp` line):
- `NavigationQueryOptions {MinY: number?}`, an alias, is the last argument of `FindPath(from, to, agent?, options?)`, `ClosestPoint(position, maxDistance?, agent?, options?)`, `Raycast(from, to, agent?, options?)` and `RandomPoint(center?, radius?, agent?, generator?, options?)`. With `MinY` no polygon below it is entered, so no point or corner returned lies below it (the crabs' goal-height checks go). Checked before any query (finite, within `MaxNavigationCoordinate`); an unknown key raises, as `MusicOptions`' does (`Bindings/Audio.cpp:117-134`).
- `RandomPoint` with `MinY` and no center draws over the polygons at or above it through a second cumulative table sorted by lowest height (ties in polygon order): one `NextDouble` and two binary searches, then today's two `NextFloat`. Without `MinY`, today's order and draws.
- `FindPath(...) -> ({vector}?, boolean, {NavigationLinkCrossing}?)`: the links the path crosses, each `{Corner: number, Link: Entity, Kind: string}` (`corners[Corner]` its start, `corners[Corner + 1]` its end); nil when it crosses none. Existing callers are unchanged.
- `Navigation.GetAgentTypes() -> {NavigationAgentType}` (`{Name, Radius, Height, MaxSlope, MaxStep}`, the mesh's, in order; empty without a mesh), a read.
- No proxy, method or callback; `IScriptHost` unchanged.

**3H. Automation and the editor.**
- No method: 128 methods and 86 MCP tools stay. `NavLink` and `HeightBands` go through `entity.*`, `edit.batch`, `component.schema` and `prefab.*`; `navigation.bake` as 3D.
- The generic inspector. The navigation view (`Scene/NavigationDebugDraw.cpp:22-57`; its call in `RenderAnnotations.cpp:174-175` unchanged) draws each tile's polygons, a portal once (from the lower tile), each baked link as an arc of 8 segments in its agent's colour (an arrowhead when one-way) and each authored `NavLink` as a white arc, so an unbaked or unconnected link shows. Arithmetic only (Scene is on the simulation path).

**3I. Validation.**
- **`NAV_LINK_INVALID`** (Warning, not fixable): `NavLinkInvalidCode` in `Scene/NavigationValidation.h`, an array of its own (`NavLinkDiagnosticCodes`, 1), checked inside `CheckNavigation` (`EditorCore/Project/ProjectValidator.cpp:1420`) after the mesh's codes. One finding a link, the first of: an agent type the scene's `Navigation` lacks (`FuzzySuggest`); ends more than one tile apart in X or Z; with the mesh baked and current, a link it holds for none of its agent types (the hint: put both ends on the mesh within `Radius`).
- Fixture `Tests/Data/Validation/NAV_LINK_INVALID/` from `MakeValidationFixtures.py`.
- `NavLink`'s `Validate`: `Kind` 1 to 32 bytes; agent type names non-empty and unique.

**3J. Session, phases, hash.** No `PlaySession` change, no phase, no hash block: links and bands are baked data, and the queries keep no state.

**3K. Perf** (`Scripts/Perf.py`'s `navigation` part, warning-only):
- `navigation/150Agents/tickMs` (8.0) kept, on the tiled `Navigation.scene`;
- `navigation/Bake1600m/seconds`: `navigation.bake` of a generated 1.6 km × 0.4 km field of static boxes at 0.2 m cells with two agent types, in a `--renderer none` Release editor; budget 300 s (half the tool's 600 s timeout), UNVERIFIED until measured.

**3L. FeatureTest and Python** (IdSeeds 4801 and 4802 from M51's ledger block 4800-4899; every gate in each mode):
- **`Navigation.jsonl` (2701)** rebakes `Navigation.navmesh` as format 2: its 20 m floor at the origin spans four 64 m tiles. **`NavigationReplay.jsonl` (2702)** re-records `Navigation.replay`; its expectations (ADR 0045 decision 13) stay.
- **`NavigationLinks.jsonl`** (4801) makes `NavigationLinks.scene`: three terraces across four 64 m tiles at 0.25 m cells; agent types Goat and Crab; a bidirectional "Leap" for every type and a one-way "Drop" for the Goat with every `NavLink` field non-default (gate 1); a `HeightBands` box over a sloped beach (gate 1b); baked. Its suite `NavigationLinks` (Editor, Release, Dist): `GetAgentTypes` (gate 2); a Goat path across the tiles with both crossings, their entities and kinds; none for the Crab; the drop not walked back; `MinY` on each query, nothing returned below it.
- **`NavigationLinksReplay.jsonl`** (4802) records `NavigationLinks.replay` from `Record.NavigationLinks` (Editor only): a goat follows the planned target across the tiles and leaps both links, its script moving it across. It verifies at one hash in Debug, Release and Dist and fails without its input.
- Gates: 1, 1b, 2, 6 and 7 as above; 4 none (no proxy); 9 unchanged (one importer).
- **Python** (`Tests/Automation/test_navigation.py`): a scene wider than a tile bakes several `tiles`; a world whose island is a sub-scene bakes a path across the island (W51.4, at the merge over M50); a `NavLink` made by `entity.create` is crossed by a path in play (`script.eval`), and one off the mesh is in `unconnectedLinks`; `viewport.screenshot {annotate.navMesh}` draws links (a rendering editor, `require_gpu`).

**3M. Documents.**
- **Architecture:** §2.2 (Detour's define, `Docs/Architecture.md:109`, `:113`); §5.3 (`NavLink`, `HeightBands`, `:590-591`); §6.8's navigation mesh payload (format 2, `:913`); §6.13 (format 2, the grid, links, the world's bake over its sub-scene islands, `:1003-1007`); §7's importer row (`:1074`); §8.10 (the view); §11.5 (`:1673`); §13.5's `navigation.bake` (`:1982`); §13.7 (the code, `:2025`); §15.5 (`NavigationLinks.scene`); §18's M51 row.
- **The Roadmap's M51 section; `Docs/Backlog.md`:** §2's navigation row (`:88`) narrowed; §6's rows `:351` (one tile) and `:353` (the reaches, now across tiles) rewritten; decision 1's rows.
- **`Vendor/Detour/VENDOR.md`:** the define, and the audit's `roundf` line (`:60-61`) reworded (now reached, exactly rounded); the `premake5.lua` and `Dependencies.lua` comments.
- **Skills:** luau-gameplay `navigation` (options, crossings and the leap, `GetAgentTypes`); game-building `navigation` (tiles, links, `HeightBands` for a tide); game-debugging and its `validation-codes` row. The generated references.

### 4. The research's questions, decided

The owner took the recommendations (ADR 0060 answer 8). S14's:
1. **Carving** (question 9): no (ADR 0060 decision 1, answer 6).
2. **First-party crowds** (question 10): M62's ORCA (ADR 0060 decision 4); M51 adds nothing of crowds.
3. **One world grid** (question 11): yes, anchored at the origin (3A).
4. **Tiles beside S06** (question 12): phase 9 (ADR 0060 decision 2).

The choices the research left open, and its departures marked:
5. **The tile size** is the constant 256 cells (the research's).
6. **32-bit references,** the budget refused with a hint; `DT_POLYREF64` out (the research's).
7. **Departure: the tide is an exact `MinY` through `DT_VIRTUAL_QUERYFILTER`, with `HeightBands` contours, not 1 m flag bands.** Bands in 15 flag bits give 1 m over a 15 m window that something must anchor, and no `Navigation` field may carry the anchor without re-hashing every scene that holds one (ADR 0060 decision 6), while polygons up to 12 m across (`NavMeshBuilder.h:58`) would still blur the line. The define changes only `dtQueryFilter`'s layout (`DetourNavMeshQuery.h:44-85`), no data.
8. **Departure: `AvoidCosts` is not taken:** `MinY` answers the brief.
9. **Departure: `NavLink` stays hidden from scripts:** ADR 0045 decision 5's reason holds (a write changes nothing until a rebake), and the crossing carries the entity and `Kind`.
10. **Departure: adding and removing a scene's tiles is M65's,** not N1's: no phase 9 session holds a second mesh (M50 leaves an island's `Navigation` out, and the world's bake gathers its islands, 3C), and a Detour mesh's capacity is fixed at `init` (`DetourNavMesh.cpp:232-261`), a choice M65 makes with the measured islands. M51 fixes the grid and proves an island's tiles equal the world bake's.
11. **Departure: `NavMeshImporter` stays at 1** (`CookedFormat.h:24-28`; M45's precedent).
12. **Addition: a version 1 mesh answers bit for bit as 0.9.0 does,** so the games keep their hashes without a rebake.
13. **Addition: unconnected links are left out and reported,** where Detour drops them silently (`DetourNavMesh.cpp:479-483`).
14. **Addition: the bake input hashes as version 1 without links,** so no committed mesh turns stale.
15. **Tiles as jobs** (the research's); **incremental rebakes** out (departure: decision 1).
16. **Departure: M51's code is `NAV_LINK_INVALID`;** M62 adds its agents' (the research had one `NAV_AGENT_INVALID` for both).

### 5. Approvals

None. Nothing is downloaded or vendored: the tiled API is in the vendored `Detour/` (`VENDOR.md:15-36`), and `DT_VIRTUAL_QUERYFILTER` is a build configuration of the approved library, recorded in its `VENDOR.md` with `CheckBuildConfig.py` run after the change (AGENTS.md "Vendored code").

### 6. Determinism, platforms and goldens

- **Hashes.** Only FeatureTest's `Navigation.replay` moves (re-recorded; ADR 0060 decision 6, answer 3): tiled polygons move its chasers. `NavLink` is new and `HeightBands` an appended value, so no existing scene's form moves; every other committed replay keeps its hash.
- **The games** keep their version 1 meshes and hashes until they rebake (decision 4.12); a rebake moves their navigation replays, re-recorded in their sessions after phase 9 (ADR 0060 decision 6).
- **No `project.upgrade`.**
- **Bakes:** byte-identical whatever the worker count (unit case) and in `Scaffold.py --check`. **Queries:** tiles added in payload order, Detour's own orders, a pure filter, and no C runtime transcendental (the Navigation module stays on the simulation path; ADR 0045 decision 2's audit).
- **Platforms:** only Windows is verified (ADR 0028 decision 10); no platform capability.
- **Goldens:** none added; the 64 on `nvidia-62x` stay byte-identical (none draws the navigation view).
- **Fuzz:** no new target (53); `NavMeshData`'s seeds extended (3B). Its 1,000,000-iteration run waits for phase 12's hardened gate (ADR 0060 decision 7; `Docs/Backlog.md` §3 names navmesh 2).

### 7. Process

- **No contract.** One builder works the waves in order; the lead runs one independent review per wave, every confirmed finding fixed, nits included.
- **Reviewed changes:** `NavMeshData.h` (format 2), `NavigationWorld.h` (crossings, `IsLinkConnected`), `navigation.bake`'s result (M30's wire format, appended), Detour's build configuration.
- **Existing cases rewritten to a decided rule** (none weakened; each in its wave's record): the bake's "a grid too large is refused" becomes the tile budget's and the reach's; the payload's portal refusal becomes the off-border portal's; the 62-cost case counts the bands.
- **GPU discipline:** filtered gpu and automation runs only. **Checkpoints** run their targeted checks.
- **The landing:** phase 9's one batch in the ledger's train order (M53, M50, M51, M49, M52), M51 third: at its merge over M50, W51.4 gathers the world's islands (3C), then `CheckBuildConfig.py` after its define over M53's build files, the navigation unit cases, `Scaffold.py` and `--check` (the rebaked `Navigation.navmesh`, the re-recorded `Navigation.replay`) and the determinism suite; one merge review; the gate `CI.py --require-clang-cl`. No version bump on the branch: the last lander, M52, bumps it to 0.10.0.

### 8. Reservation needs

Today's values at `998121a2`; "M51" counts its own, on its branch. ADR 0060's "Phase 9 reservation ledger" is the rule: it gives the merged totals and places M51's entries third in the train order, after M53's and M50's and before M49's and M52's.

| Allocation | Today | M51 |
|---|---|---|
| ADR | 0067 the last record | 0070 |
| Components and categories | 73 in 20 (`BuiltinComponentsTests.cpp:50`); Navigation holds `Navigation`, `NavModifier` (`BuiltinComponents.h:137`) | `NavLink` after `NavModifier` (mid-list, `NavigationRegistration.cpp`): 74 on its branch (80 after phase 9), no category; `NavModifierKind::HeightBands` appended; `COMPONENT_ORDER` gains `"NavLink"` after `"NavModifier"` (`Tests/Data/Generate/MakeValidationFixtures.py:87-88`) |
| Validation codes | 85, the last `PHYSICS_BUOYANCY_INVALID` (`ProjectValidator.cpp:253`); count line `ProjectValidatorTests.cpp:1396-1400`, chain `:1468-1482` | `NAV_LINK_INVALID` (Warning), after M50's three: 86 on its branch (93 after phase 9); `NavLinkDiagnosticCodes` (1) in the count line after M50's array; no `CheckScene` call (inside `CheckNavigation`) |
| Settings sections | 12 | none |
| Script API | `Navigation` has 4 functions and 1 alias (`Bindings/Navigation.cpp:182-199`) | no namespace; `GetAgentTypes`; aliases `NavigationQueryOptions`, `NavigationLinkCrossing`, `NavigationAgentType`; options on 4 functions, `FindPath`'s third value; no proxy |
| `IScriptHost`, `PerformanceStats` | ends with `GetMusic` (`ScriptHost.h:260`); 33 members | none |
| Methods, MCP tools, stats | 128, 86; `stats.get` and `RenderStats` as phase 8 left them | none; `navigation.bake`'s result appended |
| Passes, pipelines, layouts | 38 declarations, 48 rows, 91 pipelines (ADR 0060's ledger); `ViewConstants` 512, `DrawConstants` 16, draw flags 1-32 | none |
| Goldens | 64 | none |
| Perf | 11 budgets (`Scripts/Lib/perf.py:58-61`); parts (`Scripts/Perf.py:126`) | `navigation/Bake1600m/seconds` (300 s) in `navigation` (`Perf.py:742`), after M50's in `BUDGETS`: 12 budgets on its branch (16 after phase 9) |
| Fuzz targets | 53 | none; `NavMeshData`'s seeds |
| FeatureTest | 118 scaffolds, the highest seed 4502; 124 suites; 32 replays; 116 scenes | `NavigationLinks.jsonl`, `NavigationLinksReplay.jsonl` (4801, 4802 in M51's block 4800-4899, the ledger's), listed after M50's scaffolds and before `Suites.jsonl` and `Replays.jsonl`; +1 suite and its recording suite; +1 replay, `Navigation.replay` re-recorded; +1 scene |
| Formats | `NavMeshData` 1 (`NavMeshData.h:129`); importer 1; bake input 1 | `NavMeshData` 2 (1 read); importer and bake input unchanged |
| Vendored | 26 directories; no `DT_*` define | `DT_VIRTUAL_QUERYFILTER` for Detour and every consumer; 26 |
| `AssetType`, `PlaySessionPhase`, hash blocks | as phase 8 left them | none |

**Contended files and M51's regions:**
- `BuiltinComponents.h` (the Navigation row, `:137`); `BuiltinComponentsTests.cpp` (`:49-50`).
- `ProjectValidator.cpp` (both tables' ends, `CheckNavigation`'s body), `ProjectValidatorTests.cpp` (count line, chain), `MakeValidationFixtures.py` (`COMPONENT_ORDER`; a block after main's last, `:1139-1145`, and M50's three), `Tests/Data/Validation/README.md`, the `validation-codes` page.
- `Dependencies.lua` (`UseDetour()`'s define and comment, `:517-529`) and `Scripts/CheckBuildConfig.py` (the Detour family's comment, `:169-172`): M53's files in phase 9, M53 landing first with its libunibreak hunks (its `IncludeDir`, `UseLibunibreak()`, the `UseRuntimeDependencies()` line, the family and the precise project), M51's regions appended; `Vendor/Detour/premake5.lua` is M51's alone. `premake5.lua`, the projects' premake files, `Scripts/Lib/scripts.py` and `Scripts/ModuleRules.json` stay M53's alone: M51's define is a build setting, not a module rule.
- `Scene/NavigationBakeInput.{h,cpp}`: M51's for the phase: at M51's merge (the later of M50 and M51), the bake-only copy with each anchor's island placed by M50's `PlaceSubScene`, read by the rest of the function and so by `NAV_MESH_STALE` (`NavigationValidation.cpp:86-93`); the links collected after the modifiers' loop and their hash block after the modifiers'. M49's foliage colliders append after the bodies' loop, before the modifiers (phase 9's ledger), at M49's merge after M51's.
- `Scripts/Perf.py` (the navigation part, `:742`), `Scripts/Lib/perf.py` (`BUDGETS`), `Tests/Automation/test_perf.py`; FeatureTest's `Scaffolds.json` and `Suites.jsonl`; Architecture, the Roadmap, the Backlog and the skills (by hand); the references (regenerated).
- **M51's alone:** the Navigation module; `Asset/NavMeshData.{h,cpp}`; `NavMeshImporter.{h,cpp}`; `EditorCore/Navigation/*`; `EditorCore/Automation/NavigationMethods.{h,cpp}`; `Scene/NavigationValidation.*`, `NavigationDebugDraw.*`, `Components/NavModifierComponent.h`, `Components/NavLinkComponent.h` (new), `Registration/NavigationRegistration.cpp`; `Scripting/Bindings/Navigation.cpp`; both `VENDOR.md`s; `Tests/Source/Support/NavigationTestScene.*`, the navigation test files and `test_navigation.py`.
- **Not touched:** `PlaySession.{h,cpp}`, `PlaySessionPhase`, `Scene.{h,cpp}` (M50's), `RegisterBindings.cpp`, `RegisterMethods.cpp`, `ScriptHost.h`, `Scripts/ModuleRules.json`, the renderer and `RenderAnnotations.cpp`.

## Acceptance

- "NavMeshData: a version 2 payload and source round-trip their tiles and links byte for byte"
- "NavMeshData: a version 1 source reads as one tile per agent type at its own bounds"
- "NavMeshData: tiles off the grid, out of order or past the reach, and portals off their border or without length, are refused"
- "NavMeshData: links outside their tile's neighbourhood, naming no link or past a tile's cap are refused"
- "NavMeshData: an agent type past Detour's 22 reference bits is refused with a hint"
- "NavMeshData: 10,000 seeded mutations of a payload never crash" (seeds extended)
- "NavMeshBuilder: a 1.6 km strip bakes into tiles at 0.2 m cells"
- "NavMeshBuilder: equal inputs build byte-identical tiled meshes whatever the number of workers"
- "NavMeshBuilder: an island bakes the same tiles alone as beside another, on one world grid"
- "NavMeshBuilder: a link joins two ledges for its agent types, and a link whose ends find no polygon is left out and reported"
- "NavMeshBuilder: a HeightBands box splits the walkable surface along its height contours"
- "NavMeshBuilder: an input past the tile budget or the grid's reach is refused with a hint"
- "NavigationBakeInput: the hash follows the links, and a scene without links hashes as before"
- "NavigationBakeInput: a world's bake gathers each SubScene anchor's island under it, and an island's edit makes the world's mesh stale" (W51.4, at the merge over M50)
- "NavigationWorld: a version 1 mesh answers every query as engine 0.9.0 does"
- "NavigationWorld: paths, raycasts and random points cross tile borders"
- "NavigationWorld: a raycast across a tile border enters the polygon its portal reaches"
- "NavigationWorld: a random point around a center never follows a link and stays within its radius across tiles"
- "NavigationWorld: a path crosses a 1.2 km ridge's tiles and leaps two ledges by their links"
- "NavigationWorld: a one-way link is never walked back, and a link's cost steers the path"
- "NavigationWorld: with MinY no polygon below it is entered, and no point or corner returned lies below it"
- "NavigationWorld: tiles join across their borders at the grid's reach"
- "ScriptNavigation: FindPath reports each link it crosses with its corner, entity and kind"
- "ScriptNavigation: every query takes MinY, and options with another key or a bad value raise"
- "ScriptNavigation: GetAgentTypes lists the mesh's agent types in order, and none without a mesh"
- "ProjectValidator: NAV_LINK_INVALID reports an unknown agent type, ends more than a tile apart and a link the mesh does not hold"
- "NavigationMethods: navigation.bake reports each agent type's tiles and links, and the links it could not connect"
- "NavigationDebugDraw: the view draws each tile's polygons, each portal once, and baked and authored links as arcs"
- `CheckBuildConfig.py` passes on the workspace with `DT_VIRTUAL_QUERYFILTER`; every existing navigation case kept, the three of decision 7 rewritten to their rule; every golden byte-identical (64).
- `test_navigation.py` passes; the `NavigationLinks` suite passes in the editor, Release and Dist; `NavigationLinks.replay` and the re-recorded `Navigation.replay` verify at one hash in Debug, Release and Dist; `Scaffold.py --check` rebakes both meshes byte for byte.
- Perf.py's `navigation/150Agents/tickMs` within 8 ms on the tiled mesh and `navigation/Bake1600m/seconds` recorded (warning-only).

**S14's "How the game will check it"** (part 1):
- **A goat paths from one end of Ridgeback to the other, leaping two ledges by links:** "NavigationWorld: a path crosses a 1.2 km ridge's tiles and leaps two ledges by their links", the `NavigationLinks` suite and replay; the game's own walk after it rebakes Ridgeback at its fine cells.
- **Sixty crabs scatter without overlapping; a goat walks round the parked buggy:** M62 (phase 11).
- **Their replays verify in every configuration:** `NavigationLinks.replay` and `Navigation.replay` in Debug, Release and Dist; the crabs' and the buggy's with M62.
- **The notes:** the tide by "with MinY no polygon below it is entered ..." and "a HeightBands box splits ...", with the suite's `MinY` cases; the world past 1,700 m by "a 1.6 km strip bakes into tiles" and the budget case.

## Risks

- **The fuzzed reader grows** (tiles, portals, links, two read paths); its long fuzz waits for phase 12. Meanwhile the gate's 10,000 mutations and the world built and queried from each accepted payload guard it.
- **Detour trusts cross-tile data** at `addTile` (portals, link ends). The validation proves every portal on its border with length and every link's ends in reach; a drift between it and Detour's rules is the main safety risk.
- **The games' hashes** rest on a version 1 mesh answering bit for bit: the digest case; any drift is a bug, never a re-record.
- **The ABI define** must reach every consumer through `UseDetour()` (the Runtime's projects included); `CheckBuildConfig.py` refuses a miss, and every vendor-cache entry of Detour recompiles once.
- **Bake time at island scale:** jobs bound it and the new metric measures it against `navigation_bake`'s 600 s tool timeout; memory stays one tile per worker.
- **M50's sub-scenes:** the world's bake gathers its anchors' islands (decision 3C, M51's merge), so an island moved into a sub-scene keeps its navigation in the world's mesh until M65 gives it its own tiles; an island edit makes the world's mesh stale.
- **M49's foliage** shares `NavigationBakeInput.cpp` (decision 8): its colliders join the world's input after the bodies, on the tiled bake, and its scattered bake is measured in W49.3's record, with no budget.
- **`MinY` follows polygons** outside `HeightBands` boxes (decision 1's limit); the game page shows the box over each beach.
- **Snapped ends:** Detour moves a link's ends onto the mesh (`DetourNavMesh.cpp:486`, `:585`), so a crossing's corners are the snapped ends.
- **M65's coupling:** the grid freezes at W51.1's first checkpoint; M65's capacity and overlap rules are its own.
- **The ASan time:** about 45 unit cases, in the sharded run since phase 8's setup.

## Before milestone completion

- [ ] W51.1 committed, its first checkpoint fixing the grid and format 2; [ ] the lead's review pass taken and every finding fixed.
- [ ] W51.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W51.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W51.4 committed at the merge over M50 (the world's islands in its bake); [ ] reviewed in the merge review and every finding fixed.
- [ ] The landing: phase 9's batch in the ledger's train order, the contended files' earlier hunks kept, FeatureTest regenerated (`Navigation.replay` re-recorded with its reason), every golden byte-identical, the merge review's findings fixed, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture (§2.2, §5.3, §6.13, §7, §8.10, §11.5, §13.5, §13.7, §15.5, §18), the Roadmap, the Backlog (§2's row 88 narrowed, §6's rows 351 and 353, decision 1's rows), `Vendor/Detour/VENDOR.md`, the skills and the generated references describe what landed.
- [ ] S14's part 1 checks met in the cases, suite and replays above, and reported to the Skerries session through the product owner, with the corrections above and the crab and buggy checks named as M62's.
