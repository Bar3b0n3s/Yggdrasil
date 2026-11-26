#include "EditorPCH.h"
#include "EditorCore/Automation/AutomationServer.h"

#include "EditorCore/Automation/EditorMethodContext.h"
#include "EditorCore/Automation/Private/AssetMethodSupport.h"
#include "EditorCore/Automation/RegisterMethods.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "Engine/Asset/AssetReference.h"
#include "Engine/Asset/AssetType.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Automation/Protocol/Handshake.h"
#include "Engine/Automation/Protocol/ProtocolServer.h"
#include "Engine/Automation/Protocol/ResultOffload.h"
#include "Engine/Automation/Protocol/SessionFile.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Platform/Process.h"
#include "Engine/Session/PlaySession.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <format>
#include <map>
#include <optional>

// Client ids. The Dispatcher keys its clients by id, and TCP connections (numbered by the ProtocolServer) and in-process
// callers (numbered here) must never collide, so the server gives every client its own id and maps TCP connections onto
// them.
//
// Offloaded results. A writable project keeps them in project://Library/Automation/Out/ (gitignored, §2.1); without a
// project, and for read-only editors, which write nothing under the project, they go to user://Automation/Out/. The
// response names the file's absolute native path (ADR 0008 decision 22): the project root is known, and user://Automation is
// the parent of the sessions directory (<UserData>/<AppName>/Automation, §13.2). A server without a sessions directory (an
// in-process server of the Tests) names the user:// path instead, the only one it knows.
//
// Offloaded results are transient: an agent reads one right after its response. Output files (WriteOutputFile:
// screenshots, test.run's JSON and JUnit reports) share the directories, and every file this server writes there takes the
// next number of one sequence (ResultOffload.h), so an offloaded result never replaces a report. Files are created, never
// replaced, so no ".bak" backup appears there. So that the directories do not grow without bound, the first write to a
// directory removes every file of a server whose process no longer runs (crashed editors; the process id is the first part
// of the server tag; ParseOffloadFileProcessId), and the destructor removes the offloaded results this server wrote, and
// only those: its output files stay, so a --batch run's screenshots and a test run's reports outlive it, until the first
// write of a later server removes them like any other leftover.
//
// Kept files (WriteKeptFile: the screenshots' keep, Docs/Decisions/0030-m19-contract.md decision 9) go to
// project://Library/Automation/Kept/ for a writable project and to user://Automation/Kept/ otherwise, named from the same
// sequence and created exclusively like output files, and named in responses the same way. No server ever removes a
// file there: neither the first write's pruning nor a destructor touches Kept/, so a kept screenshot outlives every later
// session until the user removes it (the one automation output §13.4's bounded output does not bound).

namespace Engine {

	namespace Utils {

		// The kept-files directory of a writable project (gitignored with Library/, §2.1), and its user:// counterpart.
		constexpr std::string_view KeptDirectory = "Library/Automation/Kept";
		constexpr std::string_view UserKeptDirectory = "Automation/Kept";

		[[nodiscard]] static Status RemoveUtilityAutomationSession(const std::filesystem::path& directory)
		{
			const auto path = SessionFile::GetPath(directory, Process::GetCurrentId());
			std::error_code error;
			const auto status = std::filesystem::symlink_status(path, error);
			if (error == std::errc::no_such_file_or_directory)
				return {};
			if (error || status.type() == std::filesystem::file_type::directory)
				return MakeError(ErrorCode::Io, "cannot remove automation session file '{}': {}", FileSystem::PathToUtf8(path), error ? error.message() : "the path is a directory");
			// Session discovery owns one file. Never recursively remove a directory substituted at its path.
			static_cast<void>(std::filesystem::remove(path, error));
			if (error)
				return MakeError(ErrorCode::Io, "cannot remove automation session file '{}': {}", FileSystem::PathToUtf8(path), error.message());
			return {};
		}

