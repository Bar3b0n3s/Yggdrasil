#include "TestsPCH.h"
#include "Engine/Session/PlaySession.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Support/ExpectLog.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3C): the player's bindings in a play session: applied when it
// starts (the windowed Runtime's user://Input.json), and handed to the host by Input.SaveBindings in live play only.

namespace Engine {

	namespace {

		// A live session's host: records what Input.SaveBindings hands it.
		class BindingsHost final : public IPlaySessionHost
		{
		public:
			ScriptEnvironment GetScriptEnvironment() const override { return { .IsEditor = false, .IsHeadless = false }; }
			Status SetScriptCursorMode(CursorMode) override { return {}; }
			CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
			void OnScriptError(const ScriptError&, bool) override {}
			void OnScriptPhase(std::string_view, std::string_view) override {}
			Status SaveInputBindings(std::span<const InputActionDefinition> actions) override
			{
				Saves.emplace_back(actions.begin(), actions.end());
				return {};
			}
			std::vector<std::vector<InputActionDefinition>> Saves{};
		};

		// Jump (Button: Key.Space), Fire (Button: Key.F) and MoveX (Axis: D positive, A negative).
		InputSettings MakeBindingsActions()
		{
			InputSettings settings;
			settings.Actions["Jump"].Bindings = { "Key.Space" };
			settings.Actions["Fire"].Bindings = { "Key.F" };
			InputActionSettings& moveX = settings.Actions["MoveX"];
			moveX.Type = InputActionSettings::ActionType::Axis;
			moveX.Positive = { "Key.D" };
			moveX.Negative = { "Key.A" };
			return settings;
		}

		struct BindingsSession
		{
			Test::ScriptTestFixture Fixture{};
			BindingsHost Host{};
			Scope<PlaySession> Session{};

			void Start(std::vector<InputActionDefinition> bindings = {}, std::optional<std::string> loadError = std::nullopt, bool testMode = false)
			{
				PlaySessionSpecification specification{};
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.Project.Input = MakeBindingsActions();
				specification.TestMode = testMode;
				specification.InputBindings = std::move(bindings);
				specification.InputBindingsLoadError = std::move(loadError);
				specification.Host = &Host;
				auto created = PlaySession::CreateFromScene(specification, Fixture.GetScene());
				REQUIRE_MESSAGE(created.has_value(), (created ? "" : created.error().ToString()));
				Session = std::move(*created);
				Session->SetExtractionEnabled(false);
			}

			[[nodiscard]] Json Evaluate(std::string_view source)
			{
				const auto evaluated = Session->GetScripts()->Evaluate(source, {});
				REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
				return evaluated->Value.Get();
			}

			[[nodiscard]] std::vector<std::string> GetBindings(std::string_view action) const
			{
				const InputActionMap& actions = Session->GetInput().GetActions();
				const InputActionDefinition& definition = actions.GetDefinition(actions.FindAction(action).value_or(0));
				return definition.Type == InputActionType::Button ? definition.Bindings : definition.Positive;
			}
		};

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("PlaySession: a player's bindings apply at the start, and a stale one is dropped, logged and named by the load error")
		{
			BindingsSession session;
			{
				// One Warn line per dropped action, naming it.
				Test::ExpectLog dash(LogLevel::Warn, "'Dash'");
				Test::ExpectLog moveX(LogLevel::Warn, "'MoveX'");
				Test::ExpectLog fire(LogLevel::Warn, "'Fire'");
				session.Start(
					{
						{ .Name = "MoveX", .Type = InputActionType::Button, .Bindings = { "Key.Right" } },
						{ .Name = "Jump", .Type = InputActionType::Button, .Bindings = { "key.k", "Gamepad.South" } },
						{ .Name = "Dash", .Type = InputActionType::Button, .Bindings = { "Key.LeftShift" } },
						{ .Name = "Fire", .Type = InputActionType::Button, .Bindings = { "Key.Nope" } },
					},
					"the host's own problem");
				CHECK(dash.GetMatchCount() == 1);
				CHECK(moveX.GetMatchCount() == 1);
				CHECK(fire.GetMatchCount() == 1);
			}
			// The valid one applies, by its canonical names; the others keep the project's bindings.
			CHECK(session.GetBindings("Jump") == std::vector<std::string>{ "Key.K", "Gamepad.South" });
			CHECK(session.GetBindings("Fire") == std::vector<std::string>{ "Key.F" });
			CHECK(session.GetBindings("MoveX") == std::vector<std::string>{ "Key.D" });
			CHECK(session.Session->GetInput().GetChangedActions().size() == 1);
			// The load error names the host's problem first, then each dropped action, in name order.
			const Json error = session.Evaluate("return Input.GetBindingsLoadError()");
			const Result<std::string> read = JsonReader(error).ReadString();
			REQUIRE(read.has_value());
			const std::string& text = *read;
			const size_t host = text.find("the host's own problem");
			const size_t dash = text.find("'Dash'");
			const size_t fire = text.find("'Fire'");
			const size_t moveX = text.find("'MoveX'");
			REQUIRE(host != std::string::npos);
			REQUIRE(dash != std::string::npos);
			REQUIRE(fire != std::string::npos);
			REQUIRE(moveX != std::string::npos);
			CHECK(host < dash);
			CHECK(dash < fire);
			CHECK(fire < moveX);
			CHECK(text.contains("Key.Nope"));

			// Every binding applied and no host problem: no load error.
			BindingsSession clean;
			clean.Start({ { .Name = "Fire", .Type = InputActionType::Button, .Bindings = { "Mouse.Left" } } });
			CHECK(clean.Evaluate("return Input.GetBindingsLoadError() == nil") == Json(true));
			CHECK(clean.GetBindings("Fire") == std::vector<std::string>{ "Mouse.Left" });

			// A fixed-view session reports none, as its replay would.
			BindingsSession fixedView;
			fixedView.Start({}, "the host's own problem", true);
			CHECK(fixedView.Evaluate("return Input.GetBindingsLoadError() == nil") == Json(true));
		}

