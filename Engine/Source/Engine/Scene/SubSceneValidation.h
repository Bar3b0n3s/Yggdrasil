#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The sub-scene checks (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3I): what project.validate reports
// about a scene's SubScene anchors and about the islands they name. The three codes are appended to both of
// ProjectValidator.cpp's code tables after M47's PHYSICS_BUOYANCY_INVALID (phase 9's ledger: the phase's first), each with its
// Tests/Data/Validation/<CODE>/ fixture and its row in the game-debugging skill's validation-codes page. None is fixable. A
// missing island asset stays ASSET_MISSING, and one an export leaves out its CheckReferences refusal.

namespace Engine {

	class Scene;

	// Warning: an anchor that can never load: its Scene is null, it is a Distance anchor whose Source names no entity of the
	// scene, or its Proxy is the anchor or one of its ancestors (disabling it would disable the island).
	inline constexpr std::string_view SubSceneInvalidCode = "SUBSCENE_INVALID";
	// Error: a scene a SubScene names holds a SubScene (the world naming itself included), which a placement leaves out:
	// sub-scenes nest one level.
	inline constexpr std::string_view SubSceneNestedCode = "SUBSCENE_NESTED";
	// Warning: a scene a SubScene names holds a scene setting the world keeps (decision 3D): a UniquePerScene component or an
	// Ocean Water, which a placement leaves out, or a primary Camera or AudioListener, which it places with Primary false.
	inline constexpr std::string_view SubSceneSettingsIgnoredCode = "SUBSCENE_SETTINGS_IGNORED";
	// The sub-scene codes, an array of their own (phase 9's ledger).
	inline constexpr std::array<std::string_view, 3> SubSceneDiagnosticCodes = { SubSceneInvalidCode, SubSceneNestedCode, SubSceneSettingsIgnoredCode };

	// One sub-scene finding.
	struct SubSceneIssue
	{
		std::string Code{}; // one of SubSceneDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};           // the anchor, or the island entity holding the component
		std::string Component{}; // "SubScene", or the island's component a placement leaves out or demotes
		std::string Field{};     // SUBSCENE_INVALID's "Scene", "Source" or "Proxy"; "Primary" for a demotion; else empty
		std::string Message{};
		std::string Hint{};

		bool operator==(const SubSceneIssue&) const = default;
	};

	// SUBSCENE_INVALID over the anchors of `scene` in canonical order, one finding a field: SubScene.Scene null, a Distance
	// anchor's Source naming no live entity of the scene (SubScene.Source), a Proxy that is the anchor or an ancestor of it
	// (SubScene.Proxy). Pure function of the scene; main thread.
	[[nodiscard]] std::vector<SubSceneIssue> FindSubSceneIssues(const Scene& scene);

	// The checks of `island`, a scene a SubScene names (`island` is the world itself when it names itself), in canonical order
	// and registry order: SUBSCENE_NESTED for each SubScene, SUBSCENE_SETTINGS_IGNORED for each other component the placement
	// leaves out or demotes (GetSubSceneSettingRule, Scene/SubScenes.h); `world` is the anchor's scene's path, for the
	// messages. Pure function of the scene; main thread.
	[[nodiscard]] std::vector<SubSceneIssue> FindSubSceneIslandIssues(const Scene& island, std::string_view world);

}
