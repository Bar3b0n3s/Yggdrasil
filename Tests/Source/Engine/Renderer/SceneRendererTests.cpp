#include "TestsPCH.h"

#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/EnvironmentData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Log.h"
#include "Engine/Graphics/GpuResourceTracker.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Renderer/BrdfLut.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/LightClusters.h"
#include "Engine/Renderer/PointShadowMaps.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderPrepare.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/SpotShadowAtlas.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Support/AssetTestFixture.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/RenderReference.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The scene renderer (Architecture §8.2 to §8.6; Roadmap M7 and M8): the walking skeleton's cases
// (Docs/Decisions/0012-m7-decisions.md decision 7) and M8's PBR forward passes, IBL, light list, debug views and normal maps
// (Docs/Decisions/0013-m8-decisions.md decisions 7, 12, 23 and 27), driven by synthetic snapshots.

namespace Engine {

	namespace {

		// Post-processing that maps linear values straight to the OETF: Linear, exposure 1, no bloom, FXAA or dither effects
		// on the tested pixels.
		PostProcessSettings MakeLinearPost()
		{
			return PostProcessSettings{ .ExposureEV = 0.0f, .Tonemap = RenderTonemapper::Linear, .BloomEnabled = false, .AntiAliasing = RenderAntiAliasing::None };
		}

