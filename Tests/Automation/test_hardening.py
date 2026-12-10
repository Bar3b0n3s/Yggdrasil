"""The hardening stage's pure parts (Docs/Architecture.md §15.1 T6; Docs/Decisions/0024-m15-contract.md decisions 12 to
15, stream C): the AddressSanitizer options and runtime, the fuzz target list and the evaluation of the fuzz shards' log
lines, the soak scenes and the < 1 % growth rule, and the process memory query the soak and the perf capture share; and
the scripts around them: Hardening.py's step order and fail-fast summary, Test.py's sanitized runs, the debug-heap GPU
step with Test.py --debug-heap and Lib/debugheap.py (Docs/Decisions/0029-m18-contract.md), the steps' bounds and CI.py's
bound on the whole run (Docs/Decisions/0085-phase-12-setup.md decision 1, item 4), Generate.py's --sanitize and
CheckBuildConfig.py's AddressSanitizer rules. These tests need no editor build.
"""

from __future__ import annotations

import argparse
import contextlib
import dataclasses
import functools
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
import xml.etree.ElementTree as ElementTree
from collections.abc import Callable
from pathlib import Path
from typing import Any
from unittest import mock

from harness import REPOSITORY_ROOT, engine_client

sys.path.insert(0, str(REPOSITORY_ROOT / "Scripts"))

import CheckBuildConfig as check_build_config  # noqa: E402  (Scripts/ is on sys.path above)
import CI as ci_script  # noqa: E402
import Generate as generate_script  # noqa: E402
import Hardening as hardening_script  # noqa: E402
import Test as test_script  # noqa: E402
from Lib import debugheap, hardening, process  # noqa: E402
from Lib.report import Status, Step, write_junit  # noqa: E402


RECORDED_SOAKS = REPOSITORY_ROOT / "Tests" / "Data" / "Hardening"
# The fuzz step's JUnit report of M17's milestone gate (Tests/Data/LICENSES.md).
RECORDED_FUZZ = RECORDED_SOAKS / "FuzzM17.xml"


def write_fuzz_report(path: Path, seconds: dict[hardening.FuzzTarget, float],
                      failed: tuple[hardening.FuzzTarget, ...] = (),
                      shards: tuple[Status, ...] = (Status.PASSED, Status.PASSED)) -> None:
    """A fuzz step's JUnit report as Hardening.py's step_fuzz writes it: one test case per target, passed with its
    `seconds` summed over the shards, or failed, then one per shard with the given status."""
    steps = [Step(hardening.fuzz_target_case_name(target), Status.PASSED,
                  hardening.fuzz_target_detail(target.iterations, value / target.iterations), value)
             for target, value in seconds.items()]
    steps += [Step(hardening.fuzz_target_case_name(target), Status.FAILED,
                   f"fuzz: {target.reader}: did not run") for target in failed]
    steps += [Step(f"shard {index}/{len(shards)}", status, "peak private memory 900 MB")
              for index, status in enumerate(shards)]
    write_junit(path, "Fuzz.Release.Asan", steps)


def recorded_fuzz_targets() -> list[hardening.FuzzTarget]:
    """The 35 targets RECORDED_FUZZ measured, at 1,000,000 iterations, from its "<Reader> (<Case>)" test case names, so
    the tests that read it do not depend on Targets.json, which the program's milestones extend."""
    root = ElementTree.parse(RECORDED_FUZZ).getroot()
    names = [case.get("name", "") for case in root.iter("testcase") if not case.get("name", "").startswith("shard ")]
    return [hardening.FuzzTarget(name.split(" (", 1)[0], name.split(" (", 1)[1][:-1],
                                 hardening.FUZZ_HARDENING_ITERATIONS) for name in names]


def reference_targets(count: int) -> list[hardening.FuzzTarget]:
    """`count` targets at 1,000,000 iterations that no report measures."""
    return [hardening.FuzzTarget(f"Reader{index:02}", f"Reader{index:02}: fuzz", hardening.FUZZ_HARDENING_ITERATIONS)
            for index in range(count)]


def recorded_soak(name: str) -> dict[str, list[hardening.SoakSample]]:
    """{subject: samples} of a recorded Soak.json subset under Tests/Data/Hardening/ (Tests/Data/LICENSES.md)."""
    document = json.loads((RECORDED_SOAKS / name).read_text(encoding="utf-8"))
    return {subject["Subject"]: [hardening.SoakSample(**sample) for sample in subject["Samples"]]
            for subject in document["Subjects"]}


def report_line(case: str, begin: int, end: int, total: int) -> str:
    return (f"[info] Fuzz '{case}': iterations {begin}..{end} of {total} (seed 0x00000000000009a4): 1 accepted, "
            f"2 rejected")


def sample(tick: int, private_bytes: int, entities: int = 10, script_heap: int = 1000,
           allocations: int = 100, heap: int | None = None) -> hardening.SoakSample:
    """An editor soak sample after `tick` ticks; `heap` is stats.get's processHeapCommittedBytes (None: unavailable)."""
    return hardening.SoakSample(tick / hardening.SOAK_FRAMES, private_bytes, private_bytes, entities, 5, 0, script_heap,
                                allocations, heap)


def scripted_clock(*readings: float) -> Callable[[], float]:
    """A clock that returns `readings` in turn, then the last one for ever: a step's start and end, whatever the time
    the step really takes."""
    remaining = list(readings)

    def read() -> float:
        return remaining.pop(0) if len(remaining) > 1 else remaining[0]

    return read


def dense_soak(heap: Callable[[int], int]) -> list[hardening.SoakSample]:
    """The samples of an editor soak of SOAK_FRAMES ticks whose script heap after tick t is heap(t): one every
    SOAK_SAMPLE_INTERVAL ticks, each holding the heap read after every SOAK_HEAP_SAMPLE_TICKS step since the previous
    one (its script_heap_steps), as soak_editor_scene builds them."""
    samples = []
    for tick in range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL):
        steps = range(tick - hardening.SOAK_SAMPLE_INTERVAL + hardening.SOAK_HEAP_SAMPLE_TICKS, tick,
                      hardening.SOAK_HEAP_SAMPLE_TICKS) if tick else range(0)
        samples.append(dataclasses.replace(sample(tick, 100_000_000, script_heap=heap(tick)),
                                           script_heap_steps=tuple((step / hardening.SOAK_FRAMES, heap(step))
                                                                   for step in steps)))
    return samples


class AsanTests(unittest.TestCase):
    """Hermetic: the runtime lookup is patched to a temporary directory holding placeholder ASAN_RUNTIME_FILES, so these
    tests need neither Windows nor Visual Studio's optional "C++ AddressSanitizer" component, which only the hardening
    stage needs (Setup.py merely warns when it is missing)."""

    def setUp(self) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="Asan-")).resolve()
        self.addCleanup(shutil.rmtree, self.directory, ignore_errors=True)
        self.runtime = self.directory / "Hostx64" / "x64"
        self.runtime.mkdir(parents=True)
        for name in hardening.ASAN_RUNTIME_FILES:
            (self.runtime / name).write_bytes(f"placeholder {name}".encode("utf-8"))
        patcher = mock.patch.object(hardening, "asan_runtime_directory", return_value=self.runtime)
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_asan_options_name_the_required_settings(self) -> None:
        options = dict(item.split("=", 1) for item in hardening.asan_options().split(":"))
        self.assertEqual(options["halt_on_error"], "1")
        self.assertEqual(options["allocator_may_return_null"], "0")
        self.assertIn("quarantine_size_mb", options)

    def test_the_environment_puts_the_runtime_first_on_path(self) -> None:
        key = "Path" if os.name == "nt" else "PATH"
        existing = os.pathsep.join([str(self.directory / "First"), str(self.directory / "Second")])
        environment = hardening.asan_environment({key: existing, "OTHER": "kept"})
        self.assertEqual(environment["ASAN_OPTIONS"], hardening.asan_options())
        self.assertEqual(environment["OTHER"], "kept")
        self.assertEqual(environment[key].split(os.pathsep),
                         [str(self.runtime), str(self.directory / "First"), str(self.directory / "Second")])

    def test_the_runtime_is_staged_next_to_the_sanitized_executables_only(self) -> None:
        workspace = self.directory / "Workspace"
        output = workspace / "bin" / test_script.paths.output_directory_name("Release")
        for project in hardening.ASAN_RUNTIME_PROJECTS:
            (output / project).mkdir(parents=True)
        (output / "Runtime" / "Redist").mkdir()
        copied = hardening.stage_asan_runtime(workspace, "Release")
        self.assertEqual(sorted((path.parent.name, path.name) for path in copied),
                         sorted((project, name) for project in hardening.ASAN_RUNTIME_PROJECTS
                                for name in hardening.ASAN_RUNTIME_FILES))
        self.assertEqual(list((output / "Runtime" / "Redist").iterdir()), [])
        # An unchanged copy is kept.
        self.assertEqual(hardening.stage_asan_runtime(workspace, "Release"), [])


