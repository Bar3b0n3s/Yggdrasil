#include "TestsPCH.h"

#include "Engine/Physics/CharacterController.h"
#include "Engine/Physics/PhysicsWorld.h"

#include "Support/DeathTest.h"

#include <array>
#include <vector>

// The world's queries (Architecture §9.5: raycasts, shape casts and overlaps through the NarrowPhaseQuery, filtered by
// layer mask; hits name the collider through the sub-shape user data, §9.2) and the bounds of bodies and colliders.

namespace Engine {

	namespace {

		Scope<PhysicsWorld> CreateQueryWorld()
		{
			const std::vector<std::string> layers = { "Default", "Track" };
			const std::vector<std::vector<std::string>> collisions = { { "Default", "Default" }, { "Default", "Track" } };
			Result<PhysicsLayerTable> table = PhysicsLayerTable::Create(layers, collisions);
			REQUIRE(table.has_value());
			Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({ .Layers = *table });
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		// A static compound of three 1 m boxes along +X at x = 0, 1, 2 (user data 10, 11, 12), on the Track layer.
		BodyHandle CreateTrack(PhysicsWorld& world)
		{
			BodyShapeDescription description;
			for (uint32_t index = 0; index < 3; ++index)
			{
				description.Colliders.push_back(ColliderShapeDescription{ .Geometry = BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) },
					.Position = glm::vec3(static_cast<float>(index), 0.0f, 0.0f),
					.UserData = 10 + index });
			}
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create(description);
			REQUIRE(shape.has_value());
			Result<BodyHandle> body = world.CreateBody({ .Shape = *shape, .MotionType = PhysicsMotionType::Static, .Layer = 1, .UserData = 42 });
			REQUIRE(body.has_value());
			return *body;
		}