		// Whether a request that is not flagged Mutates would still drop an open scene's unsaved changes and its undo history
		// (M20, Docs/Decisions/0031-m20-contract.md decision 14: the scene each request would discard, not the active scene
		// alone): scene.close {discardChanges} of the addressed scene (its scene target's, else the active one), scene.open
		// {discardChanges} without keepOpen of the scene it replaces (the active one, or with reload the open scene at its
		// path), and session.shutdown {force} without save of every open scene. Only the params it needs are read; malformed
		// ones are left to the handler's validation.
		[[nodiscard]] static bool DiscardsUnsavedScene(const EditorContext& editor, const EditorMethodContext& context)
		{
			const JsonReader reader(context.GetParams());
			const auto flag = [&reader](std::string_view name)
			{
				return reader.ReadMember<bool>(name).value_or(false);
			};
			const bool addressedDirty = editor.HasScene() && editor.IsSceneDirty();
			const std::string& method = context.GetMethod().Specification.Name;
			if (method == "scene.close")
				return flag("discardChanges") && addressedDirty;
			if (method == "scene.open")
			{
				if (!flag("discardChanges") || flag("keepOpen"))
					return false;
				std::optional<VfsPath> path;
				if (const Result<std::string> text = reader.ReadMember<std::string>("path"); text.has_value())
				{
					if (Result<VfsPath> resolved = context.ResolveProjectPath(*text, "/path", ".scene"); resolved.has_value())
						path = std::move(*resolved);
				}
				const bool isActivePath = path.has_value() && editor.HasScene() && editor.GetScenePath() == path;
				const OpenSceneId reloaded = flag("reload") && path.has_value() && !isActivePath ? editor.FindOpenScene(*path) : NoOpenScene;
				if (reloaded == NoOpenScene)
					return addressedDirty;
				const Result<OpenSceneInfo> info = editor.DescribeOpenScene(reloaded);
				return info.has_value() && info->Dirty;
			}
			if (method == "session.shutdown")
				return flag("force") && !flag("save") && (addressedDirty || editor.IsAnySceneDirty());
			return false;
		}

		// The state "_meta" reports (§13.4): the addressed scene's revision, dirty flag, undo label and SceneChangedOnDisk, never
		// the play copy's, with the play session's state and tick.
		[[nodiscard]] static MetaState ReadMetaState(const EditorContext& editor)
		{
			MetaState state;
			state.Revision = editor.GetRevision();
			state.Dirty = editor.HasScene() && editor.IsSceneDirty();
			state.UndoLabel = editor.HasScene() ? editor.GetHistory().GetUndoLabel() : std::string();
			state.PlayState = editor.GetPlay().GetPlayStateName();
			state.Tick = editor.GetPlay().GetTick();
			state.SceneChangedOnDisk = editor.IsSceneChangedOnDisk();
			return state;
		}

		// Removes the files of `directory` whose names `selects` accepts, logging failures (a file another process removed
		// meanwhile is not one).
		template<typename Predicate>
		static void RemoveOffloadFiles(VirtualFileSystem& vfs, const VfsPath& directory, Predicate&& selects)
		{
			const Result<std::vector<VfsEntry>> entries = vfs.List(directory, false);
			if (!entries)
			{
				if (entries.error().GetCode() != ErrorCode::NotFound)
					ENGINE_WARN("Could not list the offloaded automation results in '{}': {}", directory.ToString(), entries.error().ToString());
				return;
			}
			for (const VfsEntry& entry : *entries)
			{
				if (entry.Info.IsDirectory || !selects(entry.Path.GetFileName()))
					continue;
				const Status removed = vfs.Remove(entry.Path);
				if (!removed && removed.error().GetCode() != ErrorCode::NotFound)
					ENGINE_WARN("Could not remove the offloaded automation result '{}': {}", entry.Path.ToString(), removed.error().ToString());
			}
		}

	}

	struct AutomationServer::State
	{
		struct ClientRecord
		{
			std::string Name{};
			std::string Version{};
			bool InProcess = false;
			ClientId Connection = NoClient; // the ProtocolServer's id of a TCP client
		};

		Scope<Dispatcher> Calls;
		Scope<ProtocolServer> Transport;
		EditorAutomationPolicy Policy{};
		bool PreviousMutationPolicy = false;
		struct RequestActivity
		{
			uint64_t Sequence = 0;
			std::chrono::steady_clock::time_point Started{};
			EditorRequestActivity Entry{};
		};
		std::deque<RequestActivity> Activity{};
		std::string Token{};
		std::string ServerTag{}; // MakeOffloadServerTag of the process id and start time
		std::string StartedAt{}; // SessionFile::FormatUtcTimestamp of the start time
		std::map<ClientId, ClientRecord> Clients{};
		std::map<ClientId, ClientId> Connections{}; // ProtocolServer id -> client id
		std::map<ClientId, std::vector<Json>> InProcessResponses{};
		ClientId NextClientId = 1;
		bool SessionFileWritten = false;
		std::optional<std::string> SessionProject{};       // the projectPath the session file names
		std::optional<std::string> FailedSessionProject{}; // the projectPath of the last failed rewrite, reported once
		std::chrono::steady_clock::time_point NextSessionFileAttempt{};
		// The offload directories this server wrote to, each pruned of the files of servers that are gone when first used.
		std::vector<VfsPath> OffloadDirectories{};
		// The one sequence of every file name this server writes to them, offloaded results and output files alike.
		uint64_t NextFileSequence = 1;
		// The offloaded results this server wrote, which the destructor removes.
		std::vector<VfsPath> OffloadedFiles{};
		// The dry run of the request being served: dry runs are never pending, so at most one is open, from AdmitRequest to
		// FinishRequest of the request that opened it.
		Scope<EditorDryRunScope> DryRun;
		const MethodContext* DryRunRequest = nullptr;
		// The scene target of the request being served (M20, decision 16): a method that takes one is never pending, so at
		// most one is open, from AdmitRequest to FinishRequest of the request that opened it.
		Scope<EditorSceneTargetScope> SceneTarget;
		const MethodContext* SceneTargetRequest = nullptr;
		// "_meta" of the request that finished last, recorded while its scene target was still open; cleared when the next
		// request starts (GetMetaState).
		std::optional<MetaState> FinishedMeta{};

