#pragma once

#include <cstdint>
#include <span>
#include <vector>

// The Unicode line breaking algorithm (UAX #14) behind the text-measurement layer's word wrapping (M53,
// Docs/Decisions/0072-m53-fonts-from-text.md decision 3; Renderer/TextMeasurement.h's step 5). FindTextLineBreaks gives the
// line-break opportunity after each codepoint of a text: UAX #14 revision 55 over Unicode 17.0's line-break data,
// libunibreak's (Vendor/libunibreak/VENDOR.md), with rule LB1's default resolution of the classes it leaves to a tailoring
// (ambiguous AI and unknown XX as AL, conditional Japanese starters CJ as NS, a complex-context SA as CM when it is a
// combining mark and AL otherwise, surrogates SG as AL), never a language's tailoring: the result never depends on a locale
// or on any other state. TextLineBreaks.cpp is the only translation unit that includes libunibreak, and this header exposes
// none of its types (Architecture §3 rule 3).
//
// Deterministic: integer table lookups only, identical in every configuration. Pure and thread-safe: libunibreak keeps no
// process-level state (its init_linebreak() does nothing and is never called; each call's state lives on its stack).

namespace Engine {

	// The opportunity after one codepoint.
	enum class TextLineBreak : uint8_t
	{
		None,     // no line may end after it
		Allowed,  // a line may end after it
		Mandatory // a line must end after it: a hard break (BK, LF, NL, and CR not before LF: rules LB4 and LB5) or the text's end
	};

	// The UAX #14 opportunity after each codepoint of `codepoints` (the same count, in order). The last is always Mandatory
	// (rule LB3: the text's end). A surrogate (U+D800 to U+DFFF) or a value above U+10FFFF is read as U+FFFD first. Empty
	// input gives an empty result. Pure.
	[[nodiscard]] std::vector<TextLineBreak> FindTextLineBreaks(std::span<const uint32_t> codepoints);

}
