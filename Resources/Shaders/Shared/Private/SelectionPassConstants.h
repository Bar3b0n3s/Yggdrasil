#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
namespace Engine {

#endif

	// The SelectionMask draw's push constants: the overlay camera's view projection, and the index of the draw's first
	// instance record in the view's Instances buffer (M23, R-INST: the world matrix is the record's, Shared/InstanceRecord.h).
	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3E; in Padding0 and Padding1, the size unchanged): the
	// view's origin cell, by which Selection.slang rebases each record with Common/RenderSpace.slang's ApplyRenderSpace, as the
	// prepass does, so both place an item at the same depth bits.
	struct SelectionMaskConstants
	{
		Float4x4 ViewProjection;
		uint32_t FirstInstance = 0;
		int32_t OriginCellX = 0;
		int32_t OriginCellY = 0;
		int32_t OriginCellZ = 0;
	};

	struct SelectionFilterConstants
	{
		Float4 Color;
		uint32_t Radius = 2;
		uint32_t Vertical = 0;
		UInt2 Padding;
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(SelectionMaskConstants) == 80 && offsetof(SelectionMaskConstants, FirstInstance) == 64
		&& offsetof(SelectionMaskConstants, OriginCellX) == 68 && offsetof(SelectionMaskConstants, OriginCellZ) == 76);
	static_assert(sizeof(SelectionFilterConstants) == 32 && offsetof(SelectionFilterConstants, Radius) == 16);

}
#endif
