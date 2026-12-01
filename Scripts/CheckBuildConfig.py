#!/usr/bin/env python3
"""Check the generated build configuration for ABI and determinism errors (Docs/Architecture.md §2.2).

The workspace is generated into a temporary directory for every target the build or CI uses, with the pinned
premake (--fatal), and every generated project is parsed:

  windows        premake5 vs2026                .vcxproj files and the .slnx solution (MSVC)
  windows-asan   premake5 --sanitize=address vs2026  the hardening stage's AddressSanitizer workspace (Docs/Decisions/
                 0024-m15-contract.md decision 12)
  windows-clang  premake5 --cc=clang vs2026     .vcxproj files (clang-cl, the portability build of §15.8)
  linux          premake5 --os=linux gmake      per-project makefiles (GCC)
  linux-clang    premake5 --os=linux --cc=clang gmake  per-project makefiles (the Clang 19 CI job)
  macosx         premake5 --os=macosx xcode4    project.pbxproj files (Apple Clang)

For every compile unit (a project configuration, or a file that overrides it) the effective settings are computed
the way the compiler sees its command line, in order: the define list, then undefines, then every -D/-U (or /D, /U)
in the compiler options and per-file options, the last one for a name winning; the floating-point options; and the
instruction-set options (/arch:, -m<feature>, -mno-<feature>, -march=, -mcpu=). The check fails when, for any target
and configuration:

1. an ABI-relevant define differs between a vendored library project and a project that includes its headers (a
   consumer: its include path contains one of the library's own include directories, those below the Vendor/<Lib>
   directory of its sources; a directory it borrows from another library, such as miniaudio's Vendor/stb, holds that
   library's headers). The families come from each library's VENDOR.md (VENDOR_ABI_FAMILIES below); NDEBUG is compared
   for every library;
2. JPH_CROSS_PLATFORM_DETERMINISTIC is missing from JoltPhysics or from any Jolt consumer;
3. a Jolt consumer is compiled for another instruction set than JoltPhysics. Jolt/Core/Core.h derives JPH_USE_AVX2,
   JPH_USE_AVX, JPH_USE_F16C, JPH_USE_LZCNT, JPH_USE_TZCNT and more from the compiler's predefined __AVX2__,
   __AVX__, ... macros, and those are not part of JPH_VERSION_ID, so VerifyJoltVersionID() cannot catch a mismatch;
4. a first-party project, JoltPhysics, MikkTSpace, Luau, HarfBuzz, SheenBidi, CMP_Core, tinyexr, Recast, Detour,
   meshoptimizer or libunibreak uses a non-precise floating-point model: MSVC FloatingPointModel=Fast, /fp:fast,
   /fp:contract or /Qfast_transcendentals; GCC/Clang (and clang-cl's /clang: options) -ffast-math, -Ofast,
   -ffp-model=fast or any component of -ffast-math in effect (unsafe, associative or reciprocal math, finite math only,
   no NaNs or infinities, no signed zeros, no trapping math, limited complex range, approximate functions, fast excess
   precision), or an effective -ffp-contract other than "off" (it must be explicit: GCC's C++ default is "fast",
   clang-cl's is "on"). C sources are checked with the C compiler's flags;
5. the solution builds EditorCore, Editor or Tests in Dist, or does not build Engine or Runtime in Dist;
6. a Windows project does not select x64 host tools (the 32-bit linker can exhaust its address space);
7. AddressSanitizer is not instrumented alike (MSVC's STL marks the translation units that use its container
   annotations, so instrumented and uninstrumented C++ must never be linked together): in the windows-asan target a
   project that is not a Utility project lacks ASan in Release (EnableASAN, or /fsanitize=address, -fsanitize=address)
   or has it in Debug or Dist; in every other target any project has it in any configuration;
8. _DISABLE_VECTOR_ANNOTATION or _DISABLE_STRING_ANNOTATION, which hide ASan's container checks, is defined for a
   compile unit (premake) or named in a first-party source or header, or in a premake script;
9. an entry of the shared vendor cache that an MSBuild build of a Visual Studio target (windows, windows-asan,
   windows-clang) would link (Scripts/Lib/vendor_cache.py: the entry under the key the generated project's settings,
   the toolchain and the pinned sources give) has a broken record (unreadable, another format, or recorded inputs that
   do not hash to its key), records other build settings than the generated vendored project, or records flags that
   break rules 1 to 4 or 7 against the workspace: its recorded compile settings replace the vendored project's for that
   configuration and every rule runs again, so a finding that only the recorded flags cause names the entry. Entries
   under other keys (other branches' vendor sets, older toolchains) are never linked and are not checked, nor is a
   project whose inputs the key cannot digest (vendor_cache.UnkeyedInputError), which is never cached. The rule is
   left out (and the report says why) without a cache, without Visual Studio or with --no-vendor-cache.

--workspace runs the check on another workspace, such as the fixtures in Tests/Data/BuildConfig/, each of which is
the real workspace with one defect and must fail.

It works from any directory (Docs/Architecture.md §2.3): a relative path given on its command line is resolved against
the caller's directory, then main() makes the repository root of its own checkout the working directory.

Exit codes: 0 no findings, 1 findings or project generation failed, 2 usage error, 3 premake is missing or not the
pinned version, 5 premake timed out.
"""

from __future__ import annotations

import argparse
import dataclasses
import fnmatch
import json
import os
import re
import shlex
import shutil
import sys
import tempfile
import xml.etree.ElementTree as ElementTree
from collections.abc import Callable, Iterable
from pathlib import Path
from typing import Any

from Lib import paths, premake, toolchain, vendor_cache
from Lib.process import ToolNotFoundError
from Lib.report import EXIT_FAILED, EXIT_INIT_FAILED, EXIT_SUCCESS, EXIT_TIMEOUT, EXIT_USAGE

REPOSITORY_ROOT = paths.REPOSITORY_ROOT
VENDOR_ROOT = paths.VENDOR_ROOT
CONFIGURATIONS = paths.CONFIGURATIONS
GENERATE_TIMEOUT_SECONDS = 600.0


@dataclasses.dataclass(frozen=True)
class Target:
    name: str
    action: str
    system: str
    toolset: str | None  # premake --cc; None is the generator's default (msc for vs2026, gcc for gmake)
    dialect: str  # how compiler options are read: "msvc", "clang-cl" or "gnu"
    sanitize: str | None = None  # premake --sanitize (premake5.lua): the hardening stage's instrumented workspace


TARGETS = (
    Target("windows", "vs2026", "windows", None, "msvc"),
    Target("windows-asan", "vs2026", "windows", None, "msvc", "address"),
    Target("windows-clang", "vs2026", "windows", "clang", "clang-cl"),
    Target("linux", "gmake", "linux", None, "gnu"),
    Target("linux-clang", "gmake", "linux", "clang", "gnu"),
    Target("macosx", "xcode4", "macosx", None, "gnu"),
)
TARGET_BY_NAME = {target.name: target for target in TARGETS}


@dataclasses.dataclass(frozen=True)
class DefineFamily:
    """ABI-relevant define names of a library: exact names and name prefixes."""

    prefixes: tuple[str, ...] = ()
    names: tuple[str, ...] = ()

    def contains(self, name: str) -> bool:
        return name in self.names or any(name.startswith(prefix) for prefix in self.prefixes)


