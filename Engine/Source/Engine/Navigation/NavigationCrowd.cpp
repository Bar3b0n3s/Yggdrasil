#include "EnginePCH.h"
#include "Engine/Navigation/NavigationCrowd.h"

#include "Engine/Core/Assert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

// The crowd's avoidance (NavigationCrowd.h; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3B), written from the
// decision's description of ORCA's half-planes and linear program.

namespace Engine {

	namespace {

		// Below this a determinant or a length counts as zero.
		constexpr float CrowdEpsilon = 1.0e-5f;

		// A half-plane of velocities: those to the left of the line through Point along the unit Direction are allowed.
		struct CrowdLine
		{
			glm::vec2 Point{ 0.0f };
			glm::vec2 Direction{ 1.0f, 0.0f };
		};

		[[nodiscard]] float Dot(const glm::vec2& a, const glm::vec2& b)
		{
			return a.x * b.x + a.y * b.y;
		}

		[[nodiscard]] float Det(const glm::vec2& a, const glm::vec2& b)
		{
			return a.x * b.y - a.y * b.x;
		}

		[[nodiscard]] bool IsFinite(const glm::vec2& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y);
		}

		// `value` scaled to at most `length` long.
		[[nodiscard]] glm::vec2 ClampLength(const glm::vec2& value, float length)
		{
			const float squared = Dot(value, value);
			if (squared <= length * length)
				return value;
			if (length <= 0.0f)
				return glm::vec2(0.0f);
			return value * (length / std::sqrt(squared));
		}

		[[nodiscard]] bool SpansOverlap(float minA, float maxA, float minB, float maxB)
		{
			return minA <= maxB && minB <= maxA;
		}

		// The X rule: the lower UUID of a coincident pair goes +X, the other -X.
		[[nodiscard]] glm::vec2 GetTieDirection(UUID self, UUID other)
		{
			return self < other ? glm::vec2(1.0f, 0.0f) : glm::vec2(-1.0f, 0.0f);
		}

		// The share of the avoidance (and of a separation push) agent `self` takes against agent `other`: none against a lower
		// Priority value, half against an equal one, all of it against a higher one or a neighbour that avoids nothing.
		[[nodiscard]] float GetShare(const NavigationCrowdAgent& self, const NavigationCrowdAgent& other)
		{
			if (!other.Avoidance)
				return 1.0f;
			if (self.Priority == other.Priority)
				return 0.5f;
			return self.Priority < other.Priority ? 1.0f : 0.0f;
		}

		// The share of the separation (and of the avoidance of a neighbour it already overlaps) agent `self` takes against agent
		// `other`: half, whatever their priorities, so two agents of higher priority pressing one between them give way too;
		// all of it against one that avoids nothing or does not move, which pushes wholly.
		[[nodiscard]] float GetSeparationShare(const NavigationCrowdAgent& /*self*/, const NavigationCrowdAgent& other)
		{
			return other.Moves && other.Avoidance ? 0.5f : 1.0f;
		}

		// A box obstacle's footprint in its own frame: where `point` lies against it. Outside: the outward unit normal at the
		// closest point of its outline and the distance to it (positive). Inside or on it: the outward normal of its nearest
		// side and the negated distance to that side.
		struct BoxContact
		{
			glm::vec2 Normal{ 1.0f, 0.0f };
			float Distance = 0.0f;
		};

		[[nodiscard]] BoxContact GetBoxContact(const NavigationObstacle& box, const glm::vec2& point)
		{
			const glm::vec2 relative = point - box.Center;
			const glm::vec2 local(Dot(relative, box.AxisX), Dot(relative, box.AxisZ));
			const glm::vec2 clamped = glm::clamp(local, -box.HalfExtents, box.HalfExtents);
			const glm::vec2 outside = local - clamped;
			const float outsideSquared = Dot(outside, outside);
			BoxContact contact;
			if (outsideSquared > 0.0f)
			{
				const float distance = std::sqrt(outsideSquared);
				const glm::vec2 normal = outside / distance;
				contact.Normal = box.AxisX * normal.x + box.AxisZ * normal.y;
				contact.Distance = distance;
				return contact;
			}
			const float alongX = box.HalfExtents.x - std::abs(local.x);
			const float alongZ = box.HalfExtents.y - std::abs(local.y);
			if (alongX <= alongZ)
			{
				contact.Normal = local.x < 0.0f ? -box.AxisX : box.AxisX;
				contact.Distance = -alongX;
			}
			else
			{
				contact.Normal = local.y < 0.0f ? -box.AxisZ : box.AxisZ;
				contact.Distance = -alongZ;
			}
			return contact;
		}

