# 0072 — M53 Fonts from text

- **Status:** accepted, the milestone's plan and record, in phase 9 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M53's builder amends this record on `milestone/m53` as each wave lands, in "The W53.1 record" to "The W53.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-11-26.
- **Decided by:**
  - the product owner: the program, M53's design default and its place in phase 9 (ADR 0060 decisions 2 and 4), libunibreak's approval (ADR 0060 decision 5, "The owner's answers" 2) and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's questions (decision 4) and the reservation needs, recorded by the lead.
- **Base:** main `998121a2`, engine 0.9.0, with phase 9's setup (`Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md`) to land before the fork. Every value this record calls today's was read from the code and data at `998121a2`. Line numbers are at `998121a2`; the setup and phase 9's documents commit move some (the setup's item 8 edits `AssetMethods`, where M53 appends), and the builder re-reads its regions on the fork base.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11, 12 and 17; ADR 0051;
  - ADR 0060 decisions 2, 4, 5, 6, 7 and 9, and its owner's answers 2 and 8; ADR 0067 (the setup);
  - ADR 0033 (M22: decisions 6, 10, 11 and 41 to 44, the measurement layer, string tables, `Loc`, HarfBuzz and SheenBidi, FontImporter 5); ADR 0055 (M38's session locale); ADR 0024 decision 8 (the notices);
  - Architecture §2.2, §3, §6.10, §7.4, §7.5, §8.10, §13.5, §13.7 and §15.
- **Brief:** Skerries' S18 (`Projects/Skerries/Design/EngineTasks/S18-FontsFromText.md`, medium priority), with its count of 2026-11-23 (384 Japanese characters, 6,799 codepoints in 60 ranges, a 68.7 MB cooked font).
- **Research:** `bin/Reviews/P8/research/ui.md`, its S18 part. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.**
  1. A font that bakes exactly the characters its game's text uses, gathered at import from named string tables (and literal UI texts), without the 64-range cap, deterministically.
  2. UAX #14 line breaking, so ideographs break between characters and the line-start and line-end prohibitions hold, "with Latin text breaking exactly as today".
  3. `Loc` listing a table's locales and keys "in the table's order".
  - **Its checks:** the Japanese fallback imported from the string table alone, its cooked size reported and a fraction of today's, the language screenshots unchanged; a wrapped Japanese journal note with no line starting with `。` or `、` (`ui_tree`'s lines); the Language button and the strings suite reading the table, with `Text.Locales` and `StringKeys.luau` gone.
- **What the engine has today** (each fact checked at `998121a2`):
  - **The bake.** ASCII and Latin-1 always (`FontCharacterSet`, `AssetPipeline/Importers/FontImporter.cpp:53`), plus `Ranges`: at most 64 ranges and 65,536 codepoints (`FontImporter.h:23-26`), sorted and unique (`GetCharacterSet`, `FontImporter.cpp:150-167`), plus the glyphs HarfBuzz's closure reaches, packed into the smallest power-of-two square up to 16,384 (`PackAtlas`, `:252-262`). `FontImportSettings` holds `PixelSize`, `Spread`, `Ranges` and `Fallbacks` (`FontImporter.h:40-52`); `FontImporter::Version` is 5 (`:103`). The import's `Dependencies` are its `Fallbacks` (`FontImporter.cpp:409`), and its cooked header names the importer version (`CookFont(font, Version)`, `:408`).
  - **Reads during an import.** `ImportContext::ReadDependency` records a path and its XXH64, so a cached import is valid only while the file is unchanged, and `FindAsset(handle)` records the lookup (`AssetPipeline/IAssetImporter.h:113-126`). `ScriptImporter` already reads other assets' sources this way (`Importers/ScriptImporter.cpp:26-46`). The editor reimports every import that read a written file (`FindImportsUsing`, `EditorAssetManager.cpp:936-951`, called by `OnFileWritten`, `:976-991`). Only a read of another asset's *dependency file* fails (`CheckDependencyOwners`, `:284-303`). `ListDependencyFiles` names files that become the source's dependency metas in a batch (`IAssetImporter.h:202-207`), so a font must never list a string table there.
  - **The `.meta`.** Its `Settings` hold every field of the importer's struct in registry order, and `ImporterVersion` is informational (`Asset/AssetMetadata.h:20-26`, `:76-78`); `project.upgrade` re-saves every `.meta` canonically (`EditorCore/Automation/ProjectMethods.cpp:822`). Tracked fonts: FeatureTest's 9, each with its `.meta` (`Assets/Fonts/GoldenUiScripts/` 4, `Assets/Formats/Fonts/` 2, `Assets/Ui/FallbackFonts/` 2, `Assets/Ui/Fonts/` 1), and the built-in `Resources/Fonts/Inter-Regular.ttf`; no demo holds a font.
  - **Line breaking.** `MeasureText` step 5 breaks "at the spaces between clusters" (`Renderer/TextMeasurement.h:51`; `TextWrap::Word`, `:74`): an opportunity is a U+0020 cluster after a non-space, the break space belongs to neither line, else a word wider than the line breaks between clusters (`TextMeasurement.cpp:34-43`, `BreakLine` `:378-429`, the loop `:611-644`). HarfBuzz and SheenBidi are private to Renderer (`Scripts/ModuleRules.json`, Renderer's `ThirdParty.Private`). The frozen `TextLayout` (the `Text` component) does not wrap at all (`Renderer/TextLayout.h`), so the brief concerns `UiText` alone, whose `Wrap` defaults on (`Scene/Components/UiTextComponent.h:38`; its description "Whether lines break at spaces", `Scene/Registration/UiRegistration.cpp:247`). Text measurement reaches no state hash: Scene may include only the four snapshot headers (`ModuleRules.json`'s `SnapshotHeaders`), not `TextMeasurement.h`.
  - **String tables.** Locales in the table's order, the first the fallback; entries in authored order in the file and sorted by key bytes once cooked (`Asset/StringTableData.h:78-81`, `:146-152`); at most 64 locales, 65,536 entries and 16 KiB a value (`:49-53`). `StringTableImporter` parses strictly with the context's registry (`Importers/StringTableImporter.cpp:25`).
  - **`Loc`** has `Get`, `Has`, `GetLocale` and `SetLocale` (`Scripting/Bindings/Loc.cpp:158-184`; `Resources/Scripting/Engine.d.luau:2362-2371`), `Get` and `Has` loading their table through `LoadStringTable` (`Loc.cpp:33-70`). `SaveData.GetKeys() -> {string}`, "sorted by their bytes", is the precedent for a listing (`Bindings/SaveData.cpp:130`).
  - **Observation.** `ui.tree` reports `textBounds` and `textOverflows` from `MeasureText` (`Automation/Methods/UiMethods.cpp:331-375`; `UiTreeEntry` ends with `PresentationText`, `UiMethods.h:80-84`, registered at `UiMethods.cpp:805`) but no lines. `asset.info`'s `AssetInfoResult` ends with `State` and `Version` (`EditorCore/Automation/AssetMethods.h:71-85`, `.cpp:2021-2022`) and reports no size; `ui.tree` is an MCP tool, `asset.info` is not (`Tools/MCP/catalog.json`). The editor's published artifact keeps its XXH64 only (`LoadedArtifact`, `EditorAssetManager.cpp:48-52`, filled at `:1318` and `:1590`).
  - **libunibreak upstream** (official repository, read 2026-11-26): `libunibreak_8_0` (2026-09-15, `28a2756b`) and `libunibreak_8_0_1` (2026-11-16, `ff24f284a567a006c183b3507b6c650d6ec68b94`), whose notes fix "an out-of-bounds write in line breaking for some quotation and decimal-mark sequences", with no API change. Unicode 17.0, UAX #14 revision 55 (`src/linebreak.h`). `init_linebreak()` "does nothing" (kept for binary compatibility); per-call state lives on the stack, with no `malloc` and no floating point or locale call (`src/linebreak.c`). `lang` NULL resolves CJ to ID (CSS "normal": a small kana may start a line); the documented `-strict` suffix resolves CJ to NS, UAX #14's LB1 default, and upstream's own conformance run of `LineBreakTest.txt` passes `"-strict"` (`src/tests.c`). `src/` also holds `LineBreakTest.txt` and the word and grapheme breakers. Licence zlib (`LICENCE`); `UNIBREAK_VERSION` 0x0800 (`src/unibreakbase.h`); the only configuration macros are `UNIBREAK_UTF_TYPES_DEFINED` and `UB_LB25_OPT_HACK`.
  - **Fixtures.** `Tests/Data/Assets/Fonts/NotoSansJP-Regular.otf` (Noto Sans CJK 2.004's Japanese subset, 4,533,028 bytes, `Tests/Data/LICENSES.md:36`); `Tests/Data/Assets/StringTables/Dialogue.stringtable` (`en-US`, `de`, `ja`; `Hud.Score` without `ja`, with a tab). FeatureTest's `UiScriptsGolden.jsonl` imports NotoSansJP with 15 ranges, and its `UiCjk` scene's `Wrapped` text ("こんにちは、世界！ Hello, world! こんにちは、世界！", 28 px in a 592-pixel rectangle) wraps today at the space after "world!".
  - **The setup (ADR 0067).** Its item 8 changes how automation resolves asset references by path, which `asset.info` uses; M53 only appends result fields over it. Its item 7 re-baselines the goldens with map-less lit surfaces before the fork, which of the UI goldens only `UiWorld` holds (its lit ground and pillar); M53's golden baseline is the setup's. Its other items touch nothing M53 changes.
- **Corrections to the brief** (each goes to the Skerries session through the product owner at the phase's end; the first four are ADR 0060 decision 9's):
  - **Atlas size.** With 384 characters plus the always-baked ASCII and Latin-1 (191), the set should fit a 2,048-pixel atlas against today's 8,192: about a sixteenth (an estimate; W53.2 measures it on the JP fixture).
  - **Latin breaking.** "Exactly as today" holds at spaces. UAX #14 also breaks after a hyphen, a dash or a slash before letters, after `!` or `?` before letters, around ideographs and emoji, and at U+200B; a soft hyphen breaks without drawing a hyphen.
  - **Key order.** `Loc.GetKeys` returns byte order (the cooked order); `Loc.GetLocales` keeps the table's order, so the Language button's order is the table's.
  - **Literal UI texts.** A font takes an explicit `Characters` string; reading scenes and prefabs would rebake the font at every scene edit.
  - **"Recorded as dependencies."** The tables are recorded as the import's reads (the cache and the editor's reimport follow them), not as asset dependencies: the cooked font references no table at run time.
  - **"Its cooked size reported by the import."** `asset.info` reports it after the import (`engine_call`, since `asset.info` is not an MCP tool).
  - **"In the strings suite (`ui_tree`'s lines)."** A suite cannot read lines; `ui_tree`'s `lines` on the scene is the check.

