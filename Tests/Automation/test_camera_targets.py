"""Camera targets and raw images through automation (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md
decision 3P; Docs/Architecture.md §5.3, §8.3, §13.7): a target camera and a Screen canvas's raw image naming it, made
through edit.batch, give the game view (--headless-game-view) one texture view: stats.get reports textureViews 1, the
camera in textureViewCameras and a TextureView0 row; ui.tree reports the raw image's camera and UV rectangle; a
viewport.screenshot of the game view shows the camera's image where the raw image is, not its Color; and with the raw
image removed the view renders no texture view and records no row. A texture view rendered every fourth render
(Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 3) reports, in the frames that render it, the GPU time
of the last frame that rendered it in its TextureView0 row: lastGpuMilliseconds and lastGpuFrame.

The game view renders at the editor's frames, so the test waits, bounded by FRAME_WAIT_SECONDS, for a frame of the state
it expects; no passing outcome depends on how long that takes.
"""

from __future__ import annotations

import time
import unittest
from pathlib import Path
from typing import Any, Callable

from harness import AutomationTestCase, engine_client
from test_environment import png_pixels

FRAME_WAIT_SECONDS = 60.0
SHOT = {"view": "game", "width": 160, "height": 90}
MAGENTA = (255, 0, 255)


def game_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's entry of the view named "game"."""
    return next(view for view in client.call("stats.get")["views"] if view["name"] == "game")


def magenta_share(path: Path) -> float:
    """The share of the screenshot's pixels that are the raw image's Color, magenta, within 8 levels."""
    width, height, pixels = png_pixels(path)
    magenta = sum(1 for offset in range(0, len(pixels), 4)
                  if all(abs(pixels[offset + channel] - MAGENTA[channel]) <= 8 for channel in range(3)))
    return magenta / (width * height)


