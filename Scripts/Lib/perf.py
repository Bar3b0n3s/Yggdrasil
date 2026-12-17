"""The Release perf capture, bin/TestResults/Perf.json (Docs/Architecture.md §15.1 T6, §15.8; Roadmap M15;
Docs/Decisions/0024-m15-contract.md decision 16). Scripts/Perf.py captures it; CI.py's hardening stage runs that first.
Wall-clock numbers are noisy, so the capture never fails on a number: an over-budget metric makes the step a warning,
and only a capture that cannot run fails (ADR 0008 decision 15: no passing outcome may depend on how long anything
takes). No baseline is committed (the numbers churn per machine).

Perf.json (canonical JSON, two-space indent, keys sorted, LF):
  {"format": "PerfCapture", "version": 2, "commit": "<git HEAD>", "config": "Release",
   "host": {"system", "machine", "device", "deviceClass", "renderer"},
   "metrics": [MetricSummary as JSON, sorted by name],
   "gpuState": null without a GPU metric's sample, else {"referencePass": "Bloom",
               "fastMs": the reference's fast value (null when no sample had the row),
               "limitMs": GPU_SLOW_RATIO times it, "metrics": [GpuState as JSON, sorted by name]} (version 2, ADR 0073
               decision 1 item 3: the GPU's working state, below; GpuState's JSON keys are its docstring's),
   "scenes": [{"scene", "ticks",
               "frameMs": {...}, the play.step time per tick with render "Every" (MetricSummary as JSON; null when the
                         capture ran without a device),
               "simulationMs": {...}, the same with render "None",
               "gpuPassMs": {"<pass>": ms}, stats.get's GPU pass times at the end (empty without timings),
               "memory": {"privateStart", "privateEnd", "privatePeak", "residentPeak"} in bytes (Lib/process.py; null
                         when the query failed)},
              sorted by scene],
   "warnings": ["..."]}
The metrics are "playCopy/1000Entities" (ms: per cycle, the round trip of a lockstep play.start of a generated
1,000-entity scene less that of a generated empty scene, so the session's fixed setup cost, which dominates a play.start
in FeatureTest (about 0.7 s on the reference machine, with or without a renderer), cancels and the difference is the
serializer copy of the entities that §5.6 budgets; the median of 5 cycles is compared with the budget),
"replay/Determinism/tickMs" (ms per tick of the 600-tick replay in a --renderer none editor),
"navigation/150Agents/tickMs" (M30: ms per tick of a lockstep session in which 150 agents each find a path every 24
fixed steps, in a --renderer none editor; Perf.py's docstring), M51's "navigation/Bake1600m/seconds" (s: navigation.bake
of a generated 1.6 km field at 0.2 m cells, once), the look part's GPU costs, M43's
"staticScenery/20000Entities/cpuMs" (the CPU ms of a tick and of the game view's render of 20,000 static entities at
1920 x 1080, without the state hash or a GPU wait) and
"stateHash/20000Entities/ms" (the state hash of the same scene, a play.state round trip less an empty scene's; Perf.py's
docstring) and, per scene, "scene/<Name>/frameMs" and "scene/<Name>/simulationMs", the same summaries as the scene rows.

The GPU's working state (Docs/Decisions/0073-phase-10-setup-follow-ups.md decision 1 item 3 and its p10s-perf record): a
GPU metric's sample is a GPU time of one frame, and the GPU (a laptop's above all) runs a frame several times slower in
a power state it drops to while the capture waits on its calls. So every GPU sample carries its frame's GPU time of a
fixed-cost reference row, GPU_REFERENCE_PASS (Bloom: the bloom chain of the 1920 x 1080 scene colour, whose work does
not depend on the scene). The reference's fast value is the GPU_FAST_PERCENTILE-th percentile (nearest rank) of its
readings in the capture, so one unusual reading does not set it; this assumes that at least that share of the
capture's samples met the GPU's fastest state, which the look part's GPU-heavy scenes (the sea and the minimap) give,
and a capture without them judges its state within itself alone (Perf.py warns). A sample whose reference reads above
GPU_SLOW_RATIO times the fast value was taken in a slow state and is dropped. A metric is the working state's when at
least GPU_MIN_KEPT_FRACTION of its samples are kept, and is then the median of its kept samples; otherwise it is the
median of all its samples, flagged (GpuState.working false, its reason, and a warning). A cost metric's two sets (with
its effect and without it, fog/Fog/gpuCostMs) are judged jointly: each must be the working state's, and their kept
samples' reference medians must lie within GPU_SAME_STATE_TOLERANCE times the fast value of each other, so the
difference is of samples in one state.
"""

