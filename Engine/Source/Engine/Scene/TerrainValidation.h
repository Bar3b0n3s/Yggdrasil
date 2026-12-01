#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The terrain checks of one scene (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 9): what project.validate
// reports about a scene's Terrains. The codes are appended after PROBE_NOT_BAKED in both of ProjectValidator.cpp's code
// tables (ADR 0028's phase-3 ledger: M26's after M24's at its merge), each with its Tests/Data/Validation/<CODE>/ fixture
// and its row in the game-debugging skill's validation-codes page; the terrain's drawing and its collider behave as each
// code says without reporting it again. Stream T-A. M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3K; ADR 0060's
// phase-10 ledger: both tables after M57's ANIMATION_IK_INVALID and M58's UI_MASK_INVALID) adds TERRAIN_LAYER_UNWEIGHTED and
// TERRAIN_SURFACE_UNUSED (TerrainLayerDiagnosticCodes), and TERRAIN_SPLAT_NOT_RAW covers SplatMap2.

namespace Engine {

	class AssetManager;
	class Scene;

	// Warning, not fixable: a Terrain has no Heightfield, or its Heightfield does not load as one; it draws nothing, and its
	// TerrainCollider makes no body.
	inline constexpr std::string_view TerrainNoHeightfieldCode = "TERRAIN_NO_HEIGHTFIELD";
	// Warning, not fixable: a Terrain's SplatMap is a Texture that is not imported as a data texture (the Texture importer's
	// Usage Linear and Compression None, TerrainComponent.h): its weights are decoded as sRGB colour or blurred by block
	// compression, and terrain.edit cannot paint it.
	inline constexpr std::string_view TerrainSplatNotRawCode = "TERRAIN_SPLAT_NOT_RAW";
	// M54: Warning, not fixable: a Terrain holds layers 5 to 8 but no SplatMap2, which alone weighs them (they never show and
	// no cell takes them), or a SplatMap2 with at most four layers (it weighs nothing).
	inline constexpr std::string_view TerrainLayerUnweightedCode = "TERRAIN_LAYER_UNWEIGHTED";
	// M54: Warning, not fixable: a TerrainLayer names a Surface that no contact can use: the entity has no TerrainCollider, or a
	// splat map is not a raw data texture, so its collider's cells carry no layers (the collider's surface applies everywhere).
	inline constexpr std::string_view TerrainSurfaceUnusedCode = "TERRAIN_SURFACE_UNUSED";
	// M54: the codes above that M54 adds, in their table order (ProjectValidatorTests' count line).
	inline constexpr std::array<std::string_view, 2> TerrainLayerDiagnosticCodes = { TerrainLayerUnweightedCode, TerrainSurfaceUnusedCode };

	// One terrain validation finding.
	struct TerrainSceneIssue
	{
		std::string Code{}; // one of the codes above
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};           // the Terrain's entity
		std::string Component{}; // "Terrain"
		std::string Field{};     // "Heightfield", "SplatMap", M54's "SplatMap2" or "Layers"
		std::string Message{};
		std::string Hint{};

		bool operator==(const TerrainSceneIssue&) const = default;
	};

	// The terrain checks over `scene` (effectively enabled entities with a Terrain, canonical order; an entity's
	// TERRAIN_NO_HEIGHTFIELD, then TERRAIN_SPLAT_NOT_RAW for SplatMap and SplatMap2, then M54's TERRAIN_LAYER_UNWEIGHTED and
	// TERRAIN_SURFACE_UNUSED):
	//   - TERRAIN_NO_HEIGHTFIELD for a null Heightfield, or one that does not load through `assets` as a Heightfield (a missing
	//     or mistyped asset is also the asset checks' ASSET_MISSING or ASSET_TYPE_MISMATCH).
	//   - TERRAIN_SPLAT_NOT_RAW for a SplatMap that is a registered Texture whose .meta is not the Texture importer's with Usage
	//     Linear and Compression None (a glTF's texture sub-asset included; a .meta without Compression reads as Auto). A null
	//     SplatMap, one that is not a Texture (ASSET_MISSING, ASSET_TYPE_MISMATCH) and a built-in texture (procedural, never
	//     imported) are not checked. M54: SplatMap2 alike (Field "SplatMap2").
	//   - M54: TERRAIN_LAYER_UNWEIGHTED (Field "Layers") for more than four Layers and a null SplatMap2, or (Field
	//     "SplatMap2") a SplatMap2 with at most four Layers.
	//   - M54: TERRAIN_SURFACE_UNUSED (Field "Layers") when a layer names a Surface but the entity has no TerrainCollider, or
	//     a SplatMap or SplatMap2 is a texture TERRAIN_SPLAT_NOT_RAW reports; one finding a Terrain, naming the named layers.
	//     A named layer past the fourth on a Terrain without SplatMap2 is TERRAIN_LAYER_UNWEIGHTED's alone.
	// Pure function of its inputs otherwise; main thread.
	[[nodiscard]] std::vector<TerrainSceneIssue> FindTerrainSceneIssues(const Scene& scene, AssetManager& assets);

}
