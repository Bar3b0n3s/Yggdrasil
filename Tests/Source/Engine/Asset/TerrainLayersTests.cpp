#include "TestsPCH.h"

#include "Engine/Asset/TerrainLayers.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Buffer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// A terrain's cell layers (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): the rule the physics, the queries
// and the scripts share to name a heightfield cell's terrain layer from its splat maps.

namespace Engine {

	namespace {

		// A raw W x H RGBA8 splat map, every texel `texel`.
		TextureData MakeSplat(uint32_t width, uint32_t height, std::array<uint8_t, 4> texel)
		{
			TextureData texture;
			texture.Format = TextureFormat::RGBA8Unorm;
			texture.Width = width;
			texture.Height = height;
			const uint64_t size = static_cast<uint64_t>(width) * height * 4;
			texture.Mips = { TextureMip{ .Width = width, .Height = height, .Offset = 0, .Size = size } };
			texture.Pixels.resize(static_cast<size_t>(size));
			for (size_t offset = 0; offset < texture.Pixels.size(); offset += 4)
			{
				for (size_t channel = 0; channel < 4; ++channel)
					texture.Pixels[offset + channel] = static_cast<std::byte>(texel[channel]);
			}
			return texture;
		}

		void SetTexel(TextureData& texture, uint32_t x, uint32_t y, std::array<uint8_t, 4> texel)
		{
			const size_t offset = (x + static_cast<size_t>(texture.Width) * y) * 4;
			for (size_t channel = 0; channel < 4; ++channel)
				texture.Pixels[offset + channel] = static_cast<std::byte>(texel[channel]);
		}

	}

	TEST_SUITE("Asset")
	{
		// Decision 3H: a cell's layer is the largest of the eight weights at the texel under its centre (texel ((2c + 1) W) /
		// (2 cells) along each axis), the layers at or past the terrain's count weighing nothing, ties and an all-zero texel to
		// the lower layer; no first map is layer 0 everywhere, and a map that is not raw RGBA8Unorm gives no layers.
		TEST_CASE("TerrainLayers: a cell's layer is its splat texel's largest weight, ties to the lower layer")
		{
			// Four cells a side over 8 x 8 texels: cell c takes texel (2c + 1) * 8 / 8 = 2c + 1.
			TextureData first = MakeSplat(8, 8, { 255, 0, 0, 0 });
			TextureData second = MakeSplat(8, 8, { 0, 0, 0, 0 });
			SetTexel(first, 1, 3, { 50, 200, 5, 0 });   // cell (0, 1): green, layer 1
			SetTexel(first, 3, 1, { 100, 100, 55, 0 }); // cell (1, 0): red and green tie: layer 0
			SetTexel(first, 5, 5, { 40, 0, 0, 0 });     // cell (2, 2): layer 0, unless the second map outweighs it
			SetTexel(second, 5, 5, { 0, 0, 215, 0 });   // ... its blue, layer 6
			SetTexel(first, 7, 7, { 0, 0, 0, 0 });      // cell (3, 3): every weight 0: layer 0
			SetTexel(first, 7, 1, { 0, 0, 0, 120 });    // cell (3, 0): alpha, layer 3
			SetTexel(second, 7, 1, { 120, 0, 0, 0 });   // ... tied by layer 4: the lower, 3
			SetTexel(first, 1, 7, { 10, 0, 0, 0 });     // cell (0, 3): layer 7 outweighs layer 0 ...
			SetTexel(second, 1, 7, { 0, 0, 0, 245 });

			TerrainSplatMaps maps;
			AddTerrainSplatMap(maps, 0, &first);
			AddTerrainSplatMap(maps, 1, &second);
			REQUIRE(maps.Raw);
			CHECK(GetTerrainCellLayer(maps, 8, 4, 0, 0) == 0);
			CHECK(GetTerrainCellLayer(maps, 8, 4, 0, 1) == 1);
			CHECK(GetTerrainCellLayer(maps, 8, 4, 1, 0) == 0);
			CHECK(GetTerrainCellLayer(maps, 8, 4, 2, 2) == 6);
			CHECK(GetTerrainCellLayer(maps, 8, 4, 3, 3) == 0);
			CHECK(GetTerrainCellLayer(maps, 8, 4, 3, 0) == 3);
			CHECK(GetTerrainCellLayer(maps, 8, 4, 0, 3) == 7);
			// ... but a terrain of seven layers weighs layer 7 nothing, and one of two layers weighs only red and green.
			CHECK(GetTerrainCellLayer(maps, 7, 4, 0, 3) == 0);
			CHECK(GetTerrainCellLayer(maps, 2, 4, 2, 2) == 0);
			CHECK(GetTerrainCellLayer(maps, 2, 4, 3, 0) == 0);

			// Every cell, row-major: a 5 x 5 heightfield has 4 x 4 cells.
			const std::vector<uint8_t> layers = ComputeTerrainCellLayers(maps, 8, 5);
			REQUIRE(layers.size() == 16);
			CHECK(layers[0 + 4 * 1] == 1);
			CHECK(layers[2 + 4 * 2] == 6);
			CHECK(layers[0 + 4 * 3] == 7);

			// A map of another size takes its own texel under each cell's centre: one texel a cell of a 4 x 4 map.
			TextureData coarse = MakeSplat(4, 4, { 0, 255, 0, 0 });
			SetTexel(coarse, 2, 1, { 0, 0, 255, 0 });
			TerrainSplatMaps coarseMaps;
			AddTerrainSplatMap(coarseMaps, 0, &coarse);
			CHECK(GetTerrainCellLayer(coarseMaps, 4, 4, 2, 1) == 2);
			CHECK(GetTerrainCellLayer(coarseMaps, 4, 4, 1, 2) == 1);

			// Without a first map, layer 0 everywhere, whatever the second weighs.
			TerrainSplatMaps secondOnly;
			AddTerrainSplatMap(secondOnly, 1, &second);
			CHECK(GetTerrainCellLayer(secondOnly, 8, 4, 2, 2) == 0);

			// An sRGB or block-compressed map is not raw: no cell layers.
			TextureData colour = first;
			colour.Format = TextureFormat::RGBA8Srgb;
			TerrainSplatMaps notRaw;
			AddTerrainSplatMap(notRaw, 0, &colour);
			CHECK_FALSE(notRaw.Raw);
			CHECK(ComputeTerrainCellLayers(notRaw, 8, 5).empty());

			// SampleTerrainLayer: the cell under a local point, nil over a hole and outside.
			HeightfieldData heightfield = MakeFlatHeightfield(5);
			const TerrainExtent extent{ .Size = glm::vec2(8.0f), .HeightScale = 1.0f };
			CHECK(SampleTerrainLayer(heightfield, extent, glm::vec2(1.0f, 3.0f), maps, 8) == std::optional<uint32_t>(1));
			CHECK(SampleTerrainLayer(heightfield, extent, glm::vec2(5.0f, 5.0f), maps, 8) == std::optional<uint32_t>(6));
			CHECK_FALSE(SampleTerrainLayer(heightfield, extent, glm::vec2(9.0f, 1.0f), maps, 8).has_value());
			CHECK_FALSE(SampleTerrainLayer(heightfield, extent, glm::vec2(1.0f, 3.0f), notRaw, 8).has_value());
			heightfield.Holes.assign(25, 0);
			heightfield.Holes[0 + 5 * 1] = 1;
			CHECK_FALSE(SampleTerrainLayer(heightfield, extent, glm::vec2(1.0f, 3.0f), maps, 8).has_value());
		}
	}

}
