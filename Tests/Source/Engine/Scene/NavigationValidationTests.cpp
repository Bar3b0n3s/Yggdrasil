#include "TestsPCH.h"
#include "Engine/Scene/NavigationValidation.h"

#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/NavigationBakeInput.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/NavigationTestScene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The navigation checks of a scene (Scene/NavigationValidation.h; Docs/Decisions/0070-m51-tiled-navigation.md decisions 3C
// and 3I) over a world's SubScene islands. The checks of one scene through project.validate are
// ProjectValidatorNavigationTests.cpp's.

namespace Engine {

	namespace {

		// The island scene and the world's navigation mesh.
		constexpr AssetHandle IslandHandle{ 0x5104000000000003 };
		constexpr AssetHandle MeshHandle{ 0x5104000000000004 };

	}

	TEST_SUITE("Scene")
	{
		// The merge review of phase 9's landing (finding 1): the NavLinks of a world's islands, which its bake gathers, are checked
		// as the bake places them, against the world's Navigation and mesh, after the world's own links, and each finding is
		// reported on its anchor's SubScene Scene, naming the island's scene and the link's path in it (its root's segment
		// counted among the island's roots, though a world child of the anchor shares its name).
		TEST_CASE("NavigationValidation: an island's NavLink is checked as the world's bake places it and reported on its anchor")
		{
			Test::InMemoryAssetManager assets;
			Test::SceneTestFixture fixture;
			Scene& world = fixture.GetScene();
			world.CreateEntity("Navigation").AddComponent<NavigationComponent>();
			static_cast<void>(Test::AddBoxBody(world, "Seabed", glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(10.0f, 0.5f, 10.0f), std::nullopt));
			const Entity ferry = Test::AddNavLink(world, "Ferry", glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 0.0f), NavLinkComponent{ .AgentTypes = { "Boat" } });
			const std::vector<std::string> layerNames = { "Default" };
			const std::vector<std::vector<std::string>> collisions = { { "Default", "Default" } };
			Result<PhysicsLayerTable> table = PhysicsLayerTable::Create(layerNames, collisions);
			REQUIRE_MESSAGE(table.has_value(), table.error().ToString());
			const PhysicsLayerTable layers = std::move(*table);

			// The island: a Navigation of its own (left out, so its agent type Goat serves nothing), a quay, the links Heron (for
			// Goat), Jetty and Floating under a root Pier, and Far, whose ends lie three tiles apart.
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(52);
			const Scope<Scene> island = Scene::Create({ .Name = "Island", .Registry = &fixture.GetRegistry(), .IdGenerator = &ids });
			Entity islandNavigation = island->CreateEntity("Navigation");
			islandNavigation.AddComponent<NavigationComponent>(NavigationComponent{ .AgentTypes = { NavAgentType{ .Name = "Goat" } } });
			static_cast<void>(Test::AddBoxBody(*island, "Quay", glm::vec3(0.0f), glm::vec3(4.0f, 0.5f, 4.0f), std::nullopt));
			Entity pier = island->CreateEntity("Pier");
			pier.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(1.0f, 0.5f, 0.0f);
			});
			const auto addLink = [&island, &pier](std::string_view name, NavLinkComponent link)
			{
				Entity entity = island->CreateEntity(name, pier);
				entity.AddComponent<NavLinkComponent>(link);
				return entity.GetUUID();
			};
			static_cast<void>(addLink("Heron", NavLinkComponent{ .End = glm::vec3(2.0f, 0.0f, 0.0f), .AgentTypes = { "Goat" } }));
			const UUID jetty = addLink("Jetty", NavLinkComponent{ .End = glm::vec3(2.0f, -1.0f, 0.0f) });
			static_cast<void>(addLink("Floating", NavLinkComponent{ .End = glm::vec3(0.0f, 7.0f, 0.0f) }));
			static_cast<void>(Test::AddNavLink(*island, "Far", glm::vec3(0.0f, 0.5f, 2.0f), glm::vec3(140.0f, 0.5f, 2.0f), NavLinkComponent{}));
			Result<Json> document = SceneSerializer::ToJson(*island);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			const Ref<SceneData> data = CreateRef<SceneData>();
			data->Document = CreateRef<const Json>(std::move(*document));
			assets.Publish(IslandHandle, data, "Assets/Scenes/Island.scene");

			// The anchor 40 m east, with a child of its own named as the island's root Pier.
			Entity anchor = world.CreateEntity("Landfall");
			anchor.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(40.0f, 0.0f, 0.0f);
			});
			SubSceneComponent subScene;
			subScene.Scene.SetHandle(IslandHandle);
			anchor.AddComponent<SubSceneComponent>(subScene);
			static_cast<void>(world.CreateEntity("Pier", anchor));

			// Each NAV_LINK_INVALID finding as (its entity, component, field, message), in the report's order.
			struct Finding
			{
				UUID Entity{};
				std::string Component{};
				std::string Field{};
				std::string Message{};
			};
			const auto findings = [&world, &assets, &layers]()
			{
				std::vector<Finding> found;
				for (const NavigationSceneIssue& issue : FindNavigationSceneIssues(world, assets, &layers))
				{
					if (issue.Code == NavLinkInvalidCode)
						found.push_back(Finding{ .Entity = issue.Entity, .Component = issue.Component, .Field = issue.Field, .Message = issue.Message });
				}
				return found;
			};
			const auto isIslandLink = [&anchor](const Finding& finding, std::string_view path)
			{
				return finding.Entity == anchor.GetUUID() && finding.Component == "SubScene" && finding.Field == "Scene"
					&& finding.Message.contains(std::format("the NavLink of '{}' in the island 'Assets/Scenes/Island.scene' of '/Landfall'", path));
			};

			// Before the bake: the world's link on its own entity, then the island's, in its order: Heron's agent type, which the
			// world's Navigation lacks, and Far's tiles. The floating link waits for a current mesh.
			const std::vector<Finding> before = findings();
			REQUIRE(before.size() == 3);
			CHECK(before[0].Entity == ferry.GetUUID());
			CHECK(before[0].Component == "NavLink");
			CHECK(before[0].Field == "AgentTypes");
			CHECK(isIslandLink(before[1], "/Pier/Heron"));
			CHECK(before[1].Message.contains("names the agent type 'Goat'"));
			CHECK(isIslandLink(before[2], "/Far"));
			CHECK(before[2].Message.contains("more than one navigation tile"));

			// Baked and current, the mesh joining the jetty (by the id its placement gives it): the floating link joins them.
			Result<NavigationBakeInput> input = CollectNavigationBakeInput(world, layers, assets);
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			REQUIRE(input->Links.size() == 5);
			const Ref<NavMeshData> mesh = CreateRef<NavMeshData>();
			mesh->InputHash = HashNavigationBakeInput(*input);
			mesh->Links = { NavMeshLink{ .Entity = DeriveSubSceneEntityID(anchor.GetUUID(), jetty), .Kind = "Jump" } };
			assets.Publish(MeshHandle, mesh, "Assets/Navigation/World.navmesh");
			world.FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(MeshHandle);
			});
			const std::vector<Finding> after = findings();
			REQUIRE(after.size() == 4);
			CHECK(after[0].Entity == ferry.GetUUID());
			CHECK(isIslandLink(after[1], "/Pier/Heron"));
			CHECK(isIslandLink(after[2], "/Pier/Floating"));
			CHECK(after[2].Message.contains("holds the NavLink of '/Pier/Floating'"));
			CHECK(isIslandLink(after[3], "/Far"));

			// The recheck of the merge review's fixes (finding 1): an island that cannot be placed (its asset gone) leaves the
			// islands' links unchecked, and NAV_MESH_STALE, on the world's Navigation, names the failure and its anchor.
			assets.Remove(IslandHandle);
			const std::vector<Finding> unplaced = findings();
			REQUIRE(unplaced.size() == 1);
			CHECK(unplaced[0].Entity == ferry.GetUUID());
			CHECK(unplaced[0].Field == "AgentTypes");
			std::vector<NavigationSceneIssue> stale;
			for (const NavigationSceneIssue& issue : FindNavigationSceneIssues(world, assets, &layers))
			{
				if (issue.Code == NavMeshStaleCode)
					stale.push_back(issue);
			}
			REQUIRE(stale.size() == 1);
			CHECK(stale[0].Entity == world.FindEntityByPath("/Navigation").GetUUID());
			CHECK(stale[0].Message.contains("cannot be read"));
			CHECK(stale[0].Message.contains(std::format("the island of the SubScene of {}", anchor.GetUUID().ToString())));
		}

		// The recheck of the merge review's fixes (follow-up 1): the world's own NavLinks are checked as the bake reads them, in
		// the world's copy, where a placed island's anchor has its Proxy disabled, so a link under the Proxy, which the bake
		// leaves out, is never reported; with the anchor disabled (no island placed) the Proxy is in play and its link is.
		TEST_CASE("NavigationValidation: a NavLink under an anchor's Proxy is left out while its island is placed, as the bake leaves it out")
		{
			Test::InMemoryAssetManager assets;
			Test::SceneTestFixture fixture;
			Scene& world = fixture.GetScene();
			world.CreateEntity("Navigation").AddComponent<NavigationComponent>();
			const std::vector<std::string> layerNames = { "Default" };
			const std::vector<std::vector<std::string>> collisions = { { "Default", "Default" } };
			Result<PhysicsLayerTable> table = PhysicsLayerTable::Create(layerNames, collisions);
			REQUIRE_MESSAGE(table.has_value(), table.error().ToString());
			const PhysicsLayerTable layers = std::move(*table);

			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(53);
			const Scope<Scene> island = Scene::Create({ .Name = "Island", .Registry = &fixture.GetRegistry(), .IdGenerator = &ids });
			static_cast<void>(Test::AddBoxBody(*island, "Quay", glm::vec3(0.0f), glm::vec3(4.0f, 0.5f, 4.0f), std::nullopt));
			Result<Json> document = SceneSerializer::ToJson(*island);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			const Ref<SceneData> data = CreateRef<SceneData>();
			data->Document = CreateRef<const Json>(std::move(*document));
			assets.Publish(IslandHandle, data, "Assets/Scenes/Island.scene");

			// The anchor's Proxy, a raft standing in for the island, holds a link for an agent type the world lacks.
			const Entity raft = world.CreateEntity("Raft");
			const Entity plank = world.CreateEntity("Plank", raft);
			plank.AddComponent<NavLinkComponent>(NavLinkComponent{ .End = glm::vec3(2.0f, 0.0f, 0.0f), .AgentTypes = { "Boat" } });
			Entity anchor = world.CreateEntity("Landfall");
			SubSceneComponent subScene;
			subScene.Scene.SetHandle(IslandHandle);
			subScene.Proxy = raft.GetUUID();
			anchor.AddComponent<SubSceneComponent>(subScene);
			const auto linkFindings = [&world, &assets, &layers]()
			{
				std::vector<UUID> found;
				for (const NavigationSceneIssue& issue : FindNavigationSceneIssues(world, assets, &layers))
				{
					if (issue.Code == NavLinkInvalidCode)
						found.push_back(issue.Entity);
				}
				return found;
			};

			CHECK(linkFindings().empty());
			// The world itself still holds the raft enabled: only the bake's copy disables it.
			CHECK(raft.IsActive());
			anchor.SetActive(false);
			CHECK(linkFindings() == std::vector<UUID>{ plank.GetUUID() });
		}
	}

}
