"""Navigation through automation (Docs/Decisions/0045-m30-navigation.md decisions 8 to 12; Roadmap M30, World Tree's
brief 1): navigation.bake, the editor's Bake Navigation action, builds the saved scene's navigation mesh from its static
colliders without a renderer, writes it beside the scene, assigns it in one undoable edit, and two bakes write
byte-identical files; project.validate reports a scene not baked and a bake made stale by a moved wall; a playing editor
and a scene without a Navigation component are refused; a play session's scripts query the baked mesh through the
Navigation namespace; and the navigation view (viewport.setOptions navMesh, viewport.screenshot annotate.navMesh) draws
the mesh's polygon edges. M51 (Docs/Decisions/0070-m51-tiled-navigation.md decisions 3D to 3G): navigation.bake reports
each agent type's tiles and links and the NavLinks it could not join, and Navigation.FindPath reports the links a path
crosses. W51.4 (decision 3C, at M51's merge over M50): a world's bake gathers its SubScene islands. M62
(Docs/Decisions/0083-m62-wildlife-crowds.md decision 3K): NavAgents and a NavObstacle made through edit.batch avoid
each other in a lockstep play, entity.get reads each agent's Velocity, project.validate reports NAV_AGENT_INVALID, and
the navigation view draws the agents and the obstacle. M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision
3L): navigation.bake reports each agent type's passage polygons and the NavPassages that marked nothing, which
project.validate reports as NAV_PASSAGE_EMPTY; in play, entity.update closes and opens a passage, which the next fixed
step's queries follow (Navigation.FindPath, IsReachable, IsPassageOpen); project.validate reports a NavAccess key no
passage holds as NAV_ACCESS_UNKNOWN_KEY; and the navigation view draws an open and a closed passage in their colours."""

from __future__ import annotations

import unittest
from pathlib import Path

from harness import AutomationTestCase, engine_client
from test_environment import png_pixels


def navigation_codes(client: engine_client.EngineClient) -> list[str]:
    """The NAV_ codes project.validate reports, in its order."""
    report = client.call("project.validate")
    return [diagnostic["code"] for diagnostic in report["diagnostics"] if diagnostic["code"].startswith("NAV_")]


def build_arena(client: engine_client.EngineClient) -> None:
    """A floor with a pillar, a not walkable channel and a Navigation component of two agent types."""
    client.call("entity.create", {"name": "Floor", "components": {
        "Transform": {"Translation": [0, -0.5, 0]}, "BoxCollider": {"HalfExtents": [10, 0.5, 10]}}})
    client.call("entity.create", {"name": "Pillar", "components": {
        "Transform": {"Translation": [-4, 1.5, 0]}, "BoxCollider": {"HalfExtents": [0.5, 1.5, 0.5]}}})
    client.call("entity.create", {"name": "Lava", "components": {
        "Transform": {"Translation": [-3, 0, -5]}, "NavModifier": {"HalfExtents": [7, 0.5, 1]}}})
    client.call("entity.create", {"name": "Navigation", "components": {"Navigation": {"AgentTypes": [
        {"Name": "Small", "Radius": 0.4, "Height": 1.8, "MaxSlope": 45, "MaxStep": 0.4},
        {"Name": "Large", "Radius": 1.0, "Height": 2.0, "MaxSlope": 45, "MaxStep": 0.4}]}}})
    client.call("scene.save")


def baked_mesh(client: engine_client.EngineClient) -> str | None:
    """The NavMesh field of the scene's Navigation component."""
    entity = client.call("entity.get", {"entity": "/Navigation", "components": ["Navigation"]})["entity"]
    return entity["components"]["Navigation"]["NavMesh"]