class FuzzTests(unittest.TestCase):
    def test_the_committed_targets_read(self) -> None:
        targets = hardening.read_fuzz_targets()
        readers = [target.reader for target in targets]
        self.assertEqual(readers, sorted(readers))
        self.assertEqual(len(set(readers)), len(readers))
        self.assertTrue(all(target.iterations == hardening.FUZZ_HARDENING_ITERATIONS for target in targets))
        self.assertFalse(any("'" in target.case for target in targets))

    def test_a_target_below_the_hardening_count_is_refused(self) -> None:
        with tempfile.TemporaryDirectory(prefix="FuzzTargets-") as directory:
            path = Path(directory) / "Targets.json"
            path.write_text(json.dumps({"Format": "FuzzTargets", "Version": 1, "Targets": [
                {"Reader": "PakReader", "Case": "PakReader: fuzz", "Iterations": 1000}]}), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "Iterations"):
                hardening.read_fuzz_targets(path)

    def test_the_process_count_is_bounded_by_cpus_the_cap_and_memory(self) -> None:
        gib = 1 << 30
        self.assertEqual(hardening.fuzz_process_count(24, 64 * gib, gib), 24)
        self.assertEqual(hardening.fuzz_process_count(64, 256 * gib, gib), hardening.FUZZ_MAX_PROCESSES)
        self.assertEqual(hardening.fuzz_process_count(24, 8 * gib, gib), 8)
        self.assertEqual(hardening.fuzz_process_count(24, gib // 2, gib), 1)
        with self.assertRaises(ValueError):
            hardening.fuzz_process_count(0, gib, gib)

    def test_the_case_limit_grows_with_a_shards_share_and_never_drops_below_the_reference(self) -> None:
        # The reference run: 19 shards with each case's limit scaled by 20. Fewer shards each run a larger share.
        self.assertEqual(hardening.fuzz_timeout_scale(hardening.FUZZ_REFERENCE_PROCESSES),
                         hardening.FUZZ_REFERENCE_TIMEOUT_SCALE)
        self.assertEqual(hardening.fuzz_timeout_scale(11), 35)  # ceil(20 * 19 / 11)
        self.assertEqual(hardening.fuzz_timeout_scale(1), 380)
        # More shards each run a smaller share, but not faster: beyond the physical cores they share them (SMT), so the
        # limit stays the reference's 20 (the M15 fix review's P2; ceil(20 * 19 / 32) would be 12).
        self.assertEqual(hardening.fuzz_timeout_scale(24), 20)
        self.assertEqual(hardening.fuzz_timeout_scale(32), 20)
        # A development run of fewer iterations needs a smaller limit, never below the unscaled one.
        self.assertEqual(hardening.fuzz_timeout_scale(19, 100_000), 2)
        self.assertEqual(hardening.fuzz_timeout_scale(32, 1_000), 1)
        # The Bindings case (27,600 CPU-s over every shard at 1,000,000 iterations, M17's gate measured 26,708) stays
        # within its scaled limit (the default 120 s per case) at every count the step accepts.
        targets = reference_targets(hardening.FUZZ_REFERENCE_TARGETS)
        work = sum(hardening.fuzz_target_seconds(targets, {}).values())
        minimum = hardening.fuzz_minimum_processes(work, hardening.fuzz_budget_seconds(len(targets)))
        for processes in range(minimum, hardening.FUZZ_MAX_PROCESSES + 1):
            with self.subTest(processes=processes):
                scale = hardening.fuzz_timeout_scale(processes, dearest_seconds=26_708)
                self.assertLess(27_600 / processes, 120 * scale)
                self.assertEqual(scale, hardening.fuzz_timeout_scale(processes))

    def test_a_target_dearer_than_the_reference_allows_raises_the_case_limit(self) -> None:
        # A target of 60,000 s summed over the shards needs 60,000 / 19 = 3,158 s per shard, more than the reference's
        # 2,400 s limit: its share must fit 80 % of the limit, ceil(3,158 / (120 x 0.8)) = 33; counted, like the
        # reference's limit, as if more shards than 19 ran no faster.
        self.assertEqual(hardening.fuzz_timeout_scale(19, dearest_seconds=60_000), 33)
        self.assertEqual(hardening.fuzz_timeout_scale(24, dearest_seconds=60_000), 33)
        self.assertEqual(hardening.fuzz_timeout_scale(14, dearest_seconds=60_000), 45)  # ceil(60,000 / 14 / 96)
        for processes in range(1, hardening.FUZZ_MAX_PROCESSES + 1):
            with self.subTest(processes=processes):
                share = 60_000 / min(processes, hardening.FUZZ_REFERENCE_PROCESSES)
                limit = hardening.FUZZ_CASE_LIMIT_SECONDS * hardening.fuzz_timeout_scale(processes,
                                                                                         dearest_seconds=60_000)
                self.assertLessEqual(share, limit * hardening.FUZZ_BUDGET_SHARE)

    def test_the_shard_count_must_fit_the_step_budget(self) -> None:
        # Without a measurement the work is the reference run's: 52 min x 19 processes for M15's 35 targets.
        targets = reference_targets(hardening.FUZZ_REFERENCE_TARGETS)
        work = sum(hardening.fuzz_target_seconds(targets, {}).values())
        self.assertAlmostEqual(work, 52 * 60 * 19)
        budget = hardening.fuzz_budget_seconds(len(targets))
        self.assertEqual(budget, hardening.FUZZ_REFERENCE_TIMEOUT_SECONDS)
        minimum = hardening.fuzz_minimum_processes(work, budget)
        self.assertEqual(minimum, 14)  # 52 min x 19 processes in 80 % of 5,400 s
        self.assertLessEqual(hardening.fuzz_expected_seconds(work, minimum), budget * hardening.FUZZ_BUDGET_SHARE)
        self.assertGreater(hardening.fuzz_expected_seconds(work, minimum - 1), budget * hardening.FUZZ_BUDGET_SHARE)
        self.assertEqual(hardening.fuzz_minimum_processes(work / 1_000, budget), 1)  # 1,000 iterations per target
        gib = 1 << 30
        self.assertIsNone(hardening.fuzz_capacity_problem(19, minimum, 24, 19 * gib, gib, budget))
        memory = hardening.fuzz_capacity_problem(11, minimum, 24, 11 * gib, gib, budget)
        self.assertIn("at least 14 processes", memory or "")
        self.assertIn("at least 14336 MB of available memory", memory or "")
        self.assertNotIn("logical CPUs", memory or "")
        cpus = hardening.fuzz_capacity_problem(8, minimum, 8, 64 * gib, gib, budget)
        self.assertIn("at least 14 logical CPUs (8 here)", cpus or "")
        self.assertNotIn("available memory", cpus or "")
        forced = hardening.fuzz_capacity_problem(4, minimum, 24, 64 * gib, gib, budget)
        self.assertIn("--fuzz-processes of at least 14", forced or "")

    def test_the_measured_report_sizes_the_step(self) -> None:
        # M17's gate (Tests/Data/Hardening/FuzzM17.xml, its Fuzz-Release-Asan.xml verbatim): 35 targets measured, their
        # times summed over 18 shards 58,583.848 s; the step took 3,312 s, 1.7 % above the 3,255 s the model expects.
        targets = recorded_fuzz_targets()
        self.assertEqual(len(targets), 35)
        costs = hardening.read_fuzz_costs(RECORDED_FUZZ)
        self.assertEqual(set(costs), {hardening.fuzz_target_case_name(target) for target in targets})
        seconds = hardening.fuzz_target_seconds(targets, costs)
        self.assertAlmostEqual(seconds["Bindings"], 26_708.090, places=3)
        self.assertAlmostEqual(seconds["ProjectLock"], 10.443, places=3)
        work = sum(seconds.values())
        self.assertAlmostEqual(work, 58_583.848, places=2)
        self.assertLess(abs(hardening.fuzz_expected_seconds(work, 18) - 3_312) / 3_312, 0.02)
        budget = hardening.fuzz_budget_seconds(len(targets))
        minimum = hardening.fuzz_minimum_processes(work, budget)
        self.assertEqual(minimum, 14)  # the resource check stays 14 logical CPUs and 14 GiB with M17's costs
        # The expected time follows the costs and the shard count that runs; the timeout is the budget whatever they
        # say (phase 12's landing: Docs/Decisions/0085-phase-12-setup.md, "The fuzz step's timeout").
        self.assertAlmostEqual(hardening.fuzz_model_seconds(work, 18), work / 18)
        # Shards beyond the reference run's 19, or beyond the logical CPUs, shorten nothing: the expected time counts at
        # most that many, so 24 shards on this 24-CPU machine expect the time of 19 (3,083 s, where 24 would give
        # 2,441 s if the five extra shards ran no faster).
        self.assertAlmostEqual(hardening.fuzz_model_seconds(work, 24, 24), work / 19)
        self.assertAlmostEqual(hardening.fuzz_model_seconds(work, 32, 24), work / 19)
        self.assertAlmostEqual(hardening.fuzz_model_seconds(work, 18, 16), work / 16)
        self.assertEqual(hardening.fuzz_step_timeout_seconds(budget), budget)
        # The budget leaves every shard count the capacity check accepts its 20 % margin over the expected time.
        for processes in range(minimum, hardening.FUZZ_MAX_PROCESSES + 1):
            with self.subTest(processes=processes):
                expected = hardening.fuzz_model_seconds(work, processes, 24)
                self.assertGreaterEqual(expected, work / min(processes, 24))
                self.assertGreaterEqual(hardening.fuzz_step_timeout_seconds(budget),
                                        expected / hardening.FUZZ_BUDGET_SHARE)
        # The dearest measured target, Bindings, fits the reference's case limit, so the limit stays the reference's.
        self.assertEqual(hardening.fuzz_timeout_scale(18, dearest_seconds=max(seconds.values())), 22)

    def test_dearer_measured_targets_raise_the_minimum_and_the_expected_time_but_not_the_timeout(self) -> None:
        # Every target twice as dear as in M17's report: the work doubles, so the minimum shard count rises from 14 to
        # ceil(2 x 58,583.848 / 4,320) = 28 and the expected time at a given count doubles; the timeout stays the
        # budget (phase 12's landing).
        targets = recorded_fuzz_targets()
        measured = hardening.read_fuzz_costs(RECORDED_FUZZ)
        work = sum(hardening.fuzz_target_seconds(targets, measured).values())
        dearer = sum(hardening.fuzz_target_seconds(targets, {name: 2 * cost for name, cost in measured.items()})
                     .values())
        budget = hardening.fuzz_budget_seconds(len(targets))
        self.assertEqual(hardening.fuzz_minimum_processes(dearer, budget), 28)
        self.assertAlmostEqual(hardening.fuzz_model_seconds(1.25 * work, 19),
                               1.25 * hardening.fuzz_model_seconds(work, 19))
        self.assertAlmostEqual(hardening.fuzz_model_seconds(dearer, 19), 2 * hardening.fuzz_model_seconds(work, 19))
        self.assertEqual(hardening.fuzz_step_timeout_seconds(budget), budget)

    def test_a_target_not_yet_measured_costs_the_measured_average(self) -> None:
        targets = [hardening.FuzzTarget("PakReader", "PakReader: fuzz", hardening.FUZZ_HARDENING_ITERATIONS),
                   hardening.FuzzTarget("SpriteSheet", "SpriteSheet: fuzz", hardening.FUZZ_HARDENING_ITERATIONS),
                   hardening.FuzzTarget("ZipReader", "ZipReader: fuzz", hardening.FUZZ_HARDENING_ITERATIONS)]
        with tempfile.TemporaryDirectory(prefix="FuzzCosts-") as directory:
            report = Path(directory) / "Fuzz-Release-Asan.xml"
            write_fuzz_report(report, {targets[0]: 100.0, targets[2]: 300.0})
            costs = hardening.read_fuzz_costs(report)
        seconds = hardening.fuzz_target_seconds(targets, costs)
        self.assertAlmostEqual(seconds["PakReader"], 100.0)
        self.assertAlmostEqual(seconds["SpriteSheet"], 200.0)  # the average of 100 and 300 per 1,000,000 iterations
        self.assertAlmostEqual(seconds["ZipReader"], 300.0)
        # A development run of fewer iterations of the same targets is priced from the same costs.
        fewer = [dataclasses.replace(target, iterations=1_000) for target in targets]
        self.assertAlmostEqual(sum(hardening.fuzz_target_seconds(fewer, costs).values()), 0.6)

    def test_without_a_measurement_the_reference_scaled_by_the_target_count_sizes_the_step(self) -> None:
        with tempfile.TemporaryDirectory(prefix="FuzzCosts-") as directory:
            self.assertEqual(hardening.read_fuzz_costs(Path(directory) / "Fuzz-Release-Asan.xml"), {})
        reference = 52 * 60 * 19 / 35
        for count in (35, 46, 70):
            with self.subTest(targets=count):
                targets = reference_targets(count)
                work = sum(hardening.fuzz_target_seconds(targets, {}).values())
                self.assertAlmostEqual(work, reference * count)
                budget = hardening.fuzz_budget_seconds(count)
                self.assertAlmostEqual(budget, 5_400 * count / 35)
                # Each target brings its share of the budget, so targets of the reference's average cost keep the
                # minimum at 14 while the expected time and the timeout, the budget, grow with them.
                self.assertEqual(hardening.fuzz_minimum_processes(work, budget), 14)
                self.assertAlmostEqual(hardening.fuzz_model_seconds(work, 18), reference * count / 18)
                self.assertEqual(hardening.fuzz_step_timeout_seconds(budget), budget)
        # A measurement of none of the targets (every one renamed or new) is no measurement either.
        targets = [hardening.FuzzTarget("New", "New: fuzz", hardening.FUZZ_HARDENING_ITERATIONS)]
        self.assertAlmostEqual(hardening.fuzz_target_seconds(targets, {"Old (Old: fuzz)": 1.0})["New"], reference)

    def test_a_failed_development_or_damaged_report_measures_nothing(self) -> None:
        target = hardening.FuzzTarget("PakReader", "PakReader: fuzz", hardening.FUZZ_HARDENING_ITERATIONS)
        other = hardening.FuzzTarget("ZipReader", "ZipReader: fuzz", hardening.FUZZ_HARDENING_ITERATIONS)
        with tempfile.TemporaryDirectory(prefix="FuzzCosts-") as directory:
            report = Path(directory) / "Fuzz-Release-Asan.xml"
            # A failed run: a shard that crashed or was stopped wrote none of its times, so no target's time counts.
            write_fuzz_report(report, {target: 100.0}, failed=(other,))
            with self.assertRaisesRegex(ValueError, "failed run"):
                hardening.read_fuzz_costs(report)
            write_fuzz_report(report, {target: 100.0, other: 300.0}, shards=(Status.PASSED, Status.TIMEOUT))
            with self.assertRaisesRegex(ValueError, "failed run"):
                hardening.read_fuzz_costs(report)
            # A development run of 1,000 iterations counts each case's fixed setup a thousand times over.
            write_fuzz_report(report, {dataclasses.replace(target, iterations=1_000): 0.5})
            self.assertEqual(hardening.read_fuzz_costs(report), {})
            # A target with a time of 0 measured nothing.
            write_fuzz_report(report, {target: 0.0, other: 300.0})
            self.assertEqual(hardening.read_fuzz_costs(report), {hardening.fuzz_target_case_name(other): 300e-6})
            report.write_text("<testsuites><testsuite", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "cannot be read"):
                hardening.read_fuzz_costs(report)

    def test_the_fuzz_step_timeout_is_its_budget_whatever_the_kept_costs_say(self) -> None:
        # Phase 12's hardened gate (Docs/Decisions/0085-phase-12-setup.md, "The fuzz step's timeout"), as its model
        # priced it: the kept costs were phase 7's gate's, measuring 53 of the tree's 55 targets, Bindings 27,918.76 s
        # summed over the shards and the 52 others 67,059.01 s together, and the two targets they lack (FoliageData,
        # InputBindingsFile) at the measured average: 98,561.84 s of work, 5,187.5 s expected at 20 shards on 24 CPUs,
        # and the former timeout, the expected time over 80 % within the budget, 6,484 s, the gate log's. By then
        # Bindings needed about 3,150 s a shard, so a shard needed about 6,682 s: the step timed out with Bindings still
        # running in every shard, and a timed-out run keeps no costs, so the estimate could never correct itself. The
        # timeout is now the budget, 8,486 s for 55 targets, which the real need fits; the expected time is still the
        # costs'.
        targets = reference_targets(55)
        bindings, others = 27_918.76, 67_059.01
        kept = {hardening.fuzz_target_case_name(target): (bindings if index == 0 else others / 52) / 1e6
                for index, target in enumerate(targets[:53])}
        seconds = hardening.fuzz_target_seconds(targets, kept)
        self.assertAlmostEqual(seconds[targets[54].reader], (bindings + others) / 53, places=3)
        work = sum(seconds.values())
        self.assertAlmostEqual(work, 98_561.84, places=1)
        budget = hardening.fuzz_budget_seconds(len(targets))
        self.assertAlmostEqual(budget, 8_485.714, places=3)
        expected = hardening.fuzz_model_seconds(work, 20, 24)
        self.assertAlmostEqual(expected, work / 19)
        former = min(budget, expected / hardening.FUZZ_BUDGET_SHARE)
        self.assertAlmostEqual(former, 6_484, places=0)
        need = (work - bindings + 3_150.0 * 20) / 20  # a shard's real time at 20 shards on 24 CPUs
        self.assertAlmostEqual(need, 6_682, places=0)
        self.assertLess(former, need)
        self.assertEqual(hardening.fuzz_step_timeout_seconds(budget), budget)
        self.assertGreater(hardening.fuzz_step_timeout_seconds(budget), need)

    def test_a_small_budget_keeps_the_minimum_timeout(self) -> None:
        # A reduced development run of few targets (a Targets.json of one, the budget about 154 s) still gets
        # FUZZ_MINIMUM_TIMEOUT_SECONDS: each shard's fixed costs need it whatever its iterations.
        self.assertLess(hardening.fuzz_budget_seconds(1), hardening.FUZZ_MINIMUM_TIMEOUT_SECONDS)
        self.assertEqual(hardening.fuzz_step_timeout_seconds(hardening.fuzz_budget_seconds(1)),
                         hardening.FUZZ_MINIMUM_TIMEOUT_SECONDS)
        self.assertEqual(hardening.fuzz_step_timeout_seconds(hardening.fuzz_budget_seconds(4)),
                         hardening.fuzz_budget_seconds(4))

    def test_a_passing_run_that_outran_its_costs_is_a_warning_naming_the_grown_targets(self) -> None:
        # The drift signal: a passing run longer than its expected time over 80 % names the targets whose measured cost
        # per iteration exceeds the kept one most, each with both figures, the dearest growth first, at most
        # FUZZ_DRIFT_TARGETS_NAMED of them; within the margin, or without kept costs, it names nothing.
        targets = [hardening.FuzzTarget(name, f"{name}: fuzz", hardening.FUZZ_HARDENING_ITERATIONS)
                   for name in ("Bindings", "PakReader", "Scene", "Texture", "ZipReader")]
        kept = {hardening.fuzz_target_case_name(target): cost
                for target, cost in zip(targets, (27.9e-3, 1.0e-3, 2.0e-3, 1.0e-3, 1.0e-3))}
        measured = {"Bindings": 63.1e-3, "PakReader": 1.5e-3, "Scene": 2.0e-3, "Texture": 3.0e-3, "ZipReader": 0.9e-3}
        self.assertIsNone(hardening.fuzz_cost_drift(targets, kept, measured, 5_000.0, 4_000.0, True))  # 4,000 / 0.8
        warning = hardening.fuzz_cost_drift(targets, kept, measured, 6_488.0, 5_000.0, True) or ""
        self.assertIn("the run took 6488 s, past its expected 5000 s over 80% (6250 s)", warning)
        self.assertIn("grown most: Texture 3.000 ms per iteration against 1.000 ms kept (x3.00); "
                      "Bindings 63.100 ms per iteration against 27.900 ms kept (x2.26); "
                      "PakReader 1.500 ms per iteration against 1.000 ms kept (x1.50)", warning)
        self.assertNotIn("Scene", warning)
        self.assertNotIn("ZipReader", warning)
        self.assertIn("this run's costs are kept for the next", warning)
        self.assertNotIn("could not be kept", warning)
        # A keep that failed is said as such: the next run is sized from the same costs.
        failed = hardening.fuzz_cost_drift(targets, kept, measured, 6_488.0, 5_000.0, False) or ""
        self.assertIn("this run's costs could not be kept, so the next run is sized from the same costs", failed)
        self.assertNotIn("are kept for the next", failed)
        # Without any kept cost there is nothing to compare; with kept costs that no target exceeded, the warning says
        # so instead.
        unkept = hardening.fuzz_cost_drift(targets, {}, measured, 6_488.0, 5_000.0, True) or ""
        self.assertIn("no kept cost to compare", unkept)
        steady = hardening.fuzz_cost_drift(targets, kept, {"ZipReader": 0.9e-3}, 6_488.0, 5_000.0, True) or ""
        self.assertIn("no target exceeded its price", steady)
        self.assertNotIn("no kept cost to compare", steady)

    def test_a_drift_warning_names_a_target_priced_at_the_measured_average(self) -> None:
        # The gate's own situation: the kept costs lacked two of its targets, which the model priced at the measured
        # average (fuzz_target_seconds). The warning compares such a target with that price, names it as priced at
        # the average with both figures, and ranks it with the others by its growth.
        targets = [hardening.FuzzTarget(name, f"{name}: fuzz", hardening.FUZZ_HARDENING_ITERATIONS)
                   for name in ("Bindings", "FoliageData", "PakReader")]
        kept = {hardening.fuzz_target_case_name(targets[0]): 27.9e-3,
                hardening.fuzz_target_case_name(targets[2]): 1.0e-3}
        measured = {"Bindings": 63.1e-3, "FoliageData": 80.0e-3, "PakReader": 1.0e-3}
        warning = hardening.fuzz_cost_drift(targets, kept, measured, 6_488.0, 5_000.0, True) or ""
        self.assertIn("grown most: FoliageData 80.000 ms per iteration against 14.450 ms priced at the measured "
                      "average (x5.54); Bindings 63.100 ms per iteration against 27.900 ms kept (x2.26)", warning)
        self.assertNotIn("PakReader", warning)
        self.assertNotIn("no kept cost to compare", warning)

    def test_ci_bounds_the_hardening_run_above_its_steps_timeouts(self) -> None:
        # CI.py bounds the whole Hardening.py run above the sum of its steps' timeouts (ADR 0024 "Integration"), the
        # sanitized suites' and the debug-heap step's 60 s graces included; the fuzz step's timeout is its budget (at
        # least FUZZ_MINIMUM_TIMEOUT_SECONDS), which grows with the targets, and the soak's deadline grows with its
        # subjects, so the longest run
        # counts the soak at its deadline, not at its 6,000 s floor (Docs/Decisions/0085-phase-12-setup.md decision 1,
        # item 4b).
        others = sum(seconds for step, seconds in hardening_script.TIMEOUTS.items() if step != "soak")
        per_subject = hardening_script.SOAK_SECONDS_PER_SUBJECT
        self.assertEqual(hardening_script.longest_run_seconds(35, 10),
                         sum(hardening_script.TIMEOUTS.values()) + 3 * 60.0 + hardening.fuzz_budget_seconds(35))
        self.assertEqual(hardening_script.longest_run_seconds(35, 145),
                         others + 145 * per_subject + 3 * 60.0 + hardening.fuzz_budget_seconds(35))
        # The committed tree: every scene of every project the soak reads and the exported Runtime, and the targets of
        # Targets.json.
        scenes = sum(len(hardening.soak_scenes(project))
                     for project in hardening.soak_projects(hardening_script.paths.REPOSITORY_ROOT))
        committed = hardening_script.committed_counts()
        self.assertEqual(committed, (len(hardening.read_fuzz_targets()), scenes + 1))
        # CI.py's bound follows the tree it runs, so it holds the committed counts and phase 12's expected about 155
        # subjects and 56 targets alike, leaving Hardening.py its margin.
        for counts in (committed, (56, 155)):
            with self.subTest(counts=counts):
                longest = hardening_script.longest_run_seconds(*counts)
                self.assertEqual(ci_script.hardening_timeout(*counts), longest + ci_script.HARDENING_MARGIN_SECONDS)
                self.assertGreater(ci_script.hardening_timeout(*counts), longest)
        self.assertGreater(hardening_script.longest_run_seconds(56, 155), hardening_script.longest_run_seconds(56, 150))
        # The 41,300 s that bounded the stage until phase 12's setup no longer exceeds the longest run of this tree.
        self.assertGreater(hardening_script.longest_run_seconds(*committed), 41300.0)

    def test_ci_bound_counts_the_fuzz_step_timeout_it_runs_under(self) -> None:
        # The fuzz step's timeout is its budget, at least FUZZ_MINIMUM_TIMEOUT_SECONDS (phase 12's landing); the
        # longest run counts exactly that timeout, so CI.py's bound covers the step for the tree's targets, and for a
        # target list whose budget falls below the minimum too.
        committed = hardening_script.committed_counts()
        for targets, subjects, timeout in ((committed[0], committed[1], hardening.fuzz_budget_seconds(committed[0])),
                                           (1, committed[1], hardening.FUZZ_MINIMUM_TIMEOUT_SECONDS),
                                           (56, 156, hardening.fuzz_budget_seconds(56))):
            with self.subTest(targets=targets):
                self.assertEqual(hardening.fuzz_step_timeout_seconds(hardening.fuzz_budget_seconds(targets)), timeout)
                steps = (sum(seconds for step, seconds in hardening_script.TIMEOUTS.items() if step != "soak")
                         + hardening_script.soak_timeout(hardening.SOAK_FRAMES, subjects)
                         + hardening_script.SUITE_GRACE_SECONDS * len(hardening_script.GRACED_STEPS))
                self.assertAlmostEqual(hardening_script.longest_run_seconds(targets, subjects), steps + timeout)
                self.assertAlmostEqual(ci_script.hardening_timeout(targets, subjects),
                                       steps + timeout + ci_script.HARDENING_MARGIN_SECONDS)

    def test_the_debug_heap_bound_follows_the_plain_debug_gpu_bound(self) -> None:
        # Each API cap's run on the debug heap is bounded by DEBUG_HEAP_FACTOR times the plain Debug gpu run's own bound
        # (Docs/Decisions/0085-phase-12-setup.md decision 1, item 4a): phase 7's gate ran the suite on the debug heap in
        # 3,925 s for both caps against 2,504 s plain, and the factor leaves a margin above that ratio.
        self.assertGreater(hardening_script.DEBUG_HEAP_FACTOR, 3925.0 / 2504.0)
        per_cap = hardening_script.DEBUG_HEAP_FACTOR * test_script.DEBUG_GPU_TIMEOUT_SECONDS
        self.assertEqual(hardening_script.TIMEOUTS["debug-heap"], per_cap * len(hardening_script.DEBUG_HEAP_CAPS))
        options = hardening_script.debug_heap_run_options(
            quiet_parse(hardening_script.parse_arguments, ["--steps", "debug-heap"]))
        self.assertEqual(float(options[options.index("--timeout") + 1]), per_cap)
        # Phase 11's plain run took about 3,337 s a cap (its gate's 6,675 s for both), about 5,240 s at phase 7's
        # ratio: within the bound, which half of the former 7,200 s, 3,600 s a cap, was not.
        self.assertGreater(per_cap, 6675.0 / 2 * 3925.0 / 2504.0)

    def test_the_perf_step_is_bounded_above_its_measured_capture(self) -> None:
        # Perf is the hardening's first step and the steps fail fast, so its bound decides whether the stage runs at
        # all. Phase 12's setup timed a full capture of phase 11's tree at 2,182 s (Docs/Decisions/
        # 0085-phase-12-setup.md, the p12s-gate record), past the 1,200 s it had: the bound keeps it within 85 %, and
        # a capture a quarter longer too (phase 12's added scenes and parts, or a busier machine).
        measured = 2182.4
        self.assertLessEqual(measured, 0.85 * hardening_script.TIMEOUTS["perf"])
        self.assertLessEqual(measured * 1.25, 0.85 * hardening_script.TIMEOUTS["perf"])

    def test_the_soak_deadline_holds_the_measured_pace_of_its_subjects(self) -> None:
        # A soak subject takes about 1.02 x 10,000 x its scene's Perf.py frame time (phase 7's gate). Phase 10's four
        # captures of this tree's era project 9,949 to 11,681 s for phase 11's 150 subjects, 66 to 78 s a subject, which
        # 90 s a subject held only at 74 to 87 % (Docs/Decisions/0085-phase-12-setup.md, the p12s-gate record): the
        # deadline keeps the worst within 85 %, for phase 12's expected 155 subjects too.
        worst = 11681.0 / 150
        self.assertLessEqual(worst, 0.85 * hardening_script.SOAK_SECONDS_PER_SUBJECT)
        for subjects in (150, 155):
            with self.subTest(subjects=subjects):
                self.assertLessEqual(worst * subjects, 0.85 * hardening_script.soak_timeout(hardening.SOAK_FRAMES,
                                                                                            subjects))

    def test_the_fuzz_step_refuses_to_start_without_the_memory_its_budget_needs(self) -> None:
        # 11 GiB available on a 24-CPU machine gives 11 shards, below the 14 the 5,400 s budget needs without a
        # measurement: exit code 3 naming the memory, before any process starts or the AddressSanitizer runtime is
        # looked up.
        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "fuzz"])
        with tempfile.TemporaryDirectory(prefix="FuzzStep-") as directory:
            output = Path(directory)
            tests = output / "Tests" / test_script.paths.executable_name("Tests")
            tests.parent.mkdir()
            tests.write_bytes(b"")
            with (mock.patch.object(hardening_script, "asan_output_directory", return_value=output),
                  mock.patch.object(hardening_script, "FUZZ_JUNIT", output / "Fuzz-Release-Asan.xml"),
                  mock.patch.object(hardening_script, "fuzz_costs_path", return_value=output / "Kept.xml"),
                  mock.patch.object(hardening, "FUZZ_COMMITTED_COSTS", output / "Committed.xml"),
                  mock.patch.object(hardening, "available_memory_bytes", return_value=11 << 30),
                  mock.patch.object(hardening_script.os, "cpu_count", return_value=24),
                  mock.patch.object(hardening, "asan_environment", side_effect=AssertionError("looked up")),
                  mock.patch.object(hardening_script.subprocess, "Popen", side_effect=AssertionError("started")),
                  contextlib.redirect_stderr(io.StringIO())):
                step = hardening_script.step_fuzz(arguments, hardening_script.Console(True))
        self.assertEqual(step.status, Status.FAILED)
        self.assertEqual(step.exit_code, hardening_script.EXIT_INIT_FAILED)
        self.assertIn("at least 14 processes", step.detail)
        self.assertIn("MB of available memory", step.detail)
        self.assertEqual((step.data["processes"], step.data["minimumProcesses"]), (11, 14))

    def run_fuzz_step(self, previous: Callable[[Path], None] | None = None, committed: Path | None = None,
                      argv: tuple[str, ...] = (), passing: bool = False) -> tuple[Step, list[list[str]], Path, Path]:
        """Runs the fuzz step over the 35 targets of M17's report (recorded_fuzz_targets, so the committed Targets.json,
        which the program's milestones extend, changes nothing here) on a machine of 24 logical CPUs and 64 GiB of
        available memory with shards that finish at once. `previous` writes the kept measurement (the last full,
        passing run's report, machine-wide) at the path it is given first; `committed` stands for M17's committed
        measurement (none by default); `argv` adds options. The shards report nothing, or with `passing` cover their
        share of every target and record 1 s per target. Returns the step, each shard's command, the step's report
        path and the kept measurement's path."""
        commands: list[list[str]] = []
        targets = recorded_fuzz_targets()

        class FinishedShard:
            pid = 1
            returncode = 0

            def __init__(self, command: list[str], **options: Any) -> None:
                commands.append(command)
                if not passing:
                    return
                iterations = int(next(option for option in command if option.startswith("--fuzz-iterations="))
                                 .split("=", 1)[1])
                index, count = (int(value) for value in next(option for option in command
                                                             if option.startswith("--fuzz-shard="))
                                .split("=", 1)[1].split("/"))
                begin, end = iterations * index // count, iterations * (index + 1) // count
                options["stderr"].write("".join(f"{report_line(target.case, begin, end, iterations)}\n"
                                                for target in targets).encode("utf-8"))
                junit = Path(next(option for option in command if option.startswith("--out=")).split("=", 1)[1])
                cases = "".join(f'<testcase name="{target.case}" time="1.0"/>' for target in targets)
                junit.write_text(f"<testsuites><testsuite>{cases}</testsuite></testsuites>", encoding="utf-8")

            def poll(self) -> int:
                return 0

            def wait(self, timeout: float | None = None) -> int:
                return 0

            def kill(self) -> None:
                pass

        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "fuzz", *argv])
        directory = Path(tempfile.mkdtemp(prefix="FuzzStep-"))
        self.addCleanup(shutil.rmtree, directory, ignore_errors=True)
        tests = directory / "Tests" / test_script.paths.executable_name("Tests")
        tests.parent.mkdir()
        tests.write_bytes(b"")
        report = directory / "Fuzz-Release-Asan.xml"
        kept = directory / "Machine" / "fuzz-costs" / "Fuzz-Release-Asan.xml"
        if previous is not None:
            kept.parent.mkdir(parents=True)
            previous(kept)
        with (mock.patch.object(hardening_script, "asan_output_directory", return_value=directory),
              mock.patch.object(hardening_script, "FUZZ_JUNIT", report),
              mock.patch.object(hardening_script, "fuzz_costs_path", return_value=kept),
              mock.patch.object(hardening, "FUZZ_COMMITTED_COSTS", committed or directory / "NoCommittedCosts.xml"),
              mock.patch.object(hardening, "read_fuzz_targets", return_value=targets),
              mock.patch.object(hardening, "available_memory_bytes", return_value=64 << 30),
              mock.patch.object(hardening_script.os, "cpu_count", return_value=24),
              mock.patch.object(hardening, "asan_environment", return_value={}),
              mock.patch.object(hardening_script.subprocess, "Popen", FinishedShard),
              contextlib.redirect_stderr(io.StringIO())):
            step = hardening_script.step_fuzz(arguments, hardening_script.Console(True))
        return step, commands, report, kept

    def test_each_shard_runs_with_the_case_limit_of_its_share(self) -> None:
        # 64 GiB and 24 CPUs give 24 shards, each with --test-timeout-scale=max(20, ceil(20 * 19 / 24)) = 20.
        step, commands, _, _ = self.run_fuzz_step()
        self.assertEqual(len(commands), 24)
        self.assertEqual(hardening.fuzz_timeout_scale(24), 20)
        for index, command in enumerate(commands):
            self.assertIn("--test-timeout-scale=20", command)
            self.assertIn(f"--fuzz-shard={index}/24", command)
        self.assertEqual(step.data["timeoutScale"], 20)
        self.assertEqual(step.status, Status.FAILED)  # the shards wrote no report line

    def test_the_fuzz_step_is_sized_from_the_previous_runs_report(self) -> None:
        # Without a measurement the reference run sizes the step (52 min x 19 shards for the 35 targets); with the
        # kept one (M17's here), its measured costs do (58,583.848 s summed over the shards). 24 shards on 24 CPUs
        # expect the time of 19, beyond which more shards run no faster; the timeout is the budget either way.
        unmeasured, _, _, _ = self.run_fuzz_step()
        self.assertEqual((unmeasured.data["measuredTargets"], unmeasured.data["costs"]), (0, "reference"))
        self.assertAlmostEqual(unmeasured.data["workSeconds"], 52 * 60 * 19)
        self.assertAlmostEqual(unmeasured.data["expectedSeconds"], 52 * 60 * 19 / 19)
        self.assertEqual(unmeasured.data["timeoutSeconds"], unmeasured.data["budgetSeconds"])
        measured, commands, report, kept = self.run_fuzz_step(lambda path: shutil.copyfile(RECORDED_FUZZ, path))
        self.assertEqual(len(commands), 24)
        self.assertEqual((measured.data["measuredTargets"], measured.data["costs"]),
                         (35, test_script.paths.display_path(kept)))
        self.assertAlmostEqual(measured.data["workSeconds"], 58_583.848, places=2)
        self.assertEqual(measured.data["minimumProcesses"], 14)
        self.assertAlmostEqual(measured.data["expectedSeconds"], 58_583.848 / 19, places=2)
        self.assertEqual(measured.data["timeoutSeconds"], hardening.fuzz_budget_seconds(35))
        # The step wrote its own report with this run, whose shards reported nothing; that failed run measured
        # nothing, so the kept measurement stays M17's for the next run, in this checkout or any other.
        with self.assertRaisesRegex(ValueError, "failed run"):
            hardening.read_fuzz_costs(report)
        self.assertEqual(kept.read_bytes(), RECORDED_FUZZ.read_bytes())
        self.assertIsNone(measured.data["keptCosts"])

    def test_before_the_first_kept_measurement_the_committed_one_sizes_the_step(self) -> None:
        # A slot that never ran a hardened gate, or a machine whose kept report is damaged, is sized from M17's
        # committed measurement, not from the reference.
        for name, previous in (("no kept measurement", None),
                               ("a damaged one", lambda path: path.write_text("<testsuites", encoding="utf-8"))):
            with self.subTest(name):
                step, _, _, _ = self.run_fuzz_step(previous, committed=RECORDED_FUZZ)
                self.assertEqual((step.data["measuredTargets"], step.data["costs"]),
                                 (35, test_script.paths.display_path(RECORDED_FUZZ)))
                self.assertAlmostEqual(step.data["workSeconds"], 58_583.848, places=2)

    def test_a_full_passing_run_becomes_the_kept_measurement_and_a_development_run_does_not(self) -> None:
        # Each shard records 1 s per target over 24 shards: 24 s per target, so 24 us per iteration at 1,000,000.
        keep_m17 = functools.partial(shutil.copyfile, RECORDED_FUZZ)
        step, _, report, kept = self.run_fuzz_step(keep_m17, passing=True)
        self.assertEqual(step.status, Status.PASSED, step.detail)
        self.assertEqual(kept.read_bytes(), report.read_bytes())
        self.assertEqual(step.data["keptCosts"], test_script.paths.display_path(kept))
        costs = hardening.read_fuzz_costs(kept)
        self.assertEqual(len(costs), 35)
        self.assertTrue(all(abs(cost - 24e-6) < 1e-12 for cost in costs.values()), costs)
        # A development run of fewer iterations passes as a warning and keeps no measurement, wherever it runs; its
        # timeout is still the budget.
        development, _, report, kept = self.run_fuzz_step(keep_m17, argv=("--fuzz-iterations", "1000"), passing=True)
        self.assertEqual(development.status, Status.WARNING, development.detail)
        self.assertEqual(development.data["timeoutSeconds"], hardening.fuzz_budget_seconds(35))
        self.assertIsNone(development.data["drift"])
        self.assertNotEqual(report.read_bytes(), RECORDED_FUZZ.read_bytes())
        self.assertEqual(kept.read_bytes(), RECORDED_FUZZ.read_bytes())
        self.assertIsNone(development.data["keptCosts"])

    def test_more_shards_than_cpus_expect_a_time_the_machine_can_meet(self) -> None:
        # --fuzz-processes 32 on 24 logical CPUs: perfect scaling on 24 cores needs W / 24, so the expected time counts
        # at most the reference's 19 shards, W / 19 (W / 32, 1,831 s, would be below the 2,441 s the machine can
        # deliver); the timeout is the budget.
        step, commands, _, _ = self.run_fuzz_step(lambda path: shutil.copyfile(RECORDED_FUZZ, path),
                                                  argv=("--fuzz-processes", "32"))
        self.assertEqual(len(commands), 32)
        self.assertAlmostEqual(step.data["expectedSeconds"], 58_583.848 / 19, places=2)
        self.assertGreaterEqual(step.data["expectedSeconds"], 58_583.848 / 24)
        self.assertEqual(step.data["timeoutSeconds"], step.data["budgetSeconds"])

    def test_a_passing_step_that_outran_its_kept_costs_warns_and_keeps_its_own(self) -> None:
        # The drift signal end to end: the kept costs price PakReader at 10 us per iteration and every other target
        # at 24 us, and the shards measure 24 us for each (1 s per target in each of 24 shards); the model expects
        # almost no time, so the passing run outran it. The step ends as a WARNING naming PakReader with both figures,
        # and keeps this run's costs, so the next run is sized from them.
        targets = recorded_fuzz_targets()

        def previous(path: Path) -> None:
            write_fuzz_report(path, {target: (10.0 if target.reader == "PakReader" else 24.0) for target in targets})

        # The step reads the clock as it starts and as its finished shards are evaluated: 0 s, then 100 s, so the
        # outcome never depends on how long the step takes.
        clock = mock.patch.object(hardening_script.time, "monotonic", side_effect=scripted_clock(0.0, 100.0))
        with mock.patch.object(hardening, "fuzz_model_seconds", return_value=10.0), clock:
            step, _, report, kept = self.run_fuzz_step(previous, passing=True)
        self.assertEqual(step.status, Status.WARNING, step.detail)
        self.assertIn("the run took 100 s, past its expected 10 s over 80%", step.detail)
        self.assertIn("grown most: PakReader 0.024 ms per iteration against 0.010 ms kept (x2.40)", step.detail)
        self.assertIn("this run's costs are kept for the next", step.detail)
        self.assertIn(step.data["drift"], step.detail)
        self.assertEqual(kept.read_bytes(), report.read_bytes())
        self.assertEqual(step.data["keptCosts"], test_script.paths.display_path(kept))
        # Within the margin the same run passes.
        clock = mock.patch.object(hardening_script.time, "monotonic", side_effect=scripted_clock(0.0, 100.0))
        with mock.patch.object(hardening, "fuzz_model_seconds", return_value=1e9), clock:
            same, _, _, _ = self.run_fuzz_step(previous, passing=True)
        self.assertEqual(same.status, Status.PASSED, same.detail)
        self.assertIsNone(same.data["drift"])

    def test_a_drift_warning_after_a_failed_keep_does_not_claim_the_costs_were_kept(self) -> None:
        # The drift warning says what became of this run's costs: when keep_fuzz_costs fails, the warning says they
        # could not be kept, beside the keep's own failure, and the kept measurement stays the old one.
        targets = recorded_fuzz_targets()

        def previous(path: Path) -> None:
            write_fuzz_report(path, {target: (10.0 if target.reader == "PakReader" else 24.0) for target in targets})

        clock = mock.patch.object(hardening_script.time, "monotonic", side_effect=scripted_clock(0.0, 100.0))
        refusing = mock.patch.object(hardening, "keep_fuzz_costs", side_effect=OSError("the disk is full"))
        with mock.patch.object(hardening, "fuzz_model_seconds", return_value=10.0), clock, refusing:
            step, _, report, kept = self.run_fuzz_step(previous, passing=True)
        self.assertEqual(step.status, Status.WARNING, step.detail)
        self.assertIn("this run's costs could not be kept, so the next run is sized from the same costs", step.detail)
        self.assertNotIn("are kept for the next", step.detail)
        self.assertIn("the measured costs could not be kept in", step.detail)
        self.assertIn("the disk is full", step.detail)
        self.assertIsNone(step.data["keptCosts"])
        self.assertNotEqual(kept.read_bytes(), report.read_bytes())

    def test_the_fuzz_step_refuses_a_machine_too_small_for_its_measured_costs(self) -> None:
        # Every target twice as dear as M17 measured needs 28 shards, more than this machine's 24 logical CPUs: exit
        # code 3 naming them, before any shard starts.
        def dearer(path: Path) -> None:
            measured = hardening.read_fuzz_costs(RECORDED_FUZZ)
            write_fuzz_report(path, {target: 2 * measured[hardening.fuzz_target_case_name(target)] * target.iterations
                                     for target in recorded_fuzz_targets()})

        step, commands, _, _ = self.run_fuzz_step(dearer)
        self.assertEqual(commands, [])
        self.assertEqual(step.status, Status.FAILED)
        self.assertEqual(step.exit_code, hardening_script.EXIT_INIT_FAILED)
        self.assertIn("at least 28 logical CPUs (24 here)", step.detail)
        self.assertEqual((step.data["processes"], step.data["minimumProcesses"]), (24, 28))

    def test_shards_must_cover_every_iteration_exactly_once(self) -> None:
        # Small counts keep the lines short; read_fuzz_targets refuses any count but 1,000,000 in a file, so the targets
        # are built directly.
        targets = [hardening.FuzzTarget("PakReader", "PakReader: fuzz", 10),
                   hardening.FuzzTarget("ZipReader", "ZipReader: fuzz", 10)]
        lines = [report_line("PakReader: fuzz", 0, 5, 10), report_line("PakReader: fuzz", 5, 10, 10),
                 report_line("ZipReader: fuzz", 0, 4, 10), report_line("Other: fuzz", 0, 1, 1)]
        self.assertEqual(hardening.evaluate_fuzz_logs(targets, lines),
                         ["fuzz: ZipReader: ran 4 of 10 iterations", "fuzz: Other: fuzz: not a target"])
        self.assertEqual(hardening.evaluate_fuzz_logs(targets, lines[:2]), ["fuzz: ZipReader: did not run"])
        # A shard reported twice counts twice, and a report of another total does not cover the target.
        twice = lines[:2] + [lines[1], report_line("ZipReader: fuzz", 0, 10, 10)]
        self.assertEqual(hardening.evaluate_fuzz_logs(targets, twice), ["fuzz: PakReader: ran 15 of 10 iterations"])
        other_total = lines[:2] + [report_line("ZipReader: fuzz", 0, 10, 20)]
        self.assertEqual(hardening.evaluate_fuzz_logs(targets, other_total),
                         ["fuzz: ZipReader: ran 10 of 10 iterations"])

    def test_target_files_are_refused_with_the_problem_named(self) -> None:
        good = {"Reader": "PakReader", "Case": "PakReader: fuzz", "Iterations": hardening.FUZZ_HARDENING_ITERATIONS}
        documents = {
            "Format": {"Format": "Targets", "Version": 1, "Targets": [good]},
            "sorted": {"Format": "FuzzTargets", "Version": 1,
                       "Targets": [{**good, "Reader": "Zip", "Case": "Zip"}, good]},
            "duplicate Case": {"Format": "FuzzTargets", "Version": 1, "Targets": [good, {**good, "Reader": "Zip"}]},
            "apostrophe": {"Format": "FuzzTargets", "Version": 1, "Targets": [{**good, "Case": "Pak's fuzz"}]},
            "exactly Reader": {"Format": "FuzzTargets", "Version": 1, "Targets": [{**good, "Extra": 1}]},
            "Iterations": {"Format": "FuzzTargets", "Version": 1, "Targets": [{**good, "Iterations": True}]},
        }
        with tempfile.TemporaryDirectory(prefix="FuzzTargets-") as directory:
            for problem, document in documents.items():
                with self.subTest(problem=problem):
                    path = Path(directory) / "Targets.json"
                    path.write_text(json.dumps(document), encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, problem):
                        hardening.read_fuzz_targets(path)


