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

## The p11s-stats record

Items 3 and 4, on `setup/p11s-stats` from main `54d71f8a`.

### Item 3, a texture view's GPU time

**What the code did.** A render publishes its CPU rows, then the GPU samples of the render the frames in flight before it (`GraphicsSpecification::FramesInFlight`, 2 by default), and `PublishGpu` matched those samples only to the latest CPU frame's rows. A texture view's `TextureView<k>` row is recorded only on the renders that draw it: its interval's renders (`IsTextureViewDue`, staggered by slot), and off the interval its slot's first image and a render whose history restarted (`SceneRendererTextureViews.cpp`). Its samples arrive when the latest frame may have no such row, and the row of a later render that draws it meets the samples of a render that may not have. The row shows a GPU time only when the render the frames in flight before it drew the view too: in steady state only when its `UpdateInterval` divides the frames in flight (1 or 2 at the default), otherwise only after a render off the interval (at 2 frames in flight and interval 4, slot 2's first image at render 0 times its due render 2), so in steady state never.

**The fix.**
- `RenderPassStats` gains `LastGpuAvailable`, `LastGpuMilliseconds` and `LastGpuFrameIndex`, appended after `Triangles`.
- `RenderStatsHistory` keeps, per scope name, the last sample (the time summed over the frame's scopes of the name, and that frame) in a map keyed by name. A new available GPU frame replaces the samples of the names it timed; an unavailable frame, an older one and the same frame published again change nothing kept, and `Reset` forgets them. `PublishCpu` and `PublishGpu` give every row its name's sample (`ApplyLastGpuSample`); a row's own GPU time is that sample when it came from the published frame, which is exactly the old matching, so every existing case reads as before. The map grows only by new names (the pass list's rows and the stages' zones), so a frame allocates nothing once each name was seen.
- `stats.get`'s pass rows report `lastGpuMilliseconds` (sanitized as the other timings) and `lastGpuFrame` (exact decimal, empty while no completed frame timed the name), beside `gpuMilliseconds`, `gpuAvailable` and the view's `gpuFrame`.
- The frame's GPU sum stays this frame's own: `AddRenderStatistics` (`Application.GetStats`' `GpuMilliseconds`) still sums the `GpuAvailable` rows' `GpuMilliseconds`, and the cases check it.
- **Accepted limits** (`Docs/Backlog.md` §6, M52's texture views): the sample is the row's, so the slot's; after another camera takes slot k, `TextureView<k>` shows the earlier camera's time, tagged with its frame, until the new camera's render is timed; and a render that skips the view lists no row for it (unchanged since M52: `skippedTextureViews` counts it).

**The cases.**
- "RenderStatsHistory: a pass recorded every fourth frame keeps the GPU time of the last frame that recorded it" (`RenderStatsTests.cpp`): 13 frames, a `TextureView0` row every fourth, the GPU samples two frames late (with a stage's zone and two scopes of the row's name, which sum); at each later frame that records the row, its own GPU time unavailable, its last sample the frame an interval before with that frame's time, and the readout's `GpuMilliseconds` the frame's own `Forward` time; an unavailable collection keeps the sample, an older frame cannot replace it, and `Reset` forgets it.
- "TextureViews: a texture view at an interval of 4 keeps the GPU time of the last frame that rendered it in its row" (`TextureViewsTests.cpp`, gpu): the island's view with a Simple texture view at interval 4, 13 renders, each submission retired before the next; every render that draws the view has its row, whose own GPU time is available exactly when the timed render drew it too, whose last sample is the last timed render that drew it, a measured time above 0, and the readout's GPU sum is the timed rows'. With two frames in flight, renders 4, 8 and 12 read their time from the last sample alone.
- "StatsGet: renderer summaries preserve exact frame identifiers and hide unavailable samples" and the `stats.get` JSON case (`StatsMethodsTests.cpp`) gain the two fields: a row's last sample and its frame (the view's GPU frame for a timed row, an older one for a texture view's), kept when the view's GPU frame is unavailable, and a NaN sanitized to 0.
- `test_stats` (decision 1 item 3; no file of that name exists, so the case joins `test_camera_targets.py`, whose editor and scene it shares): "a texture view at an interval of 4 reports the GPU time of the last frame that rendered it": a rendering editor's game view (`--headless-game-view`) with the map camera at `UpdateInterval` 4: a frame that renders the map has a `TextureView0` row whose `lastGpuFrame` is an earlier frame and whose `lastGpuMilliseconds` is above 0, its own `gpuMilliseconds` 0 unless `gpuAvailable`, and every timed row's last sample its own.

### Item 4, `Application.GetStats`' memory

- **The fields** (`ScriptPerformanceStats`, after M52's members; the `PerformanceStats` alias and the table): `ProcessHeapAvailable` (boolean), `ProcessHeapBytes` (stats.get's `processHeapCommittedBytes`, the name the triage proposed, beside `ScriptHeapBytes`) and `Voices` (stats.get's `voices`).
- **Read as `stats.get` reads them, in every host.** `PlaySession`'s `GetPerformanceStats`, which every host's readout goes through, reads `ProcessHeap::GetCommittedBytes()` (`StatsGet`'s call) and its audio engine's `GetStats().LiveVoices` (`GetHostStatistics`' read in both hosts). The session's engine is the host's: the editor's play sessions, test runs included, take `editor.GetEngine().GetAudioEngine()`, the context `EditorMethodContext::GetAudioEngine` reads; the Runtime's session and automation server take its context's engine. A session without one (Simulate, a scratch session) reports 0 voices, as stats.get reads 0 without an engine. The heap reading is one `HeapSummary` per call, under the process heap's lock, as `stats.get` pays. "Playing voices" are the engine's live voices, those a source or a one-shot started and nothing has stopped or finished, a paused one included, which is what stats.get's `voices` counts; the descriptions say so.
- **Telemetry.** Neither reaches the state hash: the readout is never hashed, and a fixed-step gameplay callback cannot read it (ADR 0043 decision 4).
- **File placement (departure, files).** Decision 2 expected `App/Application.cpp`; the readout is filled in `Session/PlaySession.cpp` (`GetPerformanceStats`), where the session's counters and the script heap are read for every host, and named in `Scripting/Bindings/Application.cpp`. `App/` is untouched.
- **Dist.** `ProcessHeap` is `Platform/`'s (its Windows backend is compiled in every configuration, `Engine/premake5.lua`'s platform filters), and the Dist Runtime had never linked it: `stats.get` was its only caller, and Dist has no automation. Main's Dist map (`bin/Dist-windows-x86_64/Runtime/Runtime.map` of `D:\Engine`, 2026-12-02 05:51) holds no `ProcessHeapWindows` object and no `HeapSummary` import; this branch's Dist build links `Engine:ProcessHeapWindows.obj` (its code inlined by the link-time code generation) with kernel32's `HeapSummary` and `GetProcessHeap` imports (`dist-map-processheap.log`), and `CheckRuntimeMap.py --config Dist` passes (no forbidden family, the harness present). Linux and macOS keep their `Unsupported` backend: the readout reports `ProcessHeapAvailable` false and 0 there.
- **The case.** "PlaySession: Application.GetStats reports the process heap and the audio engine's voices as stats.get reads them" (`SessionStatisticsTests.cpp`): a session with a deviceless audio engine and two looping `PlayOnStart` sources reads 2 voices, the engine's `LiveVoices`, then 1 after one source stops; the heap available and above 0 exactly when `ProcessHeap` measures it (on Windows, always); a session without an engine reads 0 voices.
- **FeatureTest coverage, every mode.**
  - `GameServices` ("the performance readout reports the session's counters ..."): `ProcessHeapAvailable` a boolean, true on Windows (`Application.GetPlatform()`), and `ProcessHeapBytes` above 0 when available, else 0.
  - `Audio` ("a source with PlayOnStart plays from the first tick ..."): while `Intro` plays, `Voices` at least 1.
  - Both suites run in Editor, Release and Dist (`FeatureTest.eproj`'s `Modes`); no exact value is checked. The AddressSanitizer build measures a positive process heap too (the existing "StatsGet: reports the committed bytes of the C runtime's heap where the platform measures them" checks it there), so the expectation holds in the hardening stage's asan-feature step, which this setup does not run.
- **The coverage gates.** The fields add no gate entry in any mode: gate 2 counts `ScriptApiRegistry` members (functions, methods, properties, operators and constructors), and an alias's fields are none of them; `Application.GetStats` is one function, covered in every mode already. Gate 7 reads the alias's and the function's descriptions, both non-empty. So the export suite's per-mode gates and the merge are unchanged, and what proves the fields in Release and Dist is the two suites' expectations in those modes.
- **How a builder proves them without the export suite.** Phase 10's milestones either ran the export suite in Release and Dist (M56) or left the exported modes to the batch gate, naming what the exported runs might lack (M58). This record runs the two suites in each exported mode directly: testing exports of a copy of FeatureTest (`Export.py --testing`, its `Library/` kept, as the export suite copies it) in Release and Dist, each package run `--headless --feature-test --filter GameServices/` and `--filter Audio/` (`--expect-no-gpu-errors` in Release), under the session's GPU hold.

### Runs

2026-12-02, logs in `bin/Reviews/P11/scratch/p11s-stats/`:
- **Builds.** Debug, all 29 projects (`build-debug-1.log`), Release `Editor` and `Runtime` (`build-release-editor-1.log`, `build-release-runtime-1.log`) and Dist, 26 projects (`build-dist-1.log`): 0 warnings each; again on the final tree, after the review's comment fix (`build-debug-2.log`, `build-release-editor-2.log`, `build-release-runtime-2.log`, `build-dist-2.log`): 0 warnings each.
- **Unit, Debug, filtered** (`unit-1.log`, `unit-1.xml`): `RenderStats*`, `RenderRecordingContext*`, `StatsGet*`, `SessionStatistics*`, `PlaySession: Application.GetStats*`, `PlaySession: the performance readout*`, `Application*`, `DocExamples*`, `ReferenceGenerator*`, `StatsPanel*`, `StatsOverlay*`, `ScriptApiRegistry*`: 100 passed, the two new unit cases among them.
- **Unit, Debug, unfiltered** (`--parallel 4 --timeout 14400`; `unit-full-1.log`, `unit-full-1.xml`): 35 of 37 shards passed. Shards 5 and 7 each stopped at a case past the 120 s per-case limit while three other builders built beside them (the shards ran at about three times their measured time): "BatchRunner: a $ref into a result over the offload threshold reads the full result" (measured 51 s) and "ObserveMethods: docs.get reaches every section of the generated script API reference by its heading text" (measured 33 s). The 183 cases those shards left unpassed ran again: 182 by name, 388 cases with the names' wildcard overlaps, all passed (`unit-full-1-rerun2.log`, the docs.get case in 69 s), and the BatchRunner case alone passed (`unit-batchrunner-1.log`, 108.5 s with the process; a first rerun of all 183 stopped at it again under the same load, `unit-full-1-rerun.log`). Neither case reads what this change touches beyond the longer `ScriptAPI.md`.
- **References.** `GenerateDocs.py --config Debug` updated 3 of 23 (`Docs/Reference/Methods.json`, `ScriptAPI.md`, `Resources/Scripting/Engine.d.luau`; `gendocs-1.log`); `stats.get` is no MCP tool, so `Tools/MCP/catalog.json` is unchanged.
- **Dist's map.** `CheckRuntimeMap.py --config Dist` passed (`runtime-map-dist-1.log`); the heap reading's symbols in `dist-map-processheap.log`.
- **One hold of the GPU lock** (`gpu_session.py`, `gpu-session-r1.log`; it took the lock after waiting 7,808 s behind the Skerries session's editor):
  - the engine cache's bake with the Release editor (`gpu-bake-r1.log`);
  - `Scaffold.py` (`gpu-scaffold-r1.log`), then `Scaffold.py --check`: the scaffolds reproduce FeatureTest byte for byte outside `Library/` (`gpu-check-r1.log`); the scaffold moved only the two suites' scripts and their `Provenance.json` hashes, no replay;
  - gpu, Debug, `RenderStats*`, `RenderRecordingContext*`, `TextureViews*` and `Renderer: logs the 1080p*`: 18 of 18 at Vulkan 1.4 and 18 of 18 at 1.3, the new case among them (`gpu-gpu-r1.log`);
  - automation, the Release editor, `--require-gpu`, `test_camera_targets`, `test_renderer_ii`, `test_runtime_render_stats` and `test_stats_ssr_area`: 16 passed, the new case among them (`gpu-automation-r1.log`, `Automation-Release.xml`);
  - the exported modes (`gpu-export-r1.log`): `Export.py --testing` of a copy of FeatureTest in Release and in Dist, each exported; each package run with `--filter GameServices/` (4 of 4 cases passed, mode Release, then Dist) and `--filter Audio/` (9 of 9, Release, then Dist);
  - feature, Debug: 591 cases passed, the six editor-mode gates evaluated and green, the project unchanged (`gpu-feature-r1.log`, `Feature-Debug.json`);
  - the regression proof (`gpu-nofix-r1.log`): with main's `RenderStats.cpp` (the header keeping the new members) in the Debug Tests build, "RenderStatsHistory: a pass recorded every fourth frame ..." run alone failed (1 of 1; its rows had no last sample), and the gpu case run alone failed at Vulkan 1.4 and at 1.3 (1 of 1 each); then the fix restored, byte-identical, and Tests rebuilt.
- **Last:** `GenerateDocs.py --config Debug --check` (23 verified, `gendocs-check-1.log`), `Format.py --check` (`format-check-1.log`), and `Lint.py` on the whole tree (0 findings, `lint-1.log`). An early lint (`lint-0.log`) found one Python line at 121 columns, the review's finding 2.

### The review

One commit-review pass of the diff against `Docs/ReviewChecklist.md` (§0 to §13): 2 findings, both fixed.
1. **(nit)** `RenderStats.h`'s comment on `RenderPassStats`' new members named the GPU frame "the frame the frames in flight before the latest": it now says the render as many renders before the latest as there are frames in flight.
2. **(nit, style)** `test_camera_targets.py:44`, `scene_ops`' docstring, at 121 columns (Lint `python-line-length`): rewrapped.

Out of scope, not findings: the editor's Stats panel shows a pass's `GpuMilliseconds` only, so a texture view at an interval above 2 usually reads Unavailable there; the ADR asks for `stats.get`, and the panel's line is a `Docs/Backlog.md` §6 row (the review's finding 1, below). The Runtime's overlay has no pass rows: it shows the frame's GPU sum, which by decision 1 item 3 adds no last sample, so nothing is missing there.

### The review's fixes

The lead's review of `f633d2f5` (`bin/Reviews/P11/p11s-stats-review.md`): changes requested, 0 blocker, 0 major, 2 minor, 2 nit; the four departures accepted. Every finding is fixed in one checkpoint:
1. **(minor) The Stats panel's row.** `Docs/Backlog.md` §6's texture-view row now says that the editor's Stats panel shows a pass's `gpuMilliseconds` only, so a texture view's row usually reads Unavailable there at an interval above 2, and that showing its `lastGpuMilliseconds` is a later editor change, no milestone. The review sentence above is corrected: the Runtime's overlay has no pass rows and shows the frame's GPU sum, which takes no last sample, so nothing is missing there.
2. **(minor) The same frame published again.** "RenderStatsHistory: a pass recorded every fourth frame keeps the GPU time of the last frame that recorded it" now publishes a newer frame twice, its row timed in two scopes of 0.5 ms: the row's last sample and its own GPU time read 1.0 ms of frame 112, not 2.0. With `PublishGpu`'s `isNewFrame` guard removed, the case run alone fails, 1 of 1, both checks reading 2 (`r2-unit-noguard.log`, after `r2-build-noguard.log`).
3. **(nit) `RenderStats.h`'s comment** on the new members is re-wrapped to the paragraph's width.
4. **(nit) The cadence said too absolutely.** A slot also renders off its interval (its first image, a restarted history), and the interval is staggered by slot, so a render on the interval meets a timed render of the view when the render the frames in flight before it drew the view off the interval (at 2 frames in flight and interval 4, slot 2's first image at render 0 times its due render 2). `RenderStats.h`, game-debugging's step 9 ("usually ... true only when the render two before drew it too") and "What the code did" above now say so.

Runs of the fixes (2026-12-06, `review_fix_runs.py`, logs `r2-*` in `bin/Reviews/P11/scratch/p11s-stats/`): the proof above; the guard restored, byte-identical to `f633d2f5`; the Debug build, 29 projects, 0 warnings (`r2-build-debug.log`); unit, Debug, `RenderStats*` and `DocExamples*`: 15 passed, the extended case among them (`r2-unit.log`, `r2-unit.xml`); `GenerateDocs.py --config Debug --check`, 23 verified; `Format.py --check`; and `Lint.py` on the whole tree last, 0 findings (`r2-lint.log`). The fixes change a test, a header comment and documents, so no gpu, automation, feature or export run is repeated, and the Release and Dist binaries stand (the header change is a comment).

### Files another builder or phase 11 may also touch

`Engine/Source/Engine/Session/PlaySession.cpp` (one block in `GetPerformanceStats`), `Engine/Source/Engine/Renderer/RenderStats.{h,cpp}`, `Engine/Source/Engine/Automation/Methods/StatsMethods.{h,cpp}`, `Engine/Source/Engine/Scripting/ScriptPerformanceStats.h` and `Bindings/Application.cpp` (appended members), FeatureTest's `Scaffold/GameServices.jsonl` and `Scaffold/Audio.jsonl` with their generated suites and `Automation/Provenance.json` (the two suites' new hashes), the references (`Docs/Reference/Methods.json`, `ScriptAPI.md`, `Resources/Scripting/Engine.d.luau`), Architecture §11.5's `Application` row and §13.7's `stats.get` paragraph, `Docs/Backlog.md` §6 (M52's list), game-debugging's `SKILL.md` and luau-gameplay's `game-services.md`.

## Before phase 11 forks

- [ ] Items 1 to 7 landed on main, each reviewed with its findings fixed, in the landing order.
- [ ] The Skerries session told, through the product owner: the corrections (`bin/Reviews/P11/relay-corrections-2026-12-02.md`), then what landed.
