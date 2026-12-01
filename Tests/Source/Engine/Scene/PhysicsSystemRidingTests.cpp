#include "TestsPCH.h"

#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Physics/CharacterController.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Scene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SubSceneTestWorld.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>

// M55's ride in the play session (Docs/Decisions/0075-m55-riding-and-seating.md decision 3C; Architecture §9.6 "Riding the
// ground"): CharacterControllerComponent::RideGround switched in place, the ride before the character's write-back in
// PostStep, the air momentum in the state hash, and a rider's ground going away.

namespace Engine {

	namespace {

		constexpr float TickSeconds = 1.0f / 60.0f;

		// Runs `action` in every FixedUpdate phase, as a script's OnFixedUpdate.
		class FixedActions final : public IPlaySessionObserver
		{
		public:
			explicit FixedActions(std::function<void(PlaySession&, uint64_t)> action)
				: m_Action(std::move(action))
			{
			}

			void OnPhase(PlaySession& session, PlaySessionPhase phase, uint64_t tick) override
			{
				if (phase == PlaySessionPhase::FixedUpdate)
					m_Action(session, tick);
			}
		private:
			std::function<void(PlaySession&, uint64_t)> m_Action;
		};

		// The pose at which a deck that starts at (0, -0.5, 0) and sails along `velocity`, turning about up at `turn` rad/s,
		// is at the end of tick `tick` (its MoveKinematic target in that tick).
		std::pair<glm::vec3, glm::quat> GetDeckCourse(uint64_t tick, const glm::vec3& velocity, float turn)
		{
			const float time = static_cast<float>(tick + 1) * TickSeconds;
			return { glm::vec3(0.0f, -0.5f, 0.0f) + velocity * time, glm::angleAxis(turn * time, glm::vec3(0.0f, 1.0f, 0.0f)) };
		}

		// Moves the Kinematic deck at `path` along its course (GetDeckCourse) in each fixed update, as a script's
		// RigidBody:MoveKinematic.
		void MoveDeck(PlaySession& session, std::string_view path, uint64_t tick, const glm::vec3& velocity, float turn)
		{
			const UUID deck = Test::GetEntityId(session.GetScene(), path);
			REQUIRE(deck.IsValid());
			const auto [position, rotation] = GetDeckCourse(tick, velocity, turn);
			REQUIRE(session.GetPhysics().MoveKinematic(deck, position, rotation).has_value());
		}

