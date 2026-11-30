#pragma once

#include "Engine/Core/Base.h"

#include <cstdint>

namespace Engine {

	// Registry enum "CameraTargetPath" (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3G): how a
	// target camera's texture view is post-processed.
	enum class CameraTargetPath : uint8_t
	{
		// The scene's tonemapper and grading LUT, exposed as its view is (its ExposureEV, times its view's adapted exposure
		// under Auto); no GTAO, SSR, bloom, TAA or FXAA, no shadows (lights shade unshadowed) and no planar reflections.
		Simple,
		// The scene's PostProcess with the texture view's own TAA and exposure history, its own shadows and planar reflections.
		Full
	};

	// Registry name "CameraTarget" (M52, decision 3A; requires Camera): the entity's Camera renders into a texture view of
	// Width x Height pixels instead of the game view (it is never the scene's primary camera, FindPrimaryCamera), on every
	// UpdateInterval-th render of the view that shows it, by Path. A view renders the texture view only while a drawn
	// UiRawImage names the camera (Renderer/TextureViews.h); its image is the camera's display image (8 bits a channel).
	// The bounds are Renderer/RenderSnapshot.h's MinTextureViewSize, MaxTextureViewSize and MaxTextureViewInterval.
	struct CameraTargetComponent
	{
		uint32_t Width = 256;  // pixels, 16 to 2048
		uint32_t Height = 256; // pixels, 16 to 2048
		// 1 to 60: renders on every Nth render of its view (15 a second is 4 at 60 frames a second), staggered by slot.
		uint32_t UpdateInterval = 1;
		CameraTargetPath Path = CameraTargetPath::Simple;
	};

}
