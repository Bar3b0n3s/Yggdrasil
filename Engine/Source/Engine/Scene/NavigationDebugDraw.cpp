#include "EnginePCH.h"
#include "Engine/Scene/NavigationDebugDraw.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scene/NavigationValidation.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

// The navigation view (NavigationDebugDraw.h; Docs/Decisions/0045-m30-navigation.md decision 12).

namespace Engine {

	namespace Utils {

		// Whether `agent` holds the tile at (x, z) (its tiles are in grid order).
		[[nodiscard]] static bool HasTile(const NavMeshAgent& agent, int64_t x, int64_t z)
		{
			const auto found = std::lower_bound(agent.Tiles.begin(), agent.Tiles.end(), std::pair(z, x), [](const NavMeshTile& tile, const std::pair<int64_t, int64_t>& key)
			{
				return std::pair<int64_t, int64_t>(tile.Z, tile.X) < key;
			});
			return found != agent.Tiles.end() && found->X == x && found->Z == z;
		}

	}

	glm::vec4 GetNavigationDebugColor(size_t agent, bool border)
	{
		constexpr std::array<glm::vec3, MaxNavAgentTypes> Colors = { glm::vec3(0.1f, 0.85f, 1.0f), glm::vec3(1.0f, 0.55f, 0.1f),
			glm::vec3(1.0f, 0.25f, 0.85f), glm::vec3(0.95f, 0.95f, 0.2f) };
		return glm::vec4(Colors[agent % Colors.size()], border ? 1.0f : 0.4f);
	}

	size_t AppendNavigationDebugDraw(const Scene& scene, AssetManager& assets, DebugDrawList& debug)
	{
		const AssetHandle handle = FindSceneNavMesh(scene);
		if (!handle.IsValid())
			return 0;
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		if (!loaded.has_value())
			return 0;
		const AssetRef<NavMeshData> mesh = AssetCast<NavMeshData>(*loaded);
		if (mesh == nullptr)
			return 0;

		size_t lines = 0;
		const glm::vec3 lift(0.0f, NavigationDebugLift, 0.0f);
		for (size_t agentIndex = 0; agentIndex < mesh->Agents.size(); ++agentIndex)
		{
			const NavMeshAgent& agent = mesh->Agents[agentIndex];
			for (const NavMeshTile& tile : agent.Tiles)
			{
				const size_t slots = tile.VerticesPerPolygon;
				for (size_t polygon = 0; polygon < tile.GetPolygonCount(); ++polygon)
				{
					const uint16_t* values = tile.Polygons.data() + polygon * 2 * slots;
					const uint32_t count = GetNavMeshPolygonVertexCount(tile, polygon);
					for (uint32_t edge = 0; edge < count; ++edge)
					{
						const uint16_t neighbour = values[slots + edge];
						bool border = neighbour == NavMeshNullIndex;
						if (IsNavMeshPortal(neighbour))
						{
							// A portal to a baked tile is drawn once, from the lower of its two tiles in grid order; one whose
							// neighbour holds no tile is a border.
							const uint16_t side = static_cast<uint16_t>(neighbour & ~NavMeshPortalFlag);
							const bool facesLower = side == NavMeshPortalMinusX || side == NavMeshPortalMinusZ;
							const int64_t x = tile.X + (side == NavMeshPortalMinusX ? -1 : (side == NavMeshPortalPlusX ? 1 : 0));
							const int64_t z = tile.Z + (side == NavMeshPortalMinusZ ? -1 : (side == NavMeshPortalPlusZ ? 1 : 0));
							border = !Utils::HasTile(agent, x, z);
							if (!border && facesLower)
								continue;
						}
						// An edge between two polygons of a tile is drawn once, from the polygon of the lower index.
						else if (!border && neighbour < polygon)
						{
							continue;
						}
						const glm::vec4 color = GetNavigationDebugColor(agentIndex, border);
						debug.AddLine(GetNavMeshVertexPosition(agent, tile, values[edge]) + lift,
							GetNavMeshVertexPosition(agent, tile, values[(edge + 1) % count]) + lift, color);
						++lines;
					}
				}
			}
		}
		return lines;
	}

}
