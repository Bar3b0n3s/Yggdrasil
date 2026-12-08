#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// The DepthOfField pass's push constants (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3F; Renderer/DepthOfFieldPass.h,
	// Passes/DepthOfField.slang), shared by its three entries. The signed blur radius of a pixel of reverse-Z depth z, in
	// full-resolution pixels, is clamp(CocScale (1 - FocusDistance z / Near), -MaxRadius, MaxRadius): negative nearer than
	// the focus, positive farther, CocScale at infinity (z = 0, the sky). The CPU folds the thin lens into CocScale once per
	// render (MakeDepthOfFieldConstants): with the focal length f = 12 mm / tan(VerticalFov / 2) (a 24 mm sensor height), the
	// focus s in millimetres (at least 2 f), the f-number N and the image height H in pixels, CocScale = f^2 H / (24 N (s - f)).
	struct DepthOfFieldConstants
	{
		UInt2 ImageSize;             // SceneColor's size in pixels
		Float2 InverseImageSize;     // 1 / ImageSize
		UInt2 HalfSize;              // the half-resolution images' size: (ImageSize + 1) / 2
		Float2 InverseHalfSize;      // 1 / HalfSize
		float Near = 0.1f;           // the perspective projection's near plane: view depth is Near / z
		float FocusDistance = 10.0f; // metres, at least twice the focal length
		float CocScale = 0.0f;       // pixels: the blur radius at infinity (above)
		float MaxRadius = 1.0f;      // pixels: the largest blur radius, MaxBlur H / 1080
		uint32_t TapCount = 32;      // the gather's taps over its disc: 16, 32 or 48
		uint32_t Padding0 = 0;
		uint32_t Padding1 = 0;
		uint32_t Padding2 = 0;
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(DepthOfFieldConstants) == 64, "DepthOfFieldConstants must match its 64-byte push-constant layout");
	static_assert(offsetof(DepthOfFieldConstants, HalfSize) == 16 && offsetof(DepthOfFieldConstants, Near) == 32
			&& offsetof(DepthOfFieldConstants, MaxRadius) == 44 && offsetof(DepthOfFieldConstants, TapCount) == 48,
		"DepthOfFieldConstants members must sit where the push-constant layout puts them");

}
#endif
