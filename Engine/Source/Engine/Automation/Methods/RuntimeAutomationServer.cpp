#include "EnginePCH.h"
#include "Engine/Automation/Methods/RuntimeAutomationServer.h"

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Automation/Methods/AutomationMethodContext.h"
#include "Engine/Automation/Methods/PlayMethods.h"
#include "Engine/Automation/Methods/RegisterSharedMethods.h"
#include "Engine/Automation/Methods/SceneMethods.h"
#include "Engine/Automation/Methods/SessionMethods.h"
#include "Engine/Automation/Methods/SharedMethodSupport.h"
#include "Engine/Automation/Protocol/Handshake.h"
#include "Engine/Automation/Protocol/ProtocolServer.h"
#include "Engine/Automation/Protocol/ResultOffload.h"
#include "Engine/Automation/Protocol/SessionFile.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/EventLog.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Platform/Process.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/ReplayRecorder.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Client ids, as in the editor's AutomationServer: the server gives every client its own id and maps TCP connections
// (numbered by the ProtocolServer) onto them, so in-process clients and connections never collide.
//
// Output and offloaded results go to user://Automation/Out/ (the game's user-data folder, <UserData>/<Name>/, §14.1), named
// "<serverTag>-<sequence>.<extension>" from one sequence and created, never replaced, like the editor's (ResultOffload.h);
// responses name their absolute native path, the parent of the sessions directory's "Out" (a server without a sessions
// directory, in the Tests, names the user:// path). The first write removes the files of servers whose process is gone; the
// destructor removes the offloaded results this server wrote and keeps its output files (screenshots), as the editor does.
// Kept files (WriteKeptFile: the screenshots' keep, Docs/Decisions/0030-m19-contract.md decision 9) go to
// user://Automation/Kept/, named from the same sequence and created exclusively, and no server ever removes them.

namespace Engine {

	namespace {

		// One connected client.
		struct RuntimeClientRecord
		{
			std::string Name{};
			std::string Version{};
			bool InProcess = false;
			ClientId Connection = NoClient; // the ProtocolServer's id of a TCP client
		};

		// What the Runtime's request contexts read and write: the server's back-references and specification, its clients,
		// its output files and the shutdown request.
		struct RuntimeHost
		{
			EventLog* Events = nullptr;       // documented back-reference
			VirtualFileSystem* Vfs = nullptr; // documented back-reference
			PlaySession* Session = nullptr;   // documented back-reference
			RuntimeAutomationServerSpecification Specification{};
			std::map<ClientId, RuntimeClientRecord> Clients{};
			std::string ServerTag{};
			// The one sequence of the output files and offloaded results this server writes, and the offloaded results
			// written, which the destructor removes.
			uint64_t NextFileSequence = 1;
			std::vector<VfsPath> OffloadedFiles{};
			bool OutputDirectoryPrepared = false;
			std::optional<int> ShutdownRequest{};
			ClientId RecordingOwner = NoClient;
			uint64_t RecordingSerial = 0;

			// user://Automation/Out/, created and, on first use, pruned of the files of servers that are gone.
			[[nodiscard]] Result<VfsPath> PrepareOutputDirectory();
			// user://Automation/Kept/, created and never pruned.
			[[nodiscard]] Result<VfsPath> PrepareKeptDirectory();
			// Creates the next file of the sequence with `extension` in `directory` and returns it; AlreadyExists when that
			// name exists (it is never replaced). The number is used up even when the write fails.
			[[nodiscard]] Result<VfsPath> CreateSequencedFile(const VfsPath& directory, std::string_view extension, std::span<const std::byte> bytes);
			// CreateSequencedFile in PrepareOutputDirectory's directory.
			[[nodiscard]] Result<VfsPath> CreateOutputFile(std::string_view extension, std::span<const std::byte> bytes);
			// The absolute native path of `file` (in PrepareOutputDirectory's or PrepareKeptDirectory's directory), which
			// responses name.
			[[nodiscard]] std::string GetOutputPath(const VfsPath& file) const;
		};

