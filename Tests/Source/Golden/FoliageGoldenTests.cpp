#include "TestsPCH.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Support/GoldenFarTwin.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <algorithm>
#include <cstddef>
#include <functional>

// M49's golden (Docs/Decisions/0068-m49-scatter.md decisions 3M and 6; Roadmap M49's acceptance), the scene of the golden
// scaffold Scaffold/GoldenFoliage.jsonl (IdSeed 4603), GoldenFoliage/Foliage.scene, rendered through Test::RenderGoldenScene:
// a glade, a terrain terrain.edit sculpted and painted, whose Foliage foliage.edit filled with three layers: grass cones of a
// swaying material without shadows, fading out in their band before 16 m; clumps of pines with LodTree's levels and its wind
// block from 8 m to 58 m from the camera, so each level draws; and rocks with LodRock's levels near the camera and on a hill,
// casting and receiving the sun's cascaded shadows. A gale at time 0 (an edit-time image: the lean without the sway's
// motion), the setup's wind arc and flat normals (ADR 0067 items 6 and 7). The test also renders the scene without its
// scatter and checks that the scatter changed the image, and renders it twice to the same bytes.

namespace Engine {

	namespace {

		// The golden scene Foliage rendered as every golden is, after `edit`, with `inspect` observing the final snapshot.
		[[nodiscard]] Image CaptureFoliageScene(Test::HeadlessGpuFixture& gpu, const std::function<void(RenderSnapshot&)>& edit = {},
			const std::function<void(const RenderSnapshot&)>& inspect = {})
		{
			const Test::GoldenSceneOptions options{ .EditSnapshot = edit, .InspectSnapshot = inspect };
			const Result<Image> image = Test::RenderGoldenScene(gpu, "Foliage", options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			CHECK(image->Width == 640);
			CHECK(image->Height == 360);
			return *image;
		}

		// How many pixels of `a` and `b` differ by more than `tolerance` levels in a colour channel.
		[[nodiscard]] size_t CountChangedPixels(const Image& a, const Image& b, int tolerance)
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
				changed += delta > tolerance ? 1U : 0U;
			}
			return changed;
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		TEST_CASE("Golden: Foliage")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image scatter = CaptureFoliageScene(gpu, {}, [](const RenderSnapshot& snapshot)
			{
				// One Foliage of three layers on the glade's terrain; the grass casts no shadow and fades out in its band.
				REQUIRE(snapshot.Foliage.size() == 1);
				const FoliageItem& item = snapshot.Foliage.front();
				CHECK(item.Instances.IsValid());
				REQUIRE(item.Layers.size() == 3);
				CHECK_FALSE(item.Layers[0].CastShadows);
				CHECK(item.Layers[0].Distance.CullDistance == 16.0f);
				CHECK(item.Layers[0].Distance.FadeWidth == 0.3f);
				CHECK(item.Layers[1].CastShadows);
				CHECK(item.Layers[2].CastShadows);
				CHECK(snapshot.Terrains.size() == 1);
				CHECK(snapshot.Wind.Enabled);
				CHECK(snapshot.Wind.Time == 0.0);
				CHECK(std::ranges::any_of(snapshot.Lights, [](const LightData& light)
				{
					return light.Type == RenderLightType::Directional && light.CastShadows;
				}));
			});
			const Image bare = CaptureFoliageScene(gpu, [](RenderSnapshot& snapshot)
			{
				snapshot.Foliage.clear();
			});
			const size_t changed = CountChangedPixels(scatter, bare, 8);
			CAPTURE(changed);
			CHECK(changed > 10000);
			CHECK(CaptureFoliageScene(gpu).Pixels == scatter.Pixels);
			ENGINE_CHECK_GOLDEN("Foliage", scatter, gpu.GetDevice().GetInfo().DeviceClass);
			Test::CheckCornerTwin(gpu, "Foliage");
		}
	}

}
