#include "TestsPCH.h"

#include "Engine/Asset/NavMeshPassages.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <vector>

// Passages in the navigation bake (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decisions 3C and 3J items 2 and 3):
// the colouring of a tile's passages and the assignment of its coloured polygons, pure functions the builder calls (its
// cases over Recast are NavMeshBuilderPassageTests.cpp's).

namespace Engine {

	namespace {

		// An axis-aligned passage box of `entity` from (minX, minZ) to (maxX, maxZ), 0 to 2 m high, corners going around as
		// NavBakeModifier's (+X +Z, +X -Z, -X -Z, -X +Z).
		NavMeshPassage MakePassage(uint64_t entity, float minX, float minZ, float maxX, float maxZ)
		{
			return NavMeshPassage{ .Entity = UUID(entity),
				.Corners = { glm::vec2(maxX, maxZ), glm::vec2(maxX, minZ), glm::vec2(minX, minZ), glm::vec2(minX, maxZ) },
				.MinY = 0.0f,
				.MaxY = 2.0f };
		}

	}

	TEST_SUITE("Asset")
	{
		// Greedy in UUID order: each passage takes the highest ids its touching predecessors (boxes grown by a cell) leave, from
		// 62 down to the lowest free id; a banded passage takes two; a passage that does not meet the tile none.
		TEST_CASE("NavMeshPassages: touching passages take different colours in UUID order, counting down from the free area ids")
		{
			// 0.25 m cells over a tile and its border from (0, 0) to (10, 10).
			const NavPassageColourRequest request{ .Min = glm::vec2(0.0f), .Max = glm::vec2(10.0f), .CellSize = 0.25f, .LowestFreeArea = 5 };
			const std::vector<NavMeshPassage> passages = {
				MakePassage(1, 1.0f, 1.0f, 2.0f, 2.0f),     // A
				MakePassage(2, 2.4f, 1.0f, 3.0f, 2.0f),     // B: 0.4 m from A, within two cells
				MakePassage(3, 6.0f, 6.0f, 7.0f, 7.0f),     // C: far from both
				MakePassage(4, 20.0f, 20.0f, 21.0f, 21.0f), // D: off the tile
				MakePassage(5, 1.0f, 2.2f, 3.0f, 3.0f),     // E: banded, touching A and B
				MakePassage(6, 7.6f, 6.0f, 8.0f, 7.0f),     // F: 0.6 m from C, more than two cells
				MakePassage(9, 10.0f, 4.0f, 11.0f, 5.0f),   // G: touching only the tile's +X edge
			};
			const std::vector<uint8_t> banded = { 0, 0, 0, 0, 1, 0, 0 };
			const Result<std::vector<NavPassageColour>> colours = ColourNavPassages(request, passages, banded);
			REQUIRE_MESSAGE(colours.has_value(), colours.error().ToString());
			REQUIRE(colours->size() == passages.size());
			CHECK((*colours)[0] == NavPassageColour{ .Even = 62, .Odd = 62 });
			CHECK((*colours)[1] == NavPassageColour{ .Even = 61, .Odd = 61 });
			CHECK((*colours)[2] == NavPassageColour{ .Even = 62, .Odd = 62 });
			CHECK_FALSE((*colours)[3].IsColoured());
			CHECK((*colours)[4] == NavPassageColour{ .Even = 60, .Odd = 59 });
			CHECK((*colours)[5] == NavPassageColour{ .Even = 62, .Odd = 62 });
			// A passage that only touches the tile's border meets it.
			CHECK((*colours)[6] == NavPassageColour{ .Even = 62, .Odd = 62 });
			// The colours never go below the lowest free id: here 61 and 62
			// are left, and the banded passage needs two more than its touching predecessors leave.
			NavPassageColourRequest tight = request;
			tight.LowestFreeArea = 61;
			const std::vector<NavMeshPassage> three = { passages[0], passages[1], passages[4] };
			const Result<std::vector<NavPassageColour>> refused = ColourNavPassages(tight, three, std::vector<uint8_t>{ 0, 0, 1 });
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			for (const NavMeshPassage& passage : three)
				CHECK(refused.error().GetMessageText().contains(passage.Entity.ToString()));
			const Result<std::vector<NavPassageColour>> two = ColourNavPassages(tight, std::vector<NavMeshPassage>{ passages[0], passages[1] }, std::vector<uint8_t>{ 0, 0 });
			REQUIRE(two.has_value());
			CHECK((*two)[1] == NavPassageColour{ .Even = 61, .Odd = 61 });
			// Yawed boxes touch by their own edges: a box turned 45 degrees whose corner reaches a cell of A's edge.
			const NavMeshPassage turned{ .Entity = UUID(7),
				.Corners = { glm::vec2(3.0f, 1.5f), glm::vec2(2.5f, 1.0f), glm::vec2(2.2f, 1.5f), glm::vec2(2.5f, 2.0f) },
				.MinY = 0.0f,
				.MaxY = 2.0f };
			CHECK(DoNavBoxesOverlap(turned.Corners, passages[0].Corners, 0.25f));
			CHECK_FALSE(DoNavBoxesOverlap(turned.Corners, passages[0].Corners, 0.0f));
			CHECK(DoNavBoxesOverlap(passages[0].Corners, MakePassage(8, 2.0f, 2.0f, 3.0f, 3.0f).Corners));
		}

		// A coloured polygon's centroid inside a box of its colour goes to that passage; outside every such box, to the nearest
		// (ties to the lower UUID); other polygons keep their areas, with no passage.
		TEST_CASE("NavMeshPassages: a coloured polygon goes to the passage whose box holds its centroid, else to the nearest box")
		{
			const std::vector<NavMeshPassage> passages = {
				MakePassage(10, 0.0f, 0.0f, 1.0f, 1.0f), // A, colour 62, cost 1
				MakePassage(11, 0.0f, 3.0f, 1.0f, 4.0f), // B, colour 61, cost area 2
				MakePassage(12, 6.0f, 0.0f, 7.0f, 1.0f), // C, colour 62 (not touching A), cost area 3
			};
			const std::vector<NavPassageColour> colours = { { .Even = 62, .Odd = 62 }, { .Even = 61, .Odd = 61 }, { .Even = 62, .Odd = 62 } };
			const std::vector<uint8_t> passageAreas = { NavMeshWalkableArea, 2, 3 };
			const std::vector<uint8_t> areas = { 62, 62, 62, 61, NavMeshWalkableArea, 1, 62, 62 };
			const std::vector<glm::vec2> centroids = {
				glm::vec2(0.5f, 0.5f), // inside A
				glm::vec2(6.5f, 0.5f), // inside C
				glm::vec2(5.5f, 0.5f), // outside both, nearer C
				glm::vec2(1.2f, 3.5f), // outside B, its only box of colour 61
				glm::vec2(0.5f, 0.5f), // walkable, inside A's box: no passage
				glm::vec2(0.5f, 3.5f), // a cost area: no passage
				glm::vec2(3.5f, 0.5f), // equally far from A and C: the lower UUID's
				glm::vec2(1.0f, 0.5f), // on A's edge: the nearest box at distance 0
			};
			const NavPassageAssignment assignment = AssignNavPassagePolygons(areas, centroids, colours, passages, passageAreas);
			CHECK(assignment.Passages == std::vector<uint16_t>{ 1, 3, 3, 2, 0, 0, 1, 1 });
			CHECK(assignment.Areas == std::vector<uint8_t>{ NavMeshWalkableArea, 3, 3, 2, NavMeshWalkableArea, 1, NavMeshWalkableArea, NavMeshWalkableArea });
			// A banded passage's Odd colour goes to it as its Even one does.
			const std::vector<NavPassageColour> banded = { { .Even = 62, .Odd = 60 }, { .Even = 61, .Odd = 61 }, { .Even = 0, .Odd = 0 } };
			const NavPassageAssignment odd = AssignNavPassagePolygons(std::vector<uint8_t>{ 60, 62 }, std::vector<glm::vec2>{ glm::vec2(0.5f), glm::vec2(6.5f, 0.5f) },
				banded, passages, passageAreas);
			CHECK(odd.Passages == std::vector<uint16_t>{ 1, 1 });
			CHECK(IsInsideNavBox(passages[0].Corners, glm::vec2(0.5f)));
			CHECK_FALSE(IsInsideNavBox(passages[0].Corners, glm::vec2(1.5f, 0.5f)));
		}
	}

}
