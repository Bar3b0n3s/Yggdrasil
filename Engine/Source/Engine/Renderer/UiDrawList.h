#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <string>
#include <vector>

// The UI draw list of one view (M22, C22.1, R-UI-RENDER; Docs/Decisions/0033-m22-contract.md decision 7): the render
// snapshot's Ui member (RenderSnapshot.h). Scene's render extraction fills it from the scene's UI canvases, laid out in scene
// pixels at the snapshot's scene resolution (Scene/UiLayout.h, Scene/UiExtraction.h); the renderer's Ui pass
// (Renderer/UiPass.h) draws it in the SceneOverlay stage after game Text and before the output stage's upscale, so UI is part
// of the game's image, upscaled with it and under the editor overlays (Docs/Decisions/0029-m18-contract.md decision 8).
//
// Coordinates are scene pixels: x right, y down, origin at the scene image's top-left corner, the scene resolution's size;
// they are also the pixels of the scene-resolution framebuffer the Ui pass draws into. Like the rest of the snapshot, the list
// is plain data that names assets by handle (a sheet and its frame, a font): extraction never touches assets, and the Ui pass
// resolves them through the AssetManager, as the renderer resolves meshes and fonts (§8.2).
//
// One of the Renderer headers Scene may include (Scripts/ModuleRules.json's SnapshotHeaders, §3 rule 3): it includes nothing
// beyond Core, Asset, glm and the standard library, and in particular no NVRHI.
//
// Containers (as RenderSnapshot's, M18's R-ARENA): a list built with UiDrawList(resource) allocates Items, Annotations,
// (C22.3) WorldCanvases and (M58) Masks from that memory resource, which must outlive it; a default-constructed one, and
// every copy, from the default resource. The nested strings keep the default allocator. A plain value type: copyable,
// movable, thread-compatible.
//
// C22.3 (Docs/Decisions/0033-m22-contract.md decisions 48 and 51): an item of a World canvas (UiCanvasRenderMode::World) is
// in that canvas's own pixels and names it (UiDrawItem::WorldCanvas, an index of WorldCanvases), whose matrix places it in
// the world; its clip is in the same pixels, so the Ui pass clips it on the CPU instead of with a scissor. A focused text
// input's text item carries its caret (UiDrawItem::HasCaret).
//
// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3D; frozen-header changes, appended): the raw
// image (UiDrawKind::RawImage, UiRawImage): a texture or a texture view of the snapshot (RenderSnapshot::TextureViews) over
// the item's rectangle, sampling UvRect; and a World canvas's render layer (UiWorldCanvas::LayerMask), so a camera whose
// layers leave its canvas entity's out draws none of it.
//
// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3D; frozen-header changes, appended): turns and masks. An
// item's Min and Max stay its element's unturned rectangle, in its element's frame, and UiDrawItem::Transform maps that frame
// to its canvas's pixels (UiTransform; the identity for an element without a UiRotation on it or an ancestor); an item under
// a mask names its element's nearest mask (UiDrawItem::Mask, an index of UiDrawList::Masks, UiNoMask for none), whose shape
// the Ui pass draws it inside (Renderer/UiPass.h). An item without a turn or a mask is drawn exactly as before M58.
//
// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D; a frozen-header change, appended): presentation images. A raw
// image's item carries the photo its element shows (UiDrawItem::PresentationImage), an image a play session's album loaded
// or captured (Session/PhotoAlbum.h): the one member of the list that is not a handle, since a photo is the player's file,
// never a project asset. It is shared and immutable, so copying a list copies a reference; extraction still touches no
// asset, and the Ui pass uploads the image once into its texture mirror (Renderer/GpuResourceCache.h). An item without
// one is drawn exactly as before M60.

namespace Engine {

	struct TextureData;

