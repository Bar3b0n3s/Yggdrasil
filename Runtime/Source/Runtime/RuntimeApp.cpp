#include "Runtime/RuntimeApp.h"

#include "Engine/App/CommandLine.h"
#include "Engine/App/DisplaySettingsFile.h"
#include "Engine/App/EngineContext.h"
#include "Engine/App/ExitCode.h"
#include "Engine/App/InputBindingsFile.h"
#include "Engine/App/ProcessContext.h"
#include "Engine/App/ProjectSettingsApplication.h"
#include "Engine/Asset/Asset.h"
#include "Engine/Asset/AssetLoaderRegistry.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/PakMount.h"
#include "Engine/Asset/PakReader.h"
#include "Engine/Asset/ReplayData.h"
#include "Engine/Asset/RuntimeAssetManager.h"
#include "Engine/Asset/ScriptData.h"
#include "Engine/Asset/StringTableData.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/BuildId.h"
#include "Engine/Core/EventLog.h"
#include "Engine/Core/FatalError.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Json/JsonWriter.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Mounts/NativeDirectoryMount.h"
#include "Engine/Core/PathGlob.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/GpuOutOfMemory.h"
#include "Engine/Graphics/GpuProfiler.h"
#include "Engine/Graphics/GpuRecreation.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/RenderContext.h"
#include "Engine/Native/NativeApi.h"
#include "Engine/Native/NativeModule.h"
#include "Engine/Platform/Process.h"
#include "Engine/Platform/Window.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Renderer/BlitPass.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/StaleMirrorSchedule.h"
#include "Engine/Renderer/TemporalHistory.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PhotoAlbum.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/ReplayPlayer.h"
#include "Engine/Session/SaveDataStore.h"
#include "Engine/Session/SessionStatistics.h"
#include "Engine/Testing/CoverageGates.h"
#include "Engine/Testing/FeatureTestRunner.h"
#include "Runtime/RuntimeCursor.h"
#include "Runtime/RuntimePhotos.h"

#if !defined(ENGINE_DIST)
	#include "Engine/App/VulkanErrorHandler.h"
	#include "Engine/Audio/AudioEngine.h"
	#include "Engine/Automation/Methods/AutomationTypes.h"
	#include "Engine/Automation/Methods/RegisterSharedMethods.h"
	#include "Engine/Automation/Methods/RuntimeAutomationServer.h"
	#include "Engine/Automation/Methods/StatsMethods.h"
	#include "Engine/ImGui/StatsOverlay.h"
	#include "Engine/Scripting/ScriptCompiler.h"
#endif

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

#if !defined(ENGINE_DIST)
		constexpr std::string_view ManifestOption = "--manifest";
		constexpr std::string_view ScreenshotAtOption = "--screenshot-at";
		constexpr std::string_view AutomationOption = "--automation";
		constexpr std::string_view PausedOption = "--paused";
		constexpr std::string_view ReplayOption = "--replay";
		constexpr std::string_view VerifyOption = "--verify";
#endif
		constexpr std::string_view FeatureTestOption = "--feature-test";
		constexpr std::string_view FilterOption = "--filter";
		constexpr std::string_view LocaleOption = "--locale";

		constexpr std::array RuntimeCommandLineOptions = {
			CommandLineOption{ .Name = FeatureTestOption, .Value = CommandLineValue::None, .Description = "Run the exported testing suites and cooked replays, then exit." },
			CommandLineOption{ .Name = FilterOption, .Value = CommandLineValue::Required, .ValueName = "substring", .Description = "Select feature test suite/case names and replay paths." },
			CommandLineOption{ .Name = LocaleOption, .Value = CommandLineValue::Required, .ValueName = "tag", .Description = "Start the game, its recordings and the feature test suites that name no locale in this locale (such as de or ar) instead of the project's." },
#if !defined(ENGINE_DIST)
			CommandLineOption{ .Name = ManifestOption, .Value = CommandLineValue::Required, .ValueName = "path", .Description = "Run the game of this Game.json instead of the one next to the executable." },
			CommandLineOption{ .Name = ScreenshotAtOption, .Value = CommandLineValue::Required, .ValueName = "T:path", .Description = "Write the game view as a PNG after the frame in which tick T is reached." },
			CommandLineOption{ .Name = AutomationOption, .Value = CommandLineValue::Optional, .ValueName = "port", .Description = "Serve the Runtime's automation subset (127.0.0.1)." },
			CommandLineOption{ .Name = PausedOption, .Value = CommandLineValue::None, .ValueName = {}, .Description = "Start the play session paused at tick 0 (needs --automation)." },
			CommandLineOption{ .Name = ReplayOption, .Value = CommandLineValue::Required, .ValueName = "path", .Description = "Run a replay from its recorded initial scene, parameters and seed, then exit." },
			CommandLineOption{ .Name = VerifyOption, .Value = CommandLineValue::None, .Description = "Verify replay expectations, every state-hash checkpoint and the final state hash." },
#endif
		};

		// The types of the Runtime's automation subset (RuntimeAutomationServer.h), registered into the context's registry
		// before it freezes. Dist retains only the feature-test result schema.
		static void RegisterRuntimeTypes(TypeRegistry& registry)
		{
#if !defined(ENGINE_DIST)
			RegisterAutomationSharedTypes(registry);
			RegisterSharedMethodTypes(registry);
#endif
			RegisterTestResultTypes(registry);
		}

#if !defined(ENGINE_DIST)
		// A path option's value: non-empty, in UTF-8, made absolute against the working directory.
		static Result<std::filesystem::path> ReadPathValue(std::string_view option, std::string_view value)
		{
			if (value.empty())
				return MakeError(ErrorCode::InvalidArgument, "option '{}' needs a path", option);
			if (!IsValidUtf8(value))
				return MakeError(ErrorCode::InvalidArgument, "option '{}' needs a path in UTF-8", option);
			std::error_code error;
			std::filesystem::path path = std::filesystem::absolute(FileSystem::PathFromUtf8(value), error);
			if (error)
				return MakeError(ErrorCode::InvalidArgument, "option '{}': '{}' is not a usable path ({})", option, value, error.message());
			return path;
		}
#endif

		// Game.json next to the executable, or in the Resources folder of a macOS bundle's executable
		// (<Name>.app/Contents/MacOS/<Name>, §14.1).
		static std::filesystem::path GetDefaultManifestPath(const std::filesystem::path& executablePath)
		{
			const std::filesystem::path directory = executablePath.parent_path();
			if (directory.filename() == "MacOS" && directory.parent_path().filename() == "Contents")
				return directory.parent_path() / "Resources" / std::string(GameManifest::FileName);
			return directory / std::string(GameManifest::FileName);
		}

		// The XXH64 of the pak `pak.Path` (relative to `directory`) against the manifest's (§14.1: the exported paks, never
		// others). Streams the file. Errors: those of reading it; Validation naming the pak on a mismatch.
		static Status VerifyPakHash(const std::filesystem::path& directory, const GameManifestPak& pak)
		{
			ENGINE_TRY_ASSIGN(const Scope<NativeDirectoryMount> files, NativeDirectoryMount::Create(directory, MountAccess::ReadOnly));
			ENGINE_TRY_ASSIGN(const VfsPath path, VfsPath::Create("game", pak.Path));
			ENGINE_TRY_ASSIGN(const Scope<IFileStream> stream, files->Open(path));
			constexpr size_t ChunkBytes = size_t{ 1 } << 20;
			std::vector<std::byte> chunk(ChunkBytes);
			XXH64Hasher hasher;
			while (true)
			{
				ENGINE_TRY_ASSIGN(const size_t read, stream->Read(chunk));
				if (read == 0)
					break;
				hasher.Update(std::span<const std::byte>(chunk.data(), read));
			}
			const uint64_t hash = hasher.Digest();
			if (hash != pak.Hash)
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("'{}' does not match {} (XXH64 {:016x}, expected {:016x}): the game's files are damaged", pak.Path,
						GameManifest::FileName, hash, pak.Hash))
						.WithHint("reinstall the game, or export it again"));
			}
			return {};
		}

		// The project settings that ride in Game.pak's TOC (§14.1: Metadata {"Project": <the canonical .eproj document>}).
		static Result<ProjectSettings> ReadProjectSettings(const PakReader& pak, const TypeRegistry& registry)
		{
			const JsonReader metadata(pak.GetMetadata().Get());
			ENGINE_TRY_ASSIGN(const JsonReader project, metadata.GetMember("Project"));
			ProjectLoadOptions options;
			options.StrictUnknowns = true;
			options.SourcePath = std::format("{} Metadata/Project", pak.GetName());
			ProjectLoadReport report;
			return ProjectSerializer::FromJson(project.GetValue(), registry, options, report);
		}

		static bool IsSameSimulation(const SimulationSettings& left, const SimulationSettings& right)
		{
			return left.FixedHz == right.FixedHz && left.MaxStepsPerFrame == right.MaxStepsPerFrame && left.Seed == right.Seed
				&& left.MaxEntities == right.MaxEntities;
		}

		// A startup creation's result: a Gpu error is the device out of memory at startup, which ends the process (§8.14
		// item 7; Graphics/GpuOutOfMemory.h's IsGpuOutOfMemory, the one out-of-memory rule, M18 C18.4 decision 44); other
		// errors, a lost device's among them (Application ends a loss before the first frame, decision 25), get the context
		// `what`.
		template<typename T>
		static Result<T> CheckStartupCreation(Result<T> created, const GraphicsDevice& device, std::string_view what)
		{
			if (created.has_value())
				return created;
			if (IsGpuOutOfMemory(created.error(), device))
				FatalError(FatalErrorKind::OutOfMemory, std::format("Cannot create {}: {}", what, created.error().ToString()));
			return std::unexpected(std::move(created).error().WithContext(std::format("while creating {}", what)));
		}

		// The game view's size: the window's framebuffer, at least 1 x 1. Ordinary live play's view; a deterministic session
		// keeps GetDeterministicViewSize (PlaySession.h, view coordinates).
		static std::pair<uint32_t, uint32_t> GetViewSize(const Window& window)
		{
			return { std::max(window.GetFramebufferWidth(), 1u), std::max(window.GetFramebufferHeight(), 1u) };
		}

	}

	namespace {

#if defined(ENGINE_DIST)
		constexpr TestSuiteSettings::Mode RuntimeTestMode = TestSuiteSettings::Mode::Dist;
#else
		constexpr TestSuiteSettings::Mode RuntimeTestMode = TestSuiteSettings::Mode::Release;
#endif
		constexpr RunModes RuntimeScriptMode = RuntimeTestMode == TestSuiteSettings::Mode::Dist ? RunModes::Dist : RunModes::Release;

		Result<VfsPath> ProjectAssetPath(std::string_view text)
		{
			ENGINE_TRY_ASSIGN(auto path, text.find("://") == std::string_view::npos ? VfsPath::Create("project", text) : VfsPath::Parse(text));
			if (path.GetScheme() != "project" || !path.GetPath().starts_with("Assets/"))
				return MakeError(ErrorCode::Validation, "asset paths must be confined below project://Assets/");
			return path;
		}

	}

	struct RuntimeApp::State final : IPlaySessionHost, IFeatureTestHost
	{
		explicit State(RuntimeApp& app)
			: App(app)
		{
		}
		RuntimeApp& App; // Borrowed owning application, outliving all sessions and the runner.
		RuntimeOptions Options{};
		GameManifest Manifest{};
		// M71 (decision 3G): the game's version as the manifest stamped it, with this Runtime's build, read once (the W71.3
		// review): every script environment copies it.
		ScriptGameVersion GameVersion{};
		Ref<const PakReader> GamePak;
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the island-asset owner record every session over
		// the Runtime's asset manager shares (PrepareSession); declared before the sessions' owners (Session, Runner, Player), so
		// it outlives them.
		SubSceneAssetOwners SubSceneOwners{};
		Scope<PlaySession> Session;
		PlaySession* TestSession = nullptr; // Borrowed from Runner, unpublished before destruction.
		ProjectSettings Project{};
		Ref<const ScriptFieldSchemaSource> Schemas{};
		// M19 (Docs/Decisions/0030-m19-contract.md decision 30): the game's native module when this Runtime links one
		// (GetLinkedNativeModule), null otherwise; every session runs it.
		Ref<const NativeModuleTypes> Native{};
		ScriptErrorStream Errors{};
		std::map<uint64_t, ReplayHeader> Headers{};
		uint64_t NextSerial = 1;
		uint64_t ReplayInputSerial = 0;
		uint64_t RenderedSerial = 0;
		uint64_t RenderedGeneration = 0;
		// M26 (C26.1; Docs/Decisions/0037-m26-contract.md decision 10, stream X-C): the game view's history (TAA's jitter and
		// motion, auto-exposure's delta time), reset whenever the shown session or its scene changes (RenderedSerial,
		// RenderedGeneration), and the unscaled seconds the frames ran since the view's last render (OnUpdate adds each frame's,
		// OnRender hands them to the history and starts again), which the view's auto-exposure adapts over.
		RenderViewHistory ViewHistory{};
		double UnrenderedSeconds = 0.0;
		FeatureTestRunner Runner{};
		ReplayPlayer Player{};
		ScriptApiCoverage CoverageStart{};
		bool TestsComplete = false;
		bool ReplayComplete = false;
		uint32_t ViewWidth = 0; // the game view (the framebuffer) last seen: ordinary live play's view
		uint32_t ViewHeight = 0;
		bool SessionViewFixed = false; // Session is deterministic and keeps its fixed view (PrepareSession)
		// With a device: the renderer of the game view, its blit into the frame target (created for the target's format at
		// the first rendered frame, when the swapchain's format is known), and the capture of screenshots.
		Scope<GpuResourceCache> GpuCache;
		Scope<SceneRendererPipelines> Pipelines;
		Scope<SceneRenderer> Renderer;
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3H): the mirrors the cache dropped with released assets since
		// the application started (stats.get's subSceneStreaming.releasedMirrors).
		size_t ReleasedMirrors = 0;
		Scope<BlitPass> Blit;
		nvrhi::Format BlitFormat = nvrhi::Format::UNKNOWN;
		Scope<ViewportCapture> Capture;
		// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decision 33): the blit is the one GPU object of the Runtime outside
		// the placement rule's places (the renderer, the pipelines, the cache and the capture recover themselves), so the
		// application registers it, "RuntimeApp", once the others exist (CreateRenderers): its Release drops the blit and the
		// game view's pending submission, and the next rendered frame creates the blit again.
		GpuRecreationRegistration Recreation;
		bool RenderFailing = false; // the last frame's render or blit failed, so the next failure is not logged again
		// M18 (C18.4, Docs/Decisions/0029-m18-contract.md decision 44): the game view's size whose Resize ran out of memory
		// (0x0: none), at which the view goes on at its previous size, shown scaled by the blit, until the size changes; and
		// whether the frame's render or blit ran out of memory, so the device trims after the frame's submission
		// (OnRenderSubmitted) and the next frame renders again.
		uint32_t FailedViewWidth = 0;
		uint32_t FailedViewHeight = 0;
		bool TrimAfterSubmission = false;
		std::optional<uint64_t> PendingRenderFrame{};
		// M8 stale mirrors (SceneRenderer.h): when the collections also release what the start scene's first frame did not
		// use (CreateRenderers notes the start scene as the shown scene's change).
		StaleMirrorSchedule Mirrors{};
		bool Running = false; // OnInitialize succeeded: the frames ran
		bool ScreenshotWritten = false;
		// stats.get's droppedSeconds is per session (FrameLoop.h: hosts subtract a baseline taken at session start); the
		// loop's total keeps growing across recording and replay restarts.
		uint64_t TimingSession = 0;
		double TimingDroppedBase = 0.0;
