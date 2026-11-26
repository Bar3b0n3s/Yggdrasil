# 0067 — Phase 9's setup: phase 8's follow-ups from the Skerries game

- **Status:** accepted. The product owner chose "a fix batch, then phase 9" on 2026-11-26, after the Skerries session checked engine 0.9.0 in the game and updated its briefs.
- **Date:** 2026-11-26.
- **Decided by:** the product owner (the batch and its order); the lead (the items and their designs).
- **Base:** main `5736aba1`, engine 0.9.0, phase 8's gated tree.
- **Authority:** `Docs/Decisions/0060-skerries-engine-program.md` (the program; this is phase 9's setup, as decision 3 was phase 8's); `Docs/Decisions/0051-gates-in-proportion.md` (changes straight to main run their targeted checks); `Docs/Decisions/0023-verification-without-duplicate-work.md`.
- **The briefs:** `Projects/Skerries/Design/EngineTasks/`: S01, S02, S03, S04, S19 and S21 as updated on 2026-11-25 and 2026-11-26.

## Context

The Skerries session built phase 8's features into the game and checked each brief on engine 0.9.0. The sea, the boats and buoys, swimming, the buggy, the sky and its clock, the wind and the mesh levels all work in the game. Static roots took its world scene from 21 to 48 fps in the editor. S20 is done. The session also found:

- **S19:** the sink is fixed, but the stall is not. With the rope bridge's planks back at 25 kg, the cartographer crawls up a sagged light plank (2.8 m in 180 ticks at a requested 4.2 m/s). From the rim's terrain, it stops for good against the first plank: that plank has pivoted on its world hinge, and its edge stands 7 cm above the rim. M48 kept a light body from being a stair, and kept it a wall from static ground. The game keeps 90 kg planks.
- **S21 (new):** a prefab instance's `AddComponent` overrides are applied in name order when the instance is rebuilt. So `Buoyancy` and `MassProperties` come before the `RigidBody` they require, and are dropped with `PREFAB_STALE_OVERRIDE` (`Scene/PrefabInstantiator.cpp:1263`). The scene opens dirty with its boats sinking, and saving keeps the loss.
- **S01:** toward the horizon, the open sea shows straight stripes converging on the vanishing point, most plainly at golden hour. The look is that of the detail normals' tiling aliasing at grazing angles.
- **S03:**
  - With `FogSkybox` on, the fog covers the procedural sky with its flat colour.
  - Nights read bright, and lowering `AutoExposureMinEV` made no visible difference in a play view's `viewport.screenshot`. Whether a fresh screenshot of a play view uses the view's adapted exposure is unchecked.
- **S04:**
  - The wind's lean moves a vertex sideways by its height without lowering it, so a gale stretches grass blades by about a fifth.
  - A draw distance is set per renderer, not per model.
  - Generated levels stop early on low-poly plants.
  - Blender's glTF exporter writes a `_WIND` attribute as vertex colours too.
- **S02:** two tuning notes for the vehicles page. The engine's inertia weighs through the gears (`EngineInertia` × ratio² / radius²). A wheel rolls along its entity's −Z.
- **S16:** about 8 ms of the editor's `FrameLoop::Render` lies outside every zone. This is phase 8's follow-up list's unprofiled editor frame.
- **S13:** the buggy's standing driver slips off on a climb. This is M55's (phase 10) riding and seating.

Phase 8's own follow-ups (`bin/Reviews/P8/landing-notes.md`) include two that cost the game now:
- every automation request that names an asset by path refreshes the whole project's assets (6,000 path ops took over 20 minutes);
- the flat normal texture's decode tilts every map-less surface's normal by about 0.3°.

## Decisions

### 1. Scope