class NavigationBakeTests(AutomationTestCase):
    def test_two_bakes_write_byte_identical_meshes_and_a_moved_wall_is_stale(self) -> None:
        # Decision 8: the bake writes Assets/Navigation/<the scene's path below Assets/ without .scene>.navmesh,
        # imports it and sets the Navigation component's NavMesh in one undo step; a second bake of the unchanged scene
        # changes no file and no component, so it records no step. Decision 9: project.validate reports
        # NAV_MESH_NOT_BAKED before the bake and NAV_MESH_STALE once a wall moves. The editor has no renderer: the bake
        # is CPU only.
        client, root = self.open_editor_with_scene()
        build_arena(client)
        self.assertEqual(navigation_codes(client), ["NAV_MESH_NOT_BAKED"])

        first = client.call("navigation.bake")
        self.assertEqual(first["path"], "Assets/Navigation/Scenes/Main.navmesh")
        self.assertTrue(first["changed"])
        self.assertEqual(first["asset"]["type"], "NavMesh")
        self.assertEqual([agent["name"] for agent in first["agents"]], ["Small", "Large"])
        self.assertTrue(all(agent["polygons"] > 0 for agent in first["agents"]))
        self.assertEqual(baked_mesh(client), first["asset"]["id"])
        bytes_after_first = (root / first["path"]).read_bytes()
        self.assertEqual(bytes_after_first[:4], b"ENAV")
        self.assertEqual(navigation_codes(client), [])

        second = client.call("navigation.bake")
        self.assertFalse(second["changed"])
        self.assertEqual(second["inputHash"], first["inputHash"])
        self.assertEqual((root / first["path"]).read_bytes(), bytes_after_first)

        # Moving a wall makes the bake stale, naming the scene.
        client.call("entity.update", {"entity": "/Pillar", "components": {"Transform": {"Translation": [-2, 1.5, 0]}}})
        report = client.call("project.validate")
        stale = [diagnostic for diagnostic in report["diagnostics"] if diagnostic["code"] == "NAV_MESH_STALE"]
        self.assertEqual(len(stale), 1, report["diagnostics"])
        self.assertIn("Main.scene", str(stale[0]))

        # Undo takes back the move, so the bake reads as current again; one more undo takes back the first bake's
        # assignment (the second bake recorded nothing).
        client.call("edit.undo")
        self.assertEqual(navigation_codes(client), [])
        client.call("edit.undo")
        self.assertIsNone(baked_mesh(client))

    def test_a_playing_editor_and_a_scene_without_navigation_cannot_bake(self) -> None:
        # Decision 8: the mesh is baked from the edit scene, so a playing editor is refused and nothing is written; a
        # scene without a Navigation component is NotFound, naming the component.
        client, root = self.open_editor_with_scene()
        with self.assertRaises(engine_client.EngineError) as missing:
            client.call("navigation.bake")
        self.assert_engine_error(missing.exception, engine_client.NOT_FOUND, "NotFound")
        build_arena(client)
        client.call("play.start", {"lockstep": True})
        with self.assertRaises(engine_client.EngineError) as playing:
            client.call("navigation.bake")
        self.assert_engine_error(playing.exception, engine_client.INVALID_STATE, "InvalidState")
        client.call("play.stop")
        self.assertFalse((root / "Assets" / "Navigation").exists())
        self.assertIsNone(baked_mesh(client))


class NavigationQueryTests(AutomationTestCase):
    def test_scripts_query_the_baked_mesh_in_play(self) -> None:
        # Decisions 10 and 11: the play session builds the scene's navigation from its baked mesh; a path from one side
        # of the not walkable channel to the other goes around its end and reaches its goal; the large agent type keeps
        # its larger clearance from the pillar; a raycast into the pillar stops short of it.
        client, _ = self.open_editor_with_scene()
        build_arena(client)
        client.call("navigation.bake")
        client.call("scene.save")
        client.call("play.start", {"lockstep": True})

        def evaluate(code: str) -> object:
            return client.call("script.eval", {"context": "play", "code": code})["value"]

        complete, corners = evaluate(
            "local path, complete = Navigation.FindPath(vector.create(-6, 0, -8), vector.create(-6, 0, -2)) "
            "return {complete, path}")
        self.assertTrue(complete)
        self.assertGreater(max(corner[0] for corner in corners), 4.0, corners)
        for agent, clearance in (("Small", 0.4), ("Large", 1.0)):
            point = evaluate(f"return Navigation.ClosestPoint(vector.create(-4, 0, 0), 3, '{agent}')")
            outside = max(abs(point[0] + 4.0) - 0.5, abs(point[2]) - 0.5)
            self.assertGreater(outside, clearance - 0.25, (agent, point))
        hit = evaluate("local hit = Navigation.Raycast(vector.create(-8, 0, 0), vector.create(-1, 0, 0)) "
                       "return {hit.Clear, hit.Point}")
        self.assertFalse(hit[0])
        self.assertLess(hit[1][0], -4.5)
        client.call("play.stop")


