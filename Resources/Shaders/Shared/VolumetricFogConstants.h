#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// The VolumetricFog program runs one thread a froxel column (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3C).
	// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3C): a group of VolumetricFogGroupSize x
	// VolumetricFogGroupSize threads marches a tile of VolumetricFogTileSize x VolumetricFogTileSize columns, which it writes,
	// and a one-column apron round it, whose light only completes the tile's 3 x 3 neighbourhoods.
#if defined(ENGINE_SHADER)
	static const uint VolumetricFogTileSize = 8;
	static const uint VolumetricFogGroupSize = VolumetricFogTileSize + 2;
#else
inline constexpr uint32_t VolumetricFogTileSize = 8;
inline constexpr uint32_t VolumetricFogGroupSize = VolumetricFogTileSize + 2;
#endif

	// The view's volume (M64, decision 3C; Renderer/VolumetricFog.h): b11 of the VolumetricFog program's compute layout only
	// (Passes/VolumetricFog.slang), written by the scene renderer from the snapshot's RenderVolumetricFog, the view's grid and its
	// history (MakeVolumetricFogConstants).
	// The grid is Grid.x froxel columns by Grid.y rows over the scene resolution, stretched to cover it exactly (froxel (x, y)
	// covers the screen uv [x, x + 1) / Grid.x by [y, y + 1) / Grid.y), by Grid.z slices of view depth, slice k spanning
	// Slicing.x (k / Grid.z)^2 to Slicing.x ((k + 1) / Grid.z)^2 from the camera's plane (finest near the camera). The integrated
	// volume (RGBA16_SFLOAT, Grid.x x Grid.y x Grid.z) holds at texel (x, y, k) the in-scatter (rgb) and transmittance (a)
	// from the camera to slice k's far boundary along the froxel's centre ray. The lookup (Common/Fog.slang) needs only
	// FogConstants' VolumeDistance (Slicing.x) and VolumeSlices (Grid.z).
	// M66 (decision 3C): the history (two R32_UINT volumes of the grid's size holding the lights' in-scatter of each froxel in
	// RGB9E5, Shared/Rgb9e5.h) is read at the froxel's centre reprojected through PreviousViewProjection and blended with the
	// render's jittered sample by Temporal.w.
	struct VolumetricFogConstants
	{
		// Froxel columns, rows and slices, and the froxel's size in view pixels that the columns and rows were made with (the
		// quality's, or wider past the 1080p cap; Slicing.zw holds the stretched size).
		UInt4 Grid;
		Float4 Slicing; // the volume's far view depth D (metres), 1 / D, scene pixels per froxel in x and in y
		Float4 Medium;  // Scattering, Anisotropy (Henyey-Greenstein's g), SunIntensity, LightIntensity
		// M66: the render's jitter, x and y in columns (one offset for every column's ray), z in [0, 1) of a slice (added to each
		// froxel's fixed hash); w the weight of the render's sample in the blend, 1 / min(n + 1, 8) for a history of n renders,
		// 1 when the history is not read.
		Float4 Temporal;
		// M66: the previous volume's far depth D', the previous orthographic view's depth scale and offset (view depth =
		// y clip.z + z; both 0 for a perspective view, whose view depth is clip.w), and 1 when the history is clamped to the
		// render's 3 x 3 neighbourhood: a live frame (a finite, positive delta time) in which the view, a light or the
		// VolumetricFog changed (VolumetricFogHistoryInputs::Changed), else 0.
		Float4 Previous;
		// M66: the unjittered Projection * View of the render that wrote the history (SceneRenderer's
		// FogVolumeHistoryViewProjection); the identity when the history is not read.
		Float4x4 PreviousViewProjection;
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(VolumetricFogConstants) == 144, "VolumetricFogConstants must match its 144-byte constant-buffer layout");
	static_assert(offsetof(VolumetricFogConstants, Slicing) == 16 && offsetof(VolumetricFogConstants, Medium) == 32
			&& offsetof(VolumetricFogConstants, Temporal) == 48 && offsetof(VolumetricFogConstants, Previous) == 64
			&& offsetof(VolumetricFogConstants, PreviousViewProjection) == 80,
		"VolumetricFogConstants members must sit where the constant-buffer layout puts them");

}
#endif
