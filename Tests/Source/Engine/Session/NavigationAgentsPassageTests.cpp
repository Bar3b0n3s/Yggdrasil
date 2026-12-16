#include "TestsPCH.h"
#include "Engine/Session/NavigationAgents.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlaySession.h"
#include "Support/NavigationTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The NavigationAgents phase's passages (Session/NavigationAgents.h; M73, Docs/Decisions/0097-m73-doors-that-change-paths.md
// decision 3E): the sync before the crowd, OnNavPassageChanged's dispatch, an Engine agent under its NavAccess, the session's
// starts and the timing of a write, in play sessions over a baked hall (Support/NavigationTestScene.h): two rooms joined at
// x = 0 by the doorway Door (z -1 to 1, Key "Inn") and, at x = 6, by the gate Gate (z -1 to 1, Key "Gate").

namespace Engine {

	namespace {

		const AssetHandle HallMesh(0x7300a001);
		const AssetHandle LoggerScript(0x7300a002);
		const AssetHandle QuietScript(0x7300a003);
		const AssetHandle CrossMesh(0x7300a004);
		const AssetHandle SeriesMesh(0x7300a005);

		// The hall, baked into HallMesh and assigned to its Navigation component. Returns the Door's and the Gate's entities.
		std::pair<Entity, Entity> BuildHall(Test::ScriptTestFixture& fixture)
		{
			Scene& scene = fixture.GetScene();
			Entity navigation = Test::AddNavigationHall(scene, -12.0f, 12.0f);
			Test::AddNavigationWall(scene, "Wall", 0.0f, -1.0f, 1.0f);
			Test::AddNavigationWall(scene, "Fence", 6.0f, -1.0f, 1.0f);
			const Entity door = Test::AddNavPassage(scene, "Door", glm::vec3(0.0f), glm::vec3(0.6f, 1.25f, 1.0f), NavPassageComponent{ .Key = "Inn" });
			const Entity gate = Test::AddNavPassage(scene, "Gate", glm::vec3(6.0f, 0.0f, 0.0f), glm::vec3(0.6f, 1.25f, 1.0f), NavPassageComponent{ .Key = "Gate" });
			fixture.GetAssetManager().Publish(HallMesh, CreateRef<NavMeshData>(Test::BakeNavigationScene(scene, fixture.GetAssetManager())), "Assets/Navigation/Hall.navmesh");
			navigation.Patch<NavigationComponent>([](NavigationComponent& component)
			{
				component.NavMesh.SetHandle(HallMesh);
			});
			return { door, gate };
		}

