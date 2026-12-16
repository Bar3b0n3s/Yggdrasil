#include "EnginePCH.h"
#include "Engine/App/ProcessContext.h"

#include "Engine/Asset/TextureCompression.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Graphics/VulkanDispatch.h"
#include "Engine/Navigation/NavigationRuntime.h"
#include "Engine/Physics/PhysicsEngine.h"
#include "Engine/Platform/CrashHandler.h"
#include "Engine/Platform/ErrorDialog.h"
#include "Engine/Platform/Process.h"
#include "Engine/Scripting/Sandbox.h"

#include <array>
#include <atomic>
#include <format>
#include <utility>

namespace Engine {

	namespace Utils {

		// The live context, read by the fatal-error handler on whichever thread fails (process-level state, §3 rule 5).
		static std::atomic<ProcessContext*> s_CurrentProcessContext{ nullptr };

		constexpr std::array<ProcessContextStep, 9> ProcessContextSteps = {
			ProcessContextStep::Log,
			ProcessContextStep::Profiler,
			ProcessContextStep::CrashHandler,
			ProcessContextStep::Scripting,
			ProcessContextStep::Physics,
			ProcessContextStep::TextureCodecs,
			ProcessContextStep::Navigation,
			ProcessContextStep::VulkanLoader,
			ProcessContextStep::Glfw,
		};

		constexpr std::string_view BuildDescription =
#if defined(ENGINE_DEBUG)
			"Debug"
#elif defined(ENGINE_RELEASE)
			"Release"
#elif defined(ENGINE_DIST)
			"Dist"
#endif
#if defined(ENGINE_PLATFORM_WINDOWS)
			" windows-x86_64";
#elif defined(ENGINE_PLATFORM_LINUX)
			" linux-x86_64";
#elif defined(ENGINE_PLATFORM_MACOS)
			" macos-arm64";
#endif

	}

	ProcessContext::ProcessContext(ConstructionKey /*key*/, ProcessContextSpecification specification)
		: m_Specification(std::move(specification))
	{
	}

	ProcessContext::~ProcessContext()
	{
		while (!m_Steps.empty())
		{
			const ProcessContextStep step = m_Steps.back();
			m_Steps.pop_back();
			ShutDownStep(step);
		}
		// Create allows one context at a time, so the live one is this one.
		Utils::s_CurrentProcessContext.store(nullptr);
	}

	Result<Scope<ProcessContext>> ProcessContext::Create(const ProcessContextSpecification& specification)
	{
		ENGINE_CORE_VERIFY(Utils::s_CurrentProcessContext.load() == nullptr, "a ProcessContext already exists");

		Scope<ProcessContext> context = CreateScope<ProcessContext>(ConstructionKey(), specification);
		Utils::s_CurrentProcessContext.store(context.get());
		for (const ProcessContextStep step : Utils::ProcessContextSteps)
		{
			// The loader is a step only when the process renders, or may (§4.1).
			if (step == ProcessContextStep::VulkanLoader && specification.VulkanLoader == VulkanLoaderPolicy::None)
				continue;
			Status initialized = context->InitializeStep(step);
			if (!initialized.has_value())
			{
				// Destroying the context tears the completed steps down in reverse order.
				std::string stepContext = std::format("while initializing the process context ({})", ProcessContextStepToString(step));
				return std::unexpected(std::move(initialized).error().WithContext(std::move(stepContext)));
			}
		}
		ENGINE_CORE_INFO("Process context ready: {} on GLFW's {} platform", WindowModeToString(specification.Window),
			GlfwPlatformToString(GlfwLibrary::GetPlatform()));
		return context;
	}

	ProcessContext* ProcessContext::GetCurrent()
	{
		return Utils::s_CurrentProcessContext.load();
	}

	void ProcessContext::SetFatalErrorHook(FatalErrorHook hook)
	{
		std::scoped_lock lock(m_FatalErrorHookMutex);
		m_FatalErrorHook = hook.Function != nullptr ? hook : FatalErrorHook();
	}