		// Removes `client` like a disconnect: its pending operations are cancelled and one AutomationClientDisconnected
		// event is appended (§13.2 "Disconnect").
		void RemoveClient(ClientId client, EditorContext& editor);
		// Writes the session file when the project it names changed since the last successful write (or it was never
		// written). A failed write is tried again at most once per specification.SessionFileRetryInterval and reported once per project:
		// the error is returned for the first failure only.
		[[nodiscard]] Status WriteSessionFileIfChanged(const EditorContext& editor, const AutomationServerSpecification& specification,
			std::chrono::steady_clock::time_point now);
		// Removes the offloaded results this server wrote; its output files stay.
		void RemoveOwnOffloadFiles(VirtualFileSystem& vfs) const;
		// The directory of offloaded results and output files for the editor's state (project://Library/Automation/Out/ for a
		// writable project, user://Automation/Out/ otherwise), pruned of the files of servers that are gone when this server
		// first uses it, and created.
		[[nodiscard]] Result<VfsPath> PrepareOutputDirectory(EditorContext& editor);
		// The kept-files directory for the editor's state (project://Library/Automation/Kept/ for a writable project,
		// user://Automation/Kept/ otherwise), created and never pruned.
		[[nodiscard]] static Result<VfsPath> PrepareKeptDirectory(EditorContext& editor);
		// Creates the next file of this server's sequence with `extension` in `directory` and returns it; AlreadyExists when
		// that name exists (it is never replaced). The number is used up even when the write fails, so a later write never
		// meets the same name.
		[[nodiscard]] Result<VfsPath> CreateSequencedFile(EditorContext& editor, const VfsPath& directory, std::string_view extension, std::span<const std::byte> bytes);
		// CreateSequencedFile in PrepareOutputDirectory's directory.
		[[nodiscard]] Result<VfsPath> CreateOutputFile(EditorContext& editor, std::string_view extension, std::span<const std::byte> bytes);
		// The absolute native path of `file`, a file in PrepareOutputDirectory's or PrepareKeptDirectory's directory, which
		// responses name (see the file comment).
		[[nodiscard]] static std::string GetOutputPath(const EditorContext& editor, const AutomationServerSpecification& specification,
			const VfsPath& file);
	};

	AutomationServer::AutomationServer(ConstructionKey /*key*/, EditorContext& editor, const AutomationServerSpecification& specification)
		: m_Editor(&editor), m_Specification(specification), m_Watchdog(specification.WatchdogStallThreshold, std::chrono::steady_clock::now()), m_Methods(editor.GetTypeRegistry()), m_State(CreateScope<State>())
	{
		m_State->PreviousMutationPolicy = editor.AreAgentMutationsDenied();
		m_State->Policy.DenyMutations = m_State->PreviousMutationPolicy;
	}

	AutomationServer::~AutomationServer()
	{
		// No new requests, then every pending operation is cancelled while the editor still exists, then the session file goes.
		if (m_State->Transport != nullptr)
			m_State->Transport->Stop();
		m_State->Calls.reset();
		m_Editor->GetPlay().ClearPhaseMarker(m_Watchdog);
		m_Editor->SetAgentMutationsDenied(m_State->PreviousMutationPolicy);
		m_State->Transport.reset();
		m_State->RemoveOwnOffloadFiles(m_Editor->GetVfs());
		if (m_State->SessionFileWritten)
		{
			const Status removed = Utils::RemoveUtilityAutomationSession(m_Specification.SessionsDirectory);
			if (!removed)
				ENGINE_WARN("Could not remove the automation session file: {}", removed.error().ToString());
		}
	}

