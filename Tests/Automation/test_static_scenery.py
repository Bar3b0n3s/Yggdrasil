"""Static scenery through automation (Docs/Decisions/0061-m43-static-scenery.md decision 3; Docs/Architecture.md
§5.2, §8.3, §13.7): a scenery root made Static through entity.update makes its subtree's meshes the static set. A
lockstep session's tick in which nothing moves recomputes no world matrix and visits no entity in this scene of no body
or script (stats.get's transformsUpdated and entitiesVisited), and its frame phase rebuilds no static cell
(staticCellRebuilds), as for the same scenery without Static; a write to a static entity of the play scene recomputes
its matrices and rebuilds its one cell at the next tick's frame phase. The script readout (Application.GetStats) counts
the static items in every mode; a rendering editor's Scene view reports them, its cells and its dynamic items
(staticItems, staticCells, staticCellsVisible, dynamicItems), and its pass rows show the static draws following the
keys: one ForwardOpaque draw and at most one DirectionalShadows draw a cascade (S16's shadow-draws check). The two
sessions agree on every position; their state hashes differ by the component. M67
(Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3B and 3E, K): the Scene view's five preparation
counters, none in a steady frame, and a scatter switched on prepared under the frame's budget, staticCellsPending
falling to 0.

The Scene view renders at the editor's frames, so the rendering test waits, bounded by FRAME_WAIT_SECONDS, for the frame
after a change to reach stats.get; no passing outcome depends on how long that takes.
"""

from __future__ import annotations

import time
import unittest
from typing import Any, Callable

from harness import AutomationTestCase, engine_client

FRAME_WAIT_SECONDS = 30.0
PAIRS = 12
SEED = 4300
# The rocks lie in four static cells of 32 m: x in {-6, -2} or {2, 6} and z in {-4} or {0, 4}.
CELLS = 4
MAX_SHADOW_CASCADES = 4  # Renderer/ShadowCascades.h
# M67: the frame's static preparation budget (Renderer/GpuResourceCache.h's MaxStaticItemsPreparedPerFrame), which the
# last cell a render takes while some of the budget is left may pass; and the scatter switched on: a cube every metre
# over 128 m, 16 cells of 32 x 32 instances.
MAX_STATIC_ITEMS_PREPARED_PER_FRAME = 2048
SCATTER_SIZE = 128
SCATTER_CELL_INSTANCES = 32 * 32
PREPARATION_COUNTERS = ("staticCellsPrepared", "staticItemsPrepared", "staticCellsPending", "staticRecordsWritten",
                        "deformEntriesCreated")


def pass_draws(view: dict[str, Any], name: str) -> int:
    """The draw calls of the pass row `name` of a stats.get view, 0 when the view did not record it."""
    return next((int(entry["drawCalls"]) for entry in view["passes"] if entry["name"] == name), 0)


def scenery_ops() -> list[dict[str, Any]]:
    """edit.batch ops of a camera, a shadowed sun and a scenery root over PAIRS built-in-mesh pairs (a rock and its mesh
    child each)."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 4, 14], "EulerAngles": [-15, 0, 0]}, "Camera": {"Primary": True}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-50, 30, 0]}, "DirectionalLight": {"Intensity": 2, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Island"}},
    ]
    for index in range(PAIRS):
        ops.append({"method": "entity.create", "params": {"name": f"Rock{index}", "parent": "/Island", "components": {
            "Transform": {"Translation": [-6 + (index % 4) * 4, 0, -4 + (index // 4) * 4]}}}})
        ops.append({"method": "entity.create", "params": {
            "name": "Shape", "parent": f"/Island/Rock{index}", "components": {
                "Transform": {"Translation": [0, 0.5, 0], "EulerAngles": [0, index * 20, 0]},
                "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}})
    return ops


# The session's world positions of the rocks' shapes and its readout's static items.
POSITIONS_CODE = (
    "local out = {}\n"
    f"for index = 0, {PAIRS - 1} do\n"
    "  local shape = Scene.FindByPath(string.format('/Island/Rock%d/Shape', index))\n"
    "  local p = shape.Transform.WorldPosition\n"
    "  table.insert(out, string.format('%.4f %.4f %.4f', p.x, p.y, p.z))\n"
    "end\n"
    "return { Positions = table.concat(out, ';'), StaticItems = Application.GetStats().StaticItems }")


def scene_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's entry of the view named "scene"."""
    return next(view for view in client.call("stats.get")["views"] if view["name"] == "scene")


