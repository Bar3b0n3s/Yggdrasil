#include "TestsPCH.h"
#include "Engine/Renderer/ShadowPass.h"

#include "Engine/Renderer/RenderPrepare.h"
#include "Engine/Renderer/TerrainLod.h"
#include "Engine/Renderer/TerrainPass.h"
#include "Shared/InstanceRecord.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>
#include <utility>
#include <vector>

// The terrains' shadow chunks per face (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3E): every chunk of a
// terrain that casts, in view or not, at its shadow level (MakeTerrainShadowChunks), culled per face and grouped into one
// instanced draw per terrain and chunk mesh (ShadowPass::PrepareTerrainFaces), with M29's signatures for the spot tiles and
// the point faces. CPU only: the drawing is TerrainPassTests.cpp's.

namespace Engine {

	namespace {

		// A 129-sample terrain of 128 m (4 x 4 chunks of 32 one-metre cells) whose near half (chunk rows 0 and 1) is at level 0
		// and far half at level 1, its heights in [0, 4] m.
		TerrainDraw MakeShadowTerrain(const glm::mat4& world, uint64_t signature, uint32_t shadowLodOffset = 0)
		{
			const TerrainLodLayout layout = ComputeTerrainLodLayout(129);
			std::vector<uint32_t> lods(static_cast<size_t>(layout.ChunksPerSide) * layout.ChunksPerSide, 0);
			for (size_t chunk = lods.size() / 2; chunk < lods.size(); ++chunk)
				lods[chunk] = 1;
			TerrainDraw terrain;
			terrain.ShadowChunks = MakeTerrainShadowChunks(layout, lods, shadowLodOffset, glm::vec2(1.0f), 4.0f, {});
			terrain.World = world;
			terrain.ShadowSignature = signature;
			return terrain;
		}

		// A directional map looking straight down at the square [-halfWidth, halfWidth] around (centre.x, centre.z), its depth
		// [0, 1] from 100 m above to 100 m below.
		glm::mat4 MakeTopDownProjection(const glm::vec3& centre, float halfWidth)
		{
			const glm::mat4 view = glm::lookAt(centre + glm::vec3(0.0f, 100.0f, 0.0f), centre, glm::vec3(0.0f, 0.0f, -1.0f));
			return glm::orthoRH_ZO(-halfWidth, halfWidth, -halfWidth, halfWidth, 0.0f, 200.0f) * view;
		}

		// The mesh of the chunk whose first sample is `origin`.
		TerrainChunkMeshKey FindChunkMesh(const TerrainDraw& terrain, const glm::uvec2& origin)
		{
			const auto found = std::ranges::find(terrain.ShadowChunks, origin, &TerrainShadowChunk::Origin);
			REQUIRE(found != terrain.ShadowChunks.end());
			return found->Mesh;
		}

		// The chunks a face draws: each draw's count summed, after checking each origin's chunk has the draw's mesh.
		uint32_t CountFaceChunks(const TerrainShadowSet& set, const TerrainShadowFace& face, std::span<const TerrainDraw> terrains)
		{
			uint32_t chunks = 0;
			std::set<std::pair<uint32_t, TerrainChunkMeshKey>> seen;
			for (uint32_t index = face.FirstDraw; index < face.FirstDraw + face.DrawCount; ++index)
			{
				const TerrainShadowDraw& draw = set.Draws[index];
				// One draw per terrain and mesh in a face.
				CHECK(seen.insert({ draw.Terrain, draw.Mesh }).second);
				CHECK(draw.Count > 0);
				for (uint32_t origin = draw.First; origin < draw.First + draw.Count; ++origin)
					CHECK(FindChunkMesh(terrains[draw.Terrain], set.Origins[origin]) == draw.Mesh);
				chunks += draw.Count;
			}
			return chunks;
		}

	}

