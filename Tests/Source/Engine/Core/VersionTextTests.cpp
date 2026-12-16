#include "TestsPCH.h"

#include "Engine/Core/VersionText.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// The game's version and build label as text (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md
// decision 3H): one rule for the project, the exporter, Game.json, a replay's Game header and the script read.

namespace Engine {

	TEST_SUITE("Core")
	{
		TEST_CASE("VersionText: a version is three decimal parts of at most 65535 without signs or leading zeros")
		{
			using Parts = std::array<uint16_t, 3>;
			CHECK(ParseVersionTriple("1.0.0") == std::optional<Parts>(Parts{ 1, 0, 0 }));
			CHECK(ParseVersionTriple("0.3.14") == std::optional<Parts>(Parts{ 0, 3, 14 }));
			CHECK(ParseVersionTriple("65535.65535.65535") == std::optional<Parts>(Parts{ 65535, 65535, 65535 }));
			static_assert(ParseVersionTriple("2.3.4").has_value());
			for (const std::string_view refused : { "", "1", "1.0", "1.0.0.0", "1..0", ".1.0", "1.0.", "01.0.0", "1.00.0", "1.0.65536",
					 "1.0.99999", "+1.0.0", "-1.0.0", "1.0.0 ", " 1.0.0", "1.a.0", "1,0,0", "1.0.0-demo", "100000.0.0" })
			{
				CAPTURE(std::string(refused));
				CHECK_FALSE(ParseVersionTriple(refused).has_value());
			}
		}

		TEST_CASE("VersionText: a build label is empty or 1 to 32 letters, digits, '-' and '.'")
		{
			for (const std::string_view accepted : { "", "demo", "Demo-2", "rc.1", "0", "FeatureTest", "abcdefghijklmnopqrstuvwxyz012345" })
			{
				CAPTURE(std::string(accepted));
				CHECK(IsBuildLabel(accepted));
			}
			CHECK(std::string_view("abcdefghijklmnopqrstuvwxyz012345").size() == MaxBuildLabelBytes);
			for (const std::string_view refused : { "abcdefghijklmnopqrstuvwxyz0123456", "demo build", "demo_1", "démo", "demo/1", "demo\n", "(dev)" })
			{
				CAPTURE(std::string(refused));
				CHECK_FALSE(IsBuildLabel(refused));
			}
		}
	}

}
