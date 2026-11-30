#pragma once

#include "Engine/Core/Base.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// Render layers (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3C; Architecture §8.3): the masks
// the layer filter compares. Bit i of a mask is the project's RenderLayers.Layers[i] (RenderExtractionRequest::RenderLayers),
// at most MaxRenderLayers of them, the first "Default" (bit 0, DefaultRenderLayerMask, Renderer/RenderSnapshot.h). An entity
// draws in the layer of the nearest RenderLayer on itself or an ancestor, Default without one; a camera draws the layers its
// CameraLayers name, every layer without one.
//
// Pure functions of the components and the list: no asset access, no clock, integer and string operations only (Scene is on
// the simulation path's lint scope, §4.12). Main thread, like the scene (§4.11).

namespace Engine {

	class ConstEntity;
	class Scene;

	// The bit of `layer` in `layers`: 1 << its index there, or 0 for a name the list does not declare (an empty list declares
	// none). A list longer than MaxRenderLayers gives its names past the last bit no bit.
	[[nodiscard]] uint32_t FindRenderLayerBit(std::string_view layer, std::span<const std::string> layers);

	// The render layer mask of `entity` (valid, asserted): the bit of the nearest RenderLayer's Layer on the entity or an
	// ancestor; DefaultRenderLayerMask without one, for a name `layers` does not declare (RENDER_LAYER_UNKNOWN) and for an
	// empty list. Walks the entity's ancestors up to the nearest RenderLayer.
	[[nodiscard]] uint32_t ResolveRenderLayerMask(ConstEntity entity, std::span<const std::string> layers);

	// The layers `camera` (valid, asserted) draws: AllRenderLayers without a CameraLayers component or with an empty `layers`;
	// otherwise the OR of the bits of the names its CameraLayers declare (an undeclared name adds none, so a camera whose
	// names are all undeclared draws nothing).
	[[nodiscard]] uint32_t ComputeCameraLayerMask(ConstEntity camera, std::span<const std::string> layers);

	// Whether `scene` holds a RenderLayer component: without one, every item is in Default and extraction resolves no mask
	// (one view emptiness check a view).
	[[nodiscard]] bool HasRenderLayers(const Scene& scene);

}
