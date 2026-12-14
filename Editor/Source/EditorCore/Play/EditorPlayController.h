#pragma once

#include "EditorCore/OpenSceneId.h"
#include "Engine/Asset/ReplayData.h"
#include "Engine/Automation/Protocol/JsonRpc.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/FixedStepScheduler.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/Time.h"
#include "Engine/Platform/Events.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/SaveDataStore.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

// The editor's play mode (Architecture §5.6, §12.4, §13.5 play.start/play.stop): at most one PlaySession at a time, made
// from the active edit scene (M20: one of the open scenes, GetPlayedScene) through the serializer copy, never touching the
// edit scene. Owned by EditorContext (EditorContext::GetPlay); automation reaches it through EditorMethodContext
// (AutomationMethodContext::StartPlay, StopPlay, GetPlaySession), EditorApp's frame hooks drive it, and AutomationServer
// reports its state in "_meta" and releases a disconnected client's lockstep through it (§13.2).
//
// Frozen by the M7 contract (Docs/Decisions/0012-m7-decisions.md decision 11). Main thread only; not copyable.

namespace Engine {

	class EditorContext;
	class EditorFeatureTestHost;
	struct Image; // M60: SetPhotoCapture's image (Graphics/Image.h), named without including NVRHI
	class ScriptApiRegistry;
	class PlaySession;
	class Watchdog;
	struct PlayStartOptions;

	class EditorPlayController
	{
	public:
		// `editor` is a documented back-reference that owns the controller.
		explicit EditorPlayController(EditorContext& editor);
		// Stops a running session (as Stop, without its events).
		~EditorPlayController();

		EditorPlayController(const EditorPlayController&) = delete;
		EditorPlayController& operator=(const EditorPlayController&) = delete;

		// Starts a session (§5.6, §13.5 play.start): the scene `options.ScenePath` names (strictly loaded from project://), or
		// the open edit scene copied through SceneSerializer::ToJson; the PlaySessionSpecification with a copy of the project's
		// settings (PlaySessionSpecification::Project), options.Mode and the seed (options.Seed, else
		// PlaySession::ComputeSessionSeed(Simulation.Seed, the scene's Seed)); then the run state: paused when options.Paused
		// or initialization requested a pause (script error, Debug.Break or fatal stop),
		// options.TimeScale, and lockstep owned by options.LockstepOwner when options.Lockstep. While a session is in lockstep
		// the editor defers asset and script reloads until it ends (§7.5 race rule 4, EditorAssetManager), but for a
		// material's (presentation only, EditorAssetManager::IsPresentationOnly), which shows in the next rendered frame; a
		// reload during ordinary play marks the session modified, a material's excepted (OnAssetReload). Appends
		// PlayStateChanged ("Play" or "Simulate", or "Paused"). Errors:
		// InvalidState while a session runs, without a project, without an open scene (for an empty ScenePath), or when the
		// scene it plays references an asset in error (ValidatePlayRequest's asset gate, which names the asset; World Tree
		// brief 14: the rest of the project stays playable); InvalidArgument for a time scale outside
		// [0, PlaySession::MaxTimeScale]; for ScenePath the errors of EditorMethodContext::ResolveProjectPath's rules and of
		// the load; those of PlaySession::Create. Nothing changes on error.
		[[nodiscard]] Status Start(const PlayStartOptions& options);

		// Stops the session (§5.6 Stop): destroys it, applies the reloads deferred while it was in lockstep, carries the play
		// selection back into the played scene (GetPlayedScene), and appends PlayStateChanged ("Edit"). The edit scene was
		// never touched. Errors: InvalidState "not playing".
		[[nodiscard]] Status Stop();

