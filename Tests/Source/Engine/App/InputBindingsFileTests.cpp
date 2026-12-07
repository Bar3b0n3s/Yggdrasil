#include "TestsPCH.h"
#include "Engine/App/InputBindingsFile.h"

#include "Engine/Core/Mounts/MemoryMount.h"
#include "Engine/Core/Random.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Support/Fuzz.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3D): user://Input.json, the player's bindings, which the
// windowed Runtime applies to its live session when it starts.

namespace Engine {

	namespace {

		// A rebound Jump and MoveX, given out of name order.
		std::vector<InputActionDefinition> MakeChangedActions()
		{
			return {
				{ .Name = "MoveX", .Type = InputActionType::Axis, .Positive = { "Key.Right" }, .Negative = { "Key.Left", "Gamepad.DPadLeft" }, .Gamepad = "Gamepad.RightX", .Invert = true },
				{ .Name = "Jump", .Type = InputActionType::Button, .Bindings = { "Key.K", "Gamepad.LeftTrigger" } },
			};
		}

	}

	TEST_SUITE("App")
	{
		TEST_CASE("InputBindingsFile: the changed actions round-trip through Input.json's text")
		{
			const std::vector<InputActionDefinition> actions = MakeChangedActions();
			const Result<std::string> text = SerializeInputBindingsFile(actions);
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			// Keys sorted, tab-indented, a final line feed.
			CHECK(*text
				== "{\n\t\"Format\": \"InputBindings\",\n\t\"Version\": 1,\n\t\"Actions\": {\n"
				   "\t\t\"Jump\": {\n\t\t\t\"Type\": \"Button\",\n\t\t\t\"Bindings\": [\"Key.K\", \"Gamepad.LeftTrigger\"]\n\t\t},\n"
				   "\t\t\"MoveX\": {\n\t\t\t\"Type\": \"Axis\",\n\t\t\t\"Positive\": [\"Key.Right\"],\n\t\t\t\"Negative\": [\"Key.Left\", \"Gamepad.DPadLeft\"],\n"
				   "\t\t\t\"Gamepad\": \"Gamepad.RightX\",\n\t\t\t\"Invert\": true\n\t\t}\n\t}\n}\n");
			const Result<std::vector<InputActionDefinition>> read = ParseInputBindingsFile(*text);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			// Read back in name order.
			CHECK(*read == std::vector<InputActionDefinition>{ actions[1], actions[0] });
			// No change at all is a file with no actions.
			const Result<std::string> empty = SerializeInputBindingsFile({});
			REQUIRE(empty.has_value());
			CHECK(ParseInputBindingsFile(*empty).value_or(actions).empty());

			// Unknown members are ignored; the binding names are the session's to check, so a stale one reads.
			const Result<std::vector<InputActionDefinition>> extra = ParseInputBindingsFile(
				R"({"Format": "InputBindings", "Version": 1, "Future": [1, 2], "Actions": {"Dash": {"Type": "Button", "Bindings": ["Key.Nope"], "Note": "x"}}})");
			REQUIRE_MESSAGE(extra.has_value(), extra.error().ToString());
			CHECK(*extra == std::vector<InputActionDefinition>{ { .Name = "Dash", .Type = InputActionType::Button, .Bindings = { "Key.Nope" } } });

			// The writer needs a user:// mount and writes Input.json there, which the reader reads back.
			VirtualFileSystem vfs;
			CHECK(WriteInputBindingsFile(vfs, actions).error().GetCode() == ErrorCode::InvalidState);
			CHECK(ReadInputBindingsFile(vfs).Actions.empty());
			REQUIRE(vfs.Mount("user", CreateScope<MemoryMount>()));
			const InputBindingsFileLoad none = ReadInputBindingsFile(vfs);
			CHECK(none.Actions.empty());
			CHECK_FALSE(none.Problem.has_value());
			REQUIRE(WriteInputBindingsFile(vfs, actions).has_value());
			const InputBindingsFileLoad loaded = ReadInputBindingsFile(vfs);
			CHECK_FALSE(loaded.Problem.has_value());
			CHECK(loaded.Actions == *read);
			// An unreadable file is a problem and no actions.
			const Result<VfsPath> path = VfsPath::Parse(InputBindingsPath);
			REQUIRE(path.has_value());
			const std::string_view broken = "{\"Format\": \"InputBindings\", \"Version\": 1, \"Actions\": ";
			REQUIRE(vfs.WriteFileAtomic(*path, std::as_bytes(std::span(broken.data(), broken.size()))).has_value());
			const InputBindingsFileLoad invalid = ReadInputBindingsFile(vfs);
			CHECK(invalid.Actions.empty());
			REQUIRE(invalid.Problem.has_value());
			CHECK(invalid.Problem->contains("user://Input.json"));

			// The writer refuses what the reader would.
			CHECK(SerializeInputBindingsFile(std::vector<InputActionDefinition>{ actions[1], actions[1] }).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(SerializeInputBindingsFile(std::vector<InputActionDefinition>{ { .Name = "" } }).error().GetCode() == ErrorCode::InvalidArgument);
			std::vector<std::string> tooMany(MaxActionBindings + 1, "Key.K");
			CHECK(SerializeInputBindingsFile(std::vector<InputActionDefinition>{ { .Name = "Jump", .Bindings = tooMany } }).error().GetCode()
				== ErrorCode::InvalidArgument);
		}

		TEST_CASE("InputBindingsFile: another format, a newer version, a malformed action or an oversized file is refused at its member")
		{
			struct Row
			{
				std::string Text;
				ErrorCode Code = ErrorCode::Validation;
				std::string Pointer;
			};
			const auto file = [](std::string_view actions)
			{
				return std::format(R"({{"Format": "InputBindings", "Version": 1, "Actions": {}}})", actions);
			};
			std::string tooMany;
			for (size_t index = 0; index <= MaxActionBindings; ++index)
				tooMany += index == 0 ? "\"Key.K\"" : ", \"Key.K\"";
			const std::vector<Row> rows = {
				{ R"({"Format": "DisplaySettings", "Version": 1, "Actions": {}})", ErrorCode::Validation, "/Format" },
				{ R"({"Format": "InputBindings", "Version": 2, "Actions": {}})", ErrorCode::UnsupportedVersion, "/Version" },
				{ R"({"Format": "InputBindings", "Version": 1})", ErrorCode::Validation, "" },
				{ file("[]"), ErrorCode::Validation, "/Actions" },
				{ file(R"({"Jump": 1})"), ErrorCode::Validation, "/Actions/Jump" },
				{ file(R"({"": {"Type": "Button", "Bindings": []}})"), ErrorCode::Validation, "/Actions/" },
				{ file(R"({"Jump": {"Bindings": []}})"), ErrorCode::Validation, "/Actions/Jump" },
				{ file(R"({"Jump": {"Type": "Toggle", "Bindings": []}})"), ErrorCode::Validation, "/Actions/Jump/Type" },
				{ file(R"({"Jump": {"Type": "Button", "Bindings": "Key.K"}})"), ErrorCode::Validation, "/Actions/Jump/Bindings" },
				{ file(R"({"Jump": {"Type": "Button", "Bindings": ["Key.K", 7]}})"), ErrorCode::Validation, "/Actions/Jump/Bindings/1" },
				{ file(std::format(R"({{"Jump": {{"Type": "Button", "Bindings": [{}]}}}})", tooMany)), ErrorCode::Validation, "/Actions/Jump/Bindings" },
				{ file(std::format(R"({{"Jump": {{"Type": "Button", "Bindings": ["{}"]}}}})", std::string(MaxInputBindingNameBytes + 1, 'K'))), ErrorCode::Validation,
					"/Actions/Jump/Bindings/0" },
				{ file(R"({"MoveX": {"Type": "Axis", "Positive": [], "Negative": [], "Gamepad": ""}})"), ErrorCode::Validation, "/Actions/MoveX" },
				{ file(R"({"MoveX": {"Type": "Axis", "Positive": [], "Negative": [], "Gamepad": 3, "Invert": false}})"), ErrorCode::Validation,
					"/Actions/MoveX/Gamepad" },
				{ "{\"Format\": \"InputBindings\", ", ErrorCode::Parse, "" },
				{ file(std::format(R"({{"Jump": {{"Type": "Button", "Bindings": [], "Pad": "{}"}}}})", std::string(MaxInputBindingsFileBytes, ' '))),
					ErrorCode::Validation, "" },
			};
			for (const Row& row : rows)
			{
				CAPTURE(row.Text.substr(0, 200));
				const Result<std::vector<InputActionDefinition>> read = ParseInputBindingsFile(row.Text);
				REQUIRE_FALSE(read.has_value());
				CHECK(read.error().GetCode() == row.Code);
				if (!row.Pointer.empty())
					CHECK(read.error().GetLocation().JsonPointer == row.Pointer);
			}
		}

		TEST_CASE("InputBindingsFile: 1,000 seeded mutations of Input.json never crash" * doctest::test_suite(Test::FuzzSuite))
		{
			const Result<std::string> written = SerializeInputBindingsFile(MakeChangedActions());
			REQUIRE(written.has_value());
			const std::array<std::string, 2> seeds = { *written,
				R"({"Format":"InputBindings","Version":1,"Actions":{"Fire":{"Type":"Button","Bindings":[]},"Zoom":{"Type":"Axis","Positive":["Mouse.Left"],"Negative":[],"Gamepad":"","Invert":false,"Future":{"Nested":[1e300,null,"x"]}}}})" };
			const Test::FuzzRun run = Test::RunFuzzCase(0x1B1D, 1000, [&seeds](Random& random, uint64_t /*index*/)
			{
				std::string mutated = seeds[static_cast<size_t>(random.RangeInt(0, 1))];
				Test::MutateText(mutated, random);
				const Result<std::vector<InputActionDefinition>> read = ParseInputBindingsFile(mutated);
				if (read.has_value())
				{
					// Whatever the reader accepts, the writer writes back and the reader reads the same.
					const Result<std::string> again = SerializeInputBindingsFile(*read);
					REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
					CHECK(ParseInputBindingsFile(*again).value_or(std::vector<InputActionDefinition>{}) == *read);
					return true;
				}
				const ErrorCode code = read.error().GetCode();
				CHECK((code == ErrorCode::Parse || code == ErrorCode::Validation || code == ErrorCode::UnsupportedVersion));
				return false;
			});
			if (Test::IsFuzzSample(run.Range))
			{
				CHECK(run.Counts.Rejected > 0);
				CHECK(run.Counts.Accepted > 0);
			}
		}
	}

}
