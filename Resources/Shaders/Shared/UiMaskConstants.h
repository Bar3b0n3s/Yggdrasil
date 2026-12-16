#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// UiMaskConstants::Shape (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F): the coverage a masked record
	// multiplies its alpha by, besides its clip's: none (a World canvas's turned item without a mask: its clip only), the
	// mask's rectangle, the ellipse inscribed in it, or its image's alpha over the rectangle.
#if defined(ENGINE_SHADER)
	static const uint UiMaskShapeNone = 0;
	static const uint UiMaskShapeRectangle = 1;
	static const uint UiMaskShapeEllipse = 2;
	static const uint UiMaskShapeImage = 3;
#else
inline constexpr uint32_t UiMaskShapeNone = 0;
inline constexpr uint32_t UiMaskShapeRectangle = 1;
inline constexpr uint32_t UiMaskShapeEllipse = 2;
inline constexpr uint32_t UiMaskShapeImage = 3;
#endif

	// The constants of one masked record (M58, decision 3F; Renderer/DrawMask.h): the QuadBatcher's LdrMasked and
	// LdrDepthMasked pipelines and the TextRenderer's TextOnTopMasked and TextTestedMasked read them at b2, from the record's
	// slot of its view's mask buffer (UiMaskConstantsStride bytes apart, written once before the Ui pass's records). Each
	// row is affine in the vertex's batch-space position p (scene pixels for a Screen canvas's quads, normalized device
	// coordinates for its glyphs, render space on a World canvas, M68: relative to the snapshot's Origin, §8.2): a coordinate
	// is dot(row.xyz, p) + row.w, interpolated across the primitive (perspective-correct on a World canvas, where it is affine
	// in render space).
	//   MaskX, MaskY:     the mask's unit square, (0, 0) at its rectangle's Min corner and (1, 1) at its Max, in its frame.
	//   CanvasX, CanvasY: the canvas's pixels, which ClipRect bounds.
	//   ClipRect:         the clip, [x0, x1) x [y0, y1) in canvas pixels; unbounded (plus or minus 2^30) on a Screen canvas,
	//                     whose scissor clips.
	//   ImageRect:        an Image mask's texture rectangle (u0, v0, u1, v1) over the unit square, sampled bilinearly.
	//   Shape:            a UiMaskShape value above.
	struct UiMaskConstants
	{
		Float4 MaskX;
		Float4 MaskY;
		Float4 CanvasX;
		Float4 CanvasY;
		Float4 ClipRect;
		Float4 ImageRect;
		uint32_t Shape = 0;
		uint32_t Padding0 = 0;
		uint32_t Padding1 = 0;
		uint32_t Padding2 = 0;
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(UiMaskConstants) == 112, "UiMaskConstants must match its 112-byte constant buffer layout");
	static_assert(offsetof(UiMaskConstants, ClipRect) == 64 && offsetof(UiMaskConstants, ImageRect) == 80 && offsetof(UiMaskConstants, Shape) == 96,
		"UiMaskConstants' members must sit where the constant buffer layout puts them");

}
#endif
