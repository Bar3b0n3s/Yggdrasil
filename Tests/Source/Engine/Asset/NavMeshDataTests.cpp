#include "TestsPCH.h"

#include "Engine/Asset/NavMeshData.h"

#include "Engine/Asset/AssetLoaderRegistry.h"
#include "Engine/Asset/CookedFormat.h"
#include "Engine/Core/BinaryWriter.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Random.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Support/DeathTest.h"
#include "Support/Fuzz.h"
#include "Support/NavigationTestScene.h"
#include "Support/TestData.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Navigation meshes (M30, Docs/Decisions/0045-m30-navigation.md decision 4; M51, Docs/Decisions/0070-m51-tiled-navigation.md
// decision 3B; M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3B): the format version 3 (tiles on the world
// grid, portals and links, and M73's passages) and the sources of versions 1 and 2, their validation and their fuzz target.

namespace Engine {

	namespace {

		constexpr uint16_t Null = NavMeshNullIndex;

		// A version 1 mesh's agent type (one ungridded tile): a 10 x 10-cell square of two triangles sharing the edge from
		// vertex 0 to vertex 2, the second in the one costly area, each with a one-triangle detail mesh of its own vertices.
		NavMeshAgent MakeAgent(std::string name)
		{
			NavMeshAgent agent;
			agent.Name = std::move(name);
			agent.CellSize = 0.5f;
			agent.CellHeight = 0.25f;
			agent.TileCells = 0;
			NavMeshTile& tile = agent.Tiles.emplace_back();
			tile.BoundsMin = glm::vec3(-2.0f, 1.0f, 3.0f);
			tile.BoundsMax = glm::vec3(3.0f, 1.0f, 8.0f);
			tile.VerticesPerPolygon = 6;
			tile.Vertices = { 0, 0, 0, 10, 0, 0, 10, 0, 10, 0, 0, 10 };
			tile.Polygons = {
				0,
				1,
				2,
				Null,
				Null,
				Null,
				Null,
				Null,
				1,
				Null,
				Null,
				Null, // vertices 0, 1, 2; across edge 2 (2 to 0), polygon 1
				0,
				2,
				3,
				Null,
				Null,
				Null,
				0,
				Null,
				Null,
				Null,
				Null,
				Null, // vertices 0, 2, 3; across edge 0 (0 to 2), polygon 0
			};
			tile.Areas = { NavMeshWalkableArea, 1 };
			tile.DetailMeshes = { 0, 3, 0, 1, 3, 3, 1, 1 };
			for (const size_t vertex : { 0, 1, 2, 0, 2, 3 })
			{
				const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex);
				tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
			}
			tile.DetailTriangles = { 0, 1, 2, NavMeshDetailBoundaryEdges, 0, 1, 2, NavMeshDetailBoundaryEdges };
			return agent;
		}

		NavMeshData MakeMesh()
		{
			NavMeshData mesh;
			mesh.InputHash = 0x0123456789abcdefULL;
			mesh.AreaCosts = { 4.0f };
			mesh.Agents.push_back(MakeAgent("Small"));
			NavMeshAgent large = MakeAgent("Large");
			large.Radius = 1.0f;
			large.Height = 2.5f;
			mesh.Agents.push_back(std::move(large));
			return mesh;
		}

		// The one tile of MakeMesh()'s agent type `agent`.
		NavMeshTile& Tile(NavMeshData& mesh, size_t agent = 0)
		{
			return mesh.Agents[agent].Tiles[0];
		}

		// Whether `change` applied to MakeMesh() makes ValidateNavMeshData refuse it with Validation.
		bool IsRefused(const std::function<void(NavMeshData&)>& change)
		{
			NavMeshData mesh = MakeMesh();
			change(mesh);
			const Status status = ValidateNavMeshData(mesh);
			return !status.has_value() && status.error().GetCode() == ErrorCode::Validation;
		}

