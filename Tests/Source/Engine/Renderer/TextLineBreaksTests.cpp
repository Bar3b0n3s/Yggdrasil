#include "TestsPCH.h"

#include "Engine/Renderer/TextLineBreaks.h"

#include "Engine/Core/Buffer.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Random.h"
#include "Support/TestData.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// UAX #14 line-break opportunities (M53, Docs/Decisions/0072-m53-fonts-from-text.md decision 3B): Unicode 17.0's
// conformance file (Tests/Data/Unicode/LineBreakTest.txt, Tests/Data/LICENSES.md) and seeded random sequences over every
// line-break class.

namespace Engine {

	namespace {

		// UTF-8 of LineBreakTest.txt's marks: U+00F7 (a break) and U+00D7 (no break).
		constexpr std::string_view BreakMark = "\xC3\xB7";
		constexpr std::string_view NoBreakMark = "\xC3\x97";

		// One test line of LineBreakTest.txt: its codepoints and whether a line may break after each.
		struct ConformanceCase
		{
			std::vector<uint32_t> Codepoints{};
			std::vector<bool> BreakAfter{};
		};

		// The case of `line` (its text before '#'), or nullopt for a comment or empty line; a malformed line fails the test.
		std::optional<ConformanceCase> ParseConformanceLine(std::string_view line, size_t lineNumber)
		{
			line = line.substr(0, line.find('#'));
			ConformanceCase result;
			bool expectMark = true;
			bool first = true;
			size_t offset = 0;
			while (offset < line.size())
			{
				if (line[offset] == ' ' || line[offset] == '\t')
				{
					++offset;
					continue;
				}
				const size_t end = line.find_first_of(" \t", offset);
				const std::string_view token = line.substr(offset, end == std::string_view::npos ? std::string_view::npos : end - offset);
				offset = end == std::string_view::npos ? line.size() : end;
				INFO("LineBreakTest.txt line " << lineNumber);
				if (expectMark)
				{
					REQUIRE((token == BreakMark || token == NoBreakMark));
					// The mark at the start of text (rule LB2: never a break) belongs to no codepoint.
					if (!first)
						result.BreakAfter.push_back(token == BreakMark);
					first = false;
				}
				else
				{
					uint32_t codepoint = 0;
					const auto [next, error] = std::from_chars(token.data(), token.data() + token.size(), codepoint, 16);
					REQUIRE(error == std::errc());
					REQUIRE(next == token.data() + token.size());
					result.Codepoints.push_back(codepoint);
				}
				expectMark = !expectMark;
			}
			if (first)
				return std::nullopt;
			INFO("LineBreakTest.txt line " << lineNumber);
			REQUIRE(expectMark == false);
			REQUIRE(result.BreakAfter.size() == result.Codepoints.size());
			return result;
		}

		// A codepoint of each line-break class of Unicode 17.0 (LineBreak.txt), several for the classes the kinsoku and the
		// number and quotation rules read, in this order: BK (U+000B, U+2028), CR, LF, NL, SP, ZW, ZWJ, CM (U+0301, U+0300), WJ, GL
		// (U+00A0, U+202F), BA (a tab, a soft hyphen, the ideographic space), HH (U+2010), BB, B2, HY, CB, CL (、。} 」), CP
		// (U+0029, U+005D), EX (! ? ！), IN, NS (々 ・ ゛), OP (( 「 （), QU (" ' « » ‘ ’ “ ”), IS (, . :), NU (0 9 U+0660), PO (% °),
		// PR ($ £), SY, AI, AL (A a), CJ (ぁ ッ ー), EB, EM, H2, H3, HL, ID (一 あ), JL, JV, JT, RI, SA, XX (a private-use
		// codepoint), and the Brahmic classes of rule LB28a: AK (U+1B05), AP (U+11003), AS (U+1B50), VF (U+1BF2), VI (U+1B44) and
		// U+25CC, which LB28a reads as an aksara.
		constexpr auto ClassSamples = std::to_array<uint32_t>({ 0x000B, 0x2028, 0x000D, 0x000A, 0x0085, 0x0020, 0x200B, 0x200D, 0x0301, 0x0300, 0x2060, 0x00A0, 0x202F, 0x0009, 0x00AD, 0x2010, 0x3000, 0x00B4, 0x2014, 0x002D, 0xFFFC, 0x3001, 0x3002, 0x007D, 0x300D, 0x0029, 0x005D, 0x0021, 0x003F, 0xFF01, 0x2026, 0x30FC, 0x3005, 0x30FB, 0x309B, 0x0028, 0x300C, 0xFF08, 0x0022, 0x0027, 0x00AB, 0x00BB, 0x2018, 0x2019, 0x201C, 0x201D, 0x002C, 0x002E, 0x003A, 0x0030, 0x0039, 0x0660, 0x0025, 0x00B0, 0x0024, 0x00A3, 0x002F, 0x00A7, 0x0041, 0x0061, 0x3041, 0x30C3, 0x1F466, 0x1F3FB, 0xAC00, 0xAC01, 0x05D0, 0x4E00, 0x3042, 0x1100, 0x1160, 0x11A8, 0x1F1E6, 0x0E01, 0xE000, 0x1B05, 0x11003, 0x1B50, 0x1BF2, 0x1B44, 0x25CC });

