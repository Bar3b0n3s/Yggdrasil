#include "TestsPCH.h"
#include "Engine/Scene/RenderContextExtraction.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/StaticComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// The scene view's world context (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G): the plan of the scenes
// around a world's tab and an island's tab, and their items joining the view's snapshot.

namespace Engine {

	namespace {

		constexpr AssetHandle WorldHandle{ 0x50c0de0000 };
		constexpr AssetHandle LandfallHandle{ 0x50c0de0001 };
		constexpr AssetHandle RidgebackHandle{ 0x50c0de0002 };

		void AddCube(Entity entity)
		{
			MeshRendererComponent renderer;
			renderer.Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			entity.AddComponent<MeshRendererComponent>(renderer);
		}

		Entity AddEntity(Scene& scene, std::string_view name, const glm::vec3& position)
		{
			const Entity entity = scene.CreateEntity(std::string(name));
			entity.Patch<TransformComponent>([position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			return entity;
		}

		Entity AddMesh(Scene& scene, std::string_view name, const glm::vec3& position)
		{
			const Entity entity = AddEntity(scene, name, position);
			AddCube(entity);
			return entity;
		}

		Entity AddAnchor(Scene& world, std::string_view name, AssetHandle island, const glm::vec3& position, UUID proxy = UUID())
		{
			const Entity anchor = AddEntity(world, name, position);
			SubSceneComponent subScene;
			subScene.Scene.SetHandle(island);
			subScene.Proxy = proxy;
			anchor.AddComponent<SubSceneComponent>(subScene);
			return anchor;
		}

		const MeshDrawItem* FindItem(const RenderSnapshot& snapshot, const glm::vec3& position)
		{
			const auto found = std::ranges::find_if(snapshot.Meshes, [&position](const MeshDrawItem& item)
			{
				return glm::vec3(item.World[3]) == position;
			});
			return found != snapshot.Meshes.end() ? &*found : nullptr;
		}

		UUID PickOf(const RenderSnapshot& snapshot, const MeshDrawItem& item)
		{
			return item.PickId == 0 ? UUID() : snapshot.PickTable[item.PickId - 1];
		}

		bool HoldsCell(const RenderSnapshot& snapshot, const Ref<const RenderStaticCell>& cell)
		{
			return snapshot.StaticSet != nullptr && std::ranges::find(snapshot.StaticSet->Cells, cell) != snapshot.StaticSet->Cells.end();
		}

	}

	TEST_SUITE("Scene")
	{
		// Decision 3G: in the world's tab each anchor's island joins in place, its dynamic items picked as the anchor (the anchor's
		// own PickTable entry when it draws itself) and its static cells by reference, their picks mapped to the anchor; in an
		// island's tab the world (with the settings the island lacks, its Proxy for the island left out) and the other islands
		// join around it at the inverse of its anchor, none of them pickable. An anchor naming its own world draws nothing.
		TEST_CASE("RenderContextExtraction: a world's islands and an island's world join the view, picked as their anchors")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xc0de);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const Scope<Scene> world = makeScene("World");
			static_cast<void>(AddMesh(*world, "Sea", glm::vec3(0.0f, -1.0f, 0.0f)));
			world->CreateEntity("Sun").AddComponent<DirectionalLightComponent>();
			world->CreateEntity("Haze").AddComponent<FogComponent>();
			const Entity lighthouse = AddMesh(*world, "Lighthouse", glm::vec3(-40.0f, 0.0f, 0.0f));
			lighthouse.AddComponent<StaticComponent>();
			const Entity far = AddMesh(*world, "LandfallFar", glm::vec3(0.0f, 0.0f, -3.0f));
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(0.0f), far.GetUUID());
			const Entity ridgeback = AddAnchor(*world, "Ridgeback", RidgebackHandle, glm::vec3(100.0f, 0.0f, 0.0f));
			AddCube(ridgeback); // the anchor draws itself: its PickTable entry is the one its island's items share
			static_cast<void>(AddAnchor(*world, "Itself", WorldHandle, glm::vec3(0.0f, 50.0f, 0.0f)));
			const Scope<Scene> landfallIsland = makeScene("Landfall");
			static_cast<void>(AddMesh(*landfallIsland, "Quay", glm::vec3(1.0f, 0.0f, 0.0f)));
			const Entity rock = AddMesh(*landfallIsland, "Rock", glm::vec3(5.0f, 0.0f, 0.0f));
			rock.AddComponent<StaticComponent>();
			const Scope<Scene> ridgebackIsland = makeScene("Ridgeback");
			const Entity gull = AddMesh(*ridgebackIsland, "Gull", glm::vec3(2.0f, 0.0f, 0.0f));
			for (Scene* scene : { world.get(), landfallIsland.get(), ridgebackIsland.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			std::vector<AssetHandle> asked;
			const auto findIsland = [&](AssetHandle handle) -> const Scene*
			{
				asked.push_back(handle);
				return handle == LandfallHandle ? landfallIsland.get() : handle == RidgebackHandle ? ridgebackIsland.get()
																								   : nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };

			// The world's tab.
			const std::vector<RenderContextScene> islands = PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland);
			CHECK(asked == std::vector<AssetHandle>{ LandfallHandle, RidgebackHandle });
			REQUIRE(islands.size() == 2);
			CHECK(islands[0].Source == landfallIsland.get());
			CHECK(islands[0].PickAs == landfall.GetUUID());
			CHECK(islands[0].Hidden.empty());
			CHECK(islands[1].Placement[3] == glm::vec4(100.0f, 0.0f, 0.0f, 1.0f));
			Result<RenderSnapshot> worldView = ExtractRenderSnapshot(*world, request);
			REQUIRE(worldView.has_value());
			const size_t worldMeshes = worldView->Meshes.size();
			const size_t worldPicks = worldView->PickTable.size();
			const RenderContextResult added = AppendRenderContext(*worldView, *world, islands, request);
			CHECK(added.Items == 3);
			CHECK(worldView->Meshes.size() == worldMeshes + 2);
			// Landfall's pick is new; Ridgeback's is its own mesh's.
			CHECK(worldView->PickTable.size() == worldPicks + 1);
			const MeshDrawItem* quay = FindItem(*worldView, glm::vec3(1.0f, 0.0f, 0.0f));
			const MeshDrawItem* placedGull = FindItem(*worldView, glm::vec3(102.0f, 0.0f, 0.0f));
			const MeshDrawItem* ridgebackMesh = FindItem(*worldView, glm::vec3(100.0f, 0.0f, 0.0f));
			REQUIRE(quay != nullptr);
			REQUIRE(placedGull != nullptr);
			REQUIRE(ridgebackMesh != nullptr);
			CHECK(PickOf(*worldView, *quay) == landfall.GetUUID());
			CHECK(PickOf(*worldView, *placedGull) == ridgeback.GetUUID());
			CHECK(placedGull->PickId == ridgebackMesh->PickId);
			CHECK(placedGull->Entity == DeriveSubSceneEntityID(ridgeback.GetUUID(), gull.GetUUID()));
			// The world tab draws the world as authored, its Proxies included.
			CHECK(FindItem(*worldView, glm::vec3(0.0f, 0.0f, -3.0f)) != nullptr);
			// The rock's static cell joins by reference beside the world's own; a pick of it selects Landfall.
			const Ref<const RenderStaticSet> islandCells = landfallIsland->RefreshStaticSet();
			const Ref<const RenderStaticSet> worldCells = world->RefreshStaticSet();
			REQUIRE(islandCells != nullptr);
			REQUIRE(worldCells != nullptr);
			REQUIRE(islandCells->Cells.size() == 1);
			REQUIRE(worldCells->Cells.size() == 1);
			CHECK(HoldsCell(*worldView, islandCells->Cells.front()));
			CHECK(HoldsCell(*worldView, worldCells->Cells.front()));
			CHECK(worldView->StaticSet->Cells.size() == 2);
			REQUIRE(added.Picks.contains(rock.GetUUID()));
			CHECK(added.Picks.at(rock.GetUUID()) == landfall.GetUUID());
			CHECK_FALSE(added.Picks.contains(lighthouse.GetUUID()));

			// Landfall's tab: the world and Ridgeback around it, at the inverse of Landfall's anchor, with the world's sun and fog,
			// and without Landfall's proxy, which Play disables while the island is loaded.
			asked.clear();
			const std::vector<RenderContextScene> around = PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland);
			CHECK(asked == std::vector<AssetHandle>{ RidgebackHandle });
			REQUIRE(around.size() == 2);
			CHECK(around[0].Source == world.get());
			CHECK(around[0].LendsSettings);
			CHECK(around[0].Hidden == std::vector<UUID>{ far.GetUUID() });
			CHECK(around[1].Source == ridgebackIsland.get());
			CHECK_FALSE(around[1].PickAs.IsValid());
			Result<RenderSnapshot> islandView = ExtractRenderSnapshot(*landfallIsland, request);
			REQUIRE(islandView.has_value());
			CHECK(islandView->Lights.empty());
			CHECK_FALSE(islandView->Fog.Enabled);
			const RenderContextResult aroundAdded = AppendRenderContext(*islandView, *landfallIsland, around, request);
			CHECK(aroundAdded.Items == 4); // the sea, Ridgeback's own mesh, the lighthouse's cell and the gull
			const MeshDrawItem* sea = FindItem(*islandView, glm::vec3(0.0f, -1.0f, 0.0f));
			const MeshDrawItem* farGull = FindItem(*islandView, glm::vec3(102.0f, 0.0f, 0.0f));
			REQUIRE(sea != nullptr);
			REQUIRE(farGull != nullptr);
			CHECK(sea->PickId == 0);
			CHECK(farGull->PickId == 0);
			CHECK(FindItem(*islandView, glm::vec3(0.0f, 0.0f, -3.0f)) == nullptr);
			REQUIRE(islandView->Lights.size() == 1);
			CHECK(islandView->Lights.front().Type == RenderLightType::Directional);
			CHECK(islandView->Fog.Enabled);
			// The world's static cell joins by reference too (Landfall's anchor is the identity); a pick of it selects nothing.
			CHECK(HoldsCell(*islandView, worldCells->Cells.front()));
			REQUIRE(aroundAdded.Picks.contains(lighthouse.GetUUID()));
			CHECK_FALSE(aroundAdded.Picks.at(lighthouse.GetUUID()).IsValid());

