#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Platform/Input/InputState.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3F): gamepad rumble. Only Xbox-compatible pads rumble, on
// Windows, through XInput (the product owner's answer 6 to ADR 0060): Platform/Windows/GamepadRumbleWindows.cpp loads
// xinput1_4.dll from System32 at run time, as GLFW loads it for its own reads, never linking it, and sets a user index's
// vibration; Platform/Posix/GamepadRumblePosix.cpp has no backend and refuses with Unsupported naming the platform (ADR 0028
// decision 10). GLFW, which polls the pads (Window.h), has no rumble API and does not say which XInput user index a gamepad
// is, so the slot map (AssignRumbleDevice) reproduces its allocation: exact for one pad and for pads connected one at a time
// (Docs/Backlog.md §6).

namespace Engine {

	// The XInput user indexes are 0 to MaxXInputUsers - 1.
	inline constexpr uint32_t MaxXInputUsers = 4;
	// GLFW's joystick GUID of an XInput device begins with "xinput" in hex (Vendor/GLFW/src/win32_joystick.c), whatever its
	// user index.
	inline constexpr std::string_view XInputJoystickGuidPrefix = "78696e707574";

	// The XInput user index each gamepad (0 to MaxGamepads - 1) drives; nullopt for a gamepad without one.
	using GamepadRumbleSlots = std::array<std::optional<uint32_t>, MaxGamepads>;

	// The slot map: the XInput user index that gamepad `gamepad`, newly connected with the joystick GUID `joystickGuid`, drives.
	// For a GUID that begins with XInputJoystickGuidPrefix, the lowest user index that `connectedUsers` marks connected and no
	// other gamepad in `slots` holds, which reproduces GLFW's allocation (it gives a new XInput device, in ascending user
	// index, the first free joystick slot); nullopt for any other GUID, or when no such index is free. Pure.
	[[nodiscard]] std::optional<uint32_t> AssignRumbleDevice(const GamepadRumbleSlots& slots, uint32_t gamepad, std::string_view joystickGuid,
		const std::array<bool, MaxXInputUsers>& connectedUsers);

	// The platform's rumble backend: XInput's XInputGetCapabilities and XInputSetState, resolved from the library it loaded,
	// which it frees when destroyed. Main thread only, as the Window that owns it.
	class GamepadRumbleBackend
	{
	public:
		// Defined by the platform's backend only (Platform/Windows/, Platform/Posix/).
		struct Impl;

		// Restricts construction to Open; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class GamepadRumbleBackend;
		};

		// Use Open.
		GamepadRumbleBackend(ConstructionKey key, Scope<Impl> impl);
		~GamepadRumbleBackend();

		GamepadRumbleBackend(const GamepadRumbleBackend&) = delete;
		GamepadRumbleBackend& operator=(const GamepadRumbleBackend&) = delete;

		// Loads the backend. Errors: Unsupported on Linux and macOS, naming the platform, and on Windows when xinput1_4.dll
		// or one of its two functions is missing.
		[[nodiscard]] static Result<Scope<GamepadRumbleBackend>> Open();

		// Which XInput user indexes have a device now.
		[[nodiscard]] std::array<bool, MaxXInputUsers> GetConnectedUsers() const;

		// Drives user `user`'s low-frequency (left) and high-frequency (right) motors at `low` and `high` (each speed times
		// 65,535, rounded); 0 and 0 stop them. Errors: InvalidArgument for a user index of MaxXInputUsers or more, or a speed
		// outside [0, 1] or not finite; NotFound for a user index without a device; Io for another failure, naming the
		// system's error.
		[[nodiscard]] Status SetVibration(uint32_t user, float low, float high) const;
	private:
		Scope<Impl> m_Impl;
	};

	// The checks every rumble request takes before it reaches a backend: InvalidArgument for a gamepad index of MaxGamepads
	// or more (`gamepadLimit`, the index's own range) or a speed outside [0, 1] or not finite, naming it.
	[[nodiscard]] Status ValidateGamepadRumble(uint32_t gamepad, uint32_t gamepadLimit, float low, float high);

}