	// A clip rectangle in whole scene pixels: the pixels (x, y) with MinX <= x < MaxX and MinY <= y < MaxY. A rectangle in
	// scene pixels from Min to Max covers the pixels whose centres it holds (Min <= x + 0.5 < Max, y likewise, the
	// rasterizer's rule), so its clip is MinX = ceil(Min.x - 0.5) and MaxX = ceil(Max.x - 0.5), each within plus or minus 2^30
	// (Scene/UiLayout.h, ComputeUiClipRect). The Ui pass applies it as the draws' scissor, intersected with the framebuffer.
	struct UiClipRect
	{
		int32_t MinX = 0;
		int32_t MinY = 0;
		int32_t MaxX = 0;
		int32_t MaxY = 0;

		// True when the rectangle holds no pixel.
		[[nodiscard]] bool IsEmpty() const { return MaxX <= MinX || MaxY <= MinY; }

		bool operator==(const UiClipRect&) const = default;
	};

	// M58 (decision 3B): the affine map of a UI element's frame (its unturned rectangle's space, Scene/UiLayout.h) to its
	// canvas's pixels: a point p maps to X * p.x + Y * p.y + Offset. X and Y are a rotation's columns (cos, sin) and
	// (-sin, cos) of the element's turn, clockwise on screen with y down, so the inverse maps q to (dot(X, q - Offset),
	// dot(Y, q - Offset)), the transpose. The default is the identity: an element without a turn on it or an ancestor.
	struct UiTransform
	{
		glm::vec2 X = glm::vec2(1.0f, 0.0f);
		glm::vec2 Y = glm::vec2(0.0f, 1.0f);
		glm::vec2 Offset = glm::vec2(0.0f);

		// `point` of the frame in the canvas's pixels.
		[[nodiscard]] glm::vec2 Apply(glm::vec2 point) const { return X * point.x + Y * point.y + Offset; }
		// Whether this is the identity (an unturned element's), compared by value.
		[[nodiscard]] bool IsIdentity() const { return *this == UiTransform{}; }

		bool operator==(const UiTransform&) const = default;
	};

	// What a draw item draws.
	enum class UiDrawKind : uint8_t
	{
		Image,   // a sprite sheet frame or a plain colour over the item's rectangle (UiImage)
		Text,    // text laid out in the item's rectangle (UiText)
		RawImage // M52: a texture, a texture view or a plain colour over the item's rectangle (UiRawImage)
	};

