#include "EnginePCH.h"
#include "Engine/Renderer/RenderFoliage.h"

#include <algorithm>
#include <utility>

// The scatter's cells (RenderFoliage.h; Docs/Decisions/0068-m49-scatter.md decision 3F).

namespace Engine {

	// The asset's cells are the render static set's: an instance's cell is the square its static item would fall in, were the
	// terrain at the origin unscaled.
	static_assert(FoliageCellSize == StaticCellSize, "a foliage cell is a render static cell");

	glm::mat4 ComputeFoliageInstanceWorld(const glm::mat4& world, const FoliageInstance& instance)
	{
		return world * GetFoliageInstanceMatrix(instance);
	}

	std::vector<Ref<const RenderStaticCell>> BuildFoliageCells(const FoliageItem& item, const FoliageData& foliage,
		const std::vector<std::vector<FoliageCellRange>>& buckets, uint64_t firstVersion)
	{
		std::vector<Ref<const RenderStaticCell>> cells;
		const size_t layers = std::min({ item.Layers.size(), foliage.Layers.size(), buckets.size() });
		for (size_t layerIndex = 0; layerIndex < layers; ++layerIndex)
		{
			const FoliageLayerItem& layer = item.Layers[layerIndex];
			if (!layer.Mesh.IsValid())
				continue;
			const std::vector<FoliageInstance>& instances = foliage.Layers[layerIndex];
			for (const FoliageCellRange& range : buckets[layerIndex])
			{
				Ref<RenderStaticCell> cell = CreateRef<RenderStaticCell>();
				cell->Key = range.Key;
				cell->Version = firstVersion + cells.size();
				cell->LayerMask = item.LayerMask; // M52's merge: the OR of its items' masks, every one the Foliage's
				cell->Items.reserve(range.Count);
				cell->Translations.reserve(range.Count); // M68
				cell->PickTable.assign(range.Count, item.Entity);
				const glm::dvec3 cellOrigin = glm::dvec3(item.Cell) * static_cast<double>(StaticCellSize);
				for (uint32_t index = range.First; index < range.First + range.Count && index < instances.size(); ++index)
				{
					MeshDrawItem draw;
					// M68 (decision 3C): composed relative to the item's cell, its translation taken absolute in double.
					draw.World = ComputeFoliageInstanceWorld(item.World, instances[index]);
					const glm::dvec3 translation = cellOrigin + glm::dvec3(glm::vec3(draw.World[3]));
					draw.World[3] = glm::vec4(glm::vec3(translation), 1.0f);
					cell->Translations.push_back(translation);
					draw.Mesh = layer.Mesh;
					draw.Materials = layer.Materials;
					draw.CastShadows = layer.CastShadows;
					draw.ReceiveShadows = layer.ReceiveShadows;
					draw.Entity = item.Entity;
					draw.Distance = layer.Distance;
					draw.LayerMask = item.LayerMask;
					draw.ReceiveDecals = item.ReceiveDecals; // M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D)
					cell->Items.push_back(std::move(draw));
				}
				cell->PickTable.resize(cell->Items.size(), item.Entity);
				cells.push_back(std::move(cell));
			}
		}
		return cells;
	}

}
