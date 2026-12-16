#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <string>

namespace Engine {

	// Registry name "NavPassage", version 1, category Navigation after NavObstacle (M73,
	// Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3A; Ninth Bell's N04): a doorway, gate or bridge that the next
	// bake marks in the navigation mesh (a box of HalfExtents metres centred on the entity, scaled by its world scale and
	// turned by its world rotation's yaw only, NavModifier's rule), which scripts open and close at run time without a rebake.
	// A closed passage is a wall to paths and the crowd's Engine agents, except for the queries and agents that hold its Key.
	// HalfExtents and Cost are the bake's input (hidden from scripts: a write would change nothing until a rebake); Open, Key
	// and ClosedByObstacles are run-time state, read by the NavigationAgents phase's sync (§5.7 step 4d) and in the state hash.
	// Put it on a static marker in the doorway, never on the door's leaf (a moving body, which the bake never reads). Requires
	// Transform; script-visible.
	struct NavPassageComponent
	{
		glm::vec3 HalfExtents = glm::vec3(0.75f, 1.25f, 0.5f); // metres, each in [0.01, 10000]; bake input
		float Cost = 1.0f;                                     // [1, MaxNavAreaCost]: how many times its length a path through it costs; bake input
		bool Open = true;                                      // a closed passage is a wall but to its key's holders
		std::string Key{};                                     // 0 to MaxNavPassageKeyLength bytes; empty: no key passes it closed
		bool ClosedByObstacles = false;                        // also closed while a Box NavObstacle covers its baked box
	};

}
