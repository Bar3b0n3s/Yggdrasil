#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Navigation/NavigationWorld.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

// The crowd's avoidance (M62, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3B; S14's crowds): first-party ORCA
// (optimal reciprocal collision avoidance) over value types, ECS-agnostic, which the NavigationAgents phase
// (Session/NavigationAgents.h) feeds each tick with the scene's agents and obstacles and whose velocities and candidate
// positions it applies.
//   - Each agent's neighbours are the agents and cylinder obstacles within its reach (MaxSpeed x NavAgentTimeHorizon plus
//     both radii, at most MaxNavAgentNeighbourDistance) whose vertical spans overlap its own, found through a uniform XZ grid
//     as wide as the largest reach; the MaxNavAgentNeighbours nearest are kept, by squared distance, then UUID. Every box
//     obstacle within its reach whose span overlaps counts.
//   - A neighbour gives a half-plane of velocities (its velocity obstacle's ORCA line over NavAgentTimeHorizon, or over the
//     step when the two overlap), the agent's share of the avoidance by priority: half between equal priorities, all of it
//     against a higher Priority value, a neighbour without Avoidance or a cylinder obstacle, none against a lower one (no
//     line). Two agents that already overlap take half each whatever their priorities (all of it against one without
//     Avoidance or one that does not move), as the separation does. A box gives one half-plane from the closest point of its
//     outline over NavObstacleTimeHorizon (over the step when the agent overlaps it). An agent without Avoidance takes no
//     line.
//   - A 2D linear program takes the velocity nearest the preferred one (DesiredVelocity clamped to MaxSpeed) within MaxSpeed
//     that satisfies every half-plane, the boxes' first (by UUID), then the neighbours' in their order; when none does, the
//     velocity that least violates the worst neighbour line, the boxes' held. The change from the tick-start Velocity is then
//     clamped to MaxAcceleration x the step, and the result to MaxSpeed.
//   - Then up to NavAgentSeparationPasses passes push the moving agents' candidates (position + velocity x step) apart:
//     each pair closer than its radii's sum, spans overlapping, by the overlap, half each whatever their priorities (so two
//     agents of higher priority pressing one between them give way too), and each agent out of every obstacle's footprint
//     grown by its radius. An agent that does not move, or has no Avoidance, is pushed by none and pushes others wholly.
// Deterministic by construction: every velocity and push comes from the tick's inputs only (Jacobi), so the result does not
// depend on the order of the agents; neighbours and sums are ordered by (squared distance or UUID); a coincident pair, or a
// zero relative velocity in the overlapping case, takes +X for the lower UUID and -X for the other; any non-finite velocity is
// zero and any non-finite candidate the agent's position. Float arithmetic and std::sqrt only, under the precise model. No
// state is kept between calls.

namespace Engine {

	// The horizon over which an agent avoids another agent or a cylinder obstacle (seconds).
	inline constexpr float NavAgentTimeHorizon = 2.0f;
	// The horizon over which an agent avoids a box obstacle (seconds).
	inline constexpr float NavObstacleTimeHorizon = 1.0f;
	// The neighbours an agent avoids at most, the nearest first.
	inline constexpr uint32_t MaxNavAgentNeighbours = 10;
	// The farthest an agent looks for neighbours (metres).
	inline constexpr float MaxNavAgentNeighbourDistance = 30.0f;
	// The separation passes over the candidates at most.
	inline constexpr uint32_t NavAgentSeparationPasses = 4;
	// An agent's radius and height without a mesh or a matching agent type (metres).
	inline constexpr float DefaultNavAgentRadius = 0.5f;
	inline constexpr float DefaultNavAgentHeight = 2.0f;

	// One agent of the crowd, in world space (a NavAgent as the phase reads it at its tick's start).
	struct NavigationCrowdAgent
	{
		UUID Entity{};
		glm::vec2 Position{ 0.0f }; // XZ
		float BaseY = 0.0f;         // its vertical span: [BaseY, BaseY + Height]
		float Height = DefaultNavAgentHeight;
		float Radius = DefaultNavAgentRadius; // above 0
		glm::vec2 Velocity{ 0.0f };           // the tick-start Velocity (XZ)
		glm::vec2 DesiredVelocity{ 0.0f };    // XZ; the solver clamps it to MaxSpeed for the preferred velocity
		float MaxSpeed = 0.0f;                // m/s, at least 0
		float MaxAcceleration = 0.0f;         // m/s^2, above 0
		int32_t Priority = 50;
		bool Avoidance = true;
		// false: the agent stands this tick (a Report agent, an Engine agent off its mesh): its candidate is its position,
		// and the separation pushes it by none.
		bool Moves = true;
	};

	// One obstacle of the crowd: its shape in world space and its velocity (XZ; a box's is not read: a box is avoided as
	// standing still each tick).
	struct NavigationCrowdObstacle
	{
		UUID Entity{};
		NavigationObstacle Shape{};
		glm::vec2 Velocity{ 0.0f };
	};

	// An agent's answer: its avoidance velocity (XZ) and its candidate, where it ends the tick after the separation (its
	// position when it does not move).
	struct NavigationCrowdResult
	{
		glm::vec2 Velocity{ 0.0f };
		glm::vec2 Candidate{ 0.0f };

		bool operator==(const NavigationCrowdResult&) const = default;
	};

	// Solves one tick of `deltaTime` seconds (above 0, asserted) for `agents` (distinct entities; every value finite and
	// every radius above 0, asserted) among `obstacles`: `results` gets one entry per agent, in the agents' order.
	void SolveNavigationCrowd(std::span<const NavigationCrowdAgent> agents, std::span<const NavigationCrowdObstacle> obstacles, float deltaTime,
		std::vector<NavigationCrowdResult>& results);

}
