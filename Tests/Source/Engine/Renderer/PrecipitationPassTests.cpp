#include "TestsPCH.h"
#include "Engine/Renderer/PrecipitationPass.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/ProbeCapture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/Weather.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/TextureCreationFails.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

// The Precipitation pass (M61, Docs/Decisions/0082-m61-weather.md decision 3D; Renderer/PrecipitationPass.h): a view's rain or
// snow round the camera over its precipitation occlusion map (ShadowPass's PrecipitationOcclusion row), its splashes on the
// map's top, lit at its corners, and the views that draw none. Each case renders through a SceneRenderer, so the rows, the
// constants and the bindings are the renderer's.

namespace Engine {

	namespace {

		constexpr uint32_t Size = 128;
		constexpr AssetHandle QuadMeshHandle{ 8910 };
		constexpr AssetHandle RoofMaterialHandle{ 0x6101 };
		constexpr AssetHandle WindMaterialHandle{ 0x6102 };
		constexpr AssetHandle HeightfieldHandle{ 0x6103 };

		// The roof's material, double-sided, and a swaying one; the terrain's flat heightfield.
		void PublishAssets(Test::SceneRendererIntegrationFixture& fixture)
		{
			MaterialData roof;
			roof.DoubleSided = true;
			fixture.Assets().Publish(RoofMaterialHandle, CreateRef<MaterialData>(roof));
			MaterialData swaying = roof;
			swaying.Wind = MaterialWind{ .Enabled = true, .Bend = 0.3f, .Stiffness = 0.0f };
			fixture.Assets().Publish(WindMaterialHandle, CreateRef<MaterialData>(swaying));
			fixture.Assets().Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
		}

