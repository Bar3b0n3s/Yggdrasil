#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Renderer/DrawMask.h"
#include "Engine/Renderer/PassBindingCache.h"
#include "Engine/Renderer/TextRenderer.h"
#include "Engine/Renderer/UiDrawList.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

// The Ui pass (M22, C22.1, R-UI-RENDER; Docs/Decisions/0033-m22-contract.md decision 7): the snapshot's UI draw list
// (RenderSnapshot::Ui) drawn in M18's reserved slot, the SceneOverlay stage's second row "Ui", after game Text and before the
// Output stage's upscale (Docs/Decisions/0029-m18-contract.md decisions 1 and 8; ADR 0028's phase-2 ledger), into the scene
// overlay's framebuffer at the scene resolution, so UI is part of the game's image, upscaled with it and under the editor
// overlays. The data views (AO, ShadowCascades, Overdraw) draw no UI, as they draw no Text.
//
// Two halves:
//   - PlanUiPass (CPU, pure but for the asset loads): resolves every item's sheet frame and font through the AssetManager,
//     expands sliced frames into their 9-slice patches (ExpandNineSlice, Renderer/QuadBatcher.h), lays out every text in its
//     rectangle (MeasureText, Renderer/TextMeasurement.h) and splits the result into runs in draw order.
//   - RecordUiPass (GPU): records the runs with M18's QuadBatcher, through its Ldr pipeline and its scissor (images, plain
//     rectangles, annotation outlines), and with the TextRenderer's glyph runs (texts, annotation labels), each run clipped to
//     its items' clip rectangle (UiClipRect, the scissor intersected with the framebuffer).
// The pass creates no GPU object of its own: the QuadBatcher and the TextRenderer are SceneRendererPipelines', the textures
// the GpuResourceCache's mirrors and the font atlases the TextRenderer's, and its binding sets come from the view's
// PassBindingCaches (SceneRenderer's state), so the recreation protocol covers it through those owners (C18.3's placement
// rule; "UiPass: a device loss recreates nothing of the pass's own and the UI draws the same image afterwards"). M58: the
// masked pipelines are the QuadBatcher's and the TextRenderer's, and the mask buffer is SceneRenderer's state, which
// creates and grows it at the Prepare stage ("UiPass: a device loss recreates the masked pipelines and a turned, masked UI
// draws the same image afterwards").
//
// Deterministic: items in list order; an image's 9-slice patches row-major; a text's glyphs in MeasureText's order (line
// by line, each line in visual order: C22.3's right-to-left runs reversed, a shaped cluster one glyph or several). Main
// thread.
//
// C22.3 (Docs/Decisions/0033-m22-contract.md decisions 42, 48 and 51):
//   - Fallback fonts (stream F): a text lays out with its font's chain (BuildUiFontChain), so a codepoint its font lacks
//     takes the first font of the chain that has it; runs split where a glyph's font changes, as before.
//   - The caret (stream T): an item with HasCaret draws a caret quad after its glyphs (PlanUiPass's comment).
//   - World canvases (stream W): the items of a World canvas (UiDrawItem::WorldCanvas) are planned in its canvas pixels,
//     clipped on the CPU to their clip and to the canvas's rectangle, outside which a World canvas draws nothing (each
//     quad's rectangle and texture coordinates cut to it, exact for these axis-aligned quads; a glyph likewise), and
//     recorded first, canvas by canvas from the farthest to the nearest (the view-space depth of each canvas's centre, ties
//     in list order), transformed by the canvas's World matrix and the view's view-projection and depth-tested against
//     SceneDepth without depth writes: images through the QuadBatcher's depth-tested LDR target (QuadBatchTarget::LdrDepth,
//     decision 57's ledger amendment, granted on main in 1707cf47) and glyphs through the TextRenderer's world pipeline
//     (TextGlyphRun::World); then the Screen canvases' runs as before, on top. A view without a camera draws no World
//     canvas. The world pipeline is SceneRendererPipelines' (the QuadBatcher's), so the placement rule covers it, with its
//     own loss test ("UiPass: a device loss recreates the world canvases' pipeline and a World canvas draws the same image
//     afterwards"). World Text, recorded in the Text row before the Ui row and depth-tested without depth writes like World
//     canvases, never hides a World canvas: where they overlap the canvas draws over it, whichever is nearer (an accepted
//     limit, decision 51, Backlog §6).
//
// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3I and 3J):
//   - Raw images (UiDrawKind::RawImage): one quad over the item's rectangle sampling its UvRect, TexCoordMin (x, y) to
//     TexCoordMax (x + width, y + height), clamped to the edge outside [0, 1] by the batcher's samplers: a texture view's image
//     (UiPassQuad::TextureView, RecordUiPass's UiPassInputs::TextureViews), or its Texture through the GpuResourceCache, or
//     neither, a plain rectangle of its Color. A Texture that does not load draws nothing (SkippedItems), reported as a
//     sheet is; a texture view without an image this render (none in a texture view's own renderer, past the cap, not
//     rendered yet, failed) draws the Color.
//   - The filter (UiPassFilter): a texture view's renderer plans no Screen canvas and no annotation, and every view plans only
//     the World canvases whose LayerMask shares a bit with its camera's.
//
// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3E; frozen-header changes, appended): turns and masks. Each
// item is planned in its own frame, as before, and its runs carry its Transform and its nearest mask (UiPassRun::Transform
// and Mask, an index of UiPassPlan::Masks, the list's masks resolved: a sheet frame's texture rectangle as PlanImage
// resolves it, a raw image's UvRect; an Image mask whose image does not resolve masks by its rectangle); runs also split
// where either changes. An unturned, unmasked item's quads, glyphs and runs are exactly those before M58. A World canvas's
// turned or masked item is not cut on the CPU (exact only for axis-aligned quads): its runs keep its clip within the canvas's
// rectangle (Clipped, Clip in the canvas's pixels) for the masked pipelines, which test it per fragment.
// RecordUiPass (decision 3F) draws a turned run's quads and glyphs at their transform's corners (a Screen canvas's unmasked
// one through Ldr and its scissor, as before), and a masked run, or a World canvas's run kept whole, through the masked
// twins (QuadBatchTarget::LdrMasked and LdrDepthMasked, the TextRenderer's TextOnTopMasked and TextTestedMasked), each with
// its DrawMask (Renderer/DrawMask.h): a slot of the view's mask buffer (UiPassInputs::MaskConstants, a range of
// UiMaskConstantsStride bytes per slot, written once before the first record; the scene renderer's state keeps it and grows
// it to CountUiMaskRecords of the frame's list, so a steady frame creates nothing) and its Image shape's texture. A run of
// a degenerate World canvas or of a mask without area draws nothing. Unturned, unmasked UI keeps today's pipelines, scissors
// and CPU cuts.

