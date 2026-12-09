#include "TestsPCH.h"
#include "Engine/Scene/PhysicsComposition.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <variant>
#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3E): the terrain and mesh collider shapes an island's preparation
// builds on a job (PreparePhysicsShapes) and the session's shape cache that takes them (PhysicsMeshShapeCache::Insert). The name
// is the Roadmap's M65 acceptance, verbatim.

namespace Engine {

	namespace {

		constexpr AssetHandle HillHandle{ 0x65a0e0001 };

		// 33 x 33 samples rising along +X.
		Ref<HeightfieldData> MakeHill(uint16_t step)
		{
			Ref<HeightfieldData> heightfield = CreateRef<HeightfieldData>(MakeFlatHeightfield(33));
			for (uint32_t z = 0; z < 33; ++z)
			{
				for (uint32_t x = 0; x < 33; ++x)
					heightfield->Heights[x + 33 * z] = static_cast<uint16_t>(x * step);
			}
			return heightfield;
		}

		// The island: a terrain of the hill, scaled, and a rock with a non-convex mesh collider of the built-in cube, read as a
		// placement reads it.
		Ref<const SubSceneDocument> MakeIsland(const TypeRegistry& registry)
		{
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0x65a0e);
			const Scope<Scene> island = Scene::Create({ .Name = "Island", .Seed = 0, .Registry = &registry, .IdGenerator = &ids, .Runtime = false });
			const Entity ground = island->CreateEntity("Ground");
			ground.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(2.0f, 1.0f, 2.0f);
			});
			TerrainComponent terrain;
			terrain.Heightfield.SetHandle(HillHandle);
			terrain.Size = glm::vec2(32.0f, 32.0f);
			terrain.HeightScale = 8.0f;
			ground.AddComponent<TerrainComponent>(terrain);
			ground.AddComponent<TerrainColliderComponent>();
			const Entity rock = island->CreateEntity("Rock");
			rock.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.0f, 2.0f, 0.0f);
				transform.Scale = glm::vec3(1.5f);
			});
			MeshColliderComponent collider;
			collider.Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			rock.AddComponent<MeshColliderComponent>(collider);
			Result<Json> document = SceneSerializer::ToJson(*island);
			REQUIRE(document.has_value());
			LoadReport report;
			Result<Ref<const SubSceneDocument>> read = ReadSubSceneDocument(registry, *document, nullptr, "Assets/Scenes/Island.scene", report);
			REQUIRE_MESSAGE(read.has_value(), (read ? "" : read.error().ToString()));
			return *read;
		}

		// The shape each body of `scene` takes from `cache` (its one collider's shared shape), by owner name.
		std::map<std::string, Ref<const PhysicsShape>> DescribeShapes(const Scene& scene, AssetManager& assets, PhysicsMeshShapeCache* cache)
		{
			std::map<std::string, Ref<const PhysicsShape>> shapes;
			for (const PhysicsBodyPlan& plan : ComposePhysicsBodies(scene, PhysicsLayerTable()).Bodies)
			{
				Result<BodyShapeDescription> description = DescribePhysicsBodyShape(scene, plan, &assets, cache);
				REQUIRE_MESSAGE(description.has_value(), (description ? "" : description.error().ToString()));
				REQUIRE(description->Colliders.size() == 1);
				const SharedShapeGeometry* shared = std::get_if<SharedShapeGeometry>(&description->Colliders.front().Geometry);
				REQUIRE(shared != nullptr);
				shapes.emplace(scene.FindEntityByID(plan.Owner).GetName(), shared->Shape);
			}
			return shapes;
		}

	}

	TEST_SUITE("Scene")
	{
		// Decision 3E: shapes built on a job from the island's document at the anchor's world matrix take the cache's keys a
		// placed island's bodies look up, so they are the shapes those bodies use, alike in their bounds to the ones the main
		// thread builds; an anchor moved to another scale, or an asset reloaded since, makes the main thread build again.
		TEST_CASE("PhysicsSystem: prepared terrain and mesh shapes equal those the main thread builds, and a changed scale or version builds again")
		{
			Test::SceneTestFixture fixture(1, true);
			Test::InMemoryAssetManager assets;
			assets.Publish(HillHandle, MakeHill(900), "Assets/Terrain/Hill.heightfield");
			const Ref<const SubSceneDocument> island = MakeIsland(fixture.GetRegistry());
			Scene& scene = fixture.GetScene();
			const Entity anchor = scene.CreateEntity("Landfall");
			anchor.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(50.0f, 0.0f, -20.0f);
			});
			anchor.AddComponent<SubSceneComponent>();
			TransformSystem::Update(scene);

			// The preparation, as a job builds it: the loaded assets by handle, the anchor's world matrix now.
			std::map<AssetHandle, AssetRef<Asset>> loaded;
			loaded.emplace(HillHandle, *assets.Load(HillHandle));
			loaded.emplace(BuiltinAssetHandles::CubeMesh, *assets.Load(BuiltinAssetHandles::CubeMesh));
			const std::vector<PreparedPhysicsShape> prepared =
				PreparePhysicsShapes(fixture.GetRegistry(), *island->Validated, TransformSystem::ComputeWorldMatrix(anchor), glm::bvec3(false), loaded);
			REQUIRE(prepared.size() == 2);

			LoadReport report;
			REQUIRE(PlaceSubScene(scene, anchor, *island, {}, report).has_value());
			TransformSystem::Update(scene);

			// The cache takes both and the placed bodies use them; a cache that builds them itself gives equal bounds.
			PhysicsMeshShapeCache cache;
			CHECK(cache.Insert(assets, prepared) == 2);
			const std::map<std::string, Ref<const PhysicsShape>> used = DescribeShapes(scene, assets, &cache);
			CHECK(cache.GetSize() == 2);
			REQUIRE(used.size() == 2);
			for (const PreparedPhysicsShape& shape : prepared)
			{
				const std::string owner = shape.Key.Type == PhysicsColliderType::Terrain ? "Ground" : "Rock";
				CAPTURE(owner);
				CHECK(used.at(owner).get() == shape.Shape.get());
			}
			PhysicsMeshShapeCache built;
			const std::map<std::string, Ref<const PhysicsShape>> main = DescribeShapes(scene, assets, &built);
			for (const auto& [owner, shape] : main)
			{
				CAPTURE(owner);
				CHECK(shape.get() != used.at(owner).get());
				const Aabb mainBounds = shape->GetLocalBounds();
				const Aabb preparedBounds = used.at(owner)->GetLocalBounds();
				CHECK(mainBounds.Min == preparedBounds.Min);
				CHECK(mainBounds.Max == preparedBounds.Max);
			}

			// A scale the preparation did not see: the terrain and the rock miss, and the main thread builds both again.
			anchor.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(1.25f);
			});
			TransformSystem::Update(scene);
			const std::map<std::string, Ref<const PhysicsShape>> rescaled = DescribeShapes(scene, assets, &cache);
			CHECK(cache.GetSize() == 4);
			CHECK(rescaled.at("Ground").get() != used.at("Ground").get());
			CHECK(rescaled.at("Rock").get() != used.at("Rock").get());

			// A heightfield reloaded since the job read it: the prepared terrain is passed by, the rock is taken.
			anchor.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(1.0f);
			});
			TransformSystem::Update(scene);
			assets.Publish(HillHandle, MakeHill(800), "Assets/Terrain/Hill.heightfield");
			PhysicsMeshShapeCache reloaded;
			CHECK(reloaded.Insert(assets, prepared) == 1);
			const std::map<std::string, Ref<const PhysicsShape>> rebuilt = DescribeShapes(scene, assets, &reloaded);
			CHECK(rebuilt.at("Ground").get() != used.at("Ground").get());
			CHECK(rebuilt.at("Rock").get() == used.at("Rock").get());
			CHECK(reloaded.GetSize() == 2);
		}
	}

}
