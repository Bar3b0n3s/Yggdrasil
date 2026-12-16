#!/usr/bin/env python3
"""Run the test suites (Docs/Architecture.md §2.3, §15).

Suites and the configurations the §15.8 matrix runs them in when --config is not given:
  unit         Debug, Release   the doctest executable bin/<OutputDir>/Tests/Tests, every test suite except GPU and
                                Golden (T0 static + T1 unit)
  gpu          Debug, Release   the GPU test cases (doctest suite GPU, T2), validation and synchronization validation
                                on, run twice per configuration: under the device's API version (1.4 where available)
                                and capped with --vulkan-api=1.3, so both paths of every Vulkan 1.4 capability run
                                (§8.1, §15.3); --vulkan-api restricts the run to one cap
  golden       Release          the golden images (doctest suite Golden, §15.4), compared with
                                Tests/Golden/<DeviceClass>/
  feature      Debug, Release   FeatureTest in editor mode (§15.5, §15.6): Editor --headless --project
                                Projects/FeatureTest --run-tests, then the six per-mode coverage gates of its report and
                                a byte check that the run left Projects/FeatureTest unchanged outside Library/
  automation   Release          the Python suites Tests/Automation and Tools/MCP/tests (§15.7) against the headless
                                editor bin/<OutputDir>/Editor/Editor, run by Scripts/Lib/unittest_runner.py with
                                Tools/MCP/.venv's interpreter (Scripts/Setup.py creates it; the bridge's tests need the
                                MCP SDK), then the method coverage gate (§15.6 gate 5, Roadmap M4)
  export       Release, Dist    FeatureTest's testing export in each configuration, run with --feature-test, its six
                                per-mode gates, and the cross-mode union merge over the Editor, Release and Dist reports
                                (§15.1 T3, §15.6; Docs/Decisions/0024-m15-contract.md decision 9)
  determinism  Debug, Release,  every Testing.Replays file of FeatureTest: verified with input.replay {verify,
               Dist             strictHash} in the --renderer none editor of Debug and Release, and read from the
                                exported Release and Dist runs' reports (§15.1 T3d; ADR 0024 decision 10): one step
                                over all requested configurations, which compares their hashes
  games        Debug, Release,  every staged demo game below Projects/ and Tests/Projects/ (§15.1 T5, §15.8; ADR 0026
               Dist             decisions 7 and 8): its provenance audit, the editor half of Debug and Release (checks
                                and test.run in a strict editor on its staged files) and the exported Dist half (a
                                testing Dist export run with --feature-test, its hashes compared with the editor
                                halves' and with those the export's own featureTest reported, and a plain Dist
                                export's smoke test)
--config takes Debug and Release for the doctest, feature and automation suites (test executables and the editor do not
exist in Dist), Release and Dist for the export suite, and any of the three for the determinism and games suites. A
suite named in --suite must take every configuration --config names (a usage error otherwise); with the default --suite
all, each suite runs in the requested configurations it takes and reports each other one as a "skipped" step ("not run
in <Config>"), so `--config Debug` runs every suite that has a Debug run.
A suite that does not exist yet is reported with the distinct status "not-available"; it neither passes nor fails.
Without --timeout every run is bounded by 1800 s (SUITE_TIMEOUT_SECONDS), except the Debug unit run, by 5400 s, each
Debug gpu run (one per API cap), by 5400 s, which phase 11's landing on 2026-12-08 put at about 3,300 s, the Debug
automation run, by 7200 s, which took 3,210 s at the phase-3 setup gate on 2026-11-11, the Release automation run, by
3600 s, and each golden run (any configuration), by 3600 s, which in Release took 1,471.5 s and 844.3 s at phase 13's
gate on 2026-12-14 (DEBUG_UNIT_TIMEOUT_SECONDS, DEBUG_GPU_TIMEOUT_SECONDS, DEBUG_AUTOMATION_TIMEOUT_SECONDS,
RELEASE_AUTOMATION_TIMEOUT_SECONDS, GOLDEN_TIMEOUT_SECONDS; Docs/Decisions/0039-script-budget-cpu-time.md decision 5
and its amendments); a bound only catches a hang.

GPU and golden runs (Docs/Decisions/0009-m5-decisions.md decision 14): a test case without a usable Vulkan device passes
after logging that it found none, unless --require-gpu is given (CI.py and PreCommit.py pass it unless they get
--gpu-optional), which makes it fail. Such a run ends with the status "warning" and the number of test cases that found
no device. A gpu run under the 1.4 cap also ends with "warning" when host-image-copy cases were skipped (the device or a
format lacks the 1.4 path, §8.1); under the 1.3 cap those skips are expected and only reported in the detail. The
golden run reports the device class that rendered, read from the harness's log lines
(Tests/Source/Support/GoldenImage.cpp), and ends with "warning" when goldens are missing for that device class (smoke
mode) or when --update-golden wrote candidates into Tests/Golden/<DeviceClass>/, which must be reviewed (the git diff)
before they are committed. A device class without an image's golden while another class of the same vendor has it (the
driver's major version changed; M18's device-class check) fails that test case, never smoke-tests it, and the step's
detail names the images and points to the rename procedure (Tests/Golden/README.md). A failed comparison writes
<Name>-actual.png, <Name>-expected.png and <Name>-diff.png into bin/TestResults/Golden/.

Skipped test cases (Roadmap rule 3, Docs/Decisions/0004-contract-stub-gate.md): after every run of the Tests binary
(unit, gpu, golden), it lists the test cases the run's filters select, skipped ones included (doctest --no-skip
--list-test-cases --reporters=xml --out=<file>; each test case carries its suite and its doctest::skip flag). The only
test cases that may stay skipped are the child-process targets of the ChildTargets suite (Test::ChildTargetSuite): a
skipped test case in any other suite, such as a contract task's not yet implemented test, fails the run and is named.
--allow-skips (contract mode, a contract checkpoint's targeted runs on a milestone branch, ADR 0028 decision 11;
PreCommit.py --contract and CI.py --contract pass it too, but no gate run of the backlog program uses them) reports them
without failing. The counts are in the step detail and, with --json, in the step's "skipCheck" object.

User data of the Tests runs (the "Milestone review" of Docs/Decisions/0029-m18-contract.md): every Tests process of
the unit, gpu and golden suites gets --user-data-dir=bin/TestResults/<report stem>/UserData (run_user_data, from
Lib/paths.py's tests_run_user_data; <report stem> as the JUnit file's, such as Gpu-Debug-Vulkan14), so its Tests.log
(<root>/<product>/Logs/, appended to and rotated as in any root) and the crash report of a crash or a failed assertion
(<root>/<product>/Crashes/crash-<epoch>-<pid>.txt, with a .dmp minidump on Windows) stay in the checkout's bin/ and
never reach the user's real user-data folder; the listing of skipped test cases gets a temporary root. The root is
never emptied: every run of that suite and configuration in the checkout shares it, and two can overlap (a unit run
takes no machine lock). A run names only the crash reports its own Tests process wrote (new since the run started, with
that process's id in the name): each is printed as a "CRASH REPORT: <path>" line and named in the step's detail, and
with --json the step holds "userData" and "crashReports". The crash handler of a Tests process also reports an exit
through exit() or ExitProcess during doctest's run (Windows; Architecture §15.2). A run that ends with a non-zero exit
code, no failed test case and no crash report of its own names in its detail, from the log files below its root, the
last test case its process started (the Tests binary logs "Test case of process <pid>: <name>" as each case starts) and
the last LOG_LINES_IN_DETAIL lines that thread logged; with --json the step holds "lastTestCase" and the last
LOG_LINES_IN_DATA lines as "lastLogLines"; so does a run that timed out. A run that did not run its selection to its
end also names the cases of its selection it never reached, from the skip check's listing above, which also runs
after a timeout: for a run that timed out or whose process ended with a non-zero exit code and without its report (its
JUnit report with --junit, doctest's summary without it), as a test case past its time limit (exit code 5) or a crash
ends it, those after the last case its log started, or all of them when the log names none (shards.unreached_cases);
for one whose process ended with a non-zero exit code after writing its JUnit report, as doctest's fatal-condition
handler writes it for a case that crashed, those its report lacks (shards.absent_cases, a case's passes through its
subcases counting for it). Their count and the first go in its detail, every one in "notRun" and, with --junit, as an
error row of its report (written for a run without one, appended to the one it wrote), named as the case. A listing
that fails names none, and leaves the report and the status as they are.

The automation suite (Roadmap M4, Docs/Decisions/0008-m4-decisions.md decisions 33 and 34; its skip rule is
decision 16):
  - The tests start editors themselves (Tests/Automation/harness.py, the bridge's launcher); ENGINE_AUTOMATION_CONFIG
    names the configuration whose editor they use. A missing editor build or virtual environment fails the run (exit
    code 3); Python tests never skip, so a skipped test fails it too (--allow-skips reports them instead).
  - Method coverage: every engine_client call is appended to the file ENGINE_AUTOMATION_COVERAGE names. After the run,
    `Editor --headless --renderer none --dump-reference <dir>` lists the registered methods (Methods.json leaves out the
    debug.* test hooks), and the run fails naming every registered method no Python test called. With --filter the
    gate is not checked, because a partial run cannot cover every method.
  - --filter takes comma-separated unittest -k patterns on test ids ("test_batch", "*Launcher*,test_client").
  - Without --timeout, the Debug run is bounded by 7200 s (DEBUG_AUTOMATION_TIMEOUT_SECONDS: it took 1,562 s on an
    unloaded machine and 3,210 s at the phase-3 setup gate on 2026-11-11, with the scaffold check's 1,800 s bound
    inside it, so the bound stays above that test's own bound, now 3,600 s, plus the rest of the suite;
    Docs/Decisions/0039-script-budget-cpu-time.md decision 5) and the Release run by 3600 s
    (RELEASE_AUTOMATION_TIMEOUT_SECONDS: it took 1,471.5 s at phase 13's gate on 2026-12-14, 82 % of the 1800 s it had,
    and the plan projects about 2,150 s at phase 16's gate; the same decision's 2026-12-14 amendment); the bound only
    catches a hang.
  - Tests that need a rendering editor (the screenshot methods, Docs/Decisions/0009-m5-decisions.md decision 33) probe
    for a Vulkan device first (Tests/Automation/harness.py, require_gpu). Without one they print the GPU suite's
    no-device line and pass without running, which ends the run with the status "warning" like a gpu run; with
    --require-gpu (ENGINE_AUTOMATION_REQUIRE_GPU=1 for the tests) they fail instead.

The feature suite (Docs/Decisions/0022-m14-contract.md decision 7) runs `Editor --headless --project
Projects/FeatureTest --run-tests --strict --audio-device none --expect-no-gpu-errors --junit <report>` per
configuration, with --user-data-dir in a temporary directory. --strict reads the committed project strictly: an unknown
field or component in its .eproj, scenes or prefabs is an error, not a warning (Architecture §6); the export and
determinism suites' editors take it too. With --junit the report is bin/TestResults/Feature-<Config>.xml and the
editor's JSON report lands beside it as Feature-<Config>.json; without it both live in a temporary directory that is
removed. It fails, printing one "UNCOVERED gate <g> (Editor): <id>" line per gap, when the editor exits non-zero, when
any of the gates 1, 1b, 2, 3, 4 and 9 is absent, unevaluated or failed, when a case row is skipped, and when any file
under Projects/FeatureTest outside Library/ differs from a byte snapshot taken before the run. An .hdr import needs the
GPU baker, so the run needs a Vulkan device: without one it prints the GPU suite's no-device line and passes without
running, as a warning, unless --require-gpu is given (Scripts/Lib/coverage.py reads and evaluates the report).

The export suite (Docs/Decisions/0024-m15-contract.md decision 9) needs a Vulkan device, like the feature suite: without
one it prints the no-device line and passes without running, as a warning, unless --require-gpu is given. It copies
Projects/FeatureTest with Library/ into a temporary directory, starts the Release editor on the copy (`--headless
--renderer vulkan --audio-device none --automation --strict`) and, per configuration, calls project.export {config,
testing: true}, moves the package to bin/Exports/<Config>/FeatureTest/ (Scripts/Lib/exports.py) and runs
`<package>/FeatureTest --headless --feature-test` (Release adds --expect-no-gpu-errors). With --junit the run's working
directory is the repository root, so its reports are bin/TestResults/FeatureTest-<Config>.{json,xml}; without it, a
temporary directory. A configuration fails when the export or the run fails (printing the end of
<package>/bin/TestUserData/FeatureTest/Logs/FeatureTest.log), when the run's user data is not in
<package>/bin/TestUserData/FeatureTest or a folder named after the product exists beside it, when
coverage.evaluate_feature_report against the configuration's own mode fails ("UNCOVERED gate <g> (<Mode>): <id>"
lines), and when the report's Api.Debug suite row does not count exactly one break (exports.debug_break_failures:
Debug.Break stays a counted no-op in the shipping binary, ADR 0024 decision 6). With both configurations, the "merge
coverage" step merges the Editor report (--editor-report, default bin/TestResults/Feature-Release.json) with both
exported ones and prints one "merge: <rule>: <subject>" line per failure; an Editor report older than the Release editor
or a FeatureTest file outside Library/ (or missing) fails with exit code 3 naming `Test.py --suite feature --config
Release --junit`, which is never rerun here. With --junit it writes bin/TestResults/Export.xml: "export <Config>" per
configuration and "merge coverage".

The determinism suite (ADR 0022 decision 7, ADR 0024 decision 10, §15.1 T3d) has four runs (exports.DETERMINISM_RUNS):
Debug selects Editor Debug, Release Editor Release and Exported Release, Dist Exported Dist. Each editor run copies
Projects/FeatureTest without Library/ into a temporary directory, starts `Editor --headless --renderer none
--audio-device none --automation --strict` on it and runs input.replay {path, verify: true, strictHash: true} for every
file Testing.Replays matches (the editor's glob rules), then the input check of each one with input events (it must
fail input.replay {verify, strictHash, withoutInput, continuePastCheckpoint}, M16 friction S2-01; a run without input
that differed only at checkpoints and still reached the recorded final hash prints games.input_check_warning's line, a
warning that never fails the step, Docs/Decisions/0030-m19-contract.md decision 3); it needs no GPU. An exported run
reads the "replay:<path>" rows of bin/TestResults/FeatureTest-<Config>.json, which the export suite of the same tree
wrote, and is never rerun: a report older than the <Config> Runtime, the Release editor or a FeatureTest file outside
Library/ (or missing) fails the step with exit code 3 naming `Test.py --suite export --junit` under --require-gpu, and
otherwise leaves that run out of the comparison with the reason, as a warning. A replay fails when an editor run's
verification or input check fails, when a run has no hash, when a hash differs from the committed FinalStateHash, or
when the runs disagree. With --junit it writes bin/TestResults/Determinism.xml, one test case per replay, whose failure
lists each run's hash. A project whose Testing.Replays matches nothing ends as a warning.

The games suite (Docs/Decisions/0026-m16-contract.md decisions 7 and 8; Docs/Decisions/0027-m17-contract.md decision
4) runs over the staged game projects (Scripts/Lib/games.py discover_projects in index mode: every directory directly
below Projects/ or Tests/Projects/ whose root holds one staged *.eproj, Projects/FeatureTest excluded); a project found
on disk but not staged gets one passed step, "games <Name>", and nothing else, and without any project the suite passes
with one step, "games". <Name> in the names of the steps and reports is the .eproj's file stem, so staged projects that
share a stem or a Name (the staged .eproj's, whose Dist packages would share a directory) fail the "games" step before
any project runs (games.check_distinct_projects, Docs/Decisions/0030-m19-contract.md decision 12). Per project:
  - "games <Name> audit": Scripts/Lib/provenance.py's audit of the staged files (the acceptance mode, as
    Scripts/AuditProvenance.py --project runs it), failing with each finding's code and path;
  - "games <Name> Editor <Config>" for Debug and Release: the project's staged blobs materialized into a temporary
    directory (no Library/, no Build/), the strict rendering editor of that configuration on them (`--headless
    --renderer vulkan --audio-device none --automation --strict --expect-no-gpu-errors`, with --user-data-dir and
    --export-root in the temporary directory), then first the copy's build settings (games.check_build_settings:
    StartScene and Export.BuildScenes set, as the demo acceptance of Roadmap M17, M25 and M27 asks, and
    Export.BuildScenes listing StartScene, the demos' convention; its lines come first, and the other checks run either
    way), script.check and project.validate (warnings included) clean, project.upgrade {dryRun: true} without a changed
    file (each one names `Editor --headless --project <dir> --upgrade`), and test.run {} passed in Editor mode with a
    suite row for every Testing.Suites entry of that mode, no skipped case row and a passing "replay:<path>" row at the
    committed FinalStateHash for every replay Testing.Replays matches; at least one of those replays must have input
    events (games.check_replay_acceptance: a game whose Testing.Replays matches no replay, or only replays without
    input, fails, as the demo acceptance of Roadmap M16, M17, M25 and M27 asks); every such replay with input events
    must then fail input.replay {verify, strictHash, withoutInput, continuePastCheckpoint} (the input check, M16
    friction S2-01: a replay whose verification passes without its input proves nothing; one whose run without input
    differed only at checkpoints and reached the recorded final hash is printed as games.input_check_warning's warning,
    which never fails the half, Docs/Decisions/0030-m19-contract.md decision 3); a .replay below Assets/ that
    Testing.Replays leaves out fails it; after session.shutdown the editor must exit 0 and the copy must be unchanged
    outside Library/. For a game with a native module (a Native/ directory, Docs/Decisions/0030-m19-contract.md
    decision 35; Windows only), games.prepare_native_editor first writes the user's "Allow native code" preference into
    the editor's user data and builds the module of the editor's configuration into the copy's Library/Native/Builds/
    with Scripts/BuildNative.py, so the strict editor opens the project with its module loaded; a module that does not
    build fails the half with its first error, and the Dist half's editor gets the same preparation;
  - "games <Name> Dist", which the Release editor drives (in the Release half's session when Release runs too):
    project.export {config: Dist, testing: true, featureTest: true} (waited for --timeout plus the 1800 s bound of the
    export's own feature-test run, and for a game with Native/ plus the 4200 s bound of its native Runtime build, as is
    the plain export below), whose result's executable must lie below its outputDirectory and whose manifest
    (Game.json, on macOS in the bundle's Contents/Resources) names the game (games.read_game_name), each a one-line
    failure otherwise, installed to bin/Exports/Dist/<Game>/, <Game> being that Name (ProjectSettings::Name, after which
    the exporter names the executable and the testing user data, whatever the file stem), without the testing user data
    the export's own feature-test run left in the package; the package's executable run with `--headless
    --feature-test` in a temporary working directory (so the export suite's FeatureTest-Dist reports are never
    touched), its exit code (printing the end of its log), its user data (bin/TestUserData/<Game>/ in the package,
    holding Logs/<exe>.log, named after the executable's stem as the Runtime names it, Architecture §4.4), its report in
    Dist mode, each replay's hash against the committed one, every editor half of the run and the hashes the export's
    featureTest reported (games.check_feature_test, Docs/Decisions/0030-m19-contract.md decision 10), and
    games.check_replay_acceptance; then a plain project.export {config: Dist,
    smokeTest: true}, whose smoke test must exit 0 (one that did not run warns, and fails with --require-gpu). In a
    session of its own (a run without Release), whatever fails after these checks (a refused session.shutdown, a broken
    connection, a timeout, the editor's exit code) fails it too.
The builds the requested halves need (each editor half's editor; the Release editor and the Dist Runtime for the Dist
half) are looked up after the audits: a missing one fails its half with exit code 3. Then the device is probed once;
without one the editor and Dist halves pass without running, as warnings, unless --require-gpu is given, and nothing
is copied or started. With --junit it writes bin/TestResults/Games-<Config>.xml per requested configuration (the audit
and suite-level steps in the first one), Games-<Name>-Editor-<Config>.json (the test.run document) and
Games-<Name>-Dist.{json,xml} (the exported run's reports).

--merge-coverage <Editor.json> <Release.json> <Dist.json> runs only the cross-mode union merge of §15.6
(coverage.merge_coverage, decision 6) and prints one "merge: <rule>: <subject>" line per failure; it exits 0 when the
union covers every registered entry and every report passed, 1 otherwise. A report that does not exist or cannot be read
is a mode without a report: "merge: report: <mode>" for its position, exit 1.

Sanitized runs (the hardening stage, Docs/Decisions/0024-m15-contract.md decision 12): --build-root <dir> takes the
executables from <dir>/<OutputDir>/ instead of bin/<OutputDir>/ (the AddressSanitizer workspace builds into
bin-int/Asan/bin), and --sanitizer address gives every process the suite starts the AddressSanitizer environment
(Scripts/Lib/hardening.py asan_environment: ASAN_OPTIONS and the runtime's directory first on PATH, so the sanitized
executables and every child they start load MSVC's runtime; exit code 3 when the runtime is missing). The step names
gain " (ASan)" and the reports the suffix -Asan (Unit-Release-Asan.xml, Feature-Release-Asan.{xml,json}); every
"ERROR: AddressSanitizer:" line a process prints is collected into the step's detail and fails the step.
--test-timeout-scale <s> passes --test-timeout-scale=<s> to the Tests binary, which multiplies every per-test-case
limit. --fuzz-scale <s> passes --fuzz-scale=<s> to the unit suite's Tests runs (each fuzz case runs round(count * s)
iterations, at least its minimum, Tests/Source/Support/Fuzz.h). Without it the Debug unit run passes --fuzz-scale=0.1,
so it executes the first tenth of each fuzz case's sequence, and the Release unit run passes none and executes every
count (the product owner's decision, Docs/Decisions/0024-m15-contract.md decision 14; the hardening stage runs
1,000,000 per reader).
--exclude-test-suites <names> leaves those doctest test suites out of the unit suite's Tests runs, besides GPU and
Golden: the hardening stage's sanitized unit run leaves out Fuzz, whose cases its fuzz step runs over a superset of the
same iterations.
--debug-heap (Windows only; the unit, gpu and golden suites; the hardening stage's debug-heap GPU step,
Docs/Decisions/0029-m18-contract.md) starts each Tests process on the Windows debug heap (Scripts/Lib/debugheap.py:
under a debugger that detaches at the loader's initial breakpoint, so every heap of the process, the graphics driver's
included, checks block tails, fills freed blocks and validates parameters, while its crash handler still reports a
crash; the processes it starts run on their own heaps). The step names gain " (debug heap)" and the reports the suffix
-DebugHeap (Gpu-Debug-Vulkan14-DebugHeap.xml).
--parallel <n> (the unit suite; the hardening stage's sanitized unit run, Docs/Decisions/0060-skerries-engine-program.md
decision 3, and the gates' Debug unit runs, CI.py's unit stage and PreCommit.py's unit step, Lib/scripts.py
unit_run_arguments, Docs/Decisions/0085-phase-12-setup.md decision 1, item 2; Scripts/Lib/shards.py) lists the run's
selection once, skipped cases included (list_test_cases: also the run's skip check, as above), then cuts the cases that
are not skipped, in the order the Tests binary runs them, into contiguous shards, each run by its own Tests process with
doctest's --first=<a> --last=<b> (which count only the unskipped cases that pass the filters, in that order), so every
case runs in exactly one shard; n processes run at a time, and as one ends the next shard starts, the dearest expected
first. The shards hold about 120 s of measured work each (shards.shard_count; at least n of them, 100 cases each without
a measurement): a sanitized process keeps the memory its work took, so small shards bound each process's memory. The
cuts follow the per-case costs kept in <git common directory>/test-costs/<report stem>.xml for every checkout (a case
they lack at the measured average; without them, equal case counts): a run whose shards all passed replaces the costs of
the cases it ran and keeps the others' (shards.keep_costs), so a run of part of the suite (--filter, more
--exclude-test-suites, a contract run's skipped cases) never drops the rest. Each shard has its own JUnit report, output
and user-data root (bin/TestResults/<report stem>/Shard<k>.xml, Shard<k>.log and Shard<k>/UserData) and its own timeout,
set as it starts: five times its expected time and at least 1,200 s (shards.shard_timeout), within what is left of the
run's bound (--timeout or the default above, which the listing and the shards share); a shard past it is ended with its
processes, one without a measurement gets what is left of the bound, and one the bound leaves unstarted fails as a
timeout. A shard fails as a plain run does (a failed case, an exit code with its last test case, a crash report of its
own, an AddressSanitizer line), when it times out (naming the last test case its log started) and when its report holds
other cases than its range; the step fails naming each failed shard ("shard <k>/<n>: ..."), as its failures are named. A
shard that times out, that ends with a non-zero exit code and without its report (a test case past its time limit, a
crash) or that the bound leaves unstarted also names the cases of its range it never reached
(shards.unreached_cases: those after the last case its log started, or its whole range when the log names none), and
so does one whose report lacks cases of its range (shards.absent_cases, the "did not run" problems of its report, as
when doctest's fatal-condition handler wrote it for a case that crashed): their count and the first in its detail, and
each one as an error row of its report (appended to the one it wrote), named as the case, and in "notRun", so a rerun
can pass them to --filter (Docs/Decisions/0085-phase-12-setup.md decision 1, item 3); the run still fails, and
nothing reruns them. The shards' reports merge into the run's (--junit), one test suite per shard naming it in a "shard"
property; the run's report is removed before it starts, and a run that fails before the merge (no executable, a listing
that fails, a shard that cannot start, a merge that fails) writes one naming the failure instead. The step counts its
selection's test cases ("selectedCases") apart from the passes through their subcases that the reports hold
("testCases", "passed", "failed"). With --json it holds "shards", each one's range, start, expected and actual seconds,
timeout, exit code, peak private and resident memory, "status", "outcome" (passed, failed, crashed, timed out or not
started), "detail" and, for one that did not run to its end, "notRun"; the shards' wall time, the largest peak private
memory of a shard, the least available memory of the machine seen and every shard's "notRun" in run order.

Machine-wide locks (Scripts/Lib/locks.py; Docs/Architecture.md §2.3, ADR 0028 decision 16): before its first suite, a
run that includes a GPU-using suite (gpu, golden, feature, automation, export, determinism or games; --update-golden
is a golden run) takes the GPU lock, shared by every checkout of the repository, and holds it to its end, so one GPU
run goes at a time; every other run only waits until no gate (CI.py) runs. Both wait while a gate runs, unless the run
is inside it or inside another run that holds a lock (Hardening.py's suites). The wait reports the holder (pid,
worktree, command) and lasts at most --lock-timeout seconds (exit code 5); --no-wait fails at once instead (exit code
3). --merge-coverage takes no lock.

--junit writes bin/TestResults/<Suite>-<Config>[-<Cap>].xml (JUnit; test suite named "<Suite>.<Config>[.<Cap>]", where
<Cap> is Vulkan13 or Vulkan14 for the gpu suite; the automation suite has one test suite per test directory and one for
the coverage gate; the feature suite keeps the editor's own suites FeatureTest and FeatureTest.coverage; the determinism
suite writes Determinism.xml). The console then shows a summary and every failure parsed from that file instead of
doctest's console reporter. If the test process dies before writing it, a JUnit file with one error test case records
the crash.

It works from any directory (Docs/Architecture.md §2.3): a relative path given on its command line is resolved against
the caller's directory, then main() makes the repository root of its own checkout the working directory.

Exit codes: 0 every requested suite that exists passed, 1 a suite failed or none of the requested suites exists
yet, 2 usage error, 3 a test executable or the MCP virtual environment is missing (build it, or run Setup.py), a
report the export or determinism suite reads is missing or stale (run the suite that writes it), a game's
provenance files are missing or git fails, or --no-wait found a machine lock held, 5 timeout (of a run, or of the wait
for a machine lock).
"""