from __future__ import annotations

import dataclasses
import json
import math
import os
import statistics
from collections.abc import Iterable
from pathlib import Path
from typing import Any

PERF_FORMAT = "PerfCapture"
PERF_VERSION = 2
PERF_REPORT_NAME = "Perf.json"
# Tracked budgets, in the metric's unit (§5.6: "1,000 entities copy in under 30 ms (Release)"; ADR 0012 handed it to
# this capture; M32's fog "under 0.5 ms at 1920 x 1080", Docs/Decisions/0047-m32-fog-ssr.md Acceptance 5; M30's
# navigation case, about half of FeatureTest's 15.6 ms fixed step at 64 Hz, World Tree's brief 1's "fit comfortably in a
# 60 Hz fixed step", Docs/Decisions/0045-m30-navigation.md decision 13; M42's three planar reflections at
# 1920 x 1080, World Tree's brief 23's "about 2 ms or less", Docs/Decisions/0059-m42-planar-reflections.md decision 3;
# M43's 20,000 static entities in one view, Skerries' brief S16's "about 2 ms of CPU",
# Docs/Decisions/0061-m43-static-scenery.md decision 3; M45's sky at 1920 x 1080, still and with its sun turned every
# tick, Skerries' brief S03's time-lapse, Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; M46's forest of
# 2,000 trees and 4,000 rocks with levels of detail at 1920 x 1080, the Skerries brief S04's trees and rocks,
# Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K; M47's full-screen sea at 1920 x 1080, its
# underwater view and its 64 floating boats, Skerries' brief S01's cost check, Docs/Decisions/0065-m47-water.md decision
# 3; M50's activation tick of a 1,500-entity island beside a 6,000-entity world, a 60 Hz frame's 16 ms, Skerries' brief
# S06, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3K; M51's tiled bake of a 1.6 km field, half its
# call's 600 s timeout, Docs/Decisions/0070-m51-tiled-navigation.md decision 3K; M49's scatter of about 26,000
# instances on a 1 km island at 1920 x 1080, the Skerries brief S04's Landfall, its CPU and its GPU,
# Docs/Decisions/0068-m49-scatter.md decision 3K; M52's 256 x 256 minimap's texture view at 1920 x 1080, Skerries'
# brief S07's "its cost at 1080p measured", Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3M,
# whose CPU time has none; M56's cost of every effect on a mix of 64 voices, about 3 % of a 15.6 ms tick, the Skerries
# brief S09's cost of the effects, Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3L, whose baseline
# (64 voices, the always-on reverb processing their default sends at wet 0) has none; M57's 100 walking characters
# with grounded legs and a look-at, the Skerries brief S12, Docs/Decisions/0077-m57-ik-and-additive-layers.md
# decision 3L; M58's round minimap's UI at 1920 x 1080, S07's part 2, Docs/Decisions/0078-m58-ui-rotation-and-masks.md
# decision 3I; M54's terrain shadows of a 1 km island in four cascades at 1920 x 1080 under a low sun, and the cost of
# its eight layers over four, Skerries' brief S05, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3L; M62's
# crowd of 200 agents crossing through each other round a moving obstacle, about a fifth of FeatureTest's 15.6 ms
# fixed step, Skerries' brief S14's crabs and goats, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3I; M60's
# depth of field at 1920 x 1080 and the hitch of a 1920 x 1080 photo with TAA, Skerries' brief S08's capture,
# Docs/Decisions/0081-m60-photo-mode.md decision 3J; M59's 1,000 decals and four trails over a dune at 1920 x 1080,
# Skerries' brief S10, Docs/Decisions/0080-m59-decals-and-trails.md decision 3K; M61's storm's rain over a harbour at
# 1920 x 1080, the cost of four emitters' 16,384 lit particles over unlit ones and a ParticleWorld's 4,096 particles
# stepped over a 1 km terrain and an Ocean, Skerries' brief S11's "its cost at 1080p",
# Docs/Decisions/0082-m61-weather.md decision 3J; M64's volumetric fog in that storm at Medium and at Low with a
# lighthouse's turning beam, Skerries' brief S11's part 2, and a 400 m island's terrain shadows under a low sun, the
# brief S05's ask, Docs/Decisions/0086-m64-volumetric-light.md decision 3J; M65's activation tick of a 400 m terrain
# island beside a 6,000-entity world, about half a 60 Hz frame, so the tick and its render stay within 16.7 ms against
# Skerries' brief S06's 74 ms placement tick, Docs/Decisions/0087-m65-island-streaming.md decision 3J; M67's island
# swap and unload windows' largest frame within S06's 33 ms frame goal, Docs/Decisions/0090-m67-island-frames-and-
# release.md decision 3I; M66's smooth volumetric fog in M64's storm at High, Skerries' quality, and at Ultra, the
# brief S22, Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3H; M73's switching tick of a town of 45
# buildings, 55 door passages and 25 errands, Ninth Bell's brief N04, Docs/Decisions/0097-m73-doors-that-change-
# paths.md decision 3I; M72's sound through walls in a town of 45 buildings, 40 occluded voices' frame pass and 25
# audibility queries a tick, Ninth Bell's brief N03 item 5, Docs/Decisions/0096-m72-sound-through-walls-and-group-
# pitch.md decision 3M; M71's entity fingerprints of a 25-citizen town's 275 entities and of the lens's 12 citizens a
# tick, well under a millisecond as Ninth Bell's brief N01 asks, and the size of the town's 35-minute exact recording
# (126,000 ticks), N01 item 6, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3J; M68's
# Landfall-like scatter at Updraft's map corner, 34.75 km out, M49's home budget, since the same work far out costs the
# same, Updraft's brief U09, Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3N; M69's 20-gear clock train
# beside FeatureTest's mechanisms, Ninth Bell's brief N02, Docs/Decisions/0093-m69-joints-ii.md decision 3K; M70's 90 m
# hoist cable's own work in a tick over a ledge in a gusting wind, Updraft's brief U01's "the cost of one 90 m cable
# measured", Docs/Decisions/0094-m70-ropes.md decision 3L). Exceeding one is a warning.
BUDGETS = {"playCopy/1000Entities": 30.0, "fog/Fog/gpuCostMs": 0.5, "navigation/150Agents/tickMs": 8.0,
           "reflections/Mirrors3/gpuMs": 2.0, "staticScenery/20000Entities/cpuMs": 2.0, "sky/Static/gpuMs": 0.3,
           "sky/Turning/gpuMs": 0.6, "lod/Forest/gpuMs": 3.0, "water/Ocean/gpuMs": 1.0, "water/Underwater/gpuMs": 0.3,
           "water/Buoyancy64/tickMs": 1.0, "subScenes/Activate1500/tickMs": 16.0, "navigation/Bake1600m/seconds": 300.0,
           "foliage/Landfall26k/cpuMs": 1.0, "foliage/Landfall26k/gpuMs": 3.0, "cameraTarget/Minimap256/gpuMs": 0.5,
           "audio/Effects64/pullCostMs": 0.5, "animation/IkCharacters100/tickMs": 2.0, "ui/RoundMinimap/gpuMs": 0.1,
           "terrain/Shadows/gpuMs": 0.5, "terrain/Layers8/gpuCostMs": 0.3, "navigation/Crowd200/tickMs": 3.0,
           "photo/DepthOfField1080p/gpuMs": 1.5, "photo/Capture1080p/ms": 150.0,
           "decals/Decals1000Trails4/gpuCostMs": 1.5,
           "weather/Storm/gpuMs": 1.0, "particles/Lit/gpuCostMs": 0.3, "particles/World4096/stepMs": 1.0,
           "volumetric/StormMedium/gpuCostMs": 1.5, "volumetric/StormLow/gpuCostMs": 0.6,
           "terrain/Shadows400m/gpuMs": 0.5, "subScenes/ActivateTerrain/tickMs": 8.0,
           "subScenes/SwapFrames/cpuMs": 33.0, "subScenes/UnloadFrames/cpuMs": 33.0,
           "volumetric/StormHigh/gpuCostMs": 1.5, "volumetric/StormUltra/gpuCostMs": 1.5,
           "navigation/Town45/switchTickMs": 1.5,
           "audio/Occlusion40/updateMs": 0.5, "audio/Audibility25/tickMs": 0.25,
           "fingerprint/Town275/tickMs": 0.5, "fingerprint/Lens12/tickMs": 0.1, "replay/Town35MinExact/MiB": 8.0,
           "foliage/Landfall26kCorner/gpuMs": 3.0,
           "joints/Mechanisms/tickMs": 1.0,
           "ropes/Hoist90m/tickMs": 0.3}