**In (this setup, straight to main before phase 9 forks):**
1. **S19's stall.**
   - A character walks up a light Dynamic body's walkable slope at its requested speed.
   - It steps onto a light body's edge within its step height, from static ground and from another body, as onto any walkable surface.
   - It still never squeezes, and still takes the light body's weight only as M48 decided.
   - The regression case is the brief's bridge at 25 kg with a tilted end plank against the rim: four crossings, each onto the far rim, with a tick bound near a clean walk.
2. **S21.** A rebuild applies an instance's `AddComponent` overrides so each one's requirements are met:
   - requirements first, in a deterministic order;
   - an override is dropped only when its requirement is missing after all of them;
   - the open's result says the scene changed because of a drop.

   The regression case is the brief's: `RigidBody`, `Buoyancy` and `MassProperties` added in one update keep through a save and a reopen.
3. **S01's far sea.** The water's detail normals fade or filter with distance and grazing angle, so the far sea carries no tiling pattern. A gpu case measures the pattern's energy toward the horizon.
4. **S03's fog under a Sky.** With a `Sky`, the fog's colour can take the sky's horizon radiance, so `FogSkybox` no longer paints the sky one flat colour. The opt-in or the default is decided by the builder from the code and recorded; scenes without a Sky are byte-identical.
5. **S03's screenshot exposure.** Check that `viewport.screenshot` of a play view (and `editor.screenshot`) uses the view's adapted auto exposure. If it does not, fix it, with a case that fails first; if it does, record the check and the night look's real cause in the look page.
6. **S04's lean along an arc.** The wind's bend keeps each vertex's distance from the plant's base (a rotation about the base, bounded), so a gale bends blades instead of stretching them. It stays bit-identical across the camera's, the shadow's and the selection's pipelines (ADR 0064 decision 3G), and a calm wind still renders the same bytes as no wind. `Golden: Wind` is re-baselined with the reason.
7. **The flat normal decode.**
   - A surface without a normal map shades with the exact (0, 0, 1) tangent-space normal, in `Scene.slang` and `Terrain.slang` and wherever else the flat texture is decoded.
   - Every golden that changes is re-baselined in one recorded change, after each is reviewed by eye.
   - It lands last in this setup, on the merged tree of the others.
8. **Asset references by path.** An automation request that names assets by path refreshes the project's assets at most once (or only when a referenced path is unknown), not once per reference. A test counts the refreshes; the generated forest case (6,000 path ops) is the measure.
9. **The documents.**
   - The vehicles page gains S02's two notes.
   - The look page gains S04's Blender export note and S03's fog-and-sky recipe.
   - Backlog §6 records the generated levels' early stop on low-poly meshes.

**Into phase 9 (an amendment of ADR 0060 decision 4's M49 row):** S04's draw distance per model. Either an import setting beside the levels that every renderer of the model takes, or a `RenderDistance` that covers its subtree, as `Static` does. M49's scatter needs per-model distances for its instances anyway.

**Out (follow-ups, Backlog rows):**
- the editor's unprofiled render time (S16, phase 8's list);
- `Scaffold.py` baking first and being safe to stop;
- the CrashHandler test's race;
- the GPU test suite's pipeline cache;
- the cheaper state hash;
- NVRHI's failed texture creation outside Debug.

They stay on phase 8's follow-up list and in `Docs/Backlog.md`.

### 2. Structure