from __future__ import annotations

import platform
import sys

if sys.version_info < (3, 10):
    sys.exit(f"Test.py requires Python 3.10 or newer (this is Python {platform.python_version()})")

import argparse
import collections
import dataclasses
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ElementTree
from collections.abc import Iterator, Sequence
from pathlib import Path
from typing import Any

from Lib import coverage, debugheap, exports, games, hardening, locks, native_build, paths, provenance, shards
from Lib.process import (
    ToolNotFoundError,
    child_environment,
    describe_exit_code,
    format_command,
    query_process_memory,
    run_captured,
    run_streamed,
    start_to_file,
    terminate_tree,
)
from Lib.report import (
    EXIT_FAILED,
    EXIT_INIT_FAILED,
    EXIT_SUCCESS,
    EXIT_USAGE,
    Console,
    Status,
    Step,
    configure_stdio,
    emit_json,
    overall_exit_code,
    write_junit,
)

SUITE_TIMEOUT_SECONDS = 1800.0
# The Debug automation suite's bound without --timeout (Docs/Decisions/0039-script-budget-cpu-time.md decision 5 and its
# 2026-11-11 amendment): that run took 1,562 s on an unloaded machine, so SUITE_TIMEOUT_SECONDS timed it out beside
# PreCommit's other suites. At the phase-3 setup gate (2026-11-11) it took 3,210 s, of which 1,800 s were the
# byte-for-byte scaffold check reaching its own bound (SCAFFOLD_CHECK_TIMEOUT_SECONDS in
# Tests/Automation/test_feature_test.py, now 3,600 s); this stays above that test's bound plus the rest of the suite,
# about 1,410 s at that gate. Like every run's bound, it only catches a hang.
DEBUG_AUTOMATION_TIMEOUT_SECONDS = 7200.0
# The Debug unit suite's bound without --timeout (the same decision): that run took 1,212 s beside the phase's other
# worktrees and passed SUITE_TIMEOUT_SECONDS under heavier load, three times its unloaded time of about 880 s then.
# Raised from 3,600 s at phase 11's landing (the 2026-12-08 amendment): one Tests process ran it in 3,170 s at phase
# 10's gate, and phase 11's cases project it to about 3,270 s.
DEBUG_UNIT_TIMEOUT_SECONDS = 5400.0
# The bound of each Debug gpu run, one per API cap, without --timeout (the same decision's 2026-11-25 amendment): at
# phase 8's gate (2026-11-25) the Vulkan 1.4 run reached SUITE_TIMEOUT_SECONDS after 497 of its about 702 cases. Nothing
# hung: the suite had 631 cases at phase 7's gate (1,286 s and 1,218 s per cap), and each case got slower, since
# creating the renderer's pipelines on a case's device went from a 2.1 s median for 77 pipelines at that gate to 4.9 s
# for 91. At the 3.6 s a case measured, one cap needs about 2,550 s. Raised from 3,600 s at phase 11's landing (the
# 2026-12-08 amendment): phase 10's gate took 2,500 s and 2,517 s per cap for 770 cases, and the merged tree's 801
# cases project to about 3,300 s per cap, the pipelines' creation on each case's device at a 5.0 s median for 108
# against 3.8 s for 99. Like every run's bound, it only catches a hang.
DEBUG_GPU_TIMEOUT_SECONDS = 5400.0
# The Release automation suite's bound without --timeout (the same decision's 2026-12-14 amendment, before phase 14
# forks): at phase 13's gate (2026-12-14) that run took 1,471.5 s for its 1,125 tests, 82 % of SUITE_TIMEOUT_SECONDS,
# which bounded it until then. Nothing timed out: the plan projects it at about 1,620 s at phase 14's gate, 1,850 s at
# phase 15's and 2,150 s at phase 16's, so the bound is raised before the growing suite reaches it. Like every run's
# bound, it only catches a hang.
RELEASE_AUTOMATION_TIMEOUT_SECONDS = 3600.0
# The bound of each golden run, in any configuration, without --timeout (the same amendment): at phase 13's gate the
# Release run of its 78 goldens took 844.3 s within SUITE_TIMEOUT_SECONDS, which bounded it until then; phase 14's
# far-twin renders add about 650 s, and the plan projects the run at about 1,500 s at phase 14's gate, 1,820 s at phase
# 15's and 2,250 s at phase 16's. Like every run's bound, it only catches a hang.
GOLDEN_TIMEOUT_SECONDS = 3600.0
# The bound of the package's --feature-test run inside project.export {featureTest: true} (RunTimeout in
# Editor/Source/EditorCore/Export/ExportFeatureTest.cpp, Exporter.h step 6a): the games suite's Dist half waits that
# much longer for such an export than --timeout, which bounds the export's other phases and the smoke test.
EXPORT_FEATURE_TEST_RUN_SECONDS = 1800.0
# The bound of a game's native Runtime build inside project.export (NativeBuildBoundSeconds in
# Editor/Source/EditorCore/Native/NativeBuild.h, Exporter.h step 3a: its wait for the machine-wide build lock and the
# build): the Dist half waits that much longer for each export of a game with Native/ (dist_export_timeout).
EXPORT_NATIVE_BUILD_SECONDS = 4200.0
# The doctest suites of the device-dependent stages (Tests/Source/Support/HeadlessGpuFixture.h: Test::GpuSuite and
# Test::GoldenSuite). The unit stage runs every other suite (§15.8).
GPU_TEST_SUITE = "GPU"
GOLDEN_TEST_SUITE = "Golden"
UNIT_EXCLUDED_TEST_SUITES = f"{GPU_TEST_SUITE},{GOLDEN_TEST_SUITE}"
DOCTEST_SUMMARY_PATTERN = re.compile(
    r"\[doctest\] test cases:\s*(\d+)\s*\|\s*(\d+) passed\s*\|\s*(\d+) failed\s*\|\s*(\d+) skipped"
)
# The doctest suite of the test cases that only run in a child process spawned by another test: Test::ChildTargetSuite
# (Tests/Source/Support/TestOptions.h). They are the only test cases that stay skipped (Docs/Decisions/
# 0003-m1-contract-decisions.md decision 7).
CHILD_TARGET_SUITE = "ChildTargets"
# The name of a crash report a process writes in its crash report folder (Lib/paths.py's crash_report_folder; Engine/
# Source/Engine/Platform/CrashHandler.cpp, FormatCrashReportStem): crash-<epoch>-<process id>[-<attempt>].txt.
CRASH_REPORT_NAME_PATTERN = re.compile(r"^crash-\d+-(\d+)(?:-\d+)?\.txt$")
# A line of a log file (Lib/paths.py's log_folder; Engine/Source/Engine/Core/Log.cpp, FilePattern): "[<date> <time>]
# [<thread id>] [<logger>] [<level>] <message>". It names the thread, not the process.
LOG_FILE_LINE_PATTERN = re.compile(r"^\[[^\]]*\] \[(?P<thread>\d+)\] \[[^\]]*\] \[[^\]]*\] (?P<message>.*)$")
# The message a Tests process that is not a child logs on doctest's thread as it starts a test case (Tests/Source/
# Support/TestCaseTracker.h, FormatTestCaseLogLine).
TEST_CASE_LOG_PATTERN = re.compile(r"^Test case of process (?P<process>\d+): (?P<name>.*)$")
# A rotated log file of the Tests binary, <stem>.<n>.log (Lib/paths.py's log_folder).
ROTATED_LOG_PATTERN = re.compile(r"^(?P<stem>.+)\.(?P<index>\d+)\.log$")
# How many of its last log lines a Tests run that ended without a crash report names: in the step's detail (each cut at
# LOG_LINE_LENGTH_IN_DETAIL characters) and in its JSON data.
LOG_LINES_IN_DETAIL = 3
LOG_LINE_LENGTH_IN_DETAIL = 200
LOG_LINES_IN_DATA = 20
# The Tests binary's own exit codes besides doctest's 0 and 1 (Tests/Source/TestMain.cpp, Architecture §4.1), each an
# end its log announces, so a run that ends with one and no crash report was not ended from outside.
TESTS_EXIT_CODE_MEANINGS = {
    2: "a malformed option",
    3: "an initialization that failed",
    4: "a crash or failed assertion whose report could not be written",
    5: "a test case past its time limit",
}
LISTING_TIMEOUT_SECONDS = 120.0
UNEXPECTED_SKIPS_IN_DETAIL = 3
NAMES_IN_DETAIL = 4
# A sharded unit run (--parallel, Lib/shards.py): the seconds between two looks at its shard processes, at which each
# one's memory is sampled, its timeout checked and the next shard started in place of one that ended, and the lines of
# a failed shard's output it prints.
SHARD_POLL_SECONDS = 2.0
SHARD_OUTPUT_TAIL_LINES = 60
# The outcome a shard's --json entry names (evaluate_shard): its cases passed; its report counts a failed case, its
# output holds an AddressSanitizer report, it ran other cases than its range or it ended without a report and a
# zero exit code; it ended with another exit code and without its report or with a crash report of its own; its
# timeout ended it; or the run's bound ran out before it started.
SHARD_PASSED = "passed"
SHARD_FAILED = "failed"
SHARD_CRASHED = "crashed"
SHARD_TIMED_OUT = "timed out"
SHARD_NOT_STARTED = "not started"
SHARD_OUTCOMES = (SHARD_PASSED, SHARD_FAILED, SHARD_CRASHED, SHARD_TIMED_OUT, SHARD_NOT_STARTED)
# How the error row of a test case that a Tests process never reached begins (a shard or plain run that timed out,
# ended without its report or ended early after writing it, or a shard that did not start; write_crash_junit,
# append_not_run, shards.unreached_cases, shards.absent_cases), followed by why.
NOT_RUN_MESSAGE_PREFIX = "not run: "

# The Vulkan API caps of the gpu suite (§8.1): the Tests option --vulkan-api=<cap>. 1.4 is also the cap of a run
# without the option.
VULKAN_API_CAPS = ("1.4", "1.3")
# The cap whose runs must exercise the Vulkan 1.4 paths: a skipped host-image-copy case there is a warning.
FULL_API_CAP = "1.4"
# The log line Test::ReportGpuUnavailable writes for a GPU test case without a device (HeadlessGpuFixture.cpp).
NO_DEVICE_PATTERN = re.compile(r"GPU test without a device \(passes without running\): (?P<reason>.*)$")
# The log line of a host-image-copy case the device cannot run (HostImageUploadTests.cpp, ReportHostCopySkipped).
HOST_COPY_SKIP_PATTERN = re.compile(r"Host image copy skipped for (?P<case>'[^']*' \([^)]*\)): (?P<skip_reason>.*)$")
# The log lines of the golden harness (GoldenImage.cpp): "Golden image '<name>' on device class '<class>'" followed by
# ": matched", ": goldens missing", ": wrote the candidate", ": device class changed" or " does not match".
GOLDEN_PATTERN = re.compile(
    r"Golden image '(?P<name>[^']+)' on device class '(?P<device>[^']+)'"
    r"(?::\s(?P<event>matched|goldens missing|wrote the candidate|device class changed)|\s(?P<mismatch>does not match))"
)
# The first line of every AddressSanitizer report ("==1234==ERROR: AddressSanitizer: heap-buffer-overflow on ...").
SANITIZER_ERROR_PATTERN = re.compile(r"ERROR: AddressSanitizer: .*$")
REPORTED_LINES_PATTERN = re.compile(
    f"{NO_DEVICE_PATTERN.pattern}|{HOST_COPY_SKIP_PATTERN.pattern}|{GOLDEN_PATTERN.pattern}|"
    f"{SANITIZER_ERROR_PATTERN.pattern}"
)
# --sanitizer: the sanitizers Test.py knows, with the label of their step names and the suffix of their report stems.
SANITIZERS = {"address": ("ASan", "Asan")}
# --debug-heap (the hardening stage's debug-heap GPU step, Docs/Decisions/0029-m18-contract.md): the label of its step
# names and the suffix of its report stems, and the suites whose Tests runs take it.
DEBUG_HEAP_LABELS = ("debug heap", "DebugHeap")
DEBUG_HEAP_SUITES = ("unit", "gpu", "golden")
# The --fuzz-scale of the unit runs that pass no --fuzz-scale, by configuration (Docs/Decisions/0024-m15-contract.md
# decision 14, approved by the product owner): Debug executes the first tenth of each fuzz case's sequence (at least its
# minimum); Release, absent here, executes every count.
DEFAULT_FUZZ_SCALES = {"Debug": 0.1}

# The automation suite (§15.7): its test directories, the runner, and the environment the tests read.
AUTOMATION_TEST_DIRECTORIES = (paths.REPOSITORY_ROOT / "Tests" / "Automation",
                               paths.REPOSITORY_ROOT / "Tools" / "MCP" / "tests")
UNITTEST_RUNNER = paths.REPOSITORY_ROOT / "Scripts" / "Lib" / "unittest_runner.py"
MCP_VENV = paths.REPOSITORY_ROOT / "Tools" / "MCP" / ".venv"
RUNNER_EXIT_SKIPPED = 4  # unittest_runner.py: every test passed, but some were skipped
AUTOMATION_CONFIG_VARIABLE = "ENGINE_AUTOMATION_CONFIG"
AUTOMATION_COVERAGE_VARIABLE = "ENGINE_AUTOMATION_COVERAGE"
# --require-gpu for the tests that start rendering editors (Tests/Automation/harness.py).
AUTOMATION_REQUIRE_GPU_VARIABLE = "ENGINE_AUTOMATION_REQUIRE_GPU"
# Settings of the bridge and the tests that a developer's environment must not leak into the suite.
AUTOMATION_CLEARED_VARIABLES = ("ENGINE_MCP_TRANSCRIPT", "ENGINE_MCP_USER_DATA_DIR")
DUMP_REFERENCE_TIMEOUT_SECONDS = 300.0
COVERAGE_CASE_NAME = "Method coverage: every registered method has at least one Python test"
UNCOVERED_IN_DETAIL = 5

# The feature and determinism suites (ADR 0022 decision 7): the FeatureTest project, the Library/ directory that both
# leave out (the editor's import cache), the options of the rendering editor's device probe (Tests/Automation/harness.py
# GPU_EDITOR_ARGUMENTS) and the text of the no-device line the GPU suite and the automation harness print.
FEATURE_PROJECT = paths.REPOSITORY_ROOT / "Projects" / "FeatureTest"
FEATURE_PROJECT_FILE = FEATURE_PROJECT / "FeatureTest.eproj"
PROJECT_CACHE_DIRECTORY = "Library"
# A project's export output (project.export without --export-root writes <Project>/Build/), which no copy takes.
PROJECT_BUILD_DIRECTORY = "Build"
GPU_PROBE_ARGUMENTS = ("--gpu-validation=sync", "--expect-no-gpu-errors")
GPU_PROBE_TIMEOUT_SECONDS = 120.0
NO_DEVICE_TEXT = "GPU test without a device (passes without running): "
FAILURES_IN_DETAIL = 3
DETERMINISM_REPORT_STEM = "Determinism"
EDITOR_SHUTDOWN_TIMEOUT_SECONDS = 60.0

# The export suite (Docs/Decisions/0024-m15-contract.md decision 9): its JUnit file, the options of the exporting editor
# (a rendering one: the FeatureTest export bakes Gradient.hdr), the project lock file a copy leaves out, the Editor
# report its merge reads by default, the name of the merge step and the lines of a failed run's log it prints.
EXPORT_REPORT_STEM = "Export"
# The feature, determinism and export suites read the committed FeatureTest strictly: unknown fields and components in
# its .eproj, scenes and prefabs are errors instead of warnings (Architecture §6; the editor reads every project it
# opens so, through --project and project.open alike).
STRICT_EDITOR_ARGUMENT = "--strict"
EXPORT_EDITOR_ARGUMENTS = ("--headless", "--renderer", "vulkan", "--audio-device", "none", "--automation",
                           STRICT_EDITOR_ARGUMENT)
DETERMINISM_EDITOR_ARGUMENTS = ("--headless", "--renderer", "none", "--audio-device", "none", "--automation",
                                STRICT_EDITOR_ARGUMENT)
PROJECT_LOCK_FILE = "Editor.lock"
DEFAULT_EDITOR_REPORT = paths.TEST_RESULTS_ROOT / "Feature-Release.json"
MERGE_STEP_NAME = "merge coverage"
LOG_TAIL_LINES = 40

# The games suite (Docs/Decisions/0026-m16-contract.md decision 8): the strict rendering editor of the editor halves and
# of the Dist half's exports, failing its exit code on any GPU error or warning; the exported configuration and the
# label of its run among exports.DETERMINISM_RUNS; the suite-level step and its note without a game; the findings an
# audit step's detail names before it counts the rest (the console and the step's data list every one).
GAMES_EDITOR_ARGUMENTS = ("--headless", "--renderer", "vulkan", "--audio-device", "none", "--automation",
                          STRICT_EDITOR_ARGUMENT, "--expect-no-gpu-errors")
DIST_HALF = games.EXPORTED_CONFIGURATION
EXPORTED_DIST_RUN = f"Exported {DIST_HALF}"
GAMES_STEP_NAME = "games"
NO_GAME_PROJECT_NOTE = "no game project below Projects/ or Tests/Projects/ (FeatureTest excluded)"
GAMES_FINDINGS_IN_DETAIL = 20
GIT_TIMEOUT_SECONDS = 120.0
# The folder of a macOS bundle's Contents/ that holds Game.json, beside the Contents/MacOS folder of its executable
# (Editor/Source/EditorCore/Export/AppBundle.h; ADR 0027 decision 4, B2).
MACOS_BUNDLE_RESOURCES = "Resources"


# The configurations whose binaries the doctest, feature and automation suites run: test executables and the editor do
# not exist in Dist (§2.2).
DEVELOPMENT_CONFIGURATIONS = ("Debug", "Release")


@dataclasses.dataclass(frozen=True)
class Suite:
    name: str
    configurations: tuple[str, ...]  # the §15.8 matrix
    available: bool
    planned: str = ""  # where an unavailable suite lands (Docs/Roadmap.md)
    allowed: tuple[str, ...] = DEVELOPMENT_CONFIGURATIONS  # the configurations --config may name for it


# The suites that run the GPU or an editor that may render: a run that includes one holds the machine-wide GPU lock.
GPU_SUITES = frozenset({"gpu", "golden", "feature", "automation", "export", "determinism", "games"})

SUITES = {
    suite.name: suite
    for suite in (
        Suite("unit", ("Debug", "Release"), True),
        Suite("gpu", ("Debug", "Release"), True),
        Suite("golden", ("Release",), True),
        Suite("feature", ("Debug", "Release"), True),
        Suite("automation", ("Release",), True),
        Suite("export", exports.EXPORTED_CONFIGURATIONS, True, allowed=exports.EXPORTED_CONFIGURATIONS),
        Suite("determinism", ("Debug", "Release", "Dist"), True, allowed=paths.CONFIGURATIONS),
        Suite("games", ("Debug", "Release", "Dist"), True, allowed=paths.CONFIGURATIONS),
    )
}


@dataclasses.dataclass(frozen=True)
class TestRun:
    """One run of the Tests executable: a suite in a configuration, with the options of that run."""

    suite: str
    config: str
    filters: tuple[str, ...]  # the doctest filters that select the suite's test cases
    options: tuple[str, ...] = ()  # Tests options of the run (--vulkan-api=1.3, --require-gpu, --update-golden)
    cap: str = ""  # the gpu suite's API cap ("1.3" or "1.4")
    sanitizer: str = ""  # --sanitizer of the run ("address"), or empty
    debug_heap: bool = False  # --debug-heap: the Tests process runs on the Windows debug heap (Lib/debugheap.py)

    @property
    def name(self) -> str:
        return (f"{self.suite} {self.config}" + (f" (Vulkan {self.cap})" if self.cap else "")
                + sanitizer_name_suffix(self.sanitizer) + (f" ({DEBUG_HEAP_LABELS[0]})" if self.debug_heap else ""))

    @property
    def report_stem(self) -> str:
        return "-".join([self.suite.capitalize(), self.config, *([cap_label(self.cap)] if self.cap else []),
                         *([SANITIZERS[self.sanitizer][1]] if self.sanitizer else []),
                         *([DEBUG_HEAP_LABELS[1]] if self.debug_heap else [])])

    @property
    def junit_suite_name(self) -> str:
        return ".".join([self.suite.capitalize(), self.config, *([cap_label(self.cap)] if self.cap else []),
                         *([SANITIZERS[self.sanitizer][1]] if self.sanitizer else []),
                         *([DEBUG_HEAP_LABELS[1]] if self.debug_heap else [])])


def cap_label(cap: str) -> str:
    return "Vulkan" + cap.replace(".", "")


def sanitizer_name_suffix(sanitizer: str | None) -> str:
    """" (ASan)" for a sanitized run's step name, empty otherwise."""
    return f" ({SANITIZERS[sanitizer][0]})" if sanitizer else ""


def sanitizer_stem_suffix(sanitizer: str | None) -> str:
    """"-Asan" for a sanitized run's report stem, empty otherwise."""
    return f"-{SANITIZERS[sanitizer][1]}" if sanitizer else ""


def suite_environment(arguments: argparse.Namespace, extra: dict[str, str] | None = None) -> dict[str, str]:
    """The environment of every process the suite starts: child_environment(extra), plus with --sanitizer the
    AddressSanitizer environment (hardening.asan_environment). Raises FileNotFoundError when the runtime is missing."""
    environment = child_environment(extra)
    if getattr(arguments, "sanitizer", None):
        environment = hardening.asan_environment(environment)
    return environment


def missing_sanitizer_runtime(name: str, error: FileNotFoundError) -> Step:
    return Step(name, Status.FAILED, f"the AddressSanitizer runtime is missing: {error}", exit_code=EXIT_INIT_FAILED)


def describe_sanitizer_errors(lines: list[str]) -> str:
    """The step detail's part for the "ERROR: AddressSanitizer:" lines a run printed: their count and the first one."""
    reports = [match.group(0) for match in map(SANITIZER_ERROR_PATTERN.search, lines) if match]
    if not reports:
        return ""
    return f"{len(reports)} AddressSanitizer report(s), first: {reports[0]}"


@dataclasses.dataclass
class TestCounts:
    executed: int = 0
    passed: int = 0
    failed: int = 0
    skipped: int = 0
    failures: list[str] = dataclasses.field(default_factory=list)


class SkipCheckError(Exception):
    """The Tests binary could not list its test cases."""


@dataclasses.dataclass
class SkipCheck:
    """The test cases a run's filters select that doctest::skip leaves out, by name."""

    skipped: list[str]
    child_targets: list[str]  # the selected test cases of the ChildTargets suite, skipped or not
    unexpected: list[str]  # skipped test cases outside the ChildTargets suite

    def to_json(self, allowed: bool) -> dict[str, Any]:
        return {"skipped": len(self.skipped), "childTargets": len(self.child_targets),
                "unexpected": self.unexpected, "allowed": allowed}


