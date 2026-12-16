#include "TestsPCH.h"

#include "Engine/Session/PlaySession.h"

#include "Engine/Physics/PhysicsEngine.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/TestTimeout.h"

#include <algorithm>
#include <format>
#include <optional>
#include <string_view>

// Rope determinism through the play session's state hash (M70, Docs/Decisions/0094-m70-ropes.md decisions 3G and 6;
// Architecture §9.7, §9.14): a hoist winching a rescuer down, a drifting glider whose long line crosses a ledge, a weight that
// breaks its rope and two crossing ropes end in one state at Jolt thread counts 0, 1 and 8, in the committed state in every
// configuration (the Debug and Release unit runs), and one state reached through two histories steps identically.

namespace Engine {

	namespace {

		// The ropes' state hash after RopeTicks ticks, recorded at M70's W70.3, re-recorded by its transients commit (a layout
		// change keeps each span's strain, and the material excess that leaves is hashed), its projections commit and its
		// folds-and-runs commit (the folds' cable is hashed), its material-excess commit (each span returns its excess, a slack
		// segment keeps its slack, the backstop), its runs'-edges commit (a body's contact on a link's pinned half, and the
		// end-inside rule read by the end's point), W70.4's floor fix (an end held inside only by the body that holds it, and
		// only deeper than the radius and the body's reach), the W70.4 physics review's fixes, part 1 (the body a free end was
		// let go from, hashed), part 3 (a contact at a pinned end pushes its free neighbour nothing, and an attachment on its
		// body's surface folds) and the W70.4 pinch fixes' squash (a cable held from opposite sides by two bodies takes neither
		// push), each verified equal in Debug and Release. A change of physics or of the scene that legitimately changes the
		// simulation updates it with the reason in the change's review (§13.6 "Re-recording").
		constexpr uint64_t CommittedRopesHash = 0x69668a11b93e4941;

		constexpr uint32_t RopeTicks = 600;

		// The hoist: a Kinematic box at (0, 20, 0) winching a 90 kg rescuer down at 1 m/s from 10 m toward 15 m.
		// The drift: a 2,250 kg glider without gravity drifting along +X at 2 m/s, its 300 kg load on a 15 m line that meets a
		// static ledge as it passes. The break: a 200 kg weight dropped on a rope from a static beam, which lets go above 1,500 N.
		// The crossing: two ropes from a static beam to loads on the far side, crossing in the middle.
		void BuildRopes(Scene& scene)
		{
			static_cast<void>(Test::AddGround(scene));

			Entity hoist = Test::AddBoxBody(scene, "Hoist", glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
			Entity rescuer = Test::AddBoxBody(scene, "Rescuer", glm::vec3(0.0f, 9.0f, 0.0f), glm::vec3(0.25f, 0.5f, 0.25f), BodyType::Dynamic);
			Test::PatchRigidBody(rescuer, [](RigidBodyComponent& body)
			{
				body.Mass = 90.0f;
			});
			hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = rescuer.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.5f, 0.0f),
				.Length = 10.0f,
				.MaxLength = 15.0f,
				.WinchSpeed = 1.0f,
				.MassPerMetre = 0.3f });

