#include "EnginePCH.h"
#include "Engine/Session/NavigationAgents.h"

#include "Engine/Core/Assert.h"
#include "Engine/Navigation/NavigationCrowd.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Engine/Physics/CharacterController.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationObstacles.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

// The NavigationAgents phase's pass (NavigationAgents.h; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3C).

namespace Engine {

	static_assert(NavAgentFallbackRadius == DefaultNavAgentRadius, "the navigation view draws an agent at the crowd's default radius");

	namespace {

		// One agent of the pass: its entity, its component as read, and what the crowd and the writes need of it.
		struct PassAgent
		{
			entt::entity Handle = entt::null;
			NavAgentComponent Agent{};
			glm::vec3 Position{ 0.0f };
			std::optional<size_t> AgentType{}; // its index in the navigation; nullopt without a navigation or such a type
			// Sits out: a Character agent without a CharacterController, or a position the navigation cannot take. No move, no
			// neighbour, Velocity zero.
			bool SitsOut = false;
		};

		[[nodiscard]] bool IsAgentPosition(const glm::vec3& position)
		{
			return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z)
				&& !glm::any(glm::greaterThan(glm::abs(position), glm::vec3(MaxNavigationCoordinate)));
		}

		[[nodiscard]] bool SameBits(const glm::vec3& a, const glm::vec3& b)
		{
			return std::bit_cast<uint32_t>(a.x) == std::bit_cast<uint32_t>(b.x) && std::bit_cast<uint32_t>(a.y) == std::bit_cast<uint32_t>(b.y)
				&& std::bit_cast<uint32_t>(a.z) == std::bit_cast<uint32_t>(b.z);
		}

		// `velocity` (XZ) as a horizontal velocity, each component within MaxCharacterSpeed.
		[[nodiscard]] glm::vec3 ToHorizontalVelocity(const glm::vec2& velocity)
		{
			const auto clamp = [](float value)
			{
				return std::isfinite(value) ? std::clamp(value, -MaxCharacterSpeed, MaxCharacterSpeed) : 0.0f;
			};
			return glm::vec3(clamp(velocity.x), 0.0f, clamp(velocity.y));
		}

		// The agent type index `agent` names in `navigation`: the first for an empty name.
		[[nodiscard]] std::optional<size_t> FindAgentType(const NavigationWorld* navigation, const NavAgentComponent& agent)
		{
			if (navigation == nullptr || navigation->GetAgentCount() == 0)
				return std::nullopt;
			if (agent.AgentType.empty())
				return size_t{ 0 };
			return navigation->FindAgent(agent.AgentType);
		}

		// Writes `velocity` to the agent's Velocity when its bits change.
		void WriteVelocity(Entity entity, const glm::vec3& velocity)
		{
			if (SameBits(entity.GetComponent<NavAgentComponent>().Velocity, velocity))
				return;
			entity.Patch<NavAgentComponent>([&velocity](NavAgentComponent& agent)
			{
				agent.Velocity = velocity;
			});
		}

