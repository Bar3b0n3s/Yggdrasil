#include "TestsPCH.h"

#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/ProbeCapture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/RenderStats.h"
#include "Support/BindingSetCreationFails.h"
#include "Support/DeviceLossTest.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/TextureCreationFails.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// The clustered decals on the GPU (M59, Docs/Decisions/0080-m59-decals-and-trails.md decisions 3E and 3F): the Decals pass's
// cluster masks and layer fill, the surface functions of the mesh and terrain programs, and where no decal shows. The fixture's
// view (64 x 64, a 60-degree camera at the origin looking down -Z) sees its quad (2 m square, facing +Z) at z = -3, about 18.5
// pixels a metre; a decal's box there projects along -Z (QuadDecalBox). Colours are read in the material debug views, which
// output the surface's quantities.

namespace Engine {

	namespace {

		constexpr AssetHandle QuadMesh{ 8910 }; // the fixture's quad
		constexpr AssetHandle RedDecal{ 0x5902000000000001ULL };
		constexpr AssetHandle GreenDecal{ 0x5902000000000002ULL };
		constexpr AssetHandle TiltedDecal{ 0x5902000000000003ULL }; // red, a normal map leaning toward the box's +X
		constexpr AssetHandle GlassMaterial{ 0x5902000000000004ULL };
		constexpr AssetHandle GreyEmissive{ 0x5902000000000005ULL };
		constexpr AssetHandle RedEmissiveDecal{ 0x5902000000000006ULL };
		constexpr AssetHandle GreenEmissiveDecal{ 0x5902000000000007ULL };
		constexpr AssetHandle MirrorMaterial{ 0x5902000000000008ULL };
		constexpr AssetHandle SplitTexture{ 0x5902000000000010ULL }; // 4 x 1 sRGB: red on its left half, blue on its right
		constexpr AssetHandle MaskTexture{ 0x5902000000000012ULL };  // 4 x 1 sRGB white: alpha 1 on its left half, 0.25 right
		constexpr AssetHandle TiltTexture{ 0x5902000000000011ULL };  // 1 x 1 linear normal (0.8, 0, 0.6)
		constexpr AssetHandle HeightfieldHandle{ 0x5902000000000020ULL };
		constexpr AssetHandle TrailTexture{ 0x5902000000000013ULL }; // 1 x 4 sRGB: white on its first half (v), dark on its second
		constexpr uint32_t Centre = 32;

		Ref<MaterialData> MakeMaterial(const glm::vec4& baseColor, const glm::vec3& emissive = glm::vec3(0.0f))
		{
			auto material = CreateRef<MaterialData>();
			material->BaseColor = baseColor;
			material->Emissive = emissive;
			return material;
		}

		// A `width` x `height` texture of `texels`, row by row.
		Ref<TextureData> MakeTexture(TextureFormat format, uint32_t width, uint32_t height, const std::vector<glm::u8vec4>& texels)
		{
			auto texture = CreateRef<TextureData>();
			texture->Format = format;
			texture->Width = width;
			texture->Height = height;
			texture->Mips.push_back({ .Width = width, .Height = height, .Offset = 0, .Size = static_cast<uint64_t>(width) * height * 4 });
			for (const glm::u8vec4& texel : texels)
			{
				for (glm::length_t channel = 0; channel < 4; ++channel)
					texture->Pixels.push_back(std::byte{ texel[channel] });
			}
			return texture;
		}

