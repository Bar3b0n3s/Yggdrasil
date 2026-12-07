#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Platform/DisplayModes.h"
#include "Engine/Platform/Events.h"

#include <glm/vec2.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

// The application window (Architecture §4.3): one concrete GLFW class, no per-OS hierarchy.

namespace Engine {

	// The cursor over the window (script Input.SetCursorMode, §11.5).
	enum class CursorMode : uint8_t
	{
		Normal, // visible, moves freely
		Hidden, // invisible while over the window
		Locked  // invisible and captured; positions are unbounded, for relative (camera) motion
	};

	struct WindowSpecification
	{
		std::string Title{};
		uint32_t Width = 1600; // window size in screen units
		uint32_t Height = 900;
		bool Resizable = true;
		bool Fullscreen = false; // full screen on the primary monitor at its current video mode
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 3): the display mode a Runtime restores from user://Display.json,
		// applied at creation so the window never shows in another mode first: Borderless covers the primary monitor at its
		// current mode, undecorated (Width and Height ignored); Exclusive is full screen on the primary monitor at the video
		// mode closest to Width x Height and RefreshRate (0: any). Windowed (the default) keeps Fullscreen's meaning.
		DisplayWindowMode DisplayMode = DisplayWindowMode::Windowed;
		uint32_t RefreshRate = 0;
	};

	// Receives every event the window delivers, on the main thread, during PollEvents or WaitEventsTimeout.
	using WindowEventCallback = std::function<void(Event& event)>;

	// A GLFW window created with GLFW_CLIENT_API = GLFW_NO_API (the renderer makes its own Vulkan surface, §8.1), on the
	// process's GLFW platform (GlfwLibrary): a native window in a windowed process, a null-platform window in a headless
	// one, where window logic, time and input run unchanged without a display (§4.3).
	//
	// Events. The GLFW callbacks of this window and the events passed to InjectEvent go into one queue, in arrival order.
	// PollEvents and WaitEventsTimeout process the OS events (which run the callbacks), poll the gamepads, and then deliver
	// the whole queue, in order, to the event callback; without a callback the queue is dropped. For OS events the window
	// updates its own size, framebuffer size, focus and minimized state before delivering, so the accessors agree with the
	// events. Injected events are delivered as they are and never change that state: an injected WindowResizeEvent,
	// WindowFocusEvent or WindowCloseEvent reaches the callback, but the accessors keep following the OS.
	//
	// Gamepads are process-wide in GLFW and are polled, not reported: GLFW joysticks 1 to 4 that have a gamepad mapping are
	// gamepads 0 to 3. Each poll compares their state with the previous poll and queues GamepadEvents for the changes, in
	// gamepad order, then connection, buttons in GamepadButton order and axes in GamepadAxis order. Axis values are
	// converted with GamepadAxisValueFromGlfw. M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3F): an
	// Xbox-compatible pad rumbles on Windows (Platform/GamepadRumble.h): a gamepad whose joystick connects as an XInput device
	// takes an XInput user index (AssignRumbleDevice, at the poll that sees it connect; a disconnect frees it), and
	// SetGamepadRumble drives its motors, only while the window has focus. Losing focus and destroying the window stop every
	// pad it drove.
	//
	// Minimized: IsMinimized is true while the window is iconified or its framebuffer has a zero width or height. The
	// frame loop then waits in WaitEventsTimeout instead of PollEvents, so the CPU idles (§4.2).
	//
	// Main thread only (GLFW's rule; asserted in Debug and Release builds). A movable value: the GLFW window, the queue and
	// the callback live behind a stable private implementation, so moving a Window does not disturb GLFW's callbacks. A
	// moved-from Window may only be destroyed or assigned to. GlfwLibrary::Shutdown requires every Window to be destroyed.
	class Window
	{
	public:
		// Creates the window. Errors: InvalidState when GLFW is not initialized (no ProcessContext); InvalidArgument for a
		// zero Width or Height; Unsupported when GLFW cannot create it (the message carries GLFW's description).
		[[nodiscard]] static Result<Window> Create(const WindowSpecification& specification);

		~Window();

		Window(Window&& other) noexcept;
		Window& operator=(Window&& other) noexcept;
		Window(const Window&) = delete;
		Window& operator=(const Window&) = delete;

		// Replaces the event callback; an empty function removes it.
		void SetEventCallback(WindowEventCallback callback);

		// Processes pending OS events without waiting (glfwPollEvents), polls the gamepads and delivers the queue.
		void PollEvents();

		// Like PollEvents, but first waits up to `timeoutSeconds` (> 0, finite; asserted) for an OS event
		// (glfwWaitEventsTimeout). Queued injected events are delivered without waiting.
		void WaitEventsTimeout(double timeoutSeconds);

		// Appends `event` to the queue; the next PollEvents or WaitEventsTimeout delivers it after the events queued before
		// it, along the same path as a real one (Application::OnEvent first, then InputState). Tests use it to drive the
		// frame loop and the window glue. Automation and replay input never goes through the window: from M7 it is applied
		// by PlaySession at step 1 of a tick (§5.7, §13.6), so the editor's filtering of real input (§4.3) never sees it.
		void InjectEvent(Event event);

		// Iconifies or restores the window (glfwIconifyWindow, glfwRestoreWindow); the resulting events are queued.
		void Minimize();
		void Restore();

		// Requests a new window size in screen units (glfwSetWindowSize; `width` and `height` > 0, asserted). The change is
		// asynchronous on X11 and macOS: the WindowResizeEvent arrives with a later PollEvents, and the framebuffer size
		// follows the platform's content scale. Ignored for a full-screen window. Used by the swapchain resize test (M5).
		void SetSize(uint32_t width, uint32_t height);

		void SetTitle(std::string_view title);
		[[nodiscard]] const std::string& GetTitle() const;

		void SetCursorMode(CursorMode mode);
		[[nodiscard]] CursorMode GetCursorMode() const;

		// The window size in screen units.
		[[nodiscard]] uint32_t GetWidth() const;
		[[nodiscard]] uint32_t GetHeight() const;
		// The framebuffer size in pixels; 0x0 while minimized on some platforms.
		[[nodiscard]] uint32_t GetFramebufferWidth() const;
		[[nodiscard]] uint32_t GetFramebufferHeight() const;
		// Pixels per screen unit per axis (glfwGetWindowContentScale); (1, 1) on the null platform.
		[[nodiscard]] glm::vec2 GetContentScale() const;

		[[nodiscard]] bool IsMinimized() const;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 3): whether the window is full screen on a monitor (GLFW's
		// monitor window: the project's Fullscreen, or the Exclusive display mode); false again once it left the monitor, also
		// when the monitor was disconnected.
		[[nodiscard]] bool IsFullScreen() const;
		[[nodiscard]] bool IsFocused() const;

		// The GLFWwindow*, for the code outside Platform that must call GLFW with it: the GLFW glue of Dear ImGui
		// (ImGui/ImGuiGlfwImplementation.cpp, §2.2) and the Graphics device setup, which creates the Vulkan surface
		// (glfwCreateWindowSurface) and queries instance extensions and presentation support (§8.1; ADR 0005 decision 8).
		// Never null for a live Window.
		[[nodiscard]] void* GetNativeHandle() const;

		// M63 (decision 3F): drives gamepad `gamepad`'s low-frequency (left) and high-frequency (right) motors at `low` and
		// `high` in [0, 1] (0 and 0 stop them) while the window has focus; without focus it stops them instead and succeeds.
		// Errors: InvalidArgument for an index of MaxGamepads or more, or a speed outside [0, 1] or not finite; Unsupported on
		// the null platform, on Linux and macOS (naming the platform), and for a gamepad without an XInput device; the
		// backend's NotFound or Io when XInput refuses.
		[[nodiscard]] Status SetGamepadRumble(uint32_t gamepad, float low, float high);
		// Whether gamepad `gamepad` is an XInput device that SetGamepadRumble drives (on Windows, in a native window); without
		// focus a request stops it instead.
		[[nodiscard]] bool IsGamepadRumbleSupported(uint32_t gamepad) const;
	private:
		struct Impl;

		explicit Window(Scope<Impl> impl);
	private:
		Scope<Impl> m_Impl;
	};

	// "Normal", "Hidden" or "Locked".
	[[nodiscard]] std::string_view CursorModeToString(CursorMode mode);

}
