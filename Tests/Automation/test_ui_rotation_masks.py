"""UI rotation and masks through automation (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3K;
Docs/Architecture.md §13.7): a canvas with a button turned a quarter turn and an Ellipse mask, made through edit.batch;
ui.tree reports the button's rotation and turned corners and the masked element's mask; in a lockstep play session an
input.inject click inside the turned button, below its unturned rectangle, presses it, and one at its unturned
rectangle's edge, outside the turn, does not; and, with a Vulkan device, a viewport.screenshot of the game view shows
the camera's clear colour inside the ellipse's box but outside the ellipse, where the masked element is not drawn.
"""

from __future__ import annotations

import unittest
from pathlib import Path
from typing import Any

from harness import AutomationTestCase, engine_client
from test_environment import png_pixels

CLICK_COUNTER = """local T = {}
function T:OnCreate() self.Clicks = 0 end
function T:OnUiClick(element) self.Clicks += 1 end
return Script.Define("ClickCounter", T)
"""
SHOT = {"view": "game", "width": 160, "height": 90}


def top_left(position: list[float], size: list[float], pivot: list[float]) -> dict[str, Any]:
    """A UiRect anchored at the canvas's top-left corner with its pivot point at `position`."""
    return {"AnchorMin": [0, 0], "AnchorMax": [0, 0], "Pivot": pivot, "Position": position, "Size": size}


def element(elements: list[dict[str, Any]], name: str) -> dict[str, Any]:
    """The ui.tree element named `name`."""
    return next(entry for entry in elements if entry["name"] == name)


def pixel(path: Path, x: int, y: int) -> tuple[int, int, int]:
    """The red, green and blue bytes of the screenshot's pixel (x, y)."""
    width, _, pixels = png_pixels(path)
    offset = 4 * (y * width + x)
    return pixels[offset], pixels[offset + 1], pixels[offset + 2]


class UiRotationMaskTests(AutomationTestCase):
    """A turned button and an Ellipse mask through edit.batch, ui.tree, input.inject and the game view."""

    def test_ui_tree_reports_the_turn_and_the_mask_and_a_click_lands_in_the_turned_rectangle(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("script.write", {"path": "Assets/Scripts/ClickCounter.luau", "source": CLICK_COUNTER})
        result = client.call("edit.batch", {"label": "Ui", "ops": [
            {"method": "entity.create", "params": {"name": "Hud", "components": {
                "UiCanvas": {}, "Script": {"Scripts": [{"Script": "Assets/Scripts/ClickCounter.luau"}]}}}},
            # Over [150, 250] x [130, 170], turned a quarter turn clockwise about its centre (200, 150): [180, 220] x
            # [100, 200] on screen.
            {"method": "entity.create", "params": {"name": "Dial", "parent": {"$ref": "0.entity.id"}, "components": {
                "UiRect": top_left([200, 150], [100, 40], [0.5, 0.5]), "UiImage": {}, "UiButton": {},
                "UiRotation": {"Angle": 90}}}},
            {"method": "entity.create", "params": {"name": "Round", "parent": {"$ref": "0.entity.id"}, "components": {
                "UiRect": top_left([400, 100], [100, 100], [0, 0]), "UiMask": {"Shape": "Ellipse"}}}},
            {"method": "entity.create", "params": {"name": "Dot", "parent": {"$ref": "2.entity.id"}, "components": {
                "UiRect": {"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [0, 0]}, "UiImage": {}}}},
        ]})
        round_id = result["results"][2]["entity"]["id"]

        elements = client.call("ui.tree", {"format": "Json", "width": 640, "height": 360})["elements"]
        dial = element(elements, "Dial")
        self.assertEqual(dial["rotation"], 90)
        self.assertEqual(dial["rect"], {"x": 150, "y": 130, "width": 100, "height": 40})
        self.assertEqual(dial["corners"], [[220, 100], [220, 200], [180, 200], [180, 100]])
        self.assertEqual(dial["mask"], "")
        self.assertEqual(element(elements, "Dot")["mask"], round_id)
        self.assertEqual(element(elements, "Round")["rotation"], 0)
        outline = client.call("ui.tree", {"width": 640, "height": 360})["text"]
        self.assertIn("UiRotation(90)", outline)
        self.assertIn("UiMask(Ellipse)", outline)

        client.call("play.start", {"lockstep": True})
        # Inside the turned rectangle, below the unturned one: a click.
        client.call("input.inject", {"events": [
            {"type": "mouseButton", "button": "Left", "state": "tap", "position": [200, 195]}]})
        client.call("play.step", {"ticks": 3, "render": "none"})
        clicks = client.call("script.eval", {"context": "play", "entity": "/Hud", "code": "return self.Clicks"})
        self.assertEqual(clicks["value"], 1)
        # Inside the unturned rectangle, outside the turned one: none.
        client.call("input.inject", {"events": [
            {"type": "mouseButton", "button": "Left", "state": "tap", "position": [245, 150]}]})
        client.call("play.step", {"ticks": 3, "render": "none"})
        clicks = client.call("script.eval", {"context": "play", "entity": "/Hud", "code": "return self.Clicks"})
        self.assertEqual(clicks["value"], 1)
        client.call("play.stop")

    def test_the_game_view_shows_what_is_behind_an_ellipse_mask_outside_the_ellipse(self) -> None:
        if not self.require_gpu():
            return
        client = self.connect(self.start_editor(["--headless-game-view"], renderer="vulkan"))
        self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        stretch = {"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [0, 0]}
        client.call("edit.batch", {"label": "Round", "ops": [
            {"method": "entity.create", "params": {"name": "Camera", "components": {
                "Camera": {"Primary": True, "Clear": "Color", "ClearColor": [0, 0, 0]}}}},
            {"method": "entity.create", "params": {"name": "Hud", "components": {"UiCanvas": {}}}},
            {"method": "entity.create", "params": {"name": "Round", "parent": "/Hud", "components": {
                "UiRect": stretch, "UiMask": {"Shape": "Ellipse"}}}},
            {"method": "entity.create", "params": {"name": "Fill", "parent": "/Hud/Round", "components": {
                "UiRect": stretch, "UiImage": {"Color": [1, 1, 1, 1]}}}},
        ]})
        shot = Path(client.call("viewport.screenshot", SHOT)["path"])
        # The ellipse fills the view: white at its centre, the clear colour in the box's corners outside it.
        self.assertEqual(pixel(shot, 80, 45), (255, 255, 255))
        for x, y in ((2, 2), (157, 2), (2, 87), (157, 87)):
            with self.subTest(x=x, y=y):
                self.assertEqual(pixel(shot, x, y), (0, 0, 0))
        # Without the mask the white fills the corners too.
        client.call("entity.update", {"entity": "/Hud/Round", "removeComponents": ["UiMask"]})
        unmasked = Path(client.call("viewport.screenshot", SHOT)["path"])
        self.assertEqual(pixel(unmasked, 2, 2), (255, 255, 255))
        client.call("scene.save")


if __name__ == "__main__":
    unittest.main()