class StaticSceneryTests(AutomationTestCase):
    """The counters in a headless editor without a renderer (render extraction runs for the game view at every frame the
    session extracts), and the Scene view's rows in a rendering one."""

    def run_session(self, client: engine_client.EngineClient) -> dict[str, Any]:
        """A lockstep session of the open scene: 30 ticks, the last extracted, then one more that is; stats.get, the
        positions and the readout after it, then a write to the first rock of the play scene and one more tick."""
        client.call("play.start", {"lockstep": True, "seed": SEED})
        try:
            client.call("play.step", {"ticks": 30, "render": "last"})
            client.call("play.step", {"ticks": 1, "render": "last"})
            steady = client.call("stats.get")
            read = client.call("script.eval", {"context": "play", "code": POSITIONS_CODE})["value"]
            state = client.call("play.state")
            client.call("entity.update", {"entity": "/Island/Rock0", "target": "play",
                                          "components": {"Transform": {"Translation": [-6, 1, -4]}}})
            client.call("play.step", {"ticks": 1, "render": "last"})
            moved = client.call("stats.get")
        finally:
            client.call("play.stop", {})
        return {"steady": steady, "moved": moved, "positions": read["Positions"], "staticItems": read["StaticItems"],
                "hash": state["stateHash"]}

    def test_a_static_root_makes_its_meshes_static_and_an_unchanged_tick_costs_nothing(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("edit.batch", {"label": "Scenery", "ops": scenery_ops()})
        dynamic = self.run_session(client)
        self.assertEqual(dynamic["staticItems"], 0)
        self.assertEqual(dynamic["steady"]["staticCellRebuilds"], 0)
        self.assertEqual(dynamic["moved"]["staticCellRebuilds"], 0)

        client.call("entity.update", {"entity": "/Island", "components": {"Static": {"Scope": "Subtree"}}})
        self.assertEqual(client.call("entity.get", {"entity": "/Island"})["entity"]["components"]["Static"]["Scope"],
                         "Subtree")
        static = self.run_session(client)
        self.assertEqual(static["staticItems"], PAIRS)
        # Nothing moves: no matrix, no visit, no cell rebuilt, with or without Static.
        for session in (dynamic, static):
            self.assertEqual(session["steady"]["transformsUpdated"], 0)
            self.assertEqual(session["steady"]["entitiesVisited"], 0)
        self.assertEqual(static["steady"]["staticCellRebuilds"], 0)
        # The rock and its shape moved: their two matrices, and the one cell that holds the shape rebuilt.
        self.assertEqual(static["moved"]["transformsUpdated"], 2)
        self.assertEqual(dynamic["moved"]["transformsUpdated"], 2)
        self.assertEqual(static["moved"]["staticCellRebuilds"], 1)
        self.assertEqual(static["positions"], dynamic["positions"])
        self.assertNotEqual(static["hash"], dynamic["hash"])  # the Static component is scene data

    def wait_for_scene_view(self, client: engine_client.EngineClient, condition: Callable[[dict[str, Any]], bool],
                            what: str) -> dict[str, Any]:
        """The Scene view's stats once `condition` holds, failing after FRAME_WAIT_SECONDS."""
        deadline = time.monotonic() + FRAME_WAIT_SECONDS
        while True:
            view = scene_view(client)
            if view["available"] and condition(view):
                return view
            if time.monotonic() > deadline:
                self.fail(f"the Scene view did not report {what} within {FRAME_WAIT_SECONDS:.0f} s: {view}")

    def test_the_scene_view_reports_the_static_set_it_draws(self) -> None:
        if not self.require_gpu():
            return
        client, _ = self.open_editor_with_scene(renderer="vulkan")
        client.call("edit.batch", {"label": "Scenery", "ops": scenery_ops()})
        client.call("viewport.camera", {"position": [0, 6, 18], "target": [0, 0, 0]})
        dynamic = self.wait_for_scene_view(client, lambda view: view["dynamicItems"] == PAIRS, "the dynamic items")
        self.assertEqual(dynamic["staticItems"], 0)
        self.assertEqual(dynamic["staticCells"], 0)

        client.call("entity.update", {"entity": "/Island", "components": {"Static": {}}})
        static = self.wait_for_scene_view(client, lambda view: view["staticItems"] == PAIRS, "the static items")
        self.assertEqual(static["dynamicItems"], 0)
        self.assertEqual(static["staticCells"], CELLS)
        self.assertEqual(static["staticCellsVisible"], CELLS)
        # S16's check, as the game reads it: the static view's draws follow its keys, not its items. The one key (the
        # built-in cube with its default material) draws once in ForwardOpaque, and its casters at most once a cascade
        # in DirectionalShadows, so the shadow draws are of ForwardOpaque's order and never more than the dynamic
        # layout's.
        self.assertEqual(pass_draws(static, "ForwardOpaque"), 1)
        self.assertLessEqual(pass_draws(static, "ForwardOpaque"), pass_draws(dynamic, "ForwardOpaque"))
        self.assertGreater(pass_draws(static, "DirectionalShadows"), 0)
        self.assertLessEqual(pass_draws(static, "DirectionalShadows"), MAX_SHADOW_CASCADES)
        self.assertLessEqual(pass_draws(static, "DirectionalShadows"), pass_draws(dynamic, "DirectionalShadows"))

        # Looking away, the view culls every cell whole.
        client.call("viewport.camera", {"position": [0, 6, 18], "target": [0, 6, 40]})
        away = self.wait_for_scene_view(client, lambda view: view["staticCellsVisible"] == 0, "every cell culled")
        self.assertEqual(away["staticCells"], CELLS)
        self.assertEqual(away["staticItems"], PAIRS)

    def test_the_scene_view_prepares_a_scatter_switched_on_under_the_frames_budget(self) -> None:
        # M67 (decisions 3B and 3E, K): a steady frame of the static scenery prepares, writes and creates nothing; a
        # scatter switched on (a Foliage filled at once, its cells new to the view) is prepared over renders, each
        # sampled render's staticItemsPrepared within the frame's budget and the one cell that may pass it, until no
        # cell waits (staticCellsPending 0) with every instance in the view's set. Which renders the samples catch is
        # the editor's pace; each holds the rule.
        if not self.require_gpu():
            return
        client, _ = self.open_editor_with_scene(renderer="vulkan")
        client.call("edit.batch", {"label": "Scenery", "ops": scenery_ops()})
        client.call("entity.update", {"entity": "/Island", "components": {"Static": {}}})
        client.call("viewport.camera", {"position": [0, 30, 90], "target": [0, 0, 0]})
        steady = self.wait_for_scene_view(
            client, lambda view: view["staticItems"] == PAIRS and all(view[key] == 0 for key in PREPARATION_COUNTERS),
            "a steady frame")
        self.assertEqual(steady["staticCells"], CELLS)

        client.call("asset.create", {"type": "Heightfield", "path": "Assets/Terrain/Field.heightfield"})
        client.call("entity.create", {"name": "Field", "components": {
            "Transform": {"Translation": [-SCATTER_SIZE / 2, 0, -SCATTER_SIZE / 2]},
            "Terrain": {"Heightfield": "Assets/Terrain/Field.heightfield", "Size": [SCATTER_SIZE, SCATTER_SIZE]},
            "Foliage": {"Layers": [{"Mesh": "engine://Meshes/Cube", "Spacing": 1, "MinScale": 0.2, "MaxScale": 0.2}]}}})
        filled = client.call("foliage.edit", {"entity": "/Field", "tool": "Fill", "layer": 0})
        instances = int(filled["instances"])
        self.assertGreater(instances, 2 * MAX_STATIC_ITEMS_PREPARED_PER_FRAME)
        deadline = time.monotonic() + FRAME_WAIT_SECONDS
        while True:
            view = scene_view(client)
            if view["available"]:
                self.assertLessEqual(view["staticItemsPrepared"],
                                     MAX_STATIC_ITEMS_PREPARED_PER_FRAME + SCATTER_CELL_INSTANCES, view)
                if view["foliageInstances"] == instances and view["staticCellsPending"] == 0:
                    break
            if time.monotonic() > deadline:
                self.fail(f"the Scene view did not prepare the scatter within {FRAME_WAIT_SECONDS:.0f} s: {view}")
        settled = self.wait_for_scene_view(client, lambda view: view["staticItemsPrepared"] == 0, "a steady frame")
        self.assertEqual(settled["staticCellsPending"], 0)
        self.assertEqual(settled["staticItems"], PAIRS)


if __name__ == "__main__":
    unittest.main()
