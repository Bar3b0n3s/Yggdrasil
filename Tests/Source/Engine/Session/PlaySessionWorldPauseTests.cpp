#include "TestsPCH.h"
#include "Engine/Session/PlaySession.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleStateComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The world pause (M35, Docs/Decisions/0050-m35-pause-entity-state.md decisions 1, 2 and 4; World Tree's brief 12): which
// phases hold while the world is paused and which run, when a request takes effect, the behaviours that run while it is
// paused, the world's clock and its tasks, and the state hash's world-pause block.

namespace Engine {

	namespace {

		class PhaseRecorder final : public IPlaySessionObserver
		{
		public:
			void OnPhase(PlaySession& /*session*/, PlaySessionPhase phase, uint64_t /*tick*/) override { Phases.push_back(phase); }
			std::vector<PlaySessionPhase> Phases;
		};

		bool Contains(const std::vector<PlaySessionPhase>& phases, PlaySessionPhase phase)
		{
			return std::ranges::find(phases, phase) != phases.end();
		}

		// A box falling from 3 m onto the ground with an emitter riding it, which emits every tick and draws from its own
		// stream: the world's physics and particles in one entity pair.
		void AddFallingEmitter(Scene& scene)
		{
			static_cast<void>(Test::AddGround(scene));
			Entity box = Test::AddBoxBody(scene, "Box", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Test::PatchRigidBody(box, [](RigidBodyComponent& body)
			{
				body.InitialLinearVelocity = glm::vec3(2.0f, 4.0f, 0.0f);
			});
			Entity emitter = scene.CreateEntity("Sparks");
			REQUIRE(scene.SetParent(emitter, box, std::nullopt, false));
			emitter.AddComponent<ParticleEmitterComponent>(ParticleEmitterComponent{ .Rate = 600.0f,
				.Burst = 32,
				.MaxParticles = 512,
				.Seed = 7,
				.Shape = ParticleEmitterShape::Sphere,
				.Acceleration = glm::vec3(0.0f, -9.81f, 0.0f),
				.Drag = 0.5f });
		}

		void AttachScript(Entity entity, AssetHandle script)
		{
			ScriptSlot slot{};
			slot.Script.SetHandle(script);
			entity.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
		}

		PlaySessionSpecification MakeScriptSpecification(Test::ScriptTestFixture& fixture)
		{
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Seed = 35;
			specification.Serial = 35;
			return specification;
		}

		// Runs `ticks` ticks in frames of `stepsPerFrame` fixed steps each (the last frame holds the rest).
		void RunGroupedTicks(PlaySession& session, uint32_t ticks, uint32_t stepsPerFrame)
		{
			for (uint32_t done = 0; done < ticks;)
			{
				const uint32_t steps = std::min(stepsPerFrame, ticks - done);
				for (uint32_t step = 0; step < steps; ++step)
					session.FixedStep();
				const double delta = static_cast<double>(steps) * session.GetFixedDelta();
				session.FrameUpdate(FrameTime{ .DeltaTime = delta, .UnscaledDeltaTime = delta, .Alpha = 1.0, .FrameIndex = 0 });
				done += steps;
			}
		}

		// The number a script evaluation on `entity` returns.
		double EvaluateNumber(PlaySession& session, std::string_view source, std::string_view path)
		{
			const UUID entity = Test::GetEntityId(session.GetScene(), path);
			REQUIRE(entity.IsValid());
			const Result<ScriptEvaluation> evaluated = session.GetScripts()->Evaluate(source, {}, entity);
			REQUIRE_MESSAGE(evaluated.has_value(), evaluated.error().ToString());
			const Result<double> value = JsonReader(evaluated->Value.Get()).ReadDouble();
			REQUIRE_MESSAGE(value.has_value(), value.error().ToString());
			return *value;
		}

		// A looping AudioSource of the built-in silent clip that plays on start, in `group`.
		void AddLoopingSource(Scene& scene, std::string_view name, AudioGroup group)
		{
			AudioSourceComponent source;
			source.Clip.SetHandle(BuiltinAssetHandles::SilentClip);
			source.Loop = true;
			source.PlayOnStart = true;
			source.Group = group;
			scene.CreateEntity(name).AddComponent<AudioSourceComponent>(source);
		}

		// The engine's voice of the AudioSource entity at `path` of the session's scene; fails the test case without one.
		AudioVoiceInfo GetSourceVoice(PlaySession& session, const AudioEngine& audio, std::string_view path)
		{
			const UUID owner = Test::GetEntityId(session.GetScene(), path);
			for (const AudioVoiceInfo& voice : audio.GetVoices())
			{
				if (voice.Owner == owner.GetValue())
					return voice;
			}
			FAIL("the source has no voice");
			return AudioVoiceInfo{};
		}

		// Whether the entity at `path` of the session's scene has a 3D physics body.
		bool HasBody(PlaySession& session, std::string_view path)
		{
			return session.GetPhysics().GetLinearVelocity(Test::GetEntityId(session.GetScene(), path)).has_value();
		}

		// A behaviour that counts its updates and its task's runs and records the clocks it saw; with `runsWhilePaused`, its
		// class sets RunsWhileWorldPaused. Its delay of a quarter of a second (15 ticks at 60 Hz), begun in OnStart, records
		// the session tick it ended at.
		std::string MakeCountingBehaviour(std::string_view name, bool runsWhilePaused)
		{
			return std::format(R"(
local B = {{ RunsWhileWorldPaused = {} }}
function B:OnCreate()
	self.Fixed = 0
	self.Updates = 0
	self.LateUpdates = 0
	self.TaskRuns = 0
	self.DelayEndedAt = -1
	self.LastWorldTick = -1
	self.LastSessionTick = -1
end
function B:OnStart()
	Task.Spawn(function()
		while true do
			Task.WaitTicks(1)
			self.TaskRuns += 1
		end
	end)
	Task.Delay(0.25, function() self.DelayEndedAt = Time.GetSessionTick() end)
end
function B:OnFixedUpdate()
	self.Fixed += 1
	self.LastWorldTick = Time.GetTick()
	self.LastSessionTick = Time.GetSessionTick()
end
function B:OnUpdate() self.Updates += 1 end
function B:OnLateUpdate() self.LateUpdates += 1 end
return Script.Define("{}", B)
)",
				runsWhilePaused ? "true" : "false", name);
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("PlaySession: a paused world runs none of the world's phases, and its bodies and particles hold until it resumes")
		{
			// The reference never pauses; the paused session pauses at tick 10 for 60 ticks, then resumes for one tick, which
			// must leave its box and particles exactly where the reference's eleventh tick leaves them.
			Test::SceneTestFixture fixture;
			AddFallingEmitter(fixture.GetScene());
			Result<Scope<PlaySession>> reference = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture, 42, PlayMode::Simulate));
			REQUIRE_MESSAGE(reference.has_value(), reference.error().ToString());
			PhaseRecorder recorder;
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture, 42, PlayMode::Simulate);
			specification.Observer = &recorder;
			Result<Scope<PlaySession>> paused = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(paused.has_value(), paused.error().ToString());
			PlaySession& session = **paused;
			Test::RunTicks(**reference, 11);
			Test::RunTicks(session, 10);