def build_terraces(client: engine_client.EngineClient) -> None:
    """Two terraces 2 m apart in height whose ledge is the tile border x = 64 m (0.25 m cells), a bidirectional Leap for
    every agent type across it, and a link whose end hangs 5 m above the upper terrace."""
    for name, center, height in (("Low", [32, -1, 7], 2), ("High", [96, 0, 7], 4)):
        client.call("entity.create", {"name": name, "components": {
            "Transform": {"Translation": center}, "BoxCollider": {"HalfExtents": [32, height / 2, 5]}}})
    client.call("entity.create", {"name": "Leap", "components": {
        "Transform": {"Translation": [62, 0, 7]}, "NavLink": {"End": [4, 2, 0], "Kind": "Leap"}}})
    client.call("entity.create", {"name": "Floating", "components": {
        "Transform": {"Translation": [62, 0, 5]}, "NavLink": {"End": [4, 7, 0]}}})
    client.call("entity.create", {"name": "Navigation", "components": {"Navigation": {"AgentTypes": [
        {"Name": "Goat", "Radius": 0.35, "Height": 1.2, "MaxSlope": 42, "MaxStep": 0.4},
        {"Name": "Crab", "Radius": 0.2, "Height": 0.4, "MaxSlope": 30, "MaxStep": 0.2}],
        "CellSize": 0.25, "CellHeight": 0.1}}})
    client.call("scene.save")


def build_hall(client: engine_client.EngineClient) -> None:
    """A hall of two rooms joined by a doorway at x = 0 with its passage, an attic's passage above the floor and a
    Navigation component of one agent type."""
    client.call("entity.create", {"name": "Floor", "components": {
        "Transform": {"Translation": [0, -0.5, 0]}, "BoxCollider": {"HalfExtents": [12, 0.5, 6]}}})
    for name, z, half in (("WallNorth", -3.5, 2.5), ("WallSouth", 3.5, 2.5)):
        client.call("entity.create", {"name": name, "components": {
            "Transform": {"Translation": [0, 1.5, z]}, "BoxCollider": {"HalfExtents": [0.15, 1.5, half]}}})
    client.call("entity.create", {"name": "Door", "components": {
        "Transform": {}, "NavPassage": {"HalfExtents": [0.6, 1.25, 1.0], "Key": "Inn"}}})
    client.call("entity.create", {"name": "Attic", "components": {
        "Transform": {"Translation": [6, 4, 0]}, "NavPassage": {"HalfExtents": [1.0, 0.5, 1.0]}}})
    client.call("entity.create", {"name": "Navigation", "components": {"Navigation": {"AgentTypes": [
        {"Name": "Small", "Radius": 0.4, "Height": 1.8, "MaxSlope": 45, "MaxStep": 0.4}]}}})
    client.call("scene.save")


