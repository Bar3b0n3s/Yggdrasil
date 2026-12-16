#include "TestsPCH.h"

#include "Engine/Scene/PhysicsStateSink.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Core/Hash.h"
#include "Engine/Scene/Components/BoxCollider2DComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/RigidBody2DComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/VehicleWheelComponent.h"
#include "Engine/Scene/Components/WheeledVehicleComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Physics2DSystem.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

// The per-owner physics appenders through PhysicsStateSink (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md
// decision 3B): the world hash's physics bytes are the parts' in part order and owner order, each owner's id written by the
// sink in the world hash only; an entity's state (an entity fingerprint's body part) is its own parts without its id.
// Byte identity with the hash before M71 is proved by every committed constant and replay (§9.7).

namespace Engine {

	namespace {

		constexpr AssetHandle SinkFoliageHandle{ 0xf011a6e000000071ull };
		// The sizes of the parts without their owner's id: a body (pose 28, velocities 24, sleep 1), a character (the same and
		// its air momentum), a joint's two kept frames, a placed wheel's authored pose, a foliage body (cell 8, pose 28), a 2D
		// body (pose 12, velocities 12, sleep 1).
		constexpr size_t BodyPartBytes = 53;
		constexpr size_t CharacterPartBytes = 65;
		constexpr size_t JointPartBytes = 72;
		constexpr size_t WheelPosePartBytes = 28;
		constexpr size_t FoliageBodyPartBytes = 36;
		constexpr size_t Body2DPartBytes = 25;
		constexpr size_t PoseBytes = 28;

		void AppendId(std::vector<std::byte>& bytes, UUID id)
		{
			for (uint32_t shift = 0; shift < 64; shift += 8)
				bytes.push_back(static_cast<std::byte>((id.GetValue() >> shift) & 0xffu));
		}

		void AppendBits(std::vector<std::byte>& bytes, float value)
		{
			const auto bits = std::bit_cast<uint32_t>(value);
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(static_cast<std::byte>((bits >> shift) & 0xffu));
		}

		void Append(std::vector<std::byte>& bytes, std::span<const std::byte> part)
		{
			bytes.insert(bytes.end(), part.begin(), part.end());
		}

		// A scene with every part: a ground and a box (bodies), a door on a hinge (a body and a joint), a buggy (a body, a
		// vehicle and four placed wheels), a player (a character) and a meadow of trunks (foliage bodies in two cells).
		struct EveryPartScene
		{
			Test::SceneTestFixture Fixture{};
			Test::InMemoryAssetManager Assets{};
			Scope<PlaySession> Session{};
			UUID Ground, Box, Door, Buggy, Player, Meadow;
			std::array<UUID, 4> Wheels{};
		};

