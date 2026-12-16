#include "TestsPCH.h"

#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/UiDrawList.h"
#include "Support/GoldenFarTwin.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

// The camera targets' golden of M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3O; Roadmap M52's
// acceptance): the scene of the golden scaffold Scaffold/GoldenCameraTargets.jsonl (IdSeed 4902),
// GoldenCameraTargets/CameraTargets.scene, through its primary camera (Test::RenderGoldenScene, with the project's
// RenderLayers {Default, Minimap, Monitor}): a small island (a Static root of sand, a hut and a rock) in a Rectangle sea
// under a Sky and its shadowed sun; two map icons under a RenderLayer "Minimap" root, which the primary camera's
// CameraLayers {Default, Monitor} leave out; a Screen canvas minimap in the top right corner showing a top-down camera's
// 160 x 160 Simple texture view zoomed by its UvRect (0.125, 0.125, 0.75, 0.75), where the icons show; a World canvas
// monitor on the Monitor layer showing a security camera's 256 x 144 Full texture view; and a raw image naming a camera
// without a CameraTarget, which draws its Color. The capture renders every texture view on each of its warm-up renders
// (ViewportCapture), so the image is the same whatever the minimap's UpdateInterval.

namespace Engine {

	namespace {

		constexpr std::string_view CameraTargetsGoldenScene = "CameraTargets";
		constexpr uint32_t DefaultBit = 1U << 0;
		constexpr uint32_t MinimapBit = 1U << 1;
		constexpr uint32_t MonitorBit = 1U << 2;

		// The camera targets' scene through its primary camera, after `edit`, with `inspect` observing the final snapshot.
		[[nodiscard]] Image CaptureCameraTargetsScene(Test::HeadlessGpuFixture& gpu, const std::function<void(RenderSnapshot&)>& edit = {},
			const std::function<void(const RenderSnapshot&)>& inspect = {})
		{
			const Test::GoldenSceneOptions options{ .EditSnapshot = edit, .InspectSnapshot = inspect };
			const Result<Image> image = Test::RenderGoldenScene(gpu, CameraTargetsGoldenScene, options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			CHECK(image->Width == 640);
			CHECK(image->Height == 360);
			return *image;
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		TEST_CASE("Golden: CameraTargets")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image image = CaptureCameraTargetsScene(gpu, {}, [](const RenderSnapshot& snapshot)
			{
				// The view draws the Default and Monitor layers, so the icons are left out of it.
				CHECK(snapshot.Camera.LayerMask == (DefaultBit | MonitorBit));
				CHECK(std::ranges::count(snapshot.Meshes, MinimapBit, &MeshDrawItem::LayerMask) == 2);
				REQUIRE(snapshot.StaticSet != nullptr);
				CHECK_FALSE(snapshot.StaticSet->Cells.empty());
				REQUIRE(snapshot.Waters.size() == 1);
				CHECK(snapshot.Waters.front().Shape == RenderWaterShape::Rectangle);
				CHECK(snapshot.Sky.Enabled);
				// The minimap's and the monitor's texture views, in the cameras' canonical order; the camera without a target
				// is none.
				REQUIRE(snapshot.TextureViews.size() == 2);
				const TextureViewItem& minimap = snapshot.TextureViews[0];
				CHECK(minimap.Width == 160);
				CHECK(minimap.Height == 160);
				CHECK(minimap.UpdateInterval == 4);
				CHECK(minimap.Path == RenderTextureViewPath::Simple);
				CHECK(minimap.Camera.LayerMask == (DefaultBit | MinimapBit));
				CHECK(minimap.Camera.ProjectionKind == RenderProjection::Orthographic);
				const TextureViewItem& monitor = snapshot.TextureViews[1];
				CHECK(monitor.Width == 256);
				CHECK(monitor.Height == 144);
				CHECK(monitor.Path == RenderTextureViewPath::Full);
				CHECK(monitor.Camera.LayerMask == DefaultBit);
				// Three raw images: the minimap zoomed by its UV rectangle, the monitor's feed on its World canvas, and the
				// lens of a camera without a target, which shows no texture view.
				std::vector<const UiDrawItem*> raw;
				for (const UiDrawItem& item : snapshot.Ui.Items)
				{
					if (item.Kind == UiDrawKind::RawImage)
						raw.push_back(&item);
				}
				REQUIRE(raw.size() == 3);
				CHECK(std::ranges::count_if(raw, [](const UiDrawItem* item)
				{
					return item->TextureView == 0 && item->UvRect == glm::vec4(0.125f, 0.125f, 0.75f, 0.75f);
				}) == 1);
				CHECK(std::ranges::count_if(raw, [](const UiDrawItem* item)
				{
					return item->TextureView == 1;
				}) == 1);
				CHECK(std::ranges::count(raw, UiNoTextureView, &UiDrawItem::TextureView) == 1);
				REQUIRE(snapshot.Ui.WorldCanvases.size() == 1);
				CHECK(snapshot.Ui.WorldCanvases.front().LayerMask == MonitorBit);
			});
			// The texture views make the minimap and the monitor: without them their raw images draw their Color.
			const Image colours = CaptureCameraTargetsScene(gpu, [](RenderSnapshot& snapshot)
			{
				snapshot.TextureViews.clear();
			});
			CHECK(colours.Pixels != image.Pixels);
			// Every layer: the icons draw in the view too.
			const Image everyLayer = CaptureCameraTargetsScene(gpu, [](RenderSnapshot& snapshot)
			{
				snapshot.Camera.LayerMask = AllRenderLayers;
			});
			CHECK(everyLayer.Pixels != image.Pixels);
			CHECK(CaptureCameraTargetsScene(gpu).Pixels == image.Pixels);
			ENGINE_CHECK_GOLDEN("CameraTargets", image, gpu.GetDevice().GetInfo().DeviceClass);
			Test::CheckCornerTwin(gpu, CameraTargetsGoldenScene);
		}
	}

}