| Builder | Items | Files (expected) | GPU |
|---|---|---|---|
| `p9s-s19` | 1 | `Physics/CharacterController.{h,cpp}`, `Physics/Private/CharacterContactRecorder.{h,cpp}`, M48's tests, §9.6, the characters page | no |
| `p9s-s21` | 2 | `Scene/PrefabInstantiator.cpp`, the prefab methods' results, prefab tests | no |
| `p9s-assets` | 8, 9 | `EditorCore/Automation` asset reference resolution, its tests; the vehicles, look and Backlog documents | no |
| `p9s-sky` | 4, 5 | the fog under a Sky (`Renderer`, `Common/Fog.slang`, the Sky's extraction), the screenshot path; their goldens | yes |
| `p9s-render` | 3, 6, then 7 | `Water.slang`, `Common/Wind.slang`, the flat normal's decode; their goldens | yes |

- **Worktrees and review.** Each builder works in its own worktree on `setup/p9s-<name>` from main, and each change gets one independent review before the lead lands it on main.
- **Landing order:** `p9s-s21`, `p9s-assets`, `p9s-s19`, `p9s-sky`, then `p9s-render` last. The last builder rebases item 7 onto the merged tree and re-baselines its goldens there.

### 3. Determinism, hashes and goldens

- **Item 1** changes the character's update on light bodies. FeatureTest's `CharacterMoves.replay` (the 25 kg bridge) may move: re-record it with the reason. Every other committed hash must hold, and the demos' replays are unaffected (none has a light Dynamic body under a character).
- **Item 2** changes no hash (rebuilds happen at load).
- **Items 3 to 7** are presentation only: no state hash moves. Goldens change by item:
  - item 3: `Water`, `WaterUnderwater` and `WaterWaterline`, if the far sea is in them;
  - item 4: the sky's goldens with fog;
  - item 6: `Wind`;
  - item 7: every golden with a map-less lit surface.

  Each change is reviewed by eye and recorded with its reason (golden-images skill).

### 4. Process and gates

- **Checks.** Each change runs the targeted checks its change touches (ADR 0051), with the unfiltered Debug unit suite sharded where it reaches shared code, filtered gpu, golden and automation runs, `Scaffold.py` and `--check` when FeatureTest changes, Lint, Format and `GenerateDocs --check`.
- **The gate.** No `PreCommit.py`. Main is not pushed until phase 9's gate passes on a tree that holds this setup.
- **The version.** It stays 0.9.0; phase 9's last lander bumps it.

## The p9s-assets record

Items 8 and 9, on `setup/p9s-assets` from main `998121a2`.

### Item 8: asset references by path

- **Why each refresh happens.** §7.3's implicit refresh (`EditorAssetManager::Refresh`: it waits for every pending import, lists all of `Assets/` and compares each file's size and time, reads and hashes the changed ones, writes the `.meta` files of new sources, imports what was never imported and reimports what changed) guarantees that a file written outside the editor since the last refresh is found, registered and current before a call uses it. Its callers, all through `Utils::RefreshAssets`:
  - every project-path asset reference (`Utils::ResolveAssetReference`): an asset param through `ResolveAssetParam`, and an `AssetRef` value in params through `AutomationServer::ResolveAssetReference` (convention 13), which an `edit.batch`'s ops reach through `MethodRegistry::InvokeNested`; so one refresh per reference, 500 for a batch of 500 ops that each name a mesh;
  - the refreshes before a call reads `Assets/` or writes into it: `asset.list`, `asset.import`, `asset.create`, `graph.create`, `prefab.create`, `prefab.apply`, `prefab.revert`, `scene.open`, `terrain.importHeightmap`, `play.start`, `input.record`'s start and a test run's preflight;
  - the refresh after `EditorMethodContext::WriteReplay` writes a replay without its `.meta`.

  `project.refreshAssets`, the exporter and `project.validate` call `Refresh` themselves and are unchanged.
