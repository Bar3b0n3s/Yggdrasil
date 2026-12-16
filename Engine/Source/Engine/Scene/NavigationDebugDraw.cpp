#include "EnginePCH.h"
#include "Engine/Scene/NavigationDebugDraw.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Log.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationObstacles.h"
#include "Engine/Scene/NavigationPassages.h"
#include "Engine/Scene/NavigationValidation.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The navigation view (NavigationDebugDraw.h; Docs/Decisions/0045-m30-navigation.md decision 12,
// Docs/Decisions/0070-m51-tiled-navigation.md decision 3H, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3G).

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

		// An off-mesh link from `start` to `end` as NavigationDebugArcSegments lines of a parabola rising above the line
		// between them, lifted as the mesh's edges are, and, `oneWay`, the two lines of an arrowhead at `end`. Returns the
		// lines appended. Arithmetic and a square root only.
		static size_t AddLinkArc(DebugDrawList& debug, const glm::vec3& start, const glm::vec3& end, bool oneWay, const glm::vec4& color)
		{
			const glm::vec3 lift(0.0f, NavigationDebugLift, 0.0f);
			const float length = std::sqrt(glm::dot(end - start, end - start));
			const float height = std::max(NavigationDebugArcMinimumHeight, NavigationDebugArcRise * length);
			const auto at = [&start, &end, &lift, height](float t)
			{
				return start + (end - start) * t + glm::vec3(0.0f, 4.0f * height * t * (1.0f - t), 0.0f) + lift;
			};
			for (uint32_t segment = 0; segment < NavigationDebugArcSegments; ++segment)
			{
				const float from = static_cast<float>(segment) / static_cast<float>(NavigationDebugArcSegments);
				const float to = static_cast<float>(segment + 1) / static_cast<float>(NavigationDebugArcSegments);
				debug.AddLine(at(from), at(to), color);
			}
			if (!oneWay)
				return NavigationDebugArcSegments;
			// The arrowhead: from the tip, half way back along the last segment, a quarter of it to either side in XZ.
			const glm::vec3 tip = at(1.0f);
			const glm::vec3 back = (at(1.0f - 1.0f / static_cast<float>(NavigationDebugArcSegments)) - tip) * 0.5f;
			const glm::vec3 side(-back.z * 0.5f, 0.0f, back.x * 0.5f);
			debug.AddLine(tip, tip + back + side, color);
			debug.AddLine(tip, tip + back - side, color);
			return NavigationDebugArcSegments + 2;
		}

		// M62: a circle of NavigationDebugCircleSegments lines of `radius` about `center` in XZ, lifted as the mesh's edges are.
		// The unit circle's points are constants, so no trigonometry runs. Returns the lines appended.
		static size_t AddCircle(DebugDrawList& debug, const glm::vec3& center, float radius, const glm::vec4& color)
		{
			// cos and sin of k x 22.5 degrees, k = 0 to 3; the rest by symmetry.
			static constexpr std::array<float, 4> Cosines = { 1.0f, 0.92387953f, 0.70710678f, 0.38268343f };
			const auto at = [&center, radius](uint32_t step)
			{
				const uint32_t quadrant = (step / 4) % 4;
				const uint32_t within = step % 4;
				const float cosine = Cosines[within];
				const float sine = within == 0 ? 0.0f : Cosines[4 - within];
				float x = cosine;
				float z = sine;
				for (uint32_t turn = 0; turn < quadrant; ++turn)
				{
					const float turned = -z;
					z = x;
					x = turned;
				}
				return center + glm::vec3(x * radius, NavigationDebugLift, z * radius);
			};
			for (uint32_t step = 0; step < NavigationDebugCircleSegments; ++step)
				debug.AddLine(at(step), at(step + 1), color);
			return NavigationDebugCircleSegments;
		}

		// M62: the agents and obstacles of `scene` (see AppendNavigationDebugDraw), `mesh` naming the agent types' radii.
		static size_t AppendCrowd(const Scene& scene, const NavMeshData* mesh, DebugDrawList& debug)
		{
			if (scene.GetRegistry().view<NavAgentComponent>().empty() && scene.GetRegistry().view<NavObstacleComponent>().empty())
				return 0;
			size_t lines = 0;
			scene.ForEachCanonical([mesh, &debug, &lines](ConstEntity entity)
			{
				if (!entity.IsActive())
					return;
				const glm::vec3 position = TransformSystem::GetWorldPosition(entity);
				if (const NavAgentComponent* agent = entity.TryGetComponent<NavAgentComponent>())
				{
					// Its Radius, else its agent type's (the mesh's first for an empty AgentType), else the crowd's fallback for an agent
					// type the mesh lacks, as the crowd solves it.
					float radius = agent->Radius;
					if (radius <= 0.0f && mesh != nullptr && !mesh->Agents.empty())
					{
						if (agent->AgentType.empty())
							radius = mesh->Agents.front().Radius;
						for (const NavMeshAgent& type : mesh->Agents)
						{
							if (type.Name == agent->AgentType)
								radius = type.Radius;
						}
					}
					if (radius <= 0.0f)
						radius = NavAgentFallbackRadius;
					lines += AddCircle(debug, position, radius, NavigationDebugAgentColor);
					const glm::vec3 lift(0.0f, NavigationDebugLift, 0.0f);
					debug.AddLine(position + lift, position + lift + glm::vec3(agent->Velocity.x, 0.0f, agent->Velocity.z), NavigationDebugAgentColor);
					++lines;
				}
				if (entity.HasComponent<NavObstacleComponent>())
				{
					const std::optional<NavObstacleFootprint> footprint = GetNavObstacleFootprint(entity);
					if (!footprint.has_value())
						return;
					if (footprint->Shape == NavObstacleShape::Cylinder)
					{
						lines += AddCircle(debug, footprint->Center, footprint->Radius, NavigationDebugObstacleColor);
						return;
					}
					const glm::vec2 center(footprint->Center.x, footprint->Center.z);
					const glm::vec2 alongX = footprint->AxisX * footprint->HalfExtents.x;
					const glm::vec2 alongZ = footprint->AxisZ * footprint->HalfExtents.y;
					const std::array<glm::vec2, 4> corners = { center - alongX - alongZ, center + alongX - alongZ, center + alongX + alongZ, center - alongX + alongZ };
					const float height = footprint->Center.y + NavigationDebugLift;
					for (size_t corner = 0; corner < corners.size(); ++corner)
					{
						const glm::vec2 from = corners[corner];
						const glm::vec2 to = corners[(corner + 1) % corners.size()];
						debug.AddLine(glm::vec3(from.x, height, from.y), glm::vec3(to.x, height, to.y), NavigationDebugObstacleColor);
					}
					lines += corners.size();
				}
			});
			return lines;
		}

		// M73: the colour of the passage a polygon or link names (1 + its entry of `states`), or nullopt for 0 (none).
		[[nodiscard]] static std::optional<glm::vec4> GetPassageColor(std::span<const NavPassageState> states, uint16_t passage)
		{
			if (passage == 0 || passage > states.size())
				return std::nullopt;
			return states[passage - 1].Open ? NavigationDebugPassageOpenColor : NavigationDebugPassageClosedColor;
		}

		// Each baked link of `mesh` as an arc in its agent type's colour, or in its passage's (M73).
		static size_t AppendMeshLinks(const NavMeshData& mesh, std::span<const NavPassageState> states, DebugDrawList& debug)
		{
			size_t lines = 0;
			for (size_t agentIndex = 0; agentIndex < mesh.Agents.size(); ++agentIndex)
			{
				for (const NavMeshTile& tile : mesh.Agents[agentIndex].Tiles)
				{
					for (const NavMeshTileLink& link : tile.Links)
					{
						const glm::vec4 color = GetPassageColor(states, link.Passage).value_or(GetNavigationDebugColor(agentIndex, true));
						lines += AddLinkArc(debug, link.Start, link.End, !link.Bidirectional, color);
					}
				}
			}
			return lines;
		}

		// M73: each passage's baked box as its twelve edges (the quad at MinY, the quad at MaxY, then the four verticals), lifted
		// as the mesh's edges are, in its state's colour, in table order.
		static size_t AppendPassageBoxes(const NavMeshData& mesh, std::span<const NavPassageState> states, DebugDrawList& debug)
		{
			size_t lines = 0;
			for (size_t entry = 0; entry < mesh.Passages.size() && entry < states.size(); ++entry)
			{
				const NavMeshPassage& passage = mesh.Passages[entry];
				const glm::vec4 color = states[entry].Open ? NavigationDebugPassageOpenColor : NavigationDebugPassageClosedColor;
				const float bottom = passage.MinY + NavigationDebugLift;
				const float top = passage.MaxY + NavigationDebugLift;
				for (const float height : { bottom, top })
				{
					for (size_t corner = 0; corner < passage.Corners.size(); ++corner)
					{
						const glm::vec2 from = passage.Corners[corner];
						const glm::vec2 to = passage.Corners[(corner + 1) % passage.Corners.size()];
						debug.AddLine(glm::vec3(from.x, height, from.y), glm::vec3(to.x, height, to.y), color);
					}
				}
				for (const glm::vec2& corner : passage.Corners)
					debug.AddLine(glm::vec3(corner.x, bottom, corner.y), glm::vec3(corner.x, top, corner.y), color);
				lines += 3 * passage.Corners.size();
			}
			return lines;
		}

		// Each tile's polygon edges of `mesh` (a shared one once, a portal to a held tile once, from the lower tile), an edge of
		// a passage's polygon in its state's colour (M73).
		static size_t AppendMeshEdges(const NavMeshData& mesh, std::span<const NavPassageState> states, DebugDrawList& debug)
		{
			size_t lines = 0;
			const glm::vec3 lift(0.0f, NavigationDebugLift, 0.0f);
			for (size_t agentIndex = 0; agentIndex < mesh.Agents.size(); ++agentIndex)
			{
				const NavMeshAgent& agent = mesh.Agents[agentIndex];
				for (const NavMeshTile& tile : agent.Tiles)
				{
					const size_t slots = tile.VerticesPerPolygon;
					// A tile's PolygonPassages is empty or one value a polygon (ValidateNavMeshData).
					const auto passageOf = [&tile](size_t polygon) -> uint16_t
					{
						return tile.PolygonPassages.empty() ? uint16_t{ 0 } : tile.PolygonPassages[polygon];
					};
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
								border = !HasTile(agent, x, z);
								if (!border && facesLower)
									continue;
							}
							// An edge between two polygons of a tile is drawn once, from the polygon of the lower index.
							else if (!border && neighbour < polygon)
							{
								continue;
							}
							// M73: the drawing polygon's passage, else (an edge within the tile) the one across it.
							uint16_t passage = passageOf(polygon);
							if (passage == 0 && !border && !IsNavMeshPortal(neighbour))
								passage = passageOf(neighbour);
							const glm::vec4 color = GetPassageColor(states, passage).value_or(GetNavigationDebugColor(agentIndex, border));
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

	glm::vec4 GetNavigationDebugColor(size_t agent, bool border)
	{
		constexpr std::array<glm::vec3, MaxNavAgentTypes> Colors = { glm::vec3(0.1f, 0.85f, 1.0f), glm::vec3(1.0f, 0.55f, 0.1f),
			glm::vec3(1.0f, 0.25f, 0.85f), glm::vec3(0.95f, 0.95f, 0.2f) };
		return glm::vec4(Colors[agent % Colors.size()], border ? 1.0f : 0.4f);
	}

	size_t AppendNavigationDebugDraw(const Scene& scene, AssetManager& assets, DebugDrawList& debug, NavigationDebugDrawLog* log)
	{
		const size_t droppedBefore = debug.GetDroppedCount();
		size_t lines = 0;
		const AssetHandle handle = FindSceneNavMesh(scene);
		AssetRef<NavMeshData> mesh;
		if (handle.IsValid())
		{
			const Result<AssetRef<Asset>> loaded = assets.Load(handle);
			mesh = loaded.has_value() ? AssetCast<NavMeshData>(*loaded) : nullptr;
		}
		// M73: the passages' states as the scene holds them now, for their links', boxes' and polygons' colours.
		std::vector<NavPassageState> states;
		if (mesh != nullptr && !mesh->Passages.empty())
			static_cast<void>(EvaluateNavPassages(scene, mesh->Passages, states));
		// ADR 0079 decision 1, item 1(b): the links before the polygon edges, which on a large mesh fill the list's cap.
		if (mesh != nullptr)
			lines += Utils::AppendMeshLinks(*mesh, states, debug);
		// M51: every authored link, joined or not, white.
		scene.ForEachCanonical([&debug, &lines](ConstEntity entity)
		{
			if (!entity.IsActive())
				return;
			if (const NavLinkComponent* link = entity.TryGetComponent<NavLinkComponent>())
			{
				const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
				lines += Utils::AddLinkArc(debug, glm::vec3(world[3]), glm::vec3(world * glm::vec4(link->End, 1.0f)), !link->Bidirectional,
					NavigationDebugAuthoredLinkColor);
			}
		});
		// M62: the crowd, after the links and before the polygon edges; then (M73) the passages' boxes.
		lines += Utils::AppendCrowd(scene, mesh.get(), debug);
		if (mesh != nullptr)
		{
			lines += Utils::AppendPassageBoxes(*mesh, states, debug);
			lines += Utils::AppendMeshEdges(*mesh, states, debug);
		}
		const size_t dropped = debug.GetDroppedCount() - droppedBefore;
		const AssetHandle shown = mesh != nullptr ? handle : AssetHandle{};
		if (dropped > 0 && (log == nullptr || log->LoggedMesh != shown))
		{
			if (log != nullptr)
				log->LoggedMesh = shown;
			const std::string subject = shown.IsValid() ? std::format("navigation mesh '{}'", assets.GetReferencePath(shown)) : std::string("the scene's NavLinks and crowd");
			ENGINE_CORE_WARN("The navigation view left out {} of the {} line(s) of {} beyond the debug draw list's {} commands, the polygon edges after "
							 "the links, the crowd and the passages' boxes (an editor view logs it once per mesh)",
				dropped, lines, subject, DebugDrawList::MaxCommands);
		}
		return lines;
	}

}