		// The context of one request on the Runtime (AutomationMethodContext's services over the play session and the server).
		class RuntimeMethodContext final : public AutomationMethodContext
		{
		public:
			// `host` is a documented back-reference that outlives the request.
			RuntimeMethodContext(RuntimeHost& host, MethodRequest request)
				: AutomationMethodContext(TypeKeyOf<RuntimeMethodContext>(), std::move(request)), m_Host(&host)
			{
			}

			[[nodiscard]] Scope<MethodContext> CreateNested(MethodRequest request) const override
			{
				return CreateScope<RuntimeMethodContext>(*m_Host, std::move(request));
			}

			[[nodiscard]] Result<Scene*> ResolveTargetScene(SceneTarget target, bool given, bool /*mutation*/) const override
			{
				// The Runtime has only the play scene (§13.4): an explicit "edit" names nothing.
				if (given && target == SceneTarget::Edit)
				{
					return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidState, "/target", "the Runtime has no edit scene",
						"omit target, or pass \"play\""));
				}
				return &m_Host->Session->GetScene();
			}

			[[nodiscard]] Result<Entity> ResolveEntity(Scene& scene, std::string_view reference, std::string_view pointer) const override
			{
				return Utils::ResolveEntityReference(scene, reference, pointer);
			}

			[[nodiscard]] EntitySummary MakeEntitySummary(ConstEntity entity) const override
			{
				return Utils::SummarizeEntity(entity);
			}

			[[nodiscard]] PlaySession* GetPlaySession() const override
			{
				return m_Host->Session;
			}

			[[nodiscard]] Status StartPlay(const PlayStartOptions& /*options*/) override
			{
				return MakeError(ErrorCode::Unsupported, "the Runtime's play session starts with the process");
			}

			[[nodiscard]] Status StopPlay() override
			{
				return MakeError(ErrorCode::Unsupported, "the Runtime's play session ends with the process: call session.shutdown");
			}

			[[nodiscard]] ScriptErrorStream* GetScriptErrors() const override
			{
				return m_Host->Specification.ScriptErrors ? m_Host->Specification.ScriptErrors : &m_Host->Session->GetScriptErrors();
			}
			[[nodiscard]] Status StartRecordingSession(const PlayStartOptions& options, bool restart) override
			{
				const auto& start = m_Host->Specification.StartRecordingSession;
				if (!start)
					return AutomationMethodContext::StartRecordingSession(options, restart);
				ENGINE_TRY_ASSIGN(auto* session, start(options, restart));
				if (!session)
					return MakeError(ErrorCode::InvalidState, "recording restart returned no session");
				m_Host->Session = session;
				m_Host->RecordingOwner = GetRequest().Client;
				m_Host->RecordingSerial = session->GetSerial();
				GetEventLog().Append(Utils::MakePlayStateChangedEvent(session));
				return {};
			}
			[[nodiscard]] Status RestartForReplay(const ReplayHeader& header) override
			{
				const auto& restart = m_Host->Specification.RestartForReplay;
				if (!restart)
					return AutomationMethodContext::RestartForReplay(header);
				ENGINE_TRY_ASSIGN(auto* session, restart(header));
				if (!session)
					return MakeError(ErrorCode::InvalidState, "replay restart returned no session");
				m_Host->Session = session;
				m_Host->RecordingOwner = NoClient;
				m_Host->RecordingSerial = 0;
				GetEventLog().Append(Utils::MakePlayStateChangedEvent(session));
				return {};
			}
			void ReleaseReplayInput(uint64_t serial) override
			{
				if (m_Host->Specification.ReleaseReplayInput)
					m_Host->Specification.ReleaseReplayInput(serial);
			}
			[[nodiscard]] Result<ReplayHeader> DescribeReplayHeader() const override
			{
				const auto& describe = m_Host->Specification.DescribeReplayHeader;
				return describe ? describe() : AutomationMethodContext::DescribeReplayHeader();
			}
			[[nodiscard]] Result<AssetRef<ReplayData>> LoadReplay(std::string_view path) override
			{
				const auto& load = m_Host->Specification.LoadReplay;
				return load ? load(path) : AutomationMethodContext::LoadReplay(path);
			}
			[[nodiscard]] Result<std::string> ValidateReplayOutput(std::string_view path) const override
			{
				const auto& validate = m_Host->Specification.ValidateReplayOutput;
				return validate ? validate(path) : AutomationMethodContext::ValidateReplayOutput(path);
			}
			[[nodiscard]] Result<std::string> WriteReplay(std::string_view path, const ReplayDocument& document) override
			{
				const auto& write = m_Host->Specification.WriteReplay;
				return write ? write(path, document) : AutomationMethodContext::WriteReplay(path, document);
			}

