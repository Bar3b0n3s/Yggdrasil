#include "TestsPCH.h"

#include "Engine/Scene/PhysicsRopes.h"

#include "Engine/Core/Hash.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/RigidBody2DComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RopeStateComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/Wind.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The play session's ropes (M70, Docs/Decisions/0094-m70-ropes.md decisions 3E, 3F and 3H; Architecture §9.14; PhysicsSystem.h's
// M70 paragraph): the rope composition's PHYSICS_ROPE_INVALID, a rope keeping its cable when a body of it is made again, ends
// leaving play, the attach rule, the winch writing Length, teleports, the air hook, breaking and mending, and the in-place mass
// write. Through PlaySession (lockstep ticks, Play mode).

namespace Engine {

	namespace {

		constexpr float RopeGravity = 9.81f;

		// Records pair events, joint breaks and rope breaks in the order they arrive.
		class RopeListener final : public IPhysicsEventListener
		{
		public:
			void OnPhysicsEvent(const PhysicsEvent& /*event*/) override {}
			void OnPhysicsJointBreak(const PhysicsJointBreak& jointBreak) override { Log.emplace_back(jointBreak); }
			void OnPhysicsRopeBreak(const PhysicsRopeBreak& ropeBreak) override { Log.emplace_back(ropeBreak); }

			std::vector<std::variant<PhysicsJointBreak, PhysicsRopeBreak>> Log{};
		};

