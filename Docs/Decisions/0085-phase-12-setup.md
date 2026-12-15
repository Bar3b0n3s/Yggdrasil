# 0085 — Phase 12's setup: a file change and its provenance as one step, and the hardened gate's tooling

- **Status:** accepted. This is the lead's setup before phase 12 forks, which follows the product owner's go-ahead for phase 12 (2026-12-08). It holds a defect the Skerries session found and the tooling the program's one hardened gate needs. It holds no feature.
  - **The record:** each slot's builder records what it built in a section of its own ("The <slot> record"), placed before "Before phase 12 forks".
  - **Amended** 2026-12-09, at phase 12's landing: the soak reads an editor subject's script heap every 25 ticks, and FeatureTest's SubScenes journal keeps 8 entries; and 2026-12-10, after the hardened gate: the fuzz step's timeout is its budget ("The landing's amendment"); and 2026-12-14: a shard or run that ends without its report, or early with one, names the cases it never reached (decision 1, item 3).
- **Date:** 2026-12-08.
- **Decided by:** the lead.
- **Base:** main `eedf519b`, engine 0.12.0, phase 11's gated tree.
- **Authority:**
  - `Docs/Decisions/0060-skerries-engine-program.md`, the program. This is phase 12's setup, as ADR 0079 was phase 11's.
  - `Docs/Decisions/0051-gates-in-proportion.md`: changes straight to main run their targeted checks.
  - `Docs/Decisions/0023-verification-without-duplicate-work.md`.
  - `Docs/Decisions/0039-script-budget-cpu-time.md` decision 5 (the suites' bounds, amended 2026-11-25 and 2026-12-08).
- **The briefs:** `Projects/Skerries/Design/EngineTasks/` S20 ("Found building S09's mix (2026-12-07)"), and the README's findings of 2026-12-07 and 2026-12-08 for S05, S06 and S12.

## Context

The briefs re-listed at phase 12's start (ADR 0060 decision 7) hold four findings that phase 11's planning had not placed:

1. **S20: `asset.delete` can move an asset without recording it.** In the game, deleting a scene moved it to `Library/Trash/`, then failed with `Io: cannot replace .../Automation/Provenance.json: Access is denied`. The scene was gone, its `.meta` stayed behind, and the provenance on disk still held the scene's entry, so the audit failed (`entry-dangling`). The code explains it:
   - **The move reports a failure after it happened.** `EditorContext::MoveProjectFile` (`Editor/Source/EditorCore/EditorContext.cpp:823-830`) moves the file through the asset writer. The write observer (`:700-728`) then applies the move to the in-memory record and saves it, and the call returns that save's failure (`ProvenanceErrorScope::Take`, `:104-111`). `WriteProjectFile` (`:2295-2307`) and `RemoveProjectFile` (`:832-869`) do the same.
   - **The rollback skips the moved file.** `Utils::ApplyAssetFileMoves` (`Editor/Source/EditorCore/Private/AssetFileMoves.cpp:29-56`) moves back only the moves before the one that failed (`:44-49`). A failed call is taken as having moved nothing. So the scene's own move stays in the trash, the `.meta`'s move never runs, and the command never reaches the undo stack.
   - **The in-memory record runs ahead of the disk.** The record holds the change the file on disk lacks until a later save succeeds.
   - **Why the save fails.** `ProvenanceRecorder::Save` (`Editor/Source/EditorCore/Automation/ProvenanceRecorder.cpp:204-213`) writes through `VirtualFileSystem::WriteFileAtomic`. On Windows its rename cannot replace a file that another process holds open without `FILE_SHARE_DELETE`, as Python's `open()`, an indexer or a scanner does (`Engine/Source/Engine/Platform/PublishedFile.h:15-22`).
2. **S06: the physics scene is composed again every tick on Landfall.** `PhysicsSystem::Rebuild` and `ScriptEngine::RebuildSceneLookup` run in every fixed step there, though no entity is made, destroyed, reparented or turned on or off. That is 0.5 and 0.23 ms in Release, and 15 and 4.8 ms in Debug.
3. **S05: terrain shadows draw five times the view's triangles per chunk.** That is 628 triangles per chunk against 119 at Kettle Gorge, about 0.31 ms of GPU.
4. **S12: nothing says a limb's goal is out of reach.**

Phase 11's landing also left three items due before phase 12's hardened gate (`bin/Reviews/P11/landing-notes.md`; `Docs/Backlog.md` §3):

5. **The Debug unit suite runs in one Tests process.**
   - It took 3,257 s at phase 11's gate, which is why `Test.py`'s bound is 5,400 s and `CI.py`'s unit stage 5,700 s.
   - `Test.py --parallel N` exists since phase 8's setup (`Scripts/Lib/shards.py`), and the sanitized run uses it.
   - `CI.py`'s unit stage (`Scripts/CI.py:457-460`) and `PreCommit.py`'s tests step (`Scripts/PreCommit.py:154`) do not pass it. `Docs/Backlog.md` §3's row proposes it for this setup.
6. **A timed-out shard names only the last case it started** (`evaluate_shard`, `Scripts/Test.py:1278-1362`). Its later cases go unnamed, so a rerun cannot target them. Phase 11's builders worked round this with `--test-timeout-scale 3`.
7. **The hardening's bounds no longer hold the program's last gate.**
   - **The debug-heap step.** It bounds each API cap's run by 3,600 s, its half of `TIMEOUTS["debug-heap"]` 7,200 s (`Scripts/Hardening.py:207-208`, `:219-221`).
     - Phase 7's gate ran it at about 1.57 times the plain Debug gpu run: 3,925 s for both caps, against 2,504 s (ADR 0058, "The phase 7 gate").
     - Phase 11's plain run took 6,675 s for both caps, so a cap now needs about 5,300 s.
   - **The longest hardening run.** `longest_run_seconds` (`:1485-1491`) sums `TIMEOUTS`, which counts the soak at its 6,000 s floor.
     - The soak's own deadline grows with its subjects at 90 s each (`soak_timeout`, `:449-454`): about 13,050 s for phase 11's 145 scenes.
     - So `CI.py`'s 41,300 s bound on the hardening stage (`Scripts/CI.py:254-262`) no longer exceeds the longest run its steps allow. `Tests/Automation/test_hardening.py:339-346` checks that bound against the 6,000 s figure.

## Decisions

### 1. Scope

**In (this setup, straight to main before phase 12's milestones fork):**

1. **A file change and its provenance as one step (S20).**
   - **(a) The save retries a refused replace.** `ProvenanceRecorder::Save` retries a write that the platform refused with `PermissionDenied`.
     - The retry is bounded: a few attempts within about one second in all. That wait bounds a failure only, and the successful outcome never depends on how long anything takes. A reader in another process typically holds the file only for a moment.
     - Every other error fails at once.
   - **(b) A failed save undoes its change.**
     - When the record still cannot be saved, `WriteProjectFile`, `MoveProjectFile` and `RemoveProjectFile` undo their own file change:
       - a move is moved back;
       - a removed file is restored;
       - a written file gets its previous bytes back, or is removed if it was new.
     - The in-memory record returns to its entries before the call.
     - The call then fails with the provenance error.
     - Afterwards the project's files and its record, in memory and on disk, are as they were before the call.
     - The builder decides how a removal is kept undoable: for example, moved aside below `Library/` until the record is saved, then deleted.
   - **(c) Multi-file commands roll back whole.** `asset.delete`, `asset.move` and every other user of `ApplyAssetFileMoves` and `RevertAssetFileMoves` then roll back completely: a failed call has changed nothing, so the existing loops are right. A test proves it.
   - **(d) Writes outside the editor's calls.** The asset manager's own writes outside an `EditorContext` write-path call keep today's rule: a `.meta` written by an import's publication logs the failure, and the record is saved at the next write. The builder confirms that these cannot leave a file the record lacks after the next successful save.
   - **(e) Other platforms.** Windows is the platform where a reader blocks a rename. On Linux and macOS the retry never triggers, and (b) still holds for any save failure.
2. **The Debug unit suite in shards (item 5).**
   - **The commands.** `CI.py`'s and `PreCommit.py`'s Debug unit runs pass `--parallel N`. The Release run stays one process (352 s at phase 11's gate).
   - **N.**
     - It is at most half the logical CPUs.
     - It must fit in the available memory, at the plain Debug Tests process's measured peak with a margin, as `hardening.unit_process_count` sizes the sanitized run.
     - It never drops below 1.
     - The builder measures the peak and records it.
   - **The shards and the run's bound.**
     - The shards are sized from the costs that passing sharded Debug runs keep (`<git common dir>/test-costs/Unit-Debug.xml`).
     - `Test.py`'s `DEBUG_UNIT_TIMEOUT_SECONDS` (5,400 s) stays the run's bound, which the listing and the shards share.
   - **The CPU-time case.** The one CPU-time cost bound ("TestBindings: a suite registers its cap of long-named cases well within the callback budget") must still pass beside the other shards. The builder runs the sharded Debug suite three times on a quiet machine and records the case's margin. If it fails under the gate's own load, that is a finding the builder reports to the lead, never a skip.
   - **The papers.**
     - `PreCommit.py`'s one multi-suite `Test.py` call is split as `--parallel` requires (the unit suite only, `Scripts/Test.py:3238-3242`).
     - Backlog §3's row closes.
     - AGENTS.md's commands, the `build-and-test` skill and Architecture §15.8 say that the gates' Debug unit run is sharded.
3. **A timed-out shard names what it never ran (item 6).**
   - A shard ended by its timeout reports each case of its range that it never reached.
     - **Which cases:** those after the last case its log says it started, or the whole range when the log names none.
     - **Where they appear:** as error rows in the merged JUnit report and in the step's data (`notRun`).
     - **In the detail:** a count, and the first of them.
   - So a rerun can pass them to `--filter`, and a reader of the report sees every case without a result.
   - The run still fails. There is no automatic rerun.
4. **The hardened gate's bounds (item 7).**
   - **(a) The debug heap.** Each cap is bounded by `DEBUG_HEAP_FACTOR` times the plain Debug gpu run's own bound (`DEBUG_GPU_TIMEOUT_SECONDS`). The factor is 1.8: phase 7's measured 1.57, with a margin.
     - That gives 9,720 s per cap, and the step's `TIMEOUTS` entry is twice that.
     - The bound follows the plain run's bound from then on, so a later raise of one raises the other.
     - A Python test checks the relation.
   - **(b) The longest run.** `longest_run_seconds` counts the soak at its deadline for the committed subjects (`soak_timeout` over the soak's scene count), not at its 6,000 s floor.
     - `CI.py`'s bound on the hardening stage is derived from it with a margin, or raised above it.
     - `test_hardening.py` checks it for the committed subjects and for phase 12's expected about 155 (M64 and M65 add scenes).
   - **(c) The other steps.** The builder projects the ASan unit step (sharded since phase 8's setup), the fuzz step and the soak on the current tree, from their kept costs and from phase 7's measurements, and raises a bound whose projection passes 85 % of it.
     - Each raise is recorded here with its projection.
     - Nothing runs the full hardening: its one run is phase 12's last lander's `CI.py --milestone`.
   - **(d) The gate's length.** This record states the projected length of that gate, for the lead's announcement to the owner.

**Placed elsewhere:**
- **S06's every-tick recompose** goes to M65, which owns how islands enter the physics scene; the placement's 58.7 ms `PhysicsSystem::Rebuild` is the cost its design must cut. Its plan finds and fixes the change that marks the structure dirty, with a regression case, and makes the profiler or the stats name what triggered a recompose.
- **S05's shadow triangles** go to M64, which owns the renderer's passes in phase 12. Its plan decides the terrain shadow chunks' level against the view's.
- **S12's miss** goes to a `Docs/Backlog.md` §2 Animation row, with no milestone, as phase 11 did with S13's ride turn and S07's turned corners.

**Out:** a pipeline cache shared across a test process's devices (Backlog §3's row stays "to decide").

### 2. Slots and order

| Slot | Items | Size (sessions) | Touches |
|---|---|---|---|
| `p12s-prov` | 1 | ~1.5 | `EditorCore` (`EditorContext.cpp`, `Automation/ProvenanceRecorder.{h,cpp}`, `Private/AssetFileMoves.cpp`), its tests, `Tests/Source/Support/PlatformProbes.cpp` for a reader that holds a file open without sharing deletion, an automation test |
| `p12s-gate` | 2 to 4 | ~1.5 | `Scripts/Test.py`, `Lib/shards.py`, `CI.py`, `PreCommit.py`, `Hardening.py`, `Lib/hardening.py`, `Tests/Automation/test_test_script.py`, `test_hardening.py` and `test_ci.py`; AGENTS.md, the `build-and-test` skill, Architecture §15.8, `Docs/Backlog.md` §3 |

- **Each slot:**
  - is built in its own worktree from main;
  - gets one independent review, with every finding fixed;
  - runs the targeted checks ADR 0051 names;
  - is landed by the lead on main: `p12s-gate` first, then `p12s-prov`.
- **Phase 12's milestones fork from main once its plans land** (amended 2026-12-08: the slots own no file the milestones own beyond lines of `Docs/Backlog.md` and `Docs/Architecture.md`, so M64 and M65 fork at `8d61cd0e` and each merges main at its next green checkpoint after both slots land).

### 3. Tests

**`p12s-prov`:**
- "EditorContext: a move whose provenance cannot be saved is undone, and the record is unchanged in memory and on disk"; it fails today.
- "EditorContext: a write whose provenance cannot be saved restores the file's previous bytes".
- "EditorContext: a removal whose provenance cannot be saved restores the file".
- "AssetDeleteCommand: a delete whose provenance cannot be saved leaves the asset and its .meta in place and nothing on the undo stack"; it fails today.
- "ProvenanceRecorder: a save refused for a moment by a reader is retried and succeeds".
- A `test_assets.py` case, `asset.delete` while another process reads the provenance without sharing deletion, wherever a held-open reader is possible.

How the case holds the file open is the builder's choice: a probe in `PlatformProbes.cpp`, or a test hook on the recorder's write. No passing outcome may depend on timing.

**`p12s-gate`:**
- the CI and PreCommit commands carry `--parallel` with a computed N;
- a timed-out shard's unreached cases are named (a fake Tests binary, as the existing shard tests use);
- the debug-heap bound's relation;
- `longest_run_seconds` with the soak's deadline, and CI's bound above it.

### 4. Documents and the relay

- **`Docs/Backlog.md`:**
  - §2 gains S12's Animation row (this commit);
  - §3's single-process unit row closes, and its hardening row (`:247`) and its pipeline-creation row (`:255`) name the new bounds (`p12s-gate`).
- **Phase 12's relay** gives the Skerries session S20's answer:
  - the delete and its record are now one step;
  - a refused save is retried, and otherwise undone;
  - a delete half-made before this setup is mended as the brief did, from the trash.

## The p12s-gate record

Decision 1's items 2 to 4, and the perf step's bound that the lead added from phase 12's cross-check (its finding 2), built on `setup/p12s-gate` from main `abfef485`. Logs, probes and scripts are in `bin/Reviews/P12/scratch/p12s-gate/`.

### Item 2: the gates' Debug unit run in shards

- **The commands.**
  - `CI.py`'s unit stage passes `--parallel N` to the Debug run. The Release run stays one process (352 s at phase 11's gate).
  - `PreCommit.py`'s one `Test.py` call is split in two: a `unit` step (`--suite unit --config Debug --parallel N`), then the `tests` step (`--suite gpu,golden,feature,automation,games`), which runs whatever the unit step did.
  - **A correction to decision 1's wording.** `--parallel` did not require the split: `Test.py` only refuses it when the unit suite is not among the suites (`parse_arguments`), and it shards only the unit runs. The split was made anyway, for two reasons:
    - the unit suite gets a step and a bound of its own (5,700 s, as `CI.py`'s unit stage);
    - it runs without the GPU lock, which a `Test.py` run with a device suite takes from its first suite.
  - Both gates take N from one function, `Scripts/Lib/scripts.py`'s `unit_run_arguments`, the gates' shared module, which prints how it found N.
- **N.**
  - `gate_unit_processes(logical CPUs, available memory)` is `hardening.unit_process_count` at `DEBUG_UNIT_PEAK_PROCESS_BYTES` a process, the sanitized run's rule: max(1, min(CPUs // 2, 16, available // 1 GiB)).
  - When the available memory cannot be read, N is 1.
  - The machine is read as the run starts. On this machine (24 logical CPUs, 32 GB) N is 12 when 12 GiB are available. The gate lock frees no memory that processes outside the locks hold: the machine had 10.7, 13.2 and 12.9 GB available as the three runs below started, so N would have been 10, 12 and 12, and a gate may run 10 or 11 at a time.
- **The measured peak.**
  - `DEBUG_UNIT_PEAK_PROCESS_BYTES` is 1 GiB.
  - The largest peak of a plain Debug shard process in the three runs below was 471 MB of working set (`peakResidentBytes`, the system's own peak) and 452 MB of private memory (sampled every 2 s).
  - 1 GiB is about twice that. The margin is for the editors, exported Runtimes and Tests children the cases start, which a shard's own figures leave out.
- **The shards and the bound.**
  - The shards are sized from `<git common dir>/test-costs/Unit-Debug.xml`, which every passing sharded Debug run rewrites.
  - The runs are sized from the costs the last passing sharded Debug run of any checkout kept. Phase 12's builders run `--parallel 4`, so a gate may again be sized from costs measured at 4 at a time. At 12 at a time a case takes about twice that cost: run 1, sized from phase 11's builders' runs at 4 at a time, expected 3,472 s of work and took 7,036 s. That stays well within each shard's timeout, five times its expected time and at least 1,200 s.
  - `DEBUG_UNIT_TIMEOUT_SECONDS` (5,400 s) stays the run's bound, shared by the listing and the shards. `CI.py`'s unit stage keeps 5,700 s.
- **The runs.** The unfiltered Debug unit suite: `Test.py --suite unit --config Debug --parallel 12 --timeout 14400 --junit --json`, 6,154 cases (6,364 passes through their subcases), the 48 child-process targets skipped.

  | Run | The machine | Shards | Wall time | Longest shard | Peak working set / private | The CPU-time case |
  |---|---|---|---|---|---|---|
  | 1 | beside `p12s-prov`'s 12-job Debug build; 579 MB available at the least | 29, from phase 11's costs (3,472 s) | 724 s | 311 s | 471 / 452 MB | passed (868 ms) |
  | 2 | no build | 59, from run 1's costs (6,987 s) | 573 s | 303 s | 461 / 394 MB | passed (990 ms) |
  | 3 | no build; another checkout's Debug editor at work outside the locks; 9,487 MB available at the least | 56, from run 2's costs (6,605 s) | 699 s | 400 s | 384 / 401 MB | passed (1,022 ms) |

  - Phase 11's gate ran the suite in one process in 3,257 s. Sharded, it takes about 10 minutes.
  - **The critical path** is "Validation: each fixture reports exactly its expected codes", alone in its shard: 302 to 395 s of its 600 s limit.
  - **The per-case limits under this load** (for the lead; nothing failed). At 12 at a time, the cases nearest the default 120 s limit took:
    - "BatchRunner: a $ref into a result over the offload threshold reads the full result": 69, 92 and 84 s;
    - "ScriptApi: every registered function, method, property, operator and constructor has a test": 80, 81 and 82 s.

    Every case with a limit of its own stayed within two thirds of it. The largest share was the validation fixtures' 395 s of 600 s in run 3.

    The gate's own load passed them, but load from outside the locks could push one past its limit, as phase 11's builders saw at 4 at a time beside builds (they ran with `--test-timeout-scale 3`). That load includes Lint, which takes no lock, the game sessions' editors and, for `PreCommit.py`'s unit step, which holds no lock, other checkouts' builds and test runs. It is an accepted limit, with a `Docs/Backlog.md` §3 row: a case past its limit is named, its rerun is one `--filter`, and a red unit stage reruns alone (ADR 0023).
- **The CPU-time case** ("TestBindings: a suite registers its cap of long-named cases well within the callback budget").
  - It passed in all three runs, beside 11 other shards. Its Debug budget is 300 ms of CPU time for each of its two callbacks, which each collect 4,096 cases.
  - Nothing reports a callback's own CPU time, so two probes measured it from outside, in Debug Tests processes of its own:
    - **CPU time** (`cpu_case.py`, `GetProcessTimes`): the case's process against one running a sibling case that has the same fixture and a trivial suite. At the median, the case's two callbacks and its own checks took 453 ms with no build running, 625 ms beside a 12-job build and 703 ms beside run 2's 12 shards. Each callback is a part of that.
    - **Load** (`cpu_stress.py`): the case passed 4 runs of 4 with 0, 12, 18, 24, 36 and 48 processes spinning on the 24 logical CPUs. From 24 on, every core's second thread is busy and the machine is up to twice oversubscribed; the case's wall time grew from 0.6 to 5.3 s.
  - **The margin.** A callback's CPU time stays within its budget under every load tried, up to twice the gate's 12 shards on every core's two threads. So the gate's own load does not threaten it. No finding.

### Item 3: a timed-out shard names what it never ran

- **Which cases.** `Scripts/Lib/shards.py`'s `unreached_cases(plan, last started)`: the cases of the shard's range after the last case its log says it started (`read_process_log`, as before), in run order. When the log names none, or names a case outside the range, it is the whole range. The case it hung in is not among them: the shard's detail already names it, and so does its report's error row ("Tests timed out after <n> s in '<case>'").
- **A shard the run's bound left unstarted** never reached any case of its range, so its whole range is named the same way. Decision 1 named only the shard ended by its timeout; the unstarted one fails as a timeout too, and a reader needs its cases as much.
- **Where they appear.**
  - Each is an error row of the shard's report, named as the case (classname the run's suite), its message `not run: shard <k>/<n> timed out before it reached this case` or `... did not start before the run's <n> s ran out` (`write_crash_junit`'s `not_run`; `NOT_RUN_MESSAGE_PREFIX`). The merged report keeps them under the shard's suite.
  - The shard's `--json` entry holds `notRun` (empty for a shard that timed out in its last case), and the step's data hold every shard's, in run order.
  - The shard's detail, and so the step's, gives their count and the first: `<n> test case(s) of its range never reached, the first: '<case>'`.
- The run still fails (a timeout, exit code 5), and nothing is rerun.
- **Tests** (`Tests/Automation/test_test_script.py`, on the fake Tests processes the shard tests use):
  - "test_a_timed_out_shard_names_each_case_of_its_range_it_never_reached": a shard that hangs in its first case names its other two; one whose log names no case names its whole range; a passing shard names none; the merged report's rows, the step's `notRun` and the detail; a shard that hangs in its last case names none;
  - `test_the_shards_run_n_at_a_time_the_dearest_first_within_the_runs_bound` checks the unstarted shards' rows and `notRun`;
  - "test_a_shard_that_did_not_run_to_its_end_never_reached_the_cases_after_its_last_started_one" checks `unreached_cases` itself.

  All three fail without the change (`item3-before-fix.log`).
- **Amended 2026-12-14** (a phase-14 builder's Debug unit run, in which six shards ended by a case past its time limit named that case but not the rest of their ranges, which never ran): a shard or a plain unit, gpu or golden run that ends without its report, or ends early with one, also names the cases it never reached, in `notRun`, in its detail and as error rows of its report. Without a report (a case past its time limit, exit code 5, a crash, or a plain run's timeout) they are the cases after the last one its log started, or all of them when the log names none, a plain run's taken from the skip check's listing, whose failure names none and leaves the report and status as before; with a report and a non-zero exit code (doctest's fatal-condition handler writes one for a case that crashed) they are the cases the report lacks (`shards.absent_cases`, which a shard's "did not run" problems use), appended to it (`append_not_run`).

### Item 4: the hardened gate's bounds

- **(a) The debug heap.**
  - `Hardening.py`'s `DEBUG_HEAP_FACTOR` is 1.8: phase 7's measured 1.57 (3,925 s on the debug heap for both caps, against 2,504 s plain) with a margin.
  - Each cap's Tests run is bounded by 1.8 times `Test.py`'s `DEBUG_GPU_TIMEOUT_SECONDS`: 9,720 s. `TIMEOUTS["debug-heap"]` is computed from it, twice that: 19,440 s, with the 60 s grace beside it.
  - `Hardening.py` imports `Test.py` for the constant (as `BuildNative.py` imports `Build.py`), so a raise of the plain bound raises this one.
  - "test_the_debug_heap_bound_follows_the_plain_debug_gpu_bound" checks the relation, the run's `--timeout`, the factor against phase 7's ratio, and phase 11's projected 5,232 s a cap within the bound.
- **(b) The longest run, and `CI.py`'s bound.**
  - `longest_run_seconds(fuzz targets, soak subjects)` counts the soak at `soak_timeout` for its subjects, never below its 6,000 s floor, beside every other step's timeout, the three graces and the fuzz budget.
  - `soak_subject_count()` counts what the soak soaks: every scene of every project below `Projects/`, and the exported Release FeatureTest in the Runtime. On this tree that is 149 scenes (FeatureTest 145, RollingBall 3, Tetris 1) and the Runtime: 150 subjects. `committed_counts()` gives (Targets.json's targets, those subjects): (55, 150).
  - **`CI.py`'s bound is derived, not a figure:** `hardening_timeout(targets, subjects)`, the longest run plus `HARDENING_MARGIN_SECONDS` (300 s for `Hardening.py`'s own work beyond its steps' bounds). The stage reads the counts from the tree it runs, and its heading names them. So the bound follows the soak's subjects, the fuzz targets and the debug heap's bound, and no later phase has to raise it by hand. The fixed 41,300 s and the "56 targets fit, 57 do not" check are gone.
  - On this tree, the longest run is 67,706 s and the bound 68,006 s. With phase 12's expected 155 subjects and 56 targets, they are 68,460 s and 68,760 s. These include the soak's 120 s a subject and the perf step's 3,600 s (below).
  - "test_ci_bounds_the_hardening_run_above_its_steps_timeouts" checks:
    - the sum with the soak at its floor (10 subjects) and at its deadline (145);
    - the committed counts against a recount;
    - CI's bound above the longest run for the committed counts and for (56, 155);
    - that the old 41,300 s no longer covers this tree.
- **(c) The other steps' projections.** Each step's projection is set against its bound. A bound is raised when its projection passes 85 % of it: perf's (below) and the soak's per-subject figure (below the table).

  | Step | Bound | Basis | Projection | Share |
  |---|---|---|---|---|
  | perf | 3,600 s (was 1,200 s) | measured here: one full capture of this tree, 2,182 s | 2,182 s; about 2,300 s with phase 12's scenes | 61 %; 64 % |
  | soak | its deadline at 120 s a subject (was 90 s): 18,000 s for 150 subjects, 18,600 s for 155 | phase 10's four `Perf.py` captures of this tree's era, each scene's frame time times 10,000 frames and 1.02 (below) | 9,949 to 11,681 s; 10,281 to 12,070 s for 155 | 55 to 65 % |
  | asan generate | 3,600 s | phase 7: 2 s | about 2 s | 0 % |
  | asan build | 7,200 s | phase 7: 672 s; this slot's plain Release build took 978 s at 12 jobs beside another build | 700 to 1,500 s, from scratch in a fresh landing workspace | at most 21 % |
  | asan unit | 3,600 s | `test-costs/Unit-Release-Asan.xml`, kept by phase 8's setup: 5,301 of today's 6,098 cases measured, the rest at their average | 5,051 s of work in 43 shards, 12 at a time: about 466 s (phase 8's setup ran 4,391 s of work in 411 s) | 13 % |
  | asan feature | 3,600 s | phase 7: 150 s for 116 suites; 148 suites now | about 190 s | 5 % |
  | debug heap | 19,440 s (9,720 s a cap) | phase 7's ratio, 1.567, times phase 11's plain 3,338 s a cap | 5,232 s a cap, 10,464 s; about 11,000 s with phase 12's cases | 54 % |
  | fuzz | its timeout from its costs: 6,484 s at 24 processes (budget 8,486 s for 55 targets; the timeout is the budget since the landing's amendment, "The fuzz step's timeout") | `fuzz-costs/Fuzz-Release-Asan.xml`, phase 7's run: 53 of 55 targets measured, 98,562 s of work | 5,187 s | 80 % |

  - **The soak's projection, and its 120 s a subject** (the independent review's finding 1; the lead set the figure).
    - **The method.** A soak subject runs the same `play.step` with render "Every", in a lockstep session, that `Perf.py`'s per-scene part times (`frameMs`). At phase 7's gate a FeatureTest subject took 1.02 times 10,000 times its scene's frame median (the median ratio over its 104 scenes), so the soak is projected as the sum over FeatureTest's scenes of 10,000 × `frameMs` × 1.02, plus phase 7's 273 s for the demos' scenes and the Runtime (`soak_projection.py`).
    - **Phase 10's four captures** (`bin/Reviews/P10/scratch/p10s-perf/measure-run1..4.log`, 125 scenes, a scene a capture lacks at its mean) give 9,949 to 11,681 s for this tree's 150 subjects, 66 to 78 s a subject. That is 74 to 87 % of the former 90 s a subject's 13,500 s: the worst passes 85 %. Phase 7's 61.6 s a subject, which the first version of this record used, is no longer this tree's pace.
    - **The bound.** No quiet capture of this tree was possible before landing, since M64's and M65's builders were at work, so `SOAK_SECONDS_PER_SUBJECT` is 120 s: phase 10's worst is 65 % of the deadline, for 150 subjects and for 155. "test_the_soak_deadline_holds_the_measured_pace_of_its_subjects" checks it.
    - **What the projection cannot rule out.** This slot's own capture (below) gives a mean frame of 17.96 ms and a median of 14.42 ms: 2.25 times phase 10's at the median, many scenes at 13 to 16.4 ms, while their simulation stayed at about 0.5 ms a tick. Projected the same way, that is 26,834 s for 150 subjects, past even the 18,000 s deadline. The capture ran beside other checkouts' work (below), so load or a slower frame on this tree, nothing measured here tells them apart. A quiet `python Scripts/Perf.py --config Release --only scenes` before the gate, or the gate's own soak, settles it. The soak is the hardening's second step, and the steps fail fast.
  - **The fuzz step's 80 % is the model's own share** (`FUZZ_BUDGET_SHARE`), not slack measured on this tree.
    - Phase 7's run came in 23 % over the costs it was sized from, at 98 % of its timeout. A repeat would reach about 6,381 s, 98 % again.
    - The kept costs are that run's own, so its cause, whatever it was, is already in them.
    - The dearest target, Bindings (28 % of the work), grew 13 % between M27's gate and phase 7's with the script API, and phases 8 to 11 added more of it.
    - Not raised here, since the projection is below 85 %. The lever, if the lead wants one, is `FUZZ_BUDGET_SHARE`: a lower share raises the timeout, and also the minimum shard count.
  - **The machine check.** With the kept costs the fuzz step's minimum is 15 shards, so it needs 15 logical CPUs and 15 GiB of available memory when it starts.
- **(d) The gate's projected length: about 13.5 h on a quiet machine, up to about 14.5 h.** Phase 7's gate took 8.5 h.
  - **The stages before the hardening, about 17,400 s (4.8 h).**
    - Phase 11's gate took 19,294 s. The Debug unit run goes from 3,257 s to about 700 s (the runs above).
    - Phase 12's two milestones add about 5 % to the test stages, about 700 s.
  - **The hardening, about 30,500 to 32,300 s (8.5 to 9.0 h):**
    - perf, 2,300 s;
    - soak, 10,300 to 12,100 s (155 subjects at phase 10's frames);
    - asan generate and build, about 1,000 s;
    - asan unit, 500 s;
    - asan feature, 190 s;
    - debug heap, 11,000 s;
    - fuzz, 5,190 s.
  - **In all,** 13.3 to 13.8 h.
  - **The upper end** adds the fuzz running as far over its costs as phase 7's (1,200 s) and a slower perf (500 s): about 14.3 h.
  - **Not counted:** the soak at the slot's loaded frames (above), which would end the gate at its soak.
  - **The bounds** allow up to 68,760 s (19.1 h) for the hardening alone. They only catch a hang.

### The perf step's bound (the lead's added item; the cross-check's finding 2)

- **The measurement.** One full `python Scripts/Perf.py --config Release --lock-timeout 43200` in this slot (`chain1-03-perf.log`), under the slot's GPU hold, after the Release build, the engine cache's bake and a Release feature run that imported FeatureTest's `Library/` as a gate's feature stage does. It took **2,182 s**: 328 metrics of 145 scenes.
  - From the log's progress: about 1,450 s for the scenes, about 10 s each, and about 730 s for the other parts (navigation with its bake and crowd, the replay, water, audio, animation, weather, the look, the static scenery, the sub-scenes, foliage, particles, the state hash and the Landfall placement among them).
  - **The machine was not quiet.** Beside the capture ran `p12s-prov`'s sharded Debug unit run (until about 18:19), its 12-job Debug Editor build (18:19 to 18:23) and its two `Lint.py` runs (about 18:19 to 18:30 and 18:34 to 18:43), which take no machine lock, besides other sessions' editors and agents. The first version of this record said no build ran; that was wrong. The bound below is conservative for it.
  - Three metrics warned, as the step allows: `subScenes/Activate1500/tickMs` 36.07 ms of 16, `foliage/Landfall26k/cpuMs` 2.71 ms of 1, and `cameraTarget/Minimap256/gpuMs` 0.71 ms of 0.5.
- **The finding confirmed.** At 1,200 s the hardened gate's first step would have timed out, and the steps fail fast, so nothing after it would have run. Phase 7's 505 s was for 104 scenes and that phase's parts.
- **The bound** is `TIMEOUTS["perf"]` = **3,600 s**, the other steps' figure. It keeps the measured capture at 61 %, and a capture a quarter longer at 76 %, below 85 %: phase 12's added scenes and parts, or a busier machine.
  - `longest_run_seconds` sums it, so `CI.py`'s derived bound follows: (b)'s figures include it.
  - "test_the_perf_step_is_bounded_above_its_measured_capture" checks both shares against the measurement. It fails at the former 1,200 s (`perf-soak-before-fix.log`).

### Tests

- **`test_ci_script.py`:**
  - "test_the_gates_run_the_debug_unit_suite_in_shards_and_the_release_one_in_one_process": `CI.py`'s unit stage, its contract mode and `PreCommit.py`'s unit and tests steps, on a stand-in machine of 24 CPUs and memory for five processes; each command parses in `Test.py`; an unreadable memory gives `--parallel 1`; Release gets none.
  - "test_a_gates_debug_unit_processes_follow_the_cpus_and_the_memory": the count's cases.
- **`test_games_suite.py`:** `test_precommit_runs_the_games_suite_in_debug` expects the tests step without the unit suite, which is a step of its own now.
- **`test_test_script.py`:** item 3's three cases.
- **`test_hardening.py`:**
  - the longest run and CI's bound, (b);
  - the debug heap's relation, (a);
  - the perf bound;
  - the soak's per-subject figure against phase 10's worst capture, for 150 and 155 subjects.
- Every new case, and the changed `test_precommit_runs_the_games_suite_in_debug`, fails on the tree before this change (`item3-before-fix.log`, `items2-4-before-fix.log`). The perf and soak cases fail with the base's 1,200 s and 90 s (`perf-soak-before-fix.log`).

### Documents

- `AGENTS.md`'s unit-tests row;
- the build-and-test skill: its commands, the CI stages' unit line, and `test-suites.md`'s debug-heap bound;
- Architecture §2.3 (`Test.py`'s `--parallel` and `PreCommit.py`'s rows), §15.8 (the unit row and the hardening row's bound) and §15.9 (PreCommit's suites);
- the docstrings of `Test.py`, `CI.py`, `PreCommit.py`, `Hardening.py`, `Lib/hardening.py` (`unit_process_count`, `fuzz_budget_seconds`) and `Lib/scripts.py`;
- `Docs/Backlog.md` §3: the single-process row closes, and the hardening row and the pipeline-creation row name the new bounds.

### Runs

Every log is in the scratch folder.

- **Builds.** `Build.py --config Debug --jobs 12` (652 s) and `--config Release --jobs 12` (978 s): 29 projects each, 0 warnings.
- **The unfiltered Debug unit suite, three times** at 12 at a time (item 2's table): 6,154 of 6,154 cases passed each time, the 48 child-process targets skipped (`unit-run1.log` to `unit-run3.log`, their `--json` documents and merged reports). These include the `DocExamples` cases that read the edited skill pages.
- **The CPU-time probes:** `cpu-case-*.log`, `cpu-stress-*.log`.
- **The GPU chain, under one hold** (`chain1.log`): the Release editor's engine-cache bake (12 s), the Release feature suite (passed, 66 s) and the full perf capture (2,182 s).
- **The automation filter** `test_test_script,test_hardening,test_ci_script,test_precommit_runs_the_games_suite_in_debug` (`Test.py --suite automation --require-gpu`, Release editor): 148 of 148 passed, none skipped (35, 87, 25 and 1; `chain3-01-automation.log`, after the review's fixes).
- **The new cases fail without the change:** `item3-before-fix.log`, `items2-4-before-fix.log`.
- **The static checks:** `GenerateDocs.py --check --config Debug` (23 verified), `Format.py --check` (2,497 files) and, last, `Lint.py` on the whole tree: 0 findings (`lint.log`).
- **After the independent review's fixes and the merge of main `bbf59041`** (phase 12's plans):
  - the automation filter `test_test_script,test_hardening,test_ci_script,test_games_suite`: 213 of 213 passed, none skipped (35, 88, 25 and 65; `chain4-01-automation.log`);
  - `GenerateDocs.py --check --config Debug`, `Format.py --check` and, last, `Lint.py` on the whole tree (`gendocs-check-2.log`, `format-check-2.log`, `lint-2.log`): 23 references verified, 2,497 files formatted, 0 Lint findings.
  - The merge corrected main's new citations of this slot's figures: ADR 0060 decision 7's gate length, its phase 12 ledger (the fuzz row, the gate's bounds and length, the hardening subjects) and ADRs 0086 and 0087 (the fuzz targets, the gate's length, the soak's subjects). They now state the derived CI bound, the fuzz step's rule, the soak's 120 s a subject and the 156 subjects of phase 12: 155 scenes and the Runtime.

### The review

One commit-review pass of the diff against `Docs/ReviewChecklist.md` found 2 nits, both fixed:
- `CI.py`'s docstring split the ADR's path across two lines;
- this record cited `Test.py`'s line numbers, which the change moves, instead of `parse_arguments`.

The automation filter ran again after the fixes.

### The independent review's fixes

The independent review of `ded270fd` (`bin/Reviews/P12/p12s-gate-review.md`) found 1 major, 2 minor and 3 nit findings. All six were fixed in one pass, with the lead's decisions:

1. **(major) The soak's projection** rested on phase 7's 61.6 s a subject, which this tree's era contradicts. It now rests on phase 10's captures, and `SOAK_SECONDS_PER_SUBJECT` is 120 s, the lead's figure while no quiet capture is possible (item 4 (c)).
   - CI's derived bound follows by itself: (b)'s figures.
   - The soak row, the gate's length and Backlog §3's hardening row follow.
   - The perf section no longer says the capture ran with no build.
   - A test pins the figure against the measured pace.
2. **(minor) The per-case limits under 12 at a time** are an accepted limit with a `Docs/Backlog.md` §3 row.
3. **(minor) The perf case's proof:** run alone at the base's 1,200 s, it fails, as does the soak case at 90 s (`perf-soak-before-fix.log`).
4. **(nit) `Test.py`'s module docstring and `--parallel` help** name the gates' Debug unit runs.
5. **(nit) Two statements of item 2** are corrected: the memory available at the runs' starts, and the costs that any checkout's passing run rewrites.
6. **(nit) `CI.py`'s `script.is_file()` guard** in the hardening stage is removed. `CI.py` imports `Hardening.py` for the stage's bound, so a checkout without it fails before any stage runs, and the guard could never be reached. A comment says so.

### Files phase 12's milestones may also touch

- `Scripts/Hardening.py`'s `TIMEOUTS` and the soak's per-subject figure: a milestone that adds perf parts or heavy scenes moves the perf and soak projections. `CI.py`'s bound follows by itself.
- `Docs/Backlog.md` §3.
- Architecture §2.3 and §15.8.
- `AGENTS.md`'s commands table.
- The build-and-test skill.

## The p12s-prov record

Decision 1, item 1, built on `setup/p12s-prov` from main `abfef485`.

**(a) The retry.** `ProvenanceRecorder::Save` (`Editor/Source/EditorCore/Automation/ProvenanceRecorder.{h,cpp}`):
- **Attempts and wait.** Up to `SaveAttempts` = 5 attempts. After the n-th refused one it waits `SaveRetryWaits[n - 1]`: 50, 100, 200 and 400 ms. That is 750 ms of waiting in all, which a `static_assert` keeps within one second.
- **What it retries.** Every write the VFS refused with `PermissionDenied`. Only a reader's refusal ends by itself: the C runtime reports with this code the rename that a reader without `FILE_SHARE_DELETE` blocks, but also a read-only file, and on Linux and macOS, where no reader blocks a rename, every `EACCES` and `EPERM`. Every other error returns at once.
- **After the last attempt.** It returns the `PermissionDenied`, with a hint naming the file, the attempts, the time waited, a reader and a read-only file.
- **Background saves after a failure** (the review's finding 2). Once a save has failed, the record waits in memory for the next one anyway ((d) below). So the write observer's saves after the asset manager's own writes make one attempt each (`ProvenanceRecorder::SaveOnce`) until one succeeds, and a lasting refusal no longer holds up every `.meta` of a scan or a poll for 750 ms. The write path calls and `CloseProject` keep the retry.
- **The wait.** `Save(vfs)` sleeps between attempts (`std::this_thread::sleep_for`). `Save(vfs, wait)` calls `wait` instead: it is the tests' hook, where a refusal ends, so no passing outcome depends on timing.

**(b) One step.** `EditorContext.cpp`'s `Utils::ProvenanceStep` replaces `ProvenanceErrorScope`:
- **The save moves to the call's end.** While `WriteProjectFile`, `MoveProjectFile` or `RemoveProjectFile` runs, the write observer brings the in-memory record in step with each write but saves nothing (`EditorContext::ProvenanceSaveState`). The call then saves once, only when a write changed the record.
- **What the call keeps first:**
  - the entries of the paths its own change touches: the written or removed path, or a move's source and destination, each with everything below it;
  - its own undo data:
    - for a write, the file's previous bytes, read before the write (none for a new file);
    - for a write or a move, the folders that do not exist yet and that it would make;
    - for a file's removal, its bytes, read before the removal.
- **When the save fails** (after the retry), the call:
  - undoes its change through the asset writer:
    - a write: writes the previous bytes back, or removes the new file, then removes the folders it made;
    - a move: moves back, then removes the folders it made;
    - a removal: writes the file's bytes back, or creates the folder again;
  - removes the entries of its paths and restores the ones it kept, attribution included (`ProvenanceRecorder::Restore`);
  - fails with the save's error, converted to `Io` (`ToEditorFileError`), and the context "the project's provenance could not be saved, so <the change> was undone".
- **The result.** The disk record was never written, and the files and the in-memory record are as before the call. The tests compare both records byte for byte.
- **How a removal stays undoable.** In memory, not moved aside below `Library/`. A move out of `Assets/` is a `Moved` event, for which the asset manager remaps every import's remembered paths to the new place, where a removal invalidates them; a removal undone by a write keeps the manager's ordinary removal-then-write handling. `RemoveProjectFile` removes only a creation being undone (`AssetEditCommand`, whose command already holds the bytes) or an empty folder, so the bytes are small.
- **When the undo fails too**, the change stays and so do its entries, in memory, for the next save; the call returns both failures.
- **A write's undo and the backup.** Writing the previous bytes back leaves the mount's `<file>.bak` holding the abandoned bytes, as any undo does. The audit leaves `*.bak` out.

**(c) Multi-file commands.** A failed call now changes nothing, so the loops of `ApplyAssetFileMoves`, `RevertAssetFileMoves` and `AssetEditCommand` are right for the step that fails. "AssetDeleteCommand: a delete whose provenance cannot be saved leaves the asset and its .meta in place and nothing on the undo stack" proves it for the first step.
- **The earlier steps** (the review's finding 1). The rollback moves the earlier steps back, and their entries did not come back with them:
  - a move into `Library/Trash/` forgets a file's entry, since the trash is not a recorded path, and the move back from the trash carried nothing, so a failed `asset.delete` left its source without an entry (`entry-missing`);
  - an `asset.move` rolled back re-recorded its files with the failed request's attribution;
  - undoing an `asset.delete` had the same gap, already at `abfef485` (the review's out-of-scope follow-up).
- **The fix: a rename taken back puts the entries back.**
  - `ApplyAssetFileMoves` keeps the entries at or below every move's `From` before the first move, as recorded, attribution included (`AppliedAssetFileMoves::Entries`).
  - Its rollback, and `RevertAssetFileMoves` for `Undo`, move each file with `EditorContext::MoveProjectFileRestoring`. That is `MoveProjectFile`, but the record's entries at the destination become exactly the kept ones, in the same step: one save, and the same undo when that save fails.
  - `AssetDeleteCommand` and `AssetMoveCommand` keep the entries for `Undo`. `Redo` takes them again, and its move into the trash forgets them again.
  - When an `Undo` fails, the renames it already took back are applied again with the entries their files had at `To` before the `Undo`.
  - `AssetEditCommand` needs nothing: its writes record the bytes they write.
- **So** a failed `asset.delete` or `asset.move` leaves the files and the record as they were, in memory and on disk, and an undone one leaves the record as it was before the command.
- **The limit.** When the record cannot be saved for a later step and also not for the rename that takes an earlier step back (the reader outlasts both retries), that rename undoes itself, so the earlier step stays applied, with its record saved, and `ApplyAssetFileMoves` logs it. The record then names the files as they are. `Docs/Backlog.md` §6 lists it.

**(d) The asset manager's own writes. Confirmed, with one gap closed.**
- **Why they cannot be lost:**
  - The observer applies a write to the in-memory record before it saves, and the record keeps it when the save fails.
  - Every save writes the whole record.
  - A failed write path call restores only the entries of its own paths, so a pending entry survives it.
  - A `.meta` the manager writes during a call, at another path than the call's own, keeps its entry too. A main-thread import (a scene, an environment) runs inside the call's write, and its publication writes through the same writer. The asset commands move an asset's files one by one, so such a `.meta` is never one of the moved paths.
  - So the next save that succeeds records every such write.
- **The gap.** A project that closed before any later save lost them.
  - `ProvenanceSaveState::Unsaved` now marks a record whose last save failed.
  - `CloseProject` saves such a record once more before it unmounts `project://`, and logs an error when that save fails too.
  - "EditorContext: the asset manager's writes whose provenance could not be saved are saved by the next save, at the latest as the project closes" covers the whole sequence.

**(e) Other platforms.** No reader blocks a rename on Linux and macOS, so a reader never triggers the retry there. An `EACCES` or `EPERM` does, and it lasts through every attempt. The editor tests refuse the record's file with `Io`, which is never retried, so they prove (b) and (c) on every platform. Only the real reader needs Windows: the probe and the Windows-only cases.

**How a test holds the record open.**
- **The stand-in.** `Tests/Source/Support/RefusingFileMount.{h,cpp}` wraps a mount and, while told to, fails every write of one file with a chosen code before the wrapped mount sees it, counting the refusals. A window lets a chosen number of writes through, refuses the next ones, then lets every later one through: the record's refusal at a delete's second move. The editor's `project://` mount is swapped as a dry run swaps it.
- **The real reader.** `Test::OpenForReadingWithoutSharingDeletion` (`PlatformProbes.cpp`) opens a file with `FILE_SHARE_READ | FILE_SHARE_WRITE`, the sharing of Python's `open()`. "ProvenanceRecorder: a save refused for a moment by a reader is retried and succeeds" holds the record with it and releases it in the wait hook.
- **The Python case.** `test_asset.py`'s `test_asset_delete_while_another_process_reads_the_provenance_changes_nothing` holds the record with `open()` for the whole `asset.delete`, so the outcome is a failure whatever the timing. On Linux and macOS, where no reader blocks a rename, the same case checks that the delete goes through (automation tests never skip).

**Tests.**
- The six of decision 3, with the Python case in `Tests/Automation/test_asset.py` (the ADR's `test_assets.py`).
- Three more:
  - "ProvenanceRecorder: a refused save is retried within its bound, and any other failure fails at once" (portable);
  - "ProvenanceRecorder: Restore puts an entry back as it was, in path order";
  - the (d) case above.
- Without the fix, the four editor cases failed (14 failed assertions; `bin/Reviews/P12/scratch/p12s-prov/regression-before-fix.log`). The recorder cases need the new API, so they cannot build without it.
- **The review's fixes.** Four more cases. Each failed when run alone without its fix (`bin/Reviews/P12/scratch/p12s-prov/review-regressions-before-fix.log`):
  - "AssetDeleteCommand: a delete whose provenance cannot be saved at its second move restores the first file with its entry": the record in memory and on disk, and a check with the audit's rules, against the state before;
  - "AssetDeleteCommand: undoing a delete gives its files their provenance entries back as recorded", with a redo and a second undo;
  - "AssetMoveCommand: undoing a move gives its files their provenance entries back as recorded";
  - "EditorContext: once a save has failed, the asset manager's background saves make one attempt each until one succeeds".

**Documents.** Architecture §13.4 "Provenance" states the rule. `Docs/Backlog.md` §6 lists the limit of (c). The `game-debugging` skill's `error-codes.md` tells an agent what the `Io` that names `Provenance.json` means: the call changed nothing, an asset command took its moves back with their entries, and the call can be repeated once the other program is done.

## The landing's amendment (2026-12-09): the soak resolves a script heap sawtooth

The lead's filtered soak of phase 12's six new scenes on `landing/phase12` at 10,000 frames (`bin/Reviews/P12/scratch/lead/soak-new.log`, `.json`) failed `FeatureTest:Assets/Scenes/IslandStreaming.scene` on the script heap rule: the last quarter's lowest trough, 1,009,683 bytes, lay 163,600 bytes above the reference window's, 846,083 bytes, over the 131,072-byte tolerance. A 40,000-frame soak of that scene passed (`soak-island-40k.log`, `.json`), its heap returning to exactly 846,083 bytes again and again: no leak. The lead's read-only probe (`bin/Reviews/P12/scratch/lead/heap-probe.md`) explains it.
- **Why the rule failed.** Every protected entry into Luau leaves 144 bytes of garbage (three C closures: `lua_cpcall`'s and the two `Utils::Bootstrap` stores again, `Scripting/LuaHelpers.cpp:1241-1244`, `:1805`, `:1839`), and every started instance makes three entries a tick, whatever callbacks it defines. The scene's five permanent instances allocate about 2.8 KB a tick, so its collection cycle lasts about 100 to 250 ticks.
- **The aliasing.** The soak read the heap every 250 ticks, about once a cycle, and the scene's cycler (a 125-tick period, chosen so the counter rules compare like phases, ADR 0060's ledger) locks the cycle to that interval. The samples' phase drifts slowly through the sawtooth, so the last quarter can miss every post-collection floor for thousands of ticks. One 250-tick interval allocates about 700 KB there, against the rule's 128 KiB tolerance: the rule assumed a resolved sawtooth.

**The change** (the lead's decision, heap-probe.md §4; Python only, `Scripts/Hardening.py` and `Scripts/Lib/hardening.py`):
- **The editor soak** steps `SOAK_HEAP_SAMPLE_TICKS`, 25 ticks, at a time (`play.step {ticks: 25, render: "Every"}`, still N rendered lockstep frames) and reads `stats.get {views: false}`'s `scriptHeapBytes` after each step. Its counter and memory samples stay at their 250-tick positions, from `stats.get`'s full result there, so the island's phase and every other rule are unchanged.
- **The rule's series.** Each sample holds the heap read after the steps since the one before it (`SoakSample.script_heap_steps`), and the script heap rule, `evaluate_script_heap` unchanged, reads the dense series (`script_heap_series`). The reads resolve a sawtooth whose 25-tick allocation stays within the rule's tolerance (131,072 bytes, or 10 % of a floor above 1.3 MB): every cycle then leaves a read within the tolerance of its floor in both windows, and a scene with long cycles only gains resolution. IslandStreaming's is so resolved (its heap rose at most 115,321 bytes a step in the proof soak below, page-granular). **Corrected after the soak fix's review** (`bin/Reviews/P12/LAND12-soakfix-review.md`, finding 2; 2026-12-09): a subject that allocates more than about 5.2 KB a tick (131,072 bytes over 25 ticks) is not. In the same soak MultiScript's rising steps were mostly 294,480 or 310,840 bytes (125 of its 167 rising steps over the tolerance) and NavigationCrowd's up to 343,560 (33 of 215); such a subject's rule still depends on its collection cycle's phase decorrelating against the reads, as both scenes' short, aperiodic cycles did (they passed, their lowest troughs 862,224 bytes in both windows, and 805,637 and 838,357). `Docs/Backlog.md` §6 accepts that exposure, with its remedies: a `--soak-only <subject> --soak-frames 40000` confirmation of a subject that fails on it, and §2's engine row that cuts the dispatch's garbage per entry to a third. The sub-step and the tolerance are unchanged.
- **`Soak.json` version 3:** each subject's `HeapSamples`, the series its heap rule read; its samples keep version 2's fields, so the recorded soaks of `Tests/Data/Hardening/` and any reader that builds `SoakSample(**sample)` read either version.
- **The Runtime subject** has no automation, so its script heap is not read and the rule does not apply to it; it is unchanged.
- **The bounds:** each editor subject makes 400 `play.step` calls of 25 ticks and 360 more `stats.get {views: false}` reads than before, and soaked in 91 to 102 s a FeatureTest subject (the six new scenes took 84 to 109 s in the lead's soak with 250-tick steps, 91 to 99 s with 25-tick ones) and 41 s RollingBall's Level3, within `SOAK_SECONDS_PER_SUBJECT`'s 120 s; the step's deadline, `--soak-frames` (still a multiple of 250, at least 10,000) and `CI.py`'s hardening bound are unchanged. By item 4 (c)'s method, the full soak of 156 subjects projects to about 15,100 to 15,700 s with the 25-tick reads, 81 to 84 % of its 18,720 s deadline: the lead's idle Perf capture's frame medians give 14,325 s, plus the proof soak's measured 0 to 10 s a subject (the review's follow-up 2); `SOAK_SECONDS_PER_SUBJECT` stays 120.

**Tests** (`Tests/Automation/test_hardening.py`, each failing on the scripts before the change: `bin/Reviews/P12/scratch/LAND12/soakfix/tests-before-fix.log`):
- "a sawtooth of about 125 ticks aliased at 250 passes when its heap is read every 25 ticks": a 126-tick sawtooth over the scene's floor whose 250-tick samples fail the rule by 291,200 bytes, passing when read every 25 ticks;
- "a rising floor under a fast sawtooth still fails when its heap is read every 25 ticks": the same sawtooth over a floor leaking 60 bytes a tick;
- "an editor soak reads its script heap every 25 ticks and keeps its 250-tick samples": 400 steps of 25 ticks, 41 full reads and 360 heap reads, the samples equal to a 250-tick soak's, the series every 25 ticks;
- "the report records an editor subject's script heap series beside its samples" (version 3);
- amended in place for the 25-tick steps: "every editor call waits at most what is left of the step" (the fake client's step cost per 250 ticks; 21 steps, the last timing out with 40 s left) and "a longer editor soak steps frames over 25 times, samples every 250 and ends at position one" (800 steps, 81 samples, 801 heap reads).
- **The review's fixes** (`bin/Reviews/P12/LAND12-soakfix-review.md`, 2 minor and 3 nits, all fixed): "a script heap read that fails between two samples fails the subject naming it" and "an error between two samples ends the soak and drops the heap reads since the last sample" (a failed `play.step` after tick 300 or heap read after tick 325), each failing against a soak that skips a failed read (`soakfix/silent_skip_proof.py`, `silent-skip-proof.log`); the sample interval's constant renamed `SOAK_SAMPLE_TICKS` (it was `SOAK_STEP_TICKS`); the 25-tick premise corrected above and in `SOAK_HEAP_SAMPLE_TICKS`' comment; two Backlog nits.

**Runs** (`bin/Reviews/P12/scratch/LAND12/soakfix/`): `Hardening.py --steps soak --soak-only` of the six new subjects, `NavigationCrowd.scene`, `MultiScript.scene`, `SubScenes.scene` and RollingBall's `Level3.scene` at 10,000 frames under one GPU hold (`soakfix-01-soak.log`, `Soak.json`, `Soak-Release.xml`): all ten passed. `IslandStreaming.scene`'s 401 heap reads hold 112 troughs, and its lowest is 846,083 bytes in both the reference window and the last quarter, the floor the lead's 40,000-frame soak returned to (`heap-windows.txt`; this run's 250-tick samples alone would also have held, their lowest troughs 895,163 and 846,083 bytes: the pacing varies from run to run, Backlog §6). The four test modules that touch the hardening (`test_hardening` 92, `test_ci_script` 25, `test_games_suite` 65, `test_locks` 39; `unittest-modules.log`), and `Lint.py`.

**Follow-ups** (`Docs/Backlog.md`): §2's two engine rows (the closures created once per VM, which cuts an entry's garbage to 48 bytes; and no native entry for a per-tick phase a behaviour does not define), §6's wall-time GC pacing (a heap series differs from run to run, never the state hash) and its limit of a subject that allocates more than about 5.2 KB a tick, and §3's hardening row; Architecture §15.1's T6 row says the heap is read every 25 ticks.

**SubScenes' journal** (2026-12-09, after the proof soak; the lead's decision): `FeatureTest:Assets/Scenes/SubScenes.scene` passed the proof soak, but its dense series showed its script heap floor rising one 16,360-byte page every 1,000 ticks, from 878,126 to 1,009,006 bytes, 98,160 of the 131,072-byte tolerance (the review's follow-up 1). The lead's second probe (`bin/Reviews/P12/scratch/lead/heap-probe.md`, "SubScenes.scene") found M50's FeatureTest journal (`Assets/Scripts/SubScenes/Journal.luau`, `1879ce45`, phase 9) keeping the latest 256 entries, each a new tick-stamped string, four of them a 1,024-tick ferry round trip (`Harbour.luau` and `Islander.luau`), so the ring never wrapped in a soak (about 65,000 ticks to fill) and every entry stayed alive; the Harbour's strings share the 48-byte size class with the engine's per-entry closures, so each round trip pinned about one page. Bounded, no engine leak, but near the tolerance, and phase 12's gate is the scene's first hardened soak. `Scaffold/SubScenes.jsonl` now writes `Journal.Capacity` 8, so the ring wraps within the ferry's first two round trips, before a soak's reference window opens, and the journal's comment says what the capacity guarantees: the SubScenes suite reads at most 4 entries after its cursor and the 2 the session's start records from 0 (the suite's only two `Since` reads; `Since` raises on an entry the ring dropped). `Scaffold.py` changed only `Journal.luau` and its provenance entry, `--check` passed, and every one of the 43 replays kept its final tick, final hash and checkpoint hashes against `75ae954f` (`SubScenes.replay` 451e3fa816af5ac5): the journal is module state, outside the state hash. The feature suite passed in Debug and in Release (643 cases each, the six editor-mode gates green). A 10,000-frame soak of the scene (`bin/Reviews/P12/scratch/LAND12/journal/`, `journal-06-soak.log`, `Soak.json`, `heap-windows.txt`) passed in 107 s: its lowest trough is 878,142 bytes in the reference window and 894,502 in the last quarter, one page apart (16,360 bytes, against 98,160 with the ring of 256), and the lowest trough of each 1,000 ticks holds 894,502 bytes from tick 5,000 on, where it had climbed a page every 1,000 ticks to 1,009,006.

**The fuzz step's timeout** (2026-12-10, after the hardened gate; the lead's decision). The program's one hardened gate on `0783cd15` (`bin/Reviews/P12/scratch/GATE/ci-1.log`) passed every stage and step but its last: the fuzz step timed out after 6,488 s. It ran 55 targets in 20 processes on 24 logical CPUs under a timeout of 6,484 s, the expected time over 80 % (`fuzz_timeout_seconds`, within the 8,486 s budget), sized from the costs phase 7's gate kept (`<git common dir>/fuzz-costs/Fuzz-Release-Asan.xml`, 2026-11-23). 54 of the 55 targets completed in every shard; `Bindings`, the script-binding fuzz case, was still running in all 20.
- **The measurements** (the lead's, `bin/Reviews/P12/scratch/lead/fuzz/`): `Bindings` alone in the gate's ASan build takes 27.75 to 29.07 ms an iteration at 1,000 and 4,000 iterations, its peak a flat 630 MB, so it neither leaks nor grows per iteration (`measure.log`); in 20 concurrent processes, as the shards run it, about 63 to 73 ms an iteration each (`contended.log`). Its kept cost, 27,919 s summed over phase 7's 19 shards, gives about 1,396 s a shard at 20; it now needs about 3,150 s a shard. The case evaluates a generated call, then resets with an evaluation and a full session tick, and phases 8 to 11 made the tick and the binding set dearer; no hardened fuzz ran between phase 7's gate and this one. A shard therefore needed about 6,682 s (the 52 other measured targets' kept 3,353 s, the two unmeasured ones at the measured average 179 s, and `Bindings`' 3,150 s), past the 6,484 s timeout.
- **The defect.** The timeout followed only the costs a full, passing run keeps, and a failed or reduced run never updates them: a target whose cost grew since the last hardened gate fails the step, and the estimate can never correct itself.
- **The decision** (Python only, `Scripts/Lib/hardening.py` and `Scripts/Hardening.py`): the step's timeout is its budget, `fuzz_budget_seconds` for the tree's targets (`fuzz_step_timeout_seconds`, at least `FUZZ_MINIMUM_TIMEOUT_SECONDS` for a list whose budget is smaller), whatever the kept costs; the shards still follow the costs (`fuzz_minimum_processes`, the capacity check, the shard count and `fuzz_timeout_scale` unchanged), and the model's expected time is still computed and printed (`fuzz_model_seconds`, the former timeout's expected time). Drift is a warning: a passing run at full iterations whose wall time exceeds its expected time over `FUZZ_BUDGET_SHARE` ends as a WARNING naming the `FUZZ_DRIFT_TARGETS_NAMED` targets whose measured cost per iteration exceeds their kept one most, with both figures (`fuzz_cost_drift`), and, as before, a passing run keeps its costs (`keep_fuzz_costs`), so the next run is sized from them. ADR 0028 decision 16 carries a note of the change.
- **The bound:** unchanged. `CI.py`'s hardening bound already counted the budget (`longest_run_seconds`, now through `fuzz_step_timeout_seconds`, so a budget below the minimum is counted at the minimum too): 68,726 s for 55 targets and 156 subjects, as before. A shard's real need at the gate, about 6,682 s with `Bindings` at 3,150 s a shard, is 79 % of the budget.
- **The forecast, a decision for the next hardened gate's planner** (the review's finding 5, computed with `Scripts/Lib/hardening.py` over this tree's `Targets.json` and the kept report, the other targets at their kept costs and the two the report lacks at the measured average). Once a passing run keeps `Bindings`' real cost, `fuzz_minimum_processes`, the fewest shards whose expected time fits 80 % of the budget, binds before the budget does: at 63 ms an iteration it asks for 20 shards, at 65 ms for 21, at 70 ms for 21 and at 73 ms for 22. The gate's machine runs 20 (`fuzz_process_count` of its 24 logical CPUs and 20,697 MB available), so from about 65 ms the next hardened gate's fuzz step refuses to start, exit code 3 naming the memory and CPUs it needs. A shard's real need, with the other targets' kept 3,532 s a shard, is about 6,682 s at 63 ms (79 % of the budget), 7,032 s at 70 ms (83 %) and 7,197 s at 73.3 ms (85 %), so the work no longer fits with 20 % to spare. The planner chooses among: make the `Bindings` case cheaper per iteration (its per-iteration session tick); raise the fuzz budget by an ADR, CI's bound following it; or give the step more memory and shards. This landing changes no sizing code for it.
- **Tests** (`Tests/Automation/test_hardening.py`): "the fuzz step timeout is its budget whatever the kept costs say" (the gate's case: phase 7's kept costs give an expected time whose over-80 % falls below a shard's real need, and the timeout, the budget, covers it); "a small budget keeps the minimum timeout"; "a passing run that outran its costs is a warning naming the grown targets" and "a passing step that outran its kept costs warns and keeps its own" (end to end through `step_fuzz`); "CI bound counts the fuzz step timeout it runs under". Amended in place, the rule being changed: the measured report's, the dearer targets', the reference's and the sizing cases now check the expected time against the costs and the timeout against the budget, and the case of more shards than CPUs checks the expected time.
- **The review's fixes** (`bin/Reviews/P12/LAND12-fuzzfix-review.md`: 1 major, 4 minor and 3 nits, all fixed): Architecture §2's `Hardening.py` row states the new rule; the drift warning words the keep from its outcome ("a drift warning after a failed keep does not claim the costs were kept") and compares a target the kept costs lack with the measured average the model priced it at, named as such ("a drift warning names a target priced at the measured average"), saying "no kept cost to compare" only without any kept cost and "no target exceeded its price" otherwise; the gate's case prices the targets as the model did (the former timeout 6,484 s, a shard's need 6,682 s); the forecast above; the end-to-end drift cases read a scripted clock and the within-margin run a model mocked high; the sizing loop asserts the budget's margin at every accepted shard count; a comment that stated the former rule.
- **Documents:** `Hardening.py`'s help text and constants' comments, AGENTS.md's Hardening row, Architecture §2's `Hardening.py` row (corrected after the review, its finding 1) and §15.1's T6 row, the build-and-test skill's `test-suites.md`, the Roadmap's two setup lines, ADR 0060's gate bounds and this ADR's p12s-gate table row; `Docs/Backlog.md` §3 records `Bindings`' cost growth.
- **Runs:** `python -m unittest test_hardening test_ci_script` from `Tests/Automation`, and `Lint.py` over the whole tree; the fuzz step itself is the lead's, after this change's review.
- **The rerun** (the gate's only failed step, ADR 0023; `bin/Reviews/P12/scratch/GATE/fuzz-rerun.log`): `Hardening.py --steps fuzz` from the landing worktree at `75c1516a`, on the gate's ASan build (no C++ changed since `0783cd15`), started 2026-12-10 08:20 once the game sessions' GPU run had ended: 21 processes (21,897 MB available), the timeout 8,486 s, its budget; it passed in 6,330 s, every one of the 55 targets 1,000,000 iterations, clean, within the model's expected time over 80 % (no drift warning), the peak private memory of a process 4,264 MB. `Bindings` measured 54.07 ms an iteration summed over its 21 shards (27.92 ms at phase 7's gate), and the run's costs are kept for the next. With the gate's run 1 (every other stage and step green), phase 12's hardened gate is green.

## Before phase 12 forks

- [x] `p12s-gate` built, reviewed, landed on main.
- [x] `p12s-prov` built, reviewed, landed on main.
- [x] The projected length of phase 12's gate recorded (decision 1, item 4d): about 13.5 h, up to about 14.5 h (the p12s-gate record).
