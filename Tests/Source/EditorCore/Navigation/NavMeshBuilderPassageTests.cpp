#include "TestsPCH.h"
#include "EditorCore/Navigation/NavMeshBuilder.h"

#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Scene/Components/NavModifierComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/NavigationBakeInput.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Support/AssetTestFixture.h"
#include "Support/NavigationTestScene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/TestData.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cfloat>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The bake's passages (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3C): the builder marks each
// NavPassage's box in its colour after the Cost boxes and gives each coloured polygon its passage, so no polygon straddles a
// doorway. The pure colouring and assignment are NavMeshPassagesTests.cpp's; the builder's other cases NavMeshBuilderTests.cpp's.

namespace Engine {

	namespace {

		// One polygon of a baked agent type, in world space: its tile, its vertices, its area and its passage.
		struct BakedPolygon
		{
			int32_t TileX = 0;
			int32_t TileZ = 0;
			std::vector<glm::vec3> Vertices{};
			uint8_t Area = 0;
			uint16_t Passage = 0;
		};

		std::vector<BakedPolygon> GetPolygons(const NavMeshAgent& agent)
		{
			std::vector<BakedPolygon> polygons;
			for (const NavMeshTile& tile : agent.Tiles)
			{
				for (size_t polygon = 0; polygon < tile.GetPolygonCount(); ++polygon)
				{
					BakedPolygon& baked = polygons.emplace_back();
					baked.TileX = tile.X;
					baked.TileZ = tile.Z;
					baked.Area = tile.Areas[polygon];
					baked.Passage = tile.PolygonPassages.empty() ? uint16_t{ 0 } : tile.PolygonPassages[polygon];
					for (uint32_t corner = 0; corner < GetNavMeshPolygonVertexCount(tile, polygon); ++corner)
						baked.Vertices.push_back(GetNavMeshVertexPosition(agent, tile, tile.Polygons[polygon * 2 * tile.VerticesPerPolygon + corner]));
				}
			}
			return polygons;
		}

		// The passage index (1 + its entry of the table) of `entity` in `mesh`, or 0.
		uint16_t GetPassageIndex(const NavMeshData& mesh, const Entity& entity)
		{
			for (size_t index = 0; index < mesh.Passages.size(); ++index)
			{
				if (mesh.Passages[index].Entity == entity.GetUUID())
					return static_cast<uint16_t>(index + 1);
			}
			return 0;
		}

		// Whether the XZ point `point` lies within the axis-aligned box from `low` to `high` grown by `margin`.
		bool IsWithin(const glm::vec3& point, const glm::vec2& low, const glm::vec2& high, float margin)
		{
			return point.x >= low.x - margin && point.x <= high.x + margin && point.z >= low.y - margin && point.z <= high.y + margin;
		}

		Result<NavMeshData> Bake(const Scene& scene, AssetManager& assets, const PhysicsLayerTable& layers = PhysicsLayerTable())
		{
			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, layers, assets);
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			return BuildNavMesh(*input);
		}

		// FeatureTest's physics layers at engine 0.14.0 (its .eproj's Physics.Layers and Collisions), which the recorded scenes'
		// Navigation components name.
		PhysicsLayerTable MakeFeatureTestLayers()
		{
			const std::vector<std::string> names = { "Default", "Ball", "Track", "Trigger", "Character", "Debris" };
			const std::vector<std::vector<std::string>> pairs = { { "Default", "Default" }, { "Default", "Ball" }, { "Default", "Track" },
				{ "Default", "Character" }, { "Default", "Debris" }, { "Ball", "Ball" }, { "Ball", "Track" }, { "Ball", "Trigger" }, { "Character", "Track" },
				{ "Character", "Trigger" }, { "Debris", "Track" }, { "Debris", "Debris" } };
			Result<PhysicsLayerTable> layers = PhysicsLayerTable::Create(names, pairs);
			REQUIRE_MESSAGE(layers.has_value(), layers.error().ToString());
			return std::move(*layers);
		}

