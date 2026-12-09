#include "TestsPCH.h"

#include "Engine/Renderer/VolumetricFog.h"

#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Shared/VolumetricFogConstants.h"
#include "Support/DeviceLossTest.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/RenderReference.h"
#include "Support/SceneTestFixture.h"
#include "Support/TextureCreationFails.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

// The volumetric fog (M64, Docs/Decisions/0086-m64-volumetric-light.md decisions 3A to 3C; Renderer/VolumetricFog.h): the
// view's froxel grid, the slices' mapping of view depth and the program's constants, on the CPU; then the VolumetricFog pass
// over synthetic snapshots (Test::SceneRendererIntegrationFixture), its integrated volume read back slice by slice
// (Readback::ReadVolumeSlice: in-scatter in rgb, transmittance in a, from the camera to each slice's far side).

namespace Engine {

	namespace {

		// The texels of slice `slice` of the view's integrated volume, row-major.
		std::vector<glm::dvec4> ReadVolumeSlice(GraphicsDevice& device, SceneRenderer& renderer, uint32_t slice)
		{
			nvrhi::ITexture* volume = renderer.GetVolumetricFogTexture();
			REQUIRE(volume != nullptr);
			Readback readback(device);
			const Result<Image> image = readback.ReadVolumeSlice(*volume, slice);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			std::vector<glm::dvec4> texels;
			for (uint32_t y = 0; y < image->Height; ++y)
			{
				const std::span<const std::byte> row = image->GetRow(y);
				for (uint32_t x = 0; x < image->Width; ++x)
				{
					std::array<uint16_t, 4> halves{};
					std::memcpy(halves.data(), row.data() + static_cast<size_t>(x) * sizeof(halves), sizeof(halves));
					texels.emplace_back(Test::HalfToDouble(halves[0]), Test::HalfToDouble(halves[1]), Test::HalfToDouble(halves[2]), Test::HalfToDouble(halves[3]));
				}
			}
			return texels;
		}

		// The in-scatter's luminance-free sum (r + g + b) of the far slice of column (x, y) of a `columns`-wide volume.
		double GetFarInScatter(const std::vector<glm::dvec4>& slice, uint32_t columns, uint32_t x, uint32_t y)
		{
			const glm::dvec4& texel = slice[static_cast<size_t>(y) * columns + x];
			return texel.r + texel.g + texel.b;
		}

		// The fixture's quad (2 x 2 m in local XY, single-sided, facing local +Z) at `position`, turned by `yawDegrees` about Y
		// and scaled by `scale`, casting shadows: a caster faces its light, as the shadow passes cull back faces.
		MeshDrawItem MakeCaster(const Test::SceneRendererIntegrationFixture& fixture, const glm::vec3& position, float yawDegrees, const glm::vec3& scale)
		{
			MeshDrawItem item = fixture.Snapshot().Meshes.front();
			item.World = glm::scale(glm::rotate(glm::translate(glm::mat4(1.0f), position), glm::radians(yawDegrees), glm::vec3(0.0f, 1.0f, 0.0f)), scale);
			item.CastShadows = true;
			return item;
		}

		Status RenderVolumeStatus(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture, const RenderSnapshot& snapshot)
		{
			auto list = device.CreateCommandList();
			REQUIRE(list);
			(*list)->open();
			const Status rendered = fixture.Renderer().Render(**list, snapshot);
			(*list)->close();
			fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(**list));
			return rendered;
		}

