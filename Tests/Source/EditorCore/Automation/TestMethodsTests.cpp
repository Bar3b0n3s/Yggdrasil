#include "TestsPCH.h"
#include "EditorCore/Automation/TestMethods.h"

#include "EditorCore/Automation/ScreenshotMethods.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Automation/Methods/ScreenshotMethods.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptError.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/ReplayPlayer.h"
#include "Support/AutomationTestClient.h"
#include "Support/ExpectLog.h"
#include "Support/WaitUntil.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace {

		template<typename TClient>
		Json CallTestMethod(TClient& fixture, std::string_view method, const Json& params)
		{
			auto result = fixture.Call(method, params);
			REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error().ToString()));
			// Coverage can exceed the protocol's inline limit. Inspect the complete report that a real client reads.
			if (JsonReader(*result).ReadMember<bool>("truncated").value_or(false))
			{
				const auto path = JsonReader(*result).ReadMember<std::string>("path");
				REQUIRE(path);
				const auto text = FileSystem::ReadText(FileSystem::PathFromUtf8(*path));
				REQUIRE_MESSAGE(text, (text ? "" : text.error().ToString()));
				result = JsonReader::Parse(*text);
				REQUIRE_MESSAGE(result, (result ? "" : result.error().ToString()));
			}
			return std::move(*result);
		}

		// The result of a test.run response that arrived without waiting (Submit), read from its offloaded report when it
		// was too large to send inline, as CallTestMethod does.
		Json ReadRunResult(const Json& response)
		{
			REQUIRE_MESSAGE(response.contains("result"), response.dump());
			const Json& result = response["result"];
			if (!JsonReader(result).ReadMember<bool>("truncated").value_or(false))
				return result;
			const auto path = JsonReader(result).ReadMember<std::string>("path");
			REQUIRE(path);
			const auto text = FileSystem::ReadText(FileSystem::PathFromUtf8(*path));
			REQUIRE_MESSAGE(text, (text ? "" : text.error().ToString()));
			auto parsed = JsonReader::Parse(*text);
			REQUIRE_MESSAGE(parsed, (parsed ? "" : parsed.error().ToString()));
			return std::move(*parsed);
		}

		// The responses and $/progress notifications of an in-process client that asked for progress (Architecture §13.2
		// "Progress"), after it submits `method` with `params` on `server`: pumps until the response arrives (at most 2000
		// pumps) and returns the notifications' params in order, with the response in `response`.
		std::vector<Json> CallNotingProgress(AutomationServer& server, std::string_view method, const Json& params, Json& response)
		{
			const ClientId client = server.ConnectInProcess("agent", { .OffloadLargeResults = true, .Progress = true });
			server.SubmitInProcess(client, RpcRequest{ .Id = Json(1), .IsNotification = false, .Method = std::string(method), .Params = params, .TranscriptLine = std::nullopt });
			std::vector<Json> progress;
			for (uint32_t pump = 0; pump < 2000 && response.is_null(); ++pump)
			{
				server.Pump();
				for (Json& message : server.TakeInProcessResponses(client))
				{
					if (message.contains("id"))
						response = std::move(message);
					else
					{
						CHECK(message["method"] == Json("$/progress"));
						CHECK(message["params"]["id"] == Json(1));
						CHECK(message["params"]["method"] == Json(std::string(method)));
						progress.push_back(std::move(message["params"]));
					}
				}
			}
			REQUIRE_MESSAGE(response.contains("result"), response.dump());
			server.DisconnectInProcess(client);
			return progress;
		}

		// The "stage" of each notification in order, each once where it repeats.
		std::vector<std::string> StagesOf(const std::vector<Json>& progress)
		{
			std::vector<std::string> stages;
			for (const Json& params : progress)
			{
				std::string stage = JsonReader(params["stage"]).ReadString().value_or(std::string());
				if (stages.empty() || stages.back() != stage)
					stages.push_back(std::move(stage));
			}
			return stages;
		}

		template<typename TClient>
		void WriteSuite(TClient& fixture, std::string_view source)
		{
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Contract.test.luau" }, { "source", source } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "" }, { "Modes", Json::array({ "Editor" }) } } }) } } } } } });
		}

		// M67: the open scene of the project path `path` made the active one.
		void ActivateScene(Test::AutomationFixture& fixture, std::string_view path)
		{
			const Result<VfsPath> file = VfsPath::Create("project", path);
			REQUIRE(file.has_value());
			const OpenSceneId id = fixture.GetEditor().FindOpenScene(*file);
			REQUIRE(id != NoOpenScene);
			CallTestMethod(fixture, "scene.activate", Json{ { "scene", id } });
		}

		// M67: a saved scene Assets/Scenes/<name>.scene, made in its own tab with the entities `entities` (entity.create's
		// params each), then closed with Main.scene active again.
		void MakeScene(Test::AutomationFixture& fixture, std::string_view name, const std::vector<Json>& entities)
		{
			CallTestMethod(fixture, "scene.new", Json{ { "path", std::format("Assets/Scenes/{}.scene", name) }, { "keepOpen", true } });
			for (const Json& entity : entities)
				CallTestMethod(fixture, "entity.create", entity);
			CallTestMethod(fixture, "scene.close", Json{ { "save", true } });
			ActivateScene(fixture, "Assets/Scenes/Main.scene");
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): an island Assets/Scenes/<name>.scene whose Rock
		// draws the built-in cube with its own material Assets/Materials/<name>.material, which is released (registered, not
		// loaded), so the first session that places the island streams it. Returns the material.
		AssetHandle MakeIsland(Test::AutomationFixture& fixture, std::string_view name)
		{
			const std::string material = std::format("Assets/Materials/{}.material", name);
			CallTestMethod(fixture, "asset.create", Json{ { "type", "Material" }, { "path", material } });
			MakeScene(fixture, name,
				{ Json{ { "name", "Rock" }, { "components", Json{ { "MeshRenderer", Json{ { "Mesh", "engine://Meshes/Cube" }, { "Materials", Json::array({ material }) } } } } } } });
			CallTestMethod(fixture, "project.refreshAssets", Json::object());
			EditorAssetManager& assets = fixture.GetEditor().GetAssets();
			const AssetHandle handle = assets.Resolve(material).value_or(AssetHandle());
			REQUIRE(handle.IsValid());
			REQUIRE(assets.Release(handle).has_value());
			return handle;
		}

		// M67: the entity.create params of an anchor `name` whose island `island` loads at the session's start.
		Json StartAnchor(std::string_view name, std::string_view island)
		{
			return Json{ { "name", name }, { "components", Json{ { "SubScene", Json{ { "Scene", std::format("Assets/Scenes/{}.scene", island) }, { "LoadOnStart", true } } } } } };
		}

	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("TestMethods: disconnect restores the suspended session and edit selection without another poll")
		{
			Test::EditorTestFixture fixture("TestRunLease");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto now = std::chrono::steady_clock::time_point{};
			auto specification = Test::MakeTestServerSpecification();
			specification.WallClock = [&now]()
			{
				now += std::chrono::milliseconds(100);
				return now;
			};
			Test::AutomationTestClient client(fixture.GetEditor(), std::move(specification));
			WriteSuite(client, "return Test.Suite('Lease', function() Test.Case('long', function() Test.WaitTicks(1000) end) end)");
			CallTestMethod(client, "entity.create", Json{ { "name", "Selected" } });
			CallTestMethod(client, "play.start", Json::object());
			auto& editor = fixture.GetEditor();
			PlaySession* original = editor.GetPlay().GetSession();
			REQUIRE(original != nullptr);
			const UUID selected = editor.GetScene().FindEntityByPath("/Selected").GetUUID();
			REQUIRE(editor.SetSelection({ selected }, SceneTarget::Edit));
			const auto before = SceneSerializer::SaveToString(editor.GetScene());
			REQUIRE(before.has_value());
			const uint64_t revision = editor.GetRevision();
			const auto history = editor.GetHistory().GetUndoCount();
			const uint64_t tick = original->GetTick();
			static_cast<void>(client.Submit("test.run", Json::object()));
			client.GetServer().Pump();
			REQUIRE(editor.GetPlay().IsTestRunActive());
			CHECK(editor.GetPlay().IsLiveInputSuppressed());
			CHECK(original->IsPaused());
			// Each client is serialized behind its pending operation. A second client exercises admission while the
			// first still owns the run; sending on the first would wait until its run had finished.
			AutomationServer& server = client.GetServer();
			const ClientId observer = server.ConnectInProcess("observer");
			REQUIRE(observer != NoClient);
			const std::array<std::pair<std::string_view, Json>, 3> requests = { {
				{ "play.stop", Json::object() },
				{ "entity.create", Json{ { "name", "Rejected" } } },
				{ "input.inject", Json{ { "events", Json::array() } } },
			} };
			for (const auto& [method, params] : requests)
			{
				server.SubmitInProcess(observer, RpcRequest{ .Id = Json(1), .IsNotification = false, .Method = std::string(method), .Params = params, .TranscriptLine = std::nullopt });
				server.Pump();
				const auto responses = server.TakeInProcessResponses(observer);
				REQUIRE(responses.size() == 1);
				CHECK(responses.front()["error"]["data"]["errorCode"] == Json("InvalidState"));
				CHECK(responses.front()["error"]["message"].dump().contains("a test run owns the editor"));
				REQUIRE(editor.GetPlay().IsTestRunActive());
			}
			// The observation subset UI actions share (EditorContext::CheckTestRunAdmission) stays available.
			server.SubmitInProcess(observer, RpcRequest{ .Id = Json(2), .IsNotification = false, .Method = "scene.tree", .Params = Json::object(), .TranscriptLine = std::nullopt });
			server.Pump();
			const auto reads = server.TakeInProcessResponses(observer);
			REQUIRE(reads.size() == 1);
			CHECK(reads.front().contains("result"));
			server.DisconnectInProcess(observer);
			editor.GetPlay().OnFixedStep();
			CHECK(original->GetTick() == tick);
			client.GetServer().DisconnectInProcess(client.GetClient());
			CHECK_FALSE(editor.GetPlay().IsTestRunActive());
			CHECK_FALSE(editor.GetPlay().IsLiveInputSuppressed());
			CHECK(editor.GetPlay().GetSession() == original);
			CHECK_FALSE(original->IsPaused());
			CHECK_FALSE(original->IsLockstep());
			CHECK(original->GetTick() == tick);
			CHECK(editor.GetSelectionTarget() == SceneTarget::Edit);
			REQUIRE(editor.GetSelection().size() == 1);
			CHECK(editor.GetSelection()[0] == selected);
			CHECK(editor.GetRevision() == revision);
			CHECK(editor.GetHistory().GetUndoCount() == history);
			const auto after = SceneSerializer::SaveToString(editor.GetScene());
			REQUIRE(after.has_value());
			CHECK(*after == *before);
		}

		TEST_CASE("TestMethods: completed runs restore the original lockstep owner and paused state")
		{
			Test::AutomationFixture fixture("TestRunRestore");
			WriteSuite(fixture, "return Test.Suite('Restore', function() Test.Case('short', function() Test.WaitTicks(2) end) end)");
			CallTestMethod(fixture, "play.start", Json{ { "lockstep", true }, { "paused", true } });
			PlaySession* original = fixture.GetEditor().GetPlay().GetSession();
			REQUIRE(original != nullptr);
			const ClientId owner = original->GetLockstepOwner();
			const auto result = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(result["passed"] == Json(true));
			CHECK(fixture.GetEditor().GetPlay().GetSession() == original);
			CHECK(original->IsPaused());
			CHECK(original->IsLockstep());
			CHECK(original->GetLockstepOwner() == owner);
			CHECK(original->GetTick() == 0);
			CHECK_FALSE(fixture.GetEditor().GetPlay().IsTestRunActive());
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the replay preflight's scratch session (test.list
		// and test.run check every replay first) places the replay's start island and ends its islands' ledger before it goes, so
		// its material is released and the run's own sessions stream it. On engine 0.13.0 the preflight left it loaded.
		TEST_CASE("TestMethods: a test run's replay preflight leaves no island's assets loaded")
		{
			Test::AutomationFixture fixture("PreflightIsland");
			const AssetHandle ledge = MakeIsland(fixture, "Ledge");
			CallTestMethod(fixture, "entity.create", StartAnchor("Landfall", "Ledge"));
			CallTestMethod(fixture, "scene.save", Json::object());
			CallTestMethod(fixture, "input.record", Json{ { "action", "start" } });
			CallTestMethod(fixture, "play.step", Json{ { "ticks", 4 }, { "render", "none" } });
			CallTestMethod(fixture, "input.record", Json{ { "action", "stop" }, { "path", "Assets/Tests/Ledge.replay" } });
			CallTestMethod(fixture, "play.stop", Json::object());
			EditorAssetManager& assets = fixture.GetEditor().GetAssets();
			REQUIRE(assets.Release(ledge).has_value());
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array() }, { "Replays", Json::array({ "Assets/Tests/Ledge.replay" }) } } } } } });

			CallTestMethod(fixture, "test.list", Json::object());
			CHECK(assets.GetState(ledge) == AssetState::Unloaded);
			const Json run = CallTestMethod(fixture, "test.run", Json::object());
			CHECK_MESSAGE(run["passed"] == Json(true), run.dump());
			CHECK(assets.GetState(ledge) == AssetState::Unloaded);
		}

		// M67 (decision 3A's table): a test run started during play suspends the play session, whose start island keeps its
		// ledge material loaded; the suite's sessions (discovery's and the case's) place the cove's islands, finding that
		// material loaded (the play session's, never theirs) and streaming the reef's, which each session's end releases. The
		// play session resumes with its island's asset, released at its own end. On engine 0.13.0 the reef's material stayed
		// loaded.
		TEST_CASE("TestMethods: a test run during play releases its own sessions' island assets and leaves the suspended play session's")
		{
			Test::AutomationFixture fixture("TestRunDuringPlay");
			const AssetHandle ledge = MakeIsland(fixture, "Ledge");
			const AssetHandle reef = MakeIsland(fixture, "Reef");
			MakeScene(fixture, "Cove", { StartAnchor("Bay", "Reef"), StartAnchor("Landfall", "Ledge") });
			CallTestMethod(fixture, "entity.create", StartAnchor("Landfall", "Ledge"));
			CallTestMethod(fixture, "scene.save", Json::object());
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Cove.test.luau" }, { "source", "return Test.Suite('Cove', function()\n"
																												 "Test.Case('places both islands', function()\n"
																												 "Test.Expect(Scene.FindByPath('/Bay/Rock') ~= nil)\n"
																												 "Test.Expect(Scene.FindByPath('/Landfall/Rock') ~= nil)\n"
																												 "end)\nend)" } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Cove.test.luau" }, { "Scene", "Assets/Scenes/Cove.scene" }, { "Modes", Json::array({ "Editor" }) } } }) } } } } } });
			EditorAssetManager& assets = fixture.GetEditor().GetAssets();

			CallTestMethod(fixture, "play.start", Json{ { "paused", true } });
			PlaySession* original = fixture.GetEditor().GetPlay().GetSession();
			REQUIRE(original != nullptr);
			REQUIRE(assets.GetState(ledge) == AssetState::Loaded);
			REQUIRE(assets.GetState(reef) == AssetState::Unloaded);
			const Json run = CallTestMethod(fixture, "test.run", Json::object());
			CHECK_MESSAGE(run["passed"] == Json(true), run.dump());
			CHECK(fixture.GetEditor().GetPlay().GetSession() == original);
			CHECK(assets.GetState(reef) == AssetState::Unloaded);
			CHECK(assets.GetState(ledge) == AssetState::Loaded);
			CallTestMethod(fixture, "play.stop", Json::object());
			CHECK(assets.GetState(ledge) == AssetState::Unloaded);
		}

		TEST_CASE("TestMethods: failed discovery leaves the active session and ownership intact")
		{
			Test::AutomationFixture fixture("TestPreflightFailure");
			CallTestMethod(fixture, "play.start", Json{ { "lockstep", true } });
			PlaySession* original = fixture.GetEditor().GetPlay().GetSession();
			REQUIRE(original != nullptr);
			const ClientId owner = original->GetLockstepOwner();
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Missing.test.luau" } } }) } } } } } });
			CHECK(fixture.Request("test.run", Json::object()).contains("error"));
			CHECK(fixture.GetEditor().GetPlay().GetSession() == original);
			CHECK(original->IsLockstep());
			CHECK(original->GetLockstepOwner() == owner);
			CHECK(original->GetTick() == 0);
			CHECK_FALSE(fixture.GetEditor().GetPlay().IsTestRunActive());
		}
		TEST_CASE("TestMethods: list collects case names and locations without executing bodies")
		{
			Test::AutomationFixture fixture("TestList");
			WriteSuite(fixture, "return Test.Suite('Inventory', function()\n"
								"Test.Case('first', function() error('must not execute while listing') end)\n"
								"Test.Case('second', function() Test.Expect(true) end)\nend)");
			const Json listed = CallTestMethod(fixture, "test.list", Json::object());
			REQUIRE(listed["suites"].size() == 1);
			const Json& suite = listed["suites"][0];
			CHECK(suite["name"] == Json("Inventory"));
			REQUIRE(suite["cases"].size() == 2);
			CHECK(suite["cases"][0]["name"] == Json("first"));
			CHECK(suite["cases"][0]["file"] == Json("Assets/Tests/Contract.test.luau"));
			CHECK(suite["cases"][0]["line"] == Json(2));
			CHECK(suite["cases"][1]["name"] == Json("second"));
			CHECK(listed["replays"].empty());
			CHECK(CallTestMethod(fixture, "script.errors", Json::object())["errors"].empty());
		}

		TEST_CASE("TestMethods: run filters suite and case names case-insensitively")
		{
			Test::AutomationFixture fixture("TestRunFilter");
			WriteSuite(fixture, "return Test.Suite('Contract', function()\n"
								"Test.Case('selected', function() Test.Expect(true) end)\n"
								"Test.Case('excluded', function() Test.Fail('not selected') end)\nend)");
			const Json result = CallTestMethod(fixture, "test.run", Json{ { "filter", "cOnTrAcT/SELECTED" } });
			CHECK(result["passed"] == Json(true));
			REQUIRE(result["cases"].size() == 1);
			CHECK(result["cases"][0]["suite"] == Json("Contract"));
			CHECK(result["cases"][0]["case"] == Json("selected"));
			CHECK(result["cases"][0]["status"] == Json("passed"));
			CHECK(result.contains("coverage"));
			CHECK_FALSE(result["jsonPath"].empty());
			CHECK_FALSE(result["junitPath"].empty());
		}

		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decisions 6 and 7): test.run's locale is the locale of every selected suite
		// whose entry names none; an entry's own Locale wins and names its rows; the run's locale must be a tag.
		TEST_CASE("TestMethods: test.run's locale starts the suites that name none in it, and an entry's own Locale names its rows")
		{
			Test::AutomationFixture fixture("TestRunLocale");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Contract.test.luau" }, { "source", "return Test.Suite('Contract', function()\n"
																													 "Test.Case('reads its locale', function() Test.ExpectEqual(Loc.GetLocale(), Scene.GetLoadParameters().Expected) end)\nend)" } });
			const Json inherits{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "" }, { "Modes", Json::array({ "Editor" }) }, { "Parameters", Json{ { "Expected", "ar" } } } };
			Json german = inherits;
			german["Locale"] = "de";
			german["Parameters"] = Json{ { "Expected", "de" } };
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ inherits, german }) } } } } } });
			for (const std::string_view invalid : { "", "de_DE" })
			{
				CAPTURE(invalid);
				const Result<Json> refused = fixture.Call("test.run", Json{ { "locale", invalid } });
				REQUIRE_FALSE(refused.has_value());
				REQUIRE_FALSE(refused.error().GetIssues().empty());
				CHECK(refused.error().GetIssues().front().JsonPointer == "/locale");
			}
			const Json result = CallTestMethod(fixture, "test.run", Json{ { "locale", "ar" } });
			CHECK(result["passed"] == Json(true));
			REQUIRE(result["suites"].size() == 2);
			CHECK(result["suites"][0]["suite"] == Json("Contract"));
			CHECK(result["suites"][0]["locale"] == Json("ar"));
			CHECK(result["suites"][1]["suite"] == Json("Contract (de)"));
			CHECK(result["suites"][1]["locale"] == Json("de"));
			REQUIRE(result["cases"].size() == 2);
			CHECK(result["cases"][1]["suite"] == Json("Contract (de)"));
			const Json germanOnly = CallTestMethod(fixture, "test.run", Json{ { "filter", "Contract (de)/" } });
			REQUIRE(germanOnly["suites"].size() == 1);
			CHECK(germanOnly["passed"] == Json(true));
		}

		// ADR 0038, friction F03: a filtered run resolved every suite of the run's mode, so a suite the filter leaves out that
		// names a scene not made yet refused it. It resolves and validates only the suites and replays the filter selects; a
		// selected suite or replay whose scene is missing still refuses the run, as an unfiltered run does.
		TEST_CASE("TestMethods: a filtered run resolves only the suites its filter selects")
		{
			Test::AutomationFixture fixture("TestRunFilterResolves");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Logic.test.luau" }, { "source", "return Test.Suite('Logic', function()\n"
																												  "Test.Case('adds', function() Test.Expect(1 + 1 == 2) end)\nend)" } });
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Level2.test.luau" }, { "source", "return Test.Suite('Autopilot.Level2', function()\n"
																												   "Test.Case('reaches the goal', function() Test.Expect(true) end)\nend)" } });
			const Json logic{ { "Script", "Assets/Tests/Logic.test.luau" }, { "Scene", "" }, { "Modes", Json::array({ "Editor" }) } };
			const Json level{ { "Script", "Assets/Tests/Level2.test.luau" }, { "Scene", "Assets/Scenes/Level2.scene" }, { "Modes", Json::array({ "Editor" }) } };
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ level, logic }) } } } } } });
			for (const std::string_view filter : { "Logic/", "logic/adds", "adds" })
			{
				CAPTURE(filter);
				const Json result = CallTestMethod(fixture, "test.run", Json{ { "filter", filter } });
				CHECK(result["passed"] == Json(true));
				REQUIRE(result["cases"].size() == 1);
				CHECK(result["cases"][0]["suite"] == Json("Logic"));
			}
			for (const Json& params : { Json::object(), Json{ { "filter", "Autopilot" } }, Json{ { "filter", "Level2/reaches" } } })
			{
				CAPTURE(params.dump());
				const Json refused = fixture.Request("test.run", params);
				CHECK(refused["error"]["data"]["errorCode"] == Json("NotFound"));
			}
			// A replay whose scene asset is gone: only a run whose filter selects it is refused.
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Replays", Json::array({ "Assets/Tests/Replays/*.replay" }) } } } } } });
			CallTestMethod(fixture, "input.record", Json{ { "action", "start" } });
			CallTestMethod(fixture, "play.step", Json{ { "ticks", 3 }, { "render", "none" } });
			CallTestMethod(fixture, "input.record", Json{ { "action", "stop" }, { "path", "Assets/Tests/Replays/Orphan.replay" } });
			CallTestMethod(fixture, "play.stop", Json::object());
			CallTestMethod(fixture, "scene.new", Json{ { "path", "Assets/Scenes/Other.scene" } });
			// The replay no longer imports once its scene is gone.
			Test::ExpectLog orphaned(LogLevel::Error, "replay scene handle is unknown");
			CallTestMethod(fixture, "asset.delete", Json{ { "asset", "Assets/Scenes/Main.scene" } });
			const Json filtered = CallTestMethod(fixture, "test.run", Json{ { "filter", "Logic/" } });
			CHECK(filtered["passed"] == Json(true));
			CHECK(filtered["cases"].size() == 1);
			const Json orphan = fixture.Request("test.run", Json{ { "filter", "Replays/Orphan" } });
			CHECK(orphan["error"]["data"]["errorCode"] == Json("NotFound"));
			CHECK_FALSE(fixture.GetEditor().GetPlay().IsTestRunActive());
		}

		// Docs/Decisions/0026-m16-contract.md, friction S1-02: every test.run result carried several hundred script API
		// coverage counters, so even a small run was offloaded and its summary hid the failures. Without coverage asked for,
		// the result leaves them out (the JSON report keeps them) and names its outcome.
		TEST_CASE("TestMethods: an ordinary run leaves out the coverage counters, stays inline and names its failing cases")
		{
			Test::AutomationFixture fixture("TestRunInline");
			REQUIRE_FALSE(fixture.GetEditor().GetProject().GetSettings().Testing.CoverageGates);
			std::string source = "return Test.Suite('Inline', function()\n";
			for (int index = 0; index < 19; ++index)
				source += std::format("Test.Case('case {}', function() Test.Expect(true) end)\n", index);
			source += "Test.Case('fails', function() Test.Expect(false, 'expected failure') end)\nend)";
			WriteSuite(fixture, source);
			const Json response = fixture.Request("test.run", Json::object());
			REQUIRE_MESSAGE(response.contains("result"), response.dump());
			const Json& result = response["result"];
			REQUIRE_FALSE(result.contains("truncated"));
			CHECK(result["passed"] == Json(false));
			CHECK(result["coverage"]["counters"].empty());
			CHECK(result["counts"] == Json{ { "total", 20 }, { "passed", 19 }, { "failed", 1 }, { "error", 0 }, { "timeout", 0 }, { "skipped", 0 }, { "quit", 0 } });
			CHECK(result["failedCases"] == Json::array({ "Inline/fails" }));
			REQUIRE(result["cases"].size() == 20);
			// The JSON report holds the complete run, counters included.
			const auto text = FileSystem::ReadText(FileSystem::PathFromUtf8(JsonReader(result).ReadMember<std::string>("jsonPath").value_or(std::string())));
			REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
			const auto report = JsonReader::Parse(*text);
			REQUIRE(report.has_value());
			CHECK_FALSE((*report)["coverage"]["counters"].empty());
			CHECK((*report)["cases"] == result["cases"]);
			CHECK((*report)["failedCases"] == result["failedCases"]);

			// coverage: true asks for the counters.
			const Json covered = CallTestMethod(fixture, "test.run", Json{ { "coverage", true } });
			CHECK_FALSE(covered["coverage"]["counters"].empty());
			CHECK(covered["coverage"]["counters"] == (*report)["coverage"]["counters"]);
		}

		// ADR 0022 decisions 3 and 5 (stream A): a coverage run of the editor host observes loads through the editor's asset
		// manager (IFeatureTestHost::GetAssetManager), so the suite script's own load counts for gate 9, and it reports the
		// six evaluated per-mode gates.
		TEST_CASE("TestMethods: a coverage run counts the formats the editor's asset manager loads")
		{
			Test::AutomationFixture fixture("TestRunFormats");
			WriteSuite(fixture, "return Test.Suite('Contract', function()\nTest.Case('passes', function() Test.Expect(true) end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "CoverageGates", true } } } } } });
			const Json result = CallTestMethod(fixture, "test.run", Json::object());
			REQUIRE(result["coverage"]["gates"].size() == 6);
			const Json& counters = result["coverage"]["counters"];
			const auto script = std::ranges::find_if(counters, [](const Json& counter)
			{
				return counter["id"] == Json("format:Script/.luau");
			});
			REQUIRE(script != counters.end());
			CHECK((*script)["count"] != Json(0));
			// The script API counters carry the gate 2 vocabulary of CoverageGates.h (ADR 0022 decision 2).
			const auto expect = std::ranges::find_if(counters, [](const Json& counter)
			{
				return counter["id"] == Json("api:Test.Expect");
			});
			REQUIRE(expect != counters.end());
			CHECK((*expect)["kind"] == Json("function"));
			CHECK((*expect)["count"] != Json(0));
			// Most of the registry is uncovered by one suite, so the gates evaluate and fail the run.
			CHECK(std::ranges::all_of(result["coverage"]["gates"], [](const Json& gate)
			{
				return gate["evaluated"] == Json(true);
			}));
			CHECK(result["passed"] == Json(false));
		}

		TEST_CASE("TestMethods: failed expectations return structured locations and continue the case")
		{
			Test::AutomationFixture fixture("TestRunLocations");
			WriteSuite(fixture, "return Test.Suite('Failures', function()\n"
								"Test.Case('both failures', function()\n"
								"Test.Expect(false, 'first failure')\n"
								"Test.Expect(false, 'second failure')\nend)\nend)");
			const Json result = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(result["passed"] == Json(false));
			REQUIRE(result["cases"].size() == 1);
			const Json& row = result["cases"][0];
			CHECK(row["status"] == Json("failed"));
			CHECK(row["message"] == Json("first failure"));
			CHECK(row["file"] == Json("Assets/Tests/Contract.test.luau"));
			CHECK(row["line"] == Json(3));
			REQUIRE(row["failures"].size() == 2);
			CHECK(row["failures"][1]["line"] == Json(4));
		}

		TEST_CASE("TestMethods: case timeout reports its wait location and permits the next case")
		{
			Test::AutomationFixture fixture("TestRunTimeout");
			WriteSuite(fixture, "return Test.Suite('Timeouts', function()\n"
								"Test.Case('times out', function()\nTest.WaitTicks(100)\nend, { TimeoutTicks = 2 })\n"
								"Test.Case('continues', function() Test.Expect(true) end)\nend)");
			const Json result = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(result["passed"] == Json(false));
			REQUIRE(result["cases"].size() == 2);
			CHECK(result["cases"][0]["status"] == Json("timeout"));
			CHECK(result["cases"][0]["line"] == Json(3));
			CHECK(result["cases"][1]["status"] == Json("passed"));
		}

		// Docs/Decisions/0027-m17-contract.md decision 3, A2 (M17 map GTF-04): a test run plays the saved file of every
		// scene it uses, so a run while that scene was open with unsaved changes silently tested what the editor no longer
		// showed (here a case that looks for the unsaved entity). The run is refused before anything plays when a selected
		// suite is bound to the dirty open scene or a selected replay plays it; an empty-scene suite still runs.
		TEST_CASE("TestMethods: test.run refuses while a selected suite's scene is open with unsaved changes")
		{
			Test::AutomationFixture fixture("TestRunDirtyScene");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Contract.test.luau" }, { "source", "return Test.Suite('Bound', function()\n"
																													 "Test.Case('sees the edit', function() Test.Expect(Scene.FindByName('Unsaved') ~= nil) end)\nend)" } });
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Detached.test.luau" }, { "source", "return Test.Suite('Detached', function()\n"
																													 "Test.Case('runs', function() Test.Expect(true) end)\nend)" } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" }, { "Modes", Json::array({ "Editor" }) } }, Json{ { "Script", "Assets/Tests/Detached.test.luau" }, { "Scene", "" }, { "Modes", Json::array({ "Editor" }) } } }) }, { "Replays", Json::array({ "Assets/Tests/Replays/*.replay" }) } } } } } });
			// A pure determinism replay of the saved Main.scene.
			CallTestMethod(fixture, "input.record", Json{ { "action", "start" } });
			CallTestMethod(fixture, "play.step", Json{ { "ticks", 3 }, { "render", "none" } });
			CallTestMethod(fixture, "input.record", Json{ { "action", "stop" }, { "path", "Assets/Tests/Replays/Recorded.replay" } });
			CallTestMethod(fixture, "play.stop", Json::object());
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Unsaved" } });
			REQUIRE(fixture.GetEditor().IsSceneDirty());

			const std::string_view hint = "scene.save first; test runs play the saved scene file";
			for (const auto& [filter, selected] : { std::pair<std::string, std::string>{ "", "suite 'Bound'" }, std::pair<std::string, std::string>{ "Bound", "suite 'Bound'" },
					 std::pair<std::string, std::string>{ "Recorded.replay", "replay 'Assets/Tests/Replays/Recorded.replay'" } })
			{
				CAPTURE(filter);
				const Json response = fixture.Request("test.run", Json{ { "filter", filter } });
				REQUIRE_MESSAGE(response.contains("error"), response.dump());
				const Json& data = response["error"]["data"];
				CHECK(data["errorCode"] == Json("InvalidState"));
				const std::string detail = JsonReader(data).ReadMember<std::string>("detail").value_or("");
				CHECK(detail.find("'Assets/Scenes/Main.scene' is open with unsaved changes") != std::string::npos);
				CHECK(detail.find(std::format("the selected {} plays its saved file", selected)) != std::string::npos);
				CHECK(JsonReader(data).ReadMember<std::string>("hint").value_or("") == hint);
				// Nothing ran: no report, and the open scene keeps its edit.
				CHECK_FALSE(data.contains("testRun"));
				CHECK(fixture.GetEditor().IsSceneDirty());
			}
			// A suite of no scene does not play the open scene's file.
			const Json detached = CallTestMethod(fixture, "test.run", Json{ { "filter", "Detached" } });
			CHECK(detached["passed"] == Json(true));
			REQUIRE(detached["cases"].size() == 1);
			CHECK(detached["cases"][0]["suite"] == Json("Detached"));
			// Saved, the suite plays what the editor shows.
			CallTestMethod(fixture, "scene.save", Json::object());
			const Json bound = CallTestMethod(fixture, "test.run", Json{ { "filter", "Bound" } });
			CHECK(bound["passed"] == Json(true));
		}

		// A2's other half: only a dirty scene that a selected suite or replay plays refuses a run. A suite bound
		// to another scene plays that scene's saved file while the open scene keeps its unsaved edits.
		TEST_CASE("TestMethods: test.run runs a suite of another scene while the open scene has unsaved changes")
		{
			Test::AutomationFixture fixture("TestRunOtherDirtyScene");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Contract.test.luau" }, { "source", "return Test.Suite('Main', function()\n"
																													 "Test.Case('plays the saved main scene', function() Test.Expect(Scene.FindByName('Unsaved') == nil) end)\nend)" } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" }, { "Modes", Json::array({ "Editor" }) } } }) } } } } } });
			CallTestMethod(fixture, "scene.new", Json{ { "path", "Assets/Scenes/Other.scene" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Unsaved" } });
			REQUIRE(fixture.GetEditor().IsSceneDirty());
			const Json result = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(result["passed"] == Json(true));
			REQUIRE(result["cases"].size() == 1);
			CHECK(result["cases"][0]["status"] == Json("passed"));
			CHECK(fixture.GetEditor().IsSceneDirty());
			REQUIRE(fixture.GetEditor().GetScenePath().has_value());
			CHECK(fixture.GetEditor().GetScenePath()->GetPath() == "Assets/Scenes/Other.scene");
		}

		// A2 compares scenes as the run plays them (Docs/Decisions/0027-m17-contract.md "Frozen interfaces / A2"): a replay by
		// the asset registry's path of its header's scene handle, not by the header's Scene.Path, which a moved scene leaves
		// stale; a suite by play.start's scene-path rule, so a project:// Scene names the same file as its relative path.
		TEST_CASE("TestMethods: test.run refuses a dirty scene that a replay plays after a move and a suite names with project://")
		{
			Test::AutomationFixture fixture("TestRunDirtyMovedScene");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array() }, { "Replays", Json::array({ "Assets/Tests/Replays/*.replay" }) } } } } } });
			// A pure determinism replay of the saved Main.scene, which then moves: the replay keeps the scene's handle, and its
			// header's Scene.Path still names the old file.
			CallTestMethod(fixture, "input.record", Json{ { "action", "start" } });
			CallTestMethod(fixture, "play.step", Json{ { "ticks", 3 }, { "render", "none" } });
			CallTestMethod(fixture, "input.record", Json{ { "action", "stop" }, { "path", "Assets/Tests/Replays/Recorded.replay" } });
			CallTestMethod(fixture, "play.stop", Json::object());
			CallTestMethod(fixture, "scene.new", Json{ { "path", "Assets/Scenes/Other.scene" } });
			CallTestMethod(fixture, "asset.move", Json{ { "asset", "Assets/Scenes/Main.scene" }, { "path", "Assets/Levels/Moved.scene" } });
			const auto text = FileSystem::ReadText(fixture.GetEditorFixture().GetProjectRoot() / "Assets/Tests/Replays/Recorded.replay");
			REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
			const auto document = JsonReader::Parse(*text);
			REQUIRE(document.has_value());
			CHECK((*document)["Scene"]["Path"] == Json("Assets/Scenes/Main.scene"));
			CallTestMethod(fixture, "scene.open", Json{ { "path", "Assets/Levels/Moved.scene" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Unsaved" } });
			REQUIRE(fixture.GetEditor().IsSceneDirty());

			const std::string_view hint = "scene.save first; test runs play the saved scene file";
			const Json replayed = fixture.Request("test.run", Json::object());
			REQUIRE_MESSAGE(replayed.contains("error"), replayed.dump());
			CHECK(replayed["error"]["data"]["errorCode"] == Json("InvalidState"));
			CHECK(JsonReader(replayed["error"]["data"]).ReadMember<std::string>("detail").value_or("")
				== "'Assets/Levels/Moved.scene' is open with unsaved changes, and the selected replay 'Assets/Tests/Replays/Recorded.replay' plays its saved file");
			CHECK(JsonReader(replayed["error"]["data"]).ReadMember<std::string>("hint").value_or("") == hint);

			// A suite whose Scene is the project:// path of the open scene.
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Contract.test.luau" }, { "source", "return Test.Suite('Bound', function()\n"
																													 "Test.Case('runs', function() Test.Expect(true) end)\nend)" } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "project://Assets/Levels/Moved.scene" }, { "Modes", Json::array({ "Editor" }) } } }) }, { "Replays", Json::array() } } } } } });
			REQUIRE(fixture.GetEditor().IsSceneDirty());
			const Json bound = fixture.Request("test.run", Json::object());
			REQUIRE_MESSAGE(bound.contains("error"), bound.dump());
			CHECK(bound["error"]["data"]["errorCode"] == Json("InvalidState"));
			CHECK(JsonReader(bound["error"]["data"]).ReadMember<std::string>("detail").value_or("")
				== "'Assets/Levels/Moved.scene' is open with unsaved changes, and the selected suite 'Bound' plays its saved file");
			CHECK(JsonReader(bound["error"]["data"]).ReadMember<std::string>("hint").value_or("") == hint);
			// Saved, the suite plays that scene.
			CallTestMethod(fixture, "scene.save", Json::object());
			const Json result = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(result["passed"] == Json(true));
		}

		TEST_CASE("TestMethods: recording requires exactly one selected suite before writing any replay")
		{
			Test::AutomationFixture fixture("TestRecordSelection");
			WriteSuite(fixture, "return Test.Suite('Only', function() Test.Case('pass', function() end) end)");
			const Json response = fixture.Request("test.run", Json{ { "filter", "does not match" }, { "record", "Assets/Tests/Replays/Missing.replay" } });
			CHECK(response["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK_FALSE(fixture.Call("asset.info", Json{ { "asset", "Assets/Tests/Replays/Missing.replay" } }).has_value());
		}

		TEST_CASE("TestMethods: a recorded suite writes a replay that verifies without its test body")
		{
			Test::AutomationFixture fixture("TestRecordReplay");
			WriteSuite(fixture, "return Test.Suite('Record', function()\n"
								"Test.Case('wait', function() Test.WaitTicks(3) end)\nend)");
			// A replay has an authored scene identity; bind this recording suite to the fixture's saved scene.
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			const std::string path = "Assets/Tests/Replays/Recorded.replay";
			const Json result = CallTestMethod(fixture, "test.run", Json{ { "filter", "Record" }, { "record", path } });
			CHECK(result["passed"] == Json(true));
			CHECK(result["recordingPath"] == Json(path));
			const Json replay = CallTestMethod(fixture, "input.replay", Json{ { "path", path }, { "verify", true }, { "strictHash", true } });
			REQUIRE(result["suites"].size() == 1);
			CHECK(replay["stateHash"] == result["suites"][0]["finalStateHash"]);
			// The header names the run mode that recorded it, never the build configuration (§9.1, ADR 0022 "Integration"),
			// so a Debug and a Release editor record the same bytes.
			const auto text = FileSystem::ReadText(fixture.GetEditorFixture().GetProjectRoot() / "Assets/Tests/Replays/Recorded.replay");
			REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
			const auto document = JsonReader::Parse(*text);
			REQUIRE(document.has_value());
			CHECK((*document)["Config"] == Json("Editor"));
			// The recording block (M16 friction S3-03): a pure determinism recording has no input to check.
			const Json& recording = result["recording"];
			CHECK(recording["path"] == Json(path));
			CHECK(recording["formatVersion"] == Json(ReplayFormatVersion));
			CHECK(recording["ticks"] == (*document)["FinalTick"]);
			CHECK(recording["events"] == Json(0));
			CHECK(recording["checkpoints"] == Json(0));
			CHECK(recording["finalStateHash"] == (*document)["FinalStateHash"]);
			CHECK(recording["inputCheck"] == Json{ { "ran", false }, { "divergedAtTick", 0 } });
		}

		// M16 friction S3-03: test.run {record} returned only recordingPath, so learning a recording's checkpoints, final hash
		// or input-check outcome took another input.replay. Its result (and its JSON report) now carries a recording block.
		TEST_CASE("TestMethods: a recording run reports the recording's ticks, events, checkpoints, final hash and where its input check diverged")
		{
			Test::AutomationFixture fixture("TestRecordBlock");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Autopilot', function()\n"
								"Test.Case('play across a checkpoint', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(70)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(9)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			const Json plain = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(plain["recording"].is_null());

			const std::string path = "Assets/Tests/Replays/Autopilot.replay";
			const Json result = CallTestMethod(fixture, "test.run", Json{ { "record", path } });
			REQUIRE(result["passed"] == Json(true));
			const auto text = FileSystem::ReadText(fixture.GetEditorFixture().GetProjectRoot() / path);
			REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
			const auto document = JsonReader::Parse(*text);
			REQUIRE(document.has_value());
			const Json& recording = result["recording"];
			CHECK(recording["path"] == Json(path));
			CHECK(recording["formatVersion"] == Json(ReplayFormatVersion));
			CHECK(recording["ticks"] == (*document)["FinalTick"]);
			CHECK(recording["events"] == Json((*document)["Events"].size()));
			CHECK(recording["events"] == Json(2));
			CHECK(recording["checkpoints"] == Json((*document)["Checkpoints"].size()));
			CHECK(recording["checkpoints"] == Json(1));
			CHECK(recording["finalStateHash"] == (*document)["FinalStateHash"]);
			CHECK(recording["finalStateHash"] == result["suites"][0]["finalStateHash"]);
			// The paddle had moved by the first checkpoint, so the run without input differed there.
			CHECK(recording["inputCheck"] == Json{ { "ran", true }, { "divergedAtTick", 60 } });
			// The JSON report holds the same block.
			const auto report = FileSystem::ReadText(FileSystem::PathFromUtf8(JsonReader(result).ReadMember<std::string>("jsonPath").value_or("")));
			REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
			const auto reportDocument = JsonReader::Parse(*report);
			REQUIRE(reportDocument.has_value());
			CHECK((*reportDocument)["recording"] == recording);
		}

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3E; the W71.4 review's finding 4):
		// test.run {record} writes the sketch by default and, with recordDivergence "Exact", delta tables; the file's
		// Divergence and its checkpoint and final members follow the form, and the recording block names it.
		TEST_CASE("TestMethods: test.run {record, recordDivergence} writes the divergence record in that form and its recording block names it")
		{
			Test::AutomationFixture fixture("TestRecordDivergence");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Autopilot', function()\n"
								"Test.Case('play across a checkpoint', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(70)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(9)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			struct Form
			{
				std::string_view Name{};
				std::string_view Checkpoint{};
				std::string_view Final{};
				std::string Path{};
				Json Params{};
			};
			const std::array<Form, 2> forms = {
				Form{ "Sketch", "Sketch", "FinalSketch", "Assets/Tests/Replays/Sketch.replay", Json::object() },
				Form{ "Exact", "Changes", "FinalChanges", "Assets/Tests/Replays/Exact.replay", Json{ { "recordDivergence", "Exact" } } },
			};
			for (const Form& form : forms)
			{
				CAPTURE(form.Name);
				Json params = form.Params;
				params["record"] = form.Path;
				// Non-const, so a missing member reads as null and fails its check.
				Json result = CallTestMethod(fixture, "test.run", params);
				REQUIRE(result["passed"] == Json(true));
				const auto text = FileSystem::ReadText(fixture.GetEditorFixture().GetProjectRoot() / form.Path);
				REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
				auto document = JsonReader::Parse(*text);
				REQUIRE(document.has_value());
				CHECK((*document)["Divergence"] == Json(std::string(form.Name)));
				REQUIRE((*document)["Checkpoints"].size() == 1);
				CHECK((*document)["Checkpoints"][0][std::string(form.Checkpoint)].is_string());
				CHECK((*document)[std::string(form.Final)].is_string());
				CHECK(result["recording"]["divergence"] == Json(std::string(form.Name)));
				// It verifies again with its record.
				Json replay = CallTestMethod(fixture, "input.replay", Json{ { "path", form.Path }, { "verify", true }, { "strictHash", true } });
				CHECK(replay["passed"] == Json(true));
				CallTestMethod(fixture, "play.stop", Json::object());
			}
		}

		// Skerries' brief S20: a long recording ran past the MCP bridge's fixed timeout with nothing to show it still worked. Its
		// client now hears the suite, the tick and which of the recording's three runs it is in; each run begins in a frame of
		// its own, so every client hears all three, at whatever interval the server sends progress.
		TEST_CASE("TestMethods: test.run reports the recorded suite, its tick and each of a recording's three runs")
		{
			Test::AutomationFixture fixture("TestRunProgress");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Record.Paddle', function()\n"
								"Test.Case('slide', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(70)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(9)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });

			Json response;
			const std::vector<Json> progress = CallNotingProgress(fixture.GetClient().GetServer(), "test.run", Json{ { "record", "Assets/Tests/Replays/Paddle.replay" } }, response);
			const Json result = ReadRunResult(response);
			REQUIRE(result["passed"] == Json(true));
			const Json finalTick = result["recording"]["ticks"];
			CHECK(StagesOf(progress) == std::vector<std::string>{ "record", "verify", "inputCheck" });
			// The first came as the run began: the suite at tick 0, with nothing done yet.
			REQUIRE_FALSE(progress.empty());
			CHECK(progress.front()["subject"] == Json("Record.Paddle"));
			CHECK(progress.front()["tick"] == Json(0));
			CHECK(progress.front()["work"] == Json(0));
			CHECK_FALSE(JsonReader(progress.front()["message"]).ReadString().value_or(std::string()).empty());
			uint64_t work = 0;
			for (size_t index = 0; index < progress.size(); ++index)
			{
				const Json& params = progress[index];
				INFO(params.dump());
				CHECK((params["step"] == Json(1) && params["steps"] == Json(1)));
				const uint64_t done = JsonReader(params["work"]).ReadUInt64().value_or(0);
				if (index != 0)
					CHECK(done > work);
				work = done;
				if (params["stage"] != Json("record"))
				{
					CHECK(params["subject"] == Json("Record.Paddle"));
					CHECK(params["finalTick"] == finalTick);
					CHECK(params["runs"] == Json(3));
				}
			}
		}

		// ADR 0038, friction F20: re-recording gave no sign of whether the new replay differed from the file it replaced (Rolling
		// Ball's S3 recorded its three replays again and compared them by hand). The recording block's replaced says it.
		TEST_CASE("TestMethods: a recording written over an existing replay reports whether its checkpoints and final hash equal the replaced file's")
		{
			Test::AutomationFixture fixture("TestRecordReplaced");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			const auto writeAutopilot = [&fixture](int heldTicks)
			{
				WriteSuite(fixture, std::format("return Test.Suite('Autopilot', function()\n"
												"Test.Case('play across a checkpoint', function()\n"
												"Test.InjectKey('Space', 'Down'); Test.WaitTicks({})\n"
												"Test.InjectKey('Space', 'Up'); Test.WaitTicks({})\n"
												"end)\nend)",
										heldTicks, 79 - heldTicks));
				CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			};
			const std::string path = "Assets/Tests/Replays/Autopilot.replay";
			const auto record = [&fixture, &path]()
			{
				const Json result = CallTestMethod(fixture, "test.run", Json{ { "record", path } });
				REQUIRE_MESSAGE(result["passed"] == Json(true), result.dump());
				const Json& block = result["recording"];
				REQUIRE(block["checkpoints"] == Json(1));
				REQUIRE_MESSAGE(block.contains("replaced"), block.dump());
				return block["replaced"];
			};
			const auto compared = [](bool checkpointsEqual, bool finalHashEqual)
			{
				return Json{ { "checkpointsEqual", checkpointsEqual }, { "finalHashEqual", finalHashEqual } };
			};

			// A new file replaces nothing.
			writeAutopilot(70);
			CHECK(record().is_null());
			// The same scene and input again: the same checkpoint and final hash.
			CHECK(record() == compared(true, true));
			// Space held past the checkpoint at tick 60, for 75 ticks instead of 70: the checkpoint is equal, the end is not.
			writeAutopilot(75);
			CHECK(record() == compared(true, false));
			// A changed scene: the paddle starts elsewhere, so it differs at the checkpoint and at the end.
			CallTestMethod(fixture, "entity.update", Json{ { "entity", "/Paddle" }, { "components", Json{ { "Transform", Json{ { "Translation", Json::array({ 0.0, 2.0, 0.0 }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			CHECK(record() == compared(false, false));
			// The result's JSON report holds the same block.
			const Json again = CallTestMethod(fixture, "test.run", Json{ { "record", path } });
			const auto report = FileSystem::ReadText(FileSystem::PathFromUtf8(JsonReader(again).ReadMember<std::string>("jsonPath").value_or("")));
			REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
			const auto reportDocument = JsonReader::Parse(*report);
			REQUIRE(reportDocument.has_value());
			CHECK((*reportDocument)["recording"]["replaced"] == compared(true, true));
			CHECK((*reportDocument)["recording"] == again["recording"]);
			// A replaced file that does not read as a replay equals the new one in neither (the run's asset scan reports it).
			const std::string_view garbage = "not a replay";
			REQUIRE(FileSystem::WriteFileAtomic(fixture.GetEditorFixture().GetProjectRoot() / path, std::as_bytes(std::span(garbage))));
			Test::ExpectLog unreadable(LogLevel::Error, "ASSET_IMPORT_FAILED");
			CHECK(record() == compared(false, false));
		}

		// Docs/Decisions/0030-m19-contract.md decision 3 (A-F29; ADR 0026 friction F29): a recording whose input shows at its
		// checkpoints but whose end state a reset restores passes the input check, which plays on past those checkpoints and
		// reproduces the final hash, and is written with MakeFinalHashIndependentWarning in its recording block; the block of
		// a recording whose final state shows its input holds no warning.
		TEST_CASE("TestMethods: a recording whose final state hash alone does not depend on its input is written with a warning")
		{
			Test::AutomationFixture fixture("TestRecordFinalHashWarning");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Resetter.luau" }, { "source", "local Resetter = {}\n"
																												  "function Resetter.OnFixedUpdate(self: any, dt: number)\n"
																												  "\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												  "\tif Time.GetTick() == 125 then self.Entity.Transform.Translation = vector.create(0, 0, 0) end\n"
																												  "end\n"
																												  "return Script.Define(\"Resetter\", Resetter)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Resetter" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Resetter.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Autopilot', function()\n"
								"Test.Case('play, then reset', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(60)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(70)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });

			const std::string path = "Assets/Tests/Replays/Reset.replay";
			const Json result = CallTestMethod(fixture, "test.run", Json{ { "record", path } });
			REQUIRE(result["passed"] == Json(true));
			CHECK(FileSystem::Exists(fixture.GetEditorFixture().GetProjectRoot() / path));
			const Json& recording = result["recording"];
			CHECK(recording["inputCheck"] == Json{ { "ran", true }, { "divergedAtTick", 60 } });
			REQUIRE(recording["warnings"].size() == 1);
			CHECK(recording["warnings"][0] == Json(MakeFinalHashIndependentWarning(path, 60, JsonReader(recording).ReadMember<std::string>("finalStateHash").value_or(""))));

			// Without the reset, the final state shows the input too: no warning.
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Resetter.luau" }, { "source", "local Resetter = {}\n"
																												  "function Resetter.OnFixedUpdate(self: any, dt: number)\n"
																												  "\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												  "end\n"
																												  "return Script.Define(\"Resetter\", Resetter)\n" } });
			const Json plain = CallTestMethod(fixture, "test.run", Json{ { "record", "Assets/Tests/Replays/Plain.replay" } });
			REQUIRE(plain["passed"] == Json(true));
			CHECK(plain["recording"]["warnings"].empty());
		}

		// Docs/Decisions/0030-m19-contract.md decision 6 (A-RECEXPECT; ADR 0026 friction F10): test.run {record, expect}
		// writes the expectations into the recorded replay and verifies them with the recording's input before writing: a
		// false one refuses the recording and writes nothing, a satisfied one is written and counted in the recording block;
		// expect needs record.
		TEST_CASE("TestMethods: test.run {record, expect} writes the expectations and verifies them with the recording's input")
		{
			Test::AutomationFixture fixture("TestRecordExpect");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Record.Paddle', function()\n"
								"Test.Case('move', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(70)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(9)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });

			const std::string path = "Assets/Tests/Replays/Paddle.replay";
			const Json falseExpectation = fixture.Request("test.run", Json{ { "record", path }, { "expect", Json::array({ Json{ { "tick", 40 }, { "luau", "Scene.FindByName('Paddle').Transform.Translation.x < 1" } } }) } });
			REQUIRE_MESSAGE(falseExpectation.contains("error"), falseExpectation.dump());
			CHECK(falseExpectation["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK_FALSE(FileSystem::Exists(fixture.GetEditorFixture().GetProjectRoot() / path));

			const Json result = CallTestMethod(fixture, "test.run", Json{ { "record", path }, { "expect", Json::array({ Json{ { "tick", 40 }, { "luau", "Scene.FindByName('Paddle').Transform.Translation.x > 30" } } }) } });
			REQUIRE(result["passed"] == Json(true));
			CHECK(result["recording"]["expectations"] == Json(1));
			const auto text = FileSystem::ReadText(fixture.GetEditorFixture().GetProjectRoot() / path);
			REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
			const auto document = JsonReader::Parse(*text);
			REQUIRE(document.has_value());
			REQUIRE((*document)["Expect"].size() == 1);
			CHECK((*document)["Expect"][0]["Tick"] == Json(40));
			CHECK(CallTestMethod(fixture, "input.replay", Json{ { "path", path }, { "verify", true }, { "strictHash", true } })["passed"] == Json(true));

			const Json withoutRecord = fixture.Request("test.run", Json{ { "expect", Json::array({ Json{ { "tick", 1 }, { "luau", "true" } } }) } });
			REQUIRE_MESSAGE(withoutRecord.contains("error"), withoutRecord.dump());
			CHECK(withoutRecord["error"]["data"]["errorCode"] == Json("InvalidArgument"));
			REQUIRE(withoutRecord["error"]["data"].contains("location"));
			CHECK(withoutRecord["error"]["data"]["location"]["pointer"] == Json("/expect"));
		}

		// Decision 6 (A-RECEXPECT; the review of W19.1): test.run's expect is checked before anything runs, as input.record's
		// Stop checks its own: ticks out of order are InvalidArgument at the later one's tick and a source that does not
		// compile is CompileFailed at its luau, neither running a suite or writing the replay; an expectation that raises
		// fails the recording as Validation at its luau, naming the raised error, where a false one says it is false.
		TEST_CASE("TestMethods: test.run {record, expect} refuses unordered ticks and a source that does not compile, and names an expectation that raises")
		{
			Test::AutomationFixture fixture("TestRecordExpectRefusals");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Record.Paddle', function()\n"
								"Test.Case('move', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(70)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(9)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			const std::string path = "Assets/Tests/Replays/Paddle.replay";
			const auto refusedAt = [&fixture, &path](const Json& expect, std::string_view code, std::string_view pointer)
			{
				const Json refused = fixture.Request("test.run", Json{ { "record", path }, { "expect", expect } });
				REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
				const Json& data = refused["error"]["data"];
				CHECK(data["errorCode"] == Json(code));
				REQUIRE_MESSAGE(data.contains("location"), data.dump());
				CHECK(data["location"]["pointer"] == Json(pointer));
				CHECK_FALSE(FileSystem::Exists(fixture.GetEditorFixture().GetProjectRoot() / path));
				return data;
			};

			const Json unordered = refusedAt(Json::array({ Json{ { "tick", 50 }, { "luau", "true" } }, Json{ { "tick", 10 }, { "luau", "true" } } }), "InvalidArgument", "/expect/1/tick");
			CHECK_FALSE(unordered.contains("testRun"));
			const Json uncompiled = refusedAt(Json::array({ Json{ { "tick", 10 }, { "luau", "local = 1" } } }), "CompileFailed", "/expect/0/luau");
			CHECK_FALSE(uncompiled.contains("testRun"));

			Json raised;
			{
				Test::ExpectLog boom(LogLevel::Error, "boom");
				raised = refusedAt(Json::array({ Json{ { "tick", 40 }, { "luau", "error('boom')" } } }), "Validation", "/expect/0/luau");
			}
			const std::string detail = JsonReader(raised).ReadMember<std::string>("detail").value_or("");
			CHECK(detail.find("recording expectation 0 at tick 40 failed when the recording was replayed with its input: ") != std::string::npos);
			CHECK(detail.find("boom") != std::string::npos);
			CHECK(detail.find("is false") == std::string::npos);
		}

		// Decision 2 (the review of W19.1): a recording takes its session's start fingerprint, so test.run {record} on a scene
		// that references an asset whose import fails is refused (the recording invalidated with the import's error, naming
		// the asset) and writes nothing; input.record's start is refused before that by the play gate (a scene that
		// references an asset in error does not play, §12.4). A playback's own fingerprint only explains a hash that differs,
		// so test.run's replays still play to their verdicts, naming the fingerprint's error as the change, and the run
		// reports its suites.
		TEST_CASE("TestMethods: test.run {record} refuses a scene with an asset it cannot fingerprint, while its replays still play to their verdicts")
		{
			Test::AutomationFixture fixture("TestRecordFingerprintRefusal");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Record.Paddle', function()\n"
								"Test.Case('move', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(70)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(9)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			const std::string recorded = "Assets/Tests/Replays/Paddle.replay";
			REQUIRE(CallTestMethod(fixture, "test.run", Json{ { "record", recorded } })["passed"] == Json(true));

			// A material whose source does not import, referenced by the scene.
			const std::string broken = "Assets/Materials/Broken.material";
			const auto file = VfsPath::Create("project", broken);
			REQUIRE(file.has_value());
			REQUIRE(fixture.GetEditor().GetVfs().WriteFileAtomic(*file, AsBytes(std::string_view("{ \"Format\": \"Material\", "))).has_value());
			Json reimported;
			{
				Test::ExpectLog failed(LogLevel::Error, broken);
				CallTestMethod(fixture, "project.refreshAssets", Json::object());
				reimported = fixture.Request("asset.reimport", Json{ { "asset", broken } });
			}
			REQUIRE_MESSAGE(reimported.contains("error"), reimported.dump());
			const Json importCode = reimported["error"]["data"]["errorCode"];
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Box" }, { "components", Json{ { "MeshRenderer", Json{ { "Mesh", "engine://Meshes/Cube" }, { "Materials", Json::array({ broken }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());

			const Json gated = fixture.Request("input.record", Json{ { "action", "start" } });
			REQUIRE_MESSAGE(gated.contains("error"), gated.dump());
			CHECK(gated["error"]["data"]["errorCode"] == Json("InvalidState"));

			const std::string refusedPath = "Assets/Tests/Replays/Refused.replay";
			const Json refused = fixture.Request("test.run", Json{ { "record", refusedPath } });
			REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
			// The runner invalidates the recording with the asset's error (Validation), as for any recorder failure.
			CHECK(refused["error"]["data"]["errorCode"] == Json("Validation"));
			const std::string refusal = JsonReader(refused["error"]["data"]).ReadMember<std::string>("detail").value_or("");
			CHECK(refusal.find(std::format("{}: ", JsonReader(importCode).ReadString().value_or("?"))) != std::string::npos);
			CHECK(refusal.find(broken) != std::string::npos);
			CHECK(refusal.find("the recording's start fingerprint") != std::string::npos);
			CHECK_FALSE(FileSystem::Exists(fixture.GetEditorFixture().GetProjectRoot() / refusedPath));

			// The replay recorded before the Box was added plays: its first checkpoint differs, and the change it names is the
			// fingerprint's error. The suite still runs and passes.
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Replays", Json::array({ recorded }) } } } } } });
			const Json run = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(run["passed"] == Json(false));
			const std::string report = run.dump();
			CHECK(report.find("not known, because the playback's start fingerprint could not be taken: ") != std::string::npos);
			CHECK(report.find(broken) != std::string::npos);
			REQUIRE(run.contains("suites"));
			CHECK(std::ranges::any_of(run["suites"], [](const Json& suite)
			{
				const JsonReader row(suite);
				return row.ReadMember<std::string>("script").value_or("") == "Assets/Tests/Contract.test.luau" && row.ReadMember<bool>("passed").value_or(false);
			}));
		}

		// M16 friction S2-01 (FX-4): Breakout's autopilot pressed keys and then restarted the game in place, so its recording's
		// outcome did not depend on its input. test.run's record refuses such a recording, names the replay it did not
		// write, keeps the case rows and reports, and writes the replay once the run ends with the played state in the scene.
		TEST_CASE("TestMethods: recording refuses a replay whose final state hash equals that of the same session without input")
		{
			Test::AutomationFixture fixture("TestRecordInputIndependent");
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Scripts/Paddle.luau" }, { "source", "local Paddle = {}\n"
																												"function Paddle.OnFixedUpdate(self: any, dt: number)\n"
																												"\tif Input.IsKeyPressed(\"R\") then self.Entity.Transform.Translation = vector.zero return end\n"
																												"\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
																												"end\n"
																												"return Script.Define(\"Paddle\", Paddle)\n" } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Paddle" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/Paddle.luau" } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			WriteSuite(fixture, "return Test.Suite('Autopilot', function()\n"
								"Test.Case('play then restart', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(10)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(3)\n"
								"Test.InjectKey('R', 'Tap'); Test.WaitTicks(10)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			const std::string path = "Assets/Tests/Replays/Autopilot.replay";
			const Json refused = fixture.Request("test.run", Json{ { "record", path } });
			REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
			const Json& data = refused["error"]["data"];
			CHECK(data["errorCode"] == Json("Validation"));
			CHECK(JsonReader(data).ReadMember<std::string>("detail").value_or("").find("does not depend on its input") != std::string::npos);
			CHECK(data["contexts"].dump().find(path) != std::string::npos);
			CHECK(JsonReader(data).ReadMember<std::string>("hint").value_or("").find("restart") != std::string::npos);
			// The cases passed and their reports were written; only the recording was refused.
			REQUIRE(data.contains("testRun"));
			CHECK(data["testRun"]["cases"][0]["status"] == Json("passed"));
			CHECK_FALSE(FileSystem::Exists(fixture.GetEditorFixture().GetProjectRoot() / path));

			// The same autopilot without the restart at its end leaves the moved paddle in the scene: the recording is written.
			WriteSuite(fixture, "return Test.Suite('Autopilot', function()\n"
								"Test.Case('play', function()\n"
								"Test.InjectKey('Space', 'Down'); Test.WaitTicks(10)\n"
								"Test.InjectKey('Space', 'Up'); Test.WaitTicks(13)\n"
								"end)\nend)");
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Contract.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } } }) } } } } } });
			const Json written = CallTestMethod(fixture, "test.run", Json{ { "record", path } });
			CHECK(written["passed"] == Json(true));
			CHECK(written["recordingPath"] == Json(path));
			CHECK(FileSystem::Exists(fixture.GetEditorFixture().GetProjectRoot() / path));
		}

		TEST_CASE("TestMethods: the editor host's suite sessions own simulation audio time")
		{
			// A ScriptedClock suite runs without lockstep, so only PlaySessionSpecification::OwnsAudioTime gives its session the
			// engine's simulation time; Test.CaptureAudio and the runner's own check both require it (ADR 0015 decision 5).
			Test::AutomationFixture fixture("TestRunAudioTime", true, AudioEngineSpecification{ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic });
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Audio.test.luau" }, { "source", "return Test.Suite('Audio', function() Test.Case('capture', function() local levels = Test.CaptureAudio(2); Test.Expect(levels.Peak == 0) end) end)" } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Audio.test.luau" }, { "Scene", "" }, { "Clock", Json::array({ 5.0 / 60.0 }) }, { "Modes", Json::array({ "Editor" }) } } }) } } } } } });
			AudioEngine* audio = fixture.GetEditor().GetEngine().GetAudioEngine();
			REQUIRE(audio != nullptr);
			const uint64_t pulled = audio->GetStats().PulledFrames;
			const Json result = CallTestMethod(fixture, "test.run", Json::object());
			CHECK(result["passed"] == Json(true));
			REQUIRE(result["cases"].size() == 1);
			CHECK(result["cases"][0]["status"] == Json("passed"));
			CHECK(audio->GetStats().PulledFrames > pulled);
			CHECK_FALSE(audio->IsSimulationTimeOwned());
		}

		TEST_CASE("TestMethods: a script test screenshot renders with the project's rendering quality")
		{
			Test::EditorTestFixture fixture("TestRunScreenshotQuality");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			std::optional<RenderSnapshot> captured;
			auto specification = Test::MakeTestServerSpecification();
			specification.RendererName = "vulkan";
			specification.Screenshots.View = [&captured](const RenderSnapshot& snapshot, const ViewportScreenshotRequest& request) -> Result<Image>
			{
				captured = snapshot;
				Image image;
				image.Width = request.Width;
				image.Height = request.Height;
				image.Pixels.resize(static_cast<size_t>(request.Width) * request.Height * 4, std::byte{ 0x80 });
				return image;
			};
			Test::AutomationTestClient client(fixture.GetEditor(), std::move(specification));
			CallTestMethod(client, "project.setSettings",
				Json{ { "patch", Json{ { "Rendering", Json{ { "ShadowMapSize", 512 }, { "SsaoHalfResolution", true }, { "MaxShadedLights", 512 }, { "SsrHalfResolution", true } } } } } });
			WriteSuite(client, "return Test.Suite('Shot', function() Test.Case('capture', function() Test.Screenshot('Shot') end) end)");
			const Json result = CallTestMethod(client, "test.run", Json::object());
			CHECK(result["passed"] == Json(true));
			REQUIRE(captured.has_value());
			CHECK(captured->Quality.ShadowMapSize == 512);
			CHECK(captured->Quality.SsaoHalfResolution);
			CHECK(captured->Quality.MaxShadedLights == 512); // M29 (Docs/Decisions/0044-m29-light-limits.md decision 1)
			CHECK(captured->Quality.SsrHalfResolution);
		}

		// ADR 0022 decision 15 and "Integration": Test.ReloadScript takes the play-mode reload's type gate
		// (EditorPlayController::CheckReloadTypes) between its reimport and the reload, so a script whose new source has type
		// errors keeps its running code, publishes a `type` error and fails the call in the case with a located Script error.
		TEST_CASE("TestMethods: Test.ReloadScript refuses new source with type errors and keeps the running code")
		{
			Test::EditorTestFixture setup("TestReloadTypeGate");
			setup.CreateAndOpenProject();
			setup.CreateAndOpenScene();
			EditorContext& editor = setup.GetEditor();
			// One runner step per poll, so the run is observable between its ticks.
			auto now = std::chrono::steady_clock::time_point{};
			auto specification = Test::MakeTestServerSpecification();
			specification.WallClock = [&now]()
			{
				now += std::chrono::milliseconds(100);
				return now;
			};
			Test::AutomationTestClient fixture(editor, std::move(specification));
			const std::string path = "Assets/Scripts/Typed.luau";
			const std::string clean = "--!strict\nlocal Typed = {}\nfunction Typed:Value(): number\n\treturn 1\nend\nreturn Script.Define(\"Typed\", Typed)\n";
			std::string broken = clean;
			broken.replace(broken.find("return 1"), std::string_view("return 1").size(), "return \"two\"");
			CallTestMethod(fixture, "script.write", Json{ { "path", path }, { "source", clean } });
			CallTestMethod(fixture, "entity.create", Json{ { "name", "Typed" }, { "components", Json{ { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", path } } }) } } } } } });
			CallTestMethod(fixture, "scene.save", Json::object());
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Reload.test.luau" }, { "source", "return Test.Suite(\"Reload\", function()\n"
																												   "\tTest.Case(\"refused\", function()\n"
																												   "\t\tTest.WaitTicks(400)\n"
																												   "\t\tlocal entity = Scene.FindByName(\"Typed\")\n"
																												   "\t\tlocal script = Assets.Load(\"Assets/Scripts/Typed.luau\")\n"
																												   "\t\tassert(entity and script, \"the scripted entity and its script exist\")\n"
																												   "\t\tlocal typed = entity:GetScript()\n"
																												   "\t\tlocal ok, message = pcall(Test.ReloadScript, script)\n"
																												   "\t\tTest.Expect(not ok, \"the reload is refused\")\n"
																												   "\t\tTest.Expect(string.find(tostring(message), \"type errors block the reload\", 1, true) ~= nil, tostring(message))\n"
																												   "\t\tTest.ExpectEqual(typed:Value(), 1, \"the running code is kept\")\n"
																												   "\t\tTest.ReloadScript(script)\n"
																												   "\tend)\n"
																												   "end)\n" } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Reload.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" }, { "Modes", Json::array({ "Editor" }) } } }) } } } } } });
			editor.GetAssets().WaitIdle();
			const uint64_t cursor = editor.GetPlay().GetScriptErrors().GetCursor();
			Test::ExpectLog refused(LogLevel::Error, "type errors block the reload, so the running code is kept");
			Test::AutomationTestClient& client = fixture;
			static_cast<void>(client.Submit("test.run", Json::object()));
			// While the case waits, its script's source changes on disk; Test.ReloadScript's reimport then sees it.
			REQUIRE(Test::WaitUntil([&client, &editor]()
			{
				client.GetServer().Pump();
				const PlaySession* session = editor.GetPlay().GetSession();
				return editor.GetPlay().IsTestRunActive() && session != nullptr && session->GetScripts() != nullptr && session->GetTick() > 0;
			}));
			const std::filesystem::path file = setup.GetProjectRoot() / "Assets" / "Scripts" / "Typed.luau";
			REQUIRE(FileSystem::WriteFileAtomic(file, std::as_bytes(std::span(broken.data(), broken.size())), { .KeepBackup = false }).has_value());
			std::optional<Json> run;
			REQUIRE(Test::WaitUntil([&client, &run]()
			{
				client.GetServer().Pump();
				for (Json& response : client.GetServer().TakeInProcessResponses(client.GetClient()))
					run = std::move(response);
				return run.has_value();
			}));
			const Json result = ReadRunResult(*run);
			CHECK(result["passed"] == Json(false));
			REQUIRE(result["cases"].size() == 1);
			const Json& row = result["cases"][0];
			INFO(row.dump());
			// The pcall checks passed (no failed expectation); the unprotected call failed the case with the gate's located error.
			CHECK(row["status"] == Json("error"));
			CHECK(JsonReader(row).ReadMember<std::string>("message").value_or("").contains("Assets/Scripts/Typed.luau:4:9: type errors block the reload"));
			REQUIRE(row["failures"].size() == 1);
			CHECK(row["failures"][0]["message"] == row["message"]);
			const auto errors = editor.GetPlay().GetScriptErrors().Read(cursor);
			const auto typeError = std::ranges::find_if(errors, [](const ScriptError& error)
			{
				return error.Kind == ScriptErrorKind::Type;
			});
			REQUIRE(typeError != errors.end());
			CHECK(typeError->Callback == "Reload");
			CHECK(typeError->Script == path);
			CHECK(typeError->Line == 4);
			CHECK_FALSE(editor.GetPlay().IsTestRunActive());
		}

		// ADR 0022 decision 12: the editor host gives a suite's session the project's scripting settings with the suite's
		// Overrides applied (ApplyTestSuiteOverrides), so its live VM enforces the overridden budget and memory limit.
		TEST_CASE("TestMethods: a suite's overrides set the budget and memory limit of its session")
		{
			Test::EditorTestFixture setup("TestRunOverrides");
			setup.CreateAndOpenProject();
			setup.CreateAndOpenScene();
			EditorContext& editor = setup.GetEditor();
			// One runner step per poll, so the run is observable between its ticks.
			auto now = std::chrono::steady_clock::time_point{};
			auto specification = Test::MakeTestServerSpecification();
			specification.WallClock = [&now]()
			{
				now += std::chrono::milliseconds(100);
				return now;
			};
			Test::AutomationTestClient fixture(editor, std::move(specification));
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Scripting", Json{ { "CallbackBudgetMs", 700 }, { "MemoryLimitMB", 96 } } } } } });
			CallTestMethod(fixture, "script.write", Json{ { "path", "Assets/Tests/Limits.test.luau" }, { "source", "return Test.Suite(\"Limits\", function() Test.Case(\"waits\", function() Test.WaitTicks(400) end) end)" } });
			CallTestMethod(fixture, "project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Limits.test.luau" }, { "Scene", "" }, { "Modes", Json::array({ "Editor" }) }, { "Overrides", Json{ { "CallbackBudgetMs", 40 }, { "MemoryLimitMB", 24 } } } } }) } } } } } });
			editor.GetAssets().WaitIdle();
			Test::AutomationTestClient& client = fixture;
			static_cast<void>(client.Submit("test.run", Json::object()));
			std::optional<ScriptingSettings> applied;
			std::optional<uint64_t> softLimit;
			std::optional<Json> run;
			REQUIRE(Test::WaitUntil([&client, &editor, &applied, &softLimit, &run]()
			{
				client.GetServer().Pump();
				if (const PlaySession* session = editor.GetPlay().GetSession(); session != nullptr && session->GetScripts() != nullptr && editor.GetPlay().IsTestRunActive() && !applied)
				{
					applied = session->GetScripts()->GetSettings();
					softLimit = session->GetScripts()->GetMemoryState().SoftLimitBytes;
				}
				for (Json& response : client.GetServer().TakeInProcessResponses(client.GetClient()))
					run = std::move(response);
				return run.has_value();
			}));
			CHECK(ReadRunResult(*run)["passed"] == Json(true));
			REQUIRE(applied.has_value());
			CHECK(applied->CallbackBudgetMs == 40u);
			CHECK(applied->MemoryLimitMB == 24u);
			CHECK(softLimit == std::optional<uint64_t>(24ull * 1024 * 1024));
			// The project's own values are untouched.
			CHECK(editor.GetProject().GetSettings().Scripting.CallbackBudgetMs == 700u);
			CHECK(editor.GetProject().GetSettings().Scripting.MemoryLimitMB == 96u);
		}

		TEST_CASE("TestMethods: run rejects dry runs and invalid limits without starting a suite")
		{
			Test::AutomationFixture fixture("TestRunParams");
			CHECK(fixture.Request("test.run", Json{ { "dryRun", true } })["error"]["data"]["errorCode"] == Json("Unsupported"));
			CHECK(fixture.Request("test.run", Json{ { "timeoutTicks", 0 } })["error"]["code"] == Json(-32602));
			CHECK(fixture.Request("test.run", Json{ { "record", "../outside.replay" } })["error"]["code"] == Json(-32602));
		}
	}

}
