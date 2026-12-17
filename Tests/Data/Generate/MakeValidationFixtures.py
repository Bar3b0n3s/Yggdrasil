#!/usr/bin/env python3
"""Generate the project-validation fixtures and the settings observation project (ADR 0022 decisions 11 and 12).

Two output roots, each owned whole by this generator (a file it does not write is reported as extra and, without
--check, removed):
- Tests/Data/Validation/<Name>/: `Project/` (a complete mini project: the .eproj, a .luaurc when it has scripts,
  Assets/) and `Expected.json` ({"Format": "ValidationFixture", "Version": 1, "Scope": "Project", "Codes",
  "TestComponents", "Expand", "NonCanonical"}). <Name> is a code of ProjectValidator::GetCodes, whose Codes contain it,
  or <CODE>.<Variant>, a further fixture of that code for another path that reports it (<CODE>.2D: the 2D world's
  composition, Docs/Decisions/0032-m21-contract.md decision 12; <CODE>.Tilemap: a tilemap's palette sheets, its decision
  23), or Clean, the baseline (a primary camera with the audio listener, and a sun) that reports nothing. Every fixture
  starts from that baseline, so incidental codes stay out; Codes lists every code the project reports, sorted.
- Tests/Data/SettingsObservation/Project/: the files Tests/Data/Project/AllSettings.eproj names (Assets/Icon.png, the
  start, build and suite scenes, the suite script and its replay) and a module whose Assets.Load path is computed (for
  Export.PruneUnreferenced), opened by "ProjectSettings: every AllSettings.eproj value is observed by its consumer"
  together with that .eproj.

Special cases (also in Tests/Data/Validation/README.md, which this generator writes):
- COMPONENT_MISSING_REQUIREMENT and ENTITY_DANGLING_REFERENCE use the test components ValidatorTarget (an EntityRef
  field) and ValidatorFollower (requires ValidatorTarget), registered when TestComponents is true: every built-in
  Requires is Transform, which every entity has, and no user-facing built-in component has an EntityRef field.
- PATH_CASE_MISMATCH pairs Grey.png with grey.png.meta. The two names differ in more than letter case, so git checks
  both out on every file system, and the scan reports the meta whose name matches its source only ignoring case,
  whether the file system is case-sensitive or not.
- PHYSICS_LIMIT_EXCEEDED, PHYSICS_LIMIT_EXCEEDED.2D and RENDER_LIGHT_LIMIT_EXCEEDED name an entity in Expand
  ({"Path", "Entity", "Count"}): the test repeats it until the scene holds Count of it, so no multi-megabyte scene is
  committed.
- NonCanonical lists project-relative paths that are deliberately not canonical JSON (ASSET_IMPORT_FAILED's unreadable
  .meta); the authored-files test exempts exactly those.
- ASSET_MISSING.Tilemap and ASSET_TYPE_MISMATCH.Tilemap name a sprite sheet from a tilemap's palette. Sheets have no
  placeholder, so the asset manager logs nothing for them and only the validator reports them; the test declares no
  Error entry for those two codes there.
- ANIMATION_NO_ANIMATOR, ANIMATION_SKELETON_MISMATCH, ANIMATION_ATTACHMENT_INVALID and ANIMATION_IK_INVALID reference
  the meshes and skeletons of generated skinned glTF files (GltfImporter version 3) by their sub-asset handles,
  Hash64(the .meta's handle, the sub-asset key), so their .meta files fix the handles.
- ASSET_LOD_INVALID imports Tests/Data/Assets/Gltf/LodMismatch.gltf (MakeGltfFixtures.py) with its .meta's Lods
  FromGltf: of its Crate_LOD<n> levels, Crate_LOD2's submeshes differ from level 0's, Crate_LOD3's material differs and
  Crate_LOD5 leaves a gap, so those three are dropped (M46, Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md
  decision 3I).
- SUBSCENE_NESTED and SUBSCENE_SETTINGS_IGNORED name other scenes of their project (M50,
  Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3I): the main scene is a world whose SubScene names
  an island scene (Assets/Scenes/Island.scene) or the main scene itself, and the codes are reported on the island's
  entities.
- FOLIAGE_INVALID and FOLIAGE_OFF_TERRAIN copy the generated foliage instances and heightfield of
  Tests/Data/Assets/Foliage (MakeFoliageFixtures.py): Meadow.foliage under a Foliage that gives its layer 0 a mesh,
  layer 1 none and defines no layer 2, and Stranded.foliage over Raised.heightfield, whose raised half strands two of
  layer 0's instances (M49, Docs/Decisions/0068-m49-scatter.md decision 3I).
- GRAPH_INVALID and GRAPH_UNREACHABLE_NODE hold a .graph source (a Script asset whose importer is Graph,
  Docs/Decisions/0035-m24-contract.md decision 5), which the validator reads itself; a graph reported GRAPH_INVALID is
  never also ASSET_IMPORT_FAILED for the same cause.

Scenes, metas and project files are written in the canonical JsonWriter form; images are PNGs of stored deflate blocks,
so no zlib build changes their bytes. The glTF diagnostics fixtures and Truncated.png are byte copies of
Tests/Data/Assets files. Run from the repository root: without arguments it writes the files, `--check` compares and
writes nothing, `--json` prints a machine-readable report.

Exit codes: 0 fixtures generated or verified, 1 stale or extra files or an I/O failure, 2 usage error.
"""

from __future__ import annotations

import argparse
import base64
import binascii
import json
import math
import struct
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[3]
DATA = ROOT / "Tests" / "Data"
VALIDATION = DATA / "Validation"
OBSERVATION = DATA / "SettingsObservation" / "Project"
ASSETS = DATA / "Assets"

PROJECT_FILE = "Validation.eproj"
MAIN_SCENE = "Assets/Scenes/Main.scene"
MAIN_SCENE_HANDLE = "5ca1e00000000001"
CUBE_MESH = "0000000000000101"
PLANE_MESH = "0000000000000103"

# The registry's canonical component order (BuiltinComponents, then the validator test components).
COMPONENT_ORDER = [
    "ID", "Name", "Tags", "Relationship", "Transform", "Prefab", "PrefabLink", "Static", "SubScene", "MeshRenderer",
    "Camera", "CameraTarget", "CameraLayers", "CameraLens", "RenderLayer", "DirectionalLight", "PointLight",
    "SpotLight", "Environment", "Sky", "PostProcess", "Text", "RigidBody",
    "BoxCollider", "SphereCollider", "CapsuleCollider", "MeshCollider", "CharacterController", "ColliderSurface",
    "MassProperties",
    "AudioSource", "AudioListener", "AudioSourceEffects", "AudioReverbZone", "AudioOccluder", "AudioRoom",
    "AudioPortal", "AudioOcclusion",
    "Script", "SpriteRenderer", "SpriteAnimator", "PixelPerfectCamera", "Light2D", "TilemapRenderer", "RigidBody2D",
    "BoxCollider2D", "CircleCollider2D", "PolygonCollider2D", "TilemapCollider", "UiCanvas", "UiRect", "UiRotation",
    "UiMask", "UiImage", "UiRawImage", "UiText", "UiLayout", "UiLayoutElement", "UiButton", "UiToggle", "UiSlider",
    "UiScrollView", "UiTextInput",
    "Animator", "SkinnedMesh", "BoneAttachment", "AnimatorIk", "ParticleEmitter", "ParticleLook", "Trail",
    "ParticleWorld", "IrradianceVolume", "ReflectionProbe", "PlanarReflection", "Terrain", "TerrainCollider", "Foliage",
    "MaterialParameters", "Fog", "VolumetricFog",
    "Navigation", "NavModifier", "NavLink", "NavAgent", "NavObstacle", "NavPassage", "NavAccess",
    "HingeJoint", "SliderJoint", "DistanceJoint", "FixedJoint", "PointJoint", "SwingTwistJoint", "ConeJoint",
    "SixDofJoint", "PathJoint", "PulleyJoint", "GearJoint", "RackAndPinionJoint", "WheeledVehicle", "VehicleWheel",
    "RenderDistance",
    "Wind", "Water", "Buoyancy", "Decal", "DecalSet", "Weather", "Rope", "RopeRenderer", "ValidatorTarget",
    "ValidatorFollower",
]

# The registered version of each component above 1 ("ComponentVersions"); every other component is at version 1.
COMPONENT_VERSIONS = {"Prefab": 2, "PointLight": 2, "Script": 2, "PostProcess": 2, "Terrain": 2}

# ---------------------------------------------------------------------------------------------------------------------
# Canonical JSON (the JsonWriter form of Architecture §6: tabs, LF, scalar arrays on one line, final newline)
# ---------------------------------------------------------------------------------------------------------------------


def float32(value: float) -> float:
    return struct.unpack("<f", struct.pack("<f", value))[0]


def format_number(value: float | int) -> str:
    """Integers as written; a float as the shortest decimal that reads back as the same float32 (JsonWriter's form)."""
    if isinstance(value, bool):
        raise TypeError("booleans are not numbers")
    if isinstance(value, int):
        return str(value)
    if not math.isfinite(value):
        raise ValueError("non-finite number")
    single = float32(value)
    if single == int(single):
        return str(int(single))
    for digits in range(1, 10):
        text = f"{single:.{digits}g}"
        if float32(float(text)) == single:
            if "e" in text:
                raise ValueError(f"{text}: fixture floats are written without an exponent")
            return text
    raise ValueError(f"{value} has no short float32 form")


def format_scalar(value: Any) -> str:
    if value is None:
        return "null"
    if value is True:
        return "true"
    if value is False:
        return "false"
    if isinstance(value, str):
        return json.dumps(value, ensure_ascii=False)
    return format_number(value)


def write_json(value: Any, indent: int = 0) -> str:
    pad = "\t" * indent
    inner = "\t" * (indent + 1)
    if isinstance(value, dict):
        if not value:
            return "{}"
        members = [f"{inner}{json.dumps(key, ensure_ascii=False)}: {write_json(item, indent + 1)}"
                   for key, item in value.items()]
        return "{\n" + ",\n".join(members) + "\n" + pad + "}"
    if isinstance(value, list):
        if not value:
            return "[]"
        if all(not isinstance(item, (dict, list)) for item in value):
            return "[" + ", ".join(format_scalar(item) for item in value) + "]"
        return "[\n" + ",\n".join(inner + write_json(item, indent + 1) for item in value) + "\n" + pad + "]"
    return format_scalar(value)


def canonical(value: Any) -> str:
    return write_json(value) + "\n"


# ---------------------------------------------------------------------------------------------------------------------
# PNG (stored deflate blocks)
# ---------------------------------------------------------------------------------------------------------------------


def adler32(data: bytes) -> int:
    first, second = 1, 0
    for byte in data:
        first = (first + byte) % 65521
        second = (second + first) % 65521
    return (second << 16) | first


def zlib_stored(data: bytes) -> bytes:
    out = bytearray(b"\x78\x01")
    blocks = [data[index:index + 65535] for index in range(0, len(data), 65535)] or [b""]
    for index, block in enumerate(blocks):
        out.append(1 if index == len(blocks) - 1 else 0)
        out += struct.pack("<HH", len(block), len(block) ^ 0xFFFF)
        out += block
    out += struct.pack(">I", adler32(data))
    return bytes(out)


def png_chunk(kind: bytes, payload: bytes) -> bytes:
    return (struct.pack(">I", len(payload)) + kind + payload
            + struct.pack(">I", binascii.crc32(kind + payload) & 0xFFFFFFFF))


