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

## The p11s-validate record

Item 2, on `setup/p11s-validate` from main `54d71f8a`.

### What the code did

`ProjectValidator` checked every scene alone. `CheckDanglingReferences` and `CheckSceneScripts` looked an `EntityRef` value up in the checked scene only, and `ENTITY_DANGLING_REFERENCE` is fixable in the addressed scene, so `project.validate {fix: true}` with an island addressed cleared the references to world entities that a placement keeps (Scene/SubScenes.h). `CheckCameras` and `CheckAudio` read the island alone, though a placement demotes its own primary camera and listener.

### The rule

- **The worlds, read at each validation.** `FindIslandWorlds` maps each island's path to the worlds whose `SubScene` anchors name it, from the scenes as the validation reads them:
  - every open scene's in-memory state: the addressed one, the other tabs, and a scene never saved, named by its tab (`NameOpenScene`);
  - then every other scene file under `Assets/` whose parsed document's `SubScene`s name a scene asset (`FindSubSceneAssets`). Such a file is loaded as a Repair-mode scratch copy, the copy's own anchors deciding, as the checks read the file.
  - Both scopes read every world, so an unreadable file is never missed (the review's fixes below); the scene scope reads nothing for a scene never saved, which no anchor can name.
  - A scene naming itself is not its own world (`SUBSCENE_NESTED`'s case), and a handle that is not a scene asset names no island.
  - Nothing is kept between validations, so `project.validate` and the editor's Diagnostics panel always read the files and tabs as they are. The map lives in the validation's `Collection`, and the fix reads the addressed scene's worlds from it.
- **What a world gives.** Its entity ids, the ids of its entities that hold a `Water`, whether `FindPrimaryCamera` finds a camera, and whether `SelectAudioListener` finds a listener (a primary `AudioListener`, or the primary camera, §10.2): what a placed island renders through, is heard from and floats on. An unreadable file and a prefab are worlds too, of which nothing is known, and which neither meet nor lack what the island needs (the review's fixes and the recheck's R1 below): from R1 on, "every world" in this section reads "every known world, at least one".
- **References.** An `EntityRef` value the island does not hold (a component field, or a script field override, a prefab member's included) resolves against its worlds:
  - **held by every world:** not reported;
  - **held by none:** `ENTITY_DANGLING_REFERENCE` as before, its message naming the worlds, fixable in the addressed scene;
  - **held by some, not all:** `ENTITY_DANGLING_REFERENCE`, naming the worlds that hold the entity and those that lack it, and never fixable. Clearing the reference would break it in the world that holds the entity. Its hint: point it at an entity every naming world holds, or stop naming the island from the others.
  - Decision 1 says the reference "is resolved against each world that names it". The builder reads that as every world, as the camera rule does, so a reference that dangles where one world places the island is still reported, while the fix leaves any reference a world holds. The fix's own walk (`FixOpenScene`) skips a value that a naming world holds too, so a world reference sharing a map key's subject with a selected diagnostic is never cleared.
- **Camera and listener, each on its own.** `SCENE_NO_PRIMARY_CAMERA` is left out when every naming world has a primary camera, and `AUDIO_NO_LISTENER` when every naming world has a listener. A world with an `AudioListener` but no camera leaves the island's camera report and drops its listener report.
- **An island that no world names** is checked as a scene on its own, as before.

### The cases

In `Tests/Source/EditorCore/Project/ProjectValidatorSubSceneTests.cpp`:
- "ProjectValidator: an island's reference to an entity of a world that names it is not dangling, and the fix leaves it". The world is a file with a Viewer. The island's Follower names the Viewer by a `ValidatorTarget` and by a script field; its Stray names an id of neither scene.
  - With the scene scope and with the project scope, only the Stray's reference is reported.
  - The project scope's fix clears the Stray's alone, and both of the Follower's keep the Viewer.
  - The world saved again without its Viewer: the next validation reports both of the Follower's, fixable, naming the world.
- "ProjectValidator: an island's reference that another world naming it lacks is reported, and the fix leaves it". Two world files name the island, and only one holds the Viewer.
  - The Follower's reference is reported, naming the other world, not fixable, and the fix leaves it.
  - The other world saved naming another scene: nothing is reported.
  - An open scene never saved whose anchor names the island, without the Viewer, brings the unfixable report back.
- "ProjectValidator: an island whose worlds have a primary camera and a listener reports neither code". The island has a spatial `AudioSource` and no camera. The worlds are a file with a Viewer holding both, and an open tab, never written to disk, with a primary camera.
  - Neither code is reported, with either scope.
  - The tab's Viewer trading its camera for an `AudioListener` brings back `SCENE_NO_PRIMARY_CAMERA` alone; without the listener too, both.
- The kept case, "ProjectValidator: a scene that no world names reports SCENE_NO_PRIMARY_CAMERA and AUDIO_NO_LISTENER". The world file has a camera and a listener, but its anchor names another scene. The island reports both codes, and its reference to the world's Viewer dangles, with either scope.
- **Without the fix,** the first three fail and the kept case passes, each run alone (1 test case each). Logs in `bin/Reviews/P11/scratch/p11s-validate/`: `unit-without-fix-case1.log` to `case4.log`, and `unit-baseline-without-fix.log` (3 of 4 failed).
- **`Tests/Automation/test_sub_scenes.py`,** `test_project_validate_reads_an_island_with_the_world_that_names_it`. The world (open in a tab, with a primary camera) names the island. The island's Lookout names the world's Boat by a script field, its Stray names no entity, and its Speaker plays a spatial source.
  - `project.validate` reports only the Stray's reference on the island, and the fix clears it alone.
  - The world's anchor destroyed and saved: the next call reports `SCENE_NO_PRIMARY_CAMERA`, `AUDIO_NO_LISTENER` and the Lookout's reference.

### Documents

- Architecture §13.7, after the sub-scene codes.
- `ProjectValidator.h`'s `Validate`.
- The three codes' documentation (`ValidatorCodeInfos`), regenerated into `Docs/Reference/Validation.md`.
- game-debugging's `validation-codes` page, and game-building's islands section (`prefabs-and-levels`).
- `Docs/Backlog.md` §6 gains the cost: each validation, the scene scope's included, parses every scene file that no tab holds, and loads each world of a checked island once more.

### Runs

2026-12-02, logs in `bin/Reviews/P11/scratch/p11s-validate/`:
- **Builds:** Debug Tests and the Debug editor, the Release editor and the Release Runtime, with 0 warnings (`build-debug-tests-5.log`, `build-release-editor-4.log`, `build-release-runtime-1.log`).
- **The proof without the fix:** above. With the fix, the four cases and the file's three `SUBSCENE_*` cases: 7 passed (`unit-with-fix-final-subscenes.log`).
- **unit, Debug, `ProjectValidator*` and `Validation*`:** 94 passed, first on the fix's first build (`unit-with-fix-validator.log`), then on the final build (`unit-final-validator.log`).
- **unit, Debug, unfiltered and sharded** (`--parallel 4 --timeout 14400`, `unit-debug-sharded.log`): 35 of 37 shards passed.
  - Two shards stopped at a case's time limit, every shard taking about 2.5 times its expected time on the loaded machine: 'Validation: each fixture reports exactly its expected codes' (600 s; its kept cost is 194 s), and 'Bindings: 10,000 seeded play-session calls reject invalid inputs before physics' (120 s; kept cost 27.8 s), a scripting fuzz case this change does not reach.
  - Both shards' 170 cases, listed from `Lib/shards.py`'s plan (`shard_cases.py`), ran again: 173 passed (the wildcards that stand for commas match 3 more). The fixture case took 226.6 s and the fuzz case 43.1 s (`unit-rerun-shards-18-35.log` and `.xml`). The worlds' search adds no measurable cost there.
- **automation (Release editor), `test_sub_scenes` and `test_validate`** (the `-k` patterns match 13 tests: the audio, input, physics, sky and terrain validate cases among them):
  - The first run failed two tests (`automation-1.log`). The new case called `entity.destroy` with `entity` for `entities`. The pruned export's case found no Release Runtime, which this worktree had not built.
  - After the case's fix and `Build.py --config Release --project Runtime`, `test_sub_scenes` passed 7 of 7 (`automation-2.log`).
  - On a Release editor built from main's `ProjectValidator.cpp`, the new case fails, 1 of 1 (`automation-nofix.log`): the island reports `SCENE_NO_PRIMARY_CAMERA`, `AUDIO_NO_LISTENER` and the Lookout's reference.
  - Rebuilt with the fix, the filter passed 13 of 13 (`automation-3.log`), and again on the final build (`automation-4.log`).
- **`GenerateDocs.py --config Debug`:** `Docs/Reference/Validation.md` regenerated, then `--check`: 23 verified (`gendocs-check-1.log`).
- **`Format.py --check`:** passed (`format-check-3.log`).
- **`Lint.py` on the whole tree, last:** 0 findings (`lint-3.log`).
- **The commit-review pass:** 6 findings, all fixed.
  1. The test-local struct and alias sat outside an unnamed namespace (CodeStyle §14).
  2. `std::less<>` was used without `<functional>`.
  3. No case read an open scene never saved as a world, or a world that stops naming the island. The partial case now does both.
  4. game-building's islands section did not say how validation reads an island.
  5. Two cases repeated the setup of another scene; it is now `WriteOtherScene`.
  6. Two lines of the Python case were wider than 120 columns.

### The review's fixes

The lead's review of `6f63d22a` (`bin/Reviews/P11/p11s-validate-review.md`: 0 blocker, 0 major, 5 minor, 1 nit; every departure accepted, "each" read as "every" among them), fixed in one checkpoint with the lead's decisions and three of its follow-ups.

1. **(minor) An unreadable world.** A file never makes an island read as unnamed.
   - `FindIslandWorlds` reads the text of every scene and prefab file that no tab holds, in both scopes. A file whose bytes cannot be read is a world of every scene. One whose text names a `SubScene` and does not parse is a world of each scene whose handle its text holds (16 hex digits, either case, `FindHandlesInText`). A scene file whose document names scenes and does not load is a world of those. Each is an Unreadable world: nothing of it is known.
   - **The rule** (the lead's decision 1): while any file is unreadable, no island's unresolved reference is fixable. It is still reported, and its message names the unreadable files. A world of the island that is not known keeps its references unfixable too. It neither meets nor lacks what the island needs, an entity, a camera, a listener or a water: a need is met when at least one world that names the island is known and every known world meets it (the recheck's R1, below).
   - **The file is reported in its own right** as `ASSET_IMPORT_FAILED` (`ReportUnreadableWorlds`): by the project scope, unless `CheckSceneFile` or the import diagnostics report it already, and by the scene scope when the addressed scene is an island.
   - **The case:** "ProjectValidator: an island's reference to a world that cannot be read is reported and the fix leaves it". Broken.scene names a `SubScene` and does not parse. The island's Stray, which no world holds, is reported unfixable, naming Broken.scene, which is reported once, with either scope. World, the island's one world, broken too: the Follower's reference to its Viewer is reported unfixable, naming World, and `fix: true` leaves both references. World is a registered asset, so the editor's import of the changed file logs the parse error, declared with `Test::ExpectLog`.
2. **(minor) The scopes.** "ProjectValidator: an island read from its file or from another tab is validated against its worlds". The island is saved, then replaced in its tab by an empty scene: the project scope reads it from its file. It is then opened again in a tab of its own while the empty scene stays addressed. Both times only the Stray's reference is reported, not fixable. The Python case validates first with the world active and the island another tab, asserting the Stray's report is not fixable there, then fixes with the island active.
3. **(minor) The fix walk's guard.** `ValidatorCrew` (`Tests/Source/Support/ValidatorTestTypes.{h,cpp}`) holds crews of references by name. In the first case, its "Deck" names the missing id and World's Viewer, two references under one subject. `fix: true` with the project scope makes it `[null, Viewer]`.
   - With the guard disabled (`(worlds.empty() && IsWorldEntity(worlds, id))`, which keeps the function referenced, since removing it outright fails the build on C4505), the case fails, 1 of 1, run alone: the list becomes `[null, null]` (`unit-r2-noguard-case1.log`).
4. **(minor) A camera or listener only some worlds lack.** On an island, `SCENE_NO_PRIMARY_CAMERA` and `AUDIO_NO_LISTENER` name the worlds that lack one (`DescribeLackingWorlds`) and are never fixable. Their hints say to give those worlds one, since a placement demotes the island's own. The camera case's island gains EditCam, a camera that is not Primary: once Harbour lacks a camera, the report names Harbour and is not fixable, and `fix: true` leaves EditCam as it is. Without the listener too, `AUDIO_NO_LISTENER` names Harbour.
5. **(minor) The cost.**
   - A file whose text holds no `"SubScene"`, the component key the serializer always writes, is skipped before it is parsed.
   - The island's handle is not used as a second filter in the scene scope. Every world has to be parsed and loaded to know whether one is unreadable, and the decision 1 rule covers every island; a handle filter would hide an unreadable world from the scene scope.
   - Each world is kept once (`IslandWorldMap`: the worlds, and per island the indices of its worlds), whatever the number of islands it names. The map lives in a `Scope`, so the checks' pointers into it survive the collection's moves.
   - No measurement was added. "Validation: each fixture reports exactly its expected codes", which validates every validation fixture project, took 170.5 s in the final run, against its kept cost of 194 s (`unit-r2-final.xml`). The Backlog row says what a validation reads.
6. **(nit) The include order.** `ProbeValidation.h` comes before `RenderAnnotations.h` and `RenderExtraction.h`.

**The follow-ups:**
- **(1) `PHYSICS_BUOYANCY_INVALID`.** `FindWaterIssues` takes `isOutsideWater`, how a `Buoyancy.Water` the scene does not hold resolves. For an island, the Water follows the references' rule: it is valid when at least one world that names the island is known and every known one holds it as a `Water`, a world that is not known neither holding nor lacking it (the recheck's R1; this checkpoint had counted such a world as lacking it). Otherwise the report names the worlds that lack it. It is never fixable.
  - "ProjectValidator: an island's Buoyancy whose Water is a water of every known world that names it is valid" (named "…of every world…" until R1): the Boat floats on World's Sea. Harbour, which has no Sea, brings the report back, naming it. Harbour broken, a world that is not known, takes it away again, World being the one known world, and is reported as `ASSET_IMPORT_FAILED`.
  - "WaterValidation: a Buoyancy whose Water lies outside the scene floats where the caller resolves it to a water" checks the parameter itself.
- **(2) Prefab assets that hold an anchor.** Such a prefab is a world of the island it names that is not known: it neither meets nor lacks what the island needs (the recheck's R1; this checkpoint had kept the island's camera and listener reports). The island's references that no known world holds are never fixable, and its camera and listener follow its known worlds.
  - "ProjectValidator: an island that a prefab's anchor names keeps its unresolved references unfixable": the Follower's reference to World's Viewer resolves; the Stray's is reported unfixable, naming the prefab. From R1 on, the island's Speaker reports neither viewer code, World having a camera and a listener, and Ferry.prefab broken is reported once.
  - Documented in Architecture §13.7 and `prefabs-and-levels.md`.
- **(4) `ListSceneFiles`** now sorts its files by path, as its comment says, through the new `ListAssetFiles`.
- **(3)** A world's reference to an island's derived id is named in Backlog §2's cross-island row.

**Documents:** Architecture §13.7, `ProjectValidator.h`, the codes' documentation of `SCENE_NO_PRIMARY_CAMERA` and `ENTITY_DANGLING_REFERENCE` (regenerated into `Docs/Reference/Validation.md`), game-debugging's rows for those two and `PHYSICS_BUOYANCY_INVALID`, game-building's islands section, and the Backlog's cost row and §2 cross-island row.

**Runs of the fixes** (2026-12-06, logs in `bin/Reviews/P11/scratch/p11s-validate/`, the `r2-` logs):
- **Builds:** Debug Tests and the Debug editor, and the Release editor, with 0 warnings (`build-r2-debug-tests-5.log`, `build-r2-release-editor-1.log`; the last Debug build only renamed two test constants).
- **unit, Debug, `ProjectValidator*`, `Validation*` and `Water*`:** 126 passed (`unit-r2-final.log`). The island, `SUBSCENE_*` and `WaterValidation` cases passed 15 of 15 again after the constants' rename (`unit-r2-islands-final.log`).
- **The guard's proof:** above (`unit-r2-noguard-case1.log`, 1 of 1 failed), with the guard restored and rebuilt after it (`build-r2-debug-tests-3.log`).
- **automation (Release editor), `test_sub_scenes` and `test_validate`:** 13 of 13 passed, `test_project_validate_reads_an_island_with_the_world_that_names_it` among them (`automation-r2-1.log`); it ran once the GPU lock was free, after the fixes' commit.
- **The validation fixtures** did not change, so their generator's `--check` did not run.
- **`GenerateDocs.py --config Debug`:** `Docs/Reference/Validation.md` regenerated (`gendocs-r2-1.log`), then `--check` on the final build: 23 verified (`gendocs-r2-check.log`).
- **`Format.py`:** it re-aligned the comments of `IslandWorld`'s new members; then `--check` passed (`format-r2-3.log`).
- **`Lint.py` on the whole tree:** the first run found the two new tests' `constexpr` locals named in camelCase (`lint-r2-1.log`). They became the file's `IslandBrokenPath` and `IslandPrefabPath`, and the last run, last of all checks, found nothing (`lint-r2-2.log`).

### The recheck's fixes

The lead's recheck of `75d5a539` (`bin/Reviews/P11/p11s-validate-review.md`, "Recheck": findings 1 to 6 and follow-ups 1 to 4 fixed, two new minor findings), fixed in one checkpoint with the lead's decision on R1.

1. **R1 (minor) One rule for everything an island needs.** A world that is not known counted as lacking in the camera, listener and Water checks, but as neither holding nor lacking in the reference check. An island that both a scene and a prefab name could never validate clean: without a camera of its own, `SCENE_NO_PRIMARY_CAMERA` named the prefab; with one, the world reported `SUBSCENE_SETTINGS_IGNORED`. And `Buoyancy.Water` had two answers.
   - **The rule** (the lead's decision): a need is met when at least one world that names the island is known and every known world meets it. A world that is not known neither meets nor lacks it: it only keeps the fix off, and an unreadable one is reported as `ASSET_IMPORT_FAILED`.
   - **The code:** `FindLackingWorlds` holds the rule. It returns the known worlds that do not meet the need, or every world when none is known, so an island that only prefabs or unreadable files name keeps its reports, as does every scene that no anchor names while a file's bytes cannot be read. `CheckCameras`, `CheckAudio` and `CheckWater` (its `isWorldWater` and the worlds its message names) use it, and `ResolveEntityReference` decides Resolved through it, with the same results as before.
   - **The tests:** the prefab case's island gains the Speaker and reports neither viewer code, with either scope, while World has a camera and a listener. The buoyancy case's last step, Harbour broken, reports no Water finding, with either scope, and Harbour's `ASSET_IMPORT_FAILED` once.
   - **Without the fix** (`75d5a539`'s `ProjectValidator.cpp` with the new tests), each case run alone: the prefab case fails, 1 of 1, at its four viewer-code checks (`unit-r3-nofix-prefab-case.log`), and the buoyancy case fails, 1 of 1, at its last step's two Water checks (`unit-r3-nofix-buoyancy-case.log`).
   - **The texts:** Architecture §13.7, `ProjectValidator.h`'s `Validate`, the code documentation of `SCENE_NO_PRIMARY_CAMERA`, `ENTITY_DANGLING_REFERENCE` and `AUDIO_NO_LISTENER` (regenerated into `Docs/Reference/Validation.md`), the comments of `IslandWorld`, `ResolveEntityReference`, `CheckCameras`, `CheckAudio` and `CheckWater`, game-debugging's four rows, game-building's islands section, and this record's rule section, decision-1 paragraph and follow-ups (1) and (2).
2. **R2 (minor) The other unreadable kinds.** "ProjectValidator: an island's reference to a world that cannot be read is reported and the fix leaves it" gains two steps after its fix:
   - **A world that does not load.** World is written as a document that parses, names the island and does not load: its `"Version"` is one above the current format (`SaveNewerIslandWorld`). The Stray's and the Follower's references are reported unfixable, naming World, with either scope. Broken.scene still names another scene there, so the step fails if the load failure loses its islands.
   - **Bytes that cannot be read.** World is restored, and Broken.scene is given the byte 0xFF (`CorruptIslandFile`: `ReadText`'s Validation error). The Stray is reported unfixable, naming Broken.scene, and Broken.scene's `ASSET_IMPORT_FAILED` appears once, with either scope. Lone, a scene that no anchor names, open in a tab of its own, then reports its Drifter's reference and `SCENE_NO_PRIMARY_CAMERA`, both unfixable and naming Broken.scene: a file whose bytes cannot be read is a world of every scene.
   - **A prefab that does not parse.** In the prefab case, Ferry.prefab given broken JSON is reported once as `ASSET_IMPORT_FAILED`, with either scope, and the Stray stays unfixable, naming it, `fix: true` with the project scope leaving it.
   - They cover code that `75d5a539` landed, so no proof without a fix applies to them.

**Runs of the recheck's fixes** (2026-12-07, logs in `bin/Reviews/P11/scratch/p11s-validate/`, the `r3-` logs):
- **Builds:** Debug Tests and the Debug editor, and the Release editor, with 0 warnings, on the final tree (`build-r3-final-*.log`; a comment of `FindLackingWorlds` was reworded after the first builds, `build-r3-debug-tests-1.log` and `build-r3-release-editor-1.log`).
- **unit, Debug, `ProjectValidator*`, `Validation*` and `Water*`:** 126 passed (`unit-r3-final.log`; "Validation: each fixture reports exactly its expected codes" took 117.5 s, `unit-r3-final.xml`). On the final build, the island, `SUBSCENE_*` and `WaterValidation` cases and the `DocExamples` cases, which read the two edited skill pages, passed 22 of 22 (`unit-r3-docs-islands.log`).
- **R1 without the fix:** above, with the fixed validator restored and rebuilt after it (`build-r3-debug-tests-2.log`).
- **automation (Release editor), `test_sub_scenes` and `test_validate`:** 13 of 13 passed on the final Release editor, `test_project_validate_reads_an_island_with_the_world_that_names_it` among them (`automation-r3-1.log`); it ran once the GPU lock was free, after the fixes' commit.
- **`GenerateDocs.py --config Debug`:** `Docs/Reference/Validation.md` regenerated (`gendocs-r3-1.log`), then `--check` on the final build: 23 verified (`gendocs-r3-check.log`).
- **`Format.py --check`:** passed (`format-r3-2.log`).
- **`Lint.py` on the whole tree, last of the code checks:** 0 findings (`lint-r3-1.log`).

## The p11s-tools record

Items 5, 6 and 7, built on `setup/p11s-tools` from main `54d71f8a`. Logs and probes in `bin/Reviews/P11/scratch/p11s-tools/`.

### Item 5: the export's Runtime

- **The stamp's form.** `Build.py` writes `bin/<OutputDir>/Runtime/BuildId.txt` after every build that builds the Runtime (`stage_runtime_build_id`, the first file staged beside it, before the notices): one line, the Runtime's build id as `FormatBuildId` writes it (`0.11.0+3f2a9c1d4e5b.dirty`, §14.1). Its version is `EngineVersionString`, which `Build.py` reads from `Engine/Source/Engine/Core/BuildId.h` with the stamp, before the build (`runtime_build_id`), so the version and the commit are one tree's and a header without the version fails the configuration before anything builds (exit code 3, naming the file); its commit and dirty flag are the build stamp the build compiled into `BuildId.cpp`. The existing build-id text was chosen over a new format: `ParseBuildId` reads it, its version is its first part, and it compares whole with the editor's `GetBuildId()`. It is never packaged. A step that fails before this build's file is written (the build itself, or the file's write), after the build wrote the Runtime executable, removes the earlier build's file (`finish_runtime_outputs`, `discard_runtime_build_id`), so a relinked Runtime is never taken with an earlier build's id; a failed build that left the executable alone keeps it, and a step that failed after the file was written keeps this build's.
- **The check.** `LocateBinaries` (step 1, so nothing is cooked first) reads it after the notices file (`CheckRuntimeBuild`, `Exporter.cpp`):
  - a file that holds no build id (or is not UTF-8 text, which the message then does not quote), or one whose version is not the editor's `EngineVersionString`, is `InvalidState`, located at the file, its message naming both builds and the older side's rebuild: `python Scripts/Build.py --config <Config> --project Runtime` when the Runtime is older or holds no id, and a rebuild of the editor from the Runtime's tree (`python Scripts/Build.py --config <editor's configuration> --project Editor`) and a restart when the editor is older, where the Runtime's command would only stamp the Runtime at its own version again;
  - another build id of the same version (another commit, or one side built from a dirty tree and the other clean) exports, with a warning in the result naming both builds and the command. The version is what the check guards: it is the phase's, moving only at a phase's landing, while formats can still change under it on a branch, which the smoke test shows. Two builds from dirty trees of one commit carry one build id (§14.1) and export without the warning, an accepted limit (`Docs/Backlog.md` §6);
  - trailing white space is ignored, so a CRLF line reads as its id.
- **An older `bin/` without the file is refused,** as a missing build output: `NotFound` naming the command, which `IsMissingBuildOutput` recognizes, so `Editor --export` and `Export.py` exit with 3, as for a missing notices file. **Departure (form):** decision 1 item 5 names `InvalidState` for both refusals; a missing file takes the missing-output code its siblings take, so the scripts' "build output missing" exit covers it. Refused rather than warned, because a Runtime without the file has no known version: S04's 0.9.0 Runtime, built before the file existed, is exactly that Runtime, and a warning would have let it ship. The fix is the one `Build.py` command that also writes the notices.
- **The suites.** Every `Build.py` build that builds the Runtime writes the file, so the export suite, the games suite and `Export.py` keep working on a tree `Build.py` built; a `bin/` that predates this change needs one build of the Runtime per configuration (CI's build stage makes it). `CI.py` builds the editor and the Runtime of a configuration in one run, at one stamp, so its exports warn about nothing. A developer's tree whose Release editor and Runtime were built at different commits exports with the warning, and `test_native.py`'s export, which asserts no warning, then fails until both are built from one tree.
- **Tests.**
  - `ExporterTests.cpp`: "Exporter: a Runtime built by another engine version is refused, naming the build command" (another version's id, a file holding no id and one that is not UTF-8: `InvalidState` at the file, not a missing output, still in Validate, nothing written; the message names both versions), "Exporter: a Runtime without its build id is NotFound naming the build command" and "Exporter: a Runtime of another build of this engine version exports with a warning naming both builds" (this build's id with LF or CRLF warns nothing).
  - `Support/ExportBinaryRoot` writes this build's id by default (`ExportBinaryRootOptions::BuildId`, `nullopt` leaves it out), so every exporting test's fake `bin/` is as `Build.py` leaves it.
  - `test_build_script.py`: "test_the_build_id_is_written_next_to_the_runtime_before_anything_else_is_staged" (clean, dirty and commit-less stamps, an unchanged file not rewritten, a later staging failure leaving this build's id), "test_a_failed_build_that_wrote_the_runtime_removes_its_build_id" and "test_the_engine_version_comes_from_the_build_id_header_and_a_header_without_it_fails_the_step"; the two existing `stage_runtime_outputs` calls pass a stamp.
- **Documents.** Architecture §2.3 (`Build.py`'s row) and §14.2 step 4, `AGENTS.md`'s Build row, `Exporter.h` (step 4, `IsMissingBuildOutput`), `Build.py`'s and `Export.py`'s docstrings, build-and-test's build line and game-debugging's `InvalidState` row.

### Item 6: the bridge's launch wait

- **The bound follows the call.** `Launcher.lock_wait_bound(progress)`: a call that carries a progress token waits up to `PROGRESS_LOCK_WAIT_SECONDS`, `locks.DEFAULT_WAIT_SECONDS` (3 h, the scripts' `--lock-timeout` default); one without keeps `LOCK_WAIT_SECONDS` (25 min, ADR 0036 friction F14). The bound covers both of a launch's waits, the gate's and the GPU lock's, as the scripts' timeout covers every lock. The queue place needed no new mechanism: the wait already holds one place (`locks.queued`) for all its tries, now for the longer bound.
- **Reading the token.** The server reads it from the request's `_meta` (`carries_progress_token(context.meta)`) and hands it down (`Bridge.call_tool(..., progress)`). A probe (`probe/stdio_server.py`, `stdio_client.py`) showed that the SDK's stdio transport carries `progressToken` in both protocol eras, and that its in-process transport of the 2026-07-28 era (`DirectDispatcher`) delivers progress to the callback with no token in `_meta` (`probe/meta_probe.py`). The bridge runs only over stdio, so an in-process modern-era call counting as one without a token affects only tests: the new in-process cases that need a token speak the handshake era, and a stdio case covers both eras.
- **The result.** A launch that gives up reports `waitBoundSeconds` beside `waitedSeconds`, and, for a call without a token, its hint says that a call with one waits up to the longer bound.
- **How it was confirmed that progress keeps a call alive.**
  - Skerries' S20, "Checked on engine 0.9.0 (2026-11-25)": a full `test_run` (25 min) and the whole-expedition recording (41 min) each returned through the bridge in one call. A Claude Code call that hears nothing ends at 30 min (ADR 0036 friction F14; `CLIENT_IDLE_TIMEOUT_SECONDS` in `test_progress.py`), and the bridge sends progress only against a request's token (`send_progress` through the SDK's request-scoped `report_progress`; "test_a_call_without_a_progress_token_gets_no_progress_and_still_answers"). So that 41-minute call carried a token, and its notifications every 30 s kept Claude Code waiting past 30 min.
  - The heartbeat is the call's, not the tool's (`run_with_progress` starts it for every tool call), so `editor_launch`'s wait sends the same notifications, with the lock's holder in them (§13.8 "Progress").
- **Tests** (`Tools/MCP/tests/test_progress.py`):
  - the defaults: 25 min without a token, the scripts' 3 h with one;
  - "test_a_request_carries_a_progress_token_when_its_meta_names_one";
  - "test_a_launch_waits_longer_with_a_progress_token_than_without_one": under a held GPU lock, the call without a token gives up at the short bound, its hint naming the longer one; the call with a token waits the longer bound, its progress naming it;
  - "test_a_launch_with_a_progress_token_keeps_its_place_in_the_queue_past_the_short_bound": past the short bound, the launch is still the queue's first waiter, ahead of a run that queued after it, and takes the lock before that run;
  - "test_a_launch_through_stdio_carries_its_progress_token_in_both_protocol_eras": a bridge process over stdio waits with the 3 h bound in both eras;
  - the existing cases set both bounds where they set one, and `test_bridge.py`'s two launch stand-ins take `progress`.
- **Documents.** Architecture §2.3 (the bridge's wait) and §13.8 ("Launch or attach", "Progress"), `launcher.py`'s and `server.py`'s module comments and `editor_launch`'s tool description, game-building's launch notes, build-and-test's lock notes and game-debugging's `LockUnavailable` row.

### Item 7: the documents

- **(a) `ImporterVersion`.** The reference schema's description (`ReferenceGenerator.cpp`, `AssetMeta.schema.json`), `AssetMetadata.h`'s comment and a sentence in Architecture §6.4 say what the code does: the version is written when the `.meta` is created (`EditorAssetManager`'s new metas) or rewritten for another importer by `project.validate`'s fix (`RewriteImporter`); nothing else rewrites it, and imports and the cache key use the registered importer's version. Dated notes ("amended 2026-12-02, ADR 0079") correct ADR 0060's M53 row, ADR 0072's `project.upgrade` bullet and ADR 0077's red-check bullet (FeatureTest's metas moved because `Scaffold.py` imports afresh, its two kept `Golden/` metas still at version 1).
- **(b) `UvRect`.** Its description (`UiRegistration.cpp`, reaching `Engine.d.luau` and the references) and luau-gameplay's UI section say that a script reads and writes it as a `Color`, whose `r`, `g`, `b` and `a` are x, y, width and height.

### Review and runs

- **The review** (one pass, `review.md`): 6 findings, all fixed: a `BuildId.txt` that is not UTF-8 failed as `Validation` and would have been quoted (now `InvalidState`, unquoted, with a case); a failed build that relinked the Runtime kept the earlier build's id (now removed, with a case); six Python lines past 120 columns, `server.py`'s import order, the exporter's wording ("the build id file") and this record's wording on the in-process cases.
- **Runs** (logs in the scratch folder): `Build.py --config Debug` and `--config Release` (29 projects each, 0 warnings, each writing `BuildId.txt` `0.11.0+54d71f8a5d42.dirty`); the filtered Debug unit cases `Export*`, `TestingExport*`, `ReferenceGenerator*`, `DocExamples*` and `BuildId*` (98 of 98, the three new Exporter cases among them); the unfiltered Debug unit suite, `--parallel 4` (5,991 of 5,991, 48 child-target skips; a first run under the machine's load lost three shards to per-case time limits in `BatchRunner`, `ReferenceGenerator` and `Bindings` cases and passed whole when run again); `test_build_script.py` (33 of 33) and `Tools/MCP/tests`' `test_progress` (16), `test_bridge` (44), `test_launcher`, `test_tool_list`, `test_schemas`, `test_transcript` and `test_run_py` (81 in all) in the bridge's environment; `GenerateDocs.py --config Debug` (7 references updated) and `--check` (23 verified); `Lint.py` (0 findings), `Format.py --check`. The automation filter waited in the GPU queue at `463fcc34`; it was cancelled before the review's fixes and run on them (below).

### The review's fixes

The lead's review of `463fcc34` (`bin/Reviews/P11/p11s-tools-review.md`: 5 minor findings, 5 nits), fixed in one pass with the lead's decisions:

1. **(minor) A staging failure left the earlier build's id beside a relinked Runtime.** `finish_runtime_outputs` removes it whenever the step failed before this build's id was written: a failed build, or the id's own write. "test_a_step_that_fails_before_its_build_id_is_written_removes_the_earlier_one" fails without the fix (its write-failure subtest; `regression-finish-without-fix.log`) and passes with it.
2. **(minor) `test_export.py`'s Dist case** reads the state of `bin/`: no Dist Runtime or no `BuildId.txt` expects `NotFound` naming the build command, another version's id expects `InvalidState` naming the file and a `Build.py` command, and a current Dist Runtime exports as before.
3. **(minor) `test_native.py`** keeps "no warnings" for every warning but the build id's, of which it expects exactly one when the Runtime's `BuildId.txt` differs from the editor's `session.info` `build`, and none otherwise.
4. **(minor) What warns.** Architecture §14.2, this record and `Exporter.cpp` say it: another commit, or one side dirty and the other clean; two dirty builds of one commit read alike, an accepted limit with a `Docs/Backlog.md` §6 row. The version is what the check guards because it is the phase's, while formats can change under it on a branch.
5. **(minor) The refusal names the older side.** A Runtime older than the editor (or a file without an id) names the Runtime's command; a Runtime newer than the editor names the editor's (`--config <editor's configuration> --project Editor`) and a restart. `IsNewerVersion` compares the three numbers as ParseBuildId accepts them. The refusal case checks both directions (`0.0.1` and `99.0.0`).
6. **(nit) The version is read with the stamp, before the build** (`runtime_build_id`): a header without it fails the configuration before anything builds (`BuildSetupError`, exit code 3).
7. **(nit)** game-debugging's "An export is refused" bullet names both refusals.
8. **(nit)** luau-gameplay: every four-component vector field (`Vec4`) is a `Color`; a rotation stays a `Quat`.
9. **(nit)** `test_build_script.py`'s direct runs are logged (`test-build-script-3.log`, 34 of 34).
10. **(nit)** `Build.py --config Debug,Release,Dist --jobs 12` (`build-r2.log`): 29, 29 and 26 projects, 0 warnings, each Runtime stamped `0.11.0+463fcc34512e.dirty` (the Dist symbols archived after the id).

The runs on the fixes, in the order of the review's request (`r2`/`-2`/`-3` logs in the scratch folder): the filtered Debug unit cases `Export*`, `TestingExport*`, `ReferenceGenerator*`, `DocExamples*` and `BuildId*` (98 of 98, `unit-filtered-2.log`); `test_build_script.py` (34 of 34); `GenerateDocs.py --check` (23 verified) and `Format.py --check`; `Lint.py` on the whole tree, last (0 findings, `lint-3.log`). `Tools/MCP` is not touched by the fixes. The automation filter (`test_build_script`, `test_progress`, `test_bridge`, `test_export`, `test_native`, `test_testing_export` through `Test.py --suite automation --require-gpu`, `automation-2.log`) ran on these builds and this tree (`7e46cc65`): 150 of 150 passed, none skipped, the Dist case taking its current-build branch and the native export's build-id rule among them.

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

- [x] Items 1 to 7 landed on main, each reviewed with its findings fixed, in the landing order:
  - `p11s-validate` (`2bccc74f`), item 2;
  - `p11s-tools` (`bf7888ca`), items 5 to 7;
  - `p11s-nav` (`387510b6`), item 1;
  - `p11s-stats` (`2eceb788`), items 3 and 4, last on the merged tree.
- [x] The Skerries session told, through the product owner: the corrections (`bin/Reviews/P11/relay-corrections-2026-12-02.md`), then what landed (`bin/Reviews/P11/relay-setup.md`), both given to the product owner on 2026-12-07.
