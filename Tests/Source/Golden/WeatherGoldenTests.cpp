#include "TestsPCH.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/Scene.h"
#include "Support/GoldenFarTwin.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

// M61's goldens (Docs/Decisions/0082-m61-weather.md decision 3K; Roadmap M61's acceptance; Skerries' S11 "How the game will
// check it"): the golden scaffold Scaffold/GoldenWeather.jsonl (IdSeed 5802) writes two scenes in
// Assets/Scenes/GoldenWeather/.
//
// Weather: a lamp-lit gallery at night in rain at time 0 (an edit scene's drops and splashes frozen there): a stone deck
// under a roof on four posts, a dim shadow-casting moon and a shadow-casting spot lamp under the roof's back corner shining
// out over the deck's open ring, a rock under the roof (dry) and one in the open ring in the lamp's cone (wet: darker and
// glossier), and the Weather's rain stopping at the roof, splashing on the deck's open ring and lit by the lamp in its cone.
// The test also renders the scene without its Weather and checks that the rain and the wetness changed the image.
//
// ParticlesLit: sea spray at dusk under a Sky whose shadow-casting sun stands 4 degrees above the sea ahead, a Lit row of three
// spray columns (Anisotropy 0.6, backlit by the sun) beside an Unlit row of three with the same look otherwise, a small
// orange point lamp beside the Lit row's inner column, over an Ocean, rocks and a pier wet from a Weather without
// precipitation. The test also renders the spray alone over black (no meshes, water or sky) at dusk and at night (the sun
// turned 25 degrees below the horizon and the lights driven again, as the SkyDay golden does): the Lit columns the lamp
// cannot reach fall below a tenth of their dusk mean luminance at night, and the Unlit row draws the same bytes.
// Edit scenes simulate no particles, so the test steps the scene's emitters through the Particles phase's system for
// ParticleTicks ticks of FeatureTest's 64 Hz first, as "Golden: ParticleLook" does.

namespace Engine {

	namespace {

		constexpr std::string_view WeatherGoldenScene = "Weather";
		constexpr std::string_view ParticlesLitGoldenScene = "ParticlesLit";
		constexpr double FeatureTestFixedDelta = 1.0 / 64.0;
		constexpr uint64_t ParticleTicks = 64;

		// ParticlesLit's lamp stands at x = -0.6 with a Range of 2.2 m: the Lit columns whose particles all lie left of
		// LampReachX never take its light (the columns at x = -5.6 and -4.0; the one at -2.4 does).
		constexpr float LampReachX = -2.9f;
		constexpr size_t LitColumnsOutOfLampReach = 2;
		constexpr size_t UnlitColumns = 3;

		[[nodiscard]] Status RunParticles(Scene& scene, AssetManager& /*assets*/)
		{
			ParticleSystem particles(FeatureTestFixedDelta);
			for (uint64_t tick = 1; tick <= ParticleTicks; ++tick)
				particles.Step(scene, tick);
			return {};
		}

		// The direction a light shines from a body `elevation` degrees above the horizon at `azimuth` degrees from -Z toward
		// +X.
		[[nodiscard]] glm::vec3 ShineFrom(float elevation, float azimuth)
		{
			const float up = glm::radians(elevation);
			const float around = glm::radians(azimuth);
			return -glm::vec3(std::sin(around) * std::cos(up), std::sin(up), -std::cos(around) * std::cos(up));
		}

		// The mean Rec. 709 luma of an image's pixels, in levels.
		[[nodiscard]] double MeanLuma(const Image& image)
		{
			const size_t pixels = image.Pixels.size() / 4;
			REQUIRE(pixels > 0);
			double sum = 0.0;
			for (size_t pixel = 0; pixel < pixels; ++pixel)
			{
				const double r = std::to_integer<int>(image.Pixels[pixel * 4 + 0]);
				const double g = std::to_integer<int>(image.Pixels[pixel * 4 + 1]);
				const double b = std::to_integer<int>(image.Pixels[pixel * 4 + 2]);
				sum += 0.2126 * r + 0.7152 * g + 0.0722 * b;
			}
			return sum / static_cast<double>(pixels);
		}

		enum class SprayRows : uint8_t
		{
			Scene,        // the scene as authored
			LitOutOfLamp, // the Lit columns out of the lamp's reach, alone over black
			Unlit         // the Unlit columns, alone over black
		};

