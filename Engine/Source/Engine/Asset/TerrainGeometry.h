#pragma once

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>

// A terrain's surface in its entity's local space (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decisions 20
// and 21): the one rule that the terrain's rendering (its LOD chunks, Renderer/TerrainLod.h), its physics (the
// HeightField shape, Physics/PhysicsShape.h), its queries (Terrain:SampleHeight and SampleNormal), its bounds and the
// editor's brushes all follow, so what is drawn is what collides and what is queried. In Asset, beside HeightfieldData,
// because Renderer, Scene and EditorCore all include Asset and none includes the others' terrain code (§3).
//   - Placement: sample (x, z) of a heightfield of resolution N sits at the local point
//     (x * Size.x / (N - 1), height(x, z), z * Size.y / (N - 1)), with height(x, z) = sample / MaxHeightfieldSample *
//     HeightScale (HeightfieldData.h), so the terrain spans [0, Size.x] x [0, Size.y] from its entity's origin, rows along
//     +Z; the entity's transform then places it (its scale applies, its rotation too).
//   - Triangulation: each cell (x, z) to (x + 1, z + 1) is two triangles split along its diagonal from (x, z) to
//     (x + 1, z + 1), as Jolt's height field splits it (HeightFieldShape::GetSurfacePosition): with the fractions fx and fz of
//     a point in its cell, the triangle (x, z), (x, z + 1), (x + 1, z + 1) where fz >= fx, else (x, z), (x + 1, z + 1),
//     (x + 1, z). The surface between samples is that triangle's plane, never a bilinear patch, so a body resting on the
//     terrain rests at SampleTerrainHeight (the rest-height acceptance, decision 21).
//   - Holes (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B): a triangle is a hole when any of its three
//     samples is (HeightfieldData::Holes), Jolt's rule for both of a cell's triangles (HeightFieldShape drops a triangle
//     with a no-collision sample), so the smallest hole is the six triangles round one sample and a hole's edge steps along
//     the cells. A hole triangle has no surface: nothing is drawn or collides there, and the queries find nothing.
//
// Frozen by the M26 contract C26.1; stream T-A implements it. M54 adds the hole rule (TerrainHoles, IsTerrainTriangleHole,
// the queries' holes argument) and FindTerrainSurfaceCell, reviewed as a change to a frozen interface; M61 adds
// SampleValidatedTerrainSurface the same way (Docs/Decisions/0082-m61-weather.md, the W61.1 record).

namespace Engine {

	// M54: whether a query honours the heightfield's holes (Respect: nullopt over a hole triangle) or reads the surface the
	// samples describe as if no sample were a hole (Ignore: the brushes', so a stroke reaches a hole's ground to fill it).
	enum class TerrainHoles : uint8_t
	{
		Respect,
		Ignore,
	};

	// How a terrain lays its heightfield out (TerrainComponent's Size and HeightScale).
	struct TerrainExtent
	{
		glm::vec2 Size{ 64.0f };   // metres along local X and Z, each > 0
		float HeightScale = 16.0f; // metres at MaxHeightfieldSample, > 0
	};

	// The local position of sample (x, z) (each below the resolution, asserted). Pure; IEEE-exact operations only, so it is
	// identical in every configuration.
	[[nodiscard]] glm::vec3 GetTerrainSamplePosition(const HeightfieldData& heightfield, const TerrainExtent& extent, uint32_t x, uint32_t z);

	// M54: whether triangle `upper` of cell (x, z) is a hole (the file comment's rule): the upper triangle is (x, z),
	// (x, z + 1), (x + 1, z + 1), the one SampleTerrainHeight takes where fz >= fx, the other (x, z), (x + 1, z + 1),
	// (x + 1, z). x and z below the resolution less 1 (asserted). Pure; the rule that TriangulateHeightField, RaycastTerrain
	// and the drawing restate.
	[[nodiscard]] bool IsTerrainTriangleHole(const HeightfieldData& heightfield, uint32_t x, uint32_t z, bool upper);

	// M54: the cell (x, z) under the local point by SampleTerrainHeight's rule (a point on a cell's far edge in the last cell),
	// or nullopt where SampleTerrainHeight is. Pure; IEEE-exact operations only. Physics.GetSurface's and Terrain:SampleLayer's
	// cell (Asset/TerrainLayers.h).
	[[nodiscard]] std::optional<glm::uvec2> FindTerrainSurfaceCell(const HeightfieldData& heightfield, const TerrainExtent& extent, glm::vec2 localXZ,
		TerrainHoles holes = TerrainHoles::Respect);

	// The surface height at the local point (localX, localZ) by the triangulation of the file comment; nullopt outside
	// [0, Size.x] x [0, Size.y] (edges inclusive), for a heightfield that fails ValidateHeightfieldData, or, M54, over a hole
	// triangle unless `holes` is Ignore. Pure; IEEE-exact operations only.
	[[nodiscard]] std::optional<float> SampleTerrainHeight(const HeightfieldData& heightfield, const TerrainExtent& extent, glm::vec2 localXZ,
		TerrainHoles holes = TerrainHoles::Respect);

	// The unit normal (local space, +Y up) of the triangle under the local point, as SampleTerrainHeight finds it; nullopt
	// where SampleTerrainHeight is. On the diagonal both triangles are the point's: the (x, z + 1) one is used, as for the
	// height. Pure; IEEE-exact operations and sqrt only.
	[[nodiscard]] std::optional<glm::vec3> SampleTerrainNormal(const HeightfieldData& heightfield, const TerrainExtent& extent, glm::vec2 localXZ,
		TerrainHoles holes = TerrainHoles::Respect);

	// M61 (Docs/Decisions/0082-m61-weather.md decision 3B): the local surface under a point, height and unit normal.
	struct TerrainSurfaceSample
	{
		float Height = 0.0f;
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
	};

	// M61: SampleTerrainHeight and SampleTerrainNormal at once, bit for bit, for a heightfield the caller has checked with
	// ValidateHeightfieldData, which this does not repeat (its scan of the holes costs a sample of a holed field its whole
	// size): a ParticleWorld samples a terrain per particle per step. Nullopt where SampleTerrainHeight is, for a valid
	// heightfield. Pure; IEEE-exact operations and sqrt only.
	[[nodiscard]] std::optional<TerrainSurfaceSample> SampleValidatedTerrainSurface(const HeightfieldData& heightfield, const TerrainExtent& extent,
		glm::vec2 localXZ, TerrainHoles holes = TerrainHoles::Respect);

}
