#include "TestsPCH.h"
#include "Support/TerrainTestData.h"

#include <cstddef>

namespace Engine {

	namespace Test {

		Ref<TextureData> MakeSplatTexture(uint32_t width, uint32_t height, const std::function<SplatTexel(uint32_t, uint32_t)>& texel)
		{
			Ref<TextureData> texture = CreateRef<TextureData>();
			texture->Format = TextureFormat::RGBA8Unorm;
			texture->Width = width;
			texture->Height = height;
			const uint64_t size = static_cast<uint64_t>(width) * height * 4;
			texture->Mips = { TextureMip{ .Width = width, .Height = height, .Offset = 0, .Size = size } };
			texture->Pixels.resize(static_cast<size_t>(size));
			for (uint32_t y = 0; y < height; ++y)
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					const SplatTexel value = texel(x, y);
					const size_t offset = (x + static_cast<size_t>(width) * y) * 4;
					for (size_t channel = 0; channel < 4; ++channel)
						texture->Pixels[offset + channel] = static_cast<std::byte>(value[channel]);
				}
			}
			return texture;
		}

	}

}
