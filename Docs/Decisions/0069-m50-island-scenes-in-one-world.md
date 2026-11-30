# 0069 — M50 Island scenes in one world

- **Status:** accepted. M50's plan and milestone record, in phase 9 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M50's builder amends this record on `milestone/m50` as each wave lands, in "The W50.1 record" to "The W50.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - **Amends.** Architecture §5.6's "The runtime keeps one scene per session: additive runtime scenes are not built" (`Docs/Architecture.md:677`) and ADR 0031 decision 13's runtime half (`Docs/Decisions/0031-m20-contract.md:176`): a session still holds one scene, into which sub-scenes place their islands. Closes `Docs/Backlog.md` §6's one-scene row (`:263`) but for M65's part.
  - Lead-owned.
- **Date:** 2026-11-26.
- **Decided by:**
  - the product owner: reopening the one-scene limit for S06 (2026-11-23), the split into M50 and M65 with M65 in phase 12, a fixed activation delay that the game chooses rather than a replay that records the ready tick (ADR 0060 decision 2 and the owner's answer 7), and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's questions (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `998121a2`, engine 0.9.0, with phase 9's setup (`Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md`) to land before the fork. Every value this record calls today's was read at `998121a2`. Line numbers are at `998121a2`; the setup and phase 9's documents commit move some (the setup's item 2 edits `Scene/PrefabInstantiator.cpp`, whose remapper M50 moves), and the builder re-reads its regions on the fork base.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 2, 10, 11 and 17;
  - ADR 0060 decisions 2, 4, 6, 7, 8 and 9, the owner's answers 7 and 8;
  - ADR 0061 (M43's segments, change tracking and the four Backlog rows it left to M50); ADR 0031 decisions 13 to 16 (open scenes, the scene target); ADR 0038 decisions 14 and 15 (transitions); ADR 0045 decisions 11 and 15 (the session's navigation);
  - Architecture §5.3, §5.5 to §5.7, §7.6, §10.2, §11.3, §12.1, §13.5, §13.7 and §15.5.
- **Brief:** Skerries' S06 (`Projects/Skerries/Design/EngineTasks/S06-SeamlessWorld.md`), items 1, 3 and 5. Items 2 (asynchronous loading) and 4 (per-scene physics and navigation tiles) are M65's (phase 12).
- **Research:** `bin/Reviews/P8/research/scale.md`, its S06 section (`:633-913`) and "Across the group", re-verified at `998121a2`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** One archipelago sailed without a loading screen: a persistent world scene (sea, sky, far islands) with island scenes loaded and unloaded beside it, by script and in editor play (item 1); loads that start and complete at ticks the simulation decides, stable identities, the hash covering what is loaded (item 3); editing one island with its neighbours visible, and automation that addresses each scene (item 5). Its checks: a Dist crossing with no frame over 33 ms and memory back after Landfall unloads; the crossing's autopilot replay verifying with `strictHash` in Debug, Release and Dist; Landfall's lit beacon visible from Ridgeback at night.
- **What the engine has today** (each fact checked at `998121a2`):
  - **One scene a session.** `Scene.Load` prepares the candidate at the request (`Session/PlaySession.cpp:902-927`, `FromJson` at `:911`) and swaps it at a frame's end in `ConsumeRequests` (`:1099-1239`), tearing down the VM, physics and the `AudioSystem` (`:1167-1182`, `:1204-1215`). The start document loads at `:1873`, then the entity cap (`:1876-1878`) and the systems (`:1888-1920`). A scene's asset gives its document as `SceneData::Document` (`:947-950`).
  - **Prefab placement already has S06's identity rules.** `PrefabInstantiator::DeriveInstanceID` is `Hash64(root, prefabEntityID)` (`Scene/PrefabInstantiator.cpp:2373-2376`); `EntityRefRemapper` (`:58-224`) rewrites every `EntityRef`, nested structure and script `Entity` field inside the instance and keeps references out of it (`:135-146`); `Scene.Instantiate` creates a subtree at once in any writable callback (`Scripting/Bindings/Scene.cpp:97-138`, host `PlaySession.cpp:852-878`), its `OnCreate`s through `ScriptEngine::NotifyCreated` (`Scripting/ScriptEngine.cpp:485-499`) and its `OnStart`s at the next start flush (`:501-555`). Scenes store prefab instances expanded and the Runtime never resolves prefabs (`Docs/Architecture.md:663`). `SceneSerializer::EntityFromJson` creates one entity from its canonical JSON under its parent (`Scene/SceneSerializer.h:91-96`).
  - **The fixed step** (`Session/PlaySession.h:76-141`; `PlaySession.cpp:2005-2085`): InterpolationSnapshot, ApplyInput, TextLatch, UiInput (`:2021-2022`), then in Play StartFlush (`:2025-2026`), UiEvents, FixedUpdate and Tasks; the world's phases are held by the world pause (`:1999-2001`, `PlaySession.h:433-452`). The startup flush is `StartScripts` (`:1034-1055`: `InitializeInstances`, `StartPending`, `FlushDestroyed`).
  - **Scene singletons follow no one rule.** Environment, PostProcess and Fog take the first effectively enabled one in canonical order (`Scene/RenderExtraction.cpp:987`, `:998-1001`), as do the primary camera (`:733-746`), the primary listener (`Scene/AudioSystem.cpp:409-437`), the Ocean (`RenderExtraction.cpp:1083-1088`; `Scene/WaterQueries.cpp:108-122`) and the navigation mesh (`Scene/NavigationValidation.cpp:36-51`); **Sky and Wind take the smallest entity UUID** (`Scene/SkyExtraction.cpp:40-47`, `Scene/Wind.cpp:64-80`). Six components are `UniquePerScene` (Environment, Sky, PostProcess `Scene/Registration/RenderingRegistration.cpp:278, 296, 339`; Fog `FogRegistration.cpp:45`; Navigation `NavigationRegistration.cpp:91`; Wind `WindRegistration.cpp:47`): prefab instantiation refuses a second one (`PrefabInstantiator.cpp:1146-1213`, `:2432-2434`) and the loader drops it (`SceneSerializer.cpp:282-307`).
  - **A structural change on a large scene** costs O(scene) in four places, M43's rows left to M50 (`Docs/Backlog.md:377-379`, `:384`): the flattened canonical order is copied again (`Scene/Scene.cpp:875-887`); the scripts' name and tag index is rebuilt over every entity at the next `Scene.Find*` (`Scripting/Private/ScriptEngineState.cpp:168-190`); the physics systems record every entity's parent (`Scene/PhysicsSystem.cpp:600-620`; 2D `Physics2DSystem.cpp:590-610`) and a physics component's creation rebuilds every plan (`PhysicsSystem.cpp:1682-1686`, `ComposePhysicsBodies` over the canonical order, `Scene/PhysicsComposition.cpp:505-513`); and the static set checks every static item's order (`Scene/RenderStaticCache.cpp:262-271`). Bodies are created one at a time (`Physics/PhysicsWorld.cpp:498-515`); `AddBodiesPrepare` is unused.
  - **The state hash** is the minified scene document, then the session's blocks (`PlaySession.cpp:2362-2412`); it serializes every entity (`SceneSerializer.cpp:1136-1152`), about 190 ms for 20,003 entities (`Docs/Backlog.md:123`).
  - **Audio and music.** The `AudioSystem` belongs to the session's scene and is replaced at each transition (`PlaySession.cpp:1173-1174`, `:1204-1215`; the header's "one AudioSystem per Play session", `Scene/AudioSystem.h:21-24`, contradicts `:107` and the code); music is the session's (`Scene/SessionMusic.h:12-14`). A source created after Start starts its `PlayOnStart` at the next Update (`AudioSystem.h:109-112`).
  - **Navigation** is one `NavigationWorld` built at Create and each transition from the first active `Navigation` (`PlaySession.cpp:216-237`, `:1914`), one tile per agent type (`Navigation/NavigationWorld.cpp:177-195`).
  - **Assets stay loaded:** `RuntimeAssetManager` keeps the published asset (`Asset/RuntimeAssetManager.cpp:35`) and `AssetManager` has `Load` and `LoadAsync` only (`Asset/AssetManager.h:89-94`), no release.
  - **The editor.** Up to 16 open scenes (`EditorCore/OpenSceneId.h:22`), tabs editor-only (ADR 0031 decision 13). Play copies the active tab with its unsaved edits (`EditorCore/Play/EditorPlayController.cpp:372-378`, `:465`); `input.record` needs a saved scene (`EditorPlayController.h:76-79`). The viewport options are one `EditorViewportOptions` per editor (`EditorCore/Viewport/EditorViewportState.h:20-41`; `EditorContext.h:863`), set by `viewport.setOptions` (`EditorCore/Automation/ViewportMethods.h:52-80`) and the scene view's Overlays popup (`Editor/Panels/SceneViewportPanel.cpp:229-238`). In edit mode the views update and extract the active tab's scene only (`Editor/Private/EditorHostViewports.cpp:270-326`, `:306-308`).
  - **Export.** A scene's component asset references are its import dependencies (`AssetPipeline/Importers/SceneImporter.cpp:50`, every `AssetRef` at any depth, `Private/DocumentAssetReferences.cpp:73-97`), so a pruned export follows them (`EditorCore/Export/Exporter.cpp:1167-1193`, `:1280-1351`) and `CheckReferences` refuses an excluded one (`:1248`, `:1599`). Strict loading covers `StartScene`, `BuildScenes` and the suites' scenes (`:705-727`). Editor play's asset gate follows no Scene asset (`AssetPipeline/EditorAssetManager.cpp:2352-2366`; `Docs/Backlog.md:342`).
  - **Precision:** a 2.5 km world is well inside float precision (0.24 mm steps at 2 to 4 km) and `MaxPhysicsCoordinate` (1e9 m, `Physics/PhysicsTypes.h:94`).