# ABI-relevant define families owned by each vendored library, from its VENDOR.md: consumers must define exactly what
# the library defines within these families. NDEBUG is compared for every library (GLOBAL_ABI_DEFINES).
_IMGUI_FAMILY = DefineFamily(prefixes=("IMGUI_",), names=("ImTextureID", "ImDrawIdx"))
_LUAU_FAMILY = DefineFamily(prefixes=("LUA_VECTOR_",), names=("LUA_USE_LONGJMP", "LUA_API", "LUACODE_API"))
VENDOR_ABI_FAMILIES: dict[str, DefineFamily] = {
    "JoltPhysics": DefineFamily(prefixes=("JPH_",)),
    "spdlog": DefineFamily(prefixes=("SPDLOG_",)),
    # M56: verblib (Vendor/miniaudio/VENDOR.md "Reverb (M56)") lets a define size its struct's arrays.
    "miniaudio": DefineFamily(
        prefixes=("MA_NO_",),
        names=("MINIAUDIO_IMPLEMENTATION", "VERBLIB_IMPLEMENTATION", "verblib_max_sample_rate_multiplier"),
    ),
    "NVRHI": DefineFamily(
        prefixes=("VULKAN_HPP_", "VK_USE_PLATFORM_"),
        names=("NOMINMAX", "VK_ENABLE_BETA_EXTENSIONS", "NVRHI_SHARED_LIBRARY_INCLUDE", "NVRHI_SHARED_LIBRARY_BUILD"),
    ),
    "Luau": _LUAU_FAMILY,
    "LuauAnalysis": _LUAU_FAMILY,
    "ImGui": _IMGUI_FAMILY,
    "ImGuizmo": DefineFamily(_IMGUI_FAMILY.prefixes, _IMGUI_FAMILY.names + ("USE_IMGUI_API", "IMGUIZMO_NAMESPACE")),
    "GLFW": DefineFamily(prefixes=("_GLFW_",), names=("GLFW_DLL",)),
    # MikkTSpace has no configuration macros (Vendor/MikkTSpace/VENDOR.md): only NDEBUG is compared for it.
    "MikkTSpace": DefineFamily(),
    # nativefiledialog-extended is built without configuration macros (its defaults, Windows backend only;
    # Vendor/nativefiledialog-extended/VENDOR.md): only NDEBUG is compared for it.
    "nfd": DefineFamily(),
    # M22 (C22.3, Docs/Decisions/0033-m22-contract.md decision 41): HarfBuzz's configuration macros (HB_NO_*, HB_TINY,
    # HB_EXPERIMENTAL_API, ...) and SheenBidi's (SB_CONFIG_*); the libraries' own private defines are listed below, and
    # SheenBidi is built without any (Vendor/HarfBuzz/VENDOR.md, Vendor/SheenBidi/VENDOR.md).
    "HarfBuzz": DefineFamily(prefixes=("HB_",)),
    "SheenBidi": DefineFamily(prefixes=("SB_CONFIG_",)),
    # CMP_Core has no configuration defines; CMP_CDECL and CMP_DEFAULTNULL, the macros cmp_core.h reads, keep their
    # defaults, and a consumer that set one would change the calling convention or the declarations it sees
    # (Vendor/CMP_Core/VENDOR.md).
    "CMP_Core": DefineFamily(prefixes=("CMP_",)),
    # libogg has no configuration macros (Vendor/libogg/VENDOR.md): only NDEBUG is compared for it.
    "ogg": DefineFamily(),
    # libopus: the macros its public headers read, which no consumer sets (Vendor/libopus/VENDOR.md); OPUS_BUILD is the
    # library's own (VENDOR_PRIVATE_DEFINES), and FIXED_POINT and its other configuration macros are read by its sources
    # only.
    "opus": DefineFamily(
        prefixes=("OPUS_",), names=("CUSTOM_MODES", "ENABLE_OPUS_CUSTOM_API", "DISABLE_PTR_CHECK", "DLL_EXPORT")
    ),
    # opusfile: opusfile.h reads no configuration macro, and OP_FIXED_POINT is the library's own
    # (Vendor/opusfile/VENDOR.md), so a consumer defines none of the family.
    "opusfile": DefineFamily(prefixes=("OP_",)),
    # tinyexr: its configuration macros (TINYEXR_USE_MINIZ, TINYEXR_USE_STB_ZLIB, TINYEXR_USE_THREAD and
    # TINYEXR_USE_OPENMP), which the library and its consumers set alike (Vendor/tinyexr/VENDOR.md).
    "tinyexr": DefineFamily(prefixes=("TINYEXR_",)),
    # M30 (Docs/Decisions/0045-m30-navigation.md): Recast reads no configuration macro in its headers
    # (RC_MAX_LAYERS_DEF and RC_MAX_NEIS_DEF are RecastLayers.cpp's own, left at their defaults), so its family stays
    # empty. Detour's DT_POLYREF64 and DT_VIRTUAL_QUERYFILTER change the layout of dtPolyRef and dtQueryFilter, so the
    # library and every consumer set them alike: DT_VIRTUAL_QUERYFILTER since M51
    # (Docs/Decisions/0070-m51-tiled-navigation.md decision 3F), DT_POLYREF64 never (Vendor/Recast/VENDOR.md,
    # Vendor/Detour/VENDOR.md).
    "Recast": DefineFamily(prefixes=("RC_",)),
    "Detour": DefineFamily(prefixes=("DT_",)),
    # M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 5): meshoptimizer is built without
    # configuration macros, and no consumer defines one (MESHOPTIMIZER_API, MESHOPTIMIZER_NO_SIMD, ...;
    # Vendor/meshoptimizer/VENDOR.md).
    "meshoptimizer": DefineFamily(prefixes=("MESHOPTIMIZER_",)),
    # M53 (Docs/Decisions/0072-m53-fonts-from-text.md decision 5): libunibreak is built without configuration macros
    # (UNIBREAK_UTF_TYPES_DEFINED and UB_LB25_OPT_HACK keep their defaults), and no consumer defines one
    # (Vendor/libunibreak/VENDOR.md).
    "libunibreak": DefineFamily(prefixes=("UNIBREAK_", "UB_")),
}
GLOBAL_ABI_DEFINES = ("NDEBUG",)

# Defines a library sets for its own translation units only, documented as ABI-neutral:
# - spdlog: SPDLOG_FWRITE_UNLOCKED is only read by spdlog's compiled sources (Vendor/spdlog/VENDOR.md).
# - Luau: NDEBUG in Release compiles out LUAU_ASSERT; no Luau layout depends on it and no Luau translation unit
#   includes vulkan.hpp (Architecture §2.2, Vendor/Luau/VENDOR.md).
# - GLFW: the backend selection _GLFW_WIN32/_GLFW_X11/_GLFW_COCOA is private (Vendor/GLFW/VENDOR.md).
# - libopus: OPUS_BUILD marks the library's own translation units; the public headers read it only to export symbols
#   from a shared library and to declare the custom-mode API to the library itself (Vendor/libopus/VENDOR.md).
# - opusfile: OP_FIXED_POINT is read by its sources only (src/internal.h; Vendor/opusfile/VENDOR.md).
VENDOR_PRIVATE_DEFINES: dict[str, frozenset[str]] = {
    "spdlog": frozenset({"SPDLOG_FWRITE_UNLOCKED"}),
    "Luau": frozenset({"NDEBUG"}),
    "LuauAnalysis": frozenset({"NDEBUG"}),
    "GLFW": frozenset({"_GLFW_WIN32", "_GLFW_X11", "_GLFW_COCOA"}),
    # - HarfBuzz: HB_NO_GETENV and HB_NO_SETLOCALE remove the library's reads of environment variables and of the C
    #   locale; only its sources read them, never a public header (Vendor/HarfBuzz/VENDOR.md).
    "HarfBuzz": frozenset({"HB_NO_GETENV", "HB_NO_SETLOCALE"}),
    "opus": frozenset({"OPUS_BUILD"}),
    "opusfile": frozenset({"OP_FIXED_POINT"}),
}

JOLT_PROJECT = "JoltPhysics"
# Vendored projects that must use the precise floating-point model like first-party code (Architecture §2.2): Jolt
# (simulation determinism, §9.1), MikkTSpace (generated tangents are cooked into meshes, which must be identical in
# every configuration, Docs/Decisions/0010-m6-decisions.md), the Luau VM (scripts' gameplay arithmetic runs in its
# interpreter and vector/math libraries on the simulation path, §11.1). LuauAnalysis only type-checks in the editor.
# HarfBuzz and SheenBidi (M22, C22.3): shaped glyph positions and bidirectional runs reach the UI's layout and the
# cooked fonts, which must be identical in every configuration (Roadmap M22: shaped text is byte-identical across them).
# CMP_Core (M23): compressed texture blocks are cooked into the asset cache, which must be identical from every
# configuration of one compiler (Docs/Decisions/0034-m23-contract.md), and tinyexr (M23): an OpenEXR image's decoded
# texels, its half-float conversion among them, are baked into a cooked environment under the same
# configuration-independent key (decision 14). Recast and Detour (M30, Docs/Decisions/0045-m30-navigation.md): a
# bake's NavMesh file must be byte-identical from the Debug and Release editors, and Detour's path queries run on the
# simulation path (§9.1). meshoptimizer (M46, Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision
# 5): generated mesh levels are cooked into meshes under the same configuration-independent key. libunibreak (M53,
# Docs/Decisions/0072-m53-fonts-from-text.md decision 5): its line-break opportunities reach the UI's layout, as
# SheenBidi's runs do.
PRECISE_VENDOR_PROJECTS = (
    JOLT_PROJECT, "MikkTSpace", "Luau", "HarfBuzz", "SheenBidi", "CMP_Core", "tinyexr", "Recast", "Detour",
    "meshoptimizer", "libunibreak",
)
DETERMINISM_DEFINE = "JPH_CROSS_PLATFORM_DETERMINISTIC"
NOT_IN_DIST = ("EditorCore", "Editor", "Tests")
BUILT_IN_DIST = ("Engine", "Runtime")

MSBUILD_NAMESPACE = {"msb": "http://schemas.microsoft.com/developer/msbuild/2003"}
CONDITION_PATTERN = re.compile(r"'\$\(Configuration\)\|\$\(Platform\)'\s*==\s*'([^|']+)\|[^']*'")
# The ClCompile settings a compile unit is read from (MsbuildCompileSettings).
MSBUILD_COMPILE_TAGS = (
    "PreprocessorDefinitions",
    "UndefinePreprocessorDefinitions",
    "AdditionalOptions",
    "FloatingPointModel",
    "EnableEnhancedInstructionSet",
)
# The platform of the generated solution (premake5.lua: x86_64 on Windows).
MSBUILD_PLATFORM = "x64"

# MSBuild EnableEnhancedInstructionSet values and the /arch: option each one stands for.
MSBUILD_INSTRUCTION_SETS = {
    "NoExtensions": "IA32",
    "StreamingSIMDExtensions": "SSE",
    "StreamingSIMDExtensions2": "SSE2",
    "AdvancedVectorExtensions": "AVX",
    "AdvancedVectorExtensions2": "AVX2",
    "AdvancedVectorExtensions512": "AVX512",
}
# GCC/Clang instruction-set feature options (-m<feature> and -mno-<feature>); -march= and -mcpu= are handled apart.
GNU_ISA_FEATURE_PATTERN = re.compile(
    r"^-m(no-)?(sse[0-9.]*|ssse3|sse4a|avx[0-9a-z_.-]*|fma4?|f16c|bmi2?|lzcnt|popcnt|abm|tbm|xop|aes|pclmul|sha|vaes|"
    r"vpclmulqdq|gfni|movbe|adx|rdrnd|rdseed|amx[0-9a-z_-]*|evex512|crc32|neon|sve[0-9]*)$"
)

