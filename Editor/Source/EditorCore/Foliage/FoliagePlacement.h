#pragma once

#include "EditorCore/Terrain/TerrainEditing.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Foliage placement (M49, Docs/Decisions/0068-m49-scatter.md decision 3C; Architecture §6.14): the one rule by which
// foliage.edit's tools place, thin and snap a layer's instances (Asset/FoliageData.h) from its rules (FoliageLayer,
// Scene/Components/FoliageComponent.h) and the terrain under it. Edit-time only (no run-time foliage edits, Backlog §6), but
// exact: IEEE-exact operations in double, sqrt, DetMath's sine and cosine and seeded XXH64, so a stroke places the same bytes
// in every configuration (the committed checksum of "FoliagePlacement: a stroke places the same instances in every
// configuration", in the Debug and Release unit runs).
//   - The terrain (SampleFoliageTerrain, the one function M54 extends to Terrain 2's eight layers): the surface's height and
//     normal (Asset/TerrainGeometry.h) and the terrain layers' weights at a local point, the splat maps' texels sampled
//     bilinearly with clamped edges (texel (x, y) of a W x H map centred at ((x + 0.5) Size.x / W, (y + 0.5) Size.y / H), its
//     channels over 255), the layers past the Terrain's LayerCount weighing nothing, the weights over their sum, and layer 0
//     alone without a splat map or where they sum to 0, as the terrain's shader weighs them. M54: the maps are SplatMap and
//     SplatMap2 (eight layers), and a point over a hole has no surface (SampleTerrainHeight's rule): nothing is placed there,
//     and Snap leaves an instance over one where it stands, as one off the terrain.
//   - The density at a point: the sum of each terrain layer's weight times the layer's LayerDensities entry (a missing entry
//     0), clamped to [0, 1]; 0 where the slope (the angle between the surface normal and the terrain's up) is outside
//     [MinSlope, MaxSlope] or the surface's height is outside [MinHeight, MaxHeight].
//   - The grid: cell (i, j) of Spacing metres, i in [0, ceil(Size.x / Spacing)) and j likewise, holds one candidate at
//     ((i + u) Spacing, (j + v) Spacing), u and v from its hash (XXH64 of Seed, the layer's index, i and j); it is kept when
//     the hash's keep draw is below density x Strength. A kept candidate stands at the surface less SinkDepth; its yaw (a turn
//     of the hash's yaw draw times a full turn, when RandomYaw) and its scale (MinScale plus the scale draw times MaxScale -
//     MinScale) come from a second hash, and its tilt turns the up axis by the shortest arc onto the direction
//     normalize(up + AlignToNormal (normal - up)). Rotation is tilt x yaw.
//   - Fill makes the layer's instances every grid cell's kept candidate (replacing what it held, so the same rules fill the
//     same bytes); Paint adds the kept candidates that lie inside a dab and whose grid cell (the cell of the candidate's
//     stored base) holds no instance of the layer yet (an instance occupies the cell its stored base lies in), so painting
//     twice adds nothing; Place adds one instance at each point (on the surface less
//     SinkDepth, its yaw and scale from the hash of the point's bits, no density test; a point off the terrain is refused);
//     Erase removes the layer's instances inside a dab whose own hash's draw is below Strength (Strength 1 erases them all);
//     Snap puts the instances inside a dab (or every instance without points) back on the surface less SinkDepth, re-tilted
//     by AlignToNormal with their yaw kept when their up axis strays more than 1e-3 from the lean the surface gives (past the
//     rotation's int16 rounding, so snapping an unchanged surface rewrites no byte; instances off the terrain stay as they
//     are); Clear removes every instance of the layer. A dab is a disc of Radius metres about a point in the terrain's local XZ plane.
//   - The result is canonical (Asset/FoliageData.h's order), whatever the order of the dabs.

namespace Engine {

