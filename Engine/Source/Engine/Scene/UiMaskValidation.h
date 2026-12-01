#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The UI mask check of one scene (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3G): what project.validate
// reports about a scene's UiMask components. The code is appended to both of ProjectValidator.cpp's code tables after M57's
// ANIMATION_IK_INVALID (ADR 0060's phase 10 ledger), with its Tests/Data/Validation/UI_MASK_INVALID/ fixture and its row in the
// game-debugging skill's validation-codes page. Not fixable: the renderer masks by the rectangle without reporting it again.

namespace Engine {

	class Scene;

	// Warning: a UiMask of shape Image on an element with no image to mask by (no UiImage or UiRawImage, a UiImage with a null
	// Sheet, a UiRawImage without a Texture or showing a Camera): it masks by its rectangle.
	inline constexpr std::string_view UiMaskInvalidCode = "UI_MASK_INVALID";
	// The codes, an array of their own (ADR 0060's phase 10 ledger; M36's and M37's pattern).
	inline constexpr std::array<std::string_view, 1> UiMaskDiagnosticCodes = { UiMaskInvalidCode };

	// One UI mask validation finding.
	struct UiMaskSceneIssue
	{
		std::string Code{}; // one of UiMaskDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};
		std::string Component{}; // "UiMask"
		std::string Field{};     // "Shape"
		std::string Message{};
		std::string Hint{};

		bool operator==(const UiMaskSceneIssue&) const = default;
	};

	// The checks over `scene` (every entity, enabled or not, in canonical order): UI_MASK_INVALID for each UiMask whose Shape is
	// Image on an entity with no image to mask by (UiMask.Shape). None when the scene holds no UiMask. Pure function of its
	// input; main thread.
	[[nodiscard]] std::vector<UiMaskSceneIssue> FindUiMaskIssues(const Scene& scene);

}