		// The ORCA line of an agent with velocity `velocity` against a neighbour at `relativePosition` (its position less the
		// agent's) moving with `relativeVelocity` (the agent's velocity less the neighbour's), `radius` their radii's sum, the
		// agent's share `share`, `tie` the X rule's direction for a coincident pair.
		[[nodiscard]] CrowdLine MakeNeighbourLine(const glm::vec2& velocity, const glm::vec2& relativePosition, const glm::vec2& relativeVelocity, float radius,
			float share, const glm::vec2& tie, float deltaTime)
		{
			const float distanceSquared = Dot(relativePosition, relativePosition);
			const float radiusSquared = radius * radius;
			CrowdLine line;
			glm::vec2 u{ 0.0f };
			if (distanceSquared > radiusSquared)
			{
				// Apart: the velocity obstacle over the horizon, a cone cut off by the disc of radius r / tau at p / tau.
				const glm::vec2 w = relativeVelocity - relativePosition * (1.0f / NavAgentTimeHorizon);
				const float wSquared = Dot(w, w);
				const float along = Dot(w, relativePosition);
				if (along < 0.0f && along * along > radiusSquared * wSquared)
				{
					// The cut-off disc is nearest: its outward normal at w.
					const float wLength = std::sqrt(wSquared);
					const glm::vec2 normal = w / wLength;
					line.Direction = glm::vec2(normal.y, -normal.x);
					u = normal * (radius / NavAgentTimeHorizon - wLength);
				}
				else
				{
					// A leg of the cone is nearest: the left one when w lies left of p.
					const float leg = std::sqrt(distanceSquared - radiusSquared);
					if (Det(relativePosition, w) > 0.0f)
					{
						line.Direction = glm::vec2(relativePosition.x * leg - relativePosition.y * radius, relativePosition.x * radius + relativePosition.y * leg)
							/ distanceSquared;
					}
					else
					{
						line.Direction = -glm::vec2(relativePosition.x * leg + relativePosition.y * radius, -relativePosition.x * radius + relativePosition.y * leg)
							/ distanceSquared;
					}
					u = line.Direction * Dot(relativeVelocity, line.Direction) - relativeVelocity;
				}
			}
			else
			{
				// Overlapping: separate within the step.
				const glm::vec2 w = relativeVelocity - relativePosition * (1.0f / deltaTime);
				const float wLength = std::sqrt(Dot(w, w));
				if (distanceSquared > 0.0f && wLength > CrowdEpsilon)
				{
					const glm::vec2 normal = w / wLength;
					line.Direction = glm::vec2(normal.y, -normal.x);
					u = normal * (radius / deltaTime - wLength);
				}
				else
				{
					// A coincident pair, or a zero w: the X rule, the part of w along it made up to r / dt.
					line.Direction = glm::vec2(tie.y, -tie.x);
					u = tie * (radius / deltaTime - Dot(w, tie));
				}
			}
			line.Point = velocity + u * share;
			return line;
		}

		// The half-plane of a box obstacle for an agent at `position` of `radius` (decision 3B): v . n >= -delta / tau_o, or
		// over the step when the agent overlaps the box's footprint grown by its radius.
		[[nodiscard]] CrowdLine MakeBoxLine(const NavigationObstacle& box, const glm::vec2& position, float radius, float deltaTime)
		{
			const BoxContact contact = GetBoxContact(box, position);
			const float delta = contact.Distance - radius;
			const float bound = delta >= 0.0f ? -delta / NavObstacleTimeHorizon : -delta / deltaTime;
			CrowdLine line;
			line.Direction = glm::vec2(contact.Normal.y, -contact.Normal.x);
			line.Point = contact.Normal * bound;
			return line;
		}

