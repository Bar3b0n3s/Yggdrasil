"""The volumetric fog through automation (Docs/Decisions/0086-m64-volumetric-light.md decision 3L; Docs/Architecture.md
§5.3, §8.3, §13.5, §13.7): a Fog and a VolumetricFog created through edit.batch and read back through entity.get,
the component's schema through component.schema, a second VolumetricFog and values outside a field's range refused,
project.validate's RENDER_VOLUMETRIC_FOG_EMPTY for a volume whose Fog holds no medium within its reach; and, with a
rendering editor, the game view's volumetricFroxels with a VolumetricFog row and 0 without the component, and a
game-view screenshot whose region inside a shadowed spot's cone is brighter than the region beside it. M66
(Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3J): the Quality "Ultra" (4-pixel froxels and 64 slices),
its froxels in the game view, and two screenshots of a view drawing it with the same pixels.

Every call here is a direct request and its answer; the GPU test waits only for the game view's next frame.
"""

from __future__ import annotations

import time
import unittest
from pathlib import Path
from typing import Any, Callable

from harness import AutomationTestCase, engine_client
from test_environment import png_pixels

FRAME_WAIT_SECONDS = 30.0
SHOT = {"view": "game", "width": 160, "height": 90}
VOLUMETRIC_FOG_FIELDS = ["Quality", "MaxDistance", "Scattering", "Anisotropy", "SunIntensity", "LightIntensity"]
# The screenshot's regions: the spot's cone crosses the view's middle rows from the left (columns 30 to 110 of rows 35
# to 50), and the rows above it (0 to 15) see only the dark fog beside it.
CONE_ROWS = range(35, 50)
CONE_COLUMNS = range(30, 110)
BESIDE_ROWS = range(0, 15)


def component_of(client: engine_client.EngineClient, path: str, name: str) -> dict[str, Any]:
    """The component `name` of the entity at `path`."""
    return client.call("entity.get", {"entity": path, "components": [name]})["entity"]["components"][name]


def game_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's entry of the view named "game"."""
    return next(view for view in client.call("stats.get")["views"] if view["name"] == "game")


def mean_luma(path: Path, rows: range, columns: range | None = None) -> float:
    """The mean of (r + g + b) / 3 over `rows` (and `columns`, every column when None) of the screenshot at `path`."""
    width, _, pixels = png_pixels(path)
    columns = columns if columns is not None else range(width)
    total = 0
    for row in rows:
        for column in columns:
            offset = (row * width + column) * 4
            total += pixels[offset] + pixels[offset + 1] + pixels[offset + 2]
    return total / (3 * len(rows) * len(columns))