		// The W73.2 review, finding 1: a hall (x -12 to 12) split at z = 0 by a wall along X whose doorway (x -1 to 1) holds the
		// closed passage Door (half extents 1 by 0.6, so its door plane is z = 0), baked into CrossMesh. Returns the Door.
		Entity BuildCrossHall(Test::ScriptTestFixture& fixture)
		{
			Scene& scene = fixture.GetScene();
			Entity navigation = Test::AddNavigationHall(scene, -12.0f, 12.0f);
			for (const float side : { -1.0f, 1.0f })
			{
				Entity wall = scene.CreateEntity(side < 0.0f ? "WallWest" : "WallEast");
				wall.Patch<TransformComponent>([side](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(side * 6.5f, 1.5f, 0.0f);
				});
				wall.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(5.5f, 1.5f, 0.15f) });
			}
			const Entity door = Test::AddNavPassage(scene, "Door", glm::vec3(0.0f), glm::vec3(1.0f, 1.25f, 0.6f), NavPassageComponent{ .Open = false, .Key = "Inn" });
			fixture.GetAssetManager().Publish(CrossMesh, CreateRef<NavMeshData>(Test::BakeNavigationScene(scene, fixture.GetAssetManager())), "Assets/Navigation/Cross.navmesh");
			navigation.Patch<NavigationComponent>([](NavigationComponent& component)
			{
				component.NavMesh.SetHandle(CrossMesh);
			});
			return door;
		}

		// The W73.3 review's finding 2: two doors in series. A corridor along Z between walls at x = -1 and 1 (z -4 to 4) in a
		// hall (x -6 to 6) holds the closed passages Inner (z -2 to 0) and Outer (z 0 to 2), each 2.4 m wide and 2 m deep, so
		// each door plane runs across the corridor (Inner's z = -1), baked into SeriesMesh. Returns Inner.
		Entity BuildSeriesHall(Test::ScriptTestFixture& fixture)
		{
			Scene& scene = fixture.GetScene();
			Entity navigation = Test::AddNavigationHall(scene, -6.0f, 6.0f);
			for (const float side : { -1.0f, 1.0f })
			{
				Entity wall = scene.CreateEntity(side < 0.0f ? "WestSide" : "EastSide");
				wall.Patch<TransformComponent>([side](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(side, 1.5f, 0.0f);
				});
				wall.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.15f, 1.5f, 4.0f) });
			}
			const Entity inner = Test::AddNavPassage(scene, "Inner", glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(1.2f, 1.25f, 1.0f), NavPassageComponent{ .Open = false });
			static_cast<void>(Test::AddNavPassage(scene, "Outer", glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.2f, 1.25f, 1.0f), NavPassageComponent{ .Open = false }));
			fixture.GetAssetManager().Publish(SeriesMesh, CreateRef<NavMeshData>(Test::BakeNavigationScene(scene, fixture.GetAssetManager())), "Assets/Navigation/Series.navmesh");
			navigation.Patch<NavigationComponent>([](NavigationComponent& component)
			{
				component.NavMesh.SetHandle(SeriesMesh);
			});
			return inner;
		}

		// A session of the fixture's scene; `mode` and `testMode` for a coverage scenario (the Test API on, its calls counted).
		Scope<PlaySession> Start(Test::ScriptTestFixture& fixture, IPlaySessionObserver* observer = nullptr, RunModes mode = RunModes::Editor, bool testMode = false)
		{
			PlaySessionSpecification specification{};
			specification.ScriptRunMode = mode;
			specification.TestMode = testMode;
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Seed = 73;
			specification.Serial = 73;
			specification.Observer = observer;
			Result<Scope<PlaySession>> session = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			(*session)->SetExtractionEnabled(false);
			return std::move(*session);
		}

		// Runs `action` at the start of the given phase of every fixed step.
		class PhaseActions final : public IPlaySessionObserver
		{
		public:
			void OnPhase(PlaySession& session, PlaySessionPhase phase, uint64_t tick) override
			{
				for (const auto& [when, action] : Actions)
				{
					if (when == phase)
						action(session, tick);
				}
			}

			std::vector<std::pair<PlaySessionPhase, std::function<void(PlaySession&, uint64_t)>>> Actions;
		};

		bool IsOpen(PlaySession& session, const Entity& passage)
		{
			const NavigationWorld* world = session.GetNavigation();
			REQUIRE(world != nullptr);
			const std::optional<size_t> entry = world->FindPassage(passage.GetUUID());
			REQUIRE(entry.has_value());
			return world->IsPassageOpen(*entry);
		}

		void SetOpen(PlaySession& session, const Entity& passage, bool open)
		{
			session.GetScene().FindEntityByID(passage.GetUUID()).Patch<NavPassageComponent>([open](NavPassageComponent& component)
			{
				component.Open = open;
			});
		}

		// An Engine agent without avoidance, moving at `velocity` from its first tick.
		Entity AddAgent(Scene& scene, std::string_view name, const glm::vec3& position, const glm::vec3& velocity)
		{
			Entity entity = scene.CreateEntity(name);
			entity.Patch<TransformComponent>([&position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			entity.AddComponent<NavAgentComponent>(NavAgentComponent{
				.MaxSpeed = glm::length(velocity), .MaxAcceleration = 1000.0f, .DesiredVelocity = velocity, .Velocity = velocity, .Avoidance = false });
			return entity;
		}

		// The names after "Trace:" of the scene's entities so named, in canonical order (the order their behaviours made them).
		std::vector<std::string> ReadTrace(Scene& scene)
		{
			std::vector<std::string> trace;
			scene.ForEachCanonical([&trace](Entity entity)
			{
				const std::string& name = entity.GetName();
				if (name.starts_with("Trace:"))
					trace.push_back(name.substr(6));
			});
			return trace;
		}

	}

	namespace Test {

		// M73 (decision 3G): OnNavPassageChanged in a play session in `mode`, for the coverage scenarios (ScriptApiRegistryTests.cpp
		// and ScriptInstanceLifecycleTests.cpp's RunBehaviourCallbacksCoverage): a behaviour closes the hall's door at its first
		// fixed update and hears of it.
		void RunNavPassageCallbackCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.AddScript(LoggerScript, "Assets/Scripts/Closer.luau", R"(
local C = {}
function C:OnFixedUpdate()
	if not self.Closed then
		self.Closed = true
		Scene.FindByName("Door").NavPassage.Open = false
	end
end
function C:OnNavPassageChanged(passage, open)
	Scene.CreateEntity("Trace:" .. passage.Name .. ":" .. tostring(open))
end
return Script.Define("Closer", C)
)"));
			static_cast<void>(BuildHall(fixture));
			ScriptSlot slot{};
			slot.Script.SetHandle(LoggerScript);
			fixture.GetScene().CreateEntity("Closer").AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			Scope<PlaySession> session = Start(fixture, nullptr, mode, true);
			for (int tick = 0; tick < 2; ++tick)
				session->FixedStep();
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), "a behaviour failed");
			CHECK(ReadTrace(session->GetScene()) == std::vector<std::string>{ "Door:false" });
			const auto coverage = session->GetScripts()->GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	TEST_SUITE("Session")
	{
		// The sync runs inside the NavigationAgents phase (between the AnimationSystem phase and the transform update), before the
		// crowd, with or without a NavAgent, and the world pause holds it.
		TEST_CASE("PlaySession: NavigationAgents syncs the passages before the crowd, without a NavAgent too, and not while the world is paused")
		{
			Test::ScriptTestFixture fixture;
			const auto [door, gate] = BuildHall(fixture);
			PhaseActions actions;
			std::vector<std::pair<PlaySessionPhase, bool>> seen;
			actions.Actions.emplace_back(PlaySessionPhase::AnimationSystem, [&seen, door](PlaySession& session, uint64_t)
			{
				seen.emplace_back(PlaySessionPhase::AnimationSystem, IsOpen(session, door));
			});
			actions.Actions.emplace_back(PlaySessionPhase::PreStepTransformUpdate, [&seen, door](PlaySession& session, uint64_t)
			{
				seen.emplace_back(PlaySessionPhase::PreStepTransformUpdate, IsOpen(session, door));
			});
			Scope<PlaySession> session = Start(fixture, &actions);
			CHECK(IsOpen(*session, door));
			SetOpen(*session, door, false);
			session->FixedStep();
			REQUIRE(seen.size() == 2);
			CHECK(seen[0] == std::pair(PlaySessionPhase::AnimationSystem, true));
			CHECK(seen[1] == std::pair(PlaySessionPhase::PreStepTransformUpdate, false));
			// Paused, the sync waits for the world to resume.
			REQUIRE(session->RequestWorldPause(true));
			session->FixedStep();
			SetOpen(*session, door, true);
			session->FixedStep();
			CHECK_FALSE(IsOpen(*session, door));
			REQUIRE(session->RequestWorldPause(false));
			session->FixedStep();
			CHECK(IsOpen(*session, door));
			CHECK(IsOpen(*session, gate));

			// Before the crowd: an Engine agent that would cross the doorway (1.67 m a tick at 100 m/s, from 1.5 m before the wall)
			// in the tick its door closes stops at the passage's edge; one whose door stays open crosses.
			for (const bool close : { false, true })
			{
				CAPTURE(close);
				Test::ScriptTestFixture crowdFixture;
				const auto [crowdDoor, crowdGate] = BuildHall(crowdFixture);
				static_cast<void>(AddAgent(crowdFixture.GetScene(), "Walker", glm::vec3(-1.5f, 0.0f, 0.0f), glm::vec3(100.0f, 0.0f, 0.0f)));
				PhaseActions closer;
				if (close)
				{
					closer.Actions.emplace_back(PlaySessionPhase::FixedUpdate, [crowdDoor](PlaySession& running, uint64_t)
					{
						SetOpen(running, crowdDoor, false);
					});
				}
				Scope<PlaySession> crowd = Start(crowdFixture, &closer);
				crowd->FixedStep();
				const float x = TransformSystem::GetWorldPosition(crowd->GetScene().FindEntityByPath("/Walker")).x;
				if (close)
					CHECK(x < -0.45f);
				else
					CHECK(x > 0.0f);
				static_cast<void>(crowdGate);
			}
		}

		// OnNavPassageChanged: for each change in the passage table's order, every started, enabled behaviour that defines it, in
		// execution order; a change of the key alone is a change; a behaviour created in the tick of the change holds nothing.
		TEST_CASE("NavigationAgents: OnNavPassageChanged reaches every started behaviour that defines it in execution order, the changes in table order, for an open state or a key")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.AddScript(LoggerScript, "Assets/Scripts/Logger.luau", R"(
local L = {}
function L:OnNavPassageChanged(passage, open)
	Scene.CreateEntity("Trace:" .. self.Entity.Name .. ":" .. passage.Name .. ":" .. tostring(open))
end
return Script.Define("Logger", L)
)"));
			REQUIRE(fixture.AddScript(QuietScript, "Assets/Scripts/Quiet.luau", R"(
local Q = {}
function Q:OnFixedUpdate() end
return Script.Define("Quiet", Q)
)"));
			const auto [door, gate] = BuildHall(fixture);
			const auto addLogger = [](Scene& scene, std::string_view name, int32_t order)
			{
				ScriptSlot slot{};
				slot.Script.SetHandle(LoggerScript);
				slot.ExecutionOrder = order;
				Entity entity = scene.CreateEntity(name);
				entity.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
				return entity;
			};
			static_cast<void>(addLogger(fixture.GetScene(), "Late", 10));
			static_cast<void>(addLogger(fixture.GetScene(), "Early", -5));
			ScriptSlot quiet{};
			quiet.Script.SetHandle(QuietScript);
			fixture.GetScene().CreateEntity("Quiet").AddComponent<ScriptComponent>(ScriptComponent{ { quiet } });
			PhaseActions actions;
			actions.Actions.emplace_back(PlaySessionPhase::FixedUpdate, [door, gate, addLogger](PlaySession& session, uint64_t tick)
			{
				if (tick != 2)
					return;
				SetOpen(session, gate, false);
				session.GetScene().FindEntityByID(door.GetUUID()).Patch<NavPassageComponent>([](NavPassageComponent& component)
				{
					component.Key = "Spare";
				});
				static_cast<void>(addLogger(session.GetScene(), "Newcomer", -10));
			});
			Scope<PlaySession> session = Start(fixture, &actions);
			for (int tick = 0; tick < 4; ++tick)
				session->FixedStep();
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), "a behaviour failed");
			// The changes in the table's order, its entries sorted by UUID.
			const bool doorFirst = door.GetUUID() < gate.GetUUID();
			const std::string first = doorFirst ? "Door:true" : "Gate:false";
			const std::string second = doorFirst ? "Gate:false" : "Door:true";
			CHECK(ReadTrace(session->GetScene()) == std::vector<std::string>{ "Early:" + first, "Late:" + first, "Early:" + second, "Late:" + second });
		}

		// An Engine agent moves under its entity's NavAccess: the closed door stops it, its key lets it through, and avoiding the
		// open gate by name stops it there.
		TEST_CASE("NavigationAgents: an Engine agent stops at a closed passage and passes it with its NavAccess key")
		{
			for (const bool keyed : { false, true })
			{
				CAPTURE(keyed);
				Test::ScriptTestFixture fixture;
				const auto [door, gate] = BuildHall(fixture);
				door.Patch<NavPassageComponent>([](NavPassageComponent& component)
				{
					component.Open = false;
				});
				Entity walker = AddAgent(fixture.GetScene(), "Walker", glm::vec3(-3.0f, 0.0f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f));
				if (keyed)
					walker.AddComponent<NavAccessComponent>(NavAccessComponent{ .Keys = { "Inn" }, .AvoidPassages = { gate.GetUUID() } });
				Scope<PlaySession> session = Start(fixture);
				for (int tick = 0; tick < 240; ++tick)
					session->FixedStep();
				const float x = TransformSystem::GetWorldPosition(session->GetScene().FindEntityByPath("/Walker")).x;
				if (keyed)
				{
					// Through the locked door with its key, then stopped at the open gate it avoids.
					CHECK(x > 1.0f);
					CHECK(x < 5.5f);
				}
				else
				{
					CHECK(x < -0.5f);
				}
			}
		}

		// The W73.2 review, finding 1: an Engine agent walking at a closed door, from either side of a wall along Z and of a wall
		// along X, or standing in the box's apron (0.45 m past the wall's face) as it walks at the door, stays on its own side at
		// every tick: its move begins at the passage's exit on its side, and a position on the passage's edge is located on the
		// ground beside it. The walkers from afar stop at the door.
		TEST_CASE("NavigationAgents: an Engine agent at a closed passage stays on its own side, from each side of the door")
		{
			for (const bool alongX : { false, true })
			{
				CAPTURE(alongX);
				Test::ScriptTestFixture fixture;
				if (alongX)
				{
					static_cast<void>(BuildCrossHall(fixture));
				}
				else
				{
					const Entity door = BuildHall(fixture).first;
					fixture.GetScene().FindEntityByID(door.GetUUID()).Patch<NavPassageComponent>([](NavPassageComponent& component)
					{
						component.Open = false;
					});
				}
				// The coordinate across the door (x for the wall along Z, z for the wall along X), each walk's start along it and its
				// velocity toward the door.
				const auto across = [alongX](const glm::vec3& position)
				{
					return alongX ? position.z : position.x;
				};
				for (const float start : { -3.0f, 3.0f, -0.5f, 0.5f })
				{
					CAPTURE(start);
					const float side = start < 0.0f ? -1.0f : 1.0f;
					const glm::vec3 position = alongX ? glm::vec3(0.0f, 0.0f, start) : glm::vec3(start, 0.0f, 0.0f);
					const glm::vec3 velocity = alongX ? glm::vec3(0.0f, 0.0f, -2.0f * side) : glm::vec3(-2.0f * side, 0.0f, 0.0f);
					Entity walker = AddAgent(fixture.GetScene(), "Walker", position, velocity);
					Scope<PlaySession> session = Start(fixture);
					const Entity played = session->GetScene().FindEntityByPath("/Walker");
					bool stayed = true;
					for (int tick = 0; tick < 240; ++tick)
					{
						session->FixedStep();
						stayed = stayed && across(TransformSystem::GetWorldPosition(played)) * side > 0.15f;
					}
					CHECK(stayed);
					const float distance = across(TransformSystem::GetWorldPosition(played)) * side;
					CHECK(distance < 1.0f);
					CHECK(distance > 0.5f);
					session.reset();
					fixture.GetScene().DestroyEntity(walker);
				}
			}
		}

		// The W73.3 review's finding 2: an Engine agent standing in the closed Inner passage on the half next to the closed Outer
		// one, walking at Inner's far side, is confined: it stays on its side of Inner's door plane (z = -1) at every tick, where
		// it stands.
		TEST_CASE("NavigationAgents: an Engine agent between two closed passages in series stays on its side of the first")
		{
			Test::ScriptTestFixture fixture;
			const Entity inner = BuildSeriesHall(fixture);
			static_cast<void>(AddAgent(fixture.GetScene(), "Walker", glm::vec3(0.0f, 0.0f, -0.5f), glm::vec3(0.0f, 0.0f, -2.0f)));
			Scope<PlaySession> session = Start(fixture);
			CHECK_FALSE(IsOpen(*session, inner));
			const Entity played = session->GetScene().FindEntityByPath("/Walker");
			bool stayed = true;
			for (int tick = 0; tick < 240; ++tick)
			{
				session->FixedStep();
				stayed = stayed && TransformSystem::GetWorldPosition(played).z > -1.0f;
			}
			CHECK(stayed);
			CHECK(TransformSystem::GetWorldPosition(played).z == doctest::Approx(-0.5f));
		}

		// Perf.py's navigation/Town45/switchTickMs finds the switching ticks of a profiler capture by the dispatch's zone (the W73.3
		// record): a tick whose sync found a change holds one ScriptEngine::DispatchNavPassageChanges zone, every other none.
		TEST_CASE("NavigationAgents: only a tick whose sync found a change holds the dispatch's profiler zone")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.AddScript(LoggerScript, "Assets/Scripts/Listener.luau", R"(
local L = {}
function L:OnNavPassageChanged(passage, open) end
return Script.Define("Listener", L)
)"));
			const Entity door = BuildHall(fixture).first;
			ScriptSlot slot{};
			slot.Script.SetHandle(LoggerScript);
			fixture.GetScene().CreateEntity("Listener").AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			Scope<PlaySession> session = Start(fixture);
			REQUIRE(Profiler::IsInitialized());
			for (int tick = 0; tick < 6; ++tick)
			{
				CAPTURE(tick);
				const bool switching = tick == 2 || tick == 4;
				if (switching)
					SetOpen(*session, door, tick == 4);
				const uint64_t since = Profiler::GetTimeNs();
				session->FixedStep();
				const std::vector<ProfileZone> zones = Profiler::CollectZones(since);
				const auto dispatches = std::ranges::count_if(zones, [](const ProfileZone& zone)
				{
					return zone.Name == "ScriptEngine::DispatchNavPassageChanges";
				});
				CHECK(dispatches == (switching ? 1 : 0));
			}
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), "a behaviour failed");
		}

		// The session's start and a scene replacement sync the passages once, without an event: the world starts with the
		// scene's states, and no behaviour hears of them.
		TEST_CASE("NavigationAgents: a session's start and a scene replacement sync the passages without an event")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.AddScript(LoggerScript, "Assets/Scripts/Logger.luau", R"(
local L = {}
function L:OnNavPassageChanged(passage, open)
	Scene.CreateEntity("Trace:" .. passage.Name .. ":" .. tostring(open))
end
function L:OnFixedUpdate()
	self.Ticks = (self.Ticks or 0) + 1
	if self.Ticks == 3 then
		Scene.Reload()
	end
end
return Script.Define("Logger", L)
)"));
			const auto [door, gate] = BuildHall(fixture);
			door.Patch<NavPassageComponent>([](NavPassageComponent& component)
			{
				component.Open = false;
				component.Key = "Inn";
			});
			ScriptSlot slot{};
			slot.Script.SetHandle(LoggerScript);
			fixture.GetScene().CreateEntity("Logger").AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			Scope<PlaySession> session = Start(fixture);
			CHECK_FALSE(IsOpen(*session, door));
			CHECK(session->GetNavigation()->GetPassageKey(*session->GetNavigation()->FindPassage(door.GetUUID())) == "Inn");
			for (int tick = 0; tick < 6; ++tick)
				session->FixedStep();
			REQUIRE_MESSAGE(session->GetScriptErrors().GetErrors().empty(), "a behaviour failed");
			CHECK(session->GetScene().FindEntityByPath("/Logger").IsValid());
			CHECK_FALSE(IsOpen(*session, door));
			CHECK(ReadTrace(session->GetScene()).empty());
			static_cast<void>(gate);
		}

		// The brief's timing: a write in a tick's fixed update reaches the crowd in that tick's NavigationAgents phase and every
		// query from then on; a write after the phase (a later phase, between ticks) reaches them at the next tick's.
		TEST_CASE("NavigationAgents: a write to Open reaches the crowd in its tick and every query after it")
		{
			Test::ScriptTestFixture fixture;
			const auto [door, gate] = BuildHall(fixture);
			PhaseActions actions;
			std::vector<bool> seenAfterWrite;
			actions.Actions.emplace_back(PlaySessionPhase::FixedUpdate, [door](PlaySession& session, uint64_t tick)
			{
				if (tick == 1)
					SetOpen(session, door, false);
			});
			actions.Actions.emplace_back(PlaySessionPhase::DestroyFlush, [door, &seenAfterWrite](PlaySession& session, uint64_t tick)
			{
				if (tick == 1)
				{
					seenAfterWrite.push_back(IsOpen(session, door));
					SetOpen(session, door, true);
					seenAfterWrite.push_back(IsOpen(session, door));
				}
			});
			Scope<PlaySession> session = Start(fixture, &actions);
			session->FixedStep();
			session->FixedStep();
			REQUIRE(seenAfterWrite.size() == 2);
			CHECK_FALSE(seenAfterWrite[0]);
			// Written after the tick's phase: the queries see it at the next tick's.
			CHECK_FALSE(seenAfterWrite[1]);
			CHECK_FALSE(IsOpen(*session, door));
			session->FixedStep();
			CHECK(IsOpen(*session, door));
			static_cast<void>(gate);
		}
	}

}