		// Line `index`'s velocity within `radius` that the lines before it allow (their half-planes), nearest `preferred` or,
		// with `optimizeDirection`, farthest along the unit `preferred`; false when there is none.
		[[nodiscard]] bool SolveOnLine(std::span<const CrowdLine> lines, size_t index, float radius, const glm::vec2& preferred, bool optimizeDirection,
			glm::vec2& result)
		{
			const CrowdLine& line = lines[index];
			const float along = Dot(line.Point, line.Direction);
			const float discriminant = along * along + radius * radius - Dot(line.Point, line.Point);
			if (discriminant < 0.0f)
				return false; // the line misses the speed circle
			const float root = std::sqrt(discriminant);
			float low = -along - root;
			float high = -along + root;
			for (size_t earlier = 0; earlier < index; ++earlier)
			{
				const float denominator = Det(line.Direction, lines[earlier].Direction);
				const float numerator = Det(lines[earlier].Direction, line.Point - lines[earlier].Point);
				if (std::abs(denominator) <= CrowdEpsilon)
				{
					if (numerator < 0.0f)
						return false; // parallel, and the earlier line forbids all of it
					continue;
				}
				const float t = numerator / denominator;
				if (denominator >= 0.0f)
					high = std::min(high, t);
				else
					low = std::max(low, t);
				if (low > high)
					return false;
			}
			if (optimizeDirection)
			{
				result = line.Point + line.Direction * (Dot(preferred, line.Direction) > 0.0f ? high : low);
				return true;
			}
			const float t = std::clamp(Dot(line.Direction, preferred - line.Point), low, high);
			result = line.Point + line.Direction * t;
			return true;
		}

		// The velocity within `radius` nearest `preferred` (or, with `optimizeDirection`, farthest along the unit `preferred`)
		// that every line allows, the lines taken in order: the index of the first line no velocity satisfies together with the
		// lines before it (`result` then the velocity before it), or the line count.
		[[nodiscard]] size_t SolvePlane(std::span<const CrowdLine> lines, float radius, const glm::vec2& preferred, bool optimizeDirection, glm::vec2& result)
		{
			if (optimizeDirection)
				result = preferred * radius;
			else
				result = ClampLength(preferred, radius);
			for (size_t index = 0; index < lines.size(); ++index)
			{
				if (Det(lines[index].Direction, lines[index].Point - result) <= 0.0f)
					continue;
				const glm::vec2 previous = result;
				if (!SolveOnLine(lines, index, radius, preferred, optimizeDirection, result))
				{
					result = previous;
					return index;
				}
			}
			return lines.size();
		}

		// When the program is infeasible from line `first` on: the velocity that least violates the worst of the neighbours'
		// lines, the first `heldCount` lines (the boxes') held, over the lines in order.
		void SolveLeastViolation(std::span<const CrowdLine> lines, size_t heldCount, size_t first, float radius, glm::vec2& result)
		{
			float violation = 0.0f;
			std::vector<CrowdLine> projected;
			for (size_t index = first; index < lines.size(); ++index)
			{
				const CrowdLine& line = lines[index];
				if (Det(line.Direction, line.Point - result) <= violation)
					continue;
				projected.assign(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(heldCount));
				for (size_t earlier = heldCount; earlier < index; ++earlier)
				{
					const CrowdLine& other = lines[earlier];
					CrowdLine bisector;
					const float determinant = Det(line.Direction, other.Direction);
					if (std::abs(determinant) <= CrowdEpsilon)
					{
						if (Dot(line.Direction, other.Direction) > 0.0f)
							continue; // parallel and alike: the other adds nothing
						bisector.Point = (line.Point + other.Point) * 0.5f;
					}
					else
					{
						bisector.Point = line.Point + line.Direction * (Det(other.Direction, line.Point - other.Point) / determinant);
					}
					const glm::vec2 direction = other.Direction - line.Direction;
					bisector.Direction = direction / std::sqrt(Dot(direction, direction));
					projected.push_back(bisector);
				}
				const glm::vec2 previous = result;
				if (SolvePlane(projected, radius, glm::vec2(-line.Direction.y, line.Direction.x), true, result) < projected.size())
					result = previous;
				violation = Det(line.Direction, line.Point - result);
			}
		}

		// A uniform XZ grid of points: (cell z, cell x, index) sorted, so a cell's entries are one range.
		class CrowdGrid
		{
		public:
			void Build(std::span<const glm::vec2> points, float cellSize)
			{
				m_CellSize = cellSize;
				m_Entries.clear();
				m_Entries.reserve(points.size());
				for (size_t index = 0; index < points.size(); ++index)
				{
					const auto [x, z] = GetCell(points[index]);
					m_Entries.emplace_back(z, x, static_cast<uint32_t>(index));
				}
				std::sort(m_Entries.begin(), m_Entries.end());
			}

