#pragma once

#include "Engine/Core/Base.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// The game's version and build label as text (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision
// 3H; Architecture §14.1, §14.2): one rule at every reader and writer, the project's Export.Version at load and at
// project.setSettings, the exporter's executable resources, Game.json, a replay's Game header and the script read
// Application.GetGameVersion. Pure, constexpr and thread-safe.

namespace Engine {

	// The longest build label (an export's ExportSpecification::Label, "demo"), in bytes.
	inline constexpr size_t MaxBuildLabelBytes = 32;

	// "major.minor.patch" as its three parts: exactly three decimal parts separated by dots, each 0 to 65535, without signs,
	// spaces or leading zeros ("0" itself excepted); nullopt for anything else ("1.0", "1.0.0.0", "01.0.0", "1.0.65536").
	[[nodiscard]] constexpr std::optional<std::array<uint16_t, 3>> ParseVersionTriple(std::string_view text)
	{
		std::array<uint16_t, 3> parts{};
		size_t start = 0;
		for (size_t index = 0; index < parts.size(); ++index)
		{
			const size_t dot = text.find('.', start);
			const bool last = index + 1 == parts.size();
			if (last != (dot == std::string_view::npos))
				return std::nullopt;
			const std::string_view part = text.substr(start, last ? std::string_view::npos : dot - start);
			if (part.empty() || part.size() > 5 || (part.size() > 1 && part.front() == '0'))
				return std::nullopt;
			uint32_t value = 0;
			for (const char character : part)
			{
				if (character < '0' || character > '9')
					return std::nullopt;
				value = value * 10 + static_cast<uint32_t>(character - '0');
			}
			if (value > 65535)
				return std::nullopt;
			parts[index] = static_cast<uint16_t>(value);
			start = dot + 1;
		}
		return parts;
	}

	// Whether `text` is a build label: empty, or 1 to MaxBuildLabelBytes bytes of ASCII letters, digits, '-' and '.'.
	[[nodiscard]] constexpr bool IsBuildLabel(std::string_view text)
	{
		if (text.size() > MaxBuildLabelBytes)
			return false;
		for (const char character : text)
		{
			const bool letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
			const bool digit = character >= '0' && character <= '9';
			if (!letter && !digit && character != '-' && character != '.')
				return false;
		}
		return true;
	}

}
