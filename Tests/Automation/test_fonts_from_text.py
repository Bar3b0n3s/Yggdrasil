"""Fonts from text (M53, Docs/Decisions/0072-m53-fonts-from-text.md decision 3M; Skerries' brief S18): the Japanese font
fixture imported once with Ranges merged from a generated string table's characters (64 ranges, the smallest gaps merged
first, as a game's generator merges them) and once from the table itself (FontImportSettings.StringTables), compared
through asset.info's cookedBytes and font {atlasSize, glyphs}; a table edit that reimports the font; and ui.tree's lines
of a wrapped Japanese text, which follow UAX #14's line-start rules."""

from __future__ import annotations

import sys
import time
import unittest

from harness import REPOSITORY_ROOT, AutomationTestCase, engine_client

JAPANESE_FONT = REPOSITORY_ROOT / "Tests" / "Data" / "Assets" / "Fonts" / "NotoSansJP-Regular.otf"
TABLE = "Assets/Text/Journal.stringtable"
RANGES_FONT = "Assets/Fonts/Ranges/NotoSansJP-Regular.otf"
TABLE_FONT = "Assets/Fonts/Table/NotoSansJP-Regular.otf"
MAX_RANGES = 64
# How long each asset.import may take, the whole bake of a CJK font in a Debug editor among them (a bound on failure
# only: the client's default is 60 s).
IMPORT_DEADLINE_SECONDS = 600.0
# How long a reimport that a table edit starts may take before the test gives up (a bound on failure only).
REIMPORT_DEADLINE_SECONDS = 120.0


def journal_characters() -> list[str]:
    """The table's Japanese characters: the hiragana, a run of katakana and 160 ideographs spread over the CJK block (a
    stride of 37 codepoints from U+4E00), so merged ranges must cover gaps between them, as a game's text does."""
    hiragana = [chr(codepoint) for codepoint in range(0x3042, 0x3094)]
    katakana = [chr(codepoint) for codepoint in range(0x30A2, 0x30F4, 2)]
    ideographs = [chr(0x4E00 + 37 * index) for index in range(160)]
    return hiragana + katakana + ideographs


def journal_entries(characters: list[str]) -> list[dict]:
    """Entries of 24 characters each, an ideographic comma after every seventh and a full stop closing each, with an
    English line beside each Japanese one."""
    entries = []
    for start in range(0, len(characters), 24):
        text = ""
        for offset, character in enumerate(characters[start:start + 24]):
            text += character
            if offset % 7 == 6:
                text += "、"
        values = {"en": f"Line {start // 24}", "ja": text + "。"}
        entries.append({"Key": f"Journal.{start // 24:03d}", "Values": values})
    return entries


def merged_ranges(codepoints: set[int]) -> list[dict]:
    """The codepoints above Latin-1 as at most MAX_RANGES inclusive ranges, merging the two neighbours with the smallest
    gap first (the earlier pair on a tie)."""
    ranges = [[codepoint, codepoint] for codepoint in sorted(codepoint for codepoint in codepoints if codepoint > 0xFF)]
    while len(ranges) > MAX_RANGES:
        gaps = [ranges[index + 1][0] - ranges[index][1] for index in range(len(ranges) - 1)]
        smallest = gaps.index(min(gaps))
        ranges[smallest][1] = ranges[smallest + 1][1]
        del ranges[smallest + 1]
    return [{"First": first, "Last": last} for first, last in ranges]


