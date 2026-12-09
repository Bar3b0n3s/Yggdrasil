"""Running the other developer scripts as steps (used by CI.py and PreCommit.py), the static checks both gates run, the
contract mode both gates share, and the shards of their Debug unit runs.

Each script runs in a child process with this interpreter, so it behaves exactly as when it is run by hand; its output
streams through. The scripts print "[FAILED] <step>: <detail>" for each failing step, and the last such line becomes
part of the step detail here.
"""

from __future__ import annotations

import os
import re
import sys
from collections.abc import Callable
from pathlib import Path

from . import hardening, paths
from .process import child_environment, format_command, run_streamed
from .report import EXIT_FAILED, EXIT_INIT_FAILED, EXIT_TIMEOUT, EXIT_USAGE, Console, Status, Step

_PROPAGATED_EXIT_CODES = (EXIT_FAILED, EXIT_USAGE, EXIT_INIT_FAILED, EXIT_TIMEOUT)


def run_script(name: str, script: str, arguments: list[str], console: Console, timeout: float,
               expected_exit: int = 0, expected_output: re.Pattern[str] | None = None,
               root: Path = paths.SCRIPTS_ROOT) -> Step:
    """Run <root>/<script> (Scripts/<script> by default) with `arguments`. The step passes when the script exits with
    `expected_exit` and, when `expected_output` is given, at least one output line matches it (so an expected failure
    fails for the expected reason)."""
    path = root / script
    shown = paths.display_path(path)
    if not path.is_file():
        return Step(name, Status.FAILED, f"{shown} does not exist (Architecture §2.3)", exit_code=EXIT_INIT_FAILED)
    console.heading(f"{name}: {format_command([Path(sys.executable).name, shown, *arguments])}")
    result = run_streamed([sys.executable, str(path), *arguments], cwd=paths.REPOSITORY_ROOT, env=child_environment(),
                          timeout=timeout, echo=console.stream, collect=expected_output)
    if result.timed_out:
        # The end of its output shows how far it got (Lint.py reports each step's duration as it finishes).
        return Step(name, Status.TIMEOUT, f"{shown} {result.describe_exit()}", result.duration,
                    data={"outputTail": result.tail(40)})
    if result.exit_code != expected_exit:
        # Propagate the script's §4.1 exit code; an unexpected result of an expected-failure run is a plain failure.
        code = result.exit_code if expected_exit == 0 and result.exit_code in _PROPAGATED_EXIT_CODES else EXIT_FAILED
        expectation = "" if expected_exit == 0 else f", expected exit code {expected_exit}"
        reported = [line for line in result.output.splitlines() if line.startswith(("[FAILED] ", "[TIMEOUT] "))]
        cause = f": {reported[-1]}" if reported else ""
        return Step(name, Status.FAILED, f"{shown} {result.describe_exit()}{expectation}{cause}",
                    result.duration, exit_code=code, data={"outputTail": result.tail(40)})
    if expected_output is not None and not result.collected:
        return Step(name, Status.FAILED, f"{shown} {result.describe_exit()} as expected, but no output line "
                                         f"matches /{expected_output.pattern}/", result.duration,
                    data={"outputTail": result.tail(40)})
    # An expected failure passes: say so, because its own output reports a failure.
    expectation = " as required" if expected_exit != 0 else ""
    detail = f"; {result.collected[0].strip()}" if result.collected else ""
    return Step(name, Status.PASSED, f"{shown} {result.describe_exit()}{expectation}{detail}", result.duration)


# --------------------------------------------------------------------------------------------------------------------
# Contract mode (Roadmap rule 3, Docs/Decisions/0004-contract-stub-gate.md), shared by PreCommit.py and CI.py. Contract
# mode is a contract checkpoint's targeted runs on a milestone branch (Lint.py --allow-contract-stubs, Test.py
# --allow-skips; Docs/Decisions/0028-backlog-program.md decision 11); PreCommit.py --contract and CI.py --contract stay
# available, but no gate run of the backlog program uses them.
# --------------------------------------------------------------------------------------------------------------------

CONTRACT_MODE_NOTE = ("contract mode: stubs and skipped tests allowed (Lint.py --allow-contract-stubs, Test.py "
                      "--allow-skips), as in a contract checkpoint's targeted runs (ADR 0028 decision 11); no gate run "
                      "of the backlog program uses it")
STRICT_MODE_NOTE = ("strict mode: no contract stubs (ENGINE_CONTRACT_STUB) and no skipped test cases outside the "
                    "child-process targets (Test::ChildTargetSuite)")
