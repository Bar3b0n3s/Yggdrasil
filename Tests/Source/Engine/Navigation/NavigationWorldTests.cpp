#include "TestsPCH.h"
#include "Engine/Navigation/NavigationWorld.h"

#include "EditorCore/Navigation/NavMeshBuilder.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/BinaryWriter.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Random.h"
#include "Engine/Navigation/NavigationRuntime.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Scene.h"
#include "Support/AssetTestFixture.h"
#include "Support/NavigationTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/TestData.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

// The run-time navigation mesh and its queries (Navigation/NavigationWorld.h; Docs/Decisions/0045-m30-navigation.md
// decision 10; World Tree's brief 1, "How the game will check it"), on the shared arena (Support/NavigationTestScene.h).

namespace Engine {

	namespace {

		constexpr size_t Small = 0;
		constexpr size_t Large = 1;
		constexpr size_t AnyCorners = 256;

		// The world of `mesh`.
		Scope<NavigationWorld> CreateWorld(const NavMeshData& mesh)
		{
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(mesh);
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		// The arena's bake (AddNavigationArena), with an island added when asked: a 3 x 3 m block whose top, 1.5 m above the
		// floor, no agent can climb onto (each steps at most 0.4 m).
		NavMeshData BakeArena(bool island = false)
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			static_cast<void>(Test::AddNavigationArena(fixture.GetScene()));
			if (island)
			{
				Entity block = fixture.GetScene().CreateEntity("Island");
				block.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(-8.0f, 0.5f, 8.0f);
				});
				block.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(1.5f, 1.0f, 1.5f) });
			}
			return Test::BakeNavigationScene(fixture.GetScene(), assets.GetManager());
		}

		// The smallest XZ distance from a point along `corners` (sampled every 5 cm) to the footprint of the box at `center`
		// with `halfExtents`: 0 when the path enters it.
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

		// A hand-made mesh of one agent type over a 4 x 2 m floor at y = 0 (1 m cells): two square polygons sharing the edge
		// x = 2, and, when `degenerate`, a polygon of zero area along that edge (a repeated vertex, which validation
		// accepts). With `onlyDegenerate`, the zero-area polygon is the mesh's only one.
		NavMeshData MakeHandMadeMesh(bool degenerate, bool onlyDegenerate = false)
		{
			NavMeshData mesh;
			NavMeshAgent agent;
			agent.Name = "Flat";
			agent.CellSize = 1.0f;
			agent.CellHeight = 1.0f;
			agent.TileCells = 0;
			NavMeshTile& tile = agent.Tiles.emplace_back();
			tile.BoundsMin = glm::vec3(0.0f);
			tile.BoundsMax = glm::vec3(4.0f, 1.0f, 2.0f);
			tile.Vertices = { 0, 0, 0, 2, 0, 0, 2, 0, 2, 0, 0, 2, 4, 0, 0, 4, 0, 2 };
			constexpr uint16_t N = NavMeshNullIndex;
			// Detour's winding: dtTriArea2D is positive over each polygon's fan.
			std::vector<std::vector<uint16_t>> polygons;
			std::vector<std::vector<uint16_t>> neighbours;
			if (!onlyDegenerate)
			{
				polygons.push_back({ 0, 3, 2, 1 });
				neighbours.push_back({ N, N, 1, N });
				polygons.push_back({ 1, 2, 5, 4 });
				neighbours.push_back({ 0, N, N, N });
			}
			if (degenerate || onlyDegenerate)
			{
				polygons.push_back({ 1, 2, 2 });
				neighbours.push_back({ N, N, N });
			}
			uint32_t detailBase = 0;
			uint32_t triangleBase = 0;
			for (size_t polygon = 0; polygon < polygons.size(); ++polygon)
			{
				const std::vector<uint16_t>& vertices = polygons[polygon];
				for (size_t slot = 0; slot < NavMeshMaxVerticesPerPolygon; ++slot)
					tile.Polygons.push_back(slot < vertices.size() ? vertices[slot] : N);
				for (size_t slot = 0; slot < NavMeshMaxVerticesPerPolygon; ++slot)
					tile.Polygons.push_back(slot < vertices.size() ? neighbours[polygon][slot] : N);
				tile.Areas.push_back(NavMeshWalkableArea);
				const uint32_t count = static_cast<uint32_t>(vertices.size());
				tile.DetailMeshes.insert(tile.DetailMeshes.end(), { detailBase, count, triangleBase, count - 2 });
				for (const uint16_t vertex : vertices)
					for (size_t axis = 0; axis < 3; ++axis)
						tile.DetailVertices.push_back(static_cast<float>(tile.Vertices[vertex * 3 + axis]));
				// A fan: each triangle's edge from vertex 1 to 2 is on the polygon's boundary, and so are the fan's first and last
				// edges (Recast's flags, NavMeshDetailBoundaryEdges).
				for (uint32_t corner = 2; corner < count; ++corner)
				{
					const uint8_t flags = static_cast<uint8_t>((corner == 2 ? 0x01 : 0) | 0x04 | (corner + 1 == count ? 0x10 : 0));
					tile.DetailTriangles.insert(tile.DetailTriangles.end(), { 0, static_cast<uint8_t>(corner - 1), static_cast<uint8_t>(corner), flags });
				}
				detailBase += count;
				triangleBase += count - 2;
			}
			mesh.Agents.push_back(std::move(agent));
			REQUIRE(ValidateNavMeshData(mesh).has_value());
			return mesh;
		}

		// Two tiles at 0.25 m cells (64 m tiles): tile (0, 0) one square, its +X edge a portal (MakeGriddedTestMesh's), and tile
		// (1, 0) two rectangles over x in [64, 128], the lower over z in [0, 32] m and the upper over [32, 64] m, each with its
		// -X edge a portal and not joined to the other, so tile (0, 0)'s border edge carries two links, each over its part.
		NavMeshData MakeSplitBorderMesh()
		{
			NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 2, true);
			NavMeshAgent& agent = mesh.Agents[0];
			NavMeshTile& tile = agent.Tiles[1];
			constexpr uint16_t N = NavMeshNullIndex;
			constexpr uint16_t T = static_cast<uint16_t>(NavTileCells);
			constexpr uint16_t H = static_cast<uint16_t>(NavTileCells / 2);
			constexpr uint16_t MinusX = static_cast<uint16_t>(NavMeshPortalFlag | NavMeshPortalMinusX);
			tile.Vertices = { 0, 0, 0, 0, 0, H, T, 0, H, T, 0, 0, 0, 0, T, T, 0, T };
			// The lower: vertices 0, 1, 2, 3 (its edge 0 along x = 0); the upper: 1, 4, 5, 2 (its edge 0 along x = 0).
			tile.Polygons = { 0, 1, 2, 3, N, N, MinusX, N, N, N, N, N, 1, 4, 5, 2, N, N, MinusX, N, N, N, N, N };
			tile.Areas = { NavMeshWalkableArea, NavMeshWalkableArea };
			tile.DetailMeshes = { 0, 4, 0, 2, 4, 4, 2, 2 };
			tile.DetailVertices.clear();
			for (const size_t vertex : { 0, 1, 2, 3, 1, 4, 5, 2 })
			{
				const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex);
				tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
			}
			tile.DetailTriangles = { 0, 1, 2, 0x05, 0, 2, 3, 0x14, 0, 1, 2, 0x05, 0, 2, 3, 0x14 };
			REQUIRE(ValidateNavMeshData(mesh).has_value());
			return mesh;
		}

		// The point of MakeSlopedBorderMesh's border where its surface leaves the coarse edge: the middle of x = 64 m.
		constexpr glm::vec3 SlopedBorderPoint{ 64.0f, 6.0f, 32.0f };

		// Two tiles at 0.25 m cells (64 m tiles, MakeGriddedTestMesh's squares, joined across their border when `joined`)
		// sloping up along +Z, from y = 0 at z = 0 to 16 m at z = 64 m, whose detail surface dips at their shared border: each
		// square's detail mesh adds a vertex at SlopedBorderPoint, 2 m below the coarse border edge's 8 m there, and fans three
		// triangles over it. Detour clamps an end on the border onto the coarse edge (its point-in-polygon test puts tile
		// (0, 0)'s +X edge outside).
		NavMeshData MakeSlopedBorderMesh(bool joined = true)
		{
			NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 2, joined);
			NavMeshAgent& agent = mesh.Agents[0];
			constexpr uint16_t T = static_cast<uint16_t>(NavTileCells);
			constexpr uint16_t Top = 64; // 16 m in 0.25 m cells
			for (size_t index = 0; index < agent.Tiles.size(); ++index)
			{
				NavMeshTile& tile = agent.Tiles[index];
				tile.BoundsMax.y = 16.0f;
				// The square's corners (0, 0), (0, T), (T, T) and (T, 0), those at z = T raised to the top.
				tile.Vertices = { 0, 0, 0, 0, Top, T, T, Top, T, T, 0, 0 };
				tile.DetailMeshes = { 0, 5, 0, 3 };
				tile.DetailVertices.clear();
				for (size_t vertex = 0; vertex < 4; ++vertex)
				{
					const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex);
					tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
				}
				tile.DetailVertices.insert(tile.DetailVertices.end(), { SlopedBorderPoint.x, SlopedBorderPoint.y, SlopedBorderPoint.z });
				// Tile (0, 0)'s border is its +X edge (vertices 2 to 3), tile (1, 0)'s its -X edge (0 to 1): a fan from the
				// opposite corner, each triangle flagging its edges on the square's boundary (Recast's flags).
				if (index == 0)
					tile.DetailTriangles = { 0, 1, 2, 0x05, 0, 2, 4, 0x04, 0, 4, 3, 0x14 };
				else
					tile.DetailTriangles = { 2, 3, 0, 0x05, 2, 0, 4, 0x04, 2, 4, 1, 0x14 };
			}
			REQUIRE(ValidateNavMeshData(mesh).has_value());
			return mesh;
		}

		// Appends a query's point (a presence byte, then its coordinates' bits) to a digest.
		void WriteDigestPoint(BinaryWriter& digest, const std::optional<glm::vec3>& point)
		{
			digest.WriteU8(point.has_value() ? 1 : 0);
			if (point.has_value())
			{
				for (glm::length_t axis = 0; axis < 3; ++axis)
					digest.WriteF32((*point)[axis]);
			}
		}

		// The XXH64 of every query's answer on `world` (each of `agents` agent types) from a fixed lattice of positions over
		// the 22 x 22 m square around the origin at two heights: closest points at two distances, raycasts and paths (with
		// and without a corner cap) toward three targets, and seeded random points anywhere and around each position. Every
		// float is written as its bits, so any change of a polygon, a reference's order or a filter's answer moves it.
		uint64_t DigestQueries(NavigationWorld& world, size_t agents)
		{
			BinaryWriter digest;
			const std::array<glm::vec3, 3> targets = { glm::vec3(8.0f, 2.0f, 7.0f), glm::vec3(-8.0f, 0.0f, -8.0f), glm::vec3(9.0f, 0.0f, -9.0f) };
			for (size_t agent = 0; agent < agents; ++agent)
			{
				Random random(0x5131 + agent);
				for (const float y : { 0.0f, 2.0f })
				{
					for (int row = 0; row < 9; ++row)
					{
						for (int column = 0; column < 9; ++column)
						{
							const glm::vec3 position(-11.0f + 2.75f * static_cast<float>(column), y, -11.0f + 2.75f * static_cast<float>(row));
							WriteDigestPoint(digest, world.FindClosestPoint(agent, position, 2.0f));
							WriteDigestPoint(digest, world.FindClosestPoint(agent, position, 0.5f));
							for (const glm::vec3& target : targets)
							{
								const std::optional<NavigationRaycast> ray = world.Raycast(agent, position, target);
								digest.WriteU8(ray.has_value() ? 1 : 0);
								if (ray.has_value())
								{
									digest.WriteU8(ray->Clear ? 1 : 0);
									WriteDigestPoint(digest, ray->Point);
									WriteDigestPoint(digest, ray->Normal);
									digest.WriteF32(ray->Fraction);
								}
								for (const size_t corners : { size_t{ 256 }, size_t{ 3 } })
								{
									const std::optional<NavigationPath> path = world.FindPath(agent, position, target, corners);
									digest.WriteU8(path.has_value() ? 1 : 0);
									if (!path.has_value())
										continue;
									digest.WriteU8(path->Complete ? 1 : 0);
									digest.WriteU32(static_cast<uint32_t>(path->Corners.size()));
									for (const glm::vec3& corner : path->Corners)
										WriteDigestPoint(digest, corner);
								}
							}
							WriteDigestPoint(digest, world.FindRandomPointAround(agent, position, 3.0f, random));
						}
					}
				}
				for (int draw = 0; draw < 64; ++draw)
					WriteDigestPoint(digest, world.FindRandomPoint(agent, random));
			}
			return XXH64(digest.TakeBuffer());
		}

	}

	TEST_SUITE("Navigation")
	{
		// Roadmap M30's acceptance, verbatim (the arena has one pillar; World Tree's brief 1 asks the same of "a path from one
		// corner to the other").
		TEST_CASE("NavigationWorld: In a test arena with pillars, a ramp and a lava channel marked not walkable, a path goes around the pillars, up the ramp and never across the lava, and the large agent keeps its clearance")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			REQUIRE(world->GetAgentCount() == 2);
			CHECK(world->GetAgentName(Small) == "Small");
			CHECK(world->FindAgent("Large") == Large);
			CHECK_FALSE(world->FindAgent("large").has_value());

			float pillarClearance[2] = {};
			float lavaClearance[2] = {};
			for (const size_t agent : { Small, Large })
			{
				const NavMeshAgent& baked = mesh.Agents[agent];
				CAPTURE(baked.Name);
				// The clearance a path keeps from a wall: the agent's radius, less a cell of the voxels' rounding and the
				// contours' simplification, which cuts corners by up to NavBakeMaxEdgeError cells.
				const float clearance = baked.Radius - (1.0f + NavBakeMaxEdgeError) * baked.CellSize;

				// Across the pillar: the path bends around it.
				const std::optional<NavigationPath> pillar = world->FindPath(agent, glm::vec3(-6.0f, 0.0f, 0.0f), glm::vec3(-2.0f, 0.0f, 0.0f), AnyCorners);
				REQUIRE(pillar.has_value());
				CHECK(pillar->Complete);
				CHECK(pillar->Corners.size() >= 3);
				pillarClearance[agent] = GetFootprintClearance(pillar->Corners, Test::NavArenaPillarCenter, Test::NavArenaPillarHalfExtents);
				CAPTURE(pillarClearance[agent]);
				CHECK(pillarClearance[agent] >= clearance);

				// Up the ramp to the platform: it climbs only on the ramp.
				const std::optional<NavigationPath> ramp = world->FindPath(agent, glm::vec3(-6.0f, 0.0f, 6.0f), glm::vec3(6.0f, 2.0f, 6.0f), AnyCorners);
				REQUIRE(ramp.has_value());
				CHECK(ramp->Complete);
				CHECK(ramp->Corners.back().y == doctest::Approx(2.0f).epsilon(0.1));
				for (const glm::vec3& corner : ramp->Corners)
					if (corner.y > 0.3f && corner.y < 1.7f)
						CHECK((corner.z > 4.5f && corner.z < 7.5f));

				// Across the lava channel: the path goes around its +X end and never over it.
				const std::optional<NavigationPath> lava = world->FindPath(agent, glm::vec3(-6.0f, 0.0f, -8.0f), glm::vec3(-6.0f, 0.0f, -2.0f), AnyCorners);
				REQUIRE(lava.has_value());
				CHECK(lava->Complete);
				lavaClearance[agent] = GetFootprintClearance(lava->Corners, Test::NavArenaLavaCenter, Test::NavArenaLavaHalfExtents);
				CAPTURE(lavaClearance[agent]);
				CHECK(lavaClearance[agent] >= clearance);
				bool aroundTheEnd = false;
				for (const glm::vec3& corner : lava->Corners)
					aroundTheEnd = aroundTheEnd || corner.x > Test::NavArenaLavaCenter.x + Test::NavArenaLavaHalfExtents.x;
				CHECK(aroundTheEnd);
				CHECK(lava->Corners.front().x == doctest::Approx(-6.0f));
				CHECK(lava->Corners.back().z == doctest::Approx(-2.0f));
			}
			// The large agent type keeps the larger clearance, more than the small one's radius.
			CHECK(pillarClearance[Large] > pillarClearance[Small]);
			CHECK(lavaClearance[Large] > lavaClearance[Small]);
			CHECK(pillarClearance[Large] > mesh.Agents[Small].Radius);
			CHECK(lavaClearance[Large] > mesh.Agents[Small].Radius);
		}

		TEST_CASE("NavigationWorld: a path avoids a costly area when going around it costs less")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			// Straight through the mud would cost 3 m of floor and 2 m at ten times their length; around it about 6 m.
			const std::optional<NavigationPath> path = world->FindPath(Small, glm::vec3(5.0f, 0.0f, -3.5f), glm::vec3(5.0f, 0.0f, 1.5f), AnyCorners);
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			// The mud's polygons, less a cell of the voxels' rounding, are never crossed.
			CHECK(GetFootprintClearance(path->Corners, Test::NavArenaCostCenter, Test::NavArenaCostHalfExtents - glm::vec3(mesh.Agents[Small].CellSize)) > 0.0f);
		}

		TEST_CASE("NavigationWorld: an unreachable goal gives the partial path to the closest reachable point")
		{
			const NavMeshData mesh = BakeArena(true);
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const glm::vec3 islandTop(-8.0f, 1.5f, 8.0f);
			// The island's top is on the mesh, but no agent can climb onto it.
			// (Recast's detail surface lies up to a CellHeight above the geometry.)
			REQUIRE(world->FindClosestPoint(Small, islandTop, 0.5f).has_value());
			const std::optional<NavigationPath> path = world->FindPath(Small, glm::vec3(-6.0f, 0.0f, 0.0f), islandTop, AnyCorners);
			REQUIRE(path.has_value());
			CHECK_FALSE(path->Complete);
			// M62: an unreachable goal is not a cut search.
			CHECK_FALSE(path->Cut);
			const glm::vec3 end = path->Corners.back();
			CHECK(std::abs(end.y) < 0.3f);
			// The floor's point closest to the island: beside its footprint, at the agent's clearance.
			CHECK(Test::IsInsideFootprint(end, glm::vec3(-8.0f, 0.0f, 8.0f), glm::vec3(1.5f, 1.0f, 1.5f), mesh.Agents[Small].Radius + 2.0f * mesh.Agents[Small].CellSize));
			CHECK_FALSE(Test::IsInsideFootprint(end, glm::vec3(-8.0f, 0.0f, 8.0f), glm::vec3(1.5f, 1.0f, 1.5f), 0.0f));
		}

		TEST_CASE("NavigationWorld: a path ends where its corner cap cuts it, as an unreachable goal's does")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const std::optional<NavigationPath> full = world->FindPath(Small, glm::vec3(-6.0f, 0.0f, -8.0f), glm::vec3(-6.0f, 0.0f, -2.0f), AnyCorners);
			REQUIRE(full.has_value());
			REQUIRE(full->Corners.size() >= 3);
			const std::optional<NavigationPath> cut = world->FindPath(Small, glm::vec3(-6.0f, 0.0f, -8.0f), glm::vec3(-6.0f, 0.0f, -2.0f), 2);
			REQUIRE(cut.has_value());
			CHECK_FALSE(cut->Complete);
			REQUIRE(cut->Corners.size() == 2);
			CHECK(cut->Corners[0] == full->Corners[0]);
			CHECK(cut->Corners[1] == full->Corners[1]);
			// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3E): the cut path says so; the full one does not.
			CHECK(cut->Cut);
			CHECK_FALSE(full->Cut);
		}

		// The review of W30.2: Detour reports a full corner buffer even when the corner that filled it is the goal.
		TEST_CASE("NavigationWorld: a reachable path of exactly its corner cap reaches its goal")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const glm::vec3 from(-6.0f, 0.0f, -8.0f);
			const glm::vec3 to(-6.0f, 0.0f, -2.0f);
			const std::optional<NavigationPath> full = world->FindPath(Small, from, to, AnyCorners);
			REQUIRE(full.has_value());
			REQUIRE(full->Complete);
			REQUIRE(full->Corners.size() >= 3);
			const std::optional<NavigationPath> exact = world->FindPath(Small, from, to, full->Corners.size());
			REQUIRE(exact.has_value());
			CHECK(exact->Complete);
			CHECK(exact->Corners == full->Corners);
			// A goal at the start: its one corner is the goal.
			const std::optional<NavigationPath> here = world->FindPath(Small, glm::vec3(0.0f), glm::vec3(0.0f), 1);
			REQUIRE(here.has_value());
			CHECK(here->Complete);
			CHECK(here->Corners.size() == 1);
		}

		TEST_CASE("NavigationWorld: the closest point lies on the mesh within the distance, or there is none")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			// Above open floor: straight down onto it.
			const std::optional<glm::vec3> below = world->FindClosestPoint(Small, glm::vec3(0.0f, 0.9f, 0.0f), NavigationEndpointSearchDistance);
			REQUIRE(below.has_value());
			CHECK(below->x == doctest::Approx(0.0f));
			CHECK(below->z == doctest::Approx(0.0f));
			CHECK(std::abs(below->y) < 0.25f);
			// Inside the pillar: the floor at its clearance.
			const std::optional<glm::vec3> pillar = world->FindClosestPoint(Small, glm::vec3(-4.0f, 0.0f, 0.0f), 3.0f);
			REQUIRE(pillar.has_value());
			CHECK_FALSE(Test::IsInsideFootprint(*pillar, Test::NavArenaPillarCenter, Test::NavArenaPillarHalfExtents, mesh.Agents[Small].Radius - mesh.Agents[Small].CellSize));
			// Above the pillar's top, which has no polygon, nothing within 40 cm.
			CHECK_FALSE(world->FindClosestPoint(Small, glm::vec3(-4.0f, 3.5f, 0.0f), 0.4f).has_value());
			// Far away: nothing, without walking Detour's tiles.
			CHECK_FALSE(world->FindClosestPoint(Small, glm::vec3(1.0e9f, 0.0f, -1.0e9f), MaxNavigationSearchDistance).has_value());
			CHECK_FALSE(world->FindPath(Small, glm::vec3(1.0e9f, 0.0f, 0.0f), glm::vec3(0.0f), AnyCorners).has_value());
			CHECK_FALSE(world->Raycast(Small, glm::vec3(0.0f, 0.0f, 1.0e9f), glm::vec3(0.0f)).has_value());
		}

		TEST_CASE("NavigationWorld: a raycast along the surface is clear across open floor and stops at a wall's clearance with its normal")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const NavMeshAgent& small = mesh.Agents[Small];
			const float wall = Test::NavArenaPillarCenter.x - Test::NavArenaPillarHalfExtents.x - small.Radius;

			const std::optional<NavigationRaycast> open = world->Raycast(Small, glm::vec3(0.0f, 0.0f, -2.0f), glm::vec3(0.0f, 0.0f, 2.0f));
			REQUIRE(open.has_value());
			CHECK(open->Clear);
			CHECK(open->Fraction == 1.0f);
			CHECK(open->Normal == glm::vec3(0.0f));
			CHECK(open->Point.x == doctest::Approx(0.0f));
			CHECK(open->Point.z == doctest::Approx(2.0f));

			const std::optional<NavigationRaycast> pillar = world->Raycast(Small, glm::vec3(-8.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f));
			REQUIRE(pillar.has_value());
			CHECK_FALSE(pillar->Clear);
			CHECK(std::abs(pillar->Point.x - wall) <= small.CellSize);
			CHECK(pillar->Fraction == doctest::Approx((pillar->Point.x + 8.0f) / 7.0f).epsilon(0.01));
			// The wall's normal points back along the walk. M51: the tile border z = 0 splits the pillar's -X face (the arena's
			// four tiles meet at the origin), and Recast simplifies each half's wall within NavBakeMaxEdgeError cells, so the
			// edge the walk meets leans by up to that error over the half face (one cell over 1 m here, cos 0.98).
			CHECK(pillar->Normal.x < -0.95f);
			CHECK(glm::length(pillar->Normal) == doctest::Approx(1.0f));
			CHECK(pillar->Normal.y == 0.0f);

			const std::optional<NavigationRaycast> lava = world->Raycast(Small, glm::vec3(-6.0f, 0.0f, -2.0f), glm::vec3(-6.0f, 0.0f, -8.0f));
			REQUIRE(lava.has_value());
			CHECK_FALSE(lava->Clear);
			CHECK(std::abs(lava->Point.z - (Test::NavArenaLavaCenter.z + Test::NavArenaLavaHalfExtents.z + small.Radius)) <= small.CellSize);
			CHECK(lava->Normal.z > 0.99f);
		}

		TEST_CASE("NavigationWorld: random points cover the mesh, repeat with their seed and stay within a radius of their center")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const NavMeshAgent& small = mesh.Agents[Small];
			const float clearance = small.Radius - small.CellSize;

			Random random(42);
			std::vector<glm::vec3> points;
			bool onPlatform = false;
			for (int draw = 0; draw < 200; ++draw)
			{
				const std::optional<glm::vec3> point = world->FindRandomPoint(Small, random);
				REQUIRE(point.has_value());
				points.push_back(*point);
				// On the surface, and never where the agent cannot stand.
				const std::optional<glm::vec3> surface = world->FindClosestPoint(Small, *point, 0.05f);
				REQUIRE(surface.has_value());
				CHECK(glm::length(*surface - *point) < 1.0e-3f);
				CHECK_FALSE(Test::IsInsideFootprint(*point, Test::NavArenaPillarCenter, Test::NavArenaPillarHalfExtents, clearance));
				if (point->y < 0.5f)
					CHECK_FALSE(Test::IsInsideFootprint(*point, Test::NavArenaLavaCenter, Test::NavArenaLavaHalfExtents, clearance));
				onPlatform = onPlatform || point->y > 1.8f;
			}
			CHECK(onPlatform);

			const glm::vec3 center(-6.0f, 0.0f, 2.0f);
			for (int draw = 0; draw < 50; ++draw)
			{
				const std::optional<glm::vec3> point = world->FindRandomPointAround(Small, center, 3.0f, random);
				REQUIRE(point.has_value());
				const float dx = point->x - center.x;
				const float dz = point->z - center.z;
				CHECK(dx * dx + dz * dz <= 9.0f);
				points.push_back(*point);
			}

			// The same seed draws the same points and leaves the generator in the same state.
			Random again(42);
			std::vector<glm::vec3> repeated;
			for (int draw = 0; draw < 200; ++draw)
				repeated.push_back(*world->FindRandomPoint(Small, again));
			for (int draw = 0; draw < 50; ++draw)
				repeated.push_back(*world->FindRandomPointAround(Small, center, 3.0f, again));
			CHECK(repeated == points);
			CHECK(again.GetState() == random.GetState());
		}

		// The review of W30.2: validation checks a neighbour only against the polygon count, so a polygon may name itself
		// across an edge, which a walk leaving by that edge would re-enter forever.
		TEST_CASE("NavigationWorld: a walk that would re-enter its polygon forever ends blocked at the mesh's polygon count")
		{
			NavMeshData mesh = MakeHandMadeMesh(false);
			// Polygon 1's edge 2, from vertex 5 to vertex 4 along x = 4, names polygon 1 itself.
			mesh.Agents[0].Tiles[0].Polygons[1 * 2 * NavMeshMaxVerticesPerPolygon + NavMeshMaxVerticesPerPolygon + 2] = 1;
			REQUIRE(ValidateNavMeshData(mesh).has_value());
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const std::optional<NavigationRaycast> ray = world->Raycast(0, glm::vec3(0.5f, 0.0f, 1.0f), glm::vec3(6.0f, 0.0f, 1.0f));
			REQUIRE(ray.has_value());
			CHECK_FALSE(ray->Clear);
			CHECK(ray->Normal == glm::vec3(0.0f));
			CHECK(ray->Fraction == doctest::Approx(3.5f / 5.5f));
			CHECK(ray->Point.x == doctest::Approx(4.0f));
		}

		// The review of W30.2: after its attempts miss, a random point around a center settles for the drawn polygon's point
		// nearest the center, still within the radius.
		TEST_CASE("NavigationWorld: a random point around a center settles within its radius after the attempts miss")
		{
			Scope<NavigationWorld> world = CreateWorld(MakeHandMadeMesh(false));
			// A 1 cm circle inside a 2 x 2 m polygon: no drawn point lands in it.
			const glm::vec3 center(1.0f, 0.0f, 1.0f);
			Random random(21);
			const std::optional<glm::vec3> point = world->FindRandomPointAround(0, center, 0.01f, random);
			REQUIRE(point.has_value());
			const float dx = point->x - center.x;
			const float dz = point->z - center.z;
			CHECK(dx * dx + dz * dz <= 0.01f * 0.01f);
			// Every attempt draws three times: the polygon, then the point's two coordinates.
			Random expected(21);
			for (uint32_t draw = 0; draw < 3 * MaxNavigationRandomPointAttempts; ++draw)
				static_cast<void>(expected.NextU64());
			CHECK(random.GetState() == expected.GetState());
		}

		TEST_CASE("NavigationWorld: queries keep no state, so equal calls give equal results whatever ran before")
		{
			const NavMeshData mesh = BakeArena();
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const glm::vec3 from(-6.0f, 0.0f, -8.0f);
			const glm::vec3 to(6.0f, 2.0f, 6.0f);
			const std::optional<NavigationPath> first = world->FindPath(Large, from, to, AnyCorners);
			REQUIRE(first.has_value());
			Random random(7);
			for (int query = 0; query < 20; ++query)
			{
				const std::optional<glm::vec3> a = world->FindRandomPoint(Large, random);
				const std::optional<glm::vec3> b = world->FindRandomPoint(Large, random);
				REQUIRE((a.has_value() && b.has_value()));
				static_cast<void>(world->FindPath(Large, *a, *b, AnyCorners));
				static_cast<void>(world->Raycast(Large, *a, *b));
			}
			const std::optional<NavigationPath> second = world->FindPath(Large, from, to, AnyCorners);
			REQUIRE(second.has_value());
			CHECK(second->Complete == first->Complete);
			CHECK(second->Corners == first->Corners);
		}

		TEST_CASE("NavigationWorld: an agent type without polygons finds nothing and draws nothing")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Entity navigation = fixture.GetScene().CreateEntity("Navigation");
			navigation.AddComponent<NavigationComponent>(NavigationComponent{});
			const NavMeshData mesh = Test::BakeNavigationScene(fixture.GetScene(), assets.GetManager());
			REQUIRE(mesh.Agents.size() == 1);
			REQUIRE(mesh.Agents[0].GetPolygonCount() == 0);
			Scope<NavigationWorld> world = CreateWorld(mesh);
			CHECK_FALSE(world->FindPath(0, glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), AnyCorners).has_value());
			CHECK_FALSE(world->FindClosestPoint(0, glm::vec3(0.0f), 1.0f).has_value());
			CHECK_FALSE(world->Raycast(0, glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f)).has_value());
			Random random(3);
			const Random::State state = random.GetState();
			CHECK_FALSE(world->FindRandomPoint(0, random).has_value());
			CHECK_FALSE(world->FindRandomPointAround(0, glm::vec3(0.0f), 5.0f, random).has_value());
			CHECK(random.GetState() == state);
		}

		TEST_CASE("NavigationWorld: a polygon of zero area is never a random point's and leaves the queries working")
		{
			{
				const NavMeshData mesh = MakeHandMadeMesh(true);
				Scope<NavigationWorld> world = CreateWorld(mesh);
				const std::optional<NavigationPath> path = world->FindPath(0, glm::vec3(0.5f, 0.0f, 1.0f), glm::vec3(3.5f, 0.0f, 1.0f), AnyCorners);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
				const std::optional<NavigationRaycast> ray = world->Raycast(0, glm::vec3(0.5f, 0.0f, 1.0f), glm::vec3(3.5f, 0.0f, 1.0f));
				REQUIRE(ray.has_value());
				CHECK(ray->Clear);
				const std::optional<glm::vec3> edge = world->FindClosestPoint(0, glm::vec3(2.0f, 0.5f, 1.0f), 1.0f);
				REQUIRE(edge.has_value());
				CHECK(edge->y == doctest::Approx(0.0f));
				Random random(9);
				for (int draw = 0; draw < 100; ++draw)
				{
					const std::optional<glm::vec3> point = world->FindRandomPoint(0, random);
					REQUIRE(point.has_value());
					CHECK((point->x >= 0.0f && point->x <= 4.0f && point->z >= 0.0f && point->z <= 2.0f));
				}
			}
			// A mesh whose only polygon has no area: nothing to draw from, and no draw made.
			const NavMeshData degenerate = MakeHandMadeMesh(true, true);
			Scope<NavigationWorld> world = CreateWorld(degenerate);
			Random random(9);
			const Random::State state = random.GetState();
			CHECK_FALSE(world->FindRandomPoint(0, random).has_value());
			CHECK(random.GetState() == state);
			CHECK(world->FindClosestPoint(0, glm::vec3(2.0f, 0.0f, 1.0f), 1.0f).has_value());
			static_cast<void>(world->Raycast(0, glm::vec3(2.0f, 0.0f, 0.5f), glm::vec3(3.0f, 0.0f, 0.5f)));
			static_cast<void>(world->FindPath(0, glm::vec3(2.0f, 0.0f, 0.5f), glm::vec3(2.0f, 0.0f, 1.5f), AnyCorners));
		}

		TEST_CASE("NavigationWorld: an invalid payload is refused before Detour reads it, and the world frees every Detour allocation")
		{
			NavMeshData mesh = MakeHandMadeMesh(false);
			mesh.Agents[0].Tiles[0].Polygons[0] = 40; // a vertex index past the mesh's six
			const Result<Scope<NavigationWorld>> refused = NavigationWorld::Create(mesh);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			CHECK(GetLiveNavigationAllocationCount() == 0);
			{
				Scope<NavigationWorld> world = CreateWorld(MakeHandMadeMesh(false));
				CHECK(GetLiveNavigationAllocationCount() > 0);
			}
			CHECK(GetLiveNavigationAllocationCount() == 0);
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3F): the arena's 20 m floor at 0.2 m cells lies on the four
		// 51.2 m tiles that meet at the origin, and a hand-made strip of three 64 m tiles joins at x = 64 and x = 128.
		TEST_CASE("NavigationWorld: paths, raycasts and random points cross tile borders")
		{
			const NavMeshData arena = BakeArena();
			for (const NavMeshAgent& agent : arena.Agents)
			{
				REQUIRE(agent.Tiles.size() == 4);
				CHECK(agent.Tiles[0].X == -1);
				CHECK(agent.Tiles[0].Z == -1);
				CHECK(agent.Tiles[3].X == 0);
				CHECK(agent.Tiles[3].Z == 0);
			}
			Scope<NavigationWorld> world = CreateWorld(arena);
			// From the -X, -Z tile beyond the lava to the platform on the +X, +Z tile.
			const std::optional<NavigationPath> path = world->FindPath(Small, glm::vec3(-6.0f, 0.0f, -8.0f), glm::vec3(6.0f, 2.0f, 6.0f), AnyCorners);
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			CHECK(path->Corners.front().x < 0.0f);
			CHECK(path->Corners.back().x > 0.0f);
			CHECK(path->Corners.back().z > 0.0f);
			// A walk across x = 0 and one across z = 0, on open floor.
			for (const auto& [from, to] : { std::pair(glm::vec3(-3.0f, 0.0f, 2.0f), glm::vec3(3.0f, 0.0f, 2.0f)), std::pair(glm::vec3(2.0f, 0.0f, -3.0f), glm::vec3(2.0f, 0.0f, 3.0f)) })
			{
				const std::optional<NavigationRaycast> ray = world->Raycast(Small, from, to);
				REQUIRE(ray.has_value());
				CHECK(ray->Clear);
				CHECK(ray->Fraction == 1.0f);
				CHECK(glm::length(glm::vec2(ray->Point.x - to.x, ray->Point.z - to.z)) < 1.0e-3f);
			}
			// Random points land on all four tiles, and around a center at the origin within its radius on each side.
			Random random(31);
			int quadrants[2][2] = {};
			for (int draw = 0; draw < 400; ++draw)
			{
				const std::optional<glm::vec3> point = world->FindRandomPoint(Small, random);
				REQUIRE(point.has_value());
				++quadrants[point->x < 0.0f ? 0 : 1][point->z < 0.0f ? 0 : 1];
			}
			for (const auto& row : quadrants)
				for (const int count : row)
					CHECK(count > 0);
			int around[2][2] = {};
			for (int draw = 0; draw < 200; ++draw)
			{
				const std::optional<glm::vec3> point = world->FindRandomPointAround(Small, glm::vec3(1.5f, 0.0f, 1.5f), 2.5f, random);
				REQUIRE(point.has_value());
				CHECK((point->x - 1.5f) * (point->x - 1.5f) + (point->z - 1.5f) * (point->z - 1.5f) <= 2.5f * 2.5f);
				++around[point->x < 0.0f ? 0 : 1][point->z < 0.0f ? 0 : 1];
			}
			for (const auto& row : around)
				for (const int count : row)
					CHECK(count > 0);

			// The strip: a path and a walk from its first tile to its last.
			Scope<NavigationWorld> strip = CreateWorld(Test::MakeGriddedTestMesh(0, 0, 3, true));
			const std::optional<NavigationPath> across = strip->FindPath(0, glm::vec3(10.0f, 0.0f, 32.0f), glm::vec3(180.0f, 0.0f, 32.0f), AnyCorners);
			REQUIRE(across.has_value());
			CHECK(across->Complete);
			CHECK(across->Corners.back() == glm::vec3(180.0f, 0.0f, 32.0f));
			const std::optional<NavigationRaycast> walk = strip->Raycast(0, glm::vec3(10.0f, 0.0f, 20.0f), glm::vec3(180.0f, 0.0f, 50.0f));
			REQUIRE(walk.has_value());
			CHECK(walk->Clear);
			// Without its portals, the strip's tiles are islands.
			Scope<NavigationWorld> islands = CreateWorld(Test::MakeGriddedTestMesh(0, 0, 3, false));
			const std::optional<NavigationPath> blocked = islands->FindPath(0, glm::vec3(10.0f, 0.0f, 32.0f), glm::vec3(180.0f, 0.0f, 32.0f), AnyCorners);
			REQUIRE(blocked.has_value());
			CHECK_FALSE(blocked->Complete);
			CHECK(blocked->Corners.back().x <= 64.0f);
		}

		// Two tiles whose border edge carries two links: tile (0, 0)'s one square meets, across x = 64, tile (1, 0)'s two
		// rectangles, the lower over z in [0, 32] and the upper over [32, 64], which are not joined to each other. A walk across
		// the border enters the one whose part of the edge it crosses (dtNavMeshQuery::raycast's rule), never the first link.
		TEST_CASE("NavigationWorld: a raycast across a tile border enters the polygon its portal reaches")
		{
			Scope<NavigationWorld> world = CreateWorld(MakeSplitBorderMesh());
			for (const float z : { 16.0f, 48.0f })
			{
				CAPTURE(z);
				const glm::vec3 target(96.0f, 0.0f, z);
				const std::optional<NavigationRaycast> ray = world->Raycast(0, glm::vec3(32.0f, 0.0f, z), target);
				REQUIRE(ray.has_value());
				CHECK(ray->Clear);
				CHECK(ray->Point == target);
				// And back across it, from either rectangle.
				const std::optional<NavigationRaycast> back = world->Raycast(0, target, glm::vec3(32.0f, 0.0f, z));
				REQUIRE(back.has_value());
				CHECK(back->Clear);
			}
			// From the lower rectangle into the upper one the walk meets their unjoined edge.
			const std::optional<NavigationRaycast> wall = world->Raycast(0, glm::vec3(96.0f, 0.0f, 16.0f), glm::vec3(96.0f, 0.0f, 48.0f));
			REQUIRE(wall.has_value());
			CHECK_FALSE(wall->Clear);
			CHECK(wall->Point.z == doctest::Approx(32.0f));
		}

		// Skerries' S14 (ADR 0079 decision 1, item 1(a)): every point of a tile's border lies on a polygon's edge, which Detour's
		// straight path moves onto the coarse edge between the polygon's vertices, off the surface; the path's ends are the
		// start's and the goal's points on the surface, and a goal there is reached. An interior goal comes back as given.
		TEST_CASE("NavigationWorld: a goal on a tile border is reached, its last corner at the surface's height")
		{
			Scope<NavigationWorld> world = CreateWorld(MakeSlopedBorderMesh());
			const std::optional<glm::vec3> surface = world->FindClosestPoint(0, SlopedBorderPoint, 1.0f);
			REQUIRE(surface.has_value());
			REQUIRE(*surface == SlopedBorderPoint);
			const glm::vec3 west(16.0f, 10.0f, 40.0f); // on tile (0, 0)'s surface, y = z / 4 there
			const glm::vec3 east(100.0f, 7.5f, 30.0f); // on tile (1, 0)'s
			REQUIRE(world->FindClosestPoint(0, west, 1.0f) == west);
			REQUIRE(world->FindClosestPoint(0, east, 1.0f) == east);

			// To the border from either side, its last corner the surface's point, 2 m below the coarse edge.
			for (const glm::vec3& from : { west, east })
			{
				CAPTURE(from);
				const std::optional<NavigationPath> path = world->FindPath(0, from, SlopedBorderPoint, AnyCorners);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
				CHECK(path->Corners.front() == from);
				CHECK(path->Corners.back() == SlopedBorderPoint);
			}
			// From the border, its first corner the surface's point; the interior goal comes back as given.
			const std::optional<NavigationPath> away = world->FindPath(0, SlopedBorderPoint, east, AnyCorners);
			REQUIRE(away.has_value());
			CHECK(away->Complete);
			CHECK(away->Corners.front() == SlopedBorderPoint);
			CHECK(away->Corners.back() == east);
			// A goal at the start, on the border (the brief's goat at its home): one corner, on the surface, reached.
			const std::optional<NavigationPath> here = world->FindPath(0, SlopedBorderPoint, SlopedBorderPoint, AnyCorners);
			REQUIRE(here.has_value());
			CHECK(here->Complete);
			REQUIRE(here->Corners.size() == 1);
			CHECK(here->Corners[0] == SlopedBorderPoint);
			// A corner cap that cuts the path before the border leaves it not reached.
			const std::optional<NavigationPath> cut = world->FindPath(0, west, SlopedBorderPoint, 1);
			REQUIRE(cut.has_value());
			CHECK_FALSE(cut->Complete);
			REQUIRE(cut->Corners.size() == 1);
			CHECK(cut->Corners[0] == west);
		}

		// ADR 0079 decision 1, item 1(a): an unreachable goal's partial path ends at the point of the corridor's last polygon
		// closest to the goal, which lies on that polygon's edge, and Detour moved it onto the coarse edge as it moved a goal.
		TEST_CASE("NavigationWorld: a partial path ends on the surface at the point closest to its unreachable goal")
		{
			Scope<NavigationWorld> world = CreateWorld(MakeSlopedBorderMesh(false));
			// Across the unjoined border: tile (0, 0)'s point closest to the goal, on its border's surface 1.875 m below the
			// coarse edge's 7.5 m there.
			const glm::vec3 west(16.0f, 10.0f, 40.0f);
			const glm::vec3 east(100.0f, 7.5f, 30.0f);
			const std::optional<NavigationPath> path = world->FindPath(0, west, east, AnyCorners);
			REQUIRE(path.has_value());
			CHECK_FALSE(path->Complete);
			CHECK(path->Corners.front() == west);
			CHECK(path->Corners.back() == glm::vec3(64.0f, 5.625f, 30.0f));
		}

		// A link is a path's to take, never a random point's: with the two tiles joined, points around a center by their border
		// fall on both; with them apart and only a link between them, every point stays on the center's tile, while a path
		// still crosses by the link.
		TEST_CASE("NavigationWorld: a random point around a center never follows a link and stays within its radius across tiles")
		{
			const glm::vec3 center(60.0f, 0.0f, 32.0f);
			constexpr float Radius = 12.0f;
			for (const bool joined : { true, false })
			{
				CAPTURE(joined);
				NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 2, joined);
				mesh.Links = { NavMeshLink{ .Entity = UUID(0x51), .Kind = "Leap" } };
				mesh.Agents[0].Tiles[0].Links = { NavMeshTileLink{ .Start = glm::vec3(62.0f, 0.0f, 32.0f), .End = glm::vec3(66.0f, 0.0f, 32.0f), .Radius = 1.0f } };
				Scope<NavigationWorld> world = CreateWorld(mesh);
				Random random(77);
				int beyond = 0;
				for (int draw = 0; draw < 300; ++draw)
				{
					const std::optional<glm::vec3> point = world->FindRandomPointAround(0, center, Radius, random);
					REQUIRE(point.has_value());
					CHECK((point->x - center.x) * (point->x - center.x) + (point->z - center.z) * (point->z - center.z) <= Radius * Radius);
					beyond += point->x >= 64.0f ? 1 : 0;
				}
				CHECK((beyond > 0) == joined);
				const std::optional<NavigationPath> path = world->FindPath(0, glm::vec3(50.0f, 0.0f, 32.0f), glm::vec3(70.0f, 0.0f, 32.0f), AnyCorners);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
			}
		}

		// The grid's reach at 0.2 m cells (51.2 m tiles): tiles 318 and 319 along X end at x = 16,384 m, where float keeps
		// their shared border within Detour's 1 cm join, and tiles -320 and -319 begin at -16,384 m.
		TEST_CASE("NavigationWorld: tiles join across their borders at the grid's reach")
		{
			for (const int32_t first : { 318, -320 })
			{
				CAPTURE(first);
				const NavMeshData mesh = Test::MakeGriddedTestMesh(first, first, 2, true, 3.0f, 0.2f);
				const NavTileBounds lower = GetNavTileBounds(first, first, 0.2f);
				const NavTileBounds upper = GetNavTileBounds(first + 1, first, 0.2f);
				CHECK(std::max(std::abs(lower.Min.x), std::abs(upper.Max.x)) == MaxNavTileReach);
				Scope<NavigationWorld> world = CreateWorld(mesh);
				const float z = (lower.Min.y + lower.Max.y) * 0.5f;
				const glm::vec3 from(lower.Min.x + 10.0f, 3.0f, z);
				const glm::vec3 to(upper.Max.x - 10.0f, 3.0f, z);
				const std::optional<NavigationPath> path = world->FindPath(0, from, to, AnyCorners);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
				const std::optional<NavigationRaycast> ray = world->Raycast(0, from, to);
				REQUIRE(ray.has_value());
				CHECK(ray->Clear);
			}
		}

		// S14's check, "a goat paths from one end of Ridgeback to the other, leaping two ledges by links" (M51 decision 3F): a
		// 1.2 km ridge of three terraces 2 m apart in height (19 tiles of 64 m at 0.25 m cells), its ledges at x = 448 m and
		// 896 m on tile borders, each crossed by a "Leap"; the path crosses every tile and reports both crossings in order,
		// each corner pair the link's snapped ends.
		TEST_CASE("NavigationWorld: a path crosses a 1.2 km ridge's tiles and leaps two ledges by their links")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 448.0f, 896.0f, 1200.0f }));
			const Entity lower = Test::AddNavLink(scene, "LowerLeap", glm::vec3(446.0f, 0.0f, 7.0f), glm::vec3(450.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" });
			const Entity upper = Test::AddNavLink(scene, "UpperLeap", glm::vec3(894.0f, 2.0f, 7.0f), glm::vec3(898.0f, 4.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" });
			const NavMeshData mesh = Test::BakeNavigationScene(scene, assets.GetManager());
			const NavMeshAgent& goat = mesh.Agents[0];
			REQUIRE(goat.Tiles.size() == 19);
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const glm::vec3 from(10.0f, 0.0f, 7.0f);
			const glm::vec3 to(1190.0f, 4.0f, 7.0f);
			const std::optional<NavigationPath> path = world->FindPath(0, from, to, AnyCorners);
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			REQUIRE(path->Crossings.size() == 2);
			for (size_t index = 0; index < 2; ++index)
			{
				const NavigationLinkCrossing& crossing = path->Crossings[index];
				REQUIRE(crossing.Corner + 1 < path->Corners.size());
				CHECK(world->GetLink(crossing.Link).Entity == (index == 0 ? lower : upper).GetUUID());
				CHECK(world->GetLink(crossing.Link).Kind == "Leap");
				// The link's ends on the terraces below and above its ledge.
				const glm::vec3 start = path->Corners[crossing.Corner];
				const glm::vec3 end = path->Corners[crossing.Corner + 1];
				const float ledge = index == 0 ? 448.0f : 896.0f;
				CHECK(start.x < ledge);
				CHECK(end.x > ledge);
				CHECK(end.y - start.y == doctest::Approx(Test::NavRidgeStepHeight).epsilon(0.05));
			}
			CHECK(path->Crossings[0].Corner < path->Crossings[1].Corner);
			// Without the links the ridge's terraces are islands.
			const NavMeshData apart = [&]()
			{
				Test::SceneTestFixture without;
				static_cast<void>(Test::AddNavigationRidge(without.GetScene(), { 0.0f, 448.0f, 896.0f, 1200.0f }));
				return Test::BakeNavigationScene(without.GetScene(), assets.GetManager());
			}();
			Scope<NavigationWorld> islands = CreateWorld(apart);
			const std::optional<NavigationPath> blocked = islands->FindPath(0, from, to, AnyCorners);
			REQUIRE(blocked.has_value());
			CHECK_FALSE(blocked->Complete);
			CHECK(blocked->Crossings.empty());
		}

		// Two terraces 2 m apart in height, joined along their +Z side by a ramp from x = 0 to 40 (a detour of about 12 m), and
		// by a one-way "Drop" from the upper terrace to the lower: the drop is taken down, never up; a bidirectional link of
		// cost 1 in its place is taken both ways, while one of the largest cost loses to the ramp both ways.
		TEST_CASE("NavigationWorld: a one-way link is never walked back, and a link's cost steers the path")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			const auto bake = [&assets](bool bidirectional, float cost)
			{
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 20.0f, 40.0f }));
				Test::AddNavigationRamp(scene, glm::vec3(0.0f, 0.0f, 13.0f), glm::vec3(40.0f, 2.0f, 13.0f), 1.0f);
				static_cast<void>(Test::AddNavLink(scene, "Link", glm::vec3(22.0f, 2.0f, 7.0f), glm::vec3(18.0f, 0.0f, 7.0f),
					NavLinkComponent{ .Bidirectional = bidirectional, .Cost = cost, .Kind = bidirectional ? "Leap" : "Drop" }));
				return Test::BakeNavigationScene(scene, assets.GetManager());
			};
			const glm::vec3 low(5.0f, 0.0f, 7.0f);
			const glm::vec3 high(35.0f, 2.0f, 7.0f);
			const auto crossings = [](NavigationWorld& world, const glm::vec3& from, const glm::vec3& to)
			{
				const std::optional<NavigationPath> path = world.FindPath(0, from, to, AnyCorners);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
				return path->Crossings.size();
			};
			Scope<NavigationWorld> drop = CreateWorld(bake(false, 1.0f));
			CHECK(crossings(*drop, high, low) == 1);
			CHECK(crossings(*drop, low, high) == 0);
			Scope<NavigationWorld> cheap = CreateWorld(bake(true, 1.0f));
			CHECK(crossings(*cheap, high, low) == 1);
			CHECK(crossings(*cheap, low, high) == 1);
			Scope<NavigationWorld> costly = CreateWorld(bake(true, MaxNavAreaCost));
			CHECK(crossings(*costly, high, low) == 0);
			CHECK(crossings(*costly, low, high) == 0);
		}

		// The tide (M51 decisions 3E and 3G): a beach sloping 10 degrees into the sea under a HeightBands box; with MinY at the
		// water line no polygon below it is entered, so every query's points and corners lie at or above it, while without it
		// the same queries reach below.
		TEST_CASE("NavigationWorld: with MinY no polygon below it is entered, and no point or corner returned lies below it")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			static_cast<void>(Test::AddNavigationBeach(fixture.GetScene()));
			const NavMeshData mesh = Test::BakeNavigationScene(fixture.GetScene(), assets.GetManager());
			Scope<NavigationWorld> world = CreateWorld(mesh);
			constexpr float Tide = -0.75f;
			const NavigationQueryOptions options{ .MinY = Tide };
			const glm::vec3 dry(Test::NavBeachDryX, 0.0f, 0.0f);
			const glm::vec3 wet(Test::NavBeachWetX, -2.0f, 0.0f);
			// Without MinY the wet sand is on the mesh.
			const std::optional<glm::vec3> below = world->FindClosestPoint(0, wet, 2.0f);
			REQUIRE(below.has_value());
			CHECK(below->y < Tide);
			// With it: no closest point below the tide, the path toward the sea stops above it, and so does a walk.
			const std::optional<glm::vec3> above = world->FindClosestPoint(0, wet, 10.0f, options);
			REQUIRE(above.has_value());
			CHECK(above->y >= Tide);
			CHECK_FALSE(world->FindClosestPoint(0, wet, 0.5f, options).has_value());
			// The goal lies below the tide, farther than NavigationEndpointSearchDistance from every polygon left: no path.
			const std::optional<NavigationPath> path = world->FindPath(0, dry, wet, AnyCorners, options);
			CHECK_FALSE(path.has_value());
			const glm::vec3 shore = *above;
			const std::optional<NavigationPath> toShore = world->FindPath(0, dry, shore, AnyCorners, options);
			REQUIRE(toShore.has_value());
			for (const glm::vec3& corner : toShore->Corners)
				CHECK(corner.y >= Tide);
			const std::optional<NavigationRaycast> walk = world->Raycast(0, dry, wet, options);
			REQUIRE(walk.has_value());
			CHECK_FALSE(walk->Clear);
			CHECK(walk->Point.y >= Tide);
			const std::optional<NavigationRaycast> wading = world->Raycast(0, dry, wet);
			REQUIRE(wading.has_value());
			CHECK(wading->Point.y < walk->Point.y);
			// Random points, anywhere and around the shore: never below; without MinY some are.
			Random random(0x71de);
			bool belowWithout = false;
			for (int draw = 0; draw < 300; ++draw)
			{
				const std::optional<glm::vec3> point = world->FindRandomPoint(0, random, options);
				REQUIRE(point.has_value());
				CHECK(point->y >= Tide);
				const std::optional<glm::vec3> around = world->FindRandomPointAround(0, shore, 4.0f, random, options);
				REQUIRE(around.has_value());
				CHECK(around->y >= Tide);
				const std::optional<glm::vec3> any = world->FindRandomPoint(0, random);
				REQUIRE(any.has_value());
				belowWithout = belowWithout || any->y < Tide;
			}
			CHECK(belowWithout);
			// A MinY above the whole mesh finds nothing and draws nothing.
			const NavigationQueryOptions sky{ .MinY = 100.0f };
			const Random::State state = random.GetState();
			CHECK_FALSE(world->FindRandomPoint(0, random, sky).has_value());
			CHECK(random.GetState() == state);
			CHECK_FALSE(world->FindClosestPoint(0, dry, 10.0f, sky).has_value());
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decisions 3F and 4.12): a game that does not rebake keeps its
		// hashes, so a version 1 mesh answers every query bit for bit as engine 0.9.0 does. The fixture is FeatureTest's
		// Navigation.navmesh as engine 0.9.0 baked it (Tests/Data/Navigation/NavigationV1.navmesh: the arena of Navigation.scene,
		// agent types Small and Large, 0.25 m cells), and the digest was recorded on the base, main beffde51, before any
		// query code changed. A drift is a bug of the version 1 path, never a digest to update.
		TEST_CASE("NavigationWorld: a version 1 mesh answers every query as engine 0.9.0 does")
		{
			const Result<Buffer> source = FileSystem::ReadFile(Test::GetTestDataPath("Navigation/NavigationV1.navmesh"));
			REQUIRE_MESSAGE(source.has_value(), source.error().ToString());
			const Result<NavMeshData> mesh = ReadNavMeshSource(*source);
			REQUIRE_MESSAGE(mesh.has_value(), mesh.error().ToString());
			REQUIRE(mesh->Agents.size() == 2);
			Scope<NavigationWorld> world = CreateWorld(*mesh);
			CHECK(DigestQueries(*world, mesh->Agents.size()) == 0x0ea1d64ab2d25e0eULL);
		}

		// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3D): a mesh without passages carries no passage flag, so
		// the walking filter never reads a passage table and every query answers bit for bit as before. The fixtures are
		// FeatureTest's version 2 meshes as engine 0.14.0 baked them (Tests/Data/Navigation/NavigationV2.navmesh, the arena with
		// its NotWalkable and Cost boxes; NavigationLinksV2.navmesh, the ridge with its HeightBands box and links), and the digests
		// were recorded on W73.1's tree, whose query code was M62's. A drift is a bug of the passages' fast path, never a digest
		// to update.
		TEST_CASE("NavigationWorld: a mesh without passages answers every query as before")
		{
			for (const auto& [name, expected] : { std::pair<const char*, uint64_t>("Navigation/NavigationV2.navmesh", 0xe19dae7b000b8eabULL),
					 std::pair<const char*, uint64_t>("Navigation/NavigationLinksV2.navmesh", 0xd89cb1e4f87ed1cdULL) })
			{
				CAPTURE(name);
				const Result<Buffer> source = FileSystem::ReadFile(Test::GetTestDataPath(name));
				REQUIRE_MESSAGE(source.has_value(), source.error().ToString());
				const Result<NavMeshData> mesh = ReadNavMeshSource(*source);
				REQUIRE_MESSAGE(mesh.has_value(), mesh.error().ToString());
				Scope<NavigationWorld> world = CreateWorld(*mesh);
				CHECK(DigestQueries(*world, mesh->Agents.size()) == expected);
			}
		}

		// The review of W51.1 (Docs/Decisions/0070-m51-tiled-navigation.md departure (c)): a connection that lands in another
		// tile takes three links in its own tile, of which Detour budgets two; five from one square tile, each into its own
		// unjoined rectangle of the next tile, all join only because the tile's Detour data also reads each of them reversed
		// (without it the fifth finds no link for its end: 4 edges + 5 x 2 links budgeted, 15 used).
		TEST_CASE("NavigationWorld: every link of a tile that lands in the next tile joins, however few edges the tile has")
		{
			NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 2, false);
			NavMeshAgent& agent = mesh.Agents[0];
			NavMeshTile& strips = agent.Tiles[1];
			constexpr uint16_t N = NavMeshNullIndex;
			constexpr uint16_t T = static_cast<uint16_t>(NavTileCells);
			constexpr std::array<uint16_t, 6> Edges = { 0, 51, 102, 153, 204, T };
			strips.Vertices.clear();
			strips.Polygons.clear();
			strips.Areas.clear();
			strips.DetailMeshes.clear();
			strips.DetailVertices.clear();
			strips.DetailTriangles.clear();
			for (const uint16_t z : Edges)
				strips.Vertices.insert(strips.Vertices.end(), { 0, 0, z, T, 0, z });
			std::vector<float> middles;
			for (uint16_t strip = 0; strip + 1 < Edges.size(); ++strip)
			{
				// Corners (0, z0), (0, z1), (T, z1), (T, z0) as the square's, every edge a border.
				const uint16_t low = static_cast<uint16_t>(2 * strip);
				const uint16_t high = static_cast<uint16_t>(2 * strip + 2);
				const std::array<uint16_t, 4> corners = { low, high, static_cast<uint16_t>(high + 1), static_cast<uint16_t>(low + 1) };
				strips.Polygons.insert(strips.Polygons.end(), { corners[0], corners[1], corners[2], corners[3], N, N, N, N, N, N, N, N });
				strips.Areas.push_back(NavMeshWalkableArea);
				strips.DetailMeshes.insert(strips.DetailMeshes.end(), { 4u * strip, 4u, 2u * strip, 2u });
				for (const uint16_t vertex : corners)
				{
					const glm::vec3 position = GetNavMeshVertexPosition(agent, strips, vertex);
					strips.DetailVertices.insert(strips.DetailVertices.end(), { position.x, position.y, position.z });
				}
				strips.DetailTriangles.insert(strips.DetailTriangles.end(), { 0, 1, 2, 0x05, 0, 2, 3, 0x14 });
				const float z = 0.5f * agent.CellSize * static_cast<float>(Edges[strip] + Edges[strip + 1]);
				middles.push_back(z);
				mesh.Links.push_back(NavMeshLink{ .Entity = UUID(100 + strip), .Kind = "Leap" });
				agent.Tiles[0].Links.push_back(
					NavMeshTileLink{ .Start = glm::vec3(60.0f, 0.0f, z), .End = glm::vec3(68.0f, 0.0f, z), .Bidirectional = false, .Link = strip });
			}
			const Status valid = ValidateNavMeshData(mesh);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			Scope<NavigationWorld> world = CreateWorld(mesh);
			for (uint32_t strip = 0; strip < middles.size(); ++strip)
			{
				CAPTURE(strip);
				CHECK(world->IsLinkConnected(0, strip));
				const std::optional<NavigationPath> path =
					world->FindPath(0, glm::vec3(30.0f, 0.0f, middles[strip]), glm::vec3(100.0f, 0.0f, middles[strip]), AnyCorners);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
				REQUIRE(path->Crossings.size() == 1);
				CHECK(path->Crossings[0].Link == strip);
			}
		}

		// The W51.3 review: Detour stores a link's start within the climb of its tile's detail heights, which a bake's tile holds
		// up to two cells above its polygons; a hand-made tile's a little more than two cells above, at a step of one cell,
		// stores a start on the polygon only with the one and a half cells the ends are lifted (one cell leaves it out).
		TEST_CASE("NavigationWorld: a link's start on the floor is stored under detail heights two cells above it, at a step of one cell")
		{
			NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 2, false);
			NavMeshAgent& agent = mesh.Agents[0];
			agent.MaxStep = agent.CellHeight;
			NavMeshTile& tile = agent.Tiles[0];
			const float raised = 2.0f * agent.CellHeight + 0.01f;
			for (size_t vertex = 0; vertex < tile.DetailVertices.size() / 3; ++vertex)
				tile.DetailVertices[vertex * 3 + 1] += raised;
			// The tile's bounds hold its detail heights, as a bake's do.
			tile.BoundsMax.y = raised;
			mesh.Links.push_back(NavMeshLink{ .Entity = UUID(31), .Kind = "Leap" });
			tile.Links.push_back(NavMeshTileLink{ .Start = glm::vec3(60.0f, 0.0f, 32.0f), .End = glm::vec3(68.0f, 0.0f, 32.0f), .Link = 0 });
			const Status valid = ValidateNavMeshData(mesh);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			Scope<NavigationWorld> world = CreateWorld(mesh);
			CHECK(world->IsLinkConnected(0, 0));
			const std::optional<NavigationPath> path = world->FindPath(0, glm::vec3(30.0f, 0.0f, 32.0f), glm::vec3(100.0f, 0.0f, 32.0f), AnyCorners);
			REQUIRE(path.has_value());
			CHECK(path->Complete);
		}

		// The W51.3 review: a gridded payload the bake did not make may step less than one cell; its tiles' heights, equal on the
		// lattice, round apart in float where their bottoms differ, and Detour joins a portal within twice the climb, which a
		// gridded tile keeps at one CellHeight at least, as the links' reach does. The last-fixes recheck (finding 1):
		// tile 1's detail surface lies at its polygon (tile 0's a cell above, Recast's form, keeps the lifted start
		// stored), so the link's end lands 0.15 m below its lifted point: inside the reach of one climb and a cell
		// (0.2 m), outside the reach of MaxStep and a cell (0.1 m).
		TEST_CASE("NavigationWorld: a payload of no step keeps its portal and its link across tiles whose heights round apart")
		{
			NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 2, true, 0.0f, 0.1f);
			NavMeshAgent& agent = mesh.Agents[0];
			agent.MaxStep = 0.0f;
			// The floor at 23 cells above tile 0's bottom (0 m) and 13 above tile 1's (1 m): 2.3 m both, 0.0f + 23 x 0.1f and
			// 1.0f + 13 x 0.1f apart in float.
			for (size_t index = 0; index < 2; ++index)
			{
				NavMeshTile& tile = agent.Tiles[index];
				const uint16_t cells = index == 0 ? 23 : 13;
				tile.BoundsMin.y = index == 0 ? 0.0f : 1.0f;
				tile.BoundsMax.y = tile.BoundsMin.y + static_cast<float>(cells) * agent.CellHeight;
				for (size_t vertex = 0; vertex < tile.GetVertexCount(); ++vertex)
					tile.Vertices[vertex * 3 + 1] = cells;
				// Tile 0 in Recast's form, its detail vertices a cell above the polygon; tile 1's at the polygon.
				const float lift = index == 0 ? agent.CellHeight : 0.0f;
				tile.DetailVertices.clear();
				for (size_t vertex = 0; vertex < tile.GetVertexCount(); ++vertex)
				{
					const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex) + glm::vec3(0.0f, lift, 0.0f);
					tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
				}
			}
			REQUIRE(GetNavMeshVertexPosition(agent, agent.Tiles[0], 0).y != GetNavMeshVertexPosition(agent, agent.Tiles[1], 0).y);
			mesh.Links.push_back(NavMeshLink{ .Entity = UUID(32), .Kind = "Hop" });
			agent.Tiles[0].Links.push_back(NavMeshTileLink{ .Start = glm::vec3(24.0f, 2.3f, 6.4f), .End = glm::vec3(27.0f, 2.3f, 6.4f), .Link = 0 });
			const Status valid = ValidateNavMeshData(mesh);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			Scope<NavigationWorld> world = CreateWorld(mesh);
			const std::optional<NavigationPath> path = world->FindPath(0, glm::vec3(10.0f, 2.3f, 12.8f), glm::vec3(40.0f, 2.3f, 12.8f), AnyCorners);
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			// Across the portal, not by the link.
			CHECK(path->Crossings.empty());
			CHECK(world->IsLinkConnected(0, 0));
		}
	}

}
