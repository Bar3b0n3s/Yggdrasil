#include "EnginePCH.h"
#include "Engine/Scene/NavigationPassages.h"

#include "Engine/Asset/NavMeshPassages.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationObstacles.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <array>

// The run-time state of a scene's passages (NavigationPassages.h; Docs/Decisions/0097-m73-doors-that-change-paths.md
// decision 3E).

namespace Engine {

	namespace Utils {

		// A Box obstacle's footprint as a quad going around (+X +Z, +X -Z, -X -Z, -X +Z in its yawed axes, a passage's order).
		[[nodiscard]] static std::array<glm::vec2, 4> GetObstacleCorners(const NavObstacleFootprint& footprint)
		{
			const glm::vec2 center(footprint.Center.x, footprint.Center.z);
			const glm::vec2 alongX = footprint.AxisX * footprint.HalfExtents.x;
			const glm::vec2 alongZ = footprint.AxisZ * footprint.HalfExtents.y;
			return { center + alongX + alongZ, center + alongX - alongZ, center - alongX - alongZ, center - alongX + alongZ };
		}

		// Whether a Box obstacle of `obstacles` covers `passage`'s baked box (their quads and vertical spans overlap).
		[[nodiscard]] static bool IsCovered(const NavMeshPassage& passage, const std::vector<NavObstacleFootprint>& obstacles)
		{
			return std::any_of(obstacles.begin(), obstacles.end(), [&passage](const NavObstacleFootprint& obstacle)
			{
				return obstacle.Shape == NavObstacleShape::Box && obstacle.MinY <= passage.MaxY && passage.MinY <= obstacle.MaxY
					&& DoNavBoxesOverlap(passage.Corners, GetObstacleCorners(obstacle));
			});
		}

	}

	size_t EvaluateNavPassages(const Scene& scene, std::span<const NavMeshPassage> passages, std::vector<NavPassageState>& states)
	{
		states.assign(passages.size(), NavPassageState{});
		size_t visited = passages.size();
		std::vector<const NavPassageComponent*> components(passages.size(), nullptr);
		bool obstructible = false;
		for (size_t index = 0; index < passages.size(); ++index)
		{
			const ConstEntity entity = scene.FindEntityByID(passages[index].Entity);
			if (!entity.IsValid() || !entity.IsActive())
				continue;
			components[index] = entity.TryGetComponent<NavPassageComponent>();
			obstructible = obstructible || (components[index] != nullptr && components[index]->Open && components[index]->ClosedByObstacles);
		}
		std::vector<NavObstacleFootprint> obstacles;
		if (obstructible)
			visited += CollectNavObstacles(scene, obstacles);
		for (size_t index = 0; index < passages.size(); ++index)
		{
			const NavPassageComponent* passage = components[index];
			if (passage == nullptr)
				continue;
			NavPassageState& state = states[index];
			state.Key = passage->Key;
			state.Open = passage->Open && !(passage->ClosedByObstacles && Utils::IsCovered(passages[index], obstacles));
		}
		return visited;
	}

}
