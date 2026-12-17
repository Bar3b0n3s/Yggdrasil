#!/usr/bin/env python3
"""Capture the Release performance numbers into bin/TestResults/Perf.json (Docs/Architecture.md §15.1 T6, §15.8; Roadmap
M15; Docs/Decisions/0024-m15-contract.md decision 16; the format is Lib/perf.py's).

On a temporary copy of Projects/FeatureTest, a headless editor of --config (--renderer vulkan, --audio-device none,
--automation) measures:
  - playCopy/1000Entities: a generated 1,000-entity scene and a generated empty one, one warm-up and 5 measured cycles
    of a lockstep play.start of each (the difference of the two round trips; §5.6's 30 ms budget);
  - per scene below Assets/Scenes/: in a lockstep session, the play.step time per tick of 8 calls of 30 ticks with
    render "Every" (frameMs) and with render "None" (simulationMs), stats.get's GPU pass times, and the editor
    process's memory (Lib/process.py);
then a --renderer none editor measures:
  - navigation/150Agents/tickMs (M30, Docs/Decisions/0045-m30-navigation.md decision 13; World Tree's brief 1, "150
    agents each asking for a path two or three times a second must fit comfortably in a 60 Hz fixed step"): the baked
    Assets/Scenes/Navigation.scene saved as a copy with 150 more of its chasers
    (Assets/Scripts/Navigation/NavChaser.luau) on walkable floor, each finding a path to its Warden with
    Navigation.FindPath every 24 fixed steps (2.67 times a second at FeatureTest's 64 Hz, staggered: about 6 paths a
    tick), half of them the Small agent type and half the Large; in a lockstep session, the play.step time per tick of
    8 calls of 30 ticks with render "None", after a warm-up. The metric is captured only when every one of the 150
    found a path that reaches the Warden;
  - navigation/Bake1600m/seconds (M51, Docs/Decisions/0070-m51-tiled-navigation.md decision 3K; Skerries' brief S14, a
    world past 1,700 m): navigation.bake of a generated scene (Assets/Perf/NavigationBake1600m.scene), a 1.6 km x 0.4 km
    floor of static boxes with 200 pillars on it, at 0.2 m cells for two agent types (256 tiles each), its wall-clock
    seconds once; budget 300 s, half the call's 600 s timeout (measured at 0.8 s for 512 tiles, W51.3);
  - navigation/Crowd200/tickMs (M62, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3I; Skerries' brief S14,
    dozens of crabs scattering and goats round a parked buggy): the baked Assets/Scenes/NavigationCrowd.scene saved as a
    copy without its crabs, herd, Watcher and Stray, with 200 Engine NavAgents of the Crab agent type and no script in
    two groups of 10 x 10 that walk through each other along X at 2 m/s while MoveY walks the Cartographer's cylinder
    NavObstacle across them along +Z; in a lockstep session, the play.step time per tick of 8 calls of 30 ticks with
    render "None", after a warm-up, all 200 moving through the crowd's avoidance, separation and surface moves; budget
    3.0 ms;
  - navigation/Town45/switchTickMs (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3I; Ninth Bell's
    brief N04, "the cost of switching a passage in a town of about 45 buildings, measured"): a generated town
    (Assets/Perf/NavigationTown45.scene), 45 walled 10 m buildings on a 9 x 5 grid in a 300 m core, each with a 2 m
    front doorway on its passage Door00 to Door44 (Key "House1" to "House45") and the first ten with a back doorway on
    Door45 to Door54 (Key "Inn"), baked with navigation.bake for one 0.3 m agent type at 0.2 m cells; 25 Engine
    NavAgents, one in each of the first 25 buildings, each with a NavAccess holding its own building's key ("Inn" too
    for the first ten) and FeatureTest's Errand behaviour (Assets/Scripts/NavigationPassages/Errand.luau: IsReachable,
    then FindPath under its NavAccess, planning again in OnNavPassageChanged) to the building 20 along; and a
    NavigationTownDoors behaviour (Assets/Perf/NavigationTownDoors.luau) toggling the next three of the 55 passages
    every 30 fixed steps. The town plays in real time while a profiler.capture of NAVIGATION_TOWN_PROFILE_FRAMES
    frames runs: over every switching tick, the PlaySession::FixedStep zones that hold a
    ScriptEngine::DispatchNavPassageChanges zone (the whole tick: the scripts' switch, the sync, the events, the
    errands' reachability and paths, the crowd), each one's duration; a one-tick play.step's round trip is many times
    the tick, so the profiler times it, as subScenes/Activate1500/tickMs's. The median of the other ticks' fixed steps
    is printed beside it. The metric is captured only when the capture holds at least NAVIGATION_TOWN_SWITCHES
    switching ticks and an errand planned again at one; budget 1.5 ms;
  - replay/Determinism/tickMs: Assets/Tests/Replays/Determinism.replay replayed 3 times;
  - fingerprint/Town275/tickMs and fingerprint/Lens12/tickMs (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-
    version.md decision 3J; Ninth Bell's brief N01 item 5): a generated town, Assets/Scenes/PerfFingerprintTown.scene,
    of 25 ten-entity citizens (a Kinematic root the town's script walks round a square, with an Animator and nine mesh
    parts carrying MaterialParameters), 250 Dynamic props asleep on a ground (five nudged every 2,250 ticks), 50 gears
    the script turns and 45 buildings of 20 static parts; in a lockstep session, after a warm-up in which the props
    come to rest, the time per tick of Scene.GetFingerprints of the 25 citizens' subtrees and the 250 props (Town275)
    or of 12 citizens' subtrees (Lens12), with the lens's filter (Body Pose; NavAgent, MaterialParameters, RenderLayer,
    Animator and AnimatorIk excluded), called every tick of 8 chunks of 30 ticks with render "None" and timed around
    the call itself by the town's script with Time.GetRealTime (wall clock: Perf's copy records no replay), its sum
    read with script.eval after each chunk; chunks without the call interleaved chunk by chunk in one session (the
    script's Mode, set by script.eval), so the play.step difference is printed beside each metric as a cross-check;
    budgets 0.5 ms and 0.1 ms;
  - replay/Town35MinExact/MiB (M71, decision 3J): input.record of that town (Mode None) with divergence "Exact" for
    126,000 ticks, 35 minutes at Ninth Bell's 60 Hz (2,099 checkpoints and the final tick, whatever the copy's rate),
    played in play.step calls of 6,000 ticks with render "None" and stopped into the copy as
    Assets/Perf/Town35MinExact.replay; the written file's size in MiB, with the recording's and its verification's wall
    time, the decoded divergence tables' bytes (about the cooked form's share) and the median entities set a checkpoint
    printed beside it; budget 8.0 MiB;
and (M32, Docs/Decisions/0047-m32-fog-ssr.md Acceptance 5 and 6; the "look" part) a --headless-game-view editor whose
game view renders at 1920 x 1080 measures, over LOOK_SAMPLES samples each (a GPU sample: below), the GPU time fog adds
to the passes it reaches in Assets/Scenes/Fog.scene, whose Fog sets every field (distance and height fog, the ambient
tint and the sun glow, the skybox unfogged; its Rendering's bloom turned on in the open scene, unsaved, for the
reference row; fog/Fog/gpuCostMs: each sample with the Fog less the median without it; budget 0.5 ms), and the SSR row
of a generated isometric floor of 35 tiles with 0, 8 and 35 of them glossy, and with 8 at half
resolution (ssr/Floor<n>of35/gpuMs, ssr/Floor8of35Half/gpuMs), whose stats also give the tiles the trace covered; and
(M42, Docs/Decisions/0059-m42-planar-reflections.md decision 3) the planar reflections of a generated room
(Assets/Perf/Mirrors.scene: three built-in Quad mirrors on its walls at the default half resolution, facing a
perspective camera across a floor of props lit by a shadowed sun and a shadowed point light; reflections/Mirrors3/gpuMs:
the sum of the PlanarReflection<k> rows, each a mirror's whole view; budget 2.0 ms, World Tree's brief 23's target),
captured only when the view drew all three; and (M45, Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3) the
sky of a generated cove (Assets/Perf/Sky.scene: a Sky naming a shadowed Sun and a Moon light, with a cloud layer that
does not drift, so a still sun never regenerates the sky's light, over a ground of props in a relightable 8 x 4 x 8
IrradianceVolume baked by lighting.bake at the part's start, its camera showing the horizon): sky/Static/gpuMs, the
SkyLuts, SkyIbl and Sky rows while the sun stands still (budget 0.3 ms), captured only when the view's sky light was not
regenerated; and sky/Turning/gpuMs, the same rows and ProbeRelight with the sun's azimuth turned a quarter of a degree
every tick at its fixed 40 degrees of elevation by the scene's script (Assets/Perf/SkySunTurner.luau; Skerries' brief
S03's time-lapse, budget 0.6 ms), so every sample is of the same daytime sky, a sample only from a frame that relit the
volume (its ProbeRelight row timed: every tick of a sample's run turns the sun, so every frame of it regenerates the
light and relights; the row means a relight only because the cove holds no ReflectionProbe, whose relit intensities a
view records in that row every frame), captured only when the view regenerated the sky's light and relit the volume;
and (M46,
Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K) the levels of detail of a generated forest
(Assets/Perf/Forest.scene: 2,000 of LodTree.gltf's trees, its authored levels and _WIND, and 4,000 rocks,
LodSphere.gltf's ball with its generated levels, both as MeshLods.jsonl imports them, over a 1 km plane under a gale
and a sun with cascades, seen across the forest by a perspective camera; lod/Forest/gpuMs: the sum of the DepthNormal
row, the Shadows pass's rows and the ForwardOpaque row; budget 3.0 ms, the Skerries brief S04's trees and rocks),
captured only when the view drew a coarser level; and (M47, Docs/Decisions/0065-m47-water.md decision 3) the water of a
generated sea (Assets/Perf/Water.scene: an Ocean with a four-wave swell over a built-in Plane 6 m down, a shadowed sun,
the Sky environment and SSR on): water/Ocean/gpuMs, the sum of the WaterRefraction and Water rows with the camera 6 m
up looking 50 degrees down, so the sea fills the view (budget 1.0 ms), captured only when the view drew the water, and
water/Underwater/gpuMs, the Underwater row with the camera 2.5 m under the surface (budget 0.3 ms), captured only when
the view recorded the Underwater pass; and (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision
3M) the minimap of a generated island (Assets/Perf/Minimap.scene, with the copy's RenderLayers {Default, Minimap}: 3,000
built-in cubes and spheres under a Static root on a ground, M49's Foliage of 2,000 cones without shadows that
foliage.edit fills on a flat terrain under the ground (decision 3M, joined at the landing), a Rectangle water, a Sky
naming a shadowed sun, 16 map icons under a RenderLayer "Minimap" root that the main camera's CameraLayers {Default}
leave out, and a top-down orthographic camera with a 256 x 256 Simple CameraTarget at UpdateInterval 4 and CameraLayers
{Default, Minimap}, which a Screen canvas's 256 x 256 UiRawImage shows): cameraTarget/Minimap256/gpuMs, the TextureView0
row's GPU time on the frames it renders (GPU samples of a lockstep session with the target's UpdateInterval set to 1 in
the open scene, unsaved, so that every frame renders it and a sample's frame has its row; budget 0.5 ms), and
cameraTarget/Minimap256/cpuMs, its CPU time there (stats.get's TextureView0 row in the distinct renders a
running session's stats.get reads, at most 2,000 reads, until 8 renders recorded the row; no budget), both captured only
when the game view rendered the minimap's texture view, skipped it between its renders and dropped none; then, with a
script that creates an entity, destroys the one before and toggles an icon every frame
(Assets/Perf/MinimapSpawner.luau), so every frame changes the scene's structure, it prints the ExtractRenderSnapshot
time a frame (every view's extractions summed) of a 64-frame profiler.capture of a running session with the icons'
RenderLayer and without it: the cost of re-resolving every static item's render layer after a structural change (ADR
0071's departure 1, informational, no metric); then (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3I)
without the spawner's script, the minimap made round in the open scene, unsaved: an Ellipse UiMask with its ring image
in its place, the raw image stretched under it, sixteen icons turned to face out on a circle crossing the ellipse's edge
and a compass rose that Assets/Perf/RoseTurner.luau turns a degree every tick: ui/RoundMinimap/gpuMs, the Ui row's GPU
time (the whole UI's, the masked pipelines' records included; budget 0.1 ms); then (M43,
Docs/Decisions/0061-m43-static-scenery.md decision 3 and its W43.3 record; the "staticScenery" part) another
--headless-game-view editor at 1920 x 1080, with the copy's Simulation.MaxEntities raised to 32,768, measures on a
generated Assets/Perf/StaticScenery.scene (10,000 pairs of a root and its built-in cube or sphere child, a 100 x 100
grid of 2 m under one Static root, so 20,000 static entities in 49 cells, which a perspective camera sees whole, under
a shadowed sun):
  - staticScenery/20000Entities/cpuMs (budget 2.0 ms, S16's 2 ms for 20,000 static entities in one view): the CPU of a
    tick and of the game view's render, without the state hash or a GPU wait. In a lockstep session, after a rendered
    warm-up, each of 8 play.step calls of 30 ticks with render "None" (no extraction, no render), less the median
    play.state round trip (the one state hash each call's result computes), per tick; plus the mean of the game view's
    CPU recording time (stats.get's cpuMilliseconds) after 8 calls of 30 ticks with render "Every", and the mean
    ExtractRenderSnapshot zone of a 30-frame profiler capture of the running session (every view's extraction);
  - stateHash/20000Entities/ms: in the same lockstep session, the round trip of play.state (which computes the state
    hash) less the median of the same round trip in a session of a generated empty scene (no budget);
captured only when the game view's static set held the 10,000 meshes, it drew no dynamic mesh and the last tick rebuilt
no static cell, with the tick's, the view's and the extraction's parts, the view's static cells, the visible ones and
its shadow and ForwardOpaque draws printed; and (M47; the "water" part, in the --renderer none editor)
water/Buoyancy64/tickMs: a new scene (Assets/Scenes/PerfWaterBuoyancy64.scene) of an Ocean with a three-wave swell and
64 Dynamic 400 kg boats, each with four box pontoons on child entities and a Buoyancy; in a lockstep session, the
play.step time per tick of 8 calls of 30 ticks with render "None", after a warm-up (budget 1.0 ms); and (M50,
Docs/Decisions/0069-m50-island-scenes-in-one-world.md decisions 3K and 3N; the "subScenes" part) a --headless-game-view
editor whose game view renders at 1920 x 1080 generates Assets/Perf/SubScenesIsland.scene (1,500 entities under one
Static root: 714 pairs of a root and its built-in mesh child, 50 static box colliders, 20 scripted entities whose
OnStart asks Scene.FindByName, and a light) and Assets/Perf/SubScenesWorld.scene (6,000 static built-in meshes under
one Static root, a camera, a shadowed sun, a turning mover, and a Manual anchor whose script loads its island every 32
ticks and unloads it 16 ticks after, ActivationDelayTicks SUB_SCENES_ACTIVATION_DELAY_TICKS, so the island's preparation
falls on the tick after the request and its activation on a tick of its own). In edit mode, with the world's tab active,
it profiles the Scene view's frames with the world context off and on (printed: the median FrameLoop::RunFrame zone and
the median, over those frames, of the summed ExtractRenderSnapshot zones inside each, every view's and the context
scenes'); then it plays the world in real time and takes a profiler.capture of SUB_SCENES_PROFILE_FRAMES frames:
  - subScenes/Activate1500/tickMs (budget 16.0 ms): over every tick whose PlaySession::FixedStep zone holds a
    SubScenes::Place zone, that fixed step plus the frame phase after it (the next PlaySession::FrameUpdate zone, whose
    render extraction refreshes the static set);
  - subScenes/Unload1500/tickMs (no budget): the same over the ticks that hold a SubScenes::Unload zone;
captured only when the capture holds at least SUB_SCENES_CYCLES of each. Printed beside them, each without the canonical
copies nested in it: the activation tick's parts, which add up to it (the SubScenes phase PlaySession::SubScenes, with
the placement SubScenes::Place and the preparation SubScenes::Prepare inside it; the start flush
PlaySession::StartFlush; physics PlaySession::Physics; the extraction ExtractRenderSnapshot; the canonical copies; the
rest of the tick); each M43 row's share of it (decision 3N): the canonical copy (Scene::CanonicalOrder), the name index
(ScriptEngine::RebuildSceneLookup), the physics record and recomposition (PhysicsSystem::ComposeUnits,
PhysicsSystem::Compose: M65's compositions by units and whole) and the static order check
(RenderStaticCache::CheckOrder); the preparation's own tick (the ticks that hold a SubScenes::Prepare zone) with the
preparation's share; and a tick that holds none of the three. In the same editor (M65,
Docs/Decisions/0087-m65-island-streaming.md decision 3J) it then imports the terrain part's 1,025-sample heightmap
(Perf/Terrain1025.raw, written into the project copy) as Assets/Perf/SubScenesTerrain400m.heightfield and generates
Assets/Perf/SubScenesTerrainIsland.scene, the Hollows' shape at its worst: a 400 m terrain 40 m high with its collider,
under a Static root a Foliage of two collider layers (capsule trunks and sphere rocks, about 2,000 instances), 30 static
non-convex mesh colliders, 10 scripted entities and built-in meshes, 150 entities (M64's 400 m island,
TERRAIN_SHADOWS_400M_*, with the colliders, scripted entities and meshes set over the ground at its centre by M64's
terrain_ground_height: the phase 12 cross-check's finding 30); and Assets/Perf/SubScenesTerrainWorld.scene, the
1,500-entity part's world with an anchor for that island (ActivationDelayTicks 30) whose script loads it every 64 ticks
and unloads it 48 ticks after. It plays that world in real time, the island's preparation on the editor's jobs, and
takes a profiler.capture of SUB_SCENES_TERRAIN_PROFILE_FRAMES frames:
  - subScenes/ActivateTerrain/tickMs (budget 8.0 ms): the activation ticks, as subScenes/Activate1500/tickMs's, with
    the same parts and rows printed;
  - subScenes/PrepareTerrain/ms (no budget): for each start of a preparation (a SubScenes::Prepare zone), the wall time
    to the end of the first PhysicsComposition::PrepareShapes zone after it (its last stage, on a worker): the delay a
    game's ActivationDelayTicks must cover, at the frame rate it ran;
captured only when the capture holds at least SUB_SCENES_TERRAIN_CYCLES of each.
Then (M67, Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3H and 3I) it generates the swap world:
Assets/Perf/SwapIsland.scene, a 1 km flat terrain with the foliage part's three scatter layers (25,875 instances,
foliage.edit's Fill), 320 static props (five built-in meshes, each with each of 64 materials of the island's own) and
60 walking IkRig instances; Assets/Perf/SwapSpire.scene, a 400 m terrain with two scatter layers of its own; and
Assets/Perf/SwapWorld.scene, a Sky's sun with cascades, a camera over the island, the minimap's 256 x 256 Simple
CameraTarget at every render (SWAP_MINIMAP_INTERVAL 1: its child renders with every activation and unload, decision 3H's
stacked case; the game's renders at 4) shown by a raw image, the Proxy (the island's scatter on a terrain of its own,
without colliders) and the anchor Landfall (its Proxy, ActivationDelayTicks 30, a cycler loading it every 120 ticks and
unloading it 80 ticks into the cycle); Assets/Perf/SwapCrossingWorld.scene adds the anchor Spire, placed at the start.
It plays each world in real time under a profiler.capture of SWAP_PROFILE_FRAMES frames (a capture whose rings dropped
zones is not measured, a warning) and prints, for its activations and its unloads, each window's largest frame (the
frame holding the SubScenes::Place or SubScenes::Unload zone and the next four, the game's minimap interval; a window
whose first frame holds no texture view render is dropped, a warning) with that frame's Stage:* zones and the Prepare
and Deform stages' parts, the view's apart from its texture view's child's, and the windows whose static record buffer
grew or whose key tables started afresh; and the swap world's two metrics:
  - subScenes/SwapFrames/cpuMs (budget 33.0 ms, S06's frame goal): its activation windows' largest frame
    (FrameLoop::RunFrame), the median over the windows;
  - subScenes/UnloadFrames/cpuMs (budget 33.0 ms): the same over its unload windows;
captured only when the capture holds at least SWAP_CYCLES windows of each. Both stand for the game's frame, so a frame's
duration leaves out the editor's script configuration check inside it (SWAP_EDITOR_ZONE, the editor's alone, every
0.5 s of wall time: the W67.3 review's finding 5), and each window column prints how many windows held one.
Then (M49, Docs/Decisions/0068-m49-scatter.md decision 3K and its W49.3 record; the "foliage" part) another
--headless-game-view editor at 1920 x 1080 generates Assets/Perf/Landfall26k.scene: a 1 km terrain whose Foliage
foliage.edit fills with 19,881 grass cones without shadows fading out before 140 m, 2,025 of LodTree.gltf's trees with
capsule trunks and 3,969 of LodSphere.gltf's rocks with mesh colliders (one instance in every cell of each layer's grid,
about S04's 20,000, 2,000 and 4,000), under a gale and a sun with cascades, seen across the island by the forest's
camera, and measures:
  - foliage/Landfall26k/cpuMs (budget 1.0 ms): the game view's CPU recording time (stats.get's cpuMilliseconds) after
    each of 8 calls of 30 rendered ticks of a lockstep session, after a rendered warm-up;
  - foliage/Landfall26k/gpuMs (budget 3.0 ms): the game view's DepthNormal row, the Shadows pass's rows and its
    ForwardOpaque row after the same calls (a GPU sample after each: below);
captured only when the game view drew part of the scatter's instances; and it prints, without a metric, the measures
decisions 3L and 3G and the plan's Risks leave to it: the play tick without a render while a character script walks a
CharacterController through the rocks and trees, the static records the scene and game views share (derived: one per
static item and foliage instance, the game view's staticItems and foliageInstances, at 224 bytes each; the gpu case
"Foliage: a new version of the instances draws the new instances" pins that a second view adds none), the process
heap's committed bytes (stats.get's processHeapCommittedBytes) before the scene opens and once both views have drawn
it, the two views' first Stage:Prepare zones of a profiler.capture that a second client starts before the scene opens,
against the zones' median, the medians of FOLIAGE_PLAY_STARTS warm pairs of lockstep play.start round trips of the scene
and an empty scene, after one discarded, and the seconds and polygons of one navigation.bake of the scene (cells of
0.5 m). Then (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3N) the same editor generates
Assets/Perf/Landfall26kCorner.scene, the same world with its camera, walker and island translated to Updraft's map
corner (FOLIAGE_CORNER, 24,576 m on X and Z, 34.75 km out), and measures, in FOLIAGE_CORNER_RUNS lockstep sessions of
each scene alternating run by run, each FOLIAGE_CORNER_RUN_CHUNKS calls of 30 rendered ticks after a rendered warm-up
(a GPU sample after each):
  - foliage/Landfall26kCorner/gpuMs (budget 3.0 ms, foliage/Landfall26k/gpuMs's: the same work far out costs the
    same): the corner runs' samples of foliage/Landfall26k/gpuMs's rows, captured only when the game view drew part of
    the corner's scatter, the home runs' median printed beside it;
then, in a session of the corner scene whose camera steps FOLIAGE_ORIGIN_MOVE_STEP m east a tick across its render
origin's reach (stats.get's renderOrigin), with layers for the static shadow cache to keep added unsaved before it
starts (origin_move_ops: the gale removed, FOLIAGE_ORIGIN_MOVE_LAMPS shadowed point lights and as many shadowed spot
lights ahead of the camera, and rain), it prints the GPU rows of FOLIAGE_ORIGIN_MOVE_PASSES of the frame whose origin
moved beside its neighbours', with each frame's reused point and spot maps and whether its precipitation face drew
(decision 3F's measure; no metric): the cache keys its maps on absolute data (as the W68.3 review's measure decided,
after the move's frame drew 0.54 ms more when they were keyed on the origin), so it warns when the move's frame or a
frame beside it redrew a cached layer. And (M56,
Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3L; the "audio" part, in the --renderer none editor,
whose engine mixes on the main thread without a device) a generated 48 kHz clip (Assets/Perf/Audio64.sfx) looped by 64
spatial voices, half in Sfx and half in Ambience, on an 8 x 8 grid around a listener, played in real time under a
profiler.capture of AUDIO_PROFILE_FRAMES frames, the durations of its AudioEngine::Pull zones (one per tick's pull):
  - audio/Voices64/pullMs (no budget): Assets/Perf/Audio64.scene, without an AudioSourceEffects, a zone or a group
    filter (the baseline; the reverb still processes the Sfx and Ambience sends at wet 0, decision 3D);
  - audio/Effects64/pullCostMs (budget 0.5 ms): the effects' cost, each pull of Assets/Perf/AudioEffects64.scene (the
    same voices each with an AudioSourceEffects (a low-pass, a high-pass and a send) and the listener inside a Cave
    zone, every group filtered with its send at 1 by a script.eval at the session's start) less the median of the
    baseline's pulls, fog/Fog/gpuCostMs's form (cost_samples): what the per-voice filters, the group filters and the
    Cave's wet add over the always-on reverb at wet 0, whose own cost is in audio/Voices64/pullMs, the baseline every
    game pays (the pull of 64 voices alone measured 0.548 ms, above a budget on the whole pull;
    Docs/Decisions/0076-m56-audio-effects-and-ambience.md, the W56.3 record).
M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3M) adds sound through walls at the town's
scale of Ninth Bell's brief N03 item 5, Assets/Perf/AudioOcclusion40.scene: 45 buildings on a 9 x 5 grid in a 300 m
core, each four static stone walls around two or three AudioRooms (120 in all) with a door and two windows as
AudioPortals (135), 40 looping spatial voices of the part's clip in 40 of them, and a listener the AudioTownWalker walks
along the town's street in the fixed step, the copy's Audio.Occlusion.Enabled on for the part (off again at its end):
  - audio/Occlusion40/updateMs (budget 0.5 ms): the AudioSystem::UpdateOcclusion zones of an AUDIO_PROFILE_FRAMES-frame
    profiler.capture of the town played in real time, one per frame (the listener side once, then every occluded
    voice's two-way cast);
  - audio/Audibility25/tickMs (budget 0.25 ms): the time per tick of the walker's 25 Audio.GetAudibility calls
    (Queries 25), timed around the calls by the walker with Time.GetRealTime (wall clock: Perf's copy records no
    replay), its sum read with script.eval after each of SCENE_CHUNKS chunks of SCENE_CHUNK_TICKS lockstep ticks with
    render "None", the metric's samples the chunks' means; chunks without the calls (Queries 0) interleaved chunk by
    chunk in one session, so the play.step difference is printed beside it as a cross-check.

Then (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3L, its W54.4 record and the Layers8 fix; the
"terrain" part) another --headless-game-view editor at 1920 x 1080 imports a generated 1,025 x 1,025 ridged RAW
heightmap (TERRAIN_RESOLUTION samples a side over 1 km, TERRAIN_HEIGHT_SCALE high, written beside the copy's Assets/)
and generates Assets/Perf/Terrain1025.scene: the terrain with eight layers over its two splat maps (terrain.edit paints
layers 1 to 7, which makes both), two of them Triplanar past a TriplanarSlope of 35 degrees, under a sun 15 degrees high
with four cascades out to 400 m, seen across the island from its southern edge, the bloom on for the reference row; and
in one lockstep session it measures, from GPU samples (below):
  - terrain/Shadows/gpuMs (budget 0.5 ms): the game view's TerrainShadows row of the eight-layer runs, the terrain's
    chunks drawn into the four cascades;
  - terrain/Layers8/gpuCostMs (budget 0.3 ms): the TerrainDepthNormal and TerrainForward rows with the eight layers,
    less the median of the same rows once the terrain keeps its first four layers, none Triplanar, and no SplatMap2
    (the four-layer path), fog/Fog/gpuCostMs's cost form; the two sets alternate run by run in the one session (the
    play scene's Terrain switched before each run), so both are taken in the same GPU state (the Layers8 fix: taken in
    two sessions in turn, the baseline's samples fell in a slower state, capture after capture);
captured only when the game view drew the terrain's chunks and its shadow chunks.

Then (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3J and its W60.3 record; the "photo" part) another
--headless-game-view editor at 1920 x 1080 opens the forest (Assets/Perf/Forest.scene, which the look part generates,
or generates it) and gives its camera a CameraLens, unsaved: depth of field focused at 40 m at f/2.8, Medium (32 taps);
in a lockstep session it measures:
  - photo/DepthOfField1080p/gpuMs (budget 1.5 ms): the game view's DepthOfField row, from GPU samples (below), with the
    bloom of the forest's default post-processing as the reference row;
  - photo/Capture1080p/ms (budget 150 ms): stats.get's photos.lastCaptureMilliseconds after each of PHOTO_CAPTURES
    photos of the view at 1920 x 1080 with TAA on (unsaved), one a tick through script.eval's Photos.Take and a
    play.step of one unrendered tick: the hitch a player's photo costs (its warm-up renders and read-back; the encode
    and write are a job's); a photo that fails makes it a warning.

Then (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3K; the "decals" part) another --headless-game-view
editor at 1920 x 1080 generates Assets/Perf/Decals1000.scene: a 200 m terrain with a dune raised across it, 20 cubes
on it, a DecalSet (on the Effects render layer) whose DecalPlacer fills it at the session's start with 1,000 tyre
prints in ten tracks in view, each on the terrain's surface, and four Trails (Effects too) whose TrailCircler moves
each round a circle, under a sun with the bloom on for the reference row; in one lockstep session it measures:
  - decals/Decals1000Trails4/gpuCostMs (budget 1.5 ms): the Decals, DepthNormal, TerrainDepthNormal, ForwardOpaque,
    TerrainForward and Particles rows with the decals and trails, less the median of the same rows without them,
    fog/Fog/gpuCostMs's cost form; the two sets alternate run by run in the one session (the camera's CameraLayers
    switched between Default and Effects and Default alone before each run), so both are taken in the same GPU state;
captured only when the game view drew all 1,000 decals and trail segments.

Then (M61, Docs/Decisions/0082-m61-weather.md decision 3J; the "weather" part) the --renderer none editor
imports the terrain part's generated heightmap again (Assets/Perf/World1025.heightfield) and measures:
  - particles/World4096/stepMs (budget 1.0 ms): Assets/Perf/ParticleWorld4096.scene, one emitter of 4,096 particles
    (Rate 2,048 a second, each living 2 s) thrown down from a flat box 90 m up over the whole 1 km island, its
    ParticleWorld bouncing them off the terrain and an Ocean 30 m up and carrying them in a Wind, so every particle's
    ground (the terrain's surface, and the water's below its crest) is sampled every step; in a lockstep session, after
    WEATHER_WORLD_WARM_UP_TICKS (the emitter at its 4,096), the play.step time per tick of 8 calls of 30 ticks with
    render "None", a Particles phase a tick (the rest of the tick of a scene of four entities is small); captured only
    when the emitter holds its 4,096 particles;
and another --headless-game-view editor at 1920 x 1080 measures, from GPU samples (below):
  - weather/Storm/gpuMs (budget 1.0 ms): Assets/Perf/Storm.scene, a generated harbour of 64 roofed houses on a sculpted
    terrain under rain at Rate 1 (65,536 drops, 4,096 splash slots) over the Weather's default 25 m box, its camera
    moved at 6.25 m/s by Assets/Perf/StormDolly.luau, a cell of the drops' grid (Area / 2) every two seconds: the game
    view's PrecipitationOcclusion and Precipitation rows, the occlusion face redrawn once a cell and kept in between
    (the amortized redraw); captured only when the game view drew the drops and the splashes;
  - particles/Lit/gpuCostMs (budget 0.3 ms): Assets/Perf/LitParticles.scene, four clouds of 4,096 Alpha particles
    each under a sun with cascades and four point lights, the Particles row with the four looks Lit less the median of
    the same row with them Unlit, fog/Fog/gpuCostMs's cost form; the two sets alternate run by run in the one session
    (the play scene's looks switched before each run), as terrain/Layers8/gpuCostMs's do; captured only when the game
    view drew the lit particles.

Then (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3J; the "volumetric" part, the last) another
--headless-game-view editor at 1920 x 1080 generates Assets/Perf/Lighthouse.scene: weather/Storm/gpuMs's harbour at
night (its sun a dim moon with four cascades, the rain at Rate 1, the camera's dolly), a tower whose shadowed spot
turns at 0.5 rad/s (Assets/Perf/LighthouseBeam.luau), eight point lamps in the street between the middle rows of
houses, and Mist's Fog of density
0.01 lit by a Medium VolumetricFog; and in one lockstep session it measures, from GPU samples (below):
  - volumetric/StormMedium/gpuCostMs (budget 1.5 ms): the VolumetricFog row and the fogged passes' rows (ForwardOpaque,
    TerrainForward, Skybox, Sky, Water, SSR, ForwardTransparent, Particles, Precipitation) with a Medium VolumetricFog,
    less the median of the same rows without it, fog/Fog/gpuCostMs's cost form;
  - volumetric/StormLow/gpuCostMs (budget 0.6 ms): the same with a Low VolumetricFog;
  - (M66, Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3H) volumetric/StormHigh/gpuCostMs (budget 1.5
    ms, High being Skerries' quality) and volumetric/StormUltra/gpuCostMs (budget 1.5 ms): the same at High and at
    Ultra;
the five sets alternating run by run in the one session (Mist's VolumetricFog set Medium, Low, High and Ultra and
removed in the play scene before each run), so all are taken in the same GPU state; each run renders LOOK_SAMPLE_TICKS
ticks after its switch, which recreates the volume and starts its history afresh, so the sample after them reads the
history as every live frame does (the steady temporal cost); captured only when the game view lit its volume and drew
the rain. The terrain part also generates Assets/Perf/Shadows400m.scene, the terrain part's heightmap over a 400 m
island 40 m high, its camera 2 m over the ground at the centre looking level among the ridges, a sun 10 degrees high
behind it with four cascades out to 200 m, and measures terrain/Shadows400m/gpuMs (budget 0.5 ms): the game view's
TerrainShadows row (Skerries' brief S05), printing the view's chunks, shadow chunks and shadow draws beside it; captured
only when the game view drew the island's chunks and shadow chunks.
The "joints" part (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3K), in the --renderer none editor, opens the
copy's Assets/Scenes/Mechanisms.scene (the sacristy lock, the funicular, the sluice, the sling, the bail, the cone
pendulum, the drawer and the mine cart), adds a clock train of JOINTS_CLOCK_GEARS gears on hinges to the world, each
coupled to the one before by a GearJoint of ratio -1 at VelocitySteps JOINTS_CLOCK_STEPS, the first driven at 20 rad/s
by its Velocity motor, and starts the funicular's drum and the cart; in a lockstep session, the play.step time per tick
of JOINTS_CHUNKS calls of SCENE_CHUNK_TICKS ticks (600 ticks) with render "None" after a warm-up is
joints/Mechanisms/tickMs (budget 1.0 ms).
The "ropes" part (M70, Docs/Decisions/0094-m70-ropes.md decision 3L), in the --renderer none editor, generates
Assets/Perf/RopesHoist90m.scene: a 2,250 kg body hovered by Assets/Scripts/Perf/PerfHover.luau 100 m up beside an
overhanging ledge 40 m up, a ROPES_LENGTH m Rope (SegmentLength ROPES_SEGMENT: 180 links) to a 300 kg load, a gusting
scene Wind across them, the hover drifting over the ledge so the cable lies across its edge and the load swings below
it; and Assets/Perf/RopesHoist90mJoint.scene, the same with the load on a DistanceJoint in the rope's place.
ropes/Hoist90m/tickMs (budget 0.3 ms) is the ropes' own work in a tick, read from the profiler as M73's switching-tick
metric is (Docs/Decisions/0097-m73-doors-that-change-paths.md): in ROPES_PAIRS real-time sessions of the rope's scene,
once ROPES_WARM_UP_TICKS ticks have run (the drift), profiler captures of ROPES_PROFILE_FRAMES frames until
ROPES_PROFILE_TICKS ticks are sampled, each tick's ROPES_ZONES summed inside its fixed step (PlaySession::FixedStep):
the session's rope phases and the world's rope step before and after Jolt's update (Jolt's own solve of the load path's
row, the rope constraint's rows inside its update, is not among them: small for one wrap). The metric is captured only
when the cable wraps the ledge on every tick its captures measure: PerfHover counts, in the rope's scene, the ticks and
those on which no contact of its rope wraps the ledge (rope_wrap_failure reads the counts, reset by a script.eval before
the captures and read after them); otherwise the part warns and captures nothing. As a cross-check, lockstep
sessions of both scenes alternate, ROPES_PAIRS of each, warmed up alike and then stepped SCENE_CHUNKS calls of
SCENE_CHUNK_TICKS ticks with render "None": each rope call's time per tick less the joint calls' median is printed
beside the metric with the joint scene's median.

A GPU sample (Docs/Decisions/0073-phase-10-setup-follow-ups.md decision 1 item 3 and its p10s-perf record) is the game
view's GPU rows after a play.step of a run of rendered ticks under sustained load, LOOK_SAMPLE_TICKS of them in the look
part (SCENE_CHUNK_TICKS in the foliage part's calls), whose frames follow each other without the throttled frames' wait,
so the GPU times stats.get reports (two frames behind the last) are of a frame inside the run; and it carries the same
frame's Bloom row as its reference (Lib/perf.py's GPU_REFERENCE_PASS: the bloom chain of the 1920 x 1080 scene colour,
the same work in every scene). After every part has run, the reference's fast value is the 10th percentile of its
readings in the capture (a capture without the look part judges it within itself alone, with a warning), and a sample
whose reference reads above GPU_SLOW_RATIO (1.5) times it was taken in a slow power state and is dropped: each GPU
metric is the median of its kept samples when at least half of them were kept, else of all its samples with a warning
that flags it and says why; the fog's cost is judged on its two sets jointly (Lib/perf.py). The capture prints, per GPU
metric, its median, the samples it kept and their reference's median as a ratio of the fast value, and Perf.json's
gpuState holds the same with each metric's kept fraction and reason.
The "animation" part (M57, Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3L), in the --renderer none
editor, generates Assets/Perf/AnimationIk100.scene: a 30-degree static slope and 100 instances of FeatureTest's
IkRig.gltf 1.5 m apart on it, each walking in place (its Walk clip), with both legs grounded and a look-at following
PerfLure, which circles 8 m up on a circle of radius 8 m, above them all; in a lockstep session, the play.step time
per tick of 8 calls of 30 ticks with render "None" after a warm-up is animation/IkCharacters100/tickMs (budget 2.0 ms);
the same scene without the AnimatorIks, Assets/Perf/Animation100.scene, gives animation/Characters100/tickMs (no
budget), and the capture prints the difference with the median of the solving pass's profiler zone
(AnimatorIkPass::Run) over a profiler capture of the IK scene's running session (a capture that fails is a warning of
its own).
--only selects some of the parts (playCopy, scenes, navigation, replay, look, staticScenery, water, subScenes, foliage,
audio, animation, terrain, photo, decals, weather, volumetric), a development aid for one measurement.

The numbers are warning-only: an over-budget metric, a scene whose calls failed, or a capture without a Vulkan device
(--gpu-optional: no frame or GPU times) makes the step a warning. Only a capture that cannot run fails it: a missing
editor build (exit 3), an editor that crashes or breaks the protocol, a capture that measured no scene at all, a missing
device without --gpu-optional, or Perf.json not written. No passing outcome depends on how long anything takes (ADR 0008
decision 15).

The capture holds the machine-wide GPU lock (Scripts/Lib/locks.py; Docs/Architecture.md §2.3, ADR 0028 decision 16),
shared by every checkout of the repository, for its whole run: it waits while another GPU run or a gate (CI.py) holds
it, unless it runs inside that run (Hardening.py's perf step), reporting the holder (pid, worktree, command), at most
--lock-timeout seconds (exit code 5); --no-wait fails at once instead (exit code 3).

It works from any directory (Docs/Architecture.md §2.3): a relative path given on its command line is resolved against
the caller's directory, then main() makes the repository root of its own checkout the working directory.
"""

from __future__ import annotations

import argparse
import array
import base64
import bisect
import dataclasses
import json
import math
import re
import shutil
import statistics
import sys
import tempfile
import time
from pathlib import Path
from typing import Any, Callable

from Lib import locks, paths, perf, process
from Lib.process import ToolNotFoundError, child_environment, run_captured
from Lib.report import EXIT_INIT_FAILED, Console, Status, Step, configure_stdio, emit_json, overall_exit_code

FEATURE_PROJECT = paths.REPOSITORY_ROOT / "Projects" / "FeatureTest"
PROJECT_CACHE_DIRECTORY = "Library"
DETERMINISM_REPLAY = "Assets/Tests/Replays/Determinism.replay"
NAVIGATION_SCENE = "Assets/Scenes/Navigation.scene"
NAVIGATION_PERF_SCENE = "Assets/Scenes/PerfNavigation150.scene"  # beside the scene it copies
NAVIGATION_CHASER = "Assets/Scripts/Navigation/NavChaser.luau"
NAVIGATION_AGENTS = 150
NAVIGATION_REPATH_TICKS = 24  # 2.67 paths a second at FeatureTest's 64 Hz
# The chasers' starts: 15 columns by 10 rows of Navigation.scene's floor, each within NavigationEndpointSearchDistance
# (2 m) of floor both agent types walk on: south of the lava channel and north of it, beside the pillar, short of the
# ramp and the platform (whose interior is more than 2 m from any floor).
NAVIGATION_COLUMNS = tuple(-8.4 + 1.2 * column for column in range(15))
NAVIGATION_ROWS = (-8.6, -8.0, -7.4, -2.6, -2.0, -1.0, 0.0, 1.0, 2.0, 3.0)
# Counts the perf chasers that never found a path reaching the Warden.
NAVIGATION_STUCK_CODE = """local stuck = 0
for index = 0, 149 do
    local chaser = Scene.FindByName(string.format("PerfChaser%03d", index))
    if chaser == nil or chaser:GetScript("NavChaser").Complete < 1 then
        stuck += 1
    end
end
return stuck"""
NAVIGATION_METRIC = "navigation/150Agents/tickMs"
# M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3K): the tiled bake of a generated 1.6 km x 0.4 km field.
NAVIGATION_BAKE_METRIC = "navigation/Bake1600m/seconds"
NAVIGATION_BAKE_SCENE = "Assets/Perf/NavigationBake1600m.scene"
NAVIGATION_BAKE_TIMEOUT_SECONDS = 600.0
# M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3I): 200 crowd agents crossing on a copy of FeatureTest's
# NavigationCrowd.scene, whose own agents are left out.
NAVIGATION_CROWD_METRIC = "navigation/Crowd200/tickMs"
NAVIGATION_CROWD_SCENE = "Assets/Scenes/NavigationCrowd.scene"
NAVIGATION_CROWD_PERF_SCENE = "Assets/Scenes/PerfNavigationCrowd200.scene"  # beside the scene it copies
NAVIGATION_CROWD_REMOVED = ("/Crabs", "/Herd", "/Watcher", "/Stray")
NAVIGATION_CROWD_GROUP = 10  # each group's agents a side
NAVIGATION_CROWD_SPACING = 0.7  # metres between two neighbours of a group, more than two Crab radii (0.4 m)
NAVIGATION_CROWD_GAP = 4.0  # metres between the two groups' fronts along X
NAVIGATION_CROWD_SPEED = 2.0  # metres per second, each group toward the other
NAVIGATION_CROWD_CARTOGRAPHER = [0.0, 0.05, -10.0]  # its start: MoveY walks it along +Z through the crossing
# M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3I): the switching tick of a generated town of 45
# buildings, 55 door passages and 25 errands (module docstring).
NAVIGATION_TOWN_METRIC = "navigation/Town45/switchTickMs"
NAVIGATION_TOWN_SCENE = "Assets/Perf/NavigationTown45.scene"
NAVIGATION_TOWN_ERRAND = "Assets/Scripts/NavigationPassages/Errand.luau"  # FeatureTest's
NAVIGATION_TOWN_COLUMNS = 9
NAVIGATION_TOWN_ROWS = 5
NAVIGATION_TOWN_PITCH = (30.0, 60.0)  # metres between two buildings' centres along X and along Z
NAVIGATION_TOWN_HALF_SIDE = 5.0  # a building's half side, metres
NAVIGATION_TOWN_BACK_DOORS = 10  # the first ten buildings have a back door
NAVIGATION_TOWN_AGENTS = 25
NAVIGATION_TOWN_ERRAND_OFFSET = 20  # an errand's building: its own index plus this, modulo the buildings
NAVIGATION_TOWN_SWITCH_TICKS = 30
NAVIGATION_TOWN_SWITCHED = 3  # passages a switch toggles
NAVIGATION_TOWN_DOOR_COUNT = NAVIGATION_TOWN_COLUMNS * NAVIGATION_TOWN_ROWS + NAVIGATION_TOWN_BACK_DOORS  # 55
NAVIGATION_TOWN_PROFILE_FRAMES = 600
NAVIGATION_TOWN_SWITCHES = 8  # the switching ticks a capture must hold
NAVIGATION_TOWN_MARKER_ZONE = "ScriptEngine::DispatchNavPassageChanges"
NAVIGATION_TOWN_DOORS = "Assets/Perf/NavigationTownDoors.luau"
NAVIGATION_TOWN_DOORS_SOURCE = """--!strict
-- Switches the perf town's door passages (Scripts/Perf.py's navigation/Town45/switchTickMs): every CycleTicks fixed
-- steps it toggles the Open of the next SWITCHED of the DOORS passages Door00 on, in turn, and counts its switches.
export type NavigationTownDoors = ScriptInstance & {
\tCycleTicks: number,
\tTicks: number,
\tSwitches: number,
\tNext: number,
\tDoors: { Entity },
}

local DOORS = @DOORS@
local SWITCHED = @SWITCHED@

local NavigationTownDoors = {}

NavigationTownDoors.Fields = {
\tCycleTicks = Field.Integer(30, { Min = 1, Max = 100000, Tooltip = "Fixed steps between two switches" }),
}

function NavigationTownDoors.OnCreate(self: NavigationTownDoors)
\tself.Ticks = 0
\tself.Switches = 0
\tself.Next = 0
\tself.Doors = {}
end

function NavigationTownDoors.OnStart(self: NavigationTownDoors)
\tfor index = 0, DOORS - 1 do
\t\tlocal door = Scene.FindByName(string.format("Door%02d", index))
\t\tassert(door ~= nil and door.NavPassage ~= nil, "the town holds its door passages")
\t\ttable.insert(self.Doors, door :: Entity)
\tend
end

function NavigationTownDoors.OnFixedUpdate(self: NavigationTownDoors, _dt: number)
\tself.Ticks += 1
\tif self.Ticks % self.CycleTicks ~= 0 then
\t\treturn
\tend
\tfor _ = 1, SWITCHED do
\t\tlocal passage = self.Doors[self.Next + 1].NavPassage :: NavPassage
\t\tpassage.Open = not passage.Open
\t\tself.Next = (self.Next + 1) % DOORS
\tend
\tself.Switches += 1
end

return Script.Define("NavigationTownDoors", NavigationTownDoors)
""".replace("@DOORS@", str(NAVIGATION_TOWN_DOOR_COUNT)).replace("@SWITCHED@", str(NAVIGATION_TOWN_SWITCHED))
NAVIGATION_TOWN_REPLANS_CODE = f"""local replans = 0
for index = 0, {NAVIGATION_TOWN_AGENTS - 1} do
    replans += Scene.FindByName(string.format("PerfCitizen%02d", index)):GetScript("Errand").Replans
end
return replans"""
CAPTURE_PARTS = ("playCopy", "scenes", "navigation", "replay", "look", "staticScenery", "water", "subScenes", "foliage",
                 "audio", "animation", "terrain", "photo", "decals", "weather", "volumetric", "joints", "ropes")
# M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3K; phase 14's ledger: the part joints, after the earlier landers'
# parts, before M70's): FeatureTest's Mechanisms scene with a clock train beside its machines, in a --renderer none
# editor's lockstep ticks.
JOINTS_METRIC = "joints/Mechanisms/tickMs"
JOINTS_SCENE = "Assets/Scenes/Mechanisms.scene"
JOINTS_CLOCK_GEARS = 20
JOINTS_CLOCK_STEPS = 30  # each clock coupling's VelocitySteps
JOINTS_CLOCK_SPEED = 20.0 * 180.0 / math.pi  # degrees per second: 20 rad/s
JOINTS_CHUNKS = 20  # play.step calls of SCENE_CHUNK_TICKS ticks: 600 ticks
# M70 (Docs/Decisions/0094-m70-ropes.md decision 3L; phase 14's ledger: the part ropes, after M69's joints): a 90 m
# cable from a hovering 2,250 kg body over a ledge to a 300 kg load in a gusting Wind, less the same scene with the load
# on a DistanceJoint in the rope's place, in a --renderer none editor's lockstep ticks, the two sessions alternating.
ROPES_METRIC = "ropes/Hoist90m/tickMs"
ROPES_SCENE = "Assets/Perf/RopesHoist90m.scene"
ROPES_JOINT_SCENE = "Assets/Perf/RopesHoist90mJoint.scene"
ROPES_HOVER = "Assets/Scripts/Perf/PerfHover.luau"
ROPES_LENGTH = 90.0  # metres: the rope's Length and the joint's MaxDistance
ROPES_SEGMENT = 0.5  # metres: the rope's SegmentLength, 180 links over its length
ROPES_HOIST_MASS = 2250.0  # kilograms
ROPES_LOAD_MASS = 300.0  # kilograms
ROPES_HOIST_START = [4.0, 100.0, 0.0]  # over the load, 2 m beyond the ledge's edge
ROPES_HOIST_AIM = -4.0  # metres along X: 6 m in over the ledge, so the cable lies across its edge
ROPES_PAIRS = 5  # alternating sessions of each scene
ROPES_WARM_UP_TICKS = 600  # the hover's drift over the ledge, at 2 m/s, and the swing it starts
# The zones of the ropes' work in a tick (summed inside its PlaySession::FixedStep zone): the session's rope phases
# (PhysicsSystemRopes.cpp) and the world's rope step before and after Jolt's update (PhysicsWorldRopes.cpp). A tick
# counts when its fixed step holds ROPES_STEP_ZONE.
ROPES_STEP_ZONE = "PhysicsWorld::StepRopes"
ROPES_ZONES = ("PhysicsSystem::SynchronizeRopes", "PhysicsSystem::ApplyRopeItem", "PhysicsWorld::PrepareRopes",
               ROPES_STEP_ZONE, "PhysicsSystem::BreakRopes", "PhysicsSystem::WriteRopeStates")
ROPES_PROFILE_FRAMES = 240  # each capture's frames
ROPES_PROFILE_TICKS = 240  # the ticks a real-time session samples
ROPES_PROFILE_CAPTURES = 4  # the most captures a session takes to sample them
ROPES_WARM_UP_SECONDS = 60.0  # the most a real-time session's warm-up may take
# Resets, then reads, PerfHover's tick and unwrapped-tick counts in the rope's session (rope_wrap_failure).
ROPES_WRAP_RESET_CODE = """local hover = Scene.FindByName("Hoist"):GetScript("PerfHover")
hover.Ticks = 0
hover.Unwrapped = 0
return 0"""
ROPES_WRAP_READ_CODE = """local hover = Scene.FindByName("Hoist"):GetScript("PerfHover")
return { hover.Ticks, hover.Unwrapped }"""
ROPES_HOVER_SOURCE = """--!strict
-- Perf.py's ropes part (M70): a deterministic PD hover of its body at the height it starts at, holding its own and
-- its load's weight (LoadMass), its horizontal target moving toward AimX at 2 m/s. With a rope on its entity (the
-- rope's scene; the joint's has none) it also counts its ticks and those on which no contact of the rope wraps the
-- ledge, which Perf checks over the ticks it measures.
export type PerfHover = ScriptInstance & {
	LoadMass: number,
	AimX: number,
	TargetHeight: number,
	TargetX: number,
	TargetZ: number,
	Ticks: number,
	Unwrapped: number,
}

local PerfHover = {}

PerfHover.Fields = {
	LoadMass = Field.Number(0, { Tooltip = "The load's mass the hover holds besides its own, in kilograms" }),
	AimX = Field.Number(0, { Tooltip = "Where along X the hover moves to, in metres" }),
}

-- FeatureTest.eproj's gravity, (0, -10, 0); the hover's gains per kilogram (2 rad/s, critically damped); its drift
-- speed.
local Gravity = 10
local Spring = 4
local Damper = 4
local Speed = 2

function PerfHover.OnCreate(self: PerfHover)
	local position = self.Entity.Transform.WorldPosition
	self.TargetHeight = position.y
	self.TargetX = position.x
	self.TargetZ = position.z
	self.Ticks = 0
	self.Unwrapped = 0
end

function PerfHover.OnFixedUpdate(self: PerfHover, dt: number)
	local body = self.Entity.RigidBody
	if body == nil then
		return
	end
	local step = Speed * dt
	self.TargetX += math.clamp(self.AimX - self.TargetX, -step, step)
	local mass = body.Mass
	local position = self.Entity.Transform.WorldPosition
	local velocity = body:GetLinearVelocity()
	local stiffness = Spring * mass
	local damping = Damper * mass
	body:AddForce(vector.create(stiffness * (self.TargetX - position.x) - damping * velocity.x,
		(mass + self.LoadMass) * Gravity + stiffness * (self.TargetHeight - position.y) - damping * velocity.y,
		stiffness * (self.TargetZ - position.z) - damping * velocity.z))
	local rope = self.Entity.Rope
	if rope == nil then
		return
	end
	self.Ticks += 1
	for _, contact in rope:GetContacts() do
		if contact.Wrap and contact.Entity ~= nil and contact.Entity.Name == "Ledge" then
			return
		end
	end
	self.Unwrapped += 1
end

return Script.Define("PerfHover", PerfHover)
"""
# M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3L; phase 10's ledger: the part animation, after the
# parts before it): 100 walking IkRig instances on a slope, with and without their AnimatorIks, in a --renderer none
# editor's lockstep ticks.
ANIMATION_IK_METRIC = "animation/IkCharacters100/tickMs"
ANIMATION_PLAIN_METRIC = "animation/Characters100/tickMs"
ANIMATION_IK_SCENE = "Assets/Perf/AnimationIk100.scene"
ANIMATION_PLAIN_SCENE = "Assets/Perf/Animation100.scene"
ANIMATION_RIG = "Assets/Models/AnimationIk/IkRig.gltf"
ANIMATION_WALK = "Assets/Models/AnimationIk/IkRig.gltf#animation:1:Walk"
ANIMATION_LURE = "Assets/Scripts/Perf/PerfLure.luau"
ANIMATION_CHARACTERS = 100
ANIMATION_COLUMNS = 10
ANIMATION_SPACING = 1.5
ANIMATION_SLOPE_DEGREES = 30.0
# tan(30 degrees): the slope's height per metre along +X.
ANIMATION_SLOPE_RISE = 0.5773503
ANIMATION_PASS_ZONE = "AnimatorIkPass::Run"
ANIMATION_PROFILE_FRAMES = 60
ANIMATION_LURE_SOURCE = """--!strict
-- Perf.py's animation part (M57): circles the characters' look-at target 8 m up on a circle of radius 8 m, above the
-- slope and every head on it, once every 4 s.
export type PerfLure = ScriptInstance & {
	Ticks: number,
}

local PerfLure = {}

function PerfLure.OnCreate(self: PerfLure)
	self.Ticks = 0
end

function PerfLure.OnFixedUpdate(self: PerfLure, dt: number)
	self.Ticks += 1
	local angle = self.Ticks * dt * math.pi / 2
	self.Entity.Transform.Translation = vector.create(8 * math.cos(angle), 8, 8 * math.sin(angle))
end

return Script.Define("PerfLure", PerfLure)
"""
# M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: the part water, after M43's staticScenery): 64
# boats of four pontoons each with a Buoyancy on a swell, in a --renderer none editor's lockstep ticks.
WATER_BUOYANCY_METRIC = "water/Buoyancy64/tickMs"
WATER_PERF_SCENE = "Assets/Scenes/PerfWaterBuoyancy64.scene"
WATER_BOATS = 64
# M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3J; phase 14's ledger: the part replay):
# the lens's cost in a generated town, in the replay part's --renderer none editor (module docstring).
FINGERPRINT_TOWN_METRIC = "fingerprint/Town275/tickMs"
FINGERPRINT_LENS_METRIC = "fingerprint/Lens12/tickMs"
FINGERPRINT_SCENE = "Assets/Scenes/PerfFingerprintTown.scene"
FINGERPRINT_SCRIPT = "Assets/Scripts/Perf/FingerprintLens.luau"
FINGERPRINT_CITIZENS = 25
FINGERPRINT_CITIZEN_PARTS = 9
FINGERPRINT_PROPS = 250
FINGERPRINT_GEARS = 50
FINGERPRINT_BUILDINGS = 45
FINGERPRINT_BUILDING_PARTS = 20
FINGERPRINT_LENS_CITIZENS = 12
# The fingerprint town's warm-up: long enough for the props, created touching the ground, to come to rest.
FINGERPRINT_WARM_UP_TICKS = 240
# A chunk's start (its mode set, the call's time and count cleared; formatted with the mode) and its end (the time
# and count read, one table; sent as it is).
FINGERPRINT_MODE_CODE = ('local lens = Scene.FindByName("Lens"):GetScript()\n'
                         'lens.CallSeconds = 0\nlens.Calls = 0\nlens.Mode = "{mode}"')
FINGERPRINT_READ_CODE = ('local lens = Scene.FindByName("Lens"):GetScript()\n'
                         'return { Seconds = lens.CallSeconds, Calls = lens.Calls }')
FINGERPRINT_CLIP = "Assets/Models/Animation/Skinned.gltf#animation:0:Wave"
# The modes the town's script reads (FINGERPRINT_SOURCE), in the order each round of chunks runs them.
FINGERPRINT_MODES = ("None", "Town275", "Lens12")
# M71 (decision 3J): the exact divergence record's size for a 35-minute loop of the fingerprint town (module docstring).
TOWN_RECORDING_METRIC = "replay/Town35MinExact/MiB"
TOWN_RECORDING_REPLAY = "Assets/Perf/Town35MinExact.replay"
TOWN_RECORDING_TICKS = 126000
TOWN_RECORDING_STEP_TICKS = 6000
# A play.step of 6,000 town ticks, and input.record's Stop, which verifies the 126,000 ticks once more.
TOWN_RECORDING_TIMEOUT_SECONDS = 3600.0
FINGERPRINT_SOURCE = """--!strict
-- Perf.py's fingerprint town (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3J): every
-- fixed step walks the citizens round a square, turns the gears, nudges five props every 2,250 ticks and, by Mode
-- (None, Town275, Lens12), fingerprints the town's 275 or the lens's 12 with the lens's filter, adding the call's
-- wall time (Time.GetRealTime, Perf's measurement only: this copy records no replay) to CallSeconds, counted in Calls.
local LENS: FingerprintOptions = {
\tSubtree = true,
\tBody = "Pose",
\tExclude = { "NavAgent", "MaterialParameters", "RenderLayer", "Animator", "AnimatorIk" },
}

local Lens = {}

local function find(name: string): Entity
\treturn Scene.FindByName(name) :: Entity
end

function Lens.OnStart(self: any)
\tself.Mode = "None"
\tself.CallSeconds = 0
\tself.Calls = 0
\tself.Tick = 0
\tself.Citizens = {}
\tself.Homes = {}
\tfor index = 0, CITIZENS - 1 do
\t\tlocal citizen = find(string.format("Citizen%02d", index))
\t\ttable.insert(self.Citizens, citizen)
\t\ttable.insert(self.Homes, (citizen.Transform :: Transform).Translation)
\tend
\tself.Props = {}
\tfor index = 0, PROPS - 1 do
\t\ttable.insert(self.Props, find(string.format("Prop%03d", index)))
\tend
\tself.Gears = {}
\tfor index = 0, GEARS - 1 do
\t\ttable.insert(self.Gears, find(string.format("Gear%02d", index)))
\tend
\tself.Town = table.clone(self.Citizens)
\tfor _, prop in self.Props do
\t\ttable.insert(self.Town, prop)
\tend
\tself.Lens = table.move(self.Citizens, 1, LENS_CITIZENS, 1, {})
end

-- The offset of a walk round a 2 m square in 240 ticks, linear on each side.
local function walk(tick: number): vector
\tlocal t = (tick % 240) / 60
\tif t < 1 then
\t\treturn vector.create(2 * t, 0, 0)
\telseif t < 2 then
\t\treturn vector.create(2, 0, 2 * (t - 1))
\telseif t < 3 then
\t\treturn vector.create(2 - 2 * (t - 2), 0, 2)
\tend
\treturn vector.create(0, 0, 2 - 2 * (t - 3))
end

function Lens.OnFixedUpdate(self: any)
\tself.Tick += 1
\tlocal offset = walk(self.Tick)
\tfor index, citizen in self.Citizens do
\t\t(citizen.Transform :: Transform).Translation = self.Homes[index] + offset
\tend
\tlocal turn = Quat.FromEuler(0, self.Tick % 360, 0)
\tfor _, gear in self.Gears do
\t\t(gear.Transform :: Transform).Rotation = turn
\tend
\tif self.Tick % 2250 == 0 then
\t\tfor index = 1, 5 do
\t\t\tlocal prop: Entity = self.Props[((self.Tick // 2250) * 5 + index) % #self.Props + 1]
\t\t\tlocal body = prop.RigidBody :: RigidBody
\t\t\tbody:SetLinearVelocity(vector.create(0.5, 0, 0))
\t\tend
\tend
\tlocal list = if self.Mode == "Town275" then self.Town elseif self.Mode == "Lens12" then self.Lens else nil
\tif list then
\t\tlocal started = Time.GetRealTime()
\t\tScene.GetFingerprints(list, LENS)
\t\tself.CallSeconds += Time.GetRealTime() - started
\t\tself.Calls += 1
\tend
end

return Script.Define("FingerprintLens", Lens)
"""
GENERATED_SCENE = "Assets/Perf/Entities1000.scene"
GENERATED_EMPTY_SCENE = "Assets/Perf/Empty.scene"
GENERATED_ENTITIES = 1000
BUILTIN_CUBE_MESH = "0000000000000101"  # the engine's built-in cube (Assets/BuiltinAssetCatalog)
PLAY_COPY_CYCLES = 5
SCENE_CHUNKS = 8
SCENE_CHUNK_TICKS = 30
WARM_UP_TICKS = 8
REPLAY_RUNS = 3
# M32: the look costs' game view, samples and scenes (module docstring).
LOOK_WIDTH = 1920
LOOK_HEIGHT = 1080
LOOK_WARM_UP_TICKS = 8
LOOK_SAMPLES = 32
# ADR 0073 decision 1 item 3 (p10s-perf): a GPU sample's run of rendered ticks (module docstring).
LOOK_SAMPLE_TICKS = 8
FOG_SCENE = "Assets/Scenes/Fog.scene"
FOG_ENTITY = "/Haze"
FOG_RENDERING = "/Rendering"  # its PostProcess, whose bloom the capture turns on for the reference row
# The passes fog reaches (Renderer/Fog.h): their GPU times summed.
FOG_PASSES = ("ForwardOpaque", "TerrainForward", "Skybox", "SSR", "ForwardTransparent", "Sprites")
SSR_SCENE = "Assets/Perf/SsrFloor.scene"
SSR_COLUMNS = 7
SSR_ROWS = 5
SSR_GLOSSY_COUNTS = (0, 8, 35)
# M42: the planar reflections' room (module docstring) and the rows its metric sums.
MIRROR_SCENE = "Assets/Perf/Mirrors.scene"
MIRROR_METRIC = "reflections/Mirrors3/gpuMs"
MIRROR_COUNT = 3
MIRROR_PASSES = ("PlanarReflection0", "PlanarReflection1", "PlanarReflection2", "PlanarReflection3")
# M43: the static scenery's scenes, metrics and grid (module docstring).
STATIC_SCENE = "Assets/Perf/StaticScenery.scene"
STATIC_EMPTY_SCENE = "Assets/Perf/StaticSceneryEmpty.scene"
STATIC_METRIC = "staticScenery/20000Entities/cpuMs"
STATE_HASH_METRIC = "stateHash/20000Entities/ms"
STATIC_COLUMNS = 100
STATIC_PAIRS = STATIC_COLUMNS * STATIC_COLUMNS
STATIC_SPACING = 2.0
STATIC_MAX_ENTITIES = 32768  # FeatureTest holds 8,192; the scene holds 20,003
STATE_HASH_SAMPLES = 8
PROFILE_FRAMES = 30
EXTRACTION_ZONE = "ExtractRenderSnapshot"
EDIT_BATCH_OPS = 1000  # edit.batch's bound on its ops
# M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decisions 3K and 3N; phase 9's ledger: the part
# subScenes, after M47's water): the world, the island and their scripts (module docstring), the two metrics, the zones
# that pick out the ticks and the four M43 rows' zones.
SUB_SCENES_WORLD = "Assets/Perf/SubScenesWorld.scene"
SUB_SCENES_ISLAND = "Assets/Perf/SubScenesIsland.scene"
SUB_SCENES_CYCLER = "Assets/Perf/SubScenesCycler.luau"
SUB_SCENES_ISLANDER = "Assets/Perf/SubScenesIslander.luau"
SUB_SCENES_MOVER = "Assets/Perf/SubScenesMover.luau"
SUB_SCENES_ACTIVATE_METRIC = "subScenes/Activate1500/tickMs"
SUB_SCENES_UNLOAD_METRIC = "subScenes/Unload1500/tickMs"
SUB_SCENES_WORLD_COLUMNS = 100
SUB_SCENES_WORLD_ROWS = 60  # 6,000 static meshes
SUB_SCENES_WORLD_SPACING = 3.0
SUB_SCENES_ISLAND_PAIRS = 714
SUB_SCENES_ISLAND_COLLIDERS = 50
SUB_SCENES_ISLAND_SCRIPTS = 20  # with the root, the pairs, the colliders and a light: 1,500 entities
# Below the cycler's 16-tick period, so the cycle stays 32 ticks, and above 1, so the preparation (at the first
# SubScenes phase after the request) and the activation fall on different ticks (the lead's W50.3 review, finding 1).
SUB_SCENES_ACTIVATION_DELAY_TICKS = 8
SUB_SCENES_CYCLES = 10
SUB_SCENES_PROFILE_FRAMES = 600
SUB_SCENES_CONTEXT_FRAMES = 60
SUB_SCENES_STEP_ZONE = "PlaySession::FixedStep"
SUB_SCENES_FRAME_ZONE = "PlaySession::FrameUpdate"
SUB_SCENES_PLACE_ZONE = "SubScenes::Place"
SUB_SCENES_UNLOAD_ZONE = "SubScenes::Unload"
SUB_SCENES_PREPARE_ZONE = "SubScenes::Prepare"
SUB_SCENES_PHASE_ZONE = "PlaySession::SubScenes"
SUB_SCENES_CANONICAL_ZONE = "Scene::CanonicalOrder"
SUB_SCENES_FRAME_LOOP_ZONE = "FrameLoop::RunFrame"
# The zones that make a tick the island's: a tick that holds none of them is an ordinary tick of the world.
SUB_SCENES_MARKER_ZONES = (SUB_SCENES_PREPARE_ZONE, SUB_SCENES_PLACE_ZONE, SUB_SCENES_UNLOAD_ZONE)
# Decision 3N's four rows, each a zone or two.
SUB_SCENES_ROWS = (("the canonical copy", (SUB_SCENES_CANONICAL_ZONE,)),
                   ("the name index", ("ScriptEngine::RebuildSceneLookup",)),
                   ("the physics record and recomposition",
                    ("PhysicsSystem::ComposeUnits", "PhysicsSystem::Compose")),
                   ("the static order check", ("RenderStaticCache::CheckOrder",)))
# The tick's parts, none inside another: with the canonical copies and the rest of the tick they add up to the tick.
SUB_SCENES_PARTS = (("the SubScenes phase", (SUB_SCENES_PHASE_ZONE,)),
                    ("the start flush", ("PlaySession::StartFlush",)), ("physics", ("PlaySession::Physics",)),
                    ("the extraction", (EXTRACTION_ZONE,)))
# The SubScenes phase's own parts: the activation tick holds no preparation, which falls on the tick after the request.
SUB_SCENES_PHASE_PARTS = (("the placement", (SUB_SCENES_PLACE_ZONE,)), ("the preparation", (SUB_SCENES_PREPARE_ZONE,)))
SUB_SCENES_CYCLER_SOURCE = """--!strict
-- On Scripts/Perf.py's sub-scene anchor: every 16 ticks it loads the anchor's island when it is away and unloads it
-- when it is there (ActivationDelayTicks 8), so the island comes and goes every 32 ticks.
local SubScenesCycler = {}

function SubScenesCycler.OnFixedUpdate(self: ScriptInstance, _dt: number)
\tif Time.GetTick() % 16 ~= 0 then
\t\treturn
\tend
\tlocal anchor = self.Entity.SubScene :: SubScene
\tif anchor.State == "Unloaded" then
\t\tanchor:Load()
\telseif anchor.State == "Loaded" then
\t\tanchor:Unload()
\tend
end

return Script.Define("SubScenesCycler", SubScenesCycler)
"""
SUB_SCENES_ISLANDER_SOURCE = """--!strict
-- On Scripts/Perf.py's island's scripted entities: each asks for the island's root by name when it starts, as a game's
-- island scripts look their entities up, so the activation tick rebuilds the scripts' name index.
export type SubScenesIslander = ScriptInstance & { Found: boolean }

local SubScenesIslander = {}

function SubScenesIslander.OnStart(self: SubScenesIslander)
\tself.Found = Scene.FindByName("IslandRoot") ~= nil
end

return Script.Define("SubScenesIslander", SubScenesIslander)
"""
SUB_SCENES_MOVER_SOURCE = """--!strict
-- Turns Scripts/Perf.py's sub-scene world's mover two degrees a tick.
local SubScenesMover = {}

function SubScenesMover.OnFixedUpdate(self: ScriptInstance, _dt: number)
\tself.Entity.Transform:Rotate(vector.create(0, 2, 0))
end

return Script.Define("SubScenesMover", SubScenesMover)
"""
# M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3J; phase 12's ledger: two metrics in the subScenes part):
# the terrain island and its world (module docstring), their cycler, the two metrics and the zone that ends a
# preparation. The island is M64's 400 m island (TERRAIN_SHADOWS_400M_EXTENT and _HEIGHT_SCALE over this file's
# terrain_heightmap()), its colliders, scripted entities and props set over the ground at its centre
# (terrain_ground_height): one generator for both parts, merged at the landing (the phase 12 cross-check's finding 30).
SUB_SCENES_TERRAIN_ISLAND = "Assets/Perf/SubScenesTerrainIsland.scene"
SUB_SCENES_TERRAIN_WORLD = "Assets/Perf/SubScenesTerrainWorld.scene"
SUB_SCENES_TERRAIN_HEIGHTFIELD = "Assets/Perf/SubScenesTerrain400m.heightfield"
SUB_SCENES_TERRAIN_CYCLER = "Assets/Perf/SubScenesTerrainCycler.luau"
SUB_SCENES_TERRAIN_ACTIVATE_METRIC = "subScenes/ActivateTerrain/tickMs"
SUB_SCENES_TERRAIN_PREPARE_METRIC = "subScenes/PrepareTerrain/ms"
SUB_SCENES_TERRAIN_FOLIAGE_SPACING = 12.5  # metres: about 1,000 instances a layer over the island
SUB_SCENES_TERRAIN_MESH_COLLIDERS = 30
SUB_SCENES_TERRAIN_SCRIPTS = 10
SUB_SCENES_TERRAIN_ENTITIES = 150  # the terrain, the Static root, the colliders, the scripted entities and props
SUB_SCENES_TERRAIN_ACTIVATION_DELAY_TICKS = 30  # Skerries' delay (S06)
SUB_SCENES_TERRAIN_CYCLES = 6
SUB_SCENES_TERRAIN_PROFILE_FRAMES = 600  # about nine 64-tick cycles at one tick a frame
SUB_SCENES_SHAPES_ZONE = "PhysicsComposition::PrepareShapes"
SUB_SCENES_TERRAIN_CYCLER_SOURCE = """--!strict
-- On Scripts/Perf.py's terrain island's anchor: every 64 ticks it loads the anchor's island when it is away, and 48
-- ticks after it unloads it when it is there (ActivationDelayTicks 30), so the island is placed at tick 30 of each
-- cycle.
local SubScenesTerrainCycler = {}

function SubScenesTerrainCycler.OnFixedUpdate(self: ScriptInstance, _dt: number)
\tlocal anchor = self.Entity.SubScene :: SubScene
\tlocal phase = Time.GetTick() % 64
\tif phase == 0 and anchor.State == "Unloaded" then
\t\tanchor:Load()
\telseif phase == 48 and anchor.State == "Loaded" then
\t\tanchor:Unload()
\tend
end

return Script.Define("SubScenesTerrainCycler", SubScenesTerrainCycler)
"""
# M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3H and 3I; the subScenes part): the swap world
# (module docstring): an island holding the foliage part's Landfall-like scatter, SWAP_RIGS walking rigs and
# SWAP_PROP_MATERIALS x SWAP_PROP_MESHES static props of their own (keys a key-table reset finds unused once the
# island goes), its proxy (the same scatter on another entity, the anchor's SubScene Proxy), and the minimap's
# 256 x 256 target at SWAP_MINIMAP_INTERVAL; and its crossing variant, whose second island, the Spire, holds a scatter
# of its own and stays placed. The parts each window's largest frame is read for, the view's apart from its texture
# view's child's (the zones inside SWAP_CHILD_ZONE), besides every Stage:* zone of that frame.
SWAP_HEIGHTFIELD = "Assets/Perf/Swap1000.heightfield"
SWAP_ISLAND = "Assets/Perf/SwapIsland.scene"
SWAP_SPIRE = "Assets/Perf/SwapSpire.scene"
SWAP_WORLD = "Assets/Perf/SwapWorld.scene"
SWAP_CROSSING_WORLD = "Assets/Perf/SwapCrossingWorld.scene"
SWAP_CYCLER = "Assets/Perf/SwapCycler.luau"
SWAP_TERRAIN = "/IslandRoot/Terrain"
SWAP_RIGS = 60
SWAP_PROP_MATERIALS = 64
SWAP_PROP_MESHES = (BUILTIN_CUBE_MESH, "engine://Meshes/Sphere", "engine://Meshes/Cone", "engine://Meshes/Cylinder",
                    "engine://Meshes/Capsule")
SWAP_SPIRE_EXTENT = 400.0  # metres: the Spire's side
SWAP_SPIRE_SPACING = 4.0  # metres: about 10,000 instances a layer over the Spire
SWAP_ACTIVATION_DELAY_TICKS = 30
SWAP_CYCLE_TICKS = 120
SWAP_UNLOAD_PHASE = 80
SWAP_CYCLES = 4
SWAP_PROFILE_FRAMES = 600  # profiler.capture's most
SWAP_WINDOW_FRAMES = 5  # the activation's or unload's frame and the next four: the game's minimap interval
# The minimap renders at every render (the game's renders at 4), so its child's render lands on every window's frames,
# the activation's and the unload's among them: decision 3H's stacked case, deterministic in real time (the W67.2
# review's finding 1).
SWAP_MINIMAP_INTERVAL = 1
SWAP_STAGE_PREFIX = "Stage:"
SWAP_CHILD_ZONE = "SceneRenderer::TextureView"
SWAP_GROW_ZONE = "GpuResourceCache::GrowStaticRecords"
SWAP_RESET_ZONE = "SceneRenderer::ResetStaticKeys"
SWAP_LONGEST_ZONES = 10  # the zones of the largest window's frame printed, longest first
# M67 (the W67.3 review's finding 5): the editor's script configuration check, which a frame's duration in a window
# leaves out: the editor's alone (the game's Dist frame has none), and its phase against the swaps is wall-time chance.
SWAP_EDITOR_ZONE = "EditorContext::RefreshScriptServices"
# M67 (decision 3I): the swap world's activation and unload windows' largest frame, the median over its windows.
SWAP_FRAMES_METRIC = "subScenes/SwapFrames/cpuMs"
UNLOAD_FRAMES_METRIC = "subScenes/UnloadFrames/cpuMs"
SWAP_ZONES = ("SceneRenderer::PrepareStaticSet", "SceneRenderer::ResetStaticKeys", "GpuResourceCache::GetFoliageCells",
              "GpuResourceCache::BuildFoliageCells", "GpuResourceCache::AcquireStaticRecords", SWAP_GROW_ZONE,
              "SceneRenderer::PrepareStaticCells", "SceneRenderer::ReleaseStaticCells", "SceneRenderer::PrepareDraws",
              "SceneRenderer::AcquireDeformedMeshes", "SceneRenderer::PrepareCasters", "SceneRenderer::PrepareTerrains",
              "SceneRenderer::PrepareDecals", "SceneRenderer::PrepareWeather", "SceneRenderer::PrepareVolumetricFog",
              "SceneRenderer::PrepareSky", SWAP_CHILD_ZONE, "SkinningPass::Record", "PlaySession::FixedStep",
              "ExtractRenderSnapshot")
SWAP_CYCLER_SOURCE = f"""--!strict
-- On Scripts/Perf.py's swap world's anchor: every {SWAP_CYCLE_TICKS} ticks it loads the anchor's island when it is
-- away, and {SWAP_UNLOAD_PHASE} ticks into the cycle it unloads it when it is there (ActivationDelayTicks
-- {SWAP_ACTIVATION_DELAY_TICKS}); the engine turns the anchor's Proxy off while the island is placed.
local SwapCycler = {{}}

function SwapCycler.OnFixedUpdate(self: ScriptInstance, _dt: number)
\tlocal anchor = self.Entity.SubScene :: SubScene
\tlocal phase = Time.GetTick() % {SWAP_CYCLE_TICKS}
\tif phase == 0 and anchor.State == "Unloaded" then
\t\tanchor:Load()
\telseif phase == {SWAP_UNLOAD_PHASE} and anchor.State == "Loaded" then
\t\tanchor:Unload()
\tend
end

return Script.Define("SwapCycler", SwapCycler)
"""
# M45: the sky's cove (module docstring), its sun's turner, its two metrics and the rows each sums.
SKY_SCENE = "Assets/Perf/Sky.scene"
SKY_TURNER = "Assets/Perf/SkySunTurner.luau"
SKY_TURNER_SOURCE = """--!strict
-- Turns the perf cove's Sun a quarter of a degree every tick about the world's up axis (Scripts/Perf.py's
-- sky/Turning/gpuMs): its azimuth turns at its fixed elevation, so every tick regenerates the light of one daytime sky.
local SkySunTurner = {}

function SkySunTurner.OnFixedUpdate(self: ScriptInstance, dt: number)
\tself.Entity.Transform:Rotate(vector.create(0, 0.25, 0), "World")
end

return Script.Define("SkySunTurner", SkySunTurner)
"""
SKY_STATIC_METRIC = "sky/Static/gpuMs"
SKY_TURNING_METRIC = "sky/Turning/gpuMs"
SKY_STATIC_PASSES = ("SkyLuts", "SkyIbl", "Sky")
SKY_TURNING_PASSES = ("SkyLuts", "SkyIbl", "ProbeRelight", "Sky")
# A turning sample's frame relit the volume: a view records the ProbeRelight row only when it relights, as long as the
# cove holds no ReflectionProbe (whose relit intensities it records there every frame; sky_cove_ops holds none).
SKY_TURNING_REQUIRED = ("ProbeRelight",)
SKY_PROBE_COUNTS = (8, 4, 8)
# M46: the forest (module docstring), its meshes as MeshLods.jsonl imports them, and the rows its metric sums: the
# DepthNormal row, the Shadows pass's rows (RenderPassDeclaration.h's ShadowRows) and the ForwardOpaque row.
FOREST_SCENE = "Assets/Perf/Forest.scene"
FOREST_METRIC = "lod/Forest/gpuMs"
FOREST_TREE_MESH = "Assets/Models/MeshLods/LodTree.gltf#mesh:0:Tree"
FOREST_ROCK_MESH = "Assets/Models/MeshLods/LodSphere.gltf#mesh:0:Sphere"
FOREST_TREE_COLUMNS = 50
FOREST_TREE_ROWS = 40
FOREST_ROCK_COLUMNS = 80
FOREST_ROCK_ROWS = 50
FOREST_EXTENT = 1000.0  # metres: the plane's side
FOREST_BATCH_OPS = 500
FOREST_PASSES = ("DepthNormal", "DirectionalShadows", "SpotShadows", "ForwardOpaque")
# M47: the look part's sea (module docstring), the rows its two metrics sum and its camera's two poses.
WATER_LOOK_SCENE = "Assets/Perf/Water.scene"
WATER_OCEAN_METRIC = "water/Ocean/gpuMs"
WATER_OCEAN_PASSES = ("WaterRefraction", "Water")
WATER_UNDERWATER_METRIC = "water/Underwater/gpuMs"
WATER_UNDERWATER_PASSES = ("Underwater",)
WATER_LOOK_CAMERA = "/Camera"
WATER_ABOVE_POSE = {"Translation": [0, 6, 0], "EulerAngles": [-50, 0, 0]}
WATER_UNDER_POSE = {"Translation": [0, -2.5, 0], "EulerAngles": [-10, 0, 0]}
# M49 (Docs/Decisions/0068-m49-scatter.md decision 3K; the "foliage" part).
FOLIAGE_SCENE = "Assets/Perf/Landfall26k.scene"
FOLIAGE_EMPTY_SCENE = "Assets/Perf/Landfall26kEmpty.scene"
FOLIAGE_HEIGHTFIELD = "Assets/Perf/Landfall26k.heightfield"
FOLIAGE_ENTITY = "/Landfall"
FOLIAGE_CPU_METRIC = "foliage/Landfall26k/cpuMs"
FOLIAGE_GPU_METRIC = "foliage/Landfall26k/gpuMs"
FOLIAGE_PASSES = ("DepthNormal", "DirectionalShadows", "SpotShadows", "ForwardOpaque")
FOLIAGE_EXTENT = 1000.0  # metres: the terrain's side
FOLIAGE_GRID = (141, 45, 63)  # each layer's cells a side, one instance each: 19,881 grass, 2,025 trees, 3,969 rocks
FOLIAGE_GRASS_CULL_DISTANCE = 140.0
FOLIAGE_NAVIGATION_CELL = 0.5  # metres: 2,000 cells a side, within the bake's 4,096
FOLIAGE_RECORD_BYTES = 224  # an InstanceRecord: each static item's and foliage instance's in the static record buffer
FOLIAGE_PREPARE_ZONE = "Stage:Prepare"
FOLIAGE_FIRST_RENDER_FRAMES = 30
FOLIAGE_SETTLE_FRAMES = 4
FOLIAGE_VIEW_WAIT_SECONDS = 120.0
FOLIAGE_VIEWS = ("scene", "game")
FOLIAGE_PLAY_STARTS = 5  # warm (Landfall26k, empty scene) pairs of lockstep play.start round trips, after one discarded
FOLIAGE_WALKER = "Assets/Perf/LandfallWalker.luau"
# M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3N; the "foliage" part): the corner set.
FOLIAGE_CORNER_SCENE = "Assets/Perf/Landfall26kCorner.scene"
FOLIAGE_CORNER_METRIC = "foliage/Landfall26kCorner/gpuMs"
FOLIAGE_CORNER = (24576.0, 0.0, 24576.0)  # metres: Updraft's map corner, a multiple of the render origin's 256 m grid
FOLIAGE_CORNER_RUNS = 4  # lockstep sessions of each scene, alternating, the corner's first
FOLIAGE_CORNER_RUN_CHUNKS = 2  # calls of SCENE_CHUNK_TICKS rendered ticks a session: 8 samples a set, as SCENE_CHUNKS
FOLIAGE_CAMERA = "/Camera"
FOLIAGE_ORIGIN_MOVE_START = 240.0  # metres east of the render origin, within its 256 m reach, where the steps start
FOLIAGE_ORIGIN_MOVE_STEP = 2.0  # metres east a rendered tick: the ninth leaves the reach and moves the origin
FOLIAGE_ORIGIN_MOVE_TICKS = 20  # rendered ticks of steps: the move's frame and its GPU sample, a few frames later
FOLIAGE_ORIGIN_MOVE_READS = 6  # stats.get reads after each tick (and one after each step, before it), each answered in
# a frame of its own: they see the GPU rows of the frames from two before the tick's to three after it
FOLIAGE_ORIGIN_MOVE_SHOWN = 2  # frames printed on each side of the move's
# The origin move's layers (the W68.3 review's finding 2): what the static shadow cache keeps, decision 3F's worst case,
# which the move's frame must reuse as its neighbours do, added unsaved to the corner scene for its session
# (origin_move_ops).
FOLIAGE_ORIGIN_MOVE_LAMPS = 16  # shadowed point lights and as many shadowed spot lights: MaxPointShadowLights and
# MaxSpotShadowLights
FOLIAGE_ORIGIN_MOVE_LAMP_COLUMNS = 4
FOLIAGE_ORIGIN_MOVE_LAMP_SPACING = 6.0  # metres between two rows of lamps ahead of the camera, the first 28 m ahead
FOLIAGE_ORIGIN_MOVE_RAIN_AREA = 30.0  # metres: the rain box's cells of 15 m (half its Area) hold the camera's x from
# 24,825 to 24,840 m in one, around the move at 24,834 m, so no frame shown moves the precipitation face
FOLIAGE_ORIGIN_MOVE_PASSES = ("DirectionalShadows", "SpotShadows", "PointShadows", "TerrainShadows",
                              "PrecipitationOcclusion", "DepthNormal", "ForwardOpaque")
FOLIAGE_WALKER_SOURCE = """--!strict
-- Walks Landfall26k's Walker across the island at 6 m/s, through its rocks and trees (Scripts/Perf.py's foliage part:
-- the play tick with a character's contacts among the foliage bodies).
local LandfallWalker = {}

function LandfallWalker.OnFixedUpdate(self: ScriptInstance, dt: number)
	local character = self.Entity.CharacterController
	if character ~= nil then
		character:Move(vector.create(0.5, 0, -6))
	end
end

return Script.Define("LandfallWalker", LandfallWalker)
"""
# M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3L; the "terrain" part): the generated island, its two
# metrics and the rows they read.
TERRAIN_SCENE = "Assets/Perf/Terrain1025.scene"
TERRAIN_HEIGHTFIELD = "Assets/Perf/Terrain1025.heightfield"
TERRAIN_HEIGHTMAP = "Perf/Terrain1025.raw"  # project-relative, outside Assets/: the import's source
TERRAIN_ENTITY = "/Island"
TERRAIN_RESOLUTION = 1025
TERRAIN_EXTENT = 1000.0  # metres: the terrain's side
TERRAIN_HEIGHT_SCALE = 120.0
TERRAIN_TRIPLANAR_SLOPE = 35.0
TERRAIN_SHADOWS_METRIC = "terrain/Shadows/gpuMs"
TERRAIN_SHADOWS_PASSES = ("TerrainShadows",)
TERRAIN_LAYERS_METRIC = "terrain/Layers8/gpuCostMs"
TERRAIN_LAYERS_PASSES = ("TerrainDepthNormal", "TerrainForward")
# The ridges of the heightmap: (amplitude, cycles across the island, direction in degrees, phase in radians).
TERRAIN_RIDGES = ((1.0, 3.0, 20.0, 0.4), (0.5, 7.0, 110.0, 1.3), (0.25, 15.0, 65.0, 2.1), (0.125, 31.0, 155.0, 0.7))
# M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3J; phase 11's ledger: the part photo, after terrain): the
# forest's camera lens, the row its GPU metric reads, and the photos its capture metric takes.
PHOTO_DEPTH_OF_FIELD_METRIC = "photo/DepthOfField1080p/gpuMs"
PHOTO_DEPTH_OF_FIELD_PASSES = ("DepthOfField",)
PHOTO_LENS = {"DepthOfField": True, "FocusDistance": 40, "FStop": 2.8, "Quality": "Medium"}
PHOTO_CAPTURE_METRIC = "photo/Capture1080p/ms"
PHOTO_CAPTURES = 8
# M61 (Docs/Decisions/0082-m61-weather.md decision 3J; phase 11's ledger: the part weather, the last): the storm over a
# generated harbour, the lit particles' clouds and the ParticleWorld over the terrain part's island (module docstring),
# their metrics, the rows they read and the scripts and entities they name.
WEATHER_STORM_SCENE = "Assets/Perf/Storm.scene"
WEATHER_STORM_HEIGHTFIELD = "Assets/Perf/StormGround.heightfield"
WEATHER_STORM_METRIC = "weather/Storm/gpuMs"
WEATHER_STORM_PASSES = ("PrecipitationOcclusion", "Precipitation")
WEATHER_STORM_HOUSES = 8  # a side: 64 houses
WEATHER_STORM_SPACING = 10.0  # metres between houses
WEATHER_DOLLY = "Assets/Perf/StormDolly.luau"
WEATHER_DOLLY_SPEED = 6.25  # m/s: the Weather's default Area (25 m) / 2 every two seconds
WEATHER_DOLLY_SOURCE = """--!strict
-- Moves Scripts/Perf.py's storm camera along +X at 6.25 m/s, a cell of its Weather's grid (Area / 2, 12.5 m) every two
-- seconds, so the precipitation's occlusion face redraws once a cell (weather/Storm/gpuMs, the amortized redraw).
local StormDolly = {}

function StormDolly.OnFixedUpdate(self: ScriptInstance, dt: number)
\tself.Entity.Transform.Translation += vector.create(6.25 * dt, 0, 0)
end

return Script.Define("StormDolly", StormDolly)
"""
WEATHER_LIT_SCENE = "Assets/Perf/LitParticles.scene"
WEATHER_LIT_METRIC = "particles/Lit/gpuCostMs"
WEATHER_LIT_PASSES = ("Particles",)
WEATHER_LIT_EMITTERS = ("/LitCloud1", "/LitCloud2", "/LitCloud3", "/LitCloud4")
WEATHER_LIT_PARTICLES = 4096  # an emitter's, MaxParticlesPerEmitter
WEATHER_WORLD_SCENE = "Assets/Perf/ParticleWorld4096.scene"
WEATHER_WORLD_HEIGHTFIELD = "Assets/Perf/World1025.heightfield"
WEATHER_WORLD_METRIC = "particles/World4096/stepMs"
WEATHER_WORLD_EMITTER = "/Spray"
WEATHER_WORLD_PARTICLES = 4096
WEATHER_WORLD_OCEAN_HEIGHT = 30.0  # metres: under the island's ridges, over its valleys
WEATHER_WORLD_WARM_UP_TICKS = 160  # 2.5 s: the emitter's 2 s lifetimes filled
WEATHER_WORLD_COUNT_CODE = 'return Scene.FindByName("Spray").ParticleEmitter:GetParticleCount()'
# M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3J; phase 12's ledger: the part volumetric, after weather,
# and terrain/Shadows400m/gpuMs in the terrain part): the lighthouse over M61's storm harbour at night, its two cost
# metrics, the rows they read and the scripts and entities they name; and the 400 m island under a low sun.
VOLUMETRIC_SCENE = "Assets/Perf/Lighthouse.scene"
VOLUMETRIC_HEIGHTFIELD = "Assets/Perf/LighthouseGround.heightfield"
VOLUMETRIC_MEDIUM_METRIC = "volumetric/StormMedium/gpuCostMs"
VOLUMETRIC_LOW_METRIC = "volumetric/StormLow/gpuCostMs"
# M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3H): the same cost at High (Skerries' quality) and at
# Ultra; the qualities of the part's sets in their order, None the baseline without the volume.
VOLUMETRIC_HIGH_METRIC = "volumetric/StormHigh/gpuCostMs"
VOLUMETRIC_ULTRA_METRIC = "volumetric/StormUltra/gpuCostMs"
VOLUMETRIC_QUALITIES = ("Medium", "Low", "High", "Ultra", None)
VOLUMETRIC_PASSES = ("VolumetricFog", "ForwardOpaque", "TerrainForward", "Skybox", "Sky", "Water", "SSR",
                     "ForwardTransparent", "Particles", "Precipitation")
VOLUMETRIC_ENTITY = "/Mist"
VOLUMETRIC_LAMPS = 8
VOLUMETRIC_BEAM_SCRIPT = "Assets/Perf/LighthouseBeam.luau"
VOLUMETRIC_BEAM_SOURCE = """--!strict
-- Turns Scripts/Perf.py's lighthouse beam about the vertical at 0.5 rad/s (volumetric/StormMedium/gpuCostMs): its
-- spot's cone and shadow sweep the harbour, so the volume's shadowed light moves every frame.
local LighthouseBeam = {}

function LighthouseBeam.OnFixedUpdate(self: ScriptInstance, dt: number)
\tlocal angles = self.Entity.Transform.EulerAngles
\tself.Entity.Transform.EulerAngles = vector.create(angles.x, angles.y + math.deg(0.5 * dt), angles.z)
end

return Script.Define("LighthouseBeam", LighthouseBeam)
"""
TERRAIN_SHADOWS_400M_SCENE = "Assets/Perf/Shadows400m.scene"
TERRAIN_SHADOWS_400M_HEIGHTFIELD = "Assets/Perf/Shadows400m.heightfield"
TERRAIN_SHADOWS_400M_METRIC = "terrain/Shadows400m/gpuMs"
TERRAIN_SHADOWS_400M_PASSES = ("TerrainShadows",)
TERRAIN_SHADOWS_400M_EXTENT = 400.0  # metres: the island's side
TERRAIN_SHADOWS_400M_HEIGHT_SCALE = 40.0
TERRAIN_SHADOWS_400M_EYE = 2.0  # metres over the ground at the island's centre
BAKE_TIMEOUT_SECONDS = 3600.0
# M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3K; phase 11's ledger: the part decals): the generated
# dune, its metric, the rows it reads and the render layers its two sets switch.
DECALS_SCENE = "Assets/Perf/Decals1000.scene"
DECALS_HEIGHTFIELD = "Assets/Perf/Decals1000.heightfield"
DECALS_MATERIAL = "Assets/Perf/DecalTrack.material"
DECALS_METRIC = "decals/Decals1000Trails4/gpuCostMs"
DECALS_PASSES = ("Decals", "DepthNormal", "TerrainDepthNormal", "ForwardOpaque", "TerrainForward", "Particles")
DECALS_LAYERS = ["Default", "Effects"]
DECALS_CAMERA = "/Camera"
DECALS_EXTENT = 200.0  # metres: the terrain's side
DECALS_HEIGHT_SCALE = 20.0
DECALS_COUNT = 1000
# The placer's layout (DECALS_PLACER_SOURCE, decals_placements): DECALS_ROWS tracks DECALS_ROW_STEP metres apart
# from DECALS_ROW_START along X, each DECALS_PER_ROW prints DECALS_SPACING metres apart from DECALS_TRACK_START
# toward -Z, every print inside the camera's view (decals_ops), so the view draws all DECALS_COUNT.
DECALS_ROWS = 10
DECALS_PER_ROW = 100
DECALS_SPACING = 0.9
DECALS_ROW_START = -18.0
DECALS_ROW_STEP = 4.0
DECALS_TRACK_START = 20.0
DECALS_CAMERA_POSITION = [0, 18, 42]
DECALS_CAMERA_PITCH = -16.0  # degrees: the view's centre meets the ground 20 m beyond the tracks' middle
DECALS_CAMERA_FOV = 55.0
DECALS_TRAILS = 4
DECALS_CUBES = 20
DECALS_PLACER = "Assets/Perf/DecalPlacer.luau"
DECALS_PLACER_SOURCE = f"""--!strict
-- Fills the perf dune's DecalSet at the session's start (Scripts/Perf.py's decals part): ROWS tracks of PER_ROW tyre
-- prints running away from the camera, each print on the Dune's surface under it.
export type DecalPlacer = ScriptInstance & {{}}

local ROWS = {DECALS_ROWS}
local PER_ROW = {DECALS_PER_ROW}
local SPACING = {DECALS_SPACING}
local ROW_START = {DECALS_ROW_START}
local ROW_STEP = {DECALS_ROW_STEP}
local TRACK_START = {DECALS_TRACK_START}

local DecalPlacer = {{}}

function DecalPlacer.OnStart(self: DecalPlacer)
\tlocal set = self.Entity.DecalSet
\tlocal dune = Scene.FindByName("Dune")
\tlocal terrain = if dune then dune.Terrain else nil
\tif set == nil or terrain == nil then
\t\treturn
\tend
\tfor row = 0, ROWS - 1 do
\t\tfor index = 0, PER_ROW - 1 do
\t\t\tlocal x = ROW_START + row * ROW_STEP + (index % 20 - 10) * 0.08
\t\t\tlocal z = TRACK_START - index * SPACING
\t\t\tlocal height = terrain:SampleHeight(vector.create(x, 0, z)) or 0
\t\t\tset:Place(vector.create(x, height, z), nil, vector.create(0.5, 3, 0.95))
\t\tend
\tend
end

return Script.Define("DecalPlacer", DecalPlacer)
"""
DECALS_CIRCLER = "Assets/Perf/TrailCircler.luau"
DECALS_CIRCLER_SOURCE = """--!strict
-- Moves a perf trail's entity round a circle of RADIUS metres about where it starts, at SPEED metres a second, in the
-- fixed step (Scripts/Perf.py's decals part).
export type TrailCircler = ScriptInstance & {
\tCentre: vector,
\tAngle: number,
}

local RADIUS = 6
local SPEED = 8

local TrailCircler = {}

function TrailCircler.OnStart(self: TrailCircler)
\tlocal transform = self.Entity.Transform
\tself.Centre = if transform then transform.Translation - vector.create(RADIUS, 0, 0) else vector.zero
\tself.Angle = 0
end

function TrailCircler.OnFixedUpdate(self: TrailCircler, dt: number)
\tself.Angle += SPEED / RADIUS * dt
\tlocal transform = self.Entity.Transform
\tif transform then
\t\ttransform.Translation = self.Centre + vector.create(math.cos(self.Angle) * RADIUS, 0, math.sin(self.Angle) * RADIUS)
\tend
end

return Script.Define("TrailCircler", TrailCircler)
"""
# M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3M; phase 9's ledger: the part look): the
# minimap's island (module docstring), its two metrics, the row they read, its spawner and the samples they take.
MINIMAP_SCENE = "Assets/Perf/Minimap.scene"
MINIMAP_GPU_METRIC = "cameraTarget/Minimap256/gpuMs"
MINIMAP_CPU_METRIC = "cameraTarget/Minimap256/cpuMs"
MINIMAP_ROW = "TextureView0"
MINIMAP_LAYERS = ["Default", "Minimap"]
MINIMAP_SIZE = 256
MINIMAP_INTERVAL = 4
MINIMAP_PROP_COLUMNS = 60
MINIMAP_PROP_ROWS = 50  # 3,000 static props
MINIMAP_PROP_SPACING = 2.0
MINIMAP_ICONS = 16
# M49's Foliage on the island (decision 3M, joined at the landing): one cone in each cell of a 50 x 40 grid of 2 m.
MINIMAP_FOLIAGE_ENTITY = "/Meadow"
MINIMAP_FOLIAGE_HEIGHTFIELD = "Assets/Perf/Minimap.heightfield"
MINIMAP_FOLIAGE_SIZE = (100.0, 80.0)  # metres: the terrain's X and Z
MINIMAP_FOLIAGE_SPACING = 2.0
MINIMAP_FOLIAGE_INSTANCES = 2000
MINIMAP_RENDERS = 8  # the minimap's renders the CPU metric samples
MINIMAP_POLLS = 2000  # the stats.get reads that look for them
MINIMAP_PROFILE_FRAMES = 64
MINIMAP_SPAWNER = "Assets/Perf/MinimapSpawner.luau"
MINIMAP_SPAWNER_SOURCE = """--!strict
-- Changes the perf minimap's structure every frame (Scripts/Perf.py's departure-1 measurement): creates an entity,
-- destroys the one it made the frame before and toggles the first map icon.
export type MinimapSpawner = ScriptInstance & {
\tLast: Entity?,
}

local MinimapSpawner = {}

function MinimapSpawner.OnUpdate(self: MinimapSpawner, dt: number)
\tif self.Last ~= nil then
\t\tself.Last:Destroy()
\tend
\tself.Last = Scene.CreateEntity("Spawned")
\tlocal icon = Scene.FindByName("Icon00")
\tif icon ~= nil then
\t\ticon:SetActive(not icon:IsActiveSelf())
\tend
end

return Script.Define("MinimapSpawner", MinimapSpawner)
"""
MINIMAP_ICONS_ROOT = "/Icons"
MINIMAP_CAMERA = "/MinimapCamera"
MINIMAP_SPAWNER_ENTITY = "/Spawner"
# M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3L; the "audio" part): its clip, its two scenes,
# the zone its metrics read and the script.eval that filters every group.
AUDIO_CLIP = "Assets/Perf/Audio64.sfx"
AUDIO_CLIP_VALUES = {"Seed": 0, "Volume": 0.2,
                     "Layers": [{"Wave": "Saw", "Duration": 4, "StartFrequency": 220, "EndFrequency": 220,
                                 "Envelope": {"Attack": 0, "Decay": 0, "Sustain": 1, "Release": 0}}]}
AUDIO_SCENE = "Assets/Perf/Audio64.scene"
AUDIO_EFFECTS_SCENE = "Assets/Perf/AudioEffects64.scene"
AUDIO_VOICES = 64  # an 8 x 8 grid
AUDIO_SPACING = 4.0  # metres between the grid's voices
AUDIO_PULL_ZONE = "AudioEngine::Pull"
AUDIO_PROFILE_FRAMES = 128
AUDIO_VOICES_METRIC = "audio/Voices64/pullMs"
AUDIO_EFFECTS_METRIC = "audio/Effects64/pullCostMs"
AUDIO_FILTER_CODE = """for _, group in { "Music", "Sfx", "Ui", "Ambience" } do
	Audio.SetGroupFilter(group :: AudioGroup, { LowPass = 6000, HighPass = 80 })
	Audio.SetGroupSend(group :: AudioGroup, 1)
end"""
# M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3M; the "audio" part): the town of
# sound through walls (module docstring), its layout, its walker, the zone and its two metrics.
AUDIO_TOWN_SCENE = "Assets/Perf/AudioOcclusion40.scene"
AUDIO_TOWN_COLUMNS = 9
AUDIO_TOWN_ROWS = 5
AUDIO_TOWN_SPACING = (33.0, 60.0)  # metres between the buildings' centres along X and Z: a 300 m core
AUDIO_TOWN_SIZE = (16.0, 6.0, 12.0)  # a building's outer width, height and depth
AUDIO_TOWN_WALL = 0.4  # its walls' thickness
AUDIO_TOWN_VOICES = 40
AUDIO_TOWN_QUERIES = 25
AUDIO_TOWN_WALKER = "Assets/Perf/AudioTownWalker.luau"
AUDIO_TOWN_WALKER_SOURCE = """--!strict
-- The perf town's listener (Scripts/Perf.py's audio/Occlusion40/updateMs and audio/Audibility25/tickMs): it walks
-- along the town's street at Speed in the fixed step, turning at Range, and, with Queries above 0, asks
-- Audio.GetAudibility of that many of the town's voices every tick, as a game's subtitles do, adding the calls' wall
-- time (Time.GetRealTime, Perf's measurement only: this copy records no replay) to CallSeconds, counted in Calls.
export type AudioTownWalker = ScriptInstance & {
	Speed: number,
	Range: number,
	Queries: number,
	Heading: number,
	Voices: {Entity},
	Heard: number,
	CallSeconds: number,
	Calls: number,
}

local AudioTownWalker = {}

AudioTownWalker.Fields = {
	Speed = Field.Number(1.5, { Min = 0, Max = 20 }),
	Range = Field.Number(140, { Min = 1, Max = 1000 }),
	Queries = Field.Integer(0, { Min = 0, Max = 64 }),
}

function AudioTownWalker.OnStart(self: AudioTownWalker)
	self.Heading = 1
	self.Heard = 0
	self.CallSeconds = 0
	self.Calls = 0
	self.Voices = Scene.FindAllWithComponent("AudioSource")
end

function AudioTownWalker.OnFixedUpdate(self: AudioTownWalker, dt: number)
	local transform = self.Entity.Transform
	local at = transform.Translation
	local x = at.x + self.Heading * self.Speed * dt
	if x >= self.Range then
		x = self.Range
		self.Heading = -1
	elseif x <= -self.Range then
		x = -self.Range
		self.Heading = 1
	end
	transform.Translation = vector.create(x, at.y, at.z)
	local heard = 0
	local queries = math.min(self.Queries, #self.Voices)
	if queries > 0 then
		local started = Time.GetRealTime()
		for index = 1, queries do
			heard += Audio.GetAudibility(self.Voices[index])
		end
		self.CallSeconds += Time.GetRealTime() - started
		self.Calls += 1
	end
	self.Heard = heard
end

return Script.Define("AudioTownWalker", AudioTownWalker)
"""
# A chunk's start (the walker's Queries set, the calls' time and count cleared; formatted with the queries) and its end
# (the time and count read, one table; sent as it is).
AUDIO_TOWN_QUERIES_CODE = ('local walker = Scene.FindByName("Listener"):GetScript()\n'
                           'walker.CallSeconds = 0\nwalker.Calls = 0\nwalker.Queries = {queries}')
AUDIO_TOWN_READ_CODE = ('local walker = Scene.FindByName("Listener"):GetScript()\n'
                        'return { Seconds = walker.CallSeconds, Calls = walker.Calls }')
AUDIO_OCCLUSION_ZONE = "AudioSystem::UpdateOcclusion"
AUDIO_OCCLUSION_METRIC = "audio/Occlusion40/updateMs"
AUDIO_AUDIBILITY_METRIC = "audio/Audibility25/tickMs"
# M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3I; phase 10's ledger: the part look): the round
# minimap over M52's minimap scene (module docstring), its metric, the row it reads, its icons and its rose's turner.
ROUND_MINIMAP_METRIC = "ui/RoundMinimap/gpuMs"
ROUND_MINIMAP_ROW = "Ui"
ROUND_MINIMAP_ICONS = 16
# The ring image of the masked element, drawn under the map (its own image, which its mask does not cut).
ROUND_MINIMAP_RING_COLOR = [0.15, 0.18, 0.22, 1]
ROUND_MINIMAP_ICON_RADIUS = 0.45  # a share of the minimap's side, from its centre: the icons cross the ellipse's edge
ROUND_MINIMAP_TURNER = "Assets/Perf/RoseTurner.luau"
ROUND_MINIMAP_TURNER_SOURCE = """--!strict
-- Turns the perf minimap's compass rose a degree every tick (Scripts/Perf.py's ui/RoundMinimap/gpuMs), as a game turns
-- its rose with its camera in the fixed step.
local RoseTurner = {}

function RoseTurner.OnFixedUpdate(self: ScriptInstance, dt: number)
	local rotation = self.Entity.UiRotation
	if rotation ~= nil then
		rotation.Angle = (rotation.Angle + 1) % 360
	end
end

return Script.Define("RoseTurner", RoseTurner)
"""
DEVICE_PROBE_TIMEOUT_SECONDS = 120.0
CALL_TIMEOUT_SECONDS = 120.0
STEP_TIMEOUT_SECONDS = 600.0
SHUTDOWN_TIMEOUT_SECONDS = 60.0
# The editor's device line (GraphicsDevice::Create):
# "Graphics device: '<name>' (<type>, Vulkan <version>, class <class>".
DEVICE_LINE = re.compile(r"Graphics device: '(?P<name>[^']*)' \([^,]*, Vulkan [^,]*, class (?P<class>[^,)]+)")


class CaptureError(Exception):
    """The capture cannot run: the editor crashed, broke the protocol or could not be started."""


@dataclasses.dataclass
class GpuMetricSamples:
    """A GPU metric's samples until the capture's end judges them (module docstring): `baseline`, a cost metric's
    samples without its effect, whose median each kept sample less is the metric (fog/Fog/gpuCostMs), and `detail`,
    printed after the metric's median."""

    name: str
    samples: list[perf.GpuSample]
    baseline: list[perf.GpuSample] | None = None
    detail: str = ""


def import_engine_client() -> Any:
    """Tools/Automation/engine_client.py, the standard-library automation client (Architecture §13.2)."""
    tools = str(paths.REPOSITORY_ROOT / "Tools" / "Automation")
    if tools not in sys.path:
        sys.path.insert(0, tools)
    import engine_client  # noqa: PLC0415  (Tools/Automation is on sys.path only from here)
    return engine_client


def probe_device(editor: Path) -> tuple[str, str, str | None]:
    """(device name, device class, None) when a headless editor creates its Vulkan device here, else ("", "", why
    not)."""
    with tempfile.TemporaryDirectory(prefix="Perf-GpuProbe-") as directory:
        command = [str(editor), "--headless", "--frames", "1", "--audio-device", "none", f"--user-data-dir={directory}"]
        try:
            result = run_captured(command, cwd=paths.REPOSITORY_ROOT, env=child_environment(),
                                  timeout=DEVICE_PROBE_TIMEOUT_SECONDS)
        except ToolNotFoundError as error:
            return "", "", f"the editor could not run its device probe: {error}"
    match = DEVICE_LINE.search(result.output)
    if result.succeeded and match is not None:
        return match.group("name"), match.group("class").strip(), None
    lines = [line.strip() for line in result.output.splitlines() if line.strip()]
    errors = [line for line in lines if "[error]" in line or "[critical]" in line]
    cause = (errors or lines or ["no output"])[-1]
    return "", "", f"a headless editor {result.describe_exit()} creating its device: {cause}"


def git_commit() -> str:
    try:
        result = run_captured(["git", "rev-parse", "HEAD"], cwd=paths.REPOSITORY_ROOT, timeout=30.0)
    except ToolNotFoundError:
        return "unknown"
    return result.output.strip() if result.succeeded else "unknown"


def copy_project(destination: Path) -> Path:
    """Projects/FeatureTest, with its import cache when one exists, at `destination`; returns the project file."""
    shutil.copytree(FEATURE_PROJECT, destination)
    files = sorted(destination.glob("*.eproj"))
    if len(files) != 1:
        raise CaptureError(f"{paths.display_path(FEATURE_PROJECT)} holds {len(files)} project files, not one")
    return files[0]


def scene_paths(project: Path) -> list[str]:
    """The project-relative scenes below Assets/Scenes/, sorted."""
    return sorted(path.relative_to(project).as_posix() for path in (project / "Assets" / "Scenes").rglob("*.scene"))


def scene_name(path: str) -> str:
    """"Assets/Scenes/Golden/Bloom.scene" -> "Golden/Bloom"."""
    return path.removeprefix("Assets/Scenes/").removesuffix(".scene")


class Capture:
    """One capture run: the samples, scene rows and warnings it gathers."""

    def __init__(self, console: Console, engine_client: Any, renderer: str) -> None:
        self.console = console
        self.engine_client = engine_client
        self.renderer = renderer
        self.metrics: list[perf.MetricSummary] = []
        self.scenes: list[dict[str, Any]] = []
        self.warnings: list[str] = []
        # The GPU metrics' samples, judged by finish_gpu_metrics once every part has run.
        self.gpu_metrics: list[GpuMetricSamples] = []
        # A second client of the running editor, which run_editor sets while its work runs: the foliage part's profiler.
        self.connect_second: Callable[[], Any] | None = None

    def call(self, client: Any, method: str, params: dict[str, Any], timeout: float = CALL_TIMEOUT_SECONDS) -> Any:
        """client.call; a dropped connection, a protocol error or a timeout ends the capture (CaptureError), an engine
        error is the caller's to handle (EngineError)."""
        engine_client = self.engine_client
        try:
            return client.call(method, params, timeout=timeout)
        except (engine_client.ConnectionClosed, engine_client.ProtocolError, TimeoutError, OSError) as error:
            raise CaptureError(f"{method}: {error}") from error

    def memory(self, pid: int) -> process.ProcessMemory | None:
        try:
            return process.query_process_memory(pid)
        except ProcessLookupError as error:
            raise CaptureError(f"the editor (pid {pid}) exited: {error}") from error
        except OSError as error:
            self.warnings.append(f"the memory of the editor (pid {pid}) could not be read: {error}")
            return None

    def play_start_milliseconds(self, client: Any, scene: str) -> float:
        """Opens `scene` and returns the round trip of a lockstep play.start of it; the session is stopped again."""
        self.call(client, "scene.open", {"path": scene, "discardChanges": True}, timeout=STEP_TIMEOUT_SECONDS)
        started = time.perf_counter()
        self.call(client, "play.start", {"lockstep": True})
        elapsed = time.perf_counter() - started
        self.call(client, "play.stop", {})
        return elapsed * 1000.0

    def play_copy(self, client: Any) -> None:
        """playCopy/1000Entities on generated scenes (module docstring); an engine error makes it a warning."""
        ops = [{"method": "entity.create",
                "params": {"name": f"Entity{index:04}",
                           "components": {"Transform": {"Translation": [float(index % 40), 0.0, float(index // 40)]},
                                          "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH}}}}
               for index in range(GENERATED_ENTITIES)]
        samples: list[float] = []
        try:
            self.call(client, "scene.new", {"path": GENERATED_EMPTY_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "scene.new", {"path": GENERATED_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: 1,000 entities", "ops": ops}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            for cycle in range(PLAY_COPY_CYCLES + 1):
                empty = self.play_start_milliseconds(client, GENERATED_EMPTY_SCENE)
                full = self.play_start_milliseconds(client, GENERATED_SCENE)
                if cycle > 0:  # the first cycle warms the caches up
                    samples.append(full - empty)
        except self.engine_client.EngineError as error:
            self.warnings.append(f"playCopy/1000Entities: {error.method}: {error.detail}; not captured")
            return
        metric = perf.summarize("playCopy/1000Entities", "ms", samples)
        self.metrics.append(metric)
        self.console.print(f"  playCopy/1000Entities: median {metric.median:.2f} ms over {metric.samples} cycles")

    def step_chunks(self, client: Any, render: str, chunks: int = SCENE_CHUNKS) -> list[float]:
        """`chunks` play.step calls of SCENE_CHUNK_TICKS ticks; each call's time per tick, in ms."""
        samples: list[float] = []
        for _ in range(chunks):
            started = time.perf_counter()
            result = self.call(client, "play.step", {"ticks": SCENE_CHUNK_TICKS, "render": render},
                               timeout=STEP_TIMEOUT_SECONDS)
            elapsed = time.perf_counter() - started
            ticks = int(result.get("ticks", 0))
            if ticks <= 0:
                raise ValueError("play.step ran no tick (the session stopped)")
            samples.append(elapsed * 1000.0 / ticks)
        return samples

    def scene(self, client: Any, pid: int, path: str) -> None:
        """One scene's row and metrics (module docstring); an engine error makes it a warning."""
        name = scene_name(path)
        engine_client = self.engine_client
        memory_samples: list[process.ProcessMemory | None] = []
        frame: perf.MetricSummary | None = None
        simulation: perf.MetricSummary | None = None
        gpu_passes: dict[str, float] = {}
        playing = False
        try:
            self.call(client, "scene.open", {"path": path, "discardChanges": True}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            memory_samples.append(self.memory(pid))
            warm_up = "Every" if self.renderer == "vulkan" else "None"
            self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": warm_up}, timeout=STEP_TIMEOUT_SECONDS)
            if self.renderer == "vulkan":
                frame = perf.summarize(f"scene/{name}/frameMs", "ms", self.step_chunks(client, "Every"))
                memory_samples.append(self.memory(pid))
                gpu_passes = self.gpu_pass_times(self.call(client, "stats.get", {}))
            simulation = perf.summarize(f"scene/{name}/simulationMs", "ms", self.step_chunks(client, "None"))
            memory_samples.append(self.memory(pid))
        except (engine_client.EngineError, ValueError) as error:
            detail = f"{error.method}: {error.detail}" if isinstance(error, engine_client.EngineError) else str(error)
            self.warnings.append(f"scene {name}: {detail}; its numbers are not captured")
            frame = simulation = None
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except engine_client.EngineError as error:
                    self.warnings.append(f"scene {name}: play.stop failed: {error.detail}")
        if simulation is None:
            return
        self.metrics.append(simulation)
        if frame is not None:
            self.metrics.append(frame)
        readings = [sample for sample in memory_samples if sample is not None]
        memory = None
        if readings and len(readings) == len(memory_samples):
            memory = {"privateStart": readings[0].private_bytes, "privateEnd": readings[-1].private_bytes,
                      "privatePeak": max(sample.private_bytes for sample in readings),
                      "residentPeak": max(sample.peak_resident_bytes for sample in readings)}
        ticks = WARM_UP_TICKS + SCENE_CHUNKS * SCENE_CHUNK_TICKS * (2 if frame is not None else 1)
        self.scenes.append({"scene": name, "ticks": ticks, "frameMs": perf.metric_to_json(frame) if frame else None,
                            "simulationMs": perf.metric_to_json(simulation), "gpuPassMs": gpu_passes, "memory": memory})
        shown = f"frame {frame.median:.3f} ms, " if frame is not None else ""
        self.console.print(f"  {name}: {shown}simulation {simulation.median:.3f} ms per tick")

    def look_samples(self, client: Any, passes: tuple[str, ...],
                     required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
        """LOOK_SAMPLES GPU samples of the playing session (module docstring), each a play.step of LOOK_SAMPLE_TICKS
        rendered ticks: the game view's gpu_sample of `passes` (and `required`) after each, and the last stats' game
        view."""
        samples: list[perf.GpuSample] = []
        view: dict[str, Any] = {}
        for _ in range(LOOK_SAMPLES):
            self.call(client, "play.step", {"ticks": LOOK_SAMPLE_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            stats = self.call(client, "stats.get", {})
            view = game_view(stats)
            sample = gpu_sample(view, passes, required)
            if sample is not None:
                samples.append(sample)
        return samples, view

    def play_samples(self, client: Any, passes: tuple[str, ...],
                     required: tuple[str, ...] = ()) -> tuple[list[perf.GpuSample], dict[str, Any]]:
        """look_samples of a lockstep session of the open scene after LOOK_WARM_UP_TICKS rendered ticks."""
        self.call(client, "play.start", {"lockstep": True})
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            return self.look_samples(client, passes, required)
        finally:
            self.call(client, "play.stop", {})

    def fog_cost(self, client: Any) -> None:
        """fog/Fog/gpuCostMs (module docstring); an engine error or a view without GPU times makes it a
        warning."""
        try:
            self.call(client, "scene.open", {"path": FOG_SCENE, "discardChanges": True}, timeout=STEP_TIMEOUT_SECONDS)
            # The scene's changes stay unsaved: its bloom, for the reference row (after the Fog, in the HDR post stage,
            # so the passes fog reaches are the same), then without its Fog. The editor refuses to open the active scene
            # again, and the SSR floor's scene.new discards the changes.
            self.call(client, "entity.update",
                      {"entity": FOG_RENDERING, "components": {"PostProcess": {"BloomEnabled": True}}})
            fogged, _ = self.play_samples(client, FOG_PASSES)
            self.call(client, "entity.update", {"entity": FOG_ENTITY, "removeComponents": ["Fog"]})
            clear, _ = self.play_samples(client, FOG_PASSES)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"fog/Fog/gpuCostMs: {detail}; not captured")
            return
        if not fogged or not clear:
            self.warnings.append("fog/Fog/gpuCostMs: the game view reported no GPU times; not captured")
            return
        self.gpu_metrics.append(GpuMetricSamples("fog/Fog/gpuCostMs", fogged, baseline=clear))

    def ssr_cost(self, client: Any) -> None:
        """ssr/Floor<n>of35/gpuMs and ssr/Floor8of35Half/gpuMs (module docstring); an engine error or a view without GPU
        times makes it a warning."""
        try:
            self.call(client, "asset.create", {"type": "Material", "path": "Assets/Perf/Glossy.material",
                                               "values": {"BaseColor": [0.3, 0.32, 0.35, 1], "Roughness": 0.25}})
            self.call(client, "asset.create", {"type": "Material", "path": "Assets/Perf/Rough.material",
                                               "values": {"BaseColor": [0.35, 0.3, 0.28, 1], "Roughness": 0.9}})
            self.call(client, "scene.new", {"path": SSR_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: SSR floor", "ops": ssr_floor_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            for glossy in SSR_GLOSSY_COUNTS:
                self.set_glossy_tiles(client, glossy)
                self.ssr_metric(client, f"ssr/Floor{glossy}of35/gpuMs")
            self.set_glossy_tiles(client, 8)
            self.call(client, "project.setSettings", {"patch": {"Rendering": {"SsrHalfResolution": True}}})
            self.ssr_metric(client, "ssr/Floor8of35Half/gpuMs")
            self.call(client, "project.setSettings", {"patch": {"Rendering": {"SsrHalfResolution": False}}})
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"ssr/Floor: {detail}; not captured")

    def mirror_cost(self, client: Any) -> None:
        """reflections/Mirrors3/gpuMs (module docstring); an engine error, a view without GPU times or a view that did
        not draw the three reflections makes it a warning."""
        try:
            mirror = {"BaseColor": [0.95, 0.95, 0.95, 1], "Metallic": 1, "Roughness": 0.03}
            self.call(client, "asset.create",
                      {"type": "Material", "path": "Assets/Perf/Mirror.material", "values": mirror})
            self.call(client, "scene.new", {"path": MIRROR_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: mirrors", "ops": mirror_room_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            samples, view = self.play_samples(client, MIRROR_PASSES)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{MIRROR_METRIC}: {detail}; not captured")
            return
        drawn = view.get("planarReflections", 0)
        if drawn != MIRROR_COUNT:
            self.warnings.append(f"{MIRROR_METRIC}: the game view drew {drawn} of the {MIRROR_COUNT} planar "
                                 f"reflections; not captured")
            return
        self.gpu_metric(MIRROR_METRIC, samples)

    def state_round_trips(self, client: Any) -> list[float]:
        """STATE_HASH_SAMPLES play.state round trips of the playing session, in ms; each computes the state hash."""
        samples: list[float] = []
        for _ in range(STATE_HASH_SAMPLES):
            started = time.perf_counter()
            self.call(client, "play.state", {})
            samples.append((time.perf_counter() - started) * 1000.0)
        return samples

    def extraction_ms(self, client: Any) -> float:
        """The mean EXTRACTION_ZONE of a PROFILE_FRAMES-frame profiler capture of the active scene's running session."""
        self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
        try:
            trace = self.call(client, "profiler.capture", {"frames": PROFILE_FRAMES}, timeout=STEP_TIMEOUT_SECONDS)
        finally:
            self.call(client, "play.stop", {})
        return mean_zone_ms(Path(trace["path"]), EXTRACTION_ZONE)

    def played(self, client: Any, work: Any, scene: str | None = None) -> Any:
        """work() in a lockstep session of `scene` (opened first), or of the active scene without one (the editor
        refuses to open the active scene again); the session is stopped again."""
        if scene is not None:
            self.call(client, "scene.open", {"path": scene, "discardChanges": True}, timeout=STEP_TIMEOUT_SECONDS)
        self.call(client, "play.start", {"lockstep": True}, timeout=STEP_TIMEOUT_SECONDS)
        try:
            return work()
        finally:
            self.call(client, "play.stop", {})

    def static_scenery(self, client: Any) -> None:
        """staticScenery/20000Entities/cpuMs and stateHash/20000Entities/ms (module docstring); an engine error, or a
        game view that did not draw the generated static set alone, makes it a warning."""

        def measure_static() -> tuple[list[float], list[float], dict[str, Any], list[float]]:
            self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": "Every"}, timeout=STEP_TIMEOUT_SECONDS)
            recording: list[float] = []
            stats: dict[str, Any] = {}
            for _ in range(SCENE_CHUNKS):
                self.call(client, "play.step", {"ticks": SCENE_CHUNK_TICKS, "render": "Every"},
                          timeout=STEP_TIMEOUT_SECONDS)
                stats = self.call(client, "stats.get", {})
                view = game_view(stats)
                if view.get("available"):
                    recording.append(float(view.get("cpuMilliseconds", 0.0)))
            return self.step_chunks(client, "None"), recording, stats, self.state_round_trips(client)

        try:
            self.call(client, "project.setSettings", {"patch": {"Simulation": {"MaxEntities": STATIC_MAX_ENTITIES}}})
            self.call(client, "scene.new", {"path": STATIC_EMPTY_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "scene.save", {})
            self.call(client, "scene.new", {"path": STATIC_SCENE, "template": "Empty", "discardChanges": True})
            for index, ops in enumerate(static_scenery_batches()):
                self.call(client, "edit.batch", {"label": f"Perf: static scenery {index + 1}", "ops": ops},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            ticks, recording, stats, static_hashes = self.played(client, measure_static)
            extraction = self.extraction_ms(client)
            empty_hashes = self.played(client, lambda: self.state_round_trips(client), STATIC_EMPTY_SCENE)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{STATIC_METRIC}: {detail}; not captured")
            return
        view = game_view(stats)
        drawn = (view.get("staticItems", 0), view.get("dynamicItems", 0), stats.get("staticCellRebuilds", 0))
        if drawn != (STATIC_PAIRS, 0, 0):
            self.warnings.append(f"{STATIC_METRIC}: the game view drew {drawn[0]} static and {drawn[1]} dynamic "
                                 f"meshes and its last frame rebuilt {drawn[2]} static cells, not the scene's "
                                 f"{STATIC_PAIRS} static meshes alone; not captured")
            return
        if not recording:
            self.warnings.append(f"{STATIC_METRIC}: the game view reported no CPU recording time; not captured")
            return
        per_call = perf.summarize("stateHashRoundTrip", "ms", static_hashes).median / SCENE_CHUNK_TICKS
        tick = [max(sample - per_call, 0.0) for sample in ticks]
        view_ms = sum(recording) / len(recording)
        cpu = perf.summarize(STATIC_METRIC, "ms", [sample + view_ms + extraction for sample in tick])
        state = perf.summarize(STATE_HASH_METRIC, "ms", cost_samples(static_hashes, empty_hashes))
        self.metrics += [cpu, state]
        forward = next((entry.get("drawCalls", 0) for entry in view.get("passes", [])
                        if isinstance(entry, dict) and entry.get("name") == "ForwardOpaque"), 0)
        self.console.print(f"  {STATIC_METRIC}: median {cpu.median:.3f} ms at {LOOK_WIDTH} x {LOOK_HEIGHT} (the tick "
                           f"{perf.summarize('tick', 'ms', tick).median:.3f} ms without the state hash's "
                           f"{per_call:.3f}, the game view's recording {view_ms:.3f} ms, an extraction "
                           f"{extraction:.3f} ms); {view.get('staticCellsVisible', 0)} of "
                           f"{view.get('staticCells', 0)} static cells visible, {view.get('shadowDraws', 0)} shadow "
                           f"and {forward} ForwardOpaque draws")
        self.console.print(f"  {STATE_HASH_METRIC}: median {state.median:.3f} ms over an empty scene's play.state")

    def sky_cost(self, client: Any) -> None:
        """sky/Static/gpuMs and sky/Turning/gpuMs (module docstring); an engine error, a bake that is not relightable, a
        view without GPU times, a still sky whose light was regenerated or a turning one whose light was not regenerated
        with its volume relit makes the metric a warning."""
        both = f"{SKY_STATIC_METRIC} and {SKY_TURNING_METRIC} not captured"
        try:
            self.call(client, "script.write", {"path": SKY_TURNER, "source": SKY_TURNER_SOURCE})
            self.call(client, "scene.new", {"path": SKY_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: sky", "ops": sky_cove_ops()}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            baked = self.call(client, "lighting.bake", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            volumes = baked.get("irradianceVolumes", []) if isinstance(baked, dict) else []
            if len(volumes) != 1 or not volumes[0].get("relightable"):
                self.warnings.append(f"sky: the cove's IrradianceVolume did not bake relightable; {both}")
                return
            still, still_view = self.play_samples(client, SKY_STATIC_PASSES)
            # The scene stays open with its Sun's turner added, unsaved, as the fog's cost leaves its scene. A sample
            # only from a frame that relit the volume (module docstring).
            self.call(client, "entity.update",
                      {"entity": "/Sun", "components": {"Script": {"Scripts": [{"Script": SKY_TURNER}]}}})
            turning, turning_view = self.play_samples(client, SKY_TURNING_PASSES, SKY_TURNING_REQUIRED)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"sky: {detail}; {both}")
            return
        if still_view.get("skyUpdates", 0) != 0:
            self.warnings.append(f"{SKY_STATIC_METRIC}: the still sky's light was regenerated; not captured")
        else:
            self.gpu_metric(SKY_STATIC_METRIC, still)
        if turning_view.get("skyUpdates", 0) != 1 or turning_view.get("relitIrradianceVolumes", 0) != 1:
            self.warnings.append(f"{SKY_TURNING_METRIC}: the turning sky's light was not regenerated with its volume "
                                 f"relit; not captured")
        else:
            self.gpu_metric(SKY_TURNING_METRIC, turning)

    def water_look_cost(self, client: Any) -> None:
        """water/Ocean/gpuMs and water/Underwater/gpuMs (module docstring); an engine error makes both a warning, and a
        view without GPU times, or one that drew no water (the first) or did not record the Underwater pass (the
        second), makes that one a warning."""
        try:
            self.call(client, "scene.new", {"path": WATER_LOOK_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: sea", "ops": water_look_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            ocean = self.play_samples(client, WATER_OCEAN_PASSES)
            # The camera goes under the surface in the open scene, unsaved, as fog_cost removes its Fog.
            self.call(client, "entity.update",
                      {"entity": WATER_LOOK_CAMERA, "components": {"Transform": WATER_UNDER_POSE}})
            underwater = self.play_samples(client, WATER_UNDERWATER_PASSES)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{WATER_OCEAN_METRIC}, {WATER_UNDERWATER_METRIC}: {detail}; not captured")
            return
        samples, view = ocean
        if view.get("waterSurfaces", 0) < 1:
            self.warnings.append(f"{WATER_OCEAN_METRIC}: the game view drew no water; not captured")
        else:
            self.gpu_metric(WATER_OCEAN_METRIC, samples)
        samples, view = underwater
        if not view.get("underwater", False):
            self.warnings.append(f"{WATER_UNDERWATER_METRIC}: the game view did not record the Underwater pass; not "
                                 f"captured")
        else:
            self.gpu_metric(WATER_UNDERWATER_METRIC, samples)

    def camera_target_cost(self, client: Any) -> None:
        """cameraTarget/Minimap256/gpuMs and cameraTarget/Minimap256/cpuMs, then the departure-1 workload's
        extraction (module docstring); an engine error or an unreadable trace makes all of it a warning, and a game view
        that did not render the minimap's texture view, never skipped it or dropped one makes the two metrics a
        warning."""
        both = f"{MINIMAP_GPU_METRIC} and {MINIMAP_CPU_METRIC} not captured"
        try:
            self.call(client, "project.setSettings", {"patch": {"RenderLayers": {"Layers": MINIMAP_LAYERS}}})
            self.call(client, "asset.create", {"type": "Heightfield", "path": MINIMAP_FOLIAGE_HEIGHTFIELD})
            self.call(client, "script.write", {"path": MINIMAP_SPAWNER, "source": MINIMAP_SPAWNER_SOURCE})
            self.call(client, "scene.new", {"path": MINIMAP_SCENE, "template": "Empty", "discardChanges": True})
            for index, ops in enumerate(minimap_batches()):
                self.call(client, "edit.batch", {"label": f"Perf: minimap {index + 1}", "ops": ops},
                          timeout=STEP_TIMEOUT_SECONDS)
            filled = self.call(client, "foliage.edit", {"entity": MINIMAP_FOLIAGE_ENTITY, "tool": "Fill", "layer": 0},
                               timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.console.print(f"  the minimap's island holds {int(filled.get('added', 0))} foliage instances "
                               f"({MINIMAP_FOLIAGE_INSTANCES} planned)")
            cpu, views = self.minimap_cpu_samples(client)
            gpu = self.minimap_gpu_samples(client)
            # The spawner joins the open scene, unsaved, as the sky's turner does; then the icons lose their layer.
            self.call(client, "entity.update", {"entity": MINIMAP_SPAWNER_ENTITY,
                                                "components": {"Script": {"Scripts": [{"Script": MINIMAP_SPAWNER}]}}})
            layered = self.running_zones(client, EXTRACTION_ZONE, "cpu")
            self.call(client, "entity.update", {"entity": MINIMAP_ICONS_ROOT, "removeComponents": ["RenderLayer"]})
            unlayered = self.running_zones(client, EXTRACTION_ZONE, "cpu")
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"cameraTarget/Minimap256: {detail}; {both}")
            return
        rendered = sum(1 for view in views if view.get("textureViews", 0) == 1)
        skipped = sum(1 for view in views if view.get("skippedTextureViews", 0) == 1)
        dropped = sum(int(view.get("droppedTextureViews", 0)) for view in views)
        if rendered == 0 or skipped == 0 or dropped != 0:
            self.warnings.append(f"cameraTarget/Minimap256: the game view rendered the minimap {rendered} times, "
                                 f"skipped it {skipped} times and dropped {dropped} texture views in {len(views)} "
                                 f"renders; {both}")
        else:
            self.gpu_metric(MINIMAP_GPU_METRIC, gpu)
            if not cpu:
                self.warnings.append(f"{MINIMAP_CPU_METRIC}: the game view recorded no {MINIMAP_ROW} row; not captured")
            else:
                metric = perf.summarize(MINIMAP_CPU_METRIC, "ms", cpu)
                self.metrics.append(metric)
                self.console.print(f"  {MINIMAP_CPU_METRIC}: median {metric.median:.3f} ms over {metric.samples} "
                                   f"renders of the minimap ({rendered} rendered, {skipped} skipped of {len(views)})")
        # Every view's extractions of a frame summed (the Scene view's of the edit scene, which no structural change
        # reaches, is the same in both), so the difference is the game view's re-resolution a frame.
        static_items = MINIMAP_PROP_COLUMNS * MINIMAP_PROP_ROWS + 1
        with_layers = sum(layered[0]) / max(layered[1], 1)
        without_layers = sum(unlayered[0]) / max(unlayered[1], 1)
        self.console.print(f"  departure 1 (ADR 0071): with a structural change every frame, {EXTRACTION_ZONE} takes "
                           f"{with_layers:.3f} ms a frame with the icons' RenderLayer and {without_layers:.3f} ms "
                           f"without it: {with_layers - without_layers:.3f} ms to resolve {static_items} static items' "
                           f"layers again")

    def minimap_cpu_samples(self, client: Any) -> tuple[list[float], list[dict[str, Any]]]:
        """In a running session of the open scene, the game view of each distinct render (by its frame) that at most
        MINIMAP_POLLS stats.get reads meet, until MINIMAP_RENDERS of them recorded MINIMAP_ROW: those renders'
        MINIMAP_ROW CPU time, and the game views read. The reads are not paced to the renders, so they meet every phase
        of the minimap's interval (a lockstep session's steps and reads take the same frames each time, so every read
        would meet one phase)."""
        samples: list[float] = []
        views: list[dict[str, Any]] = []
        frames: set[str] = set()
        self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
        try:
            for _ in range(MINIMAP_POLLS):
                view = game_view(self.call(client, "stats.get", {}))
                frame = str(view.get("frame", ""))
                if not view.get("available") or frame in frames:
                    continue
                frames.add(frame)
                views.append(view)
                row = next((entry for entry in view.get("passes", [])
                            if isinstance(entry, dict) and entry.get("name") == MINIMAP_ROW), None)
                if row is not None:
                    samples.append(float(row.get("cpuMilliseconds", 0.0)))
                    if len(samples) >= MINIMAP_RENDERS:
                        break
        finally:
            self.call(client, "play.stop", {})
        return samples, views

    def minimap_gpu_samples(self, client: Any) -> list[perf.GpuSample]:
        """The minimap's GPU samples (module docstring): play_samples of MINIMAP_ROW, each from a frame that rendered
        it, with the minimap camera's UpdateInterval 1 in the open scene, unsaved, then MINIMAP_INTERVAL again."""
        self.call(client, "entity.update",
                  {"entity": MINIMAP_CAMERA, "components": {"CameraTarget": {"UpdateInterval": 1}}})
        try:
            samples, _ = self.play_samples(client, (MINIMAP_ROW,), (MINIMAP_ROW,))
        finally:
            self.call(client, "entity.update",
                      {"entity": MINIMAP_CAMERA, "components": {"CameraTarget": {"UpdateInterval": MINIMAP_INTERVAL}}})
        return samples

    def round_minimap_cost(self, client: Any) -> None:
        """ui/RoundMinimap/gpuMs (module docstring), after camera_target_cost on its open scene: without the spawner's
        script, the minimap made round (round_minimap_ops), unsaved; an engine error or a view without the Ui row's GPU
        times makes it a warning."""
        try:
            self.call(client, "script.write", {"path": ROUND_MINIMAP_TURNER, "source": ROUND_MINIMAP_TURNER_SOURCE})
            self.call(client, "entity.update", {"entity": MINIMAP_SPAWNER_ENTITY, "removeComponents": ["Script"]})
            self.call(client, "edit.batch", {"label": "Perf: round minimap", "ops": round_minimap_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            samples, _ = self.play_samples(client, (ROUND_MINIMAP_ROW,), (ROUND_MINIMAP_ROW,))
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{ROUND_MINIMAP_METRIC}: {detail}; not captured")
            return
        self.gpu_metric(ROUND_MINIMAP_METRIC, samples)

    def running_zones(self, client: Any, name: str, category: str) -> tuple[list[float], int]:
        """The durations, in ms, of the `category` zones named `name` of a MINIMAP_PROFILE_FRAMES-frame profiler
        capture of the active scene's running session (ValueError for a trace without one), and the frames captured."""
        self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
        try:
            trace = self.call(client, "profiler.capture", {"frames": MINIMAP_PROFILE_FRAMES},
                              timeout=STEP_TIMEOUT_SECONDS)
        finally:
            self.call(client, "play.stop", {})
        return zone_durations_ms(Path(trace["path"]), name, category), int(trace.get("frames", MINIMAP_PROFILE_FRAMES))

    def cpu_metric(self, name: str, samples: list[float], where: str = f"at {LOOK_WIDTH} x {LOOK_HEIGHT}") -> None:
        """The metric `name` of a part's CPU samples, or a warning without any; the printed median says `where` it was
        measured."""
        if not samples:
            self.warnings.append(f"{name}: the game view reported no CPU times; not captured")
            return
        metric = perf.summarize(name, "ms", samples)
        self.metrics.append(metric)
        self.console.print(f"  {name}: median {metric.median:.3f} ms {where}")

    def gpu_metric(self, name: str, samples: list[perf.GpuSample], detail: str = "") -> None:
        """The GPU metric `name` of `samples`, judged at the capture's end (finish_gpu_metrics), or a warning without
        any."""
        if not samples:
            self.warnings.append(f"{name}: the game view reported no GPU times; not captured")
            return
        self.gpu_metrics.append(GpuMetricSamples(name, samples, detail=detail))

    def finish_gpu_metrics(self, partial: bool = False) -> dict[str, Any] | None:
        """Judges every GPU metric's samples against the reference's fast value (module docstring), adds the metrics and
        the warnings of those flagged, prints them, and returns Perf.json's gpuState (None without a GPU metric).
        `partial`: the capture ran no look part, so its fast value comes from its own lighter scenes alone (a
        warning)."""
        if not self.gpu_metrics:
            return None
        reference = perf.GPU_REFERENCE_PASS
        every = [sample for pending in self.gpu_metrics for sample in pending.samples + (pending.baseline or [])]
        fast = perf.reference_fast_value(every)
        limit = perf.GPU_SLOW_RATIO * fast if fast is not None else None
        if limit is None:
            self.warnings.append(f"no GPU sample's frame had a {reference} row: the GPU's state is not known, so every "
                                 f"GPU metric is of all its samples")
            self.console.print(f"  GPU state: no sample's frame had a {reference} row")
        else:
            self.console.print(f"  GPU state: the {reference} row's fast value is {fast:.4f} ms, the "
                               f"{perf.GPU_FAST_PERCENTILE}th percentile of {len(every)} samples' readings; a sample "
                               f"whose {reference} reads above {limit:.4f} ms ({perf.GPU_SLOW_RATIO:g} times it) is in "
                               f"a slow state and dropped")
            if partial:
                self.warnings.append(f"the GPU's state is judged within this capture alone, which ran no look part "
                                     f"(whose sea and minimap keep the GPU in its working state): its {reference} fast "
                                     f"value {fast:.4f} ms may be a slow state's")
        states: list[perf.GpuState] = []
        for pending in self.gpu_metrics:
            used, baseline, state = perf.judge_gpu_samples(pending.name, pending.samples, fast, pending.baseline)
            values = [sample.value for sample in used]
            if pending.baseline is not None:
                values = cost_samples(values, [sample.value for sample in baseline])
            metric = perf.summarize(pending.name, "ms", values)
            self.metrics.append(metric)
            states.append(state)
            shown = f"{state.reference_median:.4f} ms" if state.reference_median is not None else "not known"
            if state.reference_ratio is not None:
                shown += f", {state.reference_ratio:.2f} times the fast value"
            kept = (f"{state.kept} of {state.samples} samples kept" if state.working else
                    f"flagged, all {state.samples} samples used")
            self.console.print(f"  {pending.name}: median {metric.median:.3f} ms at {LOOK_WIDTH} x {LOOK_HEIGHT}"
                               f"{pending.detail}; {kept}, their {reference} median {shown}")
            if not state.working and limit is not None:
                self.warnings.append(f"{pending.name}: not the GPU's working state's: {state.reason}; its median "
                                     f"{metric.median:.3f} ms is of all its samples ({reference} median {shown})")
        states.sort(key=lambda state: state.name)
        return {"referencePass": reference, "fastMs": fast, "limitMs": limit,
                "metrics": [perf.gpu_state_to_json(state) for state in states]}

    def forest_cost(self, client: Any) -> None:
        """lod/Forest/gpuMs (module docstring); an engine error, a view without GPU times or a view that drew no coarser
        level makes it a warning."""
        try:
            self.make_forest(client)
            samples, view = self.play_samples(client, FOREST_PASSES)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{FOREST_METRIC}: {detail}; not captured")
            return
        draws = view.get("meshLodDraws", [])
        coarser = sum(draws[1:]) if isinstance(draws, list) else 0
        if not coarser:
            self.warnings.append(f"{FOREST_METRIC}: the game view drew no coarser level of detail; not captured")
            return
        self.gpu_metric(FOREST_METRIC, samples,
                        f", draws per level {draws}, {view.get('lodCrossFades', 0)} cross-fades")

    def make_forest(self, client: Any) -> None:
        """Generates and saves FOREST_SCENE (forest_ops), the open scene afterwards."""
        self.call(client, "scene.new", {"path": FOREST_SCENE, "template": "Empty", "discardChanges": True})
        # The meshes by path: a batch refreshes the project's assets once, at its first project path
        # (Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md decision 1 item 8).
        ops = forest_ops()
        for start in range(0, len(ops), FOREST_BATCH_OPS):
            self.call(client, "edit.batch", {"label": "Perf: forest", "ops": ops[start:start + FOREST_BATCH_OPS]},
                      timeout=STEP_TIMEOUT_SECONDS)
        self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)

    def photo_cost(self, client: Any, project: Path) -> None:
        """photo/DepthOfField1080p/gpuMs and photo/Capture1080p/ms (module docstring) over the forest of the project
        copy at `project`; an engine error makes both a warning, a view without GPU times the first, and a photo that
        fails the second."""
        both = f"{PHOTO_DEPTH_OF_FIELD_METRIC} and {PHOTO_CAPTURE_METRIC} not captured"
        try:
            if (project / FOREST_SCENE).is_file():
                self.call(client, "scene.open", {"path": FOREST_SCENE, "discardChanges": True},
                          timeout=STEP_TIMEOUT_SECONDS)
            else:
                self.make_forest(client)
            self.call(client, "entity.update", {"entity": "/Camera", "components": {"CameraLens": PHOTO_LENS}})
            samples, _ = self.play_samples(client, PHOTO_DEPTH_OF_FIELD_PASSES, PHOTO_DEPTH_OF_FIELD_PASSES)
            self.call(client, "entity.update",
                      {"entity": "/Rendering", "components": {"PostProcess": {"AntiAliasing": "Taa"}}})
            captures, failed = self.photo_captures(client)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"photo: {detail}; {both}")
            return
        self.gpu_metric(PHOTO_DEPTH_OF_FIELD_METRIC, samples)
        if failed:
            self.warnings.append(f"{PHOTO_CAPTURE_METRIC}: {failed}; not captured")
            return
        metric = perf.summarize(PHOTO_CAPTURE_METRIC, "ms", captures)
        self.metrics.append(metric)
        self.console.print(f"  {PHOTO_CAPTURE_METRIC}: median {metric.median:.1f} ms over {metric.samples} photos at "
                           f"{LOOK_WIDTH} x {LOOK_HEIGHT} with TAA")

    def photo_captures(self, client: Any) -> tuple[list[float], str]:
        """The capture times of PHOTO_CAPTURES photos of a lockstep session of the open scene (module docstring), and
        the first failure's description (empty when every photo was taken)."""
        self.call(client, "play.start", {"lockstep": True})
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            values: list[float] = []
            for index in range(PHOTO_CAPTURES):
                code = (f'Photos.Take("Perf{index}", {{ Width = {LOOK_WIDTH}, Height = {LOOK_HEIGHT} }}) '
                        f'return Photos.GetStatus("Perf{index}")')
                taken = self.call(client, "script.eval", {"context": "play", "code": code}).get("value")
                self.call(client, "play.step", {"ticks": 1, "render": "None"}, timeout=STEP_TIMEOUT_SECONDS)
                code = f'local status, reason = Photos.GetStatus("Perf{index}") return {{ status, reason }}'
                served = self.call(client, "script.eval", {"context": "play", "code": code}).get("value")
                status = served[0] if isinstance(served, list) and served else None
                if taken != "Pending" or status not in ("Pending", "Saved"):
                    reason = served[1] if isinstance(served, list) and len(served) > 1 else ""
                    return values, f"photo {index + 1} read {taken}, then {status}: {reason}"
                photos = self.call(client, "stats.get", {}).get("photos", {})
                values.append(float(photos.get("lastCaptureMilliseconds", 0.0)))
            return values, ""
        finally:
            self.call(client, "play.stop", {})

    def wait_for_views(self, client: Any, condition: Callable[[dict[str, Any]], bool], what: str) -> dict[str, Any]:
        """The stats.get result once the scene and the game view have each rendered FOLIAGE_SETTLE_FRAMES frames for
        which `condition` held, polled; FOLIAGE_VIEW_WAIT_SECONDS bounds only a failure (ValueError naming `what`)."""
        deadline = time.monotonic() + FOLIAGE_VIEW_WAIT_SECONDS
        first: dict[str, int] = {}
        while True:
            stats = self.call(client, "stats.get", {})
            views = {view.get("name"): view for view in stats.get("views", []) if isinstance(view, dict)}
            settled = True
            for name in FOLIAGE_VIEWS:
                view = views.get(name, {})
                if not view.get("available") or not condition(view):
                    first.pop(name, None)
                    settled = False
                    continue
                frame = int(view.get("frame") or 0)
                first.setdefault(name, frame)
                settled = settled and frame - first[name] >= FOLIAGE_SETTLE_FRAMES
            if settled:
                return stats
            if time.monotonic() > deadline:
                raise ValueError(f"the scene and game views did not report {what} within "
                                 f"{FOLIAGE_VIEW_WAIT_SECONDS:.0f} s")

    def receive_response(self, client: Any, request_id: int) -> dict[str, Any]:
        """The response to the request `request_id` that was sent raw on `client`, skipping its notifications."""
        engine_client = self.engine_client
        try:
            while True:
                message = client.receive_message(STEP_TIMEOUT_SECONDS)
                if message.get("id") == request_id and ("result" in message or "error" in message):
                    return message
        except (engine_client.ConnectionClosed, engine_client.ProtocolError, TimeoutError, OSError) as error:
            raise CaptureError(f"profiler.capture: {error}") from error

    def first_render(self, client: Any, instances: int) -> tuple[list[float], dict[str, Any]]:
        """With both views showing the active empty scene (the scatter's cells and mirror released by then), opens
        FOLIAGE_SCENE under a profiler.capture of FOLIAGE_FIRST_RENDER_FRAMES frames that a second client sent first.
        Returns the trace's FOLIAGE_PREPARE_ZONE durations in ms (each view's first render of the scatter among them),
        the stats once both views drew its `instances`, and the process heap's committed bytes before the scene
        opened."""
        if self.connect_second is None:
            raise ValueError("the first render needs a second client of the editor")
        self.wait_for_views(client, lambda view: view.get("foliageCells", 0) == 0, "an empty frame")
        second = self.connect_second()
        try:
            request = {"jsonrpc": "2.0", "id": 1, "method": "profiler.capture",
                       "params": {"frames": FOLIAGE_FIRST_RENDER_FRAMES}}
            second.send_raw(self.engine_client.encode_frame(json.dumps(request).encode("utf-8")))
            self.call(client, "scene.open", {"path": FOLIAGE_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            response = self.receive_response(second, 1)
        finally:
            second.close()
        if "error" in response:
            raise ValueError(f"profiler.capture: {response['error'].get('message')}")
        zones = zone_durations_ms(Path(response["result"]["path"]), FOLIAGE_PREPARE_ZONE)
        drawn = self.wait_for_views(client, lambda view: view.get("foliageInstances") == instances,
                                    f"the scatter's {instances} instances")
        return zones, drawn

    def foliage_samples(self, client: Any) -> tuple[list[float], list[perf.GpuSample], dict[str, Any]]:
        """In the playing lockstep session, after LOOK_WARM_UP_TICKS rendered ticks: the game view's CPU recording
        time and its GPU sample of FOLIAGE_PASSES (module docstring) after each of SCENE_CHUNKS calls of
        SCENE_CHUNK_TICKS rendered ticks (a sample only where the view has it), and the last stats' game view."""
        self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"}, timeout=STEP_TIMEOUT_SECONDS)
        cpu: list[float] = []
        gpu: list[perf.GpuSample] = []
        view: dict[str, Any] = {}
        for _ in range(SCENE_CHUNKS):
            self.call(client, "play.step", {"ticks": SCENE_CHUNK_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            view = game_view(self.call(client, "stats.get", {}))
            if view.get("available"):
                cpu.append(float(view.get("cpuMilliseconds", 0.0)))
            sample = gpu_sample(view, FOLIAGE_PASSES)
            if sample is not None:
                gpu.append(sample)
        return cpu, gpu, view

    def foliage_cost(self, client: Any) -> None:
        """foliage/Landfall26k/cpuMs and foliage/Landfall26k/gpuMs, and the printed measures (module docstring); an
        engine error, or a game view that did not draw part of the scatter, makes the metrics a warning, and a failed
        bake a warning of its own."""
        both = f"{FOLIAGE_CPU_METRIC} and {FOLIAGE_GPU_METRIC} not captured"
        try:
            self.call(client, "scene.new", {"path": FOLIAGE_EMPTY_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "scene.save", {})
            # The heap's baseline before any view has drawn a foliage scene (the W49.3 review's finding 4).
            baseline = self.wait_for_views(client, lambda view: view.get("foliageCells", 0) == 0, "an empty frame")
            heap_before = float(baseline.get("processHeapCommittedBytes", 0.0))
            self.call(client, "asset.create", {"type": "Heightfield", "path": FOLIAGE_HEIGHTFIELD})
            self.call(client, "script.write", {"path": FOLIAGE_WALKER, "source": FOLIAGE_WALKER_SOURCE})
            self.call(client, "scene.new", {"path": FOLIAGE_SCENE, "template": "Empty", "discardChanges": True})
            # The meshes by path: a batch refreshes the project's assets once, at its first project path
            # (Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md decision 1 item 8).
            self.call(client, "edit.batch", {"label": "Perf: landfall", "ops": landfall_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            instances = 0
            for layer in range(len(FOLIAGE_GRID)):
                filled = self.call(client, "foliage.edit", {"entity": FOLIAGE_ENTITY, "tool": "Fill", "layer": layer},
                                   timeout=STEP_TIMEOUT_SECONDS)
                instances += int(filled.get("added", 0))
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.open", {"path": FOLIAGE_EMPTY_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            zones, drawn = self.first_render(client, instances)
            self.call(client, "play.start", {"lockstep": True}, timeout=STEP_TIMEOUT_SECONDS)
            try:
                cpu, gpu, view = self.foliage_samples(client)
                # The Risks' character contacts: the play tick without a render, the Walker among the rocks and trees.
                walking = self.step_chunks(client, "None")
            finally:
                self.call(client, "play.stop", {})
            # Decision 3G's measure, warm against warm (the W49.3 review's finding 4): one start discarded, then
            # FOLIAGE_PLAY_STARTS alternating pairs.
            self.play_start_milliseconds(client, FOLIAGE_EMPTY_SCENE)
            landfall_starts: list[float] = []
            empty_starts: list[float] = []
            for _ in range(FOLIAGE_PLAY_STARTS):
                landfall_starts.append(self.play_start_milliseconds(client, FOLIAGE_SCENE))
                empty_starts.append(self.play_start_milliseconds(client, FOLIAGE_EMPTY_SCENE))
            play_start = perf.summarize("landfallStart", "ms", landfall_starts).median
            empty_start = perf.summarize("emptyStart", "ms", empty_starts).median
            self.call(client, "scene.open", {"path": FOLIAGE_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{both}: {detail}")
            return
        if view.get("foliageInstances") != instances or not view.get("foliageInstancesVisible"):
            self.warnings.append(f"{both}: the game view drew {view.get('foliageInstancesVisible', 0)} of "
                                 f"{view.get('foliageInstances', 0)} foliage instances, not part of the scatter's "
                                 f"{instances}")
            return
        self.cpu_metric(FOLIAGE_CPU_METRIC, cpu)
        self.gpu_metric(FOLIAGE_GPU_METRIC, gpu)
        drawn_game = game_view(drawn)
        records = int(drawn_game.get("staticItems", 0)) + int(drawn_game.get("foliageInstances", 0))
        heap_after = float(drawn.get("processHeapCommittedBytes", 0.0))
        firsts = ", ".join(f"{zone:.2f}" for zone in sorted(zones, reverse=True)[:len(FOLIAGE_VIEWS)])
        median = perf.summarize("prepare", "ms", zones).median
        mebibyte = 1024.0 * 1024.0
        self.console.print(f"  {FOLIAGE_SCENE}: {instances} instances, {view.get('foliageInstancesVisible', 0)} drawn, "
                           f"{view.get('foliageCellsVisible', 0)} of {view.get('foliageCells', 0)} cells visible, "
                           f"{view.get('distanceCulledMeshes', 0)} culled by distance, {view.get('shadowDraws', 0)} "
                           f"shadow draws")
        self.console.print(f"  {FOLIAGE_SCENE}: {records} static records shared by both views (derived), "
                           f"{records * FOLIAGE_RECORD_BYTES / mebibyte:.2f} MiB; the process heap "
                           f"{heap_before / mebibyte:.1f} MiB before any foliage scene was drawn, "
                           f"{heap_after / mebibyte:.1f} MiB once both views drew it (with the three Fill steps' undo "
                           f"bytes)")
        self.console.print(f"  {FOLIAGE_SCENE}: the first renders' {FOLIAGE_PREPARE_ZONE} zones {firsts} ms, median "
                           f"{median:.3f} ms over {len(zones)} zones; warm play.start medians of {FOLIAGE_PLAY_STARTS} "
                           f"{play_start:.1f} ms, an empty scene's {empty_start:.1f} ms (a difference of "
                           f"{play_start - empty_start:.1f} ms: the whole scene's start, which a loaded machine "
                           f"spreads by hundreds of ms; the bodies' share is SynchronizeFoliage's profile zone); the "
                           f"play tick without a render, its Walker among the foliage bodies, median "
                           f"{perf.summarize('walking', 'ms', walking).median:.3f} ms")
        try:
            started = time.perf_counter()
            baked = self.call(client, "navigation.bake", {}, timeout=BAKE_TIMEOUT_SECONDS)
            seconds = time.perf_counter() - started
        except self.engine_client.EngineError as error:
            self.warnings.append(f"{FOLIAGE_SCENE}: navigation.bake: {error.detail}; not measured")
            return
        agents = ", ".join(f"{agent.get('name')}: {agent.get('polygons')} polygons, {agent.get('vertices')} vertices"
                           for agent in baked.get("agents", []) if isinstance(agent, dict))
        self.console.print(f"  {FOLIAGE_SCENE}: navigation.bake {seconds:.1f} s ({agents}; "
                           f"{len(baked.get('skippedBodies', []))} skipped bodies)")

    def foliage_run(self, client: Any, scene: str) -> tuple[list[perf.GpuSample], dict[str, Any]]:
        """One run of the corner set's alternation (module docstring): opens `scene` and, in a lockstep session after
        LOOK_WARM_UP_TICKS rendered ticks, takes the game view's GPU sample of FOLIAGE_PASSES after each of
        FOLIAGE_CORNER_RUN_CHUNKS calls of SCENE_CHUNK_TICKS rendered ticks (a sample only where the view has it).
        Returns the samples and the last stats' game view; the session is stopped again."""
        self.call(client, "scene.open", {"path": scene, "discardChanges": True}, timeout=STEP_TIMEOUT_SECONDS)
        self.call(client, "play.start", {"lockstep": True}, timeout=STEP_TIMEOUT_SECONDS)
        samples: list[perf.GpuSample] = []
        view: dict[str, Any] = {}
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            for _ in range(FOLIAGE_CORNER_RUN_CHUNKS):
                self.call(client, "play.step", {"ticks": SCENE_CHUNK_TICKS, "render": "Every"},
                          timeout=STEP_TIMEOUT_SECONDS)
                view = game_view(self.call(client, "stats.get", {}))
                sample = gpu_sample(view, FOLIAGE_PASSES)
                if sample is not None:
                    samples.append(sample)
        finally:
            self.call(client, "play.stop", {})
        return samples, view

    def origin_move_views(self, client: Any) -> list[dict[str, Any]]:
        """The game views of the corner scene's origin move (module docstring): with origin_move_ops' layers added to
        the scene, unsaved (the W68.3 review's finding 2: layers the static shadow cache keeps, which the move's frame
        must reuse, decision 3F's measure), in a lockstep session, after LOOK_WARM_UP_TICKS rendered ticks, the camera
        is placed FOLIAGE_ORIGIN_MOVE_START m east of its render origin (within its reach) and settles for as many
        ticks, then steps FOLIAGE_ORIGIN_MOVE_STEP m east before each of FOLIAGE_ORIGIN_MOVE_TICKS rendered ticks, the
        stats' game view read once after the step and FOLIAGE_ORIGIN_MOVE_READS times after each tick (the editor
        renders its views every frame, so the reads see the frames that follow the tick's and, a few frames later, their
        GPU samples). The read after the step reports the frame the step was made in, which may already render the moved
        camera: without it that frame went unread, so the first frame seen at the new origin might not have been the
        move's. The session is stopped again and the empty scene opened, discarding the layers."""
        self.call(client, "scene.open", {"path": FOLIAGE_CORNER_SCENE, "discardChanges": True},
                  timeout=STEP_TIMEOUT_SECONDS)
        self.call(client, "edit.batch", {"label": "Perf: the origin move's layers", "ops": origin_move_ops()},
                  timeout=STEP_TIMEOUT_SECONDS)
        self.call(client, "play.start", {"lockstep": True}, timeout=STEP_TIMEOUT_SECONDS)
        camera = f'Scene.FindByPath("{FOLIAGE_CAMERA}").Transform'
        views: list[dict[str, Any]] = []
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            start = FOLIAGE_CORNER[0] + FOLIAGE_ORIGIN_MOVE_START
            self.call(client, "script.eval", {"context": "play", "code": (
                f"local transform = {camera}\ntransform.Translation = vector.create({start}, "
                f"transform.Translation.y, transform.Translation.z)")})
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            step = (f"local transform = {camera}\ntransform.Translation = transform.Translation + "
                    f"vector.create({FOLIAGE_ORIGIN_MOVE_STEP}, 0, 0)")
            for _ in range(FOLIAGE_ORIGIN_MOVE_TICKS):
                self.call(client, "script.eval", {"context": "play", "code": step})
                views.append(game_view(self.call(client, "stats.get", {})))
                self.call(client, "play.step", {"ticks": 1, "render": "Every"}, timeout=STEP_TIMEOUT_SECONDS)
                for _ in range(FOLIAGE_ORIGIN_MOVE_READS):
                    views.append(game_view(self.call(client, "stats.get", {})))
        finally:
            self.call(client, "play.stop", {})
            self.call(client, "scene.open", {"path": FOLIAGE_EMPTY_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
        return views

    def foliage_corner(self, client: Any) -> None:
        """foliage/Landfall26kCorner/gpuMs and the origin move's printed rows (module docstring), after foliage_cost
        made FOLIAGE_SCENE; an engine error, or a game view that drew none of the corner's scatter, makes the metric a
        warning, and an origin move that was not observed a warning of its own."""
        try:
            self.call(client, "scene.new", {"path": FOLIAGE_CORNER_SCENE, "template": "Empty",
                                            "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: landfall at the corner",
                                             "ops": landfall_ops(FOLIAGE_CORNER)}, timeout=STEP_TIMEOUT_SECONDS)
            for layer in range(len(FOLIAGE_GRID)):
                self.call(client, "foliage.edit", {"entity": FOLIAGE_ENTITY, "tool": "Fill", "layer": layer},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            # Each run opens its scene, and scene.open refuses the active one: the empty scene leaves both to open.
            self.call(client, "scene.open", {"path": FOLIAGE_EMPTY_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            corner: list[perf.GpuSample] = []
            home: list[perf.GpuSample] = []
            view: dict[str, Any] = {}
            for _ in range(FOLIAGE_CORNER_RUNS):
                samples, view = self.foliage_run(client, FOLIAGE_CORNER_SCENE)
                corner += samples
                samples, _ = self.foliage_run(client, FOLIAGE_SCENE)
                home += samples
            moving = self.origin_move_views(client)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{FOLIAGE_CORNER_METRIC}: {detail}; not captured")
            return
        if not view.get("foliageInstancesVisible"):
            self.warnings.append(f"{FOLIAGE_CORNER_METRIC}: the game view drew none of the corner's "
                                 f"{view.get('foliageInstances', 0)} foliage instances; not captured")
            return
        origin = view.get("renderOrigin")
        detail = (f", at the render origin {origin}; the home runs alternating with it: median "
                  f"{perf.summarize('home', 'ms', [sample.value for sample in home]).median:.3f} ms over "
                  f"{len(home)} samples" if home else f", at the render origin {origin}")
        self.gpu_metric(FOLIAGE_CORNER_METRIC, corner, detail)
        printed = origin_move_lines(moving, FOLIAGE_ORIGIN_MOVE_PASSES, FOLIAGE_ORIGIN_MOVE_SHOWN)
        if printed is None:
            self.warnings.append(f"{FOLIAGE_CORNER_SCENE}: no frame of the camera's {FOLIAGE_ORIGIN_MOVE_TICKS} steps "
                                 f"moved its render origin with its GPU rows reported; the origin move not printed")
            return
        lines, problem = printed
        for line in lines:
            self.console.print(f"  {FOLIAGE_CORNER_SCENE}: {line}")
        if problem is not None:
            self.warnings.append(f"{FOLIAGE_CORNER_SCENE}: the origin move did not keep the cached layers: {problem}")

    def terrain_samples(self, client: Any, eight: dict[str, Any], four: dict[str, Any]) -> tuple[
            list[perf.GpuSample], list[perf.GpuSample], list[perf.GpuSample], dict[str, Any]]:
        """The terrain part's GPU samples of one lockstep session of the open scene (module docstring): after
        LOOK_WARM_UP_TICKS rendered ticks, LOOK_SAMPLES rounds, each two runs of LOOK_SAMPLE_TICKS rendered ticks, the
        play scene's terrain given the Terrain values `eight` before the first run and `four` before the second
        (entity.update of the play scene), so the two sets alternate through one GPU state. Returns the eight-layer
        runs' TERRAIN_SHADOWS_PASSES samples, the eight-layer and the four-layer runs' TERRAIN_LAYERS_PASSES samples,
        and the last eight-layer run's game view."""
        shadows: list[perf.GpuSample] = []
        eights: list[perf.GpuSample] = []
        fours: list[perf.GpuSample] = []
        view: dict[str, Any] = {}
        self.call(client, "play.start", {"lockstep": True})
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            for _ in range(LOOK_SAMPLES):
                for terrain, layers, first in ((eight, eights, True), (four, fours, False)):
                    self.call(client, "entity.update",
                              {"entity": TERRAIN_ENTITY, "target": "play", "components": {"Terrain": terrain}})
                    self.call(client, "play.step", {"ticks": LOOK_SAMPLE_TICKS, "render": "Every"},
                              timeout=STEP_TIMEOUT_SECONDS)
                    run_view = game_view(self.call(client, "stats.get", {}))
                    layered = gpu_sample(run_view, TERRAIN_LAYERS_PASSES, TERRAIN_LAYERS_PASSES)
                    if layered is not None:
                        layers.append(layered)
                    if first:
                        view = run_view
                        shadow = gpu_sample(run_view, TERRAIN_SHADOWS_PASSES, TERRAIN_SHADOWS_PASSES)
                        if shadow is not None:
                            shadows.append(shadow)
        finally:
            self.call(client, "play.stop", {})
        return shadows, eights, fours, view

    def terrain_cost(self, client: Any, project: Path) -> None:
        """terrain/Shadows/gpuMs and terrain/Layers8/gpuCostMs (module docstring) over the island generated in the
        project copy at `project`; an engine error, or a game view that did not draw the terrain's chunks and shadow
        chunks, makes both a warning."""
        both = f"{TERRAIN_SHADOWS_METRIC} and {TERRAIN_LAYERS_METRIC} not captured"
        try:
            heightmap = project / TERRAIN_HEIGHTMAP
            heightmap.parent.mkdir(parents=True, exist_ok=True)
            heightmap.write_bytes(terrain_heightmap())
            self.call(client, "terrain.importHeightmap", {"source": TERRAIN_HEIGHTMAP, "path": TERRAIN_HEIGHTFIELD},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new", {"path": TERRAIN_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: terrain", "ops": terrain_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            for stroke in terrain_paint_strokes():
                self.call(client, "terrain.edit", stroke, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            # The eight layers over the second splat map the strokes made, and the four-layer baseline: the first four
            # layers, none Triplanar, and no second splat map; the play scene alternates them.
            saved = self.call(client, "entity.get", {"entity": TERRAIN_ENTITY, "components": ["Terrain"]})
            splat_map2 = saved.get("entity", {}).get("components", {}).get("Terrain", {}).get("SplatMap2")
            if splat_map2 is None:
                raise ValueError("the paint strokes made no SplatMap2")
            shadows, eight, four, view = self.terrain_samples(
                client, {"Layers": terrain_layers(), "SplatMap2": splat_map2},
                {"Layers": terrain_layers()[:4], "SplatMap2": None})
        except (self.engine_client.EngineError, OSError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{both}: {detail}")
            return
        chunks = int(view.get("terrainChunks", 0))
        shadow_chunks = int(view.get("terrainShadowChunks", 0))
        if not chunks or not shadow_chunks:
            self.warnings.append(f"{both}: the game view drew {chunks} terrain chunks and {shadow_chunks} shadow "
                                 f"chunks")
            return
        self.gpu_metric(TERRAIN_SHADOWS_METRIC, shadows,
                        f", {shadow_chunks} shadow chunks in {view.get('terrainShadowDraws', 0)} draws")
        if not eight or not four:
            self.warnings.append(f"{TERRAIN_LAYERS_METRIC}: the game view reported no GPU times; not captured")
            return
        # The two sets' own medians beside the cost: the rows with the eight layers and with the four.
        eight_ms = statistics.median(sample.value for sample in eight)
        four_ms = statistics.median(sample.value for sample in four)
        self.gpu_metrics.append(GpuMetricSamples(TERRAIN_LAYERS_METRIC, eight, baseline=four,
                                                 detail=f", {chunks} chunks; the rows' medians {eight_ms:.3f} ms with "
                                                        f"eight layers and {four_ms:.3f} ms with four"))

    def decals_samples(self, client: Any) -> tuple[list[perf.GpuSample], list[perf.GpuSample], dict[str, Any]]:
        """The decals part's GPU samples of one lockstep session of the open scene (module docstring): after
        LOOK_WARM_UP_TICKS rendered ticks, LOOK_SAMPLES rounds, each two runs of LOOK_SAMPLE_TICKS rendered ticks, the
        play scene's camera drawing DECALS_LAYERS (the decals and trails) for the first and Default alone for the second
        (entity.update of the play scene), so the two sets alternate through one GPU state. Returns the two sets'
        DECALS_PASSES samples and the last run's game view with the decals."""
        decals: list[perf.GpuSample] = []
        plain: list[perf.GpuSample] = []
        view: dict[str, Any] = {}
        self.call(client, "play.start", {"lockstep": True})
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            for _ in range(LOOK_SAMPLES):
                for layers, samples, first in ((DECALS_LAYERS, decals, True), (["Default"], plain, False)):
                    self.call(client, "entity.update", {"entity": DECALS_CAMERA, "target": "play",
                                                        "components": {"CameraLayers": {"Layers": layers}}})
                    self.call(client, "play.step", {"ticks": LOOK_SAMPLE_TICKS, "render": "Every"},
                              timeout=STEP_TIMEOUT_SECONDS)
                    run_view = game_view(self.call(client, "stats.get", {}))
                    sample = gpu_sample(run_view, DECALS_PASSES)
                    if sample is not None:
                        samples.append(sample)
                    if first:
                        view = run_view
        finally:
            self.call(client, "play.stop", {})
        return decals, plain, view

    def decals_cost(self, client: Any) -> None:
        """decals/Decals1000Trails4/gpuCostMs (module docstring) over the dune generated in the project copy; an engine
        error, or a game view that drew no decal or no trail segment, makes it a warning."""
        try:
            self.call(client, "project.setSettings", {"patch": {"RenderLayers": {"Layers": DECALS_LAYERS}}})
            self.call(client, "asset.create", {"type": "Heightfield", "path": DECALS_HEIGHTFIELD})
            self.call(client, "asset.create", {"type": "Material", "path": DECALS_MATERIAL, "values": {
                "BaseColor": [0.3, 0.24, 0.18, 1], "BaseColorMap": "engine://Textures/SpriteCircle",
                "NormalMap": "engine://Textures/FlatNormal", "Roughness": 0.95}})
            self.call(client, "script.write", {"path": DECALS_PLACER, "source": DECALS_PLACER_SOURCE})
            self.call(client, "script.write", {"path": DECALS_CIRCLER, "source": DECALS_CIRCLER_SOURCE})
            self.call(client, "scene.new", {"path": DECALS_SCENE, "template": "Empty", "discardChanges": True})
            self.call(client, "edit.batch", {"label": "Perf: decals", "ops": decals_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "terrain.edit", decals_dune_stroke(), timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            decals, plain, view = self.decals_samples(client)
        except (self.engine_client.EngineError, OSError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{DECALS_METRIC} not captured: {detail}")
            return
        drawn = int(view.get("decals", 0))
        segments = int(view.get("trailSegments", 0))
        if drawn != DECALS_COUNT or not segments:
            self.warnings.append(f"{DECALS_METRIC} not captured: the game view drew {drawn} of the {DECALS_COUNT} "
                                 f"decals and {segments} trail segments")
            return
        if not decals or not plain:
            self.warnings.append(f"{DECALS_METRIC}: the game view reported no GPU times; not captured")
            return
        decals_ms = statistics.median(sample.value for sample in decals)
        plain_ms = statistics.median(sample.value for sample in plain)
        self.gpu_metrics.append(GpuMetricSamples(
            DECALS_METRIC, decals, baseline=plain,
            detail=f", {drawn} decals ({view.get('droppedDecals', 0)} dropped, {view.get('decalMaterials', 0)} "
                   f"materials) and {segments} trail segments; the rows' medians {decals_ms:.3f} ms with them and "
                   f"{plain_ms:.3f} ms without"))

    def weather_world(self, client: Any, project: Path) -> None:
        """particles/World4096/stepMs (module docstring) over the island generated in the project copy at `project`; an
        engine error, or an emitter that does not hold its 4,096 particles, makes it a warning."""
        playing = False
        try:
            heightmap = project / TERRAIN_HEIGHTMAP
            heightmap.parent.mkdir(parents=True, exist_ok=True)
            heightmap.write_bytes(terrain_heightmap())
            self.call(client, "terrain.importHeightmap",
                      {"source": TERRAIN_HEIGHTMAP, "path": WEATHER_WORLD_HEIGHTFIELD}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new", {"path": WEATHER_WORLD_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch",
                      {"label": "Perf: a ParticleWorld over the island", "ops": weather_world_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            self.call(client, "play.step", {"ticks": WEATHER_WORLD_WARM_UP_TICKS, "render": "None"},
                      timeout=STEP_TIMEOUT_SECONDS)
            counted = self.call(client, "script.eval", {"context": "play", "code": WEATHER_WORLD_COUNT_CODE})
            particles = int(counted["value"])
            metric = perf.summarize(WEATHER_WORLD_METRIC, "ms", self.step_chunks(client, "None"))
        except (self.engine_client.EngineError, OSError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{WEATHER_WORLD_METRIC}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{WEATHER_WORLD_METRIC}: play.stop failed: {error.detail}")
        if particles != WEATHER_WORLD_PARTICLES:
            self.warnings.append(f"{WEATHER_WORLD_METRIC}: the emitter held {particles} particles, not "
                                 f"{WEATHER_WORLD_PARTICLES}; not captured")
            return
        self.metrics.append(metric)
        self.console.print(f"  {WEATHER_WORLD_METRIC}: median {metric.median:.3f} ms per tick")

    def weather_storm(self, client: Any) -> None:
        """weather/Storm/gpuMs (module docstring); an engine error, or a game view that did not draw the drops and the
        splashes, makes it a warning."""
        try:
            self.call(client, "script.write", {"path": WEATHER_DOLLY, "source": WEATHER_DOLLY_SOURCE})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "asset.create", {"type": "Heightfield", "path": WEATHER_STORM_HEIGHTFIELD})
            self.call(client, "scene.new", {"path": WEATHER_STORM_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: the storm's harbour", "ops": storm_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            for stroke in storm_ground_strokes():
                self.call(client, "terrain.edit", stroke, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            samples, view = self.play_samples(client, WEATHER_STORM_PASSES, WEATHER_STORM_PASSES)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{WEATHER_STORM_METRIC}: {detail}; not captured")
            return
        drops = int(view.get("precipitationDrops", 0))
        splashes = int(view.get("precipitationSplashes", 0))
        if not drops or not splashes:
            self.warnings.append(f"{WEATHER_STORM_METRIC}: the game view drew {drops} drops and {splashes} splashes; "
                                 f"not captured")
            return
        self.gpu_metric(WEATHER_STORM_METRIC, samples, f", {drops} drops and {splashes} splashes")

    def lit_samples(self, client: Any) -> tuple[list[perf.GpuSample], list[perf.GpuSample], dict[str, Any]]:
        """particles/Lit/gpuCostMs's GPU samples of one lockstep session of the open scene (module docstring): after
        LOOK_WARM_UP_TICKS rendered ticks, LOOK_SAMPLES rounds, each two runs of LOOK_SAMPLE_TICKS rendered ticks, the
        play scene's four looks set Lit before the first run and Unlit before the second (entity.update of the play
        scene), so the two sets alternate through one GPU state. Returns the Lit runs' and the Unlit runs'
        WEATHER_LIT_PASSES samples, and the last Lit run's game view."""
        lit: list[perf.GpuSample] = []
        unlit: list[perf.GpuSample] = []
        view: dict[str, Any] = {}
        self.call(client, "play.start", {"lockstep": True})
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            for _ in range(LOOK_SAMPLES):
                for lighting, samples in (("Lit", lit), ("Unlit", unlit)):
                    for emitter in WEATHER_LIT_EMITTERS:
                        self.call(client, "entity.update", {"entity": emitter, "target": "play",
                                                            "components": {"ParticleLook": {"Lighting": lighting}}})
                    self.call(client, "play.step", {"ticks": LOOK_SAMPLE_TICKS, "render": "Every"},
                              timeout=STEP_TIMEOUT_SECONDS)
                    run_view = game_view(self.call(client, "stats.get", {}))
                    sample = gpu_sample(run_view, WEATHER_LIT_PASSES, WEATHER_LIT_PASSES)
                    if sample is not None:
                        samples.append(sample)
                    if lighting == "Lit":
                        view = run_view
        finally:
            self.call(client, "play.stop", {})
        return lit, unlit, view

    def lit_particles_cost(self, client: Any) -> None:
        """particles/Lit/gpuCostMs (module docstring); an engine error, or a game view that drew no lit particle, makes
        it a warning."""
        try:
            self.call(client, "scene.new", {"path": WEATHER_LIT_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: four clouds of lit particles", "ops": lit_particles_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            lit, unlit, view = self.lit_samples(client)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{WEATHER_LIT_METRIC}: {detail}; not captured")
            return
        lit_particles = int(view.get("litParticles", 0))
        if not lit_particles:
            self.warnings.append(f"{WEATHER_LIT_METRIC}: the game view drew no lit particle; not captured")
            return
        if not lit or not unlit:
            self.warnings.append(f"{WEATHER_LIT_METRIC}: the game view reported no GPU times; not captured")
            return
        # The two sets' own medians beside the cost: the Particles row with the looks Lit and Unlit.
        lit_ms = statistics.median(sample.value for sample in lit)
        unlit_ms = statistics.median(sample.value for sample in unlit)
        self.gpu_metrics.append(GpuMetricSamples(WEATHER_LIT_METRIC, lit, baseline=unlit,
                                                 detail=f", {lit_particles} lit particles; the row's medians "
                                                        f"{lit_ms:.3f} ms Lit and {unlit_ms:.3f} ms Unlit"))

    def terrain_shadows_400m(self, client: Any, project: Path) -> None:
        """terrain/Shadows400m/gpuMs (module docstring) over the 400 m island generated in the project copy at
        `project`; it prints the game view's terrain chunks, shadow chunks and shadow draws (the record of S05's ratio,
        Docs/Decisions/0086-m64-volumetric-light.md decision 3G). An engine error, or a game view that did not draw the
        island's chunks and shadow chunks, makes it a warning."""
        try:
            heightmap = project / TERRAIN_HEIGHTMAP
            heightmap.parent.mkdir(parents=True, exist_ok=True)
            heights = terrain_heightmap()
            heightmap.write_bytes(heights)
            self.call(client, "terrain.importHeightmap",
                      {"source": TERRAIN_HEIGHTMAP, "path": TERRAIN_SHADOWS_400M_HEIGHTFIELD},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new",
                      {"path": TERRAIN_SHADOWS_400M_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: a 400 m island under a low sun",
                                             "ops": shadows_400m_ops(heights)}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            samples, view = self.play_samples(client, TERRAIN_SHADOWS_400M_PASSES, TERRAIN_SHADOWS_400M_PASSES)
        except (self.engine_client.EngineError, OSError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{TERRAIN_SHADOWS_400M_METRIC}: {detail}; not captured")
            return
        chunks = int(view.get("terrainChunks", 0))
        shadow_chunks = int(view.get("terrainShadowChunks", 0))
        if not chunks or not shadow_chunks:
            self.warnings.append(f"{TERRAIN_SHADOWS_400M_METRIC}: the game view drew {chunks} terrain chunks and "
                                 f"{shadow_chunks} shadow chunks; not captured")
            return
        self.gpu_metric(TERRAIN_SHADOWS_400M_METRIC, samples,
                        f", {shadow_chunks} shadow chunks in {view.get('terrainShadowDraws', 0)} draws against the "
                        f"view's {chunks} chunks")

    def volumetric_samples(self, client: Any) -> tuple[dict[str | None, list[perf.GpuSample]], dict[str, Any]]:
        """The volumetric part's GPU samples of one lockstep session of the open scene (module docstring): after
        LOOK_WARM_UP_TICKS rendered ticks, LOOK_SAMPLES rounds, each a run of LOOK_SAMPLE_TICKS rendered ticks per
        VOLUMETRIC_QUALITIES entry, the play scene's VOLUMETRIC_ENTITY given a VolumetricFog of that quality before it
        (none for None; entity.update of the play scene), so the sets alternate through one GPU state. Returns each
        quality's VOLUMETRIC_PASSES samples (None the baseline's), and the last Medium run's game view."""
        sets: dict[str | None, list[perf.GpuSample]] = {quality: [] for quality in VOLUMETRIC_QUALITIES}
        view: dict[str, Any] = {}
        self.call(client, "play.start", {"lockstep": True})
        try:
            self.call(client, "play.step", {"ticks": LOOK_WARM_UP_TICKS, "render": "Every"},
                      timeout=STEP_TIMEOUT_SECONDS)
            for _ in range(LOOK_SAMPLES):
                for quality in VOLUMETRIC_QUALITIES:
                    samples = sets[quality]
                    update: dict[str, Any] = {"entity": VOLUMETRIC_ENTITY, "target": "play"}
                    if quality is None:
                        update["removeComponents"] = ["VolumetricFog"]
                    else:
                        update["components"] = {"VolumetricFog": {"Quality": quality}}
                    self.call(client, "entity.update", update)
                    self.call(client, "play.step", {"ticks": LOOK_SAMPLE_TICKS, "render": "Every"},
                              timeout=STEP_TIMEOUT_SECONDS)
                    run_view = game_view(self.call(client, "stats.get", {}))
                    sample = gpu_sample(run_view, VOLUMETRIC_PASSES, ("VolumetricFog",) if quality else ())
                    if sample is not None:
                        samples.append(sample)
                    if quality == "Medium":
                        view = run_view
        finally:
            self.call(client, "play.stop", {})
        return sets, view

    def volumetric_cost(self, client: Any) -> None:
        """volumetric/StormMedium/gpuCostMs, volumetric/StormLow/gpuCostMs, volumetric/StormHigh/gpuCostMs and
        volumetric/StormUltra/gpuCostMs (module docstring) over the lighthouse generated in the project copy; an engine
        error, or a game view that drew no volume or no rain, makes all four a warning."""
        both = (f"{VOLUMETRIC_MEDIUM_METRIC}, {VOLUMETRIC_LOW_METRIC}, {VOLUMETRIC_HIGH_METRIC} and "
                f"{VOLUMETRIC_ULTRA_METRIC} not captured")
        try:
            self.call(client, "script.write", {"path": WEATHER_DOLLY, "source": WEATHER_DOLLY_SOURCE})
            self.call(client, "script.write", {"path": VOLUMETRIC_BEAM_SCRIPT, "source": VOLUMETRIC_BEAM_SOURCE})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "asset.create", {"type": "Heightfield", "path": VOLUMETRIC_HEIGHTFIELD})
            self.call(client, "scene.new", {"path": VOLUMETRIC_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: the lighthouse over the storm's harbour",
                                             "ops": lighthouse_ops()}, timeout=STEP_TIMEOUT_SECONDS)
            for stroke in storm_ground_strokes():
                self.call(client, "terrain.edit", stroke, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            sets, view = self.volumetric_samples(client)
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{both}: {detail}")
            return
        froxels = int(view.get("volumetricFroxels", 0))
        drops = int(view.get("precipitationDrops", 0))
        if not froxels or not drops:
            self.warnings.append(f"{both}: the game view lit {froxels} froxels and drew {drops} drops")
            return
        if not all(sets.values()):
            self.warnings.append(f"{both}: the game view reported no GPU times")
            return
        # The sets' own medians beside the costs: the rows at each quality and without the volume.
        baseline = sets[None]
        baseline_ms = statistics.median(sample.value for sample in baseline)
        for metric, quality in ((VOLUMETRIC_MEDIUM_METRIC, "Medium"), (VOLUMETRIC_LOW_METRIC, "Low"),
                                (VOLUMETRIC_HIGH_METRIC, "High"), (VOLUMETRIC_ULTRA_METRIC, "Ultra")):
            quality_ms = statistics.median(sample.value for sample in sets[quality])
            counts = f", {froxels} froxels at Medium and {drops} drops" if quality == "Medium" else ""
            self.gpu_metrics.append(GpuMetricSamples(
                metric, sets[quality], baseline=baseline,
                detail=f"{counts}; the rows' medians {quality_ms:.3f} ms at {quality} and {baseline_ms:.3f} ms "
                       f"without the volume"))

    def set_glossy_tiles(self, client: Any, glossy: int) -> None:
        """Gives the floor's first `glossy` tiles (in ssr_tile_names' order) the glossy material and the rest the
        rough."""
        ops = [{"method": "entity.update",
                "params": {"entity": f"/{name}",
                           "components": {"MeshRenderer": {"Materials": [
                               "Assets/Perf/Glossy.material" if index < glossy else "Assets/Perf/Rough.material"]}}}}
               for index, name in enumerate(ssr_tile_names())]
        self.call(client, "edit.batch", {"label": f"Perf: {glossy} glossy tiles", "ops": ops},
                  timeout=STEP_TIMEOUT_SECONDS)

    def ssr_metric(self, client: Any, name: str) -> None:
        """The SSR row's GPU time of the open floor scene as the metric `name`, with the traced tiles printed."""
        samples, view = self.play_samples(client, ("SSR",))
        self.gpu_metric(name, samples, f", {view.get('ssrTracedTiles', 0)} of {view.get('ssrTiles', 0)} tiles traced")

    @staticmethod
    def gpu_pass_times(stats: dict[str, Any]) -> dict[str, float]:
        """The completed GPU pass times of the game view (the scene view's when the game view has none), by pass."""
        views = [view for view in stats.get("views", []) if isinstance(view, dict) and view.get("gpuAvailable")]
        views.sort(key=lambda view: view.get("name") != "game")
        times: dict[str, float] = {}
        for view in views[:1]:
            for entry in view.get("passes", []):
                if isinstance(entry, dict) and entry.get("gpuAvailable") and entry.get("name") not in times:
                    times[str(entry["name"])] = float(entry.get("gpuMilliseconds", 0.0))
        return times

    def navigation(self, client: Any) -> None:
        """navigation/150Agents/tickMs (module docstring); an engine error makes it a warning."""
        ops = []
        for index in range(NAVIGATION_AGENTS):
            column, row = index % len(NAVIGATION_COLUMNS), index // len(NAVIGATION_COLUMNS)
            fields = {"Agent": "Small" if index % 2 == 0 else "Large", "Speed": 3,
                      "RepathTicks": NAVIGATION_REPATH_TICKS, "Offset": index % NAVIGATION_REPATH_TICKS}
            translation = [NAVIGATION_COLUMNS[column], 0.0, NAVIGATION_ROWS[row]]
            scripts = [{"Script": NAVIGATION_CHASER, "Fields": fields}]
            ops.append({"method": "entity.create",
                        "params": {"name": f"PerfChaser{index:03}",
                                   "components": {"Transform": {"Translation": translation},
                                                  "Script": {"Scripts": scripts}}}})
        playing = False
        try:
            self.call(client, "scene.open", {"path": NAVIGATION_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {"path": NAVIGATION_PERF_SCENE})
            self.call(client, "edit.batch", {"label": "Perf: 150 navigation agents", "ops": ops},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": "None"}, timeout=STEP_TIMEOUT_SECONDS)
            metric = perf.summarize(NAVIGATION_METRIC, "ms", self.step_chunks(client, "None"))
            stuck = int(self.call(client, "script.eval", {"context": "play", "code": NAVIGATION_STUCK_CODE})["value"])
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{NAVIGATION_METRIC}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{NAVIGATION_METRIC}: play.stop failed: {error.detail}")
        if stuck > 0:
            self.warnings.append(f"{NAVIGATION_METRIC}: {stuck} of {NAVIGATION_AGENTS} agents never found a path to "
                                 f"the Warden; not captured")
            return
        self.metrics.append(metric)
        self.console.print(f"  {NAVIGATION_METRIC}: median {metric.median:.3f} ms per tick")

    def navigation_bake(self, client: Any) -> None:
        """navigation/Bake1600m/seconds (module docstring); an engine error makes it a warning."""
        try:
            self.call(client, "scene.new", {"path": NAVIGATION_BAKE_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: a 1.6 km navigation field", "ops": navigation_bake_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            started = time.perf_counter()
            baked = self.call(client, "navigation.bake", {}, timeout=NAVIGATION_BAKE_TIMEOUT_SECONDS)
            seconds = time.perf_counter() - started
        except self.engine_client.EngineError as error:
            self.warnings.append(f"{NAVIGATION_BAKE_METRIC}: {error.method}: {error.detail}; not captured")
            return
        metric = perf.summarize(NAVIGATION_BAKE_METRIC, "s", [seconds])
        self.metrics.append(metric)
        tiles = [int(agent.get("tiles", 0)) for agent in baked.get("agents", []) if isinstance(agent, dict)]
        self.console.print(f"  {NAVIGATION_BAKE_METRIC}: {seconds:.1f} s for {sum(tiles)} tiles")

    def navigation_crowd(self, client: Any) -> None:
        """navigation/Crowd200/tickMs (module docstring); an engine error makes it a warning."""
        playing = False
        crossing = [{"tick": 0, "type": "Action", "name": "MoveY", "value": -1.0}]
        try:
            self.call(client, "scene.open", {"path": NAVIGATION_CROWD_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {"path": NAVIGATION_CROWD_PERF_SCENE})
            self.call(client, "edit.batch", {"label": "Perf: 200 crowd agents", "ops": navigation_crowd_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": "None", "input": crossing},
                      timeout=STEP_TIMEOUT_SECONDS)
            metric = perf.summarize(NAVIGATION_CROWD_METRIC, "ms", self.step_chunks(client, "None"))
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{NAVIGATION_CROWD_METRIC}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{NAVIGATION_CROWD_METRIC}: play.stop failed: {error.detail}")
        self.metrics.append(metric)
        self.console.print(f"  {NAVIGATION_CROWD_METRIC}: median {metric.median:.3f} ms per tick")

    def navigation_town(self, client: Any) -> None:
        """navigation/Town45/switchTickMs (module docstring); an engine error, a bake that left a passage empty, a
        capture with too few switching ticks or a run in which no errand planned again makes it a warning."""
        playing = False
        try:
            self.call(client, "script.write", {"path": NAVIGATION_TOWN_DOORS, "source": NAVIGATION_TOWN_DOORS_SOURCE})
            self.call(client, "scene.new", {"path": NAVIGATION_TOWN_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            for ops in batches(navigation_town_ops()):
                self.call(client, "edit.batch", {"label": "Perf: a town of 45 buildings", "ops": ops},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            baked = self.call(client, "navigation.bake", {}, timeout=NAVIGATION_BAKE_TIMEOUT_SECONDS)
            if baked.get("emptyPassages"):
                raise ValueError(f"the bake left {len(baked['emptyPassages'])} passage(s) empty")
            self.call(client, "scene.save", {})
            self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
            playing = True
            trace = self.call(client, "profiler.capture", {"frames": NAVIGATION_TOWN_PROFILE_FRAMES},
                              timeout=STEP_TIMEOUT_SECONDS)
            replans = int(self.call(client, "script.eval",
                                    {"context": "play", "code": NAVIGATION_TOWN_REPLANS_CODE})["value"])
            switching, other = marked_step_durations_ms(read_trace_events(Path(trace["path"])),
                                                        NAVIGATION_TOWN_MARKER_ZONE)
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{NAVIGATION_TOWN_METRIC}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{NAVIGATION_TOWN_METRIC}: play.stop failed: {error.detail}")
        if len(switching) < NAVIGATION_TOWN_SWITCHES:
            self.warnings.append(f"{NAVIGATION_TOWN_METRIC}: the capture held {len(switching)} switching tick(s), "
                                 f"fewer than {NAVIGATION_TOWN_SWITCHES}; not captured")
            return
        if replans <= 0:
            self.warnings.append(f"{NAVIGATION_TOWN_METRIC}: no errand planned again at a switch; not captured")
            return
        metric = perf.summarize(NAVIGATION_TOWN_METRIC, "ms", switching)
        self.metrics.append(metric)
        plain = f", another tick's {perf.summarize('other', 'ms', other).median:.3f} ms" if other else ""
        self.console.print(f"  {NAVIGATION_TOWN_METRIC}: median {metric.median:.3f} ms over {metric.samples} switching "
                           f"ticks (p95 {metric.p95:.3f} ms){plain}; {replans} errand re-plan(s) since the start")

    def water(self, client: Any) -> None:
        """water/Buoyancy64/tickMs (module docstring); an engine error makes it a warning."""
        ops = water_buoyancy_ops()
        playing = False
        try:
            self.call(client, "scene.new", {"path": WATER_PERF_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: 64 buoyant boats", "ops": ops},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": "None"}, timeout=STEP_TIMEOUT_SECONDS)
            metric = perf.summarize(WATER_BUOYANCY_METRIC, "ms", self.step_chunks(client, "None"))
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{WATER_BUOYANCY_METRIC}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{WATER_BUOYANCY_METRIC}: play.stop failed: {error.detail}")
        self.metrics.append(metric)
        self.console.print(f"  {WATER_BUOYANCY_METRIC}: median {metric.median:.3f} ms per tick")

    def joints(self, client: Any) -> None:
        """joints/Mechanisms/tickMs (module docstring); an engine error makes it a warning."""
        playing = False
        try:
            self.call(client, "scene.open", {"path": JOINTS_SCENE, "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: a clock train", "ops": joints_clock_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": "None"}, timeout=STEP_TIMEOUT_SECONDS)
            metric = perf.summarize(JOINTS_METRIC, "ms", self.step_chunks(client, "None", JOINTS_CHUNKS))
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{JOINTS_METRIC}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{JOINTS_METRIC}: play.stop failed: {error.detail}")
        self.metrics.append(metric)
        self.console.print(f"  {JOINTS_METRIC}: median {metric.median:.3f} ms per tick")

    def rope_ticks(self, client: Any) -> list[float]:
        """In the active rope scene played in real time, once ROPES_WARM_UP_TICKS ticks have run: profiler captures of
        ROPES_PROFILE_FRAMES frames until ROPES_PROFILE_TICKS ticks are sampled (at most ROPES_PROFILE_CAPTURES), each
        tick's ROPES_ZONES summed (rope_tick_sums), in ms. ValueError when the warm-up outlasts ROPES_WARM_UP_SECONDS,
        when the cable does not wrap the ledge on every tick from before the first capture to after the last
        (rope_wrap_failure), or when no tick holds the rope's step."""
        self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
        sums: list[float] = []
        try:
            deadline = time.monotonic() + ROPES_WARM_UP_SECONDS
            while self.call(client, "play.state", {})["tick"] < ROPES_WARM_UP_TICKS:
                if time.monotonic() > deadline:
                    raise ValueError(f"the session ran no {ROPES_WARM_UP_TICKS} ticks in {ROPES_WARM_UP_SECONDS:.0f} s")
                time.sleep(0.25)
            self.call(client, "script.eval", {"context": "play", "code": ROPES_WRAP_RESET_CODE})
            for _ in range(ROPES_PROFILE_CAPTURES):
                trace = self.call(client, "profiler.capture", {"frames": ROPES_PROFILE_FRAMES},
                                  timeout=STEP_TIMEOUT_SECONDS)
                sums.extend(rope_tick_sums(read_trace_events(Path(trace["path"]))))
                if len(sums) >= ROPES_PROFILE_TICKS:
                    break
            counted = self.call(client, "script.eval", {"context": "play", "code": ROPES_WRAP_READ_CODE}).get("value")
            failure = rope_wrap_failure(counted)
            if failure is not None:
                raise ValueError(failure)
        finally:
            self.call(client, "play.stop", {})
        if not sums:
            raise ValueError(f"no tick of the profiler captures holds a {ROPES_STEP_ZONE} zone")
        return sums[:ROPES_PROFILE_TICKS]

    def ropes(self, client: Any) -> None:
        """ropes/Hoist90m/tickMs from the ropes' zones, with the lockstep sessions' difference from the joint scene
        printed beside it (module docstring); an engine error or a capture without the zones makes it a warning."""
        zones: list[float] = []
        rope: list[float] = []
        joint: list[float] = []
        try:
            self.call(client, "script.write", {"path": ROPES_HOVER, "source": ROPES_HOVER_SOURCE})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            for path, roped in ((ROPES_SCENE, True), (ROPES_JOINT_SCENE, False)):
                self.call(client, "scene.new", {"path": path, "template": "Empty", "discardChanges": True},
                          timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "edit.batch", {"label": "Perf: a 90 m hoist", "ops": ropes_ops(roped)},
                          timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            for _ in range(ROPES_PAIRS):
                for path, samples in ((ROPES_SCENE, rope), (ROPES_JOINT_SCENE, joint)):
                    self.call(client, "scene.open", {"path": path, "discardChanges": True},
                              timeout=STEP_TIMEOUT_SECONDS)
                    self.call(client, "play.start", {"lockstep": True}, timeout=STEP_TIMEOUT_SECONDS)
                    try:
                        self.call(client, "play.step", {"ticks": ROPES_WARM_UP_TICKS, "render": "None"},
                                  timeout=STEP_TIMEOUT_SECONDS)
                        samples.extend(self.step_chunks(client, "None"))
                    finally:
                        self.call(client, "play.stop", {})
                    if path == ROPES_SCENE:
                        zones.extend(self.rope_ticks(client))
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{ROPES_METRIC}: {detail}; not captured")
            return
        self.cpu_metric(ROPES_METRIC, zones, f"of the ropes' zones per tick ({len(zones)} ticks of {ROPES_PAIRS} "
                        f"real-time sessions)")
        baseline = perf.summarize("baseline", "ms", joint).median
        difference = perf.summarize("difference", "ms", cost_samples(rope, joint)).median
        self.console.print(f"    the cross-check: a lockstep tick {difference:.3f} ms over the joint scene's "
                           f"{baseline:.3f} ms ({ROPES_PAIRS} sessions of each)")

    def audio_zones(self, client: Any, code: str | None) -> list[float]:
        """The durations, in ms, of the AUDIO_PULL_ZONE zones of an AUDIO_PROFILE_FRAMES-frame profiler capture of the
        active scene's session played in real time, `code` evaluated in it first (ValueError for a trace without
        one)."""
        self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
        try:
            if code is not None:
                self.call(client, "script.eval", {"context": "play", "code": code})
            trace = self.call(client, "profiler.capture", {"frames": AUDIO_PROFILE_FRAMES},
                              timeout=STEP_TIMEOUT_SECONDS)
        finally:
            self.call(client, "play.stop", {})
        return zone_durations_ms(Path(trace["path"]), AUDIO_PULL_ZONE, "cpu")

    def audio(self, client: Any) -> None:
        """audio/Voices64/pullMs and audio/Effects64/pullCostMs (module docstring); an engine error or a trace without
        the zone makes them warnings."""
        try:
            self.call(client, "asset.create", {"type": "SoundEffect", "path": AUDIO_CLIP, "values": AUDIO_CLIP_VALUES})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            samples: list[list[float]] = []
            for path, effects, code in ((AUDIO_SCENE, False, None), (AUDIO_EFFECTS_SCENE, True, AUDIO_FILTER_CODE)):
                self.call(client, "scene.new", {"path": path, "template": "Empty", "discardChanges": True},
                          timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "edit.batch", {"label": "Perf: 64 voices", "ops": audio_ops(effects)},
                          timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "scene.save", {})
                samples.append(self.audio_zones(client, code))
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{AUDIO_VOICES_METRIC}, {AUDIO_EFFECTS_METRIC}: {detail}; not captured")
            return
        voices, effects = samples
        where = f"per pull of {AUDIO_VOICES} voices"
        self.cpu_metric(AUDIO_VOICES_METRIC, voices, where)
        self.cpu_metric(AUDIO_EFFECTS_METRIC, cost_samples(effects, voices),
                        f"{where}: every effect's cost over the baseline's median")
        self.audio_town(client)

    def audio_town(self, client: Any) -> None:
        """audio/Occlusion40/updateMs and audio/Audibility25/tickMs (module docstring): the town with the copy's
        occlusion on, its zones in real time, then its lockstep ticks with and without the walker's queries
        interleaved, the queries' metric the walker's in-script call time per tick, with the play.step time per tick
        less the chunks without them printed as a cross-check; an engine error, a trace without the zone or a chunk
        whose timed ticks are not its tick count makes them warnings, and the switch goes off again whatever
        happens."""
        names = f"{AUDIO_OCCLUSION_METRIC}, {AUDIO_AUDIBILITY_METRIC}"
        playing = False
        try:
            self.call(client, "script.write", {"path": AUDIO_TOWN_WALKER, "source": AUDIO_TOWN_WALKER_SOURCE})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "project.setSettings", {"patch": {"Audio": {"Occlusion": {"Enabled": True}}}})
            self.call(client, "scene.new", {"path": AUDIO_TOWN_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch", {"label": "Perf: a town of 45 buildings", "ops": audio_town_ops()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
            try:
                trace = self.call(client, "profiler.capture", {"frames": AUDIO_PROFILE_FRAMES},
                                  timeout=STEP_TIMEOUT_SECONDS)
            finally:
                self.call(client, "play.stop", {})
            updates = zone_durations_ms(Path(trace["path"]), AUDIO_OCCLUSION_ZONE, "cpu")
            if not updates:
                raise ValueError(f"the trace holds no {AUDIO_OCCLUSION_ZONE} zone")
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": "None"}, timeout=STEP_TIMEOUT_SECONDS)
            timed: list[float] = []
            with_queries: list[float] = []
            without: list[float] = []
            for _ in range(SCENE_CHUNKS):
                for queries, steps in ((AUDIO_TOWN_QUERIES, with_queries), (0, without)):
                    code = AUDIO_TOWN_QUERIES_CODE.format(queries=queries)
                    self.call(client, "script.eval", {"context": "play", "code": code})
                    started = time.perf_counter()
                    result = self.call(client, "play.step", {"ticks": SCENE_CHUNK_TICKS, "render": "None"},
                                       timeout=STEP_TIMEOUT_SECONDS)
                    elapsed = time.perf_counter() - started
                    ticks = int(result.get("ticks", 0))
                    if ticks <= 0:
                        raise ValueError("play.step ran no tick (the session stopped)")
                    steps.append(elapsed * 1000.0 / ticks)
                    read = self.call(client, "script.eval", {"context": "play", "code": AUDIO_TOWN_READ_CODE})
                    read = read.get("value")
                    if not isinstance(read, dict):
                        raise ValueError("the town's walker reported no call time")
                    calls = int(read.get("Calls", -1))
                    if calls != (ticks if queries > 0 else 0):
                        raise ValueError(f"the walker timed its {queries} queries in {calls} of {ticks} ticks")
                    if queries > 0:
                        timed.append(float(read.get("Seconds", 0.0)) * 1000.0 / ticks)
        except (self.engine_client.EngineError, ValueError, KeyError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{names}: {detail}; not captured")
            return
        finally:
            try:
                if playing:
                    self.call(client, "play.stop", {})
                self.call(client, "project.setSettings", {"patch": {"Audio": {"Occlusion": {"Enabled": False}}}})
            except self.engine_client.EngineError as error:
                self.warnings.append(f"{names}: restoring the copy failed: {error.detail}")
        self.cpu_metric(AUDIO_OCCLUSION_METRIC, updates, f"per frame of {AUDIO_TOWN_VOICES} occluded voices")
        baseline = statistics.median(without)
        stepped = statistics.median(with_queries) - baseline
        self.cpu_metric(AUDIO_AUDIBILITY_METRIC, timed,
                        f"per tick in {AUDIO_TOWN_QUERIES} Audio.GetAudibility calls (play.step cross-check: "
                        f"{stepped:.3f} ms over the town without them, {baseline:.3f} ms)")

    def animation(self, client: Any) -> None:
        """animation/IkCharacters100/tickMs and animation/Characters100/tickMs, with the difference and the solving
        pass's zone printed (module docstring); an engine error makes the metric it stopped a warning, and a profiler
        capture that fails or holds no zone a warning of its own, which costs no metric."""
        measured: dict[str, float] = {}
        name = ANIMATION_IK_METRIC
        try:
            self.call(client, "script.write", {"path": ANIMATION_LURE, "source": ANIMATION_LURE_SOURCE})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            for name, path, solving in ((ANIMATION_IK_METRIC, ANIMATION_IK_SCENE, True),
                                        (ANIMATION_PLAIN_METRIC, ANIMATION_PLAIN_SCENE, False)):
                self.call(client, "scene.new", {"path": path, "template": "Empty", "discardChanges": True},
                          timeout=STEP_TIMEOUT_SECONDS)
                for index, ops in enumerate(batches(animation_ops(solving))):
                    self.call(client, "edit.batch", {"label": f"Perf: 100 walking rigs {index + 1}", "ops": ops},
                              timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "play.start", {"lockstep": True}, timeout=STEP_TIMEOUT_SECONDS)
                try:
                    self.call(client, "play.step", {"ticks": WARM_UP_TICKS, "render": "None"},
                              timeout=STEP_TIMEOUT_SECONDS)
                    metric = perf.summarize(name, "ms", self.step_chunks(client, "None"))
                finally:
                    self.call(client, "play.stop", {})
                self.metrics.append(metric)
                measured[name] = metric.median
                self.console.print(f"  {name}: median {metric.median:.3f} ms per tick")
                if solving:
                    self.animation_zone(client)
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{name}: {detail}; not captured")
            return
        if len(measured) == 2:
            difference = measured[ANIMATION_IK_METRIC] - measured[ANIMATION_PLAIN_METRIC]
            self.console.print(f"  the AnimatorIks of 100 characters: {difference:.3f} ms per tick")

    def animation_zone(self, client: Any) -> None:
        """Prints the median of the solving pass's profiler zone over a capture of the IK scene's running session; a
        capture that fails or holds no zone is a warning of its own."""
        try:
            self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
            try:
                trace = self.call(client, "profiler.capture", {"frames": ANIMATION_PROFILE_FRAMES},
                                  timeout=STEP_TIMEOUT_SECONDS)
            finally:
                self.call(client, "play.stop", {})
            zones = zone_durations_ms(Path(trace["path"]), ANIMATION_PASS_ZONE)
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{ANIMATION_PASS_ZONE}: {detail}; not printed")
            return
        zone = perf.summarize(ANIMATION_PASS_ZONE, "ms", zones)
        self.console.print(f"  {ANIMATION_PASS_ZONE}: median {zone.median:.3f} ms over {len(zones)} passes")

    def sub_scenes(self, client: Any) -> None:
        """subScenes/Activate1500/tickMs and subScenes/Unload1500/tickMs, with decision 3N's rows and the Scene view's
        frame with the world context off and on (module docstring); an engine error or a capture with too few ticks
        makes it a warning."""
        try:
            for path, source in ((SUB_SCENES_CYCLER, SUB_SCENES_CYCLER_SOURCE),
                                 (SUB_SCENES_ISLANDER, SUB_SCENES_ISLANDER_SOURCE),
                                 (SUB_SCENES_MOVER, SUB_SCENES_MOVER_SOURCE)):
                self.call(client, "script.write", {"path": path, "source": source})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new", {"path": SUB_SCENES_ISLAND, "template": "Empty", "discardChanges": True})
            for index, ops in enumerate(batches(sub_scenes_island_ops())):
                self.call(client, "edit.batch", {"label": f"Perf: the island {index + 1}", "ops": ops},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new", {"path": SUB_SCENES_WORLD, "template": "Empty", "discardChanges": True})
            for index, ops in enumerate(batches(sub_scenes_world_ops())):
                self.call(client, "edit.batch", {"label": f"Perf: the world {index + 1}", "ops": ops},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            context: dict[str, tuple[float, float]] = {}
            for name, world in (("off", ""), ("on", SUB_SCENES_WORLD)):
                self.call(client, "viewport.setOptions", {"worldContext": world})
                trace = self.call(client, "profiler.capture", {"frames": SUB_SCENES_CONTEXT_FRAMES},
                                  timeout=STEP_TIMEOUT_SECONDS)
                context[name] = frame_medians(read_trace_events(Path(trace["path"])), SUB_SCENES_FRAME_LOOP_ZONE,
                                              EXTRACTION_ZONE)
            self.call(client, "viewport.setOptions", {"worldContext": ""})
            self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
            try:
                trace = self.call(client, "profiler.capture", {"frames": SUB_SCENES_PROFILE_FRAMES},
                                  timeout=STEP_TIMEOUT_SECONDS)
            finally:
                self.call(client, "play.stop", {})
            events = read_trace_events(Path(trace["path"]))
        except (self.engine_client.EngineError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{SUB_SCENES_ACTIVATE_METRIC}: {detail}; not captured")
            return
        self.console.print(f"  the Scene view with the world context off and on: a frame (FrameLoop::RunFrame) median "
                           f"{context['off'][0]:.3f} and {context['on'][0]:.3f} ms, its extraction (the "
                           f"ExtractRenderSnapshot zones in it, every view's and the context scenes') median "
                           f"{context['off'][1]:.3f} and {context['on'][1]:.3f} ms")
        activations = sub_scene_ticks(events, SUB_SCENES_PLACE_ZONE)
        unloads = sub_scene_ticks(events, SUB_SCENES_UNLOAD_ZONE)
        if len(activations) < SUB_SCENES_CYCLES or len(unloads) < SUB_SCENES_CYCLES:
            self.warnings.append(f"{SUB_SCENES_ACTIVATE_METRIC}: the capture held {len(activations)} activations and "
                                 f"{len(unloads)} unloads, fewer than {SUB_SCENES_CYCLES}; not captured")
            return
        activate = perf.summarize(SUB_SCENES_ACTIVATE_METRIC, "ms", [tick["tickMs"] for tick in activations])
        unload = perf.summarize(SUB_SCENES_UNLOAD_METRIC, "ms", [tick["tickMs"] for tick in unloads])
        self.metrics += [activate, unload]
        self.console.print(f"  {SUB_SCENES_ACTIVATE_METRIC}: median {activate.median:.3f} ms over {activate.samples} "
                           f"activations (p95 {activate.p95:.3f} ms); {SUB_SCENES_UNLOAD_METRIC}: median "
                           f"{unload.median:.3f} ms over {unload.samples} unloads")

        def share(label: str, values: list[float], indent: str) -> None:
            summary = perf.summarize(label, "ms", values)
            percent = 100.0 * summary.median / activate.median if activate.median > 0 else 0.0
            self.console.print(f"{indent}{label}: median {summary.median:.3f} ms of the activation tick "
                               f"({percent:.1f} %)")

        def summed(tick: dict[str, float], zones: tuple[str, ...]) -> float:
            return sum(tick.get(zone, 0.0) for zone in zones)

        self.console.print("    its parts, each without the canonical copies nested in it:")
        for label, zones in SUB_SCENES_PARTS:
            share(label, [summed(tick, zones) for tick in activations], "      ")
            if zones == (SUB_SCENES_PHASE_ZONE,):
                for inner, inner_zones in SUB_SCENES_PHASE_PARTS:
                    share(inner, [summed(tick, inner_zones) for tick in activations], "        ")
        share("the canonical copies", [tick[SUB_SCENES_CANONICAL_ZONE] for tick in activations], "      ")
        share("the rest of the tick", [sub_scene_rest_ms(tick) for tick in activations], "      ")
        self.console.print("    decision 3N's rows:")
        for label, zones in SUB_SCENES_ROWS:
            share(label, [summed(tick, zones) for tick in activations], "      ")
        preparations = sub_scene_ticks(events, SUB_SCENES_PREPARE_ZONE)
        if preparations:
            prepared = perf.summarize("the preparation's tick", "ms", [tick["tickMs"] for tick in preparations])
            preparation = perf.summarize("the preparation", "ms",
                                         [tick[SUB_SCENES_PREPARE_ZONE] for tick in preparations])
            self.console.print(f"  the preparation's tick: median {prepared.median:.3f} ms over {prepared.samples} "
                               f"preparations (p95 {prepared.p95:.3f} ms), the preparation ({SUB_SCENES_PREPARE_ZONE}) "
                               f"median {preparation.median:.3f} ms of it")
        else:
            self.console.print(f"  the capture holds no {SUB_SCENES_PREPARE_ZONE} zone")
        others = sub_scene_ticks(events, None)
        if others:
            other = perf.summarize("a tick of the world", "ms", [tick["tickMs"] for tick in others])
            self.console.print(f"  a tick without a preparation, an activation or an unload: median "
                               f"{other.median:.3f} ms over {other.samples} ticks")

    def sub_scenes_terrain(self, client: Any, project: Path) -> None:
        """subScenes/ActivateTerrain/tickMs and subScenes/PrepareTerrain/ms over the terrain island generated in the
        project copy at `project` (module docstring); an engine error or a capture with too few activations or
        preparations makes it a warning."""
        try:
            heightmap = project / TERRAIN_HEIGHTMAP
            heightmap.parent.mkdir(parents=True, exist_ok=True)
            heights = terrain_heightmap()
            heightmap.write_bytes(heights)
            self.call(client, "terrain.importHeightmap",
                      {"source": TERRAIN_HEIGHTMAP, "path": SUB_SCENES_TERRAIN_HEIGHTFIELD},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "script.write", {"path": SUB_SCENES_TERRAIN_CYCLER,
                                               "source": SUB_SCENES_TERRAIN_CYCLER_SOURCE})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new",
                      {"path": SUB_SCENES_TERRAIN_ISLAND, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "edit.batch",
                      {"label": "Perf: the terrain island", "ops": sub_scenes_terrain_island_ops(heights)},
                      timeout=STEP_TIMEOUT_SECONDS)
            for layer in (0, 1):
                self.call(client, "foliage.edit", {"entity": "/IslandRoot/Terrain", "tool": "Fill", "layer": layer},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new",
                      {"path": SUB_SCENES_TERRAIN_WORLD, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            for index, ops in enumerate(batches(sub_scenes_world_ops(SUB_SCENES_TERRAIN_ISLAND,
                                                                     SUB_SCENES_TERRAIN_ACTIVATION_DELAY_TICKS,
                                                                     SUB_SCENES_TERRAIN_CYCLER))):
                self.call(client, "edit.batch", {"label": f"Perf: the terrain world {index + 1}", "ops": ops},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
            try:
                trace = self.call(client, "profiler.capture", {"frames": SUB_SCENES_TERRAIN_PROFILE_FRAMES},
                                  timeout=STEP_TIMEOUT_SECONDS)
            finally:
                self.call(client, "play.stop", {})
            events = read_trace_events(Path(trace["path"]))
        except (self.engine_client.EngineError, OSError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"{SUB_SCENES_TERRAIN_ACTIVATE_METRIC}: {detail}; not captured")
            return
        activations = sub_scene_ticks(events, SUB_SCENES_PLACE_ZONE)
        preparations = preparation_milliseconds(events)
        if len(activations) < SUB_SCENES_TERRAIN_CYCLES or len(preparations) < SUB_SCENES_TERRAIN_CYCLES:
            self.warnings.append(f"{SUB_SCENES_TERRAIN_ACTIVATE_METRIC}: the capture held {len(activations)} "
                                 f"activations and {len(preparations)} completed preparations, fewer than "
                                 f"{SUB_SCENES_TERRAIN_CYCLES}; not captured")
            return
        activate = perf.summarize(SUB_SCENES_TERRAIN_ACTIVATE_METRIC, "ms", [tick["tickMs"] for tick in activations])
        prepare = perf.summarize(SUB_SCENES_TERRAIN_PREPARE_METRIC, "ms", preparations)
        self.metrics += [activate, prepare]
        self.console.print(f"  {SUB_SCENES_TERRAIN_ACTIVATE_METRIC}: median {activate.median:.3f} ms over "
                           f"{activate.samples} activations (p95 {activate.p95:.3f} ms); "
                           f"{SUB_SCENES_TERRAIN_PREPARE_METRIC}: median {prepare.median:.3f} ms over "
                           f"{prepare.samples} preparations (p95 {prepare.p95:.3f} ms)")
        self.console.print("    its parts, each without the canonical copies nested in it:")
        for label, zones in (*SUB_SCENES_PARTS, *SUB_SCENES_PHASE_PARTS, *SUB_SCENES_ROWS):
            summary = perf.summarize(label, "ms", [sum(tick.get(zone, 0.0) for zone in zones) for tick in activations])
            percent = 100.0 * summary.median / activate.median if activate.median > 0 else 0.0
            self.console.print(f"      {label}: median {summary.median:.3f} ms of the activation tick "
                               f"({percent:.1f} %)")

    def sub_scenes_swap(self, client: Any) -> None:
        """The swap world and its crossing variant (module docstring; ADR 0090 decisions 3H and 3I): each played in
        real time under a profiler.capture of SWAP_PROFILE_FRAMES frames, printing, for its activations and its unloads,
        the median and the largest of each window's largest frame (swap_windows) with that frame's zones' medians, and
        the windows whose record buffer grew. An engine error or a capture with fewer than SWAP_CYCLES activations or
        unloads makes it a warning."""
        try:
            self.call(client, "asset.create", {"type": "Heightfield", "path": SWAP_HEIGHTFIELD})
            for index in range(SWAP_PROP_MATERIALS):
                self.call(client, "asset.create", {"type": "Material", "path": swap_prop_material(index),
                                                   "values": {"Roughness": round(0.2 + index / 100.0, 3)}})
            self.call(client, "script.write", {"path": SWAP_CYCLER, "source": SWAP_CYCLER_SOURCE})
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            instances = ""
            for path, ops, layers in ((SWAP_SPIRE, swap_spire_ops(), 2),
                                      (SWAP_ISLAND, swap_island_ops(), len(FOLIAGE_GRID))):
                self.call(client, "scene.new", {"path": path, "template": "Empty", "discardChanges": True},
                          timeout=STEP_TIMEOUT_SECONDS)
                for index, batch in enumerate(batches(ops)):
                    self.call(client, "edit.batch", {"label": f"Perf: {path} {index + 1}", "ops": batch},
                              timeout=STEP_TIMEOUT_SECONDS)
                for layer in range(layers):
                    self.call(client, "foliage.edit", {"entity": SWAP_TERRAIN, "tool": "Fill", "layer": layer},
                              timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
                terrain = self.call(client, "entity.get", {"entity": SWAP_TERRAIN})["entity"]["components"]
                instances = str(terrain["Foliage"]["Instances"])
            self.call(client, "project.refreshAssets", {}, timeout=STEP_TIMEOUT_SECONDS)
            captures: dict[str, list[dict[str, Any]]] = {}
            for name, path, crossing in (("swap", SWAP_WORLD, False), ("crossing", SWAP_CROSSING_WORLD, True)):
                self.call(client, "scene.new", {"path": path, "template": "Empty", "discardChanges": True},
                          timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "edit.batch", {"label": f"Perf: the {name} world",
                                                 "ops": swap_world_ops(instances, crossing)},
                          timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "scene.save", {}, timeout=STEP_TIMEOUT_SECONDS)
                self.call(client, "play.start", {"lockstep": False}, timeout=STEP_TIMEOUT_SECONDS)
                try:
                    trace = self.call(client, "profiler.capture", {"frames": SWAP_PROFILE_FRAMES},
                                      timeout=STEP_TIMEOUT_SECONDS)
                finally:
                    self.call(client, "play.stop", {})
                # A ring that wrapped dropped the oldest zones: a window could lose its frame's nested zones.
                lost = int(trace.get("droppedZones", 0))
                if lost > 0:
                    self.warnings.append(f"the {name} world: the capture dropped {lost} zones; not measured")
                    continue
                captures[name] = read_trace_events(Path(trace["path"]))
        except (self.engine_client.EngineError, KeyError, ValueError) as error:
            detail = (f"{error.method}: {error.detail}" if isinstance(error, self.engine_client.EngineError)
                      else str(error))
            self.warnings.append(f"the swap world: {detail}; not measured")
            return
        for name, events in captures.items():
            for label, marker in (("activation", SUB_SCENES_PLACE_ZONE), ("unload", SUB_SCENES_UNLOAD_ZONE)):
                windows, dropped = swap_windows(events, marker)
                if dropped > 0:
                    self.warnings.append(f"the {name} world: {dropped} {label} windows' frame held no texture view "
                                         f"render ({SWAP_CHILD_ZONE}); dropped")
                if len(windows) < SWAP_CYCLES:
                    self.warnings.append(f"the {name} world: the capture held {len(windows)} {label} windows, fewer "
                                         f"than {SWAP_CYCLES}; not measured")
                    continue
                metric = {("swap", "activation"): SWAP_FRAMES_METRIC, ("swap", "unload"): UNLOAD_FRAMES_METRIC}.get(
                    (name, label), f"{name} {label}")
                frame = perf.summarize(metric, "ms", [window["frameMs"] for window in windows])
                if name == "swap":
                    self.metrics.append(frame)
                grown = sum(1 for window in windows if window["growths"] > 0.0)
                reset = sum(1 for window in windows if window["resets"] > 0.0)
                checked = sum(1 for window in windows if window["editorChecks"] > 0.0)
                largest = max(window["frameMs"] for window in windows)
                self.console.print(f"  the {name} world's {label} windows ({metric}): the largest frame median "
                                   f"{frame.median:.3f} ms, largest {largest:.3f} ms over {len(windows)} windows "
                                   f"({dropped} dropped; {checked} with the editor's script check, left out of its "
                                   f"frame; {grown} with a record buffer growth, {reset} with a key-table "
                                   f"reset; the largest frame's place in its window "
                                   f"{[int(window['frame']) for window in windows]}); its zones' medians (largest):")
                stages = sorted({key for window in windows for key in window if key.startswith(SWAP_STAGE_PREFIX)})
                children = (f"child {zone}" for zone in SWAP_ZONES if zone != SWAP_CHILD_ZONE)
                for zone in (*stages, *SWAP_ZONES, *children):
                    values = [window.get(zone, 0.0) for window in windows]
                    summary = perf.summarize(zone, "ms", values)
                    self.console.print(f"      {zone}: {summary.median:.3f} ms ({max(values):.3f} ms)")
                worst = max(windows, key=lambda window: window["frameMs"])
                longest = sorted(((key.removeprefix("zone "), value) for key, value in worst.items()
                                  if key.startswith("zone ")), key=lambda item: -item[1])[:SWAP_LONGEST_ZONES]
                self.console.print(f"    the largest window's frame ({worst['frameMs']:.3f} ms), its longest zones: "
                                   + ", ".join(f"{name} {value:.3f} ms" for name, value in longest))

    def replay(self, client: Any) -> None:
        """replay/Determinism/tickMs (module docstring). input.replay leaves its play session paused where the replay
        ended, and a later part's play.start (the water part's) is refused while a session is active, so the part ends
        it with play.stop; a failed stop is a warning only after a replay ran (a replay that failed early started
        none)."""
        samples: list[float] = []
        try:
            for _ in range(REPLAY_RUNS):
                started = time.perf_counter()
                try:
                    result = self.call(client, "input.replay", {"path": DETERMINISM_REPLAY},
                                       timeout=STEP_TIMEOUT_SECONDS)
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"replay {DETERMINISM_REPLAY}: {error.detail}; its numbers are not captured")
                    return
                elapsed = time.perf_counter() - started
                ticks = int(result.get("finalTick", 0))
                if ticks <= 0:
                    self.warnings.append(f"replay {DETERMINISM_REPLAY} ran no tick; its numbers are not captured")
                    return
                samples.append(elapsed * 1000.0 / ticks)
        finally:
            try:
                self.call(client, "play.stop", {})
            except self.engine_client.EngineError as error:
                if samples:
                    self.warnings.append(f"replay {DETERMINISM_REPLAY}: play.stop failed: {error.detail}")
        metric = perf.summarize("replay/Determinism/tickMs", "ms", samples)
        self.metrics.append(metric)
        self.console.print(f"  replay/Determinism/tickMs: median {metric.median:.3f} ms per tick")

    def fingerprint(self, client: Any) -> None:
        """fingerprint/Town275/tickMs and fingerprint/Lens12/tickMs (module docstring): the town written into the copy,
        then SCENE_CHUNKS rounds of one chunk in each FINGERPRINT_MODES mode, each metric its mode's in-script call time
        per tick, with the play.step time per tick less the None chunks' median printed as a cross-check; an engine
        error, or a chunk whose call count is not its tick count, makes both a warning."""
        metrics = (FINGERPRINT_TOWN_METRIC, FINGERPRINT_LENS_METRIC)
        playing = False
        samples: dict[str, list[float]] = {mode: [] for mode in FINGERPRINT_MODES}
        steps: dict[str, list[float]] = {mode: [] for mode in FINGERPRINT_MODES}
        try:
            self.call(client, "script.write", {"path": FINGERPRINT_SCRIPT, "source": fingerprint_source()},
                      timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.new", {"path": FINGERPRINT_SCENE, "template": "Empty", "discardChanges": True},
                      timeout=STEP_TIMEOUT_SECONDS)
            for batch in fingerprint_town_batches():
                self.call(client, "edit.batch", {"label": "Perf: the fingerprint town", "ops": batch},
                          timeout=STEP_TIMEOUT_SECONDS)
            self.call(client, "scene.save", {})
            self.call(client, "play.start", {"lockstep": True})
            playing = True
            self.call(client, "play.step", {"ticks": FINGERPRINT_WARM_UP_TICKS, "render": "None"},
                      timeout=STEP_TIMEOUT_SECONDS)
            for _ in range(SCENE_CHUNKS):
                for mode in FINGERPRINT_MODES:
                    start_code = FINGERPRINT_MODE_CODE.format(mode=mode)
                    self.call(client, "script.eval", {"context": "play", "code": start_code})
                    started = time.perf_counter()
                    result = self.call(client, "play.step", {"ticks": SCENE_CHUNK_TICKS, "render": "None"},
                                       timeout=STEP_TIMEOUT_SECONDS)
                    elapsed = time.perf_counter() - started
                    ticks = int(result.get("ticks", 0))
                    if ticks <= 0:
                        raise ValueError("play.step ran no tick (the session stopped)")
                    steps[mode].append(elapsed * 1000.0 / ticks)
                    timed = self.call(client, "script.eval", {"context": "play", "code": FINGERPRINT_READ_CODE})
                    timed = timed.get("value")
                    if not isinstance(timed, dict):
                        raise ValueError("the town's script reported no call time")
                    calls = int(timed.get("Calls", -1))
                    if calls != (0 if mode == "None" else ticks):
                        raise ValueError(f"the {mode} chunk called Scene.GetFingerprints {calls} times in "
                                         f"{ticks} ticks")
                    samples[mode].append(float(timed.get("Seconds", 0.0)) * 1000.0 / ticks)
        except (self.engine_client.EngineError, ValueError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            for name in metrics:
                self.warnings.append(f"{name}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{FINGERPRINT_TOWN_METRIC}: play.stop failed: {error.detail}")
        baseline = statistics.median(steps["None"])
        for name, mode in zip(metrics, FINGERPRINT_MODES[1:]):
            metric = perf.summarize(name, "ms", samples[mode])
            self.metrics.append(metric)
            stepped = statistics.median(steps[mode]) - baseline
            self.console.print(f"  {name}: median {metric.median:.3f} ms per tick in the call (play.step cross-check: "
                               f"{stepped:.3f} ms over the town without the call, {baseline:.3f} ms)")

    def town_recording(self, client: Any, project: Path) -> None:
        """replay/Town35MinExact/MiB (module docstring): the fingerprint town the fingerprint method saved, recorded
        with divergence "Exact" for TOWN_RECORDING_TICKS ticks and stopped into the copy; the file's size. An engine
        error, a step that ran short or a file that does not read makes it a warning."""
        playing = False
        try:
            self.call(client, "input.record", {"action": "Start", "scene": FINGERPRINT_SCENE, "divergence": "Exact"},
                      timeout=STEP_TIMEOUT_SECONDS)
            playing = True
            started = time.perf_counter()
            remaining = TOWN_RECORDING_TICKS
            while remaining > 0:
                ticks = min(remaining, TOWN_RECORDING_STEP_TICKS)
                result = self.call(client, "play.step", {"ticks": ticks, "render": "None"},
                                   timeout=TOWN_RECORDING_TIMEOUT_SECONDS)
                if int(result.get("ticks", 0)) != ticks:
                    raise ValueError(f"play.step ran {result.get('ticks', 0)} of {ticks} ticks (the session stopped)")
                remaining -= ticks
            recorded = time.perf_counter() - started
            started = time.perf_counter()
            self.call(client, "input.record", {"action": "Stop", "path": TOWN_RECORDING_REPLAY},
                      timeout=TOWN_RECORDING_TIMEOUT_SECONDS)
            verified = time.perf_counter() - started
            written = project / TOWN_RECORDING_REPLAY
            size = written.stat().st_size
            document = json.loads(written.read_bytes())
            blobs = [base64.b64decode(item["Changes"]) for item in document["Checkpoints"] if item.get("Changes")]
            if document.get("FinalChanges"):
                blobs.append(base64.b64decode(document["FinalChanges"]))
            if len(blobs) < 2:
                raise ValueError(f"{TOWN_RECORDING_REPLAY} holds {len(blobs)} divergence table(s)")
            changed = statistics.median(divergence_set_count(blob) for blob in blobs[1:])
        except (self.engine_client.EngineError, ValueError, OSError, KeyError) as error:
            engine_error = isinstance(error, self.engine_client.EngineError)
            detail = f"{error.method}: {error.detail}" if engine_error else str(error)
            self.warnings.append(f"{TOWN_RECORDING_METRIC}: {detail}; not captured")
            return
        finally:
            if playing:
                try:
                    self.call(client, "play.stop", {})
                except self.engine_client.EngineError as error:
                    self.warnings.append(f"{TOWN_RECORDING_METRIC}: play.stop failed: {error.detail}")
        metric = perf.summarize(TOWN_RECORDING_METRIC, "MiB", [size / (1024.0 * 1024.0)])
        self.metrics.append(metric)
        self.console.print(f"  {TOWN_RECORDING_METRIC}: {metric.median:.3f} MiB ({len(blobs)} tables, "
                           f"{sum(len(blob) for blob in blobs) / (1024.0 * 1024.0):.3f} MiB decoded, a median "
                           f"{changed:.0f} entities set a checkpoint; recorded in {recorded:.1f} s, verified in "
                           f"{verified:.1f} s)")


def divergence_set_count(blob: bytes) -> int:
    """The set entries of an exact divergence blob (Asset/ReplayDivergence.h): its varint after the world parts."""
    offset = 1 + 8 * blob[0]
    value = 0
    for shift in range(0, 35, 7):
        byte = blob[offset]
        offset += 1
        value |= (byte & 0x7F) << shift
        if byte < 0x80:
            return value
    raise ValueError("a divergence blob's set count is longer than 5 bytes")


def game_view(stats: dict[str, Any]) -> dict[str, Any]:
    """The game view of a stats.get result, or an empty dict without one."""
    return next((view for view in stats.get("views", []) if isinstance(view, dict) and view.get("name") == "game"), {})


def summed_gpu_time(view: dict[str, Any], passes: tuple[str, ...]) -> float | None:
    """The summed GPU time of `passes` in `view` (a pass it did not record counts 0), or None without a completed GPU
    frame."""
    if not view.get("gpuAvailable"):
        return None
    return sum(float(entry.get("gpuMilliseconds", 0.0)) for entry in view.get("passes", [])
               if isinstance(entry, dict) and entry.get("name") in passes and entry.get("gpuAvailable"))


def pass_gpu_time(view: dict[str, Any], name: str) -> float | None:
    """The GPU time of the pass `name` in `view`'s completed GPU frame, or None when that frame did not time it."""
    if not view.get("gpuAvailable"):
        return None
    return next((float(entry.get("gpuMilliseconds", 0.0)) for entry in view.get("passes", [])
                 if isinstance(entry, dict) and entry.get("name") == name and entry.get("gpuAvailable")), None)


def pass_draw_calls(view: dict[str, Any], name: str) -> int | None:
    """The draw calls the pass `name` recorded in `view`'s CPU frame, or None when that frame has no such row."""
    return next((int(entry.get("drawCalls", 0)) for entry in view.get("passes", [])
                 if isinstance(entry, dict) and entry.get("name") == name), None)


def origin_move_lines(views: list[dict[str, Any]], passes: tuple[str, ...],
                      shown: int) -> tuple[list[str], str | None] | None:
    """The printed lines of an origin move (M68's corner set, module docstring) from the game views of stats.get reads
    in order, and what breaks the measure (None when nothing does): the first frame seen whose renderOrigin differs from
    the frame seen before it, and the GPU rows of `passes` (each view's delayed GPU sample, by its gpuFrame) of the
    move's frame and of up to `shown` frames on each side of it, each with their sum and the static shadow cache of its
    CPU frame where a read reported that frame: the point lights whose maps it reused of those it shadowed
    (cachedPointShadows of shadowedPointLights), the same for the spot lights, and whether its PrecipitationOcclusion
    row drew. Since the cache keys its maps on absolute data (decision 3F, as the W68.3 review's measure decided), the
    move's frame and each shown frame beside it that a read reported reuse every point and spot map and draw no face;
    the second item names the first frame that does not (the move's: a cached layer keyed on the origin again; one
    beside it: something else changed), a session without shadowed point or spot lights or without the face (nothing for
    the cache to keep), or a move without a frame beside it read. None when no frame moved the origin or the move's
    frame has no GPU rows."""
    origins: dict[int, tuple[float, ...]] = {}
    rows: dict[int, list[float]] = {}
    caches: dict[int, tuple[int, int, int, int, int | None]] = {}
    for view in views:
        if str(view.get("frame") or "").isdigit() and isinstance(view.get("renderOrigin"), list):
            frame = int(view["frame"])
            origins[frame] = tuple(float(value) for value in view["renderOrigin"])
            caches[frame] = (int(view.get("cachedPointShadows", 0)), int(view.get("shadowedPointLights", 0)),
                             int(view.get("cachedSpotShadows", 0)), int(view.get("shadowedSpotLights", 0)),
                             pass_draw_calls(view, "PrecipitationOcclusion"))
        if view.get("gpuAvailable") and str(view.get("gpuFrame") or "").isdigit():
            rows[int(view["gpuFrame"])] = [pass_gpu_time(view, name) or 0.0 for name in passes]
    seen = sorted(origins)
    move = next((frame for before, frame in zip(seen, seen[1:]) if origins[frame] != origins[before]), None)
    if move is None or move not in rows:
        return None

    def describe(frame: int) -> str:
        if frame not in caches:
            return "its caches not read"
        point_cached, point_shadowed, spot_cached, spot_shadowed, precipitation = caches[frame]
        face = ("no precipitation face" if precipitation is None
                else "the precipitation face drawn" if precipitation > 0 else "the precipitation face kept")
        return (f"point maps reused {point_cached} of {point_shadowed}, spot maps {spot_cached} of {spot_shadowed}, "
                f"{face}")

    def reused_all(frame: int) -> bool:
        point_cached, point_shadowed, spot_cached, spot_shadowed, precipitation = caches[frame]
        return (point_shadowed > 0 and spot_shadowed > 0 and point_cached == point_shadowed
                and spot_cached == spot_shadowed and precipitation == 0)

    before = seen[seen.index(move) - 1]
    lines = [f"the render origin moved from {list(origins[before])} (frame {before}, the last seen there) to "
             f"{list(origins[move])} at frame {move}; the GPU rows of {', '.join(passes)} and their sum, in ms, and "
             f"the static shadow cache of the frame:"]
    beside: list[int] = []
    for frame in range(move - shown, move + shown + 1):
        if frame in rows:
            values = ", ".join(f"{value:.3f}" for value in rows[frame])
            marker = " (the move)" if frame == move else ""
            lines.append(f"  frame {frame}{marker}: {values}; {sum(rows[frame]):.3f}; {describe(frame)}")
            if frame != move and frame in caches:
                beside.append(frame)
    problem = None
    if not reused_all(move):
        problem = f"the move's frame {move} did not reuse every cached layer ({describe(move)})"
    elif not beside:
        problem = f"no frame beside the move's frame {move} had its caches read"
    else:
        redrawn = next((frame for frame in beside if not reused_all(frame)), None)
        if redrawn is not None:
            problem = f"frame {redrawn} beside the move did not reuse every cached layer ({describe(redrawn)})"
    return lines, problem


def gpu_sample(view: dict[str, Any], passes: tuple[str, ...], required: tuple[str, ...] = ()) -> perf.GpuSample | None:
    """`view`'s GPU sample (module docstring): the summed GPU time of `passes` and the reference row's, or None without
    a completed GPU frame or when that frame did not time each pass of `required`."""
    value = summed_gpu_time(view, passes)
    if value is None or any(pass_gpu_time(view, name) is None for name in required):
        return None
    return perf.GpuSample(value=value, reference=pass_gpu_time(view, perf.GPU_REFERENCE_PASS))


def zone_durations_ms(trace: Path, name: str, category: str | None = None) -> list[float]:
    """The durations, in ms, of the complete zones named `name` of a profiler.capture trace (Chrome trace JSON), in its
    order: only those of the timeline `category` ("cpu" or "gpu", the events' cat) when one is given. Raises ValueError
    for a trace that cannot be read or holds no such zone."""
    try:
        document = json.loads(trace.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ValueError(f"the profiler trace {trace} cannot be read: {error}") from None
    events = document.get("traceEvents", []) if isinstance(document, dict) else document
    durations = [float(event["dur"]) / 1000.0 for event in events
                 if isinstance(event, dict) and event.get("ph") == "X" and event.get("name") == name
                 and (category is None or event.get("cat") == category) and isinstance(event.get("dur"), (int, float))]
    if not durations:
        shown = f"{category} " if category is not None else ""
        raise ValueError(f"the profiler trace {trace} holds no {shown}{name} zone")
    return durations


def mean_zone_ms(trace: Path, name: str) -> float:
    """The mean duration, in ms, of the complete zones named `name` of a profiler.capture trace (Chrome trace JSON).
    Raises ValueError for a trace that cannot be read or holds no such zone."""
    durations = zone_durations_ms(trace, name)
    return sum(durations) / len(durations)


def read_trace_events(trace: Path) -> list[dict[str, Any]]:
    """The complete events (ph "X") of a profiler.capture trace (Chrome trace JSON). Raises ValueError for a trace that
    cannot be read."""
    try:
        document = json.loads(trace.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ValueError(f"the profiler trace {trace} cannot be read: {error}") from None
    events = document.get("traceEvents", []) if isinstance(document, dict) else document
    return [event for event in events if isinstance(event, dict) and event.get("ph") == "X"
            and isinstance(event.get("ts"), (int, float)) and isinstance(event.get("dur"), (int, float))]


def rope_wrap_failure(counted: Any) -> str | None:
    """Why the ropes part's measured ticks are not all ticks of the cable wrapping the ledge, from PerfHover's
    [Ticks, Unwrapped] counts over them (ROPES_WRAP_READ_CODE's value), or None when every one of them was."""
    readable = isinstance(counted, list) and len(counted) == 2
    if not readable or not all(isinstance(value, (int, float)) for value in counted):
        return f"the hover's wrap counts read {counted!r}"
    ticks, unwrapped = int(counted[0]), int(counted[1])
    if ticks <= 0:
        return "no tick ran while the ropes' ticks were measured"
    if unwrapped > 0:
        return f"the cable does not wrap the ledge on {unwrapped} of the {ticks} ticks measured"
    return None


def rope_tick_sums(events: list[dict[str, Any]]) -> list[float]:
    """For each PlaySession::FixedStep zone of a profiler trace's complete events that holds a ROPES_STEP_ZONE zone on
    its thread, in time order: the summed durations of the ROPES_ZONES zones inside it, in ms."""
    spans = TraceSpans(events)
    sums: list[float] = []
    for step in spans.named(SUB_SCENES_STEP_ZONE):
        inner = [event for event in spans.inside(step) if event.get("name") in ROPES_ZONES]
        if any(event.get("name") == ROPES_STEP_ZONE for event in inner):
            sums.append(sum(float(event["dur"]) for event in inner) / 1000.0)
    return sums


class TraceSpans:
    """The complete events of a profiler trace by thread, in start order, so the zones inside a zone are found by
    bisection rather than by a walk over the whole trace."""

    def __init__(self, events: list[dict[str, Any]]) -> None:
        self.threads: dict[Any, list[dict[str, Any]]] = {}
        for event in sorted(events, key=lambda event: event["ts"]):
            self.threads.setdefault(event.get("tid"), []).append(event)
        self.starts = {thread: [event["ts"] for event in spans] for thread, spans in self.threads.items()}

    def named(self, name: str) -> list[dict[str, Any]]:
        """The zones named `name`, in start order."""
        return sorted((event for spans in self.threads.values() for event in spans if event.get("name") == name),
                      key=lambda event: event["ts"])

    def inside(self, span: dict[str, Any]) -> list[dict[str, Any]]:
        """The zones of `span`'s thread that lie inside it, `span` itself excluded, in start order."""
        spans = self.threads.get(span.get("tid"), [])
        starts = self.starts.get(span.get("tid"), [])
        end = span["ts"] + span["dur"]
        first, last = bisect.bisect_left(starts, span["ts"]), bisect.bisect_right(starts, end)
        return [event for event in spans[first:last] if event is not span and event["ts"] + event["dur"] <= end]

    def next_named(self, name: str, span: dict[str, Any]) -> dict[str, Any] | None:
        """The first zone named `name` of `span`'s thread that starts at or after `span`'s end, or None."""
        spans = self.threads.get(span.get("tid"), [])
        starts = self.starts.get(span.get("tid"), [])
        first = bisect.bisect_left(starts, span["ts"] + span["dur"])
        return next((event for event in spans[first:] if event.get("name") == name), None)


def sub_scene_ticks(events: list[dict[str, Any]], marker: str | None) -> list[dict[str, float]]:
    """Each tick whose SUB_SCENES_STEP_ZONE zone holds a `marker` zone on its thread (None: none of
    SUB_SCENES_MARKER_ZONES), in time order: "tickMs", that fixed step's duration plus the next SUB_SCENES_FRAME_ZONE
    zone's after it on the thread (its frame phase), and for every zone named in SUB_SCENES_PARTS,
    SUB_SCENES_PHASE_PARTS and SUB_SCENES_ROWS the summed duration of its zones inside either, each without the
    SUB_SCENES_CANONICAL_ZONE zones nested in it (that zone itself whole), all in ms."""
    spans = TraceSpans(events)
    zones = {zone for _, names in (*SUB_SCENES_PARTS, *SUB_SCENES_PHASE_PARTS, *SUB_SCENES_ROWS) for zone in names}
    ticks: list[dict[str, float]] = []
    for step in spans.named(SUB_SCENES_STEP_ZONE):
        inner = spans.inside(step)
        held = {event.get("name") for event in inner}
        wanted = marker in held if marker is not None else held.isdisjoint(SUB_SCENES_MARKER_ZONES)
        if not wanted:
            continue
        frame = spans.next_named(SUB_SCENES_FRAME_ZONE, step)
        if frame is not None:
            inner += spans.inside(frame)
        tick = {"tickMs": (step["dur"] + (frame["dur"] if frame is not None else 0.0)) / 1000.0}
        tick.update({zone: 0.0 for zone in zones})
        for event in inner:
            name = event.get("name")
            if name not in zones:
                continue
            nested = 0.0 if name == SUB_SCENES_CANONICAL_ZONE else sum(
                copy["dur"] for copy in spans.inside(event) if copy.get("name") == SUB_SCENES_CANONICAL_ZONE)
            tick[name] += max(event["dur"] - nested, 0.0) / 1000.0
        ticks.append(tick)
    return ticks


def marked_step_durations_ms(events: list[dict[str, Any]], marker: str) -> tuple[list[float], list[float]]:
    """The durations, in ms and time order, of a profiler trace's SUB_SCENES_STEP_ZONE zones (each fixed step) that hold
    a `marker` zone on their thread, and of those that do not."""
    spans = TraceSpans(events)
    marked: list[float] = []
    other: list[float] = []
    for step in spans.named(SUB_SCENES_STEP_ZONE):
        held = any(event.get("name") == marker for event in spans.inside(step))
        (marked if held else other).append(step["dur"] / 1000.0)
    return marked, other


def sub_scene_rest_ms(tick: dict[str, float]) -> float:
    """What a sub_scene_ticks tick holds beside SUB_SCENES_PARTS and the canonical copies (the fixed step's other phases
    and the frame phase's other work), in ms: the parts, the canonical copies and the rest add up to the tick."""
    parts = sum(tick.get(zone, 0.0) for _, zones in SUB_SCENES_PARTS for zone in zones)
    return tick["tickMs"] - parts - tick.get(SUB_SCENES_CANONICAL_ZONE, 0.0)


def frame_medians(events: list[dict[str, Any]], frame: str, zone: str) -> tuple[float, float]:
    """The median duration of the `frame` zones of a profiler trace's complete events, and the median over those frames
    of the summed durations of the `zone` zones inside each on its thread, in ms. Raises ValueError for a trace without
    a `frame` zone."""
    spans = TraceSpans(events)
    frames = spans.named(frame)
    if not frames:
        raise ValueError(f"the profiler trace holds no {frame} zone")
    durations = [span["dur"] / 1000.0 for span in frames]
    summed = [sum(event["dur"] for event in spans.inside(span) if event.get("name") == zone) / 1000.0
              for span in frames]
    return perf.summarize(frame, "ms", durations).median, perf.summarize(zone, "ms", summed).median


def batches(ops: list[dict[str, Any]]) -> list[list[dict[str, Any]]]:
    """`ops` in order, in edit.batch calls of at most EDIT_BATCH_OPS ops."""
    return [ops[start:start + EDIT_BATCH_OPS] for start in range(0, len(ops), EDIT_BATCH_OPS)]


def animation_ops(solving: bool) -> list[dict[str, Any]]:
    """The edit.batch ops of the animation part's scene (module docstring): the slope, PerfLure, then
    ANIMATION_CHARACTERS IkRig instances on an ANIMATION_COLUMNS-column grid ANIMATION_SPACING apart, their soles on the
    slope, each walking in place, and, when `solving`, an AnimatorIk on each Animator: both legs grounded on the Pelvis
    and a look-at at the lure."""
    # The slope: a static box turned 30 degrees about +Z, its top face through the origin, rising toward +X.
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "PerfSlope", "components": {
            "Transform": {"Translation": [0.25, -0.4330127, 0], "EulerAngles": [0, 0, ANIMATION_SLOPE_DEGREES]},
            "RigidBody": {"Type": "Static"}, "BoxCollider": {"HalfExtents": [12, 0.5, 12]}}}},
        {"method": "entity.create", "params": {"name": "PerfLure", "components": {
            "Transform": {"Translation": [8, 8, 0]}, "Script": {"Scripts": [{"Script": ANIMATION_LURE}]}}}},
    ]
    half = (ANIMATION_COLUMNS - 1) * ANIMATION_SPACING / 2.0
    rigs: list[dict[str, Any]] = []
    for index in range(ANIMATION_CHARACTERS):
        name = f"PerfRig{index:03}"
        x = (index % ANIMATION_COLUMNS) * ANIMATION_SPACING - half
        z = (index // ANIMATION_COLUMNS) * ANIMATION_SPACING - half
        ops.append({"method": "prefab.instantiate", "params": {
            "prefab": ANIMATION_RIG, "name": name,
            "transform": {"Translation": [round(x, 4), round(x * ANIMATION_SLOPE_RISE, 4), round(z, 4)]}}})
        walk = {"Clip": ANIMATION_WALK, "Time": 0, "Speed": 1, "Weight": 1, "Loop": True, "Additive": False}
        components: dict[str, Any] = {"Animator": {"Layers": [walk], "Playing": True}}
        if solving:
            components["AnimatorIk"] = {
                "Limbs": [{"Root": f"Thigh{side}", "Mid": f"Shin{side}", "Tip": f"Foot{side}", "Ground": True}
                          for side in "LR"],
                "LookAt": {"Head": "Head", "Neck": "Neck", "Target": "/PerfLure", "TurnSpeed": 180},
                "Ground": {"Pelvis": "Pelvis"}}
        rigs.append({"method": "entity.update", "params": {"entity": f"/{name}/Armature", "components": components}})
    return ops + rigs


def sub_scenes_island_ops() -> list[dict[str, Any]]:
    """entity.create ops of the island (module docstring): 1,500 entities, every one but its light under its Static root
    IslandRoot, in world space around (0, 0, -40), so the world's camera sees it."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "IslandRoot", "components": {"Static": {}}}},
        {"method": "entity.create", "params": {"name": "Beacon", "components": {
            "Transform": {"Translation": [0, 6, -40]}, "PointLight": {"Intensity": 4, "Range": 20}}}},
    ]
    for index in range(SUB_SCENES_ISLAND_PAIRS):
        row, column = divmod(index, 27)
        name = f"Pair{index:04}"
        ops.append({"method": "entity.create", "params": {"name": name, "parent": "/IslandRoot", "components": {
            "Transform": {"Translation": [column * 1.5 - 20, 0, row * 1.5 - 60]}}}})
        ops.append({"method": "entity.create", "params": {"name": "Mesh", "parent": f"/IslandRoot/{name}",
                                                          "components": {
            "Transform": {"Translation": [0, 0.5, 0]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Sphere" if index % 2 else BUILTIN_CUBE_MESH}}}})
    for index in range(SUB_SCENES_ISLAND_COLLIDERS):
        ops.append({"method": "entity.create", "params": {"name": f"Rock{index:02}", "parent": "/IslandRoot",
                                                          "components": {
            "Transform": {"Translation": [index * 0.8 - 20, -0.5, -18]},
            "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH}, "RigidBody": {"Type": "Static"},
            "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}}})
    for index in range(SUB_SCENES_ISLAND_SCRIPTS):
        ops.append({"method": "entity.create", "params": {"name": f"Islander{index:02}", "parent": "/IslandRoot",
                                                          "components": {
            "Transform": {"Translation": [index * 2.0 - 20, 1, -16]}, "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH},
            "Script": {"Scripts": [{"Script": SUB_SCENES_ISLANDER}]}}}})
    return ops


def sub_scenes_terrain_island_ops(heights: bytes) -> list[dict[str, Any]]:
    """entity.create ops of the terrain island (module docstring): under the Static root IslandRoot, M64's 400 m island
    (TERRAIN_SHADOWS_400M_EXTENT, _HEIGHT_SCALE) as the Terrain of SUB_SCENES_TERRAIN_HEIGHTFIELD, the heightmap
    `heights`, centred on (0, 0, -40) with its collider and a Foliage of two collider layers;
    SUB_SCENES_TERRAIN_MESH_COLLIDERS static non-convex sphere mesh colliders, SUB_SCENES_TERRAIN_SCRIPTS scripted
    entities and built-in props up to SUB_SCENES_TERRAIN_ENTITIES entities, 2, 4 and 3 m over the ground at the
    island's centre (terrain_ground_height)."""
    half = TERRAIN_SHADOWS_400M_EXTENT / 2
    ground = terrain_ground_height(heights, TERRAIN_SHADOWS_400M_HEIGHT_SCALE)
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "IslandRoot", "components": {"Static": {}}}},
        {"method": "entity.create", "params": {"name": "Terrain", "parent": "/IslandRoot", "components": {
            "Transform": {"Translation": [-half, 0, -half - 40]},
            "Terrain": {"Heightfield": SUB_SCENES_TERRAIN_HEIGHTFIELD,
                        "Size": [TERRAIN_SHADOWS_400M_EXTENT, TERRAIN_SHADOWS_400M_EXTENT],
                        "HeightScale": TERRAIN_SHADOWS_400M_HEIGHT_SCALE, "Layers": terrain_layers()[:1]},
            "TerrainCollider": {},
            "Foliage": {"Layers": [
                {"Mesh": "engine://Meshes/Cone", "Collider": "Capsule", "ColliderRadius": 0.3, "ColliderHeight": 3,
                 "ColliderOffset": [0, 1.5, 0], "Spacing": SUB_SCENES_TERRAIN_FOLIAGE_SPACING, "Seed": 11},
                {"Mesh": "engine://Meshes/Sphere", "Collider": "Mesh",
                 "Spacing": SUB_SCENES_TERRAIN_FOLIAGE_SPACING, "Seed": 3},
            ]}}}},
    ]
    for index in range(SUB_SCENES_TERRAIN_MESH_COLLIDERS):
        row, column = divmod(index, 6)
        ops.append({"method": "entity.create", "params": {"name": f"Boulder{index:02}", "parent": "/IslandRoot",
                                                          "components": {
            "Transform": {"Translation": [column * 12.0 - 30, ground + 2, row * 12.0 - 64], "Scale": [3, 3, 3]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Sphere"}, "RigidBody": {"Type": "Static"},
            "MeshCollider": {"Mesh": "engine://Meshes/Sphere", "Convex": False}}}})
    for index in range(SUB_SCENES_TERRAIN_SCRIPTS):
        ops.append({"method": "entity.create", "params": {"name": f"Islander{index:02}", "parent": "/IslandRoot",
                                                          "components": {
            "Transform": {"Translation": [index * 3.0 - 15, ground + 4, -30]},
            "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH},
            "Script": {"Scripts": [{"Script": SUB_SCENES_ISLANDER}]}}}})
    for index in range(SUB_SCENES_TERRAIN_ENTITIES - len(ops)):
        row, column = divmod(index, 12)
        ops.append({"method": "entity.create", "params": {"name": f"Prop{index:03}", "parent": "/IslandRoot",
                                                          "components": {
            "Transform": {"Translation": [column * 4.0 - 22, ground + 3, row * 4.0 - 20]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Sphere" if index % 2 else BUILTIN_CUBE_MESH}}}})
    return ops


def swap_foliage_layers(colliders: bool) -> list[dict[str, Any]]:
    """The swap island's scatter layers: landfall_ops' three (FOLIAGE_GRID over FOLIAGE_EXTENT), with their colliders
    for the island and without for its proxy."""
    grass, trees, rocks = (FOLIAGE_EXTENT / cells for cells in FOLIAGE_GRID)
    layers: list[dict[str, Any]] = [
        {"Mesh": "engine://Meshes/Cone", "CastShadows": False, "CullDistance": FOLIAGE_GRASS_CULL_DISTANCE,
         "Spacing": grass, "MinScale": 0.4, "MaxScale": 0.7, "Seed": 1},
        {"Mesh": FOREST_TREE_MESH, "Spacing": trees, "Seed": 2},
        {"Mesh": FOREST_ROCK_MESH, "Spacing": rocks, "MinScale": 0.4, "MaxScale": 0.8, "Seed": 3},
    ]
    if colliders:
        layers[1].update({"Collider": "Capsule", "ColliderRadius": 0.15, "ColliderHeight": 2})
        layers[2]["Collider"] = "Mesh"
    return layers


def swap_terrain(heightfield: str, extent: float, z: float) -> dict[str, Any]:
    """A flat Terrain over `heightfield`, `extent` a side, centred on (0, 0, `z`)."""
    return {"Transform": {"Translation": [-extent / 2, 0, z - extent / 2]},
            "Terrain": {"Heightfield": heightfield, "Size": [extent, extent], "HeightScale": 50}}


def swap_island_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the swap island (module docstring): under the Static root IslandRoot, its 1 km terrain at the
    origin with its collider and swap_foliage_layers(True) (foliage.edit fills them later) and SWAP_PROP_MATERIALS x
    SWAP_PROP_MESHES props, each mesh with each of the island's own materials; and SWAP_RIGS walking rigs on the ground,
    their Animators playing the walk."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "IslandRoot", "components": {"Static": {}}}},
        {"method": "entity.create", "params": {"name": "Terrain", "parent": "/IslandRoot", "components": {
            **swap_terrain(SWAP_HEIGHTFIELD, FOLIAGE_EXTENT, 0.0), "TerrainCollider": {},
            "Foliage": {"Layers": swap_foliage_layers(True)}}}},
    ]
    for index in range(SWAP_PROP_MATERIALS * len(SWAP_PROP_MESHES)):
        material, mesh = divmod(index, len(SWAP_PROP_MESHES))
        ops.append({"method": "entity.create", "params": {"name": f"Prop{index:03}", "parent": "/IslandRoot",
                                                          "components": {
            "Transform": {"Translation": [(index % 40) * 3.0 - 60, 1, (index // 40) * 3.0 - 30]},
            "MeshRenderer": {"Mesh": SWAP_PROP_MESHES[mesh], "Materials": [swap_prop_material(material)]}}}})
    rigs: list[dict[str, Any]] = []
    for index in range(SWAP_RIGS):
        name = f"Rig{index:02}"
        ops.append({"method": "prefab.instantiate", "params": {
            "prefab": ANIMATION_RIG, "name": name,
            "transform": {"Translation": [(index % 10) * 2.0 - 9, 0, (index // 10) * 2.0 + 10]}}})
        walk = {"Clip": ANIMATION_WALK, "Time": 0, "Speed": 1, "Weight": 1, "Loop": True, "Additive": False}
        rigs.append({"method": "entity.update", "params": {"entity": f"/{name}/Armature", "components": {
            "Animator": {"Layers": [walk], "Playing": True}}}})
    return ops + rigs


def swap_prop_material(index: int) -> str:
    """The path of the swap island's prop material `index`."""
    return f"Assets/Perf/SwapProp{index:02}.material"


def swap_spire_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the Spire (module docstring): under the Static root IslandRoot, a SWAP_SPIRE_EXTENT terrain
    centred on (0, 0, -900), beside the swap island, with a Foliage of two layers of cones and spheres
    SWAP_SPIRE_SPACING apart (foliage.edit fills them later)."""
    return [
        {"method": "entity.create", "params": {"name": "IslandRoot", "components": {"Static": {}}}},
        {"method": "entity.create", "params": {"name": "Terrain", "parent": "/IslandRoot", "components": {
            **swap_terrain(SWAP_HEIGHTFIELD, SWAP_SPIRE_EXTENT, -900.0),
            "Foliage": {"Layers": [
                {"Mesh": "engine://Meshes/Cone", "Spacing": SWAP_SPIRE_SPACING, "Seed": 5},
                {"Mesh": "engine://Meshes/Sphere", "Spacing": SWAP_SPIRE_SPACING, "MinScale": 0.5, "Seed": 6}]}}}},
    ]


def swap_world_ops(instances: str, crossing: bool) -> list[dict[str, Any]]:
    """edit.batch ops of the swap world (module docstring): the Sky's sun with cascades, the camera looking over the
    island, the minimap camera above it (its CameraTarget MINIMAP_SIZE square at SWAP_MINIMAP_INTERVAL on the Simple
    path) shown by the Hud's raw image, the Proxy (swap_foliage_layers(False) over the island's scatter `instances` on a
    terrain of its own where the island's lies), and the anchor Landfall naming SWAP_ISLAND with the Proxy,
    ActivationDelayTicks SWAP_ACTIVATION_DELAY_TICKS and SWAP_CYCLER; with `crossing`, the anchor Spire naming
    SWAP_SPIRE, placed at the session's start (LoadOnStart)."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": "engine://Environments/Sky", "Intensity": 0.8}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 40, FOLIAGE_EXTENT / 2 + 60], "EulerAngles": [-8, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 55, "FarClip": 3000}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-40, 30, 0]}, "DirectionalLight": {"Intensity": 2.5, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "MinimapCamera", "components": {
            "Transform": {"Translation": [0, 300, 0], "EulerAngles": [-90, 0, 0]},
            "Camera": {"Projection": "Orthographic", "OrthographicSize": 500, "NearClip": 1, "FarClip": 600,
                       "Clear": "Skybox"},
            "CameraTarget": {"Width": MINIMAP_SIZE, "Height": MINIMAP_SIZE, "UpdateInterval": SWAP_MINIMAP_INTERVAL}}}},
        {"method": "entity.create", "params": {"name": "Proxy", "components": {
            **swap_terrain(SWAP_HEIGHTFIELD, FOLIAGE_EXTENT, 0.0),
            "Foliage": {"Instances": instances, "Layers": swap_foliage_layers(False)}}}},
        {"method": "entity.create", "params": {"name": "Landfall", "components": {
            "SubScene": {"Scene": SWAP_ISLAND, "ActivationDelayTicks": SWAP_ACTIVATION_DELAY_TICKS, "Proxy": "/Proxy"},
            "Script": {"Scripts": [{"Script": SWAP_CYCLER}]}}}},
        {"method": "entity.create", "params": {"name": "Hud", "components": {"UiCanvas": {}}}},
        {"method": "entity.create", "params": {"name": "Minimap", "parent": "/Hud", "components": {
            "UiRect": {"AnchorMin": [1, 0], "AnchorMax": [1, 0], "Pivot": [1, 0], "Position": [-24, 24],
                       "Size": [MINIMAP_SIZE, MINIMAP_SIZE]},
            "UiRawImage": {"Camera": "/MinimapCamera"}}}},
    ]
    if crossing:
        ops.append({"method": "entity.create", "params": {"name": "Spire", "components": {
            "SubScene": {"Scene": SWAP_SPIRE, "LoadOnStart": True}}}})
    return ops


def swap_windows(events: list[dict[str, Any]], marker: str) -> tuple[list[dict[str, float]], int]:
    """For each SUB_SCENES_FRAME_LOOP_ZONE zone of a profiler trace's complete events that holds a `marker` zone on its
    thread (SUB_SCENES_PLACE_ZONE: an activation; SUB_SCENES_UNLOAD_ZONE: an unload), in time order, its window: that
    frame and the next SWAP_WINDOW_FRAMES - 1 of the thread; a marker frame without a SWAP_CHILD_ZONE zone (the
    minimap's child did not render with the change) is dropped and counted. A frame's duration leaves out the
    SWAP_EDITOR_ZONE zones inside it (the editor's script configuration check, which the game's frame has none of).
    "frameMs" is the window's largest frame's duration so taken and "frame" that frame's place in the window (0 the
    marker's); "editorChecks" the SWAP_EDITOR_ZONE zones in the window's frames; each SWAP_STAGE_PREFIX zone's summed
    duration in that frame; each of SWAP_ZONES's summed duration in that frame outside the SWAP_CHILD_ZONE zones (the
    view's) and, as "child <zone>", inside them (its texture view's child's: SWAP_CHILD_ZONE itself under its own name),
    all in ms; every zone of that frame summed by name, as "zone <name>" (nested ones counted in their own and their
    outer zones' sums); and "growths" and "resets", the SWAP_GROW_ZONE and SWAP_RESET_ZONE zones in the window's frames.
    Returns the windows and the count dropped."""
    spans = TraceSpans(events)
    frames = spans.named(SUB_SCENES_FRAME_LOOP_ZONE)
    windows: list[dict[str, float]] = []
    dropped = 0
    for index, frame in enumerate(frames):
        marked = spans.inside(frame)
        if not any(event.get("name") == marker for event in marked):
            continue
        if not any(event.get("name") == SWAP_CHILD_ZONE for event in marked):
            dropped += 1
            continue
        window = [span for span in frames[index:] if span.get("tid") == frame.get("tid")][:SWAP_WINDOW_FRAMES]
        checks = {id(span): [event for event in spans.inside(span) if event.get("name") == SWAP_EDITOR_ZONE]
                  for span in window}

        def duration(span: dict[str, Any]) -> float:
            return span["dur"] - sum(event["dur"] for event in checks[id(span)])

        largest = max(window, key=duration)
        inner = spans.inside(largest)
        children = [event for event in inner if event.get("name") == SWAP_CHILD_ZONE]

        def in_child(event: dict[str, Any]) -> bool:
            return event.get("name") != SWAP_CHILD_ZONE and any(
                child["ts"] <= event["ts"] and event["ts"] + event["dur"] <= child["ts"] + child["dur"]
                for child in children)

        entry = {"frameMs": duration(largest) / 1000.0, "frame": float(window.index(largest)),
                 "editorChecks": float(sum(len(found) for found in checks.values()))}
        for event in inner:
            name = str(event.get("name", ""))
            if name.startswith(SWAP_STAGE_PREFIX):
                entry[name] = entry.get(name, 0.0) + event["dur"] / 1000.0
            entry[f"zone {name}"] = entry.get(f"zone {name}", 0.0) + event["dur"] / 1000.0
        for zone in SWAP_ZONES:
            entry[zone] = 0.0
            entry[f"child {zone}"] = 0.0
        for event in inner:
            name = event.get("name")
            if name in SWAP_ZONES:
                key = f"child {name}" if in_child(event) else name
                entry[key] += event["dur"] / 1000.0
        whole = [event for span in window for event in spans.inside(span)]
        entry["growths"] = float(sum(1 for event in whole if event.get("name") == SWAP_GROW_ZONE))
        entry["resets"] = float(sum(1 for event in whole if event.get("name") == SWAP_RESET_ZONE))
        windows.append(entry)
    return windows, dropped


def preparation_milliseconds(events: list[dict[str, Any]]) -> list[float]:
    """For each SUB_SCENES_PREPARE_ZONE zone of a profiler trace's complete events (a preparation's start, on the main
    thread), in time order, the wall time in ms from its start to the end of the first SUB_SCENES_SHAPES_ZONE zone (its
    last stage, on any thread) that starts after it and before the next start; a start without one is left out."""
    starts = sorted(float(event["ts"]) for event in events
                    if event.get("ph") == "X" and event.get("name") == SUB_SCENES_PREPARE_ZONE)
    shapes = sorted((float(event["ts"]), float(event["ts"]) + float(event["dur"])) for event in events
                    if event.get("ph") == "X" and event.get("name") == SUB_SCENES_SHAPES_ZONE)
    milliseconds: list[float] = []
    for index, start in enumerate(starts):
        until = starts[index + 1] if index + 1 < len(starts) else math.inf
        end = next((finish for begin, finish in shapes if start <= begin < until), None)
        if end is not None:
            milliseconds.append((end - start) / 1000.0)
    return milliseconds


def sub_scenes_world_ops(island: str = SUB_SCENES_ISLAND, delay: int = SUB_SCENES_ACTIVATION_DELAY_TICKS,
                         cycler: str = SUB_SCENES_CYCLER) -> list[dict[str, Any]]:
    """entity.create ops of the world (module docstring): the camera, the sun, the mover, the anchor of `island` with
    ActivationDelayTicks `delay` and the script `cycler`, and 6,000 static meshes under the Static root Scenery."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 60, 120], "EulerAngles": [-25, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 60, "FarClip": 600}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-50, 30, 0]}, "DirectionalLight": {"Intensity": 2, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Mover", "components": {
            "Transform": {"Translation": [0, 2, 20]}, "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH},
            "Script": {"Scripts": [{"Script": SUB_SCENES_MOVER}]}}}},
        {"method": "entity.create", "params": {"name": "Island", "components": {
            "SubScene": {"Scene": island, "ActivationDelayTicks": delay},
            "Script": {"Scripts": [{"Script": cycler}]}}}},
        {"method": "entity.create", "params": {"name": "Scenery", "components": {"Static": {}}}},
    ]
    half = (SUB_SCENES_WORLD_COLUMNS - 1) * SUB_SCENES_WORLD_SPACING / 2.0
    for index in range(SUB_SCENES_WORLD_COLUMNS * SUB_SCENES_WORLD_ROWS):
        row, column = divmod(index, SUB_SCENES_WORLD_COLUMNS)
        ops.append({"method": "entity.create", "params": {"name": f"Rock{index:04}", "parent": "/Scenery",
                                                          "components": {
            "Transform": {"Translation": [column * SUB_SCENES_WORLD_SPACING - half, 0, row * SUB_SCENES_WORLD_SPACING]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Sphere" if (row + column) % 2 else BUILTIN_CUBE_MESH}}}})
    return ops


def cost_samples(with_effect: list[float], without: list[float]) -> list[float]:
    """Each sample with an effect less the median of the samples without it: the effect's cost, sample by sample."""
    baseline = perf.summarize("baseline", "ms", without).median
    return [sample - baseline for sample in with_effect]


def ssr_tile_names() -> list[str]:
    """The SSR floor's tiles in row-major order, the glossy ones first by set_glossy_tiles."""
    return [f"Tile{row}{column}" for row in range(SSR_ROWS) for column in range(SSR_COLUMNS)]


def ssr_floor_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the SSR floor: 7 x 5 tiles of 2 m under an isometric orthographic camera, rough columns to
    reflect (so only the floor's glossy tiles trace), a sun, the Studio environment and SSR on (SsrMaxRoughness 0.75, as
    World Tree's Arena 1)."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": "engine://Environments/Studio", "Intensity": 0.6},
            "PostProcess": {"SsrEnabled": True, "SsrMaxRoughness": 0.75, "SsaoEnabled": False}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [10, 10, 10], "EulerAngles": [-35.264, 45, 0]},
            "Camera": {"Primary": True, "Projection": "Orthographic", "OrthographicSize": 6, "FarClip": 60}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-50, 30, 0]}, "DirectionalLight": {"Intensity": 2, "CastShadows": False}}}},
    ]
    for index, name in enumerate(ssr_tile_names()):
        row, column = divmod(index, SSR_COLUMNS)
        ops.append({"method": "entity.create", "params": {"name": name, "components": {
            "Transform": {"Translation": [(column - SSR_COLUMNS // 2) * 2.0, 0, (row - SSR_ROWS // 2) * 2.0]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Plane", "Materials": ["Assets/Perf/Rough.material"]}}}})
    for index in range(4):
        ops.append({"method": "entity.create", "params": {"name": f"Column{index}", "components": {
            "Transform": {"Translation": [-4.0 + index * 2.5, 1.5, -3.0], "Scale": [0.6, 3, 0.6]},
            "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH, "Materials": ["Assets/Perf/Rough.material"]}}}})
    return ops


def navigation_bake_ops() -> list[dict[str, Any]]:
    """navigation/Bake1600m/seconds' scene (module docstring): a 1,600 x 400 m floor of static boxes, 200 pillars of 2 m
    on it (40 along X, 5 along Z), and a Navigation of two agent types at 0.2 m cells."""
    def box(name: str, translation: list[float], scale: list[float]) -> dict[str, Any]:
        return {"method": "entity.create",
                "params": {"name": name, "components": {"Transform": {"Translation": translation, "Scale": scale},
                                                        "BoxCollider": {}}}}
    ops = [box("Floor", [0.0, -0.5, 0.0], [1600.0, 1.0, 400.0])]
    for column in range(40):
        for row in range(5):
            translation = [-780.0 + 40.0 * column, 1.0, -160.0 + 80.0 * row]
            ops.append(box(f"Pillar{column:02}{row}", translation, [2.0, 2.0, 2.0]))
    agents = [{"Name": "Small", "Radius": 0.4, "Height": 1.8, "MaxSlope": 45, "MaxStep": 0.4},
              {"Name": "Large", "Radius": 1.0, "Height": 2.0, "MaxSlope": 45, "MaxStep": 0.4}]
    ops.append({"method": "entity.create",
                "params": {"name": "Navigation",
                           "components": {"Navigation": {"AgentTypes": agents, "CellSize": 0.2, "CellHeight": 0.1}}}})
    return ops


def navigation_crowd_ops() -> list[dict[str, Any]]:
    """navigation/Crowd200/tickMs's edit.batch ops on the copy of NavigationCrowd.scene (module docstring): its agents'
    entities destroyed, the Cartographer moved to its start, then the two groups of NAVIGATION_CROWD_GROUP x
    NAVIGATION_CROWD_GROUP Crab agents, the west one walking +X and the east one -X, each centred on Z = 0."""
    start = {"Transform": {"Translation": NAVIGATION_CROWD_CARTOGRAPHER}}
    ops: list[dict[str, Any]] = [{"method": "entity.destroy", "params": {"entities": list(NAVIGATION_CROWD_REMOVED)}},
                                 {"method": "entity.update",
                                  "params": {"entity": "/Cartographer", "components": start}}]
    depth = NAVIGATION_CROWD_SPACING * (NAVIGATION_CROWD_GROUP - 1)
    for group, direction in (("West", 1.0), ("East", -1.0)):
        front = -direction * NAVIGATION_CROWD_GAP / 2.0
        for column in range(NAVIGATION_CROWD_GROUP):
            for row in range(NAVIGATION_CROWD_GROUP):
                x = front - direction * NAVIGATION_CROWD_SPACING * column
                z = -depth / 2.0 + NAVIGATION_CROWD_SPACING * row
                agent = {"AgentType": "Crab", "MaxSpeed": NAVIGATION_CROWD_SPEED,
                         "DesiredVelocity": [direction * NAVIGATION_CROWD_SPEED, 0.0, 0.0]}
                ops.append({"method": "entity.create",
                            "params": {"name": f"Perf{group}{column}{row}",
                                       "components": {"Transform": {"Translation": [round(x, 4), 0.0, round(z, 4)]},
                                                      "NavAgent": agent}}})
    return ops


def navigation_town_ops() -> list[dict[str, Any]]:
    """navigation/Town45/switchTickMs's scene (module docstring): the ground, each building's walls (static boxes 3 m
    tall and 0.3 m thick, a 2 m doorway in its +Z wall and, for the first NAVIGATION_TOWN_BACK_DOORS, in its -Z wall),
    the 55 door passages, the Navigation, PerfDoors and the NAVIGATION_TOWN_AGENTS citizens."""
    def box(name: str, translation: list[float], scale: list[float]) -> dict[str, Any]:
        return {"method": "entity.create",
                "params": {"name": name, "components": {"Transform": {"Translation": translation, "Scale": scale},
                                                        "BoxCollider": {}}}}

    def door(name: str, translation: list[float], key: str) -> dict[str, Any]:
        return {"method": "entity.create",
                "params": {"name": name, "components": {"Transform": {"Translation": translation},
                                                        "NavPassage": {"HalfExtents": [1.0, 1.25, 0.6], "Key": key}}}}

    buildings = NAVIGATION_TOWN_COLUMNS * NAVIGATION_TOWN_ROWS
    half = NAVIGATION_TOWN_HALF_SIDE

    def center(index: int) -> tuple[float, float]:
        column, row = index % NAVIGATION_TOWN_COLUMNS, index // NAVIGATION_TOWN_COLUMNS
        return (NAVIGATION_TOWN_PITCH[0] * (column - (NAVIGATION_TOWN_COLUMNS - 1) / 2.0),
                NAVIGATION_TOWN_PITCH[1] * (row - (NAVIGATION_TOWN_ROWS - 1) / 2.0))

    ops = [box("Ground", [0.0, -0.5, 0.0], [320.0, 1.0, 320.0])]
    fronts: list[dict[str, Any]] = []
    backs: list[dict[str, Any]] = []
    for index in range(buildings):
        x, z = center(index)
        name = f"House{index + 1:02}"
        ops.append(box(f"{name}West", [x - half, 1.5, z], [0.3, 3.0, 2.0 * half]))
        ops.append(box(f"{name}East", [x + half, 1.5, z], [0.3, 3.0, 2.0 * half]))
        walls = [("South", z + half, True), ("North", z - half, index < NAVIGATION_TOWN_BACK_DOORS)]
        for wall, wall_z, doorway in walls:
            if not doorway:
                ops.append(box(f"{name}{wall}", [x, 1.5, wall_z], [2.0 * half, 3.0, 0.3]))
                continue
            for side, label in ((-1.0, "West"), (1.0, "East")):
                ops.append(box(f"{name}{wall}{label}", [x + side * (1.0 + (half - 1.0) / 2.0), 1.5, wall_z],
                               [half - 1.0, 3.0, 0.3]))
        fronts.append(door(f"Door{index:02}", [x, 0.0, z + half], f"House{index + 1}"))
        if index < NAVIGATION_TOWN_BACK_DOORS:
            backs.append(door(f"Door{buildings + index:02}", [x, 0.0, z - half], "Inn"))
    ops.extend(fronts + backs)
    agent_type = {"Name": "Citizen", "Radius": 0.3, "Height": 1.8, "MaxSlope": 45, "MaxStep": 0.4}
    ops.append({"method": "entity.create",
                "params": {"name": "Navigation", "components": {
                    "Navigation": {"AgentTypes": [agent_type], "CellSize": 0.2, "CellHeight": 0.1}}}})
    ops.append({"method": "entity.create",
                "params": {"name": "PerfDoors", "components": {"Script": {"Scripts": [
                    {"Script": NAVIGATION_TOWN_DOORS, "Fields": {"CycleTicks": NAVIGATION_TOWN_SWITCH_TICKS}}]}}}})
    for index in range(NAVIGATION_TOWN_AGENTS):
        x, z = center(index)
        goal_x, goal_z = center((index + NAVIGATION_TOWN_ERRAND_OFFSET) % buildings)
        keys = [f"House{index + 1}"] + (["Inn"] if index < NAVIGATION_TOWN_BACK_DOORS else [])
        errand = {"Script": NAVIGATION_TOWN_ERRAND, "Fields": {"Goal": [goal_x, 0.0, goal_z], "StartTick": 1}}
        ops.append({"method": "entity.create",
                    "params": {"name": f"PerfCitizen{index:02}", "components": {
                        "Transform": {"Translation": [x, 0.0, z]},
                        "NavAgent": {"AgentType": "Citizen", "MaxSpeed": 2, "MaxAcceleration": 20},
                        "NavAccess": {"Keys": keys}, "Script": {"Scripts": [errand]}}}})
    return ops


def fingerprint_source() -> str:
    """The town's script: FINGERPRINT_SOURCE with the town's counts."""
    return (FINGERPRINT_SOURCE.replace("CITIZENS - 1", str(FINGERPRINT_CITIZENS - 1))
            .replace("PROPS - 1", str(FINGERPRINT_PROPS - 1))
            .replace("GEARS - 1", str(FINGERPRINT_GEARS - 1))
            .replace("LENS_CITIZENS", str(FINGERPRINT_LENS_CITIZENS)))


def fingerprint_town_ops() -> list[dict[str, Any]]:
    """The edit.batch ops of the fingerprint town (module docstring): a ground, the Lens (the town's script), the
    citizens (a Kinematic root with an Animator and FINGERPRINT_CITIZEN_PARTS mesh parts with MaterialParameters) on a
    5-column grid 8 m apart, the props on a 25-column grid 1.5 m apart, the gears in a row and the buildings of
    FINGERPRINT_BUILDING_PARTS static boxes each on a 9-column grid 12 m apart."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Ground", "components": {
            "Transform": {"Translation": [0, -0.5, 0]}, "BoxCollider": {"HalfExtents": [200, 0.5, 200]}}}},
        {"method": "entity.create", "params": {"name": "Lens", "components": {
            "Script": {"Scripts": [{"Script": FINGERPRINT_SCRIPT}]}}}},
    ]
    for index in range(FINGERPRINT_CITIZENS):
        name = f"Citizen{index:02}"
        ops.append({"method": "entity.create", "params": {"name": name, "components": {
            "Transform": {"Translation": [(index % 5) * 8.0, 0.9, (index // 5) * 8.0]},
            "RigidBody": {"Type": "Kinematic"}, "BoxCollider": {"HalfExtents": [0.3, 0.9, 0.3]},
            "Animator": {"Layers": [{"Clip": FINGERPRINT_CLIP, "Loop": True}]}}}})
        for part in range(FINGERPRINT_CITIZEN_PARTS):
            ops.append({"method": "entity.create", "params": {
                "name": f"Part{part}", "parent": f"/{name}", "components": {
                "Transform": {"Translation": [0.1 * part - 0.4, 0.2 * part - 0.8, 0], "Scale": [0.2, 0.2, 0.2]},
                "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH}, "MaterialParameters": {}}}})
    for index in range(FINGERPRINT_PROPS):
        ops.append({"method": "entity.create", "params": {"name": f"Prop{index:03}", "components": {
            "Transform": {"Translation": [-60 + (index % 25) * 1.5, 0.25, 60 + (index // 25) * 1.5]},
            "RigidBody": {"Type": "Dynamic"}, "BoxCollider": {"HalfExtents": [0.25, 0.25, 0.25]}}}})
    for index in range(FINGERPRINT_GEARS):
        ops.append({"method": "entity.create", "params": {"name": f"Gear{index:02}", "components": {
            "Transform": {"Translation": [-60 + index * 2.0, 1.0, -60]}, "RigidBody": {"Type": "Kinematic"},
            "BoxCollider": {"HalfExtents": [0.8, 0.8, 0.1]}}}})
    for index in range(FINGERPRINT_BUILDINGS):
        name = f"Building{index:02}"
        ops.append({"method": "entity.create", "params": {"name": name, "components": {
            "Transform": {"Translation": [60 + (index % 9) * 12.0, 0, -60 + (index // 9) * 12.0]}}}})
        for part in range(FINGERPRINT_BUILDING_PARTS):
            ops.append({"method": "entity.create", "params": {
                "name": f"Part{part:02}", "parent": f"/{name}", "components": {
                "Transform": {"Translation": [(part % 4) * 2.0, 1.0 + (part // 4) * 2.0, 0]},
                "BoxCollider": {"HalfExtents": [1, 1, 1]}, "MeshRenderer": {"Mesh": BUILTIN_CUBE_MESH}}}})
    return ops


def fingerprint_town_batches() -> list[list[dict[str, Any]]]:
    """fingerprint_town_ops in order, in edit.batch calls of at most EDIT_BATCH_OPS ops."""
    ops = fingerprint_town_ops()
    return [ops[start:start + EDIT_BATCH_OPS] for start in range(0, len(ops), EDIT_BATCH_OPS)]


def water_buoyancy_ops() -> list[dict[str, Any]]:
    """The edit.batch ops of water/Buoyancy64/tickMs's scene: an Ocean with a three-wave swell, then WATER_BOATS Dynamic
    400 kg boats on an 8-column grid 6 m apart, each with a Buoyancy and four 1 m x 0.6 m x 0.8 m box pontoons on child
    entities."""
    swell = [{"Direction": 10, "Wavelength": 24, "Amplitude": 0.6, "Steepness": 0.6},
             {"Direction": 75, "Wavelength": 9, "Amplitude": 0.2, "Steepness": 0.8, "Speed": 3},
             {"Direction": -40, "Wavelength": 4, "Amplitude": 0.05, "Steepness": 1}]
    ops: list[dict[str, Any]] = [{"method": "entity.create",
                                  "params": {"name": "PerfSea", "components": {"Water": {"Waves": swell}}}}]
    for index in range(WATER_BOATS):
        name = f"PerfBoat{index:02}"
        ops.append({"method": "entity.create",
                    "params": {"name": name, "components": {
                        "Transform": {"Translation": [(index % 8) * 6.0, 0.3, (index // 8) * 6.0]},
                        "RigidBody": {"Type": "Dynamic", "Mass": 400}, "Buoyancy": {}}}})
        for pontoon, offset in enumerate(([-1.5, 0, -0.8], [1.5, 0, -0.8], [-1.5, 0, 0.8], [1.5, 0, 0.8])):
            ops.append({"method": "entity.create",
                        "params": {"name": f"Pontoon{pontoon}", "parent": f"/{name}", "components": {
                            "Transform": {"Translation": offset}, "BoxCollider": {"HalfExtents": [0.5, 0.3, 0.4]}}}})
    return ops


def joints_clock_ops() -> list[dict[str, Any]]:
    """The edit.batch ops of joints/Mechanisms/tickMs's additions to the Mechanisms scene: a Clock group of
    JOINTS_CLOCK_GEARS 1 kg spheres 1 m apart behind the lock, each on a HingeJoint about Z to the world, each after the
    first coupled to the one before by a GearJoint (ratio -1, VelocitySteps JOINTS_CLOCK_STEPS) on its own entity, the
    first driven at JOINTS_CLOCK_SPEED; and the funicular's drum and the mine cart set going."""
    ops: list[dict[str, Any]] = [{"method": "entity.create",
                                  "params": {"name": "Clock", "components": {"Transform": {}}}}]
    for index in range(JOINTS_CLOCK_GEARS):
        hinge: dict[str, Any] = {"Axis": [0, 0, 1]}
        if index == 0:
            hinge.update({"Motor": "Velocity", "MotorTargetVelocity": JOINTS_CLOCK_SPEED, "MotorMaxTorque": 1000})
        ops.append({"method": "entity.create", "params": {"name": f"Gear{index:02}", "parent": "/Clock", "components": {
            "Transform": {"Translation": [float(index), 2.0, -6.0]}, "RigidBody": {"Type": "Dynamic", "Mass": 1},
            "SphereCollider": {"Radius": 0.4}, "HingeJoint": hinge}}})
        if index > 0:
            coupling = {"Hinge": f"/Clock/Gear{index:02}", "ConnectedHinge": f"/Clock/Gear{index - 1:02}", "Ratio": -1,
                        "VelocitySteps": JOINTS_CLOCK_STEPS}
            ops.append({"method": "entity.create", "params": {"name": f"Mesh{index:02}", "parent": "/Clock",
                                                               "components": {"GearJoint": coupling}}})
    ops.append({"method": "entity.update", "params": {"entity": "/Funicular/Drum",
                                                       "components": {"HingeJoint": {"MotorTargetVelocity": 60}}}})
    ops.append({"method": "entity.update", "params": {"entity": "/Mine/Cart", "components": {
        "PathJoint": {"Motor": "Velocity", "MotorTargetVelocity": 2}}}})
    return ops


def ropes_ops(roped: bool) -> list[dict[str, Any]]:
    """The edit.batch ops of the ropes part's scenes: a ground, an overhanging 12 m x 1 m x 40 m static ledge 40 m up
    (its edge at X 2), a gusting Wind along Z, a 2,250 kg box (rotation locked, never asleep) hovered by PerfHover at
    ROPES_HOIST_START and drifting to ROPES_HOIST_AIM over the ledge, and a 300 kg load hanging ROPES_LENGTH m below it;
    with `roped` the hover holds the load by a Rope of that Length (SegmentLength ROPES_SEGMENT), else by a
    DistanceJoint of that MaxDistance, from the middle of its underside to the top of the load."""
    start = ROPES_HOIST_START
    hover: dict[str, Any] = {
        "Transform": {"Translation": start, "Scale": [3, 1.5, 3]},
        "RigidBody": {"Type": "Dynamic", "Mass": ROPES_HOIST_MASS, "LockRotation": [True, True, True],
                      "AllowSleeping": False},
        "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]},
        "Script": {"Scripts": [{"Script": ROPES_HOVER,
                                "Fields": {"LoadMass": ROPES_LOAD_MASS, "AimX": ROPES_HOIST_AIM}}]}}
    ends = {"ConnectedBody": "/Load", "Anchor": [0, -0.5, 0], "ConnectedAnchor": [0, 0.5, 0]}
    if roped:
        hover["Rope"] = {**ends, "Length": ROPES_LENGTH, "SegmentLength": ROPES_SEGMENT}
    else:
        hover["DistanceJoint"] = {**ends, "MaxDistance": ROPES_LENGTH}
    # The load's top hangs ROPES_LENGTH below the hover's underside (0.75 m below its centre).
    load_y = start[1] - 0.75 - ROPES_LENGTH - 0.3
    return [
        {"method": "entity.create", "params": {"name": "Ground", "components": {
            "Transform": {"Translation": [0, -0.5, 0], "Scale": [60, 1, 60]}, "RigidBody": {"Type": "Static"},
            "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}}},
        {"method": "entity.create", "params": {"name": "Ledge", "components": {
            "Transform": {"Translation": [-4, 40, 0], "Scale": [12, 1, 40]}, "RigidBody": {"Type": "Static"},
            "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}}},
        {"method": "entity.create", "params": {"name": "Gale", "components": {
            "Wind": {"Direction": [0, 0, 1], "Strength": 8, "GustStrength": 4, "GustFrequency": 0.2}}}},
        {"method": "entity.create", "params": {"name": "Load", "components": {
            "Transform": {"Translation": [start[0], load_y, start[2]], "Scale": [0.6, 0.6, 0.6]},
            "RigidBody": {"Type": "Dynamic", "Mass": ROPES_LOAD_MASS},
            "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}}}},
        {"method": "entity.create", "params": {"name": "Hoist", "components": hover}},
    ]


def audio_ops(effects: bool) -> list[dict[str, Any]]:
    """The edit.batch ops of the audio part's scenes: a primary listener at the origin and AUDIO_VOICES looping
    spatial voices of AUDIO_CLIP on a square grid AUDIO_SPACING apart around it, alternately in Sfx and Ambience; with
    `effects`, each voice also has an AudioSourceEffects (a low-pass, a high-pass and a send) and the listener stands
    inside a Cave zone."""
    ops: list[dict[str, Any]] = [{"method": "entity.create",
                                  "params": {"name": "Listener", "components": {"AudioListener": {"Primary": True}}}}]
    if effects:
        ops.append({"method": "entity.create",
                    "params": {"name": "Cave", "components": {"AudioReverbZone": {"HalfExtents": [40, 20, 40]}}}})
    side = round(AUDIO_VOICES ** 0.5)
    middle = (side - 1) / 2.0
    for index in range(AUDIO_VOICES):
        position = [(index % side - middle) * AUDIO_SPACING, 0.0, (index // side - middle) * AUDIO_SPACING]
        components: dict[str, Any] = {
            "Transform": {"Translation": position},
            "AudioSource": {"Clip": AUDIO_CLIP, "Loop": True, "PlayOnStart": True,
                            "Group": "Sfx" if index % 2 == 0 else "Ambience"}}
        if effects:
            components["AudioSourceEffects"] = {"LowPass": 4000, "HighPass": 100, "ReverbSend": 1.5}
        ops.append({"method": "entity.create", "params": {"name": f"PerfVoice{index:02}", "components": components}})
    return ops


def audio_town_ops() -> list[dict[str, Any]]:
    """The edit.batch ops of the audio part's town (module docstring): the walker, a primary AudioListener on the street
    at z = 0, and AUDIO_TOWN_COLUMNS x AUDIO_TOWN_ROWS buildings, each four static walls on the Default layer around two
    (every third building) or three AudioRooms side by side along X, a door on its south face and two windows on its
    north face as AudioPortals, and, in the first AUDIO_TOWN_VOICES buildings, a looping spatial voice of AUDIO_CLIP in
    its first room."""
    ops: list[dict[str, Any]] = [{"method": "entity.create", "params": {"name": "Listener", "components": {
        "Transform": {"Translation": [0, 1.6, 0]}, "AudioListener": {"Primary": True},
        "Script": {"Scripts": [{"Script": AUDIO_TOWN_WALKER}]}}}}]
    width, height, depth = AUDIO_TOWN_SIZE
    wall = AUDIO_TOWN_WALL
    for index in range(AUDIO_TOWN_COLUMNS * AUDIO_TOWN_ROWS):
        column, row = index % AUDIO_TOWN_COLUMNS, index // AUDIO_TOWN_COLUMNS
        x = (column - (AUDIO_TOWN_COLUMNS - 1) / 2.0) * AUDIO_TOWN_SPACING[0]
        z = (row - (AUDIO_TOWN_ROWS - 1) / 2.0) * AUDIO_TOWN_SPACING[1] + AUDIO_TOWN_SPACING[1] / 2.0
        name = f"Building{index:02}"
        sides = {"North": ([x, height / 2, z - depth / 2], [width / 2, height / 2, wall / 2]),
                 "South": ([x, height / 2, z + depth / 2], [width / 2, height / 2, wall / 2]),
                 "West": ([x - width / 2, height / 2, z], [wall / 2, height / 2, depth / 2]),
                 "East": ([x + width / 2, height / 2, z], [wall / 2, height / 2, depth / 2])}
        for side, (centre, half) in sides.items():
            ops.append({"method": "entity.create", "params": {"name": f"{name}{side}", "components": {
                "Transform": {"Translation": centre}, "BoxCollider": {"HalfExtents": half},
                "RigidBody": {"Type": "Static"}}}})
        rooms = 2 if index % 3 == 0 else 3
        inner = (width - 2 * wall) / rooms
        for room in range(rooms):
            room_x = x - width / 2 + wall + inner * (room + 0.5)
            ops.append({"method": "entity.create", "params": {"name": f"{name}Room{room}", "components": {
                "Transform": {"Translation": [room_x, height / 2, z]},
                "AudioRoom": {"HalfExtents": [inner / 2, height / 2 - wall, depth / 2 - wall / 2]}}}})
        openings = {"Door": [x, 1.1, z + depth / 2], "WindowWest": [x - width / 4, 2.0, z - depth / 2],
                    "WindowEast": [x + width / 4, 2.0, z - depth / 2]}
        for opening, centre in openings.items():
            ops.append({"method": "entity.create", "params": {"name": f"{name}{opening}", "components": {
                "Transform": {"Translation": centre},
                "AudioPortal": {"HalfExtents": [0.6, 1.0, wall / 2]}}}})
        if index < AUDIO_TOWN_VOICES:
            ops.append({"method": "entity.create", "params": {"name": f"{name}Voice", "components": {
                "Transform": {"Translation": [x - width / 2 + wall + inner / 2, 1.5, z]},
                "AudioSource": {"Clip": AUDIO_CLIP, "Loop": True, "PlayOnStart": True,
                                "Group": "Sfx" if index % 2 == 0 else "Ambience"}}}})
    return ops


def water_look_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the look part's sea: the Sky environment with SSR on, a shadowed sun, an Ocean at y = 0 with a
    four-wave swell over a 400 m built-in Plane 6 m down, and a perspective camera at WATER_ABOVE_POSE."""
    swell = [{"Direction": -80, "Wavelength": 60, "Amplitude": 0.3, "Steepness": 0.3},
             {"Direction": -95, "Wavelength": 16, "Amplitude": 0.18, "Steepness": 0.55, "Phase": 30},
             {"Direction": -60, "Wavelength": 7, "Amplitude": 0.06, "Steepness": 0.7, "Phase": 140},
             {"Direction": -120, "Wavelength": 3.2, "Amplitude": 0.025, "Steepness": 0.8, "Phase": 250}]
    return [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": "engine://Environments/Sky", "Intensity": 0.8, "ShowSkybox": True},
            "PostProcess": {"SsrEnabled": True}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": WATER_ABOVE_POSE,
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 60, "Clear": "Skybox"}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-40, 150, 0]}, "DirectionalLight": {"Intensity": 2.5, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Seabed", "components": {
            "Transform": {"Translation": [0, -6, 0], "Scale": [400, 1, 400]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
        {"method": "entity.create", "params": {"name": "Sea", "components": {"Water": {"Waves": swell}}}},
    ]


def mirror_room_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the planar reflections' room: a perspective camera at (0, 2, 7) looking down -Z, a 12 m floor
    with 12 props, a shadowed sun and a shadowed point light, the Studio environment, and three 3 x 2 m built-in Quad
    mirrors, each with a PlanarReflection at its default half resolution: on the back wall (z = -5, facing +Z) and on
    the side walls (x = -4 and x = 4 at z = -1, facing the room)."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": "engine://Environments/Studio", "Intensity": 0.6}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 2, 7], "EulerAngles": [-8, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 60, "FarClip": 60}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-50, 30, 0]}, "DirectionalLight": {"Intensity": 2, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Lamp", "components": {
            "Transform": {"Translation": [0, 3, 0]},
            "PointLight": {"Intensity": 30, "Range": 10, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Floor", "components": {
            "Transform": {"Scale": [12, 1, 12]}, "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
    ]
    for index in range(12):
        row, column = divmod(index, 4)
        mesh = "engine://Meshes/Sphere" if index % 2 else BUILTIN_CUBE_MESH
        ops.append({"method": "entity.create", "params": {"name": f"Prop{index}", "components": {
            "Transform": {"Translation": [-3.0 + column * 2.0, 0.5, -3.0 + row * 2.5],
                          "EulerAngles": [0, index * 15.0, 0]},
            "MeshRenderer": {"Mesh": mesh}}}})
    for name, translation, turn in (("MirrorBack", [0, 1.5, -5], 0), ("MirrorLeft", [-4, 1.5, -1], 90),
                                    ("MirrorRight", [4, 1.5, -1], -90)):
        ops.append({"method": "entity.create", "params": {"name": name, "components": {
            "Transform": {"Translation": translation, "EulerAngles": [0, turn, 0], "Scale": [3, 2, 1]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Quad", "Materials": ["Assets/Perf/Mirror.material"]},
            "PlanarReflection": {}}}})
    return ops


def static_scenery_ops() -> list[dict[str, Any]]:
    """entity.create ops of the static scenery (module docstring): the Static root, a perspective camera that sees the
    whole grid, a shadowed sun and the STATIC_PAIRS pairs under the root, each a root at its grid place and its child
    holding a built-in cube or sphere (alternating, so two keys)."""
    centre = (STATIC_COLUMNS - 1) * STATIC_SPACING / 2.0
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Scenery", "components": {"Static": {}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [centre, 60, centre + 170], "EulerAngles": [-20, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 60, "FarClip": 500}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-50, 30, 0]}, "DirectionalLight": {"Intensity": 2, "CastShadows": True}}}},
    ]
    for index in range(STATIC_PAIRS):
        row, column = divmod(index, STATIC_COLUMNS)
        name = f"Pair{index:05}"
        mesh = "engine://Meshes/Sphere" if (row + column) % 2 else BUILTIN_CUBE_MESH
        ops.append({"method": "entity.create", "params": {"name": name, "parent": "/Scenery", "components": {
            "Transform": {"Translation": [column * STATIC_SPACING, 0, row * STATIC_SPACING]}}}})
        ops.append({"method": "entity.create", "params": {"name": "Mesh", "parent": f"/Scenery/{name}", "components": {
            "Transform": {"Translation": [0, 0.5, 0]}, "MeshRenderer": {"Mesh": mesh}}}})
    return ops


def static_scenery_batches() -> list[list[dict[str, Any]]]:
    """static_scenery_ops in order, in edit.batch calls of at most EDIT_BATCH_OPS ops."""
    ops = static_scenery_ops()
    return [ops[start:start + EDIT_BATCH_OPS] for start in range(0, len(ops), EDIT_BATCH_OPS)]


def sky_cove_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the sky's cove: a perspective camera at (0, 2, 9) looking a little above the horizon, so the
    sky fills about half the view, a 40 m ground with 8 props, a shadowed Sun 40 degrees up and a Moon light, a Sky
    naming them with a cloud layer (Clouds 0.35) that does not drift (CloudSpeed 0: drifting clouds regenerate the sky's
    light every SkyCloudLightingStep second of simulation time, so a still sky's samples would meet some of those
    frames), automatic exposure, and a 16 x 4 x 16 m IrradianceVolume of 8 x 4 x 8 probes over the props."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "PostProcess": {"ExposureMode": "Auto", "SsaoEnabled": False}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 2, 9], "EulerAngles": [4, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 60, "Clear": "Skybox"}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-40, -30, 0]},
            "DirectionalLight": {"Intensity": 4, "LightAngle": 0.53, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Moon", "components": {
            "Transform": {"EulerAngles": [-35, 150, 0]},
            "DirectionalLight": {"Color": [0.75, 0.82, 1], "Intensity": 0.02, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Sky", "components": {
            "Sky": {"Sun": "/Sun", "Moon": "/Moon", "Clouds": 0.35, "CloudSpeed": [0, 0]}}}},
        {"method": "entity.create", "params": {"name": "Ground", "components": {
            "Transform": {"Scale": [40, 1, 40]}, "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
        {"method": "entity.create", "params": {"name": "Volume", "components": {
            "Transform": {"Translation": [0, 2, 0]},
            "IrradianceVolume": {"Size": [16, 4, 16], "ProbeCountX": SKY_PROBE_COUNTS[0],
                                 "ProbeCountY": SKY_PROBE_COUNTS[1], "ProbeCountZ": SKY_PROBE_COUNTS[2]}}}},
    ]
    for index in range(8):
        row, column = divmod(index, 4)
        mesh = "engine://Meshes/Sphere" if index % 2 else BUILTIN_CUBE_MESH
        ops.append({"method": "entity.create", "params": {"name": f"Prop{index}", "components": {
            "Transform": {"Translation": [-4.5 + column * 3.0, 0.5, -3.0 + row * 3.0],
                          "EulerAngles": [0, index * 20.0, 0]},
            "MeshRenderer": {"Mesh": mesh}}}})
    return ops


def forest_jitter(column: int, row: int, scale: float) -> float:
    """A fixed offset in [-scale, scale] of the grid cell (column, row), from integer arithmetic alone."""
    return ((column * 37 + row * 91) % 17 - 8) / 8.0 * scale


def forest_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the forest: a perspective camera at (0, 14, 520) looking across it down -Z, a sun with
    cascades, a gale, the Sky environment, a FOREST_EXTENT plane, then FOREST_TREE_COLUMNS x FOREST_TREE_ROWS trees
    (2,000) and FOREST_ROCK_COLUMNS x FOREST_ROCK_ROWS rocks (4,000) on jittered grids over the plane, each turned and
    the rocks scaled from 0.4 to 0.8, naming FOREST_TREE_MESH and FOREST_ROCK_MESH by path."""
    half = FOREST_EXTENT / 2
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": "engine://Environments/Sky", "Intensity": 0.8}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 14, half + 20], "EulerAngles": [-6, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 50, "FarClip": 3000}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-40, 30, 0]}, "DirectionalLight": {"Intensity": 2.5, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Gale", "components": {
            "Wind": {"Direction": [1, 0, 0.3], "Strength": 20, "GustStrength": 6}}}},
        {"method": "entity.create", "params": {"name": "Ground", "components": {
            "Transform": {"Scale": [FOREST_EXTENT, 1, FOREST_EXTENT]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
    ]
    tree_x = FOREST_EXTENT / FOREST_TREE_COLUMNS
    tree_z = FOREST_EXTENT / FOREST_TREE_ROWS
    for index in range(FOREST_TREE_COLUMNS * FOREST_TREE_ROWS):
        row, column = divmod(index, FOREST_TREE_COLUMNS)
        ops.append({"method": "entity.create", "params": {"name": f"Tree{index:04d}", "components": {
            "Transform": {"Translation": [-half + (column + 0.5) * tree_x + forest_jitter(column, row, tree_x * 0.3), 0,
                                          -half + (row + 0.5) * tree_z + forest_jitter(row, column, tree_z * 0.3)],
                          "EulerAngles": [0, (index * 47) % 360, 0]},
            "MeshRenderer": {"Mesh": FOREST_TREE_MESH}}}})
    rock_x = FOREST_EXTENT / FOREST_ROCK_COLUMNS
    rock_z = FOREST_EXTENT / FOREST_ROCK_ROWS
    for index in range(FOREST_ROCK_COLUMNS * FOREST_ROCK_ROWS):
        row, column = divmod(index, FOREST_ROCK_COLUMNS)
        scale = 0.4 + 0.1 * ((column * 7 + row * 3) % 5)
        ops.append({"method": "entity.create", "params": {"name": f"Rock{index:04d}", "components": {
            "Transform": {"Translation": [-half + (column + 0.5) * rock_x + forest_jitter(row, column, rock_x * 0.4), 0,
                                          -half + (row + 0.5) * rock_z + forest_jitter(column, row, rock_z * 0.4)],
                          "EulerAngles": [0, (index * 29) % 360, 0], "Scale": [scale, scale, scale]},
            "MeshRenderer": {"Mesh": FOREST_ROCK_MESH}}}})
    return ops


def landfall_ops(offset: tuple[float, float, float] = (0.0, 0.0, 0.0)) -> list[dict[str, Any]]:
    """edit.batch ops of Landfall26k: the forest's camera, sun with cascades, gale and Sky environment, a Navigation
    of FOLIAGE_NAVIGATION_CELL cells, and the Landfall terrain, FOLIAGE_EXTENT a side at (-500, 0, -500) over the flat
    FOLIAGE_HEIGHTFIELD, with a TerrainCollider and a Foliage of three layers whose Spacing gives FOLIAGE_GRID cells a
    side at density 1, one instance in each: grass cones without shadows that fade out before
    FOLIAGE_GRASS_CULL_DISTANCE, the forest's trees with capsule trunks, and its rocks with mesh colliders scaled 0.4
    to 0.8, the meshes named by path. `offset` translates the camera, the walker and the island (M68's corner set,
    FOLIAGE_CORNER); the sun, the gale and the environment have no position."""
    half = FOLIAGE_EXTENT / 2

    def at(x: float, y: float, z: float) -> list[float]:
        return [x + offset[0], y + offset[1], z + offset[2]]
    grass, trees, rocks = (FOLIAGE_EXTENT / cells for cells in FOLIAGE_GRID)
    layers = [
        {"Mesh": "engine://Meshes/Cone", "CastShadows": False, "CullDistance": FOLIAGE_GRASS_CULL_DISTANCE,
         "Spacing": grass, "MinScale": 0.4, "MaxScale": 0.7, "Seed": 1},
        {"Mesh": FOREST_TREE_MESH, "Collider": "Capsule", "ColliderRadius": 0.15, "ColliderHeight": 2, "Spacing": trees,
         "Seed": 2},
        {"Mesh": FOREST_ROCK_MESH, "Collider": "Mesh", "Spacing": rocks, "MinScale": 0.4, "MaxScale": 0.8, "Seed": 3},
    ]
    return [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": "engine://Environments/Sky", "Intensity": 0.8}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": at(0, 14, half + 20), "EulerAngles": [-6, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 50, "FarClip": 3000}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-40, 30, 0]}, "DirectionalLight": {"Intensity": 2.5, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Gale", "components": {
            "Wind": {"Direction": [1, 0, 0.3], "Strength": 20, "GustStrength": 6}}}},
        {"method": "entity.create", "params": {"name": "Walker", "components": {
            "Transform": {"Translation": at(0, 0.02, half - 80)}, "CharacterController": {},
            "Script": {"Scripts": [{"Script": FOLIAGE_WALKER}]}}}},
        {"method": "entity.create", "params": {"name": "Navigation", "components": {
            "Navigation": {"CellSize": FOLIAGE_NAVIGATION_CELL, "CellHeight": FOLIAGE_NAVIGATION_CELL / 2}}}},
        {"method": "entity.create", "params": {"name": "Landfall", "components": {
            "Transform": {"Translation": at(-half, 0, -half)},
            "Terrain": {"Heightfield": FOLIAGE_HEIGHTFIELD, "Size": [FOLIAGE_EXTENT, FOLIAGE_EXTENT],
                        "HeightScale": 50},
            "TerrainCollider": {}, "Foliage": {"Layers": layers}}}},
    ]


def origin_move_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the origin move's layers (module docstring; the W68.3 review's finding 2), added unsaved to the
    corner scene for its session: the gale destroyed (a shadow map holding a swaying caster renders again every frame,
    Architecture §8.7, so a map near a tree would never be reused); rain, a Weather of FOLIAGE_ORIGIN_MOVE_RAIN_AREA,
    whose precipitation occlusion face holds the island's casters and terrain around the camera; and, among the island's
    trees, rocks and terrain, FOLIAGE_ORIGIN_MOVE_LAMPS shadowed point lights 2.5 m above the ground and as many
    shadowed spot lights 6 m above it looking down, in rows FOLIAGE_ORIGIN_MOVE_LAMP_SPACING apart from 28 m ahead of
    landfall_ops' camera, FOLIAGE_ORIGIN_MOVE_LAMP_COLUMNS a row as far apart about the middle of the camera's steps,
    each spot half a row beyond its point light, the first row of point lights ten times as bright as the others (the
    four full-size point shadows, which keep their tier while the camera steps), and each lamp with a 3.5 m pole 1.5 m
    east of it under the Static root Lamps."""
    half = FOLIAGE_EXTENT / 2
    middle = FOLIAGE_CORNER[0] + FOLIAGE_ORIGIN_MOVE_START + FOLIAGE_ORIGIN_MOVE_STEP * FOLIAGE_ORIGIN_MOVE_TICKS / 2
    camera = FOLIAGE_CORNER[2] + half + 20  # landfall_ops' camera's z
    ops: list[dict[str, Any]] = [
        {"method": "entity.destroy", "params": {"entities": ["/Gale"]}},
        {"method": "entity.create", "params": {"name": "Rain", "components": {
            "Weather": {"Precipitation": "Rain", "Area": FOLIAGE_ORIGIN_MOVE_RAIN_AREA}}}},
        {"method": "entity.create", "params": {"name": "Lamps", "components": {"Static": {}}}},
    ]
    for index in range(FOLIAGE_ORIGIN_MOVE_LAMPS):
        row, column = divmod(index, FOLIAGE_ORIGIN_MOVE_LAMP_COLUMNS)
        x = middle + (column - (FOLIAGE_ORIGIN_MOVE_LAMP_COLUMNS - 1) / 2) * FOLIAGE_ORIGIN_MOVE_LAMP_SPACING
        z = camera - 28.0 - row * FOLIAGE_ORIGIN_MOVE_LAMP_SPACING
        spot = z - FOLIAGE_ORIGIN_MOVE_LAMP_SPACING / 2
        ops += [
            {"method": "entity.create", "params": {"name": f"PointLamp{index:02}", "components": {
                "Transform": {"Translation": [x, 2.5, z]},
                "PointLight": {"Intensity": 40 if row == 0 else 4, "Range": 7, "CastShadows": True}}}},
            {"method": "entity.create", "params": {"name": f"SpotLamp{index:02}", "components": {
                "Transform": {"Translation": [x, 6, spot], "EulerAngles": [-90, 0, 0]},
                "SpotLight": {"Intensity": 60, "Range": 10, "InnerConeAngle": 20, "OuterConeAngle": 30,
                              "CastShadows": True}}}},
        ]
        for name, lamp in (("PointPole", z), ("SpotPole", spot)):
            ops.append({"method": "entity.create", "params": {
                "name": f"{name}{index:02}", "parent": "/Lamps", "components": {
                    "Transform": {"Translation": [x + 1.5, 1.75, lamp], "Scale": [0.25, 3.5, 0.25]},
                    "MeshRenderer": {"Mesh": "engine://Meshes/Cylinder"}}}})
    return ops


def minimap_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the minimap's island (module docstring): the post-processing with automatic exposure, the main
    camera (CameraLayers {Default}) looking across the island, the minimap camera straight above it (orthographic,
    its CameraTarget MINIMAP_SIZE square at MINIMAP_INTERVAL on the Simple path, CameraLayers MINIMAP_LAYERS), a
    shadowed sun and a Sky naming it, a Rectangle sea, the Static root Island with its ground and MINIMAP_PROP_COLUMNS x
    MINIMAP_PROP_ROWS props, the Meadow (M49's Foliage: a flat terrain of MINIMAP_FOLIAGE_SIZE 5 cm under the ground,
    over MINIMAP_FOLIAGE_HEIGHTFIELD, with one layer of cones without shadows whose Spacing gives
    MINIMAP_FOLIAGE_INSTANCES cells at density 1, which foliage.edit fills later), the RenderLayer "Minimap" root Icons
    with MINIMAP_ICONS icons, the spawner's entity (its script comes later) and the Screen canvas Hud whose raw image
    shows the minimap camera in the top right corner."""
    half_x = (MINIMAP_PROP_COLUMNS - 1) * MINIMAP_PROP_SPACING / 2.0
    half_z = (MINIMAP_PROP_ROWS - 1) * MINIMAP_PROP_SPACING / 2.0
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "PostProcess": {"ExposureMode": "Auto", "SsaoEnabled": False}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 30, half_z + 70], "EulerAngles": [-18, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 55, "FarClip": 500,
                       "Clear": "Skybox"},
            "CameraLayers": {"Layers": ["Default"]}}}},
        {"method": "entity.create", "params": {"name": "MinimapCamera", "components": {
            "Transform": {"Translation": [0, 120, 0], "EulerAngles": [-90, 0, 0]},
            "Camera": {"Projection": "Orthographic", "OrthographicSize": 70, "NearClip": 1, "FarClip": 200,
                       "Clear": "Skybox"},
            "CameraTarget": {"Width": MINIMAP_SIZE, "Height": MINIMAP_SIZE, "UpdateInterval": MINIMAP_INTERVAL},
            "CameraLayers": {"Layers": MINIMAP_LAYERS}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-45, 30, 0]}, "DirectionalLight": {"Intensity": 3, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Sky", "components": {"Sky": {"Sun": "/Sun"}}}},
        {"method": "entity.create", "params": {"name": "Sea", "components": {
            "Water": {"Shape": "Rectangle", "Size": [320, 320], "Depth": 6}}}},
        {"method": "entity.create", "params": {"name": "Island", "components": {
            "Transform": {"Translation": [0, 0.4, 0]}, "Static": {}}}},
        {"method": "entity.create", "params": {"name": "Ground", "parent": "/Island", "components": {
            "Transform": {"Scale": [2 * half_x + 10, 1, 2 * half_z + 10]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Plane"}}}},
    ]
    for index in range(MINIMAP_PROP_COLUMNS * MINIMAP_PROP_ROWS):
        row, column = divmod(index, MINIMAP_PROP_COLUMNS)
        mesh = "engine://Meshes/Sphere" if (row + column) % 2 else BUILTIN_CUBE_MESH
        ops.append({"method": "entity.create", "params": {"name": f"Prop{index:04}", "parent": "/Island",
                                                          "components": {
            "Transform": {"Translation": [-half_x + column * MINIMAP_PROP_SPACING, 0.5,
                                          -half_z + row * MINIMAP_PROP_SPACING],
                          "EulerAngles": [0, (index * 37) % 360, 0]},
            "MeshRenderer": {"Mesh": mesh}}}})
    size_x, size_z = MINIMAP_FOLIAGE_SIZE
    ops.append({"method": "entity.create", "params": {"name": MINIMAP_FOLIAGE_ENTITY.lstrip("/"), "components": {
        "Transform": {"Translation": [-size_x / 2.0, 0.35, -size_z / 2.0]},
        "Terrain": {"Heightfield": MINIMAP_FOLIAGE_HEIGHTFIELD, "Size": [size_x, size_z]},
        "Foliage": {"Layers": [{"Mesh": "engine://Meshes/Cone", "CastShadows": False,
                                "Spacing": MINIMAP_FOLIAGE_SPACING, "MinScale": 0.6, "MaxScale": 1.0, "Seed": 7}]}}}})
    ops.append({"method": "entity.create", "params": {"name": "Icons", "components": {
        "Transform": {"Translation": [0, 20, 0]}, "RenderLayer": {"Layer": "Minimap"}}}})
    for index in range(MINIMAP_ICONS):
        row, column = divmod(index, 4)
        ops.append({"method": "entity.create", "params": {"name": f"Icon{index:02}", "parent": MINIMAP_ICONS_ROOT,
                                                          "components": {
            "Transform": {"Translation": [-45 + column * 30, 0, -36 + row * 24], "Scale": [5, 1, 5]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Sphere", "CastShadows": False}}}})
    ops += [
        {"method": "entity.create", "params": {"name": "Spawner", "components": {}}},
        {"method": "entity.create", "params": {"name": "Hud", "components": {"UiCanvas": {}}}},
        {"method": "entity.create", "params": {"name": "Minimap", "parent": "/Hud", "components": {
            "UiRect": {"AnchorMin": [1, 0], "AnchorMax": [1, 0], "Pivot": [1, 0], "Position": [-24, 24],
                       "Size": [MINIMAP_SIZE, MINIMAP_SIZE]},
            "UiRawImage": {"Camera": "/MinimapCamera"}}}},
    ]
    return ops


def minimap_batches() -> list[list[dict[str, Any]]]:
    """minimap_ops in order, in edit.batch calls of at most EDIT_BATCH_OPS ops."""
    ops = minimap_ops()
    return [ops[start:start + EDIT_BATCH_OPS] for start in range(0, len(ops), EDIT_BATCH_OPS)]


def round_minimap_ops() -> list[dict[str, Any]]:
    """edit.batch ops that make M52's minimap round (module docstring, decision 3I's workload): Round, an Ellipse UiMask
    with its ring image in the minimap's place on the Hud, the minimap's raw image moved under it and stretched over it,
    ROUND_MINIMAP_ICONS icons turned to face out on a circle crossing the ellipse's edge, and the compass rose, which
    ROUND_MINIMAP_TURNER turns every tick."""
    stretch = {"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [0, 0]}
    centre = MINIMAP_SIZE / 2.0
    radius = ROUND_MINIMAP_ICON_RADIUS * MINIMAP_SIZE
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Round", "parent": "/Hud", "components": {
            "UiRect": {"AnchorMin": [1, 0], "AnchorMax": [1, 0], "Pivot": [1, 0], "Position": [-24, 24],
                       "Size": [MINIMAP_SIZE, MINIMAP_SIZE]},
            "UiImage": {"Color": ROUND_MINIMAP_RING_COLOR}, "UiMask": {"Shape": "Ellipse"}}}},
        {"method": "entity.reparent", "params": {"entity": "/Hud/Minimap", "parent": "/Hud/Round"}},
        {"method": "entity.update", "params": {"entity": "/Hud/Round/Minimap", "components": {"UiRect": stretch}}},
    ]
    for index in range(ROUND_MINIMAP_ICONS):
        angle = 360.0 * index / ROUND_MINIMAP_ICONS
        turn = math.radians(angle)
        position = [round(centre + radius * math.sin(turn), 3), round(centre - radius * math.cos(turn), 3)]
        ops.append({"method": "entity.create", "params": {"name": f"RoundIcon{index}", "parent": "/Hud/Round",
                                                          "components": {
            "UiRect": {"AnchorMin": [0, 0], "AnchorMax": [0, 0], "Pivot": [0.5, 0.5], "Position": position,
                       "Size": [20, 20]},
            "UiImage": {"Color": [1, 0.8, 0.2, 1]}, "UiRotation": {"Angle": angle}}}})
    ops.append({"method": "entity.create", "params": {"name": "Rose", "parent": "/Hud/Round", "components": {
        "UiRect": {"AnchorMin": [0.5, 0.5], "AnchorMax": [0.5, 0.5], "Pivot": [0.5, 0.5], "Size": [96, 96]},
        "UiImage": {"Color": [1, 1, 1, 0.6]}, "UiRotation": {},
        "Script": {"Scripts": [{"Script": ROUND_MINIMAP_TURNER}]}}}})
    return ops


def terrain_heightmap() -> bytes:
    """The terrain part's RAW heightmap: TERRAIN_RESOLUTION x TERRAIN_RESOLUTION little-endian 16-bit samples, row z
    first, of TERRAIN_RIDGES summed (each amplitude times (1 - |sin|)^2 of its direction's phase: sharp crests and wide
    valleys), scaled to the full 16-bit range."""
    side = TERRAIN_RESOLUTION
    # sin(a x + b z + c) = sin(a x) cos(b z + c) + cos(a x) sin(b z + c): each ridge's terms along a row and a column.
    terms = []
    for _amplitude, cycles, degrees, phase in TERRAIN_RIDGES:
        a = 2 * math.pi * cycles * math.cos(math.radians(degrees)) / (side - 1)
        b = 2 * math.pi * cycles * math.sin(math.radians(degrees)) / (side - 1)
        terms.append(([math.sin(a * x) for x in range(side)], [math.cos(a * x) for x in range(side)],
                      [math.sin(b * z + phase) for z in range(side)], [math.cos(b * z + phase) for z in range(side)]))
    total = sum(ridge[0] for ridge in TERRAIN_RIDGES)
    samples = array.array("H")
    for z in range(side):
        row = [0.0] * side
        for (amplitude, _cycles, _degrees, _phase), (sin_x, cos_x, sin_z, cos_z) in zip(TERRAIN_RIDGES, terms):
            sz, cz = sin_z[z], cos_z[z]
            for x in range(side):
                ridge = 1.0 - abs(sin_x[x] * cz + cos_x[x] * sz)
                row[x] += amplitude * ridge * ridge
        samples.extend(min(65535, int(height / total * 65535.0 + 0.5)) for height in row)
    if sys.byteorder != "little":
        samples.byteswap()
    return samples.tobytes()


def terrain_layers() -> list[dict[str, Any]]:
    """The island's eight layers: each the checker and the flat normal map as its own under a tint of its own, layers 4
    and 6 Triplanar (rock and cliff)."""
    tints = ([0.3, 0.5, 0.2], [0.78, 0.7, 0.5], [0.36, 0.27, 0.2], [0.2, 0.34, 0.14], [0.5, 0.48, 0.45],
             [0.93, 0.95, 0.97], [0.42, 0.38, 0.34], [0.6, 0.55, 0.4])
    return [{"BaseColorMap": "engine://Textures/Checker", "NormalMap": "engine://Textures/FlatNormal", "Tint": tint,
             "Tiling": 8.0, "Triplanar": index in (4, 6)} for index, tint in enumerate(tints)]


def terrain_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the terrain part's island (module docstring): the bloom for the reference row, a camera on its
    southern edge looking across it, a sun 15 degrees high with four cascades out to 400 m and the 1 km terrain of
    TERRAIN_HEIGHTFIELD with its eight layers, casting."""
    half = TERRAIN_EXTENT / 2
    return [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": None, "FallbackColor": [0.35, 0.4, 0.48]},
            "PostProcess": {"BloomEnabled": True}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, TERRAIN_HEIGHT_SCALE * 0.8, half + 20], "EulerAngles": [-10, 0, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 50, "FarClip": 3000}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-15, 40, 0]},
            "DirectionalLight": {"Intensity": 3, "CastShadows": True, "CascadeCount": 4, "ShadowDistance": 400}}}},
        {"method": "entity.create", "params": {"name": TERRAIN_ENTITY.removeprefix("/"), "components": {
            "Transform": {"Translation": [-half, 0, -half]},
            "Terrain": {"Heightfield": TERRAIN_HEIGHTFIELD, "Size": [TERRAIN_EXTENT, TERRAIN_EXTENT],
                        "HeightScale": TERRAIN_HEIGHT_SCALE, "Layers": terrain_layers(), "CastShadows": True,
                        "TriplanarSlope": TERRAIN_TRIPLANAR_SLOPE}}}},
    ]


def terrain_paint_strokes() -> list[dict[str, Any]]:
    """terrain.edit strokes painting layers 1 to 7 in patches over the island, 150 m across at the 16 points of a 4 x 4
    grid of 250 m, point i taking layer i % 7 + 1, so both splat maps weigh their layers across the view."""
    half = TERRAIN_EXTENT / 2
    strokes: list[dict[str, Any]] = []
    for layer in range(1, 8):
        points = [[-half + 125 + 250 * column, 0, -half + 125 + 250 * row]
                  for row in range(4) for column in range(4) if (row * 4 + column) % 7 == layer - 1]
        strokes.append({"entity": TERRAIN_ENTITY, "tool": "Paint", "layer": layer, "points": points, "radius": 75,
                        "strength": 1})
    return strokes


def decals_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the decals part's dune (module docstring): the bloom for the reference row, a camera above the
    dune's near side looking across it at both layers, a sun, the DECALS_EXTENT terrain of DECALS_HEIGHTFIELD,
    DECALS_CUBES cubes on it, the DecalSet DECALS_PLACER fills and DECALS_TRAILS trails DECALS_CIRCLER moves, the set
    and the trails on the Effects layer."""
    half = DECALS_EXTENT / 2
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": None, "FallbackColor": [0.35, 0.4, 0.48]},
            "PostProcess": {"BloomEnabled": True}}}},
        {"method": "entity.create", "params": {"name": DECALS_CAMERA.removeprefix("/"), "components": {
            "Transform": {"Translation": DECALS_CAMERA_POSITION, "EulerAngles": [DECALS_CAMERA_PITCH, 0, 0]},
            "Camera": {"Primary": True, "VerticalFov": DECALS_CAMERA_FOV, "FarClip": 1000},
            "CameraLayers": {"Layers": DECALS_LAYERS}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-40, 30, 0]}, "DirectionalLight": {"Intensity": 3, "CastShadows": True}}}},
        {"method": "entity.create", "params": {"name": "Dune", "components": {
            "Transform": {"Translation": [-half, 0, -half]},
            "Terrain": {"Heightfield": DECALS_HEIGHTFIELD, "Size": [DECALS_EXTENT, DECALS_EXTENT],
                        "HeightScale": DECALS_HEIGHT_SCALE,
                        "Layers": [{"Tint": [0.78, 0.67, 0.5], "Roughness": 0.95}]}}}},
        {"method": "entity.create", "params": {"name": "Tracks", "components": {
            "DecalSet": {"Material": DECALS_MATERIAL, "Capacity": 1024, "Lifetime": 0},
            "RenderLayer": {"Layer": "Effects"},
            "Script": {"Scripts": [{"Script": DECALS_PLACER}]}}}},
    ]
    for index in range(DECALS_CUBES):
        ops.append({"method": "entity.create", "params": {"name": f"Cube{index}", "components": {
            "Transform": {"Translation": [-30 + (index % 5) * 15, 1, 20 - (index // 5) * 18], "Scale": [2, 2, 2]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}})
    for index in range(DECALS_TRAILS):
        ops.append({"method": "entity.create", "params": {"name": f"Trail{index}", "components": {
            "Transform": {"Translation": [-18 + index * 12, 2, 5]},
            "Trail": {"Lifetime": 2, "Width": 0.4, "Color": [1, 0.9, 0.7, 0.8]},
            "RenderLayer": {"Layer": "Effects"},
            "Script": {"Scripts": [{"Script": DECALS_CIRCLER}]}}}})
    return ops


def decals_placements() -> list[tuple[float, float]]:
    """The world X and Z of DECALS_PLACER_SOURCE's prints, in its order (its heights are the terrain's)."""
    return [(DECALS_ROW_START + row * DECALS_ROW_STEP + (index % 20 - 10) * 0.08,
             DECALS_TRACK_START - index * DECALS_SPACING)
            for row in range(DECALS_ROWS) for index in range(DECALS_PER_ROW)]


def decals_dune_stroke() -> dict[str, Any]:
    """The terrain.edit stroke raising the decals part's dune: a ridge across the terrain 15 m beyond the camera's view
    centre."""
    return {"entity": "/Dune", "tool": "Raise", "points": [[x, 0, -15] for x in range(-60, 61, 4)], "radius": 12,
            "strength": 1}


def weather_world_ops() -> list[dict[str, Any]]:
    """edit.batch ops of particles/World4096/stepMs's scene (module docstring): a camera, a Wind, an Ocean
    WEATHER_WORLD_OCEAN_HEIGHT up, the 1 km island of WEATHER_WORLD_HEIGHTFIELD and the emitter: 4,096 particles of a
    2 s lifetime thrown down from a flat box 90 m up over the whole island, bouncing off the terrain and the water and
    carried by the wind."""
    half = TERRAIN_EXTENT / 2
    return [
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, TERRAIN_HEIGHT_SCALE * 1.5, half + 50], "EulerAngles": [-20, 0, 0]},
            "Camera": {"Primary": True, "VerticalFov": 50, "FarClip": 3000}}}},
        {"method": "entity.create", "params": {"name": "Gale", "components": {
            "Wind": {"Direction": [0.8, 0, 0.6], "Strength": 8, "GustStrength": 3}}}},
        {"method": "entity.create", "params": {"name": "Sea", "components": {
            "Transform": {"Translation": [0, WEATHER_WORLD_OCEAN_HEIGHT, 0]},
            "Water": {"Waves": [{"Direction": 30, "Wavelength": 40, "Amplitude": 0.6, "Steepness": 0.4},
                                {"Direction": 75, "Wavelength": 12, "Amplitude": 0.2, "Steepness": 0.5}]}}}},
        {"method": "entity.create", "params": {"name": "Island", "components": {
            "Transform": {"Translation": [-half, 0, -half]},
            "Terrain": {"Heightfield": WEATHER_WORLD_HEIGHTFIELD, "Size": [TERRAIN_EXTENT, TERRAIN_EXTENT],
                        "HeightScale": TERRAIN_HEIGHT_SCALE}}}},
        {"method": "entity.create", "params": {"name": WEATHER_WORLD_EMITTER.removeprefix("/"), "components": {
            "Transform": {"Translation": [0, TERRAIN_HEIGHT_SCALE * 0.75, 0], "EulerAngles": [-90, 0, 0]},
            "ParticleEmitter": {"Rate": WEATHER_WORLD_PARTICLES / 2, "MaxParticles": WEATHER_WORLD_PARTICLES,
                                "Lifetime": [2, 2], "Speed": [30, 60], "Size": [0.2, 0.4], "Shape": "Box",
                                "BoxHalfExtents": [half - 10, half - 10, 1], "Acceleration": [0, -9.81, 0]},
            "ParticleWorld": {"Response": "Bounce", "Bounce": 0.4, "Friction": 0.3, "WindInfluence": 1}}}},
    ]


def storm_ops() -> list[dict[str, Any]]:
    """edit.batch ops of weather/Storm/gpuMs's harbour (module docstring): the bloom for the reference row, a camera
    with the StormDolly over the harbour's south-west corner looking north and down, a sun with cascades, the rain at
    Rate 1 with splashes, the 200 m ground of WEATHER_STORM_HEIGHTFIELD and WEATHER_STORM_HOUSES squared houses, each a
    body and a roof, every one casting."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": None, "FallbackColor": [0.25, 0.28, 0.33]},
            "PostProcess": {"BloomEnabled": True}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [-30, 14, 40], "EulerAngles": [-20, 0, 0]},
            "Camera": {"Primary": True, "VerticalFov": 55, "FarClip": 500},
            "Script": {"Scripts": [{"Script": WEATHER_DOLLY}]}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-35, 30, 0]},
            "DirectionalLight": {"Intensity": 1.5, "CastShadows": True, "CascadeCount": 4}}}},
        {"method": "entity.create", "params": {"name": "Storm", "components": {
            "Weather": {"Precipitation": "Rain", "Rate": 1, "Splashes": True, "Wetness": 0.6}}}},
        {"method": "entity.create", "params": {"name": "Ground", "components": {
            "Transform": {"Translation": [-100, -0.5, -100]},
            "Terrain": {"Heightfield": WEATHER_STORM_HEIGHTFIELD, "Size": [200, 200], "HeightScale": 20}}}},
    ]
    offset = (WEATHER_STORM_HOUSES - 1) * WEATHER_STORM_SPACING / 2
    for row in range(WEATHER_STORM_HOUSES):
        for column in range(WEATHER_STORM_HOUSES):
            x, z = column * WEATHER_STORM_SPACING - offset, row * WEATHER_STORM_SPACING - offset
            ops.append({"method": "entity.create", "params": {"name": f"House{row}{column}", "components": {
                "Transform": {"Translation": [x, 2, z], "Scale": [6, 4, 6]},
                "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}})
            ops.append({"method": "entity.create", "params": {"name": f"Roof{row}{column}", "components": {
                "Transform": {"Translation": [x, 4.2, z], "Scale": [7, 0.4, 7]},
                "MeshRenderer": {"Mesh": "engine://Meshes/Cube"}}}})
    return ops


def storm_ground_strokes() -> list[dict[str, Any]]:
    """terrain.edit strokes raising hills round the harbour on the storm's 200 m ground, outside the houses' square."""
    hills = ([70, 0, 30], [130, 0, 40], [40, 0, 160], [160, 0, 150], [100, 0, 180])
    return [{"entity": "/Ground", "tool": "Raise", "points": [point] * 4, "radius": 25, "strength": 1}
            for point in hills]


def lit_particles_ops() -> list[dict[str, Any]]:
    """edit.batch ops of particles/Lit/gpuCostMs's scene (module docstring): the bloom for the reference row, a
    camera, a sun with cascades, four point lights and four clouds of WEATHER_LIT_PARTICLES Alpha particles, burst at
    their first step and living through the session, their looks Lit with an Anisotropy."""
    ops: list[dict[str, Any]] = [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": None, "FallbackColor": [0.3, 0.33, 0.38]},
            "PostProcess": {"BloomEnabled": True}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, 2, 9], "EulerAngles": [-5, 0, 0]},
            "Camera": {"Primary": True, "VerticalFov": 50}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-30, 150, 0]},
            "DirectionalLight": {"Intensity": 2, "CastShadows": True, "CascadeCount": 4}}}},
    ]
    for index, name in enumerate(WEATHER_LIT_EMITTERS):
        x = -4.5 + 3 * index
        ops.append({"method": "entity.create", "params": {"name": f"Lamp{index + 1}", "components": {
            "Transform": {"Translation": [x, 3.5, 0]},
            "PointLight": {"Color": [1, 0.7, 0.4], "Intensity": 20, "Range": 6}}}})
        ops.append({"method": "entity.create", "params": {"name": name.removeprefix("/"), "components": {
            "Transform": {"Translation": [x, 2, 0]},
            "ParticleEmitter": {"Loop": False, "Rate": 0, "Burst": WEATHER_LIT_PARTICLES,
                                "MaxParticles": WEATHER_LIT_PARTICLES, "Lifetime": [600, 600], "Speed": [0.02, 0.1],
                                "Size": [0.15, 0.3], "Shape": "Sphere", "ShapeRadius": 1.2},
            "ParticleLook": {"Lighting": "Lit", "Anisotropy": 0.4}}}})
    return ops


def lighthouse_ops() -> list[dict[str, Any]]:
    """edit.batch ops of the volumetric part's lighthouse (module docstring): weather/Storm/gpuMs's harbour (storm_ops)
    at night on VOLUMETRIC_HEIGHTFIELD, its sun a dim moon with four cascades, a tower whose shadowed spot turns
    (VOLUMETRIC_BEAM_SCRIPT), VOLUMETRIC_LAMPS point lamps in the street between the two middle rows of houses (z 0,
    4 m between their faces), and VOLUMETRIC_ENTITY's Fog of density 0.01 with a Medium VolumetricFog."""
    ops = storm_ops()
    for op in ops:
        components = op["params"]["components"]
        if op["params"]["name"] == "Rendering":
            components["Environment"]["FallbackColor"] = [0.02, 0.025, 0.035]
        elif op["params"]["name"] == "Sun":
            op["params"]["name"] = "Moon"
            components["DirectionalLight"].update({"Color": [0.6, 0.7, 1], "Intensity": 0.2})
        elif op["params"]["name"] == "Ground":
            components["Terrain"]["Heightfield"] = VOLUMETRIC_HEIGHTFIELD
    ops += [
        {"method": "entity.create", "params": {"name": VOLUMETRIC_ENTITY.removeprefix("/"), "components": {
            "Fog": {"Color": [0.05, 0.06, 0.07], "Density": 0.01, "FogSkybox": True},
            "VolumetricFog": {"Quality": "Medium"}}}},
        {"method": "entity.create", "params": {"name": "Tower", "components": {
            "Transform": {"Translation": [-55, 8, -20], "Scale": [4, 16, 4]},
            "MeshRenderer": {"Mesh": "engine://Meshes/Cylinder"}}}},
        {"method": "entity.create", "params": {"name": "Beam", "components": {
            "Transform": {"Translation": [-55, 17, -20], "EulerAngles": [-8, -60, 0]},
            "SpotLight": {"Color": [1, 0.9, 0.7], "Intensity": 400, "Range": 150, "InnerConeAngle": 5,
                          "OuterConeAngle": 9, "CastShadows": True},
            "Script": {"Scripts": [{"Script": VOLUMETRIC_BEAM_SCRIPT}]}}}},
    ]
    spacing = WEATHER_STORM_SPACING * (WEATHER_STORM_HOUSES - 1) / (VOLUMETRIC_LAMPS - 1)
    for index in range(VOLUMETRIC_LAMPS):
        x = index * spacing - WEATHER_STORM_SPACING * (WEATHER_STORM_HOUSES - 1) / 2
        ops.append({"method": "entity.create", "params": {"name": f"Lamp{index + 1}", "components": {
            "Transform": {"Translation": [x, 3, 0.0]},
            "PointLight": {"Color": [1, 0.7, 0.4], "Intensity": 15, "Range": 10}}}})
    return ops


def terrain_ground_height(heights: bytes, height_scale: float) -> float:
    """The height of the terrain part's heightmap `heights` at its centre sample, on a terrain `height_scale` high:
    the ground at an island's centre, whatever its extent."""
    side = TERRAIN_RESOLUTION
    samples = memoryview(heights).cast("H")
    return samples[(side // 2) * side + side // 2] / 65535.0 * height_scale


def shadows_400m_ops(heights: bytes) -> list[dict[str, Any]]:
    """edit.batch ops of terrain/Shadows400m/gpuMs's island (module docstring): the bloom for the reference row, a
    camera TERRAIN_SHADOWS_400M_EYE metres over the ground at the island's centre looking level along -Z among its
    ridges, a sun 10 degrees high behind it with four cascades out to 200 m, and the terrain part's heightmap `heights`
    over TERRAIN_SHADOWS_400M_EXTENT metres, casting."""
    half = TERRAIN_SHADOWS_400M_EXTENT / 2
    eye = terrain_ground_height(heights, TERRAIN_SHADOWS_400M_HEIGHT_SCALE)
    return [
        {"method": "entity.create", "params": {"name": "Rendering", "components": {
            "Environment": {"Environment": None, "FallbackColor": [0.35, 0.4, 0.48]},
            "PostProcess": {"BloomEnabled": True}}}},
        {"method": "entity.create", "params": {"name": "Camera", "components": {
            "Transform": {"Translation": [0, eye + TERRAIN_SHADOWS_400M_EYE, 0]},
            "Camera": {"Primary": True, "Projection": "Perspective", "VerticalFov": 60, "FarClip": 1000}}}},
        {"method": "entity.create", "params": {"name": "Sun", "components": {
            "Transform": {"EulerAngles": [-10, 0, 0]},
            "DirectionalLight": {"Intensity": 3, "CastShadows": True, "CascadeCount": 4, "ShadowDistance": 200}}}},
        {"method": "entity.create", "params": {"name": "Island", "components": {
            "Transform": {"Translation": [-half, 0, -half]},
            "Terrain": {"Heightfield": TERRAIN_SHADOWS_400M_HEIGHTFIELD,
                        "Size": [TERRAIN_SHADOWS_400M_EXTENT, TERRAIN_SHADOWS_400M_EXTENT],
                        "HeightScale": TERRAIN_SHADOWS_400M_HEIGHT_SCALE, "Layers": terrain_layers()[:1],
                        "CastShadows": True}}}},
    ]


def run_editor(capture: Capture, editor: Path, project_file: Path, renderer: str, user_data: Path, work: Any,
               extra_arguments: tuple[str, ...] = ()) -> None:
    """Starts a headless editor with `renderer` (and `extra_arguments`) on `project_file`, runs `work(client, pid)`
    and shuts the editor down; the process is always stopped."""
    engine_client = capture.engine_client
    try:
        editor_process = engine_client.launch_editor(
            editor, ["--headless", *extra_arguments, "--renderer", renderer, "--audio-device", "none", "--automation",
                     "--project", str(project_file)], user_data, paths.workspace_name(),
            environment=child_environment())
    except (RuntimeError, TimeoutError, OSError) as error:
        raise CaptureError(f"{editor.name} could not be started: {error}") from error
    try:
        try:
            client = editor_process.connect("perf", call_log=engine_client.CallLog(None))
        except (engine_client.ConnectionClosed, engine_client.ProtocolError, TimeoutError, OSError) as error:
            raise CaptureError(f"{editor.name} could not be reached: {error}") from error
        with client:
            capture.connect_second = lambda: editor_process.connect("perf-second", call_log=engine_client.CallLog(None))
            try:
                work(client, editor_process.process.pid)
            except CaptureError as error:
                raise CaptureError(f"{error}\n{editor_process.output()}") from error
            finally:
                capture.connect_second = None
            try:
                client.call("session.shutdown", {"force": True}, timeout=SHUTDOWN_TIMEOUT_SECONDS)
            except (engine_client.EngineError, engine_client.ConnectionClosed, TimeoutError, OSError):
                pass  # the process is stopped below either way
        try:
            editor_process.wait(SHUTDOWN_TIMEOUT_SECONDS)
        except TimeoutError:
            capture.warnings.append(f"the {renderer} editor did not exit within {SHUTDOWN_TIMEOUT_SECONDS:.0f} s and "
                                    f"was stopped")
    finally:
        editor_process.kill()


def capture_perf(config: str, output: Path, gpu_optional: bool, console: Console,
                 parts: tuple[str, ...] = CAPTURE_PARTS) -> Step:
    started = time.perf_counter()
    name = f"perf capture ({config})"
    editor = paths.output_directory(config) / "Editor" / paths.executable_name("Editor")
    if not editor.is_file():
        return Step(name, Status.FAILED, f"{paths.display_path(editor)} not found: run python Scripts/Build.py "
                                         f"--config {config} --project Editor", exit_code=EXIT_INIT_FAILED)
    device, device_class, no_device = probe_device(editor)
    renderer = "vulkan" if no_device is None else "none"
    data: dict[str, Any] = {"report": paths.display_path(output), "editor": paths.display_path(editor)}
    if no_device is not None:
        data["noDevice"] = no_device
        if not gpu_optional:
            return Step(name, Status.FAILED, f"no usable Vulkan device: {no_device}; --gpu-optional captures the CPU "
                                             f"numbers without one", time.perf_counter() - started, data=data)
    engine_client = import_engine_client()
    capture = Capture(console, engine_client, renderer)
    if no_device is not None:
        capture.warnings.append(f"no usable Vulkan device ({no_device}): frame and GPU pass times are not captured")
    console.heading(f"{name}: {paths.display_path(editor)} on a copy of {paths.display_path(FEATURE_PROJECT)}")
    try:
        with tempfile.TemporaryDirectory(prefix="Perf-") as directory:
            root = Path(directory)
            project_file = copy_project(root / "FeatureTest")
            scenes = scene_paths(project_file.parent)

            def measure(client: Any, pid: int) -> None:
                if "playCopy" in parts:
                    capture.play_copy(client)
                if "scenes" in parts:
                    for path in scenes:
                        capture.scene(client, pid, path)

            def measure_cpu(client: Any, _pid: int) -> None:
                if "navigation" in parts:
                    capture.navigation(client)
                    capture.navigation_bake(client)
                    capture.navigation_crowd(client)
                    capture.navigation_town(client)
                if "replay" in parts:
                    capture.replay(client)
                    capture.fingerprint(client)
                    capture.town_recording(client, project_file.parent)
                if "water" in parts:
                    capture.water(client)
                if "audio" in parts:
                    capture.audio(client)
                if "animation" in parts:
                    capture.animation(client)
                if "weather" in parts:
                    capture.weather_world(client, project_file.parent)
                if "joints" in parts:
                    capture.joints(client)
                if "ropes" in parts:
                    capture.ropes(client)

            if "playCopy" in parts or "scenes" in parts:
                run_editor(capture, editor, project_file, renderer, root / "UserData", measure)
            cpu_parts = ("navigation", "replay", "water", "audio", "animation", "weather", "joints", "ropes")
            if any(part in parts for part in cpu_parts):
                run_editor(capture, editor, project_file, "none", root / "ReplayUserData", measure_cpu)
            if "look" in parts and renderer == "vulkan":
                def look(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.fog_cost(client)
                    capture.ssr_cost(client)
                    capture.mirror_cost(client)
                    capture.sky_cost(client)
                    capture.forest_cost(client)
                    capture.water_look_cost(client)
                    capture.camera_target_cost(client)
                    capture.round_minimap_cost(client)

                run_editor(capture, editor, project_file, renderer, root / "LookUserData", look,
                           ("--headless-game-view",))
            if "staticScenery" in parts and renderer == "vulkan":
                def static_scenery(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.static_scenery(client)

                run_editor(capture, editor, project_file, renderer, root / "StaticUserData", static_scenery,
                           ("--headless-game-view",))
            if "subScenes" in parts and renderer == "vulkan":
                def sub_scenes(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.sub_scenes(client)
                    capture.sub_scenes_terrain(client, project_file.parent)
                    capture.sub_scenes_swap(client)

                run_editor(capture, editor, project_file, renderer, root / "SubScenesUserData", sub_scenes,
                           ("--headless-game-view",))
            if "foliage" in parts and renderer == "vulkan":
                def foliage(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.foliage_cost(client)
                    capture.foliage_corner(client)

                run_editor(capture, editor, project_file, renderer, root / "FoliageUserData", foliage,
                           ("--headless-game-view",))
            if "terrain" in parts and renderer == "vulkan":
                def terrain(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.terrain_cost(client, project_file.parent)
                    capture.terrain_shadows_400m(client, project_file.parent)

                run_editor(capture, editor, project_file, renderer, root / "TerrainUserData", terrain,
                           ("--headless-game-view",))
            if "photo" in parts and renderer == "vulkan":
                def photo(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.photo_cost(client, project_file.parent)

                run_editor(capture, editor, project_file, renderer, root / "PhotoUserData", photo,
                           ("--headless-game-view",))
            if "decals" in parts and renderer == "vulkan":
                def decals(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.decals_cost(client)

                run_editor(capture, editor, project_file, renderer, root / "DecalsUserData", decals,
                           ("--headless-game-view",))
            if "weather" in parts and renderer == "vulkan":
                def weather(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.weather_storm(client)
                    capture.lit_particles_cost(client)

                run_editor(capture, editor, project_file, renderer, root / "WeatherUserData", weather,
                           ("--headless-game-view",))
            if "volumetric" in parts and renderer == "vulkan":
                def volumetric(client: Any, _pid: int) -> None:
                    capture.call(client, "project.setSettings",
                                 {"patch": {"Window": {"Width": LOOK_WIDTH, "Height": LOOK_HEIGHT}}})
                    capture.volumetric_cost(client)

                run_editor(capture, editor, project_file, renderer, root / "VolumetricUserData", volumetric,
                           ("--headless-game-view",))
    except CaptureError as error:
        return Step(name, Status.FAILED, f"the capture could not run: {error}", time.perf_counter() - started,
                    data=data)
    except OSError as error:
        return Step(name, Status.FAILED, f"the project copy failed: {error}", time.perf_counter() - started, data=data)
    if "scenes" in parts and not capture.scenes:
        reason = capture.warnings[-1] if capture.warnings else "no scene below Assets/Scenes/"
        return Step(name, Status.FAILED, f"the capture could not run: no scene was measured ({reason})",
                    time.perf_counter() - started, data={**data, "warnings": capture.warnings})

    gpu_state = capture.finish_gpu_metrics(partial="look" not in parts)
    capture.warnings += [f"{metric.name}: median {metric.median:.2f} {metric.unit} is over its {metric.budget:g} "
                         f"{metric.unit} budget" for metric in capture.metrics if metric.over_budget]
    metrics = sorted(capture.metrics, key=lambda metric: metric.name)
    document = {
        "format": perf.PERF_FORMAT, "version": perf.PERF_VERSION, "commit": git_commit(), "config": config,
        "host": {"system": paths.host().system, "machine": paths.host().machine, "device": device,
                 "deviceClass": device_class, "renderer": renderer},
        "metrics": [perf.metric_to_json(metric) for metric in metrics],
        "gpuState": gpu_state,
        "scenes": sorted(capture.scenes, key=lambda scene: scene["scene"]),
        "warnings": capture.warnings,
    }
    try:
        perf.write_perf_report(output, document)
    except (OSError, ValueError) as error:
        return Step(name, Status.FAILED, f"{paths.display_path(output)} was not written: {error}",
                    time.perf_counter() - started, data=data)
    data.update({"metrics": len(metrics), "scenes": len(capture.scenes), "warnings": capture.warnings})
    for warning in capture.warnings:
        console.print(f"WARNING: {warning}")
    summary = f"{len(metrics)} metrics of {len(capture.scenes)} scenes in {paths.display_path(output)}"
    if capture.warnings:
        return Step(name, Status.WARNING,
                    f"{summary}; {len(capture.warnings)} warning(s), first: {capture.warnings[0]}",
                    time.perf_counter() - started, data=data)
    return Step(name, Status.PASSED, summary, time.perf_counter() - started, data=data)


def main(argv: list[str] | None = None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="Exit codes: 0 captured (possibly with warnings), 1 the capture could not run, 2 usage error, 3 the "
               "editor is not built, or --no-wait found the GPU lock held, 5 the wait for the GPU lock ran out.",
    )
    parser.add_argument("--config", choices=("Debug", "Release"), default="Release",
                        help="the editor configuration to measure (default: Release, the configuration the numbers "
                             "mean something in)")
    parser.add_argument("--output", type=paths.argument_path, default=paths.TEST_RESULTS_ROOT / perf.PERF_REPORT_NAME,
                        help="the report to write (default: bin/TestResults/Perf.json)")
    parser.add_argument("--gpu-optional", action="store_true",
                        help="without a usable Vulkan device, capture the CPU numbers with a warning instead of "
                             "failing")
    parser.add_argument("--only", action="append", choices=CAPTURE_PARTS,
                        help="capture only this part (repeatable; default every part): a development aid for one "
                             "measurement, such as the navigation case")
    parser.add_argument("--json", action="store_true", help="emit a machine-readable result")
    locks.add_wait_arguments(parser)
    options = parser.parse_args(sys.argv[1:] if argv is None else argv)
    paths.enter_repository_root()
    locks.check_wait_arguments(parser, options)
    console = Console(options.json)
    try:
        with locks.acquire_gpu(locks.wait_seconds(options), console.print):
            parts = tuple(part for part in CAPTURE_PARTS if options.only is None or part in options.only)
            step = capture_perf(options.config, options.output.resolve(), options.gpu_optional, console, parts)
    except locks.LockUnavailable as error:
        step = locks.unavailable_step(error)
    console.result(step)
    code = overall_exit_code([step])
    if options.json:
        emit_json({"success": code == 0, "exitCode": code, "steps": [step.to_json()]})
    return code


if __name__ == "__main__":
    sys.exit(main())
