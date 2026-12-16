#include "TestsPCH.h"

#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Core/Hash.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsEngine.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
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

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md, the W72.2 record's departure (h); the W72.2
		// review's finding 4): an occlusion cast through two trunks in two cells, so two bodies, names the Grove once, its
		// crossings summed.
		TEST_CASE("PhysicsSystem: CastOcclusion sums a Foliage's crossings over the bodies of its cells")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			assets.Publish(InstancesHandle, MakeInstances({ { MakeInstance(glm::vec3(0.0f)), MakeInstance(glm::vec3(40.0f, 0.0f, 0.0f)) } }),
				"Assets/Terrain/Ground.foliage");
			const Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks() });
			Scope<PlaySession> session = StartSession(fixture, assets);
			const PhysicsSystem& physics = session->GetPhysics();
			REQUIRE(physics.GetDiagnostics().empty());

			const Result<std::vector<PhysicsOcclusionHit>> hits = physics.CastOcclusion(glm::vec3(-5.0f, 2.0f, 0.0f), glm::vec3(45.0f, 2.0f, 0.0f),
				AllPhysicsLayers, {});
			REQUIRE_MESSAGE(hits.has_value(), hits.error().ToString());
			CHECK(*hits == std::vector<PhysicsOcclusionHit>{ { .Entity = grove.GetUUID(), .Body = grove.GetUUID(), .LayerIndex = 0, .Crossings = 2 } });
			// One trunk: one crossing.
			const Result<std::vector<PhysicsOcclusionHit>> one = physics.CastOcclusion(glm::vec3(-5.0f, 2.0f, 0.0f), glm::vec3(20.0f, 2.0f, 0.0f),
				AllPhysicsLayers, {});
			REQUIRE(one.has_value());
			REQUIRE(one->size() == 1);
			CHECK(one->front().Crossings == 1);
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
			// The W49.2 CPU review (finding 8): a trunk at a scale of 1e-3, a normal float, is 1 mm across, below the size rule's
			// 2 mm; one at 1e-40 (subnormal) is refused earlier, by the placement's decomposition (an axis of scale 0).
			const Ref<FoliageData> data = MakeInstances({ { MakeInstance(glm::vec3(1.0f)), MakeInstance(glm::vec3(3.0f), 1.0e-3f) } });
			const Ref<FoliageData> subnormal = MakeInstances({ { MakeInstance(glm::vec3(1.0f)), MakeInstance(glm::vec3(3.0f), 1.0e-40f) } });
			assets.Publish(InstancesHandle, data, "Assets/Terrain/Ground.foliage");
			const Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks() });
			TransformSystem::Update(scene);
			const Result<std::vector<FoliageColliderCell>> cells = DescribeFoliageColliders(grove, *data, &assets);
			REQUIRE_FALSE(cells.has_value());
			CHECK(GetPhysicsDiagnosticCode(cells.error()) == PhysicsInvalidShapeCode);
			CHECK(cells.error().GetLocation().Entity == grove.GetUUID());
			CHECK(std::string(cells.error().GetMessageText()).find("has the scale") == std::string::npos);
			const Result<std::vector<FoliageColliderCell>> placed = DescribeFoliageColliders(grove, *subnormal, &assets);
			REQUIRE_FALSE(placed.has_value());
			CHECK(GetPhysicsDiagnosticCode(placed.error()) == PhysicsInvalidShapeCode);

			Test::ExpectLog refused(LogLevel::Error, PhysicsInvalidShapeCode);
			Scope<PlaySession> session = StartSession(fixture, assets);
			CHECK(session->GetPhysics().GetStats().BodyCount == 0);
			const std::span<const PhysicsDiagnostic> diagnostics = session->GetPhysics().GetDiagnostics();
			REQUIRE(diagnostics.size() == 1);
			CHECK(diagnostics[0].Code == PhysicsInvalidShapeCode);
			CHECK(diagnostics[0].Entity == grove.GetUUID());
			CHECK(diagnostics[0].Component == "Foliage");

			// The W49.3b review (finding 2): a Mesh layer's shape is built at scale 1, so a model 1 mm across is refused even placed
			// at scale 10 (1 cm), by the validator's rule (CheckFoliageColliders) and play's (DescribeFoliageColliders with the
			// session's shape cache) alike; the built-in cube at scale 10 is accepted by both.
			constexpr AssetHandle SpeckHandle{ 0xf011a6e000000002ull };
			Ref<MeshData> speck = CreateRef<MeshData>();
			speck->Vertices = { { .Position = glm::vec3(0.0f) }, { .Position = glm::vec3(0.001f, 0.0f, 0.0f) }, { .Position = glm::vec3(0.0f, 0.001f, 0.0f) },
				{ .Position = glm::vec3(0.0f, 0.0f, 0.001f) } };
			speck->Indices = { 0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3 };
			speck->Bounds = { glm::vec3(0.0f), glm::vec3(0.001f) };
			speck->Submeshes = { { .IndexCount = 12, .Bounds = speck->Bounds } };
			speck->Slots = { {} };
			Test::SceneTestFixture meshFixture;
			Test::InMemoryAssetManager meshAssets;
			meshAssets.Publish(SpeckHandle, speck, "Assets/Models/Speck.mesh");
			const Ref<FoliageData> tenfold = MakeInstances({ { MakeInstance(glm::vec3(1.0f), 10.0f) } });
			FoliageLayer specks = MakeLayer(FoliageCollider::Mesh);
			specks.Mesh = TypedAssetHandle<AssetType::Mesh>(SpeckHandle);
			const Entity pebbles = AddFoliage(meshFixture.GetScene(), "Pebbles", glm::vec3(0.0f), { specks });
			const Entity cubes = AddFoliage(meshFixture.GetScene(), "Cubes", glm::vec3(0.0f), { MakeLayer(FoliageCollider::Mesh) });
			TransformSystem::Update(meshFixture.GetScene());
			PhysicsMeshShapeCache meshShapes;
			const Status checked = CheckFoliageColliders(pebbles, *tenfold, meshAssets);
			REQUIRE_FALSE(checked.has_value());
			CHECK(GetPhysicsDiagnosticCode(checked.error()) == PhysicsInvalidShapeCode);
			const Result<std::vector<FoliageColliderCell>> played = DescribeFoliageColliders(pebbles, *tenfold, &meshAssets, &meshShapes);
			REQUIRE_FALSE(played.has_value());
			CHECK(GetPhysicsDiagnosticCode(played.error()) == PhysicsInvalidShapeCode);
			CHECK(CheckFoliageColliders(cubes, *tenfold, meshAssets).has_value());
			CHECK(DescribeFoliageColliders(cubes, *tenfold, &meshAssets, &meshShapes).has_value());
		}

		// The W49.2 CPU review (finding 2), the lead's decision: a Foliage refused for MaxBodies is made again at each
		// synchronization, in canonical order, and takes its bodies once they fit beside the bodies the world holds.
		TEST_CASE("PhysicsSystem: a Foliage refused for MaxBodies takes its bodies once room is freed")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			static_cast<void>(Test::AddGround(scene));
			Entity crate = Test::AddBoxBody(scene, "Crate", glm::vec3(-20.0f, 1.0f, -20.0f), glm::vec3(0.5f), BodyType::Static);
			static_cast<void>(Test::AddBoxBody(scene, "Pallet", glm::vec3(-30.0f, 1.0f, -20.0f), glm::vec3(0.5f), BodyType::Static));
			// Trunks in four cells: beside the ground, the crate and the pallet, one past a limit of six.
			assets.Publish(InstancesHandle,
				MakeInstances({ { MakeInstance(glm::vec3(1.0f)), MakeInstance(glm::vec3(40.0f, 0.0f, 1.0f)), MakeInstance(glm::vec3(1.0f, 0.0f, 40.0f)),
					MakeInstance(glm::vec3(40.0f, 0.0f, 40.0f)) } }),
				"Assets/Terrain/Ground.foliage");
			const Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks() });
			TransformSystem::Update(scene);
			PhysicsSystemSpecification specification;
			specification.RuntimeScene = &scene;
			specification.Assets = &assets;
			specification.Limits.MaxBodies = 6;
			Test::ExpectLog limit(LogLevel::Error, "PHYSICS_LIMIT_EXCEEDED");
			Result<Scope<PhysicsSystem>> created = PhysicsSystem::Create(specification);
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			PhysicsSystem& physics = **created;
			CHECK(physics.GetStats().BodyCount == 3);
			CHECK_FALSE(CastDown(physics, 1.0f, 1.0f)->Entity == grove.GetUUID());
			// Nothing frees room: each step tries again and keeps the refusal, reported once.
			uint64_t tick = 0;
			const auto step = [&scene, &physics, &tick]()
			{
				TransformSystem::Update(scene);
				const SimStep simStep = SimStep::FromTick(tick++, 1.0 / 60.0);
				physics.PreStep(simStep);
				physics.Step(simStep);
				physics.PostStep(simStep);
			};
			step();
			step();
			CHECK(physics.GetStats().BodyCount == 3);
			CHECK(limit.GetMatchCount() == 1);
			// The crate goes: its room lets the Foliage's four bodies in at the next step.
			crate.RemoveComponent<BoxColliderComponent>();
			crate.RemoveComponent<RigidBodyComponent>();
			step();
			CHECK(physics.GetStats().BodyCount == 6);
			const std::optional<PhysicsRaycastHit> trunk = CastDown(physics, 1.0f, 1.0f);
			REQUIRE(trunk.has_value());
			CHECK(trunk->Entity == grove.GetUUID());
		}

		// The W49.2 CPU review (finding 3): a tick's EntitiesVisited is a rendering session's and a headless one's alike (M43's
		// rule), so a Foliage that moved counts its visit whether or not an asset loaded since the last tick (a rendering
		// session's renderer streams assets between ticks, which visits every Foliage uncounted).
		TEST_CASE("PhysicsSystem: a moved Foliage counts its visit alike whether or not an asset loaded since the last tick")
		{
			struct Run
			{
				Test::SceneTestFixture Fixture;
				Test::InMemoryAssetManager Assets;
				Scope<PhysicsSystem> Physics;
				Entity Grove;
			};
			const auto start = [](Run& run)
			{
				Scene& scene = run.Fixture.GetScene();
				static_cast<void>(Test::AddGround(scene));
				run.Assets.Publish(InstancesHandle, MakeInstances({ { MakeInstance(glm::vec3(1.0f)) } }), "Assets/Terrain/Ground.foliage");
				run.Grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks() });
				TransformSystem::Update(scene);
				PhysicsSystemSpecification specification;
				specification.RuntimeScene = &scene;
				specification.Assets = &run.Assets;
				Result<Scope<PhysicsSystem>> created = PhysicsSystem::Create(specification);
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				run.Physics = std::move(*created);
			};
			Run headless;
			Run rendering;
			start(headless);
			start(rendering);
			for (uint64_t tick = 0; tick < 4; ++tick)
			{
				CAPTURE(tick);
				std::array<uint64_t, 2> visits{};
				for (size_t index = 0; index < 2; ++index)
				{
					Run& run = index == 0 ? headless : rendering;
					Scene& scene = run.Fixture.GetScene();
					run.Grove.Patch<TransformComponent>([tick](TransformComponent& transform)
					{
						transform.Translation = glm::vec3(static_cast<float>(tick + 1), 0.0f, 0.0f);
					});
					// Only the "rendering" run loads an unrelated asset between ticks, moving its asset revision.
					if (index == 1)
						run.Assets.Publish(AssetHandle(0xa55e7000 + tick), MakeInstances({ { MakeInstance(glm::vec3(2.0f)) } }), "Assets/Terrain/Other.foliage");
					TransformSystem::Update(scene);
					const uint64_t before = scene.GetEntitiesVisited();
					const SimStep step = SimStep::FromTick(tick, 1.0 / 60.0);
					run.Physics->PreStep(step);
					run.Physics->Step(step);
					run.Physics->PostStep(step);
					visits[index] = scene.GetEntitiesVisited() - before;
				}
				CHECK(visits[0] == visits[1]);
				CHECK(visits[0] >= 1);
			}
			const std::optional<PhysicsRaycastHit> moved = CastDown(*rendering.Physics, 5.0f, 1.0f);
			REQUIRE(moved.has_value());
			CHECK(moved->Entity == rendering.Grove.GetUUID());
		}

		// The W49.2 CPU review (finding 5): a Foliage's bodies go when its component goes, at the flush when its entity is
		// destroyed or disabled, and come back when it is enabled again.
		TEST_CASE("PhysicsSystem: a Foliage's bodies go with its component, its entity and its enabled state")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			static_cast<void>(Test::AddGround(scene));
			// The Grove: a trunk at the origin and a flat rock at (6, 0, 0) on which a ball rests; the Copse, the same instances'
			// trunk alone, at (0, 0, 40).
			assets.Publish(InstancesHandle, MakeInstances({ { MakeInstance(glm::vec3(0.0f)) }, { MakeInstance(glm::vec3(6.0f, 0.0f, 0.0f)) } }),
				"Assets/Terrain/Ground.foliage");
			static_cast<void>(AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks(), MakeRocks() }));
			static_cast<void>(AddFoliage(scene, "Copse", glm::vec3(0.0f, 0.0f, 40.0f), { MakeTrunks() }));
			static_cast<void>(Test::AddSphereBody(scene, "Ball", glm::vec3(6.0f, 1.3f, 0.5f), 0.25f, BodyType::Dynamic));
			Test::RecordingPhysicsListener listener;
			Scope<PlaySession> session = StartSession(fixture, assets, &listener);
			PhysicsSystem& physics = session->GetPhysics();
			Scene& runtime = session->GetScene();
			const UUID grove = Test::GetEntityId(runtime, "/Grove");
			const UUID copse = Test::GetEntityId(runtime, "/Copse");
			const UUID ball = Test::GetEntityId(runtime, "/Ball");
			const uint32_t all = physics.GetStats().BodyCount;
			REQUIRE(all == 4); // the ground, the ball, the Grove's one cell and the Copse's
			Test::RunTicks(*session, 30);
			REQUIRE(CastDown(physics, 0.0f, 40.0f)->Entity == copse);

			// The Copse disabled: its bodies stay until the tick's flush and are gone after it; enabled again, they come back.
			runtime.FindEntityByID(copse).SetActive(false);
			CHECK(physics.GetStats().BodyCount == all);
			session->Tick();
			CHECK(physics.GetStats().BodyCount == all - 1);
			CHECK_FALSE(CastDown(physics, 0.0f, 40.0f)->Entity == copse);
			runtime.FindEntityByID(copse).SetActive(true);
			session->Tick();
			CHECK(physics.GetStats().BodyCount == all);
			CHECK(CastDown(physics, 0.0f, 40.0f)->Entity == copse);

			// The Copse's component removed: its bodies go at the next tick; added again, they come back.
			runtime.FindEntityByID(copse).RemoveComponent<FoliageComponent>();
			session->Tick();
			CHECK(physics.GetStats().BodyCount == all - 1);
			CHECK_FALSE(CastDown(physics, 0.0f, 40.0f)->Entity == copse);
			FoliageComponent again;
			again.Instances = TypedAssetHandle<AssetType::Foliage>(InstancesHandle);
			again.Layers = { MakeTrunks() };
			runtime.FindEntityByID(copse).AddComponent<FoliageComponent>(again);
			session->Tick();
			CHECK(physics.GetStats().BodyCount == all);
			CHECK(CastDown(physics, 0.0f, 40.0f)->Entity == copse);

			// The Grove destroyed under the resting ball: no Grove body after the tick's flush, and the ball gets its synthesized
			// exit.
			REQUIRE(CastDown(physics, 0.0f, 0.0f)->Entity == grove);
			listener.Events.clear();
			runtime.DestroyEntity(runtime.FindEntityByID(grove));
			session->Tick();
			CHECK(physics.GetStats().BodyCount == all - 1);
			CHECK_FALSE(CastDown(physics, 0.0f, 0.0f)->Entity == grove);
			const std::vector<PhysicsEvent> exits = listener.Find(ball, PhysicsEventType::CollisionExit);
			REQUIRE(exits.size() == 1);
			CHECK(exits[0].Other == grove);
			CHECK(exits[0].Synthesized);
		}

		// The W49.2 CPU review (finding 5): a Mesh layer's collider is the layer mesh's level 0 at each instance's scale (the
		// session's cached mesh at scale 1, scaled per instance), so a ray meets each scaled cube's top and a contact names the
		// Foliage's entity.
		TEST_CASE("PhysicsSystem: a Mesh foliage collider is its mesh at each instance's scale")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			static_cast<void>(Test::AddGround(scene));
			// Unit cubes (from -0.5 to 0.5) scaled 2 at (0, 0, 0) and 0.5 at (6, 0, 0): their tops at 1 and 0.25.
			assets.Publish(InstancesHandle, MakeInstances({ { MakeInstance(glm::vec3(0.0f), 2.0f), MakeInstance(glm::vec3(6.0f, 0.0f, 0.0f), 0.5f) } }),
				"Assets/Terrain/Ground.foliage");
			static_cast<void>(AddFoliage(scene, "Blocks", glm::vec3(0.0f), { MakeLayer(FoliageCollider::Mesh) }));
			static_cast<void>(Test::AddSphereBody(scene, "Ball", glm::vec3(0.0f, 3.0f, 0.0f), 0.25f, BodyType::Dynamic));
			Test::RecordingPhysicsListener listener;
			Scope<PlaySession> session = StartSession(fixture, assets, &listener);
			PhysicsSystem& physics = session->GetPhysics();
			CHECK(physics.GetDiagnostics().empty());
			const UUID blocks = Test::GetEntityId(session->GetScene(), "/Blocks");
			const std::optional<PhysicsRaycastHit> large = CastDown(physics, 0.3f, 0.3f);
			REQUIRE(large.has_value());
			CHECK(large->Entity == blocks);
			CHECK(large->Point.y == doctest::Approx(1.0f).epsilon(1.0e-4));
			const std::optional<PhysicsRaycastHit> small = CastDown(physics, 6.1f, 0.1f);
			REQUIRE(small.has_value());
			CHECK(small->Entity == blocks);
			CHECK(small->Point.y == doctest::Approx(0.25f).epsilon(1.0e-4));
			// Past the small cube's half width of 0.25 the ray meets the ground.
			CHECK_FALSE(CastDown(physics, 6.4f, 0.0f)->Entity == blocks);
			Test::RunTicks(*session, 90);
			CHECK(Test::GetWorldPosition(*session, "/Ball").y == doctest::Approx(1.25f).epsilon(0.02));
			const UUID ball = Test::GetEntityId(session->GetScene(), "/Ball");
			const std::vector<PhysicsEvent> entered = listener.Find(ball, PhysicsEventType::CollisionEnter);
			REQUIRE_FALSE(entered.empty());
			CHECK(entered.front().Other == blocks);
		}

		// Decision 3G: a Foliage's cell bodies join the world as one batch (PhysicsWorld::CreateBodies), made in cell order, so
		// two sessions of one scene make the same bodies and simulate alike.
		TEST_CASE("PhysicsSystem: a Foliage's bodies, made as one batch in cell order, hash alike over two runs")
		{
			struct Run
			{
				Test::SceneTestFixture Fixture;
				Test::InMemoryAssetManager Assets;
				Scope<PlaySession> Session;
			};
			const auto start = [](Run& run)
			{
				Scene& scene = run.Fixture.GetScene();
				static_cast<void>(Test::AddGround(scene));
				// Nine cells, three a side, each with a trunk, a flat rock and a Mesh cube, at scales from 0.5 to 2; the Grove stands
				// at (-4, 0, -4), so the first trunk is at the origin and the first rock at (12, 0, 4).
				std::vector<FoliageInstance> trunks;
				std::vector<FoliageInstance> rocks;
				std::vector<FoliageInstance> cubes;
				for (int x = 0; x < 3; ++x)
				{
					for (int z = 0; z < 3; ++z)
					{
						const glm::vec3 corner(32.0f * static_cast<float>(x), 0.0f, 32.0f * static_cast<float>(z));
						trunks.push_back(MakeInstance(corner + glm::vec3(4.0f, 0.0f, 4.0f), 1.0f + 0.25f * static_cast<float>(x)));
						rocks.push_back(MakeInstance(corner + glm::vec3(16.0f, 0.0f, 8.0f)));
						cubes.push_back(MakeInstance(corner + glm::vec3(24.0f, 0.0f, 24.0f), 0.5f + 0.75f * static_cast<float>(z)));
					}
				}
				run.Assets.Publish(InstancesHandle, MakeInstances({ trunks, rocks, cubes }), "Assets/Terrain/Ground.foliage");
				static_cast<void>(AddFoliage(scene, "Grove", glm::vec3(-4.0f, 0.0f, -4.0f), { MakeTrunks(), MakeRocks(), MakeLayer(FoliageCollider::Mesh) }));
				static_cast<void>(Test::AddSphereBody(scene, "Ball", glm::vec3(12.0f, 3.0f, 4.5f), 0.25f, BodyType::Dynamic));
				Entity walker = scene.CreateEntity("Walker");
				walker.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(-4.0f, 1.0f, 0.0f);
				});
				walker.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
				run.Session = StartSession(run.Fixture, run.Assets);
			};
			Run first;
			Run second;
			start(first);
			start(second);
			const UUID grove = Test::GetEntityId(first.Session->GetScene(), "/Grove");
			const UUID walker = Test::GetEntityId(first.Session->GetScene(), "/Walker");
			REQUIRE(HashPhysics(first.Session->GetPhysics()) == HashPhysics(second.Session->GetPhysics()));
			// The walker pushes into the first trunk while the ball falls onto the first rock; every tick hashes alike.
			for (int tick = 0; tick < 120; ++tick)
			{
				CAPTURE(tick);
				for (Run* run : { &first, &second })
				{
					REQUIRE(run->Session->GetPhysics().MoveCharacter(walker, glm::vec3(2.0f, 0.0f, 0.0f)).has_value());
					run->Session->Tick();
				}
				REQUIRE(HashPhysics(first.Session->GetPhysics()) == HashPhysics(second.Session->GetPhysics()));
			}
			const PhysicsSystem& physics = first.Session->GetPhysics();
			CHECK(physics.GetDiagnostics().empty());
			CHECK(Test::GetWorldPosition(*first.Session, "/Walker").x < -0.5f);
			CHECK(Test::GetWorldPosition(*first.Session, "/Ball").y == doctest::Approx(1.25f).epsilon(0.02));
			// Every cell's trunk answers a ray as the Grove's.
			for (int x = 0; x < 3; ++x)
			{
				for (int z = 0; z < 3; ++z)
				{
					CAPTURE(x);
					CAPTURE(z);
					const std::optional<PhysicsRaycastHit> hit = CastDown(physics, 32.0f * static_cast<float>(x), 32.0f * static_cast<float>(z));
					REQUIRE(hit.has_value());
					CHECK(hit->Entity == grove);
				}
			}
		}

		// Decision 3G: a Foliage's bodies made again (its MaxBodies refusal taken back, a new version of its instances) or removed
		// and added again leave no body behind, in the world or the process, and end as a system made fresh from the final scene.
		TEST_CASE("PhysicsSystem: a Foliage refused, made again, removed and added again leaves no stale body")
		{
			const uint32_t live = PhysicsEngine::GetLiveBodyCount();
			// Trunks in four cells, then a second version with three trunks in other cells.
			const Ref<FoliageData> four = MakeInstances({ { MakeInstance(glm::vec3(1.0f, 0.0f, 1.0f)), MakeInstance(glm::vec3(40.0f, 0.0f, 1.0f)),
				MakeInstance(glm::vec3(1.0f, 0.0f, 40.0f)), MakeInstance(glm::vec3(40.0f, 0.0f, 40.0f)) } });
			const Ref<FoliageData> three = MakeInstances(
				{ { MakeInstance(glm::vec3(5.0f, 0.0f, 5.0f)), MakeInstance(glm::vec3(70.0f, 0.0f, 5.0f)), MakeInstance(glm::vec3(5.0f, 0.0f, 70.0f)) } });
			// The ground, a static crate and the Grove, in that order in both scenes below.
			const auto build = [](Scene& scene)
			{
				static_cast<void>(Test::AddGround(scene));
				Entity crate = Test::AddBoxBody(scene, "Crate", glm::vec3(-20.0f, 1.0f, -20.0f), glm::vec3(0.5f), BodyType::Static);
				const Entity grove = AddFoliage(scene, "Grove", glm::vec3(0.0f), { MakeTrunks() });
				return std::make_pair(crate, grove);
			};
			const auto makeSystem = [](Scene& scene, Test::InMemoryAssetManager& assets)
			{
				TransformSystem::Update(scene);
				PhysicsSystemSpecification specification;
				specification.RuntimeScene = &scene;
				specification.Assets = &assets;
				specification.Limits.MaxBodies = 5;
				Result<Scope<PhysicsSystem>> created = PhysicsSystem::Create(specification);
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				return std::move(*created);
			};
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			assets.Publish(InstancesHandle, four, "Assets/Terrain/Ground.foliage");
			auto [crate, grove] = build(scene);
			{
				// The ground and the crate leave room for three bodies of the four the Grove needs: refused, none made.
				Test::ExpectLog limit(LogLevel::Error, "PHYSICS_LIMIT_EXCEEDED");
				Scope<PhysicsSystem> physics = makeSystem(scene, assets);
				CHECK(physics->GetStats().BodyCount == 2);
				CHECK(PhysicsEngine::GetLiveBodyCount() == live + 2);
				uint64_t tick = 0;
				const auto step = [&scene, &physics, &tick]()
				{
					TransformSystem::Update(scene);
					const SimStep simStep = SimStep::FromTick(tick++, 1.0 / 60.0);
					physics->PreStep(simStep);
					physics->Step(simStep);
					physics->PostStep(simStep);
				};
				// The crate's body goes: the Grove's four bodies come at the next step.
				crate.RemoveComponent<BoxColliderComponent>();
				crate.RemoveComponent<RigidBodyComponent>();
				step();
				CHECK(physics->GetStats().BodyCount == 5);
				CHECK(PhysicsEngine::GetLiveBodyCount() == live + 5);
				CHECK(CastDown(*physics, 40.0f, 40.0f)->Entity == grove.GetUUID());
				// A second version: three bodies in their place, none of the first's left.
				assets.Publish(InstancesHandle, three, "Assets/Terrain/Ground.foliage");
				step();
				CHECK(physics->GetStats().BodyCount == 4);
				CHECK(PhysicsEngine::GetLiveBodyCount() == live + 4);
				CHECK_FALSE(CastDown(*physics, 40.0f, 40.0f)->Entity == grove.GetUUID());
				CHECK(CastDown(*physics, 70.0f, 5.0f)->Entity == grove.GetUUID());
				// The component removed: the Grove's bodies go; added again: they come back.
				FoliageComponent foliage = grove.GetComponent<FoliageComponent>();
				grove.RemoveComponent<FoliageComponent>();
				step();
				CHECK(physics->GetStats().BodyCount == 1);
				CHECK(PhysicsEngine::GetLiveBodyCount() == live + 1);
				CHECK_FALSE(CastDown(*physics, 5.0f, 5.0f)->Entity == grove.GetUUID());
				grove.AddComponent<FoliageComponent>(foliage);
				step();
				CHECK(physics->GetStats().BodyCount == 4);
				CHECK(PhysicsEngine::GetLiveBodyCount() == live + 4);
				CHECK(CastDown(*physics, 5.0f, 70.0f)->Entity == grove.GetUUID());

				// A system made fresh from the final scene (the crate without its body, the second version) hashes the same.
				Test::SceneTestFixture freshFixture;
				Scene& freshScene = freshFixture.GetScene();
				Test::InMemoryAssetManager freshAssets;
				freshAssets.Publish(InstancesHandle, three, "Assets/Terrain/Ground.foliage");
				auto [freshCrate, freshGrove] = build(freshScene);
				freshCrate.RemoveComponent<BoxColliderComponent>();
				freshCrate.RemoveComponent<RigidBodyComponent>();
				REQUIRE(freshGrove.GetUUID() == grove.GetUUID());
				Scope<PhysicsSystem> fresh = makeSystem(freshScene, freshAssets);
				CHECK(fresh->GetStats().BodyCount == 4);
				CHECK(HashPhysics(*fresh) == HashPhysics(*physics));
				CHECK(limit.GetMatchCount() == 1);
			}
			CHECK(PhysicsEngine::GetLiveBodyCount() == live);
		}
	}

}