## Decisions

### 1. Scope

S18, as one milestone M53 in phase 9, landing first in the ledger's train order (ADR 0060 decision 2, "any"). It delivers:
- libunibreak vendored, and UAX #14 line breaking in `MeasureText` with today's space handling kept;
- FontImporter version 6: a font gathers its characters from string tables, a locale filter and a `Characters` string, and rebakes when a table changes;
- `Loc.GetLocales` and `Loc.GetKeys`;
- `ui.tree`'s text lines, and `asset.info`'s cooked size and font atlas;
- FeatureTest coverage in every mode, the conformance oracle, the Python cases and the documents.

**Out** (`Docs/Backlog.md` §2 at landing):
- language-tailored line breaking (a locale passed to the breaker, CSS's loose and normal modes, Korean spacing rules);
- hyphenation, and a hyphen drawn at a soft-hyphen break;
- a suite-readable text lines API (the research's `Test.GetTextLines`);
- `Loc.GetKeys` in authored order (a cooked string table format 2);
- a fallback font without ASCII and Latin-1 (the research's `BaseCharacters`);
- rectangular font atlases;
- scanning scenes and prefabs for literal texts;
- a report of gathered characters that no font of a chain draws;
- wrapping in the `Text` component (its frozen `TextLayout`).

**Accepted at landing** (§6):
- UAX #14's Latin opportunities above, and a soft hyphen's break without a hyphen.
- Ambiguous-width characters break as alphabetic and CJ as NS (LB1's default resolution), whatever the text's language.
- Only a line feed forces a line; another mandatory break (U+2028, U+2029, U+0085, VT, FF), where a font draws it, is an ordinary opportunity.
- libunibreak's Unicode 17.0 line-break data beside SheenBidi 2.9.0's and HarfBuzz's data: characters added between them may differ.
- A table edit rebakes every font that gathers from it (editor time; seconds for a CJK font, an estimate UNVERIFIED until W53.2 measures it on the JP fixture).
- `Docs/Backlog.md:280`'s row (range glyphs not kerned in the `Text` component) extends to gathered glyphs.

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 9 | M53 | Fonts from text | S18 | first in phase 9's fixed train order (M53, M50, M51, M49, M52; ADR 0060's phase 9 ledger; decision 2: any): its build files before M51's Detour define, its font metas and `UiCjk`'s re-baseline before M49's and M52's goldens | the batch's `CI.py --require-clang-cl` | ~6 (W53.1 ~2.5, W53.2 ~2.5, W53.3 ~1), +0.5 at risk |

One builder, on `milestone/m53` in `D:/Engine/.claude/worktrees/m53` from main once the setup has landed, works the waves in order:
- **W53.1, UAX #14 line breaking (Renderer, vendoring):**
  - `Vendor/libunibreak/` with its `VENDOR.md`, premake project, `UseLibunibreak()`, `ModuleRules.json`'s entry and restriction, `CheckBuildConfig.py`'s family and precise model with its fixture (decision 5); the approvals row's pin is the lead's, set before the fork (phase 9's documents commit amends `Docs/Decisions/0001-approvals.md:34` to 8.0.1); this wave confirms the tag's commit and records the SHA-256s in `VENDOR.md`;
  - `Renderer/TextLineBreaks.{h,cpp}` and the conformance oracle with its Unicode fixture;
  - `MeasureText`'s breaking (decision 3C), `UiText.Wrap`'s description, `ui.tree`'s `lines`;
  - the unit cases; a filtered UI golden run, re-baselining `UiCjk` with the golden-images skill's review.
- **W53.2, fonts from text and `Loc` (AssetPipeline, Scripting, EditorCore):**
  - FontImporter version 6: the three settings, gathering, limits and errors (decisions 3D to 3F);
  - `LoadedArtifact`'s cooked byte count and `asset.info`'s fields;
  - `Loc.GetLocales` and `Loc.GetKeys`;
  - FeatureTest regenerated (`Scaffold.py`: the font metas' canonical form, the replays' font fingerprints), the unit and editor cases, the size measured on the JP fixture.
- **W53.3, coverage, tools and documents:** the `FontsFromText` scaffold and suite; `test_fonts_from_text.py`; Architecture, the Backlog, the skills and the generated references.

Numbering: phase 9's ADRs are 0068 to 0072 in milestone order, not train order; M53's is 0072.

### 3. Design defaults: M53 Fonts from text

**What M53 adds:** a vendored library; a public Renderer header; three import settings and an importer version; two `Loc` functions; result fields on two methods; one FeatureTest scaffold; one Unicode fixture.

**What it does not add:** a component, category, field or enum value; a validation code; a settings section; a namespace, proxy, callback or `IScriptHost`/`IScriptTestHost` member; an automation method or MCP tool; a stats row, pass, pipeline or program; a snapshot member or shader struct; a format version other than the importer's; a state-hash block; a fuzz target; a golden; a perf metric.

- **A. libunibreak.** Vendored per decision 5, private to Renderer and restricted to `Engine/Source/Engine/Renderer/TextLineBreaks.cpp`, its one includer. It keeps no process-level state (`init_linebreak()` is a no-op, never called), so `ProcessContext` is unchanged (§3 rule 5).
- **B. `Renderer/TextLineBreaks.h`** (new, public; includes only the standard library, no libunibreak type):
  - `enum class TextLineBreak : uint8_t { None, Allowed, Mandatory }`;
  - `[[nodiscard]] std::vector<TextLineBreak> FindTextLineBreaks(std::span<const uint32_t> codepoints)`: the UAX #14 opportunity after each codepoint (Unicode 17.0, rule LB1's default resolution: libunibreak's `set_linebreaks_utf32` with the constant `lang` `"-strict"`, never a locale), the last always `Mandatory` (LB3: libunibreak's `INDETERMINATE` end maps to it). A surrogate or a value above U+10FFFF is read as U+FFFD first. Pure, thread-safe, identical in every configuration. Empty input gives an empty result.
- **C. `MeasureText`'s breaking** (step 5 of `TextMeasurement.h`, rewritten; `BreakLine` keeps its shape):
  - Per paragraph, only when it wraps (`TextWrap::Word` with a finite positive `MaxWidth`), `FindTextLineBreaks` of the paragraph's drawn codepoints in logical order (skipped codepoints take no part, as in bidi and shaping). Unwrapped text computes nothing new.
  - A line may end before cluster k when the opportunity after the codepoint before k's first is `Allowed` or `Mandatory`; an opportunity inside a cluster is never taken.
  - **Space handling kept:** an opportunity that follows a run of U+0020 clusters is taken at the run's first space, which belongs to neither line, and the run's further spaces start the next line, as today (`TextMeasurement.cpp:41-42`). Any other opportunity keeps every byte: the line ends at cluster k's first byte and the next starts there.
  - The choice is today's: the last opportunity whose line fits `MaxWidth`, else the first, else (nothing fits) between two clusters; a line never wraps before its first cluster that is not a space, and spaces never end a line themselves. A mandatory opportunity inside a paragraph is read as `Allowed` (decision 1's limit).
  - Bidi reordering stays after breaking (step 6 unchanged). The kinsoku the brief names holds by UAX #14: no line starts with CL (`。`, `、`, `」`), CP, EX (`！`, `？`), IN (`…`) or NS (small kana, `ー`, `々`, `・`), and none ends with OP (`「`, `（`).
  - The header, `TextWrap::Word`'s comment, the file comment's rules, `UiTextComponent.h:38`'s comment and `UiText.Wrap`'s description ("Whether lines break at UAX #14's line-break opportunities, such as between words and between ideographs, to fit the rectangle's width.") say so.
- **D. The bake: FontImporter version 6.** `FontImportSettings` gains, after `Fallbacks`, in registry order:
  - `StringTables`: `std::vector<TypedAssetHandle<AssetType::StringTable>>`, at most `MaxFontStringTables` (64), none null; named by id as `Fallbacks` are (scaffolds use `$ref`).
  - `Locales`: `std::vector<std::string>`, at most 64, each a locale tag (`IsLocaleTag`, `StringTableData.h:101`), unique ignoring ASCII case; empty selects every locale of each table.
  - `Characters`: a UTF-8 string of extra characters, at most `MaxFontCharacterBytes` (16,384, `MaxStringTableValueBytes`'s bound).
  - `FontCharacterRange` and the other fields are unchanged. The Validate hook checks the counts, nulls, tags and `Characters`' UTF-8; the Generate hook keeps the registry suite's random settings valid (lists cut, nulls dropped, tags made valid and unique, `Characters` cut at a UTF-8 boundary).
- **E. Gathering.**
  - For each table in order: `FindAsset(handle)` must find a standalone `StringTable` asset; then `ReadDependency` of its source, parsed by `StringTableFromText` with the context's registry, strictly, as its own importer parses it. Both are recorded, so a table edit, move or deletion invalidates the import and the editor reimports the font. `ListDependencyFiles` stays empty, and no table joins `Import.Dependencies`.
  - From each table, for each entry and each chosen locale (exact tag ignoring ASCII case), the value `Loc.Get` would return there: the entry's value for that locale, or its fallback's when it has none.
  - The baked set is `FontCharacterSet`, `Ranges`, `Characters` and the gathered values' codepoints, controls (U+0000 to U+001F, U+007F to U+009F) left out, sorted and unique: order-free and deterministic. Codepoints the font lacks are left out, as today. HarfBuzz's closure, the packer and the subset then run as in version 5.
  - **Unchanged settings bake version 5's payload byte for byte;** only the cooked header's importer version moves (decision 6).
- **F. Errors** (the import fails; nothing is baked with missing glyphs):
  - a table that does not resolve, is not a standalone string table or does not parse: a located Validation error under `/StringTables/<i>`, the table's own error as context;
  - a `Locales` entry no listed table holds, or `Locales` without `StringTables`: located under `/Locales/<i>` or `/Locales`;
  - beyond ASCII and Latin-1, a baked set of more than `MaxFontRangeCodepoints` (65,536): located under `/StringTables`; the atlas limit (`MaxFontAtlasSize`) still fails as today, with the hint naming `Characters` and the tables.
- **G. `Loc`** (registered after `SetLocale`, `Loc.cpp:178`; both read-only, `Mutates` false, in every mode, through `LoadStringTable`, raising its located errors for an asset that is not a loadable string table):
  - `Loc.GetLocales(table: AssetRef) -> {string}`: the table's locales in its order, the fallback first.
  - `Loc.GetKeys(table: AssetRef) -> {string}`: every key, sorted by its bytes (the cooked order, as `SaveData.GetKeys`).
- **H. `ui.tree`'s lines.** `UiTreeEntry` appends `Lines` (`std::vector<std::string>`, registered as `lines` directly after `presentationText`, `UiMethods.cpp:805`; M52's `rawImage` follows): each line's text by its `[ByteBegin, ByteEnd)` from the measurement `MeasureUiTreeText` already makes, of what the element draws (its presentation text when set), each cut as `Text` is (256 bytes, `UiMethods.cpp:68`); empty when it draws no text. `UiTreeTextBox` (`:242-246`) carries them. The text outline is unchanged.
- **I. `asset.info`.** `AssetInfoResult` appends, after `Version`:
  - `CookedBytes` (`uint64_t`, `cookedBytes`): the size of the cooked artifact the asset manager last published for the asset; 0 for a dependency file, a procedural built-in, or an asset not yet imported or whose import failed (`asset.info` never imports). `LoadedArtifact` gains the byte count where it is filled (`EditorAssetManager.cpp:1318`, `:1590`), read through a new `EditorAssetManager::GetCookedSize(handle)`.
  - `Font` (`font`, an optional registry struct `AssetFontInfo {AtlasSize, Glyphs}`): a loaded font's atlas side and glyph count (`FontData::AtlasWidth`, `IndexedGlyphs.size()`); null for every other type.
- **J. The editor.** The generic import-settings inspector shows the three fields (the tables as asset pickers); no custom UI. `asset.setImportSettings` and `asset.import {settings}` take them.
- **K. Validation, stats, perf.** No validation code: every error is the import's, reported as `ASSET_IMPORT_FAILED`. No stats row or perf metric. W53.1 measures the break pass's cost on a 1,000-character Japanese page through `profiler.capture`'s Ui pass zone and records it, ungated, in the W53.1 record; a measurement cache stays §6's row (`Backlog.md:288`).
- **L. FeatureTest** (M53's IdSeed block 5000-5099 from phase 9's ledger; one scaffold, every gate in each mode the feature supports):
  - **`FontsFromText.jsonl`** (5001, `Renderer` none): `asset.create` of `Assets/Localization/FontsFromText.stringtable` (`en`, `he`, `ja`, an entry without `he`); `asset.import` of `Scaffold/Sources/Fonts/NotoSansHebrew-Regular.ttf` (16,836 bytes, so no second 4.5 MB JP copy is committed) into `Assets/Fonts/FontsFromText/` with `StringTables` (the table), `Locales` `["he"]` and `Characters` (one Hebrew codepoint no value holds); `FontsFromText.scene` with a canvas and a `UiText` in that font; its suite `FontsFromText`, bound in `Suites.jsonl` in the Editor, Release and Dist modes: `Loc.GetLocales` equals `{"en", "he", "ja"}`, `Loc.GetKeys` is byte-ordered, the text set through the proxy from `Loc.Get` in the suite's `he` locale, and `Assets.Load` of the font is a Font (gate 9's FontImporter loads with the new settings in every mode).
  - Gates: 2 (`Loc.GetLocales`, `Loc.GetKeys`), 7 (every description); nothing new for 1, 1b, 3 to 6 or 8.
- **M. Python.** `Tests/Automation/test_fonts_from_text.py`, on a project of its own: the JP fixture imported with ranges merged from a generated table's characters (64 ranges, the smallest gaps first, as Skerries' generator) and from that table: the table's `cookedBytes` is the smaller and its `font.atlasSize` too; a table edit reimports the font (`asset.info`'s `version` moves, `font.glyphs` grows); `ui.tree`'s `lines` of a wrapped Japanese text join to its text, number more than one, and none starts with `。` or `、`.
- **N. Documents.**
  - **Architecture:** §2.2 (the `UseLibunibreak()` row, the include list, the precise-model list); §3 (Renderer's private libraries, rule 3's list, rule 5's statement that libunibreak keeps no state); §6.10 (listing a table); §7.4 (the FontImporter row: version 6 and gathering); §8.10 (UAX #14 in the measurement paragraph); §13.5 and §13.7 (`ui.tree`'s `lines`, `asset.info`'s fields); §15.5 (the scene's row).
  - **The Roadmap's M53 section.**
  - **`Docs/Backlog.md`:** §2 and §6 (decision 1); the Localization row (`:105`) loses `Loc.GetLocales(table)`; §6's rows `:280`, `:287` (CJK fonts from tables) and `:288` (the break pass).
  - **Header comments** of `TextMeasurement.h`, `TextLineBreaks.h`, `FontImporter.h`, `UiTextComponent.h` and `UiMethods.h`.
  - **The skills:** game-building `ui.md` (`Wrap` at `:53`; CJK fonts from tables at `:77-82`); luau-gameplay `languages.md` (a language menu from `Loc.GetLocales`); game-debugging (a missing glyph: gather from the table; `cookedBytes`).
  - **`Tests/Data/LICENSES.md`** (the Unicode fixture); the approvals row's pin (the lead's, amended to 8.0.1 in phase 9's documents commit); AGENTS.md's public-header and ABI lists, which already lack meshoptimizer (the lead's file).
  - **The generated references** (`Methods.json`, `Engine.d.luau`, `catalog.json`'s `ui_tree`).

### 4. The research's questions, decided

The owner answered the research's two S18 questions (ADR 0060 answers 2 and 8):
1. **libunibreak or a first-party UAX #14:** libunibreak, approved. The fallback stays the first-party implementation (+1.5 sessions).
2. **UAX #14 as written, or Latin tailored to spaces:** as written, with today's space handling kept; any golden that moves is reviewed and regenerated.
3. **`Loc.GetKeys`' order:** byte-wise, no format change (ADR 0060 decision 9).

The choices the research left open, or where this record departs from it:
4. **The pin is `libunibreak_8_0_1`, not `libunibreak_8_0`.** 8.0.1 fixes an out-of-bounds write in 8.0's line breaker with no API change; the research's "older than two weeks" is no repository rule. The approvals row named "libunibreak 8.0 (the release pinned at M53's first wave)"; the lead amends it, and ADR 0060 decision 5's table, in phase 9's documents commit to "8.0.1, a patch release of the approved 8.0 (upstream's fix of an out-of-bounds write in the line breaker, no API change)", within the owner's approval (same licence and API; ADR 0060, the owner's answer 2).
5. **`lang` is `"-strict"`, not NULL.** NULL resolves CJ to ID, so a small kana could start a line, which the brief forbids; `-strict` gives UAX #14's LB1 default, no language table, and is how upstream runs the conformance file. It is a constant, so breaking never depends on a locale.
6. **No `BaseCharacters`.** ADR 0060 decision 9 keeps ASCII and Latin-1 always baked, and at 384 characters the base set does not change the 2,048 side (estimate).
7. **No `Test.GetTextLines`.** ADR 0060 decision 4 lists `ui.tree`'s lines alone, the brief's check names them, and a suite read would need an `IScriptTestHost` member in `PlaySession` and `FeatureTestRunner` and `ui.tree`'s measurement moved below Automation. A §2 row.
8. **The oracle expects no difference.** It runs on `FindTextLineBreaks`, before the space handling of `BreakLine`, so no line of `LineBreakTest.txt` is an expected difference (the research listed the space rule's).
9. **The locale filter takes what `Loc.Get` returns:** a chosen locale's value, or the fallback's for an entry without one, so every string a game can show in that locale is baked.
10. **FeatureTest's gathered font is the Hebrew fixture,** so the scaffold commits 16 KB rather than a second 4.5 MB Japanese copy; the Japanese size and lines are the Python case's, on its own project.
11. **Mandatory breaks other than the line feed are ordinary opportunities,** so only `\n` forces a line, as today.
12. **The vendoring is the first wave,** as the approvals row's wording has it; the research put the bake first.

### 5. Approvals

libunibreak is approved (ADR 0060 decision 5 and answer 2; `Docs/Decisions/0001-approvals.md:34`, whose pin the lead amends to 8.0.1 in phase 9's documents commit, decision 4): zlib, from the official upstream `https://github.com/adah1972/libunibreak`; the fallback is a first-party UAX #14. The builder's `Vendor/libunibreak/` duties, meshoptimizer's and SheenBidi's model:
- **The pin:** tag `libunibreak_8_0_1`, commit `ff24f284a567a006c183b3507b6c650d6ec68b94` (decision 4), fetched with `git clone -c core.autocrlf=false --depth 1 --branch libunibreak_8_0_1`; the SHA-256 of every kept file in `VENDOR.md`; `LICENCE` verbatim.
- **The files:** the line breaker's closure of `src/` kept unmodified: `linebreak.{c,h}`, `linebreakdata.c`, `linebreakdef.{c,h}`, `linebreakauxdata.c` (which `linebreak.c` includes), `eastasianwidthdef.{c,h}`, `eastasianwidthdata.c`, `unibreakbase.{c,h}`, `unibreakdef.{c,h}`, and the emoji files only if the line breaker's closure includes them (the first link decides, and `VENDOR.md` lists every kept file). Removed: the word and grapheme breakers, the generators (`*.py`, `*.sed`, `*.tmpl`), the test programs and test data (`LineBreakTest.txt` is the engine's fixture, below), `Makefile*`, the autotools files, `doc/`, `tools/` and the dotfiles. No local modification.
- **The build** (`Vendor/libunibreak/premake5.lua`): a C static library `libunibreak` of the kept `.c` files but `linebreakauxdata.c` (included, not compiled), no defines (`UNIBREAK_UTF_TYPES_DEFINED` and `UB_LB25_OPT_HACK` keep their defaults), the compiler's default warning level, warning-free in Debug, Release and Dist with MSVC 14.51 and the clang-cl portability builds; precise floating point without contraction, as SheenBidi (the library computes no float; the rule keeps it so). `assert` is active in Debug and Release and checks libunibreak's own preconditions, which the adapter meets.
- **The checks:** `Scripts/CheckBuildConfig.py`'s `VENDOR_ABI_FAMILIES` gains `"libunibreak": DefineFamily(prefixes=("UNIBREAK_", "UB_"))` and `PRECISE_VENDOR_PROJECTS` gains `"libunibreak"`, with the seeded fixture `Tests/Data/BuildConfig/FastMathLibunibreak` and its pattern in `Scripts/Lib/scripts.py`.
- **The consumers:** `IncludeDir["libunibreak"]` and `UseLibunibreak()` in `Dependencies.lua` (the include directory, `links { "libunibreak" }` for linking kinds), copied verbatim from `VENDOR.md`, called by `Engine/premake5.lua`, `Editor/premake5.lua` (both projects), `Tests/premake5.lua` and `UseRuntimeDependencies()` (so RuntimeCore, the Runtime and a game's native module link it); `premake5.lua` includes `Vendor/libunibreak` after `Vendor/meshoptimizer` (`:93`); `Scripts/ModuleRules.json`'s `ThirdParty` gains `libunibreak` (`["Vendor/libunibreak/src"]`), Renderer's `ThirdParty.Private` gains it, and a Renderer `RestrictedThirdParty` restricts it to `Engine/Source/Engine/Renderer/TextLineBreaks.cpp`, with the Renderer row's note.
- **The notices:** a "## Notices" section with Name `libunibreak`, Version `8.0.1 ff24f284…`, License `Zlib`, Shipped `yes` (the Runtime links it), Projects `libunibreak`, License files `LICENCE`. Upstream's README notes that its tables derive from the Unicode data, as SheenBidi's and HarfBuzz's do, whose notices list no separate Unicode licence: the same rule (the lead's to change for all three).
- **The fixture:** `Tests/Data/Unicode/LineBreakTest.txt`, Unicode 17.0's `https://www.unicode.org/Public/17.0.0/ucd/auxiliary/LineBreakTest.txt` (about 3 MB, dated 2025-07-24; size and SHA-256 recorded, and compared with libunibreak's copy at the pin), under the Unicode License v3 (`Unicode-3.0`), its text and row in `Tests/Data/LICENSES.md`; the standing download permission covers it.

### 6. Determinism, platforms and goldens

- **Determinism.** No committed state hash moves: text measurement and fonts are not hashed, and Scene never measures text (Context). The bake is a sorted set; the breaker is integer table lookups, identical in Debug, Release and Dist; the two existing pinned measurement digests (`TextMeasurementTests.cpp:274-315` and the shaped one at `:660-757`) must keep their values, which checks Latin and the fallback CJK of those texts in both unit runs.
- **`project.upgrade`.** FontImporter 6's three settings make every font `.meta` non-canonical, so `project.upgrade` rewrites it ("canonical form"). FeatureTest's 9 font metas are rewritten by `Scaffold.py` in W53.2; no demo holds a font, so the games suite's upgrade dry run is unaffected; World Tree and Skerries upgrade in their own sessions, through the product owner (ADR 0060 decision 6).
- **Cooked hashes.** Every cooked font's header names version 6, so every font's `GetCookedHash` moves once, the built-in Inter's included: the replay start fingerprints that name a font change, which are compared only when a state hash differs (`Session/ReplayFingerprint.h`), so no replay fails; `Scaffold.py` re-records FeatureTest's. No `FinalStateHash` or checkpoint moves. A unit case that pins a cooked font's hash or `FontImporter::Version == 5u` (`FontImporterTests.cpp:1268`) moves with the reason.
- **Platforms.** Only Windows is verified (ADR 0028 decision 10); the C library compiles in the clang-cl portability builds. No platform capability.
- **Goldens.** 64 on `nvidia-62x`, none added. `UiCjk` is expected to move: its `Wrapped` line now fills with ideographs up to the width instead of breaking at the space after "world!"; W53.1 re-baselines it after review, recorded with its reason. Every other golden, the six editor-UI images included, is expected byte-identical (their wrapped texts take no new opportunity); a drift elsewhere is reviewed as a decided change or fixed.
- **Fuzz.** No new target (53 stay). The breaker reads arbitrary text, so a seeded unit case of random codepoint sequences over every line-break class, the quotation and decimal-mark sequences 8.0.1 fixed included, runs in both unit runs and the program's sanitized unit run. FontImporter's and StringTableData's targets are unchanged; the 1,000,000-iteration fuzz waits for the program's hardened gate (ADR 0060 decision 7).

### 7. Process

- **One builder** in its own worktree works the waves in order, with no contract. The lead runs one independent review of each wave and has every confirmed finding fixed, nits included.
- **Checkpoint commits** run their targeted checks: the Renderer, AssetPipeline, Scripting and Automation unit cases filtered, `CheckBuildConfig.py`, `Lint.py`, the format check, filtered golden and automation runs, `Scaffold.py` and `--check`, `GenerateDocs.py --check`; never `PreCommit.py` or `CI.py`.
- **GPU discipline.** Filtered golden and automation runs through `Test.py` under the machine locks; W53.2 needs none beyond `Scaffold.py`.
- **The landing** is phase 9's one batch in the train order the ledger fixes (M53, M50, M51, M49, M52), M53 first, with one merge review; M53's merge runs the text and font cases, the filtered UI goldens and `CheckBuildConfig.py`; the last lander, M52, bumps the engine version to 0.10.0 and regenerates FeatureTest (ADR 0067 decision 4).
- **The gate** is the batch's `CI.py --require-clang-cl`. The hardening waits for the program's last phase (ADR 0060 decision 7, the owner's answer 4).

### 8. Reservation needs

ADR 0060's "Phase 9 reservation ledger", compiled by the lead from the five drafts, is the rule; these are M53's needs, on its branch, first in the train order. Today's values are read at `998121a2` (phase 8's merged totals).

| Allocation | Today | M53 adds |
|---|---|---|
| ADR numbers | 0067 the setup | 0072, this record |
| Components and categories | 73 in 20 categories (`BuiltinComponentsTests.cpp:50`) | none; `UiText.Wrap`'s description only (`UiRegistration.cpp:247`) |
| Validation codes | 85, the last `PHYSICS_BUOYANCY_INVALID` (`ProjectValidator.cpp:253`, `:583`) | none |
| Settings sections | 12 (`Project/ProjectSettings.h:284-298`) | none |
| Import settings and importer versions | `FontImportSettings {PixelSize, Spread, Ranges, Fallbacks}`; FontImporter 5 (`FontImporter.h:40-52`, `:103`) | `StringTables`, `Locales`, `Characters` after `Fallbacks`; FontImporter 6; FontData stays format 2 |
| Script namespaces and proxies | 22 namespaces (ADR 0060's phase 8 ledger); `Loc` 4 functions (`Engine.d.luau:2362-2371`) | no namespace or proxy; `Loc.GetLocales`, `Loc.GetKeys` (`Loc` 6) |
| `IScriptHost`, `IScriptTestHost` | `GetMusic` last (`ScriptHost.h:260`); `OnDebugBreak` last (`ScriptTestHost.h:114`) | none |
| Automation methods, MCP tools | 128 (`Docs/Reference/Methods.json`; Architecture §13.5 "(128)", `:1953`), 86 (`catalog.json`) | none; `ui.tree`'s `lines` directly after `presentationText` (M52's `rawImage` follows), `asset.info`'s `cookedBytes` and `font` after `version`, and the registry struct `AssetFontInfo` |
| Stats rows, pipelines, programs, passes | 48 rows, 91 pipelines (`RenderPassDeclarationTests.cpp:349`), 36 programs, 38 declarations | none |
| `ViewConstants`, `DrawConstants`, draw flags | 512 and 16 bytes; flags to `DrawFlagWind` 32 | none |
| Goldens | 64 on `nvidia-62x` | none added; `UiCjk` re-baselined |
| Perf metrics | 11 budgets (`Scripts/Lib/perf.py:58-61`) | none |
| Fuzz targets | 53 (`Tests/Data/Fuzz/Targets.json`) | none |
| FeatureTest | 118 scaffolds, the highest IdSeed 4502 (`CharacterMovesReplay.jsonl`), then `Suites.jsonl` (1515) and `Replays.jsonl` (1516); 124 suites, 32 replays, 116 scenes | `FontsFromText.jsonl` 5001, the first seed of M53's block 5000-5099 (the ledger's), the first phase 9 scaffold in the list, before `Suites.jsonl`; +1 suite, +1 scene, +1 table, +1 font; no replay |
| Vendored libraries, `ThirdParty`, precise projects | 26 tracked directories in `Vendor/`; 25 `ThirdParty` entries; `PRECISE_VENDOR_PROJECTS` 10 (`CheckBuildConfig.py:216-219`); 22 BuildConfig fixtures | libunibreak: 27, 26, 11, +1 fixture (`FastMathLibunibreak`) |
| Test data | — | `Tests/Data/Unicode/LineBreakTest.txt` and its `LICENSES.md` row |
| `EngineVersionString` | 0.9.0 | none: the last lander, M52, bumps it to 0.10.0 |

**The contended files M53 touches, and its region in each:**
- **M53's alone in phase 9:** `Vendor/libunibreak/`; `premake5.lua` (the include after `:93`), `Engine/premake5.lua` (`:120`), `Editor/premake5.lua` (`:54`, `:109`), `Tests/premake5.lua` (`:97`); `Scripts/ModuleRules.json` (the `ThirdParty` key and Renderer's lists; distinct keys, and no other phase 9 lander edits the file); `Scripts/Lib/scripts.py`, `Tests/Data/BuildConfig/`; `Renderer/TextMeasurement.{h,cpp}`, `Renderer/TextLineBreaks.{h,cpp}`; `AssetPipeline/Importers/FontImporter.{h,cpp}`; `AssetPipeline/EditorAssetManager.{h,cpp}` and `EditorAssetManagerTests.cpp` (`LoadedArtifact`'s byte count, `GetCookedSize`, one reimport case); `Scripting/Bindings/Loc.cpp`; their tests (`TextMeasurementTests.cpp`, `TextLineBreaksTests.cpp`, `FontImporterTests.cpp`, `LocTests.cpp`); `Tests/Data/Unicode/`.
- **Shared, M53's hunks first** (M53 lands first; phase 9's ledger): `Dependencies.lua` (M53's `IncludeDir`, `UseLibunibreak()` after `UseMeshOptimizer()` `:536-543` and a line in `UseRuntimeDependencies()` after `UseDetour()` `:561`; then M51's `UseDetour()` define and comment, `:517-529`) and `Scripts/CheckBuildConfig.py` (M53's family after meshoptimizer's, `:178`, and the precise project, `:216-219`; then M51's Detour comment, `:169-172`).
- **Shared, appended in train order:** `Automation/Methods/UiMethods.{h,cpp}` and `UiMethodsTests.cpp` (`UiTreeEntry`'s last field and `MeasureUiTreeText`'s result; M52 appends `rawImage` after M53's `lines`); `Scene/Registration/UiRegistration.cpp` (UiText's `Wrap` description only; M52 registers `UiRawImage` in the Ui category); `EditorCore/Automation/AssetMethods.{h,cpp}` and `AssetMethodsTests.cpp` (`AssetInfoResult`'s last fields, over the setup's item 8; M49 then appends `AssetCreateType::Foliage` after `Heightfield`, `.h:204`, and its create path); FeatureTest's `Scaffolds.json` and `Suites.jsonl`; `Tests/Data/LICENSES.md`.
- **By hand:** Architecture, the Roadmap, `Docs/Backlog.md`, the skills; the generated references are regenerated on the merged tree, never merged.
- **Not touched:** `BuiltinComponents.h`, `RegisterBindings.cpp` (`Loc` is registered already), `RegisterMethods.cpp`, `ProjectValidator.cpp`, `MakeValidationFixtures.py`, `Scene.{h,cpp}`, `PlaySession.{h,cpp}`, `PlaySessionPhase`, `RenderSnapshot.h`, `SceneRenderer.cpp`, the shaders, `Bindings/Test.cpp`, `ScriptTestHost.h`, `Scripts/Perf.py`, `Scripts/Lint.py`.

## Acceptance

The Roadmap's M53 acceptance, each a named test or check:
- "TextLineBreaks: every line of Unicode 17.0's LineBreakTest.txt gives its expected opportunities"
- "TextLineBreaks: seeded random codepoint sequences give one opportunity per codepoint, the last mandatory"
- "TextMeasurement: Word breaks between ideographs at the last opportunity whose line fits"
- "TextMeasurement: no wrapped line starts with a closing mark, an exclamation or a small kana, or ends with an opening bracket"
- "TextMeasurement: Latin text breaks at its spaces as before, the break space belonging to neither line"
- "TextMeasurement: a hyphenated word may break after its hyphen"
- "TextMeasurement: an opportunity inside a shaped cluster is never taken"
- The two existing pinned measurement digests unchanged in the Debug and Release unit runs.
- "UiMethods: ui.tree reports each text's lines by their byte ranges"
- "FontImporter: a font bakes the characters its string tables return in the chosen locales"
- "FontImporter: Characters, Ranges and the tables' characters bake as one sorted set, each codepoint once"
- "FontImporter: a font baked from a string table equals one baked from the same Characters"
- "FontImporter: unchanged settings bake version 5's payload byte for byte"
- "FontImporter: the import records each table's source as a read and no table as a dependency"
- "FontImporter: a missing table, a locale no table holds, ill-formed Characters or too many codepoints is a located Validation error"
- "EditorAssetManager: editing a string table reimports the fonts baked from it"
- "AssetMethods: asset.info reports an asset's cooked bytes and a font's atlas size and glyphs"
- "Loc: GetLocales lists a table's locales in its order, the fallback first"
- "Loc: GetKeys lists a table's keys in byte order"
- "Loc: GetLocales and GetKeys of an asset that is not a string table raise a located error"
- `CheckBuildConfig.py` passes on the workspace and fails on `FastMathLibunibreak`.
- `UiCjk` re-baselined with its recorded reason; every other golden byte-identical (63 on its branch).
- The `FontsFromText` suite passes in the editor, Release and Dist, with gates 2 and 7 covered in each mode.
- `test_fonts_from_text.py` passes.

**S18's "How the game will check it":**
- **The Japanese fallback imported from the string table alone, its cooked size reported and a fraction of today's, the screenshots unchanged.** "FontImporter: a font bakes the characters its string tables return in the chosen locales", "... equals one baked from the same Characters", and `test_fonts_from_text.py`'s sizes through `asset.info`'s `cookedBytes` and `font.atlasSize` (W53.2 records the JP fixture's numbers). The game's own `Images/Languages-*.png` are its check.
- **A wrapped Japanese journal note, no line starting with `。` or `、`.** "TextMeasurement: no wrapped line starts with a closing mark, ...", the oracle, and `ui.tree`'s `lines` in `test_fonts_from_text.py`; the game reads `ui_tree`'s `lines` on its journal.
- **The Language button and the strings suite reading the table's locales and keys.** "Loc: GetLocales ..." and "Loc: GetKeys ...", and the `FontsFromText` suite in every mode; the keys come in byte order.

## Risks

- **The pin's upstream.** The approvals row names 8.0.1 (the lead's amendment before the fork, decision 4). If the tag's commit differs from `ff24f284…` at the fetch, the wave stops and the lead amends the row.
- **UAX #14 moves Latin results.** A Python or unit expectation of a wrapped hyphen, slash or `!` moves; each is a decided change with its reason, never a tailoring back.
- **The goldens.** `UiCjk` moves by design; another UI golden's drift is reviewed before any re-baseline. The setup re-baselines goldens just before the fork, so W53.1 runs its filtered UI goldens on the setup's tree.
- **Per-frame cost.** `PlanUiPass` measures every text every frame and caches nothing (`Backlog.md:288`); the break pass is O(n) per wrapped paragraph. W53.1 measures a long Japanese page; a cache is §6's row.
- **Reading another asset's source.** A table without its own `.meta`, or one an `asset.import` batch makes a dependency file, would break the import's owner rule; `ListDependencyFiles` stays empty and a table must be a standalone asset (decisions 3E and 3F).
- **The size estimate.** The atlas stays a power-of-two square, so 384 characters plus Latin-1 and the closure land on 2,048 or, with packing losses, 4,096; W53.2 measures and the game's export confirms.
- **Unicode versions.** libunibreak's 17.0 data against SheenBidi's and HarfBuzz's: only characters added since differ (decision 1's limit).
- **Contention** with M52 in `UiMethods` and `UiRegistration.cpp`, with M49 in `AssetMethods` and with M51 in `Dependencies.lua` and `CheckBuildConfig.py`: small regions in the ledger's order, M53's first.

