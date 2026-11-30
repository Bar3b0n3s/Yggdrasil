"""The perf capture's summaries and report (Docs/Architecture.md §15.1 T6; Docs/Decisions/0024-m15-contract.md decision
16, stream D): warning-only numbers, so these tests check the arithmetic and the format, never a timing. They need no
editor build; the capture itself runs in CI.py's hardening stage.
"""

from __future__ import annotations

import json
import math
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
        "scenes": [], "warnings": []}
    capture.update(changes)
    return capture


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
            path.write_text(json.dumps({**capture, "version": 2}), encoding="utf-8")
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
            def play_samples(self, client: Any, passes: tuple[str, ...]) -> tuple[list[float], dict[str, Any]]:
                fogged = "entity.update" not in client.calls
                return ([1.25, 1.5, 1.0] if fogged else [1.0, 1.0, 1.0]), {}

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.fog_cost(editor)
        self.assertEqual(capture.warnings, [])
        self.assertEqual(editor.calls, ["scene.open", "entity.update"])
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

            def play_samples(self, client: Any, passes: tuple[str, ...]) -> tuple[list[float], dict[str, Any]]:
                under = passes == Perf.WATER_UNDERWATER_PASSES
                return ([0.25, 0.125, 0.5] if under else [1.0, 0.75, 0.5]), self.views[1 if under else 0]

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.water_look_cost(editor)
        self.assertEqual(capture.warnings, [])
        self.assertEqual(editor.calls, ["scene.new", "edit.batch", "scene.save", "entity.update"])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.WATER_OCEAN_METRIC, 0.75), (Perf.WATER_UNDERWATER_METRIC, 0.25)])
        dropped = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        dropped.views = ({"waterSurfaces": 0}, {"waterSurfaces": 1, "underwater": False})
        dropped.water_look_cost(FakeEditor())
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

            def play_samples(self, client: Any, passes: tuple[str, ...]) -> tuple[list[float], dict[str, Any]]:
                return [1.5, 1.25, 1.0], {"planarReflections": self.drawn}

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        capture.mirror_cost(FakeEditor())
        self.assertEqual(capture.warnings, [])
        self.assertEqual([metric.name for metric in capture.metrics], [Perf.MIRROR_METRIC])
        self.assertEqual(capture.metrics[0].median, 1.25)
        dropped = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        dropped.drawn = 2
        dropped.mirror_cost(FakeEditor())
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
        self.assertAlmostEqual(tick["PhysicsSystem::RecordHierarchy"], 0.0)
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

            def running_zones(self, client: Any, name: str, category: str) -> tuple[list[float], int]:
                if name == Perf.MINIMAP_ROW:
                    return [0.375, 0.25, 0.5], 12
                return [2.0, 3.0, 2.5], 3

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.camera_target_cost(editor)
        self.assertEqual(capture.warnings, [])
        self.assertEqual([(metric.name, metric.median, metric.budget) for metric in capture.metrics],
                         [(Perf.MINIMAP_GPU_METRIC, 0.375, 0.5), (Perf.MINIMAP_CPU_METRIC, 0.25, None)])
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
            self.assertEqual(dropped.metrics, [])
            self.assertEqual(len(dropped.warnings), 1)
            self.assertIn(reason, dropped.warnings[0])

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
        self.assertIn("DirectionalLight", components["Sun"])
        self.assertIn("DirectionalLight", components["Moon"])
        volume = components["Volume"]["IrradianceVolume"]
        self.assertEqual((volume["ProbeCountX"], volume["ProbeCountY"], volume["ProbeCountZ"]), (8, 4, 8))
        self.assertNotIn("Environment", components["Rendering"])
        self.assertIn("Rotate", Perf.SKY_TURNER_SOURCE)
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

            def play_samples(self, client: Any, passes: tuple[str, ...]) -> tuple[list[float], dict[str, Any]]:
                if "ProbeRelight" in passes:
                    return [0.5, 0.375, 0.25], {"skyUpdates": 1, "relitIrradianceVolumes": self.relit}
                return [0.25, 0.125, 0.0625], {"skyUpdates": self.still_updates, "relitIrradianceVolumes": 0}

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor(True)
        capture.sky_cost(editor)
        self.assertEqual(capture.warnings, [])
        self.assertEqual(editor.calls, ["script.write", "scene.new", "edit.batch", "scene.save", "lighting.bake",
                                        "scene.save", "entity.update"])
        self.assertEqual([(metric.name, metric.median) for metric in capture.metrics],
                         [(Perf.SKY_STATIC_METRIC, 0.125), (Perf.SKY_TURNING_METRIC, 0.375)])
        unbaked = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        unbaked.sky_cost(FakeEditor(False))
        self.assertEqual(unbaked.metrics, [])
        self.assertEqual(len(unbaked.warnings), 1)
        self.assertIn("did not bake relightable", unbaked.warnings[0])
        moving = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        moving.still_updates = 1
        moving.relit = 0
        moving.sky_cost(FakeEditor(True))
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

            def play_samples(self, client: Any, passes: tuple[str, ...]) -> tuple[list[float], dict[str, Any]]:
                return [2.5, 2.0, 1.5], {"meshLodDraws": self.draws, "lodCrossFades": 12}

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.forest_cost(editor)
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
        self.assertEqual(finest.metrics, [])
        self.assertEqual(len(finest.warnings), 1)
        self.assertIn("no coarser level", finest.warnings[0])

    def test_the_foliage_part_fills_a_1km_island_with_three_layers_against_its_budgets(self) -> None:
        # M49 (Docs/Decisions/0068-m49-scatter.md decision 3K): Landfall26k is a 1 km terrain whose Foliage fills one
        # instance in every cell of each layer's grid (about S04's 20,000 grass, 2,000 trees and 4,000 rocks), under
        # a gale and a shadowed sun; its CPU budget 1 ms, its GPU budget (the DepthNormal, Shadows and ForwardOpaque
        # rows) 3 ms.
        self.assertEqual(Perf.CAPTURE_PARTS[-1], "foliage")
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

            def foliage_samples(self, client: Any) -> tuple[list[float], list[float], dict[str, Any]]:
                return [0.5, 0.75, 0.625], [2.0, 2.5, 1.5], {"foliageInstances": 25875,
                                                              "foliageInstancesVisible": self.drawn}

        capture = FixedSamples(Console(json_mode=True), engine_client, "vulkan")
        editor = FakeEditor()
        capture.foliage_cost(editor)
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
        self.assertEqual(hidden.metrics, [])
        self.assertEqual(len(hidden.warnings), 1)
        self.assertIn("foliage instances", hidden.warnings[0])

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
