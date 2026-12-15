#include "EditorPCH.h"
#include "EditorCore/Play/EditorPlayController.h"

#include "EditorCore/EditorContext.h"
#include "EditorCore/Native/NativeModuleHost.h"
#include "EditorCore/Private/OpenScenes.h"
#include "EditorCore/Scripting/EditorScriptService.h"
#include "EditorCore/Viewport/EditorViewportState.h"
#include "Engine/App/EngineContext.h"
#include "Engine/Asset/AssetDiagnostic.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/ScriptData.h"
#include "Engine/Asset/StringTableData.h"
#include "Engine/AssetPipeline/AssetDependencyGraph.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Automation/Methods/PlayMethods.h"
#include "Engine/Automation/Methods/ScreenshotMethods.h"
#include "Engine/Automation/Methods/SharedMethodSupport.h"
#include "Engine/Automation/Protocol/Watchdog.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/BuildId.h"
#include "Engine/Core/EventLog.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Platform/GlfwLibrary.h"
#include "Engine/Platform/Window.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PhotoAlbum.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/ReplayRecorder.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		// The open scenes (tabs) whose scene asset `document`'s SubScenes name, with the asset each was saved as.
		static std::vector<std::pair<AssetHandle, OpenSceneState>> FindOpenIslands(const EditorContext& editor, const Json& document)
		{
			std::vector<std::pair<AssetHandle, OpenSceneState>> open;
			// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G).
			const std::vector<AssetHandle> islands = FindSubSceneAssets(document);
			if (islands.empty())
				return open;
			for (OpenSceneState& tab : ListOpenScenes(editor))
			{
				const AssetRecord* record = tab.Path.has_value() ? editor.GetAssets().GetRegistry().FindBySourcePath(*tab.Path) : nullptr;
				if (record != nullptr && std::ranges::find(islands, record->Metadata.Handle) != islands.end())
					open.emplace_back(record->Metadata.Handle, std::move(tab));
			}
			return open;
		}

		// The editor's mixer baseline: the engine's whole mix (M56: every group's volume, filter and send).
		static AudioMix ReadMixer(AudioEngine& audio)
		{
			return audio.GetMix();
		}

		static void RestoreMixer(AudioEngine& audio, const AudioMix& mix)
		{
			const Status restored = audio.SetMix(mix);
			ENGINE_VERIFY(restored.has_value(), "restoring a previously valid mix must succeed");
		}

		// play.start's "scene" (the path rules of EditorMethodContext::ResolveProjectPath, §13.2 "Paths"): a project-relative
		// path or a project:// path to a .scene file. Errors: InvalidArgument located at /scene.
		static Result<VfsPath> ResolvePlayScenePath(std::string_view path)
		{
			const auto locate = [](std::string message, std::string hint)
			{
				ErrorLocation location;
				location.JsonPointer = "/scene";
				ErrorIssue issue{ .JsonPointer = "/scene", .Message = message, .Hint = hint, .Suggestions = {} };
				return std::unexpected(
					Error(ErrorCode::InvalidArgument, std::move(message)).WithHint(std::move(hint)).WithLocation(std::move(location)).WithIssue(std::move(issue)));
			};
			constexpr std::string_view SchemeSeparator = "://";
			Result<VfsPath> parsed = path.find(SchemeSeparator) != std::string_view::npos ? VfsPath::Parse(path) : VfsPath::Create("project", path);
			if (!parsed)
			{
				return locate(std::format("'{}' is not a valid project path: {}", path, parsed.error().GetMessageText()),
					"give a project-relative path with '/' separators, such as \"Assets/Scenes/Main.scene\"");
			}
			if (parsed->GetScheme() != "project")
				return locate(std::format("'{}' is outside the project: only project:// paths are accepted", path), "give a project-relative path");
			if (parsed->IsRoot() || parsed->GetExtension() != ".scene")
				return locate(std::format("'{}' does not name a '.scene' file", path), "name a scene such as \"Assets/Scenes/Level2.scene\"");
			return std::move(*parsed);
		}

		// The scene document's Seed, for the session seed; 0 when it has none (the strict load then reports the document).
		static uint32_t ReadSceneSeed(const Json& document)
		{
			const std::optional<JsonReader> seed = JsonReader(document).FindMember("Seed");
			return seed.has_value() ? seed->ReadUInt32().value_or(0u) : 0u;
		}

		// World Tree brief 14 (§12.4): InvalidState naming the first of `errors` (the assets in error that `scene` references),
		// with the count of any others; success for none.
		static Status RefuseAssetErrors(const std::vector<AssetDiagnostic>& errors, std::string_view scene)
		{
			if (errors.empty())
				return {};
			const AssetDiagnostic& first = errors.front();
			std::string message = std::format("{} references the asset '{}' ({}), directly or through other assets, and it is in error: {}: {}", scene,
				first.Path, first.Asset.ToString(), first.Code, first.Message);
			if (errors.size() > 1)
				message += std::format(" (and {} more asset error{} it references)", errors.size() - 1, errors.size() == 2 ? "" : "s");
			return std::unexpected(Error(ErrorCode::InvalidState, std::move(message))
					.WithHint("fix the asset (asset.info lists its diagnostics) or remove the reference: a scene that references no asset in error "
							  "plays"));
		}

		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md, the W50.2 record): the gate of the island `island` that a
		// SubScene of `scene` (the played scene's description) names, read as the session places it: with `openIslands` (Play,
		// Simulate and play.start) the open tab holding its file, with its unsaved edits, when there is one; else its asset,
		// loaded (and imported) now. InvalidState when that asset is in error (its load fails) or when the island references an
		// asset in error as the played scene would (FindReferencedAssetErrors); success for a handle that names no scene asset
		// (ASSET_MISSING's, and the session's Failed anchor).
		static Status CheckIslandAssets(EditorContext& editor, AssetHandle island, const IFieldSchemaSource* schemas, std::string_view scene, bool openIslands)
		{
			EditorAssetManager& assets = editor.GetAssets();
			const AssetRecord* record = assets.GetRegistry().Find(island);
			if (record == nullptr || record->Metadata.Kind != AssetMetaKind::Asset || record->Metadata.Type != AssetType::Scene)
				return {};
			const std::string path = assets.GetReferencePath(island);
			const OpenSceneId open = openIslands ? editor.FindOpenScene(record->SourcePath) : NoOpenScene;
			if (const Scene* tab = open != NoOpenScene ? editor.FindScene(open) : nullptr)
			{
				ENGINE_TRY_ASSIGN(const Json document, SceneSerializer::ToJson(*tab));
				return RefuseAssetErrors(assets.FindReferencedAssetErrors(document, schemas), std::format("the open island '{}' of {}", path, scene));
			}
			Result<AssetRef<Asset>> loaded = assets.Load(island);
			if (!loaded)
			{
				return std::unexpected(Error(ErrorCode::InvalidState, std::format("{} places the island '{}' ({}), and it is in error: {}", scene, path, island.ToString(), loaded.error()))
						.WithHint("fix the island scene (asset.info lists its diagnostics) or stop naming it from a SubScene"));
			}
			const AssetRef<SceneData> data = AssetCast<SceneData>(*loaded);
			if (data == nullptr || data->Document == nullptr)
				return {};
			return RefuseAssetErrors(assets.FindReferencedAssetErrors(*data->Document, schemas), std::format("the island '{}' of {}", path, scene));
		}

		// World Tree brief 14 (§12.4): the asset gate of editor play. `document` is the scene a play request plays, which
		// `scene` names. InvalidState naming the first asset in error that the scene references, directly or through the
		// assets it references (EditorAssetManager::FindReferencedAssetErrors, its Script fields typed by the project's
		// script field schemas, which loads the project's scripts as every session does), with the count of any others;
		// success when it references none, whatever else of the project is in error. M50: then each island its SubScenes
		// name, in document order, as CheckIslandAssets reads it (`openIslands` as the session places them), so an island
		// placed in editor play has its asset imported and checked; a scene a Script field names (a Scene.Load target) is
		// still neither checked nor followed.
		static Status CheckSceneAssets(EditorContext& editor, const Json& document, std::string_view scene, bool openIslands)
		{
			ENGINE_TRY_ASSIGN(const Ref<const ScriptFieldSchemaSource> schemas, editor.GetScriptSchemaSnapshot());
			ENGINE_TRY(RefuseAssetErrors(editor.GetAssets().FindReferencedAssetErrors(document, schemas.get()), scene));
			for (const AssetHandle island : FindSubSceneAssets(document))
				ENGINE_TRY(CheckIslandAssets(editor, island, schemas.get(), scene, openIslands));
			return {};
		}

	}

	struct EditorPlayController::State final : IPlaySessionHost
	{
		EditorContext* Editor = nullptr; // documented back-reference: owns the controller
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the editor's island-asset owner record, which
		// every session PrepareSession makes over the editor's asset manager shares; declared before the session, so it outlives
		// it (a test run's sessions end before the controller: CloseProject refuses while a run owns the project).
		SubSceneAssetOwners SubSceneOwners{};
		Scope<PlaySession> Session;
		ReplayHeader Header{};
		std::optional<AudioMix> MixerBaseline{};
		std::optional<CursorMode> CursorBaseline{};
		CursorMode SavedTestCursor = CursorMode::Normal;
		std::set<AssetHandle> PendingScriptReloads{};
		bool ScriptReloadsArrived = false; // a script publication was queued since the last safe point
		uint64_t ImportEventCursor = 0;
		ScriptErrorStream Errors{};
		ScriptEnvironment Environment{ .IsEditor = true, .Version = std::string(EngineVersionString) };
		// M71 (decision 3G): this editor's build as scripts read it, formatted once (the W71.3 review).
		std::string BuildText = FormatBuildId(GetBuildId());
		uint64_t ReplayInputSerial = 0;
		ClientId RecordingOwner = NoClient;
		EditorFeatureTestHost* TestOwner = nullptr; // borrowed exclusive lease, released before controller destruction
		PlaySession* TestSession = nullptr;         // runner-owned, unpublished before destruction
		bool SessionViewFixed = false;              // Session keeps its deterministic view (PreparedSession::FixedView, SyncGameView)
		bool SavedPaused = false;
		bool SavedLockstep = false;
		ClientId SavedOwner = NoClient;
		bool TestDefersReloads = false;
		std::vector<UUID> SavedSelection{};
		SceneTarget SavedSelectionTarget = SceneTarget::Edit;
		// The open scene Session was started from (GetPlayedScene; Docs/Decisions/0031-m20-contract.md decision 13): the
		// addressed scene when Start or ReplaceSession made it, whose selection followed into it.
		OpenSceneId PlayedScene = NoOpenScene;
		Watchdog* PhaseMarker = nullptr; // documented back-reference: the automation server's watchdog, cleared before it goes
		std::string PhaseText{};         // reused for every script phase, so reporting one does not allocate

		ScriptEnvironment GetScriptEnvironment() const override
		{
			ScriptEnvironment result = Environment;
#if defined(ENGINE_PLATFORM_WINDOWS)
			result.Platform = "Windows";
#elif defined(ENGINE_PLATFORM_LINUX)
			result.Platform = "Linux";
#elif defined(ENGINE_PLATFORM_MACOS)
			result.Platform = "macOS";
#endif
			if (const Window* window = Editor->GetEngine().GetWindow())
			{
				result.IsHeadless = GlfwLibrary::GetMode() == WindowMode::Headless;
				result.IsFocused = window->IsFocused();
			}
			// Scripts measure the game view, never the editor window (PlaySession.h, view coordinates); a session replaces
			// this with its own view: the Game panel's image for ordinary play (SyncGameView), the fixed deterministic view
			// otherwise.
			result.WindowSize = glm::vec2(GetGameViewSize(Editor->HasProject() ? Editor->GetProject().GetSettings().Window : WindowSettings{}));
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3G): editor play, Simulate, test runs
			// and edit evaluations are development builds without a label; the version is the open project's (a play session
			// presents its own copy's), the build this editor's.
			ScriptGameVersion& game = result.Game;
			game.Label.clear();
			game.Development = true;
			game.EngineVersion = result.Version;
			game.Build = BuildText;
			game.SetVersion(Editor->HasProject() ? std::string_view(Editor->GetProject().GetSettings().Export.Version) : std::string_view());
			return result;
		}
		// The editor's game view: the Game panel's rendered image when it is available, otherwise the project's window
		// size, which a session keeps until the panel publishes an image.
		glm::uvec2 GetGameViewSize(const WindowSettings& window) const
		{
			if (const Result<glm::uvec2> size = Editor->GetViewportState().GetPixelSize(ViewportView::Game))
				return *size;
			return { std::max(window.Width, 1u), std::max(window.Height, 1u) };
		}
		Status SetScriptCursorMode(CursorMode mode) override
		{
			Window* window = Editor->GetEngine().GetWindow();
			if (window == nullptr)
				return MakeError(ErrorCode::Unsupported, "the editor context has no window");
			window->SetCursorMode(mode);
			return {};
		}
		CursorMode GetScriptCursorMode() const override
		{
			const Window* window = Editor->GetEngine().GetWindow();
			return window != nullptr ? window->GetCursorMode() : CursorMode::Normal;
		}
		void OnScriptError(const ScriptError& error, bool /*fatal*/) override
		{
			// The script engine logs the occurrence once; the editor only retains history and publishes the notification,
			// with the bounded message the history keeps.
			const ScriptError& retained = Errors.Add(error);
			Editor->AppendEvent({ .Tick = retained.Tick, .Type = EngineEventType::ScriptErrorRaised, .Id = retained.Entity, .Path = retained.Script, .Name = {}, .Message = retained.Message });
		}
		void OnScriptPhase(std::string_view script, std::string_view callback) override
		{
			if (PhaseMarker == nullptr)
				return;
			if (script.empty() && callback.empty())
			{
				PhaseMarker->SetScriptPhase({});
				return;
			}
			FormatScriptPhase(PhaseText, script, callback);
			PhaseMarker->SetScriptPhase(PhaseText);
		}
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the editor application's frame loop and game view
		// observations of the performance readout (SetFrameStatisticsSource); empty in an editor without a frame loop.
		std::function<void(ScriptPerformanceStats&)> FrameStatistics{};
		void ReadFrameStatistics(ScriptPerformanceStats& stats) const override
		{
			if (FrameStatistics)
				FrameStatistics(stats);
		}
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 8): editor play's save data (ReadPlaySaveData): the project
		// whose private store PrivateSaveData is (a read-only editor's), and its values.
		std::filesystem::path PrivateSaveDataProject{};
		Json PrivateSaveData = Json::object();
		[[nodiscard]] std::filesystem::path GetSaveDataFile() const { return Editor->GetProject().GetRoot() / "Library" / "SaveData" / "Store.json"; }
		// The private store of the open project, emptied when another project was opened since.
		Json& GetPrivateSaveData()
		{
			if (PrivateSaveDataProject != Editor->GetProject().GetProjectFile())
			{
				PrivateSaveDataProject = Editor->GetProject().GetProjectFile();
				PrivateSaveData = Json::object();
			}
			return PrivateSaveData;
		}
		[[nodiscard]] Result<SaveDataFileLoad> ReadSaveData()
		{
			if (!Editor->HasProject())
				return MakeError(ErrorCode::InvalidState, "no project is open");
			if (Editor->IsReadOnly())
				return SaveDataFileLoad{ .Values = VariantValue(GetPrivateSaveData()) };
			return LoadSaveDataFile(GetSaveDataFile());
		}
		[[nodiscard]] Status WriteSaveData(const Json& values)
		{
			if (!Editor->HasProject())
				return MakeError(ErrorCode::InvalidState, "no project is open");
			SaveDataStore store;
			ENGINE_TRY(store.Replace(values));
			if (Editor->IsReadOnly())
			{
				GetPrivateSaveData() = store.ToJson();
				return {};
			}
			return WriteSaveDataFile(GetSaveDataFile(), store.ToJson());
		}
		[[nodiscard]] Status CommitSaveData(const Json& values) override { return WriteSaveData(values); }
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3G): the output of editor play's rumble
		// (SetGamepadRumbleOutput), whether the Game view holds input (SetGameInputCaptured), and the pads this host set running.
		GamepadRumbleOutput RumbleOutput{};
		bool GameInputCaptured = false;
		std::array<bool, MaxGamepads> RumbleDriven{};
		[[nodiscard]] Status SetGamepadRumble(uint32_t gamepad, float low, float high) override
		{
			if (!RumbleOutput.Drive)
				return IPlaySessionHost::SetGamepadRumble(gamepad, low, high);
			if (gamepad >= MaxGamepads)
				return MakeError(ErrorCode::InvalidArgument, "gamepad index {} is out of range: 0 to {}", gamepad, MaxGamepads - 1);
			if (!GameInputCaptured)
			{
				StopRumble(gamepad);
				return {};
			}
			ENGINE_TRY(RumbleOutput.Drive(gamepad, low, high));
			RumbleDriven[gamepad] = low > 0.0f || high > 0.0f;
			return {};
		}
		[[nodiscard]] bool IsGamepadRumbleSupported(uint32_t gamepad) const override
		{
			return RumbleOutput.IsSupported && RumbleOutput.IsSupported(gamepad);
		}
		// Stops pad `gamepad` when this host set it running.
		void StopRumble(uint32_t gamepad)
		{
			if (gamepad >= MaxGamepads || !RumbleDriven[gamepad])
				return;
			RumbleDriven[gamepad] = false;
			if (const Status stopped = RumbleOutput.Drive(gamepad, 0.0f, 0.0f); !stopped)
				ENGINE_WARN("Gamepad {}'s rumble did not stop: {}", gamepad, stopped.error().ToString());
		}
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3C): the editor application's photo capture (SetPhotoCapture),
		// and whether the session being prepared is a recording's (StartRecording), which takes photos as live play does.
		std::function<Result<Image>(const RenderSnapshot&, uint32_t, uint32_t)> PhotoCaptureSource{};
		bool PreparingRecording = false;
		[[nodiscard]] Result<PhotoCapture> CapturePhoto(PlaySession& session, const RenderExtractionRequest& request) override
		{
			if (!PhotoCaptureSource)
				return MakeError(ErrorCode::Unsupported, "this editor renders nothing, so it takes no photos");
			const auto start = std::chrono::steady_clock::now();
			ENGINE_TRY_ASSIGN(const RenderSnapshot snapshot, session.ExtractView(request));
			ENGINE_TRY_ASSIGN(Image image, PhotoCaptureSource(snapshot, request.Width, request.Height));
			const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			return PhotoCapture{ .Pixels = std::move(image), .Milliseconds = milliseconds };
		}
		// M60 (decision 3C): where a session's photos go: <project>/Library/Photos for live play (`live`: Start's Play,
		// Simulate and play.start, lockstep included), recordings and a test run's suites (`suite`); none for a replay (a
		// replay, its input check and a test run's replays), a read-only editor, the feature host's scratch sessions and an
		// editor without a renderer.
		[[nodiscard]] PhotoAlbumSpecification MakePhotoAlbum(bool live, bool suite, bool scratch) const
		{
			if (scratch)
				return { .UnavailableReason = "a test run's preparation takes no photos" };
			if (!PhotoCaptureSource)
				return { .UnavailableReason = "this editor renders nothing (--renderer none), so it takes no photos" };
			if (Editor->IsReadOnly())
				return { .UnavailableReason = "a read-only editor writes nothing to the project, so it takes no photos" };
			if (!live && !suite && !PreparingRecording)
				return { .UnavailableReason = "a replay takes no photos" };
			return { .Folder = Editor->GetProject().GetRoot() / "Library" / "Photos", .Jobs = &Editor->GetEngine().GetJobSystem() };
		}
		// The serial of the next session (PlaySessionSpecification::Serial): sessions are counted from 1 and never share one.
		uint64_t NextSerial = 1;
		// True while this controller holds the asset manager's reload deferral (§7.5 race rule 4): from the start of a lockstep
		// session to its end.
		bool DefersReloads = false;

		// Appends PlayStateChanged with the current state (§4.9).
		void AppendStateChanged();
		// Destroys the session and gives back what it held: deferred reloads are applied, and the selection is restored by
		// UUID (§5.6: ids that are entities of the edit scene stay selected).
		void EndSession();
	};

	void EditorPlayController::State::AppendStateChanged()
	{
		// Through the editor, which suppresses events during a dry run.
		Editor->AppendEvent(Utils::MakePlayStateChangedEvent(Session.get()));
	}

	void EditorPlayController::State::EndSession()
	{
		// The play selection belongs to the played scene (Docs/Decisions/0031-m20-contract.md decision 13), addressed while the
		// session ends so that it goes back into that scene's edit selection; a played scene that is no longer open (closed,
		// or replaced by scene.open) took it with it.
		const OpenSceneId played = std::exchange(PlayedScene, NoOpenScene);
		Scope<EditorSceneTargetScope> playedScope;
		bool carriesSelection = true;
		if (played != NoOpenScene && played != Editor->GetAddressedSceneId())
		{
			if (Editor->FindScene(played) == nullptr)
			{
				carriesSelection = false;
			}
			else if (Result<Scope<EditorSceneTargetScope>> scope = EditorSceneTargetScope::Begin(*Editor, played); scope)
			{
				playedScope = std::move(*scope);
			}
			else
			{
				ENGINE_WARN("The play selection was dropped: the played open scene {} could not be addressed: {}", played, scope.error().ToString());
				carriesSelection = false;
			}
		}
		// A selection of a runtime scene that Scene.Load replaced is cleared while the session can still tell.
		if (carriesSelection)
			Editor->PruneSelection();
		// A play selection with no played scene to go back to (one made after the played tab closed, which the addressed scene
		// holds) is dropped; a parked scene's is dropped when it is next addressed (EditorContext::UnparkScene).
		const bool dropsSelection = !carriesSelection && Editor->GetSelectionTarget() == SceneTarget::Play;
		// M67 (decision 3A): the session's end for its islands: what another live session's islands use passes to it (none in
		// ordinary play), the rest is released, so the next Play's start islands stream and release their own.
		if (Session != nullptr)
			static_cast<void>(Session->ReleaseAllStreamedAssets());
		Session.reset();
		if (CursorBaseline)
		{
			if (Window* window = Editor->GetEngine().GetWindow())
				window->SetCursorMode(*CursorBaseline);
			CursorBaseline.reset();
		}
		PendingScriptReloads.clear();
		if (MixerBaseline)
		{
			Utils::RestoreMixer(*Editor->GetEngine().GetAudioEngine(), *MixerBaseline);
			MixerBaseline.reset();
		}
		ReplayInputSerial = 0;
		RecordingOwner = NoClient;
		SessionViewFixed = false;
		Header = {};
		if (DefersReloads)
		{
			// Destroyed first, so the reloads held during lockstep reach the edit state only.
			Editor->GetAssets().SetReloadsDeferred(false);
			DefersReloads = false;
			// Releasing deferral schedules imports. Publish the whole dependency chain before a new Play can snapshot it.
			Editor->GetAssets().WaitIdle();
		}
		if (carriesSelection)
		{
			const std::span<const UUID> selection = Editor->GetSelection();
			Editor->SetSelection(std::vector<UUID>(selection.begin(), selection.end()));
		}
		else if (dropsSelection)
		{
			Editor->RestoreSelection({}, SceneTarget::Edit);
		}
	}

	EditorPlayController::EditorPlayController(EditorContext& editor)
		: m_State(CreateScope<State>())
	{
		m_State->Editor = &editor;
	}

	EditorPlayController::~EditorPlayController()
	{
		if (m_State->Session != nullptr)
			m_State->EndSession();
	}

	Result<EditorPlayController::PreparedSession> EditorPlayController::PrepareSession(const PlayStartOptions& options, ProjectSettings project,
		bool emptyScene, IPlaySessionTestHook* hook, IScriptTestHost* testHost, bool ownsAudio, bool scratch, ScriptApiRegistry* api, bool activate,
		bool fixedView, bool openIslands)
	{
		EditorContext& editor = *m_State->Editor;
		if (!editor.HasProject())
			return MakeError(ErrorCode::InvalidState, "no project is open");
		if (!std::isfinite(options.TimeScale) || options.TimeScale < 0.0 || options.TimeScale > PlaySession::MaxTimeScale)
			return MakeError(ErrorCode::InvalidArgument, "timeScale is outside the supported range");
		Json document;
		std::optional<VfsPath> scenePath;
		if (emptyScene)
		{
			auto ids = UUIDGenerator::CreateDeterministic(0);
			auto scene = Scene::Create({ .Name = "Test", .Registry = &editor.GetTypeRegistry(), .IdGenerator = &ids });
			ENGINE_TRY_ASSIGN(document, SceneSerializer::ToJson(*scene));
		}
		else if (options.ScenePath.empty())
		{
			if (!editor.HasScene())
				return MakeError(ErrorCode::InvalidState, "no scene is open");
			ENGINE_TRY_ASSIGN(document, SceneSerializer::ToJson(editor.GetScene()));
			scenePath = editor.GetScenePath();
		}
		else
		{
			ENGINE_TRY_ASSIGN(const VfsPath path, Utils::ResolvePlayScenePath(options.ScenePath));
			ENGINE_TRY_ASSIGN(const std::string text, editor.GetVfs().ReadText(path));
			ENGINE_TRY_ASSIGN(document, JsonReader::Parse(text));
			scenePath = path;
		}
		if (options.PauseOnError.has_value())
			project.Scripting.PauseOnError = *options.PauseOnError;
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 3): the locale the session starts in, as a replay's FixedHz;
		// absent: the project's.
		if (options.Locale.has_value())
		{
			if (!options.Locale->empty() && !IsLocaleTag(*options.Locale))
				return MakeError(ErrorCode::InvalidArgument, "the start locale must be empty or a locale tag (got '{}')", *options.Locale);
			project.Localization.Locale = *options.Locale;
		}
		if (api == nullptr)
		{
			ENGINE_TRY_ASSIGN(api, GetScriptApi());
		}
		// The scene asset the played document came from (Scene.GetCurrent; M20, Docs/Decisions/0031-m20-contract.md decision
		// 5): the open scene's or play.start's file, none for an empty test scene or an open scene never saved.
		AssetHandle sceneAsset;
		if (scenePath.has_value())
		{
			if (const AssetRecord* record = editor.GetAssets().GetRegistry().FindBySourcePath(*scenePath))
				sceneAsset = record->Metadata.Handle;
		}
		PlaySessionSpecification specification;
		specification.Registry = &editor.GetTypeRegistry();
		specification.Assets = &editor.GetAssets();
		specification.SceneAsset = sceneAsset;
		specification.Mode = options.Mode;
		specification.Seed = options.Seed.value_or(PlaySession::ComputeSessionSeed(project.Simulation.Seed, Utils::ReadSceneSeed(document)));
		specification.Project = project;
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3G): a replay's recorded game version.
		specification.GameVersion = options.GameVersion;
		// A deterministic session (a test run's suites and replays, recording, replay, lockstep) keeps the project's window
		// size for its whole life, as the Runtime's do and as test screenshots are taken, so its results and hashes never
		// depend on the panel; ordinary live play starts with the Game view's image, which SyncGameView keeps it at.
		fixedView = fixedView || testHost != nullptr || scratch || options.Lockstep;
		const glm::uvec2 view = fixedView ? GetDeterministicViewSize(project.Window) : m_State->GetGameViewSize(project.Window);
		specification.ViewWidth = view.x;
		specification.ViewHeight = view.y;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3C): the photo album; Start alone plays with its open islands.
		specification.Photos = m_State->MakePhotoAlbum(openIslands, testHost != nullptr, scratch);
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3D): islands prepare on the editor's jobs.
		specification.Jobs = &editor.GetEngine().GetJobSystem();
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): every session over the editor's asset manager
		// shares its owner record, so an island asset passes between overlapping sessions.
		specification.SubSceneOwners = &m_State->SubSceneOwners;
		specification.Serial = m_State->NextSerial++;
		specification.Audio = scratch ? nullptr : editor.GetEngine().GetAudioEngine();
		specification.OwnsAudioTime = ownsAudio;
		specification.ScriptApi = api;
		ENGINE_TRY_ASSIGN(specification.ScriptSchemas, editor.GetScriptSchemaSnapshot());
		specification.Parameters = options.Parameters;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 8): the save data. A fixed-view session keeps it in memory,
		// from the options (a replay's header, a recording's start) or empty; editor live play starts with the play store.
		if (!options.SaveData.IsNull())
			specification.SaveData = options.SaveData;
		else if (!fixedView)
		{
			ENGINE_TRY_ASSIGN(SaveDataFileLoad saveData, m_State->ReadSaveData());
			specification.SaveData = std::move(saveData.Values);
			specification.SaveDataLoadError = std::move(saveData.Error);
		}
		specification.Environment = m_State->GetScriptEnvironment();
		specification.ScriptRunMode = RunModes::Editor;
		specification.TestMode = testHost != nullptr;
		specification.TestHook = hook;
		specification.TestHost = testHost;
		specification.Host = scratch ? nullptr : m_State.get();
		// M19 (Docs/Decisions/0030-m19-contract.md decision 28): every session runs the loaded native module, if any.
		specification.Native = editor.GetNativeModule().GetLoadedTypes();
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G; the lead's W50.2 review, finding 1): Play,
		// Simulate and play.start (`openIslands`) place every open tab holding an island the played document's SubScenes name
		// with its unsaved edits, as they play the world's; every other session (a replay, a recording, a test run's suites and
		// replays) plays the saved files, its islands' included (§6.7, ADR 0027 A2).
		if (openIslands)
		{
			for (const auto& [handle, tab] : Utils::FindOpenIslands(editor, document))
			{
				const Scene* island = editor.FindScene(tab.Id);
				if (island == nullptr)
					continue;
				ENGINE_TRY_ASSIGN(Json islandDocument, SceneSerializer::ToJson(*island));
				specification.SubSceneDocuments[handle] = CreateRef<const Json>(std::move(islandDocument));
			}
		}
		PreparedSession result;
		result.FixedView = fixedView;
		result.Header.Parameters = options.Parameters.Get().is_null() ? VariantValue(Json::object()) : options.Parameters;
		result.Header.SaveData = specification.SaveData.IsNull() ? VariantValue(Json::object()) : specification.SaveData;
		// M38 (decision 5): the locale the session starts in, which every replay of a recording starts in.
		result.Header.Locale = project.Localization.Locale;
		result.Header.Seed = specification.Seed;
		result.Header.FixedHz = project.Simulation.FixedHz;
		// The running engine's version (ADR 0038, friction F10), as session.hello reports it.
		result.Header.EngineVersion = std::string(EngineVersionString);
		// The run mode that recorded it, never the build configuration: a Debug and a Release editor record the same bytes
		// (§9.1, ADR 0022 "Integration").
		result.Header.Config = "Editor";
		if (scenePath.has_value())
		{
			result.Header.Scene.Path = std::string(scenePath->GetPath());
			result.Header.Scene.Handle = sceneAsset;
		}
		// The session keeps the played document as its start document (Scene.Reload) without another copy.
		ENGINE_TRY_ASSIGN(result.Session, PlaySession::Prepare(specification, CreateRef<const Json>(std::move(document))));
		ENGINE_TRY(result.Session->SetTimeScale(options.TimeScale));
		if (options.Lockstep)
			result.Session->SetLockstep(true, options.LockstepOwner);
		if (!activate)
			result.Session->SetPaused(options.Paused);
		if (activate)
		{
			result.Session->Activate();
			result.PausedDuringStartup = result.Session->IsPaused();
			result.Session->SetPaused(options.Paused || result.PausedDuringStartup);
		}
		return result;
	}

	Status EditorPlayController::ValidatePlayRequest(const PlayStartOptions& options, bool openIslands) const
	{
		EditorContext& editor = *m_State->Editor;
		if (!editor.HasProject())
			return MakeError(ErrorCode::InvalidState, "no project is open");
		if (!std::isfinite(options.TimeScale) || options.TimeScale < 0.0 || options.TimeScale > PlaySession::MaxTimeScale)
			return MakeError(ErrorCode::InvalidArgument, "timeScale is outside the supported range");
		if (!options.Parameters.IsNull() && !options.Parameters.Get().is_object())
			return MakeError(ErrorCode::InvalidArgument, "play parameters must be an object");
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 3).
		if (options.Locale.has_value() && !options.Locale->empty() && !IsLocaleTag(*options.Locale))
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("'{}' is not a locale: a session starts in the empty locale or a tag", *options.Locale))
					.WithHint(std::format("a tag is 1 to {} ASCII letters, digits and '-' starting with a letter, such as de, ar or pt-BR", MaxStringTableLocaleBytes)));
		}
		// The asset gate (§12.4) has something to find only while an asset is in error; otherwise it reads nothing.
		const bool assetErrors = editor.GetAssets().HasErrorDiagnostics();
		if (options.ScenePath.empty())
		{
			if (!editor.HasScene())
				return MakeError(ErrorCode::InvalidState, "no scene is open");
			if (!assetErrors)
				return {};
			// What PrepareSession plays: the open scene with its unsaved edits.
			ENGINE_TRY_ASSIGN(const Json document, SceneSerializer::ToJson(editor.GetScene()));
			const std::optional<VfsPath>& saved = editor.GetScenePath();
			return Utils::CheckSceneAssets(editor, document,
				saved.has_value() ? std::format("the open scene '{}'", saved->GetPath()) : std::string("the open scene"), openIslands);
		}
		ENGINE_TRY_ASSIGN(const VfsPath path, Utils::ResolvePlayScenePath(options.ScenePath));
		ENGINE_TRY_ASSIGN(const std::string text, editor.GetVfs().ReadText(path));
		ENGINE_TRY_ASSIGN(const Json document, JsonReader::Parse(text));
		if (!assetErrors)
			return {};
		return Utils::CheckSceneAssets(editor, document, std::format("the scene '{}'", path.GetPath()), openIslands);
	}

	Status EditorPlayController::CheckPlayScripts(const ProjectSettings& project)
	{
		if (!project.Scripting.BlockPlayOnTypeErrors)
			return {};
		ENGINE_TRY_ASSIGN(EditorScriptService * scripts, m_State->Editor->AcquireScriptService());
		ENGINE_TRY_ASSIGN(const auto checked, scripts->Check({}));
		for (const ScriptDiagnostic& diagnostic : checked.Diagnostics)
		{
			if (diagnostic.Severity == DiagnosticSeverity::Error)
				return std::unexpected(Error(ErrorCode::Validation, std::format("script errors block Play: {}", diagnostic.Message))
						.WithLocation({ .File = diagnostic.File, .Line = diagnostic.Line, .Column = diagnostic.Column, .JsonPointer = std::nullopt, .Entity = {} })
						.WithHint("fix script.check diagnostics or disable Scripting.BlockPlayOnTypeErrors"));
		}
		return {};
	}

	Status EditorPlayController::Start(const PlayStartOptions& options)
	{
		State& state = *m_State;
		EditorContext& editor = *state.Editor;
		if (state.TestOwner != nullptr || state.Session != nullptr)
			return MakeError(ErrorCode::InvalidState, "a play or test session is already active");
		if (!editor.HasProject())
			return MakeError(ErrorCode::InvalidState, "no project is open");
		ENGINE_TRY(ValidatePlayRequest(options, true));
		ENGINE_TRY(CheckPlayScripts(editor.GetProject().GetSettings()));
		ENGINE_TRY(editor.PrepareForPlay());
		std::optional<AudioMix> mixer;
		if (AudioEngine* audio = editor.GetEngine().GetAudioEngine())
			mixer = Utils::ReadMixer(*audio);
		const CursorMode cursor = state.GetScriptCursorMode();
		// Prepared without its startup callbacks, which run below once the earlier sessions' errors are forgotten.
		ENGINE_TRY_ASSIGN(PreparedSession prepared,
			PrepareSession(options, editor.GetProject().GetSettings(), false, nullptr, nullptr, false, false, nullptr, false, false, true));
		// script.errors reports the current play session's errors (ADR 0038, friction F02): the retained errors of an
		// earlier session are forgotten before this one's OnCreate and OnStart can raise any, keeping the stream's cursor.
		state.Errors.Clear();
		// Activated unpaused, as an activating PrepareSession does; a startup pause (script error, Debug.Break, fatal stop)
		// is kept.
		prepared.Session->SetPaused(false);
		prepared.Session->Activate();
		prepared.Session->SetPaused(options.Paused || prepared.Session->IsPaused());
		state.CursorBaseline = cursor;
		state.PendingScriptReloads.clear();
		state.ImportEventCursor = editor.GetEngine().GetEventLog().GetNextSeq();
		state.MixerBaseline = mixer;
		state.Header = std::move(prepared.Header);
		state.Session = std::move(prepared.Session);
		state.SessionViewFixed = prepared.FixedView;
		if (options.Lockstep && !editor.GetAssets().AreReloadsDeferred())
		{
			editor.GetAssets().SetReloadsDeferred(true);
			state.DefersReloads = true;
		}
		// The selection follows into the runtime copy by UUID, so panels inspect and edit the running scene (§5.6); the
		// session belongs to the scene it was played from.
		editor.RetargetSelectionToPlay();
		state.PlayedScene = editor.GetAddressedSceneId();
		state.AppendStateChanged();
		return {};
	}

	Status EditorPlayController::Stop()
	{
		State& state = *m_State;
		if (state.TestOwner != nullptr)
			return MakeError(ErrorCode::InvalidState, "a test run owns the play session");
		if (state.Session == nullptr)
			return std::unexpected(Error(ErrorCode::InvalidState, "not playing: there is no play session").WithHint("start one with play.start"));
		const uint64_t tick = state.Session->GetTick();
		state.EndSession();
		state.AppendStateChanged();
		ENGINE_INFO("Play session stopped after {} ticks", tick);
		return {};
	}

	bool EditorPlayController::IsPlaying() const
	{
		return GetSession() != nullptr;
	}

	OpenSceneId EditorPlayController::GetPlayedScene() const
	{
		const State& state = *m_State;
		if (state.TestOwner != nullptr || state.Session == nullptr || state.Editor->FindScene(state.PlayedScene) == nullptr)
			return NoOpenScene;
		return state.PlayedScene;
	}

	PlaySession* EditorPlayController::GetSession() const
	{
		return m_State->TestOwner != nullptr ? m_State->TestSession : m_State->Session.get();
	}

	uint32_t EditorPlayController::TakeSessionEndReleases()
	{
		return m_State->SubSceneOwners.TakeEndReleases();
	}

	void EditorPlayController::OnFixedStep()
	{
		if (m_State->TestOwner == nullptr && m_State->Session != nullptr)
			m_State->Session->AdvanceLoopStep();
	}

	bool EditorPlayController::EndsFixedSteps() const
	{
		return m_State->TestOwner == nullptr && m_State->Session != nullptr && m_State->Session->EndsFrameSteps();
	}

	void EditorPlayController::OnUpdate(const FrameTime& frame)
	{
		if (m_State->TestOwner == nullptr && m_State->Session != nullptr)
			m_State->Session->AdvanceLoopFrame(frame);
	}

	void EditorPlayController::SyncGameView()
	{
		// A test run's sessions and every other deterministic session keep their fixed view (PrepareSession).
		State& state = *m_State;
		if (state.TestOwner != nullptr || state.Session == nullptr || state.SessionViewFixed)
			return;
		if (const Result<glm::uvec2> size = state.Editor->GetViewportState().GetPixelSize(ViewportView::Game))
			state.Session->SetViewSize(size->x, size->y);
	}

	Status EditorPlayController::CheckReloadTypes(AssetHandle script)
	{
		State& state = *m_State;
		PlaySession* session = GetSession();
		ScriptEngine* scripts = session != nullptr ? session->GetScripts() : nullptr;
		if (scripts == nullptr || !state.Editor->HasProject())
			return {};
		// Type errors always block test runs (§11.9); an ordinary session follows the project's setting.
		if (!scripts->IsTestMode() && !state.Editor->GetProject().GetSettings().Scripting.BlockPlayOnTypeErrors)
			return {};
		// A chain error is Reload's to report, with the running code kept.
		const Result<std::vector<AssetHandle>> chain = scripts->GetReloadChain(script);
		if (!chain)
			return {};
		const EditorAssetManager& assets = state.Editor->GetAssets();
		for (const AssetHandle member : *chain)
		{
			const Result<ScriptImportCheck> check = assets.GetScriptCheck(member);
			if (!check || !check->Performed)
				continue;
			const auto finding = std::ranges::find_if(check->Diagnostics, [](const ScriptDiagnostic& diagnostic)
			{
				return diagnostic.Code == "SCRIPT_TYPE_ERROR" && diagnostic.Severity == DiagnosticSeverity::Error;
			});
			if (finding == check->Diagnostics.end())
				continue;
			ScriptError error;
			error.Kind = ScriptErrorKind::Type;
			error.Script = finding->File;
			error.Line = finding->Line;
			error.Column = finding->Column;
			error.Message = finding->Message;
			error.Callback = "Reload";
			error.Tick = session->GetTick();
			state.OnScriptError(error, false);
			return std::unexpected(Error(ErrorCode::Script, std::format("type errors block the reload, so the running code is kept: {}", finding->Message))
					.WithLocation({ .File = finding->File, .Line = finding->Line, .Column = finding->Column, .JsonPointer = std::nullopt, .Entity = {} })
					.WithHint(scripts->IsTestMode() ? std::string("fix the script's type errors (script.check); type errors always block test runs")
													: std::string("fix the script's type errors (script.check) or disable Scripting.BlockPlayOnTypeErrors")));
		}
		return {};
	}

	void EditorPlayController::OnAssetReload(AssetHandle source)
	{
		// A presentation-only asset (a material, EditorAssetManager::IsPresentationOnly), which no reload deferral holds,
		// changes what the session draws, never its state: the session is not modified, and its recording stays valid.
		if (m_State->Editor->GetAssets().IsPresentationOnly(source))
			return;
		if (PlaySession* session = GetSession())
			session->MarkModified();
		if (m_State->TestOwner != nullptr || m_State->Session == nullptr)
			return;
		const AssetRecord* record = m_State->Editor->GetAssets().GetRegistry().Find(source);
		if (record != nullptr && record->Metadata.Type == AssetType::Script)
		{
			m_State->PendingScriptReloads.insert(source);
			m_State->ScriptReloadsArrived = true;
		}
	}

	void EditorPlayController::OnSafePoint()
	{
		State& state = *m_State;
		PlaySession* session = state.Session.get();
		if (state.Editor->IsDryRun() || state.TestOwner != nullptr || session == nullptr
			|| session->IsLockstep() || session->IsStepping() || state.ReplayInputSerial != 0
			|| (session->GetRecorder() != nullptr && session->GetRecorder()->IsRecording()))
			return;
		if (session->GetQuitRequest().has_value())
		{
			const Status stopped = Stop();
			ENGINE_VERIFY(stopped.has_value(), "ordinary play must release its quit request");
			return;
		}

		EditorAssetManager& assets = state.Editor->GetAssets();
		// Publication may have scheduled dependent imports after invoking OnAssetReload. Finish the whole batch before
		// entering Reload, which loads its complete closure. Never drain from inside the publication callback itself.
		// Only new notifications drain: a chain kept pending by a failed import never blocks later frames on unrelated work.
		const bool arrived = std::exchange(state.ScriptReloadsArrived, false);
		if (arrived && !state.PendingScriptReloads.empty())
			assets.WaitIdle();
		EventLog& events = state.Editor->GetEngine().GetEventLog();
		const auto failures = events.Read(state.ImportEventCursor, std::array{ EngineEventType::AssetImportFailed }, events.GetCapacity());
		state.ImportEventCursor = failures.NextCursor;
		std::set<std::tuple<std::string, uint32_t, uint32_t, std::string>> reported;
		const auto report = [&state, &reported](const ScriptError& error)
		{
			// A failed required module can fail several dependent imports in this batch. Publish the failing location once.
			if (reported.emplace(error.Script, error.Line, error.Column, error.Message).second)
				state.OnScriptError(error, false);
		};
		for (const EngineEvent& failure : failures.Events)
		{
			const AssetRecord* record = assets.GetRegistry().Find(failure.Id);
			if (record == nullptr || record->Metadata.Type != AssetType::Script)
				continue;
			bool located = false;
			if (const auto check = assets.GetScriptCheck(failure.Id); check)
			{
				for (const ScriptDiagnostic& diagnostic : check->Diagnostics)
				{
					if (diagnostic.Code != "SCRIPT_COMPILE_ERROR" || diagnostic.Severity != DiagnosticSeverity::Error)
						continue;
					ScriptError error;
					error.Kind = ScriptErrorKind::Compile;
					error.Script = diagnostic.File;
					error.Line = diagnostic.Line;
					error.Column = diagnostic.Column;
					error.Message = diagnostic.Message;
					error.Callback = "Reload";
					error.Tick = session->GetTick();
					report(error);
					located = true;
					break;
				}
			}
			if (!located)
			{
				ScriptError error;
				error.Kind = ScriptErrorKind::Compile;
				error.Script = failure.Path;
				error.Line = 1;
				error.Column = 1;
				error.Message = failure.Message;
				error.Callback = "Reload";
				error.Tick = session->GetTick();
				report(error);
			}
		}
		ScriptEngine* scripts = session->GetScripts();
		if (scripts == nullptr)
		{
			state.PendingScriptReloads.clear();
			return;
		}
		std::set<AssetHandle> failedImports;
		for (const AssetDiagnostic& diagnostic : assets.GetDiagnostics())
			if (diagnostic.Severity == DiagnosticSeverity::Error && diagnostic.Code == AssetImportFailedCode)
				failedImports.insert(diagnostic.Asset);
		const AssetDependencyGraph& graph = assets.GetDependencyGraph();
		const std::vector<AssetHandle> pending(state.PendingScriptReloads.begin(), state.PendingScriptReloads.end());
		for (const AssetHandle handle : graph.GetReimportOrder(pending))
		{
			if (!state.PendingScriptReloads.contains(handle))
				continue;
			const auto closure = graph.GetReimportOrder(std::array{ handle });
			// Gate on the chain Reload would actually patch (loaded modules and attached behaviours), not on every project
			// dependent: an unloaded test suite whose import failed cannot hold back the live game. A chain error is left
			// to Reload, which reports it.
			const auto chain = scripts->GetReloadChain(handle);
			if (chain && std::any_of(chain->begin(), chain->end(), [&failedImports](AssetHandle asset)
			{
				return failedImports.contains(asset);
			}))
				continue; // Keep the entire live chain until its next successful import; never install a partial chain.
			// The type gate (ADR 0022 decision 15): with Scripting.BlockPlayOnTypeErrors, a chain whose latest import check has
			// type errors keeps its running code and publishes one `type` error; a new source publication retries.
			if (!CheckReloadTypes(handle).has_value())
			{
				for (const AssetHandle affected : closure)
					state.PendingScriptReloads.erase(affected);
				if (chain)
				{
					for (const AssetHandle affected : *chain)
						state.PendingScriptReloads.erase(affected);
				}
				continue;
			}
			const auto reloaded = scripts->Reload(handle);
			if (reloaded && reloaded->Deferred)
				continue;
			// Reload publishes its own located runtime errors and rolls back its whole chain on failure. A new source
			// publication retries; do not repeat a failed candidate each frame or retry a dependent from the same batch.
			for (const AssetHandle affected : closure)
				state.PendingScriptReloads.erase(affected);
			if (reloaded)
				for (const AssetHandle affected : reloaded->Scripts)
					state.PendingScriptReloads.erase(affected);
		}
		if (session->GetQuitRequest().has_value())
		{
			const Status stopped = Stop();
			ENGINE_VERIFY(stopped.has_value(), "ordinary play must release its reload quit request");
		}
	}

	void EditorPlayController::OnInputEvent(const Event& event, bool gameFocused)
	{
		if (const auto* focus = std::get_if<WindowFocusEvent>(&event); focus != nullptr && !focus->Focused)
			if (Window* window = m_State->Editor->GetEngine().GetWindow(); window != nullptr && IsPlaying())
				window->SetCursorMode(CursorMode::Normal);
		PlaySession* session = GetSession();
		if (session == nullptr || !gameFocused || IsLiveInputSuppressed() || session->IsLockstep())
			return;
		// Positions arrive in the Game image's pixels, which are an ordinary session's view; a fixed view (a recording or a
		// lockstep session its owner has resumed) gets them mapped from the image into its own pixels, through both output
		// mappings of the session's output settings, so under a PixelPerfectCamera the cursor names the scene pixel the image
		// shows (MapImageToViewCoordinates; a plain stretch without one).
		if (const auto* move = std::get_if<MouseMoveEvent>(&event); move != nullptr && m_State->SessionViewFixed)
		{
			const Result<glm::uvec2> image = m_State->Editor->GetViewportState().GetPixelSize(ViewportView::Game);
			if (image && *image != session->GetViewSize())
			{
				if (const std::optional<glm::vec2> position = MapImageToViewCoordinates(move->Position, glm::vec2(0.0f), glm::vec2(*image), *image,
						session->GetViewSize(), session->GetLastExtraction().Output))
					session->GetInput().QueueDeviceEvent(MouseMoveEvent{ .Position = *position });
				return;
			}
		}
		session->GetInput().QueueDeviceEvent(event);
	}

	double EditorPlayController::GetFrameTimeScale() const
	{
		return m_State->Session != nullptr ? m_State->Session->GetTimeScale() : 1.0;
	}

	bool EditorPlayController::IsFrameThrottleSuspended() const
	{
		return m_State->TestOwner != nullptr || (m_State->Session != nullptr && m_State->Session->IsStepping());
	}

	std::optional<FrameLoopConfig> EditorPlayController::GetFrameLoopConfig() const
	{
		if (m_State->Session == nullptr)
			return std::nullopt;
		const SimulationSettings& simulation = m_State->Session->GetProjectSettings().Simulation;
		FrameLoopConfig config;
		config.FixedHz = simulation.FixedHz;
		config.MaxStepsPerFrame = simulation.MaxStepsPerFrame;
		return config;
	}

	void EditorPlayController::OnClientDisconnected(ClientId client)
	{
		State& state = *m_State;
		PlaySession* session = state.Session.get();
		if (session == nullptr)
			return;
		if (state.RecordingOwner == client)
		{
			if (ReplayRecorder* recorder = session->GetRecorder(); recorder != nullptr && recorder->IsRecording())
			{
				recorder->Cancel();
				session->SetPaused(true);
				state.AppendStateChanged();
			}
			state.RecordingOwner = NoClient;
		}
		if (session->GetLockstepOwner() == client)
		{
			if (ReplayRecorder* recorder = session->GetRecorder())
				recorder->Cancel();
			ReleaseReplayInput(session->GetSerial());
		}
		// §13.2: the session never stays locked in "Agent controls time".
		const Utils::DisconnectedLockstep released = Utils::ReleaseDisconnectedLockstep(*session, client);
		if (!released.Released)
			return;
		if (released.StateChanged)
			state.AppendStateChanged();
		ENGINE_INFO("The lockstep owner (client {}) disconnected: lockstep released and play paused at tick {}", client, session->GetTick());
	}

	std::string EditorPlayController::GetPlayStateName() const
	{
		return std::string(PlayRunStateToString(GetPlayRunState(GetSession())));
	}

	std::optional<uint64_t> EditorPlayController::GetTick() const
	{
		if (GetSession() == nullptr)
			return std::nullopt;
		return GetSession()->GetTick();
	}

	ScriptErrorStream& EditorPlayController::GetScriptErrors()
	{
		return m_State->Errors;
	}

	Result<ScriptApiRegistry*> EditorPlayController::GetScriptApi()
	{
		return &m_State->Editor->GetEngine().GetScriptApiRegistry();
	}

	void EditorPlayController::SetScriptEnvironment(ScriptEnvironment environment)
	{
		environment.IsEditor = true;
		m_State->Environment = std::move(environment);
	}

	void EditorPlayController::SetFrameStatisticsSource(std::function<void(ScriptPerformanceStats&)> source)
	{
		m_State->FrameStatistics = std::move(source);
	}

	void EditorPlayController::SetGamepadRumbleOutput(GamepadRumbleOutput output)
	{
		for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
			m_State->StopRumble(gamepad);
		m_State->RumbleOutput = std::move(output);
	}

	void EditorPlayController::SetGameInputCaptured(bool captured)
	{
		m_State->GameInputCaptured = captured;
		if (captured)
			return;
		for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
			m_State->StopRumble(gamepad);
	}

	void EditorPlayController::SetPhotoCapture(std::function<Result<Image>(const RenderSnapshot&, uint32_t, uint32_t)> capture)
	{
		m_State->PhotoCaptureSource = std::move(capture);
	}

	ScriptEnvironment EditorPlayController::GetScriptEnvironment() const
	{
		return m_State->GetScriptEnvironment();
	}
	bool EditorPlayController::IsTestRunActive() const
	{
		return m_State->TestOwner != nullptr;
	}
	bool EditorPlayController::IsLiveInputSuppressed() const
	{
		return IsTestRunActive() || m_State->ReplayInputSerial != 0;
	}

	void EditorPlayController::ReleaseReplayInput(uint64_t sessionSerial)
	{
		if (m_State->ReplayInputSerial == sessionSerial)
			m_State->ReplayInputSerial = 0;
	}

	Result<SaveDataFileLoad> EditorPlayController::ReadPlaySaveData()
	{
		return m_State->ReadSaveData();
	}

	Status EditorPlayController::WritePlaySaveData(const Json& values)
	{
		return m_State->WriteSaveData(values);
	}

	Result<ReplayHeader> EditorPlayController::DescribeReplayHeader() const
	{
		if (!m_State->Session || !m_State->Header.Scene.Handle.IsValid())
			return MakeError(ErrorCode::InvalidState, "recording needs a saved scene asset");
		return m_State->Header;
	}

	Status EditorPlayController::CheckTestAdmission(ClientId client, bool ownerRestart) const
	{
		if (IsTestRunActive())
			return MakeError(ErrorCode::InvalidState, "another test run is active");
		if (!m_State->Editor->HasProject())
			return MakeError(ErrorCode::InvalidState, "no project is open");
		if (const PlaySession* session = m_State->Session.get())
		{
			const bool recording = session->GetRecorder() && session->GetRecorder()->IsRecording();
			// §13.6: the recording's owner restarts its own recording with restart:true; every other driver waits for it.
			const bool ownRecording = recording && ownerRestart && client != NoClient && m_State->RecordingOwner == client;
			if (session->IsStepping() || m_State->ReplayInputSerial != 0
				|| (session->IsLockstep() && session->GetLockstepOwner() != client)
				|| (recording && !ownRecording))
				return MakeError(ErrorCode::InvalidState, "another driver owns the play session");
		}
		return {};
	}

	Status EditorPlayController::AcquireTestRun(EditorFeatureTestHost& owner, ClientId client)
	{
		ENGINE_TRY(CheckTestAdmission(client));
		State& state = *m_State;
		const auto selected = state.Editor->GetSelection();
		state.SavedSelection.assign(selected.begin(), selected.end());
		state.SavedSelectionTarget = state.Editor->GetSelectionTarget();
		state.SavedTestCursor = state.GetScriptCursorMode();
		if (Window* window = state.Editor->GetEngine().GetWindow())
			window->SetCursorMode(CursorMode::Normal);
		if (state.Session)
		{
			state.SavedPaused = state.Session->IsPaused();
			state.SavedLockstep = state.Session->IsLockstep();
			state.SavedOwner = state.Session->GetLockstepOwner();
			state.Session->SetPaused(true);
			state.Session->SetLockstep(false);
		}
		state.TestOwner = &owner;
		state.TestDefersReloads = !state.Editor->GetAssets().AreReloadsDeferred();
		if (state.TestDefersReloads)
			state.Editor->GetAssets().SetReloadsDeferred(true);
		return {};
	}

	void EditorPlayController::PublishTestSession(EditorFeatureTestHost& owner, PlaySession* session)
	{
		ENGINE_ASSERT(m_State->TestOwner == &owner, "test publication requires the run lease");
		if (m_State->TestOwner == &owner)
			m_State->TestSession = session;
	}

	void EditorPlayController::ReleaseTestRun(EditorFeatureTestHost& owner)
	{
		State& state = *m_State;
		if (state.TestOwner != &owner)
			return;
		ENGINE_ASSERT(state.TestSession == nullptr, "unpublish the test session before releasing its host");
		state.TestOwner = nullptr;
		if (Window* window = state.Editor->GetEngine().GetWindow())
			window->SetCursorMode(state.SavedTestCursor);
		state.ImportEventCursor = state.Editor->GetEngine().GetEventLog().GetNextSeq();
		if (state.Session)
		{
			state.Session->SetLockstep(state.SavedLockstep, state.SavedOwner);
			state.Session->SetPaused(state.SavedPaused);
		}
		// Ids that vanished while the run owned the editor are dropped; restoring a selection never aborts the editor.
		state.Editor->RestoreSelection(std::move(state.SavedSelection), state.SavedSelectionTarget);
		if (state.TestDefersReloads)
			state.Editor->GetAssets().SetReloadsDeferred(false);
		state.TestDefersReloads = false;
	}

	Status EditorPlayController::StartRecording(const PlayStartOptions& options, bool restart)
	{
		State& state = *m_State;
		EditorContext& editor = *state.Editor;
		ENGINE_TRY(CheckTestAdmission(options.LockstepOwner, restart));
		if (state.Session && !restart)
			return MakeError(ErrorCode::InvalidState, "pass restart:true to replace the play session");
		PlayStartOptions recording = options;
		if (recording.ScenePath.empty())
		{
			// The replay names the scene by its saved asset and every replay loads that file (§6.7), so the recording
			// starts from the same file, never from unsaved edits the replay could not reproduce.
			if (!editor.HasScene())
				return MakeError(ErrorCode::InvalidState, "no scene is open");
			if (!editor.GetScenePath().has_value())
				return std::unexpected(Error(ErrorCode::InvalidState, "recording needs a saved scene asset").WithHint("save the scene with scene.save, then start the recording"));
			if (editor.IsSceneDirty())
			{
				return std::unexpected(Error(ErrorCode::InvalidState, "the open scene has unsaved changes: a recording starts from the saved scene asset its replay names")
						.WithHint("save the scene with scene.save, then start the recording"));
			}
			recording.ScenePath = std::string(editor.GetScenePath()->GetPath());
		}
		// M50 (decision 3G): a recording, like its replay, places every island from its file, so it refuses an open island its
		// scene's SubScenes name while that island has unsaved changes, as it refuses the scene's own.
		{
			ENGINE_TRY_ASSIGN(const VfsPath recordedPath, Utils::ResolvePlayScenePath(recording.ScenePath));
			ENGINE_TRY_ASSIGN(const std::string text, editor.GetVfs().ReadText(recordedPath));
			ENGINE_TRY_ASSIGN(const Json recordedDocument, JsonReader::Parse(text));
			for (const auto& [handle, tab] : Utils::FindOpenIslands(editor, recordedDocument))
			{
				if (!tab.Dirty)
					continue;
				return std::unexpected(Error(ErrorCode::InvalidState,
					std::format("the open island {} has unsaved changes: a recording starts from the saved scenes its replay loads", Utils::NameOpenScene(tab)))
						.WithHint(std::format("save it with scene.save {{\"scene\": {}}}, then start the recording", Utils::FormatSceneTarget(tab))));
			}
		}
		ENGINE_TRY(ValidatePlayRequest(recording));
		ENGINE_TRY(CheckPlayScripts(editor.GetProject().GetSettings()));
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 8): a recording starts with the play store's save data
		// (savedata.set seeds it), which its replay header stores exactly (decision 7: the store's doubles), so every replay of
		// it starts with the same values whatever the machine's store holds then.
		if (recording.SaveData.IsNull())
		{
			ENGINE_TRY_ASSIGN(SaveDataFileLoad saveData, m_State->ReadSaveData());
			recording.SaveData = std::move(saveData.Values);
		}
		ENGINE_TRY(editor.PrepareForPlay());
		// M60 (decision 3C): a recording takes photos as live play does.
		state.PreparingRecording = true;
		const Status replaced = ReplaceSession(recording, editor.GetProject().GetSettings());
		state.PreparingRecording = false;
		ENGINE_TRY(replaced);
		state.RecordingOwner = options.LockstepOwner;
		return {};
	}

	void EditorPlayController::SetPhaseMarker(Watchdog& marker)
	{
		if (m_State->PhaseMarker != nullptr && m_State->PhaseMarker != &marker)
			m_State->PhaseMarker->SetScriptPhase({});
		m_State->PhaseMarker = &marker;
	}

	void EditorPlayController::ClearPhaseMarker(const Watchdog& marker)
	{
		if (m_State->PhaseMarker != &marker)
			return;
		m_State->PhaseMarker->SetScriptPhase({});
		m_State->PhaseMarker = nullptr;
	}

	Status EditorPlayController::ReplaceSession(const PlayStartOptions& options, ProjectSettings project)
	{
		State& state = *m_State;
		EditorContext& editor = *state.Editor;
		// Its callers validated the request, the asset gate included (ValidatePlayRequest). Prepare without callbacks or
		// mixer/time ownership. Every fallible step leaves the original session untouched.
		AudioEngine* audio = editor.GetEngine().GetAudioEngine();
		const auto baseline = state.MixerBaseline.has_value() ? state.MixerBaseline
			: audio != nullptr                                ? std::optional(Utils::ReadMixer(*audio))
															  : std::nullopt;
		const CursorMode cursor = state.GetScriptCursorMode();
		// Recording and replay sessions are deterministic: they keep the fixed view, lockstep or not.
		ENGINE_TRY_ASSIGN(PreparedSession prepared, PrepareSession(options, std::move(project), false, nullptr, nullptr, false, false, nullptr, false, true));
		if (!prepared.Header.Scene.Handle.IsValid())
		{
			// M67 (decision 3A): the refused replacement's start islands release their own; the old session keeps its ledger.
			static_cast<void>(prepared.Session->ReleaseAllStreamedAssets());
			return MakeError(ErrorCode::InvalidState, "recording and replay require a saved scene asset");
		}
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the replaced session ends its islands' ledger
		// while the replacement lives: the assets the replacement's islands use pass to it, and the rest is released.
		if (state.Session != nullptr)
			static_cast<void>(state.Session->ReleaseAllStreamedAssets());
		state.Session.reset();
		if (!state.CursorBaseline)
			state.CursorBaseline = cursor;
		if (Window* window = editor.GetEngine().GetWindow())
			window->SetCursorMode(*state.CursorBaseline);
		state.PendingScriptReloads.clear();
		state.ImportEventCursor = editor.GetEngine().GetEventLog().GetNextSeq();
		if (baseline)
			Utils::RestoreMixer(*audio, *baseline);
		state.MixerBaseline = baseline;
		state.Header = std::move(prepared.Header);
		state.Session = std::move(prepared.Session);
		state.SessionViewFixed = prepared.FixedView;
		state.ReplayInputSerial = 0;
		state.RecordingOwner = NoClient;
		// A new play session's errors only (ADR 0038, friction F02), as Start forgets them.
		state.Errors.Clear();
		state.Session->Activate();
		// Startup faults, Debug.Break and fatal stop retain their pause even when the launch options request running.
		state.Session->SetPaused(options.Paused || state.Session->IsPaused());
		if (options.Lockstep && !editor.GetAssets().AreReloadsDeferred())
		{
			editor.GetAssets().SetReloadsDeferred(true);
			state.DefersReloads = true;
		}
		// An edit selection follows into the new runtime scene; the replaced runtime scene's selection is cleared. The new
		// session belongs to the scene its selection came from.
		editor.RetargetSelectionToPlay();
		state.PlayedScene = editor.GetAddressedSceneId();
		state.AppendStateChanged();
		return {};
	}

	Status EditorPlayController::StartReplay(const ReplayHeader& header, ClientId owner)
	{
		ENGINE_TRY(CheckTestAdmission(owner));
		EditorContext& editor = *m_State->Editor;
		const AssetRecord* scene = editor.GetAssets().GetRegistry().Find(header.Scene.Handle);
		if (scene == nullptr || scene->Metadata.Type != AssetType::Scene)
			return MakeError(ErrorCode::NotFound, "the replay's scene asset is missing");
		PlayStartOptions options;
		options.ScenePath = std::string(scene->SourcePath.GetPath());
		options.Seed = header.Seed;
		options.Parameters = header.Parameters;
		options.SaveData = header.SaveData.IsNull() ? VariantValue(Json::object()) : header.SaveData;
		options.Lockstep = true;
		options.LockstepOwner = owner;
		options.Paused = true;
		ProjectSettings project = editor.GetProject().GetSettings();
		project.Simulation.FixedHz = header.FixedHz;
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 5): always the header's start locale; a header without one
		// (versions 1 to 4) plays in the project's, given explicitly.
		options.Locale = header.Locale.value_or(project.Localization.Locale);
		// M71 (decision 3G): the header's game version, which the session presents; a header without one (versions 1 to 5)
		// plays with the editor's.
		options.GameVersion = header.Game;
		ENGINE_TRY(ValidatePlayRequest(options));
		ENGINE_TRY(CheckPlayScripts(project));
		// Every RPC path into play cancels the active gestures and saves the recovery copy first (EditorApp::BeforePlay).
		ENGINE_TRY(editor.PrepareForPlay());
		ENGINE_TRY(ReplaceSession(options, std::move(project)));
		m_State->ReplayInputSerial = m_State->Session->GetSerial();
		return {};
	}

}
