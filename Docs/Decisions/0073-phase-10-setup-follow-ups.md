# 0073 — Phase 10's setup: the stars at twilight, and two of phase 9's follow-ups

- **Status:** accepted. The product owner chose "a small fix batch first" on 2026-11-30, after phase 9 landed and passed its gate.
- **Date:** 2026-11-30.
- **Decided by:** the product owner (the batch, before phase 10); the lead (the items and their designs).
- **Base:** main `78e1e80b`, engine 0.10.0, phase 9's gated tree.
- **Authority:**
  - `Docs/Decisions/0060-skerries-engine-program.md`, the program. This is phase 10's setup, as ADR 0067 was phase 9's.
  - `Docs/Decisions/0051-gates-in-proportion.md`: changes straight to main run their targeted checks.
  - `Docs/Decisions/0023-verification-without-duplicate-work.md`.
- **The brief:** `Projects/Skerries/Design/EngineTasks/S03-SkyAndTimeOfDay.md`, as updated on 2026-11-29 ("Checked again on main beffde51").

## Context

The Skerries session checked phase 9's setup on main `beffde51` and updated its briefs on 2026-11-29. Every setup fix held. S03 adds two findings:
- **Stars over a bright sunset.** At 19:15, with the sun on the horizon and the western sky still bright orange, the stars already show across the whole sky (`Images/Fog-Sunset.png`). The brief expects the stars to fade in as the sky's own brightness falls, and to show only once it is dark.
- **No afterglow.** By 20:24, with the sun about 7° under the horizon, the western sky is already full night. The game will check its own 3 EV exposure cap in its look pass before it asks the engine for anything, so this stays out of this setup.

The stars fade today by the sky's own luminance along the view ray (`EvaluateStars` in `Resources/Shaders/Passes/Sky.slang`, `saturate(1 - skyLuminance * 20)`). That is a fixed threshold in the sky's absolute radiance. The view's auto exposure then lifts a dim twilight sky, together with its stars, to a bright picture, so the threshold does not follow how bright the sky looks.

Phase 9's landing also left two follow-ups (`bin/Reviews/P9/landing-notes.md`, `Docs/Backlog.md` §6) that cost correctness and trust now:
- **The first use of a new texture written a level at a time.** M52 found that the sky's LUTs and cubes, on their first command list, went out of the undefined layout one level at a time with no wait. A view's first image-based light then read black, unless a GPU timer query happened to come first. M52 fixed the sky (`acd40d88`, `SkyLightingPass::RecordLuts`) and left four siblings, by the lead's decision on its W52.2 review:
  - `EnvironmentBaker`'s cubes, whose result an imported environment keeps;
  - the per-mip targets of `BloomPass`, `DepthPyramidPass` and `PlanarReflectionPass`, where at most a texture view's first render is affected.
- **Perf.py's GPU medians follow the GPU's power state.** The lead's investigation (`bin/Reviews/P9/scratch/perf-bisect/`) found no regression behind phase 9's "slower" water, mirrors and sky. Each sample is one rendered lockstep tick followed by two RPC round trips, so the laptop GPU (nvidia-62x) drops between a fast state (P4) and an idle one (P8). A metric's median then follows whichever state most of its samples met. Phase 10's milestones measure GPU budgets (terrain, audio, IK, UI), and an untrustworthy median would send them chasing noise.

## Decisions

### 1. Scope

