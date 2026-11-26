#pragma once

#include "EditorCore/Automation/EditorAutomationControls.h"
#include "EditorCore/Automation/ScreenshotMethods.h"
#include "EditorCore/Automation/ShaderMethods.h"
#include "Engine/Automation/Methods/StatsMethods.h"
#include "Engine/Automation/Protocol/Dispatcher.h"
#include "Engine/Automation/Protocol/JsonRpc.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Automation/Protocol/Watchdog.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The editor's automation server (Architecture §13.1, §13.2): the protocol (ProtocolServer, Dispatcher, MethodRegistry)
// hosted on the editor state. It runs with --automation or --headless (and, from M10, with the "Allow AI automation"
// preference); it does not exist in Dist builds (EditorCore has no Dist configuration).

namespace Engine {

	class Autosave;
	class EditorContext;

	struct AutomationServerSpecification
	{
		// Listen on TCP 127.0.0.1 and write the session file. EditorApp sets it from
		// EditorLaunchOptions::ListensForAutomation: --automation, or --headless unless the run is one-shot (--batch,
		// --upgrade, --dump-reference), so no MCP bridge can attach to a batch or upgrade run. Without it only in-process
		// clients exist (--batch, --upgrade, the Tests).
		bool Listen = false;
		// False for one-shot launches: the UI preference must never start a listener during batch/upgrade/reference work.
		// Listen remains explicit launch intent; changing the preference never overwrites it.
		bool PreferenceListeningAllowed = true;
		// --automation=<port>; 0: OS-assigned.
		uint16_t Port = 0;
		// --automation-test-hooks: register the debug.* methods.
		bool TestHooks = false;
		// Reported by session.info and in the session file.
		bool Headless = false;
		std::string RendererName = "none"; // "vulkan" or "none" (--renderer, RendererModeToCommandLine)
		// --headless-game-view (EditorLaunchOptions::HeadlessGameView): the headless editor renders its Game view every frame.
		// Reported by session.info (ADR 0038, friction F15).
		bool HeadlessGameView = false;
		// The captures behind viewport.screenshot and editor.screenshot, which the editor injects when it has a
		// GraphicsDevice (ScreenshotMethods.h); empty with --renderer none, which makes both methods Unsupported.
		ScreenshotCaptures Screenshots{};
		// Optional borrowed recovery service, bound to this server's EditorContext and outliving the server.
		// project.open with an available recovery and recover=true requires it (Unsupported otherwise).
		// The host retains ownership and performs publication, explicit-save cleanup and the Reset close handshake.
		// Requests use it only on the main thread; a missing service never silently drops recovery identity.
		Autosave* AutosaveService = nullptr;
		// The Dispatcher's handler of a std::system_error escaping a method (DispatcherSpecification::SystemErrors): with a
		// device the editor maps Vulkan errors like the frame-boundary catch (RaiseVulkanError). Empty: like any exception.
		SystemErrorHandler SystemErrors{};
		// <UserData>/<AppName>/Automation/Sessions (§13.2); required when Listen.
		std::filesystem::path SessionsDirectory{};
		// The repository root for docs.get (.claude/skills, Docs/Reference); empty: docs.get is Unsupported. The editor
		// passes ENGINE_REPO_ROOT in development builds.
		std::filesystem::path DocsRoot{};
		// The repository's bin directory for project.export (ExportSpecification::BinaryRoot: the target configuration's
		// Runtime and shaders, §14.2; M7). The editor passes ENGINE_REPO_ROOT/bin; empty: project.export is Unsupported.
		std::filesystem::path ExportBinaryRoot{};
		// M15 (§13.4; ADR 0024 decision 3): Editor --export-root, the absolute directory project.export writes under instead
		// of <Project>/Build/ (ExportSpecification::ExportRoot); empty: under the project.
		std::filesystem::path ExportRoot{};
		// §4.2 step 3: "AutomationServer::Pump(budget 4 ms)".
		std::chrono::microseconds PumpBudget{ 4000 };
		std::chrono::milliseconds WatchdogStallThreshold = DefaultWatchdogStallThreshold;
		// How often Pump tries again to rewrite a session file whose rewrite failed (on Windows, replacing it fails while a
		// client such as engine_client.list_sessions has it open), so the file always comes to name the open project.
		std::chrono::milliseconds SessionFileRetryInterval{ 1000 };
		// The main thread's wall clock of the methods (AutomationMethodContext::GetWallClockTime: play.step's frame budget);
		// empty: std::chrono::steady_clock::now. Tests script it.
		std::function<std::chrono::steady_clock::time_point()> WallClock{};
		// Main-thread owned copy of host timing and displayed-view observations. No waits, rendering or mutation.
		// Empty: no rendered samples. EditorMethodContext adds current CPU/entity/body/audio/device counts.
		std::function<StatsGetResult()> ReadHostStatistics{};
		// Test-hooks-only, main-thread request to queue device loss after the host's next autosave publication. The
		// callback only queues intent, never renders, loses the device or writes recovery inside method dispatch. Captured
		// host state outlives the server. Empty, or RendererName == "none", makes debug.deviceLost Unsupported.
		// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decision 30): `unrecoverable` is debug.deviceLost's: the host then
		// also makes the recovery fail (GpuDiagnostics::InjectUnrecoverableDeviceLoss).
		std::function<Status(bool unrecoverable)> QueueDeviceLost{};
		// M18 (R-SHR; Docs/Decisions/0029-m18-contract.md decision 3): shaders.reload's reload of the editor's scene renderer
		// pipelines (SceneRendererPipelines::ReloadShaders, then their count and generation), injected by the editor when it
		// has a GraphicsDevice and called on the main thread between frames. Empty (and with --renderer none): shaders.reload
		// is Unsupported.
		std::function<Result<ShadersReloadResult>()> ReloadShaders{};
	};