@dataclasses.dataclass
class DeviceReport:
    """What a gpu or golden run's log says about the device: test cases without one, and the golden images."""

    no_device: list[str] = dataclasses.field(default_factory=list)  # the reasons, one per test case
    host_copy_skips: list[str] = dataclasses.field(default_factory=list)  # "<case>: <reason>", one per skipped case
    device_classes: set[str] = dataclasses.field(default_factory=set)
    matched: set[str] = dataclasses.field(default_factory=set)
    goldens_missing: set[str] = dataclasses.field(default_factory=set)
    candidates_written: set[str] = dataclasses.field(default_factory=set)
    mismatched: set[str] = dataclasses.field(default_factory=set)
    # The images whose device class has no golden while a class of the same vendor has one (the device-class check).
    class_changed: set[str] = dataclasses.field(default_factory=set)

    @staticmethod
    def parse(lines: list[str]) -> DeviceReport:
        report = DeviceReport()
        for line in lines:
            no_device = NO_DEVICE_PATTERN.search(line)
            if no_device:
                # A test case reports once in the log; doctest's console reporter repeats the message in other words.
                report.no_device.append(no_device.group("reason").strip())
                continue
            host_copy_skip = HOST_COPY_SKIP_PATTERN.search(line)
            if host_copy_skip:
                skip_reason = host_copy_skip.group("skip_reason").strip()
                report.host_copy_skips.append(f"{host_copy_skip.group('case')}: {skip_reason}")
                continue
            golden = GOLDEN_PATTERN.search(line)
            if not golden:
                continue
            report.device_classes.add(golden.group("device"))
            name = golden.group("name")
            if golden.group("mismatch"):
                report.mismatched.add(name)
            elif golden.group("event") == "matched":
                report.matched.add(name)
            elif golden.group("event") == "goldens missing":
                report.goldens_missing.add(name)
            elif golden.group("event") == "device class changed":
                report.class_changed.add(name)
            else:
                report.candidates_written.add(name)
        return report

    def to_json(self) -> dict[str, Any]:
        return {
            "noDevice": len(self.no_device),
            "hostCopySkips": self.host_copy_skips,
            "deviceClasses": sorted(self.device_classes),
            "matched": sorted(self.matched),
            "goldensMissing": sorted(self.goldens_missing),
            "candidatesWritten": sorted(self.candidates_written),
            "mismatched": sorted(self.mismatched),
            "deviceClassChanged": sorted(self.class_changed),
        }

    def describe_host_copy_skips(self) -> str:
        return f"host image copy skipped for {len(self.host_copy_skips)} case(s) ({self.host_copy_skips[0]})"

    def notes(self, require_gpu: bool, cap: str) -> list[str]:
        """The things a reader must look at even though the run passed."""
        notes: list[str] = []
        if self.no_device and not require_gpu:
            notes.append(f"{len(self.no_device)} test case(s) found no GPU device and passed without running "
                         f"({self.no_device[0]}); --require-gpu fails them instead")
        if self.host_copy_skips and cap == FULL_API_CAP:
            notes.append(f"{self.describe_host_copy_skips()}: the Vulkan 1.4 path did not run there")
        classes = ", ".join(sorted(self.device_classes))
        if self.goldens_missing:
            notes.append(f"goldens missing on device class {classes} for {describe_names(self.goldens_missing)} "
                         f"(smoke mode, never a pass of the comparison)")
        if self.candidates_written:
            directories = ", ".join(f"Tests/Golden/{device}/" for device in sorted(self.device_classes))
            notes.append(f"--update-golden wrote {len(self.candidates_written)} candidate(s) into {directories}: "
                         f"review the diff before committing")
        return notes


def describe_names(names: set[str] | list[str]) -> str:
    ordered = sorted(names)
    shown = ", ".join(ordered[:NAMES_IN_DETAIL])
    more = len(ordered) - NAMES_IN_DETAIL
    return shown + (f" and {more} more" if more > 0 else "")


@dataclasses.dataclass(frozen=True)
class ListedTestCase:
    """A test case of the Tests binary's listing (list_test_cases)."""

    name: str
    suite: str  # its doctest test suite
    skipped: bool  # it carries doctest::skip


def list_test_cases(executable: Path, filters: list[str],
                    environment: dict[str, str] | None = None) -> list[ListedTestCase]:
    """Ask the Tests binary which test cases `filters` select, skipped ones included (--no-skip), in the order it runs
    them (doctest's default order, by file, line and template). doctest's XML reporter gives each <TestCase> its suite
    and its doctest::skip flag; the listing goes to a file (--out), so the log on stderr never interleaves with it, and
    the process's user data (its Tests.log) goes to the same temporary directory. `environment` is the suite's (default:
    child_environment()). Raises SkipCheckError when the binary cannot list them."""
    with tempfile.TemporaryDirectory(prefix="Test-SkipCheck-") as directory:
        listing = Path(directory) / "TestCases.xml"
        command = [str(executable), *filters, "--no-skip", "--list-test-cases", "--reporters=xml", f"--out={listing}",
                   f"--user-data-dir={Path(directory).resolve() / 'UserData'}"]
        try:
            result = run_captured(command, cwd=paths.REPOSITORY_ROOT,
                                  env=environment if environment is not None else child_environment(),
                                  timeout=LISTING_TIMEOUT_SECONDS)
        except ToolNotFoundError as error:
            raise SkipCheckError(str(error)) from error
        if not result.succeeded:
            raise SkipCheckError(f"{format_command(command)} {result.describe_exit()}: {result.tail(5)}")
        try:
            cases = list(ElementTree.parse(listing).getroot().iter("TestCase"))
        except (OSError, ElementTree.ParseError) as error:
            raise SkipCheckError(f"cannot read the test case listing of {format_command(command)}: {error}") from error
    return [ListedTestCase(case.get("name", ""), case.get("testsuite", ""), case.get("skipped") == "true")
            for case in cases]


def check_skips(cases: list[ListedTestCase]) -> SkipCheck:
    """The skip check of a listing (list_test_cases): its skipped cases, its child-process targets, and the skipped
    cases outside the ChildTargets suite, each by name, sorted."""
    skipped = sorted(case.name for case in cases if case.skipped)
    child_targets = sorted(case.name for case in cases if case.suite == CHILD_TARGET_SUITE)
    unexpected = sorted(case.name for case in cases if case.skipped and case.suite != CHILD_TARGET_SUITE)
    return SkipCheck(skipped, child_targets, unexpected)


def describe_unexpected_skips(skips: SkipCheck) -> str:
    names = ", ".join(f"'{name}'" for name in skips.unexpected[:UNEXPECTED_SKIPS_IN_DETAIL])
    more = len(skips.unexpected) - UNEXPECTED_SKIPS_IN_DETAIL
    return names + (f" and {more} more" if more > 0 else "")


def describe_skip_check(skips: SkipCheck, passed: str, allow_skips: bool) -> tuple[Status, str]:
    """The outcome of a run whose test cases passed (`passed` describes them) under its skip check: failed, naming
    them, when a test case outside the ChildTargets suite is skipped and `allow_skips` (contract mode) is off;
    otherwise passed, with what was skipped."""
    child_targets = f"{len(skips.child_targets)} child-process target(s) in the {CHILD_TARGET_SUITE} suite"
    if skips.unexpected and not allow_skips:
        return Status.FAILED, (f"{len(skips.unexpected)} skipped test case(s) outside the {CHILD_TARGET_SUITE} suite: "
                               f"{describe_unexpected_skips(skips)}; only the {child_targets} may stay skipped "
                               f"(Roadmap rule 3; --allow-skips is contract mode, for a contract checkpoint's targeted "
                               f"runs)")
    if allow_skips:
        return Status.PASSED, (f"{passed}; contract mode (--allow-skips): {len(skips.skipped)} skipped, "
                               f"{len(skips.unexpected)} of them outside the {CHILD_TARGET_SUITE} suite; "
                               f"{child_targets}")
    if skips.skipped:
        return Status.PASSED, f"{passed}; {len(skips.skipped)} skipped, all of them among the {child_targets}"
    return Status.PASSED, f"{passed}; none skipped"


def tests_executable(config: str, build_root: Path = paths.BIN_ROOT) -> Path:
    """<build root>/<OutputDir>/Tests/Tests: the repository's bin/ by default, --build-root otherwise."""
    return build_root / paths.output_directory_name(config) / "Tests" / paths.executable_name("Tests")


def junit_path(report_stem: str) -> Path:
    return paths.TEST_RESULTS_ROOT / f"{report_stem}.xml"


def run_user_data(run: TestRun) -> Path:
    """bin/TestResults/<report stem>/UserData: the user-data root (--user-data-dir) of `run`'s Tests process, so no
    Tests.log or crash report of it reaches the user's real user-data folder. Never emptied: every run of the suite and
    configuration in the checkout shares it, and two may overlap."""
    return paths.tests_run_user_data(junit_path(run.report_stem))


def crash_reports(user_data: Path, process_id: int | None = None) -> list[Path]:
    """The crash reports in the crash report folder of the user-data root `user_data`, in name order; with
    `process_id`, only those that process wrote."""
    reports: list[Path] = []
    for path in sorted(paths.crash_report_folder(user_data).glob("crash-*.txt")):
        match = CRASH_REPORT_NAME_PATTERN.match(path.name)
        if match is not None and (process_id is None or int(match.group(1)) == process_id):
            reports.append(path)
    return reports


def describe_crash_reports(reports: list[Path]) -> str:
    """The step detail's part naming the crash reports a run left."""
    return f"crash report(s) of the run: {', '.join(paths.display_path(report) for report in reports)}"


@dataclasses.dataclass(frozen=True)
class ProcessLog:
    """What the log files below a run's user-data root say about one Tests process (read_process_log)."""

    last_test_case: str | None  # the last test case the process started; None when its log names none
    last_lines: list[str]  # the last lines doctest's thread logged from that case's line on, oldest first


def log_files(user_data: Path, stem: str) -> list[Path]:
    """The log files of the processes of executable `stem` whose user-data root is `user_data`, newest first:
    <stem>.log, then the rotated <stem>.1.log, <stem>.2.log and on (Lib/paths.py's log_folder)."""
    folder = paths.log_folder(user_data)
    rotated: list[tuple[int, Path]] = []
    for path in folder.glob(f"{stem}.*.log"):
        match = ROTATED_LOG_PATTERN.match(path.name)
        if match is not None and match.group("stem") == stem:
            rotated.append((int(match.group("index")), path))
    return [folder / f"{stem}.log", *(path for _, path in sorted(rotated))]


def read_process_log(user_data: Path, stem: str, process_id: int, line_count: int) -> ProcessLog:
    """The last test case the Tests process `process_id` (executable `stem`) started and the last `line_count` lines
    doctest's thread logged from that case's line on, from the log files below `user_data`. Every run of the suite and
    configuration in the checkout shares the files and two can overlap, and a line names its thread, not its process, so
    the process's lines are those of the thread that logged its last test case line (TEST_CASE_LOG_PATTERN), followed
    into newer files when the log rotated after it. A file that cannot be read counts as empty."""
    texts: list[list[str]] = []
    for path in log_files(user_data, stem):
        try:
            texts.append(path.read_text(encoding="utf-8", errors="replace").splitlines())
        except OSError:
            texts.append([])
    for age, lines in enumerate(texts):
        for index in range(len(lines) - 1, -1, -1):
            line = LOG_FILE_LINE_PATTERN.match(lines[index])
            case = TEST_CASE_LOG_PATTERN.match(line.group("message")) if line is not None else None
            if line is None or case is None or int(case.group("process")) != process_id:
                continue
            thread = line.group("thread")
            later = [text for newer in reversed(texts[:age]) for text in newer]
            tail = [text for text in [*lines[index:], *later]
                    if (match := LOG_FILE_LINE_PATTERN.match(text)) is not None and match.group("thread") == thread]
            return ProcessLog(case.group("name"), tail[-line_count:])
    return ProcessLog(None, [])


def describe_end_without_report(exit_code: int, log: ProcessLog) -> str:
    """The step detail's part for a Tests process that ended with the non-zero `exit_code` and no crash report, with
    what its log says (read_process_log). An exit code of TESTS_EXIT_CODE_MEANINGS is the binary's own announced end. On
    Windows the crash handler reports a crash, a fatal error and, while doctest runs, an exit through exit() or
    ExitProcess (Architecture §15.2), which leaves TerminateProcess, called inside the process or outside it, or an
    exception status (0xC0000409 of a __fastfail) that the system ended it with before any handler of the process saw
    it."""
    if exit_code in TESTS_EXIT_CODE_MEANINGS:
        meaning = TESTS_EXIT_CODE_MEANINGS[exit_code]
        parts = [f"no crash report: exit code {exit_code} is the Tests binary's own, {meaning}, which its log names"]
    elif os.name != "nt":
        parts = ["no crash report"]
    elif exit_code < 0 or exit_code >= 0x80000000:
        parts = ["no crash report: the system ended the process with an exception status that no handler of the "
                 "process saw (a __fastfail, or an exception it could not dispatch)"]
    else:
        parts = ["no crash report: the crash handler reports crashes, fatal errors and exits during doctest's run, so "
                 "the process was ended by TerminateProcess, called inside or outside it"]
    if log.last_test_case is not None:
        parts.append(f"the last test case it started: '{log.last_test_case}'")
    else:
        parts.append("its log names no test case it started")
    if log.last_lines:
        shown = [line if len(line) <= LOG_LINE_LENGTH_IN_DETAIL else line[:LOG_LINE_LENGTH_IN_DETAIL] + "..."
                 for line in log.last_lines[-LOG_LINES_IN_DETAIL:]]
        parts.append(f"its last log lines: {' | '.join(shown)}")
    return "; ".join(parts)


def read_junit(path: Path, suite_name: str | None) -> TestCounts:
    """Count a JUnit file's test cases and, with `suite_name`, rename its test suites (doctest names its suite after the
    executable's path)."""
    tree = ElementTree.parse(path)
    root = tree.getroot()
    counts = TestCounts()
    for test_suite in root.iter("testsuite"):
        if suite_name is not None:
            test_suite.set("name", suite_name)
    for case in root.iter("testcase"):
        problems = case.findall("failure") + case.findall("error")
        if case.find("skipped") is not None or case.get("status", "run") not in ("run", ""):
            counts.skipped += 1
            continue
        counts.executed += 1
        if problems:
            counts.failed += 1
            for problem in problems:
                message = problem.get("message", "") or ""
                text = (problem.text or "").strip()
                counts.failures.append(f"{case.get('name')} ({case.get('classname')}): {message} {text}".strip())
        else:
            counts.passed += 1
    tree.write(path, encoding="utf-8", xml_declaration=True)
    return counts


def write_crash_junit(path: Path, suite_name: str, message: str, output_tail: str, not_run: Sequence[str] = (),
                      not_run_message: str = "") -> None:
    """A JUnit file for a run that produced none (crash, timeout), so CI result viewers show the failure: one error
    test case, "test process", with `message` and `output_tail`, then one error test case per name of `not_run` (the
    test cases the run, or a sharded run's shard, never reached, NOT_RUN_MESSAGE_PREFIX and `not_run_message` its
    message), named as the case itself, so a reader sees every case without a result and a rerun can pass its name to
    --filter."""
    timestamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    root = ElementTree.Element("testsuites")
    errors = str(1 + len(not_run))
    suite = ElementTree.SubElement(
        root, "testsuite",
        {"name": suite_name, "tests": errors, "failures": "0", "errors": errors, "skipped": "0",
         "timestamp": timestamp},
    )
    case = ElementTree.SubElement(suite, "testcase", {"classname": suite_name, "name": "test process"})
    ElementTree.SubElement(case, "error", {"message": message}).text = output_tail
    add_not_run_cases(suite, suite_name, not_run, not_run_message)
    ElementTree.indent(root, space="\t")
    path.parent.mkdir(parents=True, exist_ok=True)
    ElementTree.ElementTree(root).write(path, encoding="utf-8", xml_declaration=True)


def add_not_run_cases(suite: ElementTree.Element, suite_name: str, not_run: Sequence[str],
                      not_run_message: str) -> None:
    """Appends to the JUnit test suite `suite` one error test case per name of `not_run`, named as the case (classname
    `suite_name`), its message NOT_RUN_MESSAGE_PREFIX and `not_run_message`."""
    for name in not_run:
        case = ElementTree.SubElement(suite, "testcase", {"classname": suite_name, "name": name})
        ElementTree.SubElement(case, "error", {"message": f"{NOT_RUN_MESSAGE_PREFIX}{not_run_message}"})


def append_not_run(path: Path, suite_name: str, not_run: Sequence[str], not_run_message: str) -> None:
    """Appends the test cases `not_run` that a run whose process wrote the JUnit report `path` never reached
    (shards.absent_cases) to that report's last test suite as error test cases (add_not_run_cases), raising its "tests"
    and "errors" counts by as many, so the report names every case without a result, as write_crash_junit's does. Raises
    OSError or ElementTree.ParseError."""
    tree = ElementTree.parse(path)
    root = tree.getroot()
    suites = list(root.iter("testsuite"))
    suite = suites[-1] if suites else ElementTree.SubElement(root, "testsuite", {"name": suite_name})
    add_not_run_cases(suite, suite_name, not_run, not_run_message)
    for count in ("tests", "errors"):
        value = suite.get(count, "0")
        if value.isdigit():
            suite.set(count, str(int(value) + len(not_run)))
    ElementTree.indent(root, space="\t")
    tree.write(path, encoding="utf-8", xml_declaration=True)


def plan_runs(suite: str, config: str, arguments: argparse.Namespace) -> list[TestRun]:
    """The Tests runs of `suite` in `config`: one, except for the gpu suite, which runs once per API cap."""
    gpu_options = ("--require-gpu",) if arguments.require_gpu else ()
    sanitizer = getattr(arguments, "sanitizer", None) or ""
    debug_heap = bool(getattr(arguments, "debug_heap", False))
    timeout_scale = getattr(arguments, "test_timeout_scale", None)
    common = (f"--test-timeout-scale={timeout_scale:g}",) if timeout_scale else ()
    if suite == "unit":
        fuzz_scale = getattr(arguments, "fuzz_scale", None) or DEFAULT_FUZZ_SCALES.get(config)
        fuzz_options = (f"--fuzz-scale={fuzz_scale:g}",) if fuzz_scale else ()
        excluded = ",".join([UNIT_EXCLUDED_TEST_SUITES, *(getattr(arguments, "exclude_test_suites", None) or [])])
        return [TestRun(suite, config, (f"--test-suite-exclude={excluded}",), (*common, *fuzz_options),
                        sanitizer=sanitizer, debug_heap=debug_heap)]
    if suite == "gpu":
        caps = [arguments.vulkan_api] if arguments.vulkan_api else list(VULKAN_API_CAPS)
        return [TestRun(suite, config, (f"--test-suite={GPU_TEST_SUITE}",),
                        (f"--vulkan-api={cap}", *gpu_options, *common), cap, sanitizer, debug_heap) for cap in caps]
    if suite == "golden":
        golden_options = ("--update-golden",) if arguments.update_golden else ()
        return [TestRun(suite, config, (f"--test-suite={GOLDEN_TEST_SUITE}",), (*gpu_options, *golden_options, *common),
                        sanitizer=sanitizer, debug_heap=debug_heap)]
    raise ValueError(f"no runs for suite '{suite}'")


def build_hint(config: str, project: str, arguments: argparse.Namespace) -> str:
    """How to build a missing executable: Build.py for the repository's bin/, the workspace of --build-root
    otherwise."""
    build_root = getattr(arguments, "build_root", paths.BIN_ROOT)
    if build_root.resolve() == paths.BIN_ROOT.resolve():
        return f"run python Scripts/Build.py --config {config} --project {project}"
    return (f"build the workspace whose bin/ is {paths.display_path(build_root)} (python Scripts/Build.py "
            f"--workspace-dir {paths.display_path(build_root.parent)} --config {config})")


def tests_timeout(run: TestRun, arguments: argparse.Namespace) -> float:
    """The bound of one Tests run: --timeout when given, otherwise DEBUG_UNIT_TIMEOUT_SECONDS for the Debug unit run,
    DEBUG_GPU_TIMEOUT_SECONDS for each Debug gpu run (one per API cap), GOLDEN_TIMEOUT_SECONDS for the golden run in
    any configuration and SUITE_TIMEOUT_SECONDS for every other run."""
    if arguments.timeout_given:
        return arguments.timeout
    if run.config == "Debug" and run.suite == "unit":
        return DEBUG_UNIT_TIMEOUT_SECONDS
    if run.config == "Debug" and run.suite == "gpu":
        return DEBUG_GPU_TIMEOUT_SECONDS
    if run.suite == "golden":
        return GOLDEN_TIMEOUT_SECONDS
    return SUITE_TIMEOUT_SECONDS


def describe_failed_tests(exit_code: int | None, process_id: int | None, counts: TestCounts | None,
                          reports: list[Path], sanitizer_errors: list[str], user_data: Path, executable: Path,
                          data: dict[str, Any], log: ProcessLog | None = None) -> str:
    """The detail of a Tests process that exited with a non-zero `exit_code` or printed AddressSanitizer reports: its
    failed test cases, or else its exit code and, without a crash report of its own (`reports`), what its log below
    `user_data` says (`log` when the caller already read it, read_process_log otherwise; describe_end_without_report;
    the last test case and log lines also go into `data` as "lastTestCase" and "lastLogLines"); then its sanitizer
    reports and its crash reports."""
    if counts is not None and counts.failed:
        detail = f"{counts.failed} of {counts.executed} test case(s) failed"
    else:
        detail = f"Tests exited with code {describe_exit_code(exit_code)}"
        if exit_code is not None and exit_code != 0 and not reports and process_id is not None:
            if log is None:
                log = read_process_log(user_data, executable.stem, process_id, LOG_LINES_IN_DATA)
            data["lastTestCase"] = log.last_test_case
            data["lastLogLines"] = log.last_lines
            detail += f"; {describe_end_without_report(exit_code, log)}"
    if sanitizer_errors:
        detail += f"; {describe_sanitizer_errors(sanitizer_errors)}"
    if reports:
        detail += f"; {describe_crash_reports(reports)}"
    return detail