	Result<Scope<AutomationServer>> AutomationServer::Create(EditorContext& editor, const AutomationServerSpecification& specification)
	{
		Scope<AutomationServer> server = CreateScope<AutomationServer>(ConstructionKey(), editor, specification);
		RegisterEditorMethods(server->m_Methods, EditorMethodOptions{ .TestHooks = specification.TestHooks });
		server->m_Methods.Freeze();

		const std::chrono::system_clock::time_point started = std::chrono::system_clock::now();
		const int64_t startSeconds = std::chrono::floor<std::chrono::seconds>(started.time_since_epoch()).count();
		State& state = *server->m_State;
		state.ServerTag = MakeOffloadServerTag(Process::GetCurrentId(), startSeconds);
		state.StartedAt = SessionFile::FormatUtcTimestamp(started);
		IMethodHost& host = *server;
		AutomationServer* const owner = server.get(); // captured back-reference; the server owns the dispatcher
		state.Calls = CreateScope<Dispatcher>(server->m_Methods, host, Log::GetRingBuffer(), &server->m_Watchdog,
			DispatcherSpecification{
				.SystemErrors = specification.SystemErrors,
				.RequestObserver = [owner](const DispatcherRequestEvent& event)
		{
			State& current = *owner->m_State;
			const auto now = owner->m_Specification.WallClock ? owner->m_Specification.WallClock() : std::chrono::steady_clock::now();
			if (event.Phase == DispatcherRequestPhase::Started)
			{
				// The previous request's "_meta" record ends here: a response refused before admission reports the live state.
				current.FinishedMeta.reset();
				current.Activity.push_front(State::RequestActivity{
					.Sequence = event.Sequence,
					.Started = now,
					.Entry = { .Client = event.Request.ClientName, .Method = event.Request.Method, .RequestId = event.Request.Id.dump() } });
				if (current.Activity.size() > 256)
					current.Activity.pop_back();
				return;
			}
			const auto found = std::ranges::find(current.Activity, event.Sequence, &State::RequestActivity::Sequence);
			if (found == current.Activity.end())
				return; // an old pending request may have aged out of the bounded view
			found->Entry.Completed = true;
			found->Entry.Failed = event.Phase != DispatcherRequestPhase::Succeeded;
			found->Entry.DurationMilliseconds = std::max(0.0, std::chrono::duration<double, std::milli>(now - found->Started).count());
		},
				.RequestAdmission = [owner](const RequestInfo& request) -> std::optional<DispatcherRequestRejection>
		{
			if (!owner->m_State->Policy.Paused || request.Method == "session.info" || request.Method == "session.hello"
				|| request.Method == "session.shutdown" || request.Method == "rpc.discover")
				return std::nullopt;
			return DispatcherRequestRejection{ .Code = RpcErrorCode::Busy, .Failure = Error(ErrorCode::InvalidState, "agent automation is paused") };
		} });

		// §13.2: a stalled play session's Busy answer names the running gameplay script entry.
		editor.GetPlay().SetPhaseMarker(server->m_Watchdog);
		ENGINE_TRY(server->SetPreferenceListening(false));
		return server;
	}

	void AutomationServer::Pump()
	{
		m_Watchdog.Heartbeat(std::chrono::steady_clock::now());
		const WatchdogPhaseScope phase(&m_Watchdog, "Pump");
		State& state = *m_State;

		if (state.Transport != nullptr)
		{
			// Requests before events: a request's Connected was queued before it, so the events taken next hold it, and a
			// request whose client disconnected meanwhile is dropped (ProtocolServer.h).
			std::vector<InboundRequest> requests = state.Transport->TakeRequests();
			const std::vector<ClientEvent> events = state.Transport->TakeClientEvents();
			for (const ClientEvent& event : events)
			{
				if (event.Kind != ClientEventKind::Connected)
					continue;
				const ClientId client = state.NextClientId++;
				state.Clients[client] = State::ClientRecord{ .Name = event.Name, .Version = event.Version, .InProcess = false, .Connection = event.Client };
				state.Connections[event.Client] = client;
				state.Calls->AddClient(client, event.Name, { .OffloadLargeResults = true, .Progress = true });
				ENGINE_INFO("Automation client '{}' {} connected ({})", event.Name, event.Version, client);
			}
			for (InboundRequest& request : requests)
			{
				const auto client = state.Connections.find(request.Client);
				if (client != state.Connections.end())
					state.Calls->Enqueue(client->second, std::move(request.Request));
			}
			for (const ClientEvent& event : events)
			{
				if (event.Kind != ClientEventKind::Disconnected)
					continue;
				const auto client = state.Connections.find(event.Client);
				if (client != state.Connections.end())
					state.RemoveClient(client->second, *m_Editor);
			}
		}

		for (OutboundMessage& message : state.Calls->Pump(m_Specification.PumpBudget))
		{
			const auto client = state.Clients.find(message.Client);
			if (client == state.Clients.end())
				continue;
			if (client->second.InProcess)
			{
				state.InProcessResponses[message.Client].push_back(std::move(message.Message));
				continue;
			}
			const Status sent = state.Transport->Send(client->second.Connection, message.Message);
			if (!sent && sent.error().GetCode() != ErrorCode::NotFound)
				ENGINE_WARN("Automation client '{}' ({}): {}", client->second.Name, message.Client, sent.error().GetMessageText());
		}

		if (state.Transport != nullptr)
		{
			const Status written = state.WriteSessionFileIfChanged(*m_Editor, m_Specification, std::chrono::steady_clock::now());
			if (!written)
				ENGINE_WARN("Could not rewrite the automation session file (tried again every {} ms): {}", m_Specification.SessionFileRetryInterval.count(),
					written.error().ToString());
		}
	}

