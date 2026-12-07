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

## Before phase 11 forks

- [ ] Items 1 to 7 landed on main, each reviewed with its findings fixed, in the landing order.
- [ ] The Skerries session told, through the product owner: the corrections (`bin/Reviews/P11/relay-corrections-2026-12-02.md`), then what landed.