	TEST_SUITE("Renderer")
	{
		// Decision 3E: MakeTerrainShadowChunks lists every chunk at its shadow level, stitched to its neighbours' (the
		// boundary row of the near half stitched to the coarser far half: three meshes), sorted by mesh; a cascade holding the
		// whole terrain draws every chunk as one draw per mesh, unhashed; a spot tile over one corner draws only the chunks its
		// frustum meets, hashed, its signature following the terrain's; a point light out of reach draws none; a second terrain
		// gets draws of its own.
		TEST_CASE("ShadowPass: each face draws a terrain's visible chunks as one instanced draw per chunk mesh")
		{
			const std::vector<TerrainDraw> terrains = { MakeShadowTerrain(glm::mat4(1.0f), 7),
				MakeShadowTerrain(glm::translate(glm::mat4(1.0f), glm::vec3(200.0f, 0.0f, 0.0f)), 9) };
			const TerrainDraw& terrain = terrains.front();
			REQUIRE(terrain.ShadowChunks.size() == 16);
			std::set<TerrainChunkMeshKey> meshes;
			for (const TerrainShadowChunk& chunk : terrain.ShadowChunks)
			{
				meshes.insert(chunk.Mesh);
				CHECK(chunk.Bounds.Min.y < 0.0f);
				CHECK(chunk.Bounds.Max.y > 4.0f);
			}
			CHECK(meshes.size() == 3);
			CHECK(std::ranges::is_sorted(terrain.ShadowChunks, {}, &TerrainShadowChunk::Mesh));
			// The offset adds to every level, at most MaxTerrainLod.
			for (const TerrainShadowChunk& chunk : MakeShadowTerrain(glm::mat4(1.0f), 7, 4).ShadowChunks)
				CHECK(chunk.Mesh.Lod == std::min(chunk.Origin.y < 64 ? 4U : 5U, MaxTerrainLod));

			ShadowCascadeSet cascades;
			cascades.Count = 1;
			cascades.Cascades[0].ViewProjection = MakeTopDownProjection(glm::vec3(64.0f, 0.0f, 64.0f), 70.0f);
			SpotShadowAtlas spots;
			spots.Tiles.push_back(SpotShadowTile{ .ViewProjection = glm::perspectiveRH_ZO(glm::radians(20.0f), 1.0f, 0.1f, 60.0f)
					* glm::lookAt(glm::vec3(10.0f, 40.0f, 10.0f), glm::vec3(10.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)),
				.FarClip = 60.0f });
			PointShadowSet points;
			PointShadowLight distant{ .Position = glm::vec3(64.0f, 50.0f, -100.0f), .FarClip = 5.0f };
			for (uint32_t face = 0; face < PointShadowFaceCount; ++face)
				distant.FaceViewProjections[face] = ComputePointShadowFaceViewProjection(distant.Position, face, distant.NearClip, distant.FarClip);
			points.Lights.push_back(distant);

			const TerrainShadowSet set = ShadowPass::PrepareTerrainFaces(terrains, &cascades, &spots, &points, true);
			// The cascade holds the first terrain whole and none of the second.
			CHECK(set.Cascades[0].DrawCount == 3);
			CHECK(CountFaceChunks(set, set.Cascades[0], terrains) == 16);
			CHECK(set.Cascades[0].Signature == 0);
			// The spot tile sees the corner chunk at (0, 0) only.
			CHECK(set.Spots[0].DrawCount == 1);
			CHECK(CountFaceChunks(set, set.Spots[0], terrains) == 1);
			CHECK(set.Spots[0].Signature != 0);
			CHECK(set.Origins[set.Draws[set.Spots[0].FirstDraw].First] == glm::uvec2(0, 0));
			// The point light reaches nothing.
			for (uint32_t face = 0; face < PointShadowFaceCount; ++face)
			{
				CHECK(set.Points[0][face].DrawCount == 0);
				CHECK(set.Points[0][face].Signature == 0);
			}
			// The same terrains hash alike; another heightfield version, world or size (the terrain's signature) does not.
			CHECK(ShadowPass::PrepareTerrainFaces(terrains, &cascades, &spots, &points, true).Spots[0].Signature == set.Spots[0].Signature);
			std::vector<TerrainDraw> changed = terrains;
			changed.front().ShadowSignature = 8;
			CHECK(ShadowPass::PrepareTerrainFaces(changed, &cascades, &spots, &points, true).Spots[0].Signature != set.Spots[0].Signature);

			// A cascade over the second terrain draws its chunks, the first's none.
			cascades.Cascades[0].ViewProjection = MakeTopDownProjection(glm::vec3(264.0f, 0.0f, 64.0f), 70.0f);
			const TerrainShadowSet second = ShadowPass::PrepareTerrainFaces(terrains, &cascades, nullptr, nullptr, true);
			REQUIRE(second.Cascades[0].DrawCount == 3);
			for (uint32_t index = 0; index < second.Cascades[0].DrawCount; ++index)
				CHECK(second.Draws[second.Cascades[0].FirstDraw + index].Terrain == 1);
			// No terrain with shadow chunks: nothing at all.
			const std::vector<TerrainDraw> none(2);
			const TerrainShadowSet empty = ShadowPass::PrepareTerrainFaces(none, &cascades, &spots, &points, true);
			CHECK(empty.Draws.empty());
			CHECK(empty.Origins.empty());
		}

		// Decision 3E: a terrain wholly behind the camera draws no chunk in its view, yet lists every chunk for its shadows, and a
		// cascade whose light reaches it draws them all.
		TEST_CASE("ShadowPass: a terrain's chunks out of the camera's view cast into a cascade that reaches them")
		{
			CameraData camera;
			camera.Position = glm::vec3(64.0f, 10.0f, 140.0f);
			camera.View = glm::lookAt(camera.Position, camera.Position + glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 1.0f, 0.1f, 1000.0f, 64, 64);
			camera.ViewportWidth = 64;
			camera.ViewportHeight = 64;
			const TerrainLodLayout layout = ComputeTerrainLodLayout(129);
			const std::vector<uint32_t> lods = SelectTerrainLods(layout, { .Size = glm::vec2(128.0f), .HeightScale = 4.0f }, camera.Position, 1.0f);
			const std::vector<TerrainDraw> terrains = { TerrainDraw{
				.ShadowChunks = MakeTerrainShadowChunks(layout, lods, 1, glm::vec2(1.0f), 4.0f, {}), .World = glm::mat4(1.0f), .ShadowSignature = 3 } };
			REQUIRE(terrains.front().ShadowChunks.size() == 16);
			for (const TerrainShadowChunk& chunk : terrains.front().ShadowChunks)
				CHECK(IsOutsideView(chunk.Bounds, glm::mat4(1.0f), camera));
			ShadowCascadeSet cascades;
			cascades.Count = 1;
			cascades.Cascades[0].ViewProjection = MakeTopDownProjection(glm::vec3(64.0f, 0.0f, 100.0f), 80.0f);
			const TerrainShadowSet set = ShadowPass::PrepareTerrainFaces(terrains, &cascades, nullptr, nullptr, false);
			CHECK(CountFaceChunks(set, set.Cascades[0], terrains) == 16);
		}

		// M61 (Docs/Decisions/0082-m61-weather.md decision 3D): the precipitation occlusion face. Of two terrains, the second
		// without CastShadows, a cascade over both draws the first's chunks alone and the occlusion face every chunk of both,
		// hashed (M29's cache holds the map): the same terrains hash alike, a changed terrain does not. A static wind caster's
		// occlusion face draws it and hashes alike under two winds (it is drawn unswayed), where a spot tile's signature follows
		// the wind; the dynamic casters' calm signature and the map's reuse are "Precipitation: a still scene keeps the
		// occlusion map, and a moved caster redraws it".
		TEST_CASE("ShadowPass: the occlusion face draws the casters unswayed and every terrain, and keeps its map while its signature holds")
		{
			std::vector<TerrainDraw> terrains = { MakeShadowTerrain(glm::mat4(1.0f), 7),
				MakeShadowTerrain(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 130.0f)), 9) };
			terrains[1].CastShadows = false;
			ShadowCascadeSet cascades;
			cascades.Count = 1;
			cascades.Cascades[0].ViewProjection = MakeTopDownProjection(glm::vec3(64.0f, 0.0f, 128.0f), 140.0f);
			const glm::mat4 occlusion = MakeTopDownProjection(glm::vec3(64.0f, 0.0f, 128.0f), 140.0f);
			const TerrainShadowSet set = ShadowPass::PrepareTerrainFaces(terrains, &cascades, nullptr, nullptr, true, &occlusion);
			CHECK(CountFaceChunks(set, set.Cascades[0], terrains) == 16);
			for (uint32_t index = set.Cascades[0].FirstDraw; index < set.Cascades[0].FirstDraw + set.Cascades[0].DrawCount; ++index)
				CHECK(set.Draws[index].Terrain == 0);
			CHECK(CountFaceChunks(set, set.Precipitation, terrains) == 32);
			CHECK(set.Precipitation.Signature != 0);
			CHECK(ShadowPass::PrepareTerrainFaces(terrains, &cascades, nullptr, nullptr, true, &occlusion).Precipitation.Signature == set.Precipitation.Signature);
			std::vector<TerrainDraw> changed = terrains;
			changed[1].ShadowSignature = 10;
			CHECK(ShadowPass::PrepareTerrainFaces(changed, &cascades, nullptr, nullptr, true, &occlusion).Precipitation.Signature != set.Precipitation.Signature);
			// Without the face, nothing of it.
			const TerrainShadowSet without = ShadowPass::PrepareTerrainFaces(terrains, &cascades, nullptr, nullptr, true);
			CHECK(without.Precipitation.DrawCount == 0);
			CHECK(without.Precipitation.Signature == 0);

