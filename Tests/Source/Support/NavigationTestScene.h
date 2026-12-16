#pragma once

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Base.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Entity.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

// The navigation tests' arena (M30, Docs/Decisions/0045-m30-navigation.md; World Tree's brief 1, "How the game will check
// it"): a 20 x 20 m floor whose top is at y = 0, a pillar, a ramp up to a raised platform, a lava channel marked not walkable
// that stops short of the floor's +X edge (so paths go around it), and a costly patch. Shared by the bake input's, the
// builder's, the bake's and the queries' tests.

namespace Engine {

	class AssetManager;
	class Scene;

	namespace Test {

		// The arena's parts, in world space.
		inline constexpr glm::vec3 NavArenaPillarCenter{ -4.0f, 1.5f, 0.0f };
		inline constexpr glm::vec3 NavArenaPillarHalfExtents{ 0.5f, 1.5f, 0.5f };
		inline constexpr glm::vec3 NavArenaPlatformCenter{ 6.0f, 1.0f, 6.0f };
		inline constexpr glm::vec3 NavArenaPlatformHalfExtents{ 3.0f, 1.0f, 3.0f }; // its top at y = 2
		inline constexpr glm::vec3 NavArenaLavaCenter{ -3.0f, 0.0f, -5.0f };
		inline constexpr glm::vec3 NavArenaLavaHalfExtents{ 7.0f, 0.5f, 1.0f }; // x in [-10, 4], z in [-6, -4]
		inline constexpr glm::vec3 NavArenaCostCenter{ 5.0f, 0.0f, -1.0f };
		inline constexpr glm::vec3 NavArenaCostHalfExtents{ 1.0f, 0.5f, 1.0f };
		inline constexpr float NavArenaCost = 10.0f;

		// Fills `scene` with the arena: implicit static box colliders Floor, Pillar, Platform and Ramp (a 6.3 m slab rising
		// 2 m along +X, about 18 degrees, from the floor at x = -3 to the platform's -X edge at x = 3, z in [4.5, 7.5]), the
		// NavModifiers Lava (NotWalkable) and Mud (Cost NavArenaCost), and a Navigation component on an entity "Navigation"
		// with two agent types, "Small" (radius 0.4 m, height 1.8 m) and "Large" (radius 1 m, height 2 m), 0.2 m cells.
		// Returns the Navigation entity.
		Entity AddNavigationArena(Scene& scene);

		// The bake of `scene` with the default project's one layer (CollectNavigationBakeInput, then BuildNavMesh), both
		// required to succeed.
		[[nodiscard]] NavMeshData BakeNavigationScene(const Scene& scene, AssetManager& assets);

		// Whether the XZ point `point` lies inside the XZ footprint of the axis-aligned box at `center` with `halfExtents`,
		// grown by `margin` (negative shrinks it).
		[[nodiscard]] bool IsInsideFootprint(const glm::vec3& point, const glm::vec3& center, const glm::vec3& halfExtents, float margin);

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3B): a hand-made mesh of one agent type, "Grid", on the
		// world grid at `cellSize` metres a cell (a tile NavTileCells cells a side): a flat floor at `height` over the `count`
		// tiles from (firstX, z) along +X, each one square polygon over its whole tile whose -X and +X edges are portals to the
		// tiles beside it when `joined` (borders otherwise), with a detail mesh of its two triangles. Valid within the grid's reach
		// (ValidateNavMeshData is the caller's).
		[[nodiscard]] NavMeshData MakeGriddedTestMesh(int32_t firstX, int32_t z, int32_t count, bool joined, float height = 0.0f, float cellSize = 0.25f);