class NavigationPassageTests(AutomationTestCase):
    def test_the_bake_counts_each_agent_types_passage_polygons_and_names_the_passages_that_marked_nothing(self) -> None:
        # M73 decision 3C: the doorway's passage marks the polygons of its box, which each agent type's summary counts;
        # the attic's, above the floor, marks nothing, so the bake names it and project.validate reports it (3H).
        client, root = self.open_editor_with_scene()
        build_hall(client)
        baked = client.call("navigation.bake")
        self.assertEqual(len(baked["agents"]), 1)
        self.assertGreater(baked["agents"][0]["passages"], 0)
        self.assertLess(baked["agents"][0]["passages"], baked["agents"][0]["polygons"])
        self.assertEqual([passage["name"] for passage in baked["emptyPassages"]], ["Attic"])
        self.assertEqual((root / baked["path"]).read_bytes()[4], 3, "the bake writes format 3")
        report = client.call("project.validate")
        empty = [diagnostic for diagnostic in report["diagnostics"] if diagnostic["code"] == "NAV_PASSAGE_EMPTY"]
        self.assertEqual(len(empty), 1, report["diagnostics"])
        self.assertEqual(empty[0]["component"], "NavPassage")
        self.assertEqual(empty[0]["field"], "HalfExtents")
        self.assertIn("/Attic", empty[0]["message"])

    def test_a_passage_closed_in_play_walls_the_next_steps_queries_and_its_key_or_opening_lets_them_pass(self) -> None:
        # M73 decisions 3D to 3F: in a lockstep play, entity.update writes the doorway's Open; the next fixed step's
        # sync hands it to the navigation world, so IsPassageOpen reads it, IsReachable and FindPath find no way (not
        # reached, not cut: the goal is located, never moved), the passage's key passes it, and opening it again lets
        # FindPath through, its fifth value naming the passage it crosses.
        client, _ = self.open_editor_with_scene()
        build_hall(client)
        client.call("navigation.bake")
        client.call("scene.save")
        client.call("play.start", {"lockstep": True})

        def evaluate(code: str) -> object:
            return client.call("script.eval", {"context": "play", "code": code})["value"]

        query = ("local door = Scene.FindByName('Door') "
                 "local from, to = vector.create(-6, 0, 0), vector.create(6, 0, 0) "
                 "local _, reached, _, cut, passages = Navigation.FindPath(from, to) "
                 "return {Navigation.IsPassageOpen(door), Navigation.IsReachable(from, to), reached, cut, "
                 "passages ~= nil and #passages or 0, passages ~= nil and passages[1].Passage == door, "
                 "Navigation.IsReachable(from, to, nil, {Keys = {'Inn'}})}")
        self.assertEqual(evaluate(query), [True, True, True, False, 1, True, True])
        door = {"entity": "/Door", "target": "play"}
        client.call("entity.update", {**door, "components": {"NavPassage": {"Open": False}}})
        client.call("play.step", {"ticks": 1})
        self.assertEqual(evaluate(query), [False, False, False, False, 0, False, True])
        client.call("entity.update", {**door, "components": {"NavPassage": {"Open": True}}})
        client.call("play.step", {"ticks": 1})
        self.assertEqual(evaluate(query), [True, True, True, False, 1, True, True])
        client.call("play.stop")

    def test_project_validate_reports_a_passage_that_marked_nothing_and_a_key_no_passage_holds(self) -> None:
        # M73 decision 3H: NAV_PASSAGE_EMPTY on the attic's passage, above the floor; NAV_ACCESS_UNKNOWN_KEY on a
        # NavAccess whose key no NavPassage of the scene holds, which a passage holding it clears; both warnings, not
        # fixable.
        client, _ = self.open_editor_with_scene()
        build_hall(client)
        client.call("navigation.bake")
        client.call("entity.create", {"name": "Porter", "components": {
            "Transform": {"Translation": [-6, 0, 0]}, "NavAccess": {"Keys": ["Inn", "Cellar"]}}})
        found = {diagnostic["code"]: diagnostic for diagnostic in client.call("project.validate")["diagnostics"]
                 if diagnostic["code"].startswith("NAV_")}
        self.assertEqual(sorted(found), ["NAV_ACCESS_UNKNOWN_KEY", "NAV_PASSAGE_EMPTY"])
        unknown = found["NAV_ACCESS_UNKNOWN_KEY"]
        self.assertEqual((unknown["component"], unknown["field"]), ("NavAccess", "Keys"))
        self.assertIn("Cellar", unknown["message"])
        for diagnostic in found.values():
            self.assertEqual(diagnostic["severity"], "Warning")
            self.assertFalse(diagnostic["autoFixable"])
        client.call("entity.update", {"entity": "/Attic", "components": {"NavPassage": {"Key": "Cellar"}}})
        self.assertNotIn("NAV_ACCESS_UNKNOWN_KEY", navigation_codes(client))