# -ffast-math and the options it implies (GCC and Clang documentation), each mapped to the component it switches on
# (True) or off (False). -ffast-math and -Ofast switch every component on, -fno-fast-math switches every one off.
FAST_MATH_COMPONENT_OPTIONS: dict[str, tuple[str, bool]] = {
    "-funsafe-math-optimizations": ("unsafe math optimizations", True),
    "-fno-unsafe-math-optimizations": ("unsafe math optimizations", False),
    "-fassociative-math": ("associative math", True),
    "-fno-associative-math": ("associative math", False),
    "-freciprocal-math": ("reciprocal math", True),
    "-fno-reciprocal-math": ("reciprocal math", False),
    "-ffinite-math-only": ("finite math only", True),
    "-fno-finite-math-only": ("finite math only", False),
    "-fno-honor-nans": ("no NaNs", True),
    "-fhonor-nans": ("no NaNs", False),
    "-fno-honor-infinities": ("no infinities", True),
    "-fhonor-infinities": ("no infinities", False),
    "-fno-signed-zeros": ("no signed zeros", True),
    "-fsigned-zeros": ("no signed zeros", False),
    "-fno-trapping-math": ("no trapping math", True),
    "-ftrapping-math": ("no trapping math", False),
    "-fcx-limited-range": ("limited complex range", True),
    "-fno-cx-limited-range": ("limited complex range", False),
    "-fapprox-func": ("approximate functions", True),
    "-fno-approx-func": ("approximate functions", False),
    "-fexcess-precision=fast": ("fast excess precision", True),
    "-fexcess-precision=standard": ("fast excess precision", False),
    "-fexcess-precision=16": ("fast excess precision", False),
}
FAST_MATH_COMPONENTS = tuple(dict.fromkeys(component for component, _ in FAST_MATH_COMPONENT_OPTIONS.values()))
MSVC_UNSAFE_FP_OPTIONS = ("/fp:fast", "/fp:contract", "/qfast_transcendentals")

# AddressSanitizer (Docs/Decisions/0024-m15-contract.md decision 12): the compiler options that enable it, the Xcode
# settings that do, the configuration it instruments in the windows-asan target, and the STL macros that would hide its
# container checks.
ASAN_COMPILER_OPTIONS = ("/fsanitize=address", "-fsanitize=address")
XCODE_ASAN_SETTINGS = ("ENABLE_ADDRESS_SANITIZER", "CLANG_ADDRESS_SANITIZER")
ASAN_CONFIGURATION = "Release"
BANNED_ANNOTATION_MACROS = ("_DISABLE_VECTOR_ANNOTATION", "_DISABLE_STRING_ANNOTATION")
BANNED_MACRO_PATTERN = re.compile(r"\b(" + "|".join(BANNED_ANNOTATION_MACROS) + r")\b")
# The first-party trees and the premake scripts the banned-macro scan reads (relative to the repository root).
FIRST_PARTY_SOURCE_ROOTS = ("Engine/Source", "Editor/Source", "Runtime/Source", "Tests/Source")
SOURCE_SUFFIXES = (".h", ".hpp", ".inl", ".c", ".cc", ".cpp", ".m", ".mm")


class UsageError(Exception):
    """Bad arguments (exit code 2)."""


class GenerationError(Exception):
    """premake failed to generate a target (exit code 1)."""


class GenerationTimeout(Exception):
    """premake did not finish within GENERATE_TIMEOUT_SECONDS (exit code 5)."""


@dataclasses.dataclass
class CompileUnit:
    """Effective compile settings of one project configuration, or of one file that overrides them."""

    defines: list[str]  # effective defines (NAME or NAME=VALUE) after every -D/-U in command-line order
    flags: list[str]  # compiler options in command-line order (clang-cl's /clang: prefix removed)
    msvc_fp_model: str | None = None  # MSVC FloatingPointModel element (None: compiler default /fp:precise)
    msvc_instruction_set: str | None = None  # MSVC EnableEnhancedInstructionSet element, as an /arch: value
    file: str | None = None  # set for a per-file override


@dataclasses.dataclass
class Project:
    name: str
    sources: list[Path] = dataclasses.field(default_factory=list)
    headers: list[Path] = dataclasses.field(default_factory=list)  # vs2026 ClInclude items
    include_dirs: dict[str, set[str]] = dataclasses.field(default_factory=dict)  # config -> normalized paths
    units: dict[str, list[CompileUnit]] = dataclasses.field(default_factory=dict)  # config -> units (first: project)
    tool_architectures: dict[str, str] = dataclasses.field(default_factory=dict)  # MSBuild host tools, by config
    # Configurations whose build setting enables AddressSanitizer (MSBuild EnableASAN, Xcode's sanitizer settings, or
    # -fsanitize=address in the link flags); the compile options' /fsanitize=address is read from the units.
    asan_settings: set[str] = dataclasses.field(default_factory=set)
    utility: bool = False  # an MSBuild Utility project (the Shaders build step) compiles nothing


@dataclasses.dataclass
class GeneratedWorkspace:
    target: Target
    projects: dict[str, Project]
    dist_builds: dict[str, bool] | None = None  # vs2026 only: project -> built in the Dist solution configuration


def normalize_path(path: Path) -> str:
    return os.path.normcase(os.path.normpath(str(path.resolve())))


def define_name(define: str) -> str:
    return define.split("=", 1)[0].strip()


def strip_clang_cl_prefix(flags: Iterable[str]) -> list[str]:
    """clang-cl passes GCC-style options through /clang:<option>; read them like any other option."""
    return [flag[len("/clang:") :] if flag.startswith("/clang:") else flag for flag in flags]


def define_operations(flags: Iterable[str]) -> list[tuple[str, str]]:
    """The -D/-U (and /D, /U) options in `flags`, in order, as ("D", "NAME[=VALUE]") or ("U", "NAME")."""
    operations: list[tuple[str, str]] = []
    pending: str | None = None
    for flag in flags:
        if pending is not None:
            operations.append((pending, flag))
            pending = None
            continue
        if len(flag) >= 2 and flag[0] in "-/" and flag[1] in "DU":
            value = flag[2:]
            if value:
                operations.append((flag[1], value))
            else:
                pending = flag[1]
    return operations


def apply_define_operations(operations: Iterable[tuple[str, str]]) -> list[str]:
    """Effective defines after `operations` in command-line order: the last -D or -U of a name wins."""
    state: dict[str, str | None] = {}
    for operation, value in operations:
        name = define_name(value)
        state.pop(name, None)
        state[name] = value if operation == "D" else None
    return [value for value in state.values() if value is not None]


# --------------------------------------------------------------------------------------------------------------------
# Generation
# --------------------------------------------------------------------------------------------------------------------


def generate(premake_executable: Path, workspace_script: Path, target: Target, output: Path) -> None:
    arguments = [f"--file={workspace_script}", "--fatal", f"--os={target.system}"]
    if target.toolset:
        arguments.append(f"--cc={target.toolset}")
    if target.sanitize:
        arguments.append(f"--sanitize={target.sanitize}")
    arguments += [f"--to={output}", target.action]
    result = premake.run(arguments, timeout=GENERATE_TIMEOUT_SECONDS, premake=premake_executable)
    if result.timed_out:
        raise GenerationTimeout(f"premake {' '.join(arguments)} {result.describe_exit()}")
    if not result.succeeded:
        raise GenerationError(f"premake {' '.join(arguments)} failed ({result.describe_exit()}):\n{result.tail(20)}")


# --------------------------------------------------------------------------------------------------------------------
# Visual Studio (.vcxproj, .slnx)
# --------------------------------------------------------------------------------------------------------------------


def condition_configuration(element: ElementTree.Element) -> str | None:
    match = CONDITION_PATTERN.search(element.get("Condition", ""))
    return match.group(1) if match else None


def split_msbuild_list(text: str | None) -> list[str]:
    if not text:
        return []
    return [item.strip() for item in text.split(";") if item.strip() and not item.strip().startswith(("%(", "$("))]


def msbuild_path(base: Path, value: str) -> Path:
    """A path from a .vcxproj (relative to `base`, backslash-separated) as a host path. On Linux and macOS a backslash
    is an ordinary file-name character, so it must be converted before joining, or no vcxproj path would ever match a
    directory such as Vendor/."""
    return base / value.replace("\\", "/")


def split_msvc_options(text: str | None) -> list[str]:
    if not text:
        return []
    return [option for option in shlex.split(text, posix=False) if not option.startswith("%(")]


@dataclasses.dataclass
class MsbuildCompileSettings:
    """The ClCompile settings of a project configuration, or of one file with the project's settings applied."""

    defines: list[str]
    undefines: list[str]
    options: list[str]
    fp_model: str | None
    instruction_set: str | None  # an /arch: value


def msbuild_inherits(text: str | None, tag: str) -> bool:
    """A file-level element replaces the project's value unless it is absent or lists %(<tag>)."""
    return text is None or f"%({tag})" in text


def msbuild_settings(values: dict[str, str | None], parent: MsbuildCompileSettings | None) -> MsbuildCompileSettings:
    defines_text = values.get("PreprocessorDefinitions")
    undefines_text = values.get("UndefinePreprocessorDefinitions")
    options_text = values.get("AdditionalOptions")
    instruction_set_text = values.get("EnableEnhancedInstructionSet")
    instruction_set = MSBUILD_INSTRUCTION_SETS.get(instruction_set_text) if instruction_set_text else None
    settings = MsbuildCompileSettings(
        split_msbuild_list(defines_text),
        split_msbuild_list(undefines_text),
        split_msvc_options(options_text),
        values.get("FloatingPointModel") or None,
        instruction_set,
    )
    if parent is None:
        return settings
    if msbuild_inherits(defines_text, "PreprocessorDefinitions"):
        settings.defines = parent.defines + settings.defines
    if msbuild_inherits(undefines_text, "UndefinePreprocessorDefinitions"):
        settings.undefines = parent.undefines + settings.undefines
    if msbuild_inherits(options_text, "AdditionalOptions"):
        settings.options = parent.options + settings.options
    settings.fp_model = settings.fp_model or parent.fp_model
    settings.instruction_set = settings.instruction_set or parent.instruction_set
    return settings


