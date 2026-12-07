# 0079 — Phase 11's setup: the Skerries findings of 2026-12-01 and 2026-12-02

- **Status:** accepted. On 2026-12-02 the product owner chose a fix batch before phase 11: the defects and three small additions ("Fix batch + 3 small adds").
- **Date:** 2026-12-02.
- **Decided by:** the product owner (the batch, before phase 11); the lead (the items and their designs).
- **Base:** main `8490f290`, engine 0.11.0, phase 10's gated tree.
- **Authority:**
  - `Docs/Decisions/0060-skerries-engine-program.md`, the program. This is phase 11's setup, as ADR 0073 was phase 10's.
  - `Docs/Decisions/0051-gates-in-proportion.md`: changes straight to main run their targeted checks.
  - `Docs/Decisions/0023-verification-without-duplicate-work.md`.
- **The briefs:** `Projects/Skerries/Design/EngineTasks/` S04 ("Checked on engine 0.10.0 (2026-12-01)"), S05 ("Checked on engine 0.11.0 (2026-12-02)"), S06 ("Checked on engine 0.10.0 (2026-12-02)"), S07 ("Checked on engine 0.10.0 (2026-12-01)") and S14 ("Checked on engine 0.10.0 (2026-12-01)").
- **The triage:** `bin/Reviews/P11/brief-triage-2026-12-02.md`. It checks each of the 22 findings against `8490f290`: 8 defects, 9 missing features, 4 working as designed, and 1 not settled from the code.

## Context

The Skerries session adopted 0.11.0 and checked phases 9 and 10 in the game. Its findings, as the triage classes them:

- **Defects:**
  - a goal on a navmesh polygon's edge reads as not reached, ending at the coarse edge's height (S14);
  - the navigation overlay drops the link arcs on a large mesh, because the polygon edges fill its line cap first (S14);
  - validation reads an island scene as a scene on its own. That gives 242 false warnings, and the fixable `ENTITY_DANGLING_REFERENCE` would clear the island's references to world entities (S06);
  - a texture view rendered at an interval above 2 never shows its GPU time in `stats.get` (S07).
- **Documents that say more than the code:**
  - a `.meta`'s `ImporterVersion`, which no upgrade or re-import rewrites: phase 10's relay, ADRs 0060, 0072 and 0077, and the reference schema all claim otherwise (S04, S05);
  - `RandomPoint`'s reach, and the path search's limits (S14);
  - `UvRect` read as a `Color` (S07).
- **Missing features the owner chose to add now:**
  - an export that refuses a stale Runtime (S04);
  - an `editor_launch` that keeps its place in the GPU queue (S07);
  - the process heap and the voices in `Application.GetStats` (S06).

The rest are features for phase 11 or 12 or the Backlog, recorded below. The Skerries session gets the corrections and the answers in `bin/Reviews/P11/relay-corrections-2026-12-02.md`, given to the product owner with this record.

## Decisions

### 1. Scope

**In (this setup, straight to main before phase 11 forks):**

1. **Navigation (S14).**
   - **(a) A goal on a polygon's edge is reached.** `NavigationWorld::FindPath` (`NavigationWorld.cpp:744-776`) decides that the path reached its goal from the last corner's `DT_STRAIGHTPATH_END` flag, not from the corner equalling the goal. It writes the goal's surface point over that corner, and the start's over the `DT_STRAIGHTPATH_START` corner. Interior goals are unchanged, since Detour returns them as given.
     - **Case:** "NavigationWorld: a goal on a tile border is reached, its last corner at the surface's height", over a sloped two-tile mesh whose coarse edge height differs from its detail surface. It fails today.
   - **(b) The overlay draws the links first.** `NavigationDebugDraw` appends the links (baked, then authored) before the polygon edges, and the header's order sentence changes with it. A mesh whose lines pass the list's cap logs the dropped count once.
     - **Case:** "NavigationDebugDraw: a mesh whose edges pass the list's cap still draws its links".
   - **(c) The documents.** These say what the code does:
     - `RandomPoint`'s description and luau-gameplay's navigation page: it reaches polygons by walking, never across an off-mesh link (ADR 0070);
     - `FindPath`'s description: the 4,096-polygon corridor and the 8,192-node search, a cut search reported as not reaching its goal (Backlog §6's limit).