- **Corrections to the brief** (each goes to the Skerries session through the product owner at the phase's end):
  1. **Entity cap and frame time.** The cap is `Simulation.MaxEntities`' default, not a limit (ADR 0060 decision 9). After M43's static roots (21 to 48 fps in the game's world, ADR 0067 "Context") and S04's scatter (M49), frame time is no longer what forces the split; memory, load time and authoring scale are.
  2. **The API is the anchor's,** not `Scene.LoadAdditive`: a `SubScene` component on an anchor entity of the world, with `SubScene:Load()` and `:Unload()`. The anchor fixes where the island goes and which ids it gets. `Scene.Load` keeps replacing everything, islands included.
  3. **"A script learns when a load is done"** at a tick the simulation fixes (`ActivationTick`, `OnSubSceneLoaded`), never when a worker finishes (ADR 0060 decision 9).
  4. **Loading at M50 is synchronous:** the island's asset loads at the request and its entities are placed at the activation tick. `AssetManager::LoadAsync` exists; workers, a GPU upload budget and eviction are M65's. Until then an activation costs its tick, and memory falls after an unload by the island's entities, bodies, shapes and voices, not by its assets (no eviction).
  5. **Addressing.** In play an island's entities are ordinary entities of the session's scene, addressed by path below their anchor (`/Landfall/Harbour/Beacon`) through every existing method; in the editor each island is a tab, which the `scene` target already addresses (ADR 0031 decision 16).
  6. **The world owns the scene settings.** Since Sky and Wind take the smallest UUID and six components are unique per scene, an island's scene settings cannot "lose" by order: they are left out when it is placed (decision 3D). An island keeps them for being played and edited alone.
  7. **Navigation per island is M65's** (with M51's tiles). At M50 queries use the world scene's one mesh, which the world's bake builds over every anchor's island (phase 9's ledger: M51, the later lander, gathers them through `PlaceSubScene`); an island's own tiles joining at its activation are M65's.
  8. **No origin rebasing** is needed at 2.5 km (ADR 0060 decision 4).

## Decisions

### 1. Scope

S06 items 1, 3 and 5, as one milestone M50 in phase 9 (ADR 0060 decision 2). It delivers:
- a `SubScene` component on an anchor entity; islands placed into the session's one scene under it with derived ids, at a fixed tick, by script, by distance or at the start, and unloaded;
- the world's scene settings rule, the island's bodies, voices and scripts coming and going with it, and the state hash covering what is loaded with no new block;
- editor play of a world with its open islands' unsaved edits, and a world context in the scene view;
- `play.state`'s `subScenes`, stats, three validation codes, two perf metrics, FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing, each naming M65 where it is M65's):
- asynchronous preparation, a GPU upload budget, the bounded stall and asset eviction (M65);
- per-island navigation, an island's navmesh joining the world's as tiles (M65, after M51's tiles);
- spreading an island's creation over several ticks (M65, on its measurement);
- incremental physics composition, name index and canonical copy for a subtree (the four rows, decision 3N; M65 decides again);
- editing an island in place in the world's tab (its tab edits it);
- a golden of the world context.

**Accepted at landing** (§6):
- sub-scenes nest one level; an island's scene settings are the world's;
- an activation places the whole island in its tick, and an unload leaves its assets loaded, until M65;
- the world context is read-only; under an anchor that is not the identity its static cells draw as dynamic items;
- no origin rebasing: a world's content stays within about 8 km of the origin, where a float's step is about 1 mm;
- `ActivationTick` is a `UInt32` world tick (reflection has no 64-bit integer, `Reflection/FieldType.h:21-42`): about 2.3 years at 60 Hz;
- the four M43 rows, kept with M50's measurement (decision 3N).

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 9 | M50 | Island scenes in one world | S06 items 1, 3, 5 | second in phase 9's fixed train order (M53, M50, M51, M49, M52; ADR 0060's phase 9 ledger), after M53; owns `Scene`, `PlaySession` and `PlaySessionPhase` for the phase, and M51, M49 and M52 build on it at their merges | phase 9's batch `CI.py --require-clang-cl` | ~7 (W50.1 ~3.5, W50.2 ~2, W50.3 ~1.5), +1 at risk (the world context) |

One builder, on `milestone/m50` in `D:/Engine/.claude/worktrees/m50`, works the waves in order. No contract (ADR 0060 decision 7 gives one only to M47).
- **W50.1, placement and the session (CPU; Scene, Session, Scripting):** the component and its enums; `Scene/SubScenes.{h,cpp}` (placement, unload, the rules); the `SubScenes` phase, requests, Distance mode, start islands, transitions, the world pause; the settings rule; the proxy methods, the two callbacks and the `IScriptHost` member; the three codes with fixtures; the readout members; the unit cases. Deterministic end to end.
- **W50.2, the editor, automation and export:** open islands' documents at Play and the recording rule; the world context (option, preview scenes, context extraction, picks); `play.state`'s `subScenes`, `viewport.setOptions {worldContext}`, `stats.get`; the export's strict loading of sub-scenes; the gpu case.
- **W50.3, coverage and documents:** FeatureTest's scaffolds, suite and replay; `test_sub_scenes.py`; Perf.py's metrics and the four rows' measurement; Architecture, the Roadmap, the Backlog, the skills, the generated references.

### 3. Design defaults: M50 Island scenes in one world

**What M50 adds:** a component with two registry enums and a runtime-only tag; a `PlaySessionPhase`; two proxy methods, two callbacks and an `IScriptHost` member; readout and stats members; three validation codes; result and option fields of existing methods; a specification member; two perf metrics; two FeatureTest scaffolds.
**What it does not add:** a namespace, an automation method or MCP tool, a settings section, an `AssetType`, a format version, a state-hash block, a render stage, pass, pipeline or shader, a snapshot member, a golden, a fuzz target, a module or a vendored library.

