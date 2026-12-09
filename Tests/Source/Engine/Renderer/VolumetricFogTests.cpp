#include "TestsPCH.h"

#include "Engine/Renderer/VolumetricFog.h"

#include "Engine/Renderer/RenderSnapshot.h"
#include "Shared/VolumetricFogConstants.h"

#include <cmath>
#include <cstdint>
#include <limits>

// The volumetric fog (M64, Docs/Decisions/0086-m64-volumetric-light.md decisions 3A to 3C; Renderer/VolumetricFog.h): the
// view's froxel grid, the slices' mapping of view depth and the program's constants, on the CPU.

namespace Engine {

	TEST_SUITE("Renderer")
	{
		// Decision 3C: froxels of 16 pixels at Low and 8 at Medium and High over the scene resolution (ceil, stretched), 64, 64
		// and 128 slices; at most the 1080p view's froxel columns, a larger view's froxels widened past it; the far depth is
		// MaxDistance or the camera's far clip where nearer.
		TEST_CASE("VolumetricFog: a view's froxel grid is its tiles and slices, capped at the 1080p view's columns")
		{
			const RenderVolumetricFog medium{ .Enabled = true };
			const VolumetricFogGrid hd = MakeVolumetricFogGrid(medium, 1920, 1080, 1000.0f);
			CHECK(hd == VolumetricFogGrid{ .Columns = 240, .Rows = 135, .Slices = 64, .TilePixels = 8, .FarDepth = 150.0f });
			CHECK(hd.GetFroxelCount() == 240ULL * 135 * 64);
			CHECK_FALSE(hd.IsEmpty());
			CHECK(GetVolumetricFogMaxColumns(RenderVolumetricFogQuality::Medium) == 32400);
			CHECK(GetVolumetricFogMaxColumns(RenderVolumetricFogQuality::High) == 32400);
			CHECK(GetVolumetricFogMaxColumns(RenderVolumetricFogQuality::Low) == 8160);

			const RenderVolumetricFog low{ .Enabled = true, .Quality = RenderVolumetricFogQuality::Low };
			CHECK(MakeVolumetricFogGrid(low, 1920, 1080, 1000.0f) == VolumetricFogGrid{ .Columns = 120, .Rows = 68, .Slices = 64, .TilePixels = 16, .FarDepth = 150.0f });
			const RenderVolumetricFog high{ .Enabled = true, .Quality = RenderVolumetricFogQuality::High, .MaxDistance = 400.0f };
			CHECK(MakeVolumetricFogGrid(high, 1920, 1080, 1000.0f) == VolumetricFogGrid{ .Columns = 240, .Rows = 135, .Slices = 128, .TilePixels = 8, .FarDepth = 400.0f });

			// A view that does not divide: ceil, so the columns cover it, each froxel stretched to 1001 / 126 by 601 / 76 pixels.
			const VolumetricFogGrid odd = MakeVolumetricFogGrid(medium, 1001, 601, 1000.0f);
			CHECK(odd.Columns == 126);
			CHECK(odd.Rows == 76);

			// A 4K photo keeps the 1080p count, its froxels 16 pixels; any larger view stays within the cap, the smallest
			// integer tile that fits.
			const VolumetricFogGrid uhd = MakeVolumetricFogGrid(medium, 3840, 2160, 1000.0f);
			CHECK(uhd == VolumetricFogGrid{ .Columns = 240, .Rows = 135, .Slices = 64, .TilePixels = 16, .FarDepth = 150.0f });
			for (const uint32_t width : { 1921U, 2560U, 5000U, 7680U })
			{
				INFO(width);
				const VolumetricFogGrid wide = MakeVolumetricFogGrid(medium, width, width * 9 / 16, 1000.0f);
				CHECK(static_cast<uint64_t>(wide.Columns) * wide.Rows <= 32400);
				const uint64_t finer = wide.TilePixels - 1;
				CHECK((width + finer - 1) / finer * ((width * 9 / 16 + finer - 1) / finer) > 32400);
			}
			const VolumetricFogGrid lowUhd = MakeVolumetricFogGrid(low, 3840, 2160, 1000.0f);
			CHECK(static_cast<uint64_t>(lowUhd.Columns) * lowUhd.Rows <= 8160);
			CHECK(lowUhd.TilePixels == 32);

			// The far depth: the camera's far clip where nearer, MaxDistance otherwise (an unusable clip ignored), clamped.
			CHECK(MakeVolumetricFogGrid(medium, 64, 64, 80.0f).FarDepth == 80.0f);
			CHECK(MakeVolumetricFogGrid(medium, 64, 64, std::numeric_limits<float>::infinity()).FarDepth == 150.0f);
			CHECK(MakeVolumetricFogGrid(medium, 64, 64, -1.0f).FarDepth == 150.0f);
			CHECK(MakeVolumetricFogGrid(RenderVolumetricFog{ .MaxDistance = 5000.0f }, 64, 64, 10000.0f).FarDepth == 1000.0f);
			CHECK(MakeVolumetricFogGrid(RenderVolumetricFog{ .MaxDistance = 1.0f }, 64, 64, 10000.0f).FarDepth == 10.0f);
			CHECK(MakeVolumetricFogGrid(RenderVolumetricFog{ .MaxDistance = std::numeric_limits<float>::quiet_NaN() }, 64, 64, 10000.0f).FarDepth == 150.0f);

			// A view of no pixels has no grid.
			CHECK(MakeVolumetricFogGrid(medium, 0, 1080, 1000.0f).IsEmpty());
			CHECK(MakeVolumetricFogGrid(medium, 1920, 0, 1000.0f) == VolumetricFogGrid{});
		}

		// Decision 3C: slice k spans D (k / N)^2 to D ((k + 1) / N)^2, so the first slice is the thinnest and each is thicker than
		// the one before; the depth of a slice coordinate and the slice coordinate of a depth are each other's inverse.
		TEST_CASE("VolumetricFog: the slices map view depth to the volume and back, finest near the camera")
		{
			constexpr float Far = 150.0f;
			constexpr uint32_t Slices = 64;
			CHECK(GetVolumetricFogSliceDepth(0.0f, Far, Slices) == 0.0f);
			CHECK(GetVolumetricFogSliceDepth(64.0f, Far, Slices) == Far);
			CHECK(GetVolumetricFogSliceDepth(32.0f, Far, Slices) == Far / 4.0f);
			// The first slice 3.7 cm deep at Medium's 150 m, the last 4.6 m.
			CHECK(GetVolumetricFogSliceDepth(1.0f, Far, Slices) == doctest::Approx(0.0366).epsilon(0.01));
			CHECK(Far - GetVolumetricFogSliceDepth(63.0f, Far, Slices) == doctest::Approx(4.65).epsilon(0.01));
			float previous = 0.0f;
			for (uint32_t slice = 0; slice < Slices; ++slice)
			{
				const float thickness = GetVolumetricFogSliceDepth(static_cast<float>(slice + 1), Far, Slices) - GetVolumetricFogSliceDepth(static_cast<float>(slice), Far, Slices);
				CHECK(thickness > previous);
				previous = thickness;
			}
			for (const float depth : { 0.01f, 0.5f, 3.0f, 37.5f, 99.0f, 149.9f })
			{
				INFO(depth);
				const float slice = GetVolumetricFogDepthSlice(depth, Far, Slices);
				CHECK(GetVolumetricFogSliceDepth(slice, Far, Slices) == doctest::Approx(depth).epsilon(1.0e-5));
			}
			for (const float slice : { 0.25f, 1.0f, 10.5f, 63.0f })
				CHECK(GetVolumetricFogDepthSlice(GetVolumetricFogSliceDepth(slice, Far, Slices), Far, Slices) == doctest::Approx(slice).epsilon(1.0e-5));
			// Beyond the volume, clamped to its far side; before the camera, or unusable, 0.
			CHECK(GetVolumetricFogDepthSlice(500.0f, Far, Slices) == 64.0f);
			CHECK(GetVolumetricFogSliceDepth(80.0f, Far, Slices) == Far);
			CHECK(GetVolumetricFogDepthSlice(-1.0f, Far, Slices) == 0.0f);
			CHECK(GetVolumetricFogDepthSlice(std::numeric_limits<float>::quiet_NaN(), Far, Slices) == 0.0f);
			CHECK(GetVolumetricFogDepthSlice(10.0f, 0.0f, Slices) == 0.0f);
			CHECK(GetVolumetricFogSliceDepth(10.0f, Far, 0) == 0.0f);
			// High's 128 slices halve each slice coordinate's depth step near the camera.
			CHECK(GetVolumetricFogSliceDepth(1.0f, Far, 128) == doctest::Approx(GetVolumetricFogSliceDepth(1.0f, Far, Slices) / 4.0f));
		}

		// Decision 3A: each field clamped to its component range, a non-finite one taking the default; the grid's numbers as
		// they are, with the far depth, its inverse and the scene pixels per froxel.
		TEST_CASE("VolumetricFog: the constants clamp every field to its range")
		{
			const RenderVolumetricFog fog{ .Enabled = true, .Scattering = 0.5f, .Anisotropy = 0.7f, .SunIntensity = 2.0f, .LightIntensity = 12.0f };
			const VolumetricFogGrid grid = MakeVolumetricFogGrid(fog, 1001, 601, 1000.0f);
			const VolumetricFogConstants constants = MakeVolumetricFogConstants(fog, grid, 1001, 601);
			CHECK(constants.Grid == glm::uvec4(126, 76, 64, 8));
			CHECK(constants.Slicing.x == 150.0f);
			CHECK(constants.Slicing.y == 1.0f / 150.0f);
			CHECK(constants.Slicing.z == 1001.0f / 126.0f);
			CHECK(constants.Slicing.w == 601.0f / 76.0f);
			CHECK(constants.Medium == glm::vec4(0.5f, 0.7f, 2.0f, 12.0f));

			const RenderVolumetricFog wild{ .Enabled = true, .Scattering = 3.0f, .Anisotropy = -2.0f, .SunIntensity = -4.0f, .LightIntensity = 1.0e6f };
			CHECK(MakeVolumetricFogConstants(wild, grid, 1001, 601).Medium == glm::vec4(1.0f, -0.9f, 0.0f, 100.0f));
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const float infinity = std::numeric_limits<float>::infinity();
			const RenderVolumetricFog broken{ .Enabled = true, .Scattering = nan, .Anisotropy = infinity, .SunIntensity = nan, .LightIntensity = -infinity };
			CHECK(MakeVolumetricFogConstants(broken, grid, 1001, 601).Medium == glm::vec4(1.0f, 0.3f, 1.0f, 1.0f));

			// An empty grid: no depth and no froxel scale.
			const VolumetricFogConstants none = MakeVolumetricFogConstants(fog, VolumetricFogGrid{}, 0, 0);
			CHECK(none.Grid == glm::uvec4(0));
			CHECK(none.Slicing == glm::vec4(0.0f));
		}
	}

}
