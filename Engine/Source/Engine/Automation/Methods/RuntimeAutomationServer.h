#pragma once

#include "Engine/Asset/ReplayData.h"
#include "Engine/Automation/Methods/StatsMethods.h"
#include "Engine/Automation/Protocol/Dispatcher.h"
#include "Engine/Automation/Protocol/JsonRpc.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Automation/Protocol/Watchdog.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/Image.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Runtime's automation server (Architecture §13.2, §13.5 "Runtime subset", §13.9 `Runtime --automation[=port]`): the
// protocol of the editor's AutomationServer (ProtocolServer, Dispatcher, MethodRegistry, session file, handshake, _meta)
// hosted on the Runtime's play session, serving the methods the Editor and the Runtime share
// (RegisterSharedMethods with AutomationHost::Runtime), typed on AutomationMethodContext. It does not exist in Dist builds
// (§13.2, §14.4): the Runtime creates it only under #if !defined(ENGINE_DIST) when --automation is given, so the Dist map
// file lists none of its symbols (M15's check). Frozen by the M7 contract (Docs/Decisions/0012-m7-decisions.md decision 12).
//
// Differences from the editor's server: no project and no edit scene (SceneTarget "edit" is InvalidState); no launcher
// state; no Mutates refusals beyond those of the methods; the revision in "_meta" is the play scene's revision; "_meta"
// reports PlayState ("Play" or "Paused") and the tick; the session file names the game's name in "projectPath" and lives
// under <UserData>/<Name>/Automation/Sessions (the manifest's Name, §14.1), so a client finds an exported game by its
// name; output files (screenshots) and offloaded results go to user://Automation/Out/. A disconnect releases the client's
// lockstep and pauses play, like the editor (§13.2).

namespace Engine {

	class AssetManager;
	class AudioEngine;
	class EventLog;
	class PlaySession;
	class ScriptErrorStream;
	class TypeRegistry;
	class VirtualFileSystem;
	struct RenderSnapshot;
	struct PlayStartOptions;
	struct ViewportScreenshotRequest;