def checker_png(size: int) -> bytes:
    """A size x size 1-bit greyscale checkerboard of 32-pixel squares."""
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        row = 0
        bits = 0
        for x in range(size):
            row = (row << 1) | ((x // 32 + y // 32) % 2)
            bits += 1
            if bits == 8:
                rows.append(row)
                row = 0
                bits = 0
    header = struct.pack(">IIBBBBB", size, size, 1, 0, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header) + png_chunk(b"IDAT", zlib_stored(bytes(rows)))
            + png_chunk(b"IEND", b""))


_XXH_MASK = (1 << 64) - 1
_XXH_PRIMES = (0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9, 0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5)


def hash64(seed: int, key: str) -> str:
    """Hash64(seed, key) of Engine/Core/Hash.h: the XXH64 of the key's UTF-8 bytes with `seed`, as a sub-asset's handle
    (Hash64(source handle, sub-asset key), Architecture section 7.1), in 16 lowercase hexadecimal digits."""
    prime1, prime2, prime3, prime4, prime5 = _XXH_PRIMES

    def rotate(value: int, count: int) -> int:
        value &= _XXH_MASK
        return ((value << count) | (value >> (64 - count))) & _XXH_MASK

    def round_lane(accumulator: int, lane: int) -> int:
        return (rotate(accumulator + lane * prime2, 31) * prime1) & _XXH_MASK

    data = key.encode("utf-8")
    offset = 0
    if len(data) >= 32:
        lanes = [(seed + prime1 + prime2) & _XXH_MASK, (seed + prime2) & _XXH_MASK, seed & _XXH_MASK,
                 (seed - prime1) & _XXH_MASK]
        while offset + 32 <= len(data):
            for index, word in enumerate(struct.unpack_from("<4Q", data, offset)):
                lanes[index] = round_lane(lanes[index], word)
            offset += 32
        result = sum(rotate(value, shift) for value, shift in zip(lanes, (1, 7, 12, 18))) & _XXH_MASK
        for value in lanes:
            result = ((result ^ round_lane(0, value)) * prime1 + prime4) & _XXH_MASK
    else:
        result = (seed + prime5) & _XXH_MASK
    result = (result + len(data)) & _XXH_MASK
    while offset + 8 <= len(data):
        result ^= round_lane(0, struct.unpack_from("<Q", data, offset)[0])
        result = (rotate(result, 27) * prime1 + prime4) & _XXH_MASK
        offset += 8
    if offset + 4 <= len(data):
        result ^= struct.unpack_from("<I", data, offset)[0] * prime1
        result = (rotate(result, 23) * prime2 + prime3) & _XXH_MASK
        offset += 4
    for byte in data[offset:]:
        result ^= byte * prime5
        result = (rotate(result, 11) * prime1) & _XXH_MASK
    result = ((result ^ (result >> 33)) * prime2) & _XXH_MASK
    result = ((result ^ (result >> 29)) * prime3) & _XXH_MASK
    return f"{result ^ (result >> 32):016x}"


def skinned_gltf(mesh: str, skin: str, joints: list[str]) -> str:
    """A glTF 2.0 file with one skinned triangle (the mesh `mesh` on its own node, every vertex on one joint) and the
    skin `skin` of `joints`, a chain from a root node, each one unit above its parent, with their inverse bind matrices.
    Its buffer is a base64 data URI; it has normals and tangents, so nothing is generated or approximated."""
    count = len(joints)
    positions = [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)]
    payload = b"".join(struct.pack("<3f", *position) for position in positions)
    payload += struct.pack("<9f", *([0.0, 0.0, 1.0] * 3))
    payload += struct.pack("<12f", *([1.0, 0.0, 0.0, 1.0] * 3))
    payload += bytes(sum(([min(vertex, count - 1), 0, 0, 0] for vertex in range(3)), []))
    payload += struct.pack("<12f", *([1.0, 0.0, 0.0, 0.0] * 3))
    payload += struct.pack("<3H", 0, 1, 2) + bytes(2)
    for index in range(count):
        payload += struct.pack("<16f", 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -float(index), 0, 1)
    views = [(0, 36, 34962), (36, 36, 34962), (72, 48, 34962), (120, 12, 34962), (132, 48, 34962), (180, 6, 34963),
             (188, 64 * count, None)]
    accessors = [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
        {"bufferView": 3, "componentType": 5121, "count": 3, "type": "VEC4"},
        {"bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC4"},
        {"bufferView": 5, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 6, "componentType": 5126, "count": count, "type": "MAT4"},
    ]
    nodes: list[dict[str, Any]] = []
    for index, name in enumerate(joints):
        node: dict[str, Any] = {"name": name}
        if index > 0:
            node["translation"] = [0, 1, 0]
        if index + 1 < count:
            node["children"] = [index + 1]
        nodes.append(node)
    nodes.append({"name": mesh, "mesh": 0, "skin": 0})
    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0, count]}],
        "nodes": nodes,
        "skins": [{"name": skin, "joints": list(range(count)), "inverseBindMatrices": 6}],
        "meshes": [{"name": mesh, "primitives": [{
            "attributes": {"POSITION": 0, "NORMAL": 1, "TANGENT": 2, "JOINTS_0": 3, "WEIGHTS_0": 4}, "indices": 5}]}],
        "accessors": accessors,
        "bufferViews": [dict({"buffer": 0, "byteOffset": offset, "byteLength": length},
                             **({"target": target} if target is not None else {})) for offset, length, target in views],
        "buffers": [{"byteLength": len(payload),
                     "uri": "data:application/octet-stream;base64," + base64.b64encode(payload).decode("ascii")}],
    }
    return json.dumps(document, indent="\t") + "\n"


GLTF_SETTINGS = {"Scale": 1, "GenerateMissingTangents": False, "ImportMaterials": True, "MergeMeshes": False}


# ---------------------------------------------------------------------------------------------------------------------
# Documents
# ---------------------------------------------------------------------------------------------------------------------


def default_project(name: str) -> dict[str, Any]:
    """The canonical default ProjectSettings document (Projects/FeatureTest/Scaffold/Baseline's shape)."""
    return {
        "Format": "Project", "Version": 1, "Name": name, "StartScene": "",
        "Window": {"Title": "Game", "Width": 1600, "Height": 900, "VSync": True, "Fullscreen": False,
                   "Resizable": True},
        "Simulation": {"FixedHz": 60, "MaxStepsPerFrame": 5, "Seed": 0, "MaxEntities": 65536},
        "Physics": {"Gravity": [0, -9.81, 0], "Layers": ["Default"], "Collisions": [["Default", "Default"]]},
        "Input": {"Actions": {}},
        "Rendering": {"ShadowMapSize": 2048, "SsaoHalfResolution": False, "SsrHalfResolution": False},
        "Scripting": {"MemoryLimitMB": 256, "CallbackBudgetMs": 1000, "PauseOnError": True,
                      "BlockPlayOnTypeErrors": False},
        "Export": {"BuildScenes": [], "Exclude": ["Assets/Tests/**"], "Icon": "", "Version": "1.0.0", "Company": "",
                   "PruneUnreferenced": False},
        "Testing": {"Suites": [], "Replays": [], "CaseTimeoutTicks": 600, "SuiteTickLimit": 36000,
                    "CoverageGates": False},
        "SortingLayers": {"Layers": ["Default"]},
        "Physics2D": {"Gravity": [0, -9.81]},
        "Localization": {"Locale": ""},
        "Ui": {"Navigation": True, "Submit": ["Key.Enter", "Key.Space", "Gamepad.South"],
               "Cancel": ["Key.Escape", "Gamepad.East"], "Up": ["Key.Up", "Gamepad.DPadUp"],
               "Down": ["Key.Down", "Gamepad.DPadDown"], "Left": ["Key.Left", "Gamepad.DPadLeft"],
               "Right": ["Key.Right", "Gamepad.DPadRight"], "Next": ["Key.Tab"], "StickNavigation": True},
        "RenderLayers": {"Layers": ["Default"]},
        "Audio": {"Occlusion": {"Enabled": False, "Layers": [], "Default": {"Transmission": 0.25, "LowPass": 1200},
                                "LayerMaterials": {}, "Diffraction": {"Transmission": 0.35, "LowPass": 2500},
                                "MaxDistance": 100, "MaxPortals": 4}},
    }


def transform(x: float = 0, y: float = 0, z: float = 0, scale: list[float] | None = None) -> dict[str, Any]:
    return {"Translation": [x, y, z], "Rotation": [0, 0, 0, 1], "Scale": scale or [1, 1, 1]}


def ui_rect() -> dict[str, Any]:
    """A UiRect of 120 x 40 canvas units at its parent's top-left corner (M22)."""
    return {"AnchorMin": [0, 0], "AnchorMax": [0, 0], "Pivot": [0, 0], "Position": [0, 0], "Size": [120, 40]}


def entity(identifier: str, name: str, components: dict[str, Any], parent: str | None = None) -> dict[str, Any]:
    ordered = {key: components[key] for key in COMPONENT_ORDER if key in components}
    unknown = set(components) - set(ordered)
    if unknown:
        raise ValueError(f"unknown components {sorted(unknown)}")
    return {"ID": identifier, "Name": name, "Parent": parent, "Active": True, "Tags": [], "Components": ordered}


def scene(name: str, entities: list[dict[str, Any]], seed: int = 0) -> dict[str, Any]:
    present = {key for item in entities for key in item["Components"]}
    versions = {key: COMPONENT_VERSIONS.get(key, 1) for key in COMPONENT_ORDER if key in present}
    return {"Format": "Scene", "Version": 1, "Name": name, "Seed": seed, "ComponentVersions": versions,
            "Entities": entities}


def prefab(name: str, root: str, entities: list[dict[str, Any]]) -> dict[str, Any]:
    present = {key for item in entities for key in item["Components"]}
    versions = {key: COMPONENT_VERSIONS.get(key, 1) for key in COMPONENT_ORDER if key in present}
    return {"Format": "Prefab", "Version": 1, "Name": name, "Root": root, "ComponentVersions": versions,
            "Entities": entities}


def meta(handle: str, kind: str, importer: str, settings: dict[str, Any] | None = None) -> dict[str, Any]:
    return {"Format": "AssetMeta", "Version": 1, "Handle": handle, "Type": kind, "Importer": importer,
            "ImporterVersion": 1, "Settings": settings, "SubAssets": []}


TEXTURE_SETTINGS = {"Usage": "Color", "GenerateMips": True}


def heightfield(resolution: int) -> bytes:
    """A flat `.heightfield` source of `resolution` x `resolution` samples (Asset/HeightfieldData.h): the magic "EHFD",
    the uint32 version 1, then the payload, the uint32 resolution and the uint16 samples, little-endian."""
    return b"EHFD" + struct.pack("<II", 1, resolution) + bytes(2 * resolution * resolution)


def irradiance_volume() -> bytes:
    """A version 1 `.irradiance` source of a 2 x 2 x 2 volume of 1 m whose probes are zero
    (Asset/IrradianceVolumeData.h): the magic "EIRV", the uint32 version 1, then the payload, three uint32 counts, three
    f32 sides and eight probes of nine f32x3 coefficients, little-endian; version 1 has no relight block (M45's format 2
    adds it)."""
    return b"EIRV" + struct.pack("<IIII3f", 1, 2, 2, 2, 1.0, 1.0, 1.0) + bytes(8 * 9 * 3 * 4)


def navmesh(input_hash: int) -> bytes:
    """A `.navmesh` source of one agent type, "Default", baked over nothing (Asset/NavMeshData.h): the magic "ENAV", the
    uint32 version 1, then the payload, `input_hash`, no area costs and the agent's settings and empty arrays."""
    name = b"Default"
    agent = struct.pack("<I", len(name)) + name + struct.pack("<6f", 0.4, 1.8, 45.0, 0.4, 0.2, 0.1)
    agent += struct.pack("<6f", 0, 0, 0, 0, 0, 0) + struct.pack("<IIIII", 6, 0, 0, 0, 0)
    return b"ENAV" + struct.pack("<IQII", 1, input_hash, 0, 1) + agent


def sprite_sheet(frames: list[tuple[str, int, int]], clips: list[tuple[str, list[tuple[int, int]]]],
                 size: int = 8, texture: str | None = None) -> dict[str, Any]:
    """A .spritesheet of `texture` (a handle, None for none): `size` x `size` frames (name, x, y) and looping clips
    (name, [(frame, ticks)])."""
    return {
        "Format": "SpriteSheet", "Version": 1, "Texture": texture,
        "Frames": [{"Name": name, "Rect": {"X": x, "Y": y, "Width": size, "Height": size}, "Pivot": [0.5, 0.5],
                    "Borders": {"Left": 0, "Top": 0, "Right": 0, "Bottom": 0}} for name, x, y in frames],
        "Clips": [{"Name": name, "Frames": [{"Frame": frame, "Ticks": ticks} for frame, ticks in steps], "Loop": True}
                  for name, steps in clips],
    }


def tilemap(palette: list[tuple[str | None, int, bool]], chunks: list[tuple[int, int, list[int]]],
            chunk_size: int = 1) -> dict[str, Any]:
    """A .tilemap of unit cells: palette entries (sheet handle, frame, solid) and chunks (x, y, tiles)."""
    return {
        "Format": "Tilemap", "Version": 1, "CellSize": [1, 1], "ChunkSize": chunk_size,
        "Palette": [{"Sheet": sheet, "Frame": frame, "Solid": solid} for sheet, frame, solid in palette],
        "Chunks": [{"X": x, "Y": y, "Tiles": tiles} for x, y, tiles in chunks],
    }


