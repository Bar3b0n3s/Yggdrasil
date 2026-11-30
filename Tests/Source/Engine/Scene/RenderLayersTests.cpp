#include "TestsPCH.h"
#include "Engine/Scene/RenderLayers.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLayersComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RenderLayerComponent.h"
#include "Engine/Scene/Components/SpriteRendererComponent.h"
#include "Engine/Scene/Components/StaticComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TextComponent.h"
#include "Engine/Scene/Components/TilemapRendererComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/RenderStaticCache.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Render layers and texture views in render extraction (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md
// decisions 3C and 3D): the masks Scene/RenderLayers.h resolves, the masks extraction gives items, cameras, static cells and
// World canvases, the texture views the drawn raw images name, and the primary camera's rule. RenderExtractionTests.cpp
// reached MSVC's section limit at phase 8's landing, so M52's extraction cases live here, in its unit's file.

namespace Engine {

	// The settings section's bound is the masks' bit count (Project cannot include the Renderer header that declares it).
	static_assert(RenderLayersSettings::MaxRenderLayers == MaxRenderLayers);

	namespace {

		const std::vector<std::string> Layers = { "Default", "Minimap", "Monitor" };
		constexpr uint32_t MinimapBit = 1u << 1;
		constexpr uint32_t MonitorBit = 1u << 2;

		Entity CreateCube(Scene& scene, std::string_view name, Entity parent = {}, glm::vec3 position = glm::vec3(0.0f))
		{
			Entity entity = scene.CreateEntity(name, parent);
			entity.AddComponent<MeshRendererComponent>().Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			entity.Patch<TransformComponent>([position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			return entity;
		}

		Entity CreateCamera(Scene& scene, std::string_view name, bool primary)
		{
			Entity camera = scene.CreateEntity(name);
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = primary });
			return camera;
		}

