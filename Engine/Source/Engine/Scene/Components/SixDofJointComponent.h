#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry enum "SixDofAxisMode" (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3A): what one axis of a SixDofJoint allows.
	enum class SixDofAxisMode : uint8_t
	{
		Free,    // no limit
		Limited, // between its lower and upper limit
		Fixed    // no motion
	};

	// Registry struct "SixDofTranslationAxis" (M69, decision 3A): one translation axis of a SixDofJoint, in metres along the
	// entity's X, Y or Z axis from where the joint was made. A Limited axis's limits give by a spring of LimitFrequency (Hz, 0
	// rigid) and LimitDamping. The motor drives to MotorTargetVelocity (m/s) or MotorTargetPosition (m), pushing as
	// MotorDirection allows; MaxFriction (N) resists the motion while it is Off.
	struct SixDofTranslationAxis
	{
		SixDofAxisMode Mode = SixDofAxisMode::Free;
		float LowerLimit = 0.0f; // m, <= UpperLimit while Limited
		float UpperLimit = 0.0f;
		float LimitFrequency = 0.0f; // Hz, [0, 1000]
		float LimitDamping = 0.0f;   // [0, 1000]
		float MaxFriction = 0.0f;    // N
		JointMotorMode Motor = JointMotorMode::Off;
		JointMotorDirection MotorDirection = JointMotorDirection::Both;
		float MotorTargetVelocity = 0.0f; // m/s
		float MotorTargetPosition = 0.0f; // m

		bool operator==(const SixDofTranslationAxis&) const = default;
	};

	// Registry struct "SixDofRotationAxis" (M69, decision 3A): one rotation axis of a SixDofJoint, in degrees about the entity's
	// X (the twist), Y or Z axis. No limit spring (Jolt springs translation limits only); with the Cone swing type the Y and Z
	// limits are symmetric, from UpperAngle. The rotation axes' Position targets compose one target orientation.
	struct SixDofRotationAxis
	{
		SixDofAxisMode Mode = SixDofAxisMode::Free;
		float LowerAngle = 0.0f; // [-180, 180], <= UpperAngle while Limited
		float UpperAngle = 0.0f;
		float MaxFriction = 0.0f; // N m
		JointMotorMode Motor = JointMotorMode::Off;
		JointMotorDirection MotorDirection = JointMotorDirection::Both;
		float MotorTargetVelocity = 0.0f; // deg/s
		float MotorTargetAngle = 0.0f;    // [-180, 180]

		bool operator==(const SixDofRotationAxis&) const = default;
	};

	// Registry name "SixDofJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A): joins the
	// body at Anchor with each of its three translations and three rotations free, limited or fixed, each with a motor: a
	// drawer, a crane's trolley, a shock absorber. Its frame is the entity's X (the twist axis) and Y axes, taken when the
	// joint is first made. Requires Transform; excludes the eleven other joints. The translation motors push with at most
	// MotorMaxForce (N) and the rotation motors with at most MotorMaxTorque (N m), all through a spring of MotorFrequency
	// and MotorDamping when Position.
	struct SixDofJointComponent
	{
		UUID ConnectedBody{}; // EntityRef
		glm::vec3 Anchor = glm::vec3(0.0f);
		JointSwingType SwingType = JointSwingType::Cone;
		SixDofTranslationAxis TranslationX{};
		SixDofTranslationAxis TranslationY{};
		SixDofTranslationAxis TranslationZ{};
		SixDofRotationAxis RotationX{};
		SixDofRotationAxis RotationY{};
		SixDofRotationAxis RotationZ{};
		float MotorMaxForce = 1000.0f;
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