def graph(name: str, nodes: list[tuple[int, str, dict[str, Any]]],
          links: list[tuple[int, str, int, str]]) -> dict[str, Any]:
    """A .graph document (Docs/Decisions/0035-m24-contract.md decision 4) without fields or variables: nodes (id, kind,
    input literals), each 240 canvas units right of the one before, and links (from node, output pin, to node, input
    pin), in the canonical order."""
    return {
        "Format": "Graph", "Version": 1, "Name": name, "Fields": [], "Variables": [],
        "Nodes": [{"Id": identifier, "Kind": kind, "Position": [index * 240, 0], "Values": values}
                  for index, (identifier, kind, values) in enumerate(sorted(nodes, key=lambda node: node[0]))],
        "Links": [{"From": {"Node": source, "Pin": output}, "To": {"Node": target, "Pin": input_pin}}
                  for source, output, target, input_pin in sorted(links, key=lambda link: (link[0], link[1].encode(),
                                                                                          link[2], link[3].encode()))],
    }


def baseline_entities() -> list[dict[str, Any]]:
    return [
        entity("e000000000000001", "Camera", {
            "Transform": transform(0, 2, 10), "Camera": {"Primary": True}, "AudioListener": {"Primary": True}}),
        entity("e000000000000002", "Sun", {"Transform": transform(0, 10, 0), "DirectionalLight": {"Intensity": 3}}),
    ]


class Fixture:
    """One validation fixture: its project files and its Expected.json fields."""

    def __init__(self, name: str, codes: list[str]) -> None:
        self.name = name
        self.codes = sorted(codes)
        self.project = default_project("Validation")
        self.project["StartScene"] = MAIN_SCENE
        self.project["Export"]["BuildScenes"] = [MAIN_SCENE]
        self.entities = baseline_entities()
        self.files: dict[str, bytes] = {}
        self.test_components = False
        self.expand: list[dict[str, Any]] = []
        self.non_canonical: list[str] = []
        self.scripts = False

    def add(self, path: str, data: str | bytes) -> None:
        self.files[path] = data.encode("utf-8") if isinstance(data, str) else data

    def add_json(self, path: str, document: dict[str, Any]) -> None:
        self.add(path, canonical(document))

    def add_script(self, path: str, handle: str, source: str) -> None:
        self.scripts = True
        self.add(path, source)
        self.add_json(path + ".meta", meta(handle, "Script", "Script"))

    def copy_asset(self, source: str, destination: str) -> None:
        self.add(destination, (ASSETS / source).read_bytes())

    def outputs(self) -> dict[str, bytes]:
        files = dict(self.files)
        files[f"Project/{PROJECT_FILE}"] = canonical(self.project).encode("utf-8")
        files[f"Project/{MAIN_SCENE}"] = canonical(scene("Main", self.entities)).encode("utf-8")
        files[f"Project/{MAIN_SCENE}.meta"] = canonical(meta(MAIN_SCENE_HANDLE, "Scene", "Scene")).encode("utf-8")
        if self.scripts:
            files["Project/.luaurc"] = b'{\n\t"languageMode": "strict"\n}\n'
        expected = {"Format": "ValidationFixture", "Version": 1, "Scope": "Project", "Codes": self.codes,
                    "TestComponents": self.test_components, "Expand": self.expand, "NonCanonical": self.non_canonical}
        files["Expected.json"] = canonical(expected).encode("utf-8")
        return {f"{self.name}/{path}": data for path, data in files.items()}


