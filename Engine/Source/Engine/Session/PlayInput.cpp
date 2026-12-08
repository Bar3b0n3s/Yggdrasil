#include "EnginePCH.h"
#include "Engine/Session/PlayInput.h"

#include "Engine/Asset/ReplayData.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Scripting/ScriptLimits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace Engine {

	namespace {

		constexpr size_t PhaseCount = 2; // InputPhase::Step and InputPhase::Frame

		// One project action's injected state (the action events of automation, replays and Test.InjectAction, §6.7), kept
		// like InputState keeps a control: the live level and value, the edges pending per phase since that phase's last
		// latch, and the latched view each phase's queries read.
		struct InjectedAction
		{
			struct View
			{
				bool Down = false;
				bool Pressed = false;
				bool Released = false;
				float Value = 0.0f;
			};

			bool Down = false;
			float Value = 0.0f;
			std::array<bool, PhaseCount> PendingPressed{};
			std::array<bool, PhaseCount> PendingReleased{};
			std::array<View, PhaseCount> Views{};
		};

		// One event waiting for its tick, with what W-CLOCK's frame preview (Docs/Decisions/0033-m22-contract.md decision 12)
		// knows of it: whether the host's devices queued it (QueueDeviceEvent: the preview applies only those) and whether the
		// preview has applied it to the frame view's state. A Scroll adds the offsets of every source queued for its tick, so it
		// counts the part of its Delta that devices queued and the part of that the preview has applied instead.
		struct QueuedEvent
		{
			PlayInputEvent Event{};
			bool FromDevice = false;
			bool Previewed = false;
			glm::vec2 DeviceDelta{ 0.0f };    // Scroll
			glm::vec2 PreviewedDelta{ 0.0f }; // Scroll
		};

	}

	namespace Utils {

		static size_t PhaseIndex(InputPhase phase)
		{
			return phase == InputPhase::Step ? 0 : 1;
		}

		static bool IsFinite(const glm::vec2& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y);
		}

		// True for a button use, whose State is read: an action without a value, a key, a mouse button or a gamepad button.
		static bool ReadsState(const PlayInputEvent& event)
		{
			switch (event.Type)
			{
				case PlayInputEventType::Action:             return !event.HasValue;
				case PlayInputEventType::KeyInput:           return true;
				case PlayInputEventType::MouseButtonInput:   return true;
				case PlayInputEventType::GamepadButtonInput: return true;
				case PlayInputEventType::MouseMove:
				case PlayInputEventType::MouseDelta:
				case PlayInputEventType::Scroll:
				case PlayInputEventType::GamepadAxisInput:
				case PlayInputEventType::Text:
				case PlayInputEventType::Signal:
					return false;
			}
			return false;
		}

		// InvalidArgument about the member `member` (a camelCase key of automation's InputEvent) of an event: located at
		// "/<member>" and carried as its one issue, so callers that know where the event sits rebase the pointer
		// (Automation::MakePlayInputEvent).
		static std::unexpected<Error> MakeMemberError(std::string_view member, std::string message, std::string hint = {})
		{
			const std::string pointer = std::format("/{}", member);
			ErrorLocation location;
			location.JsonPointer = pointer;
			ErrorIssue issue;
			issue.JsonPointer = pointer;
			issue.Message = message;
			issue.Hint = hint;
			return std::unexpected(
				Error(ErrorCode::InvalidArgument, std::move(message)).WithHint(std::move(hint)).WithLocation(std::move(location)).WithIssue(std::move(issue)));
		}

		// The project's Input.Actions (§6.1) as InputActionMap definitions, in the map's (byte-wise name) order.
		static std::vector<InputActionDefinition> MakeActionDefinitions(const InputSettings& settings)
		{
			std::vector<InputActionDefinition> definitions;
			definitions.reserve(settings.Actions.size());
			for (const auto& [name, action] : settings.Actions)
			{
				InputActionDefinition definition;
				definition.Name = name;
				definition.Type = action.Type == InputActionSettings::ActionType::Axis ? InputActionType::Axis : InputActionType::Button;
				definition.Bindings = action.Bindings;
				definition.Positive = action.Positive;
				definition.Negative = action.Negative;
				definition.Gamepad = action.Gamepad;
				definition.Invert = action.Invert;
				definitions.push_back(std::move(definition));
			}
			return definitions;
		}

		// The project's actions as a map, or InputActionMap::Create's error with its pointers below the project's
		// Input.Actions (the map's are "/<Name>/<Field>"), located there.
		static Result<InputActionMap> MakeActionMap(const InputSettings& settings)
		{
			const std::vector<InputActionDefinition> definitions = MakeActionDefinitions(settings);
			Result<InputActionMap> actions = InputActionMap::Create(definitions);
			if (actions)
				return actions;
			std::vector<ErrorIssue> issues = actions.error().GetIssues();
			for (ErrorIssue& issue : issues)
				issue.JsonPointer = "/Input/Actions" + issue.JsonPointer;
			Error error(actions.error().GetCode(), actions.error().GetMessageText());
			ErrorLocation location;
			location.JsonPointer = "/Input/Actions";
			return std::unexpected(std::move(error).WithHint(actions.error().GetHint()).WithLocation(std::move(location)).WithIssues(std::move(issues)));
		}

		// The code points of `text`, which must be valid UTF-8 (asserted; ValidatePlayInputEvent checks events first).
		static std::vector<uint32_t> DecodeUtf8(std::string_view text)
		{
			ENGINE_CORE_ASSERT(IsValidUtf8(text), "DecodeUtf8 needs valid UTF-8");
			std::vector<uint32_t> codepoints;
			size_t index = 0;
			while (index < text.size())
			{
				const auto lead = static_cast<uint8_t>(text[index]);
				size_t length = 1;
				uint32_t codepoint = lead;
				if (lead >= 0xF0)
				{
					length = 4;
					codepoint = lead & 0x07u;
				}
				else if (lead >= 0xE0)
				{
					length = 3;
					codepoint = lead & 0x0Fu;
				}
				else if (lead >= 0xC0)
				{
					length = 2;
					codepoint = lead & 0x1Fu;
				}
				for (size_t continuation = 1; continuation < length && index + continuation < text.size(); ++continuation)
					codepoint = (codepoint << 6) | (static_cast<uint8_t>(text[index + continuation]) & 0x3Fu);
				codepoints.push_back(codepoint);
				index += length;
			}
			return codepoints;
		}

		// The UTF-8 encoding of a Unicode scalar value; empty for a surrogate or a value above U+10FFFF.
		static std::string EncodeUtf8(uint32_t codepoint)
		{
			std::string text;
			if ((codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint > 0x10FFFF)
				return text;
			if (codepoint < 0x80)
			{
				text.push_back(static_cast<char>(codepoint));
			}
			else if (codepoint < 0x800)
			{
				text.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
				text.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
			}
			else if (codepoint < 0x10000)
			{
				text.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
				text.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
				text.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
			}
			else
			{
				text.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
				text.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
				text.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
				text.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
			}
			return text;
		}

		// The binding name of a control ("Key.Space"), the names PlayInputSummary reports.
		static std::string MakeControlName(InputBinding::Control control)
		{
			return InputBinding{ .Target = control }.ToString();
		}

		// The value of `axis` with the largest magnitude over the connected gamepads (the lowest gamepad on a tie), as
		// InputActionMap reads gamepad axes.
		static float ReadLargestGamepadAxis(const InputState& devices, InputPhase phase, GamepadAxis axis)
		{
			float largest = 0.0f;
			for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
			{
				if (!devices.IsGamepadConnected(phase, gamepad))
					continue;
				const float value = devices.GetGamepadAxis(phase, gamepad, axis);
				if (std::abs(value) > std::abs(largest))
					largest = value;
			}
			return largest;
		}

		// M63: `definition` with every binding by its canonical name (InputBinding::ToString), so two spellings of one control
		// compare equal; a name that does not parse is kept as written.
		static InputActionDefinition CanonicalizeBindings(const InputActionDefinition& definition)
		{
			const auto canonical = [](std::string& name)
			{
				if (const Result<InputBinding> binding = InputBinding::Parse(name); binding.has_value())
					name = binding->ToString();
			};
			InputActionDefinition canonicalized = definition;
			std::ranges::for_each(canonicalized.Bindings, canonical);
			std::ranges::for_each(canonicalized.Positive, canonical);
			std::ranges::for_each(canonicalized.Negative, canonical);
			if (!canonicalized.Gamepad.empty())
				canonical(canonicalized.Gamepad);
			return canonicalized;
		}

	}

	namespace {

		// The devices' InputState with the live cursor and gamepad connections, which InputState reports only in its latched
		// views: MouseDelta moves from the live position, and injected gamepad events connect their gamepad first (see the
		// class comment in the header). PlayInput keeps one for the applied ticks and, while W-CLOCK's frame preview has shown
		// input the ticks have not applied, one for the frame view.
		struct TrackedDevices
		{
			InputState Input{};
			glm::vec2 MousePosition{ 0.0f };
			bool HasMousePosition = false;
			std::array<bool, MaxGamepads> GamepadConnected{};

			// Applies one queued device event (any type but Action; Tap already expanded).
			void Apply(const PlayInputEvent& event);
			// Moves the live cursor to `position` through a MouseMoveEvent.
			void MoveMouse(const glm::vec2& position);
			// Injects a Connected event for `gamepad` unless it is connected.
			void EnsureGamepadConnected(uint32_t gamepad);
			// Applies a device's Connected or Disconnected event at once (`gamepad.Gamepad` < MaxGamepads).
			void SetGamepadConnection(const GamepadEvent& gamepad);
			// Gives this state the levels `applied` holds (keys, mouse buttons, the cursor, gamepad connections, buttons and
			// axes), injecting an event for each that differs, so W-CLOCK's frame view converges to the applied ticks.
			// `applied`'s Step view must be its live state (a tick has just latched it); this state's Step view is read the
			// same way, so it is latched first: nothing else reads the frame view's state's Step side.
			void TakeLevels(const TrackedDevices& applied);
		};

	}

	struct PlayInput::State
	{
		// The devices as the applied ticks left them: the Step view every fixed step reads, and the Frame view unless W-CLOCK's
		// frame preview shows more (Frame).
		TrackedDevices Devices;
		InputActionMap Actions;
		std::vector<InjectedAction> Injected; // parallel to the actions' indexes
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3B): the project's actions (ResetActionBindings), and
		// per action, parallel to the indexes, the latches of each view (indexed by InputPhase) that still report no edge from
		// the action's bindings after a rebinding; TickSinceFrameLatch, whether ApplyTick ran since the last LatchFrame, so the
		// next frame latch takes edges from before a rebinding made now.
		InputActionMap ProjectActions;
		std::vector<std::array<uint8_t, PhaseCount>> MutedLatches;
		bool TickSinceFrameLatch = false;
		// The events not applied yet, by tick; each tick's list in queue order. Ordered, so iteration is canonical.
		std::map<uint64_t, std::vector<QueuedEvent>> Queued;
		std::vector<PlayInputEvent> LastApplied;
		uint64_t NextTick = 0;
		// W-CLOCK (Docs/Decisions/0033-m22-contract.md decision 12). FramePreview: SetFramePreview. Frame: the frame view's own
		// device state, which LatchFrame latches and gives to Devices' Frame view (InputState::SetFrameView), from the first
		// preview that applies an event until the frame view no longer differs from the applied ticks, or until a frame is
		// latched without the preview (DropFramePreview): created as a copy of Devices (with its pending Frame changes), it
		// takes every previewed event once, then at each tick the events and levels that tick applied that it has not seen
		// (CatchUpFrame). FrameAhead: the preview has applied events since the last tick, so Frame holds input Devices does
		// not.
		bool FramePreview = false;
		std::optional<TrackedDevices> Frame{};
		bool FrameAhead = false;
		// M22 (C22.3, the text latch; Docs/Decisions/0033-m22-contract.md decision 46). StepText: the last LatchStepText's
		// characters; PendingFrameText: every step text latched since the last LatchFrame, in order; FrameText: what the last
		// LatchFrame took from it. Text events are never previewed.
		std::string StepText{};
		std::string PendingFrameText{};
		std::string FrameText{};
		// M28 (decision 6): StepSignals, the signals the last ApplyTick applied; PendingFrameSignals, every step's since the
		// last LatchFrame; FrameSignals, what the last LatchFrame took from it. Ordered sets of names.
		std::set<std::string, std::less<>> StepSignals{};
		std::set<std::string, std::less<>> PendingFrameSignals{};
		std::set<std::string, std::less<>> FrameSignals{};

		// Applies one queued event (Tap already expanded) to the devices or the injected actions.
		void Apply(const PlayInputEvent& event);
		// Sets the injected button level of action `action`, recording the edge for both phases.
		void SetInjectedButton(uint32_t action, bool down);
		// Latches the injected actions' view of `phase`, and counts that latch against the rebound actions' muted edges.
		void LatchActions(InputPhase phase);
		// M63: mutes the binding edges of action `action` after a rebinding (see the header).
		void MuteBindingEdges(uint32_t action);
		// Whether action `action`'s binding edges are muted in `phase`'s view.
		[[nodiscard]] bool AreBindingEdgesMuted(InputPhase phase, uint32_t action) const;
		// W-CLOCK: applies to Frame (created from Devices first) the device input queued for NextTick that it has not
		// previewed yet, in queue order.
		void PreviewDeviceEvents();
		// W-CLOCK, after a tick applied `applied` (its queued list, in order) to Devices while Frame exists: Frame takes what it
		// has not seen of the tick, every scroll offset not previewed and the events after the tick's last previewed one,
		// then the applied levels (TrackedDevices::TakeLevels). Earlier injected events (input queued for the tick before a
		// device event the preview showed, QueueReleaseAll's releases) reach the frame view only through the levels, since
		// the frame view saw the device event first.
		void CatchUpFrame(std::span<const QueuedEvent> applied);
		// W-CLOCK: forgets Frame and what the preview applied to it, so a frame latched without the preview is Devices' own
		// frame view, exactly as without any preview (Devices' pending Frame changes are those since the last frame latch,
		// which SetFrameView drops like LatchFrame), and a later preview shows the queued device input anew.
		void DropFramePreview();
	};

	void PlayInput::State::Apply(const PlayInputEvent& event)
	{
		if (event.Type == PlayInputEventType::Action)
		{
			const std::optional<uint32_t> action = Actions.FindAction(event.Name);
			ENGINE_CORE_ASSERT(action.has_value(), "PlayInput: queued action event for the unknown action '{}'", event.Name);
			if (!action.has_value())
				return;
			if (event.HasValue)
				Injected[*action].Value = event.Value;
			else
				SetInjectedButton(*action, event.State == PlayInputEventState::Down);
			return;
		}
		if (event.Type == PlayInputEventType::Signal)
		{
			StepSignals.insert(event.Name);
			return;
		}
		Devices.Apply(event);
	}

	void TrackedDevices::Apply(const PlayInputEvent& event)
	{
		switch (event.Type)
		{
			case PlayInputEventType::Action:
				ENGINE_CORE_ASSERT(false, "PlayInput: an action event is no device input");
				return;
			case PlayInputEventType::Signal:
				ENGINE_CORE_ASSERT(false, "PlayInput: a signal event is no device input");
				return;
			case PlayInputEventType::KeyInput:
				Input.Inject(KeyEvent{ .KeyCode = event.KeyCode,
					.Action = event.State == PlayInputEventState::Down ? ButtonAction::Pressed : ButtonAction::Released,
					.Modifiers = KeyModifiers::None,
					.Handled = false });
				return;
			case PlayInputEventType::MouseButtonInput:
				if (event.HasPosition)
					MoveMouse(event.Position);
				Input.Inject(MouseButtonEvent{ .Button = event.Button,
					.Action = event.State == PlayInputEventState::Down ? ButtonAction::Pressed : ButtonAction::Released,
					.Modifiers = KeyModifiers::None,
					.Handled = false });
				return;
			case PlayInputEventType::MouseMove:
				MoveMouse(event.Position);
				return;
			case PlayInputEventType::MouseDelta:
				// The first MouseMoveEvent only sets InputState's cursor (no delta), so a delta as the first mouse input sets the
				// starting position first.
				if (!HasMousePosition)
					MoveMouse(MousePosition);
				MoveMouse(MousePosition + event.Delta);
				return;
			case PlayInputEventType::Scroll:
				Input.Inject(MouseScrollEvent{ .Offset = event.Delta, .Handled = false });
				return;
			case PlayInputEventType::GamepadButtonInput:
				EnsureGamepadConnected(event.Gamepad);
				Input.Inject(GamepadEvent{ .Gamepad = event.Gamepad,
					.Kind = GamepadEventKind::Button,
					.Button = event.GamepadButtonCode,
					.Pressed = event.State == PlayInputEventState::Down,
					.Axis = GamepadAxis::LeftX,
					.Value = 0.0f,
					.Handled = false });
				return;
			case PlayInputEventType::GamepadAxisInput:
				EnsureGamepadConnected(event.Gamepad);
				Input.Inject(GamepadEvent{ .Gamepad = event.Gamepad,
					.Kind = GamepadEventKind::Axis,
					.Button = GamepadButton::South,
					.Pressed = false,
					.Axis = event.Axis,
					.Value = event.Value,
					.Handled = false });
				return;
			case PlayInputEventType::Text:
				for (const uint32_t codepoint : Utils::DecodeUtf8(event.Text))
					Input.Inject(CharEvent{ .Codepoint = codepoint, .Handled = false });
				return;
		}
		ENGINE_CORE_ASSERT(false, "PlayInput: unknown PlayInputEventType {}", std::to_underlying(event.Type));
	}

	void PlayInput::State::SetInjectedButton(uint32_t action, bool down)
	{
		InjectedAction& injected = Injected[action];
		if (injected.Down == down)
			return;
		injected.Down = down;
		for (size_t phase = 0; phase < PhaseCount; ++phase)
		{
			if (down)
				injected.PendingPressed[phase] = true;
			else
				injected.PendingReleased[phase] = true;
		}
	}

	void TrackedDevices::MoveMouse(const glm::vec2& position)
	{
		Input.Inject(MouseMoveEvent{ .Position = position, .Handled = false });
		// InputState ignores a position that is not finite; the live cursor stays where InputState keeps it.
		if (Utils::IsFinite(position))
		{
			MousePosition = position;
			HasMousePosition = true;
		}
	}

	void TrackedDevices::EnsureGamepadConnected(uint32_t gamepad)
	{
		if (gamepad >= MaxGamepads || GamepadConnected[gamepad])
			return;
		Input.Inject(GamepadEvent{ .Gamepad = gamepad,
			.Kind = GamepadEventKind::Connected,
			.Button = GamepadButton::South,
			.Pressed = false,
			.Axis = GamepadAxis::LeftX,
			.Value = 0.0f,
			.Handled = false });
		GamepadConnected[gamepad] = true;
	}

	void TrackedDevices::SetGamepadConnection(const GamepadEvent& gamepad)
	{
		ENGINE_CORE_ASSERT(gamepad.Gamepad < MaxGamepads, "PlayInput: gamepad {} does not exist", gamepad.Gamepad);
		Input.Inject(gamepad);
		GamepadConnected[gamepad.Gamepad] = gamepad.Kind == GamepadEventKind::Connected;
	}

	void TrackedDevices::TakeLevels(const TrackedDevices& applied)
	{
		const InputState& target = applied.Input;
		Input.LatchStep();
		for (size_t code = 0; code < KeyCodeCount; ++code)
		{
			const auto key = static_cast<Key>(code);
			if (KeyToString(key).empty())
				continue;
			const bool down = target.IsKeyDown(InputPhase::Step, key);
			if (Input.IsKeyDown(InputPhase::Step, key) != down)
			{
				Input.Inject(KeyEvent{ .KeyCode = key,
					.Action = down ? ButtonAction::Pressed : ButtonAction::Released,
					.Modifiers = KeyModifiers::None,
					.Handled = false });
			}
		}
		for (size_t code = 0; code < MouseButtonCount; ++code)
		{
			const auto button = static_cast<MouseButton>(code);
			const bool down = target.IsMouseButtonDown(InputPhase::Step, button);
			if (Input.IsMouseButtonDown(InputPhase::Step, button) != down)
			{
				Input.Inject(MouseButtonEvent{ .Button = button,
					.Action = down ? ButtonAction::Pressed : ButtonAction::Released,
					.Modifiers = KeyModifiers::None,
					.Handled = false });
			}
		}
		const glm::vec2 position = target.GetMousePosition(InputPhase::Step);
		if (applied.HasMousePosition && (!HasMousePosition || Input.GetMousePosition(InputPhase::Step) != position))
			MoveMouse(position);
		for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
		{
			const bool connected = target.IsGamepadConnected(InputPhase::Step, gamepad);
			const bool wasConnected = Input.IsGamepadConnected(InputPhase::Step, gamepad);
			if (connected != wasConnected)
			{
				SetGamepadConnection(GamepadEvent{ .Gamepad = gamepad,
					.Kind = connected ? GamepadEventKind::Connected : GamepadEventKind::Disconnected,
					.Button = GamepadButton::South,
					.Pressed = false,
					.Axis = GamepadAxis::LeftX,
					.Value = 0.0f,
					.Handled = false });
			}
			if (!connected)
				continue;
			// A gamepad that connects here starts at rest, as InputState keeps every unconnected gamepad.
			for (size_t code = 0; code < GamepadButtonCount; ++code)
			{
				const auto button = static_cast<GamepadButton>(code);
				const bool down = target.IsGamepadButtonDown(InputPhase::Step, gamepad, button);
				if ((wasConnected && Input.IsGamepadButtonDown(InputPhase::Step, gamepad, button)) != down)
				{
					Input.Inject(GamepadEvent{ .Gamepad = gamepad,
						.Kind = GamepadEventKind::Button,
						.Button = button,
						.Pressed = down,
						.Axis = GamepadAxis::LeftX,
						.Value = 0.0f,
						.Handled = false });
				}
			}
			const auto injectAxis = [this, gamepad](GamepadAxis axis, float value)
			{
				Input.Inject(GamepadEvent{ .Gamepad = gamepad,
					.Kind = GamepadEventKind::Axis,
					.Button = GamepadButton::South,
					.Pressed = false,
					.Axis = axis,
					.Value = value,
					.Handled = false });
			};
			for (size_t code = 0; code < GamepadAxisCount; ++code)
			{
				const auto axis = static_cast<GamepadAxis>(code);
				const float value = target.GetGamepadAxis(InputPhase::Step, gamepad, axis);
				// M34: a trigger's button level depends on the history of its values (InputState's hysteresis), so one whose
				// level differs goes through the far end of its range first: a value that ends down is at least the release
				// threshold and one that ends up is below the press threshold, so the target's value then keeps the level.
				// (The step view read here is the one latched above, before any of these events.)
				const bool down = target.IsGamepadTriggerDown(InputPhase::Step, gamepad, axis);
				const bool wasDown = wasConnected && Input.IsGamepadTriggerDown(InputPhase::Step, gamepad, axis);
				const float current = wasConnected ? Input.GetGamepadAxis(InputPhase::Step, gamepad, axis) : 0.0f;
				if (wasDown != down)
				{
					const float farEnd = down ? 1.0f : 0.0f;
					injectAxis(axis, farEnd);
					if (farEnd != value)
						injectAxis(axis, value);
				}
				else if (current != value)
				{
					injectAxis(axis, value);
				}
			}
		}
	}

	void PlayInput::State::LatchActions(InputPhase phase)
	{
		const size_t index = Utils::PhaseIndex(phase);
		for (InjectedAction& injected : Injected)
		{
			injected.Views[index] = InjectedAction::View{ .Down = injected.Down,
				.Pressed = injected.PendingPressed[index],
				.Released = injected.PendingReleased[index],
				.Value = injected.Value };
			injected.PendingPressed[index] = false;
			injected.PendingReleased[index] = false;
		}
		for (std::array<uint8_t, PhaseCount>& muted : MutedLatches)
		{
			if (muted[index] > 0)
				--muted[index];
		}
	}

	void PlayInput::State::MuteBindingEdges(uint32_t action)
	{
		// The step view's next latch holds only later ticks' edges; the frame view's next one also holds the edges of every
		// tick applied since the previous frame latch, which came before this rebinding.
		std::array<uint8_t, PhaseCount>& muted = MutedLatches[action];
		muted[Utils::PhaseIndex(InputPhase::Step)] = 1;
		muted[Utils::PhaseIndex(InputPhase::Frame)] = TickSinceFrameLatch ? 2 : 1;
	}

	bool PlayInput::State::AreBindingEdgesMuted(InputPhase phase, uint32_t action) const
	{
		return MutedLatches[action][Utils::PhaseIndex(phase)] > 0;
	}

	void PlayInput::State::PreviewDeviceEvents()
	{
		const auto queued = Queued.find(NextTick);
		if (queued == Queued.end())
			return;
		for (QueuedEvent& entry : queued->second)
		{
			PlayInputEvent previewed{};
			if (entry.Event.Type == PlayInputEventType::Scroll)
			{
				// What devices added to the scroll since the last preview: scrolling sums, so the frame view takes each part once.
				const glm::vec2 unseen = entry.DeviceDelta - entry.PreviewedDelta;
				if (unseen == glm::vec2(0.0f))
					continue;
				previewed = PlayInputEvent{ .Type = PlayInputEventType::Scroll, .Delta = unseen };
				entry.PreviewedDelta = entry.DeviceDelta;
			}
			else
			{
				if (!entry.FromDevice || entry.Previewed)
					continue;
				previewed = entry.Event;
				entry.Previewed = true;
			}
			if (!Frame.has_value())
				Frame = Devices;
			Frame->Apply(previewed);
			FrameAhead = true;
		}
	}

	void PlayInput::State::CatchUpFrame(std::span<const QueuedEvent> applied)
	{
		ENGINE_CORE_ASSERT(Frame.has_value(), "PlayInput: no frame view state to catch up");
		size_t firstUnseen = 0;
		for (size_t index = 0; index < applied.size(); ++index)
		{
			if (applied[index].Previewed || applied[index].PreviewedDelta != glm::vec2(0.0f))
				firstUnseen = index + 1;
		}
		for (size_t index = 0; index < applied.size(); ++index)
		{
			const PlayInputEvent& event = applied[index].Event;
			if (event.Type == PlayInputEventType::Action || event.Type == PlayInputEventType::Signal)
				continue;
			if (event.Type == PlayInputEventType::Scroll)
			{
				const glm::vec2 unseen = event.Delta - applied[index].PreviewedDelta;
				if (unseen != glm::vec2(0.0f))
					Frame->Apply(PlayInputEvent{ .Type = PlayInputEventType::Scroll, .Delta = unseen });
				continue;
			}
			if (index >= firstUnseen)
				Frame->Apply(event);
		}
		Frame->TakeLevels(Devices);
		FrameAhead = false;
	}

	void PlayInput::State::DropFramePreview()
	{
		Frame.reset();
		FrameAhead = false;
		if (const auto queued = Queued.find(NextTick); queued != Queued.end())
		{
			for (QueuedEvent& entry : queued->second)
			{
				entry.Previewed = false;
				entry.PreviewedDelta = glm::vec2(0.0f);
			}
		}
	}

	Status ValidateInputActions(const InputSettings& settings)
	{
		ENGINE_TRY(Utils::MakeActionMap(settings));
		return {};
	}

	Status ValidatePlayInputEvent(const PlayInputEvent& event, const InputActionMap& actions)
	{
		switch (event.Type)
		{
			case PlayInputEventType::Action:
			{
				if (!actions.FindAction(event.Name).has_value())
				{
					std::vector<std::string> names;
					names.reserve(actions.GetActionCount());
					for (uint32_t action = 0; action < actions.GetActionCount(); ++action)
						names.push_back(actions.GetDefinition(action).Name);
					const std::vector<std::string> suggestions = FuzzySuggest(event.Name, names);
					std::string hint = MakeDidYouMeanHint(suggestions);
					if (hint.empty())
					{
						hint = names.empty() ? std::string("the project defines no actions: add one to the project setting Input.Actions")
											 : std::string("name an action of the project setting Input.Actions (exact, case-sensitive)");
					}
					return Utils::MakeMemberError("name", std::format("unknown action '{}'", event.Name), std::move(hint));
				}
				if (event.HasValue)
				{
					if (event.State != PlayInputEventState::Down)
						return Utils::MakeMemberError("state", "an action event sets a state or a value, not both", "give either state or value");
					if (!std::isfinite(event.Value) || event.Value < -1.0f || event.Value > 1.0f)
						return Utils::MakeMemberError("value", std::format("the value of action '{}' must be in [-1, 1] (got {})", event.Name, event.Value));
				}
				return {};
			}
			case PlayInputEventType::KeyInput:
				if (KeyToString(event.KeyCode).empty())
					return Utils::MakeMemberError("key", std::format("{} is not a key", std::to_underlying(event.KeyCode)), "name a key such as \"Space\" or \"A\"");
				return {};
			case PlayInputEventType::MouseButtonInput:
				if (MouseButtonToString(event.Button).empty())
					return Utils::MakeMemberError("button", std::format("{} is not a mouse button", std::to_underlying(event.Button)));
				if (event.HasPosition && !Utils::IsFinite(event.Position))
					return Utils::MakeMemberError("position", "the position must be finite");
				return {};
			case PlayInputEventType::MouseMove:
				if (!Utils::IsFinite(event.Position))
					return Utils::MakeMemberError("position", "the position must be finite");
				return {};
			case PlayInputEventType::MouseDelta:
			case PlayInputEventType::Scroll:
				if (!Utils::IsFinite(event.Delta))
					return Utils::MakeMemberError("delta", "the delta must be finite");
				return {};
			case PlayInputEventType::GamepadButtonInput:
				if (event.Gamepad >= MaxGamepads)
					return Utils::MakeMemberError("gamepad", std::format("gamepad {} does not exist: gamepads are 0 to {}", event.Gamepad, MaxGamepads - 1));
				if (GamepadButtonToString(event.GamepadButtonCode).empty())
					return Utils::MakeMemberError("button", std::format("{} is not a gamepad button", std::to_underlying(event.GamepadButtonCode)));
				return {};
			case PlayInputEventType::GamepadAxisInput:
			{
				if (event.Gamepad >= MaxGamepads)
					return Utils::MakeMemberError("gamepad", std::format("gamepad {} does not exist: gamepads are 0 to {}", event.Gamepad, MaxGamepads - 1));
				if (GamepadAxisToString(event.Axis).empty())
					return Utils::MakeMemberError("axis", std::format("{} is not a gamepad axis", std::to_underlying(event.Axis)));
				const float minimum = IsGamepadTrigger(event.Axis) ? 0.0f : -1.0f;
				if (!std::isfinite(event.Value) || event.Value < minimum || event.Value > 1.0f)
				{
					return Utils::MakeMemberError("value",
						std::format("the value of gamepad axis {} must be in [{}, 1] (got {})", GamepadAxisToString(event.Axis), minimum, event.Value),
						IsGamepadTrigger(event.Axis) ? "triggers go from 0 (released) to 1 (fully pressed)" : "sticks go from -1 to 1, up and right positive");
				}
				return {};
			}
			case PlayInputEventType::Text:
				if (event.Text.empty())
					return Utils::MakeMemberError("text", "the text must hold at least one character");
				if (!IsValidUtf8(event.Text))
					return Utils::MakeMemberError("text", std::format("the text is not valid UTF-8 (at byte {})", FindInvalidUtf8(event.Text)));
				return {};
			case PlayInputEventType::Signal:
				if (event.Name.empty() || event.Name.size() > MaxScriptSignalNameBytes)
				{
					return Utils::MakeMemberError("name", std::format("a signal's name holds 1 to {} bytes (got {})", MaxScriptSignalNameBytes, event.Name.size()),
						"name the decision, such as \"FrameTimeExceeded\"");
				}
				if (!IsValidUtf8(event.Name))
					return Utils::MakeMemberError("name", std::format("the signal's name is not valid UTF-8 (at byte {})", FindInvalidUtf8(event.Name)));
				return {};
		}
		return Utils::MakeMemberError("type", std::format("{} is not an input event type", std::to_underlying(event.Type)));
	}

	PlayInput::PlayInput()
		: m_State(CreateScope<State>())
	{
	}

	PlayInput::~PlayInput() = default;
	PlayInput::PlayInput(PlayInput&&) noexcept = default;
	PlayInput& PlayInput::operator=(PlayInput&&) noexcept = default;

	Result<PlayInput> PlayInput::Create(const InputSettings& settings)
	{
		Result<InputActionMap> actions = Utils::MakeActionMap(settings);
		if (!actions)
			return std::unexpected(std::move(actions).error());

		PlayInput input;
		input.m_State->ProjectActions = *actions;
		input.m_State->Actions = std::move(*actions);
		input.m_State->Injected.resize(input.m_State->Actions.GetActionCount());
		input.m_State->MutedLatches.resize(input.m_State->Actions.GetActionCount());
		return input;
	}

	Status PlayInput::Queue(uint64_t tick, const PlayInputEvent& event)
	{
		ENGINE_TRY(ValidatePlayInputEvent(event, m_State->Actions));
		if (tick < m_State->NextTick)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("tick {} already ran: the next tick is {}", tick, m_State->NextTick))
					.WithHint("stamp input for the next tick or a later one"));
		}

		if (event.State == PlayInputEventState::Tap && Utils::ReadsState(event))
		{
			// Tap is Down on its tick and Up on the next (§13.6), so both edges are observed.
			PlayInputEvent down = event;
			down.State = PlayInputEventState::Down;
			PlayInputEvent up = event;
			up.State = PlayInputEventState::Up;
			m_State->Queued[tick].push_back(QueuedEvent{ .Event = std::move(down) });
			m_State->Queued[tick + 1].push_back(QueuedEvent{ .Event = std::move(up) });
			return {};
		}
		m_State->Queued[tick].push_back(QueuedEvent{ .Event = event });
		return {};
	}

	void PlayInput::QueueReleaseAll(uint64_t tick)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(tick >= state.NextTick, "PlayInput::QueueReleaseAll at tick {}, which already ran (the next tick is {})", tick,
			state.NextTick);

		// The latest queued state: the live state with every queued event applied, on a scratch copy.
		State projected;
		projected.Devices = state.Devices;
		projected.Actions = state.Actions;
		projected.Injected = state.Injected;
		for (const auto& [queuedTick, events] : state.Queued)
		{
			for (const QueuedEvent& queued : events)
				projected.Apply(queued.Event);
		}
		InputState& latest = projected.Devices.Input;
		latest.LatchStep();

		std::vector<PlayInputEvent> releases;
		for (size_t code = 0; code < KeyCodeCount; ++code)
		{
			const auto key = static_cast<Key>(code);
			if (!KeyToString(key).empty() && latest.IsKeyDown(InputPhase::Step, key))
				releases.push_back(PlayInputEvent{ .Type = PlayInputEventType::KeyInput, .State = PlayInputEventState::Up, .KeyCode = key });
		}
		for (size_t code = 0; code < MouseButtonCount; ++code)
		{
			const auto button = static_cast<MouseButton>(code);
			if (latest.IsMouseButtonDown(InputPhase::Step, button))
				releases.push_back(PlayInputEvent{ .Type = PlayInputEventType::MouseButtonInput, .State = PlayInputEventState::Up, .Button = button });
		}
		for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
		{
			if (!latest.IsGamepadConnected(InputPhase::Step, gamepad))
				continue;
			for (size_t code = 0; code < GamepadButtonCount; ++code)
			{
				const auto button = static_cast<GamepadButton>(code);
				if (latest.IsGamepadButtonDown(InputPhase::Step, gamepad, button))
				{
					releases.push_back(PlayInputEvent{
						.Type = PlayInputEventType::GamepadButtonInput, .State = PlayInputEventState::Up, .Gamepad = gamepad, .GamepadButtonCode = button });
				}
			}
			for (size_t code = 0; code < GamepadAxisCount; ++code)
			{
				const auto axis = static_cast<GamepadAxis>(code);
				if (latest.GetGamepadAxis(InputPhase::Step, gamepad, axis) != 0.0f)
				{
					releases.push_back(
						PlayInputEvent{ .Type = PlayInputEventType::GamepadAxisInput, .Value = 0.0f, .Gamepad = gamepad, .Axis = axis });
				}
			}
		}
		for (uint32_t action = 0; action < projected.Actions.GetActionCount(); ++action)
		{
			const InjectedAction& injected = projected.Injected[action];
			const std::string& name = projected.Actions.GetDefinition(action).Name;
			if (injected.Down)
				releases.push_back(PlayInputEvent{ .Type = PlayInputEventType::Action, .Name = name, .State = PlayInputEventState::Up });
			if (injected.Value != 0.0f)
				releases.push_back(PlayInputEvent{ .Type = PlayInputEventType::Action, .Name = name, .HasValue = true, .Value = 0.0f });
		}

		std::vector<QueuedEvent>& events = state.Queued[tick];
		std::vector<QueuedEvent> queuedReleases;
		queuedReleases.reserve(releases.size());
		for (PlayInputEvent& release : releases)
			queuedReleases.push_back(QueuedEvent{ .Event = std::move(release) });
		events.insert(events.begin(), std::make_move_iterator(queuedReleases.begin()), std::make_move_iterator(queuedReleases.end()));
		if (events.empty())
			state.Queued.erase(tick);
	}

	void PlayInput::QueueDeviceEvent(const Event& event)
	{
		State& state = *m_State;
		std::optional<PlayInputEvent> converted;
		std::visit(Overloaded{
					   [&converted](const KeyEvent& key)
		{
			// Key repeats change no input state (InputState ignores them) and are no game input.
			if (key.Action == ButtonAction::Repeated)
				return;
			converted = PlayInputEvent{ .Type = PlayInputEventType::KeyInput,
				.State = key.Action == ButtonAction::Pressed ? PlayInputEventState::Down : PlayInputEventState::Up,
				.KeyCode = key.KeyCode };
		},
					   [&converted](const MouseButtonEvent& button)
		{
			converted = PlayInputEvent{ .Type = PlayInputEventType::MouseButtonInput,
				.State = button.Action == ButtonAction::Released ? PlayInputEventState::Up : PlayInputEventState::Down,
				.Button = button.Button };
		},
					   [&converted](const MouseMoveEvent& move)
		{
			converted = PlayInputEvent{ .Type = PlayInputEventType::MouseMove, .Position = move.Position };
		},
					   [&converted](const MouseScrollEvent& scroll)
		{
			converted = PlayInputEvent{ .Type = PlayInputEventType::Scroll, .Delta = scroll.Offset };
		},
					   [&converted, &state](const GamepadEvent& gamepad)
		{
			switch (gamepad.Kind)
			{
				case GamepadEventKind::Connected:
				case GamepadEventKind::Disconnected:
					// Connection changes are no replayable input: they apply at once.
					if (gamepad.Gamepad < MaxGamepads)
					{
						state.Devices.SetGamepadConnection(gamepad);
						if (state.Frame.has_value())
							state.Frame->SetGamepadConnection(gamepad);
					}
					return;
				case GamepadEventKind::Button:
					converted = PlayInputEvent{ .Type = PlayInputEventType::GamepadButtonInput,
						.State = gamepad.Pressed ? PlayInputEventState::Down : PlayInputEventState::Up,
						.Gamepad = gamepad.Gamepad,
						.GamepadButtonCode = gamepad.Button };
					return;
				case GamepadEventKind::Axis:
					converted = PlayInputEvent{ .Type = PlayInputEventType::GamepadAxisInput, .Value = gamepad.Value, .Gamepad = gamepad.Gamepad, .Axis = gamepad.Axis };
					return;
			}
		},
					   [&converted](const CharEvent& character)
		{
			std::string text = Utils::EncodeUtf8(character.Codepoint);
			if (!text.empty())
				converted = PlayInputEvent{ .Type = PlayInputEventType::Text, .Text = std::move(text) };
		},
					   [](const auto& /*other*/)
		{
			// Window and file-drop events are no game input.
		} },
			event);

		// A device event outside the ranges the queue accepts (a key GLFW does not name, a stray gamepad index) is no input
		// the game can read, so it is dropped like InputState drops it.
		if (!converted.has_value() || !ValidatePlayInputEvent(*converted, state.Actions).has_value())
			return;

		// Continuous sources are coalesced with what is queued for the same tick (see the header).
		std::vector<QueuedEvent>& events = state.Queued[state.NextTick];
		if (converted->Type == PlayInputEventType::Scroll)
		{
			const auto previous = std::ranges::find_if(events.rbegin(), events.rend(), [](const QueuedEvent& queued)
			{
				return queued.Event.Type == PlayInputEventType::Scroll;
			});
			if (previous != events.rend())
			{
				previous->Event.Delta += converted->Delta;
				previous->DeviceDelta += converted->Delta;
				return;
			}
		}
		else if (converted->Type == PlayInputEventType::MouseMove || converted->Type == PlayInputEventType::GamepadAxisInput)
		{
			const PlayInputEvent& latest = *converted;
			std::erase_if(events, [&latest](const QueuedEvent& queued)
			{
				if (queued.Event.Type != latest.Type)
					return false;
				return latest.Type == PlayInputEventType::MouseMove || (queued.Event.Gamepad == latest.Gamepad && queued.Event.Axis == latest.Axis);
			});
		}
		const glm::vec2 deviceDelta = converted->Type == PlayInputEventType::Scroll ? converted->Delta : glm::vec2(0.0f);
		events.push_back(QueuedEvent{ .Event = std::move(*converted), .FromDevice = true, .DeviceDelta = deviceDelta });
	}

	void PlayInput::ApplyTick(uint64_t tick)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(tick == state.NextTick, "PlayInput::ApplyTick({}) out of order: the next tick is {}", tick, state.NextTick);
		std::vector<QueuedEvent> applied;
		if (const auto queued = state.Queued.find(tick); queued != state.Queued.end())
		{
			applied = std::move(queued->second);
			state.Queued.erase(queued);
		}
		state.LastApplied.clear();
		state.LastApplied.reserve(applied.size());
		for (const QueuedEvent& queued : applied)
			state.LastApplied.push_back(queued.Event);
		state.StepSignals.clear();
		for (const PlayInputEvent& event : state.LastApplied)
			state.Apply(event);
		state.PendingFrameSignals.insert(state.StepSignals.begin(), state.StepSignals.end());
		state.Devices.Input.LatchStep();
		state.LatchActions(InputPhase::Step);
		state.TickSinceFrameLatch = true;
		state.NextTick = tick + 1;
		if (state.Frame.has_value())
			state.CatchUpFrame(applied);
	}

	void PlayInput::LatchFrame()
	{
		State& state = *m_State;
		if (state.FramePreview)
			state.PreviewDeviceEvents();
		else if (state.Frame.has_value())
			state.DropFramePreview();
		if (state.Frame.has_value())
		{
			state.Frame->Input.LatchFrame();
			state.Devices.Input.SetFrameView(state.Frame->Input);
			// Once the ticks have applied everything it previewed and the frame view has latched what they applied, the frame
			// view's state holds what Devices holds again, so Devices latches its own frame view until the next preview.
			if (!state.FrameAhead)
				state.Frame.reset();
		}
		else
		{
			state.Devices.Input.LatchFrame();
		}
		state.LatchActions(InputPhase::Frame);
		state.TickSinceFrameLatch = false;
		// The text latch (C22.3): the frame's text is every step text latched since the previous frame.
		state.FrameText = std::exchange(state.PendingFrameText, std::string());
		// M28 (decision 6): the frame's signals are those of every tick applied since the previous frame.
		state.FrameSignals = std::exchange(state.PendingFrameSignals, {});
	}

	void PlayInput::SetFramePreview(bool enabled)
	{
		m_State->FramePreview = enabled;
	}

	bool PlayInput::IsFramePreviewEnabled() const
	{
		return m_State->FramePreview;
	}

	void PlayInput::LatchStepText()
	{
		State& state = *m_State;
		state.StepText.clear();
		for (const PlayInputEvent& event : state.LastApplied)
		{
			if (event.Type == PlayInputEventType::Text)
				state.StepText += event.Text;
		}
		state.PendingFrameText += state.StepText;
	}

	std::string_view PlayInput::GetText(InputPhase phase) const
	{
		return phase == InputPhase::Step ? m_State->StepText : m_State->FrameText;
	}

	static_assert(MaxScriptSignalNameBytes == MaxReplaySignalNameBytes, "a replay holds every signal name a script posts");

	Status PlayInput::QueueSignal(std::string_view name)
	{
		State& state = *m_State;
		const PlayInputEvent signal{ .Type = PlayInputEventType::Signal, .Name = std::string(name) };
		ENGINE_TRY(ValidatePlayInputEvent(signal, state.Actions));
		std::vector<QueuedEvent>& events = state.Queued[state.NextTick];
		size_t signals = 0;
		for (const QueuedEvent& queued : events)
		{
			if (queued.Event.Type != PlayInputEventType::Signal)
				continue;
			if (queued.Event.Name == name)
				return {};
			++signals;
		}
		if (signals >= MaxScriptSignalsPerTick)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("a tick takes at most {} distinct signals", MaxScriptSignalsPerTick))
					.WithHint("post one signal per decision, not one per frame value"));
		}
		events.push_back(QueuedEvent{ .Event = signal, .FromDevice = false });
		return {};
	}

	bool PlayInput::WasSignalled(InputPhase phase, std::string_view name) const
	{
		const auto& signals = phase == InputPhase::Step ? m_State->StepSignals : m_State->FrameSignals;
		return signals.contains(name);
	}

	uint64_t PlayInput::GetNextTick() const
	{
		return m_State->NextTick;
	}

	size_t PlayInput::GetQueuedEventCount() const
	{
		size_t count = 0;
		for (const auto& [tick, events] : m_State->Queued)
			count += events.size();
		return count;
	}

	std::span<const PlayInputEvent> PlayInput::GetLastAppliedEvents() const
	{
		return m_State->LastApplied;
	}

	const InputState& PlayInput::GetDevices() const
	{
		return m_State->Devices.Input;
	}

	const InputActionMap& PlayInput::GetActions() const
	{
		return m_State->Actions;
	}

	Status PlayInput::SetActionBindings(const InputActionDefinition& definition)
	{
		State& state = *m_State;
		ENGINE_TRY_ASSIGN(InputActionMap rebound, state.Actions.WithBindings(definition));
		state.Actions = std::move(rebound);
		if (const std::optional<uint32_t> action = state.Actions.FindAction(definition.Name); action.has_value())
			state.MuteBindingEdges(*action);
		return {};
	}

	Status PlayInput::ResetActionBindings(std::optional<std::string_view> action)
	{
		State& state = *m_State;
		if (action.has_value() && !state.Actions.FindAction(*action).has_value())
			return MakeError(ErrorCode::NotFound, "INPUT_UNKNOWN_ACTION: no action '{}'", *action);
		// The project's map with every change kept but the reset ones: the project's own lists come back whole, a list longer
		// than MaxActionBindings included, and each kept change went through WithBindings once already.
		InputActionMap restored = state.ProjectActions;
		std::vector<uint32_t> reset;
		for (const InputActionDefinition& changed : GetChangedActions())
		{
			if (!action.has_value() || changed.Name == *action)
			{
				if (const std::optional<uint32_t> index = restored.FindAction(changed.Name); index.has_value())
					reset.push_back(*index);
				continue;
			}
			Result<InputActionMap> kept = restored.WithBindings(changed);
			ENGINE_CORE_ASSERT(kept.has_value(), "a kept rebinding of '{}' is refused", changed.Name);
			if (kept.has_value())
				restored = std::move(*kept);
		}
		state.Actions = std::move(restored);
		for (const uint32_t index : reset)
			state.MuteBindingEdges(index);
		return {};
	}

	const InputActionMap& PlayInput::GetProjectActions() const
	{
		return m_State->ProjectActions;
	}

	std::vector<InputActionDefinition> PlayInput::GetChangedActions() const
	{
		const State& state = *m_State;
		std::vector<InputActionDefinition> changed;
		for (uint32_t action = 0; action < state.Actions.GetActionCount(); ++action)
		{
			const InputActionDefinition& current = state.Actions.GetDefinition(action);
			if (Utils::CanonicalizeBindings(current) != Utils::CanonicalizeBindings(state.ProjectActions.GetDefinition(action)))
				changed.push_back(current);
		}
		return changed;
	}

	bool PlayInput::IsActionDown(InputPhase phase, uint32_t action) const
	{
		ENGINE_CORE_ASSERT(action < m_State->Actions.GetActionCount(), "PlayInput: action {} does not exist", action);
		return m_State->Actions.IsDown(m_State->Devices.Input, phase, action) || m_State->Injected[action].Views[Utils::PhaseIndex(phase)].Down;
	}

	bool PlayInput::WasActionPressed(InputPhase phase, uint32_t action) const
	{
		ENGINE_CORE_ASSERT(action < m_State->Actions.GetActionCount(), "PlayInput: action {} does not exist", action);
		const bool bound = !m_State->AreBindingEdgesMuted(phase, action) && m_State->Actions.WasPressed(m_State->Devices.Input, phase, action);
		return bound || m_State->Injected[action].Views[Utils::PhaseIndex(phase)].Pressed;
	}

	bool PlayInput::WasActionReleased(InputPhase phase, uint32_t action) const
	{
		ENGINE_CORE_ASSERT(action < m_State->Actions.GetActionCount(), "PlayInput: action {} does not exist", action);
		const bool bound = !m_State->AreBindingEdgesMuted(phase, action) && m_State->Actions.WasReleased(m_State->Devices.Input, phase, action);
		return bound || m_State->Injected[action].Views[Utils::PhaseIndex(phase)].Released;
	}

	float PlayInput::GetActionAxis(InputPhase phase, uint32_t action) const
	{
		ENGINE_CORE_ASSERT(action < m_State->Actions.GetActionCount(), "PlayInput: action {} does not exist", action);
		const InputActionMap& actions = m_State->Actions;
		// A Button action's axis is 1 while it is down (InputActionMap's rule), an injected button use counting as a binding.
		const float bound = actions.GetDefinition(action).Type == InputActionType::Button ? (IsActionDown(phase, action) ? 1.0f : 0.0f)
																						  : actions.GetAxis(m_State->Devices.Input, phase, action);
		const float injected = m_State->Injected[action].Views[Utils::PhaseIndex(phase)].Value;
		return std::abs(injected) >= std::abs(bound) ? injected : bound;
	}

	PlayInputSummary PlayInput::GetSummary(InputPhase phase) const
	{
		const InputState& devices = m_State->Devices.Input;
		PlayInputSummary summary;
		const auto add = [&summary](std::string name, bool down, bool pressed, bool released)
		{
			if (down)
				summary.Down.push_back(name);
			if (pressed)
				summary.Pressed.push_back(name);
			if (released)
				summary.Released.push_back(std::move(name));
		};

		for (size_t code = 0; code < KeyCodeCount; ++code)
		{
			const auto key = static_cast<Key>(code);
			if (KeyToString(key).empty())
				continue;
			const bool down = devices.IsKeyDown(phase, key);
			const bool pressed = devices.WasKeyPressed(phase, key);
			const bool released = devices.WasKeyReleased(phase, key);
			if (down || pressed || released)
				add(Utils::MakeControlName(key), down, pressed, released);
		}
		for (size_t code = 0; code < MouseButtonCount; ++code)
		{
			const auto button = static_cast<MouseButton>(code);
			const bool down = devices.IsMouseButtonDown(phase, button);
			const bool pressed = devices.WasMouseButtonPressed(phase, button);
			const bool released = devices.WasMouseButtonReleased(phase, button);
			if (down || pressed || released)
				add(Utils::MakeControlName(button), down, pressed, released);
		}
		for (size_t code = 0; code < GamepadButtonCount; ++code)
		{
			const auto button = static_cast<GamepadButton>(code);
			bool down = false;
			bool pressed = false;
			bool released = false;
			for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
			{
				if (!devices.IsGamepadConnected(phase, gamepad))
					continue;
				down = down || devices.IsGamepadButtonDown(phase, gamepad, button);
				pressed = pressed || devices.WasGamepadButtonPressed(phase, gamepad, button);
				released = released || devices.WasGamepadButtonReleased(phase, gamepad, button);
			}
			if (down || pressed || released)
				add(Utils::MakeControlName(button), down, pressed, released);
		}
		for (size_t code = 0; code < GamepadAxisCount; ++code)
		{
			const auto axis = static_cast<GamepadAxis>(code);
			const float value = Utils::ReadLargestGamepadAxis(devices, phase, axis);
			if (value != 0.0f)
				summary.Axes.emplace(Utils::MakeControlName(axis), value);
		}

		const InputActionMap& actions = m_State->Actions;
		for (uint32_t action = 0; action < actions.GetActionCount(); ++action)
		{
			const InputActionDefinition& definition = actions.GetDefinition(action);
			std::string name = std::format("Action.{}", definition.Name);
			const bool down = IsActionDown(phase, action);
			const bool pressed = WasActionPressed(phase, action);
			const bool released = WasActionReleased(phase, action);
			if (definition.Type == InputActionType::Axis)
			{
				const float value = GetActionAxis(phase, action);
				if (value != 0.0f)
					summary.Axes.emplace(name, value);
			}
			if (down || pressed || released)
				add(std::move(name), down, pressed, released);
		}

		for (std::vector<std::string>* list : { &summary.Down, &summary.Pressed, &summary.Released })
			std::sort(list->begin(), list->end());
		return summary;
	}

	std::string_view PlayInputEventTypeToString(PlayInputEventType type)
	{
		switch (type)
		{
			case PlayInputEventType::Action:
				return "Action";
			case PlayInputEventType::KeyInput:
				return "Key";
			case PlayInputEventType::MouseButtonInput:
				return "MouseButton";
			case PlayInputEventType::MouseMove:
				return "MouseMove";
			case PlayInputEventType::MouseDelta:
				return "MouseDelta";
			case PlayInputEventType::Scroll:
				return "Scroll";
			case PlayInputEventType::GamepadButtonInput:
				return "GamepadButton";
			case PlayInputEventType::GamepadAxisInput:
				return "GamepadAxis";
			case PlayInputEventType::Text:
				return "Text";
			case PlayInputEventType::Signal:
				return "Signal";
		}
		ENGINE_CORE_ASSERT(false, "unknown PlayInputEventType");
		return "Unknown";
	}

	std::string_view PlayInputEventStateToString(PlayInputEventState state)
	{
		switch (state)
		{
			case PlayInputEventState::Down:
				return "Down";
			case PlayInputEventState::Up:
				return "Up";
			case PlayInputEventState::Tap:
				return "Tap";
		}
		ENGINE_CORE_ASSERT(false, "unknown PlayInputEventState");
		return "Unknown";
	}

}
