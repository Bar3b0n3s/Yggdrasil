#include "TestsPCH.h"

#include "Engine/App/ProcessContext.h"

#include "Engine/App/ExitCode.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Log.h"
#include "Engine/Platform/GlfwLibrary.h"
#include "Engine/Platform/Process.h"
#include "Support/ChildOutput.h"
#include "Support/DeathTest.h"
#include "Support/TempDirectory.h"
#include "Support/TestGame.h"
#include "Support/TestOptions.h"
#include "Support/Utf8Path.h"
#include "Support/WindowedChild.h"

#include <chrono>
#include <format>
#include <string>
#include <vector>

namespace Engine {

	// The Tests main already created this process's context, so a second one is API misuse.
	ENGINE_DEATH_TEST("App/SecondProcessContext")
	{
		static_cast<void>(ProcessContext::Create({ .AppName = "Second", .Window = WindowMode::Headless, .LogToFile = false }));
	}

	// Prints the file settings the Tests main gave this child's ProcessContext, then returns.
	ENGINE_DEATH_TEST("App/ReportsChildProcessFiles")
	{
		const ProcessContext* context = ProcessContext::GetCurrent();
		if (context == nullptr)
		{
			ENGINE_CORE_ERROR("The child has no process context");
			return;
		}
		ENGINE_CORE_WARN("Child files: log file {}, crash reports {}", context->GetSpecification().LogToFile,
			context->GetSpecification().WriteCrashReports);
	}

	// Sets a fatal-error hook that logs, then fails with FatalError: the child of the hook test.
	ENGINE_DEATH_TEST("App/FatalErrorHookRuns")
	{
		ProcessContext* context = ProcessContext::GetCurrent();
		if (context == nullptr)
		{
			ENGINE_CORE_ERROR("The child has no process context");
			return;
		}
		std::string owner = "the editor";
		context->SetFatalErrorHook({
			.Function = [](void* userData, FatalErrorKind kind, std::string_view message)
		{
			const std::string& hookOwner = *static_cast<const std::string*>(userData);
			ENGINE_CORE_WARN("Fatal error hook ran: {} ({}) for {}", FatalErrorKindToString(kind), message, hookOwner);
		},
			.UserData = &owner,
		});
		FatalError(FatalErrorKind::DeviceLost, "Simulated device loss for the hook");
	}

	// Sets a fatal-error hook, removes it again, then fails with FatalError: the removed hook must not run.
	ENGINE_DEATH_TEST("App/RemovedFatalErrorHookDoesNotRun")
	{
		ProcessContext* context = ProcessContext::GetCurrent();
		if (context == nullptr)
		{
			ENGINE_CORE_ERROR("The child has no process context");
			return;
		}
		context->SetFatalErrorHook({
			.Function = [](void* /*userData*/, FatalErrorKind /*kind*/, std::string_view /*message*/)
		{
			ENGINE_CORE_WARN("The removed fatal error hook ran");
		},
		});
		context->SetFatalErrorHook({});
		FatalError(FatalErrorKind::GpuHang, "Simulated GPU hang without a hook");
	}