def msbuild_unit(settings: MsbuildCompileSettings, file: str | None) -> CompileUnit:
    """MSBuild's CL task passes /D (PreprocessorDefinitions), then /U (UndefinePreprocessorDefinitions), then
    AdditionalOptions, which may hold more /D and /U options."""
    flags = strip_clang_cl_prefix(settings.options)
    operations = [("D", define) for define in settings.defines] + [("U", name) for name in settings.undefines]
    operations += define_operations(flags)
    return CompileUnit(apply_define_operations(operations), flags, settings.fp_model, settings.instruction_set, file)


def parse_vcxproj(path: Path) -> Project:
    root = ElementTree.parse(path).getroot()
    base = path.parent
    project = Project(path.stem)
    tags = MSBUILD_COMPILE_TAGS
    settings: dict[str, MsbuildCompileSettings] = {}

    for group in root.findall("msb:PropertyGroup", MSBUILD_NAMESPACE):
        config = condition_configuration(group)
        architecture = group.find("msb:PreferredToolArchitecture", MSBUILD_NAMESPACE)
        if architecture is not None:
            for name in ([config] if config is not None else CONFIGURATIONS):
                project.tool_architectures[name] = architecture.text or ""
        configuration_type = group.find("msb:ConfigurationType", MSBUILD_NAMESPACE)
        if configuration_type is not None and (configuration_type.text or "").strip() == "Utility":
            project.utility = True
        asan = group.find("msb:EnableASAN", MSBUILD_NAMESPACE)
        if asan is not None and (asan.text or "").strip().lower() == "true":
            project.asan_settings.update([config] if config is not None else CONFIGURATIONS)
        if config is None:
            continue
        directories = project.include_dirs.setdefault(config, set())
        for tag in ("ExternalIncludePath", "IncludePath"):
            for element in group.findall(f"msb:{tag}", MSBUILD_NAMESPACE):
                directories.update(normalize_path(msbuild_path(base, item))
                                   for item in split_msbuild_list(element.text))

    for group in root.findall("msb:ItemDefinitionGroup", MSBUILD_NAMESPACE):
        config = condition_configuration(group)
        link = group.find("msb:Link/msb:AdditionalOptions", MSBUILD_NAMESPACE)
        if config is not None and link is not None and any(
                option.lower() in ASAN_COMPILER_OPTIONS for option in split_msvc_options(link.text)):
            project.asan_settings.add(config)
        compile_settings = group.find("msb:ClCompile", MSBUILD_NAMESPACE)
        if config is None or compile_settings is None:
            continue
        values: dict[str, str | None] = {}
        for tag in tags + ("AdditionalIncludeDirectories",):
            element = compile_settings.find(f"msb:{tag}", MSBUILD_NAMESPACE)
            values[tag] = element.text or "" if element is not None else None
        project.include_dirs.setdefault(config, set()).update(
            normalize_path(msbuild_path(base, item))
            for item in split_msbuild_list(values["AdditionalIncludeDirectories"])
        )
        settings[config] = msbuild_settings(values, None)
        project.units.setdefault(config, []).insert(0, msbuild_unit(settings[config], None))

    for item in root.iter(f"{{{MSBUILD_NAMESPACE['msb']}}}ClInclude"):
        include = item.get("Include")
        if include is not None:
            project.headers.append(msbuild_path(base, include).resolve())
    for item in root.iter(f"{{{MSBUILD_NAMESPACE['msb']}}}ClCompile"):
        include = item.get("Include")
        if include is None:
            continue
        project.sources.append(msbuild_path(base, include).resolve())
        overrides: dict[str, dict[str, str | None]] = {}
        for child in item:
            config = condition_configuration(child)
            tag = child.tag.split("}", 1)[-1]
            if config is not None:
                overrides.setdefault(config, {})[tag] = child.text or ""
        for config, values in overrides.items():
            if (values.get("ExcludedFromBuild") or "").lower() == "true":
                continue
            if not set(tags) & values.keys() or config not in settings:
                continue
            project.units[config].append(msbuild_unit(msbuild_settings(values, settings[config]), include))
    return project


def parse_slnx_dist_builds(path: Path) -> dict[str, bool]:
    """Return, for every project in the solution, whether it is built in the Dist solution configuration."""
    root = ElementTree.parse(path).getroot()
    platforms = [element.get("Name", "") for element in root.iter("Platform") if element.get("Name")]
    solution_configs = [f"Dist|{platform}" for platform in platforms] or ["Dist|x64"]
    builds: dict[str, bool] = {}
    for element in root.iter("Project"):
        name = Path(element.get("Path", "").replace("\\", "/")).stem
        default = True
        specific: list[tuple[str, bool]] = []
        for build in element.findall("Build"):
            value = build.get("Project", "true").lower() != "false"
            pattern = build.get("Solution")
            if pattern is None:
                default = value
            else:
                specific.append((pattern, value))
        result = True
        for solution_config in solution_configs:
            matched = [value for pattern, value in specific if fnmatch.fnmatchcase(solution_config, pattern)]
            result = result and (matched[-1] if matched else default)
        builds[name] = result
    return builds


def load_visual_studio(directory: Path, target: Target) -> GeneratedWorkspace:
    projects = {project.name: project for project in map(parse_vcxproj, sorted(directory.glob("*.vcxproj")))}
    solutions = sorted(directory.glob("*.slnx"))
    if len(solutions) != 1:
        raise GenerationError(f"expected exactly one .slnx in {directory}, found {len(solutions)}")
    return GeneratedWorkspace(target, projects, parse_slnx_dist_builds(solutions[0]))


# --------------------------------------------------------------------------------------------------------------------
# GNU make (premake gmake)
# --------------------------------------------------------------------------------------------------------------------

MAKE_CONFIG_PATTERN = re.compile(r"^(?:else\s+)?ifeq\s+\(\$\(config\),(\w+)\)\s*$")
MAKE_ASSIGNMENT_PATTERN = re.compile(
    r"^\s*(DEFINES|INCLUDES|ALL_CXXFLAGS|ALL_CFLAGS|ALL_LDFLAGS|PERFILE_FLAGS_\d+)\s*\+?=\s*(.*)$")
MAKE_CONDITIONAL_PATTERN = re.compile(r"^(?:ifeq|ifneq|ifdef|ifndef)\b")
MAKE_SOURCE_RULE_PATTERN = re.compile(r"^\$\(OBJDIR\)/\S+\.o:\s+(\S+)")
MAKE_VARIABLE_PATTERN = re.compile(r"^\$\((\w+)\)$")


def parse_makefile(path: Path) -> Project:
    """Parse a premake gmake project makefile: per-configuration DEFINES, INCLUDES and compiler flags.

    premake's compile command is $(CXX) $(ALL_CXXFLAGS) ..., where ALL_CXXFLAGS starts with $(ALL_CPPFLAGS) (which
    holds $(DEFINES) and $(INCLUDES)) and continues with the compiler options and buildoptions. So the -D/-U of
    DEFINES come first, then those of the options, then those of a file's PERFILE_FLAGS."""
    project = Project(path.stem)
    base = path.parent
    config_names = {name.lower(): name for name in CONFIGURATIONS}
    # Assignments outside any "ifeq ($(config),...)" block apply to every configuration; premake writes a variable
    # there when it is identical in all of them.
    shared = "*"
    current: str = shared
    values: dict[str, dict[str, list[str]]] = {}
    # Conditionals nest: the Clang makefiles have "ifeq ($(origin CC), default) ... endif" inside each configuration
    # block. depth counts the open conditionals; the configuration block is the outermost one.
    depth = 0

    for line in path.read_text(encoding="utf-8").splitlines():
        stripped = line.strip()
        match = MAKE_CONFIG_PATTERN.match(line)
        if match and (depth == 0 or (depth == 1 and stripped.startswith("else"))):
            current = config_names.get(match.group(1).lower(), match.group(1))
            depth = 1
            continue
        if MAKE_CONDITIONAL_PATTERN.match(stripped):
            depth += 1
            continue
        if stripped == "endif":
            depth = max(0, depth - 1)
            if depth == 0:
                current = shared
            continue
        source = MAKE_SOURCE_RULE_PATTERN.match(line)
        if source:
            project.sources.append((base / source.group(1)).resolve())
            continue
        assignment = MAKE_ASSIGNMENT_PATTERN.match(line)
        if assignment:
            tokens = shlex.split(assignment.group(2), posix=True)
            values.setdefault(current, {}).setdefault(assignment.group(1), []).extend(tokens)

    common = values.pop(shared, {})
    for config in [name for name in CONFIGURATIONS if name in values] or list(CONFIGURATIONS):
        variables: dict[str, list[str]] = {}
        for source_values in (common, values.get(config, {})):
            for name, tokens in source_values.items():
                variables.setdefault(name, []).extend(tokens)
        includes: set[str] = set()
        tokens = variables.get("INCLUDES", [])
        for index, token in enumerate(tokens):
            if token.startswith("-isystem") and len(token) > len("-isystem"):
                includes.add(normalize_path(base / token[len("-isystem") :]))
            elif token.startswith("-I") and len(token) > 2:
                includes.add(normalize_path(base / token[2:]))
            elif token in ("-isystem", "-I") and index + 1 < len(tokens):
                includes.add(normalize_path(base / tokens[index + 1]))
        project.include_dirs[config] = includes

        def expand(name: str, variables: dict[str, list[str]] = variables) -> list[str]:
            result: list[str] = []
            for token in variables.get(name, []):
                reference = MAKE_VARIABLE_PATTERN.match(token)
                if reference is None:
                    result.append(token)
                elif reference.group(1) in variables and reference.group(1) != name:
                    result.extend(expand(reference.group(1)))
            return result

        define_flags = variables.get("DEFINES", [])
        # premake compiles .c files with $(CC) $(ALL_CFLAGS) and every other source with $(CXX) $(ALL_CXXFLAGS). The
        # project's own unit uses the flags of its C++ sources (first-party projects, JoltPhysics), or ALL_CFLAGS when
        # all of its sources are C (MikkTSpace); a project with both gets a second unit for its C sources.
        c_sources = any(source.suffix.lower() == ".c" for source in project.sources)
        cxx_sources = any(source.suffix.lower() != ".c" for source in project.sources)
        if cxx_sources or not c_sources:
            language = "ALL_CXXFLAGS" if "ALL_CXXFLAGS" in variables else "ALL_CFLAGS"
        else:
            language = "ALL_CFLAGS"
        flags = expand(language)
        units = [CompileUnit(apply_define_operations(define_operations(define_flags + flags)), flags)]
        if language == "ALL_CXXFLAGS" and c_sources and "ALL_CFLAGS" in variables:
            c_flags = expand("ALL_CFLAGS")
            c_defines = apply_define_operations(define_operations(define_flags + c_flags))
            units.append(CompileUnit(c_defines, c_flags, file="*.c"))
        for name in sorted(variable for variable in variables if variable.startswith("PERFILE_FLAGS_")):
            file_flags = expand(name)
            operations = define_operations(define_flags + file_flags)
            units.append(CompileUnit(apply_define_operations(operations), file_flags, file=name))
        project.units[config] = units
        if any(flag in ASAN_COMPILER_OPTIONS for flag in expand("ALL_LDFLAGS")):
            project.asan_settings.add(config)
    return project


