#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// The VolumetricFog program runs one thread a froxel column (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3C),
	// in groups of VolumetricFogGroupSize x VolumetricFogGroupSize columns.
#if defined(ENGINE_SHADER)
	static const uint VolumetricFogGroupSize = 8;
#else
inline constexpr uint32_t VolumetricFogGroupSize = 8;
#endif

	// The view's volume (M64, decision 3C; Renderer/VolumetricFog.h): b11 of the VolumetricFog program's compute layout only
	// (Passes/VolumetricFog.slang), written by the scene renderer from the snapshot's RenderVolumetricFog and the view's grid
	// (MakeVolumetricFogConstants).
	// The grid is Grid.x froxel columns by Grid.y rows over the scene resolution, stretched to cover it exactly (froxel (x, y)
	// covers the screen uv [x, x + 1) / Grid.x by [y, y + 1) / Grid.y), by Grid.z slices of view depth, slice k spanning
	// Slicing.x (k / Grid.z)^2 to Slicing.x ((k + 1) / Grid.z)^2 from the camera's plane (finest near the camera). The integrated
	// volume (RGBA16_SFLOAT, Grid.x x Grid.y x Grid.z) holds at texel (x, y, k) the in-scatter (rgb) and transmittance (a)
	// from the camera to slice k's far boundary along the froxel's centre ray. The lookup (Common/Fog.slang) needs only
	// FogConstants' VolumeDistance (Slicing.x) and VolumeSlices (Grid.z).
	struct VolumetricFogConstants
	{
		// Froxel columns, rows and slices, and the froxel's size in view pixels that the columns and rows were made with (the
		// quality's, or wider past the 1080p cap; Slicing.zw holds the stretched size).
		UInt4 Grid;
		Float4 Slicing; // the volume's far view depth D (metres), 1 / D, scene pixels per froxel in x and in y
		Float4 Medium;  // Scattering, Anisotropy (Henyey-Greenstein's g), SunIntensity, LightIntensity
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(VolumetricFogConstants) == 48, "VolumetricFogConstants must match its 48-byte constant-buffer layout");
	static_assert(offsetof(VolumetricFogConstants, Slicing) == 16 && offsetof(VolumetricFogConstants, Medium) == 32,
		"VolumetricFogConstants members must sit where the constant-buffer layout puts them");

}
#endif