	TEST_SUITE("App")
	{
		// Runs only in a windowed child process (Support/WindowedChild.h).
		TEST_CASE("ProcessContext: a windowed child runs GLFW on the native platform"
			* doctest::test_suite(Test::ChildTargetSuite) * doctest::skip(true))
		{
			const ProcessContext* context = ProcessContext::GetCurrent();
			REQUIRE(context != nullptr);
			CHECK(context->GetSpecification().Window == WindowMode::Windowed);
			CHECK(context->GetGlfwPlatform() == Test::GetNativeGlfwPlatform());
			CHECK(GlfwLibrary::GetPlatform() == Test::GetNativeGlfwPlatform());
		}

		TEST_CASE("ProcessContext: initializes GLFW once with the chosen platform and tears down in reverse")
		{
			// This process: headless, every step done in order (the Tests main asks for the Vulkan loader if available),
			// GLFW on the null platform.
			const ProcessContext* context = ProcessContext::GetCurrent();
			REQUIRE(context != nullptr);
			CHECK(context->GetSpecification().Window == WindowMode::Headless);
			CHECK(context->GetSpecification().VulkanLoader == VulkanLoaderPolicy::IfAvailable);
			CHECK(context->GetGlfwPlatform() == GlfwPlatform::Null);
			const std::vector<ProcessContextStep> steps(context->GetSteps().begin(), context->GetSteps().end());
			const std::vector<ProcessContextStep> expected = {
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
			CHECK(steps == expected);

			// A windowed child: the native platform, and its log shows initialization in order and teardown in reverse.
			const Result<Test::WindowedChildResult> child =
				Test::RunWindowedChild("ProcessContext: a windowed child runs GLFW on the native platform");
			REQUIRE(child.has_value());
			CHECK(child->ExitCode == 0);

			const std::array<std::string, 18> lines = {
				"Process context: Log initialized",
				"Process context: Profiler initialized",
				"Process context: CrashHandler initialized",
				"Process context: Scripting initialized",
				"Process context: Physics initialized",
				"Process context: TextureCodecs initialized",
				"Process context: Navigation initialized",
				"Process context: VulkanLoader initialized",
				"Process context: Glfw initialized",
				"Process context: shutting down Glfw",
				"Process context: shutting down VulkanLoader",
				"Process context: shutting down Navigation",
				"Process context: shutting down TextureCodecs",
				"Process context: shutting down Physics",
				"Process context: shutting down Scripting",
				"Process context: shutting down CrashHandler",
				"Process context: shutting down Profiler",
				"Process context: shutting down Log",
			};
			INFO("child stderr: ", child->StandardError);
			CHECK(Test::ContainsInOrder(child->StandardError, lines));
		}

		TEST_CASE("ProcessContext: a second context in one process asserts")
		{
			ENGINE_CHECK_DEATH("App/SecondProcessContext", "a ProcessContext already exists");
		}

		TEST_CASE("ProcessContext: the user-data folders and the log file follow the app name")
		{
			const ProcessContext* context = ProcessContext::GetCurrent();
			REQUIRE(context != nullptr);
			CHECK(context->GetSpecification().AppName == ENGINE_PRODUCT_NAME);
			const UserDataPaths& paths = context->GetUserDataPaths();
			CHECK(paths.Root.filename() == ENGINE_PRODUCT_NAME);
			CHECK(paths.Logs == paths.Root / "Logs");
			CHECK(paths.Crashes == paths.Root / "Crashes");
			std::error_code error;
			CHECK(std::filesystem::is_directory(paths.Logs, error));
			CHECK(std::filesystem::is_directory(paths.Crashes, error));

			// The top-level Tests run logs to <UserData>/<AppName>/Logs/<exe>.log; child processes log to the console only.
			REQUIRE_FALSE(Test::GetTestOptions().IsChildProcess());
			CHECK(context->GetSpecification().LogToFile);
			CHECK(context->GetSpecification().WriteCrashReports);
			CHECK(context->GetLogFilePath() == paths.GetLogFile("Tests"));
		}

		TEST_CASE("ProcessContext: a Tests child writes no log file and crash reports only under the root its parent gave it")
		{
			const ProcessSpecification plain = Test::MakeTestsChildSpecification({ "--death-test=App/ReportsChildProcessFiles" });
			const Result<ProcessResult> plainChild = Process::Run(plain, std::chrono::seconds(60));
			REQUIRE(plainChild.has_value());
			CHECK(plainChild->StandardError.contains("Child files: log file false, crash reports false"));

			Test::TempDirectory directory("ChildProcessFiles");
			const ProcessSpecification redirected = Test::MakeTestsChildSpecification({
				"--death-test=App/ReportsChildProcessFiles",
				"--user-data-dir=" + Test::PathToUtf8(directory.GetPath()),
			});
			const Result<ProcessResult> redirectedChild = Process::Run(redirected, std::chrono::seconds(60));
			REQUIRE(redirectedChild.has_value());
			CHECK(redirectedChild->StandardError.contains("Child files: log file false, crash reports true"));
		}

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3I): the Runtime's
		// ProcessContextSpecification::AppVersion ("<GameVersion>[ (<Label>)]") follows the app's name in the log's first line;
		// without one the line is as before. A Tests child takes it from --app-version and logs to the console.
		TEST_CASE("ProcessContext: the log's start line names the app's version")
		{
			const auto run = [](std::vector<std::string> extra)
			{
				std::vector<std::string> arguments = { "--death-test=App/ReportsChildProcessFiles" };
				arguments.insert(arguments.end(), extra.begin(), extra.end());
				return Process::Run(Test::MakeTestsChildSpecification(std::move(arguments)), std::chrono::seconds(60));
			};
			const Result<ProcessResult> versioned = run({ "--app-version=0.3.0 (demo)" });
			REQUIRE_MESSAGE(versioned.has_value(), versioned.error().ToString());
			INFO("stderr: ", versioned->StandardError);
			CHECK(versioned->StandardError.contains(std::format("Starting {} 0.3.0 (demo) ({}):", ENGINE_PRODUCT_NAME, GetBuildDescription())));
			const Result<ProcessResult> plain = run({});
			REQUIRE_MESSAGE(plain.has_value(), plain.error().ToString());
			CHECK(plain->StandardError.contains(std::format("Starting {} ({}):", ENGINE_PRODUCT_NAME, GetBuildDescription())));
		}

		TEST_CASE("ProcessContext: the fatal-error hook runs before the crash report is written")
		{
			Test::TempDirectory directory("FatalErrorHook");
			const ProcessSpecification specification = Test::MakeTestsChildSpecification({
				"--death-test=App/FatalErrorHookRuns",
				"--user-data-dir=" + Test::PathToUtf8(directory.GetPath()),
			});
			const Result<ProcessResult> child = Process::Run(specification, std::chrono::seconds(60));
			REQUIRE(child.has_value());
			CHECK(child->ExitCode == ExitCode::Crash);
			CHECK(child->StandardError.contains("Fatal error hook ran: DeviceLost (Simulated device loss for the hook) for the editor"));

			// The report holds the hook's log line, so the hook ran first.
			const Result<std::string> report = Test::ReadOnlyCrashReport(directory.GetPath());
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			CHECK(report->contains("Reason: Fatal error (DeviceLost): Simulated device loss for the hook"));
			CHECK(report->contains("Fatal error hook ran: DeviceLost"));
		}

		TEST_CASE("ProcessContext: a removed fatal-error hook is not called")
		{
			const Result<Test::DeathTestResult> child = Test::RunDeathTest("App/RemovedFatalErrorHookDoesNotRun");
			REQUIRE_MESSAGE(child.has_value(), child.error().ToString());
			CHECK(child->ExitCode == ExitCode::Crash);
			CHECK(child->StandardError.contains("Simulated GPU hang without a hook"));
			CHECK_FALSE(child->StandardError.contains("The removed fatal error hook ran"));
		}

#if defined(ENGINE_PLATFORM_WINDOWS)
		TEST_CASE("ProcessContext: an executable named with an unpaired UTF-16 surrogate starts and logs under U+FFFD")
		{
			// Windows lets a file name hold an unpaired surrogate, which UTF-8 cannot spell. ProcessContext named the log file
			// after the executable through path::u8string, which throws std::system_error for such a name, so a renamed
			// exported game ended with exit code 4 (Crash) inside ProcessContext::Create before anything ran. A copy of the
			// Runtime under such a name (with the app-local CRT it loads from Redist/ beside it) runs a test game headless.
			const Result<std::filesystem::path> runtime = Test::GetBuiltExecutablePath("Runtime");
			REQUIRE_MESSAGE(runtime.has_value(), runtime.error().ToString());
			Test::TempDirectory directory("SurrogateExecutable");
			const std::filesystem::path binaries = directory / "Bin";
			REQUIRE(FileSystem::CreateDirectories(binaries).has_value());
			std::filesystem::path::string_type name = L"Game";
			name += static_cast<std::filesystem::path::value_type>(0xd800);
			name += L".exe";
			const std::filesystem::path executable = binaries / name;
			std::error_code error;
			REQUIRE_MESSAGE(std::filesystem::copy_file(*runtime, executable, error), error.message());
			std::filesystem::copy(runtime->parent_path() / "Redist", binaries / "Redist", std::filesystem::copy_options::recursive, error);
			REQUIRE_MESSAGE(!error, error.message());
			const Result<std::filesystem::path> manifest = Test::WriteTestGame(directory / "Game", { .Name = "SurrogateGame" });
			REQUIRE_MESSAGE(manifest.has_value(), manifest.error().ToString());

			const std::filesystem::path userData = directory / "UserData";
			const Result<ProcessResult> result = Process::Run({ .Executable = executable,
																  .Arguments = { "--headless", "--renderer", "none", "--frames", "1",
																	  "--manifest=" + Test::PathToUtf8(*manifest), "--user-data-dir=" + Test::PathToUtf8(userData) } },
				std::chrono::seconds(120));
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			INFO("runtime stderr: ", result->StandardError);
			CHECK(result->ExitCode == ExitCode::Success);
			// The log file is named after the executable, the surrogate replaced by U+FFFD.
			CHECK(std::filesystem::is_regular_file(userData / "SurrogateGame" / "Logs" / FileSystem::PathFromUtf8("Game\xEF\xBF\xBD.log"), error));
		}
#endif

		TEST_CASE("ProcessContext: ProcessContextStepToString names every step and GetBuildDescription names the build")
		{
			CHECK(ProcessContextStepToString(ProcessContextStep::Log) == "Log");
			CHECK(ProcessContextStepToString(ProcessContextStep::Profiler) == "Profiler");
			CHECK(ProcessContextStepToString(ProcessContextStep::CrashHandler) == "CrashHandler");
			CHECK(ProcessContextStepToString(ProcessContextStep::Scripting) == "Scripting");
			CHECK(ProcessContextStepToString(ProcessContextStep::Physics) == "Physics");
			CHECK(ProcessContextStepToString(ProcessContextStep::TextureCodecs) == "TextureCodecs");
			CHECK(ProcessContextStepToString(ProcessContextStep::Navigation) == "Navigation");
			CHECK(ProcessContextStepToString(ProcessContextStep::VulkanLoader) == "VulkanLoader");
			CHECK(ProcessContextStepToString(ProcessContextStep::Glfw) == "Glfw");

			const std::string_view build = GetBuildDescription();
#if defined(ENGINE_DEBUG)
			CHECK(build.starts_with("Debug "));
#elif defined(ENGINE_RELEASE)
			CHECK(build.starts_with("Release "));
#endif
#if defined(ENGINE_PLATFORM_WINDOWS)
			CHECK(build.ends_with(" windows-x86_64"));
#elif defined(ENGINE_PLATFORM_LINUX)
			CHECK(build.ends_with(" linux-x86_64"));
#elif defined(ENGINE_PLATFORM_MACOS)
			CHECK(build.ends_with(" macos-arm64"));
#endif
		}
	}

}
