#pragma once

#include "Engine/Core/Base.h"

#include <string>
#include <vector>

namespace Engine {

	// Registry name "CameraLayers" (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3A; requires
	// Camera): the render layers the entity's Camera draws, names of the project's RenderLayers.Layers, at most 32 (refused
	// past it). An undeclared name adds none (project.validate reports RENDER_LAYER_UNKNOWN). Without the component a camera
	// draws every layer (Scene/RenderLayers.h, ComputeCameraLayerMask).
	struct CameraLayersComponent
	{
		std::vector<std::string> Layers = { "Default" };
	};

}
