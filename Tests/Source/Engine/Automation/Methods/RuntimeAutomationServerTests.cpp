#include "TestsPCH.h"

#include "Engine/Automation/Methods/RuntimeAutomationServer.h"

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/AssetTypeRegistration.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Automation/Methods/AutomationTypes.h"
#include "Engine/Automation/Methods/RegisterSharedMethods.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Automation/Protocol/SessionFile.h"
#include "Engine/Core/EventLog.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Mounts/MemoryMount.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Platform/Process.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/ReplayRecorder.h"
#include "Support/ExpectLog.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"
#include "Support/TempDirectory.h"
#include "Support/WaitUntil.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <functional>
#include <optional>
#include <vector>

// The Runtime's automation server (Architecture §13.2, §13.5 "Runtime subset"; Docs/Decisions/0012-m7-decisions.md
// decision 12) in process: the shared handlers on the Runtime's context, over a play session of a test scene.

namespace Engine {

	namespace {

		// A registry as the Runtime's context builds it (RuntimeApp: RegisterAutomationSharedTypes and
		// RegisterSharedMethodTypes on top of the context's own types), frozen.
		Scope<TypeRegistry> CreateRuntimeRegistry()
		{
			Scope<TypeRegistry> registry = CreateScope<TypeRegistry>();
			RegisterBuiltinComponents(*registry);
			RegisterProjectSettingsTypes(*registry);
			RegisterAssetTypes(*registry);
			RegisterAutomationSharedTypes(*registry);
			RegisterSharedMethodTypes(*registry);
			registry->Freeze();
			return registry;
		}

		// A Runtime server over a session of a scene with a "Ball" under "Game" (and whatever `build` adds before the session
		// starts, and whatever `configure` sets in its specification), and an in-process client.
		class RuntimeServerFixture
		{
		public:
			explicit RuntimeServerFixture(RuntimeAutomationServerSpecification specification = { .GameName = "Tiny" },
				const std::function<void(Scene&)>& build = {}, const std::function<void(PlaySessionSpecification&)>& configure = {})
				: m_Registry(CreateRuntimeRegistry())
			{
				Scene& scene = m_Scene.GetScene();
				Entity game = scene.CreateEntity("Game");
				static_cast<void>(scene.CreateEntity("Ball", game));
				if (build)
					build(scene);
				PlaySessionSpecification session;
				session.Registry = m_Registry.get();
				if (configure)
					configure(session);
				Result<Scope<PlaySession>> created = PlaySession::CreateFromScene(session, scene);
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				m_Session = std::move(*created);
				REQUIRE(m_Vfs.Mount("user", CreateScope<MemoryMount>()).has_value());
				Result<Scope<RuntimeAutomationServer>> server = RuntimeAutomationServer::Create(*m_Registry, m_Events, m_Vfs, *m_Session, specification);
				REQUIRE_MESSAGE(server.has_value(), server.error().ToString());
				m_Server = std::move(*server);
				m_Client = m_Server->ConnectInProcess("test");
			}

			[[nodiscard]] RuntimeAutomationServer& GetServer() { return *m_Server; }
			[[nodiscard]] PlaySession& GetSession() { return *m_Session; }
			[[nodiscard]] EventLog& GetEvents() { return m_Events; }
			[[nodiscard]] ClientId GetClient() const { return m_Client; }
			[[nodiscard]] Result<PlaySession*> Restart(const PlayStartOptions& options)
			{
				PlaySessionSpecification spec;
				spec.Registry = m_Registry.get();
				spec.Serial = m_Session->GetSerial() + 1;
				spec.Seed = options.Seed.value_or(0);
				spec.Parameters = options.Parameters;
				ENGINE_TRY_ASSIGN(auto replacement, PlaySession::CreateFromScene(spec, m_Scene.GetScene()));
				replacement->SetLockstep(options.Lockstep, options.LockstepOwner);
				replacement->SetPaused(options.Paused);
				m_Session = std::move(replacement);
				return m_Session.get();
			}
			[[nodiscard]] ReplayHeader DescribeHeader() const
			{
				ReplayHeader header;
				header.Scene = { UUID(42), "Assets/Scenes/Main.scene" };
				header.Seed = m_Session->GetSeed();
				header.FixedHz = m_Session->GetProjectSettings().Simulation.FixedHz;
				header.Parameters.Set(m_Session->GetLoadParameters());
				header.EngineVersion = "1";
				header.Config = "Debug";
				return header;
			}

			// One request of the fixture's client, answered within the pump that runs it (none of these methods is pending):
			// returns the whole response object, with "result" or "error".
			[[nodiscard]] Json Call(std::string method, Json params = Json::object())
			{
				m_Server->SubmitInProcess(m_Client, RpcRequest{ .Id = Json(++m_NextId), .Method = std::move(method), .Params = std::move(params), .TranscriptLine = std::nullopt });
				m_Server->Pump();
				std::vector<Json> responses = m_Server->TakeInProcessResponses(m_Client);
				REQUIRE(responses.size() == 1);
				return std::move(responses.front());
			}
			[[nodiscard]] Json CallPending(std::string method, Json params)
			{
				m_Server->SubmitInProcess(m_Client, RpcRequest{ .Id = Json(++m_NextId), .Method = std::move(method), .Params = std::move(params), .TranscriptLine = std::nullopt });
				std::vector<Json> responses;
				REQUIRE(Test::WaitUntil([this, &responses]
				{
					m_Server->Pump();
					responses = m_Server->TakeInProcessResponses(m_Client);
					return !responses.empty();
				}));
				REQUIRE(responses.size() == 1);
				return std::move(responses.front());
			}

			// The error code of a response, or 0 for a result.
			[[nodiscard]] static int64_t GetErrorCode(const Json& response)
			{
				const auto error = response.find("error");
				if (error == response.end())
					return 0;
				return JsonReader(*error).ReadMember<int64_t>("code").value_or(0);
			}
		private:
			Test::SceneTestFixture m_Scene;
			Scope<TypeRegistry> m_Registry;
			Scope<PlaySession> m_Session;
			EventLog m_Events;
			VirtualFileSystem m_Vfs;
			Scope<RuntimeAutomationServer> m_Server;
			ClientId m_Client = NoClient;
			int64_t m_NextId = 0;
		};

	}