		BodyHandle CreateSensor(PhysicsWorld& world, const glm::vec3& position)
		{
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .UserData = 5 } } });
			REQUIRE(shape.has_value());
			Result<BodyHandle> body = world.CreateBody(
				{ .Shape = *shape, .MotionType = PhysicsMotionType::Kinematic, .Pose = { .Position = position }, .IsSensor = true, .CollideKinematicVsNonDynamic = true });
			REQUIRE(body.has_value());
			return *body;
		}

		// A static box of `halfExtents` at `position` (user data `userData` for its collider), on layer 0.
		BodyHandle CreateBox(PhysicsWorld& world, const glm::vec3& position, const glm::vec3& halfExtents, uint32_t userData = 0,
			const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
		{
			Result<Ref<const PhysicsShape>> shape =
				PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = BoxShapeGeometry{ .HalfExtents = halfExtents }, .UserData = userData } } });
			REQUIRE(shape.has_value());
			Result<BodyHandle> body =
				world.CreateBody({ .Shape = *shape, .MotionType = PhysicsMotionType::Static, .Pose = { .Position = position, .Rotation = rotation } });
			REQUIRE(body.has_value());
			return *body;
		}

	}

	// A ray without a direction is a programmer error the world refuses before Jolt sees it (PhysicsSystem validates script
	// input first).
	ENGINE_DEATH_TEST("Physics/RaycastWithoutDirectionAsserts")
	{
		Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
		if (world.has_value())
			static_cast<void>((*world)->Raycast({ .Origin = glm::vec3(0.0f), .Direction = glm::vec3(0.0f), .MaxDistance = 1.0f }, {}));
	}

	TEST_SUITE("Physics")
	{
		TEST_CASE("PhysicsWorld: Raycast returns the closest hit and the collider's user data")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle track = CreateTrack(*world);
			const std::optional<PhysicsQueryHit> hit =
				world->Raycast({ .Origin = glm::vec3(1.0f, 5.0f, 0.0f), .Direction = glm::vec3(0.0f, -1.0f, 0.0f), .MaxDistance = 10.0f }, {});
			REQUIRE(hit.has_value());
			CHECK(hit->Body == track);
			CHECK(hit->Collider == 11);
			CHECK(hit->Distance == doctest::Approx(4.5f).epsilon(1.0e-4));
			CHECK(Test::ApproxEqual(hit->Point, glm::vec3(1.0f, 0.5f, 0.0f), 1.0e-4f));
			CHECK(Test::ApproxEqual(hit->Normal, glm::vec3(0.0f, 1.0f, 0.0f), 1.0e-4f));
			CHECK(world->GetUserData(hit->Body) == 42);
			// Too short a ray misses.
			CHECK_FALSE(world->Raycast({ .Origin = glm::vec3(1.0f, 5.0f, 0.0f), .Direction = glm::vec3(0.0f, -1.0f, 0.0f), .MaxDistance = 4.0f }, {})
					.has_value());
		}

		TEST_CASE("PhysicsWorld: hits on a compound that places one shared shape several times name each collider")
		{
			// The mesh shape cache's case (§9.2): the colliders share one leaf, so the collider comes from the compound's
			// sub-shape user data, never from the leaf's own.
			Scope<PhysicsWorld> world = CreateQueryWorld();
			Result<Ref<const PhysicsShape>> piece = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .UserData = 99 } } });
			REQUIRE(piece.has_value());
			BodyShapeDescription description;
			for (uint32_t index = 0; index < 3; ++index)
			{
				description.Colliders.push_back(ColliderShapeDescription{ .Geometry = SharedShapeGeometry{ *piece },
					.Position = glm::vec3(static_cast<float>(index), 0.0f, 0.0f),
					.UserData = 30 + index });
			}
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create(description);
			REQUIRE(shape.has_value());
			Result<BodyHandle> body = world->CreateBody({ .Shape = *shape, .MotionType = PhysicsMotionType::Static });
			REQUIRE(body.has_value());
			for (const uint32_t index : { 0u, 1u, 2u })
			{
				CAPTURE(index);
				const std::optional<PhysicsQueryHit> hit = world->Raycast(
					{ .Origin = glm::vec3(static_cast<float>(index), 5.0f, 0.0f), .Direction = glm::vec3(0.0f, -1.0f, 0.0f), .MaxDistance = 10.0f }, {});
				REQUIRE(hit.has_value());
				CHECK(hit->Body == *body);
				CHECK(hit->Collider == 30 + index);
			}
			const std::optional<Aabb> last = world->GetSubShapeBounds(*body, 32);
			REQUIRE(last.has_value());
			CHECK(last->GetCenter().x == doctest::Approx(2.0f).epsilon(1.0e-4));
		}

		TEST_CASE("PhysicsWorld: RaycastAll returns one hit per sub-shape along the ray")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			static_cast<void>(CreateTrack(*world));
			const std::vector<PhysicsQueryHit> hits =
				world->RaycastAll({ .Origin = glm::vec3(-5.0f, 0.0f, 0.0f), .Direction = glm::vec3(1.0f, 0.0f, 0.0f), .MaxDistance = 20.0f }, {});
			std::vector<uint32_t> colliders;
			for (const PhysicsQueryHit& hit : hits)
				colliders.push_back(hit.Collider);
			std::sort(colliders.begin(), colliders.end());
			CHECK(colliders == std::vector<uint32_t>{ 10, 11, 12 });
		}

		TEST_CASE("PhysicsWorld: ShapeCast finds where a swept sphere first touches")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			static_cast<void>(CreateTrack(*world));
			const std::optional<PhysicsQueryHit> hit = world->ShapeCast(SphereShapeGeometry{ .Radius = 0.25f }, { .Position = glm::vec3(0.0f, 3.0f, 0.0f) },
				glm::vec3(0.0f, -1.0f, 0.0f), 10.0f, {});
			REQUIRE(hit.has_value());
			CHECK(hit->Collider == 10);
			// The sphere's bottom reaches the top face at y = 0.5 after 3 - 0.25 - 0.5 = 2.25 m.
			CHECK(hit->Distance == doctest::Approx(2.25f).epsilon(1.0e-3));
		}

		TEST_CASE("PhysicsWorld: Overlap reports every overlapping sub-shape")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle track = CreateTrack(*world);
			const std::vector<PhysicsOverlap> overlaps =
				world->Overlap(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.6f, 0.2f, 0.2f) }, { .Position = glm::vec3(0.5f, 0.0f, 0.0f) }, {});
			std::vector<uint32_t> colliders;
			for (const PhysicsOverlap& overlap : overlaps)
			{
				CHECK(overlap.Body == track);
				colliders.push_back(overlap.Collider);
			}
			std::sort(colliders.begin(), colliders.end());
			CHECK(colliders == std::vector<uint32_t>{ 10, 11 });
		}

		TEST_CASE("PhysicsWorld: queries honour the layer mask, sensors and the ignored body")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle track = CreateTrack(*world);
			const BodyHandle sensor = CreateSensor(*world, glm::vec3(0.0f, 3.0f, 0.0f));
			const PhysicsRay down{ .Origin = glm::vec3(0.0f, 10.0f, 0.0f), .Direction = glm::vec3(0.0f, -1.0f, 0.0f), .MaxDistance = 20.0f };
			// Sensors are hit by default (§9.5): the sensor above the track comes first.
			CHECK(world->Raycast(down, {}).value_or(PhysicsQueryHit{}).Body == sensor);
			CHECK(world->Raycast(down, { .IncludeSensors = false }).value_or(PhysicsQueryHit{}).Body == track);
			CHECK(world->Raycast(down, { .IgnoreBody = sensor }).value_or(PhysicsQueryHit{}).Body == track);
			// The track is on layer 1, the sensor on layer 0.
			CHECK(world->Raycast(down, { .Layers = 0b10u }).value_or(PhysicsQueryHit{}).Body == track);
			CHECK_FALSE(world->Raycast(down, { .Layers = 0b100u }).has_value());
		}

		TEST_CASE("PhysicsWorld: body and sub-shape bounds are world AABBs")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle track = CreateTrack(*world);
			const std::optional<Aabb> body = world->GetBodyBounds(track);
			REQUIRE(body.has_value());
			CHECK(Test::ApproxEqual(body->Min, glm::vec3(-0.5f), 1.0e-4f));
			CHECK(Test::ApproxEqual(body->Max, glm::vec3(2.5f, 0.5f, 0.5f), 1.0e-4f));
			const std::optional<Aabb> middle = world->GetSubShapeBounds(track, 11);
			REQUIRE(middle.has_value());
			CHECK(Test::ApproxEqual(middle->Min, glm::vec3(0.5f, -0.5f, -0.5f), 1.0e-4f));
			CHECK(Test::ApproxEqual(middle->Max, glm::vec3(1.5f, 0.5f, 0.5f), 1.0e-4f));
			CHECK_FALSE(world->GetSubShapeBounds(track, 99).has_value());
			CHECK_FALSE(world->GetBodyBounds(BodyHandle()).has_value());
		}

		TEST_CASE("PhysicsWorld: equally close hits are chosen by body handle")
		{
			// Two boxes whose top faces meet under the ray: both are hit at exactly the same distance, and the closest-hit
			// queries choose the body created first, whatever order Jolt found them in.
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle first = CreateBox(*world, glm::vec3(-0.5f, 0.0f, 0.0f), glm::vec3(0.5f), 1);
			const BodyHandle second = CreateBox(*world, glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.5f), 2);
			REQUIRE(first < second);
			const PhysicsRay down{ .Origin = glm::vec3(0.0f, 5.0f, 0.0f), .Direction = glm::vec3(0.0f, -1.0f, 0.0f), .MaxDistance = 10.0f };
			const std::vector<PhysicsQueryHit> hits = world->RaycastAll(down, {});
			REQUIRE(hits.size() == 2);
			CHECK(hits[0].Distance == hits[1].Distance);
			CHECK(world->Raycast(down, {}).value_or(PhysicsQueryHit{}).Body == first);
			const std::optional<PhysicsQueryHit> cast =
				world->ShapeCast(SphereShapeGeometry{ .Radius = 0.25f }, { .Position = down.Origin }, down.Direction, down.MaxDistance, {});
			REQUIRE(cast.has_value());
			CHECK(cast->Body == first);
			CHECK(cast->Collider == 1);
		}

		TEST_CASE("PhysicsWorld: a ray that starts inside a shape hits it at distance 0, facing the ray")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle box = CreateBox(*world, glm::vec3(0.0f), glm::vec3(1.0f), 7);
			const std::optional<PhysicsQueryHit> hit =
				world->Raycast({ .Origin = glm::vec3(0.0f), .Direction = glm::vec3(1.0f, 0.0f, 0.0f), .MaxDistance = 5.0f }, {});
			REQUIRE(hit.has_value());
			CHECK(hit->Body == box);
			CHECK(hit->Collider == 7);
			CHECK(hit->Distance == 0.0f);
			CHECK(Test::ApproxEqual(hit->Point, glm::vec3(0.0f), 1.0e-6f));
			CHECK(Test::ApproxEqual(hit->Normal, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0e-6f));
			// From outside, the normal is the face's.
			const std::optional<PhysicsQueryHit> outside =
				world->Raycast({ .Origin = glm::vec3(-5.0f, 0.25f, 0.0f), .Direction = glm::vec3(1.0f, 0.0f, 0.0f), .MaxDistance = 10.0f }, {});
			REQUIRE(outside.has_value());
			CHECK(outside->Distance == doctest::Approx(4.0f).epsilon(1.0e-4));
			CHECK(Test::ApproxEqual(outside->Normal, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0e-4f));
		}

		TEST_CASE("PhysicsWorld: shape casts of each primitive report the first touch, and an initial overlap at distance 0")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			static_cast<void>(CreateTrack(*world));
			const glm::vec3 down(0.0f, -1.0f, 0.0f);
			// A 0.2 m box (half extents 0.1) and a capsule of half height 0.3 and radius 0.1 (standing, 0.8 m tall) above the
			// track's top face at y = 0.5.
			const std::optional<PhysicsQueryHit> box =
				world->ShapeCast(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f) }, { .Position = glm::vec3(2.0f, 3.0f, 0.0f) }, down, 10.0f, {});
			REQUIRE(box.has_value());
			CHECK(box->Collider == 12);
			CHECK(box->Distance == doctest::Approx(2.4f).epsilon(1.0e-3));
			CHECK(Test::ApproxEqual(box->Normal, glm::vec3(0.0f, 1.0f, 0.0f), 1.0e-3f));
			CHECK(box->Point.y == doctest::Approx(0.5f).epsilon(1.0e-3));
			const std::optional<PhysicsQueryHit> capsule = world->ShapeCast(CapsuleShapeGeometry{ .HalfHeight = 0.3f, .Radius = 0.1f },
				{ .Position = glm::vec3(1.0f, 3.0f, 0.0f) }, down, 10.0f, {});
			REQUIRE(capsule.has_value());
			CHECK(capsule->Collider == 11);
			CHECK(capsule->Distance == doctest::Approx(2.1f).epsilon(1.0e-3));
			// Lying along X (rotated 90 degrees about Z), the same capsule touches 0.3 m later.
			const glm::quat lying(0.70710678f, 0.0f, 0.0f, 0.70710678f);
			const std::optional<PhysicsQueryHit> rotated = world->ShapeCast(CapsuleShapeGeometry{ .HalfHeight = 0.3f, .Radius = 0.1f },
				{ .Position = glm::vec3(1.0f, 3.0f, 0.0f), .Rotation = lying }, down, 10.0f, {});
			REQUIRE(rotated.has_value());
			CHECK(rotated->Distance == doctest::Approx(2.4f).epsilon(1.0e-3));
			// Starting inside the track: distance 0.
			const std::optional<PhysicsQueryHit> inside =
				world->ShapeCast(SphereShapeGeometry{ .Radius = 0.2f }, { .Position = glm::vec3(0.0f) }, down, 1.0f, {});
			REQUIRE(inside.has_value());
			CHECK(inside->Distance == 0.0f);
			// Too short a cast misses.
			CHECK_FALSE(world->ShapeCast(SphereShapeGeometry{ .Radius = 0.25f }, { .Position = glm::vec3(0.0f, 3.0f, 0.0f) }, down, 2.0f, {}).has_value());
		}

		TEST_CASE("PhysicsWorld: shape casts and overlaps honour the layer mask, sensors and the ignored body")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle track = CreateTrack(*world);
			const BodyHandle sensor = CreateSensor(*world, glm::vec3(0.0f, 3.0f, 0.0f));
			const glm::vec3 down(0.0f, -1.0f, 0.0f);
			const auto castBody = [&world, &down](const PhysicsQueryFilter& filter)
			{
				return world->ShapeCast(SphereShapeGeometry{ .Radius = 0.25f }, { .Position = glm::vec3(0.0f, 10.0f, 0.0f) }, down, 20.0f, filter)
					.value_or(PhysicsQueryHit{})
					.Body;
			};
			CHECK(castBody({}) == sensor);
			CHECK(castBody({ .IncludeSensors = false }) == track);
			CHECK(castBody({ .IgnoreBody = sensor }) == track);
			CHECK(castBody({ .Layers = 0b10u }) == track);
			CHECK_FALSE(castBody({ .Layers = 0b100u }).IsValid());

			// A sphere around both the sensor (a unit box at y = 3) and the top of the first two track pieces: the bodies it
			// overlaps, each once.
			const auto overlapBodies = [&world](const PhysicsQueryFilter& filter)
			{
				std::vector<BodyHandle> bodies;
				for (const PhysicsOverlap& overlap : world->Overlap(SphereShapeGeometry{ .Radius = 2.0f }, { .Position = glm::vec3(0.0f, 2.0f, 0.0f) }, filter))
					bodies.push_back(overlap.Body);
				std::sort(bodies.begin(), bodies.end());
				bodies.erase(std::unique(bodies.begin(), bodies.end()), bodies.end());
				return bodies;
			};
			std::vector<BodyHandle> both = { track, sensor };
			std::sort(both.begin(), both.end());
			CHECK(overlapBodies({}) == both);
			CHECK(overlapBodies({ .IncludeSensors = false }) == std::vector<BodyHandle>{ track });
			CHECK(overlapBodies({ .IgnoreBody = track }) == std::vector<BodyHandle>{ sensor });
			CHECK(overlapBodies({ .Layers = 0b01u }) == std::vector<BodyHandle>{ sensor });
			CHECK(overlapBodies({ .Layers = 0u }).empty());
		}

		TEST_CASE("PhysicsWorld: Overlap reports each collider once and capsules overlap by their own shape")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle track = CreateTrack(*world);
			// A capsule standing on the middle piece's top face: it overlaps only that piece.
			const std::vector<PhysicsOverlap> standing =
				world->Overlap(CapsuleShapeGeometry{ .HalfHeight = 0.5f, .Radius = 0.2f }, { .Position = glm::vec3(1.0f, 1.1f, 0.0f) }, {});
			REQUIRE(standing.size() == 1);
			CHECK(standing[0].Body == track);
			CHECK(standing[0].Collider == 11);
			// Lying along X over all three pieces, it overlaps each once.
			const glm::quat lying(0.70710678f, 0.0f, 0.0f, 0.70710678f);
			const std::vector<PhysicsOverlap> lyingOverlaps = world->Overlap(CapsuleShapeGeometry{ .HalfHeight = 1.2f, .Radius = 0.2f },
				{ .Position = glm::vec3(1.0f, 0.6f, 0.0f), .Rotation = lying }, {});
			std::vector<uint32_t> colliders;
			for (const PhysicsOverlap& overlap : lyingOverlaps)
				colliders.push_back(overlap.Collider);
			std::sort(colliders.begin(), colliders.end());
			CHECK(colliders == std::vector<uint32_t>{ 10, 11, 12 });
			// Nothing above the track.
			CHECK(world->Overlap(SphereShapeGeometry{ .Radius = 0.25f }, { .Position = glm::vec3(1.0f, 2.0f, 0.0f) }, {}).empty());
		}

		TEST_CASE("PhysicsWorld: bounds follow the body's pose and end with the body")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			// A one-collider body rotated 90 degrees about Y: its 2 x 1 x 1 box spans 1 x 1 x 2 in the world.
			const glm::quat quarter(0.70710678f, 0.0f, 0.70710678f, 0.0f);
			const BodyHandle box = CreateBox(*world, glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.5f, 0.5f), 4, quarter);
			const std::optional<Aabb> bounds = world->GetBodyBounds(box);
			REQUIRE(bounds.has_value());
			CHECK(Test::ApproxEqual(bounds->Min, glm::vec3(2.5f, -0.5f, -1.0f), 1.0e-4f));
			CHECK(Test::ApproxEqual(bounds->Max, glm::vec3(3.5f, 0.5f, 1.0f), 1.0e-4f));
			// Its only collider is the whole body.
			CHECK(world->GetSubShapeBounds(box, 4) == bounds);
			CHECK_FALSE(world->GetSubShapeBounds(box, 0).has_value());
			// A teleport moves them.
			world->SetPose(box, { .Position = glm::vec3(3.0f, 2.0f, 0.0f), .Rotation = quarter }, false);
			CHECK(world->GetBodyBounds(box).value_or(Aabb{}).GetCenter().y == doctest::Approx(2.0f).epsilon(1.0e-4));
			world->DestroyBody(box);
			CHECK_FALSE(world->GetBodyBounds(box).has_value());
			CHECK_FALSE(world->GetSubShapeBounds(box, 4).has_value());
		}

		TEST_CASE("PhysicsWorld: queries refuse invalid input before Jolt sees it")
		{
			ENGINE_CHECK_DEATH("Physics/RaycastWithoutDirectionAsserts", "PhysicsWorld::Raycast: the ray needs");
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3F): sound through walls. Along one line,
		// an ignored box, a box wall, a box on the Track layer, a single-sided quad of triangles facing the start, a closed box
		// of outward triangles, a sensor and a character's capsule.
		TEST_CASE("PhysicsWorld: an occlusion cast counts each collider's front-face crossings each way and skips sensors, characters and the ignored bodies")
		{
			Scope<PhysicsWorld> world = CreateQueryWorld();
			const BodyHandle ignored = CreateBox(*world, glm::vec3(-3.0f, 0.0f, 0.0f), glm::vec3(0.1f, 2.0f, 2.0f), 1);
			const BodyHandle wall = CreateBox(*world, glm::vec3(-2.0f, 0.0f, 0.0f), glm::vec3(0.1f, 2.0f, 2.0f), 2);
			Result<Ref<const PhysicsShape>> trackShape = PhysicsShape::Create(
				{ .Colliders = { ColliderShapeDescription{ .Geometry = BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f, 2.0f, 2.0f) }, .UserData = 3 } } });
			REQUIRE(trackShape.has_value());
			Result<BodyHandle> track = world->CreateBody(
				{ .Shape = *trackShape, .MotionType = PhysicsMotionType::Static, .Pose = { .Position = glm::vec3(-1.0f, 0.0f, 0.0f) }, .Layer = 1 });
			REQUIRE(track.has_value());

			// The quad's triangles wind so that their normal is -X: the cast from -X meets their front faces, the cast back
			// their back faces.
			const std::vector<glm::vec3> quad = { { 0.0f, -2.0f, -2.0f }, { 0.0f, -2.0f, 2.0f }, { 0.0f, 2.0f, -2.0f }, { 0.0f, 2.0f, 2.0f } };
			Result<Ref<const PhysicsShape>> quadShape = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{
																				   .Geometry = MeshShapeGeometry{ .Vertices = quad, .Indices = { 0, 1, 2, 2, 1, 3 } }, .UserData = 4 } } });
			REQUIRE(quadShape.has_value());
			Result<BodyHandle> single = world->CreateBody({ .Shape = *quadShape, .MotionType = PhysicsMotionType::Static });
			REQUIRE(single.has_value());

			// A closed box of 12 triangles, each wound outward.
			std::vector<glm::vec3> corners;
			for (int index = 0; index < 8; ++index)
				corners.emplace_back(index & 1 ? 0.5f : -0.5f, index & 2 ? 2.0f : -2.0f, index & 4 ? 2.0f : -2.0f);
			std::vector<uint32_t> indices;
			const std::array<std::array<uint32_t, 4>, 6> faces = { { { 0, 2, 6, 4 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 1, 3, 2 }, { 4, 5, 7, 6 } } };
			for (const std::array<uint32_t, 4>& face : faces)
			{
				const glm::vec3 centre = (corners[face[0]] + corners[face[1]] + corners[face[2]] + corners[face[3]]) * 0.25f;
				for (const std::array<uint32_t, 3>& triangle : { std::array<uint32_t, 3>{ face[0], face[1], face[2] }, std::array<uint32_t, 3>{ face[0], face[2], face[3] } })
				{
					const glm::vec3 normal = glm::cross(corners[triangle[1]] - corners[triangle[0]], corners[triangle[2]] - corners[triangle[0]]);
					const bool outward = glm::dot(normal, centre) > 0.0f;
					indices.insert(indices.end(), { triangle[0], outward ? triangle[1] : triangle[2], outward ? triangle[2] : triangle[1] });
				}
			}
			Result<Ref<const PhysicsShape>> closedShape = PhysicsShape::Create(
				{ .Colliders = { ColliderShapeDescription{ .Geometry = MeshShapeGeometry{ .Vertices = corners, .Indices = indices }, .UserData = 5 } } });
			REQUIRE(closedShape.has_value());
			Result<BodyHandle> closed =
				world->CreateBody({ .Shape = *closedShape, .MotionType = PhysicsMotionType::Static, .Pose = { .Position = glm::vec3(2.0f, 0.0f, 0.0f) } });
			REQUIRE(closed.has_value());

			static_cast<void>(CreateSensor(*world, glm::vec3(3.0f, 0.9f, 0.1f)));
			Result<Scope<CharacterController>> character = CharacterController::Create(*world, { .Pose = { .Position = glm::vec3(4.0f, 0.0f, 0.1f) } });
			REQUIRE(character.has_value());

			const glm::vec3 from(-5.0f, 0.9f, 0.1f);
			const glm::vec3 to(5.0f, 0.9f, 0.1f);
			const std::vector<PhysicsOcclusionCrossing> crossings = world->CastOcclusion(from, to, { .IgnoreBodies = { ignored, BodyHandle() } });
			const std::vector<PhysicsOcclusionCrossing> expected = {
				{ .Body = wall, .Collider = 2, .LayerIndex = 0, .Forward = 1, .Backward = 1 },
				{ .Body = *track, .Collider = 3, .LayerIndex = 1, .Forward = 1, .Backward = 1 },
				{ .Body = *single, .Collider = 4, .LayerIndex = 0, .Forward = 1, .Backward = 0 },
				{ .Body = *closed, .Collider = 5, .LayerIndex = 0, .Forward = 1, .Backward = 1 },
			};
			CHECK(crossings == expected);
			// The W72.2 review's finding 3: through the quad's and the closed box's centres, across the edges their triangles
			// share, each is still one crossing.
			const std::vector<PhysicsOcclusionCrossing> centred =
				world->CastOcclusion(glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(5.0f, 0.0f, 0.0f), { .IgnoreBodies = { ignored, BodyHandle() } });
			CHECK(centred == expected);

			// The layer mask leaves the Track box out; without an ignored body the first box counts; the reversed cast swaps
			// the counts; equal points cast nothing.
			const std::vector<PhysicsOcclusionCrossing> defaultOnly = world->CastOcclusion(from, to, { .Layers = 1u, .IgnoreBodies = { ignored, wall } });
			REQUIRE(defaultOnly.size() == 2);
			CHECK(defaultOnly[0].Body == *single);
			CHECK(defaultOnly[1].Body == *closed);
			const std::vector<PhysicsOcclusionCrossing> all = world->CastOcclusion(from, to, {});
			REQUIRE(all.size() == 5);
			CHECK(all[0].Body == ignored);
			const std::vector<PhysicsOcclusionCrossing> reversed = world->CastOcclusion(to, from, { .IgnoreBodies = { BodyHandle(), ignored } });
			REQUIRE(reversed.size() == 4);
			CHECK(reversed[2].Body == *single);
			CHECK(reversed[2].Forward == 0);
			CHECK(reversed[2].Backward == 1);
			CHECK(world->CastOcclusion(from, from, {}).empty());
		}
	}

}