def run_tests(run: TestRun, arguments: argparse.Namespace, console: Console) -> Step:
    executable = tests_executable(run.config, arguments.build_root)
    if not executable.is_file():
        return Step(run.name, Status.FAILED, f"{paths.display_path(executable)} not found: "
                                             f"{build_hint(run.config, 'Tests', arguments)}",
                    exit_code=EXIT_INIT_FAILED)
    try:
        environment = suite_environment(arguments)
    except FileNotFoundError as error:
        return missing_sanitizer_runtime(run.name, error)
    # Kept, never emptied: another run of the suite and configuration in the checkout may be using it.
    user_data = run_user_data(run)
    try:
        user_data.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        detail = f"cannot create the run's user data {paths.display_path(user_data)}: {error}"
        return Step(run.name, Status.FAILED, detail, exit_code=EXIT_INIT_FAILED)
    earlier_reports = set(crash_reports(user_data))
    filters = list(run.filters)
    if arguments.filter:
        filters.append(f"--test-case={arguments.filter}")
    command = [str(executable), *filters, *run.options, f"--user-data-dir={user_data.resolve()}"]
    report = junit_path(run.report_stem) if arguments.junit else None
    if report is not None:
        report.parent.mkdir(parents=True, exist_ok=True)
        report.unlink(missing_ok=True)
        command += ["--reporters=junit", f"--out={report}"]

    console.heading(f"{run.name}: {format_command([paths.display_path(executable), *filters, *run.options])} "
                    f"--user-data-dir={paths.display_path(user_data)}")
    try:
        result = run_streamed(command, cwd=paths.REPOSITORY_ROOT, env=environment,
                              timeout=tests_timeout(run, arguments), echo=console.stream,
                              collect=REPORTED_LINES_PATTERN, debug_heap=run.debug_heap)
    except ToolNotFoundError as error:
        return Step(run.name, Status.FAILED, str(error), exit_code=EXIT_INIT_FAILED)

    data: dict[str, object] = {"suite": run.suite, "config": run.config, "executable": paths.display_path(executable),
                               "userData": paths.display_path(user_data)}
    reports = [path for path in crash_reports(user_data, result.process_id) if path not in earlier_reports]
    if reports:
        data["crashReports"] = [paths.display_path(path) for path in reports]
        for path in reports:
            console.print(f"CRASH REPORT: {paths.display_path(path)}")
    if run.cap:
        data["vulkanApi"] = run.cap
    if run.sanitizer:
        data["sanitizer"] = run.sanitizer
    if run.debug_heap:
        data["debugHeap"] = True
    sanitizer_errors = [line for line in result.collected if SANITIZER_ERROR_PATTERN.search(line)]
    if sanitizer_errors:
        data["sanitizerErrors"] = sanitizer_errors
        for line in sanitizer_errors:
            console.print(f"SANITIZER: {line.strip()}")
    counts: TestCounts | None = None
    entries: list[str] = []  # the report's <testcase> names
    if report is not None:
        data["junit"] = paths.display_path(report)
        try:
            counts = read_junit(report, run.junit_suite_name)
            entries = [name for name, _ in shards.report_entries(report)]
        except (OSError, ElementTree.ParseError):
            # The report that stands for it is written once the listing below names the cases it never reached.
            counts = None
    else:
        summary = DOCTEST_SUMMARY_PATTERN.findall(result.output)
        if summary:
            # doctest's "test cases: N" counts the executed cases; filtered-out ones are reported as skipped.
            executed, passed, failed, skipped = (int(value) for value in summary[-1])
            counts = TestCounts(executed, passed, failed, skipped)

    if counts is not None:
        data.update({"testCases": counts.executed, "passed": counts.passed, "failed": counts.failed,
                     "skipped": counts.skipped})
        if counts.failures:
            data["failures"] = counts.failures
            for failure in counts.failures:
                console.print(f"FAILED: {failure}")

    # Only the device suites report on the device: the unit suite's own harness tests check golden images of a device
    # class no machine has, on the CPU.
    device = DeviceReport.parse(result.collected) if run.suite != "unit" else DeviceReport()
    if run.suite != "unit":
        data["device"] = device.to_json()

    skips: SkipCheck | None = None
    selection: list[str] | None = None  # the cases the filters select that doctest::skip leaves in, in run order
    skip_error = ""
    try:
        listed = list_test_cases(executable, filters, environment)
        selection = [case.name for case in listed if not case.skipped]
        skips = check_skips(listed)
        data["skipCheck"] = skips.to_json(arguments.allow_skips)
        if not arguments.allow_skips:
            for skipped_case in skips.unexpected:
                console.print(f"UNEXPECTED SKIP: {skipped_case}")
    except SkipCheckError as error:
        skip_error = f"cannot list the skipped test cases: {error}"
        data["skipCheck"] = {"error": skip_error, "allowed": arguments.allow_skips}
        console.print(skip_error)

    # The cases of its selection the process never reached: those after the last one its log names when its timeout
    # ended it or it ended with a non-zero exit code and without its report (a test case past its time limit, a crash);
    # those its report lacks when it ended with a non-zero exit code after writing one (doctest's fatal-condition
    # handler writes the report of a run whose case crashed, and the process ends before the cases after it).
    log: ProcessLog | None = None
    unreached: list[str] = []
    ended = "timed out" if result.timed_out else f"ended with {result.describe_exit()}"
    not_run_message = f"the run {ended} before it reached this case"
    if (result.timed_out or (counts is None and result.exit_code != 0)) and result.process_id is not None:
        log, unreached = read_unreached(user_data, executable, result.process_id, selection, data)
    elif report is not None and counts is not None and result.exit_code != 0 and selection is not None:
        unreached = shards.absent_cases(selection, entries)
        if unreached:
            data["notRun"] = unreached
            try:
                append_not_run(report, run.junit_suite_name, unreached, not_run_message)
            except (OSError, ElementTree.ParseError) as error:
                console.print(f"cannot add the test cases it never reached to {paths.display_path(report)}: {error}")
    reached = f"; {describe_unreached(unreached, 'its selection', report is not None)}" if unreached else ""

    if result.timed_out:
        detail = f"Tests {result.describe_exit()}"
        if log is not None:
            data["lastTestCase"] = log.last_test_case
            data["lastLogLines"] = log.last_lines
            if log.last_test_case is not None:
                detail += f"; the last test case it started: '{log.last_test_case}'"
        detail += reached + (f"; {describe_crash_reports(reports)}" if reports else "")
        if report is not None:
            write_crash_junit(report, run.junit_suite_name, f"Tests {result.describe_exit()}", result.tail(60),
                              unreached, not_run_message)
        return Step(run.name, Status.TIMEOUT, detail, result.duration, data=data)
    if report is not None and counts is None:
        write_crash_junit(report, run.junit_suite_name, f"Tests {result.describe_exit()} without a JUnit report",
                          result.tail(60), unreached, not_run_message)

    if result.exit_code != 0 or sanitizer_errors:
        detail = describe_failed_tests(result.exit_code, result.process_id, counts, reports, sanitizer_errors,
                                       user_data, executable, data, log)
        detail += reached
        if device.mismatched:
            detail += f"; golden mismatches: {describe_names(device.mismatched)} (outputs in bin/TestResults/Golden/)"
        if device.class_changed:
            detail += (f"; device class {', '.join(sorted(device.device_classes))} has no goldens for "
                       f"{describe_names(device.class_changed)}, but a class of the same vendor has them: the driver's "
                       "major version changed (Tests/Golden/README.md, \"Renaming a device class\")")
        return Step(run.name, Status.FAILED, detail, result.duration, data=data)
    if counts is None:
        return Step(run.name, Status.FAILED, "Tests exited with code 0 but printed no doctest summary", result.duration,
                    data=data)
    if counts.executed == 0:
        return Step(run.name, Status.FAILED, "no test case ran" + (" (check --filter)" if arguments.filter else ""),
                    result.duration, data=data)
    passed = f"{counts.passed} test case(s) passed"
    if skips is None:
        if arguments.allow_skips:
            return Step(run.name, Status.PASSED, f"{passed}; {skip_error} (--allow-skips)", result.duration, data=data)
        return Step(run.name, Status.FAILED, skip_error, result.duration, data=data)
    status, detail = describe_skip_check(skips, passed, arguments.allow_skips)
    if status == Status.FAILED:
        return Step(run.name, status, detail, result.duration, data=data)
    if device.matched:
        detail += (f"; {len(device.matched)} golden image(s) matched on device class "
                   f"{', '.join(sorted(device.device_classes))}")
    if device.host_copy_skips and run.cap != FULL_API_CAP:
        detail += f"; {device.describe_host_copy_skips()}, as expected under this cap"
    notes = device.notes(arguments.require_gpu, run.cap)
    if notes:
        return Step(run.name, Status.WARNING, f"{detail}; {'; '.join(notes)}", result.duration, data=data)
    return Step(run.name, Status.PASSED, detail, result.duration, data=data)


@dataclasses.dataclass
class ShardProcess:
    """One shard of a sharded Tests run (run_sharded_tests): its plan, its files, its process once it started, and what
    was measured of it while it ran."""

    plan: shards.ShardPlan
    command: list[str]
    report: Path  # its JUnit report (shard_files)
    user_data: Path  # its user-data root
    output: Path  # its standard output and standard error
    timeout: float = 0.0  # set as it starts: its expected time's timeout within what is left of the run's bound
    earlier_reports: set[Path] = dataclasses.field(default_factory=set)  # the crash reports before it started
    process: subprocess.Popen[bytes] | None = None  # None until it starts, and for a shard the bound left unstarted
    started: float = 0.0  # seconds after the first shard started
    duration: float | None = None  # None while it runs
    timed_out: bool = False
    peak_private_bytes: int = 0  # the largest private memory sampled
    peak_resident_bytes: int = 0  # the largest peak working set (resident memory) sampled


@dataclasses.dataclass
class ShardOutcome:
    """What a shard's process left (evaluate_shard): its status and detail, its counts (None without a readable
    report), its report's (name, seconds) entries and its data for the step's JSON."""

    status: Status
    detail: str
    counts: TestCounts | None
    entries: list[tuple[str, float]]
    data: dict[str, Any]


def shard_files(run: TestRun, index: int) -> tuple[Path, Path, Path]:
    """(JUnit report, user-data root, output) of shard `index` of `run`: bin/TestResults/<report stem>/Shard<k>.xml, the
    user-data root beside it (Lib/paths.py's tests_run_user_data: <report stem>/Shard<k>/UserData) and
    <report stem>/Shard<k>.log. Like a plain run's user data, the root is kept: every sharded run of the suite and
    configuration in the checkout shares it, so a run names only the crash reports its own process wrote."""
    report = paths.TEST_RESULTS_ROOT / run.report_stem / f"Shard{index}.xml"
    return report, paths.tests_run_user_data(report), report.with_suffix(".log")


def run_shard_pool(queue: list[ShardProcess], parallel: int, bound: float, environment: dict[str, str]) -> int | None:
    """Runs the shards of `queue`, in its order, at most `parallel` at a time, looking every SHARD_POLL_SECONDS: a shard
    starts when a process ends, with the timeout of its expected time within what is left of `bound` (seconds from the
    pool's start; shards.shard_timeout); each running one's memory is sampled, and one that has run for its timeout is
    ended with its tree (terminate_tree) and marked timed out. A shard that `bound` leaves unstarted keeps no process.
    Returns the least available physical memory of the machine seen, in bytes (None when it could not be read). Raises
    ToolNotFoundError or OSError when a shard cannot start, ending the running ones."""
    pool_started = time.monotonic()
    pending = collections.deque(queue)
    running: list[ShardProcess] = []
    least_available: int | None = None
    try:
        while True:
            now = time.monotonic() - pool_started
            for shard in list(running):
                if shard.process is None:
                    continue
                if shard.process.poll() is not None:
                    shard.duration = now - shard.started
                    running.remove(shard)
                    continue
                try:
                    memory = query_process_memory(shard.process.pid)
                    shard.peak_private_bytes = max(shard.peak_private_bytes, memory.private_bytes)
                    shard.peak_resident_bytes = max(shard.peak_resident_bytes, memory.peak_resident_bytes)
                except (ProcessLookupError, OSError):
                    pass
                if now - shard.started >= shard.timeout:
                    terminate_tree(shard.process)
                    shard.timed_out = True
                    shard.duration = now - shard.started
                    running.remove(shard)
            while pending and len(running) < parallel and now < bound:
                shard = pending.popleft()
                shard.user_data.mkdir(parents=True, exist_ok=True)
                shard.report.unlink(missing_ok=True)
                shard.earlier_reports = set(crash_reports(shard.user_data))
                shard.timeout = shards.shard_timeout(shard.plan.expected_seconds, bound - now)
                shard.started = now
                shard.process = start_to_file(shard.command, shard.output, cwd=paths.REPOSITORY_ROOT, env=environment)
                running.append(shard)
            try:
                available = hardening.available_memory_bytes()
                least_available = available if least_available is None else min(least_available, available)
            except OSError:
                pass
            if not running and (not pending or now >= bound):
                return least_available
            time.sleep(SHARD_POLL_SECONDS)
    finally:
        for shard in running:
            if shard.process is not None and shard.process.poll() is None:
                terminate_tree(shard.process)


def read_shard_output(output: Path) -> tuple[str, list[str]]:
    """(the last SHARD_OUTPUT_TAIL_LINES lines, every "ERROR: AddressSanitizer:" line) of a shard's output file; empty
    when it cannot be read."""
    tail: collections.deque[str] = collections.deque(maxlen=SHARD_OUTPUT_TAIL_LINES)
    sanitizer_errors: list[str] = []
    try:
        with output.open("rb") as stream:
            for raw in stream:
                line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
                tail.append(line)
                if SANITIZER_ERROR_PATTERN.search(line):
                    sanitizer_errors.append(line)
    except OSError:
        pass
    return "\n".join(tail), sanitizer_errors


def describe_shard_time(shard: ShardProcess) -> str:
    """When a shard started and how long it ran, against its expected time and its timeout."""
    expected = (f", expected {shard.plan.expected_seconds:.0f} s" if shard.plan.expected_seconds is not None
                else ", no expected time")
    return f"{shard.duration or 0.0:.0f} s from {shard.started:.0f} s{expected}, timeout {shard.timeout:.0f} s"


def read_unreached(user_data: Path, executable: Path, process_id: int, cases: Sequence[str] | None,
                   data: dict[str, Any]) -> tuple[ProcessLog, list[str]]:
    """For a Tests process that did not run to its end (its timeout ended it, or it ended with a non-zero exit code and
    without its report: a test case past its time limit, a crash): what its log below `user_data` says
    (read_process_log) and the cases of `cases`, its range or selection in run order, that it never reached
    (shards.unreached_cases), which also go into `data` as "notRun"; none when `cases` is None (a plain run whose
    listing failed)."""
    log = read_process_log(user_data, executable.stem, process_id, LOG_LINES_IN_DATA)
    if cases is None:
        return log, []
    unreached = shards.unreached_cases(cases, log.last_test_case)
    data["notRun"] = unreached
    return log, unreached


def describe_unreached(unreached: list[str], scope: str = "its range", reported: bool = True) -> str:
    """The detail's part naming the test cases of `scope` (a shard's range, or a plain run's selection) that the run's
    process never reached (shards.unreached_cases, not empty): their count and the first of them; the data's "notRun"
    and, when it is `reported`, the report name every one."""
    named = "an error row of the report and in \"notRun\"" if reported else "in \"notRun\""
    return f"{len(unreached)} test case(s) of {scope} never reached, the first: '{unreached[0]}' (each {named})"


def evaluate_shard(shard: ShardProcess, run: TestRun, executable: Path, bound: float, console: Console) -> ShardOutcome:
    """The outcome of a shard: as a plain run's (run_tests), from its JUnit report, its output's AddressSanitizer lines,
    the crash reports its process wrote and, when it ended without a report, its log; a process that ended without a
    readable report, and a shard the run's `bound` left unstarted, get a report with an error test case naming the shard
    (write_crash_junit). A shard whose process ran to its end must also have run exactly its range
    (shards.check_shard_cases). A timed-out shard names the last test case its log says it started. A shard that did
    not run to its end (timed out, ended with a non-zero exit code and without its report, as a test case past its time
    limit or a crash ends it, or never started) also names the cases of its range it never reached
    (shards.unreached_cases), and so does one whose report lacks cases of its range (shards.absent_cases): their count
    and the first in its detail, every one in its data's "notRun" and as an error row of its report (write_crash_junit,
    or append_not_run on the report it wrote), which the run's merged report keeps. Its data hold its "status", its
    "outcome" (SHARD_OUTCOMES) and its "detail"."""
    plan = shard.plan
    data: dict[str, Any] = {
        "shard": plan.index, "first": plan.first, "last": plan.last, "cases": len(plan.cases),
        "expectedSeconds": plan.expected_seconds, "junit": paths.display_path(shard.report),
        "output": paths.display_path(shard.output), "userData": paths.display_path(shard.user_data)}

    def finish(status: Status, outcome: str, detail: str, counts: TestCounts | None = None,
               entries: list[tuple[str, float]] | None = None) -> ShardOutcome:
        data.update({"status": status.value, "outcome": outcome, "detail": detail})
        return ShardOutcome(status, detail, counts, entries or [], data)

    if shard.process is None or shard.duration is None:
        detail = f"did not start: the run's {bound:.0f} s ran out first"
        unreached = shards.unreached_cases(plan.cases, None)
        data["notRun"] = unreached
        write_crash_junit(shard.report, run.junit_suite_name, f"{plan.label}: {detail}", "", unreached,
                          f"{plan.label} did not start before the run's {bound:.0f} s ran out")
        return finish(Status.TIMEOUT, SHARD_NOT_STARTED, f"{detail}; {describe_unreached(unreached)}")
    process_id = shard.process.pid
    exit_code = None if shard.timed_out else shard.process.returncode
    tail, sanitizer_errors = read_shard_output(shard.output)
    reports = [path for path in crash_reports(shard.user_data, process_id) if path not in shard.earlier_reports]
    data.update({"startedAtSeconds": round(shard.started, 1), "seconds": round(shard.duration, 1),
                 "timeoutSeconds": round(shard.timeout, 1), "exitCode": exit_code,
                 "peakPrivateBytes": shard.peak_private_bytes, "peakResidentBytes": shard.peak_resident_bytes})
    for path in reports:
        console.print(f"CRASH REPORT: {paths.display_path(path)}")
    if reports:
        data["crashReports"] = [paths.display_path(path) for path in reports]
    for line in sanitizer_errors:
        console.print(f"SANITIZER: {plan.label}: {line.strip()}")
    if sanitizer_errors:
        data["sanitizerErrors"] = sanitizer_errors
    counts: TestCounts | None = None
    entries: list[tuple[str, float]] = []
    if not shard.timed_out:
        try:
            counts = read_junit(shard.report, run.junit_suite_name)
            entries = shards.report_entries(shard.report)
        except (OSError, ElementTree.ParseError):
            counts = None
    # A process that its timeout ended, or that ended with a non-zero exit code and without its report (a test case past
    # its time limit, a crash), never reached the cases of its range after the last one its log names; one that wrote
    # its report never ran the cases of its range the report lacks (doctest's fatal-condition handler writes the report
    # of a run whose case crashed, and the process ends before the cases after it).
    ended_early = shard.timed_out or (counts is None and exit_code != 0)
    ended = f"exited with code {describe_exit_code(exit_code)}"
    log = ProcessLog(None, [])
    unreached: list[str] = []
    if ended_early:
        log, unreached = read_unreached(shard.user_data, executable, process_id, plan.cases, data)
    elif counts is not None:
        unreached = shards.absent_cases(plan.cases, [name for name, _ in entries])
        if unreached:
            data["notRun"] = unreached
            try:
                append_not_run(shard.report, run.junit_suite_name, unreached,
                               f"{plan.label} {ended} before it reached this case")
            except (OSError, ElementTree.ParseError) as error:
                console.print(f"{plan.label}: cannot add the test cases it never reached to "
                              f"{paths.display_path(shard.report)}: {error}")
    if shard.timed_out:
        started_last = f" in '{log.last_test_case}'" if log.last_test_case is not None else ""
        write_crash_junit(shard.report, run.junit_suite_name, f"{plan.label}: Tests timed out after "
                                                              f"{shard.duration:.0f} s{started_last}", tail, unreached,
                          f"{plan.label} timed out before it reached this case")
    elif counts is None:
        write_crash_junit(shard.report, run.junit_suite_name, f"{plan.label}: Tests {ended} without a JUnit report",
                          tail, unreached, f"{plan.label} {ended} before it reached this case")
    if counts is not None:
        data.update({"testCases": counts.executed, "passed": counts.passed, "failed": counts.failed,
                     "skipped": counts.skipped})
    problems = shards.check_shard_cases(plan, [name for name, _ in entries]) if counts is not None else []
    if problems:
        data["caseProblems"] = problems
    case_problems = (f"ran other test cases than its range {plan.first}..{plan.last}: {len(problems)} problem(s), "
                     f"first: {problems[0]}") if problems else ""
    if shard.timed_out:
        data["lastTestCase"] = log.last_test_case
        data["lastLogLines"] = log.last_lines
        detail = f"Tests timed out ({describe_shard_time(shard)})"
        if log.last_test_case is not None:
            detail += f"; the last test case it started: '{log.last_test_case}'"
        if unreached:
            detail += f"; {describe_unreached(unreached)}"
        if reports:
            detail += f"; {describe_crash_reports(reports)}"
        return finish(Status.TIMEOUT, SHARD_TIMED_OUT, detail, counts, entries)
    if exit_code != 0 or sanitizer_errors:
        detail = describe_failed_tests(exit_code, process_id, counts, reports, sanitizer_errors, shard.user_data,
                                       executable, data, log if ended_early else None)
        if unreached:
            detail += f"; {describe_unreached(unreached)}"
        # A process that ended without its report, or with a crash report of its own, crashed; one whose report counts
        # failed passes, or whose output holds an AddressSanitizer report, failed.
        crashed = exit_code != 0 and (counts is None or bool(reports))
        return finish(Status.FAILED, SHARD_CRASHED if crashed else SHARD_FAILED,
                      detail + (f"; {case_problems}" if problems else ""), counts, entries)
    if counts is None:
        return finish(Status.FAILED, SHARD_FAILED, "Tests exited with code 0 without a JUnit report")
    if problems:
        return finish(Status.FAILED, SHARD_FAILED,
                      case_problems + (f"; {describe_unreached(unreached)}" if unreached else ""), counts, entries)
    return finish(Status.PASSED, SHARD_PASSED, f"{len(plan.cases)} test case(s) passed ({counts.passed} pass(es) "
                                               f"through their subcases)", counts, entries)


def run_sharded_tests(run: TestRun, arguments: argparse.Namespace, console: Console) -> Step:
    """--parallel <n> (the unit suite): one listing of the run's selection (list_test_cases), then its unskipped cases
    in contiguous shards of about shards.SHARD_SECONDS of measured work each (Lib/shards.py shard_count and plan_shards,
    sized from the costs that passing sharded runs of the report stem kept), each run by its own Tests process with
    --first and --last, its own JUnit report, output and user-data root (shard_files), n at a time, dearest first
    (run_shard_pool, shards.start_order), each with a timeout that follows its expected time within what is left of the
    run's bound (tests_timeout, which the listing and the shards share). The skip check is the listing's, the reports
    merge into the run's (--junit; removed first, and replaced by one naming the failure when the run fails before
    the merge), and the step fails naming every failed shard; a run whose shards all passed merges its cases' costs into
    the kept ones (shards.keep_costs, shards.machine_costs_path), whatever part of the suite it selected."""
    started = time.monotonic()
    report = junit_path(run.report_stem) if arguments.junit else None
    if report is not None:
        report.parent.mkdir(parents=True, exist_ok=True)
        report.unlink(missing_ok=True)
    data: dict[str, Any] = {"suite": run.suite, "config": run.config}

    def failed_early(detail: str, exit_code: int | None = None) -> Step:
        # The run's report names the failure, so no earlier run's report stands for this one.
        if report is not None:
            write_crash_junit(report, run.junit_suite_name, detail, "")
            data["junit"] = paths.display_path(report)
        return Step(run.name, Status.FAILED, detail, time.monotonic() - started, exit_code=exit_code, data=data)

    executable = tests_executable(run.config, arguments.build_root)
    data["executable"] = paths.display_path(executable)
    if not executable.is_file():
        return failed_early(f"{paths.display_path(executable)} not found: "
                            f"{build_hint(run.config, 'Tests', arguments)}", EXIT_INIT_FAILED)
    try:
        environment = suite_environment(arguments)
    except FileNotFoundError as error:
        return failed_early(missing_sanitizer_runtime(run.name, error).detail, EXIT_INIT_FAILED)
    filters = list(run.filters)
    if arguments.filter:
        filters.append(f"--test-case={arguments.filter}")
    if run.sanitizer:
        data["sanitizer"] = run.sanitizer
    try:
        listed = list_test_cases(executable, filters, environment)
    except SkipCheckError as error:
        return failed_early(f"cannot list the test cases: {error}")
    skips = check_skips(listed)
    data["skipCheck"] = skips.to_json(arguments.allow_skips)
    if not arguments.allow_skips:
        for skipped_case in skips.unexpected:
            console.print(f"UNEXPECTED SKIP: {skipped_case}")
    selection = [case.name for case in listed if not case.skipped]
    if not selection:
        return failed_early("no test case ran" + (" (check --filter)" if arguments.filter else ""))

    kept = shards.machine_costs_path(run.report_stem)
    try:
        costs = shards.read_case_costs(kept, selection)
        unmeasured = len(selection) - len(costs)
        sizing = (f"sized from {paths.display_path(kept)}: {len(costs)} of {len(selection)} test case(s) measured"
                  + (f", {unmeasured} at their average" if unmeasured else "") if costs else
                  f"equal case counts: no measurement in {paths.display_path(kept)}")
    except ValueError as error:
        costs, sizing = {}, f"equal case counts: {error}"
    plans = shards.plan_shards(selection, shards.shard_count(selection, arguments.parallel, costs), costs)
    processes: list[ShardProcess] = []
    for plan in plans:
        shard_report, user_data, output = shard_files(run, plan.index)
        command = [str(executable), *filters, *plan.options(), *run.options, f"--user-data-dir={user_data.resolve()}",
                   "--reporters=junit", f"--out={shard_report}"]
        processes.append(ShardProcess(plan, command, shard_report, user_data, output))
    bound = max(0.0, tests_timeout(run, arguments) - (time.monotonic() - started))
    parallel = min(arguments.parallel, len(plans))
    expected = [plan.expected_seconds for plan in plans if plan.expected_seconds is not None]
    data.update({"selectedCases": len(selection), "shardCount": len(plans), "parallel": parallel, "sizing": sizing,
                 "measuredCases": len(costs), "costs": paths.display_path(kept),
                 "expectedSeconds": sum(expected) if expected else None})
    console.heading(f"{run.name}: {len(selection)} test case(s) in {len(plans)} shard(s), {parallel} at a time "
                    f"({sizing}" + (f"; {sum(expected):.0f} s of work expected" if expected else "")
                    + f"; {bound:.0f} s left of the run's bound): "
                      f"{format_command([paths.display_path(executable), *filters, *run.options])} --first=<a> "
                      f"--last=<b> --user-data-dir={paths.display_path(paths.TEST_RESULTS_ROOT / run.report_stem)}"
                      f"/Shard<k>/UserData")
    pool_started = time.monotonic()
    try:
        order = {plan.index: position for position, plan in enumerate(shards.start_order(plans))}
        least_available = run_shard_pool(sorted(processes, key=lambda shard: order[shard.plan.index]), parallel, bound,
                                         environment)
    except (ToolNotFoundError, OSError) as error:
        return failed_early(f"cannot run the shards: {error}", EXIT_INIT_FAILED)
    pool_seconds = time.monotonic() - pool_started

    outcomes = [evaluate_shard(shard, run, executable, bound, console) for shard in processes]
    counts = TestCounts()
    failures: list[str] = []
    for shard, outcome in zip(processes, outcomes):
        timing = (f"{describe_shard_time(shard)}; peak private memory {shard.peak_private_bytes >> 20} MB"
                  if shard.process is not None else "not started")
        console.print(f"{run.name}: {shard.plan.label}: {outcome.status.value}: {outcome.detail} ({timing})")
        if outcome.status != Status.PASSED and shard.process is not None:
            console.print(f"{shard.plan.label}: the end of {paths.display_path(shard.output)}:\n"
                          f"{read_shard_output(shard.output)[0]}")
        if outcome.counts is not None:
            counts.executed += outcome.counts.executed
            counts.passed += outcome.counts.passed
            counts.failed += outcome.counts.failed
            counts.skipped += outcome.counts.skipped
            failures += [f"{shard.plan.label}: {failure}" for failure in outcome.counts.failures]
    for failure in failures:
        console.print(f"FAILED: {failure}")
    peak_private = max(shard.peak_private_bytes for shard in processes)
    data.update({"testCases": counts.executed, "passed": counts.passed, "failed": counts.failed,
                 "skipped": counts.skipped, "shards": [outcome.data for outcome in outcomes],
                 "shardsSeconds": round(pool_seconds, 1), "peakPrivateBytes": peak_private,
                 "peakResidentBytes": max(shard.peak_resident_bytes for shard in processes),
                 "leastAvailableBytes": least_available})
    if failures:
        data["failures"] = failures
    # Every case a shard that did not run to its end never reached, in run order, so a rerun can pass them to --filter.
    not_run = [name for outcome in outcomes for name in outcome.data.get("notRun", [])]
    if not_run:
        data["notRun"] = not_run
    try:
        merged = shards.merge_reports([(shard.plan, shard.report) for shard in processes], run.junit_suite_name)
        if report is not None:
            shards.write_report(merged, report)
            data["junit"] = paths.display_path(report)
    except (OSError, ElementTree.ParseError) as error:
        return failed_early(f"cannot merge the shards' reports: {error}")
    duration = time.monotonic() - started

    failed = [(shard, outcome) for shard, outcome in zip(processes, outcomes) if outcome.status != Status.PASSED]
    if failed:
        status = Status.TIMEOUT if all(outcome.status == Status.TIMEOUT for _, outcome in failed) else Status.FAILED
        listed_failures = "; ".join(f"{shard.plan.label}: {outcome.detail}" for shard, outcome in failed)
        return Step(run.name, status, f"{len(failed)} of {len(plans)} shard(s) failed: {listed_failures}", duration,
                    data=data)
    longest = max(processes, key=lambda shard: shard.duration or 0.0)
    passed = (f"{len(selection)} test case(s) ({counts.passed} pass(es) through their subcases) passed in "
              f"{len(plans)} shard(s), {parallel} at a time, in {pool_seconds:.0f} s (the longest shard "
              f"{longest.duration or 0.0:.0f} s, {longest.plan.label}; the peak private memory of a shard "
              f"{peak_private >> 20} MB)")
    status, detail = describe_skip_check(skips, passed, arguments.allow_skips)
    if status == Status.FAILED:
        return Step(run.name, status, detail, duration, data=data)
    # A passing run measured the cases it ran: they replace those cases' kept costs for every checkout's next sharded
    # run of the report stem, and the cases it did not select keep theirs. A failed run leaves the kept costs alone.
    try:
        shards.keep_costs(merged, kept, selection)
    except OSError as error:
        problem = f"the measured costs could not be kept in {paths.display_path(kept)}: {error}"
        console.print(f"WARNING: {problem}")
        return Step(run.name, Status.WARNING, f"{detail}; {problem}", duration, data=data)
    data["keptCosts"] = paths.display_path(kept)
    return Step(run.name, Status.PASSED, detail, duration, data=data)