# The GPU's working state (module docstring): the reference row, the percentile of its readings that is its fast value,
# the ratio above the fast value that marks a slow-state sample, the share of a metric's samples that must be kept for
# its median to be the working state's, and how close a cost's two sets' kept reference medians must lie (a share of
# the fast value).
GPU_REFERENCE_PASS = "Bloom"
GPU_FAST_PERCENTILE = 10
GPU_SLOW_RATIO = 1.5
GPU_MIN_KEPT_FRACTION = 0.5
GPU_SAME_STATE_TOLERANCE = 0.1

_CAPTURE_MEMBERS = {"format": str, "version": int, "commit": str, "config": str, "host": dict, "metrics": list,
                    "scenes": list, "warnings": list}  # and gpuState, null or an object (_check_gpu_state)
_GPU_STATE_MEMBERS = ("name", "samples", "kept", "keptFraction", "referenceMedianMs", "referenceRatio", "working",
                      "reason")
_HOST_MEMBERS = ("system", "machine", "device", "deviceClass", "renderer")
_METRIC_MEMBERS = ("name", "unit", "samples", "mean", "median", "p95", "max", "budget", "overBudget")
_SCENE_MEMBERS = ("scene", "ticks", "frameMs", "simulationMs", "gpuPassMs", "memory")
_MEMORY_MEMBERS = ("privateStart", "privateEnd", "privatePeak", "residentPeak")


