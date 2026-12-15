#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>

namespace Engine {

#endif

	// Shadow caster set 0 b0. Bias.x is the slope factor; Bias.y converts a world texel to reverse depth.
	// Bias.z enables per-fragment near-plane pancaking for directional maps (Shadow.slang); Bias.w is padding. Receiver
	// normal bias is separate.
	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3E; appended, 80 to 96 bytes, each caster slot still
	// ShadowCasterSlotStride): OriginCell, the view's origin cell, by which the Shadow program rebases its instance records
	// (Common/RenderSpace.slang); ViewProjection takes render-space positions.
	struct ShadowCasterConstants
	{
		Float4x4 ViewProjection;
		Float4 Bias;
		Int3 OriginCell = Int3(0, 0, 0);
		uint32_t Padding0 = 0;
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(ShadowCasterConstants) == 96);
	static_assert(offsetof(ShadowCasterConstants, Bias) == 64 && offsetof(ShadowCasterConstants, OriginCell) == 80);

}
#endif
