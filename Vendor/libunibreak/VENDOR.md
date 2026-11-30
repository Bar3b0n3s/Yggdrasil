# libunibreak

| | |
|---|---|
| Upstream | https://github.com/adah1972/libunibreak |
| Version | 8.0.1 (tag `libunibreak_8_0_1`, 2026-11-16: a patch release of 8.0, upstream's fix of "an out-of-bounds write in line breaking for some quotation and decimal-mark sequences", with no API change) |
| Commit | `ff24f284a567a006c183b3507b6c650d6ec68b94` ("Update for the libunibreak 8.0.1 release"), the commit `Docs/Decisions/0001-approvals.md`'s row pins |
| Date vendored | 2026-11-26 (M53 W53.1, `Docs/Decisions/0072-m53-fonts-from-text.md` decision 5; approved in `Docs/Decisions/0001-approvals.md`, ADR 0060 decision 5) |
| License | zlib (SPDX: `Zlib`). `LICENCE` is upstream's, verbatim. |
| Kind | C sources and headers; static library, premake project `libunibreak` (`premake5.lua`), C |
| Unicode | UAX #14 revision 55 over Unicode 17.0's data (`src/linebreak.h`, `src/linebreakdata.c`); `UNIBREAK_VERSION` stays `0x0800` in 8.0.1 (`src/unibreakbase.h`) |

## Contents

Kept (byte-identical to upstream at the commit above, LF line endings as stored upstream): the line breaker of upstream's
`src/` and the files it needs, and `LICENCE`. The line breaker's closure: `linebreak.c` includes `linebreak.h`,
`linebreakdef.h`, `eastasianwidthdef.h` and `linebreakauxdata.c`; `eastasianwidthdef.c` includes `eastasianwidthdata.c`;
`linebreakdef.h` and `eastasianwidthdef.h` include `unibreakdef.h`, which includes `unibreakbase.h`, as `linebreak.h`
does. The emoji files are not in it (rule LB30b reads the line breaker's own `lb_prop_potential_emoji` table, in
`linebreakauxdata.c`).

| File | SHA-256 |
|---|---|
| `LICENCE` | `0c57e2ec42ece17791a75d2f9b2f8e0663181be008667a507f765b3ef22522db` |
| `src/eastasianwidthdata.c` | `cfdc4c2abb651092cfa92fa8004a8dc7ae1e82841912720cb2b627b02534fab7` |
| `src/eastasianwidthdef.c` | `f609d5915e4cf7572765e66aaa8bda6d315cc8ec89e01085c92683a2b1edd42d` |
| `src/eastasianwidthdef.h` | `181068f45ca8a6ada6acf3567caee7d86ce12a30c077949b1e7dc3738b4d2707` |
| `src/linebreak.c` | `30c4cc858d9feb354f62de44b29ac89c397bdfc7dddb25bb46f0f558f286862a` |
| `src/linebreak.h` | `394d9879d87d6a9930a42a9256c0b732417bbac30d051138b1a0da7c18347538` |
| `src/linebreakauxdata.c` | `09b9327653433d22cc1c3ff4cbdd176abe577286365275cc70617a79adea29db` |
| `src/linebreakdata.c` | `d2a1008ad93a15c15389e5cdd3c2d21b5e03820ed9daeee5a5a902ef56649719` |
| `src/linebreakdef.c` | `105b926c59ed3b1a87e2c7a19ba68adaec69032b501d0c61d9a7043f534bd62b` |
| `src/linebreakdef.h` | `5b5c1470331752a11b340eea2c0f48b7f04bd908c20864d475f05aec498a9906` |
| `src/unibreakbase.c` | `aa44089bcde4bf6cedb387af7bed3ba58d02d3a2c1202b306812a0be74bc0834` |
| `src/unibreakbase.h` | `3880a7c664fe6eec033950935ec99c297d9c44fe154fbd6972b4d8a55fd20976` |
| `src/unibreakdef.c` | `9d0f2a973ee07e748091ec18e09131ab7109899ae15b17fa769c93794a7fd58e` |
| `src/unibreakdef.h` | `2cffd22ab7ed6a69f819905e30b2214891518c2b601d566e75186a0047095b40` |

14 files, 662,634 bytes.

Added: `premake5.lua`, this file.

Removed: the word and grapheme breakers (`wordbreak.*`, `wordbreakdata.c`, `wordbreakdef.h`, `graphemebreak.*`,
`graphemebreakdata.c`, `graphemebreakdef.h`, `indicconjunctbreakdata.c`, `indicconjunctbreakdef.h`) and the emoji
property files they use (`emojidef.*`, `emojidata.c`); the generators (`*.py`, `*.sed`, `linebreakdata1.tmpl`); the test
programs (`tests.c`, `tests_incomplete.c`, `test_skips.h`) and test data (`LineBreakTest.txt`, `LineBreakExtraTest.txt`,
`WordBreakTest.txt`, `WordBreakExtraTest.txt`, `GraphemeBreakTest.txt`; Unicode 17.0's `LineBreakTest.txt`, byte-identical
to upstream's copy, is the engine's fixture `Tests/Data/Unicode/LineBreakTest.txt`, `Tests/Data/LICENSES.md`);
`src/Makefile.am`, `src/Makefile.gcc`, `src/Makefile.msvc`; the autotools files (`Makefile.am`, `configure.ac`,
`autogen.sh`, `bootstrap`, `libunibreak.pc.in`), `Doxyfile`, `purge`, `doc/`, `tools/`, `AUTHORS`, `NEWS`,
`README.md` and upstream's dotfiles.

Local modifications: **none**.

## What it is for

The text-measurement layer's word wrapping (M53, `Docs/Decisions/0072-m53-fonts-from-text.md` decision 3; Architecture
§8.10): `Renderer/TextLineBreaks.h`'s `FindTextLineBreaks` gives UAX #14's line-break opportunity after each codepoint
of a paragraph, and `MeasureText` breaks a wrapped `UiText` there, so ideographs break between characters and the
line-start and line-end prohibitions hold. Only one first-party translation unit includes the header:
`Engine/Source/Engine/Renderer/TextLineBreaks.cpp` (`Scripts/ModuleRules.json` restricts it); no public header exposes a
libunibreak type.