		// A mesh of one agent: `polygons` copies of the triangle of vertices 0, 1 and 2, without neighbours, each with a
		// detail mesh of the same `detailVertices` vertices (the triangle's, then extra ones at its first vertex) and
		// `detailTriangles` triangles.
		NavMeshData MakeRepeatedMesh(size_t polygons, uint32_t detailVertices, uint32_t detailTriangles)
		{
			NavMeshData mesh;
			NavMeshAgent& agent = mesh.Agents.emplace_back(MakeAgent("Small"));
			NavMeshTile& tile = agent.Tiles[0];
			tile.VerticesPerPolygon = 3;
			tile.Vertices = { 0, 0, 0, 10, 0, 0, 10, 0, 10 };
			tile.Polygons.clear();
			tile.Areas.assign(polygons, NavMeshWalkableArea);
			tile.DetailMeshes.clear();
			for (size_t polygon = 0; polygon < polygons; ++polygon)
			{
				tile.Polygons.insert(tile.Polygons.end(), { 0, 1, 2, Null, Null, Null });
				tile.DetailMeshes.insert(tile.DetailMeshes.end(), { 0, detailVertices, 0, detailTriangles });
			}
			tile.DetailVertices.clear();
			for (uint32_t vertex = 0; vertex < detailVertices; ++vertex)
			{
				const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex < 3 ? vertex : 0);
				tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
			}
			tile.DetailTriangles.clear();
			for (uint32_t triangle = 0; triangle < detailTriangles; ++triangle)
				tile.DetailTriangles.insert(tile.DetailTriangles.end(), { 0, 1, 2, NavMeshDetailBoundaryEdges });
			return mesh;
		}

		// Whether ValidateNavMeshData accepts `mesh`.
		bool IsValid(const NavMeshData& mesh)
		{
			const Status status = ValidateNavMeshData(mesh);
			if (!status.has_value())
				MESSAGE(status.error().ToString());
			return status.has_value();
		}

		// A version 2 mesh of one agent type on the world grid (0.25 m cells, 64 m tiles): three joined tiles along X from
		// (0, 0), a bidirectional link in tile 0 to tile 1 in the costly area 1 and a one-way link in tile 2 back into tile 1,
		// each naming its entry of the link table.
		NavMeshData MakeLinkedMesh()
		{
			NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 3, true);
			mesh.InputHash = 0xfeedULL;
			mesh.AreaCosts = { 6.0f };
			mesh.Links = { NavMeshLink{ .Entity = UUID(0x1234), .Kind = "Leap" }, NavMeshLink{ .Entity = UUID(0x5678), .Kind = "Drop" } };
			mesh.Agents[0].Tiles[0].Links = {
				NavMeshTileLink{ .Start = glm::vec3(32.0f, 0.0f, 32.0f), .End = glm::vec3(96.0f, 0.0f, 32.0f), .Radius = 0.75f, .Bidirectional = true, .Area = 1, .Link = 0 }
			};
			mesh.Agents[0].Tiles[2].Links = { NavMeshTileLink{ .Start = glm::vec3(160.0f, 0.0f, 40.0f),
				.End = glm::vec3(100.0f, 0.0f, 40.0f),
				.Radius = 2.0f,
				.Bidirectional = false,
				.Area = NavMeshWalkableArea,
				.Link = 1 } };
			return mesh;
		}

		NavMeshTileLink& FirstLink(NavMeshData& mesh)
		{
			return mesh.Agents[0].Tiles[0].Links[0];
		}

		// M73: MakeLinkedMesh() with a passage table of two doorways (UUIDs 0x31 and 0x42, sorted), tile 0's polygon in the
		// first, tile 2's in the second, tile 1's in none, and tile 0's link on the second.
		NavMeshData MakePassageMesh()
		{
			NavMeshData mesh = MakeLinkedMesh();
			mesh.Passages = {
				NavMeshPassage{ .Entity = UUID(0x31),
					.Corners = { glm::vec2(40.0f, 33.0f), glm::vec2(40.0f, 31.0f), glm::vec2(30.0f, 31.0f), glm::vec2(30.0f, 33.0f) },
					.MinY = -1.0f,
					.MaxY = 2.0f },
				NavMeshPassage{ .Entity = UUID(0x42),
					.Corners = { glm::vec2(161.0f, 41.0f), glm::vec2(161.0f, 39.0f), glm::vec2(159.0f, 39.0f), glm::vec2(159.0f, 41.0f) },
					.MinY = -0.5f,
					.MaxY = 0.5f },
			};
			mesh.Agents[0].Tiles[0].PolygonPassages = { 1 };
			mesh.Agents[0].Tiles[2].PolygonPassages = { 2 };
			FirstLink(mesh).Passage = 2;
			return mesh;
		}

		// The version 2 source (M51's layout: the payload without M73's passage table, polygon passages and link passages) of
		// `mesh`, which holds no passage.
		Buffer WriteVersion2Source(const NavMeshData& mesh)
		{
			BinaryWriter writer;
			for (const char character : NavMeshSourceMagic)
				writer.WriteU8(static_cast<uint8_t>(character));
			writer.WriteU32(2);
			writer.WriteU64(mesh.InputHash);
			writer.WriteU32(static_cast<uint32_t>(mesh.AreaCosts.size()));
			for (const float cost : mesh.AreaCosts)
				writer.WriteF32(cost);
			writer.WriteU32(static_cast<uint32_t>(mesh.Links.size()));
			for (const NavMeshLink& link : mesh.Links)
			{
				writer.WriteU64(link.Entity.GetValue());
				writer.WriteString(link.Kind);
			}
			writer.WriteU32(static_cast<uint32_t>(mesh.Agents.size()));
			for (const NavMeshAgent& agent : mesh.Agents)
			{
				writer.WriteString(agent.Name);
				for (const float value : { agent.Radius, agent.Height, agent.MaxSlope, agent.MaxStep, agent.CellSize, agent.CellHeight })
					writer.WriteF32(value);
				writer.WriteU32(agent.TileCells);
				writer.WriteU32(static_cast<uint32_t>(agent.Tiles.size()));
				for (const NavMeshTile& tile : agent.Tiles)
				{
					writer.WriteI32(tile.X);
					writer.WriteI32(tile.Z);
					for (const glm::vec3& bound : { tile.BoundsMin, tile.BoundsMax })
					{
						for (glm::length_t axis = 0; axis < 3; ++axis)
							writer.WriteF32(bound[axis]);
					}
					writer.WriteU32(tile.VerticesPerPolygon);
					writer.WriteU32(static_cast<uint32_t>(tile.GetVertexCount()));
					for (const uint16_t value : tile.Vertices)
						writer.WriteU16(value);
					writer.WriteU32(static_cast<uint32_t>(tile.GetPolygonCount()));
					for (const uint16_t value : tile.Polygons)
						writer.WriteU16(value);
					for (const uint8_t area : tile.Areas)
						writer.WriteU8(area);
					for (const uint32_t value : tile.DetailMeshes)
						writer.WriteU32(value);
					writer.WriteU32(static_cast<uint32_t>(tile.DetailVertices.size() / 3));
					for (const float value : tile.DetailVertices)
						writer.WriteF32(value);
					writer.WriteU32(static_cast<uint32_t>(tile.DetailTriangles.size() / 4));
					for (const uint8_t value : tile.DetailTriangles)
						writer.WriteU8(value);
					writer.WriteU32(static_cast<uint32_t>(tile.Links.size()));
					for (const NavMeshTileLink& link : tile.Links)
					{
						for (const glm::vec3& end : { link.Start, link.End })
						{
							for (glm::length_t axis = 0; axis < 3; ++axis)
								writer.WriteF32(end[axis]);
						}
						writer.WriteF32(link.Radius);
						writer.WriteU8(link.Bidirectional ? 1 : 0);
						writer.WriteU8(link.Area);
						writer.WriteU32(link.Link);
					}
				}
			}
			return writer.TakeBuffer();
		}

		// The version 1 source (engine 0.9.0's layout: per agent its settings, its bounds and one polygon mesh) of `mesh`,
		// whose agent types each hold one tile; with `emptySecond`, its second agent type written without polygons (its
		// tile's bounds kept).
		Buffer WriteVersion1Source(const NavMeshData& mesh, bool emptySecond)
		{
			BinaryWriter writer;
			for (const char character : NavMeshSourceMagic)
				writer.WriteU8(static_cast<uint8_t>(character));
			writer.WriteU32(1);
			writer.WriteU64(mesh.InputHash);
			writer.WriteU32(static_cast<uint32_t>(mesh.AreaCosts.size()));
			for (const float cost : mesh.AreaCosts)
				writer.WriteF32(cost);
			writer.WriteU32(static_cast<uint32_t>(mesh.Agents.size()));
			for (size_t index = 0; index < mesh.Agents.size(); ++index)
			{
				const NavMeshAgent& agent = mesh.Agents[index];
				const NavMeshTile& tile = agent.Tiles[0];
				const bool empty = emptySecond && index == 1;
				writer.WriteString(agent.Name);
				for (const float value : { agent.Radius, agent.Height, agent.MaxSlope, agent.MaxStep, agent.CellSize, agent.CellHeight })
					writer.WriteF32(value);
				for (const glm::vec3& bound : { tile.BoundsMin, tile.BoundsMax })
				{
					for (glm::length_t axis = 0; axis < 3; ++axis)
						writer.WriteF32(bound[axis]);
				}
				writer.WriteU32(tile.VerticesPerPolygon);
				writer.WriteU32(empty ? 0 : static_cast<uint32_t>(tile.GetVertexCount()));
				if (!empty)
				{
					for (const uint16_t value : tile.Vertices)
						writer.WriteU16(value);
				}
				writer.WriteU32(empty ? 0 : static_cast<uint32_t>(tile.GetPolygonCount()));
				if (!empty)
				{
					for (const uint16_t value : tile.Polygons)
						writer.WriteU16(value);
					for (const uint8_t area : tile.Areas)
						writer.WriteU8(area);
					for (const uint32_t value : tile.DetailMeshes)
						writer.WriteU32(value);
				}
				writer.WriteU32(empty ? 0 : static_cast<uint32_t>(tile.DetailVertices.size() / 3));
				if (!empty)
				{
					for (const float value : tile.DetailVertices)
						writer.WriteF32(value);
				}
				writer.WriteU32(empty ? 0 : static_cast<uint32_t>(tile.DetailTriangles.size() / 4));
				if (!empty)
				{
					for (const uint8_t value : tile.DetailTriangles)
						writer.WriteU8(value);
				}
			}
			return writer.TakeBuffer();
		}

		// A mesh of one gridded agent type over a 4 x 4 block of tiles (0 to 3 along X and Z), the third tile (2, 0) holding
		// `polygons` copies of its square; with `wide`, a 64 x 65 block instead, whose tile bits are 13.
		NavMeshData MakeBlockMesh(bool wide, size_t polygons)
		{
			NavMeshData mesh = Test::MakeGriddedTestMesh(0, 0, 1, false);
			NavMeshAgent& agent = mesh.Agents[0];
			const NavMeshTile square = agent.Tiles[0];
			agent.Tiles.clear();
			const int32_t columns = wide ? 64 : 4;
			const int32_t rows = wide ? 65 : 4;
			for (int32_t z = 0; z < rows; ++z)
			{
				for (int32_t x = 0; x < columns; ++x)
				{
					NavMeshTile tile = square;
					tile.X = x;
					tile.Z = z;
					const NavTileBounds bounds = GetNavTileBounds(x, z, agent.CellSize);
					tile.BoundsMin = glm::vec3(bounds.Min.x, 0.0f, bounds.Min.y);
					tile.BoundsMax = glm::vec3(bounds.Max.x, 0.0f, bounds.Max.y);
					tile.DetailVertices.clear();
					for (size_t vertex = 0; vertex < 4; ++vertex)
					{
						const glm::vec3 position = GetNavMeshVertexPosition(agent, tile, vertex);
						tile.DetailVertices.insert(tile.DetailVertices.end(), { position.x, position.y, position.z });
					}
					if (x == 2 && z == 0)
					{
						const NavMeshTile one = tile;
						for (size_t copy = 1; copy < polygons; ++copy)
						{
							tile.Polygons.insert(tile.Polygons.end(), one.Polygons.begin(), one.Polygons.end());
							tile.Areas.push_back(NavMeshWalkableArea);
							tile.DetailMeshes.insert(tile.DetailMeshes.end(), one.DetailMeshes.begin(), one.DetailMeshes.end());
						}
					}
					agent.Tiles.push_back(std::move(tile));
				}
			}
			return mesh;
		}

	}

	ENGINE_DEATH_TEST("Asset/NavMeshVertexPastItsCount")
	{
		const NavMeshAgent agent = MakeAgent("Small");
		static_cast<void>(GetNavMeshVertexPosition(agent, agent.Tiles[0], 4));
	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("NavMeshData: the artifact names its type and format version, and its loader is registered")
		{
			CHECK(NavMeshData::StaticType == AssetType::NavMesh);
			CHECK(NavMeshData::FormatVersion == 3);
			CHECK(GetCookedFormatVersion(AssetType::NavMesh) == NavMeshData::FormatVersion);
			AssetLoaderRegistry loaders;
			RegisterBuiltinLoaders(loaders);
			REQUIRE(loaders.Find(AssetType::NavMesh) != nullptr);
			const std::byte payload[1] = {};
			const Result<AssetRef<NavMeshData>> newer =
				LoadCookedNavMesh(WriteCookedArtifact(AssetType::NavMesh, NavMeshData::FormatVersion + 1, 1, payload));
			REQUIRE_FALSE(newer.has_value());
			CHECK(newer.error().GetCode() == ErrorCode::UnsupportedVersion);
			// The caches rebuild an artifact at another payload version (CookedFormat.h): a version 1 or 2 artifact is refused too.
			for (const uint16_t version : { uint16_t{ 1 }, uint16_t{ 2 } })
			{
				const Result<AssetRef<NavMeshData>> older = LoadCookedNavMesh(WriteCookedArtifact(AssetType::NavMesh, version, 1, payload));
				REQUIRE_FALSE(older.has_value());
				CHECK(older.error().GetCode() == ErrorCode::UnsupportedVersion);
			}
			const Result<AssetRef<NavMeshData>> cooked = LoadCookedNavMesh(CookNavMesh(MakeMesh(), 1));
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			CHECK((*cooked)->Agents == MakeMesh().Agents);
		}

		TEST_CASE("NavMeshData: vertices sit at their cells and a polygon's vertices end at its first unused slot")
		{
			const NavMeshAgent agent = MakeAgent("Small");
			const NavMeshTile& tile = agent.Tiles[0];
			CHECK(GetNavMeshVertexPosition(agent, tile, 0) == glm::vec3(-2.0f, 1.0f, 3.0f));
			CHECK(GetNavMeshVertexPosition(agent, tile, 2) == glm::vec3(3.0f, 1.0f, 8.0f));
			CHECK(tile.GetVertexCount() == 4);
			CHECK(tile.GetPolygonCount() == 2);
			CHECK(agent.GetPolygonCount() == 2);
			CHECK(GetNavMeshPolygonVertexCount(tile, 0) == 3);
			NavMeshTile full = tile;
			full.VerticesPerPolygon = 3;
			full.Polygons = { 0, 1, 2, Null, Null, 1, 0, 2, 3, 0, Null, Null };
			CHECK(GetNavMeshPolygonVertexCount(full, 1) == 3);
			NavMeshData mesh = MakeMesh();
			Tile(mesh) = full;
			CHECK(ValidateNavMeshData(mesh).has_value());
		}

		TEST_CASE("NavMeshData: a vertex index past its count asserts")
		{
			ENGINE_CHECK_DEATH("Asset/NavMeshVertexPastItsCount", "Vertex 4");
		}

		TEST_CASE("NavMeshData: a payload and a source file round-trip the mesh byte for byte")
		{
			const NavMeshData mesh = MakeMesh();
			REQUIRE(ValidateNavMeshData(mesh).has_value());
			const Buffer payload = SerializeNavMeshPayload(mesh);
			const Result<NavMeshData> read = DeserializeNavMeshPayload(payload);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK(read->InputHash == mesh.InputHash);
			CHECK(read->AreaCosts == mesh.AreaCosts);
			CHECK(read->Agents == mesh.Agents);
			CHECK(SerializeNavMeshPayload(*read) == payload);

			const Buffer source = WriteNavMeshSource(mesh);
			REQUIRE(source.size() == 8 + payload.size());
			CHECK(static_cast<char>(source[0]) == 'E');
			CHECK(static_cast<char>(source[1]) == 'N');
			CHECK(static_cast<char>(source[3]) == 'V');
			const Result<NavMeshData> fromSource = ReadNavMeshSource(source);
			REQUIRE_MESSAGE(fromSource.has_value(), fromSource.error().ToString());
			CHECK(fromSource->Agents == mesh.Agents);
			// An agent type whose bake found nothing to walk on holds no tile, and is valid.
			NavMeshData empty = MakeMesh();
			empty.Agents[1].Tiles.clear();
			REQUIRE(ValidateNavMeshData(empty).has_value());
			const Result<NavMeshData> emptyRead = DeserializeNavMeshPayload(SerializeNavMeshPayload(empty));
			REQUIRE_MESSAGE(emptyRead.has_value(), emptyRead.error().ToString());
			CHECK(emptyRead->Agents[1].GetPolygonCount() == 0);
		}

		TEST_CASE("NavMeshData: agents, area costs and the agents' settings outside the format's rules are refused")
		{
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents.clear();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				for (const char* name : { "C", "D", "E" })
					mesh.Agents.push_back(MakeAgent(name));
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[1].Name = "Small";
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Name.clear();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Name = std::string(MaxNavAgentNameLength + 1, 'a');
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.AreaCosts[0] = 0.5f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.AreaCosts[0] = std::numeric_limits<float>::infinity();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.AreaCosts.assign(MaxNavMeshAreaCosts + 1, 2.0f);
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Radius = MaxNavAgentRadius * 2.0f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Height = std::numeric_limits<float>::quiet_NaN();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].MaxSlope = 90.0f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].MaxStep = -0.1f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].CellSize = 0.0f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].CellHeight = MaxNavCellSize * 2.0f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).BoundsMin.x = 4.0f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).BoundsMax.y = std::numeric_limits<float>::infinity();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).VerticesPerPolygon = 7;
			}));
		}

		TEST_CASE("NavMeshData: array sizes, indices, neighbours, areas and detail meshes outside the format's rules are refused")
		{
			// Array sizes that disagree with the counts.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Vertices.pop_back();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Polygons.pop_back();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailMeshes.pop_back();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailVertices.pop_back();
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailTriangles.pop_back();
			}));
			// Polygon vertices: fewer than three, past the vertex count, a used slot after an unused one.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Polygons[2] = Null;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Polygons[1] = 4;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Polygons[4] = 3;
			}));
			// Neighbours: past the polygon count, or on an unused slot.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Polygons[6] = 2;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Polygons[6] = 0x8000;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Polygons[10] = 1;
			}));
			// Areas: the null area, or a cost the mesh does not hold.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Areas[0] = 0;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).Areas[1] = 2;
			}));
			// Detail meshes: fewer vertices than the polygon, ranges outside the arrays, a triangle naming a vertex past them.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailMeshes[1] = 2;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailMeshes[4] = 4;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailMeshes[7] = 2;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailMeshes[1] = 3 + MaxNavMeshDetailVerticesPerPolygon + 1;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailTriangles[2] = 3;
			}));
			// Detour reads the closest point of a polygon's boundary edges unchecked (the fuzz case's crash): a polygon has a
			// detail triangle, and one of its triangles flags a boundary edge.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailTriangles[3] = 0;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh, 1).DetailMeshes[7] = 0;
			}));
			NavMeshData oneEdge = MakeMesh();
			Tile(oneEdge).DetailTriangles[3] = 0x10;
			CHECK(IsValid(oneEdge));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailVertices[4] = std::numeric_limits<float>::quiet_NaN();
			}));
		}

		// Detour stores a neighbour as its index + 1 and reads DT_EXT_LINK (0x8000) as a link to another tile, so a polygon
		// index of 0x7fff or more would silently lose its links: a mesh holds at most 0x7fff polygons, every neighbour index
		// below 0x7fff.
		TEST_CASE("NavMeshData: a mesh holds at most 0x7fff polygons, so no neighbour index reaches Detour's external-link bit")
		{
			CHECK(MaxNavMeshPolygons == 0x7fff);
			NavMeshData most = MakeRepeatedMesh(MaxNavMeshPolygons, 3, 1);
			CHECK(IsValid(most));
			// The last polygon is a valid neighbour; one past it is not.
			Tile(most).Polygons[3] = static_cast<uint16_t>(MaxNavMeshPolygons - 1);
			CHECK(IsValid(most));
			Tile(most).Polygons[3] = static_cast<uint16_t>(MaxNavMeshPolygons);
			CHECK_FALSE(IsValid(most));
			CHECK_FALSE(IsValid(MakeRepeatedMesh(MaxNavMeshPolygons + 1, 3, 1)));
		}

		// The caps that keep Detour's narrowing safe, each reached with arrays large enough that no range check refuses first:
		// a polygon's extra detail vertices and its detail triangles (a byte each in dtPolyDetail), and every polygon's extra
		// detail vertices together (a uint16 range in dtCreateNavMeshData).
		TEST_CASE("NavMeshData: the detail mesh's per-polygon and total caps refuse what the range checks pass")
		{
			CHECK(IsValid(MakeRepeatedMesh(1, 3 + MaxNavMeshDetailVerticesPerPolygon, 1)));
			CHECK_FALSE(IsValid(MakeRepeatedMesh(1, 3 + MaxNavMeshDetailVerticesPerPolygon + 1, 1)));
			CHECK(IsValid(MakeRepeatedMesh(1, 3, MaxNavMeshDetailTrianglesPerPolygon)));
			CHECK_FALSE(IsValid(MakeRepeatedMesh(1, 3, MaxNavMeshDetailTrianglesPerPolygon + 1)));
			// 257 polygons of 255 extra detail vertices each make 65,535, the most; 258 make more.
			constexpr size_t Polygons = MaxNavMeshExtraDetailVertices / MaxNavMeshDetailVerticesPerPolygon;
			static_assert(Polygons * MaxNavMeshDetailVerticesPerPolygon == MaxNavMeshExtraDetailVertices);
			CHECK(IsValid(MakeRepeatedMesh(Polygons, 3 + MaxNavMeshDetailVerticesPerPolygon, 1)));
			CHECK_FALSE(IsValid(MakeRepeatedMesh(Polygons + 1, 3 + MaxNavMeshDetailVerticesPerPolygon, 1)));
		}

		// The readers' own refusals: a count above its limit, refused before anything is allocated however large; a payload
		// shorter or longer than its arrays; and a source whose magic is not "ENAV", of another version or shorter than its
		// header.
		TEST_CASE("NavMeshData: a count past its limit, a truncated payload, trailing bytes, another magic and another version are refused")
		{
			const Buffer payload = SerializeNavMeshPayload(MakeMesh());
			// The payload: InputHash (uint64), the area cost count (uint32) and its one cost, the link count (uint32), the passage
			// count (uint32, M73), then the agent count (uint32).
			constexpr size_t LinkCountOffset = 8 + 4 + 4;
			constexpr size_t PassageCountOffset = LinkCountOffset + 4;
			constexpr size_t AgentCountOffset = PassageCountOffset + 4;
			const auto withU32 = [&payload](size_t offset, uint32_t value)
			{
				Buffer changed = payload;
				for (size_t index = 0; index < 4; ++index)
					changed[offset + index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFU);
				return changed;
			};
			for (const uint32_t count : { MaxNavAgentTypes + 1, 0xFFFFFFFFU })
			{
				CAPTURE(count);
				CHECK(DeserializeNavMeshPayload(withU32(AgentCountOffset, count)).error().GetCode() == ErrorCode::Parse);
				CHECK(DeserializeNavMeshPayload(withU32(8, count)).error().GetCode() == ErrorCode::Parse);
			}
			CHECK(DeserializeNavMeshPayload(withU32(LinkCountOffset, MaxNavMeshLinks + 1)).error().GetCode() == ErrorCode::Parse);
			CHECK(DeserializeNavMeshPayload(withU32(LinkCountOffset, 0xFFFFFFFFU)).error().GetCode() == ErrorCode::Parse);
			CHECK(DeserializeNavMeshPayload(withU32(PassageCountOffset, MaxNavMeshPassages + 1)).error().GetCode() == ErrorCode::Parse);
			CHECK(DeserializeNavMeshPayload(withU32(PassageCountOffset, 0xFFFFFFFFU)).error().GetCode() == ErrorCode::Parse);
			Buffer truncated = payload;
			truncated.pop_back();
			CHECK(DeserializeNavMeshPayload(truncated).error().GetCode() == ErrorCode::Parse);
			Buffer trailing = payload;
			trailing.push_back(std::byte{ 0 });
			CHECK(DeserializeNavMeshPayload(trailing).error().GetCode() == ErrorCode::Parse);
			CHECK(DeserializeNavMeshPayload(std::span(payload).first(7)).error().GetCode() == ErrorCode::Parse);

			Buffer magic = WriteNavMeshSource(MakeMesh());
			magic[1] = std::byte{ 'X' };
			CHECK(ReadNavMeshSource(magic).error().GetCode() == ErrorCode::Parse);
			const Buffer source = WriteNavMeshSource(MakeMesh());
			CHECK(ReadNavMeshSource(std::span(source).first(3)).error().GetCode() == ErrorCode::Parse);
			for (const uint8_t other : { uint8_t{ 0 }, uint8_t{ 4 } })
			{
				Buffer version = source;
				version[4] = std::byte{ other };
				CHECK(ReadNavMeshSource(version).error().GetCode() == ErrorCode::UnsupportedVersion);
			}
		}

		TEST_CASE("NavMeshData: bounds Detour cannot quantize, and a detail vertex far outside them, are refused")
		{
			// Detour quantizes the bounds in uint16 steps of CellSize along every axis (MakeAgent's cells are 0.5 m).
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).BoundsMax.x = Tile(mesh).BoundsMin.x + 65535.0f * 0.5f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).BoundsMax.y = Tile(mesh).BoundsMin.y + 65535.0f * 0.5f;
			}));
			NavMeshData widest = MakeMesh();
			Tile(widest).BoundsMax.x = Tile(widest).BoundsMin.x + 65534.0f * 0.5f;
			CHECK(IsValid(widest));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh, 1).BoundsMin.z = -2.0e9f;
			}));
			// Detour divides by the tile's width: a tile with polygons has some along X and Z.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).BoundsMax.z = Tile(mesh).BoundsMin.z;
			}));
			NavMeshData flat = MakeMesh();
			flat.Agents[0].Tiles.clear();
			CHECK(IsValid(flat));
			// A detail vertex at most 16 cells outside the bounds (0.5 m along X and Z, 0.25 m along Y).
			NavMeshData margin = MakeMesh();
			Tile(margin).DetailVertices[0] = Tile(margin).BoundsMin.x - 8.0f;
			Tile(margin).DetailVertices[1] = Tile(margin).BoundsMax.y + 4.0f;
			CHECK(IsValid(margin));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh).DetailVertices[0] = Tile(mesh).BoundsMin.x - 8.5f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh, 1).DetailVertices[4] = Tile(mesh, 1).BoundsMax.y + 4.25f;
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				Tile(mesh, 1).DetailVertices[5] = 3.0e38f;
			}));
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3B): format 2 holds tiles on the world grid, their portals,
		// their links and the link table, and writes equal meshes as equal bytes.
		TEST_CASE("NavMeshData: a version 2 payload and source round-trip their tiles and links byte for byte")
		{
			NavMeshData mesh = MakeLinkedMesh();
			REQUIRE(IsValid(mesh));
			const Buffer payload = SerializeNavMeshPayload(mesh);
			const Result<NavMeshData> read = DeserializeNavMeshPayload(payload);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK(read->InputHash == mesh.InputHash);
			CHECK(read->AreaCosts == mesh.AreaCosts);
			CHECK(read->Links == mesh.Links);
			CHECK(read->Agents == mesh.Agents);
			CHECK(SerializeNavMeshPayload(*read) == payload);
			const Buffer source = WriteNavMeshSource(mesh);
			REQUIRE(source.size() == 8 + payload.size());
			CHECK(source[4] == std::byte{ NavMeshData::FormatVersion });
			const Result<NavMeshData> fromSource = ReadNavMeshSource(source);
			REQUIRE_MESSAGE(fromSource.has_value(), fromSource.error().ToString());
			CHECK(fromSource->Agents == mesh.Agents);
			CHECK(fromSource->Links == mesh.Links);
			// The grid: tile (x, z) covers [x W, (x + 1) W) along each axis, W = 256 cells, and neighbours' bounds meet bit for
			// bit; a coordinate belongs to the tile whose half-open bounds hold it.
			CHECK(GetNavTileWidth(0.25f) == 64.0);
			CHECK(GetNavTileBounds(-1, 2, 0.25f).Min == glm::vec2(-64.0f, 128.0f));
			CHECK(GetNavTileBounds(-1, 2, 0.25f).Max == glm::vec2(0.0f, 192.0f));
			for (const int64_t tile : { int64_t{ -300 }, int64_t{ -1 }, int64_t{ 0 }, int64_t{ 7 }, int64_t{ 311 } })
			{
				CAPTURE(tile);
				CHECK(GetNavTileBounds(tile, 0, 0.2f).Max.x == GetNavTileBounds(tile + 1, 0, 0.2f).Min.x);
				CHECK(FindNavTileCoordinate(GetNavTileBounds(tile, 0, 0.2f).Min.x, 0.2f) == tile);
				CHECK(FindNavTileCoordinate(std::nextafter(GetNavTileBounds(tile, 0, 0.2f).Max.x, -1.0e9f), 0.2f) == tile);
			}
		}

		// Engine 0.9.0's meshes stay readable: each agent type as one ungridded tile at (0, 0) with its own bounds, which
		// a version 2 source of the same mesh then writes.
		TEST_CASE("NavMeshData: a version 1 source reads as one tile per agent type at its own bounds")
		{
			NavMeshData expected = MakeMesh();
			expected.Agents[1].Tiles.clear();
			const Result<NavMeshData> read = ReadNavMeshSource(WriteVersion1Source(MakeMesh(), true));
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			REQUIRE(read->Agents.size() == 2);
			CHECK(read->InputHash == expected.InputHash);
			CHECK(read->AreaCosts == expected.AreaCosts);
			CHECK(read->Links.empty());
			for (const NavMeshAgent& agent : read->Agents)
			{
				CHECK(agent.TileCells == 0);
				CHECK_FALSE(agent.IsGridded());
			}
			REQUIRE(read->Agents[0].Tiles.size() == 1);
			const NavMeshTile& tile = read->Agents[0].Tiles[0];
			CHECK(tile.X == 0);
			CHECK(tile.Z == 0);
			CHECK(tile == MakeMesh().Agents[0].Tiles[0]);
			// An agent type of version 1 without polygons holds no tile.
			CHECK(read->Agents[1].Tiles.empty());
			CHECK(read->Agents[1].Name == "Large");
			CHECK(read->Agents[1].Radius == 1.0f);
			// A source of the newest version of it reads back equal.
			const Result<NavMeshData> again = ReadNavMeshSource(WriteNavMeshSource(*read));
			REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
			CHECK(again->Agents == read->Agents);
			// Version 1's rules still hold: the bounds of an agent type without polygons are checked before it is dropped.
			NavMeshData inverted = MakeMesh();
			inverted.Agents[1].Tiles[0].BoundsMin.x = inverted.Agents[1].Tiles[0].BoundsMax.x + 1.0f;
			const Result<NavMeshData> refused = ReadNavMeshSource(WriteVersion1Source(inverted, true));
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			// FeatureTest's mesh as engine 0.9.0 baked it.
			const Result<Buffer> fixture = FileSystem::ReadFile(Test::GetTestDataPath("Navigation/NavigationV1.navmesh"));
			REQUIRE_MESSAGE(fixture.has_value(), fixture.error().ToString());
			const Result<NavMeshData> baked = ReadNavMeshSource(*fixture);
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			REQUIRE(baked->Agents.size() == 2);
			for (const NavMeshAgent& agent : baked->Agents)
			{
				CHECK_FALSE(agent.IsGridded());
				REQUIRE(agent.Tiles.size() == 1);
				CHECK(agent.Tiles[0].GetPolygonCount() > 0);
			}
		}

		// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3B): format 3 holds the passage table with each entry's
		// baked box, a tile's passage per polygon and a link's passage, and writes equal meshes as equal bytes.
		TEST_CASE("NavMeshData: a version 3 payload and source round-trip their passages byte for byte")
		{
			const NavMeshData mesh = MakePassageMesh();
			REQUIRE(IsValid(mesh));
			const Buffer payload = SerializeNavMeshPayload(mesh);
			const Result<NavMeshData> read = DeserializeNavMeshPayload(payload);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK(read->Passages == mesh.Passages);
			CHECK(read->Links == mesh.Links);
			CHECK(read->Agents == mesh.Agents);
			CHECK(read->Agents[0].Tiles[0].PolygonPassages == std::vector<uint16_t>{ 1 });
			CHECK(read->Agents[0].Tiles[1].PolygonPassages.empty());
			CHECK(read->Agents[0].Tiles[0].Links[0].Passage == 2);
			CHECK(read->Agents[0].Tiles[2].Links[0].Passage == 0);
			CHECK(SerializeNavMeshPayload(*read) == payload);
			// Beyond the same mesh without passages (whose payload holds the empty table's count, each tile's count and each link's
			// passage too): the table's two entries of 48 bytes and two tiles' one value each.
			CHECK(payload.size() == SerializeNavMeshPayload(MakeLinkedMesh()).size() + 2 * 48 + 2 * 2);
			const Buffer source = WriteNavMeshSource(mesh);
			REQUIRE(source.size() == 8 + payload.size());
			CHECK(source[4] == std::byte{ 3 });
			const Result<NavMeshData> fromSource = ReadNavMeshSource(source);
			REQUIRE_MESSAGE(fromSource.has_value(), fromSource.error().ToString());
			CHECK(fromSource->Passages == mesh.Passages);
			CHECK(fromSource->Agents == mesh.Agents);
			// The cooked artifact carries it too.
			const Result<AssetRef<NavMeshData>> cooked = LoadCookedNavMesh(CookNavMesh(mesh, 1));
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			CHECK((*cooked)->Passages == mesh.Passages);
			CHECK((*cooked)->Agents == mesh.Agents);
		}

		// Engine 0.9.0's and M51's meshes stay readable without a rebake: each reads with no passage, as the mesh it was written
		// from, and a world built from it answers as one built from that mesh.
		TEST_CASE("NavMeshData: version 1 and 2 sources read with no passages and answer as before")
		{
			const NavMeshData linked = MakeLinkedMesh();
			const Result<NavMeshData> version2 = ReadNavMeshSource(WriteVersion2Source(linked));
			REQUIRE_MESSAGE(version2.has_value(), version2.error().ToString());
			CHECK(version2->InputHash == linked.InputHash);
			CHECK(version2->AreaCosts == linked.AreaCosts);
			CHECK(version2->Links == linked.Links);
			CHECK(version2->Passages.empty());
			CHECK(version2->Agents == linked.Agents);
			for (const NavMeshTile& tile : version2->Agents[0].Tiles)
			{
				CHECK(tile.PolygonPassages.empty());
				for (const NavMeshTileLink& link : tile.Links)
					CHECK(link.Passage == 0);
			}
			const Result<NavMeshData> version1 = ReadNavMeshSource(WriteVersion1Source(MakeMesh(), false));
			REQUIRE_MESSAGE(version1.has_value(), version1.error().ToString());
			CHECK(version1->Passages.empty());
			CHECK(version1->Agents[0].Tiles[0].PolygonPassages.empty());
			const Result<Buffer> fixture = FileSystem::ReadFile(Test::GetTestDataPath("Navigation/NavigationV1.navmesh"));
			REQUIRE_MESSAGE(fixture.has_value(), fixture.error().ToString());
			const Result<NavMeshData> recorded = ReadNavMeshSource(*fixture);
			REQUIRE_MESSAGE(recorded.has_value(), recorded.error().ToString());
			CHECK(recorded->Passages.empty());
			// A world of the version 2 source answers as one of the mesh: the path across the three tiles and the link's crossing.
			Result<Scope<NavigationWorld>> fromSource = NavigationWorld::Create(*version2);
			Result<Scope<NavigationWorld>> fromMesh = NavigationWorld::Create(linked);
			REQUIRE_MESSAGE(fromSource.has_value(), fromSource.error().ToString());
			REQUIRE_MESSAGE(fromMesh.has_value(), fromMesh.error().ToString());
			for (const auto& [from, to] : { std::pair(glm::vec3(10.0f, 0.0f, 10.0f), glm::vec3(180.0f, 0.0f, 50.0f)),
					 std::pair(glm::vec3(32.0f, 0.0f, 32.0f), glm::vec3(100.0f, 0.0f, 32.0f)), std::pair(glm::vec3(160.0f, 0.0f, 40.0f), glm::vec3(5.0f, 0.0f, 5.0f)) })
			{
				const std::optional<NavigationPath> expected = (*fromMesh)->FindPath(0, from, to, 64);
				const std::optional<NavigationPath> actual = (*fromSource)->FindPath(0, from, to, 64);
				REQUIRE(expected.has_value());
				REQUIRE(actual.has_value());
				CHECK(actual->Corners == expected->Corners);
				CHECK(actual->Complete == expected->Complete);
				CHECK(actual->Crossings == expected->Crossings);
			}
		}

		// M73: the passage table sorted by UUID without duplicates, within MaxNavMeshPassages, each box finite and within the
		// coordinate limit with its MinY at most its MaxY; a tile's polygon passages none or one per polygon; every passage index
		// at most the table's size. An entry no polygon or link names is valid.
		TEST_CASE("NavMeshData: passage tables, polygon passages and link passages outside the format's rules are refused")
		{
			const auto refused = [](const std::function<void(NavMeshData&)>& change)
			{
				NavMeshData mesh = MakePassageMesh();
				change(mesh);
				const Status status = ValidateNavMeshData(mesh);
				return !status.has_value() && status.error().GetCode() == ErrorCode::Validation;
			};
			CHECK(refused([](NavMeshData& mesh)
			{
				std::swap(mesh.Passages[0], mesh.Passages[1]);
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Passages[1].Entity = mesh.Passages[0].Entity;
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Passages[0].Corners[2].x = std::numeric_limits<float>::infinity();
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Passages[1].Corners[1].y = -2.0e9f;
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Passages[0].MaxY = std::numeric_limits<float>::quiet_NaN();
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Passages[0].MinY = mesh.Passages[0].MaxY + 1.0f;
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Passages.resize(MaxNavMeshPassages + 1);
				for (size_t index = 0; index < mesh.Passages.size(); ++index)
					mesh.Passages[index].Entity = UUID(index + 1);
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[1].PolygonPassages = { 0, 0 };
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[0].PolygonPassages = { 3 };
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Passage = 3;
			}));
			CHECK(refused([](NavMeshData& mesh)
			{
				mesh.Passages.clear();
			}));
			// The largest table, an index at its size, all-zero polygon passages and an entry nothing names are valid.
			NavMeshData largest = MakePassageMesh();
			const NavMeshPassage doorway = largest.Passages[1];
			largest.Passages.resize(MaxNavMeshPassages, doorway);
			for (size_t index = 0; index < largest.Passages.size(); ++index)
				largest.Passages[index].Entity = UUID(index + 1);
			largest.Agents[0].Tiles[0].PolygonPassages = { static_cast<uint16_t>(MaxNavMeshPassages) };
			largest.Agents[0].Tiles[1].PolygonPassages = { 0 };
			CHECK(IsValid(largest));
			// A count past the table's limit is refused by the reader before anything is allocated.
			const Result<NavMeshData> roundTrip = DeserializeNavMeshPayload(SerializeNavMeshPayload(largest));
			REQUIRE_MESSAGE(roundTrip.has_value(), roundTrip.error().ToString());
			CHECK(roundTrip->Passages.size() == MaxNavMeshPassages);
		}

		TEST_CASE("NavMeshData: tiles off the grid, out of order or past the reach, and portals off their border or without length, are refused")
		{
			CHECK(IsValid(Test::MakeGriddedTestMesh(-1, 0, 3, true)));
			const auto isRefused = [](const std::function<void(NavMeshData&)>& change)
			{
				NavMeshData mesh = Test::MakeGriddedTestMesh(-1, 0, 3, true);
				change(mesh);
				const Status status = ValidateNavMeshData(mesh);
				return !status.has_value() && status.error().GetCode() == ErrorCode::Validation;
			};
			// Off the grid: bounds other than the tile's grid bounds along X or Z, a tile size other than NavTileCells.
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[1].BoundsMin.x += 0.5f;
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[1].BoundsMax.z = std::nextafter(mesh.Agents[0].Tiles[1].BoundsMax.z, 1.0e9f);
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].TileCells = 128;
			}));
			// A vertex outside its tile's cells.
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[0].Vertices[6] = static_cast<uint16_t>(NavTileCells + 1);
			}));
			// Out of order or twice.
			CHECK(isRefused([](NavMeshData& mesh)
			{
				std::swap(mesh.Agents[0].Tiles[0], mesh.Agents[0].Tiles[1]);
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[2] = mesh.Agents[0].Tiles[1];
			}));
			// A gridded tile without polygons is not stored.
			CHECK(isRefused([](NavMeshData& mesh)
			{
				NavMeshTile& tile = mesh.Agents[0].Tiles[2];
				tile.Polygons.clear();
				tile.Areas.clear();
				tile.DetailMeshes.clear();
			}));
			// The reach: at 0.25 m cells, tiles -256 to 255 lie within 16,384 m of the origin.
			CHECK(IsValid(Test::MakeGriddedTestMesh(-256, 255, 1, false)));
			CHECK(IsValid(Test::MakeGriddedTestMesh(254, -256, 2, true)));
			CHECK_FALSE(IsValid(Test::MakeGriddedTestMesh(256, 0, 1, false)));
			CHECK_FALSE(IsValid(Test::MakeGriddedTestMesh(0, -257, 1, false)));
			// Portals: on an edge that runs along another border, of a side past Recast's four, or without length along its
			// border; and none in a version 1 mesh's tile.
			CHECK(isRefused([](NavMeshData& mesh)
			{
				// Tile 0's +Z edge (vertex 1 to 2, along z = 256) named as its -X portal.
				mesh.Agents[0].Tiles[0].Polygons[6 + 1] = static_cast<uint16_t>(NavMeshPortalFlag | NavMeshPortalMinusX);
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[0].Polygons[6 + 2] = static_cast<uint16_t>(NavMeshPortalFlag | 4);
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				// Vertex 2 moved onto vertex 3's z, both at x = 256: the +X portal from 2 to 3 has no length along its border.
				NavMeshTile& tile = mesh.Agents[0].Tiles[0];
				tile.Vertices[8] = tile.Vertices[11];
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[0].Polygons[6] = static_cast<uint16_t>(NavMeshPortalFlag | NavMeshPortalPlusX);
			}));
			// A version 1 mesh's agent type holds one tile, at (0, 0).
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles.push_back(mesh.Agents[0].Tiles[0]);
			}));
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Agents[0].Tiles[0].X = 1;
			}));
		}

		TEST_CASE("NavMeshData: links outside their tile's neighbourhood, naming no link or past a tile's cap are refused")
		{
			CHECK(IsValid(MakeLinkedMesh()));
			const auto isRefused = [](const std::function<void(NavMeshData&)>& change)
			{
				NavMeshData mesh = MakeLinkedMesh();
				change(mesh);
				const Status status = ValidateNavMeshData(mesh);
				return !status.has_value() && status.error().GetCode() == ErrorCode::Validation;
			};
			// The start lies in its tile by Detour's classifier: the tile's minimum is inside, its maximum outside.
			NavMeshData atMinimum = MakeLinkedMesh();
			FirstLink(atMinimum).Start.x = atMinimum.Agents[0].Tiles[0].BoundsMin.x;
			CHECK(IsValid(atMinimum));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Start.x = mesh.Agents[0].Tiles[0].BoundsMax.x;
			}));
			// The end lies in the tile or one of its eight neighbours, not two tiles away.
			NavMeshData diagonal = MakeLinkedMesh();
			FirstLink(diagonal).End = glm::vec3(GetNavTileBounds(1, 1, 0.25f).Min.x + 1.0f, 0.0f, GetNavTileBounds(1, 1, 0.25f).Min.y + 1.0f);
			CHECK(IsValid(diagonal));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).End.x = GetNavTileBounds(1, 0, 0.25f).Max.x + 1.0f;
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).End.y = std::numeric_limits<float>::quiet_NaN();
			}));
			// Its radius, area and entry of the link table, named at most once in an agent type.
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Radius = MinNavLinkRadius / 2.0f;
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Radius = MaxNavLinkRadius * 2.0f;
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Area = 0;
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Area = static_cast<uint8_t>(mesh.AreaCosts.size() + 1);
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Link = static_cast<uint32_t>(mesh.Links.size());
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				FirstLink(mesh).Link = 1;
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Links[0].Kind.clear();
			}));
			CHECK(isRefused([](NavMeshData& mesh)
			{
				mesh.Links[0].Kind = std::string(MaxNavLinkKindLength + 1, 'k');
			}));
			// A tile's cap of links, and of its vertices with the two ends of each link.
			const auto withLinks = [](size_t links, size_t extraVertices)
			{
				NavMeshData mesh = MakeLinkedMesh();
				NavMeshTile& tile = mesh.Agents[0].Tiles[0];
				const NavMeshTileLink link = tile.Links[0];
				tile.Links.clear();
				mesh.Agents[0].Tiles[2].Links.clear();
				mesh.Links.resize(links, mesh.Links[0]);
				for (size_t index = 0; index < links; ++index)
				{
					NavMeshTileLink copy = link;
					copy.Link = static_cast<uint32_t>(index);
					tile.Links.push_back(copy);
				}
				tile.Vertices.resize(tile.Vertices.size() + 3 * extraVertices, 0);
				return mesh;
			};
			CHECK(IsValid(withLinks(MaxNavMeshTileLinks, 0)));
			CHECK_FALSE(IsValid(withLinks(MaxNavMeshTileLinks + 1, 0)));
			// The square's 4 vertices, then unused ones until the links' ends just fit below NavMeshNullIndex.
			const size_t fitting = NavMeshNullIndex - 4 - 2 * MaxNavMeshTileLinks;
			CHECK(IsValid(withLinks(MaxNavMeshTileLinks, fitting)));
			CHECK_FALSE(IsValid(withLinks(MaxNavMeshTileLinks, fitting + 1)));
			// No link in a version 1 mesh's tile.
			CHECK(IsRefused([](NavMeshData& mesh)
			{
				mesh.Links.push_back(NavMeshLink{ .Entity = UUID(7), .Kind = "Jump" });
				mesh.Agents[0].Tiles[0].Links.push_back(NavMeshTileLink{ .Start = glm::vec3(-1.0f, 1.0f, 4.0f), .End = glm::vec3(0.0f, 1.0f, 4.0f) });
			}));
		}

		// Detour's 32-bit references keep 10 bits for the salt, so an agent type's tile and polygon bits add up to at most 22:
		// 4,160 tiles take 13 bits, so its largest tile holds at most 512 polygons and links (9 bits).
		TEST_CASE("NavMeshData: an agent type past Detour's 22 reference bits is refused with a hint")
		{
			CHECK(IsValid(MakeBlockMesh(true, 512)));
			const Status refused = ValidateNavMeshData(MakeBlockMesh(true, 513));
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			CHECK_FALSE(refused.error().GetHint().empty());
			// Fewer tiles leave more bits to the polygons.
			CHECK(IsValid(MakeBlockMesh(false, 513)));
		}

		// M51 extends the seeds (Docs/Decisions/0070-m51-tiled-navigation.md decision 3B): a payload of one ungridded tile per
		// agent type, one of tiles on the grid with portals and links, and two version 1 sources through ReadNavMeshSource (a
		// hand-made one and FeatureTest's mesh as engine 0.9.0 baked it), each iteration mutating one of them in turn. M73
		// (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 6): the payloads are format 3's, and a third of tiles with
		// passages, polygon passages and a link's passage joins them, with a version 2 source of the linked mesh.
		TEST_CASE("NavMeshData: 10,000 seeded mutations of a payload never crash" * doctest::test_suite(Test::FuzzSuite))
		{
			const std::vector<Buffer> payloads = { SerializeNavMeshPayload(MakeMesh()), SerializeNavMeshPayload(MakeLinkedMesh()),
				SerializeNavMeshPayload(MakePassageMesh()) };
			const Result<Buffer> fixture = FileSystem::ReadFile(Test::GetTestDataPath("Navigation/NavigationV1.navmesh"));
			REQUIRE_MESSAGE(fixture.has_value(), fixture.error().ToString());
			const std::vector<Buffer> sources = { WriteVersion1Source(MakeMesh(), false), *fixture, WriteVersion2Source(MakeLinkedMesh()) };
			for (const Buffer& payload : payloads)
				REQUIRE(DeserializeNavMeshPayload(payload).has_value());
			for (const Buffer& source : sources)
				REQUIRE(ReadNavMeshSource(source).has_value());
			const Test::FuzzRun run = Test::RunFuzzCase(0x4E4D, 10000, [&payloads, &sources](Random& random, uint64_t index)
			{
				const size_t corpus = static_cast<size_t>(index % (payloads.size() + sources.size()));
				Buffer mutated = corpus < payloads.size() ? payloads[corpus] : sources[corpus - payloads.size()];
				Test::MutateBytes(mutated, random);
				// A payload the reader accepts is a valid mesh, which serializes to the bytes it was read from; a version 1 or 2
				// source's mesh writes a source of the newest version that reads back equal.
				const Result<NavMeshData> read = corpus < payloads.size() ? DeserializeNavMeshPayload(mutated) : ReadNavMeshSource(mutated);
				if (!read.has_value())
					return false;
				CHECK(ValidateNavMeshData(*read).has_value());
				if (corpus < payloads.size())
				{
					CHECK(SerializeNavMeshPayload(*read) == mutated);
				}
				else
				{
					const Result<NavMeshData> again = ReadNavMeshSource(WriteNavMeshSource(*read));
					REQUIRE(again.has_value());
					CHECK(again->Agents == read->Agents);
				}
				// Detour builds its mesh from every accepted payload (dtCreateNavMeshData, then the tiles and their joins), and
				// every query runs on it, with and without MinY, without reading outside its arrays or looping (the review of
				// W30.1).
				Result<Scope<NavigationWorld>> world = NavigationWorld::Create(*read);
				REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
				Random queries(index);
				for (size_t agent = 0; agent < (*world)->GetAgentCount(); ++agent)
				{
					const NavMeshAgent& baked = read->Agents[agent];
					if (baked.Tiles.empty())
						continue;
					const NavMeshTile& first = baked.Tiles.front();
					const NavMeshTile& last = baked.Tiles.back();
					const glm::vec3 low = glm::min(first.BoundsMin, last.BoundsMin);
					const glm::vec3 high = glm::max(first.BoundsMax, last.BoundsMax);
					const glm::vec3 center = (low + high) * 0.5f;
					static_cast<void>((*world)->FindPath(agent, low, high, 16));
					static_cast<void>((*world)->FindPath(agent, center, low, 16));
					static_cast<void>((*world)->Raycast(agent, low, high));
					static_cast<void>((*world)->Raycast(agent, center, high));
					static_cast<void>((*world)->FindClosestPoint(agent, center, 1.0f));
					static_cast<void>((*world)->FindRandomPoint(agent, queries));
					static_cast<void>((*world)->FindRandomPointAround(agent, center, 1.0f, queries));
					// M51: every query with MinY too, at the middle of the bounds.
					const NavigationQueryOptions options{ .MinY = center.y };
					static_cast<void>((*world)->FindPath(agent, low, high, 16, options));
					static_cast<void>((*world)->Raycast(agent, center, high, options));
					static_cast<void>((*world)->FindClosestPoint(agent, center, 1.0f, options));
					static_cast<void>((*world)->FindRandomPoint(agent, queries, options));
					static_cast<void>((*world)->FindRandomPointAround(agent, center, 1.0f, queries, options));
					// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 6): the crowd's surface move, with and without MinY,
					// and a path round a cylinder and a box at the bounds' middle.
					static_cast<void>((*world)->MoveAlongSurface(agent, center, high));
					static_cast<void>((*world)->MoveAlongSurface(agent, low, center, options));
					const std::array<NavigationObstacle, 2> obstacles = {
						NavigationObstacle{ .Center = glm::vec2(center.x, center.z), .MinY = low.y - 1.0f, .MaxY = high.y + 1.0f, .Radius = 0.5f },
						NavigationObstacle{ .Shape = NavigationObstacleShape::Box, .Center = glm::vec2(center.x, center.z), .MinY = low.y - 1.0f, .MaxY = high.y + 1.0f, .HalfExtents = glm::vec2(1.0f, 0.5f) }
					};
					static_cast<void>((*world)->FindPath(agent, low, high, 16, NavigationQueryOptions{ .Obstacles = obstacles }));
					for (const NavMeshTile& tile : baked.Tiles)
					{
						for (const NavMeshTileLink& link : tile.Links)
							static_cast<void>((*world)->FindPath(agent, link.Start, link.End, 16));
					}
					for (uint32_t link = 0; link < (*world)->GetLinkCount(); ++link)
						static_cast<void>((*world)->IsLinkConnected(agent, link));
				}
				return true;
			});
			if (Test::IsFuzzSample(run.Range))
				CHECK(run.Counts.Rejected > 0);
		}
	}

}
