#include "TestsPCH.h"
#include "Engine/Scene/RenderExtraction.h"

#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLensComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>

#include <string_view>

// A camera's lens in render extraction (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3E): CameraData::Lens from the
// camera entity's CameraLens for the Primary and Entity sources and each texture view's camera, never for the Explicit
// camera. RenderExtractionTests.cpp is at MSVC's section limit, so M60's extraction case lives in a file of its own.

namespace Engine {

	namespace {

		Entity CreateCamera(Scene& scene, std::string_view name, bool primary)
		{
			Entity camera = scene.CreateEntity(name);
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = primary });
			return camera;
		}

		Result<RenderSnapshot> Extract(const Scene& scene, RenderCameraSource source, UUID entity = {})
		{
			RenderExtractionRequest request;
			request.Camera = source;
			request.CameraEntity = entity;
			request.Width = 64;
			request.Height = 32;
			request.ExplicitCamera.Position = glm::vec3(0.0f, 0.0f, 5.0f);
			request.ExplicitCamera.Target = glm::vec3(0.0f);
			return ExtractRenderSnapshot(scene, request);
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RenderExtraction: a camera's CameraLens reaches its CameraData and its texture view's, and an Explicit camera has none")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity main = CreateCamera(scene, "Main", true);
			const CameraLensComponent lens{ .DepthOfField = true,
				.FocusDistance = 3.5f,
				.FStop = 1.4f,
				.Quality = DepthOfFieldQuality::High,
				.MaxBlur = 40.0f,
				.VignetteIntensity = 0.25f,
				.VignetteSmoothness = 0.8f };
			main.AddComponent<CameraLensComponent>(lens);
			Entity viewfinder = CreateCamera(scene, "Viewfinder", false);
			viewfinder.AddComponent<CameraTargetComponent>(CameraTargetComponent{ .Width = 32, .Height = 32, .UpdateInterval = 1, .Path = CameraTargetPath::Full });
			viewfinder.AddComponent<CameraLensComponent>(CameraLensComponent{ .Quality = DepthOfFieldQuality::Low, .VignetteIntensity = 0.5f });
			Entity plain = CreateCamera(scene, "Plain", false);
			Entity canvas = scene.CreateEntity("Hud");
			canvas.AddComponent<UiCanvasComponent>();
			Entity image = scene.CreateEntity("Finder", canvas);
			image.AddComponent<UiRectComponent>(UiRectComponent{ .Size = glm::vec2(8.0f) });
			image.AddComponent<UiRawImageComponent>(UiRawImageComponent{ .Camera = viewfinder.GetUUID() });
			TransformSystem::Update(scene);

			const RenderLens expected{ .Enabled = true,
				.DepthOfField = true,
				.FocusDistance = 3.5f,
				.FStop = 1.4f,
				.Quality = RenderLensQuality::High,
				.MaxBlur = 40.0f,
				.VignetteIntensity = 0.25f,
				.VignetteSmoothness = 0.8f };

			// The primary camera's lens, and its texture view's camera's own.
			Result<RenderSnapshot> primary = Extract(scene, RenderCameraSource::Primary);
			REQUIRE_MESSAGE(primary.has_value(), primary.error().ToString());
			CHECK(primary->Camera.Lens == expected);
			REQUIRE(primary->TextureViews.size() == 1);
			const RenderLens& finder = primary->TextureViews[0].Camera.Lens;
			CHECK(finder.Enabled);
			CHECK_FALSE(finder.DepthOfField);
			CHECK(finder.Quality == RenderLensQuality::Low);
			CHECK(finder.VignetteIntensity == 0.5f);
			CHECK(finder.FocusDistance == 10.0f);

			// An Entity camera takes its own lens; one without a CameraLens has none.
			Result<RenderSnapshot> entity = Extract(scene, RenderCameraSource::Entity, main.GetUUID());
			REQUIRE_MESSAGE(entity.has_value(), entity.error().ToString());
			CHECK(entity->Camera.Lens == expected);
			Result<RenderSnapshot> withoutLens = Extract(scene, RenderCameraSource::Entity, plain.GetUUID());
			REQUIRE_MESSAGE(withoutLens.has_value(), withoutLens.error().ToString());
			CHECK(withoutLens->Camera.Lens == RenderLens{});
			CHECK_FALSE(withoutLens->Camera.Lens.Enabled);

			// The Explicit camera (the editor's scene view, thumbnails, bakes) never has one, even in a scene whose primary camera
			// holds a lens.
			Result<RenderSnapshot> explicitView = Extract(scene, RenderCameraSource::Explicit);
			REQUIRE_MESSAGE(explicitView.has_value(), explicitView.error().ToString());
			CHECK_FALSE(explicitView->Camera.Lens.Enabled);
			CHECK(explicitView->Camera.Lens == RenderLens{});

			// Removing the component disables the lens at the next extraction.
			main.RemoveComponent<CameraLensComponent>();
			Result<RenderSnapshot> removed = Extract(scene, RenderCameraSource::Primary);
			REQUIRE_MESSAGE(removed.has_value(), removed.error().ToString());
			CHECK_FALSE(removed->Camera.Lens.Enabled);
		}
	}

}
