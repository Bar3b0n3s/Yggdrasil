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
     - the two runs agree within 15 % for every GPU metric marked working in both runs;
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
  - filtered gpu and golden runs at Vulkan 1.4 and 1.3;
  - `test_perf.py`;
  - `Lint.py`, `Format.py --check` and `GenerateDocs.py --check`.
- **The gate.** No `PreCommit.py`. Main is not pushed until phase 10's gate passes on a tree that holds this setup.
- **The version** stays 0.10.0.
- **Relay.** The game sessions hear of item 1 through the product owner, with phase 9's relay or after this setup lands.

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
- **The measure (finding 4).** The lead's decision, in item 3's measure text above: 15 % for every metric working in both runs, flagged metrics listed with their reasons and not compared, the fog's cost within 0.02 ms, and the records compared when working.
- **The fast value (finding 5).** The 10th percentile of the capture's readings, not the lowest, so one unusual reading cannot set the limit; a capture without the look part (whose sea and minimap give the fast state's readings) warns that it judges its state within itself alone. Cases "the fast value is a low percentile that one unusual reading cannot set" and "a capture without the look part warns that it judges its state alone". The recorded water trace's fast value becomes 0.0601 ms (the third lowest of 24), and its six kept samples, under half, flag it.
- **The record's wording (findings 6 to 8).** What a one-tick sample measured (the tick frame of the call before), the minimap's interval order, and the Backlog row's runs (8 ticks in the look part, 30 in the foliage part).
- **The `ProbeRelight` filter (finding 9).** Its condition is named in `SKY_TURNING_REQUIRED`'s comment, the module docstring and the sky bullet above, and the sky case checks that the cove holds no `ReflectionProbe`.
- **`_check_gpu_state` (finding 10).** It checks that `samples` and `kept` are counts with `kept` at most `samples`, that `keptFraction` is a number, `referenceMedianMs` and `referenceRatio` a number or null, `working` a bool and `reason` null or text; `test_perf.py`'s malformed documents hold one of each.
- **The trailer's runs (finding 11).** The `test_hardening` perf-step case is run and logged (`bin/Reviews/P10/scratch/p10s-perf/test_hardening-perf-step.log`).

## Before phase 10 forks

- [ ] Items 1 to 3 landed on main, each reviewed and its findings fixed: `p10s-firstuse`, `p10s-stars` and `p10s-perf`, last on the merged tree.
- [ ] The Skerries session told through the product owner what landed (item 1 for S03).
