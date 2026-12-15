#include "TestsPCH.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Random.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptLimits.h"
#include "Support/AssetTestFixture.h"
#include "Support/AutomationTestClient.h"
#include "Support/ExpectLog.h"
#include "Support/NavigationTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The Navigation script namespace (Scripting/Bindings/Navigation.cpp; Docs/Decisions/0045-m30-navigation.md decisions 10 and
// 11), end to end: a play session of the baked arena builds its navigation, and scripts evaluated in it query it. Each result
// is compared with the same query of a NavigationWorld built from the same mesh (Navigation/NavigationWorldTests.cpp tests
// the queries themselves).

namespace Engine {

	namespace {

		Json CallOrFail(Test::AutomationFixture& setup, std::string_view method, const Json& params)
		{
			const Result<Json> result = setup.Call(method, params);
			INFO(method);
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			return *result;
		}

		// Evaluates `code` in the play session and returns its value.
		Json Evaluate(Test::AutomationFixture& setup, std::string_view code)
		{
			return CallOrFail(setup, "script.eval", Json{ { "context", "play" }, { "code", std::string(code) } })["value"];
		}

		Json ToJson(const glm::vec3& value)
		{
			return Json::array({ static_cast<double>(value.x), static_cast<double>(value.y), static_cast<double>(value.z) });
		}

		// Bakes the arena into the active scene (Assets/Scenes/Main.scene), saves it, starts a lockstep play session of it and
		// returns a NavigationWorld of the same mesh.
		Scope<NavigationWorld> PlayArena(Test::AutomationFixture& setup)
		{
			static_cast<void>(Test::AddNavigationArena(setup.GetEditor().GetScene()));
			CallOrFail(setup, "navigation.bake", Json::object());
			CallOrFail(setup, "scene.save", Json::object());
			const AssetHandle handle = setup.GetEditor().GetScene().FindEntityByPath("/Navigation").GetComponent<NavigationComponent>().NavMesh.GetHandle();
			const Result<AssetRef<Asset>> loaded = setup.GetEditor().GetAssets().Load(handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<NavMeshData> mesh = AssetCast<NavMeshData>(*loaded);
			REQUIRE(mesh != nullptr);
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(*mesh);
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			CallOrFail(setup, "play.start", Json{ { "lockstep", true } });
			return std::move(*world);
		}

	}

	namespace {

