#pragma once

#include "Engine/Asset/FoliageData.h"
#include "Engine/Core/Base.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

// The scatter's cells (M49, Docs/Decisions/0068-m49-scatter.md decision 3F; Architecture §8.3 "Scatter"): pure rules that turn
// one snapshot FoliageItem and its instances (Asset/FoliageData.h, bucketed by the GpuResourceCache's foliage mirror) into
// render static cells (Renderer/RenderStaticSet.h), which the renderer prepares and draws as it does the snapshot's static
// set: so every mesh view, shadow face, mirror, capture, picking and data view draws the scatter with M46's levels, fades and
// static wind keys, its records GPU-resident. A foliage cell is a RenderStaticCell of one layer and one FoliageCellSize
// square of the terrain's local XZ plane: its Key is that local square (the renderer derives its box from its items), its
// items the layer's instances there in the asset's order, each a MeshDrawItem of the layer's mesh, materials, shadows and
// distance at World x Translate(Position) x Rotate x Scale, never skinned, morphed or tinted (neutral parameters), and its
// PickTable names the Foliage's entity for every item, so a static pick id of an instance resolves to the terrain. At M52's
// merge (the LayerMask rule, ADR 0060 decision 2) every item and the cell take the item's LayerMask, the Foliage's render
// layer, so the static path's layer filter leaves the scatter out of a camera whose layers miss it. M59
// (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): every item takes the item's ReceiveDecals. M68
// (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): the item's World is relative to its Cell, so each
// instance's matrix is composed relative to the cell (precise) and its translation then taken absolute in double: the cell's
// Translations hold it, and each item's World is the absolute matrix rounded once, as a static cell's.

namespace Engine {

	// An instance's world matrix under its Foliage's `world`: world x GetFoliageInstanceMatrix(instance) (Asset/FoliageData.h),
	// so an instance draws exactly as a child entity of the Foliage's with that Transform. Pure.
	[[nodiscard]] glm::mat4 ComputeFoliageInstanceWorld(const glm::mat4& world, const FoliageInstance& instance);

	// The cells of `item` over `foliage`'s instances bucketed as `buckets` (GetFoliageCellRanges of the same instances):
	// for each of the item's layers in order that has a Mesh and instances in the asset, one cell per bucket in key order,
	// each with the Version `firstVersion` plus its index among the returned cells. Layers past the asset's, and asset layers
	// past the item's, make none (FOLIAGE_INVALID's case). Pure.
	[[nodiscard]] std::vector<Ref<const RenderStaticCell>> BuildFoliageCells(const FoliageItem& item, const FoliageData& foliage,
		const std::vector<std::vector<FoliageCellRange>>& buckets, uint64_t firstVersion);

}
