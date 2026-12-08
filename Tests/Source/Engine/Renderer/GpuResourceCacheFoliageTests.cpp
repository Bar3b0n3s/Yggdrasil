#include "TestsPCH.h"

#include "Engine/Renderer/GpuResourceCache.h"

#include "Engine/Asset/AssetDiagnostic.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/InMemoryAssetManager.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <vector>

// The foliage mirror (M49, Docs/Decisions/0068-m49-scatter.md decisions 3F and 3L; GpuResourceCache::GetFoliage and
// GetFoliageCells), beside GpuResourceCacheTests.cpp's heightfield mirror, whose rules it follows: one mirror per version,
// each failure reported once per version, released by CollectStale, ReleaseGpuObjects and TrimUnused; and each item's cells
// built once per (version, World bits, layers) and shared.

namespace Engine {

	namespace {

		FoliageData MakeInstances()
		{
			FoliageData foliage;
			foliage.Layers.resize(2);
			for (int index = 0; index < 3; ++index)
			{
				FoliageInstance instance;
				instance.Position = glm::vec3(10.0f + 30.0f * static_cast<float>(index), 0.0f, 5.0f);
				foliage.Layers[0].push_back(instance);
			}
			FoliageInstance other;
			other.Position = glm::vec3(1.0f, 0.0f, 70.0f);
			foliage.Layers[1].push_back(other);
			CanonicalizeFoliageData(foliage);
			return foliage;
		}

