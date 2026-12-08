#include "TestsPCH.h"
#include "Engine/Scene/NavigationObstacles.h"

#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <optional>
#include <string_view>
#include <vector>

// The NavObstacles of a scene in world space (Scene/NavigationObstacles.h; Docs/Decisions/0083-m62-wildlife-crowds.md
// decision 3A, the W62.1 review's finding 2): a box's yaw axes, scaled half extents and span, the axes' fallback, and which
// obstacles the crowd reads.

namespace Engine {

	namespace {

		Entity Place(Scene& scene, std::string_view name, const glm::vec3& translation, const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
			const glm::vec3& scale = glm::vec3(1.0f), Entity parent = {})
		{
			Entity entity = scene.CreateEntity(name, parent);
			entity.Patch<TransformComponent>([&translation, &rotation, &scale](TransformComponent& transform)
			{
				transform.Translation = translation;
				transform.Rotation = rotation;
				transform.Scale = scale;
			});
			return entity;
		}

		void CheckNear(const glm::vec2& value, const glm::vec2& expected)
		{
			CHECK(value.x == doctest::Approx(expected.x).epsilon(1.0e-5));
			CHECK(value.y == doctest::Approx(expected.y).epsilon(1.0e-5));
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("NavigationObstacles: a box takes its world yaw's axes, its world scale and its span, and a cylinder its own size")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// A parent yawed 90 degrees about up and scaled (2, 1, 3): the child's box X axis points to world -Z.
			const Entity parent = Place(scene, "Trailer", glm::vec3(5.0f, 1.0f, -2.0f), glm::quat(0.70710678f, 0.0f, 0.70710678f, 0.0f), glm::vec3(2.0f, 1.0f, 3.0f));
			Entity box = Place(scene, "Buggy", glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(1.0f), parent);
			box.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Shape = NavObstacleShape::Box, .HalfExtents = glm::vec3(0.5f, 0.25f, 0.5f) });
			const std::optional<NavObstacleFootprint> footprint = GetNavObstacleFootprint(box);
			REQUIRE(footprint.has_value());
			CHECK(footprint->Entity == box.GetUUID());
			CHECK(footprint->Shape == NavObstacleShape::Box);
			CheckNear(footprint->AxisX, glm::vec2(0.0f, -1.0f));
			CheckNear(footprint->AxisZ, glm::vec2(1.0f, 0.0f));
			CheckNear(footprint->HalfExtents, glm::vec2(1.0f, 1.5f));
			CHECK(footprint->Center.x == doctest::Approx(5.0f));
			CHECK(footprint->MinY == doctest::Approx(0.75f));
			CHECK(footprint->MaxY == doctest::Approx(1.25f));

			// Turned so its X axis points straight up: the axes come from its Z axis instead.
			Entity tipped = Place(scene, "Tipped", glm::vec3(0.0f), glm::quat(0.70710678f, 0.0f, 0.0f, 0.70710678f));
			tipped.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Shape = NavObstacleShape::Box });
			const std::optional<NavObstacleFootprint> fallback = GetNavObstacleFootprint(tipped);
			REQUIRE(fallback.has_value());
			CheckNear(fallback->AxisZ, glm::vec2(0.0f, 1.0f));
			CheckNear(fallback->AxisX, glm::vec2(1.0f, 0.0f));

			// A cylinder keeps its Radius and Height whatever the scale, centred on the entity.
			Entity post = Place(scene, "Post", glm::vec3(1.0f, 2.0f, 3.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(4.0f));
			post.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Radius = 0.6f, .Height = 3.0f });
			const std::optional<NavObstacleFootprint> cylinder = GetNavObstacleFootprint(post);
			REQUIRE(cylinder.has_value());
			CHECK(cylinder->Radius == 0.6f);
			CHECK(cylinder->MinY == doctest::Approx(0.5f));
			CHECK(cylinder->MaxY == doctest::Approx(3.5f));
		}

		TEST_CASE("NavigationObstacles: the crowd reads the obstacles of enabled entities without a NavAgent, in canonical order, and counts every holder")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity first = Place(scene, "First", glm::vec3(1.0f, 0.0f, 0.0f));
			first.AddComponent<NavObstacleComponent>();
			Entity carried = Place(scene, "Carried", glm::vec3(2.0f, 0.0f, 0.0f));
			carried.AddComponent<NavObstacleComponent>();
			carried.AddComponent<NavAgentComponent>();
			Entity disabled = Place(scene, "Disabled", glm::vec3(3.0f, 0.0f, 0.0f));
			disabled.AddComponent<NavObstacleComponent>();
			disabled.SetActive(false);
			Entity hidden = Place(scene, "Hidden", glm::vec3(4.0f, 0.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(1.0f), disabled);
			hidden.AddComponent<NavObstacleComponent>();
			Entity second = Place(scene, "Second", glm::vec3(5.0f, 0.0f, 0.0f));
			second.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Shape = NavObstacleShape::Box });
			std::vector<NavObstacleFootprint> footprints;
			CHECK(CollectNavObstacles(scene, footprints) == 5);
			REQUIRE(footprints.size() == 2);
			CHECK(footprints[0].Entity == first.GetUUID());
			CHECK(footprints[1].Entity == second.GetUUID());
			CHECK(footprints[1].Shape == NavObstacleShape::Box);
		}
	}

}
