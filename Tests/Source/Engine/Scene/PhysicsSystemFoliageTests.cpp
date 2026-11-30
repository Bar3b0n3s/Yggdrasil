#include "TestsPCH.h"

#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Core/Hash.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ExpectLog.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// A Foliage's bodies in the play session's physics (M49, Docs/Decisions/0068-m49-scatter.md decision 3G; PhysicsSystem.h's
// M49 paragraph): one static compound body per 32 m cell of its instances that holds a collider, made after the composed
// bodies and kept apart from them; queries, contacts and characters meet them as the Foliage's entity; a new version of the
// instances rebuilds them, a world write teleports them, and they join the state hash after the vehicles.

namespace Engine {

	namespace {

		constexpr AssetHandle InstancesHandle{ 0xf011a6e000000001ull };

		FoliageInstance MakeInstance(const glm::vec3& position, float scale = 1.0f)
		{
			FoliageInstance instance;
			instance.Position = position;
			instance.Scale = scale;
			return instance;
		}

		// A layer of cube meshes collided as `collider` (the other fields their defaults).
		FoliageLayer MakeLayer(FoliageCollider collider)
		{
			FoliageLayer layer;
			layer.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			layer.Collider = collider;
			return layer;
		}

		// A trunk: a capsule 0.5 m in radius and 4 m tall in all, standing on its base.
		FoliageLayer MakeTrunks()
		{
			FoliageLayer layer = MakeLayer(FoliageCollider::Capsule);
			layer.ColliderRadius = 0.5f;
			layer.ColliderHeight = 4.0f;
			layer.ColliderOffset = glm::vec3(0.0f, 2.0f, 0.0f);
			return layer;
		}

		// A flat rock: a box 4 x 1 x 4 m standing on its base.
		FoliageLayer MakeRocks()
		{
			FoliageLayer layer = MakeLayer(FoliageCollider::Box);
			layer.ColliderHalfExtents = glm::vec3(2.0f, 0.5f, 2.0f);
			layer.ColliderOffset = glm::vec3(0.0f, 0.5f, 0.0f);
			return layer;
		}

		Ref<FoliageData> MakeInstances(std::vector<std::vector<FoliageInstance>> layers)
		{
			Ref<FoliageData> data = CreateRef<FoliageData>();
			data->Layers = std::move(layers);
			CanonicalizeFoliageData(*data);
			return data;
		}

