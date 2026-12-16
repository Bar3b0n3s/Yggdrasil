#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Scene/NavigationPassages.h"

#include <vector>

// The NavigationAgents phase's pass (M62, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3C; PlaySessionPhase
// NavigationAgents, step 4d): the scene's NavAgents and NavObstacles read, the crowd solved (Navigation/NavigationCrowd.h)
// and each agent moved by its Move. M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3E): first the sync of the
// mesh's passages (SyncNavigationPassages), whose changes the session hands to the scripts, then the crowd, an Engine agent's
// moves under its entity's NavAccess. It lives in Session because Scene does not include Navigation; it keeps no state.

namespace Engine {

	class NavigationWorld;
	class PhysicsSystem;
	class Scene;

	// One tick of `deltaTime` seconds (above 0, asserted) of `scene`'s crowd, `navigation` the session's (null without one):
	//   - The live guard: without a NavAgent on an effectively enabled entity, nothing further is read or written, so a scene
	//     without agents steps and hashes as before.
	//   - Reads, all before any write: the NavAgents and NavObstacles of effectively enabled entities not pending destruction
	//     in canonical order (Scene::CollectCanonical, each holder counted in EntitiesVisited), positions by
	//     TransformSystem::GetWorldPosition, and a cylinder obstacle's velocity from `physics` (a character's, else a body's,
	//     else zero; Scene/NavigationObstacles.h leaves out an obstacle on an agent's entity). An agent's radius is its Radius,
	//     else its agent type's, else DefaultNavAgentRadius; its height its agent type's, else DefaultNavAgentHeight; its
	//     agent type AgentType's index in `navigation` (the first when empty). A Character agent without a
	//     CharacterController sits out (no move, no neighbour), as does an agent whose position is not finite or lies beyond
	//     the navigation's coordinates. An Engine agent whose agent type `navigation` lacks stands (it is solved as standing).
	//   - Writes, in canonical order: an Engine agent is moved along its mesh to its candidate by one
	//     NavigationWorld::MoveAlongSurface under its MinY and placed there by TransformSystem::SetWorldPosition (no write when
	//     the position keeps its bits), its Velocity the move's XZ over the step (zero when it stands); a Character agent's
	//     Velocity is (candidate - position) in XZ over the step, each component within MaxCharacterSpeed, handed to
	//     PhysicsSystem::MoveCharacter as a Walk (its Transform never written); a Report agent's Velocity is its avoidance
	//     velocity. Velocity is written only when its bits change. Main thread.
	// M73: an Engine agent moves under its entity's NavAccess (NavigationWorld::MakePassageAccess of its Keys, Avoid and
	// AvoidPassages), so a closed passage stops it unless it holds the key.
	void StepNavigationAgents(Scene& scene, NavigationWorld* navigation, PhysicsSystem& physics, float deltaTime);

	// M73 (decision 3E): the sync of `navigation`'s passages from `scene`: every entry of the world's table evaluated in place
	// (Scene/NavigationPassages.h's VisitNavPassageStates over NavigationWorld::GetPassages, its visits counted in
	// EntitiesVisited; no copy of the table, keys compared as views of the components' strings), and only the entries whose
	// state differs from the world's handed to NavigationWorld::UpdatePassageStates (the W73.2 review, finding 8). Returns the
	// changes (the passage's entity and its new open state) in the passage table's order, which the scripts must hear.
	// Nothing without a passage. The session's start and each scene replacement call it once without an event; the
	// NavigationAgents phase each fixed step, before the crowd. Main thread.
	[[nodiscard]] std::vector<NavPassageChange> SyncNavigationPassages(Scene& scene, NavigationWorld& navigation);

}
