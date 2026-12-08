#pragma once

#include "Engine/Core/Base.h"

#include <cstdint>

namespace Engine {

	// Registry enum "DepthOfFieldQuality" (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3E): how many taps the
	// DepthOfField pass's gather takes over its disc (Renderer/DepthOfFieldPass.h).
	enum class DepthOfFieldQuality : uint8_t
	{
		Low,    // 16 taps
		Medium, // 32 taps
		High    // 48 taps
	};

	// Registry name "CameraLens" (M60, decision 3E; requires Camera): the entity's camera lens, its depth of field and
	// vignette, which render extraction resolves into CameraData::Lens (Renderer/RenderSnapshot.h's RenderLens) for the
	// Primary and Entity sources and each texture view's camera, never for the editor's Scene view, thumbnails or bakes.
	// Applied only in a Lit view outside wireframe and pixel-art mode and never in a Simple texture view; depth of field needs
	// a perspective camera (project.validate reports RENDER_CAMERA_LENS_IGNORED otherwise).
	struct CameraLensComponent
	{
		bool DepthOfField = false;
		float FocusDistance = 10.0f; // metres, 0.1 to 10,000: the distance in sharp focus
		float FStop = 5.6f;          // 0.7 to 32: smaller blurs more
		DepthOfFieldQuality Quality = DepthOfFieldQuality::Medium;
		float MaxBlur = 16.0f;           // pixels of a 1080-pixel-high image, 1 to 64: the largest blur radius
		float VignetteIntensity = 0.0f;  // 0 to 1; 0 is off
		float VignetteSmoothness = 0.5f; // 0.01 to 1: how far from the corners the darkening starts
	};

}
