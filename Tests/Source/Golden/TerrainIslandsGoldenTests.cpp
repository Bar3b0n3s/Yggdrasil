#include "TestsPCH.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/TerrainLod.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/GoldenFarTwin.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

// M54's goldens (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3M; S05's checks), the scenes of three golden
// scaffolds over flat 129 x 129 heightfields of asset.create {type: "Heightfield"} that terrain.edit sculpts, paints and
// cuts, each rendered through Test::RenderGoldenScene:
//   - TerrainShadows (Scaffold/GoldenTerrainShadows.jsonl, IdSeed 5103): a ridge about 8 m high along Z under a sun 14
//     degrees above the horizon across it, the ridge casting its shadow over the valley behind it into the cascades, seen
//     from beyond the terrain's edge (the sunset shot of Ridgeback's spine over its canyon);
//   - TerrainHoles (GoldenTerrainHoles.jsonl, 5104): a hole cut straddling the edge where chunk (0, 0) at level 0 meets
//     chunk (1, 0) at level 1 from the camera, the background and an ember box below showing through it, with no crack
//     along the hole or the levels' seam;
//   - TerrainLayers (GoldenTerrainLayers.jsonl, 5105): six layers over two splat maps (grass, sand, dirt and moss patches
//     in front; rock, a checker drawn from the side, on a cliff whose faces reach about 70 degrees; snow on its top).
// Each test renders its scene twice to the same bytes, and the shadows and the layers again without what they show (the
// terrain's CastShadows, its second splat map, its Triplanar flags) to check that each changed the image.

namespace Engine {

	namespace {

		// The golden scene `name` rendered as every golden is, after `edit`, with `prepare` and `inspect` observing the scene
		// and the final snapshot.
		[[nodiscard]] Image CaptureTerrainScene(Test::HeadlessGpuFixture& gpu, std::string_view name, const std::function<void(RenderSnapshot&)>& edit = {},
			const std::function<void(const RenderSnapshot&)>& inspect = {}, const std::function<Status(Scene&, AssetManager&)>& prepare = {})
		{
			const Test::GoldenSceneOptions options{ .PrepareScene = prepare, .EditSnapshot = edit, .InspectSnapshot = inspect };
			const Result<Image> image = Test::RenderGoldenScene(gpu, name, options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			CHECK(image->Width == 640);
			CHECK(image->Height == 360);
			return *image;
		}

		// How many pixels of `a` and `b` differ by more than 4/255 in a colour channel.
		[[nodiscard]] size_t CountChangedPixels(const Image& a, const Image& b)
		{
			REQUIRE(a.Pixels.size() == b.Pixels.size());
			size_t changed = 0;
			for (size_t pixel = 0; pixel < a.Pixels.size() / 4; ++pixel)
			{
				int delta = 0;
				for (size_t channel = 0; channel < 3; ++channel)
				{
					const int left = std::to_integer<int>(a.Pixels[pixel * 4 + channel]);
					const int right = std::to_integer<int>(b.Pixels[pixel * 4 + channel]);
					delta = std::max(delta, left > right ? left - right : right - left);
				}
				changed += delta > 4 ? 1U : 0U;
			}
			return changed;
		}

		// The one Terrain's heightfield of `scene`, loaded.
		[[nodiscard]] AssetRef<HeightfieldData> LoadTerrainHeightfield(Scene& scene, AssetManager& assets)
		{
			std::vector<AssetHandle> heightfields;
			scene.ForEachCanonical([&heightfields](Entity entity)
			{
				if (const TerrainComponent* terrain = entity.TryGetComponent<TerrainComponent>())
					heightfields.push_back(terrain->Heightfield.GetHandle());
			});
			REQUIRE(heightfields.size() == 1);
			Result<AssetRef<Asset>> loaded = assets.Load(heightfields.front());
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			AssetRef<HeightfieldData> heightfield = AssetCast<HeightfieldData>(*loaded);
			REQUIRE(heightfield);
			return heightfield;
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		// The ridge's shadow over the valley: the terrain casts into the sun's cascades, and without its CastShadows the
		// valley is lit.
		TEST_CASE("Golden: TerrainShadows")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image shadowed = CaptureTerrainScene(gpu, "TerrainShadows", {}, [](const RenderSnapshot& snapshot)
			{
				REQUIRE(snapshot.Terrains.size() == 1);
				CHECK(snapshot.Terrains.front().CastShadows);
				CHECK(snapshot.Terrains.front().ReceiveShadows);
				CHECK(std::ranges::any_of(snapshot.Lights, [](const LightData& light)
				{
					return light.Type == RenderLightType::Directional && light.CastShadows;
				}));
			});
			const Image unshadowed = CaptureTerrainScene(gpu, "TerrainShadows", [](RenderSnapshot& snapshot)
			{
				for (TerrainItem& terrain : snapshot.Terrains)
					terrain.CastShadows = false;
			});
			const size_t changed = CountChangedPixels(shadowed, unshadowed);
			CAPTURE(changed);
			CHECK(changed > 10000);
			CHECK(CaptureTerrainScene(gpu, "TerrainShadows").Pixels == shadowed.Pixels);
			ENGINE_CHECK_GOLDEN("TerrainShadows", shadowed, gpu.GetDevice().GetInfo().DeviceClass);
			Test::CheckCornerTwin(gpu, "TerrainShadows");
		}

		// The hole's samples straddle local x = 16 m, the edge between chunk (0, 0), drawn at level 0 from the camera, and
		// chunk (1, 0) at level 1.
		TEST_CASE("Golden: TerrainHoles")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			uint32_t resolution = 0;
			const auto prepare = [&resolution](Scene& scene, AssetManager& assets) -> Status
			{
				const AssetRef<HeightfieldData> heightfield = LoadTerrainHeightfield(scene, assets);
				resolution = heightfield->Resolution;
				REQUIRE(resolution == 129);
				CHECK(HasHeightfieldHoles(*heightfield));
				// The Hole dab at local (16, 10) m, radius 2.5 m, on 0.5 m cells: samples (30, 20) and (34, 20) either side of
				// the chunks' edge at sample 32 are holes, (32, 26) 3 m away is not.
				CHECK(IsHeightfieldHole(*heightfield, 30, 20));
				CHECK(IsHeightfieldHole(*heightfield, 32, 20));
				CHECK(IsHeightfieldHole(*heightfield, 34, 20));
				CHECK_FALSE(IsHeightfieldHole(*heightfield, 32, 26));
				return {};
			};
			std::vector<uint32_t> lods;
			const Image holed = CaptureTerrainScene(gpu, "TerrainHoles", {}, [&lods, &resolution](const RenderSnapshot& snapshot)
			{
				REQUIRE(snapshot.HasCamera);
				REQUIRE(snapshot.Terrains.size() == 1);
				const TerrainItem& terrain = snapshot.Terrains.front();
				CHECK(terrain.LodBias == 0.25f);
				const glm::vec3 cameraLocal = glm::vec3(glm::inverse(terrain.World) * glm::vec4(snapshot.Camera.Position, 1.0f));
				lods = SelectTerrainLods(ComputeTerrainLodLayout(resolution), { .Size = terrain.Size, .HeightScale = terrain.HeightScale }, cameraLocal,
					terrain.LodBias);
			}, prepare);
			REQUIRE(lods.size() == 16);
			CHECK(lods[0] == 0);
			CHECK(lods[1] == 1);
			CHECK(CaptureTerrainScene(gpu, "TerrainHoles").Pixels == holed.Pixels);
			ENGINE_CHECK_GOLDEN("TerrainHoles", holed, gpu.GetDevice().GetInfo().DeviceClass);
		}

