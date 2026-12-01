#pragma once

#include "EditorCore/OpenSceneId.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

// Terrain sculpting and painting (M26, C26.1, C-TERR-EDIT; Docs/Decisions/0037-m26-contract.md decision 23): the one
// implementation of a terrain stroke, which terrain.edit and the editor's sculpt and paint tool (a tool of its own,
// Editor/Tools/TerrainBrush, that SceneViewportPanel only calls; ADR 0028's phase-3 ledger) both run, so a stroke through
// terrain.edit is byte-identical to the same stroke made in the editor (the acceptance): the editor's tool collects the
// cursor's points along the terrain (a ray through the output mapping onto the surface, SampleTerrainHeight) into one stroke
// and queues terrain.edit {points} with them once per mouse release, so EditTerrain runs once for it, exactly as for an
// agent's call.
//   - The brush: each point of the stroke, in order, is one dab of radius Radius (metres in the terrain's local XZ plane)
//     with the falloff w(d) = (1 - (d / Radius)^2)^2 inside it (0 outside) at a sample's or texel's local distance d,
//     scaled by Strength; IEEE-exact operations only, every sample rounded to nearest (ties to even) and clamped, so the
//     result is identical in every configuration.
//   - Sculpt (the heightfield): Raise adds and Lower subtracts Strength * w metres; Flatten moves towards Height metres by
//     Strength * w of the difference; Smooth moves towards the mean of the sample's 3 x 3 neighbourhood (clamped at the edges)
//     by Strength * w, every dab reading the samples as the previous dab left them. Metres convert to samples by
//     MaxHeightfieldSample / HeightScale.
//   - Hole and Fill (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3C; the heightfield's holes): each dab
//     marks (Hole) or clears (Fill) every sample strictly within Radius of it (where the falloff is above 0), whatever
//     Strength; the heights stay. A heightfield left without a hole has its Holes emptied, so its source is written as
//     version 1 again (HeightfieldData.h). The brushes reach a hole's ground (TerrainHoles::Ignore), so a Fill dab can be
//     placed on it.
//   - Paint (the splat maps, RGBA8: SplatMap's red to alpha layers 0 to 3 and, M54 (decision 3G), SplatMap2's layers 4 to
//     7): the stroke's Layer's weight moves towards 255 by Strength * w of its distance, and the other seven are scaled so
//     the eight keep their sum at 255 (a texel whose others are all 0 takes the rest), so the weights stay normalized. A
//     terrain without a SplatMap gets one at its first paint: `<heightfield's folder>/<heightfield's stem>.<entity
//     id>.splat.png` (the Terrain's entity id, 16 lowercase hexadecimal digits, so terrains that share a heightfield never
//     share a splat map; when that file exists already, as after a scene was copied with its ids, the first free
//     `<stem>.<entity id>-<n>.splat.png` from n = 2: an existing file is never overwritten), the heightfield's Resolution - 1
//     texels a side, layer 0 everywhere, imported as a data texture (Usage Linear and Compression None in its .meta, so it
//     samples as RGBA8Unorm: TerrainComponent.h) and assigned to the Terrain in the same edit. M54: a terrain without a
//     SplatMap2 gets one at its first paint of a layer from 4: `<stem>.<entity id>.splat2.png` beside the first map's name
//     (the first free `-<n>` likewise), the first map's size, every weight 0, a data texture assigned in the same edit (made
//     with the first map when the terrain has neither). A stroke of a layer below 4 on a terrain without SplatMap2 paints the
//     first map alone, byte for byte as before M54; a SplatMap2 of another size than SplatMap's is refused.
//   - The edit: the heightfield's `.heightfield` source (WriteHeightfieldSource) or the splat maps' PNG sources (RGBA8 PNGs,
//     Graphics/Image's encoder, deterministic; each map the stroke changed or made) are rewritten and reimported, and one
//     undo step ("Sculpt Terrain" for Raise, Lower, Smooth, Flatten, Hole and Fill, or "Paint Terrain") restores the previous
//     bytes (and the Terrain's SplatMap and SplatMap2 when the paint made them) and reimports. No run-time edits: only edit
//     scenes (a kept limit, Backlog §6).
//
// Frozen by the M26 contract C26.1; stream T-E implements it. M54 appends the Hole and Fill tools (decision 3C) and paints the
// second splat map (decision 3G: ApplyTerrainPaint's second map, TerrainEditResult's SplatMap2 and CreatedSplatMap2),
// reviewed as changes to a frozen interface.