def scene_ops(interval: int = 1) -> list[dict[str, Any]]:
    """A lit floor and a box seen by the primary camera; MapCamera, a top-down orthographic camera with a 64 x 64
    CameraTarget rendered every `interval`-th render; and the Screen canvas Hud whose Map raw image, magenta where it
    has no image, covers the whole view and shows MapCamera."""
    return [
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 2, 6], "EulerAngles": [-15, 0, 0]}, "Camera": {"Primary": True}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-50, 30, 0]}, "DirectionalLight": {"Intensity": 2}}}},
        {"method": "entity.create", "params": {"name": "Floor", "components": {
            "Transform": {"Scale": [10, 1, 10]}, "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
        {"method": "entity.create", "params": {"name": "Box", "components": {
            "Transform": {"Translation": [0, 0.5, 0]}, "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}},
        {"method": "entity.create", "params": {"name": "MapCamera", "components": {
            "Transform": {"Translation": [0, 10, 0], "EulerAngles": [-90, 0, 0]},
            "Camera": {"Projection": "Orthographic", "OrthographicSize": 4},
            "CameraTarget": {"Width": 64, "Height": 64, "UpdateInterval": interval}}}},
        {"method": "entity.create", "params": {"name": "Hud", "components": {"UiCanvas": {}}}},
        {"method": "entity.create", "params": {"name": "Map", "parent": "/Hud", "components": {
            "UiRect": {"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [0, 0]},
            "UiRawImage": {"Camera": "/MapCamera", "Color": [1, 0, 1, 1]}}}},
    ]


class CameraTargetTests(AutomationTestCase):
    """A rendering editor with a game view; the test needs a Vulkan device."""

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

    def test_a_raw_image_shows_its_target_cameras_texture_view_in_the_game_view(self) -> None:
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        result = client.call("edit.batch", {"label": "Map", "ops": scene_ops()})
        camera = result["results"][4]["entity"]["id"]

        shown = self.wait_for_game_view(client, lambda view: view["textureViews"] == 1, "the map's texture view")
        self.assertEqual(shown["textureViewCameras"], [camera])
        self.assertEqual(shown["droppedTextureViews"], 0)
        self.assertIn("TextureView0", [entry["name"] for entry in shown["passes"]])
        elements = client.call("ui.tree", {"format": "Json"})["elements"]
        raw = next(element["rawImage"] for element in elements if element["name"] == "Map")
        self.assertEqual(raw, {"texture": "", "camera": camera, "uvRect": [0, 0, 1, 1], "presentationImage": ""})
        self.assertIsNone(next(element["rawImage"] for element in elements if element["name"] == "Hud"))

        # The game view's screenshot shows the map camera's image over the whole view, not the raw image's magenta.
        viewed = Path(client.call("viewport.screenshot", SHOT)["path"])
        self.assertLess(magenta_share(viewed), 0.01)
        # Without its CameraTarget the camera has no image: the raw image draws its Color.
        client.call("entity.update", {"entity": "/MapCamera", "removeComponents": ["CameraTarget"]})
        coloured = Path(client.call("viewport.screenshot", SHOT)["path"])
        self.assertGreater(magenta_share(coloured), 0.99)

        # With the raw image removed, the view renders no texture view and records no row.
        client.call("entity.update",
                    {"entity": "/MapCamera", "components": {"CameraTarget": {"Width": 64, "Height": 64}}})
        self.wait_for_game_view(client, lambda view: view["textureViews"] == 1, "the map's texture view again")
        client.call("entity.update", {"entity": "/Hud/Map", "removeComponents": ["UiRawImage"]})
        removed = self.wait_for_game_view(client, lambda view: view["textureViews"] == 0
                                          and "TextureView0" not in [entry["name"] for entry in view["passes"]],
                                          "no texture view")
        self.assertEqual(removed["textureViewCameras"], [])
        self.assertEqual(removed["skippedTextureViews"], 0)
        client.call("scene.save")

    def test_a_texture_view_at_an_interval_of_4_reports_the_gpu_time_of_the_last_frame_that_rendered_it(self) -> None:
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        client.call("edit.batch", {"label": "Map", "ops": scene_ops(interval=4)})

        def timed_row(view: dict[str, Any]) -> dict[str, Any] | None:
            """The TextureView0 row of a frame that rendered the map, once a completed GPU frame has timed it."""
            row = next((entry for entry in view["passes"] if entry["name"] == "TextureView0"), None)
            return row if row is not None and row["lastGpuFrame"] else None

        shown = self.wait_for_game_view(client, lambda view: timed_row(view) is not None,
                                        "a TextureView0 row with its last GPU sample")
        row = timed_row(shown)
        if row is None:
            self.fail(f"the game view lost its timed TextureView0 row: {shown}")
        self.assertEqual(shown["textureViews"], 1)
        self.assertTrue(row["lastGpuFrame"].isdigit(), row)
        self.assertGreater(row["lastGpuMilliseconds"], 0, row)
        # The sample comes from a frame that rendered the map, before this one; the row's own GPU time is the view's
        # delayed GPU frame's, and the same sample when that frame rendered the map too.
        self.assertLess(int(row["lastGpuFrame"]), int(shown["frame"]), row)
        if row["gpuAvailable"]:
            self.assertEqual(row["lastGpuFrame"], shown["gpuFrame"], row)
            self.assertEqual(row["lastGpuMilliseconds"], row["gpuMilliseconds"], row)
        else:
            self.assertEqual(row["gpuMilliseconds"], 0, row)
        # Every row with a GPU time of its own carries it as its last sample.
        if shown["gpuAvailable"]:
            for entry in shown["passes"]:
                if entry["gpuAvailable"]:
                    self.assertEqual(entry["lastGpuFrame"], shown["gpuFrame"], entry)
                    self.assertEqual(entry["lastGpuMilliseconds"], entry["gpuMilliseconds"], entry)
        client.call("scene.save")


if __name__ == "__main__":
    unittest.main()
