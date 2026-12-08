#include "TestsPCH.h"

#include "Engine/Renderer/TerrainPass.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/Fog.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/SkyAtmosphere.h"
#include "Engine/Renderer/TerrainLod.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Shared/EnvironmentConstants.h"
#include "Support/BindingSetCreationFails.h"
#include "Support/BufferCreationFails.h"
#include "Support/DeviceLossTest.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/RenderReference.h"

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
#include <limits>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

// The terrain passes (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 22, stream T-C; Renderer/TerrainPass.h):
// TerrainDepthNormal and TerrainForward driven by synthetic snapshots over in-memory heightfields. The GPU half of the
// acceptance "LOD seams are crack-free" ("SceneRenderer: a terrain whose chunks change level shows no gap") and the terrain's
// loss test of the recreation protocol (decision 29) live here, with MakeTerrainConstants' CPU case.

namespace Engine {

	// The terrain shader has a slot for every layer a Terrain holds (Renderer cannot include the component's header), and blends
	// a Triplanar layer over the band the component describes (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision
	// 3F).
	static_assert(MaxTerrainShaderLayers == MaxTerrainLayers);
	static_assert(TerrainShaderTriplanarBlendDegrees == TerrainTriplanarBlendDegrees);

	namespace {

		constexpr AssetHandle HeightfieldHandle{ 0x9b01 };
		constexpr AssetHandle SplatHandle{ 0x9b02 };
		constexpr UUID TerrainEntity{ 0x7e44 };
		// The clear colour, which no terrain pixel of these scenes takes: a terrain shades its green or blue layers.
		constexpr glm::vec3 ClearColor{ 1.0f, 0.0f, 1.0f };

		// A bumpy heightfield of `resolution` samples a side: two crossing triangle waves of a few cells each, so every chunk's
		// edges climb and fall and a crack between two levels would open onto the background.
		AssetRef<Asset> MakeBumpyHeightfield(uint32_t resolution)
		{
			HeightfieldData heightfield = MakeFlatHeightfield(resolution);
			for (uint32_t z = 0; z < resolution; ++z)
			{
				for (uint32_t x = 0; x < resolution; ++x)
				{
					const int waveX = std::abs(static_cast<int>((x * 37) % 22) - 11);
					const int waveZ = std::abs(static_cast<int>((z * 23) % 18) - 9);
					heightfield.Heights[x + static_cast<size_t>(resolution) * z] = static_cast<uint16_t>(waveX * 3000 + waveZ * 3000);
				}
			}
			return CreateRef<HeightfieldData>(std::move(heightfield));
		}

