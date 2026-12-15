#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The sound-through-walls checks (M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3H; Architecture
// §13.7): what project.validate reports about the project's Audio.Occlusion settings and a scene's AudioPortals and
// AudioOccluders (Scene/AudioPropagation.h's model). The codes are an array of their own, appended to both of
// ProjectValidator.cpp's code tables after M73's (ADR 0091's phase 14 ledger), each with its Tests/Data/Validation/<CODE>/
// fixture and its row in the game-debugging skill's validation-codes page. None is fixable: each names authoring only the
// game can correct.

namespace Engine {

	class PhysicsLayerTable;
	class Scene;

	// Warning, project: a name in Audio.Occlusion.Layers, or a key of Audio.Occlusion.LayerMaterials, that Physics.Layers does
	// not declare: the play session's model ignores the entry. Reported by ProjectValidator's settings checks on the project
	// file, field Audio.Occlusion.Layers[<i>] or Audio.Occlusion.LayerMaterials.<name> (INPUT_INVALID_ACTION's form).
	inline constexpr std::string_view AudioOcclusionUnknownLayerCode = "AUDIO_OCCLUSION_UNKNOWN_LAYER";
	// Warning, scene: an AudioPortal whose two sides (its centre +- its scaled half depth + AudioPortalSideMargin along its Z,
	// at its simulation pose) lie in one AudioRoom, or both outside every room: it joins nothing, so it never carries sound.
	inline constexpr std::string_view AudioPortalOneRoomCode = "AUDIO_PORTAL_ONE_ROOM";
	// Warning, scene: an AudioOccluder whose entity holds no solid collider of a body the scene creates and is no such body's
	// entity (PHYSICS_SURFACE_UNUSED's rule), nor holds a Foliage (whose instances' bodies name its entity, M49): no occlusion
	// cast crosses anything it names.
	inline constexpr std::string_view AudioOccluderNoColliderCode = "AUDIO_OCCLUDER_NO_COLLIDER";

	// The codes, an array of their own (ADR 0091's phase 14 ledger; M36's pattern), in the validator's order.
	inline constexpr std::array<std::string_view, 3> AudioOcclusionDiagnosticCodes = { AudioOcclusionUnknownLayerCode, AudioPortalOneRoomCode,
		AudioOccluderNoColliderCode };

	// One finding of the scene checks.
	struct AudioOcclusionSceneIssue
	{
		std::string Code{}; // AudioPortalOneRoomCode or AudioOccluderNoColliderCode
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};
		std::string Component{}; // "AudioPortal" or "AudioOccluder"
		std::string Field{};     // "HalfExtents" for a portal, else empty
		std::string Message{};
		std::string Hint{};

		bool operator==(const AudioOcclusionSceneIssue&) const = default;
	};

	// AUDIO_PORTAL_ONE_ROOM and AUDIO_OCCLUDER_NO_COLLIDER for the effectively enabled entities of `scene` (an edit scene or a
	// scratch copy of a scene file), the occluders against the bodies ComposePhysicsBodies makes of `scene` with `layers`;
	// sorted by code, then entity UUID. Pure function of its inputs; main thread.
	[[nodiscard]] std::vector<AudioOcclusionSceneIssue> FindAudioOcclusionSceneIssues(const Scene& scene, const PhysicsLayerTable& layers);

	// One finding of the settings check: the unknown name and where it is, as the validator's field and as a JSON pointer into
	// the project file.
	struct AudioOcclusionLayerIssue
	{
		std::string Name{};
		std::string Field{};   // "Audio.Occlusion.Layers[<i>]" or "Audio.Occlusion.LayerMaterials.<name>"
		std::string Pointer{}; // "/Audio/Occlusion/Layers/<i>" or "/Audio/Occlusion/LayerMaterials/<name>"

		bool operator==(const AudioOcclusionLayerIssue&) const = default;
	};

	// AUDIO_OCCLUSION_UNKNOWN_LAYER's subjects: each name of `occlusionLayers` (in order), then each key of
	// `layerMaterialNames` (sorted, as the Map is written), that `physicsLayers` does not hold. Pure.
	[[nodiscard]] std::vector<AudioOcclusionLayerIssue> FindAudioOcclusionUnknownLayers(const std::vector<std::string>& physicsLayers,
		const std::vector<std::string>& occlusionLayers, const std::vector<std::string>& layerMaterialNames);

}
