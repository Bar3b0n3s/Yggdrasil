#include "TestsPCH.h"

#include "Engine/Core/Result.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <array>
#include <optional>
#include <string_view>

// M64's goldens (Docs/Decisions/0086-m64-volumetric-light.md decision 3K; Roadmap M64's acceptance; Skerries' S11 part 2, "How
// the game will check it"): the golden scaffold Scaffold/GoldenVolumetricFog.jsonl (IdSeed 6102) writes two scenes in
// Assets/Scenes/GoldenVolumetricFog/.
//
// VolumetricBeam: a lamp room's shadow-casting spot shining out over a pier at night through its three mullions, in rain at
// time 0 and a dark Fog that Mist's VolumetricFog (Medium) lights: the beam's cone with the mullions' dark stripes, a point
// lamp's halo beside it and a dim shadow-casting moon. The golden is the scene at Medium beside the same scene at Low (one
// image, two tiles), so both qualities are pinned; the test also renders it without its VolumetricFog and checks that the
// volume changed the image.
//
// VolumetricShafts: a Sky's shadow-casting sun 8 degrees above the horizon ahead, behind a pergola's slatted roof and a stand
// of pines, in a Fog with height fog fogging the sky too (FogSkybox) and lit by Mist's VolumetricFog: the sun's shafts
// between the pines and through the slats against the fogged sky. The test also renders it without its VolumetricFog and
// checks that the volume changed the image.

namespace Engine {

	namespace {

		constexpr std::string_view BeamGoldenScene = "VolumetricBeam";
		constexpr std::string_view ShaftsGoldenScene = "VolumetricShafts";

		// The scene `name` rendered with its VolumetricFog at `quality` (as authored when empty), or without it.
		[[nodiscard]] Image CaptureVolumetric(Test::HeadlessGpuFixture& gpu, std::string_view name, bool volume, std::optional<RenderVolumetricFogQuality> quality = {})
		{
			Test::GoldenSceneOptions options{};
			options.EditSnapshot = [volume, quality](RenderSnapshot& snapshot)
			{
				if (!volume)
					snapshot.VolumetricFog = {};
				else if (quality)
					snapshot.VolumetricFog.Quality = *quality;
			};
			options.InspectSnapshot = [volume](const RenderSnapshot& snapshot)
			{
				CHECK(snapshot.Fog.Enabled);
				CHECK(snapshot.VolumetricFog.Enabled == volume);
			};
			const Result<Image> image = Test::RenderGoldenScene(gpu, name, options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			CHECK(image->Width == 640);
			CHECK(image->Height == 360);
			return *image;
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		// The beam, its stripes and the lamp's halo in the rain at Medium and at Low; a second capture repeats the first exactly
		// (the volume is a pure function of the snapshot), and the scene without its VolumetricFog draws a different image.
		TEST_CASE("Golden: VolumetricBeam")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image medium = CaptureVolumetric(gpu, BeamGoldenScene, true);
			CHECK(CaptureVolumetric(gpu, BeamGoldenScene, true).Pixels == medium.Pixels);
			CHECK(CaptureVolumetric(gpu, BeamGoldenScene, false).Pixels != medium.Pixels);
			const Image low = CaptureVolumetric(gpu, BeamGoldenScene, true, RenderVolumetricFogQuality::Low);
			CHECK(low.Pixels != medium.Pixels);
			const std::array<Image, 2> tiles = { medium, low };
			const Result<Image> grid = Test::ComposeImageGrid(tiles, 2);
			REQUIRE_MESSAGE(grid.has_value(), grid.error().ToString());
			ENGINE_CHECK_GOLDEN(BeamGoldenScene, *grid, gpu.GetDevice().GetInfo().DeviceClass);
		}

		// The sun's shafts between the pines and through the slats against the fogged sky; a second capture repeats the first
		// exactly, and the scene without its VolumetricFog draws a different image.
		TEST_CASE("Golden: VolumetricShafts")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image shafts = CaptureVolumetric(gpu, ShaftsGoldenScene, true);
			CHECK(CaptureVolumetric(gpu, ShaftsGoldenScene, true).Pixels == shafts.Pixels);
			CHECK(CaptureVolumetric(gpu, ShaftsGoldenScene, false).Pixels != shafts.Pixels);
			ENGINE_CHECK_GOLDEN(ShaftsGoldenScene, shafts, gpu.GetDevice().GetInfo().DeviceClass);
		}
	}

}
