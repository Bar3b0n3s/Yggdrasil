#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/AutomationTestClient.h"
#include "Support/NavigationTestScene.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// The validator's navigation link code (M51, Docs/Decisions/0070-m51-tiled-navigation.md decision 3I), through
// project.validate. The code's place in the validator's tables is ProjectValidatorTests.cpp's (ADR 0060's phase 9 ledger).

namespace Engine {

	TEST_SUITE("EditorCore")
	{
		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3I): one finding a NavLink, the first of an agent type the
		// Navigation lacks, ends more than a tile apart, and (the mesh baked and current) a link it holds for none of its agent
		// types; a joined link reports nothing.
		TEST_CASE("ProjectValidator: NAV_LINK_INVALID reports an unknown agent type, ends more than a tile apart and a link the mesh does not hold")
		{
			Test::AutomationFixture setup("NavigationLinkValidate");
			Scene& scene = setup.GetEditor().GetScene();
			const Entity navigation = Test::AddNavigationRidge(scene, { 0.0f, 64.0f, 128.0f });
			const Entity leap = Test::AddNavLink(scene, "Leap", glm::vec3(62.0f, 0.0f, 7.0f), glm::vec3(66.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" });
			const Entity heron = Test::AddNavLink(scene, "Heron", glm::vec3(62.0f, 0.0f, 9.0f), glm::vec3(66.0f, 2.0f, 9.0f), NavLinkComponent{ .AgentTypes = { "Goats" } });
			// 140 m along X at 0.25 m cells: from tile 0 to tile 2.
			const Entity distant = Test::AddNavLink(scene, "Far", glm::vec3(10.0f, 0.0f, 7.0f), glm::vec3(150.0f, 4.0f, 7.0f), NavLinkComponent{});
			const Entity floating = Test::AddNavLink(scene, "Floating", glm::vec3(62.0f, 0.0f, 5.0f), glm::vec3(66.0f, 7.0f, 5.0f), NavLinkComponent{});
			// Each navigation finding as (its entity's name, code, its JSON), sorted by name then code.
			const std::vector<std::pair<Entity, std::string>> names = { { navigation, "Navigation" }, { leap, "Leap" }, { heron, "Heron" }, { distant, "Far" },
				{ floating, "Floating" } };
			const auto findings = [&setup, &names]()
			{
				const Result<Json> report = setup.Call("project.validate", Json::object());
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				std::vector<std::tuple<std::string, std::string, std::string>> found;
				for (const Json& diagnostic : (*report)["diagnostics"])
				{
					for (const char* code : { "NAV_MESH_NOT_BAKED", "NAV_MESH_STALE", "NAV_LINK_INVALID" })
					{
						if (diagnostic["code"] != Json(code))
							continue;
						std::string name;
						for (const auto& [entity, entityName] : names)
						{
							if (diagnostic.contains("entity") && diagnostic["entity"] == Json(entity.GetUUID().ToString()))
								name = entityName;
						}
						found.emplace_back(name, code, diagnostic.dump());
					}
				}
				std::sort(found.begin(), found.end());
				return found;
			};
			// Before the bake: the mesh's code, the unknown agent type (with the close name, on AgentTypes) and the far link
			// (on End); the floating one waits for a current mesh.
			const auto before = findings();
			REQUIRE(before.size() == 3);
			CHECK(std::get<0>(before[0]) == "Far");
			CHECK(std::get<1>(before[0]) == "NAV_LINK_INVALID");
			CHECK(std::get<2>(before[0]).contains("\"End\""));
			CHECK(std::get<0>(before[1]) == "Heron");
			CHECK(std::get<1>(before[1]) == "NAV_LINK_INVALID");
			// The close name, quoted (the unknown name "Goats" alone would contain Goat).
			CHECK(std::get<2>(before[1]).contains("'Goat'"));
			CHECK(std::get<2>(before[1]).contains("\"AgentTypes\""));
			CHECK(std::get<0>(before[2]) == "Navigation");
			CHECK(std::get<1>(before[2]) == "NAV_MESH_NOT_BAKED");
			REQUIRE(setup.Call("navigation.bake", Json::object()).has_value());
			// Baked and current: the floating link, which the mesh holds for no agent type, joins them; the leap reports nothing.
			const auto after = findings();
			REQUIRE(after.size() == 3);
			CHECK(std::get<0>(after[0]) == "Far");
			CHECK(std::get<0>(after[1]) == "Floating");
			CHECK(std::get<2>(after[1]).contains("\"End\""));
			CHECK(std::get<0>(after[2]) == "Heron");
			for (const auto& [name, code, text] : after)
				CHECK(code == "NAV_LINK_INVALID");
			// A link far beyond the grid's reach is reported on End, before its tiles are computed.
			Entity farther = Test::AddNavLink(scene, "Farther", glm::vec3(1.0e30f, 0.0f, 7.0f), glm::vec3(1.0e30f, 0.0f, 9.0f), NavLinkComponent{});
			bool reported = false;
			const Result<Json> report = setup.Call("project.validate", Json::object());
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			for (const Json& diagnostic : (*report)["diagnostics"])
			{
				if (diagnostic["code"] == Json("NAV_LINK_INVALID") && diagnostic.contains("entity") && diagnostic["entity"] == Json(farther.GetUUID().ToString()))
				{
					reported = true;
					CHECK(diagnostic["field"] == Json("End"));
				}
			}
			CHECK(reported);
		}
	}

}
