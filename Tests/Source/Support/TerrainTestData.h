#pragma once

#include "Engine/Asset/Asset.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Base.h"

#include <array>
#include <cstdint>
#include <functional>

// Terrain test data (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): splat maps as raw data textures, the
// form terrain.edit paints and the cell layers read (Asset/TerrainLayers.h), for the physics, query and script cases of
// terrain layers.

namespace Engine {

	namespace Test {

		// One RGBA8 splat texel: the weights of four terrain layers.
		using SplatTexel = std::array<uint8_t, 4>;

		// A raw RGBA8Unorm `width` x `height` texture of one level whose texel (x, y) (row y from 0, the terrain's +Z rows) is
		// `texel(x, y)`, as a splat map.
		[[nodiscard]] Ref<TextureData> MakeSplatTexture(uint32_t width, uint32_t height, const std::function<SplatTexel(uint32_t, uint32_t)>& texel);

	}

}
