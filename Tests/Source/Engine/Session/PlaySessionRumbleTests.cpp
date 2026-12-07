#include "TestsPCH.h"
#include "Engine/Session/PlaySession.h"

#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/ReplayRecorder.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3G): a play session's rumble requests, counted in its ticks in
// the frame phase, and what reaches its host's pads: only a live session's running requests, and their stops.

namespace Engine {

	namespace {

		// A host whose pads record what the session sends them.
		class RumbleHost final : public IPlaySessionHost
		{
		public:
			ScriptEnvironment GetScriptEnvironment() const override { return { .IsEditor = false, .IsHeadless = false }; }
			Status SetScriptCursorMode(CursorMode) override { return {}; }
			CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
			void OnScriptError(const ScriptError&, bool) override {}
			void OnScriptPhase(std::string_view, std::string_view) override {}
			Status SetGamepadRumble(uint32_t gamepad, float low, float high) override
			{
				Driven.emplace_back(gamepad, low, high);
				return {};
			}
			bool IsGamepadRumbleSupported(uint32_t gamepad) const override { return gamepad == 0; }
			std::vector<std::tuple<uint32_t, float, float>> Driven{};
		};

		// Rumbler.luau: pad 1 for two ticks and pad 2 for one from tick 0's fixed step, and in OnUpdate the ticks pad 1's request
		// has left (0 without one), so a request made in a fixed step counts that step, and keeps a tick for the frame after it.
		constexpr std::string_view RumblerSource = R"(
local Rumbler = {}
function Rumbler:OnCreate() self.Log = {} end
function Rumbler:OnFixedUpdate()
	if Time.GetTick() == 0 then
		Input.SetGamepadRumble(1, 0.2, 0.4, 2 / 60)
		Input.SetGamepadRumble(2, 0.5, 0.5, 1 / 60)
	end
end
function Rumbler:OnUpdate()
	local rumble = Input.GetGamepadRumble(1)
	table.insert(self.Log, rumble and math.round(rumble.Remaining * 60) or 0)
end
return Script.Define("Rumbler", Rumbler)
)";

		struct RumbleSession
		{
			Test::ScriptTestFixture Fixture{};
			RumbleHost Host{};
			Scope<PlaySession> Session{};
			UUID Rumbler{};

			void Start(bool testMode = false)
			{
				const AssetHandle script(0x6302001);
				REQUIRE(Fixture.AddScript(script, "Assets/Scripts/Rumbler.luau", std::string(RumblerSource)));
				Entity rumbler = Fixture.GetScene().CreateEntity("Rumbler");
				ScriptSlot slot{};
				slot.Script.SetHandle(script);
				rumbler.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
				Rumbler = rumbler.GetUUID();
				PlaySessionSpecification specification{};
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.Project.Simulation.FixedHz = 60;
				specification.TestMode = testMode;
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

			// Evaluates `source` for its effects.
			void Run(std::string_view source) { static_cast<void>(Evaluate(source)); }

			// The ticks pad `gamepad`'s request has left, 0 without one.
			[[nodiscard]] Json Remaining(uint32_t gamepad)
			{
				return Evaluate(std::format("local r = Input.GetGamepadRumble({}) return r and math.round(r.Remaining * 60) or 0", gamepad));
			}

			// What pad `gamepad` was sent, in order.
			[[nodiscard]] std::vector<std::tuple<uint32_t, float, float>> SentTo(uint32_t gamepad) const
			{
				std::vector<std::tuple<uint32_t, float, float>> sent;
				for (const auto& call : Host.Driven)
				{
					if (std::get<0>(call) == gamepad)
						sent.push_back(call);
				}
				return sent;
			}
		};

