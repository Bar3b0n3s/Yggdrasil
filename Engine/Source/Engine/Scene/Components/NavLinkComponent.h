#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace Engine {

	// Registry name "NavLink", version 1, category Navigation after NavModifier (M51, Docs/Decisions/0070-m51-tiled-navigation.md
	// decision 3D; S14's off-mesh links): a jump, a drop or a leap that the navigation mesh does not walk, from the entity's
	// position to End in its space, which the next bake joins to the mesh for each agent type it names, so paths take it at
	// Cost times its length and Navigation.FindPath tells the script each one it crosses, with this entity and Kind, to play
	// the leap (the engine moves nothing across it). Each end looks for the mesh within Radius horizontally and the agent
	// type's MaxStep vertically, at most one tile apart; a link the bake cannot join is left out and reported
	// (navigation.bake's unconnectedLinks, NAV_LINK_INVALID). Requires Transform. Like NavModifier it is the bake's input only,
	// so it is not script-visible.
	struct NavLinkComponent
	{
		glm::vec3 End = glm::vec3(0.0f, 0.0f, 2.0f); // metres, in the entity's space; the start is the entity's position
		bool Bidirectional = true;                   // false: walked from the start to End only
		float Radius = 0.5f;                         // metres, [MinNavLinkRadius, MaxNavLinkRadius]
		float Cost = 1.0f;                           // [1, MaxNavAreaCost], times the link's length
		std::vector<std::string> AgentTypes{};       // the Navigation component's agent types it serves; empty: every one
		std::string Kind = "Jump";                   // 1 to MaxNavLinkKindLength bytes, reported to scripts
	};

}
