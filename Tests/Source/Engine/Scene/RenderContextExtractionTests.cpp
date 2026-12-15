#include "TestsPCH.h"
#include "Engine/Scene/RenderContextExtraction.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RenderLayerComponent.h"
#include "Engine/Scene/Components/SkyComponent.h"
#include "Engine/Scene/Components/StaticComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WeatherComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>
#include <glm/gtc/epsilon.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <optional>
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
		constexpr AssetHandle MeadowHandle{ 0x50c0de0003 }; // M49's foliage case: never loaded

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

		const MeshDrawItem* FindEntityItem(const RenderSnapshot& snapshot, UUID entity)
		{
			const auto found = std::ranges::find(snapshot.Meshes, entity, &MeshDrawItem::Entity);
			return found != snapshot.Meshes.end() ? &*found : nullptr;
		}

		Entity AddWater(Scene& scene, std::string_view name, WaterShape shape, const glm::vec3& position)
		{
			const Entity entity = AddEntity(scene, name, position);
			entity.AddComponent<WaterComponent>(WaterComponent{ .Shape = shape });
			return entity;
		}

		// A copy of `scene` with the same entity ids, as scene.save {path} writes one.
		Scope<Scene> CopyScene(const Scene& scene, const TypeRegistry& registry, UUIDGenerator& ids, std::string_view name)
		{
			Scope<Scene> copy = Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = &registry, .IdGenerator = &ids, .Runtime = false });
			const Result<Json> document = SceneSerializer::ToJson(scene);
			REQUIRE(document.has_value());
			LoadReport report;
			REQUIRE(SceneSerializer::FromJson(*copy, *document, {}, report).has_value());
			static_cast<void>(TransformSystem::Update(*copy));
			return copy;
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
			REQUIRE(added.Cells.size() == 1);
			CHECK(added.Cells.front().Cell == islandCells->Cells.front());
			CHECK(ResolveRenderContextPick(added.Cells, rock.GetUUID()) == std::optional<UUID>(landfall.GetUUID()));
			CHECK_FALSE(ResolveRenderContextPick(added.Cells, lighthouse.GetUUID()).has_value());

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
			const std::optional<UUID> lighthousePick = ResolveRenderContextPick(aroundAdded.Cells, lighthouse.GetUUID());
			REQUIRE(lighthousePick.has_value());
			CHECK_FALSE(lighthousePick->IsValid());
			// The world is salted as Landfall's anchor in Landfall's tab, so its items never share an id with the island's.
			CHECK(sea->Entity != world->FindEntityByPath("/Sea").GetUUID());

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

		// The W50.2 review (finding 3): entity ids are unique only within a scene, and a scene saved as a copy keeps them. A context
		// static cell joins the view's set by reference only when it holds no entity of the view's scene or of a cell joined
		// before it; otherwise it is copied as dynamic items, salted and picked as its scene's anchor. So in the world's tab a
		// click on each copy selects its own anchor, and in an island's tab a click on the island's own rock selects it and the
		// selection outlines its own cell alone, never the copy's.
		TEST_CASE("RenderContextExtraction: islands that share entity ids keep every pick and outline in one scene")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xc0df);
			const Scope<Scene> world = Scene::Create({ .Name = "World", .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			const Entity coveA = AddAnchor(*world, "CoveA", LandfallHandle, glm::vec3(0.0f));
			const Entity coveB = AddAnchor(*world, "CoveB", RidgebackHandle, glm::vec3(0.0f));
			const Scope<Scene> islandA = Scene::Create({ .Name = "CoveA", .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			const Entity rock = AddMesh(*islandA, "Rock", glm::vec3(5.0f, 0.0f, 0.0f));
			rock.AddComponent<StaticComponent>();
			for (Scene* scene : { world.get(), islandA.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const Scope<Scene> islandB = CopyScene(*islandA, *registry, ids, "CoveB");
			REQUIRE(islandB->FindEntityByID(rock.GetUUID()).IsValid());
			const auto findIsland = [&](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? islandA.get() : handle == RidgebackHandle ? islandB.get()
																							: nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };
			const Ref<const RenderStaticSet> cellsA = islandA->RefreshStaticSet();
			const Ref<const RenderStaticSet> cellsB = islandB->RefreshStaticSet();
			REQUIRE(cellsA->Cells.size() == 1);
			REQUIRE(cellsB->Cells.size() == 1);

			// The world's tab: cove A's cell joins by reference; cove B's, holding the same id, is copied and picked as cove B.
			Result<RenderSnapshot> worldView = ExtractRenderSnapshot(*world, request);
			REQUIRE(worldView.has_value());
			const RenderContextResult added = AppendRenderContext(*worldView, *world, PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland), request);
			CHECK(HoldsCell(*worldView, cellsA->Cells.front()));
			CHECK_FALSE(HoldsCell(*worldView, cellsB->Cells.front()));
			CHECK(ResolveRenderContextPick(added.Cells, rock.GetUUID()) == std::optional<UUID>(coveA.GetUUID()));
			const MeshDrawItem* copied = FindEntityItem(*worldView, DeriveSubSceneEntityID(coveB.GetUUID(), rock.GetUUID()));
			REQUIRE(copied != nullptr);
			CHECK(PickOf(*worldView, *copied) == coveB.GetUUID());

			// Cove A's tab, its rock selected: the copy's cell never joins by reference, so a pick of the rock is the island's
			// own and the outline (the selection's static items) marks its own cell alone.
			RenderExtractionRequest selecting = request;
			selecting.SelectedEntities = { rock.GetUUID() };
			Result<RenderSnapshot> islandView = ExtractRenderSnapshot(*islandA, selecting);
			REQUIRE(islandView.has_value());
			const RenderContextResult around = AppendRenderContext(*islandView, *islandA, PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland), selecting);
			CHECK_FALSE(HoldsCell(*islandView, cellsB->Cells.front()));
			CHECK_FALSE(ResolveRenderContextPick(around.Cells, rock.GetUUID()).has_value());
			CHECK(std::ranges::count(islandView->StaticSet->Cells, cellsA->Cells.front()) == 1);
			const MeshDrawItem* copy = FindEntityItem(*islandView, DeriveSubSceneEntityID(coveB.GetUUID(), rock.GetUUID()));
			REQUIRE(copy != nullptr);
			CHECK(copy->PickId == 0);
			CHECK(std::ranges::count(islandView->SelectedEntities, copy->Entity) == 0);

			// The decisions are kept between extractions while nothing they read changes (the review's finding 7).
			RenderContextCache cache;
			Result<RenderSnapshot> first = ExtractRenderSnapshot(*world, request);
			REQUIRE(first.has_value());
			const std::vector<RenderContextScene> plan = PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland);
			const RenderContextResult firstAdded = AppendRenderContext(*first, *world, plan, request, &cache);
			REQUIRE(cache.ViewScene == world.get());
			const std::vector<uint8_t> decided = cache.ByReference;
			Result<RenderSnapshot> second = ExtractRenderSnapshot(*world, request);
			REQUIRE(second.has_value());
			const RenderContextResult secondAdded = AppendRenderContext(*second, *world, plan, request, &cache);
			CHECK(cache.ByReference == decided);
			CHECK(secondAdded.Cells.size() == firstAdded.Cells.size());
			CHECK(second->StaticSet->Cells == first->StaticSet->Cells);
		}

		// The W50.2 review (findings 4, 6d, 6e and 11): in an island's tab the world lends what the island lacks as Play shows the
		// island placed: its sky with the sun's role resolved and driven over the view's lights, its wind and its environment's
		// rotation turned and its fog's base moved with the placement (the environment's rotation: the W50.3 review's finding 2),
		// and its waters, unless the island holds its own Ocean (a pond does not hide the sea). An island's own Environment keeps
		// its rotation. A static Proxy's cell is copied without the Proxy. A second anchor naming the island being edited draws
		// nothing.
		TEST_CASE("RenderContextExtraction: an island's view borrows the world's sky, wind, fog and waters, placed, unless it holds its own")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xc0e0);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const Scope<Scene> world = makeScene("World");
			const Entity sun = world->CreateEntity("Sun");
			sun.AddComponent<DirectionalLightComponent>();
			sun.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(20.0f), glm::vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(glm::radians(-40.0f), glm::vec3(1.0f, 0.0f, 0.0f));
			});
			world->CreateEntity("Sky").AddComponent<SkyComponent>(SkyComponent{ .Sun = sun.GetUUID() });
			world->CreateEntity("Weather").AddComponent<WindComponent>(WindComponent{ .Direction = glm::vec3(1.0f, 0.0f, 0.0f) });
			world->CreateEntity("Haze").AddComponent<FogComponent>(FogComponent{ .BaseHeight = 2.0f });
			world->CreateEntity("Lighting").AddComponent<EnvironmentComponent>(EnvironmentComponent{ .Environment = {}, .Rotation = 30.0f });
			static_cast<void>(AddWater(*world, "Sea", WaterShape::Ocean, glm::vec3(0.0f)));
			static_cast<void>(AddWater(*world, "Lagoon", WaterShape::Rectangle, glm::vec3(30.0f, 0.0f, 0.0f)));
			// Landfall's Proxy is static scenery beside the world's static lighthouse, in one cell.
			const Entity scenery = AddEntity(*world, "Scenery", glm::vec3(0.0f));
			scenery.AddComponent<StaticComponent>();
			const Entity far = AddMesh(*world, "LandfallFar", glm::vec3(4.0f, 0.0f, 4.0f));
			REQUIRE(world->SetParent(far, scenery).has_value());
			const Entity lighthouse = AddMesh(*world, "Lighthouse", glm::vec3(8.0f, 0.0f, 8.0f));
			REQUIRE(world->SetParent(lighthouse, scenery).has_value());
			// Landfall's anchor is raised 10 m and turned 90 degrees; a second anchor names Landfall too.
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(0.0f, 10.0f, 0.0f), far.GetUUID());
			landfall.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			});
			static_cast<void>(AddAnchor(*world, "LandfallAgain", LandfallHandle, glm::vec3(500.0f, 0.0f, 0.0f)));
			static_cast<void>(AddAnchor(*world, "Ridgeback", RidgebackHandle, glm::vec3(0.0f)));
			const Scope<Scene> landfallIsland = makeScene("Landfall");
			static_cast<void>(AddWater(*landfallIsland, "RockPool", WaterShape::Rectangle, glm::vec3(1.0f, 0.0f, 0.0f)));
			const Scope<Scene> ridgebackIsland = makeScene("Ridgeback");
			static_cast<void>(AddWater(*ridgebackIsland, "OwnSea", WaterShape::Ocean, glm::vec3(0.0f)));
			ridgebackIsland->CreateEntity("OwnLighting").AddComponent<EnvironmentComponent>(EnvironmentComponent{ .Environment = {}, .Rotation = 15.0f });
			for (Scene* scene : { world.get(), landfallIsland.get(), ridgebackIsland.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? landfallIsland.get() : handle == RidgebackHandle ? ridgebackIsland.get()
																								   : nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };
			Result<RenderSnapshot> worldView = ExtractRenderSnapshot(*world, request);
			REQUIRE(worldView.has_value());
			REQUIRE(worldView->Sky.SunLight.has_value());

			// Landfall's tab: the world at the anchor's inverse, then Ridgeback; LandfallAgain names the island being edited and
			// draws nothing.
			const std::vector<RenderContextScene> plan = PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland);
			REQUIRE(plan.size() == 2);
			CHECK(plan[0].Source == world.get());
			CHECK(plan[1].Source == ridgebackIsland.get());
			CHECK(plan[0].Hidden == std::vector<UUID>{ far.GetUUID() });
			Result<RenderSnapshot> islandView = ExtractRenderSnapshot(*landfallIsland, request);
			REQUIRE(islandView.has_value());
			REQUIRE(islandView->Waters.size() == 1);
			static_cast<void>(AppendRenderContext(*islandView, *landfallIsland, plan, request));
			// The world's sea and lagoon join the island's rock pool: a pond does not hide the world's waters.
			CHECK(islandView->Waters.size() == 3);
			// The sky, with its sun resolved over the view's lights and driven as the world's own view drives it.
			CHECK(islandView->Sky.Enabled);
			REQUIRE(islandView->Sky.SunLight.has_value());
			REQUIRE(*islandView->Sky.SunLight < islandView->Lights.size());
			const glm::vec3 driven = islandView->Lights[*islandView->Sky.SunLight].Color;
			const glm::vec3 worldDriven = worldView->Lights[*worldView->Sky.SunLight].Color;
			CHECK(glm::all(glm::epsilonEqual(driven, worldDriven, 1e-4f)));
			// The wind, the sun and the environment turned by the inverse of the anchor's yaw (-90 degrees about +Y), the fog's
			// base 10 m lower.
			const glm::mat3 turn(plan[0].Placement);
			const glm::vec3 wind = glm::normalize(turn * glm::vec3(1.0f, 0.0f, 0.0f));
			CHECK(glm::all(glm::epsilonEqual(islandView->Wind.Direction, wind, 1e-5f)));
			CHECK(islandView->Environment.Rotation == doctest::Approx(30.0f - 90.0f));
			CHECK(islandView->Fog.Enabled);
			CHECK(islandView->Fog.BaseHeight == doctest::Approx(-8.0f));
			// The Proxy's static cell is copied without it: the lighthouse is drawn, the Proxy is not.
			const Ref<const RenderStaticSet> worldCells = world->RefreshStaticSet();
			REQUIRE(worldCells->Cells.size() == 1);
			CHECK_FALSE(HoldsCell(*islandView, worldCells->Cells.front()));
			CHECK(FindEntityItem(*islandView, DeriveSubSceneEntityID(landfall.GetUUID(), lighthouse.GetUUID())) != nullptr);
			CHECK(FindEntityItem(*islandView, DeriveSubSceneEntityID(landfall.GetUUID(), far.GetUUID())) == nullptr);

			// Ridgeback's tab: it holds its own Ocean, so the world's waters stay out.
			Result<RenderSnapshot> ridgebackView = ExtractRenderSnapshot(*ridgebackIsland, request);
			REQUIRE(ridgebackView.has_value());
			static_cast<void>(AppendRenderContext(*ridgebackView, *ridgebackIsland, PlanRenderContext(*world, WorldHandle, false, RidgebackHandle, findIsland), request));
			CHECK(ridgebackView->Waters.size() == 1); // its own sea alone
			// Its own Environment keeps its own rotation.
			CHECK(ridgebackView->Environment.Rotation == doctest::Approx(15.0f));
		}

		// The W50.3 review (finding 3): the static decisions AppendRenderContext keeps read the hidden roots' subtrees, so an edit of
		// a context scene that moves a static entity under a hidden Proxy decides them again, though no cell, hidden root or
		// placement changed: the moved entity's cell, joined by reference before, is copied without it after.
		TEST_CASE("RenderContextExtraction: the kept static decisions are made again when a context scene changes")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xc0e1);
			const Scope<Scene> world = Scene::Create({ .Name = "World", .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			// The lighthouse and Landfall's Proxy are static scenery in two cells.
			const Entity scenery = AddEntity(*world, "Scenery", glm::vec3(0.0f));
			scenery.AddComponent<StaticComponent>();
			const Entity lighthouse = AddMesh(*world, "Lighthouse", glm::vec3(8.0f, 0.0f, 8.0f));
			REQUIRE(world->SetParent(lighthouse, scenery).has_value());
			const Entity far = AddMesh(*world, "LandfallFar", glm::vec3(100.0f, 0.0f, 100.0f));
			REQUIRE(world->SetParent(far, scenery).has_value());
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(0.0f), far.GetUUID());
			const Scope<Scene> landfallIsland = Scene::Create({ .Name = "Landfall", .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			static_cast<void>(AddMesh(*landfallIsland, "Quay", glm::vec3(1.0f, 0.0f, 0.0f)));
			for (Scene* scene : { world.get(), landfallIsland.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&landfallIsland](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? landfallIsland.get() : nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };
			const Ref<const RenderStaticSet> worldCells = world->RefreshStaticSet();
			REQUIRE(worldCells->Cells.size() == 2);
			const auto lighthouseCell = std::ranges::find_if(worldCells->Cells, [&lighthouse](const Ref<const RenderStaticCell>& cell)
			{
				return std::ranges::find(cell->PickTable, lighthouse.GetUUID()) != cell->PickTable.end();
			});
			REQUIRE(lighthouseCell != worldCells->Cells.end());
			const Ref<const RenderStaticCell> kept = *lighthouseCell;

			// Landfall's tab: the lighthouse's cell joins by reference and the decision is kept.
			RenderContextCache cache;
			const std::vector<RenderContextScene> plan = PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland);
			REQUIRE(plan.size() == 1);
			CHECK(plan[0].Hidden == std::vector<UUID>{ far.GetUUID() });
			Result<RenderSnapshot> before = ExtractRenderSnapshot(*landfallIsland, request);
			REQUIRE(before.has_value());
			static_cast<void>(AppendRenderContext(*before, *landfallIsland, plan, request, &cache));
			CHECK(HoldsCell(*before, kept));

			// An edit of the world (in its tab) moves the lighthouse under the Proxy where it stands: its cell is the same object.
			REQUIRE(world->SetParent(lighthouse, far).has_value());
			static_cast<void>(TransformSystem::Update(*world));
			const Ref<const RenderStaticSet> movedCells = world->RefreshStaticSet();
			REQUIRE(movedCells->Cells == worldCells->Cells);
			const std::vector<RenderContextScene> again = PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland);
			REQUIRE(again.size() == 1);
			REQUIRE(again[0].Hidden == plan[0].Hidden);

			// The lighthouse is now the Proxy's, hidden with it: its cell is copied without it.
			Result<RenderSnapshot> after = ExtractRenderSnapshot(*landfallIsland, request);
			REQUIRE(after.has_value());
			static_cast<void>(AppendRenderContext(*after, *landfallIsland, again, request, &cache));
			CHECK_FALSE(HoldsCell(*after, kept));
			CHECK(FindEntityItem(*after, DeriveSubSceneEntityID(landfall.GetUUID(), lighthouse.GetUUID())) == nullptr);
		}

		// M49's merge over M50 (ADR 0060's phase 9 ledger: M49's foliage joins M50's context extraction): an island's Foliage draws
		// in the world's tab at its anchor's placement, salted as the island's other items, and a hidden Proxy's Foliage does not.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3C and 3K): a view far from the world origin (the
		// editor's camera beside an island 34.75 km out) draws a context island's items in its own render space: each placed
		// item's translation plus the view's origin is the anchor's placement of the island's item, in double, within the
		// render-space float step there, and its matrix's other columns are the placement's.
		TEST_CASE("RenderContextExtraction: a context island far from the world origin joins a far view at its placement")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xfa12);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const Scope<Scene> world = makeScene("World");
			const glm::vec3 anchorPosition(24700.5f, 3.25f, 24600.75f);
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, anchorPosition);
			landfall.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = TransformSystem::QuaternionFromEulerDegrees({ 0.0f, 30.0f, 0.0f });
			});
			const Scope<Scene> island = makeScene("Landfall");
			const glm::vec3 local(2.375f, 1.5f, -0.625f);
			const Entity rock = AddMesh(*island, "Rock", local);
			for (Scene* scene : { world.get(), island.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&island](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? island.get() : nullptr;
			};
			RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };
			request.ExplicitCamera.Position = glm::dvec3(24705.0, 6.0, 24620.0);
			request.ExplicitCamera.Target = glm::dvec3(anchorPosition);
			Result<RenderSnapshot> view = ExtractRenderSnapshot(*world, request);
			REQUIRE(view.has_value());
			REQUIRE(view->Origin != glm::dvec3(0.0));
			const size_t before = view->Meshes.size();
			const std::vector<RenderContextScene> islands = PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland);
			REQUIRE(islands.size() == 1);
			static_cast<void>(AppendRenderContext(*view, *world, islands, request));
			REQUIRE(view->Meshes.size() == before + 1);
			const MeshDrawItem& placed = view->Meshes.back();
			CHECK(placed.Entity == DeriveSubSceneEntityID(landfall.GetUUID(), rock.GetUUID()));
			const glm::dmat4 placement = glm::dmat4(TransformSystem::ComputeWorldMatrix(landfall));
			const glm::dvec3 expected(placement * glm::dvec4(glm::dvec3(local), 1.0));
			const glm::dvec3 drawn = glm::dvec3(glm::vec3(placed.World[3])) + view->Origin;
			CHECK(glm::length(drawn - expected) < 1.0e-4);
			for (int column = 0; column < 3; ++column)
				CHECK(glm::length(glm::dvec3(glm::vec3(placed.World[column])) - glm::dvec3(placement[column])) < 1.0e-6);
		}

		TEST_CASE("RenderContextExtraction: a context island's Foliage joins the view at its placement")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xf011);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const auto addFoliage = [](Scene& scene, std::string_view name, const glm::vec3& position)
			{
				const Entity entity = AddEntity(scene, name, position);
				FoliageLayer layer;
				layer.Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
				FoliageComponent foliage;
				foliage.Instances.SetHandle(MeadowHandle);
				foliage.Layers = { layer };
				entity.AddComponent<FoliageComponent>(foliage);
				return entity;
			};
			const Scope<Scene> world = makeScene("World");
			const Entity silhouette = addFoliage(*world, "Silhouette", glm::vec3(100.0f, 0.0f, -3.0f));
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(100.0f, 0.0f, 0.0f), silhouette.GetUUID());
			const Scope<Scene> island = makeScene("Landfall");
			const Entity meadow = addFoliage(*island, "Meadow", glm::vec3(2.0f, 0.0f, 0.0f));
			for (Scene* scene : { world.get(), island.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&island](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? island.get() : nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };

			Result<RenderSnapshot> view = ExtractRenderSnapshot(*world, request);
			REQUIRE(view.has_value());
			REQUIRE(view->Foliage.size() == 1);
			const std::vector<RenderContextScene> islands = PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland);
			REQUIRE(islands.size() == 1);
			static_cast<void>(AppendRenderContext(*view, *world, islands, request));
			REQUIRE(view->Foliage.size() == 2);
			const FoliageItem& placed = view->Foliage[1];
			CHECK(placed.Entity == DeriveSubSceneEntityID(landfall.GetUUID(), meadow.GetUUID()));
			CHECK(placed.Instances == MeadowHandle);
			// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C, amended): a Foliage item's World is relative to
			// its Cell, the 32 m cell of its placed translation (102 m: cell 3, 6 m into it).
			CHECK(placed.Cell == glm::ivec3(3, 0, 0));
			CHECK(glm::vec3(placed.World[3]) == glm::vec3(6.0f, 0.0f, 0.0f));
			REQUIRE(placed.Layers.size() == 1);
			CHECK(placed.Layers[0].Mesh == BuiltinAssetHandles::CubeMesh);

			// In the island's tab the world's Foliage is the anchor's Proxy, hidden as Play disables it.
			Result<RenderSnapshot> islandView = ExtractRenderSnapshot(*island, request);
			REQUIRE(islandView.has_value());
			const std::vector<RenderContextScene> around = PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland);
			REQUIRE(around.size() == 1);
			static_cast<void>(AppendRenderContext(*islandView, *island, around, request));
			CHECK(islandView->Foliage.size() == 1);
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): a context island's decals join the view at its placement,
		// salted as its meshes, and its NoDecals receivers keep their ReceiveDecals; in the island's tab the world's join around it.
		TEST_CASE("RenderContextExtraction: a context island's decals draw at its placement, salted as its meshes")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xdec1);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const auto addDecal = [](Scene& scene, std::string_view name, const glm::vec3& position)
			{
				const Entity entity = AddEntity(scene, name, position);
				DecalComponent decal;
				decal.Material.SetHandle(AssetHandle(0xdec));
				decal.Size = glm::vec3(2.0f);
				entity.AddComponent<DecalComponent>(decal);
				return entity;
			};
			const Scope<Scene> world = makeScene("World");
			const Entity shore = addDecal(*world, "Shore", glm::vec3(-5.0f, 0.0f, 0.0f));
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(100.0f, 0.0f, 0.0f));
			const Scope<Scene> island = makeScene("Landfall");
			const Entity scorch = addDecal(*island, "Scorch", glm::vec3(2.0f, 0.0f, 0.0f));
			const Entity statue = AddMesh(*island, "Statue", glm::vec3(3.0f, 0.0f, 0.0f));
			statue.AddTag(NoDecalsTag);
			for (Scene* scene : { world.get(), island.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&island](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? island.get() : nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };

			Result<RenderSnapshot> view = ExtractRenderSnapshot(*world, request);
			REQUIRE(view.has_value());
			REQUIRE(view->Decals.size() == 1);
			CHECK(view->Decals[0].Entity == shore.GetUUID());
			const std::vector<RenderContextScene> islands = PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland);
			REQUIRE(islands.size() == 1);
			static_cast<void>(AppendRenderContext(*view, *world, islands, request));
			REQUIRE(view->Decals.size() == 2);
			const DecalItem& placed = view->Decals[1];
			CHECK(placed.Entity == DeriveSubSceneEntityID(landfall.GetUUID(), scorch.GetUUID()));
			CHECK(placed.Material == AssetHandle(0xdec));
			CHECK(glm::vec3(placed.World[3]) == glm::vec3(102.0f, 0.0f, 0.0f));
			CHECK(placed.World[0][0] == 2.0f);
			const MeshDrawItem* placedStatue = FindItem(*view, glm::vec3(103.0f, 0.0f, 0.0f));
			REQUIRE(placedStatue != nullptr);
			CHECK_FALSE(placedStatue->ReceiveDecals);

			// In the island's tab the world's decal joins around it, at the inverse of the anchor.
			Result<RenderSnapshot> islandView = ExtractRenderSnapshot(*island, request);
			REQUIRE(islandView.has_value());
			const std::vector<RenderContextScene> around = PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland);
			static_cast<void>(AppendRenderContext(*islandView, *island, around, request));
			REQUIRE(islandView->Decals.size() == 2);
			CHECK(glm::vec3(islandView->Decals[1].World[3]) == glm::vec3(-105.0f, 0.0f, 0.0f));

			// The W59.1 review's finding 3: without a decal of its own, the island still resolves its statue's tag, since the
			// world's Shore draws in both tabs (in play the islands are one runtime scene with the world).
			scorch.RemoveComponent<DecalComponent>();
			Result<RenderSnapshot> bareView = ExtractRenderSnapshot(*world, request);
			REQUIRE(bareView.has_value());
			static_cast<void>(AppendRenderContext(*bareView, *world, islands, request));
			REQUIRE(bareView->Decals.size() == 1);
			const MeshDrawItem* bareStatue = FindItem(*bareView, glm::vec3(103.0f, 0.0f, 0.0f));
			REQUIRE(bareStatue != nullptr);
			CHECK_FALSE(bareStatue->ReceiveDecals);
			Result<RenderSnapshot> bareIsland = ExtractRenderSnapshot(*island, request);
			REQUIRE(bareIsland.has_value());
			const MeshDrawItem* ownStatue = FindItem(*bareIsland, glm::vec3(3.0f, 0.0f, 0.0f));
			REQUIRE(ownStatue != nullptr);
			CHECK(ownStatue->ReceiveDecals); // alone, a scene without decals skips the walk
			static_cast<void>(AppendRenderContext(*bareIsland, *island, around, request));
			REQUIRE(bareIsland->Decals.size() == 1);
			ownStatue = FindItem(*bareIsland, glm::vec3(3.0f, 0.0f, 0.0f));
			REQUIRE(ownStatue != nullptr);
			CHECK_FALSE(ownStatue->ReceiveDecals);
		}

		// M52's merge over M50 (ADR 0060's phase 9 ledger, the layer filter: "M50's context items carry their own
		// scenes' masks"): a context scene extracts with the view's request and its layer list, so its dynamic items,
		// its static cells (joined by reference under the identity placement) and its Foliage carry the layers of its
		// own entities, which the view's camera filters as its own scene's.
		TEST_CASE("RenderContextExtraction: a context island's items, static cells and Foliage carry its own render layers")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0x1a7e);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const auto onMinimap = [](Entity entity)
			{
				entity.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			};
			constexpr uint32_t MinimapBit = 1u << 1;
			const Scope<Scene> world = makeScene("World");
			const Entity sea = AddMesh(*world, "Sea", glm::vec3(0.0f, -1.0f, 0.0f));
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(0.0f));
			const Scope<Scene> island = makeScene("Landfall");
			const Entity icons = AddEntity(*island, "Icons", glm::vec3(0.0f));
			onMinimap(icons);
			const Entity beacon = island->CreateEntity("Beacon", icons);
			AddCube(beacon);
			const Entity quay = AddMesh(*island, "Quay", glm::vec3(1.0f, 0.0f, 0.0f));
			const Entity rock = AddMesh(*island, "Rock", glm::vec3(5.0f, 0.0f, 0.0f));
			rock.AddComponent<StaticComponent>();
			onMinimap(rock);
			const Entity meadow = AddEntity(*island, "Meadow", glm::vec3(2.0f, 0.0f, 0.0f));
			FoliageLayer layer;
			layer.Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			FoliageComponent foliage;
			foliage.Instances.SetHandle(MeadowHandle);
			foliage.Layers = { layer };
			meadow.AddComponent<FoliageComponent>(foliage);
			onMinimap(meadow);
			for (Scene* scene : { world.get(), island.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&island](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? island.get() : nullptr;
			};
			RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };
			request.RenderLayers = { "Default", "Minimap" };

			Result<RenderSnapshot> view = ExtractRenderSnapshot(*world, request);
			REQUIRE(view.has_value());
			const std::vector<RenderContextScene> islands = PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland);
			REQUIRE(islands.size() == 1);
			const RenderContextResult added = AppendRenderContext(*view, *world, islands, request);
			const MeshDrawItem* placedBeacon = FindEntityItem(*view, DeriveSubSceneEntityID(landfall.GetUUID(), beacon.GetUUID()));
			const MeshDrawItem* placedQuay = FindEntityItem(*view, DeriveSubSceneEntityID(landfall.GetUUID(), quay.GetUUID()));
			const MeshDrawItem* ownSea = FindEntityItem(*view, sea.GetUUID());
			REQUIRE(placedBeacon != nullptr);
			REQUIRE(placedQuay != nullptr);
			REQUIRE(ownSea != nullptr);
			CHECK(placedBeacon->LayerMask == MinimapBit);
			CHECK(placedQuay->LayerMask == DefaultRenderLayerMask);
			CHECK(ownSea->LayerMask == DefaultRenderLayerMask);
			// The rock's cell joins by reference, with its island's mask.
			REQUIRE(added.Cells.size() == 1);
			CHECK(HoldsCell(*view, added.Cells[0].Cell));
			CHECK(added.Cells[0].Cell->LayerMask == MinimapBit);
			REQUIRE(added.Cells[0].Cell->Items.size() == 1);
			CHECK(added.Cells[0].Cell->Items[0].LayerMask == MinimapBit);
			REQUIRE(view->Foliage.size() == 1);
			CHECK(view->Foliage[0].Entity == DeriveSubSceneEntityID(landfall.GetUUID(), meadow.GetUUID()));
			CHECK(view->Foliage[0].LayerMask == MinimapBit);
		}

		// The landing's merge review (finding 5): in play an island's roots are its anchor's children, so an island entity with no
		// RenderLayer on itself or an island ancestor draws in the layer its anchor resolves (the anchor's own or an ancestor's),
		// and the world's tab draws it so: its dynamic items, its Foliage and its static items (the cell copied into the view, not
		// joined: the island's own cell keeps the island's masks) carry the anchor's mask. An island entity with a RenderLayer
		// above it keeps its own, and a static cell whose items all have one still joins by reference. In another island's tab,
		// the island drawn around it inherits its anchor's layer too, while the world keeps its own.
		TEST_CASE("RenderContextExtraction: a context island's entities without a render layer of their own take the one their anchor resolves")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0x1a7f);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const auto onLayer = [](Entity entity, std::string_view layer)
			{
				entity.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = std::string(layer) });
			};
			constexpr uint32_t MinimapBit = 1u << 1;
			constexpr uint32_t IslandsBit = 1u << 2;
			const Scope<Scene> world = makeScene("World");
			const Entity sea = AddMesh(*world, "Sea", glm::vec3(0.0f, -1.0f, 0.0f));
			const Entity archipelago = AddEntity(*world, "Archipelago", glm::vec3(0.0f));
			onLayer(archipelago, "Islands");
			const Entity landfall = AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(0.0f));
			REQUIRE(world->SetParent(landfall, archipelago).has_value());
			const Entity ridgeback = AddAnchor(*world, "Ridgeback", RidgebackHandle, glm::vec3(100.0f, 0.0f, 0.0f));
			const Scope<Scene> landfallIsland = makeScene("Landfall");
			const Entity quay = AddMesh(*landfallIsland, "Quay", glm::vec3(1.0f, 0.0f, 0.0f));
			const Entity icons = AddEntity(*landfallIsland, "Icons", glm::vec3(0.0f));
			onLayer(icons, "Minimap");
			const Entity beacon = landfallIsland->CreateEntity("Beacon", icons);
			AddCube(beacon);
			const Entity rock = AddMesh(*landfallIsland, "Rock", glm::vec3(5.0f, 0.0f, 0.0f));
			rock.AddComponent<StaticComponent>();
			// In the next static cell (StaticCellSize), on a layer of its own.
			const Entity lighthouse = AddMesh(*landfallIsland, "Lighthouse", glm::vec3(40.0f, 0.0f, 0.0f));
			lighthouse.AddComponent<StaticComponent>();
			onLayer(lighthouse, "Minimap");
			const Entity meadow = AddEntity(*landfallIsland, "Meadow", glm::vec3(2.0f, 0.0f, 0.0f));
			FoliageLayer layer;
			layer.Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			FoliageComponent foliage;
			foliage.Instances.SetHandle(MeadowHandle);
			foliage.Layers = { layer };
			meadow.AddComponent<FoliageComponent>(foliage);
			const Scope<Scene> ridgebackIsland = makeScene("Ridgeback");
			const Entity gull = AddMesh(*ridgebackIsland, "Gull", glm::vec3(2.0f, 0.0f, 0.0f));
			for (Scene* scene : { world.get(), landfallIsland.get(), ridgebackIsland.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&landfallIsland, &ridgebackIsland](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? landfallIsland.get() : handle == RidgebackHandle ? ridgebackIsland.get()
																								   : nullptr;
			};
			RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Flags = RenderViewFlags::Picking };
			request.RenderLayers = { "Default", "Minimap", "Islands" };
			// The layer mask of the mesh item of `entity` in `snapshot`; 0 without one.
			const auto maskOf = [](const RenderSnapshot& snapshot, UUID entity)
			{
				const MeshDrawItem* item = FindEntityItem(snapshot, entity);
				return item != nullptr ? item->LayerMask : 0u;
			};

			// The world's tab: Landfall's anchor resolves Islands, from the Archipelago above it; Ridgeback's resolves nothing.
			Result<RenderSnapshot> view = ExtractRenderSnapshot(*world, request);
			REQUIRE(view.has_value());
			const std::vector<RenderContextScene> islands = PlanRenderContext(*world, WorldHandle, true, AssetHandle(), findIsland);
			REQUIRE(islands.size() == 2);
			CHECK(islands[0].AnchorLayer == std::optional<std::string>("Islands"));
			CHECK_FALSE(islands[1].AnchorLayer.has_value());
			const RenderContextResult added = AppendRenderContext(*view, *world, islands, request);
			CHECK(maskOf(*view, DeriveSubSceneEntityID(landfall.GetUUID(), quay.GetUUID())) == IslandsBit);
			CHECK(maskOf(*view, DeriveSubSceneEntityID(landfall.GetUUID(), beacon.GetUUID())) == MinimapBit);
			CHECK(maskOf(*view, DeriveSubSceneEntityID(landfall.GetUUID(), rock.GetUUID())) == IslandsBit);
			CHECK(maskOf(*view, DeriveSubSceneEntityID(ridgeback.GetUUID(), gull.GetUUID())) == DefaultRenderLayerMask);
			CHECK(maskOf(*view, sea.GetUUID()) == DefaultRenderLayerMask);
			// Only the lighthouse's cell joins by reference, with the island's own mask.
			REQUIRE(added.Cells.size() == 1);
			CHECK(added.Cells[0].Cell->LayerMask == MinimapBit);
			REQUIRE(added.Cells[0].Cell->Items.size() == 1);
			CHECK(added.Cells[0].Cell->Items[0].Entity == lighthouse.GetUUID());
			REQUIRE(view->Foliage.size() == 1);
			CHECK(view->Foliage[0].Entity == DeriveSubSceneEntityID(landfall.GetUUID(), meadow.GetUUID()));
			CHECK(view->Foliage[0].LayerMask == IslandsBit);

			// Ridgeback's tab: Landfall around it still takes its anchor's layer; the world's own items keep theirs.
			Result<RenderSnapshot> ridgebackView = ExtractRenderSnapshot(*ridgebackIsland, request);
			REQUIRE(ridgebackView.has_value());
			const std::vector<RenderContextScene> around = PlanRenderContext(*world, WorldHandle, false, RidgebackHandle, findIsland);
			REQUIRE(around.size() == 2);
			CHECK_FALSE(around[0].AnchorLayer.has_value());
			static_cast<void>(AppendRenderContext(*ridgebackView, *ridgebackIsland, around, request));
			CHECK(maskOf(*ridgebackView, DeriveSubSceneEntityID(landfall.GetUUID(), quay.GetUUID())) == IslandsBit);
			CHECK(maskOf(*ridgebackView, DeriveSubSceneEntityID(landfall.GetUUID(), lighthouse.GetUUID())) == MinimapBit);
			CHECK(maskOf(*ridgebackView, DeriveSubSceneEntityID(ridgeback.GetUUID(), sea.GetUUID())) == DefaultRenderLayerMask);

			// The recheck of the merge review's fixes (finding 2): the mask an island inherits is part of the cache's key, since the
			// project's layer list changes with no scene edit. With Islands undeclared the anchor resolves Default and the rock's
			// cell joins by reference; declared, a second extraction through the same cache copies the cell with the anchor's mask.
			RenderContextCache cache;
			RenderExtractionRequest undeclared = request;
			undeclared.RenderLayers = { "Default", "Minimap" };
			Result<RenderSnapshot> before = ExtractRenderSnapshot(*world, undeclared);
			REQUIRE(before.has_value());
			const RenderContextResult beforeAdded = AppendRenderContext(*before, *world, islands, undeclared, &cache);
			CHECK(beforeAdded.Cells.size() == 2);
			CHECK(maskOf(*before, DeriveSubSceneEntityID(landfall.GetUUID(), rock.GetUUID())) == 0u);
			Result<RenderSnapshot> after = ExtractRenderSnapshot(*world, request);
			REQUIRE(after.has_value());
			const RenderContextResult afterAdded = AppendRenderContext(*after, *world, islands, request, &cache);
			CHECK(afterAdded.Cells.size() == 1);
			CHECK(maskOf(*after, DeriveSubSceneEntityID(landfall.GetUUID(), rock.GetUUID())) == IslandsBit);
		}

		// M61 (Docs/Decisions/0082-m61-weather.md decision 3G): an island's tab takes the world's Weather, as its Wind, unless the
		// island holds its own; placement leaves an island's Weather out (UniquePerScene), so Play shows the world's.
		TEST_CASE("RenderContextExtraction: an island's edit view takes the world's Weather")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xc0e1);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const Scope<Scene> world = makeScene("World");
			const WeatherComponent storm{ .Precipitation = WeatherPrecipitation::Rain, .Rate = 0.9f, .Wetness = 0.7f, .Seed = 5 };
			world->CreateEntity("Weather").AddComponent<WeatherComponent>(storm);
			static_cast<void>(AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(0.0f, 10.0f, 0.0f)));
			static_cast<void>(AddAnchor(*world, "Ridgeback", RidgebackHandle, glm::vec3(40.0f, 0.0f, 0.0f)));
			const Scope<Scene> landfallIsland = makeScene("Landfall");
			const Scope<Scene> ridgebackIsland = makeScene("Ridgeback");
			ridgebackIsland->CreateEntity("OwnWeather").AddComponent<WeatherComponent>(WeatherComponent{ .Precipitation = WeatherPrecipitation::Snow });
			for (Scene* scene : { world.get(), landfallIsland.get(), ridgebackIsland.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? landfallIsland.get() : handle == RidgebackHandle ? ridgebackIsland.get()
																								   : nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .SimulationTime = 2.5 };
			Result<RenderSnapshot> worldView = ExtractRenderSnapshot(*world, request);
			REQUIRE(worldView.has_value());
			REQUIRE(worldView->Weather.Enabled);

			Result<RenderSnapshot> islandView = ExtractRenderSnapshot(*landfallIsland, request);
			REQUIRE(islandView.has_value());
			CHECK_FALSE(islandView->Weather.Enabled);
			static_cast<void>(AppendRenderContext(*islandView, *landfallIsland, PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland), request));
			CHECK(islandView->Weather == worldView->Weather);
			CHECK(islandView->Weather.Wetness == storm.Wetness);
			CHECK(islandView->Weather.Time == 2.5);

			// Ridgeback holds its own Weather, which its tab keeps.
			Result<RenderSnapshot> ridgebackView = ExtractRenderSnapshot(*ridgebackIsland, request);
			REQUIRE(ridgebackView.has_value());
			static_cast<void>(AppendRenderContext(*ridgebackView, *ridgebackIsland, PlanRenderContext(*world, WorldHandle, false, RidgebackHandle, findIsland), request));
			CHECK(ridgebackView->Weather.Enabled);
			CHECK(ridgebackView->Weather.Precipitation == RenderPrecipitation::Snow);
		}

		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3B): one entity drives the Fog and its VolumetricFog, so an
		// island without a Fog of its own takes the world's volume with the world's Fog; an island with its own Fog keeps its
		// own, with its own volume or none.
		TEST_CASE("RenderContextExtraction: an island's edit view takes the world's VolumetricFog with the world's Fog")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0xc0e2);
			const auto makeScene = [&registry, &ids](std::string_view name)
			{
				return Scene::Create({ .Name = std::string(name), .Seed = 0, .Registry = registry.get(), .IdGenerator = &ids, .Runtime = false });
			};
			const Scope<Scene> world = makeScene("World");
			const VolumetricFogComponent beam{ .Quality = VolumetricFogQuality::High, .MaxDistance = 220.0f, .Anisotropy = 0.6f, .LightIntensity = 4.0f };
			Entity mist = world->CreateEntity("Mist");
			mist.AddComponent<FogComponent>(FogComponent{ .Density = 0.01f });
			mist.AddComponent<VolumetricFogComponent>(beam);
			static_cast<void>(AddAnchor(*world, "Landfall", LandfallHandle, glm::vec3(0.0f, 10.0f, 0.0f)));
			static_cast<void>(AddAnchor(*world, "Ridgeback", RidgebackHandle, glm::vec3(40.0f, 0.0f, 0.0f)));
			const Scope<Scene> landfallIsland = makeScene("Landfall");
			const Scope<Scene> ridgebackIsland = makeScene("Ridgeback");
			ridgebackIsland->CreateEntity("OwnFog").AddComponent<FogComponent>(FogComponent{ .Density = 0.2f });
			for (Scene* scene : { world.get(), landfallIsland.get(), ridgebackIsland.get() })
				static_cast<void>(TransformSystem::Update(*scene));
			const auto findIsland = [&](AssetHandle handle) -> const Scene*
			{
				return handle == LandfallHandle ? landfallIsland.get() : handle == RidgebackHandle ? ridgebackIsland.get()
																								   : nullptr;
			};
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64 };
			Result<RenderSnapshot> worldView = ExtractRenderSnapshot(*world, request);
			REQUIRE(worldView.has_value());
			REQUIRE(worldView->VolumetricFog.Enabled);
			CHECK(worldView->VolumetricFog.Quality == RenderVolumetricFogQuality::High);

			Result<RenderSnapshot> islandView = ExtractRenderSnapshot(*landfallIsland, request);
			REQUIRE(islandView.has_value());
			CHECK_FALSE(islandView->VolumetricFog.Enabled);
			static_cast<void>(AppendRenderContext(*islandView, *landfallIsland, PlanRenderContext(*world, WorldHandle, false, LandfallHandle, findIsland), request));
			CHECK(islandView->Fog.Enabled);
			CHECK(islandView->VolumetricFog == worldView->VolumetricFog);
			CHECK(islandView->VolumetricFog.MaxDistance == beam.MaxDistance);

			// Ridgeback holds its own Fog without a volume, which its tab keeps: no volume from the world's.
			Result<RenderSnapshot> ridgebackView = ExtractRenderSnapshot(*ridgebackIsland, request);
			REQUIRE(ridgebackView.has_value());
			static_cast<void>(AppendRenderContext(*ridgebackView, *ridgebackIsland, PlanRenderContext(*world, WorldHandle, false, RidgebackHandle, findIsland), request));
			CHECK(ridgebackView->Fog.Density == 0.2f);
			CHECK_FALSE(ridgebackView->VolumetricFog.Enabled);
		}
	}

}