			REQUIRE(session.RequestWorldPause(true));
			CHECK(session.IsWorldPaused());
			const UUID box = Test::GetEntityId(session.GetScene(), "/Box");
			const Result<glm::vec3> velocity = session.GetPhysics().GetLinearVelocity(box);
			REQUIRE(velocity.has_value());
			CHECK(glm::length(*velocity) > 1.0f);
			const glm::vec3 position = Test::GetWorldPosition(session, "/Box");
			const Entity sparks = session.GetScene().FindEntityByPath("/Box/Sparks");
			REQUIRE(sparks.IsValid());
			const std::optional<uint64_t> digest = FindParticleDigest(sparks);
			REQUIRE(digest.has_value());

			recorder.Phases.clear();
			session.Tick();
			// Simulate runs no script or audio phase; the paused world runs no world phase either.
			CHECK(recorder.Phases == std::vector<PlaySessionPhase>{ PlaySessionPhase::InterpolationSnapshot, PlaySessionPhase::ApplyInput, PlaySessionPhase::TextLatch, PlaySessionPhase::UiInput, PlaySessionPhase::PreStepTransformUpdate, PlaySessionPhase::DestroyFlush, PlaySessionPhase::PostStepTransformUpdate, PlaySessionPhase::UiLayout, PlaySessionPhase::LatchFrame, PlaySessionPhase::FrameDestroyFlush, PlaySessionPhase::FrameTransformUpdate, PlaySessionPhase::FrameUiLayout, PlaySessionPhase::RenderExtraction });
			Test::RunTicks(session, 59);
			CHECK(session.GetTick() == 70);
			CHECK(session.GetWorldTick() == 10);
			CHECK(Test::GetWorldPosition(session, "/Box") == position);
			const Result<glm::vec3> heldVelocity = session.GetPhysics().GetLinearVelocity(box);
			REQUIRE(heldVelocity.has_value());
			CHECK(*heldVelocity == *velocity);
			CHECK(FindParticleDigest(sparks) == digest);
			CHECK(sparks.GetComponent<ParticleStateComponent>().State.Steps == 10);