			[[nodiscard]] std::string GetClientName(ClientId client) const override
			{
				const auto record = m_Host->Clients.find(client);
				return record != m_Host->Clients.end() ? record->second.Name : std::string();
			}

			[[nodiscard]] EventLog& GetEventLog() const override
			{
				return *m_Host->Events;
			}

			[[nodiscard]] Result<Image> CaptureView(const RenderSnapshot& snapshot, const ViewportScreenshotRequest& request) override
			{
				if (!m_Host->Specification.View)
					return MakeError(ErrorCode::Unsupported, "the game renders no views with --renderer none: start it without --renderer none");
				return m_Host->Specification.View(snapshot, request);
			}

			[[nodiscard]] std::optional<ExplicitRenderCamera> GetSceneViewCamera() const override
			{
				return std::nullopt;
			}

			[[nodiscard]] Result<std::string> WriteOutputFile(std::string_view extension, std::span<const std::byte> bytes) override
			{
				ENGINE_TRY_ASSIGN(const VfsPath file, m_Host->CreateOutputFile(extension, bytes));
				return m_Host->GetOutputPath(file);
			}

			[[nodiscard]] Result<std::string> WriteKeptFile(std::string_view extension, std::span<const std::byte> bytes) override
			{
				ENGINE_TRY_ASSIGN(const VfsPath directory, m_Host->PrepareKeptDirectory());
				ENGINE_TRY_ASSIGN(const VfsPath file, m_Host->CreateSequencedFile(directory, extension, bytes));
				return m_Host->GetOutputPath(file);
			}

			[[nodiscard]] SessionHostDescription DescribeSession() const override
			{
				const RuntimeAutomationServerSpecification& specification = m_Host->Specification;
				SessionHostDescription host;
				host.Capabilities = { "ifRevision", "pendingOperations", "offload" };
				// The game stands where the editor reports its project: its name, no project file, and nothing to write.
				host.Project = SessionProjectSummary{ .Open = true,
					.Name = specification.GameName,
					.ProjectFile = {},
					.ReadOnly = true,
					.Version = specification.GameVersion,
					.Label = specification.GameLabel,
					.Development = false };
				host.Renderer = specification.RendererName;
				host.ReadOnly = true;
				host.Headless = specification.Headless;
				for (const auto& [id, record] : m_Host->Clients)
				{
					host.Clients.push_back(
						SessionClientSummary{ .Id = id, .Name = record.Name, .Version = record.Version, .InProcess = record.InProcess });
				}
				// The game's scene, the only one it has (M16 friction S2-03).
				host.Scene = MakeSceneSummary(m_Host->Session->GetScene());
				return host;
			}

			[[nodiscard]] Result<SessionShutdownResult> Shutdown(const SessionShutdownParams& /*params*/) override
			{
				// No scene file to save: the game exits after the response (RuntimeAutomationServer::GetShutdownRequest).
				m_Host->ShutdownRequest = 0;
				return SessionShutdownResult{};
			}

			[[nodiscard]] SceneSummary MakeSceneSummary(const Scene& scene) const override
			{
				SceneSummary summary;
				// The file the current scene came from (ADR 0038, friction F25): the reference path of the session's current
				// scene asset (the start scene's, a recording's or a replay's, until a Scene.Load names another), else the
				// start scene's (RuntimeAutomationServerSpecification::ScenePath).
				const AssetHandle current = m_Host->Session->GetCurrentSceneAsset();
				const AssetManager* assets = m_Host->Specification.Assets;
				std::string file = assets != nullptr && current.IsValid() ? assets->GetReferencePath(current) : std::string();
				summary.Path = file.empty() ? m_Host->Specification.ScenePath : std::move(file);
				summary.Name = scene.GetName();
				summary.Revision = ToAutomationCounter(scene.GetRevision());
				summary.EntityCount = ToAutomationCounter(scene.GetEntityCount());
				return summary;
			}

