#include "TestsPCH.h"
#include "Engine/Session/NavigationAgents.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Navigation/NavigationCrowd.h"
#include "Engine/Navigation/NavigationWorld.h"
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
#include "Engine/Scene/NavigationObstacles.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AssetTestFixture.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/NavigationTestScene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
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

		// S14's "a goat walks round the parked buggy": a goat agent behind whose goal a buggy is parked, its script (here a
		// fixed update of the test) planning with FindPath {AroundObstacles} every half second and steering its
		// DesiredVelocity toward the path's next corner; it reaches the goal without ever entering the buggy's footprint
		// grown by its radius less the separation's tolerance.
		TEST_CASE("NavigationAgents: a goat agent walks round a parked box obstacle to its goal behind it")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			AddFloorNavigation(fixture.GetScene(), assets);
			constexpr float Radius = 0.35f;
			const glm::vec3 goal(30.0f, 0.0f, 20.0f);
			static_cast<void>(AddAgent(fixture.GetScene(), "Goat", glm::vec3(20.0f, 0.0f, 20.0f),
				NavAgentComponent{ .Radius = Radius, .MaxSpeed = 2.5f, .MaxAcceleration = 20.0f }));
			Entity buggy = fixture.GetScene().CreateEntity("Buggy");
			buggy.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(25.0f, 0.75f, 20.2f);
				transform.Rotation = glm::normalize(glm::quat(0.9659258f, 0.0f, 0.2588190f, 0.0f)); // 30 degrees about up
			});
			buggy.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Shape = NavObstacleShape::Box, .HalfExtents = glm::vec3(1.0f, 0.75f, 2.0f) });
			std::vector<glm::vec3> corners;
			FixedActions steer([&corners, goal](PlaySession& session, uint64_t tick)
			{
				Entity goat = session.GetScene().FindEntityByPath("/Goat");
				const glm::vec3 position = TransformSystem::GetWorldPosition(goat);
				if (tick % 30 == 0)
				{
					std::vector<NavObstacleFootprint> footprints;
					static_cast<void>(CollectNavObstacles(session.GetScene(), footprints));
					std::vector<NavigationObstacle> obstacles;
					for (const NavObstacleFootprint& footprint : footprints)
					{
						obstacles.push_back(NavigationObstacle{ .Shape = NavigationObstacleShape::Box, .Center = glm::vec2(footprint.Center.x, footprint.Center.z), .MinY = footprint.MinY, .MaxY = footprint.MaxY, .AxisX = footprint.AxisX, .AxisZ = footprint.AxisZ, .HalfExtents = footprint.HalfExtents });
					}
					const std::optional<NavigationPath> path = session.GetNavigation()->FindPath(0, position, goal, 256, NavigationQueryOptions{ .Obstacles = obstacles });
					REQUIRE(path.has_value());
					corners = path->Corners;
				}
				// Toward the path's first corner after its start that is more than 0.2 m away, slowing within a metre of the goal.
				glm::vec3 next = goal;
				for (size_t corner = 1; corner < corners.size(); ++corner)
				{
					if (glm::length(glm::vec2(corners[corner].x - position.x, corners[corner].z - position.z)) > 0.2f)
					{
						next = corners[corner];
						break;
					}
				}
				const glm::vec2 offset(next.x - position.x, next.z - position.z);
				const float distance = glm::length(offset);
				const glm::vec2 desired = distance > 1.0e-3f ? offset * (std::min(2.5f, 2.5f * distance) / distance) : glm::vec2(0.0f);
				goat.Patch<NavAgentComponent>([&desired](NavAgentComponent& agent)
				{
					agent.DesiredVelocity = glm::vec3(desired.x, 0.0f, desired.y);
				});
			});
			Scope<PlaySession> session = StartSession(fixture, &assets, &steer);
			const std::optional<NavObstacleFootprint> footprint = GetNavObstacleFootprint(session->GetScene().FindEntityByPath("/Buggy"));
			REQUIRE(footprint.has_value());
			float clearance = 1.0e9f;
			for (int tick = 0; tick < 600; ++tick)
			{
				session->Tick();
				const glm::vec3 position = Test::GetWorldPosition(*session, "/Goat");
				const glm::vec2 relative(position.x - footprint->Center.x, position.z - footprint->Center.z);
				const glm::vec2 local(glm::dot(relative, footprint->AxisX), glm::dot(relative, footprint->AxisZ));
				const glm::vec2 outside = glm::max(glm::abs(local) - footprint->HalfExtents, glm::vec2(0.0f));
				clearance = std::min(clearance, glm::length(outside));
			}
			CHECK(clearance >= Radius - 1.0e-3f);
			const glm::vec3 end = Test::GetWorldPosition(*session, "/Goat");
			CHECK(glm::length(glm::vec2(end.x - goal.x, end.z - goal.z)) < 0.3f);
		}

		// The W62.1 review's finding 2: a cylinder obstacle's velocity is its body's. A standing agent with a Kinematic post
		// 3 m away: the post driven toward it at 2 m/s makes it give way; the post standing, it stands.
		TEST_CASE("NavigationAgents: a cylinder obstacle is avoided at its body's velocity")
		{
			const auto run = [](bool driven)
			{
				Test::SceneTestFixture fixture;
				Test::InMemoryAssetManager assets;
				AddFloorNavigation(fixture.GetScene(), assets);
				static_cast<void>(AddAgent(fixture.GetScene(), "Crab", glm::vec3(20.0f, 0.0f, 20.0f), NavAgentComponent{ .Radius = 0.3f, .MaxAcceleration = 1000.0f }));
				Entity post = Test::AddBoxBody(fixture.GetScene(), "Post", glm::vec3(23.0f, 0.5f, 20.1f), glm::vec3(0.3f), BodyType::Kinematic);
				post.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Radius = 0.4f });
				FixedActions drive([driven](PlaySession& session, uint64_t tick)
				{
					if (!driven)
						return;
					const float x = 23.0f - 2.0f * static_cast<float>(tick + 1) * TickSeconds;
					const UUID id = Test::GetEntityId(session.GetScene(), "/Post");
					REQUIRE(session.GetPhysics().MoveKinematic(id, glm::vec3(x, 0.5f, 20.1f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)).has_value());
				});
				Scope<PlaySession> session = StartSession(fixture, &assets, &drive);
				Test::RunTicks(*session, 5);
				return GetAgent(*session, "/Crab").Velocity;
			};
			CHECK(glm::length(run(true)) > 0.1f);
			CHECK(run(false) == glm::vec3(0.0f));
		}

		// The W62.1 review's finding 3: an Engine agent whose agent type the mesh lacks, or that stands off the mesh, stands
		// with Velocity zero, its position kept bit for bit.
		TEST_CASE("NavigationAgents: an Engine agent of an unknown agent type or off the mesh stands")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			AddFloorNavigation(fixture.GetScene(), assets);
			const glm::vec3 lost(20.0f, 0.0f, 20.0f);
			const glm::vec3 off(-20.0f, 0.0f, 20.0f);
			static_cast<void>(AddAgent(fixture.GetScene(), "Lost", lost,
				NavAgentComponent{ .AgentType = "Goat", .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(1.0f, 0.0f, 0.0f) }));
			static_cast<void>(AddAgent(fixture.GetScene(), "Off", off, NavAgentComponent{ .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(1.0f, 0.0f, 0.0f) }));
			Scope<PlaySession> session = StartSession(fixture, &assets);
			Test::RunTicks(*session, 10);
			CHECK(Test::GetWorldPosition(*session, "/Lost") == lost);
			CHECK(Test::GetWorldPosition(*session, "/Off") == off);
			CHECK(GetAgent(*session, "/Lost").Velocity == glm::vec3(0.0f));
			CHECK(GetAgent(*session, "/Off").Velocity == glm::vec3(0.0f));
		}

		// The W62.1 review's finding 3(b): the phase hands an agent's MinY to its move. On the tide's beach, two crabs walk down
		// toward the sea: the one with MinY -0.5 stops above it, the other walks below it.
		TEST_CASE("NavigationAgents: an Engine agent never walks below its MinY")
		{
			NavMeshData beach;
			{
				Test::AssetTestFixture baking;
				baking.OpenProject();
				Test::SceneTestFixture source;
				static_cast<void>(Test::AddNavigationBeach(source.GetScene()));
				beach = Test::BakeNavigationScene(source.GetScene(), baking.GetManager());
			}
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			assets.Publish(FloorMesh, CreateRef<NavMeshData>(std::move(beach)), "Assets/Navigation/Beach.navmesh");
			NavigationComponent navigation;
			navigation.AgentTypes = { NavAgentType{ .Name = "Crab" } };
			navigation.NavMesh.SetHandle(FloorMesh);
			fixture.GetScene().CreateEntity("Navigation").AddComponent<NavigationComponent>(navigation);
			const NavAgentComponent crab{ .MaxSpeed = 2.0f, .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(2.0f, 0.0f, 0.0f) };
			NavAgentComponent tidal = crab;
			tidal.MinY = -0.5f;
			static_cast<void>(AddAgent(fixture.GetScene(), "Tidal", glm::vec3(-1.0f, 0.0f, -4.0f), tidal));
			static_cast<void>(AddAgent(fixture.GetScene(), "Wader", glm::vec3(-1.0f, 0.0f, 4.0f), crab));
			Scope<PlaySession> session = StartSession(fixture, &assets);
			REQUIRE(session->GetNavigation() != nullptr);
			Test::RunTicks(*session, 180);
			CHECK(Test::GetWorldPosition(*session, "/Tidal").y >= -0.5f);
			CHECK(Test::GetWorldPosition(*session, "/Wader").y < -0.5f);
		}

		// The W62.1 review's finding 3(d): an agent spans its agent type's height (the floor's "Grid", 1.8 m), whatever its
		// Radius. Two Report agents head-on, one 1.9 m above the other, ignore each other; 1.7 m above, they avoid.
		TEST_CASE("NavigationAgents: an agent spans its agent type's height, so agents above it ignore it")
		{
			const auto run = [](float above)
			{
				Test::SceneTestFixture fixture;
				Test::InMemoryAssetManager assets;
				AddFloorNavigation(fixture.GetScene(), assets);
				const NavAgentComponent report{ .Radius = 0.4f, .MaxSpeed = 3.0f, .MaxAcceleration = 1000.0f, .Move = NavAgentMove::Report };
				NavAgentComponent west = report;
				west.DesiredVelocity = glm::vec3(2.0f, 0.0f, 0.0f);
				NavAgentComponent east = report;
				east.DesiredVelocity = glm::vec3(-2.0f, 0.0f, 0.0f);
				static_cast<void>(AddAgent(fixture.GetScene(), "West", glm::vec3(10.0f, 0.0f, 10.0f), west));
				static_cast<void>(AddAgent(fixture.GetScene(), "East", glm::vec3(12.0f, above, 10.05f), east));
				Scope<PlaySession> session = StartSession(fixture, &assets);
				session->Tick();
				return GetAgent(*session, "/West").Velocity;
			};
			CHECK(run(1.9f) == glm::vec3(2.0f, 0.0f, 0.0f));
			CHECK(run(1.7f) != glm::vec3(2.0f, 0.0f, 0.0f));
		}

		// The W62.1 review's finding 1: scene data never reaches the move's or the transform's asserts. (a) An agent at the
		// navigation's reach pushed beyond it by an obstacle's separation: its target is bounded, and it stands (no mesh
		// there). (b) An agent under four parents scaled 0.0001, whose world matrix does not invert: its move is not written,
		// and it stands.
		TEST_CASE("NavigationAgents: an agent whose move its coordinates or its parents cannot hold stands")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			AddFloorNavigation(fixture.GetScene(), assets);
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddAgent(scene, "Rim", glm::vec3(1.0e9f, 0.0f, 0.0f), NavAgentComponent{}));
			Entity post = scene.CreateEntity("Post");
			post.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(1.0e9f - 50.0f, 0.0f, 0.0f);
			});
			post.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Radius = 100.0f });
			Entity parent{};
			for (int level = 0; level < 4; ++level)
			{
				parent = scene.CreateEntity(std::format("Tiny{}", level), parent);
				parent.Patch<TransformComponent>([level](TransformComponent& transform)
				{
					transform.Translation = level == 0 ? glm::vec3(20.0f, 0.0f, 20.0f) : glm::vec3(0.0f);
					transform.Scale = glm::vec3(0.0001f);
				});
			}
			Entity deep = scene.CreateEntity("Deep", parent);
			deep.AddComponent<NavAgentComponent>(NavAgentComponent{ .MaxAcceleration = 1000.0f, .DesiredVelocity = glm::vec3(1.0f, 0.0f, 0.0f) });
			Scope<PlaySession> session = StartSession(fixture, &assets);
			Test::RunTicks(*session, 3);
			CHECK(Test::GetWorldPosition(*session, "/Rim").x <= 1.0e9f);
			CHECK(GetAgent(*session, "/Rim").Velocity == glm::vec3(0.0f));
			const Entity moved = session->GetScene().FindEntityByPath("/Tiny0/Tiny1/Tiny2/Tiny3/Deep");
			REQUIRE(moved.IsValid());
			CHECK(moved.GetComponent<TransformComponent>().Translation == glm::vec3(0.0f));
			CHECK(moved.GetComponent<NavAgentComponent>().Velocity == glm::vec3(0.0f));
		}
	}

}