CONTRACT_FLAG_HELP = ("contract mode (Roadmap rule 3): allow ENGINE_CONTRACT_STUB stubs and doctest::skip test cases "
                      "(Lint.py --allow-contract-stubs, Test.py --allow-skips). A contract checkpoint runs those two "
                      "directly in its targeted runs (ADR 0028 decision 11); this option stays available, but no gate "
                      "run of the backlog program uses it. Without it the gate is strict")


def mode_note(contract: bool) -> str:
    """The line PreCommit.py and CI.py print at the start and in the summary of a run."""
    return CONTRACT_MODE_NOTE if contract else STRICT_MODE_NOTE


def lint_mode_arguments(contract: bool) -> list[str]:
    """Lint.py arguments for the static checks of PreCommit.py and CI.py (its self-test always runs strict)."""
    return ["--allow-contract-stubs"] if contract else []


def test_mode_arguments(contract: bool) -> list[str]:
    """Test.py arguments for the unit runs of PreCommit.py and CI.py."""
    return ["--allow-skips"] if contract else []


# --------------------------------------------------------------------------------------------------------------------
# The gates' unit runs (CI.py's unit stage, PreCommit.py's unit step; Docs/Decisions/0085-phase-12-setup.md decision 1,
# item 2), shared so the two gates shard alike.
# --------------------------------------------------------------------------------------------------------------------

# The configurations whose unit run the gates shard (Test.py --parallel, Lib/shards.py): Debug, whose one Tests process
# took 3,257 s at phase 11's gate. The Release run stays one process: it took 352 s there.
SHARDED_UNIT_CONFIGS = ("Debug",)
# The memory counted for each Tests process of a gate's sharded Debug unit run, as Lib/hardening.py's
# UNIT_PEAK_PROCESS_BYTES is for the sanitized run's: the largest peak a plain Debug shard process reached, with a
# margin for the children its cases start (editors, exported Runtimes and Tests children). ADR 0085's p12s-gate record
# has the measurement.
DEBUG_UNIT_PEAK_PROCESS_BYTES = 1 << 30


def gate_unit_processes(logical_cpus: int, available_bytes: int | None) -> int:
    """How many Tests processes a gate's sharded Debug unit run runs at a time on a machine of `logical_cpus` logical
    CPUs with `available_bytes` of available physical memory: hardening.unit_process_count at
    DEBUG_UNIT_PEAK_PROCESS_BYTES a process, the rule the hardening stage's sanitized run follows (at most one per two
    logical CPUs and hardening.UNIT_MAX_PROCESSES, as many as the available memory holds, at least 1); 1 when the
    available memory is unknown (None)."""
    if available_bytes is None or available_bytes < 1:
        return 1
    return hardening.unit_process_count(max(1, logical_cpus), available_bytes, DEBUG_UNIT_PEAK_PROCESS_BYTES)


def unit_run_arguments(config: str, report: Callable[[str], None]) -> list[str]:
    """The Test.py arguments that shard a gate's unit run of `config`: ["--parallel", "<n>"] for a configuration of
    SHARDED_UNIT_CONFIGS, n being gate_unit_processes of this machine's logical CPUs and available memory read as the
    run starts; none for the others. `report` receives a line naming n and what set it. Test.py's own bound of the run
    is unchanged (DEBUG_UNIT_TIMEOUT_SECONDS), shared by the listing and the shards."""
    if config not in SHARDED_UNIT_CONFIGS:
        return []
    logical_cpus = os.cpu_count() or 1
    try:
        available: int | None = hardening.available_memory_bytes()
    except OSError as error:
        available = None
        memory = f"the available memory could not be read ({error})"
    else:
        memory = f"{available >> 20} MB available"
    count = gate_unit_processes(logical_cpus, available)
    report(f"unit {config}: {count} Tests process(es) at a time ({logical_cpus} logical CPUs, {memory}, "
           f"{DEBUG_UNIT_PEAK_PROCESS_BYTES >> 20} MB counted per process)")
    return ["--parallel", str(count)]


# --------------------------------------------------------------------------------------------------------------------
# The static checks (the lint stage of CI.py and of PreCommit.py)
# --------------------------------------------------------------------------------------------------------------------

