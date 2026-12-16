#include "TestsPCH.h"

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

#include <string>
#include <string_view>

// The Navigation namespace's passages (Scripting/Bindings/Navigation.cpp; M73,
// Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3F), end to end in a play session of a baked hall: two rooms
// joined at x = 0 by the doorway Door (z -1 to 1, Key "Inn", closed when the session starts) and the entity Keeper holding a
// NavAccess.

namespace Engine {

	namespace {

		Json CallOrFail(Test::AutomationFixture& setup, std::string_view method, const Json& params)
		{
			const Result<Json> result = setup.Call(method, params);
			INFO(method);
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			return *result;
		}

		Json Evaluate(Test::AutomationFixture& setup, std::string_view code)
		{
			return CallOrFail(setup, "script.eval", Json{ { "context", "play" }, { "code", std::string(code) } })["value"];
		}

		// Builds, bakes and saves the hall, then starts a lockstep play session of it.
		void PlayHall(Test::AutomationFixture& setup, const NavAccessComponent& keeper)
		{
			Scene& scene = setup.GetEditor().GetScene();
			static_cast<void>(Test::AddNavigationHall(scene, -12.0f, 12.0f));
			Test::AddNavigationWall(scene, "Wall", 0.0f, -1.0f, 1.0f);
			static_cast<void>(Test::AddNavPassage(scene, "Door", glm::vec3(0.0f), glm::vec3(0.6f, 1.25f, 1.0f), NavPassageComponent{ .Open = false, .Key = "Inn" }));
			scene.CreateEntity("Keeper").AddComponent<NavAccessComponent>(keeper);
			CallOrFail(setup, "navigation.bake", Json::object());
			CallOrFail(setup, "scene.save", Json::object());
			CallOrFail(setup, "play.start", Json{ { "lockstep", true } });
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ScriptNavigation: Keys, Avoid, AvoidPassages and Access reach the walking queries, ClosestPoint refuses them, and FindPath's fifth value lists the passages it crosses")
		{
			Test::AutomationFixture setup("ScriptNavigationPassageKeys");
			PlayHall(setup, NavAccessComponent{ .Keys = { "Inn" } });
			// Closed: walled without the key, passed with it, by the options' Keys and by the Keeper's NavAccess.
			const Json closed = Evaluate(setup, R"(
local from, to = vector.create(-6, 0, 0), vector.create(6, 0, 0)
local door = Scene.FindByName("Door")
local path, reached, links, cut, passages = Navigation.FindPath(from, to)
assert(path ~= nil and not reached and not cut and links == nil and passages == nil)
local keyed, keyedReached, _, _, crossed = Navigation.FindPath(from, to, nil, { Keys = { "Inn" } })
assert(keyed ~= nil and keyedReached and crossed ~= nil and #crossed == 1)
local crossing = crossed[1]
local before, after = keyed[crossing.Corner], keyed[crossing.Corner + 1]
local viaAccess = select(2, Navigation.FindPath(from, to, nil, { Access = Scene.FindByName("Keeper") }))
local ray = Navigation.Raycast(vector.create(-2, 0, 0), vector.create(2, 0, 0))
local keyedRay = Navigation.Raycast(vector.create(-2, 0, 0), vector.create(2, 0, 0), nil, { Keys = { "Inn" } })
local spread = true
local generator = Random.New(73)
for _ = 1, 32 do
	local point = Navigation.RandomPoint(vector.create(-1.5, 0, 0), 3, nil, generator)
	spread = spread and point ~= nil and point.x < 0.7
end
local keyedSpread = false
local keyedGenerator = Random.New(73)
for _ = 1, 32 do
	local point = Navigation.RandomPoint(vector.create(-1.5, 0, 0), 3, nil, keyedGenerator, { Keys = { "Inn" } })
	keyedSpread = keyedSpread or (point ~= nil and point.x > 0.7)
end
return {
	crossing.Passage == door, crossing.Key, crossing.Open, before.x < 0 and after.x > -1,
	viaAccess, ray ~= nil and not ray.Clear, keyedRay ~= nil and keyedRay.Clear, spread, keyedSpread,
	select("#", Navigation.FindPath(from, to)),
}
)");
			CHECK(closed == Json::array({ true, "Inn", false, true, true, true, true, true, true, 5 }));

			// Opened by its proxy, from the next fixed step: Avoid by its key, AvoidPassages by its entity and the Access of an
			// entity avoiding it keep the walk out; with neither it passes and lists the door open.
			CHECK(Evaluate(setup, R"(Scene.FindByName("Door").NavPassage.Open = true; return true)") == Json(true));
			CallOrFail(setup, "play.step", Json{ { "ticks", 1 } });
			const Json open = Evaluate(setup, R"(
local from, to = vector.create(-6, 0, 0), vector.create(6, 0, 0)
local door, keeper = Scene.FindByName("Door"), Scene.FindByName("Keeper")
local _, reached, _, _, passages = Navigation.FindPath(from, to)
keeper.NavAccess.Keys = {}
keeper.NavAccess.AvoidPassages = { door }
return {
	reached, passages ~= nil and passages[1].Open,
	select(2, Navigation.FindPath(from, to, nil, { Avoid = { "Inn" } })),
	select(2, Navigation.FindPath(from, to, nil, { AvoidPassages = { door } })),
	select(2, Navigation.FindPath(from, to, nil, { Access = keeper })),
	Navigation.IsReachable(from, to, nil, { Access = keeper }),
	(Navigation.Raycast(vector.create(-2, 0, 0), vector.create(2, 0, 0), nil, { Avoid = { "Inn" } }) :: any).Clear,
	-- An unknown key or a non-passage entity adds nothing.
	select(2, Navigation.FindPath(from, to, nil, { Avoid = { "Cellar" }, AvoidPassages = { keeper } })),
	-- ClosestPoint locates, whatever the passages: it refuses their keys.
	(pcall(function() return Navigation.ClosestPoint(vector.zero, nil, nil, { Keys = { "Inn" } } :: any) end)),
	(pcall(function() return Navigation.ClosestPoint(vector.zero, nil, nil, { Access = keeper } :: any) end)),
}
)");
			CHECK(open == Json::array({ true, true, false, false, false, false, false, true, false, false }));
			CallOrFail(setup, "play.stop", Json::object());
		}

		TEST_CASE("ScriptNavigation: IsReachable and IsPassageOpen answer from the session's synced passages")
		{
			Test::AutomationFixture setup("ScriptNavigationReachable");
			PlayHall(setup, NavAccessComponent{});
			const Json answers = Evaluate(setup, R"(
local from, to = vector.create(-6, 0, 0), vector.create(6, 0, 0)
local door = Scene.FindByName("Door")
local results = {
	Navigation.IsPassageOpen(door), Navigation.IsReachable(from, to), Navigation.IsReachable(from, vector.create(-8, 0, 3)),
	Navigation.IsReachable(from, to, nil, { Keys = { "Inn" } }), Navigation.IsPassageOpen(Scene.FindByName("Keeper")) == nil,
	Navigation.IsReachable(from, vector.create(6, 9, 0)) == nil,
}
-- A write reaches the synced state at the next fixed step's NavigationAgents phase, not at once.
door.NavPassage.Open = true
table.insert(results, Navigation.IsPassageOpen(door))
table.insert(results, door.NavPassage.Open)
return results
)");
			CHECK(answers == Json::array({ false, false, true, true, true, true, false, true }));
			CallOrFail(setup, "play.step", Json{ { "ticks", 1 } });
			CHECK(Evaluate(setup, R"(return {Navigation.IsPassageOpen(Scene.FindByName("Door")), Navigation.IsReachable(vector.create(-6, 0, 0), vector.create(6, 0, 0))})")
				== Json::array({ true, true }));
			CallOrFail(setup, "play.stop", Json::object());
			// Without a session's navigation (the edit context) both answer nil.
			CHECK(CallOrFail(setup, "script.eval",
					  Json{ { "context", "edit" },
						  { "code", R"(return {Navigation.IsPassageOpen(Scene.FindByName("Door")) == nil, Navigation.IsReachable(vector.zero, vector.one) == nil})" } })["value"]
				== Json::array({ true, true }));
		}
	}

}
