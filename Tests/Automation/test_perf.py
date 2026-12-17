"""The perf capture's summaries and report (Docs/Architecture.md §15.1 T6; Docs/Decisions/0024-m15-contract.md decision
16, stream D): warning-only numbers, so these tests check the arithmetic and the format, never a timing. They need no
editor build; the capture itself runs in CI.py's hardening stage.
"""

from __future__ import annotations

import base64
import json
import math
import statistics
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

from harness import REPOSITORY_ROOT, engine_client

sys.path.insert(0, str(REPOSITORY_ROOT / "Scripts"))

import Perf  # noqa: E402  (Scripts/ is on sys.path above)
from Lib import perf  # noqa: E402
from Lib.report import Console  # noqa: E402


def capture_document(**changes: object) -> dict[str, object]:
    capture: dict[str, object] = {
        "format": perf.PERF_FORMAT, "version": perf.PERF_VERSION, "commit": "0" * 40, "config": "Release",
        "host": {"system": "windows", "machine": "x86_64", "device": "Test", "deviceClass": "test-1x",
                 "renderer": "vulkan"},
        "metrics": [perf.metric_to_json(perf.summarize("playCopy/1000Entities", "ms", [12.0]))],
        "gpuState": None, "scenes": [], "warnings": []}
    capture.update(changes)
    return capture


def game_stats(rows: dict[str, float | None]) -> dict[str, Any]:
    """A stats.get result whose game view's completed GPU frame timed `rows` (a None row is listed, not timed)."""
    passes = [{"name": name, "gpuAvailable": ms is not None, "gpuMilliseconds": ms or 0.0} for name, ms in rows.items()]
    return {"views": [{"name": "game", "gpuAvailable": True, "passes": passes}]}


def samples(*pairs: tuple[float, float | None]) -> list[perf.GpuSample]:
    """GPU samples of (value, reference) pairs."""
    return [perf.GpuSample(value=value, reference=reference) for value, reference in pairs]


# Recorded traces (the lead's investigation after phase 9's landing, bin/Reviews/P9/scratch/perf-bisect/, run land-1
# on nvidia-62x: each single-tick look sample's game-view rows): water/Ocean/gpuMs's WaterRefraction and Water rows with
# the frame's Bloom row, six samples reading Bloom at 0.06 ms and ten at 0.58 ms, the run's clock log showing the GPU
# between P4 (memory at 9001 MHz) and P8 (405 MHz); and sky/Static/gpuMs's SkyLuts, SkyIbl and Sky rows, all in P8.
RECORDED_OCEAN = [(0.11491, 3.56246, 0.58483), (0.11357, 2.47731, 0.58374), (0.11808, 2.47226, 0.57885),
                  (0.11696, 3.53574, 0.57946), (0.02627, 0.55232, 0.06045), (0.02646, 0.55248, 0.06058),
                  (0.36515, 2.92368, 0.58886), (0.11827, 2.49626, 0.58704), (0.26509, 3.41638, 0.5879),
                  (0.11789, 2.50403, 0.5839), (0.11437, 3.58822, 0.58131), (0.11389, 2.4865, 0.57594),
                  (0.02646, 0.55472, 0.05987), (0.02662, 0.55318, 0.06045), (0.02669, 0.5567, 0.05981),
                  (0.02816, 0.60323, 0.0601)]
RECORDED_STILL_SKY = [(0.01242, 0.02938, 0.63309, 0.24189), (0.01091, 0.02765, 0.14522, 0.18899),
                      (0.01094, 0.02902, 0.14218, 0.1943), (0.01104, 0.02717, 0.13699, 0.19075),
                      (0.01155, 0.02922, 0.14016, 0.19232), (0.01139, 0.02739, 0.11405, 0.18899),
                      (0.01088, 0.02592, 0.2912, 0.51251), (0.01142, 0.02682, 0.13517, 0.19133)]
# ADR 0073's p10s-perf experiments (bin/Reviews/P10/scratch/p10s-perf/exp/, Release, nvidia-62x), (value, Bloom) pairs:
# run c16's ssr/Floor8of35/gpuMs samples (the capture's 10th-percentile Bloom 0.063872 ms), four within the limit and
# three of them at its edge; and run b8's fog/Fog/gpuCostMs sets with the Fog and without it (its 10th percentile
# 0.057696 ms), the first all fast and the second, sampled after it, mostly slower.
RECORDED_SSR_FAST = 0.063872
RECORDED_SSR = [(0.14611, 0.08179), (0.29539, 0.11498), (0.27392, 0.13443), (0.14883, 0.07978), (0.14733, 0.08102),
                (0.29888, 0.12406), (0.31158, 0.12355), (0.28717, 0.12726), (0.2737, 0.13222), (0.88899, 0.11178),
                (0.14371, 0.1032), (0.26304, 0.1801), (0.25149, 0.18166), (2.28992, 0.1663), (0.25414, 0.12915),
                (0.07418, 0.05616)]
RECORDED_FOG_FAST = 0.057696
RECORDED_FOGGED = [(0.05782, 0.05504), (0.05814, 0.05539), (0.05824, 0.05603), (0.05786, 0.05542), (0.05808, 0.05619),
                   (0.05856, 0.05498), (0.05738, 0.05539), (0.05795, 0.05491), (0.0583, 0.05526), (0.05862, 0.05552),
                   (0.05776, 0.0552), (0.05837, 0.05549), (0.05824, 0.05578), (0.05798, 0.056), (0.05798, 0.05594),
                   (0.05846, 0.05738)]
RECORDED_CLEAR = [(0.05645, 0.096), (0.07059, 0.07555), (0.0688, 0.0679), (0.06173, 0.06877), (0.05818, 0.08499),
                  (0.13411, 0.13824), (0.07046, 0.08893), (0.06845, 0.09242), (0.06346, 0.09264), (0.068, 0.0736),
                  (0.06874, 0.08278), (0.06272, 0.0839), (0.05872, 0.08816), (0.12445, 0.10883), (0.0656, 0.12662),
                  (0.06803, 0.1169)]