## The W53.1 record

W53.1 vendors libunibreak, adds `Renderer/TextLineBreaks.h` with the conformance oracle, breaks wrapped `UiText` at UAX #14's opportunities, and reports `ui.tree`'s lines. Base `beffde51` (main, the setup landed).

- **The pin, confirmed.** `git clone -c core.autocrlf=false --depth 1 --branch libunibreak_8_0_1 https://github.com/adah1972/libunibreak.git` gave `ff24f284a567a006c183b3507b6c650d6ec68b94`, the approvals row's commit (2026-11-26).
- **`Vendor/libunibreak/`** (decision 5, made exact):
  - **Kept, unmodified (14 files, 662,634 bytes, each SHA-256 in `VENDOR.md`):** `LICENCE` and `src/`'s `linebreak.{c,h}`, `linebreakdata.c`, `linebreakdef.{c,h}`, `linebreakauxdata.c`, `eastasianwidthdef.{c,h}`, `eastasianwidthdata.c`, `unibreakbase.{c,h}`, `unibreakdef.{c,h}`. The emoji files are outside the line breaker's closure (rule LB30b reads `linebreakauxdata.c`'s own `lb_prop_potential_emoji`), so they are removed with the word and grapheme breakers, the generators, the tests and test data, the makefiles, the autotools files, `doc/`, `tools/` and the dotfiles.
  - **Compiled:** the six sources upstream's `src/Makefile.am` compiles for the line breaker (`unibreakbase.c`, `unibreakdef.c`, `linebreak.c`, `linebreakdata.c`, `linebreakdef.c`, `eastasianwidthdef.c`). **Refinement of decision 5:** `eastasianwidthdata.c` is included by `eastasianwidthdef.c` as `linebreakauxdata.c` is by `linebreak.c`, so both are left out of the project (`removefiles`), not `linebreakauxdata.c` alone.
  - **Build:** a C static library, the compiler's default dialect and warning level, no defines, precise floating point without contraction (SheenBidi's `premake5.lua`, line for line), Debug, Release and Dist as the other vendored libraries. `UB_LB25_OPT_HACK` keeps its default, which `linebreak.c` sets to 1 for every compiler but Clang (MSVC 1, clang-cl 0): a branch-free form of rule LB25 with the same results.
  - **State:** none (§3 rule 5): `init_linebreak()` is empty and never called; `linebreak.c`'s pair table `baTable` lacks `const` but is only read; each call keeps its context on its stack; `unibreak_version` is a constant. `ProcessContext` is unchanged.
  - **Notices:** the `VENDOR.md` row as decision 5 states (`Zlib`, Shipped `yes`, Projects `libunibreak`, `LICENCE`); the generated notices list it (the Debug build wrote `THIRD_PARTY_NOTICES.txt` with it).