@dataclasses.dataclass(frozen=True)
class MetricSummary:
    """One metric over its samples; JSON keys name, unit, samples, mean, median, p95, max, budget (null without one),
    overBudget (the median exceeds the budget)."""

    name: str
    unit: str
    samples: int
    mean: float
    median: float
    p95: float  # nearest-rank
    maximum: float
    budget: float | None
    over_budget: bool


def summarize(name: str, unit: str, values: list[float]) -> MetricSummary:
    """The summary of `values` (at least one), with BUDGETS' budget for `name` if any. Raises ValueError for no values
    or a non-finite one."""
    if not values:
        raise ValueError(f"metric {name} has no samples")
    if not all(math.isfinite(value) for value in values):
        raise ValueError(f"metric {name} has a non-finite sample")
    ordered = sorted(float(value) for value in values)
    median = float(statistics.median(ordered))
    budget = BUDGETS.get(name)
    return MetricSummary(
        name=name,
        unit=unit,
        samples=len(ordered),
        mean=math.fsum(ordered) / len(ordered),
        median=median,
        p95=ordered[max(math.ceil(0.95 * len(ordered)), 1) - 1],
        maximum=ordered[-1],
        budget=budget,
        over_budget=budget is not None and median > budget,
    )


def metric_to_json(metric: MetricSummary) -> dict[str, Any]:
    """The JSON object of the module docstring's metrics entries."""
    return {"name": metric.name, "unit": metric.unit, "samples": metric.samples, "mean": metric.mean,
            "median": metric.median, "p95": metric.p95, "max": metric.maximum, "budget": metric.budget,
            "overBudget": metric.over_budget}


