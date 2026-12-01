#include "TestsPCH.h"

#include "Engine/Scene/AnimatorIk.h"

#include "Engine/Animation/AnimationIk.h"
#include "Engine/Animation/AnimationPose.h"
#include "Engine/Asset/AnimationClipData.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/SkeletonData.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Hash.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/AnimationSystem.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/AnimationPoseComponent.h"
#include "Engine/Scene/Components/AnimatorComponent.h"
#include "Engine/Scene/Components/AnimatorIkComponent.h"
#include "Engine/Scene/Components/BoneAttachmentComponent.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ExpectLog.h"
#include "Support/GlmApprox.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Inverse kinematics in a scene (M57, Docs/Decisions/0077-m57-ik-and-additive-layers.md decisions 3C to 3H): the solving pass
// of the AnimationSystem phase, its ground placement, targets and look-at, its state fields and ANIMATION_IK_INVALID.

namespace Engine {

	namespace {

		constexpr double Pi = 3.14159265358979323846;
		constexpr double FixedDelta = 1.0 / 60.0;
		constexpr AssetHandle RigHandle(0x1c57000000000001);
		constexpr AssetHandle StandHandle(0x1c57000000000002);
		constexpr AssetHandle SwingHandle(0x1c57000000000003);
		constexpr AssetHandle WalkHandle(0x1c57000000000004);
		constexpr AssetHandle StonesHandle(0x1c57000000000005);
		constexpr AssetHandle GiantHandle(0x1c57000000000006);
		constexpr float FootHeight = 0.08f;

		glm::quat About(const glm::vec3& axis, double degrees)
		{
			const double half = degrees * Pi / 360.0;
			const float sine = static_cast<float>(DetMath::Sin(half));
			return glm::quat(static_cast<float>(DetMath::Cos(half)), axis.x * sine, axis.y * sine, axis.z * sine);
		}

		// MakeGltfFixtures.py's IkRig: 18 joints facing +Z, the soles at the origin (the ankles FootHeight up), every inverse
		// bind the identity (no skin is drawn here).
		Ref<SkeletonData> MakeRig()
		{
			struct JointRow
			{
				std::string_view Name;
				int32_t Parent;
				glm::vec3 Translation;
			};
			constexpr std::array<JointRow, 18> Rows = { {
				{ "Pelvis", -1, { 0.0f, 0.95f, 0.0f } },
				{ "Spine", 0, { 0.0f, 0.15f, 0.0f } },
				{ "Neck", 1, { 0.0f, 0.35f, 0.0f } },
				{ "Head", 2, { 0.0f, 0.12f, 0.0f } },
				{ "EyeL", 3, { 0.03f, 0.08f, 0.09f } },
				{ "EyeR", 3, { -0.03f, 0.08f, 0.09f } },
				{ "UpperArmL", 1, { 0.2f, 0.3f, 0.0f } },
				{ "ForearmL", 6, { 0.0f, -0.28f, 0.0f } },
				{ "HandL", 7, { 0.0f, -0.26f, 0.0f } },
				{ "UpperArmR", 1, { -0.2f, 0.3f, 0.0f } },
				{ "ForearmR", 9, { 0.0f, -0.28f, 0.0f } },
				{ "HandR", 10, { 0.0f, -0.26f, 0.0f } },
				{ "ThighL", 0, { 0.1f, -0.05f, 0.0f } },
				{ "ShinL", 12, { 0.0f, -0.42f, 0.0f } },
				{ "FootL", 13, { 0.0f, -0.4f, 0.0f } },
				{ "ThighR", 0, { -0.1f, -0.05f, 0.0f } },
				{ "ShinR", 15, { 0.0f, -0.42f, 0.0f } },
				{ "FootR", 16, { 0.0f, -0.4f, 0.0f } },
			} };
			Ref<SkeletonData> skeleton = CreateRef<SkeletonData>();
			for (const JointRow& row : Rows)
				skeleton->Joints.push_back({ .Name = std::string(row.Name), .Parent = row.Parent, .Translation = row.Translation });
			return skeleton;
		}

		AnimationChannel RotationChannel(std::string_view joint, const glm::quat& from, const glm::quat& to)
		{
			return AnimationChannel{ .Target = std::string(joint), .Path = AnimationPath::Rotation, .Interpolation = AnimationInterpolation::Linear, .Times = { 0.0f, 1.0f }, .Values = { from.x, from.y, from.z, from.w, to.x, to.y, to.z, to.w } };
		}

		// Stand: the rest pose held for a second, with an event "Tap" at 0.1 s. Swing: the left leg's foot lifted (the thigh 30
		// degrees forward and the shin 60 back), the right leg straight. Walk: a looping second in place, each thigh swinging
		// 20 degrees forward and back and each shin bending 30 degrees through its leg's swing forward.
		void PublishRig(Test::InMemoryAssetManager& assets)
		{
			assets.Publish(RigHandle, MakeRig(), "Assets/Models/IkRig.gltf");
			Ref<AnimationClipData> stand = CreateRef<AnimationClipData>();
			stand->Duration = 1.0f;
			stand->Channels.push_back(AnimationChannel{ .Target = "Pelvis", .Path = AnimationPath::Translation, .Interpolation = AnimationInterpolation::Linear, .Times = { 0.0f, 1.0f }, .Values = { 0.0f, 0.95f, 0.0f, 0.0f, 0.95f, 0.0f } });
			stand->Events = { AnimationEvent{ .Name = "Tap", .Time = 0.1f } };
			assets.Publish(StandHandle, stand, "Assets/Models/IkRig.gltf");
			Ref<AnimationClipData> swing = CreateRef<AnimationClipData>();
			swing->Duration = 1.0f;
			swing->Channels.push_back(
				RotationChannel("ThighL", About(glm::vec3(-1.0f, 0.0f, 0.0f), 30.0), About(glm::vec3(-1.0f, 0.0f, 0.0f), 30.0)));
			swing->Channels.push_back(
				RotationChannel("ShinL", About(glm::vec3(1.0f, 0.0f, 0.0f), 60.0), About(glm::vec3(1.0f, 0.0f, 0.0f), 60.0)));
			assets.Publish(SwingHandle, swing, "Assets/Models/IkRig.gltf");
			Ref<AnimationClipData> walk = CreateRef<AnimationClipData>();
			walk->Duration = 1.0f;
			const glm::quat ahead = About(glm::vec3(-1.0f, 0.0f, 0.0f), 20.0);
			const glm::quat behind = About(glm::vec3(1.0f, 0.0f, 0.0f), 20.0);
			const glm::quat bent = About(glm::vec3(1.0f, 0.0f, 0.0f), 30.0);
			const glm::quat rest(1.0f, 0.0f, 0.0f, 0.0f);
			const auto keys = [](std::string_view joint, std::initializer_list<glm::quat> values)
			{
				AnimationChannel channel{ .Target = std::string(joint), .Path = AnimationPath::Rotation, .Interpolation = AnimationInterpolation::Linear, .Times = { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f } };
				for (const glm::quat& value : values)
					channel.Values.insert(channel.Values.end(), { value.x, value.y, value.z, value.w });
				return channel;
			};
			walk->Channels.push_back(keys("ThighL", { ahead, rest, behind, rest, ahead }));
			walk->Channels.push_back(keys("ShinL", { rest, rest, rest, bent, rest }));
			walk->Channels.push_back(keys("ThighR", { behind, rest, ahead, rest, behind }));
			walk->Channels.push_back(keys("ShinR", { rest, bent, rest, rest, rest }));
			assets.Publish(WalkHandle, walk, "Assets/Models/IkRig.gltf");
		}

		AnimatorComponent MakeAnimator(std::optional<AssetHandle> clip = std::nullopt)
		{
			AnimatorComponent animator;
			animator.Skeleton = TypedAssetHandle<AssetType::Skeleton>(RigHandle);
			if (clip.has_value())
				animator.Layers.push_back(AnimatorLayer{ .Clip = TypedAssetHandle<AssetType::AnimationClip>(*clip) });
			return animator;
		}

