#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/HingeJointComponent.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace Engine {

	// Registry enum "PathJointRotation" (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3A): what a PathJoint does with its
	// body's rotation (Jolt's EPathRotationConstraintType).
	enum class PathJointRotation : uint8_t
	{
		Free,           // every rotation free
		AroundTangent,  // it turns only about the path's tangent
		AroundNormal,   // it turns only about the path's normal
		AroundBinormal, // it turns only about the path's binormal
		ToPath,         // it keeps its rotation relative to the path's frame where it rides (a cart on a track)
		Fixed           // it keeps its rotation relative to ConnectedBody
	};

	// Registry struct "PathJointPoint" (M69, decision 3A): one point of a PathJoint's Hermite path, in the joint entity's space
	// as it is when the joint is first made: the position (m), the tangent along the path (its length shapes the curve) and
	// the normal across it.
	struct PathJointPoint
	{
		glm::vec3 Position = glm::vec3(0.0f);
		glm::vec3 Tangent = glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);

		bool operator==(const PathJointPoint&) const = default;
	};

	// Registry name "PathJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A): the body's
	// point Anchor rides a Hermite path through Points, held by ConnectedBody (null: the world): a mine cart on its track, a
	// lift on a curved rail. The path is fixed in ConnectedBody's space where it stands when the joint is first made; the body
	// attaches at the path point nearest its Anchor. Requires Transform; excludes the eleven other joints. The motor drives along
	// the path at MotorTargetVelocity (m/s) or to MotorTargetPosition (m along the path from its first point; wrapped by a
	// looping path's length, clamped to another's), pushing as MotorDirection allows; MaxFrictionForce (N) resists the motion
	// while it is Off.
	struct PathJointComponent
	{
		UUID ConnectedBody{}; // EntityRef
		glm::vec3 Anchor = glm::vec3(0.0f);
		std::vector<PathJointPoint> Points{ PathJointPoint{}, PathJointPoint{ .Position = glm::vec3(1.0f, 0.0f, 0.0f) } };
		bool Looping = false;
		PathJointRotation Rotation = PathJointRotation::Free;
		float MaxFrictionForce = 0.0f;
		JointMotorMode Motor = JointMotorMode::Off;
		JointMotorDirection MotorDirection = JointMotorDirection::Both;
		float MotorTargetVelocity = 0.0f; // m/s
		float MotorTargetPosition = 0.0f; // m along the path
		float MotorMaxForce = 1000.0f;
		float MotorFrequency = 2.0f;
		float MotorDamping = 1.0f;
		bool CollideConnected = false;
		float BreakForce = 0.0f; // N; 0 never breaks
		float BreakTorque = 0.0f;
		bool Broken = false;
		uint32_t VelocitySteps = 0; // [0, 255]
		uint32_t PositionSteps = 0; // [0, 255]
	};

}
