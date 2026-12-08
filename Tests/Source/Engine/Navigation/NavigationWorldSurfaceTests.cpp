#include "TestsPCH.h"
#include "Engine/Navigation/NavigationWorld.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/BinaryWriter.h"
#include "Engine/Core/Hash.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Support/AssetTestFixture.h"
#include "Support/NavigationTestScene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// M62's navigation queries (Navigation/NavigationWorld.h; Docs/Decisions/0083-m62-wildlife-crowds.md decisions 3C and 3E): the
// crowd's surface move on the shared arena and beach, and FindPath's detour round obstacles, its node pool sized to a
// gridded mesh and its cut, on the hand-made floor and walled grid (Support/NavigationTestScene.h). A file of its own
// beside NavigationWorldTests.cpp.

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

		// The smallest XZ distance from a point along `corners` (sampled every 5 cm) to the footprint of the box at `center`
		// with `halfExtents` (x, y, z; y unused): 0 when the path enters it.
		float GetFootprintClearance(const std::vector<glm::vec3>& corners, const glm::vec3& center, const glm::vec3& halfExtents)
		{
			float clearance = std::numeric_limits<float>::max();
			for (size_t index = 0; index + 1 < corners.size(); ++index)
			{
				const glm::vec3 from = corners[index];
				const glm::vec3 to = corners[index + 1];
				const int samples = static_cast<int>(glm::length(to - from) / 0.05f) + 1;
				for (int sample = 0; sample <= samples; ++sample)
				{
					const glm::vec3 point = from + (to - from) * (static_cast<float>(sample) / static_cast<float>(samples));
					const glm::vec2 outside = glm::max(glm::abs(glm::vec2(point.x - center.x, point.z - center.z)) - glm::vec2(halfExtents.x, halfExtents.z), glm::vec2(0.0f));
					clearance = std::min(clearance, glm::length(outside));
				}
			}
			return clearance;
		}

		// The smallest XZ distance from a point along `corners` (sampled every 5 cm) to `center`.
		float GetPathDistance(const std::vector<glm::vec3>& corners, const glm::vec3& center)
		{
			return GetFootprintClearance(corners, center, glm::vec3(0.0f));
		}

		// M62's walled grid (Support/NavigationTestScene.h): column 90 a wall below row 176, so a path from one side to the
		// other goes round its end and A* floods the first side (about 15,800 squares) on the way.
		constexpr uint16_t WallColumn = 90;
		constexpr uint16_t WallGap = 176;

		NavMeshData MakeWallMesh()
		{
			return Test::MakeWalledGridMesh([](uint16_t column, uint16_t row)
			{
				return column == WallColumn && row < WallGap;
			});
		}

		// The XXH64 of FindPath's answers on the walled grid between fixed points whose searches stay within 8,192 nodes (both
		// ends on one side of the wall, or across it near its gap), under two corner caps: every corner's bits, Complete, Cut
		// and the corner count.
		uint64_t DigestShortPaths(NavigationWorld& world)
		{
			BinaryWriter digest;
			const std::array<std::pair<glm::vec2, glm::vec2>, 6> ends = { std::pair(glm::vec2(2.0f, 2.0f), glm::vec2(60.0f, 40.0f)),
				std::pair(glm::vec2(10.0f, 150.0f), glm::vec2(80.0f, 3.0f)), std::pair(glm::vec2(120.0f, 20.0f), glm::vec2(170.0f, 170.0f)),
				std::pair(glm::vec2(85.0f, 178.0f), glm::vec2(95.0f, 170.0f)), std::pair(glm::vec2(30.0f, 30.0f), glm::vec2(31.0f, 31.0f)),
				std::pair(glm::vec2(89.0f, 100.0f), glm::vec2(89.0f, 175.0f)) };
			for (const auto& [from, to] : ends)
			{
				for (const size_t corners : { size_t{ 256 }, size_t{ 3 } })
				{
					const std::optional<NavigationPath> path = world.FindPath(0, Test::GetWalledGridPoint(from.x, from.y), Test::GetWalledGridPoint(to.x, to.y), corners);
					digest.WriteU8(path.has_value() ? 1 : 0);
					if (!path.has_value())
						continue;
					digest.WriteU8(path->Complete ? 1 : 0);
					digest.WriteU8(path->Cut ? 1 : 0);
					digest.WriteU32(static_cast<uint32_t>(path->Corners.size()));
					for (const glm::vec3& corner : path->Corners)
					{
						digest.WriteF32(corner.x);
						digest.WriteF32(corner.y);
						digest.WriteF32(corner.z);
					}
				}
			}
			return XXH64(digest.TakeBuffer());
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

		TEST_CASE("NavigationWorld: a path with AroundObstacles goes round a box obstacle it would cross, on its walkable side")
		{
			// The flat square of one tile from the origin (agent type "Grid", radius 0.4 m): a parked box across the straight
			// path, its -Z way round (the shorter) off the mesh's -Z edge, so the path takes the +Z way.
			Scope<NavigationWorld> world = CreateWorld(Test::MakeGriddedTestMesh(0, 0, 1, false));
			constexpr float Radius = 0.4f;
			NavigationObstacle buggy;
			buggy.Shape = NavigationObstacleShape::Box;
			buggy.Center = glm::vec2(15.0f, 1.6f);
			buggy.MinY = -1.0f;
			buggy.MaxY = 1.0f;
			buggy.HalfExtents = glm::vec2(1.0f, 1.5f);
			const glm::vec3 from(10.0f, 0.0f, 1.2f);
			const glm::vec3 to(20.0f, 0.0f, 1.2f);
			const std::optional<NavigationPath> straight = world->FindPath(0, from, to, 256);
			REQUIRE(straight.has_value());
			REQUIRE(straight->Corners.size() == 2);
			const std::optional<NavigationPath> round = world->FindPath(0, from, to, 256, NavigationQueryOptions{ .Obstacles = std::span(&buggy, 1) });
			REQUIRE(round.has_value());
			CHECK(round->Complete);
			CHECK_FALSE(round->Cut);
			REQUIRE(round->Corners.size() == 4);
			CHECK(round->Corners.front() == straight->Corners.front());
			CHECK(round->Corners.back() == straight->Corners.back());
			// Round the +Z side, at the grown box's corners, never inside the box grown by the agent's radius.
			for (size_t corner = 1; corner + 1 < round->Corners.size(); ++corner)
			{
				CHECK(round->Corners[corner].z == doctest::Approx(1.6f + 1.5f + Radius));
				CHECK(std::abs(round->Corners[corner].x - 15.0f) == doctest::Approx(1.0f + Radius));
			}
			CHECK(GetFootprintClearance(round->Corners, glm::vec3(15.0f, 0.0f, 1.6f), glm::vec3(1.0f, 1.0f, 1.5f)) >= Radius - 1.0e-3f);
			// A start or a goal within the grown box but outside the box (an agent narrower than its agent type, a path
			// re-planned from the way round, a goal next to the box) goes round it too (the W62.2 review, finding 1).
			const glm::vec3 margin(14.9f, 0.0f, 3.45f);
			const glm::vec3 midway = (round->Corners[1] + round->Corners[2]) * 0.5f;
			const std::array<std::pair<glm::vec3, glm::vec3>, 4> replans = { std::pair(margin, to), std::pair(round->Corners[1], to), std::pair(midway, to),
				std::pair(from, glm::vec3(16.2f, 0.0f, 1.6f)) };
			for (const auto& [start, goal] : replans)
			{
				const std::optional<NavigationPath> replanned = world->FindPath(0, start, goal, 256, NavigationQueryOptions{ .Obstacles = std::span(&buggy, 1) });
				REQUIRE(replanned.has_value());
				CHECK(replanned->Complete);
				CHECK(GetFootprintClearance(replanned->Corners, glm::vec3(15.0f, 0.0f, 1.6f), glm::vec3(1.0f, 1.0f, 1.5f)) > 0.0f);
			}
			// A start inside the box itself (an agent standing in it) takes no detour.
			const glm::vec3 inside(15.5f, 0.0f, 1.6f);
			const std::optional<NavigationPath> plain = world->FindPath(0, inside, to, 256);
			const std::optional<NavigationPath> stuck = world->FindPath(0, inside, to, 256, NavigationQueryOptions{ .Obstacles = std::span(&buggy, 1) });
			REQUIRE(plain.has_value());
			REQUIRE(stuck.has_value());
			CHECK(stuck->Corners == plain->Corners);
			// An end on a corner of the grown box, the other inside the outline on that corner's other side: the leg already runs
			// outside the corner, so it keeps no detour, both ways (the W62.3 review, finding 1). A box in the open, whose outline's
			// corners lie inside the squares, and the +Z way round it gives the corner.
			NavigationObstacle open = buggy;
			open.Center = glm::vec2(15.0f, 20.0f);
			const std::optional<NavigationPath> over = world->FindPath(0, glm::vec3(10.0f, 0.0f, 20.2f), glm::vec3(20.0f, 0.0f, 20.2f), 256,
				NavigationQueryOptions{ .Obstacles = std::span(&open, 1) });
			REQUIRE(over.has_value());
			REQUIRE(over->Corners.size() == 4);
			const glm::vec3 vertex = over->Corners[2];
			CHECK(vertex.x == doctest::Approx(16.4f));
			CHECK(vertex.z == doctest::Approx(21.9f));
			const glm::vec3 beside(15.0f, 0.0f, 21.7f);
			for (const auto& [start, goal] : { std::pair(vertex, beside), std::pair(beside, vertex) })
			{
				const std::optional<NavigationPath> along = world->FindPath(0, start, goal, 256, NavigationQueryOptions{ .Obstacles = std::span(&open, 1) });
				REQUIRE(along.has_value());
				CHECK(along->Complete);
				CHECK(along->Corners.size() == 2);
			}
			// A cylinder in the way: the way round its octagon, clear of the cylinder by the radius.
			NavigationObstacle post;
			post.Center = glm::vec2(15.0f, 30.0f);
			post.MinY = -1.0f;
			post.MaxY = 1.0f;
			post.Radius = 0.6f;
			const std::optional<NavigationPath> rounded =
				world->FindPath(0, glm::vec3(10.0f, 0.0f, 30.1f), glm::vec3(20.0f, 0.0f, 30.1f), 256, NavigationQueryOptions{ .Obstacles = std::span(&post, 1) });
			REQUIRE(rounded.has_value());
			CHECK(rounded->Complete);
			CHECK(rounded->Corners.size() > 2);
			for (const glm::vec3& corner : rounded->Corners)
				CHECK(glm::length(glm::vec2(corner.x - 15.0f, corner.z - 30.0f)) >= 1.0f - 1.0e-3f);
			// An obstacle whose span lies above the path's is not in its way.
			NavigationObstacle bridge = buggy;
			bridge.MinY = 5.0f;
			bridge.MaxY = 6.0f;
			const std::optional<NavigationPath> under = world->FindPath(0, from, to, 256, NavigationQueryOptions{ .Obstacles = std::span(&bridge, 1) });
			REQUIRE(under.has_value());
			CHECK(under->Corners == straight->Corners);
		}

		TEST_CASE("NavigationWorld: a leg whose ends lie beside one side of a cylinder's grown octagon keeps its straight line")
		{
			// The W62.3 review, finding 2, an accepted limit (Docs/Backlog.md §6, the detour's row): two ends just outside a 2 m
			// cylinder, both nearest the same edge of its grown octagon (agent type "Grid", 0.4 m), take no detour, and their
			// straight leg passes inside the cylinder by less than 8 % of its radius.
			Scope<NavigationWorld> world = CreateWorld(Test::MakeGriddedTestMesh(0, 0, 1, false));
			constexpr float Radius = 2.0f;
			const glm::vec3 center(32.0f, 0.0f, 32.0f);
			NavigationObstacle rock;
			rock.Center = glm::vec2(center.x, center.z);
			rock.MinY = -1.0f;
			rock.MaxY = 1.0f;
			rock.Radius = Radius;
			// 2.05 m from the centre at about 2 and 43 degrees, either side of the octagon edge between 0 and 45 degrees.
			const glm::vec3 from = center + glm::vec3(2.0487f, 0.0f, 0.0715f);
			const glm::vec3 to = center + glm::vec3(1.4993f, 0.0f, 1.3981f);
			const std::optional<NavigationPath> leg = world->FindPath(0, from, to, 256, NavigationQueryOptions{ .Obstacles = std::span(&rock, 1) });
			REQUIRE(leg.has_value());
			CHECK(leg->Complete);
			REQUIRE(leg->Corners.size() == 2);
			const float closest = GetPathDistance(leg->Corners, center);
			CHECK(closest < Radius);
			CHECK(closest > 0.92f * Radius);
		}

		TEST_CASE("NavigationWorld: a detour whose corners are not walkable leaves the path as it was")
		{
			Scope<NavigationWorld> world = CreateWorld(Test::MakeGriddedTestMesh(0, 0, 1, false));
			// A box across the whole square: both ways round lie off the mesh.
			NavigationObstacle wall;
			wall.Shape = NavigationObstacleShape::Box;
			wall.Center = glm::vec2(15.0f, 1.2f);
			wall.MinY = -1.0f;
			wall.MaxY = 1.0f;
			wall.HalfExtents = glm::vec2(1.0f, 70.0f);
			const glm::vec3 from(10.0f, 0.0f, 1.2f);
			const glm::vec3 to(20.0f, 0.0f, 1.2f);
			const std::optional<NavigationPath> straight = world->FindPath(0, from, to, 256);
			const std::optional<NavigationPath> blocked = world->FindPath(0, from, to, 256, NavigationQueryOptions{ .Obstacles = std::span(&wall, 1) });
			REQUIRE(straight.has_value());
			REQUIRE(blocked.has_value());
			CHECK(blocked->Corners == straight->Corners);
			CHECK(blocked->Complete);
			// A corner cap too small for the way round leaves it too.
			NavigationObstacle buggy = wall;
			buggy.HalfExtents = glm::vec2(1.0f, 1.0f);
			const std::optional<NavigationPath> capped = world->FindPath(0, from, to, 3, NavigationQueryOptions{ .Obstacles = std::span(&buggy, 1) });
			REQUIRE(capped.has_value());
			CHECK(capped->Corners == straight->Corners);
		}

		TEST_CASE("NavigationWorld: a detour before a link shifts its crossing onto the link's own corners, and never splits the link")
		{
			// The W62.2 review, finding 3(a): the ridge's two terraces, 2 m apart in height at x = 64 m, and a Leap across the ledge.
			const NavMeshData mesh = BakeScene([](Scene& scene)
			{
				static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 64.0f, 128.0f }));
				static_cast<void>(Test::AddNavLink(scene, "Leap", glm::vec3(62.0f, 0.0f, 7.0f), glm::vec3(66.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" }));
			});
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const glm::vec3 from(10.0f, 0.0f, 7.0f);
			const glm::vec3 to(100.0f, 2.0f, 7.0f);
			const std::optional<NavigationPath> plain = world->FindPath(0, from, to, 256);
			REQUIRE(plain.has_value());
			REQUIRE(plain->Complete);
			REQUIRE(plain->Crossings.size() == 1);
			const size_t link = plain->Crossings[0].Corner;
			// A box on the lower terrace across the way to the link.
			std::array<NavigationObstacle, 2> boxes{};
			boxes[0].Shape = NavigationObstacleShape::Box;
			boxes[0].Center = glm::vec2(30.0f, 7.0f);
			boxes[0].MinY = -1.0f;
			boxes[0].MaxY = 3.0f;
			boxes[0].HalfExtents = glm::vec2(1.0f, 1.5f);
			const std::optional<NavigationPath> round = world->FindPath(0, from, to, 256, NavigationQueryOptions{ .Obstacles = std::span(boxes.data(), 1) });
			REQUIRE(round.has_value());
			CHECK(round->Complete);
			REQUIRE(round->Crossings.size() == 1);
			REQUIRE(round->Corners.size() > plain->Corners.size());
			const size_t inserted = round->Corners.size() - plain->Corners.size();
			CHECK(round->Crossings[0].Corner == link + inserted);
			CHECK(round->Corners[round->Crossings[0].Corner] == plain->Corners[link]);
			CHECK(round->Corners[round->Crossings[0].Corner + 1] == plain->Corners[link + 1]);
			// A second box across the link's own segment: the leap keeps its two corners, side by side.
			boxes[1] = boxes[0];
			boxes[1].Center = glm::vec2(64.0f, 7.0f);
			const std::optional<NavigationPath> both = world->FindPath(0, from, to, 256, NavigationQueryOptions{ .Obstacles = std::span(boxes) });
			REQUIRE(both.has_value());
			REQUIRE(both->Crossings.size() == 1);
			CHECK(both->Crossings[0].Corner == round->Crossings[0].Corner);
			CHECK(both->Corners == round->Corners);
		}

		TEST_CASE("NavigationWorld: a detour whose way round a Raycast finds blocked takes the other way")
		{
			// The W62.2 review, finding 3(b): a wall of squares at column 60 (x 15 to 15.25 m) from row 34 (z 8.5 m) to row 60,
			// and a box below it across the path along z = 8 m. The shorter +Z way round (z = 8.6 m) has its corners on open
			// squares, but its segment crosses the wall's first square, so the path takes the -Z way (z = 7.2 m).
			Scope<NavigationWorld> world = CreateWorld(Test::MakeWalledGridMesh([](uint16_t column, uint16_t row)
			{
				return column == 60 && row >= 34 && row <= 60;
			}));
			NavigationObstacle box;
			box.Shape = NavigationObstacleShape::Box;
			box.Center = glm::vec2(15.125f, 7.9f);
			box.MinY = -1.0f;
			box.MaxY = 1.0f;
			box.HalfExtents = glm::vec2(0.5f, 0.3f);
			const glm::vec3 from(10.0f, 0.0f, 8.0f);
			const glm::vec3 to(20.0f, 0.0f, 8.0f);
			const std::optional<NavigationPath> plain = world->FindPath(0, from, to, 256);
			const std::optional<NavigationPath> path = world->FindPath(0, from, to, 256, NavigationQueryOptions{ .Obstacles = std::span(&box, 1) });
			REQUIRE(plain.has_value());
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			// The way round's two corners after the start, at the grown box's -Z side.
			REQUIRE(path->Corners.size() == plain->Corners.size() + 2);
			CHECK(path->Corners[1].z == doctest::Approx(7.2f));
			CHECK(path->Corners[2].z == doctest::Approx(7.2f));
		}

		TEST_CASE("NavigationWorld: a path takes at most 16 detours")
		{
			// The W62.2 review, finding 3(c): 17 posts across one straight path on the open square: the first 16 are gone round
			// (clear of each by the two radii) and the 17th is crossed (the path from the 16th's way round passes well within
			// the two radii of it).
			Scope<NavigationWorld> world = CreateWorld(Test::MakeGriddedTestMesh(0, 0, 1, false));
			constexpr float PostRadius = 0.2f;
			constexpr float AgentRadius = 0.4f;
			std::vector<NavigationObstacle> posts(MaxNavigationObstacleDetours + 1);
			for (size_t index = 0; index < posts.size(); ++index)
			{
				posts[index].Center = glm::vec2(5.0f + 3.0f * static_cast<float>(index), 32.0f);
				posts[index].MinY = -1.0f;
				posts[index].MaxY = 1.0f;
				posts[index].Radius = PostRadius;
			}
			const std::optional<NavigationPath> path =
				world->FindPath(0, glm::vec3(2.0f, 0.0f, 32.0f), glm::vec3(62.0f, 0.0f, 32.0f), 256, NavigationQueryOptions{ .Obstacles = std::span(posts) });
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			for (size_t index = 0; index < posts.size(); ++index)
			{
				const float distance = GetPathDistance(path->Corners, glm::vec3(posts[index].Center.x, 0.0f, posts[index].Center.y));
				if (index < MaxNavigationObstacleDetours)
					CHECK(distance >= PostRadius + AgentRadius - 1.0e-3f);
				else
					CHECK(distance < PostRadius + AgentRadius - 0.1f);
			}
		}

		TEST_CASE("NavigationWorld: a search that floods two tiles fits the pool sized to the mesh")
		{
			// The W62.2 review, finding 4: two tiles of 10,000 squares, joined by portals at x = 64 m, and a wall square in the
			// second. The search for the wall floods both tiles, the border squares entered across the border again, so it needs
			// more nodes than either tile's polygons: the pool sized to the mesh (both tiles and their border sides) holds it,
			// and it ends at the reachable square nearest the goal, not cut.
			constexpr uint16_t WallColumn2 = 3 * Test::NavTwoTileGridSide / 2;
			constexpr uint16_t WallRow2 = Test::NavTwoTileGridSide / 2;
			Scope<NavigationWorld> world = CreateWorld(Test::MakeTwoTileGridMesh([](uint16_t column, uint16_t row)
			{
				return column == WallColumn2 && row == WallRow2;
			}));
			const glm::vec3 start = Test::GetTwoTileGridPoint(2.0f, 2.0f);
			const std::optional<NavigationPath> walled = world->FindPath(0, start, Test::GetTwoTileGridPoint(static_cast<float>(WallColumn2), static_cast<float>(WallRow2)), 256);
			REQUIRE(walled.has_value());
			CHECK_FALSE(walled->Complete);
			CHECK_FALSE(walled->Cut);
			const std::optional<NavigationPath> far = world->FindPath(0, start, Test::GetTwoTileGridPoint(2.0f * static_cast<float>(Test::NavTwoTileGridSide) - 2.0f, 98.0f), 256);
			REQUIRE(far.has_value());
			CHECK(far->Complete);
			CHECK_FALSE(far->Cut);
		}

		TEST_CASE("NavigationWorld: a gridded mesh's path across more polygons than 8,192 reaches its goal")
		{
			Scope<NavigationWorld> world = CreateWorld(MakeWallMesh());
			// From one side of the wall to the other: A* floods the first side (about 15,800 squares) before the gap.
			const std::optional<NavigationPath> path = world->FindPath(0, Test::GetWalledGridPoint(5.0f, 20.0f), Test::GetWalledGridPoint(175.0f, 20.0f), 256);
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			CHECK_FALSE(path->Cut);
			// It went round the wall's end.
			CHECK(std::any_of(path->Corners.begin(), path->Corners.end(), [](const glm::vec3& corner)
			{
				return corner.z >= static_cast<float>(WallGap) * 0.25f;
			}));
		}

		// Recorded on W62.2's code before CountSearchNodes, under the 8,192-node pool (the W62.2 record): these searches complete
		// within 8,192 nodes, so the larger pool gives the same paths bit for bit.
		TEST_CASE("NavigationWorld: a path the 8,192-node pool completes is the same under the pool sized to the mesh")
		{
			Scope<NavigationWorld> world = CreateWorld(MakeWallMesh());
			CHECK(DigestShortPaths(*world) == 0x6976eb88031993f6ULL);
		}

		TEST_CASE("NavigationWorld: a path cut by a cap reports the cut, and an unreachable goal does not")
		{
			Scope<NavigationWorld> world = CreateWorld(MakeWallMesh());
			// The corner cap: the way round the wall needs more corners than 2.
			const std::optional<NavigationPath> capped = world->FindPath(0, Test::GetWalledGridPoint(5.0f, 20.0f), Test::GetWalledGridPoint(175.0f, 20.0f), 2);
			REQUIRE(capped.has_value());
			CHECK_FALSE(capped->Complete);
			CHECK(capped->Cut);
			// An unreachable goal: a wall square, joined to nothing.
			const std::optional<NavigationPath> walled = world->FindPath(0, Test::GetWalledGridPoint(5.0f, 20.0f), Test::GetWalledGridPoint(90.0f, 20.0f), 256);
			REQUIRE(walled.has_value());
			CHECK_FALSE(walled->Complete);
			CHECK_FALSE(walled->Cut);
			// A complete path is not cut.
			const std::optional<NavigationPath> open = world->FindPath(0, Test::GetWalledGridPoint(5.0f, 20.0f), Test::GetWalledGridPoint(50.0f, 60.0f), 256);
			REQUIRE(open.has_value());
			CHECK(open->Complete);
			CHECK_FALSE(open->Cut);
		}
	}

}
