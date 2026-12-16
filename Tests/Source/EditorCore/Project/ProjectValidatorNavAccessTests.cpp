#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/AutomationTestClient.h"
#include "Support/NavigationTestScene.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// The validator's access code (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3H), through project.validate.
// Its place in the validator's tables is ProjectValidatorTests.cpp's (ADR 0091's phase 14 ledger).

namespace Engine {

	TEST_SUITE("EditorCore")
	{
		// One finding a NavAccess, the first of its Keys, then its Avoid, then its AvoidPassages that no NavPassage of the scene
		// answers (a key no passage holds, an entity without a passage), on the NavAccess's entity and field; an access whose
		// entries all answer reports nothing, nor does a disabled one, and the scene's passages answer with or without a mesh.
		// An island's NavAccess, placed as the world's bake places it, is reported on its anchor (SubScene.Scene), naming the
		// island; one whose key the world's passage holds is answered.
		TEST_CASE("ProjectValidator: NAV_ACCESS_UNKNOWN_KEY reports a key and a passage no NavPassage of the scene answers")
		{
			Test::AutomationFixture setup("NavigationAccessValidate");
			EditorContext& editor = setup.GetEditor();
			const OpenSceneId world = editor.GetActiveSceneId();
			// The island, saved: a guard holding the world's key and a smuggler holding a key no passage holds.
			REQUIRE(setup.Call("scene.new", Json{ { "path", "Assets/Scenes/Island.scene" }, { "keepOpen", true } }).has_value());
			for (const auto& [name, key] : { std::pair<const char*, const char*>("Guard", "Inn"), std::pair<const char*, const char*>("Smuggler", "Vault") })
			{
				REQUIRE(setup.Call("entity.create", Json{ { "name", name }, { "components", Json{ { "NavAccess", Json{ { "Keys", Json::array({ key }) } } } } } })
						.has_value());
			}
			REQUIRE(setup.Call("scene.save", Json::object()).has_value());
			REQUIRE(setup.Call("project.refreshAssets", Json::object()).has_value());
			REQUIRE(setup.Call("scene.activate", Json{ { "scene", world } }).has_value());

			Scene& scene = editor.GetScene();
			static_cast<void>(Test::AddNavigationHall(scene, -12.0f, 12.0f));
			Test::AddNavigationWall(scene, "Wall", 0.0f, -1.0f, 1.0f);
			const Entity door = Test::AddNavPassage(scene, "Door", glm::vec3(0.0f), glm::vec3(0.6f, 1.25f, 1.0f), NavPassageComponent{ .Key = "Inn" });
			const auto addAccess = [&scene](std::string_view name, NavAccessComponent access)
			{
				Entity entity = scene.CreateEntity(name);
				entity.AddComponent<NavAccessComponent>(std::move(access));
				return entity;
			};
			const Entity keeper = addAccess("Keeper", NavAccessComponent{ .Keys = { "Inn" }, .Avoid = { "Inn" }, .AvoidPassages = { door.GetUUID() } });
			const Entity thief = addAccess("Thief", NavAccessComponent{ .Keys = { "Inn", "Vault" }, .Avoid = { "Cellar" } });
			const Entity wary = addAccess("Wary", NavAccessComponent{ .Avoid = { "Inn", "Cellar" } });
			const Entity stray = addAccess("Stray", NavAccessComponent{ .AvoidPassages = { door.GetUUID(), keeper.GetUUID() } });
			Entity asleep = addAccess("Asleep", NavAccessComponent{ .Keys = { "Vault" } });
			asleep.SetActive(false);
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Landfall" }, { "components", Json{ { "SubScene", Json{ { "Scene", "Assets/Scenes/Island.scene" } } } } } })
					.has_value());
			const Entity anchor = scene.FindEntityByPath("/Landfall");
			REQUIRE(anchor.IsValid());
			// Each NAV_ACCESS_UNKNOWN_KEY finding as (its entity, component, field, message).
			const auto findings = [&setup]()
			{
				const Result<Json> report = setup.Call("project.validate", Json::object());
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				std::vector<std::tuple<std::string, std::string, std::string, std::string>> found;
				for (const Json& diagnostic : (*report)["diagnostics"])
				{
					if (diagnostic["code"] != Json("NAV_ACCESS_UNKNOWN_KEY"))
						continue;
					found.emplace_back(diagnostic.value("entity", std::string()), diagnostic.value("component", std::string()), diagnostic.value("field", std::string()),
						diagnostic.value("message", std::string()));
				}
				std::sort(found.begin(), found.end());
				return found;
			};
			for (const bool baked : { false, true })
			{
				CAPTURE(baked);
				if (baked)
					REQUIRE(setup.Call("navigation.bake", Json::object()).has_value());
				const auto found = findings();
				std::vector<std::tuple<std::string, std::string, std::string>> expected = { { thief.GetUUID().ToString(), "NavAccess", "Keys" },
					{ wary.GetUUID().ToString(), "NavAccess", "Avoid" }, { stray.GetUUID().ToString(), "NavAccess", "AvoidPassages" },
					{ anchor.GetUUID().ToString(), "SubScene", "Scene" } };
				std::sort(expected.begin(), expected.end());
				REQUIRE(found.size() == expected.size());
				for (size_t index = 0; index < found.size(); ++index)
				{
					CHECK(std::get<0>(found[index]) == std::get<0>(expected[index]));
					CHECK(std::get<1>(found[index]) == std::get<1>(expected[index]));
					CHECK(std::get<2>(found[index]) == std::get<2>(expected[index]));
				}
				const auto message = [&found](const Entity& entity)
				{
					for (const auto& [id, component, field, text] : found)
					{
						if (id == entity.GetUUID().ToString())
							return text;
					}
					return std::string();
				};
				CHECK(message(thief).contains("'Vault'"));
				CHECK(message(wary).contains("'Cellar'"));
				CHECK(message(stray).contains(keeper.GetUUID().ToString()));
				CHECK(message(anchor).contains("'/Smuggler'"));
				CHECK(message(anchor).contains("Assets/Scenes/Island.scene"));
				CHECK(message(anchor).contains("'Vault'"));
			}
			static_cast<void>(asleep);
		}
	}

}
