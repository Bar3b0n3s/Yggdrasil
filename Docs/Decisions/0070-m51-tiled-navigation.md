# 0070 — M51 Tiled navigation

- **Status:** accepted, the milestone's plan and record, in phase 9 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M51's builder amends this record on `milestone/m51` as each wave lands, in "The W51.1 record" to "The W51.3 record" (and the landing builder in "The W51.4 record"), making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - **Amends** ADR 0045 decisions 4 (format 2: tiles, portals, links), 7 (the tiled bake), 10 (the queries across tiles) and 15 (its first limit), and `Vendor/Detour/VENDOR.md`'s build configuration (`DT_VIRTUAL_QUERYFILTER`, decision 3F).
  - **Amended by** `Docs/Decisions/0097-m73-doors-that-change-paths.md` (M73, phase 14): navmesh format 3 (a passage table and a passage index per polygon and per link; versions 1 and 2 still read, with no passages) and the query filter of decision 3F in two modes, walking and locating, with Detour's flags 0x1 and 0x2 (its decisions 3B, 3D and 3J).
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

## The W51.1 record

W51.1 makes decisions 3A, 3B, 3C and 3F exact (the links' run-time reports, `MinY` and the bake's links are W51.2's), as
checkpoint commits on `milestone/m51`:

- **The version 1 query digest, first** (`fc6b4883`, on the base `beffde51` before any query code changed):
  `Tests/Data/Navigation/NavigationV1.navmesh` is FeatureTest's `Navigation.navmesh` as engine 0.9.0 baked it (copied
  verbatim and frozen, its `Tests/Data/LICENSES.md` section), and "NavigationWorld: a version 1 mesh answers every query as
  engine 0.9.0 does" hashes every query's answer on it (closest points at 2 m and 0.5 m, raycasts and paths with and without
  a 3-corner cap toward three targets, and seeded random points around each of 162 lattice positions per agent type, then
  64 anywhere), every float as its bits: XXH64 `0x0ea1d64ab2d25e0e`, recorded in Debug and Release on the base, and equal
  on every later checkpoint.