		// A view from `eye` toward `target`, black, lit from straight above and by a grey ambient, without the fixture's mesh.
		RenderSnapshot MakeView(Test::SceneRendererIntegrationFixture& fixture, const glm::vec3& eye, const glm::vec3& target)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Meshes.clear();
			snapshot.PickTable.clear();
			snapshot.Camera.Position = eye;
			snapshot.Camera.View = glm::lookAt(eye, target, std::abs(glm::normalize(target - eye).y) > 0.99f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f));
			snapshot.Camera.FarClip = 100.0f;
			snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 2.0f, 0.1f, 100.0f, Size, Size);
			snapshot.Environment = RenderEnvironment{ .ShowSkybox = false, .FallbackColor = glm::vec3(0.3f) };
			snapshot.Lights = { LightData{ .Type = RenderLightType::Directional, .Intensity = 2.0f, .Direction = glm::vec3(0.0f, -1.0f, 0.0f) } };
			return snapshot;
		}

		// Opaque white rain round the camera: every drop and splash slot at Rate 1, in a box of 10 m.
		RenderWeather MakeRain()
		{
			return RenderWeather{ .Enabled = true,
				.Precipitation = RenderPrecipitation::Rain,
				.Rate = 1.0f,
				.Area = 5.0f,
				.FallSpeed = 9.0f,
				.DropLength = 0.4f,
				.DropWidth = 0.03f,
				.Color = glm::vec4(1.0f),
				.Splashes = true,
				.SplashSize = 0.3f,
				.Seed = 7,
				.Time = 1.25 };
		}

		// A horizontal quad of half side `halfSize` at `centre`, double-sided, casting shadows.
		MeshDrawItem MakeRoof(const glm::vec3& centre, float halfSize, AssetHandle material = RoofMaterialHandle)
		{
			const glm::mat4 world = glm::translate(glm::mat4(1.0f), centre) * glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(halfSize, halfSize, 1.0f));
			return MeshDrawItem{ .World = world, .Mesh = QuadMeshHandle, .Materials = { material }, .CastShadows = true, .Entity = UUID(61) };
		}

		// A flat terrain of 20 m at `y`, without CastShadows.
		TerrainItem MakeTerrain(float y)
		{
			TerrainItem terrain;
			terrain.World = glm::translate(glm::mat4(1.0f), glm::vec3(-10.0f, y, -10.0f));
			terrain.Heightfield = HeightfieldHandle;
			terrain.Size = glm::vec2(20.0f);
			terrain.HeightScale = 1.0f;
			terrain.CastShadows = false;
			terrain.Layers = { TerrainLayerItem{ .Tint = glm::vec3(0.4f) } };
			terrain.Entity = UUID(62);
			return terrain;
		}

		Status RenderStatus(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture, const RenderSnapshot& snapshot)
		{
			auto list = device.CreateCommandList();
			REQUIRE(list);
			(*list)->open();
			const Status rendered = fixture.Renderer().Render(**list, snapshot);
			(*list)->close();
			fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(**list));
			return rendered;
		}

		// The draws of the last render's row `row`, or the largest uint32_t without the row.
		uint32_t GetRowDraws(Test::SceneRendererIntegrationFixture& fixture, std::string_view row)
		{
			const RenderStats stats = fixture.Renderer().GetRenderStats();
			const RenderPassStats* pass = Test::SceneRendererIntegrationFixture::FindPass(stats, row);
			return pass != nullptr ? pass->DrawCalls : std::numeric_limits<uint32_t>::max();
		}

		// The sum of the RGB channels over the pixels of `image` in [x0, x1) x [y0, y1).
		uint64_t SumRegion(const Image& image, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1)
		{
			uint64_t sum = 0;
			for (uint32_t y = y0; y < y1; ++y)
				for (uint32_t x = x0; x < x1; ++x)
					for (size_t channel = 0; channel < 3; ++channel)
						sum += static_cast<uint64_t>(Test::SceneRendererIntegrationFixture::Channel(image, x, y, channel));
			return sum;
		}

		// The renderer's SceneVelocity, a motion per scene pixel in row-major order.
		std::vector<glm::vec2> ReadVelocity(GraphicsDevice& device, SceneRenderer& renderer)
		{
			nvrhi::ITexture* texture = renderer.GetSceneVelocityTexture();
			REQUIRE(texture != nullptr);
			Readback readback(device);
			const Result<Image> image = readback.ReadTexture(*texture);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			std::vector<uint16_t> halves(image->Pixels.size() / sizeof(uint16_t));
			std::memcpy(halves.data(), image->Pixels.data(), halves.size() * sizeof(uint16_t));
			std::vector<glm::vec2> motion;
			for (size_t index = 0; index + 1 < halves.size(); index += 2)
				motion.emplace_back(glm::unpackHalf1x16(halves[index]), glm::unpackHalf1x16(halves[index + 1]));
			return motion;
		}

		// The pixels where `a` and `b` differ.
		std::vector<glm::uvec2> DifferingPixels(const Image& a, const Image& b)
		{
			std::vector<glm::uvec2> pixels;
			for (uint32_t y = 0; y < Size; ++y)
			{
				for (uint32_t x = 0; x < Size; ++x)
				{
					for (size_t channel = 0; channel < 4; ++channel)
					{
						if (Test::SceneRendererIntegrationFixture::Channel(a, x, y, channel) != Test::SceneRendererIntegrationFixture::Channel(b, x, y, channel))
						{
							pixels.emplace_back(x, y);
							break;
						}
					}
				}
			}
			return pixels;
		}

		// The screen rectangle of world box [low, high] seen by `viewProjection`, widened by `margin` pixels.
		std::pair<glm::vec2, glm::vec2> ProjectBox(const glm::mat4& viewProjection, const glm::vec3& low, const glm::vec3& high, float margin)
		{
			glm::vec2 first(std::numeric_limits<float>::max());
			glm::vec2 last(std::numeric_limits<float>::lowest());
			for (uint32_t corner = 0; corner < 8; ++corner)
			{
				const glm::vec3 point((corner & 1) != 0 ? high.x : low.x, (corner & 2) != 0 ? high.y : low.y, (corner & 4) != 0 ? high.z : low.z);
				const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
				const glm::vec2 pixel((clip.x / clip.w * 0.5f + 0.5f) * Size, (0.5f - clip.y / clip.w * 0.5f) * Size);
				first = glm::min(first, pixel);
				last = glm::max(last, pixel);
			}
			return { first - margin, last + margin };
		}

		bool IsInside(const glm::uvec2& pixel, const std::pair<glm::vec2, glm::vec2>& rectangle)
		{
			const glm::vec2 centre(static_cast<float>(pixel.x) + 0.5f, static_cast<float>(pixel.y) + 0.5f);
			return !glm::any(glm::lessThan(centre, rectangle.first)) && !glm::any(glm::greaterThan(centre, rectangle.second));
		}

		// Whether `a` and `b` hold the same bytes in rows [y0, y1).
		bool RowsEqual(const Image& a, const Image& b, uint32_t y0, uint32_t y1)
		{
			for (uint32_t y = y0; y < y1; ++y)
				if (!std::ranges::equal(a.GetRow(y), b.GetRow(y)))
					return false;
			return true;
		}

	}

	TEST_SUITE(Test::GpuSuite)
	{
		// A camera 1.5 m under a wide double-sided roof looks along it: below its eye level it sees only the space under the
		// roof, where the occlusion map hides every drop, so those rows match the dry render's bytes; without the roof the same
		// rows show rain. A camera above a 2 m roof (no other surface) sees the splashes: with Splashes the image changes only
		// inside the roof's projected rectangle (the crowns standing on its top), and every slot is drawn.
		TEST_CASE("Precipitation: no drop draws under a roof, and splashes sit on its top")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot dry = MakeView(fixture, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f));
				dry.Meshes.push_back(MakeRoof(glm::vec3(0.0f, 2.5f, 0.0f), 30.0f));
				const Image without = fixture.Render(dry);
				RenderSnapshot wet = dry;
				wet.Weather = MakeRain();
				const Image under = fixture.Render(wet);
				const RenderStats stats = fixture.Renderer().GetRenderStats();
				CHECK(stats.PrecipitationDrops == MaxPrecipitationDrops);
				CHECK(stats.PrecipitationSplashes == MaxPrecipitationSplashes);
				CHECK(GetRowDraws(fixture, "PrecipitationOcclusion") > 0);
				CHECK(GetRowDraws(fixture, "Precipitation") == 2);
				// Rows 70 and below look below the eye's level, under the roof.
				CHECK(RowsEqual(under, without, 70, Size));
				RenderSnapshot open = wet;
				open.Meshes.clear();
				RenderSnapshot openDry = dry;
				openDry.Meshes.clear();
				const Image openWithout = fixture.Render(openDry);
				const Image openRain = fixture.Render(open);
				CHECK_FALSE(RowsEqual(openRain, openWithout, 70, Size));

				// From above: a 2 m roof, the splashes on its top only.
				RenderSnapshot above = MakeView(fixture, glm::vec3(0.0f, 6.0f, 3.0f), glm::vec3(0.0f, 2.5f, 0.0f));
				above.Meshes.push_back(MakeRoof(glm::vec3(0.0f, 2.5f, 0.0f), 1.0f));
				above.Weather = MakeRain();
				above.Weather.Splashes = false;
				const Image noSplashes = fixture.Render(above);
				above.Weather.Splashes = true;
				const Image splashes = fixture.Render(above);
				// The roof's rectangle and the crowns standing on it (SplashSize high, SplashSize either side of their point),
				// projected, widened by two pixels.
				const glm::mat4 viewProjection = above.Camera.Projection * above.Camera.View;
				const float reach = 1.0f + above.Weather.SplashSize;
				glm::vec2 low(std::numeric_limits<float>::max());
				glm::vec2 high(std::numeric_limits<float>::lowest());
				for (const float y : { 2.5f, 2.5f + above.Weather.SplashSize })
				{
					for (const glm::vec2 corner : { glm::vec2(-reach, -reach), glm::vec2(reach, -reach), glm::vec2(-reach, reach), glm::vec2(reach, reach) })
					{
						const glm::vec4 clip = viewProjection * glm::vec4(corner.x, y, corner.y, 1.0f);
						const glm::vec2 pixel((clip.x / clip.w * 0.5f + 0.5f) * Size, (0.5f - clip.y / clip.w * 0.5f) * Size);
						low = glm::min(low, pixel);
						high = glm::max(high, pixel);
					}
				}
				uint32_t changed = 0;
				uint32_t outside = 0;
				for (uint32_t y = 0; y < Size; ++y)
				{
					for (uint32_t x = 0; x < Size; ++x)
					{
						bool same = true;
						for (size_t channel = 0; channel < 4; ++channel)
							same = same && Test::SceneRendererIntegrationFixture::Channel(splashes, x, y, channel) == Test::SceneRendererIntegrationFixture::Channel(noSplashes, x, y, channel);
						if (same)
							continue;
						++changed;
						const glm::vec2 centre(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
						if (glm::any(glm::lessThan(centre, low - 2.0f)) || glm::any(glm::greaterThan(centre, high + 2.0f)))
							++outside;
					}
				}
				CHECK(changed > 0);
				CHECK(outside == 0);

				// The W61.2 review's finding 1: the splashes spread over the drops' box. The rain's box is about a camera at (0, 6, 0)
				// (CameraData::Position), seen from far above (the view's own matrix); a 30 m roof under the whole box takes every
				// splash, which lands inside the box's footprint and in each of its quarters.
				RenderSnapshot spread = MakeView(fixture, glm::vec3(0.0f, 24.0f, 12.0f), glm::vec3(0.0f, 2.5f, 0.0f));
				spread.Camera.Position = glm::vec3(0.0f, 6.0f, 0.0f);
				spread.Meshes.push_back(MakeRoof(glm::vec3(0.0f, 2.5f, 0.0f), 30.0f));
				spread.Weather = MakeRain();
				spread.Weather.SplashSize = 1.0f;
				spread.Weather.Splashes = false;
				const Image spreadWithout = fixture.Render(spread);
				spread.Weather.Splashes = true;
				const Image spreadWith = fixture.Render(spread);
				const WeatherFrame frame = MakeWeatherFrame(spread.Weather, spread.Wind, glm::dvec3(spread.Camera.Position));
				const glm::vec3 boxLow(frame.BoxMin);
				const float side = 2.0f * spread.Weather.Area;
				const glm::mat4 spreadViewProjection = spread.Camera.Projection * spread.Camera.View;
				const float crown = spread.Weather.SplashSize;
				const auto footprint = ProjectBox(spreadViewProjection, glm::vec3(boxLow.x - crown, 2.5f, boxLow.z - crown),
					glm::vec3(boxLow.x + side + crown, 2.5f + crown, boxLow.z + side + crown), 2.0f);
				const std::vector<glm::uvec2> splashed = DifferingPixels(spreadWith, spreadWithout);
				CHECK(splashed.size() > 100);
				CHECK(std::ranges::all_of(splashed, [&footprint](const glm::uvec2& pixel)
				{
					return IsInside(pixel, footprint);
				}));
				for (uint32_t quarter = 0; quarter < 4; ++quarter)
				{
					CAPTURE(quarter);
					const glm::vec3 corner(boxLow.x + 0.5f * side * static_cast<float>(quarter & 1), 2.5f, boxLow.z + 0.5f * side * static_cast<float>(quarter >> 1));
					const auto rectangle = ProjectBox(spreadViewProjection, corner + glm::vec3(1.0f, 0.0f, 1.0f),
						corner + glm::vec3(0.5f * side - 1.0f, 0.0f, 0.5f * side - 1.0f), 0.0f);
					CHECK(std::ranges::any_of(splashed, [&rectangle](const glm::uvec2& pixel)
					{
						return IsInside(pixel, rectangle);
					}));
				}

				// The W61.2 review's finding 3: under the sea no splash lands on the seabed (correction 8): a camera under an
				// Ocean whose base is 2 m above the floor sees the same bytes with and without splashes.
				RenderSnapshot underwater = MakeView(fixture, glm::vec3(0.0f, 1.0f, 3.0f), glm::vec3(0.0f, 0.0f, -2.0f));
				underwater.Meshes.push_back(MakeRoof(glm::vec3(0.0f), 30.0f));
				underwater.Waters.push_back(WaterItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, 0.0f)), .Entity = UUID(64) });
				underwater.Weather = MakeRain();
				underwater.Weather.SplashSize = 0.5f;
				underwater.Weather.Splashes = false;
				const Image seabed = fixture.Render(underwater);
				underwater.Weather.Splashes = true;
				CHECK(DifferingPixels(fixture.Render(underwater), seabed).empty());
			}
			device.RunGarbageCollection();
		}

		// A spot light shines straight down at the left of a view of rain, with no other light and a black ambient: the drops in
		// its cone take its light (the left half brighter than the dry render), those outside it stay as dark as the dry
		// render's black (the right half unchanged).
		TEST_CASE("Precipitation: drops in a spot light's cone are brighter than drops outside it")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot dry = MakeView(fixture, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f));
				dry.Environment.FallbackColor = glm::vec3(0.0f);
				dry.Lights = { LightData{ .Type = RenderLightType::Spot,
					.Intensity = 60.0f,
					.Position = glm::vec3(-2.5f, 5.0f, -5.0f),
					.Direction = glm::vec3(0.0f, -1.0f, 0.0f),
					.Range = 12.0f,
					.InnerConeAngle = 10.0f,
					.OuterConeAngle = 15.0f } };
				const Image without = fixture.Render(dry);
				RenderSnapshot wet = dry;
				wet.Weather = MakeRain();
				wet.Weather.Splashes = false;
				const Image rain = fixture.Render(wet);
				const uint64_t leftDry = SumRegion(without, 0, Size / 2, 0, Size);
				const uint64_t rightDry = SumRegion(without, Size / 2, Size, 0, Size);
				const uint64_t left = SumRegion(rain, 0, Size / 2, 0, Size);
				const uint64_t right = SumRegion(rain, Size / 2, Size, 0, Size);
				CHECK(left > leftDry + 1000);
				CHECK(right == rightDry);
				CHECK(left - leftDry > right - rightDry);
			}
			device.RunGarbageCollection();
		}

		// Snow draws its flakes as discs of DropWidth whatever DropLength (two snow renders differing only in DropLength are the
		// same bytes, where rain's streaks change), and no splash: no splash slot is counted or drawn with Splashes set.
		TEST_CASE("Precipitation: snow falls as discs and makes no splash")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot view = MakeView(fixture, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f));
				view.Meshes.push_back(MakeRoof(glm::vec3(0.0f, -1.0f, -3.0f), 2.0f));
				const Image dry = fixture.Render(view);
				view.Weather = MakeRain();
				view.Weather.Precipitation = RenderPrecipitation::Snow;
				view.Weather.Rate = 0.25f;
				view.Weather.DropWidth = 0.05f;
				view.Weather.DropLength = 0.0f;
				const Image shortSnow = fixture.Render(view);
				CHECK(fixture.Renderer().GetRenderStats().PrecipitationDrops == MaxPrecipitationDrops / 4);
				CHECK(fixture.Renderer().GetRenderStats().PrecipitationSplashes == 0);
				CHECK(GetRowDraws(fixture, "Precipitation") == 1);
				CHECK(shortSnow.Pixels != dry.Pixels);
				view.Weather.DropLength = 2.0f;
				const Image longSnow = fixture.Render(view);
				CHECK(longSnow.Pixels == shortSnow.Pixels);
				view.Weather.Precipitation = RenderPrecipitation::Rain;
				view.Weather.Splashes = false;
				const Image longRain = fixture.Render(view);
				view.Weather.DropLength = 0.0f;
				const Image shortRain = fixture.Render(view);
				CHECK(longRain.Pixels != shortRain.Pixels);
			}
			device.RunGarbageCollection();
		}

		// M29's rule for the occlusion face: a render that continues the view's history with nothing moved keeps the map (its row
		// draws nothing), though the roof's material sways in a gusty Wind whose phases move every render (the face draws it
		// unswayed); moving the roof redraws it, once. A terrain without CastShadows stops rain too: alone in the scene, it is
		// drawn into the map (the row's draws), while no light's face draws it (no TerrainShadows row).
		TEST_CASE("Precipitation: a still scene keeps the occlusion map, and a moved caster redraws it")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot view = MakeView(fixture, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f));
				view.Weather = MakeRain();
				view.Wind = RenderWind{ .Enabled = true, .Strength = 3.0f, .GustStrength = 4.0f, .GustFrequency = 0.5f, .Time = 2.0 };
				view.Meshes.push_back(MakeRoof(glm::vec3(0.0f, 3.0f, -2.0f), 2.0f, WindMaterialHandle));
				const auto render = [&view, &device, &fixture](double time)
				{
					view.Wind.Time = time;
					view.Weather.Time = time;
					view.FrameIndex += 1;
					const Status rendered = RenderStatus(device, fixture, view);
					REQUIRE_MESSAGE(rendered.has_value(), rendered.error().ToString());
					view.Camera.PreviousViewProjection = view.Camera.Projection * view.Camera.View;
					return GetRowDraws(fixture, "PrecipitationOcclusion");
				};
				CHECK(render(2.0) > 0);
				CHECK(render(2.4) == 0);
				CHECK(render(2.8) == 0);
				view.Meshes.front().World = glm::translate(glm::mat4(1.0f), glm::vec3(0.5f, 0.0f, 0.0f)) * view.Meshes.front().World;
				CHECK(render(3.2) > 0);
				CHECK(render(3.6) == 0);

				// The W61.2 review's finding 5 (b): the face draws its casters unswayed. A sloped roof of a swaying material, its
				// vertices up to 1 m above its origin so the gusts bend it, wholly above the eye, over snow (whose flakes take no gust): two renders
				// that each start a new history (the map redrawn) at two gust phases hide the same flakes under the roof, so the
				// rows below the eye's level, which see the space under it and not the roof, are the same bytes.
				RenderSnapshot calm = MakeView(fixture, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f));
				calm.Weather = MakeRain();
				calm.Weather.Precipitation = RenderPrecipitation::Snow;
				calm.Weather.DropWidth = 0.05f;
				calm.Wind = RenderWind{ .Enabled = true, .Strength = 2.0f, .GustStrength = 6.0f, .GustFrequency = 0.5f, .Turbulence = 0.0f };
				MeshDrawItem sloped = MakeRoof(glm::vec3(0.0f, 2.8f, -3.0f), 2.0f, WindMaterialHandle);
				sloped.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.8f, -3.0f))
					* glm::rotate(glm::mat4(1.0f), glm::radians(-60.0f), glm::vec3(1.0f, 0.0f, 0.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, 2.0f, 1.0f));
				calm.Meshes = { sloped };
				calm.Wind.Time = 1.0;
				const Image firstPhase = fixture.Render(calm);
				CHECK(GetRowDraws(fixture, "PrecipitationOcclusion") > 0);
				calm.Wind.Time = 2.3;
				const Image secondPhase = fixture.Render(calm);
				CHECK(GetRowDraws(fixture, "PrecipitationOcclusion") > 0);
				CHECK(RowsEqual(firstPhase, secondPhase, 70, Size));

				// The terrain alone, without CastShadows.
				view.Meshes.clear();
				view.Terrains.push_back(MakeTerrain(-1.0f));
				CHECK(render(4.0) > 0);
				CHECK(fixture.Renderer().GetRenderStats().TerrainShadowDraws == 0);
				CHECK(Test::SceneRendererIntegrationFixture::FindPass(fixture.Renderer().GetRenderStats(), "TerrainShadows") == nullptr);
				CHECK(render(4.4) == 0);
			}
			device.RunGarbageCollection();
		}

		// The drops are a function of the weather's time, seed and camera cell alone: a render after another time and a new
		// history draws the first render's bytes again; an edit scene's weather, at time 0, draws its drops (frozen there:
		// another render at 0 is the same bytes), and time moves them.
		TEST_CASE("Precipitation: two captures at one time are byte-identical, and an edit scene draws its drops at time 0")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot view = MakeView(fixture, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f));
				view.Meshes.push_back(MakeRoof(glm::vec3(1.0f, 2.0f, -3.0f), 1.0f));
				const Image dry = fixture.Render(view);
				view.Weather = MakeRain();
				view.Weather.Time = 3.25;
				const Image first = fixture.Render(view);
				RenderSnapshot later = view;
				later.Weather.Time = 7.5;
				const Image other = fixture.Render(later);
				const Image second = fixture.Render(view);
				CHECK(other.Pixels != first.Pixels);
				CHECK(second.Pixels == first.Pixels);

				view.Weather.Time = 0.0;
				const Image edit = fixture.Render(view);
				const Image editAgain = fixture.Render(view);
				CHECK(edit.Pixels != dry.Pixels);
				CHECK(editAgain.Pixels == edit.Pixels);
				view.Weather.Time = 0.1;
				CHECK(fixture.Render(view).Pixels != edit.Pixels);

				// The W61.2 review's finding 5 (a): under TAA the drops write their motion (PrecipitationVelocity, the row's third
				// draw): a render continuing the history 0.1 s later moves the drops down the screen, where the dry scene's
				// motion is zero.
				RenderSnapshot taa = view;
				taa.Post.AntiAliasing = RenderAntiAliasing::Taa;
				taa.Weather.Splashes = false;
				const auto renderTaa = [&fixture, &device](RenderSnapshot& snapshot, double time)
				{
					snapshot.Camera.PreviousViewProjection.reset();
					snapshot.Weather.Time = time;
					fixture.Submit(snapshot);
					snapshot.Camera.PreviousViewProjection = snapshot.Camera.Projection * snapshot.Camera.View;
					snapshot.Weather.Time = time + 0.1;
					snapshot.FrameIndex += 1;
					fixture.Submit(snapshot);
					return ReadVelocity(device, fixture.Renderer());
				};
				const std::vector<glm::vec2> wetMotion = renderTaa(taa, 2.0);
				CHECK(GetRowDraws(fixture, "Precipitation") == 2);
				RenderSnapshot dryTaa = taa;
				dryTaa.Weather = {};
				const std::vector<glm::vec2> dryMotion = renderTaa(dryTaa, 2.0);
				REQUIRE(wetMotion.size() == dryMotion.size());
				uint32_t falling = 0;
				uint32_t rising = 0;
				for (size_t index = 0; index < wetMotion.size(); ++index)
				{
					if (wetMotion[index] == dryMotion[index])
						continue;
					CHECK(dryMotion[index] == glm::vec2(0.0f));
					// Screen Y grows downward: a falling drop moved toward larger Y since the previous render.
					if (wetMotion[index].y > 0.5f)
						++falling;
					else if (wetMotion[index].y < -0.5f)
						++rising;
				}
				CHECK(falling > 0);
				CHECK(rising == 0);
			}
			device.RunGarbageCollection();
		}

		// Decision 3D's views: a mirror view draws no drops (its row's draws are the dry scene's), a texture view's child draws
		// none (its row's draws, the child's, are the dry scene's), while the main view draws them; a probe capture's cube is
		// the dry scene's texels.
		TEST_CASE("Precipitation: mirror views, texture views and probe captures draw no precipitation")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot dry = MakeView(fixture, glm::vec3(0.0f, 1.5f, 2.0f), glm::vec3(0.0f, 0.0f, -2.0f));
				const MeshDrawItem floor = MakeRoof(glm::vec3(0.0f, 0.0f, -2.0f), 3.0f);
				dry.Meshes.push_back(floor);
				dry.PlanarReflections.push_back(PlanarReflectionItem{ .World = floor.World, .Normal = glm::vec3(0.0f, 0.0f, 1.0f), .Entity = floor.Entity });
				CameraData child = dry.Camera;
				child.ViewportWidth = 32;
				child.ViewportHeight = 32;
				child.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 2.0f, 0.1f, 100.0f, 32, 32);
				child.Entity = UUID(63);
				dry.TextureViews.push_back(TextureViewItem{ .Camera = child, .Width = 32, .Height = 32, .UpdateInterval = 1, .Path = RenderTextureViewPath::Full });
				fixture.Submit(dry);
				const uint32_t mirrorDry = GetRowDraws(fixture, "PlanarReflection0");
				const uint32_t childDry = GetRowDraws(fixture, "TextureView0");
				REQUIRE(mirrorDry != std::numeric_limits<uint32_t>::max());
				REQUIRE(childDry != std::numeric_limits<uint32_t>::max());
				RenderSnapshot wet = dry;
				wet.Weather = MakeRain();
				fixture.Submit(wet);
				CHECK(GetRowDraws(fixture, "Precipitation") == 2);
				CHECK(GetRowDraws(fixture, "PlanarReflection0") == mirrorDry);
				CHECK(GetRowDraws(fixture, "TextureView0") == childDry);

				Result<Scope<ProbeCapture>> capture = ProbeCapture::Create(device, fixture.Pipelines(), fixture.Cache(), fixture.Assets());
				REQUIRE_MESSAGE(capture.has_value(), capture.error().ToString());
				RenderSnapshot probe = dry;
				probe.PlanarReflections.clear();
				probe.TextureViews.clear();
				const Result<ProbeCubeCapture> dryCube = (*capture)->Capture(probe, glm::vec3(0.0f, 1.0f, -2.0f), 16);
				REQUIRE_MESSAGE(dryCube.has_value(), dryCube.error().ToString());
				probe.Weather = MakeRain();
				const Result<ProbeCubeCapture> wetCube = (*capture)->Capture(probe, glm::vec3(0.0f, 1.0f, -2.0f), 16);
				REQUIRE_MESSAGE(wetCube.has_value(), wetCube.error().ToString());
				for (size_t face = 0; face < 6; ++face)
					CHECK(wetCube->Faces[face] == dryCube->Faces[face]);
			}
			device.RunGarbageCollection();
		}

		// Out of memory (Architecture §8.14 item 7): while the occlusion map cannot be created, a render with rain returns the
		// error and draws the dry image, with no drop counted and no Precipitation row; the next render creates the map and
		// draws the rain.
		TEST_CASE("Precipitation: an occlusion map that cannot be created draws no precipitation and fails nothing else")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot dry = MakeView(fixture, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f));
				dry.Meshes.push_back(MakeRoof(glm::vec3(1.0f, 2.0f, -3.0f), 1.0f));
				const Image without = fixture.Render(dry);
				RenderSnapshot wet = dry;
				wet.Weather = MakeRain();
				Status failed;
				{
					const Test::TextureCreationFails fails(device, [](const nvrhi::TextureDesc& desc)
					{
						return desc.width == PrecipitationOcclusionSize && desc.height == PrecipitationOcclusionSize && desc.arraySize == 1
							&& desc.isRenderTarget;
					});
					failed = RenderStatus(device, fixture, wet);
					CHECK(fails.GetFailedCount() > 0);
				}
				REQUIRE_FALSE(failed.has_value());
				CHECK_FALSE(device.IsLost());
				CHECK(fixture.Renderer().GetRenderStats().PrecipitationDrops == 0);
				CHECK(GetRowDraws(fixture, "Precipitation") == std::numeric_limits<uint32_t>::max());
				CHECK(fixture.Read().Pixels == without.Pixels);
				const Status recovered = RenderStatus(device, fixture, wet);
				REQUIRE_MESSAGE(recovered.has_value(), recovered.error().ToString());
				CHECK(fixture.Renderer().GetRenderStats().PrecipitationDrops == MaxPrecipitationDrops);
				CHECK(fixture.Read().Pixels != without.Pixels);
			}
			device.RunGarbageCollection();
		}
	}

}