	uint16_t AutomationServer::GetPort() const
	{
		return m_State->Transport != nullptr ? m_State->Transport->GetPort() : 0;
	}

	EditorAutomationPolicy AutomationServer::GetEditorPolicy() const
	{
		return m_State->Policy;
	}

	void AutomationServer::SetEditorPolicy(const EditorAutomationPolicy& policy)
	{
		m_State->Policy = policy;
		m_Editor->SetAgentMutationsDenied(policy.DenyMutations);
	}

	std::vector<EditorRequestActivity> AutomationServer::GetRecentRequestActivity() const
	{
		const auto now = m_Specification.WallClock ? m_Specification.WallClock() : std::chrono::steady_clock::now();
		std::vector<EditorRequestActivity> result;
		result.reserve(m_State->Activity.size());
		for (const State::RequestActivity& activity : m_State->Activity)
		{
			EditorRequestActivity entry = activity.Entry;
			if (!entry.Completed)
				entry.DurationMilliseconds = std::max(0.0, std::chrono::duration<double, std::milli>(now - activity.Started).count());
			result.push_back(std::move(entry));
		}
		return result;
	}

	Status AutomationServer::SetPreferenceListening(bool allowed)
	{
		State& state = *m_State;
		const bool listen = m_Specification.Listen || (allowed && m_Specification.PreferenceListeningAllowed);
		if (listen == (state.Transport != nullptr))
			return {};
		if (listen)
		{
			if (m_Specification.SessionsDirectory.empty())
				return MakeError(ErrorCode::InvalidArgument, "a listening automation server needs a sessions directory");
			ENGINE_TRY_ASSIGN(std::string token, GenerateAuthToken());
			ENGINE_TRY_ASSIGN(Scope<ProtocolServer> transport, ProtocolServer::Start({ .Port = m_Specification.Port, .Token = token }, m_Watchdog));
			const std::string project = m_Editor->HasProject() ? FileSystem::PathToUtf8(m_Editor->GetProject().GetProjectFile()) : std::string();
			const SessionFileContent content{
				.Pid = Process::GetCurrentId(),
				.Port = transport->GetPort(),
				.Token = token,
				.ProtocolVersionText = CurrentProtocolVersion.ToString(),
				.EngineVersionText = std::string(EngineVersionString),
				.ProjectPath = project,
				.Headless = m_Specification.Headless,
				.StartedAt = state.StartedAt
			};
			// Publish only once the socket and atomic session-file write both succeed. The local transport closes on failure.
			const Status published = SessionFile::Write(m_Specification.SessionsDirectory, content);
			if (!published)
				return MakeError(ErrorCode::Io, "cannot publish the automation listener: {}", published.error().ToString());
			state.Token = std::move(token);
			state.Transport = std::move(transport);
			state.SessionProject = project;
			state.SessionFileWritten = true;
			state.FailedSessionProject.reset();
			return {};
		}
		// A failed removal keeps the working listener and preference transaction intact.
		if (state.SessionFileWritten)
			ENGINE_TRY(Utils::RemoveUtilityAutomationSession(m_Specification.SessionsDirectory));
		state.Transport->Stop();
		std::vector<ClientId> disconnected;
		for (const auto& [client, record] : state.Clients)
		{
			if (!record.InProcess)
				disconnected.push_back(client);
		}
		for (const ClientId client : disconnected)
			state.RemoveClient(client, *m_Editor);
		state.Transport.reset();
		state.Token.clear();
		state.SessionProject.reset();
		state.FailedSessionProject.reset();
		state.SessionFileWritten = false;
		return {};
	}

	std::vector<AutomationClientInfo> AutomationServer::GetClients() const
	{
		std::vector<AutomationClientInfo> clients;
		clients.reserve(m_State->Clients.size());
		for (const auto& [id, record] : m_State->Clients)
			clients.push_back(AutomationClientInfo{ .Id = id, .Name = record.Name, .Version = record.Version, .InProcess = record.InProcess });
		return clients;
	}

	ClientId AutomationServer::ConnectInProcess(std::string name, DispatcherClientOptions options)
	{
		State& state = *m_State;
		const ClientId client = state.NextClientId++;
		state.Clients[client] = State::ClientRecord{ .Name = name, .Version = {}, .InProcess = true, .Connection = NoClient };
		state.InProcessResponses[client];
		state.Calls->AddClient(client, std::move(name), options);
		return client;
	}

	void AutomationServer::DisconnectInProcess(ClientId client)
	{
		const auto record = m_State->Clients.find(client);
		if (record == m_State->Clients.end() || !record->second.InProcess)
			return;
		m_State->RemoveClient(client, *m_Editor);
	}

