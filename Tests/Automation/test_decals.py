"""Decals and trails through automation (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3M; Skerries' S10):
a DecalSet's placements and a Trail's points through script.eval in play (DecalSet:Place, GetCount, Trail:GetPointCount;
the read-only edit evaluation refuses Place); stats.get's view summary counting the decals a view drew (decals), those
it dropped (droppedDecals), their material layers (decalMaterials) and the trail segments its Particles row drew
(trailSegments), for an edit scene's Decal and for a play session's placements and moving trail; and a decal's colour
in a viewport.screenshot of the game view."""

from __future__ import annotations

import time
import unittest
from collections.abc import Callable
from pathlib import Path
from typing import Any

from harness import AutomationTestCase, engine_client
from test_environment import png_pixels

# How long a rendering editor's game view may take to report what a stats case waits for.
FRAME_WAIT_SECONDS = 30.0
SHOT = {"view": "game", "width": 64, "height": 36}
MATERIAL = "Assets/Materials/Red.material"
MOVER = "Assets/Scripts/Mover.luau"
MOVER_SOURCE = """--!strict
-- Moves its entity along +X at 4 m/s in the fixed step, so its Trail records points.
local Mover = {}

function Mover.OnFixedUpdate(self: ScriptInstance, dt: number)
\tlocal transform = self.Entity.Transform
\tif transform then
\t\ttransform.Translation += vector.create(4 * dt, 0, 0)
\tend
end

return Script.Define("Mover", Mover)
"""


def game_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's game view summary."""
    return next(view for view in client.call("stats.get", {})["views"] if view["name"] == "game")