	Status ProcessContext::InitializeStep(ProcessContextStep step)
	{
		switch (step)
		{
			case ProcessContextStep::Log:
			{
				// Before the log exists: the user-data folders, and the executable's name for the log file (§4.4).
				ENGINE_TRY_ASSIGN(m_UserDataPaths, Paths::GetUserDataPaths(m_Specification.AppName, m_Specification.UserDataRoot));
				ENGINE_TRY(Paths::CreateUserDataDirectories(m_UserDataPaths));
				std::filesystem::path logFile;
				if (m_Specification.LogToFile)
				{
					ENGINE_TRY_ASSIGN(const std::filesystem::path executable, Process::GetCurrentExecutablePath());
					logFile = m_UserDataPaths.GetLogFile(FileSystem::PathToUtf8(executable.stem()));
				}
				ENGINE_TRY(Log::Initialize({
					.FilePath = logFile,
					.Console = m_Specification.LogToConsole,
					.ConsoleLevel = m_Specification.ConsoleLevel,
					.OutputLevel = m_Specification.LogOutputLevel,
				}));
				m_LogFilePath = std::move(logFile);
				// M71 (decision 3I): the app's version, when it has one, follows its name.
				const std::string version = m_Specification.AppVersion.empty() ? std::string() : " " + m_Specification.AppVersion;
				ENGINE_CORE_INFO("Starting {}{} ({}): user data in '{}', log file '{}'", m_Specification.AppName, version, GetBuildDescription(),
					FileSystem::PathToUtf8(m_UserDataPaths.Root), m_LogFilePath.empty() ? "none" : FileSystem::PathToUtf8(m_LogFilePath));
				break;
			}
			case ProcessContextStep::Profiler:
			{
				Profiler::Initialize();
				Profiler::SetThreadName("Main");
				break;
			}
			case ProcessContextStep::CrashHandler:
			{
				// Without crash reports the handler still turns a crash into exit code 4, but writes no file.
				ENGINE_TRY(CrashHandler::Install({
					.ReportDirectory = m_Specification.WriteCrashReports ? m_UserDataPaths.Crashes : std::filesystem::path(),
					.AppName = m_Specification.AppName,
					.BuildInfo = std::string(GetBuildDescription()),
					.AppVersion = m_Specification.AppVersion,
				}));
				m_PreviousFatalErrorHandler = SetFatalErrorHandler(&ProcessContext::HandleFatalError);
				break;
			}
			case ProcessContextStep::Scripting:
			{
				ENGINE_TRY(InitializeScriptingRuntime());
				break;
			}
			case ProcessContextStep::Physics:
			{
				// Jolt's allocator, factory, types and job system (§9.1), after the crash handler that its asserts report to.
				ENGINE_TRY(PhysicsEngine::Initialize(m_Specification.Physics));
				break;
			}
			case ProcessContextStep::TextureCodecs:
			{
				// CMP_Core's scalar codecs and BC7 tables, before any import worker compresses a texture.
				InitializeTextureCodecs();
				break;
			}
			case ProcessContextStep::Navigation:
			{
				// Detour's hooks, then Recast's when the application bakes (ProcessLibraryHooks).
				InitializeNavigationRuntime();
				if (m_Specification.NavMeshBuildHooks.Install != nullptr)
					m_Specification.NavMeshBuildHooks.Install();
				break;
			}
			case ProcessContextStep::VulkanLoader:
			{
				Status loaded = VulkanDispatch::Initialize();
				if (!loaded.has_value())
				{
					if (m_Specification.VulkanLoader == VulkanLoaderPolicy::Required)
						return loaded;
					ENGINE_CORE_WARN("No Vulkan loader for this process, GPU work is unavailable: {}", loaded.error());
				}
				m_IsVulkanLoaderAvailable = loaded.has_value();
				break;
			}
			case ProcessContextStep::Glfw:
			{
				// GLFW shares the engine's loader (§4.1, §8.1); without one it is told about none.
				ENGINE_TRY(GlfwLibrary::Initialize({ .Mode = m_Specification.Window, .VulkanLoader = VulkanDispatch::GetInstanceProcAddr() }));
				break;
			}
		}
		m_Steps.push_back(step);
		ENGINE_CORE_INFO("Process context: {} initialized", ProcessContextStepToString(step));
		return {};
	}