class NavigationLinkTests(AutomationTestCase):
    def test_the_bake_joins_a_link_and_reports_the_one_it_cannot_and_paths_report_their_crossings(self) -> None:
        # M51 decisions 3D and 3F: the bake stores each NavLink in its start's tile for each agent type and keeps only
        # those Detour joins at both ends, so the floating one is reported; its tiles lie on the world grid. Decision
        # 3G: a play session's path across the ledge reports the Leap it crosses, its entity and its kind.
        client, _ = self.open_editor_with_scene()
        build_terraces(client)
        baked = client.call("navigation.bake")
        self.assertEqual([agent["name"] for agent in baked["agents"]], ["Goat", "Crab"])
        self.assertEqual([agent["tiles"] for agent in baked["agents"]], [2, 2])
        self.assertEqual([agent["links"] for agent in baked["agents"]], [1, 1])
        self.assertEqual([link["name"] for link in baked["unconnectedLinks"]], ["Floating"])
        self.assertIn("NAV_LINK_INVALID", navigation_codes(client))
        client.call("scene.save")
        client.call("play.start", {"lockstep": True})
        crossed = client.call("script.eval", {"context": "play", "code": (
            "local path, complete, crossings = Navigation.FindPath(vector.create(10, 0, 7), vector.create(120, 2, 7)) "
            "return {complete, #crossings, crossings[1].Kind, crossings[1].Link == Scene.FindByName('Leap')}")})
        crossed = crossed["value"]
        self.assertEqual(crossed, [True, 1, "Leap", True])
        client.call("play.stop")


class NavigationViewTests(AutomationTestCase):
    def test_the_navigation_view_draws_the_baked_mesh(self) -> None:
        # Decision 12: viewport.setOptions' navMesh shows the scene view's navigation mesh (off by default), and
        # viewport.screenshot's annotate.navMesh draws the polygon edges into a capture, which changes the image only
        # where the mesh lies, and the same capture twice gives the same image.
        if not self.require_gpu():
            return
        client, _ = self.open_editor_with_scene(renderer="vulkan")
        self.assertFalse(client.call("viewport.setOptions")["navMesh"])
        self.assertTrue(client.call("viewport.setOptions", {"navMesh": True})["navMesh"])
        self.assertFalse(client.call("viewport.setOptions", {"navMesh": False})["navMesh"])

        build_arena(client)
        client.call("navigation.bake")
        client.call("entity.create", {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 18, 0.001], "EulerAngles": [-90, 0, 0]},
            "Camera": {"Primary": True, "Clear": "Color", "ClearColor": [0, 0, 0]}}})
        size = {"view": "game", "width": 160, "height": 120}
        clean = Path(client.call("viewport.screenshot", size)["path"])
        annotated_params = {**size, "annotate": {"navMesh": True}}
        annotated = Path(client.call("viewport.screenshot", annotated_params)["path"])
        repeated = Path(client.call("viewport.screenshot", annotated_params)["path"])
        self.assertNotEqual(annotated.read_bytes(), clean.read_bytes())
        self.assertEqual(repeated.read_bytes(), annotated.read_bytes())
        width, height, before = png_pixels(clean)
        _, _, after = png_pixels(annotated)
        changed = sum(1 for pixel in range(0, width * height * 4, 4)
                      if before[pixel:pixel + 4] != after[pixel:pixel + 4])
        self.assertGreater(changed, 100)

    def test_the_navigation_view_draws_the_links(self) -> None:
        # M51 decision 3H (decision 3L's Python case): annotate.navMesh draws each baked link as an arc and each
        # authored NavLink as a white arc, so a capture over the ledge with its links differs from one without them
        # (both NavLinks destroyed and the scene baked again: the same polygons), and the same capture twice gives the
        # same image.
        if not self.require_gpu():
            return
        client, _ = self.open_editor_with_scene(renderer="vulkan")
        build_terraces(client)
        client.call("navigation.bake")
        client.call("entity.create", {"name": "Camera", "components": {
            "Transform": {"Translation": [64, 12, 7.001], "EulerAngles": [-90, 0, 0]},
            "Camera": {"Primary": True, "Clear": "Color", "ClearColor": [0, 0, 0]}}})
        params = {"view": "game", "width": 160, "height": 120, "annotate": {"navMesh": True}}
        linked = Path(client.call("viewport.screenshot", params)["path"])
        client.call("entity.destroy", {"entities": ["/Leap", "/Floating"]})
        client.call("scene.save")
        client.call("navigation.bake")
        unlinked = Path(client.call("viewport.screenshot", params)["path"])
        repeated = Path(client.call("viewport.screenshot", params)["path"])
        self.assertNotEqual(linked.read_bytes(), unlinked.read_bytes())
        self.assertEqual(repeated.read_bytes(), unlinked.read_bytes())

    def test_the_navigation_view_draws_an_open_and_a_closed_passage_in_their_colours(self) -> None:
        # M73 decision 3G (decision 3L's Python case): annotate.navMesh draws an open passage's box and polygons in
        # green and a closed one's in red (the attic's box, which marked nothing, closed; the doorway open), and closing
        # the doorway turns its green to red; the same capture twice gives the same image.
        if not self.require_gpu():
            return
        client, _ = self.open_editor_with_scene(renderer="vulkan")
        build_hall(client)
        client.call("navigation.bake")
        client.call("entity.update", {"entity": "/Attic", "components": {"NavPassage": {"Open": False}}})
        client.call("entity.create", {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 14, 0.001], "EulerAngles": [-90, 0, 0]},
            "Camera": {"Primary": True, "Clear": "Color", "ClearColor": [0, 0, 0]}}})
        params = {"view": "game", "width": 160, "height": 120, "annotate": {"navMesh": True}}

        def colours(path: Path) -> tuple[int, int]:
            """The capture's green and red pixels: the open and the closed passage colours."""
            width, height, pixels = png_pixels(path)
            green = red = 0
            for pixel in range(0, width * height * 4, 4):
                r, g, b = pixels[pixel], pixels[pixel + 1], pixels[pixel + 2]
                green += g > 180 and r < 120 and b < 120
                red += r > 180 and g < 120 and b < 120
            return green, red

        open_door = Path(client.call("viewport.screenshot", params)["path"])
        repeated = Path(client.call("viewport.screenshot", params)["path"])
        self.assertEqual(repeated.read_bytes(), open_door.read_bytes())
        green, red = colours(open_door)
        self.assertGreater(green, 10)
        self.assertGreater(red, 10)
        client.call("entity.update", {"entity": "/Door", "components": {"NavPassage": {"Open": False}}})
        closed_green, closed_red = colours(Path(client.call("viewport.screenshot", params)["path"]))
        self.assertEqual(closed_green, 0)
        self.assertGreater(closed_red, red)


