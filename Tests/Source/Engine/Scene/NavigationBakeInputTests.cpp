#include "TestsPCH.h"
#include "Engine/Scene/NavigationBakeInput.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CapsuleColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavModifierComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/NavigationValidation.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/AssetTestFixture.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/NavigationTestScene.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// The navigation bake's input (Scene/NavigationBakeInput.h; Docs/Decisions/0045-m30-navigation.md decision 6): what the bake
// reads of a scene, its triangulation of every collider kind, its modifiers and its hash.

namespace Engine {

	namespace {

		// The arena's bake input hash with the layers of MakeLayers, recorded on engine 0.9.0's bake input code (M51,
		// Docs/Decisions/0070-m51-tiled-navigation.md decision 3D: a scene without links hashes as before, so committed meshes
		// stay current; NavigationBakeInput.cpp was unchanged from the base when it was recorded).
		constexpr uint64_t ArenaBakeInputHash = 0x6ea4736411297b22ULL;

		// The island scene and the world's navigation mesh of the world-islands case (M51's W51.4).
		constexpr AssetHandle IslandHandle{ 0x5104000000000001 };
		constexpr AssetHandle MeshHandle{ 0x5104000000000002 };

		// A Navigation component on its own entity, with `layers`.
		void AddNavigation(Scene& scene, std::vector<std::string> layers = {})
		{
			Entity entity = scene.CreateEntity("Navigation");
			NavigationComponent navigation;
			navigation.Layers = std::move(layers);
			entity.AddComponent<NavigationComponent>(navigation);
		}

		// A layer table of "Default" and "Props", every pair colliding.
		PhysicsLayerTable MakeLayers()
		{
			const std::vector<std::string> names = { "Default", "Props" };
			const std::vector<std::vector<std::string>> pairs = { { "Default", "Default" }, { "Default", "Props" }, { "Props", "Props" } };
			Result<PhysicsLayerTable> layers = PhysicsLayerTable::Create(names, pairs);
			REQUIRE_MESSAGE(layers.has_value(), layers.error().ToString());
			return std::move(*layers);
		}

		// The unit normal of triangle `triangle` of `input` (cross(b - a, c - a)).
		glm::vec3 TriangleNormal(const NavigationBakeInput& input, size_t triangle)
		{
			const glm::vec3& a = input.Vertices[input.Indices[triangle * 3]];
			const glm::vec3& b = input.Vertices[input.Indices[triangle * 3 + 1]];
			const glm::vec3& c = input.Vertices[input.Indices[triangle * 3 + 2]];
			return glm::normalize(glm::cross(b - a, c - a));
		}

		// The input's triangles' outward check: every triangle's normal points away from `center`.
		bool FacesOutward(const NavigationBakeInput& input, const glm::vec3& center)
		{
			for (size_t triangle = 0; triangle < input.Indices.size() / 3; ++triangle)
			{
				const glm::vec3 centroid = (input.Vertices[input.Indices[triangle * 3]] + input.Vertices[input.Indices[triangle * 3 + 1]]
											   + input.Vertices[input.Indices[triangle * 3 + 2]])
					/ 3.0f;
				if (glm::dot(TriangleNormal(input, triangle), centroid - center) <= 0.0f)
					return false;
			}
			return true;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("NavigationBakeInput: a scene without a Navigation component or with settings out of range is refused")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			const Result<NavigationBakeInput> none = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_FALSE(none.has_value());
			CHECK(none.error().GetCode() == ErrorCode::NotFound);

			// A disabled Navigation is no Navigation.
			AddNavigation(scene);
			Entity navigation = scene.FindEntityByPath("/Navigation");
			navigation.SetActive(false);
			CHECK(CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager()).error().GetCode() == ErrorCode::NotFound);
			navigation.SetActive(true);
			REQUIRE(CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager()).has_value());

