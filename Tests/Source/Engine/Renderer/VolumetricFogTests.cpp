#include "TestsPCH.h"

#include "Engine/Renderer/VolumetricFog.h"

#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Random.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/ProbeCapture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/TemporalHistory.h"
#include "Engine/Renderer/UiDrawList.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Renderer/VolumetricFogPass.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Shared/Rgb9e5.h"
#include "Shared/VolumetricFogConstants.h"
#include "Support/BindingSetCreationFails.h"
#include "Support/DeviceLossTest.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/RenderReference.h"
#include "Support/SceneTestFixture.h"
#include "Support/TextureCreationFails.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The volumetric fog (M64, Docs/Decisions/0086-m64-volumetric-light.md decisions 3A to 3E; Renderer/VolumetricFog.h): the
// view's froxel grid, the slices' mapping of view depth and the program's constants, on the CPU; then the VolumetricFog pass
// over synthetic snapshots (Test::SceneRendererIntegrationFixture), its integrated volume read back slice by slice
// (Readback::ReadVolumeSlice: in-scatter in rgb, transmittance in a, from the camera to each slice's far side); then the
// application (W64.3): the fogged passes' images with and without the volume, and the views that keep M32's fog.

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

		// The application's images (W64.3): 128 x 128 views of the fixture's camera (at the origin, looking down -Z), its quad
		// mesh, a white texture for the particles and the sprite, and the surfaces' materials.
		constexpr uint32_t ImageSize = 128;
		constexpr AssetHandle QuadMeshHandle{ 8910 };
		constexpr AssetHandle WhiteTextureHandle{ 0x6401 };
		constexpr AssetHandle PaneMaterialHandle{ 0x6402 };
		constexpr AssetHandle MirrorMaterialHandle{ 0x6403 };
		constexpr AssetHandle WallMaterialHandle{ 0x6404 };
		constexpr uint32_t WhiteTexels = 8;

		// A transparent grey pane (Blend, alpha 0.5), a mirror (white, metallic, smooth) and a double-sided wall that glows
		// white; 8 x 8 opaque white texels.
		void PublishImageAssets(Test::SceneRendererIntegrationFixture& fixture)
		{
			const auto material = [](const glm::vec4& baseColor, float metallic, float roughness, const glm::vec3& emissive, AlphaMode alphaMode, bool doubleSided)
			{
				MaterialData data;
				data.BaseColor = baseColor;
				data.Metallic = metallic;
				data.Roughness = roughness;
				data.Emissive = emissive;
				data.AlphaMode = alphaMode;
				data.DoubleSided = doubleSided;
				return CreateRef<MaterialData>(std::move(data));
			};
			fixture.Assets().Publish(PaneMaterialHandle, material(glm::vec4(0.5f, 0.5f, 0.5f, 0.5f), 0.0f, 1.0f, glm::vec3(0.0f), AlphaMode::Blend, false));
			fixture.Assets().Publish(MirrorMaterialHandle, material(glm::vec4(1.0f), 1.0f, 0.0f, glm::vec3(0.0f), AlphaMode::Opaque, false));
			fixture.Assets().Publish(WallMaterialHandle, material(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), 0.0f, 1.0f, glm::vec3(1.0f), AlphaMode::Opaque, true));
			Ref<TextureData> white = CreateRef<TextureData>();
			white->Format = TextureFormat::RGBA8Srgb;
			white->Width = WhiteTexels;
			white->Height = WhiteTexels;
			white->Mips = { TextureMip{ .Width = WhiteTexels, .Height = WhiteTexels, .Offset = 0, .Size = WhiteTexels * WhiteTexels * 4 } };
			for (uint32_t texel = 0; texel < WhiteTexels * WhiteTexels * 4; ++texel)
				white->Pixels.push_back(std::byte{ 255 });
			fixture.Assets().Publish(WhiteTextureHandle, white);
		}

		// The fixture's 128 x 128 view with `fog`, a grey clear colour, no ambient light and no mesh, SSR off.
		RenderSnapshot MakeImageView(Test::SceneRendererIntegrationFixture& fixture, const RenderFog& fog)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Meshes.clear();
			snapshot.PickTable.clear();
			snapshot.Camera.ClearColor = glm::vec3(0.4f);
			snapshot.Environment = RenderEnvironment{ .Environment = {}, .Intensity = 1.0f, .ShowSkybox = false, .FallbackColor = glm::vec3(0.0f) };
			snapshot.Post.SsrEnabled = false;
			snapshot.Fog = fog;
			return snapshot;
		}

		// The fixture's quad at `position`, scaled by `scale` in its plane, facing +Z, with `material`.
		MeshDrawItem MakeQuad(const glm::vec3& position, float scale, AssetHandle material, uint64_t entity)
		{
			return MeshDrawItem{ .World = glm::scale(glm::translate(glm::mat4(1.0f), position), glm::vec3(scale, scale, 1.0f)),
				.Mesh = QuadMeshHandle,
				.Materials = { material },
				.Entity = UUID(entity) };
		}

		// An emitter of three dark grey half-transparent particles round (0, 0, -6), lit or not (dark, so a lit one is not
		// saturated by its light).
		void AddParticles(RenderSnapshot& snapshot, bool lit)
		{
			const auto first = static_cast<uint32_t>(snapshot.Particles.size());
			for (const float x : { -0.8f, 0.0f, 0.8f })
				snapshot.Particles.push_back(ParticleItem{ .Position = glm::vec3(x, 0.2f * x, -6.0f), .Size = 1.0f, .Color = glm::vec4(0.1f, 0.1f, 0.1f, 0.5f) });
			snapshot.ParticleEmitters.push_back(ParticleEmitterItem{ .Texture = WhiteTextureHandle, .First = first, .Count = 3, .Entity = UUID(lit ? 6411 : 6410) });
			snapshot.ParticleEmitters.back().Lit = lit;
		}

		// White rain round the camera: every drop and splash slot at Rate 1, in a box of 10 m (the Precipitation cases' rain).
		RenderWeather MakeRain()
		{
			return RenderWeather{ .Enabled = true,
				.Precipitation = RenderPrecipitation::Rain,
				.Rate = 1.0f,
				.Area = 5.0f,
				.FallSpeed = 9.0f,
				.DropLength = 0.4f,
				.DropWidth = 0.03f,
				.Color = glm::vec4(1.0f),
				.Splashes = true,
				.SplashSize = 0.3f,
				.Seed = 7,
				.Time = 1.25 };
		}

		// A calm, foamless rectangle of water 20 m square, 1 m below the camera.
		WaterItem MakeCalmWater()
		{
			WaterItem water;
			water.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, -8.0f));
			water.Shape = RenderWaterShape::Rectangle;
			water.FoamAmount = 0.0f;
			water.RefractionStrength = 0.0f;
			water.Entity = UUID(6412);
			return water;
		}

		// The renderer's SceneColor (RGBA16_FLOAT, the linear radiance before exposure) per scene pixel, row-major.
		std::vector<glm::dvec3> ReadSceneRadiance(GraphicsDevice& device, SceneRenderer& renderer)
		{
			nvrhi::ITexture* texture = renderer.GetSceneColorTexture();
			REQUIRE(texture != nullptr);
			Readback readback(device);
			const Result<Image> image = readback.ReadTexture(*texture);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			std::vector<glm::dvec3> pixels;
			for (uint32_t y = 0; y < image->Height; ++y)
			{
				const std::span<const std::byte> row = image->GetRow(y);
				for (uint32_t x = 0; x < image->Width; ++x)
				{
					std::array<uint16_t, 4> halves{};
					std::memcpy(halves.data(), row.data() + static_cast<size_t>(x) * sizeof(halves), sizeof(halves));
					pixels.emplace_back(Test::HalfToDouble(halves[0]), Test::HalfToDouble(halves[1]), Test::HalfToDouble(halves[2]));
				}
			}
			return pixels;
		}

		// The pixels at which `a` and `b` differ, as row-major indices.
		std::vector<size_t> DifferingPixels(const Image& a, const Image& b)
		{
			std::vector<size_t> pixels;
			for (size_t pixel = 0; pixel * 4 < a.Pixels.size(); ++pixel)
			{
				if (!std::equal(a.Pixels.begin() + static_cast<ptrdiff_t>(pixel * 4), a.Pixels.begin() + static_cast<ptrdiff_t>(pixel * 4 + 4),
						b.Pixels.begin() + static_cast<ptrdiff_t>(pixel * 4)))
					pixels.push_back(pixel);
			}
			return pixels;
		}

		// The sum of the RGB channels of `image`, or of its pixels in [x0, x1) x [y0, y1).
		uint64_t SumRgb(const Image& image, uint32_t x0 = 0, uint32_t x1 = ImageSize, uint32_t y0 = 0, uint32_t y1 = ImageSize)
		{
			uint64_t sum = 0;
			for (uint32_t y = y0; y < y1; ++y)
				for (uint32_t x = x0; x < x1; ++x)
					for (size_t channel = 0; channel < 3; ++channel)
						sum += static_cast<uint64_t>(Test::SceneRendererIntegrationFixture::Channel(image, x, y, channel));
			return sum;
		}

		// Whether `a` and `b` hold the same bytes in [x0, x1) x [y0, y1).
		bool RegionsEqual(const Image& a, const Image& b, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1)
		{
			for (uint32_t y = y0; y < y1; ++y)
			{
				const std::span<const std::byte> first = a.GetRow(y).subspan(static_cast<size_t>(x0) * 4, static_cast<size_t>(x1 - x0) * 4);
				const std::span<const std::byte> second = b.GetRow(y).subspan(static_cast<size_t>(x0) * 4, static_cast<size_t>(x1 - x0) * 4);
				if (!std::ranges::equal(first, second))
					return false;
			}
			return true;
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3C): `snapshot` through `history`
		// (RenderViewHistory::Apply at `deltaTime`), rendered by the fixture as its frame `++frame`.
		void RenderThrough(Test::SceneRendererIntegrationFixture& fixture, RenderViewHistory& history, RenderSnapshot snapshot, float deltaTime, uint64_t& frame)
		{
			history.Apply(snapshot, deltaTime);
			snapshot.FrameIndex = ++frame;
			fixture.Submit(snapshot);
		}

		// M66: a capture's warm-up of `snapshot`: `history` reset, then CaptureWarmupFrames renders at delta time 0.
		void RenderWarmup(Test::SceneRendererIntegrationFixture& fixture, RenderViewHistory& history, const RenderSnapshot& snapshot, uint64_t& frame)
		{
			history.Reset();
			for (uint32_t render = 0; render < CaptureWarmupFrames; ++render)
				RenderThrough(fixture, history, snapshot, 0.0f, frame);
		}

		// M66: the far slice's in-scatter sums (r + g + b), every column, row-major.
		std::vector<double> ReadFarInScatter(GraphicsDevice& device, SceneRenderer& renderer, uint32_t slices)
		{
			std::vector<double> sums;
			for (const glm::dvec4& texel : ReadVolumeSlice(device, renderer, slices - 1))
				sums.push_back(texel.r + texel.g + texel.b);
			return sums;
		}

		// M66: the sum of the squared differences between horizontal and vertical neighbours of a `columns`-wide grid of values:
		// the energy of its steps.
		double GetStepEnergy(const std::vector<double>& values, uint32_t columns)
		{
			double energy = 0.0;
			const auto rows = static_cast<uint32_t>(values.size() / columns);
			for (uint32_t y = 0; y < rows; ++y)
			{
				for (uint32_t x = 0; x < columns; ++x)
				{
					const double value = values[static_cast<size_t>(y) * columns + x];
					if (x + 1 < columns)
						energy += (values[static_cast<size_t>(y) * columns + x + 1] - value) * (values[static_cast<size_t>(y) * columns + x + 1] - value);
					if (y + 1 < rows)
						energy += (values[static_cast<size_t>(y + 1) * columns + x] - value) * (values[static_cast<size_t>(y + 1) * columns + x] - value);
				}
			}
			return energy;
		}

		// M66: a hard spot (inner and outer 8 degrees) shining across the fixture's view from x -6 m along +X, 8 m deep, tilted
		// 10 degrees up so its edges cross the columns as well as the rows, in a black fog whose volume reaches 15 m.
		RenderSnapshot MakeHardConeSnapshot(Test::SceneRendererIntegrationFixture& fixture)
		{
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, RenderFog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f },
				RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f });
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Spot,
				.Intensity = 150.0f,
				.Position = glm::vec3(-6.0f, -1.0f, -8.0f),
				.Direction = glm::normalize(glm::vec3(1.0f, 0.18f, 0.0f)),
				.Range = 20.0f,
				.InnerConeAngle = 8.0f,
				.OuterConeAngle = 8.0f });
			snapshot.Camera.Entity = UUID(6600);
			return snapshot;
		}

	}

	TEST_SUITE("Renderer")
	{
		// Decision 3C: froxels of 16 pixels at Low and 8 at Medium and High over the scene resolution (ceil, stretched), 64, 64
		// and 128 slices; at most the 1080p view's froxel columns, a larger view's froxels widened past it; the far depth is
		// MaxDistance or the camera's far clip where nearer. M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision
		// 3A): Ultra's 4-pixel froxels and 64 slices, capped at the 1080p view's 480 x 270 columns, so a 4K Ultra view's froxels
		// are 8 pixels.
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
			CHECK(GetVolumetricFogMaxColumns(RenderVolumetricFogQuality::Ultra) == 129600);
			CHECK(GetVolumetricFogTilePixels(RenderVolumetricFogQuality::Ultra) == 4);
			CHECK(GetVolumetricFogSlices(RenderVolumetricFogQuality::Ultra) == 64);

			// Ultra: 4-pixel froxels and 64 slices at 1080p, 8,294,400 froxels; a 4K Ultra view's froxels widen to 8 pixels.
			const RenderVolumetricFog ultra{ .Enabled = true, .Quality = RenderVolumetricFogQuality::Ultra, .MaxDistance = 400.0f };
			const VolumetricFogGrid ultraHd = MakeVolumetricFogGrid(ultra, 1920, 1080, 1000.0f);
			CHECK(ultraHd == VolumetricFogGrid{ .Columns = 480, .Rows = 270, .Slices = 64, .TilePixels = 4, .FarDepth = 400.0f });
			CHECK(ultraHd.GetFroxelCount() == 8294400);
			CHECK(MakeVolumetricFogGrid(ultra, 3840, 2160, 1000.0f) == VolumetricFogGrid{ .Columns = 480, .Rows = 270, .Slices = 64, .TilePixels = 8, .FarDepth = 400.0f });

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

			// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3F): 144 bytes. Without a history the render reads
			// none: frame 0's jitter (none), the weight 1, no previous words and the identity.
			CHECK(sizeof(VolumetricFogConstants) == 144);
			CHECK(constants.Temporal == glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
			CHECK(constants.Previous == glm::vec4(0.0f));
			CHECK(constants.PreviousViewProjection == glm::mat4(1.0f));
			// A history of n renders: frame n's jitter, the weight 1 / min(n + 1, 8), the previous far depth and matrix, and the
			// clamp only at a positive delta time while the view, a light or the medium changed.
			const glm::mat4 previous = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f));
			VolumetricFogHistoryInputs history{ .Valid = true,
				.Frames = 3,
				.PreviousViewProjection = previous,
				.PreviousFarDepth = 120.0f,
				.Changed = true,
				.DeltaTime = 0.016f };
			const VolumetricFogConstants third = MakeVolumetricFogConstants(fog, grid, 1001, 601, history);
			CHECK(third.Temporal == glm::vec4(GetVolumetricFogJitter(3), 0.25f));
			CHECK(third.Previous == glm::vec4(120.0f, 0.0f, 0.0f, 1.0f));
			CHECK(third.PreviousViewProjection == previous);
			CHECK(third.Grid == constants.Grid);
			CHECK(third.Medium == constants.Medium);
			history.Frames = 20;
			CHECK(MakeVolumetricFogConstants(fog, grid, 1001, 601, history).Temporal == glm::vec4(GetVolumetricFogJitter(4), 0.125f));
			history.Frames = std::numeric_limits<uint32_t>::max();
			CHECK(MakeVolumetricFogConstants(fog, grid, 1001, 601, history).Temporal.w == 0.125f);
			history.Frames = 3;
			for (const float deltaTime : { 0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
			{
				CAPTURE(deltaTime);
				history.DeltaTime = deltaTime;
				CHECK(MakeVolumetricFogConstants(fog, grid, 1001, 601, history).Previous.w == 0.0f);
			}
			history.DeltaTime = 0.016f;
			history.Changed = false;
			CHECK(MakeVolumetricFogConstants(fog, grid, 1001, 601, history).Previous.w == 0.0f);
			history.Changed = true;
			// An orthographic previous view's depth: far - clip.z (far - near).
			history.PreviousOrthographic = true;
			history.PreviousNearClip = 0.5f;
			history.PreviousFarClip = 80.0f;
			CHECK(MakeVolumetricFogConstants(fog, grid, 1001, 601, history).Previous == glm::vec4(120.0f, -79.5f, 80.0f, 1.0f));
			// A history it cannot read is a reset render: not valid, empty, a matrix or a far depth that is not usable, or an
			// orthographic view without usable clip planes.
			const auto reset = [&fog, &grid](const VolumetricFogHistoryInputs& inputs)
			{
				const VolumetricFogConstants made = MakeVolumetricFogConstants(fog, grid, 1001, 601, inputs);
				return made.Temporal == glm::vec4(0.0f, 0.0f, 0.0f, 1.0f) && made.Previous == glm::vec4(0.0f) && made.PreviousViewProjection == glm::mat4(1.0f);
			};
			CHECK_FALSE(reset(history));
			VolumetricFogHistoryInputs unusable = history;
			unusable.Valid = false;
			CHECK(reset(unusable));
			unusable = history;
			unusable.Frames = 0;
			CHECK(reset(unusable));
			unusable = history;
			unusable.PreviousViewProjection[2][1] = std::numeric_limits<float>::quiet_NaN();
			CHECK(reset(unusable));
			for (const float farDepth : { 0.0f, -5.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
			{
				CAPTURE(farDepth);
				unusable = history;
				unusable.PreviousFarDepth = farDepth;
				CHECK(reset(unusable));
			}
			unusable = history;
			unusable.PreviousFarClip = 0.25f;
			CHECK(reset(unusable));
			unusable.PreviousFarClip = std::numeric_limits<float>::infinity();
			CHECK(reset(unusable));
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3C): the frozen table: x the base-2 radical inverse of
		// the frame shifted half a column, y the same of 3 f mod 8, z (5 f mod 8) / 8 of a slice; frame 0 at the column's centre
		// and the froxel's fixed point. Each axis takes each eighth of its range once in eight frames, and the table repeats every
		// CaptureWarmupFrames renders, so a capture's warm-up takes each sample once.
		TEST_CASE("VolumetricFog: the jitter sequence stratifies each axis in eighths and repeats every CaptureWarmupFrames renders")
		{
			CHECK(VolumetricFogJitterSequenceLength == CaptureWarmupFrames);
			const std::array<glm::vec3, 8> table = { glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(-0.5f, -0.25f, 0.625f), glm::vec3(0.25f, 0.375f, 0.25f),
				glm::vec3(-0.25f, -0.5f, 0.875f), glm::vec3(0.125f, 0.125f, 0.5f), glm::vec3(-0.375f, -0.125f, 0.125f), glm::vec3(0.375f, 0.25f, 0.75f),
				glm::vec3(-0.125f, -0.375f, 0.375f) };
			for (uint32_t frame = 0; frame < CaptureWarmupFrames; ++frame)
			{
				CAPTURE(frame);
				CHECK(GetVolumetricFogJitter(frame) == table[frame]);
				CHECK(GetVolumetricFogJitter(frame + CaptureWarmupFrames) == table[frame]);
				CHECK(GetVolumetricFogJitter(frame + 1000 * CaptureWarmupFrames) == table[frame]);
			}
			CHECK(GetVolumetricFogJitter(std::numeric_limits<uint32_t>::max()) == table[7]);
			// Each axis's eighths, x and y over [-1/2, 1/2) and z over [0, 1): every one taken once.
			for (int axis = 0; axis < 3; ++axis)
			{
				CAPTURE(axis);
				std::array<int, 8> taken{};
				for (const glm::vec3& jitter : table)
				{
					const float offset = axis == 2 ? jitter[axis] : jitter[axis] + 0.5f;
					const float eighth = offset * 8.0f;
					REQUIRE(eighth == std::floor(eighth));
					REQUIRE(eighth >= 0.0f);
					REQUIRE(eighth < 8.0f);
					++taken[static_cast<size_t>(eighth)];
				}
				CHECK(taken == std::array<int, 8>{ 1, 1, 1, 1, 1, 1, 1, 1 });
			}
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 4.8's keyed clamp; the W66.2 review's finding 4): the
		// clamp's three keys, each alone: any element of the unjittered view-projection, any byte of a light (its Radiance, its
		// ShadowSlot), the list's length, and any field of the VolumetricFog change the lighting; equal inputs (copies included)
		// and two empty lists do not.
		TEST_CASE("VolumetricFog: the clamp's keys find a moved view, a changed light and a changed VolumetricFog, and nothing else")
		{
			const glm::mat4 viewProjection = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f)
				* glm::lookAt(glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			std::vector<ShaderLight> lights(3);
			for (size_t index = 0; index < lights.size(); ++index)
			{
				lights[index].Position = Float3(static_cast<float>(index), 1.0f, -2.0f);
				lights[index].Type = ShaderLightTypeSpot;
				lights[index].Radiance = Float3(1.0f, 0.5f, 0.25f);
				lights[index].InverseRangeSquared = 0.01f;
			}
			const RenderVolumetricFog medium{ .Enabled = true };
			const std::vector<ShaderLight> copies = lights;
			const auto changed = [&viewProjection, &lights, &medium](const glm::mat4& otherViewProjection, std::span<const ShaderLight> otherLights, const RenderVolumetricFog& otherMedium)
			{
				return IsVolumetricFogLightingChanged(viewProjection, otherViewProjection, lights, otherLights, medium, otherMedium);
			};
			CHECK_FALSE(changed(viewProjection, lights, medium));
			CHECK_FALSE(changed(glm::mat4(viewProjection), copies, RenderVolumetricFog(medium)));
			CHECK_FALSE(IsVolumetricFogLightingChanged(viewProjection, viewProjection, {}, {}, medium, medium));

			// The view: each element of the matrix alone, by its next float.
			for (glm::length_t column = 0; column < 4; ++column)
			{
				for (glm::length_t row = 0; row < 4; ++row)
				{
					CAPTURE(column);
					CAPTURE(row);
					glm::mat4 moved = viewProjection;
					moved[column][row] = std::nextafter(moved[column][row], std::numeric_limits<float>::infinity());
					CHECK(changed(moved, lights, medium));
				}
			}

			// The lights: one light's Radiance, its ShadowSlot, one more or one fewer, none.
			std::vector<ShaderLight> other = lights;
			other[1].Radiance.x += 0.5f;
			CHECK(changed(viewProjection, other, medium));
			other = lights;
			other[2].ShadowSlot = 5;
			CHECK(changed(viewProjection, other, medium));
			other = lights;
			other.push_back(lights.front());
			CHECK(changed(viewProjection, other, medium));
			other.resize(2);
			CHECK(changed(viewProjection, other, medium));
			CHECK(changed(viewProjection, {}, medium));

			// The VolumetricFog: each field alone.
			const std::array<RenderVolumetricFog, 7> media = { RenderVolumetricFog{ .Enabled = false },
				RenderVolumetricFog{ .Enabled = true, .Quality = RenderVolumetricFogQuality::Ultra }, RenderVolumetricFog{ .Enabled = true, .MaxDistance = 149.0f },
				RenderVolumetricFog{ .Enabled = true, .Scattering = 0.5f }, RenderVolumetricFog{ .Enabled = true, .Anisotropy = 0.0f },
				RenderVolumetricFog{ .Enabled = true, .SunIntensity = 2.0f }, RenderVolumetricFog{ .Enabled = true, .LightIntensity = 0.0f } };
			for (size_t field = 0; field < media.size(); ++field)
			{
				CAPTURE(field);
				CHECK(changed(viewProjection, lights, media[field]));
			}
		}

		// M66 (decision 3C; the W66.2 review's finding 6): a history is an R32_UINT 3D texture of its grid's size (1 x 1 x 1 for an
		// empty grid), with storage, kept in ShaderResource between command lists, as the volume is.
		TEST_CASE("VolumetricFog: a history is an R32_UINT volume of its grid's size with storage, kept as a shader resource")
		{
			const nvrhi::TextureDesc history = VolumetricFogPass::GetHistoryDesc(VolumetricFogGrid{ .Columns = 240, .Rows = 135, .Slices = 128, .TilePixels = 8, .FarDepth = 150.0f });
			CHECK(history.dimension == nvrhi::TextureDimension::Texture3D);
			CHECK(history.format == nvrhi::Format::R32_UINT);
			CHECK(VolumetricFogPass::HistoryFormat == nvrhi::Format::R32_UINT);
			CHECK(history.width == 240);
			CHECK(history.height == 135);
			CHECK(history.depth == 128);
			CHECK(history.mipLevels == 1);
			CHECK(history.isUAV);
			CHECK_FALSE(history.isRenderTarget);
			CHECK(history.initialState == nvrhi::ResourceStates::ShaderResource);
			CHECK(history.keepInitialState);
			const nvrhi::TextureDesc empty = VolumetricFogPass::GetHistoryDesc(VolumetricFogGrid{});
			CHECK(empty.width == 1);
			CHECK(empty.height == 1);
			CHECK(empty.depth == 1);
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decisions 3C and 4.1; Shared/Rgb9e5.h): the history's RGB9E5,
		// one source for the CPU and the GPU. Values the format holds round-trip exactly; others round to the nearest step of
		// their largest channel's power of two (each within half a step); the largest value is 65,408, above which (and for
		// infinity) every channel saturates; a negative, NaN or zero channel packs as 0.
		TEST_CASE("VolumetricFog: the packed history round-trips within RGB9E5's rounding and saturates at RGB9E5's largest value")
		{
			CHECK(PackRgb9e5(Float3(0.0f)) == 0U);
			CHECK(UnpackRgb9e5(0U) == Float3(0.0f));
			// Exact values, their bits pinned: 1, 0.5 and 0.25 at the exponent 16 (bias 15, 2^0) with mantissas 256, 128, 64.
			const uint32_t packed = PackRgb9e5(Float3(1.0f, 0.5f, 0.25f));
			CHECK(packed == (256U | (128U << 9) | (64U << 18) | (16U << 27)));
			CHECK(UnpackRgb9e5(packed) == Float3(1.0f, 0.5f, 0.25f));
			for (const Float3 exact : { Float3(65408.0f, 0.0f, 128.0f), Float3(3.0f, 2.5f, 0.125f), Float3(1.0f / 65536.0f, 0.0f, 0.0f) })
			{
				CAPTURE(exact.x);
				CHECK(UnpackRgb9e5(PackRgb9e5(exact)) == exact);
			}
			// The largest value and saturation, channel by channel.
			CHECK(Rgb9e5Largest == 65408.0f);
			const float infinity = std::numeric_limits<float>::infinity();
			CHECK(UnpackRgb9e5(PackRgb9e5(Float3(1.0e6f, infinity, 65504.0f))) == Float3(65408.0f));
			CHECK(UnpackRgb9e5(PackRgb9e5(Float3(-1.0f, std::numeric_limits<float>::quiet_NaN(), -infinity))) == Float3(0.0f));
			// A mantissa that rounds up to 512 moves to the next exponent: 1.999 is 2 within half of its step (2^-8).
			CHECK(UnpackRgb9e5(PackRgb9e5(Float3(1.999f, 0.0f, 0.0f))) == Float3(2.0f, 0.0f, 0.0f));
			// Arbitrary colours: each channel within half of the packed step, 2^(exponent - 24), which is the step of the largest
			// channel's power of two, 2^(floor(log2(largest)) - 8), or twice it when the largest rounds up to the next power.
			Random random(66);
			for (int sample = 0; sample < 2000; ++sample)
			{
				const float scale = std::ldexp(1.0f, static_cast<int>(random.NextU32() % 40U) - 24);
				const Float3 color(random.NextFloat() * scale, random.NextFloat() * scale, random.NextFloat() * scale);
				const uint32_t bits = PackRgb9e5(color);
				const Float3 round = UnpackRgb9e5(bits);
				const float largest = std::max({ color.x, color.y, color.z });
				int power = 0;
				static_cast<void>(std::frexp(largest, &power));
				const float expected = std::ldexp(1.0f, std::max(power - 1, -16) - 8);
				const float step = std::ldexp(1.0f, static_cast<int>(bits >> 27) - 24);
				INFO("colour " << color.x << ", " << color.y << ", " << color.z);
				CHECK((step == expected || (step == 2.0f * expected && largest >= 511.5f * expected)));
				for (int channel = 0; channel < 3; ++channel)
					CHECK(std::abs(round[channel] - color[channel]) <= 0.5f * step);
			}
		}

		// Decision 3C: with no light, the in-scatter is the Fog's colour times the share of light the medium took, and the
		// transmittance Beer-Lambert's along the view depth from StartDistance, M32's analytic fog exactly (Common/Fog.slang's
		// EvaluateFog without its cap): every slice of every column, within the volume's binary16. The view counts its froxels.
		// Decision 3D (the W64.3 review's finding 1): the fold then draws M32's image, within binary16, at every pixel: a glowing
		// quad inside the volume (8 m), one beyond its far side (18 m, inside the far clip) and the sky fogged with FogSkybox,
		// at a MaxOpacity of 1 and of 0.5, which caps the fold as it caps the analytic fog (the volume's transmittance T, the
		// division by the amount and the cap each change the image).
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
			// Readback::ReadVolumeSlice refuses a slice past the volume's depth and a texture that is not 3D.
			Readback readback(gpu.GetDevice());
			const Result<Image> pastDepth = readback.ReadVolumeSlice(*fixture.Renderer().GetVolumetricFogTexture(), grid.Slices);
			REQUIRE_FALSE(pastDepth.has_value());
			CHECK(pastDepth.error().GetCode() == ErrorCode::InvalidArgument);
			const Result<Image> flat = readback.ReadVolumeSlice(*fixture.Renderer().GetFinalTexture(), 0);
			REQUIRE_FALSE(flat.has_value());
			CHECK(flat.error().GetCode() == ErrorCode::InvalidArgument);

			PublishImageAssets(fixture);
			RenderSnapshot quads = MakeVolumeSnapshot(fixture, fog, volume);
			quads.Meshes = { MakeQuad(glm::vec3(-1.5f, 0.0f, -8.0f), 1.0f, WallMaterialHandle, 6420),
				MakeQuad(glm::vec3(2.5f, 0.0f, -18.0f), 3.0f, WallMaterialHandle, 6421) };
			for (const float opacity : { 1.0f, 0.5f })
			{
				CAPTURE(opacity);
				quads.Fog.MaxOpacity = opacity;
				RenderSnapshot analytic = quads;
				analytic.VolumetricFog.Enabled = false;
				analytic.FrameIndex = ++quads.FrameIndex;
				fixture.Submit(analytic);
				const std::vector<glm::dvec3> expected = ReadSceneRadiance(gpu.GetDevice(), fixture.Renderer());
				++quads.FrameIndex;
				fixture.Submit(quads);
				REQUIRE(fixture.Renderer().GetVolumetricFogTexture() != nullptr);
				const std::vector<glm::dvec3> actual = ReadSceneRadiance(gpu.GetDevice(), fixture.Renderer());
				REQUIRE(actual.size() == expected.size());
				size_t mismatched = 0;
				double largest = 0.0;
				for (size_t pixel = 0; pixel < actual.size(); ++pixel)
				{
					const double difference = glm::length(actual[pixel] - expected[pixel]);
					largest = std::max(largest, difference);
					mismatched += difference < 5e-3 ? 0U : 1U;
				}
				INFO("largest difference " << largest);
				CHECK(mismatched == 0);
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

		// M66 (the W66.1 review's follow-up 1, the W66.2 review's follow-up 8): a lamp's own occluder shadows the beam's first
		// slice. A spot (20 degrees) shines along +X from the view's middle, 13.3 m deep in a slice 1.6 m thick (Ultra's 4-pixel
		// columns over a volume reaching 200 m), a shadow-casting plate 5 cm in front of it covering its cone. The light's sample
		// moves toward the light for its shadow tap by half the slice, but by at most half its distance to the lamp: the columns
		// 0.36 and 0.6 m from the lamp, within half a slice of it, stay as dark as the beam 3 m on (moved half a slice they pass
		// the apex, where the tap reads no shadow, and light up as if the plate were not there).
		TEST_CASE("VolumetricFog: a lamp's own occluder shadows the beam's first slice" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 64;
			constexpr float Depth = 13.29f;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, RenderFog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f },
				RenderVolumetricFog{ .Enabled = true, .Quality = RenderVolumetricFogQuality::Ultra, .MaxDistance = 200.0f, .Anisotropy = 0.0f });
			snapshot.Camera.FarClip = 200.0f;
			snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 2.0f, 0.1f, 200.0f, Size, Size);
			// The lamp on the boundary of columns 31 and 32 and on row 32's centre ray; the slice holding it.
			const float tanHalf = std::tan(glm::radians(30.0f));
			const glm::vec3 lamp(0.0f, -Depth * tanHalf / 64.0f, -Depth);
			const auto slice = static_cast<uint32_t>(GetVolumetricFogDepthSlice(Depth, 200.0f, 64));
			const float thickness = GetVolumetricFogSliceDepth(static_cast<float>(slice + 1), 200.0f, 64) - GetVolumetricFogSliceDepth(static_cast<float>(slice), 200.0f, 64);
			REQUIRE(thickness > 1.5f);
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Spot,
				.Intensity = 200.0f,
				.Position = lamp,
				.Direction = glm::vec3(1.0f, 0.0f, 0.0f),
				.Range = 20.0f,
				.InnerConeAngle = 18.0f,
				.OuterConeAngle = 20.0f,
				.CastShadows = true });
			snapshot.Meshes = { MakeCaster(fixture, lamp + glm::vec3(0.05f, 0.0f, 0.0f), -90.0f, glm::vec3(0.5f, 0.5f, 1.0f)) };
			fixture.Submit(snapshot);
			const std::vector<double> shadowed = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			snapshot.Lights.front().CastShadows = false;
			fixture.Submit(snapshot);
			const std::vector<double> open = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			// Columns 33 and 34 (0.36 and 0.6 m from the lamp, within half the slice) and column 44 (3 m on).
			for (const uint32_t column : { 33U, 34U, 44U })
			{
				CAPTURE(column);
				const size_t index = static_cast<size_t>(32) * Columns + column;
				INFO("shadowed " << shadowed[index] << ", without the shadow " << open[index]);
				CHECK(open[index] > 1e-3);
				CHECK(shadowed[index] < 0.1 * open[index]);
			}
		}

		// Decision 3C: a sun straight down over a roof of two slabs 4 m up with a 1.5 m gap between them, seen level from below:
		// in a black fog the columns under the gap gather the sun's light, those under the slabs far less; without the slabs
		// every column is lit alike, at the light units' scale (Architecture §8.5: the sun's illuminance pi C I times the phase
		// 1 / 4 pi at g 0, times the share 1 - e^(-0.05 x 15) the fog scatters over the volume's 15 m, in each of the three
		// channels), proportional to SunIntensity and to Scattering.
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
			const double column = GetFarInScatter(open, 32, 16, 20);
			CHECK(GetFarInScatter(open, 32, 4, 20) > 0.8 * column);
			CHECK(column == doctest::Approx(3.0 * 2.5 * (1.0 - std::exp(-0.75))).epsilon(0.01));
			snapshot.VolumetricFog.SunIntensity = 2.0f;
			fixture.Submit(snapshot);
			CHECK(GetFarInScatter(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63), 32, 16, 20) == doctest::Approx(2.0 * column).epsilon(0.01));
			snapshot.VolumetricFog.SunIntensity = 1.0f;
			snapshot.VolumetricFog.Scattering = 0.5f;
			fixture.Submit(snapshot);
			CHECK(GetFarInScatter(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63), 32, 16, 20) == doctest::Approx(0.5 * column).epsilon(0.01));
		}

		// Decision 3C: a point light 6 m in front of the camera draws a halo whose in-scatter falls off from the column through
		// the lamp outward, in every direction alike; with a stronger LightIntensity the halo brightens in proportion; with an
		// Anisotropy of 0.6 the fog between the eye and the lamp (slice 39's far side at 5.86 m), whose light travels toward the
		// eye, scatters far more of it (Henyey-Greenstein's forward peak, about 10 times at g 0.6).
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
			const double isotropic = GetFarInScatter(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 39), 32, 16, 16);
			snapshot.VolumetricFog.LightIntensity = 2.0f;
			fixture.Submit(snapshot);
			CHECK(GetFarInScatter(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63), 32, 16, 16) == doctest::Approx(2.0 * centre).epsilon(0.01));
			snapshot.VolumetricFog.LightIntensity = 1.0f;
			snapshot.VolumetricFog.Anisotropy = 0.6f;
			fixture.Submit(snapshot);
			const double forward = GetFarInScatter(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 39), 32, 16, 16);
			INFO("isotropic " << isotropic << ", forward " << forward);
			CHECK(forward > 4.0 * isotropic);

			// The W64.3 review's follow-up: a lamp of intensity 1,000 at the top of LightIntensity's range, looked into at an
			// Anisotropy of 0.9, scatters more than binary16's largest finite value, and the volume stores that value, never
			// infinity.
			snapshot.VolumetricFog.Anisotropy = 0.9f;
			snapshot.VolumetricFog.LightIntensity = 100.0f;
			snapshot.Lights.front().Intensity = 1000.0f;
			fixture.Submit(snapshot);
			double brightest = 0.0;
			bool finite = true;
			for (const glm::dvec4& texel : ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63))
			{
				finite = finite && std::isfinite(texel.r) && std::isfinite(texel.g) && std::isfinite(texel.b);
				brightest = std::max({ brightest, texel.r, texel.g, texel.b });
			}
			CHECK(finite);
			CHECK(brightest == 65504.0);
			snapshot.Lights.front().Intensity = 50.0f;

			// Decision 3D's FogVolumeMinAmount (the W64.3 review's finding 1): in a fog so thin that the stored transmittance
			// rounds to 1 (an optical depth of about 1e-4), the bright lamp's in-scatter still adds light to the glowing wall 4 m
			// behind it at the view's centre.
			PublishImageAssets(fixture);
			snapshot.Meshes = { MakeQuad(glm::vec3(0.0f, 0.0f, -10.0f), 4.0f, WallMaterialHandle, 6422) };
			snapshot.Fog.Density = 1.0e-5f;
			snapshot.VolumetricFog.Anisotropy = 0.0f;
			RenderSnapshot plain = snapshot;
			plain.VolumetricFog.Enabled = false;
			fixture.Submit(plain);
			const glm::dvec3 wall = ReadSceneRadiance(gpu.GetDevice(), fixture.Renderer())[static_cast<size_t>(128) * 256 + 128];
			fixture.Submit(snapshot);
			const glm::dvec3 lit = ReadSceneRadiance(gpu.GetDevice(), fixture.Renderer())[static_cast<size_t>(128) * 256 + 128];
			INFO("wall " << wall.r << ", lit " << lit.r);
			CHECK(lit.r > wall.r + 1e-2);
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3B): a hard spot of 10 degrees shining across the view
		// from x -2 m along +X, 6 m deep on row 16's centre ray, through a black fog whose volume reaches 1,000 m, so its slices
		// there are 2.2 to 2.7 m deep: the beam (0.9 to 1.9 m wide over the columns read, four to nine rows tall) crosses less
		// than a slice. Seen side-on in one reset render, every column of row 16 from 2.8 m to 5.1 m from the lamp (columns 19 to
		// 30) lights its far slice, and its two neighbours' mean differs from it by at most a seventh of it (the light falls off as
		// 1 / d along the beam). A single point per froxel at its fixed depth falls in or out of the beam, so neighbouring columns
		// alternate (S22's checkerboard). The W66.1 review's findings 3 and 1: at High (128 slices, half as deep) each column reads
		// Medium's within 15 %, both the beam's chord integral, since each light's term is weighted by its share of the slice
		// (unweighted, High reads half of Medium); and beside the lamp, the spot 60 m deep seen side-on through a 1-degree view at
		// Ultra lights the seven columns after the lamp's (within two pixels of a 60-degree 1080p view) with d times the far
		// in-scatter even column to column within 15 % (d the column's distance from the lamp, the side-on beam's in-scatter
		// falling as 1 / d), since the clip is formed at the slice's point nearest the lamp, where binary32 keeps its digits:
		// formed from the eye, the parts of the columns nearest the lamp come out empty or several times too long.
		TEST_CASE("VolumetricFog: a narrow spot seen side-on lights its froxels evenly along its length" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 32;
			constexpr float Depth = 6.0f;
			constexpr float FarClip = 1000.0f;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f };
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{ .Enabled = true, .MaxDistance = FarClip, .Anisotropy = 0.0f });
			snapshot.Camera.FarClip = FarClip;
			snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 2.0f, 0.1f, FarClip, Size, Size);
			// Row 16's centre ray at the beam's depth: ndc y = 1 - 2 (16.5 / 32).
			const float tanHalfFov = std::tan(glm::radians(30.0f));
			const float rowHeight = (1.0f - 2.0f * 16.5f / static_cast<float>(Columns)) * tanHalfFov * Depth;
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Spot,
				.Intensity = 100.0f,
				.Position = glm::vec3(-2.0f, rowHeight, -Depth),
				.Direction = glm::vec3(1.0f, 0.0f, 0.0f),
				.Range = 20.0f,
				.InnerConeAngle = 10.0f,
				.OuterConeAngle = 10.0f });
			fixture.Submit(snapshot);
			const VolumetricFogGrid grid = MakeVolumetricFogGrid(snapshot.VolumetricFog, Size, Size, FarClip);
			REQUIRE(grid.Columns == Columns);
			REQUIRE(grid.FarDepth == FarClip);
			// The slices about the beam are deeper than it is wide.
			const float slice = std::floor(GetVolumetricFogDepthSlice(Depth, grid.FarDepth, grid.Slices));
			REQUIRE(GetVolumetricFogSliceDepth(slice + 1.0f, grid.FarDepth, grid.Slices) - GetVolumetricFogSliceDepth(slice, grid.FarDepth, grid.Slices) > 2.0f);
			const std::vector<glm::dvec4> far = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), grid.Slices - 1);
			for (uint32_t x = 19; x <= 30; ++x)
			{
				CAPTURE(x);
				const double left = GetFarInScatter(far, Columns, x - 1, 16);
				const double here = GetFarInScatter(far, Columns, x, 16);
				const double right = GetFarInScatter(far, Columns, x + 1, 16);
				INFO("columns " << left << ", " << here << ", " << right);
				CHECK(here > 1e-3);
				CHECK(std::abs(here - 0.5 * (left + right)) <= here / 7.0);
			}

			// High: the same chord integral over its thinner slices.
			RenderSnapshot high = snapshot;
			high.VolumetricFog.Quality = RenderVolumetricFogQuality::High;
			high.FrameIndex += 1;
			fixture.Submit(high);
			const std::vector<glm::dvec4> highFar = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 127);
			for (uint32_t x = 19; x <= 30; ++x)
			{
				CAPTURE(x);
				const double medium = GetFarInScatter(far, Columns, x, 16);
				const double fine = GetFarInScatter(highFar, Columns, x, 16);
				INFO("Medium " << medium << ", High " << fine);
				CHECK(std::abs(fine - medium) <= 0.15 * medium);
			}

			// Beside the lamp at Ultra: the hard 10-degree spot 60 m deep, seen side-on through a 1-degree view, so each 4-pixel column
			// spans 1/64 of a degree (a quarter of a pixel of a 60-degree 1080p view) and columns 14 to 20, after the lamp's 13 (of
			// 64), lie within two such pixels of it, where the clip formed from the eye lost its digits.
			constexpr uint32_t UltraColumns = 64;
			constexpr float NearDepth = 60.0f;
			constexpr float NarrowFov = 1.0f;
			RenderSnapshot ultra = snapshot;
			ultra.VolumetricFog.Quality = RenderVolumetricFogQuality::Ultra;
			ultra.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, NarrowFov, 2.0f, 0.1f, FarClip, Size, Size);
			const double halfWidth = std::tan(glm::radians(static_cast<double>(NarrowFov) / 2.0)) * NearDepth;
			const auto columnCentre = [halfWidth](uint32_t column)
			{
				return halfWidth * ((static_cast<double>(column) + 0.5) / (UltraColumns / 2.0) - 1.0);
			};
			const double lampX = columnCentre(13);
			const double ultraRow = (1.0 - 2.0 * 32.5 / UltraColumns) * halfWidth;
			ultra.Lights.front().Position = glm::vec3(static_cast<float>(lampX), static_cast<float>(ultraRow), -NearDepth);
			// A point source, so the inverse square holds down to the lights' 1 cm floor (a 5 cm source would flatten it there).
			ultra.Lights.front().SourceRadius = 0.0f;
			ultra.FrameIndex = high.FrameIndex + 1;
			fixture.Submit(ultra);
			REQUIRE(fixture.Renderer().GetRenderStats().VolumetricFroxels == UltraColumns * UltraColumns * 64);
			const std::vector<glm::dvec4> ultraFar = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			const auto distanceTimesLight = [&ultraFar, &columnCentre, lampX](uint32_t column)
			{
				return (columnCentre(column) - lampX) * GetFarInScatter(ultraFar, UltraColumns, column, 32);
			};
			// The nearest column lies more than the lights' 1 cm floor of distance from the lamp.
			REQUIRE(columnCentre(14) - lampX > 0.01);
			for (uint32_t column = 14; column < 20; ++column)
			{
				CAPTURE(column);
				const double here = distanceTimesLight(column);
				const double next = distanceTimesLight(column + 1);
				INFO("d times the in-scatter " << here << ", then " << next);
				CHECK(here > 1e-3);
				CHECK(std::abs(next - here) <= 0.15 * here);
			}
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3B; the W66.1 review's finding 2): rays inside a spot's
		// cone angle, which the clip's forward root decides (a turning beam sweeping past the camera). A hard 20-degree spot through
		// a black fog whose volume reaches 10 m, on row 16's centre ray: (a) 12 m ahead shining at the camera, so the rays within
		// 4 degrees of its axis stay in its cone over the whole volume, and a ray 14 degrees off leaves it 7 m out, short of the
		// lamp's last 2 m; (b) 2 m behind the camera shining along the view, so every ray within 20 degrees runs in its cone from
		// the camera on. The columns whose rays run in the cone light their far slice evenly (each within a seventh of its two
		// neighbours' mean), and in (a) the column leaving the cone early reads less than the centre one. With the two forward
		// roots swapped, (a)'s parts start past the lamp and (b)'s end before the camera: both empty.
		TEST_CASE("VolumetricFog: a spot shining at or away from the camera lights the part of each slice inside its cone" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 32;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f };
			RenderSnapshot snapshot = MakeVolumeSnapshot(fixture, fog, RenderVolumetricFog{ .Enabled = true, .MaxDistance = 10.0f, .Anisotropy = 0.0f });
			const float rowSlope = (1.0f - 2.0f * 16.5f / static_cast<float>(Columns)) * std::tan(glm::radians(30.0f));
			const auto render = [&fixture, &snapshot, &gpu](const glm::vec3& position, const glm::vec3& direction)
			{
				RenderSnapshot view = snapshot;
				view.Lights.push_back(LightData{ .Type = RenderLightType::Spot,
					.Intensity = 400.0f,
					.Position = position,
					.Direction = direction,
					.Range = 30.0f,
					.InnerConeAngle = 20.0f,
					.OuterConeAngle = 20.0f });
				view.FrameIndex = ++snapshot.FrameIndex;
				fixture.Submit(view);
				return ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			};
			const auto checkEven = [](const std::vector<glm::dvec4>& far, uint32_t first, uint32_t last)
			{
				for (uint32_t x = first; x <= last; ++x)
				{
					CAPTURE(x);
					const double left = GetFarInScatter(far, Columns, x - 1, 16);
					const double here = GetFarInScatter(far, Columns, x, 16);
					const double right = GetFarInScatter(far, Columns, x + 1, 16);
					INFO("columns " << left << ", " << here << ", " << right);
					CHECK(here > 1e-3);
					CHECK(std::abs(here - 0.5 * (left + right)) <= here / 7.0);
				}
			};
			{
				INFO("shining at the camera");
				const std::vector<glm::dvec4> at = render(glm::vec3(0.0f, rowSlope * 12.0f, -12.0f), glm::vec3(0.0f, 0.0f, 1.0f));
				checkEven(at, 15, 16);
				INFO("centre " << GetFarInScatter(at, Columns, 16, 16) << ", 14 degrees off " << GetFarInScatter(at, Columns, 24, 16));
				CHECK(GetFarInScatter(at, Columns, 24, 16) > 1e-3);
				CHECK(GetFarInScatter(at, Columns, 24, 16) < GetFarInScatter(at, Columns, 16, 16));
			}
			{
				INFO("shining away from the camera");
				checkEven(render(glm::vec3(0.0f, 0.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f)), 11, 20);
			}
		}

		// M66 (decision 3C): a capture's warm-up (eight renders at delta time 0 from a reset history) averages the jittered samples
		// of each froxel with the weights 1, 1/2, ..., 1/8: under a sun straight down in a homogeneous black fog, where every
		// sample of a froxel is the same, the warm-up's volume is the reset render's within RGB9E5's rounding (weights that did
		// not sum to one would scale it); across a hard cone's edges the warm-up's steps between neighbouring columns and rows hold
		// less energy than the reset render's (the jitter averages each froxel's footprint); and two warm-ups, another scene
		// between them, give the same bytes.
		TEST_CASE("VolumetricFog: a still view's history averages its eight jittered renders, and two warm-ups give the same bytes" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 32;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			uint64_t frame = 100;
			RenderViewHistory history;

			RenderSnapshot sun = MakeVolumeSnapshot(fixture, RenderFog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f },
				RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f });
			sun.Lights.push_back(LightData{ .Type = RenderLightType::Directional, .Intensity = 4.0f, .Direction = glm::vec3(0.0f, -1.0f, 0.0f) });
			sun.FrameIndex = ++frame;
			fixture.Submit(sun);
			const std::vector<double> sunReset = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			RenderWarmup(fixture, history, sun, frame);
			CHECK(fixture.Renderer().GetRenderStats().HistoryFrames == CaptureWarmupFrames - 1);
			const std::vector<double> sunWarm = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			REQUIRE(sunWarm.size() == sunReset.size());
			for (size_t column = 0; column < sunWarm.size(); ++column)
			{
				CAPTURE(column);
				REQUIRE(sunReset[column] > 0.1);
				CHECK(std::abs(sunWarm[column] - sunReset[column]) <= 5e-3 * sunReset[column]);
			}

			RenderSnapshot cone = MakeHardConeSnapshot(fixture);
			cone.FrameIndex = ++frame;
			fixture.Submit(cone);
			const double resetEnergy = GetStepEnergy(ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64), Columns);
			RenderWarmup(fixture, history, cone, frame);
			const std::vector<double> warm = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			const std::vector<glm::dvec4> warmMiddle = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 40);
			const double warmEnergy = GetStepEnergy(warm, Columns);
			INFO("step energy: reset " << resetEnergy << ", warmed up " << warmEnergy);
			REQUIRE(resetEnergy > 0.0);
			CHECK(warmEnergy < 0.8 * resetEnergy);
			RenderWarmup(fixture, history, sun, frame);
			RenderWarmup(fixture, history, cone, frame);
			CHECK(ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64) == warm);
			CHECK(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 40) == warmMiddle);
		}

		// M66 (decision 3C; the W66.2 review's finding 2): a view's renders bind the pass's two ping-pong sets, each history read
		// in one and written in the other, and keep both cached, so after its first render none creates a VolumetricFog set
		// again (counted through the device's binding-set creations, none failed): eight continuing renders after a warm-up
		// create none.
		TEST_CASE("VolumetricFog: a continuing view creates no binding set after its first render" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 256, 256);
			uint64_t frame = 150;
			RenderViewHistory history;
			const RenderSnapshot cone = MakeHardConeSnapshot(fixture);
			RenderWarmup(fixture, history, cone, frame);
			uint32_t created = 0;
			{
				const Test::BindingSetCreationFails counting(gpu.GetDevice(), [&created](const nvrhi::BindingSetDesc& desc, const nvrhi::IBindingLayout& /*layout*/)
				{
					const bool volumetric = std::any_of(desc.bindings.begin(), desc.bindings.end(), [](const nvrhi::BindingSetItem& item)
					{
						return item.type == nvrhi::ResourceType::Texture_UAV && item.slot == 1;
					}) && std::any_of(desc.bindings.begin(), desc.bindings.end(), [](const nvrhi::BindingSetItem& item)
					{
						return item.type == nvrhi::ResourceType::ConstantBuffer && item.slot == 11;
					});
					created += volumetric ? 1U : 0U;
					return false;
				});
				for (uint32_t render = 0; render < CaptureWarmupFrames; ++render)
					RenderThrough(fixture, history, cone, 0.0f, frame);
				CHECK(counting.GetFailedCount() == 0);
			}
			CHECK(fixture.Renderer().GetRenderStats().HistoryFrames == 2 * CaptureWarmupFrames - 1);
			CHECK(created == 0);
		}

		// M66 (decision 3C steps 2 and 3): eight renders of the hard cone at A warm the history up; the camera then turns 5
		// degrees about its vertical axis (B) and one render at delta time 0 (no clamp) reads the history reprojected through
		// the previous view: its volume is a fresh warm-up's at B within a tolerance, over the columns both views see. A
		// history read where its froxel now lies (no reprojection) misses by the turn's two and a half columns at the cone's
		// edges. The W66.2 review's findings 1 and 5:
		//   - the columns the turn reveals (30 and 31, outside A's view at every depth) reject the history: the same bytes as a
		//     reset render at B (without the uv test they read the history's clamped edge);
		//   - a render that Render refuses after the history applied B (an invalid shaded-light cap) records nothing, and the
		//     next render at B still reprojects through A, the recorded render's matrix (through the snapshot's previous
		//     camera, B, it would read A's history at B's own texels);
		//   - a still camera whose MaxDistance falls from 15 to 12 m reprojects through the previous far depth: one render is a
		//     fresh warm-up's at 12 m within the tolerance;
		//   - an orthographic view panned two and a half columns sideways reprojects through its depth range: one render is a
		//     fresh warm-up's at the panned view within the tolerance, over the columns both see.
		TEST_CASE("VolumetricFog: a turned camera reprojects its history" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 32;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			uint64_t frame = 200;
			RenderViewHistory history;
			const RenderSnapshot atA = MakeHardConeSnapshot(fixture);
			RenderSnapshot atB = atA;
			atB.Camera.View = glm::rotate(glm::mat4(1.0f), glm::radians(5.0f), glm::vec3(0.0f, 1.0f, 0.0f)) * atA.Camera.View;
			// The summed absolute difference of `actual` from `expected` over columns [first, last] (`part` the part's name) within
			// 5 % of `expected`'s sum.
			const auto compare = [](std::string_view part, const std::vector<double>& actual, const std::vector<double>& expected, uint32_t first, uint32_t last)
			{
				INFO("the part: " << part);
				double difference = 0.0;
				double total = 0.0;
				for (uint32_t y = 0; y < Columns; ++y)
				{
					for (uint32_t x = first; x <= last; ++x)
					{
						const size_t index = static_cast<size_t>(y) * Columns + x;
						difference += std::abs(actual[index] - expected[index]);
						total += expected[index];
					}
				}
				INFO("difference " << difference << " of " << total);
				REQUIRE(total > 1.0);
				CHECK(difference < 0.05 * total);
			};
			RenderWarmup(fixture, history, atA, frame);
			RenderThrough(fixture, history, atB, 0.0f, frame);
			CHECK(fixture.Renderer().GetRenderStats().HistoryFrames == CaptureWarmupFrames);
			const std::vector<double> turned = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			history.Reset();
			RenderThrough(fixture, history, atB, 0.0f, frame);
			const std::vector<double> reset = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			RenderWarmup(fixture, history, atB, frame);
			const std::vector<double> fresh = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			// The view turned toward +X (right): the columns at its right edge show what A did not; compare the others.
			compare("turned", turned, fresh, 0, Columns - 5);
			double revealed = 0.0;
			for (uint32_t y = 0; y < Columns; ++y)
			{
				for (uint32_t x = Columns - 2; x < Columns; ++x)
				{
					CAPTURE(x);
					CAPTURE(y);
					const size_t index = static_cast<size_t>(y) * Columns + x;
					CHECK(turned[index] == reset[index]);
					revealed += reset[index];
				}
			}
			CHECK(revealed > 0.01);

			// A render refused after the history applied B: the next render at B reprojects through A.
			RenderWarmup(fixture, history, atA, frame);
			RenderSnapshot refused = atB;
			refused.Quality.MaxShadedLights = 3;
			history.Apply(refused, 0.0f);
			refused.FrameIndex = ++frame;
			const Status rendered = RenderVolumeStatus(gpu.GetDevice(), fixture, refused);
			REQUIRE_FALSE(rendered.has_value());
			CHECK(rendered.error().GetCode() == ErrorCode::InvalidArgument);
			RenderThrough(fixture, history, atB, 0.0f, frame);
			compare("refused", ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64), fresh, 0, Columns - 5);

			// The still camera's MaxDistance falls from 15 to 12 m.
			RenderSnapshot nearer = atA;
			nearer.VolumetricFog.MaxDistance = 12.0f;
			RenderWarmup(fixture, history, atA, frame);
			RenderThrough(fixture, history, nearer, 0.0f, frame);
			const std::vector<double> shortened = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			RenderWarmup(fixture, history, nearer, frame);
			compare("nearer", shortened, ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64), 0, Columns - 1);

			// An orthographic view (4 m square) panned 2.5 columns (0.3125 m) toward +X: its columns 0 to 28 show what A did.
			RenderSnapshot orthographicA = atA;
			orthographicA.Camera = fixture.Snapshot(RenderProjection::Orthographic).Camera;
			orthographicA.Camera.Entity = UUID(6603);
			RenderSnapshot orthographicB = orthographicA;
			orthographicB.Camera.Position = orthographicA.Camera.Position + glm::vec3(0.3125f, 0.0f, 0.0f);
			orthographicB.Camera.View = glm::translate(glm::mat4(1.0f), glm::vec3(-0.3125f, 0.0f, 0.0f)) * orthographicA.Camera.View;
			RenderWarmup(fixture, history, orthographicA, frame);
			RenderThrough(fixture, history, orthographicB, 0.0f, frame);
			const std::vector<double> panned = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			RenderWarmup(fixture, history, orthographicB, frame);
			compare("orthographic", panned, ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64), 0, 28);
		}

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3G): the still view's warm-up at origin 0, then the
		// same view of the same beam seen from an origin a grid step away (the camera and the lamp at render-space positions a
		// grid step apart, the same absolute ones): the volume's history is reprojected through T(Origin - its Origin), so one
		// render is a fresh warm-up's within the turned camera's tolerance (its keyed clamp fires once, the lights' render-space
		// positions having moved: decision 3G), never a restarted history's.
		TEST_CASE("VolumetricFog: an origin move reprojects the volume's history" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 32;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			uint64_t frame = 300;
			RenderViewHistory history;
			const RenderSnapshot home = MakeHardConeSnapshot(fixture);
			for (const glm::dvec3& origin : { glm::dvec3(RenderOriginGrid, 0.0, 0.0), glm::dvec3(-RenderOriginGrid, RenderOriginGrid, 2.0 * RenderOriginGrid) })
			{
				CAPTURE(origin.x);
				CAPTURE(origin.y);
				CAPTURE(origin.z);
				// The same absolute view from `origin`: its render-space camera and lamp moved by -origin, exactly.
				RenderSnapshot moved = home;
				const glm::vec3 shift(-origin);
				moved.Origin = origin;
				moved.Camera.Position += shift;
				moved.Camera.View = glm::mat4(glm::dmat4(home.Camera.View) * glm::translate(glm::dmat4(1.0), glm::dvec3(origin)));
				for (LightData& light : moved.Lights)
					light.Position += shift;
				moved.Fog.BaseHeight = static_cast<float>(static_cast<double>(home.Fog.BaseHeight) - origin.y);

				RenderWarmup(fixture, history, home, frame);
				RenderThrough(fixture, history, moved, 0.0f, frame);
				const std::vector<double> reprojected = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
				history.Reset();
				RenderThrough(fixture, history, moved, 0.0f, frame);
				const std::vector<double> restarted = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
				RenderWarmup(fixture, history, moved, frame);
				const std::vector<double> fresh = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
				double difference = 0.0;
				double restartedDifference = 0.0;
				double total = 0.0;
				for (size_t index = 0; index < fresh.size(); ++index)
				{
					difference += std::abs(reprojected[index] - fresh[index]);
					restartedDifference += std::abs(restarted[index] - fresh[index]);
					total += fresh[index];
				}
				INFO("difference " << difference << ", restarted " << restartedDifference << " of " << total);
				REQUIRE(fresh.size() == static_cast<size_t>(Columns) * Columns);
				REQUIRE(total > 1.0);
				CHECK(difference < 0.05 * total);
				CHECK(reprojected != restarted);
				CHECK(difference < restartedDifference);
			}
		}

		// M66 (decisions 3C step 4 and 4.5): a hard spot lights the view in live frames (a positive delta time) until its history
		// settles, then turns 40 degrees away; one live render later the froxels it left are dark: the history is clamped to the
		// render's 3 x 3 neighbourhood, so the turned beam leaves no trail (without the clamp they keep 7/8 of their light).
		TEST_CASE("VolumetricFog: a moving light leaves no trail" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 32;
			constexpr float Live = 1.0f / 60.0f;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			uint64_t frame = 300;
			RenderViewHistory history;
			RenderSnapshot lit = MakeHardConeSnapshot(fixture);
			for (uint32_t render = 0; render < 2 * CaptureWarmupFrames; ++render)
				RenderThrough(fixture, history, lit, Live, frame);
			const std::vector<double> settled = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			RenderSnapshot turned = lit;
			turned.Lights.front().Direction = glm::normalize(glm::vec3(1.0f, -0.9f, 0.0f));
			RenderThrough(fixture, history, turned, Live, frame);
			const std::vector<double> after = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			// The beam's columns before the turn that its new cone (and its new cone's neighbours) leaves dark: those lit before
			// whose value the turned beam's reset render puts below a hundredth of the brightest.
			RenderSnapshot reference = turned;
			reference.FrameIndex = ++frame;
			fixture.Submit(reference);
			const std::vector<double> alone = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			const double brightest = *std::max_element(settled.begin(), settled.end());
			size_t left = 0;
			for (uint32_t y = 1; y + 1 < Columns; ++y)
			{
				for (uint32_t x = 1; x + 1 < Columns; ++x)
				{
					const size_t index = static_cast<size_t>(y) * Columns + x;
					bool darkAround = true;
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
							darkAround = darkAround && alone[index + static_cast<size_t>(dy * static_cast<int>(Columns) + dx)] < 0.01 * brightest;
					if (settled[index] < 0.2 * brightest || !darkAround)
						continue;
					++left;
					CAPTURE(x);
					CAPTURE(y);
					CHECK(after[index] < 0.05 * settled[index]);
				}
			}
			INFO("brightest " << brightest);
			CHECK(left > 20);
		}

		// M66 (decision 4.8's keyed clamp; the W66.2 review's finding 4): a settled live hard cone whose VolumetricFog drops its
		// LightIntensity to 0 (a storm's beam fading by script): one live render later its lit froxels are dark, since a changed
		// VolumetricFog turns the clamp on (without that key the history keeps 7/8 of their light).
		TEST_CASE("VolumetricFog: a VolumetricFog changed in a live frame leaves no trail" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr float Live = 1.0f / 60.0f;
			Test::SceneRendererIntegrationFixture fixture(gpu, 256, 256);
			uint64_t frame = 350;
			RenderViewHistory history;
			const RenderSnapshot lit = MakeHardConeSnapshot(fixture);
			for (uint32_t render = 0; render < 2 * CaptureWarmupFrames; ++render)
				RenderThrough(fixture, history, lit, Live, frame);
			const std::vector<double> settled = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			RenderSnapshot dimmed = lit;
			dimmed.VolumetricFog.LightIntensity = 0.0f;
			RenderThrough(fixture, history, dimmed, Live, frame);
			const std::vector<double> after = ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64);
			const double brightest = *std::max_element(settled.begin(), settled.end());
			size_t litFroxels = 0;
			for (size_t index = 0; index < settled.size(); ++index)
			{
				if (settled[index] < 0.2 * brightest)
					continue;
				++litFroxels;
				CAPTURE(index);
				CHECK(after[index] < 0.05 * settled[index]);
			}
			INFO("brightest " << brightest);
			CHECK(litFroxels > 20);
		}

		// M66 (decision 4.8): a spot 0.7 degrees wide shining straight up 4 m below the view's middle row, 8 m deep, a third of a
		// column wide there, so most of the column's jittered rays miss it; the camera and the light stay still and every render
		// is live (a positive delta time). After its history settled (two warm-ups' worth), each render of the next eight keeps
		// the beam's columns within half of a capture's warm-up mean (the history's average of the eight samples), above and
		// below: it converges rather than flicker to dark in the renders whose rays miss it.
		TEST_CASE("VolumetricFog: a still live view of a still narrow beam converges in live frames" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 256;
			constexpr uint32_t Columns = 32;
			constexpr float Live = 1.0f / 60.0f;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			uint64_t frame = 400;
			RenderViewHistory history;
			RenderSnapshot beam = MakeVolumeSnapshot(fixture, RenderFog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.05f },
				RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f });
			// Column 16's left third at 8 m: x = 8 tan(30 deg) (16.33 / 16 - 1).
			const float x = 8.0f * std::tan(glm::radians(30.0f)) * (16.33f / 16.0f - 1.0f);
			beam.Lights.push_back(LightData{ .Type = RenderLightType::Spot,
				.Intensity = 400.0f,
				.Position = glm::vec3(x, -4.0f, -8.0f),
				.Direction = glm::vec3(0.0f, 1.0f, 0.0f),
				.Range = 20.0f,
				.InnerConeAngle = 0.7f,
				.OuterConeAngle = 0.7f });
			beam.Camera.Entity = UUID(6601);
			// The beam's columns, rows 0 to 15 above the view's middle (summed over columns 15 to 17).
			const auto beamLight = [](const std::vector<double>& far)
			{
				double sum = 0.0;
				for (uint32_t y = 0; y < 16; ++y)
					for (uint32_t column = 15; column <= 17; ++column)
						sum += far[static_cast<size_t>(y) * Columns + column];
				return sum;
			};
			RenderWarmup(fixture, history, beam, frame);
			const double mean = beamLight(ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64));
			REQUIRE(mean > 1e-2);
			history.Reset();
			for (uint32_t render = 0; render < 2 * CaptureWarmupFrames; ++render)
				RenderThrough(fixture, history, beam, Live, frame);
			for (uint32_t render = 0; render < CaptureWarmupFrames; ++render)
			{
				CAPTURE(render);
				RenderThrough(fixture, history, beam, Live, frame);
				const double live = beamLight(ReadFarInScatter(gpu.GetDevice(), fixture.Renderer(), 64));
				INFO("live " << live << ", the warm-up's mean " << mean);
				CHECK(live > 0.5 * mean);
				CHECK(live < 1.5 * mean);
			}
		}

		// M66 (decision 3D): after a warm-up, each of these makes the next render that continues its snapshot's history a reset
		// render (the same bytes as a render without a history): a cut (another camera), a new grid (another quality, then back),
		// the state a device loss's release makes (the renderer's ReleaseGpuObjects and RecreateGpuObjects) and a render without
		// the volume (its VolumetricFog off, a debug view). Without them the same continuing render reads the history and differs.
		TEST_CASE("VolumetricFog: a cut, a new grid, a lost device and a render without the volume start the history afresh" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Size = 128;
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			uint64_t frame = 500;
			RenderViewHistory history;
			const RenderSnapshot cone = MakeHardConeSnapshot(fixture);
			// The reset render: the snapshot without a history.
			RenderSnapshot reset = cone;
			reset.FrameIndex = ++frame;
			fixture.Submit(reset);
			const std::vector<glm::dvec4> resetFar = ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			const auto continuingFar = [&fixture, &history, &cone, &frame, &gpu]()
			{
				RenderThrough(fixture, history, cone, 0.0f, frame);
				return ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63);
			};
			// Without an event, the continuing render reads the warm-up's history.
			RenderWarmup(fixture, history, cone, frame);
			CHECK(continuingFar() != resetFar);

			// A cut: another camera entity.
			RenderWarmup(fixture, history, cone, frame);
			RenderSnapshot other = cone;
			other.Camera.Entity = UUID(6602);
			RenderThrough(fixture, history, other, 0.0f, frame);
			CHECK(ReadVolumeSlice(gpu.GetDevice(), fixture.Renderer(), 63) == resetFar);

			// A new grid: Low's, then Medium's again, each continuing the snapshot's history.
			RenderWarmup(fixture, history, cone, frame);
			RenderSnapshot low = cone;
			low.VolumetricFog.Quality = RenderVolumetricFogQuality::Low;
			RenderThrough(fixture, history, low, 0.0f, frame);
			CHECK(fixture.Renderer().GetRenderStats().HistoryFrames == CaptureWarmupFrames);
			CHECK(continuingFar() == resetFar);

			// The state a device loss's release makes.
			RenderWarmup(fixture, history, cone, frame);
			gpu.GetDevice().WaitForIdle();
			fixture.Renderer().ReleaseGpuObjects();
			const Status recreated = fixture.Renderer().RecreateGpuObjects();
			REQUIRE_MESSAGE(recreated.has_value(), recreated.error().ToString());
			CHECK(continuingFar() == resetFar);

			// A render without the volume: its VolumetricFog off, and a debug view.
			for (const bool debugView : { false, true })
			{
				CAPTURE(debugView);
				RenderWarmup(fixture, history, cone, frame);
				RenderSnapshot without = cone;
				if (debugView)
					without.DebugView = RenderDebugView::Albedo;
				else
					without.VolumetricFog.Enabled = false;
				RenderThrough(fixture, history, without, 0.0f, frame);
				CHECK(continuingFar() == resetFar);
			}
		}

		// Decision 3D: a view without a volume binds the neutral one and its FogConstants' VolumeSlices is 0, so every fogged pass
		// runs M32's arithmetic. A fogged scene (an opaque quad, a transparent pane, particles and the clear sky fogged with
		// FogSkybox, a point lamp among them) draws the same bytes before and after a render that drew its volume (which changed
		// the image), with no volume recorded and no VolumetricFog row; with its Fog off, a VolumetricFog changes no byte and
		// records nothing. Every existing golden against the base tree is the run's other half (the W64.3 record).
		TEST_CASE("VolumetricFog: without a VolumetricFog, or with its view's Fog off, a view draws the same bytes as before" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, ImageSize, ImageSize);
			PublishImageAssets(fixture);
			RenderSnapshot analytic = MakeImageView(fixture, RenderFog{ .Enabled = true, .Color = glm::vec3(0.3f, 0.35f, 0.4f), .Density = 0.08f });
			analytic.Meshes = { fixture.Snapshot().Meshes.front(), MakeQuad(glm::vec3(0.6f, 0.0f, -2.0f), 0.5f, PaneMaterialHandle, 6413) };
			AddParticles(analytic, false);
			analytic.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 30.0f, .Position = glm::vec3(-0.5f, 0.3f, -4.5f), .Range = 10.0f });
			const auto checkNoVolume = [&fixture]()
			{
				CHECK(fixture.Renderer().GetVolumetricFogTexture() == nullptr);
				CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 0);
				CHECK(Test::SceneRendererIntegrationFixture::FindPass(fixture.Renderer().GetRenderStats(), "VolumetricFog") == nullptr);
			};
			const Image before = fixture.Render(analytic);
			checkNoVolume();

			RenderSnapshot volumetric = analytic;
			volumetric.VolumetricFog = RenderVolumetricFog{ .Enabled = true, .MaxDistance = 15.0f };
			volumetric.FrameIndex += 1;
			const Image lit = fixture.Render(volumetric);
			REQUIRE(fixture.Renderer().GetVolumetricFogTexture() != nullptr);
			CHECK(lit.Pixels != before.Pixels);
			analytic.FrameIndex += 2;
			CHECK(fixture.Render(analytic).Pixels == before.Pixels);
			checkNoVolume();

			// The Fog off: the VolumetricFog lights nothing, and the image is the unfogged scene's.
			RenderSnapshot clear = analytic;
			clear.Fog.Enabled = false;
			clear.FrameIndex += 1;
			const Image plain = fixture.Render(clear);
			CHECK(plain.Pixels != before.Pixels);
			RenderSnapshot clearVolumetric = volumetric;
			clearVolumetric.Fog.Enabled = false;
			clearVolumetric.FrameIndex = clear.FrameIndex + 1;
			CHECK(fixture.Render(clearVolumetric).Pixels == plain.Pixels);
			checkNoVolume();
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

		// Decision 3E: in a black fog (no colour of its own) lit by a sun straight down, the empty view (its grey sky not fogged:
		// FogSkybox off) is the same bytes with and without the volume, and each fogged element alone in it gains the volume's
		// light in front of it, its image brighter: a transparent pane, unlit and lit particles, the rain, a calm water and,
		// with FogSkybox, the sky itself. A world sprite (the QuadBatcher's) keeps M32's fog: the same bytes with and without
		// the volume, and fogged (unlike its unfogged image).
		TEST_CASE("VolumetricFog: transparent surfaces, particles, precipitation, the water and a fogged sky take the volume's light in front of them, and a "
				  "world sprite keeps M32's fog"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, ImageSize, ImageSize);
			PublishImageAssets(fixture);
			RenderSnapshot empty = MakeImageView(fixture, RenderFog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.1f, .FogSkybox = false });
			empty.Lights = { LightData{ .Type = RenderLightType::Directional, .Intensity = 6.0f, .Direction = glm::vec3(0.0f, -1.0f, 0.0f) } };
			const RenderVolumetricFog volume{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f };
			uint64_t frame = empty.FrameIndex;
			const auto render = [&fixture, &frame](RenderSnapshot snapshot)
			{
				snapshot.FrameIndex = ++frame;
				return fixture.Render(snapshot);
			};
			const Image nothing = render(empty);
			RenderSnapshot volumetricEmpty = empty;
			volumetricEmpty.VolumetricFog = volume;
			CHECK(render(volumetricEmpty).Pixels == nothing.Pixels);
			CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels > 0);

			RenderSnapshot pane = empty;
			pane.Meshes = { MakeQuad(glm::vec3(0.0f, 0.0f, -6.0f), 1.5f, PaneMaterialHandle, 6413) };
			RenderSnapshot unlitParticles = empty;
			AddParticles(unlitParticles, false);
			RenderSnapshot litParticles = empty;
			AddParticles(litParticles, true);
			RenderSnapshot rain = empty;
			rain.Weather = MakeRain();
			RenderSnapshot water = empty;
			water.Waters = { MakeCalmWater() };
			RenderSnapshot sky = empty;
			sky.Fog.FogSkybox = true;
			const std::array<std::pair<std::string, const RenderSnapshot*>, 6> elements = { std::pair{ std::string("pane"), &pane },
				std::pair{ std::string("unlit particles"), &unlitParticles }, std::pair{ std::string("lit particles"), &litParticles },
				std::pair{ std::string("rain"), &rain }, std::pair{ std::string("water"), &water }, std::pair{ std::string("sky"), &sky } };
			for (const auto& [name, snapshot] : elements)
			{
				CAPTURE(name);
				const Image without = render(*snapshot);
				RenderSnapshot volumetric = *snapshot;
				volumetric.VolumetricFog = volume;
				const Image with = render(volumetric);
				CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels > 0);
				const size_t drawn = DifferingPixels(nothing, without).size();
				const size_t changed = DifferingPixels(without, with).size();
				INFO("drawn " << drawn << ", changed " << changed << ", sums " << SumRgb(without) << " to " << SumRgb(with));
				CHECK(drawn > 0);
				CHECK(changed > 0);
				CHECK(SumRgb(with) > SumRgb(without) + 3 * 255);
			}

			// The world sprite: a white square 2 m wide at 6 m.
			RenderSnapshot sprite = empty;
			sprite.Sprites = { SpriteItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -6.0f)),
				.Texture = WhiteTextureHandle,
				.PixelsPerUnit = 4.0f,
				.Entity = UUID(6414) } };
			const Image foggedSprite = render(sprite);
			CHECK_FALSE(DifferingPixels(nothing, foggedSprite).empty());
			RenderSnapshot volumetricSprite = sprite;
			volumetricSprite.VolumetricFog = volume;
			CHECK(render(volumetricSprite).Pixels == foggedSprite.Pixels);
			CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels > 0);
			RenderSnapshot clearSprite = sprite;
			clearSprite.Fog.Enabled = false;
			CHECK(render(clearSprite).Pixels != foggedSprite.Pixels);
		}

		// Decision 3E: the views without a volume keep M32's fog.
		//   - A mirror: a glass 2 m in front of the camera, with the fog from 4 m on (so nothing fogs the glass in the main view),
		//     reflects a glowing wall behind the camera through a point lamp's black fog: the glass shows the same bytes with and
		//     without the VolumetricFog, while the same reflected scene seen directly (the wall and the lamp mirrored in the
		//     glass's plane) takes the lamp's halo there.
		//   - A texture view of the lamp's halo, shown over the whole view by a raw image (a photo's capture): the same bytes with
		//     and without the VolumetricFog, while the view itself changes.
		//   - A probe capture: the same cube with and without it (a capture clears the fog).
		TEST_CASE("VolumetricFog: mirror views, texture views and probe captures draw M32's fog only" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, ImageSize, ImageSize);
				PublishImageAssets(fixture);
				const RenderVolumetricFog volume{ .Enabled = true, .MaxDistance = 15.0f, .Anisotropy = 0.0f, .LightIntensity = 4.0f };
				const RenderFog fog{ .Enabled = true, .Color = glm::vec3(0.0f), .Density = 0.1f, .StartDistance = 4.0f, .FogSkybox = false };
				uint64_t frame = 100;
				const auto render = [&fixture, &frame](RenderSnapshot snapshot)
				{
					snapshot.FrameIndex = ++frame;
					return fixture.Render(snapshot);
				};
				const auto withVolume = [&volume](RenderSnapshot snapshot)
				{
					snapshot.VolumetricFog = volume;
					return snapshot;
				};

				// The mirror at z = -2, its glass over pixels 9 to 119; the wall at z = 4 and the lamp at z = 1.5 behind the camera.
				RenderSnapshot mirrored = MakeImageView(fixture, fog);
				const MeshDrawItem glass = MakeQuad(glm::vec3(0.0f, 0.0f, -2.0f), 1.0f, MirrorMaterialHandle, 6415);
				mirrored.Meshes = { glass, MakeQuad(glm::vec3(0.0f, 0.0f, 4.0f), 6.0f, WallMaterialHandle, 6416) };
				mirrored.PlanarReflections = { PlanarReflectionItem{ .World = glass.World, .Normal = glm::vec3(0.0f, 0.0f, 1.0f), .Entity = glass.Entity } };
				const LightData lamp{ .Type = RenderLightType::Point, .Intensity = 40.0f, .Position = glm::vec3(0.0f, 0.2f, 1.5f), .Range = 12.0f };
				mirrored.Lights = { lamp };
				const Image glassWithout = render(mirrored);
				REQUIRE(fixture.Renderer().GetRenderStats().PlanarReflections == 1);
				const Image glassWith = render(withVolume(mirrored));
				CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels > 0);
				CHECK(RegionsEqual(glassWithout, glassWith, 16, 112, 16, 112));
				// The reflected scene seen directly: the wall and the lamp mirrored in the plane z = -2.
				RenderSnapshot direct = MakeImageView(fixture, fog);
				direct.Meshes = { MakeQuad(glm::vec3(0.0f, 0.0f, -8.0f), 6.0f, WallMaterialHandle, 6416) };
				LightData mirroredLamp = lamp;
				mirroredLamp.Position.z = -4.0f - lamp.Position.z;
				direct.Lights = { mirroredLamp };
				const Image directWithout = render(direct);
				const Image directWith = render(withVolume(direct));
				INFO("direct " << SumRgb(directWithout, 16, 112, 16, 112) << " to " << SumRgb(directWith, 16, 112, 16, 112));
				CHECK(SumRgb(directWith, 16, 112, 16, 112) > SumRgb(directWithout, 16, 112, 16, 112) + 3 * 255);

				// The texture view: the view of the lamp's halo (the lamp 6 m ahead, the wall at 10 m), shown whole by a raw image.
				Result<Scope<ViewportCapture>> capture = ViewportCapture::CreateForScenes(device, fixture.Pipelines(), fixture.Cache(), fixture.Assets());
				REQUIRE_MESSAGE(capture.has_value(), capture.error().ToString());
				const auto shoot = [&capture](const RenderSnapshot& snapshot)
				{
					const Result<Image> image = (*capture)->Capture({ .Width = ImageSize, .Height = ImageSize }, snapshot);
					REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
					return *image;
				};
				RenderSnapshot halo = MakeImageView(fixture, fog);
				halo.Meshes = { MakeQuad(glm::vec3(0.0f, 0.0f, -10.0f), 6.0f, WallMaterialHandle, 6416) };
				halo.Lights = { LightData{ .Type = RenderLightType::Point, .Intensity = 40.0f, .Position = glm::vec3(0.0f, 0.0f, -6.0f), .Range = 12.0f } };
				CHECK(shoot(withVolume(halo)).Pixels != shoot(halo).Pixels);
				CameraData child = halo.Camera;
				child.Entity = UUID(6417);
				RenderSnapshot shown = halo;
				shown.TextureViews = { TextureViewItem{ .Camera = child, .Width = ImageSize, .Height = ImageSize, .UpdateInterval = 1, .Path = RenderTextureViewPath::Full } };
				shown.Ui.Items = { UiDrawItem{ .Kind = UiDrawKind::RawImage,
					.Entity = UUID(6418),
					.Min = glm::vec2(0.0f),
					.Max = glm::vec2(static_cast<float>(ImageSize)),
					.Color = glm::vec4(1.0f),
					.Filter = UiDrawFilter::Point,
					.TextureView = 0 } };
				CHECK(shoot(withVolume(shown)).Pixels == shoot(shown).Pixels);

				// The probe capture.
				Result<Scope<ProbeCapture>> probes = ProbeCapture::Create(device, fixture.Pipelines(), fixture.Cache(), fixture.Assets());
				REQUIRE_MESSAGE(probes.has_value(), probes.error().ToString());
				const Result<ProbeCubeCapture> plainCube = (*probes)->Capture(halo, glm::vec3(0.0f, 0.0f, -3.0f), 16);
				REQUIRE_MESSAGE(plainCube.has_value(), plainCube.error().ToString());
				const Result<ProbeCubeCapture> volumeCube = (*probes)->Capture(withVolume(halo), glm::vec3(0.0f, 0.0f, -3.0f), 16);
				REQUIRE_MESSAGE(volumeCube.has_value(), volumeCube.error().ToString());
				for (size_t face = 0; face < 6; ++face)
					CHECK(volumeCube->Faces[face] == plainCube->Faces[face]);
			}
			device.RunGarbageCollection();
		}

		// Out of memory (Architecture §8.14 item 7): while the view's volume cannot be created, a render with a VolumetricFog
		// returns the error and draws the analytic fog's image (no volume recorded, no froxel counted, no VolumetricFog row); the
		// next render creates the volume and draws it. M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3D): the
		// volume and its two histories are three creations of one attempt, committed together: while a history cannot be
		// created, the volume created before it in the attempt is dropped and the view fogs analytically.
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
				const auto checkAnalytic = [&fixture, &without]()
				{
					CHECK(fixture.Renderer().GetVolumetricFogTexture() == nullptr);
					CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 0);
					CHECK(Test::SceneRendererIntegrationFixture::FindPass(fixture.Renderer().GetRenderStats(), "VolumetricFog") == nullptr);
					CHECK(fixture.Read().Pixels == without.Pixels);
				};
				Status failed;
				{
					// The creation fails, is retried once after a trim (RetryAfterTrim's warning), and fails again.
					const Test::TextureCreationFails fails(device, [](const nvrhi::TextureDesc& desc)
					{
						return desc.dimension == nvrhi::TextureDimension::Texture3D && desc.width == 8;
					});
					const Test::ExpectLog retried(LogLevel::Warn, "a view's volumetric fog");
					failed = RenderVolumeStatus(device, fixture, volumetric);
					CHECK(fails.GetFailedCount() == 2);
				}
				REQUIRE_FALSE(failed.has_value());
				CHECK(failed.error().GetCode() == ErrorCode::OutOfMemory);
				CHECK_FALSE(device.IsLost());
				checkAnalytic();
				// M66: the volume creates, its first history does not, in each of the two attempts; nothing is kept.
				{
					uint32_t volumes = 0;
					const Test::TextureCreationFails fails(device, [&volumes](const nvrhi::TextureDesc& desc)
					{
						if (desc.dimension != nvrhi::TextureDimension::Texture3D || desc.width != 8)
							return false;
						volumes += desc.format == VolumetricFogPass::VolumeFormat ? 1U : 0U;
						return desc.format == VolumetricFogPass::HistoryFormat;
					});
					const Test::ExpectLog retried(LogLevel::Warn, "a view's volumetric fog");
					volumetric.FrameIndex += 1;
					const Status unhistoried = RenderVolumeStatus(device, fixture, volumetric);
					REQUIRE_FALSE(unhistoried.has_value());
					CHECK(unhistoried.error().GetCode() == ErrorCode::OutOfMemory);
					CHECK(fails.GetFailedCount() == 2);
					CHECK(volumes == 2);
				}
				CHECK_FALSE(device.IsLost());
				checkAnalytic();
				// The volume exists, but the pass's binding set (the only one holding b11) cannot be created: the row fails, and the
				// view's FogConstants have their two words cleared, so every pass fogs analytically.
				{
					const Test::BindingSetCreationFails failing(device, [](const nvrhi::BindingSetDesc& desc, const nvrhi::IBindingLayout& /*layout*/)
					{
						return std::ranges::any_of(desc.bindings, [](const nvrhi::BindingSetItem& item)
						{
							return item.type == nvrhi::ResourceType::ConstantBuffer && item.slot == 11;
						});
					});
					volumetric.FrameIndex += 1;
					const Status unbound = RenderVolumeStatus(device, fixture, volumetric);
					REQUIRE_FALSE(unbound.has_value());
					CHECK(unbound.error().GetCode() == ErrorCode::Gpu);
					CHECK(failing.GetFailedCount() > 0);
				}
				CHECK_FALSE(device.IsLost());
				checkAnalytic();
				volumetric.FrameIndex += 1;
				const Status recovered = RenderVolumeStatus(device, fixture, volumetric);
				REQUIRE_MESSAGE(recovered.has_value(), recovered.error().ToString());
				CHECK(fixture.Renderer().GetVolumetricFogTexture() != nullptr);
				CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 8 * 8 * 64);
				// A resize that cannot be created (High's 128 slices) leaves the view's volume as it was (the attempt creates aside,
				// Graphics/GpuOutOfMemory.h): back at Medium the view draws it again with no creation.
				{
					const Test::TextureCreationFails fails(device, [](const nvrhi::TextureDesc& desc)
					{
						return desc.dimension == nvrhi::TextureDimension::Texture3D;
					});
					const Test::ExpectLog retried(LogLevel::Warn, "a view's volumetric fog");
					RenderSnapshot high = volumetric;
					high.VolumetricFog.Quality = RenderVolumetricFogQuality::High;
					high.FrameIndex += 1;
					const Status resized = RenderVolumeStatus(device, fixture, high);
					REQUIRE_FALSE(resized.has_value());
					CHECK(resized.error().GetCode() == ErrorCode::OutOfMemory);
					CHECK(fails.GetFailedCount() == 2);
					volumetric.FrameIndex = high.FrameIndex + 1;
					const Status kept = RenderVolumeStatus(device, fixture, volumetric);
					REQUIRE_MESSAGE(kept.has_value(), kept.error().ToString());
					CHECK(fails.GetFailedCount() == 2);
					CHECK(fixture.Renderer().GetRenderStats().VolumetricFroxels == 8 * 8 * 64);
				}
			}
			device.RunGarbageCollection();
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3F; the lead's answer to the W66.2 report): the pass's
		// Record refuses a missing history, one smaller than the grid and the same history in and out (InvalidArgument) before it
		// writes or binds anything: no row, no binding set. The renderer never reaches these (PrepareVolumetricFog creates both
		// histories with the volume); a direct call does.
		TEST_CASE("VolumetricFog: the pass refuses a missing history, one smaller than its grid and the same history in and out" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Result<Scope<VolumetricFogPass>> pass = VolumetricFogPass::Create(device, gpu.GetPipelines());
				REQUIRE_MESSAGE(pass.has_value(), pass.error().ToString());
				const VolumetricFogGrid grid{ .Columns = 4, .Rows = 4, .Slices = 8, .TilePixels = 8, .FarDepth = 15.0f };
				const VolumetricFogGrid small{ .Columns = 2, .Rows = 4, .Slices = 8, .TilePixels = 8, .FarDepth = 15.0f };
				nvrhi::BufferDesc bufferDesc;
				bufferDesc.byteSize = 256;
				bufferDesc.isConstantBuffer = true;
				bufferDesc.initialState = nvrhi::ResourceStates::ConstantBuffer;
				bufferDesc.keepInitialState = true;
				bufferDesc.debugName = "VolumetricFogTests.Buffer";
				Result<nvrhi::BufferHandle> buffer = device.CreateBuffer(bufferDesc);
				REQUIRE(buffer.has_value());
				Result<nvrhi::TextureHandle> volume = device.CreateTexture(VolumetricFogPass::GetVolumeDesc(grid));
				REQUIRE(volume.has_value());
				Result<nvrhi::TextureHandle> historyA = device.CreateTexture(VolumetricFogPass::GetHistoryDesc(grid));
				REQUIRE(historyA.has_value());
				Result<nvrhi::TextureHandle> historyB = device.CreateTexture(VolumetricFogPass::GetHistoryDesc(grid));
				REQUIRE(historyB.has_value());
				Result<nvrhi::TextureHandle> smallHistory = device.CreateTexture(VolumetricFogPass::GetHistoryDesc(small));
				REQUIRE(smallHistory.has_value());
				CHECK((*historyA)->getDesc().format == nvrhi::Format::R32_UINT);
				Result<nvrhi::SamplerHandle> sampler = device.CreateSampler(nvrhi::SamplerDesc());
				REQUIRE(sampler.has_value());
				// Every other input present (Record checks them before it binds or writes anything).
				const VolumetricFogPassInputs valid{ .Grid = grid,
					.ViewConstants = *buffer,
					.ShadowConstants = *buffer,
					.ClusterConstants = *buffer,
					.FogConstants = *buffer,
					.VolumeConstants = *buffer,
					.Lights = *buffer,
					.ShadowCascades = *volume,
					.ShadowAtlas = *volume,
					.ClusterMasks = *buffer,
					.PointShadows = *volume,
					.PointShadowsHalf = *volume,
					.ShadowCompare = *sampler,
					.Volume = *volume,
					.HistoryIn = *historyA,
					.HistoryOut = *historyB };
				std::vector<VolumetricFogPassInputs> refused(5, valid);
				refused[0].HistoryIn = nullptr;
				refused[1].HistoryOut = nullptr;
				refused[2].HistoryIn = *smallHistory;
				refused[3].HistoryOut = *smallHistory;
				refused[4].HistoryOut = *historyA;
				Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
				REQUIRE(list.has_value());
				PassBindingCache bindings;
				RenderStats stats;
				RenderRecordingContext recording(stats, []()
				{
					return 0.0;
				});
				(*list)->open();
				for (size_t index = 0; index < refused.size(); ++index)
				{
					CAPTURE(index);
					const Status recorded = (*pass)->Record(**list, recording, bindings, refused[index]);
					REQUIRE_FALSE(recorded.has_value());
					CHECK(recorded.error().GetCode() == ErrorCode::InvalidArgument);
				}
				(*list)->close();
				device.ExecuteCommandList(**list);
				device.WaitForIdle();
				CHECK(stats.Passes.empty());
				CHECK(bindings.GetSize() == 0);
			}
			device.RunGarbageCollection();
		}

		// Decision 3C (§8.14): the view's volume and its constants are per-view objects (place 2), released with the view's state
		// by a loss and created again by the next render; the pass's pipeline and the neutral volume are the pipeline set's
		// (place 1). A renderer drawing the volume reads back the same volume after the recovery. M66
		// (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3D): its two histories go with the state, so the first
		// render after the recovery that continues its snapshot's history (no host resets a view's history on a loss) draws a
		// reset render's volume, where before the loss the same continuing render read the history the previous use left and
		// drew another.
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
			// M66: the uses so far, the recoveries seen, and the continuing renders compared after a recovery and before the loss.
			uint32_t uses = 0;
			uint32_t recoveries = device.GetRecoveryCount();
			uint32_t afterRecovery = 0;
			uint32_t beforeLoss = 0;
			Test::DeviceLossTest test;
			test.Owners = { "GpuResourceCache", "SceneRendererPipelines", "SceneRenderer" };
			test.Use = [&device, &fixture, &snapshot, &frame, &uses, &recoveries, &afterRecovery, &beforeLoss]() -> Result<std::vector<std::byte>>
			{
				const auto render = [&device, &fixture, &frame](RenderSnapshot view) -> Status
				{
					view.FrameIndex = ++frame;
					ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle list, device.CreateCommandList());
					list->open();
					const Status rendered = fixture.Renderer().Render(*list, view);
					list->close();
					fixture.Renderer().OnSubmitted(view.FrameIndex, device.ExecuteCommandList(*list));
					return rendered;
				};
				// M66: first a render that continues the snapshot's history (a still camera's previous view).
				std::vector<std::byte> continued;
				if (!device.IsLost())
				{
					RenderSnapshot continuing = snapshot;
					continuing.Camera.PreviousViewProjection = snapshot.Camera.Projection * snapshot.Camera.View;
					ENGINE_TRY(render(continuing));
					nvrhi::ITexture* volume = fixture.Renderer().GetVolumetricFogTexture();
					if (volume == nullptr)
						return MakeError(ErrorCode::InvalidState, "the renderer has no volume");
					Readback readback(device);
					ENGINE_TRY_ASSIGN(Image far, readback.ReadVolumeSlice(*volume, 63));
					continued = std::move(far.Pixels);
				}
				std::vector<std::byte> bytes;
				std::vector<std::byte> resetFar;
				for (uint32_t slot = 0; slot < device.GetFramesInFlight(); ++slot)
				{
					ENGINE_TRY(render(snapshot));
					nvrhi::ITexture* image = fixture.Renderer().GetFinalTexture();
					nvrhi::ITexture* volume = fixture.Renderer().GetVolumetricFogTexture();
					if (image == nullptr || volume == nullptr)
						return MakeError(ErrorCode::InvalidState, "the renderer has no final texture or no volume");
					Readback readback(device);
					ENGINE_TRY_ASSIGN(Image read, readback.ReadTexture(*image));
					ENGINE_TRY_ASSIGN(Image far, readback.ReadVolumeSlice(*volume, 63));
					bytes = std::move(read.Pixels);
					bytes.insert(bytes.end(), far.Pixels.begin(), far.Pixels.end());
					resetFar = std::move(far.Pixels);
				}
				// M66: after a recovery the continuing render was a reset render; before the loss it read the history the previous
				// use's reset renders left.
				if (uses++ > 0)
				{
					if (device.GetRecoveryCount() != recoveries)
					{
						recoveries = device.GetRecoveryCount();
						++afterRecovery;
						CHECK(continued == resetFar);
					}
					else
					{
						++beforeLoss;
						CHECK(continued != resetFar);
					}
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
			CHECK(afterRecovery == 1);
			CHECK(beforeLoss > 0);
		}
	}

}
