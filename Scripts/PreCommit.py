#!/usr/bin/env python3
"""The commit gate (Docs/Architecture.md §15.9): regenerate, the static checks, Debug build, unit, GPU, golden, feature,
automation and games suites.

Steps, in order:
  generate  Scripts/Generate.py, so the build sees the current premake scripts
  static    the static checks of CI.py's lint stage, shared through Scripts/Lib/scripts.py so the two gates cannot
            drift apart (§15.1 T0, §15.8 "lint"):
              checkbuildconfig  Scripts/CheckBuildConfig.py on the workspace (ABI defines,
                                JPH_CROSS_PLATFORM_DETERMINISTIC, the Jolt instruction set, the precise floating-point
                                model, the Dist solution) and on every fixture workspace under Tests/Data/BuildConfig/,
                                each of which must fail
              lint              Scripts/Lint.py, and Lint.py --self-test
              runtime map       Scripts/CheckRuntimeMap.py --self-test (every seeded map under Tests/Data/MapFiles/
                                gives exactly its expected findings; the real Dist map is checked by CI.py, because
                                PreCommit builds no Dist)
              provenance        Scripts/AuditProvenance.py --self-test (every seeded case under
                                Tests/Data/Provenance/ gives exactly the findings and warnings of its Expected.json,
                                and every finding code has a case; ADR 0026 decision 9)
              format            Scripts/Format.py --check
              fixtures          every fixture generator under Tests/Data/Generate/ with --check (the committed
                                fixtures are byte-identical to a fresh generation)
              detmath reference Scripts/GenerateDetMathReference.py --check (its self-test, then the committed
                                DetMath oracle Tests/Source/Engine/Core/DetMathReferenceData.h is byte-identical to a
                                fresh generation)
              resources         Scripts/FetchAssets.py defaults --check (the committed engine resources match their
                                SHA-256 pins, offline)
              test fixtures     Scripts/FetchAssets.py fixture --check (the pinned third-party test fixtures match
                                their SHA-256 pins and the Tests/Data/LICENSES.md table, offline)
  build     Scripts/Build.py --config Debug (skipped when generate failed)
  unit      Scripts/Test.py --suite unit --config Debug --parallel N (skipped when the build failed): T0 + T1 in shards,
            N Tests processes at a time, one per two logical CPUs and as many as the available memory holds at the
            plain Debug Tests process's measured peak, as CI.py's unit stage runs it (Lib/scripts.py
            unit_run_arguments; Docs/Decisions/0085-phase-12-setup.md decision 1, item 2)
  tests     Scripts/Test.py --suite gpu,golden,feature,automation,games --config Debug --require-gpu (skipped when the
            build failed; run whatever the unit step did): T2 on this machine's GPU (§15.1: the GPU tests and golden
            images gate every commit), with validation and synchronization validation, under both API caps; the golden
            images run in Debug, which must match the Release goldens exactly (§15.8). The feature suite runs
            FeatureTest in the Debug editor (Editor --headless --project Projects/FeatureTest --run-tests --strict, so
            an unknown field or component in the committed project is an error, §6) and fails on any failed case, on
            a per-mode coverage gate that is not evaluated and green, on a skipped case row and on any change to
            Projects/FeatureTest outside Library/ (Docs/Decisions/0022-m14-contract.md decision 7). The automation suite
            (Tests/Automation and Tools/MCP/tests against the Debug editor, with the method coverage gate) runs in the
            MCP bridge's virtual environment, which Scripts/Setup.py creates; without it the step fails with exit code
            3. The games suite (§15.1 T5; Docs/Decisions/0026-m16-contract.md decision 8) audits the provenance of
            every staged demo game and runs its Debug editor half (script.check, project.validate, the canonical
            re-save dry run and test.run with every replay at its committed FinalStateHash, checkpoints compared, in a
            strict editor on the staged files, at least one committed replay with input events, and the input check:
            every replay with input events must fail input.replay {verify, strictHash, withoutInput}, §13.6), so an
            engine change that alters a demo's canonical form or replay hashes fails the commit that makes it (§13.12);
            its exported Dist half is CI.py's, because PreCommit builds no Dist, and without a game it passes with a
            note. A suite that does not exist yet is reported as not available by Test.py and does not fail the gate.
            --gpu-optional, for a machine without a usable Vulkan device, drops --require-gpu: the GPU test cases, the
            FeatureTest run, the automation tests that render and the games' editor halves then pass without running,
            naming the reason, as a warning
The static checks run even after an earlier failure, so one run reports every problem. A missing script fails its
step.

PreCommit is the gate of a commit straight to main outside a milestone (ADR 0023); checkpoint commits on a milestone
branch run only the tests and suites their change touches, and a milestone end runs CI.py instead
(Docs/Decisions/0028-backlog-program.md decisions 11 and 12).

Modes (Roadmap rule 3, Docs/Decisions/0004-contract-stub-gate.md). By default the gate is strict: Lint.py rejects
ENGINE_CONTRACT_STUB outside its definition and doctest::skip outside the child-process targets, and Test.py fails on a
skipped test case outside the ChildTargets suite. Contract mode is a contract checkpoint's targeted runs on a milestone
branch, Lint.py --allow-contract-stubs and Test.py --allow-skips (ADR 0028 decision 11). --contract passes those two
options to Lint.py and Test.py (CI.py --contract does the same); both stay available, but no gate run of the backlog
program uses them. The run prints which mode it is in at the start and in the summary.

It works from any directory (Docs/Architecture.md §2.3): once it has parsed its arguments, main() makes the repository
root of its own checkout the working directory.

Exit codes: 0 every step passed, otherwise the code of the first failing step (1 failed, 2 usage error, 3 a required
tool or file is missing, 5 timeout).
"""

