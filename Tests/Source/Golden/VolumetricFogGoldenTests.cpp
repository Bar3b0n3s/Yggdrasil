#include "TestsPCH.h"

#include "Engine/Core/Result.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Support/GoldenFarTwin.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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
//
// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3G; Skerries' S22, Beam-HardCone.png): the golden scaffold
// Scaffold/GoldenVolumetricHardCone.jsonl (IdSeed 6301) writes VolumetricHardCone in
// Assets/Scenes/GoldenVolumetricHardCone/: a hard spot (inner 4, outer 8 degrees) 64 m off at the left crossing the night
// view diagonally upward, and a narrow spot (1.5 and 2 degrees) seen side-on 12 m ahead beside its lamp, in a dark Fog with
// FogSkybox over a ground, Mist's VolumetricFog at High. The golden is the scene at High beside the same scene at Ultra.
// Every capture of a volumetric scene is the warm-up's mean of eight jittered samples (ViewportCapture), so the test checks
// the image too: over the hard cone's edges each tile's second differences do not gather at the froxels' centres (0.13.0's
// one trilinear tap and single sample stepped the edges at the froxel period), and the side-on beam's row stays near its
// own smoothed profile (0.13.0's one hashed point per froxel alternated in and out of the beam).

namespace Engine {

	namespace {

		constexpr std::string_view BeamGoldenScene = "VolumetricBeam";
		constexpr std::string_view ShaftsGoldenScene = "VolumetricShafts";
		constexpr std::string_view HardConeGoldenScene = "VolumetricHardCone";

		// The luminance-free sum (r + g + b) of pixel (x, y) of an RGBA8 `image`.
		[[nodiscard]] int GetPixelSum(const Image& image, uint32_t x, uint32_t y)
		{
			const std::span<const std::byte> row = image.GetRow(y);
			int sum = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				sum += std::to_integer<int>(row[static_cast<size_t>(x) * 4 + channel]);
			return sum;
		}

		// M66: over the edges of `image`'s rows [1, bottom) (the pixels whose central differences across and along sum to at
		// least 30 levels of r + g + b), the share of the second differences across the rows and along the columns
		// (|p(x - 1) - 2 p(x) + p(x + 1)| and the same along y) that falls on the two pixels about each froxel centre, the froxels
		// `tile` pixels square: about 2 / tile where the volume's light varies smoothly, more where it kinks or steps at the
		// froxels' centres (0.13.0's one trilinear tap of one sample: 0.40 to 0.43 at 8 pixels, 0.65 to 0.69 at 4, against 0.24 and
		// 0.50 with the B-spline and the warm-up's mean); and the count of those edge pixels, so a tile without the edges it
		// measures (its share 0) is told apart from a smooth one.
		struct FroxelCentreShare
		{
			double Share = 0.0;
			uint32_t EdgePixels = 0;
		};

		[[nodiscard]] FroxelCentreShare GetFroxelCentreShare(const Image& image, uint32_t bottom, uint32_t tile)
		{
			double centre = 0.0;
			double total = 0.0;
			uint32_t edges = 0;
			for (uint32_t y = 1; y < bottom; ++y)
			{
				for (uint32_t x = 1; x + 1 < image.Width; ++x)
				{
					const int here = GetPixelSum(image, x, y);
					const int left = GetPixelSum(image, x - 1, y);
					const int right = GetPixelSum(image, x + 1, y);
					const int above = GetPixelSum(image, x, y - 1);
					const int below = GetPixelSum(image, x, y + 1);
					if (std::abs(right - left) + std::abs(below - above) < 30)
						continue;
					++edges;
					const double across = std::abs(left - 2 * here + right);
					const double along = std::abs(above - 2 * here + below);
					total += across + along;
					const bool centreColumn = x % tile == tile / 2 - 1 || x % tile == tile / 2;
					const bool centreRow = y % tile == tile / 2 - 1 || y % tile == tile / 2;
					centre += (centreColumn ? across : 0.0) + (centreRow ? along : 0.0);
				}
			}
			return FroxelCentreShare{ .Share = total > 0.0 ? centre / total : 0.0, .EdgePixels = edges };
		}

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
			// Each tile's far twin at the map's corner (M68, decision 3M): Medium, as authored, then Low.
			Test::CheckCornerTwin(gpu, BeamGoldenScene);
			Test::CheckCornerTwin(gpu, BeamGoldenScene, { .EditSnapshot = [](RenderSnapshot& snapshot)
			{
				snapshot.VolumetricFog.Quality = RenderVolumetricFogQuality::Low;
			} });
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