def centre_pixel(path: Path) -> tuple[int, int, int]:
    """The RGB of the screenshot's centre pixel."""
    width, height, pixels = png_pixels(path)
    offset = ((height // 2) * width + width // 2) * 4
    return pixels[offset], pixels[offset + 1], pixels[offset + 2]


def set_and_trail_ops() -> list[dict[str, Any]]:
    """A DecalSet of Capacity 2 and a Trail moved by MOVER. RecycleFade 0 keeps a full ring's oldest placement drawn
    (by default the oldest share of a full ring fades out by rank, the oldest at 0, so a recycled placement is
    invisible)."""
    return [
        {"method": "entity.create", "params": {"name": "Tracks", "components": {
            "DecalSet": {"Material": MATERIAL, "Capacity": 2, "Size": [1.5, 2, 1.5], "RecycleFade": 0}}}},
        {"method": "entity.create", "params": {"name": "Dust", "components": {
            "Transform": {"Translation": [-2, 0.5, 0]}, "Trail": {"Width": 0.3},
            "Script": {"Scripts": [{"Script": MOVER}]}}}},
    ]


class DecalTests(AutomationTestCase):
    def wait_for_game_view(self, client: engine_client.EngineClient, condition: Callable[[dict[str, Any]], bool],
                           what: str) -> dict[str, Any]:
        """The game view's stats once `condition` holds of a rendered frame, failing after FRAME_WAIT_SECONDS."""
        deadline = time.monotonic() + FRAME_WAIT_SECONDS
        while True:
            view = game_view(client)
            if view["available"] and condition(view):
                return view
            if time.monotonic() > deadline:
                self.fail(f"the game view did not report {what} within {FRAME_WAIT_SECONDS:.0f} s: {view}")

    def test_a_decal_set_places_and_a_trail_records_through_script_eval_in_play(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("asset.create", {"type": "Material", "path": MATERIAL, "values": {"BaseColor": [1, 0, 0, 1]}})
        client.call("script.write", {"path": MOVER, "source": MOVER_SOURCE})
        client.call("edit.batch", {"label": "Set and trail", "ops": set_and_trail_ops()})
        place = 'return Scene.FindByName("Tracks").DecalSet:Place(vector.create(0, 0, 0))'
        # The edit evaluation is read-only: placements are a play session's.
        with self.assertRaises(engine_client.EngineError):
            client.call("script.eval", {"context": "edit", "code": place})

        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 2})
        placed = client.call("script.eval", {"context": "play", "code": """
            local set = Scene.FindByName("Tracks").DecalSet
            local serials = { set:Place(vector.create(0, 0, 0)), set:Place(vector.create(1, 0, 0)),
                set:Place(vector.create(2, 0, 0), Quat.FromEuler(0, 45, 0), vector.create(1, 1, 1), 0.5) }
            return { serials = serials, count = set:GetCount() }"""})["value"]
        # Serials ascend from 1; the third placement recycled the first in the ring of two.
        self.assertEqual(placed, {"serials": [1, 2, 3], "count": 2})
        client.call("play.step", {"ticks": 32})
        points = client.call("script.eval", {"context": "play",
                                             "code": 'return Scene.FindByName("Dust").Trail:GetPointCount()'})["value"]
        self.assertGreater(points, 2)
        client.call("script.eval", {"context": "play", "code": 'Scene.FindByName("Tracks").DecalSet:Clear()'})
        self.assertEqual(client.call("script.eval", {"context": "play",
                                                     "code": 'return Scene.FindByName("Tracks").DecalSet:GetCount()'})
                         ["value"], 0)
        client.call("play.stop")

    def test_stats_count_a_views_decals_and_trail_segments_and_a_decal_colours_the_screenshot(self) -> None:
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        client.call("asset.create", {"type": "Material", "path": MATERIAL, "values": {"BaseColor": [1, 0, 0, 1]}})
        client.call("script.write", {"path": MOVER, "source": MOVER_SOURCE})
        client.call("edit.batch", {"label": "Decal", "ops": [
            {"method": "entity.create", "params": {"name": "Camera", "components": {
                "Transform": {"Translation": [0, 5, 5], "EulerAngles": [-45, 0, 0]},
                "Camera": {"Primary": True, "Clear": "Color", "ClearColor": [0, 0, 0]}}}},
            {"method": "entity.create", "params": {"name": "Sun", "components": {
                "Transform": {"EulerAngles": [-60, 20, 0]}, "DirectionalLight": {"Intensity": 3}}}},
            {"method": "entity.create", "params": {"name": "Floor", "components": {
                "Transform": {"Translation": [0, -0.1, 0], "Scale": [12, 0.2, 12]},
                "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}},
            {"method": "entity.create", "params": {"name": "Stamp", "components": {
                "Transform": {"Translation": [0, 0.5, 0]}, "Decal": {"Material": MATERIAL, "Size": [2, 2, 2]}}}},
        ]})
        # An edit scene's Decal: the game view draws it with its material's layer.
        drawn = self.wait_for_game_view(client, lambda view: view["decals"] == 1, "the Stamp decal")
        self.assertEqual(drawn["droppedDecals"], 0)
        self.assertEqual(drawn["decalMaterials"], 1)
        self.assertEqual(drawn["trailSegments"], 0)
        self.assertIn("Decals", [entry["name"] for entry in drawn["passes"]])
        stamped = centre_pixel(Path(client.call("viewport.screenshot", SHOT)["path"]))
        # Without the decal the same view shows the plain floor: the decal's red changed the pixel inside its box.
        client.call("entity.update", {"entity": "/Stamp", "removeComponents": ["Decal"]})
        self.wait_for_game_view(client, lambda view: view["decals"] == 0, "the view without the decal")
        plain = centre_pixel(Path(client.call("viewport.screenshot", SHOT)["path"]))
        self.assertNotEqual(stamped, plain)
        self.assertGreater(stamped[0] - stamped[1], plain[0] - plain[1] + 20, (stamped, plain))

        # A play session's placements and a moving trail.
        client.call("edit.batch", {"label": "Set and trail", "ops": set_and_trail_ops()})
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 2, "render": "Every"})
        client.call("script.eval", {"context": "play", "code": """
            local set = Scene.FindByName("Tracks").DecalSet
            set:Place(vector.create(-1, 0, 0))
            set:Place(vector.create(1, 0, 0))"""})
        client.call("play.step", {"ticks": 32, "render": "Every"})
        count = client.call("script.eval", {"context": "play",
                                            "code": 'return Scene.FindByName("Tracks").DecalSet:GetCount()'})["value"]
        self.assertEqual(count, 2)
        playing = self.wait_for_game_view(client, lambda view: view["decals"] == 2 and view["trailSegments"] > 0,
                                          "the placements and the trail's segments")
        self.assertEqual(playing["decalMaterials"], 1)
        client.call("play.stop")


if __name__ == "__main__":
    unittest.main()