**A. `SubScene`** (`Scene/Components/SubSceneComponent.h`), version 1, category Core, after `Static` (`Scene/Components/BuiltinComponents.h:89-90`; `Registration/CoreRegistration.cpp:655`); serialized, script-visible, editor-visible, removable; no requirement. Fields:
- `Scene` (AssetRef Scene, null): the island. Settable by path through automation (ADR 0067 item 8's resolution).
- `Mode` (`SubSceneMode` {Manual, Distance}, Manual).
- `LoadOnStart` (Bool, false): a Manual anchor's island is placed at the session's setup.
- `Source` (EntityRef, null): Distance's moving entity (the boat, the player).
- `Center` (Vec3, 0, anchor space): the point Distance measures to, since islands authored in world space sit under identity anchors at the origin.
- `LoadDistance` (Float, m, 500, min 0) and `UnloadDistance` (Float, m, 600; a type rule refuses one below `LoadDistance`).
- `ActivationDelayTicks` (UInt32, 120, range 1 to 36,000): world ticks from a request to its placement, the window M65's workers prepare in.
- `Proxy` (EntityRef, null): the far silhouette, disabled while the island is loaded.
- `State` (`SubSceneState` {Unloaded, Preparing, Loaded, Unloading, Failed}, Unloaded) and `ActivationTick` (UInt32, 0): `FieldMeta::ReadOnly` (`Reflection/FieldInfo.h:46`), written by the engine only, serialized and hashed. The first stored read-only fields of a script-visible component (`ID` and `Relationship` are hidden): W50.1 checks the inspector, the proxy and `entity.update` refuse writes and the loader reads them.

**B. Placement** (`Scene/SubScenes.{h,cpp}`, `PlaceSubScene(scene, anchor, document, options, report)`):
- The document is read as `FromJson` reads it in a session (header, migration, structural validation, strict, `PlaySession.cpp:1869-1873`), then each entity is created in document order through `SceneSerializer::EntityFromJson` with id `DeriveInstanceID(anchorID, id)`, references inside the island remapped by the instantiator's remapper (moved to `Scene/Private/EntityRefRemapper.h`, no change of behaviour), references out of it kept, and the island's roots parented to the anchor after its children, in the document's root order, each carrying the runtime-only `SubSceneRootTag {Anchor}` (`Scene/Components/RuntimeComponents.h`, beside `HierarchyStaticTag` `:46`).
- `PrefabLink.InstanceRoot` is remapped with the island's ids by placement itself, since the instantiator's remapper skips `Prefab` and `PrefabLink` (`PrefabInstantiator.cpp:62-63`, `:109`), and the records' prefab-local ids are kept; placement never rebuilds an instance, so phase 9's setup's S21 rebuild order does not reach it.
- The same island loads with the same ids in every session, and a world script's UUID of an island entity resolves again after a reload; two anchors may place one scene.
- Errors leave the scene as it was and set `Failed`, logged once with the error: an unreadable or invalid document, a null or non-scene asset, a derived id in use, the entity cap (`Simulation.MaxEntities`, checked before any entity is made).
- Islands are authored in world space under identity anchors (the skill's convention); an anchor's transform moves its island as a parent's does.
- **The world's navigation bake places islands too** (phase 9's ledger): M51, landing after M50, calls `PlaceSubScene` from `CollectNavigationBakeInput` on a bake-only copy of a world scene in the editor, outside any session, with each island's saved document as the export loads it. So placement needs no session state, and its settings rule (D) leaves the island's `Navigation` out there as in play.

**C. The `SubScenes` phase** (`PlaySessionPhase::SubScenes`, after `UiInput` and before `StartFlush`, `PlaySession.cpp:2021-2026`; Play and Simulate; a world phase, held by the world pause with its requests and activations):
- **Requests.** `SubScene:Load()` sets `Preparing` and `ActivationTick = W + ActivationDelayTicks`, W the world clock at the call (`GetWorldTick`, `PlaySession.h:743`: the running tick in a fixed step, the next one in the frame phase); `:Unload()` sets `Unloading`. A load of a Loaded or Preparing anchor and an unload of an Unloaded or Failed one change nothing; a load of a Failed anchor retries; an unload while Preparing cancels to Unloaded.
- **The phase, each tick,** over the anchors in canonical order (`Scene::CollectCanonical<SubSceneComponent>`), skipping effectively disabled ones; its visits count in M43's `EntitiesVisited`, so a scene without anchors visits none (M43's gate):
  1. Distance: an Unloaded anchor whose `Source` is within `LoadDistance` of its `Center` goes Preparing; a Loaded or Preparing one beyond `UnloadDistance` unloads or cancels. Squared 3D distances of world matrices as the phase finds them.
  2. The first phase that sees a request prepares it: loads the asset (`AssetManager::Load`, `SceneData::Document`, or the specification's document, G) and reads the document (B's read). M65 moves this onto workers between the request and the activation tick.
  3. Unloads: each Unloading anchor's placed roots (its `SubSceneRootTag`s, wherever scripts moved them) are destroyed (`Scene::DestroyEntity`; `OnDisable`, `OnDestroy`, bodies and voices at this tick's destroy flush), the `Proxy` enabled, `State` Unloaded.
  4. Activations: each Preparing anchor whose `ActivationTick` has come is placed (B), its placed entities' `OnCreate`s run (`ScriptEngine::NotifyCreated`), the `Proxy` disabled, `State` Loaded.
- **Callbacks** at the end of the start flush (after `StartPending`'s rounds, which create the island's bodies and run its `OnStart`s, `ScriptEngine.cpp:501-555`): `OnSubSceneLoaded()` and `OnSubSceneUnloaded()` on the anchor's own behaviours, in canonical order of the anchors. So an island is whole, bodies included, before `FixedUpdate` of its activation tick, and a loaded callback's raycast hits it. In Simulate the island's bodies come at `PhysicsPreStep`'s rebuild and no callback runs.
- **The start.** Start islands (Manual with `LoadOnStart`, Distance within `LoadDistance` at setup) are placed right after the start document loads (`PlaySession.cpp:1873`) and before the entity-count check (`:1876-1878`), so they are created, bodied and started with the world (`ActivationTick` 0); their `OnSubSceneLoaded`s run after the startup flush's `StartPending` (`:1051`), before its `FlushDestroyed`. A transition does the same after its `FromJson` (`:911`).
- **Transitions.** `Scene.Load` and `Scene.Reload` replace the world with its islands; a pending request goes with the old scene.
- **Destroying or disabling an anchor** destroys or disables its island with it; the Proxy keeps its state.

**D. Scene settings: the world's.** Placement leaves out the island's `UniquePerScene` components (the six today), an Ocean `Water` and a nested `SubScene`, and places a `Camera` or `AudioListener` whose `Primary` is true with `Primary` false. One rule, whatever the canonical or UUID order. An island scene keeps them for being played or edited alone; validation names them (I).

**E. Scripts.**
- The generated `SubScene` proxy reads every field and writes the authored ones; `Load` and `Unload` (`Scripting/Bindings/SubScenes.cpp`, `RegisterSubScenes` after `RegisterWater`, `RegisterBindings.cpp:66`) are mutating calls through the new `IScriptHost::RequestSubScene(UUID anchor, bool load)` after `GetMusic` (`Scripting/ScriptHost.h:260`; `Unsupported` outside a session).
- `OnSubSceneLoaded` and `OnSubSceneUnloaded` take no argument (the anchor is `self.Entity`): the Behaviour list (`Scripting/Bindings/Script.cpp:594-650`, after `OnJointBreak` `:648`) and the reserved names (`Asset/ScriptData.cpp:65-75`) gain both, 28 callbacks becoming 30; dispatch as `OnPhysicsJointBreak` (`ScriptEngine.cpp:636-653`).
- `ScriptPerformanceStats` appends `SubScenesLoaded` and `SubSceneEntities` (after `WaterSurfaces`, `Scripting/ScriptPerformanceStats.h:71`), both deterministic.
- The `luau-gameplay` skill gains a `sub-scenes` page with one index line (`SKILL.md` is 46,933 bytes of 49,152).

**F. Physics, audio, rendering, navigation.** No change to their systems: an island's bodies, sources, canvases, static roots (M43) and foliage (M49) are the scene's like any spawned subtree. The `AudioSystem.h:21-24` comment is corrected to "one per session scene". The physics rebuild's O(scene) pass at an activation is measured (N). An island's `Navigation` is left out (D), so queries keep the world's mesh, baked over the islands (M51's merge), until M65.