			// One static wind caster, a unit box at (10, 1, 10), in one cell.
			const Aabb bounds{ .Min = glm::vec3(-0.5f), .Max = glm::vec3(0.5f) };
			const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 1.0f, 10.0f));
			const std::array<StaticShadowCaster, 1> casters = { StaticShadowCaster{
				.Key = 0, .Item = 0, .Bounds = bounds, .World = world, .Box = ComputeShadowCasterBox(bounds, world), .Signature = 5, .Wind = true } };
			const std::array<uint32_t, 1> keys = { 0 };
			const std::array<StaticShadowCell, 1> cells = { StaticShadowCell{
				.Box = { .Min = glm::vec3(9.5f, 0.5f, 9.5f), .Max = glm::vec3(10.5f, 1.5f, 10.5f) }, .FirstRecord = 0, .Casters = casters, .Keys = keys } };
			SpotShadowAtlas spots;
			spots.Tiles.push_back(SpotShadowTile{ .ViewProjection = glm::perspectiveRH_ZO(glm::radians(40.0f), 1.0f, 0.1f, 60.0f)
					* glm::lookAt(glm::vec3(10.0f, 20.0f, 10.0f), glm::vec3(10.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)),
				.FarClip = 60.0f });
			const WindFrame calm{};
			const WindFrame gusty{ .Strength = 4.0f, .GustStrength = 2.0f, .InverseGustWavelength = 0.1f, .GustPhase = 0.3f };
			const auto prepare = [&cells, &spots, &occlusion](const WindFrame& wind)
			{
				StaticShadowBuckets buckets;
				std::vector<InstanceIndex> indices;
				return ShadowPass::PrepareStaticFaces(cells, 1, nullptr, &spots, nullptr, true, buckets, indices, { .Wind = &wind }, &occlusion);
			};
			const StaticShadowSet still = prepare(calm);
			const StaticShadowSet swaying = prepare(gusty);
			REQUIRE(still.Precipitation.DrawCount == 1);
			CHECK(still.Draws[still.Precipitation.FirstDraw].Count == 1);
			CHECK(still.Precipitation.Signature != 0);
			CHECK(swaying.Precipitation.Signature == still.Precipitation.Signature);
			REQUIRE(still.Spots[0].DrawCount == 1);
			CHECK(swaying.Spots[0].Signature != still.Spots[0].Signature);
		}

		// M64 (Docs/Decisions/0086-m64-volumetric-light.md correction 6 and decision 3G; S05's finding): no shadow chunk is finer
		// than the view's. A 257-sample terrain of 1.2 m cells (8 x 8 chunks), seen from low over one corner, takes levels from
		// 0 near the camera to the coarsest far away; MakeTerrainShadowChunks with those levels gives every chunk once, at its
		// view level plus the terrain's ShadowLodOffset (0 by default, 1 as a mesh caster's), at most MaxTerrainLod, and never a
		// finer one. The rule every face then draws (each cascade culls these chunks, never re-levels them).
		TEST_CASE("TerrainPass: a terrain's shadow chunks take its view's levels plus ShadowLodOffset")
		{
			const TerrainLodLayout layout = ComputeTerrainLodLayout(257);
			REQUIRE(layout.ChunksPerSide == 8);
			const glm::vec2 cellSize(1.2f);
			const std::vector<uint32_t> lods = SelectTerrainLods(layout, { .Size = cellSize * 256.0f, .HeightScale = 20.0f }, glm::vec3(4.0f, 2.0f, 4.0f), 1.0f);
			REQUIRE(lods.size() == 64);
			const std::set<uint32_t> levels(lods.begin(), lods.end());
			CHECK(levels.contains(0));
			CHECK(levels.size() >= 3);
			for (const uint32_t offset : { 0U, 1U })
			{
				INFO("ShadowLodOffset " << offset);
				const std::vector<TerrainShadowChunk> chunks = MakeTerrainShadowChunks(layout, lods, offset, cellSize, 20.0f, {});
				REQUIRE(chunks.size() == lods.size());
				std::set<std::pair<uint32_t, uint32_t>> origins;
				for (const TerrainShadowChunk& chunk : chunks)
				{
					const glm::uvec2 index = chunk.Origin / TerrainChunkCells;
					origins.emplace(index.x, index.y);
					const uint32_t view = lods[static_cast<size_t>(index.y) * layout.ChunksPerSide + index.x];
					CHECK(chunk.Mesh.Lod == std::min(view + offset, MaxTerrainLod));
					CHECK(chunk.Mesh.Lod >= view);
				}
				CHECK(origins.size() == lods.size());
			}
		}
	}

}