		// The namespace's work in `mode` on the arena's bake, in a script fixture whose host serves the world, adding its API
		// coverage to `snapshots` ("ScriptApi: every registered function, method, property, operator and constructor has a
		// test").
		void NavigationCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			NavMeshData mesh;
			{
				Test::AssetTestFixture assets;
				assets.OpenProject();
				Test::SceneTestFixture arena;
				static_cast<void>(Test::AddNavigationArena(arena.GetScene()));
				mesh = Test::BakeNavigationScene(arena.GetScene(), assets.GetManager());
			}
			// Declared before the fixture, which stops its VM before the world goes.
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(mesh);
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			fixture.Navigation = world->get();
			// M73: an entity the arena's mesh holds no passage of.
			static_cast<void>(fixture.GetScene().CreateEntity("Probe"));
			REQUIRE(fixture.Start());
			const auto result = fixture.Evaluate(R"(
local path, complete = Navigation.FindPath(vector.create(-6, 0, -8), vector.create(-6, 0, -2), "Large")
assert(path ~= nil and complete and #path >= 3)
local point = Navigation.ClosestPoint(vector.create(0, 0.9, 0))
assert(point ~= nil and math.abs(point.y) < 0.25)
local hit = Navigation.Raycast(vector.create(-8, 0, 0), vector.create(-1, 0, 0), "Small")
assert(hit ~= nil and not hit.Clear and hit.Normal.x < -0.95)
assert(Navigation.RandomPoint(nil, nil, nil, Random.New(4)) ~= nil)
assert(Navigation.RandomPoint(vector.create(-6, 0, 2), 3) ~= nil)
assert(not pcall(function() return Navigation.FindPath(vector.zero, vector.zero, "Huge") end))
local types = Navigation.GetAgentTypes()
assert(#types == 2 and types[1].Name == "Small" and types[2].Name == "Large")
assert(Navigation.ClosestPoint(vector.create(0, 0.9, 0), nil, nil, {MinY = -1}) ~= nil)
assert(Navigation.IsReachable(vector.create(-6, 0, -8), vector.create(-6, 0, -2), "Large") == true)
assert(Navigation.IsPassageOpen(Scene.FindByName("Probe")) == nil)
return true
)");
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			CHECK(result->Value.Get() == Json(true));
			CHECK(fixture.Errors.empty());
			const auto coverage = fixture.GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	namespace Test {

		void RunNavigationBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			NavigationCoverage(mode, snapshots);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ScriptNavigation: a host's navigation answers every member of the namespace")
		{
			std::vector<ScriptApiCoverage> snapshots;
			NavigationCoverage(RunModes::Editor, snapshots);
		}

		TEST_CASE("ScriptNavigation: FindPath, ClosestPoint and Raycast answer as the session's baked mesh does")
		{
			Test::AutomationFixture setup("ScriptNavigationQueries");
			Scope<NavigationWorld> world = PlayArena(setup);

			// Around the lava for the large agent type: the corners and whether they reach the goal.
			const std::optional<NavigationPath> path = world->FindPath(1, glm::vec3(-6.0f, 0.0f, -8.0f), glm::vec3(-6.0f, 0.0f, -2.0f), MaxScriptNavigationPathCorners);
			REQUIRE(path.has_value());
			Json corners = Json::array();
			for (const glm::vec3& corner : path->Corners)
				corners.push_back(ToJson(corner));
			CHECK(Evaluate(setup, "local path, complete = Navigation.FindPath(vector.create(-6, 0, -8), vector.create(-6, 0, -2), 'Large') return {complete, path}")
				== Json::array({ path->Complete, corners }));
			// Without an agent type, the first: Small.
			const std::optional<NavigationPath> small = world->FindPath(0, glm::vec3(-6.0f, 0.0f, 0.0f), glm::vec3(-2.0f, 0.0f, 0.0f), MaxScriptNavigationPathCorners);
			REQUIRE(small.has_value());
			CHECK(Evaluate(setup, "local path = Navigation.FindPath(vector.create(-6, 0, 0), vector.create(-2, 0, 0)) return #path")
				== Json(static_cast<double>(small->Corners.size())));
			// An end off the mesh: nil and false.
			CHECK(Evaluate(setup, "local path, complete = Navigation.FindPath(vector.create(-6, 50, 0), vector.create(-2, 0, 0)) return {path == nil, complete}")
				== Json::array({ true, false }));

			const std::optional<glm::vec3> closest = world->FindClosestPoint(0, glm::vec3(-4.0f, 0.0f, 0.0f), 3.0f);
			REQUIRE(closest.has_value());
			CHECK(Evaluate(setup, "return Navigation.ClosestPoint(vector.create(-4, 0, 0), 3)") == ToJson(*closest));
			CHECK(Evaluate(setup, "return Navigation.ClosestPoint(vector.create(-4, 3.5, 0), 0.4) == nil") == Json(true));

			const std::optional<NavigationRaycast> ray = world->Raycast(0, glm::vec3(-8.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f));
			REQUIRE(ray.has_value());
			CHECK(Evaluate(setup, "local hit = Navigation.Raycast(vector.create(-8, 0, 0), vector.create(-1, 0, 0)) return {hit.Clear, hit.Point, hit.Normal, hit.Fraction}")
				== Json::array({ ray->Clear, ToJson(ray->Point), ToJson(ray->Normal), static_cast<double>(ray->Fraction) }));
			CHECK(Evaluate(setup, "return Navigation.Raycast(vector.create(0, 0, -2), vector.create(0, 0, 2), 'Small').Clear") == Json(true));
			CHECK(Evaluate(setup, "return Navigation.Raycast(vector.create(0, 40, 0), vector.create(0, 0, 2)) == nil") == Json(true));
			CallOrFail(setup, "play.stop", Json::object());
		}

		TEST_CASE("ScriptNavigation: RandomPoint draws from a generator as the mesh does, or from the session's stream")
		{
			Test::AutomationFixture setup("ScriptNavigationRandom");
			Scope<NavigationWorld> world = PlayArena(setup);

			Random anywhere(5);
			const std::optional<glm::vec3> first = world->FindRandomPoint(0, anywhere);
			const std::optional<glm::vec3> second = world->FindRandomPoint(0, anywhere);
			REQUIRE((first.has_value() && second.has_value()));
			CHECK(Evaluate(setup, "local generator = Random.New(5) return {Navigation.RandomPoint(nil, nil, nil, generator), Navigation.RandomPoint(nil, nil, nil, generator)}")
				== Json::array({ ToJson(*first), ToJson(*second) }));
			Random around(6);
			const std::optional<glm::vec3> near = world->FindRandomPointAround(1, glm::vec3(-6.0f, 0.0f, 2.0f), 3.0f, around);
			REQUIRE(near.has_value());
			CHECK(Evaluate(setup, "return Navigation.RandomPoint(vector.create(-6, 0, 2), 3, 'Large', Random.New(6))") == ToJson(*near));

			// The session's stream: each call draws, so two calls give two points of the mesh.
			const Json drawn = Evaluate(setup, "return {Navigation.RandomPoint(), Navigation.RandomPoint()}");
			REQUIRE(drawn.size() == 2);
			CHECK(drawn[0] != drawn[1]);
			CallOrFail(setup, "play.stop", Json::object());
		}

		TEST_CASE("ScriptNavigation: invalid arguments and unknown agent types raise before any query")
		{
			Test::AutomationFixture setup("ScriptNavigationErrors");
			static_cast<void>(PlayArena(setup));
			for (const std::string_view call : {
					 "Navigation.FindPath(vector.create(2e9, 0, 0), vector.zero)",
					 "Navigation.FindPath(vector.zero, vector.zero, 'Huge')",
					 "Navigation.ClosestPoint(vector.zero, 0)",
					 "Navigation.ClosestPoint(vector.zero, 20000)",
					 "Navigation.Raycast(vector.zero, vector.create(0, 0, -2e9))",
					 "Navigation.RandomPoint(vector.zero)",
					 "Navigation.RandomPoint(nil, 3)",
					 "Navigation.RandomPoint(nil, nil, 'Huge', Random.New(1))",
					 // M73 (the W73.2 review, finding 3): the passage options' limits, in every walking query.
					 "Navigation.FindPath(vector.zero, vector.zero, 'Small', {AvoidPassages = table.create(33, Scene.FindByName('Floor'))})",
					 "Navigation.IsReachable(vector.zero, vector.zero, 'Small', {Avoid = table.create(33, 'Inn')})",
					 "Navigation.Raycast(vector.zero, vector.create(1, 0, 1), 'Small', {Keys = {string.rep('k', 33)}})",
					 "Navigation.RandomPoint(vector.zero, 3, 'Small', Random.New(1), {Avoid = {''}})",
					 "Navigation.FindPath(vector.zero, vector.zero, 'Small', {Access = 'x'})",
				 })
			{
				CAPTURE(call);
				CHECK(Evaluate(setup, std::string("return (pcall(function() return ") + std::string(call) + " end))") == Json(false));
			}
			CHECK(Evaluate(setup, "return (pcall(function() return Navigation.FindPath(vector.zero, vector.zero, 'Small') end))") == Json(true));
			// At the limits: 32 entries of each list, keys of 32 bytes.
			CHECK(Evaluate(setup, "return (pcall(function() return Navigation.FindPath(vector.zero, vector.zero, 'Small', {Keys = table.create(32, "
								  "string.rep('k', 32)), Avoid = table.create(32, 'Inn'), AvoidPassages = table.create(32, Scene.FindByName('Floor'))}) end))")
				== Json(true));
			CallOrFail(setup, "play.stop", Json::object());
		}

		TEST_CASE("ScriptNavigation: a NavMesh that does not load leaves the scene without navigation, with a warning")
		{
			Test::AutomationFixture setup("ScriptNavigationUnloaded");
			Entity navigation = setup.GetEditor().GetScene().CreateEntity("Navigation");
			NavigationComponent component;
			component.NavMesh.SetHandle(AssetHandle{ 0x5eed0001u });
			navigation.AddComponent<NavigationComponent>(component);
			CallOrFail(setup, "scene.save", Json::object());
			{
				const Test::ExpectLog warning(LogLevel::Warn, "does not load");
				CallOrFail(setup, "play.start", Json{ { "lockstep", true } });
			}
			CHECK(Evaluate(setup, "return Navigation.ClosestPoint(vector.zero) == nil") == Json(true));
			CallOrFail(setup, "play.stop", Json::object());
		}

		TEST_CASE("ScriptNavigation: a scene without a baked mesh finds nothing, and Scene.Load builds the next scene's navigation")
		{
			Test::AutomationFixture setup("ScriptNavigationScenes");
			// Assets/Scenes/Other.scene: the arena, baked.
			CallOrFail(setup, "scene.new", Json{ { "path", "Assets/Scenes/Other.scene" } });
			static_cast<void>(Test::AddNavigationArena(setup.GetEditor().GetScene()));
			CallOrFail(setup, "navigation.bake", Json::object());
			CallOrFail(setup, "scene.save", Json::object());
			// Assets/Scenes/Main.scene: a Navigation component never baked.
			CallOrFail(setup, "scene.open", Json{ { "path", "Assets/Scenes/Main.scene" } });
			Entity navigation = setup.GetEditor().GetScene().CreateEntity("Navigation");
			navigation.AddComponent<NavigationComponent>(NavigationComponent{});
			CallOrFail(setup, "scene.save", Json::object());

			CallOrFail(setup, "play.start", Json{ { "lockstep", true } });
			CHECK(Evaluate(setup,
					  "local path, complete = Navigation.FindPath(vector.zero, vector.one, 'Anything') "
					  "return {path == nil, complete, Navigation.ClosestPoint(vector.zero) == nil, Navigation.Raycast(vector.zero, vector.one) == nil, "
					  "Navigation.RandomPoint() == nil}")
				== Json::array({ true, false, true, true, true }));
			CallOrFail(setup, "script.eval", Json{ { "context", "play" }, { "code", "Scene.Load(Assets.Load('Assets/Scenes/Other.scene'), {})" } });
			CallOrFail(setup, "play.step", Json{ { "ticks", 1 } });
			CHECK(Evaluate(setup, "local _, complete = Navigation.FindPath(vector.create(-6, 0, -8), vector.create(-6, 0, -2)) return complete") == Json(true));
			CallOrFail(setup, "play.stop", Json::object());
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3G): FindPath's third value lists each link its path
		// crosses, {Corner, Link, Kind}, corners[Corner] its start and corners[Corner + 1] its end, Link the NavLink's entity in
		// the play scene; nil when the path crosses none.
		TEST_CASE("ScriptNavigation: FindPath reports each link it crosses with its corner, entity and kind")
		{
			Test::AutomationFixture setup("ScriptNavigationLinks");
			Scene& scene = setup.GetEditor().GetScene();
			static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 20.0f, 40.0f }));
			const Entity leap = Test::AddNavLink(scene, "Leap", glm::vec3(18.0f, 0.0f, 7.0f), glm::vec3(22.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" });
			CallOrFail(setup, "navigation.bake", Json::object());
			CallOrFail(setup, "scene.save", Json::object());
			CallOrFail(setup, "play.start", Json{ { "lockstep", true } });
			const Json crossed = Evaluate(setup, R"(
local path, complete, crossings = Navigation.FindPath(vector.create(5, 0, 7), vector.create(35, 2, 7), "Goat")
assert(path and complete and crossings and #crossings == 1)
local crossing = crossings[1]
local start, finish = path[crossing.Corner], path[crossing.Corner + 1]
return {crossing.Kind, crossing.Link == Scene.FindByName("Leap"), start.x < 20 and finish.x > 20, math.abs(finish.y - start.y - 2) < 0.1}
)");
			REQUIRE(crossed.is_array());
			CHECK(crossed[0] == "Leap");
			CHECK(crossed[1] == true);
			CHECK(crossed[2] == true);
			CHECK(crossed[3] == true); // the link rises the terrace's 2 m
			// A path on one terrace crosses nothing: the third value is nil. M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision
			// 3F): FindPath returns whether a cap cut the path fourth, and (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md
			// decision 3F) the passages it crosses fifth, so the count is 5, not 2.
			const Json none = Evaluate(setup, R"(
local path, complete, crossings = Navigation.FindPath(vector.create(5, 0, 7), vector.create(15, 0, 7))
return {path ~= nil, complete, crossings == nil, select("#", Navigation.FindPath(vector.create(5, 0, 7), vector.create(15, 0, 7)))}
)");
			CHECK(none == Json::array({ true, true, true, 5 }));
			static_cast<void>(leap);
			CallOrFail(setup, "play.stop", Json::object());
		}

		// Every query takes NavigationQueryOptions last; MinY leaves out what lies below it; a key other than MinY, a MinY of
		// another type or out of range, and options that are not a table raise.
		TEST_CASE("ScriptNavigation: every query takes MinY, and options with another key or a bad value raise")
		{
			Test::AutomationFixture setup("ScriptNavigationOptions");
			Scene& scene = setup.GetEditor().GetScene();
			static_cast<void>(Test::AddNavigationBeach(scene));
			CallOrFail(setup, "navigation.bake", Json::object());
			CallOrFail(setup, "scene.save", Json::object());
			CallOrFail(setup, "play.start", Json{ { "lockstep", true } });
			const Json answers = Evaluate(setup, R"(
local options = {MinY = -0.75}
local wet = vector.create(10, -1.76, 0)
local dry = vector.create(-10, 0, 0)
local closest = Navigation.ClosestPoint(wet, 10, nil, options)
local path = Navigation.FindPath(dry, closest, nil, options)
local lowest = math.huge
for _, corner in path do lowest = math.min(lowest, corner.y) end
local ray = Navigation.Raycast(dry, wet, nil, options)
local generator = Random.New(5)
local drawn = math.huge
for _ = 1, 50 do
	drawn = math.min(drawn, Navigation.RandomPoint(nil, nil, nil, generator, options).y)
	drawn = math.min(drawn, Navigation.RandomPoint(closest, 3, nil, generator, options).y)
end
return {closest.y >= -0.75, lowest >= -0.75, ray.Point.y >= -0.75 and not ray.Clear, drawn >= -0.75, Navigation.ClosestPoint(wet, 2).y < -0.75}
)");
			CHECK(answers == Json::array({ true, true, true, true, true }));
			// Each bad options value raises (caught here, so nothing is logged): another key (named), a MinY of another type,
			// one not finite or out of range, and options that are not a table.
			const Json raised = Evaluate(setup, R"(
local results = {}
for _, call in {
	function() return Navigation.FindPath(vector.zero, vector.zero, nil, {MinZ = 1} :: any) end,
	function() return Navigation.ClosestPoint(vector.zero, nil, nil, {MinY = "low"} :: any) end,
	function() return Navigation.Raycast(vector.zero, vector.one, nil, {MinY = 0/0}) end,
	function() return Navigation.RandomPoint(nil, nil, nil, nil, {MinY = 2e9}) end,
	function() return Navigation.FindPath(vector.zero, vector.one, nil, 3 :: any) end,
} do
	local ok, message = pcall(call)
	table.insert(results, {ok, string.find(tostring(message), "MinZ", 1, true) ~= nil})
end
return results
)");
			CHECK(raised == Json::array({ Json::array({ false, true }), Json::array({ false, false }), Json::array({ false, false }), Json::array({ false, false }), Json::array({ false, false }) }));
			CallOrFail(setup, "play.stop", Json::object());
		}

		TEST_CASE("ScriptNavigation: GetAgentTypes lists the mesh's agent types in order, and none without a mesh")
		{
			Test::AutomationFixture setup("ScriptNavigationAgentTypes");
			static_cast<void>(PlayArena(setup));
			const Json types = Evaluate(setup, R"(
local types = Navigation.GetAgentTypes()
local function near(value, expected) return math.abs(value - expected) < 1e-6 end
local listed = {}
for _, agent in types do
	table.insert(listed, {agent.Name, near(agent.Radius, 0.4) or near(agent.Radius, 1), near(agent.Height, 1.8) or near(agent.Height, 2),
		near(agent.MaxSlope, 45), near(agent.MaxStep, 0.4)})
end
return {listed, near(types[1].Radius, 0.4), near(types[2].Radius, 1), near(types[1].Height, 1.8), near(types[2].Height, 2)}
)");
			REQUIRE(types.is_array());
			REQUIRE(types.size() == 5);
			REQUIRE(types[0].size() == 2);
			CHECK(types[0][0] == Json::array({ "Small", true, true, true, true }));
			CHECK(types[0][1] == Json::array({ "Large", true, true, true, true }));
			// Each agent type's own settings (the arena's Small: 0.4 m by 1.8 m; Large: 1 m by 2 m).
			CHECK(types[1] == true);
			CHECK(types[2] == true);
			CHECK(types[3] == true);
			CHECK(types[4] == true);
			CallOrFail(setup, "play.stop", Json::object());
			// A scene without a mesh lists none.
			setup.GetEditor().GetScene().FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(AssetHandle{});
			});
			CallOrFail(setup, "scene.save", Json::object());
			CallOrFail(setup, "play.start", Json{ { "lockstep", true } });
			CHECK(Evaluate(setup, "return #Navigation.GetAgentTypes()") == 0);
			CallOrFail(setup, "play.stop", Json::object());
		}

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3F): FindPath takes AroundObstacles, gathering the scene's
		// effectively enabled NavObstacles in canonical order, and always returns the fourth value, whether a cap cut the path
		// (M73: and a fifth, the passages it crosses); ClosestPoint, Raycast and RandomPoint refuse the key, and a non-boolean
		// AroundObstacles is refused.
		TEST_CASE("ScriptNavigation: FindPath takes AroundObstacles and returns whether a cap cut it, and the other queries refuse AroundObstacles")
		{
			{
				Result<Scope<NavigationWorld>> world = NavigationWorld::Create(Test::MakeGriddedTestMesh(0, 0, 1, false));
				REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
				Test::ScriptTestFixture fixture({ .Mode = RunModes::Editor, .TestMode = true });
				fixture.Navigation = world->get();
				Entity buggy = fixture.GetScene().CreateEntity("Buggy");
				buggy.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(15.0f, 0.5f, 1.6f);
				});
				buggy.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Shape = NavObstacleShape::Box, .HalfExtents = glm::vec3(1.0f, 0.5f, 1.5f) });
				REQUIRE(fixture.Start());
				const auto result = fixture.Evaluate(R"(
local from, to = vector.create(10, 0, 1.2), vector.create(20, 0, 1.2)
local straight, complete, crossings, cut = Navigation.FindPath(from, to)
assert(#straight == 2 and complete and crossings == nil and cut == false)
assert(select("#", Navigation.FindPath(from, to)) == 5)
local round, roundComplete, _, roundCut = Navigation.FindPath(from, to, nil, {AroundObstacles = true})
assert(#round == 4 and roundComplete and roundCut == false, "round the buggy's +Z side")
assert(round[2].z > 3.4 and round[3].z > 3.4)
local off = Navigation.FindPath(from, to, nil, {AroundObstacles = false})
assert(#off == 2)
-- A corner cap of 256 is not reached here; no path at all gives nil, false, nil, false.
local none, noneComplete, noneCrossings, noneCut = Navigation.FindPath(vector.create(10, 50, 1), to)
assert(none == nil and noneComplete == false and noneCrossings == nil and noneCut == false)
assert(not pcall(function() return Navigation.ClosestPoint(from, nil, nil, {AroundObstacles = true}) end))
assert(not pcall(function() return Navigation.Raycast(from, to, nil, {AroundObstacles = true}) end))
assert(not pcall(function() return Navigation.RandomPoint(nil, nil, nil, Random.New(1), {AroundObstacles = true}) end))
assert(not pcall(function() return Navigation.FindPath(from, to, nil, {AroundObstacles = 1} :: any) end))
return true
)");
				REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
				CHECK(result->Value.Get() == Json(true));
				CHECK(fixture.Errors.empty());
			}
			{
				// A serpentine of walls in every other column, their gaps alternating top and bottom: the corridor round them all
				// passes the 4,096-polygon cap, so the path is cut and says so.
				Result<Scope<NavigationWorld>> serpentine = NavigationWorld::Create(Test::MakeWalledGridMesh([](uint16_t column, uint16_t row)
				{
					if (column % 2 == 0)
						return false;
					return (column / 2) % 2 == 0 ? row + 1 < Test::NavWalledGridSide : row > 0;
				}));
				REQUIRE_MESSAGE(serpentine.has_value(), serpentine.error().ToString());
				Test::ScriptTestFixture fixture({ .Mode = RunModes::Editor, .TestMode = true });
				fixture.Navigation = serpentine->get();
				REQUIRE(fixture.Start());
				const auto result = fixture.Evaluate(R"(
local path, complete, _, cut = Navigation.FindPath(vector.create(0.125, 0, 0.125), vector.create(44.875, 0, 0.125))
assert(path ~= nil and not complete and cut, "cut, not unreachable")
return true
)");
				REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
				CHECK(result->Value.Get() == Json(true));
			}
		}
	}

}