	TEST_SUITE("Automation")
	{
		TEST_CASE("RuntimeAutomationServer: script evaluation and waits use the live session and retained error service")
		{
			RuntimeServerFixture fixture;
			fixture.GetSession().SetPaused(true);
			CHECK(fixture.Call("script.eval", Json{ { "context", "play" }, { "code", "return 2 + 3" } })["result"]["value"] == Json(5));
			CHECK(fixture.Call("script.eval", Json{ { "context", "edit" }, { "code", "1" } })["error"]["data"]["errorCode"] == Json("Unsupported"));
			const Json cursor = fixture.Call("script.errors", Json{ { "since", "end" } })["result"]["nextCursor"];
			{
				// A failed evaluation is its caller's (ADR 0038, friction F01): answered with its scriptError, never retained.
				Test::ExpectLog expected(LogLevel::Error, "runtime native fault");
				const Json failed = fixture.Call("script.eval", Json{ { "context", "play" }, { "code", "error('runtime native fault')" } });
				CHECK(failed["error"]["data"]["errorCode"] == Json("Script"));
				CHECK(failed["error"]["data"]["scriptError"]["message"].dump().contains("runtime native fault"));
			}
			CHECK(fixture.Call("script.errors", Json{ { "since", cursor } })["result"]["errors"].empty());
			{
				// A failed play.waitFor predicate is the game's, which the retained error service lists.
				Test::ExpectLog expected(LogLevel::Error, "runtime wait fault");
				const Json faulted = fixture.CallPending("play.waitFor", Json{ { "until", "error('runtime wait fault')" }, { "timeoutTicks", 1 } });
				CHECK(faulted.contains("error"));
			}
			const Json errors = fixture.Call("script.errors", Json{ { "since", cursor } });
			REQUIRE(errors["result"]["errors"].size() == 1);
			CHECK(errors["result"]["errors"][0]["message"].dump().contains("runtime wait fault"));
			const Json waited = fixture.CallPending("play.waitFor", Json{ { "until", "Time.GetTick() == 2" }, { "timeoutTicks", 4 } });
			REQUIRE_MESSAGE(waited.contains("result"), waited.dump());
			CHECK(waited["result"]["satisfied"] == Json(true));
			CHECK(waited["result"]["tick"] == Json(2));
		}

		TEST_CASE("RuntimeAutomationServer: recording and replay callbacks rebind the session and preserve process errors")
		{
			RuntimeServerFixture* active = nullptr; // Set before any request, and outlives the server callbacks.
			ScriptErrorStream errors;
			static_cast<void>(errors.Add({ .Script = "Assets/Scripts/Old.luau", .Line = 3, .Message = "retained old VM fault" }));
			bool writable = false;
			std::optional<ReplayDocument> saved;
			std::vector<uint64_t> released;
			RuntimeAutomationServerSpecification spec;
			spec.GameName = "Tiny";
			spec.ScriptErrors = &errors;
			spec.StartRecordingSession = [&active](const PlayStartOptions& options, bool restart) -> Result<PlaySession*>
			{
				CHECK(restart);
				return active->Restart(options);
			};
			spec.DescribeReplayHeader = [&active]() -> Result<ReplayHeader>
			{
				return active->DescribeHeader();
			};
			spec.ValidateReplayOutput = [&writable](std::string_view path) -> Result<std::string>
			{
				CHECK(path == "Local.replay");
				if (!writable)
					return MakeError(ErrorCode::PermissionDenied, "test output is read-only");
				return "user://Replays/" + std::string(path);
			};
			spec.WriteReplay = [&saved](std::string_view path, const ReplayDocument& document) -> Result<std::string>
			{
				saved = document;
				return "user://Replays/" + std::string(path);
			};
			spec.LoadReplay = [&saved](std::string_view path) -> Result<AssetRef<ReplayData>>
			{
				CHECK(path == "user://Replays/Local.replay");
				if (!saved)
					return MakeError(ErrorCode::NotFound, "no recording saved");
				auto replay = CreateRef<ReplayData>();
				replay->Header = saved->Header;
				replay->Events = saved->Events;
				replay->FinalTick = saved->FinalTick;
				replay->FinalStateHash = saved->FinalStateHash;
				return AssetRef<ReplayData>(std::move(replay));
			};
			spec.RestartForReplay = [&active](const ReplayHeader& header) -> Result<PlaySession*>
			{
				PlayStartOptions options;
				options.Seed = header.Seed;
				options.Parameters = header.Parameters;
				options.Lockstep = true;
				return active->Restart(options);
			};
			spec.ReleaseReplayInput = [&released](uint64_t serial)
			{
				released.push_back(serial);
			};
			RuntimeServerFixture fixture(spec);
			active = &fixture;
			const uint64_t initial = fixture.GetSession().GetSerial();
			const Json started = fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true }, { "seed", 59 }, { "parameters", Json{ { "level", 7 } } } });
			REQUIRE_MESSAGE(started.contains("result"), started.dump());
			CHECK(fixture.GetSession().GetSerial() != initial);
			CHECK(fixture.GetSession().GetSeed() == 59);
			CHECK(fixture.GetSession().GetLoadParameters() == Json({ { "level", 7 } }));
			CHECK(fixture.Call("script.errors")["result"]["errors"].size() == 1);
			REQUIRE(fixture.CallPending("play.step", Json{ { "ticks", 2 }, { "render", "none" } }).contains("result"));
			const Json refused = fixture.Call("input.record", Json{ { "action", "stop" }, { "path", "Local.replay" } });
			CHECK(refused["error"]["data"]["errorCode"] == Json("PermissionDenied"));
			REQUIRE(fixture.GetSession().GetRecorder() != nullptr);
			CHECK(fixture.GetSession().GetRecorder()->IsRecording());
			CHECK_FALSE(saved.has_value());
			writable = true;
			// Stop verifies the recording in a session restarted for it (Docs/Decisions/0030-m19-contract.md decision 4), whose
			// replay input it releases once the verification ends.
			const Json stopped = fixture.CallPending("input.record", Json{ { "action", "stop" }, { "path", "Local.replay" } });
			REQUIRE_MESSAGE(stopped.contains("result"), stopped.dump());
			REQUIRE(saved.has_value());
			CHECK(saved->Header.Seed == 59);
			CHECK(saved->FinalTick == 2);
			const uint64_t verifiedSerial = fixture.GetSession().GetSerial();
			REQUIRE(released.size() == 1);
			CHECK(released.front() == verifiedSerial);
			const Json replayed = fixture.CallPending("input.replay", Json{ { "path", stopped["result"]["path"] }, { "verify", true }, { "strictHash", true } });
			REQUIRE_MESSAGE(replayed.contains("result"), replayed.dump());
			CHECK(replayed["result"]["stateHash"] == stopped["result"]["stateHash"]);
			CHECK(fixture.GetSession().GetSerial() != verifiedSerial);
			CHECK(fixture.GetSession().IsPaused());
			CHECK_FALSE(fixture.GetSession().IsLockstep());
			REQUIRE(released.size() == 2);
			CHECK(released.back() == fixture.GetSession().GetSerial());
			CHECK(fixture.Call("script.errors")["result"]["errors"].size() == 1);
		}

		// M16 FX-4: the Runtime's input.record stop runs the same input check as the editor's, through the host's replay restart.
		TEST_CASE("RuntimeAutomationServer: input.record stop refuses a recording whose outcome does not depend on its input")
		{
			RuntimeServerFixture* active = nullptr;
			std::optional<ReplayDocument> saved;
			std::vector<uint64_t> released;
			uint32_t restarts = 0;
			RuntimeAutomationServerSpecification spec;
			spec.GameName = "Tiny";
			spec.StartRecordingSession = [&active](const PlayStartOptions& options, bool) -> Result<PlaySession*>
			{
				return active->Restart(options);
			};
			spec.DescribeReplayHeader = [&active]() -> Result<ReplayHeader>
			{
				return active->DescribeHeader();
			};
			spec.ValidateReplayOutput = [](std::string_view path) -> Result<std::string>
			{
				return "user://Replays/" + std::string(path);
			};
			spec.WriteReplay = [&saved](std::string_view path, const ReplayDocument& document) -> Result<std::string>
			{
				saved = document;
				return "user://Replays/" + std::string(path);
			};
			spec.RestartForReplay = [&active, &restarts](const ReplayHeader& header) -> Result<PlaySession*>
			{
				++restarts;
				PlayStartOptions options;
				options.Seed = header.Seed;
				options.Parameters = header.Parameters;
				options.Lockstep = true;
				options.Paused = true;
				return active->Restart(options);
			};
			spec.ReleaseReplayInput = [&released](uint64_t serial)
			{
				released.push_back(serial);
			};
			RuntimeServerFixture fixture(spec);
			active = &fixture;
			REQUIRE(fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true } }).contains("result"));
			// Nothing in this game reads the keyboard.
			REQUIRE(fixture.CallPending("play.step", Json{ { "ticks", 70 }, { "render", "none" }, { "input", Json::array({ Json{ { "tick", 2 }, { "type", "key" }, { "key", "Space" }, { "state", "tap" } } }) } }).contains("result"));
			const Json refused = fixture.CallPending("input.record", Json{ { "action", "stop" }, { "path", "Idle.replay" } });
			REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
			CHECK(refused["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(refused["error"]["data"]["detail"].dump().find("does not depend on its input") != std::string::npos);
			CHECK(refused["error"]["data"]["inputCheck"]["checkpointsChecked"] == Json(1));
			CHECK_FALSE(saved.has_value());
			// M17 A1: the replay restart runs twice, for the verification with the input and then for the input check, and
			// each playback releases its session's replay input; the session is the input check's.
			CHECK(restarts == 2);
			REQUIRE(released.size() == 2);
			CHECK(released.front() != released.back());
			CHECK(released.back() == fixture.GetSession().GetSerial());
			CHECK(fixture.GetSession().GetTick() == 70);
			CHECK(fixture.GetSession().IsPaused());
			CHECK_FALSE(fixture.GetSession().IsLockstep());
		}

		// Docs/Decisions/0027-m17-contract.md decision 3, A1: the Runtime's input.record stop also replays a recording with
		// input events with its input before its input check, through the host's replay restart. A change that no engine API
		// reported (here a direct write to the recorded world, as a script-table write from script.eval is) is refused at the
		// final hash, and an operational failure names the playback it stopped.
		TEST_CASE("RuntimeAutomationServer: input.record stop verifies a recording with its input before its input check")
		{
			RuntimeServerFixture* active = nullptr;
			std::optional<ReplayDocument> saved;
			std::vector<uint64_t> released;
			uint32_t restarts = 0;
			std::vector<uint32_t> failingRestarts; // the restart calls (1-based) that fail
			auto now = std::chrono::steady_clock::time_point{};
			RuntimeAutomationServerSpecification spec;
			spec.GameName = "Tiny";
			// Every reading moves past PlayStepFrameBudget, so each Poll of a playback advances exactly one tick.
			spec.WallClock = [&now]()
			{
				now += std::chrono::milliseconds(100);
				return now;
			};
			spec.StartRecordingSession = [&active](const PlayStartOptions& options, bool) -> Result<PlaySession*>
			{
				return active->Restart(options);
			};
			spec.DescribeReplayHeader = [&active]() -> Result<ReplayHeader>
			{
				return active->DescribeHeader();
			};
			spec.ValidateReplayOutput = [](std::string_view path) -> Result<std::string>
			{
				return "user://Replays/" + std::string(path);
			};
			spec.WriteReplay = [&saved](std::string_view path, const ReplayDocument& document) -> Result<std::string>
			{
				saved = document;
				return "user://Replays/" + std::string(path);
			};
			spec.RestartForReplay = [&active, &restarts, &failingRestarts](const ReplayHeader& header) -> Result<PlaySession*>
			{
				++restarts;
				if (std::find(failingRestarts.begin(), failingRestarts.end(), restarts) != failingRestarts.end())
					return MakeError(ErrorCode::NotFound, "the replay's scene asset is missing");
				PlayStartOptions options;
				options.Seed = header.Seed;
				options.Parameters = header.Parameters;
				options.Lockstep = true;
				options.Paused = true;
				return active->Restart(options);
			};
			spec.ReleaseReplayInput = [&released](uint64_t serial)
			{
				released.push_back(serial);
			};
			RuntimeServerFixture fixture(spec);
			active = &fixture;
			const Json tap = Json::array({ Json{ { "tick", 2 }, { "type", "key" }, { "key", "Space" }, { "state", "tap" } } });

			// The recorded world moved without any engine call after its last step: replayed with its input, the final hash
			// differs, so Stop refuses before the input check and the session is the verification's.
			REQUIRE(fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true } }).contains("result"));
			REQUIRE(fixture.CallPending("play.step", Json{ { "ticks", 70 }, { "render", "none" }, { "input", tap } }).contains("result"));
			Entity ball = fixture.GetSession().GetScene().FindEntityByPath("/Game/Ball");
			REQUIRE(ball.IsValid());
			ball.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.x += 5.0f;
			});
			const Json diverged = fixture.CallPending("input.record", Json{ { "action", "stop" }, { "path", "Moved.replay" } });
			REQUIRE_MESSAGE(diverged.contains("error"), diverged.dump());
			const Json& data = diverged["error"]["data"];
			CHECK(data["errorCode"] == Json("Validation"));
			const std::string detail = JsonReader(data).ReadMember<std::string>("detail").value_or("");
			CAPTURE(detail);
			CHECK(detail.find("refusing to write 'Moved.replay': replayed with its input, the recording does not reproduce itself: the final state hash at tick 70 is ") != std::string::npos);
			REQUIRE(data.contains("verification"));
			CHECK(data["verification"]["hashMatched"] == Json(false));
			CHECK(data["verification"]["checkpointsChecked"] == Json(1));
			CHECK(detail.find(std::format("is {}, recorded {}; nothing was written", JsonReader(data["verification"]).ReadMember<std::string>("stateHash").value_or("?"),
					  JsonReader(data["verification"]).ReadMember<std::string>("expectedStateHash").value_or("?")))
				!= std::string::npos);
			CHECK_FALSE(data.contains("inputCheck"));
			CHECK_FALSE(saved.has_value());
			CHECK(restarts == 1);
			REQUIRE(released.size() == 1);
			CHECK(released.front() == fixture.GetSession().GetSerial());
			CHECK(fixture.GetSession().GetTick() == 70);
			CHECK(fixture.GetSession().IsPaused());
			CHECK_FALSE(fixture.GetSession().IsLockstep());

			// The verification's restart fails: its context names it, and nothing is written.
			failingRestarts = { 2 };
			REQUIRE(fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true } }).contains("result"));
			REQUIRE(fixture.CallPending("play.step", Json{ { "ticks", 70 }, { "render", "none" }, { "input", tap } }).contains("result"));
			const Json unstarted = fixture.CallPending("input.record", Json{ { "action", "stop" }, { "path", "Unstarted.replay" } });
			REQUIRE_MESSAGE(unstarted.contains("error"), unstarted.dump());
			CHECK(unstarted["error"]["data"]["errorCode"] == Json("NotFound"));
			CHECK(unstarted["error"]["data"]["contexts"] == Json::array({ "while starting the verification of 'Unstarted.replay' with its input; nothing was written" }));
			CHECK_FALSE(saved.has_value());
			CHECK_FALSE(fixture.GetSession().GetRecorder()->IsRecording());

			// The verification passes (nothing in this game reads the keyboard, so the run with the tap reproduces), and the
			// input check's restart fails: its own context names it.
			failingRestarts = { 4 };
			REQUIRE(fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true } }).contains("result"));
			REQUIRE(fixture.CallPending("play.step", Json{ { "ticks", 70 }, { "render", "none" }, { "input", tap } }).contains("result"));
			const Json unchecked = fixture.CallPending("input.record", Json{ { "action", "stop" }, { "path", "Unchecked.replay" } });
			REQUIRE_MESSAGE(unchecked.contains("error"), unchecked.dump());
			CHECK(unchecked["error"]["data"]["errorCode"] == Json("NotFound"));
			CHECK(unchecked["error"]["data"]["contexts"] == Json::array({ "while starting the input check of 'Unchecked.replay'; nothing was written" }));
			CHECK_FALSE(saved.has_value());
			CHECK(restarts == 4);
			// The session is the verification's, paused at its end with lockstep released.
			CHECK(fixture.GetSession().GetTick() == 70);
			CHECK(fixture.GetSession().IsPaused());
			CHECK_FALSE(fixture.GetSession().IsLockstep());

			// A failure during the verification's playback keeps its code and names the verification: its session ticks
			// behind the playback's back (an Advance error), or stops stepping (a cancelled session). The stepped wall clock
			// makes each Poll advance one tick, so the Stop is still pending after the Pump that starts it.
			failingRestarts.clear();
			for (const bool ticked : { true, false })
			{
				CAPTURE(ticked);
				REQUIRE(fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true } }).contains("result"));
				REQUIRE(fixture.CallPending("play.step", Json{ { "ticks", 70 }, { "render", "none" }, { "input", tap } }).contains("result"));
				fixture.GetServer().SubmitInProcess(fixture.GetClient(), RpcRequest{ .Id = Json(ticked ? "stop-ticked" : "stop-cancelled"), .Method = "input.record", .Params = Json{ { "action", "stop" }, { "path", "Interrupted.replay" } }, .TranscriptLine = std::nullopt });
				fixture.GetServer().Pump();
				REQUIRE(fixture.GetServer().TakeInProcessResponses(fixture.GetClient()).empty());
				PlaySession& verification = fixture.GetSession();
				REQUIRE(verification.IsStepping());
				CHECK(verification.GetTick() < 70);
				const uint64_t serial = verification.GetSerial();
				if (ticked)
					verification.Tick();
				else
					verification.SetStepping(false);
				std::vector<Json> responses;
				REQUIRE(Test::WaitUntil([&fixture, &responses]
				{
					fixture.GetServer().Pump();
					responses = fixture.GetServer().TakeInProcessResponses(fixture.GetClient());
					return !responses.empty();
				}));
				REQUIRE(responses.size() == 1);
				const Json& interrupted = responses.front();
				REQUIRE_MESSAGE(interrupted.contains("error"), interrupted.dump());
				const Json& failure = interrupted["error"]["data"];
				CHECK(failure["errorCode"] == Json("Cancelled"));
				REQUIRE_MESSAGE(failure.contains("contexts"), failure.dump());
				CHECK(failure["contexts"] == Json::array({ "while verifying 'Interrupted.replay' with its input; nothing was written" }));
				CHECK_FALSE(saved.has_value());
				// The verification's session, cancelled: paused, with lockstep released.
				CHECK(fixture.GetSession().GetSerial() == serial);
				CHECK(fixture.GetSession().IsPaused());
				CHECK_FALSE(fixture.GetSession().IsLockstep());
			}
		}

		TEST_CASE("RuntimeAutomationServer: a recording owner's disconnect cancels after play.pause releases lockstep")
		{
			RuntimeServerFixture* active = nullptr;
			RuntimeAutomationServerSpecification spec;
			spec.StartRecordingSession = [&active](const PlayStartOptions& options, bool)
			{
				return active->Restart(options);
			};
			spec.DescribeReplayHeader = [&active]() -> Result<ReplayHeader>
			{
				return active->DescribeHeader();
			};
			RuntimeServerFixture fixture(spec);
			active = &fixture;
			REQUIRE(fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true } }).contains("result"));
			REQUIRE(fixture.Call("play.pause").contains("result"));
			CHECK_FALSE(fixture.GetSession().IsLockstep());
			REQUIRE(fixture.GetSession().GetRecorder()->IsRecording());
			fixture.GetServer().DisconnectInProcess(fixture.GetClient());
			CHECK_FALSE(fixture.GetSession().GetRecorder()->IsRecording());
			CHECK(fixture.GetSession().IsPaused());
		}

		TEST_CASE("RuntimeAutomationServer: failed restart preserves the original live session")
		{
			RuntimeAutomationServerSpecification spec;
			spec.StartRecordingSession = [](const PlayStartOptions&, bool) -> Result<PlaySession*>
			{
				return MakeError(ErrorCode::Validation, "invalid replacement scene");
			};
			RuntimeServerFixture fixture(spec);
			const uint64_t serial = fixture.GetSession().GetSerial();
			const Json result = fixture.Call("input.record", Json{ { "action", "start" }, { "restart", true } });
			CHECK(result["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(fixture.GetSession().GetSerial() == serial);
			CHECK_FALSE(fixture.GetSession().GetRecorder()->IsRecording());
			CHECK(fixture.Call("scene.tree", Json{ { "format", "json" } })["result"]["entities"].size() == 2);
		}

		TEST_CASE("RuntimeAutomationServer: disconnect cancels a pending replay and releases its input suppression once")
		{
			RuntimeServerFixture* active = nullptr;
			std::vector<uint64_t> released;
			auto now = std::chrono::steady_clock::time_point{};
			RuntimeAutomationServerSpecification spec;
			spec.WallClock = [&now]
			{
				now += std::chrono::milliseconds(100);
				return now;
			};
			spec.LoadReplay = [&active](std::string_view) -> Result<AssetRef<ReplayData>>
			{
				auto replay = CreateRef<ReplayData>();
				replay->Header = active->DescribeHeader();
				replay->FinalTick = 1000;
				replay->FinalStateHash = "0000000000000000";
				ReplayEvent event;
				event.Tick = 50;
				event.Type = "Key";
				event.KeyName = "A";
				event.State = "Down";
				replay->Events.push_back(event);
				event.Tick = 51;
				event.State = "Up";
				replay->Events.push_back(event);
				event.Tick = 60;
				event.KeyName = "B";
				event.State = "Tap";
				replay->Events.push_back(event);
				return AssetRef<ReplayData>(std::move(replay));
			};
			spec.RestartForReplay = [&active](const ReplayHeader& header)
			{
				PlayStartOptions options;
				options.Seed = header.Seed;
				options.Parameters = header.Parameters;
				options.Lockstep = true;
				return active->Restart(options);
			};
			spec.ReleaseReplayInput = [&released](uint64_t serial)
			{
				released.push_back(serial);
			};
			RuntimeServerFixture fixture(spec);
			active = &fixture;
			auto& server = fixture.GetServer();
			server.SubmitInProcess(fixture.GetClient(), RpcRequest{ .Id = Json(1), .Method = "input.replay", .Params = Json{ { "path", "Assets/Replays/Long.replay" } }, .TranscriptLine = std::nullopt });
			server.Pump();
			CHECK(server.TakeInProcessResponses(fixture.GetClient()).empty());
			CHECK(fixture.GetSession().IsStepping());
			const uint64_t tick = fixture.GetSession().GetTick();
			REQUIRE(tick < 50);
			server.DisconnectInProcess(fixture.GetClient());
			CHECK(fixture.GetSession().IsPaused());
			CHECK_FALSE(fixture.GetSession().IsLockstep());
			CHECK_FALSE(fixture.GetSession().IsStepping());
			REQUIRE(released.size() == 1);
			CHECK(released.front() == fixture.GetSession().GetSerial());
			const ClientId resumed = server.ConnectInProcess("resumed");
			server.SubmitInProcess(resumed, RpcRequest{ .Id = Json(1), .Method = "input.inject", .Params = Json{ { "events", Json::array({ Json{ { "tick", 50 - tick }, { "type", "key" }, { "key", "C" }, { "state", "tap" } } }) } }, .TranscriptLine = std::nullopt });
			server.Pump();
			const auto responses = server.TakeInProcessResponses(resumed);
			REQUIRE(responses.size() == 1);
			REQUIRE_MESSAGE(responses.front().contains("result"), responses.front().dump());
			for (uint64_t applied = tick; applied < 65; ++applied)
			{
				fixture.GetSession().Tick();
				REQUIRE(fixture.GetSession().GetTick() == applied + 1);
				CHECK_FALSE(fixture.GetSession().GetInput().GetDevices().IsKeyDown(InputPhase::Step, Key::A));
				CHECK_FALSE(fixture.GetSession().GetInput().GetDevices().IsKeyDown(InputPhase::Step, Key::B));
				CHECK(fixture.GetSession().GetInput().GetDevices().IsKeyDown(InputPhase::Step, Key::C) == (applied == 50));
			}
			server.DisconnectInProcess(resumed);
			CHECK(released.size() == 1);
		}

		TEST_CASE("RuntimeAutomationServer: serves the Runtime subset and only it")
		{
			RuntimeServerFixture fixture;
			const MethodRegistry& methods = fixture.GetServer().GetMethods();
			for (const char* name : { "session.hello", "session.info", "session.shutdown", "rpc.discover", "scene.tree", "scene.query", "scene.get",
					 "entity.get", "entity.bounds", "log.read", "events.read", "play.pause", "play.resume", "play.step", "play.state",
					 "play.setTimeScale", "play.setWorldPaused", "input.inject", "viewport.screenshot", "physics.bodyInfo", "physics.jointInfo", "physics.vehicleInfo", "physics.ropeInfo", "audio.stats", "stats.get",
					 "script.eval", "script.errors", "play.waitFor", "input.record", "input.replay", "physics2d.raycast", "physics2d.overlap", "physics2d.bodyInfo",
					 "ui.tree", "water.sample" })
			{
				INFO(std::string(name));
				const MethodDescriptor* method = methods.Find(name);
				REQUIRE(method != nullptr);
				CHECK(method->Specification.AvailableInRuntime);
			}
			// Editor-only methods are not served.
			for (const char* name : { "play.start", "play.stop", "entity.create", "entity.update", "scene.new", "scene.diff", "docs.get", "project.export", "test.run", "script.write", "script.check", "script.reload" })
			{
				INFO(std::string(name));
				CHECK(methods.Find(name) == nullptr);
			}
		}

		TEST_CASE("RuntimeAutomationServer: play.step in process advances the Runtime's session")
		{
			RuntimeServerFixture fixture;
			RuntimeAutomationServer& server = fixture.GetServer();
			const ClientId client = fixture.GetClient();
			server.SubmitInProcess(client, RpcRequest{ .Id = Json(1), .Method = "play.pause", .Params = Json::object(), .TranscriptLine = std::nullopt });
			server.SubmitInProcess(client, RpcRequest{ .Id = Json(2), .Method = "play.step", .Params = Json{ { "ticks", 5 } }, .TranscriptLine = std::nullopt });
			std::vector<Json> responses;
			for (int pump = 0; pump < 100 && responses.size() < 2; ++pump)
			{
				server.Pump();
				for (Json& response : server.TakeInProcessResponses(client))
					responses.push_back(std::move(response));
			}
			REQUIRE(responses.size() == 2);
			CHECK(responses[1]["result"]["tick"] == Json(5));
			CHECK(fixture.GetSession().GetTick() == 5);
			// "_meta" reports the session's state (§13.4).
			CHECK(responses[1]["result"]["_meta"]["playState"] == Json("Paused"));
			CHECK(responses[1]["result"]["_meta"]["tick"] == Json(5));
		}

		TEST_CASE("RuntimeAutomationServer: session.info reports the game, its play state and its clients")
		{
			RuntimeServerFixture fixture({ .GameName = "Tiny",
				.GameVersion = "0.3.0",
				.GameLabel = "demo",
				.Headless = true,
				.RendererName = "none",
				.ScenePath = "Assets/Scenes/Main.scene" });
			const Json info = fixture.Call("session.info");
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(info) == 0, info.dump());
			const Json& result = info["result"];
			CHECK(result["project"]["open"] == Json(true));
			CHECK(result["project"]["name"] == Json("Tiny"));
			CHECK(result["project"]["projectFile"] == Json(""));
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3I): the manifest's version and
			// label, never a development build ("SessionMethods: session.info's project names its version, label and
			// development flag").
			CHECK(result["project"]["version"] == Json("0.3.0"));
			CHECK(result["project"]["label"] == Json("demo"));
			CHECK(result["project"]["development"] == Json(false));
			// The game's scene, its only one, which it never saves (M16 friction S2-03).
			CHECK(result["scene"]["path"] == Json("Assets/Scenes/Main.scene"));
			CHECK(result["scene"]["dirty"] == Json(false));
			CHECK(result["scene"]["entityCount"] == Json(2));
			CHECK(result["readOnly"] == Json(true));
			CHECK(result["headless"] == Json(true));
			// The editor's --headless-game-view alone (ADR 0038, friction F15).
			REQUIRE(result.contains("headlessGameView"));
			CHECK(result["headlessGameView"] == Json(false));
			CHECK(result["renderer"] == Json("none"));
			CHECK(result["playState"] == Json("Play"));
			CHECK(result["pid"] == Json(Process::GetCurrentId()));
			REQUIRE(result["clients"].size() == 1);
			CHECK(result["clients"][0]["name"] == Json("test"));
			CHECK(result["capabilities"].dump().contains("pendingOperations"));
			CHECK_FALSE(result["capabilities"].dump().contains("dryRun"));

			fixture.GetSession().SetPaused(true);
			CHECK(fixture.Call("session.info")["result"]["playState"] == Json("Paused"));
		}

		TEST_CASE("RuntimeAutomationServer: the scene and entity reads address the play scene")
		{
			// The Runtime has no edit scene (§13.4 "Target").
			RuntimeServerFixture fixture;
			const Json tree = fixture.Call("scene.tree", Json{ { "format", "Json" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(tree) == 0, tree.dump());
			CHECK(tree["result"]["entities"].size() == 2);
			CHECK(tree["result"]["scene"]["entityCount"] == Json(2));
			CHECK(tree["result"]["scene"]["dirty"] == Json(false));

			const Json ball = fixture.Call("entity.get", Json{ { "entity", "/Game/Ball" }, { "target", "play" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(ball) == 0, ball.dump());
			CHECK(ball["result"]["entity"]["name"] == Json("Ball"));

			const Json query = fixture.Call("scene.query", Json{ { "where", Json{ { "name", "B*" } } } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(query) == 0, query.dump());
			CHECK(query["result"]["total"] == Json(1));

			const Json document = fixture.Call("scene.get");
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(document) == 0, document.dump());
			CHECK(document["result"]["scene"]["Format"] == Json("Scene"));

			const Json edit = fixture.Call("scene.tree", Json{ { "target", "edit" } });
			CHECK(RuntimeServerFixture::GetErrorCode(edit) == static_cast<int64_t>(RpcErrorCode::InvalidState));
			CHECK(edit["error"]["data"]["issues"][0]["pointer"] == Json("/target"));

			// Without the game's asset manager entity.bounds cannot read meshes.
			const Json bounds = fixture.Call("entity.bounds", Json{ { "entities", Json::array({ "/Game" }) } });
			CHECK(RuntimeServerFixture::GetErrorCode(bounds) == static_cast<int64_t>(RpcErrorCode::Unsupported));
		}

		// ADR 0038, friction F25: the scene block names the file the session's current scene came from, the start scene's
		// until a Scene.Load names another, as the editor's play scene does; session.info's scene is the same.
		TEST_CASE("RuntimeAutomationServer: the scene summary names the scene file the current scene came from")
		{
			// A "Next" scene of three entities that a Scene.Load reads, and the start scene's asset, of which only the path is
			// read (the session starts from the fixture's scene), holding the same document.
			const Scope<TypeRegistry> types = CreateRuntimeRegistry();
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0);
			const Scope<Scene> authored = Scene::Create({ .Name = "Next", .Registry = types.get(), .IdGenerator = &ids });
			for (const char* name : { "Floor", "Ball", "Goal" })
				static_cast<void>(authored->CreateEntity(name));
			Result<Json> document = SceneSerializer::ToJson(*authored);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			const Ref<SceneData> next = CreateRef<SceneData>();
			next->Document = CreateRef<const Json>(std::move(*document));
			const AssetHandle startHandle(0x7f2501);
			const AssetHandle nextHandle(0x7f2502);
			Test::InMemoryAssetManager assets;
			assets.Publish(startHandle, next, "Assets/Scenes/Main.scene");
			assets.Publish(nextHandle, next, "Assets/Scenes/Next.scene");
			RuntimeServerFixture fixture({ .GameName = "Tiny", .Assets = &assets, .ScenePath = "Assets/Scenes/Main.scene" }, {},
				[&assets, startHandle](PlaySessionSpecification& session)
			{
				session.Assets = &assets;
				session.SceneAsset = startHandle;
			});
			const Json started = fixture.Call("scene.tree", Json{ { "format", "Json" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(started) == 0, started.dump());
			CHECK(started["result"]["scene"]["path"] == Json("Assets/Scenes/Main.scene"));
			CHECK(started["result"]["scene"]["name"] == Json("Test"));

			const Json loading = fixture.Call("script.eval", Json{ { "context", "play" }, { "code", "Scene.Load(Assets.Load(\"Assets/Scenes/Next.scene\"))" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(loading) == 0, loading.dump());
			fixture.GetSession().Tick();
			REQUIRE(fixture.GetSession().GetCurrentSceneAsset() == nextHandle);
			const Json loaded = fixture.Call("scene.tree", Json{ { "format", "Json" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(loaded) == 0, loaded.dump());
			const Json& scene = loaded["result"]["scene"];
			CHECK(scene["path"] == Json("Assets/Scenes/Next.scene"));
			CHECK(scene["name"] == Json("Next"));
			CHECK(scene["entityCount"] == Json(3));
			CHECK(scene["dirty"] == Json(false));
			CHECK(fixture.Call("session.info")["result"]["scene"]["path"] == Json("Assets/Scenes/Next.scene"));
		}

		// M20 (Docs/Decisions/0031-m20-contract.md decision 16): the Runtime has no open scenes, so a scene target, a path or an
		// id alike, is refused as target "edit" is, and nothing runs.
		TEST_CASE("RuntimeAutomationServer: a scene target is refused with InvalidState at /scene")
		{
			RuntimeServerFixture fixture;
			for (const Json& scene : { Json("Assets/Scenes/Main.scene"), Json(1) })
			{
				CAPTURE(scene.dump());
				const Json tree = fixture.Call("scene.tree", Json{ { "format", "Json" }, { "scene", scene } });
				CHECK(RuntimeServerFixture::GetErrorCode(tree) == static_cast<int64_t>(RpcErrorCode::InvalidState));
				CHECK(tree["error"]["data"]["issues"][0]["pointer"] == Json("/scene"));
			}
			const Json untargeted = fixture.Call("scene.tree", Json{ { "format", "Json" } });
			CHECK(RuntimeServerFixture::GetErrorCode(untargeted) == 0);
		}

		TEST_CASE("RuntimeAutomationServer: physics.bodyInfo answers for an entity of the Runtime's session")
		{
			// The ball has no collider, so no body (§13.5: physics.bodyInfo is in the Runtime subset).
			RuntimeServerFixture fixture;
			const Json ball = fixture.Call("physics.bodyInfo", Json{ { "entity", "/Game/Ball" } });
			CHECK(RuntimeServerFixture::GetErrorCode(ball) == static_cast<int64_t>(RpcErrorCode::NotFound));
			CHECK(ball["error"]["data"]["issues"][0]["pointer"] == Json("/entity"));
			const Json missing = fixture.Call("physics.bodyInfo", Json{ { "entity", "/Nobody" } });
			CHECK(RuntimeServerFixture::GetErrorCode(missing) == static_cast<int64_t>(RpcErrorCode::NotFound));
		}

		TEST_CASE("RuntimeAutomationServer: physics.bodyInfo reports a body of the Runtime's session")
		{
			// A floor with a Static RigidBody and a box collider: the Runtime's session created its body.
			RuntimeServerFixture fixture({ .GameName = "Tiny" }, [](Scene& scene)
			{
				Entity ground = scene.CreateEntity("Floor");
				ground.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Static });
				ground.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(5.0f, 0.5f, 5.0f) });
			});
			const Json info = fixture.Call("physics.bodyInfo", Json{ { "entity", "/Floor" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(info) == 0, info.dump());
			const Json& result = info["result"];
			CHECK(result["entity"]["name"] == Json("Floor"));
			CHECK(result["body"]["id"] == result["entity"]["id"]);
			CHECK(result["origin"] == Json("RigidBody"));
			CHECK(result["type"] == Json("Static"));
			CHECK(result["layer"] == Json("Default"));
			CHECK(result["colliders"].size() == 1);
			CHECK(result["contacts"].empty());
			CHECK(result["tick"] == Json(0));
			CHECK(JsonReader(result["boundsMax"][0]).ReadFloat().value_or(0.0f) == doctest::Approx(5.0f));
		}

		// M37 (Docs/Decisions/0054-m37-joints.md decision 10): physics.jointInfo is in the Runtime subset and reads the Runtime's
		// own session, through its host's context: a bob on a 2 m rope from a static post, which the session joined at tick 0,
		// and the post, which holds no joint.
		TEST_CASE("RuntimeAutomationServer: physics.jointInfo reports a joint of the Runtime's session")
		{
			RuntimeServerFixture fixture({ .GameName = "Tiny" }, [](Scene& scene)
			{
				Entity post = scene.CreateEntity("Post");
				post.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 5.0f, 0.0f);
				});
				post.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Static });
				post.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.1f) });
				Entity bob = scene.CreateEntity("Bob");
				bob.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 3.0f, 0.0f);
				});
				bob.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Dynamic });
				bob.AddComponent<SphereColliderComponent>(SphereColliderComponent{ .Radius = 0.1f });
				bob.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = post.GetUUID(), .MinDistance = 0.0f, .MaxDistance = 2.0f });
			});
			const Json info = fixture.Call("physics.jointInfo", Json{ { "entity", "/Bob" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(info) == 0, info.dump());
			const Json& result = info["result"];
			CHECK(result["entity"]["name"] == Json("Bob"));
			CHECK(result["type"] == Json("Distance"));
			CHECK(result["body"]["name"] == Json("Bob"));
			CHECK(result["connectedBody"]["name"] == Json("Post"));
			CHECK(result["created"] == Json(true));
			CHECK(result["broken"] == Json(false));
			CHECK(JsonReader(result["distance"]).ReadFloat().value_or(0.0f) == doctest::Approx(2.0f).epsilon(1.0e-3));
			CHECK(result["tick"] == Json(0));
			const Json post = fixture.Call("physics.jointInfo", Json{ { "entity", "/Post" } });
			CHECK(RuntimeServerFixture::GetErrorCode(post) == static_cast<int64_t>(RpcErrorCode::NotFound));
			CHECK(post["error"]["data"]["issues"][0]["pointer"] == Json("/entity"));
		}

		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): physics.ropeInfo is in the Runtime subset and reads the Runtime's own
		// session, through its host's context: a box on a 2 m rope from a static post, which the session made at tick 0, and the
		// post's own entity, which holds no rope.
		TEST_CASE("RuntimeAutomationServer: physics.ropeInfo reports a rope of the Runtime's session")
		{
			RuntimeServerFixture fixture({ .GameName = "Tiny" }, [](Scene& scene)
			{
				Entity box = scene.CreateEntity("Box");
				box.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 2.75f, 0.0f);
				});
				box.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Dynamic });
				box.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.25f) });
				Entity post = scene.CreateEntity("Post");
				post.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 5.0f, 0.0f);
				});
				post.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Static });
				post.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.1f) });
				Entity hook = scene.CreateEntity("Hook", post);
				hook.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = box.GetUUID(),
					.Anchor = glm::vec3(0.0f, -0.1f, 0.0f),
					.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
					.Length = 2.0f });
			});
			const Json info = fixture.Call("physics.ropeInfo", Json{ { "entity", "/Post/Hook" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(info) == 0, info.dump());
			const Json& result = info["result"];
			CHECK(result["entity"]["name"] == Json("Hook"));
			CHECK(result["body"]["name"] == Json("Post"));
			CHECK(result["connectedBody"]["name"] == Json("Box"));
			CHECK(result["created"] == Json(true));
			CHECK(result["attached"] == Json(true));
			CHECK(JsonReader(result["length"]).ReadFloat().value_or(0.0f) == doctest::Approx(2.0f));
			CHECK(JsonReader(result["start"]["position"][1]).ReadFloat().value_or(0.0f) == doctest::Approx(4.9f).epsilon(1.0e-3));
			CHECK(result["points"].size() >= 2);
			CHECK(result["tick"] == Json(0));
			const Json post = fixture.Call("physics.ropeInfo", Json{ { "entity", "/Post" } });
			CHECK(RuntimeServerFixture::GetErrorCode(post) == static_cast<int64_t>(RpcErrorCode::NotFound));
			CHECK(post["error"]["data"]["issues"][0]["pointer"] == Json("/entity"));
		}

		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): physics.vehicleInfo is in the Runtime subset and reads the
		// Runtime's own session, through its host's context: a cart on two wheels, which the session made at tick 0, asked about
		// through itself and through a wheel, and the ground, which is neither a vehicle nor a wheel.
		TEST_CASE("RuntimeAutomationServer: physics.vehicleInfo reports a vehicle of the Runtime's session")
		{
			RuntimeServerFixture fixture({ .GameName = "Tiny" }, [](Scene& scene)
			{
				Entity ground = scene.CreateEntity("Ground");
				ground.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, -0.5f, 0.0f);
				});
				ground.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Static });
				ground.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(10.0f, 0.5f, 10.0f) });
				Entity cart = scene.CreateEntity("Cart");
				cart.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 1.0f, 0.0f);
				});
				cart.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Dynamic });
				cart.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.5f, 0.25f, 1.0f) });
				std::array<UUID, 2> wheels{};
				for (size_t index = 0; index < wheels.size(); ++index)
				{
					Entity wheel = scene.CreateEntity(index == 0 ? "Left" : "Right", cart);
					wheel.Patch<TransformComponent>([index](TransformComponent& transform)
					{
						transform.Translation = glm::vec3(index == 0 ? -0.6f : 0.6f, -0.5f, 0.0f);
					});
					wheel.AddComponent<VehicleWheelComponent>();
					wheels[index] = wheel.GetUUID();
				}
				cart.AddComponent<WheeledVehicleComponent>(WheeledVehicleComponent{ .Differentials = { VehicleDifferential{ .LeftWheel = wheels[0], .RightWheel = wheels[1] } } });
			});
			const Json info = fixture.Call("physics.vehicleInfo", Json{ { "entity", "/Cart" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(info) == 0, info.dump());
			const Json& result = info["result"];
			CHECK(result["entity"]["name"] == Json("Cart"));
			CHECK(result["body"]["name"] == Json("Cart"));
			CHECK(result["created"] == Json(true));
			CHECK(JsonReader(result["engineRpm"]).ReadFloat().value_or(0.0f) == doctest::Approx(1000.0f));
			REQUIRE(result["wheels"].size() == 2);
			CHECK(result["wheels"][0]["entity"]["path"] == Json("/Cart/Left"));
			CHECK(result["wheels"][1]["entity"]["path"] == Json("/Cart/Right"));
			CHECK(result["tick"] == Json(0));
			// A wheel's entity names its vehicle.
			const Json byWheel = fixture.Call("physics.vehicleInfo", Json{ { "entity", "/Cart/Right" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(byWheel) == 0, byWheel.dump());
			CHECK(byWheel["result"]["entity"]["name"] == Json("Cart"));
			const Json ground = fixture.Call("physics.vehicleInfo", Json{ { "entity", "/Ground" } });
			CHECK(RuntimeServerFixture::GetErrorCode(ground) == static_cast<int64_t>(RpcErrorCode::NotFound));
			CHECK(ground["error"]["data"]["issues"][0]["pointer"] == Json("/entity"));
		}

		// M21's milestone review (Docs/Decisions/0032-m21-contract.md decisions 15 and 27): physics2d.raycast, physics2d.overlap
		// and physics2d.bodyInfo are in the Runtime subset (§13.5) and read the Runtime's own session: a static 2D floor and a
		// Dynamic crate above it, which the session created at tick 0, and an entity without a 2D body.
		TEST_CASE("RuntimeAutomationServer: the physics2d methods read the 2D bodies of the Runtime's session")
		{
			RuntimeServerFixture fixture({ .GameName = "Tiny" }, [](Scene& scene)
			{
				Entity floor = scene.CreateEntity("Floor");
				floor.AddComponent<RigidBody2DComponent>(RigidBody2DComponent{ .Type = BodyType::Static });
				floor.AddComponent<BoxCollider2DComponent>(BoxCollider2DComponent{ .HalfExtents = glm::vec2(5.0f, 0.5f) });
				Entity crate = scene.CreateEntity("Crate");
				crate.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 3.0f, 0.0f);
				});
				crate.AddComponent<RigidBody2DComponent>();
				crate.AddComponent<BoxCollider2DComponent>();
				static_cast<void>(scene.CreateEntity("Marker"));
			});
			// A ray straight down meets the crate's top (y = 3.5), then the floor's (y = 0.5), by distance.
			const Json ray = fixture.Call("physics2d.raycast", Json{ { "origin", Json::array({ 0, 10 }) }, { "direction", Json::array({ 0, -1 }) }, { "maxDistance", 20 }, { "all", true } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(ray) == 0, ray.dump());
			const Json& hits = ray["result"]["hits"];
			REQUIRE(hits.size() == 2);
			CHECK(hits[0]["entity"]["name"] == Json("Crate"));
			CHECK(JsonReader(hits[0]["distance"]).ReadFloat().value_or(0.0f) == doctest::Approx(6.5f));
			CHECK(JsonReader(hits[0]["normal"][1]).ReadFloat().value_or(0.0f) == doctest::Approx(1.0f));
			CHECK(hits[1]["entity"]["name"] == Json("Floor"));
			CHECK(JsonReader(hits[1]["distance"]).ReadFloat().value_or(0.0f) == doctest::Approx(9.5f));
			CHECK(ray["result"]["tick"] == Json(0));
			// A box over the floor's right half overlaps the floor alone.
			const Json overlap = fixture.Call("physics2d.overlap", Json{ { "shape", "Box" }, { "center", Json::array({ 3, 0 }) }, { "halfExtents", Json::array({ 0.5, 0.25 }) } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(overlap) == 0, overlap.dump());
			REQUIRE(overlap["result"]["entities"].size() == 1);
			CHECK(overlap["result"]["entities"][0]["name"] == Json("Floor"));
			// The crate's own body, Dynamic, at its place; an entity without a 2D body is NotFound at /entity.
			const Json info = fixture.Call("physics2d.bodyInfo", Json{ { "entity", "/Crate" } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(info) == 0, info.dump());
			const Json& body = info["result"];
			CHECK(body["body"]["name"] == Json("Crate"));
			CHECK(body["origin"] == Json("RigidBody"));
			CHECK(body["type"] == Json("Dynamic"));
			REQUIRE(body["position"].size() == 2);
			CHECK(JsonReader(body["position"][1]).ReadFloat().value_or(0.0f) == doctest::Approx(3.0f));
			const Json none = fixture.Call("physics2d.bodyInfo", Json{ { "entity", "/Marker" } });
			CHECK(RuntimeServerFixture::GetErrorCode(none) == static_cast<int64_t>(RpcErrorCode::NotFound));
			CHECK(none["error"]["data"]["issues"][0]["pointer"] == Json("/entity"));
		}

		TEST_CASE("RuntimeAutomationServer: a disconnect releases the client's lockstep and pauses play")
		{
			// §13.2 "Disconnect".
			RuntimeServerFixture fixture;
			PlaySession& session = fixture.GetSession();
			const uint64_t cursor = fixture.GetEvents().GetNextSeq();
			session.SetLockstep(true, fixture.GetClient());
			fixture.GetServer().DisconnectInProcess(fixture.GetClient());
			CHECK_FALSE(session.IsLockstep());
			CHECK(session.IsPaused());
			const EventReadResult events = fixture.GetEvents().Read(cursor);
			REQUIRE(events.Events.size() == 2);
			CHECK(events.Events[0].Type == EngineEventType::PlayStateChanged);
			CHECK(events.Events[0].Name == "Paused");
			CHECK(events.Events[1].Type == EngineEventType::AutomationClientDisconnected);
			CHECK(events.Events[1].Name == "test");
		}

		TEST_CASE("RuntimeAutomationServer: session.shutdown requests the exit")
		{
			// The Runtime saves nothing: it has no scene file.
			RuntimeServerFixture fixture;
			CHECK_FALSE(fixture.GetServer().GetShutdownRequest().has_value());
			const Json shutdown = fixture.Call("session.shutdown", Json{ { "save", true } });
			REQUIRE_MESSAGE(RuntimeServerFixture::GetErrorCode(shutdown) == 0, shutdown.dump());
			CHECK(shutdown["result"]["saved"] == Json(false));
			CHECK(fixture.GetServer().GetShutdownRequest() == std::optional<int>(0));
		}

		TEST_CASE("RuntimeAutomationServer: a listening server writes its session file under the game's name")
		{
			// §13.2: a client finds an exported game by its name.
			const Test::TempDirectory directory("RuntimeSessionFile");
			const std::filesystem::path sessions = directory / "Tiny/Automation/Sessions";
			{
				RuntimeServerFixture fixture({ .Listen = true, .GameName = "Tiny", .SessionsDirectory = sessions });
				CHECK(fixture.GetServer().GetPort() != 0);
				const Result<std::string> text = FileSystem::ReadText(SessionFile::GetPath(sessions, Process::GetCurrentId()));
				REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
				CHECK(text->contains("\"projectPath\": \"Tiny\""));
			}
			std::error_code error;
			CHECK_FALSE(std::filesystem::exists(SessionFile::GetPath(sessions, Process::GetCurrentId()), error));
		}

		// M12 (Docs/Decisions/0015-m12-decisions.md): audio.stats is in the Runtime subset (§13.5), listed in "serves the Runtime
		// subset and only it".
		TEST_CASE("RuntimeAutomationServer: audio.stats reports the game's audio engine")
		{
			VirtualFileSystem vfs;
			Result<Scope<AudioEngine>> audio = AudioEngine::Create({ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(audio.has_value(), audio.error().ToString());
			{
				RuntimeServerFixture fixture({ .GameName = "Tiny", .Audio = audio->get() });
				const MethodDescriptor* method = fixture.GetServer().GetMethods().Find("audio.stats");
				REQUIRE(method != nullptr);
				CHECK(method->Specification.AvailableInRuntime);
				const Json stats = fixture.Call("audio.stats");
				REQUIRE(stats.contains("result"));
				CHECK(stats["result"]["deviceState"] == Json("None"));
				CHECK(stats["result"]["voiceCount"] == Json(0));
			}
			RuntimeServerFixture silent;
			CHECK(RuntimeServerFixture::GetErrorCode(silent.Call("audio.stats")) != 0);
		}
	}

}
