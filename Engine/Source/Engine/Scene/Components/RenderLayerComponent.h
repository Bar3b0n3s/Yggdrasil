#pragma once

#include "Engine/Core/Base.h"

#include <string>

namespace Engine {

	// Registry name "RenderLayer" (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3A): the render
	// layer the entity and its descendants, down to the next RenderLayer, draw in: a name of the project's
	// RenderLayers.Layers. A camera draws an entity only when its CameraLayers hold the entity's layer (Scene/RenderLayers.h,
	// ResolveRenderLayerMask); an entity without a RenderLayer above it, or with an undeclared name (RENDER_LAYER_UNKNOWN),
	// draws in Default. Lights are not layered.
	struct RenderLayerComponent
	{
		std::string Layer = "Default";
	};

}