def editor_executable(config: str, build_root: Path = paths.BIN_ROOT) -> Path:
    """<build root>/<OutputDir>/Editor/Editor: the repository's bin/ by default, --build-root otherwise."""
    return build_root / paths.output_directory_name(config) / "Editor" / paths.executable_name("Editor")


def runtime_executable(config: str, build_root: Path = paths.BIN_ROOT) -> Path:
    """<build root>/<OutputDir>/Runtime/Runtime: the Runtime a testing export of `config` packages, which the export and
    games suites look up before they export."""
    return build_root / paths.output_directory_name(config) / "Runtime" / paths.executable_name("Runtime")


def venv_interpreter() -> Path:
    return MCP_VENV / ("Scripts/python.exe" if os.name == "nt" else "bin/python")


class CoverageError(Exception):
    """The registered methods could not be listed."""


def registered_methods(editor: Path) -> list[str]:
    """Every registered method except the test hooks, from the editor's own catalogue (--dump-reference writes
    Methods.json without the debug.* hooks, ADR 0008 decision 9)."""
    with tempfile.TemporaryDirectory(prefix="Test-Reference-") as directory:
        output = Path(directory) / "Reference"
        command = [str(editor), "--headless", "--renderer", "none", "--dump-reference", str(output),
                   f"--user-data-dir={Path(directory) / 'UserData'}"]
        try:
            result = run_captured(command, cwd=paths.REPOSITORY_ROOT, env=child_environment(),
                                  timeout=DUMP_REFERENCE_TIMEOUT_SECONDS)
        except ToolNotFoundError as error:
            raise CoverageError(str(error)) from error
        if not result.succeeded:
            raise CoverageError(f"{editor.name} --dump-reference {result.describe_exit()}: {result.tail(3)}")
        try:
            catalog = json.loads((output / "Methods.json").read_text(encoding="utf-8"))
            names = sorted(str(method["name"]) for method in catalog["Methods"])
        except (OSError, ValueError, KeyError, TypeError) as error:
            raise CoverageError(f"cannot read the method catalogue of {format_command(command)}: {error}") from error
    if not names:
        raise CoverageError(f"{paths.display_path(editor)} registers no methods")
    return names


def append_coverage_junit(report: Path, suite_name: str, uncovered: list[str], registered: int) -> None:
    """Adds the coverage gate to the automation JUnit file as a test suite of its own."""
    tree = ElementTree.parse(report)
    root = tree.getroot()
    suite = ElementTree.SubElement(root, "testsuite", {"name": f"{suite_name}.coverage", "tests": "1",
                                                       "failures": "1" if uncovered else "0", "errors": "0",
                                                       "skipped": "0", "time": "0"})
    case = ElementTree.SubElement(suite, "testcase", {"classname": f"{suite_name}.coverage",
                                                      "name": COVERAGE_CASE_NAME, "time": "0"})
    if uncovered:
        failure = ElementTree.SubElement(case, "failure", {
            "message": f"{len(uncovered)} of {registered} registered method(s) have no Python test"})
        failure.text = "\n".join(uncovered)
    ElementTree.indent(root, space="\t")
    tree.write(report, encoding="utf-8", xml_declaration=True)


def automation_timeout(config: str, arguments: argparse.Namespace) -> float:
    """The bound of the automation suite's run in `config`: --timeout when given, otherwise
    DEBUG_AUTOMATION_TIMEOUT_SECONDS in Debug and RELEASE_AUTOMATION_TIMEOUT_SECONDS in Release."""
    if arguments.timeout_given:
        return arguments.timeout
    return DEBUG_AUTOMATION_TIMEOUT_SECONDS if config == "Debug" else RELEASE_AUTOMATION_TIMEOUT_SECONDS


def run_automation(config: str, arguments: argparse.Namespace, console: Console) -> Step:
    name = f"automation {config}"
    editor = editor_executable(config)
    if not editor.is_file():
        return Step(name, Status.FAILED, f"{paths.display_path(editor)} not found: run python Scripts/Build.py "
                                         f"--config {config} --project Editor", exit_code=EXIT_INIT_FAILED)
    interpreter = venv_interpreter()
    if not interpreter.is_file():
        return Step(name, Status.FAILED, f"{paths.display_path(interpreter)} not found: run python Scripts/Setup.py "
                                         f"(it creates the MCP bridge's virtual environment the suite runs in)",
                    exit_code=EXIT_INIT_FAILED)
    suite_name = f"Automation.{config}"
    report = junit_path(f"Automation-{config}") if arguments.junit else None
    data: dict[str, object] = {"suite": "automation", "config": config, "editor": paths.display_path(editor)}

    with tempfile.TemporaryDirectory(prefix="Test-Automation-") as directory:
        coverage_file = Path(directory) / "CalledMethods.txt"
        runner_report = report if report is not None else Path(directory) / "Automation.xml"
        runner_report.parent.mkdir(parents=True, exist_ok=True)
        runner_report.unlink(missing_ok=True)
        command = [str(interpreter), str(UNITTEST_RUNNER), "--junit", str(runner_report), "--name", suite_name,
                   *(["--filter", arguments.filter] if arguments.filter else []),
                   *(str(test_directory) for test_directory in AUTOMATION_TEST_DIRECTORIES)]
        environment = child_environment({AUTOMATION_CONFIG_VARIABLE: config,
                                         AUTOMATION_COVERAGE_VARIABLE: str(coverage_file)})
        for variable in (*AUTOMATION_CLEARED_VARIABLES, AUTOMATION_REQUIRE_GPU_VARIABLE):
            environment.pop(variable, None)
        if arguments.require_gpu:
            environment[AUTOMATION_REQUIRE_GPU_VARIABLE] = "1"
        console.heading(f"automation ({config}): {paths.display_path(editor)}")
        try:
            result = run_streamed(command, cwd=paths.REPOSITORY_ROOT, env=environment,
                                  timeout=automation_timeout(config, arguments), echo=console.stream,
                                  collect=NO_DEVICE_PATTERN)
        except ToolNotFoundError as error:
            return Step(name, Status.FAILED, str(error), exit_code=EXIT_INIT_FAILED)
        no_device = DeviceReport.parse(result.collected).no_device
        data["noDevice"] = len(no_device)

        counts: TestCounts | None = None
        try:
            counts = read_junit(runner_report, None)
        except (OSError, ElementTree.ParseError):
            write_crash_junit(runner_report, suite_name, f"the automation suite {result.describe_exit()} without a "
                                                         f"JUnit report", result.tail(60))
        if report is not None:
            data["junit"] = paths.display_path(report)
        if counts is not None:
            data.update({"testCases": counts.executed, "passed": counts.passed, "failed": counts.failed,
                         "skipped": counts.skipped})
            if counts.failures:
                # The runner already streamed each traceback; the summary names the test and its message.
                summaries = [failure.split(" Traceback (most recent call last):", 1)[0].splitlines()[0]
                             for failure in counts.failures]
                data["failures"] = summaries
                for summary in summaries:
                    console.print(f"FAILED: {summary}")
        if result.timed_out:
            return Step(name, Status.TIMEOUT, f"the automation suite {result.describe_exit()}", result.duration,
                        data=data)

        coverage_detail = "method coverage not checked (--filter selects part of the suite)"
        uncovered: list[str] = []
        coverage_failure = ""
        if not arguments.filter:
            try:
                registered = registered_methods(editor)
                uncovered = coverage.uncovered_methods(registered, coverage.read_called_methods(coverage_file))
                data["coverage"] = {"registered": len(registered), "uncovered": uncovered}
                coverage_detail = f"method coverage {len(registered) - len(uncovered)}/{len(registered)}"
                if report is not None and counts is not None:
                    append_coverage_junit(report, suite_name, uncovered, len(registered))
                for method in uncovered:
                    console.print(f"UNCOVERED METHOD: {method}")
                if uncovered:
                    shown = ", ".join(uncovered[:UNCOVERED_IN_DETAIL])
                    more = len(uncovered) - UNCOVERED_IN_DETAIL
                    coverage_failure = (f"{len(uncovered)} registered method(s) have no Python test: {shown}"
                                        + (f" and {more} more" if more > 0 else ""))
            except CoverageError as error:
                coverage_failure = f"cannot check method coverage: {error}"
                data["coverage"] = {"error": str(error)}

    skips_allowed = result.exit_code == RUNNER_EXIT_SKIPPED and arguments.allow_skips
    if result.exit_code not in (0, RUNNER_EXIT_SKIPPED) or counts is None:
        if counts is not None and counts.failed:
            detail = f"{counts.failed} of {counts.executed} test(s) failed"
        else:
            detail = f"the automation suite exited with code {describe_exit_code(result.exit_code)}"
        if coverage_failure:
            detail += f"; {coverage_failure}"
        return Step(name, Status.FAILED, detail, result.duration, data=data)
    if result.exit_code == RUNNER_EXIT_SKIPPED and not skips_allowed:
        return Step(name, Status.FAILED, f"{counts.skipped} test(s) skipped: Python tests never skip (a missing editor "
                                         f"build or virtual environment is a failure; --allow-skips is contract "
                                         f"mode)", result.duration, data=data)
    if coverage_failure:
        return Step(name, Status.FAILED, coverage_failure, result.duration, data=data)
    skipped = f"; contract mode (--allow-skips): {counts.skipped} skipped" if skips_allowed else ""
    detail = f"{counts.passed} test(s) passed{skipped}; {coverage_detail}"
    if no_device:
        # Only without --require-gpu: with it, such a test fails (harness.require_gpu).
        return Step(name, Status.WARNING, f"{detail}; {len(no_device)} test(s) found no GPU device and passed without "
                                          f"running ({no_device[0]}); --require-gpu fails them instead",
                    result.duration, data=data)
    return Step(name, Status.PASSED, detail, result.duration, data=data)



# --------------------------------------------------------------------------------------------------------------------
# The feature suite (ADR 0022 decision 7)
# --------------------------------------------------------------------------------------------------------------------


def probe_rendering_editor(editor: Path, environment: dict[str, str] | None = None) -> str | None:
    """None when a headless editor can create its device here (`Editor --headless --frames 1` with the GPU test options
    exits 0); otherwise why not: its exit code and the last error line it printed (Tests/Automation/harness.py).
    `environment` is the suite's (default: child_environment())."""
    with tempfile.TemporaryDirectory(prefix="Test-GpuProbe-") as directory:
        command = [str(editor), "--headless", "--frames", "1", *GPU_PROBE_ARGUMENTS, f"--user-data-dir={directory}"]
        try:
            result = run_captured(command, cwd=paths.REPOSITORY_ROOT,
                                  env=environment if environment is not None else child_environment(),
                                  timeout=GPU_PROBE_TIMEOUT_SECONDS)
        except ToolNotFoundError as error:
            return f"the editor could not run its device probe: {error}"
    if result.succeeded:
        return None
    lines = [line.strip() for line in result.output.splitlines() if line.strip()]
    errors = [line for line in lines if "[error]" in line or "[critical]" in line]
    cause = (errors or lines or ["no output"])[-1]
    return f"a headless editor {result.describe_exit()} creating its device: {cause}"


