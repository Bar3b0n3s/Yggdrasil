#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The camera target and render layer checks of one scene (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md
// decision 3E): what project.validate reports about a scene's CameraTarget, UiRawImage, RenderLayer and CameraLayers
// components. The two codes are appended to both of ProjectValidator.cpp's code tables after M47's PHYSICS_BUOYANCY_INVALID
// and the earlier phase 9 landers' codes (ADR 0060's phase-9 ledger), each with its Tests/Data/Validation/<CODE>/ fixture and
// its row in the game-debugging skill's validation-codes page. Neither is fixable: the renderer draws as each code says
// without reporting it again.

namespace Engine {

	class Scene;

	// Warning: a CameraTarget on a camera that is Primary (a target camera never renders the game view, so the scene may have
	// none that can); a UiRawImage whose Camera names an entity without a Camera and a CameraTarget (it draws its Color; a
	// Camera naming no entity is ENTITY_DANGLING_REFERENCE's); a UiRawImage with both a Texture and a Camera (the Camera wins).
	inline constexpr std::string_view RenderCameraTargetInvalidCode = "RENDER_CAMERA_TARGET_INVALID";
	// Warning: a RenderLayer's Layer, or a name of a CameraLayers' Layers, that the project's RenderLayers.Layers does not
	// declare: the entity draws in Default, and the camera ignores the name.
	inline constexpr std::string_view RenderLayerUnknownCode = "RENDER_LAYER_UNKNOWN";
	// The codes, an array of their own (ADR 0060's phase-9 ledger; M36's and M37's pattern).
	inline constexpr std::array<std::string_view, 2> CameraTargetDiagnosticCodes = { RenderCameraTargetInvalidCode, RenderLayerUnknownCode };

	// One camera target validation finding.
	struct CameraTargetSceneIssue
	{
		std::string Code{}; // one of CameraTargetDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};
		std::string Component{}; // "CameraTarget", "UiRawImage", "RenderLayer" or "CameraLayers"
		std::string Field{};     // "Camera", "Texture", "Layer" or "Layers"; empty for a CameraTarget on a Primary camera
		std::string Message{};
		std::string Hint{};

		bool operator==(const CameraTargetSceneIssue&) const = default;
	};

	// The checks over `scene` (every entity, enabled or not, in canonical order; an entity's findings in this order) with the
	// project's render layers `renderLayers` (RenderLayers.Layers):
	//   - RENDER_CAMERA_TARGET_INVALID: a CameraTarget whose Camera is Primary (no field); a UiRawImage whose Camera names a
	//     live entity that lacks a Camera or a CameraTarget (UiRawImage.Camera); a UiRawImage with both a Texture and a Camera
	//     (UiRawImage.Texture);
	//   - RENDER_LAYER_UNKNOWN: a RenderLayer whose Layer the list does not declare (RenderLayer.Layer); a CameraLayers whose
	//     Layers holds a name the list does not declare, one finding naming each such name once, in list order
	//     (CameraLayers.Layers).
	// Pure function of its inputs; main thread.
	[[nodiscard]] std::vector<CameraTargetSceneIssue> FindCameraTargetIssues(const Scene& scene, std::span<const std::string> renderLayers);

}