class SoakTests(unittest.TestCase):
    def test_soak_covers_every_scene_of_every_project(self) -> None:
        projects = hardening.soak_projects(REPOSITORY_ROOT)
        self.assertIn(REPOSITORY_ROOT / "Projects" / "FeatureTest", projects)
        self.assertEqual(projects, sorted(projects))
        scenes = hardening.soak_scenes(REPOSITORY_ROOT / "Projects" / "FeatureTest")
        self.assertIn("Assets/Scenes/Physics.scene", scenes)
        self.assertIn("Assets/Scenes/Components/TonemapAces.scene", scenes)
        self.assertIn("Assets/Scenes/Golden/Bloom.scene", scenes)
        self.assertEqual(scenes, sorted(scenes))

    def test_growth_compares_the_last_window_maximum_with_the_baseline_median(self) -> None:
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        flat = [sample(tick, 100_000_000 + (tick % 3) * 1000) for tick in ticks]
        result = hardening.evaluate_soak("Assets/Scenes/Physics.scene", flat)
        self.assertTrue(result.passed, result.failures)
        self.assertLess(result.growth, hardening.SOAK_GROWTH_LIMIT)
        leaking = [sample(tick, 100_000_000 + tick * 300) for tick in ticks]
        result = hardening.evaluate_soak("Assets/Scenes/Physics.scene", leaking)
        self.assertFalse(result.passed)
        spawning = [sample(tick, 100_000_000, entities=10 + tick // 1000) for tick in ticks]
        self.assertFalse(hardening.evaluate_soak("Assets/Scenes/Physics.scene", spawning).passed)
        self.assertFalse(hardening.evaluate_soak("Assets/Scenes/Physics.scene", flat[:10]).passed)

    def test_garbage_collected_and_small_counters_do_not_fail_without_a_leak(self) -> None:
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        # A Luau heap sawtooth between 1 and 2 MB, and an allocation count that wobbles by one: no leak.
        sawtooth = [sample(tick, 100_000_000, script_heap=1_000_000 + (tick % 1000) * 1000,
                           allocations=100 + (tick // 250) % 2) for tick in ticks]
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Scripting.scene", sawtooth)
        self.assertTrue(result.passed, result.failures)
        # A heap that only grows, never collected, is inconclusive, a failure; allocations climbing are a leak.
        rising = [sample(tick, 100_000_000, script_heap=1_000_000 + tick * 500) for tick in ticks]
        self.assertFalse(hardening.evaluate_soak("FeatureTest:Assets/Scenes/Scripting.scene", rising).passed)
        climbing = [sample(tick, 100_000_000, allocations=100 + tick // 500) for tick in ticks]
        self.assertFalse(hardening.evaluate_soak("FeatureTest:Assets/Scenes/Scripting.scene", climbing).passed)

    def test_a_long_cycle_collected_in_both_heap_windows_is_judged_by_its_floors(self) -> None:
        # Input.scene's former heap: a sawtooth whose cycle lasts about 3,800 ticks, collected at ticks 200, 4,000 and
        # 7,800 here, so both the reference window and the last quarter hold a collection. Its last 5 % sits higher in
        # its cycle than the 5 % after the half (the windows of the private memory rule), which is no leak: the
        # post-collection floors agree. A floor that rises with a leak still fails. At another phase the same cycle can
        # leave the last quarter without a collection (the next case).
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        long_cycle = [sample(tick, 100_000_000, script_heap=3_600_000 + ((tick - 4000) % 3800) * 500) for tick in ticks]
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Input.scene", long_cycle)
        self.assertTrue(result.passed, result.failures)
        rising = [sample(tick, 100_000_000, script_heap=3_600_000 + ((tick - 4000) % 3800) * 500 + tick * 1000)
                  for tick in ticks]
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Input.scene", rising)
        self.assertFalse(result.passed)
        self.assertIn("script heap's floor rose", result.failures[0])

    def test_a_cycle_longer_than_a_quarter_of_the_soak_can_be_inconclusive_until_a_longer_soak(self) -> None:
        # The same 3,800-tick sawtooth, collected at ticks 3,400 and 7,200: the next collection falls after tick 10,000,
        # so the last quarter of the default soak holds none and climbs 1.4 MB above the reference floor, which the
        # rule cannot tell from a leak. A cycle longer than about a quarter of the soak (2,750 ticks here: a collection
        # after tick 7,250 shows in the last quarter's first sample) can do this, depending only on its phase (the M15
        # fix review's P1). The failure names the longer soak that settles it, and over 20,000 ticks the same heap
        # collects in both windows and passes.
        def heap(tick: int) -> int:
            return 3_600_000 + ((tick - 3400) % 3800) * 500

        def soak(frames: int) -> list[hardening.SoakSample]:
            return [hardening.SoakSample(tick / frames, 100_000_000, 100_000_000, 10, 5, 0, heap(tick), 100)
                    for tick in range(0, frames + 1, hardening.SOAK_SAMPLE_INTERVAL)]

        subject = "FeatureTest:Assets/Scenes/Input.scene"
        result = hardening.evaluate_soak(subject, soak(hardening.SOAK_FRAMES))
        self.assertFalse(result.passed)
        self.assertEqual(len(result.failures), 1, result.failures)
        self.assertIn("script heap inconclusive: no collection in the last quarter", result.failures[0])
        self.assertIn(hardening.SOAK_LONGER_COMMAND, result.failures[0])
        self.assertIn("--soak-frames", hardening.SOAK_LONGER_COMMAND)
        result = hardening.evaluate_soak(subject, soak(2 * hardening.SOAK_FRAMES))
        self.assertTrue(result.passed, result.failures)

    def test_a_sawtooth_of_about_125_ticks_aliased_at_250_passes_when_its_heap_is_read_every_25_ticks(self) -> None:
        # Phase 12's landing (Docs/Decisions/0085-phase-12-setup.md, the landing's amendment; the lead's heap probe):
        # IslandStreaming.scene's Luau heap collects every 100 to 250 ticks (about 2.8 KB of the engine's dispatch
        # garbage a tick over an 846,083-byte floor), forced by its cycler's 125-tick period, so samples every 250 ticks
        # alias its sawtooth and their phase drifts slowly through it. Here a 126-tick cycle's sampled phase drifts back
        # 2 ticks a sample: just after a collection at tick 7,250 (the reference window's lowest trough is the floor),
        # then late in the cycle all through the last quarter, whose lowest trough lies 291,200 bytes above the floor,
        # so the 250-tick series fails the rule on phase alone, as the gate's soak of that scene did. Read every
        # SOAK_HEAP_SAMPLE_TICKS ticks, every cycle leaves a trough within one step of the floor, and the rule holds.
        self.assertEqual(hardening.SOAK_SAMPLE_INTERVAL % hardening.SOAK_HEAP_SAMPLE_TICKS, 0)
        self.assertLess(hardening.SOAK_HEAP_SAMPLE_TICKS * 2_800, hardening.SOAK_HEAP_TOLERANCE_BYTES)

        def heap(tick: int) -> int:
            return 846_083 + 2_800 * ((tick + 58) % 126)

        dense = dense_soak(heap)
        coarse = [dataclasses.replace(entry, script_heap_steps=()) for entry in dense]
        subject = "FeatureTest:Assets/Scenes/IslandStreaming.scene"
        aliased = hardening.evaluate_soak(subject, coarse)
        self.assertFalse(aliased.passed)
        self.assertEqual(len(aliased.failures), 1, aliased.failures)
        self.assertIn("script heap's floor rose", aliased.failures[0])
        self.assertIn("by 291200 bytes", aliased.failures[0])
        resolved = hardening.evaluate_soak(subject, dense)
        self.assertTrue(resolved.passed, resolved.failures)
        series = hardening.script_heap_series(dense)
        self.assertEqual(len(series), hardening.SOAK_FRAMES // hardening.SOAK_HEAP_SAMPLE_TICKS + 1)
        self.assertEqual(series, [(tick / hardening.SOAK_FRAMES, heap(tick))
                                  for tick in range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_HEAP_SAMPLE_TICKS)])
        self.assertIsNone(hardening.evaluate_script_heap(series))

    def test_a_rising_floor_under_a_fast_sawtooth_still_fails_when_its_heap_is_read_every_25_ticks(self) -> None:
        # The same 126-tick sawtooth over a floor that leaks 60 bytes a tick: read every SOAK_HEAP_SAMPLE_TICKS ticks,
        # the last quarter's lowest trough lies about 300 KB above the reference window's, a leak the denser series
        # still catches.
        def heap(tick: int) -> int:
            return 846_083 + 60 * tick + 2_800 * ((tick + 58) % 126)

        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/IslandStreaming.scene", dense_soak(heap))
        self.assertFalse(result.passed)
        self.assertEqual(len(result.failures), 1, result.failures)
        self.assertIn("script heap's floor rose", result.failures[0])

    def test_stream_c_leaking_callbacks_scene_fails_the_heap_rule(self) -> None:
        # Stream C's Callbacks.scene kept every per-tick journal entry: its heap's floor rose from 3.40 MB (lowest
        # trough of 0.25-0.75) to 5.87 MB (lowest trough of the last quarter) while the sawtooth's ceiling rose with it,
        # which the former rule (last quarter's minimum against the second quarter's maximum) let pass. Private memory,
        # the only other rule it broke, is not what fails it here.
        samples = recorded_soak("SoakStreamC.json")["FeatureTest:Assets/Scenes/Callbacks.scene"]
        flat_private = [dataclasses.replace(sample, private_bytes=300_000_000) for sample in samples]
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Callbacks.scene", flat_private)
        self.assertFalse(result.passed)
        self.assertEqual(len(result.failures), 1, result.failures)
        self.assertIn("script heap's floor rose", result.failures[0])
        self.assertIn("5871582 bytes", result.failures[0])
        self.assertIn("3398150 bytes", result.failures[0])
        heap = [(sample.position, sample.script_heap_bytes or 0) for sample in samples]
        self.assertEqual(hardening.evaluate_script_heap(heap), result.failures[0])

    def test_a_heap_that_never_collects_while_it_grows_is_inconclusive(self) -> None:
        # Stream C's Input.scene appended a reading every tick and never collected: 6.9 MB at a quarter, 26.8 MB at the
        # end, no trough anywhere.
        samples = recorded_soak("SoakStreamC.json")["FeatureTest:Assets/Scenes/Input.scene"]
        failure = hardening.evaluate_script_heap([(sample.position, sample.script_heap_bytes or 0)
                                                  for sample in samples])
        self.assertIn("script heap inconclusive: no collection in the last quarter", failure or "")

    def test_every_recorded_soak_that_does_not_leak_passes(self) -> None:
        # Every sawtooth of stream C's soak but the two leaking scenes, its script-less Physics.scene (a constant heap,
        # never collected), and the integration run's bounded Callbacks.scene and Input.scene.
        leaking = {"FeatureTest:Assets/Scenes/Callbacks.scene", "FeatureTest:Assets/Scenes/Input.scene"}
        subjects = [(f"SoakStreamC.json {name}", samples) for name, samples in recorded_soak("SoakStreamC.json").items()
                    if name not in leaking]
        subjects += [(f"SoakIntegration.json {name}", samples)
                     for name, samples in recorded_soak("SoakIntegration.json").items()]
        self.assertEqual(len(subjects), 11)
        for name, samples in subjects:
            with self.subTest(subject=name):
                result = hardening.evaluate_soak(name.split(" ", 1)[1], samples)
                self.assertTrue(result.passed, result.failures)

    def test_a_window_without_a_collection_passes_only_when_its_samples_bound_the_growth(self) -> None:
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)

        def heap(values: Callable[[int], int]) -> list[tuple[float, int]]:
            return [(tick / hardening.SOAK_FRAMES, values(tick)) for tick in ticks]

        floor = 1_000_000
        tolerance = hardening.soak_heap_tolerance(floor)
        self.assertEqual(tolerance, max(hardening.SOAK_HEAP_TOLERANCE_BYTES, floor // 10))
        # A 1,000-tick sawtooth whose floor rises within, then beyond, the tolerance.
        self.assertIsNone(hardening.evaluate_script_heap(heap(lambda tick: floor + (tick % 1000) * 1000
                                                              + (tolerance if tick >= 7500 else 0))))
        self.assertIn("floor rose", hardening.evaluate_script_heap(
            heap(lambda tick: floor + (tick % 1000) * 1000 + (tolerance + 1 if tick >= 7500 else 0))) or "")
        # The last collection at tick 7,000: a last quarter that only climbs passes while its highest sample stays
        # within the tolerance of the reference floor, and is inconclusive beyond it.
        self.assertIsNone(hardening.evaluate_script_heap(
            heap(lambda tick: floor + (tick % 1000) * 100 if tick < 7000 else floor + (tick - 7000) * 30)))
        climbing = hardening.evaluate_script_heap(
            heap(lambda tick: floor + (tick % 1000) * 100 if tick < 7000 else floor + (tick - 7000) * 100)) or ""
        self.assertIn("inconclusive: no collection in the last quarter", climbing)
        self.assertIn(hardening.SOAK_LONGER_COMMAND, climbing)
        # A collection only in the last quarter leaves no reference floor.
        late = hardening.evaluate_script_heap(heap(lambda tick: floor + tick * 100 if tick < 8000 else floor)) or ""
        self.assertIn("inconclusive: no collection in the reference window", late)
        self.assertIn(hardening.SOAK_LONGER_COMMAND, late)
        # Without any collection the heap only grew by allocation: within the tolerance (a constant heap) it passes.
        self.assertIsNone(hardening.evaluate_script_heap(heap(lambda tick: 324_112)))
        self.assertIsNone(hardening.evaluate_script_heap(heap(lambda tick: floor + tick * 10)))
        self.assertIn("with no collection since", hardening.evaluate_script_heap(
            heap(lambda tick: floor + tick * 100)) or "")

    def test_a_private_step_beside_a_flat_process_heap_passes_with_a_warning(self) -> None:
        # ADR 0036, "The soak": the NVIDIA driver's one-off background compilation commits about 12 MiB of its own heaps
        # at a moment the driver picks. An editor subject's memory rule measures the C runtime's heap, outside those
        # heaps, so a private step after the baseline window fails nothing and is a warning naming its windows.
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        stepped = [sample(tick, 350_000_000 + (12 << 20 if tick >= 7000 else 0), heap=200_000_000 + tick % 3)
                   for tick in ticks]
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/SceneLoadB.scene", stepped)
        self.assertTrue(result.passed, result.failures)
        self.assertEqual(result.measure, hardening.SOAK_MEASURE_HEAP)
        self.assertLess(result.growth, hardening.SOAK_GROWTH_LIMIT)
        self.assertGreaterEqual(result.private_growth, hardening.SOAK_GROWTH_LIMIT)
        self.assertEqual(len(result.warnings), 1, result.warnings)
        for text in (f"private memory grew {result.private_growth * 100:.2f} %", "350000000 bytes in 0.50-0.55",
                     f"{350_000_000 + (12 << 20)} bytes in 0.95-1.00", "warns at 1 % or more"):
            self.assertIn(text, result.warnings[0])
        self.assertNotIn("the limit is", result.warnings[0])  # a passing subject broke no limit
        # A private growth below the limit warns of nothing.
        flat = [sample(tick, 350_000_000, heap=200_000_000) for tick in ticks]
        self.assertEqual(hardening.evaluate_soak("FeatureTest:Assets/Scenes/SceneLoadB.scene", flat).warnings, ())

    def test_process_heap_growth_is_bounded_by_one_percent_of_the_baseline_private_bytes(self) -> None:
        # ADR 0036, "The soak" (A-prime): the heap's growth in bytes must stay below 1 % of the subject's baseline
        # private bytes, the absolute bound the private memory rule had (3,600,000 bytes here), whatever the heap's
        # own size, so a first-party leak fails as it did.
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        for grown, passes in ((3_599_000, True), (3_600_000, False), (3_601_000, False)):
            with self.subTest(grown=grown):
                samples = [sample(tick, 360_000_000, heap=120_000_000 + (grown if tick >= 9500 else 0))
                           for tick in ticks]
                result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Physics.scene", samples)
                self.assertEqual(result.passed, passes, result.failures)
                self.assertEqual(result.measure, hardening.SOAK_MEASURE_HEAP)
                self.assertAlmostEqual(result.growth, grown / 360_000_000)
                self.assertEqual(result.warnings, ())  # the private bytes stayed flat
                if not passes:
                    self.assertEqual(len(result.failures), 1, result.failures)
                    for text in (f"process heap grew {grown} bytes", "baseline median 120000000 bytes in 0.50-0.55",
                                 f"final maximum {120_000_000 + grown} bytes in 0.95-1.00",
                                 "the bound is < 3600000 bytes", "the baseline median private memory, 360000000 bytes"):
                        self.assertIn(text, result.failures[0])

    def test_a_process_heap_growth_above_one_percent_of_the_heap_within_the_bound_passes(self) -> None:
        # M25's second targeted soak of Physics2D.scene: the NVIDIA driver's compilation at 0.65 committed 15.3 MB of
        # private memory and 1.66 MB of the process heap, 1.16 % of the heap but 0.42 % of the baseline private bytes.
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        samples = [sample(tick, 396_075_008 + (15_308_800 if tick >= 6500 else 0),
                          heap=143_613_952 + (1_662_976 if tick >= 6500 else 0)) for tick in ticks]
        self.assertGreater(1_662_976 / 143_613_952, hardening.SOAK_GROWTH_LIMIT)
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Physics2D.scene", samples)
        self.assertTrue(result.passed, result.failures)
        self.assertEqual(result.measure, hardening.SOAK_MEASURE_HEAP)
        self.assertAlmostEqual(result.growth, 1_662_976 / 396_075_008)
        self.assertEqual(len(result.warnings), 1, result.warnings)
        self.assertIn("private memory grew", result.warnings[0])

    def test_a_heap_measured_subject_without_baseline_private_bytes_fails(self) -> None:
        # The heap's bound derives from the baseline private bytes, so a baseline of 0 fails the subject, naming it,
        # rather than divide by zero or pass unbounded.
        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Physics.scene",
                                         [sample(tick, 0, heap=120_000_000) for tick in ticks])
        self.assertFalse(result.passed)
        self.assertEqual(result.measure, hardening.SOAK_MEASURE_HEAP)
        self.assertIn("the baseline window's private memory is 0 bytes", result.failures[0])

    def test_a_subject_without_the_process_heap_keeps_the_private_memory_rule(self) -> None:
        # The Runtime soak samples only its process's memory from outside, and an editor without the heap measure (a
        # POSIX host, where it is Unsupported) reports none: their memory rule still measures private bytes.
        runtime = [hardening.SoakSample(index / 100, 80_000_000 + (2 << 20 if index >= 70 else 0), 90_000_000)
                   for index in range(101)]
        result = hardening.evaluate_soak("Runtime:FeatureTest", runtime)
        self.assertFalse(result.passed)
        self.assertEqual(result.measure, hardening.SOAK_MEASURE_PRIVATE)
        self.assertIn("private memory grew", result.failures[0])
        self.assertIn("the limit is < 1 %", result.failures[0])
        self.assertEqual(result.growth, result.private_growth)
        self.assertEqual(result.warnings, ())

    def test_a_subject_with_the_process_heap_in_only_some_samples_fails_naming_them(self) -> None:
        # The memory rule measures one thing per subject: a heap value missing from some samples (a stats.get that
        # reported it unavailable part of the way) fails the subject rather than mix two measures or drop samples,
        # and the subject's growth is then its private growth.
        ticks = list(range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL))
        mixed = [sample(tick, 350_000_000, heap=200_000_000 if index % 2 == 0 else None)
                 for index, tick in enumerate(ticks)]
        result = hardening.evaluate_soak("FeatureTest:Assets/Scenes/Input.scene", mixed)
        self.assertFalse(result.passed)
        self.assertEqual(result.measure, hardening.SOAK_MEASURE_PRIVATE)
        self.assertEqual(len(result.failures), 1, result.failures)
        self.assertIn(f"the process heap was measured in {(len(ticks) + 1) // 2} of {len(ticks)} sample(s)",
                      result.failures[0])

    def test_the_runtime_soak_has_only_memory_samples(self) -> None:
        samples = [hardening.SoakSample(index / 100, 80_000_000, 90_000_000) for index in range(101)]
        result = hardening.evaluate_soak("Runtime:FeatureTest", samples)
        self.assertTrue(result.passed, result.failures)
        zero = [hardening.SoakSample(index / 100, 0, 0) for index in range(101)]
        self.assertFalse(hardening.evaluate_soak("Runtime:FeatureTest", zero).passed)

    def test_process_memory_of_this_process(self) -> None:
        memory = process.query_process_memory(os.getpid())
        self.assertGreater(memory.private_bytes, 0)
        self.assertGreater(memory.resident_bytes, 0)
        self.assertGreaterEqual(memory.peak_resident_bytes, memory.resident_bytes)

    def test_process_memory_of_an_exited_process_is_a_lookup_error(self) -> None:
        # The Popen object keeps its process handle open, so on Windows the exited child's id cannot be given to another
        # process before the query; elsewhere ids are handed out in sequence, so the reaped id is not reused at once.
        child = subprocess.Popen([sys.executable, "-c", "pass"])
        self.assertEqual(child.wait(timeout=60), 0)
        with self.assertRaises(ProcessLookupError):
            process.query_process_memory(child.pid)
        with self.assertRaises(ProcessLookupError):
            process.query_process_memory(0)

    def test_the_report_lists_every_subject_with_its_samples(self) -> None:
        samples = {"Runtime:FeatureTest": [hardening.SoakSample(index / 100, 80_000_000, 90_000_000)
                                           for index in range(101)]}
        result = hardening.evaluate_soak("Runtime:FeatureTest", samples["Runtime:FeatureTest"])
        report = hardening.soak_report([result], samples)
        self.assertEqual((report["Format"], report["Version"], report["Frames"]), ("SoakReport", 3, 10_000))
        subject = report["Subjects"][0]
        self.assertEqual((subject["Subject"], subject["Passed"], subject["Failures"], subject["Warnings"]),
                         ("Runtime:FeatureTest", True, [], []))
        self.assertEqual((subject["Measure"], subject["Growth"], subject["PrivateGrowth"]), ("private", 0.0, 0.0))
        self.assertEqual(len(subject["Samples"]), 101)
        self.assertIsNone(subject["Samples"][0]["entities"])
        self.assertIsNone(subject["Samples"][0]["heap_committed_bytes"])
        self.assertEqual(subject["HeapSamples"], [])  # the Runtime soak reads no script heap
        json.dumps(report)  # the report is plain JSON
        self.assertEqual(hardening.soak_report([result], samples, 20_000)["Frames"], 20_000)

    def test_the_report_records_an_editor_subjects_script_heap_series_beside_its_samples(self) -> None:
        # Version 3 (phase 12's landing): each subject's HeapSamples, the script heap series its rule read, every
        # SOAK_HEAP_SAMPLE_TICKS in an editor soak; its samples keep version 2's fields, so a reader that builds
        # SoakSample(**sample) reads either version, and the recorded soaks of Tests/Data/Hardening (version 2) load.
        subject_name = "FeatureTest:Assets/Scenes/IslandStreaming.scene"
        samples = {subject_name: dense_soak(lambda tick: 846_083 + 2_800 * ((tick + 58) % 126))}
        result = hardening.evaluate_soak(subject_name, samples[subject_name])
        report = json.loads(json.dumps(hardening.soak_report([result], samples)))
        subject = report["Subjects"][0]
        self.assertEqual(subject["HeapSamples"], [[position, value] for position, value
                                                  in hardening.script_heap_series(samples[subject_name])])
        self.assertEqual(len(subject["HeapSamples"]), hardening.SOAK_FRAMES // hardening.SOAK_HEAP_SAMPLE_TICKS + 1)
        self.assertEqual(len(subject["Samples"]), hardening.SOAK_FRAMES // hardening.SOAK_SAMPLE_INTERVAL + 1)
        self.assertNotIn("script_heap_steps", subject["Samples"][1])
        read = [hardening.SoakSample(**entry) for entry in subject["Samples"]]
        self.assertEqual(read, [dataclasses.replace(entry, script_heap_steps=()) for entry in samples[subject_name]])
        self.assertTrue(recorded_soak("SoakStreamC.json"))


def quiet_parse(parse: object, argv: list[str]) -> argparse.Namespace:
    """Calls an argparse-based parse_arguments, keeping its usage text out of the test output."""
    with contextlib.redirect_stderr(io.StringIO()):
        return parse(argv)  # type: ignore[operator]


class HardeningScriptTests(unittest.TestCase):
    def test_the_steps_run_in_the_stage_order(self) -> None:
        self.assertEqual(hardening_script.STEPS, ("perf", "soak", "asan-generate", "asan-build", "asan-unit",
                                                  "asan-feature", "debug-heap", "fuzz"))
        # CI.py's hardening stage runs the same steps (ADR 0028's phase-1 ledger: the debug-heap GPU step after
        # asan-feature, before fuzz).
        self.assertEqual(ci_script.HARDENING_STEPS, hardening_script.STEPS)
        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "fuzz,soak"])
        self.assertEqual(arguments.steps, ["soak", "fuzz"])
        for argv in (["--steps", "lint"], ["--fuzz-processes", "0"], ["--fuzz-processes", "33"], ["--jobs", "0"],
                     ["--debug-heap-runs", "0"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit):
                quiet_parse(hardening_script.parse_arguments, argv)

    def test_a_failed_step_stops_the_stage_and_names_the_failure(self) -> None:
        ran: list[str] = []

        def fake(key: str, status: Status,
                 exit_code: int | None = None) -> Callable[[argparse.Namespace, object], Step]:
            def step(_arguments: argparse.Namespace, _console: object) -> Step:
                ran.append(key)
                return Step(hardening_script.STEP_NAMES[key], status, f"{key} {status.value}", exit_code=exit_code)
            return step

        fakes = {"asan-generate": fake("asan-generate", Status.PASSED),
                 "asan-build": fake("asan-build", Status.FAILED, hardening_script.EXIT_INIT_FAILED),
                 "asan-unit": fake("asan-unit", Status.PASSED)}
        original = dict(hardening_script.STEP_FUNCTIONS)
        hardening_script.STEP_FUNCTIONS.update(fakes)
        try:
            output = io.StringIO()
            with contextlib.redirect_stdout(output), contextlib.redirect_stderr(io.StringIO()):
                exit_code = hardening_script.main(["--steps", "asan-generate,asan-build,asan-unit", "--json"])
        finally:
            hardening_script.STEP_FUNCTIONS.clear()
            hardening_script.STEP_FUNCTIONS.update(original)
        self.assertEqual(ran, ["asan-generate", "asan-build"])
        self.assertEqual(exit_code, hardening_script.EXIT_INIT_FAILED)
        document = json.loads(output.getvalue())
        self.assertFalse(document["success"])
        self.assertEqual([step["status"] for step in document["steps"]], ["passed", "failed", "not-run"])
        self.assertEqual(document["steps"][2]["detail"], "asan build failed")

    def test_the_perf_capture_runs_perf_py_and_only_a_capture_that_cannot_run_fails(self) -> None:
        # Stream D's Scripts/Perf.py (ADR 0024 decision 16) through its documented interface: --config Release --json
        # [--gpu-optional], a document {"success", "exitCode", "steps": [...]}; an over-budget metric is a warning step.
        fake = ("import json, sys\n"
                "status, code = '{status}', {code}\n"
                "print(json.dumps({{'success': code == 0, 'exitCode': code, 'steps': [{{'name': "
                "'perf capture (Release)', 'status': status, 'detail': ' '.join(sys.argv[1:])}}]}}))\n"
                "sys.exit(code)\n")
        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "perf", "--gpu-optional"])
        original = hardening_script.SCRIPTS
        with tempfile.TemporaryDirectory(prefix="Perf-") as directory, contextlib.redirect_stderr(io.StringIO()):
            hardening_script.SCRIPTS = Path(directory)
            try:
                console = hardening_script.Console(True)
                missing = hardening_script.step_perf(arguments, console)
                self.assertEqual(missing.status, Status.NOT_AVAILABLE)
                script = Path(directory) / "Perf.py"
                script.write_text(fake.format(status="warning", code=0), encoding="utf-8")
                warned = hardening_script.step_perf(arguments, console)
                self.assertEqual(warned.status, Status.WARNING)
                self.assertEqual(warned.detail, "--config Release --json --gpu-optional")
                script.write_text(fake.format(status="passed", code=0), encoding="utf-8")
                self.assertEqual(hardening_script.step_perf(arguments, console).status, Status.PASSED)
                script.write_text(fake.format(status="failed", code=3), encoding="utf-8")
                failed = hardening_script.step_perf(arguments, console)
                self.assertEqual(failed.status, Status.FAILED)
                self.assertEqual(failed.exit_code, hardening_script.EXIT_INIT_FAILED)
            finally:
                hardening_script.SCRIPTS = original

    def test_a_shard_report_gives_each_case_its_time_and_its_failures(self) -> None:
        with tempfile.TemporaryDirectory(prefix="FuzzShard-") as directory:
            junit = Path(directory) / "Shard0.xml"
            junit.write_text(
                '<?xml version="1.0"?><testsuites><testsuite name="Tests">'
                '<testcase name="PakReader: fuzz" time="1.5"/>'
                '<testcase name="ZipReader: fuzz" time="0.25">'
                '<failure message="CHECK( ok ) is NOT correct!"/></testcase>'
                '</testsuite></testsuites>', encoding="utf-8")
            self.assertEqual(hardening_script.case_seconds(junit), {"PakReader: fuzz": 1.5, "ZipReader: fuzz": 0.25})
            self.assertEqual(hardening_script.junit_failures(junit), ["ZipReader: fuzz: CHECK( ok ) is NOT correct!"])
            self.assertEqual(hardening_script.case_seconds(Path(directory) / "Missing.xml"), {})


class FakeClock:
    """A monotonic clock the fake editor advances."""

    def __init__(self) -> None:
        self.now = 0.0

    def __call__(self) -> float:
        return self.now


class FakeEngineError(Exception):
    pass


class FakeClient:
    """An engine client whose play.step takes `step_seconds` of the fake clock per SOAK_SAMPLE_INTERVAL ticks it runs
    (the soak steps SOAK_HEAP_SAMPLE_TICKS at a time); a call whose timeout is shorter than its cost uses up the timeout
    and raises TimeoutError, as engine_client does. Its script.errors reports an empty error
    stream (ScriptErrorClient serves one with errors), which the soak reads before play.start and after its last step
    (Docs/Decisions/0027-m17-contract.md decision 4, B4); its stats.get reports the scene and game views rendered, as
    the soak's --headless-game-view editor does (Docs/Decisions/0030-m19-contract.md decision 11)."""

    def __init__(self, clock: FakeClock, step_seconds: float) -> None:
        self.clock = clock
        self.step_seconds = step_seconds
        self.calls: list[tuple[str, float]] = []

    def __enter__(self) -> FakeClient:
        return self

    def __exit__(self, *exception: object) -> None:
        return None

    def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
        self.calls.append((method, timeout))
        ticks = (params or {}).get("ticks", hardening.SOAK_SAMPLE_INTERVAL)
        cost = self.step_seconds * ticks / hardening.SOAK_SAMPLE_INTERVAL if method == "play.step" else 0.0
        if cost > timeout:
            self.clock.now += timeout
            raise TimeoutError(f"no message from the editor within {timeout:.1f} s")
        self.clock.now += cost
        if method == "script.errors":
            return {"errors": [], "nextCursor": "0", "evicted": False}
        return {"entities": 3, "bodies": 1, "voices": 0, "scriptHeapBytes": 500_000, "memoryAllocationCount": 9,
                "views": [{"name": "scene", "available": True, "width": 983, "height": 446},
                          {"name": "game", "available": True, "width": 1600, "height": 900}]}


class FakeEditorProcess:
    def __init__(self, client: FakeClient) -> None:
        self.client = client
        self.process = types.SimpleNamespace(pid=4242)
        self.killed = False

    def connect(self, client_name: str, call_log: object) -> FakeClient:
        return self.client

    def wait(self, timeout: float) -> int:
        return 0

    def kill(self) -> None:
        self.killed = True

    def output(self) -> str:
        return ""


class ScriptErrorClient(FakeClient):
    """A FakeClient that serves script.errors as the editor does (ScriptMethods.cpp over ScriptErrorStream,
    ScriptError.cpp). The editor's stream already holds three distinct errors (ids 1 to 3, raised before the soak takes
    its cursor). `error`, one error or a list of them, is added in order when the method `raised_by` is first called
    (play.start for an OnStart error, play.step for one raised while the soak plays); each one added takes the next id
    with count 1, unless the stream holds an error with the same script, jsonPointer, line and message, which it
    replaces at the end with the new id, its own tick and that error's count + 1 (a repeated error moves to its latest
    occurrence). The stream keeps the MAX_ENTRIES distinct errors with the latest occurrences, evicting the oldest.
    Since "end" returns no entry and the current cursor; a decimal since (or none, read as 0) returns the entries with a
    larger id, at most `limit`, with the last one's id as nextCursor, and evicted true when an error whose latest
    occurrence was newer than since has been evicted. Like the editor, it refuses with an EngineError a since that is
    neither empty, "end" nor a decimal cursor, and a limit outside 1 to 1000 (100 when absent), so a page the editor
    would refuse fails the soak here too. Each entry carries the editor's fields, the entity {id, name, path} included
    (ScriptMethods.cpp fills its id and name; its path stays empty), so a page has the editor's size, and every result
    goes through the Dispatcher's bounded output as a socket client's does (respond: over 48 KB it is offloaded to a
    file in `offload_directory`). It records the since of every script.errors call and the files it offloaded."""

    MAX_ENTRIES = 256  # MaxScriptErrorEntries, ScriptLimits.h
    OFFLOAD_THRESHOLD_BYTES = 48 * 1024  # DefaultOffloadThresholdBytes, ResultOffload.h
    SUMMARY_VERBATIM_BYTES = 512  # MaxOffloadSummaryVerbatimBytes, ResultOffload.h
    ENTITY = {"id": "5c1e9a77d0f4b312", "name": "Board", "path": ""}

    def __init__(self, clock: FakeClock, error: dict[str, Any] | list[dict[str, Any]] | None,
                 raised_by: str = "play.step", offload_directory: Path | None = None) -> None:
        super().__init__(clock, step_seconds=0.0)
        self.errors = [] if error is None else error if isinstance(error, list) else [error]
        self.raised_by = raised_by
        self.offload_directory = offload_directory
        self.offloaded: list[Path] = []
        self.stream: list[dict[str, Any]] = []
        self.cursor = 0
        self.evicted_through = 0
        for line in (1, 2, 3):
            self.add({"kind": "runtime", "script": "Assets/Scripts/Menu.luau", "line": line, "column": 1,
                      "message": "an error raised before the soak", "callback": "", "tick": 0, "traceback": [],
                      "jsonPointer": ""})
        self.raised = False
        self.since: list[str] = []

    def add(self, error: dict[str, Any]) -> None:
        """ScriptErrorStream::Add: the error with the next id and its count, replacing the same error or evicting the
        error whose latest occurrence is the oldest when the stream is full."""
        self.cursor += 1
        added = {"entity": self.ENTITY, **error, "id": self.cursor, "count": 1}
        key = ("script", "jsonPointer", "line", "message")
        previous = next((entry for entry in self.stream if all(entry[k] == added[k] for k in key)), None)
        if previous is not None:
            added["count"] = previous["count"] + 1
            self.stream.remove(previous)
        elif len(self.stream) == self.MAX_ENTRIES:
            self.evicted_through = self.stream.pop(0)["id"]
        self.stream.append(added)

    def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
        if method != "script.errors":
            if method == self.raised_by and not self.raised:
                self.raised = True
                for error in self.errors:
                    self.add(error)
            return super().call(method, params, timeout)
        self.calls.append((method, timeout))
        since = str((params or {}).get("since", ""))
        self.since.append(since)
        if since not in ("", "end") and not (since.isascii() and since.isdecimal()):
            raise FakeEngineError("expected an unsigned decimal cursor or end")
        limit = (params or {}).get("limit", 100)
        if not isinstance(limit, int) or isinstance(limit, bool) or not 1 <= limit <= 1000:
            raise FakeEngineError("limit must be from 1 to 1000")
        if since == "end":
            return self.respond({"errors": [], "nextCursor": str(self.cursor), "evicted": False})
        after = int(since) if since else 0
        page = [entry for entry in self.stream if entry["id"] > after][:limit]
        return self.respond({"errors": page, "nextCursor": str(page[-1]["id"] if page else after),
                             "evicted": self.evicted_through > after})

    def respond(self, result: dict[str, Any]) -> dict[str, Any]:
        """The Dispatcher's bounded output for a client with offloading on, as every socket client has (§13.4,
        Dispatcher.cpp, ResultOffload.h): a result whose minified JSON is over OFFLOAD_THRESHOLD_BYTES is written,
        indented, to a new file in the offload directory, and the response carries {path, truncated: true, summary}
        instead, the summary repeating each member whose minified JSON is at most SUMMARY_VERBATIM_BYTES and giving the
        type and count of a longer array (MakeOffloadSummary). A result to offload without an offload directory is an
        AssertionError, which no soak catches, so a test whose pages grow past the limit cannot skip the offload."""
        def minified_size(value: Any) -> int:
            return len(json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode("utf-8"))

        if minified_size(result) <= self.OFFLOAD_THRESHOLD_BYTES:
            return result
        if self.offload_directory is None:
            raise AssertionError(f"a {minified_size(result)}-byte script.errors result needs an offload directory")
        self.offload_directory.mkdir(parents=True, exist_ok=True)
        path = self.offload_directory / f"4242-1791244800-{len(self.offloaded) + 1:08d}.json"
        path.write_text(json.dumps(result, ensure_ascii=False, indent="\t"), encoding="utf-8")
        self.offloaded.append(path)
        summary = {name: value if minified_size(value) <= self.SUMMARY_VERBATIM_BYTES
                   else {"type": "array", "count": len(value)} for name, value in result.items()}
        return {"path": str(path), "truncated": True, "summary": summary}


class FailingScriptErrorClient(ScriptErrorClient):
    """A ScriptErrorClient whose script.errors fails with an EngineError for the since `failing` (recorded like the
    others), as a host without a script error service answers (Unsupported); the calls with any other since are
    served, so a failure on the page after one that returned errors is reachable."""

    def __init__(self, clock: FakeClock, error: dict[str, Any] | None, failing: str) -> None:
        super().__init__(clock, error)
        self.failing = failing

    def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
        if method == "script.errors" and str((params or {}).get("since", "")) == self.failing:
            self.calls.append((method, timeout))
            self.since.append(self.failing)
            raise FakeEngineError("no script error service")
        return super().call(method, params, timeout)


class EndingScriptErrorClient(ScriptErrorClient):
    """A ScriptErrorClient whose method `raised_by` fails with an EngineError the first time it is called, after the
    error it raises has joined the stream (play.start refusing after an OnStart error, or play.step after an error
    raised while playing), so the soak ends early with that error and must still read the script errors."""

    def __init__(self, clock: FakeClock, error: dict[str, Any] | None, raised_by: str) -> None:
        super().__init__(clock, error, raised_by)
        self.failed = False

    def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
        result = super().call(method, params, timeout)
        if method == self.raised_by and not self.failed:
            self.failed = True
            raise FakeEngineError("the play session stopped")
        return result


class CannedScriptErrorClient(ScriptErrorClient):
    """A ScriptErrorClient whose script.errors returns `answers[since]` for the since values it lists (recorded like the
    others), the malformed results and stuck pages a misbehaving editor could give; any other since is served. More
    than MAX_READS script.errors calls is an AssertionError, which no soak catches, so a reading loop that never ends
    fails the test instead of hanging it."""

    MAX_READS = 10

    def __init__(self, clock: FakeClock, error: dict[str, Any] | None, answers: dict[str, Any]) -> None:
        super().__init__(clock, error)
        self.answers = answers

    def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
        if method != "script.errors":
            return super().call(method, params, timeout)
        if len(self.since) >= self.MAX_READS:
            raise AssertionError(f"script.errors was called more than {self.MAX_READS} times: {self.since}")
        since = str((params or {}).get("since", ""))
        if since not in self.answers:
            return super().call(method, params, timeout)
        self.calls.append((method, timeout))
        self.since.append(since)
        return self.answers[since]


class DamagedOffloadScriptErrorClient(ScriptErrorClient):
    """A ScriptErrorClient that damages each file it offloads before answering with it, as a file removed or cut short
    before the soak reads it leaves it: `damage` "missing" removes it, "not JSON" cuts it short and "not an object"
    replaces it with a JSON array."""

    def __init__(self, clock: FakeClock, error: list[dict[str, Any]], offload_directory: Path, damage: str) -> None:
        super().__init__(clock, error, offload_directory=offload_directory)
        self.damage = damage

    def respond(self, result: dict[str, Any]) -> dict[str, Any]:
        response = super().respond(result)
        if response.get("truncated") is True:
            path = Path(response["path"])
            if self.damage == "missing":
                path.unlink()
            else:
                path.write_text('{"errors": [' if self.damage == "not JSON" else "[]", encoding="utf-8")
        return response


def distinct_errors(count: int) -> list[dict[str, Any]]:
    """`count` distinct short runtime errors of Assets/Scripts/Game.luau, lines 100 onwards at ticks 10 onwards, for a
    ScriptErrorClient to raise."""
    return [{"kind": "runtime", "script": "Assets/Scripts/Game.luau", "line": 100 + index, "column": 9,
             "message": f"attempt to index nil (line {100 + index})", "callback": "OnFixedUpdate", "tick": 10 + index,
             "traceback": [], "jsonPointer": ""} for index in range(count)]


def fake_engine_client(editor_process: FakeEditorProcess) -> types.SimpleNamespace:
    """The engine_client module as the soak uses it, around `editor_process`: its exceptions (the real ProtocolError,
    which the real load_offloaded raises for a file that is not an object) and the real load_offloaded, which reads an
    offloaded result's file (§13.4)."""
    return types.SimpleNamespace(EngineError=FakeEngineError, ConnectionClosed=ConnectionError,
                                 ProtocolError=engine_client.ProtocolError, CallLog=lambda path: None,
                                 launch_editor=lambda *arguments, **options: editor_process,
                                 load_offloaded=engine_client.load_offloaded)


def flat_samples() -> list[hardening.SoakSample]:
    return [sample(tick, 100_000_000) for tick in range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)]


class SoakDeadlineTests(unittest.TestCase):
    """The soak step's one deadline over its editor and Runtime halves, and its reports on every way out."""

    def setUp(self) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="SoakStep-")).resolve()
        self.addCleanup(shutil.rmtree, self.directory, ignore_errors=True)
        silence = contextlib.redirect_stderr(io.StringIO())
        silence.__enter__()
        self.addCleanup(silence.__exit__, None, None, None)
        self.console = hardening_script.Console(True)
        memory = process.ProcessMemory(100_000_000, 90_000_000, 95_000_000)
        patcher = mock.patch.object(hardening_script.process_lib, "query_process_memory", return_value=memory)
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_every_editor_call_waits_at_most_what_is_left_of_the_step(self) -> None:
        # 480 s per 250 ticks, 48 s a 25-tick step: twenty steps take 960 s, and the 21st, with 40 s left, times out.
        clock = FakeClock()
        client = FakeClient(clock, step_seconds=480.0)
        editor = FakeEditorProcess(client)
        deadline = hardening_script.SoakDeadline(1000.0, clock)
        samples, errors = hardening_script.soak_editor_scene(fake_engine_client(editor), self.directory / "Editor",
                                                             self.directory / "P.eproj", "Assets/Scenes/A.scene",
                                                             self.directory / "UserData", self.console, deadline)
        steps = [timeout for method, timeout in client.calls if method == "play.step"]
        self.assertEqual(steps, [min(600.0, 1000.0 - 48.0 * index) for index in range(21)])  # 600 s, then what is left
        self.assertEqual(steps[-1], 40.0)
        self.assertEqual(len(samples), 3)  # the start and two samples, at ticks 250 and 500
        self.assertEqual(len(errors), 1)
        self.assertIn("deadline passed after tick 500", errors[0])
        self.assertTrue(editor.killed)
        self.assertTrue(all(timeout <= hardening_script.SOAK_CALL_TIMEOUT_SECONDS for _, timeout in client.calls))

    def test_a_soak_subject_whose_scripts_raise_an_error_fails(self) -> None:
        # ADR 0027 decision 4, B4 (M17 gameplay map GDF-11): play.step keeps ticking through a non-fatal script error
        # (the editor only disables the faulting instance), so the soak passed a scene whose game had stopped with an
        # error at top-out. The soak takes script.errors' cursor after scene.open and before play.start, so an error
        # in OnStart (which play.start runs) counts, and reads from that cursor after its last step, following
        # nextCursor until a page is empty: a new error adds one line counting them and naming the earliest listed
        # error, at its latest tick and count, to the subject's errors, which fails the subject. Errors from before the
        # cursor never count.
        late = {"kind": "runtime", "script": "Assets/Scripts/Game.luau", "line": 42, "column": 9,
                "message": "attempt to index nil with 'Transform'", "callback": "OnFixedUpdate", "tick": 6012,
                "count": 1, "traceback": [], "jsonPointer": ""}
        start = {**late, "line": 17, "message": "attempt to call a nil value (field 'Instantiate')",
                 "callback": "OnStart", "tick": 0}
        for name, error, raised_by in (("none", None, "play.step"), ("while playing", late, "play.step"),
                                       ("in OnStart", start, "play.start")):
            with self.subTest(error=name):
                clock = FakeClock()
                client = ScriptErrorClient(clock, error, raised_by)
                editor = FakeEditorProcess(client)
                deadline = hardening_script.SoakDeadline(1000.0, clock)
                samples, errors = hardening_script.soak_editor_scene(
                    fake_engine_client(editor), self.directory / "Editor", self.directory / "P.eproj",
                    "Assets/Scenes/Main.scene", self.directory / "UserData", self.console, deadline)
                # Every step ran either way: the error does not end the soak early, it fails the subject after it.
                self.assertEqual(len(samples), hardening.SOAK_FRAMES // hardening_script.SOAK_SAMPLE_TICKS + 1)
                methods = [method for method, _ in client.calls]
                self.assertLess(methods.index("scene.open"), methods.index("script.errors"))
                self.assertLess(methods.index("script.errors"), methods.index("play.start"))
                if error is None:
                    self.assertEqual(client.since, ["end", "3"])
                    self.assertEqual(errors, [])
                    continue
                self.assertEqual(client.since, ["end", "3", "4"])
                self.assertEqual(len(errors), 1, errors)
                for text in ("1 new script error(s) during the soak; the earliest listed: ",
                             f"{error['script']}:{error['line']}", error["message"],
                             f"(latest at tick {error['tick']}, 1 occurrence(s))"):
                    self.assertIn(text, errors[0])
                self.assertNotIn("an error raised before the soak", errors[0])
                subject = hardening_script.SoakSubject("Tetris:Assets/Scenes/Main.scene", "test",
                                                       lambda limit: (samples, errors))
                outcome = hardening_script.run_soak_subjects([subject], deadline, self.console,
                                                             self.directory / "Soak.json",
                                                             self.directory / "Soak-Release.xml")
                self.assertFalse(outcome.results[0].passed)
                self.assertIn(error["message"], outcome.results[0].failures[0])

    def test_a_soak_subject_whose_game_view_does_not_render_fails(self) -> None:
        # Docs/Decisions/0030-m19-contract.md decision 11 (R-SOAK; ADR 0027 friction F08): the editor soak starts its
        # editor with --headless-game-view, so the game camera's passes and post-processing run while the scene plays,
        # and a subject whose stats.get reports no rendered game view fails, naming the tick.
        game = {"name": "game", "available": True, "width": 1600, "height": 900}
        scene = {"name": "scene", "available": True, "width": 983, "height": 446}
        self.assertEqual(hardening.soak_game_view_errors({"views": [scene, game]}, 250), [])
        hidden = hardening.soak_game_view_errors({"views": [scene, {"name": "game", "available": False, "width": 0,
                                                                       "height": 0}]}, 250)
        self.assertEqual(len(hidden), 1)
        self.assertIn("the game view did not render at tick 250", hidden[0])
        self.assertIn(hardening.SOAK_EDITOR_GAME_VIEW_OPTION, hidden[0])
        self.assertEqual(len(hardening.soak_game_view_errors({"views": [scene]}, 500)), 1)

        class HiddenGameClient(FakeClient):
            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                result = super().call(method, params, timeout)
                if method == "stats.get":
                    result = {**result, "views": [scene, {"name": "game", "available": False, "width": 0, "height": 0}]}
                return result

        for name, client_type in (("rendered", None), ("hidden", HiddenGameClient)):
            with self.subTest(game_view=name):
                clock = FakeClock()
                client = FakeClient(clock, 0.0) if client_type is None else client_type(clock, 0.0)
                if client_type is None:
                    original = client.call

                    def rendered(method: str, params: dict[str, Any], timeout: float,
                                 original: Callable[..., dict[str, Any]] = original) -> dict[str, Any]:
                        result = original(method, params, timeout)
                        return {**result, "views": [scene, game]} if method == "stats.get" else result

                    client.call = rendered  # type: ignore[method-assign]
                editor = FakeEditorProcess(client)
                launches: list[list[str]] = []
                engine = fake_engine_client(editor)

                def launch(executable: Path, arguments: list[str], *rest: object, editor: FakeEditorProcess = editor,
                           launches: list[list[str]] = launches, **options: object) -> FakeEditorProcess:
                    launches.append(list(arguments))
                    return editor

                engine.launch_editor = launch
                samples, errors = hardening_script.soak_editor_scene(
                    engine, self.directory / "Editor", self.directory / "P.eproj", "Assets/Scenes/Main.scene",
                    self.directory / "UserData", self.console, hardening_script.SoakDeadline(1000.0, clock))
                self.assertEqual(len(launches), 1)
                self.assertIn(hardening.SOAK_EDITOR_GAME_VIEW_OPTION, launches[0])
                if client_type is None:
                    self.assertEqual(errors, [])
                else:
                    self.assertEqual(len(errors), 1, errors)
                    self.assertIn("the game view did not render", errors[0])

    def test_the_soak_line_names_the_earliest_listed_error_with_its_latest_tick_and_count(self) -> None:
        # ADR 0027 Integration, stream B (review finding P-01): script.errors lists each distinct error once, at its
        # latest occurrence (a repeated error moves to the end with a new id, its latest tick and its count + 1, the
        # occurrences before the cursor included), and keeps the 256 errors with the latest occurrences, answering
        # evicted: true on a page after whose since one was evicted. The soak cannot know the first occurrence, so its
        # line names the earliest listed error with its latest tick and count, and says when earlier errors were
        # evicted. M17 milestone review P-01: the soak's connection has offloading on, so a page over 48 KB (the 256
        # retained errors, or 200 short distinct ones) comes back as {path, truncated: true, summary}; the soak reads it
        # from that file and still counts and names its errors.
        def game(line: int, tick: int) -> dict[str, Any]:
            return {"kind": "runtime", "script": "Assets/Scripts/Game.luau", "line": line, "column": 9,
                    "message": f"attempt to index nil (line {line})", "callback": "OnFixedUpdate", "tick": tick,
                    "traceback": [], "jsonPointer": ""}

        menu = {"kind": "runtime", "script": "Assets/Scripts/Menu.luau", "line": 2, "column": 1,
                "message": "an error raised before the soak", "callback": "OnFixedUpdate", "tick": 1000,
                "traceback": [], "jsonPointer": ""}
        listed = "new script error(s) during the soak; the earliest listed:"
        cases = {
            # Line 20 at tick 250, line 30 at 500, line 20 again at 750: line 30 is listed first.
            "a repeated error": ([game(20, 250), game(30, 500), game(20, 750)], ["end", "3", "6"],
                                 f"2 {listed} Assets/Scripts/Game.luau:30: attempt to index nil (line 30) (latest at "
                                 "tick 500, 1 occurrence(s))", 0),
            # An error raised before the cursor and again while the soak plays counts both occurrences.
            "an error raised before the soak too": ([menu], ["end", "3", "4"],
                                                    f"1 {listed} Assets/Scripts/Menu.luau:2: an error raised before "
                                                    "the soak (latest at tick 1000, 2 occurrence(s))", 0),
            # 200 distinct errors (ids 4 to 203), none evicted: their page is over 48 KB, so it is offloaded.
            "an offloaded page": (distinct_errors(200), ["end", "3", "203"],
                                  f"200 {listed} Assets/Scripts/Game.luau:100: attempt to index nil (line 100) (latest "
                                  "at tick 10, 1 occurrence(s))", 1),
            # 300 distinct errors (ids 4 to 303): the stream keeps ids 48 to 303, so 44 of them were evicted; the page
            # of the 256 retained ones is offloaded.
            "evicted errors": (distinct_errors(300), ["end", "3", "303"],
                               f"256 {listed} Assets/Scripts/Game.luau:144: attempt to index nil (line 144) (latest "
                               "at tick 54, 1 occurrence(s)); earlier errors were evicted", 1),
        }
        for name, (raised, since, expected, offloads) in cases.items():
            with self.subTest(case=name):
                clock = FakeClock()
                client = ScriptErrorClient(clock, raised, offload_directory=Path(tempfile.mkdtemp(dir=self.directory)))
                samples, errors = self.soak_scene(client, clock)
                self.assertEqual(len(samples), hardening.SOAK_FRAMES // hardening_script.SOAK_SAMPLE_TICKS + 1)
                self.assertEqual(client.since, since)
                self.assertEqual(len(client.offloaded), offloads)
                self.assertEqual(errors, [expected])

    def test_the_fake_script_error_stream_merges_and_evicts_as_the_editor_does(self) -> None:
        # ScriptErrorStream::Add (ScriptError.cpp): a repeated error (the same script, jsonPointer, line and message)
        # moves to the end with the next id, its own tick and the count + 1; beyond MaxScriptErrorEntries (256) the
        # error whose latest occurrence is the oldest is evicted, and HasEvictedAfter(since) holds while an evicted id
        # is greater than since. The P-01 test relies on ScriptErrorClient doing the same. Pages of the full stream are
        # over 48 KB, so they are read through the offload as the soak reads them.
        client = ScriptErrorClient(FakeClock(), None, offload_directory=self.directory / "Out")
        client.add({**client.stream[0], "tick": 7})
        self.assertEqual([(entry["id"], entry["line"], entry["tick"], entry["count"]) for entry in client.stream],
                         [(2, 2, 0, 1), (3, 3, 0, 1), (4, 1, 7, 2)])
        for line in range(10, 10 + ScriptErrorClient.MAX_ENTRIES - 1):
            client.add({**client.stream[0], "line": line})
        self.assertEqual(len(client.stream), ScriptErrorClient.MAX_ENTRIES)
        self.assertEqual(client.stream[0]["id"], 4)  # ids 2 and 3 evicted

        def read(since: str) -> dict[str, Any]:
            return engine_client.load_offloaded(client.call("script.errors", {"since": since, "limit": 1000}, 1.0))

        self.assertTrue(read("2")["evicted"])
        self.assertFalse(read("3")["evicted"])
        self.assertEqual(len(read("")["errors"]), ScriptErrorClient.MAX_ENTRIES)

    def test_the_fake_script_error_stream_offloads_a_large_page_as_the_dispatcher_does(self) -> None:
        # Dispatcher.cpp and ResultOffload.h (§13.4): every socket client has offloading on, and a result whose
        # minified JSON, "_meta" excluded, is over 48 KB (49,152 bytes) is written to a file, the response carrying
        # {path, truncated: true, summary}. Entries with the editor's fields, the entity {id, name, path} included, put
        # the limit between 182 and 183 short errors, so the soak's tests meet the offload the real editor gives them.
        directory = self.directory / "Out"
        for count, offloaded in ((182, False), (183, True)):
            with self.subTest(count=count):
                client = ScriptErrorClient(FakeClock(), distinct_errors(count), offload_directory=directory)
                client.call("play.step", {"ticks": 250}, 1.0)
                response = client.call("script.errors", {"since": "3", "limit": 1000}, 1.0)
                full = engine_client.load_offloaded(response)
                self.assertEqual(len(full["errors"]), count)
                self.assertEqual(full["errors"][0]["entity"], ScriptErrorClient.ENTITY)
                size = len(json.dumps(full, ensure_ascii=False, separators=(",", ":")).encode("utf-8"))
                self.assertEqual(size > 49_152, offloaded, size)
                if not offloaded:
                    self.assertIs(full, response)
                    continue
                self.assertEqual(set(response), {"path", "truncated", "summary"})
                self.assertTrue(response["truncated"])
                self.assertEqual(Path(response["path"]).parent, directory)
                self.assertEqual(response["summary"], {"errors": {"type": "array", "count": count},
                                                       "nextCursor": str(3 + count), "evicted": False})
        client = ScriptErrorClient(FakeClock(), distinct_errors(200))
        client.call("play.step", {"ticks": 250}, 1.0)
        with self.assertRaisesRegex(AssertionError, "needs an offload directory"):
            client.call("script.errors", {"since": "3", "limit": 1000}, 1.0)

    def test_an_offloaded_script_errors_page_that_cannot_be_read_fails_the_soak_subject_naming_its_file(self) -> None:
        # M17 milestone review P-01: an offloaded page whose file is missing, is not JSON or is not an object is one
        # error line naming the call and the file, never the "no errors array" line the offloaded result's own members
        # would give; the reading stops there, and the soak still runs all its ticks.
        for damage in ("missing", "not JSON", "not an object"):
            with self.subTest(damage=damage):
                clock = FakeClock()
                client = DamagedOffloadScriptErrorClient(clock, distinct_errors(200),
                                                         Path(tempfile.mkdtemp(dir=self.directory)), damage)
                samples, errors = self.soak_scene(client, clock)
                self.assertEqual(len(samples), hardening.SOAK_FRAMES // hardening_script.SOAK_SAMPLE_TICKS + 1)
                self.assertEqual(client.since, ["end", "3"])
                self.assertEqual(len(client.offloaded), 1)
                self.assertEqual(len(errors), 1, errors)
                self.assertTrue(errors[0].startswith(f'script.errors {{since: "3"}} failed: its offloaded result '
                                                     f"{client.offloaded[0]} cannot be read: "), errors[0])

    def test_a_failed_script_errors_call_fails_the_soak_subject_naming_it(self) -> None:
        # ADR 0027 decision 4, B4: a script.errors call that fails is an error line naming it, so a soak that cannot
        # read its scene's errors never passes as one without errors. The soak still runs all its ticks; without a
        # cursor it reads nothing after them.
        late = {"kind": "runtime", "script": "Assets/Scripts/Game.luau", "line": 42, "column": 9,
                "message": "attempt to index nil with 'Transform'", "callback": "OnFixedUpdate", "tick": 6012,
                "count": 1, "traceback": [], "jsonPointer": ""}
        cases = {"end": (["end"], ['script.errors {since: "end"} failed: no script error service']),
                 "3": (["end", "3"], ['script.errors {since: "3"} failed: no script error service']),
                 "4": (["end", "3", "4"], ["1 new script error(s) during the soak; the earliest listed: "
                                           "Assets/Scripts/Game.luau:42: attempt to index nil with 'Transform' (latest "
                                           "at tick 6012, 1 occurrence(s))",
                                           'script.errors {since: "4"} failed: no script error service'])}
        for failing, (since, expected) in cases.items():
            with self.subTest(failing=failing):
                clock = FakeClock()
                client = FailingScriptErrorClient(clock, late, failing)
                deadline = hardening_script.SoakDeadline(1000.0, clock)
                samples, errors = hardening_script.soak_editor_scene(
                    fake_engine_client(FakeEditorProcess(client)), self.directory / "Editor",
                    self.directory / "P.eproj", "Assets/Scenes/Main.scene", self.directory / "UserData", self.console,
                    deadline)
                self.assertEqual(len(samples), hardening.SOAK_FRAMES // hardening_script.SOAK_SAMPLE_TICKS + 1)
                self.assertEqual(client.since, since)
                self.assertEqual(errors, expected)

    def soak_scene(self, client: FakeClient, clock: FakeClock) -> hardening_script.SoakRun:
        """soak_editor_scene of Assets/Scenes/Main.scene on `client`, with 1,000 s of `clock` left."""
        return hardening_script.soak_editor_scene(
            fake_engine_client(FakeEditorProcess(client)), self.directory / "Editor", self.directory / "P.eproj",
            "Assets/Scenes/Main.scene", self.directory / "UserData", self.console,
            hardening_script.SoakDeadline(1000.0, clock))

    def test_a_soak_that_ends_early_still_reads_its_script_errors(self) -> None:
        # ADR 0027 decision 4, B4 ("Frozen interfaces"): the errors are read after the soak's last step, all its ticks
        # or where an error ended it. A play.start that fails after an OnStart error, or a play.step that fails after an
        # error raised while playing, ends the soak with that error, and the script error that explains it still adds
        # its line after it.
        late = {"kind": "runtime", "script": "Assets/Scripts/Game.luau", "line": 42, "column": 9,
                "message": "attempt to index nil with 'Transform'", "callback": "OnFixedUpdate", "tick": 6012,
                "count": 1, "traceback": [], "jsonPointer": ""}
        start = {**late, "line": 17, "message": "attempt to call a nil value (field 'Instantiate')",
                 "callback": "OnStart", "tick": 0}
        cases = {"play.start": (start, 0, "the play session stopped",
                                "Assets/Scripts/Game.luau:17: attempt to call a nil value (field 'Instantiate') "
                                "(latest at tick 0, 1 occurrence(s))"),
                 "play.step": (late, 1, "play.step after tick 0 failed: the play session stopped",
                               "Assets/Scripts/Game.luau:42: attempt to index nil with 'Transform' (latest at tick "
                               "6012, 1 occurrence(s))")}
        for raised_by, (error, sampled, ended, earliest) in cases.items():
            with self.subTest(raised_by=raised_by):
                clock = FakeClock()
                client = EndingScriptErrorClient(clock, error, raised_by)
                samples, errors = self.soak_scene(client, clock)
                self.assertEqual(len(samples), sampled)
                self.assertEqual(client.since, ["end", "3", "4"])
                self.assertEqual(errors, [ended, f"1 new script error(s) during the soak; the earliest listed: "
                                                 f"{earliest}"])

    def test_a_malformed_or_stuck_script_errors_result_fails_the_soak_subject_naming_the_call(self) -> None:
        # ADR 0027 decision 4, B4: a script.errors result without the cursor the soak needs, without an errors array, or
        # with a page of errors that leaves nextCursor where it was (which would read the same page forever) is an error
        # line naming the call, after the count of what was read; the reading stops there, and the soak still runs all
        # its ticks.
        late = {"kind": "runtime", "script": "Assets/Scripts/Game.luau", "line": 42, "column": 9,
                "message": "attempt to index nil with 'Transform'", "callback": "OnFixedUpdate", "tick": 6012,
                "count": 1, "traceback": [], "jsonPointer": ""}
        counted = ("Assets/Scripts/Game.luau:42: attempt to index nil with 'Transform' (latest at tick 6012, "
                   "1 occurrence(s))")
        no_cursor = 'script.errors {since: "end"} failed: its result has no nextCursor'
        no_page = 'script.errors {since: "3"} failed: its result has no errors array or no nextCursor'
        stuck = 'script.errors {{since: "{since}"}} failed: it returned 1 error(s) without advancing its nextCursor'
        cases: dict[str, tuple[dict[str, Any], list[str], list[str]]] = {
            "no cursor at the end": ({"end": {}}, ["end"], [no_cursor]),
            "an empty cursor at the end": ({"end": {"errors": [], "nextCursor": "", "evicted": False}}, ["end"],
                                           [no_cursor]),
            "no nextCursor": ({"3": {"errors": [{**late, "id": 4}]}}, ["end", "3"], [no_page]),
            "no errors array": ({"3": {"nextCursor": "4", "evicted": False}}, ["end", "3"], [no_page]),
            "a stuck first page": ({"3": {"errors": [{**late, "id": 4}], "nextCursor": "3", "evicted": False}},
                                   ["end", "3"], [f"1 new script error(s) during the soak; the earliest listed: "
                                                  f"{counted}", stuck.format(since="3")]),
            "a stuck later page": ({"4": {"errors": [{**late, "id": 4}], "nextCursor": "4", "evicted": False}},
                                   ["end", "3", "4"], [f"2 new script error(s) during the soak; the earliest listed: "
                                                       f"{counted}", stuck.format(since="4")]),
        }
        for name, (answers, since, expected) in cases.items():
            with self.subTest(case=name):
                clock = FakeClock()
                client = CannedScriptErrorClient(clock, late, answers)
                samples, errors = self.soak_scene(client, clock)
                self.assertEqual(len(samples), hardening.SOAK_FRAMES // hardening_script.SOAK_SAMPLE_TICKS + 1)
                self.assertEqual(client.since, since)
                self.assertEqual(errors, expected)

    def test_the_fake_script_error_stream_refuses_what_the_editor_refuses(self) -> None:
        # ScriptMethods.cpp refuses a limit outside 1 to 1000 and a since that is not a cursor; ScriptErrorClient does
        # too, so a soak that asked for a page the editor refuses would fail the B4 tests, not only the real soak.
        client = ScriptErrorClient(FakeClock(), None)
        for params in ({"since": "3", "limit": 0}, {"since": "3", "limit": 1001}, {"since": "end", "limit": 5000},
                       {"since": "-1"}, {"since": "three"}):
            with self.subTest(params=params), self.assertRaises(FakeEngineError):
                client.call("script.errors", params, 1.0)
        self.assertEqual(client.call("script.errors", {"since": "1", "limit": 1}, 1.0)["nextCursor"], "2")
        self.assertEqual(len(client.call("script.errors", {"since": "", "limit": 1000}, 1.0)["errors"]), 3)

    def test_the_deadline_ends_the_step_as_a_timeout_and_keeps_the_finished_subjects(self) -> None:
        clock = FakeClock()
        deadline = hardening_script.SoakDeadline(1000.0, clock)
        ran: list[str] = []

        def subject(name: str, seconds: float, errors: list[str]) -> hardening_script.SoakSubject:
            def run(limit: hardening_script.SoakDeadline) -> hardening_script.SoakRun:
                ran.append(name)
                clock.now += seconds
                return flat_samples(), errors
            return hardening_script.SoakSubject(name, "test", run)

        subjects = [subject("FeatureTest:A.scene", 600.0, []),
                    subject("FeatureTest:B.scene", 500.0, [hardening_script.soak_deadline_error("after tick 2500")]),
                    subject("Runtime:FeatureTest", 10.0, [])]
        report, junit = self.directory / "Soak.json", self.directory / "Soak-Release.xml"
        outcome = hardening_script.run_soak_subjects(subjects, deadline, self.console, report, junit)
        self.assertEqual(ran, ["FeatureTest:A.scene", "FeatureTest:B.scene"])
        self.assertTrue(outcome.timed_out)
        self.assertEqual(outcome.not_run, ["Runtime:FeatureTest"])
        document = json.loads(report.read_text(encoding="utf-8"))
        self.assertEqual([(entry["Subject"], entry["Passed"]) for entry in document["Subjects"]],
                         [("FeatureTest:A.scene", True), ("FeatureTest:B.scene", False)])
        self.assertEqual([case.get("name") for case in ElementTree.parse(junit).getroot().iter("testcase")],
                         ["FeatureTest:A.scene", "FeatureTest:B.scene"])
        step = hardening_script.soak_step("soak Release", outcome, 1100.0, None, report, junit)
        self.assertEqual(step.status, Status.TIMEOUT)
        self.assertIn(f"did not finish within {hardening_script.TIMEOUTS['soak']:.0f} s", step.detail)
        self.assertEqual(step.data["notRun"], ["Runtime:FeatureTest"])

    def test_a_private_memory_warning_is_printed_counted_and_fails_nothing(self) -> None:
        # ADR 0036, "The soak": an editor sample takes stats.get's processHeapCommittedBytes only while its
        # processHeapAvailable is true; a subject measured on that heap passes with a private step, which the step
        # prints as a WARNING line and counts in its summary without changing its status.
        stats = {"entities": 3, "bodies": 0, "voices": 0, "scriptHeapBytes": 500_000, "memoryAllocationCount": 9}
        self.assertEqual(hardening_script.stats_sample(0.5, 4242, {**stats, "processHeapAvailable": True,
                                                                   "processHeapCommittedBytes": 2.5e8})
                         .heap_committed_bytes, 250_000_000)
        self.assertIsNone(hardening_script.stats_sample(0.5, 4242, {**stats, "processHeapAvailable": False,
                                                                    "processHeapCommittedBytes": 0})
                          .heap_committed_bytes)
        self.assertIsNone(hardening_script.stats_sample(0.5, 4242, stats).heap_committed_bytes)

        ticks = range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)
        stepped = [sample(tick, 350_000_000 + (12 << 20 if tick >= 7000 else 0), heap=200_000_000) for tick in ticks]
        flat = [sample(tick, 350_000_000, heap=200_000_000) for tick in ticks]
        subjects = [hardening_script.SoakSubject("FeatureTest:A.scene", "test", lambda limit: (stepped, [])),
                    hardening_script.SoakSubject("FeatureTest:B.scene", "test", lambda limit: (flat, []))]
        report, junit = self.directory / "Soak.json", self.directory / "Soak-Release.xml"
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            outcome = hardening_script.run_soak_subjects(subjects, hardening_script.SoakDeadline(1000.0, FakeClock()),
                                                         hardening_script.Console(False), report, junit)
        self.assertTrue(all(result.passed for result in outcome.results))
        warnings = [line for line in printed.getvalue().splitlines() if "WARNING: FeatureTest:A.scene:" in line]
        self.assertEqual(len(warnings), 1, printed.getvalue())
        self.assertIn("private memory grew", warnings[0])
        self.assertNotIn("FeatureTest:B.scene: private", printed.getvalue())
        for partial, status in ((None, Status.PASSED), ("FeatureTest:*", Status.WARNING)):
            with self.subTest(partial=partial):
                step = hardening_script.soak_step("soak Release", outcome, 10.0, partial, report, junit)
                self.assertEqual(step.status, status)
                self.assertIn("1 subject(s) with a private memory warning", step.detail)
                self.assertIn("(FeatureTest:", step.detail)
                self.assertEqual([entry["warnings"] != [] for entry in step.data["subjects"]], [True, False])
        document = json.loads(report.read_text(encoding="utf-8"))
        self.assertEqual([entry["Measure"] for entry in document["Subjects"]], ["heap", "heap"])
        self.assertEqual(len(document["Subjects"][0]["Warnings"]), 1)
        # The JUnit report keeps each subject's growth and its warning lines.
        cases = {case.get("name"): case for case in ElementTree.parse(junit).getroot().iter("testcase")}
        warned = cases["FeatureTest:A.scene"].findtext("system-out") or ""
        self.assertIn("heap growth", warned)
        self.assertIn("warning: private memory grew", warned)
        self.assertNotIn("warning:", cases["FeatureTest:B.scene"].findtext("system-out") or "")
        # A failed or timed-out step counts the warning too, and the warning leaves its status as it was.
        grown = [sample(tick, 350_000_000, heap=200_000_000 + (10_000_000 if tick >= 9500 else 0)) for tick in ticks]
        failed = hardening_script.SoakOutcome(
            results=[*outcome.results, hardening.evaluate_soak("FeatureTest:C.scene", grown)])
        timed_out = hardening_script.SoakOutcome(results=list(outcome.results), not_run=["Runtime:FeatureTest"],
                                                 timed_out=True)
        for name, other, status in (("failed", failed, Status.FAILED), ("timed out", timed_out, Status.TIMEOUT)):
            with self.subTest(step=name):
                step = hardening_script.soak_step("soak Release", other, 10.0, None, report, junit)
                self.assertEqual(step.status, status)
                self.assertIn("1 subject(s) with a private memory warning", step.detail)

    def test_the_reports_are_written_when_a_subject_raises(self) -> None:
        deadline = hardening_script.SoakDeadline(1000.0, FakeClock())

        def broken(limit: hardening_script.SoakDeadline) -> hardening_script.SoakRun:
            raise RuntimeError("unexpected")

        subjects = [hardening_script.SoakSubject("FeatureTest:A.scene", "test", lambda limit: (flat_samples(), [])),
                    hardening_script.SoakSubject("FeatureTest:B.scene", "test", broken)]
        report, junit = self.directory / "Soak.json", self.directory / "Soak-Release.xml"
        with self.assertRaises(RuntimeError):
            hardening_script.run_soak_subjects(subjects, deadline, self.console, report, junit)
        document = json.loads(report.read_text(encoding="utf-8"))
        self.assertEqual([entry["Subject"] for entry in document["Subjects"]], ["FeatureTest:A.scene"])
        self.assertTrue(junit.is_file())

    def test_a_failed_runtime_memory_query_fails_the_runtime_subject(self) -> None:
        # K32GetProcessMemoryInfo can fail with ERROR_PARTIAL_COPY while the Runtime exits: an OSError that is not a
        # ProcessLookupError. It must fail the subject, not escape and lose Soak.json and the step results.
        class FakeRuntime:
            pid = 4343
            returncode: int | None = None

            def __init__(self, *arguments: object, **options: object) -> None:
                self.waits = 0

            def wait(self, timeout: float | None = None) -> int:
                self.waits += 1
                if timeout is not None and self.waits == 1:
                    raise subprocess.TimeoutExpired("Runtime", timeout)
                self.returncode = 0
                return 0

            def poll(self) -> int | None:
                return self.returncode

            def kill(self) -> None:
                self.returncode = 1

        clock = FakeClock()
        deadline = hardening_script.SoakDeadline(1000.0, clock)
        failing = OSError(299, "cannot read the memory of process 4343: ERROR_PARTIAL_COPY")
        with (mock.patch.object(hardening_script.subprocess, "Popen", FakeRuntime),
              mock.patch.object(hardening_script.process_lib, "query_process_memory", side_effect=failing)):
            samples, errors = hardening_script.soak_runtime(self.directory / "Package" / "FeatureTest.exe",
                                                            self.directory / "UserData", self.console, deadline)
        self.assertEqual(samples, [])
        self.assertEqual(len(errors), 1)
        self.assertIn("cannot read the Runtime's memory", errors[0])
        self.assertIn("ERROR_PARTIAL_COPY", errors[0])

    def test_the_runtime_soak_stops_at_the_deadline(self) -> None:
        class SlowRuntime:
            pid = 4444
            returncode: int | None = None

            def __init__(self, *arguments: object, **options: object) -> None:
                pass

            def wait(self, timeout: float | None = None) -> int:
                if timeout is not None:
                    clock.now += timeout
                    raise subprocess.TimeoutExpired("Runtime", timeout)
                return self.returncode or 0

            def poll(self) -> int | None:
                return self.returncode

            def kill(self) -> None:
                self.returncode = 1

        clock = FakeClock()
        deadline = hardening_script.SoakDeadline(2.0, clock)
        with mock.patch.object(hardening_script.subprocess, "Popen", SlowRuntime):
            samples, errors = hardening_script.soak_runtime(self.directory / "Package" / "FeatureTest.exe",
                                                            self.directory / "UserData", self.console, deadline)
        self.assertEqual(len(samples), 5)  # at 0, 0.5, 1.0, 1.5 and 2.0 s of the fake clock
        self.assertEqual(len(errors), 1)
        self.assertIn("deadline passed before the Runtime finished", errors[0])


class SoakFramesTests(unittest.TestCase):
    """Hardening.py --soak-frames (the M15 fix review's P1): a longer soak of the same subjects, its windows still
    fractions of the soak, so a scene whose script heap rule was inconclusive can be confirmed."""

    def setUp(self) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="SoakFrames-")).resolve()
        self.addCleanup(shutil.rmtree, self.directory, ignore_errors=True)
        silence = contextlib.redirect_stderr(io.StringIO())
        silence.__enter__()
        self.addCleanup(silence.__exit__, None, None, None)
        self.console = hardening_script.Console(True)
        memory = process.ProcessMemory(100_000_000, 90_000_000, 95_000_000)
        patcher = mock.patch.object(hardening_script.process_lib, "query_process_memory", return_value=memory)
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_the_soak_length_defaults_to_10000_and_takes_only_longer_multiples_of_the_sample_interval(self) -> None:
        self.assertEqual(quiet_parse(hardening_script.parse_arguments, []).soak_frames, hardening.SOAK_FRAMES)
        self.assertEqual(quiet_parse(hardening_script.parse_arguments, ["--soak-frames", "40000"]).soak_frames, 40_000)
        for value in ("9750", "10100", "0", "-250"):
            with self.subTest(value=value), self.assertRaises(SystemExit) as raised:
                quiet_parse(hardening_script.parse_arguments, ["--soak-frames", value])
            self.assertEqual(raised.exception.code, 2)

    def test_a_longer_editor_soak_steps_frames_over_25_times_samples_every_250_and_ends_at_position_one(self) -> None:
        clock = FakeClock()
        client = FakeClient(clock, step_seconds=1.0)
        editor = FakeEditorProcess(client)
        deadline = hardening_script.SoakDeadline(1_000_000.0, clock)
        samples, errors = hardening_script.soak_editor_scene(fake_engine_client(editor), self.directory / "Editor",
                                                             self.directory / "P.eproj", "Assets/Scenes/A.scene",
                                                             self.directory / "UserData", self.console, deadline,
                                                             20_000)
        self.assertEqual(errors, [])
        self.assertEqual(len([method for method, _ in client.calls if method == "play.step"]), 800)
        self.assertAlmostEqual(clock.now, 80.0)  # 20,000 ticks at 1 s per 250
        self.assertEqual(len(samples), 81)
        self.assertEqual((samples[0].position, samples[40].position, samples[-1].position), (0.0, 0.5, 1.0))
        self.assertEqual(len(hardening.script_heap_series(samples)), 801)

    def test_an_editor_soak_reads_its_script_heap_every_25_ticks_and_keeps_its_250_tick_samples(self) -> None:
        # Phase 12's landing: the soak steps SOAK_HEAP_SAMPLE_TICKS ticks at a time and reads the script heap after
        # each step with stats.get {views: false}; its counter and memory samples stay at their SOAK_SAMPLE_INTERVAL
        # positions, from stats.get's full result there, exactly as a soak stepping 250 ticks at a time took them, and
        # each carries the heap read after the steps since the one before it. The frames are the same: 10,000 rendered
        # lockstep ticks.
        class TickingClient(FakeClient):
            def __init__(self, clock: FakeClock) -> None:
                super().__init__(clock, step_seconds=0.0)
                self.tick = 0
                self.requests: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.requests.append((method, dict(params or {})))
                result = super().call(method, params, timeout)
                if method == "play.step":
                    self.tick += params["ticks"]
                if method != "stats.get":
                    return result
                counters = {"entities": 3 + self.tick // 1000, "bodies": 1 + self.tick // 2500,
                            "voices": self.tick // 5000, "memoryAllocationCount": 9 + self.tick // 250,
                            "processHeapAvailable": True, "processHeapCommittedBytes": 4_000_000 + self.tick}
                heap = {"scriptAvailable": True, "scriptHeapBytes": 500_000 + 7 * self.tick}
                if params.get("views") is False:
                    return heap
                return {**result, **counters, **heap}

        clock = FakeClock()
        client = TickingClient(clock)
        samples, errors = hardening_script.soak_editor_scene(
            fake_engine_client(FakeEditorProcess(client)), self.directory / "Editor", self.directory / "P.eproj",
            "Assets/Scenes/A.scene", self.directory / "UserData", self.console,
            hardening_script.SoakDeadline(1000.0, clock))
        self.assertEqual(errors, [])
        steps = [params for method, params in client.requests if method == "play.step"]
        self.assertEqual(steps, [{"ticks": hardening.SOAK_HEAP_SAMPLE_TICKS, "render": "Every"}]
                         * (hardening.SOAK_FRAMES // hardening.SOAK_HEAP_SAMPLE_TICKS))
        self.assertEqual(client.tick, hardening.SOAK_FRAMES)
        reads = [params for method, params in client.requests if method == "stats.get"]
        self.assertEqual(reads.count({}), hardening.SOAK_FRAMES // hardening.SOAK_SAMPLE_INTERVAL + 1)
        self.assertEqual(reads.count({"views": False}), hardening.SOAK_FRAMES // hardening.SOAK_HEAP_SAMPLE_TICKS
                         - hardening.SOAK_FRAMES // hardening.SOAK_SAMPLE_INTERVAL)
        memory = hardening_script.process_lib.query_process_memory(0)
        expected = [hardening.SoakSample(tick / hardening.SOAK_FRAMES, memory.private_bytes, memory.resident_bytes,
                                         3 + tick // 1000, 1 + tick // 2500, tick // 5000, 500_000 + 7 * tick,
                                         9 + tick // 250, 4_000_000 + tick)
                    for tick in range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_SAMPLE_INTERVAL)]
        self.assertEqual([dataclasses.replace(entry, script_heap_steps=()) for entry in samples], expected)
        self.assertEqual(samples[0].script_heap_steps, ())
        self.assertEqual(samples[1].script_heap_steps, tuple((tick / hardening.SOAK_FRAMES, 500_000 + 7 * tick)
                                                             for tick in range(25, 250, 25)))
        self.assertEqual(hardening.script_heap_series(samples),
                         [(tick / hardening.SOAK_FRAMES, 500_000 + 7 * tick)
                          for tick in range(0, hardening.SOAK_FRAMES + 1, hardening.SOAK_HEAP_SAMPLE_TICKS)])

    def failing_soak(self, method: str, failing_tick: int) -> tuple[hardening_script.SoakRun, list[str]]:
        """An editor soak of Assets/Scenes/A.scene whose client's `method` (play.step, or stats.get's heap read, which
        asks for {views: false}) raises an EngineError when the scene has run `failing_tick` ticks: the soak's run and
        the stats.get requests it made, "full" or "heap"."""

        class FailingClient(FakeClient):
            def __init__(self, clock: FakeClock) -> None:
                super().__init__(clock, step_seconds=0.0)
                self.tick = 0
                self.reads: list[str] = []

            def call(self, method_name: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                heap_read = method_name == "stats.get" and (params or {}).get("views") is False
                if self.tick == failing_tick and (method_name == method == "play.step"
                                                  or (method == "stats.get" and heap_read)):
                    raise FakeEngineError(f"{method_name}: the play session stopped (-32000)")
                result = super().call(method_name, params, timeout)
                if method_name == "play.step":
                    self.tick += params["ticks"]
                if method_name != "stats.get":
                    return result
                self.reads.append("heap" if heap_read else "full")
                return {**result, "scriptAvailable": True, "scriptHeapBytes": 500_000 + 7 * self.tick}

        clock = FakeClock()
        client = FailingClient(clock)
        run = hardening_script.soak_editor_scene(
            fake_engine_client(FakeEditorProcess(client)), self.directory / "Editor", self.directory / "P.eproj",
            "Assets/Scenes/A.scene", self.directory / "UserData", self.console,
            hardening_script.SoakDeadline(1000.0, clock))
        return run, client.reads

    def test_a_script_heap_read_that_fails_between_two_samples_fails_the_subject_naming_it(self) -> None:
        # Phase 12's landing review (LAND12-soakfix-review.md, finding 1): the 360 heap reads a subject makes between
        # its samples can fail, and a failed read must fail the subject, naming the call, never be skipped (a soak that
        # skipped failed reads could fall back to the aliased 250-tick series and pass). The read after tick 275 fails:
        # the soak ends there with the error, its samples are the start's and tick 250's (which holds the reads after
        # ticks 25 to 225), and run_soak_subjects fails the subject.
        (samples, errors), reads = self.failing_soak("stats.get", 275)
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("stats.get: the play session stopped", errors[0])
        self.assertEqual([entry.position for entry in samples], [0.0, 0.025])
        self.assertEqual(samples[1].script_heap_steps,
                         tuple((tick / hardening.SOAK_FRAMES, 500_000 + 7 * tick) for tick in range(25, 250, 25)))
        self.assertEqual(reads, ["full"] + ["heap"] * 9 + ["full"])
        subject = hardening_script.SoakSubject("FeatureTest:Assets/Scenes/A.scene", "test",
                                               lambda limit: (samples, errors))
        outcome = hardening_script.run_soak_subjects([subject], hardening_script.SoakDeadline(1000.0, FakeClock()),
                                                     self.console, self.directory / "Soak.json",
                                                     self.directory / "Soak-Release.xml")
        self.assertFalse(outcome.results[0].passed)
        self.assertIn("stats.get: the play session stopped", outcome.results[0].failures[0])

    def test_an_error_between_two_samples_ends_the_soak_and_drops_the_heap_reads_since_the_last_sample(self) -> None:
        # Phase 12's landing review, finding 1: an error that ends the soak between two samples (a play.step that
        # fails after tick 300, or the heap read after tick 325) leaves the samples up to tick 250 and drops the heap
        # reads taken since (after ticks 275 and 300), as soak_editor_scene's docstring says: the series holds nothing
        # past tick 250, and the error names the call that ended the soak.
        for method, failing_tick, line in (("play.step", 300, "play.step after tick 300 failed: play.step: the play "
                                                                "session stopped"),
                                           ("stats.get", 325, "stats.get: the play session stopped")):
            with self.subTest(method=method):
                (samples, errors), reads = self.failing_soak(method, failing_tick)
                self.assertEqual(len(errors), 1, errors)
                self.assertIn(line, errors[0])
                self.assertEqual([entry.position for entry in samples], [0.0, 0.025])
                self.assertEqual(max(position for position, _ in hardening.script_heap_series(samples)), 0.025)
                self.assertEqual(reads, ["full"] + ["heap"] * 9 + ["full"] + ["heap"] * 2)  # taken after 275 and 300

    def test_a_longer_runtime_soak_runs_that_many_frames(self) -> None:
        commands: list[list[str]] = []

        class FinishedRuntime:
            pid = 4545
            returncode = 0

            def __init__(self, command: list[str], **options: object) -> None:
                commands.append(command)

            def wait(self, timeout: float | None = None) -> int:
                return 0

            def poll(self) -> int:
                return 0

            def kill(self) -> None:
                pass

        deadline = hardening_script.SoakDeadline(1000.0, FakeClock())
        with mock.patch.object(hardening_script.subprocess, "Popen", FinishedRuntime):
            samples, errors = hardening_script.soak_runtime(self.directory / "Package" / "FeatureTest.exe",
                                                            self.directory / "UserData", self.console, deadline,
                                                            30_000)
        self.assertEqual(errors, [])
        self.assertEqual(len(commands), 1)
        frames = commands[0].index("--frames")
        self.assertEqual(commands[0][frames + 1], "30000")

    def test_a_longer_soak_gets_a_deadline_in_proportion_and_its_reports_name_its_length(self) -> None:
        self.assertEqual(hardening_script.soak_timeout(hardening.SOAK_FRAMES), hardening_script.TIMEOUTS["soak"])
        self.assertEqual(hardening_script.soak_timeout(40_000), 4 * hardening_script.TIMEOUTS["soak"])
        deadline = hardening_script.SoakDeadline(0.0, FakeClock(), hardening_script.soak_timeout(20_000))
        self.assertIn(f"{2 * hardening_script.TIMEOUTS['soak']:.0f} s deadline passed after tick 250",
                      deadline.error("after tick 250"))
        samples = [hardening.SoakSample(tick / 20_000, 100_000_000, 100_000_000, 10, 5, 0, 1000, 100)
                   for tick in range(0, 20_001, hardening.SOAK_SAMPLE_INTERVAL)]
        subjects = [hardening_script.SoakSubject("FeatureTest:A.scene", "test", lambda limit: (samples, []))]
        report, junit = self.directory / "Soak.json", self.directory / "Soak-Release.xml"
        outcome = hardening_script.run_soak_subjects(subjects, hardening_script.SoakDeadline(1000.0, FakeClock()),
                                                     self.console, report, junit, frames=20_000)
        self.assertEqual(json.loads(report.read_text(encoding="utf-8"))["Frames"], 20_000)
        step = hardening_script.soak_step("soak Release", outcome, 10.0, None, report, junit, frames=20_000)
        self.assertEqual(step.status, Status.PASSED, step.detail)
        self.assertIn("over 20000 frames", step.detail)
        outcome.timed_out = True
        step = hardening_script.soak_step("soak Release", outcome, 10.0, None, report, junit, frames=20_000)
        self.assertIn(f"did not finish within {2 * hardening_script.TIMEOUTS['soak']:.0f} s", step.detail)

    def test_the_soak_deadline_grows_with_its_subjects(self) -> None:
        # Phase 6's hardened gate timed out with 9 of 106 subjects left at the fixed 6,000 s (ADR 0052).
        per_subject = hardening_script.SOAK_SECONDS_PER_SUBJECT
        floor = hardening_script.TIMEOUTS["soak"]
        self.assertEqual(hardening_script.soak_timeout(hardening.SOAK_FRAMES, 10), floor)
        self.assertEqual(hardening_script.soak_timeout(hardening.SOAK_FRAMES, 106), 106 * per_subject)
        self.assertGreater(hardening_script.soak_timeout(hardening.SOAK_FRAMES, 106), floor)
        self.assertEqual(hardening_script.soak_timeout(20_000, 106), 2 * 106 * per_subject)
        report, junit = self.directory / "Soak.json", self.directory / "Soak-Release.xml"
        outcome = hardening_script.SoakOutcome()
        outcome.timed_out = True
        step = hardening_script.soak_step("soak Release", outcome, 10.0, None, report, junit,
                                          timeout=106 * per_subject)
        self.assertEqual(step.status, Status.TIMEOUT, step.detail)
        self.assertIn(f"did not finish within {106 * per_subject:.0f} s", step.detail)


class TestScriptSanitizerTests(unittest.TestCase):
    def test_a_sanitized_run_names_its_steps_and_reports_apart(self) -> None:
        build_root = REPOSITORY_ROOT / "bin-int" / "Asan" / "bin"
        arguments = quiet_parse(test_script.parse_arguments, [
            "--suite", "unit", "--config", "Release", "--build-root", str(build_root), "--sanitizer", "address",
            "--test-timeout-scale", "5", "--fuzz-scale", "0.1"])
        [run] = test_script.plan_runs("unit", "Release", arguments)
        self.assertEqual(run.name, "unit Release (ASan)")
        self.assertEqual(run.report_stem, "Unit-Release-Asan")
        self.assertEqual(run.junit_suite_name, "Unit.Release.Asan")
        self.assertIn("--test-timeout-scale=5", run.options)
        self.assertIn("--fuzz-scale=0.1", run.options)
        self.assertEqual(test_script.tests_executable("Release", arguments.build_root).parent.parent.parent,
                         build_root.resolve())
        # A plain run keeps its names and takes the repository's bin/.
        plain = quiet_parse(test_script.parse_arguments, ["--suite", "unit", "--config", "Debug"])
        [plain_run] = test_script.plan_runs("unit", "Debug", plain)
        self.assertEqual((plain_run.name, plain_run.report_stem), ("unit Debug", "Unit-Debug"))
        self.assertEqual(test_script.tests_executable("Debug", plain.build_root),
                         test_script.paths.output_directory("Debug") / "Tests"
                         / test_script.paths.executable_name("Tests"))

    def test_the_debug_unit_run_executes_a_tenth_of_each_fuzz_case_and_release_every_count(self) -> None:
        # ADR 0024 decision 14 (approved by the product owner): without --fuzz-scale, Debug passes 0.1 and Release
        # nothing.
        plain = quiet_parse(test_script.parse_arguments, ["--suite", "unit", "--config", "Debug,Release"])
        [debug_run] = test_script.plan_runs("unit", "Debug", plain)
        [release_run] = test_script.plan_runs("unit", "Release", plain)
        self.assertIn("--fuzz-scale=0.1", debug_run.options)
        self.assertFalse(any(option.startswith("--fuzz-scale") for option in release_run.options))
        # An explicit scale applies to every configuration, so --fuzz-scale 1 runs the whole count in Debug too.
        whole = quiet_parse(test_script.parse_arguments, ["--suite", "unit", "--config", "Debug", "--fuzz-scale", "1"])
        [whole_run] = test_script.plan_runs("unit", "Debug", whole)
        self.assertIn("--fuzz-scale=1", whole_run.options)
        self.assertNotIn("--fuzz-scale=0.1", whole_run.options)
        # The other suites never pass a fuzz scale.
        for suite in ("gpu", "golden"):
            for run in test_script.plan_runs(suite, "Debug", plain):
                self.assertFalse(any(option.startswith("--fuzz-scale") for option in run.options), run.name)

    def test_the_sanitized_unit_run_leaves_the_fuzz_suite_to_the_fuzz_step(self) -> None:
        # The fuzz step runs every Fuzz case with the same sanitized binary over [0, 1,000,000), a superset of the unit
        # counts' iterations, so the sanitized unit run leaves the suite out (ADR 0023: no duplicate work).
        excluded = quiet_parse(test_script.parse_arguments, ["--suite", "unit", "--config", "Release",
                                                             "--exclude-test-suites", hardening.FUZZ_SUITE])
        [run] = test_script.plan_runs("unit", "Release", excluded)
        self.assertEqual(run.filters, ("--test-suite-exclude=GPU,Golden,Fuzz",))
        plain = quiet_parse(test_script.parse_arguments, ["--suite", "unit", "--config", "Release"])
        [plain_run] = test_script.plan_runs("unit", "Release", plain)
        self.assertEqual(plain_run.filters, ("--test-suite-exclude=GPU,Golden",))
        document = {"steps": [{"name": "unit Release (ASan)", "status": "passed", "detail": "3,500 passed"}]}
        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "asan-unit"])
        with mock.patch.object(hardening_script, "run_json_script",
                               return_value=hardening_script.JsonRun(0, False, 1.0, document)) as run_json, \
                contextlib.redirect_stderr(io.StringIO()):
            step = hardening_script.step_asan_unit(arguments, hardening_script.Console(True))
        self.assertEqual(step.status, Status.PASSED)
        options = run_json.call_args.args[2]
        index = options.index("--exclude-test-suites")
        self.assertEqual(options[index + 1], hardening.FUZZ_SUITE)
        self.assertEqual(options[options.index("--suite") + 1], "unit")

    def test_the_unit_processes_at_a_time_follow_the_cpus_and_the_memory(self) -> None:
        peak = hardening.UNIT_PEAK_PROCESS_BYTES
        self.assertEqual(hardening.unit_process_count(24, 64 << 30, peak), min(12, (64 << 30) // peak))
        self.assertEqual(hardening.unit_process_count(64, 1 << 40, peak), hardening.UNIT_MAX_PROCESSES)
        self.assertEqual(hardening.unit_process_count(24, 5 * peak + 1, peak), 5)
        self.assertEqual(hardening.unit_process_count(1, 64 << 30, peak), 1)
        self.assertEqual(hardening.unit_process_count(24, peak - 1, peak), 1)
        for values in ((0, 1, 1), (1, 0, 1), (1, 1, 0)):
            with self.subTest(values=values), self.assertRaises(ValueError):
                hardening.unit_process_count(*values)

    def test_the_sanitized_unit_run_is_sharded_by_the_cpus_and_the_memory(self) -> None:
        # The step passes the processes at a time to Test.py and its 3,600 s as the bound of the listing and the
        # shards; the shards' plan, pool, merge, skip check and timeouts are Test.py's
        # (Tests/Automation/test_test_script.py).
        document = {"steps": [{"name": "unit Release (ASan)", "status": "passed", "detail": "5,498 passed in 12 "
                                                                                          "shard(s)"}]}
        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "asan-unit"])
        peak = hardening.UNIT_PEAK_PROCESS_BYTES
        for cpus, available, parallel in ((24, 64 << 30, min(12, (64 << 30) // peak)), (24, 3 * peak, 3)):
            with self.subTest(cpus=cpus, available=available), \
                    mock.patch.object(hardening, "available_memory_bytes", return_value=available), \
                    mock.patch.object(hardening_script.os, "cpu_count", return_value=cpus), \
                    mock.patch.object(hardening_script, "run_json_script",
                                      return_value=hardening_script.JsonRun(0, False, 1.0, document)) as run_json, \
                    contextlib.redirect_stderr(io.StringIO()):
                step = hardening_script.step_asan_unit(arguments, hardening_script.Console(True))
                self.assertEqual(step.status, Status.PASSED)
                options = run_json.call_args.args[2]
                self.assertEqual(options[options.index("--parallel") + 1], str(parallel))
                self.assertEqual(options[options.index("--timeout") + 1],
                                 str(int(hardening_script.TIMEOUTS["asan-unit"])))
                self.assertEqual(run_json.call_args.args[3],
                                 hardening_script.TIMEOUTS["asan-unit"] + hardening_script.SUITE_GRACE_SECONDS)
                self.assertEqual((step.data["parallel"], step.data["logicalCpus"], step.data["availableBytes"]),
                                 (parallel, cpus, available))
        with mock.patch.object(hardening, "available_memory_bytes", side_effect=OSError("no memory status")), \
                mock.patch.object(hardening_script, "run_json_script", side_effect=AssertionError("started")):
            failed = hardening_script.step_asan_unit(arguments, hardening_script.Console(True))
        self.assertEqual(failed.status, Status.FAILED)
        self.assertIn("no memory status", failed.detail)

    def test_sanitized_options_are_refused_where_they_mean_nothing(self) -> None:
        for argv in (["--suite", "automation", "--sanitizer", "address"],
                     ["--suite", "determinism", "--build-root", str(REPOSITORY_ROOT / "bin-int")],
                     ["--suite", "unit", "--fuzz-scale", "0"], ["--suite", "unit", "--fuzz-scale", "1.5"],
                     ["--suite", "unit", "--test-timeout-scale", "0.5"], ["--suite", "unit", "--sanitizer", "thread"],
                     ["--suite", "gpu", "--exclude-test-suites", "Fuzz"],
                     ["--suite", "unit", "--exclude-test-suites", "Fuzz,"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit):
                quiet_parse(test_script.parse_arguments, argv)

    def test_sanitizer_reports_are_found_in_a_run_output(self) -> None:
        lines = ["[info] ordinary output",
                 "==1234==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x12 at pc 0x34",
                 "SUMMARY: AddressSanitizer: heap-buffer-overflow Foo.cpp:12 in Engine::Read"]
        self.assertEqual([line for line in lines if test_script.SANITIZER_ERROR_PATTERN.search(line)], [lines[1]])
        self.assertEqual(test_script.describe_sanitizer_errors(lines),
                         "1 AddressSanitizer report(s), first: ERROR: AddressSanitizer: heap-buffer-overflow on "
                         "address 0x12 at pc 0x34")
        self.assertEqual(test_script.describe_sanitizer_errors(lines[:1]), "")


# A Python child that prints its NtGlobalFlag (ntdll's RtlGetNtGlobalFlags) and whether a debugger is attached.
DEBUG_HEAP_PROBE = (
    "import ctypes\n"
    "ntdll = ctypes.WinDLL('ntdll')\n"
    "ntdll.RtlGetNtGlobalFlags.restype = ctypes.c_uint32\n"
    "print(f'flags=0x{ntdll.RtlGetNtGlobalFlags():x} debugger={ctypes.WinDLL(\"kernel32\").IsDebuggerPresent()}')\n"
)


def gpu_step(cap: str, status: str, detail: str) -> dict[str, Any]:
    """One Tests run of Test.py's JSON result for the debug-heap step's gpu suite."""
    return {"name": f"gpu Debug (Vulkan {cap}) (debug heap)", "status": status, "detail": detail}


def run_document(*steps: dict[str, Any]) -> dict[str, Any]:
    """Test.py's JSON result of one run of the debug-heap step."""
    return {"steps": list(steps)}


class DebugHeapTests(unittest.TestCase):
    """The hardening stage's debug-heap GPU step (Docs/Decisions/0029-m18-contract.md, R-GPUCRASH): Lib/debugheap.py,
    Test.py --debug-heap and Hardening.py's step."""

    def test_a_child_started_on_the_debug_heap_has_its_flags_and_no_debugger(self) -> None:
        # The base interpreter itself: a virtual environment's python.exe (the automation suite's Tools/MCP/.venv) is a
        # redirector that starts the base interpreter as its own child, which DEBUG_ONLY_THIS_PROCESS leaves off the
        # debug heap, so the probe would read the redirector's child instead of the process started on the heap.
        command = [getattr(sys, "_base_executable", None) or sys.executable, "-c", DEBUG_HEAP_PROBE]
        environment = process.child_environment({"_NO_DEBUG_HEAP": "1"})
        if not debugheap.is_available():
            # Elsewhere than Windows the debug heap does not exist: a child is never started on it
            # (Docs/Decisions/0028-backlog-program.md decision 10).
            with self.assertRaises(process.ToolNotFoundError):
                process.run_streamed(command, env=environment, timeout=120.0, echo=io.StringIO(), debug_heap=True)
            return
        on_heap = process.run_streamed(command, env=environment, timeout=120.0, echo=io.StringIO(), debug_heap=True)
        self.assertEqual(on_heap.exit_code, 0, on_heap.output)
        # The loader's debug heap flags, kept after the detach, whatever the caller's environment said; no debugger.
        self.assertIn(f"flags=0x{debugheap.NT_GLOBAL_FLAG_DEBUG_HEAP:x} debugger=0", on_heap.output)
        plain = process.run_streamed(command, env=environment, timeout=120.0, echo=io.StringIO())
        self.assertEqual(plain.exit_code, 0, plain.output)
        self.assertIn("flags=0x0 debugger=0", plain.output)

    def test_a_child_that_cannot_start_on_the_debug_heap_is_reported(self) -> None:
        with self.assertRaises(process.ToolNotFoundError):
            process.run_streamed([str(REPOSITORY_ROOT / "NoSuchProgram.exe")], timeout=10.0, echo=io.StringIO(),
                                 debug_heap=True)

    def test_a_debug_heap_run_names_its_steps_and_reports_apart(self) -> None:
        # The plan is the same on every host; only Windows accepts the option (the refusal is the next test's).
        with mock.patch.object(debugheap, "is_available", return_value=True):
            arguments = quiet_parse(test_script.parse_arguments,
                                    ["--suite", "gpu", "--config", "Debug", "--debug-heap"])
        runs = test_script.plan_runs("gpu", "Debug", arguments)
        self.assertEqual([run.name for run in runs],
                         ["gpu Debug (Vulkan 1.4) (debug heap)", "gpu Debug (Vulkan 1.3) (debug heap)"])
        self.assertEqual([run.report_stem for run in runs],
                         ["Gpu-Debug-Vulkan14-DebugHeap", "Gpu-Debug-Vulkan13-DebugHeap"])
        self.assertEqual(runs[0].junit_suite_name, "Gpu.Debug.Vulkan14.DebugHeap")
        self.assertTrue(all(run.debug_heap for run in runs))
        plain = quiet_parse(test_script.parse_arguments, ["--suite", "gpu", "--config", "Debug"])
        self.assertFalse(any(run.debug_heap for run in test_script.plan_runs("gpu", "Debug", plain)))

    def test_debug_heap_is_refused_where_it_means_nothing(self) -> None:
        for argv in (["--suite", "feature", "--debug-heap"], ["--suite", "automation", "--debug-heap"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit):
                quiet_parse(test_script.parse_arguments, argv)
        with mock.patch.object(debugheap, "is_available", return_value=False), self.assertRaises(SystemExit):
            quiet_parse(test_script.parse_arguments, ["--suite", "gpu", "--debug-heap"])

    def run_debug_heap_step(self, documents: list[dict[str, Any]], argv: list[str],
                            written: list[tuple[str, ...]] | None = None,
                            crashed: list[tuple[str, ...]] | None = None) -> tuple[Step, mock.MagicMock, Path]:
        """Hardening.py's debug-heap step with run_json_script answering `documents` in turn, into a temporary reports
        directory that also stands in for bin/TestResults/: the step, the mock and the step's directory. `written`
        names, per run, the API caps whose JUnit report that run's Test.py writes, and `crashed` those whose Tests
        process crashed, writing a crash report and its minidump where Test.py's run_user_data puts the Tests run's
        user data, which that run's step detail names as Test.py's does (none by default)."""
        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "debug-heap", *argv])
        results = iter([hardening_script.JsonRun(0 if all(step["status"] == "passed" for step in document["steps"])
                                                 else 1, False, 1.0, document) for document in documents])
        caps = iter(written if written is not None else [() for _ in documents])
        crashes = iter(crashed if crashed is not None else [() for _ in documents])
        reports = Path(tempfile.mkdtemp(prefix="DebugHeapStep-"))
        self.addCleanup(shutil.rmtree, reports, True)
        runs = iter(range(1, len(documents) + 1))

        def run_test_script(*_: Any) -> hardening_script.JsonRun:
            run = next(runs)
            for cap in next(caps):
                report = reports / f"Gpu-Debug-Vulkan{cap.replace('.', '')}-DebugHeap.xml"
                report.write_text(f'<testsuites name="run {run}"/>', encoding="utf-8")
            for cap in next(crashes):
                tests_run = test_script.TestRun("gpu", "Debug", (), cap=cap, debug_heap=True)
                folder = test_script.paths.crash_report_folder(test_script.run_user_data(tests_run))
                folder.mkdir(parents=True, exist_ok=True)
                crash_report = folder / f"crash-{run}-{run}.txt"
                crash_report.write_text(f"Crash report of run {run}", encoding="utf-8")
                (folder / f"crash-{run}-{run}.dmp").write_bytes(b"MDMP")
                for step in documents[run - 1]["steps"]:
                    if step["name"] == tests_run.name:
                        step["detail"] += f"; {test_script.describe_crash_reports([crash_report])}"
            return next(results)

        with mock.patch.object(hardening_script, "DEBUG_HEAP_REPORTS", reports / "DebugHeap"), \
                mock.patch.object(hardening_script, "DEBUG_HEAP_SUITE_REPORTS", reports), \
                mock.patch.object(hardening_script.paths, "TEST_RESULTS_ROOT", reports), \
                mock.patch.object(hardening_script.debugheap, "is_available", return_value=True), \
                mock.patch.object(hardening_script, "run_json_script", side_effect=run_test_script) as run_json:
            step = hardening_script.step_debug_heap(arguments, hardening_script.Console(True))
        return step, run_json, reports / "DebugHeap"

    def test_the_debug_heap_step_runs_the_debug_gpu_suite_with_each_runs_lifetime_logs(self) -> None:
        passed = run_document(gpu_step("1.4", "passed", "300 passed"), gpu_step("1.3", "passed", "300 passed"))
        crashed = run_document(gpu_step("1.4", "failed", "Tests exited with code 0xC0000005"),
                               gpu_step("1.3", "passed", "300 passed"))
        step, run_json, reports = self.run_debug_heap_step([passed, crashed, passed], ["--debug-heap-runs", "3"],
                                                           [("1.4", "1.3"), (), ("1.4",)], [(), ("1.4",), ()])
        # Every run runs, the crash's included, and the step fails naming the run that crashed.
        self.assertEqual(run_json.call_count, 3)
        self.assertEqual(step.status, Status.FAILED)
        self.assertIn("1 of 3 run(s) failed", step.detail)
        self.assertIn("run 2: gpu Debug (Vulkan 1.4) (debug heap): Tests exited with code 0xC0000005", step.detail)
        for index, call in enumerate(run_json.call_args_list, start=1):
            options = call.args[2]
            self.assertEqual(options[options.index("--suite") + 1], "gpu")
            self.assertEqual(options[options.index("--config") + 1], "Debug")
            self.assertIn("--debug-heap", options)
            self.assertIn("--require-gpu", options)
            lifetime = Path(call.args[5][hardening_script.GPU_LIFETIME_LOG_VARIABLE])
            self.assertEqual(lifetime, reports / f"Run{index}" / "GpuLifetime")
            self.assertTrue(lifetime.is_dir())
        self.assertEqual([run["status"] for run in step.data["runs"]], ["passed", "failed", "passed"])
        # Each run keeps the reports its own Test.py wrote, and only those: run 2 wrote none (its Tests runs ended
        # before their reports), so it gets no copy of run 1's, and run 3 only its Vulkan 1.4 one.
        self.assertEqual(sorted(path.name for path in (reports / "Run1").glob("*.xml")),
                         ["Gpu-Debug-Vulkan13-DebugHeap.xml", "Gpu-Debug-Vulkan14-DebugHeap.xml"])
        self.assertEqual(list((reports / "Run2").glob("*.xml")), [])
        self.assertEqual([path.name for path in (reports / "Run3").glob("*.xml")],
                         ["Gpu-Debug-Vulkan14-DebugHeap.xml"])
        self.assertEqual((reports / "Run3" / "Gpu-Debug-Vulkan14-DebugHeap.xml").read_text(encoding="utf-8"),
                         '<testsuites name="run 3"/>')
        # The crash's report and minidump, which Test.py leaves below the Tests run's own user data and the step deletes
        # before the next run, are kept with run 2, and only there; the step's detail and run 2's outcome name the
        # kept copy, not the original.
        self.assertEqual(sorted(path.name for path in (reports / "Run2" / "Crashes").iterdir()),
                         ["crash-2-2.dmp", "crash-2-2.txt"])
        self.assertFalse((reports / "Run1" / "Crashes").exists())
        self.assertFalse((reports / "Run3" / "Crashes").exists())
        kept = hardening_script.paths.display_path(reports / "Run2" / "Crashes" / "crash-2-2.txt")
        self.assertIn(f"crash report(s) of the run: {kept}", step.detail)
        self.assertNotIn("UserData", step.detail)
        self.assertEqual([run["crashReports"] for run in step.data["runs"]], [[], [kept], []])

    def test_the_debug_heap_step_passes_warns_and_stops_on_a_missing_build(self) -> None:
        passed = run_document(gpu_step("1.4", "passed", "300 passed"))
        step, _, _ = self.run_debug_heap_step([passed], [])
        self.assertEqual(step.status, Status.PASSED)
        no_device = run_document(gpu_step("1.4", "warning", "2 test case(s) found no device"))
        step, run_json, _ = self.run_debug_heap_step([no_device], ["--gpu-optional"])
        self.assertEqual(step.status, Status.WARNING)
        self.assertNotIn("--require-gpu", run_json.call_args.args[2])
        missing = run_document(dict(gpu_step("1.4", "failed", "Tests.exe not found: build Debug"), exitCode=3))
        step, run_json, _ = self.run_debug_heap_step([missing, passed], ["--debug-heap-runs", "2"])
        self.assertEqual(run_json.call_count, 1)
        self.assertEqual((step.status, step.exit_code), (Status.FAILED, 3))

    def test_the_debug_heap_step_is_skipped_where_the_debug_heap_does_not_exist(self) -> None:
        arguments = quiet_parse(hardening_script.parse_arguments, ["--steps", "debug-heap"])
        with mock.patch.object(hardening_script.debugheap, "is_available", return_value=False), \
                mock.patch.object(hardening_script, "run_json_script") as run_json:
            step = hardening_script.step_debug_heap(arguments, hardening_script.Console(True))
        self.assertEqual(step.status, Status.SKIPPED)
        run_json.assert_not_called()


class GenerateAndBuildConfigTests(unittest.TestCase):
    def test_the_sanitized_workspace_is_generated_apart(self) -> None:
        host = test_script.paths.host()
        location = REPOSITORY_ROOT / "bin-int" / "Asan"
        if host.is_windows:
            arguments = quiet_parse(lambda argv: generate_script.parse_arguments(argv, host),
                                    ["--sanitize", "address", "--to", str(location)])
            self.assertEqual(arguments.sanitize, "address")
            self.assertIn("--sanitize=address", generate_script.premake_arguments("vs2026", "windows", None, location,
                                                                                  "address"))
        with self.assertRaises(SystemExit):
            quiet_parse(lambda argv: generate_script.parse_arguments(argv, host), ["--sanitize", "address"])
        self.assertNotIn("--sanitize=address",
                         " ".join(generate_script.premake_arguments("vs2026", "windows", None, None)))

    def test_the_asan_target_instruments_every_compiling_project_in_release_only(self) -> None:
        def project(name: str, asan: set[str], utility: bool = False) -> check_build_config.Project:
            return check_build_config.Project(name, asan_settings=set(asan), utility=utility)

        asan_target = check_build_config.TARGET_BY_NAME["windows-asan"]
        plain_target = check_build_config.TARGET_BY_NAME["windows"]
        workspace = check_build_config.GeneratedWorkspace(asan_target, {
            "Engine": project("Engine", {"Release"}), "Shaders": project("Shaders", set(), utility=True),
            "Tests": project("Tests", set()), "Runtime": project("Runtime", {"Release", "Dist"})})
        findings: list[str] = []
        check_build_config.check_address_sanitizer(workspace, findings)
        self.assertEqual(len(findings), 2)
        self.assertIn("Dist: Runtime is built with AddressSanitizer", findings[0])
        self.assertIn("Release: Tests is not built with AddressSanitizer", findings[1])
        # The compiler option counts as much as the MSBuild setting, and a plain target instruments nothing.
        unit = check_build_config.CompileUnit([], ["/O2", "/fsanitize=address"])
        option = check_build_config.Project("Editor", units={"Debug": [unit]})
        findings = []
        check_build_config.check_address_sanitizer(
            check_build_config.GeneratedWorkspace(plain_target, {"Editor": option}), findings)
        self.assertEqual(findings, ["[windows] Debug: Editor is built with AddressSanitizer in a plain workspace; only "
                                    "premake5.lua's --sanitize=address workspace instruments code"])

    def test_the_annotation_macros_are_banned_in_defines_and_sources(self) -> None:
        unit = check_build_config.CompileUnit(["NOMINMAX", "_DISABLE_VECTOR_ANNOTATION"], [])
        engine = check_build_config.Project("Engine", units={"Release": [unit]})
        workspace = check_build_config.GeneratedWorkspace(check_build_config.TARGET_BY_NAME["windows"],
                                                          {"Engine": engine})
        findings: list[str] = []
        check_build_config.check_banned_annotation_macros(workspace, findings)
        self.assertEqual(len(findings), 1)
        self.assertIn("Engine defines _DISABLE_VECTOR_ANNOTATION", findings[0])
        with tempfile.TemporaryDirectory(prefix="BannedMacro-") as directory:
            source = Path(directory) / "Container.cpp"
            source.write_text("#define _DISABLE_STRING_ANNOTATION\nint value = 0;\n", encoding="utf-8")
            clean = Path(directory) / "Clean.cpp"
            clean.write_text("// _DISABLE_STRING_ANNOTATIONS is another name\n", encoding="utf-8")
            findings = []
            check_build_config.check_banned_macro_sources([source, clean], findings)
        self.assertEqual(len(findings), 1)
        self.assertIn("Container.cpp:1: names _DISABLE_STRING_ANNOTATION", findings[0])


if __name__ == "__main__":
    unittest.main()
