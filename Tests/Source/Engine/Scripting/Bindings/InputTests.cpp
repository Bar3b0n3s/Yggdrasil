#include "TestsPCH.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

#include "Engine/Platform/Events.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlayInput.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ExpectLog.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	namespace Test {

		// M63: a play session of `compiler`'s scene whose project has Fire (Button: Key.F), Jump (Button: Key.Space) and MoveX
		// (Axis: D, A and the left stick's X).
		static Scope<PlaySession> MakeRebindingSession(ScriptTestFixture& compiler)
		{
			const auto document = SceneSerializer::ToJson(compiler.GetScene());
			REQUIRE(document.has_value());
			PlaySessionSpecification specification;
			specification.Registry = &compiler.GetTypes();
			specification.Assets = &compiler.GetAssetManager();
			specification.ScriptSchemas = compiler.GetSchemaSnapshot();
			specification.Project.Scripting.PauseOnError = false;
			specification.Project.Input.Actions["Fire"].Bindings = { "Key.F" };
			specification.Project.Input.Actions["Jump"].Bindings = { "Key.Space" };
			InputActionSettings& moveX = specification.Project.Input.Actions["MoveX"];
			moveX.Type = InputActionSettings::ActionType::Axis;
			moveX.Positive = { "Key.D" };
			moveX.Negative = { "Key.A" };
			moveX.Gamepad = "Gamepad.LeftX";
			specification.Serial = 1;
			auto session = PlaySession::Create(specification, *document);
			REQUIRE_MESSAGE(session.has_value(), (session ? "" : session.error().ToString()));
			(*session)->SetExtractionEnabled(false);
			return std::move(*session);
		}

		static void RunInputNamesCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			REQUIRE(fixture.Start().has_value());
			for (size_t i = 0; i < KeyCodeCount; ++i)
			{
				const auto key = static_cast<Key>(i);
				const auto name = KeyToString(key);
				if (name.empty())
					continue;
				CAPTURE(name);
				fixture.Input.Inject(KeyEvent{ .KeyCode = key });
				fixture.Input.LatchStep();
				const auto result = fixture.Evaluate(std::format("return Input.IsKeyDown(\"{}\") and Input.IsKeyPressed(\"{}\")", name, name));
				REQUIRE(result.has_value());
				CHECK(result->Value.Get() == Json(true));
			}
			const auto result = fixture.Evaluate(R"(
for _, button in {"Left", "Right", "Middle", "Button4", "Button5", "Button6", "Button7", "Button8"} do
	assert(not Input.IsMouseButtonDown(button))
	assert(not Input.IsMouseButtonPressed(button))
	assert(not Input.IsMouseButtonReleased(button))
end
for _, button in {"South", "East", "West", "North", "LeftBumper", "RightBumper", "Back", "Start", "Guide", "LeftThumb", "RightThumb", "DPadUp", "DPadRight", "DPadDown", "DPadLeft"} do
	assert(not Input.IsGamepadButtonDown(3, button))
end
for _, axis in {"LeftX", "LeftY", "RightX", "RightY", "LeftTrigger", "RightTrigger"} do
	assert(Input.GetGamepadAxis(3, axis) == 0)
end
return true
)");
			REQUIRE(result.has_value());
			CHECK(result->Value.Get() == Json(true));
			const auto snapshot = fixture.GetApi().GetCoverage(mode);
			REQUIRE(snapshot);
			snapshots.push_back(*snapshot);
		}

		void RunInputBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			RunInputNamesCoverage(mode, snapshots);
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			fixture.Input.Inject(KeyEvent{ .KeyCode = Key::Space });
			fixture.Input.Inject(MouseButtonEvent{});
			fixture.Input.Inject(MouseMoveEvent{ .Position = glm::vec2(10.0f, 20.0f) });
			fixture.Input.Inject(MouseMoveEvent{ .Position = glm::vec2(13.0f, 25.0f) });
			fixture.Input.Inject(MouseScrollEvent{ .Offset = glm::vec2(-2.0f, 4.0f) });
			fixture.Input.Inject(GamepadEvent{ .Gamepad = 1, .Kind = GamepadEventKind::Connected });
			fixture.Input.Inject(GamepadEvent{ .Gamepad = 1, .Kind = GamepadEventKind::Button, .Button = GamepadButton::South, .Pressed = true });
			fixture.Input.Inject(GamepadEvent{ .Gamepad = 1, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::LeftY, .Value = 0.75f });
			fixture.Input.LatchStep();
			fixture.Actions.emplace("Move", ScriptActionState{ .Down = true, .Pressed = true, .Released = false, .Axis = -0.5f });
			REQUIRE(fixture.Start().has_value());
			const auto step = fixture.Evaluate(R"(
assert(Input.IsKeyDown("Space") and Input.IsKeyPressed("space") and not Input.IsKeyReleased("SPACE"))
assert(Input.IsMouseButtonDown("Left") and Input.IsMouseButtonPressed("Left") and not Input.IsMouseButtonReleased("Left"))
assert(Input.GetMousePosition() == vector.create(13, 25, 0))
assert(Input.GetMouseDelta() == vector.create(3, 5, 0))
assert(Input.GetScrollDelta() == vector.create(-2, 4, 0))
assert(Input.IsActionDown("Move") and Input.IsActionPressed("Move") and not Input.IsActionReleased("Move"))
assert(Input.GetAxis("Move") == -0.5)
assert(Input.IsGamepadConnected(1) and not Input.IsGamepadConnected(0))
assert(Input.IsGamepadButtonDown(1, "South") and Input.GetGamepadAxis(1, "LeftY") == 0.75)
-- A host without a play session latches no text (IScriptHost::GetText's default); the session's case reads typed text.
assert(Input.GetText() == "")
-- M28: nor does it take or latch signals (IScriptHost::PostSignal's and WasSignalled's defaults); the session's cases do.
assert(not pcall(Input.PostSignal, "Slow"))
assert(not Input.WasSignalled("Slow"))
-- M63: nor has it actions to rebind or a player's file (IScriptHost's defaults); the session's cases rebind. The pressed
-- control reads the latched view whatever the host.
assert(#Input.GetActions() == 0)
assert(not pcall(Input.GetBindings, "Move"))
assert(not pcall(Input.SetBindings, "Move", {}))
assert(not pcall(Input.ResetBindings))
assert(#Input.FindBindingConflicts("Key.Space") == 0)
assert(Input.GetPressedControl() == "Key.Space")
assert(Input.GetPressedControl("Key") == "Key.Space" and Input.GetPressedControl("Mouse") == "Mouse.Left")
assert(Input.GetPressedControl("Gamepad") == "Gamepad.South")
local saved, reason = Input.SaveBindings()
assert(saved == false and type(reason) == "string")
assert(not pcall(Input.GetBindingsLoadError))
-- Nor does it keep rumble requests or drive a pad (IScriptHost's defaults); the session's cases do.
assert(not pcall(Input.SetGamepadRumble, 0, 1, 1, 1))
assert(not pcall(Input.StopGamepadRumble))
assert(Input.GetGamepadRumble(0) == nil)
assert(not Input.IsGamepadRumbleSupported(0))
for _, mode in {"Normal", "Hidden", "Locked"} do
	Input.SetCursorMode(mode)
	assert(Input.GetCursorMode() == mode)
end
return true
)");
			REQUIRE(step.has_value());
			CHECK(step->Value.Get() == Json(true));
			fixture.Input.LatchStep();
			const auto nextStep = fixture.Evaluate("return Input.IsKeyDown('Space') and not Input.IsKeyPressed('Space') and Input.GetMouseDelta() == vector.zero and Input.GetScrollDelta() == vector.zero");
			REQUIRE(nextStep.has_value());
			CHECK(nextStep->Value.Get() == Json(true));
			fixture.Frame.Phase = InputPhase::Frame;
			fixture.Input.LatchFrame();
			const auto frame = fixture.Evaluate("return Input.IsKeyPressed('Space') and Input.IsMouseButtonPressed('Left') and Input.GetMouseDelta() == vector.create(3, 5, 0)");
			REQUIRE(frame.has_value());
			CHECK(frame->Value.Get() == Json(true));
			fixture.Input.Inject(KeyEvent{ .KeyCode = Key::Space, .Action = ButtonAction::Released });
			fixture.Input.Inject(MouseButtonEvent{ .Action = ButtonAction::Released });
			fixture.Input.Inject(GamepadEvent{ .Gamepad = 1, .Kind = GamepadEventKind::Disconnected });
			fixture.Input.LatchFrame();
			const auto released = fixture.Evaluate("return Input.IsKeyReleased('Space') and Input.IsMouseButtonReleased('Left') and not Input.IsKeyDown('Space') and not Input.IsGamepadConnected(1) and not Input.IsGamepadButtonDown(1, 'South') and Input.GetGamepadAxis(1, 'LeftY') == 0");
			REQUIRE(released.has_value());
			CHECK(released->Value.Get() == Json(true));
			const auto coverage = fixture.GetApi().GetCoverage(mode);
			REQUIRE(coverage.has_value());
			for (const auto& counter : coverage->Members)
				if (counter.Owner == "Input")
				{
					CAPTURE(counter.Member);
					CHECK(counter.Calls > 0);
				}
			const auto snapshot = fixture.GetApi().GetCoverage(mode);
			REQUIRE(snapshot);
			snapshots.push_back(*snapshot);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("InputBindings: physical and injected state obey independent phase latches")
		{
			std::vector<ScriptApiCoverage> snapshots;
			Test::RunInputBindingsCoverage(RunModes::Editor, snapshots);
		}

		TEST_CASE("InputBindings: every named device value matches the authoritative input table")
		{
			std::vector<ScriptApiCoverage> snapshots;
			Test::RunInputNamesCoverage(RunModes::Editor, snapshots);
		}

		TEST_CASE("InputBindings: invalid names indices and read-only cursor changes are refused")
		{
			for (const bool readOnly : { false, true })
			{
				Test::ScriptTestFixture fixture({ .ReadOnly = readOnly });
				REQUIRE(fixture.Start().has_value());
				const auto result = fixture.Evaluate(R"(
assert(not pcall(Input.IsKeyDown, "None") and not pcall(Input.IsKeyDown, 32))
assert(not pcall(Input.IsMouseButtonDown, "Wrong"))
assert(not pcall(Input.IsGamepadButtonDown, 0, "Wrong"))
assert(not pcall(Input.GetGamepadAxis, 0, "Wrong"))
for _, index in {-1, 4, 0.5, math.huge, 0/0, "0"} do
	assert(not pcall(Input.IsGamepadConnected, index))
	assert(not pcall(Input.IsGamepadButtonDown, index, "South"))
	assert(not pcall(Input.GetGamepadAxis, index, "LeftX"))
end
local ok, message = pcall(Input.GetAxis, "Missing")
assert(not ok and string.find(message, "INPUT_UNKNOWN_ACTION", 1, true))
assert(not pcall(Input.SetCursorMode, "Wrong"))
return Input.GetCursorMode() == "Normal"
)");
				REQUIRE(result.has_value());
				CHECK(result->Value.Get() == Json(true));
				if (readOnly)
				{
					const auto refused = fixture.Evaluate("return not pcall(Input.SetCursorMode, 'Locked')");
					REQUIRE(refused.has_value());
					CHECK(refused->Value.Get() == Json(true));
				}
				CHECK(fixture.Cursor == CursorMode::Normal);
				CHECK(fixture.ExternalMutations.empty());
			}
		}

		TEST_CASE("InputBindings: a real play session serves configured actions by phase and names unknown actions with a hint")
		{
			// The production host (PlaySession::State::GetAction), not the fixture's stand-in.
			Test::ScriptTestFixture compiler;
			const AssetHandle script(470);
			REQUIRE(compiler.AddScript(script, "Assets/Scripts/ActionProbe.luau", R"(local T = {}
function T:OnCreate() self.Log = {} end
function T:OnFixedUpdate()
	table.insert(self.Log, string.format("fixed %d %s %s %s %.2f", Time.GetTick(), tostring(Input.IsActionDown("Jump")),
		tostring(Input.IsActionPressed("Jump")), tostring(Input.IsActionReleased("Jump")), Input.GetAxis("Move")))
end
function T:OnUpdate()
	table.insert(self.Log, string.format("frame %s %s %s", tostring(Input.IsActionDown("Jump")), tostring(Input.IsActionPressed("Jump")),
		tostring(Input.IsActionReleased("Jump"))))
end
return Script.Define("ActionProbe", T))"));
			ScriptSlot component;
			component.Script.SetHandle(script);
			const UUID probe = compiler.GetScene().CreateEntity("Probe").GetUUID();
			compiler.GetScene().FindEntityByID(probe).AddComponent<ScriptComponent>(ScriptComponent{ { component } });
			const auto document = SceneSerializer::ToJson(compiler.GetScene());
			REQUIRE(document.has_value());
			PlaySessionSpecification specification;
			specification.Registry = &compiler.GetTypes();
			specification.Assets = &compiler.GetAssetManager();
			specification.ScriptSchemas = compiler.GetSchemaSnapshot();
			specification.Project.Scripting.PauseOnError = false;
			specification.Project.Input.Actions["Jump"] = {};
			specification.Project.Input.Actions["Move"].Type = InputActionSettings::ActionType::Axis;
			specification.Serial = 1;
			auto session = PlaySession::Create(specification, *document);
			REQUIRE_MESSAGE(session.has_value(), (session ? "" : session.error().ToString()));
			PlayInput& input = (*session)->GetInput();
			REQUIRE(input.Queue(0, { .Type = PlayInputEventType::Action, .Name = "Jump", .State = PlayInputEventState::Down }));
			REQUIRE(input.Queue(0, { .Type = PlayInputEventType::Action, .Name = "Move", .HasValue = true, .Value = 0.5f }));
			REQUIRE(input.Queue(2, { .Type = PlayInputEventType::Action, .Name = "Jump", .State = PlayInputEventState::Up }));
			for (int tick = 0; tick < 3; ++tick)
				(*session)->Tick();
			const auto path = VfsPath::Parse("project://Assets/Tests/ActionProbe.luau");
			REQUIRE(path.has_value());
			const auto log = (*session)->GetScripts()->Evaluate("return table.concat(self.Log, '|')", *path, probe);
			REQUIRE_MESSAGE(log.has_value(), (log ? "" : log.error().ToString()));
			CHECK(log->Value.Get() == Json("fixed 0 true true false 0.50|frame true true false|"
										   "fixed 1 true false false 0.50|frame true false false|"
										   "fixed 2 false false true 0.50|frame false false true"));
			// An unknown name raises the located INPUT_UNKNOWN_ACTION error with the host's did-you-mean hint.
			Test::ExpectLog expected(LogLevel::Error, "INPUT_UNKNOWN_ACTION: no action 'Jmup'");
			// The evaluation's failure is its caller's (ADR 0038, friction F01), which the session's script errors never list.
			std::optional<ScriptError> failure;
			const auto unknown = (*session)->GetScripts()->Evaluate("local value = 1\nreturn Input.IsActionDown('Jmup')", *path, std::nullopt, {}, &failure);
			REQUIRE_FALSE(unknown.has_value());
			CHECK(expected.GetMatchCount() == 1);
			CHECK((*session)->GetScriptErrors().GetErrors().empty());
			REQUIRE(failure.has_value());
			CHECK(failure->Line == 2);
			CHECK(failure->Script == "Assets/Tests/ActionProbe.luau");
			CHECK(failure->Message.find("Input.IsActionDown: ") != std::string::npos);
			CHECK(failure->Message.find("Jump") != std::string::npos);
		}

		// C22.3 (Docs/Decisions/0033-m22-contract.md decision 46; stream T, which registers Input.GetText over
		// IScriptHost::GetText and overrides that in the play session's host): the text latch read by scripts, the tick's
		// characters in the step and the frame's in OnUpdate.
		TEST_CASE("InputBindings: GetText reads the tick's committed characters in the step and the frame's in OnUpdate")
		{
			Test::ScriptTestFixture compiler;
			const AssetHandle script(471);
			REQUIRE(compiler.AddScript(script, "Assets/Scripts/TextProbe.luau", R"(local T = {}
function T:OnCreate() self.Log = {} end
function T:OnFixedUpdate() table.insert(self.Log, "fixed " .. Time.GetTick() .. " [" .. Input.GetText() .. "]") end
function T:OnUpdate() table.insert(self.Log, "frame [" .. Input.GetText() .. "]") end
return Script.Define("TextProbe", T))"));
			ScriptSlot component;
			component.Script.SetHandle(script);
			const UUID probe = compiler.GetScene().CreateEntity("Probe").GetUUID();
			compiler.GetScene().FindEntityByID(probe).AddComponent<ScriptComponent>(ScriptComponent{ { component } });
			const auto document = SceneSerializer::ToJson(compiler.GetScene());
			REQUIRE(document.has_value());
			PlaySessionSpecification specification;
			specification.Registry = &compiler.GetTypes();
			specification.Assets = &compiler.GetAssetManager();
			specification.ScriptSchemas = compiler.GetSchemaSnapshot();
			specification.Project.Scripting.PauseOnError = false;
			specification.Serial = 1;
			auto session = PlaySession::Create(specification, *document);
			REQUIRE_MESSAGE(session.has_value(), (session ? "" : session.error().ToString()));
			PlayInput& input = (*session)->GetInput();
			REQUIRE(input.Queue(0, { .Type = PlayInputEventType::Text, .Text = "ab" }));
			REQUIRE(input.Queue(2, { .Type = PlayInputEventType::Text, .Text = "c" }));
			for (int tick = 0; tick < 3; ++tick)
				(*session)->Tick();
			const auto path = VfsPath::Parse("project://Assets/Tests/TextProbe.luau");
			REQUIRE(path.has_value());
			const auto log = (*session)->GetScripts()->Evaluate("return table.concat(self.Log, '|')", *path, probe);
			REQUIRE_MESSAGE(log.has_value(), (log ? "" : log.error().ToString()));
			CHECK(log->Value.Get() == Json("fixed 0 [ab]|frame [ab]|fixed 1 []|frame []|fixed 2 [c]|frame [c]"));
		}

		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3H): rebinding through the play session's host.
		TEST_CASE("InputBindings: GetActions, GetBindings and SetBindings read and replace an action's bindings, and FindBindingConflicts names the others")
		{
			Test::ScriptTestFixture compiler;
			Scope<PlaySession> session = Test::MakeRebindingSession(compiler);
			const auto result = session->GetScripts()->Evaluate(R"(
local actions = Input.GetActions()
assert(#actions == 3 and actions[1] == "Fire" and actions[2] == "Jump" and actions[3] == "MoveX")
local jump = Input.GetBindings("Jump")
assert(jump.Type == "Button" and #jump.Bindings == 1 and jump.Bindings[1] == "Key.Space")
assert(#jump.Positive == 0 and #jump.Negative == 0 and jump.Gamepad == "" and jump.Invert == false)
local move = Input.GetBindings("MoveX")
assert(move.Type == "Axis" and #move.Bindings == 0 and move.Positive[1] == "Key.D" and move.Negative[1] == "Key.A")
assert(move.Gamepad == "Gamepad.LeftX" and move.Invert == false)
-- A rebinding reads back by canonical names; a member left out keeps its value.
Input.SetBindings("Jump", { Bindings = { "key.k", "Gamepad.South" } })
jump = Input.GetBindings("Jump")
assert(#jump.Bindings == 2 and jump.Bindings[1] == "Key.K" and jump.Bindings[2] == "Gamepad.South")
Input.SetBindings("MoveX", { Invert = true, Negative = {} })
move = Input.GetBindings("MoveX")
assert(move.Invert and move.Positive[1] == "Key.D" and #move.Negative == 0 and move.Gamepad == "Gamepad.LeftX")
-- Conflicts: the other actions using a control, sorted; a trigger counts as a button and as an axis.
local conflicts = Input.FindBindingConflicts("Key.F")
assert(#conflicts == 1 and conflicts[1] == "Fire")
assert(#Input.FindBindingConflicts("Key.F", "Fire") == 0)
Input.SetBindings("Fire", { Bindings = { "Key.K", "Gamepad.LeftTrigger" } })
Input.SetBindings("MoveX", { Gamepad = "Gamepad.LeftTrigger" })
conflicts = Input.FindBindingConflicts("key.k")
assert(#conflicts == 2 and conflicts[1] == "Fire" and conflicts[2] == "Jump")
conflicts = Input.FindBindingConflicts("Gamepad.LeftTrigger", "Jump")
assert(#conflicts == 2 and conflicts[1] == "Fire" and conflicts[2] == "MoveX")
-- One action, then every one, back to the project's.
Input.ResetBindings("Fire")
assert(Input.GetBindings("Fire").Bindings[1] == "Key.F")
Input.ResetBindings()
assert(Input.GetBindings("Jump").Bindings[1] == "Key.Space" and not Input.GetBindings("MoveX").Invert)
Input.SetBindings("Jump", { Bindings = { "Key.K" } })
return true
)",
				{});
			REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error().ToString()));
			CHECK(result->Value.Get() == Json(true));
			// The new key drives the action, the old one no longer does.
			PlayInput& input = session->GetInput();
			const uint32_t jump = input.GetActions().FindAction("Jump").value_or(0);
			REQUIRE(input.Queue(input.GetNextTick(), { .Type = PlayInputEventType::KeyInput, .State = PlayInputEventState::Tap, .KeyCode = Key::Space }));
			session->Tick();
			CHECK_FALSE(input.WasActionPressed(InputPhase::Step, jump));
			REQUIRE(input.Queue(input.GetNextTick(), { .Type = PlayInputEventType::KeyInput, .State = PlayInputEventState::Tap, .KeyCode = Key::K }));
			session->Tick();
			CHECK(input.WasActionPressed(InputPhase::Step, jump));
		}

		TEST_CASE("InputBindings: an unknown action, a malformed or misplaced binding and a frame-phase rebinding raise and change nothing")
		{
			Test::ScriptTestFixture compiler;
			const AssetHandle script(472);
			REQUIRE(compiler.AddScript(script, "Assets/Scripts/Rebinder.luau", R"(local T = {}
function T:OnCreate() self.Log = {} end
function T:OnFixedUpdate()
	if Time.GetTick() == 0 then
		Input.SetBindings("Fire", { Bindings = { "Key.G" } })
		table.insert(self.Log, "fixed")
	end
end
function T:OnUpdate()
	if #self.Log == 1 then
		local ok, message = pcall(Input.SetBindings, "Jump", { Bindings = { "Key.K" } })
		table.insert(self.Log, "update " .. tostring(ok) .. " " .. tostring(string.find(tostring(message), "OnFixedUpdate", 1, true) ~= nil))
		table.insert(self.Log, "reset " .. tostring((pcall(Input.ResetBindings))))
	end
end
return Script.Define("Rebinder", T))"));
			ScriptSlot component;
			component.Script.SetHandle(script);
			const UUID probe = compiler.GetScene().CreateEntity("Probe").GetUUID();
			compiler.GetScene().FindEntityByID(probe).AddComponent<ScriptComponent>(ScriptComponent{ { component } });
			Scope<PlaySession> session = Test::MakeRebindingSession(compiler);
			session->Tick();
			const auto path = VfsPath::Parse("project://Assets/Tests/Rebinder.luau");
			REQUIRE(path.has_value());
			const auto log = session->GetScripts()->Evaluate("return table.concat(self.Log, '|')", *path, probe);
			REQUIRE_MESSAGE(log.has_value(), (log ? "" : log.error().ToString()));
			// The fixed step rebinds; OnUpdate's rebinding and reset raise, naming where to make them, and change nothing.
			CHECK(log->Value.Get() == Json("fixed|update false true|reset false"));
			const InputActionMap& actions = session->GetInput().GetActions();
			CHECK(actions.GetDefinition(actions.FindAction("Fire").value_or(0)).Bindings == std::vector<std::string>{ "Key.G" });
			CHECK(actions.GetDefinition(actions.FindAction("Jump").value_or(0)).Bindings == std::vector<std::string>{ "Key.Space" });

			const auto refusals = session->GetScripts()->Evaluate(R"(
local function refused(f, ...)
	local ok, message = pcall(f, ...)
	assert(not ok)
	return tostring(message)
end
local function names(text, part) return string.find(text, part, 1, true) ~= nil end
assert(names(refused(Input.GetBindings, "Jmup"), "INPUT_UNKNOWN_ACTION"))
assert(names(refused(Input.GetBindings, "Jmup"), "Jump"))
assert(names(refused(Input.SetBindings, "Dash", { Bindings = { "Key.D" } }), "INPUT_UNKNOWN_ACTION"))
assert(names(refused(Input.ResetBindings, "Dash"), "INPUT_UNKNOWN_ACTION"))
assert(names(refused(Input.SetBindings, "Jump", { Positive = { "Key.K" } }), "Positive"))
assert(names(refused(Input.SetBindings, "Jump", { Bindings = { "Gamepad.LeftX" } }), "Gamepad.LeftX"))
assert(names(refused(Input.SetBindings, "Jump", { Bindings = { "Key.K", "Space" } }), "Space"))
assert(names(refused(Input.SetBindings, "MoveX", { Gamepad = "Gamepad.South" }), "Gamepad.South"))
assert(names(refused(Input.SetBindings, "Jump", { Bindings = { 1 } }), "expected string"))
assert(names(refused(Input.SetBindings, "Jump", { Bindings = "Key.K" }), "expected table"))
assert(names(refused(Input.SetBindings, "Jump", { Invert = 1 }), "expected boolean"))
assert(names(refused(Input.SetBindings, "Jump", { Bindings = { string.rep("K", 100) } }), "longer"))
local many = {}
for index = 1, 33 do many[index] = "Key.K" end
assert(names(refused(Input.SetBindings, "Jump", { Bindings = many }), "33"))
assert(names(refused(Input.SetBindings, "Jump", "Key.K"), "table"))
assert(names(refused(Input.FindBindingConflicts, "Key.Nope"), "Key.Nope"))
assert(names(refused(Input.FindBindingConflicts, "Key.F", "Dash"), "INPUT_UNKNOWN_ACTION"))
assert(names(refused(Input.FindBindingConflicts, string.rep("K", 100)), "longer"))
assert(names(refused(Input.GetPressedControl, "Joystick"), "Joystick"))
local jump = Input.GetBindings("Jump")
return #jump.Bindings == 1 and jump.Bindings[1] == "Key.Space" and Input.GetBindings("MoveX").Gamepad == "Gamepad.LeftX"
)",
				{});
			REQUIRE_MESSAGE(refusals.has_value(), (refusals ? "" : refusals.error().ToString()));
			CHECK(refusals->Value.Get() == Json(true));
		}

		TEST_CASE("InputBindings: GetPressedControl reads this phase's first pressed control, by device")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start().has_value());
			const auto read = [&fixture]()
			{
				const auto result = fixture.Evaluate(R"(
local function show(value) return value or "nil" end
return table.concat({ show(Input.GetPressedControl()), show(Input.GetPressedControl("Key")), show(Input.GetPressedControl("Mouse")),
	show(Input.GetPressedControl("Gamepad")) }, " ")
)");
				REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error().ToString()));
				return result->Value.Get();
			};
			CHECK(read() == Json("nil nil nil nil"));
			fixture.Input.Inject(GamepadEvent{ .Gamepad = 1, .Kind = GamepadEventKind::Connected });
			fixture.Input.Inject(GamepadEvent{ .Gamepad = 1, .Kind = GamepadEventKind::Button, .Button = GamepadButton::East, .Pressed = true });
			fixture.Input.Inject(MouseButtonEvent{ .Button = MouseButton::Middle });
			fixture.Input.LatchStep();
			// The step view has the presses; the frame view latches them only at its own latch.
			CHECK(read() == Json("Mouse.Middle nil Mouse.Middle Gamepad.East"));
			fixture.Frame.Phase = InputPhase::Frame;
			CHECK(read() == Json("nil nil nil nil"));
			fixture.Input.Inject(KeyEvent{ .KeyCode = Key::Escape });
			fixture.Input.LatchFrame();
			CHECK(read() == Json("Key.Escape Key.Escape Mouse.Middle Gamepad.East"));
			// A held stick past 0.5 is reported while it is held.
			fixture.Frame.Phase = InputPhase::Step;
			fixture.Input.Inject(GamepadEvent{ .Gamepad = 1, .Kind = GamepadEventKind::Axis, .Axis = GamepadAxis::LeftY, .Value = -0.8f });
			fixture.Input.LatchStep();
			CHECK(read() == Json("Key.Escape Key.Escape nil Gamepad.LeftY"));
			fixture.Input.LatchStep();
			CHECK(read() == Json("Gamepad.LeftY nil nil Gamepad.LeftY"));
		}

		TEST_CASE("InputBindings: SetGamepadRumble, StopGamepadRumble and GetGamepadRumble keep a pad's request, and a fixed-step read raises")
		{
			Test::ScriptTestFixture compiler;
			const AssetHandle script(473);
			REQUIRE(compiler.AddScript(script, "Assets/Scripts/RumbleProbe.luau", R"(local T = {}
function T:OnCreate() self.Log = {} end
function T:OnFixedUpdate()
	if Time.GetTick() == 0 then
		Input.SetGamepadRumble(3, 0.5, 1, 1)
		local ok, message = pcall(Input.GetGamepadRumble, 3)
		table.insert(self.Log, "fixed " .. tostring(ok) .. " " .. tostring(string.find(tostring(message), "OnUpdate", 1, true) ~= nil))
	end
end
function T:OnUpdate()
	local rumble = Input.GetGamepadRumble(3)
	table.insert(self.Log, string.format("frame %.2f %.2f %d", rumble.Low, rumble.High, math.round(rumble.Remaining * 60)))
end
return Script.Define("RumbleProbe", T))"));
			ScriptSlot component;
			component.Script.SetHandle(script);
			const UUID probe = compiler.GetScene().CreateEntity("Probe").GetUUID();
			compiler.GetScene().FindEntityByID(probe).AddComponent<ScriptComponent>(ScriptComponent{ { component } });
			Scope<PlaySession> session = Test::MakeRebindingSession(compiler);
			session->Tick();
			const auto path = VfsPath::Parse("project://Assets/Tests/RumbleProbe.luau");
			REQUIRE(path.has_value());
			const auto log = session->GetScripts()->Evaluate("return table.concat(self.Log, '|')", *path, probe);
			REQUIRE_MESSAGE(log.has_value(), (log ? "" : log.error().ToString()));
			// The fixed step requests and cannot read the request back; the frame phase reads it, the fixed step's tick counted.
			CHECK(log->Value.Get() == Json("fixed false true|frame 0.50 1.00 59"));

			const auto result = session->GetScripts()->Evaluate(R"(
-- An evaluation reads in any phase; a request replaces the pad's; a stop ends one pad's, or every pad's.
local rumble = Input.GetGamepadRumble(3)
assert(rumble.Low == 0.5 and rumble.High == 1)
Input.SetGamepadRumble(3, 0, 0.25, 0.5)
rumble = Input.GetGamepadRumble(3)
assert(rumble.Low == 0 and rumble.High == 0.25 and math.abs(rumble.Remaining - 0.5) < 1e-9)
Input.SetGamepadRumble(0, 1, 1, 2)
Input.StopGamepadRumble(3)
assert(Input.GetGamepadRumble(3) == nil and Input.GetGamepadRumble(0) ~= nil)
Input.SetGamepadRumble(3, 1, 1, 2)
Input.StopGamepadRumble()
assert(Input.GetGamepadRumble(0) == nil and Input.GetGamepadRumble(3) == nil)
-- Out of range: refused, changing nothing.
local function refused(f, ...)
	local ok, message = pcall(f, ...)
	assert(not ok)
	return tostring(message)
end
for _, index in { -1, 4, 0.5, 0 / 0, "0" } do
	refused(Input.SetGamepadRumble, index, 1, 1, 1)
	refused(Input.GetGamepadRumble, index)
	refused(Input.IsGamepadRumbleSupported, index)
	refused(Input.StopGamepadRumble, index)
end
for _, speed in { -0.1, 1.5, 0 / 0, math.huge, "1" } do
	refused(Input.SetGamepadRumble, 0, speed, 0, 1)
	refused(Input.SetGamepadRumble, 0, 0, speed, 1)
end
for _, duration in { 0, -1, 10.5, 0 / 0, math.huge, "1" } do
	refused(Input.SetGamepadRumble, 0, 1, 1, duration)
end
return Input.GetGamepadRumble(0) == nil
)",
				{});
			REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error().ToString()));
			CHECK(result->Value.Get() == Json(true));
		}

		TEST_CASE("InputBindings: IsGamepadRumbleSupported is false in every fixed-view session and asks the host in live play")
		{
			// A host whose pad 1 rumbles.
			class PadHost final : public IPlaySessionHost
			{
			public:
				ScriptEnvironment GetScriptEnvironment() const override { return { .IsEditor = false, .IsHeadless = false }; }
				Status SetScriptCursorMode(CursorMode) override { return {}; }
				CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
				void OnScriptError(const ScriptError&, bool) override {}
				void OnScriptPhase(std::string_view, std::string_view) override {}
				bool IsGamepadRumbleSupported(uint32_t gamepad) const override { return gamepad == 1; }
			} host;
			const auto supported = [&host](bool testMode, bool lockstep)
			{
				Test::ScriptTestFixture compiler;
				const auto document = SceneSerializer::ToJson(compiler.GetScene());
				REQUIRE(document.has_value());
				PlaySessionSpecification specification;
				specification.Registry = &compiler.GetTypes();
				specification.Assets = &compiler.GetAssetManager();
				specification.ScriptSchemas = compiler.GetSchemaSnapshot();
				specification.TestMode = testMode;
				specification.Host = &host;
				auto session = PlaySession::Create(specification, *document);
				REQUIRE_MESSAGE(session.has_value(), (session ? "" : session.error().ToString()));
				(*session)->SetLockstep(lockstep, 1);
				const auto read = (*session)->GetScripts()->Evaluate("return { Input.IsGamepadRumbleSupported(0), Input.IsGamepadRumbleSupported(1) }", {});
				REQUIRE_MESSAGE(read.has_value(), (read ? "" : read.error().ToString()));
				return read->Value.Get();
			};
			CHECK(supported(false, false) == Json::array({ false, true }));
			CHECK(supported(true, false) == Json::array({ false, false }));
			CHECK(supported(false, true) == Json::array({ false, false }));
			// Without a host (and in every host but a play session's: the coverage run's fixture), no pad rumbles.
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start().has_value());
			const auto none = fixture.Evaluate("return Input.IsGamepadRumbleSupported(0)");
			REQUIRE(none.has_value());
			CHECK(none->Value.Get() == Json(false));
		}
	}

}