		// The fixture's snapshot without meshes or ambient light, its fog `fog` lit in a volume of `volume`, and no light.
		RenderSnapshot MakeVolumeSnapshot(Test::SceneRendererIntegrationFixture& fixture, const RenderFog& fog, const RenderVolumetricFog& volume)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Meshes.clear();
			snapshot.Environment = RenderEnvironment{ .Environment = {}, .Intensity = 1.0f, .ShowSkybox = false, .FallbackColor = glm::vec3(0.0f) };
			snapshot.Fog = fog;
			snapshot.VolumetricFog = volume;
			return snapshot;
		}

	}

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
			// +infinity, as any input past the far side, maps to the far side.
			const float infinity = std::numeric_limits<float>::infinity();
			CHECK(GetVolumetricFogDepthSlice(infinity, Far, Slices) == 64.0f);
			CHECK(GetVolumetricFogSliceDepth(infinity, Far, Slices) == Far);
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

			// A 4K Medium view's froxels are widened to 16 pixels past the cap, which Grid.w carries.
			const VolumetricFogGrid uhd = MakeVolumetricFogGrid(RenderVolumetricFog{ .Enabled = true }, 3840, 2160, 1000.0f);
			CHECK(MakeVolumetricFogConstants(RenderVolumetricFog{ .Enabled = true }, uhd, 3840, 2160).Grid == glm::uvec4(240, 135, 64, 16));

			// An empty grid: no depth and no froxel scale.
			const VolumetricFogConstants none = MakeVolumetricFogConstants(fog, VolumetricFogGrid{}, 0, 0);
			CHECK(none.Grid == glm::uvec4(0));
			CHECK(none.Slicing == glm::vec4(0.0f));
		}

		// Decision 3C: with no light, the in-scatter is the Fog's colour times the share of light the medium took, and the
		// transmittance Beer-Lambert's along the view depth from StartDistance, M32's analytic fog exactly (Common/Fog.slang's
		// EvaluateFog without its cap): every slice of every column, within the volume's binary16. The view counts its froxels.
		TEST_CASE("VolumetricFog: a homogeneous fog without lights integrates to M32's analytic fog" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.3f, 0.5f, 0.7f), .Density = 0.1f, .StartDistance = 1.0f };
			const RenderVolumetricFog volume{ .Enabled = true, .MaxDistance = 15.0f };
			fixture.Submit(MakeVolumeSnapshot(fixture, fog, volume));
			const VolumetricFogGrid grid = MakeVolumetricFogGrid(volume, 64, 64, 20.0f);
			REQUIRE(grid.Columns == 8);
			REQUIRE(grid.Slices == 64);
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.VolumetricFroxels == 8 * 8 * 64);
			CHECK(Test::SceneRendererIntegrationFixture::FindPass(stats, "VolumetricFog") != nullptr);
			for (const uint32_t slice : { 0U, 1U, 5U, 20U, 40U, 63U })
			{
				CAPTURE(slice);
				const double depth = static_cast<double>(GetVolumetricFogSliceDepth(static_cast<float>(slice + 1), grid.FarDepth, grid.Slices));
				const double transmittance = std::exp(-0.1 * std::max(depth - 1.0, 0.0));
				const glm::dvec3 inScatter = glm::dvec3(glm::vec3(fog.Color)) * (1.0 - transmittance);
				for (const glm::dvec4& texel : ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), slice))
				{
					CHECK(std::abs(texel.a - transmittance) < 2e-3);
					CHECK(glm::length(glm::dvec3(texel) - inScatter) < 2e-3);
				}
			}
		}

		// Decision 3C: a shadowed spot shining across the view (from x -5 m along +X at 6 m depth, its cone 25 degrees) behind a
		// horizontal bar 2 m from the lamp: in a black fog (no ambient term) the columns through the lit cone gather light, those
		// through the bar's shadow (a band 1 m either side of the axis where the view looks) and those outside the cone nearly
		// none. Read at the volume's far slice of the middle column, 32 x 32 froxels over a 256-pixel view.
		TEST_CASE("VolumetricFog: a shadowed spot's cone is brighter inside than outside, and dark behind its lamp's mullions" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 256, 256);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f };
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f });
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Spot,
				.Intensity = 200.0f,
				.Position = glm::vec3(-5.0f, 0.0f, -6.0f),
				.Direction = glm::vec3(1.0f, 0.0f, 0.0f),
				.Range = 20.0f,
				.InnerConeAngle = 22.0f,
				.OuterConeAngle = 25.0f,
				.CastShadows = true });
			snapshot.Meshes = { MakeCaster(fixture, glm::vec3(-3.0f, 0.0f, -6.0f), -90.0f, glm::vec3(1.5f, 0.4f, 1.0f)) };
			fixture.Submit(snapshot);
			const std::vector<glm::dvec4> far = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			const double lit = GetFarInScatter(far, 32, 16, 9);
			const double shadowed = GetFarInScatter(far, 32, 16, 16);
			const double outside = GetFarInScatter(far, 32, 16, 1);
			INFO("lit " << lit << ", shadowed " << shadowed << ", outside " << outside);
			CHECK(lit > 0.01);
			CHECK(shadowed < 0.25 * lit);
			CHECK(outside < 0.05 * lit);
			// Without its shadows the bar's band is lit too.
			snapshot.Lights.front().CastShadows = false;
			fixture.Submit(snapshot);
			CHECK(GetFarInScatter(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63), 32, 16, 16) > 0.5 * lit);
		}

		// Decision 3C: a low sun (shining along -Z and down) over a roof of two slabs with a gap between them, seen from below
		// looking up the light: in a black fog the columns through the gap's shaft gather the sun's light, those under the slabs
		// next to it far less; without the slabs every column is lit alike.
		TEST_CASE("VolumetricFog: the sun's shafts follow the cascades' shadows through a gap" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 256, 256);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f };
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f });
			// The sun straight down; two horizontal slabs 4 m up over the view's depth range, facing the sun, a 1.5 m gap between
			// them at x 0.
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Directional,
				.Intensity = 10.0f,
				.Direction = glm::vec3(0.0f, -1.0f, 0.0f),
				.CastShadows = true,
				.ShadowDistance = 20.0f,
				.CascadeCount = 2 });
			const auto slab = [&fixture](float x)
			{
				MeshDrawItem item = fixture.Snapshot().Meshes.front();
				item.World = glm::scale(glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(x, 4.0f, -8.0f)), glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f)),
					glm::vec3(4.0f, 8.0f, 1.0f));
				item.CastShadows = true;
				return item;
			};
			snapshot.Meshes = { slab(-4.75f), slab(4.75f) };
			fixture.Submit(snapshot);
			const std::vector<glm::dvec4> far = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			const double shaft = GetFarInScatter(far, 32, 16, 20);
			const double shadeLeft = GetFarInScatter(far, 32, 4, 20);
			const double shadeRight = GetFarInScatter(far, 32, 27, 20);
			INFO("shaft " << shaft << ", left " << shadeLeft << ", right " << shadeRight);
			CHECK(shaft > 0.01);
			CHECK(shadeLeft < 0.5 * shaft);
			CHECK(shadeRight < 0.5 * shaft);
			snapshot.Meshes.clear();
			fixture.Submit(snapshot);
			const std::vector<glm::dvec4> open = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			CHECK(GetFarInScatter(open, 32, 4, 20) > 0.8 * GetFarInScatter(open, 32, 16, 20));
		}

		// Decision 3C: a point light 6 m in front of the camera draws a halo whose in-scatter falls off from the column through
		// the lamp outward, in every direction alike; with a stronger LightIntensity the halo brightens in proportion.
		TEST_CASE("VolumetricFog: a point light draws a halo that falls off with distance" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 256, 256);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f };
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f });
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 50.0f, .Position = glm::vec3(0.0f, 0.0f, -6.0f), .Range = 15.0f });
			fixture.Submit(snapshot);
			const std::vector<glm::dvec4> far = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			const double centre = GetFarInScatter(far, 32, 16, 16);
			INFO("centre " << centre);
			CHECK(centre > 0.01);
			double previous = centre;
			for (const uint32_t x : { 19U, 23U, 27U, 31U })
			{
				CAPTURE(x);
				const double ring = GetFarInScatter(far, 32, x, 16);
				CHECK(ring < previous);
				previous = ring;
				// The halo is round: the same distance down as right (the lamp at the view's centre, column and row 16 both half a
				// froxel past it).
				CHECK(std::abs(GetFarInScatter(far, 32, 16, x) - ring) <= 0.05 * ring + 1e-4);
			}
			snapshot.VolumetricFog.LightIntensity = 2.0f;
			fixture.Submit(snapshot);
			CHECK(GetFarInScatter(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63), 32, 16, 16) == doctest::Approx(2.0 * centre).epsilon(0.01));
		}

		// Decision 3C: the volume is a pure function of the snapshot (a fixed jitter, no time): two renders of one snapshot write
		// the same bytes; an edit scene's view (a snapshot of no simulation time) draws its volume as a play view does.
		TEST_CASE("VolumetricFog: two captures of one view are byte-identical, and an edit scene draws its volume" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 128, 128);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.2f, 0.3f, 0.4f), .Density = 0.05f, .HeightDensity = 0.2f, .HeightFalloff = 0.5f };
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{ .Enabled = true, .Quality = RenderVolumetricFogQuality::High, .MaxDistance = 15.0f });
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 30.0f, .Position = glm::vec3(1.0f, 0.5f, -5.0f), .Range = 10.0f });
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Directional, .Intensity = 2.0f, .Direction = glm::normalize(glm::vec3(0.3f, -1.0f, -0.2f)) });
			fixture.Submit(snapshot);
			std::vector<std::vector<glm::dvec4>> first;
			for (const uint32_t slice : { 0U, 31U, 64U, 127U })
				first.push_back(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), slice));
			snapshot.FrameIndex += 1;
			fixture.Submit(snapshot);
			size_t index = 0;
			for (const uint32_t slice : { 0U, 31U, 64U, 127U })
			{
				CAPTURE(slice);
				CHECK(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), slice) == first[index++]);
			}
			CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 16 * 16 * 128);

			// An edit scene (not playing, no simulation time) extracted with its camera, its Fog and its VolumetricFog draws the
			// volume: the far slice of the middle column holds the Fog's light.
			Test::SceneTestFixture edit;
			Scene& scene = edit.GetScene();
			scene.CreateEntity("Camera").AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			Entity mist = scene.CreateEntity("Mist");
			mist.AddComponent<FogComponent>(FogComponent{ .Density = 0.05f });
			mist.AddComponent<VolumetricFogComponent>(VolumetricFogComponent{ .MaxDistance = 15.0f });
			static_cast<void>(TransformSystem::Update(scene));
			Result<RenderSnapshot> extracted = ExtractRenderSnapshot(scene, { .Width = 128, .Height = 128 });
			REQUIRE_MESSAGE(extracted.has_value(), extracted.error().ToString());
			REQUIRE(extracted->VolumetricFog.Enabled);
			extracted->FrameIndex = snapshot.FrameIndex + 1;
			fixture.Submit(*extracted);
			CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 16 * 16 * 64);
			const std::vector<glm::dvec4> far = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			CHECK(far[static_cast<size_t>(8) * 16 + 8].a < 1.0);
			CHECK(far[static_cast<size_t>(8) * 16 + 8].r > 0.0);
		}

		// Out of memory (Architecture §8.14 item 7): while the view's volume cannot be created, a render with a VolumetricFog
		// returns the error and draws the analytic fog's image (no volume recorded, no froxel counted, no VolumetricFog row); the
		// next render creates the volume and draws it.
		TEST_CASE("VolumetricFog: a volume that cannot be created draws M32's fog and fails nothing else" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu);
				const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.3f, 0.5f, 0.7f), .Density = 0.1f };
				RenderSnapshot analytic = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{});
				analytic.Meshes = fixture.Snapshot().Meshes;
				const Image without = fixture.Render(analytic);
				RenderSnapshot volumetric = analytic;
				volumetric.VolumetricFog = RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f };
				Status failed;
				{
					const Test::TextureCreationFails fails(device, [](const nvrhi::TextureDesc& desc)
					{
						return desc.dimension == nvrhi::TextureDimension::Texture3D && desc.width == 8;
					});
					failed = RenderVolumeStatus(device, fixture, volumetric);
					CHECK(fails.GetFailedCount() > 0);
				}
				REQUIRE_FALSE(failed.has_value());
				CHECK_FALSE(device.IsLost());
				CHECK(fixture.Renderer().GetVolumetricFogTexture() == nullptr);
				CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 0);
				CHECK(Test::SceneRendererIntegrationFixture::FindPass(fixture.Renderer().GetRenderStats(), "VolumetricFog") == nullptr);
				CHECK(fixture.Read().Pixels == without.Pixels);
				const Status recovered = RenderVolumeStatus(device, fixture, volumetric);
				REQUIRE_MESSAGE(recovered.has_value(), recovered.error().ToString());
				CHECK(fixture.Renderer().GetVolumetricFogTexture() != nullptr);
				CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 8 * 8 * 64);
			}
			device.RunGarbageCollection();
		}

		// Decision 3C (§8.14): the view's volume and its constants are per-view objects (place 2), released with the view's state
		// by a loss and created again by the next render; the pass's pipeline and the neutral volume are the pipeline set's
		// (place 1). A renderer drawing the volume reads back the same volume after the recovery.
		TEST_CASE("VolumetricFog: a renderer drawing the volume recovers from a device loss with the same image" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.3f, 0.5f, 0.7f), .Density = 0.1f };
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f });
			snapshot.Meshes = fixture.Snapshot().Meshes;
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 20.0f, .Position = glm::vec3(0.5f, 0.0f, -4.0f), .Range = 10.0f });
			GraphicsDevice& device = gpu.GetDevice();
			uint64_t frame = 90;
			Test::DeviceLossTest test;
			test.Owners = { "GpuResourceCache", "SceneRendererPipelines", "SceneRenderer" };
			test.Use = [&device, &fixture, &snapshot, &frame]() -> Result<std::vector<std::byte>>
			{
				std::vector<std::byte> bytes;
				for (uint32_t slot = 0; slot < device.GetFramesInFlight(); ++slot)
				{
					snapshot.FrameIndex = ++frame;
					ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle list, device.CreateCommandList());
					list->open();
					const Status rendered = fixture.Renderer().Render(*list, snapshot);
					list->close();
					fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(*list));
					ENGINE_TRY(rendered);
					nvrhi::ITexture* image = fixture.Renderer().GetFinalTexture();
					nvrhi::ITexture* volume = fixture.Renderer().GetVolumetricFogTexture();
					if (image == nullptr || volume == nullptr)
						return MakeError(ErrorCode::InvalidState, "the renderer has no final texture or no volume");
					Readback readback(device);
					ENGINE_TRY_ASSIGN(Image read, readback.ReadTexture(*image));
					ENGINE_TRY_ASSIGN(Image far, readback.ReadVolumeSlice(*volume, 63));
					bytes = std::move(read.Pixels);
					bytes.insert(bytes.end(), far.Pixels.begin(), far.Pixels.end());
				}
				return bytes;
			};
			// The view's targets reach their steady state in the pool first, as the other renderer loss cases do.
			for (uint32_t warmUp = 0; warmUp <= RenderTargetPool::DefaultKeepFrames; ++warmUp)
			{
				const Result<std::vector<std::byte>> steady = test.Use();
				REQUIRE_MESSAGE(steady.has_value(), steady.error().ToString());
			}
			const Result<Test::DeviceLossReport> report = Test::RunDeviceLossTest(gpu, test);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
		}
	}

}
