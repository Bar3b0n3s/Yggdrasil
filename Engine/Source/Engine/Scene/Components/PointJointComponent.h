#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry name "PointJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A): holds Anchor
	// (in the entity's space, on the body of the RigidBody at or above it) to ConnectedBody's body (null: the world) where it is
	// when the joint is first made, every rotation free: a ball and socket (a sling's leg, a chain link). Requires Transform;
	// excludes the eleven other joints. Forces in N; VelocitySteps and PositionSteps are the joint's solver steps (0: the
	// world's 10 and 2).
	struct PointJointComponent
	{
		UUID ConnectedBody{}; // EntityRef
		glm::vec3 Anchor = glm::vec3(0.0f);
		bool CollideConnected = false;
		float BreakForce = 0.0f; // N; 0 never breaks
		bool Broken = false;
		uint32_t VelocitySteps = 0; // [0, 255]
		uint32_t PositionSteps = 0; // [0, 255]
	};

}