		// M66 (decision 3G): the hard cone and the side-on beam at High and at Ultra; a second capture repeats the first
		// exactly; above the ground (the rows more than 50 pixels over the narrow lamp's) the froxel centres take less than 0.32
		// of the hard cone's edges' second differences at High's 8-pixel froxels and less than 0.58 at Ultra's 4-pixel ones
		// (GetFroxelCentreShare), over at least 2,000 edge pixels a tile (about 5,400 with the cone, none without it); and the
		// side-on beam's row, from 12 pixels past its lamp for 120 pixels, stays within 15 % (and 4 levels of each channel) of
		// its own 9-pixel mean (0.13.0's alternating froxels miss it by 1.7 to 5 times that), each mean at least 60 levels of
		// r + g + b (107 to 229 with the beam, 17 to 34 on the dark rows beside it). The W66.3 review's finding 1: so neither
		// check passes on a tile that lacks what it measures.
		TEST_CASE("Golden: VolumetricHardCone")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			// The narrow spot's lamp and its beam's direction in pixels of the 640 x 360 view, from the captured snapshot.
			std::optional<glm::vec2> lamp;
			std::optional<glm::vec2> along;
			const auto capture = [&gpu, &lamp, &along](std::optional<RenderVolumetricFogQuality> quality)
			{
				Test::GoldenSceneOptions options{};
				options.EditSnapshot = [quality](RenderSnapshot& snapshot)
				{
					if (quality)
						snapshot.VolumetricFog.Quality = *quality;
				};
				options.InspectSnapshot = [&lamp, &along](const RenderSnapshot& snapshot)
				{
					CHECK(snapshot.VolumetricFog.Enabled);
					const glm::mat4 viewProjection = snapshot.Camera.Projection * snapshot.Camera.View;
					const auto pixel = [&viewProjection](const glm::vec3& point)
					{
						const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
						return glm::vec2((clip.x / clip.w * 0.5f + 0.5f) * 640.0f, (0.5f - clip.y / clip.w * 0.5f) * 360.0f);
					};
					for (const LightData& light : snapshot.Lights)
					{
						if (light.Type == RenderLightType::Spot && light.OuterConeAngle < 3.0f)
						{
							lamp = pixel(light.Position);
							along = glm::normalize(pixel(light.Position + light.Direction) - *lamp);
						}
					}
				};
				const Result<Image> image = Test::RenderGoldenScene(gpu, HardConeGoldenScene, options);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				REQUIRE(image->Width == 640);
				REQUIRE(image->Height == 360);
				return *image;
			};
			const Image high = capture(std::nullopt);
			CHECK(capture(std::nullopt).Pixels == high.Pixels);
			const Image ultra = capture(RenderVolumetricFogQuality::Ultra);
			REQUIRE(lamp.has_value());
			REQUIRE(along.has_value());
			// The side-on beam runs left from its lamp along a row.
			REQUIRE(along->x < -0.99f);
			const auto checkBeam = [&lamp](const Image& image)
			{
				const auto row = static_cast<uint32_t>(std::lround(lamp->y));
				const auto start = static_cast<uint32_t>(std::lround(lamp->x)) - 12;
				REQUIRE(start > 130);
				for (uint32_t x = start - 120; x <= start; ++x)
				{
					double mean = 0.0;
					for (uint32_t neighbour = x - 4; neighbour <= x + 4; ++neighbour)
						mean += GetPixelSum(image, neighbour, row);
					mean /= 9.0;
					const int here = GetPixelSum(image, x, row);
					CAPTURE(x);
					INFO("the beam's row " << row << ": " << here << " against its 9-pixel mean " << mean);
					CHECK(mean >= 60.0);
					CHECK(std::abs(here - mean) <= 0.15 * mean + 12.0);
				}
			};
			const auto bottom = static_cast<uint32_t>(std::lround(lamp->y)) - 50;
			REQUIRE(bottom > 150);
			const FroxelCentreShare highShare = GetFroxelCentreShare(high, bottom, 8);
			const FroxelCentreShare ultraShare = GetFroxelCentreShare(ultra, bottom, 4);
			INFO("the froxel centres' share of the edges' second differences: High " << highShare.Share << " over " << highShare.EdgePixels
																					 << " edge pixels, Ultra " << ultraShare.Share << " over "
																					 << ultraShare.EdgePixels);
			CHECK(highShare.EdgePixels >= 2000);
			CHECK(ultraShare.EdgePixels >= 2000);
			CHECK(highShare.Share < 0.32);
			CHECK(ultraShare.Share < 0.58);
			checkBeam(high);
			checkBeam(ultra);
			const std::array<Image, 2> tiles = { high, ultra };
			const Result<Image> grid = Test::ComposeImageGrid(tiles, 2);
			REQUIRE_MESSAGE(grid.has_value(), grid.error().ToString());
			ENGINE_CHECK_GOLDEN(HardConeGoldenScene, *grid, gpu.GetDevice().GetInfo().DeviceClass);
		}
	}

}
