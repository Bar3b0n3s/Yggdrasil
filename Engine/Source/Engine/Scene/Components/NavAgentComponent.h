#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>

namespace Engine {

	// How the NavigationAgents phase moves a NavAgent at its avoidance velocity (M62, Docs/Decisions/0083-m62-wildlife-crowds.md
	// decision 3C).
	enum class NavAgentMove : uint8_t
	{
		Engine,    // along its agent type's navigation mesh: the entity is placed on the mesh's surface each tick
		Character, // through its CharacterController: the velocity is the character's walk (PhysicsSystem::MoveCharacter)
		Report     // nowhere: the engine only writes Velocity, and the script moves the entity (a leap across a link)
	};

	// The radius an agent takes when its Radius is 0 and no agent type gives one (metres): the crowd's DefaultNavAgentRadius
	// (Navigation/NavigationCrowd.h), which Scene does not include, for the navigation view; Session/NavigationAgents.cpp
	// checks that the two agree.
	inline constexpr float NavAgentFallbackRadius = 0.5f;
	// The default of NavAgent.MinY (metres): far below anything, so it leaves out no polygon.
	inline constexpr float NavAgentNoMinY = -1.0e9f;
	// The bounds of NavAgent's numeric fields (its Radius is at most MaxNavAgentRadius, Asset/NavMeshData.h).
	inline constexpr float MaxNavAgentSpeed = 100.0f;         // m/s
	inline constexpr float MinNavAgentAcceleration = 0.1f;    // m/s^2
	inline constexpr float MaxNavAgentAcceleration = 1000.0f; // m/s^2
	inline constexpr int32_t MaxNavAgentPriority = 100;

	// Registry name "NavAgent", version 1, category Navigation after NavLink (M62, Docs/Decisions/0083-m62-wildlife-crowds.md
	// decision 3A; S14's crowds): an agent of the crowd that the NavigationAgents phase (step 4d) moves each tick at its
	// avoidance velocity. Scripts steer: they write DesiredVelocity toward the path's next corner (Navigation.FindPath), and
	// the engine avoids every other agent and every NavObstacle (first-party ORCA, Navigation/NavigationCrowd.h), moves the
	// entity by Move and writes Velocity. Every agent avoids every other, whatever its agent type. Requires Transform;
	// script-visible, Velocity read only.
	struct NavAgentComponent
	{
		// The Navigation component's agent type whose mesh an Engine agent walks, whose height every agent's vertical span takes
		// (DefaultNavAgentHeight without a mesh or such a type) and whose radius it takes when Radius is 0 (at most
		// MaxNavAgentNameLength bytes); empty: the mesh's first.
		std::string AgentType{};
		float Radius = 0.0f;           // metres, [0, MaxNavAgentRadius]; 0: the agent type's, or DefaultNavAgentRadius
		float MaxSpeed = 3.5f;         // m/s, [0, MaxNavAgentSpeed]
		float MaxAcceleration = 20.0f; // m/s^2, [MinNavAgentAcceleration, MaxNavAgentAcceleration]
		// m/s, each component within MaxCharacterSpeed; written by scripts: its horizontal part is the preferred velocity.
		glm::vec3 DesiredVelocity = glm::vec3(0.0f);
		// m/s, horizontal; written by the engine each tick (read only to scripts, automation and the inspector).
		glm::vec3 Velocity = glm::vec3(0.0f);
		bool Avoidance = true; // false: walks DesiredVelocity through the crowd, and its neighbours take the whole avoidance
		// [0, MaxNavAgentPriority]: of two neighbours apart, the lower takes the whole avoidance and equals half each; two that
		// already overlap share it, and their separation, equally (Navigation/NavigationCrowd.h).
		int32_t Priority = 50;
		NavAgentMove Move = NavAgentMove::Engine;
		// metres, within MaxNavigationCoordinate: an Engine agent never enters a polygon whose surface dips below it (a tide's
		// water line, as a query's MinY); the default leaves out nothing.
		float MinY = NavAgentNoMinY;
	};

}