	struct RuntimeAutomationServerSpecification
	{
		// Listen on TCP 127.0.0.1 and write the session file (--automation); without it only in-process clients exist (tests).
		bool Listen = false;
		// --automation=<port>; 0: OS-assigned.
		uint16_t Port = 0;
		// The game's name (GameManifest::Name), reported by session.info and in the session file's projectPath.
		std::string GameName{};
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3I): the game's version and build label
		// (GameManifest::GameVersion, Label), reported by session.hello and session.info as the project's version and label.
		std::string GameVersion{};
		std::string GameLabel{};
		// Reported by session.info and in the session file.
		bool Headless = false;
		std::string RendererName = "none"; // "vulkan" or "none"
		// <UserData>/<Name>/Automation/Sessions (§13.2); required when Listen.
		std::filesystem::path SessionsDirectory{};
		// The Runtime's ViewportCapture (AutomationMethodContext::CaptureView); empty with --renderer none, which makes
		// viewport.screenshot Unsupported.
		std::function<Result<Image>(const RenderSnapshot& snapshot, const ViewportScreenshotRequest& request)> View{};
		// As AutomationServerSpecification::SystemErrors: the Runtime maps Vulkan errors like its frame-boundary catch.
		SystemErrorHandler SystemErrors{};
		// §4.2 step 3: the pump's budget per frame.
		std::chrono::microseconds PumpBudget{ 4000 };
		std::chrono::milliseconds WatchdogStallThreshold = DefaultWatchdogStallThreshold;
		// The game's asset manager (AutomationMethodContext::GetAssets: entity.bounds reads mesh bounds through it), a
		// documented back-reference that outlives the server; null makes entity.bounds Unsupported.
		AssetManager* Assets = nullptr;
		// The start scene's project-relative path (its reference path in Game.pak; empty: none). The SceneSummary of
		// scene.tree, ui.tree and session.info reports the reference path in Assets of the session's current scene asset
		// (PlaySession::GetCurrentSceneAsset: the start scene, a recording's or a replay's, or the one a Scene.Load named),
		// and this path when that asset has none (ADR 0038, friction F25).
		std::string ScenePath{};
		// As AutomationServerSpecification::WallClock: play.step's frame budget is measured with it; empty:
		// std::chrono::steady_clock::now. Tests script it.
		std::function<std::chrono::steady_clock::time_point()> WallClock{};
		// Main-thread snapshot of the host's timing/device/render observations; never renders or waits.
		std::function<StatsGetResult()> ReadHostStatistics{};
		// M12: the game's audio engine (AutomationMethodContext::GetAudioEngine: audio.stats), a documented back-reference that
		// outlives the server; null makes audio.stats Unsupported.
		AudioEngine* Audio = nullptr;
		// M13 application services. Borrowed state/captures outlive the server. A successful restart replaces
		// the current session and returns its new borrowed pointer; failures leave the old pointer valid.
		ScriptErrorStream* ScriptErrors = nullptr;
		std::function<Result<PlaySession*>(const PlayStartOptions& options, bool restart)> StartRecordingSession{};
		std::function<Result<PlaySession*>(const ReplayHeader& header)> RestartForReplay{};
		std::function<void(uint64_t sessionSerial)> ReleaseReplayInput{};
		std::function<Result<ReplayHeader>()> DescribeReplayHeader{};
		std::function<Result<AssetRef<ReplayData>>(std::string_view path)> LoadReplay{};
		std::function<Result<std::string>(std::string_view path)> ValidateReplayOutput{};
		std::function<Result<std::string>(std::string_view path, const ReplayDocument& document)> WriteReplay{};
	};

	// Main thread only (its ProtocolServer's I/O thread is internal); not copyable or movable.
	class RuntimeAutomationServer
	{
	public:
		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class RuntimeAutomationServer;
		};

		// Use Create.
		explicit RuntimeAutomationServer(ConstructionKey key);
		// Stops the transport, cancels every pending operation and removes the session file.
		~RuntimeAutomationServer();

		RuntimeAutomationServer(const RuntimeAutomationServer&) = delete;
		RuntimeAutomationServer& operator=(const RuntimeAutomationServer&) = delete;

		// Builds the method registry over `registry` (on which RegisterAutomationSharedTypes and RegisterSharedMethodTypes
		// ran before it froze: the Runtime's EngineContextSpecification::RegisterTypes), the Dispatcher and, with Listen, the
		// transport and the session file. `registry`, `events`, `vfs` (user:// for output files) and `session` are documented
		// back-references that outlive the server. The session may be replaced by the specification's restart callbacks;
		// each callback returns the replacement's pointer and preserves the original on failure.
		// Errors: those of GenerateAuthToken, ProtocolServer::Start (AlreadyExists for
		// a port in use) and SessionFile::Write, with nothing left running.
		[[nodiscard]] static Result<Scope<RuntimeAutomationServer>> Create(const TypeRegistry& registry, EventLog& events, VirtualFileSystem& vfs,
			PlaySession& session, const RuntimeAutomationServerSpecification& specification);

		// The frame's automation work at the safe point (§4.2 step 3), as AutomationServer::Pump.
		void Pump();

		// The bound TCP port; 0 without Listen.
		[[nodiscard]] uint16_t GetPort() const;
		[[nodiscard]] const MethodRegistry& GetMethods() const;
		// session.shutdown's request: the exit code the Runtime ends with after the current frame.
		[[nodiscard]] std::optional<int> GetShutdownRequest() const;
		// The watchdog whose phase a Busy answer reports; the Runtime sets its script phase from the play session (§13.2).
		[[nodiscard]] Watchdog& GetWatchdog();

		// In-process clients for the C++ tests, as AutomationServer's.
		[[nodiscard]] ClientId ConnectInProcess(std::string name);
		void DisconnectInProcess(ClientId client);
		void SubmitInProcess(ClientId client, RpcRequest request);
		[[nodiscard]] std::vector<Json> TakeInProcessResponses(ClientId client);
	private:
		// The registry, the Dispatcher, the ProtocolServer, the token, the session file, the clients, the back-references and
		// the shutdown request (RuntimeAutomationServer.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

}