		void PublishAssets(Test::SceneRendererIntegrationFixture& fixture)
		{
			Test::InMemoryAssetManager& assets = fixture.Assets();
			assets.Publish(RedDecal, MakeMaterial(glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)));
			assets.Publish(GreenDecal, MakeMaterial(glm::vec4(0.0f, 1.0f, 0.0f, 1.0f)));
			assets.Publish(TiltTexture, MakeTexture(TextureFormat::RGBA8Unorm, 1, 1, { glm::u8vec4(230, 128, 204, 255) }));
			Ref<MaterialData> tilted = MakeMaterial(glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
			tilted->NormalMap = TypedAssetHandle<AssetType::Texture>(TiltTexture);
			assets.Publish(TiltedDecal, tilted);
			Ref<MaterialData> glass = MakeMaterial(glm::vec4(1.0f));
			glass->AlphaMode = AlphaMode::Blend;
			assets.Publish(GlassMaterial, glass);
			assets.Publish(GreyEmissive, MakeMaterial(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), glm::vec3(0.3f)));
			assets.Publish(RedEmissiveDecal, MakeMaterial(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
			assets.Publish(GreenEmissiveDecal, MakeMaterial(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
			Ref<MaterialData> mirror = MakeMaterial(glm::vec4(1.0f));
			mirror->Metallic = 1.0f;
			mirror->Roughness = 0.0f;
			assets.Publish(MirrorMaterial, mirror);
			assets.Publish(SplitTexture,
				MakeTexture(TextureFormat::RGBA8Srgb, 4, 1,
					{ glm::u8vec4(255, 0, 0, 255), glm::u8vec4(255, 0, 0, 255), glm::u8vec4(0, 0, 255, 255), glm::u8vec4(0, 0, 255, 255) }));
			assets.Publish(MaskTexture,
				MakeTexture(TextureFormat::RGBA8Srgb, 4, 1,
					{ glm::u8vec4(255, 255, 255, 255), glm::u8vec4(255, 255, 255, 255), glm::u8vec4(255, 255, 255, 64), glm::u8vec4(255, 255, 255, 64) }));
		}

		// The box of a decal on a surface facing +Z at `centre`: `size` m across X and Y, projecting along -Z over `depth` m.
		glm::mat4 QuadDecalBox(const glm::vec3& centre, float size, float depth = 1.0f)
		{
			return glm::translate(glm::mat4(1.0f), centre) * glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(size, depth, size));
		}

		DecalItem MakeDecal(AssetHandle material, const glm::mat4& world, uint64_t entity, int32_t sortOrder = 0)
		{
			return DecalItem{ .World = world, .Material = material, .SortOrder = sortOrder, .Entity = UUID(entity) };
		}

		// The fixture's snapshot in `view`, frame `frame`.
		RenderSnapshot MakeSnapshot(const Test::SceneRendererIntegrationFixture& fixture, RenderDebugView view, uint64_t frame)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.DebugView = view;
			snapshot.FrameIndex = frame;
			return snapshot;
		}

		glm::ivec3 Pixel(const Image& image, uint32_t x, uint32_t y)
		{
			using Fixture = Test::SceneRendererIntegrationFixture;
			return { Fixture::Channel(image, x, y, 0), Fixture::Channel(image, x, y, 1), Fixture::Channel(image, x, y, 2) };
		}

		bool Recorded(SceneRenderer& renderer, std::string_view row)
		{
			const RenderStats stats = renderer.GetRenderStats();
			return Test::SceneRendererIntegrationFixture::FindPass(stats, row) != nullptr;
		}

		// The W59.4 review's finding 1: the stats of a render whose one kept decal was dropped by a failure (RenderStats'
		// Decals, DroppedDecals and DecalMaterials).
		void CheckDroppedDecalStats(SceneRenderer& renderer)
		{
			const RenderStats stats = renderer.GetRenderStats();
			CHECK(stats.Decals == 0);
			CHECK(stats.DroppedDecals == 1);
			CHECK(stats.DecalMaterials == 0);
		}

		// The pixels of `a` and `b` that differ outside the square of half-size `half` around (cx, cy).
		uint32_t CountDifferencesOutside(const Image& a, const Image& b, uint32_t cx, uint32_t cy, uint32_t half)
		{
			uint32_t differences = 0;
			for (uint32_t y = 0; y < a.Height; ++y)
			{
				for (uint32_t x = 0; x < a.Width; ++x)
				{
					if (std::abs(static_cast<int>(x) - static_cast<int>(cx)) <= static_cast<int>(half)
						&& std::abs(static_cast<int>(y) - static_cast<int>(cy)) <= static_cast<int>(half))
						continue;
					if (Pixel(a, x, y) != Pixel(b, x, y))
						++differences;
				}
			}
			return differences;
		}

		// The terrain cases' view: an orthographic camera 16 m across looking down at (16, 0, 16), 4 pixels a metre, +X to the
		// right and -Z up the image, over a flat 32 m terrain of one green layer (its heightfield published here); the fixture's
		// quad, at z = -3, is outside it.
		RenderSnapshot MakeTerrainSnapshot(Test::SceneRendererIntegrationFixture& fixture, RenderDebugView view, uint64_t frame)
		{
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
			RenderSnapshot snapshot = MakeSnapshot(fixture, view, frame);
			CameraData& camera = snapshot.Camera;
			camera.ProjectionKind = RenderProjection::Orthographic;
			camera.OrthographicSize = 8.0f;
			camera.NearClip = 0.1f;
			camera.FarClip = 100.0f;
			camera.Position = glm::vec3(16.0f, 20.0f, 16.0f);
			camera.View = glm::lookAt(camera.Position, glm::vec3(16.0f, 0.0f, 16.0f), glm::vec3(0.0f, 0.0f, -1.0f));
			camera.Projection = ComputeReverseZProjection(RenderProjection::Orthographic, 60.0f, 8.0f, 0.1f, 100.0f, 64, 64);
			TerrainItem terrain;
			terrain.Heightfield = HeightfieldHandle;
			terrain.Size = glm::vec2(32.0f);
			terrain.HeightScale = 1.0f;
			terrain.Layers = { TerrainLayerItem{ .Tint = glm::vec3(0.0f, 1.0f, 0.0f), .Tiling = 4.0f, .Roughness = 0.8f } };
			terrain.Entity = UUID(0x7e44);
			snapshot.Terrains.push_back(terrain);
			return snapshot;
		}

		// The terrain cases' decal box: x from 12 to 20 and z from 14 to 18, its identity rotation projecting down.
		glm::mat4 TerrainDecalBox()
		{
			return glm::translate(glm::mat4(1.0f), glm::vec3(16.0f, 0.0f, 16.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(8.0f, 2.0f, 4.0f));
		}

		// SceneRoughness's first word at (x, y) after the last render, a byte a channel: the forward pass's prefiltered-radiance
		// multiplier (rgb) and the sampled roughness (a).
		glm::ivec4 ReadSpecularInputs(GraphicsDevice& device, SceneRenderer& renderer, uint32_t x, uint32_t y)
		{
			nvrhi::ITexture* texture = renderer.GetSceneRoughnessTexture();
			REQUIRE(texture != nullptr);
			Readback readback(device);
			const Result<Image> image = readback.ReadTexture(*texture);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			uint32_t word = 0;
			std::memcpy(&word, image->GetRow(y).data() + static_cast<size_t>(x) * 2 * sizeof(uint32_t), sizeof(word));
			return glm::ivec4(static_cast<int>(word & 0xFFU), static_cast<int>((word >> 8) & 0xFFU), static_cast<int>((word >> 16) & 0xFFU),
				static_cast<int>(word >> 24));
		}

		// The octahedral view-space normal SceneNormals holds at (x, y) after the last render.
		glm::vec2 ReadSceneNormal(GraphicsDevice& device, SceneRenderer& renderer, uint32_t x, uint32_t y)
		{
			nvrhi::ITexture* texture = renderer.GetSceneNormalsTexture();
			REQUIRE(texture != nullptr);
			Readback readback(device);
			const Result<Image> image = readback.ReadTexture(*texture);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			std::array<uint16_t, 2> halves{};
			std::memcpy(halves.data(), image->GetRow(y).data() + static_cast<size_t>(x) * sizeof(halves), sizeof(halves));
			return { glm::unpackHalf1x16(halves[0]), glm::unpackHalf1x16(halves[1]) };
		}

	}

	TEST_SUITE("Renderer")
	{
		// Decision 3F: inside its box a decal replaces the surface's base colour; outside it the image is the one without it,
		// and a box that stops short of the surface colours nothing.
		TEST_CASE("Decals: a decal colours a mesh inside its box and nothing outside it" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			const Image plain = fixture.Render(MakeSnapshot(fixture, RenderDebugView::Albedo, 20));
			CHECK_FALSE(Recorded(fixture.Renderer(), "Decals"));
			RenderSnapshot decaled = MakeSnapshot(fixture, RenderDebugView::Albedo, 21);
			decaled.Decals.push_back(MakeDecal(RedDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f), 1));
			const Image drawn = fixture.Render(decaled);
			CHECK(Recorded(fixture.Renderer(), "Decals"));
			const glm::ivec3 inside = Pixel(drawn, Centre, Centre);
			CHECK(inside.r > 200);
			CHECK(inside.g < 40);
			CHECK(inside.b < 40);
			CHECK(Pixel(plain, Centre, Centre).g > 200);
			// The box covers 0.5 m either side of the centre: about 9 pixels; outside 11 the image is the plain one.
			CHECK(CountDifferencesOutside(drawn, plain, Centre, Centre, 11) == 0);
			CHECK(Pixel(drawn, Centre + 14, Centre) == Pixel(plain, Centre + 14, Centre));

			// A box in front of the surface (z from -2 to -1) reaches no point of it.
			decaled.FrameIndex = 22;
			decaled.Decals.front().World = QuadDecalBox(glm::vec3(0.0f, 0.0f, -1.5f), 1.0f);
			CHECK(fixture.Render(decaled).Pixels == plain.Pixels);
		}

		// Decisions 3F and 4's twelfth answer: a terrain's surface takes a decal as a mesh's does, in the prepass too, so its
		// normal reaches SceneNormals: a flat terrain seen straight down, and the fixture's quad lying on it.
		TEST_CASE("Decals: a decal draws on a terrain as on a mesh, and its normal reaches SceneNormals" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderDebugView::Albedo, 30);
			// The quad lying face up at x = 19 (its 2 m from 18 to 20), 0.25 m above the ground.
			snapshot.Meshes.front().World = glm::translate(glm::mat4(1.0f), glm::vec3(19.0f, 0.25f, 16.0f))
				* glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
			const Image plain = fixture.Render(snapshot);
			const glm::vec2 flatNormal = ReadSceneNormal(gpu.GetDevice(), fixture.Renderer(), 24, Centre);
			// One decal from x = 12 to 20 (TerrainDecalBox), over the ground and the quad.
			snapshot.FrameIndex = 31;
			snapshot.Decals.push_back(MakeDecal(TiltedDecal, TerrainDecalBox(), 1));
			const Image drawn = fixture.Render(snapshot);
			// The green ground at x = 14 (pixel 24) and the white quad at x = 19 (pixel 44) turn red; the ground at x = 22 (pixel
			// 56) stays green.
			CHECK(Pixel(plain, 24, Centre).r < 40);
			CHECK(Pixel(plain, 44, Centre).g > 200);
			for (const uint32_t x : { 24U, 44U })
			{
				CAPTURE(x);
				CHECK(Pixel(drawn, x, Centre).r > 200);
				CHECK(Pixel(drawn, x, Centre).g < 40);
			}
			CHECK(Pixel(drawn, 56, Centre) == Pixel(plain, 56, Centre));
			// SceneNormals: the flat ground faces the camera (0, 0); under the decal its normal leans toward +X (view +x).
			CHECK(std::abs(flatNormal.x) < 0.02f);
			const glm::vec2 tilted = ReadSceneNormal(gpu.GetDevice(), fixture.Renderer(), 24, Centre);
			CHECK(tilted.x > 0.3f);
			CHECK(std::abs(tilted.y) < 0.05f);
			const glm::vec2 meshTilted = ReadSceneNormal(gpu.GetDevice(), fixture.Renderer(), 44, Centre);
			CHECK(meshTilted.x == doctest::Approx(tilted.x).epsilon(0.02));
			// The forward pass shades the same normal (the Normals view's n * 0.5 + 0.5: x above the half).
			snapshot.FrameIndex = 32;
			snapshot.DebugView = RenderDebugView::Normals;
			const Image normals = fixture.Render(snapshot);
			CHECK(Pixel(normals, 24, Centre).r > 160);

			// The W59.2 review's finding 4. M54's eight-layer surface (a Triplanar second layer, which weighs nothing without a
			// splat map) takes the decal as the four-layer one does.
			TerrainItem& terrain = snapshot.Terrains.front();
			terrain.Layers.push_back(TerrainLayerItem{ .Tint = glm::vec3(0.0f, 0.0f, 1.0f), .Triplanar = true });
			snapshot.FrameIndex = 33;
			snapshot.DebugView = RenderDebugView::Albedo;
			const Image eight = fixture.Render(snapshot);
			CHECK(Pixel(eight, 24, Centre).r > 200);
			CHECK(Pixel(eight, 24, Centre).g < 40);
			// Its prepass reads the base colour where a decal may cover the pixel (DecalsMayCover, decision 4's twelfth answer):
			// under a half-opaque metallic decal the F0 takes the green ground's colour, so green's multiplier exceeds red's (a grey
			// F0 without the ground's colour gives them equal), and its SSR inputs equal the four-layer surface's, which always
			// reads the base colour.
			DecalItem metal = MakeDecal(MirrorMaterial, TerrainDecalBox(), 2);
			metal.Opacity = 0.5f;
			snapshot.Decals.clear();
			snapshot.Decals.push_back(metal);
			snapshot.DebugView = RenderDebugView::Lit;
			snapshot.FrameIndex = 34;
			static_cast<void>(fixture.Render(snapshot));
			const glm::ivec4 eightInputs = ReadSpecularInputs(gpu.GetDevice(), fixture.Renderer(), 24, Centre);
			terrain.Layers.pop_back();
			snapshot.FrameIndex = 35;
			static_cast<void>(fixture.Render(snapshot));
			const glm::ivec4 fourInputs = ReadSpecularInputs(gpu.GetDevice(), fixture.Renderer(), 24, Centre);
			CHECK(eightInputs.g > eightInputs.r + 8);
			for (glm::length_t channel = 0; channel < 4; ++channel)
			{
				CAPTURE(channel);
				CHECK(std::abs(eightInputs[channel] - fourInputs[channel]) <= 1);
			}
			// The forward pass adds the decals' emission to the terrain's radiance, and the terrain's Emissive view shows it.
			snapshot.Decals.clear();
			snapshot.Decals.push_back(MakeDecal(RedEmissiveDecal, TerrainDecalBox(), 3));
			uint64_t frame = 35;
			for (const RenderDebugView view : { RenderDebugView::Emissive, RenderDebugView::Lit })
			{
				CAPTURE(static_cast<int>(view));
				snapshot.DebugView = view;
				RenderSnapshot undecaled = snapshot;
				undecaled.Decals.clear();
				undecaled.FrameIndex = ++frame;
				const glm::ivec3 before = Pixel(fixture.Render(undecaled), 24, Centre);
				snapshot.FrameIndex = ++frame;
				const glm::ivec3 after = Pixel(fixture.Render(snapshot), 24, Centre);
				CHECK(after.r > before.r + 60);
			}
		}

