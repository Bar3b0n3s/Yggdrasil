#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/UiImageComponent.h"

#include <glm/glm.hpp>

namespace Engine {

	// Registry name "UiRawImage" (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3A; requires
	// UiRect, excludes UiImage): draws a texture, or the texture view of a camera with a CameraTarget, over the element's
	// UiRect, sampling the rectangle UvRect (x, y, width, height) of normalized texture coordinates, clamped to the edge
	// outside [0, 1], tinted by Color, through the QuadBatcher's Ldr pipeline. Camera's image wins over Texture. Neither
	// source draws a plain rectangle of Color; a Texture that does not load draws nothing (the Ui pass counts it); a Camera
	// without an image this render (no CameraTarget, past a view's four texture views, not yet rendered, failed), and any
	// Camera inside a texture view, draws Color. Takes no widget state tint.
	struct UiRawImageComponent
	{
		TypedAssetHandle<AssetType::Texture> Texture{};
		UUID Camera{}; // EntityRef: a camera with a CameraTarget
		// x and y in [-16, 16], width and height in [1/4096, 16].
		glm::vec4 UvRect = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
		glm::vec4 Color = glm::vec4(1.0f); // linear RGB, straight alpha; multiplies the texels
		UiImageFilter Filter = UiImageFilter::Point;
		// As UiImage's: the element is a pointer target for its nearest widget; false lets the pointer pass through.
		bool RaycastTarget = true;
	};

}
