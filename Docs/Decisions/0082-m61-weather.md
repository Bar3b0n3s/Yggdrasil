# 0082 — M61 Weather

- **Status:** accepted, the milestone's plan and record, in phase 11 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M61's builder amends this record on `milestone/m61` as each wave lands, in "The W61.1 record" to "The W61.4 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-12-07.
- **Decided by:**
  - the product owner: the program, M61's design default and its gate (ADR 0060 decisions 2, 4, 6 and 7), S11's split into weather (M61) and volumetric light (M64, phase 12) (decision 2's departures), World Tree's deferral 2f reopened (ADR 0060, "The owner's answers" 6) and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's open choices (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `e0d7bde1`, engine 0.11.0, with phase 11's setup (`Docs/Decisions/0079-phase-11-setup-follow-ups.md`) landed. Every value this record calls today's was read at `e0d7bde1`. The setup touches M61 in one place only: `stats.get`'s pass rows gained `lastGpuMilliseconds` and `lastGpuFrame` (ADR 0079 decision 1 item 3), which M61's two new rows report as every row does. M59 (`Docs/Decisions/0080-m59-decals-and-trails.md`) lands right before M61 in phase 11's fixed train order (M62, M63, M60, M59, M61; ADR 0060 decision 2: "after M59 (the forward layout)"; ADR 0060's "Phase 11 reservation ledger"); where this record appends after M59's members, registers or regions it names them from ADR 0080 and the ledger, which is the rule. `Docs/Backlog.md`'s lines are cited at phase 11's documents commit, which split §1's phase 11 row into five and added one §2 row: four lines past those at `e0d7bde1` from its line 60 on and five from 106 on.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17; ADR 0051;
  - ADR 0060 decisions 2, 4, 6, 7, 8 and 9, and its owner's answers 6 and 8;
  - ADR 0037 decisions 5 to 7 (M26's particles), ADR 0048 (M33's look, its program and fog), ADR 0044 decision 4 (M29's shadow cache), ADR 0061 decision 3 (M43's static casters), ADR 0064 decision 3F (M46's wind), ADR 0065 decision 3 (M47's water queries), ADR 0074 decisions 3B and 3E (M54's holes and terrain casters);
  - Architecture §5.3, §5.7, §8.2, §8.3, §8.4, §8.7, §11.5, §13.5, §13.7, §15.4 and §15.5.
- **Brief:** Skerries' S11 (`Projects/Skerries/Design/EngineTasks/S11-Weather.md`), part 1: Expected items 1 (particle collision), 2 (lit particles), 4 (wetness), 5 (many particles) and 6 (wind for particles). Item 3, volumetric light, is part 2: M64 in phase 12 (ADR 0060 decision 2).
- **Research:** `bin/Reviews/P8/research/sky.md`, its S11 section (`:282-500`), re-verified at `e0d7bde1`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** The finale is a night storm: rain lashing the boat, stopping at the lighthouse's roof with splashes on its gallery, wet rocks shining under the lamp, spray lit orange at dusk and dark at night, its cost at 1080p measured, and every replay still verifying. Expected: particle collision for presentation, lit particles per emitter, wetness on every material, many more drops round the camera, the scene wind on particles.
- **What the engine has today** (each checked at `e0d7bde1`):
  - **Particles** are a seeded CPU simulation in frame phase 3a, held by a world pause (`Session/PlaySession.cpp:1585-1593`), whose system is built with the fixed delta alone (`:2019`; `Scene/ParticleSystem.h:63`) and steps each emitter through all its due ticks before the next (`Scene/ParticleSystem.cpp:100-128`). A step integrates acceleration and drag only (`Scene/ParticleSimulation.h:21-33`); there is no collision (`Scene/Components/ParticleEmitterComponent.h:62-69`; `Docs/Backlog.md:377`) and no simulation in edit scenes (`:378`). The 4,096 cap is a code constant (`ParticleEmitterComponent.h:17`). Nothing is hashed: `Test.GetParticleDigest` pins a state (`ParticleSimulation.h:117-125`).
  - **The look.** `ParticleLook` is version 1 (`Scene/Registration/ParticlesRegistration.cpp:179-214`, `.Version(1)` at `:183`), and "every default reproduces the look of an emitter without a ParticleLook" (`Scene/Components/ParticleLookComponent.h:41-42`). Particles are unlit (`Docs/Backlog.md:99`; ADR 0042's answer 2f, `0042-world-tree-engine-program.md:386`).
  - **The Particles program** binds View b0, the texture t0, s0, SceneDepth t1 and Fog b1 (`Resources/Shaders/Passes/Particles.slang:31-36`), with three pipelines (`Renderer/ParticlePass.h:172`; `Renderer/RenderPassDeclaration.h:301`) in the Sprites stage before HdrPost, fogged per fragment (`Particles.slang:116-128`); `ParticlePass::Create` takes no forward layout (`Renderer/SceneRenderer.cpp:622`).
  - **Wind.** `Scene/Wind.h` names "particles in M61" as a reader (`:10-11`); `SampleWind` is IEEE-exact double (`:30-38`). Nothing of the particles reads it (`Docs/Backlog.md:166`).
  - **The ground.** `SampleTerrainHeight` and `SampleTerrainNormal` honour M54's holes (`Asset/TerrainGeometry.h:69-76`); the terrain proxy loads its heightfield through the asset manager (`Scripting/Bindings/Terrain.cpp:63-87`); `SampleSceneWater` samples the waters at a time (`Scene/WaterQueries.h:88-92`).
  - **The forward layout.** Set 0 holds b0 to b5, b7, b8 (b6 the push constants), t0 to t3, t5, t6, t8 to t22 and s0 to s2 (`Renderer/Private/ForwardPipelines.h:39-55`, `:68-125`): M43's static records took t21 and t22 (`:116-117`), the registers the research planned for the occlusion map. Terrain and Water share the set and declare its unread members (`Passes/Terrain.slang:67-102`, `Passes/Water.slang:52-85`); `TerrainPass` and `WaterPass` take the layout at creation (`SceneRenderer.cpp:620`, `:631`). The prepass writes the forward pass's specular inputs into SceneRoughness (`Passes/Scene.slang:581-624`; `Terrain.slang:619-640`), so SSR composites the roughness the forward pass shades with.
  - **The surface functions** `EvaluateSurface` (`Scene.slang:368-426`; `Terrain.slang:611`) are what the prepass, the forward pass and picking share: M59's for phase 11.
  - **Shadows.** `ShadowPass::Record` draws the cascades, spot tiles and point faces, then M54's TerrainShadows row (`Renderer/ShadowPass.h:348-357`, `:447`; `RenderPassDeclaration.h:223`); caster constants hold 116 slots (`ShadowPass.h:40-42`); M29's cache keeps the atlas and the points, never a cascade (`:270-277`); `ShadowRenderInputs` ends with M54's terrain inputs (`:279-332`); the casters are prepared only when the view has a shadowed light (`SceneRenderer.cpp:2064-2101`); directional casters above a map's near plane are pancaked (`ShadowPass.h:352-354`).
  - **Fog** is applied per pass (Architecture §8.3 "Fog", `Docs/Architecture.md:1352`); **MaterialParameters** has no roughness and reaches meshes only (`Docs/Backlog.md:404`).
  - **Islands.** A placement leaves out an island's `UniquePerScene` components (`Scene/SubScenes.h:35-37`), six today (Fog, Navigation, Wind and three in Rendering); an island's edit view takes the world's Fog and Wind (`Scene/RenderContextExtraction.cpp:432-441`).
- **The phase 11 milestones M61 meets** (ADR 0060 decision 2 and its phase 11 ledger; the train order M62, M63, M60, M59, M61):
  - **M59 (S10) lands right before M61** and owns the mesh pipelines' surface functions, the forward layout, the particle pass and `RenderSnapshot.h` for the phase. ADR 0080 ("What M59 leaves for M61"): `ApplyDecals` at the end of both `EvaluateSurface`s; b9, t23 to t27 and s3 in the forward, prepass and terrain prepass layouts (`MakeForwardSetDesc`, `SceneRenderer.cpp:2703-2747`, and the mirror's and the water's sets following) and in the Scene, Terrain and Water descriptions' `ConstantBuffers` lists; the `Decals` category, the 21st; `Trail` after `ParticleLook`; trails as `ParticlePassQuad`s after the emitters' runs, with no Particles pipeline, vertex or shader change; `StepTrails` and its orphan sweep in `ParticleSystem::Step`, outside the emitter guard (`ParticleSystem.cpp:88-89`), so a scene with trails and no emitter steps them; four view-summary fields; the snapshot's `Decals`, `Trails`, `TrailPoints` after `TextureViews`; its sentence in `PlaySession.h`'s Particles phase comment; the two registration adjacency checks amended for `Trail`. M61 appends after each.
  - **M60 (S08) lands third.** It owns Tonemap and HdrPost's `DepthOfField` alone this phase (the lead's decision): rain and lit particles draw in the Sprites stage, before HdrPost, so TAA, bloom and exposure see them. **M61 changes neither Tonemap nor HdrPost.** It meets M60 only in the shared lists: the pipeline totals (102 at M60's merge), `stats.get`'s top level (`particleCollisions` after M60's `photos`), `Shaders.json` and the goldens.
  - **M62 (S14 part 2) lands first** and owns `Session/PlaySession.{h,cpp}` for the phase; M61's one line there (`PlaySession.cpp:2019`) and its comment sentence follow M62's hunks. **M63** shares no file region with M61.
  - **M64 (S11 part 2, phase 12):** froxel fog through `Common/Fog.slang`, which M61's two programs reach by include. M61 leaves it room (decision 3F) and plans nothing of it.
- **Corrections to the brief** (to the Skerries session through the product owner at the phase's end):
  1. **The cap.** 4,096 particles an emitter is a code constant, and it stays; rain and snow take a GPU path of up to 65,536 drops (ADR 0060 decision 9).
  2. **Wet ground.** Terrains take no `MaterialParameters`, so wetness is scene-wide: `Weather.Wetness` (decision 9).
  3. **Collision.** The depth buffer does not fit CPU particles. Rain stops at an occlusion map on the GPU; emitter particles collide on the CPU with terrains, water and a plane, never meshes (decision 9).
  4. **What stops rain:** what casts a shadow (the shadow casters) and every terrain. A roof whose mesh casts no shadow lets the rain through.
  5. **The beam through the rain** is volumetric light, M64's. M61 lights the drops by the lamp, so the beam's cone shows on the rain itself.
  6. **"Rising with the rain"** is the game's: a script ramps `Weather.Wetness` (and `Rate`) in `OnFixedUpdate`; a frame-phase write reaches the state hash like any scene data.
  7. **Lightning** is the game's (a directional light's intensity and the Sky); no engine feature.
  8. **Splashes** land on what the occlusion map holds; rain falling on the sea stops at its base plane without a splash.
  9. **A look is Unlit until a game sets it Lit.** `ParticleLook.Lighting` is appended at version 1 with the default `Unlit`, so World Tree's and Skerries' looks, and every new one, draw as before until set; a game opts its spray and smoke into `Lit`. The two new fields are written in every scene's canonical form, so every replay whose scene, or a scene it loads, holds a `ParticleLook` re-records once at 0.12.0 in the game's own session (decision 6).

## Decisions

### 1. Scope

S11 part 1, as one milestone M61 in phase 11, after M59 (ADR 0060 decision 2, the forward layout): **last** in phase 11's fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger), so it takes the last lander's duties (decision 7). It delivers:
- `Weather` (GPU rain and snow over an occlusion map, splashes, scene-wide wetness) and `ParticleWorld` (CPU collision with terrains, water and a plane, bounce, sub-emitters, the scene wind), and the registry enums `WeatherPrecipitation`, `ParticleCollisionResponse` and `ParticleLighting`;
- lit particles: `ParticleLook`'s `Lighting` (Unlit by default) and `Anisotropy`, appended at version 1 with no migration;
- the `PrecipitationOcclusion` face in the shadows, the `Precipitation` pass and program, two lit Particles pipelines, wetness in the mesh and terrain surface functions;
- one validation code, stats, three perf metrics, two goldens and FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing):
- volumetric light (M64, phase 12); screen-space rain on the lens; lightning as a feature;
- puddles, ripples on puddles, snow cover building up, regional (non-scene-wide) wetness;
- splashes and rain rings on water; particle collision with meshes or against the depth buffer;
- particles casting shadows; lit particles with a normal or a self-shadowing volume;
- precipitation in mirror views, texture views and probe captures;
- a GPU simulation of emitter particles; a raised per-emitter cap.

**Accepted at landing** (§6):
- Only shadow casters and terrains stop rain; the occlusion map covers the box round the camera, and beyond it every surface facing up is exposed.
- The fall direction follows the steady wind (no gusts), its slant capped at 45°; gusts tilt each streak without moving it.
- Wetness wets every Opaque and Mask surface by facing and exposure; Blend surfaces, sprites, particles, text and the UI stay dry.
- A lit particle is shaded at its quad's corners, without a normal; drops are lit the same way.
- Drops and splashes in edit scenes freeze at time 0; a world pause holds them.
- A collision samples a particle's centre against the ground under it, once per step.
- `MaxParticlesPerEmitter` stays 4,096: rain and snow are the GPU path for many particles.

### 2. Structure: one milestone, four waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 11 | M61 | Weather | S11 part 1 | after M59 (ADR 0060 decision 2, the forward layout): **last** in phase 11's fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger): its merge adapts over M59's hunks (about half a session, the landing's) and sets the pipeline totals to 108; as the last lander it sets `EngineVersionString` 0.12.0, regenerates FeatureTest (its three look scenes re-saved), renders the six editor-UI images under the "Decals" and "Weather" Stats rows and regenerates the references | phase 11's batch gate, `CI.py --require-clang-cl` | ~9.75 (W61.1 ~2.25, W61.2 ~3, +0.5 at risk, W61.3 ~2, W61.4 ~1.5, +0.5 at the landing) |

One builder, on `milestone/m61` in `D:/Engine/.claude/worktrees/m61`, works the waves in order. No contract (ADR 0060 decision 7).
- **W61.1, the components and the CPU (~2.25):** `Weather`, `ParticleWorld`, `ParticleLook`'s two appended fields (version 1, no migration), the three enums; `ParticleSystem`'s assets, tick-major stepping (at its merge M59's `StepTrails` call and sweep stay last in `Step`, outside the emitter guard; decision 3B), collisions, bounce, wind and sub-emits, their digests and stats; `RenderWeather` and the emitter item's lighting in extraction; the island rules; the validation code and its fixture; the CPU cases. Its first checkpoint fixes, M42's way, what a contract would freeze: the component fields, `RenderWeather`, `ParticleEmitterItem`'s members, `WeatherConstants`' layout and the two forward registers, b10 and t28 (the ledger's: M59's b9, t23 to t27 and s3 are below them on the merged tree, so M61's merge renumbers nothing; on its branch t23 to t27 are a gap, legal as t4 and t7 are today). Nothing draws them until W61.2, so every image stays byte-identical.
- **W61.2, the occlusion face and the precipitation (GPU; ~3, +0.5 at risk):** the forward and prepass layouts' two registers, `WeatherConstants`, the `PrecipitationOcclusion` face in `ShadowPass` with its cache, the `Precipitation` program and pass, splashes, velocity, the views' rules, device loss, out of memory, the gpu cases, a filtered golden run proving the 70 goldens byte-identical.
- **W61.3, wetness and lit particles (GPU; ~2):** `Common/Wetness.slang` in both surface functions, `Common/ParticleLighting.slang`, the Particles program's `PARTICLE_LIT` permutation and its two pipelines, the gpu cases, the filtered golden run again.
- **W61.4, coverage, tools and documents (~1.5):** FeatureTest's scaffolds (suite, goldens; `ParticleLook.jsonl`'s one look set Lit, decision 3K), the golden images, `test_weather.py`, Perf.py's part, Architecture, the Backlog, the skills and the generated references.

### 3. Design defaults: M61 Weather

**What M61 adds:** two components, a category, three registry enums, two fields on `ParticleLook` (at version 1); two pass declarations, two stats rows, four pipelines, one program and one permutation; one shared struct; two forward-set registers; snapshot members; one validation code; four stats fields; two goldens; three perf metrics.

**What it does not add:** a namespace, function, method or callback, an `IScriptHost` member, an automation method or MCP tool, a settings section, an `AssetType`, a component version, migration or format golden, a `PlaySessionPhase`, a render stage, a `ViewConstants`, `DrawConstants` or `InstanceRecord` member, a draw flag, a state-hash block, a fuzz target, a module or a vendored library.

**A. The components** (version 1 unless named; serialized, script-visible, editor-visible, removable; every field described):
- **`Weather`** (a category of its own, "Weather", the 22nd, registered last by `Scene/Registration/WeatherRegistration.cpp` after M47's Water and M59's `Decals`; `UniquePerScene`, as Wind; no requirement):
  - `Precipitation`: registry enum `WeatherPrecipitation` {`None`, `Rain`, `Snow`}, default `Rain`.
  - `Rate` [0, 1], default 0.5: the share of `MaxPrecipitationDrops` (65,536, a code constant) drawn.
  - `Area` [5, 100] m, default 25: the half side of the box of drops round the camera.
  - `FallSpeed` [0.1, 50] m/s, default 9 (snow about 1).
  - `DropLength` [0, 2] m, default 0.4 (a rain streak; snow ignores it); `DropWidth` [0.001, 0.1] m, default 0.01 (a streak's width, a flake's diameter).
  - `Color` (linear RGBA), default (1, 1, 1, 0.25): albedo and opacity of drops and splashes.
  - `Splashes` (bool, default true) and `SplashSize` [0, 1] m, default 0.15 (rain only).
  - `Wetness` [0, 1], default 0. `Seed` (uint32), default 0.
- **`ParticleWorld`** (Particles, after `ParticleLook` and M59's `Trail`, mid-list; requires `ParticleEmitter`):
  - `CollideTerrain` (true), `CollideWater` (true), `CollidePlane` (false) and `PlaneHeight` (world metres, 0): three bools, since the registry has no flag fields, so gate 1 counts each.
  - `Response`: registry enum `ParticleCollisionResponse` {`Kill`, `Bounce`}, default `Kill`; `Bounce` [0, 1], default 0.3 (along the normal); `Friction` [0, 1], default 0.2 (across it).
  - `SubEmitter` (EntityRef, null: none) and `SubEmitCount` [1, 64], default 4.
  - `WindInfluence` [0, 10] per second, default 0.
- **`ParticleLook`, still version 1** (the lead's decision): `Lighting`, registry enum `ParticleLighting` {`Unlit`, `Lit`}, default `Unlit`; `Anisotropy` [-0.9, 0.9], default 0 (Henyey-Greenstein's g toward the eye), appended after `Intensity` as M55's `RideGround` was to `CharacterController`. No migration, override migration, format golden or `COMPONENT_VERSIONS` entry: a look written before 0.12.0 loads through the defaults as Unlit. The header's rule (`ParticleLookComponent.h:41-42`, "every default reproduces the look of an emitter without a ParticleLook") stands as it is, so a default look still draws byte-identically to none; a game opts its spray and smoke into `Lit`.

**B. `ParticleWorld`'s step** (`Scene/ParticleSystem.{h,cpp}`, `Scene/ParticleSimulation.{h,cpp}`: M26's frozen C26.1 headers, reviewed changes):
- **Assets.** `explicit ParticleSystem(float fixedDelta, AssetManager* assets = nullptr)`, still `explicit` since it stays callable with one argument (CodeStyle): the session passes its asset manager (`PlaySession.cpp:2019`), as `PhysicsSystemSpecification::Assets` does; the golden tests' one-argument form keeps working, without terrains.
- **Tick-major.** `Step` visits each tick from the earliest due one to `tick`, and at each every emitter due then, in canonical order. An emitter's own steps are unchanged, so every state, digest and stat of an emitter without a ParticleWorld is as before; `MaxParticleStepsPerPhase` still bounds each emitter. The rewrite keeps the emitter guard's early return (`ParticleSystem.cpp:88-89`) to the emitter loop only: M59's `StepTrails` and its orphan sweep (ADR 0080 decision 3C) run outside it, last in `Step`, after the ticks, so a scene with trails and no emitter still steps them (the lead's decision; cross-check finding 1).
- **The world.** Once per phase, a `ParticleWorldContext`: the effectively enabled Terrains in canonical order with their loaded heightfields, extents, world matrices and inverses (a heightfield not loaded: that terrain is skipped), the waters (`CollectSceneWaters`) and the Wind (`FindSceneWind`). A step at tick k reads the waters and the wind at world time k × FixedDelta.
- **A step with a ParticleWorld**, inside M26's order: step 1 adds, after drag and before the move, `v.xz += (w.xz − v.xz) min(1, WindInfluence dt)` with `w` the wind at the particle; after the move, the ground at its world X and Z is the highest of the enabled grounds there: a terrain's surface (`SampleTerrainHeight`, holes respected), the water's (`SampleSceneWater`), `PlaneHeight`. Below it, `Kill` removes the particle (survivors keep their order) and `Bounce` puts it on the surface with its velocity reflected about the ground's normal (the terrain triangle's, the water's, +Y), `Bounce` along it, `1 − Friction` across it. A Local emitter's particles are tested in world space through its world matrix at the step. A terrain is sampled only inside its world box, a water only below its highest crest (base plus its amplitudes' sum).
- **Sub-emits.** Each contact of an emitter whose `SubEmitter` holds a ParticleEmitter queues `SubEmitCount` emits at the contact point, stamped with tick k, in the sub-emitter's state (`PositionedEmits`). The sub-emitter spawns them at its first step after k, in order, each particle starting at the point with the sub-emitter's own shape, direction, speed, lifetime and size draws (its rotation kept; a Local sub-emitter takes the point into its space); past its `MaxParticles` they are dropped and counted in `Capped`. So a contact at tick k spawns at tick k + 1, whatever the emitters' canonical order and the ticks a frame runs.
- **Digest.** `ComputeParticleDigest` appends a state's pending `PositionedEmits` (positions and ticks) only when it has any. `ParticleSystemStats` appends `Collisions` and `SubEmits` after M59's `Trails` and `TrailPoints`.
- **The phase's comment.** `PlaySession.h:147-151`, the Particles phase's comment (text only, no `PlaySession.cpp` change), takes M61's sentence after M59's: the steps run tick-major, with collisions against terrains, water and a plane and sub-emits spawned at the tick after their contact, still writing nothing the state hash covers.
- DetMath and IEEE-exact operations with sqrt only; it never reads or writes the physics world or the state hash (ADR 0037 decision 5 kept).

**C. Lit particles:**
- **The program.** `Particles.slang` gains the permutation `PARTICLE_LIT` (`Shaders.json`, as Terrain's `TERRAIN_HOLES`) and the vertex entry `VSLit`: set 0 the forward view layout (`ParticlePass::Create` takes it, as `TerrainPass::Create`), set 1 the particle texture, its sampler and SceneDepth. `PSColor`, `PSAdditive` and `ParticlesVelocity` are unchanged: a Lit run differs from an Unlit one only in its vertex colour. Since `PipelineFactory` refuses a layout item no entry of the program declares (`Graphics/PipelineFactory.cpp:647-652`; `0060:496`), the `PARTICLE_LIT` permutation declares every item of the forward view layout, those it does not read included: on its branch its own b10 and t28; at its merge M59's b9, t23 to t27 and s3 too, by including `Common/Decals.slang` as Water does (the ledger's declaring rule; cross-check finding 5). The unlit permutation keeps today's layout.
- **The light at a vertex** (`Common/ParticleLighting.slang`, new): the lights of the vertex's cluster (its clip position's pixel and view depth, clamped to the grid), the sun's cascades and the spot and point shadows included, each times Henyey-Greenstein's phase of `Anisotropy` between the light and the eye, normalized to 1 at 0; plus the ambient term of the view's SH9 (or a Sky's IBL) and the irradiance volumes inside their boxes, with no normal. The colour is the texel times the vertex colour times that light over π, times `Intensity`; fogged as today.
- **The pass.** Pipelines `ParticlesAlphaLit` and `ParticlesAdditiveLit` appended (`ParticlePass::PipelineCount` 3 to 5; M59 adds none). `ParticlePassRun` appends `Lit` and `Anisotropy`, runs splitting where they change; `ParticlePassInputs` appends `ForwardSet`; at its merge these members follow M59's `ParticlePassQuad::EndColor`, and its lit runs' code M59's trail runs (`ParticlePass.h:104-121`; the ledger's regions). Mirrors light a particle with the mirror's forward set. An Unlit run keeps today's pipelines and bytes.

