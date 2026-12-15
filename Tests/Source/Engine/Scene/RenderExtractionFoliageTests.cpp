#include "TestsPCH.h"

#include "Engine/Scene/RenderExtraction.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/RenderLayerComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The scatter's extraction (M49, Docs/Decisions/0068-m49-scatter.md decision 3E), beside RenderExtractionTests.cpp, which is
// at MSVC's section limit: one FoliageItem per effectively enabled Foliage with Instances, in canonical order, at its entity's
// rendered world matrix, with its layers' look and distance.

namespace Engine {

	TEST_SUITE("Scene")
	{
		TEST_CASE("RenderExtraction: an enabled Foliage reaches the snapshot with its layers at its world matrix")
		{
			Test::SceneTestFixture setup;
			Scene& scene = setup.GetScene();
			// A scene without a Foliage extracts none.
			{
				const Result<RenderSnapshot> none = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
				REQUIRE(none.has_value());
				CHECK(none->Foliage.empty());
			}
			const auto addFoliage = [&scene](std::string_view name, AssetHandle instances, const glm::vec3& at)
			{
				Entity entity = scene.CreateEntity(std::string(name));
				entity.Patch<TransformComponent>([&at](TransformComponent& transform)
				{
					transform.Translation = at;
					transform.Scale = glm::vec3(2.0f, 1.0f, 2.0f);
				});
				entity.AddComponent<TerrainComponent>();
				FoliageComponent foliage;
				foliage.Instances = TypedAssetHandle<AssetType::Foliage>(instances);
				FoliageLayer grass;
				grass.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::QuadMesh);
				grass.Materials = { TypedAssetHandle<AssetType::Material>(AssetHandle(0x99)), TypedAssetHandle<AssetType::Material>() };
				grass.CastShadows = false;
				grass.CullDistance = 140.0f;
				grass.LodBias = 0.5f;
				grass.ShadowLodOffset = 3;
				grass.FadeWidth = 0.25f;
				grass.Spacing = 0.5f; // a placement rule, which the snapshot leaves out
				FoliageLayer empty;
				foliage.Layers = { grass, empty };
				entity.AddComponent<FoliageComponent>(foliage);
				return entity;
			};
			Entity first = addFoliage("Meadow", AssetHandle(0xf01), glm::vec3(10.0f, 0.0f, -5.0f));
			Entity second = addFoliage("Dunes", AssetHandle(0xf02), glm::vec3(-30.0f, 2.0f, 4.0f));
			addFoliage("Bare", AssetHandle(), glm::vec3(0.0f));
			Entity disabled = addFoliage("Disabled", AssetHandle(0xf03), glm::vec3(0.0f));
			disabled.SetActive(false);
			TransformSystem::Update(scene);

			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			// The two enabled ones with Instances, in canonical order; no PickTable entry (their instances take static ids).
			REQUIRE(snapshot->Foliage.size() == 2);
			CHECK(snapshot->PickTable.empty());
			const FoliageItem& meadow = snapshot->Foliage[0];
			CHECK(meadow.Entity == first.GetUUID());
			CHECK(snapshot->Foliage[1].Entity == second.GetUUID());
			CHECK(meadow.Instances == AssetHandle(0xf01));
			// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C, amended): World's translation is relative to
			// its Cell (the 32 m cell of the precise translation, (0, 0, -1) for (10, 0, -5)), Cell * 32 + World[3] in double is
			// the entity's translation, and the rest of World is the world matrix byte for byte.
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(first);
			CHECK(meadow.Cell == glm::ivec3(0, 0, -1));
			const glm::dvec3 cellOrigin = glm::dvec3(meadow.Cell) * static_cast<double>(StaticCellSize);
			CHECK(cellOrigin + glm::dvec3(glm::vec3(meadow.World[3])) == glm::dvec3(glm::vec3(world[3])));
			CHECK(std::memcmp(&meadow.World, &world, 3 * sizeof(glm::vec4)) == 0);
			CHECK(meadow.World[3].w == 1.0f);
			REQUIRE(meadow.Layers.size() == 2);
			const FoliageLayerItem& grass = meadow.Layers[0];
			CHECK(grass.Mesh == BuiltinAssetHandles::QuadMesh);
			CHECK(grass.Materials == std::vector<AssetHandle>{ AssetHandle(0x99), AssetHandle() });
			CHECK_FALSE(grass.CastShadows);
			CHECK(grass.ReceiveShadows);
			CHECK(grass.Distance == MeshDrawDistance{ .CullDistance = 140.0f, .LodBias = 0.5f, .ShadowLodOffset = 3, .FadeWidth = 0.25f });
			CHECK(meadow.Layers[1] == FoliageLayerItem{});
		}

		// M52's merge over M49 (the LayerMask rule, ADR 0060 decision 2;
		// Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 7): a Foliage's item takes its entity's
		// render layer, the nearest RenderLayer on it or an ancestor, Default for an undeclared name, without a list
		// and in a scene that holds no RenderLayer.
		TEST_CASE("RenderExtraction: a Foliage's item takes its entity's render layer")
		{
			Test::SceneTestFixture setup;
			Scene& scene = setup.GetScene();
			const auto addFoliage = [&scene](std::string_view name, Entity parent)
			{
				Entity entity = scene.CreateEntity(std::string(name), parent);
				entity.AddComponent<TerrainComponent>();
				FoliageComponent foliage;
				foliage.Instances = TypedAssetHandle<AssetType::Foliage>(AssetHandle(0xf01));
				entity.AddComponent<FoliageComponent>(foliage);
				return entity;
			};
			const auto extract = [&scene](std::vector<std::string> layers)
			{
				RenderExtractionRequest request{ .Width = 8, .Height = 8 };
				request.RenderLayers = std::move(layers);
				Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				return std::move(*snapshot);
			};
			const auto maskOf = [](const RenderSnapshot& snapshot, const Entity& entity)
			{
				const auto found = std::ranges::find(snapshot.Foliage, entity.GetUUID(), &FoliageItem::Entity);
				REQUIRE(found != snapshot.Foliage.end());
				return found->LayerMask;
			};
			const std::vector<std::string> layers = { "Default", "Minimap" };
			constexpr uint32_t MinimapBit = 1u << 1;
			const Entity plain = addFoliage("Plain", {});
			TransformSystem::Update(scene);
			CHECK(maskOf(extract(layers), plain) == DefaultRenderLayerMask);

			Entity map = scene.CreateEntity("Map");
			map.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			const Entity inherited = addFoliage("Inherited", map);
			Entity own = addFoliage("Own", {});
			own.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Minimap" });
			Entity undeclared = addFoliage("Undeclared", {});
			undeclared.AddComponent<RenderLayerComponent>(RenderLayerComponent{ .Layer = "Radar" });
			TransformSystem::Update(scene);
			const RenderSnapshot layered = extract(layers);
			REQUIRE(layered.Foliage.size() == 4);
			CHECK(maskOf(layered, plain) == DefaultRenderLayerMask);
			CHECK(maskOf(layered, inherited) == MinimapBit);
			CHECK(maskOf(layered, own) == MinimapBit);
			CHECK(maskOf(layered, undeclared) == DefaultRenderLayerMask);
			// Without the project's list every layer is Default.
			CHECK(maskOf(extract({}), inherited) == DefaultRenderLayerMask);
		}
	}

}
