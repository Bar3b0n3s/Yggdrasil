#include "EnginePCH.h"
#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Physics/CharacterController.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/PhysicsBodySettings.h"
#include "Engine/Scene/Private/PhysicsSystemState.h"

#include <cmath>
#include <utility>

// The script-facing character functions of the play session (Architecture §9.6; §11.5 CharacterController:Move,
// IsGrounded, GetGroundNormal, GetVelocity, M36's GetGroundCollider, IsSqueezed and GetSqueezingBody, M48's MoveFree, and
// M55's GetRideBody). The characters' lifecycle (creation in canonical order among the bodies, rebuilds, teleports, updates,
// rides and write-back) belongs to the step phases in PhysicsSystem.cpp.

namespace Engine {

	UUID PhysicsSystem::State::FindCharacterOwner(BodyHandle body) const
	{
		const auto found = InnerBodies.find(body.GetValue());
		return found != InnerBodies.end() ? found->second : UUID();
	}

	bool PhysicsSystem::State::AwaitsCharacter(UUID entity) const
	{
		if (Characters.contains(entity))
			return false;
		const ConstEntity found = std::as_const(*Specification.RuntimeScene).FindEntityByID(entity);
		return found.IsValid() && !found.HasComponent<HierarchyDisabledTag>() && found.HasComponent<CharacterControllerComponent>();
	}

	Status PhysicsSystem::MoveCharacter(UUID entity, const glm::vec3& velocity, CharacterMoveMode mode)
	{
		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3D): a controller added this tick takes the move, which its
		// character's first update consumes (PreStep makes the character in item 1 and updates it in item 5), or which goes
		// with the controller.
		const auto found = m_State->Characters.find(entity);
		const bool present = found != m_State->Characters.end() && m_State->IsPresent(entity);
		if (!present && !m_State->AwaitsCharacter(entity))
			return MakeError(ErrorCode::NotFound, "entity {} has no character", entity);
		if (!Utils::IsFinite(velocity))
			return MakeError(ErrorCode::InvalidArgument, "the velocity ({}, {}, {}) is not finite", velocity.x, velocity.y, velocity.z);
		if (std::abs(velocity.x) > MaxCharacterSpeed || std::abs(velocity.y) > MaxCharacterSpeed || std::abs(velocity.z) > MaxCharacterSpeed)
		{
			return MakeError(ErrorCode::InvalidArgument, "the velocity ({}, {}, {}) is out of range: each component must be at most {} m/s", velocity.x,
				velocity.y, velocity.z, MaxCharacterSpeed);
		}
		m_State->PendingMoves[entity] = PhysicsCharacterMove{ .Velocity = velocity, .Mode = mode };
		return {};
	}

	PhysicsCharacterState PhysicsSystem::State::MakeCharacterState(const CharacterController& controller) const
	{
		const CharacterGroundState ground = controller.GetGroundState();
		PhysicsCharacterState state{ .IsGrounded = ground.IsGrounded,
			.GroundNormal = ground.GroundNormal,
			.Velocity = controller.GetVelocity(),
			.LastMove = controller.GetLastMove() };
		// M54: the terrain layer of the ground's cell, beside its collider.
		if (ground.IsGrounded && ground.GroundLayer != NoTerrainLayer)
			state.GroundLayer = static_cast<int32_t>(ground.GroundLayer);
		// M36: the collider entity of the ground, resolved as a query hit on it is (a character's inner body names the
		// character; a disabled or destroyed ground names none).
		if (ground.IsGrounded && ground.GroundBody.IsValid())
		{
			if (const std::optional<PhysicsOverlapHit> hit = ResolveHit(ground.GroundBody, ground.GroundCollider))
				state.GroundCollider = hit->Entity;
		}
		// M36 W36.2: the squeeze, and the owner of the body that squeezes. Never a character's inner body: it is placed, never
		// moved at a velocity of its own, so it pushes nothing (CharacterController.h, the squeeze's pushers).
		const CharacterSqueeze squeeze = controller.GetSqueeze();
		state.IsSqueezed = squeeze.IsSqueezed;
		if (squeeze.IsSqueezed)
		{
			// The body may be gone since the update (FindBody verifies what an index names; this handle is the controller's).
			if (const auto body = Bodies.find(squeeze.Body.GetValue()); body != Bodies.end() && IsPresent(body->second.Owner))
				state.SqueezedBy = body->second.Owner;
		}
		// M55: the owner of the body the character rode in its last tick (never a character's inner body or a foliage body,
		// which are not ridden), and its air momentum.
		const CharacterRide ride = controller.GetRide();
		if (ride.Body.IsValid())
		{
			if (const auto body = Bodies.find(ride.Body.GetValue()); body != Bodies.end() && IsPresent(body->second.Owner))
				state.RideBody = body->second.Owner;
		}
		state.AirMomentum = ride.AirMomentum;
		return state;
	}

	Result<PhysicsCharacterState> PhysicsSystem::GetCharacterState(UUID entity) const
	{
		const auto found = m_State->Characters.find(entity);
		if (found != m_State->Characters.end() && m_State->IsPresent(entity))
			return m_State->MakeCharacterState(*found->second.Controller);
		// M62 (decision 3D): until the physics makes the character of a controller added this tick, it answers as a character in
		// the air: the default state (not grounded, the up normal, no velocity, ground, squeeze, ride or air momentum).
		if (m_State->AwaitsCharacter(entity))
			return PhysicsCharacterState{};
		return MakeError(ErrorCode::NotFound, "entity {} has no character", entity);
	}

}