**D. Rain and snow** (`Renderer/PrecipitationPass.{h,cpp}`, `Renderer/Weather.{h,cpp}`, `Passes/Precipitation.slang`, all new):
- **The drops** are a pure function of (`Seed`, the drop's index, the world time, the camera's cell): each base point hashed in a world-anchored periodic box of side 2 × `Area`, wrapped into the box round the camera, falling at `FallSpeed` along the fall direction. Every time the shader reads is a phase the CPU folds in double, as Architecture §8.3 "Wind" does (`Docs/Architecture.md:1281`), so a long session keeps float precision. Rain: a streak of `DropLength` by `DropWidth` along its fall, turned to face the camera; Snow: a soft disc of `DropWidth` swaying about its line. `round(Rate × MaxPrecipitationDrops)` drops in one instanced draw: not GPU-driven rendering (ADR 0028 decision 2's cut stands).
- **The fall direction** is −Y slanted by the scene Wind's steady velocity (direction times `Strength`, no gusts) over `FallSpeed`, the slant capped at 45°; the gusts (`Common/Wind.slang` at the drop) tilt each streak but never move it, so a drop stays where the occlusion map expects it.
- **The occlusion face.** An orthographic D32 map of `PrecipitationOcclusionSize` (1,024²) texels per view, looking along the fall direction over a box of side 3 × `Area` centred on the camera's position snapped to a grid of `Area` / 2 in the fall direction's frame, so it moves when the camera crosses a cell, not a texel. It holds the view's shadow casters (dynamic and static, M49's scatter among the static), drawn unswayed with the pass's calm WindConstants, and every terrain the camera's layers keep, whatever its `CastShadows`, its holes cut; casters above its near plane pancake onto it. `ShadowPass::Record` records it in a `PrecipitationOcclusion` row after `TerrainShadows`, its caster constants in a 117th slot. M29's rule keeps it: `ShadowMapCache::Precipitation` holds the signature of its view-projection and its dynamic, static and terrain draws, the render's wind left out, so a still scene, and a camera inside one cell, redraw nothing. A view draws it when its Weather has drops or wetness.
- **Drops stop** at the occluder at their point (their depth along the fall against the map's, within a texel's bias), at the base plane of the view's Ocean, and at the box; beyond the map nothing occludes.
- **Splashes** (Rain with `Splashes`): `round(Rate × MaxPrecipitationSplashes)` (4,096) slots, each hashed per slot of 0.25 s, offset by its own phase, to a point of the box; its height the occluder's top there, which the vertex shader reads from the map; none where the map is empty or beyond it. A crown of `SplashSize` that grows and fades over its slot.
- **Lit and fogged.** Drops and splashes are lit at their vertices through `Common/ParticleLighting.slang` with a fixed phase (Rain 0.6, Snow 0.2), times `Color`, and fogged as Alpha particles.
- **The pass.** `Precipitation`, in the Sprites stage after `Particles` and M59's trails: program `Precipitation`, set 0 the forward view layout, every item of which `Precipitation.slang` declares (M59's seven by including `Common/Decals.slang` at the merge, as `PARTICLE_LIT` does); `PrecipitationColor` (drops, then splashes, two instanced draws into SceneColor, SceneDepth tested and not written, straight alpha) and, with TAA, `PrecipitationVelocity` (the drops' motion from the previous render's time, which `SceneRendererState` keeps per view, reset with the temporal history).
- **Views.** A Lit view with a camera outside the wireframe: the scene and game views, in edit scenes at time 0 (Q7), in play on the world's clock. Mirror views, texture views, probe captures and data views draw none; a mirror wets with its main view's map and constants; texture views bind the neutral map (all exposed); probe captures clear the snapshot's Weather (`Renderer/ProbeCapture.cpp:374-397`, after M59's `Decals`, `Trails` and `TrailPoints` lines at the merge), so a bake is dry.
- **Placement** (§8.14): the pass and its two pipelines in `SceneRendererPipelines` (place 1); the occlusion target, its framebuffer and `WeatherConstants` in `SceneRendererState` (place 2), created at a view's first Weather through `RetryAfterTrim` and released and recreated with the shadow targets; a loss recreates them.

**E. Wetness** (`Common/Wetness.slang`, new):
- At the end of `EvaluateSurface` in `Scene.slang` (`:368-426`) and in `Terrain.slang` (`:611`), after M59's decals: with a Weather and `Wetness` w above 0, the exposure is e = w × smoothstep(0.3, 0.8, the geometric normal's y) × the occlusion map's verdict (1 under the open sky, within a texel's bias of the occluder, or beyond the map; 0 below an occluder; filtered over 2 × 2 texels). A dielectric's base colour takes `× (1 − 0.5 e (1 − Metallic) PerceptualRoughness)`; every roughness moves toward 0.1 by e, never above its dry value. W61.3 may tune the constants, recorded.
- The prepass, the forward pass and picking share the function, so SceneRoughness carries the wet roughness and SSR reflects the wet ground. A uniform branch: without a Weather, or at w 0, a surface runs exactly today's arithmetic. Blend materials stay dry.

**F. Layouts, programs and pipelines:**
- **`Shared/WeatherConstants.h`** (new; 256 bytes, UNVERIFIED until W61.1's checkpoint): the occlusion view-projection, the fall direction, the folded phases of this and the previous render, the box, the counts, `DropLength`, `DropWidth`, `Color`, `SplashSize`, `Wetness`, `Precipitation`, `Seed`, the Ocean's base height and flags (weather, occlusion, ocean).
- **Two registers** in the forward set 0, the mesh prepass and picking set 0 and the terrain prepass's view layout (`MakeTerrainPrepassViewLayout`, `Renderer/TerrainPass.cpp:108-117`) alike: `WeatherConstantsRegister` b10 and `PrecipitationOcclusionRegister` t28, after M59's b9, t23 to t27 and s3, taken on its branch from W61.1's first checkpoint, so its merge renumbers nothing (the lead's decision; t23 to t27 are a gap on its branch, legal as t4 and t7 are today, `ForwardPipelines.h:39-55`); t4, t7 and s4 stay unallocated. `MakeForwardSetDesc` binds them after M59's items, and the mirror's and the water's sets likewise; the Scene, Terrain and Water descriptions' `ConstantBuffers` lists (`Renderer/WaterPass.cpp:95-105`) take b10's size after M59's b9; Water declares them unread. Every forward and prepass pipeline's layout changes: "Shaders: LayoutsMatchReflection" follows.
- **Declarations:** `PrecipitationOcclusion` (Shadows, after `TerrainShadows`: no pipeline, its row and its target, drawn with the six caster pipelines and TerrainShadow); `Particles` 3 to 5; `Precipitation` (Sprites, after `Particles`: 2 pipelines, program `Precipitation`, its row). `ShadowPass::PipelineCount` stays 6.
- **M64's room.** `WeatherConstants` holds nothing M64 needs; M64's lookup goes into `Fog.slang`, which `Precipitation.slang` and `Particles.slang` include, so M61 adds no fog code. `RenderWeather` is in the snapshot for M64 to read.

**G. Extraction and the snapshot** (`Renderer/RenderSnapshot.h`, frozen, appended):
- `RenderWeather` (new, after `RenderWind`, `:909-920`): `Enabled`, the component's fields, `Time` (the request's `SimulationTime`) and `Entity`; `RenderSnapshot::Weather` after M59's last member (today's last, `TextureViews`, `:1152`). `Scene/Weather.{h,cpp}` (new): `FindSceneWeather`, as `FindSceneWind` (the lowest UUID among duplicates). Extraction fills it after Wind (`Scene/RenderExtraction.cpp:1252-1256`).
- `ParticleEmitterItem` appends `Lit` and `Anisotropy` after `LayerMask` (`RenderSnapshot.h:742`), from the look (`RenderExtraction.cpp:242-264`); M59 adds no member to it.
- **Islands.** A placement leaves an island's Weather out (`UniquePerScene`); an island's edit view takes the world's (`RenderContextExtraction.cpp:437-441`'s Wind rule, after M59's decal lines in that file); `SubScenes.h`'s list and `SUBSCENE_SETTINGS_IGNORED`'s description (`ProjectValidator.cpp:653-657`) name Weather.

**H. Validation** (`Scene/ParticleWorldValidation.{h,cpp}`: `FindParticleWorldIssues(scene)`, its own array `ParticleWorldDiagnosticCodes` (1)):
- `PARTICLE_SUBEMITTER_INVALID` (Warning, not fixable): a `ParticleWorld` whose `SubEmitter` names no entity holding a `ParticleEmitter`, or its own entity: nothing is sub-emitted.
- Appended to both tables after phase 11's earlier codes (M62's `NAV_AGENT_INVALID`, M60's `RENDER_CAMERA_LENS_IGNORED`, M59's `RENDER_DECAL_INVALID`): the 101st and the last; its fixture directory the 110th; checked inside `CheckSprites` (`ProjectValidator.cpp:1426`) beside M33's `PARTICLE_FRAME_OUT_OF_RANGE`, so `CheckScene` gains no call. A second Weather is `SCENE_DUPLICATE_UNIQUE_COMPONENT`'s.

