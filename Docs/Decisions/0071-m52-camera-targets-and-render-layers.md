# 0071 — M52 Camera targets and render layers

- **Status:** accepted. M52's plan and milestone record, in phase 9 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M52's builder amends this record on `milestone/m52` as each wave lands, in "The W52.1 record" to "The W52.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-11-26.
- **Decided by:**
  - the product owner: the program, M52's design default and its gate (ADR 0060 decisions 2, 4 and 7), S07's split (decision 2's departures) and the research's recommendations (ADR 0060, "The owner's answers" 8);
  - the lead: the waves, the design defaults below, the research's open choices (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `998121a2`, engine 0.9.0, with phase 9's setup (`Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md`) to land before the fork. Every value this record calls today's was read at `998121a2`. Line numbers are at `998121a2`; the setup and phase 9's documents commit move some (items 4 and 5 edit the fog, sky extraction and screenshot paths, `ViewportCapture.cpp`, `ScreenshotMethods.cpp` and `RenderExtraction.cpp`), and the builder re-reads its regions on the fork base.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17;
  - ADR 0060 decisions 1, 2, 4, 6, 7, 8 and 9;
  - ADR 0059 (M42: a second view inside a renderer, the form); ADR 0061 (M43's static set); ADR 0063 (M45's sky); ADR 0065 (M47's water); ADR 0029 (the placement and out-of-memory rules); ADR 0033 decisions 6, 7, 22 and 49 to 51 (M22's UI); ADR 0037 decision 10 (captures' warm-up); ADR 0047 decision 12 (a settings key's recorded upgrade);
  - Architecture §5.3, §6.1, §8.2, §8.3, §8.13, §8.14, §13.7 and §15.5.
- **Brief:** Skerries' S07 (`Projects/Skerries/Design/EngineTasks/S07-RenderTexturesAndUi.md`), part 1: Expected items 1 to 3. Items 4 and 5 (rotation, masks) are M58's, phase 10.
- **Research:** `bin/Reviews/P8/research/ui.md`, its S07 section, milestone A. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** The minimap, the chart and the photos need a camera whose image reaches the running game:
  - a camera rendering into a texture at its own size, rate and post-processing, without disturbing the main view's history;
  - render layers, so an entity draws in some cameras only (map icons in the minimap);
  - a UI element drawing a texture or a camera's image with a UV rectangle (the chart's pan and zoom).
