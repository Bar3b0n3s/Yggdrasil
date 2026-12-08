#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Platform/Input/InputActionMap.h"
#include "Engine/Platform/Input/InputState.h"
#include "Engine/Platform/Input/KeyCodes.h"
#include "Engine/Platform/Window.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Scripting/ScriptLimits.h"

#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace Engine {

	namespace Utils {

		template<typename Code, auto Query>
		static int InputButton(ScriptCall& call)
		{
			constexpr std::string_view Enumeration = std::is_same_v<Code, Key> ? "Key" : "MouseButton";
			const auto code = static_cast<Code>(Lua::CheckEnum(call, 1, Enumeration));
			const auto& host = call.Engine->GetHost();
			Lua::Push(call, (host.GetInput().*Query)(host.GetFrameState().Phase, code));
			return 1;
		}

		template<auto Query>
		static int InputMouseVector(ScriptCall& call)
		{
			const auto& host = call.Engine->GetHost();
			Lua::Push(call, (host.GetInput().*Query)(host.GetFrameState().Phase));
			return 1;
		}

		template<auto Member>
		static int InputAction(ScriptCall& call)
		{
			const auto name = Lua::Check<std::string>(call, 1);
			const auto action = call.Engine->GetHost().GetAction(name);
			if (!action)
				return Lua::RaiseError(call, action.error());
			Lua::Push(call, (*action).*Member);
			return 1;
		}

		static uint32_t InputGamepadIndex(ScriptCall& call)
		{
			const auto index = Lua::Check<uint32_t>(call, 1);
			if (index >= MaxGamepads)
				Lua::RaiseError(call, "gamepad index must be between 0 and 3");
			return index;
		}

		static int InputGamepadConnected(ScriptCall& call)
		{
			const auto index = InputGamepadIndex(call);
			const auto& host = call.Engine->GetHost();
			Lua::Push(call, host.GetInput().IsGamepadConnected(host.GetFrameState().Phase, index));
			return 1;
		}

		static int InputGamepadButton(ScriptCall& call)
		{
			const auto index = InputGamepadIndex(call);
			const auto button = static_cast<GamepadButton>(Lua::CheckEnum(call, 2, "GamepadButton"));
			const auto& host = call.Engine->GetHost();
			Lua::Push(call, host.GetInput().IsGamepadButtonDown(host.GetFrameState().Phase, index, button));
			return 1;
		}

		static int InputGamepadAxis(ScriptCall& call)
		{
			const auto index = InputGamepadIndex(call);
			const auto axis = static_cast<GamepadAxis>(Lua::CheckEnum(call, 2, "GamepadAxis"));
			const auto& host = call.Engine->GetHost();
			Lua::Push(call, host.GetInput().GetGamepadAxis(host.GetFrameState().Phase, index, axis));
			return 1;
		}

		static int InputSetCursor(ScriptCall& call)
		{
			const auto mode = static_cast<CursorMode>(Lua::CheckEnum(call, 1, "CursorMode"));
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			const auto result = call.Engine->GetHost().SetCursorMode(mode);
			if (!result)
				return Lua::RaiseError(call, result.error());
			return 0;
		}

		static int InputGetCursor(ScriptCall& call)
		{
			Lua::PushString(call, CursorModeToString(call.Engine->GetHost().GetCursorMode()));
			return 1;
		}

		// M22 (C22.3, Docs/Decisions/0033-m22-contract.md decision 46): the text latch of the current phase's view
		// (IScriptHost::GetText), empty in every host but the play session's (Lua::PushString pushes an empty view, the
		// default host's without a data pointer included, as "").
		static int InputGetText(ScriptCall& call)
		{
			const auto& host = call.Engine->GetHost();
			Lua::PushString(call, host.GetText(host.GetFrameState().Phase));
			return 1;
		}

		// M28 (Docs/Decisions/0043-m28-game-services.md decision 6): a frame-time signal. A decision taken on frame-paced
		// observations (Application.GetStats) is posted as input from the frame phase, which the next fixed step latches and
		// a recording records; a fixed-step gameplay callback acts directly instead, so posting there raises.
		static int InputPostSignal(ScriptCall& call)
		{
			// The input queue keeps the name: its length is checked before the copy.
			const std::string name = Lua::CheckBoundedString(call, 1, MaxScriptSignalNameBytes);
			IScriptHost& host = call.Engine->GetHost();
			const bool gameplay = call.Execution != nullptr && call.Execution->Origin == ScriptExecutionOrigin::Gameplay;
			if (gameplay && host.GetFrameState().Phase == InputPhase::Step)
			{
				return Lua::RaiseError(call, "a signal records a decision taken on frame-paced observations, so it is posted from the frame phase "
											 "(OnUpdate, OnLateUpdate); a fixed-step callback decides deterministically and acts directly");
			}
			const Result<bool> posted = host.PostSignal(name);
			if (!posted)
				return Lua::RaiseError(call, posted.error());
			Lua::Push(call, *posted);
			return 1;
		}

		static int InputWasSignalled(ScriptCall& call)
		{
			const std::string name = Lua::Check<std::string>(call, 1);
			const IScriptHost& host = call.Engine->GetHost();
			Lua::Push(call, host.WasSignalled(host.GetFrameState().Phase, name));
			return 1;
		}

		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3H): rebinding. The action map in force, or an empty
		// one where the host has none (every name unknown, no action listed).
		static const InputActionMap& InputActions(const ScriptCall& call)
		{
			static const InputActionMap Empty;
			const InputActionMap* actions = call.Engine->GetHost().GetInputActions();
			return actions != nullptr ? *actions : Empty;
		}

		// The index of the action named `name`, or raises INPUT_UNKNOWN_ACTION with a did-you-mean hint, as every action
		// function does.
		static uint32_t InputCheckAction(ScriptCall& call, const InputActionMap& actions, std::string_view name)
		{
			if (const std::optional<uint32_t> action = actions.FindAction(name); action.has_value())
				return *action;
			std::vector<std::string_view> names;
			for (uint32_t index = 0; index < actions.GetActionCount(); ++index)
				names.push_back(actions.GetDefinition(index).Name);
			Lua::RaiseError(call, Error(ErrorCode::NotFound, std::format("INPUT_UNKNOWN_ACTION: no action '{}'", name)).WithHint(MakeDidYouMeanHint(FuzzySuggest(name, names))));
			return 0;
		}

		// A rebinding changes what the fixed step reads, so gameplay makes it in the fixed step, where a recording captures the
		// tick it lands at; test drivers and evaluations make it in any phase.
		static void InputCheckRebindPhase(ScriptCall& call)
		{
			const bool gameplay = call.Execution != nullptr && call.Execution->Origin == ScriptExecutionOrigin::Gameplay;
			if (gameplay && call.Engine->GetHost().GetFrameState().Phase == InputPhase::Frame)
				Lua::RaiseError(call, "a rebinding changes what the fixed step reads; make it in OnFixedUpdate, a task or a UI event");
		}

		// The canonical name of the binding `name` (a project's own spelling may differ in case).
		static std::string InputCanonicalBinding(const std::string& name)
		{
			const Result<InputBinding> binding = InputBinding::Parse(name);
			return binding.has_value() ? binding->ToString() : name;
		}

		static void InputPushBindingList(ScriptCall& call, const std::vector<std::string>& names, const char* member)
		{
			lua_createtable(call.State, static_cast<int>(names.size()), 0);
			for (size_t index = 0; index < names.size(); ++index)
			{
				Lua::PushString(call, InputCanonicalBinding(names[index]));
				lua_rawseti(call.State, -2, static_cast<int>(index + 1));
			}
			lua_setfield(call.State, -2, member);
		}

		static int InputGetActions(ScriptCall& call)
		{
			const InputActionMap& actions = InputActions(call);
			lua_createtable(call.State, static_cast<int>(actions.GetActionCount()), 0);
			// The map's index order is byte-wise name order.
			for (uint32_t index = 0; index < actions.GetActionCount(); ++index)
			{
				Lua::PushString(call, actions.GetDefinition(index).Name);
				lua_rawseti(call.State, -2, static_cast<int>(index + 1));
			}
			return 1;
		}

		static int InputGetBindings(ScriptCall& call)
		{
			const std::string name = Lua::Check<std::string>(call, 1);
			const InputActionMap& actions = InputActions(call);
			const InputActionDefinition& definition = actions.GetDefinition(InputCheckAction(call, actions, name));
			lua_createtable(call.State, 0, 6);
			Lua::PushString(call, definition.Type == InputActionType::Axis ? "Axis" : "Button");
			lua_setfield(call.State, -2, "Type");
			InputPushBindingList(call, definition.Bindings, "Bindings");
			InputPushBindingList(call, definition.Positive, "Positive");
			InputPushBindingList(call, definition.Negative, "Negative");
			Lua::PushString(call, definition.Gamepad.empty() ? std::string() : InputCanonicalBinding(definition.Gamepad));
			lua_setfield(call.State, -2, "Gamepad");
			Lua::Push(call, definition.Invert);
			lua_setfield(call.State, -2, "Invert");
			return 1;
		}

		// A binding name a script passes: a string of at most MaxInputBindingNameBytes bytes (a longer one is no binding).
		static std::string InputCheckBindingText(ScriptCall& call, size_t length, const char* text, std::string_view what)
		{
			if (length > MaxInputBindingNameBytes)
				Lua::RaiseError(call, std::format("{} is a string of {} bytes, longer than any input binding ({} bytes at most)", what, length, MaxInputBindingNameBytes));
			return std::string(text, length);
		}

		// The member `member` of the request table at index 2, a list of binding names, into `names`; nil keeps `names`.
		static void InputReadBindingList(ScriptCall& call, const char* member, std::vector<std::string>& names)
		{
			lua_rawgetfield(call.State, 2, member);
			if (!lua_isnil(call.State, -1))
			{
				if (!lua_istable(call.State, -1))
					Lua::RaiseError(call, std::format("bindings.{} expected table, got {}", member, luaL_typename(call.State, -1)));
				const int count = lua_objlen(call.State, -1);
				if (count > static_cast<int>(MaxActionBindings))
					Lua::RaiseError(call, std::format("bindings.{} lists {} bindings, more than the {} a rebinding may hold", member, count, MaxActionBindings));
				std::vector<std::string> read;
				read.reserve(static_cast<size_t>(count));
				for (int index = 1; index <= count; ++index)
				{
					lua_rawgeti(call.State, -1, index);
					if (lua_type(call.State, -1) != LUA_TSTRING)
						Lua::RaiseError(call, std::format("bindings.{}[{}] expected string, got {}", member, index, luaL_typename(call.State, -1)));
					size_t length = 0;
					const char* text = lua_tolstring(call.State, -1, &length);
					read.push_back(InputCheckBindingText(call, length, text, std::format("bindings.{}[{}]", member, index)));
					lua_pop(call.State, 1);
				}
				names = std::move(read);
			}
			lua_pop(call.State, 1);
		}

		static int InputSetBindings(ScriptCall& call)
		{
			const std::string name = Lua::Check<std::string>(call, 1);
			if (!lua_istable(call.State, 2))
				return Lua::RaiseError(call, std::format("argument #2 expected table, got {}", luaL_typename(call.State, 2)));
			InputCheckRebindPhase(call);
			const InputActionMap& actions = InputActions(call);
			InputActionDefinition definition = actions.GetDefinition(InputCheckAction(call, actions, name));
			InputReadBindingList(call, "Bindings", definition.Bindings);
			InputReadBindingList(call, "Positive", definition.Positive);
			InputReadBindingList(call, "Negative", definition.Negative);
			lua_rawgetfield(call.State, 2, "Gamepad");
			if (!lua_isnil(call.State, -1))
			{
				if (lua_type(call.State, -1) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("bindings.Gamepad expected string, got {}", luaL_typename(call.State, -1)));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -1, &length);
				definition.Gamepad = InputCheckBindingText(call, length, text, "bindings.Gamepad");
			}
			lua_pop(call.State, 1);
			lua_rawgetfield(call.State, 2, "Invert");
			if (!lua_isnil(call.State, -1))
			{
				if (lua_type(call.State, -1) != LUA_TBOOLEAN)
					Lua::RaiseError(call, std::format("bindings.Invert expected boolean, got {}", luaL_typename(call.State, -1)));
				definition.Invert = lua_toboolean(call.State, -1) != 0;
			}
			lua_pop(call.State, 1);
			// Every check before the host mutation, so a refused rebinding changes nothing.
			if (const Result<InputActionMap> checked = actions.WithBindings(definition); !checked)
				return Lua::RaiseError(call, checked.error());
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (const Status rebound = call.Engine->GetHost().SetInputActionBindings(definition); !rebound)
				return Lua::RaiseError(call, rebound.error());
			return 0;
		}

		static int InputResetBindings(ScriptCall& call)
		{
			std::optional<std::string> name;
			if (!Lua::IsNoneOrNil(call, 1))
				name = Lua::Check<std::string>(call, 1);
			InputCheckRebindPhase(call);
			if (name.has_value())
				static_cast<void>(InputCheckAction(call, InputActions(call), *name));
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			const Status reset = call.Engine->GetHost().ResetInputActionBindings(name.has_value() ? std::optional<std::string_view>(*name) : std::nullopt);
			if (!reset)
				return Lua::RaiseError(call, reset.error());
			return 0;
		}

		static int InputFindBindingConflicts(ScriptCall& call)
		{
			if (lua_type(call.State, 1) != LUA_TSTRING)
				return Lua::RaiseError(call, std::format("argument #1 expected string, got {}", luaL_typename(call.State, 1)));
			size_t length = 0;
			const char* text = lua_tolstring(call.State, 1, &length);
			const std::string bindingName = InputCheckBindingText(call, length, text, "the binding");
			const Result<InputBinding> binding = InputBinding::Parse(bindingName);
			if (!binding)
				return Lua::RaiseError(call, binding.error());
			const InputActionMap& actions = InputActions(call);
			std::optional<uint32_t> except;
			if (!Lua::IsNoneOrNil(call, 2))
				except = InputCheckAction(call, actions, Lua::Check<std::string>(call, 2));
			std::vector<uint32_t> users = actions.FindActionsUsing(*binding);
			std::erase(users, except.value_or(actions.GetActionCount()));
			lua_createtable(call.State, static_cast<int>(users.size()), 0);
			for (size_t index = 0; index < users.size(); ++index)
			{
				Lua::PushString(call, actions.GetDefinition(users[index]).Name);
				lua_rawseti(call.State, -2, static_cast<int>(index + 1));
			}
			return 1;
		}

		static int InputGetPressedControl(ScriptCall& call)
		{
			std::optional<InputDevice> device;
			if (!Lua::IsNoneOrNil(call, 1))
				device = static_cast<InputDevice>(Lua::CheckEnum(call, 1, "InputDevice"));
			const auto& host = call.Engine->GetHost();
			const std::optional<InputBinding> pressed = FindPressedControl(host.GetInput(), host.GetFrameState().Phase, device);
			if (!pressed.has_value())
			{
				Lua::PushNil(call);
				return 1;
			}
			Lua::PushString(call, pressed->ToString());
			return 1;
		}

		static int InputSaveBindings(ScriptCall& call)
		{
			const Status saved = call.Engine->GetHost().SaveInputBindings();
			Lua::Push(call, saved.has_value());
			if (saved.has_value())
				return 1;
			Lua::PushString(call, saved.error().GetMessageText());
			return 2;
		}

		static int InputGetBindingsLoadError(ScriptCall& call)
		{
			const Result<std::optional<std::string>> error = call.Engine->GetHost().GetInputBindingsLoadError();
			if (!error)
				return Lua::RaiseError(call, error.error());
			if (error->has_value())
				Lua::PushString(call, **error);
			else
				Lua::PushNil(call);
			return 1;
		}

		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3H): rumble. The longest request, in seconds.
		constexpr double MaxGamepadRumbleSeconds = 10.0;

		// A motor speed argument: a number from 0 to 1.
		static float InputCheckMotorSpeed(ScriptCall& call, int index, std::string_view motor)
		{
			const double speed = Lua::Check<double>(call, index);
			if (!(speed >= 0.0 && speed <= 1.0))
				Lua::RaiseError(call, std::format("the {}-frequency motor's speed must be 0 to 1 (got {})", motor, speed));
			return static_cast<float>(speed);
		}

		static int InputSetGamepadRumble(ScriptCall& call)
		{
			const uint32_t index = InputGamepadIndex(call);
			const float low = InputCheckMotorSpeed(call, 2, "low");
			const float high = InputCheckMotorSpeed(call, 3, "high");
			const double duration = Lua::Check<double>(call, 4);
			if (!(duration > 0.0 && duration <= MaxGamepadRumbleSeconds))
				return Lua::RaiseError(call, std::format("the duration must be more than 0 and at most {} seconds (got {})", MaxGamepadRumbleSeconds, duration));
			IScriptHost& host = call.Engine->GetHost();
			// Rounded to the nearest tick at the fixed rate, at least one.
			const double fixedDelta = host.GetFrameState().FixedDeltaTime;
			const double ticks = fixedDelta > 0.0 ? std::round(duration / fixedDelta) : 1.0;
			const ScriptGamepadRumble rumble{ .Low = low, .High = high, .Ticks = std::max<uint64_t>(1, static_cast<uint64_t>(ticks)) };
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (const Status set = host.SetGamepadRumble(index, rumble); !set)
				return Lua::RaiseError(call, set.error());
			return 0;
		}

		static int InputStopGamepadRumble(ScriptCall& call)
		{
			const std::optional<uint32_t> index = Lua::IsNoneOrNil(call, 1) ? std::nullopt : std::optional<uint32_t>(InputGamepadIndex(call));
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			IScriptHost& host = call.Engine->GetHost();
			for (uint32_t gamepad = index.value_or(0); gamepad < (index.has_value() ? *index + 1 : MaxGamepads); ++gamepad)
			{
				if (const Status stopped = host.SetGamepadRumble(gamepad, ScriptGamepadRumble{}); !stopped)
					return Lua::RaiseError(call, stopped.error());
			}
			return 0;
		}

		// Frame-paced presentation, as Application.GetStats: a fixed-step gameplay callback cannot read it back, so no
		// gameplay branches on the countdown.
		static int InputGetGamepadRumble(ScriptCall& call)
		{
			const uint32_t index = InputGamepadIndex(call);
			const IScriptHost& host = call.Engine->GetHost();
			const bool gameplay = call.Execution != nullptr && call.Execution->Origin == ScriptExecutionOrigin::Gameplay;
			if (gameplay && host.GetFrameState().Phase == InputPhase::Step)
			{
				return Lua::RaiseError(call, "a rumble request counts down in the frame phase, which the fixed step must not read, so a fixed-step "
											 "callback (OnFixedUpdate, a task, a physics, animation or UI event) cannot call Input.GetGamepadRumble; "
											 "read it in OnUpdate or OnLateUpdate");
			}
			const std::optional<ScriptGamepadRumble> rumble = host.GetGamepadRumble(index);
			if (!rumble.has_value())
			{
				Lua::PushNil(call);
				return 1;
			}
			lua_createtable(call.State, 0, 3);
			Lua::Push(call, static_cast<double>(rumble->Low));
			lua_setfield(call.State, -2, "Low");
			Lua::Push(call, static_cast<double>(rumble->High));
			lua_setfield(call.State, -2, "High");
			Lua::Push(call, static_cast<double>(rumble->Ticks) * host.GetFrameState().FixedDeltaTime);
			lua_setfield(call.State, -2, "Remaining");
			return 1;
		}

		static int InputIsGamepadRumbleSupported(ScriptCall& call)
		{
			const uint32_t index = InputGamepadIndex(call);
			Lua::Push(call, call.Engine->GetHost().IsGamepadRumbleSupported(index));
			return 1;
		}

		template<typename Code, auto Name>
		static Status RegisterInputEnum(ScriptApiRegistry& api, std::string name, std::string description, size_t count)
		{
			EnumInfo enumeration(std::move(name), std::move(description));
			for (size_t i = 0; i < count; ++i)
			{
				const auto spelling = Name(static_cast<Code>(i));
				if (!spelling.empty())
					enumeration.AddEntry({ std::string(spelling), static_cast<int64_t>(i), std::format("The {} input value.", spelling) });
			}
			return api.RegisterEnum(enumeration);
		}

	}

	namespace ScriptBindings {

		Status RegisterInput(ScriptApiRegistry& api)
		{
			ENGINE_TRY((Utils::RegisterInputEnum<Key, KeyToString>(api, "Key", "Keyboard keys by their US-layout position.", KeyCodeCount)));
			ENGINE_TRY((Utils::RegisterInputEnum<MouseButton, MouseButtonToString>(api, "MouseButton", "Mouse button names.", MouseButtonCount)));
			ENGINE_TRY((Utils::RegisterInputEnum<GamepadButton, GamepadButtonToString>(api, "GamepadButton", "Gamepad button positions.", GamepadButtonCount)));
			ENGINE_TRY((Utils::RegisterInputEnum<GamepadAxis, GamepadAxisToString>(api, "GamepadAxis", "Up-positive stick axes and zero-to-one triggers.", GamepadAxisCount)));
			ENGINE_TRY((Utils::RegisterInputEnum<CursorMode, CursorModeToString>(api, "CursorMode", "Native cursor visibility and capture.", 3)));
			// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3H).
			ENGINE_TRY((Utils::RegisterInputEnum<InputDevice, InputDeviceToString>(api, "InputDevice", "The devices a pressed control comes from.", 3)));
			ENGINE_TRY(api.RegisterAlias("InputBindings", "{Type: \"Button\" | \"Axis\", Bindings: {string}, Positive: {string}, Negative: {string}, Gamepad: string, Invert: boolean}",
				"An input action's bindings in force (Input.GetBindings), by canonical binding name: a Button action's Bindings; an Axis action's "
				"Positive and Negative keys and buttons, its Gamepad axis (empty for none) and whether Invert flips that axis. The lists of the "
				"other type are empty."));
			ENGINE_TRY(api.RegisterAlias("InputBindingsRequest", "{Bindings: {string}?, Positive: {string}?, Negative: {string}?, Gamepad: string?, Invert: boolean?}",
				"A rebinding of Input.SetBindings: the InputBindings members to replace, each list at most 32 binding names; a member left out "
				"keeps its value in force. An action keeps its type."));
			ENGINE_TRY(api.RegisterAlias("GamepadRumble", "{Low: number, High: number, Remaining: number}",
				"A gamepad's running rumble request (Input.GetGamepadRumble): the low-frequency (left) and high-frequency (right) motor "
				"speeds from 0 to 1, and the seconds left at the fixed rate."));
			const ScriptMemberOptions read{ .Mutates = false };
			const ScriptMemberOptions key{ .Mutates = false, .EnumParameters = { { 1, "Key" } } };
			const ScriptMemberOptions mouse{ .Mutates = false, .EnumParameters = { { 1, "MouseButton" } } };
			api.Module("Input", "Queries the current step or frame latch, including injected input; gamepad indexes are zero-based.")
				.Function("IsKeyDown", &Utils::InputButton<Key, &InputState::IsKeyDown>, "(key: Key) -> boolean", "Returns the held key state in this phase.", key)
				.Function("IsKeyPressed", &Utils::InputButton<Key, &InputState::WasKeyPressed>, "(key: Key) -> boolean", "Returns this phase's press edge; repeated keys do not add an edge.", key)
				.Function("IsKeyReleased", &Utils::InputButton<Key, &InputState::WasKeyReleased>, "(key: Key) -> boolean", "Returns this phase's release edge.", key)
				.Function("IsMouseButtonDown", &Utils::InputButton<MouseButton, &InputState::IsMouseButtonDown>, "(button: MouseButton) -> boolean", "Returns the held mouse-button state.", mouse)
				.Function("IsMouseButtonPressed", &Utils::InputButton<MouseButton, &InputState::WasMouseButtonPressed>, "(button: MouseButton) -> boolean", "Returns this phase's mouse-button press edge.", mouse)
				.Function("IsMouseButtonReleased", &Utils::InputButton<MouseButton, &InputState::WasMouseButtonReleased>, "(button: MouseButton) -> boolean", "Returns this phase's mouse-button release edge.", mouse)
				.Function("GetMousePosition", &Utils::InputMouseVector<&InputState::GetMousePosition>, "() -> vector", "Returns the cursor position in view coordinates as vector(x, y, 0): the pixels of the session's view, origin top-left (the game view's image in ordinary play, the project's Window.Width x Window.Height in lockstep, recording, replay and test sessions).", read)
				.Function("GetMouseDelta", &Utils::InputMouseVector<&InputState::GetMouseDelta>, "() -> vector", "Returns accumulated cursor movement in this phase.", read)
				.Function("GetScrollDelta", &Utils::InputMouseVector<&InputState::GetScrollDelta>, "() -> vector", "Returns accumulated scroll, right-positive and up-positive.", read)
				.Function("IsActionDown", &Utils::InputAction<&ScriptActionState::Down>, "(name: string) -> boolean", "Returns a configured action's held state; an unknown name raises INPUT_UNKNOWN_ACTION.", read)
				.Function("IsActionPressed", &Utils::InputAction<&ScriptActionState::Pressed>, "(name: string) -> boolean",
					"Returns whether a configured action was pressed since the previous latch of the current phase: in OnFixedUpdate since the previous "
					"tick, in OnUpdate and OnLateUpdate since the previous frame. A press and release between two ticks reports both edges with "
					"IsActionDown false, and a frame that runs several ticks reports the edge on its first tick only; an unknown name raises "
					"INPUT_UNKNOWN_ACTION.",
					read)
				.Function("IsActionReleased", &Utils::InputAction<&ScriptActionState::Released>, "(name: string) -> boolean",
					"Returns whether a configured action was released since the previous latch of the current phase: in OnFixedUpdate since the previous "
					"tick, in OnUpdate and OnLateUpdate since the previous frame. A press and release between two ticks reports both edges with "
					"IsActionDown false, and a frame that runs several ticks reports the edge on its first tick only; an unknown name raises "
					"INPUT_UNKNOWN_ACTION.",
					read)
				.Function("GetAxis", &Utils::InputAction<&ScriptActionState::Axis>, "(name: string) -> number", "Returns a configured action's combined axis value.", read)
				.Function("IsGamepadConnected", &Utils::InputGamepadConnected, "(index: number) -> boolean", "Returns whether gamepad 0 through 3 is connected.", read)
				.Function("IsGamepadButtonDown", &Utils::InputGamepadButton, "(index: number, button: GamepadButton) -> boolean", "Returns a gamepad button's held state.", { .Mutates = false, .EnumParameters = { { 2, "GamepadButton" } } })
				.Function("GetGamepadAxis", &Utils::InputGamepadAxis, "(index: number, axis: GamepadAxis) -> number", "Returns an engine-convention axis, or zero for a disconnected pad.", { .Mutates = false, .EnumParameters = { { 2, "GamepadAxis" } } })
				.Function("SetCursorMode", &Utils::InputSetCursor, "(mode: CursorMode) -> ()", "Changes cursor visibility/capture; refused during read-only evaluation.", { .EnumParameters = { { 1, "CursorMode" } } })
				.Function("GetCursorMode", &Utils::InputGetCursor, "() -> CursorMode", "Returns the canonical cursor mode name.", read)
				.Function("GetText", &Utils::InputGetText, "() -> string",
					"Returns the characters typed in the latched view as UTF-8: in the fixed step (OnFixedUpdate, tasks, physics and UI callbacks) "
					"the tick's committed characters, in the frame phase (OnUpdate, OnLateUpdate) those of every tick since the previous frame; "
					"empty when none were typed.",
					read)
				.Function("PostSignal", &Utils::InputPostSignal, "(name: string) -> boolean",
					"Posts the frame-time signal name (1 to 64 bytes of UTF-8) for the next fixed step, where Input.WasSignalled reads it: a "
					"decision taken on frame-paced observations (ending a run whose frame time stays over a budget) recorded as input, so "
					"input.record records it and a replay plays it back. Returns whether the session takes live signals: ordinary play and "
					"recordings do; replays, test runs and lockstep sessions ignore them (false) and take only played-back signals and those "
					"Test.InjectSignal or input.inject injects. A name already posted for the same tick counts once; a tick takes at most 64 "
					"distinct signals. A fixed-step gameplay callback raises an error: it decides deterministically and acts directly.")
				.Function("WasSignalled", &Utils::InputWasSignalled, "(name: string) -> boolean",
					"Returns whether the signal name was latched: in the fixed step (OnFixedUpdate, tasks, physics and UI callbacks) by this "
					"tick, in the frame phase (OnUpdate, OnLateUpdate) by any tick since the previous frame.",
					read)
				.Function("GetActions", &Utils::InputGetActions, "() -> {string}", "Returns the project's input action names, sorted byte-wise.", read)
				.Function("GetBindings", &Utils::InputGetBindings, "(name: string) -> InputBindings",
					"Returns the bindings in force of the action name, the player's rebinding or the project's, by canonical binding name; an "
					"unknown name raises INPUT_UNKNOWN_ACTION.",
					read)
				.Function("SetBindings", &Utils::InputSetBindings, "(name: string, bindings: InputBindingsRequest) -> ()",
					"Rebinds the action name at once: the members bindings gives replace those in force, and the action keeps its type. The action "
					"reports no press or release from its bindings until the next tick (the frame view: until the next frame without an earlier "
					"tick's edges), so the key that chose a binding does not also press the action. An unknown action, an unknown or misplaced "
					"binding (a stick axis among keys and buttons, a button as Gamepad), the other type's members or a list of more than 32 names "
					"raises and changes nothing. A rebinding changes what the fixed step reads, so gameplay makes it in OnFixedUpdate, a task or a "
					"UI event, where a recording replays it, and OnUpdate or OnLateUpdate raises. Input.SaveBindings keeps it for the next launch.")
				.Function("ResetBindings", &Utils::InputResetBindings, "(name: string?) -> ()",
					"Gives the action name, or every action when name is nil, the project's bindings again, at once and with SetBindings' rules: an "
					"unknown name raises, and gameplay resets in the fixed step.")
				.Function("FindBindingConflicts", &Utils::InputFindBindingConflicts, "(binding: string, except: string?) -> {string}",
					"Returns the names of the actions other than except whose bindings in force use the control binding (\"Key.F\", "
					"\"Gamepad.LeftTrigger\"), sorted byte-wise: the conflicts a controls menu reports before a rebinding. A trigger counts both as "
					"a button and as an Axis action's Gamepad. A binding that does not parse or an unknown except raises.",
					read)
				.Function("GetPressedControl", &Utils::InputGetPressedControl, "(device: InputDevice?) -> string?",
					"Returns the binding name of the first control pressed in this phase's view, of device only when given, or nil: keys, then "
					"mouse buttons, gamepad buttons and triggers by their press edge, then a stick axis held at 0.5 or more. A \"press a key\" "
					"row reads it in the fixed step from the tick after the one that opened it, so the press that opened it is not captured.",
					{ .Mutates = false, .EnumParameters = { { .ArgumentIndex = 1, .EnumName = "InputDevice", .Optional = true } } })
				.Function("SaveBindings", &Utils::InputSaveBindings, "() -> (boolean, string?)",
					"Keeps the player's bindings, the actions rebound away from the project's, for the next launch: the windowed Runtime writes "
					"them to user://Input.json and applies them when it next starts. Returns true, or false and the reason where nothing is "
					"kept (editor play, which keeps a rebinding for its session, and headless runs). Test runs, replays, recordings and lockstep "
					"sessions return true and write nothing, and never start with the player's bindings, so replays stay valid.")
				.Function("GetBindingsLoadError", &Utils::InputGetBindingsLoadError, "() -> string?",
					"Returns why the player's bindings, or an action in them, were not applied when the session started (a file that does not "
					"read, an action the game no longer has or of another type, a binding that no longer parses); nil when every one applied, "
					"and in test runs, replays, recordings and lockstep sessions.",
					read)
				.Function("SetGamepadRumble", &Utils::InputSetGamepadRumble, "(index: number, low: number, high: number, duration: number) -> ()",
					"Rumbles gamepad index (0 to 3, connected or not): its low-frequency (left) and high-frequency (right) motors at low and high, "
					"each 0 to 1, for duration seconds (more than 0, at most 10), counted in the session's ticks (rounded to the nearest, at "
					"least one tick after the fixed step it is made in) in the frame phase: a request made in OnFixedUpdate counts that tick, "
					"one made between frames the next. A request replaces the pad's; a world pause taking effect, a session pause and the "
					"session's end stop it. A request made in the tick that calls Time.PauseWorld is ended when the pause takes effect at the "
					"next step, after one frame; a pause menu's feedback is requested once the pause is in force (from OnUpdate, a UI event "
					"or a later tick), and runs while the world is paused. Presentation only: the request is kept in every session and read "
					"back by "
					"Input.GetGamepadRumble, but only live play drives a pad (the Runtime, and editor play while the Game view holds input), "
					"only Xbox-compatible pads on Windows, and it returns nothing, so no gameplay branches on the hardware. Refresh short "
					"requests from the fixed step (a landing's thump) rather than holding long ones.")
				.Function("StopGamepadRumble", &Utils::InputStopGamepadRumble, "(index: number?) -> ()",
					"Ends gamepad index's rumble request, or every pad's when index is nil.")
				.Function("GetGamepadRumble", &Utils::InputGetGamepadRumble, "(index: number) -> GamepadRumble?",
					"Returns gamepad index's running rumble request, with the seconds it has left, or nil. Frame-paced: OnUpdate, OnLateUpdate, "
					"test cases and evaluations read it, and a fixed-step callback raises an error.",
					read)
				.Function("IsGamepadRumbleSupported", &Utils::InputIsGamepadRumbleSupported, "(index: number) -> boolean",
					"Returns whether gamepad index can rumble in this session: an Xbox-compatible pad on Windows, in live play; a request reaches "
					"its motors while the Runtime's window has focus, and in editor play while the Game view holds input. False in every test "
					"run, replay, recording and lockstep session, so a fixed-step branch on it replays alike.",
					read);
			return {};
		}

	}

}
