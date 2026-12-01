"""Terrain through automation (Docs/Decisions/0037-m26-contract.md decisions 20 and 23; Roadmap M26's terrain with
sculpt and paint tools): asset.create makes a flat heightfield, terrain.importHeightmap converts a 16-bit PNG or RAW
heightmap, and terrain.edit, the terrain tools' one action, sculpts and paints with a stroke whose bytes equal the
editor's and which one undo restores; viewport.pick and scene.raycast hit the surface a terrain draws.

M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3M): terrain.edit's Hole and Fill cut and close the
heightfield by the hole rule, its source written as version 2 while it holds a hole; a paint of a layer from 4 makes
SplatMap2, the eight weights of a texel summing to 255 over the two maps; physics.bodyInfo's groundSurface and
physics.vehicleInfo's wheel surfaces name the terrain layer of the cell underfoot; stats.get counts the terrain's chunks
and its shadow chunks and draws; project.validate reports TERRAIN_LAYER_UNWEIGHTED and TERRAIN_SURFACE_UNUSED."""

from __future__ import annotations

import struct
import time
import unittest
from collections.abc import Callable
from pathlib import Path
from typing import Any

from harness import AutomationTestCase, engine_client, read_json
from test_environment import png_pixels

# How long a rendering editor's Scene view may take to report what a stats case waits for.
FRAME_WAIT_SECONDS = 30.0


