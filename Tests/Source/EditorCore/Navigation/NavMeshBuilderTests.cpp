#include "TestsPCH.h"
#include "EditorCore/Navigation/NavMeshBuilder.h"

#include "Engine/App/ProcessContext.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Jobs/MainThreadQueue.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavModifierComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/NavigationBakeInput.h"
#include "Engine/Scene/Scene.h"
#include "Support/AssetTestFixture.h"
#include "Support/DeathTest.h"
#include "Support/NavigationTestScene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <RecastAlloc.h>
#include <RecastAssert.h>

#include <doctest/doctest.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The navigation bake's builder and Recast's process-level hooks (EditorCore/Navigation/NavMeshBuilder.h;
// Docs/Decisions/0045-m30-navigation.md).

namespace Engine {

	namespace {

		// The bake input of `scene` with the default project's one layer.
		NavigationBakeInput CollectInput(const Scene& scene, AssetManager& assets)
		{
			Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, PhysicsLayerTable(), assets);
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			return std::move(*input);
		}

		// The agent named `name` of `mesh`.
		const NavMeshAgent& FindAgent(const NavMeshData& mesh, std::string_view name)
		{
			const auto found = std::find_if(mesh.Agents.begin(), mesh.Agents.end(), [name](const NavMeshAgent& agent)
			{
				return agent.Name == name;
			});
			REQUIRE(found != mesh.Agents.end());
			return *found;
		}

		// Every polygon vertex of `agent`'s tiles in world space.
		std::vector<glm::vec3> GetPolygonVertices(const NavMeshAgent& agent)
		{
			std::vector<glm::vec3> vertices;
			for (const NavMeshTile& tile : agent.Tiles)
				for (size_t index = 0; index < tile.GetVertexCount(); ++index)
					vertices.push_back(GetNavMeshVertexPosition(agent, tile, index));
			return vertices;
		}

		// Every polygon's area of `agent`'s tiles.
		std::vector<uint8_t> GetPolygonAreas(const NavMeshAgent& agent)
		{
			std::vector<uint8_t> areas;
			for (const NavMeshTile& tile : agent.Tiles)
				areas.insert(areas.end(), tile.Areas.begin(), tile.Areas.end());
			return areas;
		}

		// The area of the polygon of `agent` whose XZ footprint holds the XZ point `point`, or nullopt where no polygon does.
		std::optional<uint8_t> FindAreaAt(const NavMeshAgent& agent, const glm::vec2& point)
		{
			for (const NavMeshTile& tile : agent.Tiles)
			{
				const size_t slots = tile.VerticesPerPolygon;
				for (size_t polygon = 0; polygon < tile.GetPolygonCount(); ++polygon)
				{
					const uint32_t count = GetNavMeshPolygonVertexCount(tile, polygon);
					bool left = false;
					bool right = false;
					for (uint32_t corner = 0; corner < count; ++corner)
					{
						const glm::vec3 a = GetNavMeshVertexPosition(agent, tile, tile.Polygons[polygon * 2 * slots + corner]);
						const glm::vec3 b = GetNavMeshVertexPosition(agent, tile, tile.Polygons[polygon * 2 * slots + (corner + 1) % count]);
						const float side = (b.x - a.x) * (point.y - a.z) - (b.z - a.z) * (point.x - a.x);
						left = left || side > 0.0f;
						right = right || side < 0.0f;
					}
					if (!(left && right))
						return tile.Areas[polygon];
				}
			}
			return std::nullopt;
		}

		// The XZ distance of `point` from the footprint of the axis-aligned box at `center` with `halfExtents` (0 inside it).
		float GetFootprintDistance(const glm::vec3& point, const glm::vec3& center, const glm::vec3& halfExtents)
		{
			const glm::vec2 outside = glm::max(glm::abs(glm::vec2(point.x - center.x, point.z - center.z)) - glm::vec2(halfExtents.x, halfExtents.z), glm::vec2(0.0f));
			return std::sqrt(glm::dot(outside, outside));
		}

		// A 20 x 20 m floor whose top is at y = 0 and a Navigation component of one agent type, `agent`.
		void AddFloor(Scene& scene, const NavAgentType& agent = {})
		{
			static_cast<void>(Test::AddBoxBody(scene, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(10.0f, 0.5f, 10.0f), std::nullopt));
			Entity navigation = scene.CreateEntity("Navigation");
			NavigationComponent settings;
			settings.AgentTypes = { agent };
			navigation.AddComponent<NavigationComponent>(settings);
		}

		// A NavModifier `name` 1 m tall at the XZ point `center`.
		void AddModifier(Scene& scene, std::string_view name, const glm::vec2& center, const glm::vec2& halfExtents, NavModifierKind kind, float cost)
		{
			Entity entity = scene.CreateEntity(name);
			entity.Patch<TransformComponent>([&center](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(center.x, 0.0f, center.y);
			});
			entity.AddComponent<NavModifierComponent>(
				NavModifierComponent{ .Kind = kind, .Cost = cost, .HalfExtents = glm::vec3(halfExtents.x, 0.5f, halfExtents.y) });
		}

		// Recast's allocations while a FailingRecastAllocator is in place: the live count, and which allocation of at least
		// LargeRecastAllocation bytes fails.
		constexpr size_t LargeRecastAllocation = 4096;
		struct FailingRecastAllocations
		{
			std::atomic<size_t> Live{ 0 };
			std::atomic<size_t> LargeSeen{ 0 };
			size_t FailingLarge = 0; // 1 for the first large allocation
		};

		FailingRecastAllocations& GetFailingRecastAllocations()
		{
			static FailingRecastAllocations s_Allocations;
			return s_Allocations;
		}

		void* AllocateFailing(size_t size, rcAllocHint /*hint*/)
		{
			FailingRecastAllocations& allocations = GetFailingRecastAllocations();
			if (size >= LargeRecastAllocation && allocations.LargeSeen.fetch_add(1) + 1 == allocations.FailingLarge)
				return nullptr;
			void* memory = std::malloc(size);
			if (memory != nullptr)
				allocations.Live.fetch_add(1);
			return memory;
		}

		void FreeFailing(void* memory)
		{
			if (memory == nullptr)
				return;
			GetFailingRecastAllocations().Live.fetch_sub(1);
			std::free(memory);
		}