		// A cylinder obstacle's velocity (XZ): its character's, else its body's, else zero.
		[[nodiscard]] glm::vec2 GetObstacleVelocity(const PhysicsSystem& physics, UUID entity)
		{
			glm::vec3 velocity(0.0f);
			if (const Result<PhysicsCharacterState> character = physics.GetCharacterState(entity))
				velocity = character->Velocity;
			else if (const Result<glm::vec3> body = physics.GetLinearVelocity(entity))
				velocity = *body;
			const glm::vec2 horizontal(velocity.x, velocity.z);
			return std::isfinite(horizontal.x) && std::isfinite(horizontal.y) ? horizontal : glm::vec2(0.0f);
		}

	}

	std::vector<NavPassageChange> SyncNavigationPassages(Scene& scene, NavigationWorld& navigation)
	{
		std::vector<NavPassageChange> changes;
		const std::span<const NavMeshPassage> table = navigation.GetPassages();
		if (table.empty())
			return changes;
		// The keys are views of the components' strings, applied before anything writes to the scene.
		std::vector<NavigationPassageUpdate> updates;
		scene.AddEntitiesVisited(VisitNavPassageStates(scene, table, [&navigation, &updates](size_t entry, bool open, std::string_view key)
		{
			if (navigation.IsPassageOpen(entry) != open || navigation.GetPassageKey(entry) != key)
				updates.push_back(NavigationPassageUpdate{ .Passage = entry, .Open = open, .Key = key });
		}));
		for (const size_t passage : navigation.UpdatePassageStates(updates))
			changes.push_back(NavPassageChange{ .Passage = table[passage].Entity, .Open = navigation.IsPassageOpen(passage) });
		return changes;
	}

	void StepNavigationAgents(Scene& scene, NavigationWorld* navigation, PhysicsSystem& physics, float deltaTime)
	{
		ENGINE_CORE_ASSERT(deltaTime > 0.0f && std::isfinite(deltaTime), "the NavigationAgents phase's step is positive");
		if (scene.GetRegistry().view<NavAgentComponent>().empty())
			return;
		std::vector<entt::entity> holders;
		scene.CollectCanonical<NavAgentComponent>(holders);
		scene.AddEntitiesVisited(holders.size());

		// Reads, all before any write.
		std::vector<PassAgent> agents;
		agents.reserve(holders.size());
		for (const entt::entity handle : holders)
		{
			const Entity entity(handle, &scene);
			if (!entity.IsValid() || entity.HasComponent<HierarchyDisabledTag>())
				continue;
			PassAgent agent{ .Handle = handle, .Agent = entity.GetComponent<NavAgentComponent>() };
			agent.Position = TransformSystem::GetWorldPosition(entity);
			const bool seated = agent.Agent.Move == NavAgentMove::Character && !entity.HasComponent<CharacterControllerComponent>();
			agent.SitsOut = seated || !IsAgentPosition(agent.Position);
			if (!agent.SitsOut)
				agent.AgentType = FindAgentType(navigation, agent.Agent);
			agents.push_back(std::move(agent));
		}
		if (agents.empty())
			return;

		std::vector<NavObstacleFootprint> footprints;
		scene.AddEntitiesVisited(CollectNavObstacles(scene, footprints));
		std::vector<NavigationCrowdObstacle> obstacles;
		obstacles.reserve(footprints.size());
		for (const NavObstacleFootprint& footprint : footprints)
		{
			NavigationCrowdObstacle obstacle;
			obstacle.Entity = footprint.Entity;
			obstacle.Shape.Shape = footprint.Shape == NavObstacleShape::Box ? NavigationObstacleShape::Box : NavigationObstacleShape::Cylinder;
			obstacle.Shape.Center = glm::vec2(footprint.Center.x, footprint.Center.z);
			obstacle.Shape.MinY = footprint.MinY;
			obstacle.Shape.MaxY = footprint.MaxY;
			obstacle.Shape.Radius = footprint.Radius;
			obstacle.Shape.AxisX = footprint.AxisX;
			obstacle.Shape.AxisZ = footprint.AxisZ;
			obstacle.Shape.HalfExtents = footprint.HalfExtents;
			// A box is avoided as standing still each tick (decision 3B), so only a cylinder reads its velocity.
			if (footprint.Shape == NavObstacleShape::Cylinder)
				obstacle.Velocity = GetObstacleVelocity(physics, footprint.Entity);
			obstacles.push_back(obstacle);
		}

		std::vector<NavigationCrowdAgent> crowd;
		crowd.reserve(agents.size());
		for (const PassAgent& agent : agents)
		{
			if (agent.SitsOut)
				continue;
			const NavAgentComponent& component = agent.Agent;
			NavigationCrowdAgent member;
			member.Entity = Entity(agent.Handle, &scene).GetUUID();
			member.Position = glm::vec2(agent.Position.x, agent.Position.z);
			member.BaseY = agent.Position.y;
			const NavigationAgentType* type = agent.AgentType.has_value() ? &navigation->GetAgentType(*agent.AgentType) : nullptr;
			member.Height = type != nullptr ? type->Height : DefaultNavAgentHeight;
			member.Radius = component.Radius > 0.0f ? component.Radius : (type != nullptr ? type->Radius : DefaultNavAgentRadius);
			member.Velocity = glm::vec2(component.Velocity.x, component.Velocity.z);
			member.DesiredVelocity = glm::vec2(component.DesiredVelocity.x, component.DesiredVelocity.z);
			member.MaxSpeed = component.MaxSpeed;
			member.MaxAcceleration = component.MaxAcceleration;
			member.Priority = component.Priority;
			member.Avoidance = component.Avoidance;
			member.Moves = component.Move == NavAgentMove::Character || (component.Move == NavAgentMove::Engine && agent.AgentType.has_value());
			crowd.push_back(member);
		}
		std::vector<NavigationCrowdResult> results;
		SolveNavigationCrowd(crowd, obstacles, deltaTime, results);

		// Writes, in canonical order.
		size_t solved = 0;
		for (const PassAgent& agent : agents)
		{
			const Entity entity(agent.Handle, &scene);
			if (agent.SitsOut)
			{
				WriteVelocity(entity, glm::vec3(0.0f));
				continue;
			}
			const NavigationCrowdResult& result = results[solved++];
			switch (agent.Agent.Move)
			{
				case NavAgentMove::Engine:
				{
					glm::vec3 velocity(0.0f);
					if (agent.AgentType.has_value())
					{
						NavigationQueryOptions options;
						if (agent.Agent.MinY > NavAgentNoMinY)
							options.MinY = agent.Agent.MinY;
						// M73: its NavAccess's keys and avoidances.
						NavigationPassageAccess access;
						if (const NavAccessComponent* keys = entity.TryGetComponent<NavAccessComponent>(); keys != nullptr && navigation->GetPassageCount() > 0)
						{
							access = navigation->MakePassageAccess(keys->Keys, keys->Avoid, keys->AvoidPassages);
							options.Access = &access;
						}
						// The separated candidate is scene data pushed by any overlap, so it is bounded as a query takes it (the W62.1
						// review's finding 1).
						const glm::vec2 bounded = glm::clamp(result.Candidate, glm::vec2(-MaxNavigationCoordinate), glm::vec2(MaxNavigationCoordinate));
						const glm::vec3 target(bounded.x, agent.Position.y, bounded.y);
						const std::optional<glm::vec3> moved = navigation->MoveAlongSurface(*agent.AgentType, agent.Position, target, options);
						// A position the entity's parents cannot hold (a parent chain whose scale does not invert) is not written:
						// the agent stands, as every other world-position writer refuses it.
						if (moved.has_value() && (SameBits(*moved, agent.Position) || ScriptProxy::ValidateWorldPosition(entity.GetParent(), *moved)))
						{
							if (!SameBits(*moved, agent.Position))
								TransformSystem::SetWorldPosition(entity, *moved);
							velocity = ToHorizontalVelocity(glm::vec2(moved->x - agent.Position.x, moved->z - agent.Position.z) / deltaTime);
						}
					}
					WriteVelocity(entity, velocity);
					break;
				}
				case NavAgentMove::Character:
				{
					glm::vec3 velocity = ToHorizontalVelocity((result.Candidate - glm::vec2(agent.Position.x, agent.Position.z)) / deltaTime);
					if (!physics.MoveCharacter(entity.GetUUID(), velocity, CharacterMoveMode::Walk))
						velocity = glm::vec3(0.0f); // the physics refused the move: the agent stands this tick
					WriteVelocity(entity, velocity);
					break;
				}
				case NavAgentMove::Report:
					WriteVelocity(entity, ToHorizontalVelocity(result.Velocity));
					break;
			}
		}
	}

}