WORLD = "Assets/Scenes/Main.scene"
ISLAND = "Assets/Scenes/Landfall.scene"


def open_scene_id(client: engine_client.EngineClient, path: str) -> int:
    """The open-scene id of the open scene whose file is `path`."""
    return next(entry["id"] for entry in client.call("scene.list")["scenes"] if entry["scene"]["path"] == path)


class NavigationWorldTests(AutomationTestCase):
    def test_a_world_whose_island_is_a_sub_scene_bakes_a_path_across_the_island(self) -> None:
        # M51's W51.4 (decision 3C, at M51's merge over M50): the world's bake places each SubScene anchor's island from
        # its saved scene in a bake-only copy, so the world's one mesh covers the island and a play session's path
        # crosses it with the island not loaded; a saved edit of the island makes the world's mesh stale. An island's
        # link the bake could not join is reported by its placed id, and project.validate reports it on its anchor,
        # naming the island and the link's path in it (the merge review of phase 9's landing, finding 1).
        client, _ = self.open_editor_with_scene()
        client.call("scene.save")
        island = client.call("scene.new", {"path": ISLAND, "keepOpen": True})
        client.call("entity.create", {"name": "Quay", "components": {
            "Transform": {"Translation": [0, -0.5, 0]}, "BoxCollider": {"HalfExtents": [10, 0.5, 6]}}})
        client.call("entity.create", {"name": "Floating", "components": {
            "Transform": {"Translation": [0, 0, 0]}, "NavLink": {"End": [0, 7, 0]}}})
        client.call("scene.save")
        client.call("project.refreshAssets")
        client.call("scene.close", {"scene": island["id"]})
        client.call("scene.activate", {"scene": open_scene_id(client, WORLD)})
        client.call("entity.create", {"name": "Navigation", "components": {"Navigation": {"AgentTypes": [
            {"Name": "Walker", "Radius": 0.4, "Height": 1.8, "MaxSlope": 45, "MaxStep": 0.4}]}}})
        landfall = client.call("entity.create", {"name": "Landfall", "components": {
            "Transform": {"Translation": [40, 0, 0]}, "SubScene": {"Scene": ISLAND}}})["entity"]
        client.call("scene.save")

        baked = client.call("navigation.bake")
        self.assertGreater(baked["agents"][0]["polygons"], 0)
        # The island's floating link is reported by the id its placement gives it: the world holds no such entity.
        self.assertEqual(len(baked["unconnectedLinks"]), 1, baked)
        self.assertEqual(len(baked["unconnectedLinks"][0]["id"]), 16)
        self.assertEqual((baked["unconnectedLinks"][0]["name"], baked["unconnectedLinks"][0]["path"]), ("", ""))
        self.assertEqual(navigation_codes(client), ["NAV_LINK_INVALID"])
        unjoined = next(diagnostic for diagnostic in client.call("project.validate")["diagnostics"]
                        if diagnostic["code"] == "NAV_LINK_INVALID")
        self.assertEqual((unjoined["entity"], unjoined["component"], unjoined["field"]),
                         (landfall["id"], "SubScene", "Scene"))
        self.assertIn(f"the NavLink of '/Floating' in the island '{ISLAND}' of '/Landfall'", unjoined["message"])
        client.call("scene.save")
        client.call("play.start", {"lockstep": True})
        crossed = client.call("script.eval", {"context": "play", "code": (
            "local path, complete = Navigation.FindPath(vector.create(32, 0, 0), vector.create(48, 0, 4)) "
            "return {complete, Scene.FindByName('Landfall').SubScene.State}")})["value"]
        self.assertEqual(crossed, [True, "Unloaded"])
        client.call("play.stop")

        client.call("scene.open", {"path": ISLAND, "keepOpen": True})
        client.call("entity.update", {"entity": "/Quay", "components": {"Transform": {"Translation": [0, -1, 0]}}})
        client.call("scene.save")
        client.call("project.refreshAssets")
        client.call("scene.activate", {"scene": open_scene_id(client, WORLD)})
        self.assertEqual(navigation_codes(client), ["NAV_MESH_STALE"])


