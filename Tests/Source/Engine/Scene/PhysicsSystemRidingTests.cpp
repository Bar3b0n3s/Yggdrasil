#include "TestsPCH.h"

#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Physics/CharacterController.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/BuoyancyComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/WaterValidation.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SubSceneTestWorld.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// M55's ride in the play session (Docs/Decisions/0075-m55-riding-and-seating.md decisions 3C to 3E; Architecture §9.6
// "Riding the ground"): CharacterControllerComponent::RideGround switched in place, the ride before the character's
// write-back in PostStep, the air momentum in the state hash, a rider's ground going away, a body the water holds no longer
// once its Buoyancy goes, and OverlapCapsule.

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

		// W55.2 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3E): a 60 kg raft afloat on a still sea, lighter than
		// the character but able to float it, its translation locked but for its height (so a push cannot move it) and a
		// shelf under it at its draft (so it stays where it floats without buoyancy). With its Buoyancy the character walks
		// from the beach up onto it. Once item 4c stops applying it before the character reaches it, it clears its capacity
		// and the raft is loose debris, a wall the character stops against: its Buoyancy removed as the scene's only one (the
		// scene without any), removed beside a floating barrel's (the end of item 4c's loop), or skipped as invalid when its
		// Water names an entity without a Water (the W55.2 review's finding 1: that skip had moved the raft's last entry out of
		// the map the clearing read).
		TEST_CASE("PhysicsSystem: a body whose Buoyancy is removed is no longer held by the water")
		{
			enum class Change : uint8_t
			{
				Kept,
				RemovedAlone,
				RemovedBesideAnother,
				Invalid
			};
			for (const Change change : { Change::Kept, Change::RemovedAlone, Change::RemovedBesideAnother, Change::Invalid })
			{
				CAPTURE(static_cast<int>(change));
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				scene.CreateEntity("Sea").AddComponent<WaterComponent>(WaterComponent{});
				static_cast<void>(Test::AddBoxBody(scene, "Beach", glm::vec3(-5.0f, -0.8f, 0.0f), glm::vec3(5.0f, 1.0f, 10.0f), BodyType::Static));
				static_cast<void>(Test::AddBoxBody(scene, "Shelf", glm::vec3(1.05f, -0.51f, 0.0f), glm::vec3(1.0f, 0.5f, 1.5f), BodyType::Static));
				Entity raft = Test::AddBoxBody(scene, "Raft", glm::vec3(1.05f, 0.14f, 0.0f), glm::vec3(1.0f, 0.15f, 1.5f), BodyType::Dynamic);
				Test::PatchRigidBody(raft, [](RigidBodyComponent& body)
				{
					body.Mass = 60.0f;
					body.LockTranslation = glm::bvec3(true, false, true);
					body.LockRotation = glm::bvec3(true);
				});
				raft.AddComponent<BuoyancyComponent>();
				if (change != Change::RemovedAlone)
				{
					// A 5 kg barrel afloat beyond the raft's far side, out of the walker's way.
					Entity barrel = Test::AddBoxBody(scene, "Barrel", glm::vec3(3.5f, 0.17f, 3.0f), glm::vec3(0.2f), BodyType::Dynamic);
					Test::PatchRigidBody(barrel, [](RigidBodyComponent& body)
					{
						body.Mass = 5.0f;
					});
					barrel.AddComponent<BuoyancyComponent>();
				}
				Entity player = scene.CreateEntity("Player");
				player.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(-1.5f, 0.25f, 0.0f);
				});
				player.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{ .RideGround = true });
				FixedActions walker([change](PlaySession& session, uint64_t tick)
				{
					Scene& play = session.GetScene();
					if (tick == 30 && (change == Change::RemovedAlone || change == Change::RemovedBesideAnother))
						play.FindEntityByPath("/Raft").RemoveComponent<BuoyancyComponent>();
					if (tick == 30 && change == Change::Invalid)
					{
						const UUID beach = Test::GetEntityId(play, "/Beach");
						play.FindEntityByPath("/Raft").Patch<BuoyancyComponent>([beach](BuoyancyComponent& buoyancy)
						{
							buoyancy.Water = beach;
						});
					}
					if (tick >= 60)
						REQUIRE(session.GetPhysics().MoveCharacter(Test::GetEntityId(play, "/Player"), glm::vec3(2.0f, 0.0f, 0.0f)).has_value());
				});
				Scope<PlaySession> session = StartRidingSession(fixture, &walker);
				const UUID raftId = Test::GetEntityId(session->GetScene(), "/Raft");
				bool stoodOn = false;
				for (int tick = 0; tick < 150; ++tick)
				{
					session->Tick();
					stoodOn = stoodOn || GetPlayerState(*session).GroundCollider == raftId;
				}
				const bool held = change == Change::Kept;
				CHECK(stoodOn == held);
				CHECK((GetPlayerPose(*session).Position.x > 0.5f) == held);
				if (change == Change::Invalid)
				{
					CHECK(std::ranges::count_if(session->GetPhysics().GetDiagnostics(), [raftId](const PhysicsDiagnostic& diagnostic)
					{
						return diagnostic.Entity == raftId && diagnostic.Code == PhysicsBuoyancyInvalidCode;
					}) == 1);
				}
			}
		}

		// W55.2 (decision 3D): a CharacterController's capsule (base, total height, radius) along the rotation's up axis.
		TEST_CASE("PhysicsSystem: OverlapCapsule reports the colliders a capsule standing on its base overlaps, sorted by UUID, within a layer mask")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			Entity near = Test::AddBoxBody(scene, "Near", glm::vec3(2.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Static);
			Entity far = Test::AddBoxBody(scene, "Far", glm::vec3(3.5f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(2.0f, 2.5f, 0.0f), glm::vec3(0.5f), std::nullopt);
			door.Patch<BoxColliderComponent>([](BoxColliderComponent& collider)
			{
				collider.IsTrigger = true;
			});
			Scope<PlaySession> session = StartRidingSession(fixture, nullptr);
			const PhysicsSystem& physics = session->GetPhysics();
			const glm::quat identity(1.0f, 0.0f, 0.0f, 0.0f);
			const auto entities = [](const Result<std::vector<PhysicsOverlapHit>>& hits)
			{
				REQUIRE_MESSAGE(hits.has_value(), (hits ? "" : hits.error().ToString()));
				std::vector<UUID> found;
				for (const PhysicsOverlapHit& hit : *hits)
				{
					CHECK(hit.Body == hit.Entity);
					found.push_back(hit.Entity);
				}
				CHECK(std::is_sorted(found.begin(), found.end()));
				return found;
			};
			// Standing 1 cm above the ground at Near: Near alone (the ground below the capsule's base is not met).
			CHECK(entities(physics.OverlapCapsule(glm::vec3(2.0f, 0.01f, 0.0f), 1.8f, 0.3f, identity)) == std::vector<UUID>{ near.GetUUID() });
			// Between the two crates, its head in the door's trigger: every query sees sensors.
			std::vector<UUID> both{ near.GetUUID(), far.GetUUID(), door.GetUUID() };
			std::sort(both.begin(), both.end());
			CHECK(entities(physics.OverlapCapsule(glm::vec3(2.75f, 0.01f, 0.0f), 2.2f, 0.3f, identity)) == both);
			// Standing beside Far it meets nothing; laid along -X (turned a quarter about Z) from the same base, Far.
			CHECK(entities(physics.OverlapCapsule(glm::vec3(5.0f, 0.6f, 0.0f), 1.8f, 0.3f, identity)).empty());
			const glm::quat lying = glm::angleAxis(0.5f * std::numbers::pi_v<float>, glm::vec3(0.0f, 0.0f, 1.0f));
			CHECK(entities(physics.OverlapCapsule(glm::vec3(5.0f, 0.6f, 0.0f), 1.8f, 0.3f, lying)) == std::vector<UUID>{ far.GetUUID() });
			// The layer mask: none of the session's layers, nothing.
			CHECK(entities(physics.OverlapCapsule(glm::vec3(2.75f, 0.01f, 0.0f), 2.2f, 0.3f, identity, 0)).empty());
		}

		TEST_CASE("PhysicsSystem: OverlapCapsule refuses a capsule without a cylinder and non-finite or out-of-range input")
		{
			Test::SceneTestFixture fixture;
			static_cast<void>(Test::AddGround(fixture.GetScene()));
			Scope<PlaySession> session = StartRidingSession(fixture, nullptr);
			const PhysicsSystem& physics = session->GetPhysics();
			const glm::quat identity(1.0f, 0.0f, 0.0f, 0.0f);
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const float largest = PhysicsShape::MaxColliderSize / 2.0f;
			const auto refused = [](const Result<std::vector<PhysicsOverlapHit>>& hits)
			{
				return !hits.has_value() && hits.error().GetCode() == ErrorCode::InvalidArgument;
			};
			// No cylinder: the height at most twice the radius.
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 0.6f, 0.3f, identity)));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 0.5f, 0.3f, identity)));
			CHECK(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 0.61f, 0.3f, identity).has_value());
			// Not finite.
			CHECK(refused(physics.OverlapCapsule(glm::vec3(nan, 1.0f, 0.0f), 1.8f, 0.3f, identity)));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), nan, 0.3f, identity)));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 1.8f, nan, identity)));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 1.8f, 0.3f, glm::quat(nan, 0.0f, 0.0f, 0.0f))));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 1.8f, 0.3f, glm::quat(0.0f, 0.0f, 0.0f, 0.0f))));
			// Out of range: a radius or half height beyond a collider's, a base or centre beyond MaxPhysicsCoordinate.
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 1.8f, PhysicsShape::MinColliderSize / 4.0f, identity)));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 4.0f * largest, 0.3f, identity)));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, 1.0f, 0.0f), 3.0f * largest, 1.01f * largest, identity)));
			CHECK(refused(physics.OverlapCapsule(glm::vec3(1.0e30f, 1.0f, 0.0f), 1.8f, 0.3f, identity)));
			// A base in range whose capsule's centre is not.
			CHECK(refused(physics.OverlapCapsule(glm::vec3(0.0f, MaxPhysicsCoordinate, 0.0f), 2.0f * largest, 0.3f, identity)));
			CHECK(physics.OverlapCapsule(glm::vec3(0.0f, MaxPhysicsCoordinate - 2.0f * largest, 0.0f), 2.0f * largest, 0.3f, identity).has_value());
		}
	}

}
