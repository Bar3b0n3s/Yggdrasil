#include "EnginePCH.h"
#include "Engine/Renderer/VolumetricFog.h"

#include "Engine/Renderer/TemporalHistory.h"

#include <algorithm>
#include <cmath>
#include <cstring>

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

		// The base-2 radical inverse of the three bits of `index` (index < 8), in eighths: its bits mirrored.
		static uint32_t ReverseThreeBits(uint32_t index)
		{
			return ((index & 1U) << 2) | (index & 2U) | ((index & 4U) >> 2);
		}

		// frac(phi2(index) + 1/2) - 1/2 of a column for index < 8, exactly.
		static float GetVolumetricFogJitterOffset(uint32_t index)
		{
			return static_cast<float>((ReverseThreeBits(index) + 4U) % 8U) / 8.0f - 0.5f;
		}

		static bool IsFinite(const glm::mat4& matrix)
		{
			for (int column = 0; column < 4; ++column)
			{
				for (int row = 0; row < 4; ++row)
				{
					if (!std::isfinite(matrix[column][row]))
						return false;
				}
			}
			return true;
		}

	}

	static_assert(VolumetricFogJitterSequenceLength == CaptureWarmupFrames, "a capture's warm-up must run the volume's jitter sequence exactly once");

	glm::vec3 GetVolumetricFogJitter(uint32_t frame)
	{
		const uint32_t index = frame % VolumetricFogJitterSequenceLength;
		return glm::vec3(Utils::GetVolumetricFogJitterOffset(index), Utils::GetVolumetricFogJitterOffset(index * 3U % 8U),
			static_cast<float>(index * 5U % 8U) / 8.0f);
	}

	bool IsVolumetricFogLightingChanged(const glm::mat4& viewProjection, const glm::mat4& previousViewProjection, std::span<const ShaderLight> lights,
		std::span<const ShaderLight> previousLights, const RenderVolumetricFog& medium, const RenderVolumetricFog& previousMedium)
	{
		return viewProjection != previousViewProjection || lights.size() != previousLights.size()
			|| (!lights.empty() && std::memcmp(lights.data(), previousLights.data(), lights.size_bytes()) != 0) || !(medium == previousMedium);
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

	VolumetricFogConstants MakeVolumetricFogConstants(const RenderVolumetricFog& volume, const VolumetricFogGrid& grid, uint32_t width, uint32_t height,
		const VolumetricFogHistoryInputs& history)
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

		// M66 (decision 3C): the history, read only when every word it needs is usable; otherwise a reset render.
		const bool orthographicDepth = !history.PreviousOrthographic
			|| (std::isfinite(history.PreviousNearClip) && std::isfinite(history.PreviousFarClip) && history.PreviousFarClip > history.PreviousNearClip);
		const bool reads = history.Valid && history.Frames > 0 && Utils::IsFinite(history.PreviousViewProjection) && std::isfinite(history.PreviousFarDepth)
			&& history.PreviousFarDepth > 0.0f && orthographicDepth;
		const uint32_t frames = reads ? history.Frames : 0U;
		const glm::vec3 jitter = GetVolumetricFogJitter(frames);
		constants.Temporal = Float4(jitter, 1.0f / static_cast<float>(std::min(frames, VolumetricFogJitterSequenceLength - 1U) + 1U));
		constants.Previous = Float4(0.0f);
		constants.PreviousViewProjection = Float4x4(1.0f);
		if (reads)
		{
			const bool live = std::isfinite(history.DeltaTime) && history.DeltaTime > 0.0f && history.Changed;
			constants.Previous = history.PreviousOrthographic
				? Float4(history.PreviousFarDepth, history.PreviousNearClip - history.PreviousFarClip, history.PreviousFarClip, live ? 1.0f : 0.0f)
				: Float4(history.PreviousFarDepth, 0.0f, 0.0f, live ? 1.0f : 0.0f);
			constants.PreviousViewProjection = history.PreviousViewProjection;
		}
		return constants;
	}

}