def build_crowd(client: engine_client.EngineClient) -> None:
    """M62: a 40 m floor baked for one agent type, then through one edit.batch two agents walking head-on along X (a
    little apart along Z), a Report heron and a parked box obstacle, both off the agents' line."""
    client.call("entity.create", {"name": "Floor", "components": {
        "Transform": {"Translation": [0, -0.5, 0]}, "BoxCollider": {"HalfExtents": [20, 0.5, 20]}}})
    client.call("entity.create", {"name": "Navigation", "components": {"Navigation": {"AgentTypes": [
        {"Name": "Goat", "Radius": 0.35, "Height": 1.2, "MaxSlope": 42, "MaxStep": 0.4}]}}})
    client.call("scene.save")
    client.call("navigation.bake")
    agent = {"MaxSpeed": 2.5, "MaxAcceleration": 50}
    client.call("edit.batch", {"label": "Crowd", "ops": [
        {"method": "entity.create", "params": {"name": "West", "components": {
            "Transform": {"Translation": [-6, 0, 0]}, "NavAgent": {**agent, "DesiredVelocity": [2, 0, 0]}}}},
        {"method": "entity.create", "params": {"name": "East", "components": {
            "Transform": {"Translation": [6, 0, 0.05]}, "NavAgent": {**agent, "DesiredVelocity": [-2, 0, 0]}}}},
        {"method": "entity.create", "params": {"name": "Heron", "components": {
            "Transform": {"Translation": [0, 0, 8]},
            "NavAgent": {**agent, "DesiredVelocity": [0, 0, 1], "Move": "Report"}}}},
        {"method": "entity.create", "params": {"name": "Buggy", "components": {
            "Transform": {"Translation": [0, 0.75, -9]},
            "NavObstacle": {"Shape": "Box", "HalfExtents": [1, 0.75, 2]}}}},
    ]})
    client.call("scene.save")


