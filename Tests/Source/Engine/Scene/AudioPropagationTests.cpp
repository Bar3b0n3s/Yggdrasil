#include "TestsPCH.h"

#include "Engine/Scene/AudioPropagation.h"

#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Scene/Components/AudioOccluderComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/AudioRoomComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>
#include <optional>
#include <string_view>

// Sound through walls (Architecture §10.2; M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3D):
// the direct path's materials and two-way casts, rooms, the portal path, the outdoor floor and the audibility, over play
// sessions whose physics holds the walls.

namespace Engine {

	namespace {

		Entity AddRoom(Scene& scene, std::string_view name, const glm::vec3& centre, const glm::vec3& halfExtents, int32_t priority = 0, bool outdoor = false)
		{
			Entity room = scene.CreateEntity(std::string(name));
			room.Patch<TransformComponent>([&centre](TransformComponent& transform)
			{
				transform.Translation = centre;
			});
			room.AddComponent<AudioRoomComponent>(AudioRoomComponent{ .HalfExtents = halfExtents, .Priority = priority, .Outdoor = outdoor });
			return room;
		}

		Entity AddPortal(Scene& scene, std::string_view name, const glm::vec3& centre, const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
			const glm::vec3& halfExtents = glm::vec3(0.5f, 1.0f, 0.1f))
		{
			Entity portal = scene.CreateEntity(std::string(name));
			portal.Patch<TransformComponent>([&centre, &rotation](TransformComponent& transform)
			{
				transform.Translation = centre;
				transform.Rotation = rotation;
			});
			portal.AddComponent<AudioPortalComponent>(AudioPortalComponent{ .HalfExtents = halfExtents });
			return portal;
		}

		Scope<PlaySession> StartSession(Test::SceneTestFixture& fixture, AssetManager* assets = nullptr)
		{
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture);
			specification.Project.Physics.Layers = { "Default", "Stone" };
			specification.Project.Physics.Collisions = { { "Default", "Default" }, { "Default", "Stone" } };
			specification.Assets = assets;
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			Test::RunTicks(**session, 1);
			return std::move(*session);
		}

		AudioPropagation Propagate(PlaySession& session, const AudioOcclusionModel& model, const glm::vec3& from, const glm::vec3& to)
		{
			const Result<AudioPropagation> propagation =
				ComputeAudioPropagation(session.GetScene(), session.GetPhysics(), model, AudioPropagationRequest{ .From = from, .To = to });
			REQUIRE_MESSAGE(propagation.has_value(), propagation.error().ToString());
			return *propagation;
		}

		Entity FindEntity(PlaySession& session, std::string_view path)
		{
			Entity entity = session.GetScene().FindEntityByPath(path);
			REQUIRE(entity.IsValid());
			return entity;
		}

		// Three rooms along +Z, each 4 m deep, walled from each other at z = 4 and z = 8, with a door in each wall: R1 holds the
		// listener at (0, 1, 1), R2 and R3 the sources.
		void AddRoomsInARow(Scene& scene)
		{
			static_cast<void>(AddRoom(scene, "R1", glm::vec3(0.0f, 1.5f, 2.0f), glm::vec3(5.0f, 3.0f, 2.0f)));
			static_cast<void>(AddRoom(scene, "R2", glm::vec3(0.0f, 1.5f, 6.0f), glm::vec3(5.0f, 3.0f, 2.0f)));
			static_cast<void>(AddRoom(scene, "R3", glm::vec3(0.0f, 1.5f, 10.0f), glm::vec3(5.0f, 3.0f, 2.0f)));
			static_cast<void>(Test::AddBoxBody(scene, "Wall1", glm::vec3(0.0f, 1.5f, 4.0f), glm::vec3(5.0f, 3.0f, 0.1f), BodyType::Static));
			static_cast<void>(Test::AddBoxBody(scene, "Wall2", glm::vec3(0.0f, 1.5f, 8.0f), glm::vec3(5.0f, 3.0f, 0.1f), BodyType::Static));
			static_cast<void>(AddPortal(scene, "Door1", glm::vec3(0.0f, 1.0f, 4.0f)));
			static_cast<void>(AddPortal(scene, "Door2", glm::vec3(2.0f, 1.0f, 8.0f)));
		}