			Entity glider = Test::AddBoxBody(scene, "Glider", glm::vec3(-12.0f, 26.0f, 10.0f), glm::vec3(2.0f, 0.5f, 1.0f), BodyType::Dynamic);
			Test::PatchRigidBody(glider, [](RigidBodyComponent& body)
			{
				body.Mass = 2250.0f;
				body.GravityFactor = 0.0f;
				body.LinearDamping = 0.0f;
				body.InitialLinearVelocity = glm::vec3(2.0f, 0.0f, 0.0f);
			});
			Entity load = Test::AddBoxBody(scene, "Load", glm::vec3(-12.0f, 10.0f, 10.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Test::PatchRigidBody(load, [](RigidBodyComponent& body)
			{
				body.Mass = 300.0f;
				body.InitialLinearVelocity = glm::vec3(2.0f, 0.0f, 0.0f);
			});
			glider.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = load.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.5f, 0.0f),
				.Length = 15.0f,
				.MassPerMetre = 0.2f,
				.Radius = 0.02f });
			static_cast<void>(Test::AddBoxBody(scene, "Ledge", glm::vec3(-4.0f, 14.0f, 10.0f), glm::vec3(1.0f, 1.0f, 2.0f), std::nullopt));

			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(0.0f, 12.0f, -10.0f), glm::vec3(4.0f, 0.2f, 0.2f), std::nullopt);
			Entity weight = Test::AddBoxBody(scene, "Weight", glm::vec3(0.0f, 7.5f, -10.0f), glm::vec3(0.25f), BodyType::Dynamic);
			Test::PatchRigidBody(weight, [](RigidBodyComponent& body)
			{
				body.Mass = 200.0f;
				body.InitialLinearVelocity = glm::vec3(0.0f, -3.0f, 0.0f);
			});
			Entity strap = scene.CreateEntity("Strap", beam);
			strap.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = weight.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.2f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
				.Length = 4.0f,
				.BreakForce = 1500.0f });
			for (const float side : { -1.0f, 1.0f })
			{
				Entity hung = Test::AddBoxBody(scene, side < 0.0f ? "LeftLoad" : "RightLoad", glm::vec3(2.5f * side, 8.0f, -10.0f + 0.03f * side),
					glm::vec3(0.2f), BodyType::Dynamic);
				Entity line = scene.CreateEntity(side < 0.0f ? "LeftLine" : "RightLine", beam);
				line.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = hung.GetUUID(),
					.Anchor = glm::vec3(-2.5f * side, -0.2f, 0.03f * side),
					.ConnectedAnchor = glm::vec3(0.0f, 0.2f, 0.0f),
					.Length = 6.0f,
					.SegmentLength = 0.25f });
			}
		}

		// What a run did, so the cases know each part of the scene took place: the strap broke, the glider's line touched the
		// ledge at some tick, and the hoist's winch paid out.
		struct RopeRunFacts
		{
			bool Broke = false;
			bool LedgeTouched = false;
			float HoistLength = 0.0f;
		};

		// The ropes' hash after RopeTicks ticks with `workerThreads` Jolt threads; `facts`, when given, receives what the run did.
		// History `readd` removes the rope made first (the smallest entity UUID among them) and adds it back before the first step,
		// so the world holds it last. It REQUIREs, so callers keep it out of CHECK expressions.
		uint64_t RunRopes(uint32_t workerThreads, bool readd = false, RopeRunFacts* facts = nullptr)
		{
			const Test::ScopedWorkerThreadCount threads(workerThreads);
			Test::SceneTestFixture fixture;
			BuildRopes(fixture.GetScene());
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture, 1234));
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			if (readd)
			{
				Scene& scene = (*session)->GetScene();
				Entity first;
				for (const std::string_view path : { "/Hoist", "/Glider", "/Beam/Strap", "/Beam/LeftLine", "/Beam/RightLine" })
				{
					const Entity entity = scene.FindEntityByPath(path);
					REQUIRE(entity.IsValid());
					if (!first.IsValid() || entity.GetUUID() < first.GetUUID())
						first = entity;
				}
				const RopeComponent rope = first.GetComponent<RopeComponent>();
				first.RemoveComponent<RopeComponent>();
				(*session)->GetPhysics().SynchronizeBodies();
				first.AddComponent<RopeComponent>(rope);
			}
			if (facts == nullptr)
			{
				Test::RunTicks(**session, RopeTicks);
				return (*session)->ComputeStateHash();
			}
			const Scene& scene = (*session)->GetScene();
			const UUID glider = scene.FindEntityByPath("/Glider").GetUUID();
			const UUID ledge = scene.FindEntityByPath("/Ledge").GetUUID();
			for (uint32_t tick = 0; tick < RopeTicks; ++tick)
			{
				Test::RunTicks(**session, 1);
				const std::optional<PhysicsRopeReport> line = (*session)->GetPhysics().GetRopeInfo(glider);
				REQUIRE(line.has_value());
				facts->LedgeTouched = facts->LedgeTouched || std::any_of(line->Contacts.begin(), line->Contacts.end(), [ledge](const PhysicsRopeContactReport& contact)
				{
					return contact.Entity == ledge;
				});
			}
			facts->Broke = scene.FindEntityByPath("/Beam/Strap").GetComponent<RopeComponent>().Broken;
			facts->HoistLength = scene.FindEntityByPath("/Hoist").GetComponent<RopeComponent>().Length;
			return (*session)->ComputeStateHash();
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("PhysicsRopes: a hoist, a drift, a ledge and a break end in one state with 0, 1 and 8 Jolt threads")
		{
			Test::SetTestCaseTimeLimit(300.0);
			RopeRunFacts facts;
			const uint64_t none = RunRopes(0, false, &facts);
			const uint64_t one = RunRopes(1);
			const uint64_t eight = RunRopes(8);
			const uint64_t again = RunRopes(0);
			// Each part took place: the strap broke, the line met the ledge and the winch paid out from 10 m (1 m/s for 10 s, its
			// ramp and its MaxLength 15 m: at its stop).
			CHECK(facts.Broke);
			CHECK(facts.LedgeTouched);
			CHECK(facts.HoistLength == doctest::Approx(15.0f));
			CHECK(one == none);
			CHECK(eight == none);
			CHECK(again == none);
		}

		TEST_CASE("PhysicsRopes: the ropes' state hash equals the committed constant in every configuration")
		{
			Test::SetTestCaseTimeLimit(120.0);
			// One committed value for every configuration (§9.1: a configuration-dependent result is a bug).
			const uint64_t hash = RunRopes(PhysicsEngine::GetWorkerThreadCount());
			INFO("ropes hash: ", std::format("{:016x}", hash));
			CHECK(hash == CommittedRopesHash);
		}

		TEST_CASE("PhysicsRopes: one state reached through two histories steps identically")
		{
			Test::SetTestCaseTimeLimit(180.0);
			// The ropes' priorities (their entities' ranks in UUID order after the joints and vehicles) keep the solve order of
			// cables, rope pairs and load paths whatever order the world made them in.
			const uint64_t once = RunRopes(PhysicsEngine::GetWorkerThreadCount());
			const uint64_t twice = RunRopes(PhysicsEngine::GetWorkerThreadCount(), true);
			CHECK(once == twice);
		}
	}

}