	void AutomationServer::SubmitInProcess(ClientId client, RpcRequest request)
	{
		const auto record = m_State->Clients.find(client);
		ENGINE_ASSERT(record != m_State->Clients.end() && record->second.InProcess, "SubmitInProcess: {} is not an in-process client", client);
		if (record != m_State->Clients.end() && record->second.InProcess)
			m_State->Calls->Enqueue(client, std::move(request));
	}

	std::vector<Json> AutomationServer::TakeInProcessResponses(ClientId client)
	{
		std::vector<Json> responses;
		const auto queue = m_State->InProcessResponses.find(client);
		if (queue != m_State->InProcessResponses.end())
			responses.swap(queue->second);
		return responses;
	}

	Status AutomationServer::CheckAvailability(const MethodDescriptor& method) const
	{
		if (!m_Editor->HasProject() && !method.Specification.AvailableInLauncher)
			return MakeError(ErrorCode::InvalidState, "no project open; call project.create or project.open");
		return {};
	}

	Scope<MethodContext> AutomationServer::CreateContext(MethodRequest request)
	{
		return CreateScope<EditorMethodContext>(*m_Editor, *this, std::move(request));
	}

	Status AutomationServer::AdmitRequest(MethodContext& context)
	{
		const MethodSpecification& specification = context.GetMethod().Specification;
		// CreateContext makes every context of this server an EditorMethodContext.
		ENGINE_ASSERT(context.IsHostType(TypeKeyOf<EditorMethodContext>()), "'{}' runs without an editor method context", specification.Name);
		if (!context.IsHostType(TypeKeyOf<EditorMethodContext>()))
			return MakeError(ErrorCode::Unknown, "'{}' runs without an editor method context", specification.Name);
		const EditorMethodContext& editorContext = static_cast<const EditorMethodContext&>(context);
		// The rule UI actions share (EditorActions): while a test run owns the editor, only its observation subset.
		ENGINE_TRY(m_Editor->CheckTestRunAdmission(specification.Name, context.IsDryRun()));
		// M20 (decision 16): a scene target is addressed from here to FinishRequest, so the permission checks (the discard rule
		// reads the scene each request would discard), ifRevision, the dry run's copy, the handler and "_meta" all read it.
		if (context.GetOptions().Scene.has_value())
		{
			ENGINE_TRY_ASSIGN(const OpenSceneId scene, editorContext.ResolveSceneTarget());
			ENGINE_ASSERT(m_State->SceneTarget == nullptr, "A scene target is already open for another request");
			ENGINE_TRY_ASSIGN(m_State->SceneTarget, EditorSceneTargetScope::Begin(*m_Editor, scene));
			m_State->SceneTargetRequest = &context;
		}
		if (specification.Mutates && !context.IsDryRun() && m_Editor->IsReadOnly())
			return MakeError(ErrorCode::PermissionDenied, "the editor is read-only (--read-only): '{}' changes the project", specification.Name);
		if (specification.Mutates && !context.IsDryRun() && m_State->Policy.DenyMutations)
			return MakeError(ErrorCode::PermissionDenied, "agent mutations are disabled: '{}' changes the project", specification.Name);
		// Discarding the human's unsaved edits writes no file and runs no command, so no write boundary sees it.
		if (!context.IsDryRun() && m_State->Policy.DenyMutations && Utils::DiscardsUnsavedScene(*m_Editor, editorContext))
			return MakeError(ErrorCode::PermissionDenied, "agent mutations are disabled: '{}' would discard an open scene's unsaved changes", specification.Name);

		if (const std::optional<uint64_t> expected = context.GetOptions().IfRevision)
		{
			const uint64_t current = m_Editor->GetRevision();
			if (*expected != current)
			{
				context.SetErrorData("currentRevision", current);
				return std::unexpected(Error(ErrorCode::Conflict, std::format("the editor's revision is {}, not {}", current, *expected))
						.WithHint("read the current state again (its _meta.revision) and retry with that ifRevision"));
			}
		}

		if (context.IsDryRun())
		{
			ENGINE_ASSERT(m_State->DryRun == nullptr, "A dry run is already open for another request");
			ENGINE_TRY_ASSIGN(m_State->DryRun, EditorDryRunScope::Begin(*m_Editor));
			m_State->DryRunRequest = &context;
		}
		return {};
	}

	void AutomationServer::EnterInvocation(MethodContext& context)
	{
		const RequestInfo& request = context.GetRequest();
		m_Editor->SetWriteAttribution(WriteAttribution{
			.Method = request.Method,
			.RequestId = VariantValue(request.Id),
			.Client = request.ClientName,
			.TranscriptLine = request.TranscriptLine,
		});
		// The invocation's path-taking calls share one refresh of the project's assets (EditorContext::RefreshProjectAssets;
		// Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md decision 1 item 8).
		m_Editor->BeginAssetRefreshScope();
	}

	void AutomationServer::LeaveInvocation(MethodContext& /*context*/)
	{
		m_Editor->EndAssetRefreshScope();
		m_Editor->SetWriteAttribution(std::nullopt);
	}

