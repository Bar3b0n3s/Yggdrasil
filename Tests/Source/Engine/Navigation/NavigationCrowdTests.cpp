#include "TestsPCH.h"
#include "Engine/Navigation/NavigationCrowd.h"

#include "Engine/Core/BinaryWriter.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Random.h"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// The crowd's avoidance (Navigation/NavigationCrowd.h; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3B), on value
// types: the agents moved to their candidates each tick, their next tick-start velocity the move over the step, as the
// NavigationAgents phase moves an Engine agent on open ground.

namespace Engine {

	namespace {

		constexpr float Step = 1.0f / 60.0f;
		// How far below the sum of their radii two agents' centres may come: float rounding of a push by the exact overlap.
		constexpr float OverlapTolerance = 1.0e-3f;

		NavigationCrowdAgent MakeAgent(uint64_t id, const glm::vec2& position, const glm::vec2& desired, float radius = 0.5f)
		{
			NavigationCrowdAgent agent;
			agent.Entity = UUID(id);
			agent.Position = position;
			agent.DesiredVelocity = desired;
			agent.Radius = radius;
			agent.MaxSpeed = 3.0f;
			agent.MaxAcceleration = 20.0f;
			return agent;
		}

		// One tick: each agent moved to its candidate, its velocity the move over the step (an Engine agent's on open ground).
		std::vector<NavigationCrowdResult> Advance(std::vector<NavigationCrowdAgent>& agents, std::span<const NavigationCrowdObstacle> obstacles)
		{
			std::vector<NavigationCrowdResult> results;
			SolveNavigationCrowd(agents, obstacles, Step, results);
			for (size_t index = 0; index < agents.size(); ++index)
			{
				if (!agents[index].Moves)
				{
					agents[index].Velocity = results[index].Velocity;
					continue;
				}
				agents[index].Velocity = (results[index].Candidate - agents[index].Position) / Step;
				agents[index].Position = results[index].Candidate;
			}
			return results;
		}

		// The smallest gap between two agents' centres less the sum of their radii (negative when they overlap).
		float GetSmallestGap(const std::vector<NavigationCrowdAgent>& agents)
		{
			float smallest = 1.0e9f;
			for (size_t a = 0; a < agents.size(); ++a)
			{
				for (size_t b = a + 1; b < agents.size(); ++b)
					smallest = std::min(smallest, glm::length(agents[a].Position - agents[b].Position) - (agents[a].Radius + agents[b].Radius));
			}
			return smallest;
		}

		NavigationCrowdObstacle MakeCylinder(uint64_t id, const glm::vec2& center, float radius, const glm::vec2& velocity)
		{
			NavigationCrowdObstacle obstacle;
			obstacle.Entity = UUID(id);
			obstacle.Shape.Shape = NavigationObstacleShape::Cylinder;
			obstacle.Shape.Center = center;
			obstacle.Shape.MinY = -1.0f;
			obstacle.Shape.MaxY = 1.0f;
			obstacle.Shape.Radius = radius;
			obstacle.Velocity = velocity;
			return obstacle;
		}

		// A box's distance from `point` to its outline in XZ (negative inside).
		float GetBoxDistance(const NavigationObstacle& box, const glm::vec2& point)
		{
			const glm::vec2 relative = point - box.Center;
			const glm::vec2 local(glm::dot(relative, box.AxisX), glm::dot(relative, box.AxisZ));
			const glm::vec2 outside = glm::max(glm::abs(local) - box.HalfExtents, glm::vec2(0.0f));
			if (outside.x > 0.0f || outside.y > 0.0f)
				return glm::length(outside);
			return -std::min(box.HalfExtents.x - std::abs(local.x), box.HalfExtents.y - std::abs(local.y));
		}

		void WriteDigestVector(BinaryWriter& digest, const glm::vec2& value)
		{
			digest.WriteF32(value.x);
			digest.WriteF32(value.y);
		}

	}

