#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry name "ConeJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A): a ball and
	// socket at Anchor whose Axis (in the entity's space, as it is when the joint is first made) stays within HalfConeAngle
	// degrees of where ConnectedBody holds it, twisting freely: a pendulum in a cone, a lamp on a chain. Requires Transform;
	// excludes the eleven other joints.
	struct ConeJointComponent
	{
		UUID ConnectedBody{}; // EntityRef
		glm::vec3 Anchor = glm::vec3(0.0f);
		glm::vec3 Axis = glm::vec3(1.0f, 0.0f, 0.0f);
		float HalfConeAngle = 45.0f; // [0, 180]
		bool CollideConnected = false;
		float BreakForce = 0.0f; // N; 0 never breaks
		float BreakTorque = 0.0f;
		bool Broken = false;
		uint32_t VelocitySteps = 0; // [0, 255]
		uint32_t PositionSteps = 0; // [0, 255]
	};

}