		// A canvas element of `canvas` drawing a raw image at (x, 0), 8 x 8 units.
		Entity AddRawImage(Scene& scene, std::string_view name, Entity canvas, float x, UiRawImageComponent image)
		{
			Entity entity = scene.CreateEntity(name, canvas);
			entity.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(0.0f), .Pivot = glm::vec2(0.0f), .Position = glm::vec2(x, 0.0f), .Size = glm::vec2(8.0f) });
			entity.AddComponent<UiRawImageComponent>(image);
			return entity;
		}

		Result<RenderSnapshot> Extract(const Scene& scene, std::vector<std::string> layers, RenderCameraSource source = RenderCameraSource::Primary)
		{
			RenderExtractionRequest request;
			request.Camera = source;
			request.Width = 64;
			request.Height = 32;
			request.RenderLayers = std::move(layers);
			return ExtractRenderSnapshot(scene, request);
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RenderLayers: an entity takes the nearest RenderLayer on itself or an ancestor, Default without one")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity root = scene.CreateEntity("Root");
			Entity icons = scene.CreateEntity("Icons", root);
			icons.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			Entity beacon = scene.CreateEntity("Beacon", icons);
			Entity flag = scene.CreateEntity("Flag", beacon);
			Entity screen = scene.CreateEntity("Screen", beacon);
			screen.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Monitor" });
			Entity pixel = scene.CreateEntity("Pixel", screen);
			Entity back = scene.CreateEntity("Back", screen);
			back.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Default" });

			CHECK(ResolveRenderLayerMask(root, Layers) == DefaultRenderLayerMask);
			CHECK(ResolveRenderLayerMask(icons, Layers) == MinimapBit);
			CHECK(ResolveRenderLayerMask(beacon, Layers) == MinimapBit);
			CHECK(ResolveRenderLayerMask(flag, Layers) == MinimapBit);
			CHECK(ResolveRenderLayerMask(screen, Layers) == MonitorBit);
			CHECK(ResolveRenderLayerMask(pixel, Layers) == MonitorBit);
			CHECK(ResolveRenderLayerMask(back, Layers) == DefaultRenderLayerMask);
			// Without a list every entity is in Default.
			CHECK(ResolveRenderLayerMask(pixel, {}) == DefaultRenderLayerMask);
			// Reparented out from under the Minimap root, the flag takes Default again.
			REQUIRE(scene.SetParent(flag, Entity{}));
			CHECK(ResolveRenderLayerMask(flag, Layers) == DefaultRenderLayerMask);
			CHECK(FindRenderLayerBit("Monitor", Layers) == MonitorBit);
			CHECK(FindRenderLayerBit("Missing", Layers) == 0);
			CHECK(HasRenderLayers(scene));
		}

		TEST_CASE("RenderLayers: an undeclared name draws in Default, and a camera ignores it")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity icon = scene.CreateEntity("Icon");
			icon.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Radar" });
			CHECK(ResolveRenderLayerMask(icon, Layers) == DefaultRenderLayerMask);

			Entity camera = CreateCamera(scene, "Camera", true);
			// Without CameraLayers, or with an empty request list, a camera draws every layer.
			CHECK(ComputeCameraLayerMask(camera, Layers) == AllRenderLayers);
			camera.AddComponent<CameraLayersComponent>(CameraLayersComponent{ .Layers = { "Radar", "Minimap", "Minimap" } });
			CHECK(ComputeCameraLayerMask(camera, Layers) == MinimapBit);
			CHECK(ComputeCameraLayerMask(camera, {}) == AllRenderLayers);
			camera.Patch<CameraLayersComponent>([](CameraLayersComponent& layers)
			{
				layers.Layers = { "Radar" };
			});
			CHECK(ComputeCameraLayerMask(camera, Layers) == 0);
			camera.Patch<CameraLayersComponent>([](CameraLayersComponent& layers)
			{
				layers.Layers.clear();
			});
			CHECK(ComputeCameraLayerMask(camera, Layers) == 0);
		}

		TEST_CASE("RenderExtraction: drawn items carry their entity's layer mask and the camera its CameraLayers' mask")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity camera = CreateCamera(scene, "Camera", true);
			camera.AddComponent<CameraLayersComponent>(CameraLayersComponent{ .Layers = { "Default", "Monitor" } });
			Entity icons = scene.CreateEntity("Icons");
			icons.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			Entity cube = CreateCube(scene, "Cube", icons);
			cube.AddComponent<TextComponent>().Text = "Camp";
			Entity sprite = scene.CreateEntity("Sprite", icons);
			sprite.AddComponent<SpriteRendererComponent>();
			Entity tilemap = scene.CreateEntity("Tilemap", icons);
			tilemap.AddComponent<TilemapRendererComponent>().Tilemap = TypedAssetHandle<AssetType::Tilemap>(AssetHandle(0x7111));
			Entity terrain = scene.CreateEntity("Terrain", icons);
			terrain.AddComponent<TerrainComponent>().Heightfield = TypedAssetHandle<AssetType::Heightfield>(AssetHandle(0x7112));
			Entity water = scene.CreateEntity("Water", icons);
			water.AddComponent<WaterComponent>(WaterComponent{ .Shape = WaterShape::Rectangle });
			CreateCube(scene, "Plain");
			Entity monitor = scene.CreateEntity("Monitor");
			monitor.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Monitor" });
			monitor.AddComponent<UiCanvasComponent>(UiCanvasComponent{ .RenderMode = UiCanvasRenderMode::World, .WorldWidth = 64, .WorldHeight = 32 });
			AddRawImage(scene, "Screen", monitor, 0.0f, UiRawImageComponent{});
			TransformSystem::Update(scene);

			Result<RenderSnapshot> snapshot = Extract(scene, Layers);
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			CHECK(snapshot->Camera.LayerMask == (DefaultRenderLayerMask | MonitorBit));
			REQUIRE(snapshot->Meshes.size() == 2);
			CHECK(snapshot->Meshes[0].Entity == cube.GetUUID());
			CHECK(snapshot->Meshes[0].LayerMask == MinimapBit);
			CHECK(snapshot->Meshes[1].LayerMask == DefaultRenderLayerMask);
			REQUIRE(snapshot->Texts.size() == 1);
			CHECK(snapshot->Texts[0].LayerMask == MinimapBit);
			REQUIRE(snapshot->Sprites.size() == 1);
			CHECK(snapshot->Sprites[0].LayerMask == MinimapBit);
			REQUIRE(snapshot->Tilemaps.size() == 1);
			CHECK(snapshot->Tilemaps[0].LayerMask == MinimapBit);
			REQUIRE(snapshot->Terrains.size() == 1);
			CHECK(snapshot->Terrains[0].LayerMask == MinimapBit);
			REQUIRE(snapshot->Waters.size() == 1);
			CHECK(snapshot->Waters[0].LayerMask == MinimapBit);
			REQUIRE(snapshot->Ui.WorldCanvases.size() == 1);
			CHECK(snapshot->Ui.WorldCanvases[0].LayerMask == MonitorBit);

			// An Entity request takes that camera's mask; an Explicit one its own (every layer by default).
			Entity map = CreateCamera(scene, "Map", false);
			map.AddComponent<CameraLayersComponent>(CameraLayersComponent{ .Layers = { "Minimap" } });
			RenderExtractionRequest request;
			request.Camera = RenderCameraSource::Entity;
			request.CameraEntity = map.GetUUID();
			request.Width = 16;
			request.Height = 16;
			request.RenderLayers = Layers;
			snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->Camera.LayerMask == MinimapBit);
			snapshot = Extract(scene, Layers, RenderCameraSource::Explicit);
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->Camera.LayerMask == AllRenderLayers);
			request.Camera = RenderCameraSource::Explicit;
			request.ExplicitCamera.LayerMask = MonitorBit;
			snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->Camera.LayerMask == MonitorBit);
			// Undeclared without the list: every item in Default, every camera all layers.
			snapshot = Extract(scene, {});
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->Camera.LayerMask == AllRenderLayers);
			CHECK(snapshot->Meshes[0].LayerMask == DefaultRenderLayerMask);
		}

		TEST_CASE("RenderExtraction: a scene without RenderLayer or CameraLayers extracts as before")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			CreateCamera(scene, "Camera", true);
			Entity island = scene.CreateEntity("Island");
			island.AddComponent<StaticComponent>();
			CreateCube(scene, "Rock", island, glm::vec3(1.0f, 0.0f, 1.0f));
			CreateCube(scene, "Crate");
			scene.CreateEntity("Label").AddComponent<TextComponent>().Text = "Hello";
			scene.CreateEntity("Sprite").AddComponent<SpriteRendererComponent>();
			TransformSystem::Update(scene);
			CHECK_FALSE(HasRenderLayers(scene));

			for (const std::vector<std::string>& layers : { std::vector<std::string>{}, Layers })
			{
				Result<RenderSnapshot> snapshot = Extract(scene, layers);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				CHECK(snapshot->Camera.LayerMask == AllRenderLayers);
				REQUIRE(snapshot->Meshes.size() == 1);
				CHECK(snapshot->Meshes[0].LayerMask == DefaultRenderLayerMask);
				REQUIRE(snapshot->Texts.size() == 1);
				CHECK(snapshot->Texts[0].LayerMask == DefaultRenderLayerMask);
				REQUIRE(snapshot->Sprites.size() == 1);
				CHECK(snapshot->Sprites[0].LayerMask == DefaultRenderLayerMask);
				REQUIRE(snapshot->StaticSet != nullptr);
				REQUIRE(snapshot->StaticSet->Cells.size() == 1);
				CHECK(snapshot->StaticSet->Cells[0]->LayerMask == DefaultRenderLayerMask);
				CHECK(snapshot->StaticSet->Cells[0]->Items[0].LayerMask == DefaultRenderLayerMask);
				CHECK(snapshot->TextureViews.empty());
			}
			// A new layer list in a scene without RenderLayer rebuilds no cell.
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 0);
		}

		TEST_CASE("RenderExtraction: a texture view is listed once per camera a drawn raw image names, in canonical order")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			CreateCamera(scene, "Main", true);
			Entity first = CreateCamera(scene, "First", false);
			first.AddComponent<CameraTargetComponent>(CameraTargetComponent{ .Width = 128, .Height = 96, .UpdateInterval = 4, .Path = CameraTargetPath::Simple });
			first.AddComponent<CameraLayersComponent>(CameraLayersComponent{ .Layers = { "Default", "Minimap" } });
			Entity second = CreateCamera(scene, "Second", false);
			second.AddComponent<CameraTargetComponent>(CameraTargetComponent{ .Width = 64, .Height = 32, .UpdateInterval = 1, .Path = CameraTargetPath::Full });
			Entity unshown = CreateCamera(scene, "Unshown", false);
			unshown.AddComponent<CameraTargetComponent>();
			Entity untargeted = CreateCamera(scene, "Untargeted", false);
			Entity disabled = CreateCamera(scene, "Disabled", false);
			disabled.AddComponent<CameraTargetComponent>();
			disabled.SetActive(false);

			Entity hud = scene.CreateEntity("Hud");
			hud.AddComponent<UiCanvasComponent>();
			const Entity a = AddRawImage(scene, "A", hud, 0.0f, UiRawImageComponent{ .Camera = second.GetUUID() });
			const Entity b = AddRawImage(scene, "B", hud, 8.0f, UiRawImageComponent{ .Camera = first.GetUUID(), .UvRect = glm::vec4(0.25f, 0.25f, 0.5f, 0.5f) });
			const Entity c = AddRawImage(scene, "C", hud, 16.0f, UiRawImageComponent{ .Camera = second.GetUUID() });
			const Entity d = AddRawImage(scene, "D", hud, 24.0f, UiRawImageComponent{ .Camera = untargeted.GetUUID() });
			const Entity e = AddRawImage(scene, "E", hud, 32.0f, UiRawImageComponent{ .Camera = disabled.GetUUID() });
			const Entity f = AddRawImage(scene, "F", hud, 40.0f,
				UiRawImageComponent{ .Texture = TypedAssetHandle<AssetType::Texture>(AssetHandle(0x7113)), .Color = glm::vec4(0.5f) });
			first.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 50.0f, 0.0f);
			});
			TransformSystem::Update(scene);

			Result<RenderSnapshot> snapshot = Extract(scene, Layers);
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			REQUIRE(snapshot->TextureViews.size() == 2);
			const TextureViewItem& minimap = snapshot->TextureViews[0];
			CHECK(minimap.Camera.Entity == first.GetUUID());
			CHECK(minimap.Width == 128);
			CHECK(minimap.Height == 96);
			CHECK(minimap.UpdateInterval == 4);
			CHECK(minimap.Path == RenderTextureViewPath::Simple);
			CHECK(minimap.Camera.ViewportWidth == 128);
			CHECK(minimap.Camera.ViewportHeight == 96);
			CHECK(minimap.Camera.Position == glm::vec3(0.0f, 50.0f, 0.0f));
			CHECK(minimap.Camera.LayerMask == (DefaultRenderLayerMask | MinimapBit));
			CHECK_FALSE(minimap.Camera.PreviousViewProjection.has_value());
			CHECK(minimap.Camera.Projection
				== ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 1000.0f, 128, 96));
			const TextureViewItem& full = snapshot->TextureViews[1];
			CHECK(full.Camera.Entity == second.GetUUID());
			CHECK(full.Path == RenderTextureViewPath::Full);
			CHECK(full.Camera.LayerMask == AllRenderLayers);

			std::map<UUID, const UiDrawItem*> items;
			for (const UiDrawItem& item : snapshot->Ui.Items)
				items[item.Entity] = &item;
			REQUIRE(items.size() == 6);
			const auto itemOf = [&items](const Entity& element) -> const UiDrawItem&
			{
				return *items.find(element.GetUUID())->second; // every element drew one (the size check)
			};
			CHECK(itemOf(a).Kind == UiDrawKind::RawImage);
			CHECK(itemOf(a).TextureView == 1);
			CHECK(itemOf(b).TextureView == 0);
			CHECK(itemOf(b).UvRect == glm::vec4(0.25f, 0.25f, 0.5f, 0.5f));
			CHECK(itemOf(c).TextureView == 1);
			// A camera without a target, or a disabled one, shows nothing but the raw image's colour.
			CHECK(itemOf(d).TextureView == UiNoTextureView);
			CHECK_FALSE(itemOf(d).Texture.IsValid());
			CHECK(itemOf(e).TextureView == UiNoTextureView);
			CHECK(itemOf(f).TextureView == UiNoTextureView);
			CHECK(itemOf(f).Texture == AssetHandle(0x7113));

			// The scene view draws no Screen canvas, so it lists no texture view; nor does a view whose raw images are gone.
			snapshot = Extract(scene, Layers, RenderCameraSource::Explicit);
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->TextureViews.empty());
			hud.SetActive(false);
			TransformSystem::Update(scene);
			snapshot = Extract(scene, Layers);
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->TextureViews.empty());
		}

		TEST_CASE("RenderExtraction: a camera with a CameraTarget is never the primary camera")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity target = CreateCamera(scene, "Target", true);
			target.AddComponent<CameraTargetComponent>();
			CHECK_FALSE(FindPrimaryCamera(scene).IsValid());
			Result<RenderSnapshot> snapshot = Extract(scene, Layers);
			REQUIRE(snapshot.has_value());
			CHECK_FALSE(snapshot->HasCamera);

			Entity main = CreateCamera(scene, "Main", true);
			CHECK(FindPrimaryCamera(scene).GetUUID() == main.GetUUID());
			target.RemoveComponent<CameraTargetComponent>();
			CHECK(FindPrimaryCamera(scene).GetUUID() == target.GetUUID());
		}

		TEST_CASE("RenderStaticCache: a RenderLayer write rebuilds only the cells of its subtree's static items")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity island = scene.CreateEntity("Island");
			island.AddComponent<StaticComponent>();
			Entity icons = scene.CreateEntity("Icons", island);
			icons.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Default" });
			const Entity beacon = CreateCube(scene, "Beacon", icons, glm::vec3(1.0f, 0.0f, 1.0f));
			const Entity rock = CreateCube(scene, "Rock", island, glm::vec3(40.0f, 0.0f, 1.0f));
			TransformSystem::Update(scene);
			const auto cellOf = [](const RenderStaticSet& set, glm::ivec2 key) -> const RenderStaticCell*
			{
				for (const Ref<const RenderStaticCell>& cell : set.Cells)
				{
					if (cell->Key == key)
						return cell.get();
				}
				return nullptr;
			};
			const Ref<const RenderStaticSet> first = scene.RefreshStaticSet(Layers);
			REQUIRE(first != nullptr);
			REQUIRE(first->Cells.size() == 2);
			const RenderStaticCell* beaconCell = cellOf(*first, glm::ivec2(0, 0));
			const RenderStaticCell* rockCell = cellOf(*first, glm::ivec2(1, 0));
			REQUIRE(beaconCell != nullptr);
			REQUIRE(rockCell != nullptr);
			CHECK(beaconCell->LayerMask == DefaultRenderLayerMask);
			CHECK(beaconCell->Items[0].Entity == beacon.GetUUID());

			// The icons move to the Minimap layer: only the beacon's cell is rebuilt.
			icons.Patch<RenderLayerComponent>([](RenderLayerComponent& layer)
			{
				layer.Layer = "Minimap";
			});
			const Ref<const RenderStaticSet> second = scene.RefreshStaticSet(Layers);
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 1);
			const RenderStaticCell* moved = cellOf(*second, glm::ivec2(0, 0));
			REQUIRE(moved != nullptr);
			CHECK(moved != beaconCell);
			CHECK(moved->LayerMask == MinimapBit);
			CHECK(moved->Items[0].LayerMask == MinimapBit);
			CHECK(cellOf(*second, glm::ivec2(1, 0)) == rockCell);

			// A write of the same layer, and a refresh with the same list, rebuild nothing.
			icons.Patch<RenderLayerComponent>([](RenderLayerComponent& layer)
			{
				layer.Layer = "Minimap";
			});
			static_cast<void>(scene.RefreshStaticSet(Layers));
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 0);

			// The rock reparented under the icons joins their layer: its cell alone is rebuilt.
			REQUIRE(scene.SetParent(rock, icons));
			TransformSystem::Update(scene);
			const Ref<const RenderStaticSet> third = scene.RefreshStaticSet(Layers);
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 1);
			const RenderStaticCell* rocks = cellOf(*third, glm::ivec2(1, 0));
			REQUIRE(rocks != nullptr);
			CHECK(rocks->LayerMask == MinimapBit);
			CHECK(cellOf(*third, glm::ivec2(0, 0)) == moved);

			// A list without the layer draws both in Default again; removing the RenderLayer too.
			static_cast<void>(scene.RefreshStaticSet(std::vector<std::string>{ "Default", "Monitor" }));
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 2);
			icons.RemoveComponent<RenderLayerComponent>();
			static_cast<void>(scene.RefreshStaticSet(Layers));
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 0);
		}

		// The lead's decision on the W52.1 review's follow-up 1: a RenderLayer's change re-resolves only its entity's subtree. In a
		// layered scene of three static cells, a spawned icon root with a RenderLayer and a cube under it rebuilds the cube's cell
		// alone; a RenderLayer added to the root of a held item rebuilds that item's cell alone and resolves that item alone again
		// (GetLastEvaluations: a full pass would evaluate every static entity and held item, six stones beside the tree among
		// them; the W52.2 review's finding 2); and the icon's destruction rebuilds its cell alone, the other cells kept, every
		// mask as the Debug full-rebuild check computes it.
		TEST_CASE("RenderStaticCache: spawning and destroying a RenderLayer entity rebuilds only the cells its subtree touches")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity marker = scene.CreateEntity("Marker");
			marker.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Monitor" }); // the scene is layered throughout
			Entity island = scene.CreateEntity("Island");
			island.AddComponent<StaticComponent>();
			Entity west = scene.CreateEntity("West", island);
			static_cast<void>(CreateCube(scene, "Rock", west, glm::vec3(1.0f, 0.0f, 1.0f)));
			static_cast<void>(CreateCube(scene, "Tree", island, glm::vec3(40.0f, 0.0f, 1.0f)));
			for (const std::string_view stone : { "Stone0", "Stone1", "Stone2", "Stone3", "Stone4", "Stone5" })
				static_cast<void>(CreateCube(scene, stone, island, glm::vec3(42.0f, 0.0f, 1.0f)));
			TransformSystem::Update(scene);
			static_cast<void>(scene.RefreshStaticSet(Layers));
			const uint64_t before = scene.GetStaticCache()->GetStaticCellRebuilds();

			// Spawned: a root with a RenderLayer and a static cube under it, in a cell of its own.
			Entity icon = scene.CreateEntity("Icon", island);
			icon.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			static_cast<void>(CreateCube(scene, "Dot", icon, glm::vec3(70.0f, 0.0f, 1.0f)));
			TransformSystem::Update(scene);
			const Ref<const RenderStaticSet> spawned = scene.RefreshStaticSet(Layers);
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 1);
			CHECK(scene.GetStaticCache()->GetStaticCellRebuilds() == before + 1);
			REQUIRE(spawned->Cells.size() == 3);
			CHECK(spawned->Cells[2]->LayerMask == MinimapBit);

			// A RenderLayer added to the rock's parent: the rock's cell alone, and the rock alone resolved again.
			west.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			const Ref<const RenderStaticSet> marked = scene.RefreshStaticSet(Layers);
			CHECK(scene.GetStaticCache()->GetLastEvaluations() == 1);
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 1);
			CHECK(marked->Cells[0]->LayerMask == MinimapBit);
			CHECK(marked->Cells[1] == spawned->Cells[1]);
			CHECK(marked->Cells[2] == spawned->Cells[2]);

			// The icon destroyed: its cell alone (the scene stays layered).
			scene.DestroyEntity(icon);
			TransformSystem::Update(scene);
			const Ref<const RenderStaticSet> destroyed = scene.RefreshStaticSet(Layers);
			CHECK(scene.GetStaticCache()->GetLastCellRebuilds() == 1);
			REQUIRE(destroyed->Cells.size() == 2);
			CHECK(destroyed->Cells[0] == marked->Cells[0]);
			CHECK(destroyed->Cells[1] == marked->Cells[1]);
			CHECK(scene.GetStaticCache()->GetStaticCellRebuilds() == before + 3);
		}

		// W52.3's measure of departure 1: after a structural change in a layered scene, the static cache resolves every held
		// item's mask again in one pass, each item taking its own RenderLayer or its parent's mask, an ancestor resolved once a
		// pass (RefreshLayerMasks' memo) and a sibling taking its predecessor's parent's mask. Every item's mask is
		// ResolveRenderLayerMask's, across several passes: a reparent under another layer (a stale memo entry of the pass
		// before must not count), siblings under one parent, an item with its own RenderLayer, an undeclared name and an ancestor
		// three levels up; last, a cube made after a destruction checks the item path of an index the scene may reuse (the
		// static cache's slots key an item by its handle; the memo records ancestors only, never this leaf).
		TEST_CASE("RenderStaticCache: a structural change resolves every static item's layer as ResolveRenderLayerMask does")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity island = scene.CreateEntity("Island");
			island.AddComponent<StaticComponent>();
			Entity minimap = scene.CreateEntity("Minimap", island);
			minimap.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			Entity group = scene.CreateEntity("Group", minimap);
			static_cast<void>(CreateCube(scene, "First", group, glm::vec3(1.0f, 0.0f, 1.0f)));
			static_cast<void>(CreateCube(scene, "Second", group, glm::vec3(2.0f, 0.0f, 1.0f)));
			Entity plain = scene.CreateEntity("Plain", island);
			Entity monitor = scene.CreateEntity("Monitor", plain);
			monitor.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Monitor" });
			Entity deep = scene.CreateEntity("Deep", monitor);
			Entity deeper = scene.CreateEntity("Deeper", deep);
			static_cast<void>(CreateCube(scene, "Far", deeper, glm::vec3(40.0f, 0.0f, 1.0f)));
			Entity own = CreateCube(scene, "Own", island, glm::vec3(3.0f, 0.0f, 1.0f));
			own.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Monitor" });
			Entity radar = scene.CreateEntity("Radar", island);
			radar.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Radar" });
			static_cast<void>(CreateCube(scene, "Undeclared", radar, glm::vec3(4.0f, 0.0f, 1.0f)));
			Entity loose = CreateCube(scene, "Loose", island, glm::vec3(5.0f, 0.0f, 1.0f));
			TransformSystem::Update(scene);
			// Every held item's mask against ResolveRenderLayerMask, and how many items the set holds.
			const auto checkMasks = [&scene]()
			{
				const Ref<const RenderStaticSet> set = scene.RefreshStaticSet(Layers);
				size_t items = 0;
				for (const Ref<const RenderStaticCell>& cell : set->Cells)
				{
					for (const MeshDrawItem& item : cell->Items)
					{
						const ConstEntity entity = std::as_const(scene).FindEntityByID(item.Entity);
						REQUIRE(entity.IsValid());
						CAPTURE(entity.GetName());
						CHECK(item.LayerMask == ResolveRenderLayerMask(entity, Layers));
						++items;
					}
				}
				return items;
			};
			CHECK(checkMasks() == 6);
			// A structural change (a spawned entity) resolves every held item again.
			static_cast<void>(scene.CreateEntity("Spawned"));
			CHECK(checkMasks() == 6);
			CHECK(scene.GetStaticCache()->GetLastEvaluations() >= 6);
			// The group moves under the Monitor branch, three levels below its RenderLayer: its siblings follow.
			REQUIRE(scene.SetParent(group, deeper));
			TransformSystem::Update(scene);
			CHECK(checkMasks() == 6);
			// The Monitor branch moves under the Minimap root (its own RenderLayer still decides) and the loose cube is destroyed;
			// then a cube made after it may reuse its index, which checks the cache's item path, not the memo.
			REQUIRE(scene.SetParent(monitor, minimap));
			scene.DestroyEntity(loose);
			TransformSystem::Update(scene);
			CHECK(checkMasks() == 5);
			static_cast<void>(CreateCube(scene, "Reborn", radar, glm::vec3(6.0f, 0.0f, 1.0f)));
			TransformSystem::Update(scene);
			CHECK(checkMasks() == 6);
		}

		// The W52.1 review's finding 2: a project validation of a layered scene extracts with the project's list, so the static
		// cache keeps its list and rebuilds nothing between the views' refreshes.
		TEST_CASE("RenderStaticCache: a render validation with the project's layers rebuilds no cell")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			Scene& scene = fixture.GetScene();
			Entity island = scene.CreateEntity("Island");
			island.AddComponent<StaticComponent>();
			Entity icons = scene.CreateEntity("Icons", island);
			icons.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			static_cast<void>(CreateCube(scene, "Beacon", icons, glm::vec3(1.0f, 0.0f, 1.0f)));
			TransformSystem::Update(scene);
			static_cast<void>(scene.RefreshStaticSet(Layers));
			const uint64_t before = scene.GetStaticCache()->GetStaticCellRebuilds();
			REQUIRE(EvaluateRenderSceneValidation(scene, assets, Layers).has_value());
			static_cast<void>(scene.RefreshStaticSet(Layers));
			CHECK(scene.GetStaticCache()->GetStaticCellRebuilds() == before);
			// An empty list (the default, for a scene no view extracts) would drop the masks and rebuild the cell, twice.
			REQUIRE(EvaluateRenderSceneValidation(scene, assets).has_value());
			static_cast<void>(scene.RefreshStaticSet(Layers));
			CHECK(scene.GetStaticCache()->GetStaticCellRebuilds() == before + 2);
		}

		// The W52.1 review's finding 3: a cell built without the cache (a test's, a renderer's own) of items that keep their
		// default mask carries their mask.
		TEST_CASE("RenderStaticCache: a default cell's mask is a default item's")
		{
			CHECK(RenderStaticCell{}.LayerMask == MeshDrawItem{}.LayerMask);
			CHECK(RenderStaticCell{}.LayerMask == DefaultRenderLayerMask);
		}
	}

}