		TEST_CASE("PlaySession: SaveBindings hands the changed actions to the host in live play and writes nothing in a fixed-view session")
		{
			BindingsSession live;
			live.Start();
			CHECK(live.Evaluate(R"(
Input.SetBindings("Jump", { Bindings = { "Key.K" } })
Input.SetBindings("MoveX", { Positive = { "Key.Right" } })
local saved, reason = Input.SaveBindings()
return saved == true and reason == nil
)") == Json(true));
			REQUIRE(live.Host.Saves.size() == 1);
			// The changed actions only, in name order, by canonical names.
			CHECK(live.Host.Saves[0]
				== std::vector<InputActionDefinition>{ { .Name = "Jump", .Type = InputActionType::Button, .Bindings = { "Key.K" } },
					{ .Name = "MoveX", .Type = InputActionType::Axis, .Positive = { "Key.Right" }, .Negative = { "Key.A" } } });
			// A reset leaves nothing to keep.
			CHECK(live.Evaluate("Input.ResetBindings() return Input.SaveBindings()") == Json(true));
			REQUIRE(live.Host.Saves.size() == 2);
			CHECK(live.Host.Saves[1].empty());

			// A test run and a lockstep session save nothing and succeed.
			BindingsSession test;
			test.Start({}, std::nullopt, true);
			CHECK(test.Evaluate("Input.SetBindings('Jump', { Bindings = { 'Key.K' } }) return Input.SaveBindings()") == Json(true));
			CHECK(test.Host.Saves.empty());
			BindingsSession lockstep;
			lockstep.Start();
			lockstep.Session->SetLockstep(true, 1);
			CHECK(lockstep.Evaluate("Input.SetBindings('Jump', { Bindings = { 'Key.K' } }) return Input.SaveBindings()") == Json(true));
			CHECK(lockstep.Host.Saves.empty());

			// A host that keeps no player bindings (editor play) refuses with the reason.
			Test::ScriptTestFixture fixture;
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Project.Input = MakeBindingsActions();
			class DefaultHost final : public IPlaySessionHost
			{
			public:
				ScriptEnvironment GetScriptEnvironment() const override { return { .IsEditor = true, .IsHeadless = false }; }
				Status SetScriptCursorMode(CursorMode) override { return {}; }
				CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
				void OnScriptError(const ScriptError&, bool) override {}
				void OnScriptPhase(std::string_view, std::string_view) override {}
			} defaultHost;
			specification.Host = &defaultHost;
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE_MESSAGE(created.has_value(), (created ? "" : created.error().ToString()));
			const auto refused = (*created)->GetScripts()->Evaluate("local saved, reason = Input.SaveBindings() return { saved, reason }", {});
			REQUIRE_MESSAGE(refused.has_value(), (refused ? "" : refused.error().ToString()));
			const Json& result = refused->Value.Get();
			REQUIRE(result.is_array());
			REQUIRE(result.size() == 2);
			CHECK(result[0] == Json(false));
			CHECK(result[1].is_string());

			// A session without a host keeps nothing, and succeeds as a fixed-view session does.
			specification.Host = nullptr;
			auto hostless = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE_MESSAGE(hostless.has_value(), (hostless ? "" : hostless.error().ToString()));
			const auto kept = (*hostless)->GetScripts()->Evaluate(
				"Input.SetBindings('Jump', { Bindings = { 'Key.K' } }) local saved, reason = Input.SaveBindings() return saved == true and reason == nil", {});
			REQUIRE_MESSAGE(kept.has_value(), (kept ? "" : kept.error().ToString()));
			CHECK(kept->Value.Get() == Json(true));
		}
	}

}
