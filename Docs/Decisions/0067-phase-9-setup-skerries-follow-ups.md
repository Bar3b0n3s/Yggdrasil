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

## The p9s-render record

Items 3, 6 and 7 of decision 1, on `setup/p9s-render` from main `998121a2` (logs in `bin/Reviews/P9/scratch/p9s-render/`).

### Item 3: the far sea's tiling

- **The cause.** The water's two detail layers sample one periodic normal map (the built-in `WaterNormal`'s 128 texels over `DetailScale`, 4 m by default; the second layer turned about 37 degrees and 1.7 times larger) through the 16x anisotropic sampler. Toward the horizon a pixel's footprint along its ray spans a large share of a tile, or many tiles, while it stays narrow across it. The filter then averages the map along the ray, and a periodic map's mean along a line of its lattice is the mean of that line, not of the map: neighbouring pixels along the same line take the same mean, so the far sea shows stripes that converge on the vanishing point, most plainly where the view runs along a lattice direction of the map and the low sun's reflection turns small normal changes into large brightness changes. The mips cannot remove them, since the footprint stays narrow across the ray.
- **The fix** (`Passes/Water.slang`'s `GetWaterDetailFade`, `WaterDetailFadeStart` and `WaterDetailFadeEnd`). Each layer fades out linearly toward the wave normal as the footprint's longer axis, the larger screen derivative of the water's local coordinates measured in the layer's tiles, grows from 1/16 of a tile (8 of the built-in map's texels) to 1/4 (32 texels). The footprint grows with the distance and the grazing angle alike: 2 m above the sea in a 1080p view with a 60-degree field of view, the ripples are whole to about 22 m ahead and gone by about 43 m; 10 m above it, to about 48 m and by about 97 m (the second layer, 1.7 times larger, about 1.3 times farther). A pixel whose layers are both whole computes exactly what it computed before, so the near sea is unchanged bit for bit.
- **Choices.**
  - **The fade's range.** 1/8 to 1/2 of a tile was tried first: it left faint stripes in the fade (in the case's view, the band 45 to 80 m ahead measured 0.029 and 0.015 against 0.042 and 0.035 before the fix, in an 8-bit dump of the image); 1/16 to 1/4 leaves the far band exactly the view without detail normals.
  - **No wider lobe for the faded ripples.** Widening the specular lobe by the faded layers' slope variance (the built-in map's mean square tangent-space x and y is 0.046, so alpha squared would grow by up to 0.046 at the default `DetailNormalStrength`) was tried and dropped: the split-sum's GGX masking at grazing angles halved the far sea's brightness (the case's band 120 to 200 m ahead fell from 0.43 to 0.20 in mean luminance), where the normal-mapped near sea, unmasked, reflects the bright sky. Without it the far band keeps about the brightness the filtered ripples gave it (0.45 against 0.43). The wave normal's geometric specular anti-aliasing still widens the far glints where the swell turns within a pixel, and SSR keeps tracing the far sea at the water's own roughness.
  - **The foam map** keeps its sampling: it shows only where the foam does (shores, rocks, hulls and crests), and the far sea's crests are flat past their waves' own fade.
- **The case** "Water: toward the horizon the detail normals leave no stripes, and near the camera they keep their detail" (`WaterPassTests.cpp`): a 512 x 256 view from 2 m above a calm Ocean along its Z axis under a sky-blue ambient and a low sun. The far band (60 to 400 m ahead) binned by the world x of each pixel's point on the sea gives a profile across the view, whose energy about its running mean is the stripes' (lines of constant x converge on the vanishing point; a pattern that changes along the rays averages away). On main it failed: 0.0205 against 0.0013 without detail normals (`gpu-failfirst-main.log`). With the fix the far band measures 0.0013, the view without detail normals, and the near band's detail (adjacent pixels 4 to 12 m ahead) is 0.0383 before and after.
- **Goldens.** `Water` and `WaterWaterline` re-baselined: past the middle distance their sea shows the swell without the ripples, smooth and lighter toward the horizon (the sky's reflection, no longer the filtered ripples' darker stripes), and the low sun's far glints are the swell's streaks rather than the ripples' sparkles; the nearer sea is byte-identical but for 14 scattered pixels below the fade band, through SSR or FXAA, not traced further (the differences end at the image's row 221 of 360, the shore lies below 270). `WaterUnderwater` is unchanged byte for byte.
- **Runs** (with item 6 in the same tree; logs in the scratch folder): the Debug and Release Tests builds, no warnings; the new case on main's shaders, Vulkan 1.4, failed (`gpu-failfirst-main.log`); the gpu cases `Water:*`, `Underwater:*`, `Wind:*` and `MeshLods:*` in Debug, 38 passed under Vulkan 1.4 and 38 under 1.3 (`gpu-final-2.log`); `--update-golden` for `Golden: Water`, `WaterWaterline` and `Wind`, each candidate reviewed by eye, then `Golden: Water*` and `Golden: Wind` in Release, 4 matched (`golden-compare-2.log`); the unit cases `Shaders*`, `MeshWind*`, `BuiltinTextures*`, `DocExamples*` and the `docs.get` cases, 36 passed; `Lint.py` on the changed files and `Format.py --check`, passed. Not run: `GenerateDocs.py --check` (no registry, description, method or binding changed), the unfiltered unit suite (no shared C++ changed), `Scaffold.py` (FeatureTest is unchanged) and the automation suite (no method or editor behaviour changed).

### Item 6: the lean along an arc

