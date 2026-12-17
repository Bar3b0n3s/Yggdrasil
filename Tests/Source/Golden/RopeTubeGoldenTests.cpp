#include "TestsPCH.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Support/GoldenFarTwin.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

// The ropes' golden of M70 (Docs/Decisions/0094-m70-ropes.md decision 6): the scene of the golden scaffold
// Scaffold/GoldenRopeTube.jsonl (IdSeed 6703), GoldenRopeTube/RopeTube.scene, through its primary camera
// (Test::RenderGoldenScene), an edit scene, so each rope draws as its catenary: under a sun with cascaded shadows, a power line
// sagging between two posts, a hoist cable in RopeOrange.material from a beam to its load, a free cable hanging from a mast in
// the Default material, and a 5 mm line between posts 100 m off against the sky (0.02 pixels at its Radius). The image renders
// twice to the same bytes; along the far line every 1 % of its span holds a pixel it covers (one that differs from the render
// without it), which the same line drawn at its own radius, as MinScreenWidth 0 would draw it, fails. At the landing (M68's
// render space, ADR 0094 decision 3J): its far twin at the corner draws its same-run reference byte for byte.

namespace Engine {

	namespace {

		constexpr std::string_view RopeTubeGoldenScene = "RopeTube";

		// Whether `item` is the far line's tube: the rope tube whose start lies beyond 50 m down -Z.
		[[nodiscard]] bool IsFarLine(const MeshDrawItem& item)
		{
			return item.Mesh == BuiltinAssetHandles::RopeTubeMesh && item.World[3].z < -50.0f;
		}

