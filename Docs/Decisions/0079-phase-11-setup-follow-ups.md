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

## Before phase 11 forks

- [ ] Items 1 to 7 landed on main, each reviewed with its findings fixed, in the landing order.
- [ ] The Skerries session told, through the product owner: the corrections (`bin/Reviews/P11/relay-corrections-2026-12-02.md`), then what landed.
