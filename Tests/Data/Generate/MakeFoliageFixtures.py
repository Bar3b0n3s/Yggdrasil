#!/usr/bin/env python3
"""Generate the foliage fixtures in Tests/Data/Assets/Foliage (Roadmap M49, Docs/Decisions/0068-m49-scatter.md decisions
3A and 3I).

The files are binary sources written from their format definitions with the standard library only: a `.foliage` is the
magic "EFOL", the uint32 version 1, then the payload (uint32 LayerCount; per layer uint32 Count and Count instances of
f32x3 Position, int16x4 Rotation as snorm x, y, z, w and f32 Scale, little-endian; Asset/FoliageData.h), each layer in
canonical order; a `.heightfield` is the magic "EHFD", the uint32 version 1, the uint32 resolution and the uint16
samples, row 0 first (Asset/HeightfieldData.h). Nothing is downloaded and nothing is random.

The fixtures (paths relative to Tests/Data/Assets/Foliage), which MakeValidationFixtures.py copies into its fixtures:
  Meadow.foliage      three layers of one upright, unscaled instance each at (4, 0, 4): FOLIAGE_INVALID's, whose Foliage
                      gives layer 0 a mesh, layer 1 none, and defines no layer 2.
  Raised.heightfield  17 x 17 samples, 0 for the columns x < 8 and 32768 (half the height scale) from x = 8: a terrain a
                      resculpt raised on its +X half. FOLIAGE_OFF_TERRAIN's, laid over 16 x 16 metres at a height scale
                      of 8 metres, so the raised half stands 4 m up.
  Stranded.foliage    layer 0 (whose Foliage gives a SinkDepth of 0.5 m): an instance on the low half at (2, -0.5, 2),
                      on its surface less the sink, one stranded on the raised half at (12, -0.5, 2) and one past the
                      terrain's edge at (17, -0.5, 2); layer 1 (SinkDepth 0): one at (3, 0, 9) on the low half.
                      FOLIAGE_OFF_TERRAIN's: two of layer 0's three instances stand off the terrain.

Run from the repository root: `python Tests/Data/Generate/MakeFoliageFixtures.py` writes the files; `--check` compares
a fresh generation with the committed files and writes nothing; `--json` prints a machine-readable report on stdout.

Exit codes: 0 success, 1 --check found a difference or a file could not be written, 2 usage error.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from collections.abc import Callable
from pathlib import Path

OUTPUT_DIRECTORY = Path(__file__).resolve().parents[1] / "Assets" / "Foliage"

# An upright instance's rotation, the identity quaternion as int16 snorm (x, y, z, w).
IDENTITY = (0, 0, 0, 32767)

Instance = tuple[float, float, float]


def foliage(layers: list[list[Instance]]) -> bytes:
    """A `.foliage` source of upright, unscaled instances at the given positions, each layer already in canonical order
    (by 32 m cell along x then z, then by position)."""
    out = bytearray(b"EFOL" + struct.pack("<II", 1, len(layers)))
    for instances in layers:
        out += struct.pack("<I", len(instances))
        for x, y, z in instances:
            out += struct.pack("<3f4hf", x, y, z, *IDENTITY, 1.0)
    return bytes(out)


def heightfield(resolution: int, sample: Callable[[int, int], int]) -> bytes:
    """A `.heightfield` source of `resolution` x `resolution` samples, sample(x, z) at column x of row z."""
    out = bytearray(b"EHFD" + struct.pack("<II", 1, resolution))
    for z in range(resolution):
        for x in range(resolution):
            out += struct.pack("<H", sample(x, z))
    return bytes(out)


def make_meadow() -> bytes:
    return foliage([[(4.0, 0.0, 4.0)], [(4.0, 0.0, 4.0)], [(4.0, 0.0, 4.0)]])


def make_raised() -> bytes:
    return heightfield(17, lambda x, z: 0 if x < 8 else 32768)


def make_stranded() -> bytes:
    return foliage([[(2.0, -0.5, 2.0), (12.0, -0.5, 2.0), (17.0, -0.5, 2.0)], [(3.0, 0.0, 9.0)]])


# ---------------------------------------------------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------------------------------------------------

FIXTURES: dict[str, Callable[[], bytes]] = {
    "Meadow.foliage": make_meadow,
    "Raised.heightfield": make_raised,
    "Stranded.foliage": make_stranded,
}


def parse_arguments(arguments: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate the foliage fixtures in Tests/Data/Assets/Foliage.",
        epilog="Exit codes: 0 success, 1 --check found a difference or a file could not be written, 2 usage error.",
    )
    parser.add_argument("--check", action="store_true", help="compare with the committed files and write nothing")
    parser.add_argument("--json", action="store_true", help="print a machine-readable report on stdout")
    return parser.parse_args(arguments)


def generate(output: Path, check: bool) -> tuple[list[str], list[str]]:
    """Writes (or, with `check`, compares) every fixture under `output`; returns the files that differed and the
    errors."""
    differences: list[str] = []
    errors: list[str] = []
    for name, make in FIXTURES.items():
        content = make()
        path = output / name
        current = path.read_bytes() if path.is_file() else None
        if current == content:
            continue
        differences.append(name)
        if check:
            continue
        try:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
        except OSError as error:
            errors.append(f"{name}: {error}")
    return differences, errors


def main(arguments: list[str] | None = None) -> int:
    options = parse_arguments(arguments)
    differences, errors = generate(OUTPUT_DIRECTORY, options.check)
    failed = bool(errors) or (options.check and bool(differences))
    out = sys.stderr if options.json else sys.stdout
    verb = "differ from a fresh generation" if options.check else "written"
    for name in differences:
        print(f"  {name}: {verb}", file=out)
    for error in errors:
        print(f"  error: {error}", file=out)
    status = "FAILED" if failed else "passed"
    print(f"{status}: {len(FIXTURES)} foliage fixtures, {len(differences)} {verb}", file=out)
    if options.json:
        document = {"status": "failed" if failed else "passed", "check": options.check, "fixtures": sorted(FIXTURES),
                    "differences": differences, "errors": errors}
        print(json.dumps(document, indent=2))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
