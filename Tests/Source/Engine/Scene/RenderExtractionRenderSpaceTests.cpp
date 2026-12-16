#include "TestsPCH.h"

#include "Engine/Scene/RenderExtraction.h"

#include "Engine/Asset/AnimationClipData.h"
#include "Engine/Asset/SkeletonData.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/AnimationSystem.h"
#include "Engine/Scene/BoneAttachments.h"
#include "Engine/Scene/Components/AnimatorComponent.h"
#include "Engine/Scene/Components/BoneAttachmentComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleStateComponent.h"
#include "Engine/Scene/Components/PlanarReflectionComponent.h"
#include "Engine/Scene/Components/PointLightComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/SkinnedMeshComponent.h"
#include "Engine/Scene/Components/SpriteRendererComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TextComponent.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TrailStateComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/GlmApprox.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3A to 3C): render extraction in render space, beside
// RenderExtractionTests.cpp, which is at MSVC's section limit. Every snapshot position is relative to its Origin, computed in
// double from the precise translations and rounded once, so what is drawn near the camera far from the world origin is as
// precise as at home.

namespace Engine {

	namespace {

		// The test places: home, the brief's two (11.2 and 21.2 km out), the map's corner (34.75 km) and 100 km.
		constexpr std::array<glm::dvec3, 5> TestPlaces{ glm::dvec3(0.0), glm::dvec3(7900.0, 0.0, 7900.0), glm::dvec3(15000.0, 0.0, 15000.0),
			glm::dvec3(24576.0, 0.0, 24576.0), glm::dvec3(100000.0, 0.0, 0.0) };

		MeshRendererComponent MakeMeshRenderer(AssetHandle mesh)
		{
			MeshRendererComponent renderer;
			renderer.Mesh = TypedAssetHandle<AssetType::Mesh>(mesh);
			return renderer;
		}