2. **Island validation (S06).** For a scene that some world's `SubScene` anchor names:
   - An entity reference the island does not hold is resolved against each world that names it. One found there is not dangling, and `fix` leaves it.
   - `SCENE_NO_PRIMARY_CAMERA` and `AUDIO_NO_LISTENER` are not reported on such an island when every world that names it has a primary camera and a listener.
   - An island that no world names keeps both reports, as a scene on its own does.

   **Cases:**
   - "ProjectValidator: an island's reference to an entity of a world that names it is not dangling, and the fix leaves it";
   - "ProjectValidator: an island whose worlds have a primary camera and a listener reports neither code";
   - the kept case of an island that no world names;
   - a `test_sub_scenes.py` validate case.
3. **A texture view's GPU time (S07).**
   - `RenderStatsHistory` keeps each pass's last GPU sample and the frame it came from. `stats.get`'s pass rows report it beside the frame's own values, for example `lastGpuMilliseconds` and `lastGpuFrame`.
   - The frame's GPU sum, which `Application.GetStats` reads, stays this frame's own.

   **Cases:**
   - "RenderStatsHistory: a pass recorded every fourth frame keeps the GPU time of the last frame that recorded it";
   - a filtered `TextureViews` gpu case at an interval of 4;
   - `test_stats`.
4. **`Application.GetStats`' memory (S06).**
   - `PerformanceStats` gains the process heap's committed bytes, with whether it is available, and the number of playing voices. Both are read in every host as `stats.get` reads them.
   - Both are telemetry, outside the state hash.
   - They get FeatureTest coverage in every mode (Editor, Release, Dist): available and positive where the platform reports them, not an exact value.
5. **The export's Runtime (S04).**
   - `Build.py` writes a build stamp beside each Runtime it builds, as it writes `THIRD_PARTY_NOTICES.txt`: the engine version and the source's build id.
   - The exporter (`Exporter.cpp:941-951`, `LocateBinaries`) refuses a Runtime with no stamp, or one whose engine version is not the editor's, with `InvalidState` and a hint naming the `Build.py` command. It warns in the export's result when only the build ids differ.
   - The builder decides the stamp's form and whether an older stamp-less `bin/` is refused or warned, and records it.
   - Architecture §14.2 step 4 follows.

   **Cases:**
   - "Exporter: a Runtime built by another engine version is refused, naming the build command", over a fake `bin/`;
   - a `test_build_script.py` case for the stamp.
6. **The bridge's launch wait (S07).**
   - An `editor_launch` whose tool call carries a progress token waits for the GPU lock up to the scripts' lock timeout (3 h by default), not the 25 minutes. It keeps its one place in the lock's queue, while the server's progress notifications report the wait.
   - A call without a progress token keeps the 25-minute bound, so a client that sends nothing still gets the holder's name before its own 30 minutes (ADR 0036 friction F14).
   - The builder confirms from the bridge's long-call precedent (Skerries' S20, `test_run`'s progress) that the progress keeps the call alive, and records it.
   - **Cases** in `Tools/MCP/tests`: the bound with and without a progress token, and the queue place kept.
   - The documents: Architecture §13.8, and game-building's launch notes.