BUILD_FIXTURES_ROOT = paths.REPOSITORY_ROOT / "Tests" / "Data" / "BuildConfig"
# Every fixture workspace under Tests/Data/BuildConfig/, with the finding that proves CheckBuildConfig.py detects its
# defect (Roadmap M0 acceptance). A fixture directory without an entry here fails the static checks.
BUILD_FIXTURE_FINDINGS = {
    "HostTools32Bit": re.compile(r"Tests requires x64 host tools; PreferredToolArchitecture is x86"),
    "MismatchedJoltDefine": re.compile(r"Tests includes JoltPhysics headers but lacks JPH_PROFILE_ENABLED"),
    "MissingDeterministicDefine": re.compile(r"includes Jolt headers but does not define "
                                             r"JPH_CROSS_PLATFORM_DETERMINISTIC"),
    "FastMathJolt": re.compile(r"JoltPhysics uses a non-precise floating-point model"),
    "FastMathMikkTSpace": re.compile(r"MikkTSpace uses a non-precise floating-point model"),
    "FastMathHarfBuzz": re.compile(r"HarfBuzz uses a non-precise floating-point model"),
    "FastMathSheenBidi": re.compile(r"SheenBidi uses a non-precise floating-point model"),
    "FastMathCMPCore": re.compile(r"CMP_Core uses a non-precise floating-point model"),
    "FastMathTinyExr": re.compile(r"tinyexr uses a non-precise floating-point model"),
    "FastMathRecast": re.compile(r"Recast uses a non-precise floating-point model"),
    "FastMathDetour": re.compile(r"Detour uses a non-precise floating-point model"),
    "FastMathMeshOptimizer": re.compile(r"meshoptimizer uses a non-precise floating-point model"),
    "FastMathLibunibreak": re.compile(r"libunibreak uses a non-precise floating-point model"),
    "LuauContraction": re.compile(r"\[linux\] .*Luau uses a non-precise floating-point model: -ffp-contract=off is "
                                  r"missing"),
    "UndefinedJoltDefine": re.compile(r"Tests includes JoltPhysics headers but lacks JPH_PROFILE_ENABLED"),
    "JoltDefineInBuildOptions": re.compile(r"Engine includes JoltPhysics headers but defines JPH_DOUBLE_PRECISION"),
    "LuauVectorSize": re.compile(r"Engine includes Luau headers but defines LUA_VECTOR_SIZE=4"),
    "ImGuiDrawIndex": re.compile(r"Engine includes ImGui headers but defines ImDrawIdx=unsigned int"),
    "ConsumerInstructionSet": re.compile(r"Tests is compiled for a different instruction set .* than JoltPhysics"),
    "FastMathComponents": re.compile(r"JoltPhysics uses a non-precise floating-point model: fast-math components are "
                                     r"in effect \(.*finite math only"),
    "FastTranscendentals": re.compile(r"\[windows\] .*Engine uses a non-precise floating-point model: "
                                      r"/Qfast_transcendentals"),
    "ClangOnlyContraction": re.compile(r"\[linux-clang\] .*JoltPhysics uses a non-precise floating-point model: "
                                       r"-ffp-contract is 'fast'"),
    # One project left out of the AddressSanitizer workspace (removesanitize): instrumented and uninstrumented C++
    # would be linked together (Docs/Decisions/0024-m15-contract.md decision 12).
    "PartialAddressSanitizer": re.compile(r"\[windows-asan\] Release: Engine is not built with AddressSanitizer"),
}

# Lint.py takes 1.5 minutes on a 24-thread workstation but about 53 minutes on the 4-vCPU Linux runners, where
# clang-tidy and clang-query parse every translation unit against libstdc++ (CI run 37593307176). Under GitHub Actions
# it reports each step's duration as a notice annotation. Each of its tool processes has its own 10-minute timeout,
# which catches a hang.
STATIC_CHECK_TIMEOUTS = {"checkbuildconfig": 1800.0, "lint": 5400.0, "format": 1800.0, "fixtures": 600.0,
                         "resources": 600.0, "runtimemap": 600.0, "provenance": 600.0, "detmath": 600.0}

# The committed fixture generators (AGENTS.md "Tests": generated fixtures come from committed generators); each one's
# --check compares a fresh generation with the committed files and writes nothing.
FIXTURE_GENERATORS_ROOT = paths.REPOSITORY_ROOT / "Tests" / "Data" / "Generate"
# The generator of the committed DetMath oracle Tests/Source/Engine/Core/DetMathReferenceData.h
# (Docs/Decisions/0007-detmath-reference-oracle.md). Its --check runs the generator's self-test first and fails on it,
# so one step covers both; it takes about 2 s.
DETMATH_REFERENCE_SCRIPT = "GenerateDetMathReference.py"


