#include "EnginePCH.h"
#include "Engine/Renderer/VolumetricFog.h"

#include <algorithm>
#include <cmath>

namespace Engine {

	namespace Utils {

		// The 1080p view every quality's froxel-column cap is measured on.
		constexpr uint64_t VolumetricFogCapWidth = 1920;
		constexpr uint64_t VolumetricFogCapHeight = 1080;

		static uint64_t CeilDivide(uint64_t value, uint64_t divisor)
		{
			return (value + divisor - 1) / divisor;
		}

		static float ClampVolumetricFogValue(float value, float low, float high, float fallback)
		{
			return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
		}

	}

	uint32_t GetVolumetricFogTilePixels(RenderVolumetricFogQuality quality)
	{
		if (quality == RenderVolumetricFogQuality::Low)
			return 16U;
		return quality == RenderVolumetricFogQuality::Ultra ? 4U : 8U;
	}

	uint32_t GetVolumetricFogSlices(RenderVolumetricFogQuality quality)
	{
		return quality == RenderVolumetricFogQuality::High ? 128U : 64U;
	}

	uint32_t GetVolumetricFogMaxColumns(RenderVolumetricFogQuality quality)
	{
		const uint64_t tile = GetVolumetricFogTilePixels(quality);
		return static_cast<uint32_t>(Utils::CeilDivide(Utils::VolumetricFogCapWidth, tile) * Utils::CeilDivide(Utils::VolumetricFogCapHeight, tile));
	}

	uint64_t VolumetricFogGrid::GetFroxelCount() const
	{
		return static_cast<uint64_t>(Columns) * Rows * Slices;
	}

	bool VolumetricFogGrid::IsEmpty() const
	{
		return GetFroxelCount() == 0;
	}

	VolumetricFogGrid MakeVolumetricFogGrid(const RenderVolumetricFog& volume, uint32_t width, uint32_t height, float farClip)
	{
		if (width == 0 || height == 0)
			return {};
		const RenderVolumetricFog defaults;
		const uint64_t maxColumns = GetVolumetricFogMaxColumns(volume.Quality);
		uint64_t tile = GetVolumetricFogTilePixels(volume.Quality);
		while (Utils::CeilDivide(width, tile) * Utils::CeilDivide(height, tile) > maxColumns)
			++tile;
		float farDepth = Utils::ClampVolumetricFogValue(volume.MaxDistance, MinVolumetricFogMaxDistance, MaxVolumetricFogMaxDistance, defaults.MaxDistance);
		if (std::isfinite(farClip) && farClip > 0.0f)
			farDepth = std::min(farDepth, farClip);
		return VolumetricFogGrid{
			.Columns = static_cast<uint32_t>(Utils::CeilDivide(width, tile)),
			.Rows = static_cast<uint32_t>(Utils::CeilDivide(height, tile)),
			.Slices = GetVolumetricFogSlices(volume.Quality),
			.TilePixels = static_cast<uint32_t>(tile),
			.FarDepth = farDepth,
		};
	}

	float GetVolumetricFogSliceDepth(float slice, float farDepth, uint32_t slices)
	{
		if (slices == 0 || !(farDepth > 0.0f) || !std::isfinite(farDepth) || !(slice > 0.0f))
			return 0.0f;
		const float t = std::min(slice, static_cast<float>(slices)) / static_cast<float>(slices);
		return farDepth * t * t;
	}

	float GetVolumetricFogDepthSlice(float depth, float farDepth, uint32_t slices)
	{
		if (slices == 0 || !(farDepth > 0.0f) || !std::isfinite(farDepth) || !(depth > 0.0f))
			return 0.0f;
		return static_cast<float>(slices) * std::sqrt(std::min(depth, farDepth) / farDepth);
	}

	VolumetricFogConstants MakeVolumetricFogConstants(const RenderVolumetricFog& volume, const VolumetricFogGrid& grid, uint32_t width, uint32_t height)
	{
		const RenderVolumetricFog defaults;
		VolumetricFogConstants constants{};
		constants.Grid = UInt4(grid.Columns, grid.Rows, grid.Slices, grid.TilePixels);
		const bool hasGrid = !grid.IsEmpty() && std::isfinite(grid.FarDepth) && grid.FarDepth > 0.0f;
		constants.Slicing = Float4(hasGrid ? grid.FarDepth : 0.0f, hasGrid ? 1.0f / grid.FarDepth : 0.0f,
			hasGrid ? static_cast<float>(width) / static_cast<float>(grid.Columns) : 0.0f, hasGrid ? static_cast<float>(height) / static_cast<float>(grid.Rows) : 0.0f);
		constants.Medium = Float4(Utils::ClampVolumetricFogValue(volume.Scattering, 0.0f, 1.0f, defaults.Scattering),
			Utils::ClampVolumetricFogValue(volume.Anisotropy, -MaxVolumetricFogAnisotropy, MaxVolumetricFogAnisotropy, defaults.Anisotropy),
			Utils::ClampVolumetricFogValue(volume.SunIntensity, 0.0f, MaxVolumetricFogIntensity, defaults.SunIntensity),
			Utils::ClampVolumetricFogValue(volume.LightIntensity, 0.0f, MaxVolumetricFogIntensity, defaults.LightIntensity));
		return constants;
	}

}
