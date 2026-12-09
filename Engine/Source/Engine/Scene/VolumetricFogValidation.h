#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The VolumetricFog check of one scene (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3H): what project.validate
// reports about a scene's VolumetricFog. The code is appended to both of ProjectValidator.cpp's code tables after phase 11's
// last (ADR 0060's phase 12 ledger), with its Tests/Data/Validation/RENDER_VOLUMETRIC_FOG_EMPTY/ fixture and its row in the
// game-debugging skill's validation-codes page, and checked inside the validator's rendering checks (CheckRenderScene), so
// the scene check gains no call. Not fixable: the pass runs and draws nothing. A second VolumetricFog in a scene file is
// SCENE_DUPLICATE_UNIQUE_COMPONENT's.

namespace Engine {

	class Scene;

	// Warning: a VolumetricFog whose entity's Fog holds no medium within the volume's reach (Density and HeightDensity both 0,
	// or StartDistance at or beyond MaxDistance): the volume's pass runs and draws nothing.
	inline constexpr std::string_view RenderVolumetricFogEmptyCode = "RENDER_VOLUMETRIC_FOG_EMPTY";
	// The codes, an array of their own (ADR 0060's phase 12 ledger; M36's and M37's pattern).
	inline constexpr std::array<std::string_view, 1> VolumetricFogDiagnosticCodes = { RenderVolumetricFogEmptyCode };

	// One VolumetricFog validation finding.
	struct VolumetricFogSceneIssue
	{
		std::string Code{}; // one of VolumetricFogDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};
		std::string Component{}; // "VolumetricFog"
		std::string Field{};     // "MaxDistance" when the Fog starts beyond it, else empty
		std::string Message{};
		std::string Hint{};

		bool operator==(const VolumetricFogSceneIssue&) const = default;
	};

	// The checks over `scene` (every entity, enabled or not, in canonical order): RENDER_VOLUMETRIC_FOG_EMPTY for each
	// VolumetricFog whose entity's Fog has Density and HeightDensity 0, or a StartDistance at or beyond the VolumetricFog's
	// MaxDistance. An entity whose VolumetricFog lacks its Fog is COMPONENT_MISSING_REQUIREMENT's, not reported here. None
	// when the scene holds no VolumetricFog. Pure function of its input; main thread.
	[[nodiscard]] std::vector<VolumetricFogSceneIssue> FindVolumetricFogIssues(const Scene& scene);

}