			// Calls `visit(index)` for every point in the 3 x 3 cells around `point`'s.
			template<typename Visit>
			void ForEachNear(const glm::vec2& point, Visit&& visit) const
			{
				const auto [x, z] = GetCell(point);
				for (int64_t row = z - 1; row <= z + 1; ++row)
				{
					for (int64_t column = x - 1; column <= x + 1; ++column)
					{
						auto entry = std::lower_bound(m_Entries.begin(), m_Entries.end(), Entry(row, column, 0));
						for (; entry != m_Entries.end() && std::get<0>(*entry) == row && std::get<1>(*entry) == column; ++entry)
							visit(static_cast<size_t>(std::get<2>(*entry)));
					}
				}
			}
		private:
			using Entry = std::tuple<int64_t, int64_t, uint32_t>;

			[[nodiscard]] std::pair<int64_t, int64_t> GetCell(const glm::vec2& point) const
			{
				return { static_cast<int64_t>(std::floor(point.x / m_CellSize)), static_cast<int64_t>(std::floor(point.y / m_CellSize)) };
			}

			float m_CellSize = 1.0f;
			std::vector<Entry> m_Entries{};
		};

		// A neighbour of an agent: an agent (Obstacle false) or a cylinder obstacle, by index.
		struct CrowdNeighbour
		{
			float DistanceSquared = 0.0f;
			UUID Entity{};
			size_t Index = 0;
			bool Obstacle = false;
		};

		// One push of a separation pass, summed in the order of the pusher's UUID.
		struct CrowdPush
		{
			UUID Pusher{};
			glm::vec2 Push{ 0.0f };
		};

		// The agent's reach toward a neighbour of `otherRadius`.
		[[nodiscard]] float GetReach(const NavigationCrowdAgent& agent, float otherRadius)
		{
			return std::min(agent.MaxSpeed * NavAgentTimeHorizon + agent.Radius + otherRadius, MaxNavAgentNeighbourDistance);
		}

