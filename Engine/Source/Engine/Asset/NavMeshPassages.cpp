#include "EnginePCH.h"
#include "Engine/Asset/NavMeshPassages.h"

#include "Engine/Core/Assert.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string>

// Passages in the navigation bake (NavMeshPassages.h; Docs/Decisions/0097-m73-doors-that-change-paths.md decisions 3C and 3J).

namespace Engine {

	namespace Utils {

		// The unit vector along `vector`, or zero for a zero vector.
		[[nodiscard]] static glm::vec2 GetNavBoxAxis(glm::vec2 vector)
		{
			const float length = std::sqrt(glm::dot(vector, vector));
			return length > 0.0f ? vector / length : glm::vec2(0.0f);
		}

		// `corners` (+X +Z, +X -Z, -X -Z, -X +Z in the box's yawed axes, NavBakeModifier's order) grown by `grow` metres along
		// the box's own two axes.
		[[nodiscard]] static std::array<glm::vec2, 4> GrowNavBox(const std::array<glm::vec2, 4>& corners, float grow)
		{
			if (grow == 0.0f)
				return corners;
			const glm::vec2 alongX = GetNavBoxAxis(corners[0] - corners[3]) * grow;
			const glm::vec2 alongZ = GetNavBoxAxis(corners[0] - corners[1]) * grow;
			return { corners[0] + alongX + alongZ, corners[1] + alongX - alongZ, corners[2] - alongX - alongZ, corners[3] - alongX + alongZ };
		}

		// Whether the projections of `a` and `b` onto the normals of `edges`' edges overlap on every one (touching counts).
		[[nodiscard]] static bool OverlapOnNormals(const std::array<glm::vec2, 4>& edges, const std::array<glm::vec2, 4>& a, const std::array<glm::vec2, 4>& b)
		{
			for (size_t current = 0; current < edges.size(); ++current)
			{
				const glm::vec2 edge = edges[(current + 1) % edges.size()] - edges[current];
				const glm::vec2 normal(-edge.y, edge.x);
				if (normal.x == 0.0f && normal.y == 0.0f)
					continue;
				float minA = std::numeric_limits<float>::max();
				float maxA = std::numeric_limits<float>::lowest();
				float minB = std::numeric_limits<float>::max();
				float maxB = std::numeric_limits<float>::lowest();
				for (size_t corner = 0; corner < 4; ++corner)
				{
					const float projectedA = glm::dot(a[corner], normal);
					const float projectedB = glm::dot(b[corner], normal);
					minA = std::min(minA, projectedA);
					maxA = std::max(maxA, projectedA);
					minB = std::min(minB, projectedB);
					maxB = std::max(maxB, projectedB);
				}
				if (maxA < minB || maxB < minA)
					return false;
			}
			return true;
		}

		// The squared distance from `point` to the segment from `a` to `b`.
		[[nodiscard]] static float GetSquaredSegmentDistance(glm::vec2 point, glm::vec2 a, glm::vec2 b)
		{
			const glm::vec2 edge = b - a;
			const float length = glm::dot(edge, edge);
			const float along = length > 0.0f ? std::clamp(glm::dot(point - a, edge) / length, 0.0f, 1.0f) : 0.0f;
			const glm::vec2 offset = point - (a + edge * along);
			return glm::dot(offset, offset);
		}

		// The squared distance from `point` to the box `corners` (0 inside it).
		[[nodiscard]] static float GetSquaredNavBoxDistance(const std::array<glm::vec2, 4>& corners, glm::vec2 point)
		{
			if (IsInsideNavBox(corners, point))
				return 0.0f;
			float nearest = std::numeric_limits<float>::max();
			for (size_t current = 0; current < corners.size(); ++current)
				nearest = std::min(nearest, GetSquaredSegmentDistance(point, corners[current], corners[(current + 1) % corners.size()]));
			return nearest;
		}

	}

	bool DoNavBoxesOverlap(const std::array<glm::vec2, 4>& a, const std::array<glm::vec2, 4>& b, float grow)
	{
		const std::array<glm::vec2, 4> grownA = Utils::GrowNavBox(a, grow);
		const std::array<glm::vec2, 4> grownB = Utils::GrowNavBox(b, grow);
		return Utils::OverlapOnNormals(grownA, grownA, grownB) && Utils::OverlapOnNormals(grownB, grownA, grownB);
	}

	bool IsInsideNavBox(const std::array<glm::vec2, 4>& corners, glm::vec2 point)
	{
		bool inside = false;
		for (size_t current = 0, previous = corners.size() - 1; current < corners.size(); previous = current++)
		{
			const glm::vec2& a = corners[current];
			const glm::vec2& b = corners[previous];
			if ((a.y > point.y) != (b.y > point.y) && point.x < (b.x - a.x) * (point.y - a.y) / (b.y - a.y) + a.x)
				inside = !inside;
		}
		return inside;
	}