- **What the engine has today** (each checked at `998121a2`):
  - **Cameras.** `CameraComponent` holds projection, clips, `Primary` and the clear (`Scene/Components/CameraComponent.h:28-38`). A view renders through `RenderCameraSource` Primary, Entity or Explicit (`Scene/RenderExtraction.h:106-111`); `FindPrimaryCamera` takes the first effectively enabled `Primary` camera in canonical order (`Scene/RenderExtraction.cpp:733-745`), which audio's listener fallback and the World canvases' pointer also use (`Scene/AudioSystem.cpp:430`, `Scene/UiInteraction.cpp:353`). The validator errors only on several Primary cameras (`EditorCore/Project/ProjectValidator.cpp:895-938`).
  - **No layers.** No item carries a mask; `RenderViewFlags` has eight bits (`Renderer/RenderSnapshot.h:88-99`). The project's `SortingLayers` (`Project/ProjectSettings.h:219-231`) are names every host copies into `RenderExtractionRequest::SortingLayers` (`RenderExtraction.h:146-149`), at eight hosts: `EditorHostViewports.cpp:304`, `EditorHostThumbnails.cpp:291`, `ViewportPickMethods.cpp:56`, `LightingBake.cpp:82`, `RuntimeApp.cpp:1595`, `ScreenshotMethods.cpp:199`, `PlaySession.cpp:1530`, `FeatureTestRunner.cpp:1496`.
  - **One `SceneRenderer` is one view.** `Render(commandList, snapshot)` (`Renderer/SceneRenderer.h:406`) leaves an RGBA8_UNORM, display-encoded image (`:408-412`); per-view state lives in `SceneRenderer::State`, the sky's included (`Private/SceneRendererState.h:1001`). Each renderer registers itself with the recreation registry (`SceneRenderer.cpp:1312-1330`), and its Release rebuilds the state, dropping every member it does not name (`SceneRendererRecovery.cpp:50-100`). An owner may not unregister while the registry runs (`Graphics/GpuRecreation.cpp:145`); an object owned by a registered owner is covered by that owner's hooks (`Graphics/GpuRecreation.h:30-33`).
  - **M42's mirror views** render inside one renderer, copying the main camera (`Renderer/PlanarReflections.cpp:120-135`); their path has no TAA, exposure or shadows of their own (ADR 0059 decision 3).
  - **M43's static set** is shared by every view (`Renderer/RenderStaticSet.h:36-60`); each view culls its cells (`Renderer/SceneRendererStatic.cpp:467-669`) and their casters per face (`:671-686`, `ShadowPass.cpp:729`). The cache is refreshed by `Scene::RefreshStaticSet()` (`Scene/Scene.h:241`, called at `RenderExtraction.cpp:878`).
  - **UI.** `UiImage` draws a sheet's frame or a colour (`Scene/Components/UiImageComponent.h:33-47`); `UiDrawItem` has the kinds Image and Text (`Renderer/UiDrawList.h:57-62`, `:107-142`); the Ui pass draws through the QuadBatcher's Ldr pipeline, which samples colour textures through their sRGB views and encodes in the shader (`Renderer/QuadBatcher.h:56-57`), with clamp-to-edge samplers only (`:59`). A pointer target is a `UiImage` or `UiText` with `RaycastTarget` (`Scene/UiInteraction.cpp:79-91`).
  - **Captures** reset the view's history and render `CaptureWarmupFrames` (8) times (`Renderer/ViewportCapture.cpp:166-180`, `Renderer/TemporalHistory.h:55-62`). A bake clears the UI, the mirrors and the waters (`Renderer/ProbeCapture.cpp:353-395`) and extracts through an Explicit camera (`EditorCore/Lighting/LightingBake.cpp:71-83`).
  - **The hash.** `PlaySession::ComputeStateHash` hashes the scene's canonical serialization and the session's blocks (`Session/PlaySession.cpp:2362-2412`); a replay's fingerprint holds entities and assets (`Asset/ReplayData.h:166-167`). Project settings reach neither.
  - **Settings upgrades.** A missing settings key reads its default (`Project/ProjectSerializer.h:37`, `CurrentVersion` 1 at `:45`), but changes the `.eproj`'s canonical form, so the games suite's upgrade dry run fails until a recorded `--upgrade` (ADR 0047 decision 12, M32's `SsrHalfResolution`).
- **Phase 9's setup (ADR 0067)** touches M52 in five places, and M52 designs for its outcome:
  - S21's override order: a prefab instance's `AddComponent` of `CameraTarget` or `UiRawImage` applies after the `Camera` or `UiRect` it requires;
  - the fog under a Sky: a texture view fogs as any view, the sky's horizon colour included;
  - the flat normal's decode re-baselines goldens: M52's byte-identity checks and its new golden are against the setup's tree;
  - asset references by path: `UiRawImage.Texture` set by path through `entity.update` refreshes the assets once;
  - the screenshot's exposure (item 5): a capture's texture views take the adapted exposure that item 5 records for a play view's capture; W52.2's exposure and capture cases run on its outcome.
- **Corrections to the brief** (to the Skerries session through the product owner at the phase's end):
  - **Cameras:** validation refuses only several Primary cameras; any number of other cameras is valid, and `viewport.screenshot {camera}` renders one (ADR 0060 decision 9).
  - **No render-target asset.** A `CameraTarget` component on the camera gives the target; no `AssetType`, no material binding (render targets bound by materials stay out, ADR 0060 decision 1).
  - **Format:** a target is the camera's display image (LDR, 8 bits a channel); HDR targets are a §2 row.
  - **Post-processing:** a target takes the Simple path (no post chain of its own) or the Full path (the scene's `PostProcess` with the target's own TAA and exposure history), not a per-target `PostProcess`.
  - **Layers:** one `RenderLayer` per entity, inherited by its subtree, and a `CameraLayers` mask on cameras; not a mask per renderer. Lights are not layered (light layers stay out, ADR 0060 decision 1).
  - **Rate:** `UpdateInterval` counts the view's rendered frames, not seconds: 15 a second is 4 at 60 fps.
  - **Round and turning:** the minimap turns by turning its target camera; its round shape is M58's `UiMask`, and the compass rose's turn M58's `UiRotation` (phase 10).
  - **Texture views reach UI only**, on Screen and World canvases (ADR 0060 decision 4); a TV screen is a World canvas.

## Decisions

### 1. Scope

S07 part 1, as one milestone M52, in phase 9 (ADR 0060 decision 2). It delivers:
- `CameraTarget`, `CameraLayers`, `RenderLayer` and `UiRawImage`, and the `RenderLayers` settings section;
- texture views: each a small renderer of its own inside its view's, at its target's size, rate and path;
- the layer filter in every pass of every view;
- `UiRawImage` drawing a texture or a texture view over a UV rectangle;
- two validation codes, stats, perf metrics, a golden and FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing; row `:115` closes for minimaps and security cameras):
- render targets bound by materials (portals, a screen on a mesh) (ADR 0060 decision 1);
- HDR texture views and a texture view's resolution scale;
- a repeat or mirrored wrap on `UiRawImage`;
- several layers per entity, and layer masks per renderer;
- light layers: lights, 2D lights and probes filtered by layers (ADR 0060 decision 1);
- a manual-refresh target (render on a script's request);
- a texture view inside a texture view;
- a project setting for the cap of four, and ranking past it;
- a Simple texture view reusing its view's shadows (M42's way);
- a target camera's `PixelPerfectCamera` output;
- an editor layer filter for the Scene view, and an inspector preview of a target.

**Accepted at landing** (§6):
- A Simple texture view shades its lights unshadowed and draws no GTAO, SSR, TAA, bloom, FXAA or planar reflection.
- A texture view deforms skinned meshes again in its own Deform stage.
- A Full texture view rendered every Nth frame (N > 1) reprojects moving objects by its view's last frame of motion, so TAA may trail them.
- A texture view draws no Screen canvas, screen text, debug draw or editor overlay; a `UiRawImage` inside one that shows a texture view draws its `Color`.
- A camera past the cap of four, or whose renderer cannot be created, shows its raw images' `Color`.
- A Sky's driven light colours are those of the view's camera altitude (`RenderSnapshot.h:1102-1111`).
- `viewport.pick`'s CPU ray hits entities of every layer; the GPU click pick follows the view's layers.
- Each texture view holds a whole target set of its size (tens of MB at 2048 x 2048).

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 9 | M52 | Camera targets and render layers | S07 part 1 | last in phase 9's fixed train order (M53, M50, M51, M49, M52; ADR 0060's phase 9 ledger), after M49 (the `LayerMask` rule), M50 and M53; the demos' recorded upgrades, `EngineVersionString` 0.10.0 | phase 9's batch gate, `CI.py --require-clang-cl` | ~9.5–10.5 (W52.1 ~3, W52.2 ~4, +1 at risk, W52.3 ~2, the merge's adaptations ~0.5) |

One builder, on `milestone/m52` in `D:/Engine/.claude/worktrees/m52`, works the waves in order. No contract (ADR 0060 decision 7: only M47 had one).
- **W52.1, the components, layers and extraction (CPU; ~3):**
  - the four components, `CameraTargetPath`, the `RenderLayers` section, every host's copy;
  - `Scene/RenderLayers.{h,cpp}`; the static cache's masks; `FindPrimaryCamera` and `CheckCameras` leaving target cameras out;
  - the items' and the camera's masks, `TextureViews` and the raw image's draw items in extraction; `UiRawImage` as a pointer target; `ui.tree`'s `rawImage`;
  - the two codes with their fixtures; the bake's layers; the CPU cases.

  Its first checkpoint fixes what a contract would freeze, M42's way: the component fields, `CameraData::LayerMask`, the items' `LayerMask`, `TextureViewItem`, `RenderStaticCell::LayerMask`, `UiDrawItem`'s members, the `TextureViews` declaration with its rows and no recording, and `RenderStats`' fields. Nothing reads them until W52.2, so every image stays byte-identical.
- **W52.2, the texture views and the filter (GPU; ~4, +1 at risk):** the child renderers and the view override, the two paths, the rate and the cap, the layer filter in every pass, the raw image in the Ui pass, captures, recovery, trim and out-of-memory, the rows, the gpu cases, a filtered golden run proving every existing golden byte-identical.
- **W52.3, coverage, tools and documents (~2):** `stats.get`, the Stats panel and the readout; Perf.py's metrics; FeatureTest's scaffolds, suite, golden scaffold and image; the Python case; Architecture, the Backlog, the skills and the generated references.

### 3. Design defaults: M52 Camera targets and render layers

**What M52 adds:** four components and one registry enum; one settings section; one snapshot member, a camera member and a mask on seven item types; one pass declaration with four rows and no pipeline; stats fields and two readout members; two validation codes; one golden; two perf metrics.

**What it does not add:** a namespace, a function, method or callback, an `IScriptHost` member, an automation method, an `AssetType`, a built-in handle, a `PlaySessionPhase`, a render stage, a pipeline or program, a `ViewConstants`, `DrawConstants` or `InstanceRecord` member, a draw flag, a state-hash block, a format version, a fuzz target, a module or a vendored library.

**A. The components** (each version 1, serialized, script-visible, editor-visible, removable; every field described):
- `CameraTarget` (category Rendering, after `Camera` in `RenderingRegistration.cpp:207-223` and `BuiltinComponents.h`; requires `Camera`): the camera renders into a texture view instead of the game view.
  - `Width`, `Height`: uint32, default 256, in [`MinTextureViewSize`, `MaxTextureViewSize`] = [16, 2048].
  - `UpdateInterval`: uint32, default 1, in [1, `MaxTextureViewInterval`] = [1, 60]: renders on every Nth render of its view.
  - `Path`: registry enum `CameraTargetPath` {`Simple`, `Full`}, default `Simple` (G below).
  - The bounds live in `Renderer/RenderSnapshot.h`, shared by the registration and the renderer (M42's way).
- `CameraLayers` (Rendering, after `CameraTarget`; requires `Camera`): `Layers`, a list of names, default {"Default"}, at most 32, refused past it on every write path. Without the component a camera draws every layer.
- `RenderLayer` (Rendering, after `CameraLayers`; no requirement): `Layer`, a name, default "Default". The entity and its descendants down to the next `RenderLayer` draw in it.
- `UiRawImage` (category Ui, after `UiImage` in `UiRegistration.cpp:221-235`; requires `UiRect`; excludes `UiImage`, which names the exclusion back, as the joints do, `JointsRegistration.cpp:78-80`):
  - `Texture`: `TypedAssetHandle<AssetType::Texture>`, null;
  - `Camera`: EntityRef, null: a camera with a `CameraTarget`, whose image wins over `Texture`;
  - `UvRect`: vec4 (x, y, width, height) in normalized texture coordinates, default (0, 0, 1, 1); x and y in [-16, 16], width and height in [1/4096, 16]; clamped to the edge outside [0, 1];
  - `Color` (vec4, 1, linear, straight alpha; multiplies the texels), `Filter` (`UiImageFilter`, Point), `RaycastTarget` (true): as `UiImage`'s;
  - neither source: a plain rectangle of `Color`; a texture that does not load draws nothing (the Ui pass's `SkippedItems`, `UiPass.h:119-122`); a camera source without an image this render (no target, past the cap, not yet rendered, failed) draws `Color`.
- `Camera.Primary`'s description says a target camera never renders the game view.

**B. The settings section.** `RenderLayersSettings {Layers = {"Default"}}`, registered as the section "RenderLayers" after `Ui` (`ProjectSettings.h:280-299`, `ProjectSettings.cpp:607-612`): 1 to `MaxRenderLayers` (32) unique non-empty names, the first "Default", `SortingLayers`' validator rules (`ProjectSettings.cpp:326-346`). `ProjectSerializer::CurrentVersion` stays 1. Every host that copies `SortingLayers` copies it into `RenderExtractionRequest::RenderLayers`, after `SortingLayers`; the thumbnail key hashes it as it hashes the sorting layers (`ThumbnailCache.cpp:184-212`).

**C. Layer resolution** (`Scene/RenderLayers.{h,cpp}`, pure, IEEE-exact):
- `ResolveRenderLayerMask(entity, layers)`: the nearest `RenderLayer` on the entity or an ancestor; its name's index i in `layers` gives `1u << i`; none, an undeclared name or an empty list gives `DefaultRenderLayerMask` (1).
- `ComputeCameraLayerMask(camera, layers)`: without `CameraLayers`, or with an empty request list, `AllRenderLayers` (all bits); otherwise the OR of its declared names' bits (an undeclared name adds none).
- **Cost.** Extraction resolves a drawn entity's mask lazily, beside `getWorld` (`RenderExtraction.cpp:892-898`), by walking up its ancestors, and only in a scene that holds a `RenderLayer` (one view emptiness check otherwise, M41's pattern): every other item takes Default.
- **Static items.** The static cache computes its items' masks when it builds them, and `RenderStaticCell` gains `LayerMask`, the OR of its items', computed once per cell as `Dissolving` is. `Scene::RefreshStaticSet` takes the request's layer list. The cache recomputes masks for the items under a root whose canonical segment a structural change dirtied, and for every item when a `RenderLayer` is constructed, written or removed or the list changes, rebuilding only the cells whose masks changed (`StaticCellRebuilds` counts them). A scene without `RenderLayer` does none of it.

**D. Extraction** (`RenderExtraction.{h,cpp}`; the snapshot's members are frozen-header changes of `RenderSnapshot.h`, `RenderStaticSet.h` and `UiDrawList.h`):
- `CameraData::LayerMask` (default `AllRenderLayers`): the Primary and Entity sources take `ComputeCameraLayerMask`; Explicit takes `ExplicitRenderCamera::LayerMask` (new, default all: the editor's Scene view and thumbnails draw every layer).
- `LayerMask` (default `DefaultRenderLayerMask`) is appended to `MeshDrawItem`, `TextItem`, `SpriteItem`, `TilemapItem`, `ParticleEmitterItem`, `TerrainItem`, `WaterItem` and `UiWorldCanvas`, each its entity's (a canvas's, its canvas entity's). Lights, 2D lights, probes, planar reflections (a mirror is a candidate only through its mesh's surviving draw), fog, sky, wind and the environment carry none.
- `FindPrimaryCamera` skips a camera holding `CameraTarget`.
- **Raw images** (`Scene/UiExtraction.cpp`, beside the `UiImage` branch, `:226-246`): `UiDrawKind::RawImage` (appended), with `UiDrawItem::Texture`, `TextureView` (an index of `TextureViews`, or `UiNoTextureView`) and `UvRect` appended; `Filter` and `Color` as an image's.
- **`RenderSnapshot::TextureViews`** (appended after `Waters`, `RenderSnapshot.h:1045`, and M49's `Foliage`): one `TextureViewItem {CameraData Camera; uint32_t Width; uint32_t Height; uint32_t UpdateInterval; RenderTextureViewPath Path}` per effectively enabled camera with a `CameraTarget` that a drawn raw image names, in canonical order of the cameras, deduplicated. `Camera` is `MakeEntityCameraData` at its rendered pose and the target's size, with its mask, its temporal inputs empty. A camera nothing shows renders nothing; the Scene view, which draws no Screen canvas, lists only World canvases' cameras.

**E. Validation** (`Scene/CameraTargetValidation.{h,cpp}`: `FindCameraTargetIssues(scene, renderLayers)`, its own array `CameraTargetDiagnosticCodes` (2); `CheckCameraTargets` after `CheckWater`, `ProjectValidator.cpp:1821`, and the earlier phase 9 landers' (M50's `CheckSubScenes`, M49's `CheckFoliage`); appended to both tables after `PHYSICS_BUOYANCY_INVALID` and the earlier phase 9 landers' (M50's three, M51's one, M49's two), so `RENDER_LAYER_UNKNOWN` is the last of 93; none fixable; fixtures from `MakeValidationFixtures.py`, `validation-codes` rows and §13.7 rows):
- `RENDER_CAMERA_TARGET_INVALID` (Warning): a `CameraTarget` on a Primary camera; a `UiRawImage.Camera` naming an entity without `Camera` and `CameraTarget` (a dangling one is `ENTITY_DANGLING_REFERENCE`'s); a raw image with both sources set.
- `RENDER_LAYER_UNKNOWN` (Warning): a `RenderLayer.Layer` or `CameraLayers.Layers` name the project does not declare, as `SPRITE_UNKNOWN_SORTING_LAYER` (`ProjectValidator.cpp:985-1000`).
- `CheckCameras` (`:895-938`) leaves target cameras out, so a scene's Primary rules count only the cameras that can be its view.

**F. The renderer: texture views as child renderers** (`Renderer/TextureViews.{h,cpp}` pure; `Renderer/SceneRendererTextureViews.cpp` the stage functions):
- **Where.** One declaration, `TextureViews`, first in the Deform stage (the first GPU stage), with rows `TextureView0` to `TextureView3` after `Prepare`, no pipeline and no program; `RenderStage.h` is unchanged. Each row times its child's whole render; the child records no profiler zones of its own (the research's choice), so `profiler.capture` and Perf.py count a frame's stages once.
- **The children.** `SceneRenderer::State` holds up to `MaxTextureViewsPerView` (4) slots keyed by camera UUID, each a child `SceneRenderer` at its target's size, its persistent image and its camera history. Created lazily, resized when the target's size changes, dropped at the end of a render that did not list them.
- **Not registered.** A child is created without a recreation registration, since a registration cannot be dropped while the registry runs (`GpuRecreation.cpp:145`), and the parent's Release drops the children with its state. The parent's hooks cover them (`GpuRecreation.h:30-33`): Release drops them, the next Render creates them again, and `TrimUnused` trims each child's pool after its own (`SceneRenderer.cpp:1326-1328`). **Correction to the research**, which had the children registered and dropped by the parent's Release.
- **The view override.** A child renders the parent's snapshot, never copied, through `Detail::TextureViewOverride {CameraData Camera; RenderTextureViewPath Path; PostProcessSettings Post; nvrhi::IBuffer* AdaptedExposure}`, read in place of the snapshot's camera, post and flags: Lit, no flags (no picking, selection or overlays), no Screen canvas or screen text, no debug draw, annotations or icons, the default output stage, and no texture views of its own.
- **Its image.** The child's final RGBA8_UNORM image is copied (`copyTexture`) into the slot's SRGBA8_UNORM texture of the same size, which persists between its renders. The copy reinterprets display-encoded bytes as sRGB, so the Ldr pipeline decodes them and encodes them again unchanged. NVRHI takes each texture's own format (`Vendor/NVRHI/src/vulkan/vulkan-texture.cpp:434-443`), and Vulkan allows a copy between the two size-compatible formats. **Decided** (the research left the route open): no shader, vertex layout or pipeline changes. Fallback, if validation refuses: a decode flag in the Ldr quad's colour path, with its pipeline review.
- **Submission.** The parent's `OnSubmitted` (`SceneRendererQueries.cpp:110`) forwards to every child that rendered in the frame.
- **The static set, the sky and the water** draw in a child by their main-view paths, as in any renderer: its own cull of the shared static cells and its own `InstanceIndices` (M43), its own `SkyViewResources`, LUTs and image-based light (M45), and its own Water pass, refraction copy and Underwater pass (M47).

**G. The two paths:**
- **Simple** (the default): `Post` without GTAO, SSR, bloom, TAA or FXAA; the scene's tonemapper and LUT; no shadow plan (lights unshadowed); no planar reflections. It is exposed as its view is: `ExposureEV`, times the parent's adapted exposure of its last render when the scene's mode is Auto (`TonemapPassInputs::AdaptedExposure`, `TonemapPass.h:94-97`), else alone. **Departure from the research** (manual `ExposureEV` only): under M45's day and night with auto-exposure, a Simple minimap would go dark at night.
- **Full:** the snapshot's `Post`, its own shadow plan, planar reflections and particles' state, and its own TAA and exposure history. Its camera history (previous unjittered view-projection, jitter index, summed delta time since its last render) is the child's; the items' previous matrices are the parent's (the §6 limit above).
- **History reset.** A child starts afresh when its view's snapshot history was reset (`PreviousViewProjection` empty: a capture's first warm-up, a cut, a scene change) and when its camera's projection, size or entity changes.

**H. The rate and the cap** (`Renderer/TextureViews.h`, pure):
- The slots are the first four of `TextureViews`, in list order; the rest are dropped, logged once per renderer (Warn, kept across a device loss after M43's `StaticMorphLogged`, `SceneRendererRecovery.cpp:80`), and their raw images draw `Color`.
- `IsTextureViewDue(renderIndex, slot, interval)`: `(renderIndex + slot) % interval == 0`, `renderIndex` counting the view's renders. A slot also renders when it has no image yet or its history reset. Between renders the raw image samples the slot's last image.
- `SceneRendererSpecification::TextureViewsEveryRender` (default false): `ViewportCapture`'s renderer (`ViewportCapture.cpp:61`) sets it, so every child renders on every warm-up render and two captures are byte-identical whatever the interval.
- A view that draws no UI (the data views) renders no texture view.

**I. The layer filter.** Every pass that walks items skips an item whose `LayerMask & camera.LayerMask` is 0, first, before resolving it through the cache:
- Prepare's mesh draws (`PrepareViewDraws`, `SceneRenderer.cpp:927`), and the static cells (a cell whose `LayerMask` misses is skipped whole) and their items (`SceneRendererStatic.cpp`);
- the shadow casters: the dynamic list (`SceneRenderer.cpp:1994-2028`) and the static faces, through `ShadowCasterView::LayerMask` (`ShadowPass.h:75-79`, `PrepareStaticFaces`);
- the selection mask's draws, terrains, waters (a filtered water gives no planar candidate), sprites, tilemaps, particle emitters, world and screen texts, World canvases, and the wireframe overlay (`EditorOverlay.cpp:332`);
- M42's mirror views copy the camera (`PlanarReflections.cpp:126`), so they keep its mask with no change.
- M49's foliage cells (the `LayerMask` rule, decision 7) and M50's world-context items: at M52's merge, M50's `RenderContextExtraction` gives the context scenes' extraction and `RefreshStaticSet` the project's layer list, so their items and cells carry their own scenes' masks; the Scene view's Explicit camera draws every layer (D).

**J. The raw image in the Ui pass** (`Renderer/UiPass.{h,cpp}`): a raw image plans one quad over its rectangle with `TexCoordMin = (x, y)` and `TexCoordMax = (x + width, y + height)`, its texture resolved through the `GpuResourceCache` or, for a texture view, the slot's image (`UiPassQuad` gains `TextureView`; `RecordUiPass` takes the slots' images). Inside a child the raw image draws `Color`: no recursion (M42's rule). A World canvas whose mask misses the camera draws nothing.

**K. Captures, bakes and hosts:**
- `ViewportCapture` (`viewport.screenshot`, FeatureTest screenshots, thumbnails) renders texture views as the view does (H). A `viewport.screenshot {camera}` through a target camera renders it at the shot's size with its layers.
- **Bakes** (`ProbeCapture.cpp:353-395`): `MakeCaptureSnapshot` clears `TextureViews` (the UI is already cleared) and every face keeps the source camera's `LayerMask`. `LightingBake.cpp` sets its Explicit camera's mask to the scene's primary camera's (`ComputeCameraLayerMask`), so map icons never bake into probes. **Addition to the research.**
- The editor's views, the Runtime and the FeatureTest runner need no host code beyond the `RenderLayers` copy: every renderer renders its own texture views (M42's reasoning).

**L. Device loss, trim and out-of-memory** (§8.14 items 7 and 10): a slot (child, image, history) is a member of the parent's state (place 2). A child or image that cannot be created falls back for that render (its raw images draw `Color`, counted in `DroppedTextureViews`) and Render returns the partial error, which the host trims for (ADR 0029 decision 44). Cases: `Test::RunDeviceLossTest` on a texture-view scene (identical bytes) and an injected out-of-memory creation.

**M. Stats and perf:**
- `RenderStats` appends, after M47's `Underwater` and M49's four foliage fields (phase 9's ledger), `TextureViews` (rendered this render), `SkippedTextureViews` (slots waiting for their interval), `DroppedTextureViews` (past the cap, or not created) and `TextureViewCameras` (the slots' cameras, in slot order).
- `stats.get`'s view summary appends `textureViews`, `skippedTextureViews`, `droppedTextureViews` and `textureViewCameras` (UUID text), each described, after `underwater` and M49's four foliage fields; the Stats panel appends "Texture views: <n> rendered / <n> skipped / <n> dropped" after "Water" (`StatsPanel.cpp:194`) and M49's "Foliage".
- `PerformanceStats` appends `TextureViews` and `DroppedTextureViews` (the game view's), after M50's and M49's two each.
- Perf.py's `look` part (warning-only), on a generated `Assets/Perf/Minimap.scene` at 1920 x 1080: an island of props under a `Static` root, a Sky, a Rectangle water, a Foliage of 2,000 instances (M49), map icons on a `Minimap` layer, and a 256 x 256 Simple target at interval 4 shown by a raw image:
  - `cameraTarget/Minimap256/gpuMs`: the `TextureView0` row's GPU time on the frames it renders, budget 0.5 ms;
  - `cameraTarget/Minimap256/cpuMs`: its CPU time there, no budget (the brief's "its cost at 1080p measured").

**N. Scripts, automation and the editor:**
- **Scripts.** No function; the four generated proxies read and write every field (gate 4), with the generated shortcuts `Entity.CameraTarget`, `Entity.CameraLayers`, `Entity.RenderLayer` and `Entity.UiRawImage` (gate 2's `api:Entity.<Name>/read`). The chart's pan and zoom is a script writing `UvRect`.
- **Automation.** No method: 128 methods and 86 tools stay. `ui.tree`'s `UiTreeEntry` appends `RawImage {texture, camera, uvRect}` (null without one) after M53's `Lines` (phase 9's ledger; `PresentationText` is `Automation/Methods/UiMethods.h:83`), and the text form's short form `UiRawImage(<texture path | camera name>, uv x,y wxh)`. `project.getSettings` and `setSettings` cover the section generically.
- **The editor.** The generic inspector, in Add Component's Rendering and Ui groups. The Game view, captures and thumbnails show texture views through their renderers; the Scene view draws every layer.

**O. FeatureTest** (IdSeeds 4901 and 4902 in M52's block 4900-4999, the ledger's; every gate in each mode):
- **`CameraTargets.jsonl`** (4901; `Renderer` none) makes `CameraTargets.scene` and its suite, bound in `Suites.jsonl`, and gives `FeatureTest.eproj` `RenderLayers` {Default, Minimap, Monitor}:
  - **the scene:** a Primary camera with `CameraLayers` {Default, Monitor}; a top-down orthographic minimap camera (Simple, 128 x 96, interval 4, `CameraLayers` {Default, Minimap}); a Full security camera (256 x 144) shown by a World canvas's raw image; four more targets of sizes 16 to 64 shown by raw images (five cameras on screen with the minimap); icons under a `RenderLayer` "Minimap" root; a raw image with a `Texture`, `UvRect` (0.25, 0.25, 0.5, 0.5) and `Filter` Linear; one with `RaycastTarget` false. Every field leaf is off its default somewhere, and both `CameraTargetPath` values are used (gates 1 and 1b).
  - **the suite:** proxy reads and writes, out-of-range refusals (`Width` 8, `UpdateInterval` 0, a 33rd layer); the shortcuts (gate 2); a task pans `UvRect`; a pointer click on the raw image reaches its button; where `Application.GetStats().RenderAvailable` holds (the exported Release and Dist runs render headless), four rendered or skipped and one dropped, and after a camera's `CameraTarget` is removed none dropped.
- **`GoldenCameraTargets.jsonl`** (4902; `Renderer` none, `GoldenDirectories` `Assets/Scenes/GoldenCameraTargets` and `Assets/Materials/GoldenCameraTargets`) makes `CameraTargets.scene` for `Golden: CameraTargets`: a small island (a static root, a Rectangle water, a Sky, a shadowed sun), map icons only the minimap shows, a Screen canvas minimap zoomed by `UvRect`, a World canvas monitor showing a Full target, and a raw image naming a camera without a target (its `Color`).
- **No replay.** M52 is presentation; the soak gains two scenes.
- **Gates:** 1, 1b, 2, 4, 6 (the two fixtures), 7 (every description), 8 (`RenderLayers.Layers` off its default in `Tests/Data/Project/AllSettings.eproj` and the gate's gap fixture, observed in the play session's extraction request); nothing new for 3, 5 or 9.

**P. Python.** `Tests/Automation/test_camera_targets.py` (`require_gpu()`): a target camera and a canvas raw image naming it through `edit.batch`; the game view's `stats.get` reports `textureViews` 1, the camera in `textureViewCameras` and a `TextureView0` row; `ui.tree` reports `rawImage`; after the raw image is removed, 0 and no row; a `viewport.screenshot` of the game view where the raw image's rectangle is not its `Color`.

**Q. Documents:**
- **Architecture:** §5.3 (the four rows), §6.1 (the section), §8.2 (the members), §8.3 (the Deform stage's row, the rows' order (52), a "Texture views" paragraph, the layer filter), §8.13 (captures and bakes), §8.14 (the unregistered children), §13.7 (the stats, the readout, `ui.tree`'s `rawImage`, the codes), §15.5 (the scenes).
- **The Roadmap's M52 section; `Docs/Backlog.md`** §2 and §6 (decision 1), §6's rows `:279` (extended to the raw image), `:283` (a raw image takes no state tint) and `:289` (a World canvas showing a texture view is still unlit).
- **Header comments** of `RenderSnapshot.h`, `RenderStaticSet.h`, `UiDrawList.h`, `RenderExtraction.h`, `RenderPassDeclaration.h`, `SceneRenderer.h` and `UiPass.h`.
- **The skills:** game-building's `ui.md` (the raw image, the pan and zoom idiom) and `look.md` (the minimap recipe: a target camera, its layers, the Simple path, the interval, the cost); game-debugging's `SKILL.md` (the stats fields, the readout, a raw image that shows its colour) and `validation-codes.md`; golden-images' scene list. luau-gameplay's `SKILL.md` (46,933 of 49,152 bytes) is not touched.
- **The generated references.**

### 4. The research's questions, decided

The owner took the research's recommendations (ADR 0060, "The owner's answers" 8):
1. **S07 splits in two** (question 1): this milestone and M58.
2. **One layer per entity, inherited; a mask on cameras; no light layers** (question 7).
3. **Texture views reach UI only**, on Screen and World canvases (question 8).

The choices the research left open:
4. **The display encoding: the sRGB copy** (F), with no pipeline change; the decode flag is the fallback.
5. **Skinning twice: accepted** (§6). A child that skipped skinned items would leave the player's model off a minimap.
6. **The Simple path's exposure: the view's** (G), not the scene's manual EV (the research's), for M45's nights.
7. **Lights and 2D lights carry no mask.** The research gave `Light2DItem` one; lights are not layered (ADR 0060 decision 1), and the two kinds stay alike.
8. **`PlanarReflectionItem` carries no mask:** a mirror is a candidate only through its mesh's draw, which the filter already decides.
9. **Children are unregistered** (F), the research's registered children being impossible inside a release.
10. **Bakes draw the primary camera's layers** (K), so the game's map icons stay out of its probes.
11. **Shadow casters follow the view's mask** (the research's), which takes `ShadowCasterView::LayerMask` in `ShadowPass` (M49's file in phase 9, ADR 0060 decision 8; M52's regions: `ShadowCasterView::LayerMask` after `Wind`, `ShadowPass.h:75-79`, and the cell test in `PrepareStaticFaces`, `:729`, before the buckets).

### 5. Approvals

None. Nothing is downloaded or vendored: the fixtures are built-in meshes and materials made by the scaffolds.

### 6. Determinism, platforms and goldens

- **Determinism.** No committed hash moves: the four components are new, no tracked scene holds them, and project settings reach neither the state hash nor a replay's fingerprint (`PlaySession.cpp:2362-2412`, `ReplayData.h:166-167`: the builder confirms it with the games suite's halves, ADR 0060 decision 6). `UiRawImage.RaycastTarget` enters the UI block only in scenes that hold one. Nothing the renderer does is hashed.
- **`project.upgrade`.** The section changes every `.eproj`'s canonical form:
  - `MakeValidationFixtures.py`'s canonical default project and FeatureTest's `Scaffold/Baseline/FeatureTest.eproj` carry the key (M32's way);
  - `Tests/Data/Project/AllSettings.eproj` and `Tests/Data/CoverageGaps/Gate8/AllSettings.eproj` set it off its default;
  - the audited demos (Rolling Ball, Tetris, Breakout, NativeTest) take it through a recorded `Editor --headless --project <P> --upgrade` at the landing, on the merged tree, once for the phase. Until then the games suite fails its upgrade dry run on M52's branch for them (ADR 0047 decision 12);
  - the provenance fixtures' `Mini.eproj` are audited statically and stay as they are (no case opens one in an editor: they hold 8 of today's 12 sections, a form no editor's save leaves, `test_audit_provenance.py`'s only editor builds a project of its own, `Tests/Automation/test_audit_provenance.py:5-7`, and `AuthoredFilesTests.cpp:112-113` exempts them as hand-edited audit inputs);
  - World Tree and Skerries upgrade in their own sessions (ADR 0060 decision 6).
- **Platforms.** Windows only is verified (ADR 0028 decision 10). No device feature; the copy is core Vulkan.
- **Goldens.** One new, `Golden: CameraTargets`: 64 → 65 on its branch, 66 after phase 9 (the ledger's count, with M49's `Foliage`). Every existing golden stays byte-identical against the setup's tree: no item is filtered without a layer, and a view without texture views records nothing new. A drift is a bug, never a golden update. The Stats panel's row may reach `EditorDesignSupporting1600x900`; the landing renders the six editor-UI goldens.
- **Fuzz.** No reader, no target (53). Seeds: `SceneSerializer`'s `Tests/Data/Scenes/AllComponents.scene` gains the four components, after M50's `SubScene` and M49's `Foliage`; `ProjectSerializer`'s seed project gains the section.

### 7. Process

- **One builder** in its own worktree, the three waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Frozen headers.** `RenderSnapshot.h`, `RenderStaticSet.h`, `UiDrawList.h` and `RenderPassDeclaration.h` change only as decision 3 names, as reviewed changes to frozen interfaces.
- **GPU discipline.** Only W52.2 and W52.3 use the GPU: filtered gpu, golden and automation runs, under the machine locks.
- **Checkpoint commits** run their targeted checks.
- **The landing.** Phase 9's one batch, in the train order the ledger fixes (M53, M50, M51, M49, M52), M52 last, with one merge review; the gate is `CI.py --require-clang-cl` (ADR 0060 decision 7). At its merge (adaptation commits, about 0.5 session, reviewed in the merge review): the `LayerMask` rule on M49's `FoliageItem` and foliage cells with its case; the filter over M49's draws in the shared functions, its test first; M50's context extraction and `EditorHostViewports::Extract` with the layer list; `rawImage` after M53's `lines`. Then the last lander's duties on the merged tree: `EngineVersionString` 0.10.0 and FeatureTest regenerated; the demos' recorded upgrades for the `RenderLayers` section (decision 6) with their provenance audits; the six editor-UI goldens rendered; the games suite's upgrade dry run; the references. The hardening runs once, at the program's last phase.
- **M49's item.** Whichever of M49 and M52 lands later adds `LayerMask` to the other's item (ADR 0060 decision 2); in phase 9's train order that is M52:
  - **M49 first (phase 9's train order):** at its merge M52 adds `LayerMask` to M49's item (`FoliageItem::LayerMask`, in `RenderSnapshot.h`; the foliage items' and cells' masks set in `RenderFoliage.cpp`), fills it from the Foliage's entity by `ResolveRenderLayerMask` in M49's extraction call (lazily, only in a scene that holds a `RenderLayer`, C) and adds M49's draws to the filter's list (I), so the filter covers the scatter through the cells; the case is M52's: "Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances" (gpu);
  - *If the order were swapped (M52 first):* at its merge M49 would set each foliage item's `LayerMask` from its `Foliage` entity by `ResolveRenderLayerMask`, OR it into its cells' `LayerMask`, and test it first in its cull and its casters;
  - either way a foliage instance takes its `Foliage` entity's layer, and a case of the later lander's proves it.
- **The version.** Only phase 9's last lander bumps `EngineVersionString` (ADR 0067 decision 4): M52 is phase 9's last lander, so it sets 0.10.0 and regenerates FeatureTest, which re-records every replay at 0.10.0 with its hash kept.

### 8. Reservation needs

Today's values are read at `998121a2`. "+" counts M52's own, on its branch. ADR 0060's "Phase 9 reservation ledger" is the rule: it gives the merged totals and places M52's entries last in the train order, after M53's, M50's, M51's and M49's.

| Allocation | Today (`998121a2`) | M52 |
|---|---|---|
| ADR | 0067, phase 9's setup | 0071 |
| Components, categories | 73 in 20 (`BuiltinComponentsTests.cpp:50`, `:838-840`) | +4, no category: `CameraTarget`, `CameraLayers`, `RenderLayer` after `Camera` (mid-list); `UiRawImage` after `UiImage` (mid-list): 77 on its branch (80 after phase 9). `COMPONENT_ORDER` (`MakeValidationFixtures.py:77-92`) likewise; `COMPONENT_VERSIONS` unchanged |
| Registry enums | — | `CameraTargetPath` {Simple, Full}, both in FeatureTest (gate 1b) |
| Validation codes | 85, the last `PHYSICS_BUOYANCY_INVALID` (`ProjectValidator.cpp:121-254`; `ProjectValidatorTests.cpp:1397-1400`, `:1482`) | +2 (Warnings): `RENDER_CAMERA_TARGET_INVALID`, `RENDER_LAYER_UNKNOWN`; array `CameraTargetDiagnosticCodes` (2) in the count line; `CheckCameraTargets` after `CheckWater` (`ProjectValidator.cpp:1821`) and M50's and M49's checks; fixture blocks after `MakeValidationFixtures.py:1139`'s and the earlier phase 9 landers' blocks: 87 on its branch (93 after phase 9) |
| Settings sections | 12 (`ProjectSettings.h:280-299`) | +1, `RenderLayers`, after `Ui` |
| Script namespaces, proxies | 22 (`Engine.d.luau:642-2670`); `PerformanceStats` 33 (`ScriptPerformanceStats.h:15-72`) | none; 4 proxies and 4 `Entity` shortcuts (generated); `PerformanceStats` +2 (`TextureViews`, `DroppedTextureViews`), after M50's and M49's: 35 on its branch (39 after phase 9) |
| `IScriptHost` | ends with `GetMusic` (`ScriptHost.h:260`) | none |
| Methods, MCP tools | 128, 86 | none; `UiTreeEntry` +`RawImage` after M53's `Lines` (phase 9's ledger; `PresentationText` is `UiMethods.h:83`) |
| Stats | `RenderStats` ends with `WaterSurfaces`, `Underwater` (`RenderStats.h:129-130`); view summary 43 (`StatsMethods.h:40-107`); panel's appended rows end with "Water" (`StatsPanel.cpp:194`; the shadow rows follow) | +4 `RenderStats` fields, +4 view fields (47 on its branch, 51 after phase 9), +1 panel row, each after M49's |
| Passes, rows, pipelines, programs | 38, 48 (`RenderPassDeclarationTests.cpp:128`), 91 (`:349`; `SceneRendererTests.cpp:477`), 36 | +1 declaration (`TextureViews`, Deform, before `Skinning`, `RenderPassDeclaration.h:194`), +4 rows after `Prepare`, 0 pipelines, 0 programs: 39, 52, 91, 36 |
| `ViewConstants`, `DrawConstants`, draw flags, `InstanceRecord` | 512, 16 bytes; 1 to 32; 208 bytes | unchanged |
| Snapshot | last member `Waters` (`RenderSnapshot.h:1045`) | `CameraData::LayerMask` (after `DeltaTime`); `LayerMask` last in seven item types and `UiWorldCanvas`; `RenderTextureViewPath`, `TextureViewItem` and the constants before `RenderSnapshot`, after M49's `FoliageLayerItem` and `FoliageItem`; `TextureViews` last, after M49's `Foliage`; `FoliageItem::LayerMask` (the `LayerMask` rule); `RenderStaticCell::LayerMask` after `Dissolving`; `UiDrawKind::RawImage`, `UiDrawItem`'s three members after `CaretByte`, `UiNoTextureView`; `SnapshotHeaders` unchanged (4) |
| Goldens | 64 (`Tests/Golden/nvidia-62x/`) | +1, `Golden: CameraTargets`: 65 on its branch (66 after phase 9) |
| Perf metrics | 11 budgets (`Scripts/Lib/perf.py:58-61`); 7 parts (`Scripts/Perf.py:126`) | `cameraTarget/Minimap256/gpuMs` (0.5) and `cameraTarget/Minimap256/cpuMs` (none), in `look`: 12 budgets on its branch (16 after phase 9, the last of phase 9's in `BUDGETS`); `test_perf.py` cases |
| Fuzz targets | 53 (`Tests/Data/Fuzz/Targets.json`) | none; two seeds extended |
| FeatureTest | 118 scaffolds, highest IdSeed 4502; 124 suites, 32 replays, 116 scenes | +2 scaffolds (`CameraTargets.jsonl` 4901, `GoldenCameraTargets.jsonl` 4902 in M52's block 4900-4999, the ledger's, listed after M49's), +1 suite, no replay, +2 scenes; the `.eproj` and its baseline carry `RenderLayers` |
| `EngineVersionString` | 0.9.0 (`Core/BuildId.h:39`) | 0.10.0, as phase 9's last lander |
| `AssetType`, handles, `PlaySessionPhase`, state-hash blocks, formats | as phase 8 left them | none |

**Contended files and M52's regions** (line numbers at `998121a2`):
- **With M49** (M49 lands fourth and owns these for phase 9, ADR 0060 decision 8 and its phase 9 ledger; M52 appends its regions, and in each shared loop M52's layer test comes first, before the item resolves through the cache and before M49's `ResolveMeshDrawDistance`):
  - `RenderSnapshot.h` (above; after M49's `FoliageLayerItem`, `FoliageItem` and `Foliage`, and `FoliageItem::LayerMask`, the `LayerMask` rule);
  - `Scene/RenderExtraction.{h,cpp}` (the request, `ExplicitRenderCamera`, `FindPrimaryCamera` `:733-745`, the camera, the lazy mask beside `getWorld` `:892-898`, `RefreshStaticSet`'s call `:878`, `FoliageItem::LayerMask` in M49's call, the texture views after `AppendUiDrawItems` `:1129-1130`);
  - `SceneRenderer.cpp` (`PrepareViewDraws` `:927`, the casters `:1994-2028` and `casterView`'s mask, the selection after them, `RecordPrepareStage`'s end after `PreparePlanarReflections` `:2112`, `RecordDeformStage` `:2325`, the terrain, water, sprite, particle and text records, the `RenderStats` fill lines after M47's and M49's);
  - `SceneRendererStatic.cpp` (the cell and item tests in `AppendStaticViewDraws`, first in its loops, so M49's foliage counters count only the cells the test lets through; `PrepareStaticShadows` `:671-686`; `CollectSelectedStaticItems` `:688`, beside M49's foliage skip);
  - `ShadowPass.{h,cpp}` (M49's file in phase 9, ADR 0060 decision 8; M52's regions: `ShadowCasterView::LayerMask` after `Wind`, `ShadowPass.h:75-79`, and the cell test in `PrepareStaticFaces`, `:729`, before the buckets, so a face's M29 signature hashes only the casters it draws);
  - `Renderer/SelectionPass.cpp` (the test first in `PrepareDraws`' loop, `:250`, before M49's `:258`);
  - `Private/SceneRendererState.h` (the slots, after M49's frame foliage range);
  - `Renderer/RenderFoliage.cpp` (M49's, new: every foliage `MeshDrawItem`'s and foliage cell's `LayerMask`, the `LayerMask` rule);
  - M52's own, with M49's small hunk: `RenderStaticSet.h` (`:36-52`; M49's comment only) and `ProbeCapture.cpp` (`TextureViews` cleared after `:393`; M49's `Foliage` comment beside M43's, `:366`).
- **M50's** `Scene.{h,cpp}` (`RefreshStaticSet`'s list, `Scene.h:241`), `PlaySession.cpp` (the request's `RenderLayers`, `:1530`), `Scene/RenderContextExtraction.cpp` (the context scenes' layer list, for their items' and cells' masks) and `Editor/Private/EditorHostViewports.cpp` (`request.RenderLayers` after `:304`).
- **With M53:** `UiMethods.{h,cpp}` (`RawImage` after M53's `Lines`, and the text form's `UiRawImage(...)`); `UiRegistration.cpp` (`UiRawImage` after `UiImage`, beside M53's `UiText.Wrap` description).
- **M52's alone in phase 9:** `Scene/RenderStaticCache.{h,cpp}` (the masks, the `RenderLayer` signals, the list); `Scene/RenderLayers.{h,cpp}` (new); `UiDrawList.h`, `UiExtraction.cpp` (`:204-246`), `UiInteraction.cpp` (`:79-91`), `UiPass.{h,cpp}` (M58 follows in phase 10); `SceneRenderer.h` (the specification `:155-160`); `SceneRendererQueries.cpp` (`OnSubmitted`, `:110`); `SceneRendererRecovery.cpp` (the kept flag after `:80`); `RenderPassDeclaration.h`; `ViewportCapture.cpp:61`; `EditorOverlay.cpp:332`; `RenderingRegistration.cpp`; `ProjectSettings.{h,cpp}`; the other hosts and `ThumbnailCache.cpp`; `LightingBake.cpp` (the Explicit mask); `CheckCameras` in `ProjectValidator.cpp`.
- **Shared, append-only:** `BuiltinComponents.{h,cpp}`, `BuiltinComponentsTests.cpp`; `ProjectValidator.cpp` (both tables, `CheckCameraTargets`; `CheckCameras` is M52's), `ProjectValidatorTests.cpp`, `MakeValidationFixtures.py`, `Tests/Data/Validation/README.md`, the `validation-codes` page; `RenderStats.{h,cpp}`, `StatsMethods.{h,cpp}`, `StatsPanel.cpp`, `ScriptPerformanceStats.h`, `SessionStatistics.cpp`, `Bindings/Application.cpp` and their tests; `RenderPassDeclarationTests.cpp`; `Tests/Data/Scenes/AllComponents.scene`; `Tests/Data/Project/AllSettings.eproj` and the gate 8 fixture; `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `test_perf.py`; FeatureTest's `Scaffolds.json`, `Suites.jsonl` and baseline `.eproj`; the demos' `.eproj` (the landing's recorded upgrade); Architecture, the Roadmap, the Backlog and the skills. The generated references are regenerated, never merged.

## Acceptance

The Roadmap's M52 acceptance, each a named test or check:
- "RenderLayers: an entity takes the nearest RenderLayer on itself or an ancestor, Default without one"
- "RenderLayers: an undeclared name draws in Default, and a camera ignores it"
- "RenderExtraction: drawn items carry their entity's layer mask and the camera its CameraLayers' mask"
- "RenderExtraction: a scene without RenderLayer or CameraLayers extracts as before"
- "RenderExtraction: a texture view is listed once per camera a drawn raw image names, in canonical order"
- "RenderExtraction: a camera with a CameraTarget is never the primary camera"
- "RenderStaticCache: a RenderLayer write rebuilds only the cells of its subtree's static items"
- "UiExtraction: a raw image draws its texture over its UV rectangle, or its colour without a source"
- "UiInteraction: a raw image with RaycastTarget catches the pointer"
- "TextureViews: a texture view renders on its interval's renders, staggered by slot"
- "ProjectValidator: RENDER_CAMERA_TARGET_INVALID reports a Primary target camera, a raw image's camera without a target and both sources set"
- "ProjectValidator: RENDER_LAYER_UNKNOWN reports a layer name the project does not declare"
- "LightingBake: a bake draws only the layers its scene's primary camera draws"
- "RenderPassDeclarations: the texture views come first in the Deform stage with a row per slot"
- "TextureViews: a texture view's image equals a capture through its camera" (gpu; a Simple view against a capture with the Simple path's post and shadows, a Full one against a plain capture; a scene with a static root, a Sky and a water)
- "TextureViews: a raw image of a texture view at 1:1 reads back its texels unchanged" (gpu)
- "TextureViews: an entity on a layer the camera leaves out draws in no pass and casts no shadow in its view" (gpu)
- "TextureViews: a texture view leaves its view's TAA and exposure history unchanged" (gpu)
- "TextureViews: a view keeps a texture view's image between its interval's renders" (gpu)
- "TextureViews: a view renders at most four texture views, and a raw image past the cap draws its colour" (gpu)
- "TextureViews: a raw image inside a texture view draws its colour" (gpu)
- "TextureViews: a Simple texture view is exposed by its view's adapted exposure" (gpu)
- "TextureViews: a texture view scene renders the same bytes after a device loss" (gpu)
- "TextureViews: a texture view that runs out of memory falls back for the render, which returns the error" (gpu)
- "ViewportCapture: two captures of a texture view scene are byte-identical whatever the interval" (gpu)
- "Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances" (gpu; at M52's merge over M49, the `LayerMask` rule)
- `Golden: CameraTargets`, with every existing golden byte-identical.
- `test_camera_targets.py` passes; the `CameraTargets` suite passes in the editor, Release and Dist.
- Perf.py's `cameraTarget/Minimap256/gpuMs` within 0.5 ms, and `cameraTarget/Minimap256/cpuMs` recorded (warning-only).

**S07's "How the game will check it"** (part 1):
- **A 256 x 256 minimap updated 15 times a second, turning with the camera, with icons only it shows; its cost at 1080p measured; a screenshot.** "an entity on a layer the camera leaves out draws in no pass…", "a view keeps a texture view's image between its interval's renders" (interval 4), the golden's minimap, Perf.py's two metrics and `stats.get`'s `TextureView0` row, and `test_camera_targets.py`'s screenshot. Turning: the target camera turns. Round: M58's `UiMask`.
- **The chart pans and zooms with the mouse and the stick:** `UvRect`, "a raw image draws its texture over its UV rectangle…" and the suite's pan; the input is the game's script.
- **The compass rose, the mask and rotated widgets:** M58's (phase 10).

## Risks

- **Per-view CPU.** A texture view re-culls the dynamic items and the static cells by its camera (S16 measured Prepare at about 0.9 µs an entity a view), and M49's foliage cells, which each child prepares once per version and holds (W52.3's record gives a child's CPU memory). Mitigations: the layer test first, Simple by default, the interval, M43's cell cull. The cpu metric measures it.
- **The view override.** Prepare and the stages read the snapshot's camera, post and flags in many places (`SceneRenderer.cpp`, `SceneRendererReflections.cpp`); the override must reach every one, or a child draws with its view's camera. The equality case and the wave review check them line by line; one session is at risk.
- **Byte identity.** The masks reach every pass; without layers each test passes everything. W52.2 runs the filtered golden suite before its checkpoint, and the gate runs all of it.
- **The sRGB copy.** If validation refuses the copy between the two formats, the decode flag changes the Ldr quads' shader (decision 4).
- **Recovery.** Unregistered children must leave nothing alive after the parent's release (the device's `GpuResourceTracker` check); the loss case proves it.
- **GPU memory** of four children at 2048 x 2048; the size cap bounds it.
- **Contention with M49:** Prepare, the static set and `ShadowPass` in one phase; the regions above are small and named, and the `LayerMask` rule covers both orders.
- **The upgrade:** the games suite fails on the branch until the landing's recorded upgrade; the landing runs it once.
- **The game's part:** icons go under a `RenderLayer` root with `CastShadows` false where wanted, the main camera takes `CameraLayers`, the minimap camera a Simple target at interval 4, and the round frame waits for M58. These go to the Skerries session through the product owner.

## The W52.1 record

W52.1 makes decision 3 exact for the components, the settings section, layer resolution, extraction and validation, and fixes, M42's way, what W52.2 builds on: the component fields, `CameraData::LayerMask`, the items' `LayerMask`, `TextureViewItem`, `RenderStaticCell::LayerMask`, `UiDrawItem`'s members, the `TextureViews` declaration with its rows and no recording, and `RenderStats`' fields. Nothing reads them in the renderer until W52.2, so every image stays byte-identical.

- **The components** (`Scene/Components/`; each version 1, the default flags):
  - `CameraTargetComponent.h`: the registry enum `CameraTargetPath` {`Simple`, `Full`}, each value described; `CameraTarget {uint32_t Width = 256; uint32_t Height = 256; uint32_t UpdateInterval = 1; CameraTargetPath Path = Simple}`, `Requires<Camera>`, Width and Height in [`MinTextureViewSize`, `MaxTextureViewSize`] = [16, 2048] (unit px), UpdateInterval in [1, `MaxTextureViewInterval`] = [1, 60] (unit frames), as field ranges (every write path refuses past them).
  - `CameraLayersComponent.h`: `CameraLayers {std::vector<std::string> Layers = {"Default"}}`, `Requires<Camera>`; a type validator refuses more than `MaxRenderLayers` (32) names, with its `Generate` hook cutting a random list to 32.
  - `RenderLayerComponent.h`: `RenderLayer {std::string Layer = "Default"}`, no requirement.
  - `UiRawImageComponent.h`: `UiRawImage {TypedAssetHandle<AssetType::Texture> Texture; UUID Camera (EntityRef); glm::vec4 UvRect = (0, 0, 1, 1); glm::vec4 Color = 1 (a Color field in [0, 1]); UiImageFilter Filter = Point; bool RaycastTarget = true}`, `Requires<UiRect>`, `Excludes<UiImage>`, and `UiImage` `Excludes<UiRawImage>` back. `UvRect` takes the field range [-16, 16] on every component and a type validator `UvRect`'s z and w (width and height) of at least 1/4096 (`MinUiRawImageUvSize`), its `Generate` hook raising them to it.
  - Order (`BuiltinComponents.h`, `RenderingRegistration.cpp`, `UiRegistration.cpp`): `CameraTarget`, `CameraLayers`, `RenderLayer` after `Camera`; `UiRawImage` after `UiImage`: 77 components in 20 categories. `Camera.Primary`'s description adds "a camera with a CameraTarget never renders the game view".
- **The settings section** (`Project/ProjectSettings.{h,cpp}`): `RenderLayersSettings {static constexpr uint32_t MaxRenderLayers = 32; std::vector<std::string> Layers = {"Default"}}`, registered as the struct "RenderLayersSettings" and the field `ProjectSettings::RenderLayers` ("RenderLayers") after `Ui`; `ValidateRenderLayers` and `GenerateRenderLayers` are `SortingLayers`' rules with their own messages ("render layer"). `RenderLayersTests.cpp` static-asserts `RenderLayersSettings::MaxRenderLayers == MaxRenderLayers` (Project cannot include the Renderer header). `CurrentVersion` stays 1.
- **The hosts** copy the section into `RenderExtractionRequest::RenderLayers` (declared after `SortingLayers`) at the eight places of the Context: `PlaySession.cpp`'s `ExtractGameView` and `EditorHostViewports.cpp`'s `Extract` (one line each, M52's region in M50's files, the lead's answer of 2026-11-26), `EditorHostThumbnails.cpp`, `ViewportPickMethods.cpp`, `ScreenshotMethods.cpp`, `FeatureTestRunner.cpp`, `RuntimeApp.cpp` and `LightingBake.cpp`. `ThumbnailCache.cpp`'s `QualityKey` hashes the render layers after the sorting layers, each list's length then each layer's length and bytes, through `GetRenderLayers`.
- **Layer resolution** (`Scene/RenderLayers.{h,cpp}`): `FindRenderLayerBit(layer, layers)` (1 << its index among the first 32, 0 for an undeclared name), `ResolveRenderLayerMask(entity, layers)`, `ComputeCameraLayerMask(camera, layers)` and `HasRenderLayers(scene)` (one view emptiness check). The constants live in `RenderSnapshot.h`: `MaxRenderLayers` (32), `DefaultRenderLayerMask` (1), `AllRenderLayers` (all bits). A camera whose `CameraLayers` names only undeclared layers, or none, draws nothing (mask 0).
- **The snapshot** (`RenderSnapshot.h`, `RenderStaticSet.h`, `UiDrawList.h`, frozen-header changes, each in its header paragraph): `CameraData::LayerMask` (`AllRenderLayers`) after `DeltaTime`; `uint32_t LayerMask = DefaultRenderLayerMask` last in `MeshDrawItem`, `TextItem`, `SpriteItem`, `TilemapItem`, `ParticleEmitterItem`, `TerrainItem` and `WaterItem`; `MinTextureViewSize`, `MaxTextureViewSize`, `MaxTextureViewInterval`, `RenderTextureViewPath` {Simple, Full} and `TextureViewItem {CameraData Camera; uint32_t Width = 256; uint32_t Height = 256; uint32_t UpdateInterval = 1; RenderTextureViewPath Path = Simple}` before `RenderSnapshot`; `std::pmr::vector<TextureViewItem> TextureViews` last (the snapshot's own container, initialized from its resource). `RenderStaticCell::LayerMask` (0) after `Dissolving`. `UiDrawKind::RawImage` appended; `UiDrawItem::Texture` (`AssetHandle`), `TextureView` (`UiNoTextureView`, the uint32 maximum) and `UvRect` (vec4, (0, 0, 1, 1)) after `CaretByte`; `UiWorldCanvas::LayerMask` (1, spelled as the literal since `RenderSnapshot.h` includes `UiDrawList.h`; a `static_assert` beside `DefaultRenderLayerMask` ties them).
- **Extraction** (`RenderExtraction.{h,cpp}`, `UiExtraction.cpp`):
  - `ExplicitRenderCamera::LayerMask` (`AllRenderLayers`) after `ClearColor`; the Primary and Entity sources take `ComputeCameraLayerMask`, Explicit its own.
  - `FindPrimaryCamera` skips a camera holding `CameraTarget`.
  - Items: `layered = HasRenderLayers(scene)` once a view; each drawn entity's mask lazily beside `getWorld` (`getLayer`), `DefaultRenderLayerMask` when not layered. Particle emitters take it on every emitter item `AppendParticleItems` appends.
  - World canvases: after `AppendUiDrawItems`, in a layered scene, each `UiWorldCanvas::LayerMask` from its canvas entity (`ResolveWorldCanvasLayers`). `AppendUiDrawItems`' signature is unchanged (its other caller, `ui.tree`'s Ui pass measurement, needs no mask).
  - Raw images: `AppendUiDrawItems` gives a `UiRawImage` (beside the `UiImage` branch; the two exclude each other) a `RawImage` item with no widget tint, `Texture` null when `Camera` is set (the camera wins), `UvRect`, `Filter` and `Color`.
  - `TextureViews` (`ExtractTextureViews`, after the World canvases' layers): the drawn raw-image items (skipping a World canvas's whose `LayerMask` misses the view's camera), their `UiRawImage.Camera`s that name an effectively enabled entity holding a `Camera` and a `CameraTarget`, unique, in canonical order; each `TextureViewItem::Camera` is `MakeEntityCameraData` at the target's size with **no PixelPerfectCamera** (a new `pixelPerfect` parameter, decision 1's out-of-scope output), with its own `ComputeCameraLayerMask` and empty temporal inputs; each raw image's item takes its view's index.
- **The static cache** (`RenderStaticCache.{h,cpp}`, `Scene::RefreshStaticSet(std::span<const std::string> renderLayers = {})`, the default for the existing callers and tests): `Refresh(renderLayers)` keeps the list (`m_RenderLayers`) and `m_Layered`; a list that differs while the scene holds a `RenderLayer` makes the refresh a full pass; `RenderLayer`'s `on_construct`, `on_update` and `on_destroy` (`OnRenderLayerChanged`) make the next refresh a full pass; `MakeStaticItem` resolves the item's mask when layered; `FindItemDifference` compares `LayerMask`, so the full pass rebuilds only the cells whose masks changed; `RebuildCell` ORs the cell's mask; the Debug full-rebuild check compares each cell's `LayerMask`.
  - **Departure (form):** decision 3C has a structural change recompute "the items under a root whose canonical segment a structural change dirtied". The scene keeps no record of which segments a change dirtied once its order is rebuilt, and a reparent with its world kept reaches no world-change list for the moved subtree's descendants, so after the structure revision moved in a layered scene the cache resolves every held item's mask again (`RefreshLayerMasks`, a walk up its ancestors an item) and dirties only the cells whose masks changed. A scene without a `RenderLayer` does none of it. Recorded in `Docs/Backlog.md` §6 (M52's entry).
- **Validation** (`Scene/CameraTargetValidation.{h,cpp}`): `RenderCameraTargetInvalidCode`, `RenderLayerUnknownCode`, `CameraTargetDiagnosticCodes` (2), `CameraTargetSceneIssue` and `FindCameraTargetIssues(scene, renderLayers)` over every entity, enabled or not, in canonical order (none when the scene holds none of the four components): a `CameraTarget` on a Primary camera (Component `CameraTarget`, no field); a `UiRawImage.Camera` naming a live entity without `Camera` or `CameraTarget` (Field `Camera`); a raw image with both sources (Field `Texture`); a `RenderLayer.Layer` (Field `Layer`) and each `CameraLayers.Layers` name, once a name (Field `Layers`), that the list does not declare. `ProjectValidator.cpp`: both tables after `PHYSICS_BUOYANCY_INVALID` (87 codes on the branch), `CheckCameraTargets` after `CheckWater`, `CheckCameras` leaving target cameras out. Fixtures: `MakeValidationFixtures.py`'s `COMPONENT_ORDER` (the four, the ledger's places), the canonical default project's `RenderLayers` key (every fixture's `Validation.eproj` regenerated), `RENDER_CAMERA_TARGET_INVALID` (a Primary target camera beside the baseline's camera, and a raw image showing the baseline's camera) and `RENDER_LAYER_UNKNOWN` (a `RenderLayer` "Minimap" and the baseline camera's `CameraLayers` {Default, Radar}).
- **Bakes:** `LightingBake.cpp`'s snapshot is now the public `ExtractLightingBakeSnapshot(editor, scene)` (`LightingBake.h`), so the CPU case reads it: its request copies the render layers and its Explicit camera takes the scene's primary camera's `ComputeCameraLayerMask` (every layer without one). `ProbeCapture.cpp`'s `MakeCaptureSnapshot` clears `TextureViews`; its faces keep the snapshot camera's `LayerMask` (`ProbeCapture.h`'s list says so).
- **Automation:** `ui.tree`'s `UiTreeEntry::RawImage` is a `VariantValue`, null without a raw image, else the JSON of the registered struct `UiTreeRawImage {texture, camera, uvRect}` (texture: the reference path, or the handle without one; camera: the id; both empty for none). **Departure (form):** decision 3N names `RawImage {texture, camera, uvRect}` (null without one); the registry reflects no `std::optional` of a struct, so the nullable struct takes `session.info`'s `scene` form, a Variant holding the struct's JSON (serialized through `SerializeResult` after the entries are written). The outline's short form is `UiRawImage(<texture path without "Assets/" | camera name, or the id's first 8 digits>, uv <x>,<y> <w>x<h>)`, `none` without a source. On the branch `rawImage` follows `presentationText`; the landing puts it after M53's `lines`.
- **The pass declaration and the stats** (`RenderPassDeclaration.h`, `RenderStats.h`): `TextureViews` (Deform, first, before `Skinning`; rows `TextureView0` to `TextureView3`, no pipeline, program or target): 39 declarations, 52 rows, 91 pipelines. `RenderStats` appends `TextureViews`, `SkippedTextureViews`, `DroppedTextureViews` (uint32) and `TextureViewCameras` (`std::vector<UUID>`) after `Underwater`, unfilled until W52.2.
- **Seeds and fixtures:** `Tests/Data/Scenes/AllComponents.scene` gains a target camera with `CameraLayers`, a `RenderLayer` root and a `UiRawImage`; `Tests/Data/Project/AllSettings.eproj` and `Tests/Data/CoverageGaps/Gate8/AllSettings.eproj` set `RenderLayers` {Default, Minimap, Monitor}; `Tests/Data/SettingsObservation/Project/Assets/Scenes/Main.scene`'s Back sprite takes `RenderLayer` "Monitor", and "ProjectSettings: every AllSettings.eproj value is observed by its consumer" observes `/RenderLayers/Layers` in the play session's extraction (the sprite's mask is bit 2).
- **FeatureTest at this checkpoint:** registering the four components adds coverage entries only W52.3's `CameraTargets` suite covers (gates 1, 1b, 2, 4, 7 for the four components and `CameraTargetPath`), and the baseline `.eproj` takes the section with W52.3's `Scaffold.py` run, so the feature suite is red at W52.1's and W52.2's checkpoints in every mode, as M43's W43.1 was (decision 2 schedules FeatureTest in W52.3).
- **Tests** (Acceptance names verbatim):
  - `RenderLayersTests.cpp`: "RenderLayers: an entity takes the nearest RenderLayer on itself or an ancestor, Default without one", "RenderLayers: an undeclared name draws in Default, and a camera ignores it", "RenderExtraction: drawn items carry their entity's layer mask and the camera its CameraLayers' mask", "RenderExtraction: a scene without RenderLayer or CameraLayers extracts as before", "RenderExtraction: a texture view is listed once per camera a drawn raw image names, in canonical order", "RenderExtraction: a camera with a CameraTarget is never the primary camera", "RenderStaticCache: a RenderLayer write rebuilds only the cells of its subtree's static items".
  - `UiExtractionTests.cpp`: "UiExtraction: a raw image draws its texture over its UV rectangle, or its colour without a source"; `UiInteractionTests.cpp`: "UiInteraction: a raw image with RaycastTarget catches the pointer".
  - `ProjectValidatorTests.cpp`: "ProjectValidator: RENDER_CAMERA_TARGET_INVALID reports a Primary target camera, a raw image's camera without a target and both sources set", "ProjectValidator: RENDER_LAYER_UNKNOWN reports a layer name the project does not declare", and the count and order lines.
  - `LightingBakeTests.cpp`: "LightingBake: a bake draws only the layers its scene's primary camera draws" (CPU, through `ExtractLightingBakeSnapshot`; the GPU filter of W52.2 then keeps the masked items out of every face).
  - `RenderPassDeclarationTests.cpp`: "RenderPassDeclarations: the texture views come first in the Deform stage with a row per slot", and the 52-row order.
  - `UiMethodsTests.cpp`: "UiMethods: ui.tree reports a raw image's texture, camera and UV rectangle, and null without one".
  - `BuiltinComponentsTests.cpp`: 77 components and the four names in place.
- **The review** (one pass of the staged diff against `Docs/ReviewChecklist.md`): 4 findings, all fixed: two designated `TextComponent` initializers that left `Font` without an initializer and an unused variable in `RenderLayersTests.cpp` (clang-tidy's naming step); five lines of `MakeValidationFixtures.py` past 120 columns; `RENDER_LAYER_UNKNOWN` reported each undeclared name of one `CameraLayers` as its own finding on one site, which the validator's diagnostic ids merge into one, so it now reports one finding naming each name once (the header, the case and the skill's row say so); a comment line of `RenderSnapshot.h`'s containers paragraph past the wrap width.
- **Runs** (2026-11-29 and 30, on `milestone/m52`):
  - Debug build: 0 warnings.
  - unit, Debug, unfiltered, sharded (`--parallel 4`): 5,651 passed (48 child targets skipped).
  - unit, Debug, targeted after the review's fixes (`RenderLayers:*`, `RenderExtraction:*`, `RenderStaticCache:*`, `ProjectValidator: RENDER_*`, `Validation:*`, `BuiltinComponents:*`, `SceneSerializer:*`, `ProjectSettings:*`, the `LightingBake` and `ui.tree` cases): 146 passed.
  - `Lint.py`, `Lint.py --self-test` (39 of 39), `Format.py --check`, `GenerateDocs.py --config Debug --check` and every `Tests/Data/Generate/*.py --check`: passed.
  - No GPU run: nothing W52.1 adds renders.

## Before milestone completion

- [x] W52.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W52.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W52.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: phase 9's batch in the ledger's train order, the `LayerMask` rule with M49 applied, the merge review's findings fixed, the demos' recorded upgrades and audits, FeatureTest regenerated, every golden byte-identical against main's build, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture, the Roadmap, the skills, the Backlog (§2, §6) and the generated references describe what landed.
- [ ] S07 part 1's "How the game will check it" met in the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above.
