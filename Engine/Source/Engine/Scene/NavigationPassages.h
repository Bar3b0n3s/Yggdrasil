#pragma once

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

// The run-time state of a scene's passages (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3E): each entry of
// the session's navigation mesh's passage table evaluated from its entity's NavPassage, in Scene's own terms (Scene does not
// include Navigation), which the NavigationAgents phase's sync hands to the navigation world (Session/NavigationAgents.h).
// Float arithmetic and square roots only, so every configuration evaluates alike.

namespace Engine {

	class Scene;

	// A passage's evaluated state: open, and the key that passes it closed (empty: none).
	struct NavPassageState
	{
		bool Open = true;
		std::string Key{};

		bool operator==(const NavPassageState&) const = default;
	};

	// A change the sync found (OnNavPassageChanged's arguments): the passage's entity and its new open state.
	struct NavPassageChange
	{
		UUID Passage{};
		bool Open = true;

		bool operator==(const NavPassageChange&) const = default;
	};

	// `states` set to one state per entry of `passages` (a mesh's passage table), in its order: the entry's entity found by its
	// UUID (FindEntityByID: one pending destruction is not found); absent, or its NavPassage missing or not effectively enabled:
	// open with an empty key (its baked polygons are walkable). Otherwise its Key, and open when its Open holds and not
	// (ClosedByObstacles and a Box NavObstacle of an effectively enabled entity covers the entry's baked box: their XZ
	// quads overlap by separating axes, Asset/NavMeshPassages.h's DoNavBoxesOverlap, and their vertical spans overlap). The
	// obstacles are collected once a call (Scene/NavigationObstacles.h's CollectNavObstacles) and only when an entry holds
	// ClosedByObstacles; a Cylinder obstacle (a walker) never closes a passage. Returns the entities it visited (one per
	// entry, and the obstacle holders when collected), for EntitiesVisited. Main thread.
	[[nodiscard]] size_t EvaluateNavPassages(const Scene& scene, std::span<const NavMeshPassage> passages, std::vector<NavPassageState>& states);

}
