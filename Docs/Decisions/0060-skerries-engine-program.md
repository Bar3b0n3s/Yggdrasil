# 0060 — The Skerries engine program (M43 to M65)

- **Status:** accepted. The product owner answered every point of the lead's draft on 2026-11-24 ("The owner's answers"): the three libraries approved, the hardening once at the program's end, phase 12 confirmed, the briefs re-read first, then "go with your recommendations". It is committed on main as a documentation-only change in the program's setup (decision 3), with phase 8's milestone ADRs (0061 to 0066), the Roadmap's M43 to M48 sections, Architecture §18's rows, `Docs/Backlog.md`'s rows, the `0001-approvals.md` rows and AGENTS.md's gate line. Phase 9's documents commit (2026-11-26, with ADRs 0068 to 0072) adds "Phase 9 reservation ledger" and amends decision 2's phase 9 rows (the train order), decision 5's libunibreak row (8.0.1) and decision 6's M49 row. Phase 10's documents commit (2026-11-30, with ADRs 0074 to 0078) adds "Phase 10 reservation ledger" and amends decision 2's phase 10 rows (the train order), decision 4's M54, M55, M56 and M58 rows and decision 6's M54, M55 and M57 rows and its games paragraph.
- **Date:** 2026-11-23 (the draft) and 2026-11-24 (accepted).
- **Scope:** it schedules the twenty engine tasks that Skerries, the second showcase game, asked for (`Projects/Skerries/Design/EngineTasks/`, S01 to S20, read at engine 0.8.0, `3aaf4b10`; re-read on 2026-11-24).
- **Owner:** the lead.
- **Inputs:** the six research notes (`bin/Reviews/P8/research/{water,vehicles,sky,scale,ui,life}.md`, read only, every claim cited `path:line`). Each milestone's own ADR (0061 onwards) takes its design from these notes, and the lead writes it before the milestone's phase forks.

## Context

- **The game.** Skerries is an archipelago expedition game, built by its own session through the editor's automation, as World Tree is. Its README orders the briefs in three steps:
  1. **The vertical slice:** S01, S02, S03, S04 and S16, then S06.
  2. **The slice's polish and the Hollows:** S17, S07, S05, S13, S10, S09 and S12.
  3. **The later islands and the finale:** S08, S11, S14, S15 and S18.
- **Nothing blocks the game's start.** It works meanwhile with a flat placeholder sea, the existing character and an HDRI sky.
- **What the research found.**
  - **S16 (measured, high priority):** a static entity costs about 2.7 µs of CPU a frame, and 4.5 µs with scripts. The cause is the engine's own bookkeeping:
    - the transform update walks every entity about four times a tick (Architecture §5.2's "no dirty flags");
    - physics pre-step and post-step, audio, UI, animation and the script order scan every entity;
    - extraction and Prepare redo every item each frame;
    - directional shadows batch before each cascade culls.
    S16 is therefore the foundation that S04's scatter, S06's islands and S07's texture views build on.
  - **S06 reopens an accepted limit.** `Docs/Backlog.md` §6 says a play session, the Runtime and an exported game hold one scene at a time. The owner chose to reopen it (2026-11-23). After S16 and S04's scatter, the whole archipelago probably fits one scene's frame time: about 6,120 entities, with the flora as scatter. S06 is then about memory, load time and authoring, so its streaming half waits for the slice's measurements.
  - **The measured world (S16, 2026-11-24).** The applied archipelago, 6,365 entities, runs at 21 frames a second in the editor's two views (47.8 ms of CPU a frame, the GPU at 2.7 ms), about 27 in a game's one view. Lockstep test runs take about 19 ms a tick, so a full run of the game's 23 suites and five replays takes 91 minutes. M43 shortens those too.
  - **The two briefs of 2026-11-24.**
    - **S19:** a character on a Dynamic body lighter than it crosses once, then sinks about 0.2 m into the deck and stalls. M48's plan traced it to M34's documented rule itself, that such a body cannot push the character, so it rises through one it is driven up under: the crossing leaves the deck swinging, and on the way back the planks rise into the capsule (`Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md`, "Context"; the cause is confirmed by its W48.2's first run). M48 changes the rule.
    - **S20:** the bridge ends `test.run`, `input.record` and `input.replay` at a fixed 900 s, so the game's long recordings go round the bridge, and its provenance with them.
  - **The ASan unit run is near its time bound.** At phase 7's gate it took 3,245 s of its 3,600 s: 0.59 s a case, so about 6,100 cases fit. The program adds several hundred cases. It must be sharded before the program's first hardened gate (decision 3).
  - **Same-phase milestones are independent.** Roadmap rule 3 and ADR 0028 decision 17 freeze an interface for another milestone only once it lands in an earlier phase. So no milestone depends on another in its own phase except through the reservation ledger. Each phase below respects that: what a milestone needs from another (S16's static set, S07's raw image, S13's seating, S05's terrain layers) lands in an earlier phase.

## Decisions

### 1. Scope

- **All twenty briefs are in scope.** S20 is a setup item straight to main (decision 3). The other nineteen form twenty-three milestones in five phases, phases 8 to 12, with S19 joining S17's milestone. Phase 12 is confirmed by the owner (2026-11-24).
- **Out of scope** (`Docs/Backlog.md` §2 or §6 rows at each milestone's landing):
  - **Rendering:**
    - the render thread and GPU-driven rendering, which stay cut (question 5);
    - impostors;
    - volumetric clouds;
    - render targets bound by materials;
    - light layers.
  - **Vehicles and input:**
    - tracked vehicles and motorcycles;
    - rumble on pads other than Xbox-compatible ones;
    - rebinding the UI navigation actions.
  - **Navigation:**
    - carving the navmesh around obstacles (DetourTileCache);
    - DetourCrowd.
  - **Scenery:** run-time foliage edits.
  - **Audio:** a playback position that gameplay reads.

### 2. Structure: five phases

| Phase | Milestone | Title | Brief | Landing | Sessions |
|---|---|---|---|---|---|
| 8 | M43 | Static scenery | S16 | **first** (owns the renderer's extraction, Prepare, `ShadowPass`, `RenderSnapshot.h` and Scene's transform files) | ~10 |
| 8 | M44 | Wheeled vehicles | S02 | readiness order; owns `PhysicsSystem*.cpp` and `PhysicsWorld.h` for the phase (M47 and M48 append) | ~7–9 |
| 8 | M45 | Sky and time of day | S03 | readiness order; owns the Forward stage's sky and environment binding | ~10–13 |
| 8 | M46 | Mesh LODs, draw distance and wind | S04 items 1 and 3 | after M43 (shares Prepare, `ShadowPass`, `Scene.slang`, `Shadow.slang`) | ~7 |
| 8 | M47 | Water | S01 | readiness order, after M45 in the Forward stage's list | ~12–14 |
| 8 | M48 | Characters off the ground and on light bodies | S17, S19 | last (appends to M44's `PhysicsSystem` and the frozen `CharacterController.h`) | ~3.5–4 |
| 9 | M49 | Scatter | S04 item 2 | fourth in phase 9's train order (M53, M50, M51, M49, M52; the phase 9 ledger); owns `ShadowPass`, Prepare, the static path and the snapshot for the phase | ~7.5 |
| 9 | M50 | Island scenes in one world | S06 items 1, 3 and 5 | second in phase 9's train order; owns `Scene`, `PlaySession` and `PlaySessionPhase` | ~7 |
| 9 | M51 | Tiled navigation | S14 part 1: tiles, links, exclusion | third in phase 9's train order; the later of M50 and M51, it makes the world's navigation bake gather its sub-scene islands | ~6–7 |
| 9 | M52 | Camera targets and render layers | S07 part 1: targets, layers, raw image | **last** in phase 9's train order; the later lander of M49 and M52 adds the `LayerMask` member to the other's item, so M52 adds it to M49's; the demos' recorded upgrades and `EngineVersionString` 0.10.0 | ~9–10 |
| 9 | M53 | Fonts from text | S18 | any: **first** in phase 9's train order | ~5.5–6.5 |
| 10 | M54 | Terrain for islands | S05, with its 2026-11-24 steep-face projection | **last** in phase 10's train order (M55, M56, M57, M58, M54; the phase 10 ledger; amended 2026-11-30, phase 10's documents commit); owns `ShadowPass` and `Terrain.slang` for the phase; the later of M54 and M55, it appends its physics members after M55's, and the later of M54 and M58, it sets the pipeline totals to 99; the demos' recorded upgrade (RollingBall's Terrain 2 and its three replays) and `EngineVersionString` 0.11.0 | ~10–13 |
| 10 | M55 | Riding and seating | S13 | **first** in phase 10's train order (amended 2026-11-30, phase 10's documents commit); owns `PhysicsSystemCharacters.cpp` and the character files for the phase | ~3.5–4.5 |
| 10 | M56 | Audio effects and ambience | S09 | any: second in phase 10's train order (amended 2026-11-30, phase 10's documents commit) | ~6–7 |
| 10 | M57 | IK and additive layers | S12 | any: third in phase 10's train order (amended 2026-11-30, phase 10's documents commit); the later lander of M55 and M57 adds the seated driver's lap and the seating recipe's `Ground.Weight` step, so M57 adds them | ~6.5–7.5 |
| 10 | M58 | UI rotation and masks | S07 part 2 | any: fourth in phase 10's train order (amended 2026-11-30, phase 10's documents commit) | ~6–7 |
| 11 | M59 | Decals and trails | S10 | readiness order; owns the mesh pipelines' surface function | ~10–12 |
| 11 | M60 | Photo mode | S08 | readiness order (Tonemap and HdrPost with M61) | ~7–8 |
| 11 | M61 | Weather | S11 part 1: rain, snow, wetness, lit particles, particle collision | after M59 (the forward layout) | ~9–10 |
| 11 | M62 | Wildlife crowds | S14 part 2: agents, avoidance, obstacles | any | ~5 |
| 11 | M63 | Rumble and rebinding | S15 | any | ~5–6 |
| 12 | M64 | Volumetric light | S11 part 2 | readiness order | ~5–6 |
| 12 | M65 | Island streaming | S06 items 2 and 4 | readiness order; its design takes the slice's measured memory and activation times | ~6–7 |

- **About 175 builder sessions in all**, with the setup's 3 to 4. By phase: 8 about 53, 9 about 37, 10 about 35, 11 about 39 and 12 about 12. Each phase lasts about as long as its longest milestone plus the landing: M47 in phase 8, M52 in 9, M54 in 10 and M59 in 11.
- **Departures from the README's order,** each for a reason the research found:
  - **S04 splits.** Its renderer half (LODs, cull distance, wind) goes in phase 8, and its scatter, which builds on M43's static set, in phase 9.
  - **S14's tiles move up to phase 9, beside S06.** Skerries' next island fits no single tile at a usable cell size, and the tile grid is the interface S06's streaming uses. S14's crowds stay in phase 11.
  - **S18 moves up to phase 9.** It is independent and cheap, the game is building its languages now, and its Japanese font has grown to 68.7 MB, the largest file the exported game ships.
  - **S19 joins S17 in phase 8 (M48).** Both change the frozen `CharacterController.h` and the character's update, and the game's rope bridge works round it with 90 kg planks meanwhile.
  - **S20 goes straight to main in the setup.** It is bridge and automation tooling, and every long recording of the game needs it now.
  - **S13 joins S12 and S05 in phase 10.** S12's hands on the wheel use S13's seating. Each of S13's `RideGround`, S12's `Additive` and S05's Terrain v2 re-hashes the games' scenes, and landing them in one phase makes World Tree and Skerries upgrade and re-record once (decision 6).
  - **S07 splits into two milestones.** Camera targets with render layers and the raw image go in phase 9; UI rotation and masks in phase 10. At about 16 sessions in all, S07 is twice M42's size, and its second half is UI only.
  - **S11 splits into two milestones.** Weather goes in phase 11 and volumetric light in phase 12. Both touch `Fog.slang`, the forward layout and the Particles program, so they cannot run in parallel.
  - **S06 splits into two milestones.** Sub-scenes go in phase 9 and streaming in phase 12, which the owner confirmed (2026-11-24). Its design takes the slice's measured memory and activation times (question 7).

### 3. Setup before phase 8 forks

All of it goes straight to main, with ADR 0051's targeted checks.

1. **Shard the ASan unit run,** as the fuzz step is sharded: `Hardening.py`'s `asan-unit` step and `Test.py`'s sanitized unit run, with their tests. This closes `Docs/Backlog.md` §3's row. It needs one builder session.
2. **S20, long runs through the bridge** (about 1.5 to 2 sessions; ADR 0051's targeted checks: the automation and MCP suites, the references):
   - `test.run`, `input.record` and `input.replay` report progress from the editor: the suite or replay, its tick, and which of a recording's three runs it is in (a recording without input events has two, with no input check; corrected at S20's review);
   - the bridge ends such a call when the editor finishes, however long that takes, and times it out only when its progress stops advancing;
   - the files such a run writes (the replay and a new `.meta`) are transcribed like any bridge write, so `AuditProvenance.py` passes with no re-import;
   - a second client refused while a run holds the main thread is told to retry once the current step of the run ends (corrected at S20's review: the main thread answers again after that step, a suite's collection or a scene load, while the run itself may go on for hours, so waiting for the whole run would be wrong; Architecture §13.2 "Watchdog").
3. **This ADR,** with the Roadmap's phase 8 sections (M43 to M48), Architecture §18's rows, the approvals rows and AGENTS.md's gate line for the program.
4. **Phase 8's reservation ledger,** the section "Phase 8 reservation ledger" below, read from the code at main `3aaf4b10` (ADR 0028 decision 17's form). It covers:
   - components, categories, validation codes, settings sections and script namespaces;
   - `IScriptHost`, automation methods, stats rows, pipelines and passes;
   - the `ViewConstants` and `DrawConstants` layouts and the draw flags;
   - goldens, perf metrics, fuzz targets and FeatureTest IdSeeds (4000 on);
   - the owner of each contended file.
5. **Phase 8's milestone ADRs (0061 to 0066),** written by the lead from the research notes, cross-checked against each other and the ledger, each with its "corrections to the brief" (decision 9).

### 4. Design defaults

The research notes hold each design with its rejected alternatives. These are the shapes each milestone's ADR starts from.

- **M43 (S16):** an authored `Static` component on a scenery root, covering its subtree, plus change tracking of every entity's transform. This replaces §5.2's "no dirty flags", and Architecture §5.2 and §5.7 are amended. The milestone also brings:
  - a static set with CPU cell culling and GPU-resident instances;
  - per-cascade batching after the cull;
  - incremental physics and audio records;
  - a Debug-only full-recompute check and a Lint rule for transform writes.

  The gate is deterministic counters: an unchanged static scene visits no entity a tick, and the shadow draws equal its keys times its cascades. The 2 ms for 20,000 static entities becomes a warning-only perf budget.
- **M44 (S02):**
  - Jolt's `VehicleConstraint`, which is already compiled (`premake5.lua:424-447`), through `WheeledVehicle` and `VehicleWheel` components on the wheel children.
  - A `MassProperties` component (a centre-of-mass offset and inertia), not a `RigidBody` field, so no hash moves. Its offset wraps the body's shape, so every shape reader, the contact listener's collider lookup included, must see through the wrapper.
  - Engine revs and wheel spin are hashed.
  - The milestone leaves a per-layer friction hook for M54.
- **M45 (S03):**
  - a `Sky` component with Hillaire's sky look-up tables (physical constants only, no dependency);
  - run-time image-based light in the existing environment slots;
  - a sun and a moon named on the Sky, which take the fog glow and the cascades;
  - a 2D procedural cloud layer;
  - "sky-relit" probes (irradiance-volume format 2, written as version 1 when a scene has no Sky), with the sun's bounce off the ground left as an accepted limit (question 6).
- **M46 (S04 items 1 and 3):**
  - mesh LODs, authored (`MSFT_lod` or `_LOD<n>`) or generated at import by meshoptimizer (question 2), cross-faded with complementary dither;
  - a `RenderDistance` component;
  - a scene `Wind` component with a wind-weight vertex attribute of its own (`COLOR_0` always tints);
  - cooked mesh version 3 and Material version 3, which upgrade the demos' and FeatureTest's materials without moving a hash.

  Wind must give the prepass and the forward pass bit-identical positions.
- **M47 (S01):**
  - a `Water` component (Ocean or Rectangle) with waves in deterministic double precision;
  - `Water:SampleHeight` and `IsUnderwater`;
  - Jolt's submerged-volume buoyancy against the water's `Density`;
  - a Water pass in the Forward stage after the sky, reflecting through the environment, the probes and SSR;
  - M42's planar reflection as an opt-in, used by the game only after M43 lands.

  An internal contract after W1 lets a physics stream and a render stream run in parallel. Waves are still at time 0 in edit scenes. The sea stays out of mirror views and probe bakes, as fog does.