namespace Engine {

	struct RenderPassCounters;

	class AssetManager;
	class GpuResourceCache;
	class QuadBatcher;

	// The size of a capture annotation's label (UiAnnotation::Label): scene pixels per em of the Default font.
	inline constexpr float UiAnnotationLabelSize = 13.0f;

	// C22.3 (decision 42): the most fonts a text's chain holds (its own font included).
	inline constexpr size_t MaxUiFontChainLength = 8;

	// One textured quad of a plan, axis-aligned in its item's frame (scene or canvas pixels), which its run's Transform turns
	// (M58). Texture names the texture asset that RecordUiPass resolves
	// through the GpuResourceCache (a sheet's texture); null samples the QuadBatcher's opaque white texel.
	struct UiPassQuad
	{
		glm::vec2 Min = glm::vec2(0.0f);
		glm::vec2 Max = glm::vec2(0.0f);
		glm::vec2 TexCoordMin = glm::vec2(0.0f);
		glm::vec2 TexCoordMax = glm::vec2(1.0f);
		glm::vec4 Color = glm::vec4(1.0f); // linear RGB, straight alpha
		AssetHandle Texture{};
		UiDrawFilter Filter = UiDrawFilter::Point;
		// C22.3: UiScreenCanvas, or the World canvas (UiDrawList::WorldCanvases) whose pixels Min and Max are in.
		uint32_t WorldCanvas = UiScreenCanvas;
		// M52 (decision 3J): UiNoTextureView, or the texture view (an index of RenderSnapshot::TextureViews) whose image the quad
		// samples in Texture's place (a raw image's): RecordUiPass's UiPassInputs::TextureViews, the white texel without one.
		uint32_t TextureView = UiNoTextureView;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D; appended): a raw image's presentation image (its item's
		// UiDrawItem::PresentationImage), which the quad samples in place of Texture and TextureView through its sRGB view:
		// RecordUiPass resolves it with GpuResourceCache::GetPresentationTexture and skips the quad when its mirror has no
		// texture (a failed upload).
		Ref<const TextureData> PresentationImage{};

