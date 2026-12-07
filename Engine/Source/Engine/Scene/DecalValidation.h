#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The decal check of one scene (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3H): what project.validate reports
// about a scene's Decal and DecalSet components. The code is appended to both of ProjectValidator.cpp's code tables after
// M58's TERRAIN_SURFACE_UNUSED (ADR 0060's phase 11 ledger: after M62's NAV_AGENT_INVALID and M60's
// RENDER_CAMERA_LENS_IGNORED at the merge), with its Tests/Data/Validation/RENDER_DECAL_INVALID/ fixture and its row in the
// game-debugging skill's validation-codes page. Not fixable: which material a decal should project is the author's choice.
// The fade pairs' order and the keys' order and count are the registration's rules (refused when written).

namespace Engine {

	class Scene;

	// Warning: a Decal or DecalSet without a Material (it draws nothing), or a scene whose decals name more than
	// MaxDecalMaterials materials (a view draws the decals of at most that many at once; the later materials' are dropped).
	inline constexpr std::string_view RenderDecalInvalidCode = "RENDER_DECAL_INVALID";
	// The codes, an array of their own (ADR 0060's phase 11 ledger; M36's and M37's pattern).
	inline constexpr std::array<std::string_view, 1> DecalDiagnosticCodes = { RenderDecalInvalidCode };

	// One decal validation finding.
	struct DecalSceneIssue
	{
		std::string Code{}; // one of DecalDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};
		std::string Component{}; // "Decal" or "DecalSet"
		std::string Field{};     // "Material"
		std::string Message{};
		std::string Hint{};

		bool operator==(const DecalSceneIssue&) const = default;
	};

	// The checks over `scene` (every entity, enabled or not, in canonical order): RENDER_DECAL_INVALID for each Decal and each
	// DecalSet without a Material, then, when the scene's Decals and DecalSets name more than MaxDecalMaterials distinct
	// materials, one more on the first entity (in canonical order) whose material is past the first MaxDecalMaterials. None
	// when the scene holds neither. Pure function of its input; main thread.
	[[nodiscard]] std::vector<DecalSceneIssue> FindDecalIssues(const Scene& scene);

}