def load_gmake(directory: Path, target: Target) -> GeneratedWorkspace:
    projects = {project.name: project for project in map(parse_makefile, sorted(directory.glob("*.make")))}
    return GeneratedWorkspace(target, projects)


# --------------------------------------------------------------------------------------------------------------------
# Xcode (premake xcode4, project.pbxproj in the old-style property list format)
# --------------------------------------------------------------------------------------------------------------------

PLIST_TOKEN_PATTERN = re.compile(
    r'\s+|/\*.*?\*/|//[^\n]*|"(?:[^"\\]|\\.)*"|[{}();=,]|[^\s{}();=,"]+',
    re.DOTALL,
)


def parse_old_style_plist(text: str) -> Any:
    tokens: list[str] = []
    for match in PLIST_TOKEN_PATTERN.finditer(text):
        token = match.group(0)
        if token.isspace() or token.startswith(("/*", "//")):
            continue
        tokens.append(token)
    position = 0

    def value() -> Any:
        nonlocal position
        token = tokens[position]
        position += 1
        if token == "{":
            result: dict[str, Any] = {}
            while tokens[position] != "}":
                key = scalar(tokens[position])
                position += 1
                if tokens[position] != "=":
                    raise ValueError(f"expected '=' after key {key!r}")
                position += 1
                result[key] = value()
                if tokens[position] == ";":
                    position += 1
            position += 1
            return result
        if token == "(":
            items: list[Any] = []
            while tokens[position] != ")":
                items.append(value())
                if tokens[position] == ",":
                    position += 1
            position += 1
            return items
        return scalar(token)

    def scalar(token: str) -> str:
        if token.startswith('"'):
            body = token[1:-1]
            return re.sub(r"\\(.)", lambda escape: {"n": "\n", "t": "\t"}.get(escape.group(1), escape.group(1)), body)
        return token

    return value()


def xcode_list(value: Any) -> list[str]:
    if value is None:
        return []
    if isinstance(value, list):
        return [str(item) for item in value]
    return shlex.split(str(value), posix=True)


def merge_xcode_setting(inherited: list[str], own: list[str] | None) -> list[str]:
    if own is None:
        return list(inherited)
    result: list[str] = []
    for item in own:
        result.extend(inherited if item == "$(inherited)" else [item])
    return result


def parse_pbxproj(path: Path) -> Project:
    root = parse_old_style_plist(path.read_text(encoding="utf-8"))
    objects: dict[str, dict[str, Any]] = root["objects"]
    source_root = path.parent.parent  # SRCROOT: the directory that contains the .xcodeproj
    project = Project(path.parent.stem)

    def configurations(list_id: str) -> dict[str, dict[str, Any]]:
        configuration_list = objects[list_id]
        return {
            objects[item]["name"]: objects[item].get("buildSettings", {})
            for item in configuration_list.get("buildConfigurations", [])
        }

    pbx_project = next(entry for entry in objects.values() if entry.get("isa") == "PBXProject")
    project_level = configurations(pbx_project["buildConfigurationList"])
    targets = [entry for entry in objects.values() if entry.get("isa") in ("PBXNativeTarget", "PBXAggregateTarget")]
    target_level = configurations(targets[0]["buildConfigurationList"]) if targets else {}

    # Source files: resolve PBXFileReference paths through their PBXGroup ancestors.
    parents: dict[str, str] = {}
    for identifier, entry in objects.items():
        if entry.get("isa") in ("PBXGroup", "PBXVariantGroup"):
            for child in entry.get("children", []):
                parents[child] = identifier

    def file_path(identifier: str) -> Path:
        entry = objects[identifier]
        parts = [entry.get("path", "")]
        tree = entry.get("sourceTree", "<group>")
        current = identifier
        while tree == "<group>" and current in parents:
            current = parents[current]
            group = objects[current]
            if "path" in group:
                parts.append(group["path"])
            tree = group.get("sourceTree", "<group>")
        relative = Path(*reversed([part for part in parts if part])) if any(parts) else Path()
        return relative if tree == "<absolute>" else source_root / relative

    per_file_flags: list[tuple[str, list[str]]] = []
    for entry in objects.values():
        if entry.get("isa") == "PBXSourcesBuildPhase":
            for build_file in entry.get("files", []):
                reference = objects[build_file].get("fileRef")
                if reference in objects:
                    source = file_path(reference).resolve()
                    project.sources.append(source)
                    compiler_flags = objects[build_file].get("settings", {}).get("COMPILER_FLAGS")
                    if compiler_flags:
                        per_file_flags.append((source.name, xcode_list(compiler_flags)))

    for config in CONFIGURATIONS:
        if config not in project_level and config not in target_level:
            continue
        merged: dict[str, list[str]] = {}
        for key in (
            "GCC_PREPROCESSOR_DEFINITIONS",
            "HEADER_SEARCH_PATHS",
            "USER_HEADER_SEARCH_PATHS",
            "SYSTEM_HEADER_SEARCH_PATHS",
            "OTHER_CFLAGS",
            "OTHER_CPLUSPLUSFLAGS",
        ):
            inherited = xcode_list(project_level.get(config, {}).get(key))
            own = target_level.get(config, {}).get(key)
            merged[key] = merge_xcode_setting(inherited, None if own is None else xcode_list(own))
        fast_math = "YES" in (
            target_level.get(config, {}).get("GCC_FAST_MATH"),
            project_level.get(config, {}).get("GCC_FAST_MATH"),
        )
        if any("YES" in (target_level.get(config, {}).get(setting), project_level.get(config, {}).get(setting))
               for setting in XCODE_ASAN_SETTINGS):
            project.asan_settings.add(config)

        # C++ files compile with OTHER_CPLUSPLUSFLAGS, whose default is $(OTHER_CFLAGS); C files with OTHER_CFLAGS.
        # GCC_FAST_MATH adds -ffast-math ahead of both. Xcode passes GCC_PREPROCESSOR_DEFINITIONS as -D options before
        # them. The project's own unit uses the C++ flags, or the C flags when all of its sources are C (MikkTSpace); a
        # project with both gets a second unit for its C sources.
        other_c = merged["OTHER_CFLAGS"]
        other_cpp: list[str] = []
        for flag in merged["OTHER_CPLUSPLUSFLAGS"] or ["$(OTHER_CFLAGS)"]:
            other_cpp.extend(other_c if flag == "$(OTHER_CFLAGS)" else [flag])
        fast_math_flags = ["-ffast-math"] if fast_math else []
        c_sources = any(source.suffix.lower() == ".c" for source in project.sources)
        cxx_sources = any(source.suffix.lower() != ".c" for source in project.sources)
        flags = fast_math_flags + (other_c if c_sources and not cxx_sources else other_cpp)
        listed = [("D", define) for define in merged["GCC_PREPROCESSOR_DEFINITIONS"] if define != "$(inherited)"]
        project.units[config] = [CompileUnit(apply_define_operations(listed + define_operations(flags)), flags)]
        if c_sources and cxx_sources:
            c_flags = fast_math_flags + other_c
            project.units[config].append(
                CompileUnit(apply_define_operations(listed + define_operations(c_flags)), c_flags, file="*.c")
            )
        for file_name, file_flags in per_file_flags:
            combined = flags + file_flags
            defines = apply_define_operations(listed + define_operations(combined))
            project.units[config].append(CompileUnit(defines, combined, file=file_name))
        project.include_dirs[config] = {
            normalize_path(source_root / directory)
            for key in ("HEADER_SEARCH_PATHS", "USER_HEADER_SEARCH_PATHS", "SYSTEM_HEADER_SEARCH_PATHS")
            for directory in merged[key]
            if not directory.startswith("$(")
        }
    return project