@dataclasses.dataclass(frozen=True)
class GpuSample:
    """One GPU metric's sample: its value (ms) and its frame's GPU_REFERENCE_PASS GPU time (ms), None when the frame has
    no such row."""

    value: float
    reference: float | None


@dataclasses.dataclass(frozen=True)
class GpuState:
    """A GPU metric's samples judged against the reference's fast value; JSON keys name, samples, kept, keptFraction
    (kept / samples), referenceMedianMs (the reference's median over the samples the metric's median used, null without
    a reading), referenceRatio (that median over the fast value, null without either: near GPU_SLOW_RATIO, the samples
    sit at the limit's edge), working (the median is the working state's) and reason (why it is not, null when it
    is)."""

    name: str
    samples: int
    kept: int
    reference_median: float | None
    reference_ratio: float | None
    working: bool
    reason: str | None


def reference_fast_value(samples: Iterable[GpuSample]) -> float | None:
    """The reference's fast value: the GPU_FAST_PERCENTILE-th percentile (nearest rank) of its positive finite readings
    among `samples`, None without one. No frame runs the reference faster than the GPU's fastest state, and a low
    percentile rather than the lowest reading keeps one unusual reading from setting it (module docstring)."""
    readings = sorted(sample.reference for sample in samples
                      if sample.reference is not None and math.isfinite(sample.reference) and sample.reference > 0.0)
    if not readings:
        return None
    return readings[max(math.ceil(GPU_FAST_PERCENTILE / 100.0 * len(readings)), 1) - 1]


def in_working_state(sample: GpuSample, fast: float | None) -> bool:
    """Whether `sample` was taken in the GPU's working state: its reference reads at most GPU_SLOW_RATIO times `fast`. A
    sample without a reference reading, or a capture without a fast value, cannot show it."""
    return (fast is not None and sample.reference is not None and math.isfinite(sample.reference)
            and sample.reference <= GPU_SLOW_RATIO * fast)


def _reference_median(samples: Iterable[GpuSample]) -> float | None:
    references = [sample.reference for sample in samples if sample.reference is not None]
    return float(statistics.median(references)) if references else None