	// One connected client, for session.info and the AutomationPanel (M10).
	struct AutomationClientInfo
	{
		ClientId Id = NoClient;
		std::string Name{};
		std::string Version{};
		bool InProcess = false;
	};

	// The server. Main thread only (its ProtocolServer's I/O thread is internal); not copyable or movable.
	//
	// As the protocol's IMethodHost (Dispatcher.h) it:
	//   - in CheckAvailability refuses every method but those AvailableInLauncher while no project is open (InvalidState
	//     "no project open; call project.create or project.open", §12.1), before the params are read;
	//   - creates EditorMethodContexts;
	//   - in AdmitRequest refuses, in this order: what a running test run does not admit (EditorContext::
	//     CheckTestRunAdmission); then, for a request with a scene target (M20, Docs/Decisions/0031-m20-contract.md decision
	//     16; RequestOptions::Scene), resolves it (EditorMethodContext::ResolveSceneTarget, whose error is the response) and
	//     opens an EditorSceneTargetScope on it, so every check below, the handler, its commands and "_meta" address that
	//     scene; Mutates methods in a read-only editor unless the call is a dry run (PermissionDenied "the editor is
	//     read-only (--read-only)"); with the DenyMutations policy, Mutates methods and the requests that would discard an
	//     open scene's unsaved changes, unless the call is a dry run (PermissionDenied): scene.close {discardChanges} of a
	//     dirty addressed scene, scene.open {discardChanges} without keepOpen that replaces a dirty active scene or, with
	//     reload, reads a dirty open scene again, and session.shutdown {force} without save while any open scene is dirty; a
	//     stale ifRevision, compared with EditorContext::GetRevision of the addressed scene (Conflict, data.currentRevision);
	//     then, for a dry run, opens an EditorDryRunScope (a copy of the addressed scene) that the context holds;
	//   - in EnterInvocation sets the write attribution {method, request id, client name, transcript line} on the
	//     EditorContext and opens its asset refresh scope (EditorContext::BeginAssetRefreshScope), and in LeaveInvocation
	//     closes the scope and clears the attribution;
	//   - in FinishRequest closes the request's dry run, records the response's MetaState while the request's scene target
	//     scope is still open, then closes the scope; a request that closed the scene it addressed (scene.close) records it
	//     after the scope closes, so "_meta" reports the now active scene;
	//   - reports MetaState from EditorContext::GetRevision, the dirty flag and the history of the addressed scene: the
	//     record of the last FinishRequest until the next request starts (the Dispatcher's Started event), the live state
	//     otherwise, so a response refused before admission reports the active scene;
	//   - writes offloaded results to project://Library/Automation/Out/ (user://Automation/Out/ without a project or when
	//     read-only), named with its server tag (its process id and start time) and the next number of its one file
	//     sequence (ResultOffload.h), and removes them, and only them, when it is destroyed.
	// Method output files, such as screenshots and test reports, go to the same directory with the same sequence
	// (WriteOutputFile), so no file of the server ever replaces another.
	// As the requests' IAssetReferenceResolver (MethodRegistry.h convention 13) it resolves the readable spellings of asset
	// references in params through the editor's asset manager, refreshing first for a project path, once per invocation
	// and again after a write (§7.3, EditorContext::RefreshProjectAssets), and checks the asset's type against the field's.
	// On a client's disconnect it removes the client from the Dispatcher (cancelling its pending operations) and appends one
	// AutomationClientDisconnected event (§13.2).
	class AutomationServer final : private IMethodHost, private IAssetReferenceResolver
	{
	public:
		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class AutomationServer;
		};