def load_xcode(directory: Path, target: Target) -> GeneratedWorkspace:
    projects = {
        project.name: project for project in map(parse_pbxproj, sorted(directory.glob("*.xcodeproj/project.pbxproj")))
    }
    return GeneratedWorkspace(target, projects)


LOADERS: dict[str, Callable[[Path, Target], GeneratedWorkspace]] = {
    "vs2026": load_visual_studio,
    "gmake": load_gmake,
    "xcode4": load_xcode,
}


# --------------------------------------------------------------------------------------------------------------------
# Checks
# --------------------------------------------------------------------------------------------------------------------


# The source suffixes a project compiles (headers and other listed files compile nothing).
COMPILED_SUFFIXES = (".c", ".cc", ".cpp", ".m", ".mm")


def classify(projects: dict[str, Project]) -> tuple[set[str], set[str]]:
    """Split projects into vendored libraries (every compiled source under Vendor/) and first-party projects."""
    vendor_root = normalize_path(VENDOR_ROOT) + os.sep
    vendored: set[str] = set()
    first_party: set[str] = set()
    for name, project in projects.items():
        compiled = [source for source in project.sources if source.suffix.lower() in COMPILED_SUFFIXES]
        if not compiled:
            continue
        if all(normalize_path(source).startswith(vendor_root) for source in compiled):
            vendored.add(name)
        else:
            first_party.add(name)
    return vendored, first_party


def abi_filter(vendor: str) -> Callable[[str], bool]:
    family = VENDOR_ABI_FAMILIES.get(vendor, DefineFamily())
    private = VENDOR_PRIVATE_DEFINES.get(vendor, frozenset())

    def relevant(define: str) -> bool:
        name = define_name(define)
        if name in private:
            return False
        return name in GLOBAL_ABI_DEFINES or family.contains(name)

    return relevant


def library_directory(vendor: Project) -> str | None:
    """The normalized Vendor/<Lib> directory of a vendored project's compiled sources; None when they lie in several
    libraries' directories (or outside Vendor/)."""
    vendor_root = normalize_path(VENDOR_ROOT) + os.sep
    directories = set()
    for source in vendor.sources:
        if source.suffix.lower() not in COMPILED_SUFFIXES:
            continue
        path = normalize_path(source)
        if not path.startswith(vendor_root):
            return None
        directories.add(path[len(vendor_root):].split(os.sep, 1)[0])
    return vendor_root + directories.pop() if len(directories) == 1 else None


def consumers_of(vendor: Project, projects: dict[str, Project], config: str) -> list[Project]:
    """The projects that include `vendor`'s headers: their include path shares one of its own include directories, those
    below its library directory (all of them when it has none). An include directory a library borrows from another one
    (miniaudio's Vendor/stb and the Ogg Opus libraries' include directories, ImGuizmo's Vendor/imgui) holds that other
    library's headers, so sharing it makes no consumer of the borrower: libogg is no consumer of miniaudio."""
    directory = library_directory(vendor)
    own = {
        path
        for path in vendor.include_dirs.get(config, set())
        if directory is None or path == directory or path.startswith(directory + os.sep)
    }
    return [
        project
        for project in projects.values()
        if project.name != vendor.name and own & project.include_dirs.get(config, set())
    ]


def unit_location(project: str, unit: CompileUnit) -> str:
    return project + (f" (file {unit.file})" if unit.file else "")


def check_abi_defines(workspace: GeneratedWorkspace, vendored: set[str], findings: list[str]) -> None:
    target = workspace.target.name
    for vendor_name in sorted(vendored & workspace.projects.keys()):
        vendor = workspace.projects[vendor_name]
        relevant = abi_filter(vendor_name)
        for config in CONFIGURATIONS:
            if config not in vendor.units:
                continue
            expected = {define for define in vendor.units[config][0].defines if relevant(define)}
            for unit in vendor.units[config][1:]:
                own = {define for define in unit.defines if relevant(define)}
                if own != expected:
                    findings.append(
                        f"[{target}] {config}: {vendor_name} file {unit.file} overrides ABI defines "
                        f"{sorted(own ^ expected)}"
                    )
            for consumer in consumers_of(vendor, workspace.projects, config):
                for unit in consumer.units.get(config, []):
                    actual = {define for define in unit.defines if relevant(define)}
                    where = unit_location(consumer.name, unit)
                    # A missing or extra JPH_CROSS_PLATFORM_DETERMINISTIC has its own finding (determinism check).
                    missing = sorted(d for d in expected - actual if define_name(d) != DETERMINISM_DEFINE)
                    extra = sorted(d for d in actual - expected if define_name(d) != DETERMINISM_DEFINE)
                    if missing:
                        findings.append(
                            f"[{target}] {config}: {where} includes {vendor_name} headers but lacks "
                            f"{', '.join(missing)} that {vendor_name} defines (ABI mismatch)"
                        )
                    if extra:
                        findings.append(
                            f"[{target}] {config}: {where} includes {vendor_name} headers but defines "
                            f"{', '.join(extra)} that {vendor_name} does not (ABI mismatch)"
                        )


def check_determinism_define(workspace: GeneratedWorkspace, findings: list[str]) -> None:
    target = workspace.target.name
    jolt = workspace.projects.get(JOLT_PROJECT)
    if jolt is None:
        findings.append(f"[{target}] project {JOLT_PROJECT} not found in the generated workspace")
        return
    for config in CONFIGURATIONS:
        units = jolt.units.get(config)
        if not units:
            findings.append(f"[{target}] {JOLT_PROJECT} has no {config} configuration")
            continue
        for unit in units:
            if DETERMINISM_DEFINE not in map(define_name, unit.defines):
                findings.append(
                    f"[{target}] {config}: {unit_location(JOLT_PROJECT, unit)} does not define {DETERMINISM_DEFINE}"
                )
        for consumer in consumers_of(jolt, workspace.projects, config):
            for unit in consumer.units.get(config, []):
                if DETERMINISM_DEFINE not in map(define_name, unit.defines):
                    findings.append(
                        f"[{target}] {config}: {unit_location(consumer.name, unit)} includes Jolt headers but does "
                        f"not define {DETERMINISM_DEFINE}"
                    )


def instruction_set(unit: CompileUnit) -> dict[str, str]:
    """The effective instruction-set options of a unit: /arch: (or EnableEnhancedInstructionSet), -march=, -mcpu=
    and every -m<feature>/-mno-<feature>, the last option of each kind winning."""
    state: dict[str, str] = {}
    if unit.msvc_instruction_set:
        state["/arch:"] = unit.msvc_instruction_set
    for flag in unit.flags:
        lower = flag.lower()
        if lower.startswith(("/arch:", "-arch:")):
            state["/arch:"] = flag.split(":", 1)[1].upper()
        elif flag.startswith(("-march=", "-mcpu=")):
            option, value = flag.split("=", 1)
            state[option + "="] = value
        else:
            match = GNU_ISA_FEATURE_PATTERN.match(flag)
            if match:
                state["-m" + match.group(2)] = "off" if match.group(1) else "on"
    return state


def describe_instruction_set(state: dict[str, str]) -> str:
    if not state:
        return "compiler default"
    words = []
    for option, value in sorted(state.items()):
        if option.startswith("-m") and not option.endswith("="):
            words.append(option if value == "on" else "-mno-" + option[2:])
        else:
            words.append(option + value)
    return " ".join(words)


def check_jolt_instruction_set(workspace: GeneratedWorkspace, findings: list[str]) -> None:
    target = workspace.target.name
    jolt = workspace.projects.get(JOLT_PROJECT)
    if jolt is None:
        return
    for config in CONFIGURATIONS:
        units = jolt.units.get(config)
        if not units:
            continue
        expected = instruction_set(units[0])
        checked = [(JOLT_PROJECT, unit) for unit in units[1:]]
        checked += [
            (consumer.name, unit)
            for consumer in consumers_of(jolt, workspace.projects, config)
            for unit in consumer.units.get(config, [])
        ]
        for name, unit in checked:
            actual = instruction_set(unit)
            if actual != expected:
                findings.append(
                    f"[{target}] {config}: {unit_location(name, unit)} is compiled for a different instruction set "
                    f"({describe_instruction_set(actual)}) than JoltPhysics ({describe_instruction_set(expected)}); "
                    "Jolt's inline vector code and its JPH_USE_* feature macros must match the library (ODR, "
                    "determinism; Docs/Architecture.md section 2.2)"
                )


def gnu_floating_point_problems(flags: list[str]) -> list[str]:
    """Evaluate GCC/Clang floating-point options in command-line order (the last one wins)."""
    components = dict.fromkeys(FAST_MATH_COMPONENTS, False)
    fast_math = False
    contract: str | None = None
    for flag in flags:
        if flag in ("-ffast-math", "-Ofast"):
            fast_math = True
            components = dict.fromkeys(FAST_MATH_COMPONENTS, True)
        elif flag == "-fno-fast-math":
            fast_math = False
            components = dict.fromkeys(FAST_MATH_COMPONENTS, False)
        elif flag in FAST_MATH_COMPONENT_OPTIONS:
            component, enabled = FAST_MATH_COMPONENT_OPTIONS[flag]
            components[component] = enabled
        elif flag.startswith("-ffp-model="):
            model = flag.split("=", 1)[1]
            fast_math = model in ("fast", "aggressive")
            components = dict.fromkeys(FAST_MATH_COMPONENTS, fast_math)
            contract = {"fast": "fast", "aggressive": "fast", "precise": "on", "strict": "off"}.get(model, contract)
        elif flag.startswith("-ffp-contract="):
            contract = flag.split("=", 1)[1]
    problems = []
    if fast_math:
        problems.append("fast math is in effect (-ffast-math, -Ofast or -ffp-model=fast)")
    enabled = [component for component, on in components.items() if on]
    if enabled and not fast_math:
        problems.append(f"fast-math components are in effect ({', '.join(enabled)})")
    if contract != "off":
        if contract is None:
            problems.append("-ffp-contract=off is missing (GCC's C++ default is 'fast', clang-cl's is 'on')")
        else:
            problems.append(f"-ffp-contract is {contract!r} instead of 'off'")
    return problems