		// "/Deck" (unless `deck` is false): a Kinematic box 40 m square with its top at y 0; "/Player" a character standing on
		// it at (2, 0.05, 1), its RideGround as given; a Static floor 3 m below.
		void BuildDeckScene(Scene& scene, bool ride, bool deck = true)
		{
			Entity floor = Test::AddGround(scene, "Floor");
			floor.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, -3.0f, 0.0f);
			});
			if (deck)
				static_cast<void>(Test::AddBoxBody(scene, "Deck", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 0.5f, 20.0f), BodyType::Kinematic));
			Entity player = scene.CreateEntity("Player");
			player.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(2.0f, 0.05f, 1.0f);
			});
			player.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{ .RideGround = ride });
		}

		Scope<PlaySession> StartRidingSession(Test::SceneTestFixture& fixture, IPlaySessionObserver* observer, Test::RecordingPhysicsListener* listener = nullptr)
		{
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture);
			specification.Observer = observer;
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			if (listener != nullptr)
				(*session)->GetPhysics().SetEventListener(listener);
			return std::move(*session);
		}

		PhysicsCharacterState GetPlayerState(PlaySession& session)
		{
			const Result<PhysicsCharacterState> state = session.GetPhysics().GetCharacterState(Test::GetEntityId(session.GetScene(), "/Player"));
			REQUIRE_MESSAGE(state.has_value(), state.error().ToString());
			return *state;
		}

		// The character's base and rotation as the physics holds them (PhysicsSystem::GetBodyInfo).
		PhysicsPose GetPlayerPose(PlaySession& session)
		{
			const std::optional<PhysicsBodyReport> report = session.GetPhysics().GetBodyInfo(Test::GetEntityId(session.GetScene(), "/Player"));
			REQUIRE(report.has_value());
			return report->Pose;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("PhysicsSystem: RideGround switches in place and the ride moves the character before its write-back")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			BuildDeckScene(scene, false);
			// A trigger around the deck's whole course: the character's inner body stays in it, so a character created again
			// (a new inner body) would leave and enter it again.
			Entity zone = Test::AddBoxBody(scene, "Zone", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(30.0f, 3.0f, 30.0f), std::nullopt);
			zone.Patch<BoxColliderComponent>([](BoxColliderComponent& collider)
			{
				collider.IsTrigger = true;
			});
			const glm::vec3 velocity(3.0f, 0.0f, 0.0f);
			constexpr float Turn = 0.5f;
			FixedActions mover([&velocity](PlaySession& session, uint64_t tick)
			{
				if (tick >= 30)
					MoveDeck(session, "/Deck", tick - 30, velocity, Turn);
			});
			Test::RecordingPhysicsListener listener;
			Scope<PlaySession> session = StartRidingSession(fixture, &mover, &listener);
			const UUID player = Test::GetEntityId(session->GetScene(), "/Player");
			const auto zoneEvents = [&listener, &zone, player](PhysicsEventType type)
			{
				return std::ranges::count(listener.Find(zone.GetUUID(), type), player, &PhysicsEvent::Other);
			};

			// Without RideGround the moving deck does not carry the character (it keeps only the deck's vertical velocity).
			Test::RunTicks(*session, 60);
			REQUIRE(zoneEvents(PhysicsEventType::TriggerEnter) == 1);
			const glm::vec3 standing = GetPlayerPose(*session).Position;
			CHECK(std::abs(standing.x - 2.0f) < 0.01f);
			CHECK_FALSE(GetPlayerState(*session).RideBody.IsValid());

			session->GetScene().FindEntityByPath("/Player").Patch<CharacterControllerComponent>([](CharacterControllerComponent& controller)
			{
				controller.RideGround = true;
			});
			const UUID deck = Test::GetEntityId(session->GetScene(), "/Deck");
			const auto deckPose = [&session, deck]()
			{
				const std::optional<PhysicsBodyReport> report = session->GetPhysics().GetBodyInfo(deck);
				REQUIRE(report.has_value());
				return report->Pose;
			};
			const PhysicsPose deckStart = deckPose();
			const PhysicsPose playerStart = GetPlayerPose(*session);
			const glm::vec3 placeStart = glm::inverse(deckStart.Rotation) * (playerStart.Position - deckStart.Position);
			const glm::quat facingStart = glm::inverse(deckStart.Rotation) * playerStart.Rotation;
			for (int tick = 0; tick < 60; ++tick)
			{
				session->Tick();
				const PhysicsCharacterState state = GetPlayerState(*session);
				// Grounded from the first tick after the switch (the character was not created again) and riding the deck.
				CHECK(state.IsGrounded);
				CHECK(state.RideBody == deck);
				const PhysicsPose deckNow = deckPose();
				const PhysicsPose pose = GetPlayerPose(*session);
				CHECK(glm::length(glm::inverse(deckNow.Rotation) * (pose.Position - deckNow.Position) - placeStart) < 1.0e-3f);
				CHECK(std::abs(glm::dot(glm::inverse(deckNow.Rotation) * pose.Rotation, facingStart)) > 0.99999f);
				// The write-back came after the ride: the entity shows the ridden pose.
				const TransformComponent& transform = session->GetScene().FindEntityByPath("/Player").GetComponent<TransformComponent>();
				CHECK(transform.Translation == pose.Position);
				CHECK(transform.Rotation == pose.Rotation);
			}
			CHECK(GetPlayerPose(*session).Position.x - standing.x > 2.0f);
			CHECK(zoneEvents(PhysicsEventType::TriggerEnter) == 1);
			CHECK(zoneEvents(PhysicsEventType::TriggerExit) == 0);
		}

		// The momentum is hashed: two runs reach one pose and velocity, but one with the momentum of its take-off and the other
		// with none (a free move asked for exactly the velocity the momentum gave the first, and ended it).
		TEST_CASE("PhysicsSystem: a riding character's air momentum is in the state hash")
		{
			struct Run
			{
				uint64_t Hash = 0;
				PhysicsPose Pose{};
				glm::vec3 Velocity = glm::vec3(0.0f);
				glm::vec3 AirMomentum = glm::vec3(0.0f);
			};
			const glm::vec3 velocity(3.0f, 0.0f, 1.5f);
			const auto run = [&velocity](bool freeMove)
			{
				Test::SceneTestFixture fixture;
				BuildDeckScene(fixture.GetScene(), true);
				FixedActions actions([&velocity, freeMove](PlaySession& session, uint64_t tick)
				{
					MoveDeck(session, "/Deck", tick, velocity, 0.0f);
					const UUID player = Test::GetEntityId(session.GetScene(), "/Player");
					if (tick == 60)
						REQUIRE(session.GetPhysics().MoveCharacter(player, glm::vec3(0.0f, 5.0f, 0.0f)).has_value());
					if (tick == 61 && freeMove)
					{
						// The velocity a Move in the air would step with: the vertical one plus a step of gravity, and the
						// momentum across.
						const PhysicsCharacterState state = GetPlayerState(session);
						const glm::vec3 asked(state.AirMomentum.x, state.Velocity.y + -9.81f * TickSeconds, state.AirMomentum.z);
						REQUIRE(session.GetPhysics().MoveCharacter(player, asked, CharacterMoveMode::Free).has_value());
					}
				});
				Scope<PlaySession> session = StartRidingSession(fixture, &actions);
				Test::RunTicks(*session, 62);
				const PhysicsCharacterState state = GetPlayerState(*session);
				return Run{ .Hash = session->ComputeStateHash(), .Pose = GetPlayerPose(*session), .Velocity = state.Velocity, .AirMomentum = state.AirMomentum };
			};
			const Run moved = run(false);
			const Run free = run(true);
			REQUIRE(moved.AirMomentum.x == doctest::Approx(3.0f).epsilon(1.0e-3));
			REQUIRE(moved.AirMomentum.z == doctest::Approx(1.5f).epsilon(1.0e-3));
			CHECK(free.AirMomentum == glm::vec3(0.0f));
			CHECK(free.Pose.Position == moved.Pose.Position);
			CHECK(free.Pose.Rotation == moved.Pose.Rotation);
			CHECK(free.Velocity == moved.Velocity);
			CHECK(free.Hash != moved.Hash);
		}

		TEST_CASE("PhysicsSystem: a rider's ground destroyed, or unloaded with its island, ends the ride without moving the rider")
		{
			const glm::vec3 velocity(2.0f, 0.0f, 0.0f);
			SUBCASE("destroyed")
			{
				Test::SceneTestFixture fixture;
				BuildDeckScene(fixture.GetScene(), true);
				FixedActions actions([&velocity](PlaySession& session, uint64_t tick)
				{
					if (tick < 60)
						MoveDeck(session, "/Deck", tick, velocity, 0.0f);
					else if (tick == 60)
						session.GetScene().DestroyEntity(session.GetScene().FindEntityByPath("/Deck"));
				});
				Scope<PlaySession> session = StartRidingSession(fixture, &actions);
				Test::RunTicks(*session, 60);
				REQUIRE(GetPlayerState(*session).RideBody.IsValid());
				const glm::vec3 riding = GetPlayerPose(*session).Position;
				// Carried at 2 m/s for a second, but the ticks it spent landing.
				CHECK(riding.x - 2.0f > 1.7f);
				Test::RunTicks(*session, 1);
				// The deck is gone at the tick's end: the character names no ride, and no later step carries it.
				CHECK_FALSE(GetPlayerState(*session).RideBody.IsValid());
				const glm::vec3 last = GetPlayerPose(*session).Position;
				CHECK(std::abs(last.x - riding.x) < 2.0f * TickSeconds + 1.0e-3f);
				for (int tick = 0; tick < 30; ++tick)
				{
					session->Tick();
					const glm::vec3 now = GetPlayerPose(*session).Position;
					CHECK(std::abs(now.x - last.x) < 1.0e-4f);
					CHECK(std::abs(now.z - last.z) < 1.0e-4f);
					CHECK_FALSE(GetPlayerState(*session).RideBody.IsValid());
				}
				// It fell to the floor below.
				CHECK(GetPlayerPose(*session).Position.y < -1.0f);
			}
			SUBCASE("unloaded with its island")
			{
				Test::SubSceneSessionWorld world;
				world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Raft.scene", [](Scene& island)
				{
					static_cast<void>(Test::AddBoxBody(island, "Raft", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 0.5f, 20.0f), BodyType::Kinematic));
				});
				world.AddAnchor("Island", Test::SubSceneIsland, SubSceneComponent{ .LoadOnStart = true }, false);
				BuildDeckScene(world.Fixture.GetScene(), true, false);
				bool sailing = true;
				FixedActions actions([&velocity, &sailing](PlaySession& session, uint64_t tick)
				{
					if (sailing)
						MoveDeck(session, "/Island/Raft", tick, velocity, 0.0f);
				});
				PlaySessionSpecification specification = world.MakeSpecification();
				specification.Observer = &actions;
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				PlaySession& session = **started;
				session.SetExtractionEnabled(false);
				Test::RunTicks(session, 60);
				const UUID raft = Test::GetEntityId(session.GetScene(), "/Island/Raft");
				REQUIRE(GetPlayerState(session).RideBody == raft);
				const glm::vec3 riding = GetPlayerPose(session).Position;
				// Carried at 2 m/s for a second, but the ticks it spent landing.
				CHECK(riding.x - 2.0f > 1.7f);

				sailing = false;
				Test::EvaluateInSubSceneSession(session, R"(Scene.FindByPath("/Island").SubScene:Unload())");
				Test::RunTicks(session, 1);
				REQUIRE(Test::GetSessionSubScene(session, "/Island").State == SubSceneState::Unloaded);
				CHECK_FALSE(session.GetScene().FindEntityByID(raft).IsValid());
				// The world's character stays, where the raft's last step left it.
				CHECK_FALSE(GetPlayerState(session).RideBody.IsValid());
				const glm::vec3 last = GetPlayerPose(session).Position;
				CHECK(std::abs(last.x - riding.x) < 2.0f * TickSeconds + 1.0e-3f);
				for (int tick = 0; tick < 30; ++tick)
				{
					session.Tick();
					const glm::vec3 now = GetPlayerPose(session).Position;
					CHECK(std::abs(now.x - last.x) < 1.0e-4f);
					CHECK(std::abs(now.z - last.z) < 1.0e-4f);
				}
				CHECK(GetPlayerPose(session).Position.y < -1.0f);
			}
		}
	}

}