		// Use Create.
		AutomationServer(ConstructionKey key, EditorContext& editor, const AutomationServerSpecification& specification);
		// Stops the transport, cancels every pending operation and removes the session file.
		~AutomationServer() override;

		AutomationServer(const AutomationServer&) = delete;
		AutomationServer& operator=(const AutomationServer&) = delete;

		// Builds the method registry (RegisterEditorMethods, then Freeze) over the editor's type registry and the Dispatcher;
		// with Listen, generates the token, starts the ProtocolServer and writes the session file. `editor` is a documented
		// back-reference that outlives the server. Errors: those of GenerateAuthToken, ProtocolServer::Start (AlreadyExists for
		// a port in use) and SessionFile::Write, with nothing left running.
		[[nodiscard]] static Result<Scope<AutomationServer>> Create(EditorContext& editor, const AutomationServerSpecification& specification);

		// The frame's automation work at the safe point (§4.2 step 3), on the main thread: heartbeat and phase "Pump" on the
		// watchdog; client events (Connected: Dispatcher::AddClient; Disconnected: RemoveClient and the event); queued TCP
		// requests into the Dispatcher; Dispatcher::Pump(PumpBudget); responses to their clients (TCP sends, in-process queues);
		// and a rewrite of the session file when the open project changed since the last write.
		void Pump();

		// The bound TCP port; 0 without Listen.
		[[nodiscard]] uint16_t GetPort() const;
		// Main-thread controls. Policy applies only to Agent requests, including actual write boundaries.
		[[nodiscard]] EditorAutomationPolicy GetEditorPolicy() const;
		void SetEditorPolicy(const EditorAutomationPolicy& policy);
		// At most 256 requests, newest first; elapsed times use Specification.WallClock.
		[[nodiscard]] std::vector<EditorRequestActivity> GetRecentRequestActivity() const;
		// Transactional preference-owned listener. Explicit launch intent and one-shot exclusion take precedence.
		// Startup failure leaves the previous listener/session intact; in-process clients remain connected.
		// Does not persist preferences; EditorAutomationControls owns that transaction.
		[[nodiscard]] Status SetPreferenceListening(bool allowed);
		[[nodiscard]] const MethodRegistry& GetMethods() const { return m_Methods; }
		[[nodiscard]] const AutomationServerSpecification& GetSpecification() const { return m_Specification; }
		[[nodiscard]] EditorContext& GetEditor() const { return *m_Editor; }
		[[nodiscard]] Watchdog& GetWatchdog() { return m_Watchdog; }
		// The asset reference resolver of convention 13 (MethodRegistry.h), which every EditorMethodContext of this server
		// returns.
		[[nodiscard]] IAssetReferenceResolver& GetAssetReferenceResolver() { return *this; }

		// The connected clients (TCP after session.hello, and in-process ones), by id.
		[[nodiscard]] std::vector<AutomationClientInfo> GetClients() const;

