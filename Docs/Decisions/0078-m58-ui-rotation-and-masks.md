# 0078 — M58 UI rotation and masks

- **Status:** accepted, the milestone's plan and record, in phase 10 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M58's builder amends this record on `milestone/m58` as each wave lands, in "The W58.1 record" to "The W58.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-11-30.
- **Decided by:**
  - the product owner: the program, M58's design default and its gate (ADR 0060 decisions 2, 4 and 7), S07's split (decision 2's departures) and the research's recommendations (ADR 0060, "The owner's answers" 8);
  - the lead: the waves, the design defaults below, the research's open choices (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `8338a426`, engine 0.10.0, with phase 10's setup (`Docs/Decisions/0073-phase-10-setup-follow-ups.md`) to land before the fork. Every value this record calls today's was read at `8338a426`. The setup touches M58 in one place only: Perf.py's GPU samples taken in a fixed power state (its item 3), which M58's GPU metric uses (decision 3I). Its other items (`Sky.slang`, `EnvironmentBaker`, `BloomPass`, `DepthPyramidPass`, `PlanarReflectionPass`) are files M58 does not touch. `Docs/Backlog.md`'s lines are cited at phase 10's documents commit (`4ad300c1`), after its §1 rows, so four lines past those at `8338a426` from its line 55 on.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17; ADR 0051;
  - ADR 0060 decisions 2, 4, 6, 7, 8 and 9, and its owner's answer 8;
  - ADR 0071 (M52: `UiRawImage`, texture views, `UiPassFilter`), ADR 0072 (M53: `ui.tree`'s `lines`), ADR 0073 (the setup's Perf sampling);
  - ADR 0033 decisions 4 to 7, 22 to 24, 48 to 51 and 57 (M22's UI, World canvases, `LdrDepth`); ADR 0013 decision 11 (the frozen `TextRenderer`); ADR 0029 decision 10 (the QuadBatcher); ADR 0043 decision 5 (presentation text);
  - Architecture §5.3, §5.7, §8.3, §8.4, §11.5, §13.5, §13.7, §15.4 and §15.5.
- **Brief:** Skerries' S07 (`Projects/Skerries/Design/EngineTasks/S07-RenderTexturesAndUi.md`), part 2: Expected items 4 (UI rotation) and 5 (masks). Items 1 to 3 landed with M52 in phase 9.
- **Research:** `bin/Reviews/P8/research/ui.md`, its S07 section, milestone B (`:189-223`), re-verified at `8338a426`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** The minimap is round and turns with the camera; the compass rose and the chart's player arrow turn; FeatureTest-style screenshots of a mask and a rotated widget, with focus and clicks landing on the rotated button. Expected: rotation about the rect's pivot, inherited by children, hit testing included; a widget that clips its children to a circle or to an image's alpha.
- **What the engine has today** (each checked at `8338a426`):
  - **No rotation.** `UiRect` holds anchors, pivot, position, size and `ClipChildren` (`Scene/Components/UiRectComponent.h:22-32`; registered `Scene/Registration/UiRegistration.cpp:215-238`).
  - **Layout** is a pure function with IEEE-exact operations only (`Scene/UiLayout.h:55-58`), run in the fixed step's `UiLayout` phase and the frame's `FrameUiLayout` (`Session/PlaySession.h:132`, `:142`) and by render extraction per view. A node is an axis-aligned `Min`/`Max` and a pixel `UiClipRect` (`UiLayout.h:65-85`); `PlaceUiRect` places it in its parent's rectangle (`Scene/UiLayout.cpp:198-208`); a clipping element (`ClipChildren`, a scroll view, a text input) hands its descendants the intersection of its rectangle's pixels (`:418-423`); `Visible` is the rectangle, clip and scene image covering a pixel (`:406-416`).
  - **Interaction.** A pointer target is hit when the point lies in `[Min, Max)` and in its clip (`Scene/UiInteraction.cpp:100-110`), the topmost in draw order (`:148-161`); navigation measures rectangle centres (`:141-144`, `:265-313`); a slider reads the pointer along its slide rectangle's axis in canvas pixels (`Scene/UiWidgets.cpp:120-148`), a scroll view drags by the pointer's move (`:308-314`; `Scene/UiSystem.cpp:253-292`); World canvases are hit in their own pixels along the primary camera's ray (`UiInteraction.cpp:415-498`), with `DetMath` for the field of view (`:399`).
  - **The draw list.** `UiDrawItem` is an axis-aligned rectangle with `Clipped` and `Clip` (`Renderer/UiDrawList.h:118-162`); a World canvas's items are in its pixels (`:105-115`). `UiDrawList.h` is one of the four snapshot headers Scene may include.
  - **The Ui pass.** Screen items draw through the QuadBatcher's `Ldr` pipeline and the TextRenderer's on-top glyph runs, clipped by a scissor; a World canvas's items are cut on the CPU to their clip and the canvas, "exact for these axis-aligned quads" (`Renderer/UiPass.h:43-57`; `Renderer/UiPass.cpp:459-541`), then drawn through `LdrDepth` and the depth-tested text pipeline with the canvas's matrix (`UiPass.cpp:710-768`). The recorder builds each quad's corners from `Min`/`Max` (`:727-734`).
  - **QuadBatcher.** A `QuadDraw` takes four arbitrary corners (`Renderer/QuadBatcher.h:108-114`); five pipelines (`:198`), targets Hdr, Ldr, HdrLit, Normals and LdrDepth (`:95-104`); its scissor's comment already names "masked UI" as a client (`:135-138`); `PSLdr` encodes with the sRGB OETF (`Resources/Shaders/Passes/Quad.slang:112-117`).
  - **TextRenderer.** Two pipelines (`Renderer/TextRenderer.h:125`), frozen by M8's contract (`:47-48`); a glyph run places axis-aligned glyph quads in NDC on the CPU, or in the world by its `World` matrix (`Renderer/TextRenderer.cpp:584-611`; `TextGlyphRun`, `TextRenderer.h:93-108`); a screen vertex's z is 0 (`Resources/Shaders/Passes/Text.slang:53-57`).
  - **No stencil.** `SceneDepthFormat` is D32, reverse-Z, without stencil (`Renderer/SceneTargetFormats.h:17-18`).
  - **DetMath** gives `SinCos` (`Core/DetMath.h:49-51`); Lint bans CRT transcendentals and glm's rotations on the simulation path (`Scripts/Lint.py:1703-1710`).
  - **Counts.** 91 pipelines (`Tests/Source/Engine/Renderer/RenderPassDeclarationTests.cpp:404`; `SceneRendererTests.cpp:477`, `:485-486`): the `QuadBatcher` declaration 5 (`Renderer/RenderPassDeclaration.h:269`), `Text` 2 (`:307`), `Ui` none of its own (`:311`).
  - **Observation.** `ui.tree`'s `UiTreeEntry` ends with M52's `RawImage` (`Automation/Methods/UiMethods.h:103`; registered `UiMethods.cpp:878`); `Ui.GetRect` returns `{Min, Max, Canvas}` (`Scripting/Bindings/Ui.cpp:227-230`).
  - **The editor.** `PickUiElement` tests axis-aligned rectangles (`Editor/Source/EditorCore/Ui/UiAuthoring.cpp:235-250`); the UI preview outlines with `AddRect` and gives the selected element eight handles (`Editor/Source/Editor/Ui/UiAuthoringOverlay.cpp:124`, `:158`, `:202`, `:215`). `Docs/Backlog.md:314` schedules rotation for M58.
- **Phase 9's work that M58 builds on:**
  - **M52 (ADR 0071):** `UiRawImage` (a texture or a texture view over a `UvRect`), `UiDrawKind::RawImage`, `UiPassQuad::TextureView`, `UiPassFilter` (a texture view's renderer draws World canvases only) and `UiWorldCanvas::LayerMask`. A mask over a raw image is the round minimap; a texture view's image is opaque.
  - **M53 (ADR 0072):** UAX #14 breaking and `ui.tree`'s `lines`, both in the element's unturned rectangle, which M58 keeps.
- **Corrections to the brief** (to the Skerries session through the product owner at the phase's end):
  - **Rotation is a component.** `UiRotation {Angle}` on the element, not a `UiRect` field, so no scene that lacks it re-hashes; there is no scale.
  - **A mask is a component on any element,** not a widget: `UiMask {Shape, ShowGraphic}` clips the element's descendants, not the element itself. The round minimap is an element with an Ellipse `UiMask` above the raw image (and its icons).
  - **Masks nest to the nearest one** (ADR 0060 decision 4): an element takes the shape of its nearest mask; the masks above it bound it by their boxes.
  - **An Image mask** takes its element's image's alpha; a 9-sliced image masks as stretched (Simple); its hit test is its rectangle.
  - **The compass:** a rose turns through `UiRotation`; a compass strip pans through M52's `UvRect`, with no repeat wrap (M52's §2 row). Turn the rose in `OnFixedUpdate` from the simulated camera: a frame-phase write of `Angle`, like any frame-phase write of scene data, reaches the state hash.
  - **The editor** outlines a turned element turned and moves it; it is resized in the inspector.

## Decisions

### 1. Scope

S07 part 2, as one milestone M58 in phase 10 (ADR 0060 decision 2, "any"). It delivers:
- `UiRotation` and `UiMask`, and the registry enum `UiMaskShape`;
- turned layout (DetMath), bounds, clips and the nearest mask in the layout table;
- hit tests, navigation and widget drags through turns and masks, on Screen and World canvases;
- turned quads and glyph runs, and four masked pipelines (the masked twins of the Ui pass's four), over images, raw images, texts and carets;
- the editor's turned outlines and picks; `ui.tree`'s turn, corners and mask;
- one validation code, a golden, a perf metric, a replay and FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing):
- UI scale and skew;
- resizing a turned element with the preview's handles;
- masks nested beyond the nearest (each mask's shape per fragment);
- image-alpha hit testing;
- an Image mask through a Sliced image's 9-slice;
- feathered (wider than a pixel) or inverted masks;
- a presentation rotation (a frame-paced angle outside the state hash, M28's presentation text's form);
- a script read of a turned element's corners (`Ui.GetRect` stays the unturned rectangle);
- pixel snapping of turned corners.

**Accepted at landing** (§6):
- An element takes only its nearest mask's shape; the masks above it bound it by their boxes.
- An Image mask is hit-tested by its rectangle (layout reads no asset, ADR 0033 decision 6); a raw image showing a camera masks by its rectangle (its texture view is opaque).
- A turned quad's edges are the rasterizer's: the Ui pass draws after FXAA without multisampling; a soft edge comes from a mask or the image's own alpha.
- A container places its children by their unturned rectangles; scroll-into-view, `TextBounds` and `lines` use the unturned rectangle.
- The editor's UI preview gives a turned element the Move handle only (`Docs/Backlog.md:314`, reworded).

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 10 | M58 | UI rotation and masks | S07 part 2 | "any" (ADR 0060 decision 2): **fourth** in phase 10's fixed train order (M55, M56, M57, M58, M54; ADR 0060's phase 10 ledger), with no adaptation at its merge beyond the shared lists' appends; its four masked pipelines land at 95 before M54's four, which set the totals to 99 | phase 10's batch gate, `CI.py --require-clang-cl` | ~7 (W58.1 ~2.5, W58.2 ~3, +0.5 at risk, W58.3 ~1.5) |

One builder, on `milestone/m58` in `D:/Engine/.claude/worktrees/m58`, works the waves in order. No contract (ADR 0060 decision 7).
- **W58.1, the components, layout, interaction and extraction (CPU; ~2.5):**
  - the two components, `UiMaskShape`, `UiTransform`, the layout's transforms, bounds, clips and masks;
  - hit tests, navigation, the slider's and scroll view's drags, the editor's pick;
  - `UiDrawItem`'s members and `UiDrawList::Masks` in extraction, the annotations; the plan's runs (CPU half of the Ui pass);
  - `ui.tree`'s fields, the validation code and its fixture, the CPU cases.

  Its first checkpoint fixes what a contract would freeze, M42's way: the component fields, `UiTransform`, `UiLayoutNode`'s, `UiDrawItem`'s and `UiPassRun`'s members, `UiDrawMask` and `UiDrawList::Masks`. The renderer-side members (`QuadBatchTarget`'s values, `UiMaskConstants`, `DrawMask`, `TextGlyphRun`'s) come with their pipelines in W58.2. Nothing records a turned or masked draw until then, so every image stays byte-identical.
- **W58.2, the masked pipelines and the turned draws (GPU; ~3, +0.5 at risk):** the four pipelines and their entries, the turned quads and glyph runs on both canvases, the World canvases' per-fragment clip, image masks, the editor's turned outlines, device loss, the gpu cases, a filtered golden run proving the 66 existing goldens byte-identical.
- **W58.3, coverage, tools and documents (~1.5):** FeatureTest's scaffolds (suite, replay, golden), the golden image, the Python case, Perf.py's metric, Architecture, the Backlog, the skills and the generated references.

### 3. Design defaults: M58 UI rotation and masks

**What M58 adds:** two components and one registry enum; four pipelines and four shader entries; one shared struct; snapshot-header members (`UiDrawItem`, `UiDrawList::Masks`); three `ui.tree` fields; one validation code; one golden; one perf metric; one replay.

**What it does not add:** a namespace, function, method or callback, an `IScriptHost` member, an automation method or MCP tool, a settings section, an `AssetType`, a `PlaySessionPhase`, a render stage, pass or stats row, a program, a `ViewConstants`, `DrawConstants` or `InstanceRecord` member, a draw flag, a `RenderStats` or `stats.get` field, a state-hash block, a format version, a fuzz target, a module or a vendored library.

**A. The components** (each version 1, serialized, script-visible, editor-visible, removable; every field described):
- `UiRotation` (category Ui, after `UiRect` in `UiRegistration.cpp:215-238` and `BuiltinComponents.h:125`; requires `UiRect`): `Angle`, float degrees, default 0, any finite value (unit "deg", as `BoxCollider2D.Angle`, `Physics2DRegistration.cpp:101-102`). The element turns clockwise on screen (x right, y down) about its pivot point (`UiRect.Pivot`, `UiRectComponent.h:14-15`), with its descendants.
- `UiMask` (Ui, after `UiRotation`; requires `UiRect`): clips the element's descendants, not the element, to a shape.
  - `Shape`: registry enum `UiMaskShape` {`Rectangle`, `Ellipse`, `Image`}, default `Rectangle`: the element's rectangle; the ellipse inscribed in it; the alpha of the element's own image (its `UiImage` frame stretched over the rectangle, or its `UiRawImage` texture over its `UvRect`).
  - `ShowGraphic`: bool, default true; false: the element's own `UiImage` or `UiRawImage` draws nothing, yet still masks and still catches the pointer by its `RaycastTarget`.

**B. Layout** (`Scene/UiLayout.{h,cpp}`; frozen M22 header, reviewed changes):
- `UiTransform {glm::vec2 X = (1, 0); glm::vec2 Y = (0, 1); glm::vec2 Offset = (0, 0)}` maps a point p of an element's frame to `X p.x + Y p.y + Offset`. It lives in `Renderer/UiDrawList.h` beside `UiClipRect` (Scene reaches it through the snapshot header, as it reaches `UiClipRect`); a rotation's inverse is its transpose, IEEE-exact.
- `UiLayoutNode` appends `Transform` (its rectangle's frame to its canvas's pixels; the identity without a turn on it or an ancestor), `BoundsMin`, `BoundsMax` (the box of its four turned corners; its rectangle unturned) and `Mask` (the element whose mask shapes it, null for none).
- **The arithmetic.** `Min` and `Max` are computed exactly as today, in the frame of the parent's rectangle. A node's transform is its parent's (the identity for a top-level element) turned by its own `Angle` about its pivot point. Its rotation is the sum of its chain's angles, reduced exactly to [0°, 360°) (`std::fmod`, an exact operation) and taken as exact 0 and ±1 at a whole number of quarter turns, else through `DetMath::SinCos` of the radians, once per node; the rest is IEEE-exact. `UiLayout.h:55-58`'s rule names DetMath. A chain without a `UiRotation` takes today's code path, so its table is byte-identical.
- **Bounds, visibility and clips.** `Visible` tests the bounds instead of the rectangle. Every clipping element (`ClipChildren`, a scroll view, a text input, and a `UiMask` of any shape) intersects its bounds' pixels into the clip it hands down (`UiLayout.cpp:418-423`). Unturned, bounds are the rectangle.
- **The nearest mask.** A rotation that is a whole number of quarter turns keeps a rectangle axis-aligned; any other is oblique. An element's `Mask` is the nearest element above it in its canvas whose clip a box cannot express: a `UiMask` of shape Ellipse or Image, or a clipping element (a Rectangle `UiMask` included) whose rotation is oblique. An unturned or quarter-turned Rectangle `UiMask` clips exactly as `ClipChildren` does, through the box. The masks above the nearest bound the element by their boxes alone.
- PixelSnap snaps `Min` and `Max` as before; turned corners are where the turn puts them.

**C. Interaction** (`Scene/UiInteraction.cpp`, `UiWidgets.cpp`, `UiSystem.cpp`; IEEE-exact, canonical order):
- **A point is over a node** when, mapped into the node's frame by its inverse transform, it lies in `[Min, Max)`; when it lies in the node's clip (today's pixel test); and, with a `Mask`, when it lies inside that element's shape in that element's frame: a Rectangle or an Ellipse exactly (the ellipse by products and comparisons, no square root), an Image by its rectangle. An unturned, unmasked node keeps today's test (`UiInteraction.cpp:100-110`). World canvases apply the same test in their pixels.
- **Navigation** measures the turned centres (the transform of the rectangle's centre, `:141-144`).
- **Drags.** A slider maps the pointer into its slide rectangle's frame before it measures (`UiWidgets.cpp:137-144`). A scroll view turns the pointer's move by the inverse of its rotation (`:308-314`). `DragOrigin` stays in canvas pixels, so the `ui` hash block keeps its form.
- **The editor's pick** (`PickUiElement`) uses the same test.

**D. Extraction** (`Scene/UiExtraction.cpp`; `Renderer/UiDrawList.h`, a frozen snapshot header, appended):
- `UiDrawItem` appends `Transform` (its node's) and `Mask`, an index of `UiDrawList::Masks` or `UiNoMask` (the uint32 maximum).
- `UiDrawList::Masks` (appended; allocated from the list's resource): one `UiDrawMask` per masking element a drawn item names, in the table's order. Each holds `{UUID Element; UiDrawMaskShape Shape; glm::vec2 Min, Max; UiTransform Transform; AssetHandle Sheet; uint32_t Frame; AssetHandle Texture; glm::vec4 UvRect}`:
  - an Image shape's source is its element's `UiImage` sheet and frame, or its `UiRawImage` texture and `UvRect`;
  - one with no image (a null sheet, a raw image without a texture, a raw image showing a camera) is a Rectangle;
  - an oblique clipping element is a Rectangle.
- With `ShowGraphic` false the masking element's own image item is not appended.
- The annotations (`:318-358`) outline a turned element by the box of its turned corners.

**E. The Ui pass** (`Renderer/UiPass.{h,cpp}`):
- **The plan.** Each item is planned in its own frame, as today. `UiPassRun` appends `Transform` and `Mask`, an index of `UiPassPlan::Masks`: the resolved masks, each with its shape, frame, image and the image's texture rectangle (a sheet frame's resolved as `PlanImage` resolves it). Runs split where either changes. An unturned, unmasked item's quads, glyphs and runs are today's.
- **Screen canvases.** A turned run's quad and glyph corners are its transform's; its clip stays the scissor, exact per pixel; a masked run records through the masked twins.
- **World canvases.** An unturned, unmasked item is cut on the CPU as today (`UiPass.cpp:459-541`). A turned or masked item is not cut: its run keeps the item's clip within the canvas's rectangle, in canvas pixels, and records through the masked twins, which test it per fragment. The CPU cut is exact only for axis-aligned quads (`UiPass.h:45-47`).
- **The renderers' inputs.** `QuadBatchInputs` appends `Mask` (a `const DrawMask*`, null unmasked). `TextGlyphRun` appends `Transform` (in pixels, applied to the glyph corners before the NDC mapping or before `World`) and `Mask`. Both are reviewed changes of frozen headers (`TextRenderer.h`, ADR 0013 decision 11, as M22's `World`; `QuadBatcher.h`, ADR 0029 decision 10, as M22's `LdrDepth`). `DrawMask {UiMaskConstants Constants; nvrhi::ITexture* Image}` is a new header, `Renderer/DrawMask.h`.
- Carets turn and mask with their text; capture annotations draw unmasked, as today.

**F. The masked pipelines** (`QuadBatcher`, `TextRenderer`, `Quad.slang`, `Text.slang`, `Shared/UiMaskConstants.h`):
- **Four twins.** Each is the masked twin of one pipeline the Ui pass records with, with its target, blending and depth state: `QuadBatchTarget::LdrMasked` (Ldr's) and `LdrDepthMasked` (LdrDepth's), appended (`QuadBatcher.h:95-104`; `PipelineCount` 5 to 7); TextRenderer's `TextOnTopMasked` and `TextTestedMasked` (`PipelineCount` 2 to 4).
- **Entries.** Quad gains `VSMasked` and `PSLdrMasked`; Text gains `VSMasked` and `PSMasked`. Programs stay 36.
- **The vertex entries** compute each vertex's mask coordinate (the mask's unit square) and canvas coordinate (its canvas's pixels) from its batch-space position through `UiMaskConstants`' affine rows: scene pixels for screen quads, NDC for screen glyphs, world space on a World canvas. One shader serves both canvases, and the coordinates interpolate exactly, perspective-correct on a World canvas, whose world-to-canvas rows the CPU takes from the canvas's matrix as `MapUiPointerToCanvas` does (`UiInteraction.cpp:439-450`).
- **The fragment entries** multiply the alpha by the shape's coverage times the clip's:
  - the shape: Rectangle and Ellipse analytic, smoothed over one pixel by the coordinate's derivative; Image the mask image's alpha, sampled bilinearly over `ImageRect`; None 1;
  - the clip: 1 inside `ClipRect` (canvas pixels), else 0; unbounded on a Screen canvas, whose scissor clips.
  - A coverage of 1 multiplies exactly, so inside its mask a masked twin draws its unmasked twin's bytes.
- **`UiMaskConstants`** (`Resources/Shaders/Shared/UiMaskConstants.h`, 112 bytes): `MaskX`, `MaskY`, `CanvasX`, `CanvasY`, `ClipRect`, `ImageRect` (float4 each), `Shape`, three padding uints. A volatile constant buffer, written per masked record.
- **Layouts.** Quad's masked layout binds t0, t1 (the mask image; the white texel without one), s0, s1 (bilinear, clamp), b1 (`UiMaskConstants`; the Ldr targets bind no fog) and the push constants. Text's adds t1, s1 and b2 to its own. The registers are fixed at W58.1's checkpoint.
- **Placement.** Created at startup by their owners, `SceneRendererPipelines`' QuadBatcher and TextRenderer, with their constant buffers (the placement rule, `UiPass.h:32-35`; an out-of-memory creation is §8.14 item 7's); a device loss recreates them through those owners.
- Unturned, unmasked UI keeps today's pipelines, scissors and CPU cuts.

**G. Validation** (`Scene/UiMaskValidation.{h,cpp}`: `FindUiMaskIssues(scene)`, its own array `UiMaskDiagnosticCodes` (1)):
- `UI_MASK_INVALID` (Warning, not fixable): an Image `UiMask` on an element with no image to mask by (no `UiImage` or `UiRawImage`, a null `Sheet`, a raw image without a `Texture` or showing a `Camera`): it masks by its rectangle.
- Appended to both tables after `RENDER_LAYER_UNKNOWN` (`ProjectValidator.cpp:280`, `:650-654`) and M57's `ANIMATION_IK_INVALID`, before M54's two; `CheckUiMasks` after `CheckCameraTargets` (`:2055`), the phase's only new call in `CheckScene` (M57's check runs inside `CheckAnimation`, M54's inside `FindTerrainSceneIssues`).
- Its fixture from `MakeValidationFixtures.py`, its `validation-codes` row and its §13.7 row.

**H. Scripts, automation and the editor:**
- **Scripts.** No function. The generated proxies `UiRotation` and `UiMask` read and write every field (gate 4), with `Entity.UiRotation` and `Entity.UiMask` (gate 2). `Ui.GetRect`'s description (`Bindings/Ui.cpp:227-230`) says `Min` and `Max` are the rectangle before its turn.
- **Automation.** No method: 129 methods and 87 MCP tools stay. `UiTreeEntry` appends, after M52's `RawImage` (`UiMethods.h:103`; registered after `UiMethods.cpp:878`):
  - `Rotation` (float, degrees: the sum of its chain's angles, 0 unturned);
  - `Corners` (four points in the pixels of `Rect`: its rectangle's top-left, top-right, bottom-right and bottom-left corners where they are drawn);
  - `Mask` (the id of its nearest mask's element, empty for none).

  The outline's short forms are `UiRotation(<angle>)` and `UiMask(<shape>)`, with `UiMask(<shape>, hidden)` when `ShowGraphic` is false. `Rect`, `Clip`, `TextBounds` and `lines` keep their meaning: the unturned rectangle, the clip's box.
- **The editor.** The generic inspector (Add Component's Ui group). The UI preview (`UiAuthoringOverlay.cpp`):
  - outlines a turned element as its turned rectangle, and an unturned one exactly as today (`AddRect`, `:124`, `:215`), so the editor goldens hold;
  - picks by the turned rectangle (`PickUiElement`);
  - gives a turned element the Move handle only, its drag mapped into its parent's frame; it is resized in the inspector.

**I. Stats and perf:**
- **No stats field.** The `Ui` row's draws count the masked records; `ui.tree` reports turns and masks.
- **Perf.py's `look` part** (warning-only), on M52's generated `Assets/Perf/Minimap.scene` (`Scripts/Perf.py:400-402`): the Hud's 256 x 256 `Minimap` raw image goes below an element with an Ellipse `UiMask` and a ring image, with 16 turned icon images below the mask and a compass rose that a script of the scene turns every tick.
  - `ui/RoundMinimap/gpuMs`: the `Ui` row's GPU time, budget 0.1 ms (UNVERIFIED until W58.3 measures it on `nvidia-62x`), sampled in the fixed GPU state of phase 10's setup (ADR 0073 item 3): through the setup's `gpu_metric`, whose `GpuSample`s carry the frame's `Bloom` reference row (`GPU_REFERENCE_PASS`) and drop a slow-state sample; M52's Minimap scene is already a GPU metric there. The builder re-reads the setup's `Scripts/Perf.py` and `Scripts/Lib/perf.py` on the fork base (UNVERIFIED until `p10s-perf` lands).
  - M52's two `cameraTarget/Minimap256` metrics keep their workload: the texture view is unchanged.

**J. FeatureTest** (IdSeeds 5501 to 5503 in M58's block 5500-5599, phase 10's ledger's blocks by milestone number; the scaffolds listed after M57's, fourth in the train order; every gate in each mode):
- **`UiRotationMasks.jsonl`** (`Renderer` none) makes `UiRotationMasks.scene` and its suite `Assets/Tests/UiRotationMasks/UiRotationMasks.test.luau`, bound in `Suites.jsonl` (`Isolation` Case, every mode):
  - **the scene:** a Screen canvas with a button turned 30° and its label, a panel at -15° holding an icon at 45° (nested turns), a quarter-turned slider, an Ellipse mask over a raw image of a `Texture` with turned icons crossing its edge, an Image mask (`ShowGraphic` false) of `MaskShape.png`, a `ClipChildren` list turned 20°, a Rectangle `UiMask` on an unturned panel; a World canvas with a turned, Ellipse-masked button and text. Every field leaf off its default somewhere, every `UiMaskShape` value used (gates 1 and 1b).
  - **the suite:** proxy reads and writes and the shortcuts; a tap (`Test.InjectMouse`) at the turned button's turned corner clicks it, and one at its unturned rectangle's corner outside the turn does not; a tap inside the ellipse's box but outside the ellipse reaches nothing masked; Right navigation focuses the turned button by its turned centre; the quarter-turned slider follows a drag along its turned axis; on the World canvas a tap through the camera reaches the masked button only inside the mask; where `Application.GetStats().RenderAvailable` holds, `Test.Screenshot`.
- **`UiRotationMasksReplay.jsonl`** records `UiRotationMasks.replay` through its recording suite `Record.UiRotationMasks` (Editor only): the taps and the drag above. It verifies at one hash in Debug, Release and Dist and fails without its input.
- **`GoldenUiRotationMasks.jsonl`** (`Renderer` none; `GoldenDirectories` `Assets/Scenes/GoldenUiRotationMasks` and `Assets/Textures/GoldenUiRotationMasks`) writes `UiRotationMasks.scene` for `Golden: UiRotationMasks`: the round minimap (a raw image of `Rgba.png` zoomed by `UvRect` below an Ellipse mask, with turned icons), a 30° button and its label, nested turns, the Image mask, a turned clip, and a turned, masked World canvas under the HUD. Its test also renders the scene without its `UiRotation`s and without its `UiMask`s, checks that each changes it, and that two captures are byte-identical.
- **The fixture.** `MaskShape.png` (64 x 64 RGBA, a shape in its alpha), generated by `Tests/Data/Generate/MakeTextureFixtures.py` (checked by its `--check`) and copied byte-identical into `Scaffold/Sources/Textures/`.
- **Gates:** 1, 1b, 2, 4, 6 (the fixture), 7 (every description); nothing new for 3, 5, 8 or 9.

**K. Python.** `Tests/Automation/test_ui_rotation_masks.py`: a canvas with a turned button and an Ellipse mask through `edit.batch`; `ui.tree` reports `rotation`, `corners` and `mask`; in play, an `input.inject` click at a turned corner presses the button and one outside the turn does not; with `require_gpu()`, a `viewport.screenshot` whose pixel outside the ellipse, inside its box, shows what is behind the mask.

**L. Documents:**
- **Architecture:** §5.3 (the two rows), §5.7 step 1b (hit tests through turns and masks), §8.3 (the Ui row: turns, masks, the masked twins), §8.4 (`UiMaskConstants` and the masked layouts), §11.5 (`Ui.GetRect`'s rectangle before its turn), §13.5 and §13.7 (`ui.tree`'s fields and short forms, the code), §15.4 (the golden), §15.5 (the scene's row).
- **The Roadmap's M58 section; `Docs/Backlog.md`** §2 and §6 (decision 1), §6's row `:314` reworded (rotation built; the preview moves, not resizes, a turned element), and a new §6 row (a container places its turned children by their unturned rectangles; scroll-into-view, `TextBounds` and `lines` use the unturned rectangle).
- **Header comments** of `UiLayout.h`, `UiInteraction.h`, `UiDrawList.h`, `UiPass.h`, `QuadBatcher.h`, `TextRenderer.h` and `RenderPassDeclaration.h`.
- **The skills:**
  - game-building's `ui.md` (`UiRotation`, `UiMask`, the round minimap's element order, the compass in `OnFixedUpdate`) and `look.md` ("Minimaps and monitors": the round frame);
  - game-debugging's `SKILL.md` (an element missing outside its mask, `ui.tree`'s `mask`) and `validation-codes.md`;
  - golden-images' scene list.
  - luau-gameplay's `SKILL.md` is not touched.
- **The generated references.**

### 4. The research's questions, decided

The owner took the research's recommendations (ADR 0060, "The owner's answers" 8):
1. **S07 splits in two** (question 1): M52 in phase 9, this milestone in phase 10.

The choices the research and ADR 0060 decision 4 left open:
2. **Four masked pipelines, not two.** ADR 0060 decision 4's "two masked pipelines" is the research's, for Screen canvases only (`ui.md:210`). Masks must also work on World canvases, which draw through `LdrDepth` and the depth-tested text pipeline, so each of the Ui pass's four pipelines gets its twin. Rejected: two depth-tested twins with Screen UI placed at the near plane (a convention no pass has, to save two pipelines); a stencil (D32 has none, and a stencil target would change every UI framebuffer).
3. **The mask is evaluated from affine rows of the batch-space position,** not from `SV_Position` through an inverse (the research's). The research's way needs a homography on a World canvas; the rows serve both canvases with exact interpolation.
4. **Rotation sums the chain's angles,** evaluated once per node through `DetMath::SinCos`, with whole quarter turns exact. Composing the matrices would make 30° + 60° inexact.
5. **A Rectangle mask or a clip that stays axis-aligned uses the scissor** (or a World canvas's CPU cut): exact, and byte-identical with `ClipChildren`.
6. **Turned elements in the editor: outline turned, Move only.** The research kept axis-aligned handles on the unturned rectangle, which would draw away from the element.
7. **An Image mask of a Sliced image masks as stretched** (§2 row).
8. **No presentation rotation** (§2 row): the rose turns in the fixed step.
9. **`Ui.GetRect` stays the unturned rectangle;** `ui.tree` reports the turned corners.
10. **A replay** (an addition to the research): a turn reaches `UiInput` in the fixed step, so the determinism suite verifies it.
11. **A GPU perf metric** (an addition): phase 10's setup expects UI to measure a GPU budget (ADR 0073, Context).

### 5. Approvals

None. Nothing is downloaded or vendored; the mask fixture is generated by a committed generator.

### 6. Determinism, platforms and goldens

- **Determinism.** No committed hash moves: the two components are new and no tracked scene holds them. A turn reaches the simulation through `UiInput`'s hit tests and drags in the fixed step, so the layout uses DetMath and IEEE-exact operations only, and a turned tree's table is pinned by a digest in both unit runs. The `ui` hash block keeps its form (`DragOrigin` in canvas pixels). `UiRotationMasks.replay` verifies at one hash in Debug, Release and Dist.
- **`project.upgrade`.** None: no settings section, no format version, no field on an existing component.
- **Platforms.** Windows only is verified (ADR 0028 decision 10). No device feature.
- **Goldens.** One new, `Golden: UiRotationMasks`: 66 to 67 on its branch, 70 after phase 10 with M54's three. Every existing golden stays byte-identical (the six editor-UI images included): unturned, unmasked UI takes today's code paths and pipelines. A drift is a bug, never a golden update.
- **Fuzz.** No reader, no target (54). Seed: `Tests/Data/Scenes/AllComponents.scene` gains `UiRotation` and `UiMask` ("SceneSerializer: 10,000 seeded mutations of a scene file never crash", `SceneSerializerTests.cpp:376`).

### 7. Process

- **One builder** in its own worktree, the three waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Frozen headers.** `UiDrawList.h`, `QuadBatcher.h`, `TextRenderer.h`, `UiLayout.h`, `UiInteraction.h` and `RenderPassDeclaration.h` change only as decision 3 names, as reviewed changes to frozen interfaces.
- **GPU discipline.** Only W58.2 and W58.3 use the GPU: filtered gpu, golden and automation runs, under the machine locks.
- **Checkpoint commits** run their targeted checks.
- **The landing.** Phase 10's one batch, in the train order the ledger fixes (M55, M56, M57, M58, M54), M58 fourth, with one merge review; the gate is `CI.py --require-clang-cl` (ADR 0060 decision 7). M58's merge needs no adaptation beyond the shared lists' appends; its pipeline totals stand at 95 (decision 8), and M54, the later, sets every count to 99 at its merge, its sentence after M58's in the declaration header's comment. It runs the UI unit cases, the filtered gpu cases at Vulkan 1.4 and 1.3, the filtered golden run (`UiRotationMasks` new; every other byte-identical, the UI goldens and the six editor-UI images included), `test_ui_rotation_masks.py`, `Scaffold.py` and `--check`, and the determinism suite. The last lander's duties (`EngineVersionString` 0.11.0, FeatureTest's regeneration, the demos' recorded upgrade) are M54's. The hardening runs once, at the program's last phase.

### 8. Reservation needs

Today's values are read at `8338a426`. "+" counts M58's own, on its branch. ADR 0060's "Phase 10 reservation ledger" is the rule: it gives the merged totals and places M58's entries fourth in the train order, after M55's, M56's and M57's and before M54's.

| Allocation | Today (`8338a426`) | M58 |
|---|---|---|
| ADR | 0073, phase 10's setup | 0078 |
| Components, categories | 80 in 20 (`BuiltinComponentsTests.cpp:54`; 20 distinct `.Category`s in `Scene/Registration/`) | +2, no category: `UiRotation`, `UiMask` after `UiRect` (mid-list; `BuiltinComponents.h:125`, `UiRegistration.cpp` after `:215-238`, `BuiltinComponentsTests.cpp` after `:845`): 82 on its branch, **85 after phase 10**. `COMPONENT_ORDER` (`MakeValidationFixtures.py:93`) likewise; `COMPONENT_VERSIONS` unchanged |
| Registry enums | — | `UiMaskShape` {Rectangle, Ellipse, Image}, every value in FeatureTest (gate 1b) |
| Validation codes | 93, the last `RENDER_LAYER_UNKNOWN` (`ProjectValidator.cpp:280`; `ProjectValidatorTests.cpp:1400-1405`, `:1499`) | +1 (Warning): `UI_MASK_INVALID`, after M57's `ANIMATION_IK_INVALID`; array `UiMaskDiagnosticCodes` (1) in the count line after M57's; `CheckUiMasks` after `CheckCameraTargets` (`ProjectValidator.cpp:2055`), the phase's only new call; its fixture block after `MakeValidationFixtures.py:1224`'s and M57's: 94 on its branch, **97 after phase 10** (M54's two last) |
| Settings sections | 13 (`Project/ProjectSettings.h:315`) | none |
| Script namespaces, proxies | 22 (`Engine.d.luau`, `Ui` at `:2806`); `PerformanceStats` as phase 9 left it (39) | none; 2 proxies and 2 `Entity` shortcuts (generated); `Ui.GetRect`'s description |
| `IScriptHost` | ends with `RequestSubScene` (`Scripting/ScriptHost.h:265`) | none |
| Methods, MCP tools | 129 (`Docs/Reference/Methods.json`), 87 (`Tools/MCP/catalog.json`) | none (129 and 87 after phase 10); `UiTreeEntry` +`Rotation`, `Corners`, `Mask` after `RawImage` (`UiMethods.h:103`, `UiMethods.cpp:878`) |
| Stats | `RenderStats`, `stats.get` (51 view fields), the Stats panel as phase 9 left them | none |
| Passes, rows, pipelines, programs | 39, 52 (`RenderPassDeclarationTests.cpp:130`), 91 (`:373`, `:404`, `:439`; `SceneRendererTests.cpp:477`, `:485-486`, `:497`, `:503`), 36 (`Shaders.json`) | 0, 0, **+4** (`QuadBatcher` 5 to 7, `RenderPassDeclaration.h:269`; `Text` 2 to 4, `:307`), 0: 39, 52, 95, 36 on its branch; **40, 53, 99, 37 after phase 10**, M54's declaration, row, four pipelines and program after M58's. "RenderPassDeclarations: the Lights2D pass declares one pipeline of its program and the QuadBatcher five" (`:383`, `:400-401`) renamed "... and the QuadBatcher seven" (amended, not weakened). Entries: Quad +`VSMasked`, `PSLdrMasked`; Text +`VSMasked`, `PSMasked` |
| `QuadBatchTarget` | Hdr, Ldr, HdrLit, Normals, LdrDepth (`QuadBatcher.h:95-104`) | +`LdrMasked`, `LdrDepthMasked`, appended |
| `ViewConstants`, `DrawConstants`, draw flags, `InstanceRecord` | 512, 16 bytes; 1 to 32; 208 bytes | unchanged; `QuadConstants` and `TextConstants` unchanged |
| Shared shader structs | `ShadersTests.cpp`'s list ends with `WaterDrawConstants` (`:871-880`) | +`UiMaskConstants` (`Shared/UiMaskConstants.h`, 112 bytes), after `WaterDrawConstants`: the phase's only new struct (M54 changes `TerrainConstants` and `TerrainDrawConstants` in place) |
| Snapshot headers | `UiDrawItem` ends with `UvRect` (`UiDrawList.h:161`); `UiDrawList` ends with `WorldCanvases` (`:190`); `RenderSnapshot.h` | `UiTransform`, `UiDrawMaskShape`, `UiDrawMask`, `UiNoMask`; `UiDrawItem::Transform`, `Mask` after `UvRect`; `UiDrawList::Masks` after `WorldCanvases` (M58 alone in `UiDrawList.h` this phase). `RenderSnapshot.h` untouched (M54's); `SnapshotHeaders` unchanged (4) |
| Goldens | 66 (`Tests/Golden/nvidia-62x/`) | +1, `Golden: UiRotationMasks`: 67 on its branch, **70 after phase 10** |
| Perf metrics | 16 budgets, 24 metrics (`Scripts/Lib/perf.py:65-69`); 9 parts (`Scripts/Perf.py:191`) | `ui/RoundMinimap/gpuMs` (0.1, UNVERIFIED), in `look` (no new part): 17 budgets, 25 metrics, 9 parts on its branch; **21, 31 and 12 after phase 10**, its budget after M56's and M57's in `BUDGETS`; `test_perf.py` cases |
| Fuzz targets | 54 (`Tests/Data/Fuzz/Targets.json`) | none; one seed extended |
| FeatureTest | 128 scaffolds, the highest IdSeed 5001 (`FontsFromText.jsonl`); 131 suites, 35 replays, 125 scenes | +3 scaffolds in M58's block 5500-5599 (the ledger's, by milestone number): `UiRotationMasks.jsonl` 5501, `UiRotationMasksReplay.jsonl` 5502, `GoldenUiRotationMasks.jsonl` 5503, listed after M57's; +1 suite and +1 recording suite, +1 replay, +2 scenes; after phase 10 141 scaffolds (the highest IdSeed 5503, M58's), 140 suites, 39 replays, 135 scenes |
| Fixture generators | 12 | none new; `MakeTextureFixtures.py` +`MaskShape.png` |
| `AssetType`, handles, `PlaySessionPhase`, state-hash blocks, formats, `EngineVersionString` | as phase 9 left them | none (0.11.0 is M54's, the last lander's) |

**Contended files and M58's regions** (line numbers at `8338a426`; the ledger's "Contended files" is the rule):
- **Shared, append-only:**
  - `BuiltinComponents.{h,cpp}`, `BuiltinComponentsTests.cpp` (the two names after `UiRect`, mid-list in Ui);
  - `ProjectValidator.cpp` (both tables, `CheckUiMasks`), `ProjectValidatorTests.cpp` (the count and order lines), `MakeValidationFixtures.py` (`COMPONENT_ORDER`, the block), `Tests/Data/Validation/`, the `validation-codes` page;
  - `Tests/Data/Scenes/AllComponents.scene`, `ScriptProxyTests.cpp`;
  - `Resources/Shaders/Shaders.json` (the Quad and Text programs' entries only, before M54's `Terrain` permutation and `TerrainShadow` program), `ShadersTests.cpp` (the struct list: `UiMaskConstants` after `WaterDrawConstants`, `:871-880`);
  - `RenderPassDeclaration.h` (frozen: the `QuadBatcher` count `:269`, `Text` `:307` and the total's comment `:176-192`), `RenderPassDeclarationTests.cpp` (`:373`, `:404`, `:439`; the "QuadBatcher seven" case, `:383`, `:400-401`) and `SceneRendererTests.cpp` (`:477`, `:485-486`, `:497`, `:503`): M58 sets the pipeline counts to 95; M54, the later lander, sets every count to 99 at its merge, with its declaration, its 53 rows and its sentence after M58's in the comment;
  - `Scripts/Perf.py` (the `look` part's Minimap generator, `minimap_ops` at `:1942-2011`, and the metric beside M52's, `:400-402`, `camera_target_cost` at `:896`), `Scripts/Lib/perf.py` (`BUDGETS` and its comment), `test_perf.py`; over the setup's item 3 sampling, M58's budget after M56's and M57's;
  - FeatureTest's `Scaffolds.json` and `Suites.jsonl` (after M57's entries);
  - Architecture, the Roadmap, the Backlog and the skills (game-building's `ui.md` and `look.md` over the setup's `look.md` line, game-debugging's two pages, golden-images' list before M54's three scenes). The generated references are regenerated, never merged.
- **M58's alone in phase 10:** `Scene/UiLayout.{h,cpp}`, `UiInteraction.{h,cpp}`, `UiSystem.cpp`, `UiWidgets.cpp`, `UiExtraction.{h,cpp}`, `Scene/UiMaskValidation.{h,cpp}` and the two component headers (new); `Registration/UiRegistration.cpp`; `Renderer/UiDrawList.h`, `UiPass.{h,cpp}`, `QuadBatcher.{h,cpp}`, `TextRenderer.{h,cpp}`, `DrawMask.h` (new); `Resources/Shaders/Passes/Quad.slang`, `Text.slang`, `Shared/UiMaskConstants.h` (new); `Automation/Methods/UiMethods.{h,cpp}`; `Scripting/Bindings/Ui.cpp` (a description); `EditorCore/Ui/UiAuthoring.{h,cpp}`, `Editor/Ui/UiAuthoringOverlay.{h,cpp}`; `Tests/Data/Generate/MakeTextureFixtures.py` and `Tests/Data/Assets/Textures/`; their tests. Phase 11's M60 changes `UiPass.cpp` after M58 (research `ui.md:469`, `:677`).

## Acceptance

The Roadmap's M58 acceptance, each a named test or check:
- "UiLayout: an element without a turn in its chain lays out as before, its transform the identity"
- "UiLayout: a UiRotation turns its element clockwise about its pivot, and its descendants with it"
- "UiLayout: a whole number of quarter turns rotates exactly"
- "UiLayout: a turned element's bounds decide its visibility and its descendants' clip"
- "UiLayout: an element takes the nearest Ellipse, Image or oblique mask above it, and an axis-aligned Rectangle mask clips as ClipChildren"
- "UiLayout: a turned tree's table matches its pinned digest" (both unit runs)
- "UiInteraction: a point hits a turned element only inside its turned rectangle"
- "UiInteraction: a masked element is hit only inside its nearest mask, an Image mask by its rectangle"
- "UiInteraction: directional navigation measures the turned centres"
- "UiWidgets: a turned slider follows the pointer along its own axis, and a turned scroll view drags along its own"
- "UiSystem: a pointer press at a turned button's corner clicks it"
- "UiExtraction: a turned or masked element's items carry its transform and its nearest mask"
- "UiExtraction: a mask whose ShowGraphic is false draws no image of its own and still masks"
- "UiPass: a run takes its item's turn and nearest mask, and splits where either changes"
- "UiPass: a World canvas's turned item keeps its clip for the masked pipelines instead of the CPU cut"
- "ProjectValidator: UI_MASK_INVALID reports an Image mask with no image to mask by"
- "UiMethods: ui.tree reports an element's rotation, its turned corners and its mask"
- "UiAuthoring: the preview picks a turned element by its turned rectangle"
- "RenderPassDeclarations: the QuadBatcher and the Text pipelines each have their masked twins"
- "RenderPassDeclarations: the Lights2D pass declares one pipeline of its program and the QuadBatcher seven" (amended, not weakened: "... and the QuadBatcher five", `RenderPassDeclarationTests.cpp:383`, renamed with its count)
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (its seed with `UiRotation` and `UiMask`)
- "UiPass: a quarter-turned image at integer scale reads back its texels turned" (gpu)
- "UiPass: a turned text draws its glyphs turned with its element" (gpu)
- "UiPass: an Ellipse mask draws inside its ellipse only, with a one-pixel soft edge" (gpu)
- "UiPass: a Rectangle mask that covers its descendants draws the same bytes as no mask" (gpu)
- "UiPass: an Image mask takes its image's alpha, and ShowGraphic false hides the image" (gpu)
- "UiPass: a turned clipping element clips its descendants to its turned rectangle" (gpu)
- "UiPass: a World canvas's turned and masked items are clipped to their clip and their canvas" (gpu)
- "UiPass: a device loss recreates the masked pipelines and a turned, masked UI draws the same image afterwards" (gpu)
- "TextureViews: a texture view under an Ellipse mask draws only inside it" (gpu)
- `Golden: UiRotationMasks`, with every existing golden byte-identical (66), the six editor-UI images included.
- `test_ui_rotation_masks.py` passes; the `UiRotationMasks` suite passes in the editor, Release and Dist; `UiRotationMasks.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `ui/RoundMinimap/gpuMs` within 0.1 ms (warning-only).

**S07's "How the game will check it"** (part 2; part 1 is M52's):
- **A 256 x 256 round minimap updated 15 times a second, turning with the camera, with icons only it shows; its cost at 1080p measured; a screenshot.** Round: "UiPass: an Ellipse mask draws inside its ellipse only…", "TextureViews: a texture view under an Ellipse mask draws only inside it" and the golden's round minimap. Cost: Perf.py's `ui/RoundMinimap/gpuMs` beside M52's two `cameraTarget/Minimap256` metrics. Screenshot: `test_ui_rotation_masks.py`'s. Rate, layers and turning are M52's (the target camera turns).
- **The compass rose turns with the camera; the chart pans and zooms.** "UiLayout: a UiRotation turns its element clockwise about its pivot…", "UiPass: a quarter-turned image…" and the golden's turned elements; the chart's pan and zoom is M52's `UvRect`, and its player arrow is a turned image.
- **FeatureTest-style screenshots of a mask and a rotated widget, focus and clicks landing on the rotated button.** `Golden: UiRotationMasks`; "UiInteraction: a point hits a turned element only inside its turned rectangle", "UiSystem: a pointer press at a turned button's corner clicks it", "UiInteraction: directional navigation measures the turned centres"; the `UiRotationMasks` suite's taps and focus, and its replay.

## Risks

- **Byte identity.** Turns and masks reach layout, extraction, the plan, both renderers and the editor's overlay. Every unturned, unmasked path must stay today's, the overlay's `AddRect` included. W58.1 adds no draw; W58.2 runs the filtered golden suite before its checkpoint, and the gate runs all of it.
- **Determinism.** A turn reaches the fixed step's hit tests: DetMath only, summed angles, exact quarter turns, the pinned digest in both unit runs, and the replay in the determinism suite.
- **Frozen interfaces.** Six frozen headers change (decision 7). Each change is an append, reviewed as M22's `World` and `LdrDepth` were.
- **Pipeline creation.** Four more startup pipelines (91 to 95), and with M54's four 99, add to every GPU test case's setup, which phase 8's gate measured at about 4.5 s a case against the Debug gpu run's 3,600 s per cap (ADR 0060, "The phase 8 gate"); phase 10 also adds about 15 gpu cases (M58's nine, M54's six) where phase 9 estimated about 2,810 s of the bound. The merge review compares the merged tree's filtered gpu times with phase 9's before the gate (the ledger's gate step).
- **The World canvas rows.** The world-to-canvas rows come from the canvas matrix, as the pointer's do; a degenerate canvas (zero scale) draws nothing. The masked case on a World canvas checks it.
- **Masked text.** Coverage multiplies the SDF's; the soft edge's derivative is the mask coordinate's, not the glyph's. The text case checks a glyph crossing an Ellipse's edge.
- **One session is at risk** in W58.2: the two renderers' masked paths and the World canvases' per-fragment clip.
- **The game's part.** The minimap's mask goes on an element above the raw image; the rose turns in `OnFixedUpdate`; a turned element is resized in the inspector. These go to the Skerries session through the product owner.

## The W58.1 record

W58.1 makes decisions 3A to 3D, 3G and 3H exact for the components, the layout, interaction, extraction, the plan's CPU half, validation, `ui.tree` and the editor's pick, and fixes, M42's way, what W58.2 builds on: the component fields, `UiTransform`, `UiLayoutNode`'s, `UiDrawItem`'s and `UiPassRun`'s members, `UiDrawMask`, `UiDrawList::Masks`, `UiPassMask` and `UiPassPlan::Masks`, and the masked layouts' registers. `RecordUiPass` reads none of the new members until W58.2, so every image stays byte-identical: no tracked scene holds either component, and an unturned, unmasked item plans exactly as before.

- **The components** (`Scene/Components/UiRotationComponent.h`, `UiMaskComponent.h`; each version 1, the default flags, `Requires<UiRect>`, category Ui after `UiRect` in `BuiltinComponents.h` and `UiRegistration.cpp`: 82 components in 20 categories on the branch):
  - `UiRotation {float Angle = 0}`, unit "deg", no range (any finite value, as `BoxCollider2D.Angle`; the reflection refuses a non-finite one).
  - The registry enum `UiMaskShape {Rectangle, Ellipse, Image}` (each value described) and `UiMask {UiMaskShape Shape = Rectangle; bool ShowGraphic = true}`.
- **`Renderer/UiDrawList.h`** (frozen snapshot header, appended, its header paragraph): `UiTransform {glm::vec2 X = (1, 0); glm::vec2 Y = (0, 1); glm::vec2 Offset = (0, 0)}` beside `UiClipRect`, with `Apply(point)` (`X p.x + Y p.y + Offset`), `IsIdentity()` (compared by value) and `operator==`; `UiNoMask` (the uint32 maximum) beside `UiNoTextureView`; `UiDrawMaskShape {Rectangle, Ellipse, Image}`; `UiDrawMask {UUID Element; UiDrawMaskShape Shape = Rectangle; glm::vec2 Min, Max; UiTransform Transform; AssetHandle Sheet; uint32_t Frame = 0; AssetHandle Texture; glm::vec4 UvRect = (0, 0, 1, 1)}`; `UiDrawItem::Transform` and `Mask` (`UiNoMask`) after `UvRect`; `UiDrawList::Masks` after `WorldCanvases`, allocated from the list's resource (`UiDrawList.cpp`'s constructor, the header's implementation).
- **Layout** (`Scene/UiLayout.{h,cpp}`; the frozen header's file comment gains the rule's paragraph, `UiLayoutNode` appends `UiTransform Transform`, `glm::vec2 BoundsMin`, `BoundsMax` and `UUID Mask`):
  - Each element's turn is `ReduceUiTurn(parent's + ReduceUiTurn(Angle))`, `ReduceUiTurn(d)` being `std::fmod(d, 360)`, plus 360 below 0, and 0 for a result that is not in (0, 360) (a negative remainder that rounds up to 360, a zero of either sign, a NaN). The parent's is the reduced sum it hands down (0 at the top). Its rotation's columns are exact (no negative zero) at 0, 90, 180 and 270 degrees, else `DetMath::SinCos` of `double(degrees) * pi / 180` rounded to float: `X = (cos, sin)`, `Y = (-sin, cos)`.
  - A node with a `UiRotation` takes `MakeUiTurnTransform(parent's transform, turn, pivot point)`: the rotation, and `Offset = parent.Apply(pivot) - (X pivot.x + Y pivot.y)`, the pivot point `Min + Pivot (Max - Min)` of its final (snapped, scrolled) rectangle; a node without one under a turned parent copies the parent's transform; a chain without one keeps the default (identity) and its rectangle as its bounds, so an unturned node is byte-identical with the code path before M58 in every member it had.
  - Bounds: the box of the four corners `Apply` maps (turned chains only). `Visible` and the clip a clipping element hands down use `ComputeUiClipRect(BoundsMin, BoundsMax)`.
  - Clipping elements: `ClipChildren`, a scroll view, a text input and any `UiMask`. The nearest mask an element hands down is itself when it holds a `UiMask` of shape Ellipse or Image, or is a clipping element whose turn is not a whole number of quarter turns; else the one it was handed.
- **Interaction** (`Scene/UiInteraction.{h,cpp}`; the header's file comment gains "Turns and masks"):
  - `IsUiPointOverNode(scene, table, node, point)` is now public (the editor's pick uses it): an identity transform keeps the float test `[Min, Max)` of before; a turned one maps the point by the transpose in double (`MapUiPointToFrame`) and compares in double; then the clip as before; then, with a `Mask` the table holds, the mask element's turned rectangle and, for an Ellipse `UiMask`, `(dx h)^2 + (dy w)^2 < (w h)^2` in double with `d = 2 q - (Min + Max)`, `(w, h) = Max - Min` (strict, so a degenerate ellipse holds nothing). A mask the table does not hold bounds nothing.
  - Navigation's centre is `Transform.Apply(centre)` for a turned node.
- **Widgets** (`Scene/UiWidgets.cpp`): `SetUiSliderFromPointer` maps the pointer into the slide rectangle's frame (`MapUiPointToUiFrame`, double, rounded to float) when that node is turned; `DragUiScrollView` turns the pointer's move by the transpose of the scroll view's rotation (`TurnUiVectorToFrame`). `UiWidgets.h` is not M58's file (the ledger names `UiWidgets.cpp`), so its two declarations keep their comments; `UiInteraction.h`'s "Turns and masks" states the drags' rule.
- **Extraction** (`Scene/UiExtraction.{h,cpp}`): every item takes its node's `Transform`; per canvas, after its items, `AppendUiMasks` appends one `UiDrawMask` per mask element the canvas's items name, sorted by table index (so `Masks` is in the table's order), and sets each item's `Mask`. `MakeUiDrawMask`: a `UiMask` Ellipse is an Ellipse; an Image takes the element's `UiImage` `Sheet` and `Frame` when the sheet is set, else its `UiRawImage` `Texture` and `UvRect` when the texture is set and `Camera` is not, else a Rectangle; anything else (a Rectangle `UiMask`, an oblique clipping element without one) a Rectangle. `ShowGraphic` false drops the element's `UiImage` or `UiRawImage` item (its `UiText` still draws). The annotations take an item's four corners through its transform (`GetUiItemCorners`): a Screen canvas's turned element is outlined by their box, a World canvas's projects all four (`ProjectUiWorldCorners`, `ProjectUiWorldRect`'s rule over four corners; an unturned element's are the same four as before).
- **The plan** (`Renderer/UiPass.{h,cpp}`; the header's file comment and its members): `UiPassRun` appends `UiTransform Transform` and `uint32_t Mask = UiNoMask`; `UiPassMask {UiDrawMaskShape Shape; glm::vec2 Min, Max; UiTransform Transform; AssetHandle Texture; glm::vec2 TexCoordMin = 0, TexCoordMax = 1}`; `UiPassPlan::Masks` after `WorldCanvases`. A plan resolves each list mask the first time an item names it (`ResolveUiMask`, in that order): an Image sheet frame's texel edges over its texture's size (as a Simple image's), a raw image's `UvRect` as `(x, y)` to `(x + w, y + h)`; an Image whose image does not resolve (a missing or failed sheet or texture, a frame the sheet lacks, a sheet without a texture, a non-finite `UvRect`) is a Rectangle. An item naming a mask the list does not hold draws unmasked. Items plan in their frames through `UiRunState {Clipped, Clip, Transform, Mask}`, and `AppendToRun` splits where `Transform` or `Mask` changes too. A World canvas's item that is turned or names a mask is appended whole (`AppendUiWorldItemWhole`): its runs take `Clipped` true and `Clip` the item's clip within the canvas's rectangle in whole canvas pixels (nothing when empty). `RecordUiPass` gives a World canvas's quad run no scissor whatever `Clipped` says (its glyph runs had that rule), and reads neither member until W58.2.
- **The masked layouts' registers** (fixed here; created in W58.2): Quad's masked layout binds t0 (the quad's texture), t2 (the mask image; the white texel without one), s0 (the quad's sampler), s1 (the mask's: bilinear, clamp), b2 (`UiMaskConstants`, volatile) and the push constants (`QuadConstants`); Text's masked layout binds its own (b0 `ViewConstants`, t0 the atlas, s0, the push constants `TextConstants`, which NVRHI counts at slot 1) and t1, s1 and b2 (`UiMaskConstants`). **Departure (registers):** decision 3F's t1 and b1 for Quad's masked layout are `Quad.slang`'s `QuadLitTexture` and `Fog`, declared parameters of the same program, and slangc refuses an explicit binding that overlaps another parameter's (E39001, an error under the build's `-warnings-as-errors all`, checked with the SDK's slangc on a two-parameter file), so the mask image and its constants take t2 and b2.
- **Validation** (`Scene/UiMaskValidation.{h,cpp}`): `UiMaskInvalidCode`, `UiMaskDiagnosticCodes` (1), `UiMaskSceneIssue` and `FindUiMaskIssues(scene)` over every entity, enabled or not, in canonical order (none when the scene holds no `UiMask`): an Image `UiMask` on an entity without a `UiImage` or `UiRawImage`, with a `UiImage` whose `Sheet` is null, or with a `UiRawImage` that shows a `Camera` or has no `Texture` (Component `UiMask`, Field `Shape`, Warning, not fixable). `ProjectValidator.cpp`: both tables after `RENDER_LAYER_UNKNOWN` (94 codes on the branch), `CheckUiMasks` after `CheckCameraTargets`. The fixture: `MakeValidationFixtures.py`'s `COMPONENT_ORDER` (`UiRotation`, `UiMask` after `UiRect`) and `UI_MASK_INVALID` (a canvas `Hud` and its element `Minimap` with an Image `UiMask` and no image); the game-debugging skill's `validation-codes.md` row.
- **Scripts:** `Ui.GetRect`'s description says `Min` and `Max` are the rectangle before its turn; the generated proxies and shortcuts need nothing else.
- **`ui.tree`** (`Automation/Methods/UiMethods.{h,cpp}`): `UiTreeEntry` appends `float Rotation` (the chain's `Angle`s summed in float from the top, unreduced: `SumUiTreeRotation`), `std::vector<glm::vec2> Corners` (the four corners in `Rect`'s order through the node's transform; empty for a canvas) and `std::string Mask` (the nearest mask's id, empty for none), registered `rotation` (unit deg), `corners` (unit px) and `mask` after `rawImage`. The outline's short forms `UiRotation(<own Angle>)` and `UiMask(<Rectangle|Ellipse|Image>)`, `UiMask(<shape>, hidden)` without its graphic, in the component order.
- **The editor** (`EditorCore/Ui/UiAuthoring.{h,cpp}`, `Editor/Ui/UiAuthoringOverlay.cpp`): `PickUiElement(scene, table, point)` takes the scene and picks with `IsUiPointOverNode`; the overlay passes its scene. The overlay's outlines and handles are W58.2's.
- **Seeds:** `Tests/Data/Scenes/AllComponents.scene`'s `Chart` raw image gains `UiRotation {Angle -37.5}` and `UiMask {Ellipse, ShowGraphic false}`, with their versions.
- **Departures** (form, each with its reason):
  1. **`UiDrawList`'s copies, moves and destructor are declared in `UiDrawList.h` and defaulted in `UiDrawList.cpp`** (a change to the frozen snapshot header that decision 3D does not name). `UiDrawList::Masks`, a fourth `std::pmr::vector`, put `RenderExtractionTests.cpp` (which copies and destroys render snapshots) over MSVC's object-file section limit (C1128); defined out of line, the containers' members are instantiated once, in `UiDrawList.cpp`, so that file compiles again without `/bigobj` and without moving its cases. The list stays a plain value type (copies take the default resource as before); its move assignment keeps the implicit one's exception specification.
  2. **`IsUiPointOverNode` is public** (`UiInteraction.h`), and **`PickUiElement` takes the scene** (`PickUiElement(scene, table, point)`): decision 3C's "the editor's pick uses the same test" needs the mask's shape, which the layout table does not hold (an Ellipse `UiMask` is a component read).
  3. **`Docs/Backlog.md` takes decision 1's §2 rows and the §6 limits W58.1 builds now** (the same-change rule), rather than at W58.3; the §6 limits of the drawing and the editor (the rasterizer's edges, the Move handle, `:314`'s rewording) come with W58.2, which builds them.
- **The red checks at this checkpoint**, each with its reason and the wave that turns it green:
  - **the feature suite and the export suite's per-mode gates** (Editor, Release and Dist): registering the two components and `UiMaskShape` adds coverage entries (gates 1, 1b, 2, 4 and 7) that only W58.3's `UiRotationMasks` suite covers. Green at W58.3.
  - Every other check is green at W58.1's checkpoint.
- **Tests** (Acceptance names verbatim):
  - `UiLayoutTests.cpp`: "UiLayout: an element without a turn in its chain lays out as before, its transform the identity", "UiLayout: a UiRotation turns its element clockwise about its pivot, and its descendants with it", "UiLayout: a whole number of quarter turns rotates exactly", "UiLayout: a turned element's bounds decide its visibility and its descendants' clip", "UiLayout: an element takes the nearest Ellipse, Image or oblique mask above it, and an axis-aligned Rectangle mask clips as ClipChildren", "UiLayout: a turned tree's table matches its pinned digest" (XXH64 of every node's rectangle, transform, bounds, clip, mask index and flags; DIGEST).
  - `UiInteractionTests.cpp`: "UiInteraction: a point hits a turned element only inside its turned rectangle", "UiInteraction: a masked element is hit only inside its nearest mask, an Image mask by its rectangle", "UiInteraction: directional navigation measures the turned centres".
  - `UiWidgetsTests.cpp`: "UiWidgets: a turned slider follows the pointer along its own axis, and a turned scroll view drags along its own"; `UiSystemTests.cpp`: "UiSystem: a pointer press at a turned button's corner clicks it".
  - `UiExtractionTests.cpp`: "UiExtraction: a turned or masked element's items carry its transform and its nearest mask" (with the turned outline), "UiExtraction: a mask whose ShowGraphic is false draws no image of its own and still masks".
  - `UiPassMaskTests.cpp` (new): "UiPass: a run takes its item's turn and nearest mask, and splits where either changes", "UiPass: a World canvas's turned item keeps its clip for the masked pipelines instead of the CPU cut".
  - `ProjectValidatorUiMaskTests.cpp` (new; `ProjectValidatorTests.cpp` is at MSVC's section limit, so it keeps only the count and order lines): "ProjectValidator: UI_MASK_INVALID reports an Image mask with no image to mask by".
  - `UiMethodsTests.cpp`: "UiMethods: ui.tree reports an element's rotation, its turned corners and its mask"; `UiAuthoringTests.cpp`: "UiAuthoring: the preview picks a turned element by its turned rectangle"; `UiDrawListTests.cpp` (the `Masks` container's resource, an item's defaults); `BuiltinComponentsTests.cpp` (82 and the two names).
- **The review** (one pass of the diff against `Docs/ReviewChecklist.md`): 5 findings, all fixed: `AppendUiMasks` searched the table once per masked item (now once per change of mask, consecutive items mostly sharing one); the slider's M58 lines split its `t` comment from the code it describes (moved above it); `Docs/Backlog.md` lacked the limits and deferrals W58.1 builds (the same-change rule; departure 3); the masked layouts' Quad registers overlapped `Quad.slang`'s own (the registers' departure); a Python line of 123 columns in `MakeValidationFixtures.py`.
- **Runs** (2026-12-01, on `milestone/m58`; logs in `bin/Reviews/P10/scratch/M58-builder/`):
  - Debug build: 0 warnings (`build-debug-3.log`; `build-debug-1.log` is the C1128 that departure 1 fixes).
  - unit, Debug, targeted (`UiLayout:*`, `UiInteraction:*`, `UiWidgets:*`, `UiSystem:*`, `UiExtraction:*`, `UiPass:*`, `UiMethods:*`, `UiAuthoring:*`, `UiDrawList:*`, `UiClipRect:*`, `BuiltinComponents:*`, `ProjectValidator:*`, `Validation:*`, `SceneSerializer:*`, `RenderAnnotations:*`, `RenderExtraction:*`, `UiRegistration:*`, `ScriptProxy:*`): 346 of 347 passed, the digest case failing against its placeholder by design (`unit-1.log`, which printed the digest); after pinning it, `UiLayout:*` 24 passed (`unit-2.log`); after the review's fixes, `UiExtraction:*`, `RenderAnnotations:*`, `UiWidgets:*`, `UiPass:*` and `UiDrawList:*` 49 passed (`unit-3.log`, a Debug build of 0 warnings, `build-debug-5.log`).
  - unit, Release, the simulation path's cases (`UiLayout:*`, `UiInteraction:*`, `UiWidgets:*`, `UiSystem:*`): 69 passed, the pinned digest among them (`unit-release-1.log`).
  - `Lint.py`, `Format.py --check`, `GenerateDocs.py --config Debug --check` and every `Tests/Data/Generate/*.py --check`: passed (`lint-3.log`, `format-2.log`, `gendocs-check-1.log`, `generators-check-1.log`; `lint-1.log`'s one finding, a Python line of 123 columns, fixed; `lint-2.log`'s includes, banned-API and contract steps passed and its naming step stopped at clang-tidy's 600 s timeout on `RenderExtraction.cpp` under the machine's load, so `lint-3.log` reran the naming, headers, Python and JSON steps with 6 jobs).
  - No GPU run: nothing W58.1 adds renders.

## Before milestone completion

- [x] W58.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W58.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W58.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: fourth in phase 10's batch (M55, M56, M57, M58, M54), the merge review's findings fixed, FeatureTest regenerated, every golden byte-identical against main's build, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture, the Roadmap, the skills, the Backlog (§2, §6) and the generated references describe what landed.
- [ ] S07 part 2's "How the game will check it" met in the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above.
