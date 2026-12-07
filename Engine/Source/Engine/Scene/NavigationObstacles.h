#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <optional>
#include <vector>

// The NavObstacles of a scene in world space (M62, Docs/Decisions/0083-m62-wildlife-crowds.md decisions 3A, 3C, 3E and 3H): what
// the crowd (Session/NavigationAgents.h), Navigation.FindPath {AroundObstacles = true} (Scripting/Bindings/Navigation.cpp)
// and the navigation view (Scene/NavigationDebugDraw.h) read of each, in Scene's own terms, since Scene does not include
// Navigation (each reader makes its NavigationObstacle from it). Arithmetic and square roots only.

namespace Engine {

	class ConstEntity;
	class Scene;

	// One NavObstacle in world space: a cylinder of Radius and Height centred on the entity (unscaled), or a box of
	// HalfExtents centred on it, scaled by its world scale and turned by its world rotation's yaw only (as NavModifier's box:
	// the yaw axes from the world rotation's X axis, its Z axis when X points straight up or down).
	struct NavObstacleFootprint
	{
		UUID Entity{};
		NavObstacleShape Shape = NavObstacleShape::Cylinder;
		glm::vec3 Center{ 0.0f }; // the entity's world position
		float MinY = 0.0f;        // the vertical span
		float MaxY = 0.0f;
		float Radius = 0.0f;           // Cylinder
		glm::vec2 AxisX{ 1.0f, 0.0f }; // Box: its yawed axes in XZ, unit and perpendicular
		glm::vec2 AxisZ{ 0.0f, 1.0f };
		glm::vec2 HalfExtents{ 0.0f }; // Box: its half sizes along AxisX and AxisZ, scaled

		bool operator==(const NavObstacleFootprint&) const = default;
	};

	// The footprint of `entity`'s NavObstacle (a readable entity that holds one; asserted), or nullopt when a value of it is
	// not finite (its world transform overflows).
	[[nodiscard]] std::optional<NavObstacleFootprint> GetNavObstacleFootprint(ConstEntity entity);

	// `out` set to the footprints of `scene`'s NavObstacles, in canonical order (Scene::CollectCanonical): those of effectively
	// enabled entities that hold no NavAgent (an obstacle on an agent's entity is left out: the agent already counts) and
	// whose footprint is finite. Returns the number of NavObstacle holders it visited (a pass counts them in
	// EntitiesVisited). Main thread.
	size_t CollectNavObstacles(const Scene& scene, std::vector<NavObstacleFootprint>& out);

}