#if !defined(ENGINE_DIST)
		Scope<RuntimeAutomationServer> Server;
		std::string PhaseText{}; // reused for every script phase (OnScriptPhase)
		// The F1 stats overlay of a windowed run (Engine/ImGui/StatsOverlay.h): hidden at start, toggled by OnEvent.
		StatsOverlayToggle Overlay{};
#endif
		[[nodiscard]] PlaySession* ActiveSession() const { return Options.FeatureTest ? TestSession : Session.get(); }
		[[nodiscard]] ScriptEnvironment GetScriptEnvironment() const override;
		[[nodiscard]] Status SetScriptCursorMode(CursorMode mode) override;
		[[nodiscard]] CursorMode GetScriptCursorMode() const override;
		void OnScriptError(const ScriptError& error, bool fatal) override;
		void OnScriptPhase(std::string_view script, std::string_view callback) override;
		void ReadFrameStatistics(ScriptPerformanceStats& stats) const override;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 3): the window's display settings, through Application.
		[[nodiscard]] Result<std::vector<DisplayVideoMode>> GetDisplayModes() const override { return App.GetDisplayVideoModes(); }
		[[nodiscard]] Result<DisplaySettings> GetDisplaySettings() const override { return App.GetDisplaySettings(); }
		[[nodiscard]] Status RequestDisplaySettings(const DisplaySettings& settings) override { return App.RequestDisplaySettings(settings); }
		// M28 (decision 8): a live session's save data, user://SaveData/Store.json; a headless run reads it and never writes it.
		[[nodiscard]] std::filesystem::path GetSaveDataFile() { return App.GetProcessContext().GetUserDataPaths().Root / "SaveData" / "Store.json"; }
		[[nodiscard]] Status CommitSaveData(const Json& values) override
		{
			if (App.GetSpecification().Window == WindowMode::Headless)
				return MakeError(ErrorCode::Unsupported, "a headless run reads the game's save data and never writes it");
			return WriteSaveDataFile(GetSaveDataFile(), values);
		}
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3E): a live session's player bindings,
		// user://Input.json, which a windowed run reads when its live session starts; a headless run never writes them.
		[[nodiscard]] Status SaveInputBindings(std::span<const InputActionDefinition> actions) override
		{
			if (App.GetSpecification().Window == WindowMode::Headless)
				return MakeError(ErrorCode::Unsupported, "a headless run never writes the player's bindings");
			return WriteInputBindingsFile(App.GetContext().GetVfs(), actions);
		}
		// M63 (decision 3G): a live session's pads, through the window (Window::SetGamepadRumble: an Xbox-compatible pad on
		// Windows while the window has focus; unsupported headless).
		[[nodiscard]] Status SetGamepadRumble(uint32_t gamepad, float low, float high) override
		{
			return App.GetContext().GetWindow()->SetGamepadRumble(gamepad, low, high);
		}
		[[nodiscard]] bool IsGamepadRumbleSupported(uint32_t gamepad) const override { return App.GetContext().GetWindow()->IsGamepadRumbleSupported(gamepad); }
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3C): a photo of the session's view, re-rendered through the
		// screenshot capture after the asset loads are published, as --screenshot-at renders (§8.13).
		[[nodiscard]] Result<PhotoCapture> CapturePhoto(PlaySession& session, const RenderExtractionRequest& request) override;
		// M60 (decision 3C): where a session's photos go: user://Photos for a windowed live run (a recording included) and a
		// test run's suites; none for a replay, a headless run that is not a test run and --renderer none.
		[[nodiscard]] PhotoAlbumSpecification MakePhotoAlbum(bool suite, bool replay);
		// The droppedSeconds baseline of the session just installed (TimingSession).
		void BeginSessionTiming()
		{
			TimingSession = Session != nullptr ? Session->GetSerial() : 0;
			TimingDroppedBase = App.GetFrameStatistics().DroppedSeconds;
		}
		// Each suite and replay session of a test run starts from the cursor baseline, never a previous suite's mode.
		void ResetTestCursor() { App.GetContext().GetWindow()->SetCursorMode(CursorMode::Normal); }
		[[nodiscard]] const ProjectSettings& GetProjectSettings() const override { return Project; }
		[[nodiscard]] Result<AssetHandle> ResolveTestScript(std::string_view path) override;
		[[nodiscard]] Result<std::vector<std::string>> ExpandReplayPaths(std::span<const std::string> globs) override;
		[[nodiscard]] Result<AssetRef<ReplayData>> LoadReplay(std::string_view path) override;
		[[nodiscard]] Result<ReplayHeader> DescribeReplayHeader(const PlaySession& session) const override;
		[[nodiscard]] Result<Scope<PlaySession>> CreateSuiteSession(const TestSuiteSettings& suite, TestSuiteSettings::Mode mode,
			IPlaySessionTestHook& hook, IScriptTestHost& testHost) override;
		[[nodiscard]] Result<Scope<PlaySession>> CreateReplaySession(const ReplayHeader& header, TestSuiteSettings::Mode mode) override;
		void SetActiveTestSession(PlaySession* session) override
		{
			TestSession = session;
			Mirrors.NoteSceneChange();
		}
		[[nodiscard]] AudioEngine* GetAudioEngine() const override { return App.GetContext().GetAudioEngine(); }
		[[nodiscard]] Status CaptureScreenshot(PlaySession& session, std::string_view name) override;
		[[nodiscard]] Status ReloadScript(PlaySession&, AssetHandle) override { return MakeError(ErrorCode::Unsupported, "exported scripts cannot be reloaded"); }
		[[nodiscard]] Result<TestCoverageReport> GetCoverage() const override;
		[[nodiscard]] AssetManager* GetAssetManager() const override;
		[[nodiscard]] Result<Json> Evaluate(PlaySession& session, const ReplayBytecodeExpectation& expectation) override;
		// The session keeps the fixed deterministic view (PlaySession.h, view coordinates) with `fixedView`, a test host or
		// options.Lockstep; otherwise it starts with the framebuffer, which OnUpdate keeps it at.
		// M60: `replay` for a replay's session, which takes no photos.
		[[nodiscard]] Result<Scope<PlaySession>> PrepareSession(AssetHandle scene, ProjectSettings project, const PlayStartOptions& options,
			bool ownsAudio = false, IPlaySessionTestHook* hook = nullptr, IScriptTestHost* testHost = nullptr, bool deferActivation = false,
			bool fixedView = false, bool replay = false);
		[[nodiscard]] Result<PlaySession*> Restart(const ReplayHeader& header, const PlayStartOptions& options, bool replay);
		[[nodiscard]] Result<std::string> ValidateReplayOutput(std::string_view path) const;
		[[nodiscard]] Result<std::string> WriteReplay(std::string_view path, const ReplayDocument& document);
		void ReleaseReplayInput(uint64_t serial)
		{
			if (ReplayInputSerial == serial)
				ReplayInputSerial = 0;
		}
		// The run's reports from the runner's result (WriteTestReports).
		[[nodiscard]] Status WriteTestResults();
		// <working directory>/bin/TestResults/FeatureTest-<Mode>.{json,xml} from `report`.
		[[nodiscard]] Status WriteTestReports(TestRunResult report);
	};

	ScriptEnvironment RuntimeApp::State::GetScriptEnvironment() const
	{
		const Window& window = *App.GetContext().GetWindow();
		ScriptEnvironment environment;
		environment.IsHeadless = App.GetSpecification().Window == WindowMode::Headless;
		environment.IsFocused = window.IsFocused();
		environment.Version = Manifest.EngineVersion;
		// M71 (decision 3G): what the export stamped, never a development build; the build is this Runtime's own. A play
		// session presents its project's Export.Version (Game.pak's, written from the settings Game.json's came from).
		environment.Game = GameVersion;
		// The game view (PlaySession.h, view coordinates): the framebuffer the game renders into, which a session also
		// reports itself; never the window's screen-coordinate size, which differs on scaled (Retina) displays.
		const auto [viewWidth, viewHeight] = Utils::GetViewSize(window);
		environment.WindowSize = { static_cast<float>(viewWidth), static_cast<float>(viewHeight) };
#if defined(ENGINE_PLATFORM_WINDOWS)
		environment.Platform = "Windows";
#elif defined(ENGINE_PLATFORM_LINUX)
		environment.Platform = "Linux";
#else
		environment.Platform = "macOS";
#endif
		return environment;
	}

	void RuntimeApp::State::ReadFrameStatistics(ScriptPerformanceStats& stats) const
	{
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the frame loop's and the game view's renderer's last
		// observations, in every configuration, Dist included.
		const FrameLoopStatistics frame = App.GetFrameStatistics();
		stats.Fps = frame.Fps;
		stats.CpuMilliseconds = frame.CpuMilliseconds;
		if (Renderer != nullptr)
			AddRenderStatistics(stats, Renderer->GetRenderStats());
	}

	Status RuntimeApp::State::SetScriptCursorMode(CursorMode mode)
	{
		App.GetContext().GetWindow()->SetCursorMode(mode);
		return {};
	}
	CursorMode RuntimeApp::State::GetScriptCursorMode() const
	{
		return App.GetContext().GetWindow()->GetCursorMode();
	}
	void RuntimeApp::State::OnScriptError(const ScriptError& error, bool /*fatal*/)
	{
		// The event carries the bounded message the history keeps.
		const ScriptError& retained = Errors.Add(error);
		App.GetContext().GetEventLog().Append({ .Seq = 0, .Tick = retained.Tick, .Type = EngineEventType::ScriptErrorRaised, .Id = retained.Entity, .Path = retained.Script, .Name = {}, .Message = retained.Message, .Dirty = false });
	}

	void RuntimeApp::State::OnScriptPhase(std::string_view script, std::string_view callback)
	{
#if !defined(ENGINE_DIST)
		// §13.2: a Busy answer of the automation subset names the running gameplay entry.
		if (Server == nullptr)
			return;
		if (script.empty() && callback.empty())
		{
			Server->GetWatchdog().SetScriptPhase({});
			return;
		}
		FormatScriptPhase(PhaseText, script, callback);
		Server->GetWatchdog().SetScriptPhase(PhaseText);
#else
		static_cast<void>(script);
		static_cast<void>(callback);
#endif
	}

	Result<AssetHandle> RuntimeApp::State::ResolveTestScript(std::string_view path)
	{
		ENGINE_TRY_ASSIGN(auto canonical, ProjectAssetPath(path));
		const auto handle = App.m_Assets->Resolve(canonical.GetPath());
		if (!handle)
			return MakeError(ErrorCode::NotFound, "test script '{}' is missing from the game pak", path);
		ENGINE_TRY_ASSIGN(auto asset, App.m_Assets->Load(*handle));
		const auto script = AssetCast<ScriptData>(asset);
		if (!script || script->Kind != ScriptKind::TestSuite)
			return MakeError(ErrorCode::Validation, "'{}' is not a cooked test suite", path);
		return *handle;
	}

	Result<std::vector<std::string>> RuntimeApp::State::ExpandReplayPaths(std::span<const std::string> globs)
	{
		std::vector<std::string> result;
		for (const auto& glob : globs)
		{
			std::string checked = glob;
			std::replace(checked.begin(), checked.end(), '*', 'x');
			std::replace(checked.begin(), checked.end(), '?', 'x');
			ENGINE_TRY(ProjectAssetPath(checked));
			std::string_view pattern = glob;
			if (pattern.starts_with("project://"))
				pattern.remove_prefix(10);
			bool matched = false;
			for (const auto& entry : GamePak->GetEntries())
				if (entry.Type == "Replay" && MatchesPathGlob(pattern, entry.Path))
				{
					matched = true;
					result.push_back(entry.Path);
				}
			if (!matched && glob.find_first_of("*?") == std::string::npos)
				return MakeError(ErrorCode::NotFound, "replay '{}' is missing from the game pak", glob);
		}
		std::ranges::sort(result);
		result.erase(std::unique(result.begin(), result.end()), result.end());
		return result;
	}

	Result<AssetRef<ReplayData>> RuntimeApp::State::LoadReplay(std::string_view path)
	{
		if (path.starts_with("user://"))
		{
#if defined(ENGINE_DIST)
			return MakeError(ErrorCode::Unsupported, "Dist replay verification requires a cooked replay in the game pak");
#else
			ENGINE_TRY_ASSIGN(auto canonical, VfsPath::Parse(path));
			if (!canonical.GetPath().starts_with("Replays/") || canonical.GetExtension() != ".replay")
				return MakeError(ErrorCode::Validation, "user recordings must be below user://Replays/ with a .replay extension");
			ENGINE_TRY_ASSIGN(auto text, App.GetContext().GetVfs().ReadText(canonical));
			ReplayLoadReport report;
			ENGINE_TRY_ASSIGN(auto document, ReplayFromText(text, report, true));
			auto replay = CreateRef<ReplayData>();
			replay->Header = document.Header;
			replay->Events = document.Events;
			replay->Checkpoints = document.Checkpoints;
			replay->FinalTick = document.FinalTick;
			replay->FinalStateHash = document.FinalStateHash;
			// M71 (decision 3E): the divergence record, so a failed playback names what diverged.
			replay->Divergence = document.Divergence;
			replay->FinalDivergence = document.FinalDivergence;
			for (size_t i = 0; i < document.Expect.size(); ++i)
			{
				const auto& source = document.Expect[i];
				const std::string label = "=" + canonical.ToString();
				const std::string pointer = std::format("/Expect/{}/Luau", i);
				ENGINE_TRY_ASSIGN(auto compiled, ScriptCompiler::Compile({ .Source = source.Luau, .Mode = ScriptCompileMode::ExpressionOrChunk, .ChunkName = label, .JsonPointer = pointer }));
				ReplayBytecodeExpectation expectation;
				expectation.Tick = source.Tick;
				expectation.Script.Bytecode = std::move(compiled.Bytecode);
				expectation.Script.SourceMap = std::move(compiled.SourceMap);
				replay->Expect.push_back(std::move(expectation));
			}
			return AssetRef<ReplayData>(std::move(replay));
#endif
		}
		ENGINE_TRY_ASSIGN(auto canonical, ProjectAssetPath(path));
		const auto handle = App.m_Assets->Resolve(canonical.GetPath());
		if (!handle)
			return MakeError(ErrorCode::NotFound, "replay '{}' is missing from the game pak", path);
		ENGINE_TRY_ASSIGN(auto asset, App.m_Assets->Load(*handle));
		auto replay = AssetCast<ReplayData>(asset);
		if (!replay)
			return MakeError(ErrorCode::Validation, "'{}' is not a cooked Replay asset", path);
		return replay;
	}

	Result<ReplayHeader> RuntimeApp::State::DescribeReplayHeader(const PlaySession& session) const
	{
		const auto found = Headers.find(session.GetSerial());
		if (found == Headers.end() || !found->second.Scene.Handle.IsValid())
			return MakeError(ErrorCode::InvalidState, "recording requires a reproducible scene asset");
		return found->second;
	}

	Result<PhotoCapture> RuntimeApp::State::CapturePhoto(PlaySession& session, const RenderExtractionRequest& request)
	{
		if (Capture == nullptr)
			return MakeError(ErrorCode::Unsupported, "the game renders nothing (--renderer none), so it takes no photos");
		const auto start = std::chrono::steady_clock::now();
		App.m_Assets->WaitIdle();
		ENGINE_TRY_ASSIGN(const RenderSnapshot snapshot, session.ExtractView(request));
		ENGINE_TRY_ASSIGN(Image image, Capture->Capture({ .Width = request.Width, .Height = request.Height, .MaxDimension = 0 }, snapshot));
		const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		return PhotoCapture{ .Pixels = std::move(image), .Milliseconds = milliseconds };
	}

	PhotoAlbumSpecification RuntimeApp::State::MakePhotoAlbum(bool suite, bool replay)
	{
		// The W60.1 review's finding 7: the choice is RuntimePhotos.h's, tested without a window.
		return MakeRuntimePhotoAlbum(App.GetSpecification().Renderer, App.GetSpecification().Window == WindowMode::Headless, suite, replay,
			App.GetProcessContext().GetUserDataPaths().Root, &App.GetContext().GetJobSystem());
	}

	Result<Scope<PlaySession>> RuntimeApp::State::PrepareSession(AssetHandle scene, ProjectSettings project, const PlayStartOptions& options,
		bool ownsAudio, IPlaySessionTestHook* hook, IScriptTestHost* testHost, bool deferActivation, bool fixedView, bool replay)
	{
		// The session keeps the start document (Scene.Reload, M20): the cooked asset's own immutable document, not a copy.
		Ref<const Json> document;
		if (scene.IsValid())
		{
			ENGINE_TRY_ASSIGN(auto asset, App.m_Assets->Load(scene));
			const auto data = AssetCast<SceneData>(asset);
			if (!data || !data->Document)
				return MakeError(ErrorCode::Validation, "session start asset is not a Scene");
			document = data->Document;
		}
		else
		{
			auto ids = UUIDGenerator::CreateDeterministic(0);
			auto empty = Scene::Create({ .Name = "Test", .Registry = &App.GetContext().GetTypeRegistry(), .IdGenerator = &ids });
			ENGINE_TRY_ASSIGN(Json emptyDocument, SceneSerializer::ToJson(*empty));
			document = CreateRef<const Json>(std::move(emptyDocument));
		}
		ENGINE_TRY_ASSIGN(const uint32_t sceneSeed, JsonReader(*document).ReadMember<uint32_t>("Seed"));
		if (options.PauseOnError)
			project.Scripting.PauseOnError = *options.PauseOnError;
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 3): the start locale, as a replay's FixedHz; absent: the project's.
		if (options.Locale.has_value())
		{
			if (!options.Locale->empty() && !IsLocaleTag(*options.Locale))
				return MakeError(ErrorCode::InvalidArgument, "the start locale must be empty or a locale tag (got '{}')", *options.Locale);
			project.Localization.Locale = *options.Locale;
		}
		PlaySessionSpecification spec;
		spec.Registry = &App.GetContext().GetTypeRegistry();
		spec.Assets = App.m_Assets.get();
		// Scene.GetCurrent's asset: the start scene, a suite's or a replay's; none for a suite without a scene.
		spec.SceneAsset = scene;
		spec.ScriptApi = &App.GetContext().GetScriptApiRegistry();
		spec.ScriptSchemas = Schemas;
		spec.Native = Native;
		spec.Project = std::move(project);
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3G): a replay's recorded game version.
		spec.GameVersion = options.GameVersion;
		spec.Serial = NextSerial++;
		spec.Seed = options.Seed.value_or(PlaySession::ComputeSessionSeed(spec.Project.Simulation.Seed, sceneSeed));
		spec.Parameters = options.Parameters;
		// A deterministic session (a test suite, a replay, a recording, every lockstep session) keeps the project's window
		// size whatever the window or the display's scale, as the editor's do, so its results and hashes match theirs;
		// ordinary live play follows the framebuffer (OnUpdate).
		fixedView = fixedView || testHost != nullptr || options.Lockstep;
		const glm::uvec2 view = fixedView ? GetDeterministicViewSize(spec.Project.Window) : glm::uvec2(ViewWidth, ViewHeight);
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 8): the save data. A fixed-view session keeps it in memory, from
		// the options (a replay's header) or empty; a live session, a headless one included, starts with the game's store.
		if (!options.SaveData.IsNull())
			spec.SaveData = options.SaveData;
		else if (!fixedView)
		{
			// A headless run never writes the store, so it leaves a corrupt one in place: the next windowed run moves it aside
			// and tells the player (the W28.2 review's finding 6; the Dist smoke test runs on the real user data).
			const SaveDataCorruption corruption = App.GetSpecification().Window == WindowMode::Headless ? SaveDataCorruption::LeaveInPlace
																										: SaveDataCorruption::MoveAside;
			SaveDataFileLoad saveData = LoadSaveDataFile(GetSaveDataFile(), corruption);
			spec.SaveData = std::move(saveData.Values);
			spec.SaveDataLoadError = std::move(saveData.Error);
		}
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3E): the player's bindings, read for the live session of a
		// windowed run only, as Display.json is: a fixed-view session (FeatureTest, a replay, a recording, lockstep) and a
		// headless run play the project's bindings, so every replay plays as it was recorded.
		if (!fixedView && App.GetSpecification().Window != WindowMode::Headless)
		{
			InputBindingsFileLoad bindings = ReadInputBindingsFile(App.GetContext().GetVfs());
			if (bindings.Problem.has_value())
				ENGINE_WARN("{}", *bindings.Problem);
			spec.InputBindings = std::move(bindings.Actions);
			spec.InputBindingsLoadError = std::move(bindings.Problem);
		}
		spec.ViewWidth = view.x;
		spec.ViewHeight = view.y;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3C): the photo album (MakePhotoAlbum).
		spec.Photos = MakePhotoAlbum(testHost != nullptr, replay);
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3D): islands prepare on the context's jobs.
		spec.Jobs = &App.GetContext().GetJobSystem();
		// M67 (decision 3A): every session over the Runtime's asset manager shares its owner record.
		spec.SubSceneOwners = &SubSceneOwners;
		spec.Audio = GetAudioEngine();
		spec.OwnsAudioTime = ownsAudio;
		spec.Host = this;
		spec.Environment = GetScriptEnvironment();
		spec.ScriptRunMode = RuntimeScriptMode;
		spec.TestMode = testHost != nullptr;
		spec.TestHook = hook;
		spec.TestHost = testHost;
		ENGINE_TRY_ASSIGN(auto session, PlaySession::Prepare(spec, document));
		// Runtime starts at the session's default scale; OnCreate/OnStart may change it. Recording and replay
		// options do not expose a time-scale override, and applying their default here would erase that gameplay write.
		session->SetLockstep(options.Lockstep, options.LockstepOwner);
		session->SetPaused(options.Paused || session->IsPaused());
		if (!deferActivation)
			session->Activate();
		ReplayHeader header;
		header.Scene = { scene, scene.IsValid() ? App.m_Assets->GetReferencePath(scene) : "" };
		header.Parameters.Set(session->GetLoadParameters());
		header.SaveData.Set(session->GetSaveData().ToJson());
		// M38 (decision 5): the locale the session starts in, which every replay of a recording starts in.
		header.Locale = std::string(session->GetStartLocale());
		header.Seed = spec.Seed;
		header.FixedHz = spec.Project.Simulation.FixedHz;
		// The running engine's version (ADR 0038, friction F10), never the build id, so a commit rewrites no replay
		// (Docs/Decisions/0030-m19-contract.md decision 13).
		header.EngineVersion = std::string(EngineVersionString);
		// The run mode that recorded it (Release, or Dist), never the build configuration: Debug and Release Runtimes record
		// the same bytes (§9.1, ADR 0022 "Integration").
		header.Config = RuntimeTestMode == TestSuiteSettings::Mode::Dist ? "Dist" : "Release";
		Headers[session->GetSerial()] = std::move(header);
		return session;
	}

	Result<Scope<PlaySession>> RuntimeApp::State::CreateSuiteSession(const TestSuiteSettings& suite, TestSuiteSettings::Mode mode,
		IPlaySessionTestHook& hook, IScriptTestHost& testHost)
	{
		if (mode != RuntimeTestMode)
			return MakeError(ErrorCode::InvalidArgument, "test mode does not match this Runtime");
		AssetHandle scene;
		if (!suite.Scene.empty())
		{
			ENGINE_TRY_ASSIGN(auto path, ProjectAssetPath(suite.Scene));
			const auto found = App.m_Assets->Resolve(path.GetPath());
			if (!found)
				return MakeError(ErrorCode::NotFound, "suite scene '{}' is missing", suite.Scene);
			scene = *found;
		}
		ProjectSettings project = Project;
		project.Scripting = ApplyTestSuiteOverrides(Project.Scripting, suite.Overrides);
		PlayStartOptions options;
		options.Parameters = suite.Parameters;
		options.Lockstep = suite.Clock.empty();
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 6): the suite's effective locale (the runner fills it); empty:
		// the project's.
		if (!suite.Locale.empty())
			options.Locale = suite.Locale;
		ResetTestCursor();
		return PrepareSession(scene, std::move(project), options, true, &hook, &testHost);
	}

	Result<Scope<PlaySession>> RuntimeApp::State::CreateReplaySession(const ReplayHeader& header, TestSuiteSettings::Mode mode)
	{
		if (mode != RuntimeTestMode)
			return MakeError(ErrorCode::InvalidArgument, "replay mode does not match this Runtime");
		ProjectSettings project = Project;
		project.Simulation.FixedHz = header.FixedHz;
		PlayStartOptions options;
		options.Seed = header.Seed;
		options.Parameters = header.Parameters;
		options.SaveData = header.SaveData.IsNull() ? VariantValue(Json::object()) : header.SaveData;
		options.Lockstep = true;
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 5): the header's start locale, or the project's for a header
		// without one; never --locale.
		options.Locale = header.Locale.value_or(project.Localization.Locale);
		// M71 (decision 3G): the header's game version, or the Runtime's for a header without one.
		options.GameVersion = header.Game;
		ResetTestCursor();
		return PrepareSession(header.Scene.Handle, std::move(project), options, true, nullptr, nullptr, false, false, true);
	}

	Result<Json> RuntimeApp::State::Evaluate(PlaySession& session, const ReplayBytecodeExpectation& expectation)
	{
		if (!session.GetScripts())
			return MakeError(ErrorCode::InvalidState, "replay session has no script VM");
		ENGINE_TRY_ASSIGN(auto result, session.GetScripts()->ExecuteBytecode(expectation.Script));
		return result.Value.Get();
	}

	Result<PlaySession*> RuntimeApp::State::Restart(const ReplayHeader& header, const PlayStartOptions& options, bool replay)
	{
		// Preparation has no callbacks or audio effects. Failure preserves the old session, including its run state.
		ProjectSettings project = Project;
		project.Simulation.FixedHz = header.FixedHz;
		// Recording and replay sessions are deterministic: they keep the fixed view, lockstep or not.
		ENGINE_TRY_ASSIGN(auto prepared, PrepareSession(header.Scene.Handle, std::move(project), options, false, nullptr, nullptr, true, true, replay));
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the replaced session ends its islands' ledger
		// while the replacement lives: the assets the replacement's islands use pass to it, and the rest is released.
		if (Session != nullptr)
			static_cast<void>(Session->ReleaseAllStreamedAssets());
		Session.reset();
		Session = std::move(prepared);
		SessionViewFixed = true;
		Session->Activate();
		ReplayInputSerial = replay ? Session->GetSerial() : 0;
		Mirrors.NoteSceneChange();
		BeginSessionTiming();
		return Session.get();
	}

	Result<std::string> RuntimeApp::State::ValidateReplayOutput(std::string_view path) const
	{
		// Writes accept a relative destination, reads also accept the returned canonical identity (ADR 0019).
		ENGINE_TRY_ASSIGN(auto relative, VfsPath::Create("user", path));
		if (relative.GetExtension() != ".replay")
			return MakeError(ErrorCode::Validation, "recording output needs a .replay extension");
		ENGINE_TRY_ASSIGN(auto canonical, VfsPath::Create("user", "Replays/" + std::string(relative.GetPath())));
		const auto& vfs = App.GetContext().GetVfs();
		if (!vfs.IsMounted("user"))
			return MakeError(ErrorCode::PermissionDenied, "the Runtime user-data mount is unavailable");
		// Check existing components without creating directories or consuming a recorder. The VFS applies its case
		// policy and reports inaccessible ancestors. The writer repeats this before its atomic replacement.
		for (VfsPath current = canonical; !current.IsRoot(); current = current.GetParent())
		{
			auto info = vfs.GetInfo(current);
			if (!info && info.error().GetCode() != ErrorCode::NotFound)
				return std::unexpected(info.error());
			if (info && (current == canonical ? info->IsDirectory : !info->IsDirectory))
				return MakeError(ErrorCode::Validation, "recording output '{}' conflicts with an existing file or directory", current.ToString());
		}
		return canonical.ToString();
	}

	Result<std::string> RuntimeApp::State::WriteReplay(std::string_view path, const ReplayDocument& document)
	{
		ENGINE_TRY_ASSIGN(auto canonical, ValidateReplayOutput(path));
		ENGINE_TRY_ASSIGN(auto file, VfsPath::Parse(canonical));
		ENGINE_TRY_ASSIGN(auto text, ReplayToText(document));
		auto& vfs = App.GetContext().GetVfs();
		ENGINE_TRY(vfs.CreateDirectories(file.GetParent()));
		ENGINE_TRY(vfs.WriteFileAtomic(file, std::as_bytes(std::span(text.data(), text.size()))));
		return canonical;
	}

	Status RuntimeApp::State::CaptureScreenshot(PlaySession& session, std::string_view name)
	{
		ENGINE_TRY_ASSIGN(auto file, VfsPath::Create("user", "TestResults/" + std::string(name) + ".png"));
		if (!Capture)
			return MakeError(ErrorCode::Unsupported, "test screenshots require a renderer");
		App.m_Assets->WaitIdle();
		// At the session's fixed view, the project's window size, as the editor takes test screenshots.
		const glm::uvec2 view = session.GetViewSize();
		const RenderExtractionRequest request = MakeTestScreenshotRequest(session, view.x, view.y);
		ENGINE_TRY_ASSIGN(auto snapshot, session.ExtractView(request));
		ENGINE_TRY_ASSIGN(auto image, Capture->Capture({ .Width = view.x, .Height = view.y, .MaxDimension = 0 }, snapshot));
		ENGINE_TRY_ASSIGN(auto png, EncodePng(image));
		auto& vfs = App.GetContext().GetVfs();
		ENGINE_TRY(vfs.CreateDirectories(file.GetParent()));
		return vfs.WriteFileAtomic(file, png);
	}

	AssetManager* RuntimeApp::State::GetAssetManager() const
	{
		return App.m_Assets.get();
	}

	Result<TestCoverageReport> RuntimeApp::State::GetCoverage() const
	{
		const auto& api = App.GetContext().GetScriptApiRegistry();
		ENGINE_TRY_ASSIGN(auto coverage, api.GetCoverage(RuntimeScriptMode));
		ENGINE_TRY_ASSIGN(auto definitions, api.GenerateDefinitions());
		TestCoverageReport report;
		report.RegistryFingerprint = std::format("{:016x}", XXH64(definitions));
		ENGINE_TRY_ASSIGN(report.Counters, MakeScriptApiCoverageCounters(coverage, CoverageStart));
		return report;
	}

	Status RuntimeApp::State::WriteTestResults()
	{
		ENGINE_TRY_ASSIGN(TestRunResult report, Runner.GetResult());
		return WriteTestReports(std::move(report));
	}

	Status RuntimeApp::State::WriteTestReports(TestRunResult report)
	{
		// <working directory>/bin/TestResults/FeatureTest-<Mode>.{json,xml}: fixed names, which M15's export stage reads
		// (Docs/Decisions/0022-m14-contract.md decision 7).
		const auto directory = std::filesystem::path("bin") / "TestResults";
		const std::string name = RuntimeTestMode == TestSuiteSettings::Mode::Dist ? "FeatureTest-Dist" : "FeatureTest-Release";
		const auto jsonPath = directory / (name + ".json");
		const auto junitPath = directory / (name + ".xml");
		report.JsonPath = FileSystem::PathToUtf8(jsonPath);
		report.JunitPath = FileSystem::PathToUtf8(junitPath);
		ENGINE_TRY_ASSIGN(auto json, TestRunResultToJson(report, App.GetContext().GetTypeRegistry()));
		ENGINE_TRY_ASSIGN(auto text, JsonWriter::Write(json));
		ENGINE_TRY_ASSIGN(auto junit, TestRunResultToJUnit(report));
		ENGINE_TRY(FileSystem::CreateDirectories(directory));
		ENGINE_TRY(FileSystem::WriteFileAtomic(jsonPath, std::as_bytes(std::span(text.data(), text.size()))));
		ENGINE_TRY(FileSystem::WriteFileAtomic(junitPath, std::as_bytes(std::span(junit.data(), junit.size()))));
		ENGINE_INFO("Feature tests {}: {} cases; results '{}'", report.Passed ? "passed" : "failed", report.Cases.size(), report.JsonPath);
		return {};
	}

	std::span<const CommandLineOption> GetRuntimeCommandLineOptions()
	{
		return Utils::RuntimeCommandLineOptions;
	}

	Result<RuntimeOptions> ParseRuntimeOptions(const CommandLine& commandLine, const std::filesystem::path& executablePath)
	{
		RuntimeOptions options;
		options.ManifestPath = Utils::GetDefaultManifestPath(executablePath);
		options.FeatureTest = commandLine.Has(Utils::FeatureTestOption);
		if (auto filter = commandLine.GetValue(Utils::FilterOption))
		{
			if (!options.FeatureTest)
				return MakeError(ErrorCode::InvalidArgument, "--filter requires --feature-test");
			options.Filter = *filter;
		}
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 8): outside the non-Dist block, so Dist parses it as Release does.
		if (const std::optional<std::string_view> locale = commandLine.GetValue(Utils::LocaleOption))
		{
			if (!IsLocaleTag(*locale))
			{
				return MakeError(ErrorCode::InvalidArgument, "option '{}' takes a locale tag of 1 to {} ASCII letters, digits and '-' starting with a letter, such as de or pt-BR; got '{}'",
					Utils::LocaleOption, MaxStringTableLocaleBytes, *locale);
			}
			options.Locale = std::string(*locale);
		}
