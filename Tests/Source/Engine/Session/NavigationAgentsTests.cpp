#include "TestsPCH.h"
#include "Engine/Session/NavigationAgents.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Navigation/NavigationCrowd.h"
#include "Engine/Physics/CharacterController.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/NavigationTestScene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The NavigationAgents phase (Session/NavigationAgents.h; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3C): its place
// in the step order, the three moves, the seated agent and the live guard, in play sessions over a hand-made floor mesh
// (Support/NavigationTestScene.h's gridded square: one tile of 64 m from the origin along +X and +Z, at y = 0).

namespace Engine {

	namespace {

		constexpr float TickSeconds = 1.0f / 60.0f;
		const AssetHandle FloorMesh(0x6200f100);

		class PhaseRecorder final : public IPlaySessionObserver
		{
		public:
			void OnPhase(PlaySession& session, PlaySessionPhase phase, uint64_t /*tick*/) override
			{
				Phases.push_back(phase);
				if (phase == PlaySessionPhase::NavigationAgents)
					VisitsAtStart = session.GetScene().GetEntitiesVisited();
				else if (phase == PlaySessionPhase::PreStepTransformUpdate)
					PhaseVisits += session.GetScene().GetEntitiesVisited() - VisitsAtStart;
			}

			std::vector<PlaySessionPhase> Phases;
			uint64_t VisitsAtStart = 0;
			uint64_t PhaseVisits = 0;
		};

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

		size_t FindPhase(const std::vector<PlaySessionPhase>& phases, PlaySessionPhase phase)
		{
			return static_cast<size_t>(std::distance(phases.begin(), std::find(phases.begin(), phases.end(), phase)));
		}

		// The floor's navigation: the gridded square published as FloorMesh, under a Navigation component of its agent type
		// "Grid".
		void AddFloorNavigation(Scene& scene, Test::InMemoryAssetManager& assets)
		{
			assets.Publish(FloorMesh, CreateRef<NavMeshData>(Test::MakeGriddedTestMesh(0, 0, 1, false)), "Assets/Navigation/Floor.navmesh");
			NavigationComponent navigation;
			navigation.AgentTypes = { NavAgentType{ .Name = "Grid" } };
			navigation.NavMesh.SetHandle(FloorMesh);
			scene.CreateEntity("Navigation").AddComponent<NavigationComponent>(navigation);
		}

