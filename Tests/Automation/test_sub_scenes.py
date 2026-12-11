"""Island scenes in one world through automation (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decisions 3G,
3H, 3I, 3J and 3L; Docs/Architecture.md §5.5 "Sub-scenes", §5.6, §12.1, §13.5, §13.7): an anchor authored with
entity.update, its engine-written fields refused; play.state's subScenes and stats.get's counters across a lockstep
crossing; Play of a world with an open island's unsaved edits; the scene view's world context, its item counts and
viewport.pick through it; the three validation codes; an island validated against the world that names it
(Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 2); a pruned export that packages the island a
world's anchor names; and M65's streaming (Docs/Decisions/0087-m65-island-streaming.md decisions 3A, 3D, 3G, 3H and
3K): stats.get's structure and subSceneStreaming across a lockstep crossing whose world turns an entity off and on and
writes a field with its own value every tick, the island's own material released after its unload (asset.info's state
Unloaded at its version), and an island prepared from its open tab's unsaved document; and M67's release at a session's
end (Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3A and 3K): a start island's unload releases its own
material in a second Play, in a Play after test.list's discovery placed it, and in a replay started over play, and a
rendering editor frees the mirror of what play's end released.

The Scene view renders at the editor's frames, so the rendering test waits, bounded by FRAME_WAIT_SECONDS, for the frame
after a change to reach stats.get; no passing outcome depends on how long that takes. The editor applies an unloaded
island's release queue at its safe point, between frames, so the streaming test waits for releasedAssets the same way;
and it steps an island's activation window one tick at a time, waiting (bounded by FRAME_WAIT_SECONDS) for each load in
flight to publish before the next tick, so its preparation is complete by the activation tick and no stall is counted.
"""

from __future__ import annotations

import time
import unittest
from typing import Any, Callable

import harness
from harness import AutomationTestCase, automation_config, engine_client

FRAME_WAIT_SECONDS = 30.0
WORLD = "Assets/Scenes/Main.scene"
ISLAND = "Assets/Scenes/Landfall.scene"
CUBE = "engine://Meshes/Cube"
LOOKOUT = "Assets/Scripts/Lookout.luau"
LOOKOUT_SOURCE = """
local Lookout = { Fields = { Target = Field.Entity() } }
return Script.Define("Lookout", Lookout)
"""
# An id no entity of the project has.
STRAY_TARGET = "ffffffffffffff01"
# The codes an island leaves to the worlds that name it (ADR 0079 decision 1 item 2).
ISLAND_WORLD_CODES = {"ENTITY_DANGLING_REFERENCE", "SCENE_NO_PRIMARY_CAMERA", "AUDIO_NO_LISTENER"}
# M65 (ADR 0087 decision 3K): the island's own material, which only its preparation loads; the activation delay
# Skerries streams with; and the world's toggler, Skerries' brief S06's every-tick patterns: every fixed step it turns
# the Lamp (a static body) off and on again and writes its own MeshRenderer's Mesh with its own value, looking the Lamp
# up by path.
ROCK_MATERIAL = "Assets/Materials/Rock.material"
STREAM_DELAY = 30
TOGGLER = "Assets/Scripts/Toggler.luau"
TOGGLER_SOURCE = """--!strict
local Toggler = {}

function Toggler.OnFixedUpdate(self: ScriptInstance, _dt: number)
\tlocal lamp = Scene.FindByPath("/Lamp")
\tif lamp then
\t\tlamp:SetActive(false)
\t\tlamp:SetActive(true)
\tend
\tlocal renderer = self.Entity.MeshRenderer :: MeshRenderer
\trenderer.Mesh = renderer.Mesh
end

return Script.Define("Toggler", Toggler)
"""