	// The tools of foliage.edit and the editor's foliage brush (registry enum "FoliageTool", FoliageMethods.h).
	enum class FoliageTool : uint8_t
	{
		Fill,
		Paint,
		Place,
		Erase,
		Snap,
		Clear
	};

	// The most grid cells one stroke visits (Fill's whole grid, or Paint's cells under its dabs): 2^24, a 4 km terrain at a
	// 1 m Spacing. A stroke past it is refused, naming Spacing. Erase and Snap test each instance against the dabs near it
	// alone, and at most this many such tests.
	inline constexpr uint64_t MaxFoliageStrokeCandidates = 16777216;
	// The smallest brush radius, in metres (foliage.edit's `radius` minimum; EditFoliage refuses less). A dab of a smaller
	// radius reaches nothing in ApplyFoliageStroke, so every dab bucket index stays far inside int64's range.
	inline constexpr float MinFoliageBrushRadius = 0.001f;

	// The terrain a layer grows on: its heightfield, its extent, its layer count and its splat maps (map m weighs terrain
	// layers 4m to 4m + 3: SplatMap, then M54's SplatMap2, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3G). Views
	// of the caller's data for the call only.
	struct FoliageTerrainInputs
	{
		const HeightfieldData* Heightfield = nullptr; // required: passes ValidateHeightfieldData
		TerrainExtent Extent{};
		uint32_t LayerCount = 0;                        // the Terrain's Layers (0 masks every layer, so layer 0 alone)
		std::span<const TerrainSplatImage> SplatMaps{}; // RGBA8; empty: layer 0 alone
	};

	// The terrain at one local point.
	struct FoliageTerrainSample
	{
		float Height = 0.0f;                            // metres above the terrain's origin
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };           // unit, local space
		std::array<double, MaxTerrainLayers> Weights{}; // per terrain layer, summing to 1
	};

	// The terrain at the local point `local` (x, z), or nullopt outside [0, Size.x] x [0, Size.y]. Pure.
	[[nodiscard]] std::optional<FoliageTerrainSample> SampleFoliageTerrain(const FoliageTerrainInputs& terrain, glm::vec2 local);

	// The density `layer` grows at in `sample` (the file comment). Pure.
	[[nodiscard]] double GetFoliageDensity(const FoliageLayer& layer, const FoliageTerrainSample& sample);

	// One stroke of a layer (see the file comment).
	struct FoliageStroke
	{
		FoliageTool Tool = FoliageTool::Fill;
		uint32_t Layer = 0;              // the Foliage's layer, below its Layers' count
		std::vector<glm::vec2> Points{}; // the dabs' centres (Place's points) in the terrain's local XZ plane, metres, in order
		float Radius = 4.0f;             // metres, (0, 1000]
		float Strength = 1.0f;           // [0, 1]
	};

	// What a stroke changed in its layer: instances it added and removed (by value: Fill over an equal fill changes nothing),
	// and Snap's instances whose bytes it changed.
	struct FoliageStrokeCounts
	{
		uint32_t Added = 0;
		uint32_t Removed = 0;
		uint32_t Moved = 0;
	};

	// Applies `stroke` to `instances` (the layer's instances in canonical order, left canonical), placing by `layer`'s rules on
	// `terrain`, the layer holding at most `maxInstances` (MaxFoliageInstances less the other layers' instances). Pure. Errors,
	// each leaving `instances` unchanged: InvalidArgument for a stroke past MaxFoliageStrokeCandidates grid cells or dab tests
	// (naming Spacing), for a Fill, Paint or Place whose instances pass `maxInstances` (refused at the first one past it) and,
	// for Place, a point off the terrain (located at /points/<i>).
	[[nodiscard]] Result<FoliageStrokeCounts> ApplyFoliageStroke(std::vector<FoliageInstance>& instances, const FoliageLayer& layer,
		const FoliageTerrainInputs& terrain, const FoliageStroke& stroke, size_t maxInstances = MaxFoliageInstances);

}
