#include "TestsPCH.h"
#include "Engine/Session/ReplayPlayer.h"

#include "Engine/Asset/ReplayDivergence.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Native/NativeModule.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UiButtonComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/EntityFingerprint.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/UiSystem.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/ReplayRecorder.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/NativeTestModule.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <format>
#include <functional>
#include <string>
#include <vector>

// Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decisions 3E, 3F and 3G: the divergence table, the recording
// of the divergence record, its naming by ReplayPlayer and the pinned game version.

namespace Engine {

	namespace {

		// What a test does to the playback's session at the start of a tick (before the player's Advance plays it).
		using SessionChange = std::function<void(PlaySession&, uint64_t)>;

		struct DivergenceFixture final : IReplayEvaluator
		{
			Test::SceneTestFixture Scene{};
			Test::InMemoryAssetManager Assets{};
			ReplayHeader Header{};

			DivergenceFixture()
			{
				Header.Scene = { UUID(401), "Assets/Scenes/Divergence.scene" };
				Header.Seed = 23;
				Header.EngineVersion = "1";
				Header.Config = "Debug";
			}

			PlaySessionSpecification Specification()
			{
				PlaySessionSpecification spec;
				spec.Registry = &Scene.GetRegistry();
				spec.Assets = &Assets;
				spec.Serial = 31;
				spec.Seed = Header.Seed;
				return spec;
			}

			Scope<PlaySession> Create(const PlaySessionSpecification& spec)
			{
				auto session = PlaySession::CreateFromScene(spec, Scene.GetScene());
				REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
				return std::move(*session);
			}

			// A recording of `ticks` ticks of the fixture's scene in `mode`.
			ReplayDocument Record(uint64_t ticks, ReplayDivergenceMode mode, const PlaySessionSpecification& spec)
			{
				auto session = Create(spec);
				ReplayRecorder recorder;
				REQUIRE(recorder.Begin(Header, *session, mode));
				for (uint64_t tick = 0; tick < ticks; ++tick)
				{
					recorder.CaptureCheckpoint(*session);
					session->Tick();
					REQUIRE(recorder.CaptureAppliedInput(tick, session->GetInput().GetLastAppliedEvents()));
				}
				Result<ReplayDocument> recorded = recorder.Finish(*session);
				REQUIRE_MESSAGE(recorded.has_value(), recorded.error().ToString());
				return std::move(*recorded);
			}

			ReplayDocument Record(uint64_t ticks, ReplayDivergenceMode mode = ReplayDivergenceMode::Sketch) { return Record(ticks, mode, Specification()); }

			static AssetRef<ReplayData> ToData(const ReplayDocument& document)
			{
				auto replay = CreateRef<ReplayData>();
				replay->Header = document.Header;
				replay->Events = document.Events;
				replay->Checkpoints = document.Checkpoints;
				replay->FinalTick = document.FinalTick;
				replay->FinalStateHash = document.FinalStateHash;
				replay->Fingerprint = document.Fingerprint;
				replay->Divergence = document.Divergence;
				replay->FinalDivergence = document.FinalDivergence;
				return AssetRef<ReplayData>(std::move(replay));
			}

			ReplayPlaybackResult Play(AssetRef<ReplayData> replay, const PlaySessionSpecification& spec, ReplayPlaybackOptions options = { true, true },
				const SessionChange& change = {})
			{
				auto session = Create(spec);
				ReplayPlayer player;
				const Status begun = player.Begin(std::move(replay), *session, options);
				REQUIRE_MESSAGE(begun.has_value(), begun.error().ToString());
				bool complete = false;
				for (uint32_t i = 0; i < 10000 && !complete; ++i)
				{
					if (change)
						change(*session, session->GetTick());
					auto advanced = player.Advance(*session, *this);
					REQUIRE(advanced);
					complete = *advanced;
				}
				REQUIRE(complete);
				auto result = player.GetResult();
				REQUIRE(result);
				return *result;
			}

			ReplayPlaybackResult Play(AssetRef<ReplayData> replay, ReplayPlaybackOptions options = { true, true }, const SessionChange& change = {})
			{
				return Play(std::move(replay), Specification(), options, change);
			}

			Result<Json> Evaluate(PlaySession& /*session*/, const ReplayBytecodeExpectation& /*expectation*/) override
			{
				return MakeError(ErrorCode::InvalidState, "the replays here have no expectations");
			}
		};

