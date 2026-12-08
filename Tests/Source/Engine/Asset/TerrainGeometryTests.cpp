#include "TestsPCH.h"

#include "Engine/Asset/TerrainGeometry.h"

#include "Engine/Physics/PhysicsQueries.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsWorld.h"

#include <array>
#include <limits>
#include <optional>
#include <vector>

// A terrain's surface (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 21, stream T-A): the placement and the
// triangulation the drawing, the physics and the queries share.

namespace Engine {

	TEST_SUITE("Asset")
	{
		// Decision 21: the surface between samples is the plane of Jolt's triangle, split along the cell's diagonal from (x, z)
		// to (x + 1, z + 1), so the drawing, the physics and the queries agree.
		TEST_CASE("TerrainGeometry: the surface between samples is Jolt's triangle, split along the cell's diagonal")
		{
			// A 3 x 3 heightfield with one raised sample at (1, 1), over 2 x 2 metres, 65535 = 1 metre.
			HeightfieldData bump = MakeFlatHeightfield(3);
			bump.Heights[1 + 3 * 1] = MaxHeightfieldSample;
			const TerrainExtent extent{ .Size = glm::vec2(2.0f), .HeightScale = 1.0f };
			CHECK(GetTerrainSamplePosition(bump, extent, 1, 1) == glm::vec3(1.0f, 1.0f, 1.0f));
			CHECK(SampleTerrainHeight(bump, extent, glm::vec2(1.0f, 1.0f)) == 1.0f);
			// Cell (0, 0)'s diagonal runs from (0, 0) to (1, 1): along it the height rises linearly.
			CHECK(SampleTerrainHeight(bump, extent, glm::vec2(0.5f, 0.5f)) == 0.5f);
			// Off the diagonal, each point takes its triangle's plane: (0.75, 0.25) lies in the triangle (0, 0), (1, 1), (1, 0),
			// whose height there is fz = 0.25; (0.25, 0.75) in (0, 0), (0, 1), (1, 1), whose height is fx = 0.25.
			CHECK(SampleTerrainHeight(bump, extent, glm::vec2(0.75f, 0.25f)) == 0.25f);
			CHECK(SampleTerrainHeight(bump, extent, glm::vec2(0.25f, 0.75f)) == 0.25f);
			CHECK_FALSE(SampleTerrainHeight(bump, extent, glm::vec2(2.5f, 1.0f)).has_value());
			const std::optional<glm::vec3> normal = SampleTerrainNormal(MakeFlatHeightfield(3), extent, glm::vec2(1.0f, 0.5f));
			REQUIRE(normal.has_value());
			CHECK(*normal == glm::vec3(0.0f, 1.0f, 0.0f));
		}

		// Decision 21: the samples sit at their placement, the far edges are inside, and a point off the terrain or a heightfield
		// that breaks its format's rules has no surface.
		TEST_CASE("TerrainGeometry: samples sit at their placement, the edges are inside and the outside has no surface")
		{
			// A 5 x 5 heightfield whose sample (x, z) is x * 1000 + z * 7000, over 8 x 4 metres, 65535 = 13.107 metres.
			HeightfieldData slope = MakeFlatHeightfield(5);
			for (uint32_t z = 0; z < 5; ++z)
			{
				for (uint32_t x = 0; x < 5; ++x)
					slope.Heights[x + 5 * z] = static_cast<uint16_t>(x * 1000 + z * 7000);
			}
			const TerrainExtent extent{ .Size = glm::vec2(8.0f, 4.0f), .HeightScale = 13.107f };
			for (uint32_t z = 0; z < 5; ++z)
			{
				for (uint32_t x = 0; x < 5; ++x)
				{
					CAPTURE(x);
					CAPTURE(z);
					const glm::vec3 position = GetTerrainSamplePosition(slope, extent, x, z);
					CHECK(position.x == static_cast<float>(x) * 2.0f);
					CHECK(position.z == static_cast<float>(z));
					CHECK(position.y == static_cast<float>(slope.Heights[x + 5 * z]) / 65535.0f * 13.107f);
					// At a sample the surface is the sample's height (the placements here are exact in floats).
					CHECK(SampleTerrainHeight(slope, extent, glm::vec2(position.x, position.z)) == position.y);
				}
			}
			// The surface is one plane (the samples are linear in x and z), so every triangle's normal is the plane's.
			const glm::vec3 expected = glm::normalize(glm::vec3(-(1000.0f / 65535.0f * 13.107f) / 2.0f, 1.0f, -(7000.0f / 65535.0f * 13.107f) / 1.0f));
			for (const glm::vec2 point : { glm::vec2(0.5f, 0.25f), glm::vec2(0.25f, 0.75f), glm::vec2(7.0f, 3.9f), glm::vec2(8.0f, 4.0f) })
			{
				CAPTURE(point.x);
				CAPTURE(point.y);
				const std::optional<glm::vec3> normal = SampleTerrainNormal(slope, extent, point);
				REQUIRE(normal.has_value());
				CHECK(normal->x == doctest::Approx(expected.x).epsilon(1e-5));
				CHECK(normal->y == doctest::Approx(expected.y).epsilon(1e-5));
				CHECK(normal->z == doctest::Approx(expected.z).epsilon(1e-5));
			}
			// The far corner is inside; just past any edge, a NaN coordinate and a broken heightfield or extent are not.
			CHECK(SampleTerrainHeight(slope, extent, glm::vec2(8.0f, 4.0f)) == GetTerrainSamplePosition(slope, extent, 4, 4).y);
			for (const glm::vec2 point : { glm::vec2(-0.001f, 1.0f), glm::vec2(8.001f, 1.0f), glm::vec2(1.0f, -0.001f), glm::vec2(1.0f, 4.001f),
					 glm::vec2(std::numeric_limits<float>::quiet_NaN(), 1.0f) })
			{
				CHECK_FALSE(SampleTerrainHeight(slope, extent, point).has_value());
				CHECK_FALSE(SampleTerrainNormal(slope, extent, point).has_value());
			}
			HeightfieldData broken = slope;
			broken.Heights.pop_back();
			CHECK_FALSE(SampleTerrainHeight(broken, extent, glm::vec2(1.0f)).has_value());
			CHECK_FALSE(SampleTerrainHeight(slope, TerrainExtent{ .Size = glm::vec2(0.0f, 4.0f), .HeightScale = 1.0f }, glm::vec2(0.0f)).has_value());
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B): a triangle is a hole when any of its three samples is,
		// in both of a cell's orientations, exactly where Jolt's height field (the hole samples its no-collision value) drops it:
		// a ray straight down through every triangle's centroid hits the field where and only where IsTerrainTriangleHole is
		// false. SampleTerrainHeight and SampleTerrainNormal are nullopt over a hole triangle, and read the samples' surface
		// there with TerrainHoles::Ignore; FindTerrainSurfaceCell names the cell where they have a surface.
		TEST_CASE("TerrainGeometry: a triangle with a hole sample has no surface, as Jolt drops it in both orientations")
		{
			const TerrainExtent extent{ .Size = glm::vec2(8.0f), .HeightScale = 4.0f };
			HeightfieldData field = MakeFlatHeightfield(9, 16384);
			field.Holes.assign(81, 0);
			// One lone sample, and a sample on the far edge.
			field.Holes[3 + 9 * 3] = 1;
			field.Holes[8 + 9 * 6] = 1;
			REQUIRE(ValidateHeightfieldData(field).has_value());

			// The six triangles round (3, 3): the upper and lower ones of cells (2, 2) and (3, 3) (the diagonal's samples), the upper
			// one of (3, 2) and the lower one of (2, 3).
			CHECK(IsTerrainTriangleHole(field, 2, 2, true));
			CHECK(IsTerrainTriangleHole(field, 2, 2, false));
			CHECK(IsTerrainTriangleHole(field, 3, 3, true));
			CHECK(IsTerrainTriangleHole(field, 3, 3, false));
			CHECK(IsTerrainTriangleHole(field, 3, 2, true));
			CHECK_FALSE(IsTerrainTriangleHole(field, 3, 2, false));
			CHECK(IsTerrainTriangleHole(field, 2, 3, false));
			CHECK_FALSE(IsTerrainTriangleHole(field, 2, 3, true));
			CHECK_FALSE(IsTerrainTriangleHole(MakeFlatHeightfield(9), 3, 3, true));

			// Jolt's verdict at every triangle's centroid.
			HeightFieldShapeGeometry geometry{ .SampleCount = 9, .CellSize = glm::vec2(1.0f), .Holes = field.Holes };
			for (uint32_t z = 0; z < 9; ++z)
			{
				for (uint32_t x = 0; x < 9; ++x)
					geometry.Heights.push_back(GetTerrainSamplePosition(field, extent, x, z).y);
			}
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = geometry } } });
			REQUIRE_MESSAGE(shape.has_value(), shape.error().ToString());
			Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			REQUIRE((*world)->CreateBody({ .Shape = *shape, .MotionType = PhysicsMotionType::Static }).has_value());
			uint32_t holes = 0;
			for (uint32_t z = 0; z < 8; ++z)
			{
				for (uint32_t x = 0; x < 8; ++x)
				{
					for (const bool upper : { true, false })
					{
						CAPTURE(x);
						CAPTURE(z);
						CAPTURE(upper);
						// The upper triangle (x, z), (x, z + 1), (x + 1, z + 1) has its centroid at (x + 1/3, z + 2/3).
						const glm::vec2 centroid(static_cast<float>(x) + (upper ? 1.0f : 2.0f) / 3.0f, static_cast<float>(z) + (upper ? 2.0f : 1.0f) / 3.0f);
						const bool hole = IsTerrainTriangleHole(field, x, z, upper);
						holes += hole ? 1U : 0U;
						const std::optional<PhysicsQueryHit> hit =
							(*world)->Raycast(PhysicsRay{ .Origin = glm::vec3(centroid.x, 10.0f, centroid.y), .Direction = glm::vec3(0.0f, -1.0f, 0.0f), .MaxDistance = 20.0f }, {});
						CHECK(hit.has_value() == !hole);
						CHECK(SampleTerrainHeight(field, extent, centroid).has_value() == !hole);
						CHECK(SampleTerrainNormal(field, extent, centroid).has_value() == !hole);
						CHECK(FindTerrainSurfaceCell(field, extent, centroid).has_value() == !hole);
						CHECK(SampleTerrainHeight(field, extent, centroid, TerrainHoles::Ignore) == GetTerrainSamplePosition(field, extent, 0, 0).y);
						const std::optional<glm::uvec2> cell = FindTerrainSurfaceCell(field, extent, centroid, TerrainHoles::Ignore);
						REQUIRE(cell.has_value());
						CHECK(*cell == glm::uvec2(x, z));
					}
				}
			}
			// The six round the lone sample, and the edge sample's three: both triangles of cell (7, 5), whose diagonal ends at it,
			// and the lower one of cell (7, 6).
			CHECK(holes == 6 + 3);
		}

		// M61 (Docs/Decisions/0082-m61-weather.md decision 3B): the ParticleWorld's per-particle sample is the two queries' at
		// once, bit for bit, holes included, without their per-call validation of the heightfield.
		TEST_CASE("TerrainGeometry: a validated surface sample is SampleTerrainHeight's and SampleTerrainNormal's, holes included")
		{
			const TerrainExtent extent{ .Size = glm::vec2(8.0f, 6.0f), .HeightScale = 4.0f };
			HeightfieldData field = MakeFlatHeightfield(9, 16384);
			for (uint32_t index = 0; index < 81; ++index)
				field.Heights[index] = static_cast<uint16_t>((index * 7919u) % 65536u);
			field.Holes.assign(81, 0);
			field.Holes[4 + 9 * 4] = 1;
			REQUIRE(ValidateHeightfieldData(field).has_value());
			uint32_t holes = 0;
			for (float z = -0.5f; z <= 6.5f; z += 0.37f)
			{
				for (float x = -0.5f; x <= 8.5f; x += 0.41f)
				{
					CAPTURE(x);
					CAPTURE(z);
					const glm::vec2 point(x, z);
					for (const TerrainHoles mode : { TerrainHoles::Respect, TerrainHoles::Ignore })
					{
						const std::optional<TerrainSurfaceSample> sample = SampleValidatedTerrainSurface(field, extent, point, mode);
						const std::optional<float> height = SampleTerrainHeight(field, extent, point, mode);
						const std::optional<glm::vec3> normal = SampleTerrainNormal(field, extent, point, mode);
						REQUIRE(sample.has_value() == height.has_value());
						REQUIRE(sample.has_value() == normal.has_value());
						if (!sample.has_value())
						{
							holes += mode == TerrainHoles::Respect && x >= 0.0f && x <= 8.0f && z >= 0.0f && z <= 6.0f ? 1 : 0;
							continue;
						}
						CHECK(sample->Height == *height);
						CHECK(sample->Normal == *normal);
					}
				}
			}
			CHECK(holes > 0);
		}
	}

}
