"""Weather and particle collisions through automation (Docs/Decisions/0082-m61-weather.md decision 3L;
Docs/Architecture.md §5.3, §8.3, §13.7): a Weather and a ParticleWorld created through edit.batch and read back through
entity.get, their schemas and ParticleLook's two lighting fields through component.schema, a second Weather refused as a
unique-per-scene component; in play, stats.get's particleCollisions counting an emitter's contacts with its
ParticleWorld's plane; and, with a rendering editor, the game view's precipitationDrops and precipitationSplashes, and a
game-view screenshot whose rows under a roof are the same bytes as the same view without rain while the rows beyond the
roof's edge are not.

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
# The game view's screenshot: the camera stands under the roof looking down and out past its edge.
SHOT = {"view": "game", "width": 160, "height": 90}
# The screenshot's rows that see only the floor under the roof (the bottom third), and those beyond its edge (the top
# third), with the camera of rain_under_a_roof's scene.
UNDER_ROOF_ROWS = range(60, 90)
BEYOND_ROOF_ROWS = range(0, 30)
WEATHER_FIELDS = ["Precipitation", "Rate", "Area", "FallSpeed", "DropLength", "DropWidth", "Color", "Splashes",
                  "SplashSize", "Wetness", "Seed"]
PARTICLE_WORLD_FIELDS = ["CollideTerrain", "CollideWater", "CollidePlane", "PlaneHeight", "Response", "Bounce",
                         "Friction", "SubEmitter", "SubEmitCount", "WindInfluence"]


def component_of(client: engine_client.EngineClient, path: str, name: str) -> dict[str, Any]:
    """The component `name` of the entity at `path`."""
    return client.call("entity.get", {"entity": path, "components": [name]})["entity"]["components"][name]


def game_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's entry of the view named "game"."""
    return next(view for view in client.call("stats.get")["views"] if view["name"] == "game")


def rows_of(path: Path, rows: range) -> bytes:
    """The RGBA8 bytes of `rows` of the screenshot at `path`."""
    width, _, pixels = png_pixels(path)
    stride = width * 4
    return pixels[rows.start * stride:rows.stop * stride]