namespace Engine {

	class EditorContext;

	// The tools of terrain.edit and the editor's terrain tool (registry enum "TerrainTool", TerrainMethods.h).
	enum class TerrainTool : uint8_t
	{
		Raise,
		Lower,
		Smooth,
		Flatten,
		Paint,
		Hole, // M54: marks the samples under the brush as holes
		Fill, // M54: clears them
	};

	// One stroke (see the file comment).
	struct TerrainStroke
	{
		TerrainTool Tool = TerrainTool::Raise;
		std::vector<glm::vec2> Points{}; // the dabs' centres in the terrain's local XZ plane, metres, in order; 1 to 4,096
		float Radius = 2.0f;             // metres, (0, 1000]
		float Strength = 0.5f;           // [0, 1]
		float Height = 0.0f;             // Flatten's target, metres above the terrain's origin, [0, HeightScale]
		uint32_t Layer = 0;              // Paint's layer, below MaxTerrainLayers
	};

	// An RGBA8 splat map's texels, row 0 first (the PNG's top row: the terrain's +Z rows from 0).
	struct TerrainSplatImage
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		std::vector<uint8_t> Texels{}; // Width * Height * 4
	};

	// Sculpts `heightfield` by `stroke` (Raise, Lower, Smooth, Flatten, or M54's Hole and Fill on its holes; not Paint,
	// asserted) for a terrain of `extent`. Pure.
	void ApplyTerrainSculpt(HeightfieldData& heightfield, const TerrainExtent& extent, const TerrainStroke& stroke);

	// Paints `splat` (layers 0 to 3) and, M54, `splat2` (layers 4 to 7) by `stroke` (Paint; asserted) for a terrain of
	// `extent`: texel (x, y) of a W x H map covers the local point ((x + 0.5) Size.x / W, (y + 0.5) Size.y / H). An empty
	// `splat2` (0 x 0) is a terrain without a second map, whose stroke's layer is below 4 (asserted) and whose `splat` is
	// painted as before M54; otherwise `splat2` has `splat`'s size (asserted) and the two texels at a point hold the eight
	// weights. Pure.
	void ApplyTerrainPaint(TerrainSplatImage& splat, TerrainSplatImage& splat2, const TerrainExtent& extent, const TerrainStroke& stroke);

	// What EditTerrain wrote.
	struct TerrainEditResult
	{
		std::string Path{};            // the heightfield's source, or the first splat map's, project-relative (a paint names the
									   // first map whether or not the stroke changed it; SplatMap2 names the second when written)
		bool CreatedSplatMap = false;  // the paint made the terrain's splat map
		uint32_t Changed = 0;          // samples or texels whose value changed (M54: a sample whose height or hole changed, a
									   // texel whose weight in either splat map changed)
		std::string SplatMap2{};       // M54: the second splat map's source when the paint rewrote or made it, else empty
		bool CreatedSplatMap2 = false; // M54: the paint made the terrain's second splat map
	};

	// Applies `stroke` to the Terrain of `entity` in the open edit scene `scene` and records its undo step (see the file
	// comment). Errors: NotFound for an unknown scene or entity, or a heightfield (or splat map) whose source is not in the
	// project; InvalidArgument for an entity without a Terrain, a stroke outside its ranges, a Paint of a splat map not
	// imported as Usage Linear and Compression None (TERRAIN_SPLAT_NOT_RAW's case, the hint naming asset.setImportSettings),
	// or (M54) of a SplatMap2 whose size is not SplatMap's, or of a terrain with a SplatMap2 and no SplatMap (which would make
	// a first map of layer 0 beside the second's weights); InvalidState for the play scene;
	// those of the write (Io) and the reimport (ImportFailed), after which the source is restored.
	[[nodiscard]] Result<TerrainEditResult> EditTerrain(EditorContext& editor, OpenSceneId scene, UUID entity, const TerrainStroke& stroke);

}
