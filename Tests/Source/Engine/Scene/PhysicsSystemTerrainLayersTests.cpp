#include "TestsPCH.h"

#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/TerrainTestData.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Terrain layer surfaces in the play session (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H; Architecture
// §9.2): a TerrainCollider's cells carry their terrain layer (Asset/TerrainLayers.h) when a layer names a Surface, and the
// named layers' Friction and Restitution replace the collider's on their cells for contacts, the character's ground and
// GetSurface; unnamed layers keep the collider's.

namespace Engine {

	namespace {

		constexpr AssetHandle FieldHandle{ 0x5e54000000000001ull };
		constexpr AssetHandle SplatHandle{ 0x5e54000000000002ull };

		// 17 x 17 flat samples over 32 x 32 m (a cell 2 m), at y = 0, and a 16 x 16 raw splat map, one texel a cell: layer 0
		// ("sand") where x < 16 m, layer 1 ("rock") where x >= 16 m, both for z < 24 m; layer 2 (unnamed) for z >= 24 m.
		void PublishIsland(Test::InMemoryAssetManager& assets)
		{
			assets.Publish(FieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(17)), "Assets/Terrain/Island.heightfield");
			assets.Publish(SplatHandle, Test::MakeSplatTexture(16, 16, [](uint32_t x, uint32_t y)
			{
				if (y >= 12)
					return Test::SplatTexel{ 0, 0, 255, 0 };
				return x < 8 ? Test::SplatTexel{ 255, 0, 0, 0 } : Test::SplatTexel{ 0, 255, 0, 0 };
			}),
				"Assets/Terrain/Island.splat.png");
		}

		// "/Island": the terrain over the island's maps with its TerrainCollider (Friction 0.5), its layers named when `named`.
		Entity AddIsland(Scene& scene, bool named)
		{
			Entity island = scene.CreateEntity("Island");
			TerrainComponent terrain;
			terrain.Heightfield.SetHandle(FieldHandle);
			terrain.SplatMap.SetHandle(SplatHandle);
			terrain.Size = glm::vec2(32.0f);
			terrain.HeightScale = 4.0f;
			terrain.Layers.resize(3);
			if (named)
			{
				terrain.Layers[0].Surface = "sand";
				terrain.Layers[0].Friction = 0.1f;
				terrain.Layers[1].Surface = "rock";
				terrain.Layers[1].Friction = 1.0f;
				terrain.Layers[1].Restitution = 0.25f;
			}
			island.AddComponent<TerrainComponent>(terrain);
			island.AddComponent<TerrainColliderComponent>(TerrainColliderComponent{ .Friction = 0.5f });
			return island;
		}