		// Quotation and decimal-mark sequences, the kind libunibreak 8.0.1's fix of an out-of-bounds write names, and two of
		// rule LB28a's sequences, whose sub-rule 4 looks ahead with the same pending-break revert: each also embedded in random
		// context below (the sanitized unit run checks every write).
		const std::array<std::vector<uint32_t>, 8> FixSequences = {
			std::vector<uint32_t>{ 0x0022, 0x002E, 0x0031, 0x0022 },
			std::vector<uint32_t>{ 0x201C, 0x002C, 0x0032, 0x002E, 0x0033, 0x201D, 0x0025 },
			std::vector<uint32_t>{ 0x0024, 0x0028, 0x002E, 0x0035, 0x0029, 0x00BB },
			std::vector<uint32_t>{ 0x00AB, 0x0020, 0x002E, 0x002E, 0x0020, 0x00BB },
			std::vector<uint32_t>{ 0x0027, 0x0031, 0x002C, 0x0027, 0x002E },
			std::vector<uint32_t>{ 0x0022, 0x0020, 0x0022, 0x002E },
			std::vector<uint32_t>{ 0x1B05, 0x1B05, 0x1BF2 },
			std::vector<uint32_t>{ 0x11003, 0x1B05, 0x1B44, 0x1B05 },
		};

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("TextLineBreaks: every line of Unicode 17.0's LineBreakTest.txt gives its expected opportunities")
		{
			Result<Buffer> file = FileSystem::ReadFile(Test::GetTestDataPath("Unicode") / "LineBreakTest.txt");
			REQUIRE_MESSAGE(file.has_value(), file.error().ToString());
			const std::string_view text = AsStringView(*file);
			REQUIRE(text.starts_with("# LineBreakTest-17.0.0.txt"));

			size_t cases = 0;
			std::vector<std::string> failures;
			size_t lineNumber = 0;
			size_t offset = 0;
			while (offset < text.size())
			{
				const size_t end = text.find('\n', offset);
				const std::string_view line = text.substr(offset, end == std::string_view::npos ? std::string_view::npos : end - offset);
				offset = end == std::string_view::npos ? text.size() : end + 1;
				++lineNumber;
				const std::optional<ConformanceCase> expected = ParseConformanceLine(line, lineNumber);
				if (!expected.has_value())
					continue;
				++cases;
				const std::vector<TextLineBreak> breaks = FindTextLineBreaks(expected->Codepoints);
				REQUIRE(breaks.size() == expected->Codepoints.size());
				for (size_t index = 0; index < breaks.size(); ++index)
				{
					if ((breaks[index] != TextLineBreak::None) != expected->BreakAfter[index])
					{
						failures.push_back("line " + std::to_string(lineNumber) + ", after codepoint " + std::to_string(index) + ": " + std::string(line));
						break;
					}
				}
			}
			// Unicode 17.0's file holds 19,338 test lines.
			CHECK(cases == 19338u);
			std::string report;
			for (size_t index = 0; index < failures.size() && index < 20; ++index)
				report += failures[index] + "\n";
			CHECK_MESSAGE(failures.empty(), failures.size() << " lines differ:\n"
															<< report);
		}