	void AutomationServer::FinishRequest(MethodContext& context)
	{
		State& state = *m_State;
		if (state.DryRunRequest == &context)
		{
			state.DryRun.reset();
			state.DryRunRequest = nullptr;
		}
		const bool targeted = state.SceneTargetRequest == &context;
		// A request that closed the scene it addressed (scene.close) reports the now active scene in "_meta".
		if (targeted && m_Editor->FindScene(state.SceneTarget->GetScene()) == nullptr)
			state.SceneTarget.reset();
		state.FinishedMeta = Utils::ReadMetaState(*m_Editor);
		if (targeted)
		{
			state.SceneTarget.reset();
			state.SceneTargetRequest = nullptr;
		}
	}

	MetaState AutomationServer::GetMetaState() const
	{
		if (m_State->FinishedMeta.has_value())
			return *m_State->FinishedMeta;
		return Utils::ReadMetaState(*m_Editor);
	}

	Result<std::string> AutomationServer::WriteOffloadedResult(std::string_view text)
	{
		ENGINE_TRY_ASSIGN(const VfsPath file, m_State->CreateOutputFile(*m_Editor, OffloadExtension, std::as_bytes(std::span(text.data(), text.size()))));
		m_State->OffloadedFiles.push_back(file);
		return State::GetOutputPath(*m_Editor, m_Specification, file);
	}

