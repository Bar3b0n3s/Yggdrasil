#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace Engine {

	// M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3C): the bounds of an AnimatorIk's registered fields.
	// Limbs: the most two-bone chains it poses. The look-at's axes are refused below MinAnimatorIkAxisLength or when the sine
	// of the angle between them is below MinAnimatorIkAxisSine (a type rule, so no write path stores one the solver cannot
	// frame). The pelvis drop and the probes' reach are in metres, the look's limits in degrees.
	inline constexpr uint32_t MaxAnimatorIkLimbs = 4;
	inline constexpr float MinAnimatorIkAxisLength = 1e-4f;
	inline constexpr float MinAnimatorIkAxisSine = 1e-3f;
	inline constexpr float MaxAnimatorIkPelvisDrop = 2.0f;
	inline constexpr float MaxAnimatorIkProbeLength = 10.0f;

	// Registry struct "AnimatorIkLimb": one two-bone chain, by joint name (at most MaxSkeletonJointNameBytes of UTF-8, matched
	// exactly as FindSkeletonJoint matches): Root (a thigh, an upper arm), Mid (its shin, its forearm), Tip (its foot, its
	// hand), each an ancestor of the next. Its goal is Position and Rotation in Target's space, or in world space without a
	// Target; with Ground, the ground under its animated tip (Scene/AnimatorIk.h) instead, and Target, Position and Rotation
	// are not read.
	struct AnimatorIkLimb
	{
		std::string Root{};
		std::string Mid{};
		std::string Tip{};
		UUID Target{};                                          // EntityRef; null: Position and Rotation are in world space
		glm::vec3 Position = glm::vec3(0.0f);                   // metres, in Target's space or world space
		glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f); // the tip's goal rotation, in the same space, unit
		glm::vec3 Pole = glm::vec3(0.0f);                       // the bend direction in the Animator entity's space; zero keeps the pose's
		float Weight = 1.0f;                                    // [0, 1]
		float RotationWeight = 0.0f;                            // [0, 1]: how far the tip turns to the goal's rotation
		bool Ground = false;                                    // the goal comes from the ground under the animated tip
	};

	// Registry struct "AnimatorIkLookAt": a head (and, when named, a neck above it and two eyes below it) turned toward a
	// point: Position in Target's space, or in world space without a Target. Forward and Up are the head's axes in its own
	// joint space (the eyes take the same axes in theirs). An empty Head looks at nothing.
	struct AnimatorIkLookAt
	{
		std::string Head{};
		std::string Neck{};
		std::string LeftEye{};
		std::string RightEye{};
		UUID Target{};                                   // EntityRef; null: Position is in world space
		glm::vec3 Position = glm::vec3(0.0f);            // metres
		glm::vec3 Forward = glm::vec3(0.0f, 0.0f, 1.0f); // non-zero, not parallel to Up
		glm::vec3 Up = glm::vec3(0.0f, 1.0f, 0.0f);
		float MaxYaw = 70.0f;      // degrees, [0, 180]
		float MaxPitch = 40.0f;    // degrees, [0, 90]
		float EyeMaxAngle = 25.0f; // degrees, [0, 90]
		float NeckShare = 0.4f;    // [0, 1]
		float TurnSpeed = 0.0f;    // degrees per second, [0, 3600]; 0 turns at once
		float Weight = 1.0f;       // [0, 1]
	};

	// Registry struct "AnimatorIkGround": the ground placement of the limbs with Ground (Scene/AnimatorIk.h).
	struct AnimatorIkGround
	{
		std::string Pelvis{};              // the joint lowered toward the lower foot
		std::vector<std::string> Layers{}; // the physics layers the probes hit, by name; empty: every layer
		float ProbeAbove = 0.5f;           // metres, [0, MaxAnimatorIkProbeLength]: a probe starts this far above the animated tip
		float ProbeBelow = 0.75f;          // metres, [0, MaxAnimatorIkProbeLength]: and reaches this far below it
		float FootHeight = 0.08f;          // metres, [0, 1]: the tip joint's height above its sole
		float MaxPelvisDrop = 0.4f;        // metres, [0, MaxAnimatorIkPelvisDrop]
		float PelvisSpeed = 1.6f;          // metres per second, [0, 100]; 0 drops at once
		float AlignToSlope = 1.0f;         // [0, 1]: how far a foot's goal rotation turns from world up onto the ground's normal
		float Weight = 1.0f;               // [0, 1]: the placement's weight, times each grounded limb's own
	};

	// Registry name "AnimatorIk", version 1, category Animation (M57, Docs/Decisions/0077-m57-ik-and-additive-layers.md
	// decision 3C; Architecture §5.3): inverse kinematics on its entity's Animator, solved in the AnimationSystem phase of the
	// fixed step after the layers' pose and before M41's attaching pass (Scene/AnimatorIk.h), in Play and Simulate. Requires
	// Animator. Limbs: at most MaxAnimatorIkLimbs two-bone chains, each put on a target, a world goal or the ground; LookAt: a
	// head, neck and eyes turned toward a point within limits; Ground: how grounded limbs probe and how far the pelvis drops.
	// Scripts animate the weights and goals each tick (AnimatorIk:SetLimbTarget, SetLimbWeight and SetLookAt, or the fields).
	// PelvisOffset and LookDirection are engine-written state, read-only to scripts, automation and the inspector
	// (FieldMeta::ReadOnly), serialized and hashed: they carry the pelvis's easing and the look's turn between ticks, so a
	// replay needs no hidden state. A joint name the Skeleton lacks, a limb that is no chain, a grounded limb without a
	// Pelvis, an unknown layer and a look-at naming a neck or eyes without a head are ANIMATION_IK_INVALID.
	struct AnimatorIkComponent
	{
		std::vector<AnimatorIkLimb> Limbs{}; // at most MaxAnimatorIkLimbs, solved in order
		AnimatorIkLookAt LookAt{};
		AnimatorIkGround Ground{};
		float PelvisOffset = 0.0f;                 // read-only: metres, in [-MaxAnimatorIkPelvisDrop, 0], the pelvis's current drop
		glm::vec3 LookDirection = glm::vec3(0.0f); // read-only: unit, in the Animator entity's space; zero before the first look
	};

}
