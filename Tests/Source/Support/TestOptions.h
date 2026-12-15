#pragma once

#include "Engine/Core/Result.h"
#include "Engine/Graphics/GraphicsSpecification.h"
#include "Engine/Platform/Process.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Tests binary's own command-line options (Architecture §15.2), next to doctest's. The Tests main
// (Tests/Source/TestMain.cpp) does, in order:
//   1. ParseTestOptions; a malformed option exits with code 2 (UsageError).
//   2. ProcessContext::Create (App/ProcessContext.h) with ENGINE_PRODUCT_NAME, UserDataDirectory as the user-data root,
//      the file rules below and VulkanLoaderPolicy::IfAvailable (a missing loader makes the GPU tests skip, or fail with
//      --require-gpu, HeadlessGpuFixture.h). It is headless (GLFW's null platform), except with --windowed-child, where it
//      uses GLFW's native platform. A failure exits with code 3 (InitFailed), because without the log ExpectLog would see
//      no entries. Then InstallRecordingAssertHandler.
//   3. With --death-test=<name>: RunDeathTestBody(name) (DeathTest.h) instead of doctest. With --crash-child: the crash
//      child (CrashChild below) instead of doctest.
//   4. Otherwise: InstallExpectLogListener, StartTestTimeoutWatchdog, run doctest (with --windowed-child=<case>
//      RunWindowedChildTestCase, WindowedChild.h; otherwise with the remaining arguments), stop the watchdog and
//      UninstallExpectLogListener.
//   5. Destroy the ProcessContext (its steps are torn down in reverse) and return the exit code of step 3 or 4.
// Which process writes which file follows IsChildProcess(), never a guess from the mode:
//   - the log file <UserData>/<AppName>/Logs/Tests.log only when !IsChildProcess() (LogToFile), so two processes never
//     write and rotate one Tests.log; a child logs to the console, which its parent captures;
//   - crash reports when !IsChildProcess() or UserDataDirectory is set (WriteCrashReports): a child writes them only into
//     the directory its parent gave it (the crash-child tests), never into the user's real folder, so the expected deaths
//     of death tests and recording-assert-handler targets leave no report behind.
// GPU and golden tests (M5) read RequireGpu, VulkanApi and UpdateGolden.

namespace Engine {

	namespace Test {

		// The suite of test cases that exist only to be run in a child process by another test (the targets of the
		// watchdog, recording-assert-handler and windowed-child tests). They are permanently skipped because they hang,
		// terminate the process or need a windowed process by design, so a manual `Tests --no-skip` run excludes them:
		// --test-suite-exclude=ChildTargets.
		inline constexpr const char* ChildTargetSuite = "ChildTargets";

		// The option every Tests process started by another Tests process carries (TestOptions::ChildProcess). The parent
		// side always appends it: RunChildProcess (ChildProcess.h), RunWindowedChild (WindowedChild.h) and
		// MakeTestsChildSpecification (below), the only ways tests start the Tests executable.
		inline constexpr const char* ChildProcessOption = "--child-process";

		struct TestOptions
		{
			// The running Tests executable as an absolute path (Process::GetCurrentExecutablePath, through
			// GetCurrentExecutablePath in ChildProcess.h), used to spawn child processes.
			std::filesystem::path ExecutablePath{};
			// --death-test=<name>: run the body of the death test <name> in this process and exit (child mode).
			std::string DeathTest{};
			// --windowed-child=<test case>: run that one ChildTargets test case in a process whose ProcessContext uses
			// GLFW's native platform, and exit with doctest's result (child mode, WindowedChild.h).
			std::string WindowedChild{};
			// --crash-child: after the ProcessContext installed the crash handler, set the FramePhase breadcrumb to
			// "Crash child" and crash through CrashHandler::SimulateCrash (child mode; Roadmap M2 "Tests --crash-child writes a
			// crash report and exits 4"). With --child-argument=fatal-error it calls FatalError(FatalErrorKind::DeviceLost,
			// "Simulated device loss") instead, the fatal path that ProcessContext's fatal-error handler reports. Any other
			// --child-argument logs an error and exits with code 2 (UsageError).
			bool CrashChild = false;
			// --child-process (ChildProcessOption): another Tests process started this one, whatever it runs (a child mode,
			// a ChildTargets case through --no-skip --test-case, a --list-test-cases run). See the file comment for the files
			// such a process writes.
			bool ChildProcess = false;
			// --user-data-dir=<absolute path>: the user-data root for this process (ProcessContextSpecification::
			// UserDataRoot), so a child's logs and crash reports go to its parent's temporary directory, and those of a
			// top-level run that Scripts/Test.py starts to the run's bin/TestResults/<report stem>/UserData. Empty: the OS's.
			std::filesystem::path UserDataDirectory{};
			// --child-argument=<text>: free text for the body a child mode runs, such as the lock file a child must hold.
			std::string ChildArgument{};
			// --app-version=<text>: the process's ProcessContextSpecification::AppVersion (M71, Docs/Decisions/
			// 0095-m71-entity-fingerprints-and-game-version.md decision 3I), so a child's log start line and crash reports name
			// an application version as the Runtime's do. Empty: none.
			std::string AppVersion{};
			// --test-timeout=<seconds>: the per-test-case limit for cases that set none with SetTestCaseTimeLimit (> 0).
			double DefaultTimeoutSeconds = 120.0;
			// --require-gpu: a GPU test whose device cannot be created fails naming the reason, instead of passing with a
			// "GPU test skipped" message (HeadlessGpuFixture.h). CI.py's gpu and golden stages always pass it (§15.2).
			bool RequireGpu = false;
			// --vulkan-api=<1.3|1.4>: the API cap of GPU test devices and of the GPU processes tests start
			// (GraphicsSpecification::MaxApiVersion). Test.py's gpu suite runs once with each (§8.1, §15.3).
			VulkanApiVersion VulkanApi = VulkanApiVersion::Vulkan14;
			// --update-golden: golden tests write their image as the new golden candidate instead of comparing (§15.4,
			// GoldenImage.h).
			bool UpdateGolden = false;
			// M15 (Support/Fuzz.h; Docs/Decisions/0024-m15-contract.md decisions 13 and 14; stream C parses them):
			//   --fuzz-iterations=<n>: every fuzz case runs exactly n iterations (n >= 1; 0 here: its own count);
			//   --fuzz-scale=<s>: otherwise each case runs round(acceptance * s) iterations, at least its minimum (0 < s <= 1);
			//   --fuzz-shard=<k>/<n>: this process runs the k-th (0-based) of n contiguous slices (0 <= k < n);
			//   --fuzz-index=<i>: this process runs iteration i alone of the case's total (i below it), the reproduction of a
			//     reported failure; not with --fuzz-shard;
			//   --test-timeout-scale=<s>: multiplies every per-test-case limit, the default (--test-timeout) and the one a
			//     case sets with SetTestCaseTimeLimit alike (s >= 1), for the sanitizer and long fuzz runs. The watchdog is
			//     the only per-case limit: no case carries doctest::timeout, whose post-case check this cannot scale, and a
			//     unit test names any case that does (TestTimeout.h).
			uint64_t FuzzIterations = 0;
			double FuzzScale = 1.0;
			uint32_t FuzzShardIndex = 0;
			uint32_t FuzzShardCount = 1;
			std::optional<uint64_t> FuzzIndex{};
			double TimeoutScale = 1.0;

