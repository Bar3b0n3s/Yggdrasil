#pragma once

#include "Engine/Core/Base.h"

#include <cstdint>

namespace Engine {

	// Registry enum "UiMaskShape" (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3A): the shape a UiMask clips
	// its element's descendants to, in the element's (turned) rectangle.
	enum class UiMaskShape : uint8_t
	{
		Rectangle, // the element's rectangle
		Ellipse,   // the ellipse inscribed in the element's rectangle
		// The alpha of the element's own image: its UiImage frame stretched over the rectangle (a Sliced image as stretched), or
		// its UiRawImage texture over its UvRect. An element with no image to mask by (no UiImage or UiRawImage, a null Sheet, a
		// raw image without a Texture or showing a Camera) masks by its rectangle (project.validate's UI_MASK_INVALID). Hit
		// tests take the rectangle.
		Image
	};

	// Registry name "UiMask" (M58, decision 3A; requires UiRect): clips the element's descendants, not the element itself, to
	// Shape, drawn with a one-pixel soft edge; the pointer reaches a descendant only inside the shape (an Image mask by its
	// rectangle). A descendant takes the shape of its nearest mask; the masks above that one bound it by their rectangles'
	// boxes (Scene/UiLayout.h). With ShowGraphic false the element's own UiImage or UiRawImage draws nothing, yet still masks
	// and still catches the pointer by its RaycastTarget; its UiText still draws.
	struct UiMaskComponent
	{
		UiMaskShape Shape = UiMaskShape::Rectangle;
		bool ShowGraphic = true;
	};

}