class FontsFromTextTests(AutomationTestCase):
    """A CJK font baked from its game's string table."""

    def font_info(self, client: engine_client.EngineClient, asset: str) -> dict:
        info = client.call("asset.info", {"asset": asset})
        self.assertIsNotNone(info["font"], f"{asset} has a published font")
        self.assertGreater(info["cookedBytes"], 0, asset)
        return info

    def test_a_font_from_its_string_table_is_smaller_follows_the_table_and_wraps_by_uax_14(self) -> None:
        client, _ = self.open_editor_with_scene()
        characters = journal_characters()
        entries = journal_entries(characters)
        table = client.call("asset.create", {"type": "StringTable", "path": TABLE,
                                              "values": {"Locales": ["en", "ja"], "Entries": entries}})
        table_id = table["asset"]["id"]
        gathered = {ord(character) for entry in entries for value in entry["Values"].values() for character in value}
        ranges = merged_ranges(gathered)
        self.assertEqual(len(ranges), MAX_RANGES)
        covered = sum(entry["Last"] - entry["First"] + 1 for entry in ranges)
        self.assertGreater(covered, 4 * len([codepoint for codepoint in gathered if codepoint > 0xFF]))

        client.call("asset.import", {"source": str(JAPANESE_FONT), "destDir": "Assets/Fonts/Ranges",
                                     "settings": {"Ranges": ranges}}, timeout=IMPORT_DEADLINE_SECONDS)
        client.call("asset.import", {"source": str(JAPANESE_FONT), "destDir": "Assets/Fonts/Table",
                                     "settings": {"StringTables": [table_id], "Locales": ["ja"]}},
                    timeout=IMPORT_DEADLINE_SECONDS)
        # A canvas whose label draws a wrapped journal page in the table's font, so the fonts are loaded and measured.
        page = "".join(entry["Values"]["ja"] for entry in entries[:4])
        def label(name: str, x: int, font: str) -> dict:
            rect = {"AnchorMin": [0, 0], "AnchorMax": [0, 0], "Pivot": [0, 0], "Position": [x, 20], "Size": [420, 600]}
            text = {"Text": page, "Font": font, "Size": 28, "Wrap": True}
            return {"method": "entity.create", "params": {"name": name, "parent": {"$ref": "0.entity.id"},
                                                          "components": {"UiRect": rect, "UiText": text}}}

        client.call("edit.batch", {"label": "Journal", "ops": [
            {"method": "entity.create", "params": {"name": "Hud", "components": {"UiCanvas": {}}}},
            label("Page", 20, TABLE_FONT),
            label("Ranges", 500, RANGES_FONT),
        ]})
        listed = client.call("ui.tree", {"format": "Json", "width": 1280, "height": 720})

        # The table's font bakes its characters alone: a fraction of the merged ranges' bytes and a smaller atlas.
        from_ranges = self.font_info(client, RANGES_FONT)
        from_table = self.font_info(client, TABLE_FONT)
        self.assertLess(from_table["cookedBytes"], from_ranges["cookedBytes"])
        self.assertLess(from_table["font"]["atlasSize"], from_ranges["font"]["atlasSize"])
        self.assertLess(from_table["font"]["glyphs"], from_ranges["font"]["glyphs"])
        self.assertEqual(from_table["dependencies"], [], "the font references no table at run time")

        # ui.tree's lines of the wrapped page: several, joining to its text (no space to drop), and none starts with a
        # closing mark (UAX #14 keeps 、 and 。 at the end of the line before).
        elements = {element["name"]: element for element in listed["elements"]}
        lines = elements["Page"]["lines"]
        self.assertGreater(len(lines), 1, lines)
        self.assertEqual("".join(lines), page)
        for line in lines[1:]:
            self.assertFalse(line.startswith(("、", "。")), lines)

        # A table edit reimports the font: a new character is baked and the published font's version moves.
        version = from_table["version"]
        added = chr(0x9F8D)  # an ideograph none of the entries holds
        edited = entries + [{"Key": "Journal.new", "Values": {"en": "New", "ja": added + "。"}}]
        started = time.monotonic()
        client.call("asset.setProperties", {"asset": TABLE, "values": {"Locales": ["en", "ja"], "Entries": edited}})
        deadline = started + REIMPORT_DEADLINE_SECONDS
        while True:
            client.call("ui.tree", {"format": "Json", "width": 1280, "height": 720})
            reimported = client.call("asset.info", {"asset": TABLE_FONT})
            if reimported["version"] > version or time.monotonic() > deadline:
                break
        rebake_seconds = time.monotonic() - started
        self.assertGreater(reimported["version"], version, "the table's edit reimported the font")
        # The measurement ADR 0072 records (decision 1's rebake time and the sizes; ungated, never a pass condition).
        print(f"fonts from text: ranges {from_ranges['cookedBytes']} bytes, atlas {from_ranges['font']['atlasSize']}, "
              f"{from_ranges['font']['glyphs']} glyphs; table {from_table['cookedBytes']} bytes, atlas "
              f"{from_table['font']['atlasSize']}, {from_table['font']['glyphs']} glyphs; the table edit's rebake took "
              f"{rebake_seconds:.2f} s", file=sys.stderr, flush=True)
        self.assertGreater(reimported["font"]["glyphs"], from_table["font"]["glyphs"])
        self.assertGreater(reimported["cookedBytes"], from_table["cookedBytes"])


if __name__ == "__main__":
    unittest.main()
