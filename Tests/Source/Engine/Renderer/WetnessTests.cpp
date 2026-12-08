#include "TestsPCH.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Support/DeviceLossTest.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Wetness (M61, Docs/Decisions/0082-m61-weather.md decision 3E; Common/Wetness.slang): a view's Weather wets its Opaque and
// Mask surfaces by their facing and the precipitation occlusion map's exposure, in the surface functions the prepass, the
// forward pass and picking share, so SceneRoughness carries the wet roughness; and a renderer drawing rain, wet surfaces and
// lit particles recovers from a device loss.

namespace Engine {

	namespace {

		constexpr uint32_t Size = 96;
		constexpr AssetHandle QuadMeshHandle{ 8910 };
		constexpr AssetHandle RoughMaterialHandle{ 0x6111 };
		constexpr AssetHandle HeightfieldHandle{ 0x6112 };
		constexpr AssetHandle ParticleTextureHandle{ 0x6113 };

		// A rough grey dielectric, double-sided, and a flat heightfield.
		void PublishAssets(Test::SceneRendererIntegrationFixture& fixture)
		{
			MaterialData rough;
			rough.BaseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f);
			rough.Roughness = 0.8f;
			rough.Metallic = 0.0f;
			rough.DoubleSided = true;
			fixture.Assets().Publish(RoughMaterialHandle, CreateRef<MaterialData>(rough));
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
			Ref<TextureData> white = CreateRef<TextureData>();
			white->Format = TextureFormat::RGBA8Srgb;
			white->Width = 2;
			white->Height = 2;
			white->Mips = { TextureMip{ .Width = 2, .Height = 2, .Offset = 0, .Size = 16 } };
			white->Pixels.assign(16, std::byte{ 255 });
			fixture.Assets().Publish(ParticleTextureHandle, white);
		}