		void BuildEveryPartScene(EveryPartScene& setup)
		{
			Scene& scene = setup.Fixture.GetScene();
			setup.Ground = Test::AddGround(scene).GetUUID();
			setup.Box = Test::AddBoxBody(scene, "Box", glm::vec3(-6.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(6.0f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f), .Axis = glm::vec3(0.0f, 1.0f, 0.0f) });
			setup.Door = door.GetUUID();
			Entity buggy = Test::AddBoxBody(scene, "Buggy", glm::vec3(0.0f, 0.8f, 12.0f), glm::vec3(0.9f, 0.25f, 2.0f), BodyType::Dynamic);
			Test::PatchRigidBody(buggy, [](RigidBodyComponent& rigidBody)
			{
				rigidBody.Mass = 1200.0f;
			});
			constexpr std::array<std::string_view, 4> WheelNames = { "FL", "FR", "RL", "RR" };
			for (size_t index = 0; index < WheelNames.size(); ++index)
			{
				const bool front = index < 2;
				Entity wheel = scene.CreateEntity(WheelNames[index], buggy);
				wheel.Patch<TransformComponent>([index, front](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(index % 2 == 0 ? -0.9f : 0.9f, -0.5f, front ? -1.4f : 1.4f);
				});
				wheel.AddComponent<VehicleWheelComponent>(VehicleWheelComponent{ .Radius = 0.4f, .Width = 0.3f });
				setup.Wheels[index] = wheel.GetUUID();
			}
			WheeledVehicleComponent vehicle;
			vehicle.Differentials = { VehicleDifferential{ .LeftWheel = setup.Wheels[2], .RightWheel = setup.Wheels[3] } };
			buggy.AddComponent<WheeledVehicleComponent>(vehicle);
			setup.Buggy = buggy.GetUUID();
			Entity player = scene.CreateEntity("Player");
			player.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.1f, -10.0f);
			});
			player.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
			setup.Player = player.GetUUID();

			Ref<FoliageData> data = CreateRef<FoliageData>();
			FoliageInstance near;
			near.Position = glm::vec3(5.0f, 0.0f, 5.0f);
			FoliageInstance far;
			far.Position = glm::vec3(40.0f, 0.0f, 5.0f);
			data->Layers = { { near, far } };
			CanonicalizeFoliageData(*data);
			setup.Assets.Publish(SinkFoliageHandle, data, "Assets/Terrain/Sink.foliage");
			Entity meadow = scene.CreateEntity("Meadow");
			meadow.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(20.0f, 0.0f, -40.0f);
			});
			meadow.AddComponent<TerrainComponent>();
			FoliageLayer trunks;
			trunks.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			trunks.Collider = FoliageCollider::Capsule;
			trunks.ColliderRadius = 0.5f;
			trunks.ColliderHeight = 4.0f;
			trunks.ColliderOffset = glm::vec3(0.0f, 2.0f, 0.0f);
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(SinkFoliageHandle);
			foliage.Layers = { trunks };
			meadow.AddComponent<FoliageComponent>(foliage);
			setup.Meadow = meadow.GetUUID();

			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(setup.Fixture);
			specification.Assets = &setup.Assets;
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(setup.Fixture, specification);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			setup.Session = std::move(*session);
			Test::RunTicks(*setup.Session, 20);
		}

		std::vector<std::byte> GetEntityState(const PhysicsSystem& physics, UUID entity, FingerprintBody body)
		{
			std::vector<std::byte> bytes;
			physics.AppendEntityState(entity, body, bytes);
			return bytes;
		}

		uint64_t HashPhysics(const PhysicsSystem& physics)
		{
			XXH64Hasher hasher(0);
			physics.AppendStateHash(hasher);
			return hasher.Digest();
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("PhysicsSystem: the world hash's physics bytes are the per-owner parts' through the sink")
		{
			EveryPartScene setup;
			BuildEveryPartScene(setup);
			const PhysicsSystem& physics = setup.Session->GetPhysics();
			const auto full = [&physics](UUID entity)
			{
				return GetEntityState(physics, entity, FingerprintBody::Full);
			};
			const std::vector<std::byte> door = full(setup.Door);
			const std::vector<std::byte> buggy = full(setup.Buggy);
			const std::vector<std::byte> meadow = full(setup.Meadow);
			REQUIRE(door.size() == BodyPartBytes + JointPartBytes);
			REQUIRE(buggy.size() > BodyPartBytes);
			REQUIRE(meadow.size() == 2 * FoliageBodyPartBytes);

			// The parts in part order, the owners in canonical order (Ground, Box, Door, Buggy, its wheels, Player, Meadow),
			// each owner's id where the world hash writes it.
			std::vector<std::byte> expected;
			for (const UUID owner : { setup.Ground, setup.Box })
			{
				AppendId(expected, owner);
				Append(expected, full(owner));
			}
			AppendId(expected, setup.Door);
			Append(expected, std::span(door).first(BodyPartBytes));
			AppendId(expected, setup.Buggy);
			Append(expected, std::span(buggy).first(BodyPartBytes));
			AppendId(expected, setup.Player);
			Append(expected, full(setup.Player));
			AppendId(expected, setup.Door); // the joint part
			Append(expected, std::span(door).subspan(BodyPartBytes));
			AppendId(expected, setup.Buggy); // the vehicle part
			Append(expected, std::span(buggy).subspan(BodyPartBytes));
			std::array<UUID, 4> wheels = setup.Wheels; // the placed wheels' authored poses, in UUID order
			std::ranges::sort(wheels);
			for (const UUID wheel : wheels)
			{
				AppendId(expected, wheel);
				Append(expected, full(wheel));
			}
			for (size_t body = 0; body < 2; ++body) // the foliage part, one entry per body
			{
				AppendId(expected, setup.Meadow);
				Append(expected, std::span(meadow).subspan(body * FoliageBodyPartBytes, FoliageBodyPartBytes));
			}
			CHECK(XXH64(std::span<const std::byte>(expected)) == HashPhysics(physics));

			// A body's part is its pose, velocities and sleep flag as the world reports them, in that order.
			const std::optional<PhysicsBodyReport> box = physics.GetBodyInfo(setup.Box);
			REQUIRE(box.has_value());
			std::vector<std::byte> boxPart;
			for (const float value : { box->Pose.Position.x, box->Pose.Position.y, box->Pose.Position.z, box->Pose.Rotation.x, box->Pose.Rotation.y,
					 box->Pose.Rotation.z, box->Pose.Rotation.w, box->LinearVelocity.x, box->LinearVelocity.y, box->LinearVelocity.z,
					 box->AngularVelocity.x, box->AngularVelocity.y, box->AngularVelocity.z })
				AppendBits(boxPart, value);
			boxPart.push_back(static_cast<std::byte>(box->IsSleeping ? 1 : 0));
			CHECK(full(setup.Box) == boxPart);
		}

		TEST_CASE("PhysicsSystem: an entity's state holds its bodies, character, joint, vehicle, wheel and foliage parts, without its id")
		{
			EveryPartScene setup;
			BuildEveryPartScene(setup);
			const PhysicsSystem& physics = setup.Session->GetPhysics();
			struct Expectation
			{
				UUID Entity;
				size_t FullBytes = 0; // 0: more than a body (a vehicle's engine state varies)
				size_t PoseBytes = 0;
			};
			const std::vector<Expectation> expectations = { { setup.Ground, BodyPartBytes, PoseBytes }, { setup.Box, BodyPartBytes, PoseBytes },
				{ setup.Door, BodyPartBytes + JointPartBytes, PoseBytes }, { setup.Buggy, 0, PoseBytes }, { setup.Wheels[0], WheelPosePartBytes, PoseBytes },
				{ setup.Player, CharacterPartBytes, PoseBytes }, { setup.Meadow, 2 * FoliageBodyPartBytes, 2 * PoseBytes } };
			for (const Expectation& expectation : expectations)
			{
				CAPTURE(expectation.Entity.ToString());
				const std::vector<std::byte> full = GetEntityState(physics, expectation.Entity, FingerprintBody::Full);
				const std::vector<std::byte> pose = GetEntityState(physics, expectation.Entity, FingerprintBody::Pose);
				if (expectation.FullBytes != 0)
					CHECK(full.size() == expectation.FullBytes);
				else
					CHECK(full.size() > BodyPartBytes);
				CHECK(pose.size() == expectation.PoseBytes);
				CHECK(GetEntityState(physics, expectation.Entity, FingerprintBody::None).empty());
				// Never the entity's own id.
				std::vector<std::byte> id;
				AppendId(id, expectation.Entity);
				CHECK(std::ranges::search(full, id).empty());
			}
			// Pose keeps exactly the pose of each part: the body's and the character's first 28 bytes, each foliage body's 28
			// bytes after its cell.
			for (const UUID entity : { setup.Box, setup.Door, setup.Buggy, setup.Player })
			{
				const std::vector<std::byte> full = GetEntityState(physics, entity, FingerprintBody::Full);
				CHECK(GetEntityState(physics, entity, FingerprintBody::Pose) == std::vector<std::byte>(full.begin(), full.begin() + PoseBytes));
			}
			const std::vector<std::byte> meadow = GetEntityState(physics, setup.Meadow, FingerprintBody::Full);
			std::vector<std::byte> meadowPose;
			for (size_t body = 0; body < 2; ++body)
				Append(meadowPose, std::span(meadow).subspan(body * FoliageBodyPartBytes + 8, PoseBytes));
			CHECK(GetEntityState(physics, setup.Meadow, FingerprintBody::Pose) == meadowPose);
			// An entity without physics state has none.
			CHECK(GetEntityState(physics, UUID(0x71ull), FingerprintBody::Full).empty());
			// Only the world hash's and a Full fingerprint's sinks write state, so the appenders skip its reads for Pose.
			std::vector<std::byte> unused;
			CHECK(PhysicsStateSink(PhysicsStateSinkMode::WorldHash, unused).WritesState());
			CHECK(PhysicsStateSink(PhysicsStateSinkMode::Full, unused).WritesState());
			CHECK_FALSE(PhysicsStateSink(PhysicsStateSinkMode::Pose, unused).WritesState());
		}

		TEST_CASE("Physics2DSystem: an entity's state holds its 2D bodies' parts, without its id")
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			Entity floor = scene.CreateEntity("Floor");
			floor.AddComponent<RigidBody2DComponent>(RigidBody2DComponent{ .Type = BodyType::Static });
			floor.AddComponent<BoxCollider2DComponent>(BoxCollider2DComponent{ .HalfExtents = glm::vec2(10.0f, 0.5f) });
			Entity ball = scene.CreateEntity("Ball");
			ball.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.25f, 3.0f, 0.0f);
			});
			ball.AddComponent<RigidBody2DComponent>(RigidBody2DComponent{ .Type = BodyType::Dynamic });
			ball.AddComponent<BoxCollider2DComponent>(BoxCollider2DComponent{ .HalfExtents = glm::vec2(0.5f) });
			Result<Scope<Physics2DSystem>> system = Physics2DSystem::Create({ .RuntimeScene = &scene });
			REQUIRE_MESSAGE(system.has_value(), system.error().ToString());
			for (uint64_t tick = 0; tick < 10; ++tick)
			{
				TransformSystem::Update(scene);
				const SimStep step = SimStep::FromTick(tick, 1.0 / 60.0);
				(*system)->PreStep(step);
				(*system)->Step(step);
				(*system)->PostStep(step);
			}

			std::vector<std::byte> expected;
			for (const Entity entity : { floor, ball })
			{
				std::vector<std::byte> full;
				(*system)->AppendEntityState(entity.GetUUID(), FingerprintBody::Full, full);
				std::vector<std::byte> pose;
				(*system)->AppendEntityState(entity.GetUUID(), FingerprintBody::Pose, pose);
				std::vector<std::byte> none;
				(*system)->AppendEntityState(entity.GetUUID(), FingerprintBody::None, none);
				REQUIRE(full.size() == Body2DPartBytes);
				CHECK(pose == std::vector<std::byte>(full.begin(), full.begin() + 12));
				CHECK(none.empty());
				AppendId(expected, entity.GetUUID());
				Append(expected, full);
			}
			// The physics2d block is the parts, each after its owner's id.
			XXH64Hasher hasher(0);
			(*system)->AppendStateHash(hasher);
			CHECK(XXH64(std::span<const std::byte>(expected)) == hasher.Digest());
		}
	}

}