def island_ops(material: str | None = None) -> list[dict[str, Any]]:
    """The island Landfall, in world space at the origin: a Static Quay over a Ground with a static collider and a Pier
    (drawn with `material` when one is given), and a dynamic Gull."""
    pier: dict[str, Any] = {"Mesh": CUBE, **({"Materials": [material]} if material is not None else {})}
    return [
        {"method": "entity.create", "params": {"name": "Quay", "components": {"Static": {}}}},
        {"method": "entity.create", "params": {"name": "Ground", "parent": "/Quay", "components": {
            "Transform": {"Translation": [0, -0.5, 0], "Scale": [6, 1, 6]}, "MeshRenderer": {"Mesh": CUBE},
            "RigidBody": {"Type": "Static"}, "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}}},
        {"method": "entity.create", "params": {"name": "Pier", "parent": "/Quay", "components": {
            "Transform": {"Translation": [2, 0.5, 0]}, "MeshRenderer": pier}}},
        {"method": "entity.create", "params": {"name": "Gull", "components": {
            "Transform": {"Translation": [-2, 2, 0]}, "MeshRenderer": {"Mesh": CUBE}}}},
    ]


def toggler_ops() -> list[dict[str, Any]]:
    """The world's Lamp, a static body, and its Toggler (TOGGLER_SOURCE), which draws a mesh."""
    return [
        {"method": "entity.create", "params": {"name": "Lamp", "components": {
            "Transform": {"Translation": [0, 1, 12]}, "MeshRenderer": {"Mesh": CUBE}, "RigidBody": {"Type": "Static"},
            "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}}},
        {"method": "entity.create", "params": {"name": "Toggler", "components": {
            "Transform": {"Translation": [3, 1, 12]}, "MeshRenderer": {"Mesh": CUBE},
            "Script": {"Scripts": [{"Script": TOGGLER}]}}}},
    ]


ISLAND_ENTITIES = 4

# M67 (ADR 0090 decision 3K): the start island's ferry, on the anchor, lets the island go at FERRY_TICK in every session
# (play, a recording, a replay), and a suite of the world that test.list collects; the replay recorded past the ferry.
FERRY = "Assets/Scripts/Ferry.luau"
FERRY_TICK = 10
FERRY_SOURCE = f"""--!strict
local Ferry = {{}}

function Ferry.OnFixedUpdate(self: ScriptInstance, _dt: number)
\tif Time.GetTick() == {FERRY_TICK} then
\t\t(self.Entity.SubScene :: SubScene):Unload()
\tend
end

return Script.Define("Ferry", Ferry)
"""
FERRY_SUITE = "Assets/Tests/Ferry.test.luau"
FERRY_SUITE_SOURCE = """return Test.Suite("Ferry", function()
\tTest.Case("crosses", function() Test.WaitTicks(1) end)
end)
"""
FERRY_REPLAY = "Assets/Tests/Ferry.replay"


def scene_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's entry of the view named "scene"."""
    return next(view for view in client.call("stats.get")["views"] if view["name"] == "scene")


def open_scene_id(client: engine_client.EngineClient, path: str) -> int:
    """The open-scene id of the open scene whose file is `path`."""
    return next(entry["id"] for entry in client.call("scene.list")["scenes"] if entry["scene"]["path"] == path)


def island_findings(report: dict[str, Any]) -> set[tuple[str, str, str]]:
    """The island's diagnostics of ISLAND_WORLD_CODES in a project.validate result, as (code, entity, field)."""
    return {(diagnostic["code"], diagnostic.get("entity", ""), diagnostic.get("field", ""))
            for diagnostic in report["diagnostics"]
            if diagnostic.get("file") == ISLAND and diagnostic["code"] in ISLAND_WORLD_CODES}


class SubSceneTests(AutomationTestCase):
    """A project whose Main.scene is a world with the anchor Landfall naming Landfall.scene."""

    def make_world(self, renderer: str = "none", anchor: dict[str, Any] | None = None,
                   keep_island_open: bool = False, streaming: bool = False) -> engine_client.EngineClient:
        """An editor with the island saved (left open in a tab with `keep_island_open`) and the world active and saved:
        a primary camera, the Boat at (-30, 1, 0) and the anchor Landfall (`anchor` its SubScene, naming the island).
        With `streaming` (M65), the island's Pier is drawn with ROCK_MATERIAL, its own, and the world holds the Lamp and
        the Toggler (toggler_ops)."""
        client, _ = self.open_editor_with_scene(renderer=renderer)
        client.call("scene.save")
        if streaming:
            client.call("asset.create", {"type": "Material", "path": ROCK_MATERIAL, "values": {"Roughness": 0.8}})
            client.call("script.write", {"path": TOGGLER, "source": TOGGLER_SOURCE})
        island = client.call("scene.new", {"path": ISLAND, "keepOpen": True})
        client.call("edit.batch", {"label": "Landfall", "ops": island_ops(ROCK_MATERIAL if streaming else None)})
        client.call("scene.save")
        client.call("project.refreshAssets")
        if not keep_island_open:
            client.call("scene.close", {"scene": island["id"]})
        client.call("scene.activate", {"scene": open_scene_id(client, WORLD)})
        sub_scene = {"Scene": ISLAND, **(anchor or {})}
        client.call("edit.batch", {"label": "World", "ops": [
            {"method": "entity.create", "params": {"name": "Camera", "components": {
                "Transform": {"Translation": [0, 6, 16], "EulerAngles": [-20, 0, 0]}, "Camera": {"Primary": True}}}},
            {"method": "entity.create", "params": {"name": "Boat", "components": {
                "Transform": {"Translation": [-30, 1, 0]}, "MeshRenderer": {"Mesh": CUBE}}}},
            {"method": "entity.create", "params": {"name": "Landfall", "components": {"SubScene": sub_scene}}},
            *(toggler_ops() if streaming else []),
        ]})
        client.call("scene.save")
        return client

    def wait_for_stats(self, client: engine_client.EngineClient, condition: Callable[[dict[str, Any]], bool],
                       what: str) -> dict[str, Any]:
        """stats.get's result once `condition` holds, failing after FRAME_WAIT_SECONDS: the editor's frames run between
        the calls, so its safe points apply what they defer."""
        deadline = time.monotonic() + FRAME_WAIT_SECONDS
        while True:
            stats = client.call("stats.get")
            if condition(stats):
                return stats
            if time.monotonic() > deadline:
                self.fail(f"stats.get did not report {what} within {FRAME_WAIT_SECONDS:.0f} s: {stats}")

    def step_published(self, client: engine_client.EngineClient, ticks: int, assets: list[str]) -> None:
        """play.step one tick at a time, `ticks` times; after each tick, while one of `assets` is Loading, the
        editor's frames run (bounded by FRAME_WAIT_SECONDS) until its load publishes, so a preparation that loads them
        is complete by its activation tick."""
        for _ in range(ticks):
            client.call("play.step", {"ticks": 1, "render": "None"})
            for asset in assets:
                deadline = time.monotonic() + FRAME_WAIT_SECONDS
                while client.call("asset.info", {"asset": asset})["state"] == "Loading":
                    if time.monotonic() > deadline:
                        self.fail(f"{asset} still Loading after {FRAME_WAIT_SECONDS:.0f} s")

    def test_an_anchor_is_authored_through_entity_update_and_its_engine_fields_are_refused(self) -> None:
        client = self.make_world()
        client.call("entity.update", {"entity": "/Landfall", "components": {"SubScene": {
            "Mode": "Distance", "Source": "/Boat", "Center": [1, 0, 2], "LoadDistance": 12, "UnloadDistance": 18,
            "ActivationDelayTicks": 4, "LoadOnStart": True}}})
        sub_scene = client.call("entity.get", {"entity": "/Landfall"})["entity"]["components"]["SubScene"]
        self.assertEqual(sub_scene["Mode"], "Distance")
        self.assertEqual((sub_scene["LoadDistance"], sub_scene["UnloadDistance"], sub_scene["ActivationDelayTicks"]),
                         (12, 18, 4))
        self.assertEqual(sub_scene["Center"], [1, 0, 2])
        self.assertTrue(sub_scene["LoadOnStart"])
        self.assertEqual((sub_scene["State"], sub_scene["ActivationTick"]), ("Unloaded", 0))
        # State and ActivationTick are the engine's, and UnloadDistance is never below LoadDistance.
        for refused in ({"State": "Loaded"}, {"ActivationTick": 9}, {"UnloadDistance": 5}):
            with self.assertRaises(engine_client.EngineError, msg=str(refused)):
                client.call("entity.update", {"entity": "/Landfall", "components": {"SubScene": refused}})
        after = client.call("entity.get", {"entity": "/Landfall"})["entity"]["components"]["SubScene"]
        self.assertEqual(after, sub_scene)

    def test_play_state_and_stats_follow_a_lockstep_crossing(self) -> None:
        client = self.make_world(anchor={"Mode": "Distance", "Source": "/Boat", "LoadDistance": 10,
                                         "UnloadDistance": 15, "ActivationDelayTicks": 4})
        client.call("play.start", {"lockstep": True})
        try:
            rows = client.call("play.state")["subScenes"]
            self.assertEqual([(row["path"], row["scene"], row["state"]) for row in rows],
                             [("/Landfall", ISLAND, "Unloaded")])
            self.assertEqual(client.call("stats.get")["subScenesLoaded"], 0)
            # The Boat sails within LoadDistance: the next tick asks for the island, placed ActivationDelayTicks later.
            client.call("entity.update", {"entity": "/Boat", "target": "play",
                                          "components": {"Transform": {"Translation": [-5, 1, 0]}}})
            tick = client.call("play.state")["tick"]
            client.call("play.step", {"ticks": 1, "render": "None"})
            row = client.call("play.state")["subScenes"][0]
            self.assertEqual((row["state"], row["activationTick"]), ("Preparing", tick + 4))
            client.call("play.step", {"ticks": 4, "render": "None"})
            row = client.call("play.state")["subScenes"][0]
            self.assertEqual(row["state"], "Loaded")
            stats = client.call("stats.get")
            self.assertEqual((stats["subScenesLoaded"], stats["subSceneEntities"]), (1, ISLAND_ENTITIES))
            client.call("entity.get", {"entity": "/Landfall/Gull", "target": "play"})
            # Beyond UnloadDistance the island goes.
            client.call("entity.update", {"entity": "/Boat", "target": "play",
                                          "components": {"Transform": {"Translation": [-30, 1, 0]}}})
            client.call("play.step", {"ticks": 1, "render": "None"})
            self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Unloaded")
            stats = client.call("stats.get")
            self.assertEqual((stats["subScenesLoaded"], stats["subSceneEntities"]), (0, 0))
        finally:
            client.call("play.stop")
        self.assertEqual(client.call("play.state")["subScenes"], [])

    def test_a_streaming_crossing_composes_only_what_changes_and_releases_the_islands_own_assets(self) -> None:
        # M65 (ADR 0087 decisions 3A, 3D, 3G, 3H and 3K): the toggler's off and on and its unchanged write compose
        # nothing, are counted as ignored writes naming its entity and rebuild no name index; the island prepares on the
        # editor's jobs over ActivationDelayTicks 30 without a stall, its activation composes once, its unload composes
        # nothing, and the editor's safe point releases the material only it loaded, Unloaded at its old version.
        client = self.make_world(anchor={"Mode": "Distance", "Source": "/Boat", "LoadDistance": 10,
                                         "UnloadDistance": 15, "ActivationDelayTicks": STREAM_DELAY}, streaming=True)
        self.assertEqual(client.call("asset.info", {"asset": ROCK_MATERIAL})["state"], "Unloaded",
                         "nothing but the island's preparation loads the island's material")
        client.call("play.start", {"lockstep": True})
        try:
            client.call("play.step", {"ticks": 1, "render": "None"})
            start = client.call("stats.get")["structure"]
            self.assertGreaterEqual(start["physicsCompositions"], 1, "the session's setup composed its physics")
            client.call("play.step", {"ticks": 20, "render": "None"})
            steady = client.call("stats.get")["structure"]
            for key in ("physicsCompositions", "physicsWholeCompositions", "assetCompositions", "lookupRebuilds"):
                self.assertEqual(steady[key], start[key], key)
            self.assertGreaterEqual(steady["physicsWritesIgnored"] - start["physicsWritesIgnored"], 20,
                                    "an ignored mark a tick at least: the toggler's unchanged write")
            ignored = steady["lastIgnored"]
            self.assertEqual((ignored["path"], ignored["component"], ignored["cause"]),
                             ("/Toggler", "MeshRenderer", "Written"))
            self.assertGreater(ignored["tick"], start["lastIgnored"]["tick"], "the last ignored mark is this window's")
            streaming = client.call("stats.get")["subSceneStreaming"]
            self.assertEqual((streaming["preparing"], streaming["stalls"], streaming["releasedAssets"]), (0, 0, 0))

            # The Boat sails within LoadDistance: the island prepares, then is placed at its activation tick.
            client.call("entity.update", {"entity": "/Boat", "target": "play",
                                          "components": {"Transform": {"Translation": [-5, 1, 0]}}})
            tick = client.call("play.state")["tick"]
            client.call("play.step", {"ticks": 1, "render": "None"})
            row = client.call("play.state")["subScenes"][0]
            self.assertEqual((row["state"], row["activationTick"]), ("Preparing", tick + STREAM_DELAY))
            self.assertEqual(client.call("stats.get")["subSceneStreaming"]["preparing"], 1)
            self.step_published(client, STREAM_DELAY, [ROCK_MATERIAL])
            self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Loaded")
            stats = client.call("stats.get")
            streaming, structure = stats["subSceneStreaming"], stats["structure"]
            self.assertEqual((streaming["preparing"], streaming["stalls"], streaming["maxStallMilliseconds"]),
                             (0, 0, 0.0), "the preparation was complete by its activation tick")
            self.assertEqual(structure["physicsCompositions"], steady["physicsCompositions"] + 1,
                             "the activation composes once")
            self.assertGreaterEqual(structure["physicsUnitsComposed"], 1)
            self.assertEqual(structure["lastCompositionCause"], "Added")
            self.assertTrue(structure["lastCompositionEntity"]["path"].startswith("/Landfall/"),
                            structure["lastCompositionEntity"])
            loaded = client.call("asset.info", {"asset": ROCK_MATERIAL})
            self.assertEqual(loaded["state"], "Loaded", "the island's preparation loaded its material")

            # Beyond UnloadDistance the island goes, composing nothing; the editor's safe point releases its material.
            client.call("entity.update", {"entity": "/Boat", "target": "play",
                                          "components": {"Transform": {"Translation": [-30, 1, 0]}}})
            client.call("play.step", {"ticks": 1, "render": "None"})
            self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Unloaded")
            self.assertEqual(client.call("stats.get")["structure"]["physicsCompositions"],
                             structure["physicsCompositions"], "the unload composes nothing")
            released = self.wait_for_stats(client, lambda result: result["subSceneStreaming"]["releasedAssets"] >= 1,
                                           "the island's released assets")
            self.assertGreaterEqual(released["subSceneStreaming"]["releasedAssets"], 1)
            after = client.call("asset.info", {"asset": ROCK_MATERIAL})
            self.assertEqual((after["state"], after["version"]), ("Unloaded", loaded["version"]),
                             "released: Unloaded, its version kept")
        finally:
            client.call("play.stop")
        empty = client.call("stats.get")
        self.assertEqual(empty["structure"]["physicsCompositions"], 0, "zeros without a session")
        self.assertEqual(empty["subSceneStreaming"]["releasedAssets"], 0)

    def make_start_world(self, renderer: str = "none") -> engine_client.EngineClient:
        """M67 (ADR 0090 decision 3K): make_world's streaming world (with `renderer`) with Landfall a start island
        (LoadOnStart), its Pier drawn with ROCK_MATERIAL, its own, and the Ferry on the anchor, which lets the island go
        at FERRY_TICK."""
        client = self.make_world(renderer=renderer, anchor={"LoadOnStart": True}, streaming=True)
        client.call("script.write", {"path": FERRY, "source": FERRY_SOURCE})
        client.call("entity.update", {"entity": "/Landfall",
                                      "components": {"Script": {"Scripts": [{"Script": FERRY}]}}})
        client.call("scene.save")
        return client

    def rock_state(self, client: engine_client.EngineClient) -> str:
        """asset.info's state of the island's own material."""
        return client.call("asset.info", {"asset": ROCK_MATERIAL})["state"]

    def assert_ferry_releases(self, client: engine_client.EngineClient, what: str) -> None:
        """Steps the lockstep session past the tick at which the Ferry lets the start island go (FERRY_TICK, whose fixed
        step asks for the unload, which the next SubScenes phase applies) and waits for the editor's safe point to
        release the island's material: subSceneStreaming.releasedAssets rises."""
        client.call("play.step", {"ticks": FERRY_TICK + 2, "render": "None"})
        self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Unloaded")
        released = self.wait_for_stats(client, lambda result: result["subSceneStreaming"]["releasedAssets"] >= 1, what)
        self.assertGreaterEqual(released["subSceneStreaming"]["releasedAssets"], 1, what)
        self.assertEqual(self.rock_state(client), "Unloaded", what)

    def test_play_stop_play_the_start_islands_unload_releases_its_own_assets(self) -> None:
        # M67 (ADR 0090 decisions 3A and 3K): the first Play ends with its start island placed, and its end releases the
        # island's material, so the second Play's start island streams it again and its unload releases it. On engine
        # 0.13.0 the first Play's end released nothing and the second Play's unload released nothing.
        client = self.make_start_world()
        client.call("play.start", {"lockstep": True})
        self.assertEqual(self.rock_state(client), "Loaded", "the start island streamed its material")
        client.call("play.stop")
        self.assertEqual(self.rock_state(client), "Unloaded", "the session's end released it")
        client.call("play.start", {"lockstep": True})
        try:
            self.assertEqual(self.rock_state(client), "Loaded")
            self.assert_ferry_releases(client, "the second Play's start island's release")
        finally:
            client.call("play.stop")

    def test_after_test_list_the_start_islands_unload_releases_its_own_assets(self) -> None:
        # M67 (ADR 0090 decisions 3A and 3K): test.list's discovery places the suite's world, start island included,
        # in a scratch session, whose end releases what its island streamed, so a Play after it releases as in a fresh
        # editor.
        client = self.make_start_world()
        client.call("script.write", {"path": FERRY_SUITE, "source": FERRY_SUITE_SOURCE})
        client.call("project.setSettings", {"patch": {"Testing": {"Suites": [
            {"Script": FERRY_SUITE, "Scene": WORLD, "Modes": ["Editor"]}]}}})
        listed = client.call("test.list")
        self.assertEqual([suite["name"] for suite in listed["suites"]], ["Ferry"])
        self.assertEqual(self.rock_state(client), "Unloaded", "discovery's scratch session released its island's")
        client.call("play.start", {"lockstep": True})
        try:
            self.assert_ferry_releases(client, "the Play's start island's release after test.list")
        finally:
            client.call("play.stop")

    def test_a_replay_over_play_the_start_islands_unload_releases_its_own_assets(self) -> None:
        # M67 (ADR 0090 decisions 3A and 3K; the plan review's finding 1): input.replay over a Play prepares the
        # replay's session before the play session ends; the replay's start island finds the material the play session
        # loaded, which passes to it at the play session's end, so the replay's unload at FERRY_TICK releases it. On
        # engine 0.13.0 the replay's unload released nothing.
        client = self.make_start_world()
        client.call("input.record", {"action": "start"})
        client.call("play.step", {"ticks": FERRY_TICK + 4, "render": "None"})
        client.call("input.record", {"action": "stop", "path": FERRY_REPLAY})
        client.call("play.stop")
        client.call("play.start", {"lockstep": True})
        try:
            self.assertEqual(self.rock_state(client), "Loaded", "the play session's start island streamed it")
            replayed = client.call("input.replay", {"path": FERRY_REPLAY})
            self.assertTrue(replayed["passed"], replayed)
            self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Unloaded")
            released = self.wait_for_stats(client, lambda result: result["subSceneStreaming"]["releasedAssets"] >= 1,
                                           "the replay's start island's release")
            self.assertGreaterEqual(released["subSceneStreaming"]["releasedAssets"], 1)
            self.assertEqual(self.rock_state(client), "Unloaded")
        finally:
            client.call("play.stop")

    def test_a_sessions_end_frees_the_mirror_of_what_it_released_at_the_editors_next_safe_point(self) -> None:
        # M67 (ADR 0090 decision 3A; the W67.1 review's finding 2): a rendering editor opened on the start world (built
        # in an editor without a renderer, whose views never drew the island, so its material is unloaded) plays it; its
        # game view draws the start island's static Pier, whose preparation mirrors ROCK_MATERIAL, which the island
        # streamed. play.stop's end releases the material (Unloaded again), and the same safe point frees its mirror
        # (subSceneStreaming.releasedMirrors, the editor's count since it started, rises) though no session is left to
        # release anything. On W67.1's commit without the safe point's TakeSessionEndReleases the count stayed at 0.
        if not self.require_gpu():
            return
        builder = self.make_start_world()
        builder.call("session.shutdown")
        self.assertEqual(self.editors[-1].wait(), 0)
        project = self.directory / harness.DEFAULT_PROJECT_NAME
        client = self.connect(self.start_editor(["--headless-game-view"], project=project, renderer="vulkan"))
        client.call("scene.open", {"path": WORLD})
        self.assertEqual(self.rock_state(client), "Unloaded", "nothing but the island loads its material")
        client.call("play.start", {"lockstep": True})
        try:
            client.call("play.step", {"ticks": 2, "render": "Every"})
            self.assertEqual(self.rock_state(client), "Loaded", "the start island streamed its material")
            mirrors = client.call("stats.get")["subSceneStreaming"]["releasedMirrors"]
        finally:
            client.call("play.stop")
        self.assertEqual(self.rock_state(client), "Unloaded", "the session's end released it")
        freed = self.wait_for_stats(client, lambda result: result["subSceneStreaming"]["releasedMirrors"] > mirrors,
                                    "the released material's mirror freed")
        self.assertGreater(freed["subSceneStreaming"]["releasedMirrors"], mirrors)

    def test_a_streamed_island_is_prepared_from_its_open_tabs_unsaved_document(self) -> None:
        # M65 (ADR 0087 decision 3D): a request during play prepares the island from its open tab's document, unsaved
        # edits included, as M50's start island does.
        client = self.make_world(anchor={"Mode": "Distance", "Source": "/Boat", "LoadDistance": 10,
                                         "UnloadDistance": 15, "ActivationDelayTicks": STREAM_DELAY},
                                 keep_island_open=True)
        client.call("entity.create", {"name": "Unsaved", "scene": open_scene_id(client, ISLAND)})
        client.call("play.start", {"lockstep": True})
        try:
            client.call("entity.update", {"entity": "/Boat", "target": "play",
                                          "components": {"Transform": {"Translation": [-5, 1, 0]}}})
            client.call("play.step", {"ticks": 1, "render": "None"})
            self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Preparing")
            client.call("play.step", {"ticks": STREAM_DELAY, "render": "None"})
            self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Loaded")
            client.call("entity.get", {"entity": "/Landfall/Unsaved", "target": "play"})
            self.assertEqual(client.call("stats.get")["subSceneEntities"], ISLAND_ENTITIES + 1)
        finally:
            client.call("play.stop")

    def test_play_places_an_open_island_with_its_unsaved_edits_and_a_recording_refuses_it(self) -> None:
        client = self.make_world(anchor={"LoadOnStart": True}, keep_island_open=True)
        client.call("entity.create", {"name": "Unsaved", "scene": open_scene_id(client, ISLAND)})
        with self.assertRaises(engine_client.EngineError) as refused:
            client.call("input.record", {"action": "Start", "scene": WORLD})
        self.assert_engine_error(refused.exception, engine_client.INVALID_STATE)
        client.call("play.start", {"lockstep": True})
        try:
            client.call("entity.get", {"entity": "/Landfall/Unsaved", "target": "play"})
            self.assertEqual(client.call("play.state")["subScenes"][0]["state"], "Loaded")
        finally:
            client.call("play.stop")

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

    def test_the_world_context_draws_the_island_in_the_scene_view_and_picks_it_as_its_anchor(self) -> None:
        if not self.require_gpu():
            return
        client = self.make_world(renderer="vulkan")
        client.call("viewport.camera", {"position": [0, 4, 14], "target": [0, 0, 0]})
        alone = self.wait_for_scene_view(client, lambda view: view["dynamicItems"] == 1, "the world's Boat alone")
        self.assertEqual(alone["staticItems"], 0)
        options = client.call("viewport.setOptions", {"worldContext": WORLD})
        self.assertEqual(options["worldContext"], WORLD)
        # The island's Gull draws as a dynamic item, its Quay's Ground and Pier as static ones by reference.
        context = self.wait_for_scene_view(client, lambda view: view["dynamicItems"] == 2, "the island's Gull")
        self.assertEqual(context["staticItems"], 2)
        # viewport.pick through the context: the island's Ground, at the view's centre, is Landfall's.
        size = client.call("viewport.pick", {"x": 0, "y": 0, "view": "scene"})
        picked = client.call("viewport.pick", {"x": size["width"] // 2, "y": size["height"] // 2, "view": "scene"})
        self.assertTrue(picked["raycast"]["hit"])
        self.assertEqual(picked["raycast"]["entity"]["name"], "Landfall")
        client.call("viewport.setOptions", {"worldContext": ""})
        self.wait_for_scene_view(client, lambda view: view["dynamicItems"] == 1 and view["staticItems"] == 0,
                                 "the world alone again")
        self.assertFalse(client.call("viewport.pick", {"x": size["width"] // 2, "y": size["height"] // 2,
                                                       "view": "scene"})["raycast"]["hit"])

    def test_the_three_codes_through_project_validate(self) -> None:
        client = self.make_world(anchor={"Mode": "Distance"})
        # The island holds a primary camera (demoted at placement) and a SubScene (nested, left out).
        client.call("scene.open", {"path": ISLAND, "keepOpen": True})
        client.call("edit.batch", {"label": "Island settings", "ops": [
            {"method": "entity.create", "params": {"name": "Lookout", "components": {"Camera": {"Primary": True}}}},
            {"method": "entity.create", "params": {"name": "Inner", "components": {"SubScene": {"Scene": ISLAND}}}},
        ]})
        client.call("scene.save")
        client.call("scene.activate", {"scene": open_scene_id(client, WORLD)})
        diagnostics = client.call("project.validate")["diagnostics"]
        found = {(diagnostic["code"], diagnostic["file"], diagnostic["severity"]) for diagnostic in diagnostics
                 if diagnostic["code"].startswith("SUBSCENE_")}
        self.assertEqual(found, {("SUBSCENE_INVALID", WORLD, "Warning"), ("SUBSCENE_NESTED", ISLAND, "Error"),
                                 ("SUBSCENE_SETTINGS_IGNORED", ISLAND, "Warning")})

    def test_project_validate_reads_an_island_with_the_world_that_names_it(self) -> None:
        # ADR 0079 decision 1 item 2 (Skerries' S06): the island's Lookout names the world's Boat by a script field, its
        # Speaker plays a spatial source and it has no camera. Read with the world, whose primary camera is its view and
        # listener, it reports neither SCENE_NO_PRIMARY_CAMERA nor AUDIO_NO_LISTENER, and the Lookout's reference is not
        # dangling. First the world is the active scene and the island another tab, as in S06, where only the Stray's
        # reference, which names no entity of either scene, is reported, not fixable there; then, with the island
        # active, the fix clears it alone. Each call reads the scenes afresh: with the world's anchor gone the island is
        # a scene on its own again and reports all three.
        client = self.make_world()
        boat = client.call("entity.get", {"entity": "/Boat"})["entity"]["id"]
        client.call("script.write", {"path": LOOKOUT, "source": LOOKOUT_SOURCE})
        client.call("scene.open", {"path": ISLAND, "keepOpen": True})
        created = client.call("edit.batch", {"label": "Island references", "ops": [
            {"method": "entity.create", "params": {"name": "Lookout", "components": {
                "Script": {"Scripts": [{"Script": LOOKOUT, "Fields": {"Target": boat}}]}}}},
            {"method": "entity.create", "params": {"name": "Stray", "components": {
                "Script": {"Scripts": [{"Script": LOOKOUT, "Fields": {"Target": STRAY_TARGET}}]}}}},
            {"method": "entity.create", "params": {"name": "Speaker", "components": {
                "AudioSource": {"Spatial": True}}}},
        ]})
        lookout, stray, speaker = (result["entity"]["id"] for result in created["results"])
        client.call("scene.save")
        target = "Scripts[0].Fields.Target"
        client.call("scene.activate", {"scene": open_scene_id(client, WORLD)})
        from_world = client.call("project.validate")
        self.assertEqual(island_findings(from_world), {("ENTITY_DANGLING_REFERENCE", stray, target)})
        self.assertEqual([diagnostic["autoFixable"] for diagnostic in from_world["diagnostics"]
                          if diagnostic.get("file") == ISLAND and diagnostic["code"] == "ENTITY_DANGLING_REFERENCE"],
                         [False])
        client.call("scene.activate", {"scene": open_scene_id(client, ISLAND)})
        fixed = client.call("project.validate", {"fix": ["ENTITY_DANGLING_REFERENCE"]})
        self.assertEqual(len(fixed["fixed"]), 1)
        self.assertEqual(island_findings(fixed), set())

        def target_of(path: str) -> Any:
            script = client.call("entity.get", {"entity": path})["entity"]["components"]["Script"]
            return script["Scripts"][0]["Fields"].get("Target")

        self.assertEqual(target_of("/Lookout"), boat)
        self.assertIsNone(target_of("/Stray"))
        client.call("scene.save")
        client.call("scene.activate", {"scene": open_scene_id(client, WORLD)})
        client.call("entity.destroy", {"entities": ["/Landfall"]})
        client.call("scene.save")
        self.assertEqual(island_findings(client.call("project.validate")), {
            ("SCENE_NO_PRIMARY_CAMERA", "", "Primary"), ("AUDIO_NO_LISTENER", speaker, ""),
            ("ENTITY_DANGLING_REFERENCE", lookout, target)})

    def test_a_pruned_export_packages_the_island_its_world_names(self) -> None:
        client = self.make_world(anchor={"LoadOnStart": True})
        client.call("project.setSettings", {"patch": {"StartScene": WORLD, "Export": {
            "BuildScenes": [WORLD], "PruneUnreferenced": True}}})
        report = client.call("project.export", {"config": automation_config()})
        packaged = {entry["path"]: entry for entry in report["reachability"]["gameAssets"]}
        self.assertIn(ISLAND, packaged)
        self.assertEqual((packaged[ISLAND]["reason"], packaged[ISLAND]["from"]), ("Dependency", WORLD))
        # Excluded, the island a build scene's anchor names refuses the export.
        client.call("project.setSettings", {"patch": {"Export": {"Exclude": [ISLAND]}}})
        with self.assertRaises(engine_client.EngineError):
            client.call("project.export", {"config": automation_config()})


if __name__ == "__main__":
    unittest.main()
