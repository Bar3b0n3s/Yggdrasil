#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Shared/VolumetricFogConstants.h"

#include <cstdint>

// The view's volumetric fog (M64, Docs/Decisions/0086-m64-volumetric-light.md decisions 3A to 3D; Architecture §8.3): the
// snapshot's RenderVolumetricFog lights the scene's Fog in a froxel volume of a Lit main view (the scene and game views,
// photos), which the VolumetricFog pass integrates after the sky's lighting at the Ambient stage's end and every fogged pass
// but the QuadBatcher's samples through Common/Fog.slang (FogConstants' VolumeDistance and VolumeSlices, Renderer/Fog.h).
// This header holds the CPU side: the grid of froxels over a view, the mapping of view depth to slices and back, and the
// program's constants (Shared/VolumetricFogConstants.h). Pure functions, thread-safe.
//   - The grid: froxels of the quality's pixels (16 at Low, 8 at Medium and High, 4 at Ultra: M66,
//     Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3A) over the scene resolution, ceil(width / tile) columns
//     by ceil(height / tile) rows stretched to cover it exactly, so a pixel's froxel column is its screen uv; at most the
//     1080p view's froxel columns at the quality's size (GetVolumetricFogMaxColumns: 129,600 at 4 pixels, 32,400 at 8, 8,160
//     at 16), the froxels widened a pixel at a time past it, so a large photo keeps the 1080p cost and memory (a 4K Ultra
//     view's froxels are 8 pixels). Slices: 64 at Low, Medium and Ultra, 128 at High, quadratic in view depth (slice k spans
//     D (k / N)^2 to D ((k + 1) / N)^2, D the volume's far depth), finest near the camera. An orthographic view slices its
//     view depth from the camera's plane alike.
//   - The far depth D: MaxDistance clamped to its range, or the camera's far clip where it is nearer (and positive).

namespace Engine {

	// The froxel size in view pixels (16 at Low, 8 at Medium and High, 4 at Ultra), the slices (64, 64, 128, 64) and the most
	// froxel columns (the 1080p view's at that size: 8,160 at Low, 32,400 at Medium and High, 129,600 at Ultra) of `quality`;
	// a value outside the enum takes Medium's.
	[[nodiscard]] uint32_t GetVolumetricFogTilePixels(RenderVolumetricFogQuality quality);
	[[nodiscard]] uint32_t GetVolumetricFogSlices(RenderVolumetricFogQuality quality);
	[[nodiscard]] uint32_t GetVolumetricFogMaxColumns(RenderVolumetricFogQuality quality);

	// A view's froxel grid (the header's rule). Empty (every member 0) for a view of no pixels.
	struct VolumetricFogGrid
	{
		uint32_t Columns = 0;
		uint32_t Rows = 0;
		uint32_t Slices = 0;
		uint32_t TilePixels = 0; // the froxel size the columns and rows were made with, in pixels (the quality's, or wider past the cap)
		float FarDepth = 0.0f;   // D, metres of view depth

		// Columns x Rows x Slices.
		[[nodiscard]] uint64_t GetFroxelCount() const;
		[[nodiscard]] bool IsEmpty() const;

		bool operator==(const VolumetricFogGrid&) const = default;
	};

	// The grid of `volume` over a scene of `width` x `height` pixels seen by a camera of far clip `farClip` (the header's
	// rule); the quality's tile widened one pixel at a time until Columns x Rows is at most GetVolumetricFogMaxColumns.
	[[nodiscard]] VolumetricFogGrid MakeVolumetricFogGrid(const RenderVolumetricFog& volume, uint32_t width, uint32_t height, float farClip);

	// The view depth of the continuous slice coordinate `slice` in [0, slices] (D (slice / slices)^2: 0 at the camera's plane,
	// `farDepth` at the volume's far side), and back (slices sqrt(depth / D), the depth clamped to [0, D]). Each is the other's
	// inverse within float rounding. NaN or a non-positive input maps to 0; +infinity, like any slice past `slices` or depth
	// past D, maps to the far side; 0 slices or a non-finite or non-positive `farDepth` maps to 0.
	[[nodiscard]] float GetVolumetricFogSliceDepth(float slice, float farDepth, uint32_t slices);
	[[nodiscard]] float GetVolumetricFogDepthSlice(float depth, float farDepth, uint32_t slices);

	// The VolumetricFog program's constants (Shared/VolumetricFogConstants.h) for `volume` on `grid` over a scene of `width` x
	// `height` pixels: Grid (Columns, Rows, Slices, TilePixels), Slicing (FarDepth, its inverse or 0, the scene pixels per
	// froxel in x and y, 0 on an empty grid) and Medium: Scattering clamped to [0, 1], Anisotropy to [-0.9, 0.9], SunIntensity
	// and LightIntensity to [0, 100]; a non-finite value takes RenderVolumetricFog's default first.
	[[nodiscard]] VolumetricFogConstants MakeVolumetricFogConstants(const RenderVolumetricFog& volume, const VolumetricFogGrid& grid, uint32_t width,
		uint32_t height);

}
