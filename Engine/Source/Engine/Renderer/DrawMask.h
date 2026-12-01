#pragma once

#include "Engine/Core/Base.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>

// A masked record's mask (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3E): what the QuadBatcher's
// LdrMasked and LdrDepthMasked targets (QuadBatchInputs::Mask) and the TextRenderer's masked glyph runs (TextGlyphRun::Mask)
// multiply their alpha by. Its UiMaskConstants (Shared/UiMaskConstants.h) are a range of a constant buffer its caller wrote
// before the record: Constants at Offset (a multiple of UiMaskConstantsStride), the Ui pass's slot in its view's mask
// buffer (the scene renderer's state, which grows it to the frame's need). Image is the Image shape's texture
// (shader-readable, in ShaderResource between command lists), null for every other shape, which then binds the renderer's
// own texture in its place (its value unread). A plain value that borrows its buffer and texture for the record.

namespace Engine {

	// The bytes between two slots of a mask buffer, and the range a masked record binds of its slot: the largest offset
	// alignment Vulkan allows a uniform buffer range (minUniformBufferOffsetAlignment is at most 256), and the multiple of
	// 256 bytes NVRHI requires of a constant buffer binding's range (UiMaskConstants' 112 bytes rounded up).
	inline constexpr uint64_t UiMaskConstantsStride = 256;

	struct DrawMask
	{
		nvrhi::IBuffer* Constants = nullptr; // never null for a masked record
		uint64_t Offset = 0;
		nvrhi::ITexture* Image = nullptr;
	};

}