		// The avoidance velocity of agent `self` (decision 3B).
		[[nodiscard]] glm::vec2 SolveAgent(std::span<const NavigationCrowdAgent> agents, std::span<const NavigationCrowdObstacle> obstacles, const CrowdGrid& grid,
			size_t self, float deltaTime)
		{
			const NavigationCrowdAgent& agent = agents[self];
			const glm::vec2 preferred = ClampLength(agent.DesiredVelocity, agent.MaxSpeed);
			glm::vec2 result = preferred;
			if (agent.Avoidance)
			{
				const float top = agent.BaseY + agent.Height;
				// The boxes within reach, by UUID.
				std::vector<std::pair<UUID, CrowdLine>> boxes;
				const float boxReach = std::min(agent.MaxSpeed * NavAgentTimeHorizon + agent.Radius, MaxNavAgentNeighbourDistance);
				for (const NavigationCrowdObstacle& obstacle : obstacles)
				{
					if (obstacle.Shape.Shape != NavigationObstacleShape::Box || !SpansOverlap(agent.BaseY, top, obstacle.Shape.MinY, obstacle.Shape.MaxY))
						continue;
					if (GetBoxContact(obstacle.Shape, agent.Position).Distance >= boxReach)
						continue;
					boxes.emplace_back(obstacle.Entity, MakeBoxLine(obstacle.Shape, agent.Position, agent.Radius, deltaTime));
				}
				std::sort(boxes.begin(), boxes.end(), [](const auto& a, const auto& b)
				{
					return a.first < b.first;
				});

				// The neighbours within reach, the nearest MaxNavAgentNeighbours by (squared distance, UUID).
				std::vector<CrowdNeighbour> neighbours;
				grid.ForEachNear(agent.Position, [&agents, &agent, &neighbours, self, top](size_t other)
				{
					if (other == self)
						return;
					const NavigationCrowdAgent& neighbour = agents[other];
					if (!SpansOverlap(agent.BaseY, top, neighbour.BaseY, neighbour.BaseY + neighbour.Height))
						return;
					const glm::vec2 offset = neighbour.Position - agent.Position;
					const float distanceSquared = Dot(offset, offset);
					const float reach = GetReach(agent, neighbour.Radius);
					if (distanceSquared < reach * reach)
						neighbours.push_back(CrowdNeighbour{ .DistanceSquared = distanceSquared, .Entity = neighbour.Entity, .Index = other, .Obstacle = false });
				});
				for (size_t index = 0; index < obstacles.size(); ++index)
				{
					const NavigationCrowdObstacle& obstacle = obstacles[index];
					if (obstacle.Shape.Shape != NavigationObstacleShape::Cylinder || !SpansOverlap(agent.BaseY, top, obstacle.Shape.MinY, obstacle.Shape.MaxY))
						continue;
					const glm::vec2 offset = obstacle.Shape.Center - agent.Position;
					const float distanceSquared = Dot(offset, offset);
					const float reach = GetReach(agent, obstacle.Shape.Radius);
					if (distanceSquared < reach * reach)
						neighbours.push_back(CrowdNeighbour{ .DistanceSquared = distanceSquared, .Entity = obstacle.Entity, .Index = index, .Obstacle = true });
				}
				std::sort(neighbours.begin(), neighbours.end(), [](const CrowdNeighbour& a, const CrowdNeighbour& b)
				{
					return std::tie(a.DistanceSquared, a.Entity) < std::tie(b.DistanceSquared, b.Entity);
				});
				if (neighbours.size() > MaxNavAgentNeighbours)
					neighbours.resize(MaxNavAgentNeighbours);

				std::vector<CrowdLine> lines;
				lines.reserve(boxes.size() + neighbours.size());
				for (const auto& box : boxes)
					lines.push_back(box.second);
				for (const CrowdNeighbour& neighbour : neighbours)
				{
					if (neighbour.Obstacle)
					{
						const NavigationCrowdObstacle& obstacle = obstacles[neighbour.Index];
						lines.push_back(MakeNeighbourLine(agent.Velocity, obstacle.Shape.Center - agent.Position, agent.Velocity - obstacle.Velocity,
							agent.Radius + obstacle.Shape.Radius, 1.0f, GetTieDirection(agent.Entity, obstacle.Entity), deltaTime));
						continue;
					}
					const NavigationCrowdAgent& other = agents[neighbour.Index];
					const glm::vec2 offset = other.Position - agent.Position;
					const float reach = agent.Radius + other.Radius;
					const float share = Dot(offset, offset) <= reach * reach ? GetSeparationShare(agent, other) : GetShare(agent, other);
					if (share <= 0.0f)
						continue; // a lower Priority value takes the whole avoidance
					lines.push_back(MakeNeighbourLine(agent.Velocity, other.Position - agent.Position, agent.Velocity - other.Velocity, agent.Radius + other.Radius,
						share, GetTieDirection(agent.Entity, other.Entity), deltaTime));
				}
				const size_t failed = SolvePlane(lines, agent.MaxSpeed, preferred, false, result);
				if (failed < lines.size())
					SolveLeastViolation(lines, boxes.size(), failed, agent.MaxSpeed, result);
			}
			// The change from the tick-start velocity within MaxAcceleration x dt, the speed within MaxSpeed.
			const glm::vec2 change = ClampLength(result - agent.Velocity, agent.MaxAcceleration * deltaTime);
			glm::vec2 velocity = ClampLength(agent.Velocity + change, agent.MaxSpeed);
			if (!IsFinite(velocity))
				velocity = glm::vec2(0.0f);
			return velocity;
		}