#if !defined(ENGINE_DIST)
		if (auto replay = commandLine.GetValue(Utils::ReplayOption))
		{
			if (replay->empty())
				return MakeError(ErrorCode::InvalidArgument, "--replay requires a path");
			options.Replay = *replay;
		}
		options.VerifyReplay = commandLine.Has(Utils::VerifyOption);
		if (options.VerifyReplay && options.Replay.empty())
			return MakeError(ErrorCode::InvalidArgument, "--verify requires --replay");
		if (const std::optional<std::string_view> manifest = commandLine.GetValue(Utils::ManifestOption))
		{
			ENGINE_TRY_ASSIGN(options.ManifestPath, Utils::ReadPathValue(Utils::ManifestOption, *manifest));
		}

		if (const std::optional<std::string_view> screenshot = commandLine.GetValue(Utils::ScreenshotAtOption))
		{
			// "<tick>:<path>": the tick is digits only, so the first ':' ends it (a Windows path has its own ':').
			const size_t colon = screenshot->find(':');
			const std::string_view tick = screenshot->substr(0, std::min(colon, screenshot->size()));
			RuntimeOptions::ScreenshotAt at;
			const std::from_chars_result parsed = std::from_chars(tick.data(), tick.data() + tick.size(), at.Tick);
			const bool digitsOnly = !tick.empty() && std::ranges::all_of(tick, [](char character)
			{
				return character >= '0' && character <= '9';
			});
			if (colon == std::string_view::npos || !digitsOnly || parsed.ec != std::errc() || parsed.ptr != tick.data() + tick.size())
			{
				return MakeError(ErrorCode::InvalidArgument, "option '{}' needs '<tick>:<path>' with a decimal tick, such as \"60:Shot.png\"; got '{}'",
					Utils::ScreenshotAtOption, *screenshot);
			}
			ENGINE_TRY_ASSIGN(at.Path, Utils::ReadPathValue(Utils::ScreenshotAtOption, screenshot->substr(colon + 1)));
			options.Screenshot = std::move(at);
		}

		options.Automation = commandLine.Has(Utils::AutomationOption);
		if (commandLine.GetValue(Utils::AutomationOption).has_value())
		{
			ENGINE_TRY_ASSIGN(const std::optional<uint64_t> port, commandLine.GetUnsigned(Utils::AutomationOption, std::numeric_limits<uint16_t>::max()));
			if (!port.has_value() || *port == 0)
				return MakeError(ErrorCode::InvalidArgument, "option '{}' takes a port from 1 to 65535 (without one, the OS assigns it)", Utils::AutomationOption);
			options.AutomationPort = static_cast<uint16_t>(*port);
		}

		options.StartPaused = commandLine.Has(Utils::PausedOption);
		if (options.StartPaused && !options.Automation)
		{
			return MakeError(ErrorCode::InvalidArgument, "option '{}' needs '{}': only play.step and play.resume advance a paused game",
				Utils::PausedOption, Utils::AutomationOption);
		}
