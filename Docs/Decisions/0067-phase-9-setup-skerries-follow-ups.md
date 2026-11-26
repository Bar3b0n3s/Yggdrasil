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

## Before phase 9 forks

- [ ] Items 1 to 9 landed on main, each reviewed and its findings fixed.
- [ ] ADR 0060 decision 4's M49 row amended for the per-model draw distance.
- [ ] The Skerries session told through the product owner what landed, with the bridge's planks back at 25 kg and the boats' physics back on the prefab instances as its checks.