class NavigationCrowdTests(AutomationTestCase):
    def test_two_head_on_agents_pass_without_overlapping_and_report_their_velocity(self) -> None:
        # M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3K): agents and an obstacle through edit.batch; in a
        # lockstep play two head-on agents pass each other, their centres never closer than the sum of their radii (the
        # agent type's 0.35 m each) at any tick, entity.get reads each one's Velocity (read only: entity.update refuses
        # it), and the Report heron's Velocity is its desired one while it stands.
        client, _ = self.open_editor_with_scene()
        build_crowd(client)
        built = client.call("entity.get", {"entity": "/West", "components": ["NavAgent"]})["entity"]["components"]
        self.assertEqual((built["NavAgent"]["Move"], built["NavAgent"]["Velocity"]), ("Engine", [0, 0, 0]))
        client.call("play.start", {"lockstep": True})
        positions = ("local west = Scene.FindByName('West').Transform.WorldPosition "
                     "local east = Scene.FindByName('East').Transform.WorldPosition "
                     "return {west.x, west.z, east.x, east.z}")
        closest = 1e9
        for _ in range(480):
            client.call("play.step", {"ticks": 1})
            west_x, west_z, east_x, east_z = client.call("script.eval", {"context": "play", "code": positions})["value"]
            closest = min(closest, ((west_x - east_x) ** 2 + (west_z - east_z) ** 2) ** 0.5)
        self.assertGreaterEqual(closest, 0.7 - 1e-3)

        def read(path: str) -> dict:
            return client.call("entity.get", {"entity": path, "target": "play"})["entity"]["components"]

        west = read("/West")
        self.assertGreater(west["Transform"]["Translation"][0], 6.0)
        self.assertLess(read("/East")["Transform"]["Translation"][0], -6.0)
        self.assertAlmostEqual(west["NavAgent"]["Velocity"][0], 2.0, places=3)
        self.assertAlmostEqual(west["NavAgent"]["Velocity"][2], 0.0, places=3)
        heron = read("/Heron")
        self.assertAlmostEqual(heron["NavAgent"]["Velocity"][2], 1.0, places=3)
        self.assertEqual(heron["Transform"]["Translation"], [0, 0, 8])
        with self.assertRaises(engine_client.EngineError):
            client.call("entity.update", {"entity": "/West", "target": "play",
                                          "components": {"NavAgent": {"Velocity": [0, 0, 0]}}})
        client.call("play.stop")

    def test_project_validate_reports_a_misconfigured_agent(self) -> None:
        # M62 decision 3G: a Character agent without a CharacterController is NAV_AGENT_INVALID on its Move, a warning
        # that is not fixable; with the controller it is not reported.
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Goat", "components": {"NavAgent": {"Move": "Character"}}})
        found = [diagnostic for diagnostic in client.call("project.validate")["diagnostics"]
                 if diagnostic["code"] == "NAV_AGENT_INVALID"]
        self.assertEqual(len(found), 1, found)
        self.assertEqual((found[0]["component"], found[0]["field"]), ("NavAgent", "Move"))
        self.assertFalse(found[0]["autoFixable"])
        client.call("entity.update", {"entity": "/Goat", "components": {"CharacterController": {}}})
        self.assertNotIn("NAV_AGENT_INVALID", navigation_codes(client))

    def test_the_navigation_view_draws_the_crowd(self) -> None:
        # M62 decision 3H: annotate.navMesh draws each agent's circle and velocity line and each obstacle's outline, so
        # a capture with the crowd differs from one without it (the agents and the buggy destroyed: the same mesh), and
        # the same capture twice gives the same image.
        if not self.require_gpu():
            return
        client, _ = self.open_editor_with_scene(renderer="vulkan")
        build_crowd(client)
        client.call("entity.create", {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 24, 0.001], "EulerAngles": [-90, 0, 0]},
            "Camera": {"Primary": True, "Clear": "Color", "ClearColor": [0, 0, 0]}}})
        params = {"view": "game", "width": 160, "height": 120, "annotate": {"navMesh": True}}
        crowded = Path(client.call("viewport.screenshot", params)["path"])
        client.call("entity.destroy", {"entities": ["/West", "/East", "/Heron", "/Buggy"]})
        empty = Path(client.call("viewport.screenshot", params)["path"])
        repeated = Path(client.call("viewport.screenshot", params)["path"])
        self.assertNotEqual(crowded.read_bytes(), empty.read_bytes())
        self.assertEqual(repeated.read_bytes(), empty.read_bytes())


if __name__ == "__main__":
    unittest.main()
