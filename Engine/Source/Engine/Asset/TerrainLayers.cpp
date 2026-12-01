#include "EnginePCH.h"
#include "Engine/Asset/TerrainLayers.h"

#include "Engine/Core/Assert.h"

#include <algorithm>

// A terrain's cell layers (TerrainLayers.h; Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): integer operations
// only, one fixed order, so the physics, the queries and the scripts name the same layer in every configuration.

namespace Engine {

	namespace Utils {

		// The bytes of one RGBA8 texel.
		constexpr size_t SplatTexelBytes = 4;

		// The texel index along an axis of `size` texels under the centre of cell `cell` of `cells`.
		[[nodiscard]] static uint32_t GetCellTexel(uint32_t cell, uint32_t cells, uint32_t size)
		{
			const uint64_t texel = ((2 * static_cast<uint64_t>(cell) + 1) * size) / (2 * static_cast<uint64_t>(cells));
			return static_cast<uint32_t>(std::min<uint64_t>(texel, size - 1));
		}

	}

	void AddTerrainSplatMap(TerrainSplatMaps& maps, uint32_t index, const TextureData* texture)
	{
		ENGINE_CORE_ASSERT(index < MaxTerrainSplatMaps, "Splat map {} of a terrain of {}", index, MaxTerrainSplatMaps);
		maps.Maps[index] = TerrainSplatTexels{};
		if (texture == nullptr)
			return;
		const size_t expected = static_cast<size_t>(texture->Width) * texture->Height * Utils::SplatTexelBytes;
		if (texture->Format != TextureFormat::RGBA8Unorm || texture->Mips.empty() || texture->Width == 0 || texture->Height == 0)
		{
			maps.Raw = false;
			return;
		}
		const std::span<const std::byte> level = GetMipPixels(*texture, 0);
		if (level.size() != expected)
		{
			maps.Raw = false;
			return;
		}
		maps.Maps[index] = TerrainSplatTexels{ .Width = texture->Width, .Height = texture->Height, .Texels = level };
	}

	uint32_t GetTerrainCellLayer(const TerrainSplatMaps& maps, uint32_t layerCount, uint32_t cells, uint32_t x, uint32_t z)
	{
		ENGINE_CORE_ASSERT(maps.Raw, "GetTerrainCellLayer is given splat maps that are not raw");
		ENGINE_CORE_ASSERT(x < cells && z < cells, "Cell ({}, {}) of {} cells a side", x, z, cells);
		// Without the first map the terrain draws its first layer alone.
		if (maps.Maps[0].Texels.empty())
			return 0;
		uint32_t best = 0;
		uint32_t bestWeight = 0;
		for (uint32_t map = 0; map < MaxTerrainSplatMaps; ++map)
		{
			const TerrainSplatTexels& splat = maps.Maps[map];
			if (splat.Texels.empty())
				continue;
			const uint32_t texelX = Utils::GetCellTexel(x, cells, splat.Width);
			const uint32_t texelY = Utils::GetCellTexel(z, cells, splat.Height);
			const size_t offset = (texelX + static_cast<size_t>(splat.Width) * texelY) * Utils::SplatTexelBytes;
			for (uint32_t channel = 0; channel < TerrainLayersPerSplatMap; ++channel)
			{
				const uint32_t layer = map * TerrainLayersPerSplatMap + channel;
				if (layer >= layerCount)
					break;
				const uint32_t weight = std::to_integer<uint32_t>(splat.Texels[offset + channel]);
				// Strictly larger: a tie keeps the lower layer, and an all-zero texel layer 0.
				if (weight > bestWeight)
				{
					best = layer;
					bestWeight = weight;
				}
			}
		}
		return best;
	}

	std::optional<uint32_t> SampleTerrainLayer(const HeightfieldData& heightfield, const TerrainExtent& extent, glm::vec2 localXZ,
		const TerrainSplatMaps& maps, uint32_t layerCount)
	{
		if (!maps.Raw)
			return std::nullopt;
		const std::optional<glm::uvec2> cell = FindTerrainSurfaceCell(heightfield, extent, localXZ);
		if (!cell.has_value())
			return std::nullopt;
		return GetTerrainCellLayer(maps, layerCount, heightfield.Resolution - 1, cell->x, cell->y);
	}

	std::vector<uint8_t> ComputeTerrainCellLayers(const TerrainSplatMaps& maps, uint32_t layerCount, uint32_t resolution)
	{
		std::vector<uint8_t> layers;
		if (!maps.Raw || resolution < 2)
			return layers;
		const uint32_t cells = resolution - 1;
		layers.reserve(static_cast<size_t>(cells) * cells);
		for (uint32_t z = 0; z < cells; ++z)
		{
			for (uint32_t x = 0; x < cells; ++x)
				layers.push_back(static_cast<uint8_t>(GetTerrainCellLayer(maps, layerCount, cells, x, z)));
		}
		return layers;
	}

}
