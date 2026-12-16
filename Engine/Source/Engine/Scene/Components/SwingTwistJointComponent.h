#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/HingeJointComponent.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>

namespace Engine {

	// Registry enum "JointSwingType" (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3A): how a SwingTwistJoint or
	// SixDofJoint limits its swing (Jolt's ESwingType). Shared by both components.
	enum class JointSwingType : uint8_t
	{
		Cone,   // an elliptic cone of the two half angles
		Pyramid // each swing angle within its own limits
	};

	// Registry name "SwingTwistJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A): a ball
	// and socket at Anchor whose swing and twist are limited and motorized, a shoulder or a bucket's bail. The entity's X axis
	// is the twist axis; PlaneHalfConeAngle limits its swing about the entity's Y axis and NormalHalfConeAngle about its Z axis
	// (Jolt's plane axis is the entity's Z), the axes taken when the joint is first made. Requires Transform; excludes the eleven other joints. Angles in
	// degrees, torques in N m. MotorTargetRotation is the entity's frame's rotation relative to where it was made (normalized
	// when used; a zero one is the identity).
	struct SwingTwistJointComponent
	{
		UUID ConnectedBody{}; // EntityRef
		glm::vec3 Anchor = glm::vec3(0.0f);
		JointSwingType SwingType = JointSwingType::Cone;
		float NormalHalfConeAngle = 45.0f; // [0, 180]
		float PlaneHalfConeAngle = 45.0f;  // [0, 180]
		float TwistMinAngle = -45.0f;      // [-180, 180], <= TwistMaxAngle
		float TwistMaxAngle = 45.0f;       // [-180, 180]
		float MaxFrictionTorque = 0.0f;
		JointMotorMode SwingMotor = JointMotorMode::Off;
		JointMotorMode TwistMotor = JointMotorMode::Off;
		glm::quat MotorTargetRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		glm::vec3 MotorTargetAngularVelocity = glm::vec3(0.0f); // deg/s about X, Y and Z
		float MotorMaxTorque = 1000.0f;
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
