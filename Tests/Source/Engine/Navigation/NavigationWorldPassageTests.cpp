#include "TestsPCH.h"
#include "Engine/Navigation/NavigationWorld.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Random.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Scene.h"
#include "Support/AssetTestFixture.h"
#include "Support/NavigationTestScene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The run-time passages of the navigation world (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decisions 3D and 3J
// item 6): their states, the walking and locating filters, the access masks, FindPath's crossings and the reachability graph
// IsReachable walks, on a baked house (the bake's own cases are NavMeshBuilderPassageTests.cpp's).

namespace Engine {

	namespace {

		constexpr size_t Small = 0;
		constexpr size_t AnyCorners = 256;

		// The house: a hall (x -12 to 12, z -6 to 6; Test::AddNavigationHall's Small agent type, 0.4 m radius, 0.2 m cells)
		// split at x = 0 by a wall with two doorways, Front (z -4 to -2) and Back (z 2 to 4), both Key "Inn", and at x = 8 by a
		// shed's wall with its door, Shed (z -1 to 1, Key "Shed"); a ladder over the shed's wall, the two-way NavLink Hatch from
		// (6, 0, 4.5) into the shed on a passage of its own (Key "Hatch", a box that holds no column's centre); the one-way
		// NavLink Chute out of the shed at z -4.5; and a ramp in the west room rising 1 m along +X (x -10 to -4, z -5.6 to -4.4).
		struct House
		{
			NavMeshData Mesh{};
			UUID Front{};
			UUID Back{};
			UUID Shed{};
			UUID Hatch{};
		};