def judge_gpu_samples(name: str, samples: list[GpuSample], fast: float | None,
                      baseline: list[GpuSample] | None = None) -> tuple[list[GpuSample], list[GpuSample], GpuState]:
    """The samples a GPU metric's median uses, those of its `baseline` (a cost metric's samples without its effect;
    [] without one) and its GpuState (module docstring). The working state's metric uses only the kept samples of each
    set, a flagged one all of them."""
    sides = [samples] if baseline is None else [samples, baseline]
    kept = [[sample for sample in side if in_working_state(sample, fast)] for side in sides]
    reason: str | None = None
    if fast is None:
        reason = f"no sample's frame had a {GPU_REFERENCE_PASS} row"
    elif any(not side_kept or len(side_kept) < GPU_MIN_KEPT_FRACTION * len(side)
             for side, side_kept in zip(sides, kept)):
        counts = [f"{len(side_kept)} of {len(side)}" for side, side_kept in zip(sides, kept)]
        shown = counts[0] if baseline is None else f"{counts[0]} with its effect and {counts[1]} without it"
        reason = (f"{shown} samples in the working state ({GPU_REFERENCE_PASS} at most "
                  f"{GPU_SLOW_RATIO * fast:.4f} ms), under {GPU_MIN_KEPT_FRACTION * 100:g} % of "
                  f"{'its samples' if baseline is None else 'a set'}")
    elif baseline is not None:
        medians = [_reference_median(side_kept) or 0.0 for side_kept in kept]
        if abs(medians[0] - medians[1]) > GPU_SAME_STATE_TOLERANCE * fast:
            reason = (f"its sets with its effect and without it were in different states (their kept samples' "
                      f"{GPU_REFERENCE_PASS} medians {medians[0]:.4f} and {medians[1]:.4f} ms, more than "
                      f"{GPU_SAME_STATE_TOLERANCE:g} times the fast value apart)")
    working = reason is None
    used = kept if working else sides
    median = _reference_median(sample for side in used for sample in side)
    total = sum(len(side) for side in sides)
    kept_count = sum(len(side) for side in kept)
    state = GpuState(name=name, samples=total, kept=kept_count, reference_median=median,
                     reference_ratio=median / fast if median is not None and fast else None, working=working,
                     reason=reason)
    return used[0], used[1] if baseline is not None else [], state


def gpu_state_to_json(state: GpuState) -> dict[str, Any]:
    """The JSON object of the module docstring's gpuState metrics entries."""
    return {"name": state.name, "samples": state.samples, "kept": state.kept,
            "keptFraction": state.kept / state.samples if state.samples else 0.0,
            "referenceMedianMs": state.reference_median, "referenceRatio": state.reference_ratio,
            "working": state.working, "reason": state.reason}


def _check_metric(metric: Any, where: str) -> None:
    if not isinstance(metric, dict):
        raise ValueError(f"{where} is not an object")
    missing = [member for member in _METRIC_MEMBERS if member not in metric]
    if missing:
        raise ValueError(f"{where} lacks {', '.join(missing)}")
    if not isinstance(metric["name"], str) or not isinstance(metric["samples"], int) or metric["samples"] < 1:
        raise ValueError(f"{where} needs a name and at least one sample")


def _check_capture(capture: Any) -> None:
    """Raises ValueError naming the first member of the module docstring's document that `capture` lacks or has
    wrong."""
    if not isinstance(capture, dict):
        raise ValueError("the capture is not an object")
    for member, kind in _CAPTURE_MEMBERS.items():
        if member not in capture:
            raise ValueError(f"the capture lacks '{member}'")
        if not isinstance(capture[member], kind) or (kind is int and isinstance(capture[member], bool)):
            raise ValueError(f"'{member}' is not a {kind.__name__}")
    if capture["format"] != PERF_FORMAT:
        raise ValueError(f"format is '{capture['format']}', not '{PERF_FORMAT}'")
    if capture["version"] != PERF_VERSION:
        raise ValueError(f"version is {capture['version']}, not {PERF_VERSION}")
    missing = [member for member in _HOST_MEMBERS if not isinstance(capture["host"].get(member), str)]
    if missing:
        raise ValueError(f"host lacks {', '.join(missing)}")
    for index, metric in enumerate(capture["metrics"]):
        _check_metric(metric, f"metrics[{index}]")
    names = [metric["name"] for metric in capture["metrics"]]
    if names != sorted(names) or len(set(names)) != len(names):
        raise ValueError("metrics are not sorted by name or repeat one")
    for index, scene in enumerate(capture["scenes"]):
        where = f"scenes[{index}]"
        if not isinstance(scene, dict):
            raise ValueError(f"{where} is not an object")
        missing = [member for member in _SCENE_MEMBERS if member not in scene]
        if missing:
            raise ValueError(f"{where} lacks {', '.join(missing)}")
        for member in ("frameMs", "simulationMs"):
            if scene[member] is not None:
                _check_metric(scene[member], f"{where}.{member}")
        if not isinstance(scene["gpuPassMs"], dict):
            raise ValueError(f"{where}.gpuPassMs is not an object")
        if scene["memory"] is not None and (not isinstance(scene["memory"], dict)
                                            or any(member not in scene["memory"] for member in _MEMORY_MEMBERS)):
            raise ValueError(f"{where}.memory lacks {', '.join(_MEMORY_MEMBERS)}")
    scenes = [scene["scene"] for scene in capture["scenes"]]
    if scenes != sorted(scenes):
        raise ValueError("scenes are not sorted by scene")
    if not all(isinstance(warning, str) for warning in capture["warnings"]):
        raise ValueError("warnings are not all text")
    _check_gpu_state(capture)


