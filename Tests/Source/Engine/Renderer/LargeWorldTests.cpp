#include "TestsPCH.h"
#include "Engine/Renderer/SceneRenderer.h"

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
#include "Engine/Scene/Components/TransformComponent.h"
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
	}

}
