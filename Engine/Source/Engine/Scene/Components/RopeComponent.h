#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>

namespace Engine {

	// Registry name "Rope" (M70, Architecture §5.3, §9.14; Docs/Decisions/0094-m70-ropes.md decision 3A): a cable from Anchor
	// (in the entity's space, on the body of the RigidBody at or above it, else the static body its colliders form) to
	// ConnectedAnchor (in ConnectedBody's space, world space when ConnectedBody is null), or hanging free while Attached is
	// false or Broken; it sags, swings, stretches by T L / EA, winds on its winch, rests on and wraps round bodies and other
	// ropes, and lets go of its connected end above BreakForce. Requires Transform; one per entity; in no exclusion group (a
	// hoist arm may hold a joint too). Category Ropes. Metres, kilograms, newtons and seconds. Length within [MinLength,
	// MaxLength] and MinLength at most MaxLength are PHYSICS_ROPE_INVALID's, never refused writes.
	struct RopeComponent
	{
		UUID ConnectedBody{}; // EntityRef
		glm::vec3 Anchor = glm::vec3(0.0f);
		glm::vec3 ConnectedAnchor = glm::vec3(0.0f);
		bool Attached = true;
		float Length = 10.0f;     // the unstretched length now; the winch writes it each tick
		float MinLength = 0.5f;   // the drum's stop
		float MaxLength = 100.0f; // the drum's capacity
		float WinchSpeed = 0.0f;  // m/s, positive pays out
		float WinchAcceleration = 2.0f;
		float WinchMaxForce = 0.0f; // N; reeling in stalls while the start's tension exceeds it; 0 never
		float MassPerMetre = 0.1f;
		float Stiffness = 1.0e6f;   // EA, N
		float Damping = 0.1f;       // the stretch's damping ratio
		float BendStiffness = 0.0f; // [0, 1], 0 limp
		float Radius = 0.005f;
		float SegmentLength = 0.5f;
		float DragCoefficient = 1.2f;
		bool Collide = true;
		bool CollideRopes = true;
		std::string CollisionLayer = "Default";
		float Friction = 0.5f;
		bool CollideConnected = true;
		float BreakForce = 0.0f; // N; 0 never breaks
		bool Broken = false;
		uint32_t VelocitySteps = 0; // the load path's solver overrides; 0 the world's
		uint32_t PositionSteps = 0;
	};

}