def _check_gpu_state(capture: dict[str, Any]) -> None:
    """Raises ValueError for a capture whose gpuState (module docstring) is missing or malformed."""
    if "gpuState" not in capture:
        raise ValueError("the capture lacks 'gpuState'")
    state = capture["gpuState"]
    if state is None:
        return
    if not isinstance(state, dict) or not isinstance(state.get("referencePass"), str):
        raise ValueError("gpuState is neither null nor an object naming its referencePass")
    for member in ("fastMs", "limitMs"):
        value = state.get(member, False)
        if not (value is None or (isinstance(value, (int, float)) and not isinstance(value, bool))):
            raise ValueError(f"gpuState.{member} is neither null nor a number")
    if not isinstance(state.get("metrics"), list):
        raise ValueError("gpuState.metrics is not a list")
    for index, entry in enumerate(state["metrics"]):
        if not isinstance(entry, dict) or any(member not in entry for member in _GPU_STATE_MEMBERS):
            raise ValueError(f"gpuState.metrics[{index}] lacks {', '.join(_GPU_STATE_MEMBERS)}")
        if not isinstance(entry["name"], str):
            raise ValueError(f"gpuState.metrics[{index}]'s name is not text")
        counts = (entry["samples"], entry["kept"])
        if (any(not isinstance(count, int) or isinstance(count, bool) for count in counts)
                or not 0 <= entry["kept"] <= entry["samples"]):
            raise ValueError(f"gpuState.metrics[{index}]'s samples and kept are not counts, kept at most samples")
        for member in ("keptFraction", "referenceMedianMs", "referenceRatio"):
            value = entry[member]
            if not ((value is None and member != "keptFraction")
                    or (isinstance(value, (int, float)) and not isinstance(value, bool))):
                raise ValueError(f"gpuState.metrics[{index}].{member} is not a number (or null where it may be)")
        if not isinstance(entry["working"], bool) or not (entry["reason"] is None or isinstance(entry["reason"], str)):
            raise ValueError(f"gpuState.metrics[{index}]'s working is not a bool or its reason not null or text")
    names = [entry["name"] for entry in state["metrics"]]
    if names != sorted(names) or len(set(names)) != len(names):
        raise ValueError("gpuState.metrics are not sorted by name or repeat one")


def write_perf_report(path: Path, capture: dict[str, Any]) -> None:
    """Writes `capture` (the document of the module docstring) canonically and atomically, creating the directory.
    Raises ValueError when it lacks a member or has the wrong format or version."""
    _check_capture(capture)
    text = json.dumps(capture, indent=2, sort_keys=True, allow_nan=False) + "\n"
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(f"{path.name}.{os.getpid()}.tmp")
    temporary.write_bytes(text.encode("utf-8"))
    temporary.replace(path)


def read_perf_report(path: Path) -> dict[str, Any]:
    """Reads and checks a Perf.json. Raises ValueError naming the file and the problem."""
    try:
        capture = json.loads(path.read_text(encoding="utf-8"))
    except OSError as error:
        raise ValueError(f"{path}: cannot be read: {error}") from None
    except ValueError as error:
        raise ValueError(f"{path}: not JSON: {error}") from None
    try:
        _check_capture(capture)
    except ValueError as error:
        raise ValueError(f"{path}: {error}") from None
    return capture