		Scope<PlaySession> StartRopeSession(Test::SceneTestFixture& fixture)
		{
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture));
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			return std::move(*session);
		}

		Entity FindRopeEntity(PlaySession& session, std::string_view path)
		{
			Entity entity = session.GetScene().FindEntityByPath(path);
			REQUIRE(entity.IsValid());
			return entity;
		}

		PhysicsRopeReport GetRope(PlaySession& session, std::string_view path)
		{
			const std::optional<PhysicsRopeReport> report = session.GetPhysics().GetRopeInfo(FindRopeEntity(session, path).GetUUID());
			REQUIRE(report.has_value());
			return *report;
		}

		// A Kinematic 2 m x 1 m x 2 m hoist at (0, 20, 0), its rope's start at its bottom (0, 19.5, 0).
		Entity AddHoist(Scene& scene)
		{
			return Test::AddBoxBody(scene, "Hoist", glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
		}

		// A Dynamic 0.5 m box of `mass` kg at `position`.
		Entity AddRopeLoad(Scene& scene, std::string_view name, const glm::vec3& position, float mass)
		{
			Entity load = Test::AddBoxBody(scene, name, position, glm::vec3(0.25f), BodyType::Dynamic);
			Test::PatchRigidBody(load, [mass](RigidBodyComponent& body)
			{
				body.Mass = mass;
			});
			return load;
		}

		// The hoist's rope to the top of `load` (0.25 m above its centre), `length` long.
		RopeComponent MakeHoistRope(Entity load, float length)
		{
			RopeComponent rope;
			rope.ConnectedBody = load.GetUUID();
			rope.Anchor = glm::vec3(0.0f, -0.5f, 0.0f);
			rope.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f);
			rope.Length = length;
			rope.MassPerMetre = 0.5f;
			return rope;
		}

		void PatchRope(PlaySession& session, std::string_view path, const std::function<void(RopeComponent&)>& patch)
		{
			FindRopeEntity(session, path).Patch<RopeComponent>(patch);
		}

		bool HasRopeDiagnostic(const PlaySession& session)
		{
			const std::span<const PhysicsDiagnostic> diagnostics = session.GetPhysics().GetDiagnostics();
			return std::any_of(diagnostics.begin(), diagnostics.end(), [](const PhysicsDiagnostic& diagnostic)
			{
				return diagnostic.Code == PhysicsRopeInvalidCode;
			});
		}

		uint64_t HashRopePhysics(const PlaySession& session)
		{
			XXH64Hasher hasher(0);
			session.GetPhysics().AppendStateHash(hasher);
			return hasher.Digest();
		}

		// The physics state AppendEntityState gives `entity` under `body`.
		std::vector<std::byte> GetRopeEntityState(const PlaySession& session, UUID entity, FingerprintBody body)
		{
			std::vector<std::byte> bytes;
			session.GetPhysics().AppendEntityState(entity, body, bytes);
			return bytes;
		}

		// `id`'s 8 little-endian bytes, as the world hash writes an owner's id.
		void AppendRopeId(std::vector<std::byte>& bytes, UUID id)
		{
			for (uint32_t shift = 0; shift < 64; shift += 8)
				bytes.push_back(static_cast<std::byte>((id.GetValue() >> shift) & 0xffu));
		}

		// `vector`'s three floats' bits, little endian.
		void AppendRopeVector(std::vector<std::byte>& bytes, const glm::vec3& vector)
		{
			for (const float value : { vector.x, vector.y, vector.z })
			{
				const auto bits = std::bit_cast<uint32_t>(value);
				for (uint32_t shift = 0; shift < 32; shift += 8)
					bytes.push_back(static_cast<std::byte>((bits >> shift) & 0xffu));
			}
		}

		// An air source that samples a Wind as the session would without a source, counting what it is asked.
		class WindAirSource final : public IPhysicsAirSource
		{
		public:
			explicit WindAirSource(const WindComponent& wind, bool still)
				: m_Wind(wind), m_Still(still)
			{
			}

			void SampleAir(std::span<const glm::dvec3> points, double time, std::span<glm::dvec3> velocities) const override
			{
				++Calls;
				Points = points.size();
				LastTime = time;
				for (size_t index = 0; index < points.size(); ++index)
					velocities[index] = m_Still ? glm::dvec3(0.0) : SampleWind(m_Wind, points[index], time);
			}

			mutable uint32_t Calls = 0;
			mutable size_t Points = 0;
			mutable double LastTime = 0.0;
		private:
			WindComponent m_Wind{};
			bool m_Still = false;
		};

	}

	TEST_SUITE("Scene")
	{
		// Decision 3I: the composition's reasons in their order, each its Subject, on the Rope; a rope whose ConnectedBody is
		// disabled is creatable with its end absent, and none is raised for it.
		TEST_CASE("PhysicsRopes: each rope that cannot be made gets one PHYSICS_ROPE_INVALID naming its reason")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(2.0f, 0.1f, 0.1f), std::nullopt);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 5.0f, 0.0f), 10.0f);
			Entity character = scene.CreateEntity("Character");
			character.AddComponent<CharacterControllerComponent>();
			Entity flat = scene.CreateEntity("Flat");
			flat.AddComponent<RigidBody2DComponent>();
			Entity away = AddRopeLoad(scene, "Away", glm::vec3(4.0f, 5.0f, 0.0f), 10.0f);
			away.SetActive(false);

			const auto addRope = [&scene](std::string_view name, Entity parent, const RopeComponent& rope)
			{
				Entity entity = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
				entity.AddComponent<RopeComponent>(rope);
				return entity.GetUUID();
			};
			const auto to = [](UUID connected)
			{
				return RopeComponent{ .ConnectedBody = connected };
			};
			std::map<UUID, std::string> expected;
			expected[addRope("Loose", Entity(), RopeComponent{})] = "body";
			expected[addRope("OnCharacter", character, RopeComponent{})] = "character";
			expected[addRope("OnFlat", flat, RopeComponent{})] = "2d";
			expected[addRope("Dangling", load, to(UUID(0x1234u)))] = "connected";
			expected[addRope("ToCharacter", load, to(character.GetUUID()))] = "character";
			expected[addRope("ToFlat", load, to(flat.GetUUID()))] = "2d";
			expected[addRope("Same", load, to(load.GetUUID()))] = "same";
			expected[addRope("Long", load, RopeComponent{ .ConnectedBody = beam.GetUUID(), .Length = 200.0f })] = "length";
			expected[addRope("Crossed", load, RopeComponent{ .ConnectedBody = beam.GetUUID(), .MinLength = 20.0f, .MaxLength = 10.0f })] = "length";
			const UUID good = addRope("Good", load, to(beam.GetUUID()));
			const UUID free = addRope("Free", load, RopeComponent{ .Attached = false });
			const UUID absent = addRope("ToAway", load, to(away.GetUUID()));

			const PhysicsRopeComposition composition = ComposePhysicsRopes(scene, ComposePhysicsBodies(scene, PhysicsLayerTable{}));
			std::map<UUID, std::string> subjects;
			for (const PhysicsDiagnostic& diagnostic : composition.Diagnostics)
			{
				CHECK(diagnostic.Code == PhysicsRopeInvalidCode);
				CHECK(diagnostic.Severity == DiagnosticSeverity::Error);
				CHECK(diagnostic.Component == "Rope");
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(subjects.emplace(diagnostic.Entity, diagnostic.Subject).second);
			}
			CHECK(subjects == expected);
			std::map<UUID, PhysicsRopePlan> plans;
			for (const PhysicsRopePlan& plan : composition.Ropes)
				plans.emplace(plan.Entity, plan);
			CHECK(plans.size() == expected.size() + 3);
			for (const auto& [entity, subject] : expected)
				CHECK_FALSE(plans.at(entity).IsCreatable);
			CHECK(plans.at(good).IsCreatable);
			CHECK(plans.at(good).Body == load.GetUUID());
			CHECK(plans.at(good).End == PhysicsRopeEnd::Body);
			CHECK(plans.at(good).Connected == beam.GetUUID());
			CHECK(plans.at(good).ConnectedOrigin == PhysicsBodyOrigin::ImplicitStatic);
			CHECK(plans.at(free).IsCreatable);
			CHECK(plans.at(free).End == PhysicsRopeEnd::World);
			CHECK(plans.at(absent).IsCreatable);
			CHECK(plans.at(absent).End == PhysicsRopeEnd::Absent);

			// The session raises each once and makes none of them; the good, free and absent ones are in force.
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_ROPE_INVALID");
			Scope<PlaySession> session = StartRopeSession(fixture);
			Test::RunTicks(*session, 2);
			std::map<UUID, std::string> raised;
			for (const PhysicsDiagnostic& diagnostic : session->GetPhysics().GetDiagnostics())
			{
				if (diagnostic.Code == PhysicsRopeInvalidCode)
					CHECK(raised.emplace(diagnostic.Entity, diagnostic.Subject).second);
			}
			CHECK(raised == expected);
			for (const auto& [entity, subject] : expected)
				CHECK_FALSE(session->GetPhysics().GetRopeInfo(entity)->Created);
			for (const UUID entity : { good, free, absent })
				CHECK(session->GetPhysics().GetRopeInfo(entity)->Created);
			CHECK(session->GetPhysics().GetRopeInfo(good)->Attached);
			CHECK_FALSE(session->GetPhysics().GetRopeInfo(free)->Attached);
			CHECK_FALSE(session->GetPhysics().GetRopeInfo(absent)->Attached);
		}

		// Decision 3F: a body made again (a RigidBody change) keeps its ropes: the world frees the rope's end with the old body
		// and the session re-targets it to the new one where it was, so the cable, its length and the winch's speed are kept; an
		// Anchor written in play forms the start again where it names, under the attach rule.
		TEST_CASE("PhysicsRopes: a rope keeps its cable when its body is created again")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			RopeComponent rope = MakeHoistRope(load, 10.0f);
			rope.WinchSpeed = 0.5f;
			rope.MaxLength = 30.0f;
			hoist.AddComponent<RopeComponent>(rope);
			Scope<PlaySession> session = StartRopeSession(fixture);
			PhysicsSystem& physics = session->GetPhysics();
			Test::RunTicks(*session, 60);
			const PhysicsRopeReport before = GetRope(*session, "/Hoist");
			REQUIRE(before.Created);
			REQUIRE(before.Attached);
			REQUIRE(before.WinchSpeed > 0.4f);

			for (const std::string_view path : { std::string_view("/Load"), std::string_view("/Hoist") })
			{
				CAPTURE(path);
				const UUID id = FindRopeEntity(*session, path).GetUUID();
				const BodyHandle handle = physics.GetBodyInfo(id)->Handle;
				Test::PatchRigidBody(FindRopeEntity(*session, path), [](RigidBodyComponent& body)
				{
					body.Friction = 0.7f;
				});
				physics.SynchronizeBodies();
				CHECK(physics.GetBodyInfo(id)->Handle != handle);
				const PhysicsRopeReport after = GetRope(*session, "/Hoist");
				CHECK(after.Created);
				CHECK(after.Attached);
				CHECK(after.Points == before.Points);
				CHECK(after.WinchSpeed == before.WinchSpeed);
				CHECK(after.Length == before.Length);
			}
			Test::RunTicks(*session, 30);
			const PhysicsRopeReport stepped = GetRope(*session, "/Hoist");
			CHECK(stepped.Tension > 0.5f * 50.0f * RopeGravity);
			CHECK(stepped.Length > before.Length);

			// A kept anchor formed again in play (the W70.3 session review's finding 3): with the winch stopped, the Anchor written
			// 1.5 m aside (beyond a link of the cable, so the start is elsewhere) moves the start there and forms the cable again
			// under the attach rule, Length the larger of itself and the path it attaches.
			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.WinchSpeed = 0.0f;
			});
			Test::RunTicks(*session, 60);
			const PhysicsRopeReport stopped = GetRope(*session, "/Hoist");
			REQUIRE(stopped.WinchSpeed == 0.0f);
			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.Anchor = glm::vec3(1.5f, -0.5f, 0.0f);
			});
			session->Tick();
			const PhysicsRopeReport moved = GetRope(*session, "/Hoist");
			CHECK(moved.Created);
			CHECK(moved.Attached);
			CHECK(glm::length(moved.Start.Position - glm::vec3(1.5f, 19.5f, 0.0f)) < 1.0e-3f);
			const float attached = std::max(stopped.Length, glm::length(stopped.End.Position - glm::vec3(1.5f, 19.5f, 0.0f)));
			CHECK(moved.Length == doctest::Approx(attached).epsilon(1.0e-4));
			CHECK(moved.Length > stopped.Length);
			CHECK(FindRopeEntity(*session, "/Hoist").GetComponent<RopeComponent>().Length == moved.Length);
		}

		// M71's contract for a later part at M70's merge (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md
		// decision 3B; Docs/Decisions/0094-m70-ropes.md decision 3G): the rope part is one appender over the sink, called by the
		// world hash's part loop and by AppendEntityState. The hoist holds the rope: its Full state is its body's part, then the
		// rope part (its kept anchors first) without its id; the world hash is the bodies' parts and then the rope part, each
		// after its owner's id; its Pose state is its body's pose, then the cable's anchor (the grid point at the origin) and
		// its points as physics.ropeInfo reads them; its None state is empty. The load holds no rope, so its state is its body's.
		TEST_CASE("PhysicsRopes: the rope part reaches its owner's fingerprint and the world hash's bytes are the sink's")
		{
			constexpr size_t BodyPartBytes = 53; // position, rotation, both velocities and the sleep flag
			constexpr size_t BodyPoseBytes = 28; // position and rotation
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			RopeComponent rope = MakeHoistRope(load, 10.0f);
			rope.WinchSpeed = 0.5f;
			rope.MaxLength = 30.0f;
			hoist.AddComponent<RopeComponent>(rope);
			Scope<PlaySession> session = StartRopeSession(fixture);
			Test::RunTicks(*session, 60);
			const UUID hoistId = FindRopeEntity(*session, "/Hoist").GetUUID();
			const UUID loadId = FindRopeEntity(*session, "/Load").GetUUID();
			const PhysicsRopeReport report = GetRope(*session, "/Hoist");
			REQUIRE(report.Created);
			REQUIRE(report.Points.size() >= 2);

			const std::vector<std::byte> hoistFull = GetRopeEntityState(*session, hoistId, FingerprintBody::Full);
			const std::vector<std::byte> loadFull = GetRopeEntityState(*session, loadId, FingerprintBody::Full);
			REQUIRE(hoistFull.size() > BodyPartBytes + 24);
			CHECK(loadFull.size() == BodyPartBytes);
			// The rope part starts with its kept start and end anchors.
			std::vector<std::byte> anchors;
			AppendRopeVector(anchors, glm::vec3(0.0f, -0.5f, 0.0f));
			AppendRopeVector(anchors, glm::vec3(0.0f, 0.25f, 0.0f));
			CHECK(std::vector<std::byte>(hoistFull.begin() + BodyPartBytes, hoistFull.begin() + BodyPartBytes + 24) == anchors);

			// The world hash's physics bytes: the bodies' parts (Hoist, Load), then the rope part, each after its owner's id.
			std::vector<std::byte> expected;
			AppendRopeId(expected, hoistId);
			expected.insert(expected.end(), hoistFull.begin(), hoistFull.begin() + BodyPartBytes);
			AppendRopeId(expected, loadId);
			expected.insert(expected.end(), loadFull.begin(), loadFull.end());
			AppendRopeId(expected, hoistId);
			expected.insert(expected.end(), hoistFull.begin() + BodyPartBytes, hoistFull.end());
			CHECK(XXH64(std::span<const std::byte>(expected)) == HashRopePhysics(*session));

			// Pose: the body's pose, then the cable's anchor and its points, nothing else.
			const std::vector<std::byte> hoistPose = GetRopeEntityState(*session, hoistId, FingerprintBody::Pose);
			REQUIRE(hoistPose.size() == BodyPoseBytes + 12 * (1 + report.Points.size()));
			CHECK(std::vector<std::byte>(hoistPose.begin(), hoistPose.begin() + BodyPoseBytes) == std::vector<std::byte>(hoistFull.begin(), hoistFull.begin() + BodyPoseBytes));
			std::vector<std::byte> cable;
			AppendRopeVector(cable, glm::vec3(0.0f));
			for (const glm::vec3& point : report.Points)
				AppendRopeVector(cable, point);
			CHECK(std::vector<std::byte>(hoistPose.begin() + BodyPoseBytes, hoistPose.end()) == cable);
			CHECK(GetRopeEntityState(*session, hoistId, FingerprintBody::None).empty());

			// The cable's motion reaches both: the winch pays out and the load sinks.
			Test::RunTicks(*session, 30);
			CHECK(GetRopeEntityState(*session, hoistId, FingerprintBody::Pose) != hoistPose);
			CHECK(GetRopeEntityState(*session, hoistId, FingerprintBody::Full) != hoistFull);
		}

		// Decision 3E: a connected entity leaving play (disabled, then destroyed) frees the end, with no diagnostic and no break;
		// its return attaches it again. A rope whose end hangs free when its named entity is destroyed stays in force, unflagged.
		TEST_CASE("PhysicsRopes: an end entity leaving play frees the end without a break")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			RopeComponent rope = MakeHoistRope(load, 10.0f);
			rope.BreakForce = 1.0e5f;
			hoist.AddComponent<RopeComponent>(rope);
			// A second rope whose end hangs free (Attached false) from the start, naming a crate.
			Entity post = Test::AddBoxBody(scene, "Post", glm::vec3(10.0f, 20.0f, 0.0f), glm::vec3(0.5f), BodyType::Kinematic);
			Entity crate = AddRopeLoad(scene, "Crate", glm::vec3(10.0f, 9.25f, 0.0f), 50.0f);
			RopeComponent free = MakeHoistRope(crate, 10.0f);
			free.Attached = false;
			post.AddComponent<RopeComponent>(free);
			Scope<PlaySession> session = StartRopeSession(fixture);
			RopeListener listener;
			session->GetPhysics().SetEventListener(&listener);
			Test::RunTicks(*session, 30);
			REQUIRE(GetRope(*session, "/Hoist").Attached);

			// The free rope's named entity destroyed: its rope stays in force, its end still free, with no diagnostic.
			session->GetScene().DestroyEntity(FindRopeEntity(*session, "/Crate"));
			Test::RunTicks(*session, 2);
			const PhysicsRopeReport loose = GetRope(*session, "/Post");
			CHECK(loose.Created);
			CHECK_FALSE(loose.Attached);
			CHECK_FALSE(HasRopeDiagnostic(*session));

			FindRopeEntity(*session, "/Load").SetActive(false);
			Test::RunTicks(*session, 2);
			PhysicsRopeReport report = GetRope(*session, "/Hoist");
			CHECK(report.Created);
			CHECK_FALSE(report.Attached);
			CHECK_FALSE(report.Broken);
			CHECK_FALSE(report.Connected.IsValid());

			FindRopeEntity(*session, "/Load").SetActive(true);
			Test::RunTicks(*session, 2);
			report = GetRope(*session, "/Hoist");
			CHECK(report.Attached);
			CHECK(report.Connected == FindRopeEntity(*session, "/Load").GetUUID());

			session->GetScene().DestroyEntity(FindRopeEntity(*session, "/Load"));
			Test::RunTicks(*session, 2);
			report = GetRope(*session, "/Hoist");
			CHECK(report.Created);
			CHECK_FALSE(report.Attached);
			CHECK_FALSE(report.Broken);
			CHECK(listener.Log.empty());
			CHECK_FALSE(HasRopeDiagnostic(*session));
		}

		// Decision 3E's attach rule: a rope attached across a path longer than its Length lengthens to the path (written into the
		// component, at most MaxLength), so the load at rest stays at rest.
		TEST_CASE("PhysicsRopes: attaching a rope longer than its path never yanks")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(8.0f, 0.25f, 0.0f), 50.0f);
			RopeComponent rope = MakeHoistRope(load, 5.0f);
			rope.Attached = false;
			hoist.AddComponent<RopeComponent>(rope);
			Scope<PlaySession> session = StartRopeSession(fixture);
			PhysicsSystem& physics = session->GetPhysics();
			Test::RunTicks(*session, 60);
			REQUIRE_FALSE(GetRope(*session, "/Hoist").Attached);
			const float path = glm::length(glm::vec3(8.0f, 0.5f, 0.0f) - glm::vec3(0.0f, 19.5f, 0.0f));

			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.Attached = true;
			});
			Test::RunTicks(*session, 1);
			const PhysicsRopeReport report = GetRope(*session, "/Hoist");
			CHECK(report.Attached);
			CHECK(report.Length == doctest::Approx(path).epsilon(1.0e-3));
			CHECK(FindRopeEntity(*session, "/Hoist").GetComponent<RopeComponent>().Length == report.Length);
			Test::RunTicks(*session, 30);
			const UUID id = FindRopeEntity(*session, "/Load").GetUUID();
			CHECK(glm::length(physics.GetBodyInfo(id)->LinearVelocity) < 0.05f);
			CHECK(glm::length(Test::GetWorldPosition(*session, "/Load") - glm::vec3(8.0f, 0.25f, 0.0f)) < 0.02f);
		}

		// Decision 3F, PreStep's item 4d: the winch ramps to WinchSpeed, writes Length into the component each tick, and stops at
		// MaxLength paying out and at MinLength reeling in.
		TEST_CASE("PhysicsRopes: the winch writes Length each tick and stops at MinLength and MaxLength")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			RopeComponent rope = MakeHoistRope(load, 10.0f);
			rope.MinLength = 9.0f;
			rope.MaxLength = 11.0f;
			rope.WinchSpeed = 1.0f;
			rope.WinchAcceleration = 10.0f;
			hoist.AddComponent<RopeComponent>(rope);
			Scope<PlaySession> session = StartRopeSession(fixture);
			const auto length = [&session]()
			{
				return FindRopeEntity(*session, "/Hoist").GetComponent<RopeComponent>().Length;
			};
			float last = length();
			for (int tick = 0; tick < 30; ++tick)
			{
				session->Tick();
				const float now = length();
				CHECK(now > last);
				CHECK(now == GetRope(*session, "/Hoist").Length);
				last = now;
			}
			Test::RunTicks(*session, 120);
			CHECK(length() == 11.0f);
			CHECK(GetRope(*session, "/Hoist").WinchSpeed == 0.0f);

			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.WinchSpeed = -1.0f;
			});
			Test::RunTicks(*session, 240);
			CHECK(length() == 9.0f);
			CHECK(GetRope(*session, "/Hoist").WinchSpeed == 0.0f);
		}

		// The W70.3 session review's finding 1: a Length that leaves [MinLength, MaxLength] in play composes the plan again, so the
		// rope goes out of force with PHYSICS_ROPE_INVALID's "length" (not the "refused" of a world that cannot take it), and a
		// Length brought back within it composes it again, so the rope is in force again; a rope authored outside its range
		// comes into force when its Length is brought within it.
		TEST_CASE("PhysicsRopes: a Length written outside its range in play takes the rope out of force with PHYSICS_ROPE_INVALID's length, and brought back it is in force again")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			RopeComponent rope = MakeHoistRope(load, 10.0f);
			rope.MinLength = 5.0f;
			rope.MaxLength = 20.0f;
			hoist.AddComponent<RopeComponent>(rope);
			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(5.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.1f, 0.1f), std::nullopt);
			Entity other = AddRopeLoad(scene, "Other", glm::vec3(5.0f, 15.0f, 0.0f), 10.0f);
			RopeComponent authored = MakeHoistRope(other, 30.0f);
			authored.Anchor = glm::vec3(0.0f, -0.1f, 0.0f);
			authored.MaxLength = 20.0f;
			beam.AddComponent<RopeComponent>(authored);
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_ROPE_INVALID");
			Scope<PlaySession> session = StartRopeSession(fixture);
			const auto subjects = [&session](std::string_view path)
			{
				const UUID entity = FindRopeEntity(*session, path).GetUUID();
				std::vector<std::string> result;
				for (const PhysicsDiagnostic& diagnostic : session->GetPhysics().GetDiagnostics())
				{
					if (diagnostic.Code == PhysicsRopeInvalidCode && diagnostic.Entity == entity)
						result.push_back(diagnostic.Subject);
				}
				return result;
			};
			Test::RunTicks(*session, 10);
			REQUIRE(GetRope(*session, "/Hoist").Created);
			REQUIRE(subjects("/Hoist").empty());
			CHECK_FALSE(GetRope(*session, "/Beam").Created);
			CHECK(subjects("/Beam") == std::vector<std::string>{ "length" });

			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.Length = 25.0f;
			});
			PatchRope(*session, "/Beam", [](RopeComponent& written)
			{
				written.Length = 6.0f;
			});
			session->Tick();
			CHECK_FALSE(GetRope(*session, "/Hoist").Created);
			CHECK(subjects("/Hoist") == std::vector<std::string>{ "length" });
			CHECK(GetRope(*session, "/Beam").Created);
			CHECK(GetRope(*session, "/Beam").Attached);

			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.Length = 10.0f;
			});
			Test::RunTicks(*session, 30);
			const PhysicsRopeReport back = GetRope(*session, "/Hoist");
			CHECK(back.Created);
			CHECK(back.Attached);
			CHECK(back.Tension > 0.5f * 50.0f * RopeGravity);
			CHECK(subjects("/Hoist") == std::vector<std::string>{ "length" });
		}

		// The W70.3 session review's finding 8: a hoist whose RigidBody names an undeclared Layer and whose Rope names an undeclared
		// CollisionLayer raises PHYSICS_UNKNOWN_LAYER on each component, the rope's not taken for a duplicate of the body's.
		TEST_CASE("PhysicsRopes: a rope's unknown CollisionLayer is raised beside its body's unknown Layer")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Test::PatchRigidBody(hoist, [](RigidBodyComponent& body)
			{
				body.Layer = "Elsewhere";
			});
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			RopeComponent rope = MakeHoistRope(load, 10.0f);
			rope.CollisionLayer = "Nowhere";
			hoist.AddComponent<RopeComponent>(rope);
			const Test::ExpectLog unknown(LogLevel::Error, PhysicsUnknownLayerCode);
			Scope<PlaySession> session = StartRopeSession(fixture);
			Test::RunTicks(*session, 2);
			std::vector<std::string> components;
			for (const PhysicsDiagnostic& diagnostic : session->GetPhysics().GetDiagnostics())
			{
				if (diagnostic.Code == PhysicsUnknownLayerCode && diagnostic.Entity == hoist.GetUUID())
					components.push_back(diagnostic.Component + "." + diagnostic.Field);
			}
			std::sort(components.begin(), components.end());
			CHECK(components == std::vector<std::string>{ "RigidBody.Layer", "Rope.CollisionLayer" });
			CHECK(GetRope(*session, "/Hoist").Created);
		}

		// §9.3's teleports through the session: a load teleported away re-forms its cable at rest between where the ends are now,
		// so the cable does not whip after it.
		TEST_CASE("PhysicsRopes: an end teleported re-forms the cable at rest")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			Test::PatchRigidBody(load, [](RigidBodyComponent& body)
			{
				body.InitialLinearVelocity = glm::vec3(3.0f, 0.0f, 0.0f);
			});
			hoist.AddComponent<RopeComponent>(MakeHoistRope(load, 10.0f));
			Scope<PlaySession> session = StartRopeSession(fixture);
			PhysicsSystem& physics = session->GetPhysics();
			Test::RunTicks(*session, 45);
			const UUID id = FindRopeEntity(*session, "/Load").GetUUID();
			REQUIRE(physics.Teleport(id, glm::vec3(6.0f, 12.0f, 0.0f), std::nullopt).has_value());
			REQUIRE(physics.SetLinearVelocity(id, glm::vec3(0.0f)).has_value());
			session->Tick();
			const PhysicsRopeReport first = GetRope(*session, "/Hoist");
			session->Tick();
			const PhysicsRopeReport second = GetRope(*session, "/Hoist");
			REQUIRE(first.Points.size() == second.Points.size());
			CHECK(glm::length(first.Points.front() - glm::vec3(0.0f, 19.5f, 0.0f)) < 0.01f);
			CHECK(glm::length(first.Points.back() - first.End.Position) < 0.05f);
			float largest = 0.0f;
			for (size_t index = 0; index < first.Points.size(); ++index)
				largest = std::max(largest, glm::length(second.Points[index] - first.Points[index]));
			CAPTURE(largest);
			CHECK(largest < 0.02f);
		}

		// Decision 3F, the air hook: a source is asked once a tick for every cable point at the tick's world time; without one the
		// scene's Wind is the air, bit for bit what a source sampling that Wind gives; a still source holds the cable still.
		TEST_CASE("PhysicsRopes: the air source reaches every cable point, and without one the scene's Wind does")
		{
			const WindComponent wind{ .Direction = glm::vec3(1.0f, 0.0f, 0.0f), .Strength = 10.0f, .GustStrength = 2.0f };
			// The free end's x after 240 ticks and the physics hash, with the scene's Wind and the source `source` (none: null).
			const auto run = [&wind](WindAirSource* source)
			{
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				Entity hoist = AddHoist(scene);
				hoist.AddComponent<RopeComponent>(RopeComponent{ .Attached = false, .Length = 10.0f, .DragCoefficient = 2.0f });
				scene.CreateEntity("Wind").AddComponent<WindComponent>(wind);
				Scope<PlaySession> session = StartRopeSession(fixture);
				session->GetPhysics().SetAirSource(source);
				Test::RunTicks(*session, 240);
				const PhysicsRopeReport report = GetRope(*session, "/Hoist");
				if (source != nullptr)
				{
					CHECK(source->Calls == 240);
					CHECK(source->Points == report.Points.size());
					CHECK(source->LastTime == doctest::Approx(239.0 / 60.0));
				}
				session->GetPhysics().SetAirSource(nullptr);
				return std::make_pair(report.End.Position.x, HashRopePhysics(*session));
			};
			const std::pair<float, uint64_t> blown = run(nullptr);
			WindAirSource sampled(wind, false);
			const std::pair<float, uint64_t> sampledRun = run(&sampled);
			WindAirSource still(wind, true);
			const std::pair<float, uint64_t> stillRun = run(&still);
			CAPTURE(blown.first);
			CAPTURE(stillRun.first);
			CHECK(blown.first > 0.5f);
			CHECK(sampledRun.second == blown.second);
			CHECK(std::abs(stillRun.first) < 0.01f);
			CHECK(stillRun.second != blown.second);
		}

		// Decision 3E: a rope above its BreakForce lets go of its end at the step that measured it; the session writes Broken and
		// dispatches its break after that PostStep's joint breaks; Broken written false (BreakForce 0 with it) attaches it again
		// under the attach rule, and written true again lets go without a break.
		TEST_CASE("PhysicsSystem: a broken rope writes Broken, its break reaches the listener after the joint breaks, and Broken written false mends it")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity welded = AddRopeLoad(scene, "Welded", glm::vec3(5.0f, 10.0f, 0.0f), 10.0f);
			welded.AddComponent<FixedJointComponent>(FixedJointComponent{ .Anchor = glm::vec3(0.0f, 1.0f, 0.0f), .BreakForce = 100.0f });
			Entity hoist = AddHoist(scene);
			Entity load = AddRopeLoad(scene, "Load", glm::vec3(0.0f, 9.25f, 0.0f), 50.0f);
			for (Entity falling : { welded, load })
			{
				Test::PatchRigidBody(falling, [](RigidBodyComponent& body)
				{
					body.InitialLinearVelocity = glm::vec3(0.0f, -5.0f, 0.0f);
				});
			}
			RopeComponent rope = MakeHoistRope(load, 10.0f);
			rope.BreakForce = 100.0f;
			hoist.AddComponent<RopeComponent>(rope);
			Scope<PlaySession> session = StartRopeSession(fixture);
			RopeListener listener;
			session->GetPhysics().SetEventListener(&listener);
			session->Tick();
			REQUIRE(listener.Log.size() == 2);
			const PhysicsJointBreak* jointBreak = std::get_if<PhysicsJointBreak>(&listener.Log[0]);
			const PhysicsRopeBreak* ropeBreak = std::get_if<PhysicsRopeBreak>(&listener.Log[1]);
			REQUIRE(jointBreak != nullptr);
			REQUIRE(ropeBreak != nullptr);
			CHECK(jointBreak->Tick == ropeBreak->Tick);
			CHECK(ropeBreak->Rope == FindRopeEntity(*session, "/Hoist").GetUUID());
			CHECK(ropeBreak->Tension > 100.0f);
			CHECK(session->GetPhysics().GetLastRopeBreaks().size() == 1);
			CHECK(FindRopeEntity(*session, "/Hoist").GetComponent<RopeComponent>().Broken);
			PhysicsRopeReport report = GetRope(*session, "/Hoist");
			CHECK(report.Broken);
			CHECK(report.Created);
			CHECK_FALSE(report.Attached);
			// The end hangs free by Broken, and Connected names the body it would hold (the W70.3 session review's finding 2).
			CHECK(report.Connected == FindRopeEntity(*session, "/Load").GetUUID());

			// The cable hangs from its start while the load falls away; written back, the rope reaches the load again.
			Test::RunTicks(*session, 20);
			CHECK(session->GetPhysics().GetLastRopeBreaks().empty());
			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.Broken = false;
				written.BreakForce = 0.0f;
			});
			session->Tick();
			report = GetRope(*session, "/Hoist");
			CHECK(report.Attached);
			CHECK_FALSE(report.Broken);
			CHECK(report.Length > 10.0f);
			CHECK(listener.Log.size() == 2);

			// Broken written true lets go without a break: no event (the W70.3 session review's finding 3).
			PatchRope(*session, "/Hoist", [](RopeComponent& written)
			{
				written.Broken = true;
			});
			session->Tick();
			report = GetRope(*session, "/Hoist");
			CHECK_FALSE(report.Attached);
			CHECK(report.Broken);
			CHECK(listener.Log.size() == 2);
			CHECK(session->GetPhysics().GetLastRopeBreaks().empty());
		}

		// Decision 3H: the bucket filling in the lake. A Dynamic body whose RigidBody.Mass is written every tick keeps its body
		// (its handle), its joint and its rope, and the rope carries the new mass.
		TEST_CASE("PhysicsSystem: a Dynamic body's Mass written every tick keeps its body, joints and ropes")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = AddHoist(scene);
			Entity bucket = AddRopeLoad(scene, "Bucket", glm::vec3(0.0f, 9.25f, 0.0f), 100.0f);
			Entity tag = AddRopeLoad(scene, "Tag", glm::vec3(0.0f, 8.0f, 0.0f), 1.0f);
			tag.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = bucket.GetUUID(),
				.Anchor = glm::vec3(0.0f, 0.25f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, -0.25f, 0.0f),
				.MinDistance = 0.0f,
				.MaxDistance = 0.75f });
			hoist.AddComponent<RopeComponent>(MakeHoistRope(bucket, 10.0f));
			Scope<PlaySession> session = StartRopeSession(fixture);
			PhysicsSystem& physics = session->GetPhysics();
			Test::RunTicks(*session, 60);
			const UUID id = FindRopeEntity(*session, "/Bucket").GetUUID();
			const BodyHandle handle = physics.GetBodyInfo(id)->Handle;
			for (int tick = 1; tick <= 50; ++tick)
			{
				Test::PatchRigidBody(FindRopeEntity(*session, "/Bucket"), [tick](RigidBodyComponent& body)
				{
					body.Mass = 100.0f + 10.0f * static_cast<float>(tick);
				});
				session->Tick();
				CHECK(physics.GetBodyInfo(id)->Handle == handle);
				CHECK(physics.GetJointInfo(FindRopeEntity(*session, "/Tag").GetUUID())->Created);
				const PhysicsRopeReport report = GetRope(*session, "/Hoist");
				CHECK(report.Created);
				CHECK(report.Attached);
			}
			Test::RunTicks(*session, 240);
			// The start holds the 600 kg bucket, the 1 kg tag and the 5 kg cable.
			const float expected = (600.0f + 1.0f + 0.5f * 10.0f) * RopeGravity;
			CHECK(GetRope(*session, "/Hoist").Tension == doctest::Approx(expected).epsilon(0.03));
		}
	}

}