		// In-process clients (--batch, --upgrade, the Tests): a new client named `name` ("batch", "cli", "test") whose requests
		// run through the same Dispatcher as TCP requests, so in-process tests exercise the real dispatch path (§15.2
		// "an in-process round trip for every method"). No handshake. With options.OffloadLargeResults false its results stay
		// inline whatever their size (BatchRunner, whose "$ref" substitution reads them); with options.Progress its responses
		// are preceded by the $/progress notifications of its pending operations (Dispatcher::AddClient). TCP clients get
		// both.
		[[nodiscard]] ClientId ConnectInProcess(std::string name, DispatcherClientOptions options = {});
		// Removes the client like a TCP disconnect (pending operations cancelled, AutomationClientDisconnected appended).
		void DisconnectInProcess(ClientId client);
		// Queues a request of an in-process client (asserted); it runs at the next Pump.
		void SubmitInProcess(ClientId client, RpcRequest request);
		// The responses for an in-process client since the last call, in completion order, with its $/progress notifications
		// when it asked for them.
		[[nodiscard]] std::vector<Json> TakeInProcessResponses(ClientId client);

		// Writes a method's output file, such as a screenshot's PNG or a test report, as "<serverTag>-<sequence>.<extension>"
		// (MakeOffloadFileName: the sequence counts every file this server writes there, offloaded results included, from
		// 1, as at least 8 digits) into the directory of offloaded results (project://Library/Automation/Out/, or
		// user://Automation/Out/ without a writable project), and returns its absolute native path, which results name like
		// offloaded ones. `extension` is lowercase letters and digits without the dot ("png"). The file is created, never
		// replaced (AlreadyExists, with no backup made). Unlike offloaded results, output files outlive the server, so the
		// screenshots of a --batch run and the reports of a test run can be read after it exits; the first write of a later
		// server to the directory removes them with the other leftovers of servers that are gone. Method output is not
		// project content, so the DenyMutations policy allows it, as it does offloaded results. Errors: AlreadyExists, and
		// those of the VFS writes.
		[[nodiscard]] Result<std::string> WriteOutputFile(std::string_view extension, std::span<const std::byte> bytes);

		// M19 (Docs/Decisions/0030-m19-contract.md decision 9, A-SHOTS): as WriteOutputFile, into the kept-files directory
		// (project://Library/Automation/Kept/, or user://Automation/Kept/ without a writable project), with the same naming and
		// the same per-server sequence. No server removes a kept file: neither the first write's removal of the files of
		// servers that are gone nor a shutdown touches Kept/ (the screenshot methods' keep: true). Errors: AlreadyExists, and
		// those of the VFS writes.
		[[nodiscard]] Result<std::string> WriteKeptFile(std::string_view extension, std::span<const std::byte> bytes);
	private:
		[[nodiscard]] Status CheckAvailability(const MethodDescriptor& method) const override;
		[[nodiscard]] Scope<MethodContext> CreateContext(MethodRequest request) override;
		[[nodiscard]] Status AdmitRequest(MethodContext& context) override;
		void EnterInvocation(MethodContext& context) override;
		void LeaveInvocation(MethodContext& context) override;
		void FinishRequest(MethodContext& context) override;
		[[nodiscard]] MetaState GetMetaState() const override;
		[[nodiscard]] Result<std::string> WriteOffloadedResult(std::string_view text) override;
		[[nodiscard]] Result<UUID> ResolveAssetReference(std::string_view reference, std::string_view assetTypeName) override;
	private:
		// The Dispatcher, the ProtocolServer, the token, the session file path, the server tag, the clients with their
		// names and versions, the in-process response queues, the project the session file last named, the file sequence
		// and the offloaded results written (AutomationServer.cpp).
		struct State;
	private:
		EditorContext* m_Editor = nullptr; // documented back-reference: outlives the server
		AutomationServerSpecification m_Specification;
		Watchdog m_Watchdog;
		MethodRegistry m_Methods; // over the editor's type registry; filled and frozen by Create
		Scope<State> m_State;
	};

}