- **The consumers, as decision 5:** `IncludeDir["libunibreak"]` after meshoptimizer's; `UseLibunibreak()` after `UseMeshOptimizer()`, its comment naming the restriction; the calls after `UseMeshOptimizer()` in `Engine/premake5.lua`, both projects of `Editor/premake5.lua` and `Tests/premake5.lua`, and after `UseDetour()` in `UseRuntimeDependencies()`; `premake5.lua` includes `Vendor/libunibreak` after `Vendor/meshoptimizer`. `Scripts/ModuleRules.json`: `ThirdParty.libunibreak` (`["Vendor/libunibreak/src"]`), Renderer's `ThirdParty.Private` gains it, Renderer gains `RestrictedThirdParty` `{"libunibreak": ["Engine/Source/Engine/Renderer/TextLineBreaks.cpp"]}`, and its note says so.
- **The checks:** `Scripts/CheckBuildConfig.py`'s `VENDOR_ABI_FAMILIES` gains `"libunibreak": DefineFamily(prefixes=("UNIBREAK_", "UB_"))` after meshoptimizer's, `PRECISE_VENDOR_PROJECTS` gains `"libunibreak"`, and the module docstring's and the finding's lists of precise projects name it; `Tests/Data/BuildConfig/FastMathLibunibreak/premake5.lua` (`floatingpoint "Fast"` on the project) with its pattern in `Scripts/Lib/scripts.py`'s `BUILD_FIXTURE_FINDINGS`. **Departure (a file decision 8 does not list):** `Tests/Automation/test_vendor_cache.py`'s two exact sets of the vendored libraries a Debug build links (`test_rule_9_checks_the_entries_build_py_links`, `test_real_keys_follow_the_build_not_the_workspace_location`) gain `"libunibreak"`, since a new linked library is a new vendor-cache entry; no other phase 9 milestone vendors a library.
- **`Renderer/TextLineBreaks.h`** (decision 3B, exact): `enum class TextLineBreak : uint8_t { None, Allowed, Mandatory }` and `[[nodiscard]] std::vector<TextLineBreak> FindTextLineBreaks(std::span<const uint32_t> codepoints)`; it includes only the standard library. `TextLineBreaks.cpp`: each codepoint read as a scalar value (a surrogate or a value above U+10FFFF as U+FFFD, which also keeps libunibreak's end-of-string marker 0xFFFFFFFF out of its input), `set_linebreaks_utf32` with the constant language `"-strict"` (it matches none of libunibreak's tailorings, `en`, `de`, `es`, `fr`, `ru`, `zh`, nor its CJK test, so AI resolves to AL and CJ to NS), `LINEBREAK_MUSTBREAK`, `ALLOWBREAK` and `NOBREAK` mapped to `Mandatory`, `Allowed` and `None` before the last codepoint (an unexpected value asserts and reads as `None`), and the last always `Mandatory` (libunibreak writes `MUSTBREAK` after a hard break and `INDETERMINATE` otherwise). A `static_assert` ties `utf32_t` to `uint32_t`.
- **`MeasureText`'s breaking** (decision 3C, made exact; `TextMeasurement.cpp`'s file comment states the rules):
  - `FindTextLineBreaks` of each paragraph's drawn codepoints runs only when the text wraps (`TextWrap::Word` and a finite positive `MaxWidth`); `BreakLine` keeps its shape and takes the opportunities with the paragraph's breaks and a scratch vector of the space run's pens.
  - Before each cluster k of a line that already holds a cluster other than a space, the opportunity after the codepoint before k's first (`breaks[k.First - 1]`; a mandatory one read as allowed) is a candidate: **after a run of space clusters, each space of the run is a candidate break space, in order; otherwise the candidate is the break before k.** The choice is "the last candidate whose line fits `MaxWidth`, else the first", then the break between two clusters when the line holds no candidate, all as before.
  - **Correction of decision 3C's wording (and the Roadmap's "taken at the first space"):** today's rule takes the **last space of the run whose line fits**, else the first, not the run's first space: the existing case "TextMeasurement: Word breaks at the last space whose line fits, else at the first, and never before a line's first other codepoint" pins that "AB  A" within 16 pixels keeps its first space on the line and breaks at the second. The rule above keeps it exactly (that case and both pinned digests pass unchanged); a run's later spaces start the next line when they do not fit, as decision 3C says. The Roadmap's M53 deliverable is corrected in W53.3's documents.
  - Bidi reordering stays after breaking; unwrapped text computes nothing new (no breaks vector is filled).
  - `TextMeasurement.h`'s step 5 and `TextWrap::Word`'s comment, `UiTextComponent.h`'s `Wrap` comment, `UiDrawList.h`'s `UiDrawItem::Wrap` comment and `UiText.Wrap`'s description (decision 3C's text, verbatim) say so. **Departure (a file decision 8 does not list):** `Renderer/UiDrawList.h:132`'s one comment ("lines break at spaces"), which would otherwise be wrong; M52 may edit the file's draw items, not that line.
