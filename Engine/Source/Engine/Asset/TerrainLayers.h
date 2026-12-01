#pragma once

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Base.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// A terrain's cell layers (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H; Architecture §9.2): the one rule
// by which the physics (a TerrainCollider's height field materials, PhysicsShape.h's CellLayers), Physics.GetSurface with a
// point and Terrain:SampleLayer name the terrain layer of a heightfield cell. In Asset, beside TerrainGeometry.h, because
// Scene and Scripting both read it and neither includes the other's terrain code (§3). Pure: integer operations only, so
// every configuration agrees.
//   - The splat maps: map m (SplatMap, then SplatMap2) weighs layers 4m to 4m + 3 by its red, green, blue and alpha bytes,
//     as the terrain's shader does. Only a raw map counts: an RGBA8Unorm TextureData's level 0 (a data texture, Usage Linear
//     and Compression None, TerrainComponent.h), the bytes terrain.edit paints; a map in another format gives the terrain no
//     cell layers (the collider's surface everywhere, TERRAIN_SPLAT_NOT_RAW's case).
//   - A cell's texel: cell c of `cells` along an axis takes the texel ((2c + 1) W) / (2 cells) of a map W texels along it
//     (integer division), the texel under the cell's centre; rows run along the terrain's +Z from row 0, as the paint's.
//   - A cell's layer: the largest of the eight weights at its texels, the layers at or past the terrain's layer count
//     weighing nothing, ties and an all-zero texel to the lower layer. A terrain without a SplatMap (map 0 absent) is layer 0
//     everywhere, as it draws its first layer alone; a missing SplatMap2 weighs layers 4 to 7 nothing.

namespace Engine {

	// The most splat maps a terrain has, and the layers each weighs.
	inline constexpr uint32_t MaxTerrainSplatMaps = 2;
	inline constexpr uint32_t TerrainLayersPerSplatMap = 4;

	// One splat map's raw texels: Width x Height RGBA8 texels, row 0 first. Empty Texels: the map is absent.
	struct TerrainSplatTexels
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		std::span<const std::byte> Texels{}; // Width * Height * 4 bytes, or empty
	};

	// The splat maps of a terrain as the rule reads them: absent maps empty, and Raw false when a present map is not raw.
	struct TerrainSplatMaps
	{
		std::array<TerrainSplatTexels, MaxTerrainSplatMaps> Maps{};
		bool Raw = true;
	};

	// The texels of `texture` (null: absent) as one map of TerrainSplatMaps, whose Raw it clears for a texture that is not
	// RGBA8Unorm with a level 0 of Width * Height * 4 bytes. The span views the texture's Pixels, which must outlive it.
	void AddTerrainSplatMap(TerrainSplatMaps& maps, uint32_t index, const TextureData* texture);

	// The layer of cell (x, z) of a heightfield of `cells` cells a side (both below it, asserted) for a terrain of
	// `layerCount` layers, by the file comment's rule; asserts `maps.Raw`.
	[[nodiscard]] uint32_t GetTerrainCellLayer(const TerrainSplatMaps& maps, uint32_t layerCount, uint32_t cells, uint32_t x, uint32_t z);

	// The layer of the cell under the local point `localXZ` of a terrain of `extent` (FindTerrainSurfaceCell's cell); nullopt
	// where FindTerrainSurfaceCell is (outside, an invalid heightfield, a hole triangle) or when `maps.Raw` is false. Pure.
	[[nodiscard]] std::optional<uint32_t> SampleTerrainLayer(const HeightfieldData& heightfield, const TerrainExtent& extent, glm::vec2 localXZ,
		const TerrainSplatMaps& maps, uint32_t layerCount);

	// Every cell's layer, row-major ((cells)^2 entries, cell (x, z) at x + cells * z), for a heightfield of `resolution`
	// samples a side (cells = resolution - 1); empty when `maps.Raw` is false.
	[[nodiscard]] std::vector<uint8_t> ComputeTerrainCellLayers(const TerrainSplatMaps& maps, uint32_t layerCount, uint32_t resolution);

}
