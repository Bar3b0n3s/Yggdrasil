#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The foliage checks of one scene (M49, Docs/Decisions/0068-m49-scatter.md decision 3I): what project.validate reports about
// a scene's Foliage components. The two codes are appended to both of ProjectValidator.cpp's code tables after phase 8's
// PHYSICS_BUOYANCY_INVALID and the earlier phase 9 landers' (M50's three, M51's one; phase 9's ledger), each with its
// Tests/Data/Validation/<CODE>/ fixture and its row in the game-debugging skill's validation-codes page. Neither is fixable:
// the engine draws and collides as each code says without reporting it again.

namespace Engine {

	class AssetManager;
	class Scene;

	// Warning: a Foliage's instances hold a layer the component does not define (its asset layer index at or past Layers), or
	// one whose Mesh is null; those instances draw and collide nothing.
	inline constexpr std::string_view FoliageInvalidCode = "FOLIAGE_INVALID";
	// Warning: a Foliage layer's instances stand outside the terrain's extent, or more than FoliageSurfaceTolerance off its
	// surface less the layer's SinkDepth (a resculpt left them where they were); foliage.edit {tool: Snap} puts them back.
	inline constexpr std::string_view FoliageOffTerrainCode = "FOLIAGE_OFF_TERRAIN";
	// The foliage codes, an array of their own (phase 9's ledger; M36's and M37's pattern).
	inline constexpr std::array<std::string_view, 2> FoliageDiagnosticCodes = { FoliageInvalidCode, FoliageOffTerrainCode };

	// How far an instance's base may stand off its surface less SinkDepth, in metres: 1 cm.
	inline constexpr float FoliageSurfaceTolerance = 0.01f;

	// One foliage validation finding.
	struct FoliageSceneIssue
	{
		std::string Code{}; // one of FoliageDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{}; // the Foliage's entity
		std::string Component{ "Foliage" };
		std::string Field{}; // "Layers" or "Instances"
		std::string Message{};
		std::string Hint{};

		bool operator==(const FoliageSceneIssue&) const = default;
	};

	// The foliage checks over `scene` (effectively enabled entities with a Foliage whose Instances load through `assets` as
	// Foliage, canonical order; at most one finding of each code an entity, its FOLIAGE_INVALID before its
	// FOLIAGE_OFF_TERRAIN, since the validator keeps one diagnostic a site):
	//   - FOLIAGE_INVALID (Foliage.Layers): naming, in layer order, each asset layer that holds instances and is past the
	//     component's Layers or has a null Mesh, with its instance count;
	//   - FOLIAGE_OFF_TERRAIN (Foliage.Instances): counting, per component layer in layer order, the instances that stand
	//     outside the Terrain's [0, Size.x] x [0, Size.y] or more than FoliageSurfaceTolerance off SampleTerrainHeight less
	//     the layer's SinkDepth; checked only when the Terrain's Heightfield loads (TERRAIN_NO_HEIGHTFIELD otherwise).
	// Instances that do not load (ASSET_MISSING, ASSET_TYPE_MISMATCH) are not checked. Pure function of its inputs otherwise;
	// main thread.
	[[nodiscard]] std::vector<FoliageSceneIssue> FindFoliageIssues(const Scene& scene, AssetManager& assets);

}