		// Decision 3F, and the W59.1 review's follow-up (a): a surface turned past AngleFadeEnd from the projection, or farther
		// from the camera than FadeDistanceEnd, takes none of the decal; equal starts and ends cut hard, never dividing by the
		// zero span.
		TEST_CASE("Decals: a surface turned past AngleFadeEnd or farther than FadeDistanceEnd takes no decal" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			uint64_t frame = 40;
			// The centre's red with the quad turned by `turn` degrees about Y at z = -3, and the decal's fades.
			const auto render = [&fixture, &frame](float turn, float angleStart, float angleEnd, float distanceStart, float distanceEnd, bool decal)
			{
				RenderSnapshot snapshot = MakeSnapshot(fixture, RenderDebugView::Albedo, ++frame);
				snapshot.Meshes.front().World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -3.0f))
					* glm::rotate(glm::mat4(1.0f), glm::radians(turn), glm::vec3(0.0f, 1.0f, 0.0f));
				if (decal)
				{
					DecalItem item = MakeDecal(RedDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f, 2.0f), 1);
					item.AngleFadeStart = angleStart;
					item.AngleFadeEnd = angleEnd;
					item.FadeDistanceStart = distanceStart;
					item.FadeDistanceEnd = distanceEnd;
					snapshot.Decals.push_back(item);
				}
				return fixture.Render(snapshot);
			};
			const auto isRed = [](const Image& image)
			{
				const glm::ivec3 pixel = Pixel(image, Centre, Centre);
				return pixel.r > 200 && pixel.g < 40;
			};
			CHECK(isRed(render(0.0f, 10.0f, 20.0f, 0.0f, 0.0f, true)));
			CHECK(render(30.0f, 10.0f, 20.0f, 0.0f, 0.0f, true).Pixels == render(30.0f, 0.0f, 0.0f, 0.0f, 0.0f, false).Pixels);
			// Between the two angles a part of the decal: neither red nor white.
			const glm::ivec3 between = Pixel(render(15.0f, 10.0f, 20.0f, 0.0f, 0.0f, true), Centre, Centre);
			CHECK(between.r > 200);
			CHECK(between.g > 40);
			CHECK(between.g < 220);
			// Equal angles cut: within them the whole decal, past them none.
			CHECK(isRed(render(20.0f, 25.0f, 25.0f, 0.0f, 0.0f, true)));
			CHECK(render(30.0f, 25.0f, 25.0f, 0.0f, 0.0f, true).Pixels == render(30.0f, 0.0f, 0.0f, 0.0f, 0.0f, false).Pixels);
			// The quad's centre lies 3 m from the camera: past a FadeDistanceEnd of 2 none; within an equal start and end of
			// 3.5 all of it; past one of 2.5 none.
			const std::vector<std::byte> unturned = render(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false).Pixels;
			CHECK(render(0.0f, 60.0f, 80.0f, 1.0f, 2.0f, true).Pixels == unturned);
			CHECK(isRed(render(0.0f, 60.0f, 80.0f, 3.5f, 3.5f, true)));
			CHECK(render(0.0f, 60.0f, 80.0f, 2.5f, 2.5f, true).Pixels == unturned);
		}

		// Decisions 3E and 3F (ADR 0060 decision 9): a receiver tagged NoDecals (its draw flag), a Blend material, a mirror view
		// and a probe capture take no decal: each image is the one without the decal.
		TEST_CASE("Decals: a NoDecals receiver, a Blend material, a mirror view and a probe capture take no decal" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu);
				PublishAssets(fixture);
				const DecalItem decal = MakeDecal(RedDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f), 1);
				uint64_t frame = 50;
				const auto render = [&fixture, &frame, &decal](const RenderSnapshot& base, bool withDecal)
				{
					RenderSnapshot snapshot = base;
					snapshot.FrameIndex = ++frame;
					if (withDecal)
						snapshot.Decals.push_back(decal);
					return fixture.Render(snapshot);
				};
				RenderSnapshot tagged = MakeSnapshot(fixture, RenderDebugView::Albedo, 0);
				tagged.Meshes.front().ReceiveDecals = false;
				CHECK(render(tagged, true).Pixels == render(tagged, false).Pixels);
				CHECK(Recorded(fixture.Renderer(), "Decals") == false);
				static_cast<void>(render(tagged, true));
				CHECK(Recorded(fixture.Renderer(), "Decals"));
				RenderSnapshot glass = MakeSnapshot(fixture, RenderDebugView::Albedo, 0);
				glass.Meshes.front().Materials = { GlassMaterial };
				CHECK(render(glass, true).Pixels == render(glass, false).Pixels);

				// The W59.2 review's finding 3: the static and foliage records (GpuResourceCache's AppendStaticRecords) carry the
				// flag too. The quad as a static item takes the decal, and tagged it takes none.
				const auto makeStatic = [&fixture](bool receiveDecals, uint64_t version)
				{
					RenderSnapshot scenery = MakeSnapshot(fixture, RenderDebugView::Albedo, 0);
					Ref<RenderStaticCell> cell = CreateRef<RenderStaticCell>();
					cell->Version = version;
					cell->Items = { scenery.Meshes.front() };
					cell->Items.front().PickId = 0;
					cell->Items.front().ReceiveDecals = receiveDecals;
					cell->PickTable = { cell->Items.front().Entity };
					Ref<RenderStaticSet> set = CreateRef<RenderStaticSet>();
					set->Cells = { cell };
					set->Version = version + 1;
					scenery.StaticSet = set;
					scenery.Meshes.clear();
					scenery.PickTable.clear();
					return scenery;
				};
				const glm::ivec3 staticDecaled = Pixel(render(makeStatic(true, 1), true), Centre, Centre);
				CHECK(staticDecaled.r > 200);
				CHECK(staticDecaled.g < 40);
				const RenderSnapshot staticTagged = makeStatic(false, 3);
				CHECK(render(staticTagged, true).Pixels == render(staticTagged, false).Pixels);
				// A terrain tagged NoDecals (TerrainFlagNoDecals) under a decal takes none of it.
				RenderSnapshot ground = MakeTerrainSnapshot(fixture, RenderDebugView::Albedo, 0);
				ground.Terrains.front().ReceiveDecals = false;
				RenderSnapshot groundDecaled = ground;
				groundDecaled.Decals.push_back(MakeDecal(RedDecal, TerrainDecalBox(), 3));
				groundDecaled.FrameIndex = ++frame;
				const Image groundWith = fixture.Render(groundDecaled);
				CHECK(Recorded(fixture.Renderer(), "Decals"));
				ground.FrameIndex = ++frame;
				CHECK(groundWith.Pixels == fixture.Render(ground).Pixels);

				// A mirror at z = -3 reflects a grey quad behind the camera at z = 1, facing it; a decal on that quad, its box
				// reaching in front of the camera (z from -2 to 4) so the main view keeps it, shows in no mirror view.
				RenderSnapshot mirrored = MakeSnapshot(fixture, RenderDebugView::Lit, 0);
				mirrored.Meshes.front().Materials = { MirrorMaterial };
				mirrored.PlanarReflections.push_back(PlanarReflectionItem{ .World = mirrored.Meshes.front().World, .Entity = UUID(900) });
				mirrored.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 1.0f))
						* glm::rotate(glm::mat4(1.0f), glm::radians(180.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
					.Mesh = QuadMesh,
					.Materials = { GreyEmissive },
					.Entity = UUID(40),
					.PickId = 2 });
				const DecalItem behind = MakeDecal(RedEmissiveDecal,
					glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 1.0f)) * glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 6.0f, 1.0f)),
					2);
				const Image mirrorPlain = render(mirrored, false);
				CHECK(Pixel(mirrorPlain, Centre, Centre).g > 10); // the grey quad, reflected
				RenderSnapshot withBehind = mirrored;
				withBehind.Decals.push_back(behind);
				const Image mirrorDecaled = render(withBehind, false);
				CHECK(Recorded(fixture.Renderer(), "Decals"));
				CHECK(mirrorDecaled.Pixels == mirrorPlain.Pixels);

				// A probe capture of the quad's view with and without the decal: the same texels.
				Result<Scope<ProbeCapture>> capture = ProbeCapture::Create(gpu.GetDevice(), fixture.Pipelines(), fixture.Cache(), fixture.Assets());
				REQUIRE_MESSAGE(capture.has_value(), capture.error().ToString());
				RenderSnapshot probed = MakeSnapshot(fixture, RenderDebugView::Lit, 0);
				probed.Meshes.front().Materials = { GreyEmissive };
				const Result<ProbeCubeCapture> without = (*capture)->Capture(probed, glm::vec3(0.0f), 16);
				REQUIRE_MESSAGE(without.has_value(), without.error().ToString());
				probed.Decals.push_back(MakeDecal(RedEmissiveDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f), 1));
				const Result<ProbeCubeCapture> with = (*capture)->Capture(probed, glm::vec3(0.0f), 16);
				REQUIRE_MESSAGE(with.has_value(), with.error().ToString());
				CHECK(with->Faces == without->Faces);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3E: a texture view's child renderer selects its own decals, by its camera's layers, frustum and cap: through a
		// camera of the Default layer at x = 10 (outside the view's own frustum, which keeps none of them) a quad shows the red
		// decal on the Default layer and not the green one on layer 1.
		TEST_CASE("Decals: a texture view draws the decals its camera's layers keep, under its own cap" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu);
				PublishAssets(fixture);
				RenderSnapshot snapshot = MakeSnapshot(fixture, RenderDebugView::Lit, 60);
				snapshot.Meshes.front().Materials = { GreyEmissive };
				snapshot.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 0.0f, -3.0f)),
					.Mesh = QuadMesh,
					.Materials = { GreyEmissive },
					.Entity = UUID(41),
					.PickId = 2 });
				DecalItem red = MakeDecal(RedEmissiveDecal, QuadDecalBox(glm::vec3(9.6f, 0.0f, -3.0f), 0.6f), 1);
				DecalItem green = MakeDecal(GreenEmissiveDecal, QuadDecalBox(glm::vec3(10.4f, 0.0f, -3.0f), 0.6f), 2);
				green.LayerMask = 2;
				snapshot.Decals = { red, green };
				CameraData camera = snapshot.Camera;
				camera.Position = glm::vec3(10.0f, 0.0f, 0.0f);
				camera.View = glm::lookAt(camera.Position, glm::vec3(10.0f, 0.0f, -3.0f), glm::vec3(0.0f, 1.0f, 0.0f));
				camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 2.0f, 0.1f, 20.0f, 32, 32);
				camera.ViewportWidth = 32;
				camera.ViewportHeight = 32;
				camera.LayerMask = DefaultRenderLayerMask;
				camera.Entity = UUID(77);
				snapshot.TextureViews.push_back(TextureViewItem{ .Camera = camera, .Width = 32, .Height = 32 });
				snapshot.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::RawImage,
					.Entity = UUID(700),
					.Min = glm::vec2(0.0f),
					.Max = glm::vec2(32.0f),
					.Color = glm::vec4(1.0f),
					.Filter = UiDrawFilter::Point,
					.TextureView = 0 });
				const Image image = fixture.Render(snapshot);
				// In the texture view (32 pixels, about 9 a metre at 3 m): the red decal at x = 9.6 (pixel 12), the green one's
				// place at x = 10.4 (pixel 20) grey.
				const glm::ivec3 redPlace = Pixel(image, 12, 16);
				const glm::ivec3 greenPlace = Pixel(image, 20, 16);
				CHECK(redPlace.r > redPlace.g + 40);
				CHECK(std::abs(greenPlace.g - greenPlace.r) < 8);
				CHECK(greenPlace.g > 10);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3E: overlapping decals blend in SortOrder, then entity, then serial order, the last on top.
		TEST_CASE("Decals: overlapping decals blend in their order" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			const glm::mat4 box = QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f);
			uint64_t frame = 70;
			const auto top = [&fixture, &frame](std::vector<DecalItem> decals)
			{
				RenderSnapshot snapshot = MakeSnapshot(fixture, RenderDebugView::Albedo, ++frame);
				snapshot.Decals.assign(decals.begin(), decals.end());
				return Pixel(fixture.Render(snapshot), Centre, Centre);
			};
			const auto isRed = [](const glm::ivec3& pixel)
			{
				return pixel.r > 200 && pixel.g < 40;
			};
			const auto isGreen = [](const glm::ivec3& pixel)
			{
				return pixel.g > 200 && pixel.r < 40;
			};
			CHECK(isGreen(top({ MakeDecal(RedDecal, box, 1, 0), MakeDecal(GreenDecal, box, 2, 1) })));
			CHECK(isRed(top({ MakeDecal(RedDecal, box, 1, 1), MakeDecal(GreenDecal, box, 2, 0) })));
			// At one SortOrder the later entity, whatever the snapshot's order.
			CHECK(isRed(top({ MakeDecal(RedDecal, box, 2), MakeDecal(GreenDecal, box, 1) })));
			// At one entity the later serial.
			DecalItem first = MakeDecal(GreenDecal, box, 3);
			first.Serial = 2;
			DecalItem second = MakeDecal(RedDecal, box, 3);
			second.Serial = 1;
			CHECK(isGreen(top({ first, second })));
		}

		// Decision 3F: a view whose decals all lie outside it keeps none, records no Decals row and binds the neutral items
		// (Grid.w 0), so its image is the one without them, byte for byte.
		TEST_CASE("Decals: a decal outside the view leaves the image byte-identical to a render without it" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			const Image plain = fixture.Render(MakeSnapshot(fixture, RenderDebugView::Lit, 80));
			RenderSnapshot behind = MakeSnapshot(fixture, RenderDebugView::Lit, 81);
			behind.Decals.push_back(MakeDecal(RedDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, 5.0f), 1.0f), 1));
			CHECK(fixture.Render(behind).Pixels == plain.Pixels);
			CHECK_FALSE(Recorded(fixture.Renderer(), "Decals"));
		}

		// Decision 3F: a layer holds the material's base colour map times its factor (its UV transform applied) and its
		// roughness, metallic and emission factors reach the surface; a Mask material cuts at its AlphaCutoff. The split texture
		// is red on its left half and blue on its right, the mask texture white with alpha 1 left and 0.25 right; the box's u runs
		// with x.
		TEST_CASE("Decals: a material's layer takes its maps, factors and UV transform, and a Mask material cuts at its AlphaCutoff"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			uint64_t frame = 90;
			const auto render = [&fixture, &frame](RenderDebugView view, const MaterialData& material)
			{
				const AssetHandle handle(0x5902000000000100ULL + frame);
				fixture.Assets().Publish(handle, CreateRef<MaterialData>(material));
				RenderSnapshot snapshot = MakeSnapshot(fixture, view, ++frame);
				snapshot.Decals.push_back(MakeDecal(handle, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f), 1));
				return fixture.Render(snapshot);
			};
			// x = -0.25 m (pixel 27, u 0.25) and +0.25 m (pixel 37, u 0.75).
			constexpr uint32_t Left = 27;
			constexpr uint32_t Right = 37;
			MaterialData split;
			split.BaseColorMap = TypedAssetHandle<AssetType::Texture>(SplitTexture);
			Image image = render(RenderDebugView::Albedo, split);
			CHECK(Pixel(image, Left, Centre).r > 200);
			CHECK(Pixel(image, Left, Centre).b < 40);
			CHECK(Pixel(image, Right, Centre).b > 200);
			CHECK(Pixel(image, Right, Centre).r < 40);
			// The UV transform: u + 0.5 puts the blue half on the left.
			MaterialData shifted = split;
			shifted.UVOffset = glm::vec2(0.5f, 0.0f);
			image = render(RenderDebugView::Albedo, shifted);
			CHECK(Pixel(image, Left, Centre).b > 200);
			CHECK(Pixel(image, Left, Centre).r < 40);
			// The factor multiplies the map: no red left.
			MaterialData factored = split;
			factored.BaseColor = glm::vec4(0.0f, 1.0f, 1.0f, 1.0f);
			image = render(RenderDebugView::Albedo, factored);
			CHECK(Pixel(image, Left, Centre).r < 40);
			// A red Mask material at 0.5: the left half (alpha 1) draws, the right (0.25) leaves the white quad.
			MaterialData masked;
			masked.BaseColorMap = TypedAssetHandle<AssetType::Texture>(MaskTexture);
			masked.BaseColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
			masked.AlphaMode = AlphaMode::Mask;
			masked.AlphaCutoff = 0.5f;
			image = render(RenderDebugView::Albedo, masked);
			CHECK(Pixel(image, Left, Centre).r > 200);
			CHECK(Pixel(image, Left, Centre).g < 40);
			const glm::ivec3 cut = Pixel(image, Right, Centre);
			CHECK(cut.r > 200);
			CHECK(cut.g > 200);
			// Roughness, metallic and emission factors.
			MaterialData surface;
			surface.Roughness = 0.2f;
			surface.Metallic = 1.0f;
			surface.Emissive = glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::ivec3 roughness = Pixel(render(RenderDebugView::Roughness, surface), Centre, Centre);
			const glm::ivec3 quadRoughness = Pixel(render(RenderDebugView::Roughness, surface), Centre + 14, Centre);
			CHECK(roughness.r < quadRoughness.r - 40);
			CHECK(Pixel(render(RenderDebugView::Metallic, surface), Centre, Centre).r > 200);
			const glm::ivec3 emission = Pixel(render(RenderDebugView::Emissive, surface), Centre, Centre);
			CHECK(emission.g > 200);
			CHECK(emission.r < 40);
			// The W59.2 review's finding 2: a material without a normal map of its own blends no normal (ADR 0067 item 7: the
			// exact normal, not the layer's 0.5 texel), so the surface keeps its own: the Normals view and SceneNormals under the
			// decal equal the plain quad's.
			const Image flatNormals = fixture.Render(MakeSnapshot(fixture, RenderDebugView::Normals, ++frame));
			const glm::vec2 flatNormal = ReadSceneNormal(gpu.GetDevice(), fixture.Renderer(), Centre, Centre);
			CHECK(render(RenderDebugView::Normals, MaterialData{}).Pixels == flatNormals.Pixels);
			CHECK(ReadSceneNormal(gpu.GetDevice(), fixture.Renderer(), Centre, Centre) == flatNormal);
		}

		// Decision 3F (§8.14 item 7): when the decal arrays cannot be created, even after the trim and retry, the view draws
		// without its decals and Render reports OutOfMemory, logged once; the next render creates them and draws its decals.
		TEST_CASE("Decals: a decal array the device cannot create drops the view's decals alone" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu);
				PublishAssets(fixture);
				const Image plain = fixture.Render(MakeSnapshot(fixture, RenderDebugView::Albedo, 100));
				RenderSnapshot decaled = MakeSnapshot(fixture, RenderDebugView::Albedo, 101);
				decaled.Decals.push_back(MakeDecal(RedDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f), 1));
				{
					const Test::TextureCreationFails failing(device, [](const nvrhi::TextureDesc& desc)
					{
						return desc.width == DecalLayerSize && desc.dimension == nvrhi::TextureDimension::Texture2DArray;
					});
					const Test::ExpectLog retried(LogLevel::Warn, "the decal layer of material");
					const Test::ExpectLog dropped(LogLevel::Warn, "decal(s) of the view are not drawn");
					Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
					REQUIRE(list.has_value());
					(*list)->open();
					const Status rendered = fixture.Renderer().Render(**list, decaled);
					(*list)->close();
					fixture.Renderer().OnSubmitted(decaled.FrameIndex, device.ExecuteCommandList(**list));
					REQUIRE_FALSE(rendered.has_value());
					CHECK(rendered.error().GetCode() == ErrorCode::OutOfMemory);
					CHECK(failing.GetFailedCount() >= 2);
					CHECK_FALSE(Recorded(fixture.Renderer(), "Decals"));
					CHECK(fixture.Read().Pixels == plain.Pixels);
					// The W59.4 review's finding 1: the view counts the decal it did not draw as dropped, with no material.
					CheckDroppedDecalStats(fixture.Renderer());
				}
				decaled.FrameIndex = 102;
				const Image drawn = fixture.Render(decaled);
				CHECK(Pixel(drawn, Centre, Centre).r > 200);
				CHECK(Pixel(drawn, Centre, Centre).g < 40);
				CHECK_FALSE(device.IsLost());

				// The W59.2 review's finding 1: a layer fill whose material set the device cannot create fails before the cache's
				// command list opens, so its recording never ends without Execute: Render reports OutOfMemory after the trim and
				// retry with the view's decals dropped, and the next render fills the layer and draws the decal.
				RenderSnapshot green = MakeSnapshot(fixture, RenderDebugView::Albedo, 103);
				green.Decals.push_back(MakeDecal(GreenDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f), 1));
				{
					const nvrhi::IBuffer* greenConstants = fixture.Cache().GetMaterial(GreenDecal).Constants;
					const Test::BindingSetCreationFails failing(device, [greenConstants](const nvrhi::BindingSetDesc& desc, const nvrhi::IBindingLayout& /*layout*/)
					{
						return desc.bindings.size() != 0 && desc.bindings[0].resourceHandle == greenConstants;
					});
					const Test::ExpectLog retried(LogLevel::Warn, "the decal layer of material");
					Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
					REQUIRE(list.has_value());
					(*list)->open();
					const Status rendered = fixture.Renderer().Render(**list, green);
					(*list)->close();
					fixture.Renderer().OnSubmitted(green.FrameIndex, device.ExecuteCommandList(**list));
					REQUIRE_FALSE(rendered.has_value());
					CHECK(rendered.error().GetCode() == ErrorCode::OutOfMemory);
					CHECK(failing.GetFailedCount() == 2);
					CHECK_FALSE(Recorded(fixture.Renderer(), "Decals"));
					CHECK(fixture.Read().Pixels == plain.Pixels);
					CheckDroppedDecalStats(fixture.Renderer());
				}
				green.FrameIndex = 104;
				const glm::ivec3 greened = Pixel(fixture.Render(green), Centre, Centre);
				CHECK(greened.g > 200);
				CHECK(greened.r < 40);

				// The W59.4 review's finding 1: the Decals row's own binding set the device cannot create fails the row, so
				// Render reports Gpu, the view draws none of its decals (the sets bind the neutral items) and its stats count
				// them dropped. A render without decals first, so the view's binding cache no longer holds the clusters' set.
				CHECK(fixture.Render(MakeSnapshot(fixture, RenderDebugView::Albedo, 105)).Pixels == plain.Pixels);
				green.FrameIndex = 106;
				{
					const auto clusterMasks = [](const nvrhi::BindingSetItem& item)
					{
						if (item.type != nvrhi::ResourceType::StructuredBuffer_UAV || item.resourceHandle == nullptr)
							return false;
						const nvrhi::BufferDesc& buffer = static_cast<const nvrhi::IBuffer*>(item.resourceHandle)->getDesc();
						return buffer.debugName == "SceneRenderer.DecalClusterMasks";
					};
					const auto selector = [clusterMasks](const nvrhi::BindingSetDesc& desc, const nvrhi::IBindingLayout&)
					{
						return std::ranges::any_of(desc.bindings, clusterMasks);
					};
					const Test::BindingSetCreationFails failing(device, selector);
					Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
					REQUIRE(list.has_value());
					(*list)->open();
					const Status rendered = fixture.Renderer().Render(**list, green);
					(*list)->close();
					fixture.Renderer().OnSubmitted(green.FrameIndex, device.ExecuteCommandList(**list));
					REQUIRE_FALSE(rendered.has_value());
					CHECK(rendered.error().GetCode() == ErrorCode::Gpu);
					CHECK(failing.GetFailedCount() == 1);
					CHECK_FALSE(Recorded(fixture.Renderer(), "Decals"));
					CHECK(fixture.Read().Pixels == plain.Pixels);
					CheckDroppedDecalStats(fixture.Renderer());
				}

				// The cache's layers (GpuResourceCache::GetDecalLayer): grown to MaxDecalLayers as materials ask, then a material
				// past them is refused with Unsupported (its decals dropped) while every layer was asked for since the last
				// collection; after one, the first layer no render asked for is taken again.
				GpuResourceCache& cache = fixture.Cache();
				cache.CollectStale();
				const DecalLayerFill fill = [](const GpuMaterial&, const DecalLayerArrays&, uint32_t) -> Result<DecalLayerFillRecorder>
				{
					return DecalLayerFillRecorder{};
				};
				for (uint32_t index = 0; index < MaxDecalLayers; ++index)
				{
					const AssetHandle material(0x5902000000000200ULL + index);
					fixture.Assets().Publish(material, MakeMaterial(glm::vec4(1.0f)));
					const Result<uint32_t> layer = cache.GetDecalLayer(material, fill);
					REQUIRE_MESSAGE(layer.has_value(), layer.error().ToString());
					CHECK(*layer < MaxDecalLayers);
				}
				CHECK(cache.GetDecalLayers().Capacity == MaxDecalLayers);
				const AssetHandle extra(0x5902000000000300ULL);
				fixture.Assets().Publish(extra, MakeMaterial(glm::vec4(1.0f)));
				const Result<uint32_t> refused = cache.GetDecalLayer(extra, fill);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::Unsupported);
				cache.CollectStale();
				const Result<uint32_t> reused = cache.GetDecalLayer(extra, fill);
				REQUIRE_MESSAGE(reused.has_value(), reused.error().ToString());
				CHECK(*reused == 0);

				// The W59.2 review's finding 1, its other half: DecalPass::Create (the pipeline set's) creates its neutral layer
				// arrays before its command list opens, so their failure fails the set's creation with the error, never on the
				// recording's assert, and nothing of the failed set stays alive (the fixture's end checks the device's objects). A
				// whole pipeline set's creation: about 7 s a cap in Debug.
				{
					const Test::TextureCreationFails neutral(device, [](const nvrhi::TextureDesc& desc)
					{
						return desc.debugName == "DecalPass.NeutralLayers";
					});
					const Result<Scope<SceneRendererPipelines>> refusedSet = SceneRendererPipelines::Create(device, gpu.GetPipelines());
					REQUIRE_FALSE(refusedSet.has_value());
					CHECK((refusedSet.error().GetCode() == ErrorCode::Gpu || refusedSet.error().GetCode() == ErrorCode::OutOfMemory));
					CHECK(neutral.GetFailedCount() == 1);
				}
			}
			device.RunGarbageCollection();
		}

		// §8.14 item 7: the decal arrays (the cache's), the view's decal buffers (the renderer's) and the pass's pipelines and
		// neutral items (the pipeline set's) are released by a device loss and made again, with the same image.
		TEST_CASE("Decals: a renderer drawing decals and trails recovers from a device loss with the same image" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			RenderSnapshot snapshot = MakeSnapshot(fixture, RenderDebugView::Lit, 110);
			snapshot.Meshes.front().Materials = { GreyEmissive };
			snapshot.Decals.push_back(MakeDecal(RedEmissiveDecal, QuadDecalBox(glm::vec3(0.0f, 0.0f, -3.0f), 1.0f), 1));
			// W59.3: a trail across the view's top, through the Particles pass.
			for (const float x : { -1.0f, 0.0f, 1.0f })
				snapshot.TrailPoints.push_back(
					TrailPointItem{ .Position = glm::vec3(x, 1.2f, -3.0f), .Width = 0.3f, .Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f), .Distance = x + 1.0f });
			snapshot.Trails.push_back(TrailItem{ .Entity = UUID(5), .First = 0, .Count = 3 });
			uint64_t frame = 110;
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
			for (uint32_t warmUp = 0; warmUp <= RenderTargetPool::DefaultKeepFrames; ++warmUp)
			{
				const Result<std::vector<std::byte>> steady = test.Use();
				REQUIRE_MESSAGE(steady.has_value(), steady.error().ToString());
			}
			const Result<Test::DeviceLossReport> report = Test::RunDeviceLossTest(gpu, test);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			// The decal's red emission at the centre.
			const size_t centre = (static_cast<size_t>(Centre) * 64 + Centre) * 4;
			REQUIRE(report->Before.size() > centre + 2);
			CHECK(std::to_integer<int>(report->Before[centre]) > std::to_integer<int>(report->Before[centre + 1]) + 40);
			// The trail's green at (32, 10): y = 1.2 m.
			const size_t ribbon = (static_cast<size_t>(10) * 64 + Centre) * 4;
			CHECK(std::to_integer<int>(report->Before[ribbon + 1]) > 150);
		}

		// Decision 3G (M59, W59.3): a trail draws as the Particles pass's quads after every emitter's, unlit and fogged, its
		// texture stretched along its length: a red Camera trail across the view at z = -3 over a black background, its texture
		// white on its first half and dark on its second, and a blue particle in front of its middle, drawn under it.
		TEST_CASE("Trails: a trail draws its texture along its length, fogged, after the particles" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu);
			PublishAssets(fixture);
			fixture.Assets().Publish(TrailTexture,
				MakeTexture(TextureFormat::RGBA8Srgb, 1, 4,
					{ glm::u8vec4(255), glm::u8vec4(255), glm::u8vec4(40, 40, 40, 255), glm::u8vec4(40, 40, 40, 255) }));
			RenderSnapshot snapshot = MakeSnapshot(fixture, RenderDebugView::Lit, 120);
			snapshot.Meshes.clear();
			snapshot.PickTable.clear();
			// Head first: x = -1.2 (the head) to +1.2, 0.6 m wide, opaque red.
			for (const float x : { -1.2f, 0.0f, 1.2f })
			{
				snapshot.TrailPoints.push_back(TrailPointItem{ .Position = glm::vec3(x, 0.0f, -3.0f),
					.Width = 0.6f,
					.Color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f),
					.Distance = x + 1.2f });
			}
			snapshot.Trails.push_back(TrailItem{ .Entity = UUID(5), .First = 0, .Count = 3, .Texture = TrailTexture });
			const Image plain = fixture.Render(snapshot);
			// x = -0.6 m (pixel 21) on the white half, +0.6 m (pixel 43) on the dark half; above the ribbon (pixel 32, 16) black.
			const glm::ivec3 bright = Pixel(plain, 21, Centre);
			const glm::ivec3 dark = Pixel(plain, 43, Centre);
			CHECK(bright.r > 200);
			CHECK(bright.g < 30);
			CHECK(dark.r > 20);
			CHECK(dark.r < bright.r - 60);
			CHECK(Pixel(plain, Centre, 16) == glm::ivec3(0));
			CHECK(Recorded(fixture.Renderer(), "Particles"));

			// Decision 3G (amended at the W59.3 review): a Tile trail repeats its texture every TileLength (1.2 m, half the
			// ribbon): the first half of each tile bright (x = -0.9 and +0.3 m, pixels 15 and 37), the second dark (x = -0.3 and
			// +0.9 m, pixels 26 and 48).
			snapshot.Trails.front().TextureMode = RenderTrailTextureMode::Tile;
			snapshot.Trails.front().TileLength = 1.2f;
			snapshot.FrameIndex = 121;
			const Image tiled = fixture.Render(snapshot);
			for (const uint32_t x : { 15U, 37U })
			{
				CAPTURE(x);
				CHECK(Pixel(tiled, x, Centre).r > 200);
			}
			for (const uint32_t x : { 26U, 48U })
			{
				CAPTURE(x);
				CHECK(Pixel(tiled, x, Centre).r < bright.r - 60);
			}
			snapshot.Trails.front().TextureMode = RenderTrailTextureMode::Stretch;

			// A blue particle in front of the ribbon's middle (z = -2), drawn before the trail, which covers it: a solid square (the
			// built-in white texture, not the particle texture's soft disc).
			snapshot.Particles.push_back(
				ParticleItem{ .Position = glm::vec3(0.0f, 0.0f, -2.0f), .Size = 0.6f, .Color = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f) });
			snapshot.ParticleEmitters.push_back(
				ParticleEmitterItem{ .Texture = BuiltinAssetHandles::WhiteTexture, .First = 0, .Count = 1, .Entity = UUID(6) });
			snapshot.FrameIndex = 122;
			const Image covered = fixture.Render(snapshot);
			const glm::ivec3 middle = Pixel(covered, Centre, Centre);
			CHECK(middle.r > 150);
			CHECK(middle.b < 40);
			// The particle (about 8 pixels either side at 2 m) beyond the ribbon's width (about 5.5 at 3 m) still shows.
			CHECK(Pixel(covered, Centre, Centre + 7).b > 150);

			// A white fog over the view lightens the ribbon toward its colour.
			snapshot.Particles.clear();
			snapshot.ParticleEmitters.clear();
			snapshot.Fog = RenderFog{ .Enabled = true, .Color = glm::vec3(1.0f), .Density = 0.2f, .MaxOpacity = 1.0f, .FogSkybox = false };
			snapshot.FrameIndex = 123;
			const glm::ivec3 fogged = Pixel(fixture.Render(snapshot), 21, Centre);
			CHECK(fogged.g > bright.g + 40);
			CHECK(fogged.b > bright.b + 40);

			// The W59.3 review: a segment's colour runs from its head point's (its top corners) to its tail point's (its bottom
			// corners, EndColor): one white segment from a red head at x = -1.2 to a blue tail at +1.2.
			snapshot.Fog = RenderFog{};
			constexpr glm::vec4 Red(1.0f, 0.0f, 0.0f, 1.0f);
			constexpr glm::vec4 Blue(0.0f, 0.0f, 1.0f, 1.0f);
			snapshot.TrailPoints.clear();
			snapshot.TrailPoints.push_back(
				TrailPointItem{ .Position = glm::vec3(-1.2f, 0.0f, -3.0f), .Width = 0.6f, .Color = Red, .Distance = 0.0f });
			snapshot.TrailPoints.push_back(
				TrailPointItem{ .Position = glm::vec3(1.2f, 0.0f, -3.0f), .Width = 0.6f, .Color = Blue, .Distance = 2.4f });
			snapshot.Trails.clear();
			snapshot.Trails.push_back(TrailItem{ .Entity = UUID(5), .First = 0, .Count = 2 });
			snapshot.FrameIndex = 124;
			const Image graded = fixture.Render(snapshot);
			const glm::ivec3 headward = Pixel(graded, 21, Centre);
			const glm::ivec3 tailward = Pixel(graded, 43, Centre);
			const glm::ivec3 midway = Pixel(graded, Centre, Centre);
			CHECK(headward.r > headward.b + 40);
			CHECK(tailward.b > tailward.r + 40);
			CHECK(midway.r > 60);
			CHECK(midway.b > 60);

			// The W59.3 review: a mirror view draws the trails through its own camera. The fixture's quad is a mirror at z = -3
			// (as the NoDecals case's), and a red trail behind the camera (z = +1), which the main view culls, shows in it; the
			// snapshot holds no particle.
			RenderSnapshot mirrored = MakeSnapshot(fixture, RenderDebugView::Lit, 125);
			mirrored.Meshes.front().Materials = { MirrorMaterial };
			mirrored.PlanarReflections.push_back(PlanarReflectionItem{ .World = mirrored.Meshes.front().World, .Entity = UUID(900) });
			const glm::ivec3 unreflected = Pixel(fixture.Render(mirrored), Centre, Centre);
			for (const float x : { -1.2f, 0.0f, 1.2f })
			{
				mirrored.TrailPoints.push_back(
					TrailPointItem{ .Position = glm::vec3(x, 0.0f, 1.0f), .Width = 0.6f, .Color = Red, .Distance = x + 1.2f });
			}
			mirrored.Trails.push_back(TrailItem{ .Entity = UUID(5), .First = 0, .Count = 3 });
			mirrored.FrameIndex = 126;
			CHECK(Pixel(fixture.Render(mirrored), Centre, Centre).r > unreflected.r + 60);

			// The W59.4 review: in pixel-art mode the quads are point-sampled, a Tile trail's wrapping sampler too, so along the
			// ribbon every pixel takes one of its texture's two colours and none between them (a linear sampler blends them at
			// each texel row's edge and at each tile's seam).
			RenderSnapshot pixelArt = MakeSnapshot(fixture, RenderDebugView::Lit, 127);
			pixelArt.Meshes.clear();
			pixelArt.PickTable.clear();
			pixelArt.Output.PixelArt = true;
			for (const float x : { -1.2f, 0.0f, 1.2f })
			{
				pixelArt.TrailPoints.push_back(
					TrailPointItem{ .Position = glm::vec3(x, 0.0f, -3.0f), .Width = 0.6f, .Color = Red, .Distance = x + 1.2f });
			}
			pixelArt.Trails.push_back(TrailItem{ .Entity = UUID(5),
				.First = 0,
				.Count = 3,
				.Texture = TrailTexture,
				.TextureMode = RenderTrailTextureMode::Tile,
				.TileLength = 1.2f });
			const Image crisp = fixture.Render(pixelArt);
			std::vector<int> reds;
			for (uint32_t x = 14; x <= 50; ++x)
			{
				const int red = Pixel(crisp, x, Centre).r;
				if (std::ranges::find(reds, red) == reds.end())
					reds.push_back(red);
			}
			CAPTURE(reds.size());
			CHECK(reds.size() == 2);
		}
	}

}