- **The rule** (Backlog §3's F5B, ADR 0041 decision 5, whose Release prototype skipped 330 of 629 refreshes with no byte changed). `EditorContext::RefreshProjectAssets`, which `Utils::RefreshAssets` now calls, rescans at its first call in an asset refresh scope, then again only after the asset manager's writer wrote, moved or removed a file (the editor's own writes and the manager's `.meta` writes, which the editor's write observer sees) or a project opened or closed. `AutomationServer::EnterInvocation` and `LeaveInvocation` open and close the scope around every handler call and every `Poll` of a pending operation. So:
  - every invocation sees every file written before it, as before;
  - a request that names N assets by path, an `edit.batch`'s ops included, rescans `Assets/` once;
  - an op after a write still sees the write's `.meta` and imports, as before (the refreshes `asset.create` and the other writing methods make before they write are the ones the scope saves, when nothing was written since);
  - outside a scope (an editor action, a direct caller) every call rescans, as before.

  `EditorAssetManager::GetRefreshCount` counts the scans. The other rules ADR 0067 allowed were not taken: refreshing only when a path is unknown would miss a known file another program changed since the last refresh (a script rewritten outside the editor before `script.check` names it), and the ADR 0041 prototype of that rule changed 131 files of FeatureTest.
- **Cases** (`Tests/Source/EditorCore/Automation/AssetMethodsTests.cpp`):
  - "AssetMethods: a request naming many assets by path refreshes the project's assets once": one `entity.create` naming four materials, one 16-op batch (eight `prefab.instantiate` by path and eight `entity.create`, each naming a material), each one scan; the next request one more; two refreshes outside a request, two scans.
  - "AssetMethods: a path to a file just written resolves in a request that already refreshed the assets": a material written to disk without its `.meta` after a request's refresh; then one batch that names a known material first and the new file after it (its one scan registers it, with its `.meta`), then `asset.create`s a material and names it in its last op (the write makes that op scan again: two scans in all).
  - "AssetMethods: an unknown path fails NotFound in a request that already refreshed the assets": a batch whose second op names a misspelt path after the first op's scan fails NotFound at `/ops/1/params/components/MeshRenderer/Materials/0` with `failedOp` 1 and the known material as its suggestion, changes nothing and scans once; an `asset.info` of a missing path is NotFound with the suggestion.
- **Failing first.** Each case run alone in Debug against three mutations, the source restored after each (`bin/Reviews/P9/scratch/p9s-assets/failing_first.py`):
  - without the scope (`EnterInvocation` opening none: every reference rescans, as before the change), all three fail on their counts: the four-material `entity.create` scanned 4 times, the 16-op batch 16, the written-file batch 4 and the unknown-path batch 2;
  - with a scope that keeps its scan across invocations (`Begin` and `End` not clearing it), the first case fails (the next request and the batch scan none) and the written-file case fails: the material written to disk after the last scan is NotFound;
  - with writes not observed (the write observer not clearing the scan), the written-file case fails: its batch scans once, so the op after `asset.create` would not see the write's imports.

  The unknown-path case's NotFound, `failedOp`, pointer and suggestion hold under every mutation: it guards what the change must keep.
- **The measure** (`bin/Reviews/P9/scratch/p9s-assets/measure_path_ops.py`, the Release editor with `--renderer none` on a copy of FeatureTest, 1,196 files under `Assets/`, every asset imported first; the machine was shared with the other builders' builds and tests, so a refresh took 0.9 to 2.2 s):
  - before: one `edit.batch` of 500 of the forest's tree ops (Perf.py's `forest_ops`) naming `LodTree.gltf#mesh:0:Tree` by path took 468.7 s, the same ops by handle 0.22 s, one `project.refreshAssets` 0.89 s;
  - after: the 500 ops by path took 2.47 s (one refresh, 1.94 s at the time, and 0.31 s by handle), and the whole generated forest, 6,005 ops by path in 13 batches of at most 500 (M46's case of more than 20 minutes), 33.7 s.

  Perf.py's forest names its meshes by path again (its workaround, `Capture.asset_handle`, is gone) and `test_perf.py` checks that.
- **The documents.** Architecture §7.3 states the rule; the game-building skill's batches line says what paths cost and to build big scenes in batches; `EditorAssetManager::Refresh`'s and `Utils::RefreshAssets`'s comments name it. No method description or skill advised naming assets by handle for speed (only Perf.py's comment did). Backlog §3's F5B is closed.

### Item 9: the documents

- **The vehicles page** (`skills/luau-gameplay/vehicles`): "The wheels" says that a wheel rolls along its entity's -Z, which the engine takes for its forward (`MakePhysicsVehicleWheelFrame`), so the wheel nodes face the chassis's -Z, with S02's model built nose along +Z under a chassis turned half round; "Tuning against the numbers" gains "Pulling away": the engine's inertia weighs `EngineInertia × ratio² / Radius²` on the road, with the buggy's numbers (0.5 × 30.4² / 0.4², about 2,900 kg against its 650 kg; 0.1 weighs about 580 kg), beside the ride-height sum.
- **The look page** (`skills/game-building/look`): the Sky recipe gains "Fog": under a Sky, `AmbientTint` 1 and `FogSkybox` off, as the game found them, for today's engine (`p9s-sky` may change the fog under a Sky; the lead reconciles at landing). The Wind line gains S04's Blender export note (`export_attributes=True` with `export_vertex_color="NONE"` and `export_all_vertex_colors=False`, or the exporter also writes a `FLOAT_COLOR` attribute such as `_WIND` as `COLOR_0` and `COLOR_1`, which the glTF importer reads as a tint), and the levels-of-detail line says that the simplifier never collapses a UV seam or a sharp edge.
- **Backlog §6** records the generated levels' early stop on low-poly meshes (borders locked at every split vertex, levels above 90 % dropped), with S04's pine.

### Runs

All on the final tree, after the review's fixes:
- builds: Release Editor (before the change, for the measure, and after it), Debug Tests and Debug Editor, 0 warnings;
- the three new cases, Debug: passed (49 assertions); the failing-first runs above;
- the unfiltered Debug unit suite, sharded (`--parallel 4 --timeout 14400`): 5,626 cases passed in 37 shards (the `DocExamples` cases among them), 48 skipped, all child-process targets;
- automation, Release, `--require-gpu`, filtered to `test_asset`, `test_batch`, `test_meta`, `test_provenance`, `test_perf`, `test_replay` and `test_play`: 80 passed;
- the engine bake (`Editor --headless --renderer vulkan --bake-engine-assets`, exit 0), then `Scaffold.py --check`: the scaffolds reproduce FeatureTest byte for byte, so the rule moves no `.meta` write and no seeded id (the risk Backlog §3 named for F5B);
- `Lint.py` (0 findings), `Format.py --check` and `GenerateDocs.py --check --config Debug` (23 references): passed.

Every file the change touches, for phase 9's other builders:
- `EditorContext.{h,cpp}`: three functions, two members, a write-observer line, one line each in `OpenProjectAssets` and `CloseProject`;
- `AutomationServer.{h,cpp}`: `EnterInvocation`, `LeaveInvocation` and the class comment;
- `AssetMethodSupport.{h,cpp}`: `RefreshAssets` and its comments;
- `EditorAssetManager.{h,cpp}`: `GetRefreshCount` (the `.cpp`'s lines after `:615` move down by one, and seven after `Refresh`);
- `AssetMethodsTests.cpp`: three cases and two helpers;
- `Scripts/Perf.py`: `forest_cost` and `forest_ops` changed and `Capture.asset_handle` removed, so the lines after `:704` move up by 7 and the phase 9 ledger's `Perf.py:742` is `:735`;
- `Tests/Automation/test_perf.py`: the forest case's FakeEditor and mesh set;
- Architecture §7.3's registry paragraph;
- the game-building `SKILL.md`'s Batches line;
- the look page: the Sky recipe's Fog line (which `p9s-sky` may change), the levels-of-detail line and the Wind line;
- the vehicles page: "The wheels" and "Pulling away";
- `Docs/Backlog.md` §3 (F5B) and §6;
- this record.

## Before phase 9 forks

- [ ] Items 1 to 9 landed on main, each reviewed and its findings fixed.
- [ ] ADR 0060 decision 4's M49 row amended for the per-model draw distance.
- [ ] The Skerries session told through the product owner what landed, with the bridge's planks back at 25 kg and the boats' physics back on the prefab instances as its checks.