		// A `width` x `height` RGBA8 data texture (Usage Linear, as splat maps are) whose texel (x, y) is `texel(x, y)`.
		template<typename TexelFunction>
		AssetRef<Asset> MakeSplatMap(uint32_t width, uint32_t height, const TexelFunction& texel)
		{
			TextureData texture;
			texture.Format = TextureFormat::RGBA8Unorm;
			texture.Width = width;
			texture.Height = height;
			texture.Mips.push_back({ .Width = width, .Height = height, .Offset = 0, .Size = static_cast<uint64_t>(width) * height * 4 });
			texture.Pixels.resize(static_cast<size_t>(width) * height * 4);
			for (uint32_t y = 0; y < height; ++y)
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					const glm::u8vec4 value = texel(x, y);
					for (glm::length_t channel = 0; channel < 4; ++channel)
						texture.Pixels[(static_cast<size_t>(y) * width + x) * 4 + static_cast<size_t>(channel)] = std::byte{ value[channel] };
				}
			}
			return CreateRef<TextureData>(std::move(texture));
		}

		// The fixture's snapshot with the meshes and the pick table emptied, a camera at `eye` looking at `target` (a
		// perspective of `verticalFov` degrees, or an orthographic one `halfHeight` metres high), a sun, a grey ambient and the
		// magenta clear colour, and one terrain of `size` metres and `heightScale` over the published heightfield, two layers
		// (green and blue), no splat map.
		RenderSnapshot MakeTerrainSnapshot(Test::SceneRendererIntegrationFixture& fixture, RenderProjection projection, const glm::vec3& eye,
			const glm::vec3& target, float verticalFov, float halfHeight, float size, float heightScale)
		{
			RenderSnapshot snapshot = fixture.Snapshot(projection);
			snapshot.Meshes.clear();
			snapshot.PickTable.clear();
			CameraData& camera = snapshot.Camera;
			camera.Position = eye;
			const glm::vec3 forward = glm::normalize(target - eye);
			const glm::vec3 up = std::abs(forward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
			camera.View = glm::lookAt(eye, target, up);
			camera.VerticalFov = verticalFov;
			camera.OrthographicSize = halfHeight;
			camera.NearClip = 0.1f;
			camera.FarClip = 1000.0f;
			camera.Projection = ComputeReverseZProjection(projection, verticalFov, halfHeight, 0.1f, 1000.0f, camera.ViewportWidth, camera.ViewportHeight);
			camera.ClearColor = ClearColor;
			snapshot.Lights = { LightData{ .Type = RenderLightType::Directional, .Color = glm::vec3(1.0f), .Intensity = 0.6f, .Direction = glm::normalize(glm::vec3(0.3f, -1.0f, 0.2f)), .CastShadows = false } };
			snapshot.Environment = RenderEnvironment{ .Environment = {}, .Intensity = 1.0f, .ShowSkybox = false, .FallbackColor = glm::vec3(0.2f) };
			snapshot.Post.ExposureEV = 0.0f;
			TerrainItem terrain;
			terrain.Heightfield = HeightfieldHandle;
			terrain.Size = glm::vec2(size);
			terrain.HeightScale = heightScale;
			terrain.Layers = { TerrainLayerItem{ .Tint = glm::vec3(0.2f, 0.7f, 0.25f), .Tiling = 3.0f, .Roughness = 0.8f },
				TerrainLayerItem{ .Tint = glm::vec3(0.15f, 0.2f, 0.8f), .Tiling = 5.0f, .Roughness = 0.4f } };
			terrain.Entity = TerrainEntity;
			terrain.PickId = 1;
			snapshot.PickTable = { TerrainEntity };
			snapshot.Terrains.push_back(std::move(terrain));
			return snapshot;
		}

		glm::ivec3 GetPixel(const Image& image, uint32_t x, uint32_t y)
		{
			return { Test::SceneRendererIntegrationFixture::Channel(image, x, y, 0), Test::SceneRendererIntegrationFixture::Channel(image, x, y, 1),
				Test::SceneRendererIntegrationFixture::Channel(image, x, y, 2) };
		}

		// Records one render of `snapshot` and returns its status (the fixture's Submit requires success).
		Status SubmitAllowingErrors(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture, const RenderSnapshot& snapshot)
		{
			Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
			REQUIRE(list.has_value());
			(*list)->open();
			const Status rendered = fixture.Renderer().Render(**list, snapshot);
			(*list)->close();
			fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(**list));
			return rendered;
		}

	}

	TEST_SUITE("Renderer")
	{
		// MakeTerrainConstants: the placement, the layers (one white one without any) and the flags.
		TEST_CASE("TerrainPass: a terrain's constants place its samples and pack its layers")
		{
			TerrainItem terrain;
			terrain.World = glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f)), glm::vec3(-1.0f, 1.0f, 1.0f));
			terrain.Size = glm::vec2(64.0f, 32.0f);
			terrain.HeightScale = 10.0f;
			terrain.Layers = { TerrainLayerItem{ .Tint = glm::vec3(0.5f), .Tiling = 2.0f, .Roughness = 0.3f, .Metallic = 0.6f },
				TerrainLayerItem{ .Tiling = 0.0f, .Roughness = 2.0f, .Metallic = -1.0f, .Triplanar = true } };
			terrain.ReceiveShadows = false;
			terrain.PickId = 7;
			const TerrainConstants reset = MakeTerrainConstants(terrain, 129, RenderDebugView::Albedo, true, 0b10, 0b10);
			CHECK(reset.World == terrain.World);
			CHECK(reset.CellSize == glm::vec2(0.5f, 0.25f));
			CHECK(reset.InverseSize == glm::vec2(1.0f / 64.0f, 1.0f / 32.0f));
			CHECK(reset.HeightScale == 10.0f);
			CHECK(reset.Resolution == 129);
			CHECK(reset.LayerCount == 2);
			CHECK(reset.LayerTints[0] == glm::vec4(0.5f, 0.5f, 0.5f, 0.5f));
			CHECK(reset.LayerSurfaces[0] == glm::vec4(0.3f, 0.6f, 0.0f, 0.0f));
			// A Tiling that is not positive takes the default (4 m); Roughness and Metallic are clamped to [0, 1]; the second
			// layer has a normal map of its own (ADR 0067 item 7), a two-channel one.
			CHECK(reset.LayerTints[1] == glm::vec4(1.0f, 1.0f, 1.0f, 0.25f));
			CHECK(reset.LayerSurfaces[1] == glm::vec4(1.0f, 0.0f, 1.0f, 1.0f));
			CHECK(reset.LayerTints[2] == glm::vec4(0.0f));
			CHECK(reset.Flags == (TerrainFlagSplatMap | TerrainFlagMirrored));
			CHECK(reset.PickId == 7);
			CHECK(reset.DebugView == static_cast<uint32_t>(RenderDebugView::Albedo));
			// M54 (decision 3F): the Triplanar layers' bits and the cosine of TriplanarSlope (50 degrees by default; clamped to
			// [0, 89], the default when not finite); the second splat map's flag only beside the first map.
			CHECK(reset.TriplanarLayers == 0b10);
			CHECK(reset.TriplanarSlope == std::cos(glm::radians(50.0f)));
			CHECK(MakeTerrainConstants(terrain, 129, RenderDebugView::Lit, true, 0, 0, false, true).Flags
				== (TerrainFlagSplatMap | TerrainFlagMirrored | TerrainFlagSplatMap2));
			CHECK(MakeTerrainConstants(terrain, 129, RenderDebugView::Lit, false, 0, 0, true, true).Flags == (TerrainFlagMirrored | TerrainFlagHoles));
			terrain.TriplanarSlope = 120.0f;
			CHECK(MakeTerrainConstants(terrain, 129, RenderDebugView::Lit, true, 0, 0).TriplanarSlope == std::cos(glm::radians(89.0f)));
			terrain.TriplanarSlope = -5.0f;
			CHECK(MakeTerrainConstants(terrain, 129, RenderDebugView::Lit, true, 0, 0).TriplanarSlope == 1.0f);
			terrain.TriplanarSlope = std::numeric_limits<float>::quiet_NaN();
			CHECK(MakeTerrainConstants(terrain, 129, RenderDebugView::Lit, true, 0, 0).TriplanarSlope == std::cos(glm::radians(50.0f)));

			terrain.Layers.clear();
			terrain.World = glm::mat4(1.0f);
			terrain.ReceiveShadows = true;
			const TerrainConstants moved = MakeTerrainConstants(terrain, 33, RenderDebugView::Lit, false, 0, 0);
			// Without layers, one white layer of TerrainLayerItem's defaults.
			CHECK(moved.LayerCount == 1);
			CHECK(moved.LayerTints[0] == glm::vec4(1.0f, 1.0f, 1.0f, 0.25f));
			CHECK(moved.LayerSurfaces[0] == glm::vec4(0.9f, 0.0f, 0.0f, 0.0f));
			CHECK(moved.Flags == TerrainFlagReceiveShadows);
			CHECK(moved.DebugView == static_cast<uint32_t>(RenderDebugView::Lit));
			// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3E; the W59.2 review's finding 3): a terrain tagged
			// NoDecals (ReceiveDecals false) takes TerrainFlagNoDecals, and one that receives decals (above) does not.
			terrain.ReceiveDecals = false;
			CHECK(MakeTerrainConstants(terrain, 33, RenderDebugView::Lit, false, 0, 0).Flags == (TerrainFlagReceiveShadows | TerrainFlagNoDecals));
		}

		// The acceptance "LOD seams are crack-free" on the GPU: a bumpy terrain seen from just above, its chunks at several
		// levels (a small LodBias), shows the terrain at every pixel whose ray reaches the ground inside the terrain's extent: a
		// crack between two levels, or a pixel the forward pass's equal-depth test lost, would show the magenta clear colour.
		TEST_CASE("SceneRenderer: a terrain whose chunks change level shows no gap" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Width = 256;
			constexpr uint32_t Height = 160;
			Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
			constexpr uint32_t Resolution = 257;
			fixture.Assets().Publish(HeightfieldHandle, MakeBumpyHeightfield(Resolution));
			constexpr float Size = 256.0f;
			constexpr float HeightScale = 6.0f;
			const glm::vec3 eye(128.0f, 9.0f, 200.0f);
			RenderSnapshot snapshot =
				MakeTerrainSnapshot(fixture, RenderProjection::Perspective, eye, glm::vec3(128.0f, 0.0f, 150.0f), 75.0f, 1.0f, Size, HeightScale);
			snapshot.Terrains.front().LodBias = 0.25f;

			// The levels the view sees differ: chunks near the camera are finer than those farther away.
			const TerrainLodLayout layout = ComputeTerrainLodLayout(Resolution);
			const std::vector<uint32_t> lods = SelectTerrainLods(layout, { .Size = glm::vec2(Size), .HeightScale = HeightScale }, eye, 0.25f);
			CHECK(std::set<uint32_t>(lods.begin(), lods.end()).size() >= 3);

			const Image image = fixture.Render(snapshot);
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			const RenderPassStats* prepass = Test::SceneRendererIntegrationFixture::FindPass(stats, "TerrainDepthNormal");
			const RenderPassStats* forward = Test::SceneRendererIntegrationFixture::FindPass(stats, "TerrainForward");
			REQUIRE(prepass != nullptr);
			REQUIRE(forward != nullptr);
			CHECK(prepass->DrawCalls > 0);
			CHECK(forward->DrawCalls == prepass->DrawCalls);

			// Every pixel whose centre's ray meets the ground plane inside the terrain (with a margin from its edges) crosses the
			// terrain's surface first, since the camera is above the surface and inside its extent.
			constexpr float Margin = 2.0f;
			uint32_t inside = 0;
			uint32_t gaps = 0;
			for (uint32_t y = 0; y < Height; ++y)
			{
				for (uint32_t x = 0; x < Width; ++x)
				{
					const Result<RenderRay> ray = ComputeViewPixelRay(snapshot.Camera, x, y);
					REQUIRE(ray.has_value());
					if (ray->Direction.y >= -1e-3f)
						continue;
					const glm::vec3 ground = ray->Origin + ray->Direction * (-ray->Origin.y / ray->Direction.y);
					if (ground.x < Margin || ground.x > Size - Margin || ground.z < Margin || ground.z > Size - Margin)
						continue;
					++inside;
					if (GetPixel(image, x, y) == glm::ivec3(255, 0, 255))
						++gaps;
				}
			}
			CHECK(inside > Width * Height / 4); // most of the ground the view sees
			CHECK(gaps == 0);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3D): a terrain whose heightfield has holes draws with the
		// TERRAIN_HOLES pipelines, which drop every fragment of a hole triangle by the full-resolution rule at every level: a
		// pixel whose ray passes the hole's column (its crossings of the terrain's top and bottom planes both inside the hole,
		// with a margin) shows what lies behind it (the clear colour), and around the hole, where chunks of several levels meet,
		// no pixel whose ray never meets the hole's column opens onto the background.
		TEST_CASE("TerrainPass: a hole shows what lies behind it, with no crack where levels meet beside it" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t Width = 256;
			constexpr uint32_t Height = 160;
			Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
			constexpr uint32_t Resolution = 257;
			// The bumpy heightfield with the samples of [96, 160] x [130, 170] holes: one metre a cell.
			const AssetRef<HeightfieldData> bumpy = AssetCast<HeightfieldData>(MakeBumpyHeightfield(Resolution));
			REQUIRE(bumpy != nullptr);
			HeightfieldData holed = *bumpy;
			holed.Holes.assign(static_cast<size_t>(Resolution) * Resolution, 0);
			const glm::uvec2 holeMin(96, 130);
			const glm::uvec2 holeMax(160, 170);
			for (uint32_t z = holeMin.y; z <= holeMax.y; ++z)
			{
				for (uint32_t x = holeMin.x; x <= holeMax.x; ++x)
					holed.Holes[x + static_cast<size_t>(Resolution) * z] = 1;
			}
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(std::move(holed)));
			constexpr float Size = 256.0f;
			constexpr float HeightScale = 6.0f;
			const glm::vec3 eye(128.0f, 30.0f, 215.0f);
			RenderSnapshot snapshot =
				MakeTerrainSnapshot(fixture, RenderProjection::Perspective, eye, glm::vec3(128.0f, 0.0f, 150.0f), 75.0f, 1.0f, Size, HeightScale);
			snapshot.Terrains.front().LodBias = 0.25f;
			// Several levels meet around the hole.
			const TerrainLodLayout layout = ComputeTerrainLodLayout(Resolution);
			const std::vector<uint32_t> lods = SelectTerrainLods(layout, { .Size = glm::vec2(Size), .HeightScale = HeightScale }, eye, 0.25f);
			CHECK(std::set<uint32_t>(lods.begin(), lods.end()).size() >= 3);

			const Image image = fixture.Render(snapshot);
			// The hole's triangles reach one cell past its samples; the margins keep the counted pixels clear of its stepped edge.
			const auto inHole = [&holeMin, &holeMax](const glm::vec3& point, float margin)
			{
				return point.x > static_cast<float>(holeMin.x) - 1.0f + margin && point.x < static_cast<float>(holeMax.x) + 1.0f - margin
					&& point.z > static_cast<float>(holeMin.y) - 1.0f + margin && point.z < static_cast<float>(holeMax.y) + 1.0f - margin;
			};
			// Whether the ray's stretch between the terrain's top and bottom planes, from `top` to `bottom`, meets the hole's
			// column widened by `margin` (its X and Z slabs clipped in turn): a ray that does may pass through the hole, even with
			// both ends outside it.
			const auto crossesHole = [&holeMin, &holeMax](const glm::vec3& top, const glm::vec3& bottom, float margin)
			{
				const std::array<std::pair<float, float>, 2> slabs = {
					std::pair{ static_cast<float>(holeMin.x) - 1.0f - margin, static_cast<float>(holeMax.x) + 1.0f + margin },
					std::pair{ static_cast<float>(holeMin.y) - 1.0f - margin, static_cast<float>(holeMax.y) + 1.0f + margin },
				};
				float enter = 0.0f;
				float leave = 1.0f;
				for (size_t axis = 0; axis < slabs.size(); ++axis)
				{
					const float from = axis == 0 ? top.x : top.z;
					const float delta = (axis == 0 ? bottom.x : bottom.z) - from;
					const auto [lower, upper] = slabs[axis];
					if (std::abs(delta) < 1e-6f)
					{
						if (from < lower || from > upper)
							return false;
						continue;
					}
					const float first = (lower - from) / delta;
					const float second = (upper - from) / delta;
					enter = std::max(enter, std::min(first, second));
					leave = std::min(leave, std::max(first, second));
				}
				return enter <= leave;
			};
			constexpr float Margin = 2.0f;
			// Each pixel's kind: 1 its ray passes the hole's column, 2 it meets the terrain around the hole, 0 neither.
			std::vector<uint8_t> kinds(static_cast<size_t>(Width) * Height, 0);
			uint32_t through = 0;
			uint32_t throughShown = 0;
			uint32_t around = 0;
			uint32_t gaps = 0;
			for (uint32_t y = 0; y < Height; ++y)
			{
				for (uint32_t x = 0; x < Width; ++x)
				{
					const Result<RenderRay> ray = ComputeViewPixelRay(snapshot.Camera, x, y);
					REQUIRE(ray.has_value());
					if (ray->Direction.y >= -1e-3f)
						continue;
					const glm::vec3 top = ray->Origin + ray->Direction * ((HeightScale - ray->Origin.y) / ray->Direction.y);
					const glm::vec3 bottom = ray->Origin + ray->Direction * (-ray->Origin.y / ray->Direction.y);
					const bool background = GetPixel(image, x, y) == glm::ivec3(255, 0, 255);
					if (inHole(top, Margin) && inHole(bottom, Margin))
					{
						++through;
						throughShown += background ? 1U : 0U;
						kinds[x + static_cast<size_t>(Width) * y] = 1;
						continue;
					}
					if (crossesHole(top, bottom, Margin))
						continue;
					if (bottom.x < Margin || bottom.x > Size - Margin || bottom.z < Margin || bottom.z > Size - Margin)
						continue;
					++around;
					gaps += background ? 1U : 0U;
					kinds[x + static_cast<size_t>(Width) * y] = 2;
				}
			}
			CHECK(through > 500);
			CHECK(throughShown == through);
			CHECK(around > Width * Height / 4);
			CHECK(gaps == 0);

			// The W54.2 review's finding 2: the picking prepass draws the hole variant too, so a pick through the hole finds what
			// lies behind it (nothing: id 0) and a pick around it the terrain's pick id.
			snapshot.Flags = RenderViewFlags::Picking;
			snapshot.FrameIndex += 1;
			fixture.Submit(snapshot);
			Readback readback(gpu.GetDevice());
			const Result<Image> ids = readback.ReadTexture(*fixture.Renderer().GetEntityIdTexture());
			REQUIRE_MESSAGE(ids.has_value(), ids.error().ToString());
			uint32_t pickedThrough = 0;
			uint32_t pickedAround = 0;
			for (uint32_t y = 0; y < Height; ++y)
			{
				for (uint32_t x = 0; x < Width; ++x)
				{
					uint32_t id = 0;
					std::memcpy(&id, ids->GetRow(y).data() + static_cast<size_t>(x) * sizeof(id), sizeof(id));
					const uint8_t kind = kinds[x + static_cast<size_t>(Width) * y];
					pickedThrough += kind == 1 && id == 0 ? 1U : 0U;
					pickedAround += kind == 2 && id == 1 ? 1U : 0U;
				}
			}
			CHECK(pickedThrough == through);
			CHECK(pickedAround == around);
		}

		// The splat map weighs the layers by its channels over their sum: the Albedo view of a terrain whose splat map is red
		// (layer 0) on its left half and green (layer 1) on its right shows the two layers' tints there.
		TEST_CASE("SceneRenderer: a terrain's splat map weighs its layers by their channels" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
			fixture.Assets().Publish(SplatHandle, MakeSplatMap(8, 8, [](uint32_t x, uint32_t /*y*/)
			{
				// Left half layer 0 (half weight each of red and alpha, alpha past the two layers weighing nothing), right half
				// layer 1.
				return x < 4 ? glm::u8vec4(128, 0, 0, 127) : glm::u8vec4(0, 255, 0, 0);
			}));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 16.0f, 32.0f, 4.0f);
			snapshot.Terrains.front().SplatMap = SplatHandle;
			snapshot.DebugView = RenderDebugView::Albedo;
			const Image image = fixture.Render(snapshot);
			// The camera looks down -Y with -Z up on the image, so local +X is to the right: the left quarter is layer 0's green,
			// the right quarter layer 1's blue (sRGB-encoded albedos).
			const glm::ivec3 left = GetPixel(image, 8, 32);
			const glm::ivec3 right = GetPixel(image, 56, 32);
			CHECK(left.y > left.z);
			CHECK(left.y > left.x);
			CHECK(right.z > right.y);
			CHECK(right.z > right.x);
			// Without the splat map, layer 0 alone everywhere.
			snapshot.Terrains.front().SplatMap = AssetHandle();
			snapshot.FrameIndex += 1;
			const Image unsplatted = fixture.Render(snapshot);
			CHECK(GetPixel(unsplatted, 56, 32) == left);
			CHECK(GetPixel(unsplatted, 8, 32) == left);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3F): eight layers, layers 4 to 7 weighed by the second
		// splat map. A flat terrain seen from above in the Albedo view, its eight layers' 1 x 1 base colour maps the eight corners
		// of the colour cube (layer i: red for bit 0, green for bit 1, blue for bit 2) under white tints, and the two maps weighing
		// layer i alone in the i-th eighth along local +X: each eighth shows its layer's map, so a base map bound to another
		// layer's slot (t2 to t5, t11 to t14) fails it. Layers 4 to 7 also have 1 x 1 normal maps tilted toward tangent +x, -x,
		// +y and -y (t15 to t18), which on this flat terrain lean the shading normal toward world +X, -X, -Z and +Z: the Normals
		// view shows each eighth's lean (the W54.3 review's finding 2). Without SplatMap2 the second half falls back to layer 0
		// (the first map weighs nothing there), and with six layers the last two eighths do.
		TEST_CASE("TerrainPass: eight layers draw where their two splat maps weigh them" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			constexpr AssetHandle Splat2Handle{ 0x9b04 };
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
			// Two texels an eighth, so the pixel read at an eighth's middle (2.25 m into it, the image's 0.5 m pixels never
			// centred on a texel) filters between texels of one layer, with no weight of the next layer's.
			fixture.Assets().Publish(SplatHandle, MakeSplatMap(16, 8, [](uint32_t x, uint32_t /*y*/)
			{
				glm::u8vec4 texel(0);
				if (x / 2 < 4)
					texel[static_cast<glm::length_t>(x / 2)] = 255;
				return texel;
			}));
			fixture.Assets().Publish(Splat2Handle, MakeSplatMap(16, 8, [](uint32_t x, uint32_t /*y*/)
			{
				glm::u8vec4 texel(0);
				if (x / 2 >= 4)
					texel[static_cast<glm::length_t>(x / 2 - 4)] = 255;
				return texel;
			}));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 16.0f, 32.0f, 4.0f);
			TerrainItem& terrain = snapshot.Terrains.front();
			terrain.Layers.clear();
			// Layer i's base colour, and layers 4 to 7's tangent-space normals (x and y of 191 or 65: about 30 degrees off).
			const std::array<glm::u8vec4, 4> tilts = { glm::u8vec4(191, 128, 238, 255), glm::u8vec4(65, 128, 238, 255), glm::u8vec4(128, 191, 238, 255),
				glm::u8vec4(128, 65, 238, 255) };
			for (uint32_t layer = 0; layer < 8; ++layer)
			{
				const glm::u8vec4 colour((layer & 1U) != 0 ? 230 : 26, (layer & 2U) != 0 ? 230 : 26, (layer & 4U) != 0 ? 230 : 26, 255);
				const AssetHandle baseColor{ 0x9b10 + static_cast<uint64_t>(layer) };
				fixture.Assets().Publish(baseColor, MakeSplatMap(1, 1, [colour](uint32_t /*x*/, uint32_t /*y*/)
				{
					return colour;
				}));
				TerrainLayerItem item{ .BaseColorMap = baseColor, .Tint = glm::vec3(1.0f), .Tiling = 4.0f };
				if (layer >= 4)
				{
					item.NormalMap = AssetHandle{ 0x9b20 + static_cast<uint64_t>(layer) };
					const glm::u8vec4 tilt = tilts[layer - 4];
					fixture.Assets().Publish(item.NormalMap, MakeSplatMap(1, 1, [tilt](uint32_t /*x*/, uint32_t /*y*/)
					{
						return tilt;
					}));
				}
				terrain.Layers.push_back(item);
			}
			terrain.SplatMap = SplatHandle;
			terrain.SplatMap2 = Splat2Handle;
			snapshot.DebugView = RenderDebugView::Albedo;
			// The layer an albedo shows: bit c set where channel c is bright (the sRGB-encoded 0.9 against 0.1).
			const auto layerAt = [](const Image& image, uint32_t eighth)
			{
				const glm::ivec3 pixel = GetPixel(image, 4 + 8 * eighth, 32);
				INFO("eighth ", eighth, ": (", pixel.x, ", ", pixel.y, ", ", pixel.z, ")");
				CHECK(std::min({ std::abs(pixel.x - 166), std::abs(pixel.y - 166), std::abs(pixel.z - 166) }) > 40);
				return (pixel.x > 166 ? 1U : 0U) | (pixel.y > 166 ? 2U : 0U) | (pixel.z > 166 ? 4U : 0U);
			};
			const Image eight = fixture.Render(snapshot);
			for (uint32_t eighth = 0; eighth < 8; ++eighth)
				CHECK(layerAt(eight, eighth) == eighth);

			// The Normals view (N * 0.5 + 0.5, encoded): layers 0 to 3 face straight up as layer 0 does; layers 4 to 7 lean their
			// red (world X) or blue (world Z) channel well above or below it, the tangent being +X and the bitangent -Z here.
			snapshot.DebugView = RenderDebugView::Normals;
			snapshot.FrameIndex += 1;
			const Image normals = fixture.Render(snapshot);
			snapshot.DebugView = RenderDebugView::Albedo;
			const glm::ivec3 up = GetPixel(normals, 4, 32);
			for (uint32_t eighth = 1; eighth < 4; ++eighth)
			{
				CAPTURE(eighth);
				const glm::ivec3 pixel = GetPixel(normals, 4 + 8 * eighth, 32);
				CHECK(std::abs(pixel.x - up.x) <= 2);
				CHECK(std::abs(pixel.z - up.z) <= 2);
			}
			// (eighth, channel, sign): layer 4 toward +X, 5 toward -X, 6 toward -Z, 7 toward +Z.
			const std::array<glm::ivec3, 4> leans = { glm::ivec3(4, 0, 1), glm::ivec3(5, 0, -1), glm::ivec3(6, 2, -1), glm::ivec3(7, 2, 1) };
			for (const glm::ivec3& lean : leans)
			{
				const glm::ivec3 pixel = GetPixel(normals, 4 + 8 * static_cast<uint32_t>(lean.x), 32);
				INFO("eighth ", lean.x, ": (", pixel.x, ", ", pixel.y, ", ", pixel.z, ") against (", up.x, ", ", up.y, ", ", up.z, ")");
				CHECK((pixel[lean.y] - up[lean.y]) * lean.z > 20);
				CHECK(std::abs(pixel[2 - lean.y] - up[2 - lean.y]) <= 2);
			}

			// Without the second map, layers 4 to 7 weigh nothing: the second half is layer 0's.
			terrain.SplatMap2 = AssetHandle();
			snapshot.FrameIndex += 1;
			const Image four = fixture.Render(snapshot);
			for (uint32_t eighth = 0; eighth < 8; ++eighth)
				CHECK(layerAt(four, eighth) == (eighth < 4 ? eighth : 0U));

			// With six layers, layers 6 and 7 weigh nothing.
			terrain.SplatMap2 = Splat2Handle;
			terrain.Layers.resize(6);
			snapshot.FrameIndex += 1;
			const Image six = fixture.Render(snapshot);
			for (uint32_t eighth = 0; eighth < 8; ++eighth)
				CHECK(layerAt(six, eighth) == (eighth < 6 ? eighth : 0U));
		}

		// M54 (decision 3F): a Triplanar layer is drawn from the side on faces steeper than TriplanarSlope. A 16 m cliff facing
		// local +X (a drop over 2 m: its vertex normals 76 to 83 degrees from up) seen from that side in the Albedo view, its one
		// layer's base map stripes along v (1 m apart at Tiling 8): drawn from above (Triplanar off, or a TriplanarSlope of 89
		// degrees past the cliff), v follows local Z, so the stripes run down the cliff and a column of the face is one colour;
		// drawn from the side (Triplanar, TriplanarSlope 50), v follows the height, so the stripes run across it and a row of the
		// face is one colour.
		TEST_CASE("TerrainPass: a Triplanar layer draws a cliff from the side past TriplanarSlope" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			constexpr AssetHandle StripesHandle{ 0x9b05 };
			HeightfieldData cliff = MakeFlatHeightfield(33);
			for (uint32_t z = 0; z < 33; ++z)
			{
				for (uint32_t x = 0; x < 33; ++x)
				{
					const uint16_t height = x <= 16 ? MaxHeightfieldSample : (x == 17 ? static_cast<uint16_t>(MaxHeightfieldSample / 2 + 1) : uint16_t{ 0 });
					cliff.Heights[x + 33 * static_cast<size_t>(z)] = height;
				}
			}
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(std::move(cliff)));
			fixture.Assets().Publish(StripesHandle, MakeSplatMap(1, 8, [](uint32_t /*x*/, uint32_t y)
			{
				return (y % 2) == 0 ? glm::u8vec4(255, 255, 255, 255) : glm::u8vec4(0, 0, 0, 255);
			}));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(40.0f, 8.0f, 16.0f),
				glm::vec3(0.0f, 8.0f, 16.0f), 60.0f, 10.0f, 32.0f, 16.0f);
			TerrainItem& terrain = snapshot.Terrains.front();
			terrain.Layers = { TerrainLayerItem{ .BaseColorMap = StripesHandle, .Tiling = 8.0f } };
			snapshot.DebugView = RenderDebugView::Albedo;
			// The spread of the face's red channel down a column (rows 12 to 52 of the screen's middle column, the cliff from
			// about 14 m down to 2 m) and along a row (columns 8 to 56 of the row at about 8 m).
			struct Spread
			{
				int Column = 0;
				int Row = 0;
			};
			const auto render = [&fixture, &snapshot]()
			{
				snapshot.FrameIndex += 1;
				const Image image = fixture.Render(snapshot);
				int columnLow = 255;
				int columnHigh = 0;
				for (uint32_t y = 12; y <= 52; ++y)
				{
					const int red = GetPixel(image, 32, y).x;
					columnLow = std::min(columnLow, red);
					columnHigh = std::max(columnHigh, red);
				}
				int rowLow = 255;
				int rowHigh = 0;
				for (uint32_t x = 8; x <= 56; ++x)
				{
					const int red = GetPixel(image, x, 32).x;
					rowLow = std::min(rowLow, red);
					rowHigh = std::max(rowHigh, red);
				}
				return Spread{ .Column = columnHigh - columnLow, .Row = rowHigh - rowLow };
			};
			const Spread above = render();
			INFO("from above: column ", above.Column, ", row ", above.Row);
			CHECK(above.Column <= 2);
			CHECK(above.Row > 100);
			terrain.Layers.front().Triplanar = true;
			terrain.TriplanarSlope = 50.0f;
			const Spread side = render();
			INFO("from the side: column ", side.Column, ", row ", side.Row);
			CHECK(side.Column > 100);
			CHECK(side.Row <= 2);
			// A TriplanarSlope past the cliff's steepest normal (83 degrees) draws it from above again.
			terrain.TriplanarSlope = 89.0f;
			const Spread steep = render();
			INFO("past its slope: column ", steep.Column, ", row ", steep.Row);
			CHECK(steep.Column <= 2);
			CHECK(steep.Row > 100);

			// The W54.3 review's finding 1: the side projections' orientation and tangent frames. A square mesa (samples x and z
			// in [4, 12] at 16 m, 1 m cells) has faces toward -X, +X and +Z about 83 degrees steep, drawn from the side alone by
			// a Triplanar layer at TriplanarSlope 50 and Tiling 16, over which no face's u or v wraps. Each face is seen square on
			// from outside, orthographically 20 m high, so a metre is 3.2 pixels, the face's centre at the image's.
			constexpr AssetHandle MesaHandle{ 0x9b06 };
			constexpr AssetHandle RampUHandle{ 0x9b07 };
			constexpr AssetHandle RampVHandle{ 0x9b08 };
			constexpr AssetHandle TiltXHandle{ 0x9b09 };
			constexpr AssetHandle TiltYHandle{ 0x9b0a };
			HeightfieldData mesa = MakeFlatHeightfield(33);
			for (uint32_t z = 4; z <= 12; ++z)
			{
				for (uint32_t x = 4; x <= 12; ++x)
					mesa.Heights[x + 33 * static_cast<size_t>(z)] = MaxHeightfieldSample;
			}
			fixture.Assets().Publish(MesaHandle, CreateRef<HeightfieldData>(std::move(mesa)));
			// Red rising with u (a 16 x 1 map) and with v (1 x 16), 8 to 248.
			fixture.Assets().Publish(RampUHandle, MakeSplatMap(16, 1, [](uint32_t x, uint32_t /*y*/)
			{
				return glm::u8vec4(static_cast<uint8_t>(8 + 16 * x), 0, 0, 255);
			}));
			fixture.Assets().Publish(RampVHandle, MakeSplatMap(1, 16, [](uint32_t /*x*/, uint32_t y)
			{
				return glm::u8vec4(static_cast<uint8_t>(8 + 16 * y), 0, 0, 255);
			}));
			// Normals tilted about 30 degrees toward tangent +x and toward tangent +y.
			fixture.Assets().Publish(TiltXHandle, MakeSplatMap(1, 1, [](uint32_t /*x*/, uint32_t /*y*/)
			{
				return glm::u8vec4(191, 128, 238, 255);
			}));
			fixture.Assets().Publish(TiltYHandle, MakeSplatMap(1, 1, [](uint32_t /*x*/, uint32_t /*y*/)
			{
				return glm::u8vec4(128, 191, 238, 255);
			}));
			uint64_t frame = snapshot.FrameIndex;
			const AssetHandle mesaHeightfield = MesaHandle;
			// The face toward `face` (+X, -X or +Z) rendered in `view` with one Triplanar layer of `baseColor` and `normalMap`.
			const auto renderFace = [&fixture, &frame, mesaHeightfield](const glm::vec3& face, AssetHandle baseColor, AssetHandle normalMap,
										RenderDebugView view)
			{
				const glm::vec3 centre(face.x > 0.0f ? 12.5f : (face.x < 0.0f ? 3.5f : 8.0f), 8.0f, face.z > 0.0f ? 12.5f : 8.0f);
				RenderSnapshot faceSnapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, centre + face * 30.0f, centre, 60.0f, 10.0f, 32.0f,
					16.0f);
				TerrainItem& item = faceSnapshot.Terrains.front();
				item.Heightfield = mesaHeightfield;
				item.Layers = { TerrainLayerItem{ .BaseColorMap = baseColor, .NormalMap = normalMap, .Tint = glm::vec3(1.0f), .Tiling = 16.0f, .Triplanar = true } };
				item.TriplanarSlope = 50.0f;
				faceSnapshot.DebugView = view;
				faceSnapshot.FrameIndex = ++frame;
				return fixture.Render(faceSnapshot);
			};
			// Seen from outside, u rises toward the screen's right and v downward on every face: red at (40, 32) above red at
			// (24, 32) (2.5 m either side of the centre along the face) for the u ramp, and red at (32, 48) above red at (32, 16)
			// (5 m below and above it) for the v ramp. A mirrored u or v fails; so do ZY and XY swapped, u then following the
			// face's depth, nearly constant across it.
			for (const glm::vec3& face : { glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f) })
			{
				CAPTURE(face.x);
				CAPTURE(face.z);
				const Image alongU = renderFace(face, RampUHandle, AssetHandle(), RenderDebugView::Albedo);
				const int left = GetPixel(alongU, 24, 32).x;
				const int right = GetPixel(alongU, 40, 32).x;
				INFO("u ramp: left ", left, ", right ", right);
				CHECK(right - left > 25);
				const Image alongV = renderFace(face, RampVHandle, AssetHandle(), RenderDebugView::Albedo);
				const int top = GetPixel(alongV, 32, 16).x;
				const int bottom = GetPixel(alongV, 32, 48).x;
				INFO("v ramp: top ", top, ", bottom ", bottom);
				CHECK(bottom - top > 25);
			}
			// The tangent frames, in the Normals view against the faces without a normal map: tangent +x is u's direction,
			// world -Z on the +X face (blue below) and +X on the +Z face (red above); tangent +y is up the face on both (green
			// above), the bitangent cross(normal, tangent).
			const glm::vec3 east(1.0f, 0.0f, 0.0f);
			const glm::vec3 south(0.0f, 0.0f, 1.0f);
			const glm::ivec3 eastFlat = GetPixel(renderFace(east, AssetHandle(), AssetHandle(), RenderDebugView::Normals), 32, 32);
			const glm::ivec3 southFlat = GetPixel(renderFace(south, AssetHandle(), AssetHandle(), RenderDebugView::Normals), 32, 32);
			const glm::ivec3 eastTiltX = GetPixel(renderFace(east, AssetHandle(), TiltXHandle, RenderDebugView::Normals), 32, 32);
			const glm::ivec3 southTiltX = GetPixel(renderFace(south, AssetHandle(), TiltXHandle, RenderDebugView::Normals), 32, 32);
			const glm::ivec3 eastTiltY = GetPixel(renderFace(east, AssetHandle(), TiltYHandle, RenderDebugView::Normals), 32, 32);
			const glm::ivec3 southTiltY = GetPixel(renderFace(south, AssetHandle(), TiltYHandle, RenderDebugView::Normals), 32, 32);
			INFO("+X face: flat (", eastFlat.x, ", ", eastFlat.y, ", ", eastFlat.z, "), +x (", eastTiltX.x, ", ", eastTiltX.y, ", ", eastTiltX.z, "), +y (",
				eastTiltY.x, ", ", eastTiltY.y, ", ", eastTiltY.z, ")");
			INFO("+Z face: flat (", southFlat.x, ", ", southFlat.y, ", ", southFlat.z, "), +x (", southTiltX.x, ", ", southTiltX.y, ", ", southTiltX.z,
				"), +y (", southTiltY.x, ", ", southTiltY.y, ", ", southTiltY.z, ")");
			CHECK(eastFlat.z - eastTiltX.z > 20);
			CHECK(southTiltX.x - southFlat.x > 20);
			CHECK(eastTiltY.y - eastFlat.y > 20);
			CHECK(southTiltY.y - southFlat.y > 20);
		}

		// ADR 0067 item 7: a layer without a normal map of its own binds FlatNormal, whose (128, 128, 255) decodes to (1/255,
		// 1/255, 1), 0.3 degrees off the terrain's normal toward its tangent (+X) and bitangent; such a layer shades with the
		// exact (0, 0, 1) instead (LayerSurfaces[i].w). A flat terrain seen straight down, lit only by a strong directional light
		// along it toward +X, receives none of it; a layer whose own normal map holds the same texel keeps the decode and catches
		// a little of the light (as both did before), the light tilted 3 degrees into the ground lights the map-less layer, and a
		// layer whose map names FlatNormal itself takes the exact normal too, as the empty slot that binds it does.
		TEST_CASE("SceneRenderer: a terrain layer without a normal map shades with the exact flat normal, so a light in its plane leaves it dark"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			constexpr AssetHandle FlatTexelHandle{ 0x9b03 };
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
			TextureData flat;
			flat.Format = TextureFormat::RGBA8Unorm;
			flat.Width = 1;
			flat.Height = 1;
			flat.Mips.push_back({ .Width = 1, .Height = 1, .Offset = 0, .Size = 4 });
			flat.Pixels = { std::byte{ 128 }, std::byte{ 128 }, std::byte{ 255 }, std::byte{ 255 } };
			fixture.Assets().Publish(FlatTexelHandle, CreateRef<TextureData>(std::move(flat)));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 16.0f, 32.0f, 4.0f);
			snapshot.Environment.FallbackColor = glm::vec3(0.0f);
			snapshot.Lights.front().Intensity = 100.0f;
			const auto centre = [&](AssetHandle normalMap, const glm::vec3& direction)
			{
				snapshot.Terrains.front().Layers.front().NormalMap = normalMap;
				snapshot.Lights.front().Direction = glm::normalize(direction);
				snapshot.FrameIndex += 1;
				const Image image = fixture.Render(snapshot);
				return GetPixel(image, 32, 32);
			};
			const glm::ivec3 inPlane = centre(AssetHandle(), glm::vec3(-1.0f, 0.0f, 0.0f));
			const glm::ivec3 ownMap = centre(FlatTexelHandle, glm::vec3(-1.0f, 0.0f, 0.0f));
			const glm::ivec3 tilted = centre(AssetHandle(), glm::vec3(-1.0f, -0.05f, 0.0f));
			const glm::ivec3 explicitFlat = centre(BuiltinAssetHandles::FlatNormalTexture, glm::vec3(-1.0f, 0.0f, 0.0f));
			INFO("in its plane (", inPlane.x, ", ", inPlane.y, ", ", inPlane.z, "); its own flat map (", ownMap.x, ", ", ownMap.y, ", ", ownMap.z,
				"); tilted into it (", tilted.x, ", ", tilted.y, ", ", tilted.z, "); naming FlatNormal (", explicitFlat.x, ", ", explicitFlat.y, ", ",
				explicitFlat.z, ")");
			CHECK(inPlane == glm::ivec3(0));
			CHECK(explicitFlat == glm::ivec3(0));
			CHECK(ownMap.y > 10);
			CHECK(tilted.y > 10);
		}

		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 6): the terrain's forward pass fogs its radiance as the meshes' does.
		// A flat terrain seen straight down by an orthographic camera 20 m above it: each pixel's fogged radiance is its clear
		// radiance blended toward the fog's colour by the oracle's amount at the point the pixel's ray meets the ground.
		TEST_CASE("SceneRenderer: a terrain is fogged as a mesh is" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 16.0f, 32.0f, 4.0f);
			const auto readSceneColor = [&gpu, &fixture]()
			{
				Readback readback(gpu.GetDevice());
				Result<Image> image = readback.ReadTexture(*fixture.Renderer().GetSceneColorTexture());
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				return std::move(*image);
			};
			const auto radiance = [](const Image& image, uint32_t x, uint32_t y)
			{
				std::array<uint16_t, 4> halves{};
				std::memcpy(halves.data(), image.GetRow(y).data() + static_cast<size_t>(x) * sizeof(halves), sizeof(halves));
				return glm::dvec3(Test::HalfToDouble(halves[0]), Test::HalfToDouble(halves[1]), Test::HalfToDouble(halves[2]));
			};
			fixture.Submit(snapshot);
			const Image clear = readSceneColor();
			snapshot.Fog = RenderFog{ .Enabled = true, .Color = glm::vec3(0.6f, 0.65f, 0.7f), .Density = 0.02f, .StartDistance = 2.0f, .MaxOpacity = 0.95f, .HeightDensity = 0.08f, .HeightFalloff = 0.3f, .BaseHeight = 1.0f };
			snapshot.FrameIndex += 1;
			fixture.Submit(snapshot);
			const Image fogged = readSceneColor();
			const FogConstants fog = MakeFogConstants(snapshot.Fog, snapshot.Camera, snapshot.Lights, GetSkyGlowLight(snapshot), EnvironmentConstants{}, true, false);
			uint32_t mismatched = 0;
			for (uint32_t y = 4; y < 60; ++y)
			{
				for (uint32_t x = 4; x < 60; ++x)
				{
					const Result<RenderRay> ray = ComputeViewPixelRay(snapshot.Camera, x, y);
					REQUIRE(ray.has_value());
					const glm::dvec3 origin(ray->Origin);
					const glm::dvec3 direction(ray->Direction);
					const glm::dvec4 reference = Test::EvaluateFog(fog, origin + direction * (-origin.y / direction.y));
					CHECK(reference.a > 0.3);
					const glm::dvec3 expected = radiance(clear, x, y) * (1.0 - reference.a) + glm::dvec3(reference) * reference.a;
					const glm::dvec3 actual = radiance(fogged, x, y);
					mismatched += glm::length(actual - expected) < 5e-3 + glm::length(expected) * 4e-3 ? 0U : 1U;
				}
			}
			CHECK(mismatched == 0);
		}

		// The picking prepass writes the terrain's pick id, and the stats count both terrain rows; a terrain whose heightfield is
		// missing draws nothing (reported once by the cache), and one with a world matrix that is not finite is a partial error
		// naming its entity while the others still draw.
		TEST_CASE("SceneRenderer: a terrain is picked by its pick id, and a missing heightfield or a non-finite world draws nothing"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(65, 1000)));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 8.0f, 32.0f, 4.0f);
			snapshot.Flags = RenderViewFlags::Picking;
			fixture.Submit(snapshot);
			{
				Readback readback(gpu.GetDevice());
				const Result<Image> ids = readback.ReadTexture(*fixture.Renderer().GetEntityIdTexture());
				REQUIRE_MESSAGE(ids.has_value(), ids.error().ToString());
				uint32_t id = 0;
				std::memcpy(&id, ids->GetRow(32).data() + 32 * sizeof(id), sizeof(id));
				CHECK(id == 1);
			}

			// A second terrain far below the first with a heightfield nobody published, and a third with a NaN in its world.
			TerrainItem missing = snapshot.Terrains.front();
			missing.Heightfield = AssetHandle(0x9bff);
			missing.Entity = UUID(0x7e45);
			TerrainItem broken = snapshot.Terrains.front();
			broken.World[3].y = std::numeric_limits<float>::quiet_NaN();
			broken.Entity = UUID(0x7e46);
			snapshot.Terrains.push_back(missing);
			snapshot.Terrains.push_back(broken);
			snapshot.FrameIndex += 1;
			Status rendered;
			{
				Test::ExpectLog reported(LogLevel::Error, "ASSET_MISSING");
				rendered = SubmitAllowingErrors(gpu.GetDevice(), fixture, snapshot);
				CHECK(reported.GetMatchCount() == 1);
			}
			REQUIRE_FALSE(rendered.has_value());
			CHECK(rendered.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(rendered.error().ToString().contains(UUID(0x7e46).ToString()));
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			const RenderPassStats* prepass = Test::SceneRendererIntegrationFixture::FindPass(stats, "TerrainDepthNormal");
			const RenderPassStats* forward = Test::SceneRendererIntegrationFixture::FindPass(stats, "TerrainForward");
			REQUIRE(prepass != nullptr);
			REQUIRE(forward != nullptr);
			// The first terrain alone: 65 samples are two chunks a side, all four in view.
			CHECK(prepass->DrawCalls == 4);
			CHECK(forward->DrawCalls == 4);
		}

		// TerrainDepthNormal's two M26 targets (decision 22): a terrain has no previous world, so its SceneVelocity is the
		// camera's motion alone, zero after a reset (no previous view-projection) and the projected shift of the camera's motion
		// otherwise; its SceneRoughness holds the forward pass's specular inputs, the sampled roughness in word 0's a and the
		// occlusion 1 (a terrain has no occlusion map) in word 1's x. Needs X-C's GetSceneVelocityTexture and
		// GetSceneRoughnessTexture (the W26.2 integration's tree).
		TEST_CASE("SceneRenderer: a terrain's prepass writes the camera's motion to SceneVelocity and its specular inputs to SceneRoughness"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(65, 1000)));
			// A flat terrain seen straight down by an orthographic camera 16 m across: 4 scene pixels per metre.
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 8.0f, 32.0f, 4.0f);
			const auto readMotion = [&gpu, &fixture](uint32_t x, uint32_t y)
			{
				nvrhi::ITexture* texture = fixture.Renderer().GetSceneVelocityTexture();
				REQUIRE(texture != nullptr);
				Readback readback(gpu.GetDevice());
				const Result<Image> image = readback.ReadTexture(*texture);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				std::array<uint16_t, 2> halves{};
				std::memcpy(halves.data(), image->GetRow(y).data() + static_cast<size_t>(x) * sizeof(halves), sizeof(halves));
				return glm::vec2(glm::unpackHalf1x16(halves[0]), glm::unpackHalf1x16(halves[1]));
			};
			fixture.Submit(snapshot);
			CHECK(readMotion(32, 32) == glm::vec2(0.0f));
			CHECK(readMotion(10, 50) == glm::vec2(0.0f));
			{
				Readback readback(gpu.GetDevice());
				const Result<Image> roughness = readback.ReadTexture(*fixture.Renderer().GetSceneRoughnessTexture());
				REQUIRE_MESSAGE(roughness.has_value(), roughness.error().ToString());
				std::array<uint32_t, 2> words{};
				std::memcpy(words.data(), roughness->GetRow(32).data() + 32 * sizeof(words), sizeof(words));
				// Layer 0's perceptual roughness 0.8 on a flat surface (no specular anti-aliasing widening): sqrt(alpha) = 0.8.
				CHECK(std::abs(static_cast<int>(words[0] >> 24) - 204) <= 1);
				CHECK(words[1] == 255U);
			}

			// The previous frame's camera 1 m further along -X: every point was 4 pixels further right then, so it moved 4 pixels
			// left (current minus previous).
			CameraData previous = snapshot.Camera;
			previous.View = glm::lookAt(glm::vec3(15.0f, 20.0f, 16.0f), glm::vec3(15.0f, 0.0f, 16.0f), glm::vec3(0.0f, 0.0f, -1.0f));
			snapshot.Camera.PreviousViewProjection = previous.Projection * previous.View;
			snapshot.FrameIndex += 1;
			fixture.Submit(snapshot);
			const glm::vec2 motion = readMotion(32, 32);
			CHECK(std::abs(motion.x - -4.0f) < 1e-2f);
			CHECK(std::abs(motion.y) < 1e-2f);
		}

		// M54's Layers8 fix (Docs/Decisions/0074-m54-terrain-for-islands.md): the eight-layer surface samples the base colour
		// maps in TerrainDepthNormal only where the blended Metallic is above 0, since SceneRoughness reads the base colour only
		// through F0. A flat terrain seen straight down, its one layer's 1 x 1 base colour map red: drawn by the eight-layer
		// surface (the layer Triplanar, never steep here), SceneRoughness's word 0 (the prefiltered radiance's multiplier, which
		// F0 colours, and the roughness) is the four-layer surface's, red with the layer metallic and grey (F0 0.04) without.
		// Then a dielectric red layer and a metallic green one weighed half and half (the M54 recheck's finding 1): F0 is
		// lerp(0.04, the blend of both base colours, 0.5), its red and green alike (0.27), as the four-layer surface writes it,
		// where a rule sampling only the metallic layer's base colour would leave its red at 0.045.
		TEST_CASE("TerrainPass: an eight-layer terrain's prepass writes the four-layer surface's specular inputs, a metallic layer's base colour included"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			constexpr AssetHandle RedHandle{ 0x9b30 };
			constexpr AssetHandle GreenHandle{ 0x9b31 };
			constexpr AssetHandle HalvesHandle{ 0x9b32 };
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(65, 1000)));
			fixture.Assets().Publish(RedHandle, MakeSplatMap(1, 1, [](uint32_t /*x*/, uint32_t /*y*/)
			{
				return glm::u8vec4(230, 26, 26, 255);
			}));
			fixture.Assets().Publish(GreenHandle, MakeSplatMap(1, 1, [](uint32_t /*x*/, uint32_t /*y*/)
			{
				return glm::u8vec4(26, 230, 26, 255);
			}));
			// Layers 0 and 1 weighed half and half.
			fixture.Assets().Publish(HalvesHandle, MakeSplatMap(1, 1, [](uint32_t /*x*/, uint32_t /*y*/)
			{
				return glm::u8vec4(128, 128, 0, 0);
			}));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 8.0f, 32.0f, 4.0f);
			const auto layer = [](AssetHandle baseColor, float metallic, bool triplanar)
			{
				return TerrainLayerItem{
					.BaseColorMap = baseColor, .Tint = glm::vec3(1.0f), .Tiling = 4.0f, .Roughness = 0.5f, .Metallic = metallic, .Triplanar = triplanar
				};
			};
			// Word 0's four bytes at the image's centre: the multiplier's red, green and blue, and the sampled roughness.
			const auto render = [&gpu, &fixture, &snapshot](std::vector<TerrainLayerItem> layers, AssetHandle splatMap)
			{
				TerrainItem& terrain = snapshot.Terrains.front();
				terrain.Layers = std::move(layers);
				terrain.SplatMap = splatMap;
				snapshot.FrameIndex += 1;
				fixture.Submit(snapshot);
				Readback readback(gpu.GetDevice());
				const Result<Image> roughness = readback.ReadTexture(*fixture.Renderer().GetSceneRoughnessTexture());
				REQUIRE_MESSAGE(roughness.has_value(), roughness.error().ToString());
				std::array<uint32_t, 2> words{};
				std::memcpy(words.data(), roughness->GetRow(32).data() + 32 * sizeof(words), sizeof(words));
				return glm::ivec4(static_cast<int>(words[0] & 0xFFU), static_cast<int>((words[0] >> 8) & 0xFFU), static_cast<int>((words[0] >> 16) & 0xFFU),
					static_cast<int>(words[0] >> 24));
			};
			const auto checkSame = [](const glm::ivec4& eight, const glm::ivec4& four)
			{
				INFO("eight layers (", eight.x, ", ", eight.y, ", ", eight.z, ", ", eight.w, "), four (", four.x, ", ", four.y, ", ", four.z, ", ", four.w, ")");
				for (glm::length_t channel = 0; channel < 4; ++channel)
					CHECK(std::abs(eight[channel] - four[channel]) <= 1);
			};
			const glm::ivec4 metallicFour = render({ layer(RedHandle, 1.0f, false) }, AssetHandle());
			const glm::ivec4 metallicEight = render({ layer(RedHandle, 1.0f, true) }, AssetHandle());
			CHECK(metallicFour.x > metallicFour.y + 100);
			checkSame(metallicEight, metallicFour);
			const glm::ivec4 dielectricFour = render({ layer(RedHandle, 0.0f, false) }, AssetHandle());
			const glm::ivec4 dielectricEight = render({ layer(RedHandle, 0.0f, true) }, AssetHandle());
			CHECK(std::abs(dielectricFour.x - dielectricFour.y) <= 1);
			checkSame(dielectricEight, dielectricFour);
			const glm::ivec4 blendFour = render({ layer(RedHandle, 0.0f, false), layer(GreenHandle, 1.0f, false) }, HalvesHandle);
			const glm::ivec4 blendEight = render({ layer(RedHandle, 0.0f, true), layer(GreenHandle, 1.0f, false) }, HalvesHandle);
			CHECK(std::abs(blendFour.x - blendFour.y) <= 1);
			checkSame(blendEight, blendFour);
		}

		// A terrain's constant buffer or a chunk mesh's buffer that cannot be created (out of memory) leaves that terrain or chunk
		// out of the render, whose first error is the Gpu one; nothing is kept half-made, so the next render makes and draws them.
		TEST_CASE("SceneRenderer: a terrain buffer that cannot be created leaves its terrain or chunk out with a Gpu error, and the next render draws them"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, 64, 64);
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(65, 1000)));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Orthographic, glm::vec3(16.0f, 20.0f, 16.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 8.0f, 32.0f, 4.0f);
			// A first render without the terrain makes the view's own buffers, so the failures below meet the terrain's alone.
			RenderSnapshot empty = snapshot;
			empty.Terrains.clear();
			fixture.Submit(empty);
			const auto terrainPass = [&fixture](std::string_view row)
			{
				const RenderStats stats = fixture.Renderer().GetRenderStats();
				const RenderPassStats* pass = Test::SceneRendererIntegrationFixture::FindPass(stats, row);
				return pass != nullptr ? pass->DrawCalls : 0U;
			};
			{
				Test::BufferCreationFails fails([](const VkBufferCreateInfo& info)
				{
					return (info.usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) != 0 && info.size == sizeof(TerrainConstants);
				});
				snapshot.FrameIndex += 1;
				const Status rendered = SubmitAllowingErrors(gpu.GetDevice(), fixture, snapshot);
				CHECK(fails.GetFailedCount() == 1);
				REQUIRE_FALSE(rendered.has_value());
				CHECK(rendered.error().GetCode() == ErrorCode::Gpu);
				CHECK(terrainPass("TerrainDepthNormal") == 0);
				CHECK(terrainPass("TerrainForward") == 0);
			}
			{
				Test::BufferCreationFails fails([](const VkBufferCreateInfo& info)
				{
					return (info.usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) != 0;
				});
				snapshot.FrameIndex += 1;
				const Status rendered = SubmitAllowingErrors(gpu.GetDevice(), fixture, snapshot);
				CHECK(fails.GetFailedCount() >= 1);
				REQUIRE_FALSE(rendered.has_value());
				CHECK(rendered.error().GetCode() == ErrorCode::Gpu);
				CHECK(terrainPass("TerrainDepthNormal") == 0);
				CHECK(terrainPass("TerrainForward") == 0);
			}
			snapshot.FrameIndex += 1;
			fixture.Submit(snapshot);
			CHECK(terrainPass("TerrainDepthNormal") == 4);
			CHECK(terrainPass("TerrainForward") == 4);
		}

		// The recreation protocol (decision 29): a loss drops the pass's pipelines (place 1), the view's chunk meshes, constants
		// and sets (place 2) and the heightfield's and the layers' mirrors (place 3); the first render after the recovery
		// makes them again and renders the same image.
		TEST_CASE("SceneRenderer: a device loss recreates the terrain's chunks and textures and renders the same image" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t ViewSize = 64;
			Test::SceneRendererIntegrationFixture fixture(gpu, ViewSize, ViewSize);
			fixture.Assets().Publish(HeightfieldHandle, MakeBumpyHeightfield(65));
			fixture.Assets().Publish(SplatHandle, MakeSplatMap(4, 4, [](uint32_t x, uint32_t y)
			{
				return (x + y) % 2 == 0 ? glm::u8vec4(255, 0, 0, 0) : glm::u8vec4(0, 255, 0, 0);
			}));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Perspective, glm::vec3(16.0f, 12.0f, 40.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 1.0f, 32.0f, 4.0f);
			snapshot.Terrains.front().SplatMap = SplatHandle;
			snapshot.Terrains.front().LodBias = 0.25f;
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
			// The terrain filled the view's centre: not the magenta clear colour.
			REQUIRE(report->Before.size() == static_cast<size_t>(ViewSize) * ViewSize * 4);
			const size_t centre = (static_cast<size_t>(ViewSize / 2) * ViewSize + ViewSize / 2) * 4;
			CHECK(std::to_integer<int>(report->Before[centre + 1]) > 0);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3E): a ground terrain (casting nothing) receives the
		// shadow of a ridge terrain under a low sun from -X: the ground past the ridge is darker than the ground before it, and
		// the TerrainShadows row drew the ridge's chunks; with the ridge's CastShadows false, or the ridge on a layer the camera
		// leaves out (so not drawn either), that ground is as bright as the lit ground and no terrain chunk casts.
		TEST_CASE("TerrainPass: a ridge's shadow falls across the ground behind it, and a terrain without CastShadows or off the camera's layers casts none" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t ViewSize = 128;
			Test::SceneRendererIntegrationFixture fixture(gpu, ViewSize, ViewSize);
			constexpr AssetHandle RidgeHandle{ 0x9b54 };
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(65)));
			// A tent 9 samples wide (8 m across), its middle sample at the full height.
			HeightfieldData ridge = MakeFlatHeightfield(9);
			for (uint32_t z = 0; z < 9; ++z)
			{
				for (uint32_t x = 0; x < 9; ++x)
				{
					const uint32_t fromEdge = std::min(x, 8U - x);
					ridge.Heights[x + 9 * static_cast<size_t>(z)] = static_cast<uint16_t>(fromEdge * (MaxHeightfieldSample / 4U));
				}
			}
			fixture.Assets().Publish(RidgeHandle, CreateRef<HeightfieldData>(ridge));
			// Looking straight down at the 64 m ground from 70 m.
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Perspective, glm::vec3(32.0f, 70.0f, 32.5f), glm::vec3(32.0f, 0.0f, 32.0f), 55.0f,
				1.0f, 64.0f, 1.0f);
			snapshot.Camera.LayerMask = 1U;
			TerrainItem& ground = snapshot.Terrains.front();
			ground.CastShadows = false;
			ground.LayerMask = 1U;
			ground.Layers = { TerrainLayerItem{ .Tint = glm::vec3(0.8f), .Tiling = 3.0f, .Roughness = 1.0f } };
			// The ridge: 8 m across X (x in [28, 36]) and 64 m along Z, 8 m tall at x = 32.
			TerrainItem ridgeItem = ground;
			ridgeItem.Heightfield = RidgeHandle;
			ridgeItem.World = glm::translate(glm::mat4(1.0f), glm::vec3(28.0f, 0.0f, 0.0f));
			ridgeItem.Size = glm::vec2(8.0f, 64.0f);
			ridgeItem.HeightScale = 8.0f;
			ridgeItem.CastShadows = true;
			ridgeItem.PickId = 0;
			snapshot.Terrains.push_back(ridgeItem);
			// A low sun from -X, 17 degrees up: the ridge's crest shades the ground to about x = 58.
			LightData lowSun{ .Type = RenderLightType::Directional, .Color = glm::vec3(1.0f), .Intensity = 1.0f };
			lowSun.Direction = glm::normalize(glm::vec3(1.0f, -0.3f, 0.0f));
			lowSun.CastShadows = true;
			snapshot.Lights = { lowSun };
			// The mean and the least green of the pixels whose X lies in [minX, maxX] metres and Z in [minZ, maxZ] on the ground's
			// plane, seen from straight above.
			struct Green
			{
				double Mean = 0.0;
				int Least = 255;
			};
			const auto measureGreen = [](const Image& image, float minX, float maxX, float minZ, float maxZ)
			{
				double sum = 0.0;
				uint32_t count = 0;
				Green green;
				for (uint32_t y = 0; y < ViewSize; ++y)
				{
					for (uint32_t x = 0; x < ViewSize; ++x)
					{
						// The view spans about 2 * 70 * tan(27.5 degrees) = 72.9 m around (32, 32).
						const float worldX = 32.0f + (static_cast<float>(x) + 0.5f - ViewSize / 2.0f) * (72.9f / ViewSize);
						const float worldZ = 32.0f + (static_cast<float>(y) + 0.5f - ViewSize / 2.0f) * (72.9f / ViewSize);
						if (worldX < minX || worldX > maxX || worldZ < minZ || worldZ > maxZ)
							continue;
						sum += GetPixel(image, x, y).y;
						green.Least = std::min(green.Least, GetPixel(image, x, y).y);
						++count;
					}
				}
				REQUIRE(count > 20);
				green.Mean = sum / count;
				return green;
			};
			// The mean green over z in [12, 52].
			const auto meanGreen = [&measureGreen](const Image& image, float minX, float maxX)
			{
				return measureGreen(image, minX, maxX, 12.0f, 52.0f).Mean;
			};
			const Image cast = fixture.Render(snapshot);
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.TerrainShadowChunks > 0);
			CHECK(stats.TerrainShadowDraws > 0);
			CHECK(stats.TerrainChunks > 0);
			const double lit = meanGreen(cast, 6.0f, 22.0f);
			const double shaded = meanGreen(cast, 40.0f, 52.0f);
			INFO("lit ", lit, " shaded ", shaded);
			CHECK(lit > 40.0);
			CHECK(shaded < 0.7 * lit);

			// The W54.2 review's finding 3 (ADR 0074's Risks, "Self-shadowing"): the ground casting too, as a new terrain does,
			// shadows itself without acne: its lit band keeps its brightness, every pixel of it lit, the ridge's shadow stays, and
			// the ridge's own sunlit slope (its normal 63 degrees from up, facing the sun) is lit everywhere, brighter than the
			// ground the sun grazes, while its far slope faces away.
			snapshot.Terrains[0].CastShadows = true;
			++snapshot.FrameIndex;
			const Image selfShadowed = fixture.Render(snapshot);
			const Green groundLit = measureGreen(selfShadowed, 8.0f, 20.0f, 14.0f, 50.0f);
			const Green sunlitSlope = measureGreen(selfShadowed, 29.0f, 31.0f, 14.0f, 50.0f);
			const Green farSlope = measureGreen(selfShadowed, 33.0f, 35.0f, 14.0f, 50.0f);
			INFO("self-shadowed: ground ", groundLit.Mean, " (least ", groundLit.Least, "), sunlit slope ", sunlitSlope.Mean, " (least ", sunlitSlope.Least,
				"), far slope ", farSlope.Mean);
			CHECK(groundLit.Mean > 0.95 * lit);
			CHECK(groundLit.Least > 0.9 * groundLit.Mean);
			CHECK(meanGreen(selfShadowed, 40.0f, 52.0f) < 0.7 * lit);
			CHECK(sunlitSlope.Mean > groundLit.Mean);
			CHECK(sunlitSlope.Least > 0.9 * sunlitSlope.Mean);
			CHECK(farSlope.Mean < 0.7 * groundLit.Mean);
			snapshot.Terrains[0].CastShadows = false;

			// The W54.2 review's finding 2: a hole across the ridge (every sample of its row at z = 32 m, so its triangles over z
			// in [24, 40] m) lets the sun through: the ground behind it is lit there and shaded either side.
			HeightfieldData holedRidge = ridge;
			holedRidge.Holes.assign(holedRidge.Heights.size(), 0);
			for (uint32_t x = 0; x < 9; ++x)
				holedRidge.Holes[x + 9 * 4] = 1;
			fixture.Assets().Publish(RidgeHandle, CreateRef<HeightfieldData>(std::move(holedRidge)));
			++snapshot.FrameIndex;
			const Image holed = fixture.Render(snapshot);
			const double behindHole = measureGreen(holed, 42.0f, 52.0f, 27.0f, 37.0f).Mean;
			INFO("behind the hole ", behindHole);
			CHECK(behindHole > 0.95 * lit);
			CHECK(measureGreen(holed, 42.0f, 52.0f, 12.0f, 20.0f).Mean < 0.7 * lit);
			CHECK(measureGreen(holed, 42.0f, 52.0f, 44.0f, 52.0f).Mean < 0.7 * lit);
			fixture.Assets().Publish(RidgeHandle, CreateRef<HeightfieldData>(ridge));

			snapshot.Terrains[1].CastShadows = false;
			const Image uncast = fixture.Render(snapshot);
			CHECK(fixture.Renderer().GetRenderStats().TerrainShadowChunks == 0);
			CHECK(fixture.Renderer().GetRenderStats().TerrainShadowDraws == 0);
			CHECK(meanGreen(uncast, 40.0f, 52.0f) > 0.95 * meanGreen(uncast, 6.0f, 22.0f));

			snapshot.Terrains[1].CastShadows = true;
			snapshot.Terrains[1].LayerMask = 2U;
			const Image hidden = fixture.Render(snapshot);
			CHECK(fixture.Renderer().GetRenderStats().TerrainShadowChunks == 0);
			CHECK(meanGreen(hidden, 40.0f, 52.0f) > 0.95 * meanGreen(hidden, 6.0f, 22.0f));
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3E; M29's cache): a terrain lit by a shadowed spot light
		// and a shadowed point light draws its chunks into both maps once; while it stays still the spot atlas and the point
		// light's map are the cache's and the TerrainShadows row draws nothing, each image equal to the first; a new version of
		// its heightfield (the same samples) draws both again, and the image is still the same.
		TEST_CASE("ShadowPass: a still terrain keeps the spot atlas and a point light's map cached, and a new heightfield version redraws them" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t ViewSize = 64;
			Test::SceneRendererIntegrationFixture fixture(gpu, ViewSize, ViewSize);
			fixture.Assets().Publish(HeightfieldHandle, MakeBumpyHeightfield(65));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Perspective, glm::vec3(16.0f, 14.0f, 36.0f), glm::vec3(16.0f, 0.0f, 16.0f), 60.0f,
				1.0f, 32.0f, 4.0f);
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Spot,
				.Intensity = 2.0f,
				.Position = glm::vec3(16.0f, 12.0f, 16.0f),
				.Direction = glm::vec3(0.0f, -1.0f, 0.0f),
				.Range = 20.0f,
				.InnerConeAngle = 30.0f,
				.OuterConeAngle = 40.0f,
				.SourceRadius = 0.0f,
				.CastShadows = true,
				.Entity = UUID(0x5401) });
			LightData pointLight{ .Type = RenderLightType::Point, .Intensity = 2.0f, .Position = glm::vec3(8.0f, 5.0f, 8.0f), .Range = 8.0f };
			pointLight.SourceRadius = 0.0f;
			pointLight.CastShadows = true;
			pointLight.Entity = UUID(0x5402);
			snapshot.Lights.push_back(pointLight);
			const auto setHistory = [&snapshot](bool continues)
			{
				if (continues)
					snapshot.Camera.PreviousViewProjection = snapshot.Camera.Projection * snapshot.Camera.View;
				else
					snapshot.Camera.PreviousViewProjection.reset();
			};
			setHistory(false);
			const Image fresh = fixture.Render(snapshot);
			RenderStats stats = fixture.Renderer().GetRenderStats();
			REQUIRE(stats.ShadowedSpotLights == 1);
			REQUIRE(stats.ShadowedPointLights == 1);
			CHECK(stats.CachedSpotShadows == 0);
			CHECK(stats.CachedPointShadows == 0);
			const uint32_t chunks = stats.TerrainShadowChunks;
			CHECK(chunks > 0);
			CHECK(stats.TerrainShadowDraws > 0);
			CHECK(Test::SceneRendererIntegrationFixture::FindPass(stats, "TerrainShadows") != nullptr);

			setHistory(true);
			for (uint32_t frame = 0; frame < 2; ++frame)
			{
				CAPTURE(frame);
				++snapshot.FrameIndex;
				CHECK(fixture.Render(snapshot).Pixels == fresh.Pixels);
				stats = fixture.Renderer().GetRenderStats();
				CHECK(stats.CachedSpotShadows == 1);
				CHECK(stats.CachedPointShadows == 1);
				CHECK(stats.TerrainShadowChunks == 0);
				CHECK(stats.TerrainShadowDraws == 0);
			}

			// The same samples published again: a new GpuHeightfield::Version, so both maps draw again.
			fixture.Assets().Publish(HeightfieldHandle, MakeBumpyHeightfield(65));
			++snapshot.FrameIndex;
			CHECK(fixture.Render(snapshot).Pixels == fresh.Pixels);
			stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.CachedSpotShadows == 0);
			CHECK(stats.CachedPointShadows == 0);
			CHECK(stats.TerrainShadowChunks == chunks);
			++snapshot.FrameIndex;
			CHECK(fixture.Render(snapshot).Pixels == fresh.Pixels);
			CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 1);

			// The W54.2 review's finding 1: a render whose TerrainShadows row fails (its set 0 cannot be made, after the mesh rows
			// drew the maps again for a new heightfield version) keeps no signature of the maps, so the next render draws both
			// again, the terrain's chunks included, rather than reusing maps that lack them.
			fixture.Assets().Publish(HeightfieldHandle, MakeBumpyHeightfield(65));
			{
				// The TerrainShadow pipeline's set 0 alone holds the caster constants, the chunk origins and the push constants.
				const Test::BindingSetCreationFails fails(gpu.GetDevice(), [](const nvrhi::BindingSetDesc& desc, const nvrhi::IBindingLayout& /*layout*/)
				{
					return desc.bindings.size() == 3 && desc.bindings[0].type == nvrhi::ResourceType::ConstantBuffer
						&& desc.bindings[1].type == nvrhi::ResourceType::StructuredBuffer_SRV && desc.bindings[2].type == nvrhi::ResourceType::PushConstants;
				});
				++snapshot.FrameIndex;
				const Status failed = SubmitAllowingErrors(gpu.GetDevice(), fixture, snapshot);
				CHECK(fails.GetFailedCount() > 0);
				REQUIRE_FALSE(failed.has_value());
				CHECK(failed.error().GetCode() == ErrorCode::Gpu);
			}
			++snapshot.FrameIndex;
			CHECK(fixture.Render(snapshot).Pixels == fresh.Pixels);
			stats = fixture.Renderer().GetRenderStats();
			CHECK(stats.CachedSpotShadows == 0);
			CHECK(stats.CachedPointShadows == 0);
			CHECK(stats.TerrainShadowChunks == chunks);
		}

		// M54 (decision 3E and the placement rule, ADR 0029 decision 27): a holed terrain under a shadowed sun, so its hole
		// texture (the cache's mirror) and the view's chunk origins (TerrainViewResources) exist, renders the same image after a
		// device loss releases and remakes them.
		TEST_CASE("TerrainPass: a device loss releases the hole textures and the chunk origins, and the next render draws the same image" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			constexpr uint32_t ViewSize = 64;
			Test::SceneRendererIntegrationFixture fixture(gpu, ViewSize, ViewSize);
			HeightfieldData holed = *AssetCast<HeightfieldData>(MakeBumpyHeightfield(65));
			holed.Holes.assign(65 * 65, 0);
			for (uint32_t z = 28; z <= 36; ++z)
			{
				for (uint32_t x = 28; x <= 36; ++x)
					holed.Holes[x + 65 * static_cast<size_t>(z)] = 1;
			}
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(std::move(holed)));
			RenderSnapshot snapshot = MakeTerrainSnapshot(fixture, RenderProjection::Perspective, glm::vec3(16.0f, 12.0f, 40.0f),
				glm::vec3(16.0f, 0.0f, 16.0f), 60.0f, 1.0f, 32.0f, 4.0f);
			snapshot.Lights.front().CastShadows = true;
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
					if (fixture.Renderer().GetRenderStats().TerrainShadowChunks == 0)
						return MakeError(ErrorCode::InvalidState, "the terrain cast no shadow chunk");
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
			// The hole shows the magenta clear colour somewhere in the view.
			bool magenta = false;
			for (size_t pixel = 0; pixel + 3 < report->Before.size(); pixel += 4)
			{
				const int red = std::to_integer<int>(report->Before[pixel]);
				const int green = std::to_integer<int>(report->Before[pixel + 1]);
				const int blue = std::to_integer<int>(report->Before[pixel + 2]);
				magenta = magenta || (red == 255 && green == 0 && blue == 255);
			}
			CHECK(magenta);
		}
	}

}
