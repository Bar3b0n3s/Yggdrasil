# 0068 — M49 Scatter

- **Status:** accepted, the milestone's plan and record, in phase 9 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M49's builder amends this record on `milestone/m49` as each wave lands, in "The W49.1 record" to "The W49.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-11-26.
- **Decided by:**
  - the product owner: the program, M49's design default and its gate (ADR 0060 decisions 4 and 7, M49's row amended 2026-11-26 for the per-model draw distance), the cut of run-time foliage edits and impostors (the owner's answer 6) and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's open choices (decision 4) and the reservation needs;
  - recorded by the lead.
- **Base:** main `998121a2`, engine 0.9.0, with phase 9's setup (`Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md`) to land before the fork. Every value this record calls today's was read from the code and data at `998121a2`. Line numbers are at `998121a2`; the setup and phase 9's documents commit move some, and the builder re-reads its regions on the fork base.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 2, 10, 11, 12 and 17; ADR 0051;
  - ADR 0060 decisions 1, 2, 4, 6, 7, 8 and 9, and its owner's answers 6 and 8; ADR 0061 (M43's static set, which M49 draws through); ADR 0064 (M46's levels, `RenderDistance` and wind); ADR 0067 (the setup: items 2, 6, 7 and 8 touch M49);
  - ADR 0037 decisions 20 to 23 (terrains, `terrain.edit`); ADR 0032 decision 23 (a tilemap's palette identified by position); ADR 0045 decision 6 (the navigation bake input);
  - Architecture §5.3, §6, §6.8, §7.4, §8.2, §8.3, §8.14, §9.2, §13.5, §13.7 and §15.
- **Brief:** Skerries' S04 (`Projects/Skerries/Design/EngineTasks/S04-VegetationAndDrawDistance.md`), item 2 (the scatter), and its "Checked on engine 0.9.0" finding "A draw distance belongs to a model, but is set per renderer" (`S04:74-78`). Items 1 and 3 were M46's.
- **Research:** `bin/Reviews/P8/research/scale.md`, "S04" (design D, sizes, risks) and "Across the group". Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** Tens of thousands of grass clumps and a few thousand trees and rocks per island, placed by density per terrain layer or a painted map, with slope and height limits and seeded rotation and scale, drawn instanced without an entity each, culled per cell and faded with distance, painted and erased through a `terrain.edit`-like method and in the editor, with optional static colliders for trees and rocks (`S04:34-38`). Its check: Landfall with about 20,000 grass, 2,000 trees and 4,000 rocks within the frame budget, `stats.get` showing the scatter, the cartographer colliding with scatter trunks in a replay that verifies (`S04:44-48`).
- **The game today** (`S04:50-78`): the flora is 2,452 prefab instances in the world scene; its draw distances are 1,904 `RenderDistance` components, one per instance, written by a script that walks the live scene, because a generator's ops cannot name each instance's mesh child.
- **What the engine has today** (each fact checked at `998121a2`):
  - **Assets.** `AssetType` ends with `NavMesh` = 19 (`Engine/Source/Engine/Asset/AssetType.h:53`, `:82`, `:111`). The closest model is the heightfield: a binary source (`"EHFD"`, version, payload) that its importer cooks unchanged and `terrain.edit` rewrites with one undo step (`Asset/HeightfieldData.h:16-22`, `:70-90`; `Editor/Source/EditorCore/Terrain/TerrainEditing.h:16-46`). A tilemap identifies its palette by position (`Asset/TilemapData.h:43-44`). 53 fuzz targets (`Tests/Data/Fuzz/Targets.json`); `FuzzTests.cpp`'s required list (`Tests/Source/Support/FuzzTests.cpp:235-240`) is unsorted, a Backlog §3 row that waits for M49's reader (`Docs/Backlog.md:184`).
  - **Terrains.** Four splat layers in an RGBA8 data texture (`Scene/Components/TerrainComponent.h:16`, `:36-41`); `SampleTerrainHeight` and `SampleTerrainNormal` (`Asset/TerrainGeometry.h:44`, `:49`); the stroke rule and splat-map creation of `terrain.edit` (`TerrainEditing.h:21-39`; the splat map `:31-39`), an MCP tool with the scene target (`EditorCore/Automation/TerrainMethods.h:88-93`). "The islands are terrains first" (`S05:22`).
  - **M43's static path.** Cells of `MeshDrawItem`s, 32 m loose XZ squares (`Renderer/RenderStaticSet.h:21`, `:29-60`), filled by the scene's `RenderStaticCache` from static entities only (`Scene/RenderStaticCache.h:17-28`). The renderer prepares each cell object once (`Renderer/SceneRendererStatic.cpp:114-204`, `:206`), keeps its records GPU-resident (`GpuResourceCache.h:299`), and every mesh view, shadow face, mirror and pick reads `frame.StaticCells` (`SceneRenderer.cpp:937`, `:1553`, `:1980`); captures keep the set (`ProbeCapture.cpp:366`); static pick ids resolve against a cell's `PickTable` (`RenderStaticSet.h:23-27`); the selection copies the selected static items' records (`SceneRenderer.cpp:2045-2046`, `SelectionPass.cpp:237-247`).
  - **M46 in the static path.** Each item's levels, fade and `CullDistance` are chosen per view, and a cell wholly beyond its items' `CullDistance` is culled first (`SceneRendererStatic.cpp:282-291`, `:534-541`, `:591-592`; ADR 0064's W46.4 record). `RenderDistance.CullDistance` 0 means "only `FarClip` culls" (`Scene/Components/RenderDistanceComponent.h:14-15`; `Renderer/MeshLod.cpp:31`). `GltfImporter` is version 4 with M46's level settings (`AssetPipeline/Importers/GltfImporter.h:52-63`, `:235`); the cooked mesh is version 3 (`Asset/MeshData.h:188`, layout `:248-266`).
  - **Extraction never touches assets** (`Renderer/RenderSnapshot.h:348-349`); the renderer's cache already mirrors a CPU asset for terrains (`GpuResourceCache::GetHeightfield`, `GpuResourceCache.h:279`).
  - **Physics.** Bodies come from the composition's plans of components (`Scene/PhysicsComposition.h:77-127`), one per (owner, origin) (`Scene/Private/PhysicsSystemState.h:362`); a compound's sub-shape user data name its colliders (`Physics/PhysicsShape.h:19-24`); at most 16,384 bodies (`Physics/PhysicsTypes.h:163`); the state hash appends each body by canonical owner, then M37's joint part and M44's vehicle part (`Scene/PhysicsSystem.cpp:2793-2852`); a hit names a collider entity and its body's owner (`Scene/PhysicsSystem.h:459-469`).
  - **Navigation.** The bake input reads the composition's static bodies (`Scene/NavigationBakeInput.cpp:341-369`), version 1 (`NavigationBakeInput.h:54`).
  - **Counts.** 73 components in 20 categories (`BuiltinComponents.h:151`; `BuiltinComponentsTests.cpp:50`), 85 validation codes (`EditorCore/Project/ProjectValidator.cpp:121-254`), 128 methods (`Docs/Architecture.md:1953`), 86 MCP tools (`Tools/MCP/catalog.json`), 43 view-summary fields (`Automation/Methods/StatsMethods.h:40-107`), 33 readout members (`Scripting/ScriptPerformanceStats.h:15-72`), 64 goldens, 11 perf budgets (`Scripts/Lib/perf.py:58-61`), 118 FeatureTest scaffolds with the highest IdSeed 4502 (`Projects/FeatureTest/Scaffold/Scaffolds.json`).
- **Corrections to the brief** (to the Skerries session through the product owner at phase 9's end; ADR 0060 decision 9):
  - **Entity cap.** 65,536 is the default of `Simulation.MaxEntities`, not a limit (ADR 0060 decision 9).
  - **Where the scatter's data lives.** The `Foliage` component holds the layers (mesh, materials, shadows, draw distance, collider and placement rules), and the `.foliage` asset holds only the instances: a terrain's layers are on its component and its samples in its heightfield.
  - **"A painted density map".** The density per terrain layer reads the terrain's splat map, which `terrain.edit`'s Paint already paints; the brush places and erases instances directly. There is no separate density texture.
  - **Colliders "in the physics state".** One static compound body per Foliage, layer-independent 32 m cell holding colliders; in the state hash through a foliage part. A hit, a contact or a character's ground names the Foliage's entity (the terrain's), not an instance.
  - **Culling and fading.** The scatter draws through M43's static path, so it is culled per 32 m cell and per instance, chooses M46's levels per instance and fades out across `FadeWidth` before its `CullDistance`.
  - **The per-model draw distance.** A glTF import setting `CullDistance` (`GltfImporter` 5) carried by the cooked mesh (version 4): every renderer without its own `RenderDistance.CullDistance`, and every foliage layer without its own, takes it, so the 1,904 components can go.
  - **What stays an entity.** Plants a player cuts, picks or shakes (no run-time foliage edits; the owner's answer 6), and anything a script must address.

## Decisions

### 1. Scope

S04's item 2 and the 0.9.0 per-model draw distance, as one milestone M49 in phase 9 (ADR 0060 decision 2, M49's row amended 2026-11-26). It delivers:
- the `.foliage` instances asset (`AssetType` 20, a fuzzed reader) and the `Foliage` component on a terrain;
- placement and editing: one placement function that M54 extends to Terrain 2's layers, `foliage.edit` and the editor's brush;
- drawing through M43's static path, with M46's levels, fade and wind, in every mesh view;
- one static compound body per populated cell, hits and characters against it, and the navigation bake's obstacles;
- the per-model draw distance;
- validation, stats, perf metrics, a golden and FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing):
- run-time foliage edits (cutting, picking, shaking; ADR 0060 decision 1 and the owner's answer 6) and a hit's instance index (`RaycastHit.Instance`);
- a separate density texture; scatter over meshes or other non-terrain surfaces; a layer of several meshes; per-instance tint;
- a compact foliage record with pipelines of its own (until memory is measured, decision 3K); GPU culling (ADR 0028 decision 2's cut);
- a display-quality density scale; collision surfaces per layer (M36's `ColliderSurface`);
- foliage in the selection outline, the wireframe overlay, the collider overlay, `scene.raycast`, `entity.bounds` and `viewport.frame`;
- a `RenderDistance` that covers its subtree (the import setting serves instead, decision 4).

**Accepted at landing** (§6):
- A Foliage whose entity moves rebuilds its cells and moves its bodies each frame and tick it moves, without motion vectors.
- Picking an instance selects the Foliage's entity, and the selection outline draws no instance.
- A layer's instances are identified by its position in `Layers`: reordering or removing layers reassigns or drops their instances (the tilemap palette's rule).
- Placement is edit-time only: a resculpt leaves instances where they were until `Snap` (`FOLIAGE_OFF_TERRAIN` warns).
- One `Friction`, `Restitution` and `CollisionLayer` per Foliage; a Foliage's bodies fit `MaxBodies` all or none.
- `RenderDistance.CullDistance` 0 takes the mesh's draw distance; a renderer that must outdraw its model sets a larger value.

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 9 | M49 | Scatter | S04 item 2 and its per-model draw distance | fourth in phase 9's fixed train order (M53, M50, M51, M49, M52; ADR 0060's phase 9 ledger), after M53, M50 and M51, before M52; owns `ShadowPass`, Prepare, the static path and the snapshot for the phase | the batch's `CI.py --require-clang-cl` | ~8 (W49.1 ~3, W49.2 ~3.5, W49.3 ~1.5), +0.5 at risk |

The program's ~7.5 plus ~0.5 for the per-model draw distance (ADR 0060 decision 4, amended). One builder, on `milestone/m49` in `D:/Engine/.claude/worktrees/m49` from main after the setup, works the waves in order:
- **W49.1, data and editing (CPU; Asset, AssetPipeline, Scene, EditorCore, Editor):**
  - `AssetType::Foliage`, `FoliageData` with its source, cooked payload and fuzz target, `FoliageImporter`, `MakeFoliageFixtures.py`;
  - the `Foliage` component, `FoliageLayer` and `FoliageCollider`; `FoliagePlacement` and `FoliageEditing`; `foliage.edit`, `asset.create {type: Foliage}`; the editor's `FoliageBrush` and the inspector's Fill and Clear;
  - the per-model draw distance's data half: `GltfImporter` 5's `CullDistance`, cooked mesh 4;
  - `FOLIAGE_INVALID`, `FOLIAGE_OFF_TERRAIN` and their fixtures; the unit cases.

  Its first checkpoint fixes, M34's way, what a contract would freeze: the component's and the layer's fields, the `.foliage` layout, `FoliageItem`, the import setting and `foliage.edit`'s wire format.
- **W49.2, drawing and physics (two halves, each its own review, as W43.2):**
  - **The GPU half:** `RenderSnapshot::Foliage` and its extraction; `GpuResourceCache`'s foliage mirror and `Renderer/RenderFoliage.{h,cpp}`; the cells in the frame's static set; the per-model distance's resolution; the selection's skip; the counters; device loss; the gpu cases; a filtered golden run proving every existing golden byte-identical.
  - **The CPU half:** foliage bodies (`Scene/PhysicsSystemFoliage.cpp`), the hash part, hits, characters, reloads and the body limit; the navigation bake input.
- **W49.3, coverage, tools and documents:** `stats.get`, the Stats panel and the readout; Perf.py's metrics; FeatureTest's three scaffolds, the golden, the Python cases; Architecture, the Backlog, the skills and the generated references.

### 3. Design defaults: M49 Scatter

**What M49 adds:** an `AssetType`, a source format and its importer; a component, a registry struct and two registry enums; an import setting and a cooked mesh version; a `RenderSnapshot` member and two item types; a physics body origin and a hash part; two validation codes; an automation method and MCP tool; stats fields, readout members and a Stats panel row; a golden, two perf metrics, a fuzz target and three FeatureTest scaffolds.

**What it does not add:** a namespace, a function, a proxy method, a callback, an `IScriptHost` member, a settings section or field, a `PlaySessionPhase`, a render stage, pass, pipeline or program, a draw flag, a `ViewConstants`, `DrawConstants` or `InstanceRecord` word, a module or a vendored library. It touches neither `Scene/Scene.{h,cpp}` nor `Session/PlaySession.{h,cpp}` (M50's in phase 9) nor `Scene/RenderStaticCache.{h,cpp}`.

**A. The instances asset (`AssetType::Foliage` = 20, `Asset/FoliageData.{h,cpp}`, format version 1).**
- **Source** `<name>.foliage`: the 8-byte header (`"EFOL"`, uint32 version 1, little-endian), then the payload; `FoliageImporter` (version 1, `.foliage`, main type Foliage, no settings, no dependencies) cooks it unchanged after its `CookedHeader`. Its row joins `Asset/SourceFormats.cpp` (between Environment's and Font's rows).
- **Payload:** uint32 `LayerCount` (at most `MaxFoliageLayers` = 16); per layer uint32 `Count` and `Count` instances of 24 bytes: f32 × 3 `Position` (the terrain's local space, the instance's base), int16 × 4 `Rotation` (a unit quaternion as snorm, w ≥ 0), f32 `Scale` (in (0, 100]). At most `MaxFoliageInstances` = 262,144 in all.
- **Canonical:** each layer's instances sorted by their 32 m cell (`StaticCellSize`, local x then z) and then by position (x, z, y bits), so equal instance sets write equal bytes, and a stroke through `foliage.edit` is byte-identical to the editor's. The reader refuses an unsorted layer, a non-finite or out-of-range value, counts past the limits and trailing bytes, checking sizes before it allocates (fuzzed: "FoliageData: 10,000 seeded mutations of a payload and of a source file never crash"). The asset references nothing.
- **Made by** `asset.create {type: Foliage}` (an empty set, no values, as a Heightfield) and by `foliage.edit`'s first edit (C).

**B. The `Foliage` component, version 1, category Terrain after `TerrainCollider`** (`BuiltinComponents.h:126`; mid-list, as M43's `Static` and M45's `Sky`), in `Registration/TerrainRegistration.cpp`. Requires `Terrain` (so a Foliage without one is `COMPONENT_MISSING_REQUIREMENT`). Serialized, script-visible, editor-visible. Fields:
- `Instances`: `TypedAssetHandle<AssetType::Foliage>`; null draws and collides nothing.
- `Layers`: at most 16 `FoliageLayer`s (a registry struct), each drawing layer *k* of the instances.
- `CollisionLayer` ("Default", a project physics layer), `Friction` (0.5, as `RigidBody`'s range) and `Restitution` (0, [0, 1]) for every foliage body of the entity (`TerrainCollider`'s precedent).

`FoliageLayer`:
- **Look:** `Mesh` (null: the layer draws and collides nothing); `Materials` (one per submesh, null slots the mesh's defaults); `CastShadows` (true); `ReceiveShadows` (true).
- **Distance** (`RenderDistance`'s four, with its ranges): `CullDistance` (0: the mesh's own draw distance, D), `LodBias` (1), `ShadowLodOffset` (1), `FadeWidth` (0.1).
- **Collider:** `Collider`, registry enum `FoliageCollider` {`None` (default), `Capsule`, `Box`, `Mesh`}; `ColliderRadius` (0.25 m) and `ColliderHeight` (2 m, the capsule's total) for Capsule; `ColliderHalfExtents` (0.5 m each) for Box; `ColliderOffset` ((0, 1, 0) m, the shape's centre above the base). `Mesh` takes the layer mesh's level 0 triangles (static, so non-convex is valid). Every size scales with the instance.
- **Placement** (read only by `foliage.edit`): `Spacing` (2 m, [0.05, 100]: the jitter grid's step, so at most one instance per grid cell); `LayerDensities` (per terrain layer, [0, 1], default [1]; at most `MaxTerrainLayers` entries, missing ones 0, so M54's eight layers need no format change); `MinSlope` 0° and `MaxSlope` 90°; `MinHeight` 0 m and `MaxHeight` 100,000 m above the terrain's origin; `MinScale` 1 and `MaxScale` 1; `RandomYaw` (true); `AlignToNormal` (0, [0, 1]); `SinkDepth` (0 m, [−10, 10]); `Seed` (uint32, 0).

**C. Placement and editing (editor only; `EditorCore/Foliage/`).**
- **`FoliagePlacement.{h,cpp}`**, pure, IEEE-exact with DetMath for the yaw and the tilt:
  - `SampleFoliageTerrain(const FoliageTerrainInputs&, glm::vec2 local)`: the height and normal (`TerrainGeometry.h:44`, `:49`) and the layer weights, the splat texels bilinearly sampled and normalized as the terrain shader does (all zero: layer 0). **The one function M54 extends:** `FoliageTerrainInputs` holds the heightfield, the extent and the splat images, so Terrain 2's second map is one more image and four more weights.
  - The density at a point: `clamp(Σₖ wₖ × LayerDensities[k], 0, 1)`, zero outside the slope and height bounds.
  - Grid cell (i, j) of `Spacing` holds one candidate, jittered by an XXH64 of (`Seed`, layer, i, j); the same hash keeps it below density × `Strength` and draws its yaw, scale and tilt. Position y is the surface less `SinkDepth`.
- **Tools** (registry enum `FoliageTool`): `Fill` (every grid cell of the terrain), `Paint` (the grid cells inside the dabs, skipping a cell that already holds one of the layer's instances, so painting twice adds nothing), `Place` (one instance at each point, rotation and scale from the hash of the point's bits), `Erase` (the layer's instances inside the dabs whose own hash is below `Strength`), `Snap` (inside the dabs, or every instance without points: height and tilt from the surface), `Clear` (every instance of the layer).
- **`FoliageEditing.{h,cpp}`:** `EditFoliage(EditorContext&, OpenSceneId, UUID, const FoliageStroke&)`, `terrain.edit`'s model: rewrites the `.foliage` source and reimports; one undo step ("Paint Foliage" and so on) restores the bytes and reimports. A Foliage without `Instances` gets one at its first edit: `<heightfield's folder>/<heightfield's stem>.<entity id>.foliage` (the first free `-<n>` after it), assigned in the same step, as the splat map is (`TerrainEditing.h:31-39`). Edit scenes only.
- **`foliage.edit {entity, tool, layer, points?, radius?, strength?}`** (`EditorCore/Automation/FoliageMethods.{h,cpp}`): points in world space taken to the terrain's local XZ, 1 to 4,096, required for Paint, Place and Erase, optional for Snap, refused for Fill and Clear; `radius` 4 m, (0, 1000]; `strength` 1, [0, 1]. Result `{entity, path, createdInstances, added, removed, moved, instances}`. Mutating, no dry run, not a batch op, the scene target (`SceneRelation::Target`), an MCP tool (`foliage_edit`), not in the Runtime. Errors as `terrain.edit`'s, located: NotFound, InvalidArgument (no Foliage, a layer out of range or without a mesh, a limit), InvalidState (the play scene), Io and ImportFailed (the source restored).

**D. The per-model draw distance.**
- **`GltfImporter` version 5:** a setting `CullDistance` (m, 0, [0, 100000]) after M46's `Wind`, given to every mesh the file imports; a `.meta` without it reads 0; FeatureTest's 16 glTF `.meta`s are rewritten by `Scaffold.py` (`ImporterVersion` 5 and `CullDistance` 0, the canonical form, `Asset/AssetMetadata.h:22-26`), as M46's were (ADR 0064's W46.1 record).
- **Cooked mesh version 4:** an f32 `CullDistance` after `LodCount`; no reader keeps 3 (M23's rule: every cooked mesh rebuilds). `GpuMesh` gains it.
- **The rule** (`Renderer/MeshLod.{h,cpp}`, one function `ResolveMeshDrawDistance`): an item's or a layer's `CullDistance` above 0 wins; 0 takes the mesh's; 0 on both means only `FarClip` culls. Called where a distance meets its mesh: `PrepareViewDraws` (`SceneRenderer.cpp:984`), the static cell's preparation (`SceneRendererStatic.cpp:282-291`, so the cell's largest distance and the casters' use it), the casters (`ShadowPass.cpp:260`, `:662`) and the selection (`SelectionPass.cpp:258`). A reimport re-prepares the cells through M43's mirror-version check. `RenderDistance`'s description changes, not its fields.

**E. Extraction and the snapshot** (`RenderSnapshot.h`, frozen; `Scene/RenderExtraction.{h,cpp}`).
- `FoliageLayerItem {AssetHandle Mesh; std::vector<AssetHandle> Materials; bool CastShadows; bool ReceiveShadows; MeshDrawDistance Distance}` and `FoliageItem {UUID Entity; AssetHandle Instances; glm::mat4 World; std::vector<FoliageLayerItem> Layers}` after `WaterItem` (`RenderSnapshot.h:918`); `std::pmr::vector<FoliageItem> Foliage` after `Waters` (`:1045`), the header paragraph (`:56`) naming it.
- Extracted by a component view after M46's Wind (`RenderExtraction.cpp:1117-1120`): every effectively enabled Foliage with `Instances`, in canonical order, at its rendered world matrix. No dense pick id: its instances take static ids.
- **The `LayerMask` rule (ADR 0060 decision 2), written for either order:**
  - *If the order were swapped (M52 first):* M49 adds `FoliageItem::LayerMask`, filled for the Foliage's entity by M52's `ResolveRenderLayerMask`, and sets it on its cells' items and on each foliage cell's `LayerMask` (M52's member of `RenderStaticCell`), so M52's cell, item and caster tests cull the scatter for a view that excludes it.
  - **M49 first (phase 9's train order):** at its merge M52 adds `FoliageItem::LayerMask` in `RenderSnapshot.h`, fills it from the Foliage's entity by `ResolveRenderLayerMask` in M49's extraction call (lazily, only in a scene that holds a `RenderLayer`) and sets every foliage `MeshDrawItem`'s and foliage cell's `LayerMask` in M49's cell expansion (`Renderer/RenderFoliage.cpp`, F), so M52's filter covers the scatter through the cells.
  - The case is M52's, at its merge: "Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances" (gpu).

**F. Drawing through the static path.**
- **The mirror** (`GpuResourceCache`, §8.14's third place, beside `GetHeightfield`): `GetFoliage(handle)` loads `FoliageData` through the cache's `AssetManager` and keeps its version and each layer's instances bucketed by 32 m cell; renderers share it.
- **The cells** (`Renderer/RenderFoliage.{h,cpp}`, pure and unit-tested): per `FoliageItem`, one `RenderStaticCell` per (layer, cell) in layer then key order, each instance a `MeshDrawItem` at `World × Translate(Position) × Rotate × Scale` with the layer's mesh, materials, shadows and distance and `PickTable` entries naming the Foliage's entity; rebuilt only when the asset version, the World bits or the layer items change.
- **The frame's set:** `PrepareStaticSet` (`SceneRendererStatic.cpp:114-204`) acquires the records and prepares the snapshot's cells, then each `FoliageItem`'s cells, as one set. So every mesh view, shadow face (per face after the cull), mirror, capture, picking and data view draws the scatter with M46's levels, fades and static wind keys, its records GPU-resident, one draw per key per view.
- **Exclusions:** `CollectSelectedStaticItems` (`SceneRendererStatic.cpp:688`, called at `SceneRenderer.cpp:2045`) skips foliage cells, so selecting a terrain copies no instance record; M43's counters (`StaticItems`, `StaticCells`, `StaticCellsVisible`) keep counting the snapshot's set only; the wireframe overlay and `RENDER_NO_LIGHTING` read the snapshot and see no instance.
- **Captures:** `MakeCaptureSnapshot` keeps `Foliage` (`ProbeCapture.cpp:366`).
- **M50's world context** (M50 lands before M49, ADR 0060's phase 9 ledger): at M49's merge, M50's `RenderContextExtraction` appends each context scene's `FoliageItem`s at the context placement (`World` times the placement), so an island's scatter draws in the world context as its terrain does.
- **A scene without Foliage** prepares exactly as before, so every image is byte-identical.

**G. Physics** (`Scene/PhysicsSystemFoliage.cpp`, new; hooks in `PhysicsSystem.{h,cpp}`, `Private/PhysicsSystemState.h`, `PhysicsSystemQueries.cpp`; frozen `PhysicsSystem.h`).
- **Bodies:** per effectively enabled Foliage with `Instances`, one Static body per 32 m cell that holds a collider of any layer, at the owner's world pose, a `StaticCompoundShape` of the instances' colliders (sub-shape user data: the instance's layer and index). `PhysicsBodyOrigin::Foliage` is appended (`PhysicsComposition.h:77-83`) and named in `PhysicsBodyOriginToString` (`PhysicsComposition.cpp:760-771`) and in the registry enum of `physics.bodyInfo`'s `origin` (`PhysicsMethods.cpp:244-249`, a reviewed change of a frozen wire format, shared with `physics2d`'s report, `Physics2DMethods.h:85-98`) for the entries; the composition never plans one, and `physics.bodyInfo` of a Foliage's entity reports its composed body, never a foliage cell's. Kept by (owner, cell) in a foliage section of the state, not `BodiesByOwner`.
- **Synchronization:** created in canonical order of the owners and cell order, after M44's `SynchronizeVehicles` (`PhysicsSystem.cpp:1572`, `:1694`, `:1894`), on the component's signals, M43's structure revision and `AssetManager::GetVersionRevision()` (a new `.foliage` version rebuilds its bodies at the next tick, as a mesh collider's mesh does); an owner's world write teleports them, as an implicit static body's. Visits count in `EntitiesVisited`.
- **The limit:** a Foliage whose bodies do not fit `MaxBodies` after the composition's creates none and reports `PHYSICS_LIMIT_EXCEEDED` on its entity.
- **Hits and contacts:** a ray, a cast, an overlap, a contact and a character's ground on a foliage body name the Foliage's entity as `Entity` and `Body`; `RaycastHit` is unchanged.
- **The hash:** a foliage part after M44's vehicle part (`:2850`): per owner in canonical order, each body in cell order, its owner id, cell key and pose. The early return (`:2798`) also requires no foliage body, so a scene without Foliage hashes as before.
- **Batch creation** (Jolt's `AddBodiesPrepare`/`AddBodiesFinalize`, `OptimizeBroadPhase`) is added to the frozen `PhysicsWorld.h` only if W49.2's measure of Landfall's play start needs it, a reviewed change.

**H. Navigation.** `CollectNavigationBakeInput` (`NavigationBakeInput.h:84`) appends, after the bodies' loop (`NavigationBakeInput.cpp:341-369`), each effectively enabled Foliage's colliders on a layer the Navigation reads, in canonical order of the owners, then cell, layer and instance order, triangulated as body colliders are; on M51's tiled bake, after the bodies of the world's gathered islands (phase 9's ledger: M51, landing before M49, gathers each `SubScene` anchor's island into the world's bake input), so an island's scatter joins the world's mesh. The function's order becomes: the bake-only copy with the islands, the bodies, the foliage colliders, the modifiers, M51's links; the hash: the geometry (bodies, then foliage), the modifiers, the links block. A scene without Foliage gathers as before, so `NavigationBakeInputVersion` stays 1 (`NavigationBakeInput.h:54`; M51 keeps it). W49.3 records one `navigation.bake` of `Landfall26k` (seconds and triangles) in its record, with no budget.

**I. Validation** (`Scene/FoliageValidation.{h,cpp}`, `FoliageDiagnosticCodes` (2); `CheckFoliage` in `CheckScene` after M47's `CheckWater`, `ProjectValidator.cpp:1821`, and the earlier phase 9 landers' (M50's `CheckSubScenes`; phase 9's ledger); appended to both tables after phase 8's `PHYSICS_BUOYANCY_INVALID` and the earlier phase 9 landers' (M50's three, M51's one); none auto-fixable):
- `FOLIAGE_INVALID` (Warning): the instances hold a layer the component does not define, or one whose `Mesh` is null; they draw and collide nothing.
- `FOLIAGE_OFF_TERRAIN` (Warning): instances outside the terrain's extent or more than 1 cm off its surface less their layer's `SinkDepth`, counted per layer; the hint names `foliage.edit {tool: Snap}`.
- Fixtures `Tests/Data/Validation/FOLIAGE_INVALID/` and `FOLIAGE_OFF_TERRAIN/`, with a heightfield and a `.foliage` from `MakeFoliageFixtures.py`; the generator's module comment names them.

**J. Scripts, automation and the editor.**
- **Scripts.** The generated `Foliage` proxy reads and writes every field (gate 4); registering it adds the `Entity.Foliage` shortcut (gate 2's `api:Entity.Foliage/read`). `ScriptPerformanceStats` appends `FoliageInstances` and `FoliageInstancesVisible` after `WaterSurfaces` (`ScriptPerformanceStats.h:71`) and the earlier phase 9 landers' (M50's two; phase 9's ledger). No method.
- **Automation.** `foliage.edit` (C): 129 methods and 87 MCP tools (`PROXIED_TOOLS`, `Tools/MCP/tests/test_schemas.py:29-52`). `asset.create`'s `AssetCreateType` gains `Foliage` after `Heightfield` (`EditorCore/Automation/AssetMethods.h:204`). The component goes through `entity.*`, `edit.batch`, `component.schema` and `prefab.*`; the import setting through `asset.import {settings}` and `asset.setImportSettings`.
- **The editor.** `Editor/Tools/FoliageBrush.{h,cpp}` (new), `TerrainBrush`'s model: its controls show only when the one selected entity holds a Foliage and a loading Terrain, so no editor-UI golden changes; a stroke along the surface is one `foliage.edit` per mouse release; arming it disarms the terrain brush. The inspector shows each layer's instance count and a Fill and a Clear action beside the component, as the Terrain's Import Heightmap (`InspectorPanel.cpp:1290-1292`).

**K. Stats and perf.**
- **`RenderStats`** appends after M47's `Underwater` (`RenderStats.h:130`): `FoliageInstances` (the render's foliage cells' instances), `FoliageCells`, `FoliageCellsVisible` (the camera's cull) and `FoliageInstancesVisible` (instances the camera drew). Foliage instances also count in M46's `MeshLodDraws`, `LodCrossFades` and `DistanceCulledMeshes`, as static items do. The draws are the pass rows'.
- **`stats.get`'s view summary** appends `foliageInstances`, `foliageCells`, `foliageCellsVisible` and `foliageInstancesVisible` after `underwater` (`StatsMethods.h:106`), each described. The Stats panel appends "Foliage: <visible> / <instances> instances, <visible> / <cells> cells" after "Water" (`StatsPanel.cpp:194`).
- **Perf.py** (warning-only), in a new part `foliage` after `water` (`Scripts/Perf.py:126`) and the earlier phase 9 landers' (M50's `subScenes`; phase 9's ledger): a generated `Assets/Perf/Landfall26k.scene` in the FeatureTest copy, a 1 km terrain whose Foliage holds 20,000 grass clumps (no shadows, fading at 140 m), 2,000 of `LodTree.gltf`'s trees (capsules) and 4,000 of `LodSphere.gltf`'s rocks (meshes), filled by `foliage.edit`, under a shadowed sun with cascades and a gale, the game view at 1920 × 1080:
  - `foliage/Landfall26k/cpuMs`, budget 1.0 ms: the game view's CPU recording (`stats.get`'s `cpuMilliseconds`), mean over 8 calls of 30 rendered ticks;
  - `foliage/Landfall26k/gpuMs`, budget 3.0 ms (UNVERIFIED until measured on `nvidia-62x`): the `DepthNormal` row, the Shadows rows and the `ForwardOpaque` row.
  - The scene's capture records its memory (`_SCENE_MEMBERS`' `memory`), which decides the compact record (§2).

**L. Device loss and memory.** The cells are CPU objects of the cache's foliage mirror; their records live in M43's static record buffer, so the existing release, recreation and `TrimUnused` cover them, and acquisitions go through `RetryAfterTrim`. One `Test::RunDeviceLossTest` case. Memory per instance: a 208-byte record on the GPU and a `MeshDrawItem` and prepared entry on the CPU; the W49.2 record measures Landfall's.

**M. FeatureTest** (M49's IdSeed block 4600-4699 in phase 9's ledger; every gate in each mode the feature supports):
- **`Foliage.jsonl`** (4601): `Assets/Heightfields/Foliage/Foliage.heightfield` sculpted and its splat map painted by `terrain.edit`; `Assets/Models/Foliage/Pebble.gltf` (a copy of `LodSphere.gltf`) imported with `CullDistance` 40; `Foliage.scene`: a Terrain, TerrainCollider and Foliage of four layers (grass, pines and rocks from `Scaffold/Sources/Gltf/LodTree.gltf` and `LodRock.gltf` imported into `Assets/Models/Foliage/`, the pines with capsules and the rocks with meshes, pebbles with boxes), every field leaf non-default across them (gate 1) and every `FoliageCollider` value (gate 1b), placed by Fill, Paint, Place, Erase and Snap; a pebble `MeshRenderer` without `RenderDistance` beyond 40 m; a character and a falling ball. The `Foliage` suite reads `entity.Foliage` (gate 2) and its fields through the proxy (gate 4), checks a ray hitting a pine names the terrain's entity, the ball resting on a rock, the character stopped by a trunk, and, where `RenderAvailable`, `FoliageInstances`, `FoliageInstancesVisible` and `DistanceCulledMeshes`. The `.foliage` cooks and loads in every mode (gate 9).
- **`FoliageReplay.jsonl`** (4602) records `Assets/Tests/Replays/Foliage.replay` from `Record.Foliage`: planned input walks the character through the pines, against two trunks and round them. It verifies at one hash in Debug, Release and Dist and fails without its input.
- **`GoldenFoliage.jsonl`** (4603), a golden scaffold (`Renderer` none, `GoldenDirectories` `Assets/Heightfields/GoldenFoliage`, `Assets/Materials/GoldenFoliage`, `Assets/Models/GoldenFoliage` and `Assets/Scenes/GoldenFoliage`, so its heightfield, splat map, `.foliage` and glTF copies are its own): `Golden: Foliage`, grass fading in its band, pines with levels and wind at time 0, shadowed rocks, on the setup's wind arc and flat normals.
- **Gates:** 1, 1b, 2, 4, 5 (`foliage.edit` in `test_foliage.py`), 6 (the two fixtures), 7, 9 (`.foliage`); 3 and 8: nothing new. The soak gains the two scenes.

**N. Documents.**
- **Architecture:** §5.3 (the row); §6.14 "Foliage instances (`Landfall.foliage`)" (new); §6.8 (cooked mesh 4); §7.4 (`GltfImporter` 5, `FoliageImporter`); §8.2 (the member); §8.3 (a "Scatter" paragraph and the per-model distance in "Mesh levels"); §8.14 (the mirror); §9.13 "Foliage bodies (`Scene/PhysicsSystemFoliage.cpp`, M49)" (new); §13.5 (129); §13.7 (the codes, the stats); §15.5 (the scenes); §15.6 (gate 9's `.foliage`).
- **The Roadmap's M49 section; `Docs/Backlog.md`:** §2 and §6 (decision 1); §3's `FuzzTests.cpp` row closed (`FuzzTests.cpp:235-240` sorted, `FoliageData` added); §1's phase 9 row.
- **Header comments:** `AssetType.h`, `MeshData.h`, `GltfImporter.h`, `RenderSnapshot.h`, `RenderStaticSet.h` (foliage cells reuse the type), `RenderDistanceComponent.h`, `PhysicsSystem.h`, `NavigationBakeInput.h`.
- **The skills:** game-building's `terrain` (the scatter recipe: layers, Fill and Paint, colliders, Snap after a resculpt) and `look` (the per-model `CullDistance`; drop per-instance `RenderDistance`); game-debugging (the stats, the readout, the codes' `validation-codes` rows); golden-images (the scene list). The generated references.

### 4. The research's questions, decided

The owner answered the research's two S04 scatter questions with its recommendations (ADR 0060 answers 6 and 8): no impostors (a §2 row since M46), and no run-time foliage edits. The choices it left open:
1. **The layers on the component, the instances in the asset** (the research put mesh, rules and colliders in the asset). A terrain does the same; the component's typed handles give `ASSET_MISSING`, export pruning, gate 1 and the inspector without special cases, and the asset stays data only.
2. **Levels and fades per instance** (the research picked one level per cell). M46's W46.4 already chooses per item in the static path, with a per-cell distance cull first, so a cell-wide switch would only pop.
3. **No shrink-to-zero vertex scale:** M46's fade and cull cover the far edge.
4. **The expansion in the renderer**, since extraction never touches assets (`RenderSnapshot.h:348-349`); the snapshot carries one `FoliageItem` per Foliage, the item ADR 0060's `LayerMask` rule names.
5. **The hash keeps "every body".** Foliage bodies join the physics block through a foliage part, as the research said, so the documented rule (`Asset/ReplayData.h:187-188`) holds.
6. **No `RaycastHit.Instance`:** nothing in S04 reads it, run-time edits are cut, and it would change `RaycastHit` and the frozen physics wire formats for no reader (a §2 row).
7. **`Foliage` requires `Terrain`,** so the research's `FOLIAGE_NO_TERRAIN` is the generic `COMPONENT_MISSING_REQUIREMENT`; `FOLIAGE_INVALID` is a Warning (nothing breaks), and `FOLIAGE_OFF_TERRAIN` is new, since a resculpt strands instances.
8. **The rules on the layer, the stroke in the call:** density, limits and the seed live with the layer, so `Fill` reproduces and `Paint` is idempotent; `Place` is added for exact placement (the game's 2,452 pieces convert by their positions).
9. **The per-model distance is an import setting** (ADR 0060 decision 4's first option): a subtree `RenderDistance` would add a field that re-hashes every scene holding one (the game's 1,904) and cannot reach the scatter's instances.
10. **The navigation bake reads the foliage colliders** (the research's "together with S14"), in a region of its own beside M51's.
11. **The GPU budget is 3.0 ms, not 6.0:** M46 measured `lod/Forest/gpuMs` at 0.902 ms for the same trees and rocks (ADR 0060, "The phase 8 gate"), so 6.0 would never warn.

### 5. Approvals

None. Nothing is downloaded or vendored; the fixtures are generated (`MakeFoliageFixtures.py`) or are M46's glTF fixtures.

### 6. Determinism, platforms and goldens

- **Determinism.** No committed state hash moves: no committed scene holds a Foliage, the foliage part is empty without one, and a scene without Foliage draws, collides and bakes as before. Placement is IEEE-exact with DetMath and seeded hashes, pinned by a committed checksum in the Debug and Release unit runs; foliage bodies are a pure function of the cooked asset, the component and the owner's pose. `Foliage.replay` verifies in Debug, Release and Dist.
- **Formats and upgrades.** `.foliage` 1 (fuzzed), `AssetType` 20 (ADR 0060 decision 6's row), `GltfImporter` 5 and cooked mesh 4 (cache only). No `project.upgrade`: FeatureTest's 16 glTF `.meta`s are rewritten by `Scaffold.py`, and no demo holds a glTF. FeatureTest is regenerated: its replays' start fingerprints name the new cooked hashes of the glTF sub-assets they reference, and no `FinalStateHash` or checkpoint hash moves (M46's precedent). No demo outside FeatureTest has a glTF (`git ls-files`), so their replays are untouched; World Tree and Skerries re-cook in their own sessions.
- **The setup's outcome** (ADR 0067): the scatter's wind is item 6's arc lean; `Golden: Foliage` is rendered after items 6 and 7 re-baseline; a scaffold's `edit.batch` naming layer meshes by path refreshes the assets at most once (item 8); a Foliage added as an override to a terrain prefab instance is rebuilt after its required Terrain (item 2).
- **Platforms.** Only Windows is verified (ADR 0028 decision 10); M49 adds no platform capability.
- **Goldens.** `Golden: Foliage`, so 65 on `nvidia-62x` on its branch (66 after phase 9, the ledger's count). Every other golden stays byte-identical against the setup's tree; a drift is a bug.
- **Fuzz.** `FoliageData` (54 targets); the `MeshData` and `GltfImporter` targets' seeds gain version 4 payloads and the setting; `SceneSerializer`'s seed `Tests/Data/Scenes/AllComponents.scene` gains a Foliage, after M50's `SubScene` (phase 9's ledger). The 1,000,000-iteration run waits for phase 12 (ADR 0060 decision 7).

### 7. Process

- **One builder** in its own worktree works the waves in order, with no contract (ADR 0060 decision 7 gives one only to M47). The lead runs one independent review of each wave (W49.2's two halves each), and has every confirmed finding fixed, nits included.
- **Frozen headers.** `RenderSnapshot.h`, `PhysicsSystem.h` and, only if decision 3G needs it, `PhysicsWorld.h` change only as decision 3 names, as reviewed changes.
- **GPU discipline.** Filtered gpu, golden and automation runs only, through `Test.py` under the machine locks.
- **Checkpoint commits** run their targeted checks, never `PreCommit.py` or `CI.py`.
- **The landing** is phase 9's one batch in the train order its ledger fixes (M53, M50, M51, M49, M52): the lead merges `milestone/m49` fourth, keeping M53's, M50's and M51's hunks and appending M49's; its adaptation commit puts its foliage colliders on M51's tiled bake, after the world's gathered islands, and its `FoliageItem`s in M50's context extraction. M52, the later lander, adds the `LayerMask` member (decision 3E). The last lander, M52, bumps `EngineVersionString` to 0.10.0 (ADR 0067 decision 4).
- **The gate** is the batch's `CI.py --require-clang-cl`; the hardening waits for phase 12 (ADR 0060 decision 7).

### 8. Reservation needs

Today's values at `998121a2`; "M49 adds" counts M49's own, on its branch. ADR 0060's "Phase 9 reservation ledger" is the rule: it gives the merged totals and places M49's entries fourth in the train order, after M53's, M50's and M51's and before M52's.

| Allocation | Today | M49 adds |
|---|---|---|
| ADR numbers | 0067 the last record | 0068, this record |
| Components and categories | 73 in 20 categories (`BuiltinComponents.h:151`; `BuiltinComponentsTests.cpp:50`) | `Foliage` in Terrain after `TerrainCollider` (`:126`): 74 on its branch (80 after phase 9), no category; `MakeValidationFixtures.py`'s `COMPONENT_ORDER` gains it after `"TerrainCollider"` (`:87`); registry struct `FoliageLayer`; registry enums `FoliageCollider` (gate 1b) and `FoliageTool`; `AssetCreateType::Foliage` |
| `AssetType`, source formats, importers | `NavMesh` 19 last; `GltfImporter` 4; cooked mesh 3 | `Foliage` 20; `.foliage` (`FoliageImporter` 1); `GltfImporter` 5 (`CullDistance`); cooked mesh 4 |
| Validation codes | 85, the last `PHYSICS_BUOYANCY_INVALID` (`ProjectValidator.cpp:121-254`) | 87 on its branch (93 after phase 9): `FOLIAGE_INVALID`, `FOLIAGE_OFF_TERRAIN` (Warnings), after M50's and M51's, array `FoliageDiagnosticCodes` (2) in `Scene/FoliageValidation.h` joining the count line (`ProjectValidatorTests.cpp:1396-1400`) and the order chain ending at `:1481-1482`; `CheckFoliage` after `CheckWater` (`:1821`) and M50's `CheckSubScenes` |
| Settings sections | 12 | none |
| Script namespaces, proxies, methods | 22 namespaces; no `Foliage` proxy | none; the `Foliage` proxy and `Entity.Foliage`; no method |
| `IScriptHost`, callbacks | ends with `GetMusic` (`ScriptHost.h:260`); 28 callbacks | none |
| `ScriptPerformanceStats` | 33, ending `WaterSurfaces` (`:71`) | 35 on its branch (39 after phase 9): `FoliageInstances`, `FoliageInstancesVisible`, after M50's two |
| Automation methods, MCP tools | 128 (`Architecture.md:1953`), 86 | 129 (`foliage.edit`, `RegisterFoliageMethodTypes` and `RegisterFoliageMethods` after M30's, `RegisterMethods.cpp:84`, `:116`); 87 (`foliage_edit`); `SceneTargetTests.cpp` row after `entity.update` (`:61`) |
| Stats | view summary 43 (`StatsMethods.h:106`), top level 21, `RenderStats` ends `Underwater` (`:130`), the Stats panel's phase 8 rows end with "Water" (`StatsPanel.cpp:194`) | +4 view fields (47 on its branch, 51 after phase 9), +4 `RenderStats` fields, top level unchanged, +1 panel row; each first in phase 9's train order, M52's after them |
| Stages, passes, pipelines, programs | 13, 38 (48 rows), 91, 36 | none |
| `ViewConstants`, `DrawConstants`, draw flags, `InstanceRecord`, `InstanceIndex` | 512; 16 (`Padding1` free, next bit 4); 1 to 32; 208; 8 | none |
| Snapshot | last member `Waters` (`RenderSnapshot.h:1045`); `SnapshotHeaders` 4 | `Foliage` after it; `FoliageLayerItem`, `FoliageItem` after `WaterItem` (`:918`); headers unchanged |
| Physics | origins `RigidBody` to `Character` (`PhysicsComposition.h:77-83`); hash parts: bodies, joints, vehicles | `PhysicsBodyOrigin::Foliage`, named in `PhysicsBodyOriginToString` and registered for `physics.bodyInfo`'s `origin`; a foliage part after the vehicle part (`PhysicsSystem.cpp:2850`) |
| Goldens | 64 on `nvidia-62x` | `Golden: Foliage`: 65 |
| Perf metrics | 11 budgets (`perf.py:58-61`); 7 parts (`Perf.py:126`) | `foliage/Landfall26k/cpuMs` 1.0, `foliage/Landfall26k/gpuMs` 3.0: 13 budgets on its branch (16 after phase 9); part `foliage` after `water` and M50's `subScenes`: 8 on its branch (9 after phase 9) |
| Fuzz targets | 53 | `FoliageData`: 54 (phase 9's only new target); `FuzzTests.cpp`'s list sorted |
| FeatureTest | 118 scaffolds, highest IdSeed 4502; 124 suites, 32 replays, 116 scenes | three seeds of M49's block 4600-4699 (ADR 0060's phase 9 ledger): `Foliage.jsonl` 4601, `FoliageReplay.jsonl` 4602, `GoldenFoliage.jsonl` 4603 (golden), listed after M51's scaffolds and before `Suites.jsonl` (1515) and `Replays.jsonl` (1516); +1 suite (+`Record.Foliage`), +1 replay, +2 scenes |
| Fixture generators | 11 (`Tests/Data/Generate/`) | `MakeFoliageFixtures.py` (12), found by `Scripts/Lib/scripts.py:177` |
| Architecture sections | §6 ends with §6.13, §9 with §9.12 | §6.14, §9.13 |

**The contended files M49 touches, and its region in each** (line numbers at `998121a2`):
- **Renderer (the hottest, ADR 0060 decision 8):** `Renderer/SceneRendererStatic.cpp` (`PrepareStaticSet` `:114-204`, the combined set; `PrepareStaticCell` `:282-291`, the resolved distance; `AppendStaticViewDraws` `:467-670`, the foliage counters; `CollectSelectedStaticItems` `:688`, the foliage skip); `Renderer/SceneRenderer.cpp` (`:984`, the resolved distance; `CollectSelectedStaticItems`' call `:2045`; the four `RenderStats` fill lines after M47's, `SceneRenderer.cpp:1633-1634`); `Renderer/Private/SceneRendererState.h` (the frame's foliage range); `Renderer/ShadowPass.cpp` (`:260`, `:662`); `Renderer/SelectionPass.cpp` (`:258`); `Renderer/GpuResourceCache.{h,cpp}` (`GetFoliage` beside `GetHeightfield`, `.h:279`; `GpuMesh::CullDistance`); `Renderer/MeshLod.{h,cpp}`; `Renderer/ProbeCapture.cpp` (M52's file in phase 9; M49's region: the comment beside M43's, `:366`); `Renderer/RenderStats.{h,cpp}`. M49 owns `ShadowPass.{h,cpp}`, `SceneRenderer.cpp`'s Prepare, `SceneRendererStatic.cpp` and `SelectionPass.cpp` for phase 9, and M52, the later lander, adds its layer test first in the same loops (phase 9's ledger): before the item resolves through the cache and before `ResolveMeshDrawDistance`, so the foliage counters count only the cells M52's test lets through. M49 does not touch `ShadowPass`'s layout, `Scene.slang`, `Shadow.slang` or the forward layout.
- **Snapshot and extraction:** `Renderer/RenderSnapshot.h` (frozen: after `WaterItem` and `Waters`, and the header paragraph); `Renderer/RenderStaticSet.h` (its comment only); `Scene/RenderExtraction.{h,cpp}` (M49's file in phase 9: the foliage view after M46's Wind, `:1117-1120`, and its header paragraph). M49 owns the snapshot for the phase; M52 appends its members after M49's and adds `FoliageItem::LayerMask` (decision 3E).
- **Physics:** `Scene/PhysicsSystem.cpp` (the synchronization after `SynchronizeVehicles`, `:1572`, `:1694`, `:1894`; `AppendStateHash`'s early return `:2798` and the part after `:2850`; the destructor and `FlushDestroyed`); `Scene/PhysicsSystem.h` (frozen: a foliage paragraph after M44's vehicles section, `:175`); `Scene/Private/PhysicsSystemState.h` (the foliage section after M47's); `Scene/PhysicsSystemQueries.cpp` (the hit's entity); `Scene/PhysicsComposition.h` (the origin, appended); `Scene/PhysicsComposition.cpp` (`PhysicsBodyOriginToString`, `:760-771`); `Automation/Methods/PhysicsMethods.cpp` (the origin's registry entry, `:244-249`). M49 owns these for phase 9 (ADR 0060's phase 9 ledger).
- **Navigation:** `Scene/NavigationBakeInput.{h,cpp}` (after the bodies' loop, `.cpp:341-369`, before the modifiers, on M51's tiled bake with its gathered islands), M51's file in phase 9.
- **Assets and import:** `Asset/AssetType.h` (`:53`, `:82`, `:111`), `Asset/SourceFormats.cpp` (one row), `Asset/MeshData.{h,cpp}` and `AssetPipeline/Importers/GltfImporter.{h,cpp}`, the importer and loader registrations: M49's alone in phase 9.
- **Append-only registries:** `BuiltinComponents.h` (Terrain's row, mid-list), `BuiltinComponentsTests.cpp`, `ProjectValidator.cpp` (the tables, `CheckScene` after `:1821` and M50's call) and `ProjectValidatorTests.cpp`, `MakeValidationFixtures.py` (`COMPONENT_ORDER` `:87`, the two blocks after `PHYSICS_BUOYANCY_INVALID`'s `:1139` and the earlier phase 9 landers' blocks), `RegisterMethods.cpp`, `SceneTargetTests.cpp`, `AssetMethods.{h,cpp}` (`AssetCreateType::Foliage` after `Heightfield`, `.h:204`, and its create path; M53, landing first, appends `AssetInfoResult`'s fields there), `Tools/MCP/tests/test_schemas.py`, `Tests/Data/Fuzz/Targets.json` and `FuzzTests.cpp`, `Tests/Data/Scenes/AllComponents.scene`, `StatsMethods.{h,cpp}`, `StatsPanel.cpp`, `ScriptPerformanceStats.h`, `SessionStatistics.cpp`, `Bindings/Application.cpp`, their tests, `Scripts/Perf.py`, `Scripts/Lib/perf.py` and `test_perf.py`, FeatureTest's `Scaffolds.json` and `Suites.jsonl`; the generated references, regenerated.
- **Editor:** `Editor/Panels/SceneViewportPanel.{h,cpp}` (M50's file in phase 9; M49's region: the brush's calls beside the terrain brush's, `.cpp:270`, `:319`, `:379`, `:392`, `:397`, after M50's world-context popup, `:229-238`), `Editor/Panels/InspectorPanel.cpp` (beside `:1290`).
- **M50's world context:** `Scene/RenderContextExtraction.cpp` (M50's, new: the context scenes' `FoliageItem`s at the context placement, `World` times the placement, at M49's merge, so islands' scatter draws in the world context).
- **M49's own new files:** `Asset/FoliageData.{h,cpp}`, `AssetPipeline/Importers/FoliageImporter.{h,cpp}`, `Scene/Components/FoliageComponent.h`, `Scene/FoliageValidation.{h,cpp}`, `Scene/PhysicsSystemFoliage.cpp`, `Renderer/RenderFoliage.{h,cpp}`, `EditorCore/Foliage/FoliagePlacement.{h,cpp}` and `FoliageEditing.{h,cpp}`, `EditorCore/Automation/FoliageMethods.{h,cpp}`, `Editor/Tools/FoliageBrush.{h,cpp}`, `Tests/Data/Generate/MakeFoliageFixtures.py`, `Tests/Automation/test_foliage.py` and their test files.

## Acceptance

The Roadmap's M49 acceptance, each a named test or check:
- "FoliageData: a payload reads back equal, and equal instance sets write equal bytes"
- "FoliageData: a payload out of order, with a non-finite instance or past its limits is refused"
- "FoliageData: 10,000 seeded mutations of a payload and of a source file never crash" (`Targets.json`)
- "FoliagePlacement: a stroke places the same instances in every configuration", in Debug and Release (a committed checksum)
- "FoliagePlacement: an instance grows only where its terrain layers' density, slope and height allow it"
- "FoliagePlacement: painting a stroke twice adds nothing, and Erase thins by Strength"
- "FoliagePlacement: Snap puts every instance back on a resculpted surface"
- "FoliageEditing: a stroke is one undo step that restores the source's bytes"
- "FoliageEditing: the first edit of a Foliage without instances creates and assigns its .foliage"
- "FoliageMethods: foliage.edit applies each tool on the target scene and refuses the play scene"
- "GltfImporter: the CullDistance setting reaches every mesh the file imports"
- "MeshData: a version 4 payload keeps its draw distance"
- "MeshLod: an item without its own CullDistance takes its mesh's"
- "RenderExtraction: an enabled Foliage reaches the snapshot with its layers at its world matrix"
- "RenderFoliage: a Foliage's instances form one cell per layer and 32 m square, in key order, at its world matrix"
- "PhysicsSystem: a Foliage makes one static compound body per populated cell, in cell order"
- "PhysicsSystem: a ray, a falling body and a character meet a foliage trunk, which names the Foliage's entity"
- "PhysicsSystem: a new version of a Foliage's instances rebuilds its bodies, and a scene without Foliage hashes as before"
- "PhysicsSystem: a Foliage whose bodies exceed MaxBodies creates none and reports PHYSICS_LIMIT_EXCEEDED"
- "PhysicsComposition: every PhysicsBodyOrigin has a name, Foliage included"
- "NavigationBakeInput: a Foliage's colliders join the bake input after the bodies"
- "ProjectValidator: FOLIAGE_INVALID reports instances of a layer the Foliage does not define or that has no mesh"
- "ProjectValidator: FOLIAGE_OFF_TERRAIN reports instances a resculpt left off the surface"
- "Foliage: a scatter renders the same bytes as its instances placed as static entities" (gpu; levels, wind, shadows and a fade band)
- "Foliage: a view culls whole foliage cells and fades instances out before their CullDistance" (gpu)
- "Foliage: each shadow face draws one draw per key of its visible foliage casters" (gpu)
- "Foliage: mirror views, captures and picking draw the scatter, and the selection outlines none of it" (gpu)
- "Foliage: a new version of the instances draws the new instances" (gpu)
- "Foliage: a scatter renders the same bytes after a device loss" (gpu)
- "MeshLods: a mesh's imported CullDistance culls its renderers and its foliage instances beyond it" (gpu)
- M52's, at its merge (phase 9's train order): "Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances" (gpu).
- `Golden: Foliage`, with every other golden byte-identical (64).
- `test_foliage.py` (each tool, undo, the scene target, the play scene refused, the first edit's asset, `stats.get`'s fields, the import setting through `asset.setImportSettings`); the method coverage gate at 129.
- The `Foliage` suite passes in the editor, Release and Dist; `Foliage.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `foliage/Landfall26k/cpuMs` within 1.0 ms and `foliage/Landfall26k/gpuMs` within 3.0 ms at the gate's perf capture (warning-only).
- `MakeFoliageFixtures.py --check` and `MakeValidationFixtures.py --check`.

**S04's "How the game will check it"** (item 2; items 1 and 3 were M46's):
- **Landfall with about 20,000 grass, 2,000 trees and 4,000 rocks within the frame budget; `stats.get` shows the scatter's draws and instances.** The gate: "a view culls whole foliage cells ..." and "each shadow face draws one draw per key ...". The measure: Perf.py's `foliage/Landfall26k/*` on the same counts. The readout: `stats.get`'s four foliage fields and its pass rows, which `test_foliage.py` reads. The Release export's frame time is the game's.
- **Ridgeback's trees visible at 1 km from Landfall's beacon.** A layer with `CullDistance` 0 on a mesh without one draws to `FarClip` (3,000 m, ADR 0060 decision 9), choosing M46's coarser levels ("a scatter renders the same bytes as its instances placed as static entities", `Golden: Foliage`). The screenshot is the game's.
- **The cartographer collides with trunks placed by the scatter, and a replay through the trees verifies.** "A ray, a falling body and a character meet a foliage trunk ...", the `Foliage` suite, and `Foliage.replay` in Debug, Release and Dist.
- **Screenshots at wind 0 and in the storm's gale.** The scatter sways as static meshes do (M46's W46.4, the setup's arc): the byte-identity case runs under a gale and a calm. The storm's screenshots are the game's.
- **The 0.9.0 finding, a draw distance set per model.** "GltfImporter: the CullDistance setting reaches every mesh the file imports", "MeshLod: an item without its own CullDistance takes its mesh's" and "MeshLods: a mesh's imported CullDistance culls its renderers and its foliage instances beyond it"; the `Foliage` suite's pebble.

## Risks

- **Memory per instance.** Each instance is a `MeshDrawItem` and a prepared entry on the CPU and a 208-byte record on the GPU: about 5.4 MB of records an island. The perf scene's memory decides the compact record (§2).
- **Preparation at load.** A renderer prepares each foliage cell once per version; 26,000 instances in two editor views cost a hitch at the first render. W49.2 measures it; the cells are shared by the cache, the preparation per renderer.
- **A forgotten view or exclusion.** The byte-identity case covers the camera, prepass, picking and shadows; the views case mirrors, captures and selection; the filtered golden run every existing image.
- **Physics at play start.** About 1,400 compound bodies an island, added one at a time today; the batch interface waits for the measure (decision 3G). A character's contacts in dense rocks are unmeasured (UNVERIFIED until W49.2 measures them on Landfall's play start).
- **The per-model distance's re-cook.** `GltfImporter` 5 and cooked mesh 4 re-cook every glTF once at first open (cache only) and regenerate FeatureTest's fingerprints and its 16 glTF `.meta`s; the games re-cook in their own sessions.
- **Same-phase files.** `RenderSnapshot.h`, `RenderStaticSet.h`, `RenderExtraction.cpp`, `SceneRenderer.cpp`, `SceneRendererStatic.cpp`, `ShadowPass.cpp`, `SelectionPass.cpp` and `ProbeCapture.cpp` with M52 (its regions are its masks and filters, M49's the foliage cells and the distance resolution; M52's test first in each shared loop), `NavigationBakeInput.cpp` with M51 (its tiled bake and gathered islands land first), `SceneViewportPanel.cpp` and `RenderContextExtraction.cpp` with M50: the ledger names the regions, and the later lander keeps the earlier hunks.
- **M50's islands** load Foliage components with their terrains: their bodies are created at the island's fixed tick through the same signals, a cost M50's activation measures.
- **The GPU lock.** Filtered gpu and golden runs only; phase 9's rendering milestones share the one GPU.

## Before milestone completion

- [ ] W49.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W49.2 committed (its GPU half and its CPU half); [ ] the lead's review pass of each half taken and every finding fixed.
- [ ] W49.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: phase 9's batch in its ledger's train order, the earlier landers' contended hunks kept and M49's appended, the `LayerMask` member added by M52, the later lander, with its case, FeatureTest regenerated, every golden but `Golden: Foliage` byte-identical, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture (§5.3, §6.8, the new §6.14, §7.4, §8.2, §8.3, §8.14, the new §9.13, §13.5's count, §13.7, §15.5, §15.6), the Roadmap, the Backlog (§1, §2, §3's fuzz-list row closed, §6), the skills and the generated references describe what landed.
- [ ] S04's "How the game will check it" (item 2 and the per-model distance) met in the cases, suites, golden and metrics above, and reported to the Skerries session through the product owner with the corrections above.