#endif
		if (options.FeatureTest && (!options.Replay.empty() || options.Automation || options.Screenshot))
			return MakeError(ErrorCode::InvalidArgument, "--feature-test owns the run and cannot be combined with --replay, --automation or --screenshot-at");
		if (!options.Replay.empty() && (options.Automation || options.Screenshot || !options.Locale.empty()))
			return MakeError(ErrorCode::InvalidArgument, "--replay owns the run and cannot be combined with --automation, --screenshot-at or --locale (a replay starts in its header's locale)");
		return options;
	}

	RuntimeApp::RuntimeApp(ApplicationSpecification specification, RuntimeOptions options, GameManifest manifest)
		: Application(std::move(specification)), m_State(CreateScope<State>(*this))
	{
		m_State->Options = std::move(options);
		m_State->Manifest = std::move(manifest);
		ScriptGameVersion& game = m_State->GameVersion;
		game.SetVersion(m_State->Manifest.GameVersion);
		game.Label = m_State->Manifest.Label;
		game.Development = false;
		game.EngineVersion = m_State->Manifest.EngineVersion;
		game.Build = FormatBuildId(GetBuildId());
	}

	// OnShutdown released the manager and the session while the engine context existed.
	RuntimeApp::~RuntimeApp() = default;

	Status RuntimeApp::OnInitialize()
	{
		// M28 (decision 3): the startup read's problem, now that the game's log exists (the Dist game's included).
		if (!m_State->Options.DisplaySettingsProblem.empty())
			ENGINE_WARN("{}", m_State->Options.DisplaySettingsProblem);
#if !defined(ENGINE_DIST)
		// The overlay's ImGui never changes the OS cursor, so the game's cursor mode holds as in Dist, which has no ImGui. The
		// line says so once per windowed run; the F1 test (RuntimeAppTests) checks that the Runtime configured its context.
		if (GetImGuiLayer() != nullptr)
		{
			ConfigureStatsOverlayContext();
			ENGINE_INFO("Runtime: stats overlay ready (F1); its ImGui context leaves the OS cursor to the game");
		}
#endif
		const Status initialized = InitializeGame();
		// Run calls OnShutdown only after a successful OnInitialize and destroys the context next, so what was built (the
		// server, the GPU objects, the session, the asset manager) goes now, in OnShutdown's order.
		if (!initialized)
			OnShutdown();
		m_State->Running = initialized.has_value();
		return initialized;
	}

	Status RuntimeApp::InitializeGame()
	{
		EngineContext& context = GetContext();
		State& state = *m_State;
		const GameManifest& manifest = state.Manifest;
		const std::filesystem::path directory = state.Options.ManifestPath.parent_path();
		// The build that runs, and the one that exported the game (Docs/Decisions/0030-m19-contract.md decision 13; a version
		// 1 manifest of an export before M19 names none).
		ENGINE_INFO("Runtime: build {}; '{}' was exported by build {}", FormatBuildId(GetBuildId()), manifest.Name,
			manifest.Build.empty() ? std::string("(not recorded)") : manifest.Build);

		// The paks must be the ones the manifest was exported with (§14.1); the engine context opened Engine.pak already.
		for (const GameManifestPak& pak : manifest.Paks)
			ENGINE_TRY(Utils::VerifyPakHash(directory, pak));
		const Ref<const PakReader>& enginePak = context.GetEnginePak();
		if (enginePak == nullptr)
			return MakeError(ErrorCode::InvalidState, "the engine context has no Engine.pak (ApplicationSpecification::EnginePak)");
		ENGINE_TRY_ASSIGN(state.GamePak, PakReader::Open(directory / FileSystem::PathFromUtf8(manifest.Paks[1].Path)));
		ENGINE_TRY_ASSIGN(Scope<PakMount> projectFiles, PakMount::Create(state.GamePak));
		ENGINE_TRY(context.GetVfs().Mount("project", std::move(projectFiles)));

		// The asset manager over both paks, injected into the context (§3 rule 4).
		m_Loaders = CreateScope<AssetLoaderRegistry>();
		RegisterBuiltinLoaders(*m_Loaders);
		m_Assets = CreateScope<RuntimeAssetManager>(RuntimeAssetManagerSpecification{
			.Jobs = &context.GetJobSystem(),
			.MainThread = &context.GetMainThreadQueue(),
			.Registry = &context.GetTypeRegistry(),
			.Loaders = m_Loaders.get(),
		});
		ENGINE_TRY(m_Assets->AddPak(enginePak));
		ENGINE_TRY(m_Assets->AddPak(state.GamePak));
		context.SetAssetManager(m_Assets.get());

		// The project's settings ride in Game.pak; the manifest's Simulation set up the loop, so both must agree.
		ENGINE_TRY_ASSIGN(ProjectSettings project, Utils::ReadProjectSettings(*state.GamePak, context.GetTypeRegistry()));
		if (!Utils::IsSameSimulation(project.Simulation, manifest.Simulation))
		{
			return std::unexpected(Error(ErrorCode::Validation, std::format("the Simulation settings of {} differ from those in '{}'", GameManifest::FileName, state.GamePak->GetName()))
					.WithHint("export the game again"));
		}

		state.Project = std::move(project);
		// Strict scene and prefab loading need every cooked script's field schema, including assets reached later
		// through Scene.Load or Instantiate. Pin one immutable snapshot for the entire exported run.
		std::map<AssetHandle, AssetRef<ScriptData>> scripts;
		for (const auto& pak : { enginePak, state.GamePak })
			for (const auto& entry : pak->GetEntries())
				if (entry.Type == "Script")
				{
					ENGINE_TRY_ASSIGN(auto asset, m_Assets->Load(entry.Handle));
					auto script = AssetCast<ScriptData>(asset);
					if (!script)
						return MakeError(ErrorCode::Validation, "pak Script '{}' decoded with the wrong type", entry.Path);
					scripts.emplace(entry.Handle, std::move(script));
				}
		ENGINE_TRY_ASSIGN(state.Schemas, ScriptFieldSchemaSource::Create(std::move(scripts)));
		// M19 (Docs/Decisions/0030-m19-contract.md decision 30): the game's native module, statically linked by its export.
		if (const NativeModuleEntryPoint linked = GetLinkedNativeModule(); linked.Register != nullptr)
		{
			ENGINE_TRY_ASSIGN(state.Native, WithContext(BuildNativeModuleTypes(linked, nullptr), std::format("while registering the native module of '{}'", manifest.Name)));
			ENGINE_INFO("Runtime: native module with {} component type(s), {} resource type(s) and {} system(s)", state.Native->GetComponents().size(),
				state.Native->GetResources().size(), state.Native->GetSystems().size());
		}
		const auto [viewWidth, viewHeight] = Utils::GetViewSize(*context.GetWindow());
		state.ViewWidth = viewWidth;
		state.ViewHeight = viewHeight;
		if (!state.Options.FeatureTest && state.Options.Replay.empty())
		{
			PlayStartOptions start;
			start.Paused = state.Options.StartPaused;
			// M38 (decision 8): --locale starts the game in its locale.
			if (!state.Options.Locale.empty())
				start.Locale = state.Options.Locale;
			ENGINE_TRY_ASSIGN(state.Session, state.PrepareSession(manifest.StartScene, state.Project, start));
			state.BeginSessionTiming();
			ENGINE_INFO("Runtime: '{}' started with scene '{}' ({} entities, seed {}, locale '{}'){}", manifest.Name, m_Assets->GetReferencePath(manifest.StartScene),
				state.Session->GetScene().GetEntityCount(), state.Session->GetSeed(), state.Session->GetLocale(), state.Options.StartPaused ? ", paused at tick 0" : "");
		}

		if (context.GetGraphicsDevice() != nullptr)
			ENGINE_TRY(CreateRenderers());
		if (state.Options.FeatureTest)
		{
			const Status begun = [&state, &context]() -> Status
			{
				// The script API baseline immediately before Begin, whose suite collection counts (ADR 0022 decision 4).
				ENGINE_TRY_ASSIGN(state.CoverageStart, context.GetScriptApiRegistry().GetCoverage(RuntimeScriptMode));
				return state.Runner.Begin(state, { .Mode = RuntimeTestMode, .Filter = state.Options.Filter, .Locale = state.Options.Locale });
			}();
			if (!begun)
			{
				// The reports describe this run whatever its outcome (ADR 0022 decision 7): a run that cannot begin (a missing
				// suite script, a suite that fails to collect) writes a failed run naming the error, so a report of an earlier
				// run never survives at the fixed paths M15's export stage reads.
				const Status written = state.WriteTestReports(MakeFailedTestRunResult(RuntimeTestMode, begun.error().ToString()));
				if (!written)
					ENGINE_ERROR("Cannot write feature test results: {}", written.error());
				return std::unexpected(begun.error());
			}
		}
		else if (!state.Options.Replay.empty())
		{
			ENGINE_TRY_ASSIGN(auto replay, state.LoadReplay(state.Options.Replay));
			ENGINE_TRY_ASSIGN(state.Session, state.CreateReplaySession(replay->Header, RuntimeTestMode));
			state.SessionViewFixed = true;
			state.BeginSessionTiming();
			state.ReplayInputSerial = state.Session->GetSerial();
			ENGINE_TRY(state.Player.Begin(std::move(replay), *state.Session, { .Verify = state.Options.VerifyReplay, .StrictHash = state.Options.VerifyReplay }));
		}

#if !defined(ENGINE_DIST)
		if (state.Options.Automation)
		{
			RuntimeAutomationServerSpecification server;
			server.Listen = true;
			server.Port = state.Options.AutomationPort;
			server.GameName = manifest.Name;
			server.GameVersion = manifest.GameVersion; // M71 (decision 3I): session.info's project
			server.GameLabel = manifest.Label;
			server.Headless = GetSpecification().Window == WindowMode::Headless;
			server.RendererName = std::string(RendererModeToCommandLine(GetSpecification().Renderer));
			server.SessionsDirectory = GetProcessContext().GetUserDataPaths().Root / "Automation" / "Sessions";
			server.Assets = m_Assets.get();
			server.Audio = context.GetAudioEngine(); // M12: audio.stats
			server.ScriptErrors = &state.Errors;
			server.DescribeReplayHeader = [this]()
			{
				return m_State->DescribeReplayHeader(*m_State->Session);
			};
			server.LoadReplay = [this](std::string_view path)
			{
				return m_State->LoadReplay(path);
			};
			server.ValidateReplayOutput = [this](std::string_view path)
			{
				return m_State->ValidateReplayOutput(path);
			};
			server.WriteReplay = [this](std::string_view path, const ReplayDocument& document)
			{
				return m_State->WriteReplay(path, document);
			};
			server.ReleaseReplayInput = [this](uint64_t serial)
			{
				m_State->ReleaseReplayInput(serial);
			};
			server.StartRecordingSession = [this](const PlayStartOptions& options, bool restart) -> Result<PlaySession*>
			{
				if (m_State->Session && !restart)
					return MakeError(ErrorCode::InvalidState, "recording needs restart:true");
				ENGINE_TRY_ASSIGN(auto header, m_State->DescribeReplayHeader(*m_State->Session));
				// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 3): input.record's locale, else the launch locale
				// (--locale), else the project's.
				PlayStartOptions recording = options;
				if (!recording.Locale.has_value() && !m_State->Options.Locale.empty())
					recording.Locale = m_State->Options.Locale;
				if (!options.ScenePath.empty())
				{
					ENGINE_TRY_ASSIGN(auto path, ProjectAssetPath(options.ScenePath));
					const auto handle = m_Assets->Resolve(path.GetPath());
					if (!handle)
						return MakeError(ErrorCode::NotFound, "recording scene '{}' is missing", options.ScenePath);
					header.Scene.Handle = *handle;
				}
				return m_State->Restart(header, recording, false);
			};
			server.RestartForReplay = [this](const ReplayHeader& header) -> Result<PlaySession*>
			{
				PlayStartOptions options;
				options.Seed = header.Seed;
				options.Parameters = header.Parameters;
				options.SaveData = header.SaveData.IsNull() ? VariantValue(Json::object()) : header.SaveData;
				options.Lockstep = true;
				options.Paused = true;
				// M38 (decision 5): the header's start locale, or the project's for a header without one.
				options.Locale = header.Locale.value_or(m_State->Project.Localization.Locale);
				// M71 (decision 3G): the header's game version, or the Runtime's for a header without one.
				options.GameVersion = header.Game;
				return m_State->Restart(header, options, true);
			};
			server.ScenePath = m_Assets->GetReferencePath(manifest.StartScene);
			// The server is released before this application's renderers and context. It calls this on the main thread
			// at the safe point; getters copy observations without advancing the game or polling the GPU.
			server.ReadHostStatistics = [this]()
			{
				StatsGetResult result;
				const FrameLoopStatistics frame = GetFrameStatistics();
				result.Fps = ToStatsTelemetry(frame.Fps);
				result.CpuMilliseconds = ToStatsTelemetry(frame.CpuMilliseconds);
				// Dropped in this session only: a recording or replay restart starts a new count.
				const bool timed = m_State->Session != nullptr && m_State->TimingSession == m_State->Session->GetSerial();
				result.DroppedSeconds = ToStatsTelemetry(timed ? std::max(0.0, frame.DroppedSeconds - m_State->TimingDroppedBase) : 0.0);
				if (const GraphicsDevice* device = GetContext().GetGraphicsDevice())
				{
					result.MemoryAllocationCount = device->GetMemoryAllocationCount();
					result.MaxMemoryAllocationCount = device->GetInfo().MaxMemoryAllocationCount;
					// M18 (decision 31): the device losses this run recovered from; 0 with renderer none.
					result.DeviceLosses = device->GetRecoveryCount();
				}
				result.Views.push_back(MakeStatsViewSummary("game", m_State->Renderer != nullptr ? m_State->Renderer->GetRenderStats() : RenderStats{}));
				// M65 (decision 3H): the GPU prefetch and the released assets' mirrors.
				if (m_State->GpuCache != nullptr)
				{
					const GpuResourceCacheStats cache = m_State->GpuCache->GetStats();
					result.SubSceneStreaming.PrefetchQueued = ToAutomationCounter(cache.PrefetchQueued);
					result.SubSceneStreaming.PrefetchUploadedBytes = ToStatsTelemetry(static_cast<double>(cache.PrefetchUploadedBytes));
					result.SubSceneStreaming.LateUploads = ToAutomationCounter(cache.LateUploads);
				}
				result.SubSceneStreaming.ReleasedMirrors = ToAutomationCounter(m_State->ReleasedMirrors);
				return result;
			};
			if (state.Capture != nullptr)
			{
				// The capture and the asset manager belong to this application, which outlives the server (OnShutdown releases
				// the server first). §8.13: screenshots render after the asset manager has published every load requested so far.
				ViewportCapture* capture = state.Capture.get();
				RuntimeAssetManager* assets = m_Assets.get();
				server.View = [capture, assets](const RenderSnapshot& snapshot, const ViewportScreenshotRequest& request)
				{
					assets->WaitIdle();
					return capture->Capture(request, snapshot);
				};
				server.SystemErrors = MakeVulkanSystemErrorHandler(context);
			}
			ENGINE_TRY_ASSIGN(state.Server,
				RuntimeAutomationServer::Create(context.GetTypeRegistry(), context.GetEventLog(), context.GetVfs(), *state.Session, server));
		}
#endif
		return {};
	}

	Status RuntimeApp::CreateRenderers()
	{
		EngineContext& context = GetContext();
		State& state = *m_State;
		GraphicsDevice& device = *context.GetGraphicsDevice();
		// Every pipeline is created here, once (§8.12): the scene renderer's set, shared by the game view and the screenshot
		// capture. The blit pass waits for the frame target's format (OnRender).
		state.GpuCache = CreateScope<GpuResourceCache>(device, *m_Assets);
		ENGINE_TRY_ASSIGN(state.Pipelines,
			Utils::CheckStartupCreation(SceneRendererPipelines::Create(device, *context.GetPipelineFactory()), device, "the scene renderer's pipelines"));
		ENGINE_TRY_ASSIGN(state.Renderer,
			Utils::CheckStartupCreation(SceneRenderer::Create(device, *state.Pipelines, *state.GpuCache, *m_Assets, { .Width = state.ViewWidth, .Height = state.ViewHeight }),
				device, "the game view's renderer"));
		ENGINE_TRY_ASSIGN(state.Capture,
			Utils::CheckStartupCreation(ViewportCapture::CreateForScenes(device, *state.Pipelines, *state.GpuCache, *m_Assets), device, "the screenshot capture"));
		// After the objects it records with: released before them, and its blit created again by the next rendered frame.
		state.Recreation = device.GetRecreation().Register({
			.Name = "RuntimeApp",
			.Release = [&state]()
		{
			state.Blit.reset();
			state.BlitFormat = nvrhi::Format::UNKNOWN;
			state.PendingRenderFrame.reset();
		},
			.Recreate = {},
		});
		state.Mirrors.NoteSceneChange();
		return {};
	}

	void RuntimeApp::OnShutdown()
	{
		State& state = *m_State;
		if (state.Running && state.Options.Screenshot.has_value() && !state.ScreenshotWritten)
		{
			ENGINE_ERROR("The run ended at tick {} before --screenshot-at {} wrote '{}'", state.Session->GetTick(), state.Options.Screenshot->Tick,
				FileSystem::PathToUtf8(state.Options.Screenshot->Path));
		}

		// The server first (its pending operations are cancelled against the live session), then the GPU objects, the
		// session, the GPU cache, and the asset manager the others use, while the context still exists.
#if !defined(ENGINE_DIST)
		state.Server.reset();
#endif
		state.Runner.Cancel();
		state.Player.Cancel();
		// The registration goes with the objects it covers, before the device (GpuRecreationRegistration).
		state.Recreation.Reset();
		state.Capture.reset();
		state.Blit.reset();
		state.Renderer.reset();
		state.PendingRenderFrame.reset();
		state.Pipelines.reset();
		state.Session.reset();
		state.Schemas.reset();
		state.Native.reset();
		state.GpuCache.reset();
		EngineContext& context = GetContext();
		if (context.GetAssetManager() == m_Assets.get())
			context.SetAssetManager(nullptr);
		// The manager finishes its loads on the context's job system and main-thread queue, so it goes before them.
		m_Assets.reset();
		m_Loaders.reset();
		state.GamePak.reset();
	}

	void RuntimeApp::OnEvent(Event& event)
	{
#if !defined(ENGINE_DIST)
		// F1 toggles the stats overlay of a windowed run (only it has ImGui, CreateRuntimeApp) and is never consumed: the game
		// receives it below like every other key, so Release and Dist games see identical input (§14.4; Docs/Decisions/
		// 0024-m15-contract.md decision 17).
		if (const auto* key = std::get_if<KeyEvent>(&event); key != nullptr && GetImGuiLayer() != nullptr)
		{
			const bool visible = m_State->Overlay.IsVisible();
			if (key->Action != ButtonAction::Released)
			{
				m_State->Overlay.OnKeyPressed(key->KeyCode, key->Action == ButtonAction::Repeated);
				if (m_State->Overlay.IsVisible() != visible)
					ENGINE_INFO("Runtime: stats overlay {} (F1)", m_State->Overlay.IsVisible() ? "shown" : "hidden");
			}
			else if (key->KeyCode == Key::F1)
			{
				// A release toggles nothing. The line marks the point where the game's input queue receives it, below, so a
				// test that waits for it knows the next tick sees F1 up (the presses' lines serve the same purpose).
				ENGINE_INFO("Runtime: F1 released (stats overlay {})", visible ? "shown" : "hidden");
			}
		}
#endif
		// Every game input goes through the session's tick-stamped queue: real devices reach the next tick (§13.6).
		if (m_State->Session == nullptr || m_State->Options.FeatureTest || m_State->ReplayInputSerial != 0)
			return;
		// Cursor positions arrive in window coordinates; the game reads view coordinates (PlaySession.h). The window shows the
		// game image at the framebuffer's size: live play's view is that image, and a deterministic session's fixed view (a
		// recording its owner resumed) is reached through both output mappings of the session's output settings
		// (MapRuntimeCursorToView).
		if (const auto* move = std::get_if<MouseMoveEvent>(&event))
		{
			const Window& window = *GetContext().GetWindow();
			const auto [viewWidth, viewHeight] = Utils::GetViewSize(window);
			const std::optional<glm::uvec2> fixedView = m_State->SessionViewFixed ? std::optional<glm::uvec2>(m_State->Session->GetViewSize()) : std::nullopt;
			const std::optional<glm::vec2> position = MapRuntimeCursorToView(move->Position,
				glm::vec2(static_cast<float>(window.GetWidth()), static_cast<float>(window.GetHeight())), glm::uvec2(viewWidth, viewHeight), fixedView,
				m_State->Session->GetLastExtraction().Output);
			if (position)
				m_State->Session->GetInput().QueueDeviceEvent(MouseMoveEvent{ .Position = *position });
			return;
		}
		m_State->Session->GetInput().QueueDeviceEvent(event);
	}

	void RuntimeApp::OnSafePoint()
	{
		State& state = *m_State;
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3G): the active session's release queue, rendering or not (a
		// headless run and a feature test run included), after the previous frame's renders executed and before the mirrors'
		// collection; then the released assets' mirrors. M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision
		// 3A): with those of what the sessions' ends released since (a test run's sessions end in the runner's Advance, below).
		PlaySession* session = state.ActiveSession();
		const uint32_t released = (session != nullptr ? session->ReleaseStreamedAssets() : 0) + state.SubSceneOwners.TakeEndReleases();
		if (released > 0 && state.GpuCache != nullptr)
			state.ReleasedMirrors += state.GpuCache->CollectReleased();
		// M8 stale mirrors (SceneRenderer.h, "Stale mirrors"; Docs/Decisions/0013-m8-decisions.md decision 7): the previous
		// frame's renders were executed, so the mirrors of replaced asset versions are released; after the first frame the
		// start scene rendered, also everything that frame did not use (StaleMirrorSchedule).
		if (state.GpuCache != nullptr && state.Pipelines != nullptr)
		{
			const bool releaseUnused = state.Mirrors.TakeReleaseUnused();
			state.GpuCache->CollectStale(releaseUnused);
			state.Pipelines->CollectStale(*m_Assets, releaseUnused);
		}