			// A layer the project does not define, and settings out of range.
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.Layers = { "Lava" };
			});
			CHECK(CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager()).error().GetCode() == ErrorCode::Validation);
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.Layers.clear();
				settings.AgentTypes.clear();
			});
			CHECK(CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager()).error().GetCode() == ErrorCode::Validation);
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.AgentTypes = { NavAgentType{}, NavAgentType{} };
			});
			CHECK(CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager()).error().GetCode() == ErrorCode::Validation);
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.AgentTypes = { NavAgentType{ .Radius = 50.0f } };
			});
			CHECK(CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager()).error().GetCode() == ErrorCode::Validation);
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.AgentTypes = { NavAgentType{} };
				settings.CellSize = 0.0f;
			});
			CHECK(CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager()).error().GetCode() == ErrorCode::Validation);
		}

		TEST_CASE("NavigationBakeInput: only static, solid, creatable bodies on the named layers are read")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			// An implicit static box: read (12 triangles).
			static_cast<void>(Test::AddBoxBody(scene, "Wall", glm::vec3(0.0f), glm::vec3(1.0f), std::nullopt));
			const Result<NavigationBakeInput> wall = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_MESSAGE(wall.has_value(), wall.error().ToString());
			CHECK(wall->Indices.size() == 36);
			CHECK(wall->Vertices.size() == 8);
			// Dynamic and Kinematic bodies, a trigger and a character: none is read.
			static_cast<void>(Test::AddBoxBody(scene, "Crate", glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic));
			static_cast<void>(Test::AddBoxBody(scene, "Lift", glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(0.5f), BodyType::Kinematic));
			Entity trigger = scene.CreateEntity("Trigger");
			trigger.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .IsTrigger = true });
			Entity hero = scene.CreateEntity("Hero");
			hero.AddComponent<CharacterControllerComponent>();
			const Result<NavigationBakeInput> moving = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE(moving.has_value());
			CHECK(moving->Indices == wall->Indices);
			CHECK(moving->Vertices == wall->Vertices);
			// A Static RigidBody on the Props layer: read with every layer, left out when the Navigation names only Default.
			Entity shelf = Test::AddBoxBody(scene, "Shelf", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.5f), BodyType::Static);
			Test::PatchRigidBody(shelf, [](RigidBodyComponent& body)
			{
				body.Layer = "Props";
			});
			const Result<NavigationBakeInput> every = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE(every.has_value());
			CHECK(every->Indices.size() == 72);
			scene.FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.Layers = { "Default" };
			});
			const Result<NavigationBakeInput> named = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE(named.has_value());
			CHECK(named->Indices.size() == 36);
			CHECK(named->SkippedBodies.empty());
		}

		TEST_CASE("NavigationBakeInput: boxes, spheres, capsules and meshes are triangulated in world space, facing outward")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			// A box turned a quarter turn about Y and moved: its corners in world space.
			Entity box = Test::AddBoxBody(scene, "Box", glm::vec3(2.0f, 1.0f, 3.0f), glm::vec3(1.0f, 0.5f, 2.0f), std::nullopt);
			box.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			});
			const Result<NavigationBakeInput> boxed = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_MESSAGE(boxed.has_value(), boxed.error().ToString());
			REQUIRE(boxed->Vertices.size() == 8);
			glm::vec3 low(1.0e9f);
			glm::vec3 high(-1.0e9f);
			for (const glm::vec3& vertex : boxed->Vertices)
			{
				low = glm::min(low, vertex);
				high = glm::max(high, vertex);
			}
			// The quarter turn swaps the box's X and Z extents.
			CHECK(low.x == doctest::Approx(0.0f).epsilon(1e-5));
			CHECK(high.x == doctest::Approx(4.0f).epsilon(1e-5));
			CHECK(low.y == doctest::Approx(0.5f).epsilon(1e-5));
			CHECK(high.z == doctest::Approx(4.0f).epsilon(1e-5));
			CHECK(FacesOutward(*boxed, glm::vec3(2.0f, 1.0f, 3.0f)));
			scene.DestroyEntity(box);

			// A sphere of radius 2: every vertex on its surface, both poles, every triangle outward.
			static_cast<void>(Test::AddSphereBody(scene, "Ball", glm::vec3(0.0f, 5.0f, 0.0f), 2.0f, std::nullopt));
			const Result<NavigationBakeInput> sphere = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE(sphere.has_value());
			CHECK(sphere->Vertices.size() == 2 + (NavBakeSphereRings - 1) * NavBakeSphereSegments);
			CHECK(sphere->Indices.size() == 3 * 2 * NavBakeSphereSegments * (NavBakeSphereRings - 1));
			for (const glm::vec3& vertex : sphere->Vertices)
				CHECK(glm::length(vertex - glm::vec3(0.0f, 5.0f, 0.0f)) == doctest::Approx(2.0f).epsilon(1e-5));
			CHECK(FacesOutward(*sphere, glm::vec3(0.0f, 5.0f, 0.0f)));
			scene.DestroyEntity(scene.FindEntityByPath("/Ball"));

			// A capsule of radius 0.5 and half height 1 along Y: its top pole 1.5 m above its centre, every triangle outward.
			Entity capsule = scene.CreateEntity("Post");
			capsule.AddComponent<CapsuleColliderComponent>(CapsuleColliderComponent{ .Radius = 0.5f, .HalfHeight = 1.0f });
			const Result<NavigationBakeInput> post = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE(post.has_value());
			CHECK(post->Vertices.size() == 2 + NavBakeSphereRings * NavBakeSphereSegments);
			float top = -1.0e9f;
			for (const glm::vec3& vertex : post->Vertices)
				top = std::max(top, vertex.y);
			CHECK(top == doctest::Approx(1.5f).epsilon(1e-5));
			CHECK(FacesOutward(*post, glm::vec3(0.0f)));
			scene.DestroyEntity(capsule);

			// A mesh collider, convex or not, is its mesh's triangles: the built-in cube's 12.
			for (const bool convex : { false, true })
			{
				CAPTURE(convex);
				Entity mesh = scene.CreateEntity("Rock");
				mesh.AddComponent<MeshColliderComponent>(
					MeshColliderComponent{ .Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh), .Convex = convex });
				const Result<NavigationBakeInput> rock = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
				REQUIRE_MESSAGE(rock.has_value(), rock.error().ToString());
				CHECK(rock->Indices.size() == 36);
				CHECK(FacesOutward(*rock, glm::vec3(0.0f)));
				scene.DestroyEntity(mesh);
			}
		}

		// The height field's cells, two triangles each, split along the diagonal and facing up as the terrain's surface is
		// (Asset/TerrainGeometry.h): every triangle lies in the surface's plane at its centroid, its normal the surface's.
		TEST_CASE("NavigationBakeInput: a terrain collider is its height field's cells, split and facing as the terrain's surface")
		{
			constexpr AssetHandle Bowl{ 0x4e41u };
			constexpr uint32_t Samples = 5;
			Test::InMemoryAssetManager assets;
			// Bowed along both axes, so a cell's two triangles are different planes and a wrong split would leave the surface.
			auto heightfield = CreateRef<HeightfieldData>(MakeFlatHeightfield(Samples));
			for (uint32_t z = 0; z < Samples; ++z)
			{
				for (uint32_t x = 0; x < Samples; ++x)
					heightfield->Heights[x + Samples * z] = static_cast<uint16_t>(x * x * 2000 + z * z * 1500);
			}
			assets.Publish(Bowl, heightfield, "Assets/Terrain/Bowl.heightfield");
			const TerrainExtent extent{ .Size = glm::vec2(8.0f, 6.0f), .HeightScale = 4.0f };
			const glm::vec3 origin(1.0f, 2.0f, 3.0f);

			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			Entity terrain = scene.CreateEntity("Terrain");
			terrain.Patch<TransformComponent>([&origin](TransformComponent& transform)
			{
				transform.Translation = origin;
			});
			terrain.AddComponent<TerrainComponent>(TerrainComponent{
				.Heightfield = TypedAssetHandle<AssetType::Heightfield>(Bowl), .Size = extent.Size, .HeightScale = extent.HeightScale });
			terrain.AddComponent<TerrainColliderComponent>();
			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets);
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			CHECK(input->SkippedBodies.empty());
			CHECK(input->Vertices.size() == Samples * Samples);
			REQUIRE(input->Indices.size() == 3 * 2 * (Samples - 1) * (Samples - 1));
			for (size_t triangle = 0; triangle < input->Indices.size() / 3; ++triangle)
			{
				CAPTURE(triangle);
				const glm::vec3 centroid = (input->Vertices[input->Indices[triangle * 3]] + input->Vertices[input->Indices[triangle * 3 + 1]]
											   + input->Vertices[input->Indices[triangle * 3 + 2]])
					/ 3.0f;
				const glm::vec2 local(centroid.x - origin.x, centroid.z - origin.z);
				const std::optional<float> height = SampleTerrainHeight(*heightfield, extent, local);
				const std::optional<glm::vec3> normal = SampleTerrainNormal(*heightfield, extent, local);
				REQUIRE(height.has_value());
				REQUIRE(normal.has_value());
				CHECK(centroid.y - origin.y == doctest::Approx(*height).epsilon(1e-4));
				const glm::vec3 facing = TriangleNormal(*input, triangle);
				CHECK(facing.y > 0.0f);
				CHECK(glm::dot(facing, *normal) == doctest::Approx(1.0f).epsilon(1e-4));
			}
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3C): the bake reads a terrain through its collider's height
		// field, so a triangle with a hole sample (Asset/TerrainGeometry.h's hole rule) stays out, as Jolt drops it, and the
		// samples stay vertices; a field without holes gives the triangles, and the input hash, it gave before holes (the
		// hash below, recorded at W54.1; a field whose hole flags are all 0 hashes alike), so no committed navigation mesh of
		// a terrain goes stale.
		TEST_CASE("NavigationBakeInput: a terrain's hole triangles stay out of the bake, and a terrain without holes hashes as before")
		{
			constexpr AssetHandle Plain{ 0x4e42u };
			constexpr AssetHandle Zeroed{ 0x4e43u };
			constexpr AssetHandle Holed{ 0x4e44u };
			constexpr uint32_t Samples = 5;
			// Recorded at W54.1 with a field without holes, whose triangulation is the one before M54's.
			constexpr uint64_t PlainTerrainHash = 0x17e332648bb242d2ULL;
			Test::InMemoryAssetManager assets;
			auto plain = CreateRef<HeightfieldData>(MakeFlatHeightfield(Samples));
			for (uint32_t z = 0; z < Samples; ++z)
			{
				for (uint32_t x = 0; x < Samples; ++x)
					plain->Heights[x + Samples * z] = static_cast<uint16_t>(x * 3000 + z * 1000);
			}
			auto zeroed = CreateRef<HeightfieldData>(*plain);
			zeroed->Holes.assign(Samples * Samples, 0);
			auto holed = CreateRef<HeightfieldData>(*zeroed);
			holed->Holes[2 + Samples * 2] = 1;
			assets.Publish(Plain, plain, "Assets/Terrain/Plain.heightfield");
			assets.Publish(Zeroed, zeroed, "Assets/Terrain/Zeroed.heightfield");
			assets.Publish(Holed, holed, "Assets/Terrain/Holed.heightfield");
			const TerrainExtent extent{ .Size = glm::vec2(8.0f), .HeightScale = 4.0f };

			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			Entity terrain = scene.CreateEntity("Terrain");
			terrain.AddComponent<TerrainComponent>(
				TerrainComponent{ .Heightfield = TypedAssetHandle<AssetType::Heightfield>(Plain), .Size = extent.Size, .HeightScale = extent.HeightScale });
			terrain.AddComponent<TerrainColliderComponent>();
			const auto collect = [&scene, &assets]()
			{
				Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets);
				REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
				return std::move(*input);
			};
			const NavigationBakeInput full = collect();
			CHECK(full.Indices.size() == 3 * 2 * (Samples - 1) * (Samples - 1));
			CHECK(HashNavigationBakeInput(full) == PlainTerrainHash);
			const auto useHeightfield = [&terrain](AssetHandle handle)
			{
				terrain.Patch<TerrainComponent>([handle](TerrainComponent& component)
				{
					component.Heightfield = TypedAssetHandle<AssetType::Heightfield>(handle);
				});
			};
			useHeightfield(Zeroed);
			CHECK(HashNavigationBakeInput(collect()) == PlainTerrainHash);

			// The six triangles round sample (2, 2) go; the vertices stay; every kept triangle has a surface at its centroid.
			useHeightfield(Holed);
			const NavigationBakeInput cut = collect();
			CHECK(cut.Vertices.size() == Samples * Samples);
			REQUIRE(cut.Indices.size() == 3 * (2 * (Samples - 1) * (Samples - 1) - 6));
			for (size_t triangle = 0; triangle < cut.Indices.size() / 3; ++triangle)
			{
				CAPTURE(triangle);
				const glm::vec3 centroid =
					(cut.Vertices[cut.Indices[triangle * 3]] + cut.Vertices[cut.Indices[triangle * 3 + 1]] + cut.Vertices[cut.Indices[triangle * 3 + 2]]) / 3.0f;
				CHECK(SampleTerrainHeight(*holed, extent, glm::vec2(centroid.x, centroid.z)).has_value());
			}
			CHECK(HashNavigationBakeInput(cut) != PlainTerrainHash);
		}

		TEST_CASE("NavigationBakeInput: a body whose shape cannot be described adds no triangle and is listed as skipped")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			static_cast<void>(Test::AddBoxBody(scene, "Wall", glm::vec3(0.0f), glm::vec3(1.0f), std::nullopt));
			// A MeshCollider without a mesh, on an entity without a MeshRenderer: its shape cannot be described.
			Entity rock = scene.CreateEntity("Rock");
			rock.AddComponent<MeshColliderComponent>();
			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			CHECK(input->Indices.size() == 36);
			REQUIRE(input->SkippedBodies.size() == 1);
			CHECK(input->SkippedBodies[0] == rock.GetUUID());
		}

		TEST_CASE("NavigationBakeInput: a collider under a scaled and rotated parent is placed by its world transform, and a disabled one is not read")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			Entity parent = scene.CreateEntity("Parent");
			parent.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.0f, 1.0f, -2.0f);
				transform.Rotation = glm::angleAxis(glm::radians(30.0f), glm::normalize(glm::vec3(0.0f, 1.0f, 1.0f)));
				transform.Scale = glm::vec3(2.0f, 2.0f, 2.0f);
			});
			Entity child = Test::AddBoxBody(scene, "Child", glm::vec3(1.0f, 0.0f, 0.5f), glm::vec3(0.5f, 0.25f, 1.0f), std::nullopt, parent);
			child.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(45.0f), glm::vec3(1.0f, 0.0f, 0.0f));
			});
			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			REQUIRE(input->Vertices.size() == 8);
			// Every corner of the box, placed by the child's world matrix, is a vertex of the input.
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(child);
			for (uint32_t corner = 0; corner < 8; ++corner)
			{
				CAPTURE(corner);
				const glm::vec3 local((corner & 1U) != 0 ? 0.5f : -0.5f, (corner & 2U) != 0 ? 0.25f : -0.25f, (corner & 4U) != 0 ? 1.0f : -1.0f);
				const glm::vec3 expected(world * glm::vec4(local, 1.0f));
				CHECK(std::any_of(input->Vertices.begin(), input->Vertices.end(), [&expected](const glm::vec3& vertex)
				{
					return glm::length(vertex - expected) < 1.0e-4f;
				}));
			}
			CHECK(FacesOutward(*input, glm::vec3(world[3])));

			// Disabling the child, or its parent, leaves it out.
			child.SetActive(false);
			const Result<NavigationBakeInput> disabled = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE(disabled.has_value());
			CHECK(disabled->Vertices.empty());
			child.SetActive(true);
			parent.SetActive(false);
			const Result<NavigationBakeInput> hidden = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE(hidden.has_value());
			CHECK(hidden->Vertices.empty());
		}

		// A world pose that overflows (valid content: two far translations add up past float's range) would hand Recast
		// infinite coordinates; the input refuses it, naming the entity.
		TEST_CASE("NavigationBakeInput: a body or a NavModifier whose world placement is not finite is refused, naming its entity")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			Entity far = scene.CreateEntity("Far");
			far.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.0e38f, 0.0f, 0.0f);
			});
			Entity wall = Test::AddBoxBody(scene, "Wall", glm::vec3(3.0e38f, 0.0f, 0.0f), glm::vec3(1.0f), std::nullopt, far);
			const Result<NavigationBakeInput> body = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_FALSE(body.has_value());
			CHECK(body.error().GetCode() == ErrorCode::Validation);
			CHECK(body.error().GetMessageText().find(wall.GetUUID().ToString()) != std::string::npos);
			scene.DestroyEntity(wall);

			Entity hole = scene.CreateEntity("Hole", far);
			hole.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.0e38f, 0.0f, 0.0f);
			});
			hole.AddComponent<NavModifierComponent>();
			const Result<NavigationBakeInput> modifier = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_FALSE(modifier.has_value());
			CHECK(modifier.error().GetCode() == ErrorCode::Validation);
			CHECK(modifier.error().GetMessageText().find(hole.GetUUID().ToString()) != std::string::npos);
		}

		TEST_CASE("NavigationBakeInput: a mirrored collider keeps its triangles facing outward")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			Entity box = Test::AddBoxBody(scene, "Mirrored", glm::vec3(0.0f), glm::vec3(1.0f), std::nullopt);
			box.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(-1.0f, 1.0f, 1.0f);
			});
			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			REQUIRE(input->Indices.size() == 36);
			CHECK(FacesOutward(*input, glm::vec3(0.0f)));
		}

		TEST_CASE("NavigationBakeInput: a NavModifier is its box's yawed footprint and vertical extent, its pitch and roll ignored")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			Entity hole = scene.CreateEntity("Hole");
			hole.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(1.0f, 2.0f, 3.0f);
				transform.Scale = glm::vec3(2.0f, 1.0f, 1.0f);
				// A quarter turn of yaw and some pitch: the footprint turns, the sides stay vertical.
				transform.Rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f))
					* glm::angleAxis(glm::radians(20.0f), glm::vec3(0.0f, 0.0f, 1.0f));
			});
			hole.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::Cost, .Cost = 3.0f, .HalfExtents = glm::vec3(1.0f, 0.5f, 0.25f) });
			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			REQUIRE(input->Modifiers.size() == 1);
			const NavBakeModifier& modifier = input->Modifiers[0];
			CHECK(modifier.Entity == hole.GetUUID());
			CHECK(modifier.Kind == NavModifierKind::Cost);
			CHECK(modifier.Cost == 3.0f);
			CHECK(modifier.MinY == doctest::Approx(1.5f));
			CHECK(modifier.MaxY == doctest::Approx(2.5f));
			// The scaled box is 4 m along its X axis and 0.5 m along its Z; the quarter turn of yaw lays its X axis along -Z.
			glm::vec2 low(1.0e9f);
			glm::vec2 high(-1.0e9f);
			for (const glm::vec2& corner : modifier.Corners)
			{
				low = glm::min(low, corner);
				high = glm::max(high, corner);
			}
			CHECK(high.x - low.x == doctest::Approx(0.5f).epsilon(1e-4));
			CHECK(high.y - low.y == doctest::Approx(4.0f).epsilon(1e-4));
			CHECK((low + high).x / 2.0f == doctest::Approx(1.0f).epsilon(1e-4));
			CHECK((low + high).y / 2.0f == doctest::Approx(3.0f).epsilon(1e-4));
		}

		// The acceptance's half (Roadmap M30: "moving a wall makes project.validate report the bake as stale"): the hash follows
		// the static geometry, the modifiers and the settings, and nothing else.
		TEST_CASE("NavigationBakeInput: the hash follows the static geometry, the modifiers and the settings, and nothing else")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationArena(scene));
			const auto hash = [&scene, &assets]()
			{
				const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
				REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
				return HashNavigationBakeInput(*input);
			};
			const uint64_t baked = hash();
			CHECK(hash() == baked);
			CHECK(baked == ArenaBakeInputHash);

			// The mesh reference, a dynamic body and an entity without colliders change nothing.
			Entity navigation = scene.FindEntityByPath("/Navigation");
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.NavMesh = TypedAssetHandle<AssetType::NavMesh>(AssetHandle(0x1234));
			});
			static_cast<void>(Test::AddBoxBody(scene, "Crate", glm::vec3(1.0f, 3.0f, 1.0f), glm::vec3(0.5f), BodyType::Dynamic));
			static_cast<void>(scene.CreateEntity("Marker"));
			CHECK(hash() == baked);
			// Nor does a NotWalkable box's Cost, which the bake never reads.
			scene.FindEntityByPath("/Lava").Patch<NavModifierComponent>([](NavModifierComponent& modifier)
			{
				modifier.Cost = 7.0f;
			});
			CHECK(hash() == baked);

			// Moving a wall, changing a modifier or a setting each changes it.
			Entity pillar = scene.FindEntityByPath("/Pillar");
			pillar.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.x += 0.5f;
			});
			const uint64_t moved = hash();
			CHECK(moved != baked);
			scene.FindEntityByPath("/Mud").Patch<NavModifierComponent>([](NavModifierComponent& modifier)
			{
				modifier.Cost = 20.0f;
			});
			const uint64_t costlier = hash();
			CHECK(costlier != moved);
			navigation.Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.AgentTypes[1].Radius = 1.2f;
			});
			CHECK(hash() != costlier);
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3D): the links join the hash in a block of their own, written
		// only when the scene has links, so the arena hashes as the bake input of engine 0.9.0 did (the constant recorded on the
		// base's code, W51.1) and every committed mesh stays current; each of a link's fields moves it.
		TEST_CASE("NavigationBakeInput: the hash follows the links, and a scene without links hashes as before")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationArena(scene));
			const auto collect = [&scene, &assets]()
			{
				Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
				REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
				return std::move(*input);
			};
			CHECK(HashNavigationBakeInput(collect()) == ArenaBakeInputHash);
			// A disabled link reads nothing either.
			Entity link = Test::AddNavLink(scene, "Leap", glm::vec3(-6.0f, 0.0f, 2.0f), glm::vec3(-6.0f, 0.0f, 5.0f), NavLinkComponent{});
			link.SetActive(false);
			CHECK(HashNavigationBakeInput(collect()) == ArenaBakeInputHash);
			link.SetActive(true);
			const NavigationBakeInput input = collect();
			REQUIRE(input.Links.size() == 1);
			const NavBakeLink& baked = input.Links[0];
			CHECK(baked.Entity == link.GetUUID());
			CHECK(baked.Start == glm::vec3(-6.0f, 0.0f, 2.0f));
			CHECK(baked.End == glm::vec3(-6.0f, 0.0f, 5.0f));
			CHECK(baked.Kind == "Jump");
			uint64_t previous = HashNavigationBakeInput(input);
			CHECK(previous != ArenaBakeInputHash);
			// Each field moves it: the start, End, Bidirectional, Radius, Cost, AgentTypes and Kind.
			const std::vector<std::function<void()>> edits = {
				[&link]()
			{
				link.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation.x += 1.0f;
				});
			},
				[&link]()
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.End.z += 1.0f;
				});
			},
				[&link]()
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.Bidirectional = false;
				});
			},
				[&link]()
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.Radius = 0.75f;
				});
			},
				[&link]()
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.Cost = 3.0f;
				});
			},
				[&link]()
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.AgentTypes = { "Small" };
				});
			},
				[&link]()
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.Kind = "Leap";
				});
			},
			};
			for (size_t edit = 0; edit < edits.size(); ++edit)
			{
				CAPTURE(edit);
				edits[edit]();
				const uint64_t next = HashNavigationBakeInput(collect());
				CHECK(next != previous);
				previous = next;
			}
			// A link's fields outside the component's ranges are refused, naming its entity.
			link.Patch<NavLinkComponent>([](NavLinkComponent& component)
			{
				component.Kind.clear();
			});
			const Result<NavigationBakeInput> refused = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			CHECK(refused.error().GetMessageText().contains(link.GetUUID().ToString()));
		}

		// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decisions 3C and 3J item 8): every effectively enabled NavPassage,
		// in canonical order, its box as a NavModifier's of the same HalfExtents and its Cost; the hash's tagged passages block
		// follows the links' place only when the scene has passages, so the arena hashes as engine 0.9.0's code hashed it, and a
		// passage's run-time state (Open, Key, ClosedByObstacles) never moves the hash.
		TEST_CASE("NavigationBakeInput: passages are read in canonical order and hashed in a block of their own, so a scene without them hashes as before")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddNavigationArena(scene));
			const auto collect = [&scene, &assets]()
			{
				Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
				REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
				return std::move(*input);
			};
			CHECK(HashNavigationBakeInput(collect()) == ArenaBakeInputHash);
			// A disabled passage reads nothing.
			Entity front = Test::AddNavPassage(scene, "Front", glm::vec3(-2.0f, 0.0f, 2.0f), glm::vec3(0.6f, 1.25f, 1.0f));
			front.SetActive(false);
			CHECK(HashNavigationBakeInput(collect()) == ArenaBakeInputHash);
			front.SetActive(true);
			Entity back = Test::AddNavPassage(scene, "Back", glm::vec3(2.0f, 0.5f, -2.0f), glm::vec3(0.5f, 1.0f, 1.5f),
				NavPassageComponent{ .Cost = 3.0f, .Open = false, .Key = "Inn", .ClosedByObstacles = true });
			back.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Rotation = glm::angleAxis(glm::radians(30.0f), glm::vec3(0.0f, 1.0f, 0.0f));
				transform.Scale = glm::vec3(2.0f, 1.0f, 1.0f);
			});
			const NavigationBakeInput input = collect();
			REQUIRE(input.Passages.size() == 2);
			std::vector<UUID> canonical;
			scene.ForEachCanonical([&canonical](ConstEntity entity)
			{
				if (entity.HasComponent<NavPassageComponent>())
					canonical.push_back(entity.GetUUID());
			});
			CHECK(input.Passages[0].Entity == canonical[0]);
			CHECK(input.Passages[1].Entity == canonical[1]);
			const NavBakePassage& baked = input.Passages[0].Entity == back.GetUUID() ? input.Passages[0] : input.Passages[1];
			CHECK(baked.Cost == 3.0f);
			// The box is the one a NavModifier of the same HalfExtents on the entity makes.
			back.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::NotWalkable, .HalfExtents = glm::vec3(0.5f, 1.0f, 1.5f) });
			const NavigationBakeInput withModifier = collect();
			back.RemoveComponent<NavModifierComponent>();
			const auto modifier = std::find_if(withModifier.Modifiers.begin(), withModifier.Modifiers.end(), [&back](const NavBakeModifier& candidate)
			{
				return candidate.Entity == back.GetUUID();
			});
			REQUIRE(modifier != withModifier.Modifiers.end());
			CHECK(baked.Corners == modifier->Corners);
			CHECK(baked.MinY == modifier->MinY);
			CHECK(baked.MaxY == modifier->MaxY);
			// The bytes: the input without its passages', then the tagged block ("PASS", the count, each passage's entity, its
			// four corners, its vertical extent and its cost).
			NavigationBakeInput without = input;
			without.Passages.clear();
			const Buffer all = SerializeNavigationBakeInput(input);
			const Buffer base = SerializeNavigationBakeInput(without);
			REQUIRE(all.size() == base.size() + 8 + 2 * (8 + 8 * 4 + 3 * 4));
			CHECK(std::equal(base.begin(), base.end(), all.begin()));
			CHECK(static_cast<char>(all[base.size()]) == 'P');
			CHECK(static_cast<char>(all[base.size() + 3]) == 'S');
			CHECK(HashNavigationBakeInput(without) == ArenaBakeInputHash);
			// The run-time state never moves the hash; the box, its placement and the cost do.
			const uint64_t current = HashNavigationBakeInput(input);
			back.Patch<NavPassageComponent>([](NavPassageComponent& passage)
			{
				passage.Open = true;
				passage.Key = "Workshop";
				passage.ClosedByObstacles = false;
			});
			CHECK(HashNavigationBakeInput(collect()) == current);
			uint64_t previous = current;
			const std::vector<std::function<void()>> edits = {
				[&back]()
			{
				back.Patch<NavPassageComponent>([](NavPassageComponent& passage)
				{
					passage.HalfExtents.z = 2.0f;
				});
			},
				[&back]()
			{
				back.Patch<NavPassageComponent>([](NavPassageComponent& passage)
				{
					passage.Cost = 4.0f;
				});
			},
				[&front]()
			{
				front.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation.y += 0.5f;
				});
			},
			};
			for (size_t edit = 0; edit < edits.size(); ++edit)
			{
				CAPTURE(edit);
				edits[edit]();
				const uint64_t next = HashNavigationBakeInput(collect());
				CHECK(next != previous);
				previous = next;
			}
			// A Cost outside the component's range is refused, naming the passage's entity.
			back.Patch<NavPassageComponent>([](NavPassageComponent& passage)
			{
				passage.Cost = 0.5f;
			});
			const Result<NavigationBakeInput> refused = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			CHECK(refused.error().GetMessageText().contains(back.GetUUID().ToString()));
			// A box beyond the mesh's coordinate range (the passage table holds it) is refused, naming its entity (the W73.1
			// review's finding 8).
			back.Patch<NavPassageComponent>([](NavPassageComponent& passage)
			{
				passage.Cost = 1.0f;
			});
			front.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.x = 2.0e9f;
			});
			const Result<NavigationBakeInput> far = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
			REQUIRE_FALSE(far.has_value());
			CHECK(far.error().GetCode() == ErrorCode::Validation);
			CHECK(far.error().GetMessageText().contains(front.GetUUID().ToString()));
		}

		// M51 (the W51.2 review): the bake input refuses a NavLink whose Radius or Cost lies outside the component's ranges,
		// one placed where a coordinate is not finite, and one beyond the navigation grid's reach, each naming the entity.
		TEST_CASE("NavigationBakeInput: a NavLink outside its ranges, not finite or beyond the grid's reach is refused, naming it")
		{
			Test::AssetTestFixture assets;
			assets.OpenProject();
			const auto refused = [&assets](const std::function<void(Entity&)>& edit)
			{
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				static_cast<void>(Test::AddNavigationArena(scene));
				Entity link = Test::AddNavLink(scene, "Leap", glm::vec3(-6.0f, 0.0f, 2.0f), glm::vec3(-6.0f, 0.0f, 5.0f), NavLinkComponent{});
				edit(link);
				const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets.GetManager());
				REQUIRE_FALSE(input.has_value());
				CHECK(input.error().GetCode() == ErrorCode::Validation);
				CHECK(input.error().GetMessageText().contains(link.GetUUID().ToString()));
			};
			refused([](Entity& link)
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.Radius = 0.01f;
				});
			});
			refused([](Entity& link)
			{
				link.Patch<NavLinkComponent>([](NavLinkComponent& component)
				{
					component.Cost = 0.5f;
				});
			});
			// Two far translations that add up past float's range in the link's world transform.
			refused([](Entity& link)
			{
				Scene& scene = *link.GetScene();
				Entity parent = scene.CreateEntity("Far");
				parent.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(3.0e38f, 0.0f, 0.0f);
				});
				REQUIRE(scene.SetParent(link, parent, std::nullopt, false).has_value());
				link.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(3.0e38f, 0.0f, 0.0f);
				});
			});
			// A finite position far beyond the grid's reach.
			refused([](Entity& link)
			{
				link.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(1.0e30f, 0.0f, 0.0f);
				});
			});
		}

		// M51's W51.4 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3C; ADR 0060's phase 9 ledger, at M51's merge over
		// M50): a world scene's bake reads a copy of it with each effectively enabled anchor's island placed by PlaceSubScene
		// from the island's saved scene asset, the island's Navigation left out, and the scene itself unchanged; a world without
		// a gathered island reads as before, an island that does not load fails naming its anchor, and a saved island edit moves
		// the hash, so the world's mesh is NAV_MESH_STALE.
		TEST_CASE("NavigationBakeInput: a world's bake gathers each SubScene anchor's island under it, and an island's edit makes the world's mesh stale")
		{
			Test::InMemoryAssetManager assets;
			Test::SceneTestFixture fixture;
			Scene& world = fixture.GetScene();
			AddNavigation(world);
			static_cast<void>(Test::AddBoxBody(world, "Seabed", glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(10.0f, 0.5f, 10.0f), std::nullopt));
			const PhysicsLayerTable layers = MakeLayers();
			const auto collect = [&world, &layers, &assets]()
			{
				Result<NavigationBakeInput> input = CollectNavigationBakeInput(world, layers, assets);
				REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
				return std::move(*input);
			};
			const uint64_t alone = HashNavigationBakeInput(collect());

			// The island, authored in world space around its origin: a quay, a NotWalkable rock on it, a link off its edge and a
			// Navigation of its own, which a placement leaves out.
			UUID rockId{};
			UUID linkId{};
			const auto publishIsland = [&fixture, &assets, &rockId, &linkId](float quayHeight)
			{
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(51);
				const Scope<Scene> island = Scene::Create({ .Name = "Island", .Registry = &fixture.GetRegistry(), .IdGenerator = &ids });
				AddNavigation(*island, { "Props" });
				static_cast<void>(Test::AddBoxBody(*island, "Quay", glm::vec3(0.0f, quayHeight, 0.0f), glm::vec3(4.0f, 0.5f, 4.0f), std::nullopt));
				Entity rock = island->CreateEntity("Rock");
				rock.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(2.0f, 1.0f, 2.0f);
				});
				rock.AddComponent<NavModifierComponent>(NavModifierComponent{ .Kind = NavModifierKind::NotWalkable, .Cost = 4.0f, .HalfExtents = glm::vec3(1.0f) });
				rockId = rock.GetUUID();
				linkId = Test::AddNavLink(*island, "Jetty", glm::vec3(3.0f, 0.5f, 0.0f), glm::vec3(6.0f, -0.5f, 0.0f), NavLinkComponent{}).GetUUID();
				Result<Json> document = SceneSerializer::ToJson(*island);
				REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
				const Ref<SceneData> data = CreateRef<SceneData>();
				data->Document = CreateRef<const Json>(std::move(*document));
				assets.Publish(IslandHandle, data, "Assets/Scenes/Island.scene");
			};
			publishIsland(0.0f);

			// The anchor 40 m east of the origin.
			Entity anchor = world.CreateEntity("Landfall");
			anchor.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(40.0f, 0.0f, 0.0f);
			});
			SubSceneComponent subScene;
			subScene.Scene.SetHandle(IslandHandle);
			anchor.AddComponent<SubSceneComponent>(subScene);
			const size_t entities = world.GetEntityCount();

			const NavigationBakeInput gathered = collect();
			const uint64_t gatheredHash = HashNavigationBakeInput(gathered);
			CHECK(gatheredHash != alone);
			// The placement is in a bake-only copy: the world is unchanged.
			CHECK(world.GetEntityCount() == entities);
			CHECK(anchor.GetComponent<SubSceneComponent>().State == SubSceneState::Unloaded);
			// The world's Navigation and settings, never the island's.
			CHECK(gathered.NavigationEntity == world.FindEntityByPath("/Navigation").GetUUID());
			CHECK(gathered.Settings.Layers.empty());
			// The seabed's 12 triangles, then the quay's, placed under the anchor.
			REQUIRE(gathered.Indices.size() == 2 * 12 * 3);
			for (size_t index = 12 * 3; index < gathered.Indices.size(); ++index)
			{
				const glm::vec3& vertex = gathered.Vertices[gathered.Indices[index]];
				CHECK(vertex.x >= 36.0f);
				CHECK(vertex.x <= 44.0f);
				CHECK(std::abs(vertex.y) <= 0.5f);
				CHECK(std::abs(vertex.z) <= 4.0f);
			}
			// The rock's modifier and the jetty's link, under the anchor with ids derived from it.
			REQUIRE(gathered.Modifiers.size() == 1);
			CHECK(gathered.Modifiers[0].Entity == DeriveSubSceneEntityID(anchor.GetUUID(), rockId));
			CHECK(gathered.Modifiers[0].MinY == 0.0f);
			CHECK(gathered.Modifiers[0].MaxY == 2.0f);
			CHECK((gathered.Modifiers[0].Corners[0] + gathered.Modifiers[0].Corners[2]) * 0.5f == glm::vec2(42.0f, 2.0f));
			REQUIRE(gathered.Links.size() == 1);
			CHECK(gathered.Links[0].Entity == DeriveSubSceneEntityID(anchor.GetUUID(), linkId));
			CHECK(gathered.Links[0].Start == glm::vec3(43.0f, 0.5f, 0.0f));
			CHECK(gathered.Links[0].End == glm::vec3(46.0f, -0.5f, 0.0f));
			CHECK(HashNavigationBakeInput(collect()) == gatheredHash);

			// A disabled anchor, and an anchor naming no scene, gather nothing.
			anchor.SetActive(false);
			CHECK(HashNavigationBakeInput(collect()) == alone);
			anchor.SetActive(true);
			Entity unnamed = world.CreateEntity("Unnamed");
			unnamed.AddComponent<SubSceneComponent>(SubSceneComponent{});
			CHECK(HashNavigationBakeInput(collect()) == gatheredHash);

			// The world's mesh, baked from the gathered input, is current; a saved island edit (the quay raised) makes it stale.
			const Ref<NavMeshData> mesh = CreateRef<NavMeshData>();
			mesh->InputHash = gatheredHash;
			assets.Publish(MeshHandle, mesh, "Assets/Navigation/World.navmesh");
			world.FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(MeshHandle);
			});
			const auto stale = [&world, &assets, &layers]()
			{
				const std::vector<NavigationSceneIssue> issues = FindNavigationSceneIssues(world, assets, &layers);
				return std::ranges::any_of(issues, [](const NavigationSceneIssue& issue)
				{
					return issue.Code == NavMeshStaleCode;
				});
			};
			CHECK_FALSE(stale());
			publishIsland(0.5f);
			CHECK(HashNavigationBakeInput(collect()) != gatheredHash);
			CHECK(stale());

			// An island that does not load fails the bake, naming its anchor.
			assets.Remove(IslandHandle);
			const Result<NavigationBakeInput> missing = CollectNavigationBakeInput(world, layers, assets);
			REQUIRE_FALSE(missing.has_value());
			CHECK(missing.error().ToString().find(anchor.GetUUID().ToString()) != std::string::npos);
		}

		// The W49.3 review (finding 2): a Mesh layer's collider in the bake input is the layer mesh's level 0 placed at each
		// instance (the path without the session's shape cache, which project.validate's checks also take): the built-in cube at
		// scale 2 is its triangles with every vertex a corner one metre from the instance's base on each axis.
		TEST_CASE("NavigationBakeInput: a Foliage's Mesh colliders are its mesh at each instance's scale")
		{
			Test::InMemoryAssetManager assets;
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			Entity grove = scene.CreateEntity("Grove");
			grove.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(10.0f, 0.0f, 0.0f);
			});
			grove.AddComponent<TerrainComponent>();
			constexpr AssetHandle Blocks{ 0xf011a6e000000003ull };
			Ref<FoliageData> data = CreateRef<FoliageData>();
			FoliageInstance block;
			block.Position = glm::vec3(40.0f, 0.0f, 40.0f);
			block.Scale = 2.0f;
			data->Layers = { { block } };
			assets.Publish(Blocks, data, "Assets/Terrain/Blocks.foliage");
			FoliageLayer layer;
			layer.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			layer.Collider = FoliageCollider::Mesh;
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(Blocks);
			foliage.Layers = { layer };
			grove.AddComponent<FoliageComponent>(foliage);

			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets);
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			CHECK(input->SkippedBodies.empty());
			REQUIRE(input->Indices.size() == 36);
			REQUIRE(input->Vertices.size() >= 8);
			for (const glm::vec3& vertex : input->Vertices)
			{
				CAPTURE(vertex);
				const glm::vec3 offset = glm::abs(vertex - glm::vec3(50.0f, 0.0f, 40.0f));
				CHECK(std::abs(offset.x - 1.0f) < 1.0e-4f);
				CHECK(std::abs(offset.y - 1.0f) < 1.0e-4f);
				CHECK(std::abs(offset.z - 1.0f) < 1.0e-4f);
			}
		}

		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3H): an effectively enabled Foliage's colliders, on a layer the
		// Navigation reads, after the bodies, in cell order, triangulated as body colliders are; one whose instances do not load
		// is skipped.
		TEST_CASE("NavigationBakeInput: a Foliage's colliders join the bake input after the bodies")
		{
			Test::InMemoryAssetManager assets;
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddNavigation(scene);
			// The Foliage's entity comes before the wall's in canonical order; its Foliage is added below.
			Entity grove = scene.CreateEntity("Grove");
			grove.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(10.0f, 0.0f, 0.0f);
			});
			grove.AddComponent<TerrainComponent>();
			static_cast<void>(Test::AddBoxBody(scene, "Wall", glm::vec3(0.0f), glm::vec3(1.0f), std::nullopt));
			const Result<NavigationBakeInput> walls = CollectNavigationBakeInput(scene, MakeLayers(), assets);
			REQUIRE_MESSAGE(walls.has_value(), walls.error().ToString());
			REQUIRE(walls->Indices.size() == 36);
			const uint64_t wallsHash = HashNavigationBakeInput(*walls);

			// Two rocks (boxes 2 x 1 x 2 m on their bases) in cells (1, 0) and (0, 0) of the Grove's Foliage.
			constexpr AssetHandle Rocks{ 0xf011a6e000000002ull };
			Ref<FoliageData> data = CreateRef<FoliageData>();
			FoliageInstance distant;
			distant.Position = glm::vec3(40.0f, 0.0f, 1.0f);
			FoliageInstance close;
			close.Position = glm::vec3(2.0f, 0.0f, 3.0f);
			data->Layers = { { distant, close } };
			CanonicalizeFoliageData(*data);
			assets.Publish(Rocks, data, "Assets/Terrain/Rocks.foliage");
			FoliageLayer rock;
			rock.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			rock.Collider = FoliageCollider::Box;
			rock.ColliderHalfExtents = glm::vec3(1.0f, 0.5f, 1.0f);
			rock.ColliderOffset = glm::vec3(0.0f, 0.5f, 0.0f);
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(Rocks);
			foliage.Layers = { rock };
			grove.AddComponent<FoliageComponent>(foliage);

			const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, MakeLayers(), assets);
			REQUIRE_MESSAGE(input.has_value(), input.error().ToString());
			REQUIRE(input->Indices.size() == 3 * 36);
			REQUIRE(input->Vertices.size() == 3 * 8);
			CHECK(std::equal(walls->Vertices.begin(), walls->Vertices.end(), input->Vertices.begin()));
			CHECK(std::equal(walls->Indices.begin(), walls->Indices.end(), input->Indices.begin()));
			// After the wall's: the close rock's cell first, then the distant one's, each its box's corners about its centre.
			const auto holdsBox = [&input](size_t first, const glm::vec3& centre)
			{
				for (size_t vertex = first; vertex < first + 8; ++vertex)
				{
					const glm::vec3 offset = glm::abs(input->Vertices[vertex] - centre);
					if (std::abs(offset.x - 1.0f) > 1.0e-4f || std::abs(offset.y - 0.5f) > 1.0e-4f || std::abs(offset.z - 1.0f) > 1.0e-4f)
						return false;
				}
				return true;
			};
			CHECK(holdsBox(8, glm::vec3(12.0f, 0.5f, 3.0f)));
			CHECK(holdsBox(16, glm::vec3(50.0f, 0.5f, 1.0f)));
			CHECK(HashNavigationBakeInput(*input) != wallsHash);
			CHECK(input->SkippedBodies.empty());

			// On a layer the Navigation does not read, the rocks are left out; so are they while the Foliage's entity is disabled.
			scene.FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& settings)
			{
				settings.Layers = { "Default" };
			});
			grove.Patch<FoliageComponent>([](FoliageComponent& component)
			{
				component.CollisionLayer = "Props";
			});
			const Result<NavigationBakeInput> unread = CollectNavigationBakeInput(scene, MakeLayers(), assets);
			REQUIRE(unread.has_value());
			CHECK(unread->Indices == walls->Indices);
			grove.Patch<FoliageComponent>([](FoliageComponent& component)
			{
				component.CollisionLayer = "Default";
			});
			grove.SetActive(false);
			const Result<NavigationBakeInput> disabled = CollectNavigationBakeInput(scene, MakeLayers(), assets);
			REQUIRE(disabled.has_value());
			CHECK(HashNavigationBakeInput(*disabled) == HashNavigationBakeInput(*unread));
			grove.SetActive(true);

			// Instances that do not load add no triangle and name the Foliage's entity among the skipped.
			assets.Remove(Rocks);
			const Result<NavigationBakeInput> missing = CollectNavigationBakeInput(scene, MakeLayers(), assets);
			REQUIRE(missing.has_value());
			CHECK(missing->Indices == walls->Indices);
			CHECK(missing->SkippedBodies == std::vector<UUID>{ grove.GetUUID() });
		}
	}

}