- **The grid (3A, `Asset/NavMeshData.h`):** `NavTileCells` = 256; `MaxNavTileReach` = 16,384 m (float); `NavTileBounds
  {glm::vec2 Min, Max}` (x, z); `GetNavTileWidth(cellSize)` (double, `NavTileCells × cellSize`); `GetNavTileBounds(x, z,
  cellSize)` (int64 coordinates, each bound computed in double and rounded to float once, so a tile's maximum is its
  neighbour's minimum bit for bit); **added:** `FindNavTileCoordinate(coordinate, cellSize)`, the tile whose float bounds
  hold a coordinate (the quotient's floor, then one tile either way where the rounded bounds disagree), which the bake uses
  for a link's start tile and a triangle's tiles, so they agree with the validation's half-open classifier.
- **Format 2 (3B):** `NavMeshData::FormatVersion` 2.
  - Types: `NavMeshLink {UUID Entity; std::string Kind}`; `NavMeshTileLink {glm::vec3 Start, End; float Radius = 0.5;
    bool Bidirectional = true; uint8_t Area = NavMeshWalkableArea; uint32_t Link}`; `NavMeshTile {int32_t X, Z; glm::vec3
    BoundsMin, BoundsMax; uint32_t VerticesPerPolygon; Vertices, Polygons, Areas, DetailMeshes, DetailVertices,
    DetailTriangles; std::vector<NavMeshTileLink> Links}`; `NavMeshAgent` keeps its name, settings and cells and gains
    `uint32_t TileCells` (`NavTileCells`, or 0 for a version 1 mesh's ungridded tile) and `Tiles`, losing its bounds and
    polygon arrays (now the tile's); `NavMeshData::Links`. `GetNavMeshVertexPosition(agent, tile, index)` and
    `GetNavMeshPolygonVertexCount(tile, polygon)` take the tile; `IsNavMeshPortal(neighbour)`.
  - Constants: `NavMeshPortalFlag` 0x8000 and Recast's sides `NavMeshPortalMinusX` 0, `PlusZ` 1, `PlusX` 2, `MinusZ` 3;
    `MaxNavReferenceBits` 22; `MaxNavMeshLinks` 65,535; `MaxNavMeshTileLinks` 1,024; `MaxNavLinkKindLength` 32;
    `MinNavLinkRadius` 0.05 and `MaxNavLinkRadius` 10 m.
  - The payload, as decision 3B lays it out: `InputHash`, `AreaCosts`, the link table (uint64 entity, string kind), then per
    agent its name, settings, cells, `TileCells` and tiles (int32 X, Z; bounds; `VerticesPerPolygon`; today's arrays; the
    tile's links: Start, End, Radius, a direction byte 0 or 1, Area, Link). A direction byte other than 0 or 1 is a Parse
    error. The reader checks every count against its limit and the bytes left before allocating (tiles at most 2^22, an
    agent type's limit).
  - **Validation**, decision 3B's list exactly, plus four rules that keep Detour's data safe or the semantics clean
    (additions, each a refusal Detour would otherwise turn into silent loss or an unchecked index):
    - a gridded tile's vertices lie at most `TileCells` along X and Z (Recast's tiled polygons never pass them; a portal's
      border is named by them);
    - a tile's vertices plus two per link stay at most 0xffff (`dtCreateNavMeshData` stores the links' ends as uint16 vertex
      indices after the tile's own);
    - each entry of the link table at most once in an agent type (so a crossing and a connection check name one link);
    - an ungridded agent type holds at most one tile, at (0, 0), and every stored tile holds a polygon (a version 1 agent
      type without polygons reads as no tile).
  - **The reference budget:** `ilog2(nextPow2(tiles)) + ilog2(nextPow2(the largest tile's polygons + links)) <= 22`,
    refused with the hint "raise the Navigation component's CellSize, so the mesh needs fewer tiles and polygons".
  - **Version 1** is read by `ReadNavMeshSource` only (its layout through the shared polygon-mesh reader), each agent's
    bounds and arrays checked by version 1's rules before an agent type without polygons is dropped; `WriteNavMeshSource`
    and the cooked payload are always version 2. The cooked loader refuses a version 1 artifact (UnsupportedVersion), which
    the caches rebuild under the same key; `NavMeshImporter` stays at 1.
  - **Fuzz:** the `NavMeshData` case mutates four seeds in turn: a version 2 payload of two ungridded agent types, one of
    three gridded tiles with portals and two links, and two version 1 sources (a hand-made one and the frozen fixture)
    through `ReadNavMeshSource`; every accepted input validates, round-trips (a payload to its bytes, a version 1 mesh
    through a version 2 source), builds a world and answers every query, each link's ends included.
- **The tiled bake (3C, `EditorCore/Navigation/NavMeshBuilder.{h,cpp}`):** `BuildNavMesh(input, JobSystem* jobs = nullptr)`;
  `NavigationBake` passes the editor's job system.
  - Per agent type: border `ceil(Radius / CellSize) + NavBakeTileBorderMarginCells` (3); the tiles whose bounds grown by the
    border meet a triangle's XZ box (binned in input order, a `std::map` in grid order); per tile a heightfield of
    `256 + 2 × border` columns a side from the tile's bounds grown by the border (computed in double, rounded once); the
    rest of ADR 0045 decision 7's steps with `rcBuildRegions(..., border, ...)`; tiles left without polygons are dropped.
    The stored tile's bounds along X and Z are `GetNavTileBounds` exactly (Recast's own are the heightfield's less its
    border, rounded on the way), along Y its polygon mesh's.
  - **Departure (the heights):** decision 3C has every tile's heightfield "over the input's whole Y range (every tile
    quantizes heights alike)". Each tile's heightfield instead spans the heights of the triangles that meet it, on the
    world's `CellHeight` lattice anchored at 0 (from `floor(lowest / CellHeight)` cells to `ceil(highest / CellHeight)`,
    at least one cell). Every tile still quantizes heights on one lattice, up to float rounding at the tiles' different
    bottoms (the W51.1 review fixes, below), and a tile's bytes then depend only on the geometry that meets it: decision 3A's "an island baked alone in world space gives the tiles the world's bake gives"
    holds for islands of any height, which the input's whole range breaks whenever another island lies lower or higher
    (the acceptance case's two islands stand at 1.5 m and 37 m). The height limit stays the input's (`CheckHeight`).
  - **Choice (area numbering):** the area ids number the distinct costs of the whole input, so an island's tiles equal the
    world's only where both have the same distinct costs (none in the acceptance case); M65's join rules take it up with
    the agent types' settings.
  - **Jobs:** one per tile (`Ref<const AgentBakeData>`: the shared geometry, the agent's walkable flags, modifiers and cost
    areas; the job's own triangle list; one `rcContext` each), submitted for every agent type before any result is taken,
    then taken in agent then grid order; the first failure in that order is the bake's, whatever finished first. Inline
    without a job system.
  - **Limits:** a tile's heightfield is at most `NavTileCells + 2 × (1,000 + 1 + 3)` columns, within `MaxNavBakeGridCells`
    (static_asserted); the input's bounds grown by an agent type's border lie within `MaxNavTileReach` (measured in double)
    and their tiles too (the hint: keep the walkable geometry within 16,384 m of the origin), spanning at most
    `MaxNavBakeTiles` = 2^22 tiles (the hint: a larger `CellSize`); the height and the modifiers' reach as before.
- **The run-time world on tiles (3F, `Navigation/NavigationWorld.cpp`):**
  - A version 1 agent type: `dtCreateNavMeshData` then the single-tile `init(data, size, DT_TILE_FREE_DATA)`, as 0.9.0
    (user id 0, tile (0, 0), its own bounds), so its references, polygon order and filter results are 0.9.0's (the digest).
  - A gridded one: `init(dtNavMeshParams {orig 0, W, W, the tile count, the largest tile's polygons and links})` (Detour
    rounds both up to powers of two for its bits), then each tile's `dtCreateNavMeshData` (user id its payload index, tile
    (X, Z)) and `addTile` in payload order. **Addition (the link budget):** a tile's Detour data reads its own links, its
    eight neighbours' and, for each own link that ends in another tile, the link reversed: Detour budgets two links per
    end that lands in a tile, but a stored connection takes three in its own tile when it lands elsewhere (its land link,
    the land polygon's link back, and `connectExtOffMeshLinks`'s link to the end, allocated in the connection's tile); the
    reversed copy's start lies outside the tile, so it is not stored and only adds the missing budget.
  - Bookkeeping by (tile, polygon): `TileBases`, `FirstPolygons` (a tile's first polygon among the agent type's, in payload
    order), the areas and running sums over all ground polygons in that order; the polygon of a reference through its tile's
    user id; the agent type's bounds the union of its tiles'.
  - The walks: `Raycast` skips an off-mesh connection and a polygon the filter refuses, and at a tile's border takes the
    link whose part of the edge holds the crossing (`dtNavMeshQuery::raycast`'s float operations); `FindRandomPointAround`
    skips off-mesh connections and measures each link's part of its edge (`getPortalPoints`' lerp), both by the link they
    follow rather than the first link to its polygon. `Utils::PassesFilter` gave way to the filter's virtual `passFilter`.
  - `DT_VIRTUAL_QUERYFILTER` in `Vendor/Detour/premake5.lua` and `UseDetour()`, their comments, `CheckBuildConfig.py`'s
    comment and `Vendor/Detour/VENDOR.md` (the define, the consumers, the audit's `roundf` line: reached, exactly rounded).
    **Choice (order):** the engine's filter subclass and its per-polygon lowest heights land with `MinY` in W51.2, which
    reads them; W51.1's filter is Detour's own, now virtual.
- **The view (3H, `Scene/NavigationDebugDraw.cpp`):** each tile's polygons; a portal to a tile the agent type holds once,
  from the lower tile in grid order (its +X and +Z portals), at the shared edges' 40 %; a portal to a missing tile as a
  border. The links' arcs are W51.2's.
- **FeatureTest:** `Scaffold.py` rebakes `Navigation.navmesh` as format 2 (its 20 m floor at 0.25 m cells on the four 64 m
  tiles that meet at the origin) and re-records `Navigation.replay`: the reason is decision 6's, the chasers walk the tiled
  polygons, so their paths and the scene's hash move; its expectations hold.
- **Tests** (the Acceptance names verbatim): the five `NavMeshData` format cases and the extended fuzz case; the builder's
  1.6 km strip (32 tiles, a complete path along it), workers (0, 1 and 4, byte-identical), the island (two agent types,
  every tile of the island alone equal to the world's) and the limits (the reach and the budget, each with a hint); the
  world's tile borders (the arena's four tiles and a three-tile strip, joined and apart), the split border (a raycast enters
  each of two polygons by its link's part, both ways), the random point and a link, and the reach at 0.2 m cells (tiles
  318 to 319 and -320 to -319).
- **Existing cases rewritten to the rule** (decision 7): "NavMeshBuilder: a scene without static geometry bakes agent types
  without polygons, and a grid too large is refused" now refuses a grid past the tile budget, and its 1 km field bakes; the
  payload's portal refusal holds for a version 1 mesh's tile ("array sizes, ... neighbours ...") and the off-border portal
  is the new case's. Adapted to tiles, none weakened: every `NavMeshData` case (a tile's fields; the count offsets after the
  link table; versions 0 and 3 unsupported; a cooked version 1 artifact unsupported), the hand-made meshes of the world's
  cases and the importers' fixture (one ungridded tile), the builder's helpers (every tile's vertices and areas) and the
  view's count (portals once). The bake input's hash case gains the arena's hash recorded on the base's (unchanged)
  `NavigationBakeInput.cpp`, `0x6ea4736411297b22`, which W51.2's links case re-checks ("a scene without links hashes as
  before").
- **Existing checks restated by the tiles** (the arena's 20 m floor now lies on the four tiles that meet at the origin, so
  the tile border z = 0 splits the pillar, which spans z in [-0.5, 0.5]; no rule changes):
  - the raycast into the pillar along z = 0 ("NavigationWorld: a raycast along the surface is clear across open floor and
    stops at a wall's clearance with its normal", the script API coverage scenario's same walk, and FeatureTest's
    `Navigation` suite's "Raycast stops at the pillar's clearance", through `Navigation.jsonl`): the border splits the
    pillar's -X face in two walls, and Recast simplifies each within `NavBakeMaxEdgeError` (1.3 cells), so the edge the walk
    meets leans by a cell over its 1 m (the normal's x -0.981 where the single tile's symmetric face gave -1); the check
    becomes x < -0.95 with the normal a unit vector, the stopping point's check (within a cell of the clearance) unchanged;
  - the builder's arena case measures each vertex's clearance as its XZ distance from the pillar's and the lava's
    footprints (`GetFootprintDistance`), where it tested the footprint grown by the clearance as a box: Recast's erosion is
    a distance, so beside a box's corner the clearance is a quarter circle, and a tiled polygon's vertex there lay inside
    the grown box's square corner while farther than the clearance from the lava.
- **Runs** (the checkpoint's, on its final tree): `Build.py` of the Debug Tests and the Release Editor (no warning);
  `Test.py --suite unit --config Debug` over the navigation filter (170 cases: every navigation file's and those that read
  its data, the importers', the validator's, the cooked format's and the script API's), passed; `CheckBuildConfig.py`,
  `Lint.py` on the changed files and `Format.py --check`, passed; `Scaffold.py` after the engine assets' bake, then
  `Scaffold.py --check`, passed. They did not cover all the wave touched (the review's finding 1): the runs that do,
  on W51.3's final code, are in the review fixes below.
- **The W51.1 review fixes** (`bin/Reviews/P9/M51-W1-review.md`: 1 major, 3 minor, 3 nits; every finding fixed with
  W51.3, the departures accepted):
  - **Runs (major).** The checkpoint's runs did not cover what the wave touched; on W51.3's final code, which holds
    W51.1: (a) the Debug feature suite (`Test.py --suite feature --config Debug --junit --require-gpu`), FeatureTest's
    `Navigation` suite among it: passed, the six gates green and the project unchanged; (b) `Test.py --suite unit
    --config Release` over NavMeshData, NavigationWorld, NavMeshBuilder, ScriptNavigation, NavigationDebugDraw and
    NavigationBakeInput (87 cases, the version 1 digest and the fuzz case's 10,000 iterations among them): passed; (c)
    `Test.py --suite automation --filter test_navigation,test_perf --require-gpu`: 24 passed; (d) the Debug unit suite
    unfiltered (`--parallel 4 --timeout 14400`): 5,677 cases in 67 shards, every shard complete, passed (48 skipped, all
    child-process targets).
  - **The reversed copies (minor):** "NavigationWorld: every link of a tile that lands in the next tile joins, however
    few edges the tile has", five one-way links from one square tile into five unjoined rectangles of the next; with
    `GatherDetourLinks`' reversed copies removed it failed (the fifth link not connected, its path not complete).
  - **`FindRandomPointAround`'s flags (minor):** a per-agent scratch `Reached`, sized once in `BuildDetourMesh` and left
    clear by each call (it clears the flags it set), so a call costs the polygons it reaches, not the world's.
  - **Heights across tiles (minor):** each tile's heightfield starts at its own lowest cell, so a height can round apart
    in two tiles' Detour vertices (float rounding, or a cell), and Detour joins a portal only within twice the climb
    (`overlapSlabs`): at `MaxStep` 0 the join was lost ("NavMeshBuilder: tiles whose heightfields start at different
    heights stay joined ...", a flat floor across x = 0 beside a block 1.3 to 11.3 m deep in one tile, failed at every
    depth). The lead's decision (with W51.2's finding 2): **the bake refuses an agent type whose `MaxStep` is below one
    `CellHeight`**, with a hint naming both values ("NavMeshBuilder: an agent type that steps less than one CellHeight
    is refused with a hint"), and the joins case now bakes the smallest step it takes, one cell, at the five depths. A
    gridded tile's climb for Detour is also at least one `CellHeight` (`max(MaxStep, CellHeight)`, a no-op for a baked
    mesh; a payload built otherwise keeps its joins; a version 1 tile keeps 0.9.0's). Departure (a)'s sentence now says
    the heights lie on one lattice up to float rounding at the tiles' different bottoms; `Docs/Backlog.md` §6's tiles
    row records it.
  - **Nits:** the fuzz case's outer `baked` is `fixture` (GCC's `-Wshadow`); `Vendor/Detour/VENDOR.md`'s consumer bullet
    re-wrapped; "NavigationDebugDraw: a portal to a tile the mesh does not hold is drawn as a border" (a two-tile mesh
    without its second tile, then joined).
  - **The lead's decisions:** FeatureTest's `Navigation` suite walks a cell off the tile borders (the pillar's raycast
    at z = 0.25, the open one at x = 0.25; `Navigation.jsonl`), the split-border unit case stays on its border; the
    follow-ups `FindNearest`'s search box at fine cells and Detour's dropped portal links are `Docs/Backlog.md` §6 rows.

## The W51.2 record

W51.2 makes decisions 3D, 3E, 3G, 3H's links and 3I exact, and 3F's links and `MinY`, as one checkpoint commit on
`milestone/m51`:

- **`NavLink` (3D, `Scene/Components/NavLinkComponent.h`):** version 1, category Navigation after `NavModifier` (the
  phase 9 ledger; `BuiltinComponents` 74), requires Transform, not script-visible; `End` (0, 0, 2) m, `Bidirectional`
  true, `Radius` 0.5 m in [0.05, 10], `Cost` 1 in [1, 10,000], `AgentTypes` (empty: every one), `Kind` "Jump" (1 to 32
  bytes). Its `Validate` refuses a `Kind` outside 1 to 32 bytes and an empty or repeated agent type name; its `Generate`
  restores both.
- **The bake input:** `NavBakeLink {Entity, Start, End, Radius, Bidirectional, Cost, AgentTypes, Kind}`, collected after
  the modifiers' loop (the ledger's region; M49's foliage colliders append after it), each effectively enabled `NavLink` in
  canonical order, its start the entity's world position and its end `End` through its world transform. A placement that
  is not finite is refused naming the entity, as a modifier's is; so are a `Radius`, `Cost` or `Kind` outside the
  component's ranges (**addition:** the bake input is a pure function of the scene, which a scene file edited by hand can
  put outside them). The hash writes the links' block only when there are links: the arena hashes to the base's
  `0x6ea4736411297b22`.
- **The bake (3D, `NavMeshBuilder.cpp`'s step 5):** the link table holds one entry a `NavLink` in canonical order; each link
  goes into its start's tile (`FindNavTileCoordinate`, the tile found by binary search) for each agent type it serves,
  left out when that tile holds no polygons or its end lies more than one tile away. A link costs its `Cost` times its
  length: the walkable area at 1, else the area of its cost, shared with the `Cost` boxes (the distinct costs of both,
  sorted). Then the tiles are built into a `NavigationWorld` and only the links `IsLinkConnected` reports are kept, the
  table renumbered in order without the entries no tile names; the world is rebuilt after a removal, to confirm.
  **Choice:** a tile past its link cap (1,024, or its vertices plus two a link past 0xffff) refuses the bake with a hint,
  naming the link, rather than leaving links out silently. With links the bake needs the process context's Navigation
  step (the world's Detour hooks); `navigation.bake` and the tests have it.
- **`HeightBands` (3E):** `NavModifierKind` value 2. After the erosion and before the `Cost` boxes, each band box marks the
  walkable spans of the columns and the vertical range `rcMarkConvexPolyArea` would mark (its column centres inside the
  box by the same crossing rule), each span's band `floor(its floor's world height / NavHeightBandStep)`, 0.25 m, its
  parity choosing one of two areas of cost 1 appended after the costs' areas (`NavHeightBandAreas` 2), so the regions,
  contours and polygons follow the band contours; a `Cost` box inside wins. The area budget counts them: at most 60
  distinct costs beside bands.
- **`navigation.bake` (3D):** each agent's `tiles` and `links`, and `unconnectedLinks` (the input's links whose entity the
  table does not name, in canonical order), appended to M30's wire format (`Methods.json` regenerated; the MCP catalog
  holds no result fields, so it is unchanged).
- **The world (3F):** `Utils::NavigationQueryFilter` derives from Detour's virtual filter: Detour's flags and costs, and
  with `MinY` a ground polygon passes only when its lowest detail height (its vertices and its detail triangles' vertices,
  kept per polygon) is at least `MinY`, an off-mesh link only when its lower end is. `IsLinkConnected` is each stored
  connection that links to a land polygon at both ends and whose start polygon (and, bidirectional, end polygon) links
  back to it; a link Detour did not store is not connected, so the bake leaves it out and reports it. **Additions (the
  ends' heights):** `dtCreateNavMeshData` stores a link only when its start lies within the agent's step of the tile's
  detail heights, which Recast lifts one `CellHeight` above the polygons (`rcBuildPolyMeshDetail`), so a link authored
  on the walkable surface was dropped for an agent of a small step (the ridge's Crab, a 0.2 m step at 0.1 m cells, by
  2e-7 m): every end Detour reads is lifted by that `CellHeight`. And Detour's search for an end's polygon clamps its
  vertical window to the tile's bounds, so it landed an end hanging 5 m above the tile's top polygons (the same Crab):
  `IsLinkConnected` also requires each end's land point (where Detour moved the connection's vertex) within the agent's
  step and one `CellHeight` of the lifted end vertically. `GetLinkCount`, `GetLink` and
  `GetAgentType`. `FindPath` lists `Crossings` from `findStraightPath`'s off-mesh flag and reference
  (`getOffMeshConnectionByRef`'s user id, the table entry), each only when its end corner is on the path.
  `NavigationQueryOptions {MinY}` is the last argument of the five queries; `FindRandomPoint` with `MinY` draws over a
  second table of the polygons by lowest height (ties in polygon order): one `NextDouble` and a binary search over the
  suffix at or above `MinY`, then the same two `NextFloat`, nothing drawn when the suffix has no area. Without options
  every query is unchanged: the version 1 digest holds.
- **The script API (3G):** the aliases `NavigationQueryOptions {MinY: number?}`, `NavigationLinkCrossing {Corner, Link,
  Kind}` and `NavigationAgentType {Name, Radius, Height, MaxSlope, MaxStep}`; options checked before any query (nil or a
  table of `MinY` only, a finite number within `MaxNavigationCoordinate`; another key raises, quoted up to 64 bytes, as
  `MusicOptions` does); `FindPath`'s third value (nil when it crosses none, so existing callers see two values), each
  `Link` the `NavLink`'s entity in the play scene; `GetAgentTypes()`, a read.
- **The view (3H):** each baked link as an arc of `NavigationDebugArcSegments` (8) lines rising a quarter of its length (at
  least 0.5 m) at its middle, in its agent type's opaque colour, with a two-line arrowhead when one-way, in agent, tile and
  link order; then every effectively enabled `NavLink` as a white arc, with its arrowhead when one-way, so an unbaked or
  unconnected link shows.
  Arithmetic and square roots only.
- **Validation (3I):** `NAV_LINK_INVALID` (`NavLinkDiagnosticCodes`, appended after M47's codes in both of
  `ProjectValidator.cpp`'s tables, where M50's land before it), one finding a link, the first of: an agent type the
  `Navigation` lacks (field `AgentTypes`, `FuzzySuggest`'s close names); ends more than a tile apart along X or Z (field
  `End`); with the mesh loaded and neither of its codes reported, an entity its link table does not name (field `End`).
  The fixture `Tests/Data/Validation/NAV_LINK_INVALID/` from `MakeValidationFixtures.py`; the code's row in the
  `game-debugging` skill's `validation-codes.md`.
- **Tests** (the Acceptance names verbatim): the builder's link and `HeightBands` cases, and M30's "modifiers of more
  distinct costs than a mesh holds are refused" extended to its widened rule (the bands' two areas, the links' costs),
  every assertion it had kept; the bake input's links hash; the world's ridge (19 tiles, two leaps in order), one-way
  and cost, and `MinY`
  cases; the script API's crossings, options and agent types; the validator's case (in `ProjectValidatorTests.cpp`, through
  `project.validate`); the method's fields; the view's arcs; the fuzz case's links. The test scenes `AddNavigationRidge`,
  `AddNavigationRamp`, `AddNavigationBeach` and `AddNavLink` (`Tests/Source/Support/NavigationTestScene`).
- **Runs** (the checkpoint's, on its final tree): `Build.py` of the Debug Tests and Editor (no warning); `Test.py --suite
  unit --config Debug` over the navigation filter (217 cases: W51.1's and the component, type registry, schema,
  description and method-type cases) and the validator's `GetCodes`, diagnostic-id and `DocExamples` cases (12), passed;
  `GenerateDocs.py --config Debug`, then `--check`, passed; `MakeValidationFixtures.py --check`, `Lint.py` on the changed
  files and `Format.py --check`, passed. FeatureTest is W51.3's: until W51.3 lands, the feature suite's gates 1
  (`NavLink` and its fields), 1b (`HeightBands`) and 2 (`Navigation.GetAgentTypes`) name them as uncovered in every mode,
  as M47's W47.2 left its own; gate 6 is met by the fixture, gate 7 by the descriptions.
- **The W51.2 review fixes** (`bin/Reviews/P9/M51-W2-review.md`: 1 major, 6 minor, 5 nits; every finding fixed with
  W51.3, departures (a) to (d) accepted):
  - **Runs (major).** The wave changed Scene's shared component list, so the Debug unit suite ran unfiltered and sharded
    once on the tree that holds both reviews' fixes and W51.3: `Test.py --suite unit --config Debug --junit --parallel 4
    --timeout 14400`: 5,677 cases in 67 shards, four at a time, every shard complete, passed in 1,502 s (48 skipped, all
    child-process targets).
  - **The lifted ends (minor), the lead's decision:** the bake refuses an agent type whose `MaxStep` is below one
    `CellHeight`, with a hint naming both values (W51.1's finding 4 too). Detour stores a link's start only within the
    climb of the tile's detail heights, which lie up to two cells above the authored surface (the rasterizer's rounding
    up and `rcBuildPolyMeshDetail`'s lift), so a start lifted one cell tied at a step of one cell. Every end Detour
    reads is now lifted **one and a half `CellHeight`s**: for a climb of at least one cell a start on the walkable
    surface clears the window by half a cell (it cannot tie), the window's top by half a cell, and its land point lies
    within one and a half cells of it, inside the reach `MaxStep` + one cell. "NavMeshBuilder: a link on the walkable
    surface joins for an agent type that steps exactly one cell" bakes it at four heights off the lattice (0, 0.02,
    0.05, 0.08 m); the commit's and the record's "whatever the step" is corrected here: from one cell of step.
  - **A link beyond the grid's reach (minor):** the bake input refuses a NavLink whose start or end lies beyond
    `MaxNavTileReach` (16,384 m) along X or Z, measured in double, naming it; `BuildNavMesh` refuses such a hand-built
    link before a tile coordinate is computed; `NAV_LINK_INVALID` reports it on `End` before the tile-distance rule; and
    `FindNavTileCoordinate` states and asserts its precondition (finite, within the reach).
  - **Failure paths tested (minor):** the tile link cap (1,025 links in one tile refused with a hint naming the NavLink;
    1,024 fit) and the link table's (65,536 NavLinks refused before the bake) in "NavMeshBuilder: a tile past its link
    cap, and more NavLinks than a mesh holds, are refused with a hint"; the bake input's Radius, Cost, a world transform
    that overflows and a link beyond the reach in "NavigationBakeInput: a NavLink outside its ranges, not finite or
    beyond the grid's reach is refused, naming it"; `BuildNavMesh`'s own refusal of a hand-built link that is not finite
    or beyond the reach; a Cost box inside the `HeightBands` box wins (its area at the box).
  - **The validator case (minor)** checks the quoted close name `'Goat'`, and a link far beyond the reach.
  - **The interim gap (minor):** the W51.2 record's Runs bullet now names gates 1, 1b and 2.
  - **NavModifier's descriptions (minor):** the component's and its `Kind`'s name `HeightBands`; the references
    regenerated.
  - **Nits:** the tile cap's refusal names the cap only (a tile whose vertices and links' ends pass 0xffff indices is
    `ValidateNavMeshData`'s, whose message names them and whose hint, a larger `CellSize`, cures it), and more than
    `MaxNavMeshLinks` NavLinks are refused before the bake with the hint "remove NavLinks"; `NavigationBakeInput.h`
    drops `NavLinkComponent.h`; the view's header, the record and Architecture name the authored one-way arc's
    arrowhead; `unconnectedLinks` and the validator's held rule search a sorted table; the worker-count case bakes the
    arena with a link from the floor to the platform, which every worker count keeps.

## The W51.3 record

W51.3 makes decisions 3K and 3L exact and lands the documents, with the W51.1 review's fixes (its record, above) and the
validator case's move, as one checkpoint commit on `milestone/m51`:

- **FeatureTest (3L).** `Scaffold/NavigationLinks.jsonl` (IdSeed 4801) makes `NavigationLinks.scene`: three terraces 2 m
  apart in height (x from -60 to 60 m, z from -30 to 30 m) across the four 64 m tiles that meet at the origin (0.25 m
  cells, 0.1 m cell heights), a beach sloping 10 degrees down along +Z from the low terrace under a `HeightBands`
  `NavModifier` (`Tide`, gate 1b), a bidirectional `Leap` for every agent type from the low terrace to the middle one
  and a one-way `Drop` for the Goat alone from the high terrace to the middle one with every `NavLink` field non-default
  (gate 1), under a `Navigation` of the Goat (0.35 m, 1.2 m, 42 degrees, 0.4 m) and the Crab (0.2 m, 0.4 m, 30 degrees,
  0.2 m), baked into `Assets/Navigation/Scenes/NavigationLinks.navmesh`. Its suite `NavigationLinks.test.luau` (every
  mode): the committed bake loads; `GetAgentTypes` (gate 2); a Goat path from the high terrace to the low one that
  crosses the tile border and reports the drop, then the leap, each with its entity, kind and ledge; the Crab finds no
  way down and no crossing; the drop is never walked back; and every query with `MinY` on the beach stays above the
  tide. `Scaffold/NavigationLinksReplay.jsonl` (IdSeed 4802) adds `LinkGuide.luau` (moved by `MoveX` and `MoveY` over
  the terraces) and `LinkGoat.luau` (a path to the guide every 24 fixed steps, never while on a link, each crossing
  played as one straight move, counters only) and records `Assets/Tests/Replays/NavigationLinks.replay` (1,400 ticks):
  the goat drops, then leaps, and ends on the low terrace beside the guide; without its input the guide stands beside
  the goat on the high terrace and the expectation fails. `Scaffolds.json` lists both before `Suites.jsonl`, and
  `Suites.jsonl`'s `Testing.Suites` gains the suite last (the replays' glob already takes the replay).
- **Perf (3K):** `navigation/Bake1600m/seconds`, `navigation.bake` of a generated scene
  (`Assets/Perf/NavigationBake1600m.scene`: a 1,600 x 400 m floor of static boxes with 200 pillars, two agent types at
  0.2 m cells) timed once in the navigation part's `--renderer none` editor; budget 300 s in `Scripts/Lib/perf.py`
  (`test_perf.py` checks it). Measured once on this checkpoint (Release, a machine shared with four builders): 0.8 s for
  512 tiles (two agent types of 256), within its budget; `navigation/150Agents/tickMs` 3.30 ms on the tiled
  `Navigation.scene` (budget 8 ms).
- **Python:** `test_navigation.py`'s "the bake joins a link and reports the one it cannot, and paths report their
  crossings" (two terraces on the tile border x = 64 m: each agent type's tiles and links, `unconnectedLinks`,
  `NAV_LINK_INVALID`, and a play session's crossing with its kind and entity).
- **The validator's case** moved to `Tests/Source/EditorCore/Project/ProjectValidatorNavigationTests.cpp` (the lead's
  word: `ProjectValidatorTests.cpp` is at MSVC's section limit, and three phase 9 branches add to it), which keeps only
  the ledger's table entries.
- **Documents:** Architecture §2.2 (`UseDetour()`'s define), §5.3 (`NavModifier`'s `HeightBands`, `NavLink`), §6.8
  (format 2), §6.13 (the tiled bake, the links, the run-time tiles), §7.4 (the importer's versions), §8.10 (the view),
  §11.5 (the options, crossings and `GetAgentTypes`), §13.5 (`navigation.bake`'s fields), §13.7 (`NAV_LINK_INVALID`) and
  §15.5 (`Navigation.scene`'s tiles, `NavigationLinks.scene`); the Roadmap's accepted limits; `Docs/Backlog.md` §2's
  navigation row (links and the tide done), §6's tiles row (links, `MinY`, the climb) and two §6 rows (the search box at
  fine cells, Detour's portal links); the skills `luau-gameplay` (`navigation`: options, crossings, `GetAgentTypes`, the
  tide) and `game-building` (`navigation`: tiles, `NavLink`, `HeightBands`).
- **Runs** (the checkpoint's, on its final tree): `Build.py` of the Debug and Release Tests, the editors with them (no
  warning); `Test.py --suite unit --config Debug` over the navigation filter (224 cases), passed once the cap case's
  starts lay in one tile (its rerun passed); the same cases' two reviewed fixes shown failing without them (the
  five-link case and the joins case at `MaxStep` 0); the Debug unit suite unfiltered and sharded (5,677 cases, 67
  shards, every one complete), passed; `Test.py --suite unit --config Release` over the navigation cases (87, the digest
  and the fuzz case's 10,000 iterations among them), passed; `Scaffold.py` (120 scaffolds) after the engine assets'
  bake, then `Scaffold.py --check`, passed (the first run found the suite's options untyped, `{ MinY: number }` where
  `NavigationQueryOptions?` was expected, and `local options: NavigationQueryOptions` fixed it); `Test.py --suite
  feature --config Debug --require-gpu`, passed with every gate green; `Test.py --suite automation --filter
  test_navigation,test_perf --require-gpu`, 24 passed; `Perf.py --config Release` once (two warnings outside this wave:
  `playCopy` over budget on the loaded machine, and `water/Buoyancy64` not captured, its `play.start` finding a session
  still active after the replay part that precedes it, which this wave does not change); `GenerateDocs.py --config
  Debug`, then `--check`, passed; `MakeValidationFixtures.py --check`, `Lint.py` on the changed files and `Format.py
  --check`, passed.
- **Departure (the replay's recording):** `NavigationLinks.replay` is recorded by `input.record` and `play.step` with
  planned input, as `NavigationReplay.jsonl` records `Navigation.replay`, not by the recording suite
  `Record.NavigationLinks` decision 3L names: the replay re-records from its own events (`input.readReplay`), and its
  guide and goat are the scene's autopilot and agent, so no suite is bound and the ledger's suites row counts it as
  unbound (125 at the landing, not 126).
- **The W51.3 review fixes** (`bin/Reviews/P9/M51-W3-review.md`: 8 minor, 2 nits; every finding fixed, the rechecked
  W51.1 and W51.2 fixes otherwise holding):
  - **The lift's test (minor).** "a link on the walkable surface joins for an agent type that steps exactly one cell"
    bakes tops at 0 (on the lattice, not off it as the W51.2 fixes said) and 0.02, 0.05 and 0.08 m, none of which
    reaches the tie, so it passes with a lift of one cell. "NavigationWorld: a link's start on the floor is stored under
    detail heights two cells above it, at a step of one cell" (a hand-made tile whose detail vertices lie 2 x
    `CellHeight` + 0.01 m above its polygon, its bounds holding them as a bake's do, a link starting on the polygon,
    `MaxStep` = `CellHeight`) failed with `Lift = CellHeight` (the link not connected, the path not complete) and passes
    with one and a half cells.
  - **One climb (minor).** `GetDetourClimb` (`max(MaxStep, CellHeight)` for a gridded tile, 0.9.0's `MaxStep` for a
    version 1 tile) is both Detour's `walkableClimb` and, with a cell, the links' reach, which used the unclamped step.
    "NavigationWorld: a payload of no step keeps its portal and its link across tiles whose heights round apart" (two
    joined tiles of `MaxStep` 0 at 0.1 m cells, their floor 2.3 m on the lattice as `0.0f + 23 x 0.1f` and `1.0f + 13 x
    0.1f`, detail vertices a cell up as Recast's are) failed without the clamp (the path not complete, the link not
    connected). The joins case at one cell of step passes with or without the clamp, as the bake's refusal makes it a
    no-op for a baked mesh; its failing proof is its earlier `MaxStep` 0 form (`units-w1fix-without.log`), kept as the
    history, and W51.3's trailer's "the joins case failing without its fix" means that form.
  - **The link table's test (minor):** it asserts the early refusal's own hint ("remove NavLinks"), which the first
    tile's cap would not give; without the early check it failed.
  - **The view's links in Python (minor):** `test_navigation.py`'s "the navigation view draws the links" (a rendering
    editor, `require_gpu`): an annotated capture over the ledge differs once both NavLinks are destroyed and the scene
    baked again, and repeats exactly.
  - **The replay's departure (minor):** recorded above.
  - **The codes' documents (minor):** `NAV_LINK_INVALID`'s far rule in `NavigationValidation.h` (the code's comment and
    `FindNavigationSceneIssues`' list), its `ValidationCodeInfo` (with "keep both ends within 16,384 m of the origin"),
    `Docs/Reference/Validation.md`, the `game-debugging` skill's row and Architecture §13.7; the NavLinks among
    `NAV_MESH_STALE`'s inputs in `NavMeshStaleCode`'s comment and §6.13. Its `ValidationCodeInfo` and skill row lie
    outside M51's regions of those contended files: routed to the lead.
  - **The game-building page (minor):** its Limits bullet (tiles, a tile's heightfield at most 4,096 cells a side, the
    8,191 cells of height, no run-time rebakes, crowds or avoidance) and "Declare it" (`NavLink` with `NavModifier`; the
    `MaxStep` rule and its remedy).
  - **MaxStep's and CellHeight's descriptions (minor)** state the refusal (the references regenerated); the refusal's
    hint offers a lower `CellHeight` only for a step of at least `MinNavCellSize`, and "an agent type that steps less
    than one CellHeight is refused with a hint" checks it at 0, 0.05 and 0.1 m.
  - **Nits:** Architecture §6.13's hash list, §13.5's bake inputs and §7.4's cooking (format 2, a version 1 source as
    one ungridded tile per agent type), and Perf.py's measured 0.8 s; `NavigationDebugDraw.h`'s comment re-wrapped.
  - **Runs:** `Build.py` Debug and Release Tests with their editors (no warning); the three new or sharpened cases shown
    failing without their fixes (`units-w3fix-without.log`: the lift case with `Lift = CellHeight` once its tile's
    bounds held its detail heights, `units-w3fix-lift.log`; the link table's hint; `units-w3fix-without2.log`: the
    clamp); `Test.py --suite unit --config Debug` over the navigation filter (226 cases), passed; `Test.py --suite unit
    --config Release` over the navigation cases (89), passed; `Test.py --suite automation --filter test_navigation
    --require-gpu` (6, the view's links among them, none skipped), passed; `GenerateDocs.py --config Debug`, then
    `--check`, passed; `Lint.py` on the changed files and `Format.py --check`, passed.

## The W51.4 record

W51.4 lands decision 3C's world islands at M51's merge into `landing/phase9`, over M50 (ADR 0060's phase 9 ledger,
cross-check finding 1), as the landing builder's adaptation checkpoint after the merge commit:

- **The gathering (3C).** `CollectNavigationBakeInput` (`Scene/NavigationBakeInput.cpp`) finds every effectively enabled
  entity whose `SubScene` names a scene, in canonical order. A scene with none, or without an effectively enabled
  `Navigation` (the world's own: a placement leaves an island's out), is read as it is, so its input and hash are those
  of W51.3 (the arena's recorded hash unchanged). Otherwise the input is read from a bake-only copy of the scene
  (`SceneSerializer::ToJson`, then a strict `FromJson` into an edit scene of the same registry, name and seed) in which
  each anchor's island is placed by M50's `PlaceSubScene` from the island's saved scene asset (`AssetManager::Load`, a
  `SceneData` document, as an export loads it): ids derived from the anchor, the anchor's transform, the settings rule
  that leaves the island's `Navigation` out. The rest of the function, now `Utils::CollectSceneBakeInput`, reads the
  copy, so the islands' static colliders, modifiers and links join the world's in canonical order and the hash; the
  scene itself is never changed. An island that does not load, an asset that is not a scene and a placement error fail
  the bake with the anchor named (`the island of the SubScene of <id>`), which `NAV_MESH_STALE` reports as an input that
  cannot be read. Play needs no change: the session's navigation is the world's one mesh.
- **Choice (a failing island).** The bake fails rather than skip an island it cannot place: a world mesh silently
  missing an island would read as current. `SUBSCENE_INVALID` already reports an anchor with no scene, which the
  gathering passes by.
- **`NAV_MESH_STALE`** (the lead's landing item, M51's W51.3 review): its `ValidationCodeInfo`, the game-debugging
  `validation-codes` row, `NavigationValidation.h`'s comment, the staleness message and Architecture §13.7 name the
  `NavLink`s and a world's saved `SubScene` islands among the bake input's parts; `Docs/Reference/Validation.md`
  regenerated. Architecture §6.13 gains "A world's islands"; the game-building navigation page says a world's bake reads
  its saved islands.
- **Tests.** "NavigationBakeInput: a world's bake gathers each SubScene anchor's island under it, and an island's edit
  makes the world's mesh stale": a world with a Navigation and a seabed, and an island (a quay, a NotWalkable rock, a
  jetty `NavLink` and a Navigation of its own) published as a scene asset under an anchor 40 m east; the input holds the
  seabed's 12 triangles and then the quay's under the anchor, the rock's modifier and the jetty's link with ids derived
  from the anchor, the world's Navigation and settings, and the world is unchanged; a disabled anchor and an anchor
  naming no scene gather nothing; a mesh with the gathered hash is current until the island is saved with its quay
  raised, then `NAV_MESH_STALE`; a removed island fails the bake naming the anchor. With the gathering disabled the case
  fails (`gatheredHash != alone` and the triangle count). `test_navigation.py`'s
  `test_a_world_whose_island_is_a_sub_scene_bakes_a_path_across_the_island`: an island saved and closed, a world with a
  Navigation and a `Manual` anchor 40 m east, `navigation.bake`, then in play a complete path across the island while it
  is not loaded (`Unloaded`), then the island's quay moved and saved and the world's mesh `NAV_MESH_STALE`.
- **Runs.** On the merged tree (`landing/phase9` after the M51 merge `6a1a6c08`), logs in
  `bin/Reviews/P9/scratch/LAND9/`: the Debug build (29 projects, 0 warnings) and the Release editor (0 warnings); the
  case alone (176 assertions) and, with the gathering disabled, failing (`w514-without.log`, 1 case run); the navigation
  unit filter of M51's runs with `ProjectValidator*`, `SubScenes*`, `DocExamples*` and `StatsMethods*` (325 passed, the
  one child target skipped); `MakeValidationFixtures.py --check`; `GenerateDocs.py --config Debug` (`Validation.md`
  updated); the engine assets baked, `Scaffold.py` (every scaffold passed, FeatureTest unchanged: `Navigation.navmesh`,
  `Navigation.replay` and the merged suites as the branches recorded them) and `Scaffold.py --check` (byte for byte
  outside `Library/`); the automation suite's `test_navigation` and `test_perf` in Release (29 passed); `Format.py
  --check` and `Lint.py`. The determinism suite runs on the final merged tree (the landing brief).

### The last-fixes recheck's fixes (at the landing)

The lead's recheck of `dbb0281c` (`bin/Reviews/P9/P9-lastfixes-review.md`, 2026-11-30): approved but for one minor finding
and one nit, both fixed at the landing (`landing/phase9`, the checkpoint "Landing: the last-fixes recheck's fixes (phase
9)"):
1. **(minor) The reach had no test of its own.** "NavigationWorld: a payload of no step keeps its portal and its link
   across tiles whose heights round apart" failed without the clamp only through Detour's `walkableClimb`: with both tiles'
   detail vertices a cell up, each link end landed 0.05 m below its lifted point, inside the old reach of `MaxStep` and a
   cell (0.1 m). Tile 1's detail vertices now lie at its polygon (tile 0 keeps Recast's form, so the lifted start stays
   stored): the end lands 0.15 m below its lifted point, inside the reach of one climb and a cell (0.2 m) and outside the
   old one. With only `MarkConnectedLinks(agent, linkCount, source.MaxStep + source.CellHeight)` restored, the case failed
   at `IsLinkConnected(0, 0)` alone (`bin/Reviews/P9/scratch/LAND9/m52/nav-case-without.log`, 1 case); with the fix it
   passes (`nav-case-with2.log`).
2. **(nit) Two comments re-wrapped:** `NavigationDebugDraw.h`'s `AppendNavigationDebugDraw` paragraph and
   `NavigationValidation.h`'s `FindNavigationSceneIssues` paragraph, at the blocks' width.

### The merge review's fixes (at the landing)

The lead's merge review of phase 9's landing (`bin/Reviews/P9/LAND9-review.md`, 2026-11-30), finding 1 (minor), fixed in
the validation as the lead decided (the landing's checkpoint "Landing: the merge review's fixes (phase 9)"):
- **An island's link was never checked.** W51.4 put each island's `NavLink`s into the world's bake input, but
  `NAV_LINK_INVALID` walked only the world scene's own entities, and an island's file has no `Navigation` to check them
  against, so `project.validate` stayed clean while `navigation.bake` listed the island's unjoined link by its placed id.
  Now the placement is one type, `NavigationBakeScene` (`Scene/NavigationBakeInput.h`): `Create` gives the scene itself
  or a world's bake-only copy with its islands placed, with each island's anchor, path, placed entities and roots, and
  `CollectNavigationBakeInput` reads it (the bake's input and hash are unchanged). `FindNavigationSceneIssues` places
  the islands once, for the staleness check and the links: after the world's own links it checks each island's, as the
  copy places them, against the world's `Navigation` (agent types, reach, tiles) and, when current, the mesh's link
  table (the placed ids), and reports each finding on the anchor (component `SubScene`, field `Scene`), its message
  naming the island's scene and the link's path in it (its root's segment counted among the island's roots alone, as a
  world child of the anchor may share its name). A placement that fails leaves the islands' links unchecked, as
  `NAV_MESH_STALE` names the failure when the mesh loads.
- **The documents:** `NAV_LINK_INVALID`'s `ValidationCodeInfo` (`Docs/Reference/Validation.md` regenerated), the
  game-debugging `validation-codes` row, `NavigationValidation.h` and Architecture §13.7. `unconnectedLinks`' description
  and the game-building navigation page already said so.
- **Tests.** "NavigationValidation: an island's NavLink is checked as the world's bake places it and reported on its
  anchor": a world link with an unknown agent type, then an island's link for the island's own agent type (which the
  world lacks) and one whose ends lie three tiles apart, both on the anchor with their island paths (the first under a
  root that shares its name with the anchor's own child), and, once the mesh is current and joins the island's jetty by
  its placed id, its floating link too. Without the islands' check it failed
  (`bin/Reviews/P9/scratch/LAND9/fixes/nav-without.log`, 1 case). `test_navigation.py`'s world case now expects the
  island's floating link as `NAV_LINK_INVALID` on the anchor, naming the island and `/Floating`, where it asserted an
  empty report.

### The recheck's nits and the review's follow-ups (at the landing)

The lead's recheck of the merge review's fixes (`bin/Reviews/P9/LAND9-fixes-recheck.md`, 2026-11-30: 3 nits) and the merge
review's out-of-scope follow-ups, in the landing's checkpoint "Landing: the recheck's nits and the review's follow-ups
(phase 9)":
- **An island that cannot be placed.** The new validation case removes the island at its end: the islands' links go
  unchecked and the world's `NAV_MESH_STALE` names the failure. Its message now carries the failure's contexts after its
  message (`Error::ToString`'s order), so it names the anchor ("the island of the SubScene of <id>"), as the W51.4 record
  says; before, it carried the innermost message alone.
- **A `NavLink` under an anchor's `Proxy`** (the recheck's follow-up 1). The world's own links are checked in
  `NavigationBakeScene`'s scene, the bake-only copy where a placed island's anchor has its `Proxy` disabled, so such a link,
  which the bake leaves out, is no longer reported as one the mesh does not hold; its path is still the world's. Case:
  "NavigationValidation: a NavLink under an anchor's Proxy is left out while its island is placed, as the bake leaves it
  out" (not reported with the island placed, reported with the anchor disabled).
- **The documents.** The game-debugging skill's `SKILL.md` gains M51's entry (tiles, `NavLink`, `unconnectedLinks`, the
  `MaxStep` refusal); `NavigationLinkCrossing`'s description and the luau-gameplay navigation page say that an island's link
  crossing names the link's placed id, which exists only while the island is loaded; Backlog §6 records that no Perf scene
  measures W51.4's copy and placement.

## Before milestone completion

- [x] W51.1 committed, its first checkpoint fixing the grid and format 2; [x] the lead's review pass taken and every finding fixed.
- [x] W51.2 committed; [x] the lead's review pass taken and every finding fixed.
- [x] W51.3 committed; [x] the lead's review pass taken and every finding fixed.
- [x] W51.4 committed at the merge over M50 (the world's islands in its bake); [x] reviewed in the merge review and every finding fixed.
- [ ] The landing: phase 9's batch in the ledger's train order, the contended files' earlier hunks kept, FeatureTest regenerated (`Navigation.replay` re-recorded with its reason), every golden byte-identical, the merge review's findings fixed, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture (§2.2, §5.3, §6.13, §7, §8.10, §11.5, §13.5, §13.7, §15.5, §18), the Roadmap, the Backlog (§2's row 88 narrowed, §6's rows 351 and 353, decision 1's rows), `Vendor/Detour/VENDOR.md`, the skills and the generated references describe what landed.
- [ ] S14's part 1 checks met in the cases, suite and replays above, and reported to the Skerries session through the product owner, with the corrections above and the crab and buggy checks named as M62's.
