#include "EnginePCH.h"
#include "Engine/Platform/GamepadRumble.h"

#include "Engine/Core/Error.h"

#include <cmath>
#include <format>

namespace Engine {

	std::optional<uint32_t> AssignRumbleDevice(const GamepadRumbleSlots& slots, uint32_t gamepad, std::string_view joystickGuid,
		const std::array<bool, MaxXInputUsers>& connectedUsers)
	{
		if (!joystickGuid.starts_with(XInputJoystickGuidPrefix))
			return std::nullopt;
		for (uint32_t user = 0; user < MaxXInputUsers; ++user)
		{
			if (!connectedUsers[user])
				continue;
			bool held = false;
			for (uint32_t other = 0; other < MaxGamepads; ++other)
				held = held || (other != gamepad && slots[other] == user);
			if (!held)
				return user;
		}
		return std::nullopt;
	}

	Status ValidateGamepadRumble(uint32_t gamepad, uint32_t gamepadLimit, float low, float high)
	{
		if (gamepad >= gamepadLimit)
			return MakeError(ErrorCode::InvalidArgument, "gamepad index {} is out of range: 0 to {}", gamepad, gamepadLimit - 1);
		for (const auto& [name, speed] : { std::pair<std::string_view, float>{ "low", low }, std::pair<std::string_view, float>{ "high", high } })
		{
			if (!std::isfinite(speed) || speed < 0.0f || speed > 1.0f)
				return MakeError(ErrorCode::InvalidArgument, "the {}-frequency motor's speed must be 0 to 1 (got {})", name, speed);
		}
		return {};
	}

}