		// Six layers over two splat maps and a Triplanar cliff: without the second map the rock and the snow go (layer 0
		// draws there), and without the Triplanar flag the cliff's checker is stretched down its faces.
		TEST_CASE("Golden: TerrainLayers")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image layered = CaptureTerrainScene(gpu, "TerrainLayers", {}, [](const RenderSnapshot& snapshot)
			{
				REQUIRE(snapshot.Terrains.size() == 1);
				const TerrainItem& terrain = snapshot.Terrains.front();
				REQUIRE(terrain.Layers.size() == 6);
				CHECK(terrain.SplatMap.IsValid());
				CHECK(terrain.SplatMap2.IsValid());
				CHECK(terrain.TriplanarSlope == 50.0f);
				for (size_t index = 0; index < terrain.Layers.size(); ++index)
				{
					CAPTURE(index);
					CHECK(terrain.Layers[index].Triplanar == (index == 4));
				}
			});
			const Image fourLayers = CaptureTerrainScene(gpu, "TerrainLayers", [](RenderSnapshot& snapshot)
			{
				for (TerrainItem& terrain : snapshot.Terrains)
					terrain.SplatMap2 = AssetHandle();
			});
			const size_t withoutSecondMap = CountChangedPixels(layered, fourLayers);
			CAPTURE(withoutSecondMap);
			CHECK(withoutSecondMap > 5000);
			const Image fromAbove = CaptureTerrainScene(gpu, "TerrainLayers", [](RenderSnapshot& snapshot)
			{
				for (TerrainItem& terrain : snapshot.Terrains)
				{
					for (TerrainLayerItem& layer : terrain.Layers)
						layer.Triplanar = false;
				}
			});
			const size_t withoutTriplanar = CountChangedPixels(layered, fromAbove);
			CAPTURE(withoutTriplanar);
			CHECK(withoutTriplanar > 2000);
			CHECK(CaptureTerrainScene(gpu, "TerrainLayers").Pixels == layered.Pixels);
			ENGINE_CHECK_GOLDEN("TerrainLayers", layered, gpu.GetDevice().GetInfo().DeviceClass);
		}
	}

}
