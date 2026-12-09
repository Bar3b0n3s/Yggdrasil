#include "TestsPCH.h"
#include "Engine/Physics/PhysicsShape.h"

#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Jobs/MainThreadQueue.h"
#include "Engine/Physics/PhysicsWorld.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3E): an island's terrain and mesh collider shapes are built on
// jobs and used by bodies on the main thread, so PhysicsShape is created on any thread once the PhysicsEngine is
// initialized and released on the main thread. The name is the Roadmap's M65 acceptance, verbatim.

namespace Engine {

	namespace {

		// A 17 x 17 height field of 0.5 m cells, flat at y = 0.
		BodyShapeDescription MakeFlatField()
		{
			HeightFieldShapeGeometry field;
			field.SampleCount = 17;
			field.CellSize = glm::vec2(0.5f);
			field.Heights.assign(static_cast<size_t>(field.SampleCount) * field.SampleCount, 0.0f);
			BodyShapeDescription description;
			description.Colliders.push_back(ColliderShapeDescription{ .Geometry = std::move(field), .Position = glm::vec3(-4.0f, 0.0f, -4.0f) });
			return description;
		}

		// A 10 m square of two triangles at y = 0.
		BodyShapeDescription MakeFloorMesh()
		{
			const MeshShapeGeometry floor{ .Vertices = { glm::vec3(-5.0f, 0.0f, -5.0f), glm::vec3(5.0f, 0.0f, -5.0f), glm::vec3(5.0f, 0.0f, 5.0f),
											   glm::vec3(-5.0f, 0.0f, 5.0f) },
				.Indices = { 0, 2, 1, 0, 3, 2 } };
			BodyShapeDescription description;
			description.Colliders.push_back(ColliderShapeDescription{ .Geometry = floor });
			return description;
		}

		BodyShapeDescription MakeBall()
		{
			BodyShapeDescription description;
			description.Colliders.push_back(ColliderShapeDescription{ .Geometry = SphereShapeGeometry{ .Radius = 0.5f } });
			return description;
		}

	}

	TEST_SUITE("Physics")
	{
		TEST_CASE("PhysicsShape: a shape created on a job is used by a body on the main thread")
		{
			// Four workers build the floors and the balls of four worlds at once; the main thread places them, steps each world
			// and lets every shape go. Each ball rests on its floor as one made on the main thread does.
			MainThreadQueue queue;
			JobSystem jobs(4, queue);
			std::vector<JobHandle<Ref<const PhysicsShape>>> floors;
			std::vector<JobHandle<Ref<const PhysicsShape>>> balls;
			for (uint32_t index = 0; index < 4; ++index)
			{
				floors.push_back(jobs.Submit([index]() -> Result<Ref<const PhysicsShape>>
				{
					return PhysicsShape::Create(index % 2 == 0 ? MakeFlatField() : MakeFloorMesh());
				}));
				balls.push_back(jobs.Submit([]() -> Result<Ref<const PhysicsShape>>
				{
					return PhysicsShape::Create(MakeBall());
				}));
			}
			Result<Ref<const PhysicsShape>> mainFloor = PhysicsShape::Create(MakeFlatField());
			REQUIRE(mainFloor.has_value());

			for (uint32_t index = 0; index < 4; ++index)
			{
				CAPTURE(index);
				Result<Ref<const PhysicsShape>> floor = floors[index].Take();
				Result<Ref<const PhysicsShape>> ball = balls[index].Take();
				REQUIRE_MESSAGE(floor.has_value(), floor.error().ToString());
				REQUIRE_MESSAGE(ball.has_value(), ball.error().ToString());
				if (index % 2 == 0)
				{
					const Aabb made = (*floor)->GetLocalBounds();
					const Aabb expected = (*mainFloor)->GetLocalBounds();
					CHECK(made.Min == expected.Min);
					CHECK(made.Max == expected.Max);
				}
				Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
				REQUIRE(world.has_value());
				REQUIRE((*world)->CreateBody({ .Shape = *floor, .MotionType = PhysicsMotionType::Static }).has_value());
				Result<BodyHandle> body = (*world)->CreateBody({ .Shape = *ball, .Pose = { .Position = glm::vec3(0.5f, 2.0f, 0.5f) } });
				REQUIRE(body.has_value());
				for (int step = 0; step < 120; ++step)
					REQUIRE((*world)->Step(1.0f / 60.0f, 1).has_value());
				CHECK((*world)->GetPose(*body).Position.y == doctest::Approx(0.5f).epsilon(0.05));
				// The world goes first, then the last references to the shapes, here on the main thread.
				world->reset();
			}
		}
	}

}
