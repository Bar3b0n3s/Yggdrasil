#include "TestsPCH.h"
#include "Support/NavigationTestScene.h"

#include "EditorCore/Navigation/NavMeshBuilder.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavModifierComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/NavigationBakeInput.h"
#include "Engine/Scene/Scene.h"

#include <doctest/doctest.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <format>
#include <utility>

namespace Engine {

	namespace Test {

		namespace {

			Entity AddBox(Scene& scene, std::string_view name, const glm::vec3& center, const glm::vec3& halfExtents,
				const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
			{
				Entity entity = scene.CreateEntity(name);
				entity.Patch<TransformComponent>([&center, &rotation](TransformComponent& transform)
				{
					transform.Translation = center;
					transform.Rotation = rotation;
				});
				entity.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = halfExtents });
				return entity;
			}

			void AddModifier(Scene& scene, std::string_view name, const glm::vec3& center, const glm::vec3& halfExtents, NavModifierKind kind, float cost)
			{
				Entity entity = scene.CreateEntity(name);
				entity.Patch<TransformComponent>([&center](TransformComponent& transform)
				{
					transform.Translation = center;
				});
				entity.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = kind, .Cost = cost, .HalfExtents = halfExtents });
			}

		}

		Entity AddNavigationArena(Scene& scene)
		{
			static_cast<void>(AddBox(scene, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(10.0f, 0.5f, 10.0f)));
			static_cast<void>(AddBox(scene, "Pillar", NavArenaPillarCenter, NavArenaPillarHalfExtents));
			static_cast<void>(AddBox(scene, "Platform", NavArenaPlatformCenter, NavArenaPlatformHalfExtents));
			// The ramp's top face runs from (-3, 0) to (3, 2) in XY: a slab 0.2 m thick, its centre half a thickness below
			// the top face's middle (0, 1), turned up by atan(2 / 6) about +Z.
			const float angle = std::atan2(2.0f, 6.0f);
			const glm::vec3 halfExtents(std::sqrt(40.0f) / 2.0f, 0.1f, 1.5f);
			const glm::quat rotation = glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f));
			const glm::vec3 center = glm::vec3(0.0f, 1.0f, 6.0f) - rotation * glm::vec3(0.0f, 0.1f, 0.0f);
			static_cast<void>(AddBox(scene, "Ramp", center, halfExtents, rotation));
			AddModifier(scene, "Lava", NavArenaLavaCenter, NavArenaLavaHalfExtents, NavModifierKind::NotWalkable, 1.0f);
			AddModifier(scene, "Mud", NavArenaCostCenter, NavArenaCostHalfExtents, NavModifierKind::Cost, NavArenaCost);

			Entity navigation = scene.CreateEntity("Navigation");
			NavigationComponent settings;
			settings.AgentTypes = { NavAgentType{ .Name = "Small", .Radius = 0.4f, .Height = 1.8f, .MaxSlope = 45.0f, .MaxStep = 0.4f },
				NavAgentType{ .Name = "Large", .Radius = 1.0f, .Height = 2.0f, .MaxSlope = 45.0f, .MaxStep = 0.4f } };
			settings.CellSize = 0.2f;
			settings.CellHeight = 0.1f;
			navigation.AddComponent<NavigationComponent>(settings);
			return navigation;
		}

		NavMeshData BakeNavigationScene(const Scene& scene, AssetManager& assets)
		{
			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, PhysicsLayerTable(), assets);
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			Result<NavMeshData> mesh = BuildNavMesh(*input);
			REQUIRE_MESSAGE(mesh.has_value(), mesh.error().ToString());
			return std::move(*mesh);
		}

		bool IsInsideFootprint(const glm::vec3& point, const glm::vec3& center, const glm::vec3& halfExtents, float margin)
		{
			return std::abs(point.x - center.x) < halfExtents.x + margin && std::abs(point.z - center.z) < halfExtents.z + margin;
		}

		Entity AddNavigationRidge(Scene& scene, const std::vector<float>& ledges)
		{
			// Terrace i spans x in [ledges[i], ledges[i + 1]] with its top at y = 2i; z in [2, 12].
			for (size_t terrace = 0; terrace + 1 < ledges.size(); ++terrace)
			{
				const float top = NavRidgeStepHeight * static_cast<float>(terrace);
				const float start = ledges[terrace];
				const float end = ledges[terrace + 1];
				static_cast<void>(AddBox(scene, std::format("Terrace{}", terrace), glm::vec3((start + end) * 0.5f, top - 1.0f, 7.0f), glm::vec3((end - start) * 0.5f, 1.0f, 5.0f)));
			}
			Entity navigation = scene.CreateEntity("Navigation");
			NavigationComponent settings;
			settings.AgentTypes = { NavAgentType{ .Name = "Goat", .Radius = 0.35f, .Height = 1.2f, .MaxSlope = 42.0f, .MaxStep = 0.4f },
				NavAgentType{ .Name = "Crab", .Radius = 0.2f, .Height = 0.4f, .MaxSlope = 30.0f, .MaxStep = 0.2f } };
			settings.CellSize = 0.25f;
			settings.CellHeight = 0.1f;
			navigation.AddComponent<NavigationComponent>(settings);
			return navigation;
		}

		Entity AddNavigationHall(Scene& scene, float minX, float maxX)
		{
			static_cast<void>(AddBox(scene, "Floor", glm::vec3((minX + maxX) * 0.5f, -0.5f, 0.0f), glm::vec3((maxX - minX) * 0.5f, 0.5f, NavHallHalfDepth)));
			Entity navigation = scene.CreateEntity("Navigation");
			NavigationComponent settings;
			settings.AgentTypes = { NavAgentType{ .Name = "Small", .Radius = 0.4f, .Height = 1.8f, .MaxSlope = 45.0f, .MaxStep = 0.4f } };
			settings.CellSize = 0.2f;
			settings.CellHeight = 0.1f;
			navigation.AddComponent<NavigationComponent>(settings);
			return navigation;
		}

		void AddNavigationWall(Scene& scene, std::string_view name, float x, float doorMinZ, float doorMaxZ)
		{
			const float halfHeight = NavHallWallHeight * 0.5f;
			const float below = (doorMinZ + NavHallHalfDepth) * 0.5f;
			const float above = (NavHallHalfDepth - doorMaxZ) * 0.5f;
			static_cast<void>(AddBox(scene, std::format("{}A", name), glm::vec3(x, halfHeight, -NavHallHalfDepth + below),
				glm::vec3(NavHallWallHalfThickness, halfHeight, below)));
			static_cast<void>(AddBox(scene, std::format("{}B", name), glm::vec3(x, halfHeight, NavHallHalfDepth - above),
				glm::vec3(NavHallWallHalfThickness, halfHeight, above)));
		}

		Entity AddNavPassage(Scene& scene, std::string_view name, const glm::vec3& center, const glm::vec3& halfExtents, NavPassageComponent passage)
		{
			Entity entity = scene.CreateEntity(name);
			entity.Patch<TransformComponent>([&center](TransformComponent& transform)
			{
				transform.Translation = center;
			});
			passage.HalfExtents = halfExtents;
			entity.AddComponent<NavPassageComponent>(passage);
			return entity;
		}

		Entity AddNavLink(Scene& scene, std::string_view name, const glm::vec3& start, const glm::vec3& end, NavLinkComponent link)
		{
			Entity entity = scene.CreateEntity(name);
			entity.Patch<TransformComponent>([&start](TransformComponent& transform)
			{
				transform.Translation = start;
			});
			link.End = end - start;
			entity.AddComponent<NavLinkComponent>(link);
			return entity;
		}

		void AddNavigationRamp(Scene& scene, const glm::vec3& from, const glm::vec3& to, float halfWidth)
		{
			const glm::vec2 run(to.x - from.x, to.y - from.y);
			const float length = std::sqrt(run.x * run.x + run.y * run.y);
			const glm::quat rotation = glm::angleAxis(std::atan2(run.y, run.x), glm::vec3(0.0f, 0.0f, 1.0f));
			const glm::vec3 topMiddle = (from + to) * 0.5f;
			static_cast<void>(AddBox(scene, "Ramp", topMiddle - rotation * glm::vec3(0.0f, 0.1f, 0.0f), glm::vec3(length * 0.5f, 0.1f, halfWidth), rotation));
		}

		Entity AddNavigationBeach(Scene& scene)
		{
			// The dry sand: x in [-20, 0] at y = 0.
			static_cast<void>(AddBox(scene, "Dunes", glm::vec3(-10.0f, -0.5f, 0.0f), glm::vec3(10.0f, 0.5f, 10.0f)));
			// The beach: a slab whose top runs from (0, 0) down NavBeachSlope degrees along +X for 20 m, its middle half a
			// thickness below the top face's middle.
			const float angle = glm::radians(NavBeachSlope);
			const glm::quat rotation = glm::angleAxis(-angle, glm::vec3(0.0f, 0.0f, 1.0f));
			const glm::vec3 topMiddle(10.0f * std::cos(angle), -10.0f * std::sin(angle), 0.0f);
			static_cast<void>(AddBox(scene, "Beach", topMiddle - rotation * glm::vec3(0.0f, 0.1f, 0.0f), glm::vec3(10.0f, 0.1f, 10.0f), rotation));
			// The tide's box over the whole beach, from above its top to below its foot.
			AddModifier(scene, "Tide", glm::vec3(10.0f, -2.0f, 0.0f), glm::vec3(10.5f, 3.0f, 10.5f), NavModifierKind::HeightBands, 1.0f);
			Entity navigation = scene.CreateEntity("Navigation");
			NavigationComponent settings;
			settings.AgentTypes = { NavAgentType{ .Name = "Crab", .Radius = 0.2f, .Height = 0.4f, .MaxSlope = 30.0f, .MaxStep = 0.2f } };
			settings.CellSize = 0.25f;
			settings.CellHeight = 0.05f;
			navigation.AddComponent<NavigationComponent>(settings);
			return navigation;
		}

		NavMeshData MakeGriddedTestMesh(int32_t firstX, int32_t z, int32_t count, bool joined, float height, float cellSize)
		{
			constexpr uint16_t N = NavMeshNullIndex;
			constexpr uint16_t T = static_cast<uint16_t>(NavTileCells);
			NavMeshData mesh;
			NavMeshAgent& agent = mesh.Agents.emplace_back();
			agent.Name = "Grid";
			agent.CellSize = cellSize;
			agent.CellHeight = cellSize;
			agent.TileCells = NavTileCells;
			for (int32_t index = 0; index < count; ++index)
			{
				NavMeshTile& tile = agent.Tiles.emplace_back();
				tile.X = firstX + index;
				tile.Z = z;
				const NavTileBounds bounds = GetNavTileBounds(tile.X, tile.Z, agent.CellSize);
				tile.BoundsMin = glm::vec3(bounds.Min.x, height, bounds.Min.y);
				tile.BoundsMax = glm::vec3(bounds.Max.x, height, bounds.Max.y);
				tile.VerticesPerPolygon = NavMeshMaxVerticesPerPolygon;
				// One square over the whole tile, its corners at cells (0, 0), (0, T), (T, T) and (T, 0): its edges run along the
				// tile's -X, +Z, +X and -Z borders, the -X and +X ones portals to the tiles beside it when joined.
				tile.Vertices = { 0, 0, 0, 0, 0, T, T, 0, T, T, 0, 0 };
				const uint16_t left = joined && index > 0 ? static_cast<uint16_t>(NavMeshPortalFlag | NavMeshPortalMinusX) : N;
				const uint16_t right = joined && index + 1 < count ? static_cast<uint16_t>(NavMeshPortalFlag | NavMeshPortalPlusX) : N;
				tile.Polygons = { 0, 1, 2, 3, N, N, left, N, right, N, N, N };
				tile.Areas = { NavMeshWalkableArea };
				tile.DetailMeshes = { 0, 4, 0, 2 };
				for (size_t vertex = 0; vertex < 4; ++vertex)
				{
					const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex);
					tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
				}
				// Two triangles, each flagging its two edges on the square's boundary (Recast's flags).
				tile.DetailTriangles = { 0, 1, 2, 0x05, 0, 2, 3, 0x14 };
			}
			return mesh;
		}

		NavMeshData MakeLargeTestNavMesh()
		{
			constexpr uint16_t N = NavMeshNullIndex;
			constexpr uint16_t Side = NavLargeMeshSide;
			constexpr uint16_t Row = Side + 1;
			NavMeshData mesh = MakeGriddedTestMesh(0, 0, 2, false);
			NavMeshAgent& agent = mesh.Agents[0];
			for (NavMeshTile& tile : agent.Tiles)
			{
				tile.Vertices.clear();
				tile.Polygons.clear();
				tile.Areas.clear();
				tile.DetailMeshes.clear();
				tile.DetailVertices.clear();
				tile.DetailTriangles.clear();
				for (uint16_t z = 0; z <= Side; ++z)
					for (uint16_t column = 0; column <= Side; ++column)
						tile.Vertices.insert(tile.Vertices.end(), { column, 0, z });
				for (uint16_t z = 0; z < Side; ++z)
				{
					for (uint16_t column = 0; column < Side; ++column)
					{
						const uint16_t polygon = static_cast<uint16_t>(z * Side + column);
						const uint16_t corner = static_cast<uint16_t>(z * Row + column);
						// Its corners (0, 0), (0, 1), (1, 1) and (1, 0), as MakeGriddedTestMesh's square; its edges face -X, +Z, +X
						// and -Z.
						const uint16_t vertices[4] = { corner, static_cast<uint16_t>(corner + Row), static_cast<uint16_t>(corner + Row + 1),
							static_cast<uint16_t>(corner + 1) };
						const uint16_t neighbours[4] = { column > 0 ? static_cast<uint16_t>(polygon - 1) : N, z + 1 < Side ? static_cast<uint16_t>(polygon + Side) : N,
							column + 1 < Side ? static_cast<uint16_t>(polygon + 1) : N, z > 0 ? static_cast<uint16_t>(polygon - Side) : N };
						tile.Polygons.insert(tile.Polygons.end(), { vertices[0], vertices[1], vertices[2], vertices[3], N, N });
						tile.Polygons.insert(tile.Polygons.end(), { neighbours[0], neighbours[1], neighbours[2], neighbours[3], N, N });
						tile.Areas.push_back(NavMeshWalkableArea);
						const uint32_t detailBase = static_cast<uint32_t>(tile.DetailVertices.size() / 3);
						tile.DetailMeshes.insert(tile.DetailMeshes.end(), { detailBase, 4, 2 * static_cast<uint32_t>(polygon), 2 });
						for (const uint16_t vertex : vertices)
						{
							const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex);
							tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
						}
						tile.DetailTriangles.insert(tile.DetailTriangles.end(), { 0, 1, 2, 0x05, 0, 2, 3, 0x14 });
					}
				}
			}
			mesh.Links = { NavMeshLink{ .Entity = UUID(0x51), .Kind = "Leap" } };
			agent.Tiles[0].Links = { NavMeshTileLink{ .Start = NavLargeMeshLinkStart, .End = glm::vec3(6.0f, 0.0f, 3.0f), .Bidirectional = false } };
			REQUIRE(ValidateNavMeshData(mesh).has_value());
			return mesh;
		}

		namespace {

			// Covers `tile` with `columns` x `rows` squares of one cell from its cell (firstColumn, 0), as MakeLargeTestNavMesh's
			// (corners (0, 0), (0, 1), (1, 1), (1, 0), edges facing -X, +Z, +X, -Z), each joined to the squares beside it unless
			// either is a wall (`isWall` of its column among the tile's squares and its row); the -X edges of the first column and
			// the +X edges of the last are `minusX` and `plusX` (a portal, or NavMeshNullIndex for a border), a wall's a border.
			void FillSquares(const NavMeshAgent& agent, NavMeshTile& tile, uint16_t firstColumn, uint16_t columns, uint16_t rows,
				const std::function<bool(uint16_t column, uint16_t row)>& isWall, uint16_t minusX, uint16_t plusX)
			{
				constexpr uint16_t N = NavMeshNullIndex;
				const uint16_t stride = static_cast<uint16_t>(columns + 1);
				tile.Vertices.clear();
				tile.Polygons.clear();
				tile.Areas.clear();
				tile.DetailMeshes.clear();
				tile.DetailVertices.clear();
				tile.DetailTriangles.clear();
				for (uint16_t row = 0; row <= rows; ++row)
					for (uint16_t column = 0; column <= columns; ++column)
						tile.Vertices.insert(tile.Vertices.end(), { static_cast<uint16_t>(firstColumn + column), 0, row });
				for (uint16_t row = 0; row < rows; ++row)
				{
					for (uint16_t column = 0; column < columns; ++column)
					{
						const uint16_t polygon = static_cast<uint16_t>(row * columns + column);
						const uint16_t corner = static_cast<uint16_t>(row * stride + column);
						const uint16_t vertices[4] = { corner, static_cast<uint16_t>(corner + stride), static_cast<uint16_t>(corner + stride + 1),
							static_cast<uint16_t>(corner + 1) };
						const bool wall = isWall(column, row);
						const auto joined = [wall, &isWall](bool inside, int neighbourColumn, int neighbourRow, int index)
						{
							if (!inside || wall || isWall(static_cast<uint16_t>(neighbourColumn), static_cast<uint16_t>(neighbourRow)))
								return N;
							return static_cast<uint16_t>(index);
						};
						const uint16_t left = column > 0 ? joined(true, column - 1, row, polygon - 1) : (wall ? N : minusX);
						const uint16_t right = column + 1 < columns ? joined(true, column + 1, row, polygon + 1) : (wall ? N : plusX);
						const uint16_t neighbours[4] = { left, joined(row + 1 < rows, column, row + 1, polygon + columns), right,
							joined(row > 0, column, row - 1, polygon - columns) };
						tile.Polygons.insert(tile.Polygons.end(), { vertices[0], vertices[1], vertices[2], vertices[3], N, N });
						tile.Polygons.insert(tile.Polygons.end(), { neighbours[0], neighbours[1], neighbours[2], neighbours[3], N, N });
						tile.Areas.push_back(NavMeshWalkableArea);
						const uint32_t detailBase = static_cast<uint32_t>(tile.DetailVertices.size() / 3);
						tile.DetailMeshes.insert(tile.DetailMeshes.end(), { detailBase, 4, 2 * static_cast<uint32_t>(polygon), 2 });
						for (const uint16_t vertex : vertices)
						{
							const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex);
							tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
						}
						tile.DetailTriangles.insert(tile.DetailTriangles.end(), { 0, 1, 2, 0x05, 0, 2, 3, 0x14 });
					}
				}
			}

		}

		NavMeshData MakeWalledGridMesh(const std::function<bool(uint16_t column, uint16_t row)>& isWall)
		{
			NavMeshData mesh = MakeGriddedTestMesh(0, 0, 1, false);
			FillSquares(mesh.Agents[0], mesh.Agents[0].Tiles[0], 0, NavWalledGridSide, NavWalledGridSide, isWall, NavMeshNullIndex, NavMeshNullIndex);
			const Status valid = ValidateNavMeshData(mesh);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			return mesh;
		}

		NavMeshData MakeTwoTileGridMesh(const std::function<bool(uint16_t column, uint16_t row)>& isWall)
		{
			constexpr uint16_t Side = NavTwoTileGridSide;
			NavMeshData mesh = MakeGriddedTestMesh(0, 0, 2, false);
			NavMeshAgent& agent = mesh.Agents[0];
			const auto second = [&isWall](uint16_t column, uint16_t row)
			{
				return isWall(static_cast<uint16_t>(column + Side), row);
			};
			FillSquares(agent, agent.Tiles[0], static_cast<uint16_t>(NavTileCells - Side), Side, Side, isWall, NavMeshNullIndex,
				static_cast<uint16_t>(NavMeshPortalFlag | NavMeshPortalPlusX));
			FillSquares(agent, agent.Tiles[1], 0, Side, Side, second, static_cast<uint16_t>(NavMeshPortalFlag | NavMeshPortalMinusX), NavMeshNullIndex);
			const Status valid = ValidateNavMeshData(mesh);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			return mesh;
		}

		glm::vec3 GetTwoTileGridPoint(float column, float row)
		{
			return glm::vec3((static_cast<float>(NavTileCells - NavTwoTileGridSide) + column + 0.5f) * 0.25f, 0.0f, (row + 0.5f) * 0.25f);
		}

		glm::vec3 GetWalledGridPoint(float column, float row)
		{
			return glm::vec3((column + 0.5f) * 0.25f, 0.0f, (row + 0.5f) * 0.25f);
		}

	}

}