- **M48 (S17 and S19):**
  - **S17:** `CharacterController:MoveFree(velocity)`, a per-tick call. In the air the character takes the requested velocity with no gravity and no floor-sticking; on the ground it behaves as `Move`. It adds no field and moves no hash.
  - **S19:** a Dynamic body lighter than the character supports the character standing on it (the brief's outcome (a)): Jolt's contact plane and penetration recovery hold the character on the walkable surface of its ground, so a light deck rising under it lifts it and never passes into it. The body's velocity never becomes the character's, a light body is still never a stair, still takes at most its own weight and never squeezes. M34's rising-platform case is rewritten to the new rule, a decided change recorded in ADR 0066. The regression case is the brief's bridge (thirteen hinged 25 kg planks under a 70 kg character, crossed four times, each onto the far rim), which fails on the base first. Outcome (b), a validation warning, is not taken: it would flag every bridge and raft the game wants.
- **M49 (S04 item 2):**
  - a `.foliage` asset (`AssetType` 20, a fuzzed reader) painted per terrain layer through one function that M54 extends;
  - a `Foliage` component drawn through M43's static set;
  - one static compound body per cell;
  - a `foliage.edit` brush method;
  - (amended 2026-11-26, `Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md`) S04's draw distance per model: an import setting beside the mesh levels that every renderer of the model takes, or a `RenderDistance` that covers its subtree as `Static` does, so a scene need not write one per instance; the scatter's instances take it.
- **M50 (S06 items 1, 3 and 5):**
  - islands load into the session's one scene under an anchor entity, with ids derived from the anchor as a prefab's members are;
  - each island is placed at a fixed tick, and its state is ordinary component data, so the hash and the replay format do not change;
  - singletons such as Sky, Water and Environment come from the world scene;
  - one session-wide `AudioSystem`;
  - the editor's world context.

  No origin rebasing is needed at 2.5 km.
- **M51 (S14 part 1):**
  - navmesh format 2 (tiles; version 1 still read), on one world tile grid anchored at the origin;
  - `NavLink` off-mesh links, read by the bake;
  - a run-time area exclusion for the tide;
  - `Navigation.GetAgentTypes()`.

  FeatureTest's `Navigation.replay` is re-recorded, because tiled polygons move its chasers.
- **M52 (S07 part 1):**
  - a `CameraTarget` component, rendered by a small renderer of its own inside the main view's, so the main view's TAA and exposure stay untouched;
  - one `RenderLayer` per entity, inherited by its subtree, and a `CameraLayers` mask on cameras;
  - `UiRawImage`, with pan and zoom;
  - a `RenderLayers` settings section (a `project.upgrade` of every tracked project).

  Texture views reach UI only, on the Screen and World canvases.
- **M53 (S18):**
  - the font import gathers its characters from the string tables and a `Characters` setting, and rebakes when a table changes (FontImporter 6);
  - UAX #14 line breaking through libunibreak (question 2), with today's space handling kept;
  - `Loc` functions that list a table's locales and keys, in byte order;
  - text lines in `ui.tree`, and the cooked size in `asset.info`.
- **M54 (S05):**
  - holes in the heightfield (format 2; the source written as version 1 when the terrain has no holes, the cooked payload always version 2; amended 2026-11-30, phase 10's documents commit);
  - terrains cast into the cascades, the spot tiles and the point faces, with `Terrain.CastShadows` false for migrated terrains;
  - Terrain 2: a second splat map (eight layers) and a named surface per layer through Jolt's per-cell height-field materials;
  - steep faces projected from the side (a triplanar blend past a slope, per layer), so the Spire's sea cliffs and the craters read as rock rather than vertical streaks.

  Holes are one cell wide, so caves keep a mesh collar.
- **M55 (S13):**
  - a `RideGround` field: the character rides its ground rigidly by the body's actual pose change, turns with it, and keeps the deck's velocity when it jumps;
  - a tested seating recipe (remove the controller, parent to the seat, re-add it at a checked exit spot) and `Physics.OverlapCapsule`, rather than an engine seated state; and boarding a loose floating raft (ADR 0067's assignment to M55): a light Dynamic body that the water holds up with room to float the character too is climbed and ridden as one joints hold, by its float capacity, which the buoyancy item writes to the body's record (`PhysicsWorldBuoyancy.cpp`, `PhysicsSystemBuoyancy.cpp`, `PhysicsContactListener.h` and `PhysicsWorld.h`'s comment, in the phase 10 ledger's physics regions; amended 2026-11-30, phase 10's documents commit).
- **M56 (S09):**
  - filter and reverb nodes (verblib's Freeverb behind a first-party node, question 2), with M40's one-setting-per-pull hand-off to the device thread;
  - one listener-driven reverb blended across zones, and a per-source send;
  - a fixed `Ambience` group, whose ambience layers are `AudioSource`s in it, with no layer component (amended 2026-11-30, phase 10's documents commit);
  - start offsets (`Play(offset)`, `StartOffset`, `RandomStartOffset`);
  - a position that only test runs read.

  Pause muffling is `PauseWorld("Finish")` plus a group low-pass.
- **M57 (S12):**
  - two-bone and look-at IK in the animation phase, before M41's attaching pass, through an `AnimatorIk` component;
  - an `Additive` field on Animator layers, with the clip's first frame as the reference pose;
  - `Animator:GetJointNames()`, which closes M41's §2 row.

  IK runs only in Play and Simulate. Its one tick of lag on a moving character is an accepted limit.
- **M58 (S07 part 2):** `UiRotation` and `UiMask` components, with rotation through DetMath because layout runs in the fixed step, and four masked pipelines, the masked twins of the Ui pass's `Ldr`, `LdrDepth` and two text pipelines, since World canvases draw depth-tested and the depth target has no stencil (two before; amended 2026-11-30, phase 10's documents commit). A mask nests only to the nearest one.
- **M59 (S10):**
  - decals evaluated per light cluster inside the one surface function that the prepass, the forward pass and picking share;
  - a `NoDecals` engine tag for characters and vehicles;
  - trails through the particle pass, fogged and unlit.

  There are no decals in mirrors, probe captures or transparent surfaces. All 56 existing goldens must stay byte-identical.
- **M60 (S08):**
  - `Photos` capture by a blocking re-render into `user://Photos`, also in test sessions;
  - loaded photos are display only, never in the hash;
  - a per-camera `CameraLens` for depth of field and vignette.
- **M61 (S11 part 1):**
  - a `Weather` component: GPU rain and snow over an occlusion map, so rain stops at roofs;
  - scene-wide wetness for meshes and terrains;
  - lit particles (ParticleLook 2);
  - `ParticleWorld` collision with terrains, water and planes on the CPU.

  This reopens World Tree's deferral 2f.
- **M62 (S14 part 2):** `NavAgent` and `NavObstacle`, with first-party avoidance (ORCA through DetMath) whose only state is component data. DetourCrowd is rejected: its avoidance calls CRT `cosf` and `sinf`, keeps hidden state and moves its agents itself.
- **M63 (S15):**
  - rumble through XInput on Windows (only Xbox-compatible pads rumble);
  - rebinding through the `Input` namespace, with the player's bindings in `user://Input.json`, applied only in live Runtime runs, as `Display.json` is, so replays and suites always use the project's bindings.
- **M64 (S11 part 2):** froxel volumetric fog, a `VolumetricFog` component. This reopens World Tree's deferral 2a.
- **M65 (S06 items 2 and 4):**
  - asynchronous island loading at a fixed activation tick: on a slow disk the session stalls briefly rather than diverge (question 7);
  - per-scene navigation tiles;
  - asset eviction.

### 5. Approvals

Three new vendored libraries, all from official upstream with permissive licences. Each is pinned and checksummed with its `VENDOR.md` at its milestone. A first-party fallback exists for each.

| Library | For | Licence | Fallback |
|---|---|---|---|
| meshoptimizer | M46's generated LODs | MIT | authored LODs only |
| libunibreak 8.0.1, a patch release of the approved 8.0 (upstream's fix of an out-of-bounds write in the line breaker, no API change; amended 2026-11-26 in phase 9's documents commit) | M53's UAX #14 line breaking | zlib | first-party UAX #14, about 1.5 more sessions |
| verblib (from miniaudio's repository) | M56's reverb | MIT-0 or public domain | a first-party Freeverb |

### 6. Determinism, formats and hashes

**No milestone moves a committed demo replay except M54.** Every format change keeps its old version readable.

| Milestone | Format | Hash and upgrade impact |
|---|---|---|
| M43, M44, M47, M48, M50, M56, M58, M60, M62, M64, M65 | new components only | none |
| M45 | irradiance volume 2 (version 1 written without a Sky) | none |
| M46 | cooked mesh 3, Material 3 | a `project.upgrade` of the demos' and FeatureTest's materials; no hash moves |
| M49 | `.foliage` 1 (fuzzed), `AssetType` 20, GltfImporter 5 and cooked mesh 4 (amended 2026-11-26, phase 9's ledger) | none: FeatureTest's glTF `.meta`s and its replays' start fingerprints regenerated; no hash moves |
| M51 | navmesh 2 (fuzzed; version 1 read) | FeatureTest's `Navigation.replay` re-recorded |
| M52 | the `RenderLayers` settings section | a `project.upgrade` of every tracked project; the builder confirms that project settings reach no replay hash |
| M53 | FontImporter 6 | every font re-cooked once, its `.meta` kept as it is (amended 2026-12-02, ADR 0079: this row said every font's `.meta` was rewritten, but a `.meta`'s `ImporterVersion` is written when the `.meta` is created or rewritten for another importer by `project.validate`'s fix; nothing else rewrites it, not `project.upgrade`, a re-import or `asset.setImportSettings`, and imports and the cache key use the registered importer's version); a wrapped Japanese golden may move, reviewed with the golden-images skill |
| M54 | heightfield 2 (fuzzed; the source written as version 1 without holes, the cooked payload always 2), Terrain 2 (amended 2026-11-30, phase 10's documents commit) | RollingBall's three level replays and FeatureTest's `Terrain.replay`, `Vehicles.replay` and `Foliage.replay` re-recorded, and the unit hash of "TerrainCollider: a ball rolled over a terrain hashes to its committed value in every configuration" re-pinned (amended 2026-11-30, phase 10's documents commit) |
| M55 | `RideGround` on CharacterController; each character's part of the physics block appends its `AirMomentum` (amended 2026-11-30, phase 10's documents commit) | every scene with a character re-hashes (no tracked demo has one): FeatureTest's `CharacterMoves`, `Foliage` and `Surfaces` replays re-recorded (amended 2026-11-30, phase 10's documents commit) |
| M57 | `Additive` on Animator layers; GltfImporter 6, a rigged model's cooked prefab writing the field (amended 2026-11-30, phase 10's documents commit) | every scene with an Animator re-hashes (no tracked demo holds an Animator or a glTF): FeatureTest's `Animation`, `BoneAttachments` and `WorldPause` replays re-recorded, its glTF `.meta`s and its replays' start fingerprints regenerated (amended 2026-11-30, phase 10's documents commit) |
| M59 | new components and a reserved tag | none; the 56 goldens byte-identical |
| M61 | ParticleLook 2 | a `project.upgrade` of FeatureTest; no committed hash moves |
| M63 | `user://Input.json` (fuzzed) | none |

**World Tree and Skerries** upgrade and re-record in their own sessions, through the product owner:
- after phase 9, the navmesh rebake if they want tiles;
- after phase 10, all three re-hashes at once, with the re-import of every glTF (GltfImporter 6; amended 2026-11-30, phase 10's documents commit);
- after phase 11, the particle looks.

### 7. Process

- **As in World Tree's program:**
  - one builder per milestone, in waves, each in its own worktree;
  - a contract only inside a milestone, as M47 has;
  - one independent review per wave, with every finding fixed;
  - batch landing per phase in train order, with a merge review and one gate;
  - every phase ends with the push and the owner's go-ahead.
- **Gates (the owner's answer 4, 2026-11-24).** The hardening runs once, at the end of the program's last phase: its last lander's `CI.py --milestone` (about 8.5 h on a quiet machine, announced first). Phase 12's, which the owner confirmed (2026-11-24). Every other phase gate is `CI.py --require-clang-cl`, as the World Tree program's phase 5 was (ADR 0042, the owner's answer 9). This departs from ADR 0028 decision 12, which would harden every phase that touches the renderer, core systems or fuzzed readers.
  - **What each phase gate still runs:** the unit suite's fuzz cases (10,000 seeded mutations per reader in Release).
  - **What waits for the program's end:** the 1,000,000-iteration fuzz of the new readers, the ASan runs, the soak and the debug heap. `Docs/Backlog.md` §3 gains a row for that until then.
- **Two sessions in one checkout.** The game sessions work in `D:\Engine`. The program works in worktrees and reads only the games' `Design/EngineTasks/` folders.
- **Briefs keep arriving.** Each phase start re-lists both briefs folders. A new brief joins a later phase by an amendment to this ADR.

### 8. Reservation ledgers

- **One ledger per phase,** written before the phase forks, from the code at its setup tree.
- **The program's hottest shared files,** in order of contention:
  1. `ShadowPass.cpp`: M43, M46, M49, M54 and M61;
  2. `SceneRenderer.cpp`'s Prepare and `RenderExtraction.cpp`: M43, M46, M47, M49, M52 and M59;
  3. the forward layout and `Scene.slang`: M46, M47, M59, M61 and M64;
  4. `PhysicsSystem*.cpp`: M44, M47, M48, M49, M50, M54 and M55;
  5. `PlaySession.cpp`: M50, M56, M57 and M62;
  6. `BuiltinComponents.h` and `ProjectValidator.cpp`: almost every milestone.
- **What the phase plan already does with them:** the first lander of each phase owns these files, and no phase holds two milestones that rewrite the same function.

### 9. Corrections to the briefs

Each correction goes to the Skerries session through the product owner. "Today's engine" items are facts about 0.8.0, which the game can use now. The rest follow this plan's answers.

- **Today's engine:**
  - **Entity cap:** the 65,536-entity cap is the default of `Simulation.MaxEntities`, not a hard limit (S04, S06, S16).
  - **Far clip:** a camera's default `FarClip` is 1,000 m, and it culls the islands beyond it. Raise it, to 3,000 m for the archipelago (S04).
  - **Vertex colour:** `COLOR_0` always tints the base colour, so wind weights cannot live there (S04).
  - **Sea floor:** a `NotWalkable` NavModifier box from the waterline down already leaves the sea floor out of the navmesh. Only the tide needs a run-time exclusion (S14).
  - **Navigation components:** they are hidden from scripts on purpose (ADR 0045 decision 5) (S14).
  - **Bake cap:** the 4,096-cell cap is per agent type and per bake (S14).
  - **Cameras:** validation refuses only several *Primary* cameras. Any number of other cameras is valid, and `viewport.screenshot {camera}` already renders one (S07).
  - **Environment fields:** every Environment field is script-writable. What is missing is a tint for a map (S03).
  - **Fog glow:** `Fog.SunGlow` and the cascades follow the first directional light in hierarchy order, so a moon placed above the sun takes both (S03).
  - **Ground carry:** a character already rides a turning or heaving deck: Jolt's ground velocity carries rotation and vertical motion. The real gaps are its facing, a per-tick lag on a force-driven boat (about 0.4 to 0.8 m of drift over 10 s in a 5 m/s turn) and the deck's velocity lost when it jumps (S13).
  - **Light boats:** a boat lighter than the character (under the 70 kg default `Mass`) cannot be ridden today; M48 changes that rule so a light body supports a character standing on it (S13, S19).
  - **Air control:** in the air, `Move`'s horizontal part already applies in full every tick; only the vertical is missing (S17).
  - **Replays and bindings:** replays hold device events as well as actions, so a player's rebinding must never reach a replay, a suite or a lockstep session (S15).
  - **Particle cap:** the 4,096-particle cap is a code constant, not a §6 row (S11).
  - **Wet terrain:** terrains take no `MaterialParameters`, so a roughness parameter cannot wet the ground; wetness must be scene-wide (S11).
  - **Particle collision:** collision against the depth buffer does not fit CPU particles. Rain stops at an occlusion map on the GPU, and emitter particles collide with terrains, water and planes on the CPU (S11).
  - **Terrain friction:** a `TerrainCollider` already has a collider-wide `Friction`, `Restitution` and `Layer` (S05).
  - **Simulate:** Simulate has no audio at all (S09).
  - **Audio positions:** `audio.stats` already reports each voice's position and length (S09).
  - **Audio hashing:** new effect components are serialized and hashed like any component, so "off the state hash" holds for voices only (S09).
  - **Pause muffling:** muffling the world behind the pause menu is `PauseWorld("Finish")` plus a group low-pass; `"Pause"` holds the world's voices (S09).
  - **Animation:** animation is fixed-step only; there is no rendered-pose evaluation (S12).
  - **Water from below:** a single-sided Blend plane is culled from below, so a surface seen from underneath needs a double-sided material (S01).
- **After this plan's answers:**
  - **Water hashing:** water is a pure function of its component and the tick, so it is "deterministic", not "hashed" (S01).
  - **Mirrored water:** M42's planar reflection on water is an opt-in, affordable only after M43 (S01).
  - **Centre of mass:** the offset is a `MassProperties` component beside `RigidBody` (S02).
  - **Terrain surfaces:** per-terrain-layer surfaces arrive with M54. Until then, use the `TerrainCollider`'s friction and `ColliderSurface`s (S02).
  - **Mirrors and decals:** the sea and decals do not show in mirrors (S01, S10).
  - **Trails:** trails are unlit (S10).
  - **Decal opt-out:** characters and vehicles opt out of decals with the `NoDecals` tag (S10).
  - **Rumble:** only Xbox-compatible pads rumble (S15).
  - **Holes:** holes are one heightfield cell wide, about 1.2 m on Ridgeback, so caves keep a mesh collar (S05).
  - **Layer contact:** the "dominant layer at a contact" is the layer of the contact manifold's cell (S05).
  - **Raw splat maps:** per-layer surfaces need raw splat maps, the kind `terrain.edit` makes (S05).
  - **Foot check:** the 2 cm foot check measures the sole, not the ankle joint (S12).
  - **Hands on the wheel:** they stay exact only when the driver is parented to the vehicle, by M55's seating (S12).
  - **Additive reference pose:** an additive layer's reference pose is the clip's first frame (S12).
  - **Look-at axis:** the look-at carries the head's forward axis as a field (S12).
  - **Playback position:** a start offset lands, but gameplay never reads a playback position; only test runs do (S09).
  - **Loading completion:** island loading completes at a tick the simulation fixes, never when a worker finishes (S06).
  - **Load on a worker:** `AssetManager::LoadAsync` exists. What is missing is scene-level preparation, a GPU upload budget and eviction (S06).
  - **Island addressing:** island entities are addressed by path, such as `/Islands/Landfall/...` (S06).
  - **Atlas size:** with 384 Japanese characters, the brief's 2026-11-23 count, a baked set should fit about a 2,048-pixel atlas against today's 8,192, about a sixteenth. ASCII and Latin-1 are always baked. This is an estimate; M53 measures it (S18).
  - **Latin breaking:** UAX #14 also breaks after hyphens and slashes, so Latin breaking changes there (S18).
  - **Key order:** `Loc.GetKeys` returns byte order (S18).
  - **Literal UI texts:** fonts take an explicit `Characters` string rather than scanning scenes (S18).
  - **Photos in tests:** test sessions with a GPU really capture photos (S08).
  - **The S19 sink:** it is M34's documented rule meeting a swinging deck, not a separate defect; M48 changes the rule, so a light body supports a character standing on it, and the game's planks can go back to 25 kg after phase 8 (S19).
  - **Lens:** depth of field lives on the camera (`CameraLens`), not on `PostProcess` (S08).

## Phase 8 reservation ledger

Phase 8's ledger (decision 8; ADR 0028 decision 17's form, as ADR 0042's phase 5 ledger and ADR 0052's phase 6 ledger), read at main `3aaf4b10` (engine 0.8.0), every value cited `path:line`. It was compiled from the six milestone drafts and a cross-check of them against each other and the code (31 findings, each applied to the milestone ADRs before this commit).
- **Train order:** M43, M44, M45, M46, M47, M48. In every shared list a later lander appends after the earlier ones and never reorders them. M46 merges `landing/phase8` once it holds M43, M44 and M45, then adapts in W46.4.
- **The rule:** where a milestone's ADR and this ledger differ, the ledger is the rule, and a deviation needs an amendment here on main.

### Format versions

| Format or version | Today (`3aaf4b10`) | Owner | Reserved, and after phase 8 |
|---|---|---|---|
| Cooked mesh `MeshData::FormatVersion` | 2 (`Engine/Source/Engine/Asset/MeshData.h:141`) | M46 | **3.** Version 2's `Reserved` word becomes `LodCount`. The wind section follows the morph section, then the levels' section; `MeshStreams::Wind` is bit 3. No reader keeps 2: every cooked mesh is rebuilt (M23's rule). Seeds of the `MeshData` fuzz target gain version 3 payloads. |
| Material: the file `MaterialData::CurrentVersion`, the cooked `FormatVersion` and `MaterialImporter::Version` | 2, 2 (`Asset/MaterialData.h:64`, `:66`) and 2 (`AssetPipeline/Importers/MaterialImporter.h:22`) | M46 | **3 and 3,** with the importer unchanged at 2. `MaterialWind` is the field `Wind`, after `UVOffset`. Files at 1 and 2 read with wind disabled and save as 3; a cached artifact of another payload version is rebuilt. Fixtures: `Tests/Data/Formats/Material/MaterialV1.upgraded.material` moves to 3; `MaterialV2.material` and `MaterialV2.upgraded.material` are new. The 140 tracked materials move to 3: FeatureTest's 118 through `Scaffold.py`, and the 22 of Rolling Ball (11), Breakout (8) and NativeTest (3) through a recorded `Editor --headless --project <P> --upgrade`. |
| `GltfImporter::Version` | 3 (`AssetPipeline/Importers/GltfImporter.h:180`) | M46 | **4:** five settings after `AnimationEvents` (`Lods` as `GltfLodSource`, `LodScreenSizes`, `LodTriangleRatios`, `LodMaxError`, `Wind`). A `.meta` without them reads the defaults, so no `.meta` is rewritten. |
| Irradiance volume: `IrradianceVolumeData::FormatVersion` and `IrradianceVolumeImporter::Version` | 1 (`Asset/IrradianceVolumeData.h:64`) and 1 (`AssetPipeline/Importers/IrradianceVolumeImporter.h:24`) | M45 | **2**, with the importer unchanged at 1. A relight block follows the coefficients. A volume without the block is written as version 1, byte for byte today's, so FeatureTest's committed bakes hold. The cooked payload is always 2, and no `.meta` moves. The `IrradianceVolumeData` fuzz seed gains a block. |
| Entity document, replay, graph, project file, pak, `GameManifestBuildVersion`, `NativeApiVersion`, protocol | 1, 5, 2, 1, 2, 2, 1 and {1,0} (ADR 0058's ledger) | none | Unchanged. |
| Existing components | today's versions | none | Unchanged. M44's centre of mass is the `MassProperties` component, not a `RigidBody` field. M46's cull distance is `RenderDistance`, not a `MeshRenderer` field. M48 adds no field: `CharacterController` stays version 1, and only the descriptions of `Mass` and `GetVelocity` change. |
| New components | — | M43, M44, M45, M46, M47 | Each at version 1: `Static` (M43); `MassProperties`, `WheeledVehicle` and `VehicleWheel` (M44); `Sky` (M45); `RenderDistance` and `Wind` (M46); `Water` and `Buoyancy` (M47). |
| `EngineVersionString` | 0.8.0 (`Engine/Source/Engine/Core/BuildId.h:38`) | **M48, the last lander** | **0.9.0** at M48's merge into `landing/phase8`, with FeatureTest regenerated by `Scaffold.py` on the merged tree. The demos' committed replays keep the versions they were recorded with. No other lander bumps it. |

### Allocations

#### Registries

| Allocation | Today (`3aaf4b10`) | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| ADR numbers | 0059 is the last record and 0060 the program | M43 0061, M44 0062, M45 0063, M46 0064, M47 0065 and M48 0066, each amended per wave | A record outside the milestones takes 0067 on. |
| Component categories (`Scene/Components/BuiltinComponents.h:78-129`; registration functions `:134-158`; `BuiltinComponentsTests.cpp:750`) | 16: Core, Rendering, Physics, Audio, Scripting, Rendering2D, Physics2D, Ui, Animation, Particles, Probes, Terrain, MaterialParameters, Fog, Navigation, Joints. 16 functions, `RegisterJointsComponents` last. | M44: Vehicles (`Registration/VehiclesRegistration.cpp`, `RegisterVehiclesComponents`).<br>M46: RenderDistance (`RegisterRenderDistanceComponents`), then Wind (`RegisterWindComponents`), each in a registration file of its own.<br>M47: Water (`Registration/WaterRegistration.cpp`, `RegisterWaterComponents`). | **20:** the 16, then Vehicles, RenderDistance, Wind and Water. `RegisterBuiltinComponents` (`BuiltinComponents.cpp`) calls the four new functions in that order, and `BuiltinComponentsTests.cpp:750`'s list ends with them. |
| Components (`BuiltinComponents::Size`, `BuiltinComponentsTests.cpp:44`) | 64. Core ends with `PrefabLink` (`BuiltinComponents.h:81`), Rendering has `Environment` sixth (`:84`), Physics ends with `ColliderSurface` (`:88`) and Joints ends with `FixedJoint` (`:129`). | M43: `Static` after `PrefabLink` (mid-list).<br>M44: `MassProperties` after `ColliderSurface` (mid-list), and `WheeledVehicle` and `VehicleWheel` in Vehicles.<br>M45: `Sky` after `Environment`, before `PostProcess` (mid-list).<br>M46: `RenderDistance` and `Wind`, each alone in its category.<br>M47: `Water` and `Buoyancy` in Water. | **73.** |
| Registry enums and structs | — | M43: `StaticScope` {Subtree, EntityOnly, NotStatic}.<br>M44: `VehicleTransmissionMode`, `VehicleWheelCast`, `VehicleCurveKey`, `VehicleDifferential`, `VehicleAntiRollBar`.<br>M46: `MaterialWind` (Material) and `GltfLodSource` (an import setting).<br>M47: `WaterShape`, `WaterWave`. | Every value of `StaticScope`, `VehicleTransmissionMode`, `VehicleWheelCast` and `WaterShape` is used in FeatureTest (gate 1b). |
| Runtime-only components | as §5.3 lists | M43: `HierarchyStaticTag` (amended 2026-11-24: the canonical keys are a scene-side table, not a runtime-only component; `Docs/Decisions/0061-m43-static-scenery.md`, the W43.1 record). | Neither is serialized or hashed. |
| Validation codes (`EditorCore/Project/ProjectValidator.cpp:115-225` `ValidatorCodes`, `:230-500` `ValidatorCodeInfos`, `:514` static_assert) | 75, the last M42's `RENDER_REFLECTION_INVALID` (`:224`) | Appended to both tables in this order, none auto-fixable:<br>M43: `SCENE_STATIC_MOVES` (Warning).<br>M44: `PHYSICS_MASS_UNUSED` (Warning), then `PHYSICS_VEHICLE_INVALID` (Error).<br>M45: `SKY_LIGHT_INVALID`, `SKY_ENVIRONMENT_IGNORED` and `PROBE_NOT_RELIGHTABLE` (Warnings).<br>M46: `ASSET_LOD_INVALID` (Warning; an import diagnostic).<br>M47: `WATER_INVALID`, `WATER_WAVES_TOO_STEEP` and `PHYSICS_BUOYANCY_INVALID` (Warnings). | **85,** the last `PHYSICS_BUOYANCY_INVALID`. |
| Validation code arrays (`ProjectValidatorTests.cpp:1386-1388`'s count line and `:1450-1454`'s order chain) | `59 + PhysicsDiagnosticCodes + Physics2DDiagnosticCodes + PhysicsSurfaceDiagnosticCodes + PhysicsJointDiagnosticCodes + BoneAttachmentDiagnosticCodes + PlanarReflectionDiagnosticCodes`; `codes.back()` is `RenderReflectionInvalidCode` | Each code sits in an array of its own milestone's header:<br>M43: `StaticSceneryDiagnosticCodes` (1), `Scene/StaticScenery.h`.<br>M44: `PhysicsMassDiagnosticCodes` (1), `Scene/PhysicsMassValidation.h`; `PhysicsVehicleDiagnosticCodes` (1), `Scene/PhysicsVehicles.h`.<br>M45: `SkyDiagnosticCodes` (3, `PROBE_NOT_RELIGHTABLE` included), `Scene/SkyValidation.h`.<br>M46: `AssetLodInvalidCode`, inline in `Asset/AssetDiagnostic.h` beside the other `ASSET_*` codes, and in `GetAssetDiagnosticCodes()` (`Asset/AssetDiagnostic.cpp:12`, 13 codes, which becomes 14).<br>M47: `WaterDiagnosticCodes` (3), `Scene/WaterValidation.h`. | The count line becomes `60 + ... + StaticSceneryDiagnosticCodes + PhysicsMassDiagnosticCodes + PhysicsVehicleDiagnosticCodes + SkyDiagnosticCodes + WaterDiagnosticCodes`. The order chain runs from `RENDER_REFLECTION_INVALID` through the ten codes, and `codes.back()` is `PhysicsBuoyancyInvalidCode`. |
| Validation checks (`ProjectValidator.cpp:1656-1672` `CheckScene`; `:1247-1275` `CheckPhysics`) | `CheckScene` ends with `CheckPlanarReflections` (`:1670`) and then `CheckRenderScene`. `CheckPhysics` ends with M37's joints (`:1258-1260`). | M44: inside `CheckPhysics`, after the joints, the mass diagnostics and then `ComposePhysicsVehicles`' diagnostics.<br>M45: `PROBE_NOT_RELIGHTABLE` inside `CheckProbes`.<br>M46: none in `CheckScene`. Its code arrives as an import diagnostic (`ImportDiagnosticCodes`, `:522-528`, gains it).<br>After `CheckPlanarReflections`, in this order: M43's `CheckStaticScenery`, M45's `CheckSky`, M47's `CheckWater`. | Each check is a call of its own, and none reorders another. |
| Settings sections (`Project/ProjectSettings.h:284-298`) | 12: Window, Simulation, Physics, Input, Rendering, Scripting, Export, Testing, SortingLayers, Physics2D, Localization, Ui | none (M43's 32 m cell is an engine constant) | 12 |
| `AssetType` | None 0 to NavMesh 19 | none | unchanged |
| Built-in handles (`Asset/BuiltinAssets.h:77`) | Textures 0x0181 to 0x018c, `DissolveNoiseTexture` last | M47: `WaterNormal` 0x018d and `WaterFoam` 0x018e, both procedural and never compressed. `Resources/EngineAssets.json` stays sorted by handle. | Textures 0x0181 to 0x018e, 14 of the block's 64. |
| `PlaySessionPhase` | the order below | none | unchanged |
| State-hash blocks | Scene, tick, Random, id draws, physics (bodies, characters, the joint part last), native, physics2d, ui, save data, world pause, locale | M44 adds a vehicle part at the end of the physics block, after the joint part (`Scene/PhysicsSystem.cpp:2569`), and `AppendStateHash`'s early return (`:2533`) also requires that no vehicle frames are kept. The others add none: M43's set and tags, M45's and M46's rendering, M47's planes and M48's mode are not hashed. | No new block. The physics block ends with the joint part, then the vehicle part. |

#### Script API

| Allocation | Today (`3aaf4b10`) | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| Namespaces (`Resources/Scripting/Engine.d.luau:610-2367`) | 22 | None. M47's `Physics.SampleWater` and the alias `WaterSample` reopen `Physics` from `Bindings/Water.cpp`, so `Bindings/Physics.cpp` is untouched. | 22 |
| `RegisterBindings.cpp` and `Scripting/Private/BindingRegistration.h` | ends with `RegisterJoints` (`RegisterBindings.cpp:57`) | `RegisterVehicles` (M44, `Bindings/Vehicles.cpp`), then `RegisterWind` (M46, `Bindings/Wind.cpp`), then `RegisterWater` (M47, `Bindings/Water.cpp`) | Three lines after `RegisterJoints`. |
| Proxy types (generated) | One per script-visible component. `Navigation` and `NavModifier` are hidden (ADR 0045 decision 5). | M43: `Static`. M44: `MassProperties`, `WheeledVehicle`, `VehicleWheel`. M45: `Sky`. M46: `RenderDistance`, `Wind`. M47: `Water`, `Buoyancy`. | +9 types, all script-visible. |
| Proxy methods | `CharacterController` has 7 (`Bindings/Components.cpp:532-550`) | M44: 12, on `WheeledVehicle` (`GetSpeed`, `GetEngineRpm`, `GetGear`, `IsShifting`) and `VehicleWheel` (`IsTouching`, `GetContact`, `GetSuspensionLength`, `GetSuspensionForce`, `GetRotation`, `GetSteerAngle`, `GetAngularVelocity`, `GetSlip`).<br>M46: `Wind:Sample`.<br>M47: `Water:SampleHeight`, `SampleNormal`, `SampleVelocity`, `IsUnderwater`.<br>M48: `CharacterController:MoveFree`, after `Move` (`Components.cpp:533`). | 18 new methods; `CharacterController` has 8. |
| Namespace functions and aliases | — | M47: `Physics.SampleWater` and the alias `WaterSample` | +1 function, +1 alias |
| Behaviour callbacks and reserved field names | 28, ending with `OnJointBreak` and `OnLocaleChanged` | none | 28 |
| `IScriptHost` (`Scripting/ScriptHost.h`) | ends with `GetMusic` (`:250`) | none. The reads go through `GetPhysics()` and the host's frame state. | unchanged |
| `PerformanceStats` (`Scripting/ScriptPerformanceStats.h:15-50`) | 24 members, ending with `DroppedPlanarReflections` | M43: `TransformsUpdated`, `EntitiesVisited`, `StaticCellRebuilds`, `StaticItems`, `StaticCellsVisible`.<br>M45: `SkyUpdates`.<br>M46: `LodCrossFades`, `DistanceCulledMeshes`.<br>M47: `WaterSurfaces`. | **33,** appended in that order. They are filled by `Session/SessionStatistics.cpp` and returned by `Bindings/Application.cpp`. |
| `ScriptLimits.h` | as today | none (M44's caps are engine constants) | unchanged |

#### Methods and stats

| Allocation | Today (`3aaf4b10`) | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| Automation methods (`Docs/Reference/Methods.json`, Architecture §13.5 "(126)" at `Docs/Architecture.md:1857`) | 126 | M44: `physics.vehicleInfo`, registered by `RegisterPhysicsMethods` and `RegisterPhysicsMethodTypes`. It is in the observe domain, read-only, batch-allowed and in the Runtime subset, with `SceneRelation::None`.<br>M47: `water.sample`, a shared method: `RegisterWaterMethodTypes` after `RegisterUiMethodTypes` (`RegisterSharedMethods.cpp:47`) and `RegisterWaterMethods` after `RegisterUiMethods` (`:71`), with `SceneRelation::Target`. | **128.** `RegisterMethods.cpp` is unchanged. `SceneTargetTests.cpp` (`:147-151`) gains both rows, in train order. |
| MCP tools (`Tools/MCP/catalog.json`, `PROXIED_TOOLS`) | 86 | none (neither method is a tool) | 86 |
| Result and param fields | `physics.bodyInfo` ends `..., groundCollider, squeezed, squeezedBy, tick` (`Automation/Methods/PhysicsMethods.h:55-82`); `LightingBakeProbe` holds `{entity, path, asset, changed}` (`EditorCore/Automation/LightingMethods.h:36-42`) | `physics.bodyInfo`, before `tick`: M44's `centerOfMass`, then M47's `buoyancy {water, submergedVolume, totalVolume}` (null without a `Buoyancy`), then M48's `lastMove` ("Walk" or "Free", empty for a body that is not a character). In the engine, `PhysicsBodyReport` gains `CenterOfMass` and then `Buoyancy` after `Character` (`Scene/PhysicsSystem.h:425`), and `PhysicsCharacterState` gains `LastMove` (`:368-382`).<br>`lighting.bake`'s `LightingBakeProbe` gains M45's `relightable` (M26's frozen wire format, a reviewed change). | — |
| `stats.get` top level (`StatsGetResult`) | 18 fields, ending with `particles` | M43: `transformsUpdated`, `entitiesVisited`, `staticCellRebuilds` (0 without a session) | 21 |
| `stats.get` view summary (`StatsViewSummary`) | 32 fields, ending with `planarReflectionEntities` | M43: `staticItems`, `staticCells`, `staticCellsVisible`, `dynamicItems`.<br>M45: `skyUpdates`, `relitIrradianceVolumes`.<br>M46: `meshLodDraws` (five counts), `lodCrossFades`, `distanceCulledMeshes`.<br>M47: `waterSurfaces`, `underwater`. | 43 |
| `RenderStats` (`Renderer/RenderStats.h:98-101`) | ends with `PlanarReflectionEntities` | M43: `StaticItems`, `StaticCells`, `StaticCellsVisible`, `DynamicItems`.<br>M45: `SkyUpdates`, `RelitIrradianceVolumes`.<br>M46: `MeshLodDraws` (five), `LodCrossFades`, `DistanceCulledMeshes`.<br>M47: `WaterSurfaces`, `Underwater`. | +11 fields, appended in that order. |
| Stats panel rows (`Editor/Panels/StatsPanel.cpp:172`) | ends with "Planar reflections" | "Static scenery" (M43), "Sky" (M45), "Mesh LODs" (M46), "Water" (M47) | +4 rows. The landing renders the six editor-UI goldens on the merged tree (the rules at the end). |
| Pass stats rows (`RenderPassDeclarationTests.cpp:122-127`) | 41 | M45: `SkyLuts`, `SkyIbl` and `ProbeRelight` after `LightClusters`, and `Sky` after `Skybox`.<br>M47: `WaterRefraction` and `Water` after `Sky`, and `Underwater` after `Particles` (first in HdrPost). | **48** (the full list is under "Render passes"). |

#### Data and formats

| Allocation | Today (`3aaf4b10`) | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| Goldens (`Tests/Golden/nvidia-62x/`) | 56: 50 scene goldens and the six editor-UI images | M45: `SkyDay`, `SkyOvercast`, `SkyProbes` (`GoldenSky.jsonl`; `SkyProbes` depends on its bake's device class, `Docs/Backlog.md:285`).<br>M46: `MeshLods` (`GoldenMeshLods.jsonl`) and `Wind` (`GoldenWind.jsonl`).<br>M47: `Water`, `WaterUnderwater`, `WaterWaterline` (`GoldenWater.jsonl`).<br>M43, M44 and M48: none. Every existing golden stays byte-identical, and a drift is a bug, never a golden update. | **64.** The golden-images skill's scene list takes them in train order. |
| Perf metrics (`Scripts/Lib/perf.py:49-50` `BUDGETS`; parts in `Scripts/Perf.py:88` `CAPTURE_PARTS`) | 4 budgets: `playCopy/1000Entities` 30, `fog/Fog/gpuCostMs` 0.5, `navigation/150Agents/tickMs` 8.0, `reflections/Mirrors3/gpuMs` 2.0. Parts: playCopy, scenes, navigation, replay, look. | M43: `staticScenery/20000Entities/cpuMs` 2.0, and `stateHash/20000Entities/ms` with no budget, in a new part `staticScenery`.<br>M45: `sky/Static/gpuMs` 0.3 and `sky/Turning/gpuMs` 0.6, in `look`.<br>M46: `lod/Forest/gpuMs` 3.0, in `look`.<br>M47: `water/Ocean/gpuMs` 1.0 and `water/Underwater/gpuMs` 0.3 in `look`, and `water/Buoyancy64/tickMs` 1.0 in a new part `water` (a `--renderer none` editor's tick). M47's budgets stay UNVERIFIED until they are measured on `nvidia-62x`. | **11 budgets and 12 metrics,** all warning-only. `CAPTURE_PARTS` gains `staticScenery` and then `water`. `test_perf.py` gains each milestone's cases. |
| Fuzz targets (`Tests/Data/Fuzz/Targets.json`) | 53 | None new. Seeds are extended: M45 `IrradianceVolumeData` (format 2); M46 `MeshData`, `MaterialData` and `GltfImporter` (version 3 payloads and materials, the level and `_WIND` glTFs); M47 `Bindings` (the water calls) and `SceneSerializer` (`Tests/Data/Scenes/AllComponents.scene` gains a `Water` and a buoyant body); M48 `Bindings` (a `MoveFree` family, `ScriptBindingFuzzTests.cpp:91`). | 53. The 1,000,000-iteration run waits for the program's hardened gate (ADR 0060 decision 7). |
| Vendored libraries (`Vendor/`) | 25 directories | M46: meshoptimizer (approved, ADR 0060 decision 5), as `Vendor/meshoptimizer/` with its `VENDOR.md` | 26 |

#### FeatureTest

| Allocation | Today (`3aaf4b10`) | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| IdSeed blocks | `Projects/FeatureTest/Scaffold/Scaffolds.json`: 101 scaffolds, the highest seed 3902 (`GoldenPlanarReflections.jsonl`), and the last two `Suites.jsonl` (1515) and `Replays.jsonl` (1516). | M43 4000-4099, M44 4100-4199, M45 4200-4299, M46 4300-4399, M47 4400-4499, M48 4500-4599, all free. | Taken: 4001-4002, 4101-4102, 4201-4203, 4301-4305, 4401-4403, 4501-4502. T-SEEDGUARD refuses a duplicate. |
| Scaffolds | 101 | Listed after main's in train order, all before `Suites.jsonl` and `Replays.jsonl`:<br>M43: `StaticScenery.jsonl` 4001, `StaticSceneryReplay.jsonl` 4002.<br>M44: `Vehicles.jsonl` 4101, `VehiclesReplay.jsonl` 4102.<br>M45: `Sky.jsonl` 4201, `SkyReplay.jsonl` 4202, `GoldenSky.jsonl` 4203 (golden; `Renderer` vulkan).<br>M46: `MeshLods.jsonl` 4301, `Wind.jsonl` 4302, `WindReplay.jsonl` 4303, `GoldenMeshLods.jsonl` 4304 (golden), `GoldenWind.jsonl` 4305 (golden).<br>M47: `Water.jsonl` 4401, `WaterReplay.jsonl` 4402, `GoldenWater.jsonl` 4403 (golden).<br>M48: `CharacterMoves.jsonl` 4501, `CharacterMovesReplay.jsonl` 4502. | **118;** the highest seed is 4502. A golden scaffold writes only below its `GoldenDirectories`. |
| Suites (`Testing.Suites`, one `Suites.jsonl` patch line unioned by hand) | 116 | `StaticScenery` (M43), `Vehicles` (M44), `Sky` (M45), `MeshLods` and `Wind` (M46), `Water` (M47), `Physics.CharacterMoves` (M48). Each runs in the Editor, Release and Dist modes. Amended 2026-11-24 (M48's W48.3 review): a replay's recording suite, `Record.<Name>` (Editor only, as main's `Record.Physics2D` and `Record.TextInput`), is bound too where the milestone's replay scaffold binds one, after its milestone's suite: M48's `Record.CharacterMoves`. | 123 plus the recording suites bound (124 with M48's; at most 129, one per new replay). The landing counts the merged tree. |
| Replays (`Assets/Tests/Replays/*.replay`) | 26 | `StaticScenery`, `Vehicles`, `Sky`, `Wind`, `Water`, `CharacterMoves`, each recorded by its own milestone's scaffold, never in `Replays.jsonl`. Each verifies at one hash in Debug, Release and Dist and fails without its input. M48's last lander re-records every replay at 0.9.0. | 32 |
| Scenes (tracked `.scene` files in FeatureTest) | 104 | M43: `StaticScenery`.<br>M44: `Vehicles`.<br>M45: `Sky`, `GoldenSky/SkyDay`, `GoldenSky/SkyProbes` (amended 2026-11-24: a golden scene's image takes its scene's name, so the scenes are named after the goldens `SkyDay` and `SkyProbes`, and `Probes` is GoldenProbes' scene already; ADR 0063's W45.2 record).<br>M46: `MeshLods`, `Wind`, and its two golden scenes.<br>M47: `Water` and its golden scene.<br>M48: `CharacterMoves`. | 116, all soak subjects at the program's hardened gate. |
| Coverage gates | — | Gate 1: every new component. Gate 1b: `StaticScope`, `VehicleTransmissionMode`, `VehicleWheelCast`, `WaterShape`. Gate 2: M44's 12 methods, `Wind:Sample`, M47's four methods and `Physics.SampleWater`, `MoveFree`. Gate 4: every new proxy's fields. Gate 5: `physics.vehicleInfo` (`test_physics.py`), `water.sample` (`test_water.py`). Gate 6: the ten fixtures. Gate 7: every description. Gate 9: mesh and Material version 3 (M46). Gate 8: none. | — |

#### Validation fixtures (`Tests/Data/Generate/MakeValidationFixtures.py`)

- **`COMPONENT_ORDER`** (`:73-84`):
  - **Today:** it is `BuiltinComponents`' order followed by the validator's test components. It reads `"PrefabLink", "MeshRenderer", ..., "Environment", "PostProcess", ..., "ColliderSurface", "AudioSource", ..., "FixedJoint", "ValidatorTarget", "ValidatorFollower"`.
  - **After phase 8**, with every new name before `ValidatorTarget`:
    - `"Static"` after `"PrefabLink"` (M43);
    - `"MassProperties"` after `"ColliderSurface"` (M44);
    - `"Sky"` after `"Environment"` (M45);
    - after `"FixedJoint"`: `"WheeledVehicle"`, `"VehicleWheel"` (M44), `"RenderDistance"`, `"Wind"` (M46), `"Water"`, `"Buoyancy"` (M47), then `"ValidatorTarget"`, `"ValidatorFollower"`.
  - **`COMPONENT_VERSIONS`** is unchanged, since every new component is version 1.
- **The fixture blocks of `validation_fixtures()`** (`:532-1065`; the last today is `item = fixture("RENDER_REFLECTION_INVALID")` at `:1061`, before `return fixtures` at `:1065`). Ten blocks are appended, in this order:
  - `SCENE_STATIC_MOVES` (M43);
  - `PHYSICS_MASS_UNUSED`, `PHYSICS_VEHICLE_INVALID` (M44);
  - `SKY_LIGHT_INVALID`, `SKY_ENVIRONMENT_IGNORED`, `PROBE_NOT_RELIGHTABLE` (M45);
  - `ASSET_LOD_INVALID` (M46, with a glTF from `MakeGltfFixtures.py`);
  - `WATER_INVALID`, `WATER_WAVES_TOO_STEEP`, `PHYSICS_BUOYANCY_INVALID` (M47).
- **Each block also adds:**
  - its directory `Tests/Data/Validation/<CODE>/`;
  - its line in the generated `Tests/Data/Validation/README.md`;
  - its row in the game-debugging skill's `validation-codes` page;
  - its §13.7 row.
- **The generator's module comment** (`:33`) names the codes whose fixtures reference meshes or glTF files. M46's code joins that list.

### Render passes, pipelines and shaders

#### Pass declarations (`Renderer/RenderPassDeclaration.h:167-265`)

- **Today:** 13 stages and 34 declarations.
  - 77 startup pipelines: `RenderPassDeclarationTests.cpp:252`, and `SceneRendererTests.cpp:475`, `:483`, `:484` and `:495`.
  - 24 mesh pipelines (`RenderPassDeclarationTests.cpp:245`).
  - 41 stats rows.
  - 34 programs, sorted, in `Resources/Shaders/Shaders.json`.
- **Phase 8 adds no stage.** Its declarations go in these places:

| Stage | Today | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| Ambient | DepthPyramid, Gtao, LightClusters (`:189`) | M45: `SkyLighting` after `LightClusters`, with rows `SkyLuts`, `SkyIbl` and `ProbeRelight` and 10 pipelines (the Sky program's six computes and `EnvironmentBake`'s four, the same SPIR-V) | DepthPyramid, Gtao, LightClusters, SkyLighting |
| Forward | PlanarReflections, BrdfLut, ForwardOpaque, TerrainForward, Skybox (`:204`), Ssr, ForwardTransparent, Overdraw | M45: `Sky` directly after `Skybox` (row `Sky`, 1 pipeline, target `SceneColor`).<br>M47: `Water` after `Sky` and before `Ssr` (rows `WaterRefraction` and `Water`, target `WaterRefraction`, 2 pipelines: the surface, and the surface with `EntityId`). | PlanarReflections, BrdfLut, ForwardOpaque, TerrainForward, Skybox, Sky, Water, Ssr, ForwardTransparent, Overdraw |
| HdrPost | Taa (`:239`, "first in HdrPost"), Bloom, Exposure | M47: `Underwater` first, before `Taa` (row `Underwater`, 1 pipeline, program `Water`) | Underwater, Taa, Bloom, Exposure |
| All other stages | unchanged | none | unchanged |
| **Totals** | 34 declarations, 41 rows, 77 pipelines, 34 programs | M45 +2, +4, +11, +1 (`Sky`). M47 +2, +3, +3, +1 (`Water`). | **38 declarations, 48 rows, 91 pipelines, 36 programs,** with `MeshPipelineCount` still 24. The declaration header's pipeline comment (`:151-166`) names each addition. |

- **The stats rows after phase 8, in order (48):**
  - Prepare, Skinning, DirectionalShadows, SpotShadows, PointShadows;
  - DepthNormal, TerrainDepthNormal, DepthPyramid, GTAO, GTAODenoiseHorizontal, GTAODenoiseVertical, LightClusters, **SkyLuts, SkyIbl, ProbeRelight**;
  - PlanarReflection0 to PlanarReflection3, ForwardOpaque, TerrainForward, Skybox, **Sky, WaterRefraction, Water**, SSR, ForwardTransparent, Overdraw;
  - Sprites, Lights2D, Particles, **Underwater**, TAA, Bloom, Exposure;
  - Tonemap, FXAA, Text, Ui, Upscale;
  - SelectionMask, SelectionDilateHorizontal, SelectionDilateVertical, SelectionComposite, Wireframe, Overlays, Labels, Letterbox.
- **Programs** (`Shaders.json`, sorted): `Sky` goes between `Skinning` and `Skybox`, and `Water` after `Upscale`. 34 become 36.
- **Recording:**
  - M45: `RecordAmbientStage` ends with `RecordSkyLighting` after `RecordLightClusters` (`SceneRenderer.cpp:2325`). `RecordForwardStage`'s sky block (`:2447-2460`) draws the Sky in the Skybox's place.
  - M47: its Forward call follows M45's sky block. The depth pyramid's gate (`:2306`) becomes `frame.Ao || frame.Ssr || frame.Water`. Its HdrPost call precedes `RecordTaa` (`:3199`).

#### Binding layouts (set 0 per layout; the registers in `Renderer/Private/ForwardPipelines.h:61-112`)

`PipelineFactory`'s reflection check refuses a layout item that no entry point of the program declares (`Graphics/PipelineFactory.cpp:647-652`). So every program that shares a layout declares each item of that layout, those it does not read included (ADR 0042's `Terrain.slang` row).

| Layout | Today | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| Forward view (`ForwardPipelines.cpp:66-102`): the Scene program's forward variants, Terrain, and M47's Water set 0 | b0 to b5; b6 push constants (`DrawConstantsSlot`, `:61`); b7 `PlanarReflectionConstants`; t0 to t3, t5, t6 and t8 to t20; s0 to s2. t4 and t7 are free. | M43: t21 `StaticInstances` and t22 `InstanceIndices`, after t20's item.<br>M46: b8 `WindConstants`, after M43's items.<br>M45: none (t3 takes the sky's cube, and b2 and b5 keep their layouts).<br>M47: none (its set 0 is a variant of this layout's set, with `SceneNormals` and the AO swapped for neutral textures). | b0 to b8, t0 to t3, t5, t6, t8 to t22, s0 to s2. t4 and t7 are still free. |
| Prepass view (`:43-54`) | b0, b6 push constants, t5, t10, t16, s0, s2 | M43: t21 and t22. M46: b8. | b0, b6, b8, t5, t10, t16, t21, t22, s0, s2 |
| Overdraw view (`:56-64`) | b0, b6 push constants, t10, s2 | M43: t21 and t22. M46: b8. | b0, b6, b8, t10, t21, t22, s2 |
| Shadow (`Renderer/ShadowPass.cpp:32-66`) | Opaque: b0 `ShadowCasterConstants`, t10, b6 push constants. Mask adds t16 and s2; set 1 is the material (pixel stage). | M43: t21 and t22 in both variants. M46: b8 in both variants. | b0, b6, b8, t10, t21, t22, plus t16 and s2 for Mask |
| SelectionMask (`Renderer/SelectionPass.cpp:50-80`; 6 of the Selection declaration's 8 pipelines, `SelectionPass.h:69`) | push constants at slot 0, t0, t10 | M43: none (a selected static item's record is copied into the frame's `Instances`). M46: b8. | slot 0 push constants, b8, t0, t10 |
| Programs that declare items unread | `Terrain.slang` declares t10, t16, b7 and t17 to t20 (`:65-80`) | `Terrain.slang`: M43's t21 and t22, then M46's b8.<br>M47's `Water.slang`: every forward set-0 item it does not read, M43's and M46's included. Its variant set binds M43's static buffers and M46's `WindConstants` as the transparent set binds the forward set's (`SceneRenderer.cpp:2468-2478`). | — |
| Own layouts | — | M45: the Sky program's (`Shared/SkyConstants.h`, the LUTs; `SkyResults` as a UAV). M47: Water's set 1, its registers fixed by the render stream (`Shared/WaterConstants.h` as a structured buffer, `WaterRefraction`, `ViewDepth`, the normal and foam maps). Amended 2026-11-24 (M47's integrated W47.2 review): the planar slot is not in set 1; a water samples the forward set's planar slot (set 0's b7 and t17 to t20), chosen by its record's `PlanarSlot`. | — |
| Mesh vertex bindings (`ForwardPipelines.h:133`, `:136`) | 0 `MeshVertex`, 1 `MeshAttributeStreamSlot`, 2 `PreviousPositionSlot` | M46: 3, the wind stream (or the cache's shared default stream of zeros), in all 36 mesh pipelines: Scene 24, Shadow 6 and SelectionMask 6. | 0 to 3 |

- **Binding sets.** The sets built on these layouts follow the same order, in train order:
  - the forward, prepass and overdraw sets (`SceneRenderer.cpp:2217`, `:2234`, `:2389`);
  - the mirror view's set (`SceneRendererReflections.cpp:370`);
  - the Shadow sets and the SelectionMask sets.

#### Shared shader structs and flags

| Struct or list | Today | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| `ViewConstants` (`Resources/Shaders/Shared/ViewConstants.h:82`) | 512 bytes | none | 512 |
| `DrawConstants` (`Shared/DrawConstants.h:69-77`) | 16 bytes: `FirstInstance`, `Padding0`, `Padding1` (UInt2) | M43: `Padding0` becomes `Flags`, with the push-constant bit `DrawConstantsStaticInstances` = 1.<br>M46 (W46.4; amended 2026-11-25): `Padding1.x` becomes `WindResponse`, the wind response of a static draw's material, with the `Flags` bit `DrawConstantsWind` = 2, because a static item's one record cannot hold two submeshes' responses (a tree's bark and leaves); the static records then hold nothing from the material. | 16 bytes. `Padding1.y` is free, and the next `Flags` bit is 4. |
| Draw flags (`InstanceRecord::Flags`; `DrawConstants.h:29-39`) | 1 Mirrored, 2 ReceiveShadows, 4 PreviousPositions, 8 MaterialParameters, 16 PlanarReflection | M46: `DrawFlagWind` = 32. No other milestone takes one. | 1 to 32, and the next is 64. |
| `InstanceRecord` (`Shared/InstanceRecord.h:37-60`) | 208 bytes; `Padding1` and `Padding2` free (`:55-56`) | M46: `Padding1` becomes `LodFade` (signed, 0 for none), and `Padding2` becomes `WindResponse` (4 × unorm8) | 208 bytes, with no free word left. |
| `InstanceIndex` (new, in `Shared/InstanceRecord.h`) | — | M43: `{uint32_t Record; uint32_t Reserved}`, 8 bytes. `Reserved` is 0 and unread at M43.<br>M46 (W46.4): `Reserved` holds a static entry's signed fade, returned by M43's load function in `Common/Instances.slang`. | 8 bytes, with no free word left. |
| New shared headers | — | M45 `Shared/SkyConstants.h`; M46 `Shared/WindConstants.h`; M47 `Shared/WaterConstants.h` | `ShadersTests.cpp:811` ("Shaders: SharedStructsMatchReflection") gains `InstanceIndex`, `SkyConstants`, `WindConstants` and `WaterConstants`, in that order. |
| Existing constant buffers | `EnvironmentConstants` 192 (`EnvironmentConstants.h:42`), `FogConstants` 128 (`FogConstants.h:56`), `ProbeConstants` 2448 (`ProbeConstants.h:74`) | M45 copies into them on the GPU, with no layout change | unchanged |
| New common shader files | — | M43 `Common/Instances.slang` (amended 2026-11-25: at W46.4, M46 extends its `GetInstanceIndex` and `LoadInstanceRecord` bodies, so the fragment stage gets a static entry's index with `StaticInstanceIndexBit` and the load returns `LodFade` from `InstanceIndices[i].Reserved`, and its static load ORs `DrawFlagWind` and takes `WindResponse` from the draw's constants in the vertex stage); M45 `Common/Atmosphere.slang`; M46 `Common/Wind.slang` and `Common/LodFade.slang`; M47 `Common/Waves.slang` | — |

#### Snapshot (`Renderer/RenderSnapshot.h`, frozen; M43 owns it for the phase)

| Item | Today | Phase 8, in train order | After phase 8 |
|---|---|---|---|
| `RenderSnapshot` members | the last is `PlanarReflections` (`:877`) | `StaticSet` (M43, `Ref<const RenderStaticSet>`), then `Sky` (M45), then `Wind` (M46), then `Waters` (M47) | ..., `PlanarReflections`, `StaticSet`, `Sky`, `Wind`, `Waters` |
| Types before `RenderSnapshot` | — | `RenderSky` (M45), then `RenderWind` (M46), then `RenderWaterShape`, `MaxWaterWaves` and `WaterItem` (M47). `RenderStaticSet` and `RenderStaticCell` live in M43's own header. | — |
| `MeshDrawItem` | as today | M46: `Distance` appended. M43's static cells hold `MeshDrawItem`s, and M46's W46.4 fills it there. | +1 member |
| Free functions | `ComputeReverseZProjection` (`:920-921`) | M45: its two declarations (`ApplySkyLightDriving` among them) beside it | — |
| `SnapshotHeaders` (`Scripts/ModuleRules.json`) | 3 files | M43: `Engine/Source/Engine/Renderer/RenderStaticSet.h` | 4 |
| Pick ids | dense in snapshot order (`RenderSnapshot.h:342`, `:834`) | M43: a static record's id is `StaticPickIdBase` (2^31) plus its cell's slot and index. Dynamic items, terrains and M47's waters keep the dense range, in that order: the waters' ids follow the terrains'. | — |

### Execution order

**PlaySessionPhase is unchanged.**
- The fixed step: InterpolationSnapshot, ApplyInput, TextLatch, UiInput, StartFlush, UiEvents, FixedUpdate, Tasks, NativeStep, SpriteAnimation, AnimationSystem, PreStepTransformUpdate, PhysicsPreStep, PhysicsStep, PhysicsPostStep, Physics2DPreStep, Physics2DStep, Physics2DPostStep, DestroyFlush, PostStepTransformUpdate and UiLayout.
- The frame phase: LatchFrame, Update, LateUpdate, FrameDestroyFlush, FrameTransformUpdate, FrameUiLayout, AudioUpdate, Particles and RenderExtraction.
- Every phase 8 system is the world's, so the world pause holds it.

**PhysicsPreStep's items** (`Scene/PhysicsSystem.h:31-77`; `Scene/PhysicsSystem.cpp:1473-1615`):
1. Rebuilds (items 1 and 2), M36's surfaces and M37's joints (`:1482-1493`). M44's `SynchronizeVehicles` follows `SynchronizeJoints`, here and in `Rebuild` and `SynchronizeBodies`.
2. Items 3 and 4: the kinematic moves and the teleports (`:1495-1578`). M43 drives this owner loop from its lists.
3. `WakeOwners` (`:1579`).
4. **4b (M44):** the vehicles' input, in canonical order.
5. **4c (M47):** buoyancy, over the `Buoyancy` view in canonical order.
6. **Item 5:** the characters (`:1581-1615`). M48's change is inside it (`:1608-1614`: the update call with the mode, and the consumed state), after 4b and 4c.

**PhysicsStep:** vehicles run in Jolt's step-listener jobs.

**PhysicsPostStep:**
1. The joint breaks (`:1700`).
2. The write-back (`:1702-1720`, which M43's lists drive).
3. **M44's wheel poses.**
4. The §9.4 dispatch (from `:1722`).

**Rules for every pass a later lander adds:**
- It iterates in canonical order through M43's `CollectCanonical` once M43 lands.
- Until then, on the milestone branch, it iterates `Scene::GetCanonicalOrder()`.
- It adds its visits to M43's `EntitiesVisited` counter.

### Tooling and documents

| Item | Today (`3aaf4b10`) | Phase 8, in train order |
|---|---|---|
| Lint rules (`Scripts/Lint.py`; `Tests/Data/Lint/Fixtures.json`, 24 fixtures) | as today | M43: `banned-transform-write`, with `Banned.TransformWriteFiles` (`PhysicsSystem.cpp`, `Physics2DSystem.cpp`; amended 2026-11-24, M43's W43.1 review: `TransformSystem.cpp` writes no transform, so it is not on the list) and the fixture `TransformDirectWrite`, making 25 fixtures. Every later transform writer goes through `Entity::Patch`, or through one of the two files with `Scene::MarkTransformWritten`. M44's wheel poses follow that rule. A new file on the list needs a ledger amendment. |
| `Scripts/ModuleRules.json` | `SnapshotHeaders`: 3 files. `Banned`: 7 lists. `ThirdParty`: 24 libraries. | M43: `SnapshotHeaders` +`RenderStaticSet.h`; `Banned.TransformWriteFiles`, the eighth list.<br>M46: `ThirdParty.meshoptimizer`, private to AssetPipeline and restricted to `AssetPipeline/Private/MeshSimplifier.cpp`. |
| Premake, `Dependencies.lua`, `CheckBuildConfig.py` | `PRECISE_VENDOR_PROJECTS` holds 9 (`Scripts/CheckBuildConfig.py:211-213`) | M46 alone: `Vendor/meshoptimizer/premake5.lua`, the `premake5.lua` include, `UseMeshOptimizer()` (after `UseDetour`) called by `Engine/premake5.lua`, `PRECISE_VENDOR_PROJECTS` +`"meshoptimizer"`, the fixture `Tests/Data/BuildConfig/FastMathMeshOptimizer` with its pattern in `Scripts/Lib/scripts.py`, and the notices (Shipped "yes"). The lead adds the `0001-approvals.md` row at the setup. |
| Architecture new sections | §9 ends with §9.10 Joints (`Docs/Architecture.md:1411`) | **M44: §9.11 "Vehicles". M47: §9.12 "Water and buoyancy".** No other draft claims a new section. M45's "Sky", M46's "Mesh levels" and "Wind", and M47's "Water" are paragraphs of §8.3. |
| Architecture shared lists | — | Each milestone edits its own rows, in train order: §5.3 (the rows in `BuiltinComponents` order), §5.7, §8.2 (the members, in the snapshot's order), §8.3 (the rows), §8.4 (the layouts above), §8.14, §13.5 (the heading "Method list (126)" becomes 128), §13.7 (the codes in table order, the stats fields), §15.5 (the scenes). M43 alone amends §5.1, §5.2 and §2.3; M45 §8.6; M46 §2.2, §3, §6.5, §7.4 and §8.10; M48 §9.6. §6.8 and §8.7 are amended by M45 (the irradiance volume's format 2 and the sky-relit probes) and then M46 (cooked mesh 3 and the shadow casters' level), each its own sentences, in train order. |
| Skills | `luau-gameplay/SKILL.md` is 46,171 bytes of its 49,152-byte `DocExamples` limit | luau-gameplay: M44 adds a `vehicles` page and M47 a `water` page, each with one index line in `SKILL.md`; M48 edits `characters-and-input.md` (its line 8 and the idioms).<br>game-building: `look.md` (M43, M45, M46, M47, in that order) and `prefabs-and-levels.md` (M43, M44).<br>game-debugging: `SKILL.md` (all six) and `validation-codes.md` (M43 to M47).<br>golden-images: `SKILL.md`'s scene list (M45, M46, M47).<br>add-component: M43 (never write a `TransformComponent` directly). |
| Generated references (`Docs/Reference/*`, `Engine.d.luau`, `Tools/MCP/catalog.json`) | — | Regenerated by each lander on its merged tree, never merged as files. |

### Contended files

The shared integration files (`premake5.lua`, `Dependencies.lua`, `ModuleRules.json`, `BuiltinComponents.h`, `RegisterBindings.cpp`, `RegisterMethods.cpp`, `Docs/Reference/*`) follow ADR 0028 decision 11's append rule in train order. In a row that names several milestones, each has its region. The later lander keeps the earlier one's hunks, and runs the suites that read the file on its merged tree.

| File | Owner in phase 8 | Regions, in train order (line numbers at `3aaf4b10`) |
|---|---|---|
| `Scene/TransformSystem.{h,cpp}`, `Scene/Scene.{h,cpp}`, `Session/PlaySession.{h,cpp}`, `Scene/Physics2DSystem.cpp`, `AudioSystem.cpp`, `UiLayout.cpp`, `AnimationSystem.cpp`, `ParticleSystem.cpp`, `SpriteAnimationSystem.cpp`, `BoneAttachments.cpp`, `ScriptEngineState.cpp`, `ScriptEngine.cpp`, `ScriptInstances.cpp`, `Scripting/Bindings/Scene.cpp`, `Renderer/EditorOverlay.cpp` (the wireframe, `:338`), `Testing/FeatureTestRunner.cpp` (`GetExtractedPosition`, `:521`), `Scene/Registration/CoreRegistration.cpp` | M43 alone | M43's own regions (ADR 0061 decision 8). M50 owns `Scene` in phase 9. |
| `Scene/RenderExtraction.{h,cpp}` | M43 | **M43:** the canonical loop (`:754-945`) becomes `CollectCanonical` over the drawn and lit components; `FindPrimaryCamera` (`:609-623`); and (amended 2026-11-24, M43's W43.2 CPU review) its extraction helpers after `AssignTerrainPickIds`, where M47's water helpers then follow M43's.<br>**M45:** `SkyExtraction`'s call after the loop, beside `snapshot.Fog` (`:947-949`).<br>**M46:** `MeshDrawItem::Distance` on each dynamic mesh item (the MeshRenderer branch, `:769`), and the Wind by a component view after the loop, after M45's call.<br>**M47:** `WaterComponent` appended to M43's drawn components after the terrains, so its PickIds follow the terrains'; M42's PlanarReflection branch (`:923-937`) for a Water.<br>Each adds a header paragraph. |
| `Renderer/RenderSnapshot.h` (frozen) | M43 | As "Snapshot" above. |
| `Renderer/SceneRenderer.cpp` | M43 (Prepare) | **M43:** `PrepareViewDraws` (`:899-1093`), the casters and the selection (`:1816-1862`), the dissolve check (`:1897-1909`, amended 2026-11-24: it also reads the static set's items); and (amended 2026-11-24, M43's W43.2 GPU review) `Utils::SelectMaterial` (`:376-389`, moved to `Detail::SelectSubmeshMaterial` and `Detail::IsFiniteMatrix`), `RecordMeshPass` (`:1154-1170`), `VisibleMeshes` (`:1452-1461`), M43's four `RenderStats` fill lines after `PlanarReflectionEntities` (`:1473-1478`; M45's and M47's fill lines follow M43's four), the calls of `PrepareStaticSet` and `EnsureInstanceIndexBuffer` (`:1808-1810`, `:1917-1919`) and the shadow stage's `ShadowRenderInputs` (`:2192-2196`; M46's `.Wind` follows M43's `InstanceIndices`), the pick table (`:1426`), the instance upload (`:1539-1565`), and t21 and t22 in the three sets (`:2217`, `:2234`, `:2389`).<br>**M45:** the cascade order (`:1691-1730`), the environment block (`:1864-1873`), the probes (`:1874-1877`), `RecordAmbientStage`'s end (`:2325`), the Forward sky block (`:2447-2460`), and the set creation (`:137-140`, `:608-632`); and (amended 2026-11-24, M45's W45.3 review) the generation-change block (`:1336-1340`: the sky's keys and the probe copies, after M29's shadow-cache clear) and its `RenderStats` fill lines after M42's `PlanarReflectionEntities` (`:1475`; M47's follow).<br>**M46:** inside `PrepareViewDraws` (the distance cull, the level, the record's words), the casters' list (`:1823-1842`), b8 in the three sets after M43's items, and the counters; and (amended 2026-11-24, M46's W46.2 review) the mesh passes' vertex bindings (slots 2 and 3), the per-render `WindConstants` write and the wind frames.<br>**M47:** `PrepareWater` beside `PreparePlanarReflections` (`:1912`), the pyramid gate (`:2306`), the Forward call after the sky, and the HdrPost call before `RecordTaa` (`:3199`). |
| `Renderer/SceneRendererReflections.cpp` | M43 | **M43:** t21 and t22 in the mirror set (`:370`); and (amended 2026-11-24) the static draws' guards at `:127-130` and `:190-192`, the first inside M47's candidate loop, which keeps the `draw.StaticInstances != 0` guards.<br>**M45:** the slot's fog (`:251`) and the mirror sky (`:440-449`).<br>**M46:** b8 in the mirror set, after M43's items; and (amended 2026-11-24, M46's W46.3 review) `.View = &slot.Camera` in the mirror cull (`:228`), so a mirror view chooses levels by its own camera.<br>**M47:** the candidate loop (`:113-146`) and the water's slot. |
| `Renderer/Private/SceneRendererState.h` | M43 | Appended in train order: M43's per-view `InstanceIndices` buffer and static state; M45's sky members beside `DrawsSkybox` (`:404`, `:428-429`) and `SkyViewResources`; M46's current and previous `WindConstants`, and (amended 2026-11-24) its draw, material and frame members for the levels and the wind stream, and `SceneRendererMirrorCull::View` (M46's W46.3 review); M47's per-view water state. |
| `Renderer/SceneRenderer.h` | M45 | `GetSceneDepthTexture` beside `:427`, and (amended 2026-11-24, M45's W45.3 review) `GetSkyRadianceTotals` after it. Amended 2026-11-24: M46 appends its three counters to `SceneRenderStats` (M46's W46.2 review). |
| `Renderer/ShadowPass.{h,cpp}` | M43 | **M43:** the layout (`:32-66`, t21 and t22); `PrepareCasters` (`:369-501`); the faces' cull and record (`:677-830`); and (amended 2026-11-24, M43's W43.2 GPU review) `ShadowPass.cpp:172`, `:196-208`, `:503-586`, `:605-676` and `ShadowPass.h:88`, `:139`, `:203`: the static casters, `ShadowRenderInputs`' four members (M46's `Wind` follows `InstanceIndices`), and the view sets moved into `ShadowPass::State::GetViewSets` (M46's b8 item follows t21 and t22 there).<br>**M46:** the layout (b8 and binding 3); the level and the signature in `PrepareCasters`, which gains the view's camera; at W46.4, the static casters' level and keys, and the wind phases in a face's M29 signature. |
| `Renderer/SelectionPass.{h,cpp}`, `Passes/Selection.slang` | M43 | **M43:** a selected static item's record copied into `Instances` (`Selection.slang` unchanged).<br>**M46:** the layout (b8, binding 3), the displacement and the level. |
| `Renderer/Private/ForwardPipelines.{h,cpp}` | M43 | **M43:** the registers t21 and t22, in the prepass (`:43-54`), overdraw (`:56-64`) and forward (`:66-102`) layouts.<br>**M46:** `WindConstantsRegister` 8 in each layout after M43's items, and the wind stream's slot 3 beside `:133` and `:136`. |
| `Renderer/GpuResourceCache.{h,cpp}` | M43 | **M43:** the static record buffer.<br>**M45:** the volume's relight block (`:132-139`).<br>**M46:** `GpuMesh`'s levels and wind stream, the shared default wind stream (beside `:46-49`), and `GpuMaterial`'s wind block. |
| `Renderer/RenderPrepare.{h,cpp}` (keys frozen by M8 and M23) | M46 alone | `Lod` in `OpaqueSortKey` and `MeshInstanceKey`; `SelectMeshAlphaMode`. |
| M43's static grouping key (`Renderer/`, in M43's W43.2 record) | M43 | **M43:** (pipeline, material, mesh, submesh), as a struct.<br>**M46 (W46.4):** appends `Lod`, making (pipeline, material, mesh, submesh, Lod), and the same for the static casters' per-face keys. |
| `Renderer/TemporalHistory.{h,cpp}` | M47 alone | The water's `PreviousWorld` and `PreviousPhases`, by entity. |
| `Renderer/ProbeCapture.{h,cpp}` (frozen header) | M45 | **M43:** captures keep the static set (`MakeCaptureSnapshot`, `:282-319`).<br>**M45:** `MakeRelightCaptureSnapshot` after it, and the visibility read-back.<br>**M47:** clears `Waters` in `MakeCaptureSnapshot`, after the planar clear (`:317`). |
| `Renderer/RenderPassDeclaration.h` (frozen) | M45 | **M45:** `SkyLighting` (after `:189`), `Sky` (after `:204`), and the comment.<br>**M47:** `Water` after `Sky`, `Underwater` before `Taa` (`:239`), and the comment. |
| `Renderer/RenderStage.h`, `Renderer/Fog.{h,cpp}`, `Renderer/Private/LightingInputs.{h,cpp}`, `Renderer/Private/ProbeShading.{h,cpp}`, `SkyboxPass` (its comment) | M45 alone | — |
| `Resources/Shaders/Passes/Scene.slang` | M43 | **M43:** the declarations (`:100-121`), `GetInstanceIndex` (`:410-419`), and the record reads (`:302`, `:361`, `:503`, `:642`) through `Common/Instances.slang`.<br>**M46:** `TransformVertex`, `GetPreviousClip` and `VSOverdraw` (`:423-491`), `GetCoverage` (`:497`), the b8 declaration and the binding-3 input. M46 never edits `GetInstanceIndex` here (it is M43's, in `Common/Instances.slang`, below). Amended 2026-11-24 (M46's W46.2 review): M46 also adds the Blend fade in `EvaluateSurface` and moves `GetCoverage`'s record read; at W46.4 both read the instance record through M43's load function, so a static Blend item in a fade band reads its fade from `InstanceIndex::Reserved`. |
| `Passes/Shadow.slang` | M43 | **M43:** `:26`, `:62` and `:93` through `Common/Instances.slang`.<br>**M46:** the displacement in `VSMain` (`:59-79`), after M43's record load at `:62`. |
| `Passes/Terrain.slang` | append | M43's t21 and t22, then M46's b8, each declared unread. |
| `Passes/Ssr.slang` | M47 alone | The composite's water flag in word 1's y byte. |
| `Shared/DrawConstants.h`, `Shared/InstanceRecord.h` | M43, then M46 | As "Shared shader structs" above. |
| `Resources/Shaders/Shaders.json` | append, sorted | M45 `Sky`, M47 `Water`. |
| `Scene/RenderAnnotations.cpp` | **M45** | **M43:** `EvaluateRenderSceneValidation`'s mesh loop (`:175-193`) also visits the static set's items, so `RENDER_NO_LIGHTING` sees static meshes.<br>**M44:** one call, `AppendVehicleDebugDraw`, after the joints' (`:135`), in the Colliders block (`:129-136`).<br>**M45:** the illumination block (`:160-173`): a Sky of positive `Intensity` illuminates.<br>**M47:** the Rectangle-volume outline, a hunk of its own in `AppendRenderAnnotations` that lands after M45's region in train order. It is in M47's scope; the W47.3 record names its place (in the bounds block `:99-105`, or after the navigation block `:137-140`). Amended 2026-11-24 (M47's W47.3 review): its place is the end of the per-entity loop, after the icons block (`:106-127`), gated by `EditorOverlays`; its include follows M44's `VehicleDebugDraw.h`. |
| `Scene/PhysicsSystem.cpp` | **M44** | **M43 (lands first):** `HasHierarchyChanged` and `RecordHierarchy`, on the structure revision (`:567-588`); `FindShapeChanges` (`:949-997`); PreStep's owner loop (`:1497`); PostStep's write-back loop (`:1702-1720`, the characters' part `:1715-1719` included); `AppendStateHash`'s order (`:2529-2571`); and `MarkTransformWritten` in `:269-294` and `:2365`; and (amended 2026-11-24, M43's W43.1 review) the owner lists' and world-change list's lines in `AssignPlan`, `RemoveBody` (`OwnerListsStale`), `CreateCharacter`, `RemoveCharacter`, `Create`, PreStep's head and the destructor (`CloseWorldChangeList`), which M44 keeps where it changes `RemoveBody` and the destructor.<br>**M44:** `MakeBodySettings` and `SameBodySettings` (`:297-341`); the signals (`:505-545`); `RemoveBody` (`:1166`), `Rebuild`'s end (`:1382`) and the destructor (`:1414-1419`); `SynchronizeVehicles` after `:1493`; item 4b after `:1579`; `SynchronizeBodies` (`:1637`, `:1646`); the wheel poses between `:1720` and `:1722`; `FlushDestroyed` (`:2145`); `GetBodyInfo` (`:2433-2507`); the vehicle part after `:2569`, and the early return (`:2533`). M44 merges over M43's regions, and its vehicle composition keys on M43's structure revision.<br>**M47:** item 4c's call after M44's 4b, the logic in `Scene/PhysicsSystemBuoyancy.cpp`; `GetBodyInfo`'s buoyancy.<br>**M48:** inside item 5, `:1608-1614`, and after its loop the sweep that drops the pending moves of characters that no longer exist (amended 2026-11-24 for M48's fix of its W48.1 review: a tick's move survives a field write that creates the character again). |
| `Scene/PhysicsSystem.h` (frozen) | M44 | The item list (M44's 4b, M47's 4c, and M48's free move in item 5 at `:72`); `PhysicsBodyReport`, with M44's `CenterOfMass` and then M47's `Buoyancy` after `:425`; M44's vehicles section after the joints' (`:582-588`), and M47's buoyancy section after it; M48's `PhysicsCharacterState::LastMove` (`:368-382`) and `MoveCharacter`'s mode (`:513-518`); the frozen paragraph (`:162-166`). |
| `Scene/Private/PhysicsSystemState.h` | M44 | M43's owner lists; M44's vehicles section after the joints' (`:409-446`); M47's per-body planes after M44's; M48's `PhysicsCharacterMove` and `State::PendingMoves`, beside `Characters` (amended 2026-11-24: they replace the entry's `DesiredVelocity` and the planned `DesiredMode`, so a move survives the character's re-creation in the same tick; `Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md`, "The W48.1 review's fixes"). |
| `Scene/PhysicsSystemVehicles.cpp`, `Scene/PhysicsVehicles.{h,cpp}`, `Scene/PhysicsMassValidation.{h,cpp}`, `Scene/VehicleDebugDraw.{h,cpp}`, `Physics/PhysicsVehicle.h`, `Physics/PhysicsWorldVehicles.cpp`, `Scripting/Bindings/Vehicles.cpp` | M44, new files | — |
| `Physics/PhysicsWorld.{h,cpp}` (M11's frozen header) | M44 | **M44:** `BodyDescription::MassOverride` (after `:132`); the vehicles section after the joints' (`:316-348`); `GetCenterOfMassPosition`; the destructor (`.cpp:321-322`); `CreateBody`; `DestroyBody`; `SetShape`.<br>**M47:** `ApplyBuoyancy` after M44's section, its work in `Physics/PhysicsWorldBuoyancy.cpp`. |
| `Physics/Private/PhysicsWorldState.h` | M44 | M44's vehicles section (after `:84-92` and `:106-112`), then M47's. |
| `Physics/Private/PhysicsContactListener.{h,cpp}`, `Physics/PhysicsWorldQueries.cpp` (`GetSubShapeBounds`, `:457-492`), `Physics/Private/PhysicsMassProperties.{h,cpp}`, `Physics/PhysicsShape.{h,cpp}`, `Physics/PhysicsTypes.h`, `Scene/PhysicsValidation.cpp` (`:104-112`), `Scene/ColliderDebugDraw.cpp` (`:153`) | M44 alone | M54 extends `ResolveGroundFriction` in phase 10. |
| `Physics/CharacterController.{h,cpp}` (M11's frozen header), `Physics/Private/CharacterContactRecorder.{h,cpp}`, `Scene/PhysicsSystemCharacters.cpp` | M48 alone | M55 owns `PhysicsSystemCharacters.cpp` in phase 10. |
| `Automation/Methods/PhysicsMethods.{h,cpp}` (frozen wire format), `PhysicsMethodsTests.cpp`, `Tests/Automation/test_physics.py` | M44 | **M44:** `physics.vehicleInfo` and its types; `centerOfMass`.<br>**M47:** `buoyancy`.<br>**M48:** `lastMove`.<br>All go before `tick`. |
| `Scene/Registration/PhysicsRegistration.cpp` | M44 | **M44:** `MassProperties` after `ColliderSurface`.<br>**M48:** the description of `CharacterController.Mass` (`:133-136`). |
| `Scene/Registration/RenderingRegistration.cpp` | M45 alone | `Sky` after `Environment`; the description of `ClearMode::Skybox`. M46 adds nothing to Rendering. |
| `Scene/Components/BuiltinComponents.h`, `BuiltinComponents.cpp`, `BuiltinComponentsTests.cpp` | append | As "Registries" above. |
| `Scripting/Bindings/Components.cpp` | M48 alone | `Utils::CharacterMove` (`:242-253`), and the `CharacterController` type (`:532-550`). |
| `Scripting/RegisterBindings.cpp`, `Scripting/Private/BindingRegistration.h` | append | M44, then M46, then M47. |
| `Scripting/ScriptPerformanceStats.h`, `Session/SessionStatistics.cpp`, `Scripting/Bindings/Application.cpp`, `Renderer/RenderStats.{h,cpp}`, `Automation/Methods/StatsMethods.{h,cpp}`, `Editor/Panels/StatsPanel.cpp`, `StatsMethodsTests.cpp`, `StatsPanelTests.cpp` | append | M43, then M45, then M46, then M47. |
| `Automation/Methods/RegisterSharedMethods.cpp`, `Automation/Methods/WaterMethods.{h,cpp}` | M47 alone | — |
| `Tests/Source/EditorCore/Automation/SceneTargetTests.cpp` | append | M44's row, then M47's. |
| `EditorCore/Project/ProjectValidator.cpp`, `ProjectValidatorTests.cpp` (`:1386-1388`, `:1450-1454`), `MakeValidationFixtures.py`, `Tests/Data/Validation/`, the `validation-codes` page | append | As "Registries" and "Validation fixtures" above. |
| `ProjectValidator.cpp:238`, `SCENE_DUPLICATE_UNIQUE_COMPONENT`'s description (the scene singletons it names, today Environment and PostProcess) | append | M45 adds `Sky`, then M46 `Wind`, in train order (M47's second Ocean is `WATER_INVALID`'s, not this code's). |
| `Scene/StaticScenery.cpp` (new, M43's: the components that keep an entity out of the static set) | M43 | M44 appends `VehicleWheel` to its list at its merge. |
| `Asset/AssetDiagnostic.{h,cpp}` | M46 alone | `AssetLodInvalidCode`, and `GetAssetDiagnosticCodes()`, which grows from 13 to 14. |
| `Asset/BuiltinAssets.h`, `Asset/BuiltinTextures.{h,cpp}`, `Resources/EngineAssets.json` | M47 alone | — |
| `Asset/IrradianceVolumeData.{h,cpp}`, `EditorCore/Lighting/LightingBake.{h,cpp}`, `EditorCore/Automation/LightingMethods.{h,cpp}`, `Scene/ProbeValidation.{h,cpp}` | M45 alone | — |
| `Asset/MeshData.{h,cpp}`, `Asset/MaterialData.{h,cpp}`, `AssetPipeline/Importers/GltfImporter.{h,cpp}`, `Tests/Data/Generate/MakeGltfFixtures.py`, `Tests/Data/Formats/Material/`, the premake and build files | M46 alone | — |
| `Tests/Data/Scenes/AllComponents.scene` | M47 alone | — |
| `Tests/Source/Engine/Renderer/GpuResourceCacheTests.cpp` | append | Amended 2026-11-24 (M43's W43.2 GPU review): M43's "GpuResourceCache: static cells keep their record ranges ..." case at the end, then M46's cases after it. |
| `ScriptBindingFuzzTests.cpp`, `ScriptProxyTests.cpp` | append | M47's water calls (`:297`), then M48's `MoveFree` (`:91`, `ScriptProxyTests.cpp:323`). Amended 2026-11-24 (M44's W44.3 review): `ScriptProxyTests.cpp`'s pending-entity read list takes each milestone's new reads, appended in train order: M44's 12 vehicle reads, M46's `Wind:Sample`, M47's four `Water` methods. |
| `RenderPassDeclarationTests.cpp`, `SceneRendererTests.cpp` | append | M45's counts, then M47's: 48 rows and 91 pipelines on the merged tree. |
| `Tests/Source/Engine/Graphics/ShadersTests.cpp` | append | M43, then M45, then M46, then M47. |
| `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `Tests/Automation/test_perf.py` | append | M43, then M45, then M46, then M47. |
| `Scripts/Lint.py`, `Tests/Data/Lint/` | M43 alone | — |
| `Scripts/ModuleRules.json` | M43, then M46 | Distinct keys. |
| `Engine/Source/Engine/Core/BuildId.h` | M48 | 0.9.0. |
| FeatureTest `Scaffold/Scaffolds.json` and `Suites.jsonl` | append in train order | `Replays.jsonl` is never touched. |
| Architecture, the Roadmap, `Docs/Backlog.md`, the skills | merged by hand | As "Tooling and documents" above. The Backlog: §2 and §6 for every milestone; §8's render-thread row (M43); the row at line 96 narrowed (M47); the line-260 amendment (M45); §6's M34 row (M48). |
| `Renderer/SceneRendererRecovery.cpp` | append | Amended 2026-11-24: **M43:** one kept member in `ReleaseGpuObjects` (`StaticMorphLogged`, after M42's `PlanarReflectionLimitLogged`), so its once-per-renderer warning survives a device loss.<br>**M46:** the `WindConstants` view buffer's creation and assignment beside M42's planar constants in the recreation. |
| `Renderer/AsyncPicker.{h,cpp}`, `Renderer/SceneRendererQueries.cpp` | M43 alone | Amended 2026-11-24 (M43's W43.2 GPU half): static pick ids. `AsyncPicker`'s request takes the image's static pick ranges (a first record and a `Ref<const RenderStaticCell>` per cell) besides its dense table, and its poll resolves an id at or above `StaticPickIdBase` against them; `SceneRendererQueries.cpp` passes the ranges the render captured. M43's new files `Renderer/SceneRendererStatic.cpp` and `Renderer/RenderStaticDraws.{h,cpp}` (the static grouping key) are its own. |
| `Asset/AssetManager.{h,cpp}` | M43 alone | Amended 2026-11-24 (M43's W43.1 review fixes): `AssetManager::GetVersionRevision()`, which moves whenever an asset's version changes, so an unchanged scene with mesh and terrain colliders compares asset versions only after it moves and visits no entity in a tick. |
| `Scene/SceneSerializer.cpp`, `Scene/ComponentHostOps.h` | M43 alone | Amended 2026-11-24 (M43's W43.1 review): `AddOrOverwriteComponent` adds a component the entity lacks with its loaded value through the new host op `ComponentHostOps::AddCopy`, so value-derived state (`Static`'s tags) follows the loaded value on load, copy, undo and prefab sync; `ComponentHostOps::CollectCanonical` serves `Scene.FindAllWithComponent`. |
| `PhysicsComposition.h`, `PhysicsDiagnostics.h`, `PhysicsValidation.h`, `Physics2DWorld.h`, the pak format, `Exporter.cpp`, `Migrations`, `Scripting/Bindings/Physics.cpp`, `RegisterMethods.cpp` | none | No phase 8 milestone changes them. One that finds it must takes a ledger amendment on main. |

### The merge train, the landing and the gate

1. **The landing branch.** `landing/phase8` is cut from main, and M43 merges into it first.
2. **M44 and M45** follow, in that order. Each keeps the earlier hunks and appends after them.
3. **M46** merges `landing/phase8`, which by then holds M43, M44 and M45, into `milestone/m46`. W46.4 adapts on that tree, with its own review and filtered runs. The lead then merges `milestone/m46`.
4. **M47, then M48.** M47 adds, at its merge, the floating-body case with M44's offset centre of mass ("PhysicsWorld: a body with an offset centre of mass floats at its analytic draft", or its record's name). M47's `Water.slang` declares M43's and M46's forward-set items.
5. **M48's merge** sets `EngineVersionString` to 0.9.0 and regenerates FeatureTest with `Scaffold.py`, which re-records every replay.
6. **On the merged tree:**
   - the lead renders the six editor-UI goldens. The four new Stats panel rows may reach `EditorDesignSupporting1600x900`, as M28's two rows did in phase 5. A changed image is regenerated and reviewed with the golden-images skill, never merged as a file.
   - The demos' recorded upgrades (M46's materials) run again, followed by the provenance audit.
7. **Each lander:**
   - regenerates the references and FeatureTest on its merged tree;
   - runs the targeted suites its merge touched, with M44, M47 and M48 running the physics unit cases and the determinism suite.
8. **The gate.** The merge review comes first, then one `CI.py --require-clang-cl` on the merged tree (ADR 0060 decision 7). Main fast-forwards only after the gate is green. Main is then pushed, and the work pauses for the owner's go-ahead.
9. **Hardening** waits for the program's last phase. Phase 8 adds no fuzz target. It adds 12 FeatureTest scenes as soak subjects, and unit cases to the sharded ASan run (the setup's item 1).
10. **Machine limits:**
    - six milestones, one builder each, plus M47's two W47.2 stream sessions;
    - the machine-wide locks: one uncapped build or two capped ones, one GPU run and one gate at a time;
    - the game sessions in `D:\Engine` share the GPU lock while their rendering editors run.

    FeatureTest work uses `Scaffold.py`'s own editors, and the demos' upgrades use `Editor --upgrade`. No milestone touches `Projects/WorldTree` or `Projects/Skerries`.

## The owner's answers

The lead's draft put eight questions, each with a recommendation. The owner answered on 2026-11-24: questions 2 and 4 directly, phase 12 confirmed with the hardening after it, the briefs re-read first (S19 and S20 joined the plan, S05, S14, S16 and S18 gained sections), then "go with your recommendations" for the rest.

1. **The phase plan** (decision 2), including its departures from the README's order. **Accepted.** Phase 12 is confirmed ("I do want phase 12").
2. **The three new libraries** (decision 5): meshoptimizer, libunibreak and verblib. **Approved.**
3. **The hash moves** (decision 6):
   - RollingBall's three level replays re-recorded for Terrain 2;
   - the games' scenes re-hashed by `RideGround`, `Additive` and Terrain 2, all in phase 10;
   - FeatureTest's `Navigation.replay` re-recorded for tiles.

   **Accepted.**
4. **The hardening** (decision 7). **Once, after phase 12** ("the gate should run after phase 12 is done").
5. **Keep the render thread and GPU-driven rendering cut** (ADR 0028 decision 2), although S16 is the first measured CPU-bound frame. **Kept.** The cost is per-entity bookkeeping, which M43 removes, and CPU cell culling with GPU-resident instances is not GPU-driven rendering.
6. **The scope choices:**
   - sky-relit probes with no sun bounce;
   - a 2D cloud layer in M45;
   - migrated terrains cast no shadows until the game opts in;
   - World Tree's deferrals reopened: volumetric light (M64) and lit particles (M61);
   - wheeled vehicles only;
   - XInput rumble only;
   - no navmesh carving;
   - no impostors;
   - no run-time foliage edits.

   **Accepted, each.**
7. **S06's depth:** build the sub-scenes (M50) in phase 9 and streaming (M65) in phase 12 (the owner confirmed phase 12 on 2026-11-24), its design taking the slice's measured memory and activation times. On a slow disk, a fixed activation delay that the game chooses, with a short stall if the island is not ready, rather than a replay format that records the ready tick. **Accepted.**
8. **The smaller design questions** in the six research notes (`bin/Reviews/P8/research/*.md`, "Open questions"): take the recommendations as written. **Accepted.** Phase 8's milestone ADRs record each one they decide.

## Risks

- **M43 changes the transform rule.**
  - **A missed write path:** a transform write the change tracking misses gives stale matrices in every configuration alike, so the determinism suite cannot catch it. The Debug full-recompute check and the Lint rule cover it.
  - **A forgotten view:** a view that forgets the static set (a mirror, a probe capture, picking or selection) draws wrong. All 56 goldens must stay byte-identical.
- **Phase 8 is the program's heaviest.** It holds about 51 sessions, four renderer milestones, and two physics milestones that share `PhysicsSystem.cpp`. The ledger names each region's owner, as phase 5's did with four renderer milestones.
- **The GPU lock.** Four renderer builders in parallel queue on the one GPU, so each wave's GPU runs stay filtered.
- **GPU cost in the storm frame.** The volumetric fog, the rain, the water and S16's game view of 2.4 to 5.5 ms together must fit the frame. Perf budgets are warning only, so the game measures its Release export.
- **The new fuzzed readers.** `.foliage`, navmesh 2, heightfield 2, irradiance volume 2, cooked mesh 3 and `Input.json` each add fuzz time. The fuzz step re-sizes itself from its measured costs (ADR 0028 decision 16).
- **Vehicles in Jolt's worker jobs.** The 0, 1 and 8 thread-count test must prove they are deterministic. A vehicle that outlives its body leaves Jolt a dangling pointer, and the vehicle's lifetime rules prevent it.
- **The device-thread hand-off in M56.** A torn filter setting can become unstable, so every new audio node uses M40's one-setting-per-pull hand-off.

## The phase 8 gate

Phase 8 (M43 to M48) landed in one batch on `landing/phase8` and passed its gate on 2026-11-25.

- **The landing:** the merges in train order (`6d521f22` M43, `80023a7b` M44 with its adaptations `556199e4`, `7752c004` M45, `a94cdac2` M46 after its W46.4 on the landing, `c22f4bce` M47 with its adaptations `d3db8680`, `f77e30c6` M48), then the last lander's duties `07360396` (0.9.0, FeatureTest regenerated with every replay at 0.9.0 and its hashes kept, the demos' recorded upgrades and audits, the references, the six editor-UI goldens unchanged).
- **The reviews:** the merge review (`bin/Reviews/P8/LAND8-review.md`: 1 minor, 9 nits) and the re-check of each milestone's last fix commits (`P8-lastfixes-review.md`: 1 minor, 6 nits); all 17 fixed in `5da92759`, after main's ledger amendment was merged (`bc41a192`). Two of the lead's decisions changed after the fixer's evidence: the Ocean's mirror band needs no wave allowance (the water samples its mirror at the base plane), and a ridden raft is woken and floated before the characters' item (the late-half fix left a limit cycle).
- **The gate:** `CI.py --require-clang-cl` on `5da92759`: setup, generate, lint, the three builds, the bake and both unit suites passed (unit Debug 2,655 s, Release 398 s); the gpu stage timed out without a hang (the Debug suite grew from 631 to 707 cases and the renderer's per-case pipeline creation from about 2.1 s to 4.5 s, past Test.py's 1,800 s per cap). `fcdfddd2` gave the Debug gpu run its own bound (3,600 s per cap; the CI stage 7,500 s), amending ADR 0039 decision 5, with a Backlog §3 row for a pipeline cache shared across a test process's devices. The rerun of the failed and unrun stages (ADR 0023) on `fcdfddd2` passed every one: lint; gpu Debug 707 cases at Vulkan 1.4 (2,717 s) and 1.3 (2,482 s) and Release; golden 64 of 64 on `nvidia-62x`; feature Debug and Release; automation 999 tests, method coverage 128/128; export Release and Dist (124 suites, 32 replays) and the merged coverage; determinism 32 replays agreeing in four runs; the games suite (Rolling Ball, Tetris, Breakout, NativeTest); portability with the clang-cl Release and Dist builds. Logs: `bin/Reviews/P8/scratch/GATE/`.
- **Measured:** `staticScenery/20000Entities/cpuMs` 0.854 ms on the merged tree (budget 2.0; the dynamic twin 25.8 ms); `sky/*` and `water/*` within their budgets; `lod/Forest/gpuMs` 0.902 ms.
- **Main** fast-forwarded to the landing with this record and was pushed; the briefs' outcomes were relayed to the Skerries session through the product owner. The phase's follow-ups are listed in `bin/Reviews/P8/landing-notes.md`, those that defer work also in `Docs/Backlog.md`.

## Phase 9 reservation ledger

Phase 9's ledger (decision 8; ADR 0028 decision 17's form, as the phase 8 ledger above), read at main `998121a2` (engine 0.9.0, phase 8's merged totals), every value cited `path:line`. It was compiled from the five milestone drafts and a cross-check of them against each other and the code (22 findings, each applied to the milestone ADRs 0068 to 0072 before this commit; the lead decided finding 1: M51, the later lander after M50, makes the world scene's navigation bake place every anchor's island through M50's `PlaceSubScene`), then each value re-read at `998121a2`.
- **Train order: M53, M50, M51, M49, M52.** In every shared list a later lander appends after the earlier ones and never reorders them. The batch lands only once all five are done, so the order costs no waiting; it is fixed by the adaptations each later lander owes:
  1. **M53 first.** It is "any" (ADR 0060 decision 2), the smallest (~6 sessions) and independent. It vendors libunibreak and edits the build files (`premake5.lua`, `Dependencies.lua`, `CheckBuildConfig.py`, `ModuleRules.json`) before M51's Detour define lands beside its hunks; its FontImporter 6 metas and `UiCjk`'s re-baseline are on the tree before M49's and M52's goldens render; its `ui.tree` `lines` is its own default, directly after `presentationText`.
  2. **M50 second.** It owns `Scene`, `PlaySession` and `PlaySessionPhase` for the phase (decision 2), and three later landers build on it: M51 (the world bake's islands, through `PlaceSubScene`), M49 (foliage in the world context) and M52 (`Scene::RefreshStaticSet`'s layer list, the game view's request, `EditorHostViewports::Extract`, the context scenes' masks). The owner lands first, as decision 8 has it.
  3. **M51 third.** After M50, so the later of the two adds the world bake's sub-scene islands in M51's own `NavigationBakeInput.cpp` (cross-check finding 1; W51.4, about 0.5 session at its merge); before M49, so M49's foliage colliders append on the tiled bake.
  4. **M49 fourth.** Decision 8 names M49 for `ShadowPass` in phase 9; it owns Prepare, the static path and the snapshot for the phase and lands before M52.
  5. **M52 last.** The longest milestone (~9.5 to 10.5 sessions with its merge's adaptations, the phase's length); the `LayerMask` rule falls to it (decision 2: the later of M49 and M52 adds the member to the other's item); its filter reaches every earlier lander's draws (M49's foliage cells, M50's context items); its `RenderLayers` section needs the demos' one recorded upgrade on the merged tree. As the last lander it sets `EngineVersionString` to 0.10.0 and regenerates FeatureTest.
- **A swap** needs an amendment here; the rules that depend on the order are written for both orders (the `LayerMask` rule, ADR 0060 decision 2; the world bake's islands, by the later of M50 and M51).
- **The rule:** where a milestone's ADR and this ledger differ, the ledger is the rule, and a deviation needs an amendment here on main.
- **Phase 9's setup** (`Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md`) lands before the fork. It takes no allocation below: no component, code, section, method, stats field, pass, format version or IdSeed, and the version stays 0.9.0 (its decision 4). It does move lines in files phase 9 edits: `Scene/PrefabInstantiator.cpp` (item 2, M50's remapper), the fog, sky extraction and screenshot paths (items 4 and 5, M52's hosts and captures), `Water.slang`, `Common/Wind.slang`, `Scene.slang` and `Terrain.slang` (items 3, 6 and 7), and the automation's asset references by path (item 8, `AssetMethods`, M49's and M53's). The regions below are the rule; each builder re-reads their line numbers on the fork base.

### Format versions

| Format or version | Today (`998121a2`) | Owner | Reserved, and after phase 9 |
|---|---|---|---|
| Cooked mesh `MeshData::FormatVersion` | 3 (`Engine/Source/Engine/Asset/MeshData.h:188`) | M49 | **4:** an f32 `CullDistance` after `LodCount`. No reader keeps 3 (M23's rule: every cooked mesh rebuilds); `GpuMesh` gains it. The `MeshData` fuzz seeds gain version 4 payloads. |
| `GltfImporter::Version` | 4 (`AssetPipeline/Importers/GltfImporter.h:235`) | M49 | **5:** `CullDistance` (m, default 0, [0, 100000]) after M46's `Wind`. A `.meta` without it reads 0, but a `.meta`'s canonical form holds every setting and the importer version (`Asset/AssetMetadata.h:22-26`, `:76-79`), so FeatureTest's 16 glTF `.meta`s are rewritten by `Scaffold.py` (M46's precedent, ADR 0064's W46.1 record) and its replays' start fingerprints name the new cooked hashes. No demo holds a glTF; no hash moves. |
| `.foliage` (`FoliageData::FormatVersion`), `FoliageImporter::Version`, `AssetType` | `AssetType` ends `NavMesh` = 19 (`Asset/AssetType.h:53`, `:82`, `:111`) | M49 | Source `"EFOL"` version 1, cooked unchanged after its header; importer 1; **`AssetType::Foliage` = 20**; its row in `Asset/SourceFormats.cpp` (between Environment's and Font's). Fuzz target `FoliageData`. |
| Navmesh `NavMeshData::FormatVersion`, `NavMeshImporter::Version`, `NavigationBakeInputVersion` | 1 (`Asset/NavMeshData.h:129`), 1 (`AssetPipeline/Importers/NavMeshImporter.h:24`), 1 (`Scene/NavigationBakeInput.h:54`) | M51 | **Navmesh 2** (tiles on one world grid, portals, links; version 1 read as one ungridded tile that answers as 0.9.0 does), importer **1** (the cache rebuilds an artifact of another payload version, `Asset/CookedFormat.h:24-28`), bake input **1**: M51's links are a block written only when a scene has links; M49's foliage triangles and the gathered islands' geometry (cross-check finding 1) enter the geometry only of scenes that hold them. FeatureTest's `Navigation.navmesh` is rebaked as 2. |
| `FontImporter::Version`, `FontData::FormatVersion` | 5 (`AssetPipeline/Importers/FontImporter.h:103`), 2 (`Asset/FontData.h:66`) | M53 | **FontImporter 6** (`StringTables`, `Locales`, `Characters` after `Fallbacks`), FontData **2**. Unchanged settings bake version 5's payload byte for byte; every font `.meta` becomes non-canonical: FeatureTest's 9 are rewritten by `Scaffold.py`, and no demo holds a font. |
| `ProjectSerializer::CurrentVersion` | 1 (`Project/ProjectSerializer.h:45`) | M52 | **1.** The `RenderLayers` section reads its default when missing, but changes every `.eproj`'s canonical form (the landing's recorded upgrades, "The merge train" step 4). |
| Entity document, replay, graph, project file, pak, `GameManifestBuildVersion`, `NativeApiVersion`, protocol; Material, heightfield, irradiance volume | as phase 8 left them | none | Unchanged. |
| Existing components | today's versions | none | Unchanged. `NavModifierKind` gains `HeightBands` (value 2, appended; M51), so `NavModifier` stays version 1 and no scene's form moves. `Camera.Primary` (M52), `UiText.Wrap` (M53) and `RenderDistance` (M49) change descriptions only. |
| New components | — | M50, M51, M49, M52 | Each at version 1: `SubScene` (M50); `NavLink` (M51); `Foliage` (M49); `CameraTarget`, `CameraLayers`, `RenderLayer`, `UiRawImage` (M52). |
| `EngineVersionString` | 0.9.0 (`Engine/Source/Engine/Core/BuildId.h:39`) | **M52, the last lander** | **0.10.0** at M52's merge into `landing/phase9`, with FeatureTest regenerated by `Scaffold.py` on the merged tree: every replay re-recorded at 0.10.0 with its hash kept, `Navigation.replay` at M51's new hash. No other lander bumps it (ADR 0067 decision 4). The demos' committed replays keep the versions they were recorded with. |

### Allocations

#### Registries

| Allocation | Today (`998121a2`) | Phase 9, in train order | After phase 9 |
|---|---|---|---|
| ADR numbers | 0067, phase 9's setup, the last record | Milestone order, not train order: M49 0068, M50 0069, M51 0070, M52 0071, M53 0072, each amended per wave | A record outside the milestones takes 0073 on. |
| Component categories (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:838-840`; registration functions `Scene/Components/BuiltinComponents.h:156-188`) | 20, `RegisterWaterComponents` last | none | 20; `RegisterBuiltinComponents` unchanged |
| Components (`BuiltinComponents::Size`, `BuiltinComponentsTests.cpp:50`) | 73. Core ends with `Static` (`BuiltinComponents.h:90`); Rendering holds `Camera` second (`:93`); Ui holds `UiImage` third (`:112`); Terrain ends with `TerrainCollider` (`:126`); Navigation ends with `NavModifier` (`:137`) | All mid-list:<br>M50: `SubScene` after `Static` (Core; `Registration/CoreRegistration.cpp`, after `:655`).<br>M51: `NavLink` after `NavModifier` (Navigation; `Registration/NavigationRegistration.cpp`, after `:108`).<br>M49: `Foliage` after `TerrainCollider` (Terrain; `Registration/TerrainRegistration.cpp`, after `:69`).<br>M52: `CameraTarget`, `CameraLayers`, `RenderLayer` after `Camera` (Rendering; `Registration/RenderingRegistration.cpp`, after `:207-223`), and `UiRawImage` after `UiImage` (Ui; `Registration/UiRegistration.cpp`, after `:221-235`, `UiImage` naming the exclusion back). | **80.** The `static_assert` and the expected name list take each in train order. |
| Registry enums and structs | — | M50: `SubSceneMode` {Manual, Distance}, `SubSceneState` {Unloaded, Preparing, Loaded, Unloading, Failed}.<br>M51: `NavModifierKind::HeightBands`, appended (`Scene/Components/NavModifierComponent.h:12-16`; `NavigationRegistration.cpp:71-73`).<br>M49: struct `FoliageLayer`; enums `FoliageCollider` {None, Capsule, Box, Mesh} and `FoliageTool` {Fill, Paint, Place, Erase, Snap, Clear}.<br>M52: `CameraTargetPath` {Simple, Full}. | Gate 1b: every value of `SubSceneMode`, `NavModifierKind` (`HeightBands`), `FoliageCollider` and `CameraTargetPath`. `SubSceneState` is engine-written; `FoliageTool` is a method parameter. |
| Runtime-only components | as §5.3 lists (`Scene/Components/RuntimeComponents.h:46`, `HierarchyStaticTag`) | M50: `SubSceneMemberTag {UUID Anchor; bool Root}` beside it, on every entity a placement creates (amended 2026-11-30, M50's W50.1 review: an unload frees every derived id, wherever a script moved the entity) | Neither serialized nor hashed. |
| Validation codes (`EditorCore/Project/ProjectValidator.cpp:121-254` `ValidatorCodes`, the last `PhysicsBuoyancyInvalidCode` `:253`; `:259-585` `ValidatorCodeInfos`; `:602` static_assert) | 85, the last `PHYSICS_BUOYANCY_INVALID` | Appended to both tables in this order, none auto-fixable:<br>M50: `SUBSCENE_INVALID` (Warning), `SUBSCENE_NESTED` (Error), `SUBSCENE_SETTINGS_IGNORED` (Warning).<br>M51: `NAV_LINK_INVALID` (Warning).<br>M49: `FOLIAGE_INVALID`, `FOLIAGE_OFF_TERRAIN` (Warnings).<br>M52: `RENDER_CAMERA_TARGET_INVALID`, `RENDER_LAYER_UNKNOWN` (Warnings).<br>M53: none (its failures are the import's `ASSET_IMPORT_FAILED`). | **93,** the last `RENDER_LAYER_UNKNOWN`. |
| Validation code arrays (`Tests/Source/EditorCore/Project/ProjectValidatorTests.cpp:1396-1400`'s count line; `:1468-1482`'s order chain) | `60 + ... + SkyDiagnosticCodes.size() + WaterDiagnosticCodes.size()`; `codes.back()` is `PhysicsBuoyancyInvalidCode` (`:1482`) | Each in an array of its own milestone's header:<br>M50: `SubSceneDiagnosticCodes` (3), `Scene/SubSceneValidation.h`.<br>M51: `NavLinkDiagnosticCodes` (1), `Scene/NavigationValidation.h` (beside `NavMeshStaleCode`, `:28`, which the 60 counts).<br>M49: `FoliageDiagnosticCodes` (2), `Scene/FoliageValidation.h`.<br>M52: `CameraTargetDiagnosticCodes` (2), `Scene/CameraTargetValidation.h`. | The count line gains `+ SubSceneDiagnosticCodes.size() + NavLinkDiagnosticCodes.size() + FoliageDiagnosticCodes.size() + CameraTargetDiagnosticCodes.size()`. The chain runs from `PhysicsBuoyancyInvalidCode` through the eight, and `codes.back()` is `RenderLayerUnknownCode`. |
| Validation checks (`ProjectValidator.cpp:1801-1823` `CheckScene`) | `CheckCameras` first (`:1803`, body `:895-938`); `CheckNavigation` (`:1815`, body `:1420-1434`); after `CheckPlanarReflections`, `CheckStaticScenery` and `CheckSky`, `CheckWater` (`:1821`) is the last before `CheckRenderScene` | M52: `CheckCameras` leaves cameras with a `CameraTarget` out.<br>M51: `NAV_LINK_INVALID` inside `CheckNavigation`, after the mesh's codes.<br>After `CheckWater`, in this order: M50's `CheckSubScenes` (with its pass over the scenes the project's `SubScene`s name, for `SUBSCENE_NESTED` and `SUBSCENE_SETTINGS_IGNORED`), M49's `CheckFoliage`, M52's `CheckCameraTargets`.<br>`ImportDiagnosticCodes` (`:610-618`) is unchanged. | Each a call of its own; none reorders another. |
| `SCENE_DUPLICATE_UNIQUE_COMPONENT` (the six `UniquePerScene` components) | Environment, Sky, PostProcess, Fog, Navigation, Wind | none: no phase 9 component is unique per scene | unchanged (M50's placement leaves the six out, its decision 3D) |
| Settings sections (`Project/ProjectSettings.h:281-299`; registered `ProjectSettings.cpp:611-612`) | 12, `Ui` last (`ProjectSettings.h:298`) | M52: `RenderLayers` (`RenderLayersSettings {Layers = {"Default"}}`) after `Ui`; every host that copies `SortingLayers` copies it into `RenderExtractionRequest::RenderLayers` (after `SortingLayers`, `Scene/RenderExtraction.h:146-149`) | **13** |
| `AssetType` | None 0 to NavMesh 19 | M49: `Foliage` 20 | 21 values |
| Built-in handles (`Asset/BuiltinAssets.h`) | Textures 0x0181 to 0x018e | none | unchanged |
| `PlaySessionPhase` (`Session/PlaySession.h:76-141`) | 30 phases | M50: `SubScenes` between `UiInput` (`:86`) and `StartFlush` (`:92`), with its name in `PlaySession.cpp:1679-1708` | **31** ("Execution order") |
| `PlaySessionSpecification` | ends with `Native` (`PlaySession.h:337`) | M50: `SubSceneDocuments` (open islands' documents, by asset handle) after it | — |
| State-hash blocks | Scene, tick, Random, id draws, physics (bodies and characters in canonical order, then M37's joint part and M44's vehicle part, `Scene/PhysicsSystem.cpp:2848-2850`), native, physics2d, ui, save data, world pause, locale | M49: a foliage part after the vehicle part (each owner in canonical order, each body in cell order: owner id, cell key, pose), and the early return (`:2798`) also requires that no foliage body exists.<br>M50: none (an island's entities, `SubScene.State` and `ActivationTick` are scene data in the scene block).<br>M51, M52, M53: none (links and bands are baked data; masks, texture views and text are not hashed). | No new block. The physics block ends with the joint, vehicle and foliage parts. A scene without a Foliage hashes as before. |

#### Script API

| Allocation | Today (`998121a2`) | Phase 9, in train order | After phase 9 |
|---|---|---|---|
| Namespaces (`Resources/Scripting/Engine.d.luau:642-2670`) | 22 | none | 22 |
| `RegisterBindings.cpp` and `Scripting/Private/BindingRegistration.h` | ends with `RegisterWater` (`RegisterBindings.cpp:66`; `BindingRegistration.h:159`) | M50: `RegisterSubScenes` (`Bindings/SubScenes.cpp`). M51 and M53 extend `Bindings/Navigation.cpp` and `Bindings/Loc.cpp`, registered already. | One line after `RegisterWater`. |
| Proxy types (generated) | One per script-visible component; `Navigation` and `NavModifier` hidden (ADR 0045 decision 5) | M50 `SubScene`; M49 `Foliage`; M52 `CameraTarget`, `CameraLayers`, `RenderLayer`, `UiRawImage`. M51's `NavLink` stays hidden. | +6, each with its generated `Entity.<Name>` shortcut |
| Proxy methods | — | M50: `SubScene:Load()` and `SubScene:Unload()`, mutating, through `IScriptHost::RequestSubScene` | +2 |
| Namespace functions and aliases | `Navigation`: `FindPath`, `ClosestPoint`, `Raycast`, `RandomPoint` and 1 alias (`Bindings/Navigation.cpp:179-200`; `Engine.d.luau:2424-2433`). `Loc`: `Get`, `Has`, `GetLocale`, `SetLocale` (`Bindings/Loc.cpp:158-184`; `Engine.d.luau:2362-2371`) | M51: `Navigation.GetAgentTypes()`; aliases `NavigationQueryOptions`, `NavigationLinkCrossing`, `NavigationAgentType`; an optional `options` last argument on the four queries; `FindPath`'s third value (the crossings).<br>M53: `Loc.GetLocales(table)` and `Loc.GetKeys(table)` after `SetLocale` (`Loc.cpp:178`). | `Navigation` 5 functions, `Loc` 6: +3 functions, +3 aliases |
| Behaviour callbacks and reserved names (`Bindings/Script.cpp:594-650`; `Asset/ScriptData.cpp:65-75`) | 28, ending with `OnJointBreak` (`Script.cpp:648`; `ScriptData.cpp:75`) | M50: `OnSubSceneLoaded`, `OnSubSceneUnloaded` (no argument) after `OnJointBreak` | 30 |
| `IScriptHost` (`Scripting/ScriptHost.h`) | ends with `GetMusic` (`:260`) | M50: `RequestSubScene(UUID anchor, bool load)` after it (`Unsupported` outside a session) | +1 |
| `IScriptTestHost` (`Scripting/ScriptTestHost.h`) | ends with `OnDebugBreak` (`:114`) | none (M53's `Test.GetTextLines` is a §2 row) | unchanged |
| `PerformanceStats` (`Scripting/ScriptPerformanceStats.h:15-72`) | 33 members, ending with `WaterSurfaces` (`:71`) | M50: `SubScenesLoaded`, `SubSceneEntities`.<br>M49: `FoliageInstances`, `FoliageInstancesVisible`.<br>M52: `TextureViews`, `DroppedTextureViews` (the game view's). | **39,** appended in that order; filled by `Session/SessionStatistics.cpp` and returned by `Bindings/Application.cpp`. |
| `ScriptLimits.h` | as today | none | unchanged |

#### Methods and stats

| Allocation | Today (`998121a2`) | Phase 9, in train order | After phase 9 |
|---|---|---|---|
| Automation methods (`Docs/Reference/Methods.json`; Architecture §13.5 "(128)", `Docs/Architecture.md:1953`) | 128 | M49: `foliage.edit`, registered by `RegisterFoliageMethodTypes` after `RegisterNavigationMethodTypes` (`EditorCore/Automation/RegisterMethods.cpp:84`) and `RegisterFoliageMethods` after `RegisterNavigationMethods` (`:116`). Mutating, no dry run, not a batch op, not in the Runtime, `SceneRelation::Target`. | **129.** `SceneTargetTests.cpp` gains its row after `entity.update` (`:61`); §13.5's heading becomes "(129)". |
| MCP tools (`Tools/MCP/catalog.json`; `PROXIED_TOOLS`, `Tools/MCP/tests/test_schemas.py:29-52`) | 86 | M49: `foliage_edit` | **87** |
| Registry enums of the wire formats | `PhysicsBodyOrigin` {RigidBody, ImplicitStatic, ImplicitSensor, Character} (`Scene/PhysicsComposition.h:77-83`; registered `Automation/Methods/PhysicsMethods.cpp:244-249`; `PhysicsBodyOriginToString`, `Scene/PhysicsComposition.cpp:760-771`). `AssetCreateType` ends with `Heightfield` (`EditorCore/Automation/AssetMethods.h:204`) | M49: `PhysicsBodyOrigin::Foliage`, appended, registered ("Foliage", described) and named in `PhysicsBodyOriginToString` (a reviewed change of M44's frozen wire format, shared with `physics2d`'s report, `Physics2DMethods.h:85-98`); `AssetCreateType::Foliage` after `Heightfield`. | — |
| Result and param fields | `ui.tree`'s `UiTreeEntry` ends with `PresentationText` (`Automation/Methods/UiMethods.h:83`; registered `UiMethods.cpp:804-806`). `asset.info`'s `AssetInfoResult` ends with `State`, `Version` (`AssetMethods.h:83-84`). `play.state`'s 19 fields end with `locale` (`Automation/Methods/PlayMethods.h:137`). `navigation.bake` is `{entity, path, asset, changed, inputHash, agents {name, polygons, vertices}, skippedBodies}` (`EditorCore/Automation/NavigationMethods.h:25-41`). `viewport.setOptions` and its result end with `navMesh` (`EditorCore/Automation/ViewportMethods.h:52-80`). | `ui.tree`, after `presentationText`: M53's `lines` (each line's text by its byte range), then M52's `rawImage {texture, camera, uvRect}` (null without one) and the text form's `UiRawImage(...)`.<br>`asset.info`, after `version`: M53's `cookedBytes` (a saturating UInt32 counter), then `font`, a Variant holding `{atlasSize, glyphs}` or null, as `session.info`'s `scene` (amended 2026-11-30, M53's W53.2: the registry reflects no optional struct, so no `AssetFontInfo` is registered).<br>`play.state`, after `locale`: M50's `subScenes [{anchor, path, scene, state, activationTick}]` (20 fields).<br>`navigation.bake` (M30's wire format, appended): M51's `tiles` and `links` on each agent, then the top-level `unconnectedLinks`.<br>`viewport.setOptions`, params and result: M50's `worldContext`.<br>`physics.bodyInfo`'s `origin`: `Foliage` (M49). | — |
| `stats.get` top level (`StatsGetResult`, `StatsMethods.h:109-144`) | 21 fields, ending with `staticCellRebuilds` (`:143`) | M50: `subScenesLoaded`, `subSceneEntities` | **23** |
| `stats.get` view summary (`StatsViewSummary`, `:40-107`) | 43 fields, ending with `waterSurfaces`, `underwater` (`:105-106`) | M49: `foliageInstances`, `foliageCells`, `foliageCellsVisible`, `foliageInstancesVisible`.<br>M52: `textureViews`, `skippedTextureViews`, `droppedTextureViews`, `textureViewCameras`. | **51** |
| `RenderStats` (`Renderer/RenderStats.h:129-130`) | ends with `WaterSurfaces`, `Underwater` | M49: `FoliageInstances`, `FoliageCells`, `FoliageCellsVisible`, `FoliageInstancesVisible`.<br>M52: `TextureViews`, `SkippedTextureViews`, `DroppedTextureViews`, `TextureViewCameras`.<br>Their fill lines follow M47's (`Renderer/SceneRenderer.cpp:1633-1634`), M49's then M52's. Foliage instances also count in M46's `MeshLodDraws`, `LodCrossFades` and `DistanceCulledMeshes`; M43's `StaticItems`, `StaticCells` and `StaticCellsVisible` keep counting the snapshot's set only. | +8 fields |
| Stats panel rows (`Editor/Panels/StatsPanel.cpp:194`) | phase 8's appended rows end with "Water" (`:194`; the shadow rows follow, `:195-200`) | "Foliage" (M49), then "Texture views" (M52), after "Water" | +2 rows. The landing renders the six editor-UI goldens on the merged tree. |
| Pass stats rows (`Tests/Source/Engine/Renderer/RenderPassDeclarationTests.cpp:128`) | 48 | M52: `TextureView0` to `TextureView3` after `Prepare` | **52** |

#### Data and formats

| Allocation | Today (`998121a2`) | Phase 9, in train order | After phase 9 |
|---|---|---|---|
| Goldens (`Tests/Golden/nvidia-62x/`) | 64: 58 scene goldens and the six editor-UI images | The setup re-baselines its goldens before the fork (ADR 0067 items 3, 4, 6, 7), so phase 9's byte-identity baseline is the setup's tree.<br>M53: `UiCjk` re-baselined in W53.1 (UAX #14 fills the wrapped line with ideographs), reviewed and recorded.<br>M49: `Foliage` (`GoldenFoliage.jsonl`).<br>M52: `CameraTargets` (`GoldenCameraTargets.jsonl`).<br>M50, M51: none. | **66.** Every other golden byte-identical; a drift is a bug, never a golden update. The golden-images skill's scene list takes `Foliage`, then `CameraTargets`. |
| Perf metrics (`Scripts/Lib/perf.py:58-61` `BUDGETS`; `Scripts/Perf.py:126` `CAPTURE_PARTS`) | 11 budgets, 17 metrics (`stateHash/20000Entities/ms`, `replay/Determinism/tickMs` and the four `ssr/*` metrics have none); 7 parts: playCopy, scenes, navigation, replay, look, staticScenery, water | M50: `subScenes/Activate1500/tickMs` 16.0 and `subScenes/Unload1500/tickMs` (no budget), in a new part `subScenes`.<br>M51: `navigation/Bake1600m/seconds` 300.0 (UNVERIFIED until measured), in `navigation`.<br>M49: `foliage/Landfall26k/cpuMs` 1.0 and `foliage/Landfall26k/gpuMs` 3.0 (UNVERIFIED until measured on `nvidia-62x`), in a new part `foliage`.<br>M52: `cameraTarget/Minimap256/gpuMs` 0.5 and `cameraTarget/Minimap256/cpuMs` (no budget), in `look`. | **16 budgets and 24 metrics,** all warning-only. `CAPTURE_PARTS` gains `subScenes`, then `foliage` (9 parts). `BUDGETS` and its comment (`perf.py:46-57`) take the five budgets in train order; `test_perf.py` gains each milestone's cases. |
| Fuzz targets (`Tests/Data/Fuzz/Targets.json`) | 53 | M49: `FoliageData`, sorted by reader; `FuzzTests.cpp`'s required list (`Tests/Source/Support/FuzzTests.cpp:235-240`) sorted and given it, closing `Docs/Backlog.md:184`.<br>Seeds extended: M50 `SceneSerializer` (each loading mutated document also placed under an anchor) and `Bindings` (the `SubScene` calls); M51 `NavMeshData` (format 2 tiles, portals and links; a version 1 source kept); M49 `MeshData` (version 4) and `GltfImporter` (`CullDistance`); M52 `ProjectSerializer` (the section). `Tests/Data/Scenes/AllComponents.scene` gains a `SubScene` (M50), a `Foliage` (M49) and M52's four components, in that order.<br>M53: none (a seeded unit case of codepoint sequences, the sequences 8.0.1 fixed included). | **54,** within the hardening bound's 56 (`Tests/Automation/test_hardening.py:343-346`). The 1,000,000-iteration run waits for phase 12's hardened gate (ADR 0060 decision 7). |
| Vendored libraries (`Vendor/`; `Scripts/ModuleRules.json` `ThirdParty`; `Scripts/CheckBuildConfig.py:216-219` `PRECISE_VENDOR_PROJECTS`; `Tests/Data/BuildConfig/`) | 26 tracked directories; 25 `ThirdParty` entries; 10 precise projects; 22 fixtures | M53: libunibreak (approved, ADR 0060 decision 5; pinned 8.0.1, "Tooling and documents"), as `Vendor/libunibreak/` with its `VENDOR.md`; `ThirdParty.libunibreak`; `PRECISE_VENDOR_PROJECTS` +`"libunibreak"`; `VENDOR_ABI_FAMILIES` +`"libunibreak"` (`UNIBREAK_`, `UB_`); the fixture `FastMathLibunibreak` with its pattern in `Scripts/Lib/scripts.py`; the notices (Shipped "yes").<br>M51: no new library; `DT_VIRTUAL_QUERYFILTER` for Detour and every consumer. | 27, 26, 11 and 23 |
| Fixture generators (`Tests/Data/Generate/`, run by `Scripts/Lib/scripts.py:177`) | 11 | M49: `MakeFoliageFixtures.py` | 12 |
| Test data | — | M53: `Tests/Data/Unicode/LineBreakTest.txt` (Unicode 17.0, `Unicode-3.0`, its `Tests/Data/LICENSES.md` row) | — |

#### FeatureTest

| Allocation | Today (`998121a2`) | Phase 9, in train order | After phase 9 |
|---|---|---|---|
| IdSeed blocks (`Projects/FeatureTest/Scaffold/Scaffolds.json`) | 118 scaffolds; the highest seed 4502 (`CharacterMovesReplay.jsonl`), then `Suites.jsonl` (1515) and `Replays.jsonl` (1516); no seed in 4600 to 5099 | In milestone order: M49 4600-4699, M50 4700-4799, M51 4800-4899, M52 4900-4999, M53 5000-5099, all free. A scaffold's list position follows the train order, its seed its milestone's block (the list's seeds are not monotonic today: `Navigation.jsonl` 2701 follows `GoldenParticleLook.jsonl` 3002). | Taken: 4601-4603, 4701-4702, 4801-4802, 4901-4902, 5001. T-SEEDGUARD refuses a duplicate. |
| Scaffolds | 118 | Listed after main's in train order, all before `Suites.jsonl` and `Replays.jsonl`:<br>M53: `FontsFromText.jsonl` 5001.<br>M50: `SubScenes.jsonl` 4701, `SubScenesReplay.jsonl` 4702.<br>M51: `NavigationLinks.jsonl` 4801, `NavigationLinksReplay.jsonl` 4802; `Navigation.jsonl` (2701) rebakes its mesh as format 2 and `NavigationReplay.jsonl` (2702) re-records, in place.<br>M49: `Foliage.jsonl` 4601, `FoliageReplay.jsonl` 4602, `GoldenFoliage.jsonl` 4603 (golden).<br>M52: `CameraTargets.jsonl` 4901, `GoldenCameraTargets.jsonl` 4902 (golden).<br>Both golden scaffolds are `Renderer` none (only GoldenProbes 2404 and GoldenSky 4203 run vulkan, for their bakes) and write only below their `GoldenDirectories`. | **128;** the highest seed is 5001. |
| Suites (`FeatureTest.eproj` `Testing.Suites`, one `Suites.jsonl` patch line unioned by hand) | 124 | `FontsFromText` (M53), `SubScenes` (M50), `NavigationLinks` (M51), `Foliage` (M49), `CameraTargets` (M52), each in the Editor, Release and Dist modes; and, after its milestone's suite, each replay's recording suite where its scaffold binds one (Editor only): `Record.SubScenes`, `Record.NavigationLinks`, `Record.Foliage`. | 129, plus the recording suites bound (132 with all three). The landing counts the merged tree. |
| Replays (`Assets/Tests/Replays/*.replay`) | 32 | `SubScenes` (M50), `NavigationLinks` (M51), `Foliage` (M49), each recorded by its own milestone's scaffold, never in `Replays.jsonl`; `Navigation.replay` re-recorded by M51 with its reason (ADR 0060 decision 6, the owner's answer 3). Each verifies at one hash in Debug, Release and Dist and fails without its input. M52's merge re-records every replay at 0.10.0. | **35** |
| Scenes (tracked `.scene` files) | 116 | M53: `FontsFromText`.<br>M50: `SubScenes`, `SubScenes/IslandA`, `SubScenes/IslandB`.<br>M51: `NavigationLinks`.<br>M49: `Foliage`, `GoldenFoliage/Foliage`.<br>M52: `CameraTargets`, `GoldenCameraTargets/CameraTargets`.<br>Perf.py's scenes (`Landfall26k`, `SubScenesWorld`, `SubScenesIsland`, `Minimap`, the bake field) are generated in its copy, never tracked. | **125,** all soak subjects at the program's hardened gate. |
| Project settings | `FeatureTest.eproj` and `Scaffold/Baseline/FeatureTest.eproj`: 12 sections | M52: `RenderLayers` {Default, Minimap, Monitor}, the baseline carrying the key | 13 sections |
| Coverage gates | — | Gate 1: the seven new components. Gate 1b: `SubSceneMode`, `HeightBands`, `FoliageCollider`, `CameraTargetPath`. Gate 2: `SubScene:Load` and `:Unload`, `Navigation.GetAgentTypes`, `Loc.GetLocales` and `GetKeys`, the six `Entity.<Name>` shortcuts. Gate 3: `OnSubSceneLoaded`, `OnSubSceneUnloaded`. Gate 4: the six proxies' fields. Gate 5: `foliage.edit` (`test_foliage.py`). Gate 6: the eight fixtures. Gate 7: every description. Gate 8: `RenderLayers.Layers` (`Tests/Data/Project/AllSettings.eproj`, `Tests/Data/CoverageGaps/Gate8/AllSettings.eproj`). Gate 9: `.foliage`. | — |

#### Validation fixtures (`Tests/Data/Generate/MakeValidationFixtures.py`)

- **`COMPONENT_ORDER`** (`:77-92`):
  - **Today:** `BuiltinComponents`' order, then `"ValidatorTarget"`, `"ValidatorFollower"`.
  - **After phase 9**, every new name before `ValidatorTarget`:
    - `"SubScene"` after `"Static"` (M50, `:78`);
    - `"CameraTarget"`, `"CameraLayers"`, `"RenderLayer"` after `"Camera"` (M52, `:79`);
    - `"UiRawImage"` after `"UiImage"` (M52, `:84`);
    - `"Foliage"` after `"TerrainCollider"` (M49, `:87`);
    - `"NavLink"` after `"NavModifier"` (M51, `:88`).
  - **`COMPONENT_VERSIONS`** (`:95`) is unchanged: every new component is version 1.
- **The canonical default project** gains M52's `RenderLayers` key, so the 94 fixture projects (`Tests/Data/Validation/*/Project/*.eproj`) are regenerated on M52's tree; the earlier landers' blocks regenerate with them.
- **The fixture blocks of `validation_fixtures()`** (the last today `item = fixture("PHYSICS_BUOYANCY_INVALID")` at `:1139`, before `return fixtures` at `:1145`). Eight blocks are appended, in table order:
  - `SUBSCENE_INVALID`, `SUBSCENE_NESTED`, `SUBSCENE_SETTINGS_IGNORED` (M50: a world scene and the island scenes it names);
  - `NAV_LINK_INVALID` (M51);
  - `FOLIAGE_INVALID`, `FOLIAGE_OFF_TERRAIN` (M49: a heightfield and a `.foliage` from `MakeFoliageFixtures.py`);
  - `RENDER_CAMERA_TARGET_INVALID`, `RENDER_LAYER_UNKNOWN` (M52).
- **Each block also adds:** its directory `Tests/Data/Validation/<CODE>/`, its line in the generated `README.md`, its row in the game-debugging skill's `validation-codes` page and its §13.7 row.
- **The generator's module comment** (`:25-40`) names M49's two codes beside the codes whose fixtures reference generated assets, and M50's three as naming other scenes of their project.

### Render passes, pipelines and shaders

#### Pass declarations (`Renderer/RenderPassDeclaration.h:190-312`)

| Stage | Today | Phase 9 | After phase 9 |
|---|---|---|---|
| Deform | `Skinning` (`:194`), the first GPU stage's only declaration | M52: `TextureViews` first, before `Skinning`: rows `TextureView0` to `TextureView3` (after `Prepare` in the rows' list), no pipeline, no program. Each row times its child's whole render; the child records no profiler zone. `RenderStage.h` is unchanged. | TextureViews, Skinning |
| All other stages | unchanged | none | unchanged |
| **Totals** | 38 declarations; 48 rows; 91 pipelines (`RenderPassDeclarationTests.cpp:349`, `:380`; `SceneRendererTests.cpp:477`, `:485-486`); 36 programs (`Resources/Shaders/Shaders.json`) | M52: +1, +4, 0, 0 | **39 declarations, 52 rows, 91 pipelines, 36 programs;** `MeshPipelineCount` still 24. The declaration header's comment names the addition. |

- **The stats rows after phase 9, in order (52):** Prepare, **TextureView0, TextureView1, TextureView2, TextureView3**, Skinning, DirectionalShadows, SpotShadows, PointShadows, then phase 8's 44 in their order (DepthNormal to Letterbox).
- **Recording:** M52's `RecordDeformStage` (`SceneRenderer.cpp:2325`) records the due slots first; its Prepare work follows `PreparePlanarReflections` (`:2112`).

#### Binding layouts, shared shader structs and flags

**Unchanged by phase 9.** No milestone adds a register, a set item, a vertex binding, a constant buffer or a draw flag:
- **Layouts:** forward view b0 to b8, t0 to t3, t5, t6, t8 to t22, s0 to s2 (t4 and t7 still free); prepass, overdraw, Shadow and SelectionMask as phase 8 left them (`Renderer/Private/ForwardPipelines.h:61-112`, `Renderer/ShadowPass.cpp:35-73`, `Renderer/SelectionPass.cpp:55-87`). M49's instances are static records in M43's buffers (t21, t22); M52's children bind the parent's layouts.
- **Structs:** `ViewConstants` 512 bytes (`Resources/Shaders/Shared/ViewConstants.h:82`); `DrawConstants` 16 bytes, `Padding1` free, the next `Flags` bit 4; draw flags 1 to 32, the next 64; `InstanceRecord` 208 bytes with no free word; `InstanceIndex` 8 bytes. `ShadersTests.cpp`'s struct list is unchanged.
- **M52's texture-view image** is a `copyTexture` into an SRGBA8 slot, with no shader change. Its fallback, a decode flag in the Ldr quad's colour path (M52 decision 4), would be a pipeline change: a ledger amendment with its review.

#### Snapshot (`Renderer/RenderSnapshot.h`, frozen; M49 owns it for the phase, M52 appends)

| Item | Today | Phase 9, in train order | After phase 9 |
|---|---|---|---|
| `RenderSnapshot` members | the last is `Waters` (`:1045`) | `Foliage` (M49, `std::pmr::vector<FoliageItem>`), then `TextureViews` (M52) | ..., `Waters`, `Foliage`, `TextureViews` |
| Types before `RenderSnapshot` | the last is `WaterItem` (`:918`) | `FoliageLayerItem` and `FoliageItem` (M49) after `WaterItem`; then M52's `RenderTextureViewPath`, `TextureViewItem` and the texture-view bounds (`MinTextureViewSize`, `MaxTextureViewSize`, `MaxTextureViewInterval`) | — |
| Members of existing types | `CameraData` ends with `DeltaTime` (`:298`); `MeshDrawItem` (`:351`) | M52: `CameraData::LayerMask` after `DeltaTime`; `LayerMask` last in `MeshDrawItem`, `TextItem`, `SpriteItem`, `TilemapItem`, `ParticleEmitterItem`, `TerrainItem` and `WaterItem`. **The `LayerMask` rule (ADR 0060 decision 2), at M52's merge:** M52 adds `FoliageItem::LayerMask` (M49's type, here), fills it from the Foliage's entity by `ResolveRenderLayerMask` in M49's extraction call, and sets it on every foliage `MeshDrawItem` and foliage cell in M49's `Renderer/RenderFoliage.cpp`. Lights, 2D lights, probes, planar reflections, fog, sky, wind and the environment carry no mask. | — |
| `Renderer/RenderStaticSet.h` (snapshot header) | `RenderStaticCell` ends with `Dissolving` (`:51`) | M49: the comment only (foliage cells reuse the type). M52: `LayerMask` after `Dissolving` (the OR of its items'). | — |
| `Renderer/UiDrawList.h` (snapshot header) | `UiDrawKind` {Image, Text} (`:59-63`); `UiWorldCanvas` (`:97`) | M52: `UiDrawKind::RawImage`, appended; `UiDrawItem`'s `Texture`, `TextureView` and `UvRect` after `CaretByte`; `UiNoTextureView`; `UiWorldCanvas::LayerMask` | — |
| `SnapshotHeaders` (`Scripts/ModuleRules.json`) | 4 files | none | 4 |
| Pick ids | dense in snapshot order; static records from `StaticPickIdBase` (`RenderStaticSet.h:27`) | M49: foliage instances take static ids, their cells' `PickTable`s naming the Foliage's entity; no dense id | — |
| Header paragraph (`:56`) | — | M49's sentence, then M52's | — |

#### The layer filter (M52; each test first, before the item resolves through the cache)

- Prepare's dynamic mesh draws (`PrepareViewDraws`, `SceneRenderer.cpp:927`); the static cells, whole by their `LayerMask`, and their items (`SceneRendererStatic.cpp`, `AppendStaticViewDraws` `:467`), M49's foliage cells included;
- the shadow casters: the dynamic list (`SceneRenderer.cpp:2004-2014`) and the static faces through `ShadowCasterView::LayerMask` (`Renderer/ShadowPass.h:75-79`, after `Wind`; `PrepareStaticFaces`, `ShadowPass.cpp:729`; `PrepareStaticShadows`, `SceneRendererStatic.cpp:671`), before the buckets, so a face's M29 signature hashes only the casters it draws;
- the selection mask's draws (`SelectionPass::PrepareDraws`, `SelectionPass.cpp:250`, before M49's distance at `:258`; `CollectSelectedStaticItems`, `SceneRendererStatic.cpp:688`), terrains, waters, sprites, tilemaps, particle emitters, texts, World canvases and the wireframe overlay (`Renderer/EditorOverlay.cpp:332`);
- M50's context items carry their own scenes' masks; the Scene view's Explicit camera draws every layer.

### Execution order

**`PlaySessionPhase` (M50):**
- **The fixed step (22):** InterpolationSnapshot, ApplyInput, TextLatch, UiInput, **SubScenes**, StartFlush, UiEvents, FixedUpdate, Tasks, NativeStep, SpriteAnimation, AnimationSystem, PreStepTransformUpdate, PhysicsPreStep, PhysicsStep, PhysicsPostStep, Physics2DPreStep, Physics2DStep, Physics2DPostStep, DestroyFlush, PostStepTransformUpdate, UiLayout.
- **The frame phase (9):** unchanged.
- **`SubScenes`** is a world phase (the world pause holds it and its requests), in Play and Simulate, over the anchors in canonical order: Distance requests, then the first preparation of each request, then unloads, then activations. `OnSubSceneLoaded` and `OnSubSceneUnloaded` run at the end of the start flush, after `StartPending`'s rounds. Start islands are placed after the start document loads and its checks (the entity cap and the native canonicalization, `PlaySession.cpp:1873-1878`), each placement checking the cap itself; a transition's after its checks in `PrepareSceneTransition` (`:911`) (amended 2026-11-30, M50's W50.1 review: placing before the checks would count and canonicalize islands the document does not hold).

**PhysicsPreStep (M49):** the foliage bodies' synchronization follows M44's `SynchronizeVehicles` in `Rebuild` (`Scene/PhysicsSystem.cpp:1572`), `PreStep` (`:1694`) and `SynchronizeBodies` (`:1894`): owners in canonical order, cells in key order. No new item number. PhysicsStep and PhysicsPostStep are unchanged.

**The renderer:** M52's texture views render first in the Deform stage, each child inside its row; M49's foliage cells are prepared in `PrepareStaticSet` (`SceneRendererStatic.cpp:114-204`) after the snapshot's cells, as one set.

**Rules for every pass a phase 9 lander adds** (phase 8's, unchanged): it iterates in canonical order through M43's `CollectCanonical`, and adds its visits to M43's `EntitiesVisited` counter: M50's `SubScenes` phase (its anchors) and M49's foliage synchronization (its owners).

### Tooling and documents

| Item | Today (`998121a2`) | Phase 9, in train order |
|---|---|---|
| Lint rules (`Scripts/Lint.py`; `Banned.TransformWriteFiles`, `Scripts/ModuleRules.json`) | 25 fixtures; 2 files on the transform-write list | none. M50's placement and M49's bodies write no `TransformComponent` outside `Entity::Patch` and the two listed files; a new file on the list needs an amendment here. |
| `Scripts/ModuleRules.json` | `ThirdParty` 25; `SnapshotHeaders` 4; `Banned` 8 lists | **M53 alone:** `ThirdParty.libunibreak` (`["Vendor/libunibreak/src"]`), Renderer's `ThirdParty.Private` and a Renderer `RestrictedThirdParty` to `Engine/Source/Engine/Renderer/TextLineBreaks.cpp`. M51 adds nothing there: its define is a build setting. |
| Premake, `Dependencies.lua`, `CheckBuildConfig.py` | `UseDetour()` defines nothing (`Dependencies.lua:517-529`); `UseMeshOptimizer()` `:536-543`; `UseRuntimeDependencies()` ends with `UseDetour()` (`:561`); the Detour family's comment (`Scripts/CheckBuildConfig.py:169-172`, the family `:174`) | **M53:** `Vendor/libunibreak/premake5.lua`; its include after `premake5.lua:93`; `IncludeDir["libunibreak"]` after `Dependencies.lua:90`; `UseLibunibreak()` after `UseMeshOptimizer()`; its calls in `Engine/premake5.lua` (after `:120`), `Editor/premake5.lua` (after `:54` and `:109`), `Tests/premake5.lua` (after `:97`) and `UseRuntimeDependencies()` (after `:561`); the family after meshoptimizer's (`CheckBuildConfig.py:178`), the precise project (`:216-219`), the fixture and its pattern.<br>**M51:** `DT_VIRTUAL_QUERYFILTER` in `Vendor/Detour/premake5.lua` and in `UseDetour()`, whose comment (`Dependencies.lua:517-521`) and the Detour family's comment are reworded; `Vendor/Detour/VENDOR.md`.<br>Each runs `CheckBuildConfig.py` after its change. Detour's vendor-cache entries recompile once under the new define; libunibreak's are new. |
| Approvals, ADR 0060 and AGENTS.md | `Docs/Decisions/0001-approvals.md:34` "libunibreak 8.0 (the release pinned at M53's first wave)"; ADR 0060 decision 5's table "libunibreak 8.0" (`0060:244`) and decision 6's M49 row "`.foliage` 1 (fuzzed), `AssetType` 20" (`0060:256`); AGENTS.md's public-header and ABI-macro lists, which lack meshoptimizer | **The lead, in phase 9's documents commit (the commit of this ledger):** the approvals row reads "libunibreak 8.0.1, a patch release of the approved 8.0 (upstream's fix of an out-of-bounds write in the line breaker, no API change)", with the tag `libunibreak_8_0_1` and its commit `ff24f284a567a006c183b3507b6c650d6ec68b94`, within the owner's approval (the same licence and API); decision 5's table names it the same way; decision 6's M49 row gains GltfImporter 5 and cooked mesh 4 (FeatureTest's glTF `.meta`s and replay fingerprints regenerated, no hash moves). M53's first wave confirms the tag's commit at the fetch and records the SHA-256s in `VENDOR.md`; a different commit stops the wave for an amendment of the row. **At the landing:** AGENTS.md's lists gain meshoptimizer (`MESHOPTIMIZER_*`) and libunibreak (`UNIBREAK_*`, `UB_*`). |
| Architecture new sections | §6 ends with §6.13 Navigation mesh (`Docs/Architecture.md:1003`); §9 with §9.12 Water and buoyancy (`:1502`) | **M49: §6.14 "Foliage instances" and §9.13 "Foliage bodies".** No other draft claims a new section: M50's are amendments of §5.5 to §5.7, M51's of §6.13, M52's paragraphs of §8.3, M53's of §8.10. |
| Architecture shared lists | — | Each milestone edits its own rows, in train order: §2.2 (M53's `UseLibunibreak()` row and lists, M51's Detour lines `:109` and `:113`), §5.3 (the rows in `BuiltinComponents` order), §5.7 (M50's phase), §6.1 (M52's section), §6.8 (M49's cooked mesh 4, M51's navigation mesh payload, `:913`), §7.4 (M53's FontImporter 6, M49's GltfImporter 5 and FoliageImporter), §8.2 (the members in snapshot order), §8.3 (M49's "Scatter" paragraph and the per-model distance; M52's Deform row, the rows' order, its "Texture views" paragraph and the filter), §8.10 (M51's view, M53's UAX #14), §8.13 (M52), §8.14 (M49's mirror, M52's unregistered children), §13.5 ("(129)"; the result fields above), §13.7 (the codes in table order, the stats), §15.5 (the scenes), §18's rows. Alone: M50 §5.5, §5.6 (`:677`), §7.6, §10.2, §11.3, §12.1; M51 §6.13, §11.5; M53 §3, §6.10; M49 §6.14, §9.13. |
| Skills | `luau-gameplay/SKILL.md` 46,933 of `DocExamples`' 49,152 bytes | luau-gameplay: M50 a `sub-scenes` page with one index line; M51 `navigation.md`; M53 `languages.md`.<br>game-building: `ui.md` (M53, M52), `prefabs-and-levels.md` (M50), `navigation.md` (M51), `terrain.md` (M49), `look.md` (M49, M52).<br>game-debugging: `SKILL.md` (all five) and `validation-codes.md` (M50, M51, M49, M52).<br>golden-images: `SKILL.md`'s scene list (M49, M52) and M53's `UiCjk` note. |
| Generated references (`Docs/Reference/*`, `Engine.d.luau`, `Tools/MCP/catalog.json`) | — | Regenerated by each lander on its merged tree, never merged as files. |
| `Docs/Backlog.md` | — | By hand, in train order: §2 and §6 for every milestone; §2's Localization row (`:105`, M53), navigation row (`:88`, M51) and render-to-texture row (`:115`, M52); §3's `FuzzTests.cpp` row closed (`:184`, M49); §6's one-scene row (`:263`) closed but for M65's part and the four M43 rows (`:377-379`, `:384`) decided (M50); §6's UI rows `:279`, `:283`, `:289` (M52) and `:280`, `:287`, `:288` (M53); §6's navigation rows `:351`, `:353` (M51); §1's phase 9 rows (one a milestone, added in phase 9's documents commit) take each lander's landed note. Line numbers are at `998121a2`; the documents commit's four new §1 rows move the later ones by four. |

### Contended files

The shared integration files (`premake5.lua`, `Dependencies.lua`, `ModuleRules.json`, `BuiltinComponents.h`, `RegisterBindings.cpp`, `RegisterMethods.cpp`, `Docs/Reference/*`) follow ADR 0028 decision 11's append rule in train order. In a row that names several milestones, each has its region; the later lander keeps the earlier one's hunks, and runs the suites that read the file on its merged tree. Line numbers are at `998121a2`. Two milestones never rewrite the same function: where M49 and M52 meet inside one function, each changes a few lines, and M52's layer test comes first in the loop, before M49's distance resolution.

| File | Owner in phase 9 | Regions, in train order |
|---|---|---|
| `Scene/Scene.{h,cpp}` | **M50** (no change planned) | **M52:** `RefreshStaticSet` takes the request's layer list (`Scene.h:241`). |
| `Session/PlaySession.{h,cpp}`, `PlaySessionPhase` | **M50** | **M50:** the enum (`PlaySession.h:76-141`) and its names (`.cpp:1679-1708`); `FixedStep` (`:2021-2026`); `StartScripts` (`:1051`); `Prepare` (`:1873-1878`); the transition (`:911-913`); the host's `RequestSubScene`; `SubSceneDocuments` (`.h:337`).<br>**M52:** `.RenderLayers` after `.SortingLayers` in `ExtractGameView` (`.cpp:1530`).<br>M51 touches neither (`NavigationWorld::Create` is unchanged). |
| `Scene/SceneSerializer.{h,cpp}`, `Scene/PrefabInstantiator.cpp` (the remapper `:58-224`, after the setup's S21 change), `Scene/Components/RuntimeComponents.h`, `Asset/ScriptData.cpp`, `Scripting/Bindings/Script.cpp`, `Scripting/ScriptEngine.{h,cpp}`, `Scripting/Private/ScriptInstances.cpp`, `Scripting/ScriptHost.h`, `Automation/Methods/PlayMethods.{h,cpp}`, `EditorCore/Play/EditorPlayController.cpp`, `EditorCore/Viewport/EditorViewportState.h`, `EditorCore/Automation/ViewportMethods.{h,cpp}`, `EditorCore/Export/Exporter.cpp` (`:705-727`), `Scene/AudioSystem.h` (the comment), `Scene/Registration/CoreRegistration.cpp` | M50 alone | — |
| `Scene/RenderContextExtraction.{h,cpp}` (new, M50's) | M50 | **M49:** each context scene's `FoliageItem`s at the context placement.<br>**M52:** context scenes' extraction and `RefreshStaticSet` take the layer list, so their items and cells carry their masks.<br>(Amended 2026-11-30, the merge review's fixes:) `RenderContextScene::AnchorLayer`, the render layer the anchor resolves, which a context island's items without a `RenderLayer` of their own take. |
| `Editor/Private/EditorHostViewports.cpp` | **M50** | **M50:** `Extract` (`:270-326`): the context merge after the extraction (`:308`).<br>**M52:** `request.RenderLayers` after `request.SortingLayers` (`:304`). |
| `Editor/Private/EditorHostViewports.h` (private members), `EditorCore/Play/EditorPlayController.h` (the asset gate's comment, `:202`; `StartRecording`'s and `PrepareSession`'s island comments; the private `PrepareSession` and `ValidatePlayRequest` each gain a trailing `bool openIslands = false`, true only from `Start`; the latter two amended 2026-11-30, M50's W50.2 part 1 review), `EditorCore/EditorContext.cpp` (one statement in `CloseProject` clearing the viewport state's `WorldContext`; amended 2026-11-30), `Tests/Source/Editor/Private/EditorHostViewportsWorldContextTests.cpp` (new) | M50 alone (amended 2026-11-30, M50's W50.2) | The world context's preview scenes, each view's context picks and a pending pick's; the gate's islands rule (its code stays in `EditorPlayController.cpp`'s `CheckSceneAssets`, calling `FindReferencedAssetErrors` once per island on the document Play places). `EditorAssetManager.{h,cpp}` stays M53's. |
| `Editor/Panels/SceneViewportPanel.{h,cpp}` | **M50** | **M50:** the Overlays popup's world context (`:229-238`).<br>**M49:** the foliage brush beside the terrain brush (`:270`, `:319`, `:379`, `:392`, `:397`). |
| `Scene/NavigationBakeInput.{h,cpp}` | **M51** | **M51:** at its merge (the later of M50 and M51), each effectively enabled `SubScene` anchor's island placed by M50's `PlaceSubScene` into a bake-only copy of the scene, which the rest reads (cross-check finding 1); the links collected after the modifiers' loop (`.cpp:371-388`) and their hash block after the modifiers' (`:418-432`).<br>**M49:** after the bodies' loop (`:341-369`), each effectively enabled Foliage's colliders on a layer the Navigation reads, owners in canonical order, then cell, layer and instance order (the gathered islands' foliage included).<br>(Amended 2026-11-30, the merge review's fixes:) `NavigationBakeScene`, the scene or a world's bake-only copy with its islands placed and listed (anchor, path, placed entities, roots), and the second `CollectNavigationBakeInput` overload that reads it. |
| `Scene/NavigationValidation.{h,cpp}`, `Scene/NavigationDebugDraw.*`, `Scene/Components/NavModifierComponent.h`, `Registration/NavigationRegistration.cpp`, the Navigation module, `Asset/NavMeshData.{h,cpp}`, `NavMeshImporter.{h,cpp}`, `EditorCore/Navigation/*`, `EditorCore/Automation/NavigationMethods.{h,cpp}`, `Scripting/Bindings/Navigation.cpp`, `Vendor/Detour/premake5.lua`, `Vendor/Detour/VENDOR.md`, `Vendor/Recast/VENDOR.md` | M51 alone | `NAV_MESH_STALE` follows the gathered islands through `CollectNavigationBakeInput` (`NavigationValidation.cpp:86-93`). (Amended 2026-11-30, the merge review's fixes:) `NAV_LINK_INVALID` also checks each anchor's island's links as the bake places them, reported on the anchor. |
| `Renderer/RenderSnapshot.h` (frozen) | **M49** | As "Snapshot" above: M49's types and `Foliage`, then M52's members, types, `TextureViews` and `FoliageItem::LayerMask`. |
| `Renderer/RenderStaticSet.h`, `Renderer/UiDrawList.h` (snapshot headers) | M52 | M49: `RenderStaticSet.h`'s comment only. M53: `UiDrawList.h`'s `Wrap` comment only (`:132`, "lines break at spaces" becomes the UAX #14 rule; amended 2026-11-30, M53's W53.1 review). |
| `Scene/RenderExtraction.{h,cpp}` | **M49** | **M49:** the foliage view after M46's Wind (`.cpp:1117-1120`), and its header paragraph.<br>**M52:** the request's `RenderLayers` and `ExplicitRenderCamera::LayerMask` (`.h:106-149`); `FindPrimaryCamera` skipping target cameras (`.cpp:733-746`); the camera's mask; the items' lazy mask beside `getWorld` (`:892-898`); `RefreshStaticSet`'s call (`:878`); `FoliageItem::LayerMask` in M49's call; `TextureViews` after `AppendUiDrawItems` (`:1129-1130`). |
| `Scene/RenderStaticCache.{h,cpp}`, `Scene/RenderLayers.{h,cpp}` (new), `Scene/UiExtraction.cpp` (`:204-246`), `Scene/UiInteraction.cpp` (`:79-91`), `Renderer/UiPass.{h,cpp}`, `Renderer/TextureViews.{h,cpp}` and `SceneRendererTextureViews.cpp` (new), `Renderer/SceneRenderer.h` (the specification, `:155-160`), `Renderer/SceneRendererQueries.cpp` (`:110`), `Renderer/SceneRendererRecovery.cpp` (after `:80`), `Renderer/RenderPassDeclaration.h` (frozen), `Renderer/ViewportCapture.cpp` (`:61`), `Renderer/EditorOverlay.cpp` (`:332`), `Registration/RenderingRegistration.cpp`, `Project/ProjectSettings.{h,cpp}`, the hosts (`EditorHostThumbnails.cpp:291`, `ViewportPickMethods.cpp:56`, `LightingBake.cpp:82`, `RuntimeApp.cpp`, `ScreenshotMethods.cpp`, `FeatureTestRunner.cpp:1496`), `ThumbnailCache.cpp` (`:184-212`), `CheckCameras` in `ProjectValidator.cpp` | M52 alone | — |
| `Renderer/SceneRenderer.cpp` | **M49** (Prepare) | **M49:** `PrepareViewDraws`' resolved distance (`:984`); `CollectSelectedStaticItems`' call (`:2045`); its four `RenderStats` fill lines after M47's (`:1633-1634`).<br>**M52:** the filter in `PrepareViewDraws` (`:927`), the casters' list (`:2004-2014`) and `casterView`'s mask (`:2021`), the selection, terrain, water, sprite, particle and text records; `RecordPrepareStage`'s end after `PreparePlanarReflections` (`:2112`); `RecordDeformStage` (`:2325`); its fill lines after M49's. (Amended 2026-11-30, M52's W52.2 review:) the texture-view override: `Render`'s frame setup (the override's camera, post and flags read through the frame), the profiler and stage-zone gating for a child, `Create`'s shared setup with the children's creation, `ReleaseTargets`' texture-view slots, `RecordPrepareStage`'s start, and the post passes' reads (GTAO, SSR, HdrPost, Exposure, Tonemap, LdrPost) of the frame's post instead of the snapshot's. |
| `Renderer/SceneRendererStatic.cpp` | **M49** | **M49:** `PrepareStaticSet` (`:114-204`, the foliage cells in one set with the snapshot's); `PrepareStaticCell` (`:206`, the resolved distance at `:282-291`); `AppendStaticViewDraws` (`:467`, the foliage counters, counted after M52's cell skip); `CollectSelectedStaticItems` (`:688`, skipping foliage cells).<br>**M52:** the cell and item tests in `AppendStaticViewDraws` (first in its loops), `PrepareStaticShadows` (`:671-686`). |
| `Renderer/ShadowPass.{h,cpp}` | **M49** (ADR 0060 decision 8) | **M49:** the resolved distance in the static casters' levels (`.cpp:255-264`) and the dynamic casters' (`:660-663`). It does not touch the layout.<br>**M52:** `ShadowCasterView::LayerMask` after `Wind` (`.h:75-79`); the cell test in `PrepareStaticFaces` (`.cpp:729`), before the buckets. |
| `Renderer/SelectionPass.cpp` | **M49** | **M49:** the resolved distance (`:258`).<br>**M52:** the layer test first in `PrepareDraws`' loop (`:250`). |
| `Renderer/ProbeCapture.cpp` (frozen header) | M52 | **M49:** `MakeCaptureSnapshot` keeps `Foliage` (its comment beside M43's, `:366`).<br>**M52:** clears `TextureViews` after the waters (`:393`); every face keeps the source camera's `LayerMask`. |
| `Renderer/Private/SceneRendererState.h` | M49 | Appended in train order: M49's frame foliage range; M52's texture-view slots, and (amended 2026-11-30, M52's W52.2 review) the frame's `TextureViewOverride` and the layer-helper members. |
| `Renderer/GpuResourceCache.{h,cpp}`, `Renderer/MeshLod.{h,cpp}`, `Renderer/RenderFoliage.{h,cpp}` (new) | M49 alone | M52 sets the foliage items' and cells' `LayerMask` in `RenderFoliage.cpp` at its merge (the `LayerMask` rule). |
| `Renderer/RenderStats.{h,cpp}`, `Automation/Methods/StatsMethods.{h,cpp}`, `Editor/Panels/StatsPanel.cpp`, `Scripting/ScriptPerformanceStats.h`, `Session/SessionStatistics.{h,cpp}` (the header amended 2026-11-30, M50's W50.1 review), `Scripting/Bindings/Application.cpp`, `StatsMethodsTests.cpp`, `StatsPanelTests.cpp` | append | M50 (the top level and the readout), then M49, then M52, as "Methods and stats" and "Script API". |
| `Scene/PhysicsSystem*.cpp`, `Scene/PhysicsSystem.h` (frozen), `Scene/Private/PhysicsSystemState.h`, `Scene/PhysicsComposition.{h,cpp}`, `Automation/Methods/PhysicsMethods.cpp` (frozen wire format) | **M49 alone** | **M49:** the synchronization after `SynchronizeVehicles` (`PhysicsSystem.cpp:1572`, `:1694`, `:1894`), the destructor and `FlushDestroyed`; `AppendStateHash`'s early return (`:2798`) and its part after `AppendVehicleHash` (`:2850`); `Scene/PhysicsSystemFoliage.cpp` (new) and `PhysicsSystemQueries.cpp` (the hit's entity); a foliage paragraph after M44's (`PhysicsSystem.h:175-218`) and in the frozen paragraph (`:226-234`); the foliage section after M47's in the state; `PhysicsBodyOrigin::Foliage` (`PhysicsComposition.h:77-83`) with `PhysicsBodyOriginToString` (`.cpp:760-771`) and its registry entry (`PhysicsMethods.cpp:244-249`). `Physics/PhysicsWorld.h` (frozen) only if W49.2's measure needs batch creation, a reviewed change. ADR 0060 decision 8 lists M50 here too: M50's plan changes none of these (its four rows are kept, decided by measurement); one that must is an amendment here. |
| `Asset/AssetType.h`, `Asset/SourceFormats.cpp`, `Asset/MeshData.{h,cpp}`, `Asset/FoliageData.{h,cpp}` (new), `AssetPipeline/Importers/GltfImporter.{h,cpp}`, `AssetPipeline/ImporterRegistry.cpp`, `Asset/AssetLoaderRegistry.cpp`, `Editor/Panels/InspectorPanel.cpp` (beside `:1290`), `Registration/TerrainRegistration.cpp`, `Tests/Data/Fuzz/Targets.json`, `FuzzTests.cpp` | M49 alone | — |
| `EditorCore/Automation/AssetMethods.{h,cpp}`, `AssetMethodsTests.cpp` | append | **M53:** `AssetInfoResult`'s `CookedBytes` and `Font` after `Version` (`.h:84`), over the setup's item 8.<br>**M49:** `AssetCreateType::Foliage` after `Heightfield` (`.h:204`) and its create path. |
| `AssetPipeline/EditorAssetManager.{h,cpp}` | M53 alone | `LoadedArtifact`'s byte count (`.cpp:48-52`, filled at `:1318`, `:1590`) and `GetCookedSize`. |
| `Renderer/TextMeasurement.{h,cpp}`, `Renderer/TextLineBreaks.{h,cpp}` (new), `AssetPipeline/Importers/FontImporter.{h,cpp}`, `Scripting/Bindings/Loc.cpp`, `Vendor/libunibreak/`, `Tests/Data/Unicode/` | M53 alone | — |
| `Automation/Methods/UiMethods.{h,cpp}`, `UiMethodsTests.cpp` | append | **M53:** `Lines` after `PresentationText` (`.h:83`; registered after `.cpp:804-806`) and `UiTreeTextBox`'s lines (`.cpp:242-246`).<br>**M52:** `RawImage` after M53's `Lines`, and the text form's `UiRawImage(...)`. |
| `Scene/Registration/UiRegistration.cpp` | append | **M53:** `UiText.Wrap`'s description (`:247`).<br>**M52:** `UiRawImage` after `UiImage` (`:221-235`) and `UiImage`'s exclusion back. |
| `premake5.lua`, `Engine/premake5.lua`, `Editor/premake5.lua`, `Tests/premake5.lua`, `Scripts/Lib/scripts.py`, `Tests/Data/BuildConfig/` | M53 alone | As "Tooling and documents". |
| `Dependencies.lua`, `Scripts/CheckBuildConfig.py` | **M53** | **M53:** `IncludeDir`, `UseLibunibreak()`, its line in `UseRuntimeDependencies()`; the family and the precise project.<br>**M51:** `UseDetour()`'s define and comment (`Dependencies.lua:517-529`); the Detour family's comment (`CheckBuildConfig.py:169-172`). |
| `Scripts/ModuleRules.json` | M53 alone | Distinct keys. |
| `Scene/Components/BuiltinComponents.h`, `BuiltinComponents.cpp`, `BuiltinComponentsTests.cpp` | append | As "Registries". |
| `Scripting/RegisterBindings.cpp`, `Scripting/Private/BindingRegistration.h` | M50 alone | `RegisterSubScenes` after `RegisterWater`. |
| `EditorCore/Automation/RegisterMethods.cpp`, `Tests/Source/EditorCore/Automation/SceneTargetTests.cpp`, `Tools/MCP/tests/test_schemas.py` | M49 alone | `foliage.edit`. |
| `EditorCore/Project/ProjectValidator.cpp`, `ProjectValidatorTests.cpp` (`:1396-1400`, `:1468-1482`), `MakeValidationFixtures.py`, `Tests/Data/Validation/`, the `validation-codes` page | append | As "Registries" and "Validation fixtures"; `CheckCameras` is M52's. |
| `Tests/Data/Scenes/AllComponents.scene`, `ScriptBindingFuzzTests.cpp`, `SceneSerializerTests.cpp` (the fuzz case) | append | M50, then M49, then M52 (`AllComponents.scene`); M50 alone in the other two. |
| `Tests/Data/Project/AllSettings.eproj`, `Tests/Data/CoverageGaps/Gate8/AllSettings.eproj`, the `ProjectSerializer` seed, FeatureTest's baseline `.eproj` and the demos' `.eproj` | M52 alone | The demos' at the landing, by recorded upgrade. |
| `RenderPassDeclarationTests.cpp`, `SceneRendererTests.cpp` | M52 alone | 52 rows, 91 pipelines. |
| `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `Tests/Automation/test_perf.py` | append | M50, then M51 (the `navigation` part, `Perf.py:742`), then M49, then M52 (the `look` part). (Amended 2026-11-30, M52's W52.3 review:) M49 splits the shared `mean_zone_ms` into `zone_durations_ms(trace, name)`; M52 adds its `category=None` parameter at its merge. M50 adds `import bisect` to the shared imports. |
| FeatureTest `Scaffold/Scaffolds.json` and `Suites.jsonl` | append in train order | `Replays.jsonl` is never touched. |
| `Engine/Source/Engine/Core/BuildId.h` | M52 | 0.10.0. |
| Architecture, the Roadmap, `Docs/Backlog.md`, the skills, AGENTS.md (the lead's lists) | merged by hand | As "Tooling and documents". |
| `Scene/ComponentAccess.{h,cpp}`, `ComponentAccessTests.cpp`, `Scripting/Private/ScriptEngineState.h`, `PlaySessionTests.cpp`, `PlaySession2DTests.cpp`, `ScriptProxyTests.cpp`, `ScriptInstanceLifecycleTests.cpp`, `ScriptApiRegistryTests.cpp` | M50 alone (amended 2026-11-30, M50's W50.1 report) | `ComponentAccess`'s JSON writes keep read-only fields and refuse a change to one (`SubScene`'s state); the script engine's held `OnSubSceneLoaded`/`OnSubSceneUnloaded` event; the phase-order lists' `SubScenes` phase, `SubScene.Load`/`Unload` as writes and the coverage rows. Another phase 9 milestone that needs one of them appends after M50's entries at its merge. |
| `Renderer/SkyLighting.{h,cpp}` (`SkyLightingPass::RecordLuts`: the view's new `SkyViewResources` textures set to their kept state, whole, before their first use), `SkyLightingTests.cpp` | M52 alone (amended 2026-11-30, M52's W52.2: a general bug found through the texture views) | A view's first image-based light projected a black irradiance (SH9 zero) when no timer query preceded it: the first-use transitions went a level at a time out of the undefined layout with no wait. Its regression case is "SkyLighting: a view's first image-based light projects the sky's irradiance with no timer query before it". |
| `EditorCore/Automation/EntityMethods.cpp` (`EntityCreate`: one `JoinParentSubScene(*scene, entity)` after the creation, and its `Engine/Scene/SubScenes.h` include), `EditorCore/Automation/ViewportPickMethods.cpp` (the pick path after the scene's own hit: the world context's scenes at their placements, the nearest kept; the method's and result's descriptions), `EditorCore/Viewport/WorldContextPlan.{h,cpp}` (new) | M50, in those regions (amended 2026-11-30, M50's W50.2 part 2 review) | An automation edit in play joins its parent's island; `viewport.pick` reports what a click selects under the world context. `ViewportPickMethods.cpp` stays M52's otherwise (its request line, `:56`). The new cases go in M50's own test files. |
| `Scripting/Private/ScriptEngineState.cpp` (`FindSceneEntities`'s name and tag index rebuild, `:176-190`), `Scene/PhysicsSystem.cpp` (`RecordHierarchy`, `:611`; `Rebuild`'s `ComposePhysicsBodies`, `:1465`), `Scene/RenderStaticCache.cpp` (the structure-revision order check, `:263-271`) | M50: one `ENGINE_PROFILE_SCOPE` line each and the `Engine/Core/Profiler.h` include in its sorted place, nothing else (amended 2026-11-30, M50's W50.3: decision 3N's shares of the activation tick) | Zones `ScriptEngine::RebuildSceneLookup`, `PhysicsSystem::RecordHierarchy`, `PhysicsSystem::Compose` and `RenderStaticCache::CheckOrder`, compiled out in Dist and kept for M65 to measure again. The files stay their owners' (M49's `PhysicsSystem.cpp`, M52's `RenderStaticCache.cpp`); a later lander keeps M50's zone line at its merge. |
| `Renderer/TerrainPass.cpp`, `Renderer/WaterPass.cpp` (the layer test of each terrain and water item, first in its loop), `Session/PlaySession.cpp` (`ExtractUiFrame`'s World-canvas pointer ray, `:1569`: the project's render layers as its last argument) | M52 alone, in those regions (amended 2026-11-30, M52's W52.2) | The terrain and water draws are filtered where they are prepared; the pointer skips a World canvas the primary camera's layers leave out (the lead's W52.1 decision). `PlaySession.cpp` stays M50's otherwise. |
| `Scene/RenderAnnotations.{h,cpp}` | M52 alone (amended 2026-11-30, M52's W52.1 review) | `EvaluateRenderSceneValidation` takes the project's render-layer list and extracts with it, as `CheckRenderScene` passes it from the project's settings: an empty list would turn a layered scene's static cache to a full pass and back at every `project.validate`. |
| `Scripting/Bindings/Physics.cpp`, `PhysicsWorld.{h,cpp}` (but as M49's row says), `Physics2DWorld.h`, the pak format, `Migrations`, `Lint.py`, `Scene.slang`, `Shadow.slang`, `Terrain.slang`, `ForwardPipelines.{h,cpp}`, `RenderPrepare.{h,cpp}` | none | No phase 9 milestone changes them. A milestone that must change one takes an amendment here on main first. |

### The merge train, the landing and the gate

1. **The landing branch.** `landing/phase9` is cut from main after the setup (ADR 0067) and phase 9's documents commit (this ledger, the five ADRs, the Roadmap's M49 to M53, the approvals row and ADR 0060's decision 5 and 6 amendments). M53 merges into it first.
2. **M50, then M51.** M51, the later of the two, adds the world bake's sub-scene islands in `NavigationBakeInput.cpp` at its merge (W51.4, an adaptation commit of about 0.5 session, with its case "NavigationBakeInput: a world's bake gathers each SubScene anchor's island under it, and an island's edit makes the world's mesh stale" and its `test_navigation.py` case), runs the navigation unit cases, `Scaffold.py` and `--check` (its rebaked `Navigation.navmesh` and re-recorded `Navigation.replay`) and the determinism suite.
3. **M49.** Its foliage colliders append on M51's tiled bake; its foliage joins M50's context extraction (an adaptation commit). It runs the physics unit cases, the filtered gpu and golden cases of the static path (every golden but `Foliage` byte-identical) and the determinism suite.
4. **M52, last.** At its merge (adaptation commits, reviewed in the merge review): the `LayerMask` rule on M49's `FoliageItem` and foliage cells, with "Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances"; the filter over M49's draws in the shared functions; M50's context extraction and `EditorHostViewports::Extract` with the layer list; `rawImage` after M53's `lines`. Then the last lander's duties on the merged tree:
   - `EngineVersionString` 0.10.0, and FeatureTest regenerated with `Scaffold.py`, which re-records every replay at 0.10.0 with its hash kept;
   - the demos' recorded upgrades for the `RenderLayers` section: the Release editor's `Editor --headless --renderer none --project <P> --upgrade` for RollingBall, Tetris, Breakout and NativeTest, transcribed in each `Automation/BuildLog.jsonl` and `Provenance.json`, then `AuditProvenance.py --files disk` on each. M49's cooked mesh 4 and M53's FontImporter 6 need no demo upgrade (no demo holds a glTF or a font); FeatureTest's glTF and font `.meta`s are `Scaffold.py`'s;
   - the six editor-UI goldens rendered on the merged tree: the two new Stats panel rows ("Foliage", "Texture views") may reach `EditorDesignSupporting1600x900`; a changed image is regenerated and reviewed with the golden-images skill, never merged as a file;
   - the games suite's upgrade dry run, then the references.
5. **Each lander** regenerates the references and FeatureTest on its merged tree, and runs the targeted suites its merge touched (ADR 0051): M50 the session and scripting unit cases and the determinism suite; M53 the text and font cases, the filtered UI goldens and `CheckBuildConfig.py`; M51 `CheckBuildConfig.py` after its define.
6. **The gate.** The merge review first, its findings fixed, then one `CI.py --require-clang-cl` on the merged tree (ADR 0060 decision 7). The Debug gpu stage's bound (3,600 s per cap since `fcdfddd2`) holds phase 9's about 20 new gpu cases at phase 8's 4.5 s each (about 2,810 s of the 3,600 s at Vulkan 1.4). Main fast-forwards only after the gate is green; main is then pushed, the briefs' outcomes go to the Skerries session through the product owner, and the work pauses for the owner's go-ahead.
7. **Hardening** waits for phase 12. Phase 9 adds one fuzz target (54 of the bound's 56), nine FeatureTest scenes as soak subjects, and unit cases to the sharded ASan run.
8. **The games after phase 9** (ADR 0060 decision 6), in their own sessions through the product owner: World Tree and Skerries take the `RenderLayers` upgrade, the font `.meta`s, the re-cook of their glTFs (cooked mesh 4) and, if they want tiles, the navmesh rebake (which moves their navigation replays).
9. **Machine limits:** five milestones, one builder each; the machine-wide locks (one uncapped build or two capped, one GPU run, one gate); the game sessions in `D:\Engine` share the GPU lock while their rendering editors run. FeatureTest work uses `Scaffold.py`'s own editors and the demos' upgrades `Editor --upgrade`. No milestone touches `Projects/WorldTree` or `Projects/Skerries`.

## Phase 10 reservation ledger

Phase 10's ledger (decision 8; ADR 0028 decision 17's form, as the phase 8 and 9 ledgers above), read at main `8338a426` (engine 0.10.0, phase 9's merged totals, with ADR 0073's text), every value cited `path:line`. It was compiled from the five milestone drafts and a cross-check of them against each other and the code (`bin/Reviews/P10/adr/phase10-crosscheck.md`, 23 findings, each applied to the milestone ADRs 0074 to 0078 before this commit). The lead's decisions taken in: the train order below, M57's GltfImporter 6, M58's four masked pipelines, M55's boarding of a floating raft by its float capacity, the IdSeed blocks by milestone number, and finding 12: the scene and prefab importers stay at version 1.
- **Train order: M55, M56, M57, M58, M54.** In every shared list a later lander appends after the earlier ones and never reorders them. The batch lands only once all five are done, so the order costs no waiting; it is fixed by the adaptations each later lander owes:
  1. **M55 first.** Decision 2 gave M54 and M55 the readiness order before this ledger amended it, and M55 is ready first (~4 to 4.5 sessions against M54's ~12 to 13). It owns `Scene/PhysicsSystemCharacters.cpp` for the phase (the phase 8 ledger, `0060:615`) and the character files below, so M54's physics appends (the ground layer, `groundSurface`, the layer surfaces, a second `CharacterController` method) follow its hunks, as an owner lands first (decision 8). Its three re-recorded replays are on the tree before M54 and M57 re-record theirs.
  2. **M56 second.** "Any" (decision 2) and independent: no other milestone rewrites a function of its. Its mix hand-over and M57's creation-order move are both in `PlaySession::State::ConsumeRequests` (`:1177`), in disjoint regions. Its one build change (verblib's translation unit in `Vendor/miniaudio/premake5.lua`, the miniaudio vendor-cache entry recompiled once) lands early, and its `PlaySession.cpp` mix hand-over hunks (`:1251`, `:1287-1291`) land before M57 moves the transition's animation creation beside them (`:1204` after `:1214`).
  3. **M57 third.** After M55, so the later of the two, M57, adds the seated driver's lap to its own `AnimationIk` suite and the `Ground.Weight` step to M55's seating recipe at its merge (ADR 0077 decision 3K, ~0.25 session, budgeted there).
  4. **M58 fourth.** "Any". Its four masked pipelines (91 to 95) land before M54's four, so M54 sets the totals to 99 once; its golden, replay and suite are on the tree for M54's filtered golden and determinism runs.
  5. **M54 last.** The longest milestone (~12 sessions, +1 at risk, +0.5 at the landing: the phase's length). Its physics appends follow M55's, its pipeline totals M58's, and `Foliage.replay` (Terrain 2 over M55's `RideGround`) is recorded once on the merged tree. As the last lander it sets `EngineVersionString` to 0.11.0, regenerates FeatureTest, and makes the demos' recorded upgrade, its own duty anyway: RollingBall's Terrain 2 and its three level replays, recorded once at 0.11.0 on the final tree.
- **A swap** needs an amendment here; the rules that depend on the order are written for both orders: the seated lap is the later of M55 and M57's; the later of M54 and M55 appends its physics members after the other's; the later of M54 and M58 sets the pipeline totals to 99; the last lander takes the version, the regeneration and the demos' upgrades.
- **The rule:** where a milestone's ADR and this ledger differ, the ledger is the rule, and a deviation needs an amendment here on main.
- **Phase 10's setup** (`Docs/Decisions/0073-phase-10-setup-follow-ups.md`, three builders, in progress at this ledger's reading) lands before the fork. It takes no allocation below: no component, code, section, method, stats field, pass, pipeline, format version or IdSeed, and the version stays 0.10.0 (its decision 4). It does move lines in files phase 10 edits, and the regions below are the rule (each builder re-reads their line numbers on the fork base):
  - `p10s-perf`: `Scripts/Perf.py`, `Scripts/Lib/perf.py` and `Tests/Automation/test_perf.py` (the capture's format 2; every GPU metric sampled through `gpu_metric` with a fixed-cost reference row, `GPU_REFERENCE_PASS` Bloom, a slow-state sample dropped; CPU metrics through `cpu_metric`, `look_metric`'s new name) and two Architecture lines. M54's, M56's, M57's and M58's metrics build on that API (cross-check finding 16).
  - `p10s-stars`: `Sky.slang`, `SkyComponent.h`'s comment, `SkyLightingTests.cpp`, game-building `look.md` (M58 edits its "Minimaps and monitors") and the `SkyDay` golden, re-baselined: phase 10's byte-identity baseline is the setup's tree.
  - `p10s-firstuse`: `SkyLighting.cpp`, `EnvironmentBaker`, `BloomPass`, `DepthPyramidPass`, `PlanarReflectionPass`, their tests and a new test support unit (`Tests/Source/Support/TextureFirstUseRecorder.{h,cpp}`). No phase 10 milestone changes them; M54's new textures are whole single-level uploads, so the first-use rule needs nothing of them.

### Format versions

| Format or version | Today (`8338a426`) | Owner | Reserved, and after phase 10 |
|---|---|---|---|
| Heightfield `HeightfieldData::FormatVersion`, `HeightfieldImporter::Version` | 1 (`Engine/Source/Engine/Asset/HeightfieldData.h:49`), 1 (`AssetPipeline/Importers/HeightfieldImporter.h:45`) | M54 | **Heightfield 2:** version 1's payload, then a uint32 count of hole samples and, when not 0, the `Resolution`² hole bits row-major. The "EHFD" source is written as version 1 when no sample is a hole, so every committed `.heightfield`, its `.meta` and `asset.create`'s output stay byte-identical, and the reader takes 1 and 2; the cooked payload is always 2 (one reader; the caches rebuild each artifact once, `Asset/CookedFormat.h:24-28`). Importer **1**. The `HeightfieldData` fuzz case's seeds gain version 2 payloads and sources with holes. |
| `Terrain` component | version 1 (`Scene/Registration/TerrainRegistration.cpp:110`); `MaxTerrainLayers` 4 (`Scene/Components/TerrainComponent.h:16`) | M54 | **Terrain 2**, `MigrateTerrainV1` writing `CastShadows` false (as `MigratePointLightV1`); `Scene/Migrations.cpp` gives an AddComponent override's Terrain the same. Format golden `Tests/Data/Formats/Scene/TerrainV1.scene` and `.upgraded.scene`; `COMPONENT_VERSIONS` +`"Terrain": 2`. `MaxTerrainLayers` 8. RollingBall's three scenes take it by recorded upgrade at the landing. |
| `GltfImporter::Version` | 5 (`AssetPipeline/Importers/GltfImporter.h:243`; `GltfImporterTests.cpp:1641`) | M57 | **6** (decided by the lead): a rigged model's cooked prefab writes its Animator with every field (`GltfImporter.cpp:3632`), so `AnimatorLayer.Additive` changes its bytes at an unchanged payload version (`Asset/CookedFormat.h:24-28`). FeatureTest's 21 glTF `.meta`s are rewritten by `Scaffold.py` and its replays' start fingerprints name the new cooked hashes; the validation fixtures' 7 glTF `.meta`s stay at importer version 1 (non-canonical on purpose); no demo holds a glTF. |
| `SceneImporter::Version`, `PrefabImporter::Version` | 1 (`SceneImporter.h:23`), 1 (`PrefabImporter.h:21`); both cook canonically at the current component versions (`SceneImporter.cpp:44-45`, `PrefabImporter.cpp:31-32`) | none | **1**, unchanged (the lead's decision on cross-check finding 12): as for every field added since M23, a cached scene or prefab artifact written before Terrain 2, `RideGround` or `Additive` loads, through the migration and the fields' defaults, to the same scene; no tracked `.prefab` holds a Terrain, CharacterController or Animator. |
| Existing components | today's versions | none | Unchanged: `CharacterController` stays 1 with `RideGround` (M55, M19's precedent), `Animator` stays 1 with `AnimatorLayer.Additive` (M57); `AudioSource`, `UiRect` and `TerrainCollider` take no field. `AudioGroup` gains `Ambience` (value 3, appended, written by name; M56). |
| New components | — | M56, M57, M58 | Each at version 1: `AudioSourceEffects`, `AudioReverbZone` (M56); `AnimatorIk` (M57); `UiRotation`, `UiMask` (M58). |
| Entity document, replay, graph, project file, pak, `GameManifestBuildVersion`, `NativeApiVersion`, protocol; cooked mesh, Material, navmesh, `.foliage`, FontImporter, irradiance volume, `ProjectSerializer` | 1, 5, 2, 1, 2, 2, 1, {1,0}; as phase 9 left them | none | Unchanged. No settings section is added, so no `.eproj` moves. |
| `EngineVersionString` | 0.10.0 (`Engine/Source/Engine/Core/BuildId.h:41`) | **M54, the last lander** | **0.11.0** at M54's merge into `landing/phase10`, with FeatureTest regenerated by `Scaffold.py` on the merged tree (every replay re-recorded at 0.11.0; the moved hashes as "FeatureTest" below). No other lander bumps it. The demos' committed replays keep the versions they were recorded with, but RollingBall's three, re-recorded at the landing. |

### Allocations

#### Registries

| Allocation | Today (`8338a426`) | Phase 10, in train order | After phase 10 |
|---|---|---|---|
| ADR numbers | 0073, phase 10's setup, the last record | Milestone order, not train order: M54 0074, M55 0075, M56 0076, M57 0077, M58 0078, each amended per wave | A record outside the milestones takes 0079 on. |
| Component categories (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:909-911`) | 20 | none | 20 |
| Components (`BuiltinComponents::Size`, `BuiltinComponentsTests.cpp:54`) | 80. Audio ends with `AudioListener` (`Scene/Components/BuiltinComponents.h:113`); Ui holds `UiRect` second (`:125`); Animation ends with `BoneAttachment` (`:131`) | All mid-list:<br>M55: none (`CharacterController.RideGround`, Bool false, after `InheritGroundVelocity`, `Registration/PhysicsRegistration.cpp:141-143`).<br>M56: `AudioSourceEffects`, `AudioReverbZone` after `AudioListener` (`Registration/AudioRegistration.cpp`, after `:70-74`).<br>M57: `AnimatorIk` after `BoneAttachment` (`Registration/AnimationRegistration.cpp`, after `:122-138`); `AnimatorLayer.Additive` after `Loop` (`AnimatorComponent.h:36`; `AnimationRegistration.cpp:98`).<br>M58: `UiRotation`, `UiMask` after `UiRect` (`Registration/UiRegistration.cpp`, after `:215-238`).<br>M54: none (Terrain 2's fields: `SplatMap2`, `CastShadows`, `ShadowLodOffset`, `TriplanarSlope`; `TerrainLayer`'s `Triplanar`, `Surface`, `Friction`, `Restitution`). | **85.** The `static_assert` and the expected name list take each in train order (80, 82, 83, 85, 85). |
| Registry enums and structs | `AudioGroup` {Music, Sfx, Ui} (`Audio/AudioTypes.h:48-56`; `AudioRegistration.cpp:42-45`); `TerrainTool` {Raise, Lower, Smooth, Flatten, Paint} (`EditorCore/Terrain/TerrainEditing.h:52-59`) | M56: `AudioGroup::Ambience` (appended; `AudioGroupCount` 4), `AudioZoneShape` {Box, Sphere}, `AudioReverbPreset` {Custom, OpenAir, Cave, Hall, Room, Underwater}.<br>M57: structs `AnimatorIkLimb`, `AnimatorIkLookAt`, `AnimatorIkGround`; two engine-written read-only stored fields (`PelvisOffset`, `LookDirection`, M50's mechanism).<br>M58: `UiMaskShape` {Rectangle, Ellipse, Image}.<br>M54: `TerrainTool::Hole`, `Fill`, appended (a method parameter). | Gate 1b: `Ambience`, `AudioZoneShape`'s two, `AudioReverbPreset`'s six, `UiMaskShape`'s three. `TerrainTool` is a method parameter, as `FoliageTool`. |
| Validation codes (`EditorCore/Project/ProjectValidator.cpp:128-281` `ValidatorCodes`, the last `RenderLayerUnknownCode` `:280`; `ValidatorCodeInfos`, the last `:650-653`; `:668` static_assert) | 93, the last `RENDER_LAYER_UNKNOWN` | Appended to both tables in this order, none fixable:<br>M55, M56: none.<br>M57: `ANIMATION_IK_INVALID` (Warning).<br>M58: `UI_MASK_INVALID` (Warning).<br>M54: `TERRAIN_LAYER_UNWEIGHTED`, `TERRAIN_SURFACE_UNUSED` (Warnings). `TERRAIN_SPLAT_NOT_RAW` (`Scene/TerrainValidation.h:28`) also covers `SplatMap2`. | **97,** the last `TERRAIN_SURFACE_UNUSED`. |
| Validation code arrays (`Tests/Source/EditorCore/Project/ProjectValidatorTests.cpp:1400-1405`'s count line; `:1494-1499`'s order chain) | `60 + ... + FoliageDiagnosticCodes.size() + CameraTargetDiagnosticCodes.size()`; `codes.back()` is `RenderLayerUnknownCode` (`:1499`) | Each in an array of its own milestone's header:<br>M57: `AnimatorIkDiagnosticCodes` (1), `Scene/AnimatorIk.h`.<br>M58: `UiMaskDiagnosticCodes` (1), `Scene/UiMaskValidation.h`.<br>M54: `TerrainLayerDiagnosticCodes` (2), `Scene/TerrainValidation.h` (whose existing terrain codes the 60 counts). | The count line gains `+ AnimatorIkDiagnosticCodes.size() + UiMaskDiagnosticCodes.size() + TerrainLayerDiagnosticCodes.size()`. The chain runs from `RenderLayerUnknownCode` through the four, and `codes.back()` is `TerrainSurfaceUnusedCode`. |
| Validation checks (`ProjectValidator.cpp:2029-2057` `CheckScene`) | `CheckAnimation` (`:2037`, body `:1453`, `FindBoneAttachmentIssues` `:1459`); `CheckTerrain` (`:2042`, body `:1513`); `CheckCameraTargets` (`:2055`) last before `CheckRenderScene` | M57: `FindAnimatorIkIssues` inside `CheckAnimation`, after `FindBoneAttachmentIssues`, with the project's physics layers.<br>M58: `CheckUiMasks` after `CheckCameraTargets`, the only new call.<br>M54: inside `FindTerrainSceneIssues`, so `CheckTerrain` calls nothing new. `ImportDiagnosticCodes` (`:676`) is unchanged. | One new call; none reorders another. |
| `SCENE_DUPLICATE_UNIQUE_COMPONENT` | the six `UniquePerScene` components | none: no phase 10 component is unique per scene (M56's zones blend, several to a scene) | unchanged |
| Settings sections (`Project/ProjectSettings.h:315`) | 13, `RenderLayers` last | none | 13 |
| `AssetType`, built-in handles | `Foliage` 20; textures 0x0181 to 0x018e | none | unchanged |
| `PlaySessionPhase` (`Session/PlaySession.h:76-142`) | 31 | none (M57's IK is a pass inside 4c AnimationSystem; M55's ride inside PostStep; M56's reverb inside the frame's AudioUpdate) | 31 |
| Specifications | `AnimationSystemSpecification` ends with `Assets` (`Scene/AnimationSystem.h:113-121`) | M57: `const PhysicsSystem* Physics` after `Assets` (a documented back-reference) | — |
| State-hash blocks | Scene, tick, Random, id draws, physics (bodies and characters in canonical order, `Scene/PhysicsSystem.cpp:2864-2868` the character part; then the joint, vehicle and foliage parts), native, physics2d, ui, save data, world pause, locale | M55: each character's part appends its `AirMomentum` (3 floats) after its sleeping byte, for every character, one layout; `RideBody` is derived, not hashed.<br>M57: none new (`PelvisOffset`, `LookDirection` are scene data in the scene block).<br>M54, M56, M58: none (audio is unhashed; masks and turns are scene data; `DragOrigin` stays in canvas pixels, so the `ui` block keeps its form). | No new block. The character part ends with `AirMomentum`. |

#### Script API

| Allocation | Today (`8338a426`) | Phase 10, in train order | After phase 10 |
|---|---|---|---|
| Namespaces (`Resources/Scripting/Engine.d.luau`) | 22 | none | 22 |
| `RegisterBindings.cpp` (`:69`, `RegisterSubScenes` last) | — | none: every binding goes in a registered file (`Bindings/Physics.cpp`, `Audio.cpp`, `Test.cpp`, `Components.cpp`, `Animation.cpp`, `Terrain.cpp`, `Vehicles.cpp`, `Ui.cpp`) | unchanged |
| Proxy types (generated) | one per script-visible component | M56 `AudioSourceEffects`, `AudioReverbZone`; M57 `AnimatorIk`; M58 `UiRotation`, `UiMask` | +5, each with its generated `Entity.<Name>` shortcut |
| Proxy methods and arguments | `CharacterController` 8 methods (`Scripting/Bindings/Components.cpp:535-561`); `AudioSource` 5 (`:562-567`, `Play` `:563`); `Animator` 4 (`Bindings/Animation.cpp:224-243`) | M55: `CharacterController:GetRideBody() -> Entity?` after `GetSqueezingBody` (`:558-561`).<br>M56: `AudioSource:Play(offset: number?)`.<br>M57: `Animator:GetJointNames()`, `AnimatorIk:SetLimbTarget`, `SetLimbWeight`, `SetLookAt` (in `RegisterAnimation`).<br>M54: `CharacterController:GetGroundSurface()` after `GetGroundCollider` (`:549-552`), `Terrain:SampleLayer(position)` (`Bindings/Terrain.cpp`), `VehicleWheel:GetContactSurface()` (`Bindings/Vehicles.cpp`). | +8 methods: `CharacterController` **10**, `Animator` 5; one optional argument |
| Namespace functions and aliases | `Physics` 12 (`Bindings/Physics.cpp:227-243`, `SampleWater` from `Bindings/Water.cpp`); `Audio` 6 (`Engine.d.luau:2386-2400`); `Test` 30 (`Tests/Source/Engine/Scripting/Bindings/TestTests.cpp:900`, `GetMusic` `Bindings/Test.cpp:772`); `SurfaceInfo` `{Friction, Restitution, SurfaceVelocity}` (`Physics.cpp:223`; `Engine.d.luau:354`); `AudioGroup` alias (`Engine.d.luau:27`) | M55: `Physics.OverlapCapsule(base, height, radius, rotation?, layerMask?)` after `OverlapBox` (`:231`).<br>M56: `Audio.SetGroupFilter`, `GetGroupFilter`, `SetGroupSend`, `GetGroupSend` after `GetGroupVolume`; `Test.GetAudioSource`, `Test.GetReverb` after `GetMusic`; aliases `AudioFilterOptions`, `AudioFilter`, `TestAudioSource`, `TestReverb`; `AudioGroup` gains `"Ambience"`.<br>M57: the `Layers` struct type gains `Additive`.<br>M54: `Physics.GetSurface(collider, point?)`; `SurfaceInfo` appends `Layer: number?`, `Name: string?`. | `Physics` 13, `Audio` 10, `Test` 32; +4 aliases |
| Behaviour callbacks and reserved names (`Asset/ScriptData.cpp:64-77`) | 30 | none | 30 |
| `IScriptHost` (`Scripting/ScriptHost.h:265`, `RequestSubScene` last), `IScriptTestHost` (`ScriptTestHost.h:114`) | — | none. M56 rewords the world pause's comment (`ScriptHost.h:40`, text only). | unchanged |
| `PerformanceStats` (`Scripting/ScriptPerformanceStats.h:85`) | 39 | none | 39 |
| Frozen availability lists | `TestBindings: every registered member has its frozen availability and mutation metadata` (`TestTests.cpp:900`, 30 names); `ScriptProxyTests.cpp`'s read and write lists (`:283` `GetSqueezingBody`) | M56 `Test`'s two (32); each lander's proxy members appended in train order | — |

#### Methods and stats

| Allocation | Today (`8338a426`) | Phase 10, in train order | After phase 10 |
|---|---|---|---|
| Automation methods (`Docs/Reference/Methods.json`; Architecture §13.5 "(129)", `Docs/Architecture.md:1998`) | 129 | none | **129** |
| MCP tools (`Tools/MCP/catalog.json`; `PROXIED_TOOLS`, `Tools/MCP/tests/test_schemas.py:29-53`) | 87 | none | **87** |
| Result and param fields | `physics.bodyInfo` ends `..., buoyancy, lastMove, tick` (`Automation/Methods/PhysicsMethods.h:86-94`); the wheels' report ends with `lateralSlip` (`:153`); `audio.stats` (`AudioMethods.h`, M12's frozen wire format); `ui.tree`'s `UiTreeEntry` ends with `RawImage` (`UiMethods.h:103`; `UiMethods.cpp:878`); `terrain.edit`'s `layer` 0 to 3 (`EditorCore/Automation/TerrainMethods.cpp:225`) | `physics.bodyInfo` (M11's frozen wire format, appended, all before `tick`): M55's `rideBody` (an `EntitySummary`) and `airMomentum` (m/s), then M54's `groundSurface` (`{layer, name}` or null, a Variant).<br>`physics.vehicleInfo`'s wheels: M54's `surface` after `lateralSlip`.<br>`audio.stats`: M56's `lowPass`, `highPass`, `send` on each group (four), `lowPass`, `highPass`, `send`, `startFrame` on each voice, and `effectResets`, `reverb {roomSize, damping, width, wet, zones [{entity, weight}]}` on the result.<br>`ui.tree`: M58's `rotation`, `corners`, `mask` after `rawImage`, and the outline's `UiRotation(<angle>)`, `UiMask(<shape>[, hidden])`.<br>`terrain.edit` (M26's frozen wire format): M54's `tool` `Hole` and `Fill`, `layer` 0 to 7, the result's `splatMap2` and `createdSplatMap2`.<br>`WorldPauseSounds`' descriptions (`PlayMethods.cpp:511`, `:588`; `Bindings/Time.cpp:131`): M56's "the Sfx and Ambience groups'", identical in all three. | — |
| `stats.get` top level (`StatsGetResult`, `StatsMethods.h:122-162`) | 23 | none | 23 |
| `stats.get` view summary (`StatsViewSummary`, `:40-120`) | 51 | M54: `terrainChunks`, `terrainShadowChunks`, `terrainShadowDraws` | **54** |
| `RenderStats` (`Renderer/RenderStats.h:146-149`, `TextureViewCameras` last) | — | M54: `TerrainChunks`, `TerrainShadowChunks`, `TerrainShadowDraws`, filled after M52's lines (`Renderer/SceneRenderer.cpp:1680-1682`). `ShadowDraws` keeps counting the three mesh rows (`:1683-1685`). | +3 fields |
| Stats panel rows (`Editor/Panels/StatsPanel.cpp:197-201`) | phase 9's rows end with "Texture views" (`:200-201`), the shadow rows following | "Terrain" (M54) after "Texture views" | +1 row. The last lander renders the six editor-UI goldens on the merged tree. |
| Pass stats rows (`Tests/Source/Engine/Renderer/RenderPassDeclarationTests.cpp:130`) | 52 | M54: `TerrainShadows` after `PointShadows` | **53** |

#### Data and formats

| Allocation | Today (`8338a426`) | Phase 10, in train order | After phase 10 |
|---|---|---|---|
| Goldens (`Tests/Golden/nvidia-62x/`) | 66: 60 scene goldens and the six editor-UI images | The setup re-baselines `SkyDay` before the fork, so phase 10's byte-identity baseline is the setup's tree.<br>M58: `UiRotationMasks` (`GoldenUiRotationMasks.jsonl`).<br>M54: `TerrainShadows`, `TerrainHoles`, `TerrainLayers` (three golden scaffolds); `GoldenFoliage.jsonl` (4603) sets its terrain's `CastShadows` false (its sun casts; `GoldenTerrain`'s does not), so `Foliage` stays byte-identical.<br>M55, M56, M57: none. | **70.** Every other golden byte-identical, the six editor-UI images included unless the "Terrain" Stats row reaches `EditorDesignSupporting1600x900` (rendered and reviewed at the landing); a drift is a bug, never a golden update. The golden-images skill's scene list takes `UiRotationMasks`, then M54's three. |
| Perf metrics (`Scripts/Lib/perf.py:65-69` `BUDGETS`; `Scripts/Perf.py:191` `CAPTURE_PARTS`) | 16 budgets, 24 metrics; 9 parts, `foliage` last | Over the setup's sampling (GPU metrics through `gpu_metric` with the Bloom reference row; CPU ones through `cpu_metric`):<br>M56: `audio/Voices64/pullMs` (no budget, the baseline) and `audio/Effects64/pullCostMs` 0.5 (CPU; each pull with the effects less the baseline's median, in `fog/Fog/gpuCostMs`'s cost form; amended 2026-12-01, M56's W56.3: the pull of 64 voices alone measured 0.548 ms, above a 0.5 ms budget on the whole pull), in a new part `audio`.<br>M57: `animation/Characters100/tickMs` (no budget) and `animation/IkCharacters100/tickMs` 2.0 (CPU), in a new part `animation`.<br>M58: `ui/RoundMinimap/gpuMs` 0.1, in `look` (M52's Minimap scene).<br>M54: `terrain/Shadows/gpuMs` 0.5 and `terrain/Layers8/gpuCostMs` 0.3 (a cost metric in `fog/Fog/gpuCostMs`'s baseline form), in a new part `terrain`; its generated `Terrain1025.scene` renders the reference row.<br>Every budget UNVERIFIED until measured on `nvidia-62x`. | **21 budgets and 31 metrics,** all warning-only. `CAPTURE_PARTS` gains `audio`, `animation`, `terrain` (12 parts). `BUDGETS` and its comment take the five budgets in train order; `test_perf.py` gains each milestone's cases. |
| Fuzz targets (`Tests/Data/Fuzz/Targets.json`) | 54 | none. Seeds extended: M54 `HeightfieldData` (version 2 payloads, sources with holes); `SceneSerializer` through `Tests/Data/Scenes/AllComponents.scene` (`SceneSerializerTests.cpp:376`), which gains M55's `"RideGround": true` (`:354`), M56's two components, M57's additive layer and `AnimatorIk`, M58's two components and M54's Terrain 2 (its header's `"Terrain": 2`); "Bindings: 10,000 seeded play-session calls ..." (`ScriptBindingFuzzTests.cpp:317`) gains families for M55's `OverlapCapsule` and `GetRideBody` (beside `OverlapBox`'s, `:82`), M56's six functions and `Play`'s offset, M57's four methods and M54's `GetSurface` point, `SampleLayer`, `GetGroundSurface` and `GetContactSurface` (cross-check finding 13). | **54,** within the hardening bound's 56 (`Tests/Automation/test_hardening.py:343-346`). The changed heightfield reader's 1,000,000-iteration run waits for phase 12's hardened gate (ADR 0060 decision 7). |
| Vendored libraries (`Vendor/`; `Scripts/ModuleRules.json` `ThirdParty`; `PRECISE_VENDOR_PROJECTS`; `Tests/Data/BuildConfig/`) | 27 tracked directories; 26 `ThirdParty` entries; 23 fixtures | M56: verblib (approved, decision 5; `Docs/Decisions/0001-approvals.md:35`) inside `Vendor/miniaudio`: upstream's `extras/nodes/ma_reverb_node/verblib.h` at the pinned miniaudio commit `9634bedb` (`Vendor/miniaudio/VENDOR.md:7`), byte-identical, its SHA-256 and size in `VENDOR.md`; a local `verblib_implementation.c` in `Vendor/miniaudio/premake5.lua`'s `files`; no define (if the header lets one size it, the miniaudio family, `Scripts/CheckBuildConfig.py:131`, names it); the notices' miniaudio row covers its licence. | 27, 26 and 23: no directory, `ThirdParty` entry or fixture added |
| Fixture generators (`Tests/Data/Generate/`, run by `Scripts/Lib/scripts.py:178`) | 12 | none new: M57's `IkRig.gltf` in `MakeGltfFixtures.py`; M58's `MaskShape.png` in `MakeTextureFixtures.py`; the four validation blocks in `MakeValidationFixtures.py` | 12 |

#### FeatureTest

| Allocation | Today (`8338a426`) | Phase 10, in train order | After phase 10 |
|---|---|---|---|
| IdSeed blocks (`Projects/FeatureTest/Scaffold/Scaffolds.json`) | 128 scaffolds; the highest seed 5001 (`FontsFromText.jsonl`), then `Suites.jsonl` (1515) and `Replays.jsonl` (1516); none in 5100 to 5599 | In milestone order: M54 5100-5199, M55 5200-5299, M56 5300-5399, M57 5400-5499, M58 5500-5599, all free. A scaffold's list position follows the train order, its seed its milestone's block. | Taken: 5101-5105, 5201-5202, 5301, 5401-5402, 5501-5503; the highest 5503. T-SEEDGUARD refuses a duplicate. |
| Scaffolds | 128 | Listed after main's in train order, all before `Suites.jsonl` and `Replays.jsonl`:<br>M55: `Riding.jsonl` 5201, `RidingReplay.jsonl` 5202.<br>M56: `AudioEffects.jsonl` 5301.<br>M57: `AnimationIk.jsonl` 5401 (the seated lap added at M57's merge, "The merge train" step 4), `AnimationIkReplay.jsonl` 5402.<br>M58: `UiRotationMasks.jsonl` 5501, `UiRotationMasksReplay.jsonl` 5502, `GoldenUiRotationMasks.jsonl` 5503 (golden).<br>M54: `TerrainIslands.jsonl` 5101, `TerrainIslandsReplay.jsonl` 5102, `GoldenTerrainShadows.jsonl` 5103, `GoldenTerrainHoles.jsonl` 5104, `GoldenTerrainLayers.jsonl` 5105 (golden); in place `GoldenFoliage.jsonl` (4603) and `TerrainReplays.jsonl` (2412).<br>Every golden scaffold is `Renderer` none and writes only below its `GoldenDirectories`. | **141;** the highest seed is 5503. |
| Suites (`FeatureTest.eproj` `Testing.Suites`, one `Suites.jsonl` patch line unioned by hand) | 131 | `Riding` (M55), `AudioEffects` (M56), `AnimationIk` (M57), `UiRotationMasks` (M58), `TerrainIslands` (M54), each in the Editor, Release and Dist modes; after its milestone's suite, each replay's recording suite (Editor only): `Record.Riding`, `Record.AnimationIk`, `Record.UiRotationMasks`, `Record.TerrainIslands`. M55 extends `Api/CharacterController.test.luau` and `Api/Physics.test.luau` in place. | **140.** The landing counts the merged tree. |
| Replays (`Assets/Tests/Replays/*.replay`) | 35 | New, each recorded by its own milestone's scaffold, never in `Replays.jsonl`: `Riding` (M55), `AnimationIk` (M57), `UiRotationMasks` (M58), `TerrainIslands` (M54); M56 none (audio is unhashed).<br>Re-recorded with their reasons (ADR 0060 decision 6, the owner's answer 3): `CharacterMoves`, `Surfaces` (M55: `RideGround`, `AirMomentum`); `Animation`, `BoneAttachments`, `WorldPause` (M57: `Additive`; GltfImporter 6's fingerprints); `Terrain`, `Vehicles` (M54: Terrain 2); `Foliage` (M55, then M54 on the merged tree: its scene holds a Terrain and a CharacterController). M54's merge re-records every replay at 0.11.0. | **39.** Each new one verifies at one hash in Debug, Release and Dist and fails without its input. |
| Scenes (tracked `.scene` files) | 125 | M55: `Riding`.<br>M56: `AudioEffects`, `AudioEffects/Grotto`.<br>M57: `AnimationIk`.<br>M58: `UiRotationMasks`, `GoldenUiRotationMasks/UiRotationMasks`.<br>M54: `TerrainIslands` and its three golden scenes.<br>Perf.py's scenes (`Audio64`, `IkCharacters100`, `Terrain1025`, M52's `Minimap` with M58's mask) are generated in its copy, never tracked. | **135,** all soak subjects at the program's hardened gate. |
| Assets and sources | 21 glTF `.meta`s; `Scaffold/Sources/` | M57: `Scaffold/Sources/Gltf/IkRig.gltf` (byte for byte the generator's) and the 21 `.meta`s rewritten at GltfImporter 6; M58: `Scaffold/Sources/Textures/MaskShape.png`; M54: the suite's holed heightfield (format 2) and its two splat maps, written by its scaffold. | 22 glTF `.meta`s |
| Project settings | 13 sections | none | 13 |
| Coverage gates | — | Gate 1: the five new components; `CharacterController.RideGround`, `AnimatorLayer.Additive`, Terrain 2's eight fields. Gate 1b: `AudioGroup::Ambience`, `AudioZoneShape`, `AudioReverbPreset`, `UiMaskShape`. Gate 2: `Physics.OverlapCapsule`, `GetRideBody`, the four `Audio` functions, `Test.GetAudioSource`, `Test.GetReverb`, `GetJointNames`, the three `AnimatorIk` helpers, `SampleLayer`, `GetGroundSurface`, `GetContactSurface`, the five `Entity.<Name>` shortcuts. Gate 4: every new field, the two read-only ones read. Gate 6: the four codes' validation fixtures (M57, M58, M54's two). Gate 7: every description. Gates 3, 5, 8 and 9: nothing new. | — |

#### Validation fixtures (`Tests/Data/Generate/MakeValidationFixtures.py`)

- **`COMPONENT_ORDER`** (`:85-101`), every new name before `ValidatorTarget`:
  - `"AudioSourceEffects"`, `"AudioReverbZone"` after `"AudioListener"` (M56, `:91`);
  - `"UiRotation"`, `"UiMask"` after `"UiRect"` (M58, `:93`);
  - `"AnimatorIk"` after `"BoneAttachment"` (M57, `:96`).
- **`COMPONENT_VERSIONS`** (`:105`) gains `"Terrain": 2` (M54); the four fixtures whose scenes hold a Terrain (`FOLIAGE_INVALID`, `FOLIAGE_OFF_TERRAIN`, `TERRAIN_NO_HEIGHTFIELD`, `TERRAIN_SPLAT_NOT_RAW`) regenerate with it. M55's field leaves the sparse `COMPONENT_CONFLICT` fixture (`:615`) unchanged; M57's field leaves the layerless Animators (`:992`, `:1086`) unchanged.
- **The canonical default project** is unchanged (no settings section), so the 102 fixture projects do not regenerate but for the blocks below and the four above.
- **The fixture blocks of `validation_fixtures()`** (the last today `item = fixture("RENDER_LAYER_UNKNOWN")` at `:1224-1230`, before `return fixtures` at `:1232`). Four blocks are appended, in table order:
  - `ANIMATION_IK_INVALID` (M57: an Animator on `Rig.gltf` with an `AnimatorIk` naming a missing joint, as M41's `ANIMATION_*` fixtures reference the generated rig);
  - `UI_MASK_INVALID` (M58: an Image `UiMask` with no image);
  - `TERRAIN_LAYER_UNWEIGHTED`, `TERRAIN_SURFACE_UNUSED` (M54).
- **Each block also adds:** its directory `Tests/Data/Validation/<CODE>/` (102 to 106), its line in the generated `README.md`, its row in the game-debugging skill's `validation-codes` page and its §13.7 row.

### Render passes, pipelines and shaders

#### Pass declarations (`Renderer/RenderPassDeclaration.h:193-322`; its total's comment `:176-192`)

| Stage | Today | Phase 10, in train order | After phase 10 |
|---|---|---|---|
| Shadows | `Shadows` (`:204`, 6 pipelines), `PointShadows` (`:209`, none) | M54: `TerrainShadows` after `PointShadows`: 1 pipeline, program `TerrainShadow` (`Passes/TerrainShadow.slang`, new), row `TerrainShadows` | Shadows, PointShadows, TerrainShadows |
| DepthNormal, Forward | `TerrainDepthNormal` 2 (`:215`), `TerrainForward` 1 (`:242`), program `Terrain` | M54: `TerrainDepthNormal` 4 and `TerrainForward` 2 (the `TERRAIN_HOLES` permutation of the three); `TerrainPass::PipelineCount` 3 to 7 | — |
| Sprites, SceneOverlay | `QuadBatcher` 5 (`:269`; `QuadBatcher.h:198`), `Text` 2 (`:307`; `TextRenderer.h:125`), `Ui` none (`:311`) | M58: `QuadBatcher` 7 (`LdrMasked`, `LdrDepthMasked` appended to `QuadBatchTarget`, `QuadBatcher.h:95-104`), `Text` 4 (`TextOnTopMasked`, `TextTestedMasked`); entries Quad `VSMasked`, `PSLdrMasked`, Text `VSMasked`, `PSMasked`; no program | — |
| **Totals** | 39 declarations; 52 rows; 91 pipelines (`RenderPassDeclarationTests.cpp:373`, `:404`, `:439`; `SceneRendererTests.cpp:477`, `:485-486`, `:497`, `:503`; `SceneRenderer.h:223` `StartupPipelineCount`, the class sum `SceneRenderer.cpp:146-152`); 36 programs (`Resources/Shaders/Shaders.json`) | M58: 0, 0, +4, 0 (95 on its merge).<br>M54: +1, +1, +4, +1 (99 at its merge). | **40 declarations, 53 rows, 99 pipelines, 37 programs;** `MeshPipelineCount` still 24. The case "RenderPassDeclarations: the Lights2D pass declares one pipeline of its program and the QuadBatcher five" (`:383`, `:400-401`) is renamed "... and the QuadBatcher seven" by M58 (amended, not weakened). The declaration header's comment names both additions. |

- **The stats rows after phase 10, in order (53):** Prepare, TextureView0 to TextureView3, Skinning, DirectionalShadows, SpotShadows, PointShadows, **TerrainShadows**, then phase 9's 44 in their order (DepthNormal to Letterbox).
- **Startup creation:** M58's four by their owners, `SceneRendererPipelines`' QuadBatcher and TextRenderer, with their constant buffers; M54's four by `TerrainPass` in the same set. Every GPU test case creates 99 pipelines ("The merge train" step 7).

#### Binding layouts, shared shader structs and flags

- **Unchanged:** `ViewConstants` 512 bytes (`Resources/Shaders/Shared/ViewConstants.h:82`); `DrawConstants` 16 bytes (`DrawConstants.h:96`), draw flags 1 to 32 (`:34-39`), the next 64; `InstanceRecord` 208 bytes; the forward, prepass, overdraw, Shadow and SelectionMask layouts; `QuadConstants` and `TextConstants`.
- **M58:** `Shared/UiMaskConstants.h` (new, 112 bytes: `MaskX`, `MaskY`, `CanvasX`, `CanvasY`, `ClipRect`, `ImageRect`, `Shape`, three padding words), a plain constant buffer written per masked record (amended 2026-12-01: NVRHI's volatile buffers hold a fixed number of versions in flight, and a frame's masked records are unbounded); Quad's masked layout t0, t2 (the mask image), s0, s1, b2 and the push constants (amended 2026-12-01, M58's W58.1 review: `Quad.slang` already declares t1 and b1, and slangc refuses overlapping explicit bindings); Text's adds t1, s1, b2; the shared coverage functions in `Resources/Shaders/Common/UiMask.slang` (new, M58's). The registers are fixed at W58.1's checkpoint. `ShadersTests.cpp` appends `UiMaskConstants` after `WaterDrawConstants` (`Tests/Source/Engine/Graphics/ShadersTests.cpp:871-880`).
- **M54:** `TerrainConstants` 240 to 368 bytes (`Shared/TerrainConstants.h`: `LayerTints[8]`, `LayerSurfaces[8]`, `Padding0` to `TriplanarLayers`, `Padding1` to `TriplanarSlope`; `MaxTerrainShaderLayers` 8); flags `TerrainFlagSplatMap2` 8, `TerrainFlagHoles` 16 after today's 1, 2 and 4; `TerrainDrawConstants::Padding0` becomes `FirstChunk` (16 bytes kept); terrain set 1 gains t10 (`SplatMap2`), t11 to t14 and t15 to t18 (layers 4 to 7's maps), t19 (holes); `TerrainShadow`'s set 0 b0 (the caster constants at the face's slot) and t0 (the chunk origins). `ShadersTests.cpp`'s `TerrainConstants` (`:411`) and `TerrainDrawConstants` entries amended in place.
- **`Resources/Shaders/Shaders.json`:** M58's Quad and Text entries, then M54's `Terrain` permutation and its `TerrainShadow` program; `Common/TerrainSurface.slang` is M54's new include.

#### Snapshot (`Renderer/RenderSnapshot.h`, frozen; M54 alone this phase)

| Item | Today | Phase 10 | After phase 10 |
|---|---|---|---|
| `TerrainLayerItem` (`:770-779`) | ends with `Metallic` | M54: `Triplanar` | — |
| `TerrainItem` (`:781-802`) | ends with `LayerMask` (`:801`) | M54: `CastShadows`, `SplatMap2`, `ShadowLodOffset`, `TriplanarSlope` after `LayerMask` | M50's context extraction copies the items whole (`Scene/RenderContextExtraction.cpp:366-377`) |
| `Renderer/UiDrawList.h` (snapshot header, frozen) | `UiDrawItem` ends with `UvRect` (`:161`); `UiDrawList` with `WorldCanvases` (`:190`) | M58: `UiTransform` (beside `UiClipRect`), `UiDrawMaskShape`, `UiDrawMask`, `UiNoMask`; `UiDrawItem::Transform`, `Mask` after `UvRect`; `UiDrawList::Masks` after `WorldCanvases` | — |
| `SnapshotHeaders` (`Scripts/ModuleRules.json`) | 4 files | none (`Renderer/DrawMask.h` is M58's renderer header, not a snapshot header) | 4 |
| `RenderSnapshot` members, `RenderStaticSet.h`, pick ids | as phase 9 left them | none | unchanged |

### Execution order

- **`PlaySessionPhase`:** unchanged (31).
- **4c AnimationSystem (M57):** stepping, the SkinnedMesh findings, then **M57's IK pass** (the `AnimatorIk` entities in canonical order through `Scene::CollectCanonical`, counted in `EntitiesVisited`; ground probes through `PhysicsSystem::RaycastAll` as the last step left the colliders), then M41's attaching pass and the event dispatch (`Scene/AnimationSystem.cpp:393-416`). A transition creates the new scene's AnimationSystem after its physics (`Session/PlaySession.cpp:1204` moved after `:1214`), as `PlaySession.h:666-667` says.
- **PhysicsPreStep (M55):** item 4c's `ApplyBuoyancy` writes each body record's `FloatCapacity`; item 5's character updates read it once per body through the recorder's held test. No item number changes.
- **PhysicsPostStep (M55):** the write-back's character branch calls `CharacterController::Ride()` before `WriteWorldPose` (`Scene/PhysicsSystem.cpp:1983-1987`), so the characters ride in canonical order and `WrittenTranslation` and `WrittenRotation` take the ridden pose.
- **The frame phase (M56):** `AudioSystem::Update` blends the zones at the listener's rendered pose (canonical order, counted in `EntitiesVisited`) before the frame's pulls (`PlaySession.cpp:1701-1722`); `FlushEffects` hands one setting per node per pull and per `Update` beside `FlushFaders`.
- **UI (M58):** turned layout in the fixed step's `UiLayout` and the frame's `FrameUiLayout`; hit tests, navigation and drags in `UiInput` (§5.7 step 1b), IEEE-exact and DetMath only.
- **The renderer (M54):** `TerrainPass::Prepare` moves to the Prepare stage after `PrepareDraws` (`Renderer/SceneRenderer.cpp:2049`), `PrepareTerrainFaces` after `PrepareStaticShadows` (`:2087`); the `TerrainShadows` row records after `PointShadows` in the Shadows stage; `RecordTerrainDepthNormal` (`:2534`) records what Prepare made. M58's masked runs record inside the `Ui` row.
- **Rules for every pass a phase 10 lander adds** (phase 8's, unchanged): canonical order through M43's `CollectCanonical`, visits counted in `EntitiesVisited` (M56's zones, M57's `AnimatorIk` entities).

### Tooling and documents

| Item | Today (`8338a426`) | Phase 10, in train order |
|---|---|---|
| Lint rules, `Scripts/ModuleRules.json`, premake root files, `Dependencies.lua` | 25 fixtures in `Tests/Data/Lint`; `ThirdParty` 26; `SnapshotHeaders` 4 | none, but (amended 2026-12-01, M56's W56.1 review) **the lead at the landing:** `Scripts/Lint.py`'s `ABI_MACRO_PATTERN` and AGENTS.md's ABI-macro list gain verblib's `VERBLIB_*` (the `#ifndef`-guarded `verblib_max_sample_rate_multiplier` sizes its struct; `CheckBuildConfig.py`'s miniaudio family names it on M56's branch), with the lint fixture's seeded line. New files sit in existing modules and need no rule; M57's IK uses `DetMath`, `sqrt` and `SlerpQuaternion` (`Animation/AnimationSampling.h:46`), M58's layout `DetMath::SinCos` and the exact `std::fmod` (not a banned transcendental, `Scripts/Lint.py:1703-1706`). |
| `Vendor/miniaudio/{premake5.lua, VENDOR.md}`, `Scripts/CheckBuildConfig.py` | miniaudio 0.11.25 at `9634bedb` (`VENDOR.md:6-7`); "extra nodes" removed (`:29`) | **M56 alone:** verblib's kept header and local translation unit, its kept and removed lists, its licence note; `CheckBuildConfig.py` runs after the change (its miniaudio family, `:131`, only if verblib takes a define). The miniaudio vendor-cache entry recompiles once. |
| Approvals, AGENTS.md | verblib approved (`0001-approvals.md:35`; ADR 0060 decision 5) | none new: verblib sits inside `Vendor/miniaudio`, as the approvals row allows ("beside miniaudio, at the commit `Vendor/miniaudio/VENDOR.md` pins"); AGENTS.md's public-header and ABI-macro lists gain verblib (`VERBLIB_*`, `verblib_max_sample_rate_multiplier`), as the amendment two rows above records: the lead's edit at the landing (`fc2fc550`, with `Scripts/Lint.py`'s `ABI_MACRO_PATTERN`, Architecture §2.2 and §3 rule 3 and ReviewChecklist §3). |
| ADR 0060 | decision 2's phase 10 rows say "readiness order" and "any"; decision 4's M54, M55, M56, M58 rows; decision 6's M54, M55, M57 rows | **The lead, in phase 10's documents commit (the commit of this ledger), each marked "amended 2026-11-30, phase 10's documents commit":** decision 2's phase 10 rows take the train order; decision 4's M54 row the source written as version 1 without holes (the cooked payload always 2), M55's the floating raft's boarding by float capacity (ADR 0067's assignment), M56's "ambience layers" as `AudioSource`s in the `Ambience` group, M58's four masked pipelines; decision 6's M54 row FeatureTest's `Vehicles.replay` and `Foliage.replay`, the re-pinned unit hash and the same heightfield rule, M55's the character part's `AirMomentum` and FeatureTest's three character replays, M57's GltfImporter 6 and its three replays, and the games' paragraph the re-import of every glTF after phase 10 (cross-check findings 6 to 11). Decision 5 is unchanged: verblib inside `Vendor/miniaudio` is what the approvals row allows. |
| Architecture new sections | §9 ends with §9.13 | none: every milestone amends existing sections. |
| Architecture shared lists | — | Each milestone edits its own rows, in train order: §5.3 (rows in `BuiltinComponents` order: M55's `RideGround` `:556`, M56's two and `AudioGroup` `:559-560`, M58's two, M57's `Additive` and `AnimatorIk` `:584-586`, M54's Terrain `:592`), §5.7 (M58's 1b, M57's 4c `:705`), §8.3 (M58's Ui row, M54's Terrain paragraph `:1292` and its row), §9.5 (M55's `OverlapCapsule`, M57's probes), §11.5 (M55 `:1707`, M56 `:1710` and `:1727`, M57 `:1715`, M58's `Ui.GetRect`, M54's `SampleLayer` and `GetSurface`), §13.5 (the result fields above), §13.7 (the codes in table order), §15.4 (the goldens), §15.5 (the scenes), §18's rows. Alone: M55 §9.3, §9.6, §9.7, §9.12; M56 §10.1, §10.2, §10.4; M58 §8.4; M54 §6.12, §8.2, §8.7, §9.2, §9.11, §11.5's terrain rows. |
| Skills | luau-gameplay `SKILL.md` 47,248 raw bytes; as "DocExamples: every skill document has the docs.get frontmatter and fits inline" measures it, the escaped `docs.get` JSON, about 48,200 of the 49,152-byte offload (`DefaultOffloadThresholdBytes`, `Automation/Protocol/ResultOffload.h:35`) | luau-gameplay: `characters-and-input.md` (M55's `RideGround` and seating recipe, a `DocExamples` fence; M57's `Ground.Weight` step at its merge; M54's footsteps), `vehicles.md` (M55's getting in and out; M54's wheel layer), `water.md` (M55), `world-pause.md` (M56), `animation.md` (M57), `audio.md` (M56, new); `SKILL.md`: about 0.9 KB of room, in this order: M56's one index line (one short line), then M57's line extended in place with what is left; M57, the later lander, runs the DocExamples case at its merge and, if the two do not fit, moves its line's detail to `animation.md`.<br>game-building: `ui.md`, `look.md` (M58, over the setup's `look.md` line), `game-services.md`, `effects.md` (M56), `animation.md` (M57), `terrain.md` (M54).<br>game-debugging: `SKILL.md` (M55, M56, M58, M54) and `validation-codes.md` (M57, M58, M54).<br>golden-images: `SKILL.md`'s scene list (M58, M54). |
| Generated references (`Docs/Reference/*`, `Engine.d.luau`, `Tools/MCP/catalog.json`) | — | Regenerated by each lander on its merged tree, never merged as files. |
| `Docs/Backlog.md` | — | By hand, in train order: §2 and §6 for every milestone (decision 1 of each ADR); §2's `:102` closed (M55), `:117` and `:118` narrowed (M56), `:122`'s joint-name list closed (M57), `:98` narrowed to meshes by M54 with M55's turntable part kept; §6's `:286` decided (M55), `:314` reworded (M58), `:354` narrowed, `:355` and `:424` closed, `:467` extended (M54: a Hole stroke, like a resculpt, leaves the instances over it until erased); §1's phase 10 rows (`:54` to `:58`, one per milestone since this ledger's commit) take each lander's landed note; §3's hardening row keeps the heightfield reader's long run for phase 12. These Backlog lines are at phase 10's documents commit (`4ad300c1`), after its §1 rows: four past those at `8338a426` from line 55 on. |

### Contended files

The shared integration files (`premake5.lua`, `Dependencies.lua`, `ModuleRules.json`, `BuiltinComponents.h`, `RegisterBindings.cpp`, `RegisterMethods.cpp`, `Docs/Reference/*`) follow ADR 0028 decision 11's append rule in train order; phase 10 changes only `BuiltinComponents.h` among them, and the vendor project `Vendor/miniaudio/premake5.lua` (M56). In a row that names several milestones, each has its region; the later lander keeps the earlier one's hunks and runs the suites that read the file on its merged tree. Line numbers are at `8338a426`. Two milestones never rewrite the same function: where M54 and M55 meet in one struct, list or frozen paragraph, M55's members come first.

| File | Owner in phase 10 | Regions, in train order |
|---|---|---|
| `Scene/PhysicsSystemCharacters.cpp` | **M55** (`0060:615`) | **M55:** `MakeCharacterState` (`:39-56`) fills `RideBody` and `AirMomentum`.<br>**M54:** `GroundLayer` copied beside `GroundCollider` (`:48-52`). |
| `Physics/CharacterController.{h,cpp}` (M11's frozen header), `Physics/Private/CharacterContactRecorder.{h,cpp}` | **M55** | **M55:** `CharacterControllerDescription::RideGround` after `InheritGroundVelocity` (`.h:134-138`), `CharacterRide`, `Ride`, `GetRide`, `SetRideGround`, the "Riding" paragraph, `Update`'s and `GetVelocity`'s comments; the recorder's `OnAdjustBodyVelocity` and held test (`.cpp:625`); the recorder is M55's alone.<br>**M54:** `CharacterGroundState::GroundLayer` (`.h:142-155`, after M55's members of the header) from `GetGroundMaterial` (`.cpp:310-313`, `:727-738`). Each adds its sentence to the frozen list, M55's first. |
| `Scene/PhysicsSystem.h` (frozen) | **M55** | **M55:** the PostStep line (`:98`); `PhysicsCharacterState`'s `RideBody`, `AirMomentum` after `LastMove` (`:510-529`); `OverlapCapsule` after `OverlapBox` (`:703-705`); its sentence in the frozen paragraph (`:255-264`).<br>**M54:** `PhysicsCharacterState::GroundLayer` after M55's; `PhysicsSurfaceInfo`'s `Layer`, `Name` (`:546-551`); `GetSurface(entity, point)` (`:713-719`); the wheel report's layer (`:406-426`); its sentence after M55's. |
| `Scene/PhysicsSystem.cpp` | **M55** | **M55:** `CreateCharacter` (`:1431`); `Rebuild`'s in-place switch (`:1531-1534`); the write-back's character branch (`:1983-1987`); `AppendStateHash`'s character part (`:2864-2868`).<br>**M54:** `CaptureAssetInputs`' terrain splat maps (`:1315-1324`); and (amended 2026-12-01, M54's W54.1 review) `SameGeometry` (`:391-396`) also compares a height field's `Holes` and `CellLayers`, so a run-time change to either replaces the terrain's Jolt shape. |
| `Scene/PhysicsSystemQueries.cpp` | **M55** (a `PhysicsSystem*.cpp` file: the first phase 10 lander that touches it, decision 8) | **M55:** `OverlapCapsule` after `OverlapBox` (`:234-258`).<br>**M54:** `GetSurface` with a point (`:293-310`). |
| `Physics/Private/PhysicsContactListener.{h,cpp}` | **M54** (`0060:614`: M54 extends `ResolveGroundFriction`) | **M55:** `PhysicsBodyRecord::FloatCapacity` after `Surfaces` (`.h:70`).<br>**M54:** the layer surfaces after M55's member; `ApplySurfaces` (`.cpp:149-181`) and `Detail::ResolveGroundFriction` (`.h:92-97`, `.cpp:41-50`) on a height field's cell layer; `TerrainLayerMaterial` (`Physics/Private/`, new). |
| `Physics/PhysicsWorld.{h,cpp}` (M11's frozen header) | **M54** | **M55:** `ApplyBuoyancy`'s comment (`.h:449-470`) and its sentence in the header's list (`:50-56`).<br>**M54:** `PhysicsLayerSurface`, `SetLayerSurfaces`, `GetSubShapeLayer` in the surfaces section (`:250-272`); its sentence after M55's. |
| `Physics/PhysicsWorldBuoyancy.cpp`, `Scene/PhysicsSystemBuoyancy.cpp` (`:94-268`), `Scene/Components/CharacterControllerComponent.h`, `Scene/Registration/PhysicsRegistration.cpp` (`:141-143`), `Tests/Source/Engine/Session/PlaySessionSeatingTests.cpp` (new) | M55 alone | — |
| `Physics/PhysicsShape.{h,cpp}` (frozen header), `Scene/PhysicsComposition.cpp` (`:424-460`), `Scene/PhysicsSystemSurfaces.cpp`, `Scene/PhysicsSystemVehicles.cpp`, `Physics/PhysicsWorldVehicles.cpp`, `Physics/PhysicsVehicle.h`, `Scripting/Bindings/Vehicles.cpp`, `Scripting/Bindings/Terrain.cpp` | M54 alone | — |
| `Scripting/Bindings/Physics.cpp` | append | **M55:** `PhysicsOverlapCapsule` after `PhysicsOverlapBox` (`:115-125`) and its line after `:231`.<br>**M54:** `PhysicsGetSurface`'s point (`:151-177`, `:234-240`); the `SurfaceInfo` alias's `Layer` and `Name` (`:223`). |
| `Scripting/Bindings/Components.cpp` | append by type | **M55:** `CharacterController:GetRideBody` after `GetSqueezingBody` (`:558-561`).<br>**M56:** `AudioSource:Play`'s offset (`:563`).<br>**M54:** `CharacterController:GetGroundSurface` after `GetGroundCollider` (`:549-552`). M57's methods are in `Bindings/Animation.cpp`. |
| `Automation/Methods/PhysicsMethods.{h,cpp}` (frozen wire format), `PhysicsMethodsTests.cpp`, `Tests/Automation/test_physics.py` | append | **M55:** `rideBody`, `airMomentum` after `lastMove` (`.h:90-94`; `.cpp:295-303`).<br>**M54:** `groundSurface` after M55's, before `tick`; the wheels' `surface` after `lateralSlip` (`.h:153`). |
| `Session/PlaySession.{h,cpp}` | **M56** (the first of its two landers; decision 8's fifth hottest file) | **M56:** the transition's mix hand-over (`.cpp:1251`, `:1287-1291`), the `AudioMix` type.<br>**M57:** the two `AnimationSystem::Create` calls (`.cpp:1998` in `Prepare`; `:1204` moved after `:1214` in `ConsumeRequests`) with the specification's physics; the header's comments (`.h:118`, `:666-667`). No phase, specification or host member. |
| `Audio/*`, `Audio/Private/AudioEffectNodes.{h,cpp}` (new), `Scene/AudioSystem.{h,cpp}`, `Scene/AudioReverbZones.{h,cpp}` (new), `Registration/AudioRegistration.cpp`, `Automation/Methods/AudioMethods.{h,cpp}`, `Scripting/Bindings/Audio.cpp`, `Scripting/Bindings/Test.cpp` (after `GetMusic`, `:772`), `EditorCore/Play/EditorPlayController.cpp` (`:68-84`, `:191`), `Scene/RenderAnnotations.cpp` (the zone outline after M47's Water outline, `:152-159`), `Vendor/miniaudio/` | M56 alone | The world pause's text in `Scripting/ScriptHost.h:40`, `Scripting/Bindings/Time.cpp:131` and `Automation/Methods/PlayMethods.cpp:511`, `:588` is M56's (text only). |
| `Animation/AnimationPose.{h,cpp}`, `Scene/AnimationSystem.{h,cpp}`, `Scene/Components/AnimatorComponent.h` (M23's frozen C23.3), `Scene/Components/AnimationPoseComponent.h`, `Animation/AnimationIk.{h,cpp}`, `Scene/AnimatorIk.{h,cpp}`, `Scene/Components/AnimatorIkComponent.h` (new), `Registration/AnimationRegistration.cpp`, `Scripting/Bindings/Animation.cpp`, `AssetPipeline/Importers/GltfImporter.{h,cpp}`, `GltfImporterTests.cpp`, `Tests/Data/Generate/MakeGltfFixtures.py`, `CheckAnimation` in `ProjectValidator.cpp` (`:1453-1471`) | M57 alone | — |
| `Scene/UiLayout.{h,cpp}` (frozen header), `Scene/UiInteraction.{h,cpp}`, `UiSystem.cpp`, `UiWidgets.cpp`, `UiExtraction.{h,cpp}`, `Scene/UiMaskValidation.{h,cpp}` (new), `Registration/UiRegistration.cpp`, `Renderer/UiDrawList.h` (snapshot header), `Renderer/UiPass.{h,cpp}`, `Renderer/QuadBatcher.{h,cpp}`, `Renderer/TextRenderer.{h,cpp}` (frozen headers), `Renderer/DrawMask.h` (new), `Passes/Quad.slang`, `Passes/Text.slang`, `Shared/UiMaskConstants.h` (new), `Automation/Methods/UiMethods.{h,cpp}`, `Scripting/Bindings/Ui.cpp` (a description), `EditorCore/Ui/UiAuthoring.{h,cpp}`, `Editor/Ui/UiAuthoringOverlay.{h,cpp}`, `Tests/Data/Generate/MakeTextureFixtures.py` | M58 alone | Phase 11's M60 changes `UiPass.cpp` after it. |
| `Renderer/ShadowPass.{h,cpp}`, `Resources/Shaders/Passes/Terrain.slang` | **M54** (decision 2) | **M54:** `ShadowRenderInputs`' terrain inputs after `Wind` (`.h:300`), `ShadowRenderResult`'s `TerrainChunks`, `TerrainDraws` (`:303-310`), `PrepareTerrainFaces`, `Record`'s signatures and the `TerrainShadows` row; `Terrain.slang` whole. No other phase 10 milestone changes either. |
| `Renderer/TerrainPass.{h,cpp}`, `Shared/TerrainConstants.h`, `Passes/TerrainShadow.slang` and `Common/TerrainSurface.slang` (new), `Renderer/GpuResourceCache.{h,cpp}` (`GpuHeightfield`), `Renderer/Private/SceneRendererState.h` (the frame's terrain faces), `Renderer/SceneRenderer.cpp` (Prepare `:2049`, `:2087`; `RecordShadowsStage` `:2434-2475`; `RecordTerrainDepthNormal` `:2534-2570`; the `RenderStats` lines after `:1682`), `Renderer/RenderSnapshot.h` (frozen), `Scene/RenderExtraction.cpp` (`MakeTerrainItem` `:527-553`), `Renderer/RenderStats.{h,cpp}`, `Automation/Methods/StatsMethods.{h,cpp}`, `Editor/Panels/StatsPanel.cpp` and their tests | M54 alone | — |
| `Renderer/RenderPassDeclaration.h` (frozen), `RenderPassDeclarationTests.cpp`, `SceneRendererTests.cpp` | append | **M58:** `QuadBatcher` 7 (`:269`), `Text` 4 (`:307`), the total's comment (`:176-192`), the counts at 95 and the "QuadBatcher seven" case.<br>**M54:** `TerrainShadows` after `PointShadows` (`:209`), `TerrainDepthNormal` 4 (`:215`), `TerrainForward` 2 (`:242`), the comment's sentence after M58's, every count at 99 (`RenderPassDeclarationTests.cpp:373`, `:404`, `:439`; `SceneRendererTests.cpp:477`, `:485-486`, `:497`, `:503`), 53 rows (`:130`). |
| `Resources/Shaders/Shaders.json`, `ShadersTests.cpp` | append | **M58:** Quad's and Text's entries; `UiMaskConstants` after `WaterDrawConstants` (`:871-880`).<br>**M54:** the `Terrain` permutation and the `TerrainShadow` program; `TerrainConstants` and `TerrainDrawConstants` in place (`:411`, `:432`). |
| `Scene/Components/TerrainComponent.h`, `Registration/TerrainRegistration.cpp` (`:106-126`; Foliage's text `:187-189`), `Scene/Migrations.cpp`, `Scene/TerrainValidation.{h,cpp}`, `Asset/HeightfieldData.{h,cpp}`, `Asset/TerrainGeometry.{h,cpp}` (frozen), `Asset/TerrainLayers.{h,cpp}` (new), `Scene/NavigationBakeInput.cpp` (`:137-161`; `NavigationBakeInputVersion` stays 1), `Scene/SceneRaycast.cpp`, `EditorCore/Terrain/TerrainEditing.{h,cpp}`, `EditorCore/Automation/TerrainMethods.{h,cpp}` (frozen wire format), `Editor/Tools/TerrainBrush.{h,cpp}`, `EditorCore/Foliage/FoliageEditing.cpp` (`:143-190`), `FoliagePlacement.h`'s comment, `Tests/Automation/test_terrain.py`, `Projects/RollingBall` (scenes, replays, `Automation/BuildLog.jsonl`, `Provenance.json`) | M54 alone | — |
| `Scene/Components/BuiltinComponents.h`, `BuiltinComponents.cpp`, `BuiltinComponentsTests.cpp` | append | M56, M57, M58, as "Registries" (mid-list in Audio, Animation and Ui). |
| `EditorCore/Project/ProjectValidator.cpp`, `ProjectValidatorTests.cpp` (`:1400-1405`, `:1494-1499`), `MakeValidationFixtures.py`, `Tests/Data/Validation/`, the `validation-codes` page | append | As "Registries" and "Validation fixtures": M56's `COMPONENT_ORDER` names; M57, M58, M54 codes; `CheckAnimation` is M57's, `CheckUiMasks` M58's, `FindTerrainSceneIssues` M54's. |
| `Tests/Data/Scenes/AllComponents.scene`, `ScriptBindingFuzzTests.cpp`, `ScriptProxyTests.cpp` | append | M55, M56, M57, M58, M54, each in its component's or family's place. |
| `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `Tests/Automation/test_perf.py` | append, over the setup's `p10s-perf` | M56 (`audio`), M57 (`animation`), M58 (`look`: M52's Minimap generator and its metric), M54 (`terrain`). |
| FeatureTest `Scaffold/Scaffolds.json` and `Suites.jsonl` | append in train order | `Replays.jsonl` is never touched. M57's `AnimationIk.jsonl` takes the seated lap at its merge. |
| `Scripting/LuaHelpers.{h,cpp}` | M57 alone (amended 2026-12-01, M57's W57.1 review) | `Utils::ReadValue`'s struct-member step (about `:806-812`): a struct member a script table leaves out (nil) takes its registered default, read from a cached default object of the struct, so a field added to a script-visible struct (M57's `AnimatorLayer.Additive`) breaks no script that writes the struct's table without it; EntityRef and AssetRef members keep nil as null; `CheckValue`'s comment states the rule. Strict type-checking still asks for every field. |
| `Renderer/Private/SceneRendererState.h`, `Renderer/SceneRenderer.cpp`, `Renderer/SceneRendererOutput.cpp`, `Scene/UiWidgets.h` | M58, in these regions (amended 2026-12-01, M58's W58.2) | **M58:** the view's UI mask buffer (256-byte slots; runs with equal constants share one, at most two per item): its member in `SceneRendererState.h`, its sizing in `SceneRenderer.cpp`'s Prepare stage, and its creation and binding in `SceneRendererOutput.cpp`'s UI recording; `UiWidgets.h`'s two drag comments (`:42-45`, `:68-70`), which name the turn. M54's regions in `SceneRenderer.cpp` and `SceneRendererState.h` follow at its merge; `SceneRenderer.h`'s `StartupPipelineCount` comment (`:213-220`, stale since phase 9) is M54's to correct at its merge, with the final totals (99). |
| `Engine/Source/Engine/Core/BuildId.h` | M54 | 0.11.0. |
| Architecture, the Roadmap, `Docs/Backlog.md`, the skills | merged by hand | As "Tooling and documents". |
| `Scripting/RegisterBindings.cpp`, `Scripting/Private/BindingRegistration.h`, `EditorCore/Automation/RegisterMethods.cpp`, `SceneTargetTests.cpp`, `Tools/MCP/tests/test_schemas.py`, `Scripts/ModuleRules.json`, the root and project `premake5.lua` files, `Dependencies.lua`, `Scripts/Lint.py`, `Project/ProjectSettings.{h,cpp}`, `Project/ProjectSerializer`, `PlaySessionPhase` and its names (`PlaySession.h:76-142`), `Scripting/ScriptHost.h`'s members, `ScriptTestHost.h`, `ScriptPerformanceStats.h`, `Session/SessionStatistics`, `Scene/Scene.{h,cpp}`, `Scene/SubScenes.*`, `Physics/PhysicsQueries.h`, `Physics2DWorld.h`, `Scene.slang`, `Shadow.slang`, `ForwardPipelines.{h,cpp}`, `RenderPrepare.{h,cpp}`, `Renderer/RenderStaticSet.h`, `Scene/RenderStaticCache.*`, `Scene/RenderLayers.*`, `Tests/Data/Fuzz/Targets.json`, `FuzzTests.cpp`, the pak format; the setup's files (`Sky.slang`, `SkyLighting*`, `EnvironmentBaker`, `BloomPass`, `DepthPyramidPass`, `PlanarReflectionPass`, `TextureFirstUseRecorder`) | none | No phase 10 milestone changes them. A milestone that must change one takes an amendment here on main first. |

### The merge train, the landing and the gate

1. **The landing branch.** `landing/phase10` is cut from main after the setup (ADR 0073) and phase 10's documents commit (this ledger, the five ADRs 0074 to 0078, the Roadmap's M54 to M58 and ADR 0060's decision 2, 4 and 6 amendments). M55 merges into it first.
2. **M55.** No adaptation. It runs the character and physics unit cases (`CharacterController:*`, `PhysicsSystem:*`, `PhysicsWorld:*`, `PhysicsBindings:*`, `PhysicsMethods:*`, `PlaySession:*`, `Joint*`, `Buoyancy:*` with its committed swell hash), the bindings and scene fuzz cases at Debug scale, `DocExamples*` (the recipe's fence), `test_physics.py`, `Scaffold.py` and `--check` (its scaffolds; `CharacterMoves`, `Foliage`, `Surfaces` re-recorded with their reasons) and the determinism suite.
3. **M56.** No adaptation. It runs `CheckBuildConfig.py` after verblib's translation unit, the audio unit cases (`AudioEngine:*`, `AudioTypes:*`, `AudioReverbZones:*`, `AudioSystem:*`, `AudioBindings:*`, `AudioMethods:*`, `TestBindings:*`, `EditorPlayController:*`, `RenderAnnotations:*`, the PlaySession mix case), the fuzz cases, `test_audio.py`, `Scaffold.py` and `--check`, and the feature suite filtered to `AudioEffects` in the editor.
4. **M57.** Its merge commit rebases its `ConsumeRequests` hunk over M56's. **The seated lap** (ADR 0077 decision 3K, the later of M55 and M57, about 0.25 session): a case in its `AnimationIk.jsonl` suite, "a driver seated by M55's recipe holds its hands within 2 cm of the grips through a lap, and stands on grounded feet after its exit" (the seat, M55's `Physics.OverlapCapsule` exit), and the `Ground.Weight` step (0 while seated, restored at the exit) in luau-gameplay `characters-and-input.md`'s seating recipe, run by `DocExamples`. It runs the animation unit cases (the two digests in Debug and Release), `PlaySession: the AnimationSystem probes the physics of the scene a transition loads`, `GltfImporter:*`, `test_animation.py`, `DocExamples*`, `Scaffold.py` and `--check` (the 21 glTF `.meta`s at GltfImporter 6; `Animation`, `BoneAttachments`, `WorldPause` re-recorded) and the determinism suite.
5. **M58.** No adaptation beyond the appends; the pipeline totals at 95. It runs the UI unit cases, the filtered gpu cases at Vulkan 1.4 and 1.3, the filtered golden run (`UiRotationMasks` new; every other byte-identical, the UI goldens and the six editor-UI images included), `test_ui_rotation_masks.py`, `Scaffold.py` and `--check`, and the determinism suite.
6. **M54, last.** At its merge (adaptation commits, reviewed in the merge review): its physics appends after M55's (`GroundLayer` after `AirMomentum`, `groundSurface` after `airMomentum`, its layer surfaces after `FloatCapacity`, `CharacterController` at 10 methods, its sentences after M55's in the frozen paragraphs); the pipeline totals at 99 over M58's 95; `Foliage.replay` on the merged tree (Terrain 2 over `RideGround`); its footsteps beside M55's recipe and M57's step in `characters-and-input.md`. It runs the terrain, physics, navigation and foliage unit cases, the `HeightfieldData` and scene fuzz cases at Debug scale, the filtered gpu and golden runs at Vulkan 1.4 and 1.3 (its three goldens new; every other byte-identical, `Foliage` and `UiRotationMasks` included), the pipeline-count cases at 99, `test_terrain.py` and `test_physics.py`. Then the last lander's duties on the merged tree:
   - `EngineVersionString` 0.11.0, and FeatureTest regenerated with `Scaffold.py`, which re-records every replay at 0.11.0: the eight moved ones (`Terrain`, `Vehicles`, `Foliage`, `CharacterMoves`, `Surfaces`, `Animation`, `BoneAttachments`, `WorldPause`) with their reasons, the four new ones, every other at its kept hash; then `--check`;
   - the demos' recorded upgrade for Terrain 2: the Release editor's `Editor --headless --renderer none --project Projects/RollingBall --upgrade`, then `Level1.replay` to `Level3.replay` re-recorded through the bridge from their autopilot suites, each verified twice and failing without its input, transcribed in `Automation/BuildLog.jsonl` and `Provenance.json`, then `AuditProvenance.py --files disk`. Tetris, Breakout and NativeTest hold no Terrain, CharacterController, Animator or glTF and take no settings change, so they need no upgrade. M57's GltfImporter 6 needs no demo upgrade; FeatureTest's `.meta`s are `Scaffold.py`'s;
   - the six editor-UI goldens rendered on the merged tree: the "Terrain" Stats row may reach `EditorDesignSupporting1600x900`; a changed image is regenerated and reviewed with the golden-images skill, never merged as a file;
   - the games suite's upgrade dry run (RollingBall's halves included), then the references.
7. **Each lander** regenerates the references and FeatureTest on its merged tree and runs the targeted suites its merge touched (ADR 0051), as above.
8. **The gate.** The merge review first, its findings fixed, then one `CI.py --require-clang-cl` on the merged tree (ADR 0060 decision 7). The Debug gpu stage's bound (3,600 s per cap since `fcdfddd2`): phase 10 adds about 15 gpu cases (M54's six, M58's nine) and eight startup pipelines to every gpu case's setup (91 to 99); the merge review compares the merged tree's filtered gpu times with phase 9's before the gate. Main fast-forwards only after the gate is green; main is then pushed, the briefs' outcomes go to the Skerries session through the product owner, and the work pauses for the owner's go-ahead.
9. **Hardening** waits for phase 12. Phase 10 adds no fuzz target (54 of the bound's 56) but changes one fuzzed reader (heightfield 2), adds ten FeatureTest scenes as soak subjects (`AudioEffects/Grotto` loaded and unloaded each soak loop) and unit cases to the sharded ASan run.
10. **The games after phase 10** (ADR 0060 decision 6), in their own sessions through the product owner: World Tree and Skerries take Terrain 2 (a recorded upgrade: migrated terrains cast no shadows until set), the canonical forms of `RideGround` and `Additive`, the re-import of every glTF (GltfImporter 6), and the re-recording of every replay whose scene holds a Terrain, a CharacterController or an Animator, all at once.
11. **Machine limits:** five milestones, one builder each; the machine-wide locks (one uncapped build or two capped, one GPU run, one gate); the game sessions in `D:\Engine` share the GPU lock while their rendering editors run. FeatureTest work uses `Scaffold.py`'s own editors and the demos' upgrade `Editor --upgrade`. No milestone touches `Projects/WorldTree` or `Projects/Skerries`.

### Merged totals after phase 10

| Allocation | Today (`8338a426`) | After phase 10 |
|---|---|---|
| Components, categories | 80, 20 | **85**, 20 |
| Validation codes | 93 | **97** (the last `TERRAIN_SURFACE_UNUSED`) |
| Validation fixture directories | 102 | 106 |
| Settings sections; namespaces; callbacks; `IScriptHost`; `PerformanceStats` | 13; 22; 30; `RequestSubScene` last; 39 | unchanged |
| Proxy types; proxy methods | — | +5 types; +8 methods (`CharacterController` 10) |
| `Physics`, `Audio`, `Test` functions; aliases | 12, 6, 30 | **13, 10, 32;** +4 aliases |
| Automation methods; MCP tools | 129; 87 | unchanged |
| `stats.get` top level; view summary; `RenderStats`; Stats panel | 23; 51; ends `TextureViewCameras`; ends "Texture views" | 23; **54**; +3; +1 ("Terrain") |
| Pass declarations; stats rows; pipelines; programs | 39; 52; 91; 36 | **40; 53; 99; 37** (`MeshPipelineCount` 24) |
| `ViewConstants`; `DrawConstants`; draw flags; `InstanceRecord` | 512; 16; 1 to 32; 208 | unchanged; `TerrainConstants` 368; `UiMaskConstants` 112 (new) |
| Format versions | heightfield 1; Terrain 1; GltfImporter 5 | **heightfield 2** (source 1 without holes); **Terrain 2**; **GltfImporter 6**; the rest unchanged |
| Goldens | 66 | **70** |
| Perf budgets; metrics; parts | 16; 24; 9 | **21; 31; 12** |
| Fuzz targets; vendored libraries | 54; 27 | 54; 27 (verblib inside `Vendor/miniaudio`) |
| FeatureTest scaffolds; highest IdSeed; suites; replays; scenes | 128; 5001; 131; 35; 125 | **141; 5503; 140; 39; 135** |
| `EngineVersionString` | 0.10.0 | **0.11.0** (M54, the last lander) |

## Before program completion

- [x] The setup (decision 3) on main: the ASan sharding, S20, this ADR, the Roadmap's phase 8 sections, the ledger and phase 8's milestone ADRs.
- [ ] Phases 8 to 11 each landed in one batch, gated, pushed, and their briefs' outcomes reported to the Skerries session through the product owner, with decision 9's corrections.
- [ ] Phase 12 landed (confirmed by the owner, 2026-11-24), and the program's one hardened gate run at its end (decision 7).
- [ ] `Docs/Backlog.md` §2 and §6 hold what each milestone left out or accepted, and the §6 row on one scene a session is closed by M50.