class PerfTests(unittest.TestCase):
    def test_summaries_and_budgets(self) -> None:
        summary = perf.summarize("playCopy/1000Entities", "ms", [20.0, 40.0, 25.0, 31.0, 35.0])
        self.assertEqual(summary.samples, 5)
        self.assertEqual(summary.median, 31.0)
        self.assertEqual(summary.maximum, 40.0)
        self.assertEqual(summary.p95, 40.0)
        self.assertAlmostEqual(summary.mean, 30.2)
        self.assertEqual(summary.budget, 30.0)
        self.assertTrue(summary.over_budget)
        untracked = perf.summarize("scene/Physics/frameMs", "ms", [1.0])
        self.assertIsNone(untracked.budget)
        self.assertFalse(untracked.over_budget)
        for invalid in ([], [math.nan]):
            with self.assertRaises(ValueError):
                perf.summarize("x", "ms", invalid)

    def test_nearest_rank_percentile_and_even_medians(self) -> None:
        values = [float(value) for value in range(1, 21)]  # 1 .. 20
        summary = perf.summarize("scene/Timing/simulationMs", "ms", list(reversed(values)))
        self.assertEqual(summary.p95, 19.0)  # rank ceil(0.95 * 20) = 19
        self.assertEqual(summary.median, 10.5)
        self.assertEqual(summary.maximum, 20.0)
        within = perf.summarize("playCopy/1000Entities", "ms", [29.0, 30.0, 31.0, 30.0])
        self.assertFalse(within.over_budget)  # the median equals the budget: not over it
        # M30: the navigation case's budget, about half of FeatureTest's 64 Hz fixed step.
        self.assertEqual(perf.summarize("navigation/150Agents/tickMs", "ms", [4.0]).budget, 8.0)
        self.assertTrue(perf.summarize("navigation/150Agents/tickMs", "ms", [7.0, 9.0, 10.0]).over_budget)
        # M51: the tiled bake of a 1.6 km field, half the call's 600 s timeout.
        self.assertEqual(perf.summarize("navigation/Bake1600m/seconds", "s", [40.0]).budget, 300.0)
        self.assertTrue(perf.summarize("navigation/Bake1600m/seconds", "s", [320.0]).over_budget)
        with self.assertRaises(ValueError):
            perf.summarize("x", "ms", [1.0, math.inf])

    def test_the_report_round_trips_canonically(self) -> None:
        capture = capture_document()
        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            path = Path(directory) / "TestResults" / perf.PERF_REPORT_NAME
            perf.write_perf_report(path, capture)
            text = path.read_text(encoding="utf-8")
            self.assertEqual(json.loads(text), capture)
            self.assertNotIn("\r", text)
            self.assertEqual(perf.read_perf_report(path), capture)
            path.write_text(json.dumps({**capture, "version": 1}), encoding="utf-8")  # before gpuState
            with self.assertRaises(ValueError):
                perf.read_perf_report(path)

    def test_scene_rows_and_malformed_reports(self) -> None:
        frame = perf.metric_to_json(perf.summarize("scene/Physics/frameMs", "ms", [4.0, 5.0]))
        simulation = perf.metric_to_json(perf.summarize("scene/Physics/simulationMs", "ms", [1.0, 2.0]))
        scene = {"scene": "Physics", "ticks": 488, "frameMs": frame, "simulationMs": simulation,
                 "gpuPassMs": {"Opaque": 0.5}, "memory": {"privateStart": 1, "privateEnd": 2, "privatePeak": 3,
                                                          "residentPeak": 4}}
        headless = {**scene, "scene": "Timing", "frameMs": None, "gpuPassMs": {}, "memory": None}
        metrics = sorted([frame, simulation, perf.metric_to_json(perf.summarize("playCopy/1000Entities", "ms", [9.0]))],
                         key=lambda metric: metric["name"])
        capture = capture_document(metrics=metrics, scenes=[scene, headless], warnings=["a warning"])
        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            path = Path(directory) / perf.PERF_REPORT_NAME
            perf.write_perf_report(path, capture)
            text = path.read_text(encoding="utf-8")
            self.assertEqual(text, json.dumps(capture, indent=2, sort_keys=True) + "\n")
            self.assertEqual(perf.read_perf_report(path), capture)

            malformed = [
                capture_document(format="Other"),
                {key: value for key, value in capture.items() if key != "host"},
                capture_document(host={"system": "windows"}),
                capture_document(metrics=list(reversed(metrics))),
                capture_document(scenes=[headless, scene]),
                capture_document(scenes=[{key: value for key, value in scene.items() if key != "memory"}]),
                capture_document(warnings=[1]),
                {key: value for key, value in capture.items() if key != "gpuState"},
                capture_document(gpuState={"fastMs": 0.06, "limitMs": 0.09, "metrics": []}),
                capture_document(gpuState={"referencePass": "Bloom", "fastMs": "fast", "limitMs": 0.09,
                                           "metrics": []}),
                capture_document(gpuState={"referencePass": "Bloom", "fastMs": 0.06, "limitMs": True, "metrics": []}),
                capture_document(gpuState={"referencePass": "Bloom", "fastMs": 0.06, "metrics": []}),
                capture_document(gpuState={"referencePass": "Bloom", "fastMs": 0.06, "limitMs": 0.09, "metrics": [
                    {**perf.gpu_state_to_json(perf.GpuState("a", 4, 4, 0.06, 1.0, True, None)), "name": 7}]}),
                capture_document(gpuState={"referencePass": "Bloom", "fastMs": 0.06, "limitMs": 0.09,
                                           "metrics": [{"name": "b"}]}),
                capture_document(gpuState={"referencePass": "Bloom", "fastMs": 0.06, "limitMs": 0.09, "metrics": [
                    perf.gpu_state_to_json(perf.GpuState("b", 4, 4, 0.06, 1.0, True, None)),
                    perf.gpu_state_to_json(perf.GpuState("a", 4, 4, 0.06, 1.0, True, None))]}),
                *(capture_document(gpuState={"referencePass": "Bloom", "fastMs": 0.06, "limitMs": 0.09, "metrics": [
                    {**perf.gpu_state_to_json(perf.GpuState("a", 4, 4, 0.06, 1.0, True, None)), **change}]})
                  for change in ({"samples": "4"}, {"kept": None}, {"kept": 5}, {"samples": True},
                                 {"referenceMedianMs": "0.06"}, {"referenceRatio": False}, {"keptFraction": None},
                                 {"working": 1}, {"reason": 3})),
            ]
            for document in malformed:
                with self.subTest(document=document):
                    with self.assertRaises(ValueError):
                        perf.write_perf_report(path, document)
            path.write_text("not json", encoding="utf-8")
            with self.assertRaises(ValueError) as raised:
                perf.read_perf_report(path)
            self.assertIn(str(path), str(raised.exception))
            # A failed write leaves the earlier report in place.
            self.assertEqual(path.read_text(encoding="utf-8"), "not json")

    def test_the_look_costs_sum_the_game_views_passes_against_a_baseline(self) -> None:
        # M32 (Docs/Decisions/0047-m32-fog-ssr.md Acceptance 5 and 6): the summed GPU time of the passes fog reaches,
        # from the game view's completed frame only, and each sample with an effect less the median without it.
        stats = {"views": [{"name": "scene", "gpuAvailable": True, "passes": []},
                           {"name": "game", "gpuAvailable": True, "passes": [
                               {"name": "ForwardOpaque", "gpuAvailable": True, "gpuMilliseconds": 1.5},
                               {"name": "Skybox", "gpuAvailable": True, "gpuMilliseconds": 0.25},
                               {"name": "Tonemap", "gpuAvailable": True, "gpuMilliseconds": 9.0},
                               {"name": "SSR", "gpuAvailable": False, "gpuMilliseconds": 4.0}]}]}
        view = Perf.game_view(stats)
        self.assertEqual(Perf.summed_gpu_time(view, Perf.FOG_PASSES), 1.75)
        self.assertIsNone(Perf.summed_gpu_time({"gpuAvailable": False, "passes": []}, Perf.FOG_PASSES))
        self.assertEqual(Perf.game_view({"views": []}), {})
        self.assertEqual(Perf.cost_samples([2.0, 2.5, 1.5], [1.0, 1.25, 0.75]), [1.0, 1.5, 0.5])
        self.assertEqual(len(Perf.ssr_tile_names()), Perf.SSR_COLUMNS * Perf.SSR_ROWS)
        self.assertEqual(sum(1 for op in Perf.ssr_floor_ops() if op["params"]["name"].startswith("Tile")), 35)
        self.assertEqual(perf.BUDGETS["fog/Fog/gpuCostMs"], 0.5)

    def test_a_slow_state_sample_is_detected_on_recorded_traces(self) -> None:
        # ADR 0073 decision 1 item 3 (p10s-perf): every GPU sample carries its frame's Bloom row, the capture's 10th
        # percentile of it is the reference's fast value, and a sample whose reference reads above 1.5 times it was
        # taken in a slow power state. The recorded water trace mixes both states: its ten P8 samples are detected,
        # and the six kept read the P4 state's 0.58 ms where the all-sample median followed the P8 majority; with fewer
        # than half its samples kept the metric is flagged, as is the still sky, all of whose samples were at P8.
        def view(rows: dict[str, float]) -> dict[str, Any]:
            return Perf.game_view(game_stats({**rows, "Tonemap": 0.045}))

        ocean = [Perf.gpu_sample(view({"WaterRefraction": refraction, "Water": water, "Bloom": bloom}),
                                 Perf.WATER_OCEAN_PASSES) for refraction, water, bloom in RECORDED_OCEAN]
        still = [Perf.gpu_sample(view({"SkyLuts": luts, "SkyIbl": ibl, "Sky": sky, "Bloom": bloom}),
                                 Perf.SKY_STATIC_PASSES) for luts, ibl, sky, bloom in RECORDED_STILL_SKY]
        self.assertEqual((perf.GPU_REFERENCE_PASS, perf.GPU_FAST_PERCENTILE, perf.GPU_SLOW_RATIO), ("Bloom", 10, 1.5))
        fast = perf.reference_fast_value(ocean + still)
        self.assertEqual(fast, 0.0601)  # the 3rd lowest of 24 readings
        detected = [sample for sample in ocean if not perf.in_working_state(sample, fast)]
        self.assertEqual(len(detected), 10)
        self.assertTrue(all(sample.reference > 0.5 for sample in detected))
        kept = [sample.value for sample in ocean if perf.in_working_state(sample, fast)]
        self.assertAlmostEqual(statistics.median(kept), 0.58049, places=5)
        self.assertGreater(statistics.median(sample.value for sample in ocean), 2.4)
        used, baseline, state = perf.judge_gpu_samples(Perf.WATER_OCEAN_METRIC, ocean, fast)
        self.assertEqual(baseline, [])
        self.assertEqual((state.samples, state.kept, state.working), (16, 6, False))
        self.assertEqual(used, ocean)
        self.assertIn("6 of 16 samples in the working state", state.reason)
        used, _, state = perf.judge_gpu_samples(Perf.SKY_STATIC_METRIC, still, fast)
        self.assertEqual((state.samples, state.kept, state.working), (8, 0, False))
        self.assertEqual(used, still)
        self.assertGreater(state.reference_ratio, 3.0)

    def test_the_working_state_rule_needs_a_reference_reading_and_enough_kept_samples(self) -> None:
        fast = 0.06
        self.assertTrue(perf.in_working_state(perf.GpuSample(1.0, 0.09), fast))  # exactly 1.5 times: kept
        self.assertFalse(perf.in_working_state(perf.GpuSample(1.0, 0.0901), fast))
        self.assertFalse(perf.in_working_state(perf.GpuSample(1.0, None), fast))  # a frame without the row
        self.assertFalse(perf.in_working_state(perf.GpuSample(1.0, 0.06), None))  # a capture without a reading
        # At least half of a metric's samples kept make the working state's median of them, with their reference's
        # median as a ratio of the fast value; fewer flag it, all its samples used, with its reason.
        self.assertEqual(perf.GPU_MIN_KEPT_FRACTION, 0.5)
        half = samples(*([(1.0, 0.087)] * 8 + [(5.0, 0.6)] * 8))
        used, _, state = perf.judge_gpu_samples("m", half, fast)
        self.assertEqual([sample.value for sample in used], [1.0] * 8)
        self.assertTrue(state.working)
        self.assertIsNone(state.reason)
        self.assertAlmostEqual(state.reference_ratio, 1.45)  # working, but at the limit's edge: it shows
        self.assertEqual(perf.gpu_state_to_json(state)["keptFraction"], 0.5)
        fewer = half[1:] + samples((5.0, 0.6))
        used, _, state = perf.judge_gpu_samples("m", fewer, fast)
        self.assertEqual(used, fewer)
        self.assertEqual((state.kept, state.working), (7, False))
        self.assertIn("7 of 16 samples in the working state", state.reason)
        self.assertAlmostEqual(state.reference_median, 0.6)
        # The recorded SSR floor kept 4 of 16 samples, three at the limit's edge: flagged.
        ssr = samples(*RECORDED_SSR)
        used, _, state = perf.judge_gpu_samples("ssr/Floor8of35/gpuMs", ssr, RECORDED_SSR_FAST)
        self.assertEqual((state.samples, state.kept, state.working), (16, 4, False))
        self.assertEqual(used, ssr)

    def test_the_fast_value_is_a_low_percentile_that_one_unusual_reading_cannot_set(self) -> None:
        # The 10th percentile (nearest rank) of the positive finite readings: one reading far below the rest does not
        # set it, and a few samples' fast value is their lowest.
        readings = samples(*([(1.0, 0.0101)] + [(1.0, 0.06 + index * 0.001) for index in range(19)]))
        self.assertEqual(perf.reference_fast_value(readings), 0.06)  # rank 2 of 20, not the unusual 0.0101
        self.assertEqual(perf.reference_fast_value(samples((1.0, 0.07), (1.0, 0.065), (1.0, 0.08))), 0.065)
        self.assertEqual(perf.reference_fast_value(samples((1.0, None), (1.0, 0.0), (1.0, math.nan), (1.0, 0.07))),
                         0.07)
        self.assertIsNone(perf.reference_fast_value(samples((1.0, None))))
        # So the unusual reading does not drop the samples of the fast state.
        used, _, state = perf.judge_gpu_samples("m", readings, perf.reference_fast_value(readings))
        self.assertTrue(state.working)
        self.assertEqual(state.kept, 20)

    def test_a_cost_is_the_working_states_only_when_its_two_sets_are_in_one_state(self) -> None:
        # The fog's cost is a difference of two sets of samples: it is the working state's only when each set is and
        # their kept samples' Bloom medians lie within a tenth of the fast value. The recorded b8 sets: the one without
        # the Fog kept 7 of 16, so the cost is flagged, and its reason names both sets, not a slow state.
        fogged, clear = samples(*RECORDED_FOGGED), samples(*RECORDED_CLEAR)
        used, baseline, state = perf.judge_gpu_samples("fog/Fog/gpuCostMs", fogged, RECORDED_FOG_FAST, clear)
        self.assertEqual((state.samples, state.kept, state.working), (32, 23, False))
        self.assertEqual((used, baseline), (fogged, clear))
        self.assertIn("16 of 16 with its effect and 7 of 16 without it", state.reason)
        # Both sets kept whole, but in different states (Bloom 0.055 against 0.072 ms): flagged.
        fast = 0.055
        high = samples(*([(1.25, 0.055)] * 8))
        low = samples(*([(1.0, 0.072)] * 8))
        _, _, state = perf.judge_gpu_samples("c", high, fast, low)
        self.assertFalse(state.working)
        self.assertIn("different states", state.reason)
        # In one state: the cost of the kept samples.
        near = samples(*([(1.0, 0.058)] * 6 + [(3.0, 0.2)] * 2))
        used, baseline, state = perf.judge_gpu_samples("c", high, fast, near)
        self.assertTrue(state.working)
        self.assertEqual((len(used), len(baseline), state.kept, state.samples), (8, 6, 14, 16))
        self.assertEqual(Perf.cost_samples([sample.value for sample in used], [sample.value for sample in baseline]),
                         [0.25] * 8)

    def test_a_gpu_sample_is_the_frame_of_a_run_of_rendered_ticks_with_its_reference(self) -> None:
        # Each sample is a play.step of LOOK_SAMPLE_TICKS rendered ticks, longer than the two frames in flight that
        # stats.get's GPU times trail the last frame by, so they are of a frame of the run; it carries the frame's
        # Bloom row (None when the frame has none). A turning sky's sample comes only from a frame that relit the
        # volume.
        class FakeEditor:
            def __init__(self, frames: list[dict[str, Any]]) -> None:
                self.frames = frames
                self.steps: list[dict[str, Any]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                if method == "play.step":
                    self.steps.append(params)
                return self.frames[(len(self.steps) - 1) % len(self.frames)] if method == "stats.get" else {}

        self.assertGreater(Perf.LOOK_SAMPLE_TICKS, 2)
        relit = game_stats({"SkyLuts": 0.004, "SkyIbl": 0.125, "ProbeRelight": 0.003, "Sky": 0.065, "Bloom": 0.06})
        unlit = game_stats({"SkyLuts": 0.004, "SkyIbl": 0.007, "ProbeRelight": None, "Sky": 0.065, "Bloom": 0.06})
        bloomless = game_stats({"SkyLuts": 0.004, "SkyIbl": 0.125, "ProbeRelight": 0.003, "Sky": 0.065})
        editor = FakeEditor([relit, unlit, bloomless])
        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        taken, _ = capture.look_samples(editor, Perf.SKY_TURNING_PASSES, Perf.SKY_TURNING_REQUIRED)
        self.assertEqual(editor.steps, [{"ticks": Perf.LOOK_SAMPLE_TICKS, "render": "Every"}] * Perf.LOOK_SAMPLES)
        unlit_frames = len(range(1, Perf.LOOK_SAMPLES, 3))
        self.assertEqual(len(taken), Perf.LOOK_SAMPLES - unlit_frames)
        self.assertEqual([sample.reference for sample in taken[:2]], [0.06, None])
        self.assertAlmostEqual(taken[0].value, 0.197)
        # The still sky requires nothing: every frame is a sample.
        editor = FakeEditor([relit, unlit, bloomless])
        taken, _ = capture.look_samples(editor, Perf.SKY_STATIC_PASSES)
        self.assertEqual(len(taken), Perf.LOOK_SAMPLES)

    def test_the_capture_judges_its_gpu_metrics_once_every_part_has_run(self) -> None:
        # The reference's fast value is the capture's 10th percentile over every metric's samples; each metric keeps
        # its working-state samples, a flagged one warns with its reason, and the fog's cost is its kept sets'
        # difference. Perf.json's gpuState names each metric's samples, kept fraction, reference median and ratio.
        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        self.assertIsNone(capture.finish_gpu_metrics())
        underwater = samples(*([(0.25, 0.06)] * 12 + [(0.75, 0.2)] * 4))
        still = samples(*((luts + ibl + sky, bloom) for luts, ibl, sky, bloom in RECORDED_STILL_SKY))
        fogged = samples(*([(1.25, 0.062)] * 4 + [(3.0, 0.2)] * 2))
        clear = samples(*([(1.0, 0.061)] * 5 + [(2.5, 0.19)]))
        capture.gpu_metric(Perf.WATER_UNDERWATER_METRIC, underwater)
        capture.gpu_metric(Perf.SKY_STATIC_METRIC, still, ", a detail")
        capture.gpu_metrics.append(Perf.GpuMetricSamples("fog/Fog/gpuCostMs", fogged, baseline=clear))
        capture.gpu_metric(Perf.MIRROR_METRIC, [])
        state = capture.finish_gpu_metrics()
        medians = {metric.name: metric.median for metric in capture.metrics}
        self.assertAlmostEqual(medians[Perf.WATER_UNDERWATER_METRIC], 0.25)
        self.assertAlmostEqual(medians["fog/Fog/gpuCostMs"], 0.25)
        self.assertAlmostEqual(medians[Perf.SKY_STATIC_METRIC], statistics.median(sample.value for sample in still))
        self.assertNotIn(Perf.MIRROR_METRIC, medians)
        self.assertEqual(len(capture.warnings), 2)
        self.assertIn(f"{Perf.MIRROR_METRIC}: the game view reported no GPU times", capture.warnings[0])
        self.assertIn(f"{Perf.SKY_STATIC_METRIC}: not the GPU's working state's: 0 of 8 samples", capture.warnings[1])
        self.assertEqual((state["referencePass"], state["fastMs"]), ("Bloom", 0.06))  # the 4th lowest of 36
        self.assertAlmostEqual(state["limitMs"], 0.09)
        self.assertEqual([(entry["name"], entry["samples"], entry["kept"], entry["working"])
                          for entry in state["metrics"]],
                         [("fog/Fog/gpuCostMs", 12, 9, True), (Perf.SKY_STATIC_METRIC, 8, 0, False),
                          (Perf.WATER_UNDERWATER_METRIC, 16, 12, True)])
        underwater_state = state["metrics"][2]
        self.assertEqual((underwater_state["keptFraction"], underwater_state["referenceMedianMs"],
                          underwater_state["referenceRatio"], underwater_state["reason"]), (0.75, 0.06, 1.0, None))
        self.assertIn("0 of 8 samples", state["metrics"][1]["reason"])
        # The document holding it round-trips.
        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            path = Path(directory) / perf.PERF_REPORT_NAME
            document = capture_document(gpuState=state)
            perf.write_perf_report(path, document)
            self.assertEqual(perf.read_perf_report(path), document)
        # Without a single reference reading the state is unknown: a warning, every metric of all its samples.
        blind = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        blind.gpu_metric(Perf.WATER_OCEAN_METRIC, samples((0.5, None), (0.75, None), (1.0, None)))
        state = blind.finish_gpu_metrics()
        self.assertEqual((state["fastMs"], state["limitMs"]), (None, None))
        self.assertEqual([metric.median for metric in blind.metrics], [0.75])
        self.assertIn("no GPU sample's frame had a Bloom row", blind.warnings[0])

    def test_a_capture_without_the_look_part_warns_that_it_judges_its_state_alone(self) -> None:
        # The fast value assumes some of the capture's samples met the GPU's fastest state, which the look part's sea
        # and minimap give; a partial capture (--only foliage) judges within itself and says so.
        foliage = samples(*([(0.9, 0.19)] * 6 + [(1.5, 0.3)] * 2))
        for partial, warned in ((True, 1), (False, 0)):
            capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
            capture.gpu_metric(Perf.FOLIAGE_GPU_METRIC, foliage)
            capture.finish_gpu_metrics(partial=partial)
            self.assertEqual(len(capture.warnings), warned)
            if warned:
                self.assertIn("judged within this capture alone", capture.warnings[0])

    def test_the_fog_cost_measures_with_and_without_the_fog_in_one_opening_of_its_scene(self) -> None:
        # M32's review: the capture opened the fog's scene again after removing its Fog, which the editor refuses for
        # the active scene, so the metric was never captured. The editor's refusal stands in a fake client here.
        class FakeEditor:
            def __init__(self) -> None:
                self.active = ""
                self.calls: list[str] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                if method == "scene.open":
                    if params["path"] == self.active:
                        raise engine_client.EngineError(method, -32000, "already open as the active scene", {})
                    self.active = params["path"]
                return {}

        class FixedSamples(Perf.Capture):
            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                fogged = client.calls.count("entity.update") == 1
                values = [1.25, 1.5, 1.0, 1.25] if fogged else [1.0, 1.0, 1.0, 1.0]
                return samples(*((value, 0.06) for value in values)), {}

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.fog_cost(editor)
        self.assertEqual(capture.warnings, [])
        # Its bloom on (the reference row), the samples with the Fog, then without it, in one opening of the scene.
        self.assertEqual(editor.calls, ["scene.open", "entity.update", "entity.update"])
        self.assertEqual(capture.metrics, [])  # judged once every part has run
        capture.finish_gpu_metrics()
        self.assertEqual([metric.name for metric in capture.metrics], ["fog/Fog/gpuCostMs"])
        self.assertEqual(capture.metrics[0].median, 0.25)

    def test_the_mirror_cost_sums_the_reflection_rows_of_a_room_of_three_mirrors(self) -> None:
        # M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): reflections/Mirrors3/gpuMs sums the slots'
        # rows, each a mirror's whole view, over a generated room whose three Quad mirrors carry a PlanarReflection;
        # budget 2 ms.
        stats = {"views": [{"name": "game", "gpuAvailable": True, "passes": [
            {"name": "PlanarReflection0", "gpuAvailable": True, "gpuMilliseconds": 0.5},
            {"name": "PlanarReflection1", "gpuAvailable": True, "gpuMilliseconds": 0.25},
            {"name": "PlanarReflection2", "gpuAvailable": True, "gpuMilliseconds": 0.125},
            {"name": "ForwardOpaque", "gpuAvailable": True, "gpuMilliseconds": 3.0}]}]}
        self.assertEqual(Perf.summed_gpu_time(Perf.game_view(stats), Perf.MIRROR_PASSES), 0.875)
        mirrors = [op for op in Perf.mirror_room_ops() if "PlanarReflection" in op["params"]["components"]]
        self.assertEqual(len(mirrors), Perf.MIRROR_COUNT)
        for mirror in mirrors:
            self.assertEqual(mirror["params"]["components"]["MeshRenderer"]["Mesh"], "engine://Meshes/Quad")
        self.assertEqual(perf.BUDGETS[Perf.MIRROR_METRIC], 2.0)

    def test_the_replay_part_ends_the_session_its_replays_leave_paused(self) -> None:
        # The lead's ordering fix at phase 9's landing: input.replay leaves its session paused at the replay's end, and
        # the water part's play.start after it was refused while that session was active, so the replay part ends it.
        class FakeEditor:
            def __init__(self, fail: bool) -> None:
                self.calls: list[str] = []
                self.fail = fail
                self.session = False

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                if method == "input.replay":
                    if self.fail:
                        raise engine_client.EngineError(method, -32000, "the replay cannot be read", {})
                    self.session = True
                    return {"finalTick": 400}
                if method == "play.stop":
                    if not self.session:
                        raise engine_client.EngineError(method, -32000, "no play session", {})
                    self.session = False
                return {}

        capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
        editor = FakeEditor(fail=False)
        capture.replay(editor)
        self.assertEqual(editor.calls, ["input.replay"] * Perf.REPLAY_RUNS + ["play.stop"])
        self.assertFalse(editor.session)
        self.assertEqual([metric.name for metric in capture.metrics], ["replay/Determinism/tickMs"])
        self.assertEqual(capture.warnings, [])
        # A replay that fails before it starts a session: its warning alone, the stop that finds none not reported.
        failed = Perf.Capture(Console(json_mode=True), engine_client, "none")
        editor = FakeEditor(fail=True)
        failed.replay(editor)
        self.assertEqual(editor.calls, ["input.replay", "play.stop"])
        self.assertEqual(failed.metrics, [])
        self.assertEqual(len(failed.warnings), 1)
        self.assertIn("the replay cannot be read", failed.warnings[0])

    def test_the_replay_part_fingerprints_a_town_against_its_two_budgets(self) -> None:
        """M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3J): the fingerprint town, its
        script, its two metrics, the call's in-script time, interleaved with the call-free chunks, and their budgets
        after M72's (phase 14's ledger, in train order)."""
        self.assertEqual(perf.BUDGETS[Perf.FINGERPRINT_TOWN_METRIC], 0.5)
        self.assertEqual(perf.BUDGETS[Perf.FINGERPRINT_LENS_METRIC], 0.1)
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.AUDIO_AUDIBILITY_METRIC) + 1], Perf.FINGERPRINT_TOWN_METRIC)
        self.assertEqual(budgets[budgets.index(Perf.FINGERPRINT_TOWN_METRIC) + 1], Perf.FINGERPRINT_LENS_METRIC)
        ops = Perf.fingerprint_town_ops()
        names = [op["params"]["name"] for op in ops]
        citizens = [name for name in names if name.startswith("Citizen")]
        props = [name for name in names if name.startswith("Prop")]
        gears = [name for name in names if name.startswith("Gear")]
        buildings = [op for op in ops if op["params"]["name"].startswith("Building")]
        self.assertEqual(len(citizens), Perf.FINGERPRINT_CITIZENS)
        self.assertEqual(len(props), Perf.FINGERPRINT_PROPS)
        self.assertEqual(len(gears), Perf.FINGERPRINT_GEARS)
        self.assertEqual(len(buildings), Perf.FINGERPRINT_BUILDINGS)
        # 25 citizens of ten entities and the 250 props: the town's 275 fingerprints.
        parts = [op for op in ops if op["params"].get("parent", "").startswith("/Citizen")]
        self.assertEqual(len(parts), Perf.FINGERPRINT_CITIZENS * Perf.FINGERPRINT_CITIZEN_PARTS)
        self.assertTrue(all("MaterialParameters" in op["params"]["components"] for op in parts))
        self.assertEqual(Perf.FINGERPRINT_CITIZENS + Perf.FINGERPRINT_PROPS, 275)
        batches = Perf.fingerprint_town_batches()
        self.assertEqual(sum(len(batch) for batch in batches), len(ops))
        self.assertTrue(all(len(batch) <= Perf.EDIT_BATCH_OPS for batch in batches))
        source = Perf.fingerprint_source()
        self.assertIn("for index = 0, 24 do", source)
        self.assertIn("for index = 0, 249 do", source)
        self.assertIn("table.move(self.Citizens, 1, 12, 1, {})", source)
        self.assertEqual(Perf.FINGERPRINT_MODES, ("None", "Town275", "Lens12"))
        # The call itself is timed in the script (the W71.2 review, the lead's approval of decision 3J's method).
        self.assertIn("local started = Time.GetRealTime()", source)
        self.assertIn("self.CallSeconds += Time.GetRealTime() - started", source)
        # Each chunk's read returns one table (script.eval's value an object), never a table inside an array: the code
        # is sent as it is, not formatted.
        read_return = "return { Seconds = lens.CallSeconds, Calls = lens.Calls }"
        self.assertTrue(Perf.FINGERPRINT_READ_CODE.endswith(read_return), Perf.FINGERPRINT_READ_CODE)

        class FakeEditor:
            def __init__(self, missed_call: bool = False) -> None:
                self.calls: list[str] = []
                self.modes: list[str] = []
                self.steps: list[int] = []
                self.missed_call = missed_call

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                if method == "play.step":
                    self.steps.append(params["ticks"])
                    return {"ticks": params["ticks"]}
                if method == "script.eval" and params["code"] == Perf.FINGERPRINT_READ_CODE:
                    calls = 0 if self.modes[-1] == "None" else self.steps[-1] - int(self.missed_call)
                    return {"value": {"Seconds": 0.0003 * calls, "Calls": calls}}
                if method == "script.eval":
                    self.modes.append(params["code"].split('"')[-2])
                return {}

        capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
        editor = FakeEditor()
        capture.fingerprint(editor)
        self.assertEqual(editor.modes, list(Perf.FINGERPRINT_MODES) * Perf.SCENE_CHUNKS)
        # The warm-up lets the props come to rest before the first chunk.
        self.assertEqual(editor.steps[0], Perf.FINGERPRINT_WARM_UP_TICKS)
        self.assertEqual(editor.steps[1:], [Perf.SCENE_CHUNK_TICKS] * (len(Perf.FINGERPRINT_MODES) * Perf.SCENE_CHUNKS))
        self.assertEqual([metric.name for metric in capture.metrics],
                         [Perf.FINGERPRINT_TOWN_METRIC, Perf.FINGERPRINT_LENS_METRIC])
        # Each metric is the script's call time per tick, never a play.step difference.
        for metric in capture.metrics:
            self.assertAlmostEqual(metric.median, 0.3)
        self.assertEqual(editor.calls[-1], "play.stop")
        self.assertEqual(capture.warnings, [])

        # A chunk whose call count is not its tick count makes both metrics a warning.
        missed = Perf.Capture(Console(json_mode=True), engine_client, "none")
        missed_editor = FakeEditor(missed_call=True)
        missed.fingerprint(missed_editor)
        self.assertEqual(missed.metrics, [])
        self.assertEqual(len(missed.warnings), 2)
        self.assertTrue(all("times in" in warning for warning in missed.warnings))
        self.assertEqual(missed_editor.calls[-1], "play.stop")

    def test_the_replay_part_records_the_town_for_35_minutes_with_exact_tables(self) -> None:
        """M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3J): replay/Town35MinExact/MiB,
        its budget after the fingerprint metrics, the recording's 126,000 ticks in 6,000-tick steps with divergence
        Exact, and the written file's size."""
        self.assertEqual(perf.BUDGETS[Perf.TOWN_RECORDING_METRIC], 8.0)
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.FINGERPRINT_LENS_METRIC) + 1], Perf.TOWN_RECORDING_METRIC)
        self.assertEqual(Perf.TOWN_RECORDING_TICKS, 35 * 60 * 60)
        # A blob of eight world parts, three set entries and no removal.
        blob = bytes([8]) + bytes(64) + bytes([3]) + bytes(27) + bytes([0])
        self.assertEqual(Perf.divergence_set_count(blob), 3)
        self.assertEqual(Perf.divergence_set_count(bytes([0, 0x81, 0x01])), 129)

        class FakeEditor:
            def __init__(self, project: Path) -> None:
                self.project = project
                self.calls: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "play.step":
                    return {"ticks": params["ticks"]}
                if method == "input.record" and params["action"] == "Stop":
                    written = self.project / params["path"]
                    written.parent.mkdir(parents=True, exist_ok=True)
                    tables = [base64.b64encode(blob).decode() for _ in range(3)]
                    checkpoints = [{"Tick": 60, "Changes": tables[0]}, {"Tick": 120, "Changes": tables[1]}]
                    document = {"Checkpoints": checkpoints, "FinalChanges": tables[2], "Padding": "x" * (1024 * 1024)}
                    written.write_bytes(json.dumps(document).encode())
                return {}

        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            project = Path(directory)
            capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
            editor = FakeEditor(project)
            capture.town_recording(editor, project)
            self.assertEqual(capture.warnings, [])
            start = {"action": "Start", "scene": Perf.FINGERPRINT_SCENE, "divergence": "Exact"}
            self.assertEqual(editor.calls[0], ("input.record", start))
            steps = [params["ticks"] for method, params in editor.calls if method == "play.step"]
            calls = Perf.TOWN_RECORDING_TICKS // Perf.TOWN_RECORDING_STEP_TICKS
            self.assertEqual(steps, [Perf.TOWN_RECORDING_STEP_TICKS] * calls)
            self.assertEqual(editor.calls[-2], ("input.record", {"action": "Stop", "path": Perf.TOWN_RECORDING_REPLAY}))
            self.assertEqual(editor.calls[-1][0], "play.stop")
            self.assertEqual([metric.name for metric in capture.metrics], [Perf.TOWN_RECORDING_METRIC])
            size = (project / Perf.TOWN_RECORDING_REPLAY).stat().st_size
            self.assertAlmostEqual(capture.metrics[0].median, size / (1024.0 * 1024.0))

            # A file without its tables is a warning, never a metric.
            class Empty(FakeEditor):
                def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                    result = super().call(method, params, timeout)
                    if method == "input.record" and params["action"] == "Stop":
                        (self.project / params["path"]).write_bytes(b'{"Checkpoints": []}')
                    return result

            empty = Perf.Capture(Console(json_mode=True), engine_client, "none")
            empty.town_recording(Empty(project), project)
            self.assertEqual(empty.metrics, [])
            self.assertEqual(len(empty.warnings), 1)
            self.assertIn(Perf.TOWN_RECORDING_METRIC, empty.warnings[0])

    def test_the_water_part_floats_64_four_pontoon_boats_against_its_budget(self) -> None:
        """M47 (Docs/Decisions/0065-m47-water.md decision 3): water/Buoyancy64/tickMs's scene and budget."""
        self.assertIn("water", Perf.CAPTURE_PARTS)
        self.assertEqual(perf.BUDGETS[Perf.WATER_BUOYANCY_METRIC], 1.0)
        ops = Perf.water_buoyancy_ops()
        seas = [op for op in ops if "Water" in op["params"].get("components", {})]
        boats = [op for op in ops if "Buoyancy" in op["params"].get("components", {})]
        pontoons = [op for op in ops if "BoxCollider" in op["params"].get("components", {})]
        self.assertEqual(len(seas), 1)
        self.assertEqual(len(boats), Perf.WATER_BOATS)
        self.assertEqual(len(pontoons), 4 * Perf.WATER_BOATS)
        for boat in boats:
            self.assertEqual(boat["params"]["components"]["RigidBody"]["Type"], "Dynamic")

    def test_the_animation_part_walks_100_rigs_on_a_slope_with_and_without_their_animator_iks(self) -> None:
        """M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3L): the animation part's two scenes, its two
        metrics and its one budget."""
        self.assertEqual(Perf.CAPTURE_PARTS[9:11], ("audio", "animation"))
        self.assertEqual(perf.BUDGETS[Perf.ANIMATION_IK_METRIC], 2.0)
        self.assertNotIn(Perf.ANIMATION_PLAIN_METRIC, perf.BUDGETS)
        for solving in (False, True):
            ops = Perf.animation_ops(solving)
            rigs = [op for op in ops if op["method"] == "prefab.instantiate"]
            updates = [op for op in ops if op["method"] == "entity.update"]
            self.assertEqual(len(rigs), Perf.ANIMATION_CHARACTERS)
            self.assertEqual(len(updates), Perf.ANIMATION_CHARACTERS)
            self.assertEqual(len(Perf.batches(ops)), 1)
            # Every instance comes before the updates of the Armatures it makes.
            self.assertLess(max(ops.index(op) for op in rigs), min(ops.index(op) for op in updates))
            solved = [op for op in updates if "AnimatorIk" in op["params"]["components"]]
            self.assertEqual(len(solved), Perf.ANIMATION_CHARACTERS if solving else 0)
            for op in updates:
                layers = op["params"]["components"]["Animator"]["Layers"]
                self.assertEqual([layer["Clip"] for layer in layers], [Perf.ANIMATION_WALK])
            # Each rig's soles on the slope: its height is tan(30 degrees) times its x.
            for op in rigs:
                x, y, _ = op["params"]["transform"]["Translation"]
                self.assertAlmostEqual(y, x * Perf.ANIMATION_SLOPE_RISE, places=3)

    def test_the_animation_part_keeps_both_metrics_when_its_profiler_capture_fails(self) -> None:
        # W57.3's review: the solving pass's zone is printed from a profiler capture of its own, whose failure is one
        # warning under the zone's name and costs neither metric.
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[str] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                if method == "play.step":
                    return {"ticks": params["ticks"]}
                if method == "profiler.capture":
                    raise engine_client.EngineError(method, -32000, "the profiler is busy", {})
                return {}

        capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
        editor = FakeEditor()
        capture.animation(editor)
        self.assertEqual([metric.name for metric in capture.metrics],
                         [Perf.ANIMATION_IK_METRIC, Perf.ANIMATION_PLAIN_METRIC])
        self.assertEqual(len(capture.warnings), 1)
        self.assertIn(Perf.ANIMATION_PASS_ZONE, capture.warnings[0])
        self.assertIn("the profiler is busy", capture.warnings[0])
        # Both sessions and the profiled one are stopped.
        self.assertEqual(editor.calls.count("play.start"), editor.calls.count("play.stop"))

    def test_the_navigation_crowd_part_walks_200_agents_through_each_other(self) -> None:
        """M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3I): navigation/Crowd200/tickMs's scene and budget.
        The copy of NavigationCrowd.scene loses its own agents, and 200 scriptless Crab agents in two groups walk toward
        each other along X, no two closer than two Crab radii (0.4 m) at the start."""
        self.assertEqual(perf.BUDGETS[Perf.NAVIGATION_CROWD_METRIC], 3.0)
        # The first of phase 11's budgets: right after phase 10's last (M54's terrain layers), whatever the later
        # landers append after it (M60's photo and M59's decals budgets at the landing).
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.TERRAIN_LAYERS_METRIC) + 1], Perf.NAVIGATION_CROWD_METRIC)
        ops = Perf.navigation_crowd_ops()
        self.assertEqual(ops[0], {"method": "entity.destroy",
                                  "params": {"entities": ["/Crabs", "/Herd", "/Watcher", "/Stray"]}})
        self.assertEqual(ops[1]["params"]["entity"], "/Cartographer")
        agents = ops[2:]
        self.assertEqual(len(agents), 200)
        self.assertEqual(len(Perf.batches(ops)), 1)
        starts = []
        for op in agents:
            components = op["params"]["components"]
            self.assertEqual(sorted(components), ["NavAgent", "Transform"])
            agent = components["NavAgent"]
            self.assertEqual(agent["AgentType"], "Crab")
            x, _, z = components["Transform"]["Translation"]
            # Each group walks toward the other.
            self.assertEqual(agent["DesiredVelocity"], [-2.0 if x > 0 else 2.0, 0.0, 0.0])
            self.assertLessEqual(abs(z), 3.2)
            starts.append((x, z))
        self.assertEqual(sum(1 for x, _ in starts if x < 0), 100)
        closest = min(((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2) ** 0.5
                      for index, a in enumerate(starts) for b in starts[index + 1:])
        self.assertGreater(closest, 0.4)

    def test_the_navigation_crowd_part_walks_the_cartographer_across_and_stops_its_session(self) -> None:
        # M62 decision 3I: the warm-up step holds MoveY at -1, which walks the Cartographer along +Z through the
        # crossing; an engine error leaves the metric uncaptured with one warning, and the session is stopped either
        # way.
        class FakeEditor:
            def __init__(self, failing: str = "") -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.failing = failing

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == self.failing:
                    raise engine_client.EngineError(method, -32000, "the editor is busy", {})
                if method == "play.step":
                    return {"ticks": params["ticks"]}
                return {}

        capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
        editor = FakeEditor()
        capture.navigation_crowd(editor)
        self.assertEqual(capture.warnings, [])
        self.assertEqual([metric.name for metric in capture.metrics], [Perf.NAVIGATION_CROWD_METRIC])
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:5], ["scene.open", "scene.save", "edit.batch", "scene.save", "play.start"])
        self.assertEqual(methods[-1], "play.stop")
        warm_up = editor.calls[5][1]
        self.assertEqual(warm_up["input"], [{"tick": 0, "type": "Action", "name": "MoveY", "value": -1.0}])
        self.assertEqual(methods.count("play.step"), 1 + Perf.SCENE_CHUNKS)
        failed = Perf.Capture(Console(json_mode=True), engine_client, "none")
        failing = FakeEditor("play.step")
        failed.navigation_crowd(failing)
        self.assertEqual(failed.metrics, [])
        self.assertEqual(len(failed.warnings), 1)
        self.assertIn(Perf.NAVIGATION_CROWD_METRIC, failed.warnings[0])
        self.assertIn("not captured", failed.warnings[0])
        self.assertEqual([method for method, _ in failing.calls][-1], "play.stop")

    def test_the_navigation_town_part_builds_45_buildings_with_55_door_passages_and_25_errands(self) -> None:
        """M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3I): navigation/Town45/switchTickMs's town
        and budget. 45 walled buildings in a 300 m core, a front doorway's passage each (Door00 to Door44, keys House1
        to House45) and a back one for the first ten (Door45 to Door54, Key "Inn"); 25 citizens, each in its own
        building with its key and an Errand to the building 20 along, and the doors' switcher every 30 fixed steps."""
        self.assertEqual(perf.BUDGETS[Perf.NAVIGATION_TOWN_METRIC], 1.5)
        # Phase 14's first budget: right after phase 13's last (M66's volumetric/StormUltra/gpuCostMs).
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.VOLUMETRIC_ULTRA_METRIC) + 1], Perf.NAVIGATION_TOWN_METRIC)
        # No part of its own: phase 13's 16, then phase 14's two new parts, M69's joints and M70's ropes (their merges).
        self.assertEqual(len(Perf.CAPTURE_PARTS), 18)
        ops = Perf.navigation_town_ops()
        self.assertEqual(len(Perf.batches(ops)), 1)
        created = {op["params"]["name"]: op["params"]["components"] for op in ops}
        self.assertEqual(len(created), len(ops), "every entity has a name of its own")
        doors = {name: components for name, components in created.items() if "NavPassage" in components}
        self.assertEqual(sorted(doors), [f"Door{index:02}" for index in range(55)])
        self.assertEqual([doors[f"Door{index:02}"]["NavPassage"]["Key"] for index in range(45)],
                         [f"House{index + 1}" for index in range(45)])
        self.assertEqual({doors[f"Door{index:02}"]["NavPassage"]["Key"] for index in range(45, 55)}, {"Inn"})
        houses = {name[:7] for name in created if name.startswith("House")}
        self.assertEqual(len(houses), 45)
        for name, components in doors.items():
            x, _, z = components["Transform"]["Translation"]
            self.assertLessEqual(max(abs(x), abs(z)), 150.0, name)
        citizens = [components for name, components in created.items() if name.startswith("PerfCitizen")]
        self.assertEqual(len(citizens), 25)
        for index, citizen in enumerate(citizens):
            self.assertEqual(citizen["NavAgent"]["AgentType"], "Citizen")
            self.assertIn(f"House{index + 1}", citizen["NavAccess"]["Keys"])
            errand = citizen["Script"]["Scripts"][0]
            self.assertEqual(errand["Script"], "Assets/Scripts/NavigationPassages/Errand.luau")
            self.assertNotEqual(errand["Fields"]["Goal"], citizen["Transform"]["Translation"])
        switcher = created["PerfDoors"]["Script"]["Scripts"][0]
        self.assertEqual((switcher["Script"], switcher["Fields"]["CycleTicks"]), (Perf.NAVIGATION_TOWN_DOORS, 30))
        # The switcher's and the re-plan count's Luau take the town's counts: 55 doors, three a switch, 25 citizens.
        self.assertEqual(Perf.NAVIGATION_TOWN_DOOR_COUNT, len(doors))
        self.assertIn("local DOORS = 55\nlocal SWITCHED = 3\n", Perf.NAVIGATION_TOWN_DOORS_SOURCE)
        self.assertNotIn("@", Perf.NAVIGATION_TOWN_DOORS_SOURCE)
        self.assertIn("for index = 0, 24 do", Perf.NAVIGATION_TOWN_REPLANS_CODE)
        navigation = created["Navigation"]["Navigation"]
        self.assertEqual([agent["Name"] for agent in navigation["AgentTypes"]], ["Citizen"])

    def test_the_navigation_town_part_times_the_switching_ticks_fixed_steps_and_stops_its_session(self) -> None:
        # M73 decision 3I and the W73.3 record: the town plays in real time under a profiler.capture; the metric is the
        # durations of the fixed steps (PlaySession::FixedStep) that hold the passage events' zone, the others printed;
        # a capture with fewer than NAVIGATION_TOWN_SWITCHES of them, a run without a re-plan, a bake that left a
        # passage empty or an engine error leaves it uncaptured with one warning, and the session is stopped either way.
        def step(start: float, duration: float, switching: bool) -> list[dict[str, Any]]:
            events = [{"ph": "X", "name": Perf.SUB_SCENES_STEP_ZONE, "ts": start, "dur": duration, "tid": 1}]
            if switching:
                events.append({"ph": "X", "name": Perf.NAVIGATION_TOWN_MARKER_ZONE, "ts": start + 10.0, "dur": 100.0,
                               "tid": 1})
            return events

        events = []
        for index in range(30):
            switching = index % 3 == 0
            events += step(10000.0 * index, 1200.0 if switching else 400.0, switching)
        self.assertEqual(Perf.marked_step_durations_ms(events, Perf.NAVIGATION_TOWN_MARKER_ZONE),
                         ([1.2] * 10, [0.4] * 20))

        class FakeEditor:
            def __init__(self, directory: Path, failing: str = "", switches: int = 10, replans: int = 4,
                         empty: bool = False) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.failing = failing
                self.replans = replans
                self.empty = empty
                self.trace = directory / "trace.json"
                trace_events = []
                for index in range(30):
                    trace_events += step(10000.0 * index, 1200.0 if index < switches else 400.0, index < switches)
                self.trace.write_text(json.dumps({"traceEvents": trace_events}), encoding="utf-8")

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == self.failing:
                    raise engine_client.EngineError(method, -32000, "the editor is busy", {})
                if method == "navigation.bake":
                    return {"emptyPassages": [{"name": "Door07"}] if self.empty else []}
                if method == "profiler.capture":
                    return {"path": str(self.trace)}
                if method == "script.eval":
                    return {"value": self.replans}
                return {}

        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
            editor = FakeEditor(Path(directory))
            capture.navigation_town(editor)
            self.assertEqual(capture.warnings, [])
            self.assertEqual([metric.name for metric in capture.metrics], [Perf.NAVIGATION_TOWN_METRIC])
            self.assertEqual((capture.metrics[0].samples, capture.metrics[0].median), (10, 1.2))
            methods = [method for method, _ in editor.calls]
            self.assertEqual(methods, ["script.write", "scene.new", "edit.batch", "scene.save", "navigation.bake",
                                       "scene.save", "play.start", "profiler.capture", "script.eval", "play.stop"])
            self.assertEqual(editor.calls[6][1], {"lockstep": False})
            self.assertEqual(editor.calls[7][1], {"frames": Perf.NAVIGATION_TOWN_PROFILE_FRAMES})
            for failing, kwargs in (("profiler.capture", {}), ("", {"switches": Perf.NAVIGATION_TOWN_SWITCHES - 1}),
                                    ("", {"replans": 0}), ("", {"empty": True})):
                failed = Perf.Capture(Console(json_mode=True), engine_client, "none")
                broken = FakeEditor(Path(directory), failing, **kwargs)
                failed.navigation_town(broken)
                self.assertEqual(failed.metrics, [], (failing, kwargs))
                self.assertEqual(len(failed.warnings), 1, (failing, kwargs))
                self.assertIn(Perf.NAVIGATION_TOWN_METRIC, failed.warnings[0])
                self.assertIn("not captured", failed.warnings[0])
                calls = [method for method, _ in broken.calls]
                self.assertEqual("play.start" in calls, calls[-1] == "play.stop", (failing, kwargs))

    def test_the_water_look_sums_the_surfaces_rows_and_the_underwater_row_of_a_generated_sea(self) -> None:
        """M47 (Docs/Decisions/0065-m47-water.md decision 3): water/Ocean/gpuMs sums the WaterRefraction and Water rows,
        water/Underwater/gpuMs is the Underwater row; budgets 1.0 and 0.3 ms."""
        stats = {"views": [{"name": "game", "gpuAvailable": True, "passes": [
            {"name": "WaterRefraction", "gpuAvailable": True, "gpuMilliseconds": 0.125},
            {"name": "Water", "gpuAvailable": True, "gpuMilliseconds": 0.5},
            {"name": "Underwater", "gpuAvailable": True, "gpuMilliseconds": 0.25},
            {"name": "SSR", "gpuAvailable": True, "gpuMilliseconds": 2.0}]}]}
        view = Perf.game_view(stats)
        self.assertEqual(Perf.summed_gpu_time(view, Perf.WATER_OCEAN_PASSES), 0.625)
        self.assertEqual(Perf.summed_gpu_time(view, Perf.WATER_UNDERWATER_PASSES), 0.25)
        self.assertEqual(perf.BUDGETS[Perf.WATER_OCEAN_METRIC], 1.0)
        self.assertEqual(perf.BUDGETS[Perf.WATER_UNDERWATER_METRIC], 0.3)
        ops = Perf.water_look_ops()
        seas = [op["params"]["components"]["Water"] for op in ops if "Water" in op["params"]["components"]]
        self.assertEqual(len(seas), 1)
        self.assertNotIn("Shape", seas[0])  # the default, an Ocean
        rendering = next(op for op in ops if op["params"]["name"] == "Rendering")
        self.assertTrue(rendering["params"]["components"]["PostProcess"]["SsrEnabled"])
        self.assertLess(Perf.WATER_UNDER_POSE["Translation"][1], -sum(wave["Amplitude"] for wave in seas[0]["Waves"]))

    def test_the_water_look_is_captured_only_when_the_view_drew_the_water_and_the_underwater_pass(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[str] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                return {}

        class FixedSamples(Perf.Capture):
            views = ({"waterSurfaces": 1, "underwater": False}, {"waterSurfaces": 1, "underwater": True})

            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                under = passes == Perf.WATER_UNDERWATER_PASSES
                values = [0.25, 0.125, 0.5, 0.25, 0.25] if under else [1.0, 0.75, 0.5, 0.75, 0.75]
                return samples(*((value, 0.06) for value in values)), self.views[1 if under else 0]

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.water_look_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual(editor.calls, ["scene.new", "edit.batch", "scene.save", "entity.update"])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.WATER_OCEAN_METRIC, 0.75), (Perf.WATER_UNDERWATER_METRIC, 0.25)])
        dropped = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        dropped.views = ({"waterSurfaces": 0}, {"waterSurfaces": 1, "underwater": False})
        dropped.water_look_cost(FakeEditor())
        self.assertIsNone(dropped.finish_gpu_metrics())
        self.assertEqual(dropped.metrics, [])
        self.assertEqual(len(dropped.warnings), 2)
        self.assertIn("drew no water", dropped.warnings[0])
        self.assertIn("did not record the Underwater pass", dropped.warnings[1])

    def test_the_mirror_cost_is_captured_only_when_the_view_drew_the_three_mirrors(self) -> None:
        class FakeEditor:
            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                return {}

        class FixedSamples(Perf.Capture):
            drawn = 3

            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                return (samples((1.5, 0.06), (1.25, 0.06), (1.0, 0.06), (1.25, 0.06), (4.0, 0.2)),
                        {"planarReflections": self.drawn})

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        capture.mirror_cost(FakeEditor())
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([metric.name for metric in capture.metrics], [Perf.MIRROR_METRIC])
        self.assertEqual(capture.metrics[0].median, 1.25)
        dropped = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        dropped.drawn = 2
        dropped.mirror_cost(FakeEditor())
        self.assertIsNone(dropped.finish_gpu_metrics())
        self.assertEqual(dropped.metrics, [])
        self.assertEqual(len(dropped.warnings), 1)
        self.assertIn("drew 2 of the 3", dropped.warnings[0])

    def test_the_static_scenery_is_20000_static_entities_in_49_cells_in_bounded_batches(self) -> None:
        # M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3 and its W43.3 record): a Static root over 10,000
        # pairs of a root and its built-in mesh child on a 2 m grid, each child made after its parent, in edit.batch
        # calls of at most 1,000 ops; budget 2 ms for the frame, none for the state hash.
        ops = Perf.static_scenery_ops()
        self.assertEqual(len(ops), 3 + 2 * Perf.STATIC_PAIRS)
        self.assertEqual(Perf.STATIC_PAIRS, 10000)
        self.assertEqual(ops[0]["params"], {"name": "Scenery", "components": {"Static": {}}})
        made = {"/Scenery"}
        meshes: list[dict[str, Any]] = []
        for op in ops[3:]:
            params = op["params"]
            self.assertIn(params["parent"], made)
            made.add(f"{params['parent']}/{params['name']}")
            if "MeshRenderer" in params["components"]:
                meshes.append(params)
        self.assertEqual(len(made), 1 + 2 * Perf.STATIC_PAIRS)
        self.assertEqual(len(meshes), Perf.STATIC_PAIRS)
        self.assertEqual({params["components"]["MeshRenderer"]["Mesh"] for params in meshes},
                         {Perf.BUILTIN_CUBE_MESH, "engine://Meshes/Sphere"})
        places = [op["params"]["components"]["Transform"]["Translation"] for op in ops[3::2]]
        cells = {(math.floor(x / 32.0), math.floor(z / 32.0)) for x, _, z in places}
        self.assertEqual(len(cells), 49)
        batches = Perf.static_scenery_batches()
        self.assertTrue(all(0 < len(batch) <= Perf.EDIT_BATCH_OPS for batch in batches))
        self.assertEqual([op for batch in batches for op in batch], ops)
        self.assertEqual(perf.BUDGETS[Perf.STATIC_METRIC], 2.0)
        self.assertNotIn(Perf.STATE_HASH_METRIC, perf.BUDGETS)
        # The parts phase 8 added, in train order (ADR 0060's ledger): M43's staticScenery, then M47's water, which
        # phase 9's parts follow.
        self.assertEqual(Perf.CAPTURE_PARTS[5:7], ("staticScenery", "water"))

    def test_the_static_scenery_is_captured_only_when_the_game_view_drew_its_static_set_alone(self) -> None:
        # The frame per rendered tick of the generated scene, and its play.state round trip less the median of an empty
        # scene's; the scene just saved is played as the active scene (the editor refuses to open it again), the empty
        # one is opened. The editor stands in a fake client here, the timings in fixed samples.
        class FakeEditor:
            def __init__(self, view: dict[str, Any], rebuilds: int) -> None:
                self.active = ""
                self.calls: list[str] = []
                self.stats = {"staticCellRebuilds": rebuilds, "views": [{"name": "scene"}, {"name": "game", **view}]}

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                if method in ("scene.new", "scene.open"):
                    if method == "scene.open" and params["path"] == self.active:
                        raise engine_client.EngineError(method, -32000, "already open as the active scene", {})
                    self.active = params["path"]
                return self.stats if method == "stats.get" else {}

        class FixedSamples(Perf.Capture):
            hashes: list[list[float]] = []  # the static scene's round trips, then the empty one's

            def step_chunks(self, client: Any, render: str) -> list[float]:
                return [7.0, 6.9, 7.1] if render == "None" else []  # per tick, each call's one hash included

            def extraction_ms(self, client: Any) -> float:
                return 0.05

            def state_round_trips(self, client: Any) -> list[float]:
                return self.hashes.pop(0)

        drawn = {"available": True, "cpuMilliseconds": 0.5, "staticItems": Perf.STATIC_PAIRS, "dynamicItems": 0,
                 "staticCells": 49, "staticCellsVisible": 49, "shadowDraws": 4,
                 "passes": [{"name": "ForwardOpaque", "drawCalls": 2}]}
        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        capture.hashes = [[210.0, 207.0, 205.0], [1.0, 1.0, 2.0]]
        editor = FakeEditor(drawn, 0)
        capture.static_scenery(editor)
        self.assertEqual(capture.warnings, [])
        self.assertEqual([metric.name for metric in capture.metrics], [Perf.STATIC_METRIC, Perf.STATE_HASH_METRIC])
        # The tick less its call's hash (207 ms over 30 ticks: 6.9), the view's recording and an extraction.
        self.assertAlmostEqual(capture.metrics[0].median, 0.1 + 0.5 + 0.05)
        self.assertEqual(capture.metrics[0].budget, 2.0)
        self.assertEqual(capture.metrics[1].median, 206.0)  # 207 less the empty scene's median of 1
        self.assertIsNone(capture.metrics[1].budget)
        batches = len(Perf.static_scenery_batches())
        self.assertEqual(editor.calls, ["project.setSettings", "scene.new", "scene.save", "scene.new"]
                         + ["edit.batch"] * batches
                         + ["scene.save", "play.start", "play.step"] + ["play.step", "stats.get"] * Perf.SCENE_CHUNKS
                         + ["play.stop", "scene.open", "play.start", "play.stop"])
        self.assertEqual(editor.active, Perf.STATIC_EMPTY_SCENE)
        for view, rebuilds in (({**drawn, "staticItems": Perf.STATIC_PAIRS - 1}, 0), ({**drawn, "dynamicItems": 1}, 0),
                               (drawn, 1)):
            with self.subTest(view=view, rebuilds=rebuilds):
                dropped = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
                dropped.hashes = [[207.0], [1.0]]
                dropped.static_scenery(FakeEditor(view, rebuilds))
                self.assertEqual(dropped.metrics, [])
                self.assertEqual(len(dropped.warnings), 1)
                self.assertIn("not captured", dropped.warnings[0])

    def test_the_sub_scenes_part_cycles_a_1500_entity_island_beside_a_6000_entity_world(self) -> None:
        # M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decisions 3K and 3N): the island is 1,500 entities
        # under its Static root but for its light, the world 6,000 static meshes under its Static root beside its
        # camera, sun, mover and anchor, each child made after its parent, in edit.batch calls of at most 1,000 ops; the
        # anchor's delay puts the island's preparation and its activation on different ticks within the cycler's 16-tick
        # period (the W50.3 review, finding 1); the activation's budget is 16 ms, the unload has none, and the part is
        # phase 9's first, the eighth (ADR 0060's ledger; a later lander's part follows it).
        for ops, count, root in ((Perf.sub_scenes_island_ops(), 1500, "/IslandRoot"),
                                 (Perf.sub_scenes_world_ops(), 6005, "/Scenery")):
            self.assertEqual(len(ops), count)
            made: set[str] = set()
            for op in ops:
                params = op["params"]
                parent = params.get("parent")
                if parent is not None:
                    self.assertIn(parent, made)
                    self.assertTrue(parent.startswith(root))
                made.add(f"{parent or ''}/{params['name']}")
            batches = Perf.batches(ops)
            self.assertTrue(all(0 < len(batch) <= Perf.EDIT_BATCH_OPS for batch in batches))
            self.assertEqual([op for batch in batches for op in batch], ops)
        island = Perf.sub_scenes_island_ops()
        self.assertEqual(sum(1 for op in island if "RigidBody" in op["params"]["components"]), 50)
        self.assertEqual(sum(1 for op in island if "Script" in op["params"]["components"]), 20)
        world = Perf.sub_scenes_world_ops()
        self.assertEqual(sum(1 for op in world if op["params"].get("parent") == "/Scenery"), 6000)
        anchor = next(op["params"] for op in world if op["params"]["name"] == "Island")
        self.assertEqual(anchor["components"]["SubScene"], {"Scene": Perf.SUB_SCENES_ISLAND, "ActivationDelayTicks": 8})
        self.assertEqual(Perf.SUB_SCENES_ACTIVATION_DELAY_TICKS, 8)
        self.assertIn("% 16 ~= 0", Perf.SUB_SCENES_CYCLER_SOURCE)
        self.assertEqual(perf.BUDGETS[Perf.SUB_SCENES_ACTIVATE_METRIC], 16.0)
        self.assertNotIn(Perf.SUB_SCENES_UNLOAD_METRIC, perf.BUDGETS)
        self.assertEqual(Perf.CAPTURE_PARTS[7], "subScenes")

    def test_the_sub_scenes_part_measures_a_400m_terrain_islands_activation_and_preparation(self) -> None:
        # M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3J): the terrain island is 150 entities under
        # its Static root, a 400 m terrain of the 1,025-sample heightmap 40 m high (M64's 400 m island's parameters)
        # with its collider and a Foliage of two collider layers, 30 static non-convex mesh colliders and 10 scripted
        # entities; the world's anchor names it with ActivationDelayTicks 30, its cycler loading every 64 ticks and
        # unloading 48 after; the activation's budget is 8 ms, after the budget before it, and the preparation's metric
        # has none. The island is M64's 400 m island, one generator for both parts (merged at the landing, the phase 12
        # cross-check's finding 30): its extent and height, and its entities set over the ground at its centre by
        # M64's terrain_ground_height.
        heights = Perf.terrain_heightmap()
        island = Perf.sub_scenes_terrain_island_ops(heights)
        self.assertEqual(len(island), 150)
        self.assertTrue(all(op["params"].get("parent") == "/IslandRoot" for op in island[1:]))
        terrain = island[1]["params"]["components"]
        self.assertEqual(terrain["Terrain"]["Size"],
                         [Perf.TERRAIN_SHADOWS_400M_EXTENT, Perf.TERRAIN_SHADOWS_400M_EXTENT])
        self.assertEqual(terrain["Terrain"]["HeightScale"], Perf.TERRAIN_SHADOWS_400M_HEIGHT_SCALE)
        self.assertEqual(terrain["Terrain"]["Size"], [400.0, 400.0])
        self.assertEqual(terrain["Terrain"]["HeightScale"], 40.0)
        ground = Perf.terrain_ground_height(heights, Perf.TERRAIN_SHADOWS_400M_HEIGHT_SCALE)
        self.assertGreater(ground, 0.0)
        heights_over_ground = {op["params"]["components"]["Transform"]["Translation"][1] - ground
                               for op in island[2:]}
        self.assertEqual({round(height, 6) for height in heights_over_ground}, {2.0, 3.0, 4.0})
        self.assertFalse(hasattr(Perf, "SUB_SCENES_TERRAIN_EXTENT"))
        self.assertFalse(hasattr(Perf, "SUB_SCENES_TERRAIN_HEIGHT_SCALE"))
        self.assertIn("TerrainCollider", terrain)
        self.assertEqual([layer["Collider"] for layer in terrain["Foliage"]["Layers"]], ["Capsule", "Mesh"])
        mesh_colliders = [op["params"]["components"].get("MeshCollider") for op in island]
        self.assertEqual(sum(1 for collider in mesh_colliders if collider and collider.get("Convex") is False), 30)
        self.assertEqual(sum(1 for op in island if "Script" in op["params"]["components"]), 10)
        self.assertEqual(Perf.TERRAIN_RESOLUTION, 1025)
        world = Perf.sub_scenes_world_ops(Perf.SUB_SCENES_TERRAIN_ISLAND, 30, Perf.SUB_SCENES_TERRAIN_CYCLER)
        anchor = next(op["params"] for op in world if op["params"]["name"] == "Island")
        self.assertEqual(anchor["components"]["SubScene"], {"Scene": Perf.SUB_SCENES_TERRAIN_ISLAND,
                                                            "ActivationDelayTicks": 30})
        self.assertEqual(anchor["components"]["Script"]["Scripts"][0]["Script"], Perf.SUB_SCENES_TERRAIN_CYCLER)
        self.assertIn("% 64", Perf.SUB_SCENES_TERRAIN_CYCLER_SOURCE)
        self.assertEqual(perf.BUDGETS[Perf.SUB_SCENES_TERRAIN_ACTIVATE_METRIC], 8.0)
        self.assertNotIn(Perf.SUB_SCENES_TERRAIN_PREPARE_METRIC, perf.BUDGETS)
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.TERRAIN_SHADOWS_400M_METRIC) + 1],
                         Perf.SUB_SCENES_TERRAIN_ACTIVATE_METRIC)

    def test_the_swap_world_is_a_landfall_island_with_rigs_props_a_proxy_and_a_minimap(self) -> None:
        # M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3H and 3I): the swap island is its 1 km
        # terrain with the foliage part's three scatter layers (colliders on the trees and rocks), 64 x 5 props each of
        # a mesh with one of the island's own materials, and 60 walking rigs; the world holds the proxy (the same layers
        # over the island's instances, without colliders), the minimap's 256 x 256 target at every render (its child
        # renders with each activation and unload, the W67.2 review's finding 1) with its raw image, and the anchor
        # whose Proxy it is and whose cycler loads every 120 ticks and unloads 80 into the cycle; the crossing variant
        # adds the Spire, placed at the start, a scatter of its own.
        island = Perf.swap_island_ops()
        terrain = island[1]["params"]["components"]
        self.assertEqual(terrain["Terrain"]["Size"], [Perf.FOLIAGE_EXTENT, Perf.FOLIAGE_EXTENT])
        self.assertIn("TerrainCollider", terrain)
        self.assertEqual([layer.get("Collider") for layer in terrain["Foliage"]["Layers"]], [None, "Capsule", "Mesh"])
        props = [op for op in island if op["params"].get("name", "").startswith("Prop")]
        self.assertEqual(len(props), 320)
        self.assertEqual(len({(op["params"]["components"]["MeshRenderer"]["Mesh"],
                               op["params"]["components"]["MeshRenderer"]["Materials"][0]) for op in props}), 320)
        self.assertIn(Perf.BUILTIN_CUBE_MESH, Perf.SWAP_PROP_MESHES)
        self.assertEqual(sum(1 for op in island if op["method"] == "prefab.instantiate"), 60)
        self.assertEqual(sum(1 for op in island if "Animator" in op["params"].get("components", {})), 60)
        self.assertEqual(sum(Perf.FOLIAGE_GRID[layer] ** 2 for layer in range(3)), 25875)
        world = Perf.swap_world_ops("Assets/Perf/SwapIsland.foliage", False)
        by_name = {op["params"]["name"]: op["params"]["components"] for op in world}
        self.assertEqual(by_name["Landfall"]["SubScene"], {"Scene": Perf.SWAP_ISLAND, "ActivationDelayTicks": 30,
                                                           "Proxy": "/Proxy"})
        self.assertEqual(by_name["Landfall"]["Script"]["Scripts"][0]["Script"], Perf.SWAP_CYCLER)
        self.assertEqual(by_name["Proxy"]["Foliage"]["Instances"], "Assets/Perf/SwapIsland.foliage")
        self.assertEqual([layer.get("Collider") for layer in by_name["Proxy"]["Foliage"]["Layers"]], [None] * 3)
        self.assertEqual(by_name["MinimapCamera"]["CameraTarget"], {"Width": 256, "Height": 256, "UpdateInterval": 1})
        self.assertEqual(by_name["Minimap"]["UiRawImage"], {"Camera": "/MinimapCamera"})
        self.assertNotIn("Spire", by_name)
        crossing = {op["params"]["name"]: op["params"]["components"]
                    for op in Perf.swap_world_ops("Assets/Perf/SwapIsland.foliage", True)}
        self.assertEqual(crossing["Spire"]["SubScene"], {"Scene": Perf.SWAP_SPIRE, "LoadOnStart": True})
        self.assertEqual(len(Perf.swap_spire_ops()[1]["params"]["components"]["Foliage"]["Layers"]), 2)
        self.assertIn("% 120", Perf.SWAP_CYCLER_SOURCE)
        self.assertIn("phase == 80", Perf.SWAP_CYCLER_SOURCE)

    def test_the_swap_frames_metrics_follow_the_terrain_activation_with_s06s_frame_goal(self) -> None:
        # M67 (decision 3I): the swap world's activation and unload windows' largest frame, budgets of S06's 33 ms frame
        # goal, after M65's terrain activation (M66's two follow them: phase 13's ledger).
        self.assertEqual(perf.BUDGETS[Perf.SWAP_FRAMES_METRIC], 33.0)
        self.assertEqual(perf.BUDGETS[Perf.UNLOAD_FRAMES_METRIC], 33.0)
        budgets = list(perf.BUDGETS)
        start = budgets.index(Perf.SUB_SCENES_TERRAIN_ACTIVATE_METRIC) + 1
        self.assertEqual(budgets[start:start + 2], [Perf.SWAP_FRAMES_METRIC, Perf.UNLOAD_FRAMES_METRIC])

    def test_a_swap_window_is_the_marked_frame_and_the_next_four_read_at_its_largest(self) -> None:
        # M67 (decision 3I; the W67.2 review's finding 1): a window starts at each FrameLoop::RunFrame holding the
        # marker and a texture view's child render on its thread (one without the child's render is dropped and counted)
        # and takes the next four of that thread; it reads its largest frame: every Stage:* zone, and each part's zones
        # of the view apart from those inside the child's render; and it counts the growths and key-table resets in all
        # its frames. A frame's duration leaves out the editor's script configuration check inside it (the W67.3
        # review's finding 5): the window's longest frame (4000's, 990 us) holds one of 100 us, so 3000's frame (950 us)
        # is its largest, and the window counts the check. Durations in us.
        def zone(name: str, ts: float, dur: float, tid: int = 1) -> dict[str, Any]:
            return {"ph": "X", "name": name, "ts": ts, "dur": dur, "tid": tid}

        events = [zone("FrameLoop::RunFrame", 1000 * index, {3: 950, 4: 990}.get(index, 900)) for index in range(9)]
        events += [zone("SubScenes::Unload", 1100, 10), zone("SceneRenderer::TextureView", 1200, 10),
                   zone("FrameLoop::RunFrame", 1500, 5000, tid=2), zone("SceneRenderer::ResetStaticKeys", 2100, 1),
                   zone("Stage:Prepare", 3100, 400), zone("SceneRenderer::PrepareStaticCells", 3150, 200),
                   zone("Stage:Prepare", 3600, 100), zone("Stage:Deform", 3700, 200),
                   zone("SceneRenderer::TextureView", 3710, 150), zone("SceneRenderer::PrepareStaticCells", 3720, 30),
                   zone("GpuResourceCache::GrowStaticRecords", 4100, 5), zone("Stage:Sky", 3910, 20),
                   zone("EditorContext::RefreshScriptServices", 4200, 100),
                   zone("SubScenes::Place", 7100, 10), zone("SubScenes::Place", 8100, 10),
                   zone("SceneRenderer::TextureView", 8200, 10)]
        unloads, dropped = Perf.swap_windows(events, "SubScenes::Unload")
        self.assertEqual((len(unloads), dropped), (1, 0))
        self.assertEqual((unloads[0]["frameMs"], unloads[0]["frame"]), (0.95, 2.0))
        self.assertEqual(unloads[0]["editorChecks"], 1.0)
        self.assertEqual((unloads[0]["Stage:Prepare"], unloads[0]["Stage:Deform"], unloads[0]["Stage:Sky"]),
                         (0.5, 0.2, 0.02))
        self.assertEqual((unloads[0]["SceneRenderer::PrepareStaticCells"],
                          unloads[0]["child SceneRenderer::PrepareStaticCells"]), (0.2, 0.03))
        self.assertEqual(unloads[0]["SceneRenderer::TextureView"], 0.15)
        self.assertEqual((unloads[0]["growths"], unloads[0]["resets"]), (1.0, 1.0))
        activations, dropped = Perf.swap_windows(events, "SubScenes::Place")
        self.assertEqual((len(activations), dropped), (1, 1))  # 7100's frame rendered no texture view
        self.assertEqual((activations[0]["frameMs"], activations[0]["editorChecks"]), (0.9, 0.0))  # one frame left

    def test_a_preparation_lasts_from_its_start_to_the_end_of_its_shapes_job(self) -> None:
        # M65 (decision 3J): subScenes/PrepareTerrain/ms is each SubScenes::Prepare zone's start to the end of the first
        # PhysicsComposition::PrepareShapes zone after it on any thread (its last stage, on a worker), before the next
        # start; a start without one counts nothing. Durations in us.
        def zone(name: str, ts: float, dur: float, tid: int = 1) -> dict[str, Any]:
            return {"ph": "X", "name": name, "ts": ts, "dur": dur, "tid": tid}

        events = [
            zone("SubScenes::Prepare", 1000, 50), zone("PhysicsComposition::PrepareShapes", 30000, 4000, tid=7),
            zone("PhysicsComposition::PrepareShapes", 90000, 1000, tid=8),
            zone("SubScenes::Prepare", 100000, 50), zone("SubScenes::Prepare", 200000, 40),
            zone("PhysicsComposition::PrepareShapes", 230000, 2500, tid=9),
        ]
        self.assertEqual(Perf.preparation_milliseconds(events), [33.0, 32.5])

    def test_a_sub_scene_tick_is_its_fixed_step_and_frame_phase_with_each_rows_own_time(self) -> None:
        # M50: a tick whose fixed step holds a placement is that step plus the frame phase after it on its thread; each
        # part's and row's zones inside either are summed without the canonical copies nested in them (those count as
        # their own row), and the parts, the canonical copies and the rest add up to the tick (the W50.3 review, finding
        # 1). A tick that holds a preparation is the preparation's; one that holds no preparation, placement or unload
        # is the world's. Durations in us; another thread's zones and a step without the marker count nothing.
        def zone(name: str, ts: float, dur: float, tid: int = 1) -> dict[str, Any]:
            return {"ph": "X", "name": name, "ts": ts, "dur": dur, "tid": tid}

        events = [
            zone("PlaySession::FixedStep", 0, 1000), zone("PlaySession::FrameUpdate", 1100, 400),
            zone("PlaySession::FixedStep", 2000, 5000), zone("PlaySession::SubScenes", 2050, 1100),
            zone("SubScenes::Place", 2100, 1000), zone("Scene::CanonicalOrder", 2200, 100),
            zone("PlaySession::StartFlush", 3150, 1500), zone("ScriptEngine::RebuildSceneLookup", 3200, 300),
            zone("Scene::CanonicalOrder", 3250, 50), zone("PhysicsSystem::Compose", 4000, 600),
            zone("PlaySession::Physics", 4700, 200),
            zone("PlaySession::FrameUpdate", 7100, 900), zone("ExtractRenderSnapshot", 7150, 400),
            zone("RenderStaticCache::CheckOrder", 7200, 200),
            zone("PlaySession::FixedStep", 2000, 5000, tid=2), zone("SubScenes::Place", 2100, 1000, tid=3),
            zone("PlaySession::FixedStep", 9000, 800), zone("SubScenes::Unload", 9100, 100),
            zone("PlaySession::FrameUpdate", 9900, 200),
            zone("PlaySession::FixedStep", 10000, 2000), zone("PlaySession::SubScenes", 10100, 1500),
            zone("SubScenes::Prepare", 10200, 1200), zone("PlaySession::FrameUpdate", 12100, 300),
        ]
        activations = Perf.sub_scene_ticks(events, Perf.SUB_SCENES_PLACE_ZONE)
        self.assertEqual(len(activations), 1)
        tick = activations[0]
        self.assertAlmostEqual(tick["tickMs"], 5.9)
        self.assertAlmostEqual(tick["Scene::CanonicalOrder"], 0.15)
        self.assertAlmostEqual(tick["ScriptEngine::RebuildSceneLookup"], 0.25)
        self.assertAlmostEqual(tick["PhysicsSystem::Compose"], 0.6)
        self.assertAlmostEqual(tick["RenderStaticCache::CheckOrder"], 0.2)
        self.assertAlmostEqual(tick["PhysicsSystem::ComposeUnits"], 0.0)
        self.assertAlmostEqual(tick["SubScenes::Place"], 0.9)
        self.assertAlmostEqual(tick["SubScenes::Prepare"], 0.0)
        self.assertAlmostEqual(tick["PlaySession::SubScenes"], 1.0)
        self.assertAlmostEqual(tick["PlaySession::StartFlush"], 1.45)
        self.assertAlmostEqual(tick["PlaySession::Physics"], 0.2)
        self.assertAlmostEqual(tick["ExtractRenderSnapshot"], 0.4)
        self.assertAlmostEqual(Perf.sub_scene_rest_ms(tick), 5.9 - (1.0 + 1.45 + 0.2 + 0.4) - 0.15)
        unloads = Perf.sub_scene_ticks(events, Perf.SUB_SCENES_UNLOAD_ZONE)
        self.assertEqual(len(unloads), 1)
        self.assertAlmostEqual(unloads[0]["tickMs"], 1.0)
        preparations = Perf.sub_scene_ticks(events, Perf.SUB_SCENES_PREPARE_ZONE)
        self.assertEqual(len(preparations), 1)
        self.assertAlmostEqual(preparations[0]["tickMs"], 2.3)
        self.assertAlmostEqual(preparations[0]["SubScenes::Prepare"], 1.2)
        self.assertAlmostEqual(preparations[0]["SubScenes::Place"], 0.0)
        self.assertAlmostEqual(Perf.sub_scene_rest_ms(preparations[0]), 0.8)
        # The world's ticks: the first step and the other thread's step, which has no frame phase on its thread.
        self.assertEqual([other["tickMs"] for other in Perf.sub_scene_ticks(events, None)], [1.4, 5.0])

    def test_a_frames_extraction_sums_its_extraction_zones(self) -> None:
        # M50 (the W50.3 review, finding 9): the Scene view's frame and its extraction with the world context off and
        # on are medians over the frames, the extraction the sum of the zones inside each frame on its thread (the
        # view's and the context scenes'), so a context that adds cheaper extractions never lowers it. Durations in us.
        def zone(name: str, ts: float, dur: float, tid: int = 1) -> dict[str, Any]:
            return {"ph": "X", "name": name, "ts": ts, "dur": dur, "tid": tid}

        events = [
            zone("FrameLoop::RunFrame", 0, 1000), zone("ExtractRenderSnapshot", 100, 50),
            zone("ExtractRenderSnapshot", 300, 30), zone("FrameLoop::RunFrame", 2000, 3000),
            zone("ExtractRenderSnapshot", 2100, 100), zone("ExtractRenderSnapshot", 2150, 900, tid=2),
            zone("FrameLoop::RunFrame", 6000, 2000), zone("ExtractRenderSnapshot", 9000, 40),
        ]
        frame, extraction = Perf.frame_medians(events, "FrameLoop::RunFrame", "ExtractRenderSnapshot")
        self.assertAlmostEqual(frame, 2.0)
        self.assertAlmostEqual(extraction, 0.08)
        with self.assertRaises(ValueError):
            Perf.frame_medians(events, "FrameLoop::Render", "ExtractRenderSnapshot")

    def test_a_profiler_traces_zone_has_its_mean_duration(self) -> None:
        # M43: the static scenery's extraction part, from a profiler.capture trace (Chrome trace JSON, durations in us).
        events = [{"ph": "X", "name": "ExtractRenderSnapshot", "dur": 40.0},
                  {"ph": "X", "name": "ExtractRenderSnapshot", "dur": 60},
                  {"ph": "X", "name": "Stage:Prepare", "dur": 900}, {"ph": "B", "name": "ExtractRenderSnapshot"}]
        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            trace = Path(directory) / "trace.json"
            trace.write_text(json.dumps({"traceEvents": events}), encoding="utf-8")
            self.assertAlmostEqual(Perf.mean_zone_ms(trace, "ExtractRenderSnapshot"), 0.05)
            # M49: the foliage part's first renders are the largest of the trace's Stage:Prepare zones, in its order.
            self.assertEqual(Perf.zone_durations_ms(trace, "Stage:Prepare"), [0.9])
            self.assertEqual(Perf.zone_durations_ms(trace, "ExtractRenderSnapshot"), [0.04, 0.06])
            with self.assertRaises(ValueError):
                Perf.mean_zone_ms(trace, "FrameLoop::Render")
            with self.assertRaises(ValueError):
                Perf.mean_zone_ms(Path(directory) / "missing.json", "ExtractRenderSnapshot")

    def test_a_profiler_traces_zones_of_one_timeline_have_their_durations_in_order(self) -> None:
        # M52: the minimap's GPU time is the TextureView0 row's GPU zones of a profiler.capture trace, and the
        # departure-1 workload's extraction its CPU zones; a timeline without the zone is an error.
        events = [{"ph": "X", "name": "TextureView0", "cat": "gpu", "dur": 250},
                  {"ph": "X", "name": "TextureView0", "cat": "cpu", "dur": 9000},
                  {"ph": "X", "name": "TextureView0", "cat": "gpu", "dur": 125.0},
                  {"ph": "X", "name": "ExtractRenderSnapshot", "cat": "cpu", "dur": 500}]
        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            trace = Path(directory) / "trace.json"
            trace.write_text(json.dumps({"traceEvents": events}), encoding="utf-8")
            self.assertEqual(Perf.zone_durations_ms(trace, "TextureView0", "gpu"), [0.25, 0.125])
            self.assertEqual(Perf.zone_durations_ms(trace, "TextureView0"), [0.25, 9.0, 0.125])
            self.assertEqual(Perf.zone_durations_ms(trace, "ExtractRenderSnapshot", "cpu"), [0.5])
            with self.assertRaises(ValueError):
                Perf.zone_durations_ms(trace, "ExtractRenderSnapshot", "gpu")

    def test_the_minimap_is_3000_static_props_with_icons_only_its_256_target_at_interval_4_draws(self) -> None:
        # M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3M): cameraTarget/Minimap256/gpuMs
        # (budget 0.5 ms) and cameraTarget/Minimap256/cpuMs (no budget) read the TextureView0 row of a generated island:
        # 3,000 props under a Static root, M49's Foliage of 2,000 instances (joined at the landing), a Sky, a Rectangle
        # sea and 16 icons on the Minimap layer, which the main camera leaves out and the minimap camera's 256 x 256
        # Simple target at interval 4 draws; a Screen canvas's raw image shows it.
        self.assertEqual(perf.BUDGETS[Perf.MINIMAP_GPU_METRIC], 0.5)
        self.assertNotIn(Perf.MINIMAP_CPU_METRIC, perf.BUDGETS)
        ops = Perf.minimap_ops()
        by_name = {op["params"]["name"]: op["params"] for op in ops if op["params"].get("parent") is None}
        names = [op["params"]["name"] for op in ops]
        self.assertEqual(sum(1 for op in ops if op["params"].get("parent") == "/Island"
                             and op["params"]["name"].startswith("Prop")), 3000)
        self.assertIn("Static", by_name["Island"]["components"])
        self.assertIn("Sky", by_name["Sky"]["components"])
        self.assertEqual(by_name["Sea"]["components"]["Water"]["Shape"], "Rectangle")
        self.assertEqual(by_name["Icons"]["components"]["RenderLayer"], {"Layer": "Minimap"})
        self.assertEqual(sum(1 for op in ops if op["params"].get("parent") == Perf.MINIMAP_ICONS_ROOT), 16)
        # The Foliage on Default, which both cameras draw: one instance in each 2 m cell of its terrain, 2,000 in all.
        meadow = by_name[Perf.MINIMAP_FOLIAGE_ENTITY.lstrip("/")]["components"]
        self.assertNotIn("RenderLayer", meadow)
        self.assertEqual(meadow["Terrain"]["Heightfield"], Perf.MINIMAP_FOLIAGE_HEIGHTFIELD)
        (layer,) = meadow["Foliage"]["Layers"]
        self.assertFalse(layer["CastShadows"])
        cells = [round(size / layer["Spacing"]) for size in meadow["Terrain"]["Size"]]
        self.assertEqual(cells[0] * cells[1], Perf.MINIMAP_FOLIAGE_INSTANCES)
        self.assertEqual(Perf.MINIMAP_FOLIAGE_INSTANCES, 2000)
        self.assertEqual(by_name["Camera"]["components"]["CameraLayers"], {"Layers": ["Default"]})
        minimap = by_name["MinimapCamera"]["components"]
        self.assertNotIn("Primary", minimap["Camera"])
        # Simple, the default path.
        self.assertEqual(minimap["CameraTarget"], {"Width": 256, "Height": 256, "UpdateInterval": 4})
        self.assertEqual(minimap["CameraLayers"], {"Layers": Perf.MINIMAP_LAYERS})
        self.assertIn("Minimap", Perf.MINIMAP_LAYERS)
        raw = next(op["params"]["components"]["UiRawImage"] for op in ops if "UiRawImage" in op["params"]["components"])
        self.assertEqual(raw, {"Camera": "/MinimapCamera"})
        self.assertIn("Spawner", names)
        self.assertEqual(len(names), len(set(names)))
        batches = Perf.minimap_batches()
        self.assertEqual(sum(len(batch) for batch in batches), len(ops))
        self.assertLessEqual(max(len(batch) for batch in batches), Perf.EDIT_BATCH_OPS)
        self.assertIn("OnUpdate", Perf.MINIMAP_SPAWNER_SOURCE)  # a structural change every frame, not every tick

    def test_the_camera_target_cost_is_captured_only_when_the_view_rendered_and_skipped_its_minimap(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[str] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                return {}

        class FixedSamples(Perf.Capture):
            views = [{"textureViews": 1, "skippedTextureViews": 0, "droppedTextureViews": 0},
                     {"textureViews": 0, "skippedTextureViews": 1, "droppedTextureViews": 0}]

            def minimap_cpu_samples(self, client: Any) -> tuple[list[float], list[dict[str, Any]]]:
                return [0.25, 0.5, 0.125], self.views

            def minimap_gpu_samples(self, client: Any) -> list[perf.GpuSample]:
                return samples((0.375, 0.06), (0.25, 0.06), (0.5, 0.06), (0.375, 0.06))

            def running_zones(self, client: Any, name: str, category: str) -> tuple[list[float], int]:
                return [2.0, 3.0, 2.5], 3

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.camera_target_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([(metric.name, metric.median, metric.budget) for metric in capture.metrics],
                         [(Perf.MINIMAP_CPU_METRIC, 0.25, None), (Perf.MINIMAP_GPU_METRIC, 0.375, 0.5)])
        # The settings, the Foliage's heightfield, the spawner's script, the scene in bounded batches and its Foliage
        # filled, then the spawner joins the open scene and the icons lose their layer, unsaved.
        self.assertEqual(editor.calls[:4], ["project.setSettings", "asset.create", "script.write", "scene.new"])
        self.assertEqual(editor.calls.count("edit.batch"), len(Perf.minimap_batches()))
        self.assertEqual(editor.calls.index("foliage.edit"), 4 + len(Perf.minimap_batches()))
        self.assertEqual(editor.calls[-2:], ["entity.update", "entity.update"])
        self.assertEqual(editor.calls.count("scene.save"), 1)
        for views, reason in (([{"textureViews": 1, "skippedTextureViews": 0}], "skipped it 0 times"),
                              ([{"textureViews": 0, "skippedTextureViews": 1}], "rendered the minimap 0 times"),
                              ([{"textureViews": 1}, {"skippedTextureViews": 1, "droppedTextureViews": 1}],
                               "dropped 1 texture views")):
            dropped = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            dropped.views = views
            dropped.camera_target_cost(FakeEditor())
            self.assertIsNone(dropped.finish_gpu_metrics())
            self.assertEqual(dropped.metrics, [])
            self.assertEqual(len(dropped.warnings), 1)
            self.assertIn(reason, dropped.warnings[0])

    def test_the_minimaps_gpu_samples_render_it_every_frame_then_restore_its_interval(self) -> None:
        # ADR 0073's p10s-perf record: stats.get's GPU times trail the frame it reports by two frames, so at the
        # minimap's interval of 4 no read has both frames render it; its GPU samples render it every frame (interval 1,
        # unsaved) and keep only frames that timed its row, and its interval goes back for the measurements after.
        class FakeEditor:
            def __init__(self, minimap: float | None) -> None:
                self.minimap = minimap
                self.calls: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                return game_stats({Perf.MINIMAP_ROW: self.minimap, "Bloom": 0.06}) if method == "stats.get" else {}

        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor(0.3)
        taken = capture.minimap_gpu_samples(editor)
        self.assertEqual(taken, samples(*([(0.3, 0.06)] * Perf.LOOK_SAMPLES)))
        camera = next(op["params"] for op in Perf.minimap_ops() if op["params"]["name"] == "MinimapCamera")
        self.assertEqual(Perf.MINIMAP_CAMERA, f"/{camera['name']}")
        updates = [params for method, params in editor.calls if method == "entity.update"]
        self.assertEqual([update["components"]["CameraTarget"]["UpdateInterval"] for update in updates],
                         [1, Perf.MINIMAP_INTERVAL])
        self.assertTrue(all(update["entity"] == Perf.MINIMAP_CAMERA for update in updates))
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:3], ["entity.update", "play.start", "play.step"])
        self.assertEqual(methods[-2:], ["play.stop", "entity.update"])
        # A frame that did not time the minimap's row is no sample.
        self.assertEqual(capture.minimap_gpu_samples(FakeEditor(None)), [])

    def test_the_round_minimap_is_a_ringed_ellipse_mask_with_16_turned_icons_and_a_turning_rose(self) -> None:
        # M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3I): ui/RoundMinimap/gpuMs (budget 0.1 ms)
        # reads the Ui row of M52's minimap scene made round: an Ellipse mask in the minimap's place with the raw image
        # stretched under it and its ring image under the map, sixteen icons turned on a circle crossing the ellipse's
        # edge and a rose its script turns (decision 3I's workload).
        self.assertEqual(perf.BUDGETS[Perf.ROUND_MINIMAP_METRIC], 0.1)
        self.assertEqual(Perf.ROUND_MINIMAP_ROW, "Ui")
        ops = Perf.round_minimap_ops()
        self.assertEqual(ops[0]["params"]["components"]["UiMask"], {"Shape": "Ellipse"})
        self.assertEqual(ops[0]["params"]["components"]["UiImage"], {"Color": Perf.ROUND_MINIMAP_RING_COLOR})
        self.assertEqual(ops[0]["params"]["components"]["UiRect"]["Size"], [Perf.MINIMAP_SIZE, Perf.MINIMAP_SIZE])
        minimap = next(op["params"] for op in Perf.minimap_ops() if op["params"]["name"] == "Minimap")
        self.assertEqual(ops[1], {"method": "entity.reparent",
                                  "params": {"entity": f"{minimap['parent']}/Minimap", "parent": "/Hud/Round"}})
        self.assertEqual(ops[2]["params"]["entity"], "/Hud/Round/Minimap")
        icons = [op["params"] for op in ops if op["params"].get("name", "").startswith("RoundIcon")]
        self.assertEqual(len(icons), Perf.ROUND_MINIMAP_ICONS)
        self.assertEqual(Perf.ROUND_MINIMAP_ICONS, 16)
        centre = Perf.MINIMAP_SIZE / 2
        for index, icon in enumerate(icons):
            with self.subTest(icon=index):
                self.assertEqual(icon["parent"], "/Hud/Round")
                self.assertEqual(icon["components"]["UiRotation"], {"Angle": 360.0 * index / Perf.ROUND_MINIMAP_ICONS})
                # Each centre on the circle of ROUND_MINIMAP_ICON_RADIUS of the side about the map's centre: inside the
                # ellipse, the icon's corners across its edge.
                x, y = icon["components"]["UiRect"]["Position"]
                self.assertAlmostEqual(math.hypot(x - centre, y - centre),
                                       Perf.ROUND_MINIMAP_ICON_RADIUS * Perf.MINIMAP_SIZE, places=2)
        rose = next(op["params"] for op in ops if op["params"].get("name") == "Rose")
        self.assertEqual(rose["components"]["Script"], {"Scripts": [{"Script": Perf.ROUND_MINIMAP_TURNER}]})
        self.assertIn("OnFixedUpdate", Perf.ROUND_MINIMAP_TURNER_SOURCE)

    def test_the_round_minimap_cost_samples_the_ui_row_without_the_spawner(self) -> None:
        class FakeEditor:
            def __init__(self, ui: float | None, fail: str = "") -> None:
                self.ui = ui
                self.fail = fail
                self.calls: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == self.fail:
                    raise engine_client.EngineError(method, -32000, "refused", {})
                return game_stats({Perf.ROUND_MINIMAP_ROW: self.ui, "Bloom": 0.06}) if method == "stats.get" else {}

        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor(0.05)
        capture.round_minimap_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual([(metric.name, metric.median, metric.budget) for metric in capture.metrics],
                         [(Perf.ROUND_MINIMAP_METRIC, 0.05, 0.1)])
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:4], ["script.write", "entity.update", "edit.batch", "play.start"])
        self.assertEqual(editor.calls[1][1], {"entity": Perf.MINIMAP_SPAWNER_ENTITY, "removeComponents": ["Script"]})
        self.assertEqual(methods[-1], "play.stop")
        # No Ui row timed: no samples, a warning; an engine error: a warning.
        for failing in (FakeEditor(None), FakeEditor(0.05, "edit.batch")):
            missed = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
            missed.round_minimap_cost(failing)
            self.assertIsNone(missed.finish_gpu_metrics())
            self.assertEqual(missed.metrics, [])
            self.assertEqual(len(missed.warnings), 1)
            self.assertIn(Perf.ROUND_MINIMAP_METRIC, missed.warnings[0])

    def test_the_sky_costs_sum_the_sky_rows_of_a_cove_with_a_relightable_volume(self) -> None:
        # M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): sky/Static/gpuMs sums the SkyLuts, SkyIbl and
        # Sky rows of a still sky, sky/Turning/gpuMs those and ProbeRelight with the sun turned every tick; budgets 0.3
        # and 0.6 ms.
        stats = {"views": [{"name": "game", "gpuAvailable": True, "passes": [
            {"name": "SkyLuts", "gpuAvailable": True, "gpuMilliseconds": 0.0625},
            {"name": "SkyIbl", "gpuAvailable": True, "gpuMilliseconds": 0.25},
            {"name": "ProbeRelight", "gpuAvailable": True, "gpuMilliseconds": 0.125},
            {"name": "Sky", "gpuAvailable": True, "gpuMilliseconds": 0.03125},
            {"name": "ForwardOpaque", "gpuAvailable": True, "gpuMilliseconds": 3.0}]}]}
        view = Perf.game_view(stats)
        self.assertEqual(Perf.summed_gpu_time(view, Perf.SKY_STATIC_PASSES), 0.34375)
        self.assertEqual(Perf.summed_gpu_time(view, Perf.SKY_TURNING_PASSES), 0.46875)
        components = {op["params"]["name"]: op["params"]["components"] for op in Perf.sky_cove_ops()}
        self.assertEqual(components["Sky"]["Sky"]["Sun"], "/Sun")
        self.assertEqual(components["Sky"]["Sky"]["Moon"], "/Moon")
        # Clouds that do not drift: a still sun never regenerates the sky's light, however long its samples run.
        self.assertEqual(components["Sky"]["Sky"]["CloudSpeed"], [0, 0])
        self.assertGreater(components["Sky"]["Sky"]["Clouds"], 0)
        self.assertIn("DirectionalLight", components["Sun"])
        self.assertIn("DirectionalLight", components["Moon"])
        volume = components["Volume"]["IrradianceVolume"]
        self.assertEqual((volume["ProbeCountX"], volume["ProbeCountY"], volume["ProbeCountZ"]), (8, 4, 8))
        self.assertNotIn("Environment", components["Rendering"])
        # The turner turns the sun's azimuth about the world's up axis, at its fixed elevation (40 degrees up), so
        # every turning sample is of the same daytime sky.
        self.assertIn('Rotate(vector.create(0, 0.25, 0), "World")', Perf.SKY_TURNER_SOURCE)
        self.assertEqual(components["Sun"]["Transform"]["EulerAngles"][0], -40)
        # The ProbeRelight row means a relight only without a ReflectionProbe, which records it every frame.
        self.assertFalse(any("ReflectionProbe" in op["params"]["components"] for op in Perf.sky_cove_ops()))
        self.assertEqual(perf.BUDGETS[Perf.SKY_STATIC_METRIC], 0.3)
        self.assertEqual(perf.BUDGETS[Perf.SKY_TURNING_METRIC], 0.6)

    def test_the_sky_costs_are_captured_only_from_a_relightable_bake_a_still_sky_and_a_relit_turning_one(self) -> None:
        class FakeEditor:
            def __init__(self, relightable: bool) -> None:
                self.relightable = relightable
                self.calls: list[str] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                if method == "lighting.bake":
                    return {"irradianceVolumes": [{"relightable": self.relightable}], "reflectionProbes": []}
                return {}

        class FixedSamples(Perf.Capture):
            still_updates = 0
            relit = 1

            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                if "ProbeRelight" in passes:
                    self.required = required
                    return (samples((0.5, 0.06), (0.375, 0.06), (0.25, 0.06), (0.375, 0.06)),
                            {"skyUpdates": 1, "relitIrradianceVolumes": self.relit})
                return (samples((0.25, 0.06), (0.125, 0.06), (0.0625, 0.06), (0.125, 0.06)),
                        {"skyUpdates": self.still_updates, "relitIrradianceVolumes": 0})

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor(True)
        capture.sky_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual(capture.required, ("ProbeRelight",))  # a turning sample's frame relit the volume
        self.assertEqual(editor.calls, ["script.write", "scene.new", "edit.batch", "scene.save", "lighting.bake",
                                        "scene.save", "entity.update"])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.SKY_STATIC_METRIC, 0.125), (Perf.SKY_TURNING_METRIC, 0.375)])
        unbaked = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        unbaked.sky_cost(FakeEditor(False))
        self.assertIsNone(unbaked.finish_gpu_metrics())
        self.assertEqual(unbaked.metrics, [])
        self.assertEqual(len(unbaked.warnings), 1)
        self.assertIn("did not bake relightable", unbaked.warnings[0])
        moving = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        moving.still_updates = 1
        moving.relit = 0
        moving.sky_cost(FakeEditor(True))
        self.assertIsNone(moving.finish_gpu_metrics())
        self.assertEqual(moving.metrics, [])
        self.assertEqual(len(moving.warnings), 2)
        self.assertIn("still sky's light was regenerated", moving.warnings[0])
        self.assertIn("relit", moving.warnings[1])

    def test_the_forest_cost_sums_the_depth_shadow_and_forward_rows_of_a_forest_with_levels(self) -> None:
        # M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K): lod/Forest/gpuMs sums the
        # DepthNormal row, the Shadows pass's rows and the ForwardOpaque row over a generated forest of 2,000 trees with
        # authored levels and 4,000 rocks with generated ones on a 1 km plane under a gale; budget 3 ms.
        stats = {"views": [{"name": "game", "gpuAvailable": True, "passes": [
            {"name": "DepthNormal", "gpuAvailable": True, "gpuMilliseconds": 0.5},
            {"name": "DirectionalShadows", "gpuAvailable": True, "gpuMilliseconds": 0.75},
            {"name": "ForwardOpaque", "gpuAvailable": True, "gpuMilliseconds": 1.25},
            {"name": "Tonemap", "gpuAvailable": True, "gpuMilliseconds": 4.0}]}]}
        self.assertEqual(Perf.summed_gpu_time(Perf.game_view(stats), Perf.FOREST_PASSES), 2.5)
        ops = Perf.forest_ops()
        meshes = [op["params"]["components"]["MeshRenderer"]["Mesh"] for op in ops
                  if "MeshRenderer" in op["params"]["components"]]
        self.assertEqual(meshes.count(Perf.FOREST_TREE_MESH), 2000)
        self.assertEqual(meshes.count(Perf.FOREST_ROCK_MESH), 4000)
        names = [op["params"]["name"] for op in ops]
        self.assertEqual(len(names), len(set(names)))
        half = Perf.FOREST_EXTENT / 2
        for op in ops:
            translation = op["params"]["components"].get("Transform", {}).get("Translation", [0, 0, 0])
            if op["params"]["name"].startswith(("Tree", "Rock")):
                self.assertLess(abs(translation[0]), half, op["params"]["name"])
                self.assertLess(abs(translation[2]), half, op["params"]["name"])
        self.assertEqual(sum(1 for op in ops if "Wind" in op["params"]["components"]), 1)
        self.assertEqual(perf.BUDGETS[Perf.FOREST_METRIC], 3.0)

    def test_the_forest_cost_is_captured_only_when_the_view_drew_a_coarser_level(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.batches: list[int] = []
                self.meshes: set[str] = set()

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                if method == "edit.batch":
                    self.batches.append(len(params["ops"]))
                    self.meshes |= {op["params"]["components"]["MeshRenderer"]["Mesh"] for op in params["ops"]
                                    if "MeshRenderer" in op["params"]["components"]}
                return {}

        class FixedSamples(Perf.Capture):
            draws = [900, 1200, 2400, 0, 0]

            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                return (samples((2.5, 0.06), (2.0, 0.06), (1.5, 0.06), (2.0, 0.06)),
                        {"meshLodDraws": self.draws, "lodCrossFades": 12})

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.forest_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([metric.name for metric in capture.metrics], [Perf.FOREST_METRIC])
        self.assertEqual(capture.metrics[0].median, 2.0)
        # The forest's ops go in batches of at most FOREST_BATCH_OPS, naming the meshes by path (a batch refreshes the
        # project's assets once, Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md decision 1 item 8).
        self.assertEqual(sum(editor.batches), len(Perf.forest_ops()))
        self.assertLessEqual(max(editor.batches), Perf.FOREST_BATCH_OPS)
        self.assertEqual(editor.meshes, {"engine://Meshes/Plane", Perf.FOREST_TREE_MESH, Perf.FOREST_ROCK_MESH})
        finest = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        finest.draws = [4500, 0, 0, 0, 0]
        finest.forest_cost(FakeEditor())
        self.assertIsNone(finest.finish_gpu_metrics())
        self.assertEqual(finest.metrics, [])
        self.assertEqual(len(finest.warnings), 1)
        self.assertIn("no coarser level", finest.warnings[0])

    def test_the_foliage_part_fills_a_1km_island_with_three_layers_against_its_budgets(self) -> None:
        # M49 (Docs/Decisions/0068-m49-scatter.md decision 3K): Landfall26k is a 1 km terrain whose Foliage fills one
        # instance in every cell of each layer's grid (about S04's 20,000 grass, 2,000 trees and 4,000 rocks), under
        # a gale and a shadowed sun; its CPU budget 1 ms, its GPU budget (the DepthNormal, Shadows and ForwardOpaque
        # rows) 3 ms.
        self.assertEqual(Perf.CAPTURE_PARTS[7:9], ("subScenes", "foliage"))
        self.assertLess(Perf.CAPTURE_PARTS.index("foliage"), Perf.CAPTURE_PARTS.index("terrain"))
        self.assertEqual(perf.BUDGETS[Perf.FOLIAGE_CPU_METRIC], 1.0)
        self.assertEqual(perf.BUDGETS[Perf.FOLIAGE_GPU_METRIC], 3.0)
        self.assertEqual(Perf.FOLIAGE_PASSES, Perf.FOREST_PASSES)
        ops = Perf.landfall_ops()
        components = {op["params"]["name"]: op["params"]["components"] for op in ops}
        self.assertEqual(len(components), len(ops))
        landfall = components[Perf.FOLIAGE_ENTITY.removeprefix("/")]
        self.assertEqual(landfall["Terrain"]["Size"], [Perf.FOLIAGE_EXTENT, Perf.FOLIAGE_EXTENT])
        self.assertEqual(landfall["Terrain"]["Heightfield"], Perf.FOLIAGE_HEIGHTFIELD)
        self.assertIn("TerrainCollider", landfall)
        grass, trees, rocks = landfall["Foliage"]["Layers"]
        counts = [round(Perf.FOLIAGE_EXTENT / layer["Spacing"]) ** 2 for layer in (grass, trees, rocks)]
        self.assertEqual(counts, [19881, 2025, 3969])
        self.assertAlmostEqual(sum(counts) / 26000, 1.0, delta=0.01)
        self.assertEqual((grass["CastShadows"], grass["CullDistance"]), (False, 140.0))
        self.assertEqual((trees["Mesh"], trees["Collider"]), (Perf.FOREST_TREE_MESH, "Capsule"))
        self.assertEqual((rocks["Mesh"], rocks["Collider"]), (Perf.FOREST_ROCK_MESH, "Mesh"))
        self.assertTrue(components["Sun"]["DirectionalLight"]["CastShadows"])
        self.assertIn("Wind", components["Gale"])
        self.assertEqual(components["Walker"]["Script"]["Scripts"][0]["Script"], Perf.FOLIAGE_WALKER)
        self.assertIn("CharacterController", components["Walker"])
        # The bake's grid stays within its 4,096 cells a side.
        self.assertLessEqual(Perf.FOLIAGE_EXTENT / components["Navigation"]["Navigation"]["CellSize"], 4096)

    def test_the_audio_part_plays_64_voices_without_and_with_every_effect_against_its_budget(self) -> None:
        # M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3L): 64 looping spatial voices of one
        # 48 kHz clip around a listener, alternately in Sfx and Ambience; the effects scene gives each voice an
        # AudioSourceEffects and puts the listener inside a Cave zone. The baseline has no budget; the effects' cost
        # (each pull with them less the baseline's median, as fog/Fog/gpuCostMs) 0.5 ms.
        self.assertEqual(Perf.CAPTURE_PARTS[9], "audio")
        self.assertNotIn(Perf.AUDIO_VOICES_METRIC, perf.BUDGETS)
        self.assertEqual(Perf.AUDIO_EFFECTS_METRIC, "audio/Effects64/pullCostMs")
        self.assertEqual(perf.BUDGETS[Perf.AUDIO_EFFECTS_METRIC], 0.5)
        plain = Perf.audio_ops(False)
        effects = Perf.audio_ops(True)
        for ops, zones in ((plain, 0), (effects, 1)):
            components = {op["params"]["name"]: op["params"]["components"] for op in ops}
            self.assertEqual(len(components), len(ops))
            self.assertTrue(components["Listener"]["AudioListener"]["Primary"])
            self.assertEqual(sum("AudioReverbZone" in values for values in components.values()), zones)
            voices = [values for values in components.values() if "AudioSource" in values]
            self.assertEqual(len(voices), Perf.AUDIO_VOICES)
            self.assertEqual(len({tuple(voice["Transform"]["Translation"]) for voice in voices}), Perf.AUDIO_VOICES)
            for voice in voices:
                self.assertEqual(voice["AudioSource"]["Clip"], Perf.AUDIO_CLIP)
                self.assertTrue(voice["AudioSource"]["Loop"] and voice["AudioSource"]["PlayOnStart"])
                self.assertEqual("AudioSourceEffects" in voice, zones == 1)
            groups = [voice["AudioSource"]["Group"] for voice in voices]
            half = Perf.AUDIO_VOICES // 2
            self.assertEqual((groups.count("Sfx"), groups.count("Ambience")), (half, half))
        # A held tone (sustain 1), so every pull mixes 64 sounding voices; every .sfx is 48 kHz.
        self.assertEqual(Perf.AUDIO_CLIP_VALUES["Layers"][0]["Envelope"]["Sustain"], 1)

    def test_the_audio_metrics_are_the_baselines_pulls_and_the_effects_cost_over_their_median(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                return {}

        class FixedZones(Perf.Capture):
            zones = [[0.25, 0.375, 0.25], [0.5, 0.375, 0.375, 0.25]]
            towns = 0

            def audio_zones(self, client: Any, code: str | None) -> list[float]:
                return self.zones.pop(0)

            def audio_town(self, client: Any) -> None:
                # M72's town follows the 64 voices' metrics (test_the_audio_town_...).
                self.towns += 1

        capture = FixedZones(Console(json_mode=True), engine_client, "none")
        editor = FakeEditor()
        capture.audio(editor)
        self.assertEqual(capture.warnings, [])
        self.assertEqual(capture.towns, 1)
        # The baseline's pulls are the metric as measured; the effects' are each pull less the baseline's median (0.25):
        # 0.25, 0.125, 0.125 and 0, whose median is 0.125.
        self.assertEqual([(metric.name, metric.median, metric.budget) for metric in capture.metrics],
                         [(Perf.AUDIO_VOICES_METRIC, 0.25, None), (Perf.AUDIO_EFFECTS_METRIC, 0.125, 0.5)])
        voices, effects = capture.metrics
        self.assertEqual((voices.samples, effects.samples), (3, 4))
        self.assertEqual((effects.mean, effects.maximum), (0.125, 0.25))
        self.assertFalse(effects.over_budget)
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods, ["asset.create", "project.refreshAssets", "scene.new", "edit.batch", "scene.save",
                                   "scene.new", "edit.batch", "scene.save"])
        self.assertEqual([params["path"] for method, params in editor.calls if method == "scene.new"],
                         [Perf.AUDIO_SCENE, Perf.AUDIO_EFFECTS_SCENE])

        # A session's profile: play in real time, the effects' filters evaluated first, the capture, then the stop.
        class Profiling(FakeEditor):
            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                super().call(method, params, timeout)
                return {"path": str(trace)} if method == "profiler.capture" else {}

        with tempfile.TemporaryDirectory() as directory:
            trace = Path(directory) / "trace.json"
            trace.write_text(json.dumps({"traceEvents": [
                {"ph": "X", "cat": "cpu", "name": Perf.AUDIO_PULL_ZONE, "dur": 250},
                {"ph": "X", "cat": "cpu", "name": "PlaySession::FixedStep", "dur": 4000},
                {"ph": "X", "cat": "cpu", "name": Perf.AUDIO_PULL_ZONE, "dur": 500}]}), encoding="utf-8")
            profiling = Profiling()
            capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
            self.assertEqual(capture.audio_zones(profiling, Perf.AUDIO_FILTER_CODE), [0.25, 0.5])
            self.assertEqual([method for method, _ in profiling.calls],
                             ["play.start", "script.eval", "profiler.capture", "play.stop"])
            self.assertEqual(profiling.calls[0][1], {"lockstep": False})
            self.assertEqual(profiling.calls[1][1]["code"], Perf.AUDIO_FILTER_CODE)
            self.assertEqual(profiling.calls[2][1], {"frames": Perf.AUDIO_PROFILE_FRAMES})
            trace.write_text(json.dumps({"traceEvents": []}), encoding="utf-8")
            with self.assertRaises(ValueError):
                capture.audio_zones(Profiling(), None)

        # A trace without the zone (or an engine error) leaves both metrics uncaptured, with one warning.
        class NoZones(Perf.Capture):
            def audio_zones(self, client: Any, code: str | None) -> list[float]:
                raise ValueError("the profiler trace holds no cpu AudioEngine::Pull zone")

        failed = NoZones(Console(json_mode=True), engine_client, "none")
        failed.audio(FakeEditor())
        self.assertEqual(failed.metrics, [])
        self.assertEqual(len(failed.warnings), 1)
        self.assertIn(Perf.AUDIO_EFFECTS_METRIC, failed.warnings[0])
        self.assertIn("not captured", failed.warnings[0])

    def test_the_audio_town_has_45_buildings_of_rooms_and_portals_and_40_voices_against_its_budgets(self) -> None:
        # M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3M): the town at Ninth Bell's
        # scale, 45 buildings in a 300 m core, about 120 rooms and 135 portals, 40 looping voices and a walking listener
        # whose Queries ask Audio.GetAudibility; audio/Occlusion40/updateMs (0.5 ms) and audio/Audibility25/tickMs
        # (0.25 ms) follow the entry before them (phase 14's ledger: after M73's navigation/Town45/switchTickMs), in the
        # audio part.
        self.assertEqual(Perf.CAPTURE_PARTS[9], "audio")
        # No part of its own: phase 13's 16, then phase 14's two new parts, M69's joints and M70's ropes (their merges).
        self.assertEqual(len(Perf.CAPTURE_PARTS), 18)
        self.assertEqual((Perf.AUDIO_OCCLUSION_METRIC, Perf.AUDIO_AUDIBILITY_METRIC),
                         ("audio/Occlusion40/updateMs", "audio/Audibility25/tickMs"))
        self.assertEqual(perf.BUDGETS[Perf.AUDIO_OCCLUSION_METRIC], 0.5)
        self.assertEqual(perf.BUDGETS[Perf.AUDIO_AUDIBILITY_METRIC], 0.25)
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.NAVIGATION_TOWN_METRIC) + 1], Perf.AUDIO_OCCLUSION_METRIC)
        self.assertEqual(budgets[budgets.index(Perf.AUDIO_OCCLUSION_METRIC) + 1], Perf.AUDIO_AUDIBILITY_METRIC)
        ops = Perf.audio_town_ops()
        components = {op["params"]["name"]: op["params"]["components"] for op in ops}
        self.assertEqual(len(components), len(ops))
        counts = {name: sum(name in values for values in components.values())
                  for name in ("AudioRoom", "AudioPortal", "AudioSource", "BoxCollider")}
        self.assertEqual(counts, {"AudioRoom": 120, "AudioPortal": 135, "AudioSource": 40, "BoxCollider": 180})
        self.assertEqual(Perf.AUDIO_TOWN_COLUMNS * Perf.AUDIO_TOWN_ROWS, 45)
        listener = components["Listener"]
        self.assertTrue(listener["AudioListener"]["Primary"])
        self.assertEqual(listener["Script"]["Scripts"][0]["Script"], Perf.AUDIO_TOWN_WALKER)
        self.assertIn("Audio.GetAudibility", Perf.AUDIO_TOWN_WALKER_SOURCE)
        # The calls themselves are timed in the walker (the lead's approval, M71's precedent: decision 3M's method).
        self.assertIn("local started = Time.GetRealTime()", Perf.AUDIO_TOWN_WALKER_SOURCE)
        self.assertIn("self.CallSeconds += Time.GetRealTime() - started", Perf.AUDIO_TOWN_WALKER_SOURCE)
        # Each chunk's read returns one table (script.eval's value an object): the code is sent as it is.
        read_return = "return { Seconds = walker.CallSeconds, Calls = walker.Calls }"
        self.assertTrue(Perf.AUDIO_TOWN_READ_CODE.endswith(read_return), Perf.AUDIO_TOWN_READ_CODE)
        for values in components.values():
            if "AudioSource" in values:
                self.assertEqual(values["AudioSource"]["Clip"], Perf.AUDIO_CLIP)
                self.assertTrue(values["AudioSource"]["Loop"] and values["AudioSource"]["PlayOnStart"])
            if "BoxCollider" in values:
                self.assertEqual(values["RigidBody"], {"Type": "Static"})
        # The town's extent: its buildings' centres span about 300 m along X and Z.
        centres = [values["Transform"]["Translation"] for name, values in components.items()
                   if name.endswith("Room0")]
        self.assertEqual(len(centres), 45)
        self.assertLessEqual(max(c[0] for c in centres) - min(c[0] for c in centres), 300)
        self.assertLessEqual(max(c[2] for c in centres) - min(c[2] for c in centres), 300)

    def test_the_audio_town_metrics_are_the_frame_zones_and_the_queries_cost_with_the_switch_restored(self) -> None:
        class TownEditor:
            def __init__(self, trace: Path, missed_tick: bool = False) -> None:
                self.trace = trace
                self.missed_tick = missed_tick
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.queries: list[int] = []
                self.steps: list[int] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "profiler.capture":
                    return {"path": str(self.trace)}
                if method == "play.step":
                    self.steps.append(params["ticks"])
                    return {"ticks": params["ticks"]}
                if method == "script.eval" and params["code"] == Perf.AUDIO_TOWN_READ_CODE:
                    calls = self.steps[-1] - int(self.missed_tick) if self.queries[-1] > 0 else 0
                    return {"value": {"Seconds": 0.00008 * calls, "Calls": calls}}
                if method == "script.eval":
                    self.queries.append(int(params["code"].rsplit("= ", 1)[-1]))
                return {}

        with tempfile.TemporaryDirectory() as directory:
            trace = Path(directory) / "trace.json"
            trace.write_text(json.dumps({"traceEvents": [
                {"ph": "X", "cat": "cpu", "name": Perf.AUDIO_OCCLUSION_ZONE, "dur": 200},
                {"ph": "X", "cat": "cpu", "name": Perf.AUDIO_PULL_ZONE, "dur": 900},
                {"ph": "X", "cat": "cpu", "name": Perf.AUDIO_OCCLUSION_ZONE, "dur": 300}]}), encoding="utf-8")
            editor = TownEditor(trace)
            capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
            capture.audio_town(editor)
            self.assertEqual(capture.warnings, [])
            names = [metric.name for metric in capture.metrics]
            self.assertEqual(names, [Perf.AUDIO_OCCLUSION_METRIC, Perf.AUDIO_AUDIBILITY_METRIC])
            updates, queries = capture.metrics
            self.assertEqual((updates.samples, updates.median, updates.budget), (2, 0.25, 0.5))
            self.assertEqual((queries.samples, queries.budget), (Perf.SCENE_CHUNKS, 0.25))
            # The queries' metric is the walker's call time per tick, never a play.step difference.
            self.assertAlmostEqual(queries.median, 0.08)
            methods = [method for method, _ in editor.calls]
            self.assertEqual(methods[:9], ["script.write", "project.refreshAssets", "project.setSettings", "scene.new",
                                           "edit.batch", "scene.save", "play.start", "profiler.capture", "play.stop"])
            self.assertEqual(editor.calls[2][1], {"patch": {"Audio": {"Occlusion": {"Enabled": True}}}})
            # The queries' chunks alternate 25 and 0 in one lockstep session, each read after its step; then the stop
            # and the switch off.
            self.assertEqual(editor.queries, [Perf.AUDIO_TOWN_QUERIES, 0] * Perf.SCENE_CHUNKS)
            evaluations = [params["code"] for method, params in editor.calls if method == "script.eval"]
            self.assertEqual(len(evaluations), 4 * Perf.SCENE_CHUNKS)
            self.assertEqual(evaluations[1::2], [Perf.AUDIO_TOWN_READ_CODE] * (2 * Perf.SCENE_CHUNKS))
            self.assertEqual(editor.steps, [Perf.WARM_UP_TICKS] + [Perf.SCENE_CHUNK_TICKS] * (2 * Perf.SCENE_CHUNKS))
            self.assertEqual(methods[-2:], ["play.stop", "project.setSettings"])
            self.assertEqual(editor.calls[-1][1], {"patch": {"Audio": {"Occlusion": {"Enabled": False}}}})

            # A chunk whose timed ticks are not its tick count makes both metrics a warning, the switch off again.
            missed_editor = TownEditor(trace, missed_tick=True)
            missed = Perf.Capture(Console(json_mode=True), engine_client, "none")
            missed.audio_town(missed_editor)
            self.assertEqual(missed.metrics, [])
            self.assertEqual(len(missed.warnings), 1)
            self.assertIn(Perf.AUDIO_AUDIBILITY_METRIC, missed.warnings[0])
            self.assertIn("ticks", missed.warnings[0])
            self.assertEqual(missed_editor.calls[-1],
                             ("project.setSettings", {"patch": {"Audio": {"Occlusion": {"Enabled": False}}}}))

            # A trace without the frame pass's zone: no metric, one warning, the switch off again.
            trace.write_text(json.dumps({"traceEvents": []}), encoding="utf-8")
            empty = TownEditor(trace)
            failed = Perf.Capture(Console(json_mode=True), engine_client, "none")
            failed.audio_town(empty)
            self.assertEqual(failed.metrics, [])
            self.assertEqual(len(failed.warnings), 1)
            self.assertIn(Perf.AUDIO_OCCLUSION_METRIC, failed.warnings[0])
            self.assertEqual(empty.calls[-1],
                             ("project.setSettings", {"patch": {"Audio": {"Occlusion": {"Enabled": False}}}}))

    def test_the_foliage_cost_is_captured_only_when_the_game_view_drew_part_of_the_scatter(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[str] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                if method == "foliage.edit":
                    return {"added": (19881, 2025, 3969)[params["layer"]]}
                if method == "navigation.bake":
                    return {"agents": [{"name": "Default", "polygons": 900, "vertices": 2100}], "skippedBodies": []}
                if method == "play.step":
                    return {"ticks": params["ticks"]}
                return {}

        class FixedSamples(Perf.Capture):
            drawn = 4200

            def wait_for_views(self, client: Any, condition: Any, what: str) -> dict[str, Any]:
                return {"processHeapCommittedBytes": 2.0e8, "views": []}

            def first_render(self, client: Any, instances: int) -> tuple[list[float], dict[str, Any]]:
                stats = {"processHeapCommittedBytes": 3.0e8,
                         "views": [{"name": "game", "staticItems": 0, "foliageInstances": instances}]}
                return [40.0, 1.0, 12.0, 1.5, 1.25], stats

            def foliage_samples(self, client: Any) -> tuple[list[float], list[perf.GpuSample], dict[str, Any]]:
                return ([0.5, 0.75, 0.625], samples((2.0, 0.06), (2.5, 0.06), (1.5, 0.06), (2.0, 0.06)),
                        {"foliageInstances": 25875, "foliageInstancesVisible": self.drawn})

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.foliage_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.FOLIAGE_CPU_METRIC, 0.625), (Perf.FOLIAGE_GPU_METRIC, 2.0)])
        self.assertEqual(editor.calls.count("foliage.edit"), 3)
        self.assertEqual(editor.calls[-1], "navigation.bake")
        self.assertIn("play.stop", editor.calls)
        # One discarded warm start, then FOLIAGE_PLAY_STARTS pairs, each start stopped again.
        self.assertEqual(editor.calls.count("play.start"), 2 + 2 * Perf.FOLIAGE_PLAY_STARTS)
        hidden = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        hidden.drawn = 0
        hidden.foliage_cost(FakeEditor())
        self.assertIsNone(hidden.finish_gpu_metrics())
        self.assertEqual(hidden.metrics, [])
        self.assertEqual(len(hidden.warnings), 1)
        self.assertIn("foliage instances", hidden.warnings[0])

    def test_the_foliage_part_measures_landfall_at_the_map_corner_against_the_home_budget(self) -> None:
        # M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3N): the corner set is Landfall26k with its
        # camera, walker and island translated to Updraft's map corner, a multiple of the render origin's 256 m grid
        # 34.75 km out; its budget is the home set's, after the entry before it (phase 14's ledger: M68's after M71's
        # replay/Town35MinExact/MiB); and a home record is 224 bytes.
        self.assertEqual(Perf.FOLIAGE_CORNER_METRIC, "foliage/Landfall26kCorner/gpuMs")
        self.assertEqual(perf.BUDGETS[Perf.FOLIAGE_CORNER_METRIC], perf.BUDGETS[Perf.FOLIAGE_GPU_METRIC])
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.TOWN_RECORDING_METRIC) + 1], Perf.FOLIAGE_CORNER_METRIC)
        self.assertEqual(Perf.FOLIAGE_RECORD_BYTES, 224)
        self.assertTrue(all(value % 256.0 == 0.0 for value in Perf.FOLIAGE_CORNER))
        self.assertAlmostEqual(math.hypot(*Perf.FOLIAGE_CORNER) / 1000.0, 34.75, delta=0.01)
        home = Perf.landfall_ops()
        corner = Perf.landfall_ops(Perf.FOLIAGE_CORNER)
        self.assertEqual(len(home), len(corner))
        moved = []
        for at_home, at_corner in zip(home, corner):
            translation = at_home["params"]["components"].get("Transform", {}).get("Translation")
            if translation is None:
                self.assertEqual(at_home, at_corner)
                continue
            moved.append(at_home["params"]["name"])
            self.assertEqual(at_corner["params"]["components"]["Transform"]["Translation"],
                             [value + offset for value, offset in zip(translation, Perf.FOLIAGE_CORNER)])
        self.assertEqual(moved, ["Camera", "Walker", Perf.FOLIAGE_ENTITY.removeprefix("/")])
        # The camera's steps leave its render origin's 256 m reach within the session's ticks.
        self.assertLess(Perf.FOLIAGE_ORIGIN_MOVE_START, 256.0)
        steps = math.floor((256.0 - Perf.FOLIAGE_ORIGIN_MOVE_START) / Perf.FOLIAGE_ORIGIN_MOVE_STEP) + 1
        self.assertLess(steps + Perf.FOLIAGE_ORIGIN_MOVE_SHOWN + 3, Perf.FOLIAGE_ORIGIN_MOVE_TICKS)

    def test_the_origin_moves_frame_prints_its_gpu_rows_and_caches_beside_its_neighbours(self) -> None:
        # M68 (decision 3N, 3F's measure; the W68.3 review's finding 2): each view a read returns names its CPU frame,
        # render origin and static shadow cache, and its GPU rows belong to an earlier frame (gpuFrame); the lines name
        # the first frame seen whose origin differs from the frame seen before it, and print its rows and up to two
        # frames' on each side, with their sum and each frame's reused point and spot maps and precipitation face. The
        # cache keys its maps on absolute data (as the review's measure decided), so the move's frame reuses them too.
        passes = ("DepthNormal", "PointShadows", "PrecipitationOcclusion")

        def view(frame: int, move: int = 12, redrawn: tuple[int, ...] = (), lights: int = 16) -> dict[str, Any]:
            # A frame of `redrawn` draws its cached layers; its rows arrive with the view read two frames later.
            drawn = frame - 2 in redrawn
            stats = game_stats({"DepthNormal": 0.25, "PointShadows": 2.0 if drawn else 0.1,
                                "PrecipitationOcclusion": 0.3 if drawn else 0.01})["views"][0]
            cached = 0 if frame in redrawn else lights
            for entry in stats["passes"]:
                entry["drawCalls"] = 40 if entry["name"] == "PrecipitationOcclusion" and frame in redrawn else 0
            stats.update({"frame": str(frame), "gpuFrame": str(frame - 2),
                          "renderOrigin": [24576.0 if frame < move else 24832.0, 0.0, 25088.0],
                          "shadowedPointLights": lights, "cachedPointShadows": cached,
                          "shadowedSpotLights": lights, "cachedSpotShadows": cached})
            return stats

        views = [view(frame) for frame in range(5, 20)]
        printed = Perf.origin_move_lines(views, passes, 2)
        self.assertIsNotNone(printed)
        assert printed is not None
        lines, problem = printed
        self.assertIsNone(problem)
        self.assertIn("[24576.0, 0.0, 25088.0] (frame 11, the last seen there) to [24832.0, 0.0, 25088.0] at frame 12",
                      lines[0])
        self.assertIn("DepthNormal, PointShadows, PrecipitationOcclusion", lines[0])
        kept = "point maps reused 16 of 16, spot maps 16 of 16, the precipitation face kept"
        self.assertEqual(lines[1:], [f"  frame 10: 0.250, 0.100, 0.010; 0.360; {kept}",
                                     f"  frame 11: 0.250, 0.100, 0.010; 0.360; {kept}",
                                     f"  frame 12 (the move): 0.250, 0.100, 0.010; 0.360; {kept}",
                                     f"  frame 13: 0.250, 0.100, 0.010; 0.360; {kept}",
                                     f"  frame 14: 0.250, 0.100, 0.010; 0.360; {kept}"])
        # No move, or a move whose GPU rows never arrived: nothing to print.
        still = [view(frame, move=40) for frame in range(5, 20)]
        self.assertIsNone(Perf.origin_move_lines(still, passes, 2))
        self.assertIsNone(Perf.origin_move_lines(views[:8], passes, 2))
        # Frames no read answered (a step's own) leave gaps: the move is the first frame seen at the new origin, the
        # rows of the frames between still arrive by their gpuFrame, and their unread caches break nothing.
        gapped = [view(frame) for frame in (5, 6, 7, 10, 12, 13, 14, 15, 16)]
        printed = Perf.origin_move_lines(gapped, passes, 2)
        assert printed is not None
        lines, problem = printed
        self.assertIsNone(problem)
        self.assertIn("(frame 10, the last seen there) to [24832.0, 0.0, 25088.0] at frame 12", lines[0])
        self.assertEqual([line.split(":")[0] for line in lines[1:]],
                         ["  frame 10", "  frame 11", "  frame 12 (the move)", "  frame 13", "  frame 14"])
        self.assertTrue(lines[2].endswith("; its caches not read"))
        # The move's frame redrawing its cached layers (the keying on the origin the review's measure found, 0 of 16
        # reused and the face drawn), a frame beside it redrawing one (something else changed), and a session with
        # nothing for the cache to keep are each named.
        printed = Perf.origin_move_lines([view(frame, redrawn=(12,)) for frame in range(5, 20)], passes, 2)
        assert printed is not None
        lines, problem = printed
        self.assertEqual(lines[3], "  frame 12 (the move): 0.250, 2.000, 0.300; 2.550; point maps reused 0 of 16, "
                                   "spot maps 0 of 16, the precipitation face drawn")
        self.assertIn("the move's frame 12 did not reuse", str(problem))
        _, problem = Perf.origin_move_lines([view(frame, redrawn=(14,)) for frame in range(5, 20)], passes, 2)
        self.assertIn("frame 14 beside the move did not reuse", str(problem))
        _, problem = Perf.origin_move_lines([view(frame, lights=0) for frame in range(5, 20)], passes, 2)
        self.assertIn("point maps reused 0 of 0", str(problem))
        # One frame beside the move read is enough; none is not.
        _, problem = Perf.origin_move_lines([view(frame) for frame in (5, 6, 11, 12, 13, 14)], passes, 2)
        self.assertIsNone(problem)
        _, problem = Perf.origin_move_lines([view(frame) for frame in (5, 6, 7, 8, 12, 14)], passes, 2)
        self.assertIn("no frame beside the move's frame 12 had its caches read", str(problem))

    def test_the_origin_move_session_adds_cached_shadowed_lamps_and_rain_for_the_move_to_keep(self) -> None:
        # The W68.3 review's finding 2: decision 3F's measure needs layers the static shadow cache keeps. The gale goes
        # (a map holding a swaying tree renders every frame); 16 shadowed point lights and 16 shadowed spot lights, the
        # budgets' worst case, stand on the island ahead of the camera, the four full-size point shadows' row brighter;
        # rain gives the precipitation face, whose box holds the camera's steps around the move in one cell; and the
        # print shows the cached layers' rows, which the move's frame must reuse as its neighbours do.
        ops = Perf.origin_move_ops()
        self.assertEqual(ops[0], {"method": "entity.destroy", "params": {"entities": ["/Gale"]}})
        created = {op["params"]["name"]: op["params"] for op in ops if op["method"] == "entity.create"}
        weather = created["Rain"]["components"]["Weather"]
        self.assertEqual((weather["Precipitation"], weather["Area"]), ("Rain", Perf.FOLIAGE_ORIGIN_MOVE_RAIN_AREA))
        self.assertEqual(created["Lamps"]["components"], {"Static": {}})
        points = [params for name, params in created.items() if "PointLight" in params["components"]]
        spots = [params for name, params in created.items() if "SpotLight" in params["components"]]
        self.assertEqual(len(points), Perf.FOLIAGE_ORIGIN_MOVE_LAMPS)
        self.assertEqual(len(spots), Perf.FOLIAGE_ORIGIN_MOVE_LAMPS)
        self.assertEqual(Perf.FOLIAGE_ORIGIN_MOVE_LAMPS, 16)  # MaxPointShadowLights and MaxSpotShadowLights
        self.assertTrue(all(params["components"]["PointLight"]["CastShadows"] for params in points))
        self.assertTrue(all(params["components"]["SpotLight"]["CastShadows"] for params in spots))
        self.assertTrue(all(params["components"]["Transform"]["EulerAngles"] == [-90, 0, 0] for params in spots))
        intensities = sorted((params["components"]["PointLight"]["Intensity"] for params in points), reverse=True)
        self.assertEqual(intensities[3], 10 * intensities[4])  # the four full-size point shadows stand out
        poles = [params for params in created.values() if params.get("parent") == "/Lamps"]
        self.assertEqual(len(poles), 2 * Perf.FOLIAGE_ORIGIN_MOVE_LAMPS)
        # Every lamp on the island at the corner, ahead of the camera.
        half = Perf.FOLIAGE_EXTENT / 2
        camera = next(op["params"] for op in Perf.landfall_ops(Perf.FOLIAGE_CORNER)
                      if op["params"]["name"] == "Camera")["components"]["Transform"]["Translation"]
        for params in points + spots:
            x, _, z = params["components"]["Transform"]["Translation"]
            self.assertTrue(abs(x - Perf.FOLIAGE_CORNER[0]) < half and abs(z - Perf.FOLIAGE_CORNER[2]) < half, params)
            self.assertTrue(20.0 < camera[2] - z < 60.0 and abs(x - camera[0] - Perf.FOLIAGE_ORIGIN_MOVE_START) < 30.0,
                            params)
        # The rain box's cells (half its Area) hold the camera's steps before, at and after the move in one.
        cell = Perf.FOLIAGE_ORIGIN_MOVE_RAIN_AREA / 2
        start = Perf.FOLIAGE_CORNER[0] + Perf.FOLIAGE_ORIGIN_MOVE_START
        steps = [start + Perf.FOLIAGE_ORIGIN_MOVE_STEP * (k + 1) for k in range(Perf.FOLIAGE_ORIGIN_MOVE_TICKS)]
        move = next(index for index, x in enumerate(steps) if x - Perf.FOLIAGE_CORNER[0] > 256.0)
        self.assertEqual(len({math.floor(x / cell) for x in steps[move - 1:move + 2]}), 1)
        # The print reads the cached layers' rows beside the corner's own.
        self.assertTrue(set(Perf.FOLIAGE_PASSES) < set(Perf.FOLIAGE_ORIGIN_MOVE_PASSES))
        self.assertTrue({"SpotShadows", "PointShadows", "TerrainShadows", "PrecipitationOcclusion"}
                        <= set(Perf.FOLIAGE_ORIGIN_MOVE_PASSES))

    def test_the_corner_metric_is_captured_only_when_the_game_view_drew_part_of_the_corners_scatter(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[str] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append(method)
                return {}

        class FixedRuns(Perf.Capture):
            drawn = 4200
            moved = True
            void = False

            def foliage_run(self, client: Any, scene: str) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                self.runs.append(scene)
                value = 2.0 if scene == Perf.FOLIAGE_CORNER_SCENE else 1.5
                return (samples((value, 0.06), (value, 0.06)),
                        {"foliageInstances": 25875, "foliageInstancesVisible": self.drawn,
                         "renderOrigin": [24576.0, 0.0, 25088.0]})

            def origin_move_views(self, client: Any) -> list[dict[str, Any]]:
                if not self.moved:
                    return []
                frames = []
                for frame in range(8, 16):
                    stats = game_stats({name: 0.5 for name in Perf.FOLIAGE_ORIGIN_MOVE_PASSES})["views"][0]
                    redrawn = self.void
                    for entry in stats["passes"]:
                        entry["drawCalls"] = 12 if redrawn else 0
                    stats.update({"frame": str(frame), "gpuFrame": str(frame - 2),
                                  "renderOrigin": [24576.0 if frame < 10 else 24832.0, 0.0, 25088.0],
                                  "shadowedPointLights": 16, "cachedPointShadows": 0 if redrawn else 16,
                                  "shadowedSpotLights": 16, "cachedSpotShadows": 0 if redrawn else 16})
                    frames.append(stats)
                return frames

        capture = FixedRuns(Console(json_mode=True), engine_client, "vulkan")
        capture.runs = []
        editor = FakeEditor()
        capture.foliage_corner(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.FOLIAGE_CORNER_METRIC, 2.0)])
        # The corner's scene is made once and the empty scene opened (scene.open refuses the active scene), then its
        # runs alternate with the home scene's, the corner's first.
        self.assertEqual(editor.calls.count("foliage.edit"), 3)
        self.assertEqual(editor.calls[-2:], ["scene.save", "scene.open"])
        self.assertEqual(capture.runs, [Perf.FOLIAGE_CORNER_SCENE, Perf.FOLIAGE_SCENE] * Perf.FOLIAGE_CORNER_RUNS)
        hidden = FixedRuns(Console(json_mode=True), engine_client, "vulkan")
        hidden.runs = []
        hidden.drawn = 0
        hidden.foliage_corner(FakeEditor())
        self.assertIsNone(hidden.finish_gpu_metrics())
        self.assertEqual(len(hidden.warnings), 1)
        self.assertIn("foliage instances", hidden.warnings[0])
        still = FixedRuns(Console(json_mode=True), engine_client, "vulkan")
        still.runs = []
        still.moved = False
        still.foliage_corner(FakeEditor())
        still.finish_gpu_metrics()
        self.assertEqual([metric.name for metric in still.metrics], [Perf.FOLIAGE_CORNER_METRIC])
        self.assertEqual(len(still.warnings), 1)
        self.assertIn("origin move not printed", still.warnings[0])
        # A move whose frames redrew their cached layers (the cache keyed on the origin) warns.
        void = FixedRuns(Console(json_mode=True), engine_client, "vulkan")
        void.runs = []
        void.void = True
        void.foliage_corner(FakeEditor())
        void.finish_gpu_metrics()
        self.assertEqual([metric.name for metric in void.metrics], [Perf.FOLIAGE_CORNER_METRIC])
        self.assertEqual(len(void.warnings), 1)
        self.assertIn("the origin move did not keep the cached layers", void.warnings[0])

    def test_the_terrain_part_shades_a_1km_ridged_island_of_eight_layers_against_its_budgets(self) -> None:
        # M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3L): terrain/Shadows/gpuMs reads the
        # TerrainShadows row of a 1 km island of a generated 1,025 x 1,025 ridged heightmap under a low sun with four
        # cascades (budget 0.5 ms); terrain/Layers8/gpuCostMs the TerrainDepthNormal and TerrainForward rows with eight
        # layers, two Triplanar, less the same island with four (budget 0.3 ms). The terrain part follows animation, the
        # last of phase 10's; M59's decals part follows it, and M61's weather part comes after that.
        self.assertEqual(Perf.CAPTURE_PARTS[10:12], ("animation", "terrain"))
        self.assertLess(Perf.CAPTURE_PARTS.index("terrain"), Perf.CAPTURE_PARTS.index("decals"))
        self.assertEqual(perf.BUDGETS[Perf.TERRAIN_SHADOWS_METRIC], 0.5)
        self.assertEqual(perf.BUDGETS[Perf.TERRAIN_LAYERS_METRIC], 0.3)
        stats = {"views": [{"name": "game", "gpuAvailable": True, "passes": [
            {"name": "TerrainShadows", "gpuAvailable": True, "gpuMilliseconds": 0.25},
            {"name": "TerrainDepthNormal", "gpuAvailable": True, "gpuMilliseconds": 0.5},
            {"name": "TerrainForward", "gpuAvailable": True, "gpuMilliseconds": 0.75},
            {"name": "Bloom", "gpuAvailable": True, "gpuMilliseconds": 0.0625}]}]}
        view = Perf.game_view(stats)
        self.assertEqual(Perf.gpu_sample(view, Perf.TERRAIN_SHADOWS_PASSES), perf.GpuSample(0.25, 0.0625))
        self.assertEqual(Perf.gpu_sample(view, Perf.TERRAIN_LAYERS_PASSES), perf.GpuSample(1.25, 0.0625))
        # The heightmap: 1,025 squared 16-bit samples over the whole range, ridged (every row varies).
        heightmap = Perf.terrain_heightmap()
        side = Perf.TERRAIN_RESOLUTION
        self.assertEqual(len(heightmap), side * side * 2)
        heights = memoryview(heightmap).cast("H")
        self.assertEqual(min(heights), 0)
        self.assertGreater(max(heights), 60000)
        for row in (0, side // 2, side - 1):
            self.assertGreater(len(set(heights[row * side:(row + 1) * side])), 100, row)
        ops = Perf.terrain_ops()
        components = {op["params"]["name"]: op["params"]["components"] for op in ops}
        terrain = components[Perf.TERRAIN_ENTITY.removeprefix("/")]["Terrain"]
        self.assertEqual(terrain["Size"], [Perf.TERRAIN_EXTENT, Perf.TERRAIN_EXTENT])
        self.assertEqual(terrain["Heightfield"], Perf.TERRAIN_HEIGHTFIELD)
        self.assertTrue(terrain["CastShadows"])
        self.assertEqual(len(terrain["Layers"]), 8)
        self.assertEqual([layer["Triplanar"] for layer in terrain["Layers"]].count(True), 2)
        self.assertEqual([layer["Triplanar"] for layer in terrain["Layers"][:4]], [False] * 4)
        sun = components["Sun"]
        self.assertEqual(sun["DirectionalLight"]["CascadeCount"], 4)
        self.assertTrue(sun["DirectionalLight"]["CastShadows"])
        self.assertGreaterEqual(sun["Transform"]["EulerAngles"][0], -20)
        self.assertTrue(components["Rendering"]["PostProcess"]["BloomEnabled"])
        # Every layer from 1 to 7 is painted, inside the island: both splat maps weigh their layers.
        strokes = Perf.terrain_paint_strokes()
        self.assertEqual([stroke["layer"] for stroke in strokes], list(range(1, 8)))
        half = Perf.TERRAIN_EXTENT / 2
        for stroke in strokes:
            self.assertTrue(stroke["points"], stroke["layer"])
            for point in stroke["points"]:
                self.assertLess(abs(point[0]) + stroke["radius"], half)
                self.assertLess(abs(point[2]) + stroke["radius"], half)

    def test_the_terrain_cost_is_captured_only_when_the_game_view_drew_the_terrain_and_its_shadow_chunks(self) -> None:
        class FakeEditor:
            def __init__(self, splat_map2: str | None = "5a1e5a1e5a1e5a1e") -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.splat_map2 = splat_map2

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "entity.get":
                    return {"entity": {"components": {"Terrain": {"SplatMap2": self.splat_map2}}}}
                return {}

        class FixedSamples(Perf.Capture):
            shadow_chunks = 340
            sessions: list[tuple[dict[str, Any], dict[str, Any]]] = []

            def terrain_samples(self, client: Any, eight: dict[str, Any], four: dict[str, Any]) -> tuple[
                    list[perf.GpuSample], list[perf.GpuSample], list[perf.GpuSample], dict[str, Any]]:
                self.sessions = [*self.sessions, (eight, four)]
                return (samples((0.25, 0.06), (0.5, 0.06), (0.375, 0.06)),
                        samples((1.25, 0.06), (1.5, 0.06), (1.375, 0.06)),
                        samples((1.0, 0.06), (1.125, 0.06), (1.0, 0.06)),
                        {"terrainChunks": 120, "terrainShadowChunks": self.shadow_chunks, "terrainShadowDraws": 40})

        with tempfile.TemporaryDirectory() as directory:
            capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            editor = FakeEditor()
            capture.terrain_cost(editor, Path(directory))
            self.assertEqual((Path(directory) / Perf.TERRAIN_HEIGHTMAP).stat().st_size,
                             Perf.TERRAIN_RESOLUTION ** 2 * 2)
            capture.finish_gpu_metrics()
            self.assertEqual(capture.warnings, [])
            self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                             [(Perf.TERRAIN_SHADOWS_METRIC, 0.375), (Perf.TERRAIN_LAYERS_METRIC, 0.375)])
            methods = [method for method, _ in editor.calls]
            self.assertEqual(methods[0], "terrain.importHeightmap")
            self.assertEqual(methods.count("terrain.edit"), 7)
            # One session of the two sets: the eight layers over the second splat map the strokes made, and the
            # baseline with the first four layers, none Triplanar, without the second splat map.
            self.assertEqual(len(capture.sessions), 1)
            eight, four = capture.sessions[0]
            self.assertEqual(eight, {"Layers": Perf.terrain_layers(), "SplatMap2": "5a1e5a1e5a1e5a1e"})
            self.assertEqual(len(four["Layers"]), 4)
            self.assertEqual([layer["Triplanar"] for layer in four["Layers"]], [False] * 4)
            self.assertIsNone(four["SplatMap2"])

            hidden = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            hidden.shadow_chunks = 0
            hidden.terrain_cost(FakeEditor(), Path(directory))
            self.assertIsNone(hidden.finish_gpu_metrics())
            self.assertEqual(hidden.metrics, [])
            self.assertEqual(len(hidden.warnings), 1)
            self.assertIn("0 shadow chunks", hidden.warnings[0])

            # Strokes that made no second splat map leave nothing to measure.
            unpainted = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            unpainted.terrain_cost(FakeEditor(splat_map2=None), Path(directory))
            self.assertEqual(unpainted.sessions, [])
            self.assertIsNone(unpainted.finish_gpu_metrics())
            self.assertEqual(len(unpainted.warnings), 1)
            self.assertIn("SplatMap2", unpainted.warnings[0])

    def test_the_photo_part_measures_the_forests_depth_of_field_and_a_1080p_photo_against_its_budgets(self) -> None:
        # M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3J): photo/DepthOfField1080p/gpuMs reads the DepthOfField
        # row of the forest under a camera lens at Medium quality (budget 1.5 ms); photo/Capture1080p/ms the capture
        # time of 1920 x 1080 photos with TAA (budget 150 ms). The photo part follows terrain.
        self.assertEqual(Perf.CAPTURE_PARTS[11:13], ("terrain", "photo"))
        self.assertEqual(perf.BUDGETS[Perf.PHOTO_DEPTH_OF_FIELD_METRIC], 1.5)
        self.assertEqual(perf.BUDGETS[Perf.PHOTO_CAPTURE_METRIC], 150.0)
        self.assertTrue(Perf.PHOTO_LENS["DepthOfField"])
        self.assertEqual(Perf.PHOTO_LENS["Quality"], "Medium")
        stats = {"views": [{"name": "game", "gpuAvailable": True, "passes": [
            {"name": "DepthOfField", "gpuAvailable": True, "gpuMilliseconds": 0.5},
            {"name": "Bloom", "gpuAvailable": True, "gpuMilliseconds": 0.0625}]}]}
        self.assertEqual(Perf.gpu_sample(Perf.game_view(stats), Perf.PHOTO_DEPTH_OF_FIELD_PASSES),
                         perf.GpuSample(0.5, 0.0625))

    def test_the_photo_cost_reads_the_depth_of_field_row_and_each_photos_capture_time(self) -> None:
        class FakeEditor:
            def __init__(self, served: str = "Pending") -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.served = served
                self.captures = 0

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "script.eval":
                    taken = "Photos.Take" in params["code"]
                    return {"value": "Pending" if taken else [self.served, "the capture failed"]}
                if method == "play.step" and params.get("render") == "None":
                    self.captures += 1
                if method == "stats.get":
                    return {"photos": {"lastCaptureMilliseconds": 100.0 + self.captures}}
                return {}

        class FixedSamples(Perf.Capture):
            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                return samples((0.75, 0.06), (1.0, 0.06), (0.875, 0.06)), {}

        with tempfile.TemporaryDirectory() as directory:
            capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            editor = FakeEditor()
            capture.photo_cost(editor, Path(directory))
            capture.finish_gpu_metrics()
            self.assertEqual(capture.warnings, [])
            measured = {metric.name: metric for metric in capture.metrics}
            self.assertEqual(measured[Perf.PHOTO_DEPTH_OF_FIELD_METRIC].median, 0.875)
            capture_metric = measured[Perf.PHOTO_CAPTURE_METRIC]
            self.assertEqual(capture_metric.samples, Perf.PHOTO_CAPTURES)
            self.assertEqual(capture_metric.median, 104.5)
            methods = [method for method, _ in editor.calls]
            # No forest in the copy: the part generates it, then lends its camera the lens and its view TAA, unsaved.
            self.assertEqual(methods[0], "scene.new")
            updates = [params for method, params in editor.calls if method == "entity.update"]
            self.assertEqual(updates[0], {"entity": "/Camera", "components": {"CameraLens": Perf.PHOTO_LENS}})
            self.assertEqual(updates[1]["components"]["PostProcess"], {"AntiAliasing": "Taa"})
            self.assertEqual(methods.count("scene.save"), 1)
            takes = [params["code"] for method, params in editor.calls
                     if method == "script.eval" and "Photos.Take" in params["code"]]
            self.assertEqual(len(takes), Perf.PHOTO_CAPTURES)
            self.assertIn("Width = 1920, Height = 1080", takes[0])

            # A photo that fails leaves the capture metric out, with a warning naming it.
            failing = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            failing.photo_cost(FakeEditor(served="Failed"), Path(directory))
            failing.finish_gpu_metrics()
            self.assertEqual([metric.name for metric in failing.metrics], [Perf.PHOTO_DEPTH_OF_FIELD_METRIC])
            self.assertEqual(len(failing.warnings), 1)
            self.assertIn("the capture failed", failing.warnings[0])

    def test_the_terrain_cost_alternates_its_two_sets_run_by_run_in_one_session(self) -> None:
        # The Layers8 fix (Docs/Decisions/0074-m54-terrain-for-islands.md): two sessions in turn left the four-layer
        # baseline's samples in a slower GPU state, run after run; in one session that switches the play scene's
        # terrain before each run, both sets are taken in the same state.
        class AlternatingEditor:
            def __init__(self) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.layers = 0

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "entity.update":
                    self.layers = len(params["components"]["Terrain"]["Layers"])
                if method != "stats.get":
                    return {}
                rows = 1.0 if self.layers == 8 else 0.75
                return {"views": [{"name": "game", "gpuAvailable": True, "terrainChunks": 120, "passes": [
                    {"name": "TerrainShadows", "gpuAvailable": True, "gpuMilliseconds": 0.125},
                    {"name": "TerrainDepthNormal", "gpuAvailable": True, "gpuMilliseconds": rows / 2},
                    {"name": "TerrainForward", "gpuAvailable": True, "gpuMilliseconds": rows / 2},
                    {"name": "Bloom", "gpuAvailable": True, "gpuMilliseconds": 0.0625}]}]}

        editor = AlternatingEditor()
        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        eight = {"Layers": Perf.terrain_layers(), "SplatMap2": "5a1e5a1e5a1e5a1e"}
        four = {"Layers": Perf.terrain_layers()[:4], "SplatMap2": None}
        shadows, eights, fours, view = capture.terrain_samples(editor, eight, four)
        self.assertEqual(shadows, samples(*([(0.125, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(eights, samples(*([(1.0, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(fours, samples(*([(0.75, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(view["terrainChunks"], 120)
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:2], ["play.start", "play.step"])
        self.assertEqual(methods[-1], "play.stop")
        self.assertEqual(methods.count("play.start"), 1)
        # Each run: the play scene's terrain set, then the run's rendered ticks and its stats, eight and four in turn.
        runs = [params for method, params in editor.calls if method == "entity.update"]
        self.assertEqual(len(runs), 2 * Perf.LOOK_SAMPLES)
        self.assertEqual([run["components"]["Terrain"] for run in runs], [eight, four] * Perf.LOOK_SAMPLES)
        self.assertTrue(all(run["target"] == "play" and run["entity"] == Perf.TERRAIN_ENTITY for run in runs))
        self.assertEqual(methods[2:-1], ["entity.update", "play.step", "stats.get"] * (2 * Perf.LOOK_SAMPLES))

    def test_the_decals_part_draws_1000_decals_and_four_trails_over_a_dune_against_its_budget(self) -> None:
        # M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3K): decals/Decals1000Trails4/gpuCostMs reads the
        # rows the decals and trails reach, with them less without them (budget 1.5 ms). The decals part is the last of
        # M59's, after M60's photo part; M61's weather part follows it (the landing, phase 11's train order), and M64's
        # volumetric part follows that (phase 12's).
        photo = Perf.CAPTURE_PARTS.index("photo")
        self.assertEqual(Perf.CAPTURE_PARTS[photo:photo + 3], ("photo", "decals", "weather"))
        self.assertEqual(perf.BUDGETS[Perf.DECALS_METRIC], 1.5)
        stats = {"views": [{"name": "game", "gpuAvailable": True, "passes": [
            {"name": "Decals", "gpuAvailable": True, "gpuMilliseconds": 0.125},
            {"name": "DepthNormal", "gpuAvailable": True, "gpuMilliseconds": 0.25},
            {"name": "ForwardOpaque", "gpuAvailable": True, "gpuMilliseconds": 0.5},
            {"name": "Particles", "gpuAvailable": True, "gpuMilliseconds": 0.0625},
            {"name": "Bloom", "gpuAvailable": True, "gpuMilliseconds": 0.0625}]}]}
        self.assertEqual(Perf.gpu_sample(Perf.game_view(stats), Perf.DECALS_PASSES), perf.GpuSample(0.9375, 0.0625))
        ops = Perf.decals_ops()
        components = {op["params"]["name"]: op["params"]["components"] for op in ops}
        terrain = components["Dune"]["Terrain"]
        self.assertEqual(terrain["Size"], [Perf.DECALS_EXTENT, Perf.DECALS_EXTENT])
        self.assertEqual(terrain["Heightfield"], Perf.DECALS_HEIGHTFIELD)
        # The set holds the 1,000 placements its placer makes, on the layer the camera's second set leaves out.
        tracks = components["Tracks"]
        self.assertGreaterEqual(tracks["DecalSet"]["Capacity"], Perf.DECALS_COUNT)
        self.assertEqual(tracks["DecalSet"]["Lifetime"], 0)
        self.assertEqual(tracks["DecalSet"]["Material"], Perf.DECALS_MATERIAL)
        self.assertEqual(tracks["RenderLayer"], {"Layer": "Effects"})
        self.assertEqual(tracks["Script"]["Scripts"], [{"Script": Perf.DECALS_PLACER}])
        self.assertIn(f"local ROWS = {Perf.DECALS_ROWS}\nlocal PER_ROW = {Perf.DECALS_PER_ROW}\n",
                      Perf.DECALS_PLACER_SOURCE)
        self.assertEqual(Perf.DECALS_ROWS * Perf.DECALS_PER_ROW, Perf.DECALS_COUNT)
        # Every print lies inside the camera's view at 1920 x 1080 with a margin for its box: at the ground's height,
        # and up to the terrain's full HeightScale within the dune stroke's radius of its line (the only place it
        # raises).
        camera = components["Camera"]
        self.assertEqual(camera["Transform"]["Translation"], Perf.DECALS_CAMERA_POSITION)
        pitch = math.radians(camera["Transform"]["EulerAngles"][0])
        forward = (0.0, math.sin(pitch), -math.cos(pitch))
        up = (0.0, math.cos(pitch), math.sin(pitch))
        tan_vertical = math.tan(math.radians(camera["Camera"]["VerticalFov"]) / 2)
        tan_horizontal = tan_vertical * Perf.LOOK_WIDTH / Perf.LOOK_HEIGHT
        stroke = Perf.decals_dune_stroke()
        dune_z = stroke["points"][0][2]
        placements = Perf.decals_placements()
        self.assertEqual(len(placements), Perf.DECALS_COUNT)
        for x, z in placements:
            heights = [0.0, Perf.DECALS_HEIGHT_SCALE] if abs(z - dune_z) <= stroke["radius"] else [0.0]
            for height in heights:
                relative = (x - Perf.DECALS_CAMERA_POSITION[0], height - Perf.DECALS_CAMERA_POSITION[1],
                            z - Perf.DECALS_CAMERA_POSITION[2])
                depth = sum(a * b for a, b in zip(relative, forward))
                self.assertGreater(depth, 1.0, (x, z, height))
                self.assertLess(abs(relative[0]) / depth, 0.95 * tan_horizontal, (x, z, height))
                self.assertLess(abs(sum(a * b for a, b in zip(relative, up))) / depth, 0.95 * tan_vertical,
                                (x, z, height))
        trails = [name for name, entity in components.items() if "Trail" in entity]
        self.assertEqual(len(trails), Perf.DECALS_TRAILS)
        for name in trails:
            self.assertEqual(components[name]["RenderLayer"], {"Layer": "Effects"}, name)
            self.assertEqual(components[name]["Script"]["Scripts"], [{"Script": Perf.DECALS_CIRCLER}], name)
        self.assertEqual(sum(1 for entity in components.values() if "MeshRenderer" in entity), Perf.DECALS_CUBES)
        self.assertEqual(components["Camera"]["CameraLayers"], {"Layers": Perf.DECALS_LAYERS})
        self.assertTrue(components["Rendering"]["PostProcess"]["BloomEnabled"])
        self.assertEqual(Perf.decals_dune_stroke()["tool"], "Raise")

    def test_the_decals_cost_alternates_its_two_sets_and_is_captured_only_when_the_view_drew_them(self) -> None:
        # The two sets alternate run by run in one session (M54's Layers8 fix), by the play camera's layers: Default and
        # Effects, where the set and the trails draw, then Default alone.
        class AlternatingEditor:
            def __init__(self, decals: int = 1000, segments: int = 250) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.layers: list[str] = []
                self.decals = decals
                self.segments = segments

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "entity.update":
                    self.layers = params["components"]["CameraLayers"]["Layers"]
                if method != "stats.get":
                    return {}
                drawn = self.layers == Perf.DECALS_LAYERS
                return {"views": [{"name": "game", "gpuAvailable": True, "decals": self.decals if drawn else 0,
                                   "trailSegments": self.segments if drawn else 0, "passes": [
                                       {"name": "ForwardOpaque", "gpuAvailable": True,
                                        "gpuMilliseconds": 1.5 if drawn else 1.0},
                                       {"name": "Bloom", "gpuAvailable": True, "gpuMilliseconds": 0.0625}]}]}

        editor = AlternatingEditor()
        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        decals, plain, view = capture.decals_samples(editor)
        self.assertEqual(decals, samples(*([(1.5, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(plain, samples(*([(1.0, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(view["decals"], 1000)
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:2], ["play.start", "play.step"])
        self.assertEqual(methods[-1], "play.stop")
        runs = [params for method, params in editor.calls if method == "entity.update"]
        self.assertEqual([run["components"]["CameraLayers"]["Layers"] for run in runs],
                         [Perf.DECALS_LAYERS, ["Default"]] * Perf.LOOK_SAMPLES)
        self.assertTrue(all(run["target"] == "play" and run["entity"] == Perf.DECALS_CAMERA for run in runs))

        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        capture.decals_cost(AlternatingEditor())
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics], [(Perf.DECALS_METRIC, 0.5)])
        # A view that drew fewer than all 1,000 decals measures another load: nothing is captured, and the warning says
        # how many it drew.
        short = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        short.decals_cost(AlternatingEditor(decals=998))
        self.assertIsNone(short.finish_gpu_metrics())
        self.assertEqual(short.metrics, [])
        self.assertEqual(len(short.warnings), 1)
        self.assertIn("998 of the 1000 decals", short.warnings[0])
        # A view that drew no trail segment captures nothing.
        hidden = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        hidden.decals_cost(AlternatingEditor(segments=0))
        self.assertIsNone(hidden.finish_gpu_metrics())
        self.assertEqual(hidden.metrics, [])
        self.assertEqual(len(hidden.warnings), 1)

    def test_the_weather_part_measures_a_storm_lit_clouds_and_a_particle_world_against_its_budgets(self) -> None:
        # M61 (Docs/Decisions/0082-m61-weather.md decision 3J): weather/Storm/gpuMs reads the PrecipitationOcclusion
        # and Precipitation rows of rain at Rate 1 over a harbour of 64 roofed houses, the camera crossing a cell of the
        # drops' grid every two seconds (budget 1.0 ms); particles/Lit/gpuCostMs the Particles row of four clouds of
        # 4,096 particles Lit less Unlit (budget 0.3 ms); particles/World4096/stepMs a tick of 4,096 particles stepped
        # with a ParticleWorld over the terrain part's island and an Ocean (budget 1.0 ms). The weather part follows
        # the decals part (M64's volumetric part follows it in phase 12).
        self.assertEqual(Perf.CAPTURE_PARTS[Perf.CAPTURE_PARTS.index("decals") + 1], "weather")
        self.assertEqual(perf.BUDGETS[Perf.WEATHER_STORM_METRIC], 1.0)
        self.assertEqual(perf.BUDGETS[Perf.WEATHER_LIT_METRIC], 0.3)
        self.assertEqual(perf.BUDGETS[Perf.WEATHER_WORLD_METRIC], 1.0)
        budgets = list(perf.BUDGETS)
        storm = budgets.index(Perf.WEATHER_STORM_METRIC)
        self.assertEqual(budgets[storm:storm + 3],
                         [Perf.WEATHER_STORM_METRIC, Perf.WEATHER_LIT_METRIC, Perf.WEATHER_WORLD_METRIC])
        view = Perf.game_view(game_stats({"PrecipitationOcclusion": 0.125, "Precipitation": 0.5, "Particles": 0.75,
                                          "Bloom": 0.0625}))
        self.assertEqual(Perf.gpu_sample(view, Perf.WEATHER_STORM_PASSES), perf.GpuSample(0.625, 0.0625))
        self.assertEqual(Perf.gpu_sample(view, Perf.WEATHER_LIT_PASSES), perf.GpuSample(0.75, 0.0625))

        # The storm: rain at Rate 1 with splashes over the default 25 m box, the camera moved a cell (12.5 m) every two
        # seconds by its dolly, the bloom on for the reference row, and 64 houses, each a body and a roof.
        components = {op["params"]["name"]: op["params"]["components"] for op in Perf.storm_ops()}
        weather = components["Storm"]["Weather"]
        self.assertEqual((weather["Precipitation"], weather["Rate"], weather["Splashes"]), ("Rain", 1, True))
        self.assertNotIn("Area", weather)
        self.assertEqual(Perf.WEATHER_DOLLY_SPEED * 2.0, 25.0 / 2.0)
        self.assertIn(f"{Perf.WEATHER_DOLLY_SPEED} * dt", Perf.WEATHER_DOLLY_SOURCE)
        self.assertEqual(components["Camera"]["Script"]["Scripts"], [{"Script": Perf.WEATHER_DOLLY}])
        self.assertTrue(components["Camera"]["Camera"]["Primary"])
        self.assertTrue(components["Rendering"]["PostProcess"]["BloomEnabled"])
        self.assertTrue(components["Sun"]["DirectionalLight"]["CastShadows"])
        self.assertEqual(components["Ground"]["Terrain"]["Heightfield"], Perf.WEATHER_STORM_HEIGHTFIELD)
        self.assertEqual(sum(name.startswith("House") for name in components), 64)
        self.assertEqual(sum(name.startswith("Roof") for name in components), 64)
        for stroke in Perf.storm_ground_strokes():
            self.assertEqual((stroke["entity"], stroke["tool"]), ("/Ground", "Raise"))

        # The lit clouds: four emitters bursting their 4,096 particles at once, living through the session, Lit.
        components = {op["params"]["name"]: op["params"]["components"] for op in Perf.lit_particles_ops()}
        self.assertTrue(components["Rendering"]["PostProcess"]["BloomEnabled"])
        self.assertTrue(components["Sun"]["DirectionalLight"]["CastShadows"])
        self.assertEqual(sum("PointLight" in entity for entity in components.values()), 4)
        for name in Perf.WEATHER_LIT_EMITTERS:
            emitter = components[name.removeprefix("/")]
            self.assertEqual(emitter["ParticleEmitter"]["Burst"], Perf.WEATHER_LIT_PARTICLES)
            self.assertEqual(emitter["ParticleEmitter"]["MaxParticles"], 4096)
            self.assertNotIn("Blend", emitter["ParticleEmitter"])  # Alpha, the default
            self.assertGreater(emitter["ParticleEmitter"]["Lifetime"][0], 60)
            self.assertEqual(emitter["ParticleLook"]["Lighting"], "Lit")

        # The ParticleWorld: 4,096 particles of a 2 s lifetime (Rate 2,048) bouncing off the 1 km island of the
        # terrain part's heightmap and an Ocean, carried by a Wind.
        components = {op["params"]["name"]: op["params"]["components"] for op in Perf.weather_world_ops()}
        spray = components[Perf.WEATHER_WORLD_EMITTER.removeprefix("/")]
        emitter = spray["ParticleEmitter"]
        self.assertEqual(emitter["MaxParticles"], Perf.WEATHER_WORLD_PARTICLES)
        self.assertEqual(emitter["Rate"] * emitter["Lifetime"][0], Perf.WEATHER_WORLD_PARTICLES)
        self.assertEqual(emitter["Lifetime"][0], emitter["Lifetime"][1])
        self.assertLess(emitter["Lifetime"][0] * 64, Perf.WEATHER_WORLD_WARM_UP_TICKS)
        self.assertEqual(spray["ParticleWorld"]["Response"], "Bounce")
        self.assertGreater(spray["ParticleWorld"]["WindInfluence"], 0)
        terrain = components["Island"]["Terrain"]
        self.assertEqual((terrain["Heightfield"], terrain["Size"]),
                         (Perf.WEATHER_WORLD_HEIGHTFIELD, [Perf.TERRAIN_EXTENT, Perf.TERRAIN_EXTENT]))
        self.assertEqual(components["Sea"]["Transform"]["Translation"][1], Perf.WEATHER_WORLD_OCEAN_HEIGHT)
        self.assertLess(Perf.WEATHER_WORLD_OCEAN_HEIGHT, Perf.TERRAIN_HEIGHT_SCALE)
        self.assertIn("Wind", components["Gale"])

    def test_the_weather_costs_are_captured_only_when_the_view_drew_the_drops_and_the_lit_particles(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                return {}

        class FixedSamples(Perf.Capture):
            drops = 65536
            lit_particles = 16384

            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                return (samples((0.5, 0.06), (0.75, 0.06), (0.625, 0.06)),
                        {"precipitationDrops": self.drops, "precipitationSplashes": 4096})

            def lit_samples(self, client: Any) -> tuple[list[perf.GpuSample], list[perf.GpuSample], dict[str, Any]]:
                return (samples((1.25, 0.06), (1.5, 0.06), (1.375, 0.06)),
                        samples((1.0, 0.06), (1.125, 0.06), (1.0, 0.06)), {"litParticles": self.lit_particles})

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.weather_storm(editor)
        capture.lit_particles_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.WEATHER_STORM_METRIC, 0.625), (Perf.WEATHER_LIT_METRIC, 0.375)])
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:3], ["script.write", "project.refreshAssets", "asset.create"])
        self.assertEqual(methods.count("terrain.edit"), len(Perf.storm_ground_strokes()))
        self.assertEqual(methods.count("scene.save"), 2)

        dry = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        dry.drops = 0
        dry.lit_particles = 0
        dry.weather_storm(FakeEditor())
        dry.lit_particles_cost(FakeEditor())
        self.assertIsNone(dry.finish_gpu_metrics())
        self.assertEqual(dry.metrics, [])
        self.assertEqual(len(dry.warnings), 2)
        self.assertIn("0 drops", dry.warnings[0])
        self.assertIn("no lit particle", dry.warnings[1])

    def test_the_lit_cost_alternates_its_two_sets_run_by_run_in_one_session(self) -> None:
        # The Layers8 fix's form (Docs/Decisions/0074-m54-terrain-for-islands.md): the Lit and Unlit sets alternate run
        # by run in one session, the play scene's four looks switched before each run.
        class AlternatingEditor:
            def __init__(self) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.lighting = ""

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "entity.update":
                    self.lighting = params["components"]["ParticleLook"]["Lighting"]
                if method != "stats.get":
                    return {}
                row = 1.0 if self.lighting == "Lit" else 0.75
                stats = game_stats({"Particles": row, "Bloom": 0.0625})
                stats["views"][0]["litParticles"] = 16384 if self.lighting == "Lit" else 0
                return stats

        editor = AlternatingEditor()
        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        lit, unlit, view = capture.lit_samples(editor)
        self.assertEqual(lit, samples(*([(1.0, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(unlit, samples(*([(0.75, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(view["litParticles"], 16384)
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:2], ["play.start", "play.step"])
        self.assertEqual(methods[-1], "play.stop")
        self.assertEqual(methods.count("play.start"), 1)
        updates = [params for method, params in editor.calls if method == "entity.update"]
        emitters = len(Perf.WEATHER_LIT_EMITTERS)
        self.assertEqual(len(updates), 2 * emitters * Perf.LOOK_SAMPLES)
        self.assertTrue(all(update["target"] == "play" for update in updates))
        self.assertEqual([update["entity"] for update in updates[:emitters]], list(Perf.WEATHER_LIT_EMITTERS))
        self.assertEqual([update["components"]["ParticleLook"]["Lighting"] for update in updates[::emitters]],
                         ["Lit", "Unlit"] * Perf.LOOK_SAMPLES)
        self.assertEqual(methods[2:-1],
                         (["entity.update"] * emitters + ["play.step", "stats.get"]) * (2 * Perf.LOOK_SAMPLES))

    def test_the_particle_world_step_is_captured_only_when_its_emitter_holds_its_4096_particles(self) -> None:
        class FakeEditor:
            def __init__(self, particles: int) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.particles = particles

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "script.eval":
                    return {"value": self.particles}
                if method == "play.step":
                    return {"ticks": params["ticks"]}
                return {}

        with tempfile.TemporaryDirectory() as directory:
            capture = Perf.Capture(Console(json_mode=True), engine_client, "none")
            editor = FakeEditor(Perf.WEATHER_WORLD_PARTICLES)
            capture.weather_world(editor, Path(directory))
            self.assertEqual(capture.warnings, [])
            self.assertEqual([metric.name for metric in capture.metrics], [Perf.WEATHER_WORLD_METRIC])
            self.assertEqual((Path(directory) / Perf.TERRAIN_HEIGHTMAP).stat().st_size,
                             Perf.TERRAIN_RESOLUTION ** 2 * 2)
            methods = [method for method, _ in editor.calls]
            self.assertEqual(methods[0], "terrain.importHeightmap")
            self.assertEqual(editor.calls[0][1]["path"], Perf.WEATHER_WORLD_HEIGHTFIELD)
            steps = [params for method, params in editor.calls if method == "play.step"]
            self.assertEqual(steps[0], {"ticks": Perf.WEATHER_WORLD_WARM_UP_TICKS, "render": "None"})
            self.assertTrue(all(step["render"] == "None" for step in steps))
            self.assertEqual(methods[-1], "play.stop")

            short = Perf.Capture(Console(json_mode=True), engine_client, "none")
            short.weather_world(FakeEditor(1000), Path(directory))
            self.assertEqual(short.metrics, [])
            self.assertEqual(len(short.warnings), 1)
            self.assertIn("1000 particles", short.warnings[0])

    def test_the_volumetric_part_measures_the_lighthouse_and_a_400m_island_against_its_budgets(self) -> None:
        # M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3J): volumetric/StormMedium/gpuCostMs reads the
        # VolumetricFog row and the fogged passes' rows of the storm's harbour at night under a lighthouse's turning
        # beam with a Medium VolumetricFog, less the same rows without it (budget 1.5 ms); volumetric/StormLow/gpuCostMs
        # the same at Low (budget 0.6 ms); terrain/Shadows400m/gpuMs the TerrainShadows row of a 400 m island under a
        # sun 10 degrees high (budget 0.5 ms). The volumetric part follows the weather part, and its three budgets
        # follow the weather part's.
        self.assertEqual(Perf.CAPTURE_PARTS[Perf.CAPTURE_PARTS.index("weather") + 1], "volumetric")
        self.assertEqual(perf.BUDGETS[Perf.VOLUMETRIC_MEDIUM_METRIC], 1.5)
        self.assertEqual(perf.BUDGETS[Perf.VOLUMETRIC_LOW_METRIC], 0.6)
        self.assertEqual(perf.BUDGETS[Perf.TERRAIN_SHADOWS_400M_METRIC], 0.5)
        budgets = list(perf.BUDGETS)
        world = budgets.index(Perf.WEATHER_WORLD_METRIC)
        self.assertEqual(budgets[world + 1:world + 4], [Perf.VOLUMETRIC_MEDIUM_METRIC, Perf.VOLUMETRIC_LOW_METRIC,
                                                        Perf.TERRAIN_SHADOWS_400M_METRIC])
        # M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3H): volumetric/StormHigh/gpuCostMs (High,
        # Skerries' quality) and volumetric/StormUltra/gpuCostMs, 1.5 ms each, after the entry before them (phase 13's
        # ledger: after M67's two, subScenes/UnloadFrames/cpuMs the last), and the part's five sets in order.
        self.assertEqual(perf.BUDGETS[Perf.VOLUMETRIC_HIGH_METRIC], 1.5)
        self.assertEqual(perf.BUDGETS[Perf.VOLUMETRIC_ULTRA_METRIC], 1.5)
        self.assertEqual(budgets[budgets.index(Perf.UNLOAD_FRAMES_METRIC) + 1], Perf.VOLUMETRIC_HIGH_METRIC)
        self.assertEqual(budgets[budgets.index(Perf.VOLUMETRIC_HIGH_METRIC) + 1], Perf.VOLUMETRIC_ULTRA_METRIC)
        self.assertEqual(Perf.VOLUMETRIC_QUALITIES, ("Medium", "Low", "High", "Ultra", None))
        rows = {name: 0.125 for name in Perf.VOLUMETRIC_PASSES}
        rows.update({"Bloom": 0.0625, "Tonemap": 1.0})
        view = Perf.game_view(game_stats(rows))
        self.assertEqual(Perf.gpu_sample(view, Perf.VOLUMETRIC_PASSES),
                         perf.GpuSample(0.125 * len(Perf.VOLUMETRIC_PASSES), 0.0625))
        self.assertIn("VolumetricFog", Perf.VOLUMETRIC_PASSES)
        self.assertIn("Precipitation", Perf.VOLUMETRIC_PASSES)

        # The lighthouse: the storm's harbour at night (a dim moon with four cascades, the rain at Rate 1, the dolly), a
        # tower whose shadowed spot turns, eight point lamps and Mist's Fog of density 0.01 with a Medium VolumetricFog.
        components = {op["params"]["name"]: op["params"]["components"] for op in Perf.lighthouse_ops()}
        mist = components[Perf.VOLUMETRIC_ENTITY.removeprefix("/")]
        self.assertEqual(mist["Fog"]["Density"], 0.01)
        self.assertEqual(mist["VolumetricFog"], {"Quality": "Medium"})
        self.assertNotIn("Sun", components)
        self.assertEqual(components["Moon"]["DirectionalLight"]["CascadeCount"], 4)
        self.assertTrue(components["Moon"]["DirectionalLight"]["CastShadows"])
        self.assertEqual(components["Storm"]["Weather"]["Rate"], 1)
        self.assertEqual(components["Ground"]["Terrain"]["Heightfield"], Perf.VOLUMETRIC_HEIGHTFIELD)
        self.assertEqual(components["Camera"]["Script"]["Scripts"], [{"Script": Perf.WEATHER_DOLLY}])
        beam = components["Beam"]
        self.assertTrue(beam["SpotLight"]["CastShadows"])
        self.assertEqual(beam["Script"]["Scripts"], [{"Script": Perf.VOLUMETRIC_BEAM_SCRIPT}])
        self.assertIn("0.5 * dt", Perf.VOLUMETRIC_BEAM_SOURCE)
        self.assertEqual(sum("PointLight" in entity for entity in components.values()), Perf.VOLUMETRIC_LAMPS)
        self.assertEqual(Perf.VOLUMETRIC_LAMPS, 8)
        self.assertTrue(components["Rendering"]["PostProcess"]["BloomEnabled"])
        # The storm's own scene keeps its sun: the lighthouse's ops are its own copy.
        self.assertIn("Sun", {op["params"]["name"] for op in Perf.storm_ops()})

        # The 400 m island: the terrain part's heightmap, a camera 2 m over its ground at the centre looking level, a
        # sun 10 degrees high behind it (toward -Z) with four cascades out to 200 m, casting.
        heights = Perf.terrain_heightmap()
        components = {op["params"]["name"]: op["params"]["components"] for op in Perf.shadows_400m_ops(heights)}
        terrain = components["Island"]["Terrain"]
        self.assertEqual(terrain["Size"], [400.0, 400.0])
        self.assertEqual(terrain["Heightfield"], Perf.TERRAIN_SHADOWS_400M_HEIGHTFIELD)
        self.assertTrue(terrain["CastShadows"])
        self.assertEqual(components["Island"]["Transform"]["Translation"], [-200.0, 0, -200.0])
        sun = components["Sun"]
        self.assertEqual(sun["Transform"]["EulerAngles"], [-10, 0, 0])
        self.assertEqual((sun["DirectionalLight"]["CascadeCount"], sun["DirectionalLight"]["ShadowDistance"]), (4, 200))
        ground = Perf.terrain_ground_height(heights, Perf.TERRAIN_SHADOWS_400M_HEIGHT_SCALE)
        side = Perf.TERRAIN_RESOLUTION
        centre = memoryview(heights).cast("H")[(side // 2) * side + side // 2]
        self.assertAlmostEqual(ground, centre / 65535.0 * 40.0)
        camera = components["Camera"]
        self.assertAlmostEqual(camera["Transform"]["Translation"][1], ground + 2.0)
        self.assertNotIn("EulerAngles", camera["Transform"])
        self.assertTrue(components["Rendering"]["PostProcess"]["BloomEnabled"])

    def test_the_joints_part_drives_a_clock_train_beside_the_mechanisms_against_its_budget(self) -> None:
        # M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3K): joints/Mechanisms/tickMs, the median tick of 600
        # lockstep ticks of FeatureTest's Mechanisms scene with a 20-gear clock train (VelocitySteps 30) driven at
        # 20 rad/s beside its machines (budget 1.0 ms). The part follows the volumetric part, and its budget the entry
        # before it (phase 14's ledger: M68's foliage/Landfall26kCorner/gpuMs).
        self.assertEqual(Perf.CAPTURE_PARTS[Perf.CAPTURE_PARTS.index("volumetric") + 1], "joints")
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.FOLIAGE_CORNER_METRIC) + 1], Perf.JOINTS_METRIC)
        self.assertEqual(perf.BUDGETS[Perf.JOINTS_METRIC], 1.0)
        self.assertEqual(Perf.JOINTS_SCENE, "Assets/Scenes/Mechanisms.scene")
        self.assertEqual(Perf.JOINTS_CHUNKS * Perf.SCENE_CHUNK_TICKS, 600)
        ops = Perf.joints_clock_ops()
        created = {op["params"]["name"]: op["params"] for op in ops if op["method"] == "entity.create"}
        gears = [name for name, params in created.items() if "HingeJoint" in params["components"]]
        meshes = [params["components"]["GearJoint"] for params in created.values()
                  if "GearJoint" in params["components"]]
        self.assertEqual(len(gears), Perf.JOINTS_CLOCK_GEARS)
        self.assertEqual(Perf.JOINTS_CLOCK_GEARS, 20)
        self.assertEqual(len(meshes), Perf.JOINTS_CLOCK_GEARS - 1)
        for mesh in meshes:
            self.assertEqual((mesh["Ratio"], mesh["VelocitySteps"]), (-1, Perf.JOINTS_CLOCK_STEPS))
        self.assertEqual(Perf.JOINTS_CLOCK_STEPS, 30)
        driver = created["Gear00"]["components"]["HingeJoint"]
        self.assertEqual(driver["Motor"], "Velocity")
        self.assertAlmostEqual(driver["MotorTargetVelocity"] * math.pi / 180.0, 20.0)
        # Each coupling names the gear before its own: a train, not a star.
        for index, mesh in enumerate(meshes, start=1):
            self.assertEqual((mesh["Hinge"], mesh["ConnectedHinge"]),
                             (f"/Clock/Gear{index:02}", f"/Clock/Gear{index - 1:02}"))
        # The funicular's drum and the mine cart are set going.
        updated = {op["params"]["entity"]: op["params"]["components"] for op in ops if op["method"] == "entity.update"}
        self.assertGreater(updated["/Funicular/Drum"]["HingeJoint"]["MotorTargetVelocity"], 0)
        self.assertEqual(updated["/Mine/Cart"]["PathJoint"]["Motor"], "Velocity")

    def test_the_ropes_part_sums_a_90_m_hoists_rope_zones_per_tick_against_its_budget(self) -> None:
        # M70 (Docs/Decisions/0094-m70-ropes.md decision 3L): ropes/Hoist90m/tickMs (budget 0.3 ms), the ropes' own
        # zones per tick of a 90 m rope from a hovering 2,250 kg body over a ledge to a 300 kg load in a gusting Wind,
        # captured only when the cable wraps the ledge on every measured tick; lockstep sessions of it and of the same
        # scene with the load on a DistanceJoint alternate as a printed cross-check, never the metric.
        # The part follows M69's joints part, and its budget the entry before it, M69's joints/Mechanisms/tickMs: both
        # last, as phase 14's ledger puts M70 last in its train (the landing).
        self.assertEqual(Perf.CAPTURE_PARTS[Perf.CAPTURE_PARTS.index("joints") + 1], "ropes")
        self.assertEqual(Perf.CAPTURE_PARTS[-1], "ropes")
        budgets = list(perf.BUDGETS)
        self.assertEqual(budgets[budgets.index(Perf.JOINTS_METRIC) + 1], Perf.ROPES_METRIC)
        self.assertEqual(budgets[-1], Perf.ROPES_METRIC)
        self.assertEqual(perf.BUDGETS[Perf.ROPES_METRIC], 0.3)
        self.assertEqual(Perf.ROPES_LENGTH / Perf.ROPES_SEGMENT, 180)
        self.assertGreater(Perf.ROPES_PAIRS, 1)
        roped = {op["params"]["name"]: op["params"]["components"] for op in Perf.ropes_ops(True)}
        jointed = {op["params"]["name"]: op["params"]["components"] for op in Perf.ropes_ops(False)}
        hoist = roped["Hoist"]
        self.assertEqual(hoist["RigidBody"]["Mass"], 2250)
        self.assertEqual(roped["Load"]["RigidBody"]["Mass"], 300)
        rope = hoist["Rope"]
        self.assertEqual((rope["ConnectedBody"], rope["Length"], rope["SegmentLength"]), ("/Load", 90, 0.5))
        self.assertNotIn("DistanceJoint", hoist)
        joint = jointed["Hoist"]["DistanceJoint"]
        self.assertEqual((joint["ConnectedBody"], joint["MaxDistance"]), ("/Load", 90))
        self.assertEqual((joint["Anchor"], joint["ConnectedAnchor"]), (rope["Anchor"], rope["ConnectedAnchor"]))
        self.assertNotIn("Rope", jointed["Hoist"])
        # The twins differ only in the hoist's rope or joint.
        self.assertEqual({name: value for name, value in roped.items() if name != "Hoist"},
                         {name: value for name, value in jointed.items() if name != "Hoist"})
        self.assertEqual({key: value for key, value in hoist.items() if key != "Rope"},
                         {key: value for key, value in jointed["Hoist"].items() if key != "DistanceJoint"})
        # A gusting wind, and the hover drifting from over the load to over the ledge (its edge at X 2, 40.5 m up), the
        # load hanging the rope's length below the hover's underside.
        self.assertGreater(roped["Gale"]["Wind"]["GustStrength"], 0)
        start = hoist["Transform"]["Translation"]
        self.assertGreater(start[0], 2)
        self.assertLess(Perf.ROPES_HOIST_AIM, 2)
        ledge = roped["Ledge"]["Transform"]
        self.assertAlmostEqual(ledge["Translation"][0] + ledge["Scale"][0] / 2, 2)
        load = roped["Load"]["Transform"]
        self.assertAlmostEqual((start[1] - 0.75) - (load["Translation"][1] + 0.3), 90)
        self.assertEqual(hoist["Script"]["Scripts"][0]["Script"], Perf.ROPES_HOVER)
        # The metric is the ropes' own work in a tick, from the profiler (M73's switching-tick form): each fixed step
        # that holds the world's rope step sums the rope zones inside it, on its own thread; a step without it counts
        # no tick.
        self.assertIn(Perf.ROPES_STEP_ZONE, Perf.ROPES_ZONES)
        self.assertIn("PhysicsWorld::PrepareRopes", Perf.ROPES_ZONES)
        self.assertIn("PhysicsSystem::WriteRopeStates", Perf.ROPES_ZONES)

        def zone(name: str, start: int, duration: int, thread: int = 1) -> dict:
            return {"ph": "X", "name": name, "ts": start, "dur": duration, "tid": thread}

        events = [zone(Perf.SUB_SCENES_STEP_ZONE, 0, 1000), zone("PhysicsSystem::ApplyRopeItem", 10, 20),
                  zone("PhysicsWorld::PrepareRopes", 40, 30), zone(Perf.ROPES_STEP_ZONE, 100, 400),
                  zone("PhysicsSystem::WriteRopeStates", 600, 50), zone("PhysicsSystem::CreateBodies", 700, 90),
                  zone(Perf.ROPES_STEP_ZONE, 200, 300, thread=2),
                  zone(Perf.SUB_SCENES_STEP_ZONE, 2000, 500), zone("PhysicsSystem::WriteRopeStates", 2100, 40)]
        self.assertEqual(Perf.rope_tick_sums(events), [0.5])
        # Every measured tick has the cable wrapping the ledge, from the hover's counts over them: one tick off it, no
        # tick, or counts that do not read refuse the metric.
        self.assertIn("Unwrapped", Perf.ROPES_HOVER_SOURCE)
        self.assertIn('contact.Entity.Name == "Ledge"', Perf.ROPES_HOVER_SOURCE)
        self.assertIn("hover.Unwrapped = 0", Perf.ROPES_WRAP_RESET_CODE)
        self.assertIsNone(Perf.rope_wrap_failure([240, 0]))
        self.assertIsNotNone(Perf.rope_wrap_failure([240, 1]))
        self.assertIsNotNone(Perf.rope_wrap_failure([0, 0]))
        self.assertIsNotNone(Perf.rope_wrap_failure(None))
        self.assertIsNotNone(Perf.rope_wrap_failure([240]))

    def test_the_volumetric_costs_alternate_five_sets_in_one_session_and_need_the_volume_and_the_rain(self) -> None:
        # The Layers8 fix's form: the Medium, Low, High, Ultra and baseline sets alternate run by run in one session,
        # Mist's VolumetricFog set Medium, Low, High and Ultra and removed in the play scene before each run (M66,
        # Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3H: High and Ultra added).
        class AlternatingEditor:
            def __init__(self) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []
                self.quality: str | None = None

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                if method == "entity.update":
                    volume = params.get("components", {}).get("VolumetricFog")
                    self.quality = volume["Quality"] if volume else None
                if method != "stats.get":
                    return {}
                rows = {"ForwardOpaque": 1.0, "Bloom": 0.0625}
                costs = {"Medium": 0.5, "Low": 0.25, "High": 0.75, "Ultra": 1.0}
                if self.quality is not None:
                    rows["VolumetricFog"] = costs[self.quality]
                stats = game_stats(rows)
                stats["views"][0]["volumetricFroxels"] = 552960 if self.quality == "Medium" else 0
                return stats

        editor = AlternatingEditor()
        capture = Perf.Capture(Console(json_mode=True), engine_client, "vulkan")
        sets, view = capture.volumetric_samples(editor)
        self.assertEqual(list(sets), list(Perf.VOLUMETRIC_QUALITIES))
        self.assertEqual(sets["Medium"], samples(*([(1.5, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(sets["Low"], samples(*([(1.25, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(sets["High"], samples(*([(1.75, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(sets["Ultra"], samples(*([(2.0, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(sets[None], samples(*([(1.0, 0.0625)] * Perf.LOOK_SAMPLES)))
        self.assertEqual(view["volumetricFroxels"], 552960)
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:2], ["play.start", "play.step"])
        self.assertEqual(methods[-1], "play.stop")
        self.assertEqual(methods.count("play.start"), 1)
        updates = [params for method, params in editor.calls if method == "entity.update"]
        self.assertTrue(all(update["target"] == "play" and update["entity"] == Perf.VOLUMETRIC_ENTITY
                            for update in updates))
        self.assertEqual([update.get("components", {}).get("VolumetricFog") for update in updates],
                         [{"Quality": "Medium"}, {"Quality": "Low"}, {"Quality": "High"}, {"Quality": "Ultra"},
                          None] * Perf.LOOK_SAMPLES)
        self.assertEqual([update.get("removeComponents") for update in updates[4::5]],
                         [["VolumetricFog"]] * Perf.LOOK_SAMPLES)
        self.assertEqual(methods[2:-1], ["entity.update", "play.step", "stats.get"] * (5 * Perf.LOOK_SAMPLES))

        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                return {}

        class FixedSamples(Perf.Capture):
            froxels = 552960
            drops = 65536

            def volumetric_samples(self, client: Any) -> tuple[dict[str | None, list[perf.GpuSample]], dict[str, Any]]:
                return ({"Medium": samples((2.0, 0.06), (2.25, 0.06), (2.125, 0.06)),
                         "Low": samples((1.5, 0.06), (1.625, 0.06), (1.5, 0.06)),
                         "High": samples((2.0, 0.06), (2.25, 0.06), (2.125, 0.06)),
                         "Ultra": samples((2.25, 0.06), (2.5, 0.06), (2.375, 0.06)),
                         None: samples((1.0, 0.06), (1.125, 0.06), (1.0, 0.06))},
                        {"volumetricFroxels": self.froxels, "precipitationDrops": self.drops})

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.volumetric_cost(editor)
        capture.finish_gpu_metrics()
        self.assertEqual(capture.warnings, [])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.VOLUMETRIC_MEDIUM_METRIC, 1.125), (Perf.VOLUMETRIC_LOW_METRIC, 0.5),
                          (Perf.VOLUMETRIC_HIGH_METRIC, 1.125), (Perf.VOLUMETRIC_ULTRA_METRIC, 1.375)])
        methods = [method for method, _ in editor.calls]
        self.assertEqual(methods[:4], ["script.write", "script.write", "project.refreshAssets", "asset.create"])
        self.assertEqual(methods.count("terrain.edit"), len(Perf.storm_ground_strokes()))
        self.assertEqual(methods.count("scene.save"), 1)

        dark = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        dark.froxels = 0
        dark.volumetric_cost(FakeEditor())
        self.assertIsNone(dark.finish_gpu_metrics())
        self.assertEqual(dark.metrics, [])
        self.assertEqual(len(dark.warnings), 1)
        self.assertIn("0 froxels", dark.warnings[0])

    def test_the_shadows400m_metric_is_captured_only_when_the_view_drew_the_islands_chunks(self) -> None:
        class FakeEditor:
            def __init__(self) -> None:
                self.calls: list[tuple[str, dict[str, Any]]] = []

            def call(self, method: str, params: dict[str, Any], timeout: float) -> dict[str, Any]:
                self.calls.append((method, params))
                return {}

        class FixedSamples(Perf.Capture):
            shadow_chunks = 2400

            def play_samples(self, client: Any, passes: tuple[str, ...],
                             required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
                self.passes = (passes, required)
                return (samples((0.25, 0.06), (0.5, 0.06), (0.375, 0.06)),
                        {"terrainChunks": 480, "terrainShadowChunks": self.shadow_chunks, "terrainShadowDraws": 60})

        with tempfile.TemporaryDirectory() as directory:
            capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            editor = FakeEditor()
            capture.terrain_shadows_400m(editor, Path(directory))
            capture.finish_gpu_metrics()
            self.assertEqual(capture.warnings, [])
            self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                             [(Perf.TERRAIN_SHADOWS_400M_METRIC, 0.375)])
            self.assertEqual(capture.passes, (Perf.TERRAIN_SHADOWS_400M_PASSES, Perf.TERRAIN_SHADOWS_400M_PASSES))
            methods = [method for method, _ in editor.calls]
            self.assertEqual(methods, ["terrain.importHeightmap", "scene.new", "edit.batch", "scene.save"])
            self.assertEqual(editor.calls[0][1]["path"], Perf.TERRAIN_SHADOWS_400M_HEIGHTFIELD)

            hidden = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
            hidden.shadow_chunks = 0
            hidden.terrain_shadows_400m(FakeEditor(), Path(directory))
            self.assertIsNone(hidden.finish_gpu_metrics())
            self.assertEqual(hidden.metrics, [])
            self.assertEqual(len(hidden.warnings), 1)
            self.assertIn("0 shadow chunks", hidden.warnings[0])

    def test_the_capture_reads_scene_names_gpu_passes_and_the_device_line(self) -> None:
        self.assertEqual(Perf.scene_name("Assets/Scenes/Golden/Bloom.scene"), "Golden/Bloom")
        self.assertEqual(Perf.scene_name("Assets/Scenes/Physics.scene"), "Physics")
        stats = {"views": [
            {"name": "scene", "gpuAvailable": True, "passes": [
                {"name": "Opaque", "gpuAvailable": True, "gpuMilliseconds": 9.0}]},
            {"name": "game", "gpuAvailable": True, "passes": [
                {"name": "Opaque", "gpuAvailable": True, "gpuMilliseconds": 1.5},
                {"name": "Bloom", "gpuAvailable": False, "gpuMilliseconds": 0.0},
                {"name": "Tonemap", "gpuAvailable": True, "gpuMilliseconds": 0.25}]},
        ]}
        self.assertEqual(Perf.Capture.gpu_pass_times(stats), {"Opaque": 1.5, "Tonemap": 0.25})  # the game view's
        del stats["views"][1]
        self.assertEqual(Perf.Capture.gpu_pass_times(stats), {"Opaque": 9.0})  # the scene view's without a game view
        self.assertEqual(Perf.Capture.gpu_pass_times({"views": []}), {})
        line = ("[21:00:00.000] [Engine] [info] Graphics device: 'NVIDIA GeForce RTX 5070 Ti Laptop GPU' (Discrete, "
                "Vulkan 1.4, class nvidia-62x, queue family 0); optional paths: none; validation off")
        match = Perf.DEVICE_LINE.search(line)
        self.assertIsNotNone(match)
        self.assertEqual((match.group("name"), match.group("class")),
                         ("NVIDIA GeForce RTX 5070 Ti Laptop GPU", "nvidia-62x"))


if __name__ == "__main__":
    unittest.main()
