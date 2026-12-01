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
   - **The measure:** one run of `Perf.py --config Release` with every part, on an idle machine, twice. The two runs' GPU medians agree within 15 %, and the water, mirror and sky metrics read their milestones' records (0.589, 0.188 and 0.075 ms) within that spread. The record holds the values.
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
  - filtered gpu and golden runs at Vulkan 1.4 and 1.3;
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

## Before phase 10 forks

- [ ] Items 1 to 3 landed on main, each reviewed and its findings fixed: `p10s-firstuse`, `p10s-stars` and `p10s-perf`, last on the merged tree.
- [ ] The Skerries session told through the product owner what landed (item 1 for S03).