- **The cause.** The wind's bend moved a vertex sideways by `Bend (1 - mask) h^2` times the wind's responses (h its height above its entity's origin) and dropped it by the first-order amount for a vertex straight above the origin. A clump's blades fan outward, so a vertex beside the origin moved as if it stood above it: in the case's 20 m/s gale the tip of a 0.95 m blade fanned 30 degrees downwind ended 1.138 m from the origin and one fanned upwind 0.726 m, the brief's blades that grew by about a fifth.
- **The fix** (`Common/Wind.slang`'s `ApplyWind`, `Shared/WindConstants.h`'s `WindMaxBend`): each vertex turns about the origin by the rotation vector whose length is the angle min(`Bend` (1 - mask) h, 1 radian) times the responses, by Rodrigues' formula with sin t / t and (1 - cos t) / t^2 as Taylor series in t^2, so it keeps its distance from the origin and higher vertices turn further: a blade bends along an arc. Decision 3G's rules hold (one shared `NoContraction` function, no division, square root or transcendental function, a calm wind exactly 0, the static path the same function). ADR 0064's "Amendment of 2026-11-26: the bend along an arc" records the design, the bound and the case; Architecture §8.3's wind and the look page follow it.
- **The case** "Wind: a gale bends a blade along an arc about its plant's origin, keeping its length" (`SceneRendererLodWindTests.cpp`) failed on main's shader (`gpu-failfirst-main.log`: the upwind and downwind tips at 0.726 and 1.138 m against 0.95) and passes with the fix; the two cases that predicted the first-order lean and drop predict the rotation's.
- **`Golden: Wind`** re-baselined, reviewed by eye: the windy tree's crown keeps its round shape as it leans instead of stretching downwind, and the reeds keep their length. No other golden holds a `Wind`.
- **Runs:** item 3's, on the same tree.

### The review's fixes

The lead's review of `328b5117` and `fa197c51` (`bin/Reviews/P9/p9s-render-review.md`: 0 blocker, 1 major, 2 minor, 2 nit), fixed in one commit:

1. **The gate (major).** The runs left out the cases that drive the changed wind function through the selection mask and the shadow casters, a Release Tests build of the committed `SceneRendererLodWindTests.cpp` and a Dist build. All ran on the fixed tree (below).
2. **`Bend`'s text.** `MaterialData.cpp`'s description (and so `Material.schema.json`), `MaterialData.h`'s comment and Architecture §6's Material version 3 paragraph described the W46.4 lean in the height's square; each now describes the turn about the origin by `Bend h` radians, at most 1 radian, keeping the distance.
3. **The bound's case.** "Wind: a gale turns a tall plant by at most WindMaxBend" (`SceneRendererLodWindTests.cpp`): a 3 m stem at `Bend` 1 under the gale, the end of its lower half (1.5 m up) and its tip each turned by 1 radian within 2 degrees and at their rest distance within 2 %. With the `min` removed, and with the shader's `WindMaxBend` raised to 3, it failed (`cap-proof-a.log`, `cap-proof-b.log`: the lower half's end turned 1.51 radians). The clump case shares its helpers (`MakeGaleView`, `FarthestOfColour`, `AppendBlade`).
4. **`Wind.slang`'s `bendX`** is wrapped as `bendZ` is.
5. **Item 3's golden record** names the 14 scattered pixels' paths as SSR or FXAA, not traced further: the refraction copy is taken before any water draws.

- **Runs** on the fixed tree: the Debug build (every project) and the Release Tests and Dist builds, 0 warnings; `GenerateDocs.py --config Debug`, 1 reference updated (`Material.schema.json`), then `--check`, 23 verified; the unit cases `DocExamples*`, `ObserveMethods: docs.get*`, `MaterialData*`, `ReferenceGenerator*`, `Shaders*` and `MeshWind*`, 49 passed; the gpu cases `Selection: a selected item's mask*`, `ShadowCache: *` and `Wind:*` in Debug, 12 passed under Vulkan 1.4 and 12 under 1.3 (`gpu-review-1.log`, the selection mask's and the two wind casters' cases among them); `Lint.py` on the changed files and `Format.py --check`.

## The p9s-s21 record

Item 2 (S21), built on `setup/p9s-s21` from main `998121a2`: `bc961247`, then the fixes of its review (`bin/Reviews/P9/p9s-s21-review.md`: 1 major, 4 minor, 3 nit).

- **The order rule.** A rebuild applies an entity's `RemoveComponent` overrides first, then its `AddComponent` overrides. Each phase follows the record's order, and each override is preceded by the overrides of the same entity (the same `Path`) and kind that must go first, theirs first in turn: a removal after those that remove a component requiring it, an add after those that add a component it requires. It is one walk of the record (`OverrideApplier::OrderComponentOverrides`, `Scene/PrefabInstantiator.cpp`). The record is sorted by component name within each entity. That put `Buoyancy` and `MassProperties` before their `RigidBody`, and `ParticleEmitter` before the `ParticleLook` that requires it: bc961247 ordered the adds, and the review found the same defect in the removals (finding 1).
  - **Why requirements first, not "apply everything, then check".** Each override keeps its checks where they were, against the components present when it applies: requirements, exclusions, the unique-per-scene check and the value's validation. This is also how `entity.update` adds components (`Utils::WriteComponents`) and removes them (`Utils::RemoveComponents`). Checking after everything would need a fixed point to drop the dependents of a dropped add, and would refuse a valid override for an exclusion with a component that is dropped later.
  - **Conflicts.** Requirements are pulled ahead of the override rather than the override deferred: Kahn's order, lowest index first, would let a later override overtake an earlier one. Between overrides that conflict (two components that exclude each other, or a unique one), the record's order decides, an override pulled ahead counting at the place of the first override that needs it. So with [UiButton, UiCanvas, UiRect] on one entity, UiRect applies first, at UiButton's place, then UiButton, and UiCanvas, which excludes UiRect, is dropped.
  - **A requirement cycle** (no registered component forms one) ends, since the walk reaches each override once, and every override on it is dropped: an add finds its requirement not added, a removal its component still required. `entity.update` refuses the whole update too.
  - Field overrides apply after both and add or remove no component. So an override is dropped for a requirement only when it still holds after every override: an add's requirement is still missing (the prefab no longer has it, and no override of the instance adds it or the one that adds it was dropped itself), or a removed component is still required by one the instance keeps.
- **The open's result.** The dirty state and `rebuiltInstances` already showed a drop: the rebuild shrinks the record, so the instance changes and the scene opens dirty. The `PREFAB_STALE_OVERRIDE` in `diagnostics` named the instance root. But nothing in the instance's entry said that the change was a loss, and the field's description named only a changed prefab or a record that no longer matched. Each `ScenePrefabRebuild` now has `droppedOverrides` (uint32): how many of that instance's overrides the rebuild dropped. Each one is a `PREFAB_STALE_OVERRIDE` of `diagnostics` whose entity is the instance root. The method's and the fields' descriptions and Architecture §13.5 say so.
- **`prefab.apply {level}` (finding 2; fixed, not deferred).** `ApplyOverrides(instance, level, …)` discarded `WriteOverridesToDocument`'s report, so an override the level's prefab cannot hold was left out of it with nothing said. An example is a `Buoyancy` on a nested root whose `RigidBody` the prefab nesting it adds. The outermost root keeps recording it, so the instance keeps it. The level's `ApplyOverrides` now takes a `LoadReport&` and appends each such override as a `PREFAB_STALE_OVERRIDE`, located at the outermost root's record (`/Components/Prefab/Overrides/<i>`, found by re-basing the stored record as `RebaseOverrides` does). `prefab.apply` lists them first in its `rebuildDiagnostics`, the message prefixed "left out of '<prefab>'", and logs them. The fix is a parameter and a relocation, so it needs no new result field and no change to what is written.
- **The other paths.** Every path that applies a record goes through the one `OverrideApplier`, so one fix covers them all:
  - `scene.open`'s rebuild;
  - every prefab sync through `EditorContext::UpdatePrefabInstances`: the update commands of `prefab.apply`, `asset.import`, `asset.reimport` and `asset.setImportSettings`, and the rebuilds of the other open scenes after an undo or redo of a prefab write;
  - `prefab.revert {overrides}`'s rebuild of its own instance (`UpdateInstance` with the kept overrides; a full revert applies none);
  - the rewrite of the prefabs that nest a changed one (`UpdateNestedPrefabInstances`);
  - `prefab.apply` at a level (`WriteOverridesToDocument`), which on main wrote the level's prefab without the `Buoyancy` and `MassProperties`.

  The other paths apply no record:
  - `prefab.instantiate {components}` writes through `Utils::WriteComponents`, which already adds requirements first, and the commit then records the overrides;
  - undo and redo replay recorded entity states;
  - a play copy, the Runtime and an export load the expanded instances as saved.
- **The cases.** Each bug fix's cases failed first, with the fix's code reverted and the tests in place.
  - `bc961247`, on main's code, all six C++ cases failed (38 of 154 assertions), and so did the Python test:
    - "PrefabInstantiator: added components that require one another survive a save, a load and a rebuild" (the brief's case): Buoyancy and MassProperties were dropped, and the re-save differed from the save;
    - "PrefabInstantiator: a chain of added components that require one another applies its requirements first, whatever their names" (ChainA requires ChainB, which requires ChainC; test components);
    - "PrefabInstantiator: an added component whose requirement the prefab no longer has is dropped with a warning, and only it": 3 drops, not 1;
    - "PrefabInstantiator: added components apply in an order their record alone decides, requirements first": of the 6 orders of the boat's record, only the two with RigidBody first kept all three, and of UiButton and UiToggle the one later in the record won;
    - "PrefabInstantiator: apply at a level writes added components that require one another";
    - "SceneMethods: scene.open keeps an instance's added components that require one another and counts the overrides its rebuild drops", and `test_prefab.py`'s `test_scene_open_keeps_added_components_that_require_one_another` (the game's check, then a drop counted): on main the reopen listed `/Boat` in `rebuiltInstances`.
  - The review's fixes, on `bc961247`'s code, failed 3 cases (10 of 140 assertions), and the Python test:
    - "PrefabInstantiator: removed components that require one another stay removed through a save, a load and a rebuild" (the unlit torch): the ParticleEmitter came back. A removal that a component the prefab gained still requires is dropped;
    - "PrefabInstantiator: a record that removes components and adds one they exclude applies whatever their names" (the buggy turned scenery: RigidBody and WheeledVehicle removed, CharacterController added): the RigidBody stayed and the CharacterController was dropped;
    - "PrefabMethods: prefab.apply at a level reports each override the level's prefab cannot hold", and `test_prefab_apply_at_a_level_reports_the_overrides_its_prefab_cannot_hold`: `rebuildDiagnostics` were empty.
  - New, not regressions, so they passed on `bc961247` too:
    - "PrefabInstantiator: apply at a level reports each override the level's prefab cannot hold, at the outermost root's record" (the new parameter's own case);
    - "PrefabInstantiator: a requirement cycle among an instance's added or removed components drops every override on it" (ChainD and ChainE, test components that require each other, which a test registry can register);
    - the second Boat instance, the Dinghy, with 0 drops, in the `scene.open` counting cases.
- **The runs.**
  - `bc961247`: the Debug Tests and Release Editor builds, 0 warnings; the six cases (194 assertions) and the unfiltered Debug unit suite in 37 shards, 4 at a time (5,629 cases, 1,894 s); `test_prefab` (12 tests), `test_schemas` and `test_conformance` (12 tests) in the Release editor; Lint (0 findings), `Format.py --check` and `GenerateDocs.py --check` (`Automation.md`, `Methods.json` and `catalog.json` regenerated). All passed.
  - The review's fixes: the Debug Tests, Debug Editor, Release Editor and Dist builds (25 projects), 0 warnings. The unit cases `*Prefab*`, `SceneMethods*`, `AssetMethods*`, `EditMethods*`, `HotReload*`, `EditorContext*` and `SceneEdit*` (320 cases), and `test_prefab`, `test_schemas` and `test_conformance` (25 tests) in the Release editor, all passed. So did Lint (0 findings), `Format.py --check` and `GenerateDocs.py --check`, with `Automation.md` and `Methods.json` regenerated for `prefab.apply`'s `rebuildDiagnostics`.
  - No gpu, golden or FeatureTest run: nothing renders differently and no hash moves. The committed records hold one `RemoveComponent` (FeatureTest's `Prefabs.scene`, `Text`), which nothing requires, so every committed scene rebuilds as before.

## The p9s-s19 record

Item 1, S19's stall: builder `p9s-s19`, branch `setup/p9s-s19`.

### The reproduction, on main

- **The bridge.** The brief names the pivot of Plank01 on its world hinge, not where the hinge lies. M48's unit bridge (`RopeBridge` in `CharacterControllerTests.cpp`) therefore gains one dimension: each end plank's world hinge lies 0.45 m in from its outer end, along its top edge.
  - The rest is M48's bridge: thirteen 25 kg box planks 0.9 m long, hinged end to end along their top edges, the end planks hinged to the world, and two static rims. The character is a default one (70 kg, `Radius` 0.3, `StepHeight` 0.3) walking at 4.2 m/s and turning back at once at each rim.
  - The end plank pivots as Plank01 did. As the deck sags under the walk, its outer edge rises above the rim: from 1.8 to 7.7 cm at the crossings' ends in a run on main (the brief's 7 cm).
  - Other shapes stall the same way on main. Each spends 385 to 389 of its first crossing's 400 ticks at under half its speed, against the end plank at the left rim:
    - world hinges 0.3 m in;
    - world hinges at the ends, with the deck's ends 7 cm above the rims;
    - world hinges 0.3 m in, with the deck's ends 3 cm above the rims;
    - world hinges 0.45 m in on a shallower authored sag (the end planks at 9.3 degrees, Plank01's authored angle).

    M48's bridge and the shallower sag with the hinges at the ends do not stall.
- **On main** the character stops for good on the rim. Crossing 1 ends after its 200 ticks at x −0.084, on the left rim, against the end plank's edge, which stands about 2 cm above the rim there. Given 400 ticks, it spends 378 of them at under half speed at the rim before it gets onto the end plank. A clean walk of a crossing takes about 187 ticks.

### The cause

**M34's wall** (`CharacterContactRecorder::OnContactSolve`), met from static ground. A temporary trace in the recorder (removed), on the bridge with its world hinges 0.3 m in, shows each tick on main:
- The character's ground is the static rim.
- Its capsule meets the end plank's outer top edge with the contact normal (−0.368, 0.930), 21.6 degrees from the vertical. That is a walkable contact, which Jolt's slide answers with the velocity (3.63, 1.44), up over the edge.
- The plank is light (25 kg against 70), faces upwards and is not the character's ground, and the ground is not light. So neither M34's ground exemption nor M48's walk from light body to light body (ADR 0066 decision 4, question 8) applies.
- The wall replaces Jolt's answer with (0, 0).

The other candidates take no part:
- **The stair step** is never asked: the edge meets the capsule with a walkable normal. Its refusal of light bodies matters only for an edge above the capsule's walkable reach, about 9 cm for a 0.3 m radius.
- **M48's per-face push decision** leaves the plank's contact with its push off, since the plank is not the ground. That only zeroes the contact's constraint velocity.
- **No other contact** changes the character's velocity in the update.

**The slope's crawl.** Walking up a sagged light plank that the character stands on is clean on main in every shape tried:
- from mid-deck to the rim, 6.6 m in 99 ticks, where a clean walk takes about 95;
- M48's bridge, 187 to 193 ticks a crossing;
- M34's "a character standing on a tilted light Dynamic plank walks up along it".

So the brief's crawl on Plank02 does not come from the plank's own slope. The code gives one path to it, the same wall met while the terrain was the character's ground; this is unverified in a unit case, and the game's check after the landing confirms it or not.
- Jolt takes as the character's ground the supporting contact whose surface normal points most upwards (`CharacterVirtual::UpdateSupportingContact`).
- The rim's terrain (normal (0.141, 0.990)) points more upwards than Plank02 (0.223, 0.975) or Plank01.
- Ridgeback's terrain cuts through the end planks. By the brief's numbers, Plank01's top lies 0.7 cm under the terrain where the character stopped, and its corner stands 3.5 cm above the terrain under it.
- So in every update whose ground was the terrain under the capsule, the walkable face of the plank ahead was M34's wall, and the character moved only in the other updates.
- At the end it stood on the terrain for good, against Plank01's top rising out of it.

### The fix

**Light bodies that joints hold are not debris.**
- M34's wall and its stair refusal exist so that a character kicks light debris aside instead of climbing it (World Tree's shards, ADR 0049 fact 8).
- They made no exception for a body that joints hold, such as a bridge's plank hinged to its neighbours and the world, so at the rim they left the character nothing to do but stop.
- Both rules now keep only loose light bodies.
- **The rule as the code has it** (stated so after the review's finding 2; the lead's decision keeps it): a light body is held when any live joint, whatever its type and settings, joins it to the world or to a Static or Kinematic body, directly or through a chain of joined Dynamic bodies.
  - The walk reads only each joint's two bodies. So a light crate on a tether (a `DistanceJoint`, slack included) or a light cart on a rail (a `SliderJoint` with free travel) is held too, and is climbed within `StepHeight` rather than pushed along.
  - A light body joined only to Dynamic bodies is loose, one joined to a hub whose translation is locked included.
  - `Docs/Backlog.md` §6's light-body row records both as part of the accepted rule.

**How:**
- `Detail::IsHeldByJoints` (`PhysicsWorldJoints.cpp`, declared in `PhysicsWorldState.h`) answers whether a body is held, by the rule above. A bridge's middle plank is held through its neighbours. The walk visits each joint once per body it reaches, in creation order.
- The recorder keeps the answer per body for the update (`CharacterContactRecorder::IsHeldByJoints`). `BeginUpdate` clears it as each `CharacterController::Update` begins, since joints change only between updates. The recorder reads the world's joint records through a documented back-reference, as it reads the bodies through the no-lock interface.
- `OnContactSolve` keeps Jolt's answer for a held light body's contact. It asks last, after M48's light-ground return, so a deck's planks are not walked for the next plank's walkable face, which that return already lets through (the review's finding 3).
- `State::IsStair` counts a held light body's steep face as a stair.
- So, from any ground, Jolt's slide carries the character up a held light body's walkable faces and low edges, and the controller's stair step climbs its higher edges within `StepHeight`.

**What stays M34's and M48's**, for held light bodies too:
- the support: only the walkable surface of the light ground the character stands on pushes it (`ApplyLightBodyRule`); no other light-body contact pushes it;
- no ground velocity, so a light body never launches or carries the character;
- the weight cap (`PushGround`) and no squeeze (`FindSqueeze`);
- the walk's push, with at most `Mass` × 9.81 N.

Every rule for loose light bodies stays as it was, the walk from light body to light body included. No signature changes, and no field, method, setting or format is added.

**Why joints, and not a wider rule.** Measured by two mutations of the held test, each run against the `CharacterController:*` cases:
- **Every light body exempt** (the wall and the stair refusal gone). Five cases fail:
  - M34's walk through the shards: the Warden rises 0.210 m through the hulls and 0.184 m through the boxes, against 0.1;
  - M34's light box below `StepHeight`: 0.058 m, against 0.05;
  - M34's light ramp: 0.209 m;
  - M48's per-face case;
  - the new joined-boxes case.
- **Any joint counts** (bodies joined only to each other held). Only the new joined-boxes case fails: the Warden climbs to 0.251 m, and the boxes move 0.07 m where they should move more than 1 m.

So only the anchored test keeps every existing case. A wider rule would reverse M34's debris rule. "A character does not walk up a light Dynamic ramp, and walks up a heavy one" (a loose 50 kg wedge, from static ground) runs unchanged, so no existing case changes.

**What it leaves** (`Docs/Backlog.md` §6, the light-body row):
- A loose light body stays debris from static or heavy ground, and the character pushes it rather than climbs it: a light raft or dinghy that only buoyancy holds up, with no joint mooring it, and light bodies joined only to each other.
- **The lead accepted the joint-held rule as item 1's fix, and the limit with it** (2026-11-26). Boarding a floating boat or raft from a beach or from the water belongs to M55 (Riding and seating, phase 10, Skerries' brief S13), which decides it. The Backlog row names M55.
- Until then a game moors a raft it wants stepped onto from a jetty with a joint, or makes it heavier than the character.

### Tests

All the cases are in `CharacterControllerTests.cpp`:
- `RopeBridge` gains `endHingeInset`, where 0 keeps M48's bridge bit for bit, and `GetEdgeAboveRim`.
- "CharacterController: a character crosses a bridge of thirteen hinged 25 kg planks whose end planks pivot above the rims four times, each onto the far rim at a clean walk's pace": the world hinges 0.45 m in.
  - Each crossing arrives within 200 ticks; with the fix they take 192, 187, 188 and 188.
  - M48's sink and deck checks hold: under 3 cm of sink, and the deck at least 3 cm lower underfoot.
  - An edge that a crossing steps onto from its rim stands more than 1 cm above the rim.
- "CharacterController: a character walks up the slope of a light Dynamic ramp that a joint holds at its requested speed, as up a heavy one": a wedge 2 m long at Plank02's 12.9 degrees, hinged to the world along its high edge, walked up from the static floor at 4.2 m/s. The 25 kg ramp is climbed in at most a tick more than the 500 kg one, which takes 43 ticks.
- "CharacterController: a character steps up onto the edge of a light Dynamic beam that a joint holds, from static ground and from another light body": a 25 kg beam hinged to the world, its top 0.2 m above the floor in one block and 0.2 m above a loose 30 kg slab that the character stands on in the other.
- "CharacterController: a character pushes light Dynamic boxes joined only to each other below StepHeight instead of climbing them": two 0.35 kg boxes 0.25 m high, welded by a `FixedJoint`. It guards the anchored test.
- "CharacterController: a character steps up onto the edge of a light Dynamic beam held by a Static body, by a Kinematic body and through another joined body, from static ground" (the review's finding 1): the beam case's beam, hinged to a 0.4 m block beyond its far end. The block is Static in one block, Kinematic in another, and in the third a loose 25 kg crate that is hinged to the world.
- **Never squeezed** (the review's finding 4): `CrossBridge` records whether any update found the character squeezed. The pivoted bridge's crossings, and every block of both beam cases, check that none did.
- "CharacterController: four bridge crossings end at one pose at Jolt thread counts 0, 1 and 8" runs the pivoted bridge too.
- **Failing first.** With the fix's two tests reverted (the held test in `OnContactSolve` and in `IsStair`, the rest of the diff kept), the Debug run fails the three cases of the fix and passes the other 52 of the 55:
  - the bridge: crossings 1 and 3 do not arrive within 200 ticks; crossing 1 ends on the left rim at x −0.084, and crossing 3 at x 1.02 on the deck, after a long stall at the rim;
  - the ramp: the character stays at its toe (x 0.82, on the floor) for all 120 ticks;
  - the beam: the character stays at x 0.70 against the beam's edge, on the floor (y 0) and on the slab (y 0.1).

  The joined boxes pass there, as they must, and fail only under the any-joint mutation above. The thread-count case passes there too.
- **Each branch of the walk, by mutation** (the review's finding 1; each run against the 56 `CharacterController:*` cases, one mutation at a time):
  - **No world anchor** (a joint to the world not counted): the pivoted bridge, the ramp, the beam and the three-block case's crate block fail, 4 cases.
  - **No Static or Kinematic anchor:** only the three-block case fails, in its Static and Kinematic blocks.
  - **Static bodies only** (`IsStatic` in place of `!IsDynamic`): only the three-block case fails, in its Kinematic block.
  - **Direct joints only** (no chain through Dynamic bodies): only the three-block case fails, in its crate block.

### FeatureTest and hashes

- **`Scaffold.py`** (the Release editor, after the engine assets' bake) regenerated FeatureTest, and only `CharacterMoves.replay` moved, with its `Provenance.json` entry:
  - `FinalStateHash` 57aaced8d5030613 became 2f4ee2c2dc8bf8bf, at the same `FinalTick` 488;
  - every checkpoint moved, from tick 60 on;
  - the recording's release of L comes at tick 223 instead of 224.

  Every other replay that the scaffolds record came out byte for byte as committed.
- **Why it moved.** The bridge's planks are the only light bodies that joints hold which a committed replay's character meets, so the move is the `Walker`'s: it reaches the far rim a tick sooner. The unit bridge of M48's shape moves the same way: its first crossing, which also starts on the rim, takes 192 ticks where main took 193, with one tick fewer at under half speed. Read from the rule rather than traced in the replay: on main, a plank's walkable face that met the `Walker` while the static rim was its ground was M34's wall for that tick, and it is no wall now.
- **Other hashes hold.**
  - The rule acts only in a character's update, against a light body that joints hold.
  - Of FeatureTest's character scenes, only `CharacterMoves.scene` holds joints. `CharacterDebris`, `Components`, `Physics`, `Scripting` and `Surfaces` hold none, and their replays were recorded again byte for byte.
  - No tracked demo holds a `CharacterController`: Tetris, RollingBall, Breakout and NativeTest. So their replays cannot move, and the games suite was not run.
- **The determinism cases.**
  - The thread-count case holds both bridges at one pose at 0, 1 and 8 Jolt threads, in Debug and Release.
  - The Debug editor (`--run-tests --filter CharacterMoves --renderer none`, on a copy of the regenerated FeatureTest) verifies `CharacterMoves.replay`, which the Release editor recorded, at its new hash, and passes `Physics.CharacterMoves` (three cases) and `Record.CharacterMoves`.
- **The suite's bridge.** `Physics.CharacterMoves` passes with the fix, so the scene and the suite need no change.

### Documents

- Architecture §9.6, "Characters and Dynamic bodies": the rule for light bodies that joints hold, and the new bridge case.
- The comments of `CharacterController.h` (the light-body paragraph, the frozen list, `Mass`, `Update`), `CharacterController.cpp` and `CharacterContactRecorder.h`.
- `CharacterController.Mass`'s description (`PhysicsRegistration.cpp`), and the references regenerated from it: `Components.md`, `ScriptAPI.md`, `Methods.json`, the scene and prefab schemas, and `Engine.d.luau`.
- The luau-gameplay skill's `characters-and-input` page, its light-body and `Mass` bullets.
- `Docs/Backlog.md` §6, the light-body row.

### Runs

On the final tree (2026-11-26):
- **Builds:** Debug and Release, 28 projects each, 0 warnings.
- **Unit, Debug, targeted:**
  - `CharacterController:*`: 55 passed, also in Release, with the same 16,026 assertions.
  - `PhysicsSystem:*` without its seeded fuzz case, `PhysicsWorld:*`, "Physics: trigger detects a character through its inner body", `PhysicsBindings:*`, `DocExamples*` and `Joint*`: 228 passed.
  - The fuzz case, run directly at its full count on the loaded machine, ran past its 120 s limit and was stopped; it passed in the sharded suite below, at `Test.py`'s Debug scale. Its worlds hold no joints, so the held test never walks a joint there.
  - The two mutations and the failing-first run above.
- **Unit, Debug, unfiltered** (`Test.py --parallel 4 --timeout 14400`): 5,626 of 5,627 cases passed in 78 shards.
  - The one failure, "GoldenScene: the scaffold's sources and their imported copies are the Tests/Data fixtures", read FeatureTest in the minutes that `Scaffold.py` rewrote it (the race M34's record names).
  - It passed when run alone afterwards.
- **FeatureTest:** the engine assets' bake (`Editor --headless --renderer vulkan --bake-engine-assets`, Release), `Scaffold.py` and `Scaffold.py --check` under one GPU hold: passed, the check byte for byte outside `Library/`.
- **The Debug editor** on copies of FeatureTest (`--run-tests --renderer none`): `Physics.CharacterMoves` passed before `Scaffold.py` (three cases), and `--filter CharacterMoves` passed after it (five cases, the replay at its new hash among them).
- **Static checks:** `Lint.py` (0 findings), `Format.py --check` and `GenerateDocs.py --config Debug --check` (23 references verified): passed.
- **Not run:**
  - no gpu case or golden, since nothing renders differently;
  - no automation test, since no method or editor behaviour changes;
  - not the games suite (above).

### The review's fixes

The independent review of `a46abf02` (`bin/Reviews/P9/p9s-s19-review.md`) had 0 blockers, 0 majors, 2 minors and 4 nits. It found the fix sound and narrow, its cost fine and the hash move explained. Every finding is fixed:
1. **The walk's other branches** (minor): the three-block beam case and the four mutations, above.
2. **The rule as the code has it** (minor): the lead keeps the rule as it is. Architecture §9.6, the characters page, the comments of `CharacterController.h`, `CharacterController.cpp`, `CharacterContactRecorder.h` and `PhysicsWorldState.h`, and this record state it exactly: any live joint, of any type and with any limits, to the world or to a Static or Kinematic body, directly or through joined Dynamic bodies. None of them says "cannot be pushed aside" any more. `Docs/Backlog.md` §6 adds the tethered and rail-mounted crates, and the hub whose translation is locked, as part of the accepted rule. `CharacterController.Mass`'s description already said "joints hold the body to the world or to a body that is not Dynamic", so the references do not change.
3. **The walk's place** (nit): `OnContactSolve` asks `IsHeldByJoints` after M48's light-ground return. The outcome is the same, since both are early returns of pure tests.
4. **Never squeezed** (nit): the squeeze checks, above.
5. **`Update`'s comment** (nit): its paragraph is re-wrapped.
6. **The missing logs** (nit): the Release `CharacterController:*` run, the GoldenScene case alone and the format check, each through its script, logged in `bin/Reviews/P9/scratch/p9s-s19/`.

**Runs** on the fixes' final tree, each logged in `bin/Reviews/P9/scratch/p9s-s19/` (2026-11-26):
- **Builds:** Debug and Release, 28 projects each, 0 warnings (`build-fix-debug.log`, `build-fix-release.log`).
- **`CharacterController:*` through `Test.py`:** 56 passed in Debug and 56 in Release (`fix-unit-debug-character.log`, `fix-unit-release-character.log`).
- **The four branch mutations:** one temporary switch, built once and removed (`mut-*.log`, with `mut-none.log` the unmutated run).
- **The GoldenScene case alone through `Test.py`:** passed (`fix-unit-debug-goldenscene.log`).
- **Unit, Debug, unfiltered** (`--parallel 4 --timeout 14400`): 5,628 of 5,628 cases passed in 78 shards (`fix-unit-full.log`).
- **The Debug editor**, `--run-tests --filter CharacterMoves --renderer none` on a copy of FeatureTest: five cases passed, `CharacterMoves.replay` at its new hash among them (`fix-replay-debug.log`).
  - The fixes change no outcome: the walk's new place gives the same answers, and the rest are comments, documents and tests. So FeatureTest is unchanged, and `Scaffold.py` did not run again.
- **Static checks:**
  - `GenerateDocs.py --config Debug --check`: 23 references verified (`fix-gendocs-check.log`).
  - `Format.py --check` and `Lint.py` (0 findings), after the last edit (`fix-format-final.log`, `fix-lint-final.log`).

## The p9s-sky record

Items 4 and 5, on `setup/p9s-sky` from main `998121a2`.

### Item 4: the fog under a Sky

**What the code did.** Under an enabled Sky, M45 made the fog's colour on the GPU: `CSSkyFinalize` wrote `Fog.Color × lerp(1, ambient, AmbientTint)`, the ambient being the sky's mean irradiance over π (its SH9's constant term), and `RecordSkyResultCopies` copied it over `FogConstants::Color`. That colour is one value for every direction. With `FogSkybox` and distance fog (`Density` > 0) the Sky pass takes `EvaluateSkyFog`'s limit, `MaxOpacity` of that colour, so the whole sky drew one flat colour; and at `AmbientTint` 0 the colour is `Color`, unlit, which outshines a night sky once auto-exposure lifts it. The game's workaround, `AmbientTint` 1 with `FogSkybox` off, tinted it by the mean, which is no direction's: at dawn it was the same colour toward the sun and away from it, darker than either horizon, and at night 2.7 times darker than the horizon (the cases below).

**The design.** Under an enabled Sky, `AmbientTint` tints `Color` by the sky's **horizon toward each view ray** instead of its mean ambient light: the fog's colour along a ray is `Color · lerp(1, H(ray), AmbientTint)` plus the sun glow, where H is the sky's radiance times its `Intensity` at the horizon at the ray's azimuth, whatever the ray's elevation.
- **The horizon** is the camera's sky-view LUT sampled along the level ray (elevation 0) at each column's azimuth, one sample per column (192, `FogHorizonSamples`), as the Sky pass samples it, and interpolated between the columns' azimuths as the LUT is (`GetFogHorizon`, wrapping in azimuth). So a level ray's H is the Sky pass's sky along the level ray, where a flat world's far ground meets it; the clouds fade out toward the horizon (`EvaluateClouds`), so they add nothing there. A steeper ray's H fades toward the horizon's mean by `1 − y²` (the review's finding 1): every azimuth's horizon meets at the zenith and the nadir, so the zenith and the nadir take the mean, and 1° from the zenith 0.03 % of the azimuth's horizon remains. The level ray, not the atmosphere's own horizon: that dips below the level with the camera's altitude (0.06° at 3 m), and toward a low sun the sky changes by several percent within that dip.
- **The data path is M45's copy.** `CSSkyFinalize` (now 192 threads in groups of 64) writes the 192 samples times `Intensity` into `SkyResults`, and its first group sums them three a thread, reduces the sums in a fixed order and writes their mean's r, g and b in the w of samples 0, 1 and 2 (209 elements: the SH9, the reflection probes' scales, then the horizon), and `RecordSkyResultCopies` copies them over `FogConstants::Horizon` (3,072 bytes at offset 128) of the view and of each drawn mirror slot, where the 12-byte tinted colour went before. `FogConstants` grows from 128 to 3,200 bytes; its `Padding0` becomes `SkyTint` (the `AmbientTint` under a Sky, else 0). Every pass that fogs reads it through `Common/Fog.slang`'s `GetFogColor` (the forward passes, the terrain, the water, the Sky pass, the particles and the quads), so no binding layout changes. `SkyConstants` loses `FogColor` and `FogAmbientTint` (224 to 208 bytes) and `MakeSkyConstants` its `fog` parameter; `MakeFogConstants` gains `skyLit`.
- **Why the horizon, not the sky in the ray's direction.** A fog's light is the haze's, the horizon's: a fogged mountain stands pale against the blue above it. With distance fog and `FogSkybox`, the sky takes its horizon's colours, fading to their mean overhead, as under a thick fog; height fog alone fogs the sky only near the horizon, so the sky, the sun, the moon and the stars show above it. The ADR's "in the view's direction" is taken per pixel: an averaged colour leaves a seam at dawn, where the horizon toward the sun is several times brighter than away from it.
- **Why per pixel from a ring, not a texture.** The sky's cube at `t3` is bound only in the forward family; the particles and the quads would have needed new bindings. The ring in `FogConstants` reaches every fogged pass with no layout change, through the copy M45 proved.

**Default, not opt-in.** It is the rule of `AmbientTint` under a Sky, with no new field, because:
- the state hash is the canonical serialized scene (`Scene::ComputeStateHash`), so a new `Fog` field would move every replay of every scene with a `Fog`, the World Tree's and Skerries' among them, against decision 3 ("no state hash moves");
- `AmbientTint` already means "tinted by the light the environment gives", and the sky's horizon toward the ray is that light, refined: for a uniform sky the two are equal;
- at `AmbientTint` 0 nothing changes, so a Sky scene whose fog does not tint renders byte-identically; only a fog that tints under a Sky changes, and that is the fix (Skerries' fog, at `AmbientTint` 1, now follows its sky's horizon; with a white `Color` it meets it).

The recipe for a seamless fog under a Sky is a white `Color` and `AmbientTint` 1.

**Scenes without a Sky** have `SkyTint` 0 and a zero horizon: their constants are M32's bytes ("Fog: under a Sky, MakeFogConstants leaves Color untinted for the sky's horizon, and without one writes no horizon"), and `GetFogColor`'s tint is skipped.

**The cases** (`Tests/Source/Engine/Renderer/FogTests.cpp`; a 40 km ground under a camera 2 m up, a lens 1° high, so the rows either side of the horizon lie 0.016° from it; the recipe's fog, `FogSkybox` off; headings toward the sun, across it and away):
- "Fog: under a Sky, the fogged far ground takes the sky's horizon toward it, at dawn and at noon" (gpu): in every column the fogged ground just below the horizon is within 3 % of the sky just above it, at the sun 3° and 60° up; at dawn the fog toward the sun is over 1.5 times as bright as away from it, and redder than at noon. On main it failed 385 of its checks: one flat colour in every direction, (0.038, 0.031, 0.033) at dawn under a sky of (2.89, 0.78, 0.09) toward the sun, and (0.29, 0.31, 0.36) at noon under (0.53, 0.60, 0.61).
- "Fog: under a Sky at night, the fogged far ground is no brighter than the sky's horizon" (gpu): the sun 20° down and a moon light 30° up; in every column the fog is not black, no brighter than the sky above it and within 3 % of it. On main it failed its 192 seam checks: the fog was 2.7 times darker than the horizon (0.0011 against 0.0030 in red), a dark band, while its bound held; the pale glow the game saw is `AmbientTint` 0's unlit colour, which the recipe replaces.
- "Fog: under a Sky, MakeFogConstants leaves Color untinted for the sky's horizon, and without one writes no horizon" (unit): the Sky-less constants are M32's bytes.
- "RenderReference: the fog's horizon interpolates its samples by azimuth, wrapping, and tints Color by SkyTint" (unit): the CPU twin of `GetFogHorizon` and `GetFogColor`.
- Changed: "SkyLighting: a constant sky gives a constant irradiance" checks the horizon's samples (column i, the level ray between rows 53 and 54) where it checked the tinted colour; "SkyLighting: a buffer copied into a view's constant buffers after their CPU writes reaches the passes that read them" checks the copied horizon's first and last samples and `Color` as the CPU wrote it; "Shaders: SharedStructsMatchReflection" lists `SkyTint` and `Horizon`; "SkyLighting: the view's ambient light, reflections and fog colour follow the sun" checks that the fog reddens at dusk where it checked that it dimmed twofold, since its quad lies toward the setting sun, whose horizon stays bright (the Fog cases check the brightness).

**Goldens.** `SkyDay` and `SkyOvercast` are re-baselined, reviewed by eye: SkyDay's fog tints (`AmbientTint` 1, `MaxOpacity` 0.5), so its far band takes the horizon toward it, warmer toward the dawn and dusk suns (0.73 % of the pixels by more than 2/255, the largest 32/255, in the band and in single pixels where the slightly shifted auto-exposure moves FXAA's edges); SkyOvercast's band moves in 13 pixels (at most 11/255) and it passed the threshold, but it is re-baselined so its golden is what the renderer draws. Every other golden run (the four fog goldens, `ParticlesInFog`, `PlanarReflections`, `SkyProbes`, the three water goldens, `Terrain`, `Ssr`, `LitScene`, `Particles`, `ParticleLook`, `AutoExposure`, `IblOnly`, `Probes`, `Sprites2DPixelArt` and `UiWorld`) is unchanged: largest difference 0/255, except `IblOnly` and `ParticleLook` at 1/255, as on main (phase 8's runs show the same).

**After the review** (`bin/Reviews/P9/p9s-sky-review.md`: 4 minor, 3 nit, all fixed; the branch merged main `7a7e040f`, with p9s-assets' record kept before this one):
- **The zenith and the nadir (finding 1).** The horizon fades to its mean as a ray steepens (above). "Fog: under a Sky, the fogged sky straight up takes one colour, with no pattern by azimuth" (gpu): a camera looking straight up at dawn with the recipe's fog, distance fog and `FogSkybox`; the ring of pixels 1° from the zenith lies within 1 % of its mean. With the first commit's azimuth-only horizon it failed 44 of its 54 checks: a pinwheel from 0.14 to 0.49 in red about a mean of 0.39.
- **The untested paths (finding 2).** "SkyPass: a mirror view and a probe capture draw the sky" gains a pass with the recipe's fog and `FogSkybox` (`Density` 0.01 from 4 m, `MaxOpacity` 0.5): the glass shows the mirror camera's fogged sky, and the fog changed it. With `false` in place of `frame.Sky` in the mirror slot's `MakeFogConstants` all 784 compared pixels mismatched (8 allowed). The dawn case gains `FogSkybox`: the fogged sky just above the horizon is over 1.5 times as bright toward the sun as away from it.
- **The look page (findings 3 and 4).** Its Sky recipe's Exposure bullet gains the night's real cause, and its Fog line, p9s-assets' "`AmbientTint` 1 and `FogSkybox` off" for 0.9.0, becomes this item's recipe: a white `Color` and `AmbientTint` 1, and what `FogSkybox` then does.
- **`AutoExposureMinEV`'s wording (finding 5).** It lifts only a scene whose metered exposure lies below it, so lowering it never darkens a night; raised above a night's metered exposure it brightens it. The description, the post-processing page, Architecture and the case's name ("... not by an AutoExposureMinEV below it") say so.
- **Goldens.** The fade moves `SkyDay` (86 pixels, 3 of them by more than 2/255, at most 12/255 at the hut's edge) and `SkyOvercast` (7 pixels by at most 2/255), all in the far band (rows 112 to 122 of a tile), whose rays dip a little below the level: both re-baselined again and reviewed. The fog goldens, `ParticlesInFog`, `PlanarReflections`, `SkyProbes` and the three water goldens stay at 0/255.
- Findings 6 and 7: the three comments re-wrapped, and the branch's work is one commit on main with its message written as UTF-8.

### Item 5: the screenshot's exposure

**From the code.** `viewport.screenshot` extracts the play view afresh (`PlaySession::ExtractView`) and renders it through `ViewportCapture::Capture`, which resets the view's temporal history (M26 decision 10) and warms it up; `editor.screenshot` renders its views through `ViewportCapture::RenderWarmup`, which resets the live view's history too. After a reset, auto-exposure is `AdaptExposure`'s target at once, `ComputeExposureTarget` clamped to [`AutoExposureMinEV`, `AutoExposureMaxEV`]: no default start. So a screenshot shows the exposure the live view adapts to, the view's own once it has settled and where it is heading while it adapts.

**The night's real cause.** The meter brings the 50th-to-95th-percentile mean to middle grey, so a moonlit night is lifted toward day. `AutoExposureMaxEV` (12 by default, ×4,096) bounds how far it brightens a dark scene; `AutoExposureMinEV` lifts only a scene whose metered exposure lies below it, so lowering it never darkens a night (raised above a night's metered exposure, about +6.5 EV for the case's night, it would brighten it). Both fields carried one description ("The darkest and brightest exposure automatic exposure may adapt to"), which invites the misreading; each now says what it bounds. The game keeps nights dark by lowering `AutoExposureMaxEV`, or with a negative `ExposureEV` from its day clock.

**The case.** "ViewportCapture: a capture shows the exposure its view adapts to, and a night is bounded by AutoExposureMaxEV, not by an AutoExposureMinEV below it": a night at 6.5 stops below middle grey captured with `AutoExposureMinEV` -6 and -2 and `AutoExposureMaxEV` 12 and 2; a live renderer coming from a day is darker than the capture a tenth of a second into the night and shows the capture's value once settled. Nothing to fix, so no failing-first proof: this change leaves the exposure code as it was, so the case states main's behaviour.

## The p9s-render record: item 7

Item 7, the flat normal's exact decode, on `setup/p9s-render` rebased onto main `813bced1` (every other setup change landed; logs in `bin/Reviews/P9/scratch/p9s-render/`).

- **The cause.** An empty normal slot binds the built-in `FlatNormal` (§8.4), whose texel (128, 128, 255) the mesh and terrain shaders decode with glTF's 2 v - 1 to (1/255, 1/255, 1). Every surface without a normal map therefore shaded with its normal tilted 0.3 degrees toward its tangent and bitangent. A strong light along such a surface's plane lit it: the cases' cube face to 198 of 255, the terrain to (84, 145, 93).
- **The fix: a flag, not a decode.**
  - `Shared/MaterialConstants.h`'s `MaterialFlagNormalMap` (128) marks a material with a normal map of its own (`MaterialData::NormalMap` set and not `FlatNormal`; `GpuResourceCache`'s `MakeMaterialConstants`). `Scene.slang` takes the exact (0, 0, 1) without it.
  - A terrain layer has the same in `TerrainConstants::LayerSurfaces[i].w`, set from `MakeTerrainConstants`' new `normalMaps` mask (a layer whose normal map is set and not `FlatNormal`) and read by `Terrain.slang`'s `DecodeLayerNormal`, which still samples every layer's map so the quad's derivatives stay defined.
  - The flag is positive, as `MaterialFlagEmissiveMap` is, so a material without maps keeps flags 0.
  - **Why not the exact decode** (v * 255 - 128) / 127: glTF defines a normal texture's values as 2 v - 1, so every real map would move off its encoding by up to 0.4 %, and a 0 would decode below -1. The flag changes nothing for a real normal map.
  - A sprite without a normal map already writes the exact flat normal (`Quad.slang`'s `HasNormalMap`). A sprite or a Water whose `NormalMap` names FlatNormal keeps the 2 v - 1 decode (for a Water, `DetailNormalStrength` 0 is the flat sea).
- **It closes** Backlog §6's row on the tilted normal of a map-less surface (deleted) and M45's `SkyProbes` follow-up that found it (the W45.3 review's). The look page's "Light angles" and `Golden: SkyProbes`' comment no longer cite the bias.
- **The cases.**
  - "SceneRenderer: a surface without a normal map shades with the exact flat normal, so a light in its plane leaves it dark" (`SceneRendererTests.cpp`) and "SceneRenderer: a terrain layer without a normal map shades with the exact flat normal, so a light in its plane leaves it dark" (`TerrainPassTests.cpp`). A directional light of intensity 100 along the surface leaves the map-less surface black, a surface whose own map holds the same texel keeps glTF's decode and catches the light, and the light tilted 3 degrees into the surface lights the map-less one. On main's code both failed (`gpu-item7-failfirst-main.log`: 198 and (84, 145, 93)).
  - "GpuResourceCache: a material's normal map flag marks a normal map of its own, not FlatNormal" checks the flag for no map, a map, and an explicit `FlatNormal`.
  - "TerrainPass: a terrain's constants place its samples and pack its layers" checks the layer's w.
- **Goldens.** The approved unfiltered golden run on the rebased tree (`golden-all-1.log`) found 16 of 64 cases over the thresholds and 47 cases with any changed pixel. Attribution:
  - The 47 cases, rendered with main's `Scene.slang` and `Terrain.slang` and this tree's C++, all passed their thresholds (`golden-attrib-main-shaders.log`), so the 16 failures are item 7's.
  - Byte for byte, 41 moved with item 7 and 6 did not: their candidates rendered with main's shaders and with item 7's (`compare-cands.txt`).
  - **41 re-baselined**, each pair and its amplified diff reviewed by eye (`sheets/`). The reason is the same for each: their map-less lit surfaces (floors, walls, boxes, spheres, sand, the terrain's layers, the planes behind the UI and text) now shade with the exact normal instead of one tilted 0.3 degrees.
    - **Small differences, no visible change:** AlphaModes, AutoExposure, Bloom, ClusteredLights, DebugDraw, EditorDefaultLayout, EditorDesignSelected1280x720, EditorDesignSelected1600x900, EditorDesignSelected2560x1440-2x, FogHollow, FogPillars, FogSunGlow, FogTransparent, GltfFixture, IblOnly, LitScene, Lut, ManyLights, MaterialGrid, MaterialParameters, MeshLods, ParticleLook, Particles, ParticlesInFog, PlanarReflections, Probes, SkinnedPose, SkyOvercast, SkyProbes, Taa, Terrain, Text, TextureCompression, Tonemappers, UiWorld, Water, WaterUnderwater, WaterWaterline and Wind. The differences are of a few levels: at most 55 at ClusteredLights' and ManyLights' grazing glints, and under 1 % of pixels beyond 2 levels.
    - **`Ssr`** (19.7 % of pixels beyond 2 levels, up to 108): the mirror floor's reflections now mirror exactly. The tilt had bent every SSR ray, which shifted the reflected boxes, sphere and lamp by about a pixel.
    - **`SkyDay`** (4.3 %, up to 38): under the low dawn and dusk sun, the sand and the water plane catch slightly less grazing light, and are a little darker in those tiles.
  - **6 identical with and without item 7**, left as committed: PointShadows, SelectionOutline, ShadowsFar, ShadowsNear, ShadowsOrtho and SpotShadows. The other 17 cases matched exactly.
  - **Not item 7's.** Main's own render already differs from the committed goldens, within the thresholds, in 18 images: the four editor captures (up to 20 levels), MaterialGrid (up to 6), the six shadow and selection goldens (up to 5), Tonemappers, IblOnly, GltfFixture, ParticleLook, TextureCompression, AlphaModes and ClusteredLights (1 or 2). None of them fails, and none is re-baselined for that reason. The 12 of them that item 7 moved now hold this machine's render: AlphaModes, ClusteredLights, the four editor captures, GltfFixture, IblOnly, MaterialGrid, ParticleLook, TextureCompression and Tonemappers.
- **Runs** on the rebased tree:
  - `Generate.py` (up to date); the Debug build (every project) and the Release Tests build, 0 warnings.
  - The unit cases `TerrainPass:*`, `Shaders*`, `MaterialData*`, `DocExamples*` and `ObserveMethods: docs.get*`: 33 passed.
  - The gpu cases above with `SceneRenderer: a terrain*` and `SceneRenderer: a normal map*`: 11 passed under Vulkan 1.4 and 11 under 1.3 (`gpu-item7-2.log`).
  - `GenerateDocs.py --check --config Debug`: 23 verified on the merged references.
  - `Lint.py` on the changed files (0 findings) and `Format.py --check`.
  - Goldens: the unfiltered run, the two candidate runs and the attribution run above. Then the 47 cases again in Release with the re-baselined goldens (`golden-confirm-1.log`), `Golden: Water*`, `Golden: Wind` and `Golden: Sky*` among them: 47 matched, the 41 re-baselined images with no differing pixel and the six left as committed with main's own differences of 1 to 5 levels.

### The review's fixes (item 7)

The review of `db2007f1` (`bin/Reviews/P9/p9s-render-item7-review.md`: 1 blocker, 1 major, 2 minor, 3 nits), fixed in one commit:

1. **FeatureTest's probe bakes (blocker).** Its three committed `lighting.bake` outputs (`Probes.jsonl`, `GoldenProbes.jsonl` and `GoldenSky.jsonl`'s) render map-less, `NormalScale` 1 surfaces through `Scene.slang`, so item 7 moves them.
   - The Release editor baked the engine assets (`bake-engine-assets.log`), then `Scaffold.py` regenerated FeatureTest (`scaffold-1.log`). It changed exactly the six bake files and their XXH64 entries in `Automation/Provenance.json`, and no `.meta` file: `Assets/Lighting/Scenes/Probes/{b73d7c47fdf24aef.irradiance, ca696813656be018.hdr}`, `.../GoldenProbes/Probes/{b61479d674f9b43b.irradiance, 48ef89721215f626.hdr}` and `.../GoldenSky/SkyProbes/{a6ff3c973e360d5c.irradiance, 293501db2591957b.hdr}`. Their reason is item 7's: the indirect light and the reflection captures of the probes' map-less walls, floors and objects, shaded with the exact normal.
   - `Golden: Probes` and `Golden: SkyProbes` read the bakes. From the re-bakes they still passed their thresholds (30 and 5 pixels beyond 2 levels, at most 9 and 13; `golden-probes-compare.log`) and were re-baselined from them, each reviewed by eye (`probes-review/sheet.png`). The changes are the re-baked indirect light, faint on the walls, and the chrome sphere's box-projected reflection: 18,434 and 4,912 pixels changed, at most 9 and 13 levels.
   - Then `Scaffold.py --check` passed: the scaffolds reproduce the project byte for byte outside `Library/` (`scaffold-check-1.log`).
   - The golden-images skill's "Updating after an intended change" gains step 6: a change to what probe captures render re-bakes FeatureTest's committed bakes, which are reviewed with `Probes` and `SkyProbes`.
2. **The gate (major).**
   - The gpu cases `SceneRenderer: each debug view*`, `GpuResourceCache:*`, `SsrPass:*`, `PlanarReflections:*`, `ProbeCapture:*` and `GTAO:*`, with item 7's own terrain and surface cases: 86 of 87 passed under Vulkan 1.4 and under 1.3 (`gpu-item7-review-1.log`).
   - The 87th, "SceneRenderer: each debug view outputs its quantity", read the map-less +Z face's normal as (127, 127, 255). Its x and y are exactly 0.5 now, which is 127.5 at 8 bits, a tie Vulkan's conversion leaves to the device. Before item 7, FlatNormal's tilt made them 128 exactly. The case now takes 127 or 128 for x and y and says why; z stays 255. It then passed under both caps (`gpu-debugview-1.log`).
   - The Release build of every project and the Dist build, 0 warnings.
3. **Three stale descriptions.**
   - Backlog §6's row is deleted, and "It closes" above says so.
   - The look page's "Light angles" keeps only its shadow rule.
   - `Golden: SkyProbes`' comment drops the bias clause.
   - The unit cases `DocExamples*` and `ObserveMethods: docs.get*` passed.
4. **The terrain rule's untested branch.** The terrain case renders a fourth layer map, `FlatNormal` named explicitly, and it must stay black. With the mask rewritten as `present && NormalMap.IsValid()` it failed at (84, 145, 93) (`proof4-mask-rewritten.log`), and with the rule restored it passes under both caps.
5. **Sprites and Water that name FlatNormal.** The record now says they keep the 2 v - 1 decode.
6. **The attribution and the heading.** The record now says the 16 failures are item 7's and that byte for byte 41 moved with it and 6 did not. The list is headed "Small differences, no visible change", and the 12 drifted goldens that item 7 moved are named.
7. **`TerrainConstants.h`'s wrap** is joined.

- **Runs** on the fixed tree:
  - The Debug build (every project), the Release build (every project) and the Dist build, 0 warnings.
  - The unit cases `TerrainPass:*`, `Shaders*`, `MaterialData*`, `DocExamples*`, `ObserveMethods: docs.get*` and `ObserveMethods: every document*`: 34 passed.
  - The gpu runs above.
  - `GenerateDocs.py --check --config Debug`: 23 verified.
  - `Lint.py` on the changed files (0 findings) and `Format.py --check`.
  - `Scaffold.py`, then `Scaffold.py --check`, as above.
  - The goldens `Golden: Water*`, `Golden: Wind`, `Golden: Sky*` and `Golden: Probes` in Release: 8 matched, each with no differing pixel (`golden-final-item7.log`).

## Before phase 9 forks

- [x] Items 1 to 9 landed on main, each reviewed and its findings fixed: p9s-assets (items 8 and 9), p9s-render (items 3 and 6), p9s-s21 (item 2), p9s-s19 (item 1), p9s-sky (items 4 and 5) and p9s-render's item 7, last, on the merged tree of the others.
- [x] ADR 0060 decision 4's M49 row amended for the per-model draw distance (`998121a2`).
- [x] The Skerries session told through the product owner what landed, with the bridge's planks back at 25 kg and the boats' physics back on the prefab instances as its checks (the relay given to the product owner on 2026-11-26).