def run_static_checks(console: Console, finished: Callable[[Step], Step], contract: bool = False) -> list[Step]:
    """The static checks of §15.8 (T0 of §15.1), shared by CI.py's lint stage and PreCommit.py so the two gates cannot
    drift apart, in this order: CheckBuildConfig.py on the workspace and on every fixture workspace (each must fail
    with its own defect), Lint.py, Lint.py --self-test, CheckRuntimeMap.py --self-test (every seeded map fixture under
    Tests/Data/MapFiles/ gives exactly its expected findings, Docs/Decisions/0024-m15-contract.md decision 11),
    AuditProvenance.py --self-test (every seeded provenance fixture under Tests/Data/Provenance/ gives exactly its
    expected findings and warnings, and every finding code has a case; Docs/Decisions/0026-m16-contract.md decision 9:
    the demos themselves are audited once per gate, in index mode, by the games suite), Format.py --check, every
    fixture generator under Tests/Data/Generate/ with --check (the committed fixtures are
    byte-identical to a fresh generation), GenerateDetMathReference.py --check (the committed DetMath oracle is
    byte-identical to a fresh generation, after the generator's self-test; Architecture §1.3 principle 2),
    FetchAssets.py defaults --check (the committed engine resources match their pins, offline) and FetchAssets.py
    fixture --check (the pinned format fixtures under Tests/Data/Assets match their pins, offline). Each runs even after
    an earlier one failed, so one run reports every problem.
    `finished` receives every step as soon as it is known (to print it) and returns it.
    `contract` selects contract mode: Lint.py allows contract stubs and skipped tests (its self-test stays strict)."""

    def script(name: str, script_name: str, arguments: list[str], timeout: float, expected_exit: int = 0,
               expected_output: re.Pattern[str] | None = None, root: Path = paths.SCRIPTS_ROOT) -> Step:
        return finished(run_script(name, script_name, arguments, console, timeout, expected_exit, expected_output,
                                   root))

    steps = [script("checkbuildconfig workspace", "CheckBuildConfig.py", [], STATIC_CHECK_TIMEOUTS["checkbuildconfig"])]
    steps += build_fixture_checks(script, finished)
    steps.append(script("lint", "Lint.py", lint_mode_arguments(contract), STATIC_CHECK_TIMEOUTS["lint"]))
    steps.append(script("lint self-test", "Lint.py", ["--self-test"], STATIC_CHECK_TIMEOUTS["lint"]))
    steps.append(script("runtime map self-test", "CheckRuntimeMap.py", ["--self-test"],
                        STATIC_CHECK_TIMEOUTS["runtimemap"]))
    steps.append(script("provenance audit self-test", "AuditProvenance.py", ["--self-test"],
                        STATIC_CHECK_TIMEOUTS["provenance"]))
    steps.append(script("format", "Format.py", ["--check"], STATIC_CHECK_TIMEOUTS["format"]))
    for generator in sorted(FIXTURE_GENERATORS_ROOT.glob("*.py")):
        steps.append(script(f"fixtures {generator.stem}", generator.name, ["--check"],
                            STATIC_CHECK_TIMEOUTS["fixtures"], root=FIXTURE_GENERATORS_ROOT))
    steps.append(script("detmath reference", DETMATH_REFERENCE_SCRIPT, ["--check"], STATIC_CHECK_TIMEOUTS["detmath"]))
    steps.append(script("resources", "FetchAssets.py", ["defaults", "--check"], STATIC_CHECK_TIMEOUTS["resources"]))
    steps.append(script("test fixtures", "FetchAssets.py", ["fixture", "--check"], STATIC_CHECK_TIMEOUTS["resources"]))
    return steps


def build_fixture_checks(script: Callable[..., Step], finished: Callable[[Step], Step]) -> list[Step]:
    """Each fixture is the real workspace with one defect: CheckBuildConfig.py must exit 1 and report that defect."""
    present = sorted(path.parent.name for path in BUILD_FIXTURES_ROOT.glob("*/premake5.lua"))
    missing = sorted(set(BUILD_FIXTURE_FINDINGS) - set(present))
    unknown = sorted(set(present) - set(BUILD_FIXTURE_FINDINGS))
    problems = []
    if missing:
        problems.append(f"missing fixture workspace(s): {', '.join(missing)}")
    if unknown:
        problems.append(f"fixture workspace(s) without an expected finding in Scripts/Lib/scripts.py: "
                        f"{', '.join(unknown)}")
    if problems:
        return [finished(Step("checkbuildconfig fixtures", Status.FAILED,
                              f"{paths.display_path(BUILD_FIXTURES_ROOT)}: {'; '.join(problems)}"))]
    return [script(f"checkbuildconfig fixture {name}", "CheckBuildConfig.py",
                   ["--workspace", str(BUILD_FIXTURES_ROOT / name)], STATIC_CHECK_TIMEOUTS["checkbuildconfig"],
                   expected_exit=EXIT_FAILED, expected_output=BUILD_FIXTURE_FINDINGS[name])
            for name in present]
