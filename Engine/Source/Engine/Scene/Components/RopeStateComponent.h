#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <vector>

namespace Engine {

	// A runtime-only component (Components/RuntimeComponents.h's rules: never registered, serialized or hashed, invisible to
	// scripts and automation, and adding or patching it changes neither the scene's revision nor the change tracker): the
	// cable of a Rope in force (M70, Docs/Decisions/0094-m70-ropes.md decision 3A; Architecture §9.14). The play session's
	// PhysicsSystem writes it in PostStep on each rope entity whose rope is in force and removes it from one whose rope is not
	// (Scene/PhysicsSystemRopes.cpp); a play copy never carries one and edit scenes hold none. Render extraction and the rope
	// debug view read it, interpolating the two cables at the snapshot's alpha.
	struct RopeStateComponent
	{
		// The cable's anchor (world space, on RopeCableAnchorGrid) and its points after the last step and after the step before,
		// relative to it, from the start to the end (always one count: a winch's insertion splits both).
		glm::dvec3 CableAnchor = glm::dvec3(0.0);
		std::vector<glm::vec3> Points{};
		std::vector<glm::vec3> PreviousPoints{};
		// The start's body owner and the start in that body's space (relative to its origin).
		UUID StartBody{};
		glm::vec3 StartAnchor = glm::vec3(0.0f);
		// Whether the end is attached; its body owner (the null UUID for a world point) and the end in that body's space, else
		// in world space.
		bool EndAttached = false;
		UUID EndBody{};
		glm::vec3 EndAnchor = glm::vec3(0.0f);
		// The tube's frame at the cable's start after the last step and after the step before (unit, world space, across the
		// start's tangent): each step's carried from the step before's onto the new start tangent (CarryRopeFrameNormal), so
		// the drawn tube turns about the cable only as the cable does; a new state takes its first from its cables' own.
		glm::vec3 FrameNormal = glm::vec3(0.0f);
		glm::vec3 PreviousFrameNormal = glm::vec3(0.0f);
	};

}