		// A recorded scene (Tests/Data/Navigation/<name>.scene) loaded into `scene`, its Script components left out (the bake
		// never reads them, and their fields need their scripts' schemas).
		void LoadRecordedScene(Scene& scene, std::string_view name)
		{
			const Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath(std::format("Navigation/{}.scene", name)));
			REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
			Json document = Json::parse(std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size()), nullptr, false);
			REQUIRE_FALSE(document.is_discarded());
			for (Json& entity : document["Entities"])
				entity["Components"].erase("Script");
			document["ComponentVersions"].erase("Script");
			LoadReport report;
			const Status loaded = SceneSerializer::FromJson(scene, document, {}, report);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
		}

	}

	TEST_SUITE("EditorCore")
	{
		// A doorway's passage box marks the doorway and a little of each room; Recast's regions never merge across areas, so
		// every polygon of the passage lies inside its box (within the contours' simplification) and no other polygon reaches
		// into it.
		TEST_CASE("NavMeshBuilder: a doorway passage's polygons lie inside its box and no polygon straddles its edge")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationHall(scene, -12.0f, 12.0f));
			Test::AddNavigationWall(scene, "Wall", 0.0f, -1.0f, 1.0f);
			const Entity door = Test::AddNavPassage(scene, "Door", glm::vec3(0.0f), glm::vec3(0.6f, 1.25f, 1.0f));
			const Result<NavMeshData> built = Bake(scene, assets.GetManager());
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			REQUIRE(built->Passages.size() == 1);
			CHECK(built->Passages[0].Entity == door.GetUUID());
			CHECK(built->Passages[0].MinY == -1.25f);
			CHECK(built->Passages[0].MaxY == 1.25f);
			// Every area is the walkable one (the passage costs 1); no area cost was added.
			CHECK(built->AreaCosts.empty());
			const NavMeshAgent& agent = built->Agents[0];
			const float tolerance = 2.0f * agent.CellSize;
			size_t inDoor = 0;
			bool west = false;
			bool east = false;
			for (const BakedPolygon& polygon : GetPolygons(agent))
			{
				CHECK(polygon.Area == NavMeshWalkableArea);
				if (polygon.Passage == 1)
				{
					++inDoor;
					for (const glm::vec3& vertex : polygon.Vertices)
						CHECK(IsWithin(vertex, glm::vec2(-0.6f, -1.0f), glm::vec2(0.6f, 1.0f), tolerance));
					continue;
				}
				CHECK(polygon.Passage == 0);
				// Outside the passage: no vertex deep inside its box.
				for (const glm::vec3& vertex : polygon.Vertices)
				{
					CHECK_FALSE(IsWithin(vertex, glm::vec2(-0.6f, -1.0f), glm::vec2(0.6f, 1.0f), -tolerance));
					west = west || vertex.x < -1.0f;
					east = east || vertex.x > 1.0f;
				}
			}
			CHECK(inDoor > 0);
			CHECK(west);
			CHECK(east);
		}

		// Two leaves of a double door whose boxes share an edge take different colours, so their polygons never merge; a passage
		// across the world grid's tile border marks polygons in both tiles, each with its one index.
		TEST_CASE("NavMeshBuilder: two touching passages stay apart, and a passage across a tile border keeps its one index")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// The hall spans the tile border at x = 51.2 m (256 cells of 0.2 m).
			static_cast<void>(Test::AddNavigationHall(scene, 30.0f, 66.0f));
			Test::AddNavigationWall(scene, "Wall", 40.0f, -2.0f, 2.0f);
			const Entity left = Test::AddNavPassage(scene, "Left", glm::vec3(40.0f, 0.0f, -1.0f), glm::vec3(0.6f, 1.25f, 1.0f));
			const Entity right = Test::AddNavPassage(scene, "Right", glm::vec3(40.0f, 0.0f, 1.0f), glm::vec3(0.6f, 1.25f, 1.0f));
			const Entity bridge = Test::AddNavPassage(scene, "Bridge", glm::vec3(51.2f, 0.0f, 3.0f), glm::vec3(3.0f, 1.25f, 1.5f));
			const Result<NavMeshData> built = Bake(scene, assets.GetManager());
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			REQUIRE(built->Passages.size() == 3);
			const uint16_t leftIndex = GetPassageIndex(*built, left);
			const uint16_t rightIndex = GetPassageIndex(*built, right);
			const uint16_t bridgeIndex = GetPassageIndex(*built, bridge);
			REQUIRE(leftIndex != 0);
			REQUIRE(rightIndex != 0);
			REQUIRE(bridgeIndex != 0);
			const NavMeshAgent& agent = built->Agents[0];
			const float cell = agent.CellSize;
			size_t lefts = 0;
			size_t rights = 0;
			std::vector<int32_t> bridgeTiles;
			for (const BakedPolygon& polygon : GetPolygons(agent))
			{
				if (polygon.Passage == leftIndex)
				{
					++lefts;
					for (const glm::vec3& vertex : polygon.Vertices)
						CHECK(vertex.z <= 2.0f * cell);
				}
				else if (polygon.Passage == rightIndex)
				{
					++rights;
					for (const glm::vec3& vertex : polygon.Vertices)
						CHECK(vertex.z >= -2.0f * cell);
				}
				else if (polygon.Passage == bridgeIndex)
				{
					bridgeTiles.push_back(polygon.TileX);
					for (const glm::vec3& vertex : polygon.Vertices)
						CHECK(IsWithin(vertex, glm::vec2(48.2f, 1.5f), glm::vec2(54.2f, 4.5f), 2.0f * cell));
				}
			}
			CHECK(lefts > 0);
			CHECK(rights > 0);
			CHECK(std::ranges::count(bridgeTiles, 0) > 0);
			CHECK(std::ranges::count(bridgeTiles, 1) > 0);
		}

		// NotWalkable's holes are cut before the erosion and never marked again; a passage is marked after the Cost boxes, so it
		// wins over them; a passage in a HeightBands box takes a colour per band parity, so its polygons still follow the bands.
		TEST_CASE("NavMeshBuilder: NotWalkable wins over a passage, a passage over a Cost box, and a passage in a HeightBands box keeps its bands")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationHall(scene, -12.0f, 12.0f));
			// A NotWalkable hole in the middle of a gate's box, and a Cost box over a cheaper gate.
			const Entity gate = Test::AddNavPassage(scene, "Gate", glm::vec3(-6.0f, 0.0f, 0.0f), glm::vec3(2.0f, 1.25f, 2.0f));
			Entity hole = scene.CreateEntity("Hole");
			hole.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-6.0f, 0.0f, 0.0f);
			});
			hole.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::NotWalkable, .HalfExtents = glm::vec3(1.0f, 1.0f, 1.0f) });
			Entity mud = scene.CreateEntity("Mud");
			mud.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.0f, 0.0f, 0.0f);
			});
			mud.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::Cost, .Cost = 5.0f, .HalfExtents = glm::vec3(4.0f, 1.0f, 4.0f) });
			const Entity plank = Test::AddNavPassage(scene, "Plank", glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(1.5f, 1.25f, 1.5f), NavPassageComponent{ .Cost = 2.0f });
			// A slope under a HeightBands box beyond the hall's +X end, with a passage across it.
			Entity slope = Test::AddBoxBody(scene, "Slope", glm::vec3(17.9f, -1.14f, 0.0f), glm::vec3(6.0f, 0.1f, 4.0f), std::nullopt);
			slope.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(-10.0f), glm::vec3(0.0f, 0.0f, 1.0f));
			});
			Entity tide = scene.CreateEntity("Tide");
			tide.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(18.0f, -1.0f, 0.0f);
			});
			tide.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::HeightBands, .HalfExtents = glm::vec3(6.5f, 3.0f, 3.0f) });
			const Entity sluice = Test::AddNavPassage(scene, "Sluice", glm::vec3(18.0f, -1.0f, 0.0f), glm::vec3(3.0f, 3.0f, 2.0f));
			const Result<NavMeshData> built = Bake(scene, assets.GetManager());
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			// The costs (the mud's 5, the plank's 2, sorted), then the bands' two areas.
			REQUIRE(built->AreaCosts == std::vector<float>{ 2.0f, 5.0f, 1.0f, 1.0f });
			const NavMeshAgent& agent = built->Agents[0];
			const float cell = agent.CellSize;
			size_t gates = 0;
			size_t planks = 0;
			size_t mudded = 0;
			size_t sluices = 0;
			for (const BakedPolygon& polygon : GetPolygons(agent))
			{
				glm::vec2 centroid(0.0f);
				float lowest = FLT_MAX;
				float highest = -FLT_MAX;
				for (const glm::vec3& vertex : polygon.Vertices)
				{
					centroid += glm::vec2(vertex.x, vertex.z) / static_cast<float>(polygon.Vertices.size());
					lowest = std::min(lowest, vertex.y);
					highest = std::max(highest, vertex.y);
				}
				// No polygon lies in the hole, the gate's or any other.
				CHECK_FALSE(IsWithin(glm::vec3(centroid.x, 0.0f, centroid.y), glm::vec2(-7.0f, -1.0f), glm::vec2(-5.0f, 1.0f), -cell));
				if (polygon.Passage == GetPassageIndex(*built, gate))
				{
					++gates;
					CHECK(polygon.Area == NavMeshWalkableArea);
				}
				else if (polygon.Passage == GetPassageIndex(*built, plank))
				{
					// The plank's own cost (area 1, cost 2), not the mud's.
					++planks;
					CHECK(polygon.Area == 1);
				}
				else if (polygon.Passage == GetPassageIndex(*built, sluice))
				{
					// Within a band and a cell or two of height, as the bands' polygons are.
					++sluices;
					CHECK(polygon.Area == NavMeshWalkableArea);
					CHECK(highest - lowest <= NavHeightBandStep + 2.0f * agent.CellHeight + 0.05f);
				}
				else if (polygon.Area == 2)
				{
					++mudded;
				}
			}
			CHECK(gates > 0);
			CHECK(planks > 0);
			CHECK(mudded > 0);
			// The slope falls about 1 m under the sluice's 6 m: several bands.
			CHECK(sluices >= 2);
		}

		// A ladder's NavLink on the entity of a passage belongs to it: each agent type's tile link carries the passage's index, so
		// the link closes with the passage; a link of another entity carries none. A passage that marks only its link is not
		// empty.
		TEST_CASE("NavMeshBuilder: a NavLink on a passage's entity carries its index")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 64.0f, 128.0f }));
			Entity ladder = Test::AddNavLink(scene, "Ladder", glm::vec3(62.0f, 0.0f, 7.0f), glm::vec3(66.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Climb" });
			// The passage's box is narrower than a cell and holds no column's centre, so it marks no polygon: the ladder is all it
			// closes.
			ladder.AddComponent<NavPassageComponent>(NavPassageComponent{ .HalfExtents = glm::vec3(0.01f, 1.0f, 0.01f), .Key = "Cellar" });
			const Entity leap = Test::AddNavLink(scene, "Leap", glm::vec3(62.0f, 0.0f, 9.0f), glm::vec3(66.0f, 2.0f, 9.0f), NavLinkComponent{ .Kind = "Leap" });
			const Entity loft = Test::AddNavPassage(scene, "Loft", glm::vec3(30.0f, 20.0f, 7.0f), glm::vec3(1.0f));
			const Result<NavMeshData> built = Bake(scene, assets.GetManager());
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			const uint16_t ladderIndex = GetPassageIndex(*built, ladder);
			REQUIRE(ladderIndex != 0);
			REQUIRE(GetPassageIndex(*built, loft) != 0);
			REQUIRE(built->Links.size() == 2);
			size_t carried = 0;
			for (const NavMeshAgent& agent : built->Agents)
			{
				for (const NavMeshTile& tile : agent.Tiles)
				{
					for (const NavMeshTileLink& link : tile.Links)
					{
						const UUID entity = built->Links[link.Link].Entity;
						CHECK(link.Passage == (entity == ladder.GetUUID() ? ladderIndex : uint16_t{ 0 }));
						carried += link.Passage != 0 ? 1 : 0;
					}
					// Neither passage's box marks the terraces' surfaces.
					for (const uint16_t passage : tile.PolygonPassages)
						CHECK(passage == 0);
				}
			}
			// Both agent types hold the ladder.
			CHECK(carried == 2);
			static_cast<void>(leap);
		}

		// Colours share the mesh's 62 area ids with the costs and bands, counting down from 62: a tile whose touching passages
		// need more than the costs leave fails the bake, naming the tile, its agent type and its passages.
		TEST_CASE("NavMeshBuilder: a tile needing more passage colours than its free area ids fails the bake, naming the tile and its passages")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationHall(scene, -12.0f, 12.0f));
			// 60 distinct costs, each a small box at the hall's -X end: ids 61 and 62 are left for colours.
			for (int cost = 0; cost < 60; ++cost)
			{
				Entity box = scene.CreateEntity(std::format("Cost{}", cost));
				box.Patch<TransformComponent>([cost](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(-11.0f, 0.0f, -5.5f + 0.18f * static_cast<float>(cost));
				});
				box.AddComponent<NavModifierComponent>(
					NavModifierComponent{ .Kind = NavModifierKind::Cost, .Cost = 2.0f + static_cast<float>(cost), .HalfExtents = glm::vec3(0.05f) });
			}
			// Two touching passages fit; a third touching both does not.
			const Entity first = Test::AddNavPassage(scene, "First", glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(1.0f, 1.25f, 1.0f));
			const Entity second = Test::AddNavPassage(scene, "Second", glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 1.25f, 1.0f));
			REQUIRE(Bake(scene, assets.GetManager()).has_value());
			const Entity third = Test::AddNavPassage(scene, "Third", glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(1.0f, 1.25f, 1.0f));
			const Result<NavMeshData> refused = Bake(scene, assets.GetManager());
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			const std::string text = refused.error().ToString();
			// The first failing tile in grid order (Z, then X): the passages meet the four tiles round the origin.
			CHECK(text.contains("tile (-1, -1)"));
			CHECK(text.contains("'Small'"));
			for (const Entity& passage : { first, second, third })
				CHECK(text.contains(passage.GetUUID().ToString()));
			CHECK_FALSE(refused.error().GetHint().empty());
		}

		// The scenes FeatureTest's meshes were baked from at engine 0.14.0, the last format 2 bake (Tests/Data/Navigation/*V2.*,
		// recorded): baked again, each makes the mesh it made then (its polygons, areas, detail meshes, links and hash), now with
		// no passage.
		TEST_CASE("NavMeshBuilder: a scene without passages bakes the polygons, areas, detail and links it baked before")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			for (const std::string_view name : { std::string_view("NavigationV2"), std::string_view("NavigationLinksV2") })
			{
				CAPTURE(name);
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				LoadRecordedScene(scene, name);
				const Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath(std::format("Navigation/{}.navmesh", name)));
				REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
				const Result<NavMeshData> recorded = ReadNavMeshSource(*bytes);
				REQUIRE_MESSAGE(recorded.has_value(), recorded.error().ToString());
				const Result<NavMeshData> built = Bake(scene, assets.GetManager(), MakeFeatureTestLayers());
				REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
				CHECK(built->InputHash == recorded->InputHash);
				CHECK(built->AreaCosts == recorded->AreaCosts);
				CHECK(built->Links == recorded->Links);
				CHECK(built->Passages.empty());
				CHECK(built->Agents == recorded->Agents);
			}
		}
	}

}