#if !defined(ENGINE_DIST)
		if (state.Server != nullptr)
		{
			state.Server->Pump();
			if (const std::optional<int> exitCode = state.Server->GetShutdownRequest())
				RequestExit(*exitCode);
		}
#endif
		if (state.Options.FeatureTest)
		{
			SetFrameThrottleSuspended(true);
			if (!state.TestsComplete)
			{
				const auto advanced = state.Runner.Advance();
				if (!advanced || *advanced)
				{
					state.TestsComplete = true;
					if (!advanced)
						ENGINE_ERROR("Feature test run failed: {}", advanced.error());
					const auto written = state.WriteTestResults();
					if (!written)
						ENGINE_ERROR("Cannot write feature test results: {}", written.error());
					const auto result = state.Runner.GetResult();
					RequestExit(advanced && written && result && result->Passed ? ExitCode::Success : ExitCode::Failed);
				}
			}
			return;
		}
		if (!state.Options.Replay.empty())
		{
			SetFrameThrottleSuspended(true);
			if (!state.ReplayComplete)
			{
				const auto advanced = state.Player.Advance(*state.Session, state);
				if (!advanced || *advanced)
				{
					state.ReplayComplete = true;
					state.ReleaseReplayInput(state.Session->GetSerial());
					if (!advanced)
					{
						ENGINE_ERROR("Replay failed: {}", advanced.error());
						RequestExit(ExitCode::Failed);
					}
					else
					{
						const auto result = state.Player.GetResult();
						if (auto* scripts = state.Session->GetScripts())
							scripts->Stop();
						const bool passed = result && result->Passed && state.Session->GetScriptErrors().GetCursor() == 0;
						if (passed)
							ENGINE_INFO("Replay passed at tick {} with state hash {} ({} checkpoint(s) compared)", result->FinalTick, result->StateHash, result->CheckpointsChecked);
						else if (result && result->CheckpointFailed)
							ENGINE_ERROR("Replay verification failed at checkpoint tick {}: expected {}, observed {}", result->FinalTick, result->ExpectedStateHash, result->StateHash);
						else if (result && !result->StopReason.empty())
							ENGINE_ERROR("Replay failed: {}", result->StopReason);
						else if (result)
							ENGINE_ERROR("Replay verification failed at tick {}: expected {}, observed {}", result->FinalTick, result->ExpectedStateHash, result->StateHash);
						else
							ENGINE_ERROR("Replay result unavailable: {}", result.error());
						RequestExit(passed ? ExitCode::Success : ExitCode::Failed);
					}
				}
			}
			return;
		}
		// The session's time scale and the unthrottled frames of a running play.step reach the loop here, after the requests
		// that changed them (§4.2, §13.6).
		if (state.Session != nullptr)
		{
			if (const auto quit = state.Session->GetQuitRequest())
				RequestExit(*quit);
			FrameLoopConfig config;
			config.FixedHz = state.Session->GetProjectSettings().Simulation.FixedHz;
			config.MaxStepsPerFrame = state.Session->GetProjectSettings().Simulation.MaxStepsPerFrame;
			SetFrameLoopConfig(config);
			SetFrameTimeScale(state.Session->GetTimeScale());
			SetFrameThrottleSuspended(state.Session->IsStepping());
		}
	}

	void RuntimeApp::OnFixedStep(const SimStep& /*step*/)
	{
		// A running session advances one tick per loop step (§4.2 step 5); a paused one, or one a client steps in lockstep,
		// does not. The session counts its own ticks.
		if (m_State->Session != nullptr && !m_State->Options.FeatureTest && m_State->Options.Replay.empty())
			m_State->Session->AdvanceLoopStep();
	}

	bool RuntimeApp::EndsFixedSteps() const
	{
		// ADR 0038 decision 15: a scene transition the session's tick requested ends the frame's steps.
		return m_State->Session != nullptr && !m_State->Options.FeatureTest && m_State->Options.Replay.empty() && m_State->Session->EndsFrameSteps();
	}

	void RuntimeApp::OnUpdate(const FrameTime& frame)
	{
		State& state = *m_State;
		state.UnrenderedSeconds += frame.UnscaledDeltaTime;
		if (state.Options.FeatureTest || !state.Options.Replay.empty())
		{
			if (const auto max = GetSpecification().MaxFrames; max && frame.FrameIndex + 1 == *max && !state.TestsComplete && !state.ReplayComplete)
			{
				if (state.Options.FeatureTest)
				{
					state.Runner.Cancel();
					const auto written = state.WriteTestResults();
					if (!written)
						ENGINE_ERROR("Cannot write cancelled test results: {}", written.error());
				}
				ENGINE_ERROR("--frames ended the run before {} completed", state.Options.FeatureTest ? "feature tests" : "replay");
				RequestExit(ExitCode::Failed);
			}
			return;
		}
		if (state.Session == nullptr)
			return;

		// Live play's view follows the window's framebuffer; a minimized window keeps the last size, and a deterministic
		// session (a recording or a replay the automation subset started) keeps its fixed view.
		const Window& window = *GetContext().GetWindow();
		if (!window.IsMinimized())
		{
			const auto [width, height] = Utils::GetViewSize(window);
			if (width != state.ViewWidth || height != state.ViewHeight)
			{
				if (!state.SessionViewFixed)
					state.Session->SetViewSize(width, height);
				state.ViewWidth = width;
				state.ViewHeight = height;
			}
		}
		state.Session->AdvanceLoopFrame(frame);
		if (const auto quit = state.Session->GetQuitRequest())
			RequestExit(*quit);

		if (!state.Options.Screenshot.has_value() || state.ScreenshotWritten)
			return;
		if (state.Session->GetTick() >= state.Options.Screenshot->Tick)
		{
			if (!WriteScreenshot())
				RequestExit(ExitCode::Failed);
			return;
		}
		const std::optional<uint64_t> maxFrames = GetSpecification().MaxFrames;
		if (maxFrames.has_value() && frame.FrameIndex + 1 == *maxFrames)
		{
			ENGINE_ERROR("--frames {} ends the run at tick {}, before --screenshot-at {}", *maxFrames, state.Session->GetTick(),
				state.Options.Screenshot->Tick);
			state.ScreenshotWritten = true; // reported here, not again at shutdown
			RequestExit(ExitCode::Failed);
		}
	}

	void RuntimeApp::OnRender(RenderContext& context)
	{
		State& state = *m_State;
		PlaySession* session = state.ActiveSession();
		if (state.Renderer == nullptr || session == nullptr || context.Width == 0 || context.Height == 0)
			return;
		if (state.RenderedSerial != session->GetSerial() || state.RenderedGeneration != session->GetSceneGeneration())
		{
			state.RenderedSerial = session->GetSerial();
			state.RenderedGeneration = session->GetSceneGeneration();
			state.Mirrors.NoteSceneChange();
			state.ViewHistory.Reset();
		}
		GpuProfileScope scope(*context.Profiler, *context.CommandList, "GameView");

		// M18 (C18.4, decision 44): a new size after startup is a request. When it runs out of memory after the renderer's
		// trim and retry, the view goes on at its previous size, which the blit scales to the frame, with one Warn line, and
		// the size is asked for again only once the frame's size changes; never FatalError(OutOfMemory). On a device lost
		// during the frame a failure is the loss (decision 28): the view renders nothing, and the frame boundary recovers the
		// device.
		if (context.Width != state.FailedViewWidth || context.Height != state.FailedViewHeight)
		{
			const Status resized = state.Renderer->Resize(context.Width, context.Height);
			if (!resized.has_value() && context.Device->IsLost())
				return;
			if (!resized.has_value())
			{
				if (resized.error().GetCode() != ErrorCode::OutOfMemory)
				{
					if (!state.RenderFailing)
						ENGINE_ERROR("Cannot resize the game view: {}", resized.error().ToString());
					state.RenderFailing = true;
					return;
				}
				ENGINE_WARN("The game view stays at {}x{}: its {}x{} targets could not be created: {}", state.Renderer->GetWidth(),
					state.Renderer->GetHeight(), context.Width, context.Height, resized.error().ToString());
				state.FailedViewWidth = context.Width;
				state.FailedViewHeight = context.Height;
			}
			else
			{
				state.FailedViewWidth = 0;
				state.FailedViewHeight = 0;
			}
		}

		// The blit's pipeline is made for the frame target's format, which the first rendered frame tells (the swapchain's
		// surface format); a swapchain recreated with another format gets a new one. Creating it is startup work: a Gpu error
		// is fatal (CheckStartupCreation).
		const nvrhi::FramebufferInfo& target = context.Framebuffer->getFramebufferInfo();
		const nvrhi::Format format = target.colorFormats.empty() ? nvrhi::Format::UNKNOWN : target.colorFormats.front();
		if (state.Blit == nullptr || format != state.BlitFormat)
		{
			state.Blit.reset();
			Result<Scope<BlitPass>> blit = Utils::CheckStartupCreation(BlitPass::Create(*context.Device, *GetContext().GetPipelineFactory(), target),
				*context.Device, "the game view's blit");
			if (!blit.has_value())
			{
				if (context.Device->IsLost())
					return;
				if (!state.RenderFailing)
					ENGINE_ERROR("Cannot render the game view: {}", blit.error().ToString());
				state.RenderFailing = true;
				return;
			}
			state.Blit = std::move(*blit);
			state.BlitFormat = format;
		}

		// M65 (decision 3F): the islands' prefetch, up to its budget, before the render's own uploads (a render's Prepare stage's
		// place: between recordings, holding no mirror reference).
		state.GpuCache->QueuePrefetch(session->TakeStreamingPrefetch());
		static_cast<void>(state.GpuCache->UploadPrefetched());
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3E): the frame's static preparation budget, which
		// the game view and its texture views' children share.
		state.GpuCache->BeginStaticPreparationFrame();

		// The session's last snapshot (its frame phase extracted it at the view size), rendered at the frame's size. A render
		// error names a draw it skipped (a non-finite matrix); the rest of the view rendered and is shown.
		// Render frame identities differ from simulation ticks and completed loop-frame counts, especially while paused
		// or minimized. Keep the session's snapshot unchanged, and pair this copy with the actual submission below.
		ENGINE_ASSERT(!state.PendingRenderFrame.has_value(), "the previous game view has not been submitted");
		RenderSnapshot snapshot = session->GetLastExtraction();
		snapshot.FrameIndex = context.FrameIndex;
		snapshot.SceneRevision = session->GetScene().GetRevision();
		state.ViewHistory.Apply(snapshot, static_cast<float>(state.UnrenderedSeconds));
		state.UnrenderedSeconds = 0.0;
		state.PendingRenderFrame = context.FrameIndex;
		const Status rendered = state.Renderer->Render(*context.CommandList, snapshot);
		state.Mirrors.NoteRendered();
		const Status blitted = state.Blit->Record(*context.CommandList, *state.Renderer->GetFinalTexture(), *context.Framebuffer);
		// On a device lost during the frame a failure is the loss, which the frame boundary recovers (decision 28). M18
		// (C18.4, decision 44): a lazily created target or binding set (the render's or the blit's) that the device has no
		// memory for fails this frame alone: the device trims after the frame's submission, and the next frame renders again.
		// A failure is logged once per run of failing frames, out-of-memory as a warning, never FatalError(OutOfMemory).
		if (context.Device->IsLost())
			return;
		const Status& drawn = blitted.has_value() ? rendered : blitted;
		const bool outOfMemory = !drawn.has_value() && IsGpuOutOfMemory(drawn.error(), *context.Device);
		if (outOfMemory || (!blitted.has_value() && !rendered.has_value() && IsGpuOutOfMemory(rendered.error(), *context.Device)))
			state.TrimAfterSubmission = true;
		if (!drawn.has_value() && !state.RenderFailing)
		{
			if (outOfMemory)
				ENGINE_WARN("The game view ran out of GPU memory; the device trims what it can rebuild after the frame: {}", drawn.error().ToString());
			else
				ENGINE_ERROR("Cannot render the game view: {}", drawn.error().ToString());
		}
		state.RenderFailing = !drawn.has_value();
	}