7. **The documents (S04, S05, S07).**
   - **(a) A `.meta`'s `ImporterVersion`** is the importer's version when the `.meta` was created, or rewritten for another importer by `project.validate`'s fix. It is informational: imports and the cache key use the registered importer's version, and no upgrade or re-import rewrites it (Architecture §6.4). These change to say so:
     - the reference schema's description (`ReferenceGenerator.cpp:1030`);
     - `AssetMetadata.h:76`'s comment;
     - dated amendment notes in ADR 0060 (decision 6's M53 row, `:259`), ADR 0072 (`:182`) and ADR 0077 (`:332`).
   - **(b) `UvRect`.** Its description (`UiRegistration.cpp:300-303`) and luau-gameplay's UI page say that a script reads it as a `Color`, its `r`, `g`, `b` and `a` being x, y, width and height.

**Out, recorded in `Docs/Backlog.md` by this record's commit:**
- **Foliage, no milestone:**
  - a yaw range in place of `RandomYaw` (a component version);
  - `Place` points that carry a yaw and a scale;
  - strokes over several layers and per-dab radii.
- **Sub-scenes, M65 if its plan takes them, otherwise later:**
  - `Distance` measured to a box or the island's bounds, and a hold count that scripts raise and lower;
  - an entity reference across islands.
- **Editing, no milestone:** moving or copying entities between open scenes, keeping ids and references.
- **Scripting, no milestone:** a four-component script type for rectangles (`UvRect` and its kin).
- **Navigation, M62's row:**
  - `NavModifier` agent types;
  - a query's `MaxY`;
  - a `RandomPoint` that follows links;
  - `NavLink` readable by scripts;
  - a cut search told from an unreachable goal, or a pool sized to the mesh.
- **Unchanged:** the placement cost (M65's measured case, the Hollows), and the Debug editor's speed (no engine change; the game is asked for a `profiler.capture`).

### 2. Structure

| Builder | Items | Files (expected) | GPU |
|---|---|---|---|
| `p11s-validate` | 2 | `EditorCore/Project/ProjectValidator.cpp`, `ProjectValidatorSubSceneTests.cpp`, `Tests/Automation/test_sub_scenes.py`, validation fixtures if a pair is added | the automation filter |
| `p11s-tools` | 5, 6, 7 | `Scripts/Build.py`, `EditorCore/Export/Exporter.cpp`, `Tools/MCP/engine_mcp/launcher.py` (and `server.py`), their tests, Architecture §6.4, §13.8 and §14.2, `ReferenceGenerator.cpp`, `AssetMetadata.h`, `UiRegistration.cpp`, luau-gameplay's UI page, game-building's launch notes, the three ADR notes | the automation filter (export) |
| `p11s-nav` | 1 | `Navigation/NavigationWorld.{h,cpp}`, `Scene/NavigationDebugDraw.{h,cpp}`, `Scripting/Bindings/Navigation.cpp`, luau-gameplay's navigation page, their tests, FeatureTest's re-recorded replays | `Scaffold.py` if a replay moves |
| `p11s-stats` | 3, 4 | `Renderer/RenderStats.{h,cpp}`, `Automation/Methods/StatsMethods.{h,cpp}`, `App/Application.cpp`, `Scripting/ScriptPerformanceStats.h`, the `GetStats` binding, FeatureTest's coverage, `test_stats` | yes |

- **Worktrees and review.** Each builder works in its own worktree on `setup/p11s-<name>` from main. Each change gets one independent review before the lead lands it.
- **Landing order:** `p11s-validate`, `p11s-tools`, `p11s-nav`, then `p11s-stats`. A later lander first merges main into its branch, regenerates the references and FeatureTest there, and reruns its checks. The lead then merges it into main (`Setup: merge p11s-<name>`).

### 3. Determinism, hashes and goldens

- **Item 1(a)** changes a path that ends on a polygon's edge: its last corner and its `reached`. FeatureTest's `Navigation.replay`, and any replay whose agents path to an edge goal, may move. `Scaffold.py` re-records each with its reason. The demos hold no navigation mesh. The Skerries session hears that its own replays may move.
- **Items 2 to 7** change no state hash: item 4's fields are telemetry outside it, item 3 is statistics, item 1(b) is an editor annotation.
- **No golden changes,** since no golden shows the navigation overlay. A golden that changes is reported to the lead before it is updated.
- **The version** stays 0.11.0.

### 4. Process and gates

- **Checks.** Each change runs the targeted checks it touches (ADR 0051):
  - the filtered unit cases;
  - the filtered gpu cases at Vulkan 1.4 and 1.3;
  - the automation filter;
  - `Tools/MCP/tests` through the automation suite's filter;
  - `Scaffold.py` and `--check` when FeatureTest changes;
  - `Lint.py`, `Format.py --check` and `GenerateDocs.py --check`.
- **The gate.** No `PreCommit.py`. Main is not pushed until phase 11's gate passes on a tree that holds this setup.
- **Relay.** The corrections go to the Skerries session now. What this setup lands goes after it lands, with the replays that may move.

## The p11s-nav record

Item 1, on `setup/p11s-nav` from main `54d71f8a`.

### (a) A goal on a polygon's edge

- **What Detour did.** `findStraightPath` clamps both ends onto their polygons with `closestPointOnPolyBoundary`. Its point-in-polygon test counts a point on a polygon's +X or +Z edge as outside, and then interpolates between the polygon's coarse vertices, off the detail surface. Every point of a tile's border is such a point for the lower tile's polygon, which `FindNearest` keeps, since Detour's tile walk visits it first. The corner was the coarse edge's, and `Complete` (the last corner equal to the goal's point) false.
- **The fix** (`NavigationWorld::FindPath`). Detour flags the corner that holds the start `DT_STRAIGHTPATH_START` and the one that holds the end `DT_STRAIGHTPATH_END`. The first takes the start's point on the surface and the last `end`. The path is `Complete` when the corridor reached the goal's polygon (as before) and its last corner carries the end flag.
  - **One corner more than the cap.** Detour stops at a full buffer before it can merge an equal end into the corner that filled it, which then keeps its start flag: a goal at the start under a cap of 1 ("NavigationWorld: a reachable path of exactly its corner cap reaches its goal" failed on the first version, `unit-1.log`). `FindPath` asks Detour for `maxCorners + 1` corners and keeps at most `maxCorners`: a path within the cap ends with the flagged end, and a longer one is cut at the cap with an unflagged last corner. The kept corners are the same whatever the buffer, since Detour only ever merges a point into the last corner.
  - **What does not move.** An interior end comes back from Detour as given, so its corner does not change. A crossing's corners are a link's ends, which keep Detour's points. `FindPath` reports no length.
- **The partial path's end too.** `end` is the goal's point when the goal is reachable, else the corridor's last polygon's point closest to it, which is often on that polygon's edge and was moved by Detour the same way. The end corner takes `end` in both cases, as the header always promised ("to the point of the corridor's last polygon closest to the goal").
- **A version 1 mesh keeps 0.9.0's answers.** ADR 0070 decision 12 promises that a mesh a game has not rebaked answers bit for bit as 0.9.0 does. "NavigationWorld: a version 1 mesh answers every query as engine 0.9.0 does" pins it ("a drift is a bug ... never a digest to update"). So the new ends apply to gridded meshes (format 2) only, and a version 1 agent type keeps the old rule (`NavigationWorld::Agent::Gridded`). Its corners are the same under the larger buffer, and its digest holds. Backlog §6's tile row now names the ends among a version 1 mesh's old limits; a rebake gives the fix.
- **The case:** "NavigationWorld: a goal on a tile border is reached, its last corner at the surface's height", over `MakeSlopedBorderMesh`: two joined 64 m tiles sloping 16 m along +Z, whose detail surface dips 2 m below the coarse border edge at its middle, (64, 6, 32). It checks:
  - paths from either side to that point reach it there;
  - a path from it starts there, and its interior goal comes back as given;
  - a path from it to itself is one corner there, reached (the brief's goat at its home);
  - a corner cap of 1 leaves the path not reached.

  "NavigationWorld: a partial path ends on the surface at the point closest to its unreachable goal" covers the partial end: over the same mesh with its tiles unjoined, a path across the border ends at (64, 5.625, 30), not at the coarse edge's 7.5 m.

### (b) The overlay

- **The order.** `AppendNavigationDebugDraw` appends the baked links, then the authored `NavLink`s, then the polygon edges. The header's order sentence follows, and so do Architecture §6.13 (the navigation view) and Backlog §6's row of the queries' reaches.
- **Logged once.** A process-wide flag would be a mutable global (Architecture §3 rule 5), so the caller keeps the state: `NavigationDebugDrawLog`, the mesh whose dropped lines were last logged.
  - With one, a drop is logged at Warn only for a mesh other than the one it holds. Without one, each call that drops lines logs.
  - The editor's viewports (`EditorHostViewports`, which build the view every frame) keep one, through `AppendRenderAnnotations`' new last parameter `navigationLog`. `viewport.screenshot` passes none, so each capture logs its own drop.
  - The line names the mesh's path, the dropped count, the lines tried and the list's cap.
- **The case:** "NavigationDebugDraw: a mesh whose edges pass the list's cap still draws its links". The mesh is hand-made: two tiles of 128 x 128 one-cell squares (66,048 edges) with a one-way baked link, and the scene holds an authored `NavLink`. It checks:
  - the list holds 65,536 lines: first the 10 of the baked arc in its agent type's colour, then the 8 of the authored arc, white;
  - 530 are dropped, logged once, naming the mesh's path and the count;
  - the same host's next call logs nothing, the same log warns again once for another large mesh (and then holds it), a call without a log logs again, and a scene whose lines fit logs nothing.

  "EditorHostViewports: the scene view logs the lines a navigation mesh leaves out once" extracts the scene view three times over the same mesh: each snapshot's annotations hold 65,536 lines and drop the rest, and one warning is logged. `Test::MakeLargeTestNavMesh` (`Support/NavigationTestScene`) builds the mesh for both. M51's links case now reads the new order.

### (c) The documents

- `FindPath`'s description names the 8,192 polygons the search visits and the 4,096 of its corridor. A search cut by either reports that it does not reach its goal, as an unreachable goal does.
- `RandomPoint`'s description says it reaches polygons by walking, never across an off-mesh link.
- luau-gameplay's navigation page says both, and to plan a long trip in legs.
- Architecture §11.5's `Navigation` row says the same, with the path's ends on the surface. `NavigationWorld.h` names the limits and the ends at `FindPath`. game-debugging's tiled navigation note says the arcs come first.
- The references regenerate.

### Determinism, the demos and the goldens

- **The demos hold no navigation mesh:** `Projects/Tetris`, `Projects/RollingBall` and `Tests/Projects/*` stage no `.navmesh` and no `Navigation` component (their `.eproj` "Navigation" is the UI's). FeatureTest's `Navigation.navmesh` and `NavigationLinks.navmesh` are gridded, so their paths take the new ends, yet no replay moves: `Scaffold.py --check` re-records `Navigation.replay` and `NavigationLinks.replay` byte for byte (below). Their floors are flat or planar (the arena's floor and ramp, the terraces), where a coarse edge and the detail surface agree, which is the likely reason. The Skerries session's replays may still move where their paths end on an edge of its hills.
- **No golden draws the overlay** (decision 3), so no golden can move; the order change reaches only the annotations of `viewport.screenshot {annotate: {navMesh}}` and the scene view.
- The version stays 0.11.0.

### Runs

2026-12-02, logs in `bin/Reviews/P11/scratch/p11s-nav/`:
- Debug (every project) and Release (Editor) builds: 0 warnings (`build-debug-4.log`, `build-release-2.log`).
- **The proofs on main's code** (`NavigationWorld.cpp` as on main, `NavigationDebugDraw.cpp` as on main with the new signature):
  - the first two cases: 2 of 2 failed (`unit-proof-without-fix.log`): the border's corners at (64, 8, 32), not reached;
  - with the partial-path and host cases: 4 of 4 failed (`unit-proof-without-fix-2.log`): the partial end at 7.5 m, the arcs after the edges, no warning.
- unit, Debug, filtered over the navigation cases and those the change reaches (`NavigationWorld*`, `NavigationDebugDraw*`, `RenderAnnotations*`, `ScriptNavigation*`, `NavMeshBuilder*`, `NavMeshData*`, `NavigationBake*`, `NavigationRuntime*`, `NavigationValidation*`, `ScreenshotMethods: annotate.navMesh*`, `EditorHostViewports*`, `DocExamples*`): 149 passed (`unit-3.log`), the version 1 digest among them.
- unit, Debug, unfiltered, sharded (`--parallel 4 --timeout 14400`): 5,992 passed, 48 child targets skipped (`unit-full-2.log`). The first run (`unit-full-1.log`, before the review's test additions) lost two shards to two cases past their 120 s limit while the machine was loaded (each shard ran about four times its expected time): "ScriptApi: every registered function, ..." and "Bindings: 10,000 seeded play-session calls ..."; the final run passed `--test-timeout-scale 2`.
- `Lint.py` (0 findings, `lint-1.log`), `Format.py --check` (`format-check-2.log`) and `GenerateDocs.py --check --config Debug` (23 references, `gendocs-check-1.log`): passed.
- The commit-review pass: 4 findings, all fixed: `FindPath`'s description read "nearest to to"; the partial path's end had no case; the editor host's once-per-mesh log had no case; the warning said "once per mesh and view", which a capture without a log is not.
- **The GPU chain,** under one GPU hold after the commit `56284d16` (`gpu_chain.py`, `chain1-summary.log`):
  - the engine assets' bake with the slot's Release editor (`--renderer vulkan`): 14 baked (`chain1-bake.log`);
  - `Scaffold.py --check`: passed, the scaffolds reproduce FeatureTest byte for byte outside `Library/`, both navigation replays included (`chain1-scaffold-check.log`), so no replay is re-recorded and no hash moves;
  - `Test.py --suite automation --filter test_navigation --require-gpu` (the Release editor): 7 tests passed, none skipped (`chain1-automation-navigation.log`).

### The review's fixes

The lead's review of `56284d16` and `6f8ef1bd` (`bin/Reviews/P11/p11s-nav-review.md`: 0 blocker, 0 major, 2 minor, 3 nit) found no code defect and accepted the departures above. Every finding is fixed in one checkpoint:
- **Finding 1, Architecture §8.13.** Its navigation-view sentence gives the new order (baked links, authored links, then the polygon edges), and says that the edges past the list's 65,536 commands are left out and counted in the log, in place of "cut there".
- **Finding 2, `FindPath`'s header.** The corner cap has its own sentence: a path longer than `maxCorners` ends at its `maxCorners`-th corner, not at the corridor's point closest to the goal, as "a path ends where its corner cap cuts it" pins. The surface-point sentence names the last corner of a path within the cap.
- **Finding 3, the count.** The record says 530 dropped lines (66,066 lines less 65,536), as the case's constant and `unit-3.log` do.
- **Finding 4, "once per mesh".** Architecture §6.13 and §8.13 and Backlog §6's reaches row add the exception: once per mesh in an editor view, and at each `viewport.screenshot` capture.
- **Finding 5, the other half of the rule.** "NavigationDebugDraw: a mesh whose edges pass the list's cap still draws its links" now also imports a second large mesh (`Other.navmesh`, through `asset.import`) and points the scene's `Navigation` at it. The same log then warns once more, naming the second mesh, holds its handle in `LoggedMesh`, and stays quiet on the next frame. It is an addition to a new case, so it has no proof on main's code.

Runs of the fixes (2026-12-06, logs in `bin/Reviews/P11/scratch/p11s-nav/`):
- Debug build of every project: 0 warnings (`build-debug-5.log`).
- unit, Debug, filtered as before (the navigation cases, `EditorHostViewports*`, `DocExamples*`): 149 passed, the second mesh's one warning in the log (`unit-4.log`).
- `GenerateDocs.py --check --config Debug` (23 references, `gendocs-check-2.log`), `Format.py --check` (`format-check-3.log`), and `Lint.py` on the whole tree as the last check (0 findings, `lint-2.log`): passed.
- No GPU run: the fixes change a header comment, documents and a unit case, and none reaches FeatureTest or a GPU case.

## Before phase 11 forks

- [ ] Items 1 to 7 landed on main, each reviewed with its findings fixed, in the landing order.
- [ ] The Skerries session told, through the product owner: the corrections (`bin/Reviews/P11/relay-corrections-2026-12-02.md`), then what landed.
