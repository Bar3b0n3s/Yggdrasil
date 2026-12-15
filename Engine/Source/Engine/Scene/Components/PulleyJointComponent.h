#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry name "PulleyJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A): one rope
	// from Anchor (in the entity's space) over FixedPoint and ConnectedFixedPoint (in the entity's space, fixed in the world
	// where they stand when the joint is first made) to ConnectedAnchor (in ConnectedBody's space, world space when it is null):
	// its length, the connected side's segment plus Ratio times this body's (a block and tackle), stays within MinLength and
	// MaxLength (-1: the length when it is first made). A funicular's car and counterweight, a well's bucket. Requires
	// Transform; excludes the eleven other joints.
	struct PulleyJointComponent
	{
		UUID ConnectedBody{}; // EntityRef
		glm::vec3 Anchor = glm::vec3(0.0f);
		glm::vec3 ConnectedAnchor = glm::vec3(0.0f);
		glm::vec3 FixedPoint = glm::vec3(0.0f);
		glm::vec3 ConnectedFixedPoint = glm::vec3(0.0f);
		float Ratio = 1.0f;      // [0.001, 1000]
		float MinLength = 0.0f;  // m
		float MaxLength = -1.0f; // m; -1 the length when first made
		bool CollideConnected = false;
		float BreakForce = 0.0f; // N; 0 never breaks
		bool Broken = false;
		uint32_t VelocitySteps = 0; // [0, 255]
		uint32_t PositionSteps = 0; // [0, 255]
	};

}