	Result<std::vector<NavPassageColour>> ColourNavPassages(const NavPassageColourRequest& request, std::span<const NavMeshPassage> passages,
		std::span<const uint8_t> banded)
	{
		ENGINE_CORE_ASSERT(banded.size() == passages.size(), "ColourNavPassages: {} band flags for {} passages", banded.size(), passages.size());
		ENGINE_CORE_ASSERT(request.LowestFreeArea >= 1, "ColourNavPassages: area 0 is Recast's null area, never a colour");
		const std::array<glm::vec2, 4> tile = { glm::vec2(request.Max.x, request.Max.y), glm::vec2(request.Max.x, request.Min.y),
			glm::vec2(request.Min.x, request.Min.y), glm::vec2(request.Min.x, request.Max.y) };
		std::vector<NavPassageColour> colours(passages.size());
		std::vector<size_t> meeting;
		for (size_t index = 0; index < passages.size(); ++index)
		{
			if (DoNavBoxesOverlap(passages[index].Corners, tile))
				meeting.push_back(index);
		}
		bool fits = true;
		for (size_t position = 0; position < meeting.size(); ++position)
		{
			const size_t index = meeting[position];
			// The colours of the passages before it (UUID order) whose boxes, grown by a cell, touch its own.
			std::array<bool, 64> taken{};
			for (size_t earlier = 0; earlier < position; ++earlier)
			{
				const size_t other = meeting[earlier];
				if (!DoNavBoxesOverlap(passages[index].Corners, passages[other].Corners, request.CellSize))
					continue;
				taken[colours[other].Even] = true;
				taken[colours[other].Odd] = true;
			}
			const size_t needed = banded[index] != 0 ? 2 : 1;
			std::array<uint8_t, 2> picked{};
			size_t found = 0;
			for (int area = NavPassageHighestColourArea; area >= static_cast<int>(request.LowestFreeArea) && found < needed; --area)
			{
				if (!taken[static_cast<size_t>(area)])
					picked[found++] = static_cast<uint8_t>(area);
			}
			if (found < needed)
			{
				fits = false;
				break;
			}
			colours[index] = NavPassageColour{ .Even = picked[0], .Odd = needed == 2 ? picked[1] : picked[0] };
		}
		if (fits)
			return colours;
		std::string named;
		for (const size_t index : meeting)
			named += std::format("{}{}", named.empty() ? "" : ", ", passages[index].Entity.ToString());
		const int free = std::max(0, static_cast<int>(NavPassageHighestColourArea) - static_cast<int>(request.LowestFreeArea) + 1);
		return MakeError(ErrorCode::Validation, "the {} NavPassages meeting the tile ({}) need more area ids than the {} the mesh's costs and bands leave free", meeting.size(),
			named, free);
	}

	NavPassageAssignment AssignNavPassagePolygons(std::span<const uint8_t> areas, std::span<const glm::vec2> centroids, std::span<const NavPassageColour> colours,
		std::span<const NavMeshPassage> passages, std::span<const uint8_t> passageAreas)
	{
		ENGINE_CORE_ASSERT(areas.size() == centroids.size(), "AssignNavPassagePolygons: {} areas for {} centroids", areas.size(), centroids.size());
		ENGINE_CORE_ASSERT(colours.size() == passages.size() && passageAreas.size() == passages.size(),
			"AssignNavPassagePolygons: {} colours and {} areas for {} passages", colours.size(), passageAreas.size(), passages.size());
		// The passages of each colour, in UUID order.
		std::array<std::vector<size_t>, 64> byColour{};
		for (size_t index = 0; index < colours.size(); ++index)
		{
			if (!colours[index].IsColoured())
				continue;
			byColour[colours[index].Even].push_back(index);
			if (colours[index].Odd != colours[index].Even)
				byColour[colours[index].Odd].push_back(index);
		}
		NavPassageAssignment assignment;
		assignment.Passages.assign(areas.size(), 0);
		assignment.Areas.assign(areas.begin(), areas.end());
		for (size_t polygon = 0; polygon < areas.size(); ++polygon)
		{
			if (areas[polygon] >= byColour.size() || byColour[areas[polygon]].empty())
				continue;
			const std::vector<size_t>& candidates = byColour[areas[polygon]];
			// The box that holds the centroid, else the nearest; ties go to the first in UUID order.
			size_t chosen = candidates.front();
			float nearest = std::numeric_limits<float>::max();
			for (const size_t candidate : candidates)
			{
				const float distance = Utils::GetSquaredNavBoxDistance(passages[candidate].Corners, centroids[polygon]);
				if (distance < nearest)
				{
					nearest = distance;
					chosen = candidate;
				}
				if (distance == 0.0f)
					break;
			}
			assignment.Passages[polygon] = static_cast<uint16_t>(chosen + 1);
			assignment.Areas[polygon] = passageAreas[chosen];
		}
		return assignment;
	}

}
