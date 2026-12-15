#include "TestsPCH.h"
#include "Engine/Scene/NavigationPassages.h"

#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <string>
#include <vector>

// The run-time state of a scene's passages (Scene/NavigationPassages.h; M73,
// Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3E): each entry of a mesh's passage table evaluated from its
// entity's NavPassage, a Box NavObstacle closing a ClosedByObstacles passage.

namespace Engine {

	namespace {

		// A baked passage box of `entity`: the axis-aligned box from (minX, minZ) to (maxX, maxZ), 0 to 2 m high.
		NavMeshPassage MakeEntry(UUID entity, float minX, float minZ, float maxX, float maxZ)
		{
			return NavMeshPassage{ .Entity = entity,
				.Corners = { glm::vec2(maxX, maxZ), glm::vec2(maxX, minZ), glm::vec2(minX, minZ), glm::vec2(minX, maxZ) },
				.MinY = 0.0f,
				.MaxY = 2.0f };
		}

		Entity AddObstacle(Scene& scene, std::string_view name, const glm::vec3& position, NavObstacleComponent obstacle)
		{
			Entity entity = scene.CreateEntity(name);
			entity.Patch<TransformComponent>([&position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			entity.AddComponent<NavObstacleComponent>(obstacle);
			return entity;
		}

	}

	TEST_SUITE("Scene")
	{
		// The state follows Open and the Key; ClosedByObstacles closes the passage while a Box NavObstacle covers its baked box
		// (the quads by separating axes, the vertical spans overlapping), never a Cylinder, and an obstacle on a NavAgent's entity
		// is the agent, not an obstacle.
		TEST_CASE("NavigationPassages: a passage's state follows Open, and ClosedByObstacles closes it under a Box NavObstacle but not a Cylinder")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity door = scene.CreateEntity("Door");
			door.AddComponent<NavPassageComponent>(NavPassageComponent{ .Key = "Inn" });
			Entity bridge = scene.CreateEntity("Bridge");
			bridge.AddComponent<NavPassageComponent>(NavPassageComponent{ .ClosedByObstacles = true });
			const std::vector<NavMeshPassage> table = { MakeEntry(door.GetUUID(), 0.0f, 0.0f, 1.0f, 1.0f), MakeEntry(bridge.GetUUID(), 10.0f, 0.0f, 12.0f, 2.0f) };
			std::vector<NavPassageState> states;
			CHECK(EvaluateNavPassages(scene, table, states) == 2);
			CHECK(states == std::vector<NavPassageState>{ { .Open = true, .Key = "Inn" }, { .Open = true, .Key = "" } });
			door.Patch<NavPassageComponent>([](NavPassageComponent& passage)
			{
				passage.Open = false;
			});
			static_cast<void>(EvaluateNavPassages(scene, table, states));
			CHECK_FALSE(states[0].Open);
			CHECK(states[0].Key == "Inn");

			// A cylinder over the bridge (a walker) never closes it; a turned box overlapping a corner does, only while the
			// vertical spans overlap.
			Entity walker = AddObstacle(scene, "Walker", glm::vec3(11.0f, 0.5f, 1.0f), NavObstacleComponent{ .Shape = NavObstacleShape::Cylinder, .Radius = 0.8f });
			static_cast<void>(EvaluateNavPassages(scene, table, states));
			CHECK(states[1].Open);
			// Square, the cart beside the bridge reaches x = 12.15, past its box's edge at 12; turned 45 degrees, its corner reaches
			// (12.65 - 0.707, 1): inside it.
			Entity cart = AddObstacle(scene, "Cart", glm::vec3(12.65f, 0.5f, 1.0f),
				NavObstacleComponent{ .Shape = NavObstacleShape::Box, .HalfExtents = glm::vec3(0.5f, 0.5f, 0.5f) });
			CHECK(EvaluateNavPassages(scene, table, states) == 2 + 2);
			CHECK(states[1].Open);
			cart.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(45.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			});
			static_cast<void>(EvaluateNavPassages(scene, table, states));
			CHECK_FALSE(states[1].Open);
			cart.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.y = 3.5f;
			});
			static_cast<void>(EvaluateNavPassages(scene, table, states));
			CHECK(states[1].Open);
			cart.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(13.5f, 0.5f, 1.0f);
			});
			static_cast<void>(EvaluateNavPassages(scene, table, states));
			CHECK(states[1].Open);
			// A box obstacle on a NavAgent's entity is the agent: left out.
			cart.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(11.0f, 0.5f, 1.0f);
			});
			static_cast<void>(EvaluateNavPassages(scene, table, states));
			CHECK_FALSE(states[1].Open);
			cart.AddComponent<NavAgentComponent>();
			static_cast<void>(EvaluateNavPassages(scene, table, states));
			CHECK(states[1].Open);
			// A passage without ClosedByObstacles ignores the obstacles; no ClosedByObstacles entry collects none.
			bridge.Patch<NavPassageComponent>([](NavPassageComponent& passage)
			{
				passage.ClosedByObstacles = false;
			});
			cart.RemoveComponent<NavAgentComponent>();
			CHECK(EvaluateNavPassages(scene, table, states) == 2);
			CHECK(states[1].Open);
			static_cast<void>(walker);
		}

		// An entry whose entity the scene does not hold, holds pending destruction or holds disabled (or without its NavPassage)
		// is open with an empty key: its baked polygons are walkable.
		TEST_CASE("NavigationPassages: a passage whose entity is absent, pending destruction or disabled is open")
		{
			// A runtime scene, whose destruction waits for the flush.
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			const auto closed = [&scene](std::string_view name, Entity parent)
			{
				Entity entity = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
				entity.AddComponent<NavPassageComponent>(NavPassageComponent{ .Open = false, .Key = "Spare" });
				return entity;
			};
			Entity disabled = closed("Disabled", Entity());
			disabled.SetActive(false);
			Entity parent = scene.CreateEntity("Parent");
			Entity child = closed("Child", parent);
			parent.SetActive(false);
			Entity destroyed = closed("Destroyed", Entity());
			scene.DestroyEntity(destroyed);
			Entity bare = scene.CreateEntity("Bare");
			Entity live = closed("Live", Entity());
			const std::vector<NavMeshPassage> table = { MakeEntry(UUID(0x1), 0.0f, 0.0f, 1.0f, 1.0f), MakeEntry(disabled.GetUUID(), 0.0f, 0.0f, 1.0f, 1.0f),
				MakeEntry(child.GetUUID(), 0.0f, 0.0f, 1.0f, 1.0f), MakeEntry(destroyed.GetUUID(), 0.0f, 0.0f, 1.0f, 1.0f),
				MakeEntry(bare.GetUUID(), 0.0f, 0.0f, 1.0f, 1.0f), MakeEntry(live.GetUUID(), 0.0f, 0.0f, 1.0f, 1.0f) };
			std::vector<NavPassageState> states;
			CHECK(EvaluateNavPassages(scene, table, states) == table.size());
			REQUIRE(states.size() == table.size());
			for (size_t entry = 0; entry + 1 < states.size(); ++entry)
			{
				CAPTURE(entry);
				CHECK(states[entry] == NavPassageState{});
			}
			CHECK(states.back() == NavPassageState{ .Open = false, .Key = "Spare" });
		}
	}

}