		Scope<PlaySession> StartIslandSession(Test::SceneTestFixture& fixture, Test::InMemoryAssetManager& assets, IPlaySessionObserver* observer = nullptr)
		{
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture);
			specification.Assets = &assets;
			specification.Observer = observer;
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			return std::move(*session);
		}

		// A Dynamic shard (a 0.2 m box of friction 0.5) at `position` struck at `velocity`.
		void AddShard(Scene& scene, std::string_view name, const glm::vec3& position, const glm::vec3& velocity)
		{
			Entity shard = Test::AddBoxBody(scene, name, position, glm::vec3(0.1f), BodyType::Dynamic);
			Test::PatchRigidBody(shard, [&velocity](RigidBodyComponent& body)
			{
				body.InitialLinearVelocity = velocity;
			});
		}

		// A CharacterController "/<name>" standing at `position`.
		void AddCharacter(Scene& scene, std::string_view name, const glm::vec3& position)
		{
			Entity character = scene.CreateEntity(name);
			character.Patch<TransformComponent>([&position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			character.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
		}

	}

	TEST_SUITE("Scene")
	{
		// Decision 3H: shards struck alike slide farther on the sand (friction 0.1) than on the collider's surface (0.5, the
		// unnamed layer's cells) and farther there than on the rock (1.0); on the unnamed cells they slide exactly as on a
		// terrain whose layers name no surface, which builds its field without materials.
		TEST_CASE("PhysicsSystem: a contact on a terrain takes the surface of its cell's named layer, and unnamed layers the collider's")
		{
			const auto slide = [](bool named)
			{
				Test::SceneTestFixture fixture;
				Test::InMemoryAssetManager assets;
				PublishIsland(assets);
				Scene& scene = fixture.GetScene();
				static_cast<void>(AddIsland(scene, named));
				AddShard(scene, "OnSand", glm::vec3(6.0f, 0.1f, 2.0f), glm::vec3(0.0f, 0.0f, 5.0f));
				AddShard(scene, "OnRock", glm::vec3(22.0f, 0.1f, 2.0f), glm::vec3(0.0f, 0.0f, 5.0f));
				AddShard(scene, "OnPlain", glm::vec3(4.0f, 0.1f, 28.0f), glm::vec3(5.0f, 0.0f, 0.0f));
				Scope<PlaySession> session = StartIslandSession(fixture, assets);
				Test::RunTicks(*session, 240);
				CHECK(session->GetPhysics().GetDiagnostics().empty());
				return std::array<glm::vec3, 3>{ Test::GetWorldPosition(*session, "/OnSand"), Test::GetWorldPosition(*session, "/OnRock"),
					Test::GetWorldPosition(*session, "/OnPlain") };
			};
			const std::array<glm::vec3, 3> named = slide(true);
			const float sand = named[0].z - 2.0f;
			const float rock = named[1].z - 2.0f;
			const float plain = named[2].x - 4.0f;
			INFO("sand ", sand, " rock ", rock, " plain ", plain);
			CHECK(sand > 1.5f * plain);
			CHECK(plain > 1.2f * rock);
			// Each stayed on its layer.
			CHECK(named[0].z < 24.0f);
			CHECK(named[1].z < 24.0f);
			CHECK(named[2].x < 16.0f);
			// The unnamed cells, bit for bit as without named layers.
			const std::array<glm::vec3, 3> unnamed = slide(false);
			CHECK(unnamed[2] == named[2]);
			CHECK(unnamed[0].z - 2.0f == doctest::Approx(plain).epsilon(0.05));
		}

		// Decision 3H: a character's ground names the cell's layer underfoot (Jolt's ground material), as the collider's entity
		// with the layer's surface through GetTerrainLayerSurface; on a terrain whose layers name no surface, no layer.
		TEST_CASE("PhysicsSystem: a character's ground names the terrain layer under it")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			PublishIsland(assets);
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddIsland(scene, true));
			AddCharacter(scene, "Walker", glm::vec3(6.0f, 0.05f, 6.0f));
			AddCharacter(scene, "Climber", glm::vec3(26.0f, 0.05f, 6.0f));
			AddCharacter(scene, "Wanderer", glm::vec3(6.0f, 0.05f, 28.0f));
			Scope<PlaySession> session = StartIslandSession(fixture, assets);
			Test::RunTicks(*session, 30);
			PhysicsSystem& physics = session->GetPhysics();
			const UUID island = Test::GetEntityId(session->GetScene(), "/Island");
			const auto groundOf = [&session, &physics](std::string_view path)
			{
				const Result<PhysicsCharacterState> state = physics.GetCharacterState(Test::GetEntityId(session->GetScene(), path));
				REQUIRE(state.has_value());
				REQUIRE(state->IsGrounded);
				return *state;
			};
			const PhysicsCharacterState walker = groundOf("/Walker");
			CHECK(walker.GroundCollider == island);
			CHECK(walker.GroundLayer == 0);
			const PhysicsCharacterState climber = groundOf("/Climber");
			CHECK(climber.GroundLayer == 1);
			CHECK(groundOf("/Wanderer").GroundLayer == 2);
			const std::optional<PhysicsSurfaceInfo> rock = physics.GetTerrainLayerSurface(climber.GroundCollider, climber.GroundLayer);
			REQUIRE(rock.has_value());
			CHECK(rock->Layer == 1);
			CHECK(rock->Name == "rock");
			CHECK(rock->Friction == 1.0f);
			CHECK(rock->Restitution == 0.25f);
			const std::optional<PhysicsSurfaceInfo> plain = physics.GetTerrainLayerSurface(island, 2);
			REQUIRE(plain.has_value());
			CHECK(plain->Layer == 2);
			CHECK(plain->Name.empty());
			CHECK(plain->Friction == 0.5f);
			// physics.bodyInfo's report reads the same.
			const std::optional<PhysicsBodyReport> report = physics.GetBodyInfo(Test::GetEntityId(session->GetScene(), "/Climber"));
			REQUIRE(report.has_value());
			REQUIRE(report->Character.has_value());
			CHECK(report->Character->GroundLayer == 1);

			// Without named layers the field has no materials: no layer underfoot.
			Test::SceneTestFixture plainFixture;
			static_cast<void>(AddIsland(plainFixture.GetScene(), false));
			AddCharacter(plainFixture.GetScene(), "Walker", glm::vec3(6.0f, 0.05f, 6.0f));
			Scope<PlaySession> plainSession = StartIslandSession(plainFixture, assets);
			Test::RunTicks(*plainSession, 30);
			const Result<PhysicsCharacterState> unnamed = plainSession->GetPhysics().GetCharacterState(Test::GetEntityId(plainSession->GetScene(), "/Walker"));
			REQUIRE(unnamed.has_value());
			CHECK(unnamed->IsGrounded);
			CHECK(unnamed->GroundLayer == -1);
		}

		// Decision 3H: GetSurface with a world point on a TerrainCollider reads the cell under it: its layer, and a named layer's
		// name, friction and restitution; an unnamed layer gives the collider's surface with its layer; nothing over a hole or
		// off the terrain; without a point, the collider's surface.
		TEST_CASE("PhysicsSystem: GetSurface with a point reads a terrain cell's layer surface")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			PublishIsland(assets);
			Scene& scene = fixture.GetScene();
			Entity island = AddIsland(scene, true);
			island.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-10.0f, 1.0f, 0.0f);
			});
			Scope<PlaySession> session = StartIslandSession(fixture, assets);
			Test::RunTicks(*session, 1);
			PhysicsSystem& physics = session->GetPhysics();
			const UUID id = island.GetUUID();

			const std::optional<PhysicsSurfaceInfo> rock = physics.GetSurface(id, glm::vec3(10.0f, 1.0f, 4.0f));
			REQUIRE(rock.has_value());
			CHECK(rock->Layer == 1);
			CHECK(rock->Name == "rock");
			CHECK(rock->Friction == 1.0f);
			CHECK(rock->Restitution == 0.25f);
			const std::optional<PhysicsSurfaceInfo> sand = physics.GetSurface(id, glm::vec3(-6.0f, 50.0f, 4.0f));
			REQUIRE(sand.has_value());
			CHECK(sand->Layer == 0);
			CHECK(sand->Name == "sand");
			CHECK(sand->Friction == 0.1f);
			const std::optional<PhysicsSurfaceInfo> plain = physics.GetSurface(id, glm::vec3(-6.0f, 0.0f, 30.0f));
			REQUIRE(plain.has_value());
			CHECK(plain->Layer == 2);
			CHECK(plain->Name.empty());
			CHECK(plain->Friction == 0.5f);
			CHECK_FALSE(physics.GetSurface(id, glm::vec3(30.0f, 0.0f, 4.0f)).has_value());
			const std::optional<PhysicsSurfaceInfo> collider = physics.GetSurface(id);
			REQUIRE(collider.has_value());
			CHECK(collider->Layer == -1);
			CHECK(collider->Friction == 0.5f);

			// A hole under the point: nothing.
			Ref<HeightfieldData> holed = CreateRef<HeightfieldData>(MakeFlatHeightfield(17));
			holed->Holes.assign(17 * 17, 0);
			holed->Holes[10 + 17 * 2] = 1;
			assets.Publish(FieldHandle, holed, "Assets/Terrain/Island.heightfield");
			Test::RunTicks(*session, 1);
			CHECK_FALSE(physics.GetSurface(id, glm::vec3(10.0f, 1.0f, 4.0f)).has_value());
			CHECK(physics.GetSurface(id, glm::vec3(-6.0f, 1.0f, 4.0f)).has_value());
		}

		// The W54.1 review's finding 1 (ADR 0060's phase-10 ledger, amended for M54's SameGeometry region): a terrain's collider
		// follows its holes and cell layers written during play, which PhysicsSystem's shape comparison now includes, so the
		// terrain's Jolt shape is made again. A layer named in play reaches the contacts (a shard struck on the sand slides
		// farther than one on the unnamed layer) and the character's ground; a heightfield swapped for a same-height copy with a
		// hole lets a resting crate fall through; a repainted splat map moves the cell layers under the character.
		TEST_CASE("PhysicsSystem: a terrain's holes and named layers written during play reach its collider")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			PublishIsland(assets);
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddIsland(scene, false));
			AddShard(scene, "OnSand", glm::vec3(6.0f, 0.1f, 2.0f), glm::vec3(0.0f, 0.0f, 5.0f));
			AddShard(scene, "OnPlain", glm::vec3(4.0f, 0.1f, 28.0f), glm::vec3(5.0f, 0.0f, 0.0f));
			AddCharacter(scene, "Walker", glm::vec3(12.0f, 0.05f, 6.0f));
			static_cast<void>(Test::AddBoxBody(scene, "Crate", glm::vec3(22.0f, 0.1f, 12.0f), glm::vec3(0.1f), BodyType::Dynamic));
			Scope<PlaySession> session = StartIslandSession(fixture, assets);
			Test::RunTicks(*session, 10);
			PhysicsSystem& physics = session->GetPhysics();
			const auto groundLayer = [&session, &physics]
			{
				const Result<PhysicsCharacterState> state = physics.GetCharacterState(Test::GetEntityId(session->GetScene(), "/Walker"));
				REQUIRE(state.has_value());
				REQUIRE(state->IsGrounded);
				return state->GroundLayer;
			};
			CHECK(groundLayer() == -1);

			// Layer 0 named in play (as a script's write of the Terrain's Layers): the next step's shape carries the cell layers.
			Entity island = session->GetScene().FindEntityByPath("/Island");
			REQUIRE(island.IsValid());
			island.Patch<TerrainComponent>([](TerrainComponent& terrain)
			{
				terrain.Layers[0].Surface = "sand";
				terrain.Layers[0].Friction = 0.1f;
			});
			Test::RunTicks(*session, 230);
			CHECK(physics.GetDiagnostics().empty());
			const float sand = Test::GetWorldPosition(*session, "/OnSand").z - 2.0f;
			const float plain = Test::GetWorldPosition(*session, "/OnPlain").x - 4.0f;
			INFO("sand ", sand, " plain ", plain);
			CHECK(sand > 1.5f * plain);
			CHECK(groundLayer() == 0);

			// The heightfield swapped for a same-height copy with a hole under the crate: the crate falls through.
			const float rested = Test::GetWorldPosition(*session, "/Crate").y;
			CHECK(rested > 0.05f);
			CHECK(rested < 0.15f);
			Ref<HeightfieldData> holed = CreateRef<HeightfieldData>(MakeFlatHeightfield(17));
			holed->Holes.assign(17 * 17, 0);
			for (uint32_t z = 5; z <= 7; ++z)
			{
				for (uint32_t x = 10; x <= 12; ++x)
					holed->Holes[x + 17 * z] = 1;
			}
			assets.Publish(FieldHandle, holed, "Assets/Terrain/Island.heightfield");
			Test::RunTicks(*session, 60);
			CHECK(Test::GetWorldPosition(*session, "/Crate").y < -2.0f);

			// The splat map repainted, sand and rock swapped: the character stands on layer 1's cell.
			assets.Publish(SplatHandle, Test::MakeSplatTexture(16, 16, [](uint32_t x, uint32_t y)
			{
				if (y >= 12)
					return Test::SplatTexel{ 0, 0, 255, 0 };
				return x < 8 ? Test::SplatTexel{ 0, 255, 0, 0 } : Test::SplatTexel{ 255, 0, 0, 0 };
			}),
				"Assets/Terrain/Island.splat.png");
			Test::RunTicks(*session, 2);
			CHECK(groundLayer() == 1);
			CHECK(physics.GetDiagnostics().empty());
		}
	}

}