		// Recast's allocator for its lifetime: the C runtime's heap, counted, failing the `failingLarge`-th allocation of at
		// least LargeRecastAllocation bytes; the process's hooks come back at its end.
		class FailingRecastAllocator
		{
		public:
			explicit FailingRecastAllocator(size_t failingLarge)
			{
				RemoveNavMeshBuildHooks();
				FailingRecastAllocations& allocations = GetFailingRecastAllocations();
				allocations.Live.store(0);
				allocations.LargeSeen.store(0);
				allocations.FailingLarge = failingLarge;
				rcAllocSetCustom(&AllocateFailing, &FreeFailing);
			}
			~FailingRecastAllocator()
			{
				rcAllocSetCustom(nullptr, nullptr);
				InstallNavMeshBuildHooks();
			}
			FailingRecastAllocator(const FailingRecastAllocator&) = delete;
			FailingRecastAllocator& operator=(const FailingRecastAllocator&) = delete;
		};

	}

	ENGINE_DEATH_TEST("EditorCore/RecastAssertReachesTheEngineHandler")
	{
		// A condition the compiler cannot fold: no Recast allocation is live in a fresh child process.
		const size_t live = GetLiveNavMeshBuildAllocationCount();
		rcAssert(live == 1);
	}

	ENGINE_DEATH_TEST("EditorCore/RecastHooksRemovedUnderLiveAllocation")
	{
		void* block = rcAlloc(16, RC_ALLOC_PERM);
		if (block != nullptr)
			RemoveNavMeshBuildHooks();
	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("NavMeshBuilder: the Tests main hands Recast's hooks to the process context, as the editor does")
		{
			const ProcessContext* context = ProcessContext::GetCurrent();
			REQUIRE(context != nullptr);
			CHECK(context->GetSpecification().NavMeshBuildHooks.Install == &InstallNavMeshBuildHooks);
			CHECK(context->GetSpecification().NavMeshBuildHooks.Remove == &RemoveNavMeshBuildHooks);
			CHECK(AreNavMeshBuildHooksInstalled());
			// No bake leaves Recast's working data behind.
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		TEST_CASE("NavMeshBuilder: the allocator hook counts every live Recast allocation")
		{
			void* first = rcAlloc(64, RC_ALLOC_TEMP);
			REQUIRE(first != nullptr);
			void* second = rcAlloc(32, RC_ALLOC_PERM);
			REQUIRE(second != nullptr);
			CHECK(GetLiveNavMeshBuildAllocationCount() == 2);
			rcFree(first);
			rcFree(second);
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
			// Freeing null frees nothing and counts nothing.
			rcFree(nullptr);
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		TEST_CASE("NavMeshBuilder: a failed Recast assert reaches the engine's assert handler")
		{
			ENGINE_CHECK_DEATH("EditorCore/RecastAssertReachesTheEngineHandler", "Recast: assertion failed");
		}

		TEST_CASE("NavMeshBuilder: removing the hooks refuses a live Recast allocation")
		{
			ENGINE_CHECK_DEATH("EditorCore/RecastHooksRemovedUnderLiveAllocation", "live Recast allocation");
		}

		// World Tree's brief 1 ("How the game will check it") on the bake's side: the arena's walkable floor and platform are
		// meshed, the pillar and the lava channel are not, each agent type keeps its radius from them, the mud patch carries its
		// cost, and no Recast allocation outlives the bake. The paths themselves are the queries' cases.
		TEST_CASE("NavMeshBuilder: the arena's mesh keeps each agent type's clearance from the pillar and the lava and marks the mud's cost")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			static_cast<void>(Test::AddNavigationArena(fixture.GetScene()));
			const NavigationBakeInput input = CollectInput(fixture.GetScene(), assets.GetManager());
			const Result<NavMeshData> built = BuildNavMesh(input);
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
			CHECK(ValidateNavMeshData(*built).has_value());
			CHECK(built->InputHash == HashNavigationBakeInput(input));
			REQUIRE(built->AreaCosts.size() == 1);
			CHECK(built->AreaCosts[0] == Test::NavArenaCost);
			REQUIRE(built->Agents.size() == 2);
			CHECK(built->Agents[0].Name == "Small");
			CHECK(built->Agents[1].Name == "Large");

			for (const NavMeshAgent* agent : { &FindAgent(*built, "Small"), &FindAgent(*built, "Large") })
			{
				CAPTURE(agent->Name);
				REQUIRE(agent->GetPolygonCount() > 0);
				// The clearance, less a cell of the voxels' rounding: each vertex's distance in XZ from the footprint (Recast's
				// erosion is a distance, so around a box's corner the clearance is a quarter circle, not the grown box's square).
				const float clearance = agent->Radius - agent->CellSize;
				bool onPlatform = false;
				bool onFloor = false;
				for (const glm::vec3& vertex : GetPolygonVertices(*agent))
				{
					CAPTURE(vertex.x);
					CAPTURE(vertex.z);
					CHECK(GetFootprintDistance(vertex, Test::NavArenaPillarCenter, Test::NavArenaPillarHalfExtents) >= clearance);
					// The channel's footprint, at the floor's height (the platform is far from it).
					if (vertex.y < 0.5f)
						CHECK(GetFootprintDistance(vertex, Test::NavArenaLavaCenter, Test::NavArenaLavaHalfExtents) >= clearance);
					onPlatform = onPlatform
						|| (vertex.y > 1.8f && Test::IsInsideFootprint(vertex, Test::NavArenaPlatformCenter, Test::NavArenaPlatformHalfExtents, 0.0f));
					onFloor = onFloor || std::abs(vertex.y) < 0.3f;
				}
				CHECK(onPlatform);
				CHECK(onFloor);
				// The mud's polygons carry area 1, the cost's; every other polygon the walkable area.
				const std::vector<uint8_t> areas = GetPolygonAreas(*agent);
				CHECK(std::any_of(areas.begin(), areas.end(), [](uint8_t area)
				{
					return area == 1;
				}));
				for (const uint8_t area : areas)
					CHECK((area == 1 || area == NavMeshWalkableArea));
			}
			CHECK(FindAgent(*built, "Small").Radius == 0.4f);
			CHECK(FindAgent(*built, "Large").Radius == 1.0f);
		}

		// The acceptance "two bakes give identical bytes", on the builder's side.
		TEST_CASE("NavMeshBuilder: equal inputs build byte-identical meshes")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			static_cast<void>(Test::AddNavigationArena(fixture.GetScene()));
			const Result<NavMeshData> first = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
			const Result<NavMeshData> second = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
			REQUIRE(first.has_value());
			REQUIRE(second.has_value());
			CHECK(WriteNavMeshSource(*first) == WriteNavMeshSource(*second));
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3C, S14's "Ridgeback is 1.2 km long"): a strip longer
		// than the 4,096 cells one heightfield held bakes into tiles of 51.2 m, joined so a path runs its whole length.
		TEST_CASE("NavMeshBuilder: a 1.6 km strip bakes into tiles at 0.2 m cells")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddBoxBody(scene, "Strip", glm::vec3(800.0f, -0.5f, 6.0f), glm::vec3(800.0f, 0.5f, 4.0f), std::nullopt));
			Entity navigation = scene.CreateEntity("Navigation");
			navigation.AddComponent<NavigationComponent>();
			const Result<NavMeshData> built = BuildNavMesh(CollectInput(scene, assets.GetManager()));
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			CHECK(ValidateNavMeshData(*built).has_value());
			const NavMeshAgent& agent = built->Agents[0];
			CHECK(agent.CellSize == 0.2f);
			CHECK(agent.TileCells == NavTileCells);
			// x in [0, 1600] m lies on tiles 0 to 31 (31 x 51.2 m = 1,587.2 m), z in [2, 10] m on row 0; the border's tile -1
			// keeps no polygon.
			REQUIRE(agent.Tiles.size() == 32);
			for (size_t index = 0; index < agent.Tiles.size(); ++index)
			{
				CHECK(agent.Tiles[index].X == static_cast<int32_t>(index));
				CHECK(agent.Tiles[index].Z == 0);
				CHECK(agent.Tiles[index].GetPolygonCount() > 0);
			}
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(*built);
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			const std::optional<NavigationPath> path = (*world)->FindPath(0, glm::vec3(5.0f, 0.0f, 6.0f), glm::vec3(1595.0f, 0.0f, 6.0f), 256);
			REQUIRE(path.has_value());
			CHECK(path->Complete);
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		// The tiles are jobs that take and return values, assembled in grid order, so the worker count changes nothing.
		TEST_CASE("NavMeshBuilder: equal inputs build byte-identical tiled meshes whatever the number of workers")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			static_cast<void>(Test::AddNavigationArena(fixture.GetScene()));
			// M51 (the W51.2 review): with a link from the floor to the platform, which every worker count keeps.
			static_cast<void>(Test::AddNavLink(fixture.GetScene(), "Hop", glm::vec3(6.0f, 0.0f, 1.0f), glm::vec3(6.0f, 2.0f, 4.0f), NavLinkComponent{ .Kind = "Hop" }));
			const NavigationBakeInput input = CollectInput(fixture.GetScene(), assets.GetManager());
			const Result<NavMeshData> alone = BuildNavMesh(input);
			REQUIRE_MESSAGE(alone.has_value(), alone.error().ToString());
			REQUIRE(alone->Agents[0].Tiles.size() == 4);
			REQUIRE(alone->Links.size() == 1);
			const Buffer expected = WriteNavMeshSource(*alone);
			MainThreadQueue queue;
			for (const uint32_t workers : { 0U, 1U, 4U })
			{
				CAPTURE(workers);
				JobSystem jobs(workers, queue);
				const Result<NavMeshData> built = BuildNavMesh(input, &jobs);
				REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
				CHECK(WriteNavMeshSource(*built) == expected);
			}
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		// One world grid (decision 3A, the interface M65 joins islands on): an island baked alone gives the tiles a bake of a
		// larger world gives where no other geometry reaches them, at its own heights.
		TEST_CASE("NavMeshBuilder: an island bakes the same tiles alone as beside another, on one world grid")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			const auto addIsland = [](Scene& scene, std::string_view name, const glm::vec3& top, float halfWidth)
			{
				static_cast<void>(Test::AddBoxBody(scene, name, top - glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(halfWidth, 2.0f, halfWidth), std::nullopt));
				static_cast<void>(Test::AddBoxBody(scene, std::string(name) + "Rock", top + glm::vec3(3.0f, 0.5f, -2.0f), glm::vec3(1.0f, 0.5f, 1.0f), std::nullopt));
			};
			const auto addNavigation = [](Scene& scene)
			{
				Entity navigation = scene.CreateEntity("Navigation");
				NavigationComponent settings;
				settings.AgentTypes = { NavAgentType{ .Name = "Goat", .Radius = 0.35f }, NavAgentType{ .Name = "Crab", .Radius = 0.2f, .MaxSlope = 30.0f } };
				navigation.AddComponent<NavigationComponent>(settings);
			};
			Test::SceneTestFixture alone;
			addIsland(alone.GetScene(), "Landfall", glm::vec3(20.0f, 1.5f, 30.0f), 30.0f);
			addNavigation(alone.GetScene());
			Test::SceneTestFixture world;
			addIsland(world.GetScene(), "Landfall", glm::vec3(20.0f, 1.5f, 30.0f), 30.0f);
			addIsland(world.GetScene(), "Ridgeback", glm::vec3(-420.0f, 37.0f, 380.0f), 45.0f);
			addNavigation(world.GetScene());
			const Result<NavMeshData> island = BuildNavMesh(CollectInput(alone.GetScene(), assets.GetManager()));
			const Result<NavMeshData> both = BuildNavMesh(CollectInput(world.GetScene(), assets.GetManager()));
			REQUIRE_MESSAGE(island.has_value(), island.error().ToString());
			REQUIRE_MESSAGE(both.has_value(), both.error().ToString());
			for (size_t agent = 0; agent < 2; ++agent)
			{
				CAPTURE(agent);
				const std::vector<NavMeshTile>& own = island->Agents[agent].Tiles;
				const std::vector<NavMeshTile>& all = both->Agents[agent].Tiles;
				REQUIRE_FALSE(own.empty());
				CHECK(all.size() > own.size());
				size_t matched = 0;
				for (const NavMeshTile& tile : all)
				{
					const auto same = std::find_if(own.begin(), own.end(), [&tile](const NavMeshTile& candidate)
					{
						return candidate.X == tile.X && candidate.Z == tile.Z;
					});
					if (same == own.end())
					{
						// The other island's tiles lie far from this one's.
						CHECK(tile.BoundsMin.x < -300.0f);
						continue;
					}
					CHECK(*same == tile);
					++matched;
				}
				CHECK(matched == own.size());
			}
		}

		// The grid's limits (decision 3C): tiles lie within 16,384 m of the origin, and an input's bounds span at most 2^22
		// tiles, each refused before Recast runs, with a hint.
		TEST_CASE("NavMeshBuilder: an input past the tile budget or the grid's reach is refused with a hint")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			{
				// A floor just inside the reach bakes; one beyond it is refused.
				Test::SceneTestFixture fixture;
				static_cast<void>(Test::AddBoxBody(fixture.GetScene(), "Edge", glm::vec3(16370.0f, -0.5f, -16370.0f), glm::vec3(8.0f, 0.5f, 8.0f), std::nullopt));
				fixture.GetScene().CreateEntity("Navigation").AddComponent<NavigationComponent>();
				const Result<NavMeshData> inside = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
				REQUIRE_MESSAGE(inside.has_value(), inside.error().ToString());
				CHECK_FALSE(inside->Agents[0].Tiles.empty());
				static_cast<void>(Test::AddBoxBody(fixture.GetScene(), "Beyond", glm::vec3(16500.0f, -0.5f, 0.0f), glm::vec3(8.0f, 0.5f, 8.0f), std::nullopt));
				const Result<NavMeshData> beyond = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
				REQUIRE_FALSE(beyond.has_value());
				CHECK(beyond.error().GetCode() == ErrorCode::Validation);
				CHECK_FALSE(beyond.error().GetHint().empty());
			}
			{
				// At 1 cm cells a tile is 2.56 m, so two rocks 16 km apart span about 6,250 x 6,250 tiles, past 2^22.
				Test::SceneTestFixture fixture;
				static_cast<void>(Test::AddBoxBody(fixture.GetScene(), "West", glm::vec3(-8000.0f, 0.0f, -8000.0f), glm::vec3(0.5f), std::nullopt));
				static_cast<void>(Test::AddBoxBody(fixture.GetScene(), "East", glm::vec3(8000.0f, 0.0f, 8000.0f), glm::vec3(0.5f), std::nullopt));
				NavigationComponent settings;
				settings.CellSize = MinNavCellSize;
				fixture.GetScene().CreateEntity("Navigation").AddComponent<NavigationComponent>(settings);
				const Result<NavMeshData> refused = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::Validation);
				CHECK_FALSE(refused.error().GetHint().empty());
			}
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		TEST_CASE("NavMeshBuilder: a slope steeper than an agent type's MaxSlope is not walkable for it")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// A slab tilted 60 degrees about Z, alone: walkable only for an agent type that climbs 60 degrees. Both agent types
			// step 1 m, so the ledge filter, which drops a cell whose neighbours differ by more than a step, keeps the slope's
			// cells (0.35 m apart at 0.2 m cells) and only the slope test tells them apart.
			Entity slab = Test::AddBoxBody(scene, "Slab", glm::vec3(0.0f), glm::vec3(4.0f, 0.1f, 4.0f), std::nullopt);
			slab.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(60.0f), glm::vec3(0.0f, 0.0f, 1.0f));
			});
			Entity navigation = scene.CreateEntity("Navigation");
			NavigationComponent settings;
			settings.AgentTypes = { NavAgentType{ .Name = "Walker", .MaxSlope = 45.0f, .MaxStep = 1.0f },
				NavAgentType{ .Name = "Climber", .MaxSlope = 70.0f, .MaxStep = 1.0f } };
			navigation.AddComponent<NavigationComponent>(settings);
			const Result<NavMeshData> built = BuildNavMesh(CollectInput(scene, assets.GetManager()));
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			CHECK(FindAgent(*built, "Walker").GetPolygonCount() == 0);
			CHECK(FindAgent(*built, "Climber").GetPolygonCount() > 0);
		}

		// M51 rewrites the case to its rule (Docs/Decisions/0070-m51-tiled-navigation.md decision 7): a grid is too large past
		// the tile budget, not past one heightfield's 4,096 cells, so a 1 km field that one heightfield could not hold bakes.
		TEST_CASE("NavMeshBuilder: a scene without static geometry bakes agent types without polygons, and a grid too large is refused")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity navigation = scene.CreateEntity("Navigation");
			navigation.AddComponent<NavigationComponent>();
			const Result<NavMeshData> empty = BuildNavMesh(CollectInput(scene, assets.GetManager()));
			REQUIRE_MESSAGE(empty.has_value(), empty.error().ToString());
			REQUIRE(empty->Agents.size() == 1);
			CHECK(empty->Agents[0].GetPolygonCount() == 0);
			CHECK(empty->Agents[0].Tiles.empty());
			CHECK(ValidateNavMeshData(*empty).has_value());

			// A floor wider than MaxNavBakeGridCells cells of 0.2 m bakes into tiles.
			static_cast<void>(Test::AddBoxBody(scene, "Field", glm::vec3(0.0f), glm::vec3(500.0f, 0.5f, 10.0f), std::nullopt));
			const Result<NavMeshData> field = BuildNavMesh(CollectInput(scene, assets.GetManager()));
			REQUIRE_MESSAGE(field.has_value(), field.error().ToString());
			CHECK(field->Agents[0].Tiles.size() > 1);

			// At 1 cm cells, two rocks 16 km apart span more tiles than a bake covers.
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.CellSize = MinNavCellSize;
			});
			static_cast<void>(Test::AddBoxBody(scene, "West", glm::vec3(-8000.0f, 0.0f, -8000.0f), glm::vec3(0.5f), std::nullopt));
			static_cast<void>(Test::AddBoxBody(scene, "East", glm::vec3(8000.0f, 0.0f, 8000.0f), glm::vec3(0.5f), std::nullopt));
			const Result<NavMeshData> large = BuildNavMesh(CollectInput(scene, assets.GetManager()));
			REQUIRE_FALSE(large.has_value());
			CHECK(large.error().GetCode() == ErrorCode::Validation);
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		// A grid size or a cell index past int's range is undefined behaviour in Recast, which once let a far collider wrap the
		// grid's size and bake an empty mesh without an error: the builder measures the input in double and refuses it first.
		TEST_CASE("NavMeshBuilder: geometry or a modifier beyond the grid's reach, and a coordinate that is not finite, are refused before Recast reads them")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			{
				// A static collider a million kilometres away along X and Z.
				Test::SceneTestFixture fixture;
				AddFloor(fixture.GetScene());
				static_cast<void>(Test::AddBoxBody(fixture.GetScene(), "Far", glm::vec3(1.0e9f, 0.0f, 1.0e9f), glm::vec3(0.5f), std::nullopt));
				const Result<NavMeshData> far = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
				REQUIRE_FALSE(far.has_value());
				CHECK(far.error().GetCode() == ErrorCode::Validation);
			}
			{
				// A tower taller than MaxNavBakeHeightCells cells of 0.1 m above the floor.
				Test::SceneTestFixture fixture;
				AddFloor(fixture.GetScene());
				static_cast<void>(Test::AddBoxBody(fixture.GetScene(), "Tower", glm::vec3(0.0f, 500.0f, 0.0f), glm::vec3(0.5f, 500.0f, 0.5f), std::nullopt));
				const Result<NavMeshData> tall = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
				REQUIRE_FALSE(tall.has_value());
				CHECK(tall.error().GetCode() == ErrorCode::Validation);
			}
			{
				// A NavModifier a million kilometres away.
				Test::SceneTestFixture fixture;
				AddFloor(fixture.GetScene());
				AddModifier(fixture.GetScene(), "Far", glm::vec2(1.0e9f, 0.0f), glm::vec2(1.0f), NavModifierKind::Cost, 2.0f);
				const Result<NavMeshData> far = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
				REQUIRE_FALSE(far.has_value());
				CHECK(far.error().GetCode() == ErrorCode::Validation);
			}
			// An input built by hand: a vertex or a modifier's extent that is not finite.
			NavigationBakeInput input;
			input.Vertices = { glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f) };
			input.Indices = { 0, 1, 2 };
			REQUIRE(BuildNavMesh(input).has_value());
			for (const float bad : { std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN() })
			{
				NavigationBakeInput vertex = input;
				vertex.Vertices[1].x = bad;
				const Result<NavMeshData> refused = BuildNavMesh(vertex);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::Validation);
				NavigationBakeInput modifier = input;
				modifier.Modifiers.push_back(NavBakeModifier{ .Kind = NavModifierKind::Cost, .Cost = 2.0f, .MinY = -1.0f, .MaxY = bad });
				const Result<NavMeshData> unmarked = BuildNavMesh(modifier);
				REQUIRE_FALSE(unmarked.has_value());
				CHECK(unmarked.error().GetCode() == ErrorCode::Validation);
				// M51: a link's end, radius or cost.
				NavigationBakeInput link = input;
				link.Links.push_back(NavBakeLink{ .Entity = UUID(7), .Start = glm::vec3(0.2f, 0.0f, 0.2f), .End = glm::vec3(bad, 0.0f, 0.2f), .Kind = "Jump" });
				const Result<NavMeshData> unlinked = BuildNavMesh(link);
				REQUIRE_FALSE(unlinked.has_value());
				CHECK(unlinked.error().GetCode() == ErrorCode::Validation);
				CHECK(unlinked.error().GetMessageText().contains(UUID(7).ToString()));
			}
			// M51 (the W51.2 review): a finite link end beyond the grid's reach is refused before its tile is computed.
			for (const float far : { 16385.0f, -1.0e30f })
			{
				CAPTURE(far);
				NavigationBakeInput link = input;
				link.Links.push_back(NavBakeLink{ .Entity = UUID(8), .Start = glm::vec3(0.2f, 0.0f, 0.2f), .End = glm::vec3(0.2f, 0.0f, far), .Kind = "Jump" });
				const Result<NavMeshData> refused = BuildNavMesh(link);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::Validation);
				CHECK_FALSE(refused.error().GetHint().empty());
			}
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		// The walkable test is "the slope is at most MaxSlope", so an agent type meant for flat ground still walks it.
		TEST_CASE("NavMeshBuilder: an agent type whose MaxSlope is 0 walks a flat floor")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			AddFloor(fixture.GetScene(), NavAgentType{ .Name = "Flat", .MaxSlope = 0.0f });
			const Result<NavMeshData> built = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			CHECK(FindAgent(*built, "Flat").GetPolygonCount() > 0);
		}

		// Where boxes overlap, a NotWalkable box's hole stays a hole under any cost, and the highest cost wins whatever the
		// boxes' order in the scene.
		TEST_CASE("NavMeshBuilder: where modifiers overlap, NotWalkable wins, then the highest cost")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddFloor(scene);
			// The costlier box first in the scene's order, so marking in that order would let the cheaper one win the overlap.
			AddModifier(scene, "High", glm::vec2(0.0f), glm::vec2(2.0f), NavModifierKind::Cost, 8.0f);
			AddModifier(scene, "Low", glm::vec2(2.0f, 0.0f), glm::vec2(2.0f), NavModifierKind::Cost, 2.0f);
			AddModifier(scene, "Around", glm::vec2(-6.0f, 0.0f), glm::vec2(3.0f), NavModifierKind::Cost, 4.0f);
			AddModifier(scene, "Hole", glm::vec2(-6.0f, 0.0f), glm::vec2(1.0f), NavModifierKind::NotWalkable, 1.0f);
			const Result<NavMeshData> built = BuildNavMesh(CollectInput(scene, assets.GetManager()));
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			// The distinct costs sorted: area 1 costs 2, area 2 costs 4, area 3 costs 8.
			REQUIRE(built->AreaCosts == std::vector<float>{ 2.0f, 4.0f, 8.0f });
			const NavMeshAgent& agent = built->Agents[0];
			CHECK(FindAreaAt(agent, glm::vec2(1.0f, 0.0f)) == std::optional<uint8_t>(3));
			CHECK(FindAreaAt(agent, glm::vec2(-1.0f, 0.0f)) == std::optional<uint8_t>(3));
			CHECK(FindAreaAt(agent, glm::vec2(3.0f, 0.0f)) == std::optional<uint8_t>(1));
			CHECK(FindAreaAt(agent, glm::vec2(-6.0f, 2.3f)) == std::optional<uint8_t>(2));
			CHECK(FindAreaAt(agent, glm::vec2(-6.0f, 0.0f)) == std::nullopt);
			CHECK(FindAreaAt(agent, glm::vec2(7.0f, 7.0f)) == std::optional<uint8_t>(NavMeshWalkableArea));
		}

		// M51 rewrites the case to its rule (Docs/Decisions/0070-m51-tiled-navigation.md decision 7): the 62 areas a mesh holds
		// count a HeightBands box's two areas and the costs of the links beside the boxes'.
		TEST_CASE("NavMeshBuilder: modifiers of more distinct costs than a mesh holds are refused")
		{
			NavigationBakeInput input;
			for (uint32_t cost = 1; cost <= MaxNavMeshAreaCosts; ++cost)
				input.Modifiers.push_back(NavBakeModifier{ .Kind = NavModifierKind::Cost, .Cost = static_cast<float>(cost) });
			const Result<NavMeshData> most = BuildNavMesh(input);
			REQUIRE_MESSAGE(most.has_value(), most.error().ToString());
			CHECK(most->AreaCosts.size() == MaxNavMeshAreaCosts);
			// A repeated cost adds no area; one more distinct cost is refused.
			input.Modifiers.push_back(NavBakeModifier{ .Kind = NavModifierKind::Cost, .Cost = 1.0f });
			CHECK(BuildNavMesh(input).has_value());
			NavigationBakeInput more = input;
			more.Modifiers.push_back(NavBakeModifier{ .Kind = NavModifierKind::Cost, .Cost = 100.0f });
			const Result<NavMeshData> refused = BuildNavMesh(more);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			// A HeightBands box takes two areas: 60 distinct costs and the bands fit, 61 do not.
			NavigationBakeInput banded;
			for (uint32_t cost = 1; cost <= MaxNavMeshAreaCosts - NavHeightBandAreas; ++cost)
				banded.Modifiers.push_back(NavBakeModifier{ .Kind = NavModifierKind::Cost, .Cost = static_cast<float>(cost) });
			banded.Modifiers.push_back(NavBakeModifier{ .Kind = NavModifierKind::HeightBands });
			const Result<NavMeshData> bands = BuildNavMesh(banded);
			REQUIRE_MESSAGE(bands.has_value(), bands.error().ToString());
			CHECK(bands->AreaCosts.size() == MaxNavMeshAreaCosts);
			CHECK(bands->AreaCosts.back() == 1.0f);
			banded.Modifiers.push_back(NavBakeModifier{ .Kind = NavModifierKind::Cost, .Cost = 500.0f });
			CHECK_FALSE(BuildNavMesh(banded).has_value());
			// A link's cost other than 1 takes an area too; a link of cost 1 takes the walkable area.
			NavigationBakeInput linked = input;
			linked.Links.push_back(NavBakeLink{ .Cost = 1.0f, .Kind = "Jump" });
			CHECK(BuildNavMesh(linked).has_value());
			linked.Links.push_back(NavBakeLink{ .Cost = 250.0f, .Kind = "Jump" });
			CHECK_FALSE(BuildNavMesh(linked).has_value());
		}

		// Recast's allocation failures are OutOfMemory, as BuildNavMesh documents, never a Validation error that sends an
		// agent to change the settings: the heightfield's column array (whose failure Recast reports without a reason) and
		// the rasterizer's first span pool (which Recast logs as out of memory). Recast's working data is freed either way.
		TEST_CASE("NavMeshBuilder: Recast's allocation failures are OutOfMemory and free its working data")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			AddFloor(fixture.GetScene());
			const NavigationBakeInput input = CollectInput(fixture.GetScene(), assets.GetManager());
			for (const size_t failing : { size_t{ 1 }, size_t{ 2 } })
			{
				CAPTURE(failing);
				std::optional<Result<NavMeshData>> built;
				{
					const FailingRecastAllocator allocator(failing);
					built.emplace(BuildNavMesh(input));
					CHECK(GetFailingRecastAllocations().Live.load() == 0);
					CHECK(GetFailingRecastAllocations().LargeSeen.load() >= failing);
				}
				REQUIRE(built.has_value());
				REQUIRE_FALSE(built->has_value());
				CHECK(built->error().GetCode() == ErrorCode::OutOfMemory);
			}
			CHECK(AreNavMeshBuildHooksInstalled());
			CHECK(BuildNavMesh(input).has_value());
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3D): a link is stored in its start's tile for each agent type
		// it serves and kept where Detour joins both ends to the mesh; one whose end finds no polygon is left out of the mesh and
		// its table, so navigation.bake reports it.
		TEST_CASE("NavMeshBuilder: a link joins two ledges for its agent types, and a link whose ends find no polygon is left out and reported")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			// Two terraces 2 m apart in height, their ledge on the tile border x = 64 m.
			static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 64.0f, 128.0f }));
			const Entity leap = Test::AddNavLink(scene, "Leap", glm::vec3(62.0f, 0.0f, 7.0f), glm::vec3(66.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" });
			const Entity goatOnly = Test::AddNavLink(scene, "GoatOnly", glm::vec3(62.0f, 0.0f, 9.0f), glm::vec3(66.0f, 2.0f, 9.0f),
				NavLinkComponent{ .Bidirectional = false, .AgentTypes = { "Goat" }, .Kind = "Drop" });
			// Its end 5 m above the upper terrace, past every agent type's step: never joined.
			const Entity floating = Test::AddNavLink(scene, "Floating", glm::vec3(62.0f, 0.0f, 5.0f), glm::vec3(66.0f, 7.0f, 5.0f), NavLinkComponent{});
			const NavigationBakeInput input = CollectInput(scene, assets.GetManager());
			REQUIRE(input.Links.size() == 3);
			const Result<NavMeshData> built = BuildNavMesh(input);
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			// The table holds the joined links in canonical order; the floating one is left out.
			REQUIRE(built->Links.size() == 2);
			CHECK(built->Links[0].Entity == leap.GetUUID());
			CHECK(built->Links[0].Kind == "Leap");
			CHECK(built->Links[1].Entity == goatOnly.GetUUID());
			const auto links = [](const NavMeshAgent& agent)
			{
				std::vector<NavMeshTileLink> found;
				for (const NavMeshTile& tile : agent.Tiles)
				{
					for (const NavMeshTileLink& link : tile.Links)
					{
						CHECK(tile.X == 0);
						found.push_back(link);
					}
				}
				return found;
			};
			const std::vector<NavMeshTileLink> goat = links(FindAgent(*built, "Goat"));
			const std::vector<NavMeshTileLink> crab = links(FindAgent(*built, "Crab"));
			REQUIRE(goat.size() == 2);
			CHECK(goat[0].Link == 0);
			CHECK(goat[0].Bidirectional);
			CHECK(goat[1].Link == 1);
			CHECK_FALSE(goat[1].Bidirectional);
			// The Crab is served by the Leap only.
			REQUIRE(crab.size() == 1);
			CHECK(crab[0].Link == 0);
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(*built);
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			for (size_t agent = 0; agent < built->Agents.size(); ++agent)
				for (uint32_t link = 0; link < (*world)->GetLinkCount(); ++link)
					CHECK((*world)->IsLinkConnected(agent, link) == (link == 0 || agent == 0));
			static_cast<void>(floating);
			CHECK(GetLiveNavMeshBuildAllocationCount() == 0);
		}

		// M51 (decision 3E): a HeightBands box marks its walkable spans in bands of 0.25 m of world height, alternating the
		// mesh's two band areas after the costs', so the polygons follow the contours: on a slope no polygon spans more than a
		// band, and the rest of the floor keeps the walkable area.
		TEST_CASE("NavMeshBuilder: a HeightBands box splits the walkable surface along its height contours")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddFloor(scene);
			// A beach sloping 10 degrees down along +X from the floor's +X edge (its top's upper edge at (10, 0)) for 12 m.
			Entity beach = Test::AddBoxBody(scene, "Beach", glm::vec3(15.9f, -1.14f, 0.0f), glm::vec3(6.0f, 0.1f, 4.0f), std::nullopt);
			beach.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(-10.0f), glm::vec3(0.0f, 0.0f, 1.0f));
			});
			Entity tide = scene.CreateEntity("Tide");
			tide.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(16.0f, -1.0f, 0.0f);
			});
			tide.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::HeightBands, .HalfExtents = glm::vec3(6.5f, 3.0f, 3.0f) });
			AddModifier(scene, "Mud", glm::vec2(-6.0f, -6.0f), glm::vec2(1.0f), NavModifierKind::Cost, 3.0f);
			// A Cost box inside the bands' box, over the beach: it wins (decision 3E).
			Entity pool = scene.CreateEntity("Pool");
			pool.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(15.0f, -1.0f, 0.0f);
			});
			pool.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::Cost, .Cost = 5.0f, .HalfExtents = glm::vec3(1.5f, 1.0f, 1.5f) });
			const Result<NavMeshData> built = BuildNavMesh(CollectInput(scene, assets.GetManager()));
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			// The costs first, then the bands' two areas, each costing 1.
			REQUIRE(built->AreaCosts == std::vector<float>{ 3.0f, 5.0f, 1.0f, 1.0f });
			const NavMeshAgent& agent = built->Agents[0];
			size_t banded = 0;
			for (const NavMeshTile& tile : agent.Tiles)
			{
				for (size_t polygon = 0; polygon < tile.GetPolygonCount(); ++polygon)
				{
					const uint8_t area = tile.Areas[polygon];
					if (area != 3 && area != 4)
						continue;
					++banded;
					// A banded polygon's vertices lie within a band and a cell of each other in height.
					float lowest = FLT_MAX;
					float highest = -FLT_MAX;
					for (uint32_t corner = 0; corner < GetNavMeshPolygonVertexCount(tile, polygon); ++corner)
					{
						const float y = GetNavMeshVertexPosition(agent, tile, tile.Polygons[polygon * 2 * tile.VerticesPerPolygon + corner]).y;
						lowest = std::min(lowest, y);
						highest = std::max(highest, y);
					}
					CHECK(highest - lowest <= NavHeightBandStep + 2.0f * agent.CellHeight + 0.05f);
				}
			}
			CHECK(banded > 4);
			CHECK(FindAreaAt(agent, glm::vec2(-6.0f, 6.0f)) == std::optional<uint8_t>(NavMeshWalkableArea));
			CHECK(FindAreaAt(agent, glm::vec2(-6.0f, -6.0f)) == std::optional<uint8_t>(1));
			CHECK(FindAreaAt(agent, glm::vec2(15.0f, 0.0f)) == std::optional<uint8_t>(2));
		}

		// The reviews of W51.1 and W51.2: each tile's heightfield starts at its own lowest cell, so a floor's height can round
		// apart in two tiles' Detour vertices by float rounding or a cell; Detour joins a portal within twice the climb, so an
		// agent type of the smallest step a bake takes, one CellHeight, still crosses a flat floor's tile border beside a deep
		// block in one tile.
		TEST_CASE("NavMeshBuilder: tiles whose heightfields start at different heights stay joined for an agent type that steps one cell")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			for (const float depth : { 1.3f, 2.7f, 5.9f, 7.8f, 11.3f })
			{
				CAPTURE(depth);
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				// A floor across the tile border x = 0, and in tile 0 only a block whose bottom lies `depth` below the floor's.
				static_cast<void>(Test::AddBoxBody(scene, "Floor", glm::vec3(0.0f, -0.5f, 10.0f), glm::vec3(20.0f, 0.5f, 8.0f), std::nullopt));
				static_cast<void>(Test::AddBoxBody(scene, "Block", glm::vec3(40.0f, -0.5f - depth, 10.0f), glm::vec3(0.5f), std::nullopt));
				Entity navigation = scene.CreateEntity("Navigation");
				NavigationComponent settings;
				settings.AgentTypes = { NavAgentType{ .Name = "Flat", .Radius = 0.3f, .Height = 1.0f, .MaxSlope = 30.0f, .MaxStep = 0.1f } };
				settings.CellSize = 0.25f;
				settings.CellHeight = 0.1f;
				navigation.AddComponent<NavigationComponent>(settings);
				const Result<NavMeshData> built = BuildNavMesh(CollectInput(scene, assets.GetManager()));
				REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
				const NavMeshAgent& agent = built->Agents[0];
				REQUIRE(agent.Tiles.size() == 2);
				CHECK(agent.Tiles[0].BoundsMin.y != agent.Tiles[1].BoundsMin.y);
				Result<Scope<NavigationWorld>> world = NavigationWorld::Create(*built);
				REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
				const std::optional<NavigationPath> path = (*world)->FindPath(0, glm::vec3(-10.0f, 0.0f, 10.0f), glm::vec3(10.0f, 0.0f, 10.0f), 64);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
			}
		}

		// M51 (the W51.2 review, the lead's decision): a step below one CellHeight is refused, naming both values in the hint,
		// and a step of exactly one cell bakes.
		TEST_CASE("NavMeshBuilder: an agent type that steps less than one CellHeight is refused with a hint")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			for (const float step : { 0.0f, 0.05f, 0.1f })
			{
				CAPTURE(step);
				Test::SceneTestFixture fixture;
				AddFloor(fixture.GetScene(), NavAgentType{ .Name = "Low", .MaxStep = step });
				const Result<NavMeshData> built = BuildNavMesh(CollectInput(fixture.GetScene(), assets.GetManager()));
				if (step < NavigationComponent{}.CellHeight)
				{
					REQUIRE_FALSE(built.has_value());
					CHECK(built.error().GetCode() == ErrorCode::Validation);
					CHECK(built.error().GetHint().contains("MaxStep"));
					// Lowering the CellHeight is offered only for a step a CellHeight can reach (MinNavCellSize), never for 0.
					CHECK(built.error().GetHint().contains("CellHeight") == (step >= MinNavCellSize));
				}
				else
				{
					REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
					CHECK(FindAgent(*built, "Low").GetPolygonCount() > 0);
				}
			}
		}

		// M51 (the W51.2 review): Detour stores a link's start within the climb of its tile's detail heights, which lie up to
		// two cells above the authored surface; the ends Detour reads are lifted a cell and a half, so a link on the floor joins
		// for the smallest step a bake takes, one cell, whatever its height on the lattice.
		TEST_CASE("NavMeshBuilder: a link on the walkable surface joins for an agent type that steps exactly one cell")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			for (const float lift : { 0.0f, 0.02f, 0.05f, 0.08f })
			{
				CAPTURE(lift);
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				// Two terraces 2 m apart in height, their tops `lift` above the lattice, their ledge on the tile border x = 64 m.
				static_cast<void>(Test::AddBoxBody(scene, "Low", glm::vec3(32.0f, lift - 1.0f, 7.0f), glm::vec3(32.0f, 1.0f, 5.0f), std::nullopt));
				static_cast<void>(Test::AddBoxBody(scene, "High", glm::vec3(96.0f, lift, 7.0f), glm::vec3(32.0f, 2.0f, 5.0f), std::nullopt));
				const Entity leap = Test::AddNavLink(scene, "Leap", glm::vec3(62.0f, lift, 7.0f), glm::vec3(66.0f, lift + 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" });
				Entity navigation = scene.CreateEntity("Navigation");
				NavigationComponent settings;
				settings.AgentTypes = { NavAgentType{ .Name = "Step", .Radius = 0.2f, .Height = 0.4f, .MaxSlope = 30.0f, .MaxStep = 0.1f } };
				settings.CellSize = 0.25f;
				settings.CellHeight = 0.1f;
				navigation.AddComponent<NavigationComponent>(settings);
				const Result<NavMeshData> built = BuildNavMesh(CollectInput(scene, assets.GetManager()));
				REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
				REQUIRE(built->Links.size() == 1);
				CHECK(built->Links[0].Entity == leap.GetUUID());
				Result<Scope<NavigationWorld>> world = NavigationWorld::Create(*built);
				REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
				CHECK((*world)->IsLinkConnected(0, 0));
				const std::optional<NavigationPath> path = (*world)->FindPath(0, glm::vec3(30.0f, lift, 7.0f), glm::vec3(100.0f, lift + 2.0f, 7.0f), 64);
				REQUIRE(path.has_value());
				CHECK(path->Complete);
				CHECK(path->Crossings.size() == 1);
			}
		}

		// M51 (the W51.2 review): a tile holds at most MaxNavMeshTileLinks links, and a mesh MaxNavMeshLinks: more is refused
		// with a hint, naming the NavLink that does not fit.
		TEST_CASE("NavMeshBuilder: a tile past its link cap, and more NavLinks than a mesh holds, are refused with a hint")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			AddFloor(fixture.GetScene());
			const NavigationBakeInput floor = CollectInput(fixture.GetScene(), assets.GetManager());
			NavigationBakeInput capped = floor;
			for (uint32_t index = 0; index <= MaxNavMeshTileLinks; ++index)
			{
				// Every start in tile (0, 0): the floor's quarter of z in [0.5, 8] m at its 51.2 m tiles.
				const float z = 0.5f + 7.5f * static_cast<float>(index) / static_cast<float>(MaxNavMeshTileLinks);
				capped.Links.push_back(NavBakeLink{ .Entity = UUID(1000 + index), .Start = glm::vec3(1.0f, 0.0f, z), .End = glm::vec3(3.0f, 0.0f, z), .Kind = "Jump" });
			}
			const Result<NavMeshData> refused = BuildNavMesh(capped);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			CHECK_FALSE(refused.error().GetHint().empty());
			CHECK(refused.error().GetMessageText().contains(UUID(1000 + MaxNavMeshTileLinks).ToString()));
			// The cap less one fits in the tile.
			capped.Links.pop_back();
			const Result<NavMeshData> fits = BuildNavMesh(capped);
			REQUIRE_MESSAGE(fits.has_value(), fits.error().ToString());
			// More NavLinks than the link table holds are refused before the bake.
			NavigationBakeInput many = floor;
			many.Links.resize(MaxNavMeshLinks + 1, NavBakeLink{ .Start = glm::vec3(1.0f, 0.0f, 1.0f), .End = glm::vec3(3.0f, 0.0f, 1.0f), .Kind = "Jump" });
			const Result<NavMeshData> crowded = BuildNavMesh(many);
			REQUIRE_FALSE(crowded.has_value());
			CHECK(crowded.error().GetCode() == ErrorCode::Validation);
			// Refused before the bake, as the link table's cap (not the first tile's cap, which would refuse the 1,025th).
			CHECK(crowded.error().GetHint().contains("remove NavLinks"));
		}
	}

}