class VolumetricFogTests(AutomationTestCase):
    """entity.*, component.schema, project.validate and stats.get over the VolumetricFog component."""

    def wait_for_game_view(self, client: engine_client.EngineClient, condition: Callable[[dict[str, Any]], bool],
                           what: str) -> dict[str, Any]:
        """The game view's stats once `condition` holds, failing after FRAME_WAIT_SECONDS."""
        deadline = time.monotonic() + FRAME_WAIT_SECONDS
        while True:
            view = game_view(client)
            if view["available"] and condition(view):
                return view
            if time.monotonic() > deadline:
                self.fail(f"the game view did not report {what} within {FRAME_WAIT_SECONDS:.0f} s: {view}")

    def test_volumetric_fog_round_trips_through_edit_batch(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("edit.batch", {"label": "Mist", "ops": [
            {"method": "entity.create", "params": {"name": "Mist", "components": {
                "Fog": {"Density": 0.05},
                "VolumetricFog": {"Quality": "High", "MaxDistance": 80, "Anisotropy": 0.6, "LightIntensity": 3}}}}]})
        volume = component_of(client, "/Mist", "VolumetricFog")
        self.assertEqual(set(volume), set(VOLUMETRIC_FOG_FIELDS), volume)
        self.assertEqual(volume["Quality"], "High")
        self.assertEqual((volume["MaxDistance"], volume["LightIntensity"]), (80, 3))
        self.assertAlmostEqual(volume["Anisotropy"], 0.6, places=6)
        # The fields the batch left out keep their defaults.
        self.assertEqual((volume["Scattering"], volume["SunIntensity"]), (1, 1))

        client.call("entity.update", {"entity": "/Mist", "components": {"VolumetricFog": {"Quality": "Low"}}})
        self.assertEqual(component_of(client, "/Mist", "VolumetricFog")["Quality"], "Low")

        schema = client.call("component.schema", {"name": "VolumetricFog"})
        fields = {field["name"]: field for field in schema["fields"]}
        self.assertEqual(list(fields), VOLUMETRIC_FOG_FIELDS, schema)
        self.assertEqual(fields["Quality"]["enumValues"], ["Low", "Medium", "High", "Ultra"])
        self.assertEqual(fields["MaxDistance"]["unit"], "m")
        client.call("entity.update", {"entity": "/Mist", "components": {"VolumetricFog": {"Quality": "Ultra"}}})
        self.assertEqual(component_of(client, "/Mist", "VolumetricFog")["Quality"], "Ultra")

        # A second VolumetricFog (which would need a second Fog, the Fog being unique per scene too), with or without a
        # Fog of its own, and a value outside a field's range are refused; the scene keeps its one.
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.create", {"name": "Second", "components": {"Fog": {}, "VolumetricFog": {}}})
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.create", {"name": "Bare", "components": {"VolumetricFog": {}}})
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.update", {"entity": "/Mist", "components": {"VolumetricFog": {"MaxDistance": 5}}})
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.update", {"entity": "/Mist", "components": {"VolumetricFog": {"Quality": "Extreme"}}})
        volume = component_of(client, "/Mist", "VolumetricFog")
        self.assertEqual((volume["MaxDistance"], volume["Quality"]), (80, "Ultra"))

    def test_validate_reports_an_empty_volume(self) -> None:
        # Decision 3H: RENDER_VOLUMETRIC_FOG_EMPTY for a VolumetricFog whose Fog holds no medium within its reach (no
        # density, or a StartDistance at or beyond its MaxDistance); a Fog with a medium in reach reports nothing.
        client, _ = self.open_editor_with_scene()
        mist = client.call("entity.create", {"name": "Mist", "components": {
            "Fog": {"Density": 0, "HeightDensity": 0}, "VolumetricFog": {}}})["entity"]["id"]
        report = client.call("project.validate", {"scope": "scene"})
        found = [item for item in report["diagnostics"] if item["code"] == "RENDER_VOLUMETRIC_FOG_EMPTY"]
        self.assertEqual([item["entity"] for item in found], [mist], report)
        self.assertEqual(found[0]["severity"], "Warning")
        self.assertFalse(found[0]["autoFixable"])

        client.call("entity.update",
                    {"entity": "/Mist", "components": {"Fog": {"Density": 0.05, "StartDistance": 200}}})
        report = client.call("project.validate", {"scope": "scene"})
        codes = [item["code"] for item in report["diagnostics"]]
        self.assertEqual(codes.count("RENDER_VOLUMETRIC_FOG_EMPTY"), 1, report)

        client.call("entity.update", {"entity": "/Mist", "components": {"Fog": {"StartDistance": 0}}})
        report = client.call("project.validate", {"scope": "scene"})
        codes = [item["code"] for item in report["diagnostics"]]
        self.assertNotIn("RENDER_VOLUMETRIC_FOG_EMPTY", codes, report)

    def test_the_game_view_lights_its_volume_and_the_spot_cone_shows(self) -> None:
        # Decisions 3C, 3E and 3J: the game view of an edit scene lights its volume and counts its froxels with a
        # VolumetricFog row; without the component it counts none and records no row. A shadowed spot shining across the
        # view from the left through a black fog that fogs the sky too (FogSkybox: the scene has no surface, so the
        # sky's far slice carries the cone) lights its cone: the screenshot's region inside it is brighter than the rows
        # above it, and brighter than the same region without the volume.
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        client.call("edit.batch", {"label": "A beam in the fog", "ops": [
            {"method": "entity.create", "params": {"name": "Camera", "components": {
                "Transform": {"Translation": [0, 2, 8]},
                "Camera": {"Primary": True, "VerticalFov": 60, "Clear": "Color", "ClearColor": [0.01, 0.01, 0.015]}}}},
            {"method": "entity.create", "params": {"name": "Post", "components": {
                "PostProcess": {"AntiAliasing": "None", "BloomEnabled": False, "SsaoEnabled": False}}}},
            {"method": "entity.create", "params": {"name": "Beam", "components": {
                "Transform": {"Translation": [-8, 2, 0], "EulerAngles": [0, -90, 0]},
                "SpotLight": {"Intensity": 200, "Range": 30, "InnerConeAngle": 8, "OuterConeAngle": 12,
                              "CastShadows": True}}}},
            {"method": "entity.create", "params": {"name": "Mist", "components": {
                "Fog": {"Color": [0, 0, 0], "Density": 0.06, "FogSkybox": True},
                "VolumetricFog": {"MaxDistance": 40, "Anisotropy": 0}}}}]})
        lit = self.wait_for_game_view(client, lambda view: view["volumetricFroxels"] > 0, "the volume's froxels")
        self.assertIn("VolumetricFog", [entry["name"] for entry in lit["passes"]])
        shot = Path(client.call("viewport.screenshot", SHOT)["path"])
        cone = mean_luma(shot, CONE_ROWS, CONE_COLUMNS)
        beside = mean_luma(shot, BESIDE_ROWS)
        self.assertGreater(cone, beside + 10, f"the cone {cone:.1f} against beside it {beside:.1f}")

        client.call("entity.update", {"entity": "/Mist", "removeComponents": ["VolumetricFog"]})
        dark = self.wait_for_game_view(client, lambda view: view["volumetricFroxels"] == 0, "no froxels")
        self.assertNotIn("VolumetricFog", [entry["name"] for entry in dark["passes"]])
        plain = Path(client.call("viewport.screenshot", SHOT)["path"])
        self.assertGreater(cone, mean_luma(plain, CONE_ROWS, CONE_COLUMNS) + 10, "the volume lights the cone")

    def test_the_game_view_draws_ultra_froxels_and_captures_them_alike(self) -> None:
        # M66 decisions 3A and 3J: at Ultra the game view's volume is 4-pixel froxels by 64 slices over its scene
        # (within the 1080p cap), and two screenshots of the view drawing it hold the same pixels.
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        client.call("edit.batch", {"label": "A beam in the fog at Ultra", "ops": [
            {"method": "entity.create", "params": {"name": "Camera", "components": {
                "Transform": {"Translation": [0, 2, 8]},
                "Camera": {"Primary": True, "VerticalFov": 60, "Clear": "Color", "ClearColor": [0.01, 0.01, 0.015]}}}},
            {"method": "entity.create", "params": {"name": "Post", "components": {
                "PostProcess": {"AntiAliasing": "None", "BloomEnabled": False, "SsaoEnabled": False}}}},
            {"method": "entity.create", "params": {"name": "Beam", "components": {
                "Transform": {"Translation": [-8, 2, 0], "EulerAngles": [0, -90, 0]},
                "SpotLight": {"Intensity": 200, "Range": 30, "InnerConeAngle": 4, "OuterConeAngle": 8}}}},
            {"method": "entity.create", "params": {"name": "Mist", "components": {
                "Fog": {"Color": [0, 0, 0], "Density": 0.06, "FogSkybox": True},
                "VolumetricFog": {"Quality": "Ultra", "MaxDistance": 40, "Anisotropy": 0}}}}]})

        def ultra_grid(view: dict[str, Any]) -> bool:
            columns = -(-view["width"] // 4)
            rows = -(-view["height"] // 4)
            return view["volumetricFroxels"] == columns * rows * 64

        view = self.wait_for_game_view(client, lambda view: view["volumetricFroxels"] > 0, "the volume's froxels")
        self.assertLessEqual(-(-view["width"] // 4) * -(-view["height"] // 4), 480 * 270, view)
        self.assertTrue(ultra_grid(view), view)
        first = png_pixels(Path(client.call("viewport.screenshot", SHOT)["path"]))
        second = png_pixels(Path(client.call("viewport.screenshot", SHOT)["path"]))
        self.assertEqual(first, second, "two screenshots of the view drawing an Ultra volume hold the same pixels")


if __name__ == "__main__":
    unittest.main()