	Result<UUID> AutomationServer::ResolveAssetReference(std::string_view reference, std::string_view assetTypeName)
	{
		// An engine path names a built-in, which the asset manager serves without a project; a project path needs one.
		if (!m_Editor->HasProject())
		{
			const Result<AssetReference> parsed = ParseAssetReference(reference);
			if (parsed.has_value() && parsed->Kind == AssetReferenceKind::ProjectPath)
				return MakeError(ErrorCode::InvalidState, "asset reference '{}' needs an open project", reference);
		}
		ENGINE_TRY_ASSIGN(const AssetHandle handle, Utils::ResolveAssetReference(*m_Editor, reference));
		const AssetType type = m_Editor->GetAssets().GetAssetType(handle);
		if (!assetTypeName.empty() && type != AssetType::None && AssetTypeToString(type) != assetTypeName)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("'{}' is a {}, not a {}", reference, AssetTypeToString(type), assetTypeName))
					.WithHint(std::format("give a {} asset; asset.list {{\"type\": \"{}\"}} lists them", assetTypeName, assetTypeName)));
		}
		return handle;
	}

	Result<std::string> AutomationServer::WriteOutputFile(std::string_view extension, std::span<const std::byte> bytes)
	{
		// Method output (screenshots, test reports) is not project content: like offloaded results, it stays available to
		// agents whose mutations are denied (EditorAutomationPolicy).
		ENGINE_TRY_ASSIGN(const VfsPath file, m_State->CreateOutputFile(*m_Editor, extension, bytes));
		return State::GetOutputPath(*m_Editor, m_Specification, file);
	}

	Result<std::string> AutomationServer::WriteKeptFile(std::string_view extension, std::span<const std::byte> bytes)
	{
		// Kept output is not project content either (see WriteOutputFile); only its directory differs (see the file comment).
		ENGINE_TRY_ASSIGN(const VfsPath directory, State::PrepareKeptDirectory(*m_Editor));
		ENGINE_TRY_ASSIGN(const VfsPath file, m_State->CreateSequencedFile(*m_Editor, directory, extension, bytes));
		return State::GetOutputPath(*m_Editor, m_Specification, file);
	}

	void AutomationServer::State::RemoveClient(ClientId client, EditorContext& editor)
	{
		const auto record = Clients.find(client);
		if (record == Clients.end())
			return;
		// Cancelling the client's pending operations first lets a running play.step release what it holds (§13.2); then the
		// play controller releases the client's lockstep and pauses play (M7).
		Calls->RemoveClient(client);
		editor.GetPlay().OnClientDisconnected(client);
		const std::string name = record->second.Name;
		if (!record->second.InProcess)
			Connections.erase(record->second.Connection);
		Clients.erase(record);
		InProcessResponses.erase(client);
		EngineEvent event;
		event.Type = EngineEventType::AutomationClientDisconnected;
		event.Name = name;
		editor.AppendEvent(std::move(event));
		ENGINE_INFO("Automation client '{}' disconnected ({})", name, client);
	}

	void AutomationServer::State::RemoveOwnOffloadFiles(VirtualFileSystem& vfs) const
	{
		for (const VfsPath& file : OffloadedFiles)
		{
			const Status removed = vfs.Remove(file);
			if (!removed && removed.error().GetCode() != ErrorCode::NotFound)
				ENGINE_WARN("Could not remove the offloaded automation result '{}': {}", file.ToString(), removed.error().ToString());
		}
	}

	Result<VfsPath> AutomationServer::State::CreateSequencedFile(EditorContext& editor, const VfsPath& directory, std::string_view extension, std::span<const std::byte> bytes)
	{
		ENGINE_ASSERT(!extension.empty() && std::ranges::all_of(extension, [](char character)
		{
			return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9');
		}),
			"output file extension '{}' must be lowercase letters and digits", extension);
		ENGINE_TRY_ASSIGN(const VfsPath file, directory.Join(MakeOffloadFileName(ServerTag, NextFileSequence++, extension)));
		// Created exclusively: a name that exists, whoever created it and when, fails with AlreadyExists and stays as it is.
		ENGINE_TRY(WithContext(editor.GetVfs().WriteNewFile(file, bytes), "while writing an automation output file, which is never replaced"));
		return file;
	}

	Result<VfsPath> AutomationServer::State::CreateOutputFile(EditorContext& editor, std::string_view extension, std::span<const std::byte> bytes)
	{
		ENGINE_TRY_ASSIGN(const VfsPath directory, PrepareOutputDirectory(editor));
		return CreateSequencedFile(editor, directory, extension, bytes);
	}

	Result<VfsPath> AutomationServer::State::PrepareOutputDirectory(EditorContext& editor)
	{
		VirtualFileSystem& vfs = editor.GetVfs();
		const bool inProject = editor.HasProject() && !editor.IsReadOnly();
		ENGINE_TRY_ASSIGN(const VfsPath directory, inProject ? VfsPath::Create("project", OffloadDirectory) : VfsPath::Create("user", "Automation/Out"));
		if (std::find(OffloadDirectories.begin(), OffloadDirectories.end(), directory) == OffloadDirectories.end())
		{
			// First use: the leftovers of servers that are gone (see the file comment).
			Utils::RemoveOffloadFiles(vfs, directory, [](std::string_view name)
			{
				const std::optional<uint32_t> processId = ParseOffloadFileProcessId(name);
				return processId.has_value() && !Process::IsRunning(*processId);
			});
			OffloadDirectories.push_back(directory);
		}
		ENGINE_TRY(vfs.CreateDirectories(directory));
		return directory;
	}

	Result<VfsPath> AutomationServer::State::PrepareKeptDirectory(EditorContext& editor)
	{
		const bool inProject = editor.HasProject() && !editor.IsReadOnly();
		ENGINE_TRY_ASSIGN(const VfsPath directory, inProject ? VfsPath::Create("project", Utils::KeptDirectory) : VfsPath::Create("user", Utils::UserKeptDirectory));
		ENGINE_TRY(editor.GetVfs().CreateDirectories(directory));
		return directory;
	}

	std::string AutomationServer::State::GetOutputPath(const EditorContext& editor, const AutomationServerSpecification& specification,
		const VfsPath& file)
	{
		// project://Library/Automation/<Out or Kept>/<name> lies below the project root, user://Automation/<Out or
		// Kept>/<name> beside the sessions directory.
		if (file.GetScheme() == "project")
			return FileSystem::PathToUtf8(editor.GetProject().GetRoot() / FileSystem::PathFromUtf8(file.GetPath()));
		if (!specification.SessionsDirectory.empty())
			return FileSystem::PathToUtf8(specification.SessionsDirectory.parent_path() / FileSystem::PathFromUtf8(file.GetParent().GetFileName())
				/ FileSystem::PathFromUtf8(file.GetFileName()));
		return file.ToString();
	}

	Status AutomationServer::State::WriteSessionFileIfChanged(const EditorContext& editor, const AutomationServerSpecification& specification,
		std::chrono::steady_clock::time_point now)
	{
		std::string project = editor.HasProject() ? FileSystem::PathToUtf8(editor.GetProject().GetProjectFile()) : std::string();
		if (SessionProject.has_value() && *SessionProject == project)
			return {};
		if (FailedSessionProject.has_value() && now < NextSessionFileAttempt)
			return {};
		const SessionFileContent content{
			.Pid = Process::GetCurrentId(),
			.Port = Transport != nullptr ? Transport->GetPort() : uint16_t{ 0 },
			.Token = Token,
			.ProtocolVersionText = CurrentProtocolVersion.ToString(),
			.EngineVersionText = std::string(EngineVersionString),
			.ProjectPath = project,
			.Headless = specification.Headless,
			.StartedAt = StartedAt,
		};
		const Status written = SessionFile::Write(specification.SessionsDirectory, content);
		if (!written)
		{
			// Tried again later; reported once per project rather than on every attempt.
			NextSessionFileAttempt = now + specification.SessionFileRetryInterval;
			const bool reported = FailedSessionProject == project;
			FailedSessionProject = std::move(project);
			return reported ? Status() : written;
		}
		SessionProject = std::move(project);
		FailedSessionProject.reset();
		SessionFileWritten = true;
		return {};
	}

}