def snapshot_project(root: Path) -> dict[str, str]:
    """The SHA-256 of every file below `root` outside its Library/ directory, by '/'-separated relative path."""
    snapshot: dict[str, str] = {}
    for directory, directories, files in os.walk(root):
        current = Path(directory)
        if current == root:
            directories[:] = [name for name in directories if name != PROJECT_CACHE_DIRECTORY]
        directories.sort()
        for name in sorted(files):
            path = current / name
            snapshot[path.relative_to(root).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
    return snapshot


def compare_snapshots(before: dict[str, str], after: dict[str, str]) -> list[str]:
    """One "<change>: <path>" line per file that a run changed, added or removed, sorted by path."""
    changes: list[str] = []
    for path in sorted(set(before) | set(after)):
        if path not in after:
            changes.append(f"removed: {path}")
        elif path not in before:
            changes.append(f"added: {path}")
        elif before[path] != after[path]:
            changes.append(f"changed: {path}")
    return changes


def describe_lines(lines: list[str]) -> str:
    shown = "; ".join(lines[:FAILURES_IN_DETAIL])
    more = len(lines) - FAILURES_IN_DETAIL
    return shown + (f" and {more} more" if more > 0 else "")


def feature_command(editor: Path, report: Path, user_data: Path) -> list[str]:
    """The feature suite's FeatureTest run: the committed project in editor mode, read strictly (Editor --strict:
    unknown fields and components in its .eproj, scenes and prefabs are errors, Architecture §6)."""
    return [str(editor), "--headless", "--project", str(FEATURE_PROJECT), "--run-tests", STRICT_EDITOR_ARGUMENT,
            "--audio-device", "none", "--expect-no-gpu-errors", "--junit", str(report), f"--user-data-dir={user_data}"]


def run_feature(config: str, arguments: argparse.Namespace, console: Console) -> Step:
    """FeatureTest in editor mode: the run, the six per-mode gates of its report, no skipped case and an unchanged
    project (ADR 0022 decision 7)."""
    sanitizer = getattr(arguments, "sanitizer", None)
    name = f"feature {config}{sanitizer_name_suffix(sanitizer)}"
    editor = editor_executable(config, arguments.build_root)
    if not editor.is_file():
        return Step(name, Status.FAILED, f"{paths.display_path(editor)} not found: "
                                         f"{build_hint(config, 'Editor', arguments)}", exit_code=EXIT_INIT_FAILED)
    try:
        environment = suite_environment(arguments)
    except FileNotFoundError as error:
        return missing_sanitizer_runtime(name, error)
    data: dict[str, object] = {"suite": "feature", "config": config, "editor": paths.display_path(editor),
                               "project": paths.display_path(FEATURE_PROJECT)}
    if sanitizer:
        data["sanitizer"] = sanitizer
    reason = probe_rendering_editor(editor, environment)
    if reason is not None:
        data["noDevice"] = reason
        if arguments.require_gpu:
            return Step(name, Status.FAILED, f"no usable Vulkan device (--require-gpu): {reason}", data=data)
        console.print(f"{NO_DEVICE_TEXT}{name}: {reason}")
        return Step(name, Status.WARNING, f"no usable Vulkan device, so FeatureTest passed without running ({reason}); "
                                          f"--require-gpu fails instead", data=data)

    with tempfile.TemporaryDirectory(prefix="Test-Feature-") as directory:
        stem = f"Feature-{config}{sanitizer_stem_suffix(sanitizer)}"
        report = junit_path(stem) if arguments.junit else Path(directory) / f"{stem}.xml"
        json_report = report.with_suffix(".json")
        report.parent.mkdir(parents=True, exist_ok=True)
        report.unlink(missing_ok=True)
        json_report.unlink(missing_ok=True)
        command = feature_command(editor, report, Path(directory) / "UserData")
        console.heading(f"{name}: {format_command([paths.display_path(editor), *command[1:]])}")
        before = snapshot_project(FEATURE_PROJECT)
        try:
            result = run_streamed(command, cwd=paths.REPOSITORY_ROOT, env=environment,
                                  timeout=arguments.timeout, echo=console.stream, collect=SANITIZER_ERROR_PATTERN)
        except ToolNotFoundError as error:
            return Step(name, Status.FAILED, str(error), exit_code=EXIT_INIT_FAILED, data=data)
        changes = compare_snapshots(before, snapshot_project(FEATURE_PROJECT))
        if result.collected:
            data["sanitizerErrors"] = result.collected
        if arguments.junit:
            data["junit"] = paths.display_path(report)
            data["json"] = paths.display_path(json_report)
        if result.timed_out:
            return Step(name, Status.TIMEOUT, f"the FeatureTest run {result.describe_exit()}", result.duration,
                        data=data)

        failures: list[str] = []
        if result.exit_code != EXIT_SUCCESS:
            failures.append(f"the editor {result.describe_exit()}")
        if result.collected:
            failures.append(describe_sanitizer_errors(result.collected))
        try:
            feature = coverage.read_feature_report(json_report)
            data.update({"cases": len(json.loads(json_report.read_text(encoding="utf-8"))["cases"]),
                         "passedRun": feature.passed})
            failures += coverage.evaluate_feature_report(feature)
        except ValueError as error:
            failures.append(f"no readable report: {error}")
        failures += [f"Projects/FeatureTest {change} outside Library/" for change in changes]
        if changes:
            data["changedFiles"] = changes
    for failure in failures:
        console.print(failure if failure.startswith("UNCOVERED ") else f"FAILED: {failure}")
    if failures:
        data["failures"] = failures
        uncovered = [line for line in failures if line.startswith("UNCOVERED ")]
        other = [line for line in failures if not line.startswith("UNCOVERED ")]
        parts = ([describe_lines(other)] if other else []) + ([f"{len(uncovered)} uncovered entr"
                                                               f"{'y' if len(uncovered) == 1 else 'ies'} "
                                                               f"({describe_lines(uncovered)})"] if uncovered else [])
        return Step(name, Status.FAILED, "; ".join(parts), result.duration, data=data)
    return Step(name, Status.PASSED, "FeatureTest passed with the six editor-mode gates evaluated and green; "
                                     "Projects/FeatureTest unchanged", result.duration, data=data)


# --------------------------------------------------------------------------------------------------------------------
# The export suite (ADR 0024 decision 9)
# --------------------------------------------------------------------------------------------------------------------


@dataclasses.dataclass
class ExportedRun:
    """One configuration of the export suite: its step and its run's report (None when none could be read)."""

    step: Step
    report: coverage.FeatureReport | None = None


def tail_lines(path: Path, count: int) -> str:
    """The last `count` lines of the text file `path`, or why it cannot be read."""
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError as error:
        return f"({paths.display_path(path)} cannot be read: {error})"
    return "\n".join(lines[-count:])


def describe_export_error(error: Any) -> str:
    """An engine_client.EngineError of project.export: its detail and each issue's pointer and message."""
    issues = [f"{issue.get('pointer', '') or '(root)'}: {issue.get('message', '')}" for issue in error.issues
              if isinstance(issue, dict)]
    return error.detail + (f" ({'; '.join(issues)})" if issues else "")


def install_package(output: Path, config: str, name: str = exports.FEATURE_TEST_NAME) -> Path:
    """Moves the export in `output` to exports.package_directory(config, name) (bin/Exports/<config>/<name>), replacing
    an earlier one; returns the package directory. Raises OSError when the earlier package cannot be removed or the move
    fails."""
    package = exports.package_directory(config, name)
    if package.exists():
        shutil.rmtree(package)
    package.parent.mkdir(parents=True, exist_ok=True)
    shutil.move(str(output), str(package))
    return package


def check_testing_user_data(package: Path, name: str = exports.FEATURE_TEST_NAME, log_name: str = "") -> list[str]:
    """The user-data failures of a --feature-test run of the package of the game `name` in `package` (ADR 0024 decision
    9 step 4, the Dist half of "Export: user data goes to the manifest Name folder"): its log, <log_name>.log (`name`
    when empty), must be in exports.testing_user_data(package, name), and no folder named after the product may exist
    beside that one. The Runtime names its log after its executable's stem (Architecture §4.4: Logs/<exe>.log), which
    is the Name on Windows (<Name>.exe) but loses the part after a dot of the Name elsewhere, so a caller that knows the
    executable passes its stem as `log_name`."""
    user_data = exports.testing_user_data(package, name)
    failures: list[str] = []
    log = user_data / "Logs" / f"{log_name or name}.log"
    if not log.is_file():
        failures.append(f"the run wrote no {paths.display_path(log)}")
    product = user_data.parent / paths.workspace_name()
    if product.exists():
        failures.append(f"the run wrote user data under the product's name ({paths.display_path(product)})")
    return failures


def run_export_configuration(client: Any, engine_client: Any, config: str, arguments: argparse.Namespace,
                             console: Console, reports: Path) -> ExportedRun:
    """One configuration of the export suite on the editor `client` drives: the testing export, its package moved to
    bin/Exports/<config>/FeatureTest, the package's --feature-test run with its reports in `reports`/bin/TestResults,
    the run's user data, the evaluation of its report against the configuration's own mode and its counted
    Debug.Break."""
    name = f"export {config}"
    data: dict[str, object] = {"suite": "export", "config": config}
    started = time.monotonic()
    label = exports.FEATURE_TEST_EXPORT_LABEL
    console.heading(f"{name}: project.export {{config: {config}, testing: true, label: {label}}}")
    try:
        result = client.call("project.export", {"config": config, "testing": True, "label": label},
                             timeout=arguments.timeout)
    except engine_client.EngineError as error:
        return ExportedRun(Step(name, Status.FAILED, f"project.export failed: {describe_export_error(error)}",
                                time.monotonic() - started, data=data))
    except TimeoutError as error:
        return ExportedRun(Step(name, Status.TIMEOUT, f"project.export did not finish: {error}",
                                time.monotonic() - started, data=data))
    data.update({"files": len(result.get("files", [])), "testSuites": result.get("testSuiteCount"),
                 "replays": result.get("replayCount")})
    try:
        package = install_package(Path(result["outputDirectory"]), config)
    except OSError as error:
        destination = paths.display_path(exports.package_directory(config))
        return ExportedRun(Step(name, Status.FAILED, f"cannot move the export to {destination}: {error}",
                                time.monotonic() - started, data=data))
    executable = exports.package_executable(package)
    data["package"] = paths.display_path(package)
    if not executable.is_file():
        return ExportedRun(Step(name, Status.FAILED, f"the package holds no {paths.display_path(executable)}",
                                time.monotonic() - started, data=data))

    # The run's working directory decides where its reports go (ADR 0022 decision 7): <working>/bin/TestResults.
    json_report = reports / "bin" / "TestResults" / f"{exports.FEATURE_TEST_NAME}-{config}.json"
    json_report.unlink(missing_ok=True)
    json_report.with_suffix(".xml").unlink(missing_ok=True)
    command = [str(executable), "--headless", "--feature-test",
               *(["--expect-no-gpu-errors"] if config != "Dist" else [])]
    console.heading(f"{name}: {format_command([paths.display_path(executable), *command[1:]])}")
    try:
        run = run_streamed(command, cwd=reports, env=child_environment(), timeout=arguments.timeout,
                           echo=console.stream)
    except ToolNotFoundError as error:
        return ExportedRun(Step(name, Status.FAILED, str(error), time.monotonic() - started, data=data))
    data["report"] = paths.display_path(json_report)
    log = exports.testing_user_data(package) / "Logs" / f"{exports.FEATURE_TEST_NAME}.log"
    if run.timed_out:
        console.print(tail_lines(log, LOG_TAIL_LINES))
        return ExportedRun(Step(name, Status.TIMEOUT, f"the {config} FeatureTest run {run.describe_exit()}",
                                time.monotonic() - started, data=data))

    failures: list[str] = []
    if run.exit_code != EXIT_SUCCESS:
        failures.append(f"the {config} FeatureTest run {run.describe_exit()}")
        console.print(f"The end of {paths.display_path(log)}:")
        console.print(tail_lines(log, LOG_TAIL_LINES))
    failures += check_testing_user_data(package)
    report: coverage.FeatureReport | None = None
    try:
        report = coverage.read_feature_report(json_report)
        failures += coverage.evaluate_feature_report(report, expected_mode=config)
        failures += exports.debug_break_failures(json_report)
    except ValueError as error:
        failures.append(f"no readable report: {error}")
    duration = time.monotonic() - started
    for failure in failures:
        console.print(failure if failure.startswith("UNCOVERED ") else f"FAILED: {failure}")
    if failures:
        data["failures"] = failures
        uncovered = [line for line in failures if line.startswith("UNCOVERED ")]
        other = [line for line in failures if not line.startswith("UNCOVERED ")]
        parts = ([describe_lines(other)] if other else []) + ([f"{len(uncovered)} uncovered entr"
                                                               f"{'y' if len(uncovered) == 1 else 'ies'} "
                                                               f"({describe_lines(uncovered)})"] if uncovered else [])
        return ExportedRun(Step(name, Status.FAILED, "; ".join(parts), duration, data=data), report)
    return ExportedRun(Step(name, Status.PASSED, f"the testing export ({data['testSuites']} suite(s), "
                                                 f"{data['replays']} replay(s)) passed --feature-test with the six "
                                                 f"{config}-mode gates evaluated and green; user data in "
                                                 f"{paths.display_path(exports.testing_user_data(package))}",
                            duration, data=data), report)


def run_export_merge(runs: dict[str, ExportedRun], arguments: argparse.Namespace, console: Console) -> Step:
    """The cross-mode union merge of the Editor report and both exported runs' (coverage.merge_coverage, §15.6), or why
    it cannot run: one configuration only (skipped), an Editor report that is missing or stale (exit code 3, never
    rerun here, ADR 0023)."""
    missing = [config for config in exports.EXPORTED_CONFIGURATIONS if config not in runs]
    if missing:
        return Step(MERGE_STEP_NAME, Status.SKIPPED, f"the merge needs the Editor, Release and Dist reports, and this "
                                                     f"run exported no {', '.join(missing)}")
    editor_report = arguments.editor_report or DEFAULT_EDITOR_REPORT
    data: dict[str, object] = {"suite": "export", "editorReport": paths.display_path(editor_report)}
    reason = exports.stale_report_reason(editor_report, exports.report_inputs("Release", "editor"))
    if reason is not None:
        return Step(MERGE_STEP_NAME, Status.FAILED, f"{reason}: run python Scripts/Test.py --suite feature --config "
                                                    f"Release --junit first", exit_code=EXIT_INIT_FAILED, data=data)
    reports: list[coverage.FeatureReport | None] = []
    try:
        reports.append(coverage.read_feature_report(editor_report))
    except ValueError as error:
        console.print(f"Test.py: the Editor report cannot be used: {error}")
        reports.append(None)
    reports += [runs[config].report for config in exports.EXPORTED_CONFIGURATIONS]
    readable = [report for report in reports if report is not None]
    failures = (unreadable_report_failures(reports) if len(readable) != len(reports)
                else coverage.merge_coverage(readable))
    for failure in failures:
        console.print(failure)
    if failures:
        data["failures"] = failures
        return Step(MERGE_STEP_NAME, Status.FAILED, f"{len(failures)} merge failure(s): {describe_lines(failures)}",
                    data=data)
    return Step(MERGE_STEP_NAME, Status.PASSED, "the union of the Editor, Release and Dist runs covers every "
                                                "registered entry and every run passed", data=data)


def run_export(configs: list[str], arguments: argparse.Namespace, console: Console) -> list[Step]:
    """The export suite (ADR 0024 decision 9): FeatureTest's testing export in each of `configs` from one Release editor
    on a copy of the project, each package's --feature-test run and evaluation, then the coverage merge."""
    editor = editor_executable(exports.EXPORTING_EDITOR_CONFIGURATION)
    names = [f"export {config}" for config in configs]
    if not editor.is_file():
        return [Step(name, Status.FAILED, f"{paths.display_path(editor)} not found: run python Scripts/Build.py "
                                          f"--config {exports.EXPORTING_EDITOR_CONFIGURATION} --project Editor",
                     exit_code=EXIT_INIT_FAILED) for name in names]
    for config in configs:
        runtime = runtime_executable(config)
        if not runtime.is_file():
            return [Step(f"export {config}", Status.FAILED, f"{paths.display_path(runtime)} not found: run python "
                                                            f"Scripts/Build.py --config {config} --project Runtime",
                         exit_code=EXIT_INIT_FAILED)]
    steps: list[Step]
    reason = probe_rendering_editor(editor)
    if reason is not None:
        data = {"suite": "export", "noDevice": reason}
        if arguments.require_gpu:
            steps = [Step(name, Status.FAILED, f"no usable Vulkan device (--require-gpu): {reason}", data=data)
                     for name in names]
        else:
            console.print(f"{NO_DEVICE_TEXT}export: {reason}")
            steps = [Step(name, Status.WARNING, f"no usable Vulkan device, so the testing export passed without "
                                                f"running ({reason}); --require-gpu fails instead", data=data)
                     for name in names]
        steps.append(Step(MERGE_STEP_NAME, Status.SKIPPED, "nothing was exported"))
    else:
        steps = drive_exports(editor, configs, arguments, console)
    if arguments.junit:
        report = junit_path(EXPORT_REPORT_STEM)
        write_junit(report, EXPORT_REPORT_STEM, steps)
        for step in steps:
            step.data["junit"] = paths.display_path(report)
    return steps


def drive_exports(editor: Path, configs: list[str], arguments: argparse.Namespace, console: Console) -> list[Step]:
    """run_export's work with a device: the Release editor on a copy of FeatureTest with its Library/, one
    run_export_configuration per configuration, the editor always stopped, then the merge."""
    engine_client = import_engine_client()
    runs: dict[str, ExportedRun] = {}
    with tempfile.TemporaryDirectory(prefix="Test-Export-") as directory:
        work = Path(directory)
        # With --junit the runs write bin/TestResults/FeatureTest-<Config>.* of the repository (ADR 0022 decision 7).
        reports = paths.REPOSITORY_ROOT if arguments.junit else work / "Reports"
        reports.mkdir(parents=True, exist_ok=True)
        try:
            project_file = copy_project(FEATURE_PROJECT, work / "FeatureTest", keep_cache=True)
            console.heading(f"export: {paths.display_path(editor)} on a copy of {paths.display_path(FEATURE_PROJECT)}")
            process = engine_client.launch_editor(editor, list(EXPORT_EDITOR_ARGUMENTS), work / "UserData",
                                                  paths.workspace_name(), environment=child_environment())
        except (RuntimeError, TimeoutError, ValueError, OSError) as error:
            return [Step(f"export {', '.join(configs)}", Status.FAILED,
                         f"the exporting editor could not start: {error}")]
        try:
            client = process.connect("export", call_log=engine_client.CallLog(None))
            with client:
                client.call("project.open", {"path": str(project_file.parent)}, timeout=arguments.timeout)
                for config in configs:
                    runs[config] = run_export_configuration(client, engine_client, config, arguments, console, reports)
                try:
                    client.call("session.shutdown", {"force": True}, timeout=EDITOR_SHUTDOWN_TIMEOUT_SECONDS)
                except (engine_client.EngineError, engine_client.ConnectionClosed, TimeoutError):
                    pass  # the process is stopped below either way
            process.wait(EDITOR_SHUTDOWN_TIMEOUT_SECONDS)
        except (engine_client.EngineError, engine_client.ConnectionClosed, engine_client.ProtocolError, TimeoutError,
                OSError) as error:
            done = [run.step for run in runs.values()]
            return done + [Step(f"export {config}", Status.FAILED, f"the exporting editor failed: {error}\n"
                                                                   f"{process.output()}")
                           for config in configs if config not in runs]
        finally:
            process.kill()
        steps = [runs[config].step for config in configs]
        steps.append(run_export_merge(runs, arguments, console))
    return steps


# --------------------------------------------------------------------------------------------------------------------
# The determinism suite (ADR 0022 decision 7, §15.1 T3d)
# --------------------------------------------------------------------------------------------------------------------


def glob_regex(pattern: str) -> re.Pattern[str]:
    """The Testing.Replays glob rules of MatchesPathGlob (Engine/Core/PathGlob.h), which the editor, the Runtime and
    testing exports share: '*' any characters but '/', '?' one character but '/', "**" any characters ("**/" also no
    directory at all). Both run the vectors of Tests/Data/PathGlob/Cases.json (ADR 0024 decision 7)."""
    parts: list[str] = []
    index = 0
    while index < len(pattern):
        if pattern.startswith("**/", index):
            parts.append("(?:.*/)?")
            index += 3
        elif pattern.startswith("**", index):
            parts.append(".*")
            index += 2
        elif pattern[index] == "*":
            parts.append("[^/]*")
            index += 1
        elif pattern[index] == "?":
            parts.append("[^/]")
            index += 1
        else:
            parts.append(re.escape(pattern[index]))
            index += 1
    return re.compile("".join(parts) + r"\Z")


def expand_replay_globs(project: Path, globs: list[str]) -> list[str]:
    """The project-relative .replay files below Assets/ that `globs` (Testing.Replays) match, sorted and unique, as the
    editor expands them. Raises ValueError for a glob without wildcards that names no replay."""
    assets = project / "Assets"
    files = sorted(path.relative_to(project).as_posix() for path in assets.rglob("*.replay") if path.is_file()) \
        if assets.is_dir() else []
    matched: set[str] = set()
    for glob in globs:
        pattern = glob[len("project://"):] if glob.startswith("project://") else glob
        expression = glob_regex(pattern)
        hits = [path for path in files if expression.match(path)]
        if not hits and not any(character in glob for character in "*?"):
            raise ValueError(f"the replay '{glob}' of Testing.Replays is missing")
        matched.update(hits)
    return sorted(matched)


@dataclasses.dataclass
class ReplayOutcome:
    """One replay verified by one editor: its observed state hash (empty when none), why it failed, and its input
    check's warning (games.input_check_warning), which never fails it."""

    path: str
    state_hash: str = ""
    problems: list[str] = dataclasses.field(default_factory=list)
    warnings: list[str] = dataclasses.field(default_factory=list)


@dataclasses.dataclass
class InputCheck:
    """The input check of a project's replays with input events (input_check_failures), by replay: the failure lines
    of those that fail it, and the warning of each that fails it only at its checkpoints (games.input_check_warning)."""

    failures: dict[str, list[str]] = dataclasses.field(default_factory=dict)
    warnings: dict[str, str] = dataclasses.field(default_factory=dict)


def copy_project(source: Path, destination: Path, keep_cache: bool = False) -> Path:
    """Copies the project `source` to `destination`, without its Build/ directory (exports, never project input) and
    without its Library/ directory unless `keep_cache` (the import cache, which then saves the copy's editor the
    imports, without the project lock file of an editor that may hold the source); returns its project file."""
    cache = source / PROJECT_CACHE_DIRECTORY
    skipped = {PROJECT_BUILD_DIRECTORY} | (set() if keep_cache else {PROJECT_CACHE_DIRECTORY})

    def ignored(directory: str, names: list[str]) -> list[str]:
        if Path(directory) == source:
            return [name for name in names if name in skipped]
        if Path(directory) == cache:
            return [name for name in names if name == PROJECT_LOCK_FILE]
        return []

    shutil.copytree(source, destination, ignore=ignored)
    files = sorted(destination.glob("*.eproj"))
    if len(files) != 1:
        raise ValueError(f"{paths.display_path(source)} holds {len(files)} project files, not one")
    return files[0]


def verify_replays(editor: Path, project_file: Path, replays: list[str], user_data: Path,
                   timeout: float) -> list[ReplayOutcome]:
    """Starts `editor --headless --renderer none --audio-device none --automation --strict` on `project_file` and runs
    input.replay {path, verify: true, strictHash: true} for each of `replays`, in order, then the input check of each
    replay with input events (input_check_failures). Each outcome holds the observed stateHash and any failure; the
    editor is always stopped. Raises RuntimeError when the editor cannot be started or reached, and ValueError when a
    replay file cannot be read."""
    engine_client = import_engine_client()
    events = games.replay_event_counts(project_file.parent, replays)
    process = engine_client.launch_editor(editor, [*DETERMINISM_EDITOR_ARGUMENTS, "--project", str(project_file)],
                                          user_data, paths.workspace_name(), environment=child_environment())
    outcomes: list[ReplayOutcome] = []
    try:
        client = process.connect("determinism", call_log=engine_client.CallLog(None))
        with client:
            outcomes = replay_outcomes(client, engine_client, replays, timeout)
            checked = input_check_failures(client, engine_client, events, timeout)
            for outcome in outcomes:
                outcome.problems += checked.failures.get(outcome.path, [])
                if outcome.path in checked.warnings:
                    outcome.warnings.append(checked.warnings[outcome.path])
            try:
                client.call("session.shutdown", {"force": True}, timeout=EDITOR_SHUTDOWN_TIMEOUT_SECONDS)
            except (engine_client.EngineError, engine_client.ConnectionClosed, TimeoutError):
                pass  # the process is stopped below either way
        process.wait(EDITOR_SHUTDOWN_TIMEOUT_SECONDS)
    except (engine_client.ConnectionClosed, engine_client.ProtocolError, TimeoutError, OSError) as error:
        raise RuntimeError(f"{editor.name} on {paths.display_path(project_file)}: {error}\n"
                           f"{process.output()}") from error
    finally:
        process.kill()
    return outcomes


def replay_outcomes(client: Any, engine_client: Any, replays: list[str], timeout: float) -> list[ReplayOutcome]:
    """input.replay {path, verify: true, strictHash: true} for each of `replays`, in order, on the open session of
    `client` (an engine_client.EngineClient; `engine_client` is the module, for its EngineError): each outcome holds the
    observed stateHash and any failure (a refused or failed verification, a replay stopped before its final tick).
    Connection errors (engine_client.ConnectionClosed, ProtocolError, TimeoutError) propagate to the caller."""
    outcomes: list[ReplayOutcome] = []
    for path in replays:
        outcome = ReplayOutcome(path)
        try:
            result = client.call("input.replay", {"path": path, "verify": True, "strictHash": True}, timeout=timeout)
        except engine_client.EngineError as error:
            result = error.data.get("replay") if isinstance(error.data.get("replay"), dict) else {}
            outcome.problems.append(f"input.replay failed: {error.detail}")
        outcome.state_hash = str(result.get("stateHash", ""))
        if result and not result.get("passed", False) and not outcome.problems:
            outcome.problems.append("verification failed")
        if result.get("stopReason"):
            outcome.problems.append(f"stopped before its final tick: {result['stopReason']}")
        outcomes.append(outcome)
    return outcomes


def input_check_failures(client: Any, engine_client: Any, events: dict[str, int], timeout: float) -> InputCheck:
    """The input check of the replays in `events` ({project-relative path: input event count}) that hold input events
    (M16 friction S2-01): each is verified again with input.replay {verify: true, strictHash: true, withoutInput: true,
    continuePastCheckpoint: true} on the open session of `client`, and that verification must fail
    (games.evaluate_input_check), since a replay whose outcome does not depend on its input proves nothing about its
    gameplay. The run plays on past the checkpoints that differ (Docs/Decisions/0030-m19-contract.md decision 3), so a
    failed check whose run reached the recorded final hash anyway gets games.input_check_warning's warning. Returns the
    failure lines of the replays that fail it and those warnings; afterwards no play session is left (play.stop, a
    failure naming the first replay checked when it is refused). Connection errors propagate to the caller."""
    check = InputCheck()
    checked = [replay for replay, count in events.items() if count > 0]
    for replay in checked:
        params = {"path": replay, "verify": True, "strictHash": True, "withoutInput": True,
                  "continuePastCheckpoint": True}
        try:
            result = client.call("input.replay", params, timeout=timeout)
            lines = games.evaluate_input_check(replay, events[replay], result, None)
        except engine_client.EngineError as error:
            lines = games.evaluate_input_check(replay, events[replay], None, (error.error_code, error.detail))
            outcome = error.data.get("replay") if isinstance(error.data, dict) else None
            if not lines and (warning := games.input_check_warning(replay, outcome)) is not None:
                check.warnings[replay] = warning
        if lines:
            check.failures[replay] = lines
    if checked and client.call("play.state", {}, timeout=timeout).get("state") != "Edit":
        try:
            client.call("play.stop", {}, timeout=timeout)
        except engine_client.EngineError as error:
            check.failures.setdefault(checked[0], []).append(f"play.stop after the input check failed: {error.detail}")
    return check


def determinism_problems(committed: dict[str, str], outcomes: dict[str, list[ReplayOutcome]],
                         exported: dict[str, dict[str, str]]) -> dict[str, list[str]]:
    """The problems of every committed replay (committed FinalStateHash by path), by path: each editor run's own
    verification problems ("<run>: <problem>", `outcomes` by run label), then exports.compare_determinism_runs over the
    hashes of the editor runs and the exported runs (`exported`: {run label: {path: hash}}), and for a replay with any
    problem a last line naming every run's hash ("hashes: <run> <hash>, ..."), so a failure reads on its own."""
    runs: dict[str, dict[str, str]] = {run: {outcome.path: outcome.state_hash for outcome in results
                                             if outcome.state_hash}
                                       for run, results in outcomes.items()}
    runs.update(exported)
    compared = exports.compare_determinism_runs(committed, runs)
    ordered = ([run for run in exports.DETERMINISM_RUNS if run in runs]
               + sorted(set(runs) - set(exports.DETERMINISM_RUNS)))
    problems: dict[str, list[str]] = {}
    for path in sorted(committed):
        lines = [f"{run}: {problem}" for run, results in outcomes.items() for outcome in results
                 if outcome.path == path for problem in outcome.problems]
        lines += compared[path]
        if lines:
            lines.append("hashes: " + ", ".join(f"{run} {runs[run].get(path) or '(none)'}" for run in ordered))
        problems[path] = lines
    return problems


def import_engine_client() -> Any:
    """Tools/Automation/engine_client.py, the standard-library automation client (Architecture §13.2)."""
    tools = str(paths.REPOSITORY_ROOT / "Tools" / "Automation")
    if tools not in sys.path:
        sys.path.insert(0, tools)
    import engine_client  # noqa: PLC0415  (Tools/Automation is on sys.path only from here)
    return engine_client


def write_determinism_junit(path: Path, problems: dict[str, list[str]]) -> None:
    root = ElementTree.Element("testsuites")
    failures = sum(1 for lines in problems.values() if lines)
    suite = ElementTree.SubElement(root, "testsuite", {"name": DETERMINISM_REPORT_STEM, "tests": str(len(problems)),
                                                       "failures": str(failures), "errors": "0", "skipped": "0"})
    for replay in sorted(problems):
        case = ElementTree.SubElement(suite, "testcase", {"classname": DETERMINISM_REPORT_STEM, "name": replay})
        if problems[replay]:
            ElementTree.SubElement(case, "failure", {"message": problems[replay][0]}).text = "\n".join(problems[replay])
    ElementTree.indent(root, space="\t")
    path.parent.mkdir(parents=True, exist_ok=True)
    ElementTree.ElementTree(root).write(path, encoding="utf-8", xml_declaration=True)


def read_exported_runs(configs: list[str]) -> tuple[dict[str, dict[str, str]], dict[str, str]]:
    """The exported runs of `configs` (Release, Dist) that the export suite of this tree left: ({run label: {replay
    path: hash}} of every current report, {run label: why it is not compared} for every missing, stale or unreadable
    one; exports.stale_report_reason over exports.report_inputs, ADR 0024 decision 10)."""
    runs: dict[str, dict[str, str]] = {}
    reasons: dict[str, str] = {}
    for config in configs:
        label = f"Exported {config}"
        report = paths.TEST_RESULTS_ROOT / f"{exports.FEATURE_TEST_NAME}-{config}.json"
        reason = exports.stale_report_reason(report, exports.report_inputs(config, "exported"))
        if reason is None:
            try:
                runs[label] = exports.read_replay_hashes(report)
                continue
            except ValueError as error:
                reason = str(error)
        reasons[label] = reason
    return runs, reasons


def run_determinism(configs: list[str], arguments: argparse.Namespace, console: Console) -> Step:
    """Every FeatureTest replay in the runs `configs` select (exports.DETERMINISM_RUNS: the Debug and Release editors,
    the exported Release and Dist runs' reports), compared with its committed hash and across the runs (one step, ADR
    0022 decision 7, ADR 0024 decision 10)."""
    name = f"determinism {', '.join(configs)}"
    data: dict[str, object] = {"suite": "determinism", "configs": configs}
    editors = {config: editor_executable(config) for config in configs if config in DEVELOPMENT_CONFIGURATIONS}
    exported_configs = [config for config in configs if config in exports.EXPORTED_CONFIGURATIONS]
    for config, editor in editors.items():
        if not editor.is_file():
            return Step(name, Status.FAILED, f"{paths.display_path(editor)} not found: run python Scripts/Build.py "
                                             f"--config {config} --project Editor", exit_code=EXIT_INIT_FAILED)
    started = time.monotonic()
    try:
        project = json.loads(FEATURE_PROJECT_FILE.read_text(encoding="utf-8"))
        globs = project.get("Testing", {}).get("Replays", [])
        if not isinstance(globs, list) or not all(isinstance(glob, str) for glob in globs):
            raise ValueError("Testing.Replays must be a list of strings")
        replays = expand_replay_globs(FEATURE_PROJECT, globs)
        committed: dict[str, str] = {}
        for replay in replays:
            document = json.loads((FEATURE_PROJECT / replay).read_text(encoding="utf-8"))
            committed[replay] = str(document.get("FinalStateHash", ""))
    except (OSError, ValueError, AttributeError) as error:
        return Step(name, Status.FAILED, f"cannot read the replays of {paths.display_path(FEATURE_PROJECT_FILE)}: "
                                         f"{error}", data=data)
    data["replays"] = replays
    if not replays:
        if arguments.junit:
            write_determinism_junit(junit_path(DETERMINISM_REPORT_STEM), {})
        return Step(name, Status.WARNING, f"Testing.Replays of {paths.display_path(FEATURE_PROJECT_FILE)} matches no "
                                          f"replay, so nothing was verified", data=data)

    # The exported runs come from the export suite's reports of this tree, never rerun (ADR 0023).
    exported, not_compared = read_exported_runs(exported_configs)
    if not_compared:
        data["notCompared"] = not_compared
        if arguments.require_gpu:
            label, reason = next(iter(not_compared.items()))
            return Step(name, Status.FAILED, f"{label} has no current report ({reason}): run python Scripts/Test.py "
                                             f"--suite export --config {','.join(exported_configs)} --junit",
                        exit_code=EXIT_INIT_FAILED, data=data)

    outcomes: dict[str, list[ReplayOutcome]] = {}
    for config, editor in editors.items():
        label = f"Editor {config}"
        console.heading(f"determinism {label}: {len(replays)} replay(s) in {paths.display_path(editor)} "
                        f"(--renderer none)")
        with tempfile.TemporaryDirectory(prefix=f"Test-Determinism-{config}-") as directory:
            try:
                project_file = copy_project(FEATURE_PROJECT, Path(directory) / "FeatureTest")
                outcomes[label] = verify_replays(editor, project_file, replays, Path(directory) / "UserData",
                                                 arguments.timeout)
            except (RuntimeError, ValueError, OSError) as error:
                return Step(name, Status.FAILED, f"the {config} editor could not verify the replays: {error}",
                            data=data)
        for outcome in outcomes[label]:
            console.print(f"  {label} {outcome.path}: {outcome.state_hash or '(no hash)'}"
                          + (f" ({'; '.join(outcome.problems)})" if outcome.problems else ""))
            for warning in outcome.warnings:
                console.print(f"  warning: {label}: {warning}")
    for label, hashes in exported.items():
        for replay in replays:
            console.print(f"  {label} {replay}: {hashes.get(replay) or '(no hash)'}")
    problems = determinism_problems(committed, outcomes, exported)
    data["hashes"] = {**{label: {outcome.path: outcome.state_hash for outcome in results}
                         for label, results in outcomes.items()}, **exported}
    warnings = [f"{label}: {warning}" for label, results in outcomes.items() for outcome in results
                for warning in outcome.warnings]
    if warnings:
        data["warnings"] = warnings
    if arguments.junit:
        report = junit_path(DETERMINISM_REPORT_STEM)
        write_determinism_junit(report, problems)
        data["junit"] = paths.display_path(report)
    duration = time.monotonic() - started
    failed = {replay: lines for replay, lines in problems.items() if lines}
    for replay, lines in sorted(failed.items()):
        for line in lines:
            console.print(f"FAILED: {replay}: {line}")
    if failed:
        data["failures"] = failed
        first = sorted(failed)[0]
        return Step(name, Status.FAILED, f"{len(failed)} of {len(replays)} replay(s) failed: {first}: "
                                         f"{failed[first][0]}", duration, data=data)
    runs = [*outcomes, *exported]
    compared = f" in {', '.join(runs)}" + (", which agree" if len(runs) > 1 else "")
    detail = f"{len(replays)} replay(s) matched their committed FinalStateHash{compared}" if runs \
        else f"no run of {len(replays)} replay(s) was compared"
    if not_compared:
        reasons = "; ".join(f"{label}: {reason}" for label, reason in not_compared.items())
        return Step(name, Status.WARNING, f"{detail}; not compared ({reasons}): run python Scripts/Test.py --suite "
                                          f"export --junit first, and --require-gpu fails instead", duration, data=data)
    return Step(name, Status.PASSED, detail, duration, data=data)


# --------------------------------------------------------------------------------------------------------------------
# The games suite (Docs/Decisions/0026-m16-contract.md decisions 7 and 8, §15.1 T5)
# --------------------------------------------------------------------------------------------------------------------


def games_audit_step(project: games.GameProject, console: Console) -> Step:
    """"games <Name> audit": provenance.audit_project of the project's staged files (index mode, the acceptance mode);
    it needs neither a build nor a device. A failure names its findings ("<code> <path>"; the console and the step's
    "audit" data list every one) with exit code 1, or 3 when a required file is missing or git fails."""
    name = f"games {project.name} audit"
    data: dict[str, object] = {"suite": "games", "project": paths.display_path(project.directory)}
    started = time.monotonic()
    console.heading(f"{name}: the provenance audit of the staged {paths.display_path(project.directory)}")
    try:
        audit = provenance.audit_project(project.directory, "index")
    except (RuntimeError, ValueError) as error:
        return Step(name, Status.FAILED, f"the provenance audit could not run: {error}", time.monotonic() - started,
                    exit_code=EXIT_INIT_FAILED, data=data)
    data["audit"] = provenance.audit_to_json(audit)
    for warning in audit.warnings:
        console.print(f"  warning {warning.code}: {warning.path}: {warning.detail}")
    for finding in audit.findings:
        console.print(f"  {finding.code}: {finding.path}: {finding.detail}")
    duration = time.monotonic() - started
    counts = audit.counts
    if not audit.findings:
        return Step(name, Status.PASSED, f"index: {counts.get('files', 0)} engine-consumed file(s), "
                                         f"{counts.get('entries', 0)} entries, {counts.get('transcriptLines', 0)} "
                                         f"transcript line(s) ({counts.get('requests', 0)} requests), "
                                         f"{len(audit.warnings)} warning(s)", duration, data=data)
    named = "; ".join(f"{finding.code} {finding.path or '(the project)'}"
                      for finding in audit.findings[:GAMES_FINDINGS_IN_DETAIL])
    more = len(audit.findings) - GAMES_FINDINGS_IN_DETAIL
    return Step(name, Status.FAILED, f"{len(audit.findings)} provenance finding(s): {named}"
                                     + (f" and {more} more" if more > 0 else ""),
                duration, exit_code=provenance.audit_exit_code(audit), data=data)


def git_toplevel(directory: Path) -> Path:
    """The work tree root of the git repository that holds `directory` (git rev-parse --show-toplevel). Raises
    RuntimeError naming the command and its output when git is missing or fails."""
    command = ["git", "-C", str(directory), "rev-parse", "--show-toplevel"]
    try:
        result = run_captured(command, cwd=paths.REPOSITORY_ROOT, env=child_environment(), timeout=GIT_TIMEOUT_SECONDS)
    except ToolNotFoundError as error:
        raise RuntimeError(f"{format_command(command)} could not run: {error}") from error
    if not result.succeeded:
        raise RuntimeError(f"{format_command(command)} {result.describe_exit()}: {result.tail(3)}")
    return Path(result.output.strip()).resolve()


def materialize_game(project: games.GameProject, destination: Path) -> Path:
    """The staged files of `project` as a fresh clone of the commit about to be made holds them
    (provenance.materialize_index below `destination`: no Library/, no Build/, no untracked or ignored file); returns
    the copy's project directory. Raises RuntimeError when git fails and ValueError when the index holds no project
    file."""
    copy = provenance.materialize_index(git_toplevel(project.directory), project.directory.resolve(), destination)
    if not (copy / project.project_file.name).is_file():
        raise ValueError(f"the index holds no {paths.display_path(project.project_file)}")
    return copy


def game_replay_hashes(document: Any) -> dict[str, str]:
    """{replay path: finalStateHash} of the "replay:<path>" suite rows of a TestRunResult document that carry a hash,
    as exports.read_replay_hashes reads them from a report file."""
    rows = document.get("suites") if isinstance(document, dict) else None
    hashes: dict[str, str] = {}
    for row in rows if isinstance(rows, list) else []:
        if not isinstance(row, dict) or not isinstance(row.get("suite"), str):
            continue
        state_hash = row.get("finalStateHash")
        if row["suite"].startswith(games.REPLAY_SUITE_PREFIX) and isinstance(state_hash, str) and state_hash:
            hashes[row["suite"][len(games.REPLAY_SUITE_PREFIX):]] = state_hash
    return hashes


def failed_with(step: Step, line: str, status: Status = Status.FAILED) -> Step:
    """`step` failed with `line` added to its failures: a session check that came after the step was decided (the
    exit code of the editor that also ran it, a refused session.shutdown, a broken connection or a timeout). A step
    that had not failed takes `status`; one that had keeps its own."""
    failures = [*step.data.get("failures", []), line] if step.failed else [line]
    data = {**step.data, "failures": failures}
    return Step(step.name, step.status if step.failed else status, describe_lines(failures), step.duration,
                exit_code=step.exit_code, data=data)


def failed_with_lines(step: Step, lines: list[str], status: Status = Status.FAILED) -> Step:
    """failed_with for each of `lines` in order; `step` unchanged when there is none."""
    for line in lines:
        step = failed_with(step, line, status)
    return step


@dataclasses.dataclass
class GameCopy:
    """The staged copy one editor session of a game runs on, and what the games suite reads from it."""

    directory: Path  # the copy's project directory (materialize_game)
    project_file: Path
    testing: games.TestingSettings
    matched: list[str]  # the project-relative replays Testing.Replays matches (expand_replay_globs)
    committed: dict[str, str]  # their committed FinalStateHash
    events: dict[str, int] = dataclasses.field(default_factory=dict)  # their input event counts (the input check)


def check_game_in_editor(client: Any, engine_client: Any, project: games.GameProject, config: str, copy: GameCopy,
                         hashes: dict[str, dict[str, str]], data: dict[str, object], arguments: argparse.Namespace,
                         console: Console) -> list[str]:
    """The editor half's checks on the open session (decision 8 step 2), as failure lines: first the build settings of
    the copy's project file (games.check_build_settings: StartScene and Export.BuildScenes set, and Export.BuildScenes
    listing StartScene, Docs/Decisions/0027-m17-contract.md decision 4, B1; its lines come first, a project file it
    cannot read is one line naming the file, and the other checks run either way), then script.check and
    project.validate clean, the upgrade dry run with no changed file, test.run {} evaluated with games.evaluate_run
    in Editor mode (its replay hashes go into `hashes` as "Editor <config>", and with --junit the document into
    games.editor_report_path), at least one committed replay with input events (games.check_replay_acceptance), the
    input check of every committed replay with input events (input_check_failures: its verification without them must
    fail, M16 friction S2-01; the warnings of those whose run without input differed only at checkpoints go into
    `data` as "warnings" and to the console, never into the failure lines), and no replay below Assets/ that
    Testing.Replays leaves out."""
    console.heading(f"games {project.name} Editor {config}: the build settings of {copy.project_file.name}")
    try:
        failures = games.check_build_settings(copy.project_file)
    except ValueError as error:
        failures = [f"the build settings cannot be checked: {error}"]

    def call(method: str, params: dict[str, Any]) -> dict[str, Any] | None:
        console.heading(f"games {project.name} Editor {config}: {method}")
        try:
            return client.call(method, params, timeout=arguments.timeout)
        except engine_client.EngineError as error:
            failures.append(f"{method} failed: {describe_export_error(error)}")
            return None

    checked = call("script.check", {})
    if checked is not None:
        failures += games.check_script_check(checked)
    validated = call("project.validate", {})
    if validated is not None:
        failures += games.check_validate(validated)
    upgraded = call("project.upgrade", {"dryRun": True})
    if upgraded is not None:
        failures += games.check_upgrade_dry_run(upgraded, project)
    result = call("test.run", {})
    if result is not None:
        try:
            # A result over the bounded-output limit comes back as a file in the copy's Library/ (§13.4).
            document = engine_client.load_offloaded(result)
        except (OSError, ValueError, engine_client.ProtocolError) as error:
            failures.append(f"the test.run result cannot be read: {error}")
        else:
            failures += games.evaluate_run(document, "Editor", copy.testing, copy.committed)
            hashes[f"Editor {config}"] = game_replay_hashes(document)
            data["hashes"] = hashes[f"Editor {config}"]
            if arguments.junit:
                report = games.editor_report_path(project, config)
                report.parent.mkdir(parents=True, exist_ok=True)
                report.write_text(json.dumps({key: value for key, value in document.items() if key != "_meta"},
                                             indent="\t") + "\n", encoding="utf-8")
                data["report"] = paths.display_path(report)
    failures += games.check_replay_acceptance(copy.events)
    with_events = sorted(replay for replay, count in copy.events.items() if count > 0)
    if with_events:
        console.heading(f"games {project.name} Editor {config}: input.replay {{verify, strictHash, withoutInput, "
                        f"continuePastCheckpoint}} of {len(with_events)} replay(s) with input events, which must fail")
        checked = input_check_failures(client, engine_client, copy.events, arguments.timeout)
        data["inputChecked"] = with_events
        for replay in sorted(checked.failures):
            failures += checked.failures[replay]
        if checked.warnings:
            data["warnings"] = [checked.warnings[replay] for replay in sorted(checked.warnings)]
            for warning in data["warnings"]:
                console.print(f"  warning: {warning}")
    failures += games.check_replays_matched(copy.directory, copy.matched)
    return failures


def locate_testing_package(result: dict[str, Any]) -> tuple[Path, Path, str]:
    """(the export's output directory, its executable relative to that directory, the game's Name) of the result of a
    testing project.export {config: Dist} (Docs/Decisions/0027-m17-contract.md decision 4, B2): the executable is the
    result's `executable`, which must lie below its `outputDirectory`, and the Name is the package manifest's
    (games.read_game_name), read where the exporter writes it: <outputDirectory>/Game.json, or on macOS the bundle's
    Contents/Resources/Game.json beside the Contents/MacOS folder that holds the executable (Exporter.cpp:
    GetPackageResources). The bundle is never spelled from the .eproj's stem or the Name, so the stem cannot come back
    on a host the Windows gate does not see. Raises ValueError with the one failure line of the Dist step: a result
    without outputDirectory or executable, an executable outside outputDirectory, or a manifest that read_game_name
    refuses (naming the manifest)."""
    output = result.get("outputDirectory")
    if not isinstance(output, str) or not output:
        raise ValueError(f"the testing {DIST_HALF} export's result has no outputDirectory")
    executable = result.get("executable")
    if not isinstance(executable, str) or not executable:
        raise ValueError(f"the testing {DIST_HALF} export's result has no executable")
    output_directory, executable_path = Path(output), Path(executable)
    relative = executable_path.relative_to(output_directory) if executable_path.is_relative_to(output_directory) \
        else None
    if relative is None or not relative.parts or ".." in relative.parts:
        raise ValueError(f"the testing {DIST_HALF} export's executable {executable} is not below its outputDirectory "
                         f"{output}")
    if paths.host().is_macos:
        manifest = executable_path.parent.parent / MACOS_BUNDLE_RESOURCES / games.GAME_MANIFEST_FILE
    else:
        manifest = output_directory / games.GAME_MANIFEST_FILE
    try:
        game = games.read_game_name(manifest)
    except ValueError as error:
        raise ValueError(f"the testing {DIST_HALF} export's manifest does not name the game: {error}") from error
    return output_directory, relative, game


def dist_export_timeout(arguments: argparse.Namespace, copy: GameCopy, feature_test: bool) -> float:
    """How long the Dist half waits for a project.export of `copy`: --timeout, plus EXPORT_FEATURE_TEST_RUN_SECONDS for
    an export that runs its own feature test (`feature_test`), plus EXPORT_NATIVE_BUILD_SECONDS for a game with Native/,
    whose export builds its Runtime first (Docs/Decisions/0030-m19-contract.md decisions 10 and 33)."""
    timeout = arguments.timeout
    if feature_test:
        timeout += EXPORT_FEATURE_TEST_RUN_SECONDS
    if (copy.directory / native_build.NATIVE_DIRECTORY).is_dir():
        timeout += EXPORT_NATIVE_BUILD_SECONDS
    return timeout


def check_game_export(client: Any, engine_client: Any, project: games.GameProject, copy: GameCopy,
                      hashes: dict[str, dict[str, str]], work: Path, data: dict[str, object],
                      arguments: argparse.Namespace, console: Console) -> Step:
    """The Dist half on the open session of the Release editor (decision 8 step 3): project.export {config: Dist,
    testing: true, featureTest: true} (its call bounded by dist_export_timeout: --timeout plus the bound of the export's
    own feature-test run, and of its native Runtime build for a game with Native/), located with
    locate_testing_package (its executable from the result, the game's Name from its manifest,
    Docs/Decisions/0027-m17-contract.md decision 4, B2) and installed to
    bin/Exports/Dist/<Game>/ without the testing user data the export's own feature-test run left in it (so the check of
    the user data sees only this half's run), the package's --feature-test run from a temporary working directory (its
    reports copied to games.dist_report_path with --junit, so the export stage's FeatureTest-Dist reports are never
    touched), its exit code, testing user data and games.evaluate_run in Dist mode, games.compare_game_hashes over the
    committed hashes, every editor half of this run (`hashes`) and the exported run, games.check_replay_acceptance (a
    game whose determinism rests on no replay with input fails here too), games.check_feature_test (the hashes the
    export's own feature test reported, which a builder reads, must equal those of the package's run here:
    Docs/Decisions/0030-m19-contract.md decision 10), then a plain project.export {config: Dist, smokeTest: true} into
    the editor's export root, checked with games.check_smoke. <Game> is the project's Name, whatever the .eproj's file
    stem (project.name), which names only the step and its reports."""
    name = f"games {project.name} Dist"
    started = time.monotonic()
    console.heading(f"{name}: project.export {{config: {DIST_HALF}, testing: true, featureTest: true}}")
    try:
        result = client.call("project.export", {"config": DIST_HALF, "testing": True, "featureTest": True},
                             timeout=dist_export_timeout(arguments, copy, feature_test=True))
    except engine_client.EngineError as error:
        return Step(name, Status.FAILED, f"the testing {DIST_HALF} export failed: {describe_export_error(error)}",
                    time.monotonic() - started, data=data)
    data.update({"testSuites": result.get("testSuiteCount"), "replays": result.get("replayCount")})
    try:
        output, relative_executable, game = locate_testing_package(result)
    except ValueError as error:
        return Step(name, Status.FAILED, str(error), time.monotonic() - started, data=data)
    try:
        package = install_package(output, DIST_HALF, game)
    except OSError as error:
        destination = paths.display_path(exports.package_directory(DIST_HALF, game))
        return Step(name, Status.FAILED, f"cannot move the testing export to {destination}: {error}",
                    time.monotonic() - started, data=data)
    executable = package / relative_executable
    data["package"] = paths.display_path(package)
    if not executable.is_file():
        return Step(name, Status.FAILED, f"the package holds no {paths.display_path(executable)}",
                    time.monotonic() - started, data=data)
    # The export's own feature-test run (Exporter.h step 6a) ran in the package's testing user data and left its log and
    # reports there; its hashes are in `result`. They go, so check_testing_user_data sees only what the run below
    # writes.
    leftover = exports.testing_user_data(package, game)
    try:
        if leftover.exists():
            shutil.rmtree(leftover)
    except OSError as error:
        return Step(name, Status.FAILED, f"cannot remove the export's own feature-test user data "
                                         f"{paths.display_path(leftover)}: {error}", time.monotonic() - started,
                    data=data)

    # The Runtime names its reports FeatureTest-Dist whatever the game (RuntimeApp.cpp), below its working directory.
    run_directory = work / "DistRun"
    run_directory.mkdir(parents=True, exist_ok=True)
    report = run_directory / "bin" / "TestResults" / f"{exports.FEATURE_TEST_NAME}-{DIST_HALF}.json"
    command = [str(executable), "--headless", "--feature-test"]
    console.heading(f"{name}: {format_command([paths.display_path(executable), *command[1:]])}")
    try:
        run = run_streamed(command, cwd=run_directory, env=child_environment(), timeout=arguments.timeout,
                           echo=console.stream)
    except ToolNotFoundError as error:
        return Step(name, Status.FAILED, str(error), time.monotonic() - started, data=data)
    # The user data takes the Name, the log the executable's stem (check_testing_user_data).
    log_name = relative_executable.stem
    log = exports.testing_user_data(package, game) / "Logs" / f"{log_name}.log"
    if run.timed_out:
        console.print(tail_lines(log, LOG_TAIL_LINES))
        return Step(name, Status.TIMEOUT, f"the {DIST_HALF} --feature-test run {run.describe_exit()}",
                    time.monotonic() - started, data=data)
    failures: list[str] = []
    if run.exit_code != EXIT_SUCCESS:
        failures.append(f"the {DIST_HALF} --feature-test run {run.describe_exit()}")
        console.print(f"The end of {paths.display_path(log)}:")
        console.print(tail_lines(log, LOG_TAIL_LINES))
    failures += check_testing_user_data(package, game, log_name)
    exported: dict[str, str] = {}
    warnings: list[str] = []
    try:
        failures += games.evaluate_run(json.loads(report.read_text(encoding="utf-8")), DIST_HALF, copy.testing,
                                       copy.committed)
        exported = exports.read_replay_hashes(report)
        feature_failures, warnings = games.check_feature_test(result, exported, arguments.require_gpu)
        failures += feature_failures
    except (OSError, ValueError) as error:
        failures.append(f"no readable --feature-test report: {error}")
    if arguments.junit:
        for suffix in (".json", ".xml"):
            source = report.with_suffix(suffix)
            if source.is_file():
                destination = games.dist_report_path(project, suffix)
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, destination)
        data["report"] = paths.display_path(games.dist_report_path(project, ".json"))
    runs = {**hashes, EXPORTED_DIST_RUN: exported}
    data["hashes"] = runs
    failures += games.compare_game_hashes(copy.committed, runs)
    failures += games.check_replay_acceptance(copy.events)

    console.heading(f"{name}: project.export {{config: {DIST_HALF}, smokeTest: true}}")
    try:
        smoke = client.call("project.export", {"config": DIST_HALF, "smokeTest": True},
                            timeout=dist_export_timeout(arguments, copy, feature_test=False))
        smoke_failures, smoke_warnings = games.check_smoke(smoke, arguments.require_gpu)
        failures += smoke_failures
        warnings += smoke_warnings
        data["smokeTestRan"] = smoke.get("smokeTestRan")
    except engine_client.EngineError as error:
        failures.append(f"the plain {DIST_HALF} export failed: {describe_export_error(error)}")
    duration = time.monotonic() - started
    for failure in failures:
        console.print(f"FAILED: {failure}")
    if failures:
        data["failures"] = failures
        return Step(name, Status.FAILED, describe_lines(failures), duration, data=data)
    compared = ", ".join(runs)
    detail = (f"the testing {DIST_HALF} export ({data['testSuites']} suite(s), {data['replays']} replay(s)) passed "
              f"--feature-test with every replay at its committed FinalStateHash in {compared}")
    if warnings:
        data["warnings"] = warnings
        return Step(name, Status.WARNING, f"{detail}; {'; '.join(warnings)}", duration, data=data)
    return Step(name, Status.PASSED, f"{detail}; the plain {DIST_HALF} export's smoke test exited 0", duration,
                data=data)


