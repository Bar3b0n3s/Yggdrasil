#include "TestsPCH.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

#include "Engine/Session/PlaySession.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	namespace {

		// M71: an application host with its own script environment, as the editor's and the Runtime's are.
		class GameVersionHost final : public IPlaySessionHost
		{
		public:
			[[nodiscard]] ScriptEnvironment GetScriptEnvironment() const override { return Environment; }
			[[nodiscard]] Status SetScriptCursorMode(CursorMode /*mode*/) override { return MakeError(ErrorCode::Unsupported, "the test host has no cursor"); }
			[[nodiscard]] CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
			void OnScriptError(const ScriptError& /*error*/, bool /*fatal*/) override {}
			void OnScriptPhase(std::string_view /*script*/, std::string_view /*callback*/) override {}

			ScriptEnvironment Environment{ .IsEditor = true, .Platform = "Test", .Version = "7.8.9" };
		};

	}

	namespace Test {

		void RunApplicationBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			fixture.Environment = { .IsEditor = true, .IsHeadless = false, .IsFocused = true, .Platform = "TestPlatform", .Version = "7.8.9", .WindowSize = glm::vec2(800.0f, 600.0f) };
			REQUIRE(fixture.Start().has_value());
			const auto result = fixture.Evaluate(R"(
assert(Application.IsEditor() and not Application.IsHeadless() and Application.IsFocused())
assert(Application.GetPlatform() == "TestPlatform" and Application.GetVersion() == "7.8.9")
assert(type(Application.GetGameVersion().Version) == "string")
assert(Application.GetWindowSize() == vector.create(800, 600, 0))
-- M28: the fixture is no play session, so it has no performance readout, and no display: no modes, the view as a
-- window, and a request refused with its reason; a malformed request raises.
assert(not pcall(Application.GetStats))
assert(#Application.GetDisplayModes() == 0)
local display = Application.GetDisplaySettings()
assert(display.WindowMode == "Windowed" and display.Width == 800 and display.Height == 600 and display.RefreshRate == 0)
local accepted, reason = Application.SetDisplaySettings({ WindowMode = "Borderless" })
assert(accepted == false and type(reason) == "string")
assert(not pcall(Application.SetDisplaySettings, { WindowMode = "Fullscreen" }))
assert(not pcall(Application.SetDisplaySettings, { WindowMode = string.rep("x", 100000) }))
assert(not pcall(Application.SetDisplaySettings, { Width = "wide" }))
assert(not pcall(Application.SetDisplaySettings, { Width = 1.5 }))
assert(not pcall(Application.SetDisplaySettings, { Width = 0 }))
assert(not pcall(Application.SetDisplaySettings, { Height = 16385 }))
assert(not pcall(Application.SetDisplaySettings, { RefreshRate = 1001 }))
assert(not pcall(Application.SetDisplaySettings, { VSync = 1 }))
assert(not pcall(Application.SetDisplaySettings, "Borderless"))
Application.Quit(-12)
return Time.GetTick() == 0
)");
			REQUIRE(result.has_value());
			CHECK(result->Value.Get() == Json(true));
			CHECK(fixture.QuitCode == -12);
			CHECK_FALSE(fixture.GetEngine()->IsStopped());
			const auto coverage = fixture.GetApi().GetCoverage(mode);
			REQUIRE(coverage.has_value());
			for (const auto& counter : coverage->Members)
				if (counter.Owner == "Application")
				{
					CAPTURE(counter.Member);
					CHECK(counter.Calls > 0);
				}
			fixture.Environment.IsEditor = false;
			fixture.Environment.IsHeadless = true;
			fixture.Environment.IsFocused = false;
			fixture.Environment.WindowSize = glm::vec2(0.0f);
			const auto runtime = fixture.Evaluate("Application.Quit(); return not Application.IsEditor() and Application.IsHeadless() and not Application.IsFocused() and Application.GetWindowSize() == vector.zero");
			REQUIRE(runtime.has_value());
			CHECK(runtime->Value.Get() == Json(true));
			CHECK(fixture.QuitCode == 0);
			const auto snapshot = fixture.GetApi().GetCoverage(mode);
			REQUIRE(snapshot);
			snapshots.push_back(*snapshot);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ApplicationBindings: getters and deferred quit use the host")
		{
			std::vector<ScriptApiCoverage> snapshots;
			Test::RunApplicationBindingsCoverage(RunModes::Editor, snapshots);
		}

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3G): the host fills the label, the
		// development flag and the build; a play session presents its own project's Export.Version and the environment's engine
		// version.
		TEST_CASE("ApplicationBindings: GetGameVersion reads the host's version, label and development flag, the session's version")
		{
			constexpr std::string_view Check = R"(
local game = Application.GetGameVersion()
return { game.Version, game.Major, game.Minor, game.Patch, game.Label, game.Development, game.EngineVersion, game.Build }
)";
			for (const RunModes mode : { RunModes::Editor, RunModes::Release })
			{
				CAPTURE(static_cast<int>(mode));
				Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
				fixture.Environment.Version = "7.8.9";
				fixture.Environment.Game = ScriptGameVersion{ .Version = "0.3.0",
					.Major = 0,
					.Minor = 3,
					.Patch = 0,
					.Label = "demo",
					.Development = mode == RunModes::Editor,
					.EngineVersion = "7.8.9",
					.Build = "7.8.9+3f2a9c1d4e5b" };
				REQUIRE(fixture.Start().has_value());
				const auto read = fixture.Evaluate(Check);
				REQUIRE_MESSAGE(read.has_value(), (read ? std::string() : read.error().ToString()));
				CHECK(read->Value.Get() == Json::array({ "0.3.0", 0, 3, 0, "demo", mode == RunModes::Editor, "7.8.9", "7.8.9+3f2a9c1d4e5b" }));
			}

			// A play session takes Version from its own project and EngineVersion from the host's environment; the host's label,
			// flag and build stay.
			Test::ScriptTestFixture fixture;
			GameVersionHost host;
			host.Environment.Game = ScriptGameVersion{ .Version = "9.9.9", .Label = "demo", .Development = true, .Build = "7.8.9+3f2a9c1d4e5b.dirty" };
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Seed = 71;
			specification.Host = &host;
			specification.Project.Export.Version = "2.3.65535";
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
			PlaySession& session = **created;
			const auto read = session.GetScripts()->Evaluate(Check, {});
			REQUIRE_MESSAGE(read.has_value(), (read ? std::string() : read.error().ToString()));
			CHECK(read->Value.Get() == Json::array({ "2.3.65535", 2, 3, 65535, "demo", true, "7.8.9", "7.8.9+3f2a9c1d4e5b.dirty" }));
			CHECK(session.GetGameVersion() == ScriptGameVersion{ .Version = "2.3.65535", .Major = 2, .Minor = 3, .Patch = 65535, .Label = "demo", .Development = true, .EngineVersion = "7.8.9", .Build = "7.8.9+3f2a9c1d4e5b.dirty" });
			const auto engine = session.GetScripts()->Evaluate("return Application.GetVersion()", {});
			REQUIRE(engine.has_value());
			CHECK(engine->Value.Get() == Json("7.8.9"));
		}

		TEST_CASE("ApplicationBindings: invalid exit codes and read-only quit are refused before effects")
		{
			for (const bool readOnly : { false, true })
			{
				Test::ScriptTestFixture fixture({ .ReadOnly = readOnly });
				REQUIRE(fixture.Start().has_value());
				const auto result = fixture.Evaluate(R"(
for _, value in {2147483648, -2147483649, 1.5, math.huge, 0/0, "0", false} do
	assert(not pcall(Application.Quit, value))
end
return Application.IsHeadless()
)");
				REQUIRE(result.has_value());
				CHECK(result->Value.Get() == Json(true));
				if (readOnly)
				{
					const auto refused = fixture.Evaluate("return not pcall(Application.Quit)");
					REQUIRE(refused.has_value());
					CHECK(refused->Value.Get() == Json(true));
				}
				CHECK_FALSE(fixture.QuitCode.has_value());
				CHECK(fixture.ExternalMutations.empty());
			}
		}

		TEST_CASE("ApplicationBindings: runtime modules reject load-time access before requesting a host")
		{
			auto sandbox = Sandbox::Create({ .Mode = SandboxMode::LoadTime });
			REQUIRE(sandbox.has_value());
			const auto result = (*sandbox)->Evaluate(R"(
for name, fn in {
	Scene = function() return Scene.GetEntityCount() end,
	Input = function() return Input.GetMousePosition() end,
	Time = function() return Time.GetTime() end,
	Assets = function() return Assets.Load("Assets/Missing.scene") end,
	Task = function() return Task.Spawn(function() end) end,
	Random = function() return Random.New(1) end,
	Debug = function() return Debug.Break() end,
	Log = function() return Log.Info("load-time") end,
	Application = function() return Application.IsEditor() end,
} do
	local ok, message = pcall(fn)
	assert(not ok and string.find(message, "not available at load time", 1, true), name)
end
return true
)",
				{});
			REQUIRE(result.has_value());
			CHECK(result->Value.Get() == Json(true));
		}
	}

}