		Entity AddAgent(Scene& scene, std::string_view name, const glm::vec3& position, NavAgentComponent agent)
		{
			Entity entity = scene.CreateEntity(name);
			entity.Patch<TransformComponent>([&position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			entity.AddComponent<NavAgentComponent>(std::move(agent));
			return entity;
		}

		Scope<PlaySession> StartSession(Test::SceneTestFixture& fixture, Test::InMemoryAssetManager* assets, IPlaySessionObserver* observer = nullptr,
			PlayMode mode = PlayMode::Play)
		{
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture, 42, mode);
			specification.Assets = assets;
			specification.Observer = observer;
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			return std::move(*session);
		}

		const NavAgentComponent& GetAgent(PlaySession& session, std::string_view path)
		{
			const Entity entity = session.GetScene().FindEntityByPath(path);
			REQUIRE(entity.IsValid());
			return entity.GetComponent<NavAgentComponent>();
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("PlaySession: NavigationAgents runs after AnimationSystem and before the transform update, in Simulate too, and not while the world is paused")
		{
			CHECK(PlaySessionPhaseToString(PlaySessionPhase::NavigationAgents) == "NavigationAgents");
			for (const PlayMode mode : { PlayMode::Play, PlayMode::Simulate })
			{
				CAPTURE(static_cast<int>(mode));
				Test::SceneTestFixture fixture;
				PhaseRecorder recorder;
				Scope<PlaySession> session = StartSession(fixture, nullptr, &recorder, mode);
				session->FixedStep();
				const size_t navigation = FindPhase(recorder.Phases, PlaySessionPhase::NavigationAgents);
				REQUIRE(navigation < recorder.Phases.size());
				CHECK(FindPhase(recorder.Phases, PlaySessionPhase::AnimationSystem) + 1 == navigation);
				CHECK(navigation + 1 == FindPhase(recorder.Phases, PlaySessionPhase::PreStepTransformUpdate));

				REQUIRE(session->RequestWorldPause(true));
				recorder.Phases.clear();
				session->FixedStep();
				CHECK(FindPhase(recorder.Phases, PlaySessionPhase::NavigationAgents) == recorder.Phases.size());
				CHECK(FindPhase(recorder.Phases, PlaySessionPhase::PreStepTransformUpdate) < recorder.Phases.size());
			}
		}

		TEST_CASE("NavigationAgents: an Engine agent moves along the mesh at its avoidance velocity and writes its Velocity")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			AddFloorNavigation(fixture.GetScene(), assets);
			static_cast<void>(AddAgent(fixture.GetScene(), "Walker", glm::vec3(10.0f, 0.3f, 10.0f),
				NavAgentComponent{ .Radius = 0.4f, .MaxSpeed = 3.0f, .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(2.0f, 0.0f, 0.0f) }));
			// Head-on toward a second walker on the same line, a little to the side, beyond the first's reach at the start (3 m/s
			// over 2 s plus both radii).
			static_cast<void>(AddAgent(fixture.GetScene(), "Oncoming", glm::vec3(20.0f, 0.0f, 10.05f),
				NavAgentComponent{ .Radius = 0.4f, .MaxSpeed = 3.0f, .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(-2.0f, 0.0f, 0.0f) }));
			// Into the floor's +X wall, at a slant.
			static_cast<void>(AddAgent(fixture.GetScene(), "Wall", glm::vec3(63.0f, 0.0f, 30.0f),
				NavAgentComponent{ .Radius = 0.4f, .MaxSpeed = 3.0f, .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(2.0f, 0.0f, 1.0f) }));
			Scope<PlaySession> session = StartSession(fixture, &assets);
			REQUIRE(session->GetNavigation() != nullptr);

			// The first tick: on the surface (y 0, not the 0.3 it started at), moved by the step's velocity.
			session->Tick();
			glm::vec3 walker = Test::GetWorldPosition(*session, "/Walker");
			CHECK(walker.y == doctest::Approx(0.0f));
			CHECK(GetAgent(*session, "/Walker").Velocity.x == doctest::Approx(2.0f).epsilon(0.01));
			CHECK(walker.x == doctest::Approx(10.0f + 2.0f * TickSeconds).epsilon(1.0e-4));
			float smallest = 1.0e9f;
			bool avoided = false;
			for (int tick = 0; tick < 360; ++tick)
			{
				const glm::vec3 before = Test::GetWorldPosition(*session, "/Walker");
				session->Tick();
				walker = Test::GetWorldPosition(*session, "/Walker");
				const glm::vec3 velocity = GetAgent(*session, "/Walker").Velocity;
				// Velocity is the move over the step, horizontal.
				CHECK(velocity.y == 0.0f);
				CHECK(std::abs(velocity.x - (walker.x - before.x) / TickSeconds) < 1.0e-2f);
				CHECK(std::abs(velocity.z - (walker.z - before.z) / TickSeconds) < 1.0e-2f);
				avoided = avoided || std::abs(velocity.z) > 0.05f;
				const glm::vec3 oncoming = Test::GetWorldPosition(*session, "/Oncoming");
				smallest = std::min(smallest, glm::length(glm::vec2(walker.x - oncoming.x, walker.z - oncoming.z)) - 0.8f);
			}
			CHECK(avoided);
			CHECK(smallest >= -1.0e-3f);
			CHECK(walker.x > 20.0f);
			// The wall stopped the slanted walker at the floor's edge, and it slid along it.
			const glm::vec3 wall = Test::GetWorldPosition(*session, "/Wall");
			CHECK(wall.x <= 64.0f);
			CHECK(wall.x > 63.9f);
			CHECK(wall.z > 32.0f);
			CHECK(std::abs(GetAgent(*session, "/Wall").Velocity.x) < 1.0e-3f);
		}

		TEST_CASE("NavigationAgents: a Character agent's velocity reaches its CharacterController's update, and a deck it stands on still carries it")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity floor = Test::AddGround(scene, "Floor");
			floor.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, -3.0f, 0.0f);
			});
			static_cast<void>(Test::AddBoxBody(scene, "Deck", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 0.5f, 20.0f), BodyType::Kinematic));
			Entity goat = AddAgent(scene, "Goat", glm::vec3(0.0f, 0.05f, 0.0f),
				NavAgentComponent{ .MaxSpeed = 3.0f, .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(1.5f, 0.0f, 0.0f), .Move = NavAgentMove::Character });
			goat.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{ .RideGround = true });
			// The deck sails +Z at 1 m/s.
			FixedActions sail([](PlaySession& session, uint64_t tick)
			{
				const UUID deck = Test::GetEntityId(session.GetScene(), "/Deck");
				const float time = static_cast<float>(tick + 1) * TickSeconds;
				REQUIRE(session.GetPhysics().MoveKinematic(deck, glm::vec3(0.0f, -0.5f, time), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)).has_value());
			});
			Scope<PlaySession> session = StartSession(fixture, nullptr, &sail);
			const UUID id = Test::GetEntityId(session->GetScene(), "/Goat");
			Test::RunTicks(*session, 30);
			const glm::vec3 start = Test::GetWorldPosition(*session, "/Goat");
			Test::RunTicks(*session, 60);
			const glm::vec3 end = Test::GetWorldPosition(*session, "/Goat");
			// It walked its velocity along X, and the deck carried it along Z.
			CHECK(end.x - start.x == doctest::Approx(1.5f).epsilon(0.05));
			CHECK(end.z - start.z == doctest::Approx(1.0f).epsilon(0.05));
			// Its Velocity is its walk, and the character's update took it.
			const NavAgentComponent& agent = GetAgent(*session, "/Goat");
			CHECK(agent.Velocity.x == doctest::Approx(1.5f).epsilon(0.01));
			CHECK(std::abs(agent.Velocity.z) < 1.0e-3f);
			const Result<PhysicsCharacterState> state = session->GetPhysics().GetCharacterState(id);
			REQUIRE(state.has_value());
			CHECK(state->IsGrounded);
			CHECK(state->Velocity.x == doctest::Approx(1.5f).epsilon(0.01));
			CHECK(state->RideBody == Test::GetEntityId(session->GetScene(), "/Deck"));
		}

		TEST_CASE("NavigationAgents: a Report agent writes its Velocity and never moves")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			AddFloorNavigation(fixture.GetScene(), assets);
			static_cast<void>(AddAgent(fixture.GetScene(), "Heron", glm::vec3(20.0f, 0.5f, 20.0f),
				NavAgentComponent{ .MaxSpeed = 2.0f, .MaxAcceleration = 4.0f, .DesiredVelocity = glm::vec3(0.0f, 0.0f, 3.0f), .Move = NavAgentMove::Report }));
			Scope<PlaySession> session = StartSession(fixture, &assets);
			float previous = 0.0f;
			for (int tick = 0; tick < 60; ++tick)
			{
				session->Tick();
				const NavAgentComponent& agent = GetAgent(*session, "/Heron");
				// It speeds up at MaxAcceleration toward MaxSpeed, and nothing moves it.
				CHECK(agent.Velocity.z >= previous);
				CHECK(agent.Velocity.z <= 2.0f + 1.0e-5f);
				previous = agent.Velocity.z;
				CHECK(Test::GetWorldPosition(*session, "/Heron") == glm::vec3(20.0f, 0.5f, 20.0f));
			}
			CHECK(previous == doctest::Approx(2.0f));
			CHECK(GetAgent(*session, "/Heron").Velocity.x == 0.0f);
		}

		TEST_CASE("NavigationAgents: a Character agent whose CharacterController the seating recipe removed sits out")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			AddFloorNavigation(fixture.GetScene(), assets);
			// Seated: a Character agent left without its CharacterController, its last Velocity still stored.
			static_cast<void>(AddAgent(fixture.GetScene(), "Seated", glm::vec3(20.0f, 1.0f, 20.0f),
				NavAgentComponent{ .Velocity = glm::vec3(1.0f, 0.0f, 0.0f), .Move = NavAgentMove::Character }));
			// A walker through the seated one's place: no neighbour there, so it never turns.
			static_cast<void>(AddAgent(fixture.GetScene(), "Walker", glm::vec3(16.0f, 0.0f, 20.0f),
				NavAgentComponent{ .MaxSpeed = 3.0f, .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(2.0f, 0.0f, 0.0f) }));
			Scope<PlaySession> session = StartSession(fixture, &assets);
			for (int tick = 0; tick < 240; ++tick)
			{
				session->Tick();
				const NavAgentComponent& walker = GetAgent(*session, "/Walker");
				CHECK(walker.Velocity.x == doctest::Approx(2.0f).epsilon(1.0e-3));
				CHECK(walker.Velocity.z == 0.0f);
				CHECK(GetAgent(*session, "/Seated").Velocity == glm::vec3(0.0f));
				CHECK(Test::GetWorldPosition(*session, "/Seated") == glm::vec3(20.0f, 1.0f, 20.0f));
			}
			CHECK(Test::GetWorldPosition(*session, "/Walker").x > 23.0f);
		}

		// The live guard: a scene without a NavAgent (here with a NavObstacle and a Navigation) visits no entity in the phase,
		// and the scene of "PlaySession: a scene without the animation components gains no pose and hashes as at the contract"
		// (PlaySessionAnimationTests.cpp) keeps the hashes pinned there before M62, in Play and Simulate.
		TEST_CASE("NavigationAgents: a scene without a NavAgent visits no entity in the phase and hashes as before")
		{
			{
				Test::SceneTestFixture fixture;
				Test::InMemoryAssetManager assets;
				AddFloorNavigation(fixture.GetScene(), assets);
				Entity post = fixture.GetScene().CreateEntity("Post");
				post.AddComponent<NavObstacleComponent>();
				PhaseRecorder recorder;
				Scope<PlaySession> session = StartSession(fixture, &assets, &recorder);
				Test::RunTicks(*session, 10);
				CHECK(FindPhase(recorder.Phases, PlaySessionPhase::NavigationAgents) < recorder.Phases.size());
				CHECK(recorder.PhaseVisits == 0);
			}

			constexpr std::string_view PatrolSource = R"(
local Patrol = { Fields = { Step = Field.Number(0.25) } }
function Patrol:OnFixedUpdate()
	local position = self.Entity.Transform.Translation
	self.Entity.Transform.Translation = vector.create(position.x + self.Step * Random.Number(), position.y, position.z)
	if Time.GetTick() % 20 == 0 then
		Scene.CreateEntity("Marker")
	end
end
return Script.Define("Patrol", Patrol)
)";
			Test::ScriptTestFixture fixture;
			const AssetHandle patrol(0x2b0201);
			REQUIRE(fixture.AddScript(patrol, "Assets/Scripts/Patrol.luau", std::string(PatrolSource)));
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			static_cast<void>(Test::AddBoxBody(scene, "Box", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic));
			Entity camera = scene.CreateEntity("Camera");
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			ScriptSlot slot{};
			slot.Script.SetHandle(patrol);
			camera.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			MeshRendererComponent statue;
			statue.Mesh = TypedAssetHandle<AssetType::Mesh>(AssetHandle(0x0101));
			scene.CreateEntity("Statue").AddComponent<MeshRendererComponent>(statue);
			for (const auto& [mode, expected] : { std::pair{ PlayMode::Play, std::string_view("57ee17bda3dc85c6") },
					 std::pair{ PlayMode::Simulate, std::string_view("8edb674979907a3c") } })
			{
				CAPTURE(static_cast<int>(mode));
				PhaseRecorder recorder;
				PlaySessionSpecification specification{};
				specification.Registry = &fixture.GetTypes();
				specification.Assets = &fixture.GetAssetManager();
				specification.ScriptSchemas = fixture.GetSchemaSnapshot();
				specification.Seed = 42;
				specification.Mode = mode;
				specification.Observer = &recorder;
				Result<Scope<PlaySession>> session = PlaySession::CreateFromScene(specification, scene);
				REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
				Test::RunTicks(**session, 60);
				CHECK((*session)->GetScriptErrors().GetErrors().empty());
				CHECK(recorder.PhaseVisits == 0);
				CHECK(std::format("{:016x}", (*session)->ComputeStateHash()) == expected);
			}
		}
	}

}
