#include "TestsPCH.h"

#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <functional>
#include <string_view>

// The camera lens's golden of M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3K; Roadmap M60's acceptance): the
// scene of the golden scaffold Scaffold/GoldenCameraLens.jsonl (IdSeed 5703), GoldenCameraLens/CameraLens.scene, through
// its primary camera (Test::RenderGoldenScene): a row of props from 1 to 40 m before a lit backdrop, the camera's
// CameraLens focused on the second prop at f/1.4 with High quality and a vignette of 0.5.

namespace Engine {

	namespace {

		constexpr std::string_view CameraLensGoldenScene = "CameraLens";

		// The scene through its primary camera, after `edit`, with `inspect` observing the final snapshot.
		[[nodiscard]] Image CaptureCameraLensScene(Test::HeadlessGpuFixture& gpu, const std::function<void(RenderSnapshot&)>& edit = {},
			const std::function<void(const RenderSnapshot&)>& inspect = {})
		{
			const Test::GoldenSceneOptions options{ .EditSnapshot = edit, .InspectSnapshot = inspect };
			const Result<Image> image = Test::RenderGoldenScene(gpu, CameraLensGoldenScene, options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			CHECK(image->Width == 640);
			CHECK(image->Height == 360);
			return *image;
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		TEST_CASE("Golden: CameraLens")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image image = CaptureCameraLensScene(gpu, {}, [](const RenderSnapshot& snapshot)
			{
				// The primary camera's lens reaches the snapshot: depth of field focused near at f/1.4, High, and the vignette.
				const RenderLens& lens = snapshot.Camera.Lens;
				CHECK(lens.Enabled);
				CHECK(lens.DepthOfField);
				CHECK(lens.FocusDistance < 10.0f);
				CHECK(lens.FStop == doctest::Approx(1.4f));
				CHECK(lens.Quality == RenderLensQuality::High);
				CHECK(lens.VignetteIntensity == doctest::Approx(0.5f));
			});
			// Focused on the farthest prop, the image differs (the near props blur, the far one sharpens), and without a lens
			// (no depth of field, no vignette) it differs again.
			const Image focusedFar = CaptureCameraLensScene(gpu, [](RenderSnapshot& snapshot)
			{
				snapshot.Camera.Lens.FocusDistance = 40.0f;
			});
			CHECK(focusedFar.Pixels != image.Pixels);
			const Image withoutLens = CaptureCameraLensScene(gpu, [](RenderSnapshot& snapshot)
			{
				snapshot.Camera.Lens = RenderLens{};
			});
			CHECK(withoutLens.Pixels != image.Pixels);
			CHECK(withoutLens.Pixels != focusedFar.Pixels);
			CHECK(CaptureCameraLensScene(gpu).Pixels == image.Pixels);
			ENGINE_CHECK_GOLDEN("CameraLens", image, gpu.GetDevice().GetInfo().DeviceClass);
		}
	}

}