	TEST_SUITE("Navigation")
	{
		TEST_CASE("NavigationCrowd: two agents head-on pass each other without overlapping")
		{
			std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(-5.0f, 0.0f), glm::vec2(2.0f, 0.0f)),
				MakeAgent(2, glm::vec2(5.0f, 0.0f), glm::vec2(-2.0f, 0.0f)) };
			agents[0].Velocity = glm::vec2(2.0f, 0.0f);
			agents[1].Velocity = glm::vec2(-2.0f, 0.0f);
			float smallest = 1.0e9f;
			for (int tick = 0; tick < 600; ++tick)
			{
				static_cast<void>(Advance(agents, {}));
				smallest = std::min(smallest, GetSmallestGap(agents));
			}
			CHECK(smallest >= -OverlapTolerance);
			// Each went past the other and kept on toward its side.
			CHECK(agents[0].Position.x > 5.0f);
			CHECK(agents[1].Position.x < -5.0f);
		}

		TEST_CASE("NavigationCrowd: an agent's velocity does not depend on the order the agents are given in")
		{
			Random random(0x62C);
			std::vector<NavigationCrowdAgent> agents;
			for (uint64_t id = 1; id <= 24; ++id)
			{
				const glm::vec2 position(random.NextFloat() * 8.0f - 4.0f, random.NextFloat() * 8.0f - 4.0f);
				NavigationCrowdAgent agent = MakeAgent(id * 7919, position, -position * 0.8f, 0.3f + 0.2f * random.NextFloat());
				agent.Velocity = glm::vec2(random.NextFloat() - 0.5f, random.NextFloat() - 0.5f);
				agent.Priority = static_cast<int32_t>(id % 3) * 25;
				agent.Avoidance = id % 7 != 0;
				agent.Moves = id % 5 != 0;
				agents.push_back(agent);
			}
			const std::vector<NavigationCrowdObstacle> obstacles = { MakeCylinder(5, glm::vec2(0.5f, 0.0f), 0.6f, glm::vec2(1.0f, 0.5f)) };
			std::vector<NavigationCrowdResult> forward;
			SolveNavigationCrowd(agents, obstacles, Step, forward);

			std::vector<NavigationCrowdAgent> reversed(agents.rbegin(), agents.rend());
			std::vector<NavigationCrowdResult> backward;
			SolveNavigationCrowd(reversed, obstacles, Step, backward);
			std::vector<NavigationCrowdAgent> shuffled = agents;
			for (size_t index = shuffled.size(); index > 1; --index)
				std::swap(shuffled[index - 1], shuffled[random.NextU32() % index]);
			std::vector<NavigationCrowdResult> mixed;
			SolveNavigationCrowd(shuffled, obstacles, Step, mixed);

			for (size_t index = 0; index < agents.size(); ++index)
			{
				CAPTURE(index);
				CHECK(backward[agents.size() - 1 - index] == forward[index]);
				const auto found = std::find_if(shuffled.begin(), shuffled.end(), [&agents, index](const NavigationCrowdAgent& agent)
				{
					return agent.Entity == agents[index].Entity;
				});
				REQUIRE(found != shuffled.end());
				CHECK(mixed[static_cast<size_t>(found - shuffled.begin())] == forward[index]);
			}
		}

		TEST_CASE("NavigationCrowd: of two neighbours the lower priority takes the whole avoidance, and equals share it")
		{
			// Head-on, slightly off the line, already walking their preferred velocities.
			const auto solve = [](int32_t first, int32_t second)
			{
				std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(-2.0f, 0.1f), glm::vec2(1.5f, 0.0f)),
					MakeAgent(2, glm::vec2(2.0f, -0.1f), glm::vec2(-1.5f, 0.0f)) };
				agents[0].Velocity = agents[0].DesiredVelocity;
				agents[1].Velocity = agents[1].DesiredVelocity;
				agents[0].Priority = first;
				agents[1].Priority = second;
				// No acceleration clamp, so the whole avoidance shows (the W62.1 review's finding 4).
				agents[0].MaxAcceleration = 1000.0f;
				agents[1].MaxAcceleration = 1000.0f;
				std::vector<NavigationCrowdResult> results;
				SolveNavigationCrowd(agents, {}, Step, results);
				return std::pair(glm::length(results[0].Velocity - agents[0].DesiredVelocity), glm::length(results[1].Velocity - agents[1].DesiredVelocity));
			};
			const auto [equalFirst, equalSecond] = solve(50, 50);
			CHECK(equalFirst > 0.01f);
			CHECK(equalSecond > 0.01f);
			CHECK(equalFirst == doctest::Approx(equalSecond).epsilon(1.0e-3));
			// The lower Priority value takes it all: the other keeps its preferred velocity.
			const auto [lowFirst, highSecond] = solve(30, 70);
			CHECK(lowFirst == doctest::Approx(equalFirst + equalSecond).epsilon(1.0e-3));
			CHECK(highSecond == 0.0f);
			const auto [highFirst, lowSecond] = solve(70, 30);
			CHECK(highFirst == 0.0f);
			CHECK(lowSecond == doctest::Approx(equalFirst + equalSecond).epsilon(1.0e-3));

			// Overlapping already, they separate equally whatever their priorities (the W62.1 record): each moves away from the
			// other, and the separation pushes each half the overlap.
			std::vector<NavigationCrowdAgent> pressed = { MakeAgent(1, glm::vec2(0.0f), glm::vec2(0.0f)), MakeAgent(2, glm::vec2(0.6f, 0.0f), glm::vec2(0.0f)) };
			pressed[0].Priority = 30;
			pressed[1].Priority = 70;
			std::vector<NavigationCrowdResult> results;
			SolveNavigationCrowd(pressed, {}, Step, results);
			CHECK(results[0].Velocity.x < 0.0f);
			CHECK(results[1].Velocity.x > 0.0f);
			CHECK(glm::length(results[1].Candidate - results[0].Candidate) >= 1.0f - OverlapTolerance);
			CHECK(results[0].Candidate.x - pressed[0].Position.x == doctest::Approx(pressed[1].Position.x - results[1].Candidate.x).epsilon(1.0e-3));
		}

		TEST_CASE("NavigationCrowd: an agent without Avoidance walks its desired velocity and its neighbours take the whole avoidance")
		{
			// The agent without avoidance has the lower Priority value, which would otherwise make it take the whole avoidance.
			std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(-4.0f, 0.05f), glm::vec2(2.0f, 0.0f)),
				MakeAgent(2, glm::vec2(4.0f, -0.05f), glm::vec2(-2.0f, 0.0f)) };
			agents[0].Avoidance = false;
			agents[0].Priority = 0;
			agents[1].Priority = 100;
			agents[0].Velocity = agents[0].DesiredVelocity;
			agents[1].Velocity = agents[1].DesiredVelocity;
			float smallest = 1.0e9f;
			bool deviated = false;
			for (int tick = 0; tick < 360; ++tick)
			{
				const std::vector<NavigationCrowdResult> results = Advance(agents, {});
				CHECK(results[0].Velocity.x == doctest::Approx(2.0f));
				CHECK(results[0].Velocity.y == doctest::Approx(0.0f));
				CHECK(agents[0].Velocity.x == doctest::Approx(2.0f));
				deviated = deviated || glm::length(results[1].Velocity - agents[1].DesiredVelocity) > 0.01f;
				smallest = std::min(smallest, GetSmallestGap(agents));
			}
			CHECK(deviated);
			CHECK(smallest >= -OverlapTolerance);
		}

		TEST_CASE("NavigationCrowd: an agent avoids a moving cylinder obstacle and stays out of a box obstacle")
		{
			SUBCASE("a cylinder walking through it")
			{
				std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(0.0f), glm::vec2(0.0f)) };
				NavigationCrowdObstacle walker = MakeCylinder(2, glm::vec2(-6.0f, 0.05f), 0.5f, glm::vec2(2.0f, 0.0f));
				float smallest = 1.0e9f;
				bool dodged = false;
				for (int tick = 0; tick < 360; ++tick)
				{
					static_cast<void>(Advance(agents, std::span(&walker, 1)));
					walker.Shape.Center += walker.Velocity * Step;
					smallest = std::min(smallest, glm::length(agents[0].Position - walker.Shape.Center) - 1.0f);
					dodged = dodged || glm::length(agents[0].Position) > 0.1f;
				}
				CHECK(dodged);
				CHECK(smallest >= -OverlapTolerance);
			}
			SUBCASE("a parked box in its way")
			{
				NavigationCrowdObstacle box;
				box.Entity = UUID(9);
				box.Shape.Shape = NavigationObstacleShape::Box;
				box.Shape.Center = glm::vec2(0.0f);
				box.Shape.MinY = -1.0f;
				box.Shape.MaxY = 1.0f;
				// Turned 30 degrees.
				box.Shape.AxisX = glm::vec2(0.8660254f, 0.5f);
				box.Shape.AxisZ = glm::vec2(-0.5f, 0.8660254f);
				box.Shape.HalfExtents = glm::vec2(2.0f, 1.0f);
				std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(-6.0f, 0.3f), glm::vec2(2.5f, 0.0f), 0.4f) };
				float smallest = 1.0e9f;
				for (int tick = 0; tick < 600; ++tick)
				{
					static_cast<void>(Advance(agents, std::span(&box, 1)));
					smallest = std::min(smallest, GetBoxDistance(box.Shape, agents[0].Position) - agents[0].Radius);
				}
				CHECK(smallest >= -OverlapTolerance);
				// It slid along the box's slanted face and round its corner, and walked on past it.
				CHECK(agents[0].Position.x > 4.0f);
			}
		}

		TEST_CASE("NavigationCrowd: coincident agents and an infeasible program take their defined fallbacks")
		{
			SUBCASE("coincident: the lower UUID goes +X")
			{
				std::vector<NavigationCrowdAgent> agents = { MakeAgent(8, glm::vec2(1.0f, 2.0f), glm::vec2(0.0f)),
					MakeAgent(3, glm::vec2(1.0f, 2.0f), glm::vec2(0.0f)) };
				std::vector<NavigationCrowdResult> results;
				SolveNavigationCrowd(agents, {}, Step, results);
				CHECK(results[1].Velocity.x > 0.0f);
				CHECK(results[0].Velocity.x < 0.0f);
				CHECK(results[1].Velocity.y == 0.0f);
				// The separation pushes each half the overlap along X.
				CHECK(results[1].Candidate.x > results[0].Candidate.x);
				CHECK(glm::length(results[1].Candidate - results[0].Candidate) >= 1.0f - OverlapTolerance);
			}
			SUBCASE("an agent and a cylinder obstacle coincident: the agent of the lower UUID goes +X")
			{
				const std::vector<NavigationCrowdAgent> agents = { MakeAgent(3, glm::vec2(0.0f), glm::vec2(0.0f)) };
				const NavigationCrowdObstacle obstacle = MakeCylinder(4, glm::vec2(0.0f), 0.5f, glm::vec2(0.0f));
				std::vector<NavigationCrowdResult> results;
				SolveNavigationCrowd(agents, std::span(&obstacle, 1), Step, results);
				CHECK(results[0].Velocity.x > 0.0f);
				CHECK(results[0].Candidate.x >= 1.0f - OverlapTolerance);
			}
			SUBCASE("infeasible: boxed in by four neighbours that take none of the avoidance")
			{
				std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(0.0f), glm::vec2(0.0f), 0.6f) };
				agents[0].MaxSpeed = 1.0f;
				const glm::vec2 sides[] = { glm::vec2(1.0f, 0.0f), glm::vec2(-1.0f, 0.0f), glm::vec2(0.0f, 1.0f), glm::vec2(0.0f, -1.0f) };
				uint64_t id = 2;
				for (const glm::vec2& side : sides)
				{
					NavigationCrowdAgent neighbour = MakeAgent(id++, side, glm::vec2(0.0f), 0.6f);
					neighbour.Avoidance = false;
					agents.push_back(neighbour);
				}
				std::vector<NavigationCrowdResult> results;
				SolveNavigationCrowd(agents, {}, Step, results);
				// No velocity within MaxSpeed leaves all four: the least violation of the worst line, which the symmetry puts at
				// rest.
				CHECK(std::isfinite(results[0].Velocity.x));
				CHECK(std::isfinite(results[0].Velocity.y));
				CHECK(glm::length(results[0].Velocity) <= 1.0f + 1.0e-5f);
				CHECK(glm::length(results[0].Velocity) < 1.0e-3f);
				// The neighbours (without Avoidance) take none of it and stay at rest.
				for (size_t neighbour = 1; neighbour < results.size(); ++neighbour)
					CHECK(results[neighbour].Velocity == glm::vec2(0.0f));
			}
		}

		TEST_CASE("NavigationCrowd: the velocity change is clamped to MaxAcceleration and the speed to MaxSpeed")
		{
			std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(0.0f), glm::vec2(10.0f, 0.0f)) };
			agents[0].MaxSpeed = 3.0f;
			agents[0].MaxAcceleration = 6.0f;
			std::vector<NavigationCrowdResult> results;
			SolveNavigationCrowd(agents, {}, 0.1f, results);
			CHECK(results[0].Velocity.x == doctest::Approx(0.6f));
			CHECK(results[0].Velocity.y == 0.0f);
			for (int tick = 0; tick < 10; ++tick)
			{
				agents[0].Velocity = results[0].Velocity;
				SolveNavigationCrowd(agents, {}, 0.1f, results);
			}
			CHECK(results[0].Velocity.x == doctest::Approx(3.0f));
			// A tick-start velocity above MaxSpeed (a scene file's) comes back to it at once.
			agents[0].Velocity = glm::vec2(20.0f, 0.0f);
			SolveNavigationCrowd(agents, {}, 0.1f, results);
			CHECK(glm::length(results[0].Velocity) == doctest::Approx(3.0f));
		}

		TEST_CASE("NavigationCrowd: sixty agents scattering from a moving obstacle never come closer than the sum of their radii, and their state after 600 ticks matches its pinned digest")
		{
			Random random(0xC4AB);
			std::vector<NavigationCrowdAgent> agents;
			for (uint64_t id = 0; id < 60; ++id)
			{
				const float column = static_cast<float>(id % 10);
				const float row = static_cast<float>(id / 10);
				const glm::vec2 position(-4.5f + column + 0.3f * (random.NextFloat() - 0.5f), -2.5f + row + 0.3f * (random.NextFloat() - 0.5f));
				// The crabs of a beach: one priority, radii of 0.2 to 0.28 m.
				agents.push_back(MakeAgent(0x1000 + id * 31, position, glm::vec2(0.0f), 0.2f + 0.08f * random.NextFloat()));
			}
			// The cartographer crosses the beach through the crabs at a walk.
			NavigationCrowdObstacle walker = MakeCylinder(0x77, glm::vec2(-12.0f, 0.2f), 0.4f, glm::vec2(2.0f, 0.0f));
			float smallest = 1.0e9f;
			for (int tick = 0; tick < 600; ++tick)
			{
				// Each crab within 4 m flees straight away from the walker; the others stand.
				for (NavigationCrowdAgent& agent : agents)
				{
					const glm::vec2 away = agent.Position - walker.Shape.Center;
					const float distance = glm::length(away);
					agent.DesiredVelocity = distance < 4.0f && distance > 0.0f ? away * (agent.MaxSpeed / distance) : glm::vec2(0.0f);
				}
				static_cast<void>(Advance(agents, std::span(&walker, 1)));
				walker.Shape.Center += walker.Velocity * Step;
				smallest = std::min(smallest, GetSmallestGap(agents));
			}
			CHECK(smallest >= -OverlapTolerance);
			BinaryWriter digest;
			for (const NavigationCrowdAgent& agent : agents)
			{
				WriteDigestVector(digest, agent.Position);
				WriteDigestVector(digest, agent.Velocity);
			}
			const uint64_t value = XXH64(digest.TakeBuffer());
			CAPTURE(value);
			CHECK(value == 0x3af257b7d2aaf588ULL);
		}

		// The W62.1 review's finding 3(c): agents and obstacles whose vertical spans do not overlap ignore each other, in the
		// avoidance and in the separation.
		TEST_CASE("NavigationCrowd: agents and obstacles whose vertical spans do not overlap ignore each other")
		{
			std::vector<NavigationCrowdAgent> agents = { MakeAgent(1, glm::vec2(-2.0f, 0.0f), glm::vec2(2.0f, 0.0f)),
				MakeAgent(2, glm::vec2(2.0f, 0.05f), glm::vec2(-2.0f, 0.0f)), MakeAgent(3, glm::vec2(8.0f, 0.0f), glm::vec2(0.0f)),
				MakeAgent(4, glm::vec2(8.0f, 0.0f), glm::vec2(0.0f)) };
			for (NavigationCrowdAgent& agent : agents)
				agent.MaxAcceleration = 1000.0f;
			agents[1].BaseY = 5.0f; // above the first's span [0, 2]
			agents[3].BaseY = 2.5f; // coincident with the third, above it
			NavigationCrowdObstacle high = MakeCylinder(9, glm::vec2(0.0f, 0.0f), 0.5f, glm::vec2(0.0f));
			high.Shape.MinY = 3.0f;
			high.Shape.MaxY = 4.0f;
			NavigationCrowdObstacle box;
			box.Entity = UUID(10);
			box.Shape.Shape = NavigationObstacleShape::Box;
			box.Shape.Center = glm::vec2(8.0f, 0.0f);
			box.Shape.MinY = -3.0f;
			box.Shape.MaxY = -1.0f;
			box.Shape.HalfExtents = glm::vec2(1.0f);
			const std::array<NavigationCrowdObstacle, 2> obstacles = { high, box };
			std::vector<NavigationCrowdResult> results;
			SolveNavigationCrowd(agents, obstacles, Step, results);
			CHECK(results[0].Velocity == glm::vec2(2.0f, 0.0f));
			CHECK(results[1].Velocity == glm::vec2(-2.0f, 0.0f));
			CHECK(results[2].Velocity == glm::vec2(0.0f));
			CHECK(results[3].Velocity == glm::vec2(0.0f));
			CHECK(results[2].Candidate == agents[2].Position);
			CHECK(results[3].Candidate == agents[3].Position);
			// The same pair at one height is separated.
			agents[3].BaseY = 0.0f;
			SolveNavigationCrowd(agents, obstacles, Step, results);
			CHECK(results[2].Candidate != agents[2].Position);
		}
	}

}