		// ADR 0079 decision 1, item 1(b): a hand-made mesh of one agent type, "Grid", at 0.25 m cells, whose polygon edges pass
		// the debug draw list's cap: tiles (0, 0) and (1, 0), each covered from its -X, -Z corner by NavLargeMeshSide x
		// NavLargeMeshSide squares of one cell joined across their shared edges (2 x side x (side + 1) distinct edges a tile),
		// and a one-way link baked in the first from NavLargeMeshLinkStart to (6, 0, 3), entry 0 of its link table ("Leap").
		// Valid (ValidateNavMeshData, required).
		inline constexpr uint16_t NavLargeMeshSide = 128;
		inline constexpr size_t NavLargeMeshEdges = 2 * 2 * size_t{ NavLargeMeshSide } * (size_t{ NavLargeMeshSide } + 1);
		inline constexpr glm::vec3 NavLargeMeshLinkStart{ 2.0f, 0.0f, 2.0f };
		[[nodiscard]] NavMeshData MakeLargeTestNavMesh();

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3E): a hand-made mesh of one agent type, "Grid" (radius 0.4 m),
		// at 0.25 m cells: tile (0, 0) covered from its -X, -Z corner by NavWalledGridSide x NavWalledGridSide squares of one
		// cell (32,400 polygons) joined across their shared edges, but for the squares `isWall(column, row)` names, which are
		// joined to nothing (walls). Valid (ValidateNavMeshData, required). GetWalledGridPoint is a square's centre.
		inline constexpr uint16_t NavWalledGridSide = 180;
		[[nodiscard]] NavMeshData MakeWalledGridMesh(const std::function<bool(uint16_t column, uint16_t row)>& isWall);
		[[nodiscard]] glm::vec3 GetWalledGridPoint(float column, float row);

		// M62 (the W62.2 review, finding 4): a hand-made mesh of one agent type, "Grid" (radius 0.4 m), at 0.25 m cells over
		// tiles (0, 0) and (1, 0): NavTwoTileGridSide x NavTwoTileGridSide squares of one cell in each (10,000 polygons a tile),
		// tile 0's against its +X border and tile 1's against its -X border, joined across their shared edges and, across
		// x = 64 m, by portals; but for the squares `isWall(column, row)` names (columns counted from tile 0's first, 0 to
		// 2 x NavTwoTileGridSide - 1), which are joined to nothing. Valid (ValidateNavMeshData, required). GetTwoTileGridPoint
		// is a square's centre.
		inline constexpr uint16_t NavTwoTileGridSide = 100;
		[[nodiscard]] NavMeshData MakeTwoTileGridMesh(const std::function<bool(uint16_t column, uint16_t row)>& isWall);
		[[nodiscard]] glm::vec3 GetTwoTileGridPoint(float column, float row);

		// M51: a ridge of terraces along +X over z in [2, 12] m, terrace i from ledges[i] to ledges[i + 1] with its top
		// NavRidgeStepHeight x i above y = 0, so each ledge is a wall no agent steps up (implicit static boxes Terrace0, ...),
		// under a Navigation component of two agent types, "Goat" (0.35 m radius, 1.2 m tall, 42 degrees, 0.4 m steps) and
		// "Crab" (0.2 m, 0.4 m tall, 30 degrees, 0.2 m steps), at 0.25 m cells (64 m tiles) and 0.1 m cell heights. Returns
		// the Navigation entity.
		inline constexpr float NavRidgeStepHeight = 2.0f;
		Entity AddNavigationRidge(Scene& scene, const std::vector<float>& ledges);

		// A ramp from `from` to `to` (rising along X, at their Z), `halfWidth` metres either side along Z: an implicit static
		// slab 0.2 m thick whose top face runs between them.
		void AddNavigationRamp(Scene& scene, const glm::vec3& from, const glm::vec3& to, float halfWidth);

		// A NavLink entity `name` at `start` whose End reaches `end` (both in world space; the entity is a root), with
		// `link`'s other fields.
		Entity AddNavLink(Scene& scene, std::string_view name, const glm::vec3& start, const glm::vec3& end, NavLinkComponent link);

		// M51: a tide's beach: dry sand over x in [-20, 0] at y = 0 (z in [-10, 10]), and from x = 0 a beach sloping
		// NavBeachSlope degrees down along +X for 20 m, under a HeightBands NavModifier, with a Navigation component of one
		// agent type, "Crab" (0.2 m radius, 0.4 m tall, 30 degrees, 0.2 m steps), at 0.25 m cells and 0.05 m cell heights.
		// Returns the Navigation entity.
		inline constexpr float NavBeachSlope = 10.0f; // degrees
		// A point of the dry sand and one of the wet sand, 10 m down the beach (its surface about 1.76 m below 0).
		inline constexpr float NavBeachDryX = -10.0f;
		inline constexpr float NavBeachWetX = 10.0f;
		Entity AddNavigationBeach(Scene& scene);

		// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md): a hall of rooms with doorways. AddNavigationHall fills
		// `scene` with a floor whose top is at y = 0 over x in [minX, maxX] and z in [-NavHallHalfDepth, NavHallHalfDepth] (an
		// implicit static box "Floor") under a Navigation component of one agent type, "Small" (0.4 m radius, 1.8 m tall, 45
		// degrees, 0.4 m steps), at 0.2 m cells (51.2 m tiles) and 0.1 m cell heights, and returns the Navigation entity.
		// AddNavigationWall adds a wall NavHallWallHalfThickness either side of x = `x`, NavHallWallHeight tall, across the
		// hall's depth but for the doorway from z = `doorMinZ` to `doorMaxZ` (two implicit static boxes, `name`A and `name`B).
		// AddNavPassage adds a root entity `name` at `center` with `passage`, its HalfExtents `halfExtents`.
		inline constexpr float NavHallHalfDepth = 6.0f;
		inline constexpr float NavHallWallHalfThickness = 0.15f;
		inline constexpr float NavHallWallHeight = 3.0f;
		Entity AddNavigationHall(Scene& scene, float minX, float maxX);
		void AddNavigationWall(Scene& scene, std::string_view name, float x, float doorMinZ, float doorMaxZ);
		Entity AddNavPassage(Scene& scene, std::string_view name, const glm::vec3& center, const glm::vec3& halfExtents, NavPassageComponent passage = {});

	}

}
