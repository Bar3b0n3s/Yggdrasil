# 0087 — M65 Island streaming

- **Status:** accepted, the milestone's plan and record, in phase 12 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M65's builder amends this record on `milestone/m65` as each wave lands, in "The W65.1 record" to "The W65.4 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-12-08.
- **Decided by:**
  - the product owner: the program, M65's design default and its gate (ADR 0060 decisions 2, 4, 6 and 7), S06's split into sub-scenes (M50) and streaming (M65, phase 12), a fixed activation delay that the game chooses with a short stall rather than a replay that records the ready tick (the owner's answer 7), the hardening once at phase 12's end (answer 4) and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's questions and the Backlog rows decided (decision 4: per-island navigation out, against ADR 0060 decision 4's first wording, amended in phase 12's documents commit), S06's every-tick recompose placed in M65 (`Docs/Decisions/0085-phase-12-setup.md` decision 1, "Placed elsewhere"), the incremental composition's units with a whole composition while a refusal is kept (decision 3B), the train order (M64 first, M65 last and the program's last lander: ADR 0060's "Phase 12 reservation ledger"), the IdSeed block 6200-6299 and the ledger needs; every finding of the lead's cross-check of the two drafts (`bin/Reviews/P12/adr/phase12-crosscheck.md`, 31 findings) that concerns M65, applied with the lead's decisions on them (`bin/Reviews/P12/planning-notes.md`); recorded by the lead.
- **Base:** main `abfef485`, engine 0.12.0 (`Engine/Source/Engine/Core/BuildId.h:45`): phase 11's gated tree (`eedf519b`) with phase 12's setup (ADR 0085) committed, designed as if it has landed. The setup touches M65 only through the gates' tooling: the Debug unit suite in shards and the hardening's bounds, whose soak deadline counts phase 12's expected 155 subjects (ADR 0085 decision 1 item 4b). Every value this record calls today's was read at `abfef485`; `Docs/Backlog.md`'s lines are cited there too, and phase 12's documents commit, which splits §1's phase 12 row in two, moves each line from 65 on by one.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17; ADR 0051;
  - ADR 0060 decisions 2, 4, 6, 7, 8 and 9, the owner's answers 4, 7 and 8, and its "Phase 12 reservation ledger"; ADR 0085 decision 1;
  - ADR 0069 (M50's sub-scenes, decision 3N's four rows and its W50.3 record), ADR 0061 (M43's segments, change tracking and the Debug full-recompute check), ADR 0068 decisions 3G and 3H (M49's foliage bodies), ADR 0070 decisions 3A and 3C (M51's grid and the world's gathered bake), ADR 0079 decision 1 (the islands' validation and `GetStats`' heap);
  - Architecture §4.11, §5.5, §5.7, §7.2, §8.14, §9.2, §11.5, §13.5 and §15.5.
- **Brief:** Skerries' S06 (`Projects/Skerries/Design/EngineTasks/S06-SeamlessWorld.md`), items 2 (asynchronous loading) and 4 (physics and navigation per loaded scene) (`:30-36`), its checks (`:44-49`), its sections of 2026-12-02 (`:51-127`) and 2026-12-07 (`:129-153`), and its "Found, minor" (`:155-164`), with the README's line (2026-12-08). Items 1, 3 and 5 landed with M50.
- **Research:** `bin/Reviews/P8/research/scale.md`, its S06 section (`:633-913`), part C (`:772-798`), part D (`:800-802`) and questions 7 and 8 (`:998-1005`), re-verified at `abfef485`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** Sailing between islands without a loading screen: assets read on workers, GPU uploads spread over frames, no frame over a stated budget (item 2); an island's bodies and navigation coming and going with it (item 4). Its checks: a Dist crossing from Landfall to Ridgeback with no frame over 33 ms and memory back after Landfall unloads; the crossing's autopilot replay at `strictHash` in Debug, Release and Dist; Landfall's lit beacon seen from Ridgeback at night.
- **The slice's measurements** (S06, read as reported; Release editor, one tick a frame):
  - The Hollows' placement tick takes 74 ms: 59.5 ms in `PlaySession::StartFlush`, of which 58.7 ms is `PhysicsSystem::Rebuild`; `SubScenes::Place` 1.7 ms; `PhysicsFoliage::Shapes` and `Bodies` 0.1 ms (`S06:149-153`). The "three `Prepare` jobs about 9 ms each on workers" are UNVERIFIED by name: the only `Prepare` zone in the code is `SubScenes::Prepare`, on the main thread (`Scene/SubScenes.cpp:471`), and worker zones are `JobSystem.Job`.
  - Unloading Landfall and the Sandbar costs a tick 6 ms longer and frees 179 entities, 58 bodies, 21 voices and 15 to 17 MB of the heap; the Hollows' unload about 23 ms; Landfall's placement about 50 ms (`S06:92-97`, `:145-148`).
  - On Landfall, `PhysicsSystem::Rebuild` and `ScriptEngine::RebuildSceneLookup` run every fixed step: 0.5 and 0.23 ms of a 4.6 ms step in Release, 15 and 4.8 ms in Debug (`S06:157-164`).
  - M50's synthetic island (1,500 entities beside 6,000): the activation tick 17.20 ms against its 16 ms budget; the placement 8.02 ms, the physics record and recomposition 3.55 ms, the name index 2.56 ms, the preparation 5.83 ms on its own tick (ADR 0069's W50.3 record; `Docs/Backlog.md:341`).
  - The game streams with `Manual` anchors and its own `IslandAnchor` rule (300 m to the island's rectangle in, 450 m out, a hold count), `ActivationDelayTicks` 30 (`S06:66-70`).
- **What the engine has today** (each at `abfef485`):
  - **Preparation is synchronous.** The first `SubScenes` phase that sees a request loads the island's asset (`AssetManager::Load`) and reads its document on the main thread (`Scene/SubScenes.cpp:469-488`, called from step 2 `:557-574`); the activation tick places it (`:576-606`). The phase runs before the start flush (`Session/PlaySession.cpp:2311-2318`; `RunSubScenes` `:850-868`).
  - **Workers exist.** `AssetManager::LoadAsync` decodes on jobs and publishes on the main thread (`Asset/AssetManager.h:63-64`, `:94`; `MainThreadQueue::Drain`, `App/FrameLoop.cpp:151`); jobs take and return values (`Core/Jobs/JobSystem.h:204`: `JobSystem(0)` runs inline). `SceneSerializer::ReadDocument` is pure (`Scene/SceneSerializer.h:75-81`). The session's specification has `Assets` but no job system (`Session/PlaySession.h:331-408`).
  - **Bodies compose the whole scene.** Every `on_construct`, `on_update` and `on_destroy` of nine components (RigidBody, the four colliders, CharacterController, MeshRenderer, TerrainCollider, Terrain) and MassProperties, and every `DisabledTag` construct or destroy, sets `ComponentsChanged` (`Scene/PhysicsSystem.cpp:166-171`, `:535-553`, `:587-592`); the next PreStep's `Rebuild` runs `ComposePhysicsBodies` over the whole canonical order (`:1711-1717`, `:1485-1490`; `Scene/PhysicsComposition.cpp:532-545`), and any structure revision makes `RecordHierarchy` copy every entity's parent (`PhysicsSystem.cpp:607-627`). An island's bodies are made by that same whole `Rebuild` at its start flush (`PlaySession.cpp:806-813`). A whole `Rebuild` also, in plan order and interleaved with the creations, re-creates a body whose settings changed (`RemoveBody` then `CreateBody`, `PhysicsSystem.cpp:1575-1586`) and a character whose description changed (`:1560-1565`), reshapes every owner `FindShapeChanges` names (`:1035-1062`, `:1530`, `:1593`), a refused reshape removing the body (`:1394`, `:1404`, `:1412`, `:1419`), re-attempts every creatable plan without a body (`:1568-1572`), and retries a Foliage's refused cells (`SynchronizeFoliage(true, ...)`, `:1601`; `PhysicsSystemFoliage.cpp:213-214`).
  - **Shapes are built where bodies are.** A terrain collider's height field is built at each body creation (`Physics/PhysicsShape.cpp:329-410`, up to 1,025 samples a side, `:298`); mesh shapes are cached per session (`Scene/PhysicsComposition.h:158-188`). `PhysicsShape` is "created and destroyed on the main thread" (`Physics/PhysicsShape.h:156-157`); Jolt's references are atomic (`Vendor/JoltPhysics/Jolt/Core/Reference.h:40-51`). `PhysicsWorld::CreateBodies` adds a batch through Jolt's `AddBodiesPrepare` with the handles one-at-a-time creation gives (`Physics/PhysicsWorld.h:225-237`).
  - **The name index** is rebuilt over every entity at the first `Scene.Find*` after any structure revision or `Name`/`Tags` write (`Scripting/Private/ScriptEngineState.cpp:150-191`), enabling and disabling included though it lists disabled entities too (`Docs/Backlog.md:490`).
  - **GPU uploads happen at first draw**, one command list executed at once per mirror (`Renderer/GpuResourceCache.h:292`). Mirrors of unused assets go only after a newly shown scene (`releaseUnused`, `Renderer/StaleMirrorSchedule.h:12-31`; `Runtime/RuntimeApp.cpp:1306-1317`, `Editor/Source/Editor/EditorApp.cpp:1413-1422`), and `RuntimeApp::OnSafePoint` collects only with a GPU cache (`RuntimeApp.cpp:1312`); `TrimUnused` already drops the mirrors of assets the manager no longer has loaded (`GpuResourceCache.h:430-442`).
  - **Assets stay loaded.** `RuntimeAssetManager` keeps each published asset (`Asset/RuntimeAssetManager.cpp:35`, `:51-53`); the manager has no release, though `AssetState::Unloaded` already says "(or released)" (`AssetManager.h:31`). Components hold handles, not references (`Scene/Components/MeshRendererComponent.h:15-16`). A version is "0 until it first loads, 1 after, +1 per hot reload" (`AssetManager.h:166-169`), and bodies key their asset inputs on it (`PhysicsSystem.cpp:1064-1071`).
  - **Navigation** is the world's one mesh, built at the session's start (`PlaySession.cpp:223-244`) with global per-agent bookkeeping: the height order, the areas and a node pool sized to the mesh (`Navigation/NavigationWorld.cpp:570-627`). The world's bake gathers every anchor's island (ADR 0070 decision 3C); Skerries' world mesh holds all seven islands, both leaps joined (`S06:64-65`).
- **The every-tick recompose, found** (ADR 0085 decision 1; the brief's candidates read one by one):
  - **No engine system moves the structure every tick.** The structure revision moves only at a creation, a destruction, a reparent or sibling move, a `Relationship` write, a `DisabledTag` change and `Clear` (`Scene/Scene.cpp:335`, `:379`, `:582`, `:729-741`, `:805`); nothing in the engine creates or destroys an entity per tick but scripts, native systems, prefab instantiation and placement.
  - **Each candidate, read:** islands (`SubScenes::Step` patches `SubScene` on state changes only and toggles a `Proxy` at placement and unload, `SubScenes.cpp:69`, `:297`, `:392`, `:425-467`); the scatter's colliders (a `Foliage` write marks only `FoliageChanged`, `PhysicsSystemFoliage.cpp:103-105`, `:120-133`); water bodies (`PhysicsSystemBuoyancy.cpp` writes no component); riding (`RideGround` switches in place, `PhysicsSystem.cpp:1549-1551`); crowds (`NavAgent.Velocity`, not a physics component, `Session/NavigationAgents.cpp:84`); decals and trails (runtime state components, which move neither the revision nor a physics signal, `Scene/DecalSets.cpp:112`, `Scene/TrailSystem.cpp:40-58`, `:102`); animation, IK, bone attachments and particles likewise (`AnimationSystem.cpp:280`, `AnimatorIk.cpp:596`, `BoneAttachments.cpp:398`, `ParticleSystem.cpp:56`, `:75`). None does it.
  - **So a script (or graph) call does it, through two engine over-triggers:**
    1. a `DisabledTag` change recomposes the whole physics scene whatever the entity holds and whatever the net change, and invalidates the name index (`PhysicsSystem.cpp:552-553`; `Scene.cpp:736-740`; `Entity.cpp:168-177`);
    2. any proxy write to one of the nine components recomposes the whole scene, though `WriteField` never compares the value (`Scripting/ScriptProxy.cpp:195-232`) and the rebuild then finds nothing changed (`ReplaceShape`'s same-value rule, `PhysicsSystem.cpp:1397-1398`), as do writes of fields the composition never reads (a `MeshRenderer`'s materials, a CharacterController's in-place `GravityFactor`).
  - **The calls consistent with every observation** (both rebuilds each tick; every entity's parent and active flag equal 16 ticks apart; Landfall's content off does not stop it; none at the Hollows' camp) are an entity turned off and on again within one tick, a "hide every prompt, show the nearest" pattern, or an unchanged physics write beside a `Name` or `Tags` write, which rebuilds the index through its `on_update` connections (`ScriptEngineState.cpp:161-164`) with no structure change: 2 alone moves no structure revision and no name, so it cannot rebuild the index. The game's scripts are not this program's to read; decision 3A's cause record names the entity on the game's tree, and the fix makes every one of these patterns free of a composition and a rebuild.
- **Corrections to the brief** (to the Skerries session through the product owner at the phase's end):
  1. **The every-tick recompose is not the engine's own work** but an entity turned off and on within a tick, or an unchanged physics write (with a `Name` or `Tags` write, which also rebuilt the index); from 0.13.0 none composes physics or rebuilds the index (a name or tag write updates its entity's entries only), and `stats.get`'s `structure` and `Application.GetStats().PhysicsCompositions` name what still composes.
  2. **"A script learns when a load is done"** stays the activation tick (`OnSubSceneLoaded`); workers end the stall only when `ActivationDelayTicks` covers the preparation, which `subScenes/PrepareTerrain/ms` measures. Skerries' 30 ticks (0.5 s at 60 Hz) should cover a slice island (UNVERIFIED until W65.4 measures it).
  3. **A damaged island file** now fails at its activation tick, not at the request; a null or non-scene `Scene` still fails at once.
  4. **Navigation stays the world's one mesh,** gathered over its islands at the bake (decision 4.7); an island's own mesh does not join at run time.
  5. **An unload frees the island's assets** that it alone loaded, and their GPU mirrors; assets a world script loaded with `Assets.Load` stay.

## Decisions

### 1. Scope

S06 items 2 and 4 and S06's every-tick finding, as one milestone, M65, in phase 12, last in phase 12's train order (M64, M65; ADR 0060's phase 12 ledger) and so the program's last lander. It delivers:
- the structure's change marks: no physics composition and no name-index rebuild for a change that changes nothing they read, and a record of what caused each composition (the S06 finding);
- incremental physics composition: a change composes only the subtrees it can alter, an island's activation and unload included;
- asynchronous preparation on jobs (the document, its assets, its terrain and mesh shapes) between the request and the activation tick, with a wait at that tick when it is not done;
- GPU uploads of an island's meshes and textures spread over the frames before its activation, under a per-frame byte budget;
- asset eviction at an unload, versions kept;
- `stats.get` and `Application.GetStats` counters, two perf metrics, FeatureTest coverage in every mode, a soak subject.

**Out** (`Docs/Backlog.md` §2 or §6 at landing; the rows of per-island navigation, the search box, `Distance` to a box and references across islands are re-worded "later, on a game's brief" at phase 12's documents commit, with this record as their source):
- **Per-island navigation** (§2 `:197`; a departure from ADR 0060 decision 4's first wording, amended with it; decision 4.7): ~2 sessions; no hash moves for content without island meshes.
- **The navigation query's search box** (§6 `:448`): kept as an accepted limit: without joins nothing makes it worse, and a walk over the stored tiles could change which of two equally near polygons a query returns, and so a game's answers.
- **Spreading an island's creation over ticks** (§2 `:198`): out unless W65.2's measurement says otherwise (decision 4.5); no hash.
- **`Distance` to a box or bounds, and a hold count** (§2 `:200`): ~0.75 session; new `SubScene` fields re-hash every scene with an anchor, Skerries' seven replays and `SubScenes.replay` among them; the game's `IslandAnchor` serves.
- **An entity reference across islands** (§2 `:201`): ~1.5 sessions (a reference form, its validation and inspector); no hash for existing scenes; the game's paths serve.
- **A project setting for the upload budget** (a constant, decision 4.4).

**Accepted at landing** (§6):
- An activation whose preparation is not done waits for it at the activation tick: a stall, never a divergence.
- A job-found preparation failure, or a job the system cancelled, is reported at the activation tick.
- Eviction releases only what an island's preparation first loaded; a released asset a later use needs loads again on the main thread at its old version.
- The upload budget is a constant 8 MiB a frame, at least one mirror a frame; a mirror the first draw needs before its turn uploads then.
- A composition at `MaxBodies` composes the whole scene, as before; so does every composition while the session keeps a refused body plan or a refused Foliage cell, and a refusal is retried only at the next composition (no longer every tick a script touched physics).
- M60's photo and `viewport.screenshot` wait for every load in flight (`WaitIdle`: `RuntimeApp.cpp:574`, `EditorCore/Automation/ViewportMethods.cpp:160`), an island's preparation included: presentation only.
- The activation tick's wait drains the whole main-thread queue, as `WaitIdle` does, between two phases of the fixed step; a drained task that would touch the session is deferred to after the tick (decision 3D).

### 2. Structure: one milestone, four waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 12 | M65 | Island streaming | S06 items 2 and 4; S06's every-tick finding | **last** in phase 12's train order (M64, M65; ADR 0060's phase 12 ledger; ADR 0060 decision 2's readiness order): its merge appends after M64's in every shared list and keeps M64's word in `SubScenes.h`; as the program's last lander it sets `EngineVersionString` 0.13.0, regenerates FeatureTest (every replay re-recorded at 0.13.0 at its kept hash), renders the six editor-UI images, checks the pipeline totals' comments at M64's 109, regenerates the references and runs the gate | phase 12's batch gate, the program's one hardened gate: M65's `CI.py --milestone`, from the landing worktree | ~7 (W65.1 ~2.5, W65.2 ~1.5, W65.3 ~1.5, W65.4 ~1.5), +0.5 at risk (W65.1: the incremental composition's units, joints and vehicles); ADR 0060's ~6–7 (~7–7.5 as amended at phase 12's documents commit) |

One builder, on `milestone/m65` in `D:/Engine/.claude/worktrees/m65`, works the waves in order. No contract (ADR 0060 decision 7).
- **W65.1, the structure and the composition (~2.5, +0.5 at risk):** the marks and the cause record (3A), the incremental composition with its units, its whole compositions and its Debug check (3B), the name index (3C), the scene's structure change list with a moved entity's former parent, the regression cases and the differential case. Its first checkpoint fixes the scene's change list and the composition units, M42's way.
- **W65.2, preparation on jobs (~1.5):** the preparation and the wait (3D), the prepared shapes and the batch (3E), `PlaySessionSpecification::Jobs`, the failure and cancellation rules, the determinism cases with a held job; its record lists each kind of task the main-thread queue can hold at the activation tick's wait and how each keeps off the session (3D), and measures the activation tick's split (placement, composition units, shapes, scripts) once 3B and 3E are on the branch (decision 4.5).
- **W65.3, uploads and eviction (~1.5):** the prefetch under its budget in both hosts (3F), `AssetManager::Release` in both managers and the session's ledger (3G), the mirrors of released assets, the stats (3H), the gpu cases.
- **W65.4, coverage, tools and documents (~1.5):** FeatureTest's scaffolds, suite and replay (3K) with the soak subject's period, `test_sub_scenes.py`, Perf.py's metrics and the four M43 rows' measurement (3J), Architecture, the Roadmap, the Backlog, the skills and the generated references.

### 3. Design defaults: M65 Island streaming

**What M65 adds:** a `PlaySessionSpecification` member, an `AssetManager` member, two `stats.get` fields, five `GetStats` members, two perf metrics, three FeatureTest scenes and a replay.
**What it does not add:** a component, field, enum, validation code, settings section, namespace, proxy, callback, `IScriptHost` member, `PlaySessionPhase`, automation method, MCP tool, state-hash block, format version, render pass, pipeline, shader, golden, fuzz target, module rule or vendored library.

**A. The structure's marks and the cause record (`Scene/PhysicsSystem*.cpp`, `Private/PhysicsSystemState.h`).**
- **Marks, not a flag.** The signals (`PhysicsSystem.cpp:535-553`) mark the entity with its cause (`Written`, `Added`, `Removed`, `Enabled`, `Disabled`) and no longer set a scene-wide `ComponentsChanged`.
- **Composition inputs.** Each composed entity keeps the values the composition read from it: the presence and fields of RigidBody, the four colliders, TerrainCollider, MassProperties; a CharacterController's description fields (`Height`, `Radius`, `MaxSlopeAngle`, `StepHeight`, `Mass`, `Layer`); a Terrain's `Heightfield`, `Size`, `HeightScale` and layer surfaces; a MeshRenderer's `Mesh` only where a MeshCollider without a mesh reads it; its effective enabled state.
- **At PreStep,** a marked entity whose inputs are bit-equal is passed by and counted in `WritesIgnored`, its in-place settings (`GravityFactor`, `InheritGroundVelocity`, `RideGround`, today inside `Rebuild`, `PhysicsSystem.cpp:1546-1551`) applied directly. An entity whose inputs differ makes its composition unit dirty (B).
- **`DisabledTag`** marks the entity; it counts only when the effective enabled state of a subtree holding a physics component differs from the last composition's, so an entity turned off and on within a tick, or one without physics below it, composes nothing.
- **The cause record** (`PhysicsCompositionStats`, `PhysicsSystem::GetCompositionStats()`): compositions (units and whole) since the session started, the units of the last one, writes ignored, and for the last composition and the last ignored mark the world tick, cause, entity and component (registry name). A composition an asset event alone caused (a hot reload) is counted apart, as M43 counts asset-caused visits (`PhysicsSystem.cpp:1074-1123`), so the counters are equal in a rendering and a headless session.
- **Profiler:** `PhysicsSystem::Rebuild` and `::Compose` (the whole) keep their names (Perf.py and the M50 rows read them); `PhysicsSystem::ComposeUnits` is new; `PhysicsSystem::RecordHierarchy` goes with its function, and Perf.py's decision 3N row (`Scripts/Perf.py:444`, pinned at `Tests/Automation/test_perf.py:854`) reads `PhysicsSystem::ComposeUnits` in its place. `SubScenes::Prepare` (`SubScenes.cpp:471`, a marker zone of the `subScenes` part, `Perf.py:434`, `:439`, `:451`; `test_perf.py:865`) stays a main-thread zone, at the start's submission (3D). `test_perf.py` is amended in place.

**B. Incremental composition (`Scene/PhysicsComposition.{h,cpp}`, frozen, a reviewed change; `PhysicsSystem.cpp`).**
- **The scene's structure change list** (`Scene::OpenStructureChangeList`, `TakeStructureChanges`, beside M43's world change list, `Scene.h:223-229`) names each entity created, destroyed (with its former parent), moved (with its former parent) or enabled or disabled since the last take, overflowing to "everything" as M43's does; a `Relationship` write (`ResetSegments`, `Scene.cpp:729-735`) is "everything". It replaces `RecordHierarchy`.
- **The units** of a composition (the lead's decision, cross-check findings 1 and 5):
  1. each dirty entity's subtree, widened to its topmost ancestor that holds a RigidBody, a CharacterController or a solid collider (whose plan gathers descendants, `PhysicsComposition.h:20-56`); an island's roots under an anchor without physics compose alone;
  2. for a moved entity, also its former owner's subtree (from its former parent, or the kept `State::Composition`), so a reparent that takes a collider out of one compound into another recomposes both;
  3. every owner the shape-change finders name (`FindWrittenShapeChanges`, `PhysicsSystem.cpp:1074-1123`, and on a hierarchy change the bodies whose captured inputs differ, `:1035-1062`), a refused reshape included (it removes the body, `:1394`, `:1404`, `:1412`, `:1419`);
  4. within its unit, a body whose settings changed is re-created (`RemoveBody` then `CreateBody`, `:1575-1586`) and a character whose description changed is re-created (`:1560-1565`), as the whole pass does.
- **The splice.** `ComposePhysicsBodies` gains a units form that composes the units with their ancestors' carried state and splices their plans into the kept composition in canonical order (`State::Composition`, which joints already keep, `PhysicsSystemJoints.cpp:377-383`). The splice performs each unit's removals, re-creations, creations and reshapes at its plan's canonical position, after the sorted removals (`PhysicsSystem.cpp:1508-1527`), exactly as the whole pass's loop would, so the operations, and so Jolt's handles (an id a refused reshape frees and a later creation in the same pass reuses included), are those a whole composition gives.
- **Whole composition** at the session's setup, after "everything", whenever the bodies would reach `MaxBodies` (whose refusals depend on canonical order across the scene), and **while the state keeps any refused body plan or refused Foliage cell** (the lead's decision): a creatable plan without a body, which the whole pass re-attempts at every pass (`:1568-1572`), or a Foliage cell that did not fit (`SynchronizeFoliage(true, ...)`, `:1601`; `PhysicsSystemFoliage.cpp:213-214`) makes every composition whole, as every pass is today, until none is kept. Refusals are rare and logged, and the whole pass is correct by construction.
- **Joints, vehicles, foliage** synchronize over the spliced composition; `SynchronizeFoliage` runs with `all` only after a whole one.
- **A Debug full-composition check** (`#if defined(ENGINE_DEBUG)`, as M43's `VerifyWorldMatrices`, `TransformSystem.cpp:209-235`): after each incremental composition, the spliced plan list must equal a whole `ComposePhysicsBodies`' (pure, `PhysicsComposition.h:155-156`), and the kept bodies the plans. A body or character this composition refused itself (at its creation, re-creation or reshape) is named by the refused set and not counted as a mismatch, and it makes the next composition whole; every refusal before it already made this one whole, so no other creatable plan lacks its body. The check loads no asset, inserts nothing into the shape cache and raises no diagnostic (`DescribePhysicsBodyShape`'s `GetOrPlaceholder` and the cache stay Release's alone, `PhysicsComposition.h:191-210`).
- **The differential case** ("PhysicsSystem: a change composes only the subtrees it can alter, and its bodies, handles and settings equal a whole composition's") covers each unit above: a settings change (re-creation), a re-created character, the shape-change finders' owners with a refused reshape, a reparent between two compounds; and a body refused in an incremental composition, with the check active, named by the refused set and turning the next composition whole.
- **An island's unload** removes its bodies at the destroy flush and composes nothing else.

**C. The name and tag index (`Scripting/Private/ScriptEngineState.{h,cpp}`).**
- Enabling and disabling never touch it (it lists disabled entities, `Docs/Backlog.md:490`).
- A creation, a destruction, a `Name` or `Tags` construct or write updates the entity's own entries, each bucket kept in canonical order by `Scene::GetCanonicalKey` (`Scene.h:184`).
- A reparent, a sibling move or "everything" rebuilds it whole, counted in `lookupRebuilds`; per-entity updates are counted in `lookupUpdates`. An activation's placement thus updates the island's entries only.

**D. Preparation on jobs and the activation tick: what waits for what** (`Scene/SubScenes.{h,cpp}`, `Session/PlaySession.cpp`).
- **`PlaySessionSpecification::Jobs`** (`JobSystem*`, after `Photos`, `PlaySession.h:408`; null: the preparation completes inline at its start, M50's behaviour). Editor play and the Runtime pass their context's (`App/EngineContext.h:143`).
- **Tick W, the request** (unchanged, `SubScenes.cpp:425-467`): `Preparing`, `ActivationTick` A = W + `ActivationDelayTicks`.
- **The start, the first `SubScenes` phase that sees it** (W, or W+1 for a frame-phase request): a null `Scene`, an unknown handle or a non-Scene type fails now, as today. Otherwise it submits the preparation under the main-thread zone `SubScenes::Prepare` and changes nothing else:
  1. the document: an open tab's (`SubSceneDocuments`) or the scene asset's `LoadAsync`, then `ReadSubSceneDocument` on a job;
  2. each asset the read document references (every `AssetRef` value at any depth), `LoadAsync`;
  3. the island's terrain and mesh collider shapes, each a job after its asset (E).
- **A `Scene` changed while `Preparing`** releases the pending preparation and starts another, as today's re-preparation does (`SubScenes.cpp:562-564`).
- **The start islands** (placed with the world, `PlaceStartIslands`, `PlaySession.cpp:2167`) prepare at the session's creation, as today: on jobs with an immediate wait, or inline.
- **Between the start and A:** the host's frames drain the main-thread queue (`FrameLoop.cpp:151`), publishing the loads. The session reads readiness only for `subSceneStreaming` and the prefetch (F), never for a simulation decision.
- **Tick A, step 4 of the phase, anchors in canonical order:**
  1. The session waits until the anchor's own preparation is complete (zone `SubScenes::Wait`): until the anchor's own handles and jobs are done, it drains the whole shared `MainThreadQueue`, as `WaitIdle` does (`Asset/RuntimeAssetManager.cpp:321-336`, the drain at `:327`; the context's one queue, `App/EngineContext.h:142`, `:205`, which runs every task posted before the call, `Core/Jobs/MainThreadQueue.h:33-38`), since `LoadAsync` publishes there and the queue has no selective drain; it is the only drain there is, and photo mode already uses it. **The rule:** nothing the drain runs changes the session's simulation state. **The check:** W65.2's record lists each kind of task the queue can hold at that point (the asset publications, hot-reload swaps and file-watcher results); any that would touch the session is deferred to after the tick, and "SubScenes: the activation tick's wait drains the main-thread queue, and a task that would touch the session runs after the tick" proves it. The wait has no deadline: every job ends with a value, an error or the system's cancellation.
  2. A job's error sets `Failed` now, logged; so does a job the system cancelled, which posts nothing (`RuntimeAssetManager.cpp:328-334`).
  3. Otherwise the prepared shapes join the session's caches and the island is placed by M50's `PlaceSubScene`, unchanged. Its bodies follow at the start flush (B), then `OnSubSceneLoaded`, as today.
- **The world pause** holds starts and activations, as M50's phase; a running preparation runs on. Simulate is as Play.
- **Cancellation:** an unload while `Preparing` (`Unloaded` at the phase, as today), a `Scene.Load` or `Scene.Reload` and the session's end keep the pending jobs' handles; their results are taken and released on the main thread, and the system waits for them when it is destroyed.
- **Determinism.** The simulation reads, from a preparation, the document, the assets' data and versions, and shapes that are pure functions of them; it reads them only at A, and the wait makes completion a precondition there. A fast disk, a slow one, `JobSystem(0)` and four workers give the same state at every tick. A job-found failure applies at A whatever the disk.

**E. Prepared shapes (`Scene/PhysicsComposition.{h,cpp}`, `Physics/PhysicsShape.h`).**
- `PhysicsMeshShapeCache` becomes the session's shape cache, with terrain entries keyed by the heightfield's handle and version, the Terrain's `Size`, `HeightScale` and surfaces, the holes and the collider's world scale bits. `DescribePhysicsBodyShape` takes a terrain collider's shape from it as a `SharedShapeGeometry`, as it takes a mesh's (`PhysicsComposition.h:191-210`).
- `PreparePhysicsShapes` (pure, on a job) builds the island document's terrain and mesh collider shapes at the scales the document and the anchor's world matrix at the start give. The main thread inserts them at A; a key that differs then (the anchor moved, a hot reload) misses and is built on the main thread, so a prepared shape never changes what a body is.
- `PhysicsShape.h:156-157` is amended: "created on any thread once the PhysicsEngine is initialized; released on the main thread". W65.2's first checkpoint proves it with four workers.
- The island's bodies are created in one `PhysicsWorld::CreateBodies` batch in canonical order (`PhysicsWorld.h:225-237`).

**F. GPU uploads over frames (`Renderer/GpuResourceCache.{h,cpp}`; the hosts).**
- `GpuResourceCache::QueuePrefetch(handles)` and `UploadPrefetched(assets, budgetBytes)`. Each host calls the second once a frame before its renders, inside `RetryAfterTrim`: `EditorApp`'s render and `RuntimeApp`'s, for the cache that serves the game view.
- It uploads queued meshes, textures and materials whose assets are `Loaded`, in queue order, until `MaxStreamingUploadBytesPerFrame` (8 MiB, a constant in `GpuResourceCache.h`), at least one a frame. It skips resident mirrors and drops an item whose asset was released. `ReleaseGpuObjects` and `Clear` empty the queue.
- The session hands the host each preparation's loaded handles as they publish (`PlaySession::TakeStreamingPrefetch`), in canonical anchor order, then document order. A mirror a draw needs first uploads at once, as today, counted in `lateUploads`. Presentation only.

**G. Eviction (`Asset/AssetManager.{h,cpp}`, `RuntimeAssetManager`, `AssetPipeline/EditorAssetManager`; `Scene/SubScenes.cpp`).**
- **`AssetManager::Release(AssetHandle)`** (virtual, `Unsupported` by default; both managers implement it): `Loaded` becomes `Unloaded`, the version kept, so a later load is not a hot reload and leaves `GetVersion` where it was (`AssetManager.h:166-169` amended); `GetVersionRevision` moves. It refuses a procedural built-in, a placeholder, a dependency and a running load.
- **The ledger.** Each preparation records the assets it found `Unloaded` at its start and loaded: its own. At an island's unload, each of its own assets that neither another `Loaded` or `Preparing` island's references nor the world's start document's (read once at the session's start) list is queued for release, in handle order.
- **Between frames.** Every host applies the queue at its next safe point, rendering or not (a headless Runtime and a `--renderer none` editor included, so the soak's Runtime half and the `IslandStreaming` suite release in every mode), after the frame's renders executed and before `CollectStale` (`RuntimeApp.cpp:1306-1317`; `EditorApp.cpp:1413-1422`). Then, only where a cache exists, `GpuResourceCache::CollectReleased()` drops those assets' mirrors (`TrimUnused`'s rule, `GpuResourceCache.h:430-442`, without the static records); then the shape cache prunes.
- An asset a script loaded with `Assets.Load`, or anything else the ledger did not load, is never released. A released asset that a draw or a script's handle needs loads again on the main thread at its old version, so no body reshapes and no hash moves. In editor play an open tab that shows a released asset loads it again from the cache.

**H. Script API, automation and stats.**
- **`Application.GetStats`** gains, after `Voices` (`Scripting/ScriptPerformanceStats.h:94`), frame-paced as the struct is (`:11-14`):
  - `PhysicsCompositions` (the scene-caused compositions since the session started; deterministic);
  - `SubScenesPreparing` (deterministic);
  - `SubSceneStalls` (the activations that waited);
  - `SubSceneStallMilliseconds` (the longest wait);
  - `ReleasedAssets` (the assets the session has released since its start, counted where the host applies its release queue; outside the hash), which the `IslandStreaming` suite waits on.
- Each new `GetStats` member is described (gate 7) and the scripting reference (`Resources/Scripting/Engine.d.luau`) is regenerated; `stats.get`'s `releasedAssets` stays for `test_sub_scenes.py`.
- **`stats.get`** appends after `particleCollisions` (`Automation/Methods/StatsMethods.h:197`), and so after M64's view-summary field on the merged tree, two registry structs defined after `StatsPhotos` (`:142-150`), both zeros without a session:
  - `structure`: `{physicsCompositions, physicsWholeCompositions, physicsUnitsComposed, physicsWritesIgnored, assetCompositions, lastCompositionTick, lastCompositionCause, lastCompositionEntity {id, path}, lastCompositionComponent, lastIgnored {tick, cause, entity, path, component}, lookupRebuilds, lookupUpdates}`;
  - `subSceneStreaming`: `{preparing, stalls, lastStallMilliseconds, maxStallMilliseconds, prefetchQueued, prefetchUploadedBytes, lateUploads, releasedAssets, releasedMirrors}`.
- `SessionStatistics` gains the two (`Session/SessionStatistics.h:35`). Before appending, the builder greps `Tests/` and `Tools/MCP/tests` for the pinned members of each struct it extends (phase 11's landing lesson).

**I. Formats, validation, settings.** None: no `project.upgrade`, no fixture, no settings change.

**J. Perf and the budget** (`Scripts/Perf.py`, `Scripts/Lib/perf.py`, warning-only; the `subScenes` part).
- **`subScenes/ActivateTerrain/tickMs`, budget 8.0 ms:** Perf.py's activation-tick definition (ADR 0069's W50.3 record) over a generated `Assets/Perf/SubScenesTerrainIsland.scene` beside the 6,000-entity world, loaded and unloaded in a loop at `ActivationDelayTicks` 30. The island holds a 400 m `Terrain` at 1,025 samples with its collider, built by M64's 400 m island helper (`terrain/Shadows400m/gpuMs`'s, ADR 0086 decision 3J; M65 lands after M64), a `Foliage` of two collider layers (2,000 instances), 30 static non-convex mesh colliders, 150 entities and 10 scripts: the Hollows' shape at its worst.
- **`subScenes/PrepareTerrain/ms`,** no budget: the wall time from a start to its completion on workers, which sets the delay a game needs.
- `subScenes/Activate1500/tickMs` (16.0) and `Unload1500` are measured again, and the W65.4 record writes each M43 row's new share; the decision 3N row reads `PhysicsSystem::ComposeUnits` (3A).
- **The tail pins.** M65's budget goes at `BUDGETS`' end, after M64's three; M65 amends in place M64's tail pin it breaks and writes its own relative to the entry before it (`budgets.index(...) + 1`, as `test_perf.py:552` does), and runs `test_perf.py` at its merge.
- **The budget's reasons:** S06's Dist bound is 33 ms a frame; the slice's plain step is 4.6 ms (`S06:158-159`). 8 ms is about half a 60 Hz frame, so an activation tick and the render stay within 16.7 ms on the reference machine, against today's 74 ms. The stall budget is the game's `ActivationDelayTicks`: zero stalls when it covers the preparation, which the skill tells a game to set from `PrepareTerrain` with a margin of two.

**K. FeatureTest and Python** (IdSeeds 6201 and 6202 in M65's block 6200-6299, all free: the highest today is 6002, `Projects/FeatureTest/Scaffold/Scaffolds.json:862`; listed after M64's 6101 and 6102, before `Suites.jsonl`).
- **`IslandStreaming.jsonl` (6201)** makes three scenes:
  - `IslandStreaming.scene`, the world: a camera, a mover, two `Manual` anchors, a cycler that loads, awaits `OnSubSceneLoaded` and unloads in a loop (the soak's subject), and a toggler that turns a HUD entity off and on in each `OnFixedUpdate` and writes a CharacterController's and a MeshRenderer's fields to their own values. The cycler's period divides the soak's sample interval of 250 ticks (`SOAK_SAMPLE_INTERVAL`, `Scripts/Lib/hardening.py:143`): 125 ticks, the island loaded for part of it with `ActivationDelayTicks` inside, so every sample sees the same phase and the soak's windows (`:150-151`) compare like phases; the W65.4 record names the period;
  - `IslandStreaming/TerrainIsland.scene`: a terrain with its collider, a `Foliage` with collider layers, mesh colliders, a scripted entity, its own texture and material;
  - `IslandStreaming/Rocks.scene`.
- **The `IslandStreaming` suite** (Editor, Release and Dist):
  - `State` through `Preparing` and `Loaded` at the expected ticks, `SubScenesPreparing` across the window;
  - a raycast onto the terrain in `OnSubSceneLoaded`;
  - `GetStats().PhysicsCompositions` unchanged over 60 ticks of the toggler, +1 at each activation and none at an unload;
  - `ProcessHeapBytes` lower after the unload where available, read after a frame-paced wait for `GetStats().ReleasedAssets` to rise (never by time).
- **`IslandStreamingReplay.jsonl` (6202)** records `IslandStreaming.replay` from `Record.IslandStreaming`: planned input drives the mover, a script loads both islands, the toggler runs. One hash in Debug, Release and Dist; it fails without its input.
- **Gates:** 2 and 4 (`Application.GetStats`' five members read in the suite); 7 (their descriptions); nothing new for gates 1, 1b, 3 and 6.
- **`Tests/Automation/test_sub_scenes.py`** gains a lockstep crossing:
  - `structure`'s counters steady under the toggler, `physicsWritesIgnored` rising with `lastIgnored` naming the toggler's entity;
  - `subSceneStreaming` with no stall at a delay of 30;
  - an unsaved island tab still prepared from its document;
  - `asset.info`'s `state` `Unloaded` and its `version` kept for a released asset (`asset.info`'s result, `Docs/Reference/Methods.json`: `state` one of `Unloaded`, `Loading`, `Loaded`, `Failed`, and `version`).
- **The merge review** reads the cycler's soak samples in one filtered soak of phase 12's six new scenes (`Hardening.py --steps soak --soak-only`, a development aid, warning-only; the ledger's step 5).

**L. Documents.**
- **Architecture:** §4.11 (preparation jobs, `PhysicsShape` on jobs); §5.5 (the preparation, eviction); §5.7 (the phase's start and wait); §7.2 (`Release`); §8.14 (the prefetch, released assets' mirrors, after M64's volume); §9.2 (marks, units, the shape cache); §11.5 (`GetStats`); §13.5 and §13.7's `stats.get` paragraph (after M64's field); §15.5 (the scenes, after M64's); §18's M65 row.
- **The Roadmap's M65 section; `Docs/Backlog.md`:** §1's M65 row's landed note; §2's `:196` closed; `:198` rewritten on W65.2's measurement (decision 4.5); `:197`, `:200` and `:201` already "later, on a game's brief" from phase 12's documents commit, with their sizes; §6's `:339`, `:341`, `:447`, `:448` (the search box, an accepted limit with no joins; re-worded at the documents commit), `:489-491` and `:496` (the four M43 rows, decided again: decision 4.11); §3 `:248`'s phase 12 sentence, after M64's.
- **Skills:** luau-gameplay `sub-scenes.md` ("A load costs two ticks" rewritten; the delay from `PrepareTerrain`; toggles and unchanged writes free; the four counters); game-building `prefabs-and-levels.md` (an island's delay); game-debugging `SKILL.md`, one line of at most 250 bytes (`stats.get`'s `structure` names what composes physics), its "fits inline" case run at the merge.

### 4. The research's questions and the Backlog rows, decided

1. **The depth** (question 7, the owner's answer 7): streaming is built. The slice measured a 74 ms placement tick, 58.7 ms of it `PhysicsSystem::Rebuild`: the whole recomposition with the island's new bodies, its terrain's height field built among them (`PhysicsShape.cpp:329-410`; the split between the two UNVERIFIED until W65.2 measures it), and 15 to 17 MB freed per unload with assets kept.
2. **A slow disk** (question 8; ADR 0060 decision 9's "loading completion"): a fixed delay and a wait at the activation tick (3D). No replay change.
3. **Preparation on jobs** (research C, `scale.md:773-777`): taken, the terrain height fields among the shapes. Jolt's `AddBodiesPrepare` (the research's later option, UNVERIFIED for determinism there) runs on the main thread through `CreateBodies`, which M49 added, rather than on a worker: the batch's handles are then those of one-at-a-time creation (`PhysicsWorld.h:225-237`).
4. **Departure: the upload budget is an engine constant** (8 MiB), not `Rendering.StreamingUploadBudgetMB` 32 (`scale.md:779-781`). A settings field would change the canonical project file, which the tracked projects take through a `project.upgrade` (M52's precedent, ADR 0060 decision 6), against that decision's "new components only" for M65. 8 MiB copies within about 1 to 2 ms, and a 30-tick window still moves about 240 MiB.
5. **Spreading creation: out unless W65.2's measurement says otherwise** (§2 `:198`, `scale.md:789-790`; the lead's decision). The placement is 1.7 ms for the Hollows and 8.0 ms for 1,500 entities; the tick's cost was the recomposition and the shapes, which 3B and 3E remove. W65.2's record measures the activation tick's split (placement, composition units, shapes, scripts) once 3B and 3E are on the branch; the out stands unless the placement dominates over the 8 ms budget, which the lead then decides before W65.3.
6. **Departure: eviction by a ledger,** not `ReleaseUnreferenced` by reference counts (`scale.md:792-797`). Components hold handles (`MeshRendererComponent.h:15-16`), so a count cannot say an asset is unused.
7. **Departure: per-island navigation is out** (ADR 0060 decision 4's "per-scene navigation tiles", amended in phase 12's documents commit; research D, `scale.md:800-802`; the lead's decision).
   - The world's bake already gathers every island (ADR 0070 decision 3C), and Skerries' world mesh serves its seven islands; S06's checks need no navigation.
   - A join at the activation tick rebuilds the per-agent bookkeeping and the node pool (`NavigationWorld.cpp:570-627`), the tick this milestone must make cheap; an incremental `NavigationWorld`, which M62's crowd also reads, is ~2 sessions.
   - What the gathering costs is authoring: an island edit stales the world's mesh until it rebakes.
   - `Docs/Backlog.md` §2's row (`:197`) stays, "later, on a game's brief": ~2 sessions with one validation code, and no hash moved for content without island meshes.
8. **The search box** (§6 `:448`): kept, an accepted limit (decision 1).
9. **`Distance` to a box and the hold count** (§2 `:200`): out (decision 1).
10. **References across islands** (§2 `:201`): out (decision 1).
11. **The four M43 rows** (`Docs/Backlog.md:489-491`, `:496`; ADR 0069 decision 3N), decided again:
    - the canonical copy stays (0.006 ms);
    - the name index becomes incremental (3C);
    - the physics record and composition become incremental (3B);
    - the static order check stays (0.14 ms).
12. **Stalls in stats** (`scale.md:784`): `SubSceneStalls` and the milliseconds, frame-paced and outside the hash.
13. **Perf:** `subScenes/Prepare1500/ms` (`scale.md:864`) becomes `PrepareTerrain`, with an activation metric on a terrain island, the slice's case.
14. **S06's finding:** found (Context) and fixed by 3A and 3C, with cases that fail on `abfef485`.

### 5. Approvals

None. Nothing is downloaded or vendored: `CreateBodies` and Jolt's batch are in the vendored `JoltPhysics/` (`BodyInterface.h:122-128`).

### 6. Determinism, platforms and goldens

- **No committed hash moves** (ADR 0060 decision 6's M65 entry: no component, field, format or block).
  - An ignored write changes nothing a body has (`PhysicsSystem.cpp:1397-1398`).
  - Incremental and whole compositions make the same removals, re-creations, creations and reshapes in the same order (3B's units; a whole composition while a refusal is kept); the Debug check holds every incremental composition to the whole plan list.
  - Placement is M50's, at M50's tick. A job-found failure moves to the activation tick, and no tracked replay fails a load (FeatureTest's `Failed` case is a null `Scene`, still at once).
  - M65, the last lander, regenerates FeatureTest with every replay re-recorded at 0.13.0 at its kept hash, each final and checkpoint hash compared with main's and each branch's; `Scaffold.py --check`, the determinism and games suites confirm it.
- **The games.** Skerries' seven replays should keep their hashes. Today's every-tick whole pass on Landfall also retried each refused body plan and refused Foliage cell every tick (`PhysicsSystem.cpp:1568-1572`, `:1601`); from 0.13.0 a refusal is retried at the next composition (whole while it is kept), so a replay whose refused body or cell was created by such a retry may move. Joints re-form only when their fields change (a formation holds no pose, `Scene/Private/PhysicsSystemState.h:220-234`), so the end of the every-tick recompose re-forms none. The session re-verifies its replays at 0.13.0 and re-records any that moves.
- **Determinism cases:** the held-job case (a test hook keeps a job until the wait begins, then releases it from the hook, never by time) against an inline run; a crossing under three frame groupings and job counts 0 and 4 to one hash; `IslandStreaming.replay` in the determinism suite's four runs.
- **`project.upgrade`:** none. **Platforms:** Windows only is verified (ADR 0028 decision 10); no platform capability (jobs are the portable `JobSystem`).
- **Goldens:** none added; the 75 at the base (77 with M64's two at the landing; `Tests/Golden/nvidia-62x/`) byte-identical, none holding an anchor; the six editor-UI images unchanged (no panel row).
- **Fuzz:** no new target or changed reader: 55 stay (`Tests/Data/Fuzz/Targets.json`; `CI.py`'s hardening bound follows the targets, ADR 0085's p12s-gate record). "SceneSerializer: 10,000 seeded mutations of a scene file never crash" already places each loading document under an anchor (`SceneSerializerTests.cpp:376`, `:435-447`).
- **The hardened gate's subjects:**
  - three FeatureTest scenes join the soak (155 subjects after phase 12 with M64's three, against 149 today; ADR 0085's deadline at 90 s each): the world's cycler loads and unloads each loop, at a period that divides the soak's sample interval, so the growth rule watches eviction, mirrors and shape caches;
  - the ASan unit and feature runs see jobs building shapes, reading documents and loading, and assets released and reloaded (about 40 cases);
  - the debug heap sees the prefetch and mirror release in the gpu cases.

### 7. Process

- **One builder** in its own worktree, the four waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Reviewed changes:** `PhysicsComposition.h` (the units form, the shape cache), `PhysicsShape.h`'s thread rule, `PlaySession.h`'s specification (M7's frozen header), `AssetManager.h`'s `Release` and version rule, `Scene.h`'s change list.
- **Existing cases amended, none weakened:** a case that counts `EntitiesVisited`, `RecordHierarchy` or index rebuilds after an enable is amended in place to the new counts, named in the wave's record.
- **GPU discipline:** W65.1 and W65.2 are CPU only; W65.3 and W65.4 run filtered gpu, golden and automation runs through `Test.py` under the machine locks.
- **Checkpoint commits** run their targeted checks; the feature suite is red from W65.1 to W65.4's scaffold for the new coverage entries.
- **The landing:** phase 12's one batch, M65 last in the train order the ledger fixes (M64, M65), with one merge review. At its merge it appends after M64's: its two `stats.get` structs after M64's view field, its budget after M64's three with M64's tail pin amended, 6201 and 6202 after 6102, its document text after M64's (§8.14, §13.5, §13.7, §15.5, §18, Backlog §1 and §3); it keeps M64's word in `SubScenes.h:36`, and greps `Tests/` and `Tools/MCP/tests` for the pinned members of every struct and result it extends. It runs the physics, scene, sub-scene, session, asset-manager, script-engine and stats unit cases in Debug and Release (the Debug full-composition check active), the scene fuzz case at Debug scale, its three gpu cases at both caps, `test_sub_scenes.py` and `test_perf.py`, the games suite's Debug and Release editor halves, and the determinism suite. Then, as the program's last lander, on the merged tree:
  - `EngineVersionString` 0.13.0 and its BuildId test, and FeatureTest regenerated with `Scaffold.py` (every replay re-recorded at 0.13.0 at its kept hash; every final and checkpoint hash compared with main's and each branch's, any move explained), then `--check`;
  - no demo upgrade: RollingBall, Tetris, Breakout and NativeTest hold no `Fog`, `SubScene` or settings change; the games suite's upgrade dry run confirms it;
  - the six editor-UI goldens rendered on the merged tree (neither milestone adds a Stats panel row, so none should move); a changed image is regenerated and reviewed with the golden-images skill, never merged as a file;
  - the pipeline totals' comments checked at M64's 109; the game-debugging `SKILL.md` "fits inline" case; then the references;
  - Backlog §1's two landed notes, dated.
- **The gate:** M65's `CI.py --milestone` on the merged tree, the program's one hardened gate (ADR 0060 decision 7): perf, soak, ASan unit and feature, debug heap and the 1,000,000-iteration fuzz. It runs from the landing worktree, never from `D:/Engine`, whose untracked game projects would join the soak (`Scripts/Lib/hardening.py:668-675`); the owner is told its projected length first (ADR 0085 decision 1 item 4d; about 13.5 h, up to about 14.5 h). Before it, the merge review, its findings fixed, measures the Debug gpu bound (the merged tree's per-case pipeline creation and one cap's filtered Debug gpu time: above 4,500 s projected a cap, the lead decides before the gate whether to raise the bound, an amendment of ADR 0039 decision 5; never a skipped case), times one full `Perf.py --config Release` capture against the perf step's bound as `p12s-gate` set it (ADR 0085), and reads the soak samples of the six new scenes in one filtered soak.

### 8. Reservation needs

Today's values are read at `abfef485`; "M65" counts its own, on its branch. ADR 0060's "Phase 12 reservation ledger" is the rule: it places M65 last, after M64, and gives the merged totals, in bold **after phase 12**; as the last lander, M65's merge brings each count to its total.

| Allocation | Today (`abfef485`) | M65 |
|---|---|---|
| ADR | 0085 (`Docs/Decisions/0085-phase-12-setup.md`), the last | 0087 |
| Components, categories, registry enums, `UniquePerScene` | 93 in 22 (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:61`, `:1001-1003`); 52; 7 | none (**94** in 22, **53**, **8** after phase 12: M64's `VolumetricFog`) |
| Validation codes; fixture directories | 101, the last `PARTICLE_SUBEMITTER_INVALID` (`Editor/Source/EditorCore/Project/ProjectValidator.cpp:320`); 110 | none (**102**, **111** after phase 12: M64's) |
| Settings sections | 13 (`Engine/Source/Engine/Project/ProjectSettings.h:298-315`) | none: **13** |
| Namespaces; proxies; callbacks | 23 (`Resources/Scripting/Engine.d.luau`); `RegisterDecals` last (`Scripting/RegisterBindings.cpp:75`); 30 (`Asset/ScriptData.cpp:65-77`) | none (+1 proxy after phase 12, M64's) |
| `IScriptHost`; `IPlaySessionHost` | `ListPhotos` last (`Scripting/ScriptHost.h:332`); `CapturePhoto` last (`Session/PlaySession.h:280`) | none |
| `PlaySessionSpecification` | `Photos` last (`PlaySession.h:408`) | +1: `Jobs` after `Photos` |
| `PerformanceStats` | 42, `Voices` last (`Scripting/ScriptPerformanceStats.h:94`) | +5 after `Voices`: **47** |
| `PlaySessionPhase`; state-hash blocks | 32 (`PlaySession.h:84-173`); as phase 11 left them | none: **32** |
| Methods; MCP tools | 129 (`Docs/Architecture.md:2060`); 87 (`Tools/MCP/catalog.json`) | none: **129; 87** |
| `stats.get` top level; view summary; `RenderStats`; Stats panel | 25, `particleCollisions` last (`StatsMethods.h:152-198`); 61 | +2 top level after `particleCollisions`: `structure`, `subSceneStreaming`: **27**; nothing else (view summary **62** after phase 12, M64's `volumetricFroxels`) |
| `SessionStatistics`; `GpuResourceCacheStats` | 11, `ParticleCollisions` last (`SessionStatistics.h:35`); `PresentationTextureCount` last (`GpuResourceCache.h:266`) | +2 structs; +3 (`PrefetchQueued`, `PrefetchUploadedBytes`, `LateUploads`) |
| `AssetManager` | `Load`, `LoadAsync`, no release (`AssetManager.h:89-94`) | `Release` (virtual) |
| Passes, rows, pipelines, programs | 44, 57, 108, 40 (`Renderer/SceneRenderer.h:226-228`; `RenderPassDeclarationTests.cpp:139`; `Resources/Shaders/Shaders.json`) | none (**45, 58, 109, 41** after phase 12: M64's, whose comments M65 checks on the merged tree) |
| `ViewConstants`, `DrawConstants`, draw flags, `InstanceRecord`, forward layout | 512, 16, 1 to 64, 208; b0 to b10 (ADR 0060's merged totals after phase 11) | none (t29 after phase 12, M64's) |
| Goldens | 75 (`Tests/Golden/nvidia-62x/`) | none (**77** after phase 12, M64's two) |
| Perf | 28 budgets (`Scripts/Lib/perf.py:99-108`); 38 metrics (ADR 0060's merged totals; not one constant in code); 15 parts (`Scripts/Perf.py:319-320`) | +2 in `subScenes`: `subScenes/ActivateTerrain/tickMs` (8.0), `subScenes/PrepareTerrain/ms`: 29 budgets, 40 metrics, 15 parts on its branch; **32, 43, 16** after phase 12 (its budget after M64's three) |
| Fuzz targets | 55 (`Tests/Data/Fuzz/Targets.json`; the hardening bound follows them, ADR 0085) | none: **55** |
| FeatureTest | 152 scaffolds, the highest IdSeed 6002 (`Scaffolds.json:862`); `Suites.jsonl` 1515 (`:915-916`); 148 suites; 42 replays; 145 scenes | +2 scaffolds in 6200-6299 (`IslandStreaming.jsonl` 6201, `IslandStreamingReplay.jsonl` 6202), after M64's and before `Suites.jsonl`; +2 suites (`IslandStreaming`, `Record.IslandStreaming`); +1 replay; +3 scenes; +1 Perf.py scene generated, never tracked: 154, 6202, 150, 43, 148 on its branch; **156, 6202, 151, 43, 151** after phase 12 |
| Soak subjects | 149: FeatureTest 145, RollingBall 3, Tetris 1 (`Scripts/Lib/hardening.py:668-683`) | +3: 152 on its branch; **155** after phase 12 |
| Formats, `AssetType` | as phase 11 left them | none |
| `EngineVersionString` | 0.12.0 (`BuildId.h:45`) | **0.13.0**, set by M65 as the last lander at its merge into `landing/phase12` |
| Modules, premake, vendored | — | none: new code in existing modules |

**Contended files and M65's regions** (line numbers at `abfef485`; the ledger is the rule; M65 lands last, so its regions follow M64's):
- **`Session/PlaySession.{h,cpp}`** (decision 8's fifth hottest file; M65's alone in phase 12): `Jobs` after `Photos` (`.h:408`); `CreateSubScenes` (`.cpp:832-836`), `RunSubScenes` (`:850-868`), the start islands (`:2163-2167`), the transition and the session's end (waits); `TakeStreamingPrefetch` and the release queue after `GetPhotos`; `ReadSessionStatistics`' inputs.
- **M65's alone:** `Scene/SubScenes.{h,cpp}` (keeping M64's word in `SubScenes.h:36`'s parenthesis); `Scene/PhysicsSystem*.cpp`, `PhysicsSystem.h` and `Private/PhysicsSystemState.h` (decision 8's fourth hottest); `Scene/PhysicsComposition.{h,cpp}` (frozen); `Physics/PhysicsShape.h`'s comment; `Scene/Scene.{h,cpp}` (the change list); `Scripting/Private/ScriptEngineState.{h,cpp}`; `Asset/AssetManager.{h,cpp}`, `Asset/RuntimeAssetManager.*`, `AssetPipeline/EditorAssetManager.*`; `Renderer/GpuResourceCache.{h,cpp}` (the queue, `CollectReleased`, the stats after `PresentationTextureCount`); `Editor/Source/Editor/EditorApp.cpp` (the render's prefetch, `CollectStaleMirrors` `:1413-1422`); `Runtime/Source/Runtime/RuntimeApp.cpp` (`OnSafePoint` `:1306-1317`, the render); `EditorCore/Play/EditorPlayController.cpp` (the specification's `Jobs`); `ScriptPerformanceStats.h`, `Bindings/Application.cpp`, `Session/SessionStatistics.{h,cpp}`; `Tests/Automation/test_sub_scenes.py`; luau-gameplay `sub-scenes.md`; `Engine/Source/Engine/Core/BuildId.h` (0.13.0).
- **Append, after M64's:**
  - `Automation/Methods/StatsMethods.{h,cpp}` and `StatsMethodsTests.cpp` (the two structs' definitions after `StatsPhotos`, `.h:142-150`, their members after `ParticleCollisions`, `.h:197`, `.cpp:399-400`, after M64's view field);
  - `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `test_perf.py` (the `subScenes` part's metrics and the decision 3N row's zones, `Perf.py:434-451`; the budget after M64's three, M64's tail pin amended);
  - FeatureTest's `Scaffolds.json` and `Suites.jsonl` (6201, 6202 after 6102);
  - game-debugging `SKILL.md`; game-building `prefabs-and-levels.md`;
  - Architecture, the Roadmap, the Backlog (by hand, after M64's text); the references (regenerated).
- **The zones M50 placed** in `ScriptEngineState.cpp`, `PhysicsSystem.cpp` and `RenderStaticCache.cpp` (ADR 0060's phase 9 ledger) keep their names but `PhysicsSystem::RecordHierarchy`, which goes with its function (3A).
- **Not touched:** `BuiltinComponents.h`, `RegisterBindings.cpp`, `RegisterMethods.cpp`, `ProjectValidator.cpp`, `ModuleRules.json`, premake, `Dependencies.lua`, the Navigation module, `NavigationBakeInput`, `RenderSnapshot.h`, `SceneRenderer.cpp`, `RenderStats.{h,cpp}`, the passes and shaders, `Targets.json`.

## Acceptance

The Roadmap's M65 acceptance, each a named test or check:
- "PhysicsSystem: an entity turned off and on again within a tick composes nothing" (fails on `abfef485`: one `PhysicsSystem::Rebuild` zone a tick, counted through `Profiler::CollectZones`, `Core/Profiler.h:109`)
- "PhysicsSystem: a physics component written with its own values, or a field the composition never reads, composes nothing and is counted as ignored" (fails on `abfef485`)
- "PhysicsSystem: a CharacterController's GravityFactor, InheritGroundVelocity and RideGround apply in place without a composition"
- "PhysicsSystem: a change composes only the subtrees it can alter, and its bodies, handles and settings equal a whole composition's" (a settings change, a re-created character, the shape-change finders' owners with a refused reshape, a reparent between two compounds, and a refused body turning the next composition whole)
- "PhysicsSystem: an island's activation composes only its subtrees and creates its bodies in one batch, and its unload composes nothing"
- "PhysicsSystem: a composition that would reach MaxBodies composes the whole scene, as before"
- "PhysicsSystem: the composition stats name the cause, entity and component of the last composition and of the last ignored mark"
- "PhysicsSystem: Debug builds check every incremental composition against a whole one" (a death test with a planted miss)
- "Scene: the structure change list names each created, destroyed, moved, enabled and disabled entity and overflows to everything"
- "ScriptEngine: turning an entity off and on again leaves the name and tag index as it is" (fails on `abfef485`: a `ScriptEngine::RebuildSceneLookup` at the next lookup)
- "ScriptEngine: the name and tag index follows created, destroyed, renamed and retagged entities in canonical order without a rebuild"
- "PlaySession: a world whose scripts turn an entity off and on and write unchanged physics fields every tick composes physics and rebuilds the name index only at its start" (S06's finding, with an unchanged `Name` write among the scripts' writes; fails on `abfef485`)
- "SubScenes: an island prepared on jobs is placed at its activation tick as a synchronous preparation places it"
- "SubScenes: an activation whose preparation is not done waits for it, and the state hash equals a ready one's"
- "SubScenes: the activation tick's wait drains the main-thread queue, and a task that would touch the session runs after the tick"
- "SubScenes: a damaged island file fails at the activation tick, and a null Scene at the request" (and a job the system cancels fails at the activation tick)
- "SubScenes: an unload while preparing, a transition and the session's end release the preparation on the main thread" (and a `Scene` changed while preparing starts another)
- "SubScenes: a paused world holds an activation while its preparation runs on"
- "PhysicsSystem: prepared terrain and mesh shapes equal those the main thread builds, and a changed scale or version builds again"
- "PhysicsShape: a shape created on a job is used by a body on the main thread"
- "PlaySession: a crossing with prepared islands ends at one state hash in every frame grouping and job count"
- "AssetManager: a released asset is Unloaded, and its next load gives the same data at the same version" (the Runtime's and the editor's managers)
- "SubScenes: an unload releases the assets only its island loaded and keeps those the world or another island uses"
- "PhysicsSystem: a body built from a released and reloaded asset keeps its shape and handle"
- "GpuResourceCache: a prefetch uploads at most its byte budget a frame, at least one mirror, and a device loss empties its queue" (gpu)
- "GpuResourceCache: the mirrors of released assets go at the next collection, and live counts return to their baseline after an island unloads" (gpu)
- "GpuResourceCache: an island's prefetched mirrors are resident when its first frame draws them" (gpu)
- "StatsGet: stats.get reports the structure's and the streaming's counters"
- "ApplicationBindings: GetStats reports PhysicsCompositions, SubScenesPreparing, SubSceneStalls, SubSceneStallMilliseconds and ReleasedAssets, and raises in a fixed-step callback"
- M50's "SubScenes: an island loads at its activation tick however the frames group the ticks" and "PlaySession: a crossing that loads and unloads islands ends at one state hash in every frame grouping", kept and passing
- `test_sub_scenes.py` passes; the `IslandStreaming` suite passes in the editor, Release and Dist; `IslandStreaming.replay` verifies at one hash in Debug, Release and Dist and fails without its input; `SubScenes.replay` and every other committed replay keep their hashes.
- Perf.py's `subScenes/ActivateTerrain/tickMs` within 8.0 ms, `subScenes/Activate1500/tickMs` within 16.0 ms, `subScenes/PrepareTerrain/ms` recorded (warning-only); every golden byte-identical (75 at the base, 77 with M64's at the landing).

**S06's "How the game will check it":**
- **A Dist crossing from Landfall to Ridgeback with no frame over 33 ms, `Application.GetStats` logged, memory back after Landfall unloads:** `subScenes/ActivateTerrain/tickMs` (8 ms, the Hollows' shape); `SubSceneStalls` 0 when the delay covers `PrepareTerrain`; the eviction and mirror cases; the `IslandStreaming` suite's heap in Release and Dist. The game's own Dist crossing is the session's check, with the five new `GetStats` members.
- **The crossing's autopilot replay at `strictHash` in Debug, Release and Dist:** "SubScenes: an activation whose preparation is not done waits ...", "PlaySession: a crossing with prepared islands ends at one state hash ...", `IslandStreaming.replay` in the determinism suite; no committed hash moves, so the game's replays verify at 0.13.0 (decision 6).
- **Landfall's lit beacon seen from Ridgeback at night:** M50's proxies, unchanged; no engine work.
- **S06's finding** (the physics composed every tick on Landfall): the cases that fail on `abfef485`, and `stats.get`'s `structure` on the game's tree naming any composition left.

## Risks

- **Thread safety off the main thread.** The document read is pure (`SceneSerializer.h:75-81`), but its script field schemas run on jobs for the first time here (the editor's imports and decodes already run on jobs through `LoadAsync`, `Asset/AssetManager.h:90-92`). W65.2's first checkpoint confirms each source the jobs read; ASan sees memory, not races.
- **The incremental composition** (+0.5 session at risk). Units must carry the ancestors' state and the whole pass's re-creations and reshapes, and joints, vehicles and foliage follow the spliced composition. The Debug check, the whole composition at `MaxBodies` and while a refusal is kept, and the differential case guard it.
- **The games' replays.** A refusal that today's every-tick recomposition retried each tick is retried only at the next composition (decision 6); the session re-verifies at 0.13.0.
- **Eviction.** A raw pointer to released data kept across frames would be a use after free: release runs only at the host's safe point, after the frame's renders. A released asset a world script uses reloads with a hitch; the skill says to keep shared assets in the world.
- **Stalls.** A delay shorter than the preparation stalls the session at the activation tick, by design (the owner's answer 7); the skill and `PrepareTerrain` size it.
- **Editor play** shares the editor's asset manager: an open island tab reloads a released asset at its next draw.
- **The hardened gate.** Three soak subjects (155 scenes with M64's three, 156 subjects with the Runtime; ADR 0085 projected about 155), about 40 ASan unit cases, the gpu cases on the debug heap; the gate's projected length about 13.5 h, up to about 14.5 h (ADR 0085 decision 1 item 4d).

## Before milestone completion

- [ ] W65.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W65.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W65.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W65.4 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: in phase 12's batch, last in the train order after M64, its appends after M64's, the merge review's findings fixed, the Debug gpu bound and the perf capture measured, every golden byte-identical against main's build; the last lander's duties done (`EngineVersionString` 0.13.0, FeatureTest regenerated at 0.13.0 with every replay at its kept hash, the six editor-UI images, the pipeline totals' comments checked, the references); the program's hardened gate `CI.py --milestone` green from the landing worktree; main fast-forwarded and pushed.
- [ ] Architecture, the Roadmap, the skills, the Backlog (§1, §2, §3, §6) and the generated references describe what landed.
- [ ] S06's "How the game will check it" and its every-tick finding met in the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above.