def body(identifier: str, name: str, x: float, body_type: str = "Static", collider: dict[str, Any] | None = None,
         parent: str | None = None, **rigid_body: Any) -> dict[str, Any]:
    components: dict[str, Any] = {"Transform": transform(x, 0, -20), "RigidBody": {"Type": body_type, **rigid_body}}
    components.update(collider or {"BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}})
    return entity(identifier, name, components, parent)


def body_2d(identifier: str, name: str, x: float, body_type: str = "Static", collider: dict[str, Any] | None = None,
            parent: str | None = None, **rigid_body: Any) -> dict[str, Any]:
    """body() in the 2D world: a RigidBody2D with a 2D collider (a unit BoxCollider2D by default)."""
    components: dict[str, Any] = {"Transform": transform(x, 0, -20), "RigidBody2D": {"Type": body_type, **rigid_body}}
    components.update(collider or {"BoxCollider2D": {"HalfExtents": [0.5, 0.5]}})
    return entity(identifier, name, components, parent)


BEHAVIOUR = '''--!strict
export type Mover = ScriptInstance & {
\tSpeed: number,
}

local Mover = {}

Mover.Fields = {
\tSpeed = Field.Number(1, { Min = 0 }),
}

function Mover.OnFixedUpdate(self: Mover, dt: number)
\tself.Entity.Transform:Translate(vector.create(self.Speed * dt, 0, 0))
end

return Script.Define("Mover", Mover)
'''

MODULE = '''--!strict
local Helpers = {}

function Helpers.Add(left: number, right: number): number
\treturn left + right
end

return Helpers
'''

# A module whose Assets.Load takes a path it computes (Docs/Decisions/0030-m19-contract.md decision 21): with
# Export.PruneUnreferenced on, project.validate names the call (SCRIPT_COMPUTED_ASSET_LOAD).
COMPUTED_LOADER = '''--!strict
local Loader = {}

function Loader.Load(name: string)
\treturn Assets.Load("Assets/Textures/" .. name .. ".png")
end

return Loader
'''


def validation_fixtures() -> list[Fixture]:
    fixtures: list[Fixture] = []

    def fixture(name: str, codes: list[str] | None = None) -> Fixture:
        item = Fixture(name, [name] if codes is None else codes)
        fixtures.append(item)
        return item

    fixture("Clean", [])

    item = fixture("SCENE_NO_PRIMARY_CAMERA")
    item.entities[0]["Components"]["Camera"]["Primary"] = False

    item = fixture("SCENE_MULTIPLE_PRIMARY_CAMERAS")
    item.entities.append(entity("e000000000000003", "SecondCamera", {
        "Transform": transform(5, 2, 10), "Camera": {"Primary": True}}))

    item = fixture("SCENE_DUPLICATE_UNIQUE_COMPONENT")
    item.entities.append(entity("e000000000000003", "GradeA", {
        "Transform": transform(), "PostProcess": {"ExposureEV": 0.5}}))
    item.entities.append(entity("e000000000000004", "GradeB", {
        "Transform": transform(), "PostProcess": {"ExposureEV": -0.5}}))

    item = fixture("SCENE_NONCANONICAL_ORDER")
    child = entity("e000000000000004", "Child", {"Transform": transform(0, 1, 0)}, parent="e000000000000003")
    item.entities.append(child)
    item.entities.append(entity("e000000000000003", "Parent", {"Transform": transform()}))

    item = fixture("SCENE_INVALID_HIERARCHY")
    item.entities.append(entity("e000000000000003", "Orphan", {"Transform": transform()}, parent="e0000000000000ff"))

    item = fixture("SCENE_INCONSISTENT_PREFAB_LINK")
    item.entities.append(entity("e000000000000003", "Member", {
        "Transform": transform(),
        "PrefabLink": {"PrefabEntityID": "00000000000b0002", "InstanceRoot": "e0000000000000ff",
                       "OuterPrefabEntityID": None}}))

    item = fixture("ENTITY_DUPLICATE_ID")
    item.entities.append(entity("e000000000000003", "First", {"Transform": transform()}))
    item.entities.append(entity("e000000000000003", "Second", {"Transform": transform(1, 0, 0)}))

    item = fixture("ENTITY_DANGLING_REFERENCE")
    item.test_components = True
    item.entities.append(entity("e000000000000003", "Follower", {
        "Transform": transform(), "ValidatorTarget": {"Target": "e0000000000000ff"}}))

    item = fixture("COMPONENT_FIELD_OUT_OF_RANGE")
    item.entities.append(entity("e000000000000003", "Lamp", {"Transform": transform(), "PointLight": {"Range": -1}}))

    item = fixture("COMPONENT_MISSING_REQUIREMENT")
    item.test_components = True
    item.entities.append(entity("e000000000000003", "Follower", {
        "Transform": transform(), "ValidatorFollower": {"Speed": 2}}))

    item = fixture("COMPONENT_CONFLICT")
    item.entities.append(entity("e000000000000003", "Player", {
        "Transform": transform(0, 0, -20), "RigidBody": {"Type": "Kinematic"}, "CapsuleCollider": {},
        "CharacterController": {}}))

    item = fixture("ASSET_MISSING")
    item.entities.append(entity("e000000000000003", "Ghost", {
        "Transform": transform(), "MeshRenderer": {"Mesh": "00000000abcdef01"}}))

    item = fixture("ASSET_TYPE_MISMATCH", ["ASSET_IMPORT_FAILED", "ASSET_TYPE_MISMATCH"])
    item.copy_asset("Materials/Red.material", "Project/Assets/Materials/Red.material")
    item.add_json("Project/Assets/Materials/Red.material.meta", meta("3a7e000000000001", "Material", "Material"))
    item.entities.append(entity("e000000000000003", "Wrong", {
        "Transform": transform(), "MeshRenderer": {"Mesh": "3a7e000000000001"}}))
    # A .meta whose type disagrees with its source's extension: the scan reports it as autoFixable (the fix rewrites it
    # for the importer that takes the source, keeping its handle), so GetCodeInfos documents the code as fixable.
    # Loading the asset fails as a consequence (the importer produces a Material, not the Texture the .meta names):
    # ASSET_IMPORT_FAILED.
    item.copy_asset("Materials/Red.material", "Project/Assets/Materials/Typed.material")
    item.add_json("Project/Assets/Materials/Typed.material.meta", meta("3a7e000000000007", "Texture", "Material"))

    item = fixture("ASSET_IMPORT_FAILED")
    item.copy_asset("Textures/Truncated.png", "Project/Assets/Textures/Truncated.png")
    item.add_json("Project/Assets/Textures/Truncated.png.meta",
                  meta("3a7e000000000002", "Texture", "Texture", TEXTURE_SETTINGS))
    item.copy_asset("Textures/Grey.png", "Project/Assets/Textures/Unreadable.png")
    item.add("Project/Assets/Textures/Unreadable.png.meta", '{"Format": "AssetMeta", "Version": 1, "Handle":\n')
    item.non_canonical.append("Assets/Textures/Unreadable.png.meta")

    item = fixture("ASSET_ORPHAN_META")
    item.add_json("Project/Assets/Textures/Gone.png.meta",
                  meta("3a7e000000000003", "Texture", "Texture", TEXTURE_SETTINGS))

    item = fixture("ASSET_DUPLICATE_HANDLE")
    for name in ("Grey.png", "Grey Copy.png"):
        item.copy_asset("Textures/Grey.png", f"Project/Assets/Textures/{name}")
        item.add_json(f"Project/Assets/Textures/{name}.meta",
                      meta("3a7e000000000004", "Texture", "Texture", TEXTURE_SETTINGS))

    item = fixture("ASSET_ORPHAN_DEPENDENCY")
    item.add("Project/Assets/Models/Orphan.bin", bytes(range(16)))
    item.add_json("Project/Assets/Models/Orphan.bin.meta",
                  {"Format": "AssetMeta", "Version": 1, "Handle": "3a7e000000000005", "Type": "Dependency",
                   "Owner": "3a7e0000000000ff"})

    # ASSET_VERTEX_COLORS_IGNORED has no fixture: GltfImporter version 2 imports COLOR_0, so nothing reports it any more
    # (ProjectValidator::GetRetiredCodes; Docs/Decisions/0034-m23-contract.md decision 18).
    for code, source in (("ASSET_TANGENTS_APPROXIMATED", "NoNormalsNoUvs.gltf"),
                         ("ASSET_UNSUPPORTED_UV_SET", "TexCoord2Occlusion.gltf"),
                         ("ASSET_CONTENT_SKIPPED", "SkippedContent.gltf")):
        item = fixture(code)
        item.copy_asset(f"Gltf/{source}", f"Project/Assets/Models/{source}")

    # M46: a glTF whose authored levels FromGltf drops (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md
    # decision 3I); the .meta sets Lods, which a .meta without it reads as None.
    item = fixture("ASSET_LOD_INVALID")
    item.copy_asset("Gltf/LodMismatch.gltf", "Project/Assets/Models/LodMismatch.gltf")
    item.add_json("Project/Assets/Models/LodMismatch.gltf.meta",
                  meta("3a7e000000000016", "Prefab", "Gltf", {**GLTF_SETTINGS, "Lods": "FromGltf"}))

    item = fixture("PATH_CASE_MISMATCH")
    item.copy_asset("Textures/Grey.png", "Project/Assets/Textures/Grey.png")
    item.add_json("Project/Assets/Textures/grey.png.meta",
                  meta("3a7e000000000006", "Texture", "Texture", TEXTURE_SETTINGS))

    item = fixture("PREFAB_MISSING_ASSET")
    item.entities.append(entity("e000000000000003", "Instance", {
        "Transform": transform(), "Prefab": {"Prefab": "00000000abcdef02", "Overrides": []}}))

    # A prefab whose document holds a live instance of itself (Docs/Decisions/0031-m20-contract.md decision 8). The file
    # loads and imports on its own; only the nesting graph shows the cycle.
    item = fixture("PREFAB_CYCLE")
    item.add_json("Project/Assets/Prefabs/Loop.prefab", prefab("Loop", "00000000000a0001", [
        entity("00000000000a0001", "Loop", {"Transform": transform()}),
        entity("00000000000a0002", "Inner", {
            "Transform": transform(1, 0, 0), "Prefab": {"Prefab": "3a7e000000000008", "Overrides": []},
            "PrefabLink": {"PrefabEntityID": "00000000000a0001", "InstanceRoot": "00000000000a0002",
                           "OuterPrefabEntityID": None}}, parent="00000000000a0001"),
    ]))
    item.add_json("Project/Assets/Prefabs/Loop.prefab.meta", meta("3a7e000000000008", "Prefab", "Prefab"))

    item = fixture("PHYSICS_NONCONVEX_DYNAMIC")
    item.entities.append(body("e000000000000003", "Rock", 0, "Dynamic",
                              {"MeshCollider": {"Mesh": CUBE_MESH, "Convex": False}}))

    item = fixture("PHYSICS_MIXED_TRIGGER")
    item.entities.append(body("e000000000000003", "Mixed", 0, "Static",
                              {"BoxCollider": {"IsTrigger": True}, "SphereCollider": {"IsTrigger": False}}))

    item = fixture("PHYSICS_DYNAMIC_TRIGGER")
    item.entities.append(body("e000000000000003", "Sensor", 0, "Dynamic", {"BoxCollider": {"IsTrigger": True}}))

    item = fixture("PHYSICS_ALL_DOFS_LOCKED")
    item.entities.append(body("e000000000000003", "Frozen", 0, "Dynamic", None, LockTranslation=[True, True, True],
                              LockRotation=[True, True, True]))

    item = fixture("PHYSICS_INVALID_SHAPE")
    item.entities.append(body("e000000000000003", "Sheet", 0, "Static",
                              {"MeshCollider": {"Mesh": PLANE_MESH, "Convex": True}}))

    # Collider-only entities are implicit static bodies; two that touch bump a rolling body at their seam.
    item = fixture("PHYSICS_ADJACENT_STATIC_BODIES")
    item.entities.append(entity("e000000000000003", "TrackA", {
        "Transform": transform(0, 0, -20), "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}))
    item.entities.append(entity("e000000000000004", "TrackB", {
        "Transform": transform(1, 0, -20), "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}))

    item = fixture("PHYSICS_UNKNOWN_LAYER")
    item.entities.append(body("e000000000000003", "Lost", 0, "Static", None, Layer="Nowhere"))

    item = fixture("PHYSICS_NONUNIFORM_SCALE")
    stretched = body("e000000000000003", "Egg", 0, "Static", {"SphereCollider": {"Radius": 0.5}})
    stretched["Components"]["Transform"]["Scale"] = [1, 2, 1]
    item.entities.append(stretched)

    item = fixture("PHYSICS_DYNAMIC_UNDER_MOVING_PARENT")
    item.entities.append(body("e000000000000003", "Platform", 0, "Kinematic"))
    item.entities.append(body("e000000000000004", "Crate", 0, "Dynamic", parent="e000000000000003"))
    item.entities[-1]["Components"]["Transform"]["Translation"] = [0, 2, 0]

    item = fixture("PHYSICS_LIMIT_EXCEEDED")
    item.entities.append(body("e000000000000003", "Pebble", 0, "Dynamic", {"SphereCollider": {"Radius": 0.25}}))
    item.expand.append({"Path": MAIN_SCENE, "Entity": "e000000000000003", "Count": 16385})

    item = fixture("SCRIPT_COMPILE_ERROR")
    item.add_script("Project/Assets/Scripts/Broken.luau", "5c41000000000001",
                    "--!strict\n-- A module whose return statement does not parse.\nreturn )\n")

    item = fixture("SCRIPT_TYPE_ERROR")
    item.add_script("Project/Assets/Scripts/Typed.luau", "5c41000000000002",
                    "--!strict\nlocal count: number = \"three\"\n\nreturn { Count = count }\n")

    item = fixture("SCRIPT_NOT_A_BEHAVIOUR")
    item.add_script("Project/Assets/Scripts/Helpers.luau", "5c41000000000003", MODULE)
    item.entities.append(entity("e000000000000003", "Helper", {
        "Transform": transform(),
        "Script": {"Scripts": [{"Script": "5c41000000000003", "Fields": {}, "ExecutionOrder": 0}]}}))

    item = fixture("SCRIPT_UNKNOWN_FIELD_OVERRIDE")
    item.add_script("Project/Assets/Scripts/Mover.luau", "5c41000000000004", BEHAVIOUR)
    item.entities.append(entity("e000000000000003", "Mover", {
        "Transform": transform(),
        "Script": {"Scripts": [{"Script": "5c41000000000004", "Fields": {"Sped": 2}, "ExecutionOrder": 0}]}}))

    item = fixture("SCRIPT_FIELD_TYPE_MISMATCH")
    item.add_script("Project/Assets/Scripts/Mover.luau", "5c41000000000004", BEHAVIOUR)
    item.entities.append(entity("e000000000000003", "Mover", {
        "Transform": transform(),
        "Script": {"Scripts": [{"Script": "5c41000000000004", "Fields": {"Speed": "fast"}, "ExecutionOrder": 0}]}}))

    item = fixture("INPUT_UNKNOWN_ACTION")
    item.add_script("Project/Assets/Scripts/Jumper.luau", "5c41000000000005", '''--!strict
local Jumper = {}

function Jumper.OnFixedUpdate(self: ScriptInstance, dt: number)
\tif Input.IsActionPressed("Jump") then
\t\tself.Entity.Transform:Translate(vector.create(0, dt, 0))
\tend
end

return Script.Define("Jumper", Jumper)
''')

    item = fixture("AUDIO_NO_LISTENER", ["AUDIO_NO_LISTENER", "SCENE_NO_PRIMARY_CAMERA"])
    item.entities = [
        entity("e000000000000002", "Sun", {"Transform": transform(0, 10, 0), "DirectionalLight": {"Intensity": 3}}),
        entity("e000000000000003", "Speaker", {"Transform": transform(), "AudioSource": {"Spatial": True}}),
    ]

    item = fixture("AUDIO_MULTIPLE_PRIMARY_LISTENERS")
    item.entities.append(entity("e000000000000003", "Ears", {
        "Transform": transform(), "AudioListener": {"Primary": True}}))

    item = fixture("RENDER_NO_LIGHTING")
    item.entities = [
        entity("e000000000000001", "Camera", {
            "Transform": transform(0, 2, 10), "Camera": {"Primary": True}, "AudioListener": {"Primary": True}}),
        entity("e000000000000002", "Environment", {
            "Transform": transform(), "Environment": {"FallbackColor": [0, 0, 0]}}),
        entity("e000000000000003", "Cube", {"Transform": transform(), "MeshRenderer": {"Mesh": CUBE_MESH}}),
    ]

    item = fixture("RENDER_LIGHT_LIMIT_EXCEEDED")
    item.entities.append(entity("e000000000000003", "Bulb", {
        "Transform": transform(0, 3, 0), "PointLight": {"Range": 2}}))
    item.expand.append({"Path": MAIN_SCENE, "Entity": "e000000000000003", "Count": 256})

    # Seventeen shadow-casting spot lights, one more than a view shadows (Docs/Decisions/0044-m29-light-limits.md
    # decision 6).
    item = fixture("RENDER_SPOT_SHADOW_BUDGET")
    for index in range(17):
        item.entities.append(entity(f"e0000000000001{index:02x}", f"Spot{index}", {
            "Transform": transform(index * 2, 4, 0), "SpotLight": {"CastShadows": True}}))

    item = fixture("BUILD_START_SCENE_MISSING")
    item.project["StartScene"] = "Assets/Scenes/Missing.scene"

    item = fixture("BUILD_SCENE_MISSING")
    item.project["Export"]["BuildScenes"] = [MAIN_SCENE, "Assets/Scenes/Missing.scene"]

    item = fixture("TEST_SUITE_INVALID")
    item.project["Testing"]["Suites"] = [{
        "Script": "Assets/Tests/Missing.test.luau", "Scene": "", "Parameters": None, "Isolation": "Suite", "Clock": [],
        "Overrides": {"CallbackBudgetMs": 0, "MemoryLimitMB": 0, "PauseOnError": "Inherit"}, "ExpectQuit": -1,
        "Modes": ["Editor", "Release", "Dist"], "Locale": ""}]

    item = fixture("SCRIPT_COMPUTED_ASSET_LOAD")
    item.project["Export"]["PruneUnreferenced"] = True
    item.add_script("Project/Assets/Scripts/Loader.luau", "5c41000000000006", COMPUTED_LOADER)

    # M21 (Docs/Decisions/0032-m21-contract.md decision 12): a sprite in a sorting layer SortingLayers.Layers does not
    # declare, beside a tilemap renderer in another (decision 30), and one whose Frame the sheet lacks.
    item = fixture("SPRITE_UNKNOWN_SORTING_LAYER")
    item.entities.append(entity("e000000000000003", "Sprite", {
        "Transform": transform(), "SpriteRenderer": {"SortingLayer": "Sky"}}))
    item.entities.append(entity("e000000000000004", "Tiles", {
        "Transform": transform(), "TilemapRenderer": {"SortingLayer": "Ground"}}))

    item = fixture("SPRITE_FRAME_OUT_OF_RANGE")
    item.add_json("Project/Assets/Sprites/Hero.spritesheet", sprite_sheet([("Idle", 0, 0)], [], 16))
    item.add_json("Project/Assets/Sprites/Hero.spritesheet.meta",
                  meta("3a7e000000000009", "SpriteSheet", "SpriteSheet"))
    item.entities.append(entity("e000000000000003", "Sprite", {
        "Transform": transform(), "SpriteRenderer": {"Sheet": "3a7e000000000009", "Frame": 1}}))

    # M21 (Docs/Decisions/0032-m21-contract.md decision 12): a SpriteAnimator naming a clip its sheet lacks.
    item = fixture("SPRITE_UNKNOWN_CLIP")
    item.add_json("Project/Assets/Sprites/Hero.spritesheet", sprite_sheet([("Idle", 0, 0)], [("Idle", [(0, 4)])]))
    item.add_json("Project/Assets/Sprites/Hero.spritesheet.meta",
                  meta("3a7e000000000009", "SpriteSheet", "SpriteSheet"))
    item.entities.append(entity("e000000000000003", "Hero", {
        "Transform": transform(), "SpriteRenderer": {"Sheet": "3a7e000000000009"}, "SpriteAnimator": {"Clip": "Run"}}))

    # M21 (Docs/Decisions/0032-m21-contract.md decision 30): a tilemap whose second palette entry names a frame its
    # one-frame sheet lacks.
    item = fixture("TILEMAP_FRAME_OUT_OF_RANGE")
    item.add_json("Project/Assets/Sprites/Tiles.spritesheet", sprite_sheet([("Ground", 0, 0)], []))
    item.add_json("Project/Assets/Sprites/Tiles.spritesheet.meta",
                  meta("3a7e00000000000a", "SpriteSheet", "SpriteSheet"))
    item.add_json("Project/Assets/Tilemaps/Level.tilemap",
                  tilemap([("3a7e00000000000a", 0, True), ("3a7e00000000000a", 3, False)], [(0, 0, [1]), (1, 0, [2])]))
    item.add_json("Project/Assets/Tilemaps/Level.tilemap.meta", meta("7113000000000001", "Tilemap", "Tilemap"))

    # M21's milestone review (Docs/Decisions/0032-m21-contract.md): a sheet of the 4 x 4 Grey.png whose second
    # frame, 4 x 4 texels at (2, 2), extends past it, reported on the sheet, and a tilemap whose second palette entry
    # names that frame, reported on the tilemap; the first frame and entry lie inside the texture.
    item = fixture("SPRITE_FRAME_OUTSIDE_TEXTURE")
    item.copy_asset("Textures/Grey.png", "Project/Assets/Textures/Grey.png")
    item.add_json("Project/Assets/Textures/Grey.png.meta",
                  meta("3a7e00000000000b", "Texture", "Texture", TEXTURE_SETTINGS))
    item.add_json("Project/Assets/Sprites/Tiles.spritesheet",
                  sprite_sheet([("Inside", 0, 0), ("Past", 2, 2)], [], 4, "3a7e00000000000b"))
    item.add_json("Project/Assets/Sprites/Tiles.spritesheet.meta",
                  meta("3a7e00000000000c", "SpriteSheet", "SpriteSheet"))
    item.add_json("Project/Assets/Tilemaps/Level.tilemap",
                  tilemap([("3a7e00000000000c", 0, True), ("3a7e00000000000c", 1, False)], [(0, 0, [1]), (1, 0, [2])]))
    item.add_json("Project/Assets/Tilemaps/Level.tilemap.meta", meta("7113000000000001", "Tilemap", "Tilemap"))

    # M21 (Docs/Decisions/0032-m21-contract.md decision 23; W21.2's review): a tilemap's palette sheets are checked as
    # a sprite sheet's texture is, each in a second fixture of its code named <CODE>.Tilemap: a palette entry naming a
    # sheet that is not registered, and one naming a registered asset of another type. The null entry before it is no
    # issue.
    item = fixture("ASSET_MISSING.Tilemap", ["ASSET_MISSING"])
    item.add_json("Project/Assets/Tilemaps/Level.tilemap",
                  tilemap([(None, 0, True), ("00000000abcdef02", 0, True)], [(0, 0, [1]), (1, 0, [2])]))
    item.add_json("Project/Assets/Tilemaps/Level.tilemap.meta", meta("7113000000000001", "Tilemap", "Tilemap"))

    item = fixture("ASSET_TYPE_MISMATCH.Tilemap", ["ASSET_TYPE_MISMATCH"])
    item.copy_asset("Materials/Red.material", "Project/Assets/Materials/Red.material")
    item.add_json("Project/Assets/Materials/Red.material.meta", meta("3a7e000000000001", "Material", "Material"))
    item.add_json("Project/Assets/Tilemaps/Level.tilemap",
                  tilemap([(None, 0, True), ("3a7e000000000001", 0, True)], [(0, 0, [1]), (1, 0, [2])]))
    item.add_json("Project/Assets/Tilemaps/Level.tilemap.meta", meta("7113000000000001", "Tilemap", "Tilemap"))

    # M21 (Docs/Decisions/0032-m21-contract.md decision 12). An entity with 2D and 3D physics components stays in the 3D
    # world; its 2D components make no body.
    item = fixture("PHYSICS2D_MIXED_WORLDS")
    item.entities.append(entity("e000000000000003", "Mixed", {
        "Transform": transform(0, 0, -20), "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]},
        "RigidBody2D": {"Type": "Static"}, "CircleCollider2D": {"Radius": 0.5}}))

    # A 2D body rotated 30 degrees about X: it takes its rotation about Z (none) and is reported.
    item = fixture("PHYSICS2D_OFF_PLANE")
    tilted = entity("e000000000000003", "Tilted", {
        "Transform": transform(0, 0, -20), "RigidBody2D": {"Type": "Static"},
        "BoxCollider2D": {"HalfExtents": [0.5, 0.5]}})
    tilted["Components"]["Transform"]["Rotation"] = [0.25881904, 0, 0, 0.9659258]
    item.entities.append(tilted)

    # M21 (Docs/Decisions/0032-m21-contract.md decision 12; W21.1's review): the rules the 2D world shares with the 3D
    # one, reported under the 3D codes for the 2D components, each in a second fixture of its code named <CODE>.2D.
    item = fixture("PHYSICS_UNKNOWN_LAYER.2D", ["PHYSICS_UNKNOWN_LAYER"])
    item.entities.append(body_2d("e000000000000003", "Lost", 0, "Static", None, Layer="Nowhere"))

    item = fixture("PHYSICS_MIXED_TRIGGER.2D", ["PHYSICS_MIXED_TRIGGER"])
    item.entities.append(body_2d("e000000000000003", "Mixed", 0, "Static",
                                 {"BoxCollider2D": {"IsTrigger": True}, "CircleCollider2D": {"IsTrigger": False}}))

    item = fixture("PHYSICS_DYNAMIC_TRIGGER.2D", ["PHYSICS_DYNAMIC_TRIGGER"])
    item.entities.append(body_2d("e000000000000003", "Sensor", 0, "Dynamic", {"BoxCollider2D": {"IsTrigger": True}}))

    # Points on one line have no convex hull.
    item = fixture("PHYSICS_INVALID_SHAPE.2D", ["PHYSICS_INVALID_SHAPE"])
    item.entities.append(body_2d("e000000000000003", "Sliver", 0, "Static",
                                 {"PolygonCollider2D": {"Points": [[-1, 0], [0, 0], [1, 0]]}}))

    item = fixture("PHYSICS_NONUNIFORM_SCALE.2D", ["PHYSICS_NONUNIFORM_SCALE"])
    stretched = body_2d("e000000000000003", "Egg", 0, "Static", {"CircleCollider2D": {"Radius": 0.5}})
    stretched["Components"]["Transform"]["Scale"] = [2, 1, 1]
    item.entities.append(stretched)

    item = fixture("PHYSICS_DYNAMIC_UNDER_MOVING_PARENT.2D", ["PHYSICS_DYNAMIC_UNDER_MOVING_PARENT"])
    item.entities.append(body_2d("e000000000000003", "Platform", 0, "Kinematic"))
    item.entities.append(body_2d("e000000000000004", "Crate", 0, "Dynamic", parent="e000000000000003"))
    item.entities[-1]["Components"]["Transform"]["Translation"] = [0, 2, 0]

    item = fixture("PHYSICS_LIMIT_EXCEEDED.2D", ["PHYSICS_LIMIT_EXCEEDED"])
    item.entities.append(body_2d("e000000000000003", "Pebble", 0, "Dynamic", {"CircleCollider2D": {"Radius": 0.25}}))
    item.expand.append({"Path": MAIN_SCENE, "Entity": "e000000000000003", "Count": 16385})

    # M22 (Docs/Decisions/0033-m22-contract.md decision 13). A UI element whose parent holds no UiCanvas: layout never
    # reaches it.
    item = fixture("UI_ELEMENT_WITHOUT_CANVAS")
    item.entities.append(entity("e000000000000003", "Hud", {"Transform": transform()}))
    item.entities.append(entity("e000000000000004", "Score", {
        "Transform": transform(), "UiRect": ui_rect(), "UiText": {"Text": "Score"}}, parent="e000000000000003"))

    # A UiImage below a canvas that names frame 3 of Plain.spritesheet's three frames (a sheet without a texture).
    item = fixture("UI_IMAGE_FRAME_OUT_OF_RANGE")
    item.copy_asset("SpriteSheets/Plain.spritesheet", "Project/Assets/Ui/Plain.spritesheet")
    item.add_json("Project/Assets/Ui/Plain.spritesheet.meta", meta("3a7e000000000009", "SpriteSheet", "SpriteSheet"))
    item.entities.append(entity("e000000000000003", "Hud", {"Transform": transform(), "UiCanvas": {}}))
    item.entities.append(entity("e000000000000004", "Button", {
        "Transform": transform(), "UiRect": ui_rect(), "UiImage": {"Sheet": "3a7e000000000009", "Frame": 3}},
        parent="e000000000000003"))

    # M22 (decision 35). A toggle whose Graphic is its sibling, an element of the same canvas that is not below it: the
    # toggle ignores it, so the check mark always shows.
    item = fixture("UI_WIDGET_PART_INVALID")
    item.entities.append(entity("e000000000000003", "Hud", {"Transform": transform(), "UiCanvas": {}}))
    item.entities.append(entity("e000000000000004", "Sound", {
        "Transform": transform(), "UiRect": ui_rect(), "UiToggle": {"Graphic": "e000000000000005"}},
        parent="e000000000000003"))
    item.entities.append(entity("e000000000000005", "Check", {"Transform": transform(), "UiRect": ui_rect()},
                                parent="e000000000000003"))
    # C22.3 (decision 53). A text input whose Placeholder is that same sibling: the input ignores it, so the hint never
    # hides.
    item.entities.append(entity("e000000000000006", "Name", {
        "Transform": transform(), "UiRect": ui_rect(), "UiTextInput": {"Placeholder": "e000000000000005"}},
        parent="e000000000000003"))

    # Seventeen shadow-casting point lights, one more than a view shadows (Docs/Decisions/0034-m23-contract.md
    # decision 18; Docs/Decisions/0044-m29-light-limits.md decision 6).
    item = fixture("RENDER_POINT_SHADOW_BUDGET")
    for index in range(17):
        item.entities.append(entity(f"e0000000000002{index:02x}", f"Bulb{index}", {
            "Transform": transform(index * 2, 3, 0), "PointLight": {"CastShadows": True}}))

    # The animation checks (Docs/Decisions/0034-m23-contract.md decision 30): a mesh skinned to a three-joint skin,
    # drawn by a SkinnedMesh with no Animator above it, and drawn below an Animator posing the one-joint skeleton of
    # another file.
    rig_handle, bone_handle = 0x3a7e000000000011, 0x3a7e000000000012
    body_mesh = hash64(rig_handle, "mesh:0:Body")
    skinned_body = {"Transform": transform(), "MeshRenderer": {"Mesh": body_mesh}, "SkinnedMesh": {"MorphWeights": []}}

    def add_rigs(target: Fixture) -> None:
        for name, handle, mesh, joints in (("Rig", rig_handle, "Body", ["Root", "Mid", "Tip"]),
                                           ("Bone", bone_handle, "Tail", ["Bone"])):
            target.add(f"Project/Assets/Models/{name}.gltf", skinned_gltf(mesh, name, joints))
            target.add_json(f"Project/Assets/Models/{name}.gltf.meta",
                            meta(f"{handle:016x}", "Prefab", "Gltf", GLTF_SETTINGS))

    item = fixture("ANIMATION_NO_ANIMATOR")
    add_rigs(item)
    item.entities.append(entity("e000000000000030", "Body", skinned_body))

    item = fixture("ANIMATION_SKELETON_MISMATCH")
    add_rigs(item)
    item.entities.append(entity("e000000000000031", "Hero", {
        "Transform": transform(),
        "Animator": {"Skeleton": hash64(bone_handle, "skin:0:Bone"), "Layers": [], "Playing": True,
                     "RootMotion": "None"}}))
    item.entities.append(entity("e000000000000032", "Body", skinned_body, parent="e000000000000031"))

    # The graph checks (Docs/Decisions/0035-m24-contract.md decision 5). A graph naming a kind the node library lacks
    # and linking a Number output into a Bool input: a GRAPH_INVALID error per issue, the graph left out of the import.
    item = fixture("GRAPH_INVALID")
    item.add_json("Project/Assets/Scripts/Broken.graph", graph("Broken", [
        (1, "Event.OnStart", {}), (2, "Flow.Branchh", {}), (3, "Flow.Branch", {}), (4, "Number.Add", {"A": 1, "B": 2})],
        [(1, "Then", 3, "In"), (4, "Result", 3, "Condition")]))
    item.add_json("Project/Assets/Scripts/Broken.graph.meta", meta("9a40000000000001", "Script", "Graph"))

    # A valid graph whose second Log.Info no event's flow reaches: a GRAPH_UNREACHABLE_NODE warning on that node.
    item = fixture("GRAPH_UNREACHABLE_NODE")
    item.add_json("Project/Assets/Scripts/Stray.graph", graph("Stray", [
        (1, "Event.OnStart", {}), (2, "Call.Log.Info", {"Values": "started"}),
        (3, "Call.Log.Info", {"Values": "never"})], [(1, "Then", 2, "In")]))
    item.add_json("Project/Assets/Scripts/Stray.graph.meta", meta("9a40000000000002", "Script", "Graph"))

    # The probe check (Docs/Decisions/0037-m26-contract.md decision 9): an irradiance volume and a reflection probe that
    # were never baked (no Data); both report the code.
    item = fixture("PROBE_NOT_BAKED")
    item.entities.append(entity("e000000000000040", "Volume", {
        "Transform": transform(), "IrradianceVolume": {"Data": None}}))
    item.entities.append(entity("e000000000000041", "Mirror", {
        "Transform": transform(0, 2, 0), "ReflectionProbe": {"Data": None}}))

    # The terrain checks (Docs/Decisions/0037-m26-contract.md decision 9): a Terrain without a heightfield, and a
    # Terrain on a flat heightfield whose splat map is imported with the Texture importer's default settings (Usage
    # Color), so its weights would be decoded as sRGB colour.
    item = fixture("TERRAIN_NO_HEIGHTFIELD")
    item.entities.append(entity("e000000000000040", "Ground", {
        "Transform": transform(), "Terrain": {"Heightfield": None}}))

    item = fixture("TERRAIN_SPLAT_NOT_RAW")
    item.add("Project/Assets/Terrain/Flat.heightfield", heightfield(3))
    item.add_json("Project/Assets/Terrain/Flat.heightfield.meta",
                  meta("3a7e000000000013", "Heightfield", "Heightfield"))
    item.add("Project/Assets/Terrain/Splat.png", checker_png(64))
    item.add_json("Project/Assets/Terrain/Splat.png.meta",
                  meta("3a7e000000000014", "Texture", "Texture", TEXTURE_SETTINGS))
    item.entities.append(entity("e000000000000041", "Ground", {
        "Transform": transform(), "Terrain": {"Heightfield": "3a7e000000000013", "SplatMap": "3a7e000000000014"}}))

    # M34 (Docs/Decisions/0049-m34-characters-input.md decision 7): a project holding input actions play.start refuses,
    # as an editor before M34 let project.setSettings save them: a stick axis and an unknown key among a Button action's
    # Bindings, and a trigger, a button binding since M34, which reports nothing.
    item = fixture("INPUT_INVALID_ACTION")
    item.project["Input"]["Actions"] = {
        "Attack": {"Type": "Button", "Bindings": ["Gamepad.RightTrigger", "Gamepad.LeftX", "Key.Nope"], "Positive": [],
                   "Negative": [], "Gamepad": "", "Invert": False}}

    # M33 (Docs/Decisions/0048-m33-particle-look.md decision 9): a ParticleLook whose flipbook range of two frames
    # from frame 0 ends past its one-frame sheet.
    item = fixture("PARTICLE_FRAME_OUT_OF_RANGE")
    item.add_json("Project/Assets/Particles/Flame.spritesheet", sprite_sheet([("Flame", 0, 0)], [], 16))
    item.add_json("Project/Assets/Particles/Flame.spritesheet.meta",
                  meta("3a7e000000000015", "SpriteSheet", "SpriteSheet"))
    item.entities.append(entity("e000000000000042", "Flame", {
        "Transform": transform(), "ParticleEmitter": {},
        "ParticleLook": {"SpriteSheet": "3a7e000000000015", "FrameCount": 2}}))

    # The navigation checks (Docs/Decisions/0045-m30-navigation.md decision 9): a Navigation component never baked, and
    # one whose mesh was baked from another input (its stored hash, 0, is no input's), so the scene's input reads as
    # changed.
    item = fixture("NAV_MESH_NOT_BAKED")
    item.entities.append(entity("e000000000000042", "Navigation", {
        "Transform": transform(), "Navigation": {"NavMesh": None}}))

    item = fixture("NAV_MESH_STALE")
    item.add("Project/Assets/Navigation/Main.navmesh", navmesh(0))
    item.add_json("Project/Assets/Navigation/Main.navmesh.meta", meta("4e41000000000001", "NavMesh", "NavMesh"))
    item.entities.append(entity("e000000000000042", "Navigation", {
        "Transform": transform(), "Navigation": {"NavMesh": "4e41000000000001"}}))

    # M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 6): a ColliderSurface whose entity's only collider is a
    # trigger, which takes no surface.
    item = fixture("PHYSICS_SURFACE_UNUSED")
    item.entities.append(entity("e000000000000042", "Belt", {
        "Transform": transform(0, 0, -20), "BoxCollider": {"HalfExtents": [1, 0.1, 0.5], "IsTrigger": True},
        "ColliderSurface": {"SurfaceVelocity": [1, 0, 0]}}))
    # M37 (Docs/Decisions/0054-m37-joints.md decision 9): a door on a hinge whose axis is zero cannot be made.
    item = fixture("PHYSICS_JOINT_INVALID")
    door = body("e000000000000003", "Door", 0, "Dynamic")
    door["Components"]["HingeJoint"] = {"Axis": [0, 0, 0]}
    door["Components"] = {key: door["Components"][key] for key in COMPONENT_ORDER if key in door["Components"]}
    item.entities.append(door)

    # M41 (Docs/Decisions/0058-m41-bone-attachments.md decision 3): a staff held below an Animator posing the
    # three-joint rig, attached to a bone the skeleton lacks ("Tipp", one letter from "Tip").
    item = fixture("ANIMATION_ATTACHMENT_INVALID")
    add_rigs(item)
    item.entities.append(entity("e000000000000033", "Warden", {
        "Transform": transform(),
        "Animator": {"Skeleton": hash64(rig_handle, "skin:0:Rig"), "Layers": [], "Playing": True,
                     "RootMotion": "None"}}))
    item.entities.append(entity("e000000000000034", "Staff", {
        "Transform": transform(), "BoneAttachment": {"Bone": "Tipp", "Offset": [0, 0.5, 0], "Rotation": [0, 0, 0, 1]}},
        parent="e000000000000033"))

    # M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): a default PlanarReflection (the Quad's +Z face) on
    # the built-in Cube, whose faces reach half a metre from the plane through its centre.
    item = fixture("RENDER_REFLECTION_INVALID")
    item.entities.append(entity("e000000000000042", "Mirror", {
        "Transform": transform(0, 0, -20), "MeshRenderer": {"Mesh": CUBE_MESH}, "PlanarReflection": {}}))

    # M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): a Dynamic body under a Static scenery root.
    item = fixture("SCENE_STATIC_MOVES")
    item.entities.append(entity("e000000000000043", "Scenery", {"Transform": transform(0, 0, -20), "Static": {}}))
    item.entities.append(body("e000000000000044", "Crate", 0, "Dynamic", parent="e000000000000043"))

    # M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): a lowered centre of mass on a Static wall, which no
    # Dynamic body uses.
    item = fixture("PHYSICS_MASS_UNUSED")
    wall = body("e000000000000042", "Wall", 0, "Static")
    wall["Components"]["MassProperties"] = {"CenterOfMassOffset": [0, -0.25, 0], "InertiaScale": [1, 1, 1]}
    wall["Components"] = {key: wall["Components"][key] for key in COMPONENT_ORDER if key in wall["Components"]}
    item.entities.append(wall)

    # M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): a sled, a Dynamic body with a WheeledVehicle and no
    # VehicleWheel below it.
    item = fixture("PHYSICS_VEHICLE_INVALID")
    sled = body("e000000000000042", "Sled", 0, "Dynamic")
    sled["Components"]["WheeledVehicle"] = {}
    sled["Components"] = {key: sled["Components"][key] for key in COMPONENT_ORDER if key in sled["Components"]}
    item.entities.append(sled)

    # M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): a Sky whose Sun names the camera, which holds no
    # DirectionalLight; and a Sky (its Sun the baseline's light) beside an Environment, which it leaves unused.
    item = fixture("SKY_LIGHT_INVALID")
    item.entities.append(entity("e000000000000042", "Sky", {
        "Transform": transform(), "Sky": {"Sun": "e000000000000001"}}))
    item = fixture("SKY_ENVIRONMENT_IGNORED")
    item.entities.append(entity("e000000000000042", "Sky", {"Transform": transform(), "Sky": {}}))
    item.entities.append(entity("e000000000000043", "Environment", {"Transform": transform(), "Environment": {}}))
    # W45.3: a Sky beside an irradiance volume baked without one (a version 1 file, no relight block), which it cannot
    # relight.
    item = fixture("PROBE_NOT_RELIGHTABLE")
    item.add("Project/Assets/Lighting/Volume.irradiance", irradiance_volume())
    item.add_json("Project/Assets/Lighting/Volume.irradiance.meta",
                  meta("7e45000000000045", "IrradianceVolume", "IrradianceVolume"))
    item.entities.append(entity("e000000000000042", "Sky", {"Transform": transform(), "Sky": {}}))
    item.entities.append(entity("e000000000000043", "Volume", {
        "Transform": transform(), "IrradianceVolume": {"Data": "7e45000000000045"}}))

    # M47 (Docs/Decisions/0065-m47-water.md decision 3): an Ocean pitched 30 degrees about X, which draws and samples
    # level; a pool whose one short wave would fold its surface (Steepness 1 x wave number pi x Amplitude 1, past 0.9);
    # and a Buoyancy on a Kinematic body, which floats nothing.
    item = fixture("WATER_INVALID")
    pitched = transform(0, -2, 0)
    pitched["Rotation"] = [0.25881904, 0, 0, 0.96592583]
    item.entities.append(entity("e000000000000042", "Sea", {"Transform": pitched, "Water": {}}))

    item = fixture("WATER_WAVES_TOO_STEEP")
    item.entities.append(entity("e000000000000042", "Pool", {
        "Transform": transform(0, -2, -20),
        "Water": {"Shape": "Rectangle", "Waves": [{"Wavelength": 2, "Amplitude": 1, "Steepness": 1}]}}))

    item = fixture("PHYSICS_BUOYANCY_INVALID")
    raft = body("e000000000000003", "Raft", 0, "Kinematic")
    raft["Components"]["Buoyancy"] = {}
    raft["Components"] = {key: raft["Components"][key] for key in COMPONENT_ORDER if key in raft["Components"]}
    item.entities.append(raft)

    # M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3I): an anchor that names no scene; a world
    # whose anchor names the world itself, which holds a SubScene; and a world whose anchor names an island holding a
    # primary camera and a Fog, which its placement demotes and leaves out.
    item = fixture("SUBSCENE_INVALID")
    item.entities.append(entity("e000000000000042", "Island", {"Transform": transform(), "SubScene": {}}))

    # The world it names is itself, so its primary camera and listener are an island's too (SUBSCENE_SETTINGS_IGNORED).
    item = fixture("SUBSCENE_NESTED", ["SUBSCENE_NESTED", "SUBSCENE_SETTINGS_IGNORED"])
    item.entities.append(entity("e000000000000042", "Island", {
        "Transform": transform(), "SubScene": {"Scene": MAIN_SCENE_HANDLE}}))

    item = fixture("SUBSCENE_SETTINGS_IGNORED")
    island_scene = "Assets/Scenes/Island.scene"
    item.add_json(f"Project/{island_scene}", scene("Island", [
        entity("e000000000000101", "IslandCamera", {"Transform": transform(0, 2, 10), "Camera": {"Primary": True}}),
        entity("e000000000000102", "IslandSun", {
            "Transform": transform(0, 10, 0), "DirectionalLight": {"Intensity": 3}}),
        entity("e000000000000103", "IslandFog", {"Transform": transform(), "Fog": {}}),
    ]))
    item.add_json(f"Project/{island_scene}.meta", meta("5ca1e00000000002", "Scene", "Scene"))
    item.entities.append(entity("e000000000000042", "Island", {
        "Transform": transform(), "SubScene": {"Scene": "5ca1e00000000002"}}))

    # M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3I): a NavLink naming an agent type the scene's
    # Navigation component (never baked, so NAV_MESH_NOT_BAKED too) lacks.
    item = fixture("NAV_LINK_INVALID", ["NAV_LINK_INVALID", "NAV_MESH_NOT_BAKED"])
    item.entities.append(entity("e000000000000042", "Navigation", {
        "Transform": transform(), "Navigation": {"NavMesh": None}}))
    item.entities.append(entity("e000000000000043", "Leap", {
        "Transform": transform(0, 1, 0), "NavLink": {"AgentTypes": ["Goat"]}}))

    # M49 (Docs/Decisions/0068-m49-scatter.md decision 3I): a Foliage whose instances hold a layer without a mesh and a
    # layer it does not define, and a Foliage over a terrain a resculpt raised under two of its instances.
    item = fixture("FOLIAGE_INVALID")
    item.add("Project/Assets/Terrain/Flat.heightfield", heightfield(17))
    item.add_json("Project/Assets/Terrain/Flat.heightfield.meta",
                  meta("3a7e000000000017", "Heightfield", "Heightfield"))
    item.copy_asset("Foliage/Meadow.foliage", "Project/Assets/Terrain/Meadow.foliage")
    item.add_json("Project/Assets/Terrain/Meadow.foliage.meta", meta("3a7e000000000018", "Foliage", "Foliage"))
    item.entities.append(entity("e000000000000043", "Meadow", {
        "Transform": transform(),
        "Terrain": {"Heightfield": "3a7e000000000017", "Size": [16, 16]},
        "Foliage": {"Instances": "3a7e000000000018", "Layers": [{"Mesh": CUBE_MESH}, {"Mesh": None}]}}))

    item = fixture("FOLIAGE_OFF_TERRAIN")
    item.copy_asset("Foliage/Raised.heightfield", "Project/Assets/Terrain/Raised.heightfield")
    item.add_json("Project/Assets/Terrain/Raised.heightfield.meta",
                  meta("3a7e000000000019", "Heightfield", "Heightfield"))
    item.copy_asset("Foliage/Stranded.foliage", "Project/Assets/Terrain/Stranded.foliage")
    item.add_json("Project/Assets/Terrain/Stranded.foliage.meta", meta("3a7e00000000001a", "Foliage", "Foliage"))
    item.entities.append(entity("e000000000000044", "Dunes", {
        "Transform": transform(),
        "Terrain": {"Heightfield": "3a7e000000000019", "Size": [16, 16], "HeightScale": 8},
        "Foliage": {"Instances": "3a7e00000000001a",
                    "Layers": [{"Mesh": CUBE_MESH, "SinkDepth": 0.5}, {"Mesh": CUBE_MESH}]}}))

    # M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E): a Primary camera that renders into
    # a texture (the baseline's camera stays the scene's view), and a raw image showing the baseline's camera, which has
    # no CameraTarget.
    item = fixture("RENDER_CAMERA_TARGET_INVALID")
    item.entities.append(entity("e000000000000003", "Map", {
        "Transform": transform(0, 50, 0), "Camera": {"Primary": True}, "CameraTarget": {}}))
    item.entities.append(entity("e000000000000004", "Hud", {"Transform": transform(), "UiCanvas": {}}))
    item.entities.append(entity("e000000000000005", "Minimap", {
        "Transform": transform(), "UiRect": ui_rect(), "UiRawImage": {"Camera": "e000000000000001"}},
        parent="e000000000000004"))

    # M52 (decision 3E): an entity on a render layer RenderLayers.Layers does not declare, and a camera drawing another.
    item = fixture("RENDER_LAYER_UNKNOWN")
    item.entities.append(entity("e000000000000003", "Icons", {
        "Transform": transform(), "RenderLayer": {"Layer": "Minimap"}}))
    item.entities[0]["Components"]["CameraLayers"] = {"Layers": ["Default", "Radar"]}
    item.entities[0]["Components"] = {key: item.entities[0]["Components"][key] for key in COMPONENT_ORDER
                                      if key in item.entities[0]["Components"]}

    # M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3H): an AnimatorIk on the Animator posing the
    # three-joint rig, whose limb names a joint the skeleton lacks ("Tipp", one letter from "Tip").
    item = fixture("ANIMATION_IK_INVALID")
    add_rigs(item)
    limb = {"Root": "Root", "Mid": "Mid", "Tip": "Tipp", "Target": None, "Position": [0, 0, 0],
            "Rotation": [0, 0, 0, 1], "Pole": [0, 0, 0], "Weight": 1, "RotationWeight": 0, "Ground": False}
    look_at = {"Head": "", "Neck": "", "LeftEye": "", "RightEye": "", "Target": None, "Position": [0, 0, 0],
               "Forward": [0, 0, 1], "Up": [0, 1, 0], "MaxYaw": 70, "MaxPitch": 40, "EyeMaxAngle": 25, "NeckShare": 0.4,
               "TurnSpeed": 0, "Weight": 1}
    ground = {"Pelvis": "", "Layers": [], "ProbeAbove": 0.5, "ProbeBelow": 0.75, "FootHeight": 0.08,
              "MaxPelvisDrop": 0.4, "PelvisSpeed": 1.6, "AlignToSlope": 1, "Weight": 1}
    item.entities.append(entity("e000000000000057", "Reacher", {
        "Transform": transform(),
        "Animator": {"Skeleton": hash64(rig_handle, "skin:0:Rig"), "Layers": [], "Playing": True,
                     "RootMotion": "None"},
        "AnimatorIk": {"Limbs": [limb], "LookAt": look_at, "Ground": ground, "PelvisOffset": 0,
                       "LookDirection": [0, 0, 0]}}))

    # M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3G): an Image mask on an element with no image to
    # mask by: it masks by its rectangle.
    item = fixture("UI_MASK_INVALID")
    item.entities.append(entity("e000000000000003", "Hud", {"Transform": transform(), "UiCanvas": {}}))
    item.entities.append(entity("e000000000000004", "Minimap", {
        "Transform": transform(), "UiRect": ui_rect(), "UiMask": {"Shape": "Image"}}, parent="e000000000000003"))

    # M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3K): a Terrain on a flat heightfield holding five
    # layers but no SplatMap2, which alone weighs the fifth.
    item = fixture("TERRAIN_LAYER_UNWEIGHTED")
    item.add("Project/Assets/Terrain/Flat.heightfield", heightfield(3))
    item.add_json("Project/Assets/Terrain/Flat.heightfield.meta",
                  meta("3a7e00000000001b", "Heightfield", "Heightfield"))
    item.entities.append(entity("e000000000000003", "Island", {
        "Transform": transform(), "Terrain": {"Heightfield": "3a7e00000000001b", "Layers": [{}, {}, {}, {}, {}]}}))

    # M54: a Terrain whose second layer names a surface, on an entity without a TerrainCollider.
    item = fixture("TERRAIN_SURFACE_UNUSED")
    item.add("Project/Assets/Terrain/Flat.heightfield", heightfield(3))
    item.add_json("Project/Assets/Terrain/Flat.heightfield.meta",
                  meta("3a7e00000000001c", "Heightfield", "Heightfield"))
    item.entities.append(entity("e000000000000003", "Island", {
        "Transform": transform(), "Terrain": {"Heightfield": "3a7e00000000001c", "Layers": [{}, {"Surface": "rock"}]}}))

    # M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3G): a Character agent without a CharacterController,
    # which the NavigationAgents phase leaves out.
    item = fixture("NAV_AGENT_INVALID")
    item.entities.append(entity("e000000000000043", "Goat", {
        "Transform": transform(), "NavAgent": {"Move": "Character"}}))

    # M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3H): a CameraLens with depth of field on an orthographic
    # camera, which draws none.
    item = fixture("RENDER_CAMERA_LENS_IGNORED")
    item.entities.append(entity("e000000000000003", "TopDown", {
        "Transform": transform(0, 40, 0), "Camera": {"Projection": "Orthographic"},
        "CameraLens": {"DepthOfField": True}}))

    # M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3H): a Decal without a Material, which draws nothing.
    item = fixture("RENDER_DECAL_INVALID")
    item.entities.append(entity("e000000000000003", "Scorch", {"Transform": transform(), "Decal": {}}))

    # M61 (Docs/Decisions/0082-m61-weather.md decision 3H): a ParticleWorld whose SubEmitter names its own entity, and
    # one whose SubEmitter holds no ParticleEmitter: neither sub-emits anything.
    item = fixture("PARTICLE_SUBEMITTER_INVALID")
    item.entities.append(entity("e000000000000003", "Spray", {
        "Transform": transform(), "ParticleEmitter": {},
        "ParticleWorld": {"SubEmitter": "e000000000000003"}}))
    item.entities.append(entity("e000000000000004", "Rain", {
        "Transform": transform(), "ParticleEmitter": {},
        "ParticleWorld": {"SubEmitter": "e000000000000005"}}))
    item.entities.append(entity("e000000000000005", "Rock", {"Transform": transform()}))

    # M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3H): a VolumetricFog whose Fog has Density and
    # HeightDensity 0, so the volume's pass runs and draws nothing.
    item = fixture("RENDER_VOLUMETRIC_FOG_EMPTY")
    item.entities.append(entity("e000000000000003", "Mist", {
        "Transform": transform(), "Fog": {"Density": 0, "HeightDensity": 0}, "VolumetricFog": {}}))

    # M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3H): a NavPassage the scene's mesh, baked over
    # nothing before the passage was added (so NAV_MESH_STALE too), holds no polygon or link of.
    item = fixture("NAV_PASSAGE_EMPTY", ["NAV_PASSAGE_EMPTY", "NAV_MESH_STALE"])
    item.add("Project/Assets/Navigation/Main.navmesh", navmesh(0))
    item.add_json("Project/Assets/Navigation/Main.navmesh.meta", meta("4e41000000000001", "NavMesh", "NavMesh"))
    item.entities.append(entity("e000000000000042", "Navigation", {
        "Transform": transform(), "Navigation": {"NavMesh": "4e41000000000001"}}))
    item.entities.append(entity("e000000000000043", "FrontDoor", {
        "Transform": transform(0, 0, 3), "NavPassage": {"Key": "Inn"}}))

    # M73 (decision 3H): a NavAccess holding a key no NavPassage of the scene holds.
    item = fixture("NAV_ACCESS_UNKNOWN_KEY")
    item.entities.append(entity("e000000000000043", "BackDoor", {
        "Transform": transform(0, 0, 3), "NavPassage": {"Key": "Inn"}}))
    item.entities.append(entity("e000000000000044", "Housekeeper", {
        "Transform": transform(2, 0, 0), "NavAccess": {"Keys": ["Inn", "Workshop"]}}))

    # M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3H): an occluding-layer name the
    # project's Physics.Layers does not declare; a portal in the middle of one room, both its sides in it; and an
    # occluder on an entity without a collider.
    item = fixture("AUDIO_OCCLUSION_UNKNOWN_LAYER")
    item.project["Audio"]["Occlusion"]["Layers"] = ["Walls"]
    item = fixture("AUDIO_PORTAL_ONE_ROOM")
    item.entities.append(entity("e000000000000003", "Hall", {"Transform": transform(0, 0, -20), "AudioRoom": {}}))
    item.entities.append(entity("e000000000000004", "Door", {"Transform": transform(0, 0, -20), "AudioPortal": {}}))
    item = fixture("AUDIO_OCCLUDER_NO_COLLIDER")
    item.entities.append(entity("e000000000000003", "Curtain", {
        "Transform": transform(0, 0, -20), "AudioOccluder": {"Material": "Cloth"}}))

    # M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): a hoist's rope to a load whose Length is above its MaxLength
    # (the drum holds less than the rope is authored to).
    item = fixture("PHYSICS_ROPE_INVALID")
    item.entities.append(body("e000000000000003", "Load", 0, "Dynamic"))
    hoist = body("e000000000000004", "Hoist", 3, "Kinematic")
    hoist["Components"]["Rope"] = {"ConnectedBody": "e000000000000003", "Length": 120, "MaxLength": 100}
    hoist["Components"] = {key: hoist["Components"][key] for key in COMPONENT_ORDER if key in hoist["Components"]}
    item.entities.append(hoist)

    return fixtures


README = """# Validation fixtures

Generated by `Tests/Data/Generate/MakeValidationFixtures.py`; do not edit by hand (ADR 0022 decision 11). Each
directory is named after the `project.validate` code it triggers, or `<CODE>.<Variant>` for a further fixture of that
code (`.2D`: the 2D world's composition, ADR 0032 decision 12; `.Tilemap`: a tilemap's palette sheets, its decision 23),
or `Clean`, the baseline that reports nothing.
`Project/` is a complete mini project; `Expected.json` lists every code it reports (`Codes`, sorted), whether the
validator test components are registered (`TestComponents`), the entities the test repeats into a scene (`Expand`)
and the deliberately malformed files (`NonCanonical`). The test "Validation: each fixture reports exactly its expected
codes" copies each project into a temporary directory, opens it, loads its assets (scenes and scripts excepted: the
validator and the script service check those) and runs `ProjectValidator::Validate` with the project scope; coverage
gate 6 requires a fixture for every code but the retired ones (`ProjectValidator::GetRetiredCodes`), which nothing
reports: `ASSET_VERTEX_COLORS_IGNORED` since GltfImporter version 2 imports `COLOR_0` (M23).

- `COMPONENT_MISSING_REQUIREMENT` and `ENTITY_DANGLING_REFERENCE` use the test components `ValidatorTarget` and
  `ValidatorFollower`: every built-in requirement is Transform, which every entity has.
- `PATH_CASE_MISMATCH` pairs `Grey.png` with `grey.png.meta`; the names differ in more than letter case, so git checks
  both out everywhere and the scan reports the mismatch on case-sensitive and case-insensitive file systems alike.
- `PHYSICS_LIMIT_EXCEEDED` and `PHYSICS_LIMIT_EXCEEDED.2D` (16,385 bodies) and `RENDER_LIGHT_LIMIT_EXCEEDED` (257
  lights) are expanded at test time.
- `ASSET_MISSING.Tilemap` and `ASSET_TYPE_MISMATCH.Tilemap` name a sprite sheet from a tilemap's palette. Sheets have no
  placeholder, so the asset manager logs nothing for them and only the validator reports them.
- `ANIMATION_NO_ANIMATOR`, `ANIMATION_SKELETON_MISMATCH`, `ANIMATION_ATTACHMENT_INVALID` and `ANIMATION_IK_INVALID`
  reference the meshes and skeletons of generated skinned glTF files by their sub-asset handles, so their `.meta` files
  fix the source handles.
- `ASSET_LOD_INVALID` imports the generated `LodMismatch.gltf` with `Lods` `FromGltf` in its `.meta`: one level has
  other submeshes than level 0, one draws another material and one leaves a gap in the `_LOD<n>` names, so those three
  are dropped.
- `SUBSCENE_NESTED` and `SUBSCENE_SETTINGS_IGNORED` name other scenes of their project (M50): the main scene is a world
  whose `SubScene` names an island scene (`Assets/Scenes/Island.scene`) or the main scene itself, and the codes are
  reported on the island's entities, in the island's file.
- `FOLIAGE_INVALID` and `FOLIAGE_OFF_TERRAIN` copy the generated `.foliage` instances and `.heightfield` of
  `Tests/Data/Assets/Foliage` (`MakeFoliageFixtures.py`): a layer without a mesh and one the Foliage does not define,
  and instances a raised terrain left off its surface.
- `GRAPH_INVALID` and `GRAPH_UNREACHABLE_NODE` hold a `.graph` source (a Script asset whose importer is Graph),
  which the validator reads itself; a graph reported `GRAPH_INVALID` is never also `ASSET_IMPORT_FAILED` for the same
  cause.
"""

# ---------------------------------------------------------------------------------------------------------------------
# The settings observation project (Tests/Data/Project/AllSettings.eproj names these files)
# ---------------------------------------------------------------------------------------------------------------------

OBSERVATION_SUITE = '''--!strict
-- Observes the suite settings of Tests/Data/Project/AllSettings.eproj through the runner (gate 8). Every case passes \
only
-- when its setting reached the session: the Scene, the Parameters, the scripted Clock (fewer frames than ticks), case
-- Isolation, CaseTimeoutTicks and SuiteTickLimit (the long cases outlast both defaults), its Locale (M38: the suite's
-- sessions start in it, not in the project's fr-CA) and ExpectQuit (the last case).
local LongCases = 31
local LongTicks = 1180

return Test.Suite("Main", function()
\tTest.Case("the suite runs in its scene", function()
\t\tTest.Expect(Scene.FindByName("Ball") ~= nil, "Main.scene has a Ball")
\tend)

\tTest.Case("parameters reach the scene", function()
\t\tlocal parameters = Scene.GetLoadParameters()
\t\tTest.ExpectEqual(parameters.Level, 2)
\t\tTest.ExpectNear(parameters.Time :: number, 61.25)
\tend)

\tTest.Case("a scripted clock does not step once per frame", function()
\t\tlocal frame, tick = Time.GetFrameCount(), Time.GetTick()
\t\tTest.WaitTicks(10)
\t\tTest.Expect(Time.GetFrameCount() - frame < Time.GetTick() - tick, "fewer frames than ticks")
\tend)

\tTest.Case("case isolation restarts the scene", function()
\t\tTest.Expect(Scene.FindByName("Marker") == nil, "no marker survives an earlier case")
\t\tScene.CreateEntity("Marker")
\tend)

\tTest.Case("case isolation restarts the scene again", function()
\t\tTest.Expect(Scene.FindByName("Marker") == nil, "no marker survives an earlier case")
\t\tScene.CreateEntity("Marker")
\tend)

\tfor index = 1, LongCases do
\t\tTest.Case("a long case " .. tostring(index), function()
\t\t\tTest.WaitTicks(LongTicks)
\t\tend)
\tend

\tTest.Case("the suite starts in its entry's locale", function()
\t\tTest.ExpectEqual(Loc.GetLocale(), "de")
\tend)

\tTest.Case("the suite quits with its expected code", function()
\t\tApplication.Quit(3)
\tend)
end)
'''

OBSERVATION_BEHAVIOUR = '''--!strict
local Probe = {}

function Probe.OnFixedUpdate(self: ScriptInstance, dt: number)
\tif Input.IsActionDown("Jump") then
\t\tself.Entity.Transform:Translate(vector.create(0, dt, 0))
\tend
\tlocal axis = Input.GetAxis("MoveX")
\tif axis ~= 0 then
\t\tself.Entity.Transform:Translate(vector.create(axis * dt, 0, 0))
\tend
end

return Script.Define("Probe", Probe)
'''


def observation_files() -> dict[str, bytes]:
    files: dict[str, bytes] = {}

    def add_json(path: str, document: dict[str, Any]) -> None:
        files[path] = canonical(document).encode("utf-8")

    main = scene("Main", [
        entity("0b5e000000000001", "Camera", {
            "Transform": transform(0, 2, 10), "Camera": {"Primary": True}, "AudioListener": {"Primary": True}}),
        entity("0b5e000000000002", "Sun", {"Transform": transform(0, 10, 0), "DirectionalLight": {"Intensity": 3}}),
        entity("0b5e000000000003", "Ball", {
            "Transform": transform(0, 5, 0), "RigidBody": {"Type": "Dynamic", "Layer": "Ball"},
            "SphereCollider": {"Radius": 0.5}}),
        entity("0b5e000000000004", "Probe", {
            "Transform": transform(),
            "Script": {"Scripts": [{"Script": "0b5e0000000000a3", "Fields": {}, "ExecutionOrder": 0}]}}),
        # SortingLayers.Layers: Front comes first and has the lower OrderInLayer, so only the declared layers draw Back
        # before it in the session's extraction.
        entity("0b5e000000000005", "Front", {
            "Transform": transform(), "SpriteRenderer": {"SortingLayer": "Foreground", "OrderInLayer": 0}}),
        # M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3B): the Back sprite draws in the
        # third render layer, so its mask shows the play session's extraction request carried the project's layers.
        entity("0b5e000000000006", "Back", {
            "Transform": transform(), "RenderLayer": {"Layer": "Monitor"},
            "SpriteRenderer": {"SortingLayer": "Background", "OrderInLayer": 5}}),
    ], seed=7)
    add_json("Assets/Scenes/Main.scene", main)
    add_json("Assets/Scenes/Main.scene.meta", meta("0b5e0000000000a1", "Scene", "Scene"))
    level = scene("Level2", [
        entity("0b5e000000000011", "Camera", {
            "Transform": transform(0, 2, 10), "Camera": {"Primary": True}, "AudioListener": {"Primary": True}}),
        entity("0b5e000000000012", "Sun", {"Transform": transform(0, 10, 0), "DirectionalLight": {"Intensity": 3}}),
    ])
    add_json("Assets/Scenes/Level2.scene", level)
    add_json("Assets/Scenes/Level2.scene.meta", meta("0b5e0000000000a2", "Scene", "Scene"))
    files["Assets/Scripts/Probe.luau"] = OBSERVATION_BEHAVIOUR.encode("utf-8")
    add_json("Assets/Scripts/Probe.luau.meta", meta("0b5e0000000000a3", "Script", "Script"))
    # The computed Assets.Load project.validate names while Export.PruneUnreferenced is on.
    files["Assets/Scripts/Loader.luau"] = COMPUTED_LOADER.encode("utf-8")
    add_json("Assets/Scripts/Loader.luau.meta", meta("0b5e0000000000a8", "Script", "Script"))
    files["Assets/Tests/Main.test.luau"] = OBSERVATION_SUITE.encode("utf-8")
    add_json("Assets/Tests/Main.test.luau.meta", meta("0b5e0000000000a4", "Script", "Script"))
    # The replay Testing.Replays' glob finds (the observation test lists it; a filtered run never verifies it).
    add_json("Assets/Tests/Replays/Main.replay", {
        "Format": "Replay", "Version": 6, "Scene": {"Handle": "0b5e0000000000a1", "Path": "Assets/Scenes/Main.scene"},
        "Parameters": {}, "Seed": 0, "FixedHz": 120, "EngineVersion": "0.1.0", "Config": "Editor", "SaveData": {},
        "Locale": "fr-CA", "Game": None, "Fingerprint": None, "Divergence": None,
        "Events": [], "Expect": [], "Checkpoints": [], "FinalTick": 1, "FinalStateHash": "0000000000000001"})
    add_json("Assets/Tests/Replays/Main.replay.meta", meta("0b5e0000000000a7", "Replay", "Replay"))
    files["Assets/Icon.png"] = checker_png(256)
    add_json("Assets/Icon.png.meta", meta("0b5e0000000000a5", "Texture", "Texture", TEXTURE_SETTINGS))
    # A file Export.Exclude's "Assets/Drafts/**" leaves out of an export.
    add_json("Assets/Drafts/Sketch.scene", scene("Sketch", []))
    add_json("Assets/Drafts/Sketch.scene.meta", meta("0b5e0000000000a6", "Scene", "Scene"))
    files[".luaurc"] = b'{\n\t"languageMode": "strict"\n}\n'
    return files


# ---------------------------------------------------------------------------------------------------------------------
# Output
# ---------------------------------------------------------------------------------------------------------------------


def outputs() -> dict[Path, dict[str, bytes]]:
    validation: dict[str, bytes] = {"README.md": README.encode("utf-8")}
    names = set()
    for item in validation_fixtures():
        if item.name in names:
            raise ValueError(f"fixture {item.name} is defined twice")
        names.add(item.name)
        # <CODE>.<Variant> is a further fixture of <CODE>.
        if item.name != "Clean" and item.name.split(".", 1)[0] not in item.codes:
            raise ValueError(f"fixture {item.name} must report its own code")
        validation.update(item.outputs())
    return {VALIDATION: validation, OBSERVATION: observation_files()}


def owned_files(root: Path) -> set[str]:
    if not root.is_dir():
        return set()
    return {path.relative_to(root).as_posix() for path in root.rglob("*") if path.is_file()}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     epilog="Exit codes: 0 fixtures generated or verified, 1 stale or extra files or "
                                            "an I/O failure, 2 usage error.")
    parser.add_argument("--check", action="store_true", help="compare with the committed files; write nothing")
    parser.add_argument("--json", action="store_true", help="print a machine-readable report")
    arguments = parser.parse_args()
    changed: list[str] = []
    extra: list[str] = []
    try:
        for root, files in outputs().items():
            label = root.relative_to(ROOT).as_posix()
            for relative, data in sorted(files.items()):
                path = root / relative
                if not path.is_file() or path.read_bytes() != data:
                    changed.append(f"{label}/{relative}")
                    if not arguments.check:
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_bytes(data)
            for relative in sorted(owned_files(root) - files.keys()):
                extra.append(f"{label}/{relative}")
                if not arguments.check:
                    (root / relative).unlink()
        if not arguments.check:
            for root in (VALIDATION, OBSERVATION):
                for directory in sorted((entry for entry in root.rglob("*") if entry.is_dir()),
                                        key=lambda entry: len(entry.parts), reverse=True):
                    if not any(directory.iterdir()):
                        directory.rmdir()
    except (OSError, ValueError) as error:
        if arguments.json:
            print(json.dumps({"ok": False, "error": str(error)}))
        else:
            print(f"Validation fixtures: {error}", file=sys.stderr)
        return 1
    success = not arguments.check or not (changed or extra)
    if arguments.json:
        print(json.dumps({"ok": success, "changed": changed, "extra": extra}))
    else:
        verb = "stale" if arguments.check else "written"
        removed = "extra" if arguments.check else "removed"
        print(f"Validation fixtures: {len(changed)} {verb} file(s), {len(extra)} {removed} file(s)")
        for name in changed + extra:
            print(f"  {name}")
    return 0 if success else 1


if __name__ == "__main__":
    sys.exit(main())
