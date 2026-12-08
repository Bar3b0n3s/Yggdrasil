#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// The shape of a NavObstacle (M62, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3A).
	enum class NavObstacleShape : uint8_t
	{
		Cylinder, // Radius and Height, centred on the entity: a moving obstacle (a walker), avoided at its velocity
		Box       // HalfExtents, centred on the entity and turned by its world yaw: a parked vehicle, avoided as standing still
	};

	// Registry name "NavObstacle", version 1, category Navigation after NavAgent (M62, Docs/Decisions/0083-m62-wildlife-crowds.md
	// decision 3A; S14's dynamic obstacles): a shape every NavAgent avoids (the NavigationAgents phase) and that
	// Navigation.FindPath {AroundObstacles = true} routes round. It never carves the navigation mesh and is never the bake's
	// input, so no baked mesh turns stale. Its velocity is its entity's physics velocity (a character's or a body's), zero
	// without either. Requires Transform; script-visible.
	struct NavObstacleComponent
	{
		NavObstacleShape Shape = NavObstacleShape::Cylinder;
		float Radius = 0.5f;                     // metres, [0.05, 100]; Cylinder
		float Height = 2.0f;                     // metres, [0.01, 1000]; Cylinder, centred on the entity
		glm::vec3 HalfExtents = glm::vec3(0.5f); // metres, each in [0.01, 1000]; Box, scaled by the world scale, turned by the yaw
	};

}