def msvc_floating_point_problems(unit: CompileUnit) -> list[str]:
    problems = []
    if unit.msvc_fp_model and unit.msvc_fp_model.lower() == "fast":
        problems.append("FloatingPointModel=Fast")
    for flag in unit.flags:
        normalized = "/" + flag[1:].lower() if flag[:1] in "-/" else flag.lower()
        if normalized in MSVC_UNSAFE_FP_OPTIONS:
            problems.append(flag)
    return problems


def check_floating_point(workspace: GeneratedWorkspace, first_party: set[str], findings: list[str]) -> None:
    target = workspace.target
    for name in sorted((first_party | set(PRECISE_VENDOR_PROJECTS)) & workspace.projects.keys()):
        for config, units in workspace.projects[name].units.items():
            for unit in units:
                problems: list[str] = []
                if target.dialect in ("msvc", "clang-cl"):
                    problems += msvc_floating_point_problems(unit)
                if target.dialect in ("gnu", "clang-cl"):
                    problems += gnu_floating_point_problems(unit.flags)
                for problem in problems:
                    findings.append(
                        f"[{target.name}] {config}: {unit_location(name, unit)} uses a non-precise floating-point "
                        f"model: {problem} (first-party projects, JoltPhysics, MikkTSpace, Luau, HarfBuzz, SheenBidi, "
                        "CMP_Core, tinyexr, Recast, Detour, meshoptimizer and libunibreak must use the precise "
                        "model, Docs/Architecture.md section 2.2)"
                    )


def check_solution(workspace: GeneratedWorkspace, findings: list[str]) -> None:
    target = workspace.target.name
    builds = workspace.dist_builds or {}
    for name in NOT_IN_DIST:
        if name not in builds:
            findings.append(f"[{target}] project {name} is missing from the solution")
        elif builds[name]:
            findings.append(f"[{target}] the solution builds {name} in Dist (it must have Build=false there)")
    for name in BUILT_IN_DIST:
        if name not in builds:
            findings.append(f"[{target}] project {name} is missing from the solution")
        elif not builds[name]:
            findings.append(f"[{target}] the solution does not build {name} in Dist")

    for name, project in sorted(workspace.projects.items()):
        for config in CONFIGURATIONS:
            architecture = project.tool_architectures.get(config, "unspecified")
            if architecture != "x64":
                findings.append(f"[{target}] {config}: {name} requires x64 host tools; "
                                f"PreferredToolArchitecture is {architecture}")


def instrumented_configurations(project: Project) -> set[str]:
    """The configurations in which `project` is built with AddressSanitizer: its build settings, or an ASan compiler
    option in any compile unit."""
    configurations = set(project.asan_settings)
    for config, units in project.units.items():
        for unit in units:
            if any(flag.lower() in ASAN_COMPILER_OPTIONS for flag in unit.flags):
                configurations.add(config)
    return configurations


def check_address_sanitizer(workspace: GeneratedWorkspace, findings: list[str]) -> None:
    """Rule 7: the windows-asan target instruments every project that compiles code in Release and in no other
    configuration; every other target instruments nothing."""
    target = workspace.target
    for name, project in sorted(workspace.projects.items()):
        instrumented = instrumented_configurations(project)
        if target.sanitize:
            if project.utility:
                continue
            if ASAN_CONFIGURATION not in instrumented:
                findings.append(f"[{target.name}] {ASAN_CONFIGURATION}: {name} is not built with AddressSanitizer "
                                f"while the rest of the workspace is; instrumented and uninstrumented C++ must never "
                                f"be linked together (MSVC's STL container annotations; "
                                f"Docs/Decisions/0024-m15-contract.md decision 12)")
            for config in sorted(instrumented - {ASAN_CONFIGURATION}):
                findings.append(f"[{target.name}] {config}: {name} is built with AddressSanitizer, which the "
                                f"hardening stage applies to {ASAN_CONFIGURATION} only (Debug uses /ZI and Dist LTO)")
        else:
            for config in sorted(instrumented):
                findings.append(f"[{target.name}] {config}: {name} is built with AddressSanitizer in a plain "
                                f"workspace; only premake5.lua's --sanitize=address workspace instruments code")


def check_banned_annotation_macros(workspace: GeneratedWorkspace, findings: list[str]) -> None:
    """Rule 8, premake half: no compile unit defines a macro that hides ASan's container checks."""
    target = workspace.target.name
    for name, project in sorted(workspace.projects.items()):
        for config, units in sorted(project.units.items()):
            for unit in units:
                defined = sorted({define_name(define) for define in unit.defines} & set(BANNED_ANNOTATION_MACROS))
                for macro in defined:
                    findings.append(f"[{target}] {config}: {unit_location(name, unit)} defines {macro}, which hides "
                                    f"AddressSanitizer's container checks (Docs/Decisions/0024-m15-contract.md "
                                    f"decision 12)")


def banned_macro_files(workspace_script: Path, projects: dict[str, Project], first_party: set[str]) -> list[Path]:
    """The files the source half of rule 8 reads: every source and header of the first-party projects and of the
    repository's first-party trees, and every premake script of the repository and of the checked workspace."""
    files: set[Path] = set()
    for name in first_party:
        project = projects.get(name)
        if project is not None:
            files.update(path for path in project.sources + project.headers if path.suffix.lower() in SOURCE_SUFFIXES)
    for root in FIRST_PARTY_SOURCE_ROOTS:
        directory = REPOSITORY_ROOT / root
        if directory.is_dir():
            files.update(path.resolve() for path in directory.rglob("*") if path.suffix.lower() in SOURCE_SUFFIXES)
    scripts = [REPOSITORY_ROOT / "premake5.lua", REPOSITORY_ROOT / "Dependencies.lua", workspace_script]
    scripts += REPOSITORY_ROOT.glob("*/premake5.lua")
    scripts += VENDOR_ROOT.glob("*/premake5.lua")
    scripts += (REPOSITORY_ROOT / "Scripts" / "Premake").glob("*.lua")
    files.update(path.resolve() for path in scripts)
    return sorted(path for path in files if path.is_file())


def check_banned_macro_sources(files: list[Path], findings: list[str]) -> None:
    """Rule 8, source half: no first-party source, header or premake script names a banned annotation macro."""
    for path in files:
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as error:
            findings.append(f"cannot read {paths.display_path(path)} for the banned-macro check: {error}")
            continue
        for number, line in enumerate(text.splitlines(), start=1):
            match = BANNED_MACRO_PATTERN.search(line)
            if match:
                findings.append(f"{paths.display_path(path)}:{number}: names {match.group(1)}, which hides "
                                f"AddressSanitizer's container checks (Docs/Decisions/0024-m15-contract.md "
                                f"decision 12)")


def check_workspace(workspace: GeneratedWorkspace, vendored: set[str], first_party: set[str]) -> list[str]:
    findings: list[str] = []
    check_abi_defines(workspace, vendored, findings)
    check_determinism_define(workspace, findings)
    check_jolt_instruction_set(workspace, findings)
    check_floating_point(workspace, first_party, findings)
    check_address_sanitizer(workspace, findings)
    check_banned_annotation_macros(workspace, findings)
    if workspace.dist_builds is not None:
        check_solution(workspace, findings)
    return findings


# --------------------------------------------------------------------------------------------------------------------
# The shared vendor cache (rule 9)
# --------------------------------------------------------------------------------------------------------------------


@dataclasses.dataclass
class VendorCacheContext:
    """What rule 9 needs: the cache, the toolchain identity of its keys and the source digests (shared by every
    target)."""

    cache: vendor_cache.VendorCache
    toolchain: dict[str, str]
    digester: vendor_cache.SourceDigester


def recorded_project(project: Project, directory: Path, recorded: dict[str, Any], config: str,
                     repository_root: Path) -> Project:
    """`project` (generated into `directory`) with its `config` compile units and AddressSanitizer setting replaced by
    those a cache entry recorded (vendor_cache.project_settings: the project-level ClCompile settings, every item's
    per-file settings, the EnableASAN property). A per-file unit keeps the name the generated project gives the file, so
    unchanged flags give unchanged findings. Raises KeyError, TypeError or AttributeError for a malformed record."""
    settings = recorded["settings"]
    labels = {vendor_cache.repository_path(directory, unit.file, repository_root): unit.file
              for unit in project.units.get(config, []) if unit.file is not None}
    project_values = {tag: settings["tools"].get("ClCompile", {}).get(tag) for tag in MSBUILD_COMPILE_TAGS}
    base = msbuild_settings(project_values, None)
    units = [msbuild_unit(base, None)]
    for item in settings["items"]:
        metadata = item["metadata"]
        if item["type"] != "ClCompile" or metadata.get("ExcludedFromBuild", "").lower() == "true":
            continue
        if set(MSBUILD_COMPILE_TAGS) & metadata.keys():
            file_values = {tag: metadata.get(tag) for tag in MSBUILD_COMPILE_TAGS}
            units.append(msbuild_unit(msbuild_settings(file_values, base), labels.get(item["path"], item["path"])))
    asan = set(project.asan_settings) - {config}
    if settings["properties"].get("EnableASAN", "").lower() == "true":
        asan.add(config)
    return dataclasses.replace(project, units={**project.units, config: units}, asan_settings=asan)


