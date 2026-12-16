#pragma once

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// Passages in the navigation bake (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decisions 3C and 3J items 2 to 4):
// the pure steps by which the non-carving bake (EditorCore/Navigation/NavMeshBuilder.h) keeps every polygon inside one
// NavPassage's box, so a closed door walls its doorway and not a slab of each room beside it. Frozen for the carving extra
// (phase 16, ADR 0091), so a rebake keeps its passage indices; a carving agent type's tiles carry per-tile (area, passage)
// classes instead and call neither.
//   - The colouring (ColourNavPassages): per tile, after the Cost boxes, every passage box meeting the tile and its border is
//     marked with a temporary colour area. Recast never merges regions, so polygons, across areas, so no polygon straddles a
//     box's edge; passages whose boxes, grown by one cell, touch take different colours, greedily in UUID order (the mesh's
//     passage table order), counting down from NavPassageHighestColourArea (62), above every cost and band area (which count
//     up from 1), and the two never meet. A passage inside a HeightBands box takes one colour per band parity, so its
//     polygons split by band as the band areas' do.
//   - The assignment (AssignNavPassagePolygons): after the polygons are built, each polygon of a colour goes to the passage
//     of that colour whose box holds its centroid in XZ (the mean of its vertices), else to the nearest such box (ties by
//     UUID); its final area is that passage's cost area (NavMeshWalkableArea at cost 1). Other polygons keep theirs.
// IEEE arithmetic and square roots only (no transcendental), so every configuration colours and assigns alike.

namespace Engine {

	// The highest area id a passage colour takes; colours count down from it (decision 3J item 4).
	inline constexpr uint8_t NavPassageHighestColourArea = 62;

	// A passage's colours in one tile: the area the bake marks its spans with (Even, and Odd for its spans in a HeightBands
	// box's odd bands; Odd equals Even for a passage meeting no HeightBands box). Both 0 for a passage that does not meet the
	// tile.
	struct NavPassageColour
	{
		uint8_t Even = 0;
		uint8_t Odd = 0;

		[[nodiscard]] bool IsColoured() const { return Even != 0; }

		bool operator==(const NavPassageColour&) const = default;
	};

	// What ColourNavPassages colours: the tile's heightfield in XZ (the tile and its border), the bake's cell size and the
	// lowest area id the mesh's costs and bands leave free (their count + 1).
	struct NavPassageColourRequest
	{
		glm::vec2 Min{ 0.0f }; // (x, z)
		glm::vec2 Max{ 0.0f };
		float CellSize = 0.2f;
		uint8_t LowestFreeArea = 1; // at least 1 (asserted)
	};

	// Whether the boxes `a` and `b` (corners going around, in XZ), each grown by `grow` metres along its own two axes, overlap
	// or touch: separating axes of the two quads (their edges' normals), so a shared edge or corner counts. Pure.
	[[nodiscard]] bool DoNavBoxesOverlap(const std::array<glm::vec2, 4>& a, const std::array<glm::vec2, 4>& b, float grow = 0.0f);

	// Whether `point` lies inside the convex quad `corners` (going around it), by the crossing rule rcMarkConvexPolyArea
	// applies to a column's centre. Pure.
	[[nodiscard]] bool IsInsideNavBox(const std::array<glm::vec2, 4>& corners, glm::vec2 point);

	// The colours of `passages` (the mesh's passage table, sorted by UUID) in the tile of `request` (see the file comment):
	// one per passage, both 0 for a passage whose box does not meet the tile's heightfield (`request.Min` to `request.Max`).
	// `banded` holds, per passage, whether its box meets a HeightBands box (1) or not (0), so it takes two colours. Pure.
	// Errors: Validation when the passages meeting the tile need area ids below `request.LowestFreeArea`, naming them by
	// entity (the bake adds the tile and the hint).
	[[nodiscard]] Result<std::vector<NavPassageColour>> ColourNavPassages(const NavPassageColourRequest& request, std::span<const NavMeshPassage> passages,
		std::span<const uint8_t> banded);

	// The polygons' passages and final areas (NavMeshTile::PolygonPassages and Areas) from the bake's colouring.
	struct NavPassageAssignment
	{
		std::vector<uint16_t> Passages{}; // per polygon: 0 none, else 1 + the passage's index
		std::vector<uint8_t> Areas{};     // per polygon: its final area
	};

	// The assignment of a tile's polygons (see the file comment): `areas` and `centroids` per polygon (its area after
	// rcBuildPolyMesh, a colour or not, and the mean of its vertices in XZ); `colours` and `passageAreas` per passage of
	// `passages` (ColourNavPassages' result, and each passage's cost area). A polygon whose area no passage's colour names
	// keeps it, with no passage. Pure; the spans' sizes agree (asserted).
	[[nodiscard]] NavPassageAssignment AssignNavPassagePolygons(std::span<const uint8_t> areas, std::span<const glm::vec2> centroids,
		std::span<const NavPassageColour> colours, std::span<const NavMeshPassage> passages, std::span<const uint8_t> passageAreas);

}