## Build configuration (`premake5.lua`)

- Files: `src/*.h`, `src/*.c` without `src/linebreakauxdata.c` and `src/eastasianwidthdata.c`, which `linebreak.c` and
  `eastasianwidthdef.c` include (the six sources upstream's own build compiles for the line breaker: `unibreakbase.c`,
  `unibreakdef.c`, `linebreak.c`, `linebreakdata.c`, `linebreakdef.c` and `eastasianwidthdef.c`); include directory
  `src`.
- C, the compiler's default dialect; no defines: `UNIBREAK_UTF_TYPES_DEFINED` (which a consumer would set to supply its
  own `utf8_t`, `utf16_t` and `utf32_t`) and `UB_LB25_OPT_HACK` (a branch-free form of rule LB25 that `linebreak.c`
  turns on for every compiler but Clang, with the same results) keep their defaults.
- **Floating point: precise, without contraction**, like SheenBidi and every first-party project (Architecture §2.2):
  MSVC `/fp:precise` (premake `floatingpoint "Default"`); GCC and Clang `-fno-fast-math -ffp-contract=off`; clang-cl the
  same through `/clang:`. The library computes no floating-point value today; the rule keeps it so, since its
  opportunities reach the UI's layout, which must be identical in every configuration. `Scripts/CheckBuildConfig.py`
  checks the model (`PRECISE_VENDOR_PROJECTS`), and its fixture `Tests/Data/BuildConfig/FastMathLibunibreak` proves the
  check.
- Debug: `symbols "on"`; Release: `optimize "on"`, `symbols "on"`; Dist: `optimize "full"`, `symbols "off"`.
- Warnings: the compiler's default level; the sources compile without warnings under MSVC 14.51 in Debug and Release
  (the builds of W53.1, which fail on any MSBuild warning); Dist and the clang-cl portability builds are the batch
  gate's.

`assert` is active in Debug and Release (premake does not define `NDEBUG` outside Dist, Architecture §2.2) and checks
only libunibreak's own preconditions (its UTF-32 reader's index within the input), which `FindTextLineBreaks` meets: it
passes the input's length and a breaks buffer of the same length.

