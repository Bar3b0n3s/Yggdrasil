#include "EnginePCH.h"
#include "Engine/Platform/GamepadRumble.h"

// GamepadRumbleBackend on Windows (GamepadRumble.h; Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3F):
// xinput1_4.dll loaded once with LoadLibraryExW from System32 only, its XInputGetCapabilities and XInputSetState resolved
// with GetProcAddress (<Xinput.h> for their types only: nothing links the library), and FreeLibrary at the end.

#if defined(ENGINE_PLATFORM_WINDOWS)

	#include "Engine/Core/Error.h"
	#include "Engine/Core/Log.h"

	#include <windows.h>
	#include <Xinput.h>

	#include <cmath>
	#include <format>
	#include <string>
	#include <system_error>

namespace Engine {

	struct GamepadRumbleBackend::Impl
	{
		using GetCapabilitiesFunction = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
		using SetStateFunction = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);

		HMODULE Library = nullptr;
		GetCapabilitiesFunction GetCapabilities = nullptr;
		SetStateFunction SetState = nullptr;

		Impl() = default;
		Impl(const Impl&) = delete;
		Impl& operator=(const Impl&) = delete;
		~Impl()
		{
			if (Library != nullptr && FreeLibrary(Library) == FALSE)
			{
				const DWORD code = GetLastError();
				ENGINE_CORE_WARN("Cannot unload xinput1_4.dll: {} (error {})", std::system_category().message(static_cast<int>(code)), code);
			}
		}
	};

	namespace Utils {

		// The address of `name` in `library` as a function pointer of type Function; null when it is missing.
		template<typename Function>
		[[nodiscard]] static Function FindXInputFunction(HMODULE library, const char* name)
		{
			// GetProcAddress returns every export as a FARPROC; the cast to the export's own type is the documented use.
			return reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(library, name)));
		}

		// A motor speed in [0, 1] as XInput's 0 to 65,535.
		[[nodiscard]] static WORD ToXInputSpeed(float speed)
		{
			return static_cast<WORD>(std::lround(static_cast<double>(speed) * 65535.0));
		}

	}

	GamepadRumbleBackend::GamepadRumbleBackend(ConstructionKey /*key*/, Scope<Impl> impl)
		: m_Impl(std::move(impl))
	{
	}

	GamepadRumbleBackend::~GamepadRumbleBackend() = default;

	Result<Scope<GamepadRumbleBackend>> GamepadRumbleBackend::Open()
	{
		Scope<Impl> impl = CreateScope<Impl>();
		impl->Library = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (impl->Library == nullptr)
		{
			const DWORD code = GetLastError();
			return std::unexpected(Error(ErrorCode::Unsupported,
				std::format("gamepad rumble needs XInput (xinput1_4.dll), which this system lacks: {} (error {})", std::system_category().message(static_cast<int>(code)), code))
					.WithHint("Xbox-compatible pads rumble on Windows 8 and later"));
		}
		impl->GetCapabilities = Utils::FindXInputFunction<Impl::GetCapabilitiesFunction>(impl->Library, "XInputGetCapabilities");
		impl->SetState = Utils::FindXInputFunction<Impl::SetStateFunction>(impl->Library, "XInputSetState");
		if (impl->GetCapabilities == nullptr || impl->SetState == nullptr)
			return MakeError(ErrorCode::Unsupported, "xinput1_4.dll lacks XInputGetCapabilities or XInputSetState");
		return CreateScope<GamepadRumbleBackend>(ConstructionKey(), std::move(impl));
	}

	std::array<bool, MaxXInputUsers> GamepadRumbleBackend::GetConnectedUsers() const
	{
		std::array<bool, MaxXInputUsers> connected{};
		for (DWORD user = 0; user < MaxXInputUsers; ++user)
		{
			XINPUT_CAPABILITIES capabilities{};
			connected[user] = m_Impl->GetCapabilities(user, 0, &capabilities) == ERROR_SUCCESS;
		}
		return connected;
	}

	Status GamepadRumbleBackend::SetVibration(uint32_t user, float low, float high) const
	{
		ENGINE_TRY(ValidateGamepadRumble(user, MaxXInputUsers, low, high));
		XINPUT_VIBRATION vibration{ .wLeftMotorSpeed = Utils::ToXInputSpeed(low), .wRightMotorSpeed = Utils::ToXInputSpeed(high) };
		const DWORD result = m_Impl->SetState(user, &vibration);
		if (result == ERROR_SUCCESS)
			return {};
		if (result == ERROR_DEVICE_NOT_CONNECTED)
			return MakeError(ErrorCode::NotFound, "XInput user index {} has no device", user);
		return MakeError(ErrorCode::Io, "XInput refused the vibration of user index {}: {} (error {})", user, std::system_category().message(static_cast<int>(result)), result);
	}

}

#endif