		// Moves the fixture scene's entity at `path` by 1 cm, as an edit made after the recording.
		void Nudge(Scene& scene, std::string_view path)
		{
			Entity entity = scene.FindEntityByPath(path);
			REQUIRE(entity.IsValid());
			entity.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.x += 0.01f;
			});
		}

		std::string ScriptText(PlaySession& session, std::string_view source)
		{
			REQUIRE(session.GetScripts() != nullptr);
			Result<ScriptEvaluation> value = session.GetScripts()->Evaluate(source, {});
			REQUIRE_MESSAGE(value.has_value(), value.error().ToString());
			return JsonReader(value->Value.Get()).ReadString().value_or(std::string());
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("ReplayDivergence: the table holds every entity the serializer writes, a disabled one included")
		{
			DivergenceFixture f;
			Scene& scene = f.Scene.GetScene();
			Entity root = scene.CreateEntity("Root");
			static_cast<void>(scene.CreateEntity("Child", root));
			Entity disabled = scene.CreateEntity("Disabled");
			disabled.SetActive(false);
			static_cast<void>(scene.CreateEntity("Last"));
			auto session = f.Create(f.Specification());
			session->Tick();

			const Result<ReplayDivergenceTable> table = session->ComputeDivergenceTable();
			REQUIRE_MESSAGE(table.has_value(), table.error().ToString());
			CHECK(table->WorldParts.size() == ReplayDivergenceWorldParts.size());
			// The serializer's entities, in its order.
			const Result<Json> document = SceneSerializer::ToJson(session->GetScene());
			REQUIRE(document.has_value());
			std::vector<UUID> written;
			for (const Json& entity : (*document)["Entities"])
				written.push_back(JsonReader(entity).ReadMember<UUID>("ID").value_or(UUID()));
			REQUIRE(table->Entities.size() == written.size());
			for (size_t index = 0; index < written.size(); ++index)
			{
				CAPTURE(index);
				CHECK(table->Entities[index].Entity == written[index]);
				// Each the entity's fingerprint with Members, every component and Body Full.
				const std::array<UUID, 1> one{ written[index] };
				const Result<std::vector<uint64_t>> fingerprint = session->ComputeEntityFingerprints(one, EntityFingerprintOptions{});
				REQUIRE(fingerprint.has_value());
				CHECK(table->Entities[index].Fingerprint == fingerprint->front());
			}
			CHECK(std::ranges::any_of(table->Entities, [&disabled](const ReplayDivergenceEntry& entry)
			{
				return entry.Entity == disabled.GetUUID();
			}));
			// Equal sessions give equal tables; an entity pending destruction is left out, as the serializer leaves it.
			auto other = f.Create(f.Specification());
			other->Tick();
			const Result<ReplayDivergenceTable> again = other->ComputeDivergenceTable();
			REQUIRE(again.has_value());
			CHECK(again->WorldParts == table->WorldParts);
			CHECK(again->Entities == table->Entities);
			other->GetScene().DestroyEntity(other->GetScene().FindEntityByPath("/Last"));
			const Result<ReplayDivergenceTable> pending = other->ComputeDivergenceTable();
			REQUIRE(pending.has_value());
			CHECK(pending->Entities.size() == table->Entities.size() - 1);
		}

		TEST_CASE("ReplayRecorder: a recording keeps a sketch at every checkpoint by default and delta tables when asked")
		{
			DivergenceFixture f;
			static_cast<void>(f.Scene.GetScene().CreateEntity("A"));
			static_cast<void>(f.Scene.GetScene().CreateEntity("B"));
			const ReplayDocument sketch = f.Record(130);
			CHECK(sketch.Divergence == ReplayDivergenceMode::Sketch);
			REQUIRE(sketch.Checkpoints.size() == 2);
			// The game's version the session presented, never its build.
			REQUIRE(sketch.Header.Game.has_value());
			CHECK(sketch.Header.Game->Version == "1.0.0");
			CHECK(sketch.Header.Game->Label.empty());
			CHECK_FALSE(sketch.Header.Game->Development);
			// Each checkpoint's blob is the sketch of the session's table there.
			auto session = f.Create(f.Specification());
			for (uint64_t tick = 0; tick < 130; ++tick)
			{
				for (const ReplayCheckpoint& checkpoint : sketch.Checkpoints)
				{
					if (checkpoint.Tick != tick)
						continue;
					const Result<ReplayDivergenceTable> table = session->ComputeDivergenceTable();
					REQUIRE(table.has_value());
					REQUIRE(checkpoint.Divergence.has_value());
					CHECK(*checkpoint.Divergence == EncodeReplayDivergenceSketch(*table));
				}
				session->Tick();
			}
			const Result<ReplayDivergenceTable> final = session->ComputeDivergenceTable();
			REQUIRE(final.has_value());
			CHECK(sketch.FinalDivergence == std::optional<std::vector<std::byte>>(EncodeReplayDivergenceSketch(*final)));

			// Exact: the chain rebuilds the same tables; the first holds every entity, the later ones only the changes.
			const ReplayDocument exact = f.Record(130, ReplayDivergenceMode::Exact);
			CHECK(exact.Divergence == ReplayDivergenceMode::Exact);
			CHECK(exact.FinalStateHash == sketch.FinalStateHash);
			ReplayDivergenceDeltaReader chain;
			for (const ReplayCheckpoint& checkpoint : exact.Checkpoints)
			{
				REQUIRE(checkpoint.Divergence.has_value());
				REQUIRE(chain.Apply(*checkpoint.Divergence));
			}
			REQUIRE(exact.FinalDivergence.has_value());
			CHECK(exact.FinalDivergence->size() < exact.Checkpoints.front().Divergence->size());
			REQUIRE(chain.Apply(*exact.FinalDivergence));
			const ReplayDivergenceTable rebuilt = chain.GetTable();
			CHECK(rebuilt.WorldParts == final->WorldParts);
			CHECK(rebuilt.Entities == final->Entities);
			CHECK(ValidateReplayDocument(exact));
			CHECK(ValidateReplayDocument(sketch));
		}

		// The W71.4 review's finding 6: an exact chain's dictionary never shrinks, so a long recording of a game that spawns
		// entities can reach MaxReplayDivergenceDictionaryEntries, which the reader refuses. The recorder refuses such a
		// recording, whether a checkpoint's table or the final one passes the cap, naming the reason and the sketch, and
		// writes nothing; a cap of the scene's entity count stands in for 2^24.
		TEST_CASE("ReplayRecorder: an exact recording whose dictionary would pass its cap is refused with the reason")
		{
			DivergenceFixture f;
			for (int index = 0; index < 3; ++index)
				static_cast<void>(f.Scene.GetScene().CreateEntity(std::format("E{}", index)));
			size_t entities = 0;
			{
				auto session = f.Create(f.Specification());
				const Result<ReplayDivergenceTable> table = session->ComputeDivergenceTable();
				REQUIRE(table.has_value());
				entities = table->Entities.size();
				REQUIRE(entities >= 3);
			}
			const auto record = [&f](uint64_t ticks, ReplayDivergenceMode mode, size_t cap) -> Result<ReplayDocument>
			{
				auto session = f.Create(f.Specification());
				ReplayRecorder recorder;
				REQUIRE(recorder.Begin(f.Header, *session, mode, cap));
				for (uint64_t tick = 0; tick < ticks; ++tick)
				{
					recorder.CaptureCheckpoint(*session);
					session->Tick();
					// After the refusal the recording is invalidated, and the input it would capture is refused too.
					static_cast<void>(recorder.CaptureAppliedInput(tick, session->GetInput().GetLastAppliedEvents()));
				}
				Result<ReplayDocument> finished = recorder.Finish(*session);
				CHECK_FALSE(recorder.IsRecording());
				return finished;
			};
			// 130 ticks: the checkpoint at tick 60 passes the cap; 30 ticks: no checkpoint, so the final table does.
			for (const uint64_t ticks : { uint64_t{ 130 }, uint64_t{ 30 } })
			{
				CAPTURE(ticks);
				const Result<ReplayDocument> refused = record(ticks, ReplayDivergenceMode::Exact, entities - 1);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::InvalidState);
				CHECK(refused.error().GetMessageText().contains(std::format("at tick {} ", ticks == 130 ? 60 : 30)));
				CHECK(refused.error().GetMessageText().contains("record with divergence \"Sketch\" instead"));
			}
			// At the cap the same recording is written, and a sketch has no cap.
			const Result<ReplayDocument> atCap = record(130, ReplayDivergenceMode::Exact, entities);
			REQUIRE_MESSAGE(atCap.has_value(), atCap.error().ToString());
			CHECK(ValidateReplayDocument(*atCap));
			CHECK(record(130, ReplayDivergenceMode::Sketch, entities - 1).has_value());
		}

		TEST_CASE("ReplayPlayer: a failing checkpoint names the first entity that diverged")
		{
			for (const ReplayDivergenceMode mode : { ReplayDivergenceMode::Sketch, ReplayDivergenceMode::Exact })
			{
				CAPTURE(ReplayDivergenceModeToString(mode));
				DivergenceFixture f;
				Scene& scene = f.Scene.GetScene();
				static_cast<void>(scene.CreateEntity("A"));
				static_cast<void>(scene.CreateEntity("B"));
				static_cast<void>(scene.CreateEntity("C"));
				const AssetRef<ReplayData> replay = DivergenceFixture::ToData(f.Record(130, mode));
				CHECK(f.Play(replay).Passed);

				// The scene changes after the recording: C and B (in that order of edits) differ, B first in the scene's order.
				Nudge(scene, "/C");
				Nudge(scene, "/B");
				const UUID b = scene.FindEntityByPath("/B").GetUUID();
				const UUID c = scene.FindEntityByPath("/C").GetUUID();
				const ReplayPlaybackResult failed = f.Play(replay);
				CHECK(failed.CheckpointFailed);
				CHECK(failed.FinalTick == 60);
				REQUIRE(failed.Divergence.has_value());
				CHECK(failed.Divergence->Tick == 60);
				CHECK(failed.Divergence->Complete);
				CHECK(failed.Divergence->Count == 2);
				REQUIRE(failed.Divergence->Entities.size() == 2);
				CHECK(failed.Divergence->Entities[0].Entity == b);
				CHECK(failed.Divergence->Entities[0].Path == "/B");
				CHECK(failed.Divergence->Entities[0].Kind == ReplayDivergenceKind::Changed);
				CHECK(failed.Divergence->Entities[1].Entity == c);
				CHECK(failed.Divergence->WorldParts.empty());
				const std::string named = std::format("the first entity whose state differs from the recording's is /B ({})", b.ToString());
				CHECK(DescribeReplayDivergence(*failed.Divergence) == named);
				CHECK(failed.StopReason.contains(named));

				// Continuing past it, the divergence is the first failed checkpoint's, not the final tick's.
				const ReplayPlaybackResult continued = f.Play(replay, { .Verify = true, .StrictHash = true, .ContinuePastCheckpoint = true });
				CHECK_FALSE(continued.Passed);
				REQUIRE(continued.Divergence.has_value());
				CHECK(continued.Divergence->Tick == 60);
				CHECK(continued.Divergence->Entities.front().Entity == b);
				// Without the strict hash the checkpoints are not compared, and the final tick names it (the exact chain rebuilt
				// through every checkpoint's table).
				const ReplayPlaybackResult atFinal = f.Play(replay, { .Verify = true, .StrictHash = false });
				REQUIRE(atFinal.Divergence.has_value());
				CHECK(atFinal.Divergence->Tick == 130);
				CHECK(atFinal.Divergence->Entities.front().Entity == b);
				// The input check names nothing, and neither does a replay without a divergence record.
				CHECK_FALSE(f.Play(replay, { .Verify = true, .StrictHash = true, .WithoutInput = true }).Divergence.has_value());
				auto unrecorded = CreateRef<ReplayData>(*replay);
				unrecorded->Divergence.reset();
				unrecorded->FinalDivergence.reset();
				for (ReplayCheckpoint& checkpoint : unrecorded->Checkpoints)
					checkpoint.Divergence.reset();
				CHECK_FALSE(f.Play(AssetRef<ReplayData>(std::move(unrecorded))).Divergence.has_value());
			}
		}

		TEST_CASE("ReplayPlayer: an exact replay names every entity that differs, past the sketch's capacity")
		{
			DivergenceFixture f;
			Scene& scene = f.Scene.GetScene();
			for (int index = 0; index < 80; ++index)
				static_cast<void>(scene.CreateEntity(std::format("E{}", index)));
			const AssetRef<ReplayData> exact = DivergenceFixture::ToData(f.Record(70, ReplayDivergenceMode::Exact));
			const AssetRef<ReplayData> sketch = DivergenceFixture::ToData(f.Record(70, ReplayDivergenceMode::Sketch));
			for (int index = 0; index < 70; ++index)
				Nudge(scene, std::format("/E{}", index));

			const ReplayPlaybackResult named = f.Play(exact);
			REQUIRE(named.Divergence.has_value());
			CHECK(named.Divergence->Complete);
			CHECK(named.Divergence->Count == 70);
			// At most 64 listed, the first in the scene's order.
			REQUIRE(named.Divergence->Entities.size() == MaxReplayDivergedEntities);
			CHECK(named.Divergence->Entities.front().Path == "/E0");
			CHECK(named.Divergence->Entities.back().Path == "/E63");

			const ReplayPlaybackResult partial = f.Play(sketch);
			REQUIRE(partial.Divergence.has_value());
			CHECK_FALSE(partial.Divergence->Complete);
			CHECK(partial.Divergence->Count < 70);
			CHECK(partial.StopReason.contains(std::format("more entities differ than the sketch names; it names {}", partial.Divergence->Count)));
			CHECK(partial.StopReason.contains("divergence \"Exact\""));
		}

		TEST_CASE("ReplayPlayer: a difference only in a world-level part names that part")
		{
			struct Part
			{
				std::string_view Name;
				SessionChange Change;
				std::function<void(PlaySessionSpecification&)> Playback;
			};
			const auto at30 = [](std::function<void(PlaySession&)> change) -> SessionChange
			{
				return [change = std::move(change)](PlaySession& session, uint64_t tick)
				{
					if (tick == 30)
						change(session);
				};
			};
			Result<Ref<const NativeModuleTypes>> built = BuildNativeModuleTypes(Test::GetNativeTestModule(), nullptr);
			REQUIRE_MESSAGE(built.has_value(), built.error().ToString());
			const Ref<const NativeModuleTypes> native = std::move(*built);
			const std::vector<Part> parts = {
				{ "Random", at30([](PlaySession& session)
			{
				static_cast<void>(session.GetRandom().NextU64());
			}),
					{} },
				{ "Ids", at30([](PlaySession& session)
			{
				static_cast<void>(session.GetIdGenerator().Next());
			}),
					{} },
				// Reparented away and back without keeping its world pose: every fingerprint is equal, the order is not.
				{ "Structure", at30([](PlaySession& session)
			{
				Scene& scene = session.GetScene();
				const Entity child = scene.FindEntityByPath("/Parent/First");
				REQUIRE(scene.SetParent(child, scene.FindEntityByPath("/Other"), {}, false));
				REQUIRE(scene.SetParent(child, scene.FindEntityByPath("/Parent"), {}, false));
			}),
					{} },
				// The playback runs the native test module's Count system, which the recording did not have.
				{ "Native", {}, [&native](PlaySessionSpecification& spec)
			{
				spec.Native = native;
				InputActionSettings move;
				move.Type = InputActionSettings::ActionType::Axis;
				spec.Project.Input.Actions.emplace(std::string(Test::NativeTestMoveAction), std::move(move));
			} },
				{ "Ui", at30([](PlaySession& session)
			{
				REQUIRE(session.GetUi().SetFocus(session.GetScene(), session.GetScene().FindEntityByPath("/Canvas/Button").GetUUID()));
			}),
					{} },
				{ "SaveData", {}, [](PlaySessionSpecification& spec)
			{
				spec.SaveData.Set(Json{ { "Best", 3 } });
			} },
				{ "WorldPause", at30([](PlaySession& session)
			{
				REQUIRE(session.RequestWorldPause(true, WorldPauseSounds::Pause));
			}),
					{} },
				{ "Locale", at30([](PlaySession& session)
			{
				REQUIRE(session.SetLocale("de"));
			}),
					{} },
			};
			REQUIRE(parts.size() == ReplayDivergenceWorldParts.size());
			DivergenceFixture f;
			Scene& scene = f.Scene.GetScene();
			Entity parent = scene.CreateEntity("Parent");
			static_cast<void>(scene.CreateEntity("First", parent));
			static_cast<void>(scene.CreateEntity("Second", parent));
			static_cast<void>(scene.CreateEntity("Other"));
			Entity canvas = scene.CreateEntity("Canvas");
			canvas.AddComponent<UiCanvasComponent>(UiCanvasComponent{});
			Entity button = scene.CreateEntity("Button", canvas);
			button.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(0.0f), .Pivot = glm::vec2(0.0f), .Position = glm::vec2(0.0f), .Size = glm::vec2(100.0f, 20.0f) });
			button.AddComponent<UiImageComponent>(UiImageComponent{});
			button.AddComponent<UiButtonComponent>(UiButtonComponent{});
			const PlaySessionSpecification recording = f.Specification();
			const AssetRef<ReplayData> replay = DivergenceFixture::ToData(f.Record(70, ReplayDivergenceMode::Sketch, recording));
			CHECK(f.Play(replay, recording).Passed);

			for (const Part& part : parts)
			{
				CAPTURE(part.Name);
				PlaySessionSpecification playback = recording;
				if (part.Playback)
					part.Playback(playback);
				const ReplayPlaybackResult result = f.Play(replay, playback, { true, true }, part.Change);
				CHECK(result.CheckpointFailed);
				REQUIRE(result.Divergence.has_value());
				CHECK(result.Divergence->Entities.empty());
				CHECK(result.Divergence->Complete);
				CHECK(result.Divergence->WorldParts == std::vector<std::string>{ std::string(part.Name) });
				CHECK(result.StopReason.contains(std::format("the world-level {} differs", part.Name)));
			}
		}

		TEST_CASE("ReplayPlayer: a playback presents the recorded game and engine versions and refuses a session that presents others")
		{
			DivergenceFixture f;
			static_cast<void>(f.Scene.GetScene().CreateEntity("A"));
			PlaySessionSpecification pinned = f.Specification();
			pinned.Environment.Version = "0.14.0";
			pinned.GameVersion = ReplayGameVersion{ .Version = "0.3.0", .Label = "demo", .Development = false, .EngineVersion = "0.12.0" };
			{
				auto session = f.Create(pinned);
				const ScriptGameVersion presented = session->GetGameVersion();
				CHECK(presented.Version == "0.3.0");
				CHECK(presented.Major == 0);
				CHECK(presented.Minor == 3);
				CHECK(presented.Patch == 0);
				CHECK(presented.Label == "demo");
				CHECK_FALSE(presented.Development);
				CHECK(presented.EngineVersion == "0.12.0");
				// Application.GetVersion never disagrees with it.
				CHECK(ScriptText(*session, "return Application.GetVersion()") == "0.12.0");
				CHECK(ScriptText(*session, "return Application.GetGameVersion().Label") == "demo");
			}
			// A recording in a pinned session records the pinned version, and plays only where it is presented.
			const AssetRef<ReplayData> replay = DivergenceFixture::ToData(f.Record(70, ReplayDivergenceMode::Sketch, pinned));
			REQUIRE(replay->Header.Game.has_value());
			CHECK(*replay->Header.Game == *pinned.GameVersion);
			CHECK(f.Play(replay, pinned).Passed);
			{
				PlaySessionSpecification host = f.Specification();
				host.Environment.Version = "0.14.0";
				auto session = f.Create(host);
				ReplayPlayer player;
				const Status begun = player.Begin(replay, *session, { true, true });
				REQUIRE_FALSE(begun.has_value());
				CHECK(begun.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(begun.error().ToString().contains("'0.3.0' (label 'demo', not development, engine '0.12.0')"));
				CHECK(begun.error().ToString().contains("'1.0.0' (label '', not development, engine '0.14.0')"));
				CHECK(session->GetTick() == 0);
			}
			// The pinned version is checked as a header's is.
			PlaySessionSpecification invalid = pinned;
			invalid.GameVersion->Version = "1.0";
			CHECK_FALSE(PlaySession::CreateFromScene(invalid, f.Scene.GetScene()).has_value());
			invalid = pinned;
			invalid.GameVersion->Label = "two words";
			CHECK_FALSE(PlaySession::CreateFromScene(invalid, f.Scene.GetScene()).has_value());
		}

		TEST_CASE("ReplayPlayer: a version 5 replay plays with the host's game version")
		{
			DivergenceFixture f;
			static_cast<void>(f.Scene.GetScene().CreateEntity("A"));
			ReplayDocument recorded = f.Record(70);
			// Migrated from version 5: no Game and no divergence record.
			recorded.Header.Game.reset();
			recorded.Divergence.reset();
			recorded.FinalDivergence.reset();
			for (ReplayCheckpoint& checkpoint : recorded.Checkpoints)
				checkpoint.Divergence.reset();
			const AssetRef<ReplayData> replay = DivergenceFixture::ToData(recorded);
			PlaySessionSpecification host = f.Specification();
			host.Environment.Version = "0.14.0";
			host.Project.Export.Version = "2.3.4";
			auto session = f.Create(host);
			ReplayPlayer player;
			REQUIRE(player.Begin(replay, *session, { true, true }));
			CHECK(session->GetGameVersion().Version == "2.3.4");
			CHECK(ScriptText(*session, "return Application.GetVersion()") == "0.14.0");
			CHECK(f.Play(replay, host).Passed);
		}
	}

}
