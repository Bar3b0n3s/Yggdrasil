#include "TestsPCH.h"
#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Core/Log.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/TemporalHistory.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/SkyComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WeatherComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

// U09's check on the GPU (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3A to 3F and 4.6): the cockpit rig
// of the brief, an aircraft whose eye camera and red panel (0.7 m before the eye) are its children, under a cabin roof that
// shades part of the panel from a cascaded sun, rendered with TAA at 320 x 180 at home and at the far places (multiples of
// RenderOriginGrid nearest the brief's two, the map's corner and 100 km). Each view's origin is held 256 m from its camera on
// every axis, the farthest a view keeps its origin (RenderOriginReach), where render space's float step is coarsest: decision
// 4.6's measurement. Its anchor is home's (AnchorOrigin = Origin - the place), as a far twin's (decision 3M), so the cascades'
// texel grid falls on the rig as at home.

namespace Engine {

	namespace {

		constexpr uint32_t Width = 320;
		constexpr uint32_t Height = 180;
		constexpr AssetHandle QuadMesh{ 8910 }; // the fixture's 2 x 2 quad facing +Z
		constexpr AssetHandle PanelMaterial{ 0x6869000000000001ull };
		constexpr AssetHandle RoofMaterial{ 0x6869000000000002ull };
		constexpr AssetHandle PostMaterial{ 0x6869000000000003ull };
		constexpr uint32_t WarmUpFrames = 2 * CaptureWarmupFrames; // TAA's jitter sequence twice, its history settled
		constexpr uint32_t MeasuredFrames = 16;

		constexpr std::array<glm::dvec3, 5> Places{ glm::dvec3(0.0), glm::dvec3(7936.0, 0.0, 7936.0), glm::dvec3(15104.0, 0.0, 15104.0),
			glm::dvec3(24576.0, 0.0, 24576.0), glm::dvec3(99840.0, 0.0, 0.0) };

		void PublishMaterials(Test::SceneRendererIntegrationFixture& fixture)
		{
			MaterialData panel;
			panel.BaseColor = glm::vec4(0.9f, 0.05f, 0.05f, 1.0f);
			panel.Roughness = 0.7f;
			panel.DoubleSided = true;
			fixture.Assets().Publish(PanelMaterial, CreateRef<MaterialData>(std::move(panel)));
			MaterialData roof;
			roof.BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
			roof.Roughness = 0.9f;
			roof.DoubleSided = true;
			fixture.Assets().Publish(RoofMaterial, CreateRef<MaterialData>(std::move(roof)));
			MaterialData post;
			post.BaseColor = glm::vec4(0.8f, 0.6f, 0.2f, 1.0f);
			post.Roughness = 0.6f;
			post.Wind = MaterialWind{ .Enabled = true, .Bend = 0.6f, .Branch = 0.2f, .Flutter = 0.05f, .Stiffness = 0.2f };
			fixture.Assets().Publish(PostMaterial, CreateRef<MaterialData>(std::move(post)));
		}

		void SetLocal(Entity entity, const glm::vec3& translation, const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f), const glm::vec3& scale = glm::vec3(1.0f))
		{
			entity.Patch<TransformComponent>([&translation, &rotation, &scale](TransformComponent& transform)
			{
				transform.Translation = translation;
				transform.Rotation = rotation;
				transform.Scale = scale;
			});
		}

		void AddMesh(Entity entity, AssetHandle material)
		{
			MeshRendererComponent renderer;
			renderer.Mesh = TypedAssetHandle<AssetType::Mesh>(QuadMesh);
			renderer.Materials = { TypedAssetHandle<AssetType::Material>(material) };
			entity.AddComponent<MeshRendererComponent>(renderer);
		}

		// The rig: the eye 1.2 m up, the panel (0.3 m square, tilted back 40 degrees toward the eye and the sky) 0.7 m before it,
		// the roof (a 2 m square, level) above both with its rear edge over the panel's middle, so its shadow covers the panel's
		// far half; and a sun from high ahead with four cascades.
		struct Rig
		{
			Entity Aircraft{};
			Entity Eye{};
		};