		[[nodiscard]] Image CaptureRopeTubeScene(Test::HeadlessGpuFixture& gpu, const std::function<void(RenderSnapshot&)>& edit = {},
			const std::function<void(const RenderSnapshot&)>& inspect = {})
		{
			const Test::GoldenSceneOptions options{ .EditSnapshot = edit, .InspectSnapshot = inspect };
			const Result<Image> image = Test::RenderGoldenScene(gpu, RopeTubeGoldenScene, options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			REQUIRE(image->Width == 640);
			REQUIRE(image->Height == 360);
			return *image;
		}

		[[nodiscard]] int GetPixelDifference(const Image& first, const Image& second, uint32_t x, uint32_t y)
		{
			const std::span<const std::byte> a = first.GetRow(y);
			const std::span<const std::byte> b = second.GetRow(y);
			int difference = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				difference += std::abs(std::to_integer<int>(a[static_cast<size_t>(x) * 4 + channel]) - std::to_integer<int>(b[static_cast<size_t>(x) * 4 + channel]));
			return difference;
		}

		// The percent bins of the far line's span (by its rings, each bin the rings whose arc fraction lies in it) that hold a
		// pixel within 1.5 pixels of the line's projected centre between those rings and differing from `without` by more than
		// 12 levels of r + g + b, of the 100.
		[[nodiscard]] uint32_t CountCoveredPercents(const Image& image, const Image& without, const std::vector<glm::vec2>& line)
		{
			uint32_t covered = 0;
			const auto last = static_cast<float>(line.size() - 1);
			for (uint32_t percent = 0; percent < 100; ++percent)
			{
				const auto first = static_cast<size_t>(std::floor(static_cast<float>(percent) / 100.0f * last));
				const auto end = std::min(static_cast<size_t>(std::ceil(static_cast<float>(percent + 1) / 100.0f * last)), line.size() - 1);
				bool found = false;
				for (size_t ring = first; ring < end && !found; ++ring)
				{
					const glm::vec2 a = line[ring];
					const glm::vec2 b = line[ring + 1];
					const auto x0 = static_cast<int>(std::floor(std::min(a.x, b.x) - 2.0f));
					const auto x1 = static_cast<int>(std::ceil(std::max(a.x, b.x) + 2.0f));
					const auto y0 = static_cast<int>(std::floor(std::min(a.y, b.y) - 2.0f));
					const auto y1 = static_cast<int>(std::ceil(std::max(a.y, b.y) + 2.0f));
					for (int y = std::max(y0, 0); y <= std::min(y1, static_cast<int>(image.Height) - 1) && !found; ++y)
					{
						for (int x = std::max(x0, 0); x <= std::min(x1, static_cast<int>(image.Width) - 1) && !found; ++x)
						{
							// The pixel centre's distance from the segment.
							const glm::vec2 point(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
							const glm::vec2 along = b - a;
							const float t = glm::dot(along, along) > 0.0f ? std::clamp(glm::dot(point - a, along) / glm::dot(along, along), 0.0f, 1.0f) : 0.0f;
							if (glm::length(point - (a + along * t)) <= 1.5f)
								found = GetPixelDifference(image, without, static_cast<uint32_t>(x), static_cast<uint32_t>(y)) > 12;
						}
					}
				}
				covered += found ? 1u : 0u;
			}
			return covered;
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		TEST_CASE("Golden: RopeTube")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);

			// The far line's ring centres in pixels of the 640 x 360 view, from the captured snapshot.
			std::vector<glm::vec2> line;
			const Image image = CaptureRopeTubeScene(gpu, {}, [&line](const RenderSnapshot& snapshot)
			{
				const auto ropes = std::count_if(snapshot.Meshes.begin(), snapshot.Meshes.end(), [](const MeshDrawItem& item)
				{
					return item.Mesh == BuiltinAssetHandles::RopeTubeMesh;
				});
				CHECK(ropes == 4);
				const auto far = std::find_if(snapshot.Meshes.begin(), snapshot.Meshes.end(), IsFarLine);
				REQUIRE(far != snapshot.Meshes.end());
				REQUIRE(far->JointPalette.size() == RopeTubeRings);
				const glm::mat4 viewProjection = snapshot.Camera.Projection * snapshot.Camera.View;
				line.clear();
				for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
				{
					const float height = static_cast<float>(ring) / static_cast<float>(RopeTubeRings - 1) - 0.5f;
					const glm::vec4 clip = viewProjection * far->World * far->JointPalette[ring] * glm::vec4(0.0f, height, 0.0f, 1.0f);
					line.emplace_back((clip.x / clip.w * 0.5f + 0.5f) * 640.0f, (0.5f - clip.y / clip.w * 0.5f) * 360.0f);
				}
			});
			CHECK(CaptureRopeTubeScene(gpu).Pixels == image.Pixels);
			REQUIRE(line.size() == RopeTubeRings);
			// The far line crosses about 200 pixels of the view, inside it.
			CHECK(line.back().x - line.front().x > 150.0f);
			CHECK(line.front().x > 0.0f);
			CHECK(line.back().x < 640.0f);

			const Image without = CaptureRopeTubeScene(gpu, [](RenderSnapshot& snapshot)
			{
				std::erase_if(snapshot.Meshes, IsFarLine);
			});
			const uint32_t kept = CountCoveredPercents(image, without, line);
			INFO("the far line covers " << kept << " of its span's 100 percents at MinScreenWidth 1.5");
			CHECK(kept == 100);

			// The far line at its own 5 mm radius (each ring's palette scaled across the cable to it), as MinScreenWidth 0 draws it.
			const Image thin = CaptureRopeTubeScene(gpu, [](RenderSnapshot& snapshot)
			{
				for (MeshDrawItem& item : snapshot.Meshes)
				{
					if (!IsFarLine(item))
						continue;
					for (glm::mat4& joint : item.JointPalette)
					{
						joint[0] = glm::vec4(glm::normalize(glm::vec3(joint[0])) * 0.01f, 0.0f);
						joint[2] = glm::vec4(glm::normalize(glm::vec3(joint[2])) * 0.01f, 0.0f);
					}
				}
			});
			const uint32_t bare = CountCoveredPercents(thin, without, line);
			INFO("at its Radius it covers " << bare << " of them");
			CHECK(bare < 50);

			ENGINE_CHECK_GOLDEN(RopeTubeGoldenScene, image, gpu.GetDevice().GetInfo().DeviceClass);
			Test::CheckCornerTwin(gpu, RopeTubeGoldenScene);
		}
	}

}
