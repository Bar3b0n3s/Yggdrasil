#include "TestsPCH.h"
#include "Engine/Scripting/ScriptEngine.h"

#include "Engine/Core/Profiler.h"
#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <string_view>
#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3C): the Scene.Find* name and tag index follows the scene's
// changes entity by entity, through the structure change list, and is built whole only after a move or "everything". The
// names are the Roadmap's M65 acceptance, verbatim.

namespace Engine {

	namespace {

		// The ScriptEngine::RebuildSceneLookup zones of one evaluation of `source`.
		size_t CountRebuilds(Test::ScriptTestFixture& fixture, std::string_view source)
		{
			REQUIRE(Profiler::IsInitialized());
			const uint64_t since = Profiler::GetTimeNs();
			const auto result = fixture.Evaluate(source);
			REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error().ToString()));
			CHECK(result->Value.Get() == Json(true));
			const std::vector<ProfileZone> zones = Profiler::CollectZones(since);
			return static_cast<size_t>(std::ranges::count_if(zones, [](const ProfileZone& zone)
			{
				return zone.Name == "ScriptEngine::RebuildSceneLookup";
			}));
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ScriptEngine: turning an entity off and on again leaves the name and tag index as it is")
		{
			Test::ScriptTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hud = scene.CreateEntity("Hud");
			hud.AddTag("Prompt");
			static_cast<void>(scene.CreateEntity("Label", hud));
			REQUIRE(fixture.Start().has_value());
			// The first lookup builds the index.
			CHECK(CountRebuilds(fixture, R"(return Scene.FindByName("Hud") ~= nil)") == 1);
			REQUIRE(fixture.GetEngine() != nullptr);
			const ScriptLookupStats before = fixture.GetEngine()->GetLookupStats();
			// Off and on, off alone, and on again: every lookup answers from the index as it was, disabled entities included.
			CHECK(CountRebuilds(fixture, R"(
local hud = Scene.FindByName("Hud")
for _ = 1, 10 do
	hud:SetActive(false)
	hud:SetActive(true)
	assert(Scene.FindByName("Hud") == hud and Scene.FindByTag("Prompt") == hud and Scene.FindByName("Label") ~= nil)
end
hud:SetActive(false)
assert(Scene.FindByName("Hud") == hud and Scene.FindByName("Label") ~= nil)
hud:SetActive(true)
return Scene.FindByTag("Prompt") == hud
)") == 0);
			const ScriptLookupStats after = fixture.GetEngine()->GetLookupStats();
			CHECK(after.Rebuilds == before.Rebuilds);
			CHECK(after.Updates == before.Updates);
			CHECK(fixture.Errors.empty());
		}

		TEST_CASE("ScriptEngine: the name and tag index follows created, destroyed, renamed and retagged entities in canonical order without a rebuild")
		{
			Test::ScriptTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity first = scene.CreateEntity("Item");
			Entity group = scene.CreateEntity("Group");
			static_cast<void>(scene.CreateEntity("Item", group));
			first.AddTag("Loot");
			REQUIRE(fixture.Start().has_value());
			CHECK(CountRebuilds(fixture, R"(return #Scene.FindAllByName("Item") == 2)") == 1);
			REQUIRE(fixture.GetEngine() != nullptr);
			const ScriptLookupStats before = fixture.GetEngine()->GetLookupStats();
			CHECK(CountRebuilds(fixture, R"(
local first = Scene.FindByName("Item")
local group = Scene.FindByName("Group")
local nested = Scene.FindAllByName("Item")[2]
-- A created entity takes its canonical place: below Group, after the nested item; a new root last.
local late = Scene.CreateEntity("Item", group)
local root = Scene.CreateEntity("Item")
local items = Scene.FindAllByName("Item")
assert(#items == 4 and items[1] == first and items[2] == nested and items[3] == late and items[4] == root)
-- A rename leaves its old bucket and joins its new one in canonical order.
nested.Name = "Other"
late:AddTag("Loot")
items = Scene.FindAllByName("Item")
assert(#items == 3 and items[1] == first and items[2] == late and items[3] == root)
assert(Scene.FindByName("Other") == nested)
local loot = Scene.FindAllByTag("Loot")
assert(#loot == 2 and loot[1] == first and loot[2] == late)
first:RemoveTag("Loot")
assert(Scene.FindByTag("Loot") == late)
-- A destroyed entity leaves every bucket; one renamed back takes its place again.
late:Destroy()
assert(Scene.FindByTag("Loot") == nil and #Scene.FindAllByName("Item") == 2)
nested.Name = "Item"
items = Scene.FindAllByName("Item")
return #items == 3 and items[1] == first and items[2] == nested and items[3] == root
)") == 0);
			const ScriptLookupStats after = fixture.GetEngine()->GetLookupStats();
			CHECK(after.Rebuilds == before.Rebuilds);
			CHECK(after.Updates > before.Updates);

			// A reparent changes canonical order: built whole once, and the order follows it.
			CHECK(CountRebuilds(fixture, R"(
local items = Scene.FindAllByName("Item")
items[1]:SetParent(Scene.FindByName("Group"))
local moved = Scene.FindAllByName("Item")
return #moved == 3 and moved[1] == items[2] and moved[2] == items[1] and moved[3] == items[3]
)") == 1);
			CHECK(fixture.GetEngine()->GetLookupStats().Rebuilds == before.Rebuilds + 1);

			// "Everything" (a Relationship write the scene cannot attribute) builds it whole once.
			scene.FindEntityByPath("/Group").Patch<RelationshipComponent>([](RelationshipComponent&) {});
			CHECK(CountRebuilds(fixture, R"(return #Scene.FindAllByName("Item") == 3 and Scene.FindByName("Group") ~= nil)") == 1);
			CHECK(fixture.GetEngine()->GetLookupStats().Rebuilds == before.Rebuilds + 2);

			// Entities spawned and destroyed with no lookup, past the record's bound (four entries an entity of the scene, at least
			// 4,096): the next lookup builds whole once and finds every entity there is (the W65.1 review's finding 2).
			for (int index = 0; index < 4200; ++index)
				scene.DestroyEntity(scene.CreateEntity("Spawned"));
			static_cast<void>(scene.CreateEntity("Spawned"));
			CHECK(CountRebuilds(fixture, R"(return #Scene.FindAllByName("Spawned") == 1 and #Scene.FindAllByName("Item") == 3)") == 1);
			CHECK(fixture.GetEngine()->GetLookupStats().Rebuilds == before.Rebuilds + 3);
			CHECK(fixture.Errors.empty());
		}
	}

}
