#include "TestsPCH.h"

#include "Engine/Scene/JointDebugDraw.h"

#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Core/Time.h"
#include "Engine/Scene/ColliderDebugDraw.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PointJointComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ExpectLog.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

// The joints' debug view (M37, Docs/Decisions/0054-m37-joints.md decision 11): the colour of each state, the records of an
// edit scene (from the components, refusals included) and of a play session (where the bodies hold the joints, at the
// view's alpha), their lines, and the Colliders flag's hook in AppendRenderAnnotations. M69 (Docs/Decisions/0093-m69-joints-ii.md
// decision 3H): the eight new types' shapes, in an edit scene and in play.

namespace Engine {

	namespace {

		const JointDebugShape* FindJointShape(const std::vector<JointDebugShape>& shapes, UUID entity)
		{
			const auto found = std::find_if(shapes.begin(), shapes.end(), [entity](const JointDebugShape& shape)
			{
				return shape.Entity == entity;
			});
			return found == shapes.end() ? nullptr : &*found;
		}

		bool IsNear(const glm::vec3& a, const glm::vec3& b, float tolerance = 1.0e-3f)
		{
			return glm::length(a - b) < tolerance;
		}

		// A door hinged to the world about Y at its left edge, a weld authored broken, a hinge with a zero axis (refused), and a
		// bob on a rope 2 m below a static post.
		void AddJointedScene(Scene& scene)
		{
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(1.0f, 2.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f), .Axis = glm::vec3(0.0f, 1.0f, 0.0f) });
			Entity weld = Test::AddBoxBody(scene, "Weld", glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			weld.AddComponent<FixedJointComponent>(FixedJointComponent{ .Broken = true });
			Entity bent = Test::AddBoxBody(scene, "Bent", glm::vec3(10.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			bent.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(0.0f) });
			Entity post = Test::AddBoxBody(scene, "Post", glm::vec3(15.0f, 5.0f, 0.0f), glm::vec3(0.1f), BodyType::Static);
			Entity bob = Test::AddSphereBody(scene, "Bob", glm::vec3(15.0f, 3.0f, 0.0f), 0.1f, BodyType::Dynamic);
			bob.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedBody = post.GetUUID(), .MinDistance = 0.0f, .MaxDistance = 2.0f });
		}

		// M69: a ball on a point joint, a bucket on a swing-twist joint authored broken, a rod in a 30 degree cone about -Y, a
		// drawer on a six-DOF joint, a cart on a straight 2 m path to the world, a load and its counterweight on a pulley over two
		// fixed points, a gear pair on a falling frame and a pinion with its rack, each coupled, a gear coupling naming no hinge
		// (refused), a bead on a path a falling rail holds, and a shoulder on a swing-twist joint in force. No gravity reaches
		// the path's cart, so it stays at the path's start.
		void AddNewJointsScene(Scene& scene)
		{
			Entity ball = Test::AddSphereBody(scene, "Ball", glm::vec3(0.0f, 2.0f, 0.0f), 0.1f, BodyType::Dynamic);
			ball.AddComponent<PointJointComponent>(PointJointComponent{ .Anchor = glm::vec3(0.0f, 0.5f, 0.0f) });
			Entity bucket = Test::AddBoxBody(scene, "Bucket", glm::vec3(3.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			bucket.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .Broken = true });
			Entity rod = Test::AddBoxBody(scene, "Rod", glm::vec3(6.0f, 2.0f, 0.0f), glm::vec3(0.05f, 0.5f, 0.05f), BodyType::Dynamic);
			rod.AddComponent<ConeJointComponent>(ConeJointComponent{ .Anchor = glm::vec3(0.0f, 0.5f, 0.0f), .Axis = glm::vec3(0.0f, -1.0f, 0.0f), .HalfConeAngle = 30.0f });
			Entity drawer = Test::AddBoxBody(scene, "Drawer", glm::vec3(9.0f, 2.0f, 0.0f), glm::vec3(0.3f, 0.1f, 0.3f), BodyType::Dynamic);
			SixDofJointComponent slide;
			slide.RotationX = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
			slide.RotationY = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
			slide.RotationZ = SixDofRotationAxis{ .Mode = SixDofAxisMode::Fixed };
			drawer.AddComponent<SixDofJointComponent>(slide);
			Entity cart = Test::AddBoxBody(scene, "Cart", glm::vec3(12.0f, 1.0f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
			PathJointComponent track;
			track.Points = { PathJointPoint{ .Position = glm::vec3(0.0f), .Tangent = glm::vec3(2.0f, 0.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(2.0f, 0.0f, 0.0f), .Tangent = glm::vec3(2.0f, 0.0f, 0.0f) } };
			cart.AddComponent<PathJointComponent>(track);
			Test::PatchRigidBody(cart, [](RigidBodyComponent& body)
			{
				body.GravityFactor = 0.0f;
			});
			Entity counterweight = Test::AddBoxBody(scene, "Counterweight", glm::vec3(17.0f, 2.0f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
			Entity load = Test::AddBoxBody(scene, "Load", glm::vec3(15.0f, 2.0f, 0.0f), glm::vec3(0.2f), BodyType::Dynamic);
			load.AddComponent<PulleyJointComponent>(PulleyJointComponent{ .ConnectedBody = counterweight.GetUUID(),
				.FixedPoint = glm::vec3(0.0f, 1.0f, 0.0f),
				.ConnectedFixedPoint = glm::vec3(2.0f, 1.0f, 0.0f) });
			const auto hinged = [&scene](std::string_view name, const glm::vec3& position, UUID frame)
			{
				Entity gear = Test::AddSphereBody(scene, name, position, 0.2f, BodyType::Dynamic);
				gear.AddComponent<HingeJointComponent>(HingeJointComponent{ .ConnectedBody = frame, .Axis = glm::vec3(0.0f, 0.0f, 1.0f) });
				return gear;
			};
			Entity frame = Test::AddBoxBody(scene, "Frame", glm::vec3(20.5f, 2.0f, -1.0f), glm::vec3(0.75f, 0.1f, 0.1f), BodyType::Dynamic);
			Entity first = hinged("First", glm::vec3(20.0f, 2.0f, 0.0f), frame.GetUUID());
			Entity second = hinged("Second", glm::vec3(21.0f, 2.0f, 0.0f), frame.GetUUID());
			Entity mesh = scene.CreateEntity("Mesh");
			mesh.AddComponent<GearJointComponent>(GearJointComponent{ .Hinge = first.GetUUID(), .ConnectedHinge = second.GetUUID() });
			Entity pinion = hinged("Pinion", glm::vec3(24.0f, 2.0f, 0.0f), UUID());
			Entity rack = Test::AddBoxBody(scene, "Rack", glm::vec3(24.0f, 1.0f, 0.0f), glm::vec3(0.5f, 0.05f, 0.05f), BodyType::Dynamic);
			rack.AddComponent<SliderJointComponent>(SliderJointComponent{});
			Entity winch = scene.CreateEntity("Winch");
			winch.AddComponent<RackAndPinionJointComponent>(RackAndPinionJointComponent{ .Hinge = pinion.GetUUID(), .Slider = rack.GetUUID() });
			Entity loose = scene.CreateEntity("Loose");
			loose.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(30.0f, 2.0f, 0.0f);
			});
			loose.AddComponent<GearJointComponent>(GearJointComponent{});
			Entity rail = Test::AddBoxBody(scene, "Rail", glm::vec3(35.0f, 2.5f, 0.0f), glm::vec3(1.0f, 0.1f, 0.1f), BodyType::Dynamic);
			Entity bead = Test::AddSphereBody(scene, "Bead", glm::vec3(35.0f, 2.0f, 0.0f), 0.1f, BodyType::Dynamic);
			PathJointComponent wire{ .ConnectedBody = rail.GetUUID() };
			wire.Points = { PathJointPoint{ .Position = glm::vec3(0.0f), .Tangent = glm::vec3(2.0f, 0.0f, 0.0f) },
				PathJointPoint{ .Position = glm::vec3(2.0f, 0.0f, 0.0f), .Tangent = glm::vec3(2.0f, 0.0f, 0.0f) } };
			bead.AddComponent<PathJointComponent>(wire);
			Entity shoulder = Test::AddBoxBody(scene, "Shoulder", glm::vec3(40.0f, 2.0f, 0.0f), glm::vec3(0.3f, 0.1f, 0.1f), BodyType::Dynamic);
			shoulder.AddComponent<SwingTwistJointComponent>(SwingTwistJointComponent{ .Anchor = glm::vec3(-0.3f, 0.0f, 0.0f) });
			TransformSystem::Update(scene);
		}

		// The lines AppendJointDebugDraw draws for `shape`: its cross, its axis, a six-DOF's two other axes or a cone's four rim
		// lines, the line to its connected point (but a pulley's) and its path's segments.
		size_t CountJointLines(const JointDebugShape& shape)
		{
			size_t lines = 3;
			if (shape.Axis != glm::vec3(0.0f))
				++lines;
			if (shape.Axis != glm::vec3(0.0f) && shape.Normal != glm::vec3(0.0f))
				lines += shape.Type == PhysicsJointType::SixDof ? 2 : (shape.Type == PhysicsJointType::Cone ? 4 : 0);
			if (shape.ConnectedPoint != shape.Point && shape.Type != PhysicsJointType::Pulley)
				++lines;
			if (!shape.Path.empty())
				lines += shape.Path.size() - 1;
			return lines;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("JointDebugDraw: every state has its own colour")
		{
			std::set<std::tuple<float, float, float, float>> colours;
			for (const JointDebugState state : { JointDebugState::InForce, JointDebugState::Broken, JointDebugState::Refused })
			{
				const glm::vec4 colour = GetJointDebugColor(state);
				CHECK(colour.a == 1.0f);
				colours.insert({ colour.r, colour.g, colour.b, colour.a });
			}
			CHECK(colours.size() == 3);
			// None is a collider category's (the W37.2 review's finding 7), so a joint on its body's outline stands out.
			for (const ColliderDebugCategory category : { ColliderDebugCategory::Static, ColliderDebugCategory::Kinematic, ColliderDebugCategory::Dynamic,
					 ColliderDebugCategory::Sleeping, ColliderDebugCategory::Trigger, ColliderDebugCategory::Character, ColliderDebugCategory::Invalid })
			{
				const glm::vec4 colour = GetColliderDebugColor(category);
				CHECK_FALSE(colours.contains({ colour.r, colour.g, colour.b, colour.a }));
			}
		}

		TEST_CASE("JointDebugDraw: an edit scene draws each joint where its components place it, in its state's colour")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			AddJointedScene(scene);
			// The W37.2 review's finding 3: what the session would refuse though the composition accepts it. An axis of 1e-5
			// on a child scaled 0.01 vanishes in the world (the session's "frame"), and an anchor 1e9 m out lies beyond
			// MaxPhysicsCoordinate (the world's refusal).
			Entity body = Test::AddBoxBody(scene, "Body", glm::vec3(20.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			Entity faint = scene.CreateEntity("Faint");
			REQUIRE(scene.SetParent(faint, body, {}, false).has_value());
			faint.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(0.01f);
			});
			faint.AddComponent<HingeJointComponent>(HingeJointComponent{ .Axis = glm::vec3(1.0e-5f, 0.0f, 0.0f) });
			Entity far = Test::AddBoxBody(scene, "Far", glm::vec3(1000.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			far.AddComponent<FixedJointComponent>(FixedJointComponent{ .Anchor = glm::vec3(MaxPhysicsCoordinate, 0.0f, 0.0f) });
			const std::vector<JointDebugShape> shapes = BuildJointDebugDraw(scene, PhysicsLayerTable(), nullptr);
			REQUIRE(shapes.size() == 6);
			// Canonical order of the entities.
			CHECK(shapes[0].Entity == Test::GetEntityId(scene, "/Door"));

			const JointDebugShape* door = FindJointShape(shapes, Test::GetEntityId(scene, "/Door"));
			REQUIRE(door != nullptr);
			CHECK(door->Type == PhysicsJointType::Hinge);
			CHECK(door->State == JointDebugState::InForce);
			CHECK(IsNear(door->Point, glm::vec3(0.5f, 2.0f, 0.0f)));
			CHECK(IsNear(door->ConnectedPoint, door->Point));
			CHECK(IsNear(door->Axis, glm::vec3(0.0f, 1.0f, 0.0f)));

			const JointDebugShape* weld = FindJointShape(shapes, Test::GetEntityId(scene, "/Weld"));
			REQUIRE(weld != nullptr);
			CHECK(weld->State == JointDebugState::Broken);
			CHECK(weld->Axis == glm::vec3(0.0f));

			// A zero axis cannot be made: drawn red, at its entity.
			const JointDebugShape* bent = FindJointShape(shapes, Test::GetEntityId(scene, "/Bent"));
			REQUIRE(bent != nullptr);
			CHECK(bent->State == JointDebugState::Refused);
			CHECK(IsNear(bent->Point, glm::vec3(10.0f, 2.0f, 0.0f)));

			// A rope reaches from its anchor to the connected body's.
			const JointDebugShape* bob = FindJointShape(shapes, Test::GetEntityId(scene, "/Bob"));
			REQUIRE(bob != nullptr);
			CHECK(bob->State == JointDebugState::InForce);
			CHECK(IsNear(bob->Point, glm::vec3(15.0f, 3.0f, 0.0f)));
			CHECK(IsNear(bob->ConnectedPoint, glm::vec3(15.0f, 5.0f, 0.0f)));

			const JointDebugShape* faintShape = FindJointShape(shapes, Test::GetEntityId(scene, "/Body/Faint"));
			REQUIRE(faintShape != nullptr);
			CHECK(faintShape->State == JointDebugState::Refused);
			CHECK(IsNear(faintShape->Point, glm::vec3(20.0f, 2.0f, 0.0f)));
			const JointDebugShape* farShape = FindJointShape(shapes, Test::GetEntityId(scene, "/Far"));
			REQUIRE(farShape != nullptr);
			CHECK(farShape->State == JointDebugState::Refused);
		}

		TEST_CASE("JointDebugDraw: a scene without a joint component draws no joint")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddBoxBody(scene, "Box", glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic));
			CHECK(BuildJointDebugDraw(scene, PhysicsLayerTable(), nullptr).empty());
		}

		TEST_CASE("JointDebugDraw: a play session draws a joint in force where the bodies hold it and one it did not make as refused")
		{
			Test::SceneTestFixture fixture;
			AddJointedScene(fixture.GetScene());
			// The bent hinge's refusal.
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture));
			REQUIRE(session.has_value());
			Test::RunTicks(**session, 60);
			const Scene& runtime = (*session)->GetScene();
			const PhysicsSystem& physics = (*session)->GetPhysics();
			const std::vector<JointDebugShape> shapes = BuildJointDebugDraw(runtime, PhysicsLayerTable(), &physics);

			// The bob has fallen to the end of its rope: the line runs from where the bob holds it to the post.
			const UUID bobId = Test::GetEntityId(runtime, "/Bob");
			const JointDebugShape* bob = FindJointShape(shapes, bobId);
			const std::optional<PhysicsJointReport> report = physics.GetJointInfo(bobId);
			REQUIRE(bob != nullptr);
			REQUIRE(report.has_value());
			REQUIRE(report->Created);
			CHECK(bob->State == JointDebugState::InForce);
			CHECK(IsNear(bob->Point, report->Point));
			CHECK(IsNear(bob->ConnectedPoint, glm::vec3(15.0f, 5.0f, 0.0f)));
			CHECK(glm::length(bob->Point - bob->ConnectedPoint) == doctest::Approx(2.0f).epsilon(0.02));

			const JointDebugShape* weld = FindJointShape(shapes, Test::GetEntityId(runtime, "/Weld"));
			const JointDebugShape* bent = FindJointShape(shapes, Test::GetEntityId(runtime, "/Bent"));
			REQUIRE(weld != nullptr);
			REQUIRE(bent != nullptr);
			CHECK(weld->State == JointDebugState::Broken);
			CHECK(bent->State == JointDebugState::Refused);
		}

		TEST_CASE("JointDebugDraw: AppendJointDebugDraw draws a cross, the axis and the line to the connected point on top")
		{
			JointDebugShape hinge;
			hinge.Type = PhysicsJointType::Hinge;
			hinge.Point = glm::vec3(1.0f, 2.0f, 3.0f);
			hinge.ConnectedPoint = hinge.Point;
			hinge.Axis = glm::vec3(0.0f, 1.0f, 0.0f);
			JointDebugShape rope;
			rope.Type = PhysicsJointType::Distance;
			rope.State = JointDebugState::Broken;
			rope.Point = glm::vec3(0.0f);
			rope.ConnectedPoint = glm::vec3(0.0f, 2.0f, 0.0f);
			const std::array<JointDebugShape, 2> shapes = { hinge, rope };

			DebugDrawList list;
			AppendJointDebugDraw(shapes, list);
			const auto commands = list.GetCommands();
			// The hinge: three cross lines and its axis; the rope: three cross lines and its line.
			REQUIRE(commands.size() == 8);
			for (size_t index = 0; index < commands.size(); ++index)
			{
				CAPTURE(index);
				const DebugDrawCommand& command = commands[index];
				REQUIRE(std::holds_alternative<DebugLine>(command.Shape));
				CHECK(command.Depth == DebugDepthMode::OnTop);
				CHECK(command.Duration == 0.0f);
				CHECK(command.Color == GetJointDebugColor(index < 4 ? JointDebugState::InForce : JointDebugState::Broken));
			}
			const DebugLine& axis = std::get<DebugLine>(commands[3].Shape);
			CHECK(IsNear(axis.From, glm::vec3(1.0f, 2.0f - JointDebugAxisLength * 0.5f, 3.0f)));
			CHECK(IsNear(axis.To, glm::vec3(1.0f, 2.0f + JointDebugAxisLength * 0.5f, 3.0f)));
			const DebugLine& line = std::get<DebugLine>(commands[7].Shape);
			CHECK(line.From == rope.Point);
			CHECK(line.To == rope.ConnectedPoint);
		}

		TEST_CASE("JointDebugDraw: a play view draws a joint in force where its body's mesh is drawn, at the view's alpha")
		{
			// The W37.2 review's finding 2: between two fixed steps a joint in force sits at its body's rendered pose, as the
			// body's collider record does (BuildColliderDebugDraw at the same alpha), not up to a step ahead of it.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity ball = Test::AddSphereBody(scene, "Ball", glm::vec3(0.0f, 50.0f, 0.0f), 0.5f, BodyType::Dynamic);
			Test::PatchRigidBody(ball, [](RigidBodyComponent& body)
			{
				body.GravityFactor = 0.0f;
				body.LinearDamping = 0.0f;
				body.InitialLinearVelocity = glm::vec3(12.0f, 0.0f, 0.0f);
			});
			// A slack rope to a point 10 m above: in force, and it never pulls.
			ball.AddComponent<DistanceJointComponent>(DistanceJointComponent{ .ConnectedAnchor = glm::vec3(0.0f, 60.0f, 0.0f), .MaxDistance = 1000.0f });
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture));
			REQUIRE(session.has_value());
			Test::RunTicks(**session, 2);
			constexpr float ViewAlpha = 0.5f;
			(*session)->FixedStep();
			(*session)->FrameUpdate(FrameTime{ .DeltaTime = 1.0 / 120.0, .UnscaledDeltaTime = 1.0 / 120.0, .Alpha = ViewAlpha, .FrameIndex = 3 });
			const Scene& runtime = (*session)->GetScene();
			const PhysicsSystem& physics = (*session)->GetPhysics();
			const UUID id = Test::GetEntityId(runtime, "/Ball");

			const std::vector<ColliderDebugShape> colliders = BuildColliderDebugDraw(runtime, PhysicsLayerTable(), &physics, nullptr, { .Alpha = ViewAlpha });
			REQUIRE(colliders.size() == 1);
			const std::vector<JointDebugShape> atView = BuildJointDebugDraw(runtime, PhysicsLayerTable(), &physics, ViewAlpha);
			const JointDebugShape* rope = FindJointShape(atView, id);
			REQUIRE(rope != nullptr);
			CHECK(rope->State == JointDebugState::InForce);
			CHECK(IsNear(rope->Point, colliders[0].Position));
			// The rope's other end is the world's: it does not move.
			CHECK(IsNear(rope->ConnectedPoint, glm::vec3(0.0f, 60.0f, 0.0f)));
			// At alpha 1 the joint sits where the bodies hold it, half a step (0.1 m at 12 m/s and 60 Hz) ahead of the drawn ball.
			const std::optional<PhysicsJointReport> report = physics.GetJointInfo(id);
			REQUIRE(report.has_value());
			const std::vector<JointDebugShape> stepped = BuildJointDebugDraw(runtime, PhysicsLayerTable(), &physics);
			const JointDebugShape* atStep = FindJointShape(stepped, id);
			REQUIRE(atStep != nullptr);
			CHECK(IsNear(atStep->Point, report->Point));
			CHECK(report->Point.x - rope->Point.x == doctest::Approx(0.1f).epsilon(0.01));
		}

		TEST_CASE("JointDebugDraw: each new joint type draws its shape in its state's colour")
		{
			Test::SceneTestFixture fixture;
			AddNewJointsScene(fixture.GetScene());
			const Scene& scene = fixture.GetScene();
			const std::vector<JointDebugShape> edit = BuildJointDebugDraw(scene, PhysicsLayerTable(), nullptr);
			// The eight new types' joints, the three hinges and the slider the couplings join, the refused coupling, the bead's
			// path and the shoulder's swing-twist.
			REQUIRE(edit.size() == 15);
			const auto shapeOf = [](const std::vector<JointDebugShape>& shapes, const Scene& where, std::string_view path)
			{
				const JointDebugShape* shape = FindJointShape(shapes, Test::GetEntityId(where, path));
				REQUIRE_MESSAGE(shape != nullptr, std::string(path));
				return *shape;
			};

			// From the components: the point joint's cross alone; the broken swing-twist's twist axis (its entity's X axis).
			const JointDebugShape ball = shapeOf(edit, scene, "/Ball");
			CHECK(ball.Type == PhysicsJointType::Point);
			CHECK(ball.State == JointDebugState::InForce);
			CHECK(IsNear(ball.Point, glm::vec3(0.0f, 2.5f, 0.0f)));
			CHECK(ball.Axis == glm::vec3(0.0f));
			CHECK(ball.Path.empty());
			const JointDebugShape bucket = shapeOf(edit, scene, "/Bucket");
			CHECK(bucket.State == JointDebugState::Broken);
			CHECK(IsNear(bucket.Axis, glm::vec3(1.0f, 0.0f, 0.0f)));
			// The cone: its axis, a normal across it and its half angle; the six-DOF joint: its X and Y axes.
			const JointDebugShape rod = shapeOf(edit, scene, "/Rod");
			CHECK(IsNear(rod.Axis, glm::vec3(0.0f, -1.0f, 0.0f)));
			CHECK(glm::length(rod.Normal) == doctest::Approx(1.0f));
			CHECK(glm::dot(rod.Normal, rod.Axis) == doctest::Approx(0.0f).epsilon(1.0e-5));
			CHECK(rod.Angle == doctest::Approx(std::numbers::pi_v<float> / 6.0f));
			const JointDebugShape drawer = shapeOf(edit, scene, "/Drawer");
			CHECK(IsNear(drawer.Axis, glm::vec3(1.0f, 0.0f, 0.0f)));
			CHECK(IsNear(drawer.Normal, glm::vec3(0.0f, 1.0f, 0.0f)));
			// The path's curve, JointDebugPathSegments a span, through its points; the pulley's rope over its fixed points.
			const JointDebugShape cart = shapeOf(edit, scene, "/Cart");
			REQUIRE(cart.Path.size() == JointDebugPathSegments + 1);
			CHECK(IsNear(cart.Path.front(), glm::vec3(12.0f, 1.0f, 0.0f)));
			CHECK(IsNear(cart.Path[JointDebugPathSegments / 2], glm::vec3(13.0f, 1.0f, 0.0f)));
			CHECK(IsNear(cart.Path.back(), glm::vec3(14.0f, 1.0f, 0.0f)));
			const JointDebugShape load = shapeOf(edit, scene, "/Load");
			REQUIRE(load.Path.size() == 4);
			CHECK(IsNear(load.Path[0], glm::vec3(15.0f, 2.0f, 0.0f)));
			CHECK(IsNear(load.Path[1], glm::vec3(15.0f, 3.0f, 0.0f)));
			CHECK(IsNear(load.Path[2], glm::vec3(17.0f, 3.0f, 0.0f)));
			CHECK(IsNear(load.Path[3], glm::vec3(17.0f, 2.0f, 0.0f)));
			// The couplings: a line between their joints; one naming no hinge is refused, at its own entity.
			const JointDebugShape mesh = shapeOf(edit, scene, "/Mesh");
			CHECK(mesh.State == JointDebugState::InForce);
			CHECK(IsNear(mesh.Point, glm::vec3(20.0f, 2.0f, 0.0f)));
			CHECK(IsNear(mesh.ConnectedPoint, glm::vec3(21.0f, 2.0f, 0.0f)));
			const JointDebugShape winch = shapeOf(edit, scene, "/Winch");
			CHECK(IsNear(winch.Point, glm::vec3(24.0f, 2.0f, 0.0f)));
			CHECK(IsNear(winch.ConnectedPoint, glm::vec3(24.0f, 1.0f, 0.0f)));
			const JointDebugShape loose = shapeOf(edit, scene, "/Loose");
			CHECK(loose.State == JointDebugState::Refused);
			CHECK(IsNear(loose.Point, glm::vec3(30.0f, 2.0f, 0.0f)));

			// Each shape's lines, in its state's colour.
			for (const JointDebugShape& shape : edit)
			{
				CAPTURE(GetPhysicsJointComponentName(shape.Type));
				DebugDrawList list;
				AppendJointDebugDraw(std::span(&shape, 1), list);
				const auto commands = list.GetCommands();
				CHECK(commands.size() == CountJointLines(shape));
				for (const DebugDrawCommand& command : commands)
				{
					REQUIRE(std::holds_alternative<DebugLine>(command.Shape));
					CHECK(command.Color == GetJointDebugColor(shape.State));
					CHECK(command.Depth == DebugDepthMode::OnTop);
				}
			}
			// The cone's rim lines leave its point at its half angle about its axis; the six-DOF joint's third axis is Z.
			{
				DebugDrawList list;
				AppendJointDebugDraw(std::span(&rod, 1), list);
				const auto commands = list.GetCommands();
				REQUIRE(commands.size() == 8);
				for (size_t index = 4; index < 8; ++index)
				{
					const DebugLine& rim = std::get<DebugLine>(commands[index].Shape);
					CHECK(IsNear(rim.From, rod.Point));
					const glm::vec3 out = glm::normalize(rim.To - rim.From);
					CHECK(glm::dot(out, rod.Axis) == doctest::Approx(std::sqrt(3.0f) / 2.0f).epsilon(1.0e-4));
				}
				DebugDrawList axes;
				AppendJointDebugDraw(std::span(&drawer, 1), axes);
				REQUIRE(axes.GetCommands().size() == 6);
				const DebugLine& third = std::get<DebugLine>(axes.GetCommands()[5].Shape);
				CHECK(IsNear(glm::normalize(third.To - third.From), glm::vec3(0.0f, 0.0f, 1.0f)));
			}

			// In play: where the bodies hold them. The path (to the world) stays where it was formed, the pulley's fixed points
			// where they were, the gear's line between its turning gears' hinge points; the refused coupling is drawn refused.
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture));
			REQUIRE(session.has_value());
			Test::RunTicks(**session, 30);
			const Scene& runtime = (*session)->GetScene();
			const PhysicsSystem& physics = (*session)->GetPhysics();
			const std::vector<JointDebugShape> play = BuildJointDebugDraw(runtime, PhysicsLayerTable(), &physics);
			REQUIRE(play.size() == 15);
			const JointDebugShape playedCart = shapeOf(play, runtime, "/Cart");
			REQUIRE(playedCart.Path.size() == JointDebugPathSegments + 1);
			CHECK(IsNear(playedCart.Path.front(), glm::vec3(12.0f, 1.0f, 0.0f)));
			CHECK(IsNear(playedCart.Path.back(), glm::vec3(14.0f, 1.0f, 0.0f)));
			CHECK(playedCart.State == JointDebugState::InForce);
			const JointDebugShape playedLoad = shapeOf(play, runtime, "/Load");
			REQUIRE(playedLoad.Path.size() == 4);
			CHECK(IsNear(playedLoad.Path[1], glm::vec3(15.0f, 3.0f, 0.0f)));
			CHECK(IsNear(playedLoad.Path[2], glm::vec3(17.0f, 3.0f, 0.0f)));
			CHECK(IsNear(playedLoad.Path[0], playedLoad.Point));
			CHECK(IsNear(playedLoad.Path[3], playedLoad.ConnectedPoint));
			const JointDebugShape playedRod = shapeOf(play, runtime, "/Rod");
			CHECK(playedRod.State == JointDebugState::InForce);
			CHECK(glm::dot(playedRod.Normal, playedRod.Axis) == doctest::Approx(0.0f).epsilon(1.0e-4));
			CHECK(playedRod.Angle == doctest::Approx(std::numbers::pi_v<float> / 6.0f));
			const JointDebugShape playedDrawer = shapeOf(play, runtime, "/Drawer");
			CHECK(glm::length(playedDrawer.Normal) == doctest::Approx(1.0f).epsilon(1.0e-4));
			const JointDebugShape playedMesh = shapeOf(play, runtime, "/Mesh");
			CHECK(playedMesh.State == JointDebugState::InForce);
			const std::optional<PhysicsJointReport> first = physics.GetJointInfo(Test::GetEntityId(runtime, "/First"));
			const std::optional<PhysicsJointReport> second = physics.GetJointInfo(Test::GetEntityId(runtime, "/Second"));
			REQUIRE(first.has_value());
			REQUIRE(second.has_value());
			CHECK(IsNear(playedMesh.Point, first->Point));
			CHECK(IsNear(playedMesh.ConnectedPoint, second->Point));
			CHECK(shapeOf(play, runtime, "/Bucket").State == JointDebugState::Broken);
			CHECK(shapeOf(play, runtime, "/Loose").State == JointDebugState::Refused);
			// A swing-twist joint in force draws its twist axis and no normal.
			const JointDebugShape playedShoulder = shapeOf(play, runtime, "/Shoulder");
			CHECK(playedShoulder.State == JointDebugState::InForce);
			CHECK(glm::length(playedShoulder.Axis) == doctest::Approx(1.0f).epsilon(1.0e-4));
			CHECK(playedShoulder.Normal == glm::vec3(0.0f));
			// The bead's path rides its rail, fallen with it: its first point stays 0.5 m below the rail's origin.
			const JointDebugShape playedBead = shapeOf(play, runtime, "/Bead");
			REQUIRE(playedBead.Path.size() == JointDebugPathSegments + 1);
			const glm::vec3 rail = Test::GetWorldPosition(**session, "/Rail");
			CHECK(rail.y < 2.0f);
			CHECK(IsNear(playedBead.Path.front(), rail + glm::vec3(0.0f, -0.5f, 0.0f), 1.0e-2f));

			// A coupling whose named hinge is broken waits out of force without a diagnostic: drawn broken, not refused (the W69.3
			// review's finding 4).
			{
				(*session)->GetScene().FindEntityByPath("/First").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
				{
					hinge.Broken = true;
				});
				Test::RunTicks(**session, 1);
				const std::vector<JointDebugShape> waiting = BuildJointDebugDraw(runtime, PhysicsLayerTable(), &physics);
				CHECK(shapeOf(waiting, runtime, "/First").State == JointDebugState::Broken);
				CHECK(shapeOf(waiting, runtime, "/Mesh").State == JointDebugState::Broken);
				(*session)->GetScene().FindEntityByPath("/First").Patch<HingeJointComponent>([](HingeJointComponent& hinge)
				{
					hinge.Broken = false;
				});
				Test::RunTicks(**session, 1);
			}
			// At a view's alpha between two steps, the coupling's points ride its joints' bodies' drawn poses (as the hinges' own
			// records do), and the bead's path its rail's, half a step behind where the bodies are held.
			constexpr float ViewAlpha = 0.5f;
			(*session)->FixedStep();
			(*session)->FrameUpdate(FrameTime{ .DeltaTime = 1.0 / 120.0, .UnscaledDeltaTime = 1.0 / 120.0, .Alpha = ViewAlpha, .FrameIndex = 1 });
			const std::vector<JointDebugShape> atView = BuildJointDebugDraw(runtime, PhysicsLayerTable(), &physics, ViewAlpha);
			const JointDebugShape viewMesh = shapeOf(atView, runtime, "/Mesh");
			CHECK(IsNear(viewMesh.Point, shapeOf(atView, runtime, "/First").Point));
			CHECK(IsNear(viewMesh.ConnectedPoint, shapeOf(atView, runtime, "/Second").Point));
			const std::optional<PhysicsJointReport> held = physics.GetJointInfo(Test::GetEntityId(runtime, "/Mesh"));
			REQUIRE(held.has_value());
			CHECK(glm::length(viewMesh.Point - held->Point) > 1.0e-2f);
			const glm::vec3 railDrawn = glm::vec3(ComputeRenderedWorldMatrix(runtime.FindEntityByPath("/Rail"), ViewAlpha)[3]);
			CHECK(IsNear(shapeOf(atView, runtime, "/Bead").Path.front(), railDrawn + glm::vec3(0.0f, -0.5f, 0.0f), 1.0e-2f));
			CHECK(glm::length(railDrawn - Test::GetWorldPosition(**session, "/Rail")) > 1.0e-2f);
		}

		TEST_CASE("RenderAnnotations: the Colliders flag appends each joint's lines after the colliders")
		{
			// The W37.2 review's finding 2: the view's way into a frame (AppendRenderAnnotations, as the editor's collider view
			// and viewport.screenshot's colliders annotation call it).
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(1.0f, 2.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f), .Axis = glm::vec3(0.0f, 1.0f, 0.0f) });
			Entity camera = scene.CreateEntity("Camera");
			camera.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 2.0f, 10.0f);
			});
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			TransformSystem::Update(scene);
			Test::InMemoryAssetManager assets;

			DebugDrawList collidersOnly;
			AppendColliderDebugDraw(BuildColliderDebugDraw(scene, PhysicsLayerTable(), nullptr, &assets), collidersOnly);
			REQUIRE(collidersOnly.GetSize() > 0);
			for (const bool shown : { false, true })
			{
				CAPTURE(shown);
				RenderExtractionRequest request{ .Width = 64, .Height = 48 };
				request.Flags = shown ? RenderViewFlags::Colliders : RenderViewFlags::None;
				Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				REQUIRE(AppendRenderAnnotations(scene, assets, PhysicsLayerTable(), nullptr, *snapshot).has_value());
				// The hinge: three cross lines and its axis, after the colliders' commands, in the joint's colour.
				CHECK(snapshot->AnnotationDraw.GetSize() == (shown ? collidersOnly.GetSize() + 4 : 0));
				if (shown)
				{
					const auto commands = snapshot->AnnotationDraw.GetCommands();
					for (size_t index = collidersOnly.GetSize(); index < commands.size(); ++index)
					{
						CHECK(std::holds_alternative<DebugLine>(commands[index].Shape));
						CHECK(commands[index].Color == GetJointDebugColor(JointDebugState::InForce));
						CHECK(commands[index].Depth == DebugDepthMode::OnTop);
					}
				}
			}
		}

		// The landing of phase 14 (ADR 0091's ledger, "Contended files": M69's new joint shapes stay absolute floats in
		// JointDebugDraw.*, rebased once by M68 where they enter the snapshot): a PointJoint and a PathJoint 15 km out draw, in a
		// snapshot whose render origin is there, the lines they draw at home less the origin, each once, after the colliders.
		TEST_CASE("RenderAnnotations: M69's joints far from the world origin draw their lines in render space once")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity bob = Test::AddBoxBody(scene, "Bob", glm::vec3(15400.5f, 2.0f, 15100.25f), glm::vec3(0.25f), BodyType::Dynamic);
			bob.AddComponent<PointJointComponent>(PointJointComponent{ .Anchor = glm::vec3(0.0f, 0.5f, 0.0f) });
			Entity cart = Test::AddBoxBody(scene, "Cart", glm::vec3(15404.5f, 1.0f, 15098.25f), glm::vec3(0.5f), BodyType::Dynamic);
			cart.AddComponent<PathJointComponent>();
			TransformSystem::Update(scene);
			Test::InMemoryAssetManager assets;
			DebugDrawList collidersOnly;
			AppendColliderDebugDraw(BuildColliderDebugDraw(scene, PhysicsLayerTable(), nullptr, &assets), collidersOnly);
			REQUIRE(collidersOnly.GetSize() > 0);
			const auto makeView = [](const glm::dvec3& origin)
			{
				RenderSnapshot view;
				view.HasCamera = true;
				view.Origin = origin;
				view.Flags = RenderViewFlags::Colliders;
				return view;
			};
			const glm::dvec3 origin(15360.0, 0.0, 15104.0);
			RenderSnapshot home = makeView(glm::dvec3(0.0));
			REQUIRE(AppendRenderAnnotations(scene, assets, PhysicsLayerTable(), nullptr, home).has_value());
			RenderSnapshot far = makeView(origin);
			REQUIRE(AppendRenderAnnotations(scene, assets, PhysicsLayerTable(), nullptr, far).has_value());

			// The point joint's cross, then the path joint's marks and its path's segments, after the colliders.
			REQUIRE(home.AnnotationDraw.GetSize() > collidersOnly.GetSize() + 3);
			REQUIRE(far.AnnotationDraw.GetSize() == home.AnnotationDraw.GetSize());
			for (size_t index = collidersOnly.GetSize(); index < home.AnnotationDraw.GetSize(); ++index)
			{
				CAPTURE(index);
				const DebugDrawCommand& world = home.AnnotationDraw.GetCommands()[index];
				const DebugDrawCommand& relative = far.AnnotationDraw.GetCommands()[index];
				CHECK(relative.Color == world.Color);
				const DebugLine* worldLine = std::get_if<DebugLine>(&world.Shape);
				const DebugLine* relativeLine = std::get_if<DebugLine>(&relative.Shape);
				REQUIRE(worldLine != nullptr);
				REQUIRE(relativeLine != nullptr);
				CHECK(relativeLine->From == glm::vec3(glm::dvec3(worldLine->From) - origin));
				CHECK(relativeLine->To == glm::vec3(glm::dvec3(worldLine->To) - origin));
				CHECK(glm::length(relativeLine->From) < 100.0f);
			}
		}
	}

}