		AnimatorIkLimb MakeLeg(std::string_view side)
		{
			return AnimatorIkLimb{ .Root = std::format("Thigh{}", side),
				.Mid = std::format("Shin{}", side),
				.Tip = std::format("Foot{}", side),
				.RotationWeight = 1.0f,
				.Ground = true };
		}

		AnimatorIkLimb MakeArm(std::string_view side, UUID target, const glm::vec3& position = glm::vec3(0.0f))
		{
			return AnimatorIkLimb{ .Root = std::format("UpperArm{}", side),
				.Mid = std::format("Forearm{}", side),
				.Tip = std::format("Hand{}", side),
				.Target = target,
				.Position = position,
				.Pole = glm::vec3(0.0f, -1.0f, -0.5f) };
		}

		// Two grounded legs and the pelvis, dropped at once (PelvisSpeed 0) unless `pelvisSpeed` says otherwise.
		AnimatorIkComponent MakeGroundedIk(float pelvisSpeed = 0.0f)
		{
			AnimatorIkComponent ik;
			ik.Limbs = { MakeLeg("L"), MakeLeg("R") };
			ik.Ground.Pelvis = "Pelvis";
			ik.Ground.PelvisSpeed = pelvisSpeed;
			return ik;
		}

		void SetPose(Entity entity, const glm::vec3& translation, const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
		{
			entity.Patch<TransformComponent>([&translation, &rotation](TransformComponent& transform)
			{
				transform.Translation = translation;
				transform.Rotation = rotation;
			});
		}

		// A static box of `halfExtents` turned `degrees` about +Z, its top face through `top` (the slope rises toward +X).
		Entity AddSlope(Scene& scene, std::string_view name, const glm::vec3& top, float degrees, const glm::vec3& halfExtents)
		{
			const glm::quat turn = About(glm::vec3(0.0f, 0.0f, 1.0f), degrees);
			const glm::vec3 up = turn * glm::vec3(0.0f, 1.0f, 0.0f);
			Entity slope = Test::AddBoxBody(scene, name, top - up * halfExtents.y, halfExtents, BodyType::Static);
			SetPose(slope, top - up * halfExtents.y, turn);
			return slope;
		}

		// The world position of `joint` of `animator`'s last pose.
		glm::vec3 JointPosition(ConstEntity animator, std::string_view joint)
		{
			const std::optional<glm::mat4> world = FindAnimatorJointWorldTransform(animator, joint);
			REQUIRE(world.has_value());
			return glm::vec3((*world)[3]);
		}

		// The model position of `joint` in `animator`'s last pose.
		glm::vec3 ModelPosition(ConstEntity animator, std::string_view joint)
		{
			const AnimationPoseComponent& pose = animator.GetComponent<AnimationPoseComponent>();
			const std::optional<uint32_t> index = FindSkeletonJoint(*pose.Skeleton, joint);
			REQUIRE(index.has_value());
			return glm::vec3(pose.JointModel[*index][3]);
		}

		Scope<AnimationSystem> CreateSystem(Scene& scene, AssetManager& assets, const PhysicsSystem* physics = nullptr)
		{
			Result<Scope<AnimationSystem>> system =
				AnimationSystem::Create({ .RuntimeScene = &scene, .Assets = &assets, .Physics = physics });
			REQUIRE_MESSAGE(system.has_value(), system.error().ToString());
			return std::move(*system);
		}

		// A play session over `fixture` with `assets` and, when set, `observer` and project physics layers.
		Scope<PlaySession> StartSession(Test::SceneTestFixture& fixture, Test::InMemoryAssetManager& assets,
			IPlaySessionObserver* observer = nullptr, PlayMode mode = PlayMode::Play, std::vector<std::string> layers = {})
		{
			PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture, 42, mode);
			specification.Assets = &assets;
			specification.Observer = observer;
			if (!layers.empty())
			{
				specification.Project.Physics.Layers = layers;
				for (const std::string& layer : layers)
					specification.Project.Physics.Collisions.push_back({ "Default", layer });
			}
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, specification);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			(*session)->SetExtractionEnabled(false);
			return std::move(*session);
		}

		// Runs `action` in each FixedUpdate phase (the tick's gameplay code, before the AnimationSystem phase).
		class FixedUpdateDriver final : public IPlaySessionObserver
		{
		public:
			explicit FixedUpdateDriver(std::function<void(PlaySession&, uint64_t)> action)
				: m_Action(std::move(action))
			{
			}

			void OnPhase(PlaySession& session, PlaySessionPhase phase, uint64_t tick) override
			{
				if (phase == PlaySessionPhase::FixedUpdate)
					m_Action(session, tick);
			}
		private:
			std::function<void(PlaySession&, uint64_t)> m_Action;
		};

		class PlacementListener final : public IAnimationEventListener
		{
		public:
			PlacementListener(Scene& scene, std::string path)
				: m_Scene(&scene), m_Path(std::move(path))
			{
			}

			void OnAnimationEvent(const AnimationEventRecord& event) override
			{
				Events.push_back(event);
				Positions.push_back(TransformSystem::ComputeWorldMatrix(m_Scene->FindEntityByPath(m_Path))[3]);
			}

			std::vector<AnimationEventRecord> Events;
			std::vector<glm::vec3> Positions;
		private:
			Scene* m_Scene = nullptr; // documented back-reference: the test's scene
			std::string m_Path;
		};

		bool SameBits(const glm::vec3& a, const glm::vec3& b)
		{
			return std::bit_cast<uint32_t>(a.x) == std::bit_cast<uint32_t>(b.x)
				&& std::bit_cast<uint32_t>(a.y) == std::bit_cast<uint32_t>(b.y)
				&& std::bit_cast<uint32_t>(a.z) == std::bit_cast<uint32_t>(b.z);
		}

		double AngleDegrees(const glm::vec3& a, const glm::vec3& b)
		{
			const double dot = std::clamp(static_cast<double>(glm::dot(glm::normalize(a), glm::normalize(b))), -1.0, 1.0);
			return DetMath::ACos(dot) * 180.0 / Pi;
		}