		// An entity `name` at `position` with a Terrain (no collider of its own) and a Foliage of `layers` whose Instances is
		// InstancesHandle.
		Entity AddFoliage(Scene& scene, std::string_view name, const glm::vec3& position, std::vector<FoliageLayer> layers)
		{
			Entity entity = scene.CreateEntity(std::string(name));
			entity.Patch<TransformComponent>([&position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			entity.AddComponent<TerrainComponent>();
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(InstancesHandle);
			foliage.Layers = std::move(layers);
			entity.AddComponent<FoliageComponent>(foliage);
			return entity;
		}

		Scope<PlaySession> StartSession(Test::SceneTestFixture& fixture, Test::InMemoryAssetManager& assets, Test::RecordingPhysicsListener* listener = nullptr)
		{
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture);
			specification.Assets = &assets;
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			if (listener != nullptr)
				(*session)->GetPhysics().SetEventListener(listener);
			return std::move(*session);
		}

		// What a ray straight down from 50 m above (x, z) hits first, if anything.
		std::optional<PhysicsRaycastHit> CastDown(const PhysicsSystem& physics, float x, float z)
		{
			const Result<std::optional<PhysicsRaycastHit>> hit = physics.Raycast(glm::vec3(x, 50.0f, z), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
			REQUIRE_MESSAGE(hit.has_value(), hit.error().ToString());
			return *hit;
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
		TEST_CASE("PhysicsSystem: a Foliage makes one static compound body per populated cell, in cell order")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			// Trunks in cells (0, 0), (1, 0) and (0, 1); a layer that collides with nothing in cell (2, 2); rocks in cells (0, 0)
			// and (3, 0). The entity stands at (-3, 1, 2).
			const Ref<FoliageData> data = MakeInstances({ { MakeInstance(glm::vec3(5.0f, 0.0f, 5.0f)), MakeInstance(glm::vec3(40.0f, 0.0f, 5.0f)),
															  MakeInstance(glm::vec3(5.0f, 0.0f, 40.0f)) },
				{ MakeInstance(glm::vec3(70.0f, 0.0f, 70.0f)) }, { MakeInstance(glm::vec3(20.0f, 0.0f, 20.0f)), MakeInstance(glm::vec3(100.0f, 0.0f, 3.0f)) } });
			assets.Publish(InstancesHandle, data, "Assets/Terrain/Ground.foliage");
			const glm::vec3 origin(-3.0f, 1.0f, 2.0f);
			const Entity meadow = AddFoliage(scene, "Meadow", origin, { MakeTrunks(), MakeLayer(FoliageCollider::None), MakeRocks() });
			TransformSystem::Update(scene);

			// The colliders by cell, in key order, each cell's in layer, then instance order, placed relative to the entity.
			const Result<std::vector<FoliageColliderCell>> cells = DescribeFoliageColliders(meadow, *data, &assets);
			REQUIRE_MESSAGE(cells.has_value(), cells.error().ToString());
			REQUIRE(cells->size() == 4);
			CHECK((*cells)[0].Key == glm::ivec2(0, 0));
			CHECK((*cells)[1].Key == glm::ivec2(0, 1));
			CHECK((*cells)[2].Key == glm::ivec2(1, 0));
			CHECK((*cells)[3].Key == glm::ivec2(3, 0));
			const std::vector<ColliderShapeDescription>& first = (*cells)[0].Shape.Colliders;
			REQUIRE(first.size() == 2);
			CHECK(first[0].UserData == MakeFoliageColliderUserData(0, 0));
			CHECK(first[1].UserData == MakeFoliageColliderUserData(2, 0));
			const CapsuleShapeGeometry* trunk = std::get_if<CapsuleShapeGeometry>(&first[0].Geometry);
			REQUIRE(trunk != nullptr);
			CHECK(trunk->Radius == 0.5f);
			CHECK(trunk->HalfHeight == 1.5f);
			CHECK(first[0].Position == glm::vec3(5.0f, 2.0f, 5.0f));
			const BoxShapeGeometry* rock = std::get_if<BoxShapeGeometry>(&first[1].Geometry);
			REQUIRE(rock != nullptr);
			CHECK(rock->HalfExtents == glm::vec3(2.0f, 0.5f, 2.0f));
			CHECK(first[1].Position == glm::vec3(20.0f, 0.5f, 20.0f));
			CHECK((*cells)[3].Shape.Colliders.size() == 1);
			CHECK((*cells)[3].Shape.Colliders[0].UserData == MakeFoliageColliderUserData(2, 1));

			// The session makes those four bodies and no composed one: physics.bodyInfo of the entity reports none.
			Scope<PlaySession> session = StartSession(fixture, assets);
			const PhysicsSystem& physics = session->GetPhysics();
			CHECK(physics.GetDiagnostics().empty());
			CHECK(physics.GetStats().BodyCount == 4);
			CHECK_FALSE(physics.GetBodyInfo(meadow.GetUUID()).has_value());
			// Each trunk and rock answers a ray at its place in the world; the layer without a collider does not.
			for (const glm::vec3 local : { glm::vec3(5.0f, 4.0f, 5.0f), glm::vec3(40.0f, 4.0f, 5.0f), glm::vec3(5.0f, 4.0f, 40.0f), glm::vec3(21.0f, 1.0f, 19.0f),
					 glm::vec3(100.0f, 1.0f, 3.0f) })
			{
				CAPTURE(local);
				const std::optional<PhysicsRaycastHit> hit = CastDown(physics, origin.x + local.x, origin.z + local.z);
				REQUIRE(hit.has_value());
				CHECK(hit->Entity == meadow.GetUUID());
				CHECK(hit->Body == meadow.GetUUID());
				CHECK(hit->Point.y == doctest::Approx(origin.y + local.y).epsilon(1.0e-3));
			}
			CHECK_FALSE(CastDown(physics, origin.x + 70.0f, origin.z + 70.0f).has_value());
		}

		TEST_CASE("PhysicsSystem: a ray, a falling body and a character meet a foliage trunk, which names the Foliage's entity")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			static_cast<void>(Test::AddGround(scene));
			// A trunk at the origin and a flat rock at (6, 0, 0).
			assets.Publish(InstancesHandle, MakeInstances({ { MakeInstance(glm::vec3(0.0f)) }, { MakeInstance(glm::vec3(6.0f, 0.0f, 0.0f)) } }),
				"Assets/Terrain/Ground.foliage");
			const Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks(), MakeRocks() });
			static_cast<void>(Test::AddSphereBody(scene, "Ball", glm::vec3(6.0f, 3.0f, 0.5f), 0.25f, BodyType::Dynamic));
			Entity walker = scene.CreateEntity("Walker");
			walker.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-4.0f, 1.0f, 0.0f);
			});
			walker.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
			Entity climber = scene.CreateEntity("Climber");
			climber.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(6.5f, 2.5f, -1.0f);
			});
			climber.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
			Test::RecordingPhysicsListener listener;
			Scope<PlaySession> session = StartSession(fixture, assets, &listener);
			PhysicsSystem& physics = session->GetPhysics();
			CHECK(physics.GetDiagnostics().empty());

			// A ray along +X at 2 m meets the trunk's side.
			const Result<std::optional<PhysicsRaycastHit>> hit = physics.Raycast(glm::vec3(-3.0f, 2.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 10.0f);
			REQUIRE(hit.has_value());
			REQUIRE(hit->has_value());
			CHECK((*hit)->Entity == grove.GetUUID());
			CHECK((*hit)->Body == grove.GetUUID());
			CHECK((*hit)->Point.x == doctest::Approx(-0.5f).epsilon(1.0e-3));
			const Result<std::vector<PhysicsOverlapHit>> overlap = physics.OverlapSphere(glm::vec3(0.0f, 3.0f, 0.0f), 0.2f);
			REQUIRE(overlap.has_value());
			CHECK(*overlap == std::vector<PhysicsOverlapHit>{ { .Entity = grove.GetUUID(), .Body = grove.GetUUID() } });

			// The walker pushes into the trunk and stops against it; the ball falls onto the rock and rests on its top, its
			// contact with the Grove; the climber lands on the rock and stands on the Grove.
			const UUID walkerId = walker.GetUUID();
			for (int tick = 0; tick < 150; ++tick)
			{
				REQUIRE(physics.MoveCharacter(walkerId, glm::vec3(2.0f, 0.0f, 0.0f)).has_value());
				session->Tick();
			}
			CHECK(Test::GetWorldPosition(*session, "/Walker").x < -0.5f);
			CHECK(Test::GetWorldPosition(*session, "/Walker").x > -1.5f);
			CHECK(Test::GetWorldPosition(*session, "/Ball").y == doctest::Approx(1.25f).epsilon(0.02));
			const UUID ball = Test::GetEntityId(session->GetScene(), "/Ball");
			const std::vector<PhysicsEvent> entered = listener.Find(ball, PhysicsEventType::CollisionEnter);
			REQUIRE_FALSE(entered.empty());
			CHECK(entered.front().Other == grove.GetUUID());
			CHECK(entered.front().Contact.OtherCollider == grove.GetUUID());
			const Result<PhysicsCharacterState> standing = physics.GetCharacterState(climber.GetUUID());
			REQUIRE(standing.has_value());
			CHECK(standing->IsGrounded);
			CHECK(standing->GroundCollider == grove.GetUUID());
		}

		TEST_CASE("PhysicsSystem: a new version of a Foliage's instances rebuilds its bodies, and a scene without Foliage hashes as before")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			static_cast<void>(Test::AddGround(scene));
			assets.Publish(InstancesHandle, MakeInstances({ { MakeInstance(glm::vec3(2.0f, 0.0f, 2.0f)) } }), "Assets/Terrain/Ground.foliage");
			Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeLayer(FoliageCollider::None) });
			Scope<PlaySession> session = StartSession(fixture, assets);
			PhysicsSystem& physics = session->GetPhysics();
			Entity live = session->GetScene().FindEntityByPath("/Grove");
			REQUIRE(live.IsValid());

			// A layer that collides with nothing makes no body, and the physics block is the ground's alone, as without the Foliage.
			const uint64_t withoutBodies = HashPhysics(physics);
			CHECK(physics.GetStats().BodyCount == 1);
			CHECK(CastDown(physics, 2.0f, 2.0f)->Entity != grove.GetUUID());
			// Trunks: at the next tick the Foliage has one body, and the block gains the foliage part.
			live.Patch<FoliageComponent>([](FoliageComponent& foliage)
			{
				foliage.Layers[0] = MakeTrunks();
			});
			session->Tick();
			CHECK(physics.GetStats().BodyCount == 2);
			CHECK(CastDown(physics, 2.0f, 2.0f)->Entity == grove.GetUUID());
			const uint64_t withBody = HashPhysics(physics);
			CHECK(withBody != withoutBodies);

			// A new version of the instances moves the trunk at the next tick.
			assets.Publish(InstancesHandle, MakeInstances({ { MakeInstance(glm::vec3(-5.0f, 0.0f, 3.0f)) } }), "Assets/Terrain/Ground.foliage");
			session->Tick();
			CHECK(physics.GetStats().BodyCount == 2);
			CHECK(CastDown(physics, 2.0f, 2.0f)->Entity != grove.GetUUID());
			CHECK(CastDown(physics, -5.0f, 3.0f)->Entity == grove.GetUUID());
			CHECK(HashPhysics(physics) != withBody);

			// A world write teleports the bodies with the entity.
			live.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(10.0f, 0.0f, 0.0f);
			});
			session->Tick();
			CHECK(CastDown(physics, -5.0f, 3.0f)->Entity != grove.GetUUID());
			CHECK(CastDown(physics, 5.0f, 3.0f)->Entity == grove.GetUUID());

			// Without a collider again, and back in place, the block is the ground's alone once more.
			live.Patch<FoliageComponent>([](FoliageComponent& foliage)
			{
				foliage.Layers[0] = MakeLayer(FoliageCollider::None);
			});
			live.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f);
			});
			session->Tick();
			CHECK(physics.GetStats().BodyCount == 1);
			CHECK(HashPhysics(physics) == withoutBodies);
			CHECK(physics.GetDiagnostics().empty());
		}

		TEST_CASE("PhysicsSystem: a Foliage whose bodies exceed MaxBodies creates none and reports PHYSICS_LIMIT_EXCEEDED")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			static_cast<void>(Test::AddGround(scene));
			// Trunks in four cells: four bodies beside the ground's, one past a limit of four.
			assets.Publish(InstancesHandle,
				MakeInstances({ { MakeInstance(glm::vec3(1.0f)), MakeInstance(glm::vec3(40.0f, 0.0f, 1.0f)), MakeInstance(glm::vec3(1.0f, 0.0f, 40.0f)),
					MakeInstance(glm::vec3(40.0f, 0.0f, 40.0f)) } }),
				"Assets/Terrain/Ground.foliage");
			const Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks() });
			TransformSystem::Update(scene);
			PhysicsSystemSpecification specification;
			specification.RuntimeScene = &scene;
			specification.Assets = &assets;
			specification.Limits.MaxBodies = 4;
			Test::ExpectLog limit(LogLevel::Error, "PHYSICS_LIMIT_EXCEEDED");
			Result<Scope<PhysicsSystem>> physics = PhysicsSystem::Create(specification);
			REQUIRE_MESSAGE(physics.has_value(), physics.error().ToString());
			CHECK((*physics)->GetStats().BodyCount == 1);
			const std::span<const PhysicsDiagnostic> diagnostics = (*physics)->GetDiagnostics();
			REQUIRE(diagnostics.size() == 1);
			CHECK(diagnostics[0].Code == PhysicsLimitExceededCode);
			CHECK(diagnostics[0].Severity == DiagnosticSeverity::Error);
			CHECK(diagnostics[0].Entity == grove.GetUUID());
			CHECK(diagnostics[0].Component == "Foliage");
			CHECK(diagnostics[0].Subject == "bodies");
			CHECK(limit.GetMatchCount() == 1);
			const Result<std::optional<PhysicsRaycastHit>> hit = (*physics)->Raycast(glm::vec3(1.0f, 50.0f, 1.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
			REQUIRE(hit.has_value());
			REQUIRE(hit->has_value());
			CHECK((*hit)->Entity != grove.GetUUID());

			// At five, all four fit.
			specification.Limits.MaxBodies = 5;
			Result<Scope<PhysicsSystem>> roomy = PhysicsSystem::Create(specification);
			REQUIRE_MESSAGE(roomy.has_value(), roomy.error().ToString());
			CHECK((*roomy)->GetStats().BodyCount == 5);
		}

		// The lead's W49.1 review: a hand-made .foliage may hold any scale in (0, MaxFoliageScale], subnormals included, so a
		// collider too small for a shape is refused before Jolt sees it, as every collider is (PhysicsShape::MinColliderSize).
		TEST_CASE("PhysicsSystem: a Foliage instance too small to collide refuses its bodies with PHYSICS_INVALID_SHAPE")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			const Ref<FoliageData> data = MakeInstances({ { MakeInstance(glm::vec3(1.0f)), MakeInstance(glm::vec3(3.0f), 1.0e-40f) } });
			assets.Publish(InstancesHandle, data, "Assets/Terrain/Ground.foliage");
			const Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks() });
			TransformSystem::Update(scene);
			const Result<std::vector<FoliageColliderCell>> cells = DescribeFoliageColliders(grove, *data, &assets);
			REQUIRE_FALSE(cells.has_value());
			CHECK(GetPhysicsDiagnosticCode(cells.error()) == PhysicsInvalidShapeCode);
			CHECK(cells.error().GetLocation().Entity == grove.GetUUID());

			Test::ExpectLog refused(LogLevel::Error, PhysicsInvalidShapeCode);
			Scope<PlaySession> session = StartSession(fixture, assets);
			CHECK(session->GetPhysics().GetStats().BodyCount == 0);
			const std::span<const PhysicsDiagnostic> diagnostics = session->GetPhysics().GetDiagnostics();
			REQUIRE(diagnostics.size() == 1);
			CHECK(diagnostics[0].Code == PhysicsInvalidShapeCode);
			CHECK(diagnostics[0].Entity == grove.GetUUID());
			CHECK(diagnostics[0].Component == "Foliage");
		}
	}

}