		TEST_CASE("TextLineBreaks: seeded random codepoint sequences give one opportunity per codepoint, the last mandatory")
		{
			CHECK(FindTextLineBreaks({}).empty());
			const std::array<uint32_t, 1> single = { 0x0041 };
			CHECK(FindTextLineBreaks(single) == std::vector<TextLineBreak>{ TextLineBreak::Mandatory });

			Random random(0x5333'0001ull);
			const auto check = [](const std::vector<uint32_t>& codepoints)
			{
				const std::vector<TextLineBreak> breaks = FindTextLineBreaks(codepoints);
				REQUIRE(breaks.size() == codepoints.size());
				REQUIRE(breaks.back() == TextLineBreak::Mandatory);
				for (size_t index = 0; index + 1 < codepoints.size(); ++index)
				{
					REQUIRE((breaks[index] == TextLineBreak::None || breaks[index] == TextLineBreak::Allowed || breaks[index] == TextLineBreak::Mandatory));
					// Rules LB4 and LB5: a line must end after a hard break (a carriage return before a line feed keeps
					// the pair together).
					const uint32_t codepoint = codepoints[index];
					if (codepoint == 0x000A || codepoint == 0x000B || codepoint == 0x000C || codepoint == 0x0085 || codepoint == 0x2028 || codepoint == 0x2029)
						CHECK(breaks[index] == TextLineBreak::Mandatory);
					if (codepoint == 0x000D)
						CHECK(breaks[index] == (codepoints[index + 1] == 0x000A ? TextLineBreak::None : TextLineBreak::Mandatory));
				}
				// Identical input, identical output; a surrogate or a value beyond U+10FFFF reads as U+FFFD.
				CHECK(FindTextLineBreaks(codepoints) == breaks);
				std::vector<uint32_t> replaced = codepoints;
				for (uint32_t& codepoint : replaced)
				{
					if ((codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF)
						codepoint = 0xFFFD;
				}
				CHECK(FindTextLineBreaks(replaced) == breaks);
			};

			for (const std::vector<uint32_t>& sequence : FixSequences)
				check(sequence);
			for (uint32_t iteration = 0; iteration < 4000; ++iteration)
			{
				CAPTURE(iteration);
				const auto length = static_cast<size_t>(random.RangeInt(1, 48));
				std::vector<uint32_t> codepoints;
				codepoints.reserve(length + 8);
				while (codepoints.size() < length)
				{
					const int64_t kind = random.RangeInt(0, 19);
					if (kind < 14)
						codepoints.push_back(ClassSamples[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(ClassSamples.size()) - 1))]);
					else if (kind < 16)
						codepoints.push_back(static_cast<uint32_t>(random.RangeInt(0, 0x10FFFF)));
					else if (kind == 16)
						codepoints.push_back(static_cast<uint32_t>(random.RangeInt(0xD800, 0xDFFF)));
					else if (kind == 17)
						codepoints.push_back(random.NextU32() | 0x80000000U); // beyond U+10FFFF (0xFFFFFFFF is the case after the loop)
					else
					{
						const std::vector<uint32_t>& sequence = FixSequences[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(FixSequences.size()) - 1))];
						codepoints.insert(codepoints.end(), sequence.begin(), sequence.end());
					}
				}
				check(codepoints);
			}
			// The end-of-string value libunibreak uses internally is an ordinary codepoint here, read as U+FFFD.
			const std::array<uint32_t, 3> endMarker = { 0x0041, 0xFFFFFFFF, 0x0042 };
			const std::array<uint32_t, 3> replaced = { 0x0041, 0xFFFD, 0x0042 };
			CHECK(FindTextLineBreaks(endMarker) == FindTextLineBreaks(replaced));
		}
	}

}
