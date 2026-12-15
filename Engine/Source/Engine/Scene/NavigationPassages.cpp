#include "EnginePCH.h"
#include "Engine/Scene/NavigationPassages.h"

#include "Engine/Asset/NavMeshPassages.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationObstacles.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

	size_t VisitNavPassageStates(const Scene& scene, std::span<const NavMeshPassage> passages, const std::function<void(size_t entry, bool open, std::string_view key)>& visit)
	{
		size_t visited = passages.size();
		std::vector<NavObstacleFootprint> obstacles;
		bool collected = false;
		for (size_t index = 0; index < passages.size(); ++index)
		{
			const ConstEntity entity = scene.FindEntityByID(passages[index].Entity);
			const NavPassageComponent* passage = entity.IsValid() && entity.IsActive() ? entity.TryGetComponent<NavPassageComponent>() : nullptr;
			if (passage == nullptr)
			{
				visit(index, true, std::string_view{});
				continue;
			}
			bool open = passage->Open;
			if (open && passage->ClosedByObstacles)
			{
				if (!collected)
				{
					visited += CollectNavObstacles(scene, obstacles);
					collected = true;
				}
				open = !Utils::IsCovered(passages[index], obstacles);
			}
			visit(index, open, passage->Key);
		}
		return visited;
	}

	size_t EvaluateNavPassages(const Scene& scene, std::span<const NavMeshPassage> passages, std::vector<NavPassageState>& states)
	{
		states.assign(passages.size(), NavPassageState{});
		return VisitNavPassageStates(scene, passages, [&states](size_t entry, bool open, std::string_view key)
		{
			states[entry] = NavPassageState{ .Open = open, .Key = std::string(key) };
		});
	}

}
