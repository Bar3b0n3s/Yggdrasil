#include "TestsPCH.h"

#include "Engine/Platform/Input/InputActionMap.h"

#include "Support/DeathTest.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	static void Press(InputState& input, Key key)
	{
		input.Inject(KeyEvent{ .KeyCode = key, .Action = ButtonAction::Pressed });
	}

	static void Release(InputState& input, Key key)
	{
		input.Inject(KeyEvent{ .KeyCode = key, .Action = ButtonAction::Released });
	}

	static void MoveStick(InputState& input, uint32_t gamepad, GamepadAxis axis, float value)
	{
		input.Inject(GamepadEvent{ .Gamepad = gamepad, .Kind = GamepadEventKind::Connected });
		input.Inject(GamepadEvent{ .Gamepad = gamepad, .Kind = GamepadEventKind::Axis, .Axis = axis, .Value = value });
	}

	// The project's MoveX action (Architecture §6.1) and a Jump button.
	static std::vector<InputActionDefinition> MakeDefinitions()
	{
		return {
			{
				.Name = "MoveX",
				.Type = InputActionType::Axis,
				.Positive = { "Key.D", "Key.Right" },
				.Negative = { "Key.A", "Key.Left" },
				.Gamepad = "Gamepad.LeftX",
			},
			{
				.Name = "Jump",
				.Type = InputActionType::Button,
				.Bindings = { "Key.Space", "Gamepad.South", "Mouse.Left" },
			},
		};
	}

	ENGINE_DEATH_TEST("Platform/InputActionIndexOutOfRange")
	{
		const std::vector<InputActionDefinition> definitions = MakeDefinitions();
		const Result<InputActionMap> actions = InputActionMap::Create(definitions);
		if (actions.has_value())
			static_cast<void>(actions->IsDown(InputState(), InputPhase::Step, 2));
	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("InputActionMap: axis combines keys and gamepad with dead zone")
		{
			struct Row
			{
				std::vector<Key> KeysDown;
				std::optional<float> LeftX; // gamepad 0, engine convention; nullopt: no gamepad connected
				float Expected = 0.0f;
			};
			const std::vector<Row> rows = {
				{ {}, std::nullopt, 0.0f },
				{ { Key::D }, std::nullopt, 1.0f },
				{ { Key::Left }, std::nullopt, -1.0f },
				{ { Key::D, Key::A }, std::nullopt, 0.0f },
				{ { Key::Right, Key::D }, std::nullopt, 1.0f },
				{ {}, 0.1f, 0.0f },                  // inside the dead zone
				{ {}, 0.15f, 0.0f },                 // its edge
				{ {}, 0.575f, 0.5f },                // (0.575 - 0.15) / 0.85
				{ {}, -1.0f, -1.0f },                // full deflection stays full
				{ {}, 0.32f, 0.2f },                 // (0.32 - 0.15) / 0.85
				{ { Key::D }, -0.575f, 1.0f },       // the larger magnitude wins
				{ { Key::A }, 0.32f, -1.0f },        // the keys win against a smaller stick value
				{ { Key::D, Key::A }, 0.32f, 0.2f }, // cancelled keys leave the stick
				{ { Key::A }, 1.0f, -1.0f },         // a tie keeps the key value
			};

			const std::vector<InputActionDefinition> definitions = MakeDefinitions();
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());
			const std::optional<uint32_t> moveX = actions->FindAction("MoveX");
			REQUIRE(moveX.has_value());

			for (size_t index = 0; index < rows.size(); ++index)
			{
				const Row& row = rows[index];
				CAPTURE(index);
				InputState input;
				for (const Key key : row.KeysDown)
					Press(input, key);
				if (row.LeftX.has_value())
					MoveStick(input, 0, GamepadAxis::LeftX, *row.LeftX);
				input.LatchFrame();
				CHECK(actions->GetAxis(input, InputPhase::Frame, *moveX) == doctest::Approx(row.Expected));
			}

			// The stick of any connected gamepad counts; the largest magnitude wins.
			InputState twoPads;
			MoveStick(twoPads, 0, GamepadAxis::LeftX, 0.32f);
			MoveStick(twoPads, 2, GamepadAxis::LeftX, -0.575f);
			twoPads.LatchFrame();
			CHECK(actions->GetAxis(twoPads, InputPhase::Frame, *moveX) == doctest::Approx(-0.5f));

			CHECK(InputActionMap::ApplyDeadZone(0.0f) == 0.0f);
			CHECK(InputActionMap::ApplyDeadZone(-0.15f) == 0.0f);
			CHECK(InputActionMap::ApplyDeadZone(1.0f) == 1.0f);
			CHECK(InputActionMap::ApplyDeadZone(-1.0f) == -1.0f);
			CHECK(InputActionMap::ApplyDeadZone(2.0f) == 1.0f);
			CHECK(InputActionMap::ApplyDeadZone(0.575f) == doctest::Approx(0.5f));
		}

		TEST_CASE("InputActionMap: a button action is down while any binding is down and reports their edges")
		{
			const std::vector<InputActionDefinition> definitions = MakeDefinitions();
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());
			const std::optional<uint32_t> jump = actions->FindAction("Jump");
			REQUIRE(jump.has_value());

			InputState input;
			input.Inject(MouseButtonEvent{ .Button = MouseButton::Left, .Action = ButtonAction::Pressed });
			input.LatchStep();
			CHECK(actions->IsDown(input, InputPhase::Step, *jump));
			CHECK(actions->WasPressed(input, InputPhase::Step, *jump));
			CHECK(actions->GetAxis(input, InputPhase::Step, *jump) == 1.0f);

			// A tap of a second binding while the first is held: the union of the bindings' edges.
			Press(input, Key::Space);
			Release(input, Key::Space);
			input.LatchStep();
			CHECK(actions->IsDown(input, InputPhase::Step, *jump));
			CHECK(actions->WasPressed(input, InputPhase::Step, *jump));
			CHECK(actions->WasReleased(input, InputPhase::Step, *jump));

			input.Inject(MouseButtonEvent{ .Button = MouseButton::Left, .Action = ButtonAction::Released });
			input.LatchStep();
			CHECK_FALSE(actions->IsDown(input, InputPhase::Step, *jump));
			CHECK(actions->WasReleased(input, InputPhase::Step, *jump));
			CHECK(actions->GetAxis(input, InputPhase::Step, *jump) == 0.0f);

			// Button queries on an axis action read its Positive and Negative bindings.
			const std::optional<uint32_t> moveX = actions->FindAction("MoveX");
			REQUIRE(moveX.has_value());
			Press(input, Key::Left);
			input.LatchStep();
			CHECK(actions->IsDown(input, InputPhase::Step, *moveX));
			CHECK(actions->WasPressed(input, InputPhase::Step, *moveX));
		}

		TEST_CASE("InputActionMap: actions are indexed by name and found case-sensitively")
		{
			const std::vector<InputActionDefinition> definitions = MakeDefinitions();
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());
			REQUIRE(actions->GetActionCount() == 2);
			// "Jump" sorts before "MoveX" whatever the definition order.
			CHECK(actions->GetDefinition(0).Name == "Jump");
			CHECK(actions->GetDefinition(1).Name == "MoveX");
			CHECK(actions->FindAction("Jump") == 0u);
			CHECK(actions->FindAction("MoveX") == 1u);
			CHECK_FALSE(actions->FindAction("jump").has_value());
			CHECK_FALSE(actions->FindAction("Crouch").has_value());

			const InputActionMap empty;
			CHECK(empty.GetActionCount() == 0);
			CHECK_FALSE(empty.FindAction("Jump").has_value());
		}

		TEST_CASE("InputActionMap: invalid definitions are reported together with their pointers")
		{
			const std::vector<InputActionDefinition> definitions = {
				{ .Name = "Jump", .Type = InputActionType::Button, .Bindings = { "Key.Spacebar" } },
				{ .Name = "Jump", .Type = InputActionType::Button, .Bindings = { "Key.Space" } },
				{ .Name = "Fire", .Type = InputActionType::Button, .Bindings = { "Gamepad.LeftX", "Gamepad.RightTrigger" } },
				{ .Name = "Move", .Type = InputActionType::Axis, .Gamepad = "Gamepad.South" },
				{ .Name = "Look", .Type = InputActionType::Axis, .Bindings = { "Key.L" } },
				{ .Name = "Use", .Type = InputActionType::Button, .Bindings = { "Key.E" }, .Invert = true },
				{ .Name = "", .Type = InputActionType::Button },
			};
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE_FALSE(actions.has_value());
			CHECK(actions.error().GetCode() == ErrorCode::Validation);

			std::vector<std::string> pointers;
			for (const ErrorIssue& issue : actions.error().GetIssues())
				pointers.push_back(issue.JsonPointer);
			const auto contains = [&pointers](std::string_view pointer)
			{
				return std::ranges::find(pointers, pointer) != pointers.end();
			};
			CHECK(contains("/Jump/Bindings/0"));
			CHECK(contains("/Fire/Bindings/0"));
			// M34: a trigger is a button binding; only the stick axis is refused.
			CHECK_FALSE(contains("/Fire/Bindings/1"));
			CHECK(contains("/Move/Gamepad"));
			CHECK(contains("/Look/Bindings"));
			CHECK(contains("/Use/Invert"));
			CHECK(pointers.size() >= 7); // also the duplicated "Jump" and the empty name
		}

		TEST_CASE("InputBinding: names parse case-insensitively and print canonically")
		{
			const std::array<std::pair<std::string_view, std::string_view>, 6> names = { {
				{ "Key.Space", "Key.Space" },
				{ "key.space", "Key.Space" },
				{ "MOUSE.LEFT", "Mouse.Left" },
				{ "Gamepad.South", "Gamepad.South" },
				{ "gamepad.lefty", "Gamepad.LeftY" },
				{ "Key.Keypad7", "Key.Keypad7" },
			} };
			for (const auto& [text, canonical] : names)
			{
				CAPTURE(std::string(text));
				const Result<InputBinding> binding = InputBinding::Parse(text);
				REQUIRE(binding.has_value());
				CHECK(binding->ToString() == canonical);
			}

			const Result<InputBinding> axis = InputBinding::Parse("Gamepad.LeftX");
			REQUIRE(axis.has_value());
			CHECK(std::holds_alternative<GamepadAxis>(axis->Target));
			const Result<InputBinding> button = InputBinding::Parse("Gamepad.South");
			REQUIRE(button.has_value());
			CHECK(std::holds_alternative<GamepadButton>(button->Target));

			const std::array<std::string_view, 6> invalid = { "Space", "Key.", "Key.None", "Keyboard.A", "Mouse.Button9", "" };
			for (const std::string_view text : invalid)
			{
				CAPTURE(std::string(text));
				const Result<InputBinding> binding = InputBinding::Parse(text);
				REQUIRE_FALSE(binding.has_value());
				CHECK(binding.error().GetCode() == ErrorCode::Validation);
			}
		}

		TEST_CASE("InputBinding: values outside the enumerations have no name")
		{
			CHECK(InputBinding{ .Target = Key::None }.ToString().empty());
			CHECK(InputBinding{ .Target = static_cast<Key>(33) }.ToString().empty());
			CHECK(InputBinding{ .Target = static_cast<MouseButton>(MouseButtonCount) }.ToString().empty());
			CHECK(InputBinding{ .Target = static_cast<GamepadAxis>(GamepadAxisCount) }.ToString().empty());
			CHECK(InputBinding{ .Target = GamepadAxis::RightTrigger }.ToString() == "Gamepad.RightTrigger");
		}

		TEST_CASE("InputActionMap: a gamepad that disconnects while a bound button is held releases the action")
		{
			const std::vector<InputActionDefinition> definitions = MakeDefinitions();
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());
			const std::optional<uint32_t> jump = actions->FindAction("Jump");
			REQUIRE(jump.has_value());

			// Gamepad buttons count on every connected gamepad, not only the first.
			InputState input;
			input.Inject(GamepadEvent{ .Gamepad = 3, .Kind = GamepadEventKind::Connected });
			input.Inject(GamepadEvent{ .Gamepad = 3, .Kind = GamepadEventKind::Button, .Button = GamepadButton::South, .Pressed = true });
			input.LatchStep();
			CHECK(actions->IsDown(input, InputPhase::Step, *jump));
			CHECK(actions->WasPressed(input, InputPhase::Step, *jump));

			input.Inject(GamepadEvent{ .Gamepad = 3, .Kind = GamepadEventKind::Disconnected });
			input.LatchStep();
			CHECK_FALSE(actions->IsDown(input, InputPhase::Step, *jump));
			CHECK(actions->WasReleased(input, InputPhase::Step, *jump));
		}

		TEST_CASE("InputActionMap: the button queries of an axis action ignore its gamepad axis")
		{
			const std::vector<InputActionDefinition> definitions = MakeDefinitions();
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());
			const std::optional<uint32_t> moveX = actions->FindAction("MoveX");
			REQUIRE(moveX.has_value());

			InputState input;
			MoveStick(input, 0, GamepadAxis::LeftX, 1.0f);
			input.LatchFrame();
			CHECK(actions->GetAxis(input, InputPhase::Frame, *moveX) == 1.0f);
			CHECK_FALSE(actions->IsDown(input, InputPhase::Frame, *moveX));
			CHECK_FALSE(actions->WasPressed(input, InputPhase::Frame, *moveX));
		}

		// M34 (Docs/Decisions/0049-m34-characters-input.md decision 5; World Tree's brief 10): attack and cast on the triggers.
		TEST_CASE("InputActionMap: a Button action bound to a trigger fires past 0.5 and releases only below 0.4")
		{
			const std::vector<InputActionDefinition> definitions = {
				{ .Name = "Attack", .Type = InputActionType::Button, .Bindings = { "Gamepad.RightTrigger", "Key.J" } },
				{ .Name = "Turn", .Type = InputActionType::Axis, .Positive = { "Gamepad.RightTrigger" }, .Negative = { "Gamepad.LeftTrigger" } },
			};
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE_MESSAGE(actions.has_value(), actions.error().ToString());
			const uint32_t attack = actions->FindAction("Attack").value_or(99);
			const uint32_t turn = actions->FindAction("Turn").value_or(99);
			InputState input;
			// The second gamepad: every connected gamepad counts, as for buttons.
			const auto pull = [&input](float value)
			{
				MoveStick(input, 1, GamepadAxis::RightTrigger, value);
				input.LatchStep();
			};

			pull(0.3f);
			CHECK_FALSE(actions->IsDown(input, InputPhase::Step, attack));
			pull(0.6f);
			CHECK(actions->IsDown(input, InputPhase::Step, attack));
			CHECK(actions->WasPressed(input, InputPhase::Step, attack));
			CHECK(actions->GetAxis(input, InputPhase::Step, attack) == 1.0f);
			CHECK(actions->GetAxis(input, InputPhase::Step, turn) == 1.0f);
			pull(0.45f);
			CHECK(actions->IsDown(input, InputPhase::Step, attack));
			CHECK_FALSE(actions->WasPressed(input, InputPhase::Step, attack));
			CHECK_FALSE(actions->WasReleased(input, InputPhase::Step, attack));
			pull(0.35f);
			CHECK_FALSE(actions->IsDown(input, InputPhase::Step, attack));
			CHECK(actions->WasReleased(input, InputPhase::Step, attack));
			CHECK(actions->GetAxis(input, InputPhase::Step, turn) == 0.0f);
		}

		TEST_CASE("InputActionMap: a stick axis in a button list is refused, naming it")
		{
			const std::vector<InputActionDefinition> definitions = {
				{ .Name = "Attack", .Type = InputActionType::Button, .Bindings = { "Gamepad.RightTrigger", "Gamepad.RightY" } },
				{ .Name = "Turn", .Type = InputActionType::Axis, .Positive = { "Gamepad.LeftX" } },
			};
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE_FALSE(actions.has_value());
			const std::vector<ErrorIssue>& issues = actions.error().GetIssues();
			REQUIRE(issues.size() == 2);
			CHECK(issues[0].JsonPointer == "/Attack/Bindings/1");
			CHECK(issues[0].Message.find("Gamepad.RightY") != std::string::npos);
			CHECK(issues[1].JsonPointer == "/Turn/Positive/0");
		}

		TEST_CASE("InputActionMap: an action index out of range asserts")
		{
			ENGINE_CHECK_DEATH("Platform/InputActionIndexOutOfRange", "Input action index 2 is out of range (2 actions)");
		}

		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3A): rebinding.
		TEST_CASE("InputActionMap: WithBindings replaces one action's bindings and keeps every action, index and type")
		{
			const std::vector<InputActionDefinition> definitions = MakeDefinitions();
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());
			const uint32_t jump = actions->FindAction("Jump").value_or(99);
			const uint32_t move = actions->FindAction("MoveX").value_or(99);

			// A binding is stored by its canonical name, whatever its case.
			const Result<InputActionMap> rebound =
				actions->WithBindings({ .Name = "Jump", .Type = InputActionType::Button, .Bindings = { "key.k", "GAMEPAD.lefttrigger" } });
			REQUIRE_MESSAGE(rebound.has_value(), rebound.error().ToString());
			CHECK(rebound->GetActionCount() == 2);
			CHECK(rebound->FindAction("Jump") == jump);
			CHECK(rebound->FindAction("MoveX") == move);
			CHECK(rebound->GetDefinition(jump).Type == InputActionType::Button);
			CHECK(rebound->GetDefinition(jump).Bindings == std::vector<std::string>{ "Key.K", "Gamepad.LeftTrigger" });
			CHECK(rebound->GetDefinition(move) == actions->GetDefinition(move));
			// The original is a value: unchanged.
			CHECK(actions->GetDefinition(jump).Bindings == definitions[1].Bindings);

			// The new bindings drive the action, the old ones no longer do.
			InputState input;
			Press(input, Key::K);
			input.LatchStep();
			CHECK(rebound->IsDown(input, InputPhase::Step, jump));
			CHECK(rebound->WasPressed(input, InputPhase::Step, jump));
			CHECK_FALSE(actions->IsDown(input, InputPhase::Step, jump));
			Release(input, Key::K);
			Press(input, Key::Space);
			input.LatchStep();
			CHECK_FALSE(rebound->IsDown(input, InputPhase::Step, jump));
			CHECK(actions->IsDown(input, InputPhase::Step, jump));

			// An Axis action takes its Positive, Negative, Gamepad and Invert.
			const Result<InputActionMap> axis = rebound->WithBindings(
				{ .Name = "MoveX", .Type = InputActionType::Axis, .Positive = { "Key.L" }, .Negative = {}, .Gamepad = "gamepad.rightx", .Invert = true });
			REQUIRE_MESSAGE(axis.has_value(), axis.error().ToString());
			CHECK(axis->GetDefinition(move)
				== InputActionDefinition{ .Name = "MoveX", .Type = InputActionType::Axis, .Positive = { "Key.L" }, .Gamepad = "Gamepad.RightX", .Invert = true });
			CHECK(axis->GetDefinition(jump) == rebound->GetDefinition(jump));
			Press(input, Key::L);
			MoveStick(input, 0, GamepadAxis::RightX, 1.0f);
			input.LatchStep();
			// Inverted, the stick's -1 outweighs nothing: the key's +1 and the stick's -1 tie, and the key value wins.
			CHECK(axis->GetAxis(input, InputPhase::Step, move) == 1.0f);
			Release(input, Key::L);
			input.LatchStep();
			CHECK(axis->GetAxis(input, InputPhase::Step, move) == -1.0f);
		}

		TEST_CASE("InputActionMap: WithBindings refuses what Create refuses, another type and a list over 32, naming the binding")
		{
			const std::vector<InputActionDefinition> definitions = MakeDefinitions();
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());

			const Result<InputActionMap> unknown = actions->WithBindings({ .Name = "Dash", .Bindings = { "Key.D" } });
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::NotFound);
			CHECK(unknown.error().GetMessageText().contains("INPUT_UNKNOWN_ACTION"));

			struct Row
			{
				InputActionDefinition Definition;
				std::string Pointer;
				std::string Named;
			};
			std::vector<std::string> tooMany;
			for (int index = 0; index < 33; ++index)
				tooMany.push_back(index % 2 == 0 ? "Key.A" : "Key.B");
			const std::vector<Row> rows = {
				{ { .Name = "Jump", .Type = InputActionType::Axis, .Positive = { "Key.K" } }, "/Jump/Type", "type" },
				{ { .Name = "Jump", .Bindings = { "Key.Space", "Key.Nope" } }, "/Jump/Bindings/1", "Key.Nope" },
				{ { .Name = "Jump", .Bindings = { "Gamepad.LeftY" } }, "/Jump/Bindings/0", "Gamepad.LeftY" },
				{ { .Name = "Jump", .Bindings = { "Space" } }, "/Jump/Bindings/0", "Space" },
				{ { .Name = "Jump", .Positive = { "Key.K" } }, "/Jump/Positive", "Positive" },
				{ { .Name = "MoveX", .Type = InputActionType::Axis, .Gamepad = "Gamepad.South" }, "/MoveX/Gamepad", "Gamepad.South" },
				{ { .Name = "MoveX", .Type = InputActionType::Axis, .Bindings = { "Key.K" } }, "/MoveX/Bindings", "Bindings" },
				{ { .Name = "Jump", .Bindings = tooMany }, "/Jump/Bindings", "33" },
			};
			for (const Row& row : rows)
			{
				CAPTURE(row.Pointer);
				const Result<InputActionMap> refused = actions->WithBindings(row.Definition);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::Validation);
				const std::vector<ErrorIssue>& issues = refused.error().GetIssues();
				REQUIRE_FALSE(issues.empty());
				CHECK(issues[0].JsonPointer == row.Pointer);
				CHECK(refused.error().ToString().contains(row.Named));
			}
			// Exactly 32 names is a rebinding's limit, not over it.
			tooMany.pop_back();
			CHECK(actions->WithBindings({ .Name = "Jump", .Bindings = tooMany }).has_value());
			// Create caps no list: a project's own longer list stays valid.
			tooMany.push_back("Key.C");
			CHECK(InputActionMap::Create(std::vector<InputActionDefinition>{ { .Name = "Jump", .Bindings = tooMany } }).has_value());
		}

		TEST_CASE("InputActionMap: FindActionsUsing lists the actions that bind a control, in name order")
		{
			const std::vector<InputActionDefinition> definitions = {
				{ .Name = "Zoom", .Type = InputActionType::Axis, .Positive = { "Key.F" }, .Gamepad = "Gamepad.LeftTrigger" },
				{ .Name = "Fire", .Bindings = { "Key.F", "Gamepad.RightTrigger" } },
				{ .Name = "Aim", .Bindings = { "Gamepad.LeftTrigger" } },
				{ .Name = "MoveX", .Type = InputActionType::Axis, .Negative = { "key.f" }, .Gamepad = "Gamepad.LeftX" },
				{ .Name = "Jump", .Bindings = { "Key.Space" } },
			};
			const Result<InputActionMap> actions = InputActionMap::Create(definitions);
			REQUIRE(actions.has_value());
			const auto names = [&actions](std::string_view control)
			{
				std::vector<std::string> found;
				for (const uint32_t action : actions->FindActionsUsing(InputBinding::Parse(control).value_or(InputBinding{})))
					found.push_back(actions->GetDefinition(action).Name);
				return found;
			};
			CHECK(names("Key.F") == std::vector<std::string>{ "Fire", "MoveX", "Zoom" });
			// A trigger in a button list and as an Axis action's Gamepad is one control.
			CHECK(names("Gamepad.LeftTrigger") == std::vector<std::string>{ "Aim", "Zoom" });
			CHECK(names("Gamepad.LeftX") == std::vector<std::string>{ "MoveX" });
			CHECK(names("Key.Space") == std::vector<std::string>{ "Jump" });
			CHECK(names("Mouse.Left").empty());
		}

		TEST_CASE("InputBinding: FindPressedControl names the first control pressed in the view, in canonical order and by device")
		{
			const auto pressed = [](const InputState& input, std::optional<InputDevice> device = std::nullopt)
			{
				const std::optional<InputBinding> found = FindPressedControl(input, InputPhase::Step, device);
				return found.has_value() ? found->ToString() : std::string("none");
			};
			InputState input;
			input.LatchStep();
			CHECK(pressed(input) == "none");

			// Keys come first, in Key order; then mouse buttons; then gamepad buttons, triggers and sticks.
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Connected });
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::RightY, .Value = -0.6f });
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::RightTrigger, .Value = 0.9f });
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Button, .Button = GamepadButton::North, .Pressed = true });
			input.Inject(MouseButtonEvent{ .Button = MouseButton::Right });
			Press(input, Key::Z);
			Press(input, Key::B);
			input.LatchStep();
			CHECK(pressed(input) == "Key.B");
			CHECK(pressed(input, InputDevice::Key) == "Key.B");
			CHECK(pressed(input, InputDevice::Mouse) == "Mouse.Right");
			CHECK(pressed(input, InputDevice::Gamepad) == "Gamepad.North");
			// The frame view has latched nothing yet.
			CHECK_FALSE(FindPressedControl(input, InputPhase::Frame).has_value());

			// Edges last one latch: held keys and buttons are no press, the trigger neither; a held stick still is.
			input.LatchStep();
			CHECK(pressed(input) == "Gamepad.RightY");
			CHECK(pressed(input, InputDevice::Key) == "none");
			CHECK(pressed(input, InputDevice::Mouse) == "none");

			// A trigger's press edge comes before the sticks.
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::RightTrigger, .Value = 0.0f });
			input.LatchStep();
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::LeftTrigger, .Value = 0.7f });
			input.LatchStep();
			CHECK(pressed(input, InputDevice::Gamepad) == "Gamepad.LeftTrigger");

			// A stick under the threshold is no press; at it, it is.
			input.LatchStep();
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::RightY, .Value = 0.49f });
			input.LatchStep();
			CHECK(pressed(input) == "none");
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::LeftX, .Value = PressedStickThreshold });
			input.LatchStep();
			CHECK(pressed(input) == "Gamepad.LeftX");
			// A disconnected gamepad presses nothing.
			input.Inject(GamepadEvent{ .Gamepad = 2, .Kind = GamepadEventKind::Disconnected });
			input.LatchStep();
			CHECK(pressed(input) == "none");
		}
	}

}