		// Keeps the snapshot's emitters of `rows` with their particles, and nothing else to draw: no meshes, terrains or water,
		// and a black clear instead of the sky.
		void KeepSpray(RenderSnapshot& snapshot, SprayRows rows)
		{
			decltype(snapshot.ParticleEmitters) emitters(snapshot.ParticleEmitters.get_allocator());
			decltype(snapshot.Particles) particles(snapshot.Particles.get_allocator());
			for (const ParticleEmitterItem& emitter : snapshot.ParticleEmitters)
			{
				REQUIRE(static_cast<size_t>(emitter.First) + emitter.Count <= snapshot.Particles.size());
				const std::span<const ParticleItem> range(snapshot.Particles.data() + emitter.First, emitter.Count);
				const bool outOfLampReach = !range.empty() && std::ranges::all_of(range, [](const ParticleItem& particle)
				{
					return particle.Position.x < LampReachX;
				});
				const bool kept = rows == SprayRows::Unlit ? !emitter.Lit : (emitter.Lit && outOfLampReach);
				if (!kept)
					continue;
				ParticleEmitterItem copy = emitter;
				copy.First = static_cast<uint32_t>(particles.size());
				particles.insert(particles.end(), range.begin(), range.end());
				emitters.push_back(copy);
			}
			snapshot.ParticleEmitters = std::move(emitters);
			snapshot.Particles = std::move(particles);
			snapshot.Meshes.clear();
			snapshot.Terrains.clear();
			snapshot.Waters.clear();
			snapshot.Camera.ClearToSkybox = false;
			snapshot.Camera.ClearColor = glm::vec3(0.0f);
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		// The rain stops at the roof and splashes on the deck's open ring at time 0, the lamp lights the drops in its cone and
		// the wet rock, and a second capture repeats the first exactly (the drops are a pure function of the seed, the index,
		// the time and the camera's cell).
		TEST_CASE("Golden: Weather")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const auto capture = [&gpu](bool weather)
			{
				Test::GoldenSceneOptions options{};
				options.EditSnapshot = [weather](RenderSnapshot& snapshot)
				{
					if (!weather)
						snapshot.Weather = {};
				};
				options.InspectSnapshot = [weather](const RenderSnapshot& snapshot)
				{
					CHECK(snapshot.Weather.Enabled == weather);
					if (!weather)
						return;
					CHECK(snapshot.Weather.Precipitation == RenderPrecipitation::Rain);
					CHECK(snapshot.Weather.Splashes);
					CHECK(snapshot.Weather.Wetness > 0.0f);
					CHECK(snapshot.Weather.Time == 0.0);
				};
				const Result<Image> image = Test::RenderGoldenScene(gpu, WeatherGoldenScene, options);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				REQUIRE(image->IsValid());
				CHECK(image->Width == 640);
				CHECK(image->Height == 360);
				return *image;
			};
			const Image storm = capture(true);
			CHECK(capture(true).Pixels == storm.Pixels);
			CHECK(capture(false).Pixels != storm.Pixels);
			ENGINE_CHECK_GOLDEN(WeatherGoldenScene, storm, gpu.GetDevice().GetInfo().DeviceClass);
			Test::CheckCornerTwin(gpu, WeatherGoldenScene);
		}

		// The Lit spray glows in the low sun and, by its inner column, in the lamp's light, a second capture repeats the first
		// exactly, and at night the Lit spray goes dark while the Unlit spray draws as it did at dusk.
		TEST_CASE("Golden: ParticlesLit")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const auto capture = [&gpu](bool night, SprayRows rows)
			{
				Test::GoldenSceneOptions options{ .PrepareScene = &RunParticles };
				options.EditSnapshot = [night, rows](RenderSnapshot& snapshot)
				{
					if (night)
					{
						REQUIRE(snapshot.Sky.SunLight.has_value());
						snapshot.Lights[*snapshot.Sky.SunLight].Direction = ShineFrom(-25.0f, 10.0f);
						ApplySkyLightDriving(snapshot);
					}
					if (rows != SprayRows::Scene)
						KeepSpray(snapshot, rows);
				};
				options.InspectSnapshot = [rows](const RenderSnapshot& snapshot)
				{
					CHECK(snapshot.Sky.Enabled);
					if (rows == SprayRows::Scene)
					{
						REQUIRE(snapshot.ParticleEmitters.size() == 6);
						CHECK(std::ranges::count_if(snapshot.ParticleEmitters, [](const ParticleEmitterItem& emitter)
						{
							return emitter.Lit && emitter.Anisotropy > 0.0f && emitter.Count > 0;
						}) == 3);
						CHECK(snapshot.Weather.Enabled);
						CHECK(snapshot.Weather.Precipitation == RenderPrecipitation::None);
						CHECK(snapshot.Weather.Wetness > 0.0f);
						return;
					}
					CHECK(snapshot.Meshes.empty());
					CHECK(snapshot.ParticleEmitters.size() == (rows == SprayRows::Unlit ? UnlitColumns : LitColumnsOutOfLampReach));
					CHECK(std::ranges::all_of(snapshot.ParticleEmitters, [rows](const ParticleEmitterItem& emitter)
					{
						return emitter.Lit == (rows == SprayRows::LitOutOfLamp) && emitter.Count > 0;
					}));
				};
				const Result<Image> image = Test::RenderGoldenScene(gpu, ParticlesLitGoldenScene, options);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				REQUIRE(image->IsValid());
				CHECK(image->Width == 640);
				CHECK(image->Height == 360);
				return *image;
			};
			const double litDusk = MeanLuma(capture(false, SprayRows::LitOutOfLamp));
			const double litNight = MeanLuma(capture(true, SprayRows::LitOutOfLamp));
			CAPTURE(litDusk);
			CAPTURE(litNight);
			CHECK(litDusk > 0.5);
			CHECK(litNight * 10.0 < litDusk);
			const Image unlitDusk = capture(false, SprayRows::Unlit);
			CHECK(MeanLuma(unlitDusk) > 0.5);
			CHECK(capture(true, SprayRows::Unlit).Pixels == unlitDusk.Pixels);
			const Image dusk = capture(false, SprayRows::Scene);
			CHECK(capture(false, SprayRows::Scene).Pixels == dusk.Pixels);
			ENGINE_CHECK_GOLDEN(ParticlesLitGoldenScene, dusk, gpu.GetDevice().GetInfo().DeviceClass);
		}
	}

}
