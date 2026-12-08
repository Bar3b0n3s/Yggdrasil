#include "TestsPCH.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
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

#include <algorithm>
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
		constexpr AssetHandle GlassMaterialHandle{ 0x6114 };
		constexpr AssetHandle LodQuadMeshHandle{ 0x6115 };
		// How far above its level 0 the LOD quad's level 1 lies, metres: between the occlusion map's depth bias of one texel and
		// the wetness lookup's offset of two at Area 10 (3.5 x 10 m / 1,024, 3.4 cm, a texel).
		constexpr float LodQuadRaise = 0.05f;

		// A quad of half side 1 in its local XY plane facing +Z, whose level 1 (taken below a screen size of 0.01, so a view near
		// it draws level 0 and its shadow faces level 1) lies LodQuadRaise above it along +Z.
		Ref<MeshData> MakeLodQuad()
		{
			auto mesh = CreateRef<MeshData>();
			for (const float z : { 0.0f, LodQuadRaise })
			{
				std::vector<MeshVertex>& vertices = z == 0.0f ? mesh->Vertices : mesh->LodVertices;
				vertices = {
					{ .Position = { -1, -1, z }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 0, 1 } },
					{ .Position = { 1, -1, z }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 1, 1 } },
					{ .Position = { 1, 1, z }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 1, 0 } },
					{ .Position = { -1, 1, z }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 0, 0 } },
				};
			}
			mesh->Indices = { 0, 1, 2, 0, 2, 3 };
			mesh->Bounds = { { -1, -1, 0 }, { 1, 1, 0 } }; // level 0's, which the submesh's bounds must equal
			mesh->Submeshes = { { .IndexCount = 6, .Bounds = mesh->Bounds } };
			mesh->Slots = { {} };
			mesh->LodIndices = { 4, 5, 6, 4, 6, 7 };
			mesh->Lods = { { .ScreenSize = 0.01f, .Submeshes = { { .IndexOffset = 0, .IndexCount = 6 } } } };
			const Status valid = ValidateMeshData(*mesh);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			return mesh;
		}

		// A rough grey dielectric, double-sided, its Blend twin, a flat heightfield and the LOD quad.
		void PublishAssets(Test::SceneRendererIntegrationFixture& fixture)
		{
			MaterialData rough;
			rough.BaseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f);
			rough.Roughness = 0.8f;
			rough.Metallic = 0.0f;
			rough.DoubleSided = true;
			fixture.Assets().Publish(RoughMaterialHandle, CreateRef<MaterialData>(rough));
			MaterialData glass = rough;
			glass.BaseColor.a = 0.5f;
			glass.AlphaMode = AlphaMode::Blend;
			fixture.Assets().Publish(GlassMaterialHandle, CreateRef<MaterialData>(glass));
			fixture.Assets().Publish(LodQuadMeshHandle, MakeLodQuad());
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

		// SceneRoughness of the renderer's last render.
		Image ReadRoughnessImage(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture)
		{
			Readback readback(device);
			Result<Image> roughness = readback.ReadTexture(*fixture.Renderer().GetSceneRoughnessTexture());
			REQUIRE_MESSAGE(roughness.has_value(), roughness.error().ToString());
			return std::move(*roughness);
		}

		// The sampled roughness (word 0's a) at `pixel` of a SceneRoughness image.
		uint32_t RoughnessAt(const Image& roughness, const glm::uvec2& pixel)
		{
			std::array<uint32_t, 2> words{};
			std::memcpy(words.data(), roughness.GetRow(pixel.y).data() + pixel.x * sizeof(words), sizeof(words));
			return words[0] >> 24;
		}

		// SceneRoughness's sampled roughness at `pixel` of the renderer's last render.
		uint32_t ReadRoughness(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture, const glm::uvec2& pixel)
		{
			return RoughnessAt(ReadRoughnessImage(device, fixture), pixel);
		}

	}

	TEST_SUITE(Test::GpuSuite)
	{
		// A floor under the open sky, a roof over part of it and a quad facing down: wet, the open floor is darker and its
		// SceneRoughness lower than dry; the floor under the roof and the face turned down draw the dry bytes. The W61.3 review's
		// fixes: a floor below the occlusion face's depth range wets in the open and stays dry under a roof the face holds
		// (finding 1); a quad whose coarser level, the one its shadow faces draw, lies 5 cm above it wets as the floor does, and a
		// quad sloped 60 degrees wets evenly, without the map's texel-period stripes (finding 3); a Blend quad stays dry (finding
		// 4).
		TEST_CASE("Wetness: a wet surface under the open sky darkens and glosses, and one under a roof or facing down stays dry")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot dry = MakeView(fixture, glm::vec3(0.0f, 1.2f, 4.0f), glm::vec3(0.0f, 0.0f, 0.0f));
				MeshDrawItem lodQuad = MakeQuad(glm::vec3(-1.0f, 0.3f, 2.2f), 0.4f, false, UUID(75));
				lodQuad.Mesh = LodQuadMeshHandle;
				dry.Meshes = { MakeQuad(glm::vec3(0.0f), 4.0f, false, UUID(70)), MakeQuad(glm::vec3(-1.5f, 0.9f, 0.0f), 1.0f, false, UUID(71)),
					MakeQuad(glm::vec3(1.5f, 0.8f, -1.0f), 0.4f, true, UUID(72)), lodQuad };
				const glm::uvec2 open = Project(dry, glm::vec3(1.5f, 0.0f, 1.5f));
				const glm::uvec2 sheltered = Project(dry, glm::vec3(-1.5f, 0.0f, 0.0f));
				const glm::uvec2 levelled = Project(dry, glm::vec3(-1.0f, 0.3f, 2.2f));
				const Image dryImage = fixture.Render(dry);
				const Image dryRoughness = ReadRoughnessImage(device, fixture);
				CHECK(fixture.Renderer().GetRenderStats().MeshLodDraws[0] == 4);
				RenderSnapshot wet = dry;
				wet.Weather = MakeWet();
				const Image wetImage = fixture.Render(wet);
				const Image wetRoughness = ReadRoughnessImage(device, fixture);
				CHECK(SumRgb(wetImage, open) < SumRgb(dryImage, open));
				CHECK(RoughnessAt(wetRoughness, open) < RoughnessAt(dryRoughness, open));
				CHECK(SamePixel(wetImage, dryImage, sheltered));
				// The LOD quad's view draws level 0 and its shadow faces level 1, 5 cm above it: it wets as the open floor does.
				CHECK(SumRgb(wetImage, levelled) < SumRgb(dryImage, levelled));
				CHECK(RoughnessAt(wetRoughness, levelled) == RoughnessAt(wetRoughness, open));
				// The quad turned down is seen from above through its back face, shaded with its normals flipped: facing up, so
				// it wets; seen from below it faces down and stays dry.
				RenderSnapshot fromBelow = MakeView(fixture, glm::vec3(1.5f, 0.2f, 1.0f), glm::vec3(1.5f, 0.8f, -1.0f));
				fromBelow.Meshes = { dry.Meshes[2] };
				const glm::uvec2 underside = Project(fromBelow, glm::vec3(1.5f, 0.8f, -1.0f));
				const Image belowDry = fixture.Render(fromBelow);
				fromBelow.Weather = MakeWet();
				CHECK(SamePixel(fixture.Render(fromBelow), belowDry, underside));

				// Below the face: a Weather of Area 5 round a camera 12 m up centres the face 11.25 m up with a half depth of
				// 8.75 m, so the floor lies below it; the roof 5 m up is in it.
				RenderSnapshot high = MakeView(fixture, glm::vec3(0.0f, 12.0f, 4.0f), glm::vec3(0.0f, 0.0f, 0.0f));
				high.Meshes = { MakeQuad(glm::vec3(0.0f), 8.0f, false, UUID(70)), MakeQuad(glm::vec3(-4.0f, 5.0f, -2.0f), 1.5f, false, UUID(71)) };
				const glm::uvec2 openBelow = Project(high, glm::vec3(3.0f, 0.0f, 2.0f));
				const glm::uvec2 shelteredBelow = Project(high, glm::vec3(-4.0f, 0.0f, -2.0f));
				const Image highDry = fixture.Render(high);
				const uint32_t highDryRoughness = ReadRoughness(device, fixture, openBelow);
				high.Weather = MakeWet();
				high.Weather.Area = 5.0f;
				const Image highWet = fixture.Render(high);
				CHECK(SumRgb(highWet, openBelow) < SumRgb(highDry, openBelow));
				CHECK(ReadRoughness(device, fixture, openBelow) < highDryRoughness);
				CHECK(SamePixel(highWet, highDry, shelteredBelow));

				// A quad sloped 60 degrees (its normal's y 0.5) under the open sky at Area 30, whose texels (10 cm) span several
				// pixels: its SceneRoughness is even over its interior, and below the dry roughness.
				RenderSnapshot slope = MakeView(fixture, glm::vec3(0.0f, 1.0f, 2.0f), glm::vec3(0.0f, 0.0f, 0.0f));
				MeshDrawItem sloped = MakeQuad(glm::vec3(0.0f), 1.0f, false, UUID(76));
				sloped.World = glm::rotate(glm::mat4(1.0f), glm::radians(-30.0f), glm::vec3(1.0f, 0.0f, 0.0f));
				slope.Meshes = { sloped };
				std::vector<glm::uvec2> interior;
				for (const float u : { -0.6f, -0.3f, 0.0f, 0.3f, 0.6f })
				{
					for (const float v : { -0.6f, -0.3f, 0.0f, 0.3f, 0.6f })
						interior.push_back(Project(slope, glm::vec3(sloped.World * glm::vec4(u, v, 0.0f, 1.0f))));
				}
				const Image slopeDryImage = fixture.Render(slope);
				const uint32_t slopeDry = ReadRoughness(device, fixture, interior[12]);
				slope.Weather = MakeWet();
				slope.Weather.Area = 30.0f;
				const Image slopeWetImage = fixture.Render(slope);
				const Image slopeWet = ReadRoughnessImage(device, fixture);
				CHECK(SumRgb(slopeWetImage, interior[12]) < SumRgb(slopeDryImage, interior[12]));
				uint32_t lowest = 255;
				uint32_t highest = 0;
				for (const glm::uvec2& pixel : interior)
				{
					lowest = std::min(lowest, RoughnessAt(slopeWet, pixel));
					highest = std::max(highest, RoughnessAt(slopeWet, pixel));
				}
				CAPTURE(slopeDry);
				CAPTURE(lowest);
				CAPTURE(highest);
				CHECK(highest < slopeDry);
				CHECK(highest - lowest <= 1);

				// A Blend quad facing up under the open sky, with only the clear colour behind it, draws the dry bytes.
				RenderSnapshot glass = MakeView(fixture, glm::vec3(0.0f, 3.0f, 1.0f), glm::vec3(0.0f, 0.0f, 0.0f));
				const glm::uvec2 paneCentre = Project(glass, glm::vec3(0.0f));
				const Image empty = fixture.Render(glass);
				MeshDrawItem pane = MakeQuad(glm::vec3(0.0f), 0.5f, false, UUID(77));
				pane.Materials = { GlassMaterialHandle };
				glass.Meshes = { pane };
				const Image glassDry = fixture.Render(glass);
				CHECK_FALSE(SamePixel(glassDry, empty, paneCentre));
				glass.Weather = MakeWet();
				CHECK(SamePixel(fixture.Render(glass), glassDry, paneCentre));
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