		void AddWallSegment(Scene& scene, std::string_view name, float x, float minZ, float maxZ)
		{
			Entity wall = scene.CreateEntity(name);
			wall.Patch<TransformComponent>([x, minZ, maxZ](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(x, 1.5f, (minZ + maxZ) * 0.5f);
			});
			wall.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.15f, 1.5f, (maxZ - minZ) * 0.5f) });
		}

		House BakeHouse()
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationHall(scene, -12.0f, 12.0f));
			AddWallSegment(scene, "InnNorth", 0.0f, -6.0f, -4.0f);
			AddWallSegment(scene, "InnMiddle", 0.0f, -2.0f, 2.0f);
			AddWallSegment(scene, "InnSouth", 0.0f, 4.0f, 6.0f);
			Test::AddNavigationWall(scene, "ShedWall", 8.0f, -1.0f, 1.0f);
			Test::AddNavigationRamp(scene, glm::vec3(-10.0f, 0.0f, -5.0f), glm::vec3(-4.0f, 1.0f, -5.0f), 0.6f);
			House house;
			house.Front = Test::AddNavPassage(scene, "Front", glm::vec3(0.0f, 0.0f, -3.0f), glm::vec3(0.6f, 1.25f, 1.0f), NavPassageComponent{ .Key = "Inn" }).GetUUID();
			house.Back = Test::AddNavPassage(scene, "Back", glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.6f, 1.25f, 1.0f), NavPassageComponent{ .Key = "Inn" }).GetUUID();
			house.Shed = Test::AddNavPassage(scene, "Shed", glm::vec3(8.0f, 0.0f, 0.0f), glm::vec3(0.6f, 1.25f, 1.0f), NavPassageComponent{ .Key = "Shed" }).GetUUID();
			Entity hatch = Test::AddNavLink(scene, "Hatch", glm::vec3(6.0f, 0.0f, 4.5f), glm::vec3(10.0f, 0.0f, 4.5f), NavLinkComponent{ .Kind = "Ladder" });
			hatch.AddComponent<NavPassageComponent>(NavPassageComponent{ .HalfExtents = glm::vec3(0.01f, 1.0f, 0.01f), .Key = "Hatch" });
			house.Hatch = hatch.GetUUID();
			static_cast<void>(
				Test::AddNavLink(scene, "Chute", glm::vec3(10.0f, 0.0f, -4.5f), glm::vec3(6.0f, 0.0f, -4.5f), NavLinkComponent{ .Bidirectional = false, .Kind = "Chute" }));
			house.Mesh = Test::BakeNavigationScene(scene, assets.GetManager());
			return house;
		}

		Scope<NavigationWorld> CreateWorld(const NavMeshData& mesh)
		{
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(mesh);
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		// Sets the passage of `entity` open or closed, keeping its key and the others' states.
		void SetOpen(NavigationWorld& world, UUID entity, bool open)
		{
			std::vector<NavigationPassageState> states;
			for (size_t passage = 0; passage < world.GetPassageCount(); ++passage)
				states.push_back(NavigationPassageState{ .Open = world.IsPassageOpen(passage), .Key = std::string(world.GetPassageKey(passage)) });
			const std::optional<size_t> entry = world.FindPassage(entity);
			REQUIRE(entry.has_value());
			states[*entry].Open = open;
			static_cast<void>(world.SetPassageStates(states));
		}

		// Every passage closed, each with the key its NavPassage holds in the house.
		void CloseAll(NavigationWorld& world, const House& house)
		{
			std::vector<NavigationPassageState> states(world.GetPassageCount(), NavigationPassageState{ .Open = false });
			for (const auto& [entity, key] : { std::pair(house.Front, "Inn"), std::pair(house.Back, "Inn"), std::pair(house.Shed, "Shed"), std::pair(house.Hatch, "Hatch") })
				states[*world.FindPassage(entity)].Key = key;
			static_cast<void>(world.SetPassageStates(states));
		}

		const glm::vec3 West(-6.0f, 0.0f, 0.0f);
		const glm::vec3 Middle(4.0f, 0.0f, 0.0f);
		const glm::vec3 Inside(10.0f, 0.0f, 0.0f); // in the shed

	}

	TEST_SUITE("Navigation")
	{
		// The walking filter: a closed passage is a wall to the search, to Raycast's walk, to MoveAlongSurface and to a random
		// point's spread round a center; opened, each crosses it.
		TEST_CASE("NavigationWorld: a closed passage walls FindPath, Raycast, MoveAlongSurface and RandomPoint's spread, and opening it lets them through")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			REQUIRE(world->GetPassageCount() == 4);
			CHECK(world->IsPassageOpen(*world->FindPassage(house.Front)));
			CloseAll(*world, house);
			const std::optional<NavigationPath> walled = world->FindPath(Small, West, Middle, AnyCorners);
			REQUIRE(walled.has_value());
			CHECK_FALSE(walled->Complete);
			CHECK_FALSE(walled->Cut);
			const glm::vec3 before(-1.2f, 0.0f, -3.0f);
			const glm::vec3 beyond(1.2f, 0.0f, -3.0f);
			const std::optional<NavigationRaycast> blocked = world->Raycast(Small, before, beyond);
			REQUIRE(blocked.has_value());
			CHECK_FALSE(blocked->Clear);
			const std::optional<glm::vec3> stopped = world->MoveAlongSurface(Small, before, beyond);
			REQUIRE(stopped.has_value());
			CHECK(stopped->x < -0.5f);
			Random closedDraws(0x73);
			for (int draw = 0; draw < 64; ++draw)
			{
				const std::optional<glm::vec3> point = world->FindRandomPointAround(Small, glm::vec3(-1.5f, 0.0f, -3.0f), 3.0f, closedDraws);
				REQUIRE(point.has_value());
				CHECK(point->x < 0.7f);
			}

			SetOpen(*world, house.Front, true);
			const std::optional<NavigationPath> open = world->FindPath(Small, West, Middle, AnyCorners);
			REQUIRE(open.has_value());
			CHECK(open->Complete);
			const std::optional<NavigationRaycast> clear = world->Raycast(Small, before, beyond);
			REQUIRE(clear.has_value());
			CHECK(clear->Clear);
			const std::optional<glm::vec3> moved = world->MoveAlongSurface(Small, before, beyond);
			REQUIRE(moved.has_value());
			CHECK(moved->x > 1.0f);
			Random openDraws(0x73);
			bool through = false;
			for (int draw = 0; draw < 64; ++draw)
				through = through || world->FindRandomPointAround(Small, glm::vec3(-1.5f, 0.0f, -3.0f), 3.0f, openDraws)->x > 0.7f;
			CHECK(through);
		}

		// The access masks: a key passes the closed passages holding it; Avoid (by key) and AvoidPassages (by entity) keep a
		// walk out of an open passage; an unknown key or entity adds nothing.
		TEST_CASE("NavigationWorld: a key passes a closed passage, and Avoid and AvoidPassages keep a query out of an open one")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			CloseAll(*world, house);
			const std::vector<std::string> inn = { "Inn" };
			const NavigationPassageAccess keyed = world->MakePassageAccess(inn, {}, {});
			NavigationQueryOptions options{ .Access = &keyed };
			const std::optional<NavigationPath> withKey = world->FindPath(Small, West, Middle, AnyCorners, options);
			REQUIRE(withKey.has_value());
			CHECK(withKey->Complete);
			CHECK(world->IsReachable(Small, West, Middle, options) == std::optional<bool>(true));
			const std::vector<std::string> unknown = { "Cellar" };
			const NavigationPassageAccess other = world->MakePassageAccess(unknown, unknown, std::vector<UUID>{ UUID(0x77) });
			options.Access = &other;
			CHECK_FALSE(world->FindPath(Small, West, Middle, AnyCorners, options)->Complete);

			// Both inn doors open: avoiding the key "Inn" walls both, avoiding the Front entity leaves the Back.
			SetOpen(*world, house.Front, true);
			SetOpen(*world, house.Back, true);
			const NavigationPassageAccess avoidInn = world->MakePassageAccess({}, inn, {});
			options.Access = &avoidInn;
			CHECK_FALSE(world->FindPath(Small, West, Middle, AnyCorners, options)->Complete);
			CHECK(world->IsReachable(Small, West, Middle, options) == std::optional<bool>(false));
			const std::vector<UUID> front = { house.Front };
			const NavigationPassageAccess avoidFront = world->MakePassageAccess({}, {}, front);
			options.Access = &avoidFront;
			const std::optional<NavigationPath> around = world->FindPath(Small, West, Middle, AnyCorners, options);
			REQUIRE(around.has_value());
			CHECK(around->Complete);
			REQUIRE(around->Passages.size() == 1);
			CHECK(world->GetPassage(around->Passages[0].Passage).Entity == house.Back);
			// A key the access both holds and avoids: avoided.
			const NavigationPassageAccess both = world->MakePassageAccess(inn, inn, {});
			options.Access = &both;
			CHECK_FALSE(world->FindPath(Small, West, Middle, AnyCorners, options)->Complete);
		}

		// Locating ignores the passages: the goal in the closed shed is found where it is (FindClosestPoint), so FindPath gives
		// the partial path to the door, not complete and not cut, and IsReachable says no.
		TEST_CASE("NavigationWorld: a goal behind a closed passage is unreachable, not cut, and its end is not moved")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			CloseAll(*world, house);
			const std::optional<glm::vec3> goal = world->FindClosestPoint(Small, Inside, 2.0f);
			REQUIRE(goal.has_value());
			CHECK(goal->x > 8.5f);
			const std::optional<NavigationPath> path = world->FindPath(Small, Middle, Inside, AnyCorners);
			REQUIRE(path.has_value());
			CHECK_FALSE(path->Complete);
			CHECK_FALSE(path->Cut);
			CHECK(path->Corners.back().x < 8.0f);
			CHECK(world->IsReachable(Small, Middle, Inside) == std::optional<bool>(false));
			// The chute leads out of the shed, one way: from inside, the middle room is reachable.
			CHECK(world->IsReachable(Small, Inside, Middle) == std::optional<bool>(true));
			CHECK(world->FindPath(Small, Inside, Middle, AnyCorners)->Complete);
			// An end more than 2 m from the mesh has no point: nullopt.
			CHECK_FALSE(world->IsReachable(Small, Middle, glm::vec3(4.0f, 9.0f, 0.0f)).has_value());
		}

		// A walk passes the passage its start lies in, whatever its state: an agent caught in a closing doorway leaves it
		// either way, by FindPath, IsReachable, MoveAlongSurface and Raycast.
		TEST_CASE("NavigationWorld: a start inside a closed passage leaves it either way")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			CloseAll(*world, house);
			const glm::vec3 doorway(0.0f, 0.0f, -3.0f);
			for (const glm::vec3& side : { glm::vec3(-3.0f, 0.0f, -3.0f), glm::vec3(3.0f, 0.0f, -3.0f) })
			{
				CAPTURE(side.x);
				const std::optional<NavigationPath> path = world->FindPath(Small, doorway, side, AnyCorners);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
				CHECK(world->IsReachable(Small, doorway, side) == std::optional<bool>(true));
				const std::optional<glm::vec3> moved = world->MoveAlongSurface(Small, doorway, side);
				REQUIRE(moved.has_value());
				CHECK(std::abs(moved->x - side.x) < 0.05f);
				CHECK(world->Raycast(Small, doorway, side)->Clear);
			}
			// Beyond the doorway's own passage the other walls stand: the shed's closed door is not passed.
			CHECK(world->IsReachable(Small, doorway, glm::vec3(-3.0f, 0.0f, 3.0f)) == std::optional<bool>(true));
			CHECK(world->IsReachable(Small, doorway, glm::vec3(3.0f, 0.0f, 3.0f)) == std::optional<bool>(true));
			CHECK(world->IsReachable(Small, doorway, Inside) == std::optional<bool>(false));
		}

		// FindPath lists, in corridor order, each passage its corridor crosses (once a run), with the last corner before it and
		// whether it was open; a closed one crossed with its key is listed closed.
		TEST_CASE("NavigationWorld: FindPath lists the passages its corridor crosses in order, with the corner before each")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			CloseAll(*world, house);
			SetOpen(*world, house.Back, true);
			const std::vector<std::string> shed = { "Shed" };
			const NavigationPassageAccess keyed = world->MakePassageAccess(shed, {}, std::vector<UUID>{ house.Hatch });
			const NavigationQueryOptions options{ .Access = &keyed };
			const std::optional<NavigationPath> path = world->FindPath(Small, glm::vec3(-6.0f, 0.0f, 4.0f), Inside, AnyCorners, options);
			REQUIRE(path.has_value());
			REQUIRE(path->Complete);
			REQUIRE(path->Passages.size() == 2);
			CHECK(world->GetPassage(path->Passages[0].Passage).Entity == house.Back);
			CHECK(path->Passages[0].Open);
			CHECK(world->GetPassage(path->Passages[1].Passage).Entity == house.Shed);
			CHECK_FALSE(path->Passages[1].Open);
			CHECK(path->Passages[0].Corner <= path->Passages[1].Corner);
			// Each corner before its passage lies on the near side of the passage's wall.
			CHECK(path->Corners[path->Passages[0].Corner].x <= 0.6f);
			CHECK(path->Corners[path->Passages[1].Corner].x <= 8.6f);
			CHECK(path->Passages[1].Corner + 1 < path->Corners.size());
			// A path that crosses none lists none.
			const std::optional<NavigationPath> inside = world->FindPath(Small, West, glm::vec3(-8.0f, 0.0f, 3.0f), AnyCorners);
			REQUIRE(inside.has_value());
			CHECK(inside->Passages.empty());
		}

		// A NavLink on a passage's entity is flagged as its passage's: closed, the ladder into the shed is a wall too, open (or
		// with its key) a path takes it and lists both the link and the passage.
		TEST_CASE("NavigationWorld: a link on a passage closes with it")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			CloseAll(*world, house);
			CHECK(world->IsReachable(Small, Middle, Inside) == std::optional<bool>(false));
			CHECK_FALSE(world->FindPath(Small, Middle, Inside, AnyCorners)->Complete);
			SetOpen(*world, house.Hatch, true);
			const std::optional<NavigationPath> ladder = world->FindPath(Small, Middle, Inside, AnyCorners);
			REQUIRE(ladder.has_value());
			CHECK(ladder->Complete);
			REQUIRE(ladder->Crossings.size() == 1);
			CHECK(world->GetLink(ladder->Crossings[0].Link).Kind == "Ladder");
			REQUIRE(ladder->Passages.size() == 1);
			CHECK(world->GetPassage(ladder->Passages[0].Passage).Entity == house.Hatch);
			CHECK(world->IsReachable(Small, Middle, Inside) == std::optional<bool>(true));
			SetOpen(*world, house.Hatch, false);
			const std::vector<std::string> hatch = { "Hatch" };
			const NavigationPassageAccess keyed = world->MakePassageAccess(hatch, {}, {});
			CHECK(world->IsReachable(Small, Middle, Inside, NavigationQueryOptions{ .Access = &keyed }) == std::optional<bool>(true));
		}

		// Seeded pairs: IsReachable (the graph, or with MinY a polygon walk) agrees with FindPath's Complete wherever no cap cut
		// the search, under random passage states, keys, avoided keys and passages, the one-way chute and MinY on the ramp.
		TEST_CASE("NavigationWorld: IsReachable agrees with FindPath under keys, avoidances, one-way links and MinY")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			const std::vector<std::string> keys = { "Inn", "Shed", "Hatch" };
			const std::vector<UUID> entities = { house.Front, house.Back, house.Shed, house.Hatch };
			Random random(0x7373);
			size_t compared = 0;
			size_t reachable = 0;
			for (int pair = 0; pair < 400; ++pair)
			{
				CAPTURE(pair);
				std::vector<NavigationPassageState> states;
				for (size_t passage = 0; passage < world->GetPassageCount(); ++passage)
					states.push_back(NavigationPassageState{ .Open = random.NextFloat() < 0.5f, .Key = keys[random.NextU32() % keys.size()] });
				static_cast<void>(world->SetPassageStates(states));
				std::vector<std::string> held;
				std::vector<std::string> avoided;
				std::vector<UUID> avoidedPassages;
				for (const std::string& key : keys)
				{
					if (random.NextFloat() < 0.3f)
						held.push_back(key);
					if (random.NextFloat() < 0.15f)
						avoided.push_back(key);
				}
				for (const UUID entity : entities)
				{
					if (random.NextFloat() < 0.15f)
						avoidedPassages.push_back(entity);
				}
				const NavigationPassageAccess access = world->MakePassageAccess(held, avoided, avoidedPassages);
				NavigationQueryOptions options{ .Access = &access };
				if (random.NextFloat() < 0.3f)
					options.MinY = -0.1f + 1.2f * random.NextFloat();
				const std::optional<glm::vec3> from = world->FindRandomPoint(Small, random);
				const std::optional<glm::vec3> to = world->FindRandomPoint(Small, random);
				REQUIRE(from.has_value());
				REQUIRE(to.has_value());
				const std::optional<bool> answer = world->IsReachable(Small, *from, *to, options);
				const std::optional<NavigationPath> path = world->FindPath(Small, *from, *to, AnyCorners, options);
				REQUIRE(answer.has_value() == path.has_value());
				if (!path.has_value() || path->Cut)
					continue;
				++compared;
				reachable += *answer ? 1 : 0;
				CHECK(*answer == path->Complete);
			}
			// Both answers occur often enough for the agreement to mean something.
			CHECK(compared > 300);
			CHECK(reachable > 50);
			CHECK(compared - reachable > 50);
		}

		// The graph's two levels (decision 3J item 6): rebuilding every tile's level with its top-level edges, one tile at a time
		// in reverse order, and rebuilding one tile alone, give the graph Create built whole, over tiles a passage and a link
		// cross.
		TEST_CASE("NavigationWorld: the reachability graph built tile by tile, and one tile's level rebuilt with its top-level edges, equals the graph built whole")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// The hall across the tile border at x = 51.2 m, a wall on the border with its doorway's passage, a door within tile 0
			// and a link from tile 0 into tile 1 on a passage.
			static_cast<void>(Test::AddNavigationHall(scene, 40.0f, 62.0f));
			Test::AddNavigationWall(scene, "Border", 51.2f, -1.0f, 1.0f);
			Test::AddNavigationWall(scene, "Inner", 46.0f, 2.0f, 4.0f);
			static_cast<void>(Test::AddNavPassage(scene, "BorderDoor", glm::vec3(51.2f, 0.0f, 0.0f), glm::vec3(0.6f, 1.25f, 1.0f)));
			static_cast<void>(Test::AddNavPassage(scene, "InnerDoor", glm::vec3(46.0f, 0.0f, 3.0f), glm::vec3(0.6f, 1.25f, 1.0f)));
			Entity bridge = Test::AddNavLink(scene, "Bridge", glm::vec3(49.0f, 0.0f, -4.5f), glm::vec3(54.0f, 0.0f, -4.5f), NavLinkComponent{ .Kind = "Bridge" });
			bridge.AddComponent<NavPassageComponent>(NavPassageComponent{ .HalfExtents = glm::vec3(0.01f, 1.0f, 0.01f) });
			const NavMeshData mesh = Test::BakeNavigationScene(scene, assets.GetManager());
			Scope<NavigationWorld> whole = CreateWorld(mesh);
			const NavigationReachabilityGraph expected = whole->DescribeReachability(Small);
			REQUIRE(expected.Tiles.size() >= 2);
			REQUIRE_FALSE(expected.Edges.empty());
			size_t passageNodes = 0;
			size_t linkNodes = 0;
			for (const NavigationReachabilityTile& tile : expected.Tiles)
			{
				for (const NavigationReachabilityNode& node : tile.Nodes)
				{
					passageNodes += node.Kind == NavigationReachabilityNodeKind::Passage ? 1 : 0;
					linkNodes += node.Kind == NavigationReachabilityNodeKind::Link ? 1 : 0;
				}
			}
			// The border door's polygons in both tiles, the inner door's in one, the bridge's link node a passage's.
			CHECK(passageNodes >= 3);
			CHECK(linkNodes >= 1);

			Scope<NavigationWorld> rebuilt = CreateWorld(mesh);
			for (auto tile = expected.Tiles.rbegin(); tile != expected.Tiles.rend(); ++tile)
				rebuilt->RebuildReachabilityTile(Small, tile->X, tile->Z);
			CHECK(rebuilt->DescribeReachability(Small) == expected);
			Scope<NavigationWorld> one = CreateWorld(mesh);
			one->RebuildReachabilityTile(Small, expected.Tiles.front().X, expected.Tiles.front().Z);
			one->RebuildReachabilityTile(Small, 99, 99);
			CHECK(one->DescribeReachability(Small) == expected);
		}

		// A world's passages start open with empty keys; SetPassageStates returns the entries whose open state or key changed,
		// in table order; FindPassage finds an entry by its entity.
		TEST_CASE("NavigationWorld: SetPassageStates returns the passages whose state or key changed, in table order")
		{
			const House house = BakeHouse();
			Scope<NavigationWorld> world = CreateWorld(house.Mesh);
			REQUIRE(world->GetPassageCount() == 4);
			for (size_t passage = 0; passage < world->GetPassageCount(); ++passage)
			{
				CHECK(world->IsPassageOpen(passage));
				CHECK(world->GetPassageKey(passage).empty());
				CHECK(world->FindPassage(world->GetPassage(passage).Entity) == std::optional<size_t>(passage));
			}
			CHECK_FALSE(world->FindPassage(UUID(0x99)).has_value());
			std::vector<NavigationPassageState> states(4);
			states[1].Open = false;
			states[3].Key = "Spare";
			CHECK(world->SetPassageStates(states) == std::vector<size_t>{ 1, 3 });
			CHECK(world->SetPassageStates(states).empty());
			CHECK_FALSE(world->IsPassageOpen(1));
			CHECK(world->GetPassageKey(3) == "Spare");
			states[3].Key.clear();
			CHECK(world->SetPassageStates(states) == std::vector<size_t>{ 3 });
		}
	}

}