**G. The editor.**
- **Play** of a world copies each open tab whose scene a `SubScene` of the played document names into `PlaySessionSpecification::SubSceneDocuments` (a map by asset handle, after `Native`, `PlaySession.h:337`), so Play loads an open island with its unsaved edits as it plays the world's; other islands load from disk. `input.record` refuses an open island with unsaved changes as it refuses the played scene (`EditorPlayController.h:76-79`), so recordings replay in the Runtime.
- **World context:** `EditorViewportOptions::WorldContext`, a world scene's path (empty: off, the default), set by `viewport.setOptions {worldContext}` and the Overlays popup (`SceneViewportPanel.cpp:229-238`, a closed popup in every editor-UI golden). With the world's tab active, every anchor's island draws in place; with an island's tab active, the world and its other islands draw around it, placed by the inverse of the first anchor naming it. Context scenes are the open tabs' scenes when open (unsaved edits show), else preview scenes loaded from disk, kept by path and asset version; edit mode only.
- **Context extraction** (`Scene/RenderContextExtraction.{h,cpp}`, new): each context scene's mesh and terrain items, static cells by reference under an identity placement (the renderer keys a cell by its `Ref`, `Renderer/SceneRendererStatic.cpp:179-181`) and copied as dynamic items otherwise; never its point and spot lights, cameras, UI, sprites, particles or annotations. In an island's tab the world gives the view its Environment, PostProcess, Fog, Sky, Wind, Waters and directional lights where the island has none, as Play would. A pick of a context item selects its anchor in the world's tab and nothing in an island's tab. W50.2's record fixes the merge; phase 9's later landers extend it: M49's foliage items, M52's layer masks (phase 9's ledger); a needed `RenderSnapshot` member is a ledger amendment.

**H. Automation and stats.** No method: 128 methods and 86 MCP tools stay.
- `play.state` appends `subScenes` after `locale` (`Automation/Methods/PlayMethods.h:137`, `.cpp:525`): `[{anchor, path, scene, state, activationTick}]` in canonical order.
- `viewport.setOptions` and its result append `worldContext` (`ViewportMethods.h:52-80`).
- `stats.get` appends `subScenesLoaded` and `subSceneEntities` after `staticCellRebuilds` (`Automation/Methods/StatsMethods.h:143`): 23 fields. No Stats panel row and no `RenderStats` field.

**I. Validation** (`Scene/SubSceneValidation.{h,cpp}`, `SubSceneDiagnosticCodes` (3), `FindSubSceneIssues`; `CheckSubScenes` in `CheckScene` after `CheckWater`, `EditorCore/Project/ProjectValidator.cpp:1821`, with a project pass that collects the scenes `SubScene`s name; appended to both tables after `PHYSICS_BUOYANCY_INVALID`, `:253`; none fixable):
- `SUBSCENE_INVALID` (Warning): a null `Scene`, a Distance anchor without `Source`, or a `Proxy` that is the anchor or an ancestor of it.
- `SUBSCENE_NESTED` (Error): a scene a `SubScene` names holds a `SubScene` (the world naming itself included).
- `SUBSCENE_SETTINGS_IGNORED` (Warning): a scene a `SubScene` names holds what D leaves out or demotes, one finding per component.
- A missing asset stays `ASSET_MISSING` (`ProjectValidator.cpp:295`); an excluded one stays the export's `CheckReferences`.

**J. Export.** Pruning already follows `SubScene.Scene` (A's field is a component `AssetRef`, `SceneImporter.cpp:50`). The strict loading of §14.2 step 1 (`Exporter.cpp:705-727`) adds the scenes the build scenes' `SubScene`s name. The games suite's build-settings check is unchanged: a sub-scene need not be in `BuildScenes` (`Scripts/Lib/games.py:314-352`).

**K. Perf** (`Scripts/Perf.py`, `Scripts/Lib/perf.py`, warning-only), a new capture part `subScenes` appended to `CAPTURE_PARTS` (`Perf.py:126`):
- `subScenes/Activate1500/tickMs`, budget 16.0: generated `Assets/Perf/SubScenesWorld.scene` (6,000 static built-in-mesh entities and a mover) and `SubScenesIsland.scene` (1,500 entities: static mesh pairs, 50 static colliders, 20 scripts); the activation tick's fixed step and frame phase, as M43's zones, with the headless game view at 1920 × 1080, median of 10 load and unload cycles;
- `subScenes/Unload1500/tickMs`, no budget, the unload tick.

**L. FeatureTest and Python** (IdSeeds 4701 and 4702 in M50's block 4700-4799 of phase 9's ledger; every gate in each mode the feature supports):
- **`SubScenes.jsonl`** (4701) makes `SubScenes.scene` (the world: an Ocean, a Sky, a primary camera, a mover on a fixed loop, a Distance anchor with a Proxy, a Manual anchor with `LoadOnStart` false) and `SubScenes/IslandA.scene` and `SubScenes/IslandB.scene` (built-in meshes under a `Static` root, a static collider, a scripted entity, an `AudioSource`, and island A's own camera and Environment for playing alone), and the `SubScenes` suite: `State` through Unloaded, Preparing, Loaded and Unloading at the expected ticks, `Failed` for a null `Scene`, entity counts, derived ids by path, both callbacks with their order against the island's `OnStart`, a raycast onto island A's collider after activation and a miss after unload, the Proxy's state, the left-out Environment, `Application.GetStats`' members. The mover's loop makes the soak load and unload every cycle.
- **`SubScenesReplay.jsonl`** (4702) records `SubScenes.replay` from a recording suite whose planned input drives a body across both distances and loads island B by script: one hash in Debug, Release and Dist, failing without its input.
- Gates: 1 (`SubScene`), 1b (`SubSceneMode`'s two values), 2 (`Load`, `Unload`), 3 (both callbacks), 4 (every proxy field), 6 (three fixtures), 7 (descriptions).
- **`Tests/Automation/test_sub_scenes.py`:** an anchor through `entity.update`, `play.state`'s `subScenes` across a lockstep crossing, `stats.get`'s counters, Play with an unsaved island tab, `viewport.setOptions {worldContext}` with the view's item counts, the three codes through `project.validate`, and a pruned export that reaches a sub-scene.

**M. Documents.**
- **Architecture:** §5.3 (the row, the runtime-only tag); §5.5 (placement under an anchor); §5.6 (`:677` and the one-scene rule; Play's island documents); §5.7 (the phase, the callbacks' place, the start islands); §7.6 (strict loading); §10.2 (one AudioSystem per session scene); §11.3 (the callbacks); §12.1 (the world context); §13.5 and §13.7 (fields, codes, stats); §15.5 (the scenes).
- **The Roadmap's M50 section;** `Docs/Backlog.md` (decision 1, N; the row `:263` closed but for M65's part).
- **Skills:** game-building `prefabs-and-levels.md` (a world and its islands, anchors at the root level, identity anchors, beacons in the world or on proxies); luau-gameplay `sub-scenes.md`; game-debugging (`play.state`'s `subScenes`, `Failed`, the three codes in `validation-codes.md`).
- **Header comments** of `PlaySession.h` (the phase), `Scene.h`, `AudioSystem.h`; the generated references.

**N. The four M43 rows** (`Docs/Backlog.md:377-379`, `:384`): **kept, decided by measurement.** An island loads a few times a crossing, so each O(scene) pass is paid once per activation, not per tick: the canonical copy (a span of UUIDs), the name index at the next `Find*`, the physics record and recomposition, the static order check. W50.3 records each one's share of `subScenes/Activate1500/tickMs` (profiler zones) and rewrites the rows' "Decided" text with it. M65, whose spread creation would make structural changes every tick, decides them again; if W50.3 measures the activation tick over its budget with one pass dominant, the record names it for M65.

### 4. The research's questions, decided

1. **One scene, not several registries** (ADR 0060 decision 4): every system holds one `Scene`.
2. **The depth:** M50 now, M65 in phase 12 on the slice's measurements (the owner's answer 7).
3. **A slow disk:** a fixed delay the game chooses; M50 prepares synchronously at the request, M65 stalls briefly at the activation tick if not ready (answer 7). No replay change.
4. **The phase is the world's,** so a paused world loads nothing new (the research's risk). **Departure:** it runs before the start flush, not after it, so an island starts with its bodies before `FixedUpdate` of its tick, and its loaded callback can query it.
5. **Singletons. Departure:** the research's "world first in canonical order, a Warning" would not hold: Sky and Wind take the smallest UUID, six components are refused or dropped as duplicates, and an anchor's place in order is the world's layout. Placement leaves them out (D).
6. **Codes: five become three.** `SUBSCENE_MISSING` is `ASSET_MISSING`; `SUBSCENE_CYCLE` is `SUBSCENE_NESTED` (the world naming itself); `SUBSCENE_NOT_EXPORTED` is not needed, since pruning follows component references and `CheckReferences` refuses an excluded one (the research's UNVERIFIED point, verified). `SUBSCENE_INVALID` is new.
7. **No `play.subScenes`:** `play.state` gains `subScenes`.
8. **Additions:** `Center` (identity anchors sit at the origin), `LoadOnStart` (the player starts on an island), `Failed` (a script sees a failed load), callbacks without an argument (they reach the anchor's own behaviours).
9. **The world context is one editor-wide option** naming the world, since the viewport options are the editor's, not a tab's (`EditorContext.h:863`).
10. **Perf:** the research's `subScenes/Activate1500/frameMs` becomes the activation tick's `tickMs`; `subScenes/Prepare1500/ms` is M65's.
11. **The beacon at night** needs no engine work: an emissive beacon in the world scene or on the proxy, a camera `FarClip` of 3,000 m (`Scene/Components/CameraComponent.h:34`, default 1,000), M49's per-model draw distance, and `Fog.MaxOpacity` below 1 (`FogComponent.h:22`).
12. **The soak:** the FeatureTest world's loop loads and unloads every cycle, so the soak's growth rule watches it at the program's hardened gate.

### 5. Approvals

None. Nothing is downloaded or vendored; the fixtures are built-in meshes made by the scaffolds.

### 6. Determinism, platforms and goldens

- **Determinism.** No committed hash moves: `SubScene` is a new component that no scene holds, the phase does nothing without one, and every other order is unchanged (ADR 0060 decision 6's row). `Scaffold.py --check`, the determinism and games suites confirm it. The island's entities, `State` and `ActivationTick` are in the scene block, so the hash covers what is loaded and what is pending; preparation is outside it. `SubScenes.replay` verifies in Debug, Release and Dist, and a unit case runs one crossing under three frame groupings to one hash.
- **No `project.upgrade`,** no format change: the entity document stays 1, the replay 5.
- **Platforms.** Windows only is verified (ADR 0028 decision 10); no platform capability.
- **Goldens.** None added; the 64 on `nvidia-62x` stay byte-identical (none holds a `SubScene`, and the option defaults off). The six editor-UI goldens are rendered once in W50.2's filtered run; a drift is a bug, never a golden update.
- **Fuzz.** No new target (53 stay): "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (`Tests/Source/Engine/Scene/SceneSerializerTests.cpp:374`) also places each mutated document that loads under an anchor, its seed `Tests/Data/Scenes/AllComponents.scene` gains a `SubScene`, and "Bindings: 10,000 seeded play-session calls ..." (`Tests/Source/Engine/Session/ScriptBindingFuzzTests.cpp:307`) gains the `SubScene` calls.

### 7. Process

As ADR 0060 decision 7:
- **One builder,** its own worktree, the waves in order, one independent review per wave with every confirmed finding fixed, nits included.
- **Frozen headers.** `PlaySession.h`'s phase list, `ScriptHost.h`, `PlayMethods.h` and `ViewportMethods.h` change only as decision 3 names, as reviewed changes.
- **GPU discipline.** W50.1 is CPU only; W50.2 and W50.3 run filtered gpu, golden and automation runs through `Test.py` under the machine locks.
- **Checkpoint commits** run their targeted checks; the feature suite is red from W50.1 to W50.3's scaffold for the new coverage entries, as M43's was.
- **The landing.** Phase 9's one batch in the train order the ledger fixes, with a merge review; the gate is phase 9's `CI.py --require-clang-cl`. `EngineVersionString` is the last lander's: M52 bumps it to 0.10.0. The hardening runs once, at the program's end.

### 8. Reservation needs

Today's values at `998121a2`; "M50" what it adds, counted on its branch. ADR 0060's "Phase 9 reservation ledger" is the rule: it gives the merged totals and places M50's entries second in the train order, after M53's; M53 adds to none of these lists, so M50's come first in each, directly after phase 8's last.

| Allocation | Today | M50 |
|---|---|---|
| ADR | 0067 the setup on main; phase 9's milestones numbered by the lead | 0069 |
| Components and categories | 73 in 20 (`BuiltinComponents.h:87-151`; `BuiltinComponentsTests.cpp:50`); Core ends with `Static` | `SubScene` in Core after `Static` (mid-list), no category; enums `SubSceneMode`, `SubSceneState`; runtime-only `SubSceneRootTag`; `COMPONENT_ORDER` gains `"SubScene"` after `"Static"` (`MakeValidationFixtures.py:78`) |
| Validation codes | 85, `PHYSICS_BUOYANCY_INVALID` last (`ProjectValidator.cpp:253`); `CheckScene`'s checks end with `CheckWater` (`:1821`), before its `CheckRenderScene` return (`:1822`) | +3, 88 on its branch (93 after phase 9), the first of phase 9's (`SUBSCENE_INVALID` W, `SUBSCENE_NESTED` E, `SUBSCENE_SETTINGS_IGNORED` W); `SubSceneDiagnosticCodes` joins the count line (`ProjectValidatorTests.cpp:1396-1400`); `CheckSubScenes`; three fixture blocks after `PHYSICS_BUOYANCY_INVALID`'s |
| Settings sections | 12 | none |
| Script namespaces, proxies | 22 namespaces; 28 callbacks (`Script.cpp:594-650`); `RegisterWater` last (`RegisterBindings.cpp:66`) | no namespace; the `SubScene` proxy with `Load`, `Unload`; callbacks 30; `RegisterSubScenes` |
| `IScriptHost` | ends with `GetMusic` (`ScriptHost.h:260`) | `RequestSubScene` |
| `ScriptPerformanceStats` | 33, `WaterSurfaces` last (`:71`) | +2, 35 on its branch (39 after phase 9), the first of phase 9's: `SubScenesLoaded`, `SubSceneEntities` |
| Automation methods, MCP tools | 128 (`Docs/Reference/Methods.json`; `Docs/Architecture.md:1953`), 86 | unchanged; `play.state` +`subScenes` after `locale` (19 → 20 fields); `viewport.setOptions` +`worldContext`; `stats.get` +2 after `staticCellRebuilds` (21 → 23, phase 9's only top-level fields) |
| Stats rows, `RenderStats`, Stats panel | 48 rows (`RenderPassDeclarationTests.cpp:127`) | none |
| Stages, passes, pipelines, programs | as phase 8 left them | none |
| `ViewConstants`, `DrawConstants`, draw flags | 512, 16, 1 to 32 | unchanged |
| Snapshot | `Waters` last (`Renderer/RenderSnapshot.h:1045`) | none (a merge need is a ledger amendment, 3G) |
| `PlaySessionPhase` | 30 phases, `UiInput` then `StartFlush` (`PlaySession.h:86-97`) | `SubScenes` between them (M50 alone) |
| `PlaySessionSpecification` | ends with `Native` (`PlaySession.h:337`) | `SubSceneDocuments` |
| State-hash blocks, formats, `AssetType` | as phase 8 left them | none |
| Goldens | 64 | none |
| Perf metrics | 11 budgets, 17 metrics (`perf.py:58-61`); parts end with `water` (`Perf.py:126`) | +2 (`subScenes/Activate1500/tickMs` 16.0, `subScenes/Unload1500/tickMs`): 12 budgets and 19 metrics on its branch (16 and 24 after phase 9); part `subScenes` after `water`, the first of phase 9's (8 parts on its branch, 9 after phase 9) |
| Fuzz targets | 53 | none; two seeds extended (decision 6) |
| FeatureTest | 118 scaffolds, highest IdSeed 4502; 124 suites, 32 replays, 116 scenes | `SubScenes.jsonl` 4701, `SubScenesReplay.jsonl` 4702 in M50's block 4700-4799 (the ledger's), listed after M53's scaffold; +1 suite (+1 `Record.SubScenes` if bound), +1 replay, +3 scenes |

**Contended files and M50's regions:**
- **M50's for phase 9** (ADR 0060 decision 2): `Session/PlaySession.{h,cpp}` (the enum `:76-141` and its names `.cpp:1679-1708`; `FixedStep` `:2021-2026`; `StartScripts` `:1051`; `Prepare` `:1873-1878`; `PrepareSceneTransition` `:911-913`; the host member; `SubSceneDocuments`), `Scene/Scene.{h,cpp}` (no change planned; a later lander routes through M50). M51 does not touch `PlaySession` (`NavigationWorld::Create` is unchanged, ADR 0070 decision 3F); M52's region is the game view's request (`:1530`), and `Scene.h:241`'s `RefreshStaticSet` takes M52's layer list.
- **M50 alone, expected:** `Scene/SceneSerializer.{h,cpp}` (the document read for placement, beside `EntityFromJson`); `Scene/PrefabInstantiator.cpp` (the remapper moved, `:58-224`); `Scene/Components/RuntimeComponents.h`; `Asset/ScriptData.cpp:65-75`; `Scripting/Bindings/Script.cpp:648`; `Scripting/ScriptEngine.{h,cpp}` and `Private/ScriptInstances.cpp` (the dispatch); `Scripting/ScriptHost.h`; `Automation/Methods/PlayMethods.{h,cpp}`; `EditorCore/Play/EditorPlayController.cpp`; `EditorCore/Viewport/EditorViewportState.h`; `EditorCore/Automation/ViewportMethods.{h,cpp}`; `EditorCore/Export/Exporter.cpp:705-727`; `Scene/AudioSystem.h` (the comment). New files are M50's own.
- **M50's for phase 9, with a later lander's region:** `Editor/Private/EditorHostViewports.cpp` (`Extract`, `:270-326`, the context merge after the extraction, `:308`; M52's `request.RenderLayers` after `:304`); `Editor/Panels/SceneViewportPanel.cpp` (the Overlays popup's world context, `:229-238`; M49's foliage brush beside the terrain brush, `:270-397`); `Scene/RenderContextExtraction.{h,cpp}` (M50's new files; M49's context `FoliageItem`s at the context placement, M52's layer list for the context scenes' extraction and `RefreshStaticSet`).
- **Shared, appended in train order:** `BuiltinComponents.{h,cpp}` and its tests (mid-list in Core); `Registration/CoreRegistration.cpp` (after `Static`, `:655`); `ProjectValidator.cpp` (both tables, `CheckScene`), its tests' count and order lines, `MakeValidationFixtures.py`, `Tests/Data/Validation/`, the `validation-codes` page; `RegisterBindings.cpp`, `Private/BindingRegistration.h` (`:159`); `ScriptPerformanceStats.h`, `Session/SessionStatistics.cpp`, `Bindings/Application.cpp`, `StatsMethods.{h,cpp}`, `StatsMethodsTests.cpp`; `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `test_perf.py`; `ScriptBindingFuzzTests.cpp`, `SceneSerializerTests.cpp`'s fuzz case, `Tests/Data/Scenes/AllComponents.scene`; FeatureTest's `Scaffolds.json` and `Suites.jsonl`; Architecture, the Roadmap, the Backlog, the skills.
- **Not touched:** `PhysicsSystem*.cpp`, `PhysicsWorld.{h,cpp}`, `RenderExtraction.{h,cpp}`, `RenderSnapshot.h`, `SceneRenderer.cpp`, `ShadowPass.cpp`, the shaders, `RegisterMethods.cpp`, premake and `ModuleRules.json` (a new Scene file needs no rule). One that must is a ledger amendment.
- **The generated references** are regenerated, never merged.

## Acceptance

- "SubScenes: an island is placed under its anchor with ids derived from the anchor"
- "SubScenes: references inside an island are remapped and references out of it are kept"
- "SubScenes: an unload destroys the island and a reload places the same ids and state"
- "SubScenes: an island loads at its activation tick however the frames group the ticks"
- "SubScenes: a Distance anchor loads inside LoadDistance and unloads beyond UnloadDistance"
- "SubScenes: the proxy is disabled while its island is loaded"
- "SubScenes: an island's scene settings are left out and its primary camera and listener demoted"
- "SubScenes: a nested SubScene is left out"
- "SubScenes: a load past the entity cap fails and leaves the scene as it was"
- "SubScenes: the world pause holds requests and activations"
- "PlaySession: islands loaded at the start are created and started with the world"
- "PlaySession: a crossing that loads and unloads islands ends at one state hash in every frame grouping"
- "PlaySession: Scene.Load replaces the world with its islands"
- "ScriptEngine: OnSubSceneLoaded runs after the island's OnStart and OnSubSceneUnloaded before its OnDestroy"
- "SubSceneBindings: Load and Unload set the state and the activation tick the simulation fixes"
- "PhysicsSystem: an island's bodies come with it and go with it"
- "AudioSystem: an island's PlayOnStart sources start after its activation and stop at its unload"
- "ProjectValidator: SUBSCENE_INVALID reports an anchor that can never load"
- "ProjectValidator: SUBSCENE_NESTED reports a sub-scene that holds a SubScene"
- "ProjectValidator: SUBSCENE_SETTINGS_IGNORED reports each setting an island leaves to its world"
- "Exporter: a build scene's sub-scenes load strictly"
- "EditorPlayController: Play loads an open island with its unsaved edits"
- "RenderContextExtraction: a world's islands and an island's world join the view, picked as their anchors"
- "EditorHostViewports: context islands render in the scene view and leave its other images unchanged" (gpu)
- The two fuzz cases with their new seeds; every golden byte-identical (64), the six editor-UI images included; every committed replay at its hash.
- `test_sub_scenes.py`; the `SubScenes` suite in the editor, Release and Dist; `SubScenes.replay` at one hash in Debug, Release and Dist, failing without its input.
- Perf.py's `subScenes/Activate1500/tickMs` within 16.0 ms at the gate's capture and `subScenes/Unload1500/tickMs` recorded (warning-only), with the four rows' shares in the W50.3 record.

**S06's "How the game will check it":**
- **A Dist crossing with no frame over 33 ms, memory back after Landfall unloads:** M65's (workers, upload budget, eviction). At M50 the measure is `subScenes/Activate1500/tickMs` and the readout's `SubScenesLoaded` and `SubSceneEntities`; the game's Dist log at M50 shows each activation's tick, and the entities, bodies and voices freed at an unload ("SubScenes: an unload destroys the island ...", "PhysicsSystem: an island's bodies come with it and go with it").
- **The crossing's autopilot replay with `strictHash` in Debug, Release and Dist:** "PlaySession: a crossing ... ends at one state hash in every frame grouping", `SubScenes.replay` in the determinism suite's four runs. The game re-records its crossing once its islands are sub-scenes.
- **Landfall's beacon visible from Ridgeback at night:** no engine work (decision 4, question 11); the proxy rule ("SubScenes: the proxy is disabled while its island is loaded") keeps a far beacon on the proxy or in the world.

## Risks

- **Determinism.** Every frame grouping, the world pause, a `Scene.Load` while Preparing, frame-phase requests and start islands must give one hash: the grouping case, the replay in four runs and the suite cover them.
- **The activation tick.** Synchronous placement of a large island plus the O(scene) passes may exceed the game's 33 ms until M65; the metric measures it, and the skill says to keep islands' anchors at the world's root level (a segment each) and their scenery `Static`.
- **The state hash** grows with what is loaded (about 190 ms per 20,000 entities), so a crossing's replay checkpoints cost more; the cheaper hash stays §2's (ADR 0067's outs).
- **Read-only stored fields** are new for a script-visible component: W50.1's cases cover every write path refusing them and the loader reading them.
- **The world context** is the milestone's largest unknown (+1 session at risk): preview scenes following other tabs' edits without dirtying them, the settings fallback, picks. Undo stays per tab (ADR 0031 decision 15).
- **Export:** a sub-scene missing from a pruned `Game.pak` is the likeliest Dist-only failure; the export and games suites catch it once FeatureTest exercises it.
- **Phase 9 neighbours** (the later landers, ADR 0060's phase 9 ledger). M49's foliage, M51's tiles and M52's layers reach islands as data of a spawned subtree. Three build on M50 at their merges, each in its ledger region: **M51** makes the world scene's navigation bake place every effectively enabled anchor's island through `PlaceSubScene` into a bake-only copy of the scene (about 0.5 session of M51's), so an island moved into a sub-scene keeps its navigation in the world's one mesh and a saved island edit makes it stale; **M49** appends the context scenes' foliage to `RenderContextExtraction`; **M52** gives the context scenes' extraction and `RefreshStaticSet` its layer list, the game view's request its `RenderLayers` and `EditorHostViewports::Extract` its copy.

## The W50.1 record

W50.1, placement and the session, on `milestone/m50` from main `beffde51`. Decision 3 made exact where it left a choice; every departure is named with its reason.

**The component** (`Scene/Components/SubSceneComponent.h`; `Registration/CoreRegistration.cpp` after `Static`; `BuiltinComponents` 74):
- `SubScene`, version 1, Core, default flags (serialized, script-visible, editor-visible, removable), no requirement. Fields in this order, as decision 3A: `Scene` (`TypedAssetHandle<AssetType::Scene>`, null), `Mode` (`SubSceneMode` {`Manual`, `Distance`}, `Manual`), `LoadOnStart` (Bool, false), `Source` (EntityRef, null), `Center` (Vec3, 0, unit m), `LoadDistance` (Float, 500, min 0, m), `UnloadDistance` (Float, 600, min 0, m), `ActivationDelayTicks` (UInt32, 120, 1 to 36,000, `MinSubSceneActivationDelayTicks`, `MaxSubSceneActivationDelayTicks`), `Proxy` (EntityRef, null), `State` (`SubSceneState` {`Unloaded`, `Preparing`, `Loaded`, `Unloading`, `Failed`}, `Unloaded`, read-only), `ActivationTick` (UInt32, 0, read-only, unit ticks).
- The type rule: `UnloadDistance` below `LoadDistance` is a Validation error on `UnloadDistance` on every write path; the random generator swaps the two.
- **Read-only stored fields** (decision 3A's check): `FieldInfo::SetValue` and `ComponentAccess::SetFieldValue` already refused a read-only field, so the inspector (drawn disabled), the script proxy (`field 'SubScene.State' is read-only`) and `entity.update`'s virtual-field path refused them; the JSON writes did not. `ComponentAccess::AddComponent` (with an initial value), `SetComponentJson` and `PatchComponentJson` now keep each read-only stored field of the component (the current value; the default for an added one) and refuse, InvalidState, a value that differs from it, so a round trip of the component's JSON writes and `entity.update`, `entity.create`, `prefab` overrides and scripts' `AddComponent` cannot change `State` or `ActivationTick`. The loader, undo (`ApplyEntityJson`) and the engine's own `Patch` write them. Case "ComponentAccess: a write that would change a read-only field is refused, and the loader reads it".
- `SubSceneRootTag {UUID Anchor}` in `RuntimeComponents.h` beside `HierarchyStaticTag`: never registered, serialized or hashed.

**The placement** (`Scene/SubScenes.{h,cpp}`):
- `PlaceSubScene(Scene& scene, Entity anchor, const Json& document, const SubScenePlacementOptions& options, LoadReport& report) -> Result<SubScenePlacement>`, decision 3B's form, unchanged for M51: it reads `document` (`ReadSubSceneDocument`) and places it. **Addition:** an overload with `const SubSceneDocument&` in place of the `Json`, the read document, which the session prepares once and places at the activation tick. `SubScenePlacementOptions {const IFieldSchemaSource* Schemas; std::string SourcePath; uint32_t MaxEntities}` (0: no cap); `SubScenePlacement {std::vector<UUID> Entities, Roots}`.
- The read: `SceneSerializer::ReadDocument(registry, document, options, report) -> Result<Json>` (new, beside `EntityFromJson`): the strict `FromJson` read (header, migration, structural validation, every entity's contents read and validated) creating nothing, returning the validated document; `LoadDocument` is now that read followed by the creation, unchanged in behaviour. Strict only (asserted).
- The placement then creates each entity of the validated document in its (canonical) order through the serializer's single-entity path (`Utils::EntityFromJson`, with the island's `ComponentVersions` for unknown components) with id `DeriveSubSceneEntityID(anchor, id)` (`UUID(Hash64(anchor, id))`, the prefab rule), references remapped by the instantiator's remapper (moved to `Scene/Private/EntityRefRemapper.h` as `Utils::EntityRefRemapper` and `Utils::EntityIdMap`, header-only, no change of behaviour), each `PrefabLink.InstanceRoot` mapped by the placement, each island root's `Parent` set to the anchor (appended after the anchor's own children, in root order, local transforms as written) with `SubSceneRootTag`.
- Checked before any entity is made: the anchor (InvalidArgument), the cap (InvalidState, `PlaySession::CheckEntityCapacity`'s two rules over `MaxEntities`), a derived id already used (InvalidState). A creation failure after that (none is reachable for a document the strict read accepted) destroys what was made and returns the error.
- **Departure (where the State is written):** a successful placement also disables the anchor's `Proxy` (when it names an entity that neither is the anchor nor holds it) and sets `State` Loaded, so M51's bake copy holds the world as play shows it with the island loaded; a failure changes nothing, and the session writes `Failed`. `UnloadSubScene(scene, anchor)` destroys every root `CollectSubSceneRoots` finds (canonical order; one a script moved below another root goes with it), enables the Proxy and sets Unloaded.
- The settings rule (3D) is `GetSubSceneSettingRule(component, value) -> SubSceneSettingRule {Kept, LeftOut, Demoted}`, shared by the placement and validation: LeftOut for a `UniquePerScene` component, `SubScene`, and a `Water` whose `Shape` is `Ocean` (or absent); Demoted for a `Camera` whose `Primary` is true and an `AudioListener` whose `Primary` is true or absent (its default).

**The session** (`Session/PlaySession.{h,cpp}`):
- `PlaySessionPhase::SubScenes` between `UiInput` and `StartFlush` (31 phases), named "SubScenes", entered only while the world is not paused (as `NativeStep`).
- `SubSceneSystem` (Scene/SubScenes.h) runs it, one per scene: `Request`, `Step`, `PlaceStartIslands`, `CountLoaded`, `CountPlacedEntities`. Its preparations (`std::map<UUID, Prepared>`) are outside the scene and the hash. A preparation is keyed by the anchor and its `Scene` handle, so a changed `Scene` while Preparing prepares again; one of an anchor no longer Preparing or gone is dropped at the phase's end.
- Request rules (3C, with the case the ADR left open decided): a load of Unloaded or Failed sets Preparing and `ActivationTick = W + ActivationDelayTicks` (InvalidState past `UInt32`); **a load while Unloading cancels the unload (Loaded, the island kept)**; a load of Preparing or Loaded changes nothing; an unload of Loaded sets Unloading, of Preparing cancels to Unloaded; of Unloaded, Unloading or Failed nothing.
- The phase over the effectively enabled anchors in canonical order (`CollectCanonical<SubSceneComponent>`, every anchor counted in `EntitiesVisited`): Distance's requests (an Unloaded anchor within `LoadDistance`; a Loaded or Preparing one beyond `UnloadDistance`, double-precision squared distances of the world matrices), each request's first preparation (the specification's `SubSceneDocuments` entry, else `AssetManager::Load` and `SceneData::Document`, then the read; a null `Scene`, a non-scene asset and a read error set Failed), the unloads, then the activations whose `ActivationTick` has come. A failure is logged once at Error ("The SubScene anchor '<path>' failed to load its island: ..."); a Failed Distance anchor stays Failed (Distance loads only an Unloaded anchor, so a broken island is not retried every tick) until a script's `Load` retries it. Events come out in canonical order of their anchors.
- In Play the placed entities get `InterpolationResetTag` and their `OnCreate` (`ScriptEngine::NotifyCreated`; a failure there is a session error of "SubScene:Load"); the start flush gives them bodies and `OnStart`; at its end `ScriptEngine::NotifySubScene(anchor, loaded)` delivers `OnSubSceneLoaded` or `OnSubSceneUnloaded`. In Simulate the events are dropped and the bodies come at `PhysicsPreStep`.
- **Departure (the start islands' place):** they are placed after the start document passed its checks (the cap and the native canonicalization, `PlaySession.cpp`'s `Prepare`), not before the entity-count check: every placement checks the cap itself, and an island keeps its file's native components as a later placement does. Their events wait for the startup flush: `StartScripts` delivers them after `StartPending`, before its `FlushDestroyed`. A transition places the candidate's start islands in `PrepareSceneTransition` (a new `SubSceneSystem`), and `ConsumeRequests` swaps it in with the scene, so a pending request goes with the old scene.
- `PlaySessionSpecification::SubSceneDocuments` (`std::map<AssetHandle, Ref<const Json>>`, after `Native`), copied into the session. **Addition:** `PlaySession::GetSubScenes() const`, which `SessionStatistics` reads.

**Scripts:**
- `IScriptHost::RequestSubScene(UUID anchor, bool load)` after `GetMusic` (default Unsupported); the session forwards it at `WorldTick`.
- `Scripting/Bindings/SubScenes.cpp`: `SubScene:Load()` and `SubScene:Unload()`, mutating, the receiver a SubScene of a live entity; `RegisterSubScenes` after `RegisterWater`.
- `OnSubSceneLoaded` and `OnSubSceneUnloaded` (`(self) -> ()`) after `OnJointBreak` in the Behaviour list and the reserved names (30). `ScriptEngine::NotifySubScene` delivers as `OnPhysicsJointBreak` does (a held `Detail::HeldSubSceneEvent` for an unstarted instance).
- `ScriptPerformanceStats` +`SubScenesLoaded` (anchors whose State is Loaded) and `SubSceneEntities` (the entities their placements created, counted at each placement; a script's later destruction of an island entity does not lower it), filled by `SessionStatistics` and returned by `Application.GetStats` (35 members).

**Validation** (`Scene/SubSceneValidation.{h,cpp}`; `CheckSubScenes` after `CheckWater`; the three codes after `PHYSICS_BUOYANCY_INVALID`, 88; fixtures `SUBSCENE_INVALID`, `SUBSCENE_NESTED` (the world naming itself), `SUBSCENE_SETTINGS_IGNORED` (an island with a primary camera and a Fog)):
- `SUBSCENE_INVALID` on the anchor, one finding a field: `Scene` null, a Distance anchor whose `Source` names no live entity, a `Proxy` that is the anchor or an ancestor.
- **Choice (the project pass):** each checked scene's anchors name their islands; each island is checked once per naming scene (the open tab holding its file, the scene itself when it names itself, else a Repair copy of its file) by `FindSubSceneIslandIssues`, and `SUBSCENE_NESTED` (Error, on each SubScene) and `SUBSCENE_SETTINGS_IGNORED` (Warning, one finding per left-out or demoted component, field `Primary` for a demotion) are reported in the island's file on the island's entity, their subject the naming scene's file. A world validated with the scene scope reports its islands' findings too; an island validated alone reports none.

**Fuzz seeds:** the `SceneSerializer` fuzz case places each mutated document that loads under an anchor and checks it is placed whole or not at all; `Tests/Data/Scenes/AllComponents.scene`'s `World` gains a `SubScene` (null `Scene`, so its dependencies are unchanged); the `Bindings` fuzz corpus gains `SubScene:Load`, `:Unload`, a wrong receiver for each and writes of the two read-only fields, on a disabled anchor (no phase prepares it).

**Files beyond decision 8's list:** `Scene/ComponentAccess.{h,cpp}` and `ComponentAccessTests.cpp`, `Scripting/Private/ScriptEngineState.h`, `PlaySessionTests.cpp`, `PlaySession2DTests.cpp`, `ScriptProxyTests.cpp`, `ScriptInstanceLifecycleTests.cpp` and `ScriptApiRegistryTests.cpp`, entered in phase 9's ledger as M50's alone by the lead's amendment on main (`f7a2edc3`).

**Tests changed as decision 3C records:** the phase-order cases ("PlaySession: step order matches the documented sequence", "PlaySession: Simulate mode skips the script and audio phases", "PlaySession: UiInput follows ApplyInput and UiEvents follows StartFlush, and Simulate drops the UI events", "PlaySession: SpriteAnimation runs before the transform update and the 2D phases after the 3D post-step, in Simulate too") take `SubScenes` after `UiInput` (a fixed step is 21 phases), "PlaySessionPhase: every phase has its enumerator name" its name, the callback count 30 and `BuiltinComponents` 74; "ScriptProxy: every read member reads an entity pending destruction and every write refuses it" classifies `SubScene.Load` and `.Unload` as writes; the coverage scenarios run `Test::RunSubSceneCoverage` (Session/PlaySessionSubScenesTests.cpp) in each mode.

**Runs:** Debug build; the Debug unit suite unfiltered (`--parallel 4`), then the cases it found and the cases changed since, alone; the fixture generator's `--check`; `GenerateDocs.py --config Debug` then `--check`; `Format.py --check`; `Lint.py`.

**The lead's review of W50.1 and its fixes** (`e709cbe3`, W50.1's commit with its message amended: the trailer and the Co-Authored-By line; the review `bin/Reviews/P9/M50-W1-review.md`: 0 blocker, 1 major, 5 minor, 4 nit, each fixed in this pass):
1. **(major) Every member goes at the unload.** The placement tags every placed entity `SubSceneMemberTag {UUID Anchor; bool Root}` (`RuntimeComponents.h`; the ledger's `SubSceneRootTag` renamed, since it now marks every member). The unload (3C step 3, `UnloadSubScene`) first moves each non-member entity whose parent is a member to the world's root, keeping its world transform, in canonical order (a world entity never dies with an island: the player on an island's raft, a world object a script parented there), then destroys the roots in canonical order and every member not yet pending, so a member a script moved out of its root no longer survives with its derived id and blocks every later load. To keep an island's entity a script instantiates a copy (`sub-scenes.md`, W50.3). Cases "SubScenes: an unload destroys an island entity a script moved out of its root, and the reload places every id" (it fails without the fix) and "SubScenes: a world entity parented under an island entity survives the unload at its world transform".
2. **(minor)** `Step`'s unload and activation loops pass by an anchor an earlier unload of the phase destroyed. Case "SubScenes: an anchor inside an island that unloads in the same tick is passed by".
3. **(minor, tests)** A transition's start island delivers `OnSubSceneLoaded` after the island's `OnStart` (asserted after `Scene.Reload` and `Scene.Load`, the second world's anchor traced); "SubScenes: a disabled anchor's request waits until the anchor is enabled"; `SubSceneBindings:` asserts the Unsupported refusal of a host without a session.
4. **(minor, ledger)** The start islands' place (after the start document's checks, each placement checking the cap; a transition's after its checks) is the ledger's since the lead's amendment `53980838`.
5. **(minor)** W50.1's commit message amended (`e709cbe3`, the tree unchanged).
6. **(minor)** The validation fixtures' generated `README.md` gains the special case its generator's comment states.
7. **(nit, ledger)** `Session/SessionStatistics.h` is in the stats row (`53980838`).
8. **(nit)** `PlaySession.h`'s phase paragraph re-wrapped.
9. **(nit)** `SubScenes.h` states the Proxy's exception (the anchor or an ancestor).
10. **(nit)** The `SubSceneBindings:` and `ScriptEngine:` cases moved to `Tests/Source/Engine/Scripting/Bindings/SubScenesTests.cpp` (the Scripting suite) with `Test::RunSubSceneCoverage`; the shared world is `Tests/Source/Support/SubSceneTestWorld.h`.

**The lead's decisions on the review's follow-ups, made here:**
- **A document's anchors start Unloaded:** `PlaceStartIslands` resets every anchor's `State` and `ActivationTick` to their defaults before it places the start islands (the session's start, a transition), as they are runtime state; an island's own anchors are left out by its placement. Case "SubScenes: every anchor of a document starts Unloaded, whatever the document holds".
- **A Failed Distance anchor retries** (a change of W50.1's choice): it returns to Unloaded once its Source is beyond `UnloadDistance`, so leaving and coming back retries it without a script; within `UnloadDistance` it stays Failed, so a broken island is not retried every tick. Case "SubScenes: a Failed Distance anchor retries once its Source has left and come back".
- **The Proxy's state is restored** at the unload: `SubScenePlacement::ProxyWasActive` (the Proxy's own active state before the placement) is kept by the session's `SubSceneSystem` per anchor (runtime only), and `UnloadSubScene(scene, anchor, proxyActive)` sets it back (enabled by default, M51's bake has no unload). Case "SubScenes: the unload restores the proxy's own state from before the load".

## The W50.2 record

W50.2, the editor, automation and export, in two checkpoint commits: the session's editor side (this part) and the world context (the part after it).

**Play and recording** (`EditorCore/Play/EditorPlayController.cpp`):
- `PrepareSession` fills `PlaySessionSpecification::SubSceneDocuments` with the canonical document (`SceneSerializer::ToJson`) of every open tab whose saved scene asset a `SubScene` of the played document names (`FindSubSceneAssets`, `Scene/SubScenes.h`: each entity's `Components.SubScene.Scene`, once each, in document order), keyed by that asset's handle (the registry's record of the tab's path). So Play, Simulate and `play.start` place an open island with its unsaved edits; every other island loads from its asset. A tab never saved names no asset and is not used.
- `StartRecording` reads the recorded scene's file and refuses, InvalidState naming the island's path, while an open tab of an island it names has unsaved changes (the replay loads every island from its file), with the hint to save it; a saved open island records. A recording's islands still come from the open tabs, whose documents then equal their files.

**Automation** (no new method: 128 methods, 86 tools):
- `play.state` appends `subScenes` after `locale` (20 fields): `[{anchor, path, scene, state, activationTick}]` (`PlaySubSceneSummary`), the anchors in canonical order; `anchor` the id's 16 hex digits, `path` the entity path, `scene` the island's asset reference path (the handle's hex when the manager has none, empty for a null `Scene`), `state` the `SubSceneState` name; empty in Edit.
- `stats.get` appends `subScenesLoaded` and `subSceneEntities` after `staticCellRebuilds` (23 fields), `SessionStatistics`' members; 0 without a session.
- `viewport.setOptions` and its result append `worldContext` (`EditorViewportOptions::WorldContext`, a project path): absent unchanged, `""` off, otherwise a registered Scene asset of the project (`InvalidArgument` at `/worldContext`, nothing changed). The scene view's Overlays popup gains a "World context" combo of "None" and the project's scenes (a closed popup in every editor-UI golden).

**Export** (`EditorCore/Export/Exporter.cpp`): the scenes the strict step loads (§14.2 step 1: the start scene, the build scenes and a testing export's suite scenes) gain the islands their `SubScene`s name, one level, each that the registry knows as a Scene; a failure is named "the sub-scene '<path>' does not load strictly". A missing or excluded island stays `ASSET_MISSING`'s and `CheckReferences`'.

**Tests:** "EditorPlayController: Play loads an open island with its unsaved edits" (with `play.state`'s `subScenes` and `stats.get`'s counters), "EditorPlayController: a recording refuses an open island with unsaved changes", "Exporter: a build scene's sub-scenes load strictly", "ViewportMethods: setOptions sets the world context to a project scene and refuses any other path".

**The validator cases moved:** W50.1's three `ProjectValidator: SUBSCENE_*` cases moved, unchanged, from `ProjectValidatorTests.cpp` to `Tests/Source/EditorCore/Project/ProjectValidatorSubSceneTests.cpp` (M50's alone), at the lead's request: `ProjectValidatorTests.cpp` is at MSVC's section limit and the landing's merge of three branches' cases would fail with C1128. `ProjectValidatorTests.cpp` keeps only the ledger's code count and order lines.

## Before milestone completion

- [x] W50.1 committed; [x] the lead's review pass taken and every finding fixed.
- [ ] W50.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W50.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: in phase 9's batch in the ledger's train order, the merge review's findings fixed, FeatureTest regenerated, every golden byte-identical against main's build, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture (§5.6 amended), the Roadmap, the skills, the Backlog (§2, §6, the one-scene row closed but for M65, the four M43 rows decided) and the generated references describe what landed.
- [ ] S06's "How the game will check it" mapped to the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above.