		using Sent = std::vector<std::tuple<uint32_t, float, float>>;

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("PlaySession: a rumble request counts down in ticks and ends at its duration, a world pause, a session pause and the session's end")
		{
			RumbleSession live;
			live.Start();
			// Three ticks at 60 Hz: the running request reaches the host's pad in each frame, and its end stops it once.
			live.Run("Input.SetGamepadRumble(0, 1, 0.5, 3 / 60)");
			CHECK(live.Remaining(0) == Json(3));
			live.Session->Tick();
			CHECK(live.Remaining(0) == Json(2));
			live.Session->Tick();
			live.Session->Tick();
			CHECK(live.Remaining(0) == Json(0));
			CHECK(live.SentTo(0) == Sent{ { 0, 1.0f, 0.5f }, { 0, 1.0f, 0.5f }, { 0, 0.0f, 0.0f } });
			// A one-tick request made in tick 0's fixed step still reaches the pad in that tick's frame, once (the W63.2 review's
			// finding 1: it counts its own tick, so without a tick kept for the frame no frame would drive it).
			CHECK(live.SentTo(2) == Sent{ { 2, 0.5f, 0.5f }, { 2, 0.0f, 0.0f } });
			live.Session->Tick();
			CHECK(live.SentTo(0).size() == 3);
			// A request made in tick 0's fixed step counted that step: one tick left in its frame, none in the next.
			const auto path = VfsPath::Parse("project://Assets/Tests/Rumbler.luau");
			REQUIRE(path.has_value());
			const auto log = live.Session->GetScripts()->Evaluate("return table.concat(self.Log, ' ')", *path, live.Rumbler);
			REQUIRE_MESSAGE(log.has_value(), (log ? "" : log.error().ToString()));
			CHECK(log->Value.Get() == Json("1 0 0 0"));
			// A duration rounds to the nearest tick, at least one.
			live.Run("Input.SetGamepadRumble(2, 0, 1, 0.001)");
			CHECK(live.Remaining(2) == Json(1));
			live.Run("Input.SetGamepadRumble(2, 0, 1, 10)");
			CHECK(live.Remaining(2) == Json(600));
			live.Run("Input.StopGamepadRumble(2)");
			CHECK(live.Remaining(2) == Json(0));

			// A world pause taking effect ends the running request; one made while the world is paused runs.
			live.Host.Driven.clear();
			live.Run("Input.SetGamepadRumble(0, 0.5, 0.5, 1)");
			live.Session->Tick();
			live.Run("Time.PauseWorld()");
			live.Session->Tick();
			CHECK(live.Remaining(0) == Json(0));
			CHECK(live.SentTo(0) == Sent{ { 0, 0.5f, 0.5f }, { 0, 0.0f, 0.0f } });
			live.Run("Input.SetGamepadRumble(0, 0.25, 0.25, 1)");
			live.Session->Tick();
			CHECK(live.Remaining(0) == Json(59));
			CHECK(live.SentTo(0).back() == std::tuple<uint32_t, float, float>{ 0, 0.25f, 0.25f });
			live.Run("Time.ResumeWorld()");

			// A session pause ends every request.
			live.Session->SetPaused(true);
			CHECK(live.Remaining(0) == Json(0));
			CHECK(live.SentTo(0).back() == std::tuple<uint32_t, float, float>{ 0, 0.0f, 0.0f });
			live.Session->SetPaused(false);

			// The session's end stops the pads it drove.
			live.Run("Input.SetGamepadRumble(3, 0.75, 0, 1)");
			live.Session->Tick();
			CHECK(live.SentTo(3) == Sent{ { 3, 0.75f, 0.0f } });
			live.Session.reset();
			CHECK(live.SentTo(3) == Sent{ { 3, 0.75f, 0.0f }, { 3, 0.0f, 0.0f } });
		}

		TEST_CASE("PlaySession: rumble reaches the host in live play and never in a test, replay, recording or lockstep session")
		{
			// Live play asks the host whether a pad rumbles and drives it.
			RumbleSession live;
			live.Start();
			CHECK(live.Evaluate("return { Input.IsGamepadRumbleSupported(0), Input.IsGamepadRumbleSupported(1) }") == Json::array({ true, false }));
			live.Run("Input.SetGamepadRumble(0, 1, 1, 1)");
			live.Session->Tick();
			CHECK(live.SentTo(0) == Sent{ { 0, 1.0f, 1.0f } });

			// A test run (FeatureTest, a suite, a replay in the Runtime) and a lockstep session (play.step's, a replay in the
			// editor) keep and count the request, never reaching the host, and report no pad.
			const auto checkFixedView = [](RumbleSession& fixedView)
			{
				CHECK(fixedView.Evaluate("return Input.IsGamepadRumbleSupported(0)") == Json(false));
				fixedView.Run("Input.SetGamepadRumble(0, 1, 1, 2 / 60)");
				fixedView.Session->Tick();
				CHECK(fixedView.Remaining(0) == Json(1));
				fixedView.Session->Tick();
				CHECK(fixedView.Remaining(0) == Json(0));
				CHECK(fixedView.Host.Driven.empty());
			};
			RumbleSession test;
			test.Start(true);
			checkFixedView(test);
			RumbleSession lockstep;
			lockstep.Start();
			lockstep.Session->SetLockstep(true, 1);
			checkFixedView(lockstep);

			// A recording: a live session that starts recording (at tick 0, as a recording starts) stops the pad it drove once,
			// and drives none while it records.
			RumbleSession recording;
			recording.Start();
			recording.Run("Input.SetGamepadRumble(0, 1, 1, 1)");
			recording.Session->FrameUpdate(FrameTime{ .DeltaTime = 0.0, .UnscaledDeltaTime = 0.0, .Alpha = 1.0, .FrameIndex = 0 });
			CHECK(recording.SentTo(0) == Sent{ { 0, 1.0f, 1.0f } });
			ReplayHeader header{};
			header.Scene = { AssetHandle(0x6302002), "Assets/Scenes/Rumble.scene" };
			header.Parameters = VariantValue(Json::object());
			header.Seed = recording.Session->GetSeed();
			header.FixedHz = 60;
			header.EngineVersion = "1";
			header.Config = "Debug";
			const Status began = recording.Session->GetRecorder()->Begin(header, *recording.Session);
			REQUIRE_MESSAGE(began.has_value(), (began ? "" : began.error().ToString()));
			CHECK(recording.Evaluate("return Input.IsGamepadRumbleSupported(0)") == Json(false));
			recording.Session->Tick();
			recording.Session->Tick();
			CHECK(recording.SentTo(0) == Sent{ { 0, 1.0f, 1.0f }, { 0, 0.0f, 0.0f } });
			CHECK(recording.Remaining(0) == Json(58));
			recording.Session->GetRecorder()->Cancel();
		}
	}

}