		// A view from `eye` toward `target`, lit from straight above and by a grey ambient.
		RenderSnapshot MakeView(Test::SceneRendererIntegrationFixture& fixture, const glm::vec3& eye, const glm::vec3& target)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Meshes.clear();
			snapshot.PickTable.clear();
			snapshot.Camera.Position = eye;
			snapshot.Camera.View = glm::lookAt(eye, target, glm::vec3(0.0f, 1.0f, 0.0f));
			snapshot.Camera.FarClip = 100.0f;
			snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 2.0f, 0.1f, 100.0f, Size, Size);
			snapshot.Environment = RenderEnvironment{ .ShowSkybox = false, .FallbackColor = glm::vec3(0.3f) };
			snapshot.Lights = { LightData{ .Type = RenderLightType::Directional, .Intensity = 2.0f, .Direction = glm::normalize(glm::vec3(0.2f, -1.0f, -0.3f)) } };
			return snapshot;
		}

		// A quad of half side `halfSize` at `centre` facing +Y (or -Y with `down`), of the rough material.
		MeshDrawItem MakeQuad(const glm::vec3& centre, float halfSize, bool down = false, UUID entity = UUID(70))
		{
			const glm::mat4 world = glm::translate(glm::mat4(1.0f), centre)
				* glm::rotate(glm::mat4(1.0f), glm::radians(down ? 90.0f : -90.0f), glm::vec3(1.0f, 0.0f, 0.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(halfSize, halfSize, 1.0f));
			return MeshDrawItem{ .World = world, .Mesh = QuadMeshHandle, .Materials = { RoughMaterialHandle }, .CastShadows = true, .Entity = entity };
		}

		// A wet weather without drops: every surface under the open sky fully wet.
		RenderWeather MakeWet(float wetness = 1.0f)
		{
			return RenderWeather{ .Enabled = true, .Precipitation = RenderPrecipitation::Rain, .Rate = 0.0f, .Area = 10.0f, .Wetness = wetness, .Time = 1.0 };
		}

		// The pixel of world point `point` in `snapshot`'s view.
		glm::uvec2 Project(const RenderSnapshot& snapshot, const glm::vec3& point)
		{
			const glm::vec4 clip = snapshot.Camera.Projection * snapshot.Camera.View * glm::vec4(point, 1.0f);
			return glm::uvec2((clip.x / clip.w * 0.5f + 0.5f) * Size, (0.5f - clip.y / clip.w * 0.5f) * Size);
		}

		int SumRgb(const Image& image, const glm::uvec2& pixel)
		{
			return Test::SceneRendererIntegrationFixture::Channel(image, pixel.x, pixel.y, 0) + Test::SceneRendererIntegrationFixture::Channel(image, pixel.x, pixel.y, 1)
				+ Test::SceneRendererIntegrationFixture::Channel(image, pixel.x, pixel.y, 2);
		}

		bool SamePixel(const Image& a, const Image& b, const glm::uvec2& pixel)
		{
			for (size_t channel = 0; channel < 4; ++channel)
			{
				if (Test::SceneRendererIntegrationFixture::Channel(a, pixel.x, pixel.y, channel)
					!= Test::SceneRendererIntegrationFixture::Channel(b, pixel.x, pixel.y, channel))
					return false;
			}
			return true;
		}

		// SceneRoughness's sampled roughness (word 0's a) at `pixel` of the renderer's last render.
		uint32_t ReadRoughness(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture, const glm::uvec2& pixel)
		{
			Readback readback(device);
			const Result<Image> roughness = readback.ReadTexture(*fixture.Renderer().GetSceneRoughnessTexture());
			REQUIRE_MESSAGE(roughness.has_value(), roughness.error().ToString());
			std::array<uint32_t, 2> words{};
			std::memcpy(words.data(), roughness->GetRow(pixel.y).data() + pixel.x * sizeof(words), sizeof(words));
			return words[0] >> 24;
		}

	}

	TEST_SUITE(Test::GpuSuite)
	{
		// A floor under the open sky, a roof over part of it and a quad facing down: wet, the open floor is darker and its
		// SceneRoughness lower than dry; the floor under the roof and the face turned down draw the dry bytes.
		TEST_CASE("Wetness: a wet surface under the open sky darkens and glosses, and one under a roof or facing down stays dry")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot dry = MakeView(fixture, glm::vec3(0.0f, 1.2f, 4.0f), glm::vec3(0.0f, 0.0f, 0.0f));
				dry.Meshes = { MakeQuad(glm::vec3(0.0f), 4.0f, false, UUID(70)), MakeQuad(glm::vec3(-1.5f, 0.9f, 0.0f), 1.0f, false, UUID(71)),
					MakeQuad(glm::vec3(1.5f, 0.8f, -1.0f), 0.4f, true, UUID(72)) };
				const glm::uvec2 open = Project(dry, glm::vec3(1.5f, 0.0f, 1.5f));
				const glm::uvec2 sheltered = Project(dry, glm::vec3(-1.5f, 0.0f, 0.0f));
				const Image dryImage = fixture.Render(dry);
				const uint32_t dryRoughness = ReadRoughness(device, fixture, open);
				RenderSnapshot wet = dry;
				wet.Weather = MakeWet();
				const Image wetImage = fixture.Render(wet);
				const uint32_t wetRoughness = ReadRoughness(device, fixture, open);
				CHECK(SumRgb(wetImage, open) < SumRgb(dryImage, open));
				CHECK(wetRoughness < dryRoughness);
				CHECK(SamePixel(wetImage, dryImage, sheltered));
				// The quad turned down is seen from above through its back face, shaded with its normals flipped: facing up, so
				// it wets; seen from below it faces down and stays dry.
				RenderSnapshot fromBelow = MakeView(fixture, glm::vec3(1.5f, 0.2f, 1.0f), glm::vec3(1.5f, 0.8f, -1.0f));
				fromBelow.Meshes = { dry.Meshes[2] };
				const glm::uvec2 underside = Project(fromBelow, glm::vec3(1.5f, 0.8f, -1.0f));
				const Image belowDry = fixture.Render(fromBelow);
				fromBelow.Weather = MakeWet();
				CHECK(SamePixel(fixture.Render(fromBelow), belowDry, underside));
			}
			device.RunGarbageCollection();
		}

		// A flat terrain under the open sky: wet, it is darker and its prepass writes the wet roughness into SceneRoughness.
		TEST_CASE("Wetness: a terrain under the open sky wets like a mesh, and SceneRoughness carries the wet roughness")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot dry = MakeView(fixture, glm::vec3(0.0f, 3.0f, 3.0f), glm::vec3(0.0f, 0.0f, 0.0f));
				TerrainItem terrain;
				terrain.World = glm::translate(glm::mat4(1.0f), glm::vec3(-10.0f, 0.0f, -10.0f));
				terrain.Heightfield = HeightfieldHandle;
				terrain.Size = glm::vec2(20.0f);
				terrain.HeightScale = 1.0f;
				terrain.Layers = { TerrainLayerItem{ .Tint = glm::vec3(0.5f), .Tiling = 4.0f, .Roughness = 0.8f } };
				terrain.Entity = UUID(73);
				dry.Terrains.push_back(terrain);
				const glm::uvec2 centre(Size / 2, Size / 2);
				const Image dryImage = fixture.Render(dry);
				const uint32_t dryRoughness = ReadRoughness(device, fixture, centre);
				RenderSnapshot wet = dry;
				wet.Weather = MakeWet();
				const Image wetImage = fixture.Render(wet);
				const uint32_t wetRoughness = ReadRoughness(device, fixture, centre);
				CHECK(SumRgb(wetImage, centre) < SumRgb(dryImage, centre));
				CHECK(wetRoughness < dryRoughness);
				CHECK(wetRoughness <= dryRoughness - 40);
			}
			device.RunGarbageCollection();
		}

		// A uniform branch: without a Weather, with one disabled, or with one at Wetness 0 and no drops, the view draws the dry
		// bytes, its SceneRoughness included.
		TEST_CASE("Wetness: without a Weather, or at Wetness 0, a view draws the same bytes as before")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot view = MakeView(fixture, glm::vec3(0.0f, 1.2f, 4.0f), glm::vec3(0.0f, 0.0f, 0.0f));
				view.Meshes = { MakeQuad(glm::vec3(0.0f), 4.0f), MakeQuad(glm::vec3(-1.5f, 0.9f, 0.0f), 1.0f, false, UUID(71)) };
				const glm::uvec2 open = Project(view, glm::vec3(1.5f, 0.0f, 1.5f));
				const Image without = fixture.Render(view);
				const uint32_t roughness = ReadRoughness(device, fixture, open);
				view.Weather = MakeWet(0.0f);
				CHECK(fixture.Render(view).Pixels == without.Pixels);
				CHECK(ReadRoughness(device, fixture, open) == roughness);
				view.Weather = MakeWet(1.0f);
				view.Weather.Enabled = false;
				CHECK(fixture.Render(view).Pixels == without.Pixels);
				CHECK(ReadRoughness(device, fixture, open) == roughness);
			}
			device.RunGarbageCollection();
		}

		// Rain over a roof, a wet floor and a lit spray: the weather's constants, the occlusion map and the Precipitation pass
		// are the renderer's (place 2) and the pipeline set's (place 1), created again by the recovery, which draws the same
		// image.
		TEST_CASE("Weather: a renderer drawing rain, wet surfaces and lit particles recovers from a device loss with the same image")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			PublishAssets(fixture);
			RenderSnapshot snapshot = MakeView(fixture, glm::vec3(0.0f, 1.2f, 4.0f), glm::vec3(0.0f, 0.0f, 0.0f));
			snapshot.Meshes = { MakeQuad(glm::vec3(0.0f), 4.0f), MakeQuad(glm::vec3(-1.5f, 0.9f, 0.0f), 1.0f, false, UUID(71)) };
			snapshot.Weather = MakeWet();
			snapshot.Weather.Rate = 0.25f;
			snapshot.Weather.Color = glm::vec4(1.0f);
			snapshot.Weather.Area = 5.0f;
			const std::array<ParticleItem, 2> spray = { ParticleItem{ .Position = glm::vec3(0.5f, 0.5f, 1.0f), .Size = 0.5f },
				ParticleItem{ .Position = glm::vec3(-0.5f, 0.4f, 1.5f), .Size = 0.4f } };
			snapshot.ParticleEmitters.push_back(ParticleEmitterItem{ .Texture = ParticleTextureHandle,
				.Blend = RenderParticleBlend::Alpha,
				.First = 0,
				.Count = 2,
				.Entity = UUID(74),
				.Lit = true,
				.Anisotropy = 0.5f });
			snapshot.Particles.assign(spray.begin(), spray.end());
			GraphicsDevice& device = gpu.GetDevice();
			uint64_t frame = 90;
			Test::DeviceLossTest test;
			test.Owners = { "GpuResourceCache", "SceneRendererPipelines", "SceneRenderer" };
			test.Use = [&device, &fixture, &snapshot, &frame]() -> Result<std::vector<std::byte>>
			{
				std::vector<std::byte> pixels;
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
					if (image == nullptr)
						return MakeError(ErrorCode::InvalidState, "the renderer has no final texture");
					Readback readback(device);
					ENGINE_TRY_ASSIGN(Image read, readback.ReadTexture(*image));
					pixels = std::move(read.Pixels);
				}
				return pixels;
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
