#include "EnginePCH.h"
#include "Engine/Scene/NavigationObstacles.h"

#include "Engine/Core/Assert.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <cmath>
#include <vector>

// The NavObstacles of a scene in world space (NavigationObstacles.h; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3A).

namespace Engine {

	namespace Utils {

		[[nodiscard]] static bool IsFiniteFootprint(const NavObstacleFootprint& footprint)
		{
			const auto finite = [](float value)
			{
				return std::isfinite(value);
			};
			return finite(footprint.Center.x) && finite(footprint.Center.y) && finite(footprint.Center.z) && finite(footprint.MinY) && finite(footprint.MaxY)
				&& finite(footprint.Radius) && finite(footprint.AxisX.x) && finite(footprint.AxisX.y) && finite(footprint.AxisZ.x) && finite(footprint.AxisZ.y)
				&& finite(footprint.HalfExtents.x) && finite(footprint.HalfExtents.y);
		}

	}

	std::optional<NavObstacleFootprint> GetNavObstacleFootprint(ConstEntity entity)
	{
		const NavObstacleComponent& obstacle = entity.GetComponent<NavObstacleComponent>();
		const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
		NavObstacleFootprint footprint;
		footprint.Entity = entity.GetUUID();
		footprint.Shape = obstacle.Shape;
		footprint.Center = glm::vec3(world[3]);
		if (obstacle.Shape == NavObstacleShape::Cylinder)
		{
			footprint.Radius = obstacle.Radius;
			footprint.MinY = footprint.Center.y - 0.5f * obstacle.Height;
			footprint.MaxY = footprint.Center.y + 0.5f * obstacle.Height;
			return Utils::IsFiniteFootprint(footprint) ? std::optional(footprint) : std::nullopt;
		}
		// The box's yaw axes, as NavModifier's (NavigationBakeInput.cpp's MakeModifier), with square roots only.
		const glm::quat rotation = TransformSystem::GetWorldRotation(entity);
		const glm::vec3 scale = glm::abs(TransformSystem::GetWorldScale(entity));
		const glm::vec3 rotatedX = rotation * glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec2 axisX(rotatedX.x, rotatedX.z);
		glm::vec2 axisZ{ 0.0f };
		if (glm::dot(axisX, axisX) > 1.0e-12f)
		{
			axisX /= std::sqrt(glm::dot(axisX, axisX));
			axisZ = glm::vec2(-axisX.y, axisX.x);
		}
		else
		{
			const glm::vec3 rotatedZ = rotation * glm::vec3(0.0f, 0.0f, 1.0f);
			axisZ = glm::vec2(rotatedZ.x, rotatedZ.z);
			const float length = std::sqrt(glm::dot(axisZ, axisZ));
			axisZ = length > 0.0f ? axisZ / length : glm::vec2(0.0f, 1.0f);
			axisX = glm::vec2(axisZ.y, -axisZ.x);
		}
		footprint.AxisX = axisX;
		footprint.AxisZ = axisZ;
		footprint.HalfExtents = glm::vec2(obstacle.HalfExtents.x * scale.x, obstacle.HalfExtents.z * scale.z);
		const float halfHeight = obstacle.HalfExtents.y * scale.y;
		footprint.MinY = footprint.Center.y - halfHeight;
		footprint.MaxY = footprint.Center.y + halfHeight;
		// A zero world scale leaves no footprint to avoid.
		if (!(footprint.HalfExtents.x > 0.0f && footprint.HalfExtents.y > 0.0f))
			return std::nullopt;
		return Utils::IsFiniteFootprint(footprint) ? std::optional(footprint) : std::nullopt;
	}

	size_t CollectNavObstacles(const Scene& scene, std::vector<NavObstacleFootprint>& out)
	{
		out.clear();
		std::vector<entt::entity> holders;
		scene.CollectCanonical<NavObstacleComponent>(holders);
		for (const entt::entity handle : holders)
		{
			const ConstEntity entity(handle, &scene);
			if (!entity.IsValid() || entity.HasComponent<HierarchyDisabledTag>() || entity.HasComponent<NavAgentComponent>())
				continue;
			if (const std::optional<NavObstacleFootprint> footprint = GetNavObstacleFootprint(entity))
				out.push_back(*footprint);
		}
		return holders.size();
	}

}
