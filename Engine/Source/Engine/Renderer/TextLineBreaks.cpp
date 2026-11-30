#include "EnginePCH.h"
#include "Engine/Renderer/TextLineBreaks.h"

#include "Engine/Core/Assert.h"

#include <linebreak.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

// libunibreak's set_linebreaks_utf32 writes one opportunity per codepoint into a char buffer: LINEBREAK_MUSTBREAK,
// LINEBREAK_ALLOWBREAK or LINEBREAK_NOBREAK after each codepoint but the last, and LINEBREAK_MUSTBREAK or
// LINEBREAK_INDETERMINATE after the last (the end of input, which rule LB3 makes a mandatory break). Its language
// argument is the constant "-strict": no language of libunibreak's tailorings starts with it, so no tailoring applies
// (an ambiguous AI stays AL, as for a language that is not Chinese, Japanese or Korean), and the "-strict" suffix resolves
// the conditional Japanese starters (CJ) to NS, rule LB1's default; it is also how libunibreak runs UAX #14's conformance
// file. Each call keeps its state on the stack, with no allocation, locale or floating point; init_linebreak() does
// nothing (it is kept for binary compatibility) and is never called.

namespace Engine {

	namespace Utils {

		static_assert(std::is_same_v<utf32_t, uint32_t>, "libunibreak's utf32_t must be the codepoints' uint32_t");

		static constexpr const char* LineBreakLanguage = "-strict";
		static constexpr uint32_t ReplacementCharacter = 0xFFFD;
		static constexpr uint32_t MaxCodepoint = 0x10FFFF;

		// A codepoint as the breaker reads it: a surrogate or a value beyond U+10FFFF is U+FFFD (so no value can be
		// libunibreak's end-of-string marker, 0xFFFFFFFF).
		[[nodiscard]] static uint32_t ToScalarValue(uint32_t codepoint)
		{
			const bool surrogate = codepoint >= 0xD800 && codepoint <= 0xDFFF;
			return surrogate || codepoint > MaxCodepoint ? ReplacementCharacter : codepoint;
		}

	}

	std::vector<TextLineBreak> FindTextLineBreaks(std::span<const uint32_t> codepoints)
	{
		if (codepoints.empty())
			return {};

		std::vector<uint32_t> scalars(codepoints.size());
		for (size_t index = 0; index < codepoints.size(); ++index)
			scalars[index] = Utils::ToScalarValue(codepoints[index]);
		std::vector<char> breaks(codepoints.size(), static_cast<char>(LINEBREAK_NOBREAK));
		set_linebreaks_utf32(scalars.data(), scalars.size(), Utils::LineBreakLanguage, breaks.data());

		std::vector<TextLineBreak> result(codepoints.size(), TextLineBreak::None);
		for (size_t index = 0; index + 1 < breaks.size(); ++index)
		{
			switch (breaks[index])
			{
				case LINEBREAK_MUSTBREAK:  result[index] = TextLineBreak::Mandatory; break;
				case LINEBREAK_ALLOWBREAK: result[index] = TextLineBreak::Allowed; break;
				case LINEBREAK_NOBREAK:    result[index] = TextLineBreak::None; break;
				default:
					// LINEBREAK_INSIDEACHAR and LINEBREAK_INDETERMINATE are never written before the last codepoint of UTF-32;
					// such a value would offer no opportunity.
					ENGINE_CORE_ASSERT(false, "libunibreak wrote {} after codepoint {} of {}", static_cast<int>(breaks[index]), index, breaks.size());
					break;
			}
		}
		// The end of the text: LINEBREAK_MUSTBREAK after a hard break, else LINEBREAK_INDETERMINATE; both end the text's
		// last line (LB3).
		result.back() = TextLineBreak::Mandatory;
		return result;
	}

}
