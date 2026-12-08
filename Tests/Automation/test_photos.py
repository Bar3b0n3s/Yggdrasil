"""Photos and the camera lens through automation (Docs/Decisions/0081-m60-photo-mode.md decision 3L;
Docs/Architecture.md §4.10, §11.5, §13.5): a game-view viewport.screenshot differs with the camera lens's depth of
field on and off; in a rendering editor's play session, script.eval takes a photo at 320 x 180 that reads Saved and is
written below the project's Library/Photos as a PNG of that size; after play.stop and a new play.start the photo is
the folder's, and UiRawImage:SetPresentationImage shows it (ui.tree's rawImage.presentationImage, stats.get's
photos.shown, the game view); and an editor with --renderer none reads Unavailable with its reason.

The photo's write and the shown photo's load are jobs: the test steps the lockstep session until their state appears,
bounded by PHOTO_WAIT_SECONDS, so no passing outcome depends on how long they take.
"""

from __future__ import annotations

import time
import unittest
from pathlib import Path
from typing import Any, Callable

from harness import AutomationTestCase, engine_client
from test_environment import png_pixels

PHOTO_WAIT_SECONDS = 60.0
SHOT = {"view": "game", "width": 320, "height": 180}
RED = (255, 0, 0)


def scene_ops() -> list[dict[str, Any]]:
    """A lit floor with a near and a far box before the primary camera, whose CameraLens focuses on the near box at
    f/1.4, with no vignette."""
    return [
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 1, 6], "EulerAngles": [-5, 0, 0]},
            "Camera": {"Primary": True, "VerticalFov": 30},
            "CameraLens": {"DepthOfField": True, "FocusDistance": 3, "FStop": 1.4, "MaxBlur": 32}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-50, 30, 0]}, "DirectionalLight": {"Intensity": 2}}}},
        {"method": "entity.create", "params": {"name": "Floor", "components": {
            "Transform": {"Scale": [20, 1, 40]}, "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
        {"method": "entity.create", "params": {"name": "Near", "components": {
            "Transform": {"Translation": [-0.6, 0.5, 3]}, "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}},
        {"method": "entity.create", "params": {"name": "Far", "components": {
            "Transform": {"Translation": [1.5, 1.5, -20], "Scale": [3, 3, 3]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}},
    ]


def journal_ops() -> list[dict[str, Any]]:
    """The Screen canvas Journal, whose Page raw image covers the view and draws its red Color without an image."""
    return [
        {"method": "entity.create", "params": {"name": "Journal", "components": {"UiCanvas": {}}}},
        {"method": "entity.create", "params": {"name": "Page", "parent": "/Journal", "components": {
            "UiRect": {"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [0, 0]},
            "UiRawImage": {"Color": [1, 0, 0, 1]}}}},
    ]


def red_share(path: Path) -> float:
    """The share of the screenshot's pixels that are the Page's Color, red, within 8 levels."""
    width, height, pixels = png_pixels(path)
    red = sum(1 for offset in range(0, len(pixels), 4)
              if all(abs(pixels[offset + channel] - RED[channel]) <= 8 for channel in range(3)))
    return red / (width * height)


class PhotoTests(AutomationTestCase):
    """Photos in editor play; the rendering case needs a Vulkan device."""

    def eval_play(self, client: engine_client.EngineClient, code: str) -> Any:
        return client.call("script.eval", {"context": "play", "code": code})["value"]

    def step_until(self, client: engine_client.EngineClient, condition: Callable[[], bool], what: str) -> None:
        """Steps the lockstep session a tick at a time until `condition` holds, failing after PHOTO_WAIT_SECONDS."""
        deadline = time.monotonic() + PHOTO_WAIT_SECONDS
        while not condition():
            if time.monotonic() > deadline:
                self.fail(f"{what} did not end within {PHOTO_WAIT_SECONDS:.0f} s")
            client.call("play.step", {"ticks": 1})

    def page(self, client: engine_client.EngineClient) -> dict[str, Any]:
        """ui.tree's raw image of the Page."""
        elements = client.call("ui.tree", {"format": "Json"})["elements"]
        return next(element["rawImage"] for element in elements if element["name"] == "Page")

    def test_a_photo_is_saved_below_library_photos_and_shown_after_a_restart(self) -> None:
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        root = self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        client.call("edit.batch", {"label": "Photos", "ops": scene_ops()})

        # The lens's depth of field changes the game view: the far box and the floor behind the near box blur.
        _, _, focused = png_pixels(Path(client.call("viewport.screenshot", SHOT)["path"]))
        client.call("entity.update", {"entity": "/Camera", "components": {"CameraLens": {"DepthOfField": False}}})
        _, _, sharp = png_pixels(Path(client.call("viewport.screenshot", SHOT)["path"]))
        self.assertNotEqual(focused, sharp)
        client.call("edit.batch", {"label": "Journal", "ops": journal_ops()})
        client.call("scene.save")

        client.call("play.start", {"lockstep": True})
        self.assertEqual(self.eval_play(client, 'Photos.Take("Goat", { Width = 320, Height = 180 }) '
                                                'return Photos.GetStatus("Goat")'), "Pending")
        self.step_until(client, lambda: self.eval_play(client, 'return Photos.GetStatus("Goat")') != "Pending",
                        "the photo's write")
        self.assertEqual(self.eval_play(client, 'return Photos.GetStatus("Goat")'), "Saved")
        self.assertEqual(self.eval_play(client, "return Photos.List()"), ["Goat"])
        photos = client.call("stats.get")["photos"]
        self.assertEqual(photos["pending"], 0)
        self.assertGreater(photos["lastCaptureMilliseconds"], 0)
        written = root / "Library" / "Photos" / "Goat.png"
        width, height, _ = png_pixels(written)
        self.assertEqual((width, height), (320, 180))
        client.call("play.stop")

        # A new session finds the photo in the folder; the page draws its red Color until it shows the photo.
        client.call("play.start", {"lockstep": True})
        self.assertEqual(self.eval_play(client, 'return Photos.GetStatus("Goat")'), "Saved")
        self.assertEqual(self.page(client)["presentationImage"], "")
        self.assertGreater(red_share(Path(client.call("viewport.screenshot", SHOT)["path"])), 0.99)
        self.eval_play(client, 'Scene.FindByName("Page").UiRawImage:SetPresentationImage("Goat")')
        self.assertEqual(self.page(client)["presentationImage"], "Goat")
        self.step_until(client, lambda: client.call("stats.get")["photos"]["shown"] == 1, "the photo's load")
        self.assertGreater(client.call("stats.get")["photos"]["shownBytes"], 0)
        self.assertLess(red_share(Path(client.call("viewport.screenshot", SHOT)["path"])), 0.01)
        self.assertTrue(self.eval_play(client, 'return Photos.Delete("Goat")'))
        self.assertFalse(written.exists())
        client.call("play.stop")

    def test_an_editor_without_a_renderer_reads_unavailable(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("edit.batch", {"label": "Photos", "ops": scene_ops() + journal_ops()})
        client.call("scene.save")
        client.call("play.start", {"lockstep": True})
        self.eval_play(client, 'Photos.Take("Goat")')
        status = self.eval_play(client, 'local status, reason = Photos.GetStatus("Goat") return { status, reason }')
        self.assertEqual(status[0], "Unavailable")
        self.assertIn("renders nothing", status[1])
        self.assertEqual(self.eval_play(client, "return #Photos.List()"), 0)
        self.eval_play(client, 'Scene.FindByName("Page").UiRawImage:SetPresentationImage("Goat")')
        client.call("play.step", {"ticks": 2})
        self.assertEqual(self.page(client)["presentationImage"], "Goat")
        self.assertEqual(client.call("stats.get")["photos"],
                         {"pending": 0, "shown": 0, "shownBytes": 0, "lastCaptureMilliseconds": 0})
        client.call("play.stop")


if __name__ == "__main__":
    unittest.main()
