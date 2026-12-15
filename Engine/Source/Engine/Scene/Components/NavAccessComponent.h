#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <string>
#include <vector>

namespace Engine {

	// Registry name "NavAccess", version 1, category Navigation after NavPassage (M73,
	// Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3A; Ninth Bell's N04 item 2): the passages an entity may use
	// and avoid. An Engine NavAgent's moves on the same entity follow it (the NavigationAgents phase), and a navigation query
	// takes it with its options' Access (Navigation.FindPath {Access = entity}). A component of its own, not NavAgent fields,
	// so no scene holding a NavAgent changes. Each list holds at most MaxNavAccessEntries entries, each key 1 to
	// MaxNavPassageKeyLength bytes (its Validate). Requires Transform; script-visible.
	struct NavAccessComponent
	{
		std::vector<std::string> Keys{};   // a closed passage whose Key is one of these passes
		std::vector<std::string> Avoid{};  // a passage whose Key is one of these never passes, open or not
		std::vector<UUID> AvoidPassages{}; // these passages (their entities) never pass
	};

}
