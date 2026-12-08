#include "TestsPCH.h"
#include "Engine/Scene/StaticScenery.h"

#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/StaticComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <vector>

// SCENE_STATIC_MOVES' moving components beyond M43's (Scene/StaticScenery.h), in a file of their own beside the
// section-limited ProjectValidatorTests.cpp.

namespace Engine {

	TEST_SUITE("Scene")
	{
		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md, the W62.1 review's finding 5): the NavigationAgents phase places an
		// Engine NavAgent every tick it walks, so one under a static subtree is reported on its Move; a Character agent is
		// reported through its CharacterController, and a Report agent, which the engine never moves, is not.
		TEST_CASE("StaticScenery: an Engine NavAgent in a static subtree moves every tick, and a Report one does not")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity beach = scene.CreateEntity("Beach");
			beach.AddComponent<StaticComponent>(StaticComponent{ .Scope = StaticScope::Subtree });
			Entity crab = scene.CreateEntity("Crab", beach);
			crab.AddComponent<NavAgentComponent>();
			Entity heron = scene.CreateEntity("Heron", beach);
			heron.AddComponent<NavAgentComponent>(NavAgentComponent{ .Move = NavAgentMove::Report });
			Entity goat = scene.CreateEntity("Goat", beach);
			goat.AddComponent<NavAgentComponent>(NavAgentComponent{ .Move = NavAgentMove::Character });
			goat.AddComponent<CharacterControllerComponent>();
			const std::vector<StaticSceneryIssue> issues = FindStaticSceneryIssues(scene);
			REQUIRE(issues.size() == 2);
			const auto find = [&issues](UUID entity) -> const StaticSceneryIssue*
			{
				for (const StaticSceneryIssue& issue : issues)
				{
					if (issue.Entity == entity)
						return &issue;
				}
				return nullptr;
			};
			const StaticSceneryIssue* walking = find(crab.GetUUID());
			REQUIRE(walking != nullptr);
			CHECK(walking->Code == SceneStaticMovesCode);
			CHECK(walking->Component == "NavAgent");
			CHECK(walking->Field == "Move");
			const StaticSceneryIssue* character = find(goat.GetUUID());
			REQUIRE(character != nullptr);
			CHECK(character->Component == "CharacterController");
			CHECK(find(heron.GetUUID()) == nullptr);
		}
	}

}
