#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The camera lens check of one scene (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3H): what project.validate reports
// about a scene's CameraLens components. The code is appended to both of ProjectValidator.cpp's code tables after M62's
// NAV_AGENT_INVALID (ADR 0060's phase 11 ledger), with its Tests/Data/Validation/RENDER_CAMERA_LENS_IGNORED/ fixture and its
// row in the game-debugging skill's validation-codes page. Not fixable: the renderer leaves the effect out without reporting
// it again.

namespace Engine {

	class Scene;

	// Warning: a CameraLens whose effect never draws: DepthOfField on an orthographic camera (depth of field needs a
	// perspective one), or a lens on a camera whose CameraTarget path is Simple (a Simple texture view applies no lens).
	inline constexpr std::string_view RenderCameraLensIgnoredCode = "RENDER_CAMERA_LENS_IGNORED";
	// The codes, an array of their own (ADR 0060's phase 11 ledger; M36's and M37's pattern).
	inline constexpr std::array<std::string_view, 1> CameraLensDiagnosticCodes = { RenderCameraLensIgnoredCode };

	// One camera lens validation finding.
	struct CameraLensSceneIssue
	{
		std::string Code{}; // one of CameraLensDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};
		std::string Component{}; // "CameraLens"
		std::string Field{};     // "DepthOfField" for an orthographic camera, empty for a Simple camera target
		std::string Message{};
		std::string Hint{};

		bool operator==(const CameraLensSceneIssue&) const = default;
	};

	// The checks over `scene` (every entity, enabled or not, in canonical order): RENDER_CAMERA_LENS_IGNORED for each CameraLens
	// on a camera whose CameraTarget path is Simple, and otherwise for each one with DepthOfField on an orthographic camera (one
	// finding per lens). None when the scene holds no CameraLens. Pure function of its input; main thread.
	[[nodiscard]] std::vector<CameraLensSceneIssue> FindCameraLensIssues(const Scene& scene);

}
