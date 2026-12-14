#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <bit>
	#include <cmath>
	#include <cstdint>

namespace Engine {

#endif

	// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decisions 3C and 4.1): RGB9E5, the shared-exponent format of the
	// volumetric fog's history (Passes/VolumetricFog.slang's R32_UINT histories): three 9-bit mantissas (bits 0 to 8 red, 9 to
	// 17 green, 18 to 26 blue) and one 5-bit exponent (bits 27 to 31, bias 15), each channel its mantissa times
	// 2^(exponent - 24). One source for C++ and Slang, so the CPU case "VolumetricFog: the packed history round-trips within
	// RGB9E5's rounding and saturates at RGB9E5's largest value" pins the GPU's rounding: PackRgb9e5 is the shared-exponent rule
	// of VK_FORMAT_E5B9G9R9_UFLOAT_PACK32's conversion with every step exact in binary32 (the exponent read from the float's
	// bits, scales that are powers of two, round half up as floor(x + 0.5), each operation correctly rounded on the GPU), and
	// the helpers below are the only part written once per language.
	//   - A negative, NaN or zero channel packs as 0; a channel above Rgb9e5Largest (511/512 x 2^16 = 65,408, the integrated
	//     volume's binary16 clamp of 65,504 rounded down) packs as Rgb9e5Largest.
	//   - Each channel rounds to the nearest multiple of the step of the largest channel's power of two, 2^(floor(log2(largest))
	//     - 8): the largest channel within 1/1024 of itself, a smaller one losing the bits below that step.

#if defined(ENGINE_SHADER)
	#define ENGINE_RGB9E5_FUNCTION

	static const float Rgb9e5Largest = 65408.0;

	uint Rgb9e5FloatBits(float value)
	{
		return asuint(value);
	}

	float Rgb9e5BitsFloat(uint bits)
	{
		return asfloat(bits);
	}

	uint Rgb9e5ToUint(float value)
	{
		return uint(value);
	}

	float Rgb9e5ToFloat(uint value)
	{
		return float(value);
	}

	int Rgb9e5ToInt(uint value)
	{
		return int(value);
	}

	float Rgb9e5Floor(float value)
	{
		return floor(value);
	}

	uint Rgb9e5FromInt(int value)
	{
		return uint(value);
	}
#else
	#define ENGINE_RGB9E5_FUNCTION inline

inline constexpr float Rgb9e5Largest = 65408.0f;

inline uint32_t Rgb9e5FloatBits(float value)
{
	return std::bit_cast<uint32_t>(value);
}

inline float Rgb9e5BitsFloat(uint32_t bits)
{
	return std::bit_cast<float>(bits);
}

inline uint32_t Rgb9e5ToUint(float value)
{
	return static_cast<uint32_t>(value);
}

inline float Rgb9e5ToFloat(uint32_t value)
{
	return static_cast<float>(value);
}

inline int Rgb9e5ToInt(uint32_t value)
{
	return static_cast<int>(value);
}

inline uint32_t Rgb9e5FromInt(int value)
{
	return static_cast<uint32_t>(value);
}

inline float Rgb9e5Floor(float value)
{
	return std::floor(value);
}
#endif

	// 2^power for power in [-126, 127], exactly.
	ENGINE_RGB9E5_FUNCTION float Rgb9e5PowerOfTwo(int power)
	{
		return Rgb9e5BitsFloat(Rgb9e5FromInt(power + 127) << 23);
	}

	// `value` as RGB9E5 holds a channel: 0 for a negative, NaN or zero value, at most Rgb9e5Largest.
	ENGINE_RGB9E5_FUNCTION float Rgb9e5Channel(float value)
	{
		return value > 0.0f ? (value < Rgb9e5Largest ? value : Rgb9e5Largest) : 0.0f;
	}

	// `color` packed as RGB9E5 (the header's rule).
	ENGINE_RGB9E5_FUNCTION uint32_t PackRgb9e5(Float3 color)
	{
		const float red = Rgb9e5Channel(color.x);
		const float green = Rgb9e5Channel(color.y);
		const float blue = Rgb9e5Channel(color.z);
		const float redGreen = red > green ? red : green;
		const float largest = redGreen > blue ? redGreen : blue;
		// The shared exponent: floor(log2(largest)) from the float's exponent bits, no lower than -16, plus 16 (the bias 15 and
		// the mantissa's 9 bits less its leading one); one more when the largest channel's mantissa rounds up to 512.
		const int power = Rgb9e5ToInt((Rgb9e5FloatBits(largest) >> 23) & 0xFFu) - 127;
		int exponent = (power > -16 ? power : -16) + 16;
		if (Rgb9e5Floor(largest * Rgb9e5PowerOfTwo(24 - exponent) + 0.5f) >= 512.0f)
			exponent += 1;
		const float inverse = Rgb9e5PowerOfTwo(24 - exponent);
		const uint32_t redBits = Rgb9e5ToUint(Rgb9e5Floor(red * inverse + 0.5f));
		const uint32_t greenBits = Rgb9e5ToUint(Rgb9e5Floor(green * inverse + 0.5f));
		const uint32_t blueBits = Rgb9e5ToUint(Rgb9e5Floor(blue * inverse + 0.5f));
		return redBits | (greenBits << 9) | (blueBits << 18) | (Rgb9e5FromInt(exponent) << 27);
	}

	// The colour RGB9E5 `packed` holds, exactly.
	ENGINE_RGB9E5_FUNCTION Float3 UnpackRgb9e5(uint32_t packed)
	{
		const float scale = Rgb9e5PowerOfTwo(Rgb9e5ToInt(packed >> 27) - 24);
		return Float3(Rgb9e5ToFloat(packed & 0x1FFu) * scale, Rgb9e5ToFloat((packed >> 9) & 0x1FFu) * scale,
			Rgb9e5ToFloat((packed >> 18) & 0x1FFu) * scale);
	}

#if !defined(ENGINE_SHADER)

}
#endif