**In (this setup, straight to main before phase 10 forks):**
1. **S03's stars fade in as the sky darkens.**
   - No star shows while the sky the viewer sees is bright: the sun above the horizon, and through civil twilight (the sun's centre to about 6° below the horizon).
   - The stars fade in through nautical twilight, and reach full strength by about the end of it (about 12° below), or later toward the bright side of the sky.
   - A star near the bright western horizon after sunset shows later than one overhead or in the east.
   - The rule follows the sky's brightness as the viewer sees it, not a fixed absolute radiance. The builder decides it from the code and records it, for example:
     - the sun's elevation (the twilight phases) combined with the sky's luminance along the ray relative to the view's adapted exposure;
     - or the star's own radiance against the sky's at the view's exposure.
   - Nights stay as they are: the full starfield with the sun below about 18°.
   - **Cases:** a gpu case renders the brief's moment (the sun at the horizon, the western sky bright) and finds no star pixel, and renders a night and finds the starfield. A unit or gpu case covers the fade's middle: a few stars, more toward the dark side. `Golden: Sky*` goldens that show stars are re-baselined only if the night's starfield changes, each one reviewed by eye with its reason.
   - **The documents:** the look page's Sky recipe says when the stars show.
2. **The first use of new per-level textures.**
   - `EnvironmentBaker`'s cubes and the per-mip targets of `BloomPass`, `DepthPyramidPass` and `PlanarReflectionPass` are set to their kept state as whole textures before their first per-level use, as `acd40d88` does for the sky: on the textures' first command list only, so later frames record nothing more.
   - **Cases:** a regression case fails without the fix for each pass whose first use can be made deterministic with no timer query before it (as M52's "SkyLighting: a view's first image-based light projects the sky's irradiance with no timer query before it"). Where a pass's effect cannot be made to fail deterministically, the record says so and why, and a case checks the recorded barrier: the whole texture's transition before the first level is written.
   - **Goldens:** every existing golden stays byte-identical. A golden that changes was rendering the bug: stop and report to the lead before updating it.
   - **The documents:** the Backlog §6 row of the four siblings (M52's) closes.
3. **Perf.py's GPU samples in a fixed state.**
   - A GPU metric's samples are taken with the GPU in its working state, and Perf.py detects a sample that was not.
   - The builder decides between two fixes, or uses both, and records the choice:
     - sampling under sustained load: several rendered ticks a sample. This needs care for `sky/Turning/gpuMs`, whose samples must stay the ticks that regenerate the sky's light and relight the volume;
     - a fixed-cost reference row (Bloom, Tonemap or FXAA at 1080p) recorded with every sample, with a sample whose reference reads above about 1.5 times its fast value dropped or flagged.
   - **Perf.py's output** names, per GPU metric, the samples it kept and the reference's median.
   - **`test_perf.py`** checks the sampling's rule on recorded traces: a slow-state sample is detected. This is a Python test without a GPU.
   - **The measure:** one run of `Perf.py --config Release` with every part, on an idle machine, twice. The record holds the values. As the lead amended it on the p10s-perf review (its finding 4), since a metric whose samples were mostly slow is flagged rather than measured:
     - the two runs agree within 15 % for every GPU metric marked working in both runs; a GPU metric whose medians stay under 0.15 ms in both runs agrees within 0.04 ms absolute instead, as a near-zero cost does (the lead's decision after the measure: such a metric's run-to-run spread follows the graphics clock on the capture's lightest frames, which the memory-bound `Bloom` reference cannot see, and cannot matter at its size; `sky/Static/gpuMs`, below);
     - a metric flagged in either run is listed with its reason, and not compared;
     - a cost near zero (`fog/Fog/gpuCostMs`) agrees within 0.02 ms, not relatively;
     - the water, mirror and sky metrics are compared with their milestones' records (0.589, 0.188 and 0.075 ms) when they are working; if `sky/Static/gpuMs` stays flagged on this laptop, the record says so and names the Backlog §6 limit row.
   - **The documents:** the Backlog §6 Perf.py row closes. M52's `cameraTarget/Minimap256/gpuMs` row states the measured value in the fixed state, still warning-only if it is over its 0.5 ms budget.

**Out (stay on the follow-up list and in `Docs/Backlog.md`):**
- the afterglow (S03, the game's check first);
- the steady-set fast path for M43's static set (about 0.25 to 0.4 ms on Landfall26k);
- a Perf scene for W51.4's world copy and island placement;
- phase 8's leftovers (`Scaffold.py` baking first and being safe to stop, the CrashHandler race, the pipeline cache, the cheaper state hash, NVRHI's failed texture creation outside Debug, the editor's unprofiled render time).

### 2. Structure

| Builder | Item | Files (expected) | GPU |
|---|---|---|---|
| `p10s-stars` | 1 | `Resources/Shaders/Passes/Sky.slang` (`EvaluateStars`), the Sky's constants if the rule needs the view's exposure or the sun's elevation (`Renderer/SkyLighting*`, `Resources/Shaders/Shared/SkyConstants.h`), the sky's tests and goldens, the look page | yes |
| `p10s-firstuse` | 2 | `Renderer/EnvironmentBaker.cpp`, `BloomPass.cpp`, `DepthPyramidPass.cpp`, `PlanarReflectionPass.cpp`, their tests, Backlog §6 | yes |
| `p10s-perf` | 3 | `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `Tests/Automation/test_perf.py`, Backlog §6, the records' perf figures | yes (the measure) |

- **Worktrees and review.** Each builder works in its own worktree on `setup/p10s-<name>` from main. Each change gets one independent review before the lead lands it on main.
- **Landing order:** `p10s-firstuse`, `p10s-stars`, then `p10s-perf`, which measures last, on the merged tree of the others.

### 3. Determinism, hashes and goldens

- **No item changes the simulation.** No state hash or replay moves. Items 1 and 2 are presentation only.
- **Item 1** may change the goldens that show stars, `SkyNight` among them, only where the night's starfield changes; dusk or dawn goldens with stars change by design. Each change is reviewed by eye and recorded with its reason (golden-images skill).
- **Item 2** changes no golden.
- **Item 3** changes no engine code.

### 4. Process and gates

- **Checks.** Each change runs the targeted checks its change touches (ADR 0051):
  - filtered gpu runs at Vulkan 1.4 and 1.3, and filtered golden runs at the golden suite's API (`Test.py`'s golden suite runs one and takes no `--vulkan-api`);
  - `test_perf.py`;
  - `Lint.py`, `Format.py --check` and `GenerateDocs.py --check`.
- **The gate.** No `PreCommit.py`. Main is not pushed until phase 10's gate passes on a tree that holds this setup.
- **The version** stays 0.10.0.
- **Relay.** The game sessions hear of item 1 through the product owner, with phase 9's relay or after this setup lands.

## The p10s-firstuse record

Item 2, built on `setup/p10s-firstuse` from main `8338a426`.

- **The fix.** Each of the four holds its new textures in their kept state, `ShaderResource`, as whole textures (`setTextureState` over every subresource, then `commitBarriers`) before their first per-level use, as `SkyLightingPass::RecordLuts` does. A texture an earlier command list used starts that list in its kept state (NVRHI's tracker begins a `keepInitialState` texture there once a list that used it was submitted), so the request records no barrier: one tracker lookup a texture a render, and a static scene's recording is unchanged.
  - `EnvironmentBaker`: both cubes, after the equirectangular upload and before the first dispatch. Every bake's cubes are new to its one command list, so every bake records the two whole transitions.
  - `BloomPass::Record`: the chain, before its first step.
  - `DepthPyramidPass::Record`: the target, in its row, before mip 0.
  - The planar reflections: a reflection's first per-level use is its slot's clear of level 0 at the start of the slot's row (`SceneRenderer::State::RecordPlanarReflections`, `SceneRendererReflections.cpp`), before the mirror view draws into level 0 and `PlanarReflectionPass::Record` fills the others. The transition stands there, before the clear; `PlanarReflectionPass.cpp` is unchanged and its header says where the renderer holds the target.
- **No regression case fails without the fix: none of the four could be made to.** Probes on nvidia-62x (scratch only, never committed; `bin/Reviews/P10/scratch/p10s-firstuse/`), each recording the pass on new textures into a command list with no timer query before it, then the same commands again from the kept state, in Debug at Vulkan 1.4 (the pass-level ones, bloom to the bake, also at 1.3):
  - **The same build reproduces the sky's bug.** M52's case with `RecordLuts`' transitions taken out gives the black SH9 (constant term 0 against 0.639). Holding the sky's specular cube alone fixes it; holding its cube alone, or its four LUTs, leaves it black. So the sky's failure needs the specular cube's levels to leave the undefined layout one at a time as the prefilter writes them, while the data lost is the other cube's, which the SH9 projection reads after them.
  - **Bloom:** new chains for 64², 256², 1280 x 720 and 1920 x 1080 views, in the device's format (R11G11B10) and RGBA16F: every mip byte-identical between the first list and the second.
  - **The depth pyramid:** the same four sizes, every mip byte-identical.
  - **The reflection's chain:** 64 x 64 (4 levels), 256 x 144 (6), 640 x 360 (8) and 960 x 540 (10), its level 0 cleared or written in the same list: every level byte-identical.
  - **The bake** has the sky's structure (the prefilter writes the specular cube a level at a time while it reads the skybox; the SH9 projection reads a skybox level after it), yet a constant 0.75 environment bakes to the constant SH9, and every skybox and specular level to 0.75 (within 0.1 %), at input widths 256 to 2048, and with the sky's own cubes (skybox and specular at 256 x 256, 9 and 7 levels, the SH9 from level 2) at the sample counts 1 to 1, 4 to 16, the sky's 16 to 64 and the default 64 to 512.
  - **A whole view:** a `SceneRenderer` without a GPU profiler, as a texture view's child, rendering the mirror scene with bloom and GTAO, with and without SSR, at 256 x 144 and 640 x 360: its first render's SceneColor and final image byte-identical to the next three renders'.
  - What else the sky's failure needs is not known. The fix holds the siblings to the sky's rule rather than waiting for a scene that meets it.
- **The cases check the recorded transition.** `Tests/Source/Support/TextureFirstUseRecorder.{h,cpp}` is a command list that forwards every call to a real one and keeps, for each texture it watches (by handle, or by debug name for a renderer's own targets), the whole-texture state requests recorded before the texture's first use (a binding, an attachment, a clear, a write or a copy) and the state the real list's tracker held for each subresource just before that use. `Test::CheckHeldWholeBeforeFirstUse` requires one request for the kept state, committed, every subresource in the kept state at the first use, and each subresource in the undefined layout's `Common` before the request on the texture's first list, or already kept on a later one (the request records no barrier).
  - "EnvironmentBaker: a bake holds its new cubes in their kept state as whole textures before their first levels are written": a bake of a 1024-wide input (the sky's 256 x 256 cube) through `EnvironmentBaker::SetCommandListWrapper`, the bake's test seam, which records its commands through a wrapping list and still executes its own; the bake's furnace SH9 stays the constant.
  - "BloomPass: a new chain is held in its kept state as a whole before its first mip is written" and "DepthPyramid: a new pyramid is held in its kept state as a whole before its first mip is written": the pass on a new target, then on the same target in a second list.
  - "PlanarReflections: a new reflection is held in its kept state as a whole before its first level is written": the mirror scene's first and second renders through the renderer, so the renderer's own call site is the one checked.
  - "TextureFirstUseRecorder: it keeps the whole-texture requests and the tracked states before a texture's first use": the recorder against hand-recorded requests and uses.
  - Without the fix the four pass cases fail at Vulkan 1.4 and 1.3, each because no whole-texture request comes before the texture's first use, while the recorder's own case passes; with the fix all five pass at both.
- **Goldens.** The whole golden suite, all 66 images (bloom and the depth pyramid are on by default in every view that renders through the scene renderer, the editor's layouts and the screen-UI scenes among them, and the editor's design captures bake their environment), matches every committed image, each with the comparison phase 9's gate logged on main (`bin/Reviews/P9/scratch/LAND9/ci-1.log`): 60 with no pixel off, and `PointShadows`, `ShadowsNear`, `ShadowsFar`, `SpotShadows` and `SelectionOutline` at most 1/255 and `ShadowsOrtho` one pixel at 5/255, as there. No golden changed (the review's fix 1 below).

### The review's fixes

The lead's review of `e51c61cb` (`bin/Reviews/P10/p10s-firstuse-review.md`: 3 minor findings, 4 nits), fixed in one pass. Every run below is on the final tree (`bin/Reviews/P10/scratch/p10s-firstuse/`, the `r2-` logs).

1. **(minor) The goldens the first run left out.** The first run compared 49 images and called the other 17 unreached, but most of them render through the scene renderer with bloom and SSAO on by default, and the design captures bake the Studio environment. The whole golden suite ran on the final tree: 66 of 66 matched, every comparison summary identical to phase 9's gate (`golden-r2-summaries.txt` against `land9-ci1-all-summaries.txt`). The "Goldens." paragraph above says so.
2. **(minor) The gpu cases that reach the changed code through the renderer and the import.** `SceneRenderer:*`, `GTAO:*`, `SsrPass:*`, `Water:*`, `Underwater:*`, `StaticScenery:*`, `ProbeCapture:*`, `EnvironmentImporter:*` (the bake's device-loss case among them), `EngineAssetBaker:*` and `LightingBake:*`, together with the first run's `EnvironmentBaker:*`, `BloomPass:*`, `DepthPyramid:*`, `PlanarReflections:*`, `TextureFirstUseRecorder:*`, `TextureViews:*` and `SkyLighting:*`: 261 of 261 cases at Vulkan 1.4 and 261 of 261 at 1.3, under synchronization validation.
3. **(minor) Dist.** `EnvironmentBaker.cpp`'s seam takes a Dist-only branch (`GpuTestHooksEnabled` false, the setter's assert compiled out): `Build.py --config Dist` builds its 26 projects with 0 warnings.
4. **(nit) The format check's log.** A passing `Format.py --check` is logged (`format-2.log`).
5. **(nit) `DepthPyramidPass.h`.** `Record`'s comment says it first holds the target in its kept state as a whole, and that on a target an earlier command list used this records no barrier, as the other three headers say.
6. **(nit) The recorder's contract.** `inner` outlives every call made through the recorder, from `open` to `close`; the logs never read it, so they stay readable after it is gone, as in the bake's case, whose own list is dropped before the test reads the logs.
7. **(nit) `Committed` tested both ways.** The recorder's own case adds a watched texture whose whole request comes after another texture's commit and has no commit of its own before its first use: its request is logged with `Committed` false. The request is for the clear's own state, so the clear's batch, which carries it, transitions the level once.

The other runs, on the final tree: the Debug Tests and Editor and Release Tests builds with 0 warnings, the Debug unit suite sharded (5824 of 5824, 48 child-target skips), `Lint.py` (0 findings), `Format.py --check` and `GenerateDocs.py --check` (23 verified).

## The p10s-stars record

Item 1, on `setup/p10s-stars` from main `8338a426`.

### What the code did

`EvaluateStars` (`Passes/Sky.slang`) faded the stars by `saturate(1 − 20 L)`, L the luminance of the camera's sky-view LUT along the ray before `Intensity`, a radiance in the units of the Sun light's authored `Color` times its `Intensity`. A calibration render (a sun of `Intensity` 6, luminance 5.74, setting toward -Z; the LUT's luminance through 2° lenses; `bin/Reviews/P10/scratch/p10s-stars/gpu-calibration-oldshader.log`) read, with the sun on the horizon, 0.0074 at the zenith, 0.038 low over the opposite horizon and 0.18 low over the sunset: a fade of 0.85 overhead and 0.24 low over the opposite horizon, so the stars showed everywhere but low over the sunset, more so under the recipe's sun of 4. Auto exposure then lifts that dim sky to a bright picture: S03's stars over a bright sunset.

### The rule

The Sun's elevation schedules the stars, and the sky's own luminance along the ray, against the zenith's, delays them on the sky's bright side (`GetStarsTwilight`):
- **No star while the Sun stands above 6° below the horizon** (`SkyStarsTwilightStart`): by day, at sunset and through civil twilight. `EvaluateStars` returns before its hash, so by day the stars now cost nothing.
- **Through nautical twilight they fade in,** a smoothstep of the elevation's progress through a span: 6° (`SkyStarsDarkSpan`, full at -12°) where the sky is no brighter than the zenith, lengthening to 12° (`SkyStarsGlowSpan`, full at -18°) where it is 5 stops brighter or more (`SkyStarsGlowStops`), linear in the ratio's log2 in between.
- **The twilight is over from -18°:** every star at its night's strength, with no LUT sample taken, so nights are as they were.
- **The reference is the zenith,** which the calibration found the darkest direction of a moonless twilight (at -9°: 1.35e-6, against 1.45e-6 at 45° over the opposite horizon to 3.7e-4 low over the sunset). The ratio is free of units, so neither the Sun's `Intensity`, the Sky's `Intensity` nor the exposure moves it, and it grows toward the sunset's glow (at -9°: 274 at 3° over the sunset, 20 at 15°, 1.9 at 45°, 2.1 low over the opposite horizon) and toward a moon's glow. A moon near the zenith brightens the reference with it, so the delay shrinks while it stands there.
- **The floor** (the review's finding 1). The sky-view LUT is RGBA16F: below 6.1e-5 a channel moves in steps of 2^-24 (5.96e-8), 4.3e-8 of luminance in green, 1.3e-8 in red and 4.3e-9 in blue, and the calibration's readings are such sums (the zenith's 1.7e-8 at -12° is four blue steps). The luminances are compared above the larger of `SkyStarsGlowFloor` (1e-8) times the Sun's illuminance and `SkyStarsLutFloor` (2.4e-7, four such steps): one step moves a ratio by at most a quarter stop, a ray darker than that counts as dark as the zenith, and the floor is never 0, so a near-zero Sun gives no 0/0. Under a Sun of luminance below 24 the floor is the LUT's precision rather than a fraction of the Sun. The glow's delay ends where the glow falls under the floor.
- **The schedule** of the calibration's sky (luminance 5.74, so its floor is 2.4e-7), from its measured luminances: overhead from -6° to -12°; low over the opposite horizon by about -12°; 15° over the sunset by about -12° too, though later through the fade's middle (at -9° the ratio of 20 gives it a span of 11.2°); 3° over the sunset by about -14°. A brighter Sun keeps its glow above the floor longer: above luminance 24 the floor is its fraction, and the opposite horizon then ends about -13°. The progress grows with the Sun's depression at every measured direction and elevation, so no star fades out again as the sun sinks.
- **A Sun light that lights nothing** (none, or `Intensity` 0) brings no twilight: such a sky is lit by its Moon light alone, and its stars show as before.
- **Today's fade stays, as a factor.** Below -6° the sky's luminance is small against its 1/20 (at -6°, 3.3e-3 low over the sunset of the calibration's sky: 0.93), so in twilight it changes little; at night it is what dims the stars in a bright moon's glow, and keeping it renders every night byte for byte as before ("Nights stay as they are").

**Why not the view's adapted exposure.** Auto exposure meters the frame toward middle grey, so a sky that fills the view sits there at noon, at dusk and on a moonlit night alike, within `AutoExposureMinEV` and `AutoExposureMaxEV`: the sky's luminance against the exposure cannot tell a twilight from a night lifted by the exposure, and the game's night at `AutoExposureMaxEV` 12 (`Night-Exposure12.png`) would lose its stars. The adapted exposure is also the post stage's, computed after the Sky pass from the frames before; the Sky pass would read the last frame's, a history the sky keeps out of today, and a probe capture has none of its own. The Sun's elevation is the twilight's own measure, and the sky's luminance against its zenith follows its brightness as the viewer sees it, whatever the exposure.

### The cases

In `Tests/Source/Engine/Renderer/SkyLightingTests.cpp`, gpu, through the scene renderer (`RenderStarLight`: the luminance a render with `Stars` adds to the same render without stars, in `SceneColor`):
- "SkyPass: the stars stay hidden at sunset and through civil twilight and show across the night sky": low over the sunset, overhead and low over the opposite horizon (60° lenses), the sun on the horizon (the brief's moment) and 5.5° below, `Stars` 100: no star pixel. With the sun 30° below, `Stars` 1: 186, 238 and 180 star pixels in the three views (more than one in fifty, 81, is required); under a Sun light of `Intensity` 0 standing 30° up, the same.
- "SkyPass: the stars fade in through nautical twilight and later over the sunset's glow": the sun sets due north at the Sky's `Latitude` 45, so below 45° it lies on the meridian under the pole and the stars' frame is the same at every elevation; each view's starlight over the night's (the sun 30° below), over the night's star pixels, is the fade there. With the sun 9° down: 0.16 low over the sunset (8° up, a 12° lens), 0.49 overhead and 0.39 low over the opposite horizon (each required between 0.02 and 0.9, the glow under three quarters of either other); 13° down, just past the dark sky's end, 1 overhead (above 0.98 is required) and 0.91 over the glow (under 0.95); 20° down, every view holds all of it (1; above 0.98 is required).
- "SkyPass: under a dim Sun the dark sky's stars fade in evenly" (the review's finding 1): under a Sun light of `Intensity` 1 (luminance 0.96), 10° and 11° down, every star of the dark sky overhead (a 60° lens) and low over the opposite horizon (8° up, a 12° lens) holds one share of its night's starlight: 0.740 to 0.741 at 10°, 0.925 to 0.927 at 11° (a spread under 0.02 is required).
- **Both failed on main's shader** (`gpu-calibration-oldshader.log`, 3 test cases run: the two and the calibration, which is not committed): the first 6 checks (122, 238 and 180 star pixels in its three views at sunset; 186, 238 and 180, every star the night shows, at 5.5° down), the second 5 (the shares 0.997, 1.000 and 1.000 at 9° down, and the glow above three quarters of both others).

### Goldens

`Golden: SkyDay` is re-baselined, reviewed by eye (`skyday-dawn-dusk-before-after.png` in the scratch folder): its dawn (the sun 2° up) and dusk (1° up) tiles lose their stars, by design. Dawn: 3,189 pixels changed, 246 by more than 2/255, at most 25/255; dusk: 20,147 changed, 394 by more than 2/255, at most 28/255; the rest of those two tiles moves by at most 2/255, since automatic exposure meters a sky without stars. The morning, noon, afternoon and night tiles are byte for byte main's: the night's starfield does not change. `SkyOvercast`, `SkyProbes` and `CameraTargets` stay at 0/255; only the scenes of `GoldenSky.jsonl` and `GoldenCameraTargets.jsonl` hold a Sky, so no other golden draws the Sky pass.

### Documents

The look page's Sky recipe says when the stars show; `SkyComponent.h`'s comment names the rule. The `Stars` field's description ("faded by the sky's own brightness") stays true, so the references do not change. Nothing is deferred or accepted, so no Backlog row changes; the afterglow stays out (decision 1).

### Runs

2026-11-30, logs in `bin/Reviews/P10/scratch/p10s-stars/`:
- Debug and Release builds of Tests and the Editor: 0 warnings.
- gpu, Debug, filtered over every case that draws a Sky (`SkyPass*`, `SkyLighting*`, `Fog: with a Sky*`, `Fog: under a Sky*`, `ProbeRelight*`, `ProbeCapture*`, `LightingBake: a volume baked under a Sky*`, `TextureViews*`, `SceneRenderer: with a Sky*`), Vulkan 1.4 and 1.3: 44 passed each (`gpu-debug-final.log`), after the review's fixes.
- The proof on main's shader: above (`gpu-calibration-oldshader.log`).
- golden, Release, `Golden: Sky*` and `Golden: CameraTargets*`: `SkyDay` differed as above (`golden-1.log`); `--update-golden --filter "Golden: SkyDay"` wrote it alone, reviewed against main's image tile by tile; then 4 of 4 matched, the other three at 0/255 (`golden-2.log`).
- unit, Debug, filtered (`DocExamples*`, `SkyAtmosphere*`, `SkyExtraction*`, `RenderingRegistration*`, `Shaders*`, `GoldenScene*`, `SkyLighting: without a Sun*`, `BuiltinComponents*`): 53 passed (`unit-1.log`). The unfiltered unit suite did not run: no shared C++ code behaves differently (the change is the Sky pass's shader, two gpu cases, a golden, a header comment and documents).
- The engine assets' bake (the Release editor, `--renderer vulkan`), then `Scaffold.py --check`, under one GPU hold: passed, the scaffolds reproduce FeatureTest byte for byte outside `Library/`, so `SkyProbes`' committed bake, whose reflection probe captures the Sky at noon, is unchanged (`scaffold-check-1.log`).
- `GenerateDocs.py --config Debug --check` (23 references), `Format.py --check`, and `Lint.py` on the whole tree as the last check (0 findings, `lint-2.log`): passed.
- The commit-review pass: 5 findings, all fixed (the fade case rendered each view's night twice; its views' names printed as pointers by doctest; two count locals named like the helper's renders; two of this record's figures), then the runs above.

### The review's fixes

The lead's review of `dde50544` (`bin/Reviews/P10/p10s-stars-review.md`: 0 blocker, 0 major, 2 minor, 3 nit), fixed in one pass with the lead's decisions on its follow-ups:
- **Finding 1, the floor.** `darkest` is `max(SkyStarsGlowFloor × sunLuminance, SkyStarsLutFloor)`, `SkyStarsLutFloor` 2.4e-7, four of the LUT's smallest steps ("The floor" above, corrected). The relative floor alone let a dim Sun's LUT rounding into the ratio: under a Sun of `Intensity` 1, 10° and 11° down, low over the opposite horizon, where the LUT holds a few steps more than at the zenith, the ratio followed the rounding, so neighbouring stars took different spans (the new case: from 0.32 to 0.74 of their starlight at 10°, 0.55 to 0.93 at 11°, on `dde50544`'s shader). A near-zero Sun can no longer make the ratio 0/0. Nothing the record measured at -9° moves (0.156, 0.494 and 0.391, as before), and the schedule above is corrected for it.
- **Finding 2, the fade's end.** The fade case renders 13° down too (above), and the dim Sun's case is new. Each new check fails on a variant of the shader and passes on the fix (`variant-proofs-2.log`, `gpu-variant2-*.log`, 2 test cases each, Vulkan 1.4):
  - `darkest` 0 (no floor): the dim case fails, its shares from 0.31 to 0.74 at 10° and 0.45 to 0.93 at 11°; 1 of the 2 cases failed;
  - the relative floor alone (`dde50544`'s): the dim case fails as in finding 1; 1 of 2 failed;
  - `SkyStarsDarkSpan` 8 (the dark sky's end at -14°): the fade case fails, 0.957 overhead at 13° down; 1 of 2 failed;
  - the fix: both pass.

  Without the floor the fade case's own checks hold (at 13° down overhead reads 1 and the glow 0.62), so the dim case is the one that guards the floor: there the LUT holds the dark sky in a few steps.
- **Finding 3, the documents.** The look page says that overhead is full by 12° below, the dark horizon by 12° to 13°, and that a bright moon delays the stars only while it stands well below the zenith; `SkyComponent.h`'s comment says overhead by 12 degrees, later toward a bright horizon, every star by 18; the reference bullet above names the moon near the zenith.
- **Finding 4, the helpers.** `MakeSkyViewDirection` and `RenderStarLight` are `static` in the file's unnamed namespace, after `MakeSkySnapshot` (CodeStyle §14).
- **Finding 5, the logs.** Release Tests is rebuilt on the final source (`build-release-3.log`), the touched cases rerun in Release and Debug, and `Format.py --check` passes on the final tree (`format-check-2.log`).
- **The zenith's azimuth** (the lead's decision on the review's first follow-up). `GetSkyViewLutUv` (`Common/Atmosphere.slang`) takes the middle column for a direction with x and z both zero, whose azimuth SPIR-V's `Atan2(0, -0)` leaves undefined; every texel of the LUT's first and last rows holds that one direction, so any column is right. That covers `GetStarsTwilight`'s zenith lookup and M45's two older ones (`EvaluateClouds` and `EvaluateSkyGround`). No case isolates it on this device: nvidia-62x returns a finite angle there, and the top row's texels are equal, so the guarded and unguarded lookups read the same value; the existing cases and goldens confirm it (the -9° shares unchanged, the four sky goldens byte for byte).
- **Two limits accepted** (the lead's decision): a camera high in or above the atmosphere shows no star while the Sun stands above -6°, and `Overcast` does not dim the stars; both are `Docs/Backlog.md` §6 rows.
- **Decision 4's runs** (the lead's decision): the golden suite runs at one API (`Test.py` has no golden `--vulkan-api`), so decision 4 now asks for gpu runs at both caps and golden runs at the suite's.

Runs of the fixes (2026-11-30, logs in `bin/Reviews/P10/scratch/p10s-stars/`):
- Debug and Release builds of Tests, and the Debug editor: 0 warnings (`build-debug-8.log`, `build-release-3.log`, `build-debug-editor-2.log`).
- gpu, Debug, the same filter over every case that draws a Sky, now 45 cases, Vulkan 1.4 and 1.3: 45 passed each (`gpu-debug-final-2.log`).
- gpu, Release, the three star cases, Vulkan 1.4 and 1.3: 3 passed each (`gpu-release-stars.log`).
- The variant proofs: finding 2's list.
- golden, Release, `Golden: Sky*` and `Golden: CameraTargets*`: 4 of 4 matched, each at 0/255, so neither the floor nor the zenith's guard moves an image (`golden-3.log`).
- unit, Debug, filtered as before: 53 passed (`unit-2.log`).
- `Scaffold.py --check` is not run again: no FeatureTest input changed; the floor acts only between -6° and -18°, where no committed bake's Sun stands (`SkyProbes` bakes at noon); and the zenith's guard reads the same value here, as the byte-identical sky goldens, whose clouds and ground make those lookups, show.
- `GenerateDocs.py --config Debug --check` (23 references, `gendocs-check-2.log`), `Format.py --check` (`format-check-2.log`), and `Lint.py` on the whole tree as the last check (0 findings, `lint-3.log`): passed.

## The p10s-perf record

Item 3, on `setup/p10s-perf` from main `8338a426`. The experiments' logs, per-sample rows and clock logs are in `bin/Reviews/P10/scratch/p10s-perf/exp/` (`experiment.py` runs `Perf.py` with each GPU sample's rows recorded and nvidia-smi logging the clocks, a read-only query).

**What the code did.** A look sample was one rendered lockstep tick, then `stats.get`. Two things made its GPU time follow the GPU's power state:
- **The sample was not the tick's frame.** `stats.get`'s GPU times trail the frame it reports by the frames in flight (`FramesInFlight` 2; `frame` less `gpuFrame` was 2 in every one of the experiments' 1,048 samples), and frames advance by 2 a one-tick sample (the tick's frame and one throttled frame of the paused session), so a one-tick step's sample is the tick frame of the call before it, which follows the idle gap of the RPC round trips and a throttled frame of the paused session (the turning sky's one-tick samples all timed `ProbeRelight`, which a paused frame does not record). The GPU idles before such a frame, and drops to P8 (memory at 405 MHz) unless the scene's own frames keep it busy.
- **The scenes leave the GPU mostly idle.** The light scenes (the fog's, the SSR floor, the sky's cove) cost 0.2 to 1.1 ms of GPU in a frame of about 5 ms, and the forest's frame costs about 89 ms of CPU a tick (6,000 dynamic entities) for 0.9 to 1.9 ms of GPU, so the driver keeps them at P5 or P8 under any sampling; the water, the mirrors and the minimap reach P4.

**The choice: both.**
- **Sustained load.** A GPU sample is a `play.step` of `LOOK_SAMPLE_TICKS` (8) rendered ticks, then `stats.get`: its frames follow each other without the throttled frames' wait, and the GPU times are of a frame of the run, two before its last. `LOOK_SAMPLES` doubles to 32, so more of them meet the working state. The foliage part's samples were already the last of 30 rendered ticks a call.
- **A fixed-cost reference row with every sample.** Each sample carries its frame's `Bloom` row (`Lib/perf.py`'s `GPU_REFERENCE_PASS`): the bloom chain of the 1920 x 1080 scene colour, the same work in every scene. Its readings separate the states: 0.055 to 0.066 ms in the fast samples of every scene, 0.12 to 0.14 ms at P5 and 0.18 to 0.6 ms at P8, against `Tonemap`'s 0.045 ms fast and 0.054 ms at P5, too close to tell apart. The fog's scene turns its bloom on in the open scene, unsaved (bloom runs after the passes fog reaches). After every part has run, the reference's fast value is the 10th percentile (nearest rank, `GPU_FAST_PERCENTILE`) of its readings in the capture; a sample whose reference reads above 1.5 times it (`GPU_SLOW_RATIO`) was taken in a slow state and is dropped, and a metric is the median of its kept samples when at least half of them were kept (`GPU_MIN_KEPT_FRACTION`). Otherwise it is the median of all its samples, flagged with a warning and its reason, so the step is a warning. The fog's cost judges its two sets jointly: it is the working state's only when each set is and their kept samples' `Bloom` medians lie within a tenth of the fast value of each other (`GPU_SAME_STATE_TOLERANCE`), so its difference is of samples in one state. (The first commit took the lowest reading and 4 kept samples; the review's findings 2, 3 and 5, below.)
- **Why both.** Neither alone fixes the state on this laptop (nvidia-62x). The runs of ticks bring the cove's still sky to P4 (15 and 8 of 16 samples kept where one-tick samples kept none), but a long run meets the GPU's sustained-load clocks, which the laptop lowers while the busy CPU shares its power: in runs of 16 ticks the water's frames at P4 read `Bloom` 0.08 to 0.10 ms and `water/Ocean/gpuMs` 0.67 to 0.73 ms, against 0.06 and 0.589 ms after a short idle. So the runs stay short and the reference keeps only the frames near the fastest, and a sample of another state is detected rather than averaged in. The kept medians of the water, the mirrors, the skies, the forest and the minimap agree within about 15 % between the runs below, whatever their sampling; the SSR floor's did not (`ssr/Floor8of35/gpuMs` 0.147 ms over 4 samples near the limit, 0.078 ms over 28 near the fastest), so a metric with few kept samples is the first to compare again.
- **The sky.** `sky/Turning/gpuMs`'s samples stay the ticks that regenerate the sky's light and relight the volume: every tick of a run turns the sun, and a sample counts only when its frame timed the `ProbeRelight` row (`SKY_TURNING_REQUIRED`), which a frame records only when it relights as long as the view holds no `ReflectionProbe` (whose relit intensities a view records in that row every frame; the cove holds none, which a case checks). The turner turns the sun's azimuth, a quarter of a degree a tick about the world's up axis at its fixed 40° of elevation (`Rotate(vector.create(0, 0.25, 0), "World")`), so every sample is of the same daytime sky: it turned the sun about its own X axis, which M45's 24 ticks kept in daylight (40° to about 34° up), but the 264 ticks of the new sampling swept from 40° up to about 26° below the horizon, and the night's regeneration costs more at the same `Bloom` (the review's finding 1). The still sky's cove no longer drifts its clouds (`CloudSpeed` 0): drifting clouds regenerate the sky's light every `SkyCloudLightingStep` (1 s) of simulation time, which the 256 ticks of 32 samples would meet.
- **The minimap.** Its GPU samples were the `TextureView0` zones of a 64-frame `profiler.capture` of a running session, throttled to the fixed rate, so they met the idle state too (0.63 to 1.45 ms in phase 9's runs). At its `UpdateInterval` 4 no `stats.get` read has both its frame and the frame two behind render the minimap, so its GPU samples now run with the target's `UpdateInterval` 1 in the open scene, unsaved (a render costs the same at any interval), and keep only frames that timed its row. Its CPU metric's reads come first, at interval 4 (they check that the view skipped renders), and the interval goes back to 4 after the GPU samples for the departure-1 measurement.
- **The output.** After the parts, `Perf.py` prints the reference's fast value and limit, then per GPU metric its median, the samples it kept and their `Bloom` median, flagged when it kept too few. `Perf.json` (format version 2) holds the same in `gpuState`: the reference's pass, fast value and limit, and per GPU metric its samples, kept samples, reference median and whether it is the working state's.

**The experiments** (`Perf.py --only look` on main `8338a426`'s Release editor, the kept medians at the 1.5 limit; "flagged" with the kept samples of all; other builders' builds and gpu runs shared the machine):

| Metric | 1 tick, 16 samples | 8 ticks, 16 | 16 ticks, 16 | 8 ticks, 32 (the change) |
|---|---|---|---|---|
| `water/Ocean/gpuMs` | 0.589 (6 of 16) | 0.589 (5) | flagged (2) | 0.623 (32 of 32) |
| `reflections/Mirrors3/gpuMs` | 0.188 (11) | 0.191 (5) | 0.212 (12) | 0.195 (14) |
| `sky/Static/gpuMs` | flagged (0) | 0.078 (15) | 0.077 (8) | flagged (1) |
| `sky/Turning/gpuMs` | flagged (0) | 0.202 (14) | 0.208 (13) | 0.216 (15) |
| `water/Underwater/gpuMs` | 0.251 (16) | 0.227 (5) | 0.226 (4) | 0.256 (28) |
| `lod/Forest/gpuMs` | flagged (0) | flagged (0) | 0.492 (13) | 0.504 (9) |
| `cameraTarget/Minimap256/gpuMs` | 0.687 (16) | 0.708 (8) | flagged (3) | 0.772 (30) |
| `foliage/Landfall26k/gpuMs` | | | | 0.316 (5 of 8) |
| `ssr/Floor8of35/gpuMs` | flagged (0) | flagged (0) | 0.147 (4) | 0.078 (28) |
| `fog/Fog/gpuCostMs` | flagged (11 of 32) | -0.010 (20 of 32) | flagged (0) | flagged (33 of 64) |

The flagged metrics read about 2 to 4 times their kept values (the forest 0.95 to 1.01 ms at P8, the still sky 0.16 to 0.18 ms, the SSR floor 0.31 to 0.32 ms, the water 2.5 ms in the one-tick run's P8 majority). The fog's cost is within the noise either way (-0.04 to 0.05 ms); it is flagged when one of its two sets, with the Fog and without it, kept fewer than 4.

**The limit.** A scene whose frames leave the GPU mostly idle (the forest's CPU-bound frame; the fog's, the SSR floor's and the still sky's light ones) reaches the working state only in some runs, so its metric is flagged in others: `Docs/Backlog.md` §6's row, which replaces the Perf.py row this item closes. Keeping the GPU in its working state for them (NVIDIA's "Prefer maximum performance" for `Editor.exe`, or a fixed clock) is the owner's machine setting, which this item does not change.

**The cases** (`Tests/Automation/test_perf.py`, no GPU):
- "a slow-state sample is detected on recorded traces": the lead's investigation's run land-1, the water's 16 single-tick samples with their `Bloom` rows, six reading 0.06 ms and ten 0.58 ms (the clock log showed P4 and P8): the ten are detected and dropped, and the kept median is 0.580 ms where the all-sample median was over 2.4 ms (with six kept, under half, the metric is flagged after the review); the still sky's eight samples, all at P8, are flagged.
- "the working state rule needs a reference reading and enough kept samples": the limit's edge, a frame without the row, a capture without a reading, and the kept share (after the review, below).
- "a GPU sample is the frame of a run of rendered ticks with its reference": each sample's `play.step` is `LOOK_SAMPLE_TICKS` rendered ticks, more than the two frames in flight; a turning sky's sample comes only from a frame that timed `ProbeRelight`.
- "the capture judges its GPU metrics once every part has run": the fast value over every metric's samples, kept medians, the fog's cost from its kept sets, the flagged metric's warning and reason, `gpuState` (with its kept fraction and ratio) round-tripping through `Perf.json`, and a capture without a reference reading.
- "the minimap's GPU samples render it every frame then restore its interval".
- Changed: the look metrics' tests give their fixed samples references and judge them at the capture's end; the fog's records its bloom turned on; the still sky's checks its clouds do not drift; `Perf.json`'s malformed documents include `gpuState`'s.

**Files.** `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `Tests/Automation/test_perf.py`, `Docs/Architecture.md` (`Perf.py`'s row in §2), `Docs/Backlog.md` §6. No engine code, shader, golden, hash or replay changes.

**After the review** (`bin/Reviews/P10/p10s-perf-review.md`: 1 major, 4 minor, 6 nits, all fixed in one pass):
- **The turning sky (finding 1, major).** The turner turns the sun's azimuth at its fixed elevation (the sky bullet above). "the sky costs sum the sky rows of a cove with a relightable volume" checks the turner's axis and the Sun's 40° of elevation. The experiments' `sky/Turning/gpuMs` values (0.20 to 0.22 ms) were of mostly daytime samples, and the measure gives the turning sky's value at one elevation.
- **The working rule (finding 2).** A metric is the working state's only when at least half its samples are kept (16 of 32 in the look part, 4 of 8 in the foliage part), not 4. `gpuState` records per metric its kept fraction (`keptFraction`), its reference median as a ratio of the fast value (`referenceRatio`, so a metric whose kept samples sit near the limit shows it) and the reason it is flagged (`reason`), and the output prints the ratio. Under this rule the experiments' "flagged" cells would also hold the cells that kept fewer than half: the 1-tick water (6 of 16), the 8-tick water, mirrors and underwater (5 of 16), the 16-tick underwater and SSR floor (4 of 16 each) and the chosen sampling's mirrors, turning sky and forest (14, 15 and 9 of 32). Case "the working state rule needs a reference reading and enough kept samples": half kept is working, with its ratio 1.45 at the limit's edge; one fewer is flagged with its reason; c16's recorded SSR floor (4 of 16, three at the edge) is flagged.
- **The fog's cost (finding 3).** Judged on its two sets jointly (the rule above); its warning names the two sets' kept counts or their different states rather than "a slow state's". Case "a cost is the working state's only when its two sets are in one state": b8's recorded sets (16 of 16 kept with the Fog, 7 of 16 without) are flagged with both counts named; two whole sets at `Bloom` 0.055 and 0.072 ms are flagged as in different states; sets in one state give the kept samples' difference.
- **The measure (finding 4).** The lead's decision, in item 3's measure text above (with its second amendment after the measure: under 0.15 ms, within 0.04 ms): 15 % for every metric working in both runs, flagged metrics listed with their reasons and not compared, the fog's cost within 0.02 ms, and the records compared when working.
- **The fast value (finding 5).** The 10th percentile of the capture's readings, not the lowest, so one unusual reading cannot set the limit; a capture without the look part (whose sea and minimap give the fast state's readings) warns that it judges its state within itself alone. Cases "the fast value is a low percentile that one unusual reading cannot set" and "a capture without the look part warns that it judges its state alone". The recorded water trace's fast value becomes 0.0601 ms (the third lowest of 24), and its six kept samples, under half, flag it.
- **The record's wording (findings 6 to 8).** What a one-tick sample measured (the tick frame of the call before), the minimap's interval order, and the Backlog row's runs (8 ticks in the look part, 30 in the foliage part).
- **The `ProbeRelight` filter (finding 9).** Its condition is named in `SKY_TURNING_REQUIRED`'s comment, the module docstring and the sky bullet above, and the sky case checks that the cove holds no `ReflectionProbe`.
- **`_check_gpu_state` (finding 10).** It checks that `samples` and `kept` are counts with `kept` at most `samples`, that `keptFraction` is a number, `referenceMedianMs` and `referenceRatio` a number or null, `working` a bool and `reason` null or text; `test_perf.py`'s malformed documents hold one of each.
- **The trailer's runs (finding 11).** The `test_hardening` perf-step case is run and logged (`bin/Reviews/P10/scratch/p10s-perf/test_hardening-perf-step.log`).

**The measure** (main `b104b2ee` with p10s-firstuse and p10s-stars, merged as `d30719c4`; the Release editor rebuilt; `Perf.py --config Release` with every part; logs, captures and the editors' CPU use every minute in `bin/Reviews/P10/scratch/p10s-perf/`: `measure-run<n>.log`, `.json`, `-machine.log`, `editor-watch.log`, `measure-attempt<n>.txt`). The lead had the measure run without waiting for an idle machine, and an idle pair run if load alone failed the rule. Two attempts:
- **Attempt 1, beside a busy game editor.** Run 1 (04:52 to 05:04 UTC): a game session's editor ran, pid 26984, `Editor.exe --automation --renderer none --headless` under the MCP bridge `Tools/MCP/run.py` (pid 32796), using one CPU core throughout (20.0 to 20.7 CPU seconds in each 20 s sample) until it closed at about 05:02, so during the look part; no machine lock was held when the run began (gate, GPU and build free). Run 2 (05:08 to 05:20): it waited 273 s for the GPU lock that the Skerries bridge held for a rendering editor (pid 43680), which closed before the run began; no other editor ran during it.
- **Attempt 2, idle.** Run 3 (05:20 to 05:33): no other editor and no lock. Run 4 (05:33 to 05:45): it waited 10 s for a Skerries `Export.py`'s GPU lock; no other editor ran during it. No other process held a GPU lock or ran an editor beside either run.

| GPU metric | run 1 | run 2 | run 3 | run 4 | the rule |
|---|---|---|---|---|---|
| `water/Ocean/gpuMs` | 0.633 | 0.607 | 0.610 | 0.605 | agree (4.3 %, 0.8 %); record 0.589: +3 to +8 % |
| `reflections/Mirrors3/gpuMs` | 0.195 | 0.188 | 0.193 | 0.192 | agree (3.7 %, 0.4 %); record 0.188: 0 to +4 % |
| `sky/Static/gpuMs` | 0.091 | 0.073 | 0.109 | 0.074 | agree under 0.15 ms (0.018 and 0.035 ms apart, within 0.04 ms; 24.5 % and 48.2 % relatively); record 0.075: runs 2 and 4 -2 %, runs 1 and 3 +22 % and +46 % |
| `sky/Turning/gpuMs` | 0.209 | 0.205 | 0.210 | 0.204 | agree (2.2 %, 2.8 %); the new reference, below |
| `lod/Forest/gpuMs` | 0.457 | 0.476 | 0.461 | 0.510 | agree (4.3 %, 10.5 %) |
| `water/Underwater/gpuMs` | 0.236 | 0.227 | 0.228 | 0.228 | agree (4.0 %, 0.1 %) |
| `cameraTarget/Minimap256/gpuMs` | 0.790 | 0.724 | 0.693 | 0.759 | agree (9.2 %, 9.5 %); over its 0.5 ms budget |
| `foliage/Landfall26k/gpuMs` | 0.276 | 0.277 | 0.269 | 0.279 | agree (0.4 %, 3.7 %) |
| `ssr/Floor0of35/gpuMs` | 0.034 | 0.034 | 0.034 | 0.034 | agree |
| `ssr/Floor8of35/gpuMs` | 0.075 | 0.075 | 0.075 | 0.074 | agree |
| `ssr/Floor35of35/gpuMs` | 0.125 | 0.125 | 0.124 | 0.125 | agree |
| `ssr/Floor8of35Half/gpuMs` | 0.060 | 0.060 | 0.060 | 0.060 | agree |
| `fog/Fog/gpuCostMs` | 0.0036 | 0.0037 | 0.0035 | 0.0035 | agree (0.0001 and 0.0000 ms apart, within 0.02 ms) |

- **The state.** Every GPU metric was working in all four runs: each kept at least 29 of its 32 samples (the foliage 6 or 7 of 8, the fog 64 of 64), at a `Bloom` median 1.00 to 1.14 times the fast value, which read 0.0559 to 0.0564 ms in the four runs. No metric was flagged, so none is listed with a reason. The busy core beside run 1 flagged nothing.
- **The result.** In both attempts the amended rule holds for every GPU metric. Under the first amendment's 15 % alone `sky/Static/gpuMs` disagreed in both, in the idle pair too, so load did not cause it; the lead then accepted its range (no second reference) and amended the measure: a metric whose medians stay under 0.15 ms agrees within 0.04 ms, and `sky/Static/gpuMs` passes in both attempts (0.091 against 0.073 ms, 0.018 ms apart, and 0.109 against 0.074 ms, 0.035 ms apart). The detail: it read 0.073 and 0.074 ms in runs 2 and 4 (M45's 0.075 ms) and 0.091 and 0.109 ms in runs 1 and 3, every time with 30 to 32 of 32 samples at a `Bloom` median 1.02 or 1.03 times the fast value. Two look-only runs with each sample's rows kept (`exp/detail-e1.json`, `exp/detail-e2.json`, `experiment.py`, after the measure) read 0.085 and 0.081 ms, the `Sky` row 0.070 to 0.073 ms of it, `SkyLuts` 0.004 and `SkyIbl` 0.008, steady sample to sample. So the still sky moves between runs as a whole, by up to half, in a state `Bloom` reads as fast. `Bloom` is a memory-bound pass that follows the memory clock (P4 against P8), and the still sky is the lightest frame of the capture, an ALU-bound sky pass over half the view, so the likely cause is the graphics clock, which this laptop sets per run and `Bloom` does not see. Nothing was tuned: `Docs/Backlog.md` §6's limit row names it, and `sky/Static/gpuMs` is compared with M45's record only as a range (0.073 to 0.109 ms, within its 0.3 ms budget either way). A second reference that follows the graphics clock would add machinery for a metric that cannot matter at this size, so there is none (the lead's decision).
- **The records.** `water/Ocean/gpuMs` reads 0.605 to 0.633 ms against M47's 0.589 (+3 to +8 %), `reflections/Mirrors3/gpuMs` 0.188 to 0.195 ms against M42's 0.188 (0 to +4 %), both within the 15 % spread; `sky/Static/gpuMs` as above.
- **The turning sky's new reference.** At its fixed 40° elevation, `sky/Turning/gpuMs` reads 0.209 ms in run 1, its first value and its new reference (0.204 to 0.210 ms over the four runs). It is not compared with M45's figure (0.362 ms), whose samples swept the sun through daylight in a mix of power states.
- **The minimap.** `cameraTarget/Minimap256/gpuMs` reads 0.69 to 0.79 ms in the working state, over its 0.5 ms budget: M52's row in `Docs/Backlog.md` §6 states it, warning-only as before.
- **Other warnings, not GPU metrics:** `subScenes/Activate1500/tickMs` 16.46 to 16.87 ms (its row at M50's 17.20 ms), `foliage/Landfall26k/cpuMs` 1.36 to 1.42 ms (M49's row), and run 3's `playCopy/1000Entities` 36.08 ms (§3's row; the other runs 11.7 to 13.2 ms).

## Before phase 10 forks

- [x] Items 1 to 3 landed on main, each reviewed and its findings fixed: `p10s-firstuse` (`61a8575c`), `p10s-stars` (`b104b2ee`) and `p10s-perf` (`4b14e735`), last on the merged tree.
- [x] The Skerries session told through the product owner what landed (item 1 for S03): `bin/Reviews/P10/relay-setup.md`, given to the product owner on 2026-12-01 with phase 9's relay.