Process-level state (Architecture §3 rule 5's rule for vendored libraries): none. `init_linebreak()` does nothing (it is
kept for binary compatibility) and is never called; the tables are constant data (`linebreak.c`'s pair table
`baTable` is declared without `const` but only read); each call keeps its state on its stack, with no allocation, no
locale and no floating point. `unibreak_version` is a constant.

## Consumer usage

- `UseLibunibreak()` in `Dependencies.lua`: `externalincludedirs { Vendor/libunibreak/src }` and, for linking projects,
  `links { "libunibreak" }`. No defines (`Scripts/CheckBuildConfig.py` compares the `UNIBREAK_` and `UB_` families,
  empty everywhere, and `NDEBUG`). Engine, EditorCore, Editor and Tests call it, and so does `UseRuntimeDependencies()`
  (RuntimeCore, the Runtime and a game's native module): the Runtime's UI text is measured with it.
- Include as `#include <linebreak.h>` (the header has its own `extern "C"` guard).
- Call `set_linebreaks_utf32(codepoints, count, "-strict", breaks)` with a `char` buffer of `count` entries: it writes
  `LINEBREAK_MUSTBREAK`, `LINEBREAK_ALLOWBREAK` or `LINEBREAK_NOBREAK` after each codepoint but the last, and
  `LINEBREAK_MUSTBREAK` or `LINEBREAK_INDETERMINATE` after the last. The language `"-strict"` matches none of
  libunibreak's tailorings (`en`, `de`, `es`, `fr`, `ru`, `zh`; and `zh`, `ja`, `ko` for ambiguous characters), and its
  suffix resolves the conditional Japanese starters (CJ) to NS, rule LB1's default: the result never depends on a
  locale. Never pass 0xFFFFFFFF as a codepoint (the library's end-of-string marker): `FindTextLineBreaks` reads a
  surrogate or a value beyond U+10FFFF as U+FFFD first.

## Verification performed

- `git clone -c core.autocrlf=false --depth 1 --branch libunibreak_8_0_1 https://github.com/adah1972/libunibreak.git`
  gave the commit above, the approvals row's pin; the file hashes above were computed on the checked-out files.
- The library builds in Debug and Release with MSVC 14.51 without warnings (W53.1; Dist and clang-cl at the batch gate);
  `Scripts/CheckBuildConfig.py` passes on the workspace and fails on `FastMathLibunibreak`. Its GCC, Clang and Apple Clang
  builds are never compiled (`Docs/Decisions/0028-backlog-program.md` decision 10).
- "TextLineBreaks: every line of Unicode 17.0's LineBreakTest.txt gives its expected opportunities" passes every line of
  the conformance file through `FindTextLineBreaks`, with no expected difference, and "TextLineBreaks: seeded random
  codepoint sequences give one opportunity per codepoint, the last mandatory" runs random sequences over every
  line-break class (`Tests/Source/Engine/Renderer/TextLineBreaksTests.cpp`).

## Updating

1. `git ls-remote --tags https://github.com/adah1972/libunibreak.git`
2. `git clone -c core.autocrlf=false --depth 1 --branch <tag> https://github.com/adah1972/libunibreak.git <tmp>`.
3. Replace `LICENCE` and the kept files of `src/` (the closure above may grow: check `linebreak.c`'s includes and
   upstream's `src/Makefile.am`).
4. Replace `Tests/Data/Unicode/LineBreakTest.txt` with the Unicode version's file the release follows, and its
   `Tests/Data/LICENSES.md` section.
5. Update this file (tag, commit, date, hashes), rebuild every configuration and the clang-cl portability build, run
   `python Scripts/CheckBuildConfig.py` and the text-measurement and line-break tests. Reviewed goldens may move with
   new Unicode data.

## Notices

The row `Scripts/Lib/notices.py` reads for `THIRD_PARTY_NOTICES.txt` (Docs/Decisions/0024-m15-contract.md decision 8).
Upstream's tables derive from the Unicode Character Database, as SheenBidi's and HarfBuzz's do, whose notices list no
separate Unicode licence: the same rule here.

| Field | Value |
|---|---|
| Name | libunibreak |
| Upstream | https://github.com/adah1972/libunibreak |
| Version | 8.0.1 ff24f284a567a006c183b3507b6c650d6ec68b94 |
| License | Zlib |
| Shipped | yes |
| Projects | libunibreak |
| License files | LICENCE |