			// True for --death-test, --windowed-child and --crash-child.
			[[nodiscard]] bool IsChildMode() const { return !DeathTest.empty() || !WindowedChild.empty() || CrashChild; }

			// True for --child-process and for every child mode (a child mode started by hand is still a child: its output
			// goes to the terminal, not to Tests.log).
			[[nodiscard]] bool IsChildProcess() const { return ChildProcess || IsChildMode(); }
		};

		// Parses the engine options in argv[1..argc) and sets ExecutablePath from GetCurrentExecutablePath(), falling back
		// to argv[0] made absolute only when the OS query fails; arguments that are not engine options (doctest's) are
		// ignored. Errors: InvalidArgument naming the malformed option (an empty --death-test, --windowed-child or
		// --user-data-dir value, a relative --user-data-dir, a value given to --crash-child, --child-process,
		// --require-gpu or --update-golden, more than one child mode, a non-positive or non-numeric --test-timeout, a
		// --vulkan-api other than 1.3 or 1.4, a --fuzz-iterations that is not a whole number >= 1, a --fuzz-scale outside
		// (0, 1], a --fuzz-shard that is not <k>/<n> with 0 <= k < n, a --fuzz-index that is not a whole number or that comes
		// with --fuzz-shard, a --test-timeout-scale below 1), Io when neither the OS nor argv[0] yields an absolute path.
		[[nodiscard]] Result<TestOptions> ParseTestOptions(int argc, const char* const* argv);

		// The options of this run: set once by the main before any test runs (process-level state of the Tests binary), then
		// read-only. GetTestOptions before SetTestOptions returns default options.
		void SetTestOptions(TestOptions options);
		[[nodiscard]] const TestOptions& GetTestOptions();

		// The executable of another project of this build, next to the Tests project in the output tree:
		// <bin>/<OutputDir>/<project>/<project>[.exe] beside <bin>/<OutputDir>/Tests/ (Editor, Runtime). The Tests project
		// depends on both, so building Tests builds them. Errors: NotFound naming the expected path, with a hint naming
		// `python Scripts/Build.py --project <project>`.
		[[nodiscard]] Result<std::filesystem::path> GetBuiltExecutablePath(std::string_view project);

		// `arguments` of an Editor or Runtime process a test starts, with "--audio-device none" appended unless they contain
		// --headless or choose a device with --audio-device already. A windowed process opens the machine's default audio
		// device otherwise (M12), which no test does (Architecture §15.1 T1; Docs/Decisions/0015-m12-decisions.md decision
		// 23); a headless one has no device. Every helper that starts such a process passes its arguments through this.
		[[nodiscard]] std::vector<std::string> WithoutAudioDevice(std::vector<std::string> arguments);

		// The specification that starts the running Tests executable as a child through Platform::Process:
		// GetTestOptions().ExecutablePath with `arguments` followed by ChildProcessOption, in the parent's working
		// directory and environment.
		[[nodiscard]] ProcessSpecification MakeTestsChildSpecification(std::vector<std::string> arguments);

	}

}
