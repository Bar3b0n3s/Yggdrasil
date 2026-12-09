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
- **Phase 12's milestones fork from main after both land.**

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

## Before phase 12 forks

- [ ] `p12s-gate` built, reviewed, landed on main.
- [ ] `p12s-prov` built, reviewed, landed on main.
- [ ] The projected length of phase 12's gate recorded (decision 1, item 4d).