def shutdown_game_editor(client: Any, engine_client: Any) -> list[str]:
    """session.shutdown {}, as failure lines: none when the editor accepts it; when it refuses (unsaved changes in the
    open scene, which no check may leave), a failure, and session.shutdown {force: true} so the editor still exits."""
    try:
        client.call("session.shutdown", {}, timeout=EDITOR_SHUTDOWN_TIMEOUT_SECONDS)
        return []
    except engine_client.EngineError as error:
        client.call("session.shutdown", {"force": True}, timeout=EDITOR_SHUTDOWN_TIMEOUT_SECONDS)
        return [f"session.shutdown refused to exit ({error.detail}): the checks left unsaved changes in the open scene"]


def drive_game_session(project: games.GameProject, config: str, editor_half: bool, dist_half: bool,
                       hashes: dict[str, dict[str, str]], arguments: argparse.Namespace,
                       console: Console) -> tuple[Step | None, Step | None]:
    """One strict rendering editor of `config` on a fresh copy of the project's staged files (materialize_game),
    started through engine_client (GAMES_EDITOR_ARGUMENTS, --user-data-dir and --export-root in a temporary directory):
    with `editor_half` the checks of check_game_in_editor, with `dist_half` those of check_game_export, then
    session.shutdown, after which the editor must exit 0 and, for the editor half, the copy must be unchanged outside
    Library/ (snapshot_project). What fails after the Dist checks (a refused session.shutdown, a broken connection, a
    timeout, the exit code) fails the editor step when an editor half shares the session, and the Dist step otherwise.
    Returns (the "games <Name> Editor <config>" step or None, the "games <Name> Dist" step or None)."""
    editor = editor_executable(config)
    shown = paths.display_path(project.directory)
    editor_name = f"games {project.name} Editor {config}"
    dist_name = f"games {project.name} Dist"
    editor_data: dict[str, object] = {"suite": "games", "project": shown, "config": config,
                                      "editor": paths.display_path(editor)}
    dist_data: dict[str, object] = {"suite": "games", "project": shown, "config": DIST_HALF,
                                    "editor": paths.display_path(editor)}
    started = time.monotonic()

    def failed(lines: list[str], status: Status = Status.FAILED,
               done: Step | None = None) -> tuple[Step | None, Step | None]:
        """Both requested steps failed with `lines`. A Dist step already `done` keeps its result when the editor half
        shares the session, whose step reports the lines; without an editor half the lines fail it (failed_with_lines),
        so a Dist-only run never drops a failure that came after its checks."""
        duration = time.monotonic() - started
        detail = describe_lines(lines)
        editor_step = Step(editor_name, status, detail, duration, data=editor_data) if editor_half else None
        if done is not None:
            return editor_step, done if editor_half else failed_with_lines(done, lines, status)
        return editor_step, Step(dist_name, status, detail, duration, data=dist_data) if dist_half else None

    engine_client = import_engine_client()
    with tempfile.TemporaryDirectory(prefix=f"Test-Games-{config}-") as directory:
        work = Path(directory)
        try:
            copy_directory = materialize_game(project, work / "Index")
            project_file = copy_directory / project.project_file.name
            testing = games.read_testing(project_file)
            matched = expand_replay_globs(copy_directory, list(testing.replays))
            copy = GameCopy(copy_directory, project_file, testing, matched,
                            games.committed_hashes(copy_directory, matched),
                            games.replay_event_counts(copy_directory, matched))
        except (RuntimeError, ValueError, OSError) as error:
            return failed([f"the staged project cannot be prepared: {error}"])
        editor_data["replays"] = copy.committed
        # A native game's editor opens the copy with its module loaded (ADR 0030 decision 35).
        native_failures = games.prepare_native_editor(copy.directory, work / "UserData", config)
        if native_failures:
            return failed(native_failures)
        before = snapshot_project(copy.directory)
        command = [*GAMES_EDITOR_ARGUMENTS, "--export-root", str(work / "Exports"), "--project", str(project_file)]
        console.heading(f"games {project.name} ({config} editor on the staged files): "
                        f"{format_command([paths.display_path(editor), *command])}")
        try:
            process = engine_client.launch_editor(editor, command, work / "UserData", paths.workspace_name(),
                                                  environment=child_environment())
        except (RuntimeError, TimeoutError, ValueError, OSError) as error:
            return failed([f"the {config} editor could not start: {error}"])
        editor_failures: list[str] = []
        dist_step: Step | None = None
        try:
            client = process.connect("games", call_log=engine_client.CallLog(None))
            with client:
                if editor_half:
                    editor_failures += check_game_in_editor(client, engine_client, project, config, copy, hashes,
                                                            editor_data, arguments, console)
                if dist_half:
                    dist_step = check_game_export(client, engine_client, project, copy, hashes, work, dist_data,
                                                  arguments, console)
                editor_failures += shutdown_game_editor(client, engine_client)
            exit_code = process.wait(EDITOR_SHUTDOWN_TIMEOUT_SECONDS)
        except TimeoutError as error:
            return failed([*editor_failures, f"the {config} editor did not answer in time: {error}"], Status.TIMEOUT,
                          dist_step)
        except (engine_client.EngineError, engine_client.ConnectionClosed, engine_client.ProtocolError,
                OSError) as error:
            console.print(process.output())
            return failed([*editor_failures, f"the {config} editor failed: {error}"], Status.FAILED, dist_step)
        finally:
            process.kill()
        exit_failure = (f"the {config} editor exited with code {describe_exit_code(exit_code)} after session.shutdown "
                        f"(--expect-no-gpu-errors fails it on any GPU error or warning)") if exit_code != 0 else ""
        if not editor_half:
            # The Dist step is this session's only step: a refused session.shutdown and the exit code fail it.
            lines = [*editor_failures, *([exit_failure] if exit_failure else [])]
            return None, failed_with_lines(dist_step, lines) if dist_step is not None else None
        editor_failures += [exit_failure] if exit_failure else []
        for change in compare_snapshots(before, snapshot_project(copy.directory)):
            kind, path = change.split(": ", 1)
            editor_failures.append(f"{path}: {kind} by the {config} editor's run, which must leave the staged files "
                                   f"as committed")
    # A shared session's Dist half counts in its own step.
    duration = time.monotonic() - started - (dist_step.duration if dist_step is not None else 0.0)
    for failure in editor_failures:
        console.print(f"FAILED: {failure}")
    if editor_failures:
        editor_data["failures"] = editor_failures
        return Step(editor_name, Status.FAILED, describe_lines(editor_failures), duration, data=editor_data), dist_step
    checked = sum(1 for count in copy.events.values() if count > 0)
    return (Step(editor_name, Status.PASSED, f"script.check, project.validate and the upgrade dry run clean; test.run "
                                             f"passed with {len(copy.committed)} replay(s) at their committed "
                                             f"FinalStateHash; {checked} replay(s) with input events fail without it; "
                                             f"the editor exited 0 and left the staged files unchanged",
                 duration, data=editor_data), dist_step)