			// Ridgeback's tab: its anchor is not the identity, so the world's static cell draws as dynamic items, placed.
			const std::vector<RenderContextScene> aroundRidgeback = PlanRenderContext(*world, WorldHandle, false, RidgebackHandle, findIsland);
			REQUIRE(aroundRidgeback.size() == 2);
			CHECK(aroundRidgeback[1].Source == landfallIsland.get());
			CHECK(aroundRidgeback[1].Placement[3] == glm::vec4(-100.0f, 0.0f, 0.0f, 1.0f));
			Result<RenderSnapshot> ridgebackView = ExtractRenderSnapshot(*ridgebackIsland, request);
			REQUIRE(ridgebackView.has_value());
			static_cast<void>(AppendRenderContext(*ridgebackView, *ridgebackIsland, aroundRidgeback, request));
			CHECK(FindItem(*ridgebackView, glm::vec3(-140.0f, 0.0f, 0.0f)) != nullptr);
			CHECK(FindItem(*ridgebackView, glm::vec3(-95.0f, 0.0f, 0.0f)) != nullptr); // Landfall's rock, copied
			CHECK_FALSE(HoldsCell(*ridgebackView, worldCells->Cells.front()));

			// An island no anchor names, and the world's own asset as the active one, get no context.
			CHECK(PlanRenderContext(*world, WorldHandle, false, AssetHandle(0x5150), findIsland).empty());
			CHECK(PlanRenderContext(*world, WorldHandle, false, WorldHandle, findIsland).empty());
		}
	}

}