		// The push that moves `candidate` (of `radius`) out of `obstacle`'s footprint grown by the radius; zero outside it.
		[[nodiscard]] glm::vec2 GetObstaclePush(const NavigationCrowdObstacle& obstacle, UUID agent, const glm::vec2& candidate, float radius)
		{
			if (obstacle.Shape.Shape == NavigationObstacleShape::Cylinder)
			{
				const glm::vec2 offset = candidate - obstacle.Shape.Center;
				const float reach = radius + obstacle.Shape.Radius;
				const float distanceSquared = Dot(offset, offset);
				if (distanceSquared >= reach * reach)
					return glm::vec2(0.0f);
				const float distance = std::sqrt(distanceSquared);
				const glm::vec2 direction = distance > 0.0f ? offset / distance : GetTieDirection(agent, obstacle.Entity);
				return direction * (reach - distance);
			}
			const BoxContact contact = GetBoxContact(obstacle.Shape, candidate);
			if (contact.Distance >= radius)
				return glm::vec2(0.0f);
			return contact.Normal * (radius - contact.Distance);
		}

	}

	void SolveNavigationCrowd(std::span<const NavigationCrowdAgent> agents, std::span<const NavigationCrowdObstacle> obstacles, float deltaTime,
		std::vector<NavigationCrowdResult>& results)
	{
		ENGINE_CORE_ASSERT(deltaTime > 0.0f && std::isfinite(deltaTime), "the crowd's step is positive");
		results.assign(agents.size(), NavigationCrowdResult{});
		if (agents.empty())
			return;

		// The avoidance: every velocity from the tick-start inputs (Jacobi), neighbours through a grid as wide as the
		// largest reach.
		float largestReach = 0.0f;
		float largestRadius = 0.0f;
		std::vector<glm::vec2> points(agents.size());
		for (size_t index = 0; index < agents.size(); ++index)
		{
			const NavigationCrowdAgent& agent = agents[index];
			ENGINE_CORE_ASSERT(IsFinite(agent.Position) && IsFinite(agent.Velocity) && IsFinite(agent.DesiredVelocity) && agent.Radius > 0.0f,
				"a crowd agent's values are finite and its radius positive");
			points[index] = agent.Position;
			largestRadius = std::max(largestRadius, agent.Radius);
		}
		for (const NavigationCrowdAgent& agent : agents)
			largestReach = std::max(largestReach, GetReach(agent, largestRadius));
		CrowdGrid grid;
		grid.Build(points, std::max(largestReach, CrowdEpsilon));
		for (size_t index = 0; index < agents.size(); ++index)
			results[index].Velocity = SolveAgent(agents, obstacles, grid, index, deltaTime);

		// The separation over the candidates, in Jacobi passes.
		for (size_t index = 0; index < agents.size(); ++index)
		{
			const NavigationCrowdAgent& agent = agents[index];
			const glm::vec2 candidate = agent.Moves ? agent.Position + results[index].Velocity * deltaTime : agent.Position;
			points[index] = IsFinite(candidate) ? candidate : agent.Position;
		}
		std::vector<glm::vec2> pushes(agents.size());
		std::vector<CrowdPush> received;
		for (uint32_t pass = 0; pass < NavAgentSeparationPasses; ++pass)
		{
			grid.Build(points, std::max(2.0f * largestRadius, CrowdEpsilon));
			bool pushed = false;
			for (size_t index = 0; index < agents.size(); ++index)
			{
				const NavigationCrowdAgent& agent = agents[index];
				pushes[index] = glm::vec2(0.0f);
				if (!agent.Moves || !agent.Avoidance)
					continue;
				received.clear();
				const glm::vec2 candidate = points[index];
				const float top = agent.BaseY + agent.Height;
				grid.ForEachNear(candidate, [&agents, &agent, &points, &received, index, candidate, top](size_t other)
				{
					if (other == index)
						return;
					const NavigationCrowdAgent& neighbour = agents[other];
					if (!SpansOverlap(agent.BaseY, top, neighbour.BaseY, neighbour.BaseY + neighbour.Height))
						return;
					const glm::vec2 offset = candidate - points[other];
					const float reach = agent.Radius + neighbour.Radius;
					const float distanceSquared = Dot(offset, offset);
					if (distanceSquared >= reach * reach)
						return;
					const float share = GetSeparationShare(agent, neighbour);
					if (share <= 0.0f)
						return;
					const float distance = std::sqrt(distanceSquared);
					const glm::vec2 direction = distance > 0.0f ? offset / distance : GetTieDirection(agent.Entity, neighbour.Entity);
					received.push_back(CrowdPush{ .Pusher = neighbour.Entity, .Push = direction * ((reach - distance) * share) });
				});
				for (const NavigationCrowdObstacle& obstacle : obstacles)
				{
					if (!SpansOverlap(agent.BaseY, top, obstacle.Shape.MinY, obstacle.Shape.MaxY))
						continue;
					const glm::vec2 push = GetObstaclePush(obstacle, agent.Entity, candidate, agent.Radius);
					if (push != glm::vec2(0.0f))
						received.push_back(CrowdPush{ .Pusher = obstacle.Entity, .Push = push });
				}
				std::sort(received.begin(), received.end(), [](const CrowdPush& a, const CrowdPush& b)
				{
					return a.Pusher < b.Pusher;
				});
				for (const CrowdPush& push : received)
					pushes[index] += push.Push;
				pushed = pushed || !received.empty();
			}
			if (!pushed)
				break;
			for (size_t index = 0; index < agents.size(); ++index)
			{
				const glm::vec2 moved = points[index] + pushes[index];
				if (IsFinite(moved))
					points[index] = moved;
			}
		}
		for (size_t index = 0; index < agents.size(); ++index)
			results[index].Candidate = points[index];
	}

}