		double YawDegrees(const glm::vec3& direction)
		{
			return DetMath::ATan2(static_cast<double>(direction.x), static_cast<double>(direction.z)) * 180.0 / Pi;
		}

	}

	TEST_SUITE("Scene")
	{
		// Decision 3E and S12's check: a character standing still on a 30-degree dune (a CharacterController whose model's
		// soles are at its origin, the capsule's base) puts each foot joint FootHeight above the slope along its normal, within
		// 2 cm, its sole on the ground; the downhill foot reaches down, so the pelvis drops; the probes pass through the
		// character's own capsule.
		TEST_CASE("AnimatorIk: on a 30-degree slope both soles rest on the ground within 2 cm and the pelvis lowers")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			static_cast<void>(AddSlope(edit, "Dune", glm::vec3(0.0f), 30.0f, glm::vec3(6.0f, 0.5f, 6.0f)));
			Entity stander = edit.CreateEntity("Stander");
			SetPose(stander, glm::vec3(0.0f, 0.3f, 0.0f));
			stander.AddComponent<CharacterControllerComponent>();
			Entity body = edit.CreateEntity("Body", stander);
			body.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			body.AddComponent<AnimatorIkComponent>(MakeGroundedIk(1.6f));
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Scope<PlaySession> session = StartSession(fixture, assets);
			Test::RunTicks(*session, 90);
			const Entity played = session->GetScene().FindEntityByPath("/Stander/Body");
			const glm::vec3 normal = About(glm::vec3(0.0f, 0.0f, 1.0f), 30.0) * glm::vec3(0.0f, 1.0f, 0.0f);
			for (const std::string_view foot : { "FootL", "FootR" })
			{
				CAPTURE(foot);
				const float height = glm::dot(JointPosition(played, foot), normal);
				CHECK(std::abs(height - FootHeight) < 0.02f);
			}
			// The left foot (+X) is uphill of the right one.
			CHECK(JointPosition(played, "FootL").y > JointPosition(played, "FootR").y + 0.05f);
			const float offset = played.GetComponent<AnimatorIkComponent>().PelvisOffset;
			CHECK(offset < -0.05f);
			CHECK(offset > -0.4f);
			CHECK(session->GetAnimation()->GetDiagnostics().empty());
		}

		// Decision 3E's goal: a swinging foot (the left, lifted 11 cm above the plane less FootHeight by its clip) keeps that
		// lift over the ground under it, while the stance foot rests FootHeight above it and the pelvis drops the 5 cm the
		// model floats; a probe that finds no ground (the left foot over a floor's edge) leaves its foot animated, lowered only
		// with the pelvis.
		TEST_CASE("AnimatorIk: a swinging foot keeps its lift, and a probe that misses leaves its foot animated")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			static_cast<void>(Test::AddBoxBody(edit, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(5.0f, 0.5f, 5.0f), BodyType::Static));
			static_cast<void>(Test::AddBoxBody(edit, "Ledge", glm::vec3(9.0f, -0.5f, 0.0f), glm::vec3(1.0f, 0.5f, 5.0f), BodyType::Static));
			Entity swinger = edit.CreateEntity("Swinger");
			SetPose(swinger, glm::vec3(0.0f, 0.05f, 0.0f));
			swinger.AddComponent<AnimatorComponent>(MakeAnimator(SwingHandle));
			swinger.AddComponent<AnimatorIkComponent>(MakeGroundedIk());
			Entity edge = edit.CreateEntity("Edge");
			SetPose(edge, glm::vec3(9.95f, 0.03f, 0.0f));
			edge.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			edge.AddComponent<AnimatorIkComponent>(MakeGroundedIk());
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Scope<PlaySession> session = StartSession(fixture, assets);
			Test::RunTicks(*session, 3);
			Scene& scene = session->GetScene();

			// The swing's animated left ankle is (0.1, 0.18986, 0.01) in the model: 0.10986 above the stance height.
			const Entity played = scene.FindEntityByPath("/Swinger");
			const float lift =
				0.42f * static_cast<float>(DetMath::Cos(30.0 * Pi / 180.0)) + 0.4f * static_cast<float>(DetMath::Cos(30.0 * Pi / 180.0));
			const float swingHeight = 0.9f - lift;
			CHECK(std::abs(JointPosition(played, "FootR").y - FootHeight) < 1e-3f);
			CHECK(std::abs(JointPosition(played, "FootL").y - swingHeight) < 1e-3f);
			CHECK(std::abs(played.GetComponent<AnimatorIkComponent>().PelvisOffset - -0.05f) < 1e-4f);

			const Entity hanging = scene.FindEntityByPath("/Edge");
			const float offset = hanging.GetComponent<AnimatorIkComponent>().PelvisOffset;
			CHECK(std::abs(offset - -0.03f) < 1e-4f);
			CHECK(std::abs(JointPosition(hanging, "FootR").y - FootHeight) < 1e-3f);
			CHECK(Test::ApproxEqual(ModelPosition(hanging, "FootL"), glm::vec3(0.1f, FootHeight + offset, 0.0f), 1e-5f));
			CHECK(session->GetAnimation()->GetDiagnostics().empty());
		}

		// Decision 4's question 7: the queries see the character's own bodies and triggers, which the probes skip: a Kinematic
		// pad below the Animator under the left foot and a trigger under the right one; and they hit only Ground.Layers' layers
		// (empty: every one), so a rock on the layer "Rock" under the left foot lifts it only when probed. A Foliage's stone
		// (M49: its hits name the Foliage's entity, which holds no collider component) is ground like any solid collider.
		// Another character's capsule is not, even when its entity holds a collider component (which forms no body): a rig
		// floating 5 cm over a Bystander's capsule finds no ground. And the accepted limit of W57.2's review: a hit does
		// not say which body it struck, so a trigger sphere on an entity that also holds a solid box (a pressure plate)
		// is ground, and the foot over it stands on the sphere's top.
		TEST_CASE("AnimatorIk: the probes skip the character's own bodies and triggers and hit only their layers")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			static_cast<void>(Test::AddGround(edit, "Floor"));
			Entity walker = edit.CreateEntity("Walker");
			walker.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			walker.AddComponent<AnimatorIkComponent>(MakeGroundedIk());
			static_cast<void>(
				Test::AddBoxBody(edit, "Pad", glm::vec3(0.1f, 0.04f, 0.0f), glm::vec3(0.06f, 0.02f, 0.1f), BodyType::Kinematic, walker));
			Entity trigger = Test::AddBoxBody(edit, "Trigger", glm::vec3(-0.1f, 0.04f, 0.0f), glm::vec3(0.06f, 0.02f, 0.1f), std::nullopt);
			trigger.Patch<BoxColliderComponent>([](BoxColliderComponent& collider)
			{
				collider.IsTrigger = true;
			});
			for (const auto& [name, x, layers] : { std::tuple{ "Climber", 5.0f, std::vector<std::string>{ "Default" } },
					 std::tuple{ "Scrambler", 8.0f, std::vector<std::string>{} }, std::tuple{ "Picker", 11.0f, std::vector<std::string>{ "Rock" } } })
			{
				Entity climber = edit.CreateEntity(name);
				SetPose(climber, glm::vec3(x, 0.0f, 0.0f));
				climber.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
				AnimatorIkComponent ik = MakeGroundedIk();
				ik.Ground.Layers = layers;
				climber.AddComponent<AnimatorIkComponent>(ik);
				Entity rock = Test::AddBoxBody(
					edit, std::format("Rock{}", name), glm::vec3(x + 0.1f, 0.05f, 0.0f), glm::vec3(0.06f, 0.05f, 0.1f), BodyType::Static);
				Test::PatchRigidBody(rock, [](RigidBodyComponent& body)
				{
					body.Layer = "Rock";
				});
			}
			Entity meadow = edit.CreateEntity("Meadow");
			meadow.AddComponent<TerrainComponent>();
			FoliageLayer stones;
			stones.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			stones.Collider = FoliageCollider::Box;
			stones.ColliderHalfExtents = glm::vec3(0.06f, 0.05f, 0.1f);
			stones.ColliderOffset = glm::vec3(0.0f, 0.05f, 0.0f);
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(StonesHandle);
			foliage.Layers = { stones };
			meadow.AddComponent<FoliageComponent>(foliage);
			Entity hiker = edit.CreateEntity("Hiker");
			SetPose(hiker, glm::vec3(14.0f, 0.0f, 0.0f));
			hiker.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			hiker.AddComponent<AnimatorIkComponent>(MakeGroundedIk());
			Entity bystander = edit.CreateEntity("Bystander");
			SetPose(bystander, glm::vec3(17.0f, 0.0f, 0.0f));
			bystander.AddComponent<CharacterControllerComponent>();
			bystander.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.1f) });
			Entity percher = edit.CreateEntity("Percher");
			SetPose(percher, glm::vec3(17.0f, 1.85f, 0.0f));
			percher.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			percher.AddComponent<AnimatorIkComponent>(MakeGroundedIk());
			Entity plate = edit.CreateEntity("Plate");
			SetPose(plate, glm::vec3(20.1f, 0.0f, 0.0f));
			plate.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.1f, 0.025f, 0.1f),
				.Offset = glm::vec3(0.0f, 0.025f, 0.0f) });
			plate.AddComponent<SphereColliderComponent>(SphereColliderComponent{ .Radius = 0.15f,
				.Offset = glm::vec3(0.0f, 0.15f, 0.0f),
				.IsTrigger = true });
			Entity stepper = edit.CreateEntity("Stepper");
			SetPose(stepper, glm::vec3(20.0f, 0.0f, 0.0f));
			stepper.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			stepper.AddComponent<AnimatorIkComponent>(MakeGroundedIk());
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			FoliageInstance stone;
			stone.Position = glm::vec3(14.1f, 0.0f, 0.0f);
			Ref<FoliageData> instances = CreateRef<FoliageData>();
			instances->Layers = { { stone } };
			CanonicalizeFoliageData(*instances);
			assets.Publish(StonesHandle, instances, "Assets/Terrain/Meadow.foliage");
			Scope<PlaySession> session = StartSession(fixture, assets, nullptr, PlayMode::Play, { "Default", "Rock" });
			Test::RunTicks(*session, 3);
			Scene& scene = session->GetScene();
			for (const std::string_view foot : { "FootL", "FootR" })
				CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Walker"), foot).y - FootHeight) < 1e-3f);
			// Layers {Default}: the rock is not probed. Every layer: the left foot stands on it. Layers {Rock}: so does the left
			// foot, and the right one finds nothing.
			CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Climber"), "FootL").y - FootHeight) < 1e-3f);
			CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Scrambler"), "FootL").y - (0.1f + FootHeight)) < 1e-3f);
			CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Scrambler"), "FootR").y - FootHeight) < 1e-3f);
			CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Picker"), "FootL").y - (0.1f + FootHeight)) < 1e-3f);
			CHECK(Test::ApproxEqual(ModelPosition(scene.FindEntityByPath("/Picker"), "FootR"), glm::vec3(-0.1f, FootHeight, 0.0f), 1e-5f));
			CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Hiker"), "FootL").y - (0.1f + FootHeight)) < 1e-3f);
			CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Hiker"), "FootR").y - FootHeight) < 1e-3f);
			const Entity perched = scene.FindEntityByPath("/Percher");
			CHECK(perched.GetComponent<AnimatorIkComponent>().PelvisOffset == 0.0f);
			CHECK(Test::ApproxEqual(ModelPosition(perched, "FootL"), glm::vec3(0.1f, FootHeight, 0.0f), 1e-5f));
			CHECK(Test::ApproxEqual(ModelPosition(perched, "FootR"), glm::vec3(-0.1f, FootHeight, 0.0f), 1e-5f));
			// Over the sphere's top (0.3 m up at its centre, under the left foot): far above the plate's box (5 cm).
			CHECK(JointPosition(scene.FindEntityByPath("/Stepper"), "FootL").y > 0.3f);
			CHECK(std::abs(JointPosition(scene.FindEntityByPath("/Stepper"), "FootR").y - FootHeight) < 1e-3f);
			CHECK(session->GetAnimation()->GetDiagnostics().empty());
		}

		// Decision 3F's timing: a target the tick's gameplay code moves (here in the FixedUpdate phase, before the
		// AnimationSystem phase) is reached in that tick: after every tick the hand is on the ball, within 0.1 mm.
		TEST_CASE("AnimatorIk: a target moved in OnFixedUpdate is reached in the same tick")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			Entity ball = edit.CreateEntity("Ball");
			SetPose(ball, glm::vec3(0.3f, 1.1f, 0.25f));
			Entity reacher = edit.CreateEntity("Reacher");
			SetPose(reacher, glm::vec3(2.0f, 0.0f, -1.0f), About(glm::vec3(0.0f, 1.0f, 0.0f), 25.0));
			reacher.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			AnimatorIkComponent ik;
			ik.Limbs = { MakeArm("L", ball.GetUUID()) };
			reacher.AddComponent<AnimatorIkComponent>(ik);
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			FixedUpdateDriver driver([](PlaySession& session, uint64_t tick)
			{
				const double angle = static_cast<double>(tick) * 0.2;
				const Entity moved = session.GetScene().FindEntityByPath("/Ball");
				const Entity reaching = session.GetScene().FindEntityByPath("/Reacher");
				const glm::vec3 local(
					0.25f + 0.1f * static_cast<float>(DetMath::Cos(angle)), 1.1f + 0.1f * static_cast<float>(DetMath::Sin(angle)), 0.25f);
				SetPose(moved, glm::vec3(TransformSystem::ComputeWorldMatrix(reaching) * glm::vec4(local, 1.0f)));
			});
			Scope<PlaySession> session = StartSession(fixture, assets, &driver);
			for (uint32_t tick = 0; tick < 40; ++tick)
			{
				CAPTURE(tick);
				session->Tick();
				const glm::vec3 target = TransformSystem::GetWorldPosition(session->GetScene().FindEntityByPath("/Ball"));
				CHECK(glm::length(JointPosition(session->GetScene().FindEntityByPath("/Reacher"), "HandL") - target) < 1e-4f);
			}
		}

		// Decision 3K: a driver under a moving vehicle (a Dynamic cart falling and spinning, which physics moves after the
		// AnimationSystem phase) whose hands hold the grips of a wheel the tick's gameplay code turns: its goals are taken
		// through the cart's chain, so after every tick both hands are on their grips (each at its Position), within 1 mm.
		TEST_CASE("AnimatorIk: hands on the wheel of a moving parent stay on its grips at every tick")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			Entity cart = Test::AddBoxBody(edit, "Cart", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.5f, 0.2f, 0.8f), BodyType::Dynamic);
			Entity wheel = edit.CreateEntity("Wheel", cart);
			SetPose(wheel, glm::vec3(0.0f, 1.35f, 0.3f));
			Entity gripL = edit.CreateEntity("GripL", wheel);
			SetPose(gripL, glm::vec3(0.18f, 0.0f, 0.0f));
			Entity gripR = edit.CreateEntity("GripR", wheel);
			SetPose(gripR, glm::vec3(-0.18f, 0.0f, 0.0f));
			Entity driver = edit.CreateEntity("Driver", cart);
			SetPose(driver, glm::vec3(0.0f, 0.2f, 0.0f));
			driver.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			const glm::vec3 grip(0.0f, 0.0f, -0.02f);
			AnimatorIkComponent ik;
			ik.Limbs = { MakeArm("L", gripL.GetUUID(), grip), MakeArm("R", gripR.GetUUID(), grip) };
			ik.Limbs[1].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), 40.0);
			ik.Limbs[1].RotationWeight = 1.0f;
			driver.AddComponent<AnimatorIkComponent>(ik);
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			FixedUpdateDriver steering([](PlaySession& session, uint64_t tick)
			{
				Scene& scene = session.GetScene();
				SetPose(scene.FindEntityByPath("/Cart/Wheel"), glm::vec3(0.0f, 1.35f, 0.3f),
					About(glm::vec3(0.0f, 0.0f, 1.0f), 60.0 * DetMath::Sin(static_cast<double>(tick) * 0.1)));
				if (tick == 1)
				{
					const UUID id = scene.FindEntityByPath("/Cart").GetUUID();
					REQUIRE(session.GetPhysics().SetLinearVelocity(id, glm::vec3(2.0f, 1.0f, 0.5f)).has_value());
					REQUIRE(session.GetPhysics().SetAngularVelocity(id, glm::vec3(0.4f, 1.5f, -0.6f)).has_value());
				}
			});
			Scope<PlaySession> session = StartSession(fixture, assets, &steering);
			Scene& scene = session->GetScene();
			const glm::vec3 start = TransformSystem::GetWorldPosition(scene.FindEntityByPath("/Cart"));
			for (uint32_t tick = 0; tick < 120; ++tick)
			{
				CAPTURE(tick);
				session->Tick();
				const Entity played = scene.FindEntityByPath("/Cart/Driver");
				for (const auto& [hand, path] : { std::pair{ "HandL", "/Cart/Wheel/GripL" }, std::pair{ "HandR", "/Cart/Wheel/GripR" } })
				{
					const glm::vec3 target(TransformSystem::ComputeWorldMatrix(scene.FindEntityByPath(path)) * glm::vec4(grip, 1.0f));
					CHECK(glm::length(JointPosition(played, hand) - target) < 1e-3f);
				}
			}
			// The cart moved and turned under the hands.
			CHECK(glm::length(TransformSystem::GetWorldPosition(scene.FindEntityByPath("/Cart")) - start) > 2.0f);
			// The right hand holds its grip's rotation.
			const Result<TransformDecomposition> hand =
				TransformSystem::DecomposeMatrix(*FindAnimatorJointWorldTransform(scene.FindEntityByPath("/Cart/Driver"), "HandR"));
			REQUIRE(hand.has_value());
			const glm::quat expected =
				TransformSystem::GetWorldRotation(scene.FindEntityByPath("/Cart/Wheel/GripR")) * ik.Limbs[1].Rotation;
			for (const glm::vec3 axis : { glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f) })
				CHECK(Test::ApproxEqual(hand->Rotation * axis, expected * axis, 1e-3f));
		}

		// Decision 3F's look: LookDirection turns at most TurnSpeed a second toward the visitor (at once at the first look),
		// the head following it; once the visitor stops inside the limits the head looks at it within a degree, and with the
		// visitor behind the goat the head holds at MaxYaw.
		TEST_CASE("AnimatorIk: a look-at follows a target across its view at its turn speed and holds at its limits")
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Entity visitor = scene.CreateEntity("Visitor");
			SetPose(visitor, glm::vec3(-3.0f, 1.6f, 3.0f));
			Entity goat = scene.CreateEntity("Goat");
			goat.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			AnimatorIkComponent ik;
			ik.LookAt = AnimatorIkLookAt{
				.Head = "Head", .Neck = "Neck", .LeftEye = "EyeL", .RightEye = "EyeR", .Target = visitor.GetUUID(), .TurnSpeed = 90.0f
			};
			goat.AddComponent<AnimatorIkComponent>(ik);
			TransformSystem::Update(scene);
			Scope<AnimationSystem> system = CreateSystem(scene, assets);
			const auto head = [&goat]()
			{
				const std::optional<glm::mat4> world = FindAnimatorJointWorldTransform(goat, "Head");
				REQUIRE(world.has_value());
				return std::pair{ glm::vec3((*world)[3]), glm::vec3((*world) * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f)) };
			};
			system->Step(SimStep::FromTick(0, FixedDelta));
			glm::vec3 previous = goat.GetComponent<AnimatorIkComponent>().LookDirection;
			// The first look is set at once.
			CHECK(std::abs(YawDegrees(previous) - -45.0) < 2.0);
			for (uint64_t tick = 1; tick < 120; ++tick)
			{
				CAPTURE(tick);
				// The visitor walks across the goat's view, from 45 degrees left to 45 degrees right, in its first 30 ticks.
				const float across = std::min(static_cast<float>(tick) / 30.0f, 1.0f);
				SetPose(visitor, glm::vec3(-3.0f + 6.0f * across, 1.6f, 3.0f));
				system->Step(SimStep::FromTick(tick, FixedDelta));
				const glm::vec3 look = goat.GetComponent<AnimatorIkComponent>().LookDirection;
				CHECK(std::abs(glm::length(look) - 1.0f) < 1e-5f);
				CHECK(AngleDegrees(look, previous) <= 90.0 * FixedDelta + 1e-3);
				previous = look;
			}
			TransformSystem::Update(scene);
			const auto [position, forward] = head();
			CHECK(AngleDegrees(forward, TransformSystem::GetWorldPosition(visitor) - position) < 1.0);
			// Behind the goat, beyond MaxYaw (70 degrees): the head holds at it.
			SetPose(visitor, glm::vec3(3.0f, 1.6f, -3.0f));
			for (uint64_t tick = 120; tick < 240; ++tick)
				system->Step(SimStep::FromTick(tick, FixedDelta));
			TransformSystem::Update(scene);
			CHECK(std::abs(YawDegrees(head().second) - 70.0) < 0.1);
			CHECK(system->GetDiagnostics().empty());
		}

		// Decision 3D's order: the solving pass comes before M41's attaching pass and the event dispatch, so a lamp attached
		// to the solved hand sits on the ball the hand holds, at every tick and when the clip's event reaches the listener.
		TEST_CASE("AnimatorIk: a BoneAttachment on a solved joint follows the solved pose, and animation events read it")
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Entity ball = scene.CreateEntity("Ball");
			SetPose(ball, glm::vec3(0.35f, 1.05f, 0.3f));
			Entity holder = scene.CreateEntity("Holder");
			holder.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			AnimatorIkComponent ik;
			ik.Limbs = { MakeArm("L", ball.GetUUID()) };
			holder.AddComponent<AnimatorIkComponent>(ik);
			Entity lamp = scene.CreateEntity("Lamp", holder);
			lamp.AddComponent<BoneAttachmentComponent>(BoneAttachmentComponent{ .Bone = "HandL" });
			TransformSystem::Update(scene);
			Scope<AnimationSystem> system = CreateSystem(scene, assets);
			PlacementListener listener(scene, "/Holder/Lamp");
			system->SetEventListener(&listener);
			const glm::vec3 target = TransformSystem::GetWorldPosition(ball);
			for (uint64_t tick = 0; tick < 12; ++tick)
			{
				CAPTURE(tick);
				system->Step(SimStep::FromTick(tick, FixedDelta));
				CHECK(glm::length(glm::vec3(TransformSystem::ComputeWorldMatrix(lamp)[3]) - target) < 1e-4f);
			}
			REQUIRE(listener.Events.size() == 1);
			CHECK(listener.Events[0].Name == "Tap");
			CHECK(glm::length(listener.Positions[0] - target) < 1e-4f);
			// The animated hand hangs at (0.2, 0.86, 0): far from the ball.
			CHECK(glm::length(target - glm::vec3(0.2f, 0.86f, 0.0f)) > 0.3f);
			CHECK(system->GetDiagnostics().empty());
		}

		// Decision 3C: PelvisOffset and LookDirection are serialized component data, so the state hash covers them; once the
		// pose holds (a settled character watching a still target) further ticks write neither, so no revision moves.
		TEST_CASE("AnimatorIk: PelvisOffset and LookDirection are hashed engine state that a held pose leaves unchanged")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			static_cast<void>(Test::AddGround(edit, "Floor"));
			Entity post = edit.CreateEntity("Post");
			SetPose(post, glm::vec3(1.0f, 1.5f, 3.0f));
			Entity watcher = edit.CreateEntity("Watcher");
			SetPose(watcher, glm::vec3(0.0f, 0.04f, 0.0f));
			watcher.AddComponent<AnimatorComponent>(MakeAnimator());
			AnimatorIkComponent ik = MakeGroundedIk(1.6f);
			ik.LookAt = AnimatorIkLookAt{ .Head = "Head", .Target = post.GetUUID(), .TurnSpeed = 120.0f };
			watcher.AddComponent<AnimatorIkComponent>(ik);
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Scope<PlaySession> session = StartSession(fixture, assets);
			Test::RunTicks(*session, 60);
			Scene& scene = session->GetScene();
			const Entity played = scene.FindEntityByPath("/Watcher");
			const AnimatorIkComponent settled = played.GetComponent<AnimatorIkComponent>();
			CHECK(std::abs(settled.PelvisOffset - -0.04f) < 1e-4f);
			CHECK(glm::length(settled.LookDirection) > 0.99f);
			const uint64_t revision = scene.GetRevision();
			const uint64_t hash = scene.ComputeStateHash();
			Test::RunTicks(*session, 30);
			CHECK(scene.GetRevision() == revision);
			CHECK(scene.ComputeStateHash() == hash);
			CHECK(std::bit_cast<uint32_t>(played.GetComponent<AnimatorIkComponent>().PelvisOffset)
				== std::bit_cast<uint32_t>(settled.PelvisOffset));
			CHECK(SameBits(played.GetComponent<AnimatorIkComponent>().LookDirection, settled.LookDirection));
			// Each field reaches the hash.
			played.Patch<AnimatorIkComponent>([](AnimatorIkComponent& written)
			{
				written.PelvisOffset = -0.1f;
			});
			const uint64_t lowered = scene.ComputeStateHash();
			CHECK(lowered != hash);
			played.Patch<AnimatorIkComponent>([](AnimatorIkComponent& written)
			{
				written.LookDirection = glm::vec3(0.0f, 0.0f, 1.0f);
			});
			CHECK(scene.ComputeStateHash() != lowered);
		}

		// Decision 3C (M50's read-only stored fields): scripts read PelvisOffset and LookDirection and their writes raise;
		// every reflected JSON write (automation's entity.update and edit.batch, AddComponent with a value) refuses a change of
		// them, InvalidState, and keeps an omitted one; the fields are ReadOnly, which the inspector draws disabled; the loader
		// reads them.
		TEST_CASE("AnimatorIk: scripts, automation and the inspector read PelvisOffset and LookDirection and cannot write them")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* info = registry->FindComponent("AnimatorIk");
			REQUIRE(info != nullptr);
			for (const std::string_view field : { "PelvisOffset", "LookDirection" })
			{
				CAPTURE(field);
				REQUIRE(info->FindField(field) != nullptr);
				CHECK(info->FindField(field)->IsReadOnly());
				CHECK(info->FindField(field)->GetMeta().Serialized);
				CHECK(info->FindField(field)->GetMeta().Scriptable);
			}

			Test::SceneTestFixture fixture;
			Entity entity = fixture.GetScene().CreateEntity("Rig");
			entity.AddComponent<AnimatorComponent>(MakeAnimator());
			AnimatorIkComponent ik;
			ik.PelvisOffset = -0.2f;
			ik.LookDirection = glm::vec3(0.0f, 0.0f, 1.0f);
			entity.AddComponent<AnimatorIkComponent>(ik);
			const Result<Json> current = ComponentAccess::GetComponentJson(entity, "AnimatorIk");
			REQUIRE(current.has_value());
			CHECK((*current)["PelvisOffset"] == Json(-0.2f));
			const auto patch = [](std::string_view text)
			{
				Json json = Json::parse(text, nullptr, false);
				REQUIRE_FALSE(json.is_discarded());
				return json;
			};
			const Status offset = ComponentAccess::PatchComponentJson(entity, "AnimatorIk", patch(R"({ "PelvisOffset": -0.5 })"));
			REQUIRE_FALSE(offset.has_value());
			CHECK(offset.error().GetCode() == ErrorCode::InvalidState);
			const Status look = ComponentAccess::PatchComponentJson(entity, "AnimatorIk", patch(R"({ "LookDirection": [1, 0, 0] })"));
			REQUIRE_FALSE(look.has_value());
			CHECK(look.error().GetCode() == ErrorCode::InvalidState);
			// A write of the other fields keeps them.
			REQUIRE(ComponentAccess::PatchComponentJson(entity, "AnimatorIk", patch(R"({ "Ground": { "FootHeight": 0.1 } })")).has_value());
			CHECK(entity.GetComponent<AnimatorIkComponent>().PelvisOffset == -0.2f);
			CHECK(entity.GetComponent<AnimatorIkComponent>().Ground.FootHeight == 0.1f);
			const Status added = ComponentAccess::SetFieldValue(entity, "AnimatorIk", "PelvisOffset", Value::FromFloat(-0.1f));
			CHECK_FALSE(added.has_value());
		}

		// Decision 3D: the world pause holds the phase, so the solved pose and the state hold; Simulate runs the phase and
		// solves as Play does; an edit scene runs no AnimationSystem, and the editor's preview (PoseAnimator) solves no IK.
		TEST_CASE("AnimatorIk: the world pause holds the solved pose, Simulate solves, and edit scenes do not")
		{
			for (const PlayMode mode : { PlayMode::Play, PlayMode::Simulate })
			{
				CAPTURE(static_cast<int>(mode));
				Test::SceneTestFixture fixture;
				Scene& edit = fixture.GetScene();
				static_cast<void>(Test::AddGround(edit, "Floor"));
				Entity ball = edit.CreateEntity("Ball");
				SetPose(ball, glm::vec3(0.3f, 1.1f, 0.3f));
				Entity rig = edit.CreateEntity("Rig");
				SetPose(rig, glm::vec3(0.0f, 0.04f, 0.0f));
				rig.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
				AnimatorIkComponent ik = MakeGroundedIk(0.5f);
				ik.Limbs.push_back(MakeArm("L", ball.GetUUID()));
				rig.AddComponent<AnimatorIkComponent>(ik);
				Test::InMemoryAssetManager assets;
				PublishRig(assets);
				Scope<PlaySession> session = StartSession(fixture, assets, nullptr, mode);
				Test::RunTicks(*session, 4);
				Scene& scene = session->GetScene();
				const Entity played = scene.FindEntityByPath("/Rig");
				CHECK(glm::length(JointPosition(played, "HandL") - glm::vec3(0.3f, 1.1f, 0.3f)) < 1e-4f);
				const float easing = played.GetComponent<AnimatorIkComponent>().PelvisOffset;
				CHECK(easing < 0.0f);
				CHECK(easing > -0.04f);
				if (mode == PlayMode::Simulate)
					continue;

				REQUIRE(session->RequestWorldPause(true).has_value());
				Test::RunTicks(*session, 1);
				const float paused = played.GetComponent<AnimatorIkComponent>().PelvisOffset;
				const std::vector<glm::mat4> pose = played.GetComponent<AnimationPoseComponent>().JointModel;
				Test::RunTicks(*session, 10);
				CHECK(std::bit_cast<uint32_t>(played.GetComponent<AnimatorIkComponent>().PelvisOffset) == std::bit_cast<uint32_t>(paused));
				CHECK(played.GetComponent<AnimationPoseComponent>().JointModel == pose);
				REQUIRE(session->RequestWorldPause(false).has_value());
				Test::RunTicks(*session, 10);
				CHECK(played.GetComponent<AnimatorIkComponent>().PelvisOffset < paused);
			}

			// The edit scene: the preview poses the clip and nothing else.
			Test::SceneTestFixture fixture;
			Entity ball = fixture.GetScene().CreateEntity("Ball");
			SetPose(ball, glm::vec3(0.3f, 1.1f, 0.3f));
			Entity rig = fixture.GetScene().CreateEntity("Rig");
			rig.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			AnimatorIkComponent ik;
			ik.Limbs = { MakeArm("L", ball.GetUUID()) };
			rig.AddComponent<AnimatorIkComponent>(ik);
			TransformSystem::Update(fixture.GetScene());
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			const uint64_t revision = fixture.GetScene().GetRevision();
			REQUIRE(PoseAnimator(rig, assets).has_value());
			CHECK(Test::ApproxEqual(ModelPosition(rig, "HandL"), glm::vec3(0.2f, 0.86f, 0.0f), 1e-5f));
			CHECK(fixture.GetScene().GetRevision() == revision);
			CHECK(rig.GetComponent<AnimatorIkComponent>().LookDirection == glm::vec3(0.0f));
		}

		// Decision 3H: FindAnimatorIkIssues reports each cause, the first per entity: a joint the Skeleton lacks (with close
		// names), a limb that is no chain of ancestors, a grounded limb without a Pelvis, a layer the project does not declare
		// (only with the project's layers), a LookAt naming a neck without a Head; a clean AnimatorIk and a disabled one report
		// nothing. At run time the AnimationSystem raises each once per entity, however many ticks it solves.
		TEST_CASE("AnimatorIk: FindAnimatorIkIssues reports each cause of ANIMATION_IK_INVALID once per entity")
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			const auto add = [&scene](std::string_view name, const AnimatorIkComponent& ik)
			{
				Entity entity = scene.CreateEntity(name);
				entity.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
				entity.AddComponent<AnimatorIkComponent>(ik);
				return entity;
			};
			AnimatorIkComponent misspelt = MakeGroundedIk();
			misspelt.Limbs[1].Tip = "FootRR";
			const Entity missing = add("Missing", misspelt);
			AnimatorIkComponent crossed;
			crossed.Limbs = { AnimatorIkLimb{ .Root = "ThighL", .Mid = "ShinR", .Tip = "FootR" } };
			const Entity broken = add("Broken", crossed);
			AnimatorIkComponent floating = MakeGroundedIk();
			floating.Ground.Pelvis.clear();
			const Entity pelvisless = add("Pelvisless", floating);
			AnimatorIkComponent layered = MakeGroundedIk();
			layered.Ground.Layers = { "Default", "Dunes" };
			const Entity unknown = add("Unknown", layered);
			AnimatorIkComponent headless;
			headless.LookAt.Neck = "Neck";
			const Entity blind = add("Blind", headless);
			static_cast<void>(add("Clean", MakeGroundedIk()));
			Entity off = add("Off", misspelt);
			off.SetActive(false);

			const Result<PhysicsLayerTable> layers = PhysicsLayerTable::Create(std::vector<std::string>{ "Default" }, {});
			REQUIRE(layers.has_value());
			const std::vector<AnimationSceneIssue> issues = FindAnimatorIkIssues(scene, assets, &*layers);
			REQUIRE(issues.size() == 5);
			const std::array<std::pair<UUID, std::string_view>, 5> expected = { { { missing.GetUUID(), "Limbs" },
				{ broken.GetUUID(), "Limbs" }, { pelvisless.GetUUID(), "Ground" }, { unknown.GetUUID(), "Ground" },
				{ blind.GetUUID(), "LookAt" } } };
			for (size_t index = 0; index < expected.size(); ++index)
			{
				CAPTURE(index);
				CHECK(issues[index].Code == AnimationIkInvalidCode);
				CHECK(issues[index].Severity == DiagnosticSeverity::Warning);
				CHECK(issues[index].Component == "AnimatorIk");
				CHECK(issues[index].Entity == expected[index].first);
				CHECK(issues[index].Field == expected[index].second);
				CHECK_FALSE(issues[index].Hint.empty());
			}
			CHECK(issues[0].Message.find("'FootRR'") != std::string::npos);
			CHECK(issues[0].Message.find("'FootR'") != std::string::npos);
			CHECK(issues[3].Message.find("'Dunes'") != std::string::npos);
			// Without the project's layers no layer is checked.
			CHECK(FindAnimatorIkIssues(scene, assets, nullptr).size() == 4);

			// Run time: each once per entity, the layer's cause with the session's layers only (here none, without physics).
			TransformSystem::Update(scene);
			Scope<AnimationSystem> system = CreateSystem(scene, assets);
			for (uint64_t tick = 0; tick < 5; ++tick)
				system->Step(SimStep::FromTick(tick, FixedDelta));
			size_t raised = 0;
			for (const AnimationSceneIssue& issue : system->GetDiagnostics())
				raised += issue.Code == AnimationIkInvalidCode ? 1 : 0;
			CHECK(raised == 4);
		}

		// Decision 3F: a Target missing from the scene, disabled, or pending destruction (and then destroyed) skips its limb,
		// which keeps its animated pose (the Stand pose's left hand), and the limb solves again once its target is back; a
		// Target scaled to nothing, whose matrix does not decompose, still has a position, which the hand reaches.
		TEST_CASE("AnimatorIk: a target missing, disabled or destroyed leaves its limb animated, and one scaled to nothing is reached")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			Entity ball = edit.CreateEntity("Ball");
			SetPose(ball, glm::vec3(0.3f, 1.1f, 0.3f));
			Entity reacher = edit.CreateEntity("Reacher");
			reacher.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			AnimatorIkComponent ik;
			ik.Limbs = { MakeArm("L", ball.GetUUID()) };
			ik.Limbs[0].RotationWeight = 1.0f;
			reacher.AddComponent<AnimatorIkComponent>(ik);
			Entity stray = edit.CreateEntity("Stray");
			stray.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			AnimatorIkComponent lost;
			lost.Limbs = { MakeArm("L", UUID(0x1c57000000000099)) };
			stray.AddComponent<AnimatorIkComponent>(lost);
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Scope<PlaySession> session = StartSession(fixture, assets);
			Test::RunTicks(*session, 2);
			Scene& scene = session->GetScene();
			const glm::vec3 goal(0.3f, 1.1f, 0.3f);
			const glm::vec3 animated(0.2f, 0.86f, 0.0f);
			const Entity played = scene.FindEntityByPath("/Reacher");
			Entity target = scene.FindEntityByPath("/Ball");
			CHECK(glm::length(JointPosition(played, "HandL") - goal) < 1e-4f);
			CHECK(Test::ApproxEqual(ModelPosition(scene.FindEntityByPath("/Stray"), "HandL"), animated, 1e-5f));
			target.SetActive(false);
			Test::RunTicks(*session, 1);
			CHECK(Test::ApproxEqual(ModelPosition(played, "HandL"), animated, 1e-5f));
			target.SetActive(true);
			Test::RunTicks(*session, 1);
			CHECK(glm::length(JointPosition(played, "HandL") - goal) < 1e-4f);
			target.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(0.0f);
			});
			Test::RunTicks(*session, 1);
			CHECK(glm::length(JointPosition(played, "HandL") - goal) < 1e-4f);
			scene.DestroyEntity(target);
			Test::RunTicks(*session, 1);
			CHECK(Test::ApproxEqual(ModelPosition(played, "HandL"), animated, 1e-5f));
			Test::RunTicks(*session, 1);
			CHECK(Test::ApproxEqual(ModelPosition(played, "HandL"), animated, 1e-5f));
			CHECK(session->GetAnimation()->GetDiagnostics().empty());
		}

		// Decision 3E made exact: Ground.Weight fades the whole placement: PelvisOffset holds the whole drop the ground asks
		// (4 cm, the model floating that much), and the pelvis is lowered by it times the weight; at weight 0 nothing is placed
		// and nothing lowered, and PelvisOffset eases back to 0 at PelvisSpeed (1.2 m/s: 2 cm a tick).
		TEST_CASE("AnimatorIk: Ground.Weight scales the pelvis drop, and without placement PelvisOffset eases back to 0")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			static_cast<void>(Test::AddGround(edit, "Floor"));
			Entity rig = edit.CreateEntity("Rig");
			SetPose(rig, glm::vec3(0.0f, 0.04f, 0.0f));
			rig.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
			AnimatorIkComponent ik = MakeGroundedIk();
			ik.Ground.Weight = 0.5f;
			rig.AddComponent<AnimatorIkComponent>(ik);
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Scope<PlaySession> session = StartSession(fixture, assets);
			Test::RunTicks(*session, 2);
			const Entity played = session->GetScene().FindEntityByPath("/Rig");
			CHECK(std::abs(played.GetComponent<AnimatorIkComponent>().PelvisOffset - -0.04f) < 1e-4f);
			CHECK(Test::ApproxEqual(ModelPosition(played, "Pelvis"), glm::vec3(0.0f, 0.93f, 0.0f), 1e-5f));
			played.Patch<AnimatorIkComponent>([](AnimatorIkComponent& written)
			{
				written.Ground.Weight = 0.0f;
				written.Ground.PelvisSpeed = 1.2f;
			});
			Test::RunTicks(*session, 1);
			CHECK(std::abs(played.GetComponent<AnimatorIkComponent>().PelvisOffset - -0.02f) < 1e-4f);
			CHECK(Test::ApproxEqual(ModelPosition(played, "Pelvis"), glm::vec3(0.0f, 0.95f, 0.0f), 1e-6f));
			CHECK(Test::ApproxEqual(ModelPosition(played, "FootL"), glm::vec3(0.1f, FootHeight, 0.0f), 1e-5f));
			Test::RunTicks(*session, 1);
			CHECK(played.GetComponent<AnimatorIkComponent>().PelvisOffset == 0.0f);
		}

		// Decision 3E's rotation: a grounded foot (RotationWeight 1) is turned from its animated rotation (upright here) toward
		// the slope's normal by AlignToSlope: its sole's up is world up at 0, half way at 0.5, the normal at 1.
		TEST_CASE("AnimatorIk: AlignToSlope turns a grounded foot from its animated rotation onto the slope")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			static_cast<void>(AddSlope(edit, "Dune", glm::vec3(0.0f), 30.0f, glm::vec3(6.0f, 0.5f, 6.0f)));
			const std::array<std::tuple<std::string_view, float, float>, 3> standers = { {
				{ "Flat", -2.0f, 0.0f },
				{ "Half", 0.0f, 0.5f },
				{ "Full", 2.0f, 1.0f },
			} };
			for (const auto& [name, z, align] : standers)
			{
				Entity stander = edit.CreateEntity(std::string(name));
				SetPose(stander, glm::vec3(0.0f, 0.3f, z));
				stander.AddComponent<CharacterControllerComponent>();
				Entity body = edit.CreateEntity("Body", stander);
				body.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
				AnimatorIkComponent ik = MakeGroundedIk(1.6f);
				ik.Ground.AlignToSlope = align;
				body.AddComponent<AnimatorIkComponent>(ik);
			}
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			Scope<PlaySession> session = StartSession(fixture, assets);
			Test::RunTicks(*session, 90);
			const glm::vec3 normal = About(glm::vec3(0.0f, 0.0f, 1.0f), 30.0) * glm::vec3(0.0f, 1.0f, 0.0f);
			for (const auto& [name, z, align] : standers)
			{
				CAPTURE(name);
				const Entity body = session->GetScene().FindEntityByPath(std::format("/{}/Body", name));
				for (const std::string_view foot : { "FootL", "FootR" })
				{
					CAPTURE(foot);
					const std::optional<glm::mat4> world = FindAnimatorJointWorldTransform(body, foot);
					REQUIRE(world.has_value());
					const glm::vec3 up((*world)[1]);
					CHECK(std::abs(AngleDegrees(up, glm::vec3(0.0f, 1.0f, 0.0f)) - 30.0 * align) < 0.05);
					CHECK(std::abs(AngleDegrees(up, normal) - 30.0 * (1.0 - align)) < 0.05);
				}
			}
		}

		// M23's rule in the solving pass: a solve that leaves a value that is not finite (a head 2e38 m from its root whose eye
		// sits back at the root: turned 180 degrees toward a point behind it, the eye lands past the float range) is dropped
		// for the tick, the stepped pose kept and the state left, with one warning for the entity however many ticks repeat it.
		TEST_CASE("AnimatorIk: a solved pose that is not finite is dropped for the tick with one warning")
		{
			Test::SceneTestFixture fixture;
			Entity giant = fixture.GetScene().CreateEntity("Giant");
			AnimatorComponent animator;
			animator.Skeleton = TypedAssetHandle<AssetType::Skeleton>(GiantHandle);
			giant.AddComponent<AnimatorComponent>(animator);
			AnimatorIkComponent ik;
			ik.LookAt = AnimatorIkLookAt{ .Head = "Head", .LeftEye = "Eye", .Position = glm::vec3(2e38f, 0.0f, -5.0f), .MaxYaw = 180.0f };
			giant.AddComponent<AnimatorIkComponent>(ik);
			Test::InMemoryAssetManager assets;
			Ref<SkeletonData> skeleton = CreateRef<SkeletonData>();
			skeleton->Joints.push_back({ .Name = "Root" });
			skeleton->Joints.push_back({ .Name = "Head", .Parent = 0, .Translation = glm::vec3(2e38f, 0.0f, 0.0f) });
			skeleton->Joints.push_back({ .Name = "Eye", .Parent = 1, .Translation = glm::vec3(-2e38f, 0.0f, 0.0f) });
			assets.Publish(GiantHandle, skeleton, "Assets/Models/Giant.gltf");
			const Test::ExpectLog dropped(LogLevel::Warn, "solved a pose that is not finite");
			Scope<PlaySession> session = StartSession(fixture, assets);
			Test::RunTicks(*session, 3);
			const Entity played = session->GetScene().FindEntityByPath("/Giant");
			CHECK(dropped.GetMatchCount() == 1);
			CHECK(ModelPosition(played, "Eye") == glm::vec3(0.0f));
			CHECK(ModelPosition(played, "Head") == glm::vec3(2e38f, 0.0f, 0.0f));
			CHECK(played.GetComponent<AnimatorIkComponent>().LookDirection == glm::vec3(0.0f));
		}

		// The pass's joint cache holds a reference to each Skeleton it resolved names in; once the scene holds no Animator
		// (the last one destroyed after the phase of its tick) the next step releases it, though the pass no longer runs.
		// Counted against the same scene without an AnimatorIk, whose step releases the others.
		TEST_CASE("AnimatorIk: the solving pass releases its Skeletons once the scene holds no Animator")
		{
			std::array<long, 2> released{};
			for (const bool solving : { false, true })
			{
				CAPTURE(solving);
				Test::SceneTestFixture fixture;
				Entity ball = fixture.GetScene().CreateEntity("Ball");
				SetPose(ball, glm::vec3(0.3f, 1.1f, 0.3f));
				Entity reacher = fixture.GetScene().CreateEntity("Reacher");
				reacher.AddComponent<AnimatorComponent>(MakeAnimator(StandHandle));
				if (solving)
				{
					AnimatorIkComponent ik;
					ik.Limbs = { MakeArm("L", ball.GetUUID()) };
					reacher.AddComponent<AnimatorIkComponent>(ik);
				}
				Test::InMemoryAssetManager assets;
				PublishRig(assets);
				Scope<PlaySession> session = StartSession(fixture, assets);
				Test::RunTicks(*session, 2);
				Scene& scene = session->GetScene();
				const AssetRef<SkeletonData> skeleton = scene.FindEntityByPath("/Reacher").GetComponent<AnimationPoseComponent>().Skeleton;
				REQUIRE(skeleton != nullptr);
				scene.DestroyEntity(scene.FindEntityByPath("/Reacher"));
				scene.FlushPendingDestroys();
				const long before = skeleton.use_count();
				Test::RunTicks(*session, 1);
				released[solving ? 1 : 0] = before - skeleton.use_count();
			}
			CHECK(released[1] == released[0] + 1);
		}

		// Determinism (decision 6): 600 ticks of a character walking in place on a 30-degree slope (the walk's swinging feet
		// lifted), its grounded legs probing, its pelvis easing, a hand on a circling ball and its look following it at its
		// turn speed, hash every tick's solved joint matrices and state fields to one committed value in Debug and Release.
		TEST_CASE("AnimatorIk: a character stepped 600 ticks on a slope ends at its committed hash")
		{
			Test::SceneTestFixture fixture;
			Scene& edit = fixture.GetScene();
			static_cast<void>(AddSlope(edit, "Dune", glm::vec3(0.0f), 30.0f, glm::vec3(6.0f, 0.5f, 6.0f)));
			Entity ball = edit.CreateEntity("Ball");
			Entity walker = edit.CreateEntity("Walker");
			SetPose(walker, glm::vec3(0.0f, 0.3f, 0.0f), About(glm::vec3(0.0f, 1.0f, 0.0f), 20.0));
			walker.AddComponent<CharacterControllerComponent>();
			Entity body = edit.CreateEntity("Body", walker);
			body.AddComponent<AnimatorComponent>(MakeAnimator(WalkHandle));
			AnimatorIkComponent ik = MakeGroundedIk(1.6f);
			ik.Limbs.push_back(MakeArm("R", ball.GetUUID()));
			ik.LookAt = AnimatorIkLookAt{
				.Head = "Head", .Neck = "Neck", .LeftEye = "EyeL", .RightEye = "EyeR", .Target = ball.GetUUID(), .TurnSpeed = 60.0f
			};
			body.AddComponent<AnimatorIkComponent>(ik);
			Test::InMemoryAssetManager assets;
			PublishRig(assets);
			FixedUpdateDriver circling([](PlaySession& session, uint64_t tick)
			{
				const SinCosResult<double> turn = DetMath::SinCos(static_cast<double>(tick) * 0.05);
				const glm::vec3 local(-0.25f + 0.15f * static_cast<float>(turn.Cos), 1.15f + 0.1f * static_cast<float>(turn.Sin), 0.3f);
				const glm::mat4 world = TransformSystem::ComputeWorldMatrix(session.GetScene().FindEntityByPath("/Walker/Body"));
				SetPose(session.GetScene().FindEntityByPath("/Ball"), glm::vec3(world * glm::vec4(local, 1.0f)));
			});
			Scope<PlaySession> session = StartSession(fixture, assets, &circling);
			XXH64Hasher hasher;
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				session->Tick();
				const Entity played = session->GetScene().FindEntityByPath("/Walker/Body");
				const AnimationPoseComponent& pose = played.GetComponent<AnimationPoseComponent>();
				const uint64_t digest = ComputeAnimationPoseDigest(pose.JointModel, pose.Morphs);
				hasher.Update(std::as_bytes(std::span(&digest, 1)));
				const AnimatorIkComponent& state = played.GetComponent<AnimatorIkComponent>();
				hasher.Update(std::as_bytes(std::span(&state.PelvisOffset, 1)));
				hasher.Update(std::as_bytes(std::span(&state.LookDirection.x, 3)));
			}
			CHECK(session->GetAnimation()->GetDiagnostics().empty());
			// Committed from Debug and confirmed in Release.
			CHECK(std::format("{:016x}", hasher.Digest()) == "4e4bbaa470a10948");
		}
	}

}
