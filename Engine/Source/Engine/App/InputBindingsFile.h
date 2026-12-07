#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Platform/Input/InputActionMap.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3D): the player's bindings (Input.SaveBindings), which the
// engine keeps in user://Input.json and applies to the live session of a windowed Runtime run when it starts:
//   {"Format": "InputBindings", "Version": 1, "Actions": {
//     "<Name>": {"Type": "Button", "Bindings": [<binding>, ...]},
//     "<Name>": {"Type": "Axis", "Positive": [<binding>, ...], "Negative": [<binding>, ...], "Gamepad": <binding or "">,
//                "Invert": <bool>}}}
// the actions whose bindings differ from the project's only, keys sorted, written tab-indented with a final line feed;
// unknown members are ignored. Each list holds at most MaxActionBindings names, each name at most MaxInputBindingNameBytes
// bytes, and the text at most MaxInputBindingsFileBytes. The reader checks the shape only: whether a name is a binding of its
// place, and whether the game still has the action and its type, is the session's check (PlaySessionSpecification's
// InputBindings), so one stale action never drops the others. Engine-written user data, as Display.json is, and a fuzz
// target ("InputBindingsFile").

namespace Engine {

	class VirtualFileSystem;

	inline constexpr std::string_view InputBindingsFormatName = "InputBindings";
	inline constexpr uint32_t InputBindingsFormatVersion = 1;
	inline constexpr std::string_view InputBindingsPath = "user://Input.json";
	inline constexpr size_t MaxInputBindingsFileBytes = 64 * 1024;

	// The actions `text` holds, in name order. Errors: Validation for a text over MaxInputBindingsFileBytes; the JSON
	// reader's (located); UnsupportedVersion for a newer version; Validation for another format, a member missing or of the
	// wrong type, an empty action name, an unknown action type, a list over MaxActionBindings names or a name over
	// MaxInputBindingNameBytes bytes, located at its pointer ("/Actions/<Name>/<Member>[/<i>]").
	[[nodiscard]] Result<std::vector<InputActionDefinition>> ParseInputBindingsFile(std::string_view text);
	// The file's text for `actions`, keys sorted. Errors: InvalidArgument for an empty or repeated name, and for what the
	// reader refuses (a list over MaxActionBindings names, a name over MaxInputBindingNameBytes bytes, a text over
	// MaxInputBindingsFileBytes), so whatever is written reads back.
	[[nodiscard]] Result<std::string> SerializeInputBindingsFile(std::span<const InputActionDefinition> actions);

	// Writes `actions` to user://Input.json atomically. Errors: InvalidState without a user:// mount; the serializer's and
	// the file system's.
	[[nodiscard]] Status WriteInputBindingsFile(VirtualFileSystem& vfs, std::span<const InputActionDefinition> actions);

	// What reading the player's file found: its actions (none without a file) and, for a file that cannot be read or parsed,
	// the problem (and no actions).
	struct InputBindingsFileLoad
	{
		std::vector<InputActionDefinition> Actions{};
		std::optional<std::string> Problem{};
	};

	// Reads user://Input.json. No file: no actions and no problem; nor without a user:// mount.
	[[nodiscard]] InputBindingsFileLoad ReadInputBindingsFile(const VirtualFileSystem& vfs);

}