			REQUIRE(session.RequestWorldPause(false));
			CHECK_FALSE(session.IsWorldPaused());
			recorder.Phases.clear();
			session.Tick();
			for (const PlaySessionPhase phase : { PlaySessionPhase::SpriteAnimation, PlaySessionPhase::AnimationSystem, PlaySessionPhase::NavigationAgents,
					 PlaySessionPhase::PhysicsPreStep,
					 PlaySessionPhase::PhysicsStep, PlaySessionPhase::PhysicsPostStep, PlaySessionPhase::Physics2DPreStep, PlaySessionPhase::Physics2DStep,
					 PlaySessionPhase::Physics2DPostStep, PlaySessionPhase::Particles })
			{
				CAPTURE(PlaySessionPhaseToString(phase));
				CHECK(Contains(recorder.Phases, phase));
			}
			CHECK(session.GetWorldTick() == 11);
			// The resumed tick is the reference's eleventh: the body kept its velocity, the emitter its stream.
			CHECK(Test::GetWorldPosition(session, "/Box") == Test::GetWorldPosition(**reference, "/Box"));
			const Result<glm::vec3> resumedVelocity = session.GetPhysics().GetLinearVelocity(box);
			const Result<glm::vec3> referenceVelocity = (*reference)->GetPhysics().GetLinearVelocity(box);
			REQUIRE(resumedVelocity.has_value());
			REQUIRE(referenceVelocity.has_value());
			CHECK(*resumedVelocity == *referenceVelocity);
			const Entity referenceSparks = (*reference)->GetScene().FindEntityByPath("/Box/Sparks");
			REQUIRE(referenceSparks.IsValid());
			CHECK(FindParticleDigest(sparks) == FindParticleDigest(referenceSparks));
		}

		TEST_CASE("PlaySession: a world pause takes effect at the next fixed step, and a later request before it replaces the first")
		{
			Test::SceneTestFixture fixture;
			AddFallingEmitter(fixture.GetScene());
			PhaseRecorder recorder;
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture, 42, PlayMode::Simulate);
			specification.Observer = &recorder;
			Result<Scope<PlaySession>> started = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			Test::RunTicks(session, 3);

			// Requested between ticks: the frame phase of a frame without a step still runs the world's particles, since the
			// pause holds from the next fixed step on.
			REQUIRE(session.RequestWorldPause(true, WorldPauseSounds::Finish));
			CHECK(session.IsWorldPaused());
			CHECK(session.GetWorldPauseSounds() == WorldPauseSounds::Finish);
			recorder.Phases.clear();
			session.FrameUpdate(FrameTime{ .DeltaTime = 0.008, .UnscaledDeltaTime = 0.008, .Alpha = 0.5, .FrameIndex = 0 });
			CHECK(Contains(recorder.Phases, PlaySessionPhase::Particles));
			// A resume before the step cancels the pause: the step runs the world.
			REQUIRE(session.RequestWorldPause(false));
			CHECK_FALSE(session.IsWorldPaused());
			recorder.Phases.clear();
			session.Tick();
			CHECK(Contains(recorder.Phases, PlaySessionPhase::PhysicsStep));
			CHECK(session.GetWorldTick() == 4);
			// A pause, then a pause with another sounds choice: the later one is the one in force.
			REQUIRE(session.RequestWorldPause(true));
			REQUIRE(session.RequestWorldPause(true, WorldPauseSounds::Finish));
			recorder.Phases.clear();
			session.Tick();
			CHECK_FALSE(Contains(recorder.Phases, PlaySessionPhase::PhysicsStep));
			CHECK_FALSE(Contains(recorder.Phases, PlaySessionPhase::Particles));
			CHECK(session.GetWorldPauseSounds() == WorldPauseSounds::Finish);
			CHECK(session.GetWorldTick() == 4);
			CHECK(session.GetTick() == 5);
			// A value outside the enumeration is refused, and nothing changes.
			CHECK_FALSE(session.RequestWorldPause(false, static_cast<WorldPauseSounds>(7)));
			CHECK(session.IsWorldPaused());
		}

		TEST_CASE("PlaySession: while the world is paused only behaviours that run while it is paused update, and the world's clock and tasks hold")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle world(0x350001), menu(0x350002);
			REQUIRE(fixture.AddScript(world, "Assets/Scripts/World.luau", MakeCountingBehaviour("World", false)));
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Menu.luau", MakeCountingBehaviour("Menu", true)));
			AttachScript(fixture.GetScene().CreateEntity("World"), world);
			AttachScript(fixture.GetScene().CreateEntity("Menu"), menu);
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(MakeScriptSpecification(fixture), fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 10);
			// Paused from a script, as a pause menu does; it takes effect at tick 10.
			REQUIRE(session.GetScripts()->Evaluate("Time.PauseWorld()", {}, Test::GetEntityId(session.GetScene(), "/Menu")));
			CHECK(EvaluateNumber(session, "return if Time.IsWorldPaused() then 1 else 0", "/World") == 1.0);
			Test::RunTicks(session, 20);
			// Between ticks of the pause: the world's clock held at 10 while the session's reached 30.
			CHECK(EvaluateNumber(session, "return Time.GetTick()", "/Menu") == 10.0);
			CHECK(EvaluateNumber(session, "return Time.GetTime()", "/Menu") == doctest::Approx(10.0 / 60.0));
			CHECK(EvaluateNumber(session, "return Time.GetSessionTick()", "/Menu") == 30.0);
			CHECK(EvaluateNumber(session, "return Time.GetSessionTime()", "/Menu") == doctest::Approx(30.0 / 60.0));
			CHECK(EvaluateNumber(session, "return self.Fixed", "/World") == 10.0);
			CHECK(EvaluateNumber(session, "return self.Fixed", "/Menu") == 30.0);
			// The menu's delay counts the session's ticks and ended during the pause; the world's waits.
			CHECK(EvaluateNumber(session, "return self.DelayEndedAt", "/Menu") == 15.0);
			CHECK(EvaluateNumber(session, "return self.DelayEndedAt", "/World") == -1.0);
			REQUIRE(session.GetScripts()->Evaluate("Time.ResumeWorld()", {}, Test::GetEntityId(session.GetScene(), "/Menu")));
			Test::RunTicks(session, 30);

			CHECK(session.GetTick() == 60);
			CHECK(session.GetWorldTick() == 40);
			CHECK(EvaluateNumber(session, "return self.Fixed", "/World") == 40.0);
			CHECK(EvaluateNumber(session, "return self.Updates", "/World") == 40.0);
			CHECK(EvaluateNumber(session, "return self.LateUpdates", "/World") == 40.0);
			CHECK(EvaluateNumber(session, "return self.Fixed", "/Menu") == 60.0);
			CHECK(EvaluateNumber(session, "return self.Updates", "/Menu") == 60.0);
			CHECK(EvaluateNumber(session, "return self.LateUpdates", "/Menu") == 60.0);
			// The world's task ran at world ticks 1 to 39, the menu's at session ticks 1 to 59.
			CHECK(EvaluateNumber(session, "return self.TaskRuns", "/World") == 39.0);
			CHECK(EvaluateNumber(session, "return self.TaskRuns", "/Menu") == 59.0);
			// The world's quarter-second delay came due at its world tick 15, the session's tick 35.
			CHECK(EvaluateNumber(session, "return self.DelayEndedAt", "/World") == 35.0);
			CHECK(EvaluateNumber(session, "return self.LastWorldTick", "/World") == 39.0);
			CHECK(EvaluateNumber(session, "return self.LastWorldTick", "/Menu") == 39.0);
			CHECK(EvaluateNumber(session, "return self.LastSessionTick", "/Menu") == 59.0);
			CHECK(session.GetScriptErrors().GetErrors().empty());
		}

		TEST_CASE("PlaySession: the world-pause block of the state hash is empty until the session first asks to pause")
		{
			Test::SceneTestFixture fixture;
			AddFallingEmitter(fixture.GetScene());
			const auto start = [&fixture]()
			{
				Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture, 42, PlayMode::Simulate));
				REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
				return std::move(*session);
			};
			const Scope<PlaySession> plain = start();
			const Scope<PlaySession> resumedOnly = start();
			const Scope<PlaySession> cancelled = start();
			Test::RunTicks(*plain, 5);
			Test::RunTicks(*resumedOnly, 5);
			Test::RunTicks(*cancelled, 5);
			// A resume without a pause asks for nothing: the hash stays the hash of a session without a world pause.
			REQUIRE(resumedOnly->RequestWorldPause(false));
			CHECK(resumedOnly->ComputeStateHash() == plain->ComputeStateHash());
			// A pending pause is part of the state the next tick starts from.
			REQUIRE(cancelled->RequestWorldPause(true));
			CHECK(cancelled->ComputeStateHash() != plain->ComputeStateHash());
			// Cancelled before it took effect, the world ran as the plain one's, but the session asked to pause: the block holds.
			REQUIRE(cancelled->RequestWorldPause(false));
			Test::RunTicks(*plain, 5);
			Test::RunTicks(*resumedOnly, 5);
			Test::RunTicks(*cancelled, 5);
			CHECK(resumedOnly->ComputeStateHash() == plain->ComputeStateHash());
			CHECK(cancelled->ComputeStateHash() != plain->ComputeStateHash());
			// The world's clock is in the block: two sessions at one tick, paused for different spans, hash apart.
			const Scope<PlaySession> shortPause = start();
			const Scope<PlaySession> longPause = start();
			for (PlaySession* session : { shortPause.get(), longPause.get() })
			{
				Test::RunTicks(*session, 5);
				REQUIRE(session->RequestWorldPause(true));
			}
			Test::RunTicks(*shortPause, 2);
			Test::RunTicks(*longPause, 3);
			REQUIRE(shortPause->RequestWorldPause(false));
			Test::RunTicks(*shortPause, 1);
			REQUIRE(shortPause->GetTick() == longPause->GetTick());
			CHECK(shortPause->ComputeStateHash() != longPause->ComputeStateHash());
		}

		TEST_CASE("PlaySession: a run that pauses and resumes its world reaches one state hash however its ticks are grouped into frames")
		{
			// The menu pauses the world at tick 10 from its OnFixedUpdate and resumes it at tick 40; a box flies throughout.
			Test::ScriptTestFixture fixture;
			const AssetHandle menu(0x350003);
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Menu.luau", R"(
local M = { RunsWhileWorldPaused = true }
function M:OnFixedUpdate()
	local tick = Time.GetSessionTick()
	if tick == 10 then Time.PauseWorld() end
	if tick == 40 then Time.ResumeWorld() end
end
return Script.Define("Menu", M)
)"));
			AttachScript(fixture.GetScene().CreateEntity("Menu"), menu);
			Entity box = Test::AddBoxBody(fixture.GetScene(), "Box", glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Test::PatchRigidBody(box, [](RigidBodyComponent& body)
			{
				body.InitialLinearVelocity = glm::vec3(3.0f, 2.0f, 0.0f);
			});
			std::vector<uint64_t> hashes;
			for (const uint32_t stepsPerFrame : { 1U, 2U, 3U })
			{
				CAPTURE(stepsPerFrame);
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(MakeScriptSpecification(fixture), fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
				PlaySession& session = **started;
				session.SetExtractionEnabled(false);
				RunGroupedTicks(session, 60, stepsPerFrame);
				CHECK(session.GetTick() == 60);
				// Paused from tick 11 (the request of tick 10 takes effect at the next step) to tick 40 (the resume of tick 40
				// takes effect at tick 41): 30 held ticks.
				CHECK(session.GetWorldTick() == 30);
				CHECK(session.GetScriptErrors().GetErrors().empty());
				hashes.push_back(session.ComputeStateHash());
			}
			CHECK(hashes[1] == hashes[0]);
			CHECK(hashes[2] == hashes[0]);
		}

		// Decision 1 (the review of W35.1, its finding 5): the pause is session state, so a pause menu that loads a scene, or
		// a reload, without resuming first starts the new scene with its world held: its behaviours start but do not update,
		// its world's voices start held, and the world's clock keeps its value; after a resume everything runs.
		TEST_CASE("PlaySession: a world pause lasts across Scene.Load and Scene.Reload, the new scene starting with its world held and its voices paused")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle menu(0x350006), level(0x350007), next(0x350008);
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Menu.luau", R"(
local M = { RunsWhileWorldPaused = true }
function M:OnFixedUpdate()
	local tick = Time.GetSessionTick()
	if tick == 5 then Time.PauseWorld() end
	if tick == 8 then Scene.Load(Assets.Load("Assets/Scenes/Next.scene")) end
end
return Script.Define("Menu", M)
)"));
			REQUIRE(fixture.AddScript(level, "Assets/Scripts/Level.luau", R"(
local L = {}
function L:OnCreate()
	self.Started = 0
	self.Fixed = 0
end
function L:OnStart() self.Started += 1 end
function L:OnFixedUpdate() self.Fixed += 1 end
return Script.Define("Level", L)
)"));
			// The loaded scene: a world behaviour, a listener and two looping sources, one of the world (Sfx), one of the UI.
			Scene& scene = fixture.GetScene();
			AttachScript(scene.CreateEntity("Level"), level);
			scene.CreateEntity("Listener").AddComponent<AudioListenerComponent>();
			AddLoopingSource(scene, "Music", AudioGroup::Sfx);
			AddLoopingSource(scene, "Click", AudioGroup::Ui);
			Result<Json> document = SceneSerializer::ToJson(scene);
			REQUIRE(document.has_value());
			auto data = CreateRef<SceneData>();
			data->Document = CreateRef<const Json>(std::move(*document));
			fixture.GetAssetManager().Publish(next, data, "Assets/Scenes/Next.scene");
			for (const std::string_view name : { "/Level", "/Listener", "/Music", "/Click" })
				scene.DestroyEntity(scene.FindEntityByPath(name));
			AttachScript(scene.CreateEntity("Menu"), menu);

			VirtualFileSystem vfs;
			Result<Scope<AudioEngine>> createdAudio = AudioEngine::Create(AudioEngineSpecification{ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(createdAudio.has_value(), createdAudio.error().ToString());
			AudioEngine& audio = **createdAudio;
			PlaySessionSpecification specification = MakeScriptSpecification(fixture);
			specification.Audio = &audio;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, scene);
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			// The menu pauses at tick 5 (the world ran ticks 0 to 5) and loads the next scene at tick 8, without resuming.
			Test::RunTicks(session, 12);
			REQUIRE(session.GetSceneGeneration() == 2);
			const auto checkHeld = [&session, &audio]()
			{
				CHECK(session.IsWorldPaused());
				CHECK(session.GetWorldTick() == 6);
				CHECK(EvaluateNumber(session, "return self.Started", "/Level") == 1.0);
				CHECK(EvaluateNumber(session, "return self.Fixed", "/Level") == 0.0);
				REQUIRE(session.GetAudioSystem() != nullptr);
				CHECK(session.GetAudioSystem()->IsWorldPaused());
				CHECK(GetSourceVoice(session, audio, "/Music").Paused);
				CHECK_FALSE(GetSourceVoice(session, audio, "/Click").Paused);
			};
			checkHeld();

			// A reload while the world is still paused: the reloaded scene starts held too.
			REQUIRE(session.GetScripts()->Evaluate("Scene.Reload()", {}));
			Test::RunTicks(session, 3);
			REQUIRE(session.GetSceneGeneration() == 3);
			checkHeld();

			// After a resume the new scene's world runs: its behaviour updates, its world clock counts, its voice plays.
			REQUIRE(session.GetScripts()->Evaluate("Time.ResumeWorld()", {}));
			Test::RunTicks(session, 4);
			CHECK_FALSE(session.IsWorldPaused());
			CHECK(session.GetWorldTick() == 10);
			CHECK(EvaluateNumber(session, "return self.Fixed", "/Level") == 4.0);
			CHECK_FALSE(session.GetAudioSystem()->IsWorldPaused());
			CHECK_FALSE(GetSourceVoice(session, audio, "/Music").Paused);
			CHECK(session.GetScriptErrors().GetErrors().empty());
		}

		// The batch-2 landing (ADR 0042's merge notes: M28 and M35 both change the audio lines of PlaySession's scene
		// replacement): a Scene.Load and a Scene.Reload while the world is paused keep both the session's audio mix (M28,
		// Docs/Decisions/0043-m28-game-services.md decision 9) and the world pause on the new scene's voices (M35, decision 3),
		// and the session's end restores the mix recorded before it.
		TEST_CASE("PlaySession: a Scene.Load while the world is paused keeps the session's audio mix and holds the new scene's world voices")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle menu(0x35000d), next(0x35000e);
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Menu.luau", R"(
local M = { RunsWhileWorldPaused = true }
function M:OnFixedUpdate()
	local tick = Time.GetSessionTick()
	if tick == 3 then
		Audio.SetGroupVolume("Sfx", 0.25)
		Audio.SetGroupVolume("Ui", 0.5)
	end
	if tick == 5 then Time.PauseWorld() end
	if tick == 8 then Scene.Load(Assets.Load("Assets/Scenes/Next.scene")) end
end
return Script.Define("Menu", M)
)"));
			// The loaded scene: a listener and two looping sources, one of the world (Sfx), one of the UI.
			Scene& scene = fixture.GetScene();
			scene.CreateEntity("Listener").AddComponent<AudioListenerComponent>();
			AddLoopingSource(scene, "Music", AudioGroup::Sfx);
			AddLoopingSource(scene, "Click", AudioGroup::Ui);
			Result<Json> document = SceneSerializer::ToJson(scene);
			REQUIRE(document.has_value());
			auto data = CreateRef<SceneData>();
			data->Document = CreateRef<const Json>(std::move(*document));
			fixture.GetAssetManager().Publish(next, data, "Assets/Scenes/Next.scene");
			for (const std::string_view name : { "/Listener", "/Music", "/Click" })
				scene.DestroyEntity(scene.FindEntityByPath(name));
			AttachScript(scene.CreateEntity("Menu"), menu);

			VirtualFileSystem vfs;
			Result<Scope<AudioEngine>> createdAudio = AudioEngine::Create(AudioEngineSpecification{ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(createdAudio.has_value(), createdAudio.error().ToString());
			AudioEngine& audio = **createdAudio;
			REQUIRE(audio.SetGroupVolume(AudioGroup::Sfx, 0.75f));
			PlaySessionSpecification specification = MakeScriptSpecification(fixture);
			specification.Audio = &audio;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, scene);
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			Scope<PlaySession> session = std::move(*started);
			session->SetExtractionEnabled(false);
			Test::RunTicks(*session, 12);
			REQUIRE(session->GetSceneGeneration() == 2);
			const auto checkKept = [&session, &audio]()
			{
				CHECK(audio.GetGroupVolume(AudioGroup::Sfx) == 0.25f);
				CHECK(audio.GetGroupVolume(AudioGroup::Ui) == 0.5f);
				CHECK(session->IsWorldPaused());
				REQUIRE(session->GetAudioSystem() != nullptr);
				CHECK(session->GetAudioSystem()->IsWorldPaused());
				CHECK(GetSourceVoice(*session, audio, "/Music").Paused);
				CHECK_FALSE(GetSourceVoice(*session, audio, "/Click").Paused);
			};
			checkKept();
			REQUIRE(session->GetScripts()->Evaluate("Scene.Reload()", {}));
			Test::RunTicks(*session, 3);
			REQUIRE(session->GetSceneGeneration() == 3);
			checkKept();
			CHECK(session->GetScriptErrors().GetErrors().empty());
			session.reset();
			CHECK(audio.GetGroupVolume(AudioGroup::Sfx) == 0.75f);
			CHECK(audio.GetGroupVolume(AudioGroup::Ui) == 1.0f);
		}

		// Decision 2 (the review of W35.1, its finding 5): a menu creates and destroys entities while the world is paused. A
		// scripted body it creates starts (OnStart, in the paused tick's start flush) with its body, which does not move, and
		// its OnFixedUpdate holds; destroyed, it gets its OnDestroy and loses its body in the paused tick's destroy flush.
		TEST_CASE("PlaySession: a menu creates and destroys a scripted body while the world is paused, which starts with a body that holds and is torn down")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle menu(0x350009), faller(0x35000a);
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Menu.luau", R"(
local M = { RunsWhileWorldPaused = true }
function M:OnFixedUpdate()
	local tick = Time.GetSessionTick()
	if tick == 2 then Time.PauseWorld() end
	if tick == 4 then
		local body = Scene.CreateEntity("Body")
		body:GetComponent("Transform").Translation = vector.create(0, 5, 0)
		body:AddComponent("RigidBody", {})
		body:AddComponent("SphereCollider", {Radius = 0.5})
		body:AddComponent("Script", {Scripts = {{Script = Assets.Load("Assets/Scripts/Faller.luau"), Fields = {}, ExecutionOrder = 0}}})
		self.Body = body
	end
	if tick == 9 then self.Body:Destroy() end
end
return Script.Define("Menu", M)
)"));
			REQUIRE(fixture.AddScript(faller, "Assets/Scripts/Faller.luau", R"(
local F = {}
function F:OnCreate()
	self.Started = 0
	self.Fixed = 0
end
function F:OnStart() self.Started += 1 end
function F:OnFixedUpdate() self.Fixed += 1 end
function F:OnDestroy() Scene.CreateEntity("FallerDestroyed") end
return Script.Define("Faller", F)
)"));
			AttachScript(fixture.GetScene().CreateEntity("Menu"), menu);
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(MakeScriptSpecification(fixture), fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			// Created at tick 4, started at tick 5's start flush, both in the pause that began at tick 3.
			Test::RunTicks(session, 8);
			REQUIRE(session.IsWorldPaused());
			CHECK(EvaluateNumber(session, "return self.Started", "/Body") == 1.0);
			CHECK(EvaluateNumber(session, "return self.Fixed", "/Body") == 0.0);
			CHECK(HasBody(session, "/Body"));
			CHECK(Test::GetWorldPosition(session, "/Body") == glm::vec3(0.0f, 5.0f, 0.0f));

			// Destroyed at tick 9, while still paused.
			Test::RunTicks(session, 2);
			CHECK(session.IsWorldPaused());
			CHECK_FALSE(session.GetScene().FindEntityByPath("/Body").IsValid());
			CHECK(session.GetScene().FindEntityByPath("/FallerDestroyed").IsValid());
			CHECK(session.GetWorldTick() == 3);
			CHECK(session.GetScriptErrors().GetErrors().empty());
		}

		// Decision 2 (the review of W35.1, its finding 4): no world phase runs while the world is paused, so no new contact or
		// animation event arises, but the destroy flush still closes the pairs of the entities destroyed or disabled meanwhile
		// and the start flush still delivers the events held for an instance starting then. Both reach every behaviour, one
		// that holds while the world is paused too, since gating them would leave an exit without its enter.
		TEST_CASE("PlaySession: while the world is paused the destroy flush's exits and the start flush's held events reach every behaviour")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle menu(0x35000b), watch(0x35000c);
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Menu.luau", R"(
local M = { RunsWhileWorldPaused = true }
function M:OnFixedUpdate()
	local tick = Time.GetSessionTick()
	if tick == 3 then
		Scene.FindByName("Visitor"):GetComponent("Transform"):Teleport(vector.create(20, 0.5, 0))
		Scene.FindByName("Late"):AddComponent("Script", {Scripts = {{Script = Assets.Load("Assets/Scripts/Watch.luau"), Fields = {}, ExecutionOrder = 0}}})
		Time.PauseWorld()
	end
	if tick == 8 then
		Scene.FindByName("Doomed"):Destroy()
		Scene.FindByName("Hidden"):SetActive(false)
	end
end
return Script.Define("Menu", M)
)"));
			REQUIRE(fixture.AddScript(watch, "Assets/Scripts/Watch.luau", R"(
local W = {}
function W:OnCreate()
	self.Fixed = 0
	self.Enters = 0
	self.Exits = 0
	self.PausedEnters = 0
	self.PausedExits = 0
end
function W:OnFixedUpdate() self.Fixed += 1 end
function W:OnTriggerEnter(other)
	self.Enters += 1
	if Time.IsWorldPaused() then self.PausedEnters += 1 end
end
function W:OnTriggerExit(other)
	self.Exits += 1
	if Time.IsWorldPaused() then self.PausedExits += 1 end
end
return Script.Define("Watch", W)
)"));
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			// The watched zone, with two balls resting in it from the first tick.
			Entity zone = Test::AddBoxBody(scene, "Zone", glm::vec3(0.0f), glm::vec3(5.0f), BodyType::Static);
			zone.Patch<BoxColliderComponent>([](BoxColliderComponent& collider)
			{
				collider.IsTrigger = true;
			});
			AttachScript(zone, watch);
			static_cast<void>(Test::AddSphereBody(scene, "Doomed", glm::vec3(-2.0f, 0.5f, 0.0f), 0.5f, BodyType::Dynamic));
			static_cast<void>(Test::AddSphereBody(scene, "Hidden", glm::vec3(2.0f, 0.5f, 0.0f), 0.5f, BodyType::Dynamic));
			// A zone that gains its behaviour at tick 3, the tick the visitor is moved into it: its enter is held until the
			// behaviour starts, at tick 4's start flush, the first tick of the pause.
			Entity late = Test::AddBoxBody(scene, "Late", glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(1.0f), BodyType::Static);
			late.Patch<BoxColliderComponent>([](BoxColliderComponent& collider)
			{
				collider.IsTrigger = true;
			});
			static_cast<void>(Test::AddSphereBody(scene, "Visitor", glm::vec3(20.0f, 0.5f, 30.0f), 0.5f, BodyType::Dynamic));
			AttachScript(scene.CreateEntity("Menu"), menu);
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(MakeScriptSpecification(fixture), scene);
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 12);

			REQUIRE(session.IsWorldPaused());
			CHECK(session.GetWorldTick() == 4);
			// The zone's behaviour held from tick 4 on, yet got both exits of tick 8's destroy flush.
			CHECK(EvaluateNumber(session, "return self.Fixed", "/Zone") == 4.0);
			CHECK(EvaluateNumber(session, "return self.Enters", "/Zone") == 2.0);
			CHECK(EvaluateNumber(session, "return self.PausedEnters", "/Zone") == 0.0);
			CHECK(EvaluateNumber(session, "return self.Exits", "/Zone") == 2.0);
			CHECK(EvaluateNumber(session, "return self.PausedExits", "/Zone") == 2.0);
			// The late zone's behaviour never updated, yet got its held enter when it started.
			CHECK(EvaluateNumber(session, "return self.Fixed", "/Late") == 0.0);
			CHECK(EvaluateNumber(session, "return self.Enters", "/Late") == 1.0);
			CHECK(EvaluateNumber(session, "return self.PausedEnters", "/Late") == 1.0);
			CHECK(session.GetScriptErrors().GetErrors().empty());
		}

		TEST_CASE("PlaySession: Time.PauseWorld refuses an unknown sounds choice, a host without a world and a read-only evaluation, and Script.Define a RunsWhileWorldPaused that is not a boolean")
		{
			Test::ScriptTestFixture fixture;
			// The class's opt-in is a boolean or nil: anything else fails its import.
			CHECK_FALSE(fixture.AddScript(AssetHandle(0x350004), "Assets/Scripts/Invalid.luau", R"(
return Script.Define("Invalid", { RunsWhileWorldPaused = "yes" })
)")
					.has_value());
			const AssetHandle menu(0x350005);
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Menu.luau", R"(
return Script.Define("Menu", { RunsWhileWorldPaused = true })
)"));
			AttachScript(fixture.GetScene().CreateEntity("Menu"), menu);
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(MakeScriptSpecification(fixture), fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			const UUID entity = Test::GetEntityId(session.GetScene(), "/Menu");
			Test::ExpectLog unknown(LogLevel::Error, "unknown WorldPauseSounds");
			Test::ExpectLog noWorld(LogLevel::Error, "no world to pause");
			Test::ExpectLog readOnlyRefusal(LogLevel::Error, "read-only");
			CHECK_FALSE(session.GetScripts()->Evaluate("Time.PauseWorld(\"Later\")", {}, entity).has_value());
			CHECK_FALSE(session.IsWorldPaused());
			REQUIRE(session.GetScripts()->Evaluate("Time.PauseWorld(\"Finish\")", {}, entity));
			CHECK(session.IsWorldPaused());
			CHECK(session.GetWorldPauseSounds() == WorldPauseSounds::Finish);

			// A host without a world (the fixture's, as the editor's edit evaluation) refuses it, and so does a read-only
			// evaluation, before any effect; both still read the clocks.
			REQUIRE(fixture.Start());
			CHECK_FALSE(fixture.Evaluate("Time.PauseWorld()").has_value());
			CHECK_FALSE(fixture.Evaluate("Time.ResumeWorld()").has_value());
			CHECK(fixture.Evaluate("return Time.IsWorldPaused()").has_value());
			Test::ScriptTestFixtureSpecification readOnly{};
			readOnly.ReadOnly = true;
			Test::ScriptTestFixture readOnlyFixture(readOnly);
			REQUIRE(readOnlyFixture.Start());
			CHECK_FALSE(readOnlyFixture.Evaluate("Time.PauseWorld()").has_value());
			CHECK(readOnlyFixture.Evaluate("return Time.GetSessionTick() + Time.GetTick()").has_value());
		}

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3G): the session's mix carries M56's group filters
		// and sends through a scene replacement (TakeMix, AdoptMix), and the session's end restores the mix recorded before it.
		TEST_CASE("PlaySession: the group filters and sends a script set hold through Scene.Load and the mix comes back at the session's end")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle menu(0x560001), next(0x560002);
			REQUIRE(fixture.AddScript(menu, "Assets/Scripts/Muffle.luau", R"(
local M = {}
function M:OnFixedUpdate()
	local tick = Time.GetSessionTick()
	if tick == 3 then
		Audio.SetGroupFilter("Sfx", { LowPass = 800 })
		Audio.SetGroupFilter("Ambience", { LowPass = 1200, HighPass = 60, Seconds = 0.5 })
		Audio.SetGroupSend("Music", 0.25)
	end
	if tick == 5 then Scene.Load(Assets.Load("Assets/Scenes/Next.scene")) end
end
return Script.Define("Muffle", M)
)"));
			Scene& scene = fixture.GetScene();
			scene.CreateEntity("Listener").AddComponent<AudioListenerComponent>();
			Result<Json> document = SceneSerializer::ToJson(scene);
			REQUIRE(document.has_value());
			auto data = CreateRef<SceneData>();
			data->Document = CreateRef<const Json>(std::move(*document));
			fixture.GetAssetManager().Publish(next, data, "Assets/Scenes/Next.scene");
			scene.DestroyEntity(scene.FindEntityByPath("/Listener"));
			AttachScript(scene.CreateEntity("Muffle"), menu);

			VirtualFileSystem vfs;
			Result<Scope<AudioEngine>> createdAudio = AudioEngine::Create(AudioEngineSpecification{ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(createdAudio.has_value(), createdAudio.error().ToString());
			AudioEngine& audio = **createdAudio;
			// The editor's mixer before the session.
			REQUIRE(audio.SetGroupFilter(AudioGroup::Ui, { .HighPass = 200.0f }, 0));
			REQUIRE(audio.SetGroupSend(AudioGroup::Sfx, 0.5f));
			const AudioMix before = audio.GetMix();
			PlaySessionSpecification specification = MakeScriptSpecification(fixture);
			specification.Audio = &audio;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, scene);
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			Scope<PlaySession> session = std::move(*started);
			session->SetExtractionEnabled(false);
			// The session starts from the default mix.
			CHECK(audio.GetMix() == MakeDefaultAudioMix());
			Test::RunTicks(*session, 8);
			REQUIRE(session->GetSceneGeneration() == 2);
			CHECK(audio.GetGroupFilter(AudioGroup::Sfx) == AudioFilterSettings{ .LowPass = 800.0f });
			CHECK(audio.GetGroupFilter(AudioGroup::Ambience) == AudioFilterSettings{ .LowPass = 1200.0f, .HighPass = 60.0f });
			CHECK(audio.GetGroupSend(AudioGroup::Music) == 0.25f);
			CHECK(audio.GetGroupFilter(AudioGroup::Ui) == AudioFilterSettings{});
			CHECK(session->GetScriptErrors().GetErrors().empty());
			session.reset();
			CHECK(audio.GetMix() == before);
		}
	}

}