		// M13 host state outlives every VM and is retained across Stop/Scene.Load. ADR 0038 (friction F02): a new play
		// session (Start, StartRecording, StartReplay; not a test run's sessions) forgets the retained errors of the earlier
		// ones before its first callback (ScriptErrorStream::Clear, which keeps the cursor and forgets their evictions too),
		// so script.errors reports the current session's errors, answering evicted only for an eviction of that session, and
		// a cursor taken before the start reads exactly them.
		[[nodiscard]] ScriptErrorStream& GetScriptErrors();
		[[nodiscard]] Result<ScriptApiRegistry*> GetScriptApi();
		// input.record start (§13.6): a lockstep session owned by options.LockstepOwner, recording from tick 0. Without
		// options.ScenePath it records the open scene's saved asset, the scene its replay header names: InvalidState for an
		// unsaved scene or one with unsaved changes (save it first). M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md,
		// the W50.2 record): the session places every island from its file, as the replay will, so InvalidState too while an
		// open tab holding an island its scene's SubScenes name has unsaved changes. While playing, restart must be true; the
		// recording's own owner may restart its active recording. Validates the request before EditorContext::PrepareForPlay.
		[[nodiscard]] Status StartRecording(const PlayStartOptions& options, bool restart);
		// input.replay (and input.record stop's input check): a fresh paused lockstep session of the header's scene,
		// parameters, seed and FixedHz, entered like every RPC path into play (validation, then EditorContext::PrepareForPlay,
		// then the session).
		[[nodiscard]] Status StartReplay(const ReplayHeader& header, ClientId owner);
		// The automation server's watchdog (AutomationServer sets it for its lifetime): play sessions report the running
		// gameplay script entry to it, so a Busy answer names "Script:<Script>.<Callback>" (§13.2). ClearPhaseMarker removes
		// `marker` (clearing its script phase) unless another server has replaced it since.
		void SetPhaseMarker(Watchdog& marker);
		void ClearPhaseMarker(const Watchdog& marker);
		[[nodiscard]] Result<ReplayHeader> DescribeReplayHeader() const;
		void ReleaseReplayInput(uint64_t sessionSerial);
		[[nodiscard]] bool IsLiveInputSuppressed() const;
		[[nodiscard]] bool IsTestRunActive() const;
		// Fallback state for hosts without a window. A borrowed engine window supplies live focus/headless state; WindowSize
		// is the game view's (the Game panel's image when available, else the project's window size; PlaySession.h).
		void SetScriptEnvironment(ScriptEnvironment environment);
		[[nodiscard]] ScriptEnvironment GetScriptEnvironment() const;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the editor application's part of the performance readout
		// (IPlaySessionHost::ReadFrameStatistics): its frame loop's Fps and CpuMilliseconds and the Game view's render
		// counters. EditorApp sets it; without one (an editor context without a frame loop) the readout has the session's
		// counters only.
		void SetFrameStatisticsSource(std::function<void(ScriptPerformanceStats&)> source);
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3G; a reviewed append to the frozen header): editor
		// play's gamepad rumble (IPlaySessionHost::SetGamepadRumble and IsGamepadRumbleSupported). EditorApp sets the output
		// to its window's (Window::SetGamepadRumble, IsGamepadRumbleSupported); without one (an editor context without a
		// window) play keeps the host's defaults. The play host drives a pad only while the Game view holds input
		// (SetGameInputCaptured, which EditorHostViewports::SetGameInputFocused calls), and a release stops the pads it drove;
		// IsSupported answers whatever the capture.
		struct GamepadRumbleOutput
		{
			std::function<Status(uint32_t gamepad, float low, float high)> Drive{};
			std::function<bool(uint32_t gamepad)> IsSupported{};
		};
		void SetGamepadRumbleOutput(GamepadRumbleOutput output);
		void SetGameInputCaptured(bool captured);
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3C; a reviewed append to the frozen M7 header): the editor
		// application's capture of a photo, `snapshot` rendered at `width` x `height` (EditorApp::CaptureView: after the asset
		// loads are published, through its viewport capture). EditorApp sets it when it renders; without one (--renderer none,
		// an editor context without a renderer) every session's photos read Unavailable ("this editor renders nothing").
		// Sessions that take photos write them below <project>/Library/Photos: live play (Play, Simulate, play.start, lockstep),
		// recordings and a test run's suites; a replay (input.replay, its input check, a test run's replays), a read-only
		// editor and the feature host's scratch sessions take none.
		void SetPhotoCapture(std::function<Result<Image>(const RenderSnapshot&, uint32_t, uint32_t)> capture);

		// M28 (Docs/Decisions/0043-m28-game-services.md decision 8): editor play's save data, which a live session starts with
		// and SaveData.Commit writes (savedata.get, savedata.set, savedata.clear and the Save Data panel): the project's
		// Library/SaveData/Store.json, or a read-only editor's private store, in memory as long as the editor runs (a project
		// opened next starts with an empty one). ReadPlaySaveData moves a corrupt file aside (LoadSaveDataFile) and reports
		// why in its Error. Errors: InvalidState without a project; WritePlaySaveData's InvalidArgument for values the store
		// refuses (SaveDataStore::Replace) and the file system's.
		[[nodiscard]] Result<SaveDataFileLoad> ReadPlaySaveData();
		[[nodiscard]] Status WritePlaySaveData(const Json& values);

		[[nodiscard]] bool IsPlaying() const;
		// The running session; nullptr in Edit mode. Valid until Stop.
		[[nodiscard]] PlaySession* GetSession() const;
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the assets the ends of this controller's
		// sessions released since the last call (play, record and replay, a test run's and the replay preflight's, which share
		// the controller's island-asset owner record: SubSceneAssetOwners::TakeEndReleases), which EditorApp's safe point adds
		// to its condition for dropping the released assets' mirrors.
		[[nodiscard]] uint32_t TakeSessionEndReleases();
		// M20 (Docs/Decisions/0031-m20-contract.md decisions 13 and 16): the open scene the running session belongs to, the
		// played scene: the scene play.start, input.record or input.replay started it from (the addressed scene then, the
		// active one, whose selection followed into the session; also when play.start {scene} plays a scene file), while that
		// scene stays open. NoOpenScene in Edit mode, while a test run owns the editor, and once the played scene closed or was
		// replaced (scene.open, project.upgrade's reload): the session then plays on and belongs to no open scene. Stop
		// carries the play selection back into the played scene's edit selection, that scene addressed meanwhile, or drops it
		// when the scene is no longer open.
		[[nodiscard]] OpenSceneId GetPlayedScene() const;

		// EditorApp's frame hooks (§4.2 steps 5 to 7): OnFixedStep once per loop step (PlaySession::AdvanceLoopStep),
		// OnUpdate once per frame (PlaySession::AdvanceLoopFrame) after the steps. No effect in Edit mode.
		void OnFixedStep();
		// After OnFixedStep: the ordinary session's PlaySession::EndsFrameSteps (a scene transition requested in that tick
		// ends the frame's steps; ADR 0038 decision 15); false without one or while a test run drives its own session.
		[[nodiscard]] bool EndsFixedSteps() const;
		void OnUpdate(const FrameTime& frame);
		// After UI dispatch, automation handlers and pending-operation polls have returned. Applies queued ordinary-play
		// script reloads and consumes Quit through Stop; deterministic drivers keep ownership of their sessions.
		void OnSafePoint();
		// Asset publication only queues work: never enters a VM or drains further imports from a publication callback. Marks
		// the session modified (§7.5 race rule 4), unless `source` is presentation-only (a material, EditorAssetManager::
		// IsPresentationOnly), whose reload changes only what the session draws.
		void OnAssetReload(AssetHandle source);
		// M14 (Docs/Decisions/0022-m14-contract.md decision 15): the type gate of a play-mode reload of `script`, shared by
		// OnSafePoint's hot reload and Test.ReloadScript (§11.8 "the same path"; EditorFeatureTestHost::ReloadScript calls it
		// before reloading). It applies to an ordinary session when Scripting.BlockPlayOnTypeErrors is set and to every test
		// session, because type errors always block test runs (§11.9). When it applies and the latest import check
		// (EditorAssetManager::GetScriptCheck) of any script in the active session's ScriptEngine::GetReloadChain(script)
		// reports a SCRIPT_TYPE_ERROR finding, it publishes one ScriptError of kind Type (Callback "Reload", the first such
		// finding's file, line, column and message, the session's tick) and returns ErrorCode::Script naming that location;
		// the caller then keeps the running code. Success without an active session or script VM, or when the gate does not
		// apply or finds nothing. Main thread, outside VM callbacks.
		[[nodiscard]] Status CheckReloadTypes(AssetHandle script);
		// The editor's physical-input ingress. Test/replay ownership and lockstep suppress device input; injected
		// simulation input uses PlayInput directly. Losing window focus releases the play cursor. Cursor positions arrive in
		// the Game image's pixels (EditorHostViewports::ToGameEvent); a session with a fixed view (SyncGameView) gets them
		// scaled into its own view.
		void OnInputEvent(const Event& event, bool gameFocused);
		// The session's view (scripts' view coordinates, PlaySession.h; EditorApp calls this once per frame). Ordinary live
		// play follows the Game panel's image while the panel has one. A deterministic session keeps the fixed view
		// (GetDeterministicViewSize of the project's window) it was created with for its whole life, matching the Runtime's:
		// a test run's sessions, input.record and input.replay sessions, and every session started in lockstep.
		void SyncGameView();

		// The time scale the editor's frame loop applies (Application::SetFrameTimeScale): the session's, 1 in Edit mode.
		[[nodiscard]] double GetFrameTimeScale() const;
		// Whether the editor's loop runs unthrottled this frame (Application::SetFrameThrottleSuspended): while a play.step
		// runs (PlaySession::IsStepping, §4.2: lockstep is unthrottled); false in Edit mode.
		[[nodiscard]] bool IsFrameThrottleSuspended() const;
		// The loop the editor runs while a session exists (Application::SetFrameLoopConfig, FrameLoop::SetLoopConfig): the
		// session's project Simulation.FixedHz and MaxStepsPerFrame (PlaySession::GetProjectSettings) with the default
		// MaxFrameDelta, so play without lockstep runs at the project's rate in real time and frame deltas are the project's
		// FixedDelta (Docs/Decisions/0012-m7-decisions.md decision 3); nullopt in Edit mode, where the editor runs its own
		// ApplicationSpecification::Loop.
		[[nodiscard]] std::optional<FrameLoopConfig> GetFrameLoopConfig() const;

		// §13.2 "Disconnect": when `client` owns the session's lockstep, releases lockstep and pauses play (appending
		// PlayStateChanged "Paused"). No effect otherwise. AutomationServer calls it when a client disconnects.
		void OnClientDisconnected(ClientId client);

		// What "_meta" reports (§13.4, MetaState): "Edit", "Play", "Simulate" or "Paused", and the session's tick while
		// playing (nullopt in Edit mode).
		[[nodiscard]] std::string GetPlayStateName() const;
		[[nodiscard]] std::optional<uint64_t> GetTick() const;
	private:
		struct PreparedSession
		{
			Scope<PlaySession> Session{};
			ReplayHeader Header{};
			bool PausedDuringStartup = false; // During ordinary startup, before the launch pause option applies.
			bool FixedView = false;           // A deterministic session's fixed view (SyncGameView never resizes it).
		};
		// The feature host builds scratch sessions without audio or publication; the real run acquires its lease first.
		// With activate false, returns an unactivated candidate with the launch flags configured; the replacement owner
		// retires its old session, installs and activates the candidate, then preserves pauses requested by startup callbacks.
		// The session gets the fixed deterministic view (SyncGameView) with `fixedView`, a test host, `scratch` or
		// options.Lockstep, else the Game view's image. M50 (the W50.2 record, the lead's W50.2 review finding 1): with
		// `openIslands` (Start alone: Play, Simulate and play.start) every open tab holding an island the played document's
		// SubScenes name is placed with its unsaved edits (PlaySessionSpecification::SubSceneDocuments); without it (replays,
		// recordings, test runs) every island loads from its file, as the world does.
		[[nodiscard]] Result<PreparedSession> PrepareSession(const PlayStartOptions& options, ProjectSettings project,
			bool emptyScene = false, IPlaySessionTestHook* hook = nullptr, IScriptTestHost* testHost = nullptr,
			bool ownsAudio = false, bool scratch = false, ScriptApiRegistry* api = nullptr, bool activate = true, bool fixedView = false,
			bool openIslands = false);
		// With `ownerRestart`, an active recording owned by `client` does not block it (input.record restart:true).
		[[nodiscard]] Status CheckTestAdmission(ClientId client, bool ownerRestart = false) const;
		// The checks of a play request that have no side effect (the lifecycle rule: PrepareForPlay runs only after the
		// requested session is validated): a project, the time scale, parameters that are an object, and the scene: an open
		// one, or ScenePath resolved, read and parsed. Then the asset gate (§12.4; World Tree brief 14): InvalidState when
		// that scene (the open one with its unsaved edits, or the file) references an asset in error, directly or through
		// prefabs, materials, required scripts or its Script fields' assets (EditorAssetManager::FindReferencedAssetErrors),
		// naming the first; an asset in error that it does not reference refuses nothing, nor does one that only another scene
		// it names (a Scene.Load target) references. M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md, the W50.2
		// record): the islands its SubScenes name are followed, each as the session places it (with `openIslands`, Start's,
		// the open tab holding its file with its unsaved edits; else, and without such a tab, its asset, loaded and so imported
		// now): InvalidState for an island whose asset is in error, or one that references an asset in error. While an asset
		// is in error the gate loads the project's scripts for their field schemas, as the session would; otherwise it reads
		// nothing. Start, StartRecording and StartReplay all run it, so ReplaceSession checks no asset itself. Nothing changes
		// on error.
		[[nodiscard]] Status ValidatePlayRequest(const PlayStartOptions& options, bool openIslands = false) const;
		[[nodiscard]] Status CheckPlayScripts(const ProjectSettings& project);
		[[nodiscard]] Status ReplaceSession(const PlayStartOptions& options, ProjectSettings project);
		[[nodiscard]] Status AcquireTestRun(EditorFeatureTestHost& owner, ClientId client);
		void PublishTestSession(EditorFeatureTestHost& owner, PlaySession* session);
		void ReleaseTestRun(EditorFeatureTestHost& owner);
		friend class EditorFeatureTestHost;
	private:
		// The editor (a documented back-reference that owns the controller), the session and the deferral of reloads
		// (EditorPlayController.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

}