- **`ui.tree`'s lines** (decision 3H): `UiTreeEntry::Lines` (`std::vector<std::string>`) after `PresentationText`, registered as `lines` directly after `presentationText`; `UiTreeTextBox` carries `Lines`, filled by `MeasureUiTreeText` from the measurement it already makes: each line's `[ByteBegin, ByteEnd)` of the draw item's text (what the element draws: its presentation text when set, a text input's text in its text element's entry), cut by `CutUiText` at 256 bytes with "…". A line keeps a carriage return it holds (the measurement's byte ranges keep them); an empty line is an empty string. The outline is unchanged.
- **The oracle's fixture:** `Tests/Data/Unicode/LineBreakTest.txt`, Unicode 17.0.0's file (3,166,819 bytes, SHA-256 `e69884e0…b3752`, dated 2025-07-24), byte-identical to libunibreak's copy at the pin; its `Tests/Data/LICENSES.md` section with the Unicode License v3 text. **Choice:** a section of its own, not a row of the pinned table that mirrors `Scripts/FetchAssets.py`'s `FIXTURE_FILES` (a committed fixture; adding a download kind to `FetchAssets.py` is outside decision 8's files).
- **Tests** (Debug, `Test.py --suite unit --filter "TextLineBreaks*,TextMeasurement*,UiMethods*"`: 36 cases, every one passed):
  - `Tests/Source/Engine/Renderer/TextLineBreaksTests.cpp`: "TextLineBreaks: every line of Unicode 17.0's LineBreakTest.txt gives its expected opportunities" (19,338 lines, no expected difference) and "TextLineBreaks: seeded random codepoint sequences give one opportunity per codepoint, the last mandatory" (4,000 sequences of 1 to 48 codepoints from a sample of every line-break class, random scalars, surrogates, values beyond U+10FFFF including 0xFFFFFFFF, and six quotation and decimal-mark sequences; each result checked for its size, its last `Mandatory`, rules LB4 and LB5, repeatability and the U+FFFD reading).
  - `TextMeasurementTests.cpp`: "TextMeasurement: Word breaks between ideographs at the last opportunity whose line fits", "... no wrapped line starts with a closing mark, an exclamation or a small kana, or ends with an opening bracket" (every width from 30 to 270 pixels, at least one line shortened by the prohibitions), "... Latin text breaks at its spaces as before, the break space belonging to neither line", "... a hyphenated word may break after its hyphen" (and a word-initial hyphen does not, rule LB20a) and "... an opportunity inside a shaped cluster is never taken" (Inter shapes "->" into one cluster, inside which UAX #14 allows a break; no line of "x->y->z->w" starts inside one at any width from 1 to 160 pixels). The two pinned digests ("a wrapped and centred block ..." and "shaped Latin, Arabic, Hebrew, mixed-direction and fallback CJK text ...") pass unchanged in Debug; Release: below.
  - `UiMethodsTests.cpp`: "UiMethods: ui.tree reports each text's lines by their byte ranges".
  - `GoldenTests.cpp`'s `UiCjk` comment names the new breaking.
- **The break pass's cost** (decision 3K, ungated): in the Release unit binary, a 1,000-character Japanese page (17 kana, ideographs and punctuation marks cycled; Noto Sans JP baked with those characters as Ranges) at 24 pixels per em within 600 pixels, the best of seven rounds of 20 calls on 2026-11-29, a machine shared with four builds: `FindTextLineBreaks` of the 1,000 codepoints 0.031 ms; `MeasureText` unwrapped 0.334 ms, wrapped into 41 lines 0.399 ms, so the break pass with its candidates adds about 0.065 ms to a measurement of such a page (about a fifth). **Departure (the instrument):** decision 3K names `profiler.capture`'s Ui pass zone, which needs a rendering editor started by hand, outside `Test.py` (the build brief's GPU rule); a temporary benchmark case in the Release Tests binary measured `MeasureText` itself, which is the Ui pass zone's text work, and was removed before the commit. A measurement cache stays §6's row (`Docs/Backlog.md:288`).
- **Goldens** (decision 6; `Test.py --suite golden --config Release --require-gpu`, `nvidia-62x`, filtered to every golden that draws a `UiText` or text, and the editor's: `Golden: Ui*`, `Golden: Combined2DUi`, `Golden: Editor*`, `Golden: Text`, 15 cases): before the update, `UiCjk` alone differed (10,271 of 230,400 pixels, 4.46 %); the other 14 matched. **`UiCjk` re-baselined** (`--update-golden --filter "Golden: UiCjk"`, reviewed by eye against the previous image): its centred `Wrapped` text ("こんにちは、世界！ Hello, world! こんにちは、世界！", 28 px in 592 pixels) broke at the space after "world!" into "… Hello, world!" / "こんにちは、世界！"; it now fills the first line up to UAX #14's last opportunity that fits, between ち and は, so the lines are "こんにちは、世界！ Hello, world! こんにち" / "は、世界！" (no line starts with `、` or `！`). Every other line of the image is unchanged. The run after the update: 15 of 15 matched.
- **Documents:** the header and file comments, the descriptions and this record; Architecture, the Roadmap (its M53 deliverable's "taken at the first space", corrected above), the Backlog and the skills land with W53.3 (decision 2). The generated references are regenerated: `GenerateDocs.py --config Debug` updated 6 of 23 (`Components.md`, `Methods.json`, `ScriptAPI.md`, the scene and prefab schemas, `Engine.d.luau`: `UiText.Wrap`'s description and `ui.tree`'s `lines`).
- **Runs** (2026-11-29, logs in `bin/Reviews/P9/scratch/M53-builder/`):
  - Debug builds of Tests and Editor and the Release build of Tests: 0 warnings (libunibreak compiled and published to the vendor cache once per configuration).
  - `CheckBuildConfig.py`: passed (six targets, 22 vendored projects); on `FastMathLibunibreak`: failed with "libunibreak uses a non-precise floating-point model" in every configuration of every target, as expected.
  - Unit, Debug: `TextLineBreaks*`, `TextMeasurement*`, `UiMethods*` (36 passed), then, on the final build, the whole suite sharded (`--parallel 4`: 5,652 passed, the 48 child-process targets the only skips; the shaped-cluster case among them). Unit, Release: `TextLineBreaks*`, `TextMeasurement*` and the ui.tree lines case (24 passed, with the benchmark), the two pinned digests among them.
  - `test_vendor_cache.py`'s two changed cases, run with `unittest` (MSBuild stood in, as the cases do).
  - The goldens above; `Lint.py` (after the docstring's line-length fix), `Lint.py --self-test` (39 of 39), `Format.py --check`, `GenerateDocs.py --config Debug --check` (23 verified).

## Before milestone completion

- [x] W53.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W53.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W53.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [x] libunibreak's `VENDOR.md` (the tag's commit confirmed against the approvals row's pin), notices and `Tests/Data/LICENSES.md` row in place, and `CheckBuildConfig.py` with its fixture green.
- [ ] The landing: phase 9's batch in the ledger's train order, the merge review's findings fixed, FeatureTest regenerated, `UiCjk`'s re-baseline recorded and every other golden byte-identical, the gate `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture, the Roadmap, the skills, the Backlog (§2, §6, the Localization row) and the generated references describe what landed.
- [ ] S18's "How the game will check it" met in the cases, suite and Python case above, and reported to the Skerries session through the product owner, with the corrections above.