def check_vendor_cache(workspace: GeneratedWorkspace, directory: Path, vendored: set[str], first_party: set[str],
                       context: VendorCacheContext) -> tuple[list[str], int]:
    """Rule 9 for one Visual Studio target generated into `directory`: (findings, number of entries checked)."""
    if workspace.target.action != "vs2026":
        return [], 0
    target = workspace.target.name
    findings: list[str] = []
    checked = 0
    baseline = set(check_workspace(workspace, vendored, first_party))
    for name in sorted(vendored & workspace.projects.keys()):
        project_file = vendor_cache.read_project_file(directory / f"{name}.vcxproj")
        for config in CONFIGURATIONS:
            try:
                inputs = vendor_cache.project_inputs(project_file, config, MSBUILD_PLATFORM, context.toolchain,
                                                     context.digester)
            except vendor_cache.UnkeyedInputError:
                continue  # never cached: Build.py compiles it in the workspace, so no entry of it is ever linked
            entry = context.cache.entry_directory(name, config, vendor_cache.entry_key(inputs))
            if not entry.is_dir():
                continue
            checked += 1
            where = f"[{target}] {config}: vendor cache entry {entry.as_posix()}"
            manifest, problems = context.cache.read_manifest(entry)
            findings += [f"{where}: {problem}" for problem in problems]
            if manifest is None:
                continue
            difference = vendor_cache.first_difference(manifest["inputs"], inputs)
            if difference is not None:
                findings.append(f"{where} records other build settings than the workspace's {name} ({difference})")
            try:
                substituted = recorded_project(workspace.projects[name], directory, manifest["inputs"], config,
                                               context.digester.repository_root)
            except (KeyError, TypeError, AttributeError) as error:
                findings.append(f"{where}: its record is malformed ({error!r})")
                continue
            projects = {**workspace.projects, name: substituted}
            caused = set(check_workspace(dataclasses.replace(workspace, projects=projects), vendored, first_party))
            findings += [f"{finding} (the flags recorded by vendor cache entry {entry.as_posix()})"
                         for finding in sorted(caused - baseline)]
    return findings, checked


def vendor_cache_context(arguments: argparse.Namespace) -> tuple[VendorCacheContext | None, str]:
    """(the context of rule 9, or None with the reason it is left out)."""
    if arguments.no_vendor_cache:
        return None, "--no-vendor-cache given"
    try:
        cache = vendor_cache.VendorCache(arguments.vendor_cache_dir or vendor_cache.default_root())
    except vendor_cache.VendorCacheError as error:
        return None, str(error)
    if not cache.entries.is_dir():
        return None, f"no vendor cache entries in {cache.root.as_posix()}"
    try:
        visual_studio = toolchain.find_visual_studio()
        identity = vendor_cache.toolchain_identity(visual_studio.version, visual_studio.vc_tools_version,
                                                   toolchain.find_windows_sdk()[0],
                                                   vendor_cache.user_properties_digest(MSBUILD_PLATFORM))
    except (toolchain.ToolchainError, ToolNotFoundError, ImportError, OSError, vendor_cache.VendorCacheError) as error:
        return None, f"the keys need Visual Studio and the Windows SDK: {error}"
    return VendorCacheContext(cache, identity, vendor_cache.SourceDigester()), ""


# --------------------------------------------------------------------------------------------------------------------
# Entry point
# --------------------------------------------------------------------------------------------------------------------


def parse_arguments(argv: list[str]) -> argparse.Namespace:
    names = ", ".join(target.name for target in TARGETS)
    parser = argparse.ArgumentParser(
        description="Generate the workspace for every build target into a temporary directory and check vendor/"
        "consumer ABI defines, JPH_CROSS_PLATFORM_DETERMINISTIC, the Jolt instruction set, the precise floating-point "
        "model, the Dist solution configuration and the flags the shared vendor cache's entries a build would link "
        "recorded (Docs/Architecture.md section 2.2).",
        epilog="Exit codes: 0 no findings, 1 findings or generation failure, 2 usage error, 3 premake missing or not "
        "the pinned version, 5 premake timed out.",
    )
    parser.add_argument(
        "--workspace",
        type=paths.argument_path,
        default=REPOSITORY_ROOT,
        help="directory containing the premake5.lua to check (default: the repository root)",
    )
    parser.add_argument(
        "--targets",
        default=",".join(target.name for target in TARGETS),
        help=f"comma-separated targets (default: all of {names}); windows is always included",
    )
    parser.add_argument(
        "--premake",
        type=paths.argument_path,
        help="premake5 to use; it must be the pinned version (default: Vendor/premake/bin)",
    )
    parser.add_argument("--vendor-cache-dir", type=paths.argument_path,
                        help="rule 9: the shared vendor cache to check (default: <git common directory>/"
                             f"{vendor_cache.CACHE_DIRECTORY_NAME}, the one Scripts/Build.py links from)")
    parser.add_argument("--no-vendor-cache", action="store_true", help="leave out rule 9 (the vendor cache entries)")
    parser.add_argument("--keep", action="store_true", help="keep the generated projects and print their location")
    parser.add_argument("--json", action="store_true", help="print a machine-readable report on stdout")
    return parser.parse_args(argv)


def run(arguments: argparse.Namespace) -> dict[str, Any]:
    workspace_script = (arguments.workspace / "premake5.lua").resolve()
    if not workspace_script.is_file():
        raise UsageError(f"no premake5.lua in {arguments.workspace}")
    requested = [name.strip() for name in arguments.targets.split(",") if name.strip()]
    unknown = sorted(set(requested) - TARGET_BY_NAME.keys())
    if unknown:
        raise UsageError(f"unknown target(s) {', '.join(unknown)}; choose from {', '.join(TARGET_BY_NAME)}")
    # Vendored and first-party projects are classified from the Windows projects, so windows is always generated.
    targets = [target for target in TARGETS if target.name == "windows" or target.name in requested]
    premake_executable = premake.require_pinned(arguments.premake)

    temporary = Path(tempfile.mkdtemp(prefix="CheckBuildConfig-"))
    try:
        loaded: list[GeneratedWorkspace] = []
        for target in targets:
            output = temporary / target.name
            generate(premake_executable, workspace_script, target, output)
            loaded.append(LOADERS[target.action](output, target))

        vendored, first_party = classify(loaded[0].projects)
        findings: list[str] = []
        for workspace in loaded:
            findings += check_workspace(workspace, vendored, first_party)
        check_banned_macro_sources(banned_macro_files(workspace_script, loaded[0].projects, first_party), findings)
        context, skipped = vendor_cache_context(arguments)
        checked = 0
        if context is not None:
            try:
                for workspace in loaded:
                    cache_findings, count = check_vendor_cache(workspace, temporary / workspace.target.name, vendored,
                                                               first_party, context)
                    findings += cache_findings
                    checked += count
            except vendor_cache.VendorCacheError as error:
                skipped = f"the keys cannot be computed: {error}"
        return {
            "workspace": workspace_script.as_posix(),
            "targets": [target.name for target in targets],
            "vendorProjects": sorted(vendored),
            "firstPartyProjects": sorted(first_party),
            "vendorCache": {"root": context.cache.root.as_posix() if context is not None else None,
                            "entriesChecked": checked, "skipped": skipped},
            "findings": findings,
            "generatedProjects": temporary.as_posix() if arguments.keep else None,
        }
    finally:
        if not arguments.keep:
            shutil.rmtree(temporary, ignore_errors=True)


def main(argv: list[str] | None = None) -> int:
    arguments = parse_arguments(sys.argv[1:] if argv is None else argv)
    paths.enter_repository_root()
    try:
        report = run(arguments)
    except (
        UsageError,
        GenerationError,
        GenerationTimeout,
        premake.PremakeError,
        ToolNotFoundError,
        OSError,
        ElementTree.ParseError,
        ValueError,
        KeyError,
        IndexError,
        StopIteration,
    ) as error:
        if arguments.json:
            print(json.dumps({"success": False, "error": str(error)}, indent=2))
        print(f"CheckBuildConfig.py: error: {error}", file=sys.stderr)
        if not arguments.json:
            print(f"[FAILED] checkbuildconfig: {error}")
        if isinstance(error, (premake.PremakeError, ToolNotFoundError)):
            return EXIT_INIT_FAILED
        if isinstance(error, GenerationTimeout):
            return EXIT_TIMEOUT
        return EXIT_USAGE if isinstance(error, UsageError) else EXIT_FAILED

    report["success"] = not report["findings"]
    if arguments.json:
        print(json.dumps(report, indent=2))
    else:
        for finding in report["findings"]:
            print(f"CheckBuildConfig.py: error: {finding}", file=sys.stderr)
        status = "passed" if report["success"] else f"FAILED with {len(report['findings'])} finding(s)"
        cache = report["vendorCache"]
        entries = (f"{cache['entriesChecked']} vendor cache entries checked" if not cache["skipped"]
                   else f"vendor cache not checked: {cache['skipped']}")
        print(
            f"CheckBuildConfig: {status} ({', '.join(report['targets'])}; {len(report['vendorProjects'])} vendored, "
            f"{len(report['firstPartyProjects'])} first-party projects; {entries}; workspace {report['workspace']})"
        )
        if report["generatedProjects"]:
            print(f"Generated projects kept in {report['generatedProjects']}")
        if report["findings"]:
            # The summary line CI.py and PreCommit.py quote for a failing step.
            print(f"[FAILED] checkbuildconfig: {len(report['findings'])} finding(s), first: {report['findings'][0]}")
    return EXIT_SUCCESS if report["success"] else EXIT_FAILED


if __name__ == "__main__":
    sys.exit(main())
