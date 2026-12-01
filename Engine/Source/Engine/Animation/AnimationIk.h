#pragma once

#include "Engine/Animation/AnimationPose.h"
#include "Engine/Asset/SkeletonData.h"
#include "Engine/Core/Base.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <optional>

// Inverse kinematics over a pose (M57, Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3B): a two-bone limb put on
// a goal, a head, neck and eyes turned toward a point within limits, and the turn of a direction by at most an angle, the
// look's smoothing. Pure and ECS-agnostic like the rest of the module: each solver reads a SkeletonData and an
// AnimationPose (the blended local pose of an Animator) and rewrites only the local rotations of the joints it poses, so the
// joints between them (a twist joint between a thigh and its shin) keep their local transforms. Every position, direction
// and rotation is in model space, the Animator entity's space, as the joint model transforms are (AnimationPose.h).
//
// A joint's model position is ComputeJointModelTransform's translation; its model rotation the product of the local
// rotations from its root down (ComputeJointModelRotation): a joint's scale moves its children but never turns them, so
// under a non-uniformly scaled joint a solve is as close as that rotation is to the matrix's.
//
// Determinism (§1.3, §4.12): the simulation path, so only IEEE-exact operations, sqrt and Core/DetMath (AnimationSampling.h's
// determinism paragraph): the two-bone solve is arithmetic and sqrt alone (the triangle's projection and the shortest
// rotation between two unit vectors, no trigonometry); the look-at's angles come from DetMath::ATan2 and its rotations from
// DetMath::SinCos of half angles; every ACos argument is clamped to [-1, 1]. The same skeleton, pose and goals give
// bit-identical poses in Debug, Release and Dist ("AnimationIk: solved poses hash to their committed digest in every
// configuration").

namespace Engine {

	// The reach of a two-bone chain is kept within [|l1 - l2| (1 + TwoBoneIkReachMargin), (l1 + l2) (1 - TwoBoneIkReachMargin)]
	// of its root, l1 and l2 its bones' lengths, so a straightened limb never flips its bend.
	inline constexpr float TwoBoneIkReachMargin = 1e-4f;
	// The shortest bone, distance or direction (metres in model space) the solvers turn by; below it a joint is left as
	// the pose holds it.
	inline constexpr float MinIkLength = 1e-6f;

	// A two-bone chain of a skeleton, by joint index: Root (a thigh, an upper arm), Mid (the shin, the forearm) below it and
	// Tip (the foot, the hand) below Mid, each a strict ancestor of the next (IsTwoBoneIkChain).
	struct TwoBoneIkChain
	{
		uint32_t Root = 0;
		uint32_t Mid = 0;
		uint32_t Tip = 0;

		bool operator==(const TwoBoneIkChain&) const = default;
	};

