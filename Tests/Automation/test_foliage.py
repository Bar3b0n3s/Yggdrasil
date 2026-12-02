"""Foliage through automation (Docs/Decisions/0068-m49-scatter.md decisions 3A to 3D and 3J; Docs/Architecture.md
§6.14, §13.5): asset.create makes an empty .foliage, and foliage.edit, the foliage brush's and the inspector's one
action, fills, paints, places, erases, snaps and clears one layer of a Foliage on a Terrain, rewriting its instances
with one undoable step, on the scene it targets, never on the play scene; a Foliage's first edit makes and assigns its
instances beside its heightfield. The per-model draw distance is a glTF import setting, CullDistance, that
asset.setImportSettings sets. A rendering editor's Scene view draws the scatter, whose instances and cells, held and
drawn, stats.get reports (decision 3K).

The terrain is 32 x 32 metres at (10, 2, -6), scaled 2 along X and Z, so a local point (x, z) is the world point
(10 + 2x, ?, -6 + 2z); its first layer, a cube spaced 2 m, fills 16 x 16 grid cells.

The Scene view renders at the editor's frames, so the rendering test waits, bounded by FRAME_WAIT_SECONDS, for the frame
after a change to reach stats.get; no passing outcome depends on how long that takes."""

from __future__ import annotations

import json
import shutil
import struct
import time
import unittest
from pathlib import Path
from typing import Any, Callable

from harness import AutomationTestCase, engine_client

GLTF_FIXTURES = Path(__file__).resolve().parents[1] / "Data" / "Assets" / "Gltf"
GROUND = "Assets/Terrain/Ground.heightfield"
MAIN = "Assets/Scenes/Main.scene"
FRAME_WAIT_SECONDS = 30.0


def empty_foliage() -> bytes:
    """An empty .foliage source: the "EFOL" header with version 1, then no layer."""
    return b"EFOL" + struct.pack("<II", 1, 0)


def foliage_counts(source: bytes) -> list[int]:
    """The instance count of each layer of a .foliage source."""
    magic, version, layers = source[:4], *struct.unpack_from("<II", source, 4)
    assert magic == b"EFOL" and version == 1
    counts = []
    offset = 12
    for _ in range(layers):
        (count,) = struct.unpack_from("<I", source, offset)
        counts.append(count)
        offset += 4 + 24 * count
    assert offset == len(source)
    return counts


def foliage_of(client: engine_client.EngineClient, path: str = "/Meadow") -> dict[str, Any]:
    """The Foliage component of the entity at `path`."""
    return client.call("entity.get", {"entity": path, "components": ["Foliage"]})["entity"]["components"]["Foliage"]


def scene_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's entry of the view named "scene"."""
    return next(view for view in client.call("stats.get")["views"] if view["name"] == "scene")