#if !defined(ENGINE_DIST)
	void RuntimeApp::OnImGuiRender()
	{
		State& state = *m_State;
		if (!state.Overlay.IsVisible())
			return;
		StatsOverlayData data;
		const FrameLoopStatistics frame = GetFrameStatistics();
		data.FrameMilliseconds = frame.CpuMilliseconds;
		data.FramesPerSecond = frame.Fps;
		if (const PlaySession* session = state.ActiveSession())
		{
			data.Tick = session->GetTick();
			data.Entities = static_cast<uint32_t>(session->GetScene().GetEntityCount());
			data.Bodies = CountSessionBodies(*session); // both physics worlds (M21's milestone review)
			if (const ScriptEngine* scripts = session->GetScripts())
				data.ScriptHeapBytes = scripts->GetMemoryState().UsedBytes;
		}
		if (const AudioEngine* audio = GetContext().GetAudioEngine())
			data.Voices = audio->GetStats().LiveVoices;
		// The game view's last frame: its draws, and its GPU time when the device has completed timings.
		data.GpuMilliseconds = -1.0;
		if (state.Renderer != nullptr)
		{
			const RenderStats stats = state.Renderer->GetRenderStats();
			for (const RenderPassStats& pass : stats.Passes)
			{
				data.DrawCalls += pass.DrawCalls;
				if (pass.GpuAvailable)
					data.GpuMilliseconds = std::max(data.GpuMilliseconds, 0.0) + pass.GpuMilliseconds;
			}
		}
		DrawStatsOverlay(data);
	}