		// A perspective camera at (0, 0, 5) looking down -Z at the unit cube, whose +Z face fills the centre of the view, lit
		// by a directional light of `intensity` shining along -Z straight onto that face (N·L = 1 there), with the linear
		// post-processing (M8: the tests check values that AgX, bloom and FXAA would change).
		RenderSnapshot MakeCubeSnapshot(uint32_t width, uint32_t height, float intensity)
		{
			RenderSnapshot snapshot;
			snapshot.HasCamera = true;
			snapshot.Camera.Position = glm::vec3(0.0f, 0.0f, 5.0f);
			snapshot.Camera.View = glm::translate(glm::mat4(1.0f), -snapshot.Camera.Position);
			snapshot.Camera.ViewportWidth = width;
			snapshot.Camera.ViewportHeight = height;
			snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 1000.0f, width, height);
			snapshot.Camera.ClearColor = glm::vec3(0.0f);
			snapshot.Meshes.push_back(MeshDrawItem{ .Mesh = BuiltinAssetHandles::CubeMesh });
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Directional, .Intensity = intensity, .Direction = glm::vec3(0.0f, 0.0f, -1.0f) });
			snapshot.Post = MakeLinearPost();
			return snapshot;
		}

		// Records the render of `snapshot` with `renderer`, executes it and returns what Render reported.
		Status Render(GraphicsDevice& device, SceneRenderer& renderer, const RenderSnapshot& snapshot)
		{
			Result<nvrhi::CommandListHandle> commandList = device.CreateCommandList();
			REQUIRE_MESSAGE(commandList.has_value(), commandList.error().ToString());
			(*commandList)->open();
			const Status rendered = renderer.Render(**commandList, snapshot);
			(*commandList)->close();
			renderer.OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(**commandList));
			return rendered;
		}

		Image ReadFinalImage(GraphicsDevice& device, SceneRenderer& renderer)
		{
			Readback readback(device);
			Result<Image> image = readback.ReadTexture(*renderer.GetFinalTexture());
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			return std::move(*image);
		}

		// Renders `snapshot` with `renderer` and reads LdrColor back.
		Image RenderToImage(GraphicsDevice& device, SceneRenderer& renderer, const RenderSnapshot& snapshot)
		{
			const Status rendered = Render(device, renderer, snapshot);
			REQUIRE_MESSAGE(rendered.has_value(), rendered.error().ToString());
			return ReadFinalImage(device, renderer);
		}

		// The channel `channel` (0 red, 1 green, 2 blue) of the RGBA8 pixel at (x, y).
		int GetChannel(const Image& image, uint32_t x, uint32_t y, size_t channel)
		{
			return std::to_integer<int>(image.GetRow(y)[static_cast<size_t>(x) * 4 + channel]);
		}

		int GetRed(const Image& image, uint32_t x, uint32_t y)
		{
			return GetChannel(image, x, y, 0);
		}

		// A constant environment of `radiance` (M8): both cubes filled with it (binary16) and the SH9 of a constant, so every
		// lookup returns `radiance` (the conventions of Asset/EnvironmentData.h).
		AssetRef<Asset> MakeConstantEnvironment(double radiance)
		{
			const uint16_t half = Test::DoubleToHalf(radiance);
			const uint16_t one = Test::DoubleToHalf(1.0);
			const auto fill = [half, one](uint32_t faceSize, uint32_t mipCount)
			{
				CubeMapData cube{ .FaceSize = faceSize, .MipCount = mipCount, .Texels = Buffer(ComputeCubeMapByteSize(faceSize, mipCount)) };
				for (size_t offset = 0; offset < cube.Texels.size(); offset += CubeMapData::BytesPerTexel)
				{
					const std::array<uint16_t, 4> texel = { half, half, half, one };
					std::memcpy(cube.Texels.data() + offset, texel.data(), sizeof(texel));
				}
				return cube;
			};
			EnvironmentData environment;
			environment.Skybox = fill(16, 5);
			environment.Specular = fill(EnvironmentData::SpecularFaceSize, EnvironmentData::SpecularMipCount);
			// Y00 = 0.282095: c00 * Y00 = radiance.
			environment.IrradianceSH9[0] = glm::vec3(static_cast<float>(radiance / 0.28209479177387814));
			return CreateRef<EnvironmentData>(std::move(environment));
		}

		// A directional light along -Z with hard, unbiased shadows over ShadowDistance 10 in one cascade.
		LightData MakeShadowingSun(float intensity)
		{
			LightData sun;
			sun.Direction = glm::vec3(0.0f, 0.0f, -1.0f);
			sun.Intensity = intensity;
			sun.CastShadows = true;
			sun.ShadowDistance = 10.0f;
			sun.CascadeCount = 1;
			sun.DepthBias = sun.NormalBias = 0.0f;
			sun.LightAngle = 0.0f;
			sun.Entity = UUID(22);
			return sun;
		}

		// A shadow-casting spot at `position` shining down -Z.
		LightData MakeShadowingSpot(const glm::vec3& position, float intensity, UUID entity)
		{
			LightData spot;
			spot.Type = RenderLightType::Spot;
			spot.Position = position;
			spot.Direction = glm::vec3(0.0f, 0.0f, -1.0f);
			spot.Intensity = intensity;
			spot.Range = 6.0f;
			spot.InnerConeAngle = 8.0f;
			spot.OuterConeAngle = 12.0f;
			spot.SourceRadius = 0.0f;
			spot.CastShadows = true;
			spot.Entity = entity;
			return spot;
		}

		// The fixture's snapshot with its quad as a receiver filling the view at z = -5 (casting no shadow), no ambient light,
		// and a second quad of half extent `blockerScale` at `blocker` that casts.
		RenderSnapshot MakeShadowScene(Test::SceneRendererIntegrationFixture& fixture, const glm::vec3& blocker, float blockerScale)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Environment.FallbackColor = glm::vec3(0.0f);
			snapshot.Meshes[0].World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -5.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(4.0f, 4.0f, 1.0f));
			snapshot.Meshes[0].CastShadows = false;
			MeshDrawItem caster = snapshot.Meshes[0];
			caster.Entity = UUID(40);
			caster.PickId = 2;
			caster.CastShadows = true;
			caster.World = glm::translate(glm::mat4(1.0f), blocker) * glm::scale(glm::mat4(1.0f), glm::vec3(blockerScale));
			snapshot.Meshes.push_back(caster);
			return snapshot;
		}

		// The names of `stats`' pass rows, in order.
		std::vector<std::string> GetPassNames(const RenderStats& stats)
		{
			std::vector<std::string> names;
			for (const RenderPassStats& pass : stats.Passes)
				names.push_back(pass.Name);
			return names;
		}

		// The pipelines, a cache and a renderer of `width` x `height` over the fixture's device and asset manager.
		class RendererSetup
		{
		public:
			RendererSetup(Test::HeadlessGpuFixture& gpu, Test::AssetTestFixture& assets, uint32_t width, uint32_t height)
				: m_Cache(gpu.GetDevice(), assets.GetManager())
			{
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				m_Pipelines = std::move(*pipelines);
				Result<Scope<SceneRenderer>> renderer =
					SceneRenderer::Create(gpu.GetDevice(), *m_Pipelines, m_Cache, assets.GetManager(), { .Width = width, .Height = height });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				m_Renderer = std::move(*renderer);
			}

			[[nodiscard]] SceneRenderer& GetRenderer() { return *m_Renderer; }
		private:
			// Destroyed in reverse: the renderer, the pipelines, then the cache (§8.14 item 4).
			GpuResourceCache m_Cache;
			Scope<SceneRendererPipelines> m_Pipelines;
			Scope<SceneRenderer> m_Renderer;
		};

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("SceneRenderer: renders a lit cube from a synthetic snapshot" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				GpuResourceCache cache(gpu.GetDevice(), assets.GetManager());
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets.GetManager(),
					{ .Width = 64, .Height = 64 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());

				const Image lit = RenderToImage(gpu.GetDevice(), **renderer, MakeCubeSnapshot(64, 64, 1.0f));
				CHECK((*renderer)->GetLastStats().MeshDraws == 1);
				CHECK((*renderer)->GetLastStats().Lights == 1);
				// The same view lit by the ambient term alone (a light of intensity 0).
				const Image ambient = RenderToImage(gpu.GetDevice(), **renderer, MakeCubeSnapshot(64, 64, 0.0f));

				// The corner shows the black clear colour; the face the light shines on is brighter than the ambient term alone,
				// which still lights it (RenderEnvironment::FallbackColor).
				CHECK(GetRed(lit, 0, 0) == 0);
				CHECK(GetRed(ambient, 32, 32) > 0);
				CHECK(GetRed(lit, 32, 32) > GetRed(ambient, 32, 32));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a snapshot without a camera clears and draws nothing" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				GpuResourceCache cache(gpu.GetDevice(), assets.GetManager());
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets.GetManager(),
					{ .Width = 16, .Height = 16 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				// Meshes without a camera are not drawn: the image is the default clear colour, sRGB-encoded.
				RenderSnapshot snapshot;
				snapshot.Meshes.push_back(MeshDrawItem{ .Mesh = BuiltinAssetHandles::CubeMesh });
				snapshot.Post = MakeLinearPost();
				const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				CHECK((*renderer)->GetLastStats().MeshDraws == 0);
				// CameraData's default ClearColor (0.05, 0.05, 0.06) through the sRGB OETF: 63, 63, 69.
				for (uint32_t y : { 0U, 8U, 15U })
				{
					for (uint32_t x : { 0U, 8U, 15U })
					{
						CAPTURE(x);
						CAPTURE(y);
						CHECK(std::abs(GetChannel(image, x, y, 0) - 63) <= 1);
						CHECK(std::abs(GetChannel(image, x, y, 1) - 63) <= 1);
						CHECK(std::abs(GetChannel(image, x, y, 2) - 69) <= 1);
						CHECK(GetChannel(image, x, y, 3) == 255);
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRendererPipelines: renderers of different sizes share one pipeline set" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				GpuResourceCache cache(gpu.GetDevice(), assets.GetManager());
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				// §8.5: the pipeline count is the pass list's, whatever the number of views.
				CHECK((*pipelines)->GetPipelineCount() == SceneRendererPipelines::GetLayoutDescriptions().size());
				CHECK((*pipelines)->GetPipelineCount() > 0);

				Result<Scope<SceneRenderer>> small = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets.GetManager(),
					{ .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(small.has_value(), small.error().ToString());
				Result<Scope<SceneRenderer>> large = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets.GetManager(),
					{ .Width = 96, .Height = 48 });
				REQUIRE_MESSAGE(large.has_value(), large.error().ToString());
				const Image smallImage = RenderToImage(gpu.GetDevice(), **small, MakeCubeSnapshot(32, 32, 1.0f));
				const Image largeImage = RenderToImage(gpu.GetDevice(), **large, MakeCubeSnapshot(96, 48, 1.0f));
				CHECK(smallImage.Width == 32);
				CHECK(largeImage.Width == 96);
				CHECK(largeImage.Height == 48);
				CHECK(GetRed(smallImage, 16, 16) == GetRed(largeImage, 48, 24));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: Resize rebuilds the targets and a render is deterministic" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 24, 24);
				SceneRenderer& renderer = setup.GetRenderer();
				CHECK(renderer.GetWidth() == 24);
				CHECK(renderer.GetHeight() == 24);
				REQUIRE(renderer.Resize(40, 30).has_value());
				CHECK(renderer.GetWidth() == 40);
				CHECK(renderer.GetHeight() == 30);
				CHECK(renderer.GetFinalTexture()->getDesc().width == 40);
				// Resizing to the current size changes nothing.
				const nvrhi::ITexture* finalTexture = renderer.GetFinalTexture();
				REQUIRE(renderer.Resize(40, 30).has_value());
				CHECK(renderer.GetFinalTexture() == finalTexture);

				// §8.3: no temporal effects, so two renders of one snapshot are identical.
				const Image first = RenderToImage(gpu.GetDevice(), renderer, MakeCubeSnapshot(40, 30, 1.0f));
				const Image second = RenderToImage(gpu.GetDevice(), renderer, MakeCubeSnapshot(40, 30, 1.0f));
				CHECK(first.Width == 40);
				CHECK(first.Pixels == second.Pixels);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: submeshes outside the view are culled" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 32, 32);
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				// Behind the camera, far to the left, and beyond FarClip straight ahead.
				snapshot.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 10.0f)), .Mesh = BuiltinAssetHandles::CubeMesh });
				snapshot.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(-100.0f, 0.0f, 0.0f)), .Mesh = BuiltinAssetHandles::CubeMesh });
				snapshot.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -2000.0f)), .Mesh = BuiltinAssetHandles::CubeMesh });
				// A null mesh draws nothing and is not culled either.
				snapshot.Meshes.push_back(MeshDrawItem{});
				static_cast<void>(RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot));
				CHECK(setup.GetRenderer().GetLastStats().MeshDraws == 1);
				CHECK(setup.GetRenderer().GetLastStats().CulledSubmeshes == 3);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a mirrored world matrix keeps the faces towards the camera" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 32, 32);
				const Image plain = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), MakeCubeSnapshot(32, 32, 1.0f));
				// Mirrored in X: the triangles' winding flips on screen, and the lit +Z face must still be the one drawn.
				RenderSnapshot mirrored = MakeCubeSnapshot(32, 32, 1.0f);
				mirrored.Meshes[0].World = glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, 1.0f));
				const Image image = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), mirrored);
				CHECK(setup.GetRenderer().GetLastStats().MeshDraws == 1);
				CHECK(GetRed(image, 16, 16) == GetRed(plain, 16, 16));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: the material's base colour factor tints the surface" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 32, 32);
				// The cube's default material is the built-in Default (white); the Error material's base colour (and emission) is
				// magenta. Red and blue saturate on both; green keeps only the dielectric specular reflection (F0 0.04, M8).
				const Image white = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), MakeCubeSnapshot(32, 32, 1.0f));
				RenderSnapshot tinted = MakeCubeSnapshot(32, 32, 1.0f);
				tinted.Meshes[0].Materials = { BuiltinAssetHandles::ErrorMaterial };
				const Image magenta = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), tinted);
				CHECK(GetChannel(white, 16, 16, 1) > 0);
				CHECK(GetChannel(magenta, 16, 16, 0) == GetChannel(white, 16, 16, 0));
				CHECK(GetChannel(magenta, 16, 16, 1) < GetChannel(white, 16, 16, 1) / 2);
				CHECK(GetChannel(magenta, 16, 16, 2) == GetChannel(white, 16, 16, 2));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: exposure scales the linear colour before encoding" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 16, 16);
				RenderSnapshot snapshot;
				snapshot.HasCamera = true;
				snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 1000.0f, 16, 16);
				snapshot.Camera.ClearColor = glm::vec3(0.25f, 0.5f, 0.0f);
				snapshot.Post = MakeLinearPost();
				const Image plain = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot);
				snapshot.Post.ExposureEV = 1.0f;
				const Image brighter = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot);
				// sRGB(0.25) = 137 and sRGB(0.5) = 188; doubled: sRGB(0.5) = 188 and sRGB(1.0) = 255 (Linear: clamped).
				CHECK(std::abs(GetChannel(plain, 8, 8, 0) - 137) <= 1);
				CHECK(std::abs(GetChannel(plain, 8, 8, 1) - 188) <= 1);
				CHECK(std::abs(GetChannel(brighter, 8, 8, 0) - 188) <= 1);
				CHECK(GetChannel(brighter, 8, 8, 1) == 255);
				CHECK(GetChannel(brighter, 8, 8, 2) == 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a non-finite world matrix skips its draw and names the entity" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 16, 16);
				RenderSnapshot snapshot = MakeCubeSnapshot(16, 16, 1.0f);
				MeshDrawItem broken{ .Mesh = BuiltinAssetHandles::CubeMesh, .Entity = UUID(0xabcdef0123456789ULL) };
				broken.World[3].x = std::numeric_limits<float>::quiet_NaN();
				snapshot.Meshes.push_back(broken);
				const Status rendered = Render(gpu.GetDevice(), setup.GetRenderer(), snapshot);
				REQUIRE_FALSE(rendered.has_value());
				CHECK(rendered.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(rendered.error().GetMessageText().contains("abcdef0123456789"));
				// The other draw still rendered.
				CHECK(setup.GetRenderer().GetLastStats().MeshDraws == 1);
				const Image image = ReadFinalImage(gpu.GetDevice(), setup.GetRenderer());
				CHECK(GetRed(image, 8, 8) > 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M8 (Roadmap M8; Docs/Decisions/0013-m8-decisions.md decisions 7 and 12): the PBR pass list.

		TEST_CASE("Pipelines: count matches the expected total" * doctest::test_suite(Test::GpuSuite))
		{
			// §8.5: "The total pipeline count is logged and asserted by a test." Mesh 24 + Skybox 1 + Bloom 3 + Tonemap 1 +
			// FXAA 1 + debug lines 2 + text 2 + DFG LUT 1 + shadows 6 + depth pyramid 2 + GTAO 2 + light clusters 1 + selection
			// 8 + data views 1 + quads 2 + upscale 2 + skinning 1 (M18: the QuadBatcher and the output stage's UpscalePass, ADR
			// 0029 decision 2; M23: the LightClusters pass, ADR 0034 decision 5, and the Skinning pass, decision 27) + the
			// QuadBatcher's lit 2 and Lights2D 1 (M21: the 2D lights, ADR 0032 decision 22) + the quads' LdrDepth 1 (M22, C22.3:
			// World canvases, ADR 0033 decision 57) + exposure 2 (M26: the histogram and the adaptation, ADR 0037 decision 13) +
			// TAA 1 (M26: the resolve, ADR 0037 decision 17) + SSR 2 (M26: the trace and the composite, ADR 0037 decision 18) +
			// terrain 3 (M26: the prepass, the picking prepass and the forward pass, ADR 0037 decision 22) + SSR classification 1
			// (M32: the tile classification, ADR 0047 decisions 10 and 14) + particles 3 (M33: the colour pipelines and the motion
			// vectors', ADR 0048 decision 4; M26's quads' HdrAdditive 1 for the additive particles was removed at M33's merge,
			// decision 10) + planar reflections 1 (M42: the mip chain, ADR 0059 decision 3) + the sky's lighting 10 (its relight's 1
			// among them) and the Sky pass 1 (M45, ADR 0063 decision 3) + water 3 (M47: the surface, the surface with EntityId and
			// the underwater view, ADR 0065 decision 3) + the masked UI twins 4 (M58: the quads' LdrMasked and LdrDepthMasked, the
			// text's two, ADR 0078 decision 3F) + the terrain's hole variants 3 and its shadow casters' 1 (M54, ADR 0074 decisions 3D
			// and 3E) + depth of field 3 (M60: the prefilter, the gather and the composite, ADR 0081 decision 3F) + the Decals pass 2
			// (M59: the decal cluster masks and the layer fill, ADR 0080 decision 3F) + the precipitation 2 and the lit particles 2
			// (M61: ADR 0082 decisions 3C and 3F) + the volumetric fog 1 (M64: ADR 0086 decision 3F). Each material debug view adds
			// its 9 forward variants the first time it renders, 45 for the five.
			static_assert(SceneRendererPipelines::StartupPipelineCount == 109);
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				GpuResourceCache cache(gpu.GetDevice(), assets.GetManager());
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				CHECK((*pipelines)->GetPipelineCount() == 109);
				CHECK(SceneRendererPipelines::GetLayoutDescriptions().size() == 109);
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets.GetManager(),
					{ .Width = 16, .Height = 16 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(16, 16, 1.0f);
				for (const RenderDebugView view : { RenderDebugView::Albedo, RenderDebugView::Normals, RenderDebugView::Roughness,
						 RenderDebugView::Metallic, RenderDebugView::Emissive, RenderDebugView::Albedo })
				{
					snapshot.DebugView = view;
					static_cast<void>(RenderToImage(gpu.GetDevice(), **renderer, snapshot));
				}
				CHECK((*pipelines)->GetPipelineCount() == 109 + 5 * SceneRendererPipelines::DebugViewPipelineCount);
				// EnsureDebugView, which Render called, has no effect for Lit or for a view that exists.
				const Status lit = (*pipelines)->EnsureDebugView(RenderDebugView::Lit);
				const Status existing = (*pipelines)->EnsureDebugView(RenderDebugView::Albedo);
				CHECK(lit.has_value());
				CHECK(existing.has_value());
				CHECK((*pipelines)->GetPipelineCount() == 109 + 5 * SceneRendererPipelines::DebugViewPipelineCount);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: white furnace: white surfaces under a constant environment reflect it unchanged"
			* doctest::test_suite(Test::GpuSuite))
		{
			// §15.3 "white furnace: BRDF energy ~ 1 with multi-scatter compensation": a white material (dielectric or metal, any
			// roughness) lit only by a constant environment of radiance 0.5 reflects 0.5, so the sphere's centre encodes as
			// round(255 * OETF(0.5)) = 188 within the dither and the test's energy tolerance.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle EnvironmentHandle{ 0x9301 };
			constexpr AssetHandle MaterialHandle{ 0x9302 };
			assets.Publish(EnvironmentHandle, MakeConstantEnvironment(0.5));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				for (const float metallic : { 0.0f, 1.0f })
				{
					for (const float roughness : { 0.1f, 0.5f, 1.0f })
					{
						CAPTURE(metallic);
						CAPTURE(roughness);
						MaterialData material;
						material.Metallic = metallic;
						material.Roughness = roughness;
						assets.Publish(MaterialHandle, CreateRef<MaterialData>(std::move(material)));
						RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 0.0f);
						snapshot.Lights.clear();
						snapshot.Meshes.front() = MeshDrawItem{ .Mesh = BuiltinAssetHandles::SphereMesh, .Materials = { MaterialHandle } };
						snapshot.Environment = RenderEnvironment{ .Environment = EnvironmentHandle, .Intensity = 1.0f, .ShowSkybox = false };
						snapshot.Post = MakeLinearPost();
						const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
						CHECK(std::abs(GetRed(image, 16, 16) - 188) <= 3);
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: grey surfaces under a constant environment reflect the DFG LUT's compensated albedo"
			* doctest::test_suite(Test::GpuSuite))
		{
			// The white furnace above cannot fail on the LUT's content (with f0 = 1 the compensation cancels DFG2, and a white
			// dielectric's diffuse makes up what its specular lacks), so this one shades a grey metal (f0 = 0.5) and a grey
			// dielectric (albedo 0.5, f0 = 0.04) under a constant environment L: the specular albedo is
			// ms = lerp(DFG1, DFG2, f0) (1 + f0 (1 / DFG2 - 1)) and the radiance L ms + L albedo (1 - ms). The flat +Z face of
			// the cube at the centre of a 33x33 view has NdotV = 1, where the LUT clamps to its last column (NdotV 127.5 / 128),
			// and no specular anti-aliasing widening; the roughnesses sit on LUT rows, so the CPU reference reads the texels
			// the shader samples.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle EnvironmentHandle{ 0x9303 };
			constexpr AssetHandle MaterialHandle{ 0x9304 };
			constexpr double Radiance = 0.5;
			constexpr uint32_t Size = 33;
			assets.Publish(EnvironmentHandle, MakeConstantEnvironment(Radiance));
			constexpr double LutSize = BrdfLut::Size;
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = Size, .Height = Size });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				// Rows 32 and 64 of the LUT, and roughness 1, which the sampler clamps to row 127.
				for (const double row : { 32.0, 64.0, 127.0 })
				{
					for (const float metallic : { 1.0f, 0.0f })
					{
						const double lutRoughness = (row + 0.5) / LutSize;
						const float roughness = row == 127.0 ? 1.0f : static_cast<float>(lutRoughness);
						CAPTURE(roughness);
						CAPTURE(metallic);
						MaterialData material;
						material.BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
						material.Metallic = metallic;
						material.Roughness = roughness;
						assets.Publish(MaterialHandle, CreateRef<MaterialData>(std::move(material)));
						RenderSnapshot snapshot = MakeCubeSnapshot(Size, Size, 0.0f);
						snapshot.Lights.clear();
						snapshot.Meshes.front().Materials = { MaterialHandle };
						snapshot.Environment = RenderEnvironment{ .Environment = EnvironmentHandle, .Intensity = 1.0f, .ShowSkybox = false };
						const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);

						const glm::dvec2 dfg = Test::ComputeDfg((LutSize - 0.5) / LutSize, lutRoughness, BrdfLut::LutSampleCount);
						const double f0 = metallic == 1.0f ? 0.5 : 0.04;
						const double albedo = metallic == 1.0f ? 0.0 : 0.5;
						const double specularAlbedo = (dfg.x + (dfg.y - dfg.x) * f0) * (1.0 + f0 * (1.0 / dfg.y - 1.0));
						const double radiance = Radiance * specularAlbedo + Radiance * albedo * (1.0 - specularAlbedo);
						const int expected = static_cast<int>(std::lround(255.0 * Test::LinearToSrgb(radiance)));
						CAPTURE(expected);
						CHECK(std::abs(GetRed(image, Size / 2, Size / 2) - expected) <= 2);
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a directional light shades head-on as the CPU BRDF does" * doctest::test_suite(Test::GpuSuite))
		{
			// The direct-light BRDF on the GPU against RenderReference.h: the flat +Z face at the centre of a 33x33 view, lit
			// head-on by a directional light of intensity I (n = v = l = h, so NdotV = NdotL = NdotH = VdotH = 1), no ambient
			// and no environment. Lighting.slang's artist units give radiance pi I (diffuse / pi + F D V comp), with
			// comp = 1 + f0 (1 / DFG2 - 1) from the LUT's last column.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle MaterialHandle{ 0x9305 };
			constexpr uint32_t Size = 33;
			constexpr double Intensity = 0.2;
			constexpr double LutSize = BrdfLut::Size;
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = Size, .Height = Size });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				for (const double row : { 64.0, 127.0 })
				{
					for (const float metallic : { 1.0f, 0.0f })
					{
						const double lutRoughness = (row + 0.5) / LutSize;
						const float roughness = row == 127.0 ? 1.0f : static_cast<float>(lutRoughness);
						CAPTURE(roughness);
						CAPTURE(metallic);
						MaterialData material;
						material.BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
						material.Metallic = metallic;
						material.Roughness = roughness;
						assets.Publish(MaterialHandle, CreateRef<MaterialData>(std::move(material)));
						RenderSnapshot snapshot = MakeCubeSnapshot(Size, Size, static_cast<float>(Intensity));
						snapshot.Environment.FallbackColor = glm::vec3(0.0f);
						snapshot.Meshes.front().Materials = { MaterialHandle };
						const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);

						const double alpha = static_cast<double>(roughness) * roughness;
						const double f0 = metallic == 1.0f ? 0.5 : 0.04;
						const double diffuse = metallic == 1.0f ? 0.0 : 0.5;
						const glm::dvec2 dfg = Test::ComputeDfg((LutSize - 0.5) / LutSize, lutRoughness, BrdfLut::LutSampleCount);
						const double compensation = 1.0 + f0 * (1.0 / dfg.y - 1.0);
						const double specular = Test::FresnelSchlick(glm::dvec3(f0), 1.0).x * Test::DistributionGgx(1.0, alpha)
							* Test::VisibilitySmithGgxCorrelated(1.0, 1.0, alpha) * compensation;
						const double radiance = glm::pi<double>() * Intensity * (diffuse / glm::pi<double>() + specular);
						REQUIRE(radiance < 1.0); // the Linear tonemapper would clamp it
						const int expected = static_cast<int>(std::lround(255.0 * Test::LinearToSrgb(radiance)));
						CAPTURE(expected);
						CHECK(std::abs(GetRed(image, Size / 2, Size / 2) - expected) <= 2);
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a huge environment intensity saturates instead of turning black" * doctest::test_suite(Test::GpuSuite))
		{
			// EnvironmentComponent.Intensity has no useful upper bound for the shading (Docs/Decisions/0013-m8-decisions.md
			// decision 27): the renderer clamps it to the largest binary16 value, so the constants and the shader's products
			// stay finite and a white metal (no diffuse, whose 0 would turn an infinite irradiance into NaN) saturates to
			// white, with an environment map and with the fallback ambient alike.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle EnvironmentHandle{ 0x9306 };
			constexpr AssetHandle MaterialHandle{ 0x9307 };
			assets.Publish(EnvironmentHandle, MakeConstantEnvironment(100.0));
			MaterialData metal;
			metal.Metallic = 1.0f;
			assets.Publish(MaterialHandle, CreateRef<MaterialData>(std::move(metal)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 0.0f);
				snapshot.Lights.clear();
				snapshot.Meshes.front().Materials = { MaterialHandle };
				snapshot.Environment = RenderEnvironment{ .Environment = EnvironmentHandle, .Intensity = 1e37f, .ShowSkybox = false };
				const Image mapped = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				snapshot.Environment = RenderEnvironment{ .Intensity = std::numeric_limits<float>::max(), .ShowSkybox = false, .FallbackColor = glm::vec3(1.0f) };
				const Image ambient = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				for (size_t channel = 0; channel < 3; ++channel)
				{
					CAPTURE(channel);
					CHECK(GetChannel(mapped, 16, 16, channel) == 255);
					CHECK(GetChannel(ambient, 16, 16, channel) == 255);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: the forward pass leaves no hole where the prepass covered a transformed sphere"
			* doctest::test_suite(Test::GpuSuite))
		{
			// The forward pass tests against the prepass depth with GreaterOrEqual and no writes, so both pipelines must compute
			// bit-identical positions (Scene.slang's MultiplyExact): one ULP less depth in the forward pass would leave the clear
			// colour inside the silhouette. A non-uniformly scaled, rotated and offset sphere is convex on screen, so every row
			// and column of its red emission must be one unbroken run over the blue clear colour.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle MaterialHandle{ 0x9308 };
			constexpr uint32_t Size = 128;
			MaterialData red;
			red.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			red.Emissive = glm::vec3(1.0f, 0.0f, 0.0f);
			assets.Publish(MaterialHandle, CreateRef<MaterialData>(std::move(red)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = Size, .Height = Size });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(Size, Size, 0.0f);
				snapshot.Lights.clear();
				snapshot.Camera.ClearColor = glm::vec3(0.0f, 0.0f, 1.0f);
				const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(0.137f, -0.071f, 0.413f))
					* glm::rotate(glm::mat4(1.0f), 0.7123f, glm::normalize(glm::vec3(0.31f, 0.73f, 0.19f)))
					* glm::scale(glm::mat4(1.0f), glm::vec3(2.74f, 1.66f, 2.22f));
				snapshot.Meshes = { MeshDrawItem{ .World = world, .Mesh = BuiltinAssetHandles::SphereMesh, .Materials = { MaterialHandle } } };
				const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);

				const auto isCovered = [&image](uint32_t x, uint32_t y)
				{
					return GetRed(image, x, y) > 128;
				};
				uint32_t covered = 0;
				uint32_t brokenRuns = 0;
				for (uint32_t line = 0; line < Size; ++line)
				{
					// Along row `line`, then along column `line`: covered pixels form one run (entering and leaving at most once).
					for (const bool alongRow : { true, false })
					{
						uint32_t transitions = 0;
						bool previous = false;
						for (uint32_t index = 0; index < Size; ++index)
						{
							const bool current = alongRow ? isCovered(index, line) : isCovered(line, index);
							covered += alongRow && current ? 1U : 0U;
							transitions += current != previous ? 1U : 0U;
							previous = current;
						}
						transitions += previous ? 1U : 0U; // a run that reaches the edge ends there
						brokenRuns += transitions > 2 ? 1U : 0U;
					}
				}
				CHECK(covered > Size * Size / 16); // the sphere fills a good part of the view
				CHECK(brokenRuns == 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: Mask discards below the cutoff and Blend composites over the opaque scene"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle MaskHandle{ 0x9311 };
			constexpr AssetHandle BlendHandle{ 0x9312 };
			MaterialData mask;
			mask.AlphaMode = AlphaMode::Mask;
			mask.AlphaCutoff = 0.5f;
			mask.BaseColor = glm::vec4(1.0f, 1.0f, 1.0f, 0.25f);
			assets.Publish(MaskHandle, CreateRef<MaterialData>(std::move(mask)));
			MaterialData blend;
			blend.AlphaMode = AlphaMode::Blend;
			blend.BaseColor = glm::vec4(1.0f, 0.0f, 0.0f, 0.5f);
			blend.Emissive = glm::vec3(1.0f, 0.0f, 0.0f);
			blend.Metallic = 0.0f;
			assets.Publish(BlendHandle, CreateRef<MaterialData>(std::move(blend)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());

				// A Mask cube whose alpha is below the cutoff leaves the clear colour.
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				snapshot.Camera.ClearColor = glm::vec3(0.0f, 0.0f, 1.0f);
				snapshot.Meshes.front().Materials = { MaskHandle };
				snapshot.Post = MakeLinearPost();
				const Image masked = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				CHECK(GetChannel(masked, 16, 16, 2) == 255);
				CHECK(GetRed(masked, 16, 16) == 0);
				CHECK((*renderer)->GetLastStats().MeshDraws == 1);

				// A Blend cube half covers the blue clear colour with its red emission.
				snapshot.Meshes.front().Materials = { BlendHandle };
				const Image blended = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				CHECK(GetRed(blended, 16, 16) > 100);
				CHECK(GetChannel(blended, 16, 16, 2) > 100);
				CHECK((*renderer)->GetLastStats().TransparentDraws == 1);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: each debug view outputs its quantity" * doctest::test_suite(Test::GpuSuite))
		{
			// The cube's +Z face fills the centre: base colour (1, 0, 0), metallic 0.25, roughness 0.75, emissive (0, 0.5, 0).
			// Colour views are encoded (Albedo red 255, Emissive green round(255 * OETF(0.5)) = 188); data views are stored as
			// round(255 v) (Metallic 64, Roughness 191, the +Z normal (0, 0, 1) as (0.5, 0.5, 1)). The normal's x and y, 0.5,
			// are 127.5 at 8 bits, a tie whose rounding Vulkan leaves to the device, so either 127 or 128 is right (ADR 0067
			// item 7: the map-less face's normal is exactly (0, 0, 1); before it, FlatNormal's tilt made them 128 exactly).
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle MaterialHandle{ 0x9321 };
			MaterialData material;
			material.BaseColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
			material.Metallic = 0.25f;
			material.Roughness = 0.75f;
			material.Emissive = glm::vec3(0.0f, 0.5f, 0.0f);
			assets.Publish(MaterialHandle, CreateRef<MaterialData>(std::move(material)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				snapshot.Meshes.front().Materials = { MaterialHandle };
				const auto centre = [&](RenderDebugView view)
				{
					snapshot.DebugView = view;
					const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
					return glm::ivec3(GetChannel(image, 16, 16, 0), GetChannel(image, 16, 16, 1), GetChannel(image, 16, 16, 2));
				};
				// Each view renders outside its CHECK: the helpers REQUIRE a successful render and readback.
				const glm::ivec3 albedo = centre(RenderDebugView::Albedo);
				const glm::ivec3 metallic = centre(RenderDebugView::Metallic);
				const glm::ivec3 roughness = centre(RenderDebugView::Roughness);
				const glm::ivec3 normals = centre(RenderDebugView::Normals);
				const glm::ivec3 emissive = centre(RenderDebugView::Emissive);
				CHECK(albedo == glm::ivec3(255, 0, 0));
				CHECK(metallic == glm::ivec3(64, 64, 64));
				CHECK(roughness == glm::ivec3(191, 191, 191));
				CHECK((normals.x == 127 || normals.x == 128));
				CHECK((normals.y == 127 || normals.y == 128));
				CHECK(normals.z == 255);
				CHECK(emissive == glm::ivec3(0, 188, 0));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: more visible lights than the limit shade the most important and warn once"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 16, 16);
				RenderSnapshot snapshot = MakeCubeSnapshot(16, 16, 1.0f);
				for (uint32_t index = 0; index < DefaultMaxShadedLights + 4; ++index)
				{
					snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point,
						.Intensity = 1.0f,
						.Position = glm::vec3(0.0f, 0.0f, 1.0f),
						.Range = 5.0f,
						.Entity = UUID(index + 1) });
				}
				Test::ExpectLog warning(LogLevel::Warn, "RENDER_LIGHT_LIMIT_EXCEEDED");
				static_cast<void>(RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot));
				static_cast<void>(RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot));
				CHECK(warning.GetMatchCount() == 1); // once per renderer
				CHECK(setup.GetRenderer().GetLastStats().Lights == DefaultMaxShadedLights);
				CHECK(setup.GetRenderer().GetLastStats().DroppedLights == 5);
				// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the published RenderStats carry both counts, which
				// stats.get and the performance readout report.
				CHECK(setup.GetRenderer().GetRenderStats().VisibleLights == DefaultMaxShadedLights);
				CHECK(setup.GetRenderer().GetRenderStats().DroppedLights == 5);
				CHECK(setup.GetRenderer().GetRenderStats().MaxShadedLights == DefaultMaxShadedLights);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 1): a raised cap shades every light up to it, through the cluster
		// masks sized for it, and dropping lights beyond it (the warning's condition) only past it.
		TEST_CASE("SceneRenderer: a raised cap shades every light up to it" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 32, 32);
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 0.0f);
				for (uint32_t index = 0; index < 1000; ++index)
				{
					const float angle = static_cast<float>(index) * 0.618034f * 6.2831853f;
					snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point,
						.Color = glm::vec3(1.0f, 0.8f, 0.6f),
						.Intensity = 0.002f,
						.Position = glm::vec3(std::cos(angle) * 0.8f, std::sin(angle) * 0.8f, 1.5f),
						.Range = 4.0f,
						.Entity = UUID(index + 1) });
				}
				for (const uint32_t cap : { 1024U, 2048U })
				{
					CAPTURE(cap);
					snapshot.Quality.MaxShadedLights = cap;
					static_cast<void>(RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot));
					CHECK(setup.GetRenderer().GetLastStats().Lights == 1000);
					CHECK(setup.GetRenderer().GetLastStats().DroppedLights == 0);
					CHECK(setup.GetRenderer().GetRenderStats().MaxShadedLights == cap);
				}
				// A cap other than the four is refused before anything is recorded, as an invalid shadow map size is.
				snapshot.Quality.MaxShadedLights = 300;
				const Status refused = Render(gpu.GetDevice(), setup.GetRenderer(), snapshot);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::InvalidArgument);
				snapshot.Quality.MaxShadedLights = 2048;
				const Image clustered = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot);
				snapshot.Quality.ClusteredLights = false;
				CHECK(RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot).Pixels == clustered.Pixels);
				snapshot.Quality.ClusteredLights = true;
				snapshot.Quality.MaxShadedLights = 512;
				Test::ExpectLog warning(LogLevel::Warn, "RENDER_LIGHT_LIMIT_EXCEEDED");
				static_cast<void>(RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot));
				CHECK(setup.GetRenderer().GetLastStats().Lights == 512);
				CHECK(setup.GetRenderer().GetLastStats().DroppedLights == 488);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 3; the review): the renderer carries its choices at the caps from
		// one render to the next while the view continues its history, and forgets them at a reset. At the shaded-light cap,
		// 255 strong fillers far from the cube take all but one place, and the held light (lighting the cube's left edge) and a
		// newcomer (its right edge) compete for the last; at the point-shadow cap, 15 strong shadowed fillers take all but one
		// shadow, and the held light and the newcomer, each casting a blocker's shadow onto the cube's face, compete for the
		// sixteenth. A newcomer 1.2 times as important keeps out with the history and wins after a reset.
		TEST_CASE("SceneRenderer: a light held at a cap keeps its place while the view continues its history, and loses it after a reset"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 128, 128);
				const auto red = [](const Image& image, uint32_t x)
				{
					return std::to_integer<int>(image.GetRow(64)[4 * static_cast<size_t>(x)]);
				};
				// The cube's front face spans pixels 52 to 76; x = -0.37 m and +0.37 m on it are pixels 55 and 73.
				constexpr uint32_t Left = 55;
				constexpr uint32_t Right = 73;
				const auto render = [&gpu, &setup](RenderSnapshot snapshot, bool continuesHistory)
				{
					if (continuesHistory)
						snapshot.Camera.PreviousViewProjection = snapshot.Camera.Projection * snapshot.Camera.View;
					return RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot);
				};

				// The shaded-light cap.
				const auto makeShaded = [](float newcomer)
				{
					RenderSnapshot snapshot = MakeCubeSnapshot(128, 128, 0.0f);
					snapshot.Environment.FallbackColor = glm::vec3(0.0f);
					for (uint32_t index = 0; index < DefaultMaxShadedLights - 1; ++index)
						snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 1000.0f, .Position = glm::vec3(0.0f, 1.5f, 0.0f), .Range = 0.01f, .Entity = UUID(100 + index) });
					snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 1.0f, .Position = glm::vec3(-0.6f, 0.0f, 1.2f), .Range = 1.0f, .Entity = UUID(1) });
					snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = newcomer, .Position = glm::vec3(0.6f, 0.0f, 1.2f), .Range = 1.0f, .Entity = UUID(2) });
					return snapshot;
				};
				const Image first = render(makeShaded(0.5f), false);
				CHECK(setup.GetRenderer().GetLastStats().DroppedLights == 1);
				CHECK(red(first, Left) > red(first, Right) + 10); // the held light shades, the newcomer is dropped
				const Image kept = render(makeShaded(1.2f), true);
				CHECK(setup.GetRenderer().GetLastStats().DroppedLights == 1);
				CHECK(red(kept, Left) > red(kept, Right) + 10);
				const Image afresh = render(makeShaded(1.2f), false);
				CHECK(red(afresh, Right) > red(afresh, Left) + 10);

				// The point-shadow cap.
				const auto makeShadowed = [](float newcomer)
				{
					RenderSnapshot snapshot = MakeCubeSnapshot(128, 128, 0.0f);
					snapshot.Environment.FallbackColor = glm::vec3(0.0f);
					snapshot.Meshes[0].CastShadows = false;
					for (const float x : { -0.75f, 0.75f })
					{
						snapshot.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.85f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.3f)),
							.Mesh = BuiltinAssetHandles::CubeMesh,
							.Entity = UUID(x < 0.0f ? 11 : 12) });
					}
					for (uint32_t index = 0; index < MaxPointShadowLights - 1; ++index)
					{
						snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 1000.0f, .Position = glm::vec3(0.0f, 1.5f, 0.0f), .Range = 0.2f, .SourceRadius = 0.0f, .CastShadows = true, .Entity = UUID(200 + index) });
					}
					snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 0.5f, .Position = glm::vec3(-1.2f, 0.0f, 1.2f), .Range = 2.5f, .SourceRadius = 0.0f, .CastShadows = true, .Entity = UUID(1) });
					snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Point, .Intensity = 0.5f * newcomer, .Position = glm::vec3(1.2f, 0.0f, 1.2f), .Range = 2.5f, .SourceRadius = 0.0f, .CastShadows = true, .Entity = UUID(2) });
					return snapshot;
				};
				// Each light's blocker shadows x = -0.3 m (the held light's) or +0.3 m (the newcomer's): pixels 57 and 71. The
				// other light reaches both, so a shadow that falls removes one light's share from its spot only.
				constexpr uint32_t HeldShadow = 57;
				constexpr uint32_t NewcomerShadow = 71;
				const Image shadowFirst = render(makeShadowed(0.5f), false);
				CHECK(setup.GetRenderer().GetRenderStats().ShadowedPointLights == MaxPointShadowLights);
				CHECK(setup.GetRenderer().GetRenderStats().DroppedPointShadows == 1);
				const Image shadowKept = render(makeShadowed(1.2f), true);
				const Image shadowAfresh = render(makeShadowed(1.2f), false);
				CHECK(setup.GetRenderer().GetRenderStats().DroppedPointShadows == 1);
				// Kept: the held light shadows its spot and the newcomer lights its own unshadowed; afresh, the reverse.
				CHECK(red(shadowKept, HeldShadow) + 10 < red(shadowAfresh, HeldShadow));
				CHECK(red(shadowKept, NewcomerShadow) > red(shadowAfresh, NewcomerShadow) + 10);
				CHECK(red(shadowFirst, HeldShadow) + 10 < red(shadowAfresh, HeldShadow));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M29 (decision 1): below the old cap a larger one changes nothing: the masks hold more words, which no light sets, and
		// the forward loop reads only the words its list fills.
		TEST_CASE("SceneRenderer: a cap above 256 renders a scene of at most 256 lights byte for byte as the default"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 64, 64);
				RenderSnapshot snapshot = MakeCubeSnapshot(64, 64, 0.2f);
				for (uint32_t index = 0; index < DefaultMaxShadedLights - 1; ++index)
				{
					const float angle = static_cast<float>(index) * 0.618034f * 6.2831853f;
					snapshot.Lights.push_back(LightData{ .Type = index % 3 == 0 ? RenderLightType::Spot : RenderLightType::Point,
						.Color = glm::vec3(0.5f + 0.5f * std::cos(angle), 0.6f, 0.5f + 0.5f * std::sin(angle)),
						.Intensity = 0.05f,
						.Position = glm::vec3(std::cos(angle) * 1.5f, std::sin(angle) * 1.5f, 1.0f + 0.002f * static_cast<float>(index)),
						.Direction = glm::normalize(glm::vec3(-std::cos(angle), -std::sin(angle), -1.0f)),
						.Range = 1.5f + 0.01f * static_cast<float>(index % 50),
						.Entity = UUID(index + 1) });
				}
				const Image base = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot);
				REQUIRE(setup.GetRenderer().GetLastStats().Lights == DefaultMaxShadedLights);
				for (const uint32_t cap : { 512U, 1024U, 2048U })
				{
					CAPTURE(cap);
					snapshot.Quality.MaxShadedLights = cap;
					CHECK(RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot).Pixels == base.Pixels);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: point and spot lights shade within their range and cone" * doctest::test_suite(Test::GpuSuite))
		{
			// The light list (t0, Shared/ShaderLight.h) read by the forward pass: only the snapshot's lights shade the cube (no
			// ambient, the directional light at intensity 0 is culled), so a light that does not reach the +Z face leaves it
			// black.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AssetTestFixture assets;
			{
				RendererSetup setup(gpu, assets, 32, 32);
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 0.0f);
				snapshot.Environment.FallbackColor = glm::vec3(0.0f);
				const auto centre = [&](const LightData& light)
				{
					snapshot.Lights = { light };
					const Image image = RenderToImage(gpu.GetDevice(), setup.GetRenderer(), snapshot);
					return GetRed(image, 16, 16);
				};
				const glm::vec3 front(0.0f, 0.0f, 2.0f); // 1.5 m in front of the +Z face
				const int inRange = centre(LightData{ .Type = RenderLightType::Point, .Position = front, .Range = 5.0f });
				CHECK(setup.GetRenderer().GetLastStats().Lights == 1);
				const int outOfRange = centre(LightData{ .Type = RenderLightType::Point, .Position = front, .Range = 1.0f });
				const int towards = centre(LightData{ .Type = RenderLightType::Spot, .Position = front, .Direction = glm::vec3(0.0f, 0.0f, -1.0f), .Range = 5.0f });
				const int away = centre(LightData{ .Type = RenderLightType::Spot, .Position = front, .Direction = glm::vec3(0.0f, 0.0f, 1.0f), .Range = 5.0f });
				CHECK(setup.GetRenderer().GetLastStats().Lights == 1); // its cone's sphere holds the camera: not culled
				CHECK(inRange > 100);
				CHECK(outOfRange == 0);
				CHECK(towards == inRange); // the centre is on the cone's axis: no cone attenuation
				CHECK(away == 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: double-sided materials draw back faces, lit with flipped normals" * doctest::test_suite(Test::GpuSuite))
		{
			// The quad faces +Z; turned half a turn about Y it shows the camera its back, which only a double-sided material
			// draws (CullNone), shaded with the normal flipped towards the camera and its light. A mirrored world draws through
			// the CullFront variants and SV_IsFrontFace inverted, with the same result.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle SingleSidedHandle{ 0x9331 };
			constexpr AssetHandle DoubleSidedHandle{ 0x9332 };
			assets.Publish(SingleSidedHandle, CreateRef<MaterialData>());
			MaterialData doubleSided;
			doubleSided.DoubleSided = true;
			assets.Publish(DoubleSidedHandle, CreateRef<MaterialData>(std::move(doubleSided)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				snapshot.Environment.FallbackColor = glm::vec3(0.0f);
				const glm::mat4 turned = glm::rotate(glm::mat4(1.0f), glm::pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f));
				const glm::mat4 mirrored = turned * glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, 1.0f));
				const auto centre = [&](const glm::mat4& world, AssetHandle material)
				{
					snapshot.Meshes = { MeshDrawItem{ .World = world, .Mesh = BuiltinAssetHandles::QuadMesh, .Materials = { material } } };
					const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
					return GetRed(image, 16, 16);
				};
				// Each render runs outside its CHECK: the helpers REQUIRE a successful render and readback.
				const int turnedSingle = centre(turned, SingleSidedHandle);
				const int mirroredSingle = centre(mirrored, SingleSidedHandle);
				const int turnedDouble = centre(turned, DoubleSidedHandle);
				const int mirroredDouble = centre(mirrored, DoubleSidedHandle);
				CHECK(turnedSingle == 0);
				CHECK(mirroredSingle == 0);
				// Lit head-on by the directional light of intensity 1: a white Lambertian surface of radiance 1.
				CHECK(turnedDouble == 255);
				CHECK(mirroredDouble == 255);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a material that leaves and re-enters the view makes no new binding set" * doctest::test_suite(Test::GpuSuite))
		{
			// M18 acceptance (C18.1, R-MATSET; Docs/Decisions/0029-m18-contract.md decision 13; Backlog's "a material that
			// leaves the view and returns gets a new binding set"): a material's set outlives a frame in which every draw of
			// the material is culled, so the material reuses it when it returns. A second material stays in view throughout,
			// so every pass records in every frame and only the returning material's set could be new. Before the fix the
			// culled frame's ReleaseUnused drops the set, and the last frame creates it again.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle StayingHandle{ 0x9341 };
			constexpr AssetHandle ReturningHandle{ 0x9342 };
			assets.Publish(StayingHandle, CreateRef<MaterialData>());
			MaterialData returning;
			returning.BaseColor = glm::vec4(0.5f, 1.0f, 0.5f, 1.0f);
			assets.Publish(ReturningHandle, CreateRef<MaterialData>(std::move(returning)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				const MeshDrawItem staying{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 0.0f, 0.0f)),
					.Mesh = BuiltinAssetHandles::CubeMesh,
					.Materials = { StayingHandle } };
				// In view beside the staying cube, or at z = 50, behind the camera (at z = 5, looking down -Z), where it is culled.
				const glm::mat4 inView = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f));
				const glm::mat4 behindCamera = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 50.0f));
				const auto render = [&](const glm::mat4& world)
				{
					snapshot.Meshes = { staying, MeshDrawItem{ .World = world, .Mesh = BuiltinAssetHandles::CubeMesh, .Materials = { ReturningHandle } } };
					++snapshot.FrameIndex;
					const Status rendered = Render(gpu.GetDevice(), **renderer, snapshot);
					REQUIRE_MESSAGE(rendered.has_value(), rendered.error().ToString());
				};
				render(inView);
				render(inView);
				render(behindCamera);
				CHECK((*renderer)->GetRenderStats().CulledSubmeshes >= 1);
				const GpuResourceTracker& tracker = gpu.GetDevice().GetResourceTracker();
				const uint64_t before = tracker.GetCounts(GpuResourceType::BindingSet).Created;
				render(inView);
				if (GpuResourceTracker::IsEnabled())
					CHECK(tracker.GetCounts(GpuResourceType::BindingSet).Created == before);
				gpu.GetDevice().WaitForIdle();
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a culled material keeps its binding set only while it stays in the snapshot and its mirror is current"
			* doctest::test_suite(Test::GpuSuite))
		{
			// M18 (R-MATSET): the set a culled material keeps is no leak. It is released once its material leaves the snapshot,
			// and once the material's mirror is rebuilt for a new version (the set holds the replaced constants and textures),
			// after which the material makes a new set when it returns.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle StayingHandle{ 0x9361 };
			constexpr AssetHandle ReturningHandle{ 0x9362 };
			assets.Publish(StayingHandle, CreateRef<MaterialData>());
			assets.Publish(ReturningHandle, CreateRef<MaterialData>());
			{
				GpuResourceCache cache(device, assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(device, gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(device, **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				const MeshDrawItem staying{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 0.0f, 0.0f)),
					.Mesh = BuiltinAssetHandles::CubeMesh,
					.Materials = { StayingHandle } };
				const MeshDrawItem inView{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f)),
					.Mesh = BuiltinAssetHandles::CubeMesh,
					.Materials = { ReturningHandle } };
				// At z = 50, behind the camera (at z = 5, looking down -Z), where it is culled.
				MeshDrawItem behindCamera = inView;
				behindCamera.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 50.0f));
				const GpuResourceTracker& tracker = device.GetResourceTracker();
				// Renders `meshes` and returns the number of binding sets alive once the render retired.
				const auto render = [&](std::initializer_list<MeshDrawItem> meshes)
				{
					snapshot.Meshes = meshes;
					++snapshot.FrameIndex;
					const Status rendered = Render(device, **renderer, snapshot);
					REQUIRE_MESSAGE(rendered.has_value(), rendered.error().ToString());
					device.WaitForIdle();
					device.RunGarbageCollection();
					return tracker.GetCounts(GpuResourceType::BindingSet).GetLive();
				};
				static_cast<void>(render({ staying, inView }));
				const uint64_t kept = render({ staying, behindCamera });
				// A new version while the material is culled: the kept set holds the old mirror's resources, so it goes.
				MaterialData changed;
				changed.BaseColor = glm::vec4(0.25f, 0.5f, 1.0f, 1.0f);
				assets.Publish(ReturningHandle, CreateRef<MaterialData>(std::move(changed)));
				const uint64_t rebuilt = render({ staying, behindCamera });
				const uint64_t returned = render({ staying, inView });
				const uint64_t culledAgain = render({ staying, behindCamera });
				// The material leaves the snapshot: its set goes with the render after.
				const uint64_t removed = render({ staying });
				if (GpuResourceTracker::IsEnabled())
				{
					CHECK(rebuilt == kept - 1);
					CHECK(returned == kept);
					CHECK(culledAgain == kept);
					CHECK(removed == kept - 1);
				}
			}
			device.RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: the pixel-art colour path leaves texels unchanged at the view's size" * doctest::test_suite(Test::GpuSuite))
		{
			// M18 (C18.1, R-2D-PIXEL; Docs/Decisions/0029-m18-contract.md decision 7) at the identity output mapping (the
			// scale-3 case is in OutputStageTests.cpp): with RenderOutputSettings::PixelArt a Lit view runs the Linear
			// tonemapper at exposure 1 with the sRGB OETF and without the dither, bloom and FXAA, whatever Post says, so the
			// linear value of an 8-bit sRGB texel drawn into SceneColor reaches the output unchanged. An unlit emissive cube on
			// the clear colour gives bloom and FXAA edges to change, and a blue-noise texture gives the tonemapper a dither.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			const auto toLinear = [](int value)
			{
				return static_cast<float>(Test::SrgbToLinear(value / 255.0));
			};
			constexpr AssetHandle EmissiveHandle{ 0x9371 };
			MaterialData emissive;
			emissive.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			emissive.Emissive = glm::vec3(toLinear(30), toLinear(160), toLinear(220));
			assets.Publish(EmissiveHandle, CreateRef<MaterialData>(std::move(emissive)));
			constexpr uint32_t NoiseSize = 64;
			TextureData noise;
			noise.Format = TextureFormat::R8Unorm;
			noise.Width = NoiseSize;
			noise.Height = NoiseSize;
			noise.Mips.push_back({ .Width = NoiseSize, .Height = NoiseSize, .Offset = 0, .Size = NoiseSize * NoiseSize });
			noise.Pixels = Buffer(NoiseSize * NoiseSize);
			for (size_t index = 0; index < noise.Pixels.size(); ++index)
				noise.Pixels[index] = static_cast<std::byte>((index * 37 + index / NoiseSize * 91) % 256);
			assets.Publish(BuiltinAssetHandles::BlueNoiseTexture, CreateRef<TextureData>(std::move(noise)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 48, .Height = 48 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(48, 48, 0.0f);
				snapshot.Lights.clear();
				snapshot.Meshes[0].Materials = { EmissiveHandle };
				snapshot.Environment.FallbackColor = glm::vec3(0.0f);
				snapshot.Camera.ClearColor = glm::vec3(toLinear(200), toLinear(100), toLinear(50));
				snapshot.Post = PostProcessSettings{ .ExposureEV = 2.0f,
					.Tonemap = RenderTonemapper::AgX,
					.SsaoEnabled = true,
					.BloomEnabled = true,
					.BloomIntensity = 1.0f,
					.AntiAliasing = RenderAntiAliasing::Fxaa };
				snapshot.Output.PixelArt = true;
				const Image pixelArt = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				const std::vector<std::string> pixelArtPasses = GetPassNames((*renderer)->GetRenderStats());
				const auto getColor = [](const Image& image, uint32_t x, uint32_t y)
				{
					return std::array<int, 3>{ GetChannel(image, x, y, 0), GetChannel(image, x, y, 1), GetChannel(image, x, y, 2) };
				};
				constexpr std::array<int, 3> Background = { 200, 100, 50 };
				constexpr std::array<int, 3> Emitted = { 30, 160, 220 };
				uint32_t backgroundPixels = 0;
				uint32_t emittedPixels = 0;
				for (uint32_t y = 0; y < pixelArt.Height; ++y)
				{
					for (uint32_t x = 0; x < pixelArt.Width; ++x)
					{
						const std::array<int, 3> color = getColor(pixelArt, x, y);
						backgroundPixels += color == Background ? 1U : 0U;
						emittedPixels += color == Emitted ? 1U : 0U;
					}
				}
				CHECK(emittedPixels > 0);
				CHECK(backgroundPixels > 0);
				CHECK(backgroundPixels + emittedPixels == pixelArt.Width * pixelArt.Height);
				CHECK(std::find(pixelArtPasses.begin(), pixelArtPasses.end(), "Bloom") == pixelArtPasses.end());
				CHECK(std::find(pixelArtPasses.begin(), pixelArtPasses.end(), "FXAA") == pixelArtPasses.end());

				// Without the 2D colour path the same snapshot is exposed, tonemapped, bloomed, anti-aliased and dithered.
				snapshot.Output.PixelArt = false;
				++snapshot.FrameIndex;
				const Image tonemapped = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				const std::vector<std::string> tonemappedPasses = GetPassNames((*renderer)->GetRenderStats());
				CHECK(getColor(tonemapped, 24, 24) != Emitted);
				CHECK(std::find(tonemappedPasses.begin(), tonemappedPasses.end(), "Bloom") != tonemappedPasses.end());
				CHECK(std::find(tonemappedPasses.begin(), tonemappedPasses.end(), "FXAA") != tonemappedPasses.end());
				gpu.GetDevice().WaitForIdle();
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: an emissive map multiplies the emissive factor, which emits alone without a map" * doctest::test_suite(Test::GpuSuite))
		{
			// An empty emissive slot binds Black (§8.4), so the shader takes the factor alone then (MaterialFlagEmissiveMap).
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle TextureHandle{ 0x9341 };
			constexpr AssetHandle UnmappedHandle{ 0x9342 };
			constexpr AssetHandle MappedHandle{ 0x9343 };
			TextureData black;
			black.Format = TextureFormat::RGBA8Srgb;
			black.Width = 1;
			black.Height = 1;
			black.Mips.push_back({ .Width = 1, .Height = 1, .Offset = 0, .Size = 4 });
			black.Pixels = { std::byte{ 0 }, std::byte{ 0 }, std::byte{ 0 }, std::byte{ 255 } };
			assets.Publish(TextureHandle, CreateRef<TextureData>(std::move(black)));
			MaterialData unmapped;
			unmapped.Emissive = glm::vec3(0.0f, 1.0f, 0.0f);
			MaterialData mapped = unmapped;
			mapped.EmissiveMap = TypedAssetHandle<AssetType::Texture>(TextureHandle);
			assets.Publish(UnmappedHandle, CreateRef<MaterialData>(std::move(unmapped)));
			assets.Publish(MappedHandle, CreateRef<MaterialData>(std::move(mapped)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				snapshot.DebugView = RenderDebugView::Emissive;
				snapshot.Meshes.front().Materials = { UnmappedHandle };
				const Image alone = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				snapshot.Meshes.front().Materials = { MappedHandle };
				const Image masked = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
				CHECK(GetChannel(alone, 16, 16, 1) == 255);
				CHECK(GetChannel(masked, 16, 16, 1) == 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		TEST_CASE("SceneRenderer: a normal map tilts the shading normal in the tangent frame the world matrix carries"
			* doctest::test_suite(Test::GpuSuite))
		{
			// §8.5: the map's tangent-space normal 2 * texel - 1, its xy scaled by NormalScale, is expressed in the frame of the
			// transformed vertex: the tangent, the bitangent cross(normal, tangent) times the tangent's sign, and the normal. The
			// cube's +Z face has the tangent +X (Asset/BuiltinMeshes.cpp: every face shows its texture upright seen from
			// outside); the Normals debug view stores the world-space shading normal n as round(255 (0.5 n + 0.5)).
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle NormalMapHandle{ 0x9351 };
			constexpr AssetHandle FullHandle{ 0x9352 };
			constexpr AssetHandle HalfHandle{ 0x9353 };
			constexpr std::array<uint8_t, 3> Texel = { 204, 128, 230 }; // tilted towards +tangent
			TextureData normalMap;
			normalMap.Format = TextureFormat::RGBA8Unorm;
			normalMap.Width = 1;
			normalMap.Height = 1;
			normalMap.Mips.push_back({ .Width = 1, .Height = 1, .Offset = 0, .Size = 4 });
			normalMap.Pixels = { std::byte{ Texel[0] }, std::byte{ Texel[1] }, std::byte{ Texel[2] }, std::byte{ 255 } };
			assets.Publish(NormalMapHandle, CreateRef<TextureData>(std::move(normalMap)));
			MaterialData full;
			full.NormalMap = TypedAssetHandle<AssetType::Texture>(NormalMapHandle);
			MaterialData half = full;
			half.NormalScale = 0.5f;
			assets.Publish(FullHandle, CreateRef<MaterialData>(std::move(full)));
			assets.Publish(HalfHandle, CreateRef<MaterialData>(std::move(half)));

			// The expected encoded normal for the face's world tangent and bitangent (its normal stays +Z) and a NormalScale.
			const glm::dvec3 tangentNormal = glm::dvec3(Texel[0], Texel[1], Texel[2]) / 255.0 * 2.0 - 1.0;
			const auto expected = [&tangentNormal](const glm::dvec3& tangent, const glm::dvec3& bitangent, double scale)
			{
				const glm::dvec3 normal =
					glm::normalize(tangentNormal.x * scale * tangent + tangentNormal.y * scale * bitangent + tangentNormal.z * glm::dvec3(0.0, 0.0, 1.0));
				return glm::ivec3(glm::round((normal * 0.5 + 0.5) * 255.0));
			};
			const auto checkNear = [](const glm::ivec3& actual, const glm::ivec3& wanted)
			{
				INFO("actual (", actual.x, ", ", actual.y, ", ", actual.z, "), expected (", wanted.x, ", ", wanted.y, ", ", wanted.z, ")");
				CHECK(std::abs(actual.x - wanted.x) <= 1);
				CHECK(std::abs(actual.y - wanted.y) <= 1);
				CHECK(std::abs(actual.z - wanted.z) <= 1);
			};
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 1.0f);
				snapshot.DebugView = RenderDebugView::Normals;
				const auto centre = [&](AssetHandle material, const glm::mat4& world)
				{
					snapshot.Meshes.front().Materials = { material };
					snapshot.Meshes.front().World = world;
					const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
					return glm::ivec3(GetChannel(image, 16, 16, 0), GetChannel(image, 16, 16, 1), GetChannel(image, 16, 16, 2));
				};
				// Each render runs outside its CHECK: the helpers REQUIRE a successful render and readback.
				const glm::ivec3 unrotated = centre(FullHandle, glm::mat4(1.0f));
				const glm::ivec3 halfScale = centre(HalfHandle, glm::mat4(1.0f));
				// Rolled a quarter turn about +Z: the +Z face still faces the camera, its tangent is now +Y and its bitangent -X.
				const glm::ivec3 rolled = centre(FullHandle, glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), glm::vec3(0.0f, 0.0f, 1.0f)));
				checkNear(unrotated, expected(glm::dvec3(1.0, 0.0, 0.0), glm::dvec3(0.0, 1.0, 0.0), 1.0));
				checkNear(halfScale, expected(glm::dvec3(1.0, 0.0, 0.0), glm::dvec3(0.0, 1.0, 0.0), 0.5));
				checkNear(rolled, expected(glm::dvec3(0.0, 1.0, 0.0), glm::dvec3(-1.0, 0.0, 0.0), 1.0));
				CHECK(unrotated != halfScale);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// ADR 0067 item 7: an empty normal slot binds FlatNormal, whose (128, 128, 255) glTF's 2 v - 1 decodes to (1/255, 1/255, 1),
		// 0.3 degrees off the surface's normal toward its tangent and bitangent; a material without a normal map of its own
		// shades with the exact (0, 0, 1) instead (MaterialFlagNormalMap). The cube's +Z face (tangent +X, bitangent +Y), lit only
		// by a strong directional light along its plane toward +X and +Y, receives none of it; a material whose own normal map
		// holds the same texel keeps glTF's decode and catches a little of the light (as both did before), and the light tilted
		// 3 degrees into the face lights the map-less one.
		TEST_CASE("SceneRenderer: a surface without a normal map shades with the exact flat normal, so a light in its plane leaves it dark"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			constexpr AssetHandle FlatTexelHandle{ 0x9361 };
			constexpr AssetHandle MapLessHandle{ 0x9362 };
			constexpr AssetHandle MappedHandle{ 0x9363 };
			TextureData flat;
			flat.Format = TextureFormat::RGBA8Unorm;
			flat.Width = 1;
			flat.Height = 1;
			flat.Mips.push_back({ .Width = 1, .Height = 1, .Offset = 0, .Size = 4 });
			flat.Pixels = { std::byte{ 128 }, std::byte{ 128 }, std::byte{ 255 }, std::byte{ 255 } };
			assets.Publish(FlatTexelHandle, CreateRef<TextureData>(std::move(flat)));
			MaterialData mapLess;
			mapLess.Roughness = 1.0f;
			MaterialData mapped = mapLess;
			mapped.NormalMap = TypedAssetHandle<AssetType::Texture>(FlatTexelHandle);
			assets.Publish(MapLessHandle, CreateRef<MaterialData>(std::move(mapLess)));
			assets.Publish(MappedHandle, CreateRef<MaterialData>(std::move(mapped)));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<SceneRenderer>> renderer = SceneRenderer::Create(gpu.GetDevice(), **pipelines, cache, assets, { .Width = 32, .Height = 32 });
				REQUIRE_MESSAGE(renderer.has_value(), renderer.error().ToString());
				RenderSnapshot snapshot = MakeCubeSnapshot(32, 32, 100.0f);
				snapshot.Environment.FallbackColor = glm::vec3(0.0f);
				const auto centre = [&](AssetHandle material, const glm::vec3& direction)
				{
					snapshot.Meshes.front().Materials = { material };
					snapshot.Lights.front().Direction = glm::normalize(direction);
					snapshot.FrameIndex += 1;
					const Image image = RenderToImage(gpu.GetDevice(), **renderer, snapshot);
					return glm::ivec3(GetChannel(image, 16, 16, 0), GetChannel(image, 16, 16, 1), GetChannel(image, 16, 16, 2));
				};
				// Each render runs outside its CHECK: the helpers REQUIRE a successful render and readback.
				const glm::ivec3 inPlane = centre(MapLessHandle, glm::vec3(-1.0f, -1.0f, 0.0f));
				const glm::ivec3 ownMap = centre(MappedHandle, glm::vec3(-1.0f, -1.0f, 0.0f));
				const glm::ivec3 tilted = centre(MapLessHandle, glm::vec3(-1.0f, -1.0f, -0.075f));
				INFO("in its plane (", inPlane.x, ", ", inPlane.y, ", ", inPlane.z, "); its own flat map (", ownMap.x, ", ", ownMap.y, ", ", ownMap.z,
					"); tilted into it (", tilted.x, ", ", tilted.y, ", ", tilted.z, ")");
				CHECK(inPlane == glm::ivec3(0));
				CHECK(ownMap.y > 10);
				CHECK(tilted.y > 10);
			}
			gpu.GetDevice().RunGarbageCollection();
		}
	}

	TEST_SUITE(Test::GpuSuite)
	{
		TEST_CASE("SceneRenderer: directional and spot shadows affect receivers and honor both shadow flags")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			for (const auto projection : { RenderProjection::Perspective, RenderProjection::Orthographic })
				for (const auto type : { RenderLightType::Directional, RenderLightType::Spot })
				{
					CAPTURE(static_cast<uint32_t>(projection));
					CAPTURE(static_cast<uint32_t>(type));
					auto snapshot = fixture.Snapshot(projection);
					snapshot.Environment.FallbackColor = glm::vec3(0);
					snapshot.Meshes[0].World = glm::translate(glm::mat4(1), glm::vec3(0, 0, -5)) * glm::scale(glm::mat4(1), glm::vec3(3, 3, 1));
					snapshot.Meshes[0].CastShadows = false;
					auto blocker = snapshot.Meshes[0];
					blocker.Entity = UUID(40);
					blocker.PickId = 2;
					blocker.CastShadows = true;
					blocker.World = glm::translate(glm::mat4(1), glm::vec3(type == RenderLightType::Directional ? 0.7f : 0.4f, 0, -3))
						* glm::scale(glm::mat4(1), glm::vec3(0.3f));
					snapshot.Meshes.push_back(blocker);
					LightData shadow;
					shadow.Type = type;
					shadow.Position = { 1, 0, 0 };
					shadow.Direction = glm::normalize(type == RenderLightType::Directional ? glm::vec3(-0.35f, 0, -1) : glm::vec3(-1, 0, -5));
					shadow.Intensity = type == RenderLightType::Directional ? 0.5f : 100.0f;
					shadow.CastShadows = true;
					shadow.ShadowDistance = 10;
					shadow.CascadeCount = 1;
					shadow.DepthBias = shadow.NormalBias = 0;
					shadow.LightAngle = 0;
					shadow.SourceRadius = 0;
					shadow.Entity = UUID(22);
					LightData culled;
					culled.Intensity = 0;
					// The shadowed light's snapshot index differs from its uploaded index.
					snapshot.Lights = { culled, shadow };
					const auto shaded = fixture.Render(snapshot);
					snapshot.Meshes[0].ReceiveShadows = false;
					const auto unreceived = fixture.Render(snapshot);
					snapshot.Meshes[0].ReceiveShadows = true;
					snapshot.Meshes[1].CastShadows = false;
					const auto uncast = fixture.Render(snapshot);
					const int dark = Test::SceneRendererIntegrationFixture::Channel(shaded, 32, 32);
					const int lit = Test::SceneRendererIntegrationFixture::Channel(unreceived, 32, 32);
					CAPTURE(dark);
					CAPTURE(lit);
					CHECK(lit > dark + 20);
					CHECK(std::abs(lit - Test::SceneRendererIntegrationFixture::Channel(uncast, 32, 32)) <= 1);
					const auto stats = fixture.Renderer().GetRenderStats();
					CHECK(stats.ShadowDraws == 0);
				}
		}

		TEST_CASE("SceneRenderer: GTAO shades only indirect light and data views show the final occlusion")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 67, 49);
			MaterialData grey;
			grey.BaseColor = glm::vec4(0.3f, 0.3f, 0.3f, 1.0f); // White's multibounce compensation can remove diffuse darkening.
			fixture.Assets().Publish(UUID(8911), CreateRef<MaterialData>(grey));
			for (const auto projection : { RenderProjection::Perspective, RenderProjection::Orthographic })
			{
				auto snapshot = fixture.Snapshot(projection);
				snapshot.Meshes[0].World = glm::translate(glm::mat4(1), glm::vec3(0, 0, -3)) * glm::scale(glm::mat4(1), glm::vec3(2));
				auto raised = snapshot.Meshes[0];
				raised.Entity = UUID(40);
				raised.World = glm::translate(glm::mat4(1), glm::vec3(0.4f, 0, -2.8f)) * glm::scale(glm::mat4(1), glm::vec3(0.35f));
				snapshot.Meshes.push_back(raised);
				snapshot.DebugView = RenderDebugView::AO;
				snapshot.Post.ExposureEV = 8;
				snapshot.Post.SsaoIntensity = 4; // Make the low-contrast orthographic contact exceed RGBA8 quantization after multibounce.
				const auto disabled = fixture.Render(snapshot);
				for (size_t pixel = 0; pixel < disabled.Pixels.size(); pixel += 4)
					CHECK(disabled.Pixels[pixel] == std::byte{ 255 });
				for (const auto quality : { RenderSsaoQuality::Low, RenderSsaoQuality::Medium, RenderSsaoQuality::High })
				{
					snapshot.Post.SsaoQuality = quality;
					snapshot.Post.SsaoEnabled = true;
					snapshot.Quality.SsaoHalfResolution = quality == RenderSsaoQuality::High;
					const auto enabled = fixture.Render(snapshot);
					int darkest = 255;
					for (size_t pixel = 0; pixel < enabled.Pixels.size(); pixel += 4)
					{
						darkest = std::min(darkest, std::to_integer<int>(enabled.Pixels[pixel]));
						CHECK(enabled.Pixels[pixel] == enabled.Pixels[pixel + 1]);
						CHECK(enabled.Pixels[pixel] == enabled.Pixels[pixel + 2]);
					}
					CHECK(darkest < 245);
					const auto stats = fixture.Renderer().GetRenderStats();
					REQUIRE(Test::SceneRendererIntegrationFixture::FindPass(stats, "GTAO") != nullptr);
				}
				snapshot.DebugView = RenderDebugView::Lit;
				snapshot.Post.ExposureEV = 0;
				const auto occludedAmbient = fixture.Render(snapshot);
				snapshot.Post.SsaoEnabled = false;
				const auto ambient = fixture.Render(snapshot);
				size_t darker = 0;
				int maximumDifference = 0;
				for (size_t pixel = 0; pixel < ambient.Pixels.size(); pixel += 4)
				{
					maximumDifference = std::max(maximumDifference, std::to_integer<int>(ambient.Pixels[pixel]) - std::to_integer<int>(occludedAmbient.Pixels[pixel]));
					if (std::to_integer<int>(occludedAmbient.Pixels[pixel]) + 1 < std::to_integer<int>(ambient.Pixels[pixel]))
						++darker;
				}
				CAPTURE(static_cast<uint32_t>(projection));
				CAPTURE(maximumDifference);
				CAPTURE(GetRed(ambient, 33, 24));
				CAPTURE(GetRed(occludedAmbient, 33, 24));
				CHECK(darker > 10);
				snapshot.Environment.FallbackColor = glm::vec3(0);
				snapshot.Lights = { LightData{} };
				const auto direct = fixture.Render(snapshot);
				snapshot.Post.SsaoEnabled = true;
				const auto directWithAo = fixture.Render(snapshot);
				CHECK(direct.Pixels == directWithAo.Pixels);
			}
		}

		TEST_CASE("SceneRenderer: capture keeps the snapshot projection at a different target aspect")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			MaterialData flat;
			flat.NormalScale = 0.0f; // Remove the normal-map texel's byte-quantization tilt from the flat-plane AO oracle.
			fixture.Assets().Publish(UUID(8911), CreateRef<MaterialData>(flat));
			auto capture = ViewportCapture::CreateForScenes(gpu.GetDevice(), fixture.Pipelines(), fixture.Cache(), fixture.Assets());
			REQUIRE(capture);
			for (const auto projection : { RenderProjection::Perspective, RenderProjection::Orthographic })
			{
				auto snapshot = fixture.Snapshot(projection);
				snapshot.DebugView = RenderDebugView::Albedo;
				const auto originalProjection = snapshot.Camera.Projection;
				const auto image = (*capture)->Capture({ .Width = 32, .Height = 16 }, snapshot);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				CHECK(image->Width == 32);
				CHECK(image->Height == 16);
				// The square projection covers this pixel. Rebuilding it for a 2:1 target would expose the black background.
				CHECK(Test::SceneRendererIntegrationFixture::Channel(*image, 8, 8) == 255);
				CHECK(Test::SceneRendererIntegrationFixture::Channel(*image, 0, 8) == 0);
				CHECK(snapshot.Camera.Projection == originalProjection);
				CHECK(snapshot.Camera.ViewportWidth == 64);
				CHECK(snapshot.Camera.ViewportHeight == 64);
				CHECK(snapshot.FrameIndex == 17);

				// GTAO targets use the actual capture dimensions even while the projection retains its original aspect.
				snapshot.DebugView = RenderDebugView::AO;
				snapshot.Post.SsaoEnabled = true;
				const auto ao = (*capture)->Capture({ .Width = 31, .Height = 17 }, snapshot);
				REQUIRE_MESSAGE(ao.has_value(), ao.error().ToString());
				CHECK(ao->Width == 31);
				CHECK(ao->Height == 17);
				for (size_t pixel = 0; pixel < ao->Pixels.size(); pixel += 4)
					CHECK(ao->Pixels[pixel] == std::byte{ 255 }); // Isolated flat surface and background are unoccluded.
			}
		}

		TEST_CASE("SceneRenderer: cascade view emits exact primaries and blends without color transforms")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			auto snapshot = fixture.Snapshot();
			snapshot.DebugView = RenderDebugView::ShadowCascades;
			snapshot.Post.ExposureEV = 9;
			snapshot.Post.BloomEnabled = true;
			snapshot.Post.AntiAliasing = RenderAntiAliasing::Fxaa;
			LightData light;
			light.CastShadows = true;
			light.CascadeCount = 2;
			light.CascadeSplitLambda = 0;
			light.ShadowDistance = 10;
			snapshot.Lights = { light };
			// Splits 0.1, 5.05 and 10: cascade 0 blends into cascade 1 over [4.555, 5.05], and the shadows fade out over the last
			// tenth of the shadow distance, [9, 10], so 9.7525 keeps a weight of 0.2475 (M9-F04).
			for (const auto& [distance, expected] : std::array<std::pair<float, glm::ivec3>, 5>{ { { 3.0f, { 255, 0, 0 } }, { 7.0f, { 0, 255, 0 } }, { 4.8025f, { 128, 128, 0 } }, { 9.7525f, { 0, 63, 0 } }, { 11.0f, { 0, 0, 0 } } } })
			{
				CAPTURE(distance);
				snapshot.Meshes[0].World[3].z = -distance;
				const auto image = fixture.Render(snapshot);
				for (size_t channel = 0; channel < 3; ++channel)
					CHECK(std::abs(Test::SceneRendererIntegrationFixture::Channel(image, 32, 32, channel) - expected[static_cast<glm::length_t>(channel)]) <= 1);
				CHECK(Test::SceneRendererIntegrationFixture::Channel(image, 0, 0) == 0);
			}
			snapshot.Lights[0].CastShadows = false;
			snapshot.Meshes[0].World[3].z = -3;
			CHECK(Test::SceneRendererIntegrationFixture::Channel(fixture.Render(snapshot), 32, 32) == 0);
		}

		// M23 (R-CLC, Docs/Decisions/0034-m23-contract.md decision 5): the LightCount data view colours each surface pixel by
		// the lights its cluster holds, in GetLightCountDebugColor's palette. A directional light is in every cluster and three
		// point lights 1 m in front of the wall's left end reach only the left tile's; without the clusters every pixel counts
		// the whole list. The background stays black.
		TEST_CASE("SceneRenderer: the LightCount view shows the lights of each pixel's cluster")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 256, 64);
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.DebugView = RenderDebugView::LightCount;
			// A wall 12 m wide and 3 m away fills the view's width but its first and last 15 pixels (4 tiles of 64 pixels).
			snapshot.Meshes[0].World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -3.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(6.0f, 1.0f, 1.0f));
			snapshot.Lights = { { .Type = RenderLightType::Directional, .Entity = UUID(30) } };
			for (uint64_t index = 0; index < 3; ++index)
				snapshot.Lights.push_back({ .Type = RenderLightType::Point, .Position = glm::vec3(-5.5f, 0.0f, -2.5f), .Range = 1.0f, .Entity = UUID(31 + index) });
			const auto colour = [](const Image& image, uint32_t x, uint32_t y)
			{
				return glm::ivec3(Test::SceneRendererIntegrationFixture::Channel(image, x, y, 0), Test::SceneRendererIntegrationFixture::Channel(image, x, y, 1),
					Test::SceneRendererIntegrationFixture::Channel(image, x, y, 2));
			};
			const auto expected = [](uint32_t count)
			{
				return glm::ivec3(glm::round(GetLightCountDebugColor(count) * 255.0f));
			};
			const Image clustered = fixture.Render(snapshot);
			CHECK(Test::SceneRendererIntegrationFixture::FindPass(fixture.Renderer().GetRenderStats(), "LightClusters") != nullptr);
			CHECK(colour(clustered, 32, 32) == expected(4));
			CHECK(colour(clustered, 224, 32) == expected(1));
			CHECK(colour(clustered, 2, 2) == expected(0));

			snapshot.Quality.ClusteredLights = false;
			++snapshot.FrameIndex;
			const Image bruteForce = fixture.Render(snapshot);
			CHECK(Test::SceneRendererIntegrationFixture::FindPass(fixture.Renderer().GetRenderStats(), "LightClusters") == nullptr);
			CHECK(colour(bruteForce, 32, 32) == expected(4));
			CHECK(colour(bruteForce, 224, 32) == expected(4));
			CHECK(colour(bruteForce, 2, 2) == expected(0));

			// With the directional light alone every cluster would hold the whole list: no pass, and one light everywhere.
			snapshot.Quality.ClusteredLights = true;
			snapshot.Lights.resize(1);
			++snapshot.FrameIndex;
			const Image directional = fixture.Render(snapshot);
			CHECK(Test::SceneRendererIntegrationFixture::FindPass(fixture.Renderer().GetRenderStats(), "LightClusters") == nullptr);
			CHECK(colour(directional, 32, 32) == expected(1));
			CHECK(colour(directional, 224, 32) == expected(1));
		}

		TEST_CASE("SceneRenderer: submitted picking owns the exact table despite culled draws and later mutations")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			auto snapshot = fixture.Snapshot();
			snapshot.Flags = RenderViewFlags::Picking;
			auto center = snapshot.Meshes[0];
			center.Entity = UUID(40);
			center.PickId = 2;
			snapshot.Meshes[0].World[3].x = 100;
			snapshot.Meshes.push_back(center);
			fixture.Submit(snapshot);
			snapshot.PickTable = { UUID(11), UUID(12) };
			PickRequest request{ .X = 32, .Y = 32, .FrameIndex = snapshot.FrameIndex, .SceneRevision = snapshot.SceneRevision, .Sequence = 5, .ViewGeneration = fixture.Renderer().GetViewGeneration() };
			auto ticket = fixture.Renderer().RequestPick(request);
			REQUIRE(ticket);
			gpu.GetDevice().WaitForIdle();
			const auto early = fixture.Renderer().PollPick(*ticket, snapshot.FrameIndex + 1);
			REQUIRE(early);
			CHECK_FALSE(early->has_value());
			const auto ready = fixture.Renderer().PollPick(*ticket, snapshot.FrameIndex + 2);
			REQUIRE(ready);
			REQUIRE(ready->has_value());
			CHECK((**ready).Entity == UUID(40));
			CHECK((**ready).PickId == 2);
			CHECK((**ready).Sequence == 5);
			CHECK((**ready).SceneRevision == 41);
			// A non-picking render cannot advertise or accept the previous ID image.
			snapshot.Flags = RenderViewFlags::None;
			++snapshot.FrameIndex;
			fixture.Submit(snapshot);
			CHECK(fixture.Renderer().GetEntityIdTexture() == nullptr);
			const auto unavailable = fixture.Renderer().RequestPick(request);
			REQUIRE_FALSE(unavailable);
			CHECK(unavailable.error().GetCode() == ErrorCode::InvalidState);
		}
	}

	TEST_SUITE(Test::GpuSuite)
	{
		TEST_CASE("SceneRenderer: an out-of-range debug view is an invalid argument")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.DebugView = static_cast<RenderDebugView>(RenderDebugViewCount);
			auto list = gpu.GetDevice().CreateCommandList();
			REQUIRE(list);
			(*list)->open();
			const Status rendered = fixture.Renderer().Render(**list, snapshot);
			(*list)->close();
			fixture.Renderer().OnSubmitted(snapshot.FrameIndex, gpu.GetDevice().ExecuteCommandList(**list));
			REQUIRE_FALSE(rendered.has_value());
			CHECK(rendered.error().GetCode() == ErrorCode::InvalidArgument);
		}

		TEST_CASE("SceneRenderer: transparent surfaces ignore the GTAO of the opaque surface behind them")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			// An inner corner (a wall at z = -4 meeting a floor at y = -1) lit only by the constant ambient (indirect light),
			// with an opaque-looking Blend quad (alpha 1, red) 0.5 m in front of the corner: its colour is its own shading only.
			MaterialData glass;
			glass.AlphaMode = AlphaMode::Blend;
			glass.BaseColor = glm::vec4(1.0f, 0.25f, 0.25f, 1.0f);
			const AssetHandle glassMaterial{ 8912 };
			fixture.Assets().Publish(glassMaterial, CreateRef<MaterialData>(glass));
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Environment.FallbackColor = glm::vec3(0.5f);
			snapshot.Post.SsaoIntensity = 4.0f;
			snapshot.Meshes[0].World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -4.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(3.0f, 3.0f, 1.0f));
			MeshDrawItem floor = snapshot.Meshes[0];
			floor.Entity = UUID(40);
			floor.PickId = 2;
			floor.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, -2.5f)) * glm::rotate(glm::mat4(1.0f), -glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(3.0f, 1.5f, 1.0f));
			snapshot.Meshes.push_back(floor);
			MeshDrawItem pane = snapshot.Meshes[0];
			pane.Entity = UUID(700);
			pane.PickId = 3;
			pane.Materials = { glassMaterial };
			pane.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.875f, -3.5f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.6f, 0.3f, 1.0f));
			snapshot.Post.SsaoEnabled = false;
			const Image cornerOff = fixture.Render(snapshot);
			snapshot.Post.SsaoEnabled = true;
			const Image cornerOn = fixture.Render(snapshot);
			snapshot.Meshes.push_back(pane);
			const Image paneOn = fixture.Render(snapshot);
			snapshot.Post.SsaoEnabled = false;
			const Image paneOff = fixture.Render(snapshot);
			size_t covered = 0;
			size_t occludedBehind = 0;
			for (size_t pixel = 0; pixel < paneOff.Pixels.size(); pixel += 4)
			{
				// The pane's pixels: red now where the white corner was.
				if (paneOff.Pixels[pixel + 1] == cornerOff.Pixels[pixel + 1])
					continue;
				++covered;
				if (std::to_integer<int>(cornerOn.Pixels[pixel]) + 2 < std::to_integer<int>(cornerOff.Pixels[pixel]))
					++occludedBehind;
				for (size_t channel = 0; channel < 3; ++channel)
					CHECK(paneOn.Pixels[pixel + channel] == paneOff.Pixels[pixel + channel]);
			}
			CHECK(covered > 50);
			CHECK(occludedBehind > 10); // GTAO darkens the corner behind the pane, which must not reach the pane's own shading
		}

		TEST_CASE("SceneRenderer: a caster outside the camera frustum still shadows a visible receiver")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			// The blocker is behind the camera (z = +2), outside every frustum plane, on the light ray of the receiver's centre.
			RenderSnapshot snapshot = MakeShadowScene(fixture, glm::vec3(0.0f, 0.0f, 2.0f), 0.5f);
			snapshot.Lights = { MakeShadowingSun(0.5f) };
			const Image shadowed = fixture.Render(snapshot);
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.VisibleMeshes == 1);
			const RenderPassStats* shadows = Test::SceneRendererIntegrationFixture::FindPass(stats, "DirectionalShadows");
			REQUIRE(shadows != nullptr);
			CHECK(shadows->DrawCalls == 1);
			snapshot.Meshes[1].CastShadows = false;
			const Image lit = fixture.Render(snapshot);
			CAPTURE(Test::SceneRendererIntegrationFixture::Channel(shadowed, 32, 32));
			CAPTURE(Test::SceneRendererIntegrationFixture::Channel(lit, 32, 32));
			CHECK(Test::SceneRendererIntegrationFixture::Channel(lit, 32, 32) > Test::SceneRendererIntegrationFixture::Channel(shadowed, 32, 32) + 100);
			CHECK(std::abs(Test::SceneRendererIntegrationFixture::Channel(lit, 2, 2) - Test::SceneRendererIntegrationFixture::Channel(shadowed, 2, 2)) <= 1);
		}

		TEST_CASE("SceneRenderer: a light the shadow planners reject stays lit and leaves the others their shadows")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			Test::ExpectLog warning(LogLevel::Warn, "cannot be shadowed");
			// The blocker at x = 1 throws its shadow along the slanted light onto the receiver's centre (x = 0 at z = -5).
			RenderSnapshot snapshot = MakeShadowScene(fixture, glm::vec3(1.0f, 0.0f, -3.0f), 0.3f);
			const glm::vec3 slanted = glm::normalize(glm::vec3(-0.5f, 0.0f, -1.0f));
			// Schema-valid data the cascade planner rejects: a ShadowDistance within the camera's near plane (0.1).
			LightData rejected = MakeShadowingSun(0.25f);
			rejected.Direction = slanted;
			rejected.ShadowDistance = 0.05f;
			rejected.Entity = UUID(21);
			LightData valid = MakeShadowingSun(0.5f);
			valid.Direction = slanted;
			snapshot.Lights = { rejected, valid };
			const Image shadowed = fixture.Render(snapshot);
			++snapshot.FrameIndex;
			const Image again = fixture.Render(snapshot);
			CHECK(again.Pixels == shadowed.Pixels);
			CHECK(warning.GetMatchCount() == 1);
			snapshot.Meshes[1].CastShadows = false;
			const Image uncast = fixture.Render(snapshot);
			const int dark = Test::SceneRendererIntegrationFixture::Channel(shadowed, 32, 32);
			CAPTURE(dark);
			CHECK(dark > 20); // the rejected light still lights the receiver, unshadowed
			CHECK(Test::SceneRendererIntegrationFixture::Channel(uncast, 32, 32) > dark + 20);

			// A spot whose cone the atlas cannot project (Inner > Outer) is left unshadowed; the valid spot keeps its tile. The
			// valid spot sits on the line from the receiver's centre through the blocker.
			LightData invalid = MakeShadowingSpot(glm::vec3(-2.0f, 0.0f, 0.0f), 4.0f, UUID(31));
			invalid.InnerConeAngle = 40.0f;
			invalid.OuterConeAngle = 30.0f;
			LightData spot = MakeShadowingSpot(glm::vec3(2.5f, 0.0f, 0.0f), 40.0f, UUID(32));
			spot.Direction = glm::normalize(glm::vec3(-2.5f, 0.0f, -5.0f));
			spot.Range = 8.0f;
			snapshot.Lights = { invalid, spot };
			snapshot.Meshes[1].CastShadows = true;
			const Image spotShadowed = fixture.Render(snapshot);
			CHECK(fixture.Renderer().GetRenderStats().ShadowedSpotLights == 1);
			snapshot.Meshes[1].CastShadows = false;
			const Image spotUncast = fixture.Render(snapshot);
			CHECK(Test::SceneRendererIntegrationFixture::Channel(spotUncast, 32, 32) > Test::SceneRendererIntegrationFixture::Channel(spotShadowed, 32, 32) + 20);
		}

		TEST_CASE("SceneRenderer: more visible shadowed spots than the budget warn once and stay lit")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			RenderSnapshot snapshot = MakeShadowScene(fixture, glm::vec3(0.0f, 0.0f, -3.0f), 0.1f);
			// Eight bright spots on the left half and a ninth, the least important, on the right: it loses its shadow only.
			for (uint32_t index = 0; index < MaxSpotShadowLights; ++index)
				snapshot.Lights.push_back(MakeShadowingSpot(glm::vec3(-1.5f, -0.6f + 0.15f * static_cast<float>(index), 0.0f), 40.0f, UUID(100 + index)));
			snapshot.Lights.push_back(MakeShadowingSpot(glm::vec3(1.5f, 0.0f, 0.0f), 4.0f, UUID(200)));
			Test::ExpectLog warning(LogLevel::Warn, std::string(RenderSpotShadowBudgetCode));
			const Image first = fixture.Render(snapshot);
			++snapshot.FrameIndex;
			const Image second = fixture.Render(snapshot);
			CHECK(warning.GetMatchCount() == 1);
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.ShadowedSpotLights == MaxSpotShadowLights);
			CHECK(stats.DroppedSpotShadows == 1);
			CHECK(fixture.Renderer().GetLastStats().Lights == MaxSpotShadowLights + 1);
			// The dropped spot still lights its receiver (x = 1.5 at z = -5 is pixel 32 + 1.5 / (5 tan 30) * 32 = 48.6).
			CHECK(Test::SceneRendererIntegrationFixture::Channel(second, 49, 32) > 20);
			CHECK(second.Pixels == first.Pixels);
		}

		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 2): sixteen shadowed point lights (the four most important at
		// full face size, twelve at half) and sixteen shadowed spot lights (the atlas's sixteen tiles) each cast their shadow of
		// one blocker: turning any one light's CastShadows off changes the image, whichever tier, layer or tile it held.
		TEST_CASE("SceneRenderer: each of sixteen shadowed point lights and sixteen shadowed spot lights casts its shadow")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			const glm::vec3 blocker(0.0f, 0.0f, -3.5f);
			for (const RenderLightType type : { RenderLightType::Point, RenderLightType::Spot })
			{
				CAPTURE(type == RenderLightType::Point);
				RenderSnapshot snapshot = MakeShadowScene(fixture, blocker, 0.4f);
				for (uint32_t index = 0; index < 16; ++index)
				{
					const glm::vec3 position(-1.2f + 0.8f * static_cast<float>(index % 4), -1.2f + 0.8f * static_cast<float>(index / 4), -2.0f);
					LightData light = MakeShadowingSpot(position, 0.3f - 0.005f * static_cast<float>(index), UUID(100 + index));
					light.Direction = glm::normalize(blocker - position);
					if (type == RenderLightType::Point)
					{
						light.Type = RenderLightType::Point;
						light.Intensity = 0.15f - 0.002f * static_cast<float>(index);
					}
					snapshot.Lights.push_back(light);
				}
				const Image all = fixture.Render(snapshot);
				const RenderStats stats = fixture.Renderer().GetRenderStats();
				CHECK((type == RenderLightType::Point ? stats.ShadowedPointLights : stats.ShadowedSpotLights) == 16);
				CHECK((type == RenderLightType::Point ? stats.DroppedPointShadows : stats.DroppedSpotShadows) == 0);
				for (uint32_t index = 0; index < 16; ++index)
				{
					CAPTURE(index);
					RenderSnapshot unshadowed = snapshot;
					unshadowed.Lights[index].CastShadows = false;
					CHECK(fixture.Render(unshadowed).Pixels != all.Pixels);
				}
				CHECK(fixture.Render(snapshot).Pixels == all.Pixels);
			}
		}

		TEST_CASE("SceneRenderer: steady-state shadowed renders create no GPU objects")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			RenderSnapshot snapshot = MakeShadowScene(fixture, glm::vec3(0.0f, 0.0f, -3.0f), 0.3f);
			LightData sun = MakeShadowingSun(0.5f);
			sun.CascadeCount = 4;
			snapshot.Lights = { sun, MakeShadowingSpot(glm::vec3(0.5f, 0.0f, 0.0f), 20.0f, UUID(31)), MakeShadowingSpot(glm::vec3(-0.5f, 0.0f, 0.0f), 20.0f, UUID(32)) };
			for (uint32_t frame = 0; frame < 2; ++frame, ++snapshot.FrameIndex)
				fixture.Submit(snapshot);
			const GpuResourceTracker& tracker = gpu.GetDevice().GetResourceTracker();
			const auto created = [&tracker]()
			{
				return std::array<uint64_t, 3>{ tracker.GetCounts(GpuResourceType::GpuBuffer).Created,
					tracker.GetCounts(GpuResourceType::BindingSet).Created, tracker.GetCounts(GpuResourceType::Framebuffer).Created };
			};
			const std::array<uint64_t, 3> before = created();
			for (uint32_t frame = 0; frame < 3; ++frame, ++snapshot.FrameIndex)
				fixture.Submit(snapshot);
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.ShadowedSpotLights == 2);
			REQUIRE(Test::SceneRendererIntegrationFixture::FindPass(stats, "DirectionalShadows") != nullptr);
			if (GpuResourceTracker::IsEnabled())
				CHECK(created() == before);
		}

		TEST_CASE("SceneRenderer: statistics list the enabled passes in the fixed pass order")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Post.SsaoEnabled = true;
			snapshot.Post.BloomEnabled = true;
			snapshot.Post.AntiAliasing = RenderAntiAliasing::Fxaa;
			snapshot.Flags = RenderViewFlags::EditorOverlays | RenderViewFlags::Selection;
			snapshot.SelectedEntities = { UUID(900) };
			snapshot.DebugDraw.AddLine({ -1, 0, -2 }, { 1, 0, -2 }, { 1, 0, 0, 1 });
			fixture.Submit(snapshot);
			CHECK(GetPassNames(fixture.Renderer().GetRenderStats())
				== std::vector<std::string>{ "Prepare", "DepthNormal", "DepthPyramid", "GTAO", "GTAODenoiseHorizontal", "GTAODenoiseVertical",
					"ForwardOpaque", "Bloom", "Tonemap", "FXAA", "SelectionMask", "SelectionDilateHorizontal", "SelectionDilateVertical",
					"SelectionComposite", "Overlays" });
			// Wireframe is recorded before the selection composite (so the selected edge stays visible) but is listed after it.
			snapshot.Flags |= RenderViewFlags::Wireframe;
			++snapshot.FrameIndex;
			fixture.Submit(snapshot);
			CHECK(GetPassNames(fixture.Renderer().GetRenderStats())
				== std::vector<std::string>{ "Prepare", "DepthNormal", "Tonemap", "SelectionMask", "SelectionDilateHorizontal", "SelectionDilateVertical",
					"SelectionComposite", "Wireframe", "Overlays" });
		}

		TEST_CASE("SceneRenderer: statistics report the quality settings the frame rendered with")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			RenderSnapshot snapshot = fixture.Snapshot();
			CHECK(fixture.Renderer().GetRenderStats().ShadowMapSize == 0);
			fixture.Submit(snapshot);
			CHECK(fixture.Renderer().GetRenderStats().ShadowMapSize == snapshot.Quality.ShadowMapSize);
			CHECK(fixture.Renderer().GetRenderStats().SsaoHalfResolution == snapshot.Quality.SsaoHalfResolution);
			snapshot.Quality = { .ShadowMapSize = snapshot.Quality.ShadowMapSize == 512 ? 1024u : 512u, .SsaoHalfResolution = !snapshot.Quality.SsaoHalfResolution };
			++snapshot.FrameIndex;
			fixture.Submit(snapshot);
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.ShadowMapSize == snapshot.Quality.ShadowMapSize);
			CHECK(stats.SsaoHalfResolution == snapshot.Quality.SsaoHalfResolution);
		}

		TEST_CASE("SceneRenderer: more than 2000 native allocations warn once per renderer")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Test::SceneRendererIntegrationFixture fixture(gpu);
			RenderSnapshot snapshot = fixture.Snapshot();
			Test::ExpectLog warning(LogLevel::Warn, "native memory allocations");
			fixture.Submit(snapshot);
			REQUIRE(device.GetMemoryAllocationCount() < 1900);
			// Vulkan guarantees maxMemoryAllocationCount >= 4096, so 2,040 allocations are always possible.
			REQUIRE(device.GetInfo().MaxMemoryAllocationCount >= 4096);
			std::vector<nvrhi::BufferHandle> buffers;
			const auto allocateUntil = [&device, &buffers](uint32_t count)
			{
				nvrhi::BufferDesc desc;
				desc.byteSize = 256;
				desc.isConstantBuffer = true;
				desc.initialState = nvrhi::ResourceStates::ConstantBuffer;
				desc.keepInitialState = true;
				desc.debugName = "AllocationWarningTest";
				while (device.GetMemoryAllocationCount() < count)
				{
					auto buffer = device.CreateBuffer(desc);
					REQUIRE(buffer);
					buffers.push_back(*buffer);
				}
			};
			// Below the threshold, with room for the render's own transient allocations: no warning.
			allocateUntil(1980);
			++snapshot.FrameIndex;
			fixture.Submit(snapshot);
			CHECK(fixture.Renderer().GetRenderStats().MemoryAllocationCount <= 2000);
			CHECK(warning.GetMatchCount() == 0);
			// Above it: one warning, latched for the renderer's later renders.
			allocateUntil(2020);
			for (uint32_t frame = 0; frame < 2; ++frame)
			{
				++snapshot.FrameIndex;
				fixture.Submit(snapshot);
				CHECK(fixture.Renderer().GetRenderStats().MemoryAllocationCount > 2000);
				CHECK(warning.GetMatchCount() == 1);
			}
			buffers.clear();
			device.WaitForIdle();
		}

		TEST_CASE("SceneRenderer: scene game and capture views keep independent extents picks and timing frames")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 48);
			auto game = SceneRenderer::Create(gpu.GetDevice(), fixture.Pipelines(), fixture.Cache(), fixture.Assets(), { 23, 11 });
			REQUIRE(game);
			auto scene = fixture.Snapshot();
			scene.Flags = RenderViewFlags::Picking;
			scene.Post.SsaoEnabled = true;
			auto gameSnapshot = scene;
			gameSnapshot.FrameIndex = 900;
			gameSnapshot.SceneRevision = 72;
			gameSnapshot.Meshes[0].Entity = UUID(777);
			gameSnapshot.PickTable = { UUID(777) };
			for (uint32_t frame = 0; frame <= gpu.GetDevice().GetFramesInFlight(); ++frame)
			{
				scene.FrameIndex = 31 + frame;
				gameSnapshot.FrameIndex = 900 + frame;
				fixture.Submit(scene);
				auto list = gpu.GetDevice().CreateCommandList();
				REQUIRE(list);
				(*list)->open();
				const auto rendered = (*game)->Render(**list, gameSnapshot);
				(*list)->close();
				(*game)->OnSubmitted(gameSnapshot.FrameIndex, gpu.GetDevice().ExecuteCommandList(**list));
				REQUIRE_MESSAGE(rendered.has_value(), rendered.error().ToString());
				gpu.GetDevice().WaitForIdle();
			}
			const auto sceneStats = fixture.Renderer().GetRenderStats();
			const auto gameStats = (*game)->GetRenderStats();
			CHECK(sceneStats.Width == 64);
			CHECK(sceneStats.Height == 48);
			CHECK(gameStats.Width == 23);
			CHECK(gameStats.Height == 11);
			CHECK(sceneStats.GpuFrameIndex == 31);
			CHECK(gameStats.GpuFrameIndex == 900);
			CHECK(sceneStats.GpuAvailable);
			CHECK(gameStats.GpuAvailable);
			CHECK(sceneStats.MemoryAllocationCount > 0);
			CHECK(gameStats.MemoryAllocationCount > 0);
			CHECK(fixture.Renderer().GetEntityIdTexture() != (*game)->GetEntityIdTexture());
			auto sceneTicket = fixture.Renderer().RequestPick({ .X = 32, .Y = 24, .FrameIndex = scene.FrameIndex, .SceneRevision = scene.SceneRevision, .ViewGeneration = fixture.Renderer().GetViewGeneration() });
			auto gameTicket = (*game)->RequestPick({ .X = 11, .Y = 5, .FrameIndex = gameSnapshot.FrameIndex, .SceneRevision = gameSnapshot.SceneRevision, .ViewGeneration = (*game)->GetViewGeneration() });
			REQUIRE(sceneTicket);
			REQUIRE(gameTicket);
			gpu.GetDevice().WaitForIdle();
			auto scenePick = fixture.Renderer().PollPick(*sceneTicket, scene.FrameIndex + 2);
			auto gamePick = (*game)->PollPick(*gameTicket, gameSnapshot.FrameIndex + 2);
			REQUIRE(scenePick);
			REQUIRE(scenePick->has_value());
			REQUIRE(gamePick);
			REQUIRE(gamePick->has_value());
			CHECK((**scenePick).Entity == UUID(900));
			CHECK((**gamePick).Entity == UUID(777));
			const auto oldGameGeneration = (*game)->GetViewGeneration();
			REQUIRE(fixture.Renderer().Resize(31, 17));
			CHECK((*game)->GetViewGeneration() == oldGameGeneration);
			CHECK((*game)->GetRenderStats().FrameIndex == gameStats.FrameIndex);
			gpu.GetDevice().WaitForIdle();
		}

		TEST_CASE("SceneRenderer: selection and icon composites respect the editor gate and data view precedence")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			auto snapshot = fixture.Snapshot();
			const auto clean = fixture.Render(snapshot);
			snapshot.SelectedEntities = { UUID(900) };
			snapshot.Flags = RenderViewFlags::Selection | RenderViewFlags::Icons;
			snapshot.Icons = { { .Position = { 0, 0, -2 }, .Color = { 1, 0, 0, 1 }, .Size = 20 } };
			CHECK(fixture.Render(snapshot).Pixels == clean.Pixels);
			snapshot.Flags |= RenderViewFlags::EditorOverlays;
			const auto decorated = fixture.Render(snapshot);
			size_t changed = 0;
			for (size_t pixel = 0; pixel < clean.Pixels.size(); pixel += 4)
				if (clean.Pixels[pixel] != decorated.Pixels[pixel] || clean.Pixels[pixel + 1] != decorated.Pixels[pixel + 1])
					++changed;
			CHECK(changed > 100);
			const auto stats = fixture.Renderer().GetRenderStats();
			const auto* composite = Test::SceneRendererIntegrationFixture::FindPass(stats, "SelectionComposite");
			REQUIRE(composite != nullptr);
			CHECK(composite->DrawCalls == 0);
			CHECK(composite->Dispatches == 1);
			REQUIRE(Test::SceneRendererIntegrationFixture::FindPass(stats, "Overlays") != nullptr);
			snapshot.DebugView = RenderDebugView::AO;
			const auto data = fixture.Render(snapshot);
			for (size_t pixel = 0; pixel < data.Pixels.size(); ++pixel)
				CHECK(data.Pixels[pixel] == std::byte{ 255 });
			// The view's ordinary debug primitives (a session's script lines) stay out of data views even with the Colliders
			// option, which only brings annotations (M9-F23); the annotations survive data-view suppression.
			snapshot.Flags |= RenderViewFlags::Colliders;
			snapshot.DebugDraw.AddLine({ -1, 0, -1 }, { 1, 0, -1 }, { 1, 0, 0, 1 }, 0, DebugDepthMode::OnTop);
			CHECK(fixture.Render(snapshot).Pixels == data.Pixels);
			snapshot.AnnotationDraw.AddLine({ -1, 0, -1 }, { 1, 0, -1 }, { 1, 0, 0, 1 }, 0, DebugDepthMode::OnTop);
			CHECK(fixture.Render(snapshot).Pixels != data.Pixels);
			// A material view keeps the ordinary list.
			snapshot.AnnotationDraw.Clear();
			snapshot.DebugView = RenderDebugView::Albedo;
			const auto albedo = fixture.Render(snapshot);
			snapshot.DebugDraw.Clear();
			CHECK(fixture.Render(snapshot).Pixels != albedo.Pixels);
		}

		TEST_CASE("SceneRenderer: partial error submissions retire targets and preserve valid picking work")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			auto snapshot = fixture.Snapshot();
			snapshot.Flags = RenderViewFlags::Picking;
			auto invalid = snapshot.Meshes[0];
			invalid.World[0][0] = std::numeric_limits<float>::quiet_NaN();
			invalid.Entity = UUID(40);
			snapshot.Meshes.push_back(invalid);
			auto list = gpu.GetDevice().CreateCommandList();
			REQUIRE(list);
			(*list)->open();
			const auto rendered = fixture.Renderer().Render(**list, snapshot);
			(*list)->close();
			fixture.Renderer().OnSubmitted(snapshot.FrameIndex, gpu.GetDevice().ExecuteCommandList(**list));
			REQUIRE_FALSE(rendered);
			CHECK(rendered.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(fixture.Renderer().GetRenderStats().VisibleMeshes == 1);
			auto ticket = fixture.Renderer().RequestPick({ .X = 32, .Y = 32, .FrameIndex = snapshot.FrameIndex, .SceneRevision = snapshot.SceneRevision, .ViewGeneration = fixture.Renderer().GetViewGeneration() });
			REQUIRE(ticket);
			const uint64_t generation = fixture.Renderer().GetViewGeneration();
			// Resize immediately, before waiting for either submission. The old pool targets remain owned until retirement.
			REQUIRE(fixture.Renderer().Resize(17, 9));
			CHECK(fixture.Renderer().GetViewGeneration() > generation);
			const auto cancelled = fixture.Renderer().PollPick(*ticket, snapshot.FrameIndex + 2);
			REQUIRE_FALSE(cancelled);
			CHECK(cancelled.error().GetCode() == ErrorCode::Cancelled);
			snapshot = fixture.Snapshot();
			snapshot.HasCamera = false;
			fixture.Submit(snapshot);
			REQUIRE(fixture.Renderer().Resize(19, 13));
			fixture.Submit(snapshot);
			CHECK(fixture.Renderer().GetRenderStats().Width == 19);
			CHECK(fixture.Renderer().GetRenderStats().Height == 13);
		}
	}

}