		bool operator==(const UiPassQuad&) const = default;
	};

	// What a run records with.
	enum class UiPassRunKind : uint8_t
	{
		Quads, // QuadBatcher::Record, UiPassPlan::Quads[First, First + Count)
		Glyphs // TextRenderer::RecordGlyphRuns, UiPassPlan::Glyphs[First, First + Count)
	};

	// Consecutive quads or glyphs that one record draws: one kind and one clip, and for glyphs one font and one colour.
	struct UiPassRun
	{
		UiPassRunKind Kind = UiPassRunKind::Quads;
		uint32_t First = 0;
		uint32_t Count = 0;
		// On a Screen canvas Clip is the run's scissor; M58: a World canvas's turned or masked run's clip in its canvas's
		// pixels, tested per fragment; false: unclipped (the whole framebuffer).
		bool Clipped = false;
		UiClipRect Clip{};
		AssetHandle Font{};                // Glyphs: null is the Default font
		glm::vec4 Color = glm::vec4(1.0f); // Glyphs: the text's colour
		// C22.3: UiScreenCanvas, or the World canvas the run's quads or glyphs are in (an unturned, unmasked item's quads and
		// glyphs are already cut on the CPU: Clipped false); runs also split where it changes.
		uint32_t WorldCanvas = UiScreenCanvas;
		// M58 (decision 3E; appended): its items' frame to their canvas's pixels (UiDrawItem::Transform), the identity
		// unturned, and their nearest mask, an index of UiPassPlan::Masks, or UiNoMask; runs also split where either changes. A
		// World canvas's run with either keeps its items' clip within the canvas (Clipped true, Clip in the canvas's pixels).
		UiTransform Transform{};
		uint32_t Mask = UiNoMask;

		bool operator==(const UiPassRun&) const = default;
	};

	// M58 (decision 3E): a mask of a plan, resolved from a UiDrawMask: its shape, its rectangle Min to Max in its frame mapped
	// to its canvas's pixels by Transform, and for an Image its texture (a sheet's texture or a raw image's, resolved through
	// the GpuResourceCache at record) over TexCoordMin to TexCoordMax (a sheet frame's texel edges over its texture's size, or
	// a raw image's UvRect). An Image mask whose image does not resolve (a missing or failed sheet or texture, a frame the
	// sheet lacks, a sheet without a texture) is a Rectangle.
	struct UiPassMask
	{
		UiDrawMaskShape Shape = UiDrawMaskShape::Rectangle;
		glm::vec2 Min = glm::vec2(0.0f);
		glm::vec2 Max = glm::vec2(0.0f);
		UiTransform Transform{};
		AssetHandle Texture{};
		glm::vec2 TexCoordMin = glm::vec2(0.0f);
		glm::vec2 TexCoordMax = glm::vec2(1.0f);

		bool operator==(const UiPassMask&) const = default;
	};

	// A UI draw list ready to record (PlanUiPass).
	struct UiPassPlan
	{
		std::vector<UiPassQuad> Quads{};
		std::vector<TextPixelGlyph> Glyphs{};
		std::vector<UiPassRun> Runs{}; // in draw order
		uint32_t DrawnItems = 0;       // items that drew anything (an empty text or a clipped-away item draws nothing)
		// Images whose sheet is missing, failed or of another type, or lacks the item's Frame: they draw nothing. PlanUiPass
		// reports such a sheet through the AssetManager's shared failure policy (PlanUiPass's comment); a frame index out of
		// range is project.validate's UI_IMAGE_FRAME_OUT_OF_RANGE.
		uint32_t SkippedItems = 0;
		// C22.3 (decision 51; stream W): the list's World canvases (UiDrawList::WorldCanvases), which the runs' and quads'
		// WorldCanvas index, so RecordUiPass orders them and places their quads and glyphs with their matrices.
		std::vector<UiWorldCanvas> WorldCanvases{};
		// M58 (decision 3E; appended): the masks the runs name (UiPassRun::Mask), each list mask a planned item names once, in
		// the order the items first name them.
		std::vector<UiPassMask> Masks{};

		bool operator==(const UiPassPlan&) const = default;
	};

	// M52 (decision 3I): what PlanUiPass plans of a list: with ScreenCanvases, the Screen canvases' items and the annotations
	// (false in a texture view's renderer, which draws the World canvases alone); and the World canvases whose LayerMask shares a
	// bit with LayerMask (the view's camera's CameraData::LayerMask; every canvas by default).
	struct UiPassFilter
	{
		bool ScreenCanvases = true;
		uint32_t LayerMask = std::numeric_limits<uint32_t>::max();
	};

	// Plans `list` (decision 7 has every rule):
	//   - Items in order, then the annotations, unclipped: an Outline as four one-pixel quads of its Color with the white texel
	//     inside its rectangle (its top and bottom rows across its width, then its left and right columns between them), then
	//     a Label, when not empty, in the Default font (a null Font) at UiAnnotationLabelSize in its Color, left-aligned, its
	//     block's bottom-left corner at the rectangle's top-left corner.
	//   - Image: a null Sheet is one quad of Color over [Min, Max] with the white texel. Otherwise the sheet
	//     (AssetManager::Load; there is no placeholder sheet, so an unknown handle, an asset of another type or a failed load
	//     skips the item and is reported once per plan through AssetManager::ReportDiagnostic as GetOrPlaceholder reports
	//     one: ASSET_MISSING, ASSET_TYPE_MISMATCH or ASSET_IMPORT_FAILED, logged once per manager) and its texture's size (the
	//     texture's CPU data, a missing or failed texture its placeholder's) give the frame's texel rectangle: Simple is one
	//     quad with the frame's rectangle as its texture coordinates (texel edges over the texture's size, no half-texel
	//     inset); Sliced is ExpandNineSlice of the frame's Rect and Borders over the rectangle's size with BorderScale, one
	//     quad per patch, offset by Min.
	//   - Text: MeasureText with the item's font (null: the Default font; missing or failed: its placeholder) at FontSize,
	//     LineSpacing and the horizontal alignment, Wrap Word when Wrap is set, and MaxWidth the rectangle's width; the block's
	//     top-left corner at Min plus the vertical alignment's offset (Start 0, Center half, End all of the height the block
	//     leaves), each glyph one TextPixelGlyph.
	//   - Runs split where the kind, the clip, or a glyph run's font or colour changes; an item whose clip is empty draws nothing.
	//   - C22.3: a text's chain is BuildUiFontChain of its font (stream F). A text item with HasCaret (stream T) then draws
	//     its caret, a quad of its Color with the white texel, max(1, floor(FontSize / 16 + 0.5)) scene pixels wide, its
	//     left edge at the x of FindTextCaret(measurement, CaretByte) and spanning that caret's line (its Top to its Top
	//     plus the measurement's LineHeight). Its block is aligned vertically as at least LineHeight high (an empty text,
	//     whose block has no height, places the caret where its first character's line will stand). When the item does not
	//     wrap, the block (glyphs and caret) then moves by the least distance, left or right, that puts the caret's quad
	//     inside [Min.x, Max.x] (none when it is inside; its left edge at Min.x when the quad is wider than the rectangle),
	//     so the caret stays visible in a text wider than its rectangle, whatever its alignment. World canvases' items as
	//     the file comment says (stream W).
	//   - M52: RawImage as the file comment says; only the items and annotations `filter` keeps.
	// Main thread (the asset manager).
	[[nodiscard]] UiPassPlan PlanUiPass(const UiDrawList& list, AssetManager& assets, const UiPassFilter& filter = {});

	// C22.3 (decision 42; stream F): the font chain a text with font `font` lays out with: the font itself (null: the
	// Default font, BuiltinAssetHandles::DefaultFont; missing or failed: its placeholder, as before C22.3), then its
	// FontData::Fallbacks, depth first in their order (a fallback's own fallbacks right after it), each font once, at most
	// MaxUiFontChainLength fonts. A fallback that is unknown, of another type or fails to load is left out (no placeholder
	// in a chain: a placeholder has every glyph a fallback is meant for) and reported once per manager through
	// AssetManager::ReportDiagnostic, as PlanUiPass reports a missing sheet. Main thread (the asset manager).
	[[nodiscard]] std::vector<AssetHandle> BuildUiFontChain(AssetHandle font, AssetManager& assets);

	struct UiPassInputs
	{
		const UiPassPlan* Plan = nullptr;      // never null
		QuadBatcher* Quads = nullptr;          // SceneRendererPipelines' batcher; never null
		TextRenderer* Text = nullptr;          // SceneRendererPipelines' text renderer; never null
		GpuResourceCache* Resources = nullptr; // resolves the quads' textures; never null
		AssetManager* Assets = nullptr;        // resolves the fonts; never null
		// The scene overlay's framebuffer at the scene resolution (GetOverlayFramebufferInfo, the LDR target the SceneOverlay
		// stage draws Text into); never null. Its pixels are the plan's scene pixels.
		nvrhi::IFramebuffer* Framebuffer = nullptr;
		nvrhi::IBuffer* ViewConstants = nullptr; // the Text pipelines' b0; never null
		// C22.3 (decision 51; stream W): the view's camera, for the World canvases (HasCamera false: none is drawn); View
		// orders them back to front and ViewProjection transforms their quads (the Text pipelines read it from b0).
		bool HasCamera = false;
		glm::mat4 View = glm::mat4(1.0f);
		glm::mat4 ViewProjection = glm::mat4(1.0f);
		// M52 (decision 3J): the texture views' images, by RenderSnapshot::TextureViews index (TextureViewImageFormat, the sRGB
		// view of a display-encoded image); a quad of an index without an image (past its end, or null) samples the white texel,
		// so its raw image draws its Color. Empty in a texture view's own renderer.
		std::span<nvrhi::ITexture* const> TextureViews{};
		// M58 (decision 3F): the view's mask buffer, a constant buffer of MaskCapacity slots of UiMaskConstantsStride bytes, at
		// least CountUiMaskRecords of the plan's list; null (capacity 0) when the list masks nothing: a masked run without a
		// slot draws nothing.
		nvrhi::IBuffer* MaskConstants = nullptr;
		uint32_t MaskCapacity = 0;
	};

	// Records `inputs.Plan`'s runs in order under the caller's stats row ("Ui"): a Quads run through QuadBatcher::Record
	// (QuadBatchTarget::Ldr, MakeQuadPixelTransform of the framebuffer's size, the run's clip as the scissor, each quad's
	// texture resolved through GpuResourceCache::GetTexture and its sampler from its Filter), a Glyphs run through
	// TextRenderer::RecordGlyphRuns (the run's clip as its scissor), with binding sets from the view's `quadBindings` and
	// `textBindings`, adding the draws and triangles to `counters`. Returns the plan's DrawnItems when every run recorded.
	// C22.3 (stream W): the World canvases' runs first, as the file comment orders them (with a camera only): a Quads run
	// through QuadBatchTarget::LdrDepth, its quads' corners placed by their canvas's World matrix and ViewProjection as the
	// transform, without a scissor; a Glyphs run with TextGlyphRun::World. M52: a quad of a texture view samples its image in
	// `inputs.TextureViews`. M58: the turned and masked runs as the file comment says, their masks' constants written into
	// `inputs.MaskConstants` first. Asserts the inputs. Errors: the first error of a record (Gpu); the later runs still record.
	[[nodiscard]] Result<uint32_t> RecordUiPass(nvrhi::ICommandList& commandList, PassBindingCache& quadBindings, PassBindingCache& textBindings,
		const UiPassInputs& inputs, RenderPassCounters& counters);

	// M58 (decision 3F): the mask buffer's slots a plan of `list` may take: two for each item that names a mask the list holds
	// or is a turned item of a World canvas (a quads' and a glyphs' mask, the most one item's runs take). Pure.
	[[nodiscard]] uint32_t CountUiMaskRecords(const UiDrawList& list);

}