		FoliageItem MakeItem(AssetHandle instances, const glm::mat4& world)
		{
			FoliageItem item{ .Entity = UUID(7), .Instances = instances, .World = world, .Layers = {} };
			item.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::CubeMesh, .Materials = {}, .CastShadows = true, .ReceiveShadows = true, .Distance = {} });
			item.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::SphereMesh, .Materials = {}, .CastShadows = true, .ReceiveShadows = true, .Distance = {} });
			return item;
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("GpuResourceCache: a foliage mirror buckets its instances by cell per version, and a null or unloadable one has none"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			const AssetHandle handle(0x9601);
			const FoliageData instances = MakeInstances();
			assets.Publish(handle, CreateRef<FoliageData>(instances));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				CHECK(cache.GetFoliage(AssetHandle()) == nullptr);
				const GpuFoliage* mirror = cache.GetFoliage(handle);
				REQUIRE(mirror != nullptr);
				REQUIRE(mirror->Data != nullptr);
				CHECK(mirror->Cells == GetFoliageCellRanges(instances));
				CHECK(mirror->Version == assets.GetVersion(handle));
				CHECK(cache.GetFoliage(handle) == mirror);
				CHECK(cache.GetStats().FoliageCount == 1);

				// An item's cells are built once per (version, World bits, layers): the same item again gets the same cell objects,
				// another World other ones; a build no call asked for since the previous collection goes.
				const FoliageItem item = MakeItem(handle, glm::mat4(1.0f));
				const std::vector<Ref<const RenderStaticCell>>* cells = cache.GetFoliageCells(item);
				REQUIRE(cells != nullptr);
				REQUIRE(cells->size() == 4); // layer 0's three cells, layer 1's one
				const std::vector<Ref<const RenderStaticCell>> built = *cells;
				CHECK(*cache.GetFoliageCells(item) == built);
				const FoliageItem moved = MakeItem(handle, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
				const std::vector<Ref<const RenderStaticCell>> movedCells = *cache.GetFoliageCells(moved);
				CHECK(movedCells.size() == 4);
				CHECK(movedCells.front() != built.front());
				// Another entity's Foliage at the same World with the same layers (a terrain duplicated in place) gets cells of its
				// own, which name it (the W49.2 CPU review's finding 1).
				FoliageItem copy = item;
				copy.Entity = UUID(0x77);
				const std::vector<Ref<const RenderStaticCell>> copyCells = *cache.GetFoliageCells(copy);
				REQUIRE(copyCells.size() == 4);
				CHECK(copyCells.front() != built.front());
				for (const Ref<const RenderStaticCell>& cell : copyCells)
				{
					CHECK(std::ranges::all_of(cell->PickTable, [](const UUID entity)
					{
						return entity == UUID(0x77);
					}));
					CHECK(std::ranges::all_of(cell->Items, [](const MeshDrawItem& drawn)
					{
						return drawn.Entity == UUID(0x77);
					}));
				}
				CHECK(std::ranges::all_of(built.front()->PickTable, [&item](const UUID entity)
				{
					return entity == item.Entity;
				}));
				cache.CollectStale();
				static_cast<void>(cache.GetFoliageCells(item));
				cache.CollectStale();
				CHECK(*cache.GetFoliageCells(item) == built);
				CHECK(cache.GetFoliageCells(moved)->front() != movedCells.front());

				// A new version is a new mirror, with new cells; the replaced one is stale.
				FoliageData fewer = instances;
				fewer.Layers[1].clear();
				CanonicalizeFoliageData(fewer);
				assets.Publish(handle, CreateRef<FoliageData>(fewer));
				const GpuFoliage* replaced = cache.GetFoliage(handle);
				REQUIRE(replaced != nullptr);
				CHECK(replaced->Cells == GetFoliageCellRanges(fewer));
				CHECK(cache.GetStats().FoliageCount == 2);
				CHECK(cache.GetFoliageCells(item)->size() == 3);
				cache.CollectStale();
				CHECK(cache.GetStats().FoliageCount == 1);

				// An unknown handle and an asset of another type: no mirror and no cells, each reported once.
				{
					Test::ExpectLog missing(LogLevel::Error, "ASSET_MISSING");
					CHECK(cache.GetFoliage(AssetHandle(0x9699)) == nullptr);
					CHECK(cache.GetFoliageCells(MakeItem(AssetHandle(0x9699), glm::mat4(1.0f))) == nullptr);
					CHECK(missing.GetMatchCount() == 1);
				}
				CHECK(std::ranges::count_if(assets.GetDiagnostics(), [](const AssetDiagnostic& diagnostic)
				{
					return diagnostic.Code == AssetMissingCode && diagnostic.Asset == AssetHandle(0x9699);
				}) == 1);
				{
					Test::ExpectLog mismatch(LogLevel::Error, "ASSET_TYPE_MISMATCH");
					CHECK(cache.GetFoliage(BuiltinAssetHandles::CubeMesh) == nullptr);
					CHECK(cache.GetFoliage(BuiltinAssetHandles::CubeMesh) == nullptr);
					CHECK(mismatch.GetMatchCount() == 1);
				}

				// Unused mirrors go at a scene unload's collection; the recreation protocol's Release drops every one, and the next
				// GetFoliage loads it again; TrimUnused drops one whose asset was unloaded.
				CHECK(cache.GetFoliage(handle) != nullptr);
				cache.CollectStale(true);
				cache.CollectStale(true);
				CHECK(cache.GetStats().FoliageCount == 0);
				CHECK(cache.GetFoliage(handle) != nullptr);
				cache.ReleaseGpuObjects();
				CHECK(cache.GetStats().FoliageCount == 0);
				CHECK(cache.GetFoliage(handle) != nullptr);
				CHECK(cache.GetStats().FoliageCount == 1);
				assets.Remove(handle);
				cache.TrimUnused();
				CHECK(cache.GetStats().FoliageCount == 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D; the lead's ledger amendment 48883751): the cells' key
		// holds the item's ReceiveDecals, so a Foliage tagged NoDecals after its first draw gets cells whose items take no decal,
		// and untagged again its first build.
		TEST_CASE("GpuResourceCache: a Foliage tagged NoDecals after its first draw rebuilds its cells without decals" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::InMemoryAssetManager assets;
			const AssetHandle handle(0x9602);
			assets.Publish(handle, CreateRef<FoliageData>(MakeInstances()));
			{
				GpuResourceCache cache(gpu.GetDevice(), assets);
				FoliageItem item = MakeItem(handle, glm::mat4(1.0f));
				const std::vector<Ref<const RenderStaticCell>> receiving = *cache.GetFoliageCells(item);
				REQUIRE_FALSE(receiving.empty());
				CHECK(receiving.front()->Items.front().ReceiveDecals);
				item.ReceiveDecals = false;
				const std::vector<Ref<const RenderStaticCell>> tagged = *cache.GetFoliageCells(item);
				REQUIRE(tagged.size() == receiving.size());
				CHECK(tagged.front() != receiving.front());
				for (const Ref<const RenderStaticCell>& cell : tagged)
				{
					CHECK(std::ranges::none_of(cell->Items, [](const MeshDrawItem& drawn)
					{
						return drawn.ReceiveDecals;
					}));
				}
				item.ReceiveDecals = true;
				CHECK(*cache.GetFoliageCells(item) == receiving);
			}
			gpu.GetDevice().RunGarbageCollection();
		}
	}

}
