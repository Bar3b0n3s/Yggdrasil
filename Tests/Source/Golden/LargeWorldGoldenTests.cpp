#include "TestsPCH.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/AnimationSystem.h"
#include "Engine/Scene/Components/AnimatorComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <string>
#include <vector>

// M68's golden (Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3M and 6): the scene of the golden scaffold
// Scaffold/GoldenLargeWorld.jsonl (IdSeed 6503), GoldenLargeWorld/LargeWorld.scene, rendered through Test::RenderGoldenScene:
// U09's cockpit rig (a cabin with a roof, its red panel 0.7 m before the eye camera, both children of the aircraft, and a
// skinned crew member posed as the editor's animation preview poses it), a static hangar wall with a crate before it, a lamp
// whose spot shadow falls on the wall, a decal on the ground and a low sun with four cascades, authored on a 1/128 m grid so
// every root is exact at each far twin's offset. Its four far twins (decision 3M's mechanism: the scene moved by a multiple
// of RenderOriginGrid nearest the brief's two places, to the map's corner and to 100 km, its anchor kept at home's) are each
// byte-identical to their same-run reference, which for this scene's exact roots is its home image.

namespace Engine {

	namespace {

		constexpr std::array<glm::dvec3, 4> TwinOffsets{ glm::dvec3(7936.0, 0.0, 7936.0), glm::dvec3(15104.0, 0.0, 15104.0), glm::dvec3(24576.0, 0.0, 24576.0),
			glm::dvec3(99840.0, 0.0, 0.0) };

		// Poses every Animator of `scene` at its layers' times, as the editor's animation preview does.
		[[nodiscard]] Status PoseAnimators(Scene& scene, AssetManager& assets)
		{
			std::vector<UUID> animators;
			scene.ForEachCanonical([&animators](Entity entity)
			{
				if (entity.HasComponent<AnimatorComponent>())
					animators.push_back(entity.GetUUID());
			});
			for (const UUID id : animators)
				ENGINE_TRY(PoseAnimator(scene.FindEntityByID(id), assets));
			return {};
		}

		// How two images differ: "equal", or how many bytes differ and by how much at most.
		[[nodiscard]] std::string DescribeDifference(const Image& actual, const Image& expected)
		{
			if (actual.Pixels.size() != expected.Pixels.size())
				return std::format("{} bytes against {}", actual.Pixels.size(), expected.Pixels.size());
			size_t differing = 0;
			int largest = 0;
			for (size_t index = 0; index < actual.Pixels.size(); ++index)
			{
				const int difference = std::abs(std::to_integer<int>(actual.Pixels[index]) - std::to_integer<int>(expected.Pixels[index]));
				differing += difference != 0 ? 1U : 0U;
				largest = std::max(largest, difference);
			}
			return differing == 0 ? std::string("equal") : std::format("{} bytes differ, by at most {}", differing, largest);
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		TEST_CASE("Golden: LargeWorld")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::GoldenSceneOptions options{ .PrepareScene = &PoseAnimators };
			options.InspectSnapshot = [](const RenderSnapshot& snapshot)
			{
				// Home renders at origin 0, today's arithmetic; the rig, the wall's static cell, the lamp and the decal are there.
				CHECK(snapshot.Origin == glm::dvec3(0.0));
				CHECK(snapshot.AnchorOrigin == glm::dvec3(0.0));
				CHECK(snapshot.Post.AntiAliasing == RenderAntiAliasing::Fxaa);
				REQUIRE(snapshot.StaticSet != nullptr);
				CHECK_FALSE(snapshot.StaticSet->Cells.empty());
				CHECK(snapshot.Decals.size() == 1);
				CHECK(std::ranges::any_of(snapshot.Lights, [](const LightData& light)
				{
					return light.Type == RenderLightType::Spot && light.CastShadows;
				}));
				CHECK(std::ranges::any_of(snapshot.Lights, [](const LightData& light)
				{
					return light.Type == RenderLightType::Directional && light.CastShadows && light.CascadeCount == 4;
				}));
				CHECK(std::ranges::any_of(snapshot.Meshes, [](const MeshDrawItem& item)
				{
					return !item.JointPalette.empty();
				}));
			};
			const Result<Image> home = Test::RenderGoldenScene(gpu, "LargeWorld", options);
			REQUIRE_MESSAGE(home.has_value(), home.error().ToString());
			REQUIRE(home->IsValid());
			CHECK(home->Width == 640);
			CHECK(home->Height == 360);
			ENGINE_CHECK_GOLDEN("LargeWorld", *home, gpu.GetDevice().GetInfo().DeviceClass);

			// The far twins: the whole scene at the far magnitude, every position in render space as at home. The scene's roots
			// are exact at every offset (its 1/128 m grid), so each twin's same-run reference is its home image: rendered at
			// 100 km (Test::RenderFarTwin) and equal to it there, the others compared with it directly.
			for (const glm::dvec3& offset : TwinOffsets)
			{
				CAPTURE(offset.x);
				CAPTURE(offset.z);
				// The origin of every snapshot each render extracts.
				std::vector<glm::dvec3> origins;
				Test::GoldenSceneOptions twin{ .PrepareScene = &PoseAnimators };
				twin.InspectSnapshot = [&origins](const RenderSnapshot& snapshot)
				{
					origins.push_back(snapshot.Origin);
					CHECK(snapshot.AnchorOrigin == glm::dvec3(0.0));
				};
				if (offset == TwinOffsets.back())
				{
					const Result<Test::FarTwinImages> images = Test::RenderFarTwin(gpu, "LargeWorld", offset, twin);
					REQUIRE_MESSAGE(images.has_value(), images.error().ToString());
					// The twin at the offset first, then its reference at home: both origins, nothing else.
					REQUIRE_FALSE(origins.empty());
					CHECK(origins.front() == offset);
					CHECK(origins.back() == glm::dvec3(0.0));
					CHECK(std::ranges::all_of(origins, [&offset](const glm::dvec3& origin)
					{
						return origin == offset || origin == glm::dvec3(0.0);
					}));
					const std::string reference = DescribeDifference(images->Reference, *home);
					CHECK_MESSAGE(reference == "equal", reference);
					const std::string difference = DescribeDifference(images->Twin, images->Reference);
					CHECK_MESSAGE(difference == "equal", difference);
					continue;
				}
				twin.Offset = offset;
				const Result<Image> image = Test::RenderGoldenScene(gpu, "LargeWorld", twin);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				REQUIRE_FALSE(origins.empty());
				CHECK(std::ranges::all_of(origins, [&offset](const glm::dvec3& origin)
				{
					return origin == offset;
				}));
				const std::string difference = DescribeDifference(*image, *home);
				CHECK_MESSAGE(difference == "equal", difference);
			}
		}
	}

}