		void SetLocal(Entity entity, const glm::vec3& translation, const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
		{
			entity.Patch<TransformComponent>([&translation, &rotation](TransformComponent& transform)
			{
				transform.Translation = translation;
				transform.Rotation = rotation;
			});
		}

		// Every entity's current pose as its previous one, with its precise translation (the play session's interpolation
		// snapshot, phase 0).
		void SnapshotPreviousPoses(Scene& scene)
		{
			entt::registry& registry = scene.GetRegistry();
			for (const auto [entity, world] : registry.view<WorldTransformComponent>().each())
				registry.emplace_or_replace<PreviousWorldTransformComponent>(entity, world.Matrix, world.Translation);
		}

		// The cockpit rig of the brief: an aircraft flying 112 km/h along -Z, its cockpit eye a child camera, and a panel 0.7 m
		// before the eye, a child of the aircraft too.
		struct CockpitRig
		{
			Entity Aircraft{};
			Entity Eye{};
			Entity Panel{};
		};

		CockpitRig CreateCockpitRig(Scene& scene)
		{
			CockpitRig rig;
			rig.Aircraft = scene.CreateEntity("Aircraft");
			rig.Eye = scene.CreateEntity("Eye", rig.Aircraft);
			SetLocal(rig.Eye, glm::vec3(0.0f, 1.2f, 0.0f));
			rig.Eye.AddComponent<CameraComponent>(CameraComponent{ .VerticalFov = 60.0f, .NearClip = 0.05f, .Primary = true });
			rig.Panel = scene.CreateEntity("Panel", rig.Aircraft);
			SetLocal(rig.Panel, glm::vec3(0.12f, 1.05f, -0.7f));
			rig.Panel.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x6801)));
			return rig;
		}

		// The aircraft's position at `tick` (60 Hz) from `place`, written as a game writes it: in double, rounded once to its
		// float Transform.
		glm::vec3 FlightPosition(const glm::dvec3& place, double tick)
		{
			constexpr double Speed = 112.0 / 3.6; // metres per second
			return glm::vec3(place + glm::dvec3(0.0, 0.0, -Speed * tick / 60.0));
		}

		// The panel's projected centre over 60 frames at 144 Hz (the alpha varies between the 60 Hz ticks), each frame's origin
		// kept from the previous frame's by SelectRenderOrigin, as a host's view history does.
		std::vector<glm::vec3> ProjectPanelInFlight(const glm::dvec3& place)
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			const CockpitRig rig = CreateCockpitRig(scene);
			std::optional<glm::dvec3> previousOrigin;
			std::vector<glm::vec3> projected;
			for (int frame = 0; frame < 60; ++frame)
			{
				const double ticks = static_cast<double>(frame) * 60.0 / 144.0;
				const double tick = std::floor(ticks) + 1.0;
				const auto alpha = static_cast<float>(ticks + 1.0 - tick);
				SetLocal(rig.Aircraft, FlightPosition(place, tick - 1.0));
				TransformSystem::Update(scene);
				SnapshotPreviousPoses(scene);
				SetLocal(rig.Aircraft, FlightPosition(place, tick));
				TransformSystem::Update(scene);
				scene.SetInterpolationAlpha(alpha);
				RenderExtractionRequest request{ .Width = 640, .Height = 360, .Alpha = alpha };
				request.Origin = SelectRenderOrigin(ComputeRenderedTranslation(rig.Eye, alpha), previousOrigin);
				const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				previousOrigin = snapshot->Origin;
				REQUIRE(snapshot->Meshes.size() == 1);
				const std::optional<glm::vec3> point = ProjectRenderSpacePoint(snapshot->Camera, glm::vec3(snapshot->Meshes[0].World[3]));
				REQUIRE(point.has_value());
				projected.push_back(*point);
			}
			return projected;
		}

		// M41's rig (RenderExtractionTests.cpp): hips one unit up, a hand one above them, a walk of the hips along +Z and a swing
		// of the hand to 90 degrees about +Z and back.
		constexpr AssetHandle RigSkeletonHandle(0xb0e5000000068101);
		constexpr AssetHandle RigWalkHandle(0xb0e5000000068102);
		constexpr AssetHandle RigSwingHandle(0xb0e5000000068103);

		void PublishWalkingRig(Test::InMemoryAssetManager& assets)
		{
			Ref<SkeletonData> skeleton = CreateRef<SkeletonData>();
			skeleton->Joints.push_back({ .Name = "Hips", .Translation = { 0.0f, 1.0f, 0.0f }, .InverseBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, 0.0f)) });
			skeleton->Joints.push_back({ .Name = "Hand", .Parent = 0, .Translation = { 0.0f, 1.0f, 0.0f }, .InverseBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -2.0f, 0.0f)) });
			assets.Publish(RigSkeletonHandle, skeleton, "Assets/Models/Crew.gltf");
			Ref<AnimationClipData> walk = CreateRef<AnimationClipData>();
			walk->Duration = 1.0f;
			walk->Channels.push_back(AnimationChannel{ .Target = "Hips", .Path = AnimationPath::Translation, .Interpolation = AnimationInterpolation::Linear, .Times = { 0.0f, 1.0f }, .Values = { 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 2.0f } });
			assets.Publish(RigWalkHandle, walk, "Assets/Models/Crew.gltf");
			const float half = 0.70710678f;
			Ref<AnimationClipData> swing = CreateRef<AnimationClipData>();
			swing->Duration = 1.0f;
			swing->Channels.push_back(AnimationChannel{ .Target = "Hand", .Path = AnimationPath::Rotation, .Interpolation = AnimationInterpolation::Linear, .Times = { 0.0f, 0.5f, 1.0f }, .Values = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, half, half, 0.0f, 0.0f, 0.0f, 1.0f } });
			assets.Publish(RigSwingHandle, swing, "Assets/Models/Crew.gltf");
		}

		AnimatorComponent MakeWalkingAnimator()
		{
			AnimatorComponent animator;
			animator.Skeleton = TypedAssetHandle<AssetType::Skeleton>(RigSkeletonHandle);
			animator.Layers.push_back(AnimatorLayer{ .Clip = TypedAssetHandle<AssetType::AnimationClip>(RigWalkHandle) });
			animator.Layers.push_back(AnimatorLayer{ .Clip = TypedAssetHandle<AssetType::AnimationClip>(RigSwingHandle), .Time = 0.1f, .Speed = 4.0f });
			animator.RootMotion = AnimatorRootMotion::Apply;
			return animator;
		}

		// How far the staff's item lies from the hand the skin draws one unit along it (the attachment's offset), and how far
		// the body's skinned hand lies from the eye camera's view of it: both zero at any distance from the origin when the
		// palette and the attachment are computed in render space.
		struct CrewPrecision
		{
			float StaffOffHand = 0.0f;
			glm::vec3 HandInView{ 0.0f };
		};

		CrewPrecision MeasureCrewAt(const glm::dvec3& place)
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			PublishWalkingRig(assets);
			Entity cabin = scene.CreateEntity("Cabin");
			SetLocal(cabin, glm::vec3(place + glm::dvec3(0.37, 0.0, 0.81)), TransformSystem::QuaternionFromEulerDegrees(glm::vec3(0.0f, 30.0f, 0.0f)));
			Entity eye = scene.CreateEntity("Eye", cabin);
			SetLocal(eye, glm::vec3(0.0f, 1.5f, 2.5f));
			eye.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			Entity crew = scene.CreateEntity("Crew", cabin);
			crew.AddComponent<AnimatorComponent>(MakeWalkingAnimator());
			Entity body = scene.CreateEntity("Body", crew);
			body.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x5c4)));
			body.AddComponent<SkinnedMeshComponent>();
			Entity staff = scene.CreateEntity("Staff", crew);
			staff.AddComponent<BoneAttachmentComponent>(BoneAttachmentComponent{ .Bone = "Hand", .Offset = glm::vec3(0.0f, 1.0f, 0.0f) });
			staff.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x5c5)));
			TransformSystem::Update(scene);
			Result<Scope<AnimationSystem>> system = AnimationSystem::Create({ .RuntimeScene = &scene, .Assets = &assets });
			REQUIRE_MESSAGE(system.has_value(), system.error().ToString());
			(*system)->Step(SimStep::FromTick(0, 1.0 / 60.0));
			TransformSystem::Update(scene);
			SnapshotPreviousPoses(scene);
			(*system)->Step(SimStep::FromTick(1, 1.0 / 60.0));
			TransformSystem::Update(scene);
			REQUIRE(staff.HasComponent<BoneAttachmentStateComponent>());
			scene.SetInterpolationAlpha(0.5f);

			RenderExtractionRequest request{ .Width = 64, .Height = 64, .Alpha = 0.5f };
			request.Origin = SelectRenderOrigin(ComputeRenderedTranslation(eye, 0.5f), std::nullopt);
			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			REQUIRE(snapshot->Meshes.size() == 2);
			const MeshDrawItem& bodyItem = snapshot->Meshes[0];
			const MeshDrawItem& staffItem = snapshot->Meshes[1];
			REQUIRE(bodyItem.JointPalette.size() == 2);
			// In double from the float render-space values, as the GPU's product sees them: the hand as the skin draws it, one
			// unit along it where the staff should be, and the hand in the eye's view.
			const glm::dmat4 hand = glm::dmat4(bodyItem.World) * glm::dmat4(bodyItem.JointPalette[1]) * glm::translate(glm::dmat4(1.0), glm::dvec3(0.0, 2.0, 0.0));
			const glm::dvec3 held(hand * glm::dvec4(0.0, 1.0, 0.0, 1.0));
			return CrewPrecision{ .StaffOffHand = static_cast<float>(glm::length(glm::dvec3(glm::vec3(staffItem.World[3])) - held)),
				.HandInView = glm::vec3(glm::dmat4(snapshot->Camera.View) * glm::dvec4(glm::dvec3(hand[3]), 1.0)) };
		}

	}

	TEST_SUITE("Scene")
	{
		// U09's probe (decision 3A to 3C; fails before M68 by about a pixel at 11.2 km): a panel 0.7 m before the cockpit eye,
		// both children of an aircraft flying at 112 km/h, projected over 60 frames at varying alpha, moves under 0.02 px a frame
		// and lies within 0.01 px of where it lies at home at every test place: the camera and the panel are both rendered from
		// their precise translations less one origin, so the float step at the aircraft's distance never reaches the image.
		TEST_CASE("RenderExtraction: a flying rig's child panel projects as steadily at 11.2, 21.2, 34.75 and 100 km as at home")
		{
			const std::vector<glm::vec3> home = ProjectPanelInFlight(TestPlaces[0]);
			for (const glm::dvec3& place : TestPlaces)
			{
				CAPTURE(place.x);
				CAPTURE(place.z);
				const std::vector<glm::vec3> projected = ProjectPanelInFlight(place);
				float worstStep = 0.0f;
				float worstFromHome = 0.0f;
				for (size_t frame = 0; frame < projected.size(); ++frame)
				{
					if (frame > 0)
						worstStep = std::max(worstStep, glm::length(glm::vec2(projected[frame]) - glm::vec2(projected[frame - 1])));
					worstFromHome = std::max(worstFromHome, glm::length(glm::vec2(projected[frame]) - glm::vec2(home[frame])));
				}
				CHECK(worstStep < 0.02f);
				CHECK(worstFromHome < 0.01f);
			}
		}

		// Decision 3A: the skinned palette (inverse(World) * the Animator's render-space matrix * Skin, in double) and an
		// attached subtree (the Animator's pose times the pose relative to it, composed in double) keep a staff on the hand the
		// skin draws, and the hand where the cabin's eye sees it, as precisely 21.2 and 34.75 km out as at home.
		TEST_CASE("RenderExtraction: a skinned palette and a bone attachment far from the origin are as precise as at home")
		{
			const CrewPrecision home = MeasureCrewAt(TestPlaces[0]);
			CHECK(home.StaffOffHand < 1e-5f);
			for (const glm::dvec3& place : { TestPlaces[2], TestPlaces[3] })
			{
				CAPTURE(place.x);
				const CrewPrecision far = MeasureCrewAt(place);
				CHECK(far.StaffOffHand < 1e-5f);
				CHECK(Test::ApproxEqual(far.HandInView, home.HandInView, 1e-5f));
			}
		}

		// Decisions 3B and 3C: render space is the world less a grid multiple, so a scene whose roots move by whole grid steps,
		// extracted at its origin moved by the same steps, gives the same render-space data bit for bit: the camera, the meshes
		// (a root, a turned child and an interpolated root), the lights, the texts and the fog.
		TEST_CASE("RenderExtraction: a scene moved by whole grid steps extracts bit-identical render-space data")
		{
			const auto extractAt = [](const glm::dvec3& offset)
			{
				Test::SceneTestFixture fixture(1, true);
				Scene& scene = fixture.GetScene();
				const glm::dvec3 place = glm::dvec3(15000.0, 20.0, -7900.0) + offset;
				Entity camera = scene.CreateEntity("Camera");
				SetLocal(camera, glm::vec3(place + glm::dvec3(0.25, 1.5, 6.0)), TransformSystem::QuaternionFromEulerDegrees(glm::vec3(-10.0f, 20.0f, 0.0f)));
				camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
				Entity hull = scene.CreateEntity("Hull");
				SetLocal(hull, glm::vec3(place + glm::dvec3(1.5, 0.75, -2.25)), TransformSystem::QuaternionFromEulerDegrees(glm::vec3(0.0f, 33.0f, 0.0f)));
				hull.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x6811)));
				Entity hatch = scene.CreateEntity("Hatch", hull);
				SetLocal(hatch, glm::vec3(0.3f, 0.7f, -0.45f), TransformSystem::QuaternionFromEulerDegrees(glm::vec3(15.0f, 0.0f, 5.0f)));
				hatch.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x6812)));
				hatch.AddComponent<TextComponent>().Text = "Hatch";
				Entity lamp = scene.CreateEntity("Lamp");
				SetLocal(lamp, glm::vec3(place + glm::dvec3(-3.0, 4.0, 1.0)));
				lamp.AddComponent<PointLightComponent>();
				Entity glider = scene.CreateEntity("Glider");
				glider.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x6813)));
				SetLocal(glider, glm::vec3(place + glm::dvec3(4.0, 2.0, -6.0)));
				Entity fog = scene.CreateEntity("Fog");
				fog.AddComponent<FogComponent>(FogComponent{ .BaseHeight = 12.5f });
				TransformSystem::Update(scene);
				SnapshotPreviousPoses(scene);
				SetLocal(glider, glm::vec3(place + glm::dvec3(4.5, 2.25, -6.5)));
				TransformSystem::Update(scene);
				scene.SetInterpolationAlpha(0.25f);
				RenderExtractionRequest request{ .Width = 64, .Height = 64, .Alpha = 0.25f };
				request.Origin = glm::dvec3(15104.0, 0.0, -7936.0) + offset;
				Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				return std::move(*snapshot);
			};
			const RenderSnapshot near = extractAt(glm::dvec3(0.0));
			// 120 grid steps east, 2 up and 39 north: from 15 km to about 46 km out.
			const RenderSnapshot far = extractAt(glm::dvec3(120.0 * RenderOriginGrid, 2.0 * RenderOriginGrid, -39.0 * RenderOriginGrid));
			const auto same = [](const auto& first, const auto& second)
			{
				return std::memcmp(&first, &second, sizeof(first)) == 0;
			};
			CHECK(same(near.Camera.View, far.Camera.View));
			CHECK(same(near.Camera.Position, far.Camera.Position));
			REQUIRE(near.Meshes.size() == 3);
			REQUIRE(far.Meshes.size() == 3);
			for (size_t index = 0; index < near.Meshes.size(); ++index)
			{
				CAPTURE(index);
				CHECK(same(near.Meshes[index].World, far.Meshes[index].World));
			}
			REQUIRE(near.Lights.size() == 1);
			CHECK(same(near.Lights[0].Position, far.Lights[0].Position));
			REQUIRE(near.Texts.size() == 1);
			CHECK(same(near.Texts[0].World, far.Texts[0].World));
			CHECK(near.Fog.BaseHeight == 12.5f);
			CHECK(far.Fog.BaseHeight == 12.5f - 2.0f * static_cast<float>(RenderOriginGrid));
			CHECK(far.Origin - near.Origin == glm::dvec3(120.0 * RenderOriginGrid, 2.0 * RenderOriginGrid, -39.0 * RenderOriginGrid));
		}

		// Decision 3C (3M: a child and an interpolated item now round once from the double path): at an origin of 0 a root's
		// values are its float values bit for bit and a child's lie within one rounding of the float product; at any origin
		// every position and matrix of the snapshot is the absolute one less the origin, rounded once, the anchor is the origin,
		// and the fog's base height is relative.
		TEST_CASE("RenderExtraction: an origin of 0 extracts a root's values bit for bit and a child's within one rounding, and every position of a snapshot is relative to its origin")
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			const glm::vec3 place(21200.375f, 12.5f, -15000.25f);
			Entity camera = scene.CreateEntity("Camera");
			SetLocal(camera, place + glm::vec3(0.0f, 2.0f, 8.0f));
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			Entity hull = scene.CreateEntity("Hull");
			SetLocal(hull, place, TransformSystem::QuaternionFromEulerDegrees(glm::vec3(0.0f, 33.0f, 0.0f)));
			hull.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x6821)));
			hull.AddComponent<PointLightComponent>();
			hull.AddComponent<TextComponent>().Text = "Hull";
			Entity hatch = scene.CreateEntity("Hatch", hull);
			SetLocal(hatch, glm::vec3(0.3f, 0.7f, -0.45f), TransformSystem::QuaternionFromEulerDegrees(glm::vec3(15.0f, 0.0f, 5.0f)));
			hatch.AddComponent<MeshRendererComponent>(MakeMeshRenderer(AssetHandle(0x6822)));
			hatch.AddComponent<SpriteRendererComponent>();
			hatch.AddComponent<PlanarReflectionComponent>();
			Entity ground = scene.CreateEntity("Ground");
			SetLocal(ground, place + glm::vec3(-16.0f, -1.0f, -16.0f));
			ground.AddComponent<TerrainComponent>(TerrainComponent{ .Heightfield = TypedAssetHandle<AssetType::Heightfield>(AssetHandle(0x6823)) });
			ground.AddComponent<WaterComponent>();
			Entity stain = scene.CreateEntity("Stain", hull);
			SetLocal(stain, glm::vec3(0.0f, 0.1f, 0.0f));
			stain.AddComponent<DecalComponent>(DecalComponent{ .Material = TypedAssetHandle<AssetType::Material>(AssetHandle(0x6824)) });
			Entity fog = scene.CreateEntity("Fog");
			fog.AddComponent<FogComponent>(FogComponent{ .BaseHeight = 30.5f });
			// A World emitter's particle and a trail's point, each relative to its anchor, and a World canvas.
			Entity spray = scene.CreateEntity("Spray");
			SetLocal(spray, place);
			spray.AddComponent<ParticleEmitterComponent>(ParticleEmitterComponent{ .SimulationSpace = ParticleSimulationSpace::World });
			ParticleStateComponent sprayState;
			sprayState.State.Anchor = glm::dvec3(21248.0, 0.0, -14848.0);
			sprayState.State.Particles.push_back(Particle{ .Position = glm::vec3(-47.5f, 13.25f, -152.0f), .PreviousPosition = glm::vec3(-47.5f, 13.25f, -152.0f) });
			spray.AddComponent<ParticleStateComponent>(std::move(sprayState));
			Entity wake = scene.CreateEntity("Wake");
			SetLocal(wake, place);
			wake.AddComponent<TrailComponent>(TrailComponent{ .Emitting = false });
			TrailStateComponent wakeState;
			wakeState.Anchor = glm::dvec3(21248.0, 0.0, -14848.0);
			wakeState.Points.push_back(TrailPoint{ .Position = glm::vec3(-48.0f, 12.5f, -151.5f), .Tick = 3, .Time = 0.05 });
			wakeState.LastTick = 3;
			wake.AddComponent<TrailStateComponent>(std::move(wakeState));
			Entity board = scene.CreateEntity("Board");
			SetLocal(board, place + glm::vec3(1.0f, 3.0f, 0.0f));
			board.AddComponent<UiCanvasComponent>(UiCanvasComponent{ .RenderMode = UiCanvasRenderMode::World });
			TransformSystem::Update(scene);

			// At an origin of 0 (requested: the camera's own origin would be 21.2 km out since W68.2 switched the selection on):
			// the roots' float values bit for bit, the child within one rounding of its float matrix.
			RenderExtractionRequest atZero{ .Width = 64, .Height = 64 };
			atZero.Origin = glm::dvec3(0.0);
			const Result<RenderSnapshot> home = ExtractRenderSnapshot(scene, atZero);
			REQUIRE_MESSAGE(home.has_value(), home.error().ToString());
			CHECK(home->Origin == glm::dvec3(0.0));
			CHECK(home->AnchorOrigin == glm::dvec3(0.0));
			REQUIRE(home->Meshes.size() == 2);
			const glm::mat4& hullWorld = hull.GetComponent<WorldTransformComponent>().Matrix;
			CHECK(std::memcmp(&home->Meshes[0].World, &hullWorld, sizeof(glm::mat4)) == 0);
			CHECK(home->Camera.Position == place + glm::vec3(0.0f, 2.0f, 8.0f));
			CHECK(home->Lights[0].Position == place);
			CHECK(home->Fog.BaseHeight == 30.5f);
			const glm::mat4& hatchWorld = hatch.GetComponent<WorldTransformComponent>().Matrix;
			CHECK(std::memcmp(&home->Meshes[1].World, &hatchWorld, 3 * sizeof(glm::vec4)) == 0);
			for (glm::length_t axis = 0; axis < 3; ++axis)
			{
				const float extracted = home->Meshes[1].World[3][axis];
				const float product = hatchWorld[3][axis];
				CHECK((extracted == product || extracted == std::nextafter(product, extracted)));
			}

			// At an origin far from 0, everything relative to it.
			const glm::dvec3 origin(21248.0, 0.0, -14848.0);
			RenderExtractionRequest request{ .Width = 64, .Height = 64 };
			request.Origin = origin;
			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			CHECK(snapshot->Origin == origin);
			CHECK(snapshot->AnchorOrigin == origin);
			const auto relative = [&origin](const Entity entity)
			{
				return glm::vec3(entity.GetComponent<WorldTransformComponent>().Translation - origin);
			};
			CHECK(snapshot->Camera.Position == relative(camera));
			// The unturned camera sees the hull 2 m below and 8 m ahead, exactly.
			CHECK(glm::vec3(snapshot->Camera.View * glm::vec4(relative(hull), 1.0f)) == glm::vec3(0.0f, -2.0f, -8.0f));
			CHECK(glm::vec3(snapshot->Meshes[0].World[3]) == relative(hull));
			CHECK(glm::vec3(snapshot->Meshes[1].World[3]) == relative(hatch));
			CHECK(snapshot->Lights[0].Position == relative(hull));
			REQUIRE(snapshot->Texts.size() == 1);
			CHECK(glm::vec3(snapshot->Texts[0].World[3]) == relative(hull));
			REQUIRE(snapshot->Sprites.size() == 1);
			CHECK(glm::vec3(snapshot->Sprites[0].World[3]) == relative(hatch));
			REQUIRE(snapshot->Terrains.size() == 1);
			CHECK(glm::vec3(snapshot->Terrains[0].World[3]) == relative(ground));
			REQUIRE(snapshot->Waters.size() == 1);
			CHECK(glm::vec3(snapshot->Waters[0].World[3]) == relative(ground));
			// The waves resolve at the absolute pose, as before M68, whatever the origin.
			CHECK(std::memcmp(&snapshot->Waters[0].Waves, &home->Waters[0].Waves, sizeof(snapshot->Waters[0].Waves)) == 0);
			REQUIRE(snapshot->PlanarReflections.size() == 1);
			CHECK(glm::vec3(snapshot->PlanarReflections[0].World[3]) == relative(hatch));
			REQUIRE(snapshot->Decals.size() == 1);
			CHECK(glm::vec3(snapshot->Decals[0].World[3]) == relative(stain));
			CHECK(snapshot->Fog.BaseHeight == 30.5f);
			// The anchored particle and trail point: (Anchor - Origin) + position, here 0 + position.
			REQUIRE(snapshot->Particles.size() == 1);
			CHECK(snapshot->Particles[0].Position == glm::vec3(-47.5f, 13.25f, -152.0f));
			CHECK(home->Particles[0].Position == glm::vec3(21200.5f, 13.25f, -15000.0f));
			REQUIRE(snapshot->TrailPoints.size() == 1);
			CHECK(snapshot->TrailPoints[0].Position == glm::vec3(-48.0f, 12.5f, -151.5f));
			// The World canvas (its entity's matrix times the canvas's own placement) at its home matrix less the origin, exactly.
			REQUIRE(snapshot->Ui.WorldCanvases.size() == 1);
			REQUIRE(home->Ui.WorldCanvases.size() == 1);
			CHECK(glm::vec3(snapshot->Ui.WorldCanvases[0].World[3]) == ToRenderSpace(glm::vec3(home->Ui.WorldCanvases[0].World[3]), origin));
		}

		// Decision 3B: an origin is exact, a finite multiple of the grid: a request whose override or previous origin is not is
		// refused before anything is extracted.
		TEST_CASE("RenderExtraction: an origin that is not a finite multiple of the grid is refused")
		{
			Test::SceneTestFixture fixture;
			RenderExtractionRequest request{ .Width = 8, .Height = 8 };
			request.Origin = glm::dvec3(256.0, 0.0, 100.0);
			CHECK(ExtractRenderSnapshot(fixture.GetScene(), request).error().GetCode() == ErrorCode::InvalidArgument);
			request.Origin = glm::dvec3(256.0, -512.0, 1024.0);
			CHECK(ExtractRenderSnapshot(fixture.GetScene(), request).has_value());
			request.PreviousOrigin = glm::dvec3(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0);
			CHECK(ExtractRenderSnapshot(fixture.GetScene(), request).error().GetCode() == ErrorCode::InvalidArgument);
			request.PreviousOrigin = glm::dvec3(0.5, 0.0, 0.0);
			CHECK(ExtractRenderSnapshot(fixture.GetScene(), request).error().GetCode() == ErrorCode::InvalidArgument);
		}

		// Decision 3B: without an override, extraction chooses the view's render origin from its camera's rendered absolute
		// translation (SelectRenderOrigin): an explicit camera's Position, the primary camera's translation, a named camera
		// entity's translation (the W68.2 review's finding 9: viewport.screenshot's camera, photos); it keeps the view's
		// last origin (PreviousOrigin) while the camera stays within reach of it, and a view without a camera keeps it, or takes 0.
		// The anchor is the origin, and the camera's render-space position is its absolute one less the origin.
		TEST_CASE("RenderExtraction: a view's render origin follows its camera and keeps its last origin within reach")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 8, .Height = 8 };
			request.ExplicitCamera.Position = glm::dvec3(15000.0, 40.0, 15000.0);
			request.ExplicitCamera.Target = glm::dvec3(15000.0, 40.0, 14990.0);
			Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			CHECK(snapshot->Origin == glm::dvec3(15104.0, 0.0, 15104.0));
			CHECK(snapshot->AnchorOrigin == snapshot->Origin);
			CHECK(snapshot->Camera.Position == glm::vec3(-104.0f, 40.0f, -104.0f));
			// Within reach of the view's last origin (152 m on x): kept.
			request.PreviousOrigin = glm::dvec3(14848.0, 0.0, 15104.0);
			snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->Origin == glm::dvec3(14848.0, 0.0, 15104.0));
			CHECK(snapshot->Camera.Position == glm::vec3(152.0f, 40.0f, -104.0f));
			// Beyond it (408 m): snapped to the grid point nearest the camera.
			request.PreviousOrigin = glm::dvec3(14592.0, 0.0, 15104.0);
			snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE(snapshot.has_value());
			CHECK(snapshot->Origin == glm::dvec3(15104.0, 0.0, 15104.0));

			// The primary camera's rendered translation.
			RenderExtractionRequest primary{ .Width = 8, .Height = 8 };
			{
				const Result<RenderSnapshot> none = ExtractRenderSnapshot(scene, primary);
				REQUIRE(none.has_value());
				CHECK_FALSE(none->HasCamera);
				CHECK(none->Origin == glm::dvec3(0.0)); // no camera, no last origin: 0
				primary.PreviousOrigin = glm::dvec3(512.0, 0.0, -256.0);
				const Result<RenderSnapshot> kept = ExtractRenderSnapshot(scene, primary);
				REQUIRE(kept.has_value());
				CHECK(kept->Origin == glm::dvec3(512.0, 0.0, -256.0)); // no camera: the last origin
				primary.PreviousOrigin.reset();
			}
			Entity eye = scene.CreateEntity("Eye");
			SetLocal(eye, glm::vec3(-7900.0f, 10.0f, 7900.0f));
			eye.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			TransformSystem::Update(scene);
			snapshot = ExtractRenderSnapshot(scene, primary);
			REQUIRE(snapshot.has_value());
			REQUIRE(snapshot->HasCamera);
			CHECK(snapshot->Origin == glm::dvec3(-7936.0, 0.0, 7936.0));
			CHECK(snapshot->Camera.Position == glm::vec3(36.0f, 10.0f, -36.0f));

			// A named camera entity that is not the primary one, 15 km out: its own translation, never the primary camera's.
			Entity named = scene.CreateEntity("Named");
			SetLocal(named, glm::vec3(15000.0f, 20.0f, -14900.0f));
			named.AddComponent<CameraComponent>(CameraComponent{ .Primary = false });
			TransformSystem::Update(scene);
			const RenderExtractionRequest entity{ .Camera = RenderCameraSource::Entity, .CameraEntity = named.GetUUID(), .Width = 8, .Height = 8 };
			snapshot = ExtractRenderSnapshot(scene, entity);
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			REQUIRE(snapshot->HasCamera);
			CHECK(snapshot->Origin == glm::dvec3(15104.0, 0.0, -14848.0));
			CHECK(snapshot->AnchorOrigin == snapshot->Origin);
			CHECK(snapshot->Camera.Position == glm::vec3(-104.0f, 20.0f, -52.0f));
		}

		// Decision 3J: a texture view whose camera lies more than RenderTextureViewOwnOriginDistance from its snapshot's origin
		// on an axis gets a snapshot of its own, extracted from that camera at the camera's own origin (its camera, items and
		// static items in that render space, exactly the home values for a scene on the grid, no Screen UI and no texture view
		// of its own); a nearer one renders its parent's snapshot. The far snapshot is one extraction's: a second extraction
		// gives the same.
		TEST_CASE("RenderExtraction: a texture view far from its snapshot's origin gets a snapshot of its own at its camera's origin")
		{
			for (const double distance : { 2000.0, 2048.0, 2048.5, 21248.0 })
			{
				CAPTURE(distance);
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				Entity main = scene.CreateEntity("Main");
				main.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
				const glm::vec3 place(static_cast<float>(distance), 0.0f, 0.0f);
				Entity viewfinder = scene.CreateEntity("Viewfinder");
				SetLocal(viewfinder, place + glm::vec3(0.25f, 1.5f, 3.0f));
				viewfinder.AddComponent<CameraComponent>(CameraComponent{});
				viewfinder.AddComponent<CameraTargetComponent>(CameraTargetComponent{ .Width = 32, .Height = 16, .UpdateInterval = 1, .Path = CameraTargetPath::Full });
				Entity panel = scene.CreateEntity("Panel");
				SetLocal(panel, place + glm::vec3(0.5f, 1.25f, -0.75f));
				panel.AddComponent<MeshRendererComponent>().Mesh = TypedAssetHandle<AssetType::Mesh>(UUID(9));
				Entity canvas = scene.CreateEntity("Hud");
				canvas.AddComponent<UiCanvasComponent>();
				Entity image = scene.CreateEntity("Finder", canvas);
				image.AddComponent<UiRectComponent>(UiRectComponent{ .Size = glm::vec2(8.0f) });
				image.AddComponent<UiRawImageComponent>(UiRawImageComponent{ .Camera = viewfinder.GetUUID() });
				TransformSystem::Update(scene);

				const RenderExtractionRequest request{ .Width = 64, .Height = 32 };
				const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				CHECK(snapshot->Origin == glm::dvec3(0.0));
				REQUIRE(snapshot->TextureViews.size() == 1);
				const TextureViewItem& view = snapshot->TextureViews.front();
				CHECK(view.Camera.Entity == viewfinder.GetUUID());
				const bool far = distance + 0.25 > RenderTextureViewOwnOriginDistance;
				CHECK((view.Snapshot != nullptr) == far);
				if (!far)
				{
					// The parent's render space.
					CHECK(view.Camera.Position == place + glm::vec3(0.25f, 1.5f, 3.0f));
					continue;
				}
				const RenderSnapshot& own = *view.Snapshot;
				const glm::dvec3 origin = SelectRenderOrigin(glm::dvec3(place) + glm::dvec3(0.25, 1.5, 3.0), std::nullopt);
				CHECK(own.Origin == origin);
				CHECK(own.AnchorOrigin == origin);
				CHECK(own.HasCamera);
				CHECK(own.Camera.Entity == viewfinder.GetUUID());
				CHECK(own.TextureViews.empty());
				CHECK(own.Ui.Items.empty()); // no Screen UI
				// The view's camera and the panel in the own snapshot's render space, exactly.
				const glm::vec3 offset = glm::vec3(glm::dvec3(place) - origin);
				CHECK(view.Camera.Position == offset + glm::vec3(0.25f, 1.5f, 3.0f));
				CHECK(view.Camera.View == own.Camera.View);
				REQUIRE(own.Meshes.size() == 1);
				CHECK(own.Meshes.front().World[3] == glm::vec4(offset + glm::vec3(0.5f, 1.25f, -0.75f), 1.0f));
				// The parent's own items stay in its render space.
				REQUIRE(snapshot->Meshes.size() == 1);
				CHECK(snapshot->Meshes.front().World[3] == glm::vec4(place + glm::vec3(0.5f, 1.25f, -0.75f), 1.0f));
				// One extraction's: a second gives the same own snapshot.
				const Result<RenderSnapshot> again = ExtractRenderSnapshot(scene, request);
				REQUIRE(again.has_value());
				REQUIRE(again->TextureViews.size() == 1);
				REQUIRE(again->TextureViews.front().Snapshot != nullptr);
				CHECK(again->TextureViews.front().Snapshot->Origin == own.Origin);
				CHECK(again->TextureViews.front().Camera.View == view.Camera.View);
			}
		}
	}

}
