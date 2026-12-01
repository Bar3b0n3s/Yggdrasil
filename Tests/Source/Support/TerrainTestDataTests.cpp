#include "TestsPCH.h"
#include "Support/TerrainTestData.h"

#include <cstddef>

namespace Engine {

	TEST_SUITE("Support")
	{
		TEST_CASE("TerrainTestData: a splat texture is one raw RGBA8 level whose texels are the rule's")
		{
			const Ref<TextureData> texture = Test::MakeSplatTexture(3, 2, [](uint32_t x, uint32_t y)
			{
				return Test::SplatTexel{ static_cast<uint8_t>(x), static_cast<uint8_t>(y), 7, 255 };
			});
			CHECK(texture->Format == TextureFormat::RGBA8Unorm);
			REQUIRE(texture->Mips.size() == 1);
			CHECK(texture->Mips[0].Size == 3 * 2 * 4);
			CHECK(ValidateTextureData(*texture).has_value());
			const std::span<const std::byte> pixels = GetMipPixels(*texture, 0);
			REQUIRE(pixels.size() == 24);
			// Texel (2, 1): x 2, y 1.
			CHECK(pixels[(2 + 3 * 1) * 4 + 0] == std::byte{ 2 });
			CHECK(pixels[(2 + 3 * 1) * 4 + 1] == std::byte{ 1 });
			CHECK(pixels[(2 + 3 * 1) * 4 + 2] == std::byte{ 7 });
			CHECK(pixels[(2 + 3 * 1) * 4 + 3] == std::byte{ 255 });
		}
	}

}
