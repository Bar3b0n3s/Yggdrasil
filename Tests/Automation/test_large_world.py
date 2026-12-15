"""The editor and automation far from the world origin (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md
decisions 3K and 3P): an editor on a scene at the map's corner, 34.75 km out, its viewport camera stepped around an
object there and read back, picking and bounds, stats.get's renderOrigin and, with a GPU, two screenshots of the same
bytes."""
from __future__ import annotations

import math
import time
from pathlib import Path
from typing import Any

from harness import AutomationTestCase, engine_client

# The map's corner: 34.75 km from the world origin, on the render origin's 256 m grid (Renderer/RenderSnapshot.h's
# RenderOriginGrid). Every coordinate below lies on the 1/128 m grid, exact in float there.
CORNER = (24576.0, 0.0, 24576.0)
GRID = 256.0
CUBE = [CORNER[0] + 3.5, 1.25, CORNER[2] - 6.25]
CAMERA = [CORNER[0] + 3.5, 2.5, CORNER[2] - 1.25]
RENDER_WAIT_SECONDS = 60.0


def snapped(position: list[float]) -> list[float]:
    """SelectRenderOrigin's plain rounding: each coordinate to the nearest multiple of the grid, halves away from 0."""
    return [math.copysign(GRID * math.floor(abs(value) / GRID + 0.5), value) for value in position]


class LargeWorldTests(AutomationTestCase):
    """An editor 34.75 km out: precise camera poses, picking, bounds, the render origin and repeatable images."""

    def make_corner(self, client: engine_client.EngineClient) -> None:
        client.call("entity.create", {"name": "Cube", "components": {
            "Transform": {"Translation": CUBE}, "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}, "BoxCollider": {}}})
        client.call("entity.create", {"name": "Sun", "components": {
            "Transform": {"Rotation": [-0.3826834, 0.0, 0.0, 0.9238795]}, "DirectionalLight": {}}})
        client.call("viewport.camera", {"position": CAMERA, "target": CUBE})

    def test_editor_far_from_the_origin(self) -> None:
        client, _ = self.open_editor_with_scene()
        self.make_corner(client)
        # The camera stepped around the cube in 1/64 m steps a metre and a half out: each pose reads back as set.
        for step in range(8):
            offset = 1.5 + step / 64.0
            position = [CUBE[0] + offset, 2.5 + step / 128.0, CUBE[2] + offset]
            client.call("viewport.camera", {"position": position, "target": CUBE})
            camera = client.call("viewport.camera")
            self.assertEqual(camera["position"], position)
            self.assertEqual(camera["target"], CUBE)
        client.call("viewport.camera", {"position": CAMERA, "target": CUBE})
        # Picking through the view's centre meets the cube 34.75 km out, at its distance from the camera.
        pick = client.call("viewport.pick", {"view": "scene", "x": 320, "y": 180})
        self.assertEqual(pick["raycast"]["entity"]["name"], "Cube")
        self.assertLess(abs(pick["raycast"]["distance"] - (math.dist(CAMERA, CUBE) - 0.5)), 0.05)
        # The cube's bounds far out: its unit box about its translation.
        bounds = client.call("entity.bounds", {"entities": ["/Cube"]})["bounds"][0]
        for axis in range(3):
            self.assertAlmostEqual(bounds["min"][axis], CUBE[axis] - 0.5, delta=0.01)
            self.assertAlmostEqual(bounds["max"][axis], CUBE[axis] + 0.5, delta=0.01)
        # Without renders every view's render origin is the world's.
        for view in client.call("stats.get")["views"]:
            self.assertEqual(view["renderOrigin"], [0, 0, 0], view)

    def shoot(self, client: engine_client.EngineClient) -> bytes:
        result = client.call("viewport.screenshot", {"view": "scene", "width": 320, "height": 180})
        return Path(result["path"]).read_bytes()

    def test_rendered_editor_far_from_the_origin(self) -> None:
        if not self.require_gpu():
            return
        client, _ = self.open_editor_with_scene(name="LargeWorldProject", renderer="vulkan")
        self.make_corner(client)
        # The scene view renders at the camera's snapped origin, which stats.get names.
        deadline = time.monotonic() + RENDER_WAIT_SECONDS
        while True:
            scene: dict[str, Any] = next(view for view in client.call("stats.get")["views"] if view["name"] == "scene")
            if (scene["available"] and scene["renderOrigin"] != [0, 0, 0]) or time.monotonic() >= deadline:
                break
        self.assertEqual(scene["renderOrigin"], snapped(CAMERA), scene)
        # Two captures far out are byte-identical.
        self.assertEqual(self.shoot(client), self.shoot(client))
