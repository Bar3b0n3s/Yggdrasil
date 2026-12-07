#include "EnginePCH.h"
#include "Engine/Platform/GamepadRumble.h"

// GamepadRumbleBackend on Linux and macOS (GamepadRumble.h; Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3F): no
// backend. Only Xbox-compatible pads rumble, on Windows (the product owner's answer 6 to ADR 0060; ADR 0028 decision 10:
// Windows backends only), so Open refuses with Unsupported naming the platform, as SharedLibrary::Load does there, and no
// backend is ever created.

#if defined(ENGINE_PLATFORM_LINUX) || defined(ENGINE_PLATFORM_MACOS)

	#include "Engine/Core/Error.h"

	#include <format>

namespace Engine {

	struct GamepadRumbleBackend::Impl
	{
	};

	namespace Utils {

		// The platform the refusal names.
		static std::string_view GetGamepadRumblePlatformName()
		{
	#if defined(ENGINE_PLATFORM_MACOS)
			return "macOS";
	#else
			return "Linux";
	#endif
		}

	}

	GamepadRumbleBackend::GamepadRumbleBackend(ConstructionKey /*key*/, Scope<Impl> impl)
		: m_Impl(std::move(impl))
	{
	}

	GamepadRumbleBackend::~GamepadRumbleBackend() = default;

	Result<Scope<GamepadRumbleBackend>> GamepadRumbleBackend::Open()
	{
		return std::unexpected(Error(ErrorCode::Unsupported,
			std::format("gamepad rumble drives Xbox-compatible pads through XInput on Windows only, not on {}", Utils::GetGamepadRumblePlatformName()))
				.WithHint("Input.IsGamepadRumbleSupported reports it; a game rumbles where it is true"));
	}

	std::array<bool, MaxXInputUsers> GamepadRumbleBackend::GetConnectedUsers() const
	{
		return {};
	}

	Status GamepadRumbleBackend::SetVibration(uint32_t user, float low, float high) const
	{
		ENGINE_TRY(ValidateGamepadRumble(user, MaxXInputUsers, low, high));
		return MakeError(ErrorCode::Unsupported, "gamepad rumble works on Windows only, not on {}", Utils::GetGamepadRumblePlatformName());
	}

}

#endif
