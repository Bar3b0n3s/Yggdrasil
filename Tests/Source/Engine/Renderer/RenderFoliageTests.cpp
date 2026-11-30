#include "TestsPCH.h"

#include "Engine/Renderer/RenderFoliage.h"

#include "Engine/Asset/FoliageData.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// The scatter's cells (M49, Docs/Decisions/0068-m49-scatter.md decision 3F): a Foliage item and its instances as render static
// cells, one per layer and 32 m square, in key order, each instance at the Foliage's world matrix times its own placement.

namespace Engine {

	namespace {

		FoliageInstance MakeInstance(float x, float y, float z, double turn, float scale)
		{
			const double half = turn * 3.141592653589793;
			FoliageInstance instance;
			instance.Position = glm::vec3(x, y, z);
			instance.Rotation = EncodeFoliageRotation(glm::dquat(std::cos(half), 0.0, std::sin(half), 0.0));
			instance.Scale = scale;
			return instance;
		}

		bool SameBits(const glm::mat4& left, const glm::mat4& right)
		{
			return std::memcmp(&left, &right, sizeof(glm::mat4)) == 0;
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("RenderFoliage: a Foliage's instances form one cell per layer and 32 m square, in key order, at its world matrix")
		{
			FoliageData foliage;
			foliage.Layers.resize(3);
			// Layer 0 across three cells (one of them at negative X), layer 1 in one, layer 2 (no mesh in the item) in one.
			foliage.Layers[0] = { MakeInstance(1.0f, 0.5f, 2.0f, 0.1, 1.0f), MakeInstance(40.0f, 0.0f, 3.0f, 0.3, 1.5f), MakeInstance(5.0f, 1.0f, 3.0f, 0.0, 0.8f),
				MakeInstance(-2.0f, 0.0f, 70.0f, 0.7, 1.2f) };
			foliage.Layers[1] = { MakeInstance(10.0f, 2.0f, 10.0f, 0.5, 2.0f) };
			foliage.Layers[2] = { MakeInstance(12.0f, 2.0f, 12.0f, 0.5, 1.0f) };
			CanonicalizeFoliageData(foliage);
			const std::vector<std::vector<FoliageCellRange>> ranges = GetFoliageCellRanges(foliage);
			REQUIRE(ranges.size() == 3);
			CHECK(ranges[0].size() == 3);

			const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(100.0f, 5.0f, -40.0f)) * glm::rotate(glm::mat4(1.0f), 0.4f, glm::vec3(0.0f, 1.0f, 0.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, 1.0f, 2.0f));
			FoliageItem item{ .Entity = UUID(77), .Instances = AssetHandle(5), .World = world, .Layers = {} };
			item.Layers.resize(3);
			item.Layers[0] = FoliageLayerItem{ .Mesh = AssetHandle(11), .Materials = { AssetHandle(21) }, .CastShadows = false, .ReceiveShadows = true, .Distance = MeshDrawDistance{ .CullDistance = 140.0f, .LodBias = 1.5f, .ShadowLodOffset = 2, .FadeWidth = 0.2f } };
			item.Layers[1] = FoliageLayerItem{ .Mesh = AssetHandle(12), .Materials = {}, .CastShadows = true, .ReceiveShadows = false, .Distance = {} };
			const std::vector<Ref<const RenderStaticCell>> cells = BuildFoliageCells(item, foliage, ranges, 100);

			// Layer 0's three cells in key order (x, then z): (-1, 2), (0, 0), (1, 0); then layer 1's (0, 0); layer 2 none.
			REQUIRE(cells.size() == 4);
			CHECK(cells[0]->Key == glm::ivec2(-1, 2));
			CHECK(cells[1]->Key == glm::ivec2(0, 0));
			CHECK(cells[2]->Key == glm::ivec2(1, 0));
			CHECK(cells[3]->Key == glm::ivec2(0, 0));
			for (size_t index = 0; index < cells.size(); ++index)
			{
				CHECK(cells[index]->Version == 100 + index);
				CHECK(cells[index]->PickTable == std::vector<UUID>(cells[index]->Items.size(), UUID(77)));
				CHECK_FALSE(cells[index]->Dissolving);
			}
			REQUIRE(cells[1]->Items.size() == 2);
			REQUIRE(cells[3]->Items.size() == 1);
			const MeshDrawItem& first = cells[1]->Items[0];
			CHECK(first.Mesh == AssetHandle(11));
			CHECK(first.Materials == std::vector<AssetHandle>{ AssetHandle(21) });
			CHECK_FALSE(first.CastShadows);
			CHECK(first.ReceiveShadows);
			CHECK(first.Entity == UUID(77));
			CHECK(first.PickId == 0u);
			CHECK_FALSE(first.PreviousWorld.has_value());
			CHECK(first.Distance == item.Layers[0].Distance);
			CHECK(cells[3]->Items[0].Mesh == AssetHandle(12));
			CHECK_FALSE(cells[3]->Items[0].ReceiveShadows);

			// Each instance draws as a child entity of the Foliage's with its Transform would: World x its local matrix, bit for
			// bit.
			for (const Ref<const RenderStaticCell>& cell : cells)
			{
				for (const MeshDrawItem& drawn : cell->Items)
				{
					const glm::vec3 local = glm::vec3(glm::inverse(world) * drawn.World[3]);
					bool found = false;
					for (const std::vector<FoliageInstance>& layer : foliage.Layers)
					{
						for (const FoliageInstance& instance : layer)
						{
							if (glm::length(local - instance.Position) > 1.0e-3f)
								continue;
							const glm::dquat rotation = DecodeFoliageRotation(instance.Rotation);
							TransformComponent transform;
							transform.Translation = instance.Position;
							transform.Rotation = glm::quat(static_cast<float>(rotation.w), static_cast<float>(rotation.x), static_cast<float>(rotation.y),
								static_cast<float>(rotation.z));
							transform.Scale = glm::vec3(instance.Scale);
							found = found || SameBits(drawn.World, world * TransformSystem::ComputeLocalMatrix(transform));
						}
					}
					CHECK(found);
				}
			}

			// A layer the asset lacks, or an asset layer the item lacks, makes nothing.
			FoliageItem shorter = item;
			shorter.Layers.resize(1);
			CHECK(BuildFoliageCells(shorter, foliage, ranges, 1).size() == 3);
			FoliageItem empty = item;
			empty.Layers.clear();
			CHECK(BuildFoliageCells(empty, foliage, ranges, 1).empty());
		}
	}

}
