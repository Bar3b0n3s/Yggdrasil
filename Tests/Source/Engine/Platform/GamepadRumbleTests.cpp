#include "TestsPCH.h"
#include "Engine/Platform/GamepadRumble.h"

#include <doctest/doctest.h>

#include <array>
#include <limits>
#include <optional>
#include <string_view>

// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3F): the slot map and the platform's rumble backend. No pad
// is assumed: the backend is checked on user indexes without a device, and the motors themselves are the game's hand check.

namespace Engine {

	TEST_SUITE("Platform")
	{
		TEST_CASE("GamepadRumble: a newly connected XInput gamepad takes the lowest connected user index no other gamepad holds")
		{
			constexpr std::string_view XInputGuid = "78696e707574010000000000000000";
			constexpr std::string_view DirectInputGuid = "030000004c050000cc09000000000000";
			const std::array<bool, MaxXInputUsers> allConnected = { true, true, true, true };

			// One pad: user index 0.
			GamepadRumbleSlots slots{};
			slots[0] = AssignRumbleDevice(slots, 0, XInputGuid, { true, false, false, false });
			CHECK(slots[0] == 0u);
			// Pads connected one at a time take the next free index, as GLFW allocates them.
			slots[1] = AssignRumbleDevice(slots, 1, XInputGuid, { true, true, false, false });
			CHECK(slots[1] == 1u);
			// A pad that is no XInput device (a PlayStation or Switch pad through DirectInput) takes none.
			CHECK_FALSE(AssignRumbleDevice(slots, 2, DirectInputGuid, allConnected).has_value());
			// A disconnect frees its index, which the next XInput pad takes, whatever its gamepad slot.
			slots[0].reset();
			slots[3] = AssignRumbleDevice(slots, 3, XInputGuid, { true, true, false, false });
			CHECK(slots[3] == 0u);
			// Only connected user indexes are taken; with none free there is no device.
			CHECK(AssignRumbleDevice(slots, 0, XInputGuid, { false, true, true, false }) == 2u);
			CHECK_FALSE(AssignRumbleDevice(slots, 0, XInputGuid, { true, true, false, false }).has_value());
			// The gamepad's own previous index does not hold itself back.
			CHECK(AssignRumbleDevice(slots, 1, XInputGuid, { false, true, false, false }) == 1u);
			// A GUID shorter than the prefix, or empty, is no XInput device.
			CHECK_FALSE(AssignRumbleDevice(GamepadRumbleSlots{}, 0, "78696e", allConnected).has_value());
			CHECK_FALSE(AssignRumbleDevice(GamepadRumbleSlots{}, 0, "", allConnected).has_value());
		}

		TEST_CASE("GamepadRumble: the backend drives XInput on Windows and refuses on Linux and macOS, naming the platform")
		{
			Result<Scope<GamepadRumbleBackend>> backend = GamepadRumbleBackend::Open();
#if defined(ENGINE_PLATFORM_WINDOWS)
			// xinput1_4.dll is part of every supported Windows.
			REQUIRE_MESSAGE(backend.has_value(), backend.error().ToString());
			const GamepadRumbleBackend& rumble = **backend;
			const std::array<bool, MaxXInputUsers> connected = rumble.GetConnectedUsers();
			for (uint32_t user = 0; user < MaxXInputUsers; ++user)
			{
				CAPTURE(user);
				if (connected[user])
				{
					// A pad at hand: stopping its motors is harmless.
					CHECK(rumble.SetVibration(user, 0.0f, 0.0f).has_value());
					continue;
				}
				const Status driven = rumble.SetVibration(user, 0.5f, 0.25f);
				REQUIRE_FALSE(driven.has_value());
				CHECK(driven.error().GetCode() == ErrorCode::NotFound);
			}
			// Out of range, refused before XInput is called.
			CHECK(rumble.SetVibration(MaxXInputUsers, 0.0f, 0.0f).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(rumble.SetVibration(0, 1.5f, 0.0f).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(rumble.SetVibration(0, 0.0f, -0.1f).error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(rumble.SetVibration(0, std::numeric_limits<float>::quiet_NaN(), 0.0f).error().GetCode() == ErrorCode::InvalidArgument);
#else
			REQUIRE_FALSE(backend.has_value());
			CHECK(backend.error().GetCode() == ErrorCode::Unsupported);
	#if defined(ENGINE_PLATFORM_MACOS)
			CHECK(backend.error().GetMessageText().contains("macOS"));
	#else
			CHECK(backend.error().GetMessageText().contains("Linux"));
	#endif
#endif
		}
	}

}