from __future__ import annotations

import platform
import sys

if sys.version_info < (3, 10):
    sys.exit(f"PreCommit.py requires Python 3.10 or newer (this is Python {platform.python_version()})")

import argparse

from Lib import paths
from Lib.report import (
    EXIT_FAILED,
    EXIT_SUCCESS,
    Console,
    Status,
    Step,
    configure_stdio,
    emit_json,
    overall_exit_code,
)
from Lib.scripts import (
    CONTRACT_FLAG_HELP,
    mode_note,
    run_script,
    run_static_checks,
    test_mode_arguments,
    unit_run_arguments,
)

# Hang bounds only. The Debug tests step ran the unit, gpu (both API caps), golden, feature, automation and games
# suites, about 3,600 s on an unloaded machine at phase 3's setup gate (ADR 0039: the automation suite alone took
# 1,562 s), when, beside four other agents' builds, it took 8,098 s. Its Debug gpu (each API cap) and automation runs
# are bounded by 5,400 s and 7,200 s (Test.py); at phase 10's gate the gpu suite took about 5,000 s for its two caps,
# which phase 11's cases project to about 6,600 s (ADR 0039 decision 5, amended 2026-12-08), so the bound leaves under
# twice the step's unloaded time. Since phase 12's setup the unit suite is a step of its own, sharded as CI.py's unit
# stage runs it (Docs/Decisions/0085-phase-12-setup.md decision 1, item 2), bounded as that stage is: above Test.py's
# 5,400 s bound of the Debug unit run (its listing and shards together) by 300 s for Test.py's setup and report.
TIMEOUTS = {"generate": 600.0, "build": 7200.0, "references": 180.0, "unit": 5700.0, "tests": 21600.0}


def run_step(name: str, script: str, arguments: list[str], console: Console) -> Step:
    result = run_script(name, script, arguments, console, TIMEOUTS[name])
    console.result(result)
    return result


def skipped(name: str, reason: str, console: Console) -> Step:
    step = Step(name, Status.NOT_RUN, reason)
    console.result(step)
    return step


def main(argv: list[str] | None = None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(
        description="Commit gate: generate, the static checks (CheckBuildConfig, Lint, Lint self-test, runtime map "
        "self-test, provenance audit self-test, format check, fixture generators, DetMath reference check, pinned "
        "resources and fixtures), Debug build, unit, gpu, golden, feature, automation and games suites (§15.9).",
        epilog="Exit codes: 0 every step passed, else the first failing step's code (1 failed, 2 usage, 3 missing "
               "tool or file, 5 timeout).",
    )
    parser.add_argument("--contract", action="store_true", help=CONTRACT_FLAG_HELP)
    parser.add_argument("--gpu-optional", action="store_true",
                        help="gpu, golden, feature, automation and games suites without --require-gpu, for a machine "
                             "without a usable Vulkan device: their GPU test cases, the FeatureTest run, the "
                             "automation tests that start a rendering editor and the games' editor halves pass without "
                             "running, naming the reason (a warning)")
    parser.add_argument("--json", action="store_true", help="print a machine-readable result on stdout")
    arguments = parser.parse_args(sys.argv[1:] if argv is None else argv)
    paths.enter_repository_root()
    console = Console(arguments.json)
    gpu_note = "GPU optional (--gpu-optional)" if arguments.gpu_optional else "GPU required"
    console.heading(f"PreCommit, {mode_note(arguments.contract)}, {gpu_note}")

    def finished(step: Step) -> Step:
        console.result(step)
        return step

    generate = run_step("generate", "Generate.py", [], console)
    steps = [generate, *run_static_checks(console, finished, arguments.contract)]
    if generate.failed:
        steps.append(skipped("build", "generate failed", console))
    else:
        steps.append(run_step("build", "Build.py", ["--config", "Debug"], console))
    if steps[-1].status != Status.PASSED:
        steps.append(skipped("unit", "the Debug build did not pass", console))
        steps.append(skipped("tests", "the Debug build did not pass", console))
    else:
        steps.append(run_step("references", "GenerateDocs.py", ["--check", "--config", "Debug"], console))
        mode = test_mode_arguments(arguments.contract)
        # The unit suite sharded as CI.py's unit stage runs it; the device suites after it either way, so one run
        # reports every problem.
        steps.append(run_step("unit", "Test.py", ["--suite", "unit", "--config", "Debug",
                                                  *unit_run_arguments("Debug", console.print), *mode], console))
        device = [] if arguments.gpu_optional else ["--require-gpu"]
        steps.append(run_step("tests", "Test.py", ["--suite", "gpu,golden,feature,automation,games", "--config",
                                                   "Debug", *device, *mode], console))

    exit_code = overall_exit_code(steps)
    if exit_code == EXIT_SUCCESS and any(step.status == Status.NOT_RUN for step in steps):
        exit_code = EXIT_FAILED
    console.summary("PreCommit summary", steps)
    console.print(f"  {mode_note(arguments.contract)}; {gpu_note}")
    console.print(f"\nPreCommit {'passed' if exit_code == EXIT_SUCCESS else 'FAILED'} (exit code {exit_code})")
    if arguments.json:
        emit_json({"success": exit_code == EXIT_SUCCESS, "exitCode": exit_code, "contract": arguments.contract,
                   "gpuOptional": arguments.gpu_optional, "steps": [step.to_json() for step in steps]})
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
