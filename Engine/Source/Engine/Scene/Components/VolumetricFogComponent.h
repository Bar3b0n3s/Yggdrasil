#pragma once

#include "Engine/Core/Base.h"

#include <cstdint>

namespace Engine {

	// Registry enum "VolumetricFogQuality" (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3A; M66,
	// Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3A: Ultra appended): the size of a VolumetricFog's froxels,
	// in pixels of the view, and its slices in view depth (Renderer/VolumetricFog.h's grid), in cost order.
	enum class VolumetricFogQuality : uint8_t
	{
		Low,    // 16-pixel froxels, 64 slices
		Medium, // 8-pixel froxels, 64 slices
		High,   // 8-pixel froxels, 128 slices
		Ultra   // 4-pixel froxels, 64 slices
	};

	// Registry name "VolumetricFog" (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3A; Architecture §5.3, §8.3): the
	// light the scene's Fog scatters, unique per scene, on the entity of the Fog it lights (it requires one). A Lit main view
	// (the scene and game views, photos) lights and integrates the Fog's medium in a froxel volume out to MaxDistance (the
	// camera's far clip if nearer): the Fog's colour as its ambient term, plus the directional, point and spot lights of each
	// froxel's light cluster through one comparison tap of their shadow maps, scattered by Henyey-Greenstein's phase of
	// Anisotropy. Beyond MaxDistance the Fog's analytic fog goes on without shafts. Density, height fog and colour stay the
	// Fog's: a storm thickens the volume by ramping Fog.Density. Presentation only. The fields' bounds live beside
	// RenderVolumetricFog (Renderer/RenderSnapshot.h).
	struct VolumetricFogComponent
	{
		VolumetricFogQuality Quality = VolumetricFogQuality::Medium;
		float MaxDistance = 150.0f;  // metres of view depth, [10, 1000]
		float Scattering = 1.0f;     // the share of the Fog's extinction that scatters the lights, [0, 1]
		float Anisotropy = 0.3f;     // Henyey-Greenstein's g toward the eye, [-0.9, 0.9]
		float SunIntensity = 1.0f;   // the directional lights' in-scatter multiplier, [0, 100]
		float LightIntensity = 1.0f; // the point and spot lights' in-scatter multiplier, [0, 100]
	};

}