class FoliageTests(AutomationTestCase):
    def open_meadow(self, renderer: str = "none") -> tuple[engine_client.EngineClient, Path]:
        """An editor (rendering with renderer "vulkan") whose scene holds /Meadow: a terrain over the flat heightfield
        Ground with a Foliage of two layers, a cube scatter and a layer without a mesh."""
        client, root = self.open_editor_with_scene(renderer=renderer)
        client.call("asset.create", {"type": "Heightfield", "path": GROUND})
        client.call("entity.create", {"name": "Meadow", "components": {
            "Transform": {"Translation": [10, 2, -6], "Scale": [2, 1, 2]},
            "Terrain": {"Heightfield": GROUND, "Size": [32, 32], "HeightScale": 8},
            "Foliage": {"Layers": [{"Mesh": "engine://Meshes/Cube", "Spacing": 2, "Seed": 5}, {}]}}})
        return client, root

    def test_asset_create_makes_an_empty_foliage_that_takes_no_values(self) -> None:
        # Decision 3A: asset.create {type: "Foliage"} writes an empty instance set; its instances come from
        # foliage.edit, so it takes no values. One undo removes it.
        client, root = self.open_editor_with_scene()
        created = client.call("asset.create", {"type": "Foliage", "path": "Assets/Terrain/Meadow.foliage"})
        self.assertEqual(created["asset"]["type"], "Foliage")
        source = root / "Assets" / "Terrain" / "Meadow.foliage"
        self.assertEqual(source.read_bytes(), empty_foliage())
        with self.assertRaises(engine_client.EngineError) as refused:
            client.call("asset.create", {"type": "Foliage", "path": "Assets/Terrain/Other.foliage",
                                         "values": {"Layers": []}})
        self.assert_engine_error(refused.exception, engine_client.INVALID_PARAMS, "InvalidArgument")
        self.assertEqual(refused.exception.data["location"]["pointer"], "/values")
        client.call("edit.undo")
        self.assertFalse(source.exists())

    def test_each_tool_rewrites_the_instances_and_one_undo_restores_them(self) -> None:
        # Decision 3C: the first edit makes Ground.<entity id>.foliage beside the heightfield and assigns it in the same
        # step; each tool then rewrites it, one step each, and undo restores the bytes before it.
        client, root = self.open_meadow()
        entity = client.call("entity.get", {"entity": "/Meadow"})["entity"]["id"]
        self.assertIsNone(foliage_of(client)["Instances"])
        filled = client.call("foliage.edit", {"entity": "/Meadow", "tool": "Fill", "layer": 0})
        path = f"Assets/Terrain/Ground.{entity}.foliage"
        self.assertEqual(filled["path"], path)
        self.assertTrue(filled["createdInstances"])
        self.assertEqual((filled["added"], filled["removed"], filled["instances"]), (256, 0, 256))
        self.assertIsNotNone(foliage_of(client)["Instances"])
        source = root / path
        self.assertEqual(foliage_counts(source.read_bytes()), [256])
        full = source.read_bytes()

        dab = [[26, 5, 10]]
        erased = client.call("foliage.edit",
                             {"entity": "/Meadow", "tool": "Erase", "layer": 0, "points": dab, "radius": 4})
        self.assertGreater(erased["removed"], 5)
        self.assertEqual(foliage_counts(source.read_bytes()), [256 - erased["removed"]])
        thinned = source.read_bytes()
        painted = client.call("foliage.edit",
                              {"entity": "/Meadow", "tool": "Paint", "layer": 0, "points": dab, "radius": 4})
        self.assertEqual(painted["added"], erased["removed"])
        self.assertEqual(source.read_bytes(), full)
        placed = client.call("foliage.edit",
                             {"entity": "/Meadow", "tool": "Place", "layer": 0, "points": [[12, 0, -4]]})
        self.assertEqual((placed["added"], placed["instances"]), (1, 257))
        snapped = client.call("foliage.edit", {"entity": "/Meadow", "tool": "Snap", "layer": 0})
        self.assertEqual(snapped["moved"], 0)
        cleared = client.call("foliage.edit", {"entity": "/Meadow", "tool": "Clear", "layer": 0})
        self.assertEqual((cleared["removed"], cleared["instances"]), (257, 0))
        self.assertEqual(source.read_bytes(), empty_foliage())

        # Undo walks back: the Clear, the Place, the Paint (to the thinned bytes), the Erase (to the full fill), then
        # the first Fill, which also removes the file and the assignment.
        for expected in (None, full, thinned, full):
            client.call("edit.undo")
            if expected is not None:
                self.assertEqual(source.read_bytes(), expected)
        self.assertEqual(foliage_counts(source.read_bytes()), [256])
        client.call("edit.undo")
        self.assertFalse(source.exists())
        self.assertIsNone(foliage_of(client)["Instances"])

    def test_foliage_edit_targets_its_scene_and_refuses_the_play_scene(self) -> None:
        # Decision 3C: foliage.edit takes the scene target, so it edits Main while another scene is active; it refuses a
        # layer without a mesh, points Fill does not take and a playing editor, writing nothing.
        client, root = self.open_meadow()
        client.call("scene.new", {"path": "Assets/Scenes/Other.scene", "keepOpen": True})
        filled = client.call("foliage.edit", {"scene": MAIN, "entity": "/Meadow", "tool": "Fill", "layer": 0})
        self.assertEqual(filled["instances"], 256)
        source = root / filled["path"]
        before = source.read_bytes()
        with self.assertRaises(engine_client.EngineError) as missing:
            client.call("foliage.edit", {"entity": "/Meadow", "tool": "Fill", "layer": 0})
        self.assert_engine_error(missing.exception, engine_client.NOT_FOUND, "NotFound")
        with self.assertRaises(engine_client.EngineError) as meshless:
            client.call("foliage.edit", {"scene": MAIN, "entity": "/Meadow", "tool": "Fill", "layer": 1})
        self.assert_engine_error(meshless.exception, engine_client.INVALID_PARAMS, "InvalidArgument")
        self.assertEqual(meshless.exception.data["location"]["pointer"], "/layer")
        with self.assertRaises(engine_client.EngineError) as pointed:
            client.call("foliage.edit", {"scene": MAIN, "entity": "/Meadow", "tool": "Clear", "layer": 0,
                                         "points": [[12, 0, -4]]})
        self.assertEqual(pointed.exception.data["location"]["pointer"], "/points")
        client.call("scene.activate", {"scene": MAIN})
        client.call("play.start", {"lockstep": True, "mode": "simulate"})
        with self.assertRaises(engine_client.EngineError) as playing:
            client.call("foliage.edit", {"entity": "/Meadow", "tool": "Clear", "layer": 0})
        self.assert_engine_error(playing.exception, engine_client.INVALID_STATE, "InvalidState")
        client.call("play.stop")
        self.assertEqual(source.read_bytes(), before)

    def test_the_gltf_cull_distance_setting_is_a_model_draw_distance(self) -> None:
        # Decision 3D: GltfImporter version 5's CullDistance, after Wind, 0 by default (only the camera's FarClip
        # culls), set through asset.setImportSettings, kept in the .meta with the importer's version (5 or later: a
        # later importer keeps the setting).
        client, root = self.open_editor_with_scene()
        downloads = self.directory / "Downloads"
        downloads.mkdir()
        shutil.copyfile(GLTF_FIXTURES / "LodSphere.gltf", downloads / "Pebble.gltf")
        client.call("asset.import", {"source": str(downloads / "Pebble.gltf"), "destDir": "Assets/Models"})
        settings = client.call("asset.getImportSettings", {"asset": "Assets/Models/Pebble.gltf"})["settings"]
        self.assertEqual(settings["CullDistance"], 0)
        client.call("asset.setImportSettings", {"asset": "Assets/Models/Pebble.gltf", "settings": {"CullDistance": 40}})
        settings = client.call("asset.getImportSettings", {"asset": "Assets/Models/Pebble.gltf"})["settings"]
        self.assertEqual(settings["CullDistance"], 40)
        meta = json.loads((root / "Assets" / "Models" / "Pebble.gltf.meta").read_text(encoding="utf-8"))
        self.assertGreaterEqual(meta["ImporterVersion"], 5)
        self.assertEqual(meta["Settings"]["CullDistance"], 40)
        with self.assertRaises(engine_client.EngineError) as refused:
            client.call("asset.setImportSettings",
                        {"asset": "Assets/Models/Pebble.gltf", "settings": {"CullDistance": -1}})
        self.assertEqual(refused.exception.data["errorCode"], "Validation")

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

    def test_stats_report_the_scatter_held_and_drawn(self) -> None:
        # Decision 3K: stats.get's view summary appends foliageInstances, foliageCells, foliageCellsVisible and
        # foliageInstancesVisible after underwater. The meadow's 256 cubes lie in one 32 m cell of the terrain's local
        # plane (the meshless layer makes none); they never count as the static set's items or cells.
        if not self.require_gpu():
            return
        client, _ = self.open_meadow(renderer="vulkan")
        client.call("foliage.edit", {"entity": "/Meadow", "tool": "Fill", "layer": 0})
        client.call("entity.create", {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-40, 20, 0]}, "DirectionalLight": {"Intensity": 2}}})

        client.call("viewport.camera", {"position": [42, 60, -60], "target": [42, 2, 26]})
        seen = self.wait_for_scene_view(
            client, lambda view: view["foliageInstances"] == 256 and view["foliageInstancesVisible"] > 0,
            "the meadow's instances drawn")
        self.assertEqual((seen["foliageCells"], seen["foliageCellsVisible"]), (1, 1))
        self.assertEqual(seen["foliageInstancesVisible"], 256)
        self.assertEqual((seen["staticItems"], seen["staticCells"]), (0, 0))
        self.assertGreaterEqual(seen["meshLodDraws"][0], 256)
        rows = [entry["name"] for entry in seen["passes"]]
        self.assertIn("DepthNormal", rows)
        self.assertIn("ForwardOpaque", rows)

        # Looking away, the cell is culled whole: the frame still holds its instances and draws none of them.
        client.call("viewport.camera", {"position": [42, 60, -60], "target": [42, 60, -120]})
        away = self.wait_for_scene_view(client, lambda view: view["foliageCellsVisible"] == 0,
                                        "the meadow's cell culled")
        self.assertEqual((away["foliageInstances"], away["foliageCells"]), (256, 1))
        self.assertEqual(away["foliageInstancesVisible"], 0)


if __name__ == "__main__":
    unittest.main()