		Rig CreateRig(Scene& scene)
		{
			Rig rig;
			rig.Aircraft = scene.CreateEntity("Aircraft");
			rig.Eye = scene.CreateEntity("Eye", rig.Aircraft);
			SetLocal(rig.Eye, glm::vec3(0.0f, 1.2f, 0.0f));
			rig.Eye.AddComponent<CameraComponent>(CameraComponent{ .VerticalFov = 60.0f, .NearClip = 0.05f, .Primary = true });
			Entity panel = scene.CreateEntity("Panel", rig.Aircraft);
			SetLocal(panel, glm::vec3(0.0f, 1.05f, -0.7f), glm::angleAxis(glm::radians(-40.0f), glm::vec3(1.0f, 0.0f, 0.0f)), glm::vec3(0.15f));
			AddMesh(panel, PanelMaterial);
			Entity roof = scene.CreateEntity("Roof", rig.Aircraft);
			SetLocal(roof, glm::vec3(0.0f, 1.6f, -1.5f), glm::angleAxis(glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
			AddMesh(roof, RoofMaterial);
			// An ambient light that keeps the shaded half of the panel well above the panel test's threshold.
			Entity environment = scene.CreateEntity("Environment");
			environment.AddComponent<EnvironmentComponent>().FallbackColor = glm::vec3(0.35f);
			Entity sun = scene.CreateEntity("Sun");
			SetLocal(sun, glm::vec3(0.0f), glm::angleAxis(glm::radians(-70.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
			sun.AddComponent<DirectionalLightComponent>(DirectionalLightComponent{ .Intensity = 3.0f, .ShadowDistance = 30.0f, .CascadeCount = 4 });
			return rig;
		}

		// Decision 3H's world: a camera 200 m from the world origin looking out to sea a little above the horizon, three posts
		// swaying in a gusting wind (their material's wind) and casting the sun's cascaded shadows, and a cloud layer under a Sky
		// lit by its sun; with `watersAndRain`, an Ocean with two waves, its detail and foam, and rain.
		void CreateAnchoredWorld(Scene& scene, bool watersAndRain)
		{
			Entity camera = scene.CreateEntity("Camera");
			SetLocal(camera, glm::vec3(200.0f, 3.0f, 40.0f), glm::angleAxis(glm::radians(6.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
			camera.AddComponent<CameraComponent>(CameraComponent{ .VerticalFov = 60.0f, .NearClip = 0.1f, .FarClip = 3000.0f, .Primary = true });
			for (int index = 0; index < 3; ++index)
			{
				Entity post = scene.CreateEntity("Post");
				const float step = static_cast<float>(index);
				SetLocal(post, glm::vec3(196.0f + 4.0f * step, 1.0f, 30.0f - 3.0f * step), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(0.25f, 3.0f, 0.25f));
				MeshRendererComponent renderer;
				renderer.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
				renderer.Materials = { TypedAssetHandle<AssetType::Material>(PostMaterial) };
				post.AddComponent<MeshRendererComponent>(renderer);
			}
			Entity sun = scene.CreateEntity("Sun");
			SetLocal(sun, glm::vec3(0.0f), glm::angleAxis(glm::radians(35.0f), glm::vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(glm::radians(-30.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
			sun.AddComponent<DirectionalLightComponent>(DirectionalLightComponent{ .Intensity = 3.0f, .ShadowDistance = 60.0f, .CascadeCount = 2 });
			scene.CreateEntity("Sky").AddComponent<SkyComponent>().Clouds = 0.65f;
			WindComponent& wind = scene.CreateEntity("Wind").AddComponent<WindComponent>();
			wind.Direction = glm::vec3(0.6f, 0.0f, 0.8f);
			wind.Strength = 6.0f;
			wind.GustStrength = 4.0f;
			wind.GustFrequency = 0.3f;
			if (!watersAndRain)
				return;
			WaterComponent& water = scene.CreateEntity("Sea").AddComponent<WaterComponent>();
			water.Waves = { WaterWave{ .Direction = 20.0f, .Wavelength = 12.0f, .Amplitude = 0.25f, .Steepness = 0.5f },
				WaterWave{ .Direction = 110.0f, .Wavelength = 5.0f, .Amplitude = 0.08f, .Steepness = 0.3f } };
			scene.CreateEntity("Rain").AddComponent<WeatherComponent>();
		}

		// `scene` extracted at `origin` (its AnchorOrigin with it, as in a running game) and rendered without TAA.
		[[nodiscard]] Image RenderAtOrigin(Test::SceneRendererIntegrationFixture& fixture, Scene& scene, const glm::dvec3& origin, uint64_t frameIndex)
		{
			RenderExtractionRequest request{ .Width = Width, .Height = Height, .Alpha = 1.0f };
			request.SimulationTime = 37.25;
			request.Origin = origin;
			Result<RenderSnapshot> extracted = ExtractRenderSnapshot(scene, request);
			REQUIRE_MESSAGE(extracted.has_value(), extracted.error().ToString());
			RenderSnapshot snapshot = std::move(*extracted);
			REQUIRE(snapshot.Origin == origin);
			REQUIRE(snapshot.AnchorOrigin == origin);
			snapshot.Post = fixture.Snapshot().Post;
			snapshot.Quality.ShadowMapSize = 1024;
			snapshot.FrameIndex = frameIndex;
			return fixture.Render(snapshot);
		}

		// How far two images of one size lie apart: the pixels with any channel apart, and the largest channel difference.
		struct ImageDifference
		{
			size_t Apart = 0;
			int Largest = 0;
		};

		[[nodiscard]] ImageDifference CompareImages(const Image& first, const Image& second)
		{
			ImageDifference difference;
			for (size_t pixel = 0; pixel + 4 <= first.Pixels.size(); pixel += 4)
			{
				int largest = 0;
				for (size_t channel = 0; channel < 4; ++channel)
					largest = std::max(largest, std::abs(std::to_integer<int>(second.Pixels[pixel + channel]) - std::to_integer<int>(first.Pixels[pixel + channel])));
				difference.Apart += largest > 0 ? 1 : 0;
				difference.Largest = std::max(difference.Largest, largest);
			}
			return difference;
		}

		// Decision 3H's world (CreateAnchoredWorld) extracted and rendered at origins (256, 0, 0) and a grid step further on
		// every axis, (512, 256, 256), each view's anchor its own origin, as a running game's two views either side of an
		// origin move; `stats` are the first render's.
		[[nodiscard]] ImageDifference RenderWorldAtTwoOrigins(Test::HeadlessGpuFixture& gpu, bool watersAndRain, RenderStats& stats)
		{
			Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
			PublishMaterials(fixture);
			Test::SceneTestFixture sceneFixture(1, true);
			Scene& scene = sceneFixture.GetScene();
			CreateAnchoredWorld(scene, watersAndRain);
			TransformSystem::Update(scene);
			const glm::dvec3 first(256.0, 0.0, 0.0);
			const Image atFirst = RenderAtOrigin(fixture, scene, first, 1);
			stats = fixture.Renderer().GetRenderStats();
			const Image atSecond = RenderAtOrigin(fixture, scene, first + glm::dvec3(RenderOriginGrid), 2);
			REQUIRE(atSecond.Pixels.size() == atFirst.Pixels.size());
			const ImageDifference difference = CompareImages(atFirst, atSecond);
			ENGINE_CORE_INFO("Two origins a grid step apart ({}): {} pixels apart, the largest difference {}/255",
				watersAndRain ? "with waters and rain" : "without waters and rain", difference.Apart, difference.Largest);
			return difference;
		}

		// Every entity's current pose as its previous one, with its precise translation (the play session's interpolation
		// snapshot).
		void SnapshotPreviousPoses(Scene& scene)
		{
			entt::registry& registry = scene.GetRegistry();
			for (const auto [entity, world] : registry.view<WorldTransformComponent>().each())
				registry.emplace_or_replace<PreviousWorldTransformComponent>(entity, world.Matrix, world.Translation);
		}

		// The aircraft's position at `tick` (60 Hz) from `place`: flying 112 km/h along -Z when `flying`, written as a game writes
		// it, in double, rounded once to its float Transform.
		glm::vec3 AircraftPosition(const glm::dvec3& place, double tick, bool flying)
		{
			constexpr double Speed = 112.0 / 3.6; // metres per second
			return glm::vec3(place + glm::dvec3(0.0, 0.0, flying ? -Speed * tick / 60.0 : 0.0));
		}

		// Whether the pixel (x, y) is the panel's: red over the cabin's grey and the clear colour, lit or shaded.
		bool IsPanel(const Image& image, uint32_t x, uint32_t y)
		{
			const int red = Test::SceneRendererIntegrationFixture::Channel(image, x, y, 0);
			const int green = Test::SceneRendererIntegrationFixture::Channel(image, x, y, 1);
			const int blue = Test::SceneRendererIntegrationFixture::Channel(image, x, y, 2);
			return red > 12 && red > 2 * std::max(green, blue);
		}

		// The rig's TAA images at `place`, after WarmUpFrames, at 144 Hz over its 60 Hz ticks (the alpha varying), each view's
		// origin 256 m from the eye on every axis and its anchor home's.
		std::vector<Image> FlyAt(Test::SceneRendererIntegrationFixture& fixture, const glm::dvec3& place, bool flying)
		{
			Test::SceneTestFixture sceneFixture(1, true);
			Scene& scene = sceneFixture.GetScene();
			const Rig rig = CreateRig(scene);
			RenderViewHistory history;
			std::optional<glm::dvec3> origin;
			std::vector<Image> images;
			for (uint32_t frame = 0; frame < WarmUpFrames + MeasuredFrames; ++frame)
			{
				const double ticks = static_cast<double>(frame) * 60.0 / 144.0;
				const double tick = std::floor(ticks) + 1.0;
				const auto alpha = static_cast<float>(ticks + 1.0 - tick);
				SetLocal(rig.Aircraft, AircraftPosition(place, tick - 1.0, flying));
				TransformSystem::Update(scene);
				SnapshotPreviousPoses(scene);
				SetLocal(rig.Aircraft, AircraftPosition(place, tick, flying));
				TransformSystem::Update(scene);
				scene.SetInterpolationAlpha(alpha);
				if (!origin.has_value())
					origin = SelectRenderOrigin(ComputeRenderedTranslation(rig.Eye, alpha), std::nullopt) - glm::dvec3(RenderOriginReach);
				RenderExtractionRequest request{ .Width = Width, .Height = Height, .Alpha = alpha };
				request.Origin = origin;
				Result<RenderSnapshot> extracted = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(extracted.has_value(), extracted.error().ToString());
				RenderSnapshot snapshot = std::move(*extracted);
				snapshot.AnchorOrigin = snapshot.Origin - place;
				snapshot.Post = fixture.Snapshot().Post;
				snapshot.Post.AntiAliasing = RenderAntiAliasing::Taa;
				snapshot.Quality.ShadowMapSize = 2048;
				snapshot.Camera.ClearColor = glm::vec3(0.05f, 0.07f, 0.1f);
				history.Apply(snapshot, 1.0f / 144.0f);
				snapshot.FrameIndex = 1000 + frame;
				Image image = fixture.Render(snapshot);
				if (frame >= WarmUpFrames)
					images.push_back(std::move(image));
			}
			return images;
		}

		// The panel's centroid in `image`, in pixels: each of its pixels weighted by its red's excess over its green and blue,
		// so a pixel TAA blends with the background at the panel's edge counts by its share and the centroid moves smoothly
		// with the image (a pixel count would jump with every edge pixel that crosses a threshold).
		glm::dvec2 FindPanelCentroid(const Image& image)
		{
			glm::dvec2 sum(0.0);
			double weight = 0.0;
			size_t pixels = 0;
			for (uint32_t y = 0; y < image.Height; ++y)
			{
				for (uint32_t x = 0; x < image.Width; ++x)
				{
					const int red = Test::SceneRendererIntegrationFixture::Channel(image, x, y, 0);
					const int other = std::max(Test::SceneRendererIntegrationFixture::Channel(image, x, y, 1), Test::SceneRendererIntegrationFixture::Channel(image, x, y, 2));
					if (red <= other)
						continue;
					const auto excess = static_cast<double>(red - other);
					sum += excess * glm::dvec2(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5);
					weight += excess;
					pixels += IsPanel(image, x, y) ? 1 : 0;
				}
			}
			REQUIRE(pixels > 1000);
			return sum / weight;
		}

	}

	TEST_SUITE("Renderer")
	{
		// U09's probe on the GPU's own image: the red panel's centroid (its pixels' mean) moves under 0.2 px from frame to frame
		// while the aircraft flies at 112 km/h, and lies within 0.05 px of where it lies at home, at every test place. Decision
		// 4.6: the worst frame-to-frame motion, logged for each place, decides RenderOriginGrid (256 m while under 0.1 px).
		TEST_CASE("LargeWorld: a cockpit panel's centroid moves under 0.2 px a frame and within 0.05 px of home's at every test place" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishMaterials(fixture);
				std::vector<glm::dvec2> home;
				for (const glm::dvec3& place : Places)
				{
					CAPTURE(place.x);
					CAPTURE(place.z);
					const std::vector<Image> images = FlyAt(fixture, place, true);
					std::vector<glm::dvec2> centroids;
					for (const Image& image : images)
					{
						centroids.push_back(FindPanelCentroid(image));
						if (home.empty())
							ENGINE_CORE_INFO("LargeWorld panel at home, frame {}: centroid ({:.4f}, {:.4f})", centroids.size() - 1, centroids.back().x, centroids.back().y);
					}
					if (home.empty())
						home = centroids;
					double worstStep = 0.0;
					double worstFromHome = 0.0;
					for (size_t frame = 0; frame < centroids.size(); ++frame)
					{
						if (frame > 0)
							worstStep = std::max(worstStep, glm::length(centroids[frame] - centroids[frame - 1]));
						worstFromHome = std::max(worstFromHome, glm::length(centroids[frame] - home[frame]));
					}
					// Decision 4.6's measurement, in the run's log (a JUnit report keeps no message).
					ENGINE_CORE_INFO("LargeWorld panel at ({}, {}): worst frame-to-frame motion {:.4f} px, worst offset from home {:.4f} px", place.x, place.z, worstStep,
						worstFromHome);
					CHECK(worstStep < 0.2);
					CHECK(worstFromHome < 0.05);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// U09's second check: the cabin roof's shadow covers the panel's far half, and the hovering rig's image far out is home's
		// within 1/255 at every pixel, frame by frame through TAA's jitter: the shadow on the panel is as even and as placed as
		// at home (the cascades fitted in render space and snapped in the world, decision 3F).
		TEST_CASE("LargeWorld: the cabin's shadow on the panel is as even far out as at home" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishMaterials(fixture);
				const std::vector<Image> home = FlyAt(fixture, Places.front(), false);
				// The shadow lies on the panel: its pixels span shaded and lit.
				int darkest = 255;
				int brightest = 0;
				for (uint32_t y = 0; y < Height; ++y)
				{
					for (uint32_t x = 0; x < Width; ++x)
					{
						if (!IsPanel(home.front(), x, y))
							continue;
						const int red = Test::SceneRendererIntegrationFixture::Channel(home.front(), x, y, 0);
						darkest = std::min(darkest, red);
						brightest = std::max(brightest, red);
					}
				}
				CHECK(darkest * 3 < brightest * 2);
				for (size_t index = 1; index < Places.size(); ++index)
				{
					const glm::dvec3& place = Places[index];
					CAPTURE(place.x);
					CAPTURE(place.z);
					const std::vector<Image> images = FlyAt(fixture, place, false);
					REQUIRE(images.size() == home.size());
					int worst = 0;
					for (size_t frame = 0; frame < images.size(); ++frame)
					{
						REQUIRE(images[frame].Pixels.size() == home[frame].Pixels.size());
						for (size_t byte = 0; byte < images[frame].Pixels.size(); ++byte)
							worst = std::max(worst, std::abs(std::to_integer<int>(images[frame].Pixels[byte]) - std::to_integer<int>(home[frame].Pixels[byte])));
					}
					ENGINE_CORE_INFO("LargeWorld shadow at ({}, {}): largest difference from home {}/255", place.x, place.z, worst);
					CHECK(worst <= 1);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3H (rule 4): the world-anchored patterns (the gusts that sway the posts, the cloud layer and the sky's altitude, the
		// cascades' texel grid) are computed from the snapshot's AnchorOrigin, and the sky's view ray is the direction of the pixel's
		// point at infinity, so the world without waters and rain, extracted at two origins a grid step apart on every axis, draws the
		// same image byte for byte (unanchored, 29,735 pixels lie apart by up to 178/255; with the sky's earlier ray, the difference of
		// two unprojected points, 2,353 by up to 2/255). The waters and the rain round their vertices in render space, so they have
		// their own case below (the lead's split, ADR 0092's W68.3 record); their anchoring is proven exactly by "RenderAnchoring: the
		// gusts, the clouds, ..." (bit for bit on the CPU) and by the Water, WaterWaterline and Weather far twins, each byte-identical
		// to its same-run reference.
		TEST_CASE("SceneRenderer: a world rendered at two origins a grid step apart draws the same image" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				RenderStats stats;
				const ImageDifference difference = RenderWorldAtTwoOrigins(gpu, false, stats);
				CHECK(stats.ShadowDraws > 0);
				CHECK(difference.Apart == 0);
				CHECK(difference.Largest == 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Rule 2 rounds every per-frame position once in render space, and the camera lies 69 m from the first origin and 456 m from
		// the second (its largest coordinates 56 and 312 m, float steps of about 4 and 31 micrometres), so the many small far triangles
		// of the Ocean's levels and the rain's thin quads snap to other sub-pixel positions at the two origins: the waters' sharp sun
		// glints on their detail normals and the drops' coverage re-roll by sub-pixel amounts (measured: the waters alone 648 pixels
		// apart by up to 11/255, the rain alone 182 by up to 8/255, everything 769 by up to 12/255; with their clip positions computed
		// from camera-relative vectors, identical at both origins, 10 by 1/255). The bound is that rounding's: at most 2 % of the
		// pixels apart, none by more than 16/255. Unanchored (before decision 3H's patterns), the same world lies 30,351 pixels apart
		// by up to 221/255, and with the sky's earlier view ray 3,066 by up to 12/255. The exact proof of the waters' and the rain's
		// anchoring is "RenderAnchoring: the gusts, the clouds, ..." (bit for bit on the CPU) and the Water, WaterWaterline and Weather
		// far twins, each byte-identical to its same-run reference.
		TEST_CASE("SceneRenderer: waters and rain at two origins a grid step apart differ only by their vertices' rounding" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				RenderStats stats;
				const ImageDifference difference = RenderWorldAtTwoOrigins(gpu, true, stats);
				CHECK(stats.WaterSurfaces > 0);
				CHECK(stats.PrecipitationDrops > 0);
				CHECK(difference.Apart * 50 <= static_cast<size_t>(Width) * Height);
				CHECK(difference.Largest <= 16);
			}
			gpu.GetDevice().RunGarbageCollection();
		}
	}

}