def ramp_raw(side: int) -> bytes:
    """A RAW heightmap of `side` x `side` little-endian 16-bit samples rising along +X."""
    return b"".join(struct.pack("<H", (x * 65535) // (side - 1)) for _ in range(side) for x in range(side))


def import_heightmap(client: engine_client.EngineClient, root: Path, name: str, raw: bytes) -> dict[str, Any]:
    """Writes `raw` as Heightmaps/<name>.raw and converts it into Assets/Terrain/<name>.heightfield."""
    (root / "Heightmaps").mkdir(exist_ok=True)
    (root / "Heightmaps" / f"{name}.raw").write_bytes(raw)
    return client.call("terrain.importHeightmap",
                       {"source": f"Heightmaps/{name}.raw", "path": f"Assets/Terrain/{name}.heightfield"})


def heightfield_source(side: int, samples: bytes) -> bytes:
    """A .heightfield source: the "EHFD" header with version 1, then the resolution and the samples."""
    return b"EHFD" + struct.pack("<II", 1, side) + samples


def terrain_of(client: engine_client.EngineClient, path: str = "/Terrain") -> dict[str, Any]:
    """The Terrain component of the entity at `path`."""
    entity = client.call("entity.get", {"entity": path, "components": ["Terrain"]})["entity"]
    return entity["components"]["Terrain"]


def holed_source(side: int, samples: bytes, holes: list[int]) -> bytes:
    """A version 2 .heightfield source (M54): version 1's, then the count of hole samples and the side^2 hole bits,
    sample i = x + side * z at bit i % 8 of byte i // 8."""
    bits = bytearray((side * side + 7) // 8)
    for index in holes:
        bits[index // 8] |= 1 << (index % 8)
    return b"EHFD" + struct.pack("<II", 2, side) + samples + struct.pack("<I", len(holes)) + bytes(bits)


def splat_weights(path: Path, second: Path) -> list[tuple[int, ...]]:
    """Each texel's eight layer weights, row-major: the RGBA of `path` (layers 0 to 3), then of `second` (4 to 7)."""
    width, height, first = png_pixels(path)
    second_width, second_height, pixels = png_pixels(second)
    assert (second_width, second_height) == (width, height), f"{second} is not {width} x {height}"
    return [tuple(first[texel * 4:texel * 4 + 4]) + tuple(pixels[texel * 4:texel * 4 + 4])
            for texel in range(width * height)]


def scene_view(client: engine_client.EngineClient) -> dict[str, Any]:
    """stats.get's entry of the view named "scene"."""
    return next(view for view in client.call("stats.get")["views"] if view["name"] == "scene")


class TerrainTests(AutomationTestCase):
    def test_asset_create_makes_a_flat_heightfield_that_takes_no_values(self) -> None:
        # Decision 20: asset.create {type: "Heightfield"}, the content browser's create entry, writes a flat 129 x 129
        # heightfield; its samples come from terrain.importHeightmap and terrain.edit, so it takes no values. One undo
        # removes it.
        client, root = self.open_editor_with_scene()
        created = client.call("asset.create", {"type": "Heightfield", "path": "Assets/Terrain/Ground.heightfield"})
        self.assertEqual(created["asset"]["type"], "Heightfield")
        ground = root / "Assets" / "Terrain" / "Ground.heightfield"
        self.assertEqual(ground.read_bytes(), heightfield_source(129, bytes(129 * 129 * 2)))
        with self.assertRaises(engine_client.EngineError) as refused:
            client.call("asset.create", {"type": "Heightfield", "path": "Assets/Terrain/Hill.heightfield",
                                         "values": {"Resolution": 33}})
        self.assert_engine_error(refused.exception, engine_client.INVALID_PARAMS, "InvalidArgument")
        self.assertEqual(refused.exception.data["location"]["pointer"], "/values")
        self.assertFalse((root / "Assets" / "Terrain" / "Hill.heightfield").exists())
        client.call("edit.undo")
        self.assertFalse(ground.exists())

    def test_a_raw_heightmap_imports_as_a_heightfield(self) -> None:
        # Decision 20: a square RAW of 16-bit samples, at most 1025 a side, becomes a .heightfield bit for bit. Its
        # source here is a native absolute path outside the project, which terrain.importHeightmap reads read-only, as
        # asset.import reads one (decision 31, Architecture §13.2), and the files it writes are recorded in provenance
        # under the request that carries the source, as asset.import's are.
        client, root = self.open_editor_with_scene()
        downloads = self.directory / "Downloads"
        downloads.mkdir()
        source = downloads / "Ramp.raw"
        source.write_bytes(ramp_raw(33))
        response = client.request("terrain.importHeightmap",
                                  {"source": str(source), "path": "Assets/Terrain/Ramp.heightfield"}, transcript_line=7)
        self.assertIn("result", response, response)
        self.assertEqual(response["result"]["resolution"], 33)
        self.assertEqual(response["result"]["asset"]["type"], "Heightfield")
        self.assertEqual((root / "Assets" / "Terrain" / "Ramp.heightfield").read_bytes(),
                         heightfield_source(33, ramp_raw(33)))
        self.assertEqual(source.read_bytes(), ramp_raw(33))
        entries = {entry["Path"]: entry for entry in read_json(root / "Automation" / "Provenance.json")["Entries"]}
        for path in ("Assets/Terrain/Ramp.heightfield", "Assets/Terrain/Ramp.heightfield.meta"):
            entry = entries[path]
            self.assertEqual((entry["Method"], entry["RequestId"], entry["TranscriptLine"]),
                             ("terrain.importHeightmap", response["id"], 7), path)
        with self.assertRaises(engine_client.EngineError) as refused:
            import_heightmap(client, root, "Odd", ramp_raw(33)[:-2])
        self.assert_engine_error(refused.exception, engine_client.INVALID_PARAMS, "InvalidArgument")

    def test_a_stroke_rewrites_the_heightfield_and_one_undo_restores_it(self) -> None:
        # Decision 23: terrain.edit applies one stroke through EditTerrain, the editor tools' one call, rewriting the
        # heightfield's source, recorded in provenance under its request; the same stroke twice from the same bytes
        # gives the same bytes, and undo restores them.
        client, root = self.open_editor_with_scene()
        import_heightmap(client, root, "Flat", bytes(33 * 33 * 2))
        client.call("entity.create", {"name": "Terrain", "components": {
            "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield", "Size": [32, 32]}}})
        source = root / "Assets" / "Terrain" / "Flat.heightfield"
        before = source.read_bytes()
        stroke = {"entity": "/Terrain", "tool": "Raise", "points": [[16, 0, 16], [18, 0, 16]], "radius": 4,
                  "strength": 0.5}
        response = client.request("terrain.edit", stroke, transcript_line=9)
        self.assertIn("result", response, response)
        edited = response["result"]
        self.assertEqual(edited["path"], "Assets/Terrain/Flat.heightfield")
        self.assertGreater(edited["changed"], 0)
        entries = {entry["Path"]: entry for entry in read_json(root / "Automation" / "Provenance.json")["Entries"]}
        entry = entries["Assets/Terrain/Flat.heightfield"]
        self.assertEqual((entry["Method"], entry["RequestId"], entry["TranscriptLine"]),
                         ("terrain.edit", response["id"], 9))
        after = source.read_bytes()
        self.assertNotEqual(after, before)
        client.call("edit.undo")
        self.assertEqual(source.read_bytes(), before)
        client.call("terrain.edit", stroke)
        self.assertEqual(source.read_bytes(), after)

    def test_viewport_pick_and_scene_raycast_hit_the_terrain_a_pixel_shows(self) -> None:
        # W26.2's review (ADR 0037): the CPU visual queries test terrains on the triangles the renderer draws and the
        # collider shapes, so a pixel that shows a terrain reports it, as the editor's click selects it, and a mesh
        # buried below the surface is not what the pixel shows.
        client, root = self.open_editor_with_scene()
        import_heightmap(client, root, "Flat", bytes(17 * 17 * 2))
        client.call("entity.create", {"name": "Terrain", "components": {
            "Transform": {"Translation": [-8, 0, -8]},
            "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield", "Size": [16, 16]}}})
        client.call("entity.create", {"name": "Rock", "components": {
            "Transform": {"Translation": [0, -1, 0]}, "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}})
        # A camera 10 m above the origin looking straight down (-90 degrees about X).
        client.call("entity.create", {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 10, 0], "Rotation": [-0.70710678, 0, 0, 0.70710678]},
            "Camera": {"Primary": True}}})
        hit = client.call("scene.raycast", {"origin": [0.5, 10, 0.25], "direction": [0, -1, 0], "maxDistance": 100})
        self.assertTrue(hit["hit"])
        self.assertEqual(hit["entity"]["name"], "Terrain")
        self.assertAlmostEqual(hit["distance"], 10, places=5)
        for actual, expected in zip(hit["position"], [0.5, 0, 0.25]):
            self.assertAlmostEqual(actual, expected, places=5)
        for actual, expected in zip(hit["normal"], [0, 1, 0]):
            self.assertAlmostEqual(actual, expected, places=5)
        self.assertEqual(hit["submesh"], 0)
        picked = client.call("viewport.pick", {"view": "game", "x": 320, "y": 180})["raycast"]
        self.assertTrue(picked["hit"])
        self.assertEqual(picked["entity"]["name"], "Terrain")
        self.assertAlmostEqual(picked["position"][1], 0, places=5)
        # Past the terrain's edge the ray reaches nothing.
        self.assertFalse(client.call("scene.raycast", {"origin": [8.5, 10, 0], "direction": [0, -1, 0],
                                                       "maxDistance": 100})["hit"])

    def test_painting_makes_a_linear_uncompressed_splat_map(self) -> None:
        # Decisions 20 and 23: the first paint of a terrain without a splat map makes one beside its heightfield,
        # named after the terrain's entity, imported as a data texture (Usage Linear and Compression None, so its
        # painted bytes are sampled as they are), and assigns it in the same undoable edit. A second terrain on the
        # same heightfield gets a splat map of its own and leaves the first one's bytes alone.
        client, root = self.open_editor_with_scene()
        import_heightmap(client, root, "Flat", bytes(17 * 17 * 2))
        ids: dict[str, str] = {}
        for name in ("Terrain", "Other"):
            created = client.call("entity.create", {"name": name, "components": {
                "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield"}}})
            ids[name] = created["entity"]["id"]
        stroke = {"tool": "Paint", "layer": 1, "points": [[8, 0, 8]], "radius": 6}
        splat_maps = []
        for name in ("Terrain", "Other"):
            painted = client.call("terrain.edit", {"entity": f"/{name}", **stroke})
            self.assertTrue(painted["createdSplatMap"])
            self.assertEqual(painted["path"], f"Assets/Terrain/Flat.{ids[name]}.splat.png")
            settings = client.call("asset.getImportSettings", {"asset": painted["path"]})["settings"]
            self.assertEqual(settings["Usage"], "Linear")
            self.assertEqual(settings["Compression"], "None")
            self.assertIsNotNone(terrain_of(client, f"/{name}")["SplatMap"])
            splat_maps.append((root / painted["path"], (root / painted["path"]).read_bytes()))
        self.assertNotEqual(splat_maps[0][0], splat_maps[1][0])
        self.assertEqual(splat_maps[0][0].read_bytes(), splat_maps[0][1])
        client.call("edit.undo")
        self.assertIsNone(terrain_of(client, "/Other")["SplatMap"])
        self.assertIsNotNone(terrain_of(client)["SplatMap"])
        client.call("edit.undo")
        self.assertIsNone(terrain_of(client)["SplatMap"])

    def test_hole_and_fill_cut_and_close_the_heightfield_one_undo_each(self) -> None:
        # M54 decision 3C: each dab of Hole marks, and of Fill clears, every sample strictly within the radius, whatever
        # the strength (here 1 m samples and a 2.5 m radius round sample (16, 16): the 21 samples whose squared distance
        # is at most 5); the heightfield's source is written as version 2 while it holds a hole and as version 1, byte
        # for byte its first bytes, once the last hole is filled. Each stroke is one "Sculpt Terrain" undo step. The
        # brush's strokes queue this same terrain.edit ("TerrainMethods: terrain.edit's Hole, Fill and eight-layer Paint
        # write the bytes the editor's brush writes").
        client, root = self.open_editor_with_scene()
        flat = bytes(33 * 33 * 2)
        import_heightmap(client, root, "Flat", flat)
        client.call("entity.create", {"name": "Terrain", "components": {
            "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield", "Size": [32, 32]}, "TerrainCollider": {}}})
        source = root / "Assets" / "Terrain" / "Flat.heightfield"
        self.assertEqual(source.read_bytes(), heightfield_source(33, flat))
        holes = [x + 33 * z for z in range(33) for x in range(33) if (x - 16) ** 2 + (z - 16) ** 2 < 6.25]
        self.assertEqual(len(holes), 21)
        stroke = {"entity": "/Terrain", "points": [[16, 0, 16]], "radius": 2.5, "strength": 0.25}
        cut = client.call("terrain.edit", {**stroke, "tool": "Hole"})
        self.assertEqual(cut["path"], "Assets/Terrain/Flat.heightfield")
        self.assertEqual(cut["changed"], 21)
        self.assertEqual(source.read_bytes(), holed_source(33, flat, holes))
        # The hole has no surface: a ray through it passes, one beside it hits the terrain.
        self.assertFalse(client.call("scene.raycast", {"origin": [16.25, 10, 16.5], "direction": [0, -1, 0],
                                                       "maxDistance": 100})["hit"])
        self.assertTrue(client.call("scene.raycast", {"origin": [24.5, 10, 16.5], "direction": [0, -1, 0],
                                                      "maxDistance": 100})["hit"])
        filled = client.call("terrain.edit", {**stroke, "tool": "Fill"})
        self.assertEqual(filled["changed"], 21)
        self.assertEqual(source.read_bytes(), heightfield_source(33, flat))
        client.call("edit.undo")
        self.assertEqual(source.read_bytes(), holed_source(33, flat, holes))
        client.call("edit.undo")
        self.assertEqual(source.read_bytes(), heightfield_source(33, flat))

    def test_painting_layers_four_to_seven_makes_the_second_splat_map(self) -> None:
        # M54 decision 3G: the first paint of a layer from 4 on a terrain without SplatMap2 makes
        # <stem>.<entity id>.splat2.png at the first map's size (here with the first map, which the terrain lacked too),
        # a data texture assigned in the same step; the result names it in splatMap2 with createdSplatMap2. Every
        # texel's eight weights over the two maps sum to 255. A later paint of a layer below 4 rewrites both maps (the
        # other seven layers scale), and one undo each restores them.
        client, root = self.open_editor_with_scene()
        import_heightmap(client, root, "Flat", bytes(17 * 17 * 2))
        layers = [{"Tint": [0.3, 0.5, 0.2]}, {}, {}, {}, {}, {"Tint": [0.5, 0.48, 0.45]}]
        created = client.call("entity.create", {"name": "Terrain", "components": {
            "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield", "Size": [16, 16], "Layers": layers}}})
        entity_id = created["entity"]["id"]
        stroke = {"entity": "/Terrain", "tool": "Paint", "points": [[8, 0, 8]], "radius": 6, "strength": 1}
        painted = client.call("terrain.edit", {**stroke, "layer": 5})
        self.assertTrue(painted["createdSplatMap"])
        self.assertTrue(painted["createdSplatMap2"])
        self.assertEqual(painted["path"], f"Assets/Terrain/Flat.{entity_id}.splat.png")
        self.assertEqual(painted["splatMap2"], f"Assets/Terrain/Flat.{entity_id}.splat2.png")
        for path in (painted["path"], painted["splatMap2"]):
            settings = client.call("asset.getImportSettings", {"asset": path})["settings"]
            self.assertEqual((settings["Usage"], settings["Compression"]), ("Linear", "None"), path)
        terrain = terrain_of(client)
        self.assertIsNotNone(terrain["SplatMap"])
        self.assertIsNotNone(terrain["SplatMap2"])
        first, second = root / painted["path"], root / painted["splatMap2"]
        weights = splat_weights(first, second)
        self.assertEqual(len(weights), 16 * 16)
        self.assertTrue(all(sum(texel) == 255 for texel in weights))
        centre = weights[8 * 16 + 8]
        self.assertGreater(centre[5], 200, centre)
        painted_bytes = (first.read_bytes(), second.read_bytes())

        repainted = client.call("terrain.edit", {**stroke, "layer": 2, "strength": 0.5})
        self.assertFalse(repainted["createdSplatMap"])
        self.assertFalse(repainted["createdSplatMap2"])
        self.assertEqual(repainted["splatMap2"], painted["splatMap2"])
        weights = splat_weights(first, second)
        self.assertTrue(all(sum(texel) == 255 for texel in weights))
        centre = weights[8 * 16 + 8]
        self.assertGreater(centre[2], 0, centre)
        self.assertLess(centre[5], 255, centre)

        client.call("edit.undo")
        self.assertEqual((first.read_bytes(), second.read_bytes()), painted_bytes)
        client.call("edit.undo")
        terrain = terrain_of(client)
        self.assertIsNone(terrain["SplatMap"])
        self.assertIsNone(terrain["SplatMap2"])

    def test_body_and_vehicle_info_name_the_terrain_layer_underfoot(self) -> None:
        # M54 decisions 3H and 3J: on a TerrainCollider whose layers name a surface, physics.bodyInfo's groundSurface
        # and each physics.vehicleInfo wheel's surface name the layer of the cell underfoot ({layer, name}, layer
        # 0-based as terrain.edit's, name empty for an unnamed layer), null in the air or off a terrain.
        client, root = self.open_editor_with_scene()
        import_heightmap(client, root, "Flat", bytes(33 * 33 * 2))
        wheels = {"FL": [-0.9, -0.5, -1.4], "FR": [0.9, -0.5, -1.4], "RL": [-0.9, -0.5, 1.4], "RR": [0.9, -0.5, 1.4]}
        ops = [
            {"method": "entity.create", "params": {"name": "Island", "components": {
                "Transform": {"Translation": [-16, 0, -16]},
                "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield", "Size": [32, 32],
                            "Layers": [{}, {"Surface": "rock", "Friction": 1.0}]},
                "TerrainCollider": {}}}},
            {"method": "entity.create", "params": {"name": "Walker", "components": {
                "Transform": {"Translation": [8, 0.02, -8]}, "CharacterController": {}}}},
            {"method": "entity.create", "params": {"name": "Climber", "components": {
                "Transform": {"Translation": [-8, 0.02, -8]}, "CharacterController": {}}}},
            {"method": "entity.create", "params": {"name": "Jumper", "components": {
                "Transform": {"Translation": [0, 30, 10]}, "CharacterController": {}}}},
            {"method": "entity.create", "params": {"name": "Buggy", "components": {
                "Transform": {"Translation": [8, 1, 8]}, "RigidBody": {"Type": "Dynamic", "Mass": 1200},
                "BoxCollider": {"HalfExtents": [0.9, 0.25, 2]}}}},
        ]
        for name, position in wheels.items():
            ops.append({"method": "entity.create", "params": {"name": name, "parent": "/Buggy", "components": {
                "Transform": {"Translation": position}, "VehicleWheel": {"Radius": 0.4, "Width": 0.3}}}})
        ops.append({"method": "entity.update", "params": {"entity": "/Buggy", "components": {"WheeledVehicle": {
            "Brake": 1, "Differentials": [{"LeftWheel": "/Buggy/RL", "RightWheel": "/Buggy/RR"}]}}}})
        client.call("edit.batch", {"label": "Terrain layers", "ops": ops})
        # The rock covers the half x > 0, where the Walker and the Buggy stand; the Climber stands on layer 0.
        client.call("terrain.edit", {"entity": "/Island", "tool": "Paint", "layer": 1, "radius": 3, "strength": 1,
                                     "points": [[x, 0, z] for x in range(2, 16, 2) for z in range(-14, 16, 2)]})

        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 60, "render": "none"})
        walker = client.call("physics.bodyInfo", {"entity": "/Walker"})
        self.assertTrue(walker["grounded"])
        self.assertEqual(walker["groundCollider"]["path"], "/Island")
        self.assertEqual(walker["groundSurface"], {"layer": 1, "name": "rock"})
        climber = client.call("physics.bodyInfo", {"entity": "/Climber"})
        self.assertEqual(climber["groundSurface"], {"layer": 0, "name": ""})
        jumper = client.call("physics.bodyInfo", {"entity": "/Jumper"})
        self.assertFalse(jumper["grounded"])
        self.assertIsNone(jumper["groundSurface"])
        self.assertIsNone(client.call("physics.bodyInfo", {"entity": "/Buggy"})["groundSurface"])
        info = client.call("physics.vehicleInfo", {"entity": "/Buggy"})
        for wheel in info["wheels"]:
            self.assertTrue(wheel["touching"], wheel)
            self.assertEqual(wheel["collider"]["name"], "Island")
            self.assertEqual(wheel["surface"], {"layer": 1, "name": "rock"})
        client.call("play.stop")

    def test_stats_count_the_terrain_chunks_and_their_shadow_draws(self) -> None:
        # M54 decision 3J: stats.get's view summary counts the terrain's chunks the view drew (terrainChunks), the
        # chunks its shadow maps took (terrainShadowChunks) and their instanced draws (terrainShadowDraws), one a chunk
        # mesh a face at most; a terrain without CastShadows casts none.
        if not self.require_gpu():
            return
        client, root = self.open_editor_with_scene(renderer="vulkan")
        client.call("asset.create", {"type": "Heightfield", "path": "Assets/Terrain/Hills.heightfield"})
        client.call("entity.create", {"name": "Hills", "components": {
            "Terrain": {"Heightfield": "Assets/Terrain/Hills.heightfield", "Size": [64, 64], "HeightScale": 12}}})
        client.call("terrain.edit", {"entity": "/Hills", "tool": "Raise", "points": [[32, 0, 32]] * 6, "radius": 10,
                                     "strength": 1})
        client.call("entity.create", {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-30, 40, 0]}, "DirectionalLight": {"Intensity": 2, "CastShadows": True}}})
        client.call("viewport.camera", {"position": [32, 40, -30], "target": [32, 0, 32]})
        cast = self.wait_for_scene_view(
            client, lambda view: view["terrainChunks"] > 0 and view["terrainShadowChunks"] > 0,
            "the terrain's chunks and shadow chunks")
        self.assertGreater(cast["terrainShadowDraws"], 0)
        self.assertLessEqual(cast["terrainShadowDraws"], cast["terrainShadowChunks"])
        self.assertIn("TerrainShadows", [entry["name"] for entry in cast["passes"]])

        client.call("entity.update", {"entity": "/Hills", "components": {"Terrain": {"CastShadows": False}}})
        bare = self.wait_for_scene_view(
            client, lambda view: view["terrainShadowChunks"] == 0 and view["terrainChunks"] > 0,
            "the terrain drawn without its shadow chunks")
        self.assertEqual(bare["terrainShadowDraws"], 0)

    def test_validate_reports_unweighted_layers_and_unused_surfaces(self) -> None:
        # M54 decision 3K: TERRAIN_LAYER_UNWEIGHTED for layers past the fourth without a SplatMap2, which alone weighs
        # them; TERRAIN_SURFACE_UNUSED for a layer surface on a terrain whose entity has no TerrainCollider.
        client, root = self.open_editor_with_scene()
        import_heightmap(client, root, "Flat", bytes(17 * 17 * 2))
        six = client.call("entity.create", {"name": "Six", "components": {
            "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield", "Layers": [{}, {}, {}, {}, {}, {}]},
            "TerrainCollider": {}}})["entity"]["id"]
        named = client.call("entity.create", {"name": "Named", "components": {
            "Terrain": {"Heightfield": "Assets/Terrain/Flat.heightfield",
                        "Layers": [{}, {"Surface": "sand"}]}}})["entity"]["id"]
        report = client.call("project.validate", {"scope": "scene"})
        found = {(item["code"], item["entity"]) for item in report["diagnostics"]
                 if item["code"].startswith("TERRAIN_")}
        self.assertEqual(found, {("TERRAIN_LAYER_UNWEIGHTED", six), ("TERRAIN_SURFACE_UNUSED", named)}, report)
        for item in report["diagnostics"]:
            if item["code"] in ("TERRAIN_LAYER_UNWEIGHTED", "TERRAIN_SURFACE_UNUSED"):
                self.assertEqual(item["severity"], "Warning")
                self.assertFalse(item["autoFixable"])

        # A TerrainCollider makes the surface usable, and painting a sixth layer makes the SplatMap2 that weighs it.
        client.call("entity.update", {"entity": "/Named", "components": {"TerrainCollider": {}}})
        client.call("terrain.edit", {"entity": "/Six", "tool": "Paint", "layer": 5, "points": [[8, 0, 8]], "radius": 4})
        report = client.call("project.validate", {"scope": "scene"})
        self.assertEqual([item for item in report["diagnostics"] if item["code"].startswith("TERRAIN_")], [], report)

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


if __name__ == "__main__":
    unittest.main()
