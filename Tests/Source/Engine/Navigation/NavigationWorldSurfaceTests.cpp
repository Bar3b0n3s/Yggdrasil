#include "TestsPCH.h"
#include "Engine/Navigation/NavigationWorld.h"

#include "Engine/Asset/NavMeshData.h"
#include "Support/AssetTestFixture.h"
#include "Support/NavigationTestScene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <cmath>
#include <optional>
#include <utility>

// M62's navigation queries (Navigation/NavigationWorld.h; Docs/Decisions/0083-m62-wildlife-crowds.md decisions 3C and 3E): the
// crowd's surface move, on the shared arena and beach (Support/NavigationTestScene.h). A file of its own beside
// NavigationWorldTests.cpp.

namespace Engine {

	namespace {

		Scope<NavigationWorld> CreateWorld(const NavMeshData& mesh)
		{
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(mesh);
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		// The bake of the scene `build` fills.
		template<typename Build>
		NavMeshData BakeScene(Build&& build)
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			build(fixture.GetScene());
			return Test::BakeNavigationScene(fixture.GetScene(), assets.GetManager());
		}

	}

	TEST_SUITE("Navigation")
	{
		TEST_CASE("NavigationWorld: MoveAlongSurface slides along a wall and stands on the detail surface")
		{
			const NavMeshData mesh = BakeScene([](Scene& scene)
			{
				static_cast<void>(Test::AddNavigationArena(scene));
			});
			Scope<NavigationWorld> world = CreateWorld(mesh);
			constexpr size_t Small = 0;
			// Across the floor's +X border (the floor ends at x = 10, the mesh a radius inside it): the move stops at the wall
			// and keeps its motion along it.
			const std::optional<glm::vec3> slid = world->MoveAlongSurface(Small, glm::vec3(8.5f, 0.0f, 1.0f), glm::vec3(11.0f, 0.0f, 2.0f));
			REQUIRE(slid.has_value());
			CHECK(slid->x > 9.3f);
			CHECK(slid->x < 10.0f);
			CHECK(slid->z == doctest::Approx(2.0f).epsilon(0.02));
			CHECK(std::abs(slid->y) < 0.15f);
			// Within the floor it reaches its target.
			const std::optional<glm::vec3> open = world->MoveAlongSurface(Small, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.5f, 0.0f, 1.5f));
			REQUIRE(open.has_value());
			CHECK(open->x == doctest::Approx(0.5f));
			CHECK(open->z == doctest::Approx(1.5f));
			// Up the ramp (rising 2 m along +X from x = -3 to 3): the end stands on the ramp's surface, as the closest point there
			// does, whatever height the target gives.
			const std::optional<glm::vec3> climbed = world->MoveAlongSurface(Small, glm::vec3(-1.0f, 0.7f, 6.0f), glm::vec3(1.0f, 0.0f, 6.0f));
			REQUIRE(climbed.has_value());
			CHECK(climbed->x == doctest::Approx(1.0f));
			const float ramp = 2.0f * (climbed->x + 3.0f) / 6.0f;
			CHECK(std::abs(climbed->y - ramp) < 0.2f);
			const std::optional<glm::vec3> closest = world->FindClosestPoint(Small, *climbed, 0.5f);
			REQUIRE(closest.has_value());
			CHECK(std::abs(closest->y - climbed->y) < 1.0e-3f);
			// From a position with no surface within NavigationEndpointSearchDistance: nothing.
			CHECK_FALSE(world->MoveAlongSurface(Small, glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(1.0f, 30.0f, 0.0f)).has_value());
		}

		TEST_CASE("NavigationWorld: MoveAlongSurface never enters a polygon below MinY")
		{
			const NavMeshData mesh = BakeScene([](Scene& scene)
			{
				static_cast<void>(Test::AddNavigationBeach(scene));
			});
			Scope<NavigationWorld> world = CreateWorld(mesh);
			constexpr float Tide = -0.5f;
			const glm::vec3 shore(-1.0f, 0.0f, 0.0f);
			const glm::vec3 sea(6.0f, -1.06f, 0.0f);
			// Without MinY the move goes down the beach to its target, below the tide.
			const std::optional<glm::vec3> waded = world->MoveAlongSurface(0, shore, sea);
			REQUIRE(waded.has_value());
			CHECK(waded->x == doctest::Approx(6.0f));
			CHECK(waded->y < Tide);
			// With it, the move stops where the polygons above the tide end.
			const std::optional<glm::vec3> kept = world->MoveAlongSurface(0, shore, sea, NavigationQueryOptions{ .MinY = Tide });
			REQUIRE(kept.has_value());
			CHECK(kept->x < 6.0f);
			CHECK(kept->x > 1.0f);
			CHECK(kept->y >= Tide);
			// A start below the tide has no polygon to start from.
			CHECK_FALSE(world->MoveAlongSurface(0, *waded, shore, NavigationQueryOptions{ .MinY = Tide }).has_value());
		}
	}

}