**I. Scripts, automation and the editor:**
- **Scripts.** No function. The generated proxies `Weather` and `ParticleWorld` read and write every field, with `Entity.Weather` and `Entity.ParticleWorld`; `ParticleLook`'s proxy gains its two fields. `Test.GetParticleDigest` pins a ParticleWorld's particles.
- **Automation.** No method: 129 methods and 87 MCP tools stay. `stats.get` gains decision 3J's fields.
- **The editor.** The generic inspector (Add Component's Weather and Particles groups); rain shows frozen in the scene view of an edit scene.

**J. Stats and perf:**
- **Fields.** `RenderStats` and `stats.get`'s view summary append `PrecipitationDrops`, `PrecipitationSplashes` and `LitParticles` after M59's four (58 on M59's tree); `SessionStatistics` and `stats.get`'s top level append `ParticleCollisions` (the last Particles phase's contacts) after `SubSceneEntities` (`Automation/Methods/StatsMethods.h:170`), after M60's `photos` at the merge (25 top-level fields after phase 11). The Stats panel gains a "Weather" row after M59's "Decals". The `PrecipitationOcclusion` row's draws are 0 when the map was kept.
- **Perf.py's `weather` part** (warning-only; budgets UNVERIFIED until W61.4 measures them on `nvidia-62x`), its scenes generated in Perf.py's copy:
  - `weather/Storm/gpuMs` 1.0: the `PrecipitationOcclusion` and `Precipitation` rows at 1920 × 1080, Rate 1 rain with splashes over a generated harbour of roofs and a terrain, the camera crossing a cell every two seconds (the amortized redraw);
  - `particles/Lit/gpuCostMs` 0.3: four emitters of 4,096 Lit Alpha particles less the same Unlit, in `fog/Fog/gpuCostMs`'s cost form, its two sets sampled interleaved in one session, as `terrain/Layers8/gpuCostMs` now is (M54's lesson: a baseline measured apart read a slow GPU state);
  - `particles/World4096/stepMs` 1.0 (CPU): one emitter of 4,096 particles with a ParticleWorld over a 1,025-sample terrain and an Ocean, a Particles phase a tick.

**K. FeatureTest** (IdSeeds 5801 and 5802 in M61's block 5800-5899, the ledger's blocks by milestone number; the scaffolds listed last, after M59's, in the train order; every gate in each mode):
- **`Weather.jsonl`** (5801, `Renderer` none) makes `Weather.scene` and its suite `Assets/Tests/Weather/Weather.test.luau`, bound in `Suites.jsonl` (`Isolation` Case, every mode): a roofed gallery on a holed terrain by an Ocean with a Weather (Rain) and a Wind; emitters with ParticleWorlds against the terrain, the hole, the plane and the sea, Kill and Bounce, a sub-emitter, wind; Lit and Unlit looks with `Anisotropy`; every field leaf off its default somewhere. Its Weather is Snow, the golden `Weather.scene`'s Rain and `ParticlesLit.scene`'s None (a wet deck), so every value of the three enums is in a scene (gate 1b). The suite: proxy reads and writes, the shortcuts, each ParticleWorld emitter's digest pinned after fixed ticks (the same in the Editor, Release and Dist), a particle through the hole, `Test.Screenshot` where `Application.GetStats().RenderAvailable` holds.
- **`GoldenWeather.jsonl`** (5802, `Renderer` none, `GoldenDirectories` `Assets/Scenes/GoldenWeather`) writes `Weather.scene` (a lamp-lit roof and gallery in rain at time 0, splashes on the gallery, wet rock beside dry rock under the roof) and `ParticlesLit.scene` (sea spray at dusk under a Sky's low sun, a Lit row beside an Unlit one, a lamp).
- **The look scenes.** `GoldenParticleLook.jsonl` (3002) needs no edit: its looks stay Unlit by default, so the `ParticleLook` and `ParticlesInFog` goldens stay byte-identical. `ParticleLook.jsonl` (3001, not a golden scaffold) sets `Lighting` Lit and an `Anisotropy` on one of its three looks, so its suite's claim that the looks hold every field off its default (`Api/ParticleLook.test.luau:2-3`) stays true, and the suite reads and writes the two fields through the proxy; no digest it pins moves (the look's lighting is no part of the particle digest). The regeneration on the merged tree re-saves `ParticleLook.scene` and the two `GoldenParticleLook` scenes with the two fields in their canonical form; none is a replay's scene, so no committed hash moves.
- **No replay:** nothing M61 adds reaches the state hash; the suite's digests pin the CPU part in every mode.
- **Gates:** 1, 1b, 2, 4, 6 (the fixture), 7 (every description); nothing new for 3, 5, 8 or 9.

**L. Python.** `Tests/Automation/test_weather.py`: a Weather and a ParticleWorld through `edit.batch`; `component_schema` reports both and ParticleLook's two fields; in play, `stats.get`'s `particleCollisions` above 0 for an emitter over a plane; with `require_gpu()`, `precipitationDrops` and `precipitationSplashes` above 0 in a rendering editor's game view, and a `viewport.screenshot` whose region under the roof matches the same view with `Rate` 0. `Tests/Automation/test_particle_look.py:65-66` pins `ParticleLook`'s field list whole: M61 appends `Lighting` and `Anisotropy` to it in place and runs it with `test_weather.py` (the ledger's rule: a lander that appends a field to an existing component or result greps `Tests/` and `Tools/MCP/tests` for the struct's pinned members first; cross-check finding 8).

**M. Documents:**
- **Architecture:** §5.3 (Weather, ParticleWorld, ParticleLook rows), §5.7 step 3a (tick-major, collisions, sub-emits), §8.2 (`RenderWeather`), §8.3 (the Precipitation and PrecipitationOcclusion rows; "Weather" and "Wetness" paragraphs; lit particles), §8.4 (`WeatherConstants`, the two registers, the lit layout), §8.7 (the occlusion face), §11.5 (`ParticleEmitter`'s row: collisions and sub-emits), §13.5 and §13.7 (the stats fields, the code), §15.4 (the goldens), §15.5 (the scene's row).
- **The Roadmap's M61 section; `Docs/Backlog.md`** §2 and §6 (decision 1); §2's lit-smoke row (`:99`) closed, §6's collision row (`:377`) amended, §2's wind row (`:166`) narrowed; §1's M61 row's landed note.
- **Header comments** of `ParticleSystem.h`, `ParticleSimulation.h`, `ParticleLookComponent.h` (the two fields; the rule at `:41-42` unchanged), `ParticlePass.h`, `ShadowPass.h`, `ForwardPipelines.h`, `RenderSnapshot.h`, `RenderPassDeclaration.h` (the total's comment: its sentence after M59's, the total 108), `SceneRenderer.h` (`:213-224`'s list, the total 108), `PlaySession.h` (the Particles phase's sentence after M59's, decision 3B), `Scene.slang`, `Terrain.slang` and `Particles.slang`.
- **The skills:** game-building's `effects.md` (Weather, wetness and its ramp in `OnFixedUpdate`, lit looks opted in by `Lighting` Lit, ParticleWorld, the 4,096 cap), after M59's sections; game-debugging's `SKILL.md`, one line of at most 300 bytes, the last in the phase's train order (rain under a roof that casts no shadow), its detail in `validation-codes.md` or a page; at its merge M61 runs "DocExamples: every skill document has the docs.get frontmatter and fits inline", the last check of the file on the merged tree (about 1,753 bytes left at `e0d7bde1` for the phase's five lines); `validation-codes.md`'s row for its code; golden-images' scene list after M59's. luau-gameplay is not touched: its `SKILL.md` has about 37 bytes left and the ledger allocates no index bytes, so a lander that must name its topic there trims at least as many bytes from the index first, in the same commit, and runs the DocExamples case.
- **The generated references.**

### 4. The research's questions, decided

The owner took the research's recommendations (ADR 0060, "The owner's answers" 6 and 8):
1. **Q3: reopen 2a and 2f.** Lit particles here; volumetric light in M64.
2. **Q7: rain in edit scenes** is frozen at time 0.

The choices the research and ADR 0060 decision 4 left open:
3. **The occlusion map's registers.** The research's t21 (`sky.md:350`) is M43's static records'; b10 and t28, after M59's, taken on M61's branch from its first checkpoint (the lead's decision 6), never the free t4 or t7.
4. **The occlusion face moves by cells of `Area` / 2,** not texel-snapped like the cascades (the research's): a walking camera would redraw it every frame.
5. **`Lighting` defaults to Unlit, at version 1** (the lead's decision): appended as a field, M55's `RideGround` way, keeping M33's rule that a default look draws exactly as no look (`ParticleLookComponent.h:41-42`); a game opts its spray and smoke into Lit. This amends ADR 0060 decisions 4 and 6's M61 rows (no ParticleLook 2; amended in phase 11's documents commit) and drops the migration, the override migration and the format golden. Rejected: a Lit default with a component version 2 whose migration writes Unlit (the draft's, after Terrain 2's `CastShadows` precedent), which would make every new smoke lit but break M33's rule for new looks and cost a migration and a format golden for no image the games need now.
6. **Lit at the quad's corners,** not one evaluation a particle (the research's): `ParticleVertex` gains no centre.
7. **Lit pipelines are a permutation** of the Particles program on the forward set 0, the research's two pipelines without a new program.
8. **Weather in a category of its own,** not Rendering (the research's): an append, like M46's Wind and M47's Water, with no mid-list shift.
9. **Splashes on occluders only** (the research's water splashes become a §2 row); rain stops at the Ocean's base plane.
10. **Wetness in the prepass too** (an addition): SceneRoughness must carry it, or SSR composites dry roughness over wet ground.
11. **Tick-major stepping** (an addition): a sub-emit made by a later emitter would otherwise spawn at a frame-dependent tick.
12. **Three ground bools,** not a flags field (the registry has none); **the fall direction from the steady wind,** gusts tilting streaks only (the research left gusts open).
13. **No precipitation in mirrors and texture views** (an addition, as M59's decals in mirrors).
14. **A CPU perf metric** for ParticleWorld (an addition): the research's risk "ground sampling per particle per step" (`sky.md:487`).
15. **`MaxParticlesPerEmitter` stays 4,096** (4f); **Weather has no wind field** (4g).

### 5. Approvals

None. No library is downloaded or vendored (ADR 0060 decision 5); the splash and flake shapes are procedural.

### 6. Determinism, platforms and goldens

- **Determinism.** No committed hash moves. Weather and ParticleWorld are new components no tracked scene holds. `ParticleLook`'s two fields are written in the canonical form (`ParticleLook.scene:94-107` writes every field) and the scene block hashes it (`SceneSerializer::SaveToString`, `Session/PlaySession.cpp:2493`), so every scene holding a `ParticleLook` hashes differently from 0.12.0 on, as M55's `RideGround` moved every scene with a character. No tracked replay's scene, nor a scene a replayed script loads, holds one: FeatureTest's three scenes with looks (`ParticleLook`, `GoldenParticleLook/ParticleLook`, `GoldenParticleLook/ParticlesInFog`) are re-saved by the regeneration and none is a replay's scene; `WorldPause.replay`'s scene and RollingBall's hold emitters without looks; no `.prefab` holds a look; `SceneImporter` and `PrefabImporter` stay at version 1 (a cached artifact without the fields loads through their defaults to the same scene). Rain and snow are a pure function of the seed, the index, the world time and the cell: captures and lockstep goldens are exact. ParticleWorld's particles are runtime state, never hashed, pinned by digests in both unit runs and the suite's three modes. Tick-major stepping leaves every existing digest unchanged ("ParticleSimulation: a seeded emitter's particles hash to their committed digest in every configuration" kept).
- **`project.upgrade`.** None: no settings section, component version or migration. FeatureTest's three look scenes are re-saved by the regeneration (decision 3K). The demos hold no `ParticleLook`: no demo upgrade. **World Tree and Skerries** (ADR 0060 decision 6, amended in phase 11's documents commit), in their own sessions through the product owner: every replay whose scene, or a scene it loads, holds a `ParticleLook` re-records once at 0.12.0, and the games opt their spray and smoke into `Lighting` Lit by choice.
- **Platforms.** Windows only is verified (ADR 0028 decision 10). No device feature: D32 and the depth clamp's fallback exist.
- **Goldens.** Two new, `Golden: Weather` and `Golden: ParticlesLit`: 70 to 72 on its branch, 75 after phase 11 (M60's one and M59's two before them). Every existing golden stays byte-identical (`ParticleLook` and `ParticlesInFog` included: their looks stay Unlit by default; M60's `CameraLens` and M59's `Decals` and `Trails` included on the merged tree), the six editor-UI images included unless the Stats panel's "Decals" or "Weather" row reaches `EditorDesignSupporting1600x900` (rendered and reviewed by M61 at the landing, as M54's "Terrain" row was). A drift is a bug, never a golden update.
- **Fuzz.** No reader, no target (54 today, 55 after phase 11 with M63's `InputBindingsFile`; the bound 56: `Tests/Automation/test_hardening.py:345-346`). Seeds: `Tests/Data/Scenes/AllComponents.scene` gains Weather, ParticleWorld and a Lit ParticleLook, with the `ParticleEmitter` they require (the scene holds none today) ("SceneSerializer: 10,000 seeded mutations of a scene file never crash", `SceneSerializerTests.cpp:376`), after the earlier landers' components.

### 7. Process

- **One builder** in its own worktree, the four waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Frozen headers.** `ParticleSystem.h`, `ParticleSimulation.h` (C26.1), `RenderSnapshot.h`, `RenderPassDeclaration.h`, `ShadowPass.h` and `PlaySession.h` (its Particles phase's comment, text only) change only as decision 3 names, as reviewed changes.
- **GPU discipline.** W61.2 to W61.4 use the GPU: filtered gpu, golden and automation runs, under the machine locks.
- **Checkpoint commits** run their targeted checks.
- **The landing.** Phase 11's one batch, in the fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger), M61 **last**, right after M59, with one merge review. **Its merge** (adaptation commits, reviewed in the merge review, about half a session; the ledger's merge-train step 6):
  - its b10 and t28 already after M59's items in the three layouts (the terrain prepass's view layout, `TerrainPass.cpp:108-117`, included), `MakeForwardSetDesc`, the mirror's and the water's sets and the Scene, Terrain and Water `ConstantBuffers` lists; M59's seven items declared in `Particles.slang` (`PARTICLE_LIT`) and `Precipitation.slang` by including `Common/Decals.slang`;
  - its wetness after M59's `ApplyDecals` in both surface functions; its lit runs after M59's trail runs; `ParticleSystem::Step` tick-major with M59's `StepTrails` and its sweep outside the emitter guard, last;
  - its stats after M59's, its "Weather" panel row after "Decals", `particleCollisions` after M60's `photos`, its snapshot member after M59's, `snapshot.Weather` cleared after M59's lines in `ProbeCapture.cpp`, the context Weather after M59's lines in `RenderContextExtraction.cpp`, its sentence after M59's in `PlaySession.h`'s Particles phase comment and its line in `PlaySession.cpp` (`:2019`) after M62's hunks;
  - the two registration adjacency checks amended again in place ("ParticlesRegistration: the ParticleLook follows the ParticleEmitter in Particles, requiring it", `ParticlesRegistrationTests.cpp:88-89`, and "ProbesRegistration: the probes are registered after the ParticleEmitter, a reflection probe's data an Environment", `ProbesRegistrationTests.cpp:39`): `IrradianceVolume` follows the Particles category's last component, `ParticleWorld` after M59's `Trail` (kept, not weakened; cross-check finding 6); `test_particle_look.py`'s field list;
  - the pipeline totals at 108 and 57 rows (`RenderPassDeclarationTests.cpp:132-138`, `:380`, `:413`, `:492`; `SceneRendererTests.cpp:478`, `:486-487`, `:498`, `:504`), 44 declarations and 40 programs.

  It runs the particle and weather unit cases (the `ParticleSimulation:*` digests in Debug and Release), the scene and bindings fuzz cases at Debug scale, the filtered gpu cases at Vulkan 1.4 and 1.3, the filtered golden run (`Weather`, `ParticlesLit` new; every other byte-identical, `ParticleLook`, `ParticlesInFog`, `Decals`, `Trails` and `CameraLens` included), `test_weather.py` and `test_particle_look.py`. **Then the last lander's duties** on the merged tree:
  - `EngineVersionString` 0.12.0 (`Core/BuildId.h:43`), and FeatureTest regenerated with `Scaffold.py`, which re-records every replay at 0.12.0 at its kept hash (M62's, M63's and M60's three new ones among them) and re-saves `ParticleLook.scene` and the two `GoldenParticleLook` scenes with `Lighting` and `Anisotropy`; then `--check`;
  - no demo upgrade: RollingBall, Tetris, Breakout and NativeTest hold no `ParticleLook`, navigation component or `CharacterController` and take no settings change; the games suite's upgrade dry run confirms it;
  - the six editor-UI goldens rendered on the merged tree: M59's "Decals" and M61's "Weather" Stats rows may reach `EditorDesignSupporting1600x900`; a changed image is regenerated and reviewed with the golden-images skill, never merged as a file;
  - `SceneRenderer.h:213-224`'s list and the declaration header's comment at 108; game-debugging's `SKILL.md` "fits inline" DocExamples case; then the references.

  The gate is `CI.py --require-clang-cl` (ADR 0060 decision 7), after the merge review's findings are fixed and the Debug gpu bound measured (the ledger's gate step: the merged tree's per-case pipeline-creation median, 108 against main's 99, and one cap's filtered Debug gpu time; above 3,000 s a cap projected, the lead decides a raise of the bound, an amendment of ADR 0039 decision 5, never a skipped case). The hardening runs once, at phase 12's last lander.

### 8. Reservation needs

Today's values are read at `e0d7bde1`. "+" counts M61's own, on its branch. ADR 0060's "Phase 11 reservation ledger" is the rule: it gives the merged totals and places M61's entries last in the train order, after M62's, M63's, M60's and M59's. As the last lander, M61's merge brings each count to its total **after phase 11**.

| Allocation | Today (`e0d7bde1`) | M61 |
|---|---|---|
| ADR | 0079, phase 11's setup | 0082 |
| Components, categories | 85 in 20 (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:57`, `:973-975`; 20 distinct `.Category`s in `Scene/Registration/`) | +2, +1: `ParticleWorld` after `ParticleLook` and M59's `Trail` (mid-list, `BuiltinComponents.h:149`; the lead's Particles order); `Weather` in a new category "Weather", last (after `Buoyancy`, `:176`, and M59's `Decal`, `DecalSet`; `RegisterWeatherComponents` after M59's `RegisterDecalsComponents`): 87 in 21 on its branch, **93 in 22 after phase 11** (M62's two, M60's one and M59's three before it). The `static_assert`, its comment and the expected name list take them last. `COMPONENT_ORDER` (`MakeValidationFixtures.py:96`, `:100`): `"ParticleWorld"` after M59's `"Trail"`, `"Weather"` after M59's `"DecalSet"`; `COMPONENT_VERSIONS` (`:105`) unchanged (`ParticleLook` stays 1). The adjacency checks `ParticlesRegistrationTests.cpp:88-89` and `ProbesRegistrationTests.cpp:39` amended in place again (`IrradianceVolume` after `ParticleWorld`) |
| `UniquePerScene` | 6 | +1 (Weather): **7** |
| Registry enums | — | `WeatherPrecipitation` {None, Rain, Snow}, `ParticleCollisionResponse` {Kill, Bounce}, `ParticleLighting` {Unlit, Lit}, the last three of phase 11's ten; every value in FeatureTest (gate 1b) |
| Validation codes | 97, the last `TERRAIN_SURFACE_UNUSED` (`ProjectValidator.cpp:301`, `:697-701`; `ProjectValidatorTests.cpp:1404-1410`'s count line and `:1500-1508`'s order chain) | +1 (Warning): `PARTICLE_SUBEMITTER_INVALID`, after M62's `NAV_AGENT_INVALID`, M60's `RENDER_CAMERA_LENS_IGNORED` and M59's `RENDER_DECAL_INVALID`; array `ParticleWorldDiagnosticCodes` (1, `Scene/ParticleWorldValidation.h`), its `.size()` term the count line's last and `codes.back()` `ParticleSubemitterInvalidCode`; inside `CheckSprites` (no new call); its fixture block after `MakeValidationFixtures.py:1266-1272`'s and the phase's earlier three: 98 and 107 fixture directories on its branch, **101, the last `PARTICLE_SUBEMITTER_INVALID`, and 110 after phase 11** |
| Settings sections | 13 | none |
| Script namespaces, proxies | 22; `PerformanceStats` 42 (as ADR 0079 left it) | none (23 namespaces after phase 11, M60's `Photos`); +2 proxies and `Entity` shortcuts, the last of phase 11's eight; `ParticleLook`'s proxy +2 fields |
| `IScriptHost`, callbacks | as phase 10 left them | none |
| Methods, MCP tools | 129 (`Docs/Reference/Methods.json`), 87 (`Tools/MCP/catalog.json`) | none (129 and 87 after phase 11) |
| Stats | `stats.get` view summary 54 fields (ends `TerrainShadowDraws`, `StatsMethods.h:128`), top level 23 (ends `SubSceneEntities`, `:170`); `SessionStatistics` ends `SubSceneEntities` (`Session/SessionStatistics.h:32`); `RenderStats` ends `TerrainShadowDraws` (`Renderer/RenderStats.h:170`); the Stats panel ends "Terrain" (`StatsPanel.cpp:204-205`) | view summary +3 (`precipitationDrops`, `precipitationSplashes`, `litParticles`) after M59's four: 57 on its branch, **61 after phase 11**; top level +1 (`particleCollisions`) after M60's `photos`: 24 on its branch, **25**; `RenderStats` +3 after M59's four (**+7** in phase 11); `SessionStatistics` +1; `ParticleSystemStats` +2 (`Collisions`, `SubEmits`) after M59's `Trails`, `TrailPoints`; Stats panel +1 row, "Weather" after M59's "Decals" (**+2**) |
| Passes, rows, pipelines, programs | 40, 53 (`RenderPassDeclarationTests.cpp:132-138`), 99 (`:380`, `:413`, `:492`; `SceneRendererTests.cpp:478`, `:486-487`, `:498`, `:504`; `SceneRenderer.h:225`'s `StartupPipelineCount`, the class sum `SceneRenderer.cpp:146-152`), 37 (`Resources/Shaders/Shaders.json`) | +2, +2, +4, +1: `PrecipitationOcclusion` after `TerrainShadows` (`RenderPassDeclaration.h:223`); `Particles` 3 to 5 (`:301`); `Precipitation` after `Particles` (M59's trails draw in that row); `ParticlesAlphaLit`, `ParticlesAdditiveLit`, `PrecipitationColor`, `PrecipitationVelocity`; program `Precipitation`; permutation `PARTICLE_LIT`; entry `VSLit`: 42, 55, 103, 38 on its branch; **44, 57, 108, 40 after phase 11** (M60's +1, +1, +3, +1 and M59's +1, +1, +2, +1 before M61's; `MeshPipelineCount` 24), M61 writing every count, the declaration header's comment and `SceneRenderer.h:213-224`'s list at 108. Rows in stage order (the lead's decision): `PrecipitationOcclusion` (Shadows) before M59's `Decals` (DepthNormal's first), `Precipitation` after `Particles` |
| Shadow pass | `PipelineCount` 6; 116 caster slots (`ShadowPass.h:36-42`); `ShadowMapCache` {Full, Half, Atlas} (`:270-277`) | 6; **117** slots (the occlusion face's last); `ShadowMapCache::Precipitation` |
| `ViewConstants`, `DrawConstants`, draw flags, `InstanceRecord` | 512, 16 bytes; 1 to 32; 208 bytes | unchanged (M59's `DrawFlagNoDecals` 64 is M59's) |
| The forward layout and the prepass layouts | forward set 0 as Context lists (`ForwardPipelines.h:39-55`, `:66-125`); the mesh prepass set 0; the terrain prepass's own view layout (`TerrainPass.cpp:108-117`) | +`WeatherConstantsRegister` b10 and `PrecipitationOcclusionRegister` t28 in all three, after M59's b9, t23 to t27 and s3, from W61.1's first checkpoint (no renumbering at the merge; t4, t7 and s4 stay unallocated); the Scene, Terrain and Water `ConstantBuffers` lists (`WaterPass.cpp:95-105`) after M59's b9; Water declares them unread; `PARTICLE_LIT` and `Precipitation` declare every forward item, M59's seven included |
| Shared shader structs | `ShadersTests.cpp`'s list ends with `UiMaskConstants` (`Tests/Source/Engine/Graphics/ShadersTests.cpp:887`) | +`WeatherConstants` (`Shared/WeatherConstants.h`, 256 bytes UNVERIFIED until W61.1's checkpoint) after M60's `DepthOfFieldConstants` and M59's three |
| Snapshot | `ParticleEmitterItem` ends `LayerMask` (`RenderSnapshot.h:742`); `RenderWind` (`:909-920`); `RenderSnapshot` ends `TextureViews` (`:1152`) | `RenderWeather` (new, after `RenderWind`); `ParticleEmitterItem::Lit`, `Anisotropy` after `LayerMask`; `RenderSnapshot::Weather` after M59's `Decals`, `Trails`, `TrailPoints` (`RenderSnapshot.h` M59's for the phase, M61 appending); `SnapshotHeaders` unchanged (4) |
| Formats, state hash | `ParticleLook` 1 (`ParticlesRegistration.cpp:183`) | **`ParticleLook` 1, unchanged**, with `Lighting` and `Anisotropy` appended (no migration or format golden); `SceneImporter` and `PrefabImporter` 1; no hash block. Every scene holding a `ParticleLook` re-hashes (decision 6) |
| Goldens | 70 (`Tests/Golden/nvidia-62x/`) | +2, `Weather` and `ParticlesLit`: 72 on its branch, **75 after phase 11** (M60's `CameraLens`, M59's `Decals` and `Trails` before them) |
| Perf metrics | 21 budgets (`Scripts/Lib/perf.py:92-98`), 31 metrics (phase 10's ledger's total; not one constant in the code), 12 parts (`Scripts/Perf.py:258-259`) | +3 budgets and metrics in a new part `weather`: 24 budgets, 34 metrics and 13 parts on its branch; **28, 38 and 15 after phase 11**, `weather` the last part (after M60's `photo` and M59's `decals`) and its three budgets last in `BUDGETS` |
| Fuzz targets | 54 (`Tests/Data/Fuzz/Targets.json`); bound 56 | none (55 after phase 11, M63's); seeds extended |
| FeatureTest | 141 scaffolds, the highest IdSeed 5503; 140 suites, 39 replays, 135 scenes (`Projects/FeatureTest/Scaffold/Scaffolds.json`; `FeatureTest.eproj`) | +2 scaffolds in 5800-5899 (`Weather.jsonl` 5801, `GoldenWeather.jsonl` 5802), listed last; +1 suite, no replay, +3 scenes; `ParticleLook.jsonl` (3001) sets one look Lit (decision 3K); `GoldenParticleLook.jsonl` (3002) unchanged: 143 scaffolds, 141 suites, 39 replays, 138 scenes on its branch; **152 (the highest IdSeed 6002, M63's), 148, 42 and 145 after phase 11** |
| Fixture generators, vendored libraries, `AssetType`, `PlaySessionPhase` | 12; 27; as phase 10 left them; 31 | none (`PlaySessionPhase` 32 after phase 11, M62's) |
| `EngineVersionString` | 0.11.0 (`Core/BuildId.h:43`) | **0.12.0**, set by M61 as the last lander at its merge into `landing/phase11` |

**Contended files and M61's regions** (line numbers at `e0d7bde1`; ADR 0060's phase 11 ledger, "Contended files", is the rule; M61 lands last, so its regions follow every earlier lander's):
- **`Renderer/ShadowPass.{h,cpp}`** (ADR 0060 decision 8, the hottest file; M61 its only phase 11 lander): the slot count (`.h:36-42`); `StaticShadowSet` and `TerrainShadowSet` gain a `Precipitation` face (`:201`, `:253`); `ShadowMapCache::Precipitation` (`:270-277`); `ShadowRenderInputs`' occlusion inputs after M54's terrain inputs (`:279-332`); `ShadowRenderResult`'s `PrecipitationDraws` after `TerrainDraws` (`:336-345`); `PrepareStaticFaces` and `PrepareTerrainFaces` take the face; `GetPrecipitationTargetDesc`; `Record`'s row after `TerrainShadows`. `TerrainPass`'s shadow drawing is untouched (`RecordShadowDraws` takes any depth target of the shadows' format, `TerrainPass.h:259-263`).
- **Shared with M59, M59 first (M59 owns them for the phase):**
  - `Renderer/Private/ForwardPipelines.{h,cpp}` (`.h:39-55`, `:66-125`), `Renderer/TerrainPass.cpp` (`MakeTerrainPrepassViewLayout`, `:108-117`), `Renderer/WaterPass.cpp` (the `ConstantBuffers` lists, `:95-105`), `Renderer/SceneRendererReflections.cpp` (a mirror's prepass, terrain and forward sets, `:404-440`, and its particle block, `:525-540`): b10 and t28 after M59's b9, t23 to t27 and s3 in each; the mirror's forward set for lit particles;
  - `Resources/Shaders/Passes/Scene.slang` (declarations after M59's; the wetness step at `EvaluateSurface`'s end, after M59's `ApplyDecals`), `Terrain.slang` (the same, `:611-616`), `Water.slang` (two unread declarations after M59's, `:52-85`);
  - `Renderer/ParticlePass.{h,cpp}` (`ParticlePassRun::Lit`, `Anisotropy`, `ParticlePassInputs::ForwardSet`, the lit pipelines, `PipelineCount` 3 to 5, `:172`, after M59's `EndColor` and trail runs, `:104-121`), `Scene/ParticleSystem.{h,cpp}` (`Step` tick-major with M59's `StepTrails` and its sweep kept outside the emitter guard, last; the constructor's assets; `Collisions`, `SubEmits` after M59's `Trails`, `TrailPoints`, `.h:51-57`), `Scene/Registration/ParticlesRegistration.cpp` (`ParticleWorld`'s registration after M59's `Trail`, itself after `ParticleLook`'s, `:179-214`; `ParticleLook`'s two fields), `ParticlesRegistrationTests.cpp` (`:88-89`) and `ProbesRegistrationTests.cpp` (`:39`), amended by M59, then M61;
  - `Renderer/RenderSnapshot.h` (frozen; M59's for the phase): `RenderWeather` after `RenderWind` (`:909-920`), `ParticleEmitterItem`'s two (`:742`), `Weather` after M59's members;
  - `Scene/RenderExtraction.cpp` (the emitter item's lighting, `:242-264`; the Weather after the Wind, `:1252-1256`), `Scene/RenderContextExtraction.cpp` (the world's Weather for an island's edit view after the Wind rule, `:437-441`, after M59's decal lines), `Renderer/ProbeCapture.cpp` (`snapshot.Weather` cleared after M59's `Decals`, `Trails`, `TrailPoints` lines, `:374-397`);
  - `Renderer/SceneRenderer.cpp`: the pipeline set's creation (`:620-640`: `ParticlePass::Create` with the forward layout, `PrecipitationPass` after Water) and the class sum (`:146-152`) after M60's and M59's; Prepare's shadow planning (`:2064-2101`: casters also for an occlusion face; its plan after `PrepareTerrainShadows`); `RecordShadowsStage`' inputs (`:2447-2494`); its items after M59's in the prepass, terrain prepass and forward binding descs (`RecordDepthNormalStage` `:2496-2551`, `RecordTerrainDepthNormal` `:2596-2602`, `MakeForwardSetDesc` `:2703-2747`); `RecordSpritesStage` (`:3091-3096`: `RecordPrecipitation` after M59's trails); `RecordParticles` (`:3252-3294`: the forward set); its stats after M59's (`:1685-1687`). Also `SceneRendererStatic.cpp:768`; `SceneRendererPipelinesRecovery.cpp` and `Private/SceneRendererState.h` (the occlusion target, its framebuffer, `WeatherConstants`, the previous render's time, after M60's and M59's members); `SceneRenderer.h:213-224`'s list, whose total M61 writes (108).
- **`Session/PlaySession.{h,cpp}`** (decision 8's fifth; M62's for the phase): one line, the system's creation with the asset manager (`.cpp:2019`), after M62's, M63's and M60's hunks; the Particles phase's comment (`.h:147-151`, text only), M61's sentence after M59's. M59's trail step is in `ParticleSystem::Step`, M62's agents elsewhere.
- **`RenderPassDeclaration.h`** (frozen), `RenderPassDeclarationTests.cpp`, `SceneRendererTests.cpp`: `PrecipitationOcclusion` after `TerrainShadows` (`:223`), `Particles` 5 (`:301`), `Precipitation` after it; its sentence after M60's and M59's in the total's comment; every count at 108 and 57 rows (decision 7).
- **Append, after phase 11's earlier landers:** `BuiltinComponents.{h,cpp}`, `BuiltinComponentsTests.cpp`; `ProjectValidator.cpp` (decision 8's sixth; M61's Weather in `SUBSCENE_SETTINGS_IGNORED`'s description, `:653-657`), `ProjectValidatorTests.cpp` (`:1404-1410`, `:1500-1508`), `MakeValidationFixtures.py`, `Tests/Data/Validation/`, the `validation-codes` page; `StatsMethods.{h,cpp}`, `RenderStats.{h,cpp}`, `StatsPanel.cpp` and their tests (after M60's `photos` and M59's four and "Decals"); `Resources/Shaders/Shaders.json` (Particles' permutation; the `Precipitation` program in name order, after `PlanarReflection`), `ShadersTests.cpp` (`WeatherConstants` after M59's three); `AllComponents.scene`, `ScriptBindingFuzzTests.cpp`, `ScriptProxyTests.cpp`; Perf.py, `perf.py`, `test_perf.py` (the `weather` part last); `Scaffolds.json`, `Suites.jsonl`; Architecture, the Roadmap, the Backlog and the skills (game-building's `effects.md` after M59's; game-debugging's `SKILL.md` line last; golden-images' list last). The generated references are regenerated, never merged.
- **`Fog.slang`, Tonemap, HdrPost:** none (decision 3F; Context): M60's alone this phase.
- **M61's alone:** `Renderer/SceneRendererStatic.cpp` (`:768`, the `PrepareStaticFaces` call, for the occlusion face), `ParticleSimulation.{h,cpp}` (M26's frozen C26.1 headers), `Resources/Shaders/Passes/Particles.slang`, `Session/SessionStatistics.{h,cpp}`, `Scene/SubScenes.h`'s text, `Tests/Automation/test_particle_look.py` (`:65-66`, the field list amended), the new files of decision 3 (`Renderer/PrecipitationPass.*`, `Renderer/Weather.*`, `Scene/Weather.*`, `Shared/WeatherConstants.h`, `Common/Wetness.slang`, `Common/ParticleLighting.slang`, `Passes/Precipitation.slang`, `Scene/ParticleWorldValidation.*`, `Registration/WeatherRegistration.cpp`), and their tests.

## Acceptance

The Roadmap's M61 acceptance, each a named test or check:
- "WeatherRegistration: the Weather is unique per scene in a category of its own, its ranges enforced"
- "ParticlesRegistration: the ParticleWorld follows the ParticleLook in Particles, requiring the ParticleEmitter"
- "ParticlesRegistration: a ParticleLook is Unlit by default, so a default look draws as none and a scene from before loads unchanged"
- "ParticlesRegistration: the ParticleLook follows the ParticleEmitter in Particles, requiring it" and "ProbesRegistration: the probes are registered after the ParticleEmitter, a reflection probe's data an Environment" (amended in place at the merge, after M59's amendment: `IrradianceVolume` follows `ParticleWorld`, the Particles category's last; kept, not weakened)
- "ParticleSimulation: a ParticleWorld kills or bounces a particle at a terrain, lets it through a hole, and stops it at a plane and at the water"
- "ParticleSimulation: WindInfluence pulls a particle's horizontal velocity toward the scene wind"
- "ParticleSimulation: an emitter with a ParticleWorld hashes to its committed digest in every configuration" (both unit runs)
- "ParticleSystem: a sub-emit spawns at the tick after its contact, whatever the frames and the emitters' order"
- "ParticleSystem: an emitter without a ParticleWorld steps and hashes as before"
- "PlaySession: weather, lit looks and particle collisions never change the state hash"
- "Weather: the drops' box and the occlusion face move only when the camera crosses a cell"
- "Weather: the fall direction slants with the steady wind, capped at 45 degrees"
- "Weather: the constants fold the world time in double, so a long session's phases match a short one's"
- "RenderExtraction: a scene's Weather reaches the snapshot at the request's time, and a Lit look's emitter carries its lighting"
- "RenderContextExtraction: an island's edit view takes the world's Weather"
- "ShadowPass: the occlusion face draws the casters unswayed and every terrain, and keeps its map while its signature holds"
- "ParticlePass: a Lit emitter's quads run apart from an Unlit one's"
- "ProjectValidator: PARTICLE_SUBEMITTER_INVALID reports a sub-emitter without a ParticleEmitter, or the emitter itself"
- "RenderPassDeclarations: the occlusion row follows TerrainShadows and the Precipitation pass follows Particles"
- "StatsGet: the view summary reports precipitation drops, splashes and lit particles, and the session its particle collisions"
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (its seed with Weather, ParticleWorld and a Lit ParticleLook)
- "Precipitation: no drop draws under a roof, and splashes sit on its top" (gpu)
- "Precipitation: drops in a spot light's cone are brighter than drops outside it" (gpu)
- "Precipitation: snow falls as discs and makes no splash" (gpu)
- "Precipitation: a still scene keeps the occlusion map, and a moved caster redraws it" (gpu)
- "Precipitation: two captures at one time are byte-identical, and an edit scene draws its drops at time 0" (gpu)
- "Precipitation: mirror views, texture views and probe captures draw no precipitation" (gpu)
- "Precipitation: an occlusion map that cannot be created draws no precipitation and fails nothing else" (gpu)
- "Wetness: a wet surface under the open sky darkens and glosses, and one under a roof or facing down stays dry" (gpu)
- "Wetness: a terrain under the open sky wets like a mesh, and SceneRoughness carries the wet roughness" (gpu)
- "Wetness: without a Weather, or at Wetness 0, a view draws the same bytes as before" (gpu)
- "Particles: a lit particle takes its lights' colour through its phase, and with no light only the ambient" (gpu)
- "Particles: a lit particle in a cascade's shadow is darker than one in the sun" (gpu)
- "Weather: a renderer drawing rain, wet surfaces and lit particles recovers from a device loss with the same image" (gpu)
- `Golden: Weather` and `Golden: ParticlesLit` (its test also renders the scene at night and checks the Lit spray's mean luminance below a tenth of its dusk value, the Unlit row's unchanged), with every existing golden byte-identical (70 at the base; 73 on the merged tree before M61's, `ParticleLook` and `ParticlesInFog` included), the six editor-UI images included unless M59's Decals or M61's Weather Stats row reaches `EditorDesignSupporting1600x900` (rendered and reviewed at the landing).
- `test_weather.py` and `test_particle_look.py` (its field list amended) pass; the `Weather` suite passes in the editor, Release and Dist; every committed replay verifies at its kept hash in the determinism suite.
- Perf.py's `weather/Storm/gpuMs`, `particles/Lit/gpuCostMs` and `particles/World4096/stepMs` within their budgets (warning-only).

**S11's "How the game will check it"** (part 1; the beam's shafts are M64's):
- **Storm screenshots: rain stopping at the lighthouse's roof with splashes on its gallery, the beam visible through the rain, wet rocks shining under the lamp.** "Precipitation: no drop draws under a roof…", "Precipitation: drops in a spot light's cone…", "Wetness: a wet surface under the open sky…" and `Golden: Weather`'s roof, gallery and lamp; the volumetric beam is M64's.
- **Spray at dusk lit orange by the sun and dark at night.** "Particles: a lit particle takes its lights' colour…", "Particles: a lit particle in a cascade's shadow…" and `Golden: ParticlesLit` with its night check.
- **The cost at 1080p of the storm's particles and the volumetric fog, measured.** `weather/Storm/gpuMs` and `particles/Lit/gpuCostMs` at 1920 × 1080; the fog's metric is M64's.
- **Replays verify: all of it presentation only.** "PlaySession: weather, lit looks and particle collisions never change the state hash", the determinism suite's replays (42 on the merged tree) at their kept hashes, and the `Weather` suite's ParticleWorld digests equal in the Editor, Release and Dist.

## Risks

- **GPU cost in the storm.** 65,536 drops lit at their vertices, splashes and an occlusion redraw per cell come on top of S16's 2.4 to 5.5 ms game view, and M64's fog after it (ADR 0060's risk). The budgets are warning-only; the game measures its Release export.
- **The forward and prepass layouts** change for every mesh, terrain and water pipeline, over M59's change of the same sets: byte identity rests on the uniform branch at Wetness 0. W61.2 and W61.3 each run the filtered golden suite before their checkpoint, and the merge runs it again over M59's decals.
- **The occlusion map.** A swaying forest would redraw it every frame: it is drawn unswayed and hashes no wind. A roof that casts no shadow lets rain in (a correction to the brief). The 45° cap keeps the box bounded in a gale.
- **TAA and thin streaks** ghost without motion: the drops write theirs.
- **CPU.** ParticleWorld samples a terrain and a water per particle per step; the box and crest tests bound it, and `particles/World4096/stepMs` measures it.
- **The look's default.** Every look stays Unlit until a game sets it Lit, so the games' spray stays as bright at night as today until they opt in; `effects.md` and the relay say so. A Lit default was rejected (decision 4's question 5).
- **M59's dependency.** Registers, surface-function regions, pipeline counts, the particle step and trail entries are M59's first (ADR 0080 and the ledger fix them). The merge adapts in about half a session, the landing's.
- **The Debug gpu stage's bound.** Every gpu case creates 108 startup pipelines on the merged tree instead of 99 (M61's four on its branch: 103), every mesh and terrain pipeline's shaders grow (decals, wetness, the occlusion read), and about 34 gpu cases join in phase 11 (M61's 13), over phase 10's 5,018 s for both caps against `DEBUG_GPU_TIMEOUT_SECONDS`' 3,600 s a cap (`Scripts/Test.py:348-352`). The ledger's gate step: before the gate the merge review measures the merged tree's per-case pipeline-creation median (108 against main's 99) and one cap's filtered Debug gpu time; if a cap projects above 3,000 s, the lead decides before the gate whether to raise the bound (an amendment of ADR 0039 decision 5); never a skipped case.
- **The last lander's load.** M61 merges the phase's largest tree and takes the version, the regeneration (every replay re-recorded at 0.12.0 at its kept hash), the six editor-UI images and the references, on top of the half session its adaptation takes.
- **One session is at risk** in W61.2: the occlusion face's cache across the dynamic, static and terrain draws.

## The W61.1 record

W61.1, the components and the CPU, on `milestone/m61` (the builder, 2026-12-07). What the first checkpoint fixes, M42's way, for the waves after it and M59's merge: the component fields, `RenderWeather`, `ParticleEmitterItem`'s members, `WeatherConstants`' layout and the two forward registers.

- **The components** (decision 3A, exact):
  - `Weather` (`Scene/Components/WeatherComponent.h`, `Scene/Registration/WeatherRegistration.cpp`, `RegisterWeatherComponents` last in `RegisterBuiltinComponents`): `Precipitation` (`WeatherPrecipitation` {`None`, `Rain`, `Snow`}, `Rain`), `Rate` float [0, 1] 0.5, `Area` float [5, 100] m 25, `FallSpeed` float [0.1, 50] m/s 9, `DropLength` float [0, 2] m 0.4, `DropWidth` float [0.001, 0.1] m 0.01, `Color` Color4 [0, 1] (1, 1, 1, 0.25), `Splashes` bool true, `SplashSize` float [0, 1] m 0.15, `Wetness` float [0, 1] 0, `Seed` uint32 0; category "Weather", `UniquePerScene`, version 1, no requirement. The field bounds are named constants beside the struct (`MinWeatherArea` to `MaxWeatherSplashSize`).
  - `ParticleWorld` (`Scene/Components/ParticleWorldComponent.h`, registered in `ParticlesRegistration.cpp` after `ParticleLook`, the category's last on this branch): `CollideTerrain` true, `CollideWater` true, `CollidePlane` false, `PlaneHeight` float [-100,000, 100,000] m 0, `Response` (`ParticleCollisionResponse` {`Kill`, `Bounce`}, `Kill`), `Bounce` [0, 1] 0.3, `Friction` [0, 1] 0.2, `SubEmitter` EntityRef null, `SubEmitCount` uint32 [1, 64] 4, `WindInfluence` [0, 10] 1/s 0; requires `ParticleEmitter`. The plane's bound, ±100,000 m, is the milestone's choice (decision 3A left it open).
  - `ParticleLook`'s `Lighting` (`ParticleLighting` {`Unlit`, `Lit`}, `Unlit`) and `Anisotropy` [-0.9, 0.9] 0 (`MaxParticleAnisotropy`), appended after `Intensity` at version 1.
- **The step** (decision 3B, exact; `Scene/ParticleSimulation.h`, `Scene/ParticleSystem.h`, reviewed changes to M26's frozen C26.1 headers):
  - `StepParticleEmitter` takes an optional `ParticleStepWorld*` (in: `Tick`, `World`, `Context`, `Time`; out: `Contacts`, `SubEmitted`). `ParticleWorldContext` holds the phase's `ParticleWorldTerrain`s (validated heightfield, extent, world matrix, inverse, normal matrix, world box of (0, 0, 0) to (Size.x, HeightScale, Size.y)), the `SceneWaters`, `WaterCrest` and the Wind. `FindParticleGround` is public for the tests and the readers to come.
  - The wind: after the drag, `v.x += (w.x - v.x) s` and `v.z += (w.z - v.z) s`, `s = min(1, WindInfluence dt)`, `w = SampleWind` at the particle's world position (before the move) at the step's world time; a Local emitter's velocity is carried to world space and back through its world matrix's 3 x 3 and its inverse.
  - The ground after the move, for a particle still alive (one that reached its lifetime this step makes no contact): terrains in canonical order, then the water (only for a point no higher than `WaterCrest`), then the plane, a later one taken only when strictly higher. A contact's point is (x, ground height, z). `Kill` sets the particle's age to +infinity so the step's existing removal takes it (survivors keep their order); `Bounce` moves it to the contact point and sets `v = across (1 - Friction) - along Bounce` when it moves into the ground (`dot(v, n) < 0`), else keeps `v`. A Local emitter whose world matrix's inverse is not finite meets nothing.
  - `ParticlePositionedEmit` {`Position` (world), `Tick`, `Count`} in `ParticleEmitterState::PositionedEmits`; one entry per contact carrying the contact emitter's `SubEmitCount` (the count is the contact's, so a later edit of `SubEmitCount` changes later contacts only; decision 3B's digest of "positions and ticks" also hashes the count). Spawned in step 2 after the queued emits, in order, when `Tick` is below the step's; a World emitter spawns as if its world matrix's translation were the point (the shape's offset and direction keep its rotation), a Local one at the point taken into its space plus the shape's offset. `ClearParticles` drops them too.
  - `ComputeParticleDigest` appends, only when `PositionedEmits` is not empty, their count (8 bytes) and each one's position, tick (8 bytes) and count (4 bytes).
  - `ParticleSystem(float fixedDelta, AssetManager* assets = nullptr)`, the session passing `state.Assets` (`PlaySession.cpp`). `Step` anchors every emitter's state first (items 1 and 2), resolves each `ParticleWorld`'s sub-emitter once (another effectively enabled entity with a `ParticleEmitter`; else none), builds the context once when an emitter with steps has a `ParticleWorld`, then runs the ticks from the earliest due one to `tick`, each emitter due at the last `steps` ticks up to `tick`; a step at tick k reads world time k x FixedDelta (double). The context keeps the heightfields it validated, by identity, so a holed field's O(size) check runs once, not every phase.
  - `ParticleSystemStats` appends `Collisions` and `SubEmits` (the particles positioned emits spawned); `SessionStatistics::ParticleCollisions`; `stats.get`'s `particleCollisions` after `subSceneEntities` (after M60's `photos` at the merge).
- **A departure: `Asset/TerrainGeometry.h`** (M26's frozen C26.1 header, which M54 also extended) gains `TerrainSurfaceSample` and `SampleValidatedTerrainSurface`: `SampleTerrainHeight` and `SampleTerrainNormal` run `ValidateHeightfieldData` at every call, whose scan of a holed field's `Holes` costs the field's whole size (1,050,625 bytes at 1,025²), so a ParticleWorld sampling per particle per step would pay it 4,096 times a step. The new function is the two queries at once, bit for bit (one shared arithmetic, "TerrainGeometry: a validated surface sample is SampleTerrainHeight's and SampleTerrainNormal's, holes included"), for a field the caller validated. No other milestone of phase 11 touches the file.
- **The snapshot** (decision 3G): `MaxPrecipitationDrops` 65,536 and `MaxPrecipitationSplashes` 4,096 live in `RenderSnapshot.h` beside `RenderWeather` (shared by Scene and Renderer, as `MaxWaterWaves`), not in `WeatherComponent.h`; `RenderPrecipitation` {`None`, `Rain`, `Snow`}; `RenderWeather` {`Enabled`, `Precipitation`, `Rate`, `Area`, `FallSpeed`, `DropLength`, `DropWidth`, `Color`, `Splashes`, `SplashSize`, `Wetness`, `Seed`, `Time` (double), `Entity`} after `RenderWind`; `RenderSnapshot::Weather` last; `ParticleEmitterItem::Lit` (bool) and `Anisotropy` (float) after `LayerMask`. `Scene/Weather.h`'s `FindSceneWeather` returns a `SceneWeather` {`Weather`, `Entity`} (the lowest UUID among duplicates). Extraction fills the Weather after the Wind; an island's edit view takes the world's unless it holds its own; probe captures clear it (W61.2's rule, landed here with the member).
- **`WeatherConstants`** (`Resources/Shaders/Shared/WeatherConstants.h`, decision 3F): **272 bytes**, not 256: the occlusion view-projection and its inverse (the splashes' placement on the map's top), `FallDirection`, `FallSpeed`, `BoxMin`, `Area`, `FallOffset`, `DropLength`, `CameraFold`, `DropWidth`, `PreviousFallDelta`, `SplashSize`, `Color`, `DropCount`, `SplashCount`, `Seed`, `Precipitation`, `SplashPhase`, `SplashCycle`, `SwayPhase`, `PreviousSwayPhase`, `Wetness`, `OceanHeight`, `Flags`, `OcclusionBias`; flags `WeatherFlagEnabled` 1, `WeatherFlagOcclusion` 2, `WeatherFlagOcean` 4; `WeatherSplashSlotSeconds` 0.25, `WeatherSnowSwayFrequency` 0.5. Its `ShadersTests` row lands with the first program that declares it (W61.2).
- **The registers:** `WeatherConstantsRegister` 10 and `PrecipitationOcclusionRegister` 28 (`Renderer/Private/ForwardPipelines.h`), declared here and bound from W61.2.
- **Validation** (decision 3H): `Scene/ParticleWorldValidation.{h,cpp}`, `FindParticleWorldIssues`, `ParticleSubemitterInvalidCode` in `ParticleWorldDiagnosticCodes` (1), reported inside `CheckSprites`; a SubEmitter not in the scene is reported too (the entity-reference check names it as well). Its fixture `Tests/Data/Validation/PARTICLE_SUBEMITTER_INVALID/` (a ParticleWorld naming itself and one naming an entity without an emitter). `SCENE_DUPLICATE_UNIQUE_COMPONENT`'s and `SUBSCENE_SETTINGS_IGNORED`'s descriptions name Weather.
- **The fuzz seed:** `Tests/Data/Scenes/AllComponents.scene` gains `Spray` (`ParticleEmitter`, a Lit `ParticleLook`, `ParticleWorld`) and `Storm` (`Weather`, Snow).
- **Tests:** "WeatherRegistration: the Weather is unique per scene…", "ParticlesRegistration: the ParticleWorld follows…", "ParticlesRegistration: a ParticleLook is Unlit by default…", the two adjacency checks amended in place (`IrradianceVolume` follows `ParticleWorld`), "ParticleSimulation: a ParticleWorld kills or bounces…", "ParticleSimulation: WindInfluence pulls…", "ParticleSimulation: an emitter with a ParticleWorld hashes to its committed digest…", "ParticleSystem: a sub-emit spawns at the tick after its contact…", "ParticleSystem: an emitter without a ParticleWorld steps and hashes as before", "PlaySession: weather, lit looks and particle collisions never change the state hash", "RenderExtraction: a scene's Weather reaches the snapshot…" (`RenderExtractionWeatherTests.cpp`), "RenderContextExtraction: an island's edit view takes the world's Weather", "ProjectValidator: PARTICLE_SUBEMITTER_INVALID reports…" (`ProjectValidatorParticleWorldTests.cpp`), the TerrainGeometry case above; the components' count (87), name list and categories, the validator's code count and order chain; `test_particle_look.py`'s field list. "StatsGet: the view summary reports…" lands whole with the view fields (W61.2 and W61.3).
- **Runs** (logs in `bin/Reviews/P11/scratch/M61-builder/`): Debug and Release builds; the W61.1 unit cases in Debug (134) and the `ParticleSimulation:*` and `ParticleSystem:*` cases in Release (24, the ParticleWorld digest `e292146dd0fe964e` confirmed); the unfiltered Debug unit suite (sharded): incomplete, since five load timeouts each stopped their shard (the red case below aside; its full rerun is the W61.1 review's fix 1), the five timed-out cases rerun alone, four passing and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" passes only with `--test-timeout-scale 3` (its 300 s limit is M63's, ADR 0060's ledger at `74c42dde`); `test_particle_look.py` against the Release editor; `GenerateDocs.py --check`; `Lint.py`; `Format.py --check`; the fixture generators' `--check`.
- **Red at this checkpoint, by design:** the feature suite's coverage gates 1, 1b, 2 and 4 for the new components, fields, enums and proxy fields (gate 7, the descriptions, is a unit case and passes; corrected by the W61.1 review's finding 3), and, for the same reason, `Scaffold.py --check` and the unit case "PlaySession: the play copy of each FeatureTest scene keeps its document, load diagnostics and state hash" (FeatureTest's three look scenes, `ParticleLook`, `GoldenParticleLook/ParticleLook` and `GoldenParticleLook/ParticlesInFog`, are written without `Lighting` and `Anisotropy`, which a play copy now writes, so they re-save and re-hash as decision 6 says), all green from W61.4's scaffolds and its `Scaffold.py` run on the branch (decision 3K; the landing's regeneration re-saves them again on the merged tree). `Docs/Backlog.md`'s §2 and §6 rows (decision 1) are W61.4's, with the documents, as decision 2 plans and §6's collision row says ("M61's landing amends this row").

### The W61.1 review's fixes

The lead's review of W61.1 (`bin/Reviews/P11/M61-W1-review.md`): 1 major, 2 minor and 4 nits, all fixed in W61.2's first checkpoint.
1. **Major: the unfiltered Debug unit run was incomplete.** Five shards stopped at their timed-out case, so about 258 cases had no result. Rerun on the checkpoint's tree, unfiltered, with `--parallel 4 --timeout 14400 --test-timeout-scale 3`: all 6,026 cases passed in 81 shards, none timing out (48 skipped, the child-process targets), with the PlayCopy case and the review's new cases (`unit-w2-full.log`).
2. **Minor: untested behaviours.** New cases in `ParticleWorldTests.cpp`: "ParticleSimulation: a Local emitter's particles meet the ground in world space, the bounce taken back into its space" (it fails with the contact written as the local position), "ParticleSimulation: a Local emitter whose world matrix cannot be inverted meets nothing", "ParticleSimulation: a positioned emit spawns at its point in the emitter's space, past MaxParticles counted in Capped" (a World and a Local emitter, the cap, an emit of the step's tick waiting) and "ParticleSystem: a contact queues nothing on a SubEmitter that is the emitter itself, disabled or without a ParticleEmitter".
3. **Minor: the red gates.** The W61.1 record named gates 1, 1b, 2 and 7; they are 1, 1b, 2 and 4 (gate 7 is a unit case and passes). Corrected above.
4. **Nit:** `ParticleSimulation.h`'s step comment: without a ParticleWorld in the step's world, the positioned emits of the step's tick or later still wait; only without a step world at all does every one spawn.
5. **Nit: the world time.** `ParticleSystem` now takes the session's fixed delta as a double (`explicit ParticleSystem(double fixedDelta, AssetManager* assets = nullptr)`, a reviewed change to the frozen header), steps with it as a float as before, and computes a step's world time `k * FixedDelta` in double as scripts, water sampling and the renderer do. The ParticleWorld digest `e292146dd0fe964e` does not move: its case drives `StepParticleEmitter` with its own times.
6. **Nit:** the comments the edits left long or broken are re-wrapped (`WeatherComponent.h`, `SubScenes.h`, `RenderContextExtraction.h`, `ProjectValidatorTests.cpp`; the first three only in part at W61.2, finished by the W61.2 review's fix 7), and `ParticleSystem.cpp`'s two `Utils` blocks are one.
7. **Nit:** `MakeValidationFixtures.py --check` is run with its log kept (`fixtures-check-w2.log`).

## The W61.2 record

W61.2, the occlusion face and the precipitation, on `milestone/m61`, in checkpoints (the builder, 2026-12-07).

- **First checkpoint: the CPU constants and FeatureTest's look scenes.**
  - `Renderer/Weather.{h,cpp}` (decision 3D, exact): `PrecipitationOcclusionSize` 1,024, `MaxWeatherFallSlant` 1 (45 degrees);
    `ComputeWeatherFallDirection` (straight down tilted by the enabled wind's horizontal `Direction` times `Strength` over
    `FallSpeed`, the tangent capped at 1, no gusts); `MakeWeatherFrame` (the drops' box: the camera's cell on the world grid of
    `Area` / 2, `BoxMin` the cell's centre less `Area`; the occlusion face: the camera's cell on the same grid in the fall
    direction's right, up and back axes, right = normalize(cross(+Z, back)), an orthographic box of side 3 `Area` and depth
    4 `Area` about that cell's centre, depth 1 at its top and 0 at its bottom as the cascades' reverse depth, one texel's
    depth `2 x 1.5 Area / 1,024 / 4 Area`); `MakeWeatherConstants` (each axis of the fall `FallDirection x FallSpeed x Time`
    and `BoxMin` folded modulo 2 `Area` in double, `PreviousFallDelta` from the previous render's time, none after a reset,
    the splash slot's phase and cycle (modulo 2^16) and the sway's phase in double, `DropCount` round(Rate x 65,536) unless
    None, `SplashCount` round(Rate x 4,096) for Rain with Splashes, the flags only when drops or wetness exist). The `Area`
    used is clamped to [1, 10,000] m against a snapshot built outside the registry's range.
  - Tests: "Weather: the drops' box and the occlusion face move only when the camera crosses a cell", "Weather: the fall
    direction slants with the steady wind, capped at 45 degrees", "Weather: the constants fold the world time in double,
    so a long session's phases match a short one's" (`Tests/Source/Engine/Renderer/WeatherTests.cpp`).
  - FeatureTest regenerated with `Scaffold.py` on the branch (the lead's answer to the W61.1 report): its three look scenes
    re-saved with `Lighting` and `Anisotropy` in their canonical form, so `Scaffold.py --check` and "PlaySession: the play copy
    of each FeatureTest scene keeps its document, load diagnostics and state hash" are green again; W61.4 runs it again with its
    scaffolds, and the landing on the merged tree. The lead's ruling moves that case's green point from W61.4 to this
    checkpoint: a failing unit case is not a red the checkpoint rule allows.
- **Second checkpoint: the occlusion face and the precipitation** (decisions 3D, 3F and 3J, exact).
  - **Layouts.** `WeatherConstantsRegister` b10 and `PrecipitationOcclusionRegister` t28 in the forward set 0, the mesh
    prepass and picking set 0 (`MakePrepassViewLayout`) and the terrain prepass's view layout (`MakeTerrainPrepassViewLayout`),
    after M46's b8; the Scene, Terrain (prepass and forward) and Water descriptions' `ConstantBuffers` lists take b10's 272
    bytes after b8. `Scene.slang` and `Terrain.slang` declare `ConstantBuffer<WeatherConstants> Weather : register(b10,
    space0)` and `Texture2D<float> PrecipitationOcclusion : register(t28, space0)` (read from W61.3), `Water.slang` declares
    them unread. Every set binds them: `MakeForwardSetDesc` (so a mirror view and the water bind the main view's), the mesh
    prepass's and the terrain prepass's sets, and the mirror's prepass and terrain sets. t28 binds the view's occlusion map
    when it draws the face, else the pipeline set's `EmptyAtlas` (D32, depth 0: nothing occludes), so a view without weather
    runs exactly its arithmetic without weather.
  - **`WeatherConstants` lives with the per-view buffers.** A departure from decision 3D's placement ("created at a view's
    first Weather"): the buffer is `SceneRenderer::State::WeatherConstantsBuffer`, created with the other per-view buffers in
    `RecreateGpuObjects` as M46's wind constants are, since every forward and prepass set binds b10 in every view; the
    Shadows stage writes it every render (zero without a Weather), after the occlusion face recorded, so
    `WeatherFlagOcclusion` says whether the map holds this render's face. The occlusion map and its framebuffer follow
    decision 3D: `PrecipitationOcclusionTarget` and `PrecipitationOcclusionFramebuffer`, acquired from the target pool through
    `RetryAfterTrim` at the view's first render that draws the face, in the Prepare stage before any pass records and before
    the shadow casters hold the cache's mirrors (as M58's mask records), kept whatever the view's size until a device loss
    releases them with the state (`ShadowMapCache::Precipitation` cleared when the map is created).
  - **The views** (`SceneRendererWeather.cpp`, `PrepareWeather`): a Lit view with a camera outside the wireframe and an
    enabled Weather with drops (round(Rate x 65,536) above 0 and not None) or wetness shades with it; a main view draws the
    drops, the splashes and the face; a texture view's child shades with its wetness and the neutral map and draws no drops
    (its constants made with Precipitation None); a mirror view binds its main view's constants and map and draws no drops;
    a probe capture's snapshot has no Weather (W61.1); the data, material and Overdraw views and the wireframe have none. A
    map that cannot be created keeps its error and leaves the view without a Weather that render: nothing drops and nothing
    wets, so the image is the dry one. The previous render's weather time (`PreviousWeatherTime`) is kept only for a render
    that continues the view's history; the Ocean the camera's layers draw gives `OceanHeight` (its World's translation y).
  - **The occlusion face** (`ShadowPass.{h,cpp}`): `ShadowCasterPrecipitationSlot` 116, `ShadowCasterSlotCount` 117;
    `ShadowCasterDraw::CalmSignature` (the M29 signature without the render's wind); `StaticShadowSet::Precipitation` and
    `TerrainShadowSet::Precipitation`; `ShadowMapCache::Precipitation`; `ShadowRenderInputs`' `PrecipitationViewProjection`,
    `PrecipitationTarget` and `PrecipitationFramebuffer` after M54's terrain inputs; `ShadowRenderResult`'s
    `PrecipitationDraws` and `PrecipitationOcclusion` (the map holds this render's face) after `TerrainDraws`;
    `GetPrecipitationTargetDesc` (D32, 1,024 square, "PrecipitationOcclusion"). `PrepareStaticFaces` and
    `PrepareTerrainFaces` take the face's view-projection as a last parameter defaulted to null (the existing callers and
    tests unchanged): a cascade's candidates and cull with the depth clamp's pancake, hashed, the static face without the
    render's wind. `Record` opens the `PrecipitationOcclusion` row after `TerrainShadows`: the map's signature (its size, its
    view-projection, the visible dynamic casters' calm signatures, its static and terrain faces' signatures) against the
    cache; when it differs, the map is cleared to 0 and drawn with the calm wind (`GetViewSets`' `calm`), without a depth
    bias (Bias.z the depth clamp), its dynamic casters, its static draws and its terrain chunks; the row's draws are 0 when
    the map was kept. `Record` runs for a face alone (no light's map). The casters are prepared for a view that draws the face
    as for one with a shadowed light.
  - **Every terrain stops rain** (the ledger's amendment d54b6d22, the lead's answer): `TerrainPassInputs::
    PrecipitationOcclusion` (after `Shadows`) lists every terrain's shadow chunks; `TerrainDraw::CastShadows` (after
    `ShadowSignature`, true by default as a Terrain's) keeps a non-casting terrain out of the light faces
    (`PrepareTerrainFaces`), in the occlusion face only. Without a Weather every list is as before.
  - **The pass** (`Renderer/PrecipitationPass.{h,cpp}`, `Passes/Precipitation.slang`, `Common/ParticleLighting.slang`): two
    pipelines on the forward view layout, `PrecipitationColor` (drops, then splashes: two instanced draws of one quad from a
    six-index buffer, into `ForwardFramebuffer`, SceneDepth tested GreaterOrEqual and not written, straight alpha as
    ParticlesAlpha, nothing culled) and `PrecipitationVelocity` (the drops into SceneVelocity with SceneDepth tested, through
    the new `PrecipitationVelocityFramebuffer` of the targets, with TAA), their push constants `PrecipitationDrawConstants`
    (`Shared/WeatherConstants.h`, 16 bytes: Splashes, Velocity). In `SceneRendererPipelines` (place 1), the Sprites stage's
    `Precipitation` row after the particles (`RecordPrecipitation`, the forward set from the view's cache). The program:
    drops at `BoxMin + mod(base + FallOffset - CameraFold, 2 Area)` (PCG hashes of Seed and the index), hidden when the map
    holds a surface above the drop's centre by more than `OcclusionBias` (a texel's load) or below the Ocean's base; a rain
    streak along the fall tilted by the gust at the drop (`Common/Wind.slang`'s along speed), a snow disc of DropWidth
    swaying 0.15 m about its line; splash slot i's position hashed from (Seed, i, its cycle), in the map's central two thirds
    (the drops' box), on the map's top through `OcclusionInverseViewProjection` (none over depth 0), a crown of SplashSize
    growing from 0.4 to 1 and fading over its slot; lit at each corner by `ShadeParticleLight` (anisotropy Rain 0.6, Snow 0.2)
    and fogged per fragment; motion where the shape's own alpha is at least `ParticleVelocityAlpha` (a faint streak still
    writes its motion).
  - **`Common/ParticleLighting.slang`** (decision 3C, here for the drops): `GetParticlePhase` (Henyey-Greenstein times 4 pi, 1
    at g 0), `ShadeParticleLights` (the vertex's cluster's lights, their attenuation, their shadow visibility with the receiver
    offset toward the light, and the phase toward the eye), `ShadeParticleAmbient` (the environment's SH9 or constant ambient
    with the irradiance volumes, averaged over the six axes: the SH9's constant term) and `ShadeParticleLight`.
  - **Declarations:** `PrecipitationOcclusion` (Shadows, after `TerrainShadows`: no pipeline, its row and target) and
    `Precipitation` (Sprites, after `Particles`: 2 pipelines, program `Precipitation`, its row): 42 declarations, 55 rows, 101
    pipelines, 38 programs on the branch (W61.3's two lit pipelines make 103). The amended cases, in place: the stats order
    and the pipeline totals in `RenderPassDeclarationTests.cpp` and `SceneRendererTests.cpp`.
  - **Stats:** `RenderStats::PrecipitationDrops` and `PrecipitationSplashes` after `TerrainShadowDraws`; `stats.get`'s view
    fields `precipitationDrops` and `precipitationSplashes`; the Stats panel's "Weather" row after "Terrain" ("N drops / N
    splashes"; W61.3 appends the lit particles).
  - **Tests:** "ShadowPass: the occlusion face draws the casters unswayed and every terrain, and keeps its map while its
    signature holds" (CPU: `ShadowPassTerrainTests.cpp`), "RenderPassDeclarations: the occlusion row follows TerrainShadows and
    the Precipitation pass follows Particles", the seven "Precipitation:" gpu cases (`PrecipitationPassTests.cpp`; the
    occlusion case also renders a terrain without CastShadows alone, drawn into the map and into no light's face, the lead's
    check), `WeatherConstants` and `PrecipitationDrawConstants` in "Shaders: LayoutsMatchReflection"'s shared structs, the
    view fields in "StatsGet: renderer summaries preserve exact frame identifiers and hide unavailable samples", and
    "StatsPanel: a displayed view shows its weather's drops and splashes after its terrain".
  - **Runs** (logs in `bin/Reviews/P11/scratch/M61-builder/`): Debug and Release builds; the filtered Debug unit cases; the
    unfiltered Debug unit suite (sharded, `--test-timeout-scale 3`): 6,029 passed, 48 skipped (the child-process targets);
    the gpu cases of the Precipitation, ShadowPass, Shadows, SpotShadowAtlas, TerrainPass, terrain SceneRenderer, Pipelines
    and RenderPassDeclarations groups at Vulkan 1.4 and 1.3 (the first run found the drops' `SV_InstanceID`, which needs the
    DrawParameters capability the device does not enable, now `SV_VulkanInstanceID` as Scene.slang's; the second the tests'
    row reads through a temporary's stats and the splashes' bounds without the crowns' width, both test fixes); every golden
    in Release (`--test-timeout-scale 3` under the machine's load): 70 matched, 64 at 0/255 and the six shadow goldens at the
    differences main's own run shows on this device class (PointShadows, ShadowsNear, ShadowsFar, SpotShadows and
    SelectionOutline 1/255, ShadowsOrtho 5/255 on one pixel; phase 10's landing run, `P10/scratch/LAND10/final-golden.log`),
    the six editor-UI images included (the "Weather" row reaches none); `GenerateDocs.py --config Debug` (Methods.json) and
    `--check`; `Lint.py`; `Format.py --check`.
  - **Departures the record first missed** (the W61.2 review's finding 10):
    - **A second shared struct,** `PrecipitationDrawConstants` (`Shared/WeatherConstants.h`, the Precipitation program's push
      constants, after `WeatherConstants` in `ShadersTests.cpp`'s list), beside decision 3's one (the ledger's `12b240fc`).
    - **The occlusion map is kept across resizes,** not "released and recreated with the shadow targets" (decision 3D): it
      does not depend on the view's size, and recreating it would only clear its cache; a device loss releases it.
    - **The device-loss case moves to W61.3:** "Weather: a renderer drawing rain, wet surfaces and lit particles recovers from
      a device loss with the same image" needs wetness and lit particles, so it lands with them.
  - **The ledger** (the W61.2 review's finding 4): main's `12b240fc` records `PrepareWeather`'s call after M59's
    `PrepareDecals` call, both after `PrepareUiMasks`; `PrecipitationVelocityFramebuffer` in `CreateTargets`; the occlusion
    input in `PrepareTerrains` and `PrepareTerrainShadows`; the M61-only `SceneRendererWeather.cpp`; `PrecipitationDrawConstants`
    after `WeatherConstants`; and `ParticleSystem(double)`; `5830bc8a` lists `SceneRendererRecovery.cpp` (M61's after `:132`
    and `:142`). Both merged at `8476c4ba`.

### The W61.2 review's fixes

The lead's review of W61.2 (`bin/Reviews/P11/M61-W2-review.md`, of `ab7acf58` and `e044305f`): 1 major, 5 minor and 5 nits,
all fixed in W61.3's checkpoint.
1. **Major: the splashes fell off the drops' box** (`(h x 2 + 1) / 3` is [1/3, 1), not the central two thirds). A splash slot
   now hashes a point of the drops' box's horizontal extent at its mid-height, world-anchored as the drops are
   (`BoxMin + wrap(base - CameraFold)`), and takes the map's texel of its fall line: straight down it lands in the box; under
   a slant it lands downwind by the height from the box's mid-plane to the surface times the slant (worded so by the W61.3
   review's finding 6).
   "Precipitation: no drop draws under a roof, and splashes sit on its top" also renders the rain's box from far above (the
   camera's `Position` the box's, its view matrix elsewhere) over a roof under all of it: every splash lies inside the box's
   footprint and each of its quarters gets some. Without the fix the case fails.
2. **Minor: the face did not hold the box under a wind.** `MakeWeatherFrame` centres the face on the drops' box's centre
   (`OcclusionCell` is now the box's cell, so the face moves exactly when the box does) with a half side and half depth of
   `WeatherOcclusionHalfExtent` 1.75 Area, above sqrt(3) Area; "Weather: the drops' box and the occlusion face move only when
   the camera crosses a cell" checks every corner of the box inside the face for straight-down, 20 and 45 degree falls along
   X, the diagonal and another direction over cameras across a cell (it fails with the W61.2 face).
3. **Minor: splashes on the seabed.** `SplashVertex` hides a splash below the view's Ocean's base, as the drops; the roof case
   renders a camera under an Ocean 2 m above the floor: the same bytes with and without splashes (it fails without the
   check).
4. **Minor: the ledger.** Main's `12b240fc` and `5830bc8a`, merged (above).
5. **Minor: test gaps.** (a) "Precipitation: two captures at one time are byte-identical, and an edit scene draws its drops at
   time 0" renders under TAA continuing the history: the drops write a motion down the screen where the dry scene's is zero,
   none up. (b) "Precipitation: a still scene keeps the occlusion map, and a moved caster redraws it" renders a sloped roof of
   a swaying material over snow at two gust phases, each with a new history (the map redrawn): the rows under it are the same
   bytes.
6. **Minor: the Local bounce's velocity transform.** "ParticleSimulation: a Local emitter's particles meet the ground in world
   space, the bounce taken back into its space" adds a dropper turned 30 degrees about Z and scaled by 2: its particle sits at
   the world contact and its world velocity is the reflection (Bounce 0.5 along +Y, 0.8 across) of the incoming one (it fails
   with the velocity not carried into world space).
7. **Nit: the re-wrap,** finished: `WeatherComponent.h`, `SubScenes.h`, `RenderContextExtraction.h` and `SceneRendererState.h`.
8. **Nit:** `PrecipitationPass::State::Device` removed (`Create`'s comment says the device only uploads the indices), and the
   shader's comment says `SV_VulkanVertexID`.
9. **Nit: the Format log.** `Format.py --check` runs on the checkpoint's final code with its log kept.
10. **Nit: the record's departures,** added above, and item 6 of the W61.1 review's fixes corrected.
11. **Nit: the world time's regression test,** "ParticleSystem: a ParticleWorld's step reads the waters at the session's world
    time in double": a dropper bouncing on a waved Ocean an hour into a session (tick 216,000) hashes as a reference stepped at
    the double times and not as one stepped at the float delta's (it fails with the float delta).

## The W61.3 record

W61.3, wetness and lit particles, on `milestone/m61` (the builder, 2026-12-07).

- **Wetness** (decision 3E, exact; `Resources/Shaders/Common/Wetness.slang`): `ApplyWetness(baseColor, perceptualRoughness,
  metallic, geometricNormal, worldPosition)`, a uniform branch on `WeatherFlagEnabled` and `Wetness` above 0, then a branch on
  the facing: e = Wetness x smoothstep(0.3, 0.8, the geometric normal's y) x the occlusion verdict (1 without
  `WeatherFlagOcclusion` or outside the map; else the 2 x 2 texels round the point, each 1 unless its depth lies above the
  point's by more than `OcclusionBias`, bilinearly weighted); the base colour times 1 - 0.5 e (1 - Metallic)
  PerceptualRoughness and the perceptual roughness min(r, lerp(r, `WetRoughness` 0.1, e)). The constants are decision 3E's,
  untuned. `Scene.slang` calls it at `EvaluateSurface`'s end for an Opaque or Mask material (a Blend one stays dry), so the
  prepass, the forward pass and picking share it (`PSOverdraw` does not call `EvaluateSurface`, so the overdraw layout keeps
  no b10 or t28); `Terrain.slang` at its `EvaluateSurface`'s end, for both the four- and the eight-layer surfaces. Without a
  Weather, or at Wetness 0, the function returns before any arithmetic: every existing golden stays byte-identical.
- **Lit particles** (decision 3C, exact): `Particles.slang`'s `PARTICLE_LIT` permutation (`Shaders.json`) declares the forward
  view set whole as set 0 (b10 and t28 among the unread) and the texture, sampler and SceneDepth as set 1, with the push
  constants `ParticleLitConstants` (`Shared/ParticleVertex.h`, 16 bytes: `Anisotropy` and padding); `VSLit` is `VSMain`
  with the vertex colour times `ShadeParticleLight` (W61.2's `Common/ParticleLighting.slang`) at the corner, the unlit
  permutation's `VSLit` being `VSMain`. `ParticlePass`: `PipelineCount` 5 (`ParticlesAlphaLit` 3, `ParticlesAdditiveLit` 4,
  the unlit pipelines taking `PARTICLE_LIT` 0), `Create` taking the forward view layout, `ParticlePassRun::Lit` and
  `Anisotropy` (the emitter's, clamped to +-0.9 and 0 when not finite), `ParticlePassInputs::ForwardSet` (null draws the lit
  runs unlit), batches split where the lighting or the anisotropy changes, the anisotropy pushed before each lit draw; the
  motion of a lit run is drawn with `ParticlesVelocity` as an unlit run's. `SceneRenderer::State::GetViewForwardSet` (the
  forward stage's set from the view's cache) serves the Precipitation pass and the main view's particles; a mirror view's
  particles light with the mirror's forward set.
- **Stats:** `RenderStats::LitParticles` after `PrecipitationSplashes` (the particles of the Lit runs the row drew),
  `stats.get`'s `litParticles`, and the Stats panel's "Weather" row "N drops / N splashes / N lit particles" (its W61.2 test
  renamed in place: "StatsPanel: a displayed view shows its weather's drops, splashes and lit particles after its terrain").
- **Declarations:** `Particles` 5: 103 pipelines on the branch; the totals' cases amended in place.
- **Tests:** "ParticlePass: a Lit emitter's quads run apart from an Unlit one's" (CPU); "Particles: a lit particle takes its
  lights' colour through its phase, and with no light only the ambient" and "Particles: a lit particle in a cascade's shadow
  is darker than one in the sun" (`ParticlePassTests.cpp`); "Wetness: a wet surface under the open sky darkens and glosses,
  and one under a roof or facing down stays dry", "Wetness: a terrain under the open sky wets like a mesh, and SceneRoughness
  carries the wet roughness", "Wetness: without a Weather, or at Wetness 0, a view draws the same bytes as before" and
  "Weather: a renderer drawing rain, wet surfaces and lit particles recovers from a device loss with the same image"
  (`WetnessTests.cpp`); "StatsGet: the view summary reports precipitation drops, splashes and lit particles, and the session
  its particle collisions" (a non-zero `particleCollisions` in play, the lead's rule, 0 once play stops);
  `ParticleLitConstants` in the shared structs.
- **Runs** (logs in `bin/Reviews/P11/scratch/M61-builder/`), with the W61.2 review's fixes: Debug and Release builds; the
  fixes' regression cases on a deliberately broken tree (`unit-broken.log`, `unit-float.log`: the face's box check, the
  turned Local bounce and the world-time case fail; `gpu-broken.log`: the splash spread and the seabed fail) and on the fixed
  one (`unit-w3d.log`); the unfiltered Debug unit suite (sharded, `--test-timeout-scale 3`, `unit-w3-full.log`): every case
  passed but the world-time case, whose reference missed the system's first step (a test fix), rerun alone after it; the gpu
  groups Wetness, Particles, Weather, Precipitation, Pipelines, terrain SceneRenderer and RenderPassDeclarations at Vulkan 1.4
  and 1.3 (`gpu-w3b.log`, 36 cases each); every golden in Release (`golden-w3.log`); `GenerateDocs.py --config Debug`
  (Methods.json's `litParticles`) and `--check`; `Lint.py`; `Format.py --check` (`format-w3.log`).
- **A departure the record first missed** (the W61.3 review's finding 2): **a third shared struct,** `ParticleLitConstants`
  (`Shared/ParticleVertex.h`, 16 bytes: the run's anisotropy and padding), beside decision 3's one: the `PARTICLE_LIT`
  permutation's push constants, filling the forward view layout's 16-byte push-constant range (a `static_assert` and "Shaders:
  LayoutsMatchReflection" check it), after `PrecipitationDrawConstants` in `ShadersTests.cpp`'s list. A header only M61
  touches in phase 11; main's ledger lists it at `3a93023b`, merged at `beb22a2d`.

### The W61.3 review's fixes

The lead's review of W61.3 (`bin/Reviews/P11/M61-W3-review.md`, of `000ea6cb`): 1 major, 3 minor and 5 nits, all fixed in
W61.4's checkpoint.
1. **Major: wetness dried every surface below the occlusion face's depth range.** The map is cleared to depth 0 and a caster
   below the face is clamped to 0, so an empty texel compared above a point below the face (its depth negative) and read as
   an occluder. An empty texel now holds no surface (`occluder > 0.0 && occluder > clip.z + OcclusionBias`,
   `Common/Wetness.slang`), so a point below the face is exposed unless a surface the face holds lies above it. "Wetness: a
   wet surface under the open sky darkens and glosses, and one under a roof or facing down stays dry" adds a Weather of Area
   5 round a camera 12 m up (the face centred 11.25 m up, its half depth 8.75 m) over a floor at 0 with a roof 5 m up over
   part of it: the open floor wet (darker, its SceneRoughness lower), the floor under the roof the dry bytes. Without the fix
   the open floor stays dry and the case fails.
2. **Minor: `ParticleLitConstants` without its ledger line.** Main's ledger lists it (`3a93023b`), merged; the departure is
   recorded above.
3. **Minor: a surface met its own image in the map.** The lookup point moves `WetLookupOffsetTexels` (2) of the map's
   texels' world size (3.5 Area / 1,024 each, taken from the face's matrix) off the surface along its geometric normal,
   decision 3E's tuning, as a shadow receiver is offset: the offset point stands d / cos θ above the surface under it, more
   than the filter's reach of a texel's run up a slope of θ for d of two texels at any slope, and above its own coarser level
   of detail in the map (a caster at its shadow level) while that lies less than the offset and the map's one-texel bias
   above it (about three texels on level ground under straight rain; corrected by the W61.4 review's finding 2). The first Wetness case
   adds a quad sloped 60 degrees at Area 30 (texels of 10 cm, several pixels each): its SceneRoughness over a 5 x 5 grid of
   its interior varies by one level at most and lies below the dry one; and a quad whose level 1, which its shadow faces
   draw, lies 5 cm above its level 0 at Area 10 (a texel 3.4 cm): it wets as the open floor does. Without the offset both
   fail. The residual limit, a coarser level above its surface by more than the offset and the bias (about three texels,
   10.5 Area / 1,024: about 26 cm at the default Area, on level ground under straight rain; about 2.7 texels under the 45°
   slant), is in `Docs/Backlog.md` §6.
4. **Minor: two untested behaviours.** "PlanarReflections: particles show in a mirror as the mirror camera sees them"
   renders its emitter again under a red directional light without ambient light: Unlit, the particle's image keeps its
   orange; Lit, which lights it with the mirror's forward set, it is red without green. The first Wetness case adds a Blend
   quad facing up under the open sky with only the clear colour behind it: wet, its pixels are the dry bytes.
5. **Nit: Unlit batches split by anisotropy.** An Unlit run takes no anisotropy (`PlanParticlePass`), so Unlit emitters
   whose looks' `Anisotropy` differ batch as before M61. "ParticlePass: a Lit emitter's quads run apart from an Unlit one's"
   gives its Unlit emitter's look an anisotropy of 0.5 and asserts its run's 0 (it fails without the fix).
6. **Nit:** item 1 of the W61.2 review's fixes reworded (the splashes under a slant land downwind).
7. **Nit:** `SceneRenderer.h`'s pipeline list and `PrecipitationPassTests.cpp`'s calm-wind comment re-flowed.
8. **Nit:** W61.1's review box ticked.
9. **Nit:** `Lint.py` and `Format.py --check` run on W61.4's final tree, after its last edit, their logs kept.

## The W61.4 record

W61.4, coverage, tools and documents, on `milestone/m61` (the builder, 2026-12-07).

- **FeatureTest** (decision 3K, exact):
  - `Scaffold/Weather.jsonl` (IdSeed 5801, Renderer none) writes `Assets/Heightfields/Weather/Island.heightfield`,
    `Assets/Materials/Weather/Deck.material` and `Rock.material`, `Assets/Scenes/Weather.scene` and the suite
    `Assets/Tests/Weather/Weather.test.luau`, bound in `Suites.jsonl` with `Isolation` Case in every mode. The scene: a 64 m
    `Terrain` (`Island`, flat) with a hole of 2.5 m at (16, 40) cut by `terrain.edit`; an Ocean (`Sea`, 1 m down, one wave);
    `Storm`'s Weather (Snow, Rate 0.3, Area 20, FallSpeed 1.2, DropLength 0.3, DropWidth 0.02, Color (0.9, 0.92, 1, 0.6),
    Splashes false, SplashSize 0.2, Wetness 0.4, Seed 7: every field off its default); `Gale`'s Wind; a deck and a roof on
    four posts, two rocks, a sun and a spot lamp; `GroundDrop` (a burst of 8 at rest 2 m above the terrain, a default
    ParticleWorld), `HoleDrop` (the same over the hole, `CollideWater` false, `CollidePlane` at -3 m), `Bouncer` (Bounce 0.6,
    Friction 0.4, `SubEmitter` `/Splash`, `SubEmitCount` 6; an Unlit look of Anisotropy 0.2), `Splash` (Rate 0, a Lit look of
    Anisotropy -0.3) and `Spray` (over the sea, `CollideTerrain` false, `WindInfluence` 2; a Lit look of Anisotropy 0.6).
  - The suite's seven cases: each ParticleWorld emitter's and `Splash`'s digest after 96 ticks, committed from the Release
    editor's run and equal in the Debug editor's (`e036492c53e603a2`, `8eac0ea67901ea54`, `e1c03a39f03aafb2`,
    `3df4f6a71ade04d9`, `a7574a6e54fddce6`); the bursts after 30, 52 and 80 ticks (both whole; none beside the hole and the
    whole burst through it; none left at the plane); `Splash` empty without a `SubEmitter`; every Weather field through the
    proxy with six refusals, ending at Rain; the storm passing, ending at None; every ParticleWorld field with six refusals;
    the looks' `Lighting` and `Anisotropy` with two refusals. `Test.Screenshot` where `Application.GetStats().RenderAvailable`
    holds.
  - **A departure from decision 3K: gate 1b's Rain and None come from the suite, not the golden scenes.** The coverage
    recorder counts only the scenes the FeatureTestRunner simulates (`Engine/Testing/CoverageGates.h`: "Golden scenes are
    rendered only by the doctest goldens and never count"), so the golden scenes' Rain and None would leave both values
    uncovered. Two of the suite's cases end with the precipitation at Rain and at None, which the recorder records at the
    cases' ends, as `SubScenes`' cases do for `SubSceneState`; the golden scenes keep their Rain and None.
  - `Scaffold/GoldenWeather.jsonl` (IdSeed 5802, Renderer none, `GoldenDirectories` `Assets/Materials/GoldenWeather` and
    `Assets/Scenes/GoldenWeather`; both scaffolds listed last before `Suites.jsonl`): materials Stone, Roof, Rock and Wood;
    `Weather.scene`, a lamp-lit gallery at night in rain (a 10 m stone deck and a 5.4 m roof 3.2 m up on four posts, a dim
    casting moon, a casting warm spot lamp under the roof's back corner shining out over the deck's open ring, `DryRock` under
    the roof and `WetRock` in the lamp's cone; Rain, Rate 0.8, Area 16, FallSpeed 9, DropLength 0.5, DropWidth 0.025, Color
    (0.8, 0.85, 0.95, 0.35), Splashes, SplashSize 0.25, Wetness 0.9, Seed 11; manual exposure, FXAA, no SSAO or bloom); and
    `ParticlesLit.scene`, sea spray at dusk (a Sky naming a casting sun 4 degrees above the sea ahead, an Ocean of two waves,
    a wooden pier, six rocks, an orange point lamp of range 2.2 m on a post at x = -0.6; spray columns of 80 particles a
    second fading over their lives at x = -5.6, -4.0 and -2.4 with a look Lit of Anisotropy 0.6, and at 2.4, 4.0 and 5.6 with
    the same look Unlit; a Weather of None with Wetness 0.7, the wet pier; AgX, manual exposure, FXAA, no SSAO or bloom).
  - `ParticleLook.jsonl` (3001): the Ring's look Lit with Anisotropy -0.4; its suite round-trips `Lighting` and `Anisotropy`
    on the flame, reads the ring's and refuses an Anisotropy of 0.95 and a Lighting "Glow"; its digests do not move.
  - `Scaffold.py` regenerated FeatureTest on the branch (143 scaffolds; `ParticleLook.scene` re-saved with its Ring Lit; no
    replay re-recorded) and `Scaffold.py --check` passed byte for byte.
- **The goldens** (`Tests/Source/Golden/WeatherGoldenTests.cpp`):
  - `Golden: Weather`: the scene at time 0 twice, the same bytes, and without its Weather other bytes; the snapshot's Weather
    Rain with splashes, wetness and time 0.
  - `Golden: ParticlesLit`: the emitters stepped 64 ticks, as `Golden: ParticleLook`'s are; the spray alone over black (the
    meshes, terrains and waters removed, the camera's clear black instead of the sky) at dusk and at night (the sun's light
    turned 25 degrees below the horizon and `ApplySkyLightDriving` again, as `Golden: SkyDay` does): the two Lit columns out
    of the lamp's reach (every particle left of x = -2.9) have a night mean luma below a tenth of their dusk one,
    and the three Unlit columns draw the same bytes at dusk and at night; the scene twice, the same bytes. The night check
    measures the spray alone, so the sky's and the sea's own darkening cannot stand in for the spray's, and leaves out the
    lamp's column, which the lamp lights by night too.
  - The images (`Tests/Golden/nvidia-62x/Weather.png`, `ParticlesLit.png`) written by `--update-golden` on the tree with the
    W61.3 review's fixes and reviewed: in `Weather`, rain streaks over the whole
    view but in the space under the roof, crowns on the roof's top and the deck's open ring, the deck dark and glossy in the
    open and lighter under the roof, the wet rock dark with the lamp's highlight beside the dry rock under the roof, and the
    lamp's pool and the drops lit in its cone; in `ParticlesLit`, the Lit columns orange against the sunset and the Unlit
    ones white, the sun's path glinting on the wet pier.
- **Python** (decision 3L): `Tests/Automation/test_weather.py`: a Weather and a ParticleWorld with a Lit look through
  `edit.batch`, read back through `entity.get`, their schemas (field order, enum values, units) and ParticleLook's two
  fields through `component.schema`, a second Weather and three out-of-range values refused; in play, `stats.get`'s
  `particleCollisions` above 0 for a hose shot down at a plane, 0 without a session and after `play.stop`; with
  `require_gpu()`, an editor with `--headless-game-view` whose game view counts 32,768 `precipitationDrops` and some
  `precipitationSplashes` with the `Precipitation` and `PrecipitationOcclusion` rows, and whose game-view screenshot's
  bottom third, which sees only the floor under a 12 m roof from a camera under it, is the same bytes with Rate 0.5 as with
  Rate 0 while its top third, beyond the roof's edge, is not. `test_particle_look.py`'s field list was amended at W61.1.
- **Perf.py's `weather` part** (decision 3J; the last part, its three budgets last in `BUDGETS`): a `--renderer none` editor
  measures `particles/World4096/stepMs` (`Assets/Perf/ParticleWorld4096.scene`: the terrain part's 1,025-sample island,
  imported again as `Assets/Perf/World1025.heightfield`, an Ocean 30 m up, a Wind and one emitter of 4,096 particles
  (Rate 2,048, lifetimes of 2 s) thrown down from a flat box 90 m up over the island, its ParticleWorld bouncing them, its
  `WindInfluence` 1; after 160 warm-up ticks, the play.step time per tick of 8 calls of 30 ticks with render "None", one
  Particles phase a tick; captured only when the emitter holds its 4,096), and a `--headless-game-view` editor at 1920 x
  1080 measures `weather/Storm/gpuMs` (`Assets/Perf/Storm.scene`: 64 roofed houses on a 200 m ground with raised hills,
  rain at Rate 1 with splashes over the default 25 m box and a camera moved at 6.25 m/s by `Assets/Perf/StormDolly.luau`;
  the `PrecipitationOcclusion` and `Precipitation` rows) and `particles/Lit/gpuCostMs` (`Assets/Perf/LitParticles.scene`:
  four clouds of 4,096 Alpha particles burst at once under a casting sun with four cascades and four point lamps; the
  `Particles` row with the looks Lit less the median with them Unlit, the sets alternating run by run in one session). Tests
  in `test_perf.py`: the part's budgets, scenes and order; both GPU metrics captured only when the view drew the drops and
  splashes and the lit particles; the Lit and Unlit sets alternating run by run; the CPU metric captured only with its
  4,096 particles; the terrain case's part-order assertion amended in place (the terrain part is no longer the last).
  Measured on `nvidia-62x` under the builders' load (`perf-w4.json`, `perf-w4.log`), all within their
  budgets: `particles/World4096/stepMs` 0.438 ms a tick (1.0), `weather/Storm/gpuMs` 0.183 ms (1.0; 32 of 32 samples
  kept) and `particles/Lit/gpuCostMs` 0.011 ms (0.3; the row's medians 0.386 ms Lit and 0.375 ms Unlit, 63 of 64
  samples kept), with the partial capture's usual warning (no look part to judge the GPU's state against).
- **Documents:** Architecture §5.3 (the `ParticleLook` fields, the `ParticleWorld` and `Weather` rows), §5.7 step 3a, §8.2,
  §8.3 (the `PrecipitationOcclusion` and `Precipitation` rows, the Particles row's lit pipelines, the "Weather", "Wetness"
  and "Lit particles" paragraphs), §8.4 (b10 and t28, "The weather's layouts"), §8.7 (the occlusion face, 117 caster
  slots), §11.5, §13.7 (the code and the stats fields), §15.4 and §15.5; the Roadmap's M61 FeatureTest and accepted-limit
  bullets; `Docs/Backlog.md` §2 (the lit-smoke row closed, the wind row narrowed to terrains, water and cloth, three rows
  of decision 1's deferrals) and §6 (the collision row amended, six rows of decision 1's accepted limits and the W61.3
  review's residual); game-building's `effects.md` (lit looks, collisions and a Weather section) and its index line,
  game-debugging's `SKILL.md` line (237 bytes, after M54's), golden-images' scene list. `validation-codes.md`'s row landed
  at W61.1. The landing writes §1's landed note, the totals at 108 and their comments.
- **The references:** unchanged by W61.4; `GenerateDocs.py --check --config Debug` passed.
- **Runs** (logs in `bin/Reviews/P11/scratch/M61-builder/`): the scaffolds run alone by hand in a `--renderer none` Release
  editor and their suite with `--run-tests --filter "Weather/"` in the Release and Debug editors (`w4/`), the digests
  committed from it; `Scaffold.py` and `--check` (`scaffold-w4.log`, `scaffold-check-w4.log`); the Debug feature suite once,
  unfiltered (`feature-w4.log`: 598 cases, the six gates green, the project unchanged; before the W61.3 review's fixes, which
  change no scaffold, suite or gate); Debug and Release builds, 0 warnings; the W61.3 review's regression proofs on the
  tree without the fixes (`unit-w4-broken.log`: the Unlit anisotropy; `gpu-w4-broken2.log`: the LOD quad, the floor below
  the face and the slope's stripes, the tests fixed and the shader not) and on the fixed one (`unit-w4.log`: ParticlePass
  and DocExamples, 17 cases; `gpu-w4.log`: Wetness, PlanarReflections' particles, Particles, Precipitation and Weather, 27
  cases at Vulkan 1.4 and 1.3); every golden in Release (`golden-w4.log`, `--test-timeout-scale 3` under the machine's
  load: 72 matched, 66 at 0/255, the six shadow goldens at main's own known differences, the six editor-UI images
  included); the automation cases test_weather, test_particle_look and test_perf (`auto-w4.log`, 54 passed, the GPU case
  run); Perf.py `--only weather` (`perf-w4.log`); `GenerateDocs.py --check --config Debug` (`gendocs-check-w4.log`);
  `Format.py --check` and `Lint.py` on the final tree (`format-w4.log`, `lint-w4.log`).
- **Departures the record first left unnamed** (named by the W61.4 review, accepted):
  - **A second golden directory.** `GoldenWeather.jsonl`'s `GoldenDirectories` holds `Assets/Materials/GoldenWeather`
    beside decision 3K's `Assets/Scenes/GoldenWeather`: a golden scaffold writes only below its own directories, so its
    materials need one, as M46's do.
  - **The feature suite ran before the W61.3 review's fixes.** The Debug feature run (`feature-w4.log`) came before the
    wetness shader's and `ParticlePass`'s fixes, which change no scaffold, suite, case or gate, so it was not run again.

### The W61.4 review's fixes

The lead's review of W61.4 (`bin/Reviews/P11/M61-W4-review.md`, of `b3b4e2db`): 4 nits, all fixed.
1. **Nit:** `Scripts/Perf.py` takes two blank lines before `weather_world_ops` and `run_editor` (PEP 8); Lint's Python step
   and `test_perf.py` run again (`lint-w4b.log`, `test-perf-w4b.log`).
2. **Nit: the wetness limit understated.** A coarser level keeps its surface dry only above the lookup's offset and the
   map's one-texel bias: about three texels (10.5 Area / 1,024, about 26 cm at the default Area) on level ground under
   straight rain and about 2.7 under the 45° slant, not two texels (17 cm). `Docs/Backlog.md` §6, the Roadmap's accepted
   limits and the W61.3 review's fix 3 above say so.
3. **Nit:** `ParticlePassRun::Anisotropy`'s comment (`Renderer/ParticlePass.h`): a Lit run's value is its emitter's clamped
   to ±0.9 (0 when not finite), an Unlit run's 0.
4. **Nit:** Architecture §15.5's golden-scenes row names `GoldenWeather/Weather.scene` and `GoldenWeather/ParticlesLit.scene`.

## Before milestone completion

- [x] W61.1 committed; [x] the lead's review pass taken and every finding fixed.
- [x] W61.2 committed; [x] the lead's review pass taken and every finding fixed.
- [x] W61.3 committed; [x] the lead's review pass taken and every finding fixed.
- [x] W61.4 committed; [x] the lead's review pass taken and every finding fixed.
- [ ] The landing: last in phase 11's batch (M62, M63, M60, M59, M61), right after M59, its adaptation over M59's hunks reviewed in the merge review; the last lander's duties done on the merged tree (`EngineVersionString` 0.12.0, FeatureTest regenerated with its three look scenes re-saved, the six editor-UI images rendered and reviewed, the pipeline totals' comments at 108, the references); the merge review's findings fixed, the Debug gpu bound measured, every golden byte-identical against main's build, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [x] Architecture, the Roadmap, the skills, the Backlog (§2, §6) and the generated references describe what landed.
- [ ] S11 part 1's "How the game will check it" met in the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above.