		void SetOpenness(PlaySession& session, std::string_view path, float openness)
		{
			FindEntity(session, path).Patch<AudioPortalComponent>([openness](AudioPortalComponent& portal)
			{
				portal.Openness = openness;
			});
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("AudioPropagation: a crossed collider's material is its own AudioOccluder's, else its body entity's, else its layer's entry, else the default")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddRoom(scene, "Hall", glm::vec3(0.0f), glm::vec3(20.0f, 10.0f, 20.0f)));
			Entity own = Test::AddBoxBody(scene, "Own", glm::vec3(-6.0f, 0.0f, 0.0f), glm::vec3(0.1f, 3.0f, 3.0f), BodyType::Static);
			own.AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Custom, .Transmission = 0.5f, .LowPass = 800.0f });
			Entity body = scene.CreateEntity("Body");
			body.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-3.0f, 0.0f, 0.0f);
			});
			body.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Static });
			body.AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Custom, .Transmission = 0.4f, .LowPass = 1500.0f });
			static_cast<void>(Test::AddBoxBody(scene, "Plank", glm::vec3(0.0f), glm::vec3(0.1f, 3.0f, 3.0f), std::nullopt, body));
			Entity layered = Test::AddBoxBody(scene, "Layered", glm::vec3(0.0f), glm::vec3(0.1f, 3.0f, 3.0f), BodyType::Static);
			Test::PatchRigidBody(layered, [](RigidBodyComponent& rigidBody)
			{
				rigidBody.Layer = "Stone";
			});
			static_cast<void>(Test::AddBoxBody(scene, "Plain", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.1f, 3.0f, 3.0f), BodyType::Static));
			Scope<PlaySession> session = StartSession(fixture);

			AudioOcclusionModel model;
			model.LayerMaterials[1] = AudioMaterial{ .Transmission = 0.3f, .LowPass = 600.0f };
			const glm::vec3 from(-8.0f, 0.5f, 0.2f);
			const glm::vec3 to(8.0f, 0.5f, 0.2f);
			AudioPropagation propagation = Propagate(*session, model, from, to);
			CHECK(propagation.Gain == doctest::Approx(0.5 * 0.4 * 0.3 * 0.25).epsilon(1.0e-6));
			CHECK(propagation.LowPass == 600.0f);
			CHECK(propagation.Direct);
			CHECK_FALSE(propagation.Portal.IsValid());
			CHECK(propagation.Distance == doctest::Approx(16.0f));
			CHECK(propagation.Position == from);

			// The collider's own occluder wins over its body's.
			FindEntity(*session, "/Body/Plank").AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Metal });
			propagation = Propagate(*session, model, from, to);
			CHECK(propagation.Gain == doctest::Approx(0.5 * 0.15 * 0.3 * 0.25).epsilon(1.0e-6));
			// Without the layer's entry, the layered wall takes the default.
			model.LayerMaterials[1].reset();
			propagation = Propagate(*session, model, from, to);
			CHECK(propagation.Gain == doctest::Approx(0.5 * 0.15 * 0.25 * 0.25).epsilon(1.0e-6));
			CHECK(propagation.LowPass == 600.0f);
			model.Default = AudioMaterial{ .Transmission = 1.0f, .LowPass = 0.0f };
			propagation = Propagate(*session, model, from, to);
			CHECK(propagation.Gain == doctest::Approx(0.5 * 0.15).epsilon(1.0e-6));
			// The occluding layers: Default alone leaves the Stone wall out.
			model.Default = AudioMaterial{ .Transmission = 0.25f, .LowPass = 1200.0f };
			model.LayerMask = 1u;
			propagation = Propagate(*session, model, from, to);
			CHECK(propagation.Gain == doctest::Approx(0.5 * 0.15 * 0.25).epsilon(1.0e-6));

			// The presets, from the dullest and quietest: Stone, Metal, Wood, Glass, Cloth.
			const auto preset = [](AudioOccluderMaterial material)
			{
				return GetAudioOccluderMaterial(AudioOccluderComponent{ .Material = material });
			};
			CHECK(preset(AudioOccluderMaterial::Stone) == AudioMaterial{ .Transmission = 0.06f, .LowPass = 350.0f });
			CHECK(preset(AudioOccluderMaterial::Wood) == AudioMaterial{ .Transmission = 0.35f, .LowPass = 1200.0f });
			CHECK(preset(AudioOccluderMaterial::Glass) == AudioMaterial{ .Transmission = 0.5f, .LowPass = 3000.0f });
			CHECK(preset(AudioOccluderMaterial::Cloth) == AudioMaterial{ .Transmission = 0.7f, .LowPass = 5000.0f });
			CHECK(preset(AudioOccluderMaterial::Metal) == AudioMaterial{ .Transmission = 0.15f, .LowPass = 600.0f });
			// A Custom occluder a script wrote out of range is clamped.
			CHECK(GetAudioOccluderMaterial(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Custom, .Transmission = 3.0f, .LowPass = -5.0f })
				== AudioMaterial{ .Transmission = 1.0f, .LowPass = 0.0f });
		}

		// The W72.2 review's finding 1: an entity whose collider is part of an ancestor's body (a radio on a static shelf, a
		// listener's head in its player's body) owns no body, yet its own collider never occludes it.
		TEST_CASE("AudioPropagation: the source's and the listener's own colliders never occlude them, in an ancestor's body too")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddRoom(scene, "Hall", glm::vec3(0.0f), glm::vec3(20.0f, 10.0f, 20.0f)));
			Entity shelf = Test::AddBoxBody(scene, "Shelf", glm::vec3(-4.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.1f, 0.5f), BodyType::Static);
			const UUID radio = Test::AddBoxBody(scene, "Radio", glm::vec3(0.0f, 0.4f, 0.0f), glm::vec3(0.3f), std::nullopt, shelf).GetUUID();
			Entity player = Test::AddBoxBody(scene, "Player", glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(0.4f, 0.9f, 0.4f), BodyType::Kinematic);
			const UUID head = Test::AddBoxBody(scene, "Head", glm::vec3(0.0f, 1.2f, 0.0f), glm::vec3(0.2f), std::nullopt, player).GetUUID();
			Scope<PlaySession> session = StartSession(fixture);

			const AudioOcclusionModel model;
			const auto propagate = [&session, &model](const std::array<UUID, 2>& ignored)
			{
				const Result<AudioPropagation> propagation = ComputeAudioPropagation(session->GetScene(), session->GetPhysics(), model,
					AudioPropagationRequest{ .From = glm::vec3(-4.0f, 0.4f, 0.0f), .To = glm::vec3(4.0f, 1.2f, 0.0f), .IgnoredEntities = ignored });
				REQUIRE_MESSAGE(propagation.has_value(), propagation.error().ToString());
				return *propagation;
			};
			// The radio heard from inside the head: neither box is crossed.
			CHECK(propagate({ radio, head }).Gain == 1.0f);
			// Either box not ignored is one crossing of the default material.
			CHECK(propagate({ radio, UUID() }).Gain == doctest::Approx(0.25f));
			CHECK(propagate({ UUID(), head }).Gain == doctest::Approx(0.25f));
		}

		// The regression case of the two-way cast: a single cast from one side misses a single-sided wall's back faces.
		TEST_CASE("AudioPropagation: a single-sided wall occludes from either side and a closed mesh counts once")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			const AssetHandle quadMesh(0xA0D10001);
			const AssetHandle cubeMesh(0xA0D10002);
			assets.Publish(quadMesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Quad)), "Assets/Models/Sheet.mesh");
			assets.Publish(cubeMesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), "Assets/Models/Crate.mesh");
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddRoom(scene, "Hall", glm::vec3(0.0f), glm::vec3(20.0f, 10.0f, 20.0f)));
			const auto addMesh = [&scene](std::string_view name, AssetHandle mesh, const glm::vec3& position, const glm::vec3& scale)
			{
				Entity entity = scene.CreateEntity(std::string(name));
				entity.Patch<TransformComponent>([&position, &scale](TransformComponent& transform)
				{
					transform.Translation = position;
					transform.Scale = scale;
				});
				MeshColliderComponent collider;
				collider.Mesh.SetHandle(mesh);
				entity.AddComponent<MeshColliderComponent>(collider);
			};
			// A one-quad sheet facing +Z, and a closed cube.
			addMesh("Sheet", quadMesh, glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(6.0f, 6.0f, 1.0f));
			addMesh("Crate", cubeMesh, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(2.0f));
			Scope<PlaySession> session = StartSession(fixture, &assets);

			const AudioOcclusionModel model;
			const glm::vec3 front(-4.7f, 0.7f, 5.0f);
			const glm::vec3 back(-4.7f, 0.7f, -5.0f);
			CHECK(Propagate(*session, model, front, back).Gain == doctest::Approx(0.25f));
			CHECK(Propagate(*session, model, back, front).Gain == doctest::Approx(0.25f));
			CHECK(Propagate(*session, model, front, back).LowPass == 1200.0f);
			CHECK(Propagate(*session, model, back, front).LowPass == 1200.0f);
			const glm::vec3 near(5.3f, 0.7f, -5.0f);
			const glm::vec3 far(5.3f, 0.7f, 5.0f);
			CHECK(Propagate(*session, model, near, far).Gain == doctest::Approx(0.25f));
			CHECK(Propagate(*session, model, far, near).Gain == doctest::Approx(0.25f));
			// The W72.2 review's finding 3: through the sheet's and the cube's centres, across the edges their triangles share,
			// one crossing each way.
			CHECK(Propagate(*session, model, glm::vec3(-5.0f, 0.0f, 5.0f), glm::vec3(-5.0f, 0.0f, -5.0f)).Gain == doctest::Approx(0.25f));
			CHECK(Propagate(*session, model, glm::vec3(-5.0f, 0.0f, -5.0f), glm::vec3(-5.0f, 0.0f, 5.0f)).Gain == doctest::Approx(0.25f));
			CHECK(Propagate(*session, model, glm::vec3(5.0f, 0.0f, -5.0f), glm::vec3(5.0f, 0.0f, 5.0f)).Gain == doctest::Approx(0.25f));
		}

		TEST_CASE("AudioPropagation: a point's room is the highest-priority room holding it, ties in canonical order")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const Entity hall = AddRoom(scene, "Hall", glm::vec3(0.0f), glm::vec3(5.0f), 0);
			const Entity first = AddRoom(scene, "First", glm::vec3(0.0f), glm::vec3(2.0f), 1);
			Entity second = AddRoom(scene, "Second", glm::vec3(0.0f), glm::vec3(2.0f), 1);
			// A room turned 45 degrees about Y and stretched along its own X: 2 m half along that axis.
			Entity turned = AddRoom(scene, "Turned", glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(1.0f));
			const glm::quat turn = glm::angleAxis(glm::radians(45.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			turned.Patch<TransformComponent>([&turn](TransformComponent& transform)
			{
				transform.Rotation = turn;
				transform.Scale = glm::vec3(2.0f, 1.0f, 1.0f);
			});
			const Entity middle = AddPortal(scene, "Middle", glm::vec3(0.0f));
			const Entity side = AddPortal(scene, "Side", glm::vec3(3.5f, 0.0f, 0.0f));
			const Entity edge = AddPortal(scene, "Edge", glm::vec3(0.0f, 0.0f, 4.9f));
			const Entity inside = AddPortal(scene, "Inside", glm::vec3(20.0f, 0.0f, 0.0f) + turn * glm::vec3(1.8f, 0.0f, 0.0f));
			const Entity beyond = AddPortal(scene, "Beyond", glm::vec3(20.0f, 0.0f, 0.0f) + turn * glm::vec3(2.3f, 0.0f, 0.0f));

			const auto rooms = [](const Entity& portal)
			{
				const std::optional<std::array<UUID, 2>> found = FindAudioPortalRooms(portal);
				REQUIRE(found.has_value());
				return *found;
			};
			CHECK(rooms(middle) == std::array<UUID, 2>{ first.GetUUID(), first.GetUUID() });
			CHECK(rooms(side) == std::array<UUID, 2>{ hall.GetUUID(), hall.GetUUID() });
			CHECK(rooms(edge) == std::array<UUID, 2>{ hall.GetUUID(), UUID() });
			CHECK(rooms(inside) == std::array<UUID, 2>{ turned.GetUUID(), turned.GetUUID() });
			CHECK(rooms(beyond) == std::array<UUID, 2>{ UUID(), UUID() });
			// The higher priority wins whatever the order.
			second.Patch<AudioRoomComponent>([](AudioRoomComponent& room)
			{
				room.Priority = 2;
			});
			CHECK(rooms(middle) == std::array<UUID, 2>{ second.GetUUID(), second.GetUUID() });
		}

		TEST_CASE("AudioPropagation: sound reaches another room through open portals over one and two hops, and Openness 0 closes a path")
		{
			Test::SceneTestFixture fixture;
			AddRoomsInARow(fixture.GetScene());
			Scope<PlaySession> session = StartSession(fixture);
			const AudioOcclusionModel model;
			const glm::vec3 listener(0.0f, 1.0f, 1.0f);
			const UUID door1 = FindEntity(*session, "/Door1").GetUUID();

			// One hop: 3 m to the door, 2 m on.
			AudioPropagation propagation = Propagate(*session, model, glm::vec3(0.0f, 1.0f, 6.0f), listener);
			CHECK_FALSE(propagation.Direct);
			CHECK(propagation.Portal == door1);
			CHECK(propagation.Gain == 1.0f);
			CHECK(propagation.LowPass == 0.0f);
			CHECK(propagation.Distance == doctest::Approx(5.0f));
			// Two hops: through Door1, then Door2.
			const glm::vec3 third(2.0f, 1.0f, 10.0f);
			propagation = Propagate(*session, model, third, listener);
			CHECK_FALSE(propagation.Direct);
			CHECK(propagation.Portal == door1);
			CHECK(propagation.Gain == 1.0f);
			CHECK(propagation.Distance == doctest::Approx(3.0 + std::sqrt(20.0) + 2.0).epsilon(1.0e-5));

			// A half-open door halves the path.
			SetOpenness(*session, "/Door2", 0.5f);
			CHECK(Propagate(*session, model, third, listener).Gain == 0.5f);
			// A closed door closes the path: the walls alone remain.
			SetOpenness(*session, "/Door1", 0.0f);
			propagation = Propagate(*session, model, glm::vec3(0.0f, 1.0f, 6.0f), listener);
			CHECK(propagation.Direct);
			CHECK(propagation.Gain == doctest::Approx(0.25f));
			CHECK(propagation.LowPass == 1200.0f);
			propagation = Propagate(*session, model, third, listener);
			CHECK(propagation.Direct);
			CHECK(propagation.Gain == doctest::Approx(0.0625f));
		}

		TEST_CASE("AudioPropagation: a path takes at most MaxPortals portals and none beyond MaxDistance")
		{
			Test::SceneTestFixture fixture;
			AddRoomsInARow(fixture.GetScene());
			Scope<PlaySession> session = StartSession(fixture);
			AudioOcclusionModel model;
			const glm::vec3 listener(0.0f, 1.0f, 1.0f);
			const glm::vec3 third(2.0f, 1.0f, 10.0f);

			model.MaxPortals = 1;
			CHECK(Propagate(*session, model, third, listener).Direct);
			CHECK_FALSE(Propagate(*session, model, glm::vec3(0.0f, 1.0f, 6.0f), listener).Direct);
			model.MaxPortals = 2;
			CHECK_FALSE(Propagate(*session, model, third, listener).Direct);

			// A source beyond MaxDistance is heard as it is: no cast, no search.
			model.MaxDistance = 5.0f;
			const AudioPropagation unheard = Propagate(*session, model, third, listener);
			CHECK(unheard == AudioPropagation{ .Gain = 1.0f, .LowPass = 0.0f, .Distance = glm::distance(third, listener), .Position = third });

			// A door beyond MaxDistance carries nothing, though the source is within it.
			FindEntity(*session, "/Door1").Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.5f, 1.0f, 4.0f);
			});
			const glm::vec3 near(0.0f, 1.0f, 5.0f);
			AudioPropagation propagation = Propagate(*session, model, near, listener);
			CHECK(propagation.Direct);
			CHECK(propagation.Gain == doctest::Approx(0.25f));
			model.MaxDistance = 6.0f;
			propagation = Propagate(*session, model, near, listener);
			CHECK_FALSE(propagation.Direct);
			CHECK(propagation.Distance == doctest::Approx(std::sqrt(4.5 * 4.5 + 9.0) + std::sqrt(4.5 * 4.5 + 1.0)).epsilon(1.0e-5));
		}

		TEST_CASE("AudioPropagation: a portal path is heard from the listener's doorway at the path's length")
		{
			Test::SceneTestFixture fixture;
			AddRoomsInARow(fixture.GetScene());
			Scope<PlaySession> session = StartSession(fixture);
			const AudioOcclusionModel model;

			// From the listener towards the door it hears through, at the path's length.
			const glm::vec3 source(1.0f, 1.0f, 6.0f);
			AudioPropagation propagation = Propagate(*session, model, source, glm::vec3(0.0f, 1.0f, 1.0f));
			REQUIRE_FALSE(propagation.Direct);
			const float length = 3.0f + std::sqrt(5.0f);
			CHECK(propagation.Distance == doctest::Approx(length));
			CHECK(Test::ApproxEqual(propagation.Position, glm::vec3(0.0f, 1.0f, 1.0f + length), 1.0e-4f));

			// A listener at the doorway's centre hears along the source's direction, from the source.
			const glm::vec3 doorway(0.0f, 1.0f, 4.0f);
			propagation = Propagate(*session, model, source, doorway);
			REQUIRE_FALSE(propagation.Direct);
			CHECK(propagation.Distance == doctest::Approx(std::sqrt(5.0f)));
			CHECK(Test::ApproxEqual(propagation.Position, source, 1.0e-4f));
			// At the listener itself, the source is heard there.
			propagation = Propagate(*session, model, doorway, doorway);
			CHECK(propagation.Position == doorway);
			CHECK(propagation.Distance == 0.0f);
			CHECK(std::isfinite(propagation.Gain));
		}

		TEST_CASE("AudioPropagation: between two outdoor points the direct path is floored by the project's Diffraction, and an outdoor portal carries sound round a corner")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddBoxBody(scene, "Building", glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(3.0f), BodyType::Static));
			Scope<PlaySession> session = StartSession(fixture);
			const AudioOcclusionModel model;

			// In no room, both ends are outdoors: the building's 0.25 and 1,200 Hz are floored to 0.35 and 2,500 Hz.
			AudioPropagation propagation = Propagate(*session, model, glm::vec3(-6.0f, 1.0f, 0.0f), glm::vec3(6.0f, 1.0f, 0.0f));
			CHECK(propagation.Direct);
			CHECK(propagation.Gain == doctest::Approx(0.35f));
			CHECK(propagation.LowPass == 2500.0f);
			// A Diffraction without a low-pass never muffles the floored path.
			AudioOcclusionModel open = model;
			open.Diffraction.LowPass = 0.0f;
			CHECK(Propagate(*session, open, glm::vec3(-6.0f, 1.0f, 0.0f), glm::vec3(6.0f, 1.0f, 0.0f)).LowPass == 0.0f);

			// Indoors at one end, no floor.
			Entity hut = AddRoom(session->GetScene(), "Hut", glm::vec3(6.0f, 1.0f, 0.0f), glm::vec3(1.0f));
			propagation = Propagate(*session, model, glm::vec3(-6.0f, 1.0f, 0.0f), glm::vec3(6.0f, 1.0f, 0.0f));
			CHECK(propagation.Gain == doctest::Approx(0.25f));
			CHECK(propagation.LowPass == 1200.0f);
			// An Outdoor room is outdoors.
			hut.Patch<AudioRoomComponent>([](AudioRoomComponent& room)
			{
				room.Outdoor = true;
			});
			CHECK(Propagate(*session, model, glm::vec3(-6.0f, 1.0f, 0.0f), glm::vec3(6.0f, 1.0f, 0.0f)).Gain == doctest::Approx(0.35f));

			// A yard west of the building and a street north of it, joined by a corner portal facing +X.
			static_cast<void>(AddRoom(session->GetScene(), "Yard", glm::vec3(-8.0f, 1.5f, 0.0f), glm::vec3(5.0f, 3.0f, 10.0f), 0, true));
			static_cast<void>(AddRoom(session->GetScene(), "Street", glm::vec3(3.5f, 1.5f, 8.0f), glm::vec3(6.5f, 3.0f, 5.0f), 0, true));
			const Entity corner = AddPortal(session->GetScene(), "Corner", glm::vec3(-3.0f, 1.0f, 6.0f),
				glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f)), glm::vec3(2.0f, 2.0f, 0.1f));
			const glm::vec3 yard(-6.0f, 1.0f, 0.0f);
			const glm::vec3 street(3.0f, 1.0f, 6.0f);
			propagation = Propagate(*session, model, yard, street);
			CHECK_FALSE(propagation.Direct);
			CHECK(propagation.Portal == corner.GetUUID());
			CHECK(propagation.Gain == 1.0f);
			const float length = 6.0f + std::sqrt(45.0f);
			CHECK(propagation.Distance == doctest::Approx(length));
			CHECK(Test::ApproxEqual(propagation.Position, glm::vec3(3.0f - length, 1.0f, 6.0f), 1.0e-4f));
			// A nearly closed corner is quieter than the floor, which then wins.
			SetOpenness(*session, "/Corner", 0.2f);
			propagation = Propagate(*session, model, yard, street);
			CHECK(propagation.Direct);
			CHECK(propagation.Gain == doctest::Approx(0.35f));
		}

		// M72's W72.3 (decision 3G's per-tick lever, taken for Perf's audio/Audibility25/tickMs): the gameplay query's memo of
		// the listener side answers as a fresh build does, never a stale copy (its key: ComputeAudioPropagation's comment).
		TEST_CASE("AudioPropagation: the gameplay query builds the listener side once per tick and listener, and follows every change")
		{
			Test::SceneTestFixture fixture;
			AddRoomsInARow(fixture.GetScene());
			Scope<PlaySession> session = StartSession(fixture);
			Scene& scene = session->GetScene();
			const glm::vec3 ear(0.0f, 1.0f, 1.0f);
			const auto query = [&session, &scene](const glm::vec3& to, uint64_t tick, const AudioOcclusionModel& model)
			{
				const Result<AudioPropagation> propagation = ComputeAudioPropagation(scene, session->GetPhysics(), model,
					AudioPropagationRequest{ .From = glm::vec3(0.0f, 1.0f, 6.0f), .To = to, .Tick = tick });
				REQUIRE_MESSAGE(propagation.has_value(), propagation.error().ToString());
				return *propagation;
			};
			const AudioOcclusionModel model;
			const AudioPropagation first = query(ear, 7, model);
			CHECK_FALSE(first.Direct);
			// The same tick and listener: the memo answers, visiting no room or portal again.
			const uint64_t visited = scene.GetEntitiesVisited();
			CHECK(query(ear, 7, model) == first);
			CHECK(scene.GetEntitiesVisited() == visited);
			// Another tick builds it again, to the same answer.
			CHECK(query(ear, 8, model) == first);
			CHECK(scene.GetEntitiesVisited() > visited);
			// A door shut within the tick is heard at once.
			SetOpenness(*session, "/Door1", 0.0f);
			const AudioPropagation shut = query(ear, 8, model);
			CHECK(shut.Direct);
			CHECK(shut.Gain == doctest::Approx(0.25f));
			// The model and the listener are part of the key.
			AudioOcclusionModel softer;
			softer.Default.Transmission = 0.5f;
			CHECK(query(ear, 8, softer).Gain == doctest::Approx(0.5f));
			CHECK(query(ear, 8, model).Gain == doctest::Approx(0.25f));
			const glm::vec3 nearer(0.0f, 1.0f, 2.0f);
			CHECK(query(nearer, 8, model).Distance == doctest::Approx(4.0f));
			SetOpenness(*session, "/Door1", 1.0f);
			CHECK(query(ear, 8, model) == first);
			// The W72.3 review's finding 1: a request at the heard poses reads the interpolation alpha, which no key follows, so
			// it builds a graph of its own every time.
			const uint64_t memoized = scene.GetEntitiesVisited();
			for (int request = 0; request < 2; ++request)
			{
				const Result<AudioPropagation> heard = ComputeAudioPropagation(scene, session->GetPhysics(), model,
					AudioPropagationRequest{ .From = glm::vec3(0.0f, 1.0f, 6.0f), .To = ear, .Poses = AudioPoseRule::Heard, .Tick = 8 });
				REQUIRE(heard.has_value());
			}
			CHECK(scene.GetEntitiesVisited() == memoized + 2 * 5);
			CHECK(query(ear, 8, model) == first);
			CHECK(scene.GetEntitiesVisited() == memoized + 2 * 5);
		}

		// The W72.3 review's finding 1: physics writes a body's Transform directly (the step's write-back, MoveKinematic,
		// Teleport), which moves no revision; the memo keys on the scene's Transform write count, so a room a body carries is
		// read where the body put it.
		TEST_CASE("AudioPropagation: the gameplay query's memo follows a room its body moves within the tick")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(AddRoom(scene, "Hall", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(20.0f, 10.0f, 20.0f)));
			// A kinematic lift (its own collider a floor plate under the car) carrying the Car room, a wall towards +Z and the
			// CarDoor portal on it, half open.
			Entity lift = Test::AddBoxBody(scene, "Lift", glm::vec3(0.0f), glm::vec3(2.0f, 0.1f, 2.0f), BodyType::Kinematic);
			Entity car = scene.CreateEntity("Car", lift);
			car.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 1.5f, 0.0f);
			});
			car.AddComponent<AudioRoomComponent>(AudioRoomComponent{ .HalfExtents = glm::vec3(2.0f, 1.4f, 2.0f), .Priority = 1 });
			Entity wall = Test::AddBoxBody(scene, "CarWall", glm::vec3(0.0f, 1.5f, 2.0f), glm::vec3(2.0f, 1.4f, 0.1f), std::nullopt, lift);
			wall.AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Custom, .Transmission = 0.1f, .LowPass = 0.0f });
			Entity door = scene.CreateEntity("CarDoor", lift);
			door.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 1.0f, 2.0f);
			});
			door.AddComponent<AudioPortalComponent>(AudioPortalComponent{ .Openness = 0.5f });
			Scope<PlaySession> session = StartSession(fixture);
			Scene& running = session->GetScene();

			const AudioOcclusionModel model;
			const auto query = [&session, &running, &model](uint64_t tick)
			{
				const Result<AudioPropagation> propagation = ComputeAudioPropagation(running, session->GetPhysics(), model,
					AudioPropagationRequest{ .From = glm::vec3(0.0f, 1.0f, 0.0f), .To = glm::vec3(0.0f, 1.0f, 6.0f), .Tick = tick });
				REQUIRE_MESSAGE(propagation.has_value(), propagation.error().ToString());
				return *propagation;
			};
			// The talker in the car is heard through its half-open door.
			const AudioPropagation inCar = query(7);
			CHECK_FALSE(inCar.Direct);
			CHECK(inCar.Portal == FindEntity(*session, "/Lift/CarDoor").GetUUID());
			CHECK(inCar.Gain == 0.5f);

			// The lift moves up at once (its body follows at the next step): the talker is left in the hall, behind the wall the
			// body has not swept yet. The same tick's query answers as a fresh build does.
			const uint64_t revision = running.GetRevision();
			REQUIRE(session->GetPhysics().MoveKinematic(FindEntity(*session, "/Lift").GetUUID(), glm::vec3(0.0f, 50.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)).has_value());
			CHECK(running.GetRevision() == revision);
			const AudioPropagation moved = query(7);
			CHECK(moved == query(8));
			CHECK(moved.Direct);
			CHECK(moved.Gain == doctest::Approx(0.1f));
		}

		TEST_CASE("AudioPropagation: the audibility follows the source's distance law as miniaudio's three laws do")
		{
			const AudioPropagation at10{ .Gain = 1.0f, .Distance = 10.0f };
			const AudioSpatialization inverse{ .Model = Attenuation::Inverse, .MinDistance = 1.0f, .MaxDistance = 50.0f, .Rolloff = 1.0f };
			CHECK(ComputeAudioAudibility(at10, inverse) == doctest::Approx(1.0 / (1.0 + 9.0)));
			AudioSpatialization linear = inverse;
			linear.Model = Attenuation::Linear;
			CHECK(ComputeAudioAudibility(at10, linear) == doctest::Approx(1.0 - 9.0 / 49.0));
			AudioSpatialization exponential = inverse;
			exponential.Model = Attenuation::Exponential;
			exponential.Rolloff = 2.0f;
			CHECK(ComputeAudioAudibility(at10, exponential) == doctest::Approx(0.01));
			AudioSpatialization none = inverse;
			none.Model = Attenuation::None;
			CHECK(ComputeAudioAudibility(at10, none) == 1.0f);

			// The distance is clamped to the range; within MinDistance, full; the gain multiplies; a steep linear law stops at 0.
			CHECK(ComputeAudioAudibility(AudioPropagation{ .Gain = 1.0f, .Distance = 500.0f }, inverse) == doctest::Approx(1.0 / 50.0));
			CHECK(ComputeAudioAudibility(AudioPropagation{ .Gain = 1.0f, .Distance = 0.5f }, inverse) == 1.0f);
			CHECK(ComputeAudioAudibility(AudioPropagation{ .Gain = 0.25f, .Distance = 10.0f }, inverse) == doctest::Approx(0.025));
			linear.Rolloff = 6.0f;
			CHECK(ComputeAudioAudibility(at10, linear) == 0.0f);
			// A range without length does not attenuate, as miniaudio's laws.
			const AudioSpatialization flat{ .Model = Attenuation::Inverse, .MinDistance = 5.0f, .MaxDistance = 5.0f };
			CHECK(ComputeAudioAudibility(AudioPropagation{ .Gain = 0.5f, .Distance = 40.0f }, flat) == 0.5f);
		}
	}

}