	// A text block's alignment along one axis in its rectangle: Start is the left (horizontal) or top (vertical) edge.
	enum class UiDrawAlignment : uint8_t
	{
		Start,
		Center,
		End,
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 11), horizontal only: each line at its own paragraph's start or
		// end (TextAlignment::Start and End, RenderTextAlignment::Start and End).
		ParagraphStart,
		ParagraphEnd
	};

	// UiImageType, without including Scene.
	enum class UiDrawImageType : uint8_t
	{
		Simple,
		Sliced
	};

	// UiImageFilter, without including Scene: the QuadBatcher's sampler the image takes (QuadSampler).
	enum class UiDrawFilter : uint8_t
	{
		Point,
		Linear
	};

	// C22.3: UiDrawItem::WorldCanvas of an item of a Screen canvas.
	inline constexpr uint32_t UiScreenCanvas = std::numeric_limits<uint32_t>::max();
	// M52: UiDrawItem::TextureView of a raw image that shows no texture view.
	inline constexpr uint32_t UiNoTextureView = std::numeric_limits<uint32_t>::max();
	// M58: UiDrawItem::Mask of an item under no mask.
	inline constexpr uint32_t UiNoMask = std::numeric_limits<uint32_t>::max();

	// M58 (decision 3D): the shape a UiDrawMask clips to (UiMaskShape, without including Scene).
	enum class UiDrawMaskShape : uint8_t
	{
		Rectangle, // its rectangle
		Ellipse,   // the ellipse inscribed in its rectangle
		Image      // the alpha of its image (Sheet and Frame, or Texture over UvRect) stretched over its rectangle
	};

	// M58 (decision 3D): the nearest mask of drawn items (UiDrawItem::Mask): an element whose clip a box cannot express, a
	// UiMask of shape Ellipse or Image, or a clipping element (a Rectangle UiMask included) turned by other than a whole number
	// of quarter turns. Its rectangle Min to Max in its frame, mapped to its canvas's pixels by Transform (a World canvas's
	// mask is in that canvas's pixels, as its items). An Image shape's source is its element's UiImage Sheet and Frame (the
	// frame stretched over the rectangle, a Sliced one as Simple), or its UiRawImage Texture over UvRect (x, y, width, height,
	// normalized); a mask with no image to mask by (a null Sheet, a raw image without a Texture or showing a Camera) and an
	// oblique clipping element are Rectangles.
	struct UiDrawMask
	{
		UUID Element{};
		UiDrawMaskShape Shape = UiDrawMaskShape::Rectangle;
		glm::vec2 Min = glm::vec2(0.0f);
		glm::vec2 Max = glm::vec2(0.0f);
		UiTransform Transform{};
		AssetHandle Sheet{};
		uint32_t Frame = 0;
		AssetHandle Texture{};
		glm::vec4 UvRect = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);

		bool operator==(const UiDrawMask&) const = default;
	};

	// C22.3 (decision 51): a World canvas of the list: its canvas pixels (x right, y down, origin at its top-left corner, Size
	// wide and high) map to world space by World (UiCanvasLayout::World at the canvas entity's render pose: the
	// interpolated transform meshes draw with, so a moving canvas draws where its parent's meshes draw).
	struct UiWorldCanvas
	{
		UUID Canvas{};
		glm::uvec2 Size = glm::uvec2(1);
		glm::mat4 World = glm::mat4(1.0f);
		// M52 (decision 3D; appended): the canvas entity's render layer (DefaultRenderLayerMask, RenderSnapshot.h, which
		// includes this header): the Ui pass draws the canvas only in a view whose camera's LayerMask shares a bit with it.
		uint32_t LayerMask = 1u;

		bool operator==(const UiWorldCanvas&) const = default;
	};

	// One image or text of a UI element, in draw order. Only the members of its Kind are read.
	struct UiDrawItem
	{
		UiDrawKind Kind = UiDrawKind::Image;
		UUID Entity{}; // the element's entity
		// The element's rectangle in scene pixels (snapped to whole pixels when its canvas snaps).
		glm::vec2 Min = glm::vec2(0.0f);
		glm::vec2 Max = glm::vec2(0.0f);
		glm::vec4 Color = glm::vec4(1.0f); // linear RGB, straight alpha: the image's tint, the text's colour
		// The intersection of the element's clipping ancestors' rectangles (UiRect::ClipChildren); Clipped false: unclipped.
		bool Clipped = false;
		UiClipRect Clip{};

		// Image: the sheet and the index of its frame; a null sheet draws a plain rectangle of Color.
		AssetHandle Sheet{};
		uint32_t Frame = 0;
		UiDrawImageType ImageType = UiDrawImageType::Simple;
		float BorderScale = 1.0f; // Sliced: scene pixels per border texel (UiImage::BorderScale times the canvas's scale)
		UiDrawFilter Filter = UiDrawFilter::Point;

		// Text: UTF-8 with line feeds; a null font is the Default font (BuiltinAssetHandles::DefaultFont).
		std::string Text{};
		AssetHandle Font{};
		float FontSize = 32.0f; // scene pixels per em (UiText::Size times the canvas's scale)
		UiDrawAlignment HorizontalAlignment = UiDrawAlignment::Start;
		UiDrawAlignment VerticalAlignment = UiDrawAlignment::Start;
		bool Wrap = true; // lines break at UAX #14's opportunities to fit the rectangle's width (TextWrap::Word)
		float LineSpacing = 1.0f;

		// C22.3 (decision 51): UiScreenCanvas, or the index in UiDrawList::WorldCanvases of the World canvas whose pixels the
		// item's rectangle and clip are in.
		uint32_t WorldCanvas = UiScreenCanvas;
		// C22.3 (decision 48): Text of a focused text input's TextElement: the caret is drawn before the byte CaretByte of
		// Text (Text's size: after its end), and the text moves the least that keeps it inside the rectangle.
		bool HasCaret = false;
		uint32_t CaretByte = 0;

		// M52 (decision 3D; appended), RawImage: Texture (null: none), drawn when TextureView is UiNoTextureView; TextureView,
		// an index of RenderSnapshot::TextureViews whose image is drawn instead (a raw image whose Camera names a camera
		// without one this render keeps UiNoTextureView and a null Texture, a plain rectangle of Color); UvRect, the texture
		// rectangle (x, y, width, height) in normalized texture coordinates sampled over the item's rectangle, clamped to the
		// edge outside [0, 1]. Filter and Color as an image's.
		AssetHandle Texture{};
		uint32_t TextureView = UiNoTextureView;
		glm::vec4 UvRect = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);

		// M58 (decision 3D; appended): the element's frame to its canvas's pixels (Min, Max and Clip's frame is its own; Clip
		// stays in the canvas's pixels), the identity unturned; and its nearest mask, an index of UiDrawList::Masks, or
		// UiNoMask.
		UiTransform Transform{};
		uint32_t Mask = UiNoMask;

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D; appended), RawImage: the photo the element shows
		// (UiRawImage:SetPresentationImage, loaded by the play session's album: one RGBA8Srgb level of display-encoded
		// texels), drawn over the item's rectangle with UvRect, Filter and Color in place of Texture and TextureView; null:
		// the item draws as authored. Shared and immutable: the Ui pass's texture mirror is keyed by it
		// (GpuResourceCache::GetPresentationTexture). An Image UiMask over the element keeps masking by its authored Texture.
		Ref<const TextureData> PresentationImage{};
	};

	// One capture annotation of a UI element (viewport.screenshot's bounds and labels, Scene/UiExtraction.h): with Outline a
	// one-pixel outline inside its rectangle, and when Label is not empty the label above its top-left corner, both in Color.
	// Drawn after every item, unclipped.
	struct UiAnnotation
	{
		UUID Entity{};
		glm::vec2 Min = glm::vec2(0.0f);
		glm::vec2 Max = glm::vec2(0.0f);
		glm::vec4 Color = glm::vec4(1.0f); // linear RGB, straight alpha
		bool Outline = false;
		std::string Label{};
	};

	// The UI of one view (see the file comment).
	struct UiDrawList
	{
		// The containers allocate from the default memory resource.
		UiDrawList() = default;
		// The containers allocate from `resource` (not null, asserted), which outlives the list.
		explicit UiDrawList(std::pmr::memory_resource* resource);
		// M58: the copies, moves and destructor are defined in UiDrawList.cpp, so the containers' members are instantiated
		// there and not in every file that copies a render snapshot (RenderExtractionTests.cpp is at MSVC's section limit).
		UiDrawList(const UiDrawList& other);
		UiDrawList(UiDrawList&& other) noexcept;
		UiDrawList& operator=(const UiDrawList& other);
		UiDrawList& operator=(UiDrawList&& other);
		~UiDrawList();

		// Every canvas's items: canvases in ascending SortOrder (ties in canonical entity order), each canvas's elements in
		// canonical entity order, an element's image before its text.
		std::pmr::vector<UiDrawItem> Items{};
		std::pmr::vector<UiAnnotation> Annotations{};
		// C22.3: the World canvases its items name, in the layout table's order.
		std::pmr::vector<UiWorldCanvas> WorldCanvases{};
		// M58 (decision 3D; appended): the masks its items name (UiDrawItem::Mask), one per masking element, in the layout
		// table's order.
		std::pmr::vector<UiDrawMask> Masks{};
	};

}
