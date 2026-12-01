#include "TestsPCH.h"

#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/UiDrawList.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string_view>

// The UI rotation and masks' golden of M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3J; Roadmap M58's
// acceptance): the scene of the golden scaffold Scaffold/GoldenUiRotationMasks.jsonl (IdSeed 5503),
// GoldenUiRotationMasks/UiRotationMasks.scene, through its primary camera (Test::RenderGoldenScene): a round minimap (a
// UiRawImage of Rgba.png zoomed by its UvRect below an Ellipse UiMask, with icons turned across its edge), a button turned
// 30 degrees with its label, a panel at -15 degrees holding an icon at 45 (nested turns), an Image mask of MaskShape.png
// that hides its own graphic over a striped panel, a ClipChildren list turned 20 degrees (an oblique clip, masked per
// fragment) and, under the HUD, a World canvas turned in the world with a turned, Ellipse-masked button and text.

namespace Engine {

	namespace {

		constexpr std::string_view UiRotationMasksGoldenScene = "UiRotationMasks";

		// The scene through its primary camera, after `edit`, with `inspect` observing the final snapshot.
		[[nodiscard]] Image CaptureUiRotationMasksScene(Test::HeadlessGpuFixture& gpu, const std::function<void(RenderSnapshot&)>& edit = {},
			const std::function<void(const RenderSnapshot&)>& inspect = {})
		{
			const Test::GoldenSceneOptions options{ .EditSnapshot = edit, .InspectSnapshot = inspect };
			const Result<Image> image = Test::RenderGoldenScene(gpu, UiRotationMasksGoldenScene, options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			CHECK(image->Width == 640);
			CHECK(image->Height == 360);
			return *image;
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		TEST_CASE("Golden: UiRotationMasks")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const Image image = CaptureUiRotationMasksScene(gpu, {}, [](const RenderSnapshot& snapshot)
			{
				// The two Ellipse masks (the minimap and the World canvas's seal), the Image mask, and the List's oblique clip as a
				// Rectangle mask (the Frame's Rectangle mask stays axis-aligned: a scissor, no list mask); turned items on both
				// canvases, and one World canvas.
				const auto& masks = snapshot.Ui.Masks;
				CHECK(std::ranges::count(masks, UiDrawMaskShape::Ellipse, &UiDrawMask::Shape) == 2);
				CHECK(std::ranges::count(masks, UiDrawMaskShape::Image, &UiDrawMask::Shape) == 1);
				CHECK(std::ranges::count(masks, UiDrawMaskShape::Rectangle, &UiDrawMask::Shape) == 1);
				CHECK(std::ranges::count_if(snapshot.Ui.Items, [](const UiDrawItem& item)
				{
					return !item.Transform.IsIdentity() && item.WorldCanvas == UiScreenCanvas;
				}) >= 6);
				CHECK(std::ranges::count_if(snapshot.Ui.Items, [](const UiDrawItem& item)
				{
					return !item.Transform.IsIdentity() && item.WorldCanvas != UiScreenCanvas && item.Mask != UiNoMask;
				}) >= 2);
				CHECK(snapshot.Ui.WorldCanvases.size() == 1);
			});
			// The turns and the masks each change the image: every item drawn unturned (its rectangle before its turn), and
			// every item drawn unmasked.
			const Image unturned = CaptureUiRotationMasksScene(gpu, [](RenderSnapshot& snapshot)
			{
				for (UiDrawItem& item : snapshot.Ui.Items)
					item.Transform = UiTransform{};
			});
			CHECK(unturned.Pixels != image.Pixels);
			const Image unmasked = CaptureUiRotationMasksScene(gpu, [](RenderSnapshot& snapshot)
			{
				for (UiDrawItem& item : snapshot.Ui.Items)
					item.Mask = UiNoMask;
			});
			CHECK(unmasked.Pixels != image.Pixels);
			CHECK(CaptureUiRotationMasksScene(gpu).Pixels == image.Pixels);
			ENGINE_CHECK_GOLDEN("UiRotationMasks", image, gpu.GetDevice().GetInfo().DeviceClass);
		}
	}

}