			[[nodiscard]] AssetManager* GetAssets() const override
			{
				return m_Host->Specification.Assets;
			}

			[[nodiscard]] std::chrono::steady_clock::time_point GetWallClockTime() const override
			{
				const RuntimeAutomationServerSpecification& specification = m_Host->Specification;
				return specification.WallClock ? specification.WallClock() : std::chrono::steady_clock::now();
			}

			[[nodiscard]] AudioEngine* GetAudioEngine() const override
			{
				return m_Host->Specification.Audio;
			}

			[[nodiscard]] const ProjectSettings* GetProjectSettings() const override
			{
				return &m_Host->Session->GetProjectSettings();
			}

			[[nodiscard]] Result<StatsGetResult> GetHostStatistics() const override
			{
				const auto& read = m_Host->Specification.ReadHostStatistics;
				StatsGetResult result = read ? read() : StatsGetResult{};
				if (result.Views.empty())
					result.Views = { StatsViewSummary{ .Name = "game" } };
				result.Entities = static_cast<uint32_t>(m_Host->Session->GetScene().GetEntityCount());
				result.Bodies = m_Host->Session->GetPhysics().GetStats().BodyCount;
				if (const AudioEngine* audio = GetAudioEngine())
					result.Voices = audio->GetStats().LiveVoices;
				return result;
			}
		private:
			RuntimeHost* m_Host = nullptr; // documented back-reference
		};

		Result<VfsPath> RuntimeHost::PrepareOutputDirectory()
		{
			ENGINE_TRY_ASSIGN(const VfsPath directory, VfsPath::Create("user", "Automation/Out"));
			if (!OutputDirectoryPrepared)
			{
				// First use: the leftovers of servers that are gone.
				const Result<std::vector<VfsEntry>> entries = Vfs->List(directory, false);
				if (entries.has_value())
				{
					for (const VfsEntry& entry : *entries)
					{
						const std::optional<uint32_t> processId = ParseOffloadFileProcessId(entry.Path.GetFileName());
						if (entry.Info.IsDirectory || !processId.has_value() || Process::IsRunning(*processId))
							continue;
						const Status removed = Vfs->Remove(entry.Path);
						if (!removed && removed.error().GetCode() != ErrorCode::NotFound)
							ENGINE_CORE_WARN("Could not remove the automation output '{}': {}", entry.Path.ToString(), removed.error().ToString());
					}
				}
				OutputDirectoryPrepared = true;
			}
			ENGINE_TRY(Vfs->CreateDirectories(directory));
			return directory;
		}

		Result<VfsPath> RuntimeHost::PrepareKeptDirectory()
		{
			ENGINE_TRY_ASSIGN(const VfsPath directory, VfsPath::Create("user", "Automation/Kept"));
			ENGINE_TRY(Vfs->CreateDirectories(directory));
			return directory;
		}

		Result<VfsPath> RuntimeHost::CreateSequencedFile(const VfsPath& directory, std::string_view extension, std::span<const std::byte> bytes)
		{
			ENGINE_CORE_ASSERT(!extension.empty() && std::ranges::all_of(extension, [](char character)
			{
				return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9');
			}),
				"output file extension '{}' must be lowercase letters and digits", extension);
			ENGINE_TRY_ASSIGN(const VfsPath file, directory.Join(MakeOffloadFileName(ServerTag, NextFileSequence++, extension)));
			// Created exclusively: a name that exists, whoever created it and when, fails with AlreadyExists and stays as it is.
			ENGINE_TRY(WithContext(Vfs->WriteNewFile(file, bytes), "while writing an automation output file, which is never replaced"));
			return file;
		}

		Result<VfsPath> RuntimeHost::CreateOutputFile(std::string_view extension, std::span<const std::byte> bytes)
		{
			ENGINE_TRY_ASSIGN(const VfsPath directory, PrepareOutputDirectory());
			return CreateSequencedFile(directory, extension, bytes);
		}

		std::string RuntimeHost::GetOutputPath(const VfsPath& file) const
		{
			// user://Automation/<Out or Kept>/<name> lies beside the sessions directory.
			if (!Specification.SessionsDirectory.empty())
				return FileSystem::PathToUtf8(Specification.SessionsDirectory.parent_path() / FileSystem::PathFromUtf8(file.GetParent().GetFileName())
					/ FileSystem::PathFromUtf8(file.GetFileName()));
			return file.ToString();
		}

	}

	struct RuntimeAutomationServer::State final : IMethodHost
	{
		RuntimeHost Host{};
		Scope<Watchdog> Monitor;
		Scope<MethodRegistry> Methods; // over the context's registry; filled and frozen by Create
		Scope<Dispatcher> Calls;
		Scope<ProtocolServer> Transport;
		std::string Token{};
		std::string StartedAt{};
		std::map<ClientId, ClientId> Connections{}; // ProtocolServer id -> client id
		std::map<ClientId, std::vector<Json>> InProcessResponses{};
		ClientId NextClientId = 1;
		bool SessionFileWritten = false;

		// A client is gone (§13.2 "Disconnect"): its pending operations are cancelled (a running play.step clears its
		// stepping flag), then its lockstep is released and play paused, and AutomationClientDisconnected is appended.
		void RemoveClient(ClientId client);

		[[nodiscard]] Status CheckAvailability(const MethodDescriptor& /*method*/) const override
		{
			// The registry holds the Runtime subset only (RegisterSharedMethods with AutomationHost::Runtime).
			return {};
		}

		[[nodiscard]] Scope<MethodContext> CreateContext(MethodRequest request) override
		{
			return CreateScope<RuntimeMethodContext>(Host, std::move(request));
		}

		[[nodiscard]] Status AdmitRequest(MethodContext& context) override
		{
			// None of the Runtime's methods supports a dry run (they read, or they advance time).
			if (context.IsDryRun())
				return MakeError(ErrorCode::Unsupported, "the Runtime has no dry runs ('{}')", context.GetMethod().Specification.Name);
			// The Runtime has no open scenes, only its play scene (M20, Docs/Decisions/0031-m20-contract.md decision 16), as it
			// has no edit scene for target "Edit".
			if (context.GetOptions().Scene.has_value())
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidState, "/scene", "the Runtime has no open scenes to name",
					"omit scene: the Runtime's requests address its play scene"));
			}
			if (const std::optional<uint64_t> expected = context.GetOptions().IfRevision)
			{
				const uint64_t current = Host.Session->GetScene().GetRevision();
				if (*expected != current)
				{
					context.SetErrorData("currentRevision", current);
					return std::unexpected(Error(ErrorCode::Conflict, std::format("the play scene's revision is {}, not {}", current, *expected))
							.WithHint("read the current state again (its _meta.revision) and retry with that ifRevision"));
				}
			}
			return {};
		}

		void EnterInvocation(MethodContext& /*context*/) override
		{
			// The Runtime writes no project files, so there is no write attribution to set.
		}

		void LeaveInvocation(MethodContext& /*context*/) override
		{
		}

		void FinishRequest(MethodContext& /*context*/) override
		{
		}

		[[nodiscard]] MetaState GetMetaState() const override
		{
			const PlaySession& session = *Host.Session;
			MetaState state;
			state.Revision = session.GetScene().GetRevision();
			state.Tick = session.GetTick();
			state.PlayState = std::string(PlayRunStateToString(GetPlayRunState(&session)));
			return state;
		}

		[[nodiscard]] Result<std::string> WriteOffloadedResult(std::string_view text) override
		{
			ENGINE_TRY_ASSIGN(const VfsPath file, Host.CreateOutputFile(OffloadExtension, std::as_bytes(std::span(text.data(), text.size()))));
			Host.OffloadedFiles.push_back(file);
			return Host.GetOutputPath(file);
		}
	};

	void RuntimeAutomationServer::State::RemoveClient(ClientId client)
	{
		const auto record = Host.Clients.find(client);
		if (record == Host.Clients.end())
			return;
		Calls->RemoveClient(client);
		PlaySession& session = *Host.Session;
		if (Host.RecordingOwner == client)
		{
			if (session.GetSerial() == Host.RecordingSerial)
				if (auto* recorder = session.GetRecorder())
					recorder->Cancel();
			Host.RecordingOwner = NoClient;
			Host.RecordingSerial = 0;
		}
		if (session.GetLockstepOwner() == client)
		{
			if (Host.Specification.ReleaseReplayInput)
				Host.Specification.ReleaseReplayInput(session.GetSerial());
		}
		if (const Utils::DisconnectedLockstep released = Utils::ReleaseDisconnectedLockstep(session, client); released.Released)
		{
			if (released.StateChanged)
				Host.Events->Append(Utils::MakePlayStateChangedEvent(&session));
			ENGINE_CORE_INFO("Automation client '{}' disconnected while it owned lockstep: lockstep released, play paused at tick {}",
				record->second.Name, session.GetTick());
		}
		const std::string name = record->second.Name;
		if (!record->second.InProcess)
			Connections.erase(record->second.Connection);
		Host.Clients.erase(record);
		InProcessResponses.erase(client);
		Host.Events->Append(EngineEvent{ .Seq = 0, .Tick = std::nullopt, .Type = EngineEventType::AutomationClientDisconnected, .Id = UUID(), .Path = {}, .Name = name, .Message = {}, .Dirty = false });
		ENGINE_CORE_INFO("Automation client '{}' disconnected ({})", name, client);
	}

	RuntimeAutomationServer::RuntimeAutomationServer(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	RuntimeAutomationServer::~RuntimeAutomationServer()
	{
		// No new requests, then every pending operation is cancelled while the session still exists, then the files go.
		State& state = *m_State;
		if (state.Transport != nullptr)
			state.Transport->Stop();
		state.Calls.reset();
		state.Transport.reset();
		for (const VfsPath& file : state.Host.OffloadedFiles)
		{
			const Status removed = state.Host.Vfs->Remove(file);
			if (!removed && removed.error().GetCode() != ErrorCode::NotFound)
				ENGINE_CORE_WARN("Could not remove the offloaded automation result '{}': {}", file.ToString(), removed.error().ToString());
		}
		if (state.SessionFileWritten)
		{
			const Status removed = SessionFile::Remove(state.Host.Specification.SessionsDirectory, Process::GetCurrentId());
			if (!removed)
				ENGINE_CORE_WARN("Could not remove the automation session file: {}", removed.error().ToString());
		}
	}

	Result<Scope<RuntimeAutomationServer>> RuntimeAutomationServer::Create(const TypeRegistry& registry, EventLog& events, VirtualFileSystem& vfs,
		PlaySession& session, const RuntimeAutomationServerSpecification& specification)
	{
		if (specification.Listen && specification.SessionsDirectory.empty())
			return MakeError(ErrorCode::InvalidArgument, "a listening automation server needs a sessions directory");

		Scope<RuntimeAutomationServer> server = CreateScope<RuntimeAutomationServer>(ConstructionKey());
		State& state = *server->m_State;
		state.Host.Events = &events;
		state.Host.Vfs = &vfs;
		state.Host.Session = &session;
		state.Host.Specification = specification;
		state.Monitor = CreateScope<Watchdog>(specification.WatchdogStallThreshold, std::chrono::steady_clock::now());
		state.Methods = CreateScope<MethodRegistry>(registry);
		RegisterSharedMethods(*state.Methods, AutomationHost::Runtime);
		state.Methods->Freeze();

		const std::chrono::system_clock::time_point started = std::chrono::system_clock::now();
		const int64_t startSeconds = std::chrono::floor<std::chrono::seconds>(started.time_since_epoch()).count();
		state.Host.ServerTag = MakeOffloadServerTag(Process::GetCurrentId(), startSeconds);
		state.StartedAt = SessionFile::FormatUtcTimestamp(started);
		IMethodHost& host = state;
		state.Calls = CreateScope<Dispatcher>(*state.Methods, host, Log::GetRingBuffer(), state.Monitor.get(),
			DispatcherSpecification{ .SystemErrors = specification.SystemErrors });

		if (specification.Listen)
		{
			ENGINE_TRY_ASSIGN(state.Token, GenerateAuthToken());
			ENGINE_TRY_ASSIGN(state.Transport, ProtocolServer::Start({ .Port = specification.Port, .Token = state.Token }, *state.Monitor));
			const SessionFileContent content{
				.Pid = Process::GetCurrentId(),
				.Port = state.Transport->GetPort(),
				.Token = state.Token,
				.ProtocolVersionText = CurrentProtocolVersion.ToString(),
				.EngineVersionText = std::string(EngineVersionString),
				.ProjectPath = specification.GameName,
				.Headless = specification.Headless,
				.StartedAt = state.StartedAt,
			};
			ENGINE_TRY(SessionFile::Write(specification.SessionsDirectory, content));
			state.SessionFileWritten = true;
		}
		return server;
	}

	void RuntimeAutomationServer::Pump()
	{
		State& state = *m_State;
		state.Monitor->Heartbeat(std::chrono::steady_clock::now());
		const WatchdogPhaseScope phase(state.Monitor.get(), "Pump");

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
				state.Host.Clients[client] = RuntimeClientRecord{ .Name = event.Name, .Version = event.Version, .InProcess = false, .Connection = event.Client };
				state.Connections[event.Client] = client;
				state.Calls->AddClient(client, event.Name, { .OffloadLargeResults = true, .Progress = true });
				ENGINE_CORE_INFO("Automation client '{}' {} connected ({})", event.Name, event.Version, client);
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
					state.RemoveClient(client->second);
			}
		}

		for (OutboundMessage& message : state.Calls->Pump(state.Host.Specification.PumpBudget))
		{
			const auto client = state.Host.Clients.find(message.Client);
			if (client == state.Host.Clients.end())
				continue;
			if (client->second.InProcess)
			{
				state.InProcessResponses[message.Client].push_back(std::move(message.Message));
				continue;
			}
			const Status sent = state.Transport->Send(client->second.Connection, message.Message);
			if (!sent && sent.error().GetCode() != ErrorCode::NotFound)
				ENGINE_CORE_WARN("Automation client '{}' ({}): {}", client->second.Name, message.Client, sent.error().GetMessageText());
		}
	}

	uint16_t RuntimeAutomationServer::GetPort() const
	{
		return m_State->Transport != nullptr ? m_State->Transport->GetPort() : 0;
	}

	const MethodRegistry& RuntimeAutomationServer::GetMethods() const
	{
		ENGINE_CORE_ASSERT(m_State->Methods != nullptr, "RuntimeAutomationServer::GetMethods needs a server made by Create");
		return *m_State->Methods;
	}

	std::optional<int> RuntimeAutomationServer::GetShutdownRequest() const
	{
		return m_State->Host.ShutdownRequest;
	}

	Watchdog& RuntimeAutomationServer::GetWatchdog()
	{
		return *m_State->Monitor;
	}

	ClientId RuntimeAutomationServer::ConnectInProcess(std::string name)
	{
		State& state = *m_State;
		const ClientId client = state.NextClientId++;
		state.Host.Clients[client] = RuntimeClientRecord{ .Name = name, .Version = {}, .InProcess = true, .Connection = NoClient };
		state.InProcessResponses[client];
		state.Calls->AddClient(client, std::move(name));
		return client;
	}

	void RuntimeAutomationServer::DisconnectInProcess(ClientId client)
	{
		const auto record = m_State->Host.Clients.find(client);
		if (record == m_State->Host.Clients.end() || !record->second.InProcess)
			return;
		m_State->RemoveClient(client);
	}

	void RuntimeAutomationServer::SubmitInProcess(ClientId client, RpcRequest request)
	{
		const auto record = m_State->Host.Clients.find(client);
		ENGINE_CORE_ASSERT(record != m_State->Host.Clients.end() && record->second.InProcess, "SubmitInProcess: {} is not an in-process client", client);
		if (record != m_State->Host.Clients.end() && record->second.InProcess)
			m_State->Calls->Enqueue(client, std::move(request));
	}

	std::vector<Json> RuntimeAutomationServer::TakeInProcessResponses(ClientId client)
	{
		std::vector<Json> responses;
		const auto queue = m_State->InProcessResponses.find(client);
		if (queue != m_State->InProcessResponses.end())
			responses.swap(queue->second);
		return responses;
	}

}