	void ProcessContext::ShutDownStep(ProcessContextStep step)
	{
		// For the Log step this is the last line the log prints.
		ENGINE_CORE_INFO("Process context: shutting down {}", ProcessContextStepToString(step));
		switch (step)
		{
			case ProcessContextStep::Log:
				Log::Shutdown();
				break;
			case ProcessContextStep::Profiler:
				Profiler::Shutdown();
				break;
			case ProcessContextStep::CrashHandler:
			{
				SetFatalErrorHandler(m_PreviousFatalErrorHandler);
				m_PreviousFatalErrorHandler = nullptr;
				std::scoped_lock lock(m_FatalErrorHookMutex);
				m_FatalErrorHook = FatalErrorHook();
				CrashHandler::Uninstall();
				break;
			}
			case ProcessContextStep::Physics:
				PhysicsEngine::Shutdown();
				break;
			case ProcessContextStep::Scripting:
				ShutdownScriptingRuntime();
				break;
			case ProcessContextStep::TextureCodecs:
				// CMP_Core's state needs no teardown.
				break;
			case ProcessContextStep::Navigation:
				if (m_Specification.NavMeshBuildHooks.Remove != nullptr)
					m_Specification.NavMeshBuildHooks.Remove();
				ShutdownNavigationRuntime();
				break;
			case ProcessContextStep::VulkanLoader:
				VulkanDispatch::Shutdown();
				m_IsVulkanLoaderAvailable = false;
				break;
			case ProcessContextStep::Glfw:
				GlfwLibrary::Shutdown();
				break;
		}
	}

	void ProcessContext::HandleFatalError(FatalErrorKind kind, std::string_view message)
	{
		// 1. A failed assertion stops in an attached debugger (ADR 0003 decision 21); FatalError's log line is already out.
		if (kind == FatalErrorKind::Assert && Process::IsDebuggerAttached())
			Process::BreakIntoDebugger();

		ProcessContext* context = Utils::s_CurrentProcessContext.load();
		if (context == nullptr)
			return;

		// 2. The application's hook (the editor's autosave), under the lock that SetFatalErrorHook takes.
		{
			std::scoped_lock lock(context->m_FatalErrorHookMutex);
			if (context->m_FatalErrorHook.Function != nullptr)
				context->m_FatalErrorHook.Function(context->m_FatalErrorHook.UserData, kind, message);
		}

		// 3. The crash report; its last log lines include whatever the hook logged.
		if (context->m_Specification.WriteCrashReports)
		{
			const Result<std::filesystem::path> report = CrashHandler::WriteFatalErrorReport(kind, message);
			if (report.has_value())
				ENGINE_CORE_WARN("Crash report written to '{}'", FileSystem::PathToUtf8(*report));
			else
				ENGINE_CORE_ERROR("Cannot write the crash report: {}", report.error());
		}

		// 4. The error dialog of a windowed process (§4.6, §8.1, §14.3); tests never enable it, because it blocks.
		if (context->m_Specification.ShowErrorDialogs && context->m_Specification.Window == WindowMode::Windowed)
		{
			ShowErrorDialog(context->m_Specification.AppName,
				std::format("Fatal error ({}): {}", FatalErrorKindToString(kind), message));
		}
	}

	std::string_view ProcessContextStepToString(ProcessContextStep step)
	{
		switch (step)
		{
			case ProcessContextStep::Log:           return "Log";
			case ProcessContextStep::Profiler:      return "Profiler";
			case ProcessContextStep::CrashHandler:  return "CrashHandler";
			case ProcessContextStep::Scripting:     return "Scripting";
			case ProcessContextStep::Physics:       return "Physics";
			case ProcessContextStep::TextureCodecs: return "TextureCodecs";
			case ProcessContextStep::Navigation:    return "Navigation";
			case ProcessContextStep::VulkanLoader:  return "VulkanLoader";
			case ProcessContextStep::Glfw:          return "Glfw";
		}

		ENGINE_CORE_ASSERT(false, "Unknown ProcessContextStep {}", std::to_underlying(step));
		return "Unknown";
	}

	std::string_view GetBuildDescription()
	{
		return Utils::BuildDescription;
	}

}
