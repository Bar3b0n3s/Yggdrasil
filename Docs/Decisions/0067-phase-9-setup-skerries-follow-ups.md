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

## Before phase 9 forks

- [ ] Items 1 to 9 landed on main, each reviewed and its findings fixed.
- [ ] ADR 0060 decision 4's M49 row amended for the per-model draw distance.
- [ ] The Skerries session told through the product owner what landed, with the bridge's planks back at 25 kg and the boats' physics back on the prefab instances as its checks.