def missing_game_builds(halves: list[str], exported: bool, arguments: argparse.Namespace) -> dict[str, str]:
    """{half: why it cannot run} for each requested half whose build is missing: an editor half's editor, and for the
    Dist half the Release editor that exports and the Dist Runtime the export packages (decision 8)."""
    missing: dict[str, str] = {}
    for config in halves:
        editor = editor_executable(config)
        if not editor.is_file():
            missing[config] = f"{paths.display_path(editor)} not found: {build_hint(config, 'Editor', arguments)}"
    if exported:
        problems: list[str] = []
        editor = editor_executable(exports.EXPORTING_EDITOR_CONFIGURATION)
        if not editor.is_file():
            problems.append(f"{paths.display_path(editor)} not found: "
                            f"{build_hint(exports.EXPORTING_EDITOR_CONFIGURATION, 'Editor', arguments)}")
        runtime = runtime_executable(DIST_HALF)
        if not runtime.is_file():
            problems.append(f"{paths.display_path(runtime)} not found: {build_hint(DIST_HALF, 'Runtime', arguments)}")
        if problems:
            missing[DIST_HALF] = "; ".join(problems)
    return missing


def run_game_halves(project: games.GameProject, halves: list[str], exported: bool, missing: dict[str, str],
                    no_device: str | None, arguments: argparse.Namespace, console: Console) -> list[tuple[str, Step]]:
    """The editor halves (`halves`, Debug before Release) and with `exported` the Dist half of one project, as
    (configuration, step) pairs: a half whose build is `missing` fails with exit code 3; without a device
    (`no_device`, the probe's reason) the others end as warnings, or fail under --require-gpu, and nothing is copied
    or started; otherwise each editor half runs its own editor, and the Dist half shares the Release half's session,
    or runs a Release editor of its own when the Release half is not requested."""
    names = {config: f"games {project.name} Editor {config}" for config in halves}
    if exported:
        names[DIST_HALF] = f"games {project.name} Dist"
    shown = paths.display_path(project.directory)
    steps: dict[str, Step] = {half: Step(names[half], Status.FAILED, detail, exit_code=EXIT_INIT_FAILED,
                                         data={"suite": "games", "project": shown, "config": half})
                              for half, detail in missing.items() if half in names}
    runnable = [half for half in names if half not in steps]
    if no_device is not None:
        for half in runnable:
            data = {"suite": "games", "project": shown, "config": half, "noDevice": no_device}
            what = "exported half" if half == DIST_HALF else "editor half"
            if arguments.require_gpu:
                steps[half] = Step(names[half], Status.FAILED, f"no usable Vulkan device (--require-gpu): {no_device}",
                                   data=data)
            else:
                steps[half] = Step(names[half], Status.WARNING, f"no usable Vulkan device, so the {what} passed "
                                                                f"without running ({no_device}); --require-gpu fails "
                                                                f"instead", data=data)
        return [(half, steps[half]) for half in names]
    hashes: dict[str, dict[str, str]] = {}
    shares_session = DIST_HALF in runnable and exports.EXPORTING_EDITOR_CONFIGURATION in runnable
    for config in [half for half in runnable if half != DIST_HALF]:
        with_dist = shares_session and config == exports.EXPORTING_EDITOR_CONFIGURATION
        editor_step, dist_step = drive_game_session(project, config, True, with_dist, hashes, arguments, console)
        if editor_step is not None:
            steps[config] = editor_step
        if dist_step is not None:
            steps[DIST_HALF] = dist_step
    if DIST_HALF in runnable and DIST_HALF not in steps:
        _, dist_step = drive_game_session(project, exports.EXPORTING_EDITOR_CONFIGURATION, False, True, hashes,
                                          arguments, console)
        if dist_step is not None:
            steps[DIST_HALF] = dist_step
    return [(half, steps[half]) for half in names]


def run_games(configs: list[str], arguments: argparse.Namespace, console: Console) -> list[Step]:
    """The games suite (ADR 0026 decision 8) over the requested configurations: Debug and Release select those editors'
    halves, Dist the exported half the Release editor drives. Every staged game project (games.discover_projects in
    index mode) gets "games <Name> audit", then its halves; a project found on disk but not staged gets one passed step,
    "games <Name>", and nothing else. Staged projects that share an .eproj stem or a Name
    (games.check_distinct_projects) fail the "games" step with one line per collision, and then no project runs. The
    builds the halves need are looked up after the audits, then the device is probed once, and only then are the staged
    files copied. With --junit each requested configuration's steps go to games.junit_path(<Config>), the audit and
    suite-level steps into the first requested configuration's file."""
    configs = [config for config in paths.CONFIGURATIONS if config in configs]
    first = configs[0]
    assigned: list[tuple[str, Step]] = []  # (the configuration whose JUnit file holds the step, the step)
    try:
        staged = games.discover_projects(paths.REPOSITORY_ROOT, "index")
        on_disk = games.discover_projects(paths.REPOSITORY_ROOT, "disk")
    except ValueError as error:
        assigned.append((first, Step(GAMES_STEP_NAME, Status.FAILED, str(error), data={"suite": "games"})))
    except RuntimeError as error:
        assigned.append((first, Step(GAMES_STEP_NAME, Status.FAILED, f"cannot list the staged game projects: {error}",
                                     exit_code=EXIT_INIT_FAILED, data={"suite": "games"})))
    else:
        collisions = games.check_distinct_projects(staged, "index")
        if collisions:
            # Their steps, reports or Dist packages would collide (Docs/Decisions/0030-m19-contract.md decision 12), so
            # no project is audited, probed, copied or named below.
            for line in collisions:
                console.print(f"FAILED: {line}")
            staged, on_disk = [], []
            assigned.append((first, Step(GAMES_STEP_NAME, Status.FAILED, "; ".join(collisions),
                                         data={"suite": "games", "failures": collisions})))
        directories = {project.directory for project in staged}
        unstaged = [project for project in on_disk if project.directory not in directories]
        if not staged and not unstaged and not collisions:
            assigned.append((first, Step(GAMES_STEP_NAME, Status.PASSED, NO_GAME_PROJECT_NOTE,
                                         data={"suite": "games"})))
        # The audits need neither a build nor a device.
        audits = [games_audit_step(project, console) for project in staged]
        halves = [config for config in configs if config in games.EDITOR_CONFIGURATIONS]
        exported = DIST_HALF in configs
        missing = missing_game_builds(halves, exported, arguments) if staged else {}
        runnable = [half for half in [*halves, *([DIST_HALF] if exported else [])] if half not in missing]
        no_device: str | None = None
        if staged and runnable:
            # The probe runs an editor that exists: the first runnable half's (the Dist half's is the Release editor).
            probe = runnable[0] if runnable[0] != DIST_HALF else exports.EXPORTING_EDITOR_CONFIGURATION
            no_device = probe_rendering_editor(editor_executable(probe))
            if no_device is not None:
                console.print(f"{NO_DEVICE_TEXT}games: {no_device}")
        for project, audit in zip(staged, audits):
            assigned.append((first, audit))
            assigned += run_game_halves(project, halves, exported, missing, no_device, arguments, console)
        for project in unstaged:
            assigned.append((first, Step(f"games {project.name}", Status.PASSED,
                                         f"{paths.display_path(project.directory)} is not staged, so it is not part "
                                         f"of the commit: neither audited nor run (git add it to include it)",
                                         data={"suite": "games", "project": paths.display_path(project.directory)})))
    if arguments.junit:
        for config in configs:
            report = games.junit_path(config)
            selected = [step for owner, step in assigned if owner == config]
            write_junit(report, f"Games.{config}", selected)
            for step in selected:
                step.data["junit"] = paths.display_path(report)
    return [step for _, step in assigned]


def unreadable_report_failures(reports: list[coverage.FeatureReport | None]) -> list[str]:
    """The `report` rule's lines (coverage.merge_coverage) over the positional reports when some could not be read
    (None): a position whose report is missing, unreadable, names another mode or duplicates a mode fails for its
    mode."""
    failures: list[str] = []
    for index, mode in enumerate(coverage.MODES):
        count = sum(1 for report in reports if report is not None and report.mode == mode)
        report = reports[index] if index < len(reports) else None
        if report is None or report.mode != mode or count != 1:
            failures.append(f"merge: report: {mode}")
    return failures


def run_merge(arguments: argparse.Namespace, console: Console) -> int:
    """--merge-coverage: the cross-mode union merge of three reports (ADR 0022 decision 6). A report that does not exist
    or cannot be read is a mode without a report: it fails the `report` rule for its position's mode (exit 1, like every
    other merge failure); exit 2 stays argparse's usage error."""
    reports: list[coverage.FeatureReport | None] = []
    errors: list[str] = []
    for mode, path in zip(coverage.MODES, arguments.merge_coverage):
        try:
            reports.append(coverage.read_feature_report(Path(path)))
        except ValueError as error:
            console.print(f"Test.py: the {mode} report cannot be used: {error}")
            errors.append(str(error))
            reports.append(None)
    readable = [report for report in reports if report is not None]
    failures = unreadable_report_failures(reports) if errors else coverage.merge_coverage(readable)
    for failure in failures:
        console.print(failure)
    console.print(f"Coverage merge over {', '.join(report.mode for report in readable) or 'no readable report'}: "
                  f"{'passed' if not failures else f'{len(failures)} failure(s)'}")
    if arguments.json:
        emit_json({"success": not failures, "failures": failures, "errors": errors})
    return EXIT_SUCCESS if not failures else EXIT_FAILED


def run_suite(name: str, config: str, arguments: argparse.Namespace, console: Console) -> Iterator[Step]:
    """The steps of one suite in one configuration: the automation suite's Python run, the feature suite's editor run,
    or the Tests runs of a doctest suite (one per API cap for the gpu suite)."""
    if name == "automation":
        yield run_automation(config, arguments, console)
        return
    if name == "feature":
        yield run_feature(config, arguments, console)
        return
    for run in plan_runs(name, config, arguments):
        if run.suite == "unit" and getattr(arguments, "parallel", None) is not None:
            yield run_sharded_tests(run, arguments, console)
        else:
            yield run_tests(run, arguments, console)


def suite_configurations(suite: Suite, configs: list[str] | None) -> tuple[list[str], list[str]]:
    """The configurations `suite` runs in for --config `configs` (None: its §15.8 matrix), and the requested ones it
    does not take (its `allowed` configurations), in canonical order."""
    if configs is None:
        return list(suite.configurations), []
    return ([config for config in configs if config in suite.allowed],
            [config for config in configs if config not in suite.allowed])


def skipped_configuration_step(name: str, config: str) -> Step:
    """The step of a configuration that --config requested and the suite `name` does not take (--suite all only)."""
    return Step(f"{name} {config}", Status.SKIPPED,
                f"not run in {config}: the {name} suite takes {', '.join(SUITES[name].allowed)}",
                data={"suite": name, "config": config})


def parse_arguments(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run test suites in the configurations of the Architecture §15.8 matrix.",
        epilog="Exit codes: 0 every requested suite that exists passed, 1 a suite failed or none of the requested "
               "suites exists yet, 2 usage error, 3 a test executable or the MCP virtual environment is missing, or "
               "--no-wait found a machine lock held, 5 timeout (of a run, or of the wait for a machine lock).",
    )
    parser.add_argument("--suite", default="all",
                        help=f"comma-separated suites: {', '.join(SUITES)} or all (default: all)")
    parser.add_argument("--config", help="comma-separated configurations, overriding the matrix (Debug, Release; "
                                         "test executables do not exist in Dist; the export suite takes Release and "
                                         "Dist, the determinism and games suites any of the three); with --suite all, "
                                         "a suite skips the ones it does not take")
    parser.add_argument("--junit", action="store_true", help="write JUnit XML into bin/TestResults/")
    parser.add_argument("--require-gpu", action="store_true",
                        help="gpu, golden, feature, automation, export and games suites: a test case (or a Python test "
                             "that starts a rendering editor, the FeatureTest run or export, or a game's editor or "
                             "Dist half) without a usable Vulkan device fails instead of passing without running, and "
                             "so does a game's plain Dist export whose smoke test did not run; determinism suite: a "
                             "missing or stale exported report fails (exit code 3) instead of leaving that run out "
                             "(CI.py and PreCommit.py pass it unless --gpu-optional, §15.2)")
    parser.add_argument("--editor-report", type=paths.argument_path,
                        help="export suite: the Editor-mode FeatureTest report its coverage merge reads (default: "
                             f"{paths.display_path(DEFAULT_EDITOR_REPORT)}, which Test.py --suite feature --config "
                             "Release --junit writes)")
    parser.add_argument("--vulkan-api", choices=VULKAN_API_CAPS,
                        help="gpu suite: run under this API cap only (default: once under each, §8.1)")
    parser.add_argument("--update-golden", action="store_true",
                        help="golden suite: write each image as the golden candidate of this machine's device class "
                             "into Tests/Golden/<DeviceClass>/ instead of comparing; review the diff before committing")
    parser.add_argument("--filter", help="run only test cases matching this pattern (unit, gpu, golden: a doctest "
                                         "wildcard pattern on test case names; automation: comma-separated unittest "
                                         "-k patterns on test ids)")
    parser.add_argument("--allow-skips", action="store_true",
                        help="contract mode (Roadmap rule 3), for a contract checkpoint's targeted runs on a milestone "
                             "branch (ADR 0028 decision 11; PreCommit.py --contract and CI.py --contract pass it too, "
                             "but no gate run of the backlog program uses them): report test cases skipped outside the "
                             f"{CHILD_TARGET_SUITE} suite (unit, gpu, golden) and skipped Python tests (automation) "
                             "instead of failing the run")
    parser.add_argument("--timeout", type=float,
                        help=f"seconds per Tests, automation or FeatureTest run (a sharded unit run's listing and "
                             f"shards together, --parallel), per export of the export suite, and "
                             f"per editor call and exported run of the games suite, whose testing Dist export waits "
                             f"{EXPORT_FEATURE_TEST_RUN_SECONDS:.0f} s more for its own feature-test run and whose "
                             f"Dist exports of a game with Native/ {EXPORT_NATIVE_BUILD_SECONDS:.0f} s more for its "
                             f"native Runtime build (default: {SUITE_TIMEOUT_SECONDS:.0f}, and "
                             f"{DEBUG_AUTOMATION_TIMEOUT_SECONDS:.0f} for the Debug automation run, "
                             f"{RELEASE_AUTOMATION_TIMEOUT_SECONDS:.0f} for the Release automation run, "
                             f"{DEBUG_UNIT_TIMEOUT_SECONDS:.0f} for the Debug unit run, "
                             f"{DEBUG_GPU_TIMEOUT_SECONDS:.0f} for each Debug gpu run, one per API cap, and "
                             f"{GOLDEN_TIMEOUT_SECONDS:.0f} for each golden run)")
    parser.add_argument("--merge-coverage", nargs=3, type=paths.argument_path,
                        metavar=("EDITOR_JSON", "RELEASE_JSON", "DIST_JSON"),
                        help="run only the cross-mode coverage merge of three FeatureTest reports (§15.6) and print "
                             "one 'merge: <rule>: <subject>' line per failure")
    parser.add_argument("--build-root", type=paths.argument_path, default=paths.BIN_ROOT,
                        help="unit, gpu, golden and feature suites: the bin directory whose <OutputDir> holds the "
                             "executables (default: the repository's bin/; the AddressSanitizer workspace builds into "
                             "bin-int/Asan/bin)")
    parser.add_argument("--sanitizer", choices=tuple(SANITIZERS),
                        help="unit, gpu, golden and feature suites: give every process the suite starts the "
                             "sanitizer's environment (address: ASAN_OPTIONS and MSVC's runtime first on PATH); the "
                             "step names gain ' (ASan)' and the reports the suffix -Asan")
    parser.add_argument("--debug-heap", action="store_true",
                        help="unit, gpu and golden suites (Windows only): start each Tests process on the Windows "
                             "debug heap (Scripts/Lib/debugheap.py: under a debugger that detaches at the loader's "
                             "initial breakpoint, so every heap of the process, the graphics driver's included, checks "
                             "block tails, fills freed blocks and validates parameters, and its crash handler still "
                             "reports a crash); the step names gain ' (debug heap)' and the reports the suffix "
                             "-DebugHeap (the hardening stage's debug-heap GPU step)")
    parser.add_argument("--test-timeout-scale", type=float,
                        help="unit, gpu and golden suites: pass --test-timeout-scale=<s> (s >= 1) to the Tests binary, "
                             "which multiplies every per-test-case limit")
    parser.add_argument("--fuzz-scale", type=float,
                        help="unit suite: pass --fuzz-scale=<s> (0 < s <= 1) to the Tests binary, so each fuzz case "
                             "runs round(count * s) iterations (at least its minimum); default 0.1 for Debug, none "
                             "(every count) for Release")
    parser.add_argument("--exclude-test-suites", metavar="NAMES",
                        help="unit suite: comma-separated doctest test suites to leave out besides GPU and Golden (the "
                             "hardening stage's sanitized unit run leaves out Fuzz, which its fuzz step runs as a "
                             "superset)")
    parser.add_argument("--parallel", type=int, metavar="N",
                        help="unit suite: list the run's test cases once, then run them in contiguous shards of about "
                             f"{shards.SHARD_SECONDS:.0f} s of measured work each (at least N, one Tests process "
                             "each), N at a time, dearest first, sized from the per-case costs that passing "
                             f"sharded runs of the report kept in <git common dir>/{shards.COSTS_DIRECTORY_NAME}/"
                             f"<report stem>.xml ({shards.SHARD_CASES} cases a shard without them); each shard's "
                             "timeout follows its "
                             f"expected time (x {shards.SHARD_TIMEOUT_FACTOR:g}, at least "
                             f"{shards.SHARD_MINIMUM_TIMEOUT_SECONDS:.0f} s) within --timeout, which bounds the "
                             "listing and the shards together; the shards' reports merge into the run's, and a failure "
                             "names its shard (the hardening stage's sanitized unit run, and the gates' Debug unit "
                             "runs: CI.py's unit stage and PreCommit.py's unit step)")
    parser.add_argument("--json", action="store_true", help="print a machine-readable result on stdout")
    locks.add_wait_arguments(parser)
    arguments = parser.parse_args(argv)
    # automation_timeout and tests_timeout tell a given --timeout from the default, which the automation runs, the Debug
    # unit and gpu runs and the golden runs do not take.
    arguments.timeout_given = arguments.timeout is not None
    if not arguments.timeout_given:
        arguments.timeout = SUITE_TIMEOUT_SECONDS
    if arguments.merge_coverage:
        return arguments
    locks.check_wait_arguments(parser, arguments)
    arguments.build_root = arguments.build_root.resolve()
    try:
        arguments.suites = paths.parse_name_list(arguments.suite, tuple(SUITES), "suite")
        arguments.configs = paths.parse_configurations(arguments.config) if arguments.config else None
    except ValueError as error:
        parser.error(str(error))
    # With the default --suite all, a suite skips the requested configurations it does not take (main reports them);
    # a suite named explicitly must take every one.
    arguments.all_suites = [item.strip().lower() for item in arguments.suite.split(",") if item.strip()] == ["all"]
    for name in arguments.suites:
        suite = SUITES[name]
        _, refused = suite_configurations(suite, arguments.configs)
        if suite.available and refused and not arguments.all_suites:
            parser.error(f"the {name} suite does not run in {', '.join(refused)} (it takes {', '.join(suite.allowed)})")
    if arguments.editor_report is not None and "export" not in arguments.suites:
        parser.error("--editor-report needs the export suite (--suite export)")
    if arguments.timeout <= 0:
        parser.error("--timeout must be positive")
    if arguments.update_golden and "golden" not in arguments.suites:
        parser.error("--update-golden needs the golden suite (--suite golden)")
    sanitized_suites = ("unit", "gpu", "golden", "feature")
    custom_root = arguments.build_root != paths.BIN_ROOT.resolve()
    if (arguments.sanitizer or custom_root) and not set(arguments.suites) <= set(sanitized_suites):
        parser.error(f"--sanitizer and --build-root apply to the {', '.join(sanitized_suites)} suites only")
    if arguments.debug_heap and not set(arguments.suites) <= set(DEBUG_HEAP_SUITES):
        parser.error(f"--debug-heap applies to the {', '.join(DEBUG_HEAP_SUITES)} suites only")
    if arguments.debug_heap and not debugheap.is_available():
        parser.error("--debug-heap is Windows only: the Windows debug heap does not exist elsewhere")
    if arguments.test_timeout_scale is not None and not 1.0 <= arguments.test_timeout_scale < float("inf"):
        parser.error("--test-timeout-scale must be a finite number of at least 1")
    if arguments.fuzz_scale is not None and not 0.0 < arguments.fuzz_scale <= 1.0:
        parser.error("--fuzz-scale must be in (0, 1]")
    if arguments.exclude_test_suites is not None:
        names = [name.strip() for name in arguments.exclude_test_suites.split(",")]
        if not all(names):
            parser.error("--exclude-test-suites needs comma-separated doctest test suite names")
        if "unit" not in arguments.suites:
            parser.error("--exclude-test-suites applies to the unit suite only")
        arguments.exclude_test_suites = names
    if arguments.parallel is not None:
        if arguments.parallel < 1:
            parser.error("--parallel must be at least 1")
        if "unit" not in arguments.suites:
            parser.error("--parallel applies to the unit suite only")
        if arguments.debug_heap:
            parser.error("--parallel and --debug-heap do not combine: a sharded run starts its Tests processes without "
                         "the debugger that sets up the debug heap")
    return arguments


def main(argv: list[str] | None = None) -> int:
    configure_stdio()
    arguments = parse_arguments(sys.argv[1:] if argv is None else argv)
    paths.enter_repository_root()
    console = Console(arguments.json)
    if arguments.merge_coverage:
        return run_merge(arguments, console)
    try:
        paths.host()
    except paths.UnsupportedHostError as error:
        console.print(f"Test.py: error: {error}")
        return EXIT_USAGE

    try:
        hold = take_machine_locks(arguments, console)
    except locks.LockUnavailable as error:
        step = locks.unavailable_step(error)
        console.result(step)
        console.summary("Test summary", [step])
        if arguments.json:
            emit_json({"success": False, "steps": [step.to_json()]})
        return error.exit_code
    try:
        steps = run_suites(arguments, console)
    finally:
        if hold is not None:
            hold.release()

    ran = [step for step in steps if step.status != Status.NOT_AVAILABLE]
    exit_code = overall_exit_code(steps)
    if not ran:
        console.print("Test.py: none of the requested suites exists yet, so nothing was tested")
        exit_code = EXIT_FAILED
    console.summary("Test summary", steps)
    if arguments.json:
        emit_json({"success": exit_code == EXIT_SUCCESS, "steps": [step.to_json() for step in steps]})
    return exit_code


def uses_gpu(arguments: argparse.Namespace) -> bool:
    """Whether the run includes a GPU-using suite that exists (GPU_SUITES; --update-golden is a golden run)."""
    return any(name in GPU_SUITES and SUITES[name].available for name in arguments.suites)


def take_machine_locks(arguments: argparse.Namespace, console: Console) -> locks.Hold | None:
    """The machine-wide GPU lock for a run that uses the GPU, held to its end; any other run only waits until no gate
    runs. Raises locks.LockUnavailable."""
    if uses_gpu(arguments):
        return locks.acquire_gpu(locks.wait_seconds(arguments), console.print)
    locks.wait_for_gate(locks.wait_seconds(arguments), console.print)
    return None


def run_suites(arguments: argparse.Namespace, console: Console) -> list[Step]:
    """Every requested suite in its configurations, each step printed as it finishes."""
    steps: list[Step] = []
    for name in arguments.suites:
        suite = SUITES[name]
        if not suite.available:
            step = Step(name, Status.NOT_AVAILABLE, f"the {name} suite does not exist yet; planned for {suite.planned}",
                        data={"suite": name})
            steps.append(step)
            console.result(step)
            continue
        configs, refused = suite_configurations(suite, arguments.configs)
        for config in refused:  # only with --suite all; parse_arguments refuses them for a named suite
            step = skipped_configuration_step(name, config)
            steps.append(step)
            console.result(step)
        if not configs:
            continue
        if name == "determinism":
            # One step over every configuration, which compares their hashes.
            step = run_determinism(configs, arguments, console)
            steps.append(step)
            console.result(step)
            continue
        if name == "export":
            # One editor exports every configuration, and the merge needs both.
            for step in run_export(configs, arguments, console):
                steps.append(step)
                console.result(step)
            continue
        if name == "games":
            # The Dist half compares its hashes with every editor half of the run, and may share the Release editor.
            for step in run_games(configs, arguments, console):
                steps.append(step)
                console.result(step)
            continue
        for config in configs:
            for step in run_suite(name, config, arguments, console):
                steps.append(step)
                console.result(step)
    return steps


if __name__ == "__main__":
    sys.exit(main())
