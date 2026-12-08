# 0085 — Phase 12's setup: a file change and its provenance as one step, and the hardened gate's tooling

- **Status:** accepted. This is the lead's setup before phase 12 forks, which follows the product owner's go-ahead for phase 12 (2026-12-08). It holds a defect the Skerries session found and the tooling the program's one hardened gate needs. It holds no feature.
  - **The record:** each slot's builder records what it built in a section of its own ("The <slot> record"), placed before "Before phase 12 forks".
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

## Before phase 12 forks

- [ ] `p12s-gate` built, reviewed, landed on main.
- [ ] `p12s-prov` built, reviewed, landed on main.
- [ ] The projected length of phase 12's gate recorded (decision 1, item 4d).