class WeatherTests(AutomationTestCase):
    """entity.*, component.schema and stats.get over the Weather and ParticleWorld components."""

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

    def test_weather_and_particle_world_round_trip_through_edit_batch(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("edit.batch", {"label": "Storm", "ops": [
            {"method": "entity.create", "params": {"name": "Storm", "components": {"Weather": {
                "Precipitation": "Snow", "Rate": 0.25, "FallSpeed": 1, "Splashes": False, "Wetness": 0.5, "Seed": 9}}}},
            {"method": "entity.create", "params": {"name": "Spray", "components": {
                "ParticleEmitter": {"Rate": 30},
                "ParticleLook": {"Lighting": "Lit", "Anisotropy": 0.6},
                "ParticleWorld": {"CollidePlane": True, "PlaneHeight": -1, "Response": "Bounce", "Bounce": 0.5,
                                  "WindInfluence": 2}}}}]})
        weather = component_of(client, "/Storm", "Weather")
        self.assertEqual(set(weather), set(WEATHER_FIELDS), weather)
        self.assertEqual(weather["Precipitation"], "Snow")
        self.assertEqual((weather["Rate"], weather["FallSpeed"], weather["Wetness"], weather["Seed"]),
                         (0.25, 1, 0.5, 9))
        self.assertFalse(weather["Splashes"])
        # The fields the batch left out keep their defaults.
        self.assertEqual(weather["Area"], 25)
        self.assertEqual(weather["Color"], [1, 1, 1, 0.25])
        world = component_of(client, "/Spray", "ParticleWorld")
        self.assertEqual(set(world), set(PARTICLE_WORLD_FIELDS), world)
        self.assertEqual((world["CollidePlane"], world["PlaneHeight"], world["Response"]), (True, -1, "Bounce"))
        self.assertEqual((world["Bounce"], world["WindInfluence"]), (0.5, 2))
        self.assertTrue(world["CollideTerrain"])
        self.assertIsNone(world["SubEmitter"])
        look = component_of(client, "/Spray", "ParticleLook")
        self.assertEqual(look["Lighting"], "Lit")
        self.assertAlmostEqual(look["Anisotropy"], 0.6, places=6)

        client.call("entity.update",
                    {"entity": "/Storm", "components": {"Weather": {"Precipitation": "Rain", "Rate": 1}}})
        self.assertEqual(component_of(client, "/Storm", "Weather")["Precipitation"], "Rain")

        schema = client.call("component.schema", {"name": "Weather"})
        fields = {field["name"]: field for field in schema["fields"]}
        self.assertEqual(list(fields), WEATHER_FIELDS, schema)
        self.assertEqual(fields["Precipitation"]["enumValues"], ["None", "Rain", "Snow"])
        self.assertEqual(fields["Area"]["unit"], "m")
        self.assertEqual(fields["FallSpeed"]["unit"], "m/s")
        schema = client.call("component.schema", {"name": "ParticleWorld"})
        fields = {field["name"]: field for field in schema["fields"]}
        self.assertEqual(list(fields), PARTICLE_WORLD_FIELDS, schema)
        self.assertEqual(fields["Response"]["enumValues"], ["Kill", "Bounce"])
        self.assertEqual(fields["WindInfluence"]["unit"], "1/s")
        schema = client.call("component.schema", {"name": "ParticleLook"})
        fields = {field["name"]: field for field in schema["fields"]}
        self.assertEqual(fields["Lighting"]["enumValues"], ["Unlit", "Lit"])
        self.assertIn("Anisotropy", fields)

        # A second Weather and a value outside a field's range are refused; the scene keeps its one Weather.
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.create", {"name": "SecondStorm", "components": {"Weather": {}}})
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.update", {"entity": "/Storm", "components": {"Weather": {"Rate": 2}}})
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.update", {"entity": "/Spray", "components": {"ParticleWorld": {"SubEmitCount": 0}}})
        self.assertEqual(component_of(client, "/Storm", "Weather")["Rate"], 1)

    def test_play_counts_the_particle_collisions(self) -> None:
        # Decision 3J: stats.get's particleCollisions, the last Particles phase's contacts. A spray shot down at a plane
        # under it meets the plane on every step; without a session it is 0, and so it is again once play stops.
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Hose", "components": {
            "Transform": {"Translation": [0, 0.5, 0], "EulerAngles": [-90, 0, 0]},
            "ParticleEmitter": {"Rate": 200, "MaxParticles": 512, "Speed": [2, 3], "Lifetime": [2, 2], "ConeAngle": 10},
            "ParticleWorld": {"CollidePlane": True, "PlaneHeight": 0}}})
        self.assertEqual(client.call("stats.get", {"views": False})["particleCollisions"], 0)
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 30, "render": "none"})
        self.assertGreater(client.call("stats.get", {"views": False})["particleCollisions"], 0)
        client.call("play.stop")
        self.assertEqual(client.call("stats.get", {"views": False})["particleCollisions"], 0)

    def test_rain_draws_in_the_game_view_and_never_under_the_roof(self) -> None:
        # Decisions 3D and 3J: the game view of an edit scene draws its rain and splashes at time 0 and counts them; the
        # rows of a screenshot that see only the floor under a roof are the same bytes with the rain as without it (Rate
        # 0, no drops), while the rows beyond the roof's edge are not.
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        client.call("edit.batch", {"label": "Rain under a roof", "ops": [
            {"method": "entity.create", "params": {"name": "Camera", "components": {
                "Transform": {"Translation": [0, 2, 4], "EulerAngles": [-30, 0, 0]},
                "Camera": {"Primary": True, "VerticalFov": 60, "Clear": "Color", "ClearColor": [0.2, 0.22, 0.25]}}}},
            {"method": "entity.create", "params": {"name": "Post", "components": {
                "PostProcess": {"AntiAliasing": "None", "BloomEnabled": False, "SsaoEnabled": False}}}},
            {"method": "entity.create", "params": {"name": "Sun", "components": {
                "Transform": {"EulerAngles": [-60, 20, 0]}, "DirectionalLight": {"Intensity": 2}}}},
            {"method": "entity.create", "params": {"name": "Ground", "components": {
                "Transform": {"Scale": [60, 1, 60]}, "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
            {"method": "entity.create", "params": {"name": "Roof", "components": {
                "Transform": {"Translation": [0, 4, 2], "Scale": [12, 0.2, 12]},
                "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}},
            {"method": "entity.create", "params": {"name": "Storm", "components": {"Weather": {
                "Precipitation": "Rain", "Rate": 0, "Area": 10, "DropWidth": 0.03, "Color": [1, 1, 1, 0.6],
                "Seed": 4}}}}]})
        dry = self.wait_for_game_view(client, lambda view: view["precipitationDrops"] == 0, "a view without rain")
        self.assertEqual(dry["precipitationSplashes"], 0)
        dry_shot = Path(client.call("viewport.screenshot", SHOT)["path"])
        dry_under, dry_beyond = rows_of(dry_shot, UNDER_ROOF_ROWS), rows_of(dry_shot, BEYOND_ROOF_ROWS)

        client.call("entity.update", {"entity": "/Storm", "components": {"Weather": {"Rate": 0.5}}})
        wet = self.wait_for_game_view(client, lambda view: view["precipitationDrops"] > 0, "the rain's drops")
        self.assertEqual(wet["precipitationDrops"], 32768)
        self.assertGreater(wet["precipitationSplashes"], 0)
        self.assertIn("Precipitation", [entry["name"] for entry in wet["passes"]])
        self.assertIn("PrecipitationOcclusion", [entry["name"] for entry in wet["passes"]])
        wet_shot = Path(client.call("viewport.screenshot", SHOT)["path"])
        self.assertEqual(rows_of(wet_shot, UNDER_ROOF_ROWS), dry_under, "no drop draws under the roof")
        self.assertNotEqual(rows_of(wet_shot, BEYOND_ROOF_ROWS), dry_beyond, "the rain falls beyond the roof's edge")


if __name__ == "__main__":
    unittest.main()