	// What a two-bone chain reaches for, in model space.
	struct TwoBoneIkGoal
	{
		glm::vec3 Position{ 0.0f };                   // the tip's goal
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f }; // the tip's goal model rotation, unit; reached by RotationWeight
		// The direction the middle joint bends toward; zero keeps the pose's own bend: the middle joint's offset from the
		// line of the root and the tip, or +Z for a straight chain.
		glm::vec3 Pole{ 0.0f };
		float Weight = 1.0f;         // [0, 1]: the solved local rotations blended from the pose's by it
		float RotationWeight = 0.0f; // [0, 1]: how far the tip's model rotation turns toward Rotation
	};

	// Whether `chain` names three joints of `skeleton`, Root a strict ancestor of Mid and Mid a strict ancestor of Tip. Pure.
	[[nodiscard]] bool IsTwoBoneIkChain(const SkeletonData& skeleton, const TwoBoneIkChain& chain);

	// Puts `chain`'s tip on `goal` (M57 decision 3B). The bone lengths l1 (root to mid) and l2 (mid to tip) come from the
	// pose; the reach, the distance from the root to the goal, is clamped as TwoBoneIkReachMargin says. The middle joint's
	// goal is the triangle's apex: (reach^2 + l1^2 - l2^2) / (2 reach) along the goal's direction and the rest of l1 along the
	// bend direction, Pole (or the pose's bend, or +Z, or +X, the first whose part perpendicular to the goal's direction
	// is not negligible) made perpendicular to that direction. The root's model rotation turns by the shortest rotation that
	// carries the middle joint onto its goal, then the middle joint's by the one that carries the tip onto its goal; the
	// tip's model rotation then turns toward goal.Rotation by RotationWeight (normalized linear interpolation along the
	// shorter arc). Each of the three local rotations is finally blended from the pose's by Weight as BlendAnimationPose
	// blends (copied at Weight 1); the tip's local rotation stays bit for bit at RotationWeight 0. Returns whether the pose
	// changed: Weight 0, a chain IsTwoBoneIkChain refuses, a pose shorter than the skeleton, a bone shorter than MinIkLength,
	// a goal within MinIkLength of the root or whose distance is not finite, or bones whose clamped reach is empty leave the
	// pose as it is, bit for bit. Pure apart from `pose`.
	bool SolveTwoBoneIk(const SkeletonData& skeleton, AnimationPose& pose, const TwoBoneIkChain& chain, const TwoBoneIkGoal& goal);

	// The joints of a look-at: the head and, when present, a neck above it and two eyes below it.
	struct LookAtIkJoints
	{
		uint32_t Head = 0;
		std::optional<uint32_t> Neck{};
		std::optional<uint32_t> LeftEye{};
		std::optional<uint32_t> RightEye{};
	};

	// What a look-at turns toward, in model space, and how far.
	struct LookAtIkGoal
	{
		glm::vec3 Point{ 0.0f };
		// The head's forward and up axes in the head joint's own space (the eyes take the same axes in theirs): non-zero and
		// not parallel, or the solve leaves the pose as it is.
		glm::vec3 Forward{ 0.0f, 0.0f, 1.0f };
		glm::vec3 Up{ 0.0f, 1.0f, 0.0f };
		float MaxYaw = 0.0f;      // radians, [0, pi]: the most the head turns about its up axis
		float MaxPitch = 0.0f;    // radians, [0, pi / 2]: the most it tilts toward or away from its up axis
		float EyeMaxAngle = 0.0f; // radians, [0, pi / 2]: the most an eye looks away from the head's new forward
		float NeckShare = 0.0f;   // [0, 1]: the share of the yaw and pitch the neck takes
		float Weight = 1.0f;      // [0, 1]: the solved local rotations blended from the pose's by it
	};

	// Turns the head toward `goal`.Point (M57 decision 3B). The yaw axis u is the head's Up in its parent's frame (Up turned by
	// the head joint's rest rotation, then by its parent's model rotation), so a head its clip tilts still turns about its
	// neck's up; f is the head's animated forward (its model rotation times Forward), l its part perpendicular to u, s = u x l
	// the side, and e = DetMath::ATan2(f.u, f.l) the animated forward's elevation. For the direction d from the head to the
	// point, the yaw is DetMath::ATan2(d.s, d.l) about u and the pitch DetMath::ATan2(d.u, |d - (d.u) u|) - e about l x u (so
	// it counts from the animated forward), each clamped to its limit (a negative limit read as 0). The neck, when present,
	// turns by NeckShare of both (in model space, about the same axes); the head's yaw and pitch are then measured again from
	// its new position in the same frame and clamped the same way, and its model rotation becomes the turn of pitch then yaw
	// times its animated one, so beyond its limits the head holds at them. Each eye then turns, by the shortest rotation, from
	// its forward toward the point, kept within EyeMaxAngle of the head's new forward. Each rotation comes from DetMath::SinCos
	// of its half angle. The local rotations of the joints it turned are blended from the pose's by Weight; a joint it did not
	// turn (a neck at NeckShare 0, a skipped eye) keeps its rotation bit for bit. Returns whether the pose changed: Weight 0,
	// joints the skeleton lacks, a pose shorter than the skeleton, a zero or parallel Forward and Up, an animated forward along
	// the yaw axis, or a point within MinIkLength of the head leave the pose as it is, bit for bit. Pure apart from `pose`.
	bool SolveLookAt(const SkeletonData& skeleton, AnimationPose& pose, const LookAtIkJoints& joints, const LookAtIkGoal& goal);

	// `from` turned toward `to` by at most `maxRadians` (the look's smoothing, decision 3F): the angle between the two unit
	// directions is DetMath::ACos of their clamped dot product, and beyond `maxRadians` the shortest rotation between them is
	// taken that share of the way (SlerpQuaternion). A `from` shorter than MinIkLength (no direction yet) gives `to`; a `to`
	// shorter than it gives `from`; neither a direction (each shorter than MinIkLength or not finite) gives zero, the "no
	// direction yet" it started from; both are normalized first, and any other result is unit. Pure.
	[[nodiscard]] glm::vec3 TurnTowards(const glm::vec3& from, const glm::vec3& to, float maxRadians);

	// The shortest rotation carrying the unit direction `from` onto the unit direction `to`: normalize((1 + from.to,
	// from x to)), arithmetic and sqrt only; for opposite directions a half turn about an axis perpendicular to `from` (its
	// cross product with +X, or with +Y when `from` lies near X). Pure.
	[[nodiscard]] glm::quat ComputeShortestRotation(const glm::vec3& from, const glm::vec3& to);

	// The model transform of `joint` (below the skeleton's joint count, asserted) at `pose`: its local transform composed
	// under its parents' from its root down, exactly as ComputeJointModelTransforms composes it. Pure.
	[[nodiscard]] glm::mat4 ComputeJointModelTransform(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint);

	// The model rotation of `joint` (below the skeleton's joint count, asserted) at `pose`: the product of the local rotations
	// from its root down (scales ignored), normalized. Pure.
	[[nodiscard]] glm::quat ComputeJointModelRotation(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint);

	// Moves `joint` (below the skeleton's joint count, asserted) by `offset` in model space: its local translation takes the
	// offset brought into its parent's space (through the inverse of the parent's model transform's upper 3 x 3; directly for a
	// root). Nothing changes when that matrix does not invert (a scale of 0 on the way) or the result is not finite. Ground
	// placement lowers the pelvis with it (Scene/AnimatorIk.h). Pure apart from `pose`.
	void OffsetJointTranslation(const SkeletonData& skeleton, AnimationPose& pose, uint32_t joint, const glm::vec3& offset);

}