#endif

	void RuntimeApp::OnRenderSubmitted(uint64_t frameIndex, uint64_t submissionId)
	{
		State& state = *m_State;
		if (!state.PendingRenderFrame.has_value())
			return;
		ENGINE_VERIFY(*state.PendingRenderFrame == frameIndex && state.Renderer != nullptr, "game view submission does not match its recorded frame");
		// Partial/error renders can also hold target references and timer queries. The renderer ignores attempts that
		// failed before recording. Captures use their own renderer and notify it directly.
		state.Renderer->OnSubmitted(frameIndex, submissionId);
		state.PendingRenderFrame.reset();
		// M18 (C18.4, decision 44): after the frame's submission, the trim its out-of-memory render or blit asked for (the trim
		// waits for that submission before any owner drops what it can rebuild).
		if (std::exchange(state.TrimAfterSubmission, false))
		{
			if (GraphicsDevice* device = GetContext().GetGraphicsDevice())
				device->TrimUnused();
		}
	}

	bool RuntimeApp::WriteScreenshot()
	{
		State& state = *m_State;
		const RuntimeOptions::ScreenshotAt& screenshot = *state.Options.Screenshot;
		state.ScreenshotWritten = true;
		const std::string path = FileSystem::PathToUtf8(screenshot.Path);
		if (state.Capture == nullptr)
		{
			ENGINE_ERROR("Cannot write the screenshot '{}': the game renders nothing with --renderer none", path);
			return false;
		}

		// The session's view as it is now, at the window's framebuffer size (§8.13: re-rendered, never the presented image,
		// after the asset manager has published every load requested so far).
		m_Assets->WaitIdle();
		const auto [width, height] = Utils::GetViewSize(*GetContext().GetWindow());
		RenderExtractionRequest request;
		request.Camera = RenderCameraSource::Primary;
		request.Width = width;
		request.Height = height;
		const RenderingSettings& quality = state.Session->GetProjectSettings().Rendering;
		request.Quality = { .ShadowMapSize = quality.ShadowMapSize,
			.SsaoHalfResolution = quality.SsaoHalfResolution,
			.MaxShadedLights = quality.MaxShadedLights,
			.SsrHalfResolution = quality.SsrHalfResolution };
		request.SortingLayers = state.Session->GetProjectSettings().SortingLayers.Layers;
		request.RenderLayers = state.Session->GetProjectSettings().RenderLayers.Layers; // M52
		Result<RenderSnapshot> snapshot = state.Session->ExtractView(request);
		Result<Image> image = snapshot.has_value() ? state.Capture->Capture({ .Width = width, .Height = height, .MaxDimension = 0 }, *snapshot)
												   : Result<Image>(std::unexpected(snapshot.error()));
		Status written = image.has_value() ? FileSystem::CreateDirectories(screenshot.Path.parent_path()) : Status(std::unexpected(image.error()));
		if (written.has_value())
			written = WritePng(screenshot.Path, *image);
		if (!written.has_value())
		{
			ENGINE_ERROR("Cannot write the screenshot of tick {} to '{}': {}", state.Session->GetTick(), path, written.error().ToString());
			return false;
		}
		ENGINE_INFO("Screenshot of tick {} ({}x{}) written to '{}'", state.Session->GetTick(), width, height, path);
		return true;
	}

	void RuntimeApp::OnDisplaySettingsApplied(const DisplaySettings& settings)
	{
		// M28 (decision 3): the choice outlives the run; a write that fails is logged and the game plays on.
		if (const Status written = WriteDisplaySettingsFile(GetContext().GetVfs(), settings); !written)
			ENGINE_WARN("The display settings could not be saved in {}: {}", DisplaySettingsPath, written.error().ToString());
	}

	Result<Scope<Application>> CreateRuntimeApp(std::span<const std::string> arguments)
	{
		const std::span<const CommandLineOption> engineOptions = GetEngineCommandLineOptions();
		const std::span<const CommandLineOption> runtimeOptions = GetRuntimeCommandLineOptions();
		std::vector<CommandLineOption> options(engineOptions.begin(), engineOptions.end());
		options.insert(options.end(), runtimeOptions.begin(), runtimeOptions.end());
		ENGINE_TRY_ASSIGN(CommandLine commandLine, CommandLine::Parse(arguments, options));
		if (!commandLine.GetPositional().empty())
		{
			return MakeError(ErrorCode::InvalidArgument, "unexpected argument '{}': the runtime takes no positional arguments",
				commandLine.GetPositional().front());
		}

		ApplicationSpecification specification;
		ENGINE_TRY(ApplyEngineCommandLine(commandLine, specification));
		ENGINE_TRY_ASSIGN(const std::filesystem::path executable, Process::GetCurrentExecutablePath());
		ENGINE_TRY_ASSIGN(RuntimeOptions runtime, ParseRuntimeOptions(commandLine, executable));
		if (runtime.Screenshot.has_value() && specification.Renderer == RendererMode::None)
			return MakeError(ErrorCode::InvalidArgument, "option '--screenshot-at' needs a renderer: it cannot be combined with '--renderer none'");

		// The manifest names the application before anything else exists: logs, crash reports and user:// go to
		// <UserData>/<Name>/ (§4.4, §14.3). Its errors are InitFailed (3).
		Result<GameManifest> manifest = GameManifestSerializer::LoadFromFile(runtime.ManifestPath);
		if (!manifest)
		{
			const bool missing = manifest.error().GetCode() == ErrorCode::NotFound;
			return std::unexpected(std::move(manifest).error().WithHint(missing ? "run the game from its exported folder, next to its Game.json"
																				: "export the game again"));
		}
		if (runtime.FeatureTest && !manifest->Testing)
			return MakeError(ErrorCode::InvalidArgument, "--feature-test requires a testing export (Game.json Testing:true)");
		if (runtime.FeatureTest && manifest->Testing && specification.UserDataRoot.empty())
		{
			// Testing exports keep logs/crashes and user:// beside their package (outside a macOS bundle), including Dist
			// without a CLI override (§14.3, GetTestingUserDataRoot). ProcessContext appends the manifest's game name; an
			// explicit development root always takes precedence.
			std::error_code error;
			specification.UserDataRoot = std::filesystem::absolute(GetTestingUserDataRoot(runtime.ManifestPath), error);
			if (error)
				return MakeError(ErrorCode::Io, "cannot resolve testing user-data directory beside '{}': {}", FileSystem::PathToUtf8(runtime.ManifestPath), error.message());
		}
		if (runtime.FeatureTest || !runtime.Replay.empty())
		{
			auto audio = specification.Audio.value_or(GetDefaultAudioSpecification(specification.Window));
			audio.Decoding = AudioDecoding::Deterministic;
			specification.Audio = audio;
			specification.ThrottleHeadless = false;
		}

		ApplyGameSettings(specification, manifest->Name, manifest->Window, manifest->Simulation);
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3I): the log's start line and crash
		// reports name the game's version and label, "0.3.0 (demo)"; a manifest from before version 3 has none.
		if (!manifest->GameVersion.empty())
			specification.AppVersion = manifest->Label.empty() ? manifest->GameVersion : std::format("{} ({})", manifest->GameVersion, manifest->Label);
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 3): a live windowed run restores the display settings the game
		// chose (user://Display.json) before its window first shows; FeatureTest and replay runs keep the project's window.
		runtime.DisplaySettingsProblem = RestoreStartupDisplaySettings(specification, manifest->Name, runtime.FeatureTest || !runtime.Replay.empty());
#if !defined(ENGINE_DIST)
		// The F1 stats overlay (§14.4; Docs/Decisions/0024-m15-contract.md decision 17) needs Dear ImGui, which a windowed
		// Debug or Release run with a renderer enables, without an ini file; headless runs and every Dist build have none.
		specification.EnableImGui = specification.Window == WindowMode::Windowed && specification.Renderer == RendererMode::Vulkan;
#endif
		specification.EnginePak = runtime.ManifestPath.parent_path() / FileSystem::PathFromUtf8(manifest->Paks[0].Path);
		specification.RegisterTypes = &Utils::RegisterRuntimeTypes;
		return CreateScope<RuntimeApp>(std::move(specification), std::move(runtime), std::move(*manifest));
	}

}
