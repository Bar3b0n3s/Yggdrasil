#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Shared/ShaderLight.h"
#include "Shared/VolumetricFogConstants.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>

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
//   - M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3C): the temporal accumulation's CPU side, the jitter
//     sequence (GetVolumetricFogJitter) and the history's words of the constants (VolumetricFogHistoryInputs). The renderer
//     keeps the history (two packed volumes a view, SceneRenderer::State) and its count n, the renders it holds since it last
//     started afresh: the render's sample takes the weight 1 / min(n + 1, VolumetricFogJitterSequenceLength) and the jitter
//     of frame n, so a capture's warm-up (n from 0 to CaptureWarmupFrames - 1, Renderer/TemporalHistory.h) runs the sequence
//     exactly once and averages its eight samples.

namespace Engine {

	// The froxel size in view pixels (16 at Low, 8 at Medium and High, 4 at Ultra), the slices (64, 64, 128, 64) and the most
	// froxel columns (the 1080p view's at that size: 8,160 at Low, 32,400 at Medium and High, 129,600 at Ultra) of `quality`;
	// a value outside the enum takes Medium's.
	[[nodiscard]] uint32_t GetVolumetricFogTilePixels(RenderVolumetricFogQuality quality);
	[[nodiscard]] uint32_t GetVolumetricFogSlices(RenderVolumetricFogQuality quality);
	[[nodiscard]] uint32_t GetVolumetricFogMaxColumns(RenderVolumetricFogQuality quality);

	// M66 (decision 3C): the jitter sequence's length, equal to the capture warm-up's renders (CaptureWarmupFrames, asserted
	// in VolumetricFog.cpp), so a warm-up takes every sample once; the blend's least weight is its inverse.
	inline constexpr uint32_t VolumetricFogJitterSequenceLength = 8;

	// M66 (decision 3C): frame `frame`'s jitter (frame mod VolumetricFogJitterSequenceLength): x the base-2 radical inverse of
	// the frame shifted half a column, frac(phi2(f) + 1/2) - 1/2 (0, -1/2, 1/4, -1/4, 1/8, -3/8, 3/8, -1/8 of a column), y the
	// same of 3 f mod 8 (0, -1/4, 3/8, -1/2, 1/8, -1/8, 1/4, -3/8), z (5 f mod 8) / 8 of a slice (0, 5/8, 2/8, 7/8, 4/8, 1/8,
	// 6/8, 3/8). Each axis takes each eighth once in eight frames; frame 0 is the column's centre and the froxel's fixed
	// point. Pure; exact.
	[[nodiscard]] glm::vec3 GetVolumetricFogJitter(uint32_t frame);

	// M66 (decision 4.8's keyed clamp, the W66.2 record; the W66.2 review's finding 4): whether the scene that lights a view's
	// volume changed since the render that wrote its history, which turns the history's clamp on in a live frame: the view
	// moved (its unjittered `viewProjection` differs from that render's `previousViewProjection` in any element), the light
	// list differs (its length, or any byte of a light: the lights' ShaderLight has no padding), or the VolumetricFog differs
	// (any field). Pure.
	[[nodiscard]] bool IsVolumetricFogLightingChanged(const glm::mat4& viewProjection, const glm::mat4& previousViewProjection,
		std::span<const ShaderLight> lights, std::span<const ShaderLight> previousLights, const RenderVolumetricFog& medium,
		const RenderVolumetricFog& previousMedium);

	// M66 (decision 3C): what MakeVolumetricFogConstants needs of the view's history.
	struct VolumetricFogHistoryInputs
	{
		bool Valid = false;                                 // the history holds the previous render's light (decision 3D)
		uint32_t Frames = 0;                                // n, the renders the history holds since it last started afresh
		glm::mat4 PreviousViewProjection = glm::mat4(1.0f); // the unjittered Projection * View of the render that wrote it
		float PreviousFarDepth = 0.0f;                      // that render's grid's far depth D'
		bool PreviousOrthographic = false;                  // that render's projection kind
		float PreviousNearClip = 0.0f;                      // that render's camera clip planes (an orthographic view's depth)
		float PreviousFarClip = 0.0f;
		// Whether the scene that lights the volume changed since that render (IsVolumetricFogLightingChanged; decision 4.8's
		// keyed clamp).
		bool Changed = false;
		float DeltaTime = 0.0f; // the snapshot's CameraData::DeltaTime: positive in a live frame, 0 in a capture
	};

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
	// and LightIntensity to [0, 100]; a non-finite value takes RenderVolumetricFog's default first. M66: the history's words
	// from `history`. It is read only when it is Valid, holds at least one render, its PreviousViewProjection is finite and
	// its PreviousFarDepth finite and positive (and, for an orthographic view, its clip planes finite with the far beyond the
	// near): then Temporal is frame n's jitter and the weight 1 / min(n + 1, VolumetricFogJitterSequenceLength), Previous the
	// far depth D', an orthographic view's depth scale -(far - near) and offset far (0 and 0 for a perspective view) and 1
	// when the history is clamped: a live frame (DeltaTime finite and positive) in which the scene that lights the volume
	// changed (Changed, IsVolumetricFogLightingChanged), else 0; and PreviousViewProjection the matrix. Otherwise Temporal is
	// frame 0's jitter (0) and the weight 1, Previous 0 and PreviousViewProjection the identity: a reset render, which reads
	// no history.
	[[nodiscard]] VolumetricFogConstants MakeVolumetricFogConstants(const RenderVolumetricFog& volume, const VolumetricFogGrid& grid, uint32_t width,
		uint32_t height, const VolumetricFogHistoryInputs& history = {});

}
