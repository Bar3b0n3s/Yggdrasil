#include "EnginePCH.h"
#include "Engine/Animation/AnimationIk.h"

#include "Engine/Animation/AnimationSampling.h"
#include "Engine/Animation/Private/ChannelSampling.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

// The two-bone solve, the look-at and the look's smoothing (AnimationIk.h). IEEE-exact operations, sqrt and DetMath only
// (AnimationSampling.h's determinism paragraph).

namespace Engine {

	namespace Utils {

		// A joint's local transform at `pose`, or its rest transform past the pose's joints.
		static JointTransform GetLocalTransform(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint)
		{
			if (joint < pose.Joints.size())
				return pose.Joints[joint];
			const SkeletonJoint& rest = skeleton.Joints[joint];
			return JointTransform{ .Translation = rest.Translation, .Rotation = rest.Rotation, .Scale = rest.Scale };
		}

		// The parent `joint` composes under, as ComputeJointModelTransforms reads it: none for a root, or for a parent that
		// does not precede its joint (a skeleton built in memory against the format's rule).
		static std::optional<uint32_t> GetComposedParent(const SkeletonData& skeleton, uint32_t joint)
		{
			const int32_t parent = skeleton.Joints[joint].Parent;
			if (parent < 0 || static_cast<uint32_t>(parent) >= joint)
				return std::nullopt;
			return static_cast<uint32_t>(parent);
		}

		// `joint` and its composed ancestors, root first.
		static std::vector<uint32_t> CollectRootChain(const SkeletonData& skeleton, uint32_t joint)
		{
			std::vector<uint32_t> chain;
			for (std::optional<uint32_t> current = joint; current.has_value(); current = GetComposedParent(skeleton, *current))
				chain.push_back(*current);
			std::ranges::reverse(chain);
			return chain;
		}

		static bool IsStrictAncestor(const SkeletonData& skeleton, uint32_t ancestor, uint32_t joint)
		{
			for (std::optional<uint32_t> current = GetComposedParent(skeleton, joint); current.has_value(); current = GetComposedParent(skeleton, *current))
			{
				if (*current == ancestor)
					return true;
			}
			return false;
		}

		// The model rotation of `joint`'s composed parent, the identity for a root.
		static glm::quat GetParentModelRotation(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint)
		{
			const std::optional<uint32_t> parent = GetComposedParent(skeleton, joint);
			return parent.has_value() ? ComputeJointModelRotation(skeleton, pose, *parent) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		}

		static glm::vec3 GetModelPosition(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint)
		{
			return glm::vec3(ComputeJointModelTransform(skeleton, pose, joint)[3]);
		}

		// The local rotation that gives `joint` the model rotation `model` under its parent's current model rotation.
		static glm::quat MakeLocalRotation(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint, const glm::quat& model)
		{
			return NormalizeAnimationRotation(glm::conjugate(GetParentModelRotation(skeleton, pose, joint)) * model);
		}

		// `vector` scaled to unit length, or nullopt when it is shorter than `minimum` or not finite.
		static std::optional<glm::vec3> TryNormalize(const glm::vec3& vector, float minimum = MinIkLength)
		{
			const float length = std::sqrt(glm::dot(vector, vector));
			if (!std::isfinite(length) || !(length > minimum))
				return std::nullopt;
			return vector / length;
		}

		// The part of `candidate` perpendicular to the unit `direction`, normalized, when it keeps at least 1e-4 of the
		// candidate's length (otherwise the two are too close to parallel to define a plane).
		static std::optional<glm::vec3> PerpendicularPart(const glm::vec3& candidate, const glm::vec3& direction)
		{
			const float length = std::sqrt(glm::dot(candidate, candidate));
			if (!std::isfinite(length) || !(length > MinIkLength))
				return std::nullopt;
			const glm::vec3 perpendicular = candidate - direction * glm::dot(candidate, direction);
			return TryNormalize(perpendicular, length * 1e-4f);
		}

		// The direction the middle joint bends toward, perpendicular to the unit `direction` from the root to the goal:
		// the pole, the pose's own bend (the middle joint's offset from the line of the root and the tip), +Z, +X, the first
		// with a perpendicular part.
		static glm::vec3 ChooseBendDirection(const glm::vec3& direction, const glm::vec3& pole, const glm::vec3& root, const glm::vec3& mid,
			const glm::vec3& tip)
		{
			if (const std::optional<glm::vec3> bend = PerpendicularPart(pole, direction))
				return *bend;
			if (const std::optional<glm::vec3> line = TryNormalize(tip - root))
			{
				const glm::vec3 upper = mid - root;
				const glm::vec3 offset = upper - *line * glm::dot(upper, *line);
				if (glm::dot(offset, offset) > glm::dot(upper, upper) * 1e-8f)
				{
					if (const std::optional<glm::vec3> bend = PerpendicularPart(offset, direction))
						return *bend;
				}
			}
			for (const glm::vec3 axis : { glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f) })
			{
				if (const std::optional<glm::vec3> bend = PerpendicularPart(axis, direction))
					return *bend;
			}
			// +Z and +X are never both parallel to a unit direction.
			return glm::vec3(0.0f, 1.0f, 0.0f);
		}

		// The rotation by `radians` about the unit `axis`, from DetMath::SinCos of the half angle.
		static glm::quat MakeAxisRotation(const glm::vec3& axis, float radians)
		{
			const SinCosResult<float> half = DetMath::SinCos(radians * 0.5f);
			return glm::quat(half.Cos, axis.x * half.Sin, axis.y * half.Sin, axis.z * half.Sin);
		}

		// The rotation of a joint after a solve, blended from its pose's by `weight` (copied at 1), as BlendAnimationPose
		// blends a layer's.
		static glm::quat BlendSolved(const glm::quat& animated, const glm::quat& solved, float weight)
		{
			return weight >= 1.0f ? solved : BlendAnimationRotation(animated, solved, weight);
		}

		// The look-at's frame (decision 3B): Up, the head's up in its parent's frame (the yaw axis, which the head's own
		// animation does not tilt); Level, the head's animated forward made perpendicular to Up; Side = Up x Level, which a
		// positive yaw turns toward; and Elevation, the animated forward's angle above Level, from which the pitch counts.
		struct LookFrame
		{
			glm::vec3 Up{ 0.0f, 1.0f, 0.0f };
			glm::vec3 Level{ 0.0f, 0.0f, 1.0f };
			glm::vec3 Side{ 1.0f, 0.0f, 0.0f };
			float Elevation = 0.0f;
		};

		// The yaw and pitch of `direction` in `frame` (radians), each clamped to its limit.
		struct LookAngles
		{
			float Yaw = 0.0f;
			float Pitch = 0.0f;
		};

		// The yaw of `direction` about Up from Level and its pitch from the animated forward's elevation (radians), each
		// clamped to its limit (a negative limit read as 0).
		static LookAngles MeasureLook(const LookFrame& frame, const glm::vec3& direction, float maxYaw, float maxPitch)
		{
			const float side = glm::dot(direction, frame.Side);
			const float up = glm::dot(direction, frame.Up);
			const float level = glm::dot(direction, frame.Level);
			const float yawLimit = std::max(maxYaw, 0.0f);
			const float pitchLimit = std::max(maxPitch, 0.0f);
			LookAngles angles;
			angles.Yaw = std::clamp(DetMath::ATan2(side, level), -yawLimit, yawLimit);
			angles.Pitch =
				std::clamp(DetMath::ATan2(up, std::sqrt(side * side + level * level)) - frame.Elevation, -pitchLimit, pitchLimit);
			return angles;
		}

		// The turn of `angles` scaled by `share` (model space): the pitch about Level x Up, which raises the animated forward
		// toward Up, then the yaw about Up.
		static glm::quat MakeLookTurn(const LookFrame& frame, const LookAngles& angles, float share)
		{
			const glm::vec3 pitchAxis = glm::cross(frame.Level, frame.Up);
			return NormalizeAnimationRotation(MakeAxisRotation(frame.Up, angles.Yaw * share) * MakeAxisRotation(pitchAxis, angles.Pitch * share));
		}

		// `direction` (unit) kept within `maxRadians` of the unit `axis`: beyond it, `axis` turned toward it by `maxRadians`.
		static glm::vec3 LimitDirection(const glm::vec3& axis, const glm::vec3& direction, float maxRadians)
		{
			const float angle = DetMath::ACos(std::clamp(glm::dot(axis, direction), -1.0f, 1.0f));
			if (!(angle > maxRadians))
				return direction;
			const glm::quat turn = SlerpQuaternion(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), ComputeShortestRotation(axis, direction), maxRadians / angle);
			return TryNormalize(turn * axis).value_or(axis);
		}

	}

	bool IsTwoBoneIkChain(const SkeletonData& skeleton, const TwoBoneIkChain& chain)
	{
		const size_t count = skeleton.Joints.size();
		if (chain.Root >= count || chain.Mid >= count || chain.Tip >= count)
			return false;
		return Utils::IsStrictAncestor(skeleton, chain.Root, chain.Mid) && Utils::IsStrictAncestor(skeleton, chain.Mid, chain.Tip);
	}

	glm::mat4 ComputeJointModelTransform(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint)
	{
		ENGINE_CORE_ASSERT(joint < skeleton.Joints.size(), "ComputeJointModelTransform needs a joint of the skeleton: {} of {}", joint, skeleton.Joints.size());
		const std::vector<uint32_t> chain = Utils::CollectRootChain(skeleton, joint);
		glm::mat4 model = ComposeJointTransform(Utils::GetLocalTransform(skeleton, pose, chain.front()));
		for (size_t index = 1; index < chain.size(); ++index)
			model = model * ComposeJointTransform(Utils::GetLocalTransform(skeleton, pose, chain[index]));
		return model;
	}

	glm::quat ComputeJointModelRotation(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint)
	{
		ENGINE_CORE_ASSERT(joint < skeleton.Joints.size(), "ComputeJointModelRotation needs a joint of the skeleton: {} of {}", joint, skeleton.Joints.size());
		glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
		for (const uint32_t link : Utils::CollectRootChain(skeleton, joint))
			rotation = rotation * Utils::GetLocalTransform(skeleton, pose, link).Rotation;
		return Utils::NormalizeAnimationRotation(rotation);
	}

	glm::quat ComputeShortestRotation(const glm::vec3& from, const glm::vec3& to)
	{
		const float dot = glm::dot(from, to);
		if (dot < -1.0f + 1e-6f)
		{
			// Opposite: a half turn about any axis perpendicular to `from`.
			const glm::vec3 other = std::abs(from.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::vec3 axis = Utils::TryNormalize(glm::cross(from, other)).value_or(glm::vec3(0.0f, 0.0f, 1.0f));
			return glm::quat(0.0f, axis.x, axis.y, axis.z);
		}
		const glm::vec3 axis = glm::cross(from, to);
		return Utils::NormalizeAnimationRotation(glm::quat(1.0f + dot, axis.x, axis.y, axis.z));
	}

	bool SolveTwoBoneIk(const SkeletonData& skeleton, AnimationPose& pose, const TwoBoneIkChain& chain, const TwoBoneIkGoal& goal)
	{
		const float weight = std::clamp(goal.Weight, 0.0f, 1.0f);
		if (!(weight > 0.0f) || !IsTwoBoneIkChain(skeleton, chain) || pose.Joints.size() < skeleton.Joints.size())
			return false;
		const glm::vec3 root = Utils::GetModelPosition(skeleton, pose, chain.Root);
		const glm::vec3 mid = Utils::GetModelPosition(skeleton, pose, chain.Mid);
		const glm::vec3 tip = Utils::GetModelPosition(skeleton, pose, chain.Tip);
		const float upper = std::sqrt(glm::dot(mid - root, mid - root));
		const float lower = std::sqrt(glm::dot(tip - mid, tip - mid));
		if (!std::isfinite(upper) || !std::isfinite(lower) || !(upper > MinIkLength) || !(lower > MinIkLength))
			return false;
		const glm::vec3 toGoal = goal.Position - root;
		const float distance = std::sqrt(glm::dot(toGoal, toGoal));
		if (!std::isfinite(distance) || !(distance > MinIkLength))
			return false;
		const float shortest = std::abs(upper - lower) * (1.0f + TwoBoneIkReachMargin);
		const float longest = (upper + lower) * (1.0f - TwoBoneIkReachMargin);
		if (!(shortest < longest))
			return false;
		const glm::vec3 direction = toGoal / distance;
		const float reach = std::clamp(distance, shortest, longest);
		const glm::vec3 bend = Utils::ChooseBendDirection(direction, goal.Pole, root, mid, tip);
		// The triangle's apex: its projection on the goal's direction and its height above that line (arithmetic and sqrt).
		const float along = (reach * reach + upper * upper - lower * lower) / (2.0f * reach);
		const float height = std::sqrt(std::max(upper * upper - along * along, 0.0f));
		const glm::vec3 midGoal = root + direction * along + bend * height;
		const glm::vec3 tipGoal = root + direction * reach;

		const std::array<uint32_t, 3> joints = { chain.Root, chain.Mid, chain.Tip };
		std::array<glm::quat, 3> animated{};
		for (size_t index = 0; index < joints.size(); ++index)
			animated[index] = pose.Joints[joints[index]].Rotation;

		// The root's model rotation turns the middle joint onto its goal; the joints below it turn with it.
		const std::optional<glm::vec3> upperFrom = Utils::TryNormalize(mid - root);
		const std::optional<glm::vec3> upperTo = Utils::TryNormalize(midGoal - root);
		if (upperFrom.has_value() && upperTo.has_value())
		{
			const glm::quat turn = ComputeShortestRotation(*upperFrom, *upperTo);
			pose.Joints[chain.Root].Rotation =
				Utils::MakeLocalRotation(skeleton, pose, chain.Root, turn * ComputeJointModelRotation(skeleton, pose, chain.Root));
		}
		// Then the middle joint's turns the tip onto its goal, measured from where the root's turn left them.
		const glm::vec3 turnedMid = Utils::GetModelPosition(skeleton, pose, chain.Mid);
		const std::optional<glm::vec3> lowerFrom = Utils::TryNormalize(Utils::GetModelPosition(skeleton, pose, chain.Tip) - turnedMid);
		const std::optional<glm::vec3> lowerTo = Utils::TryNormalize(tipGoal - turnedMid);
		if (lowerFrom.has_value() && lowerTo.has_value())
		{
			const glm::quat turn = ComputeShortestRotation(*lowerFrom, *lowerTo);
			pose.Joints[chain.Mid].Rotation =
				Utils::MakeLocalRotation(skeleton, pose, chain.Mid, turn * ComputeJointModelRotation(skeleton, pose, chain.Mid));
		}
		const float rotationWeight = std::clamp(goal.RotationWeight, 0.0f, 1.0f);
		if (rotationWeight > 0.0f)
		{
			const glm::quat current = ComputeJointModelRotation(skeleton, pose, chain.Tip);
			const glm::quat target = Utils::NormalizeAnimationRotation(goal.Rotation);
			const glm::quat turned = rotationWeight >= 1.0f ? target : Utils::BlendAnimationRotation(current, target, rotationWeight);
			pose.Joints[chain.Tip].Rotation = Utils::MakeLocalRotation(skeleton, pose, chain.Tip, turned);
		}
		// The tip was solved only when it turned toward the goal's rotation; otherwise it keeps its local rotation bit for bit.
		const size_t solved = rotationWeight > 0.0f ? joints.size() : joints.size() - 1;
		for (size_t index = 0; index < solved; ++index)
		{
			glm::quat& rotation = pose.Joints[joints[index]].Rotation;
			rotation = Utils::BlendSolved(animated[index], rotation, weight);
		}
		return true;
	}

	bool SolveLookAt(const SkeletonData& skeleton, AnimationPose& pose, const LookAtIkJoints& joints, const LookAtIkGoal& goal)
	{
		const float weight = std::clamp(goal.Weight, 0.0f, 1.0f);
		const size_t count = skeleton.Joints.size();
		const auto present = [count](const std::optional<uint32_t>& joint)
		{
			return !joint.has_value() || *joint < count;
		};
		if (!(weight > 0.0f) || joints.Head >= count || !present(joints.Neck) || !present(joints.LeftEye) || !present(joints.RightEye)
			|| pose.Joints.size() < count)
			return false;
		const std::optional<glm::vec3> forwardAxis = Utils::TryNormalize(goal.Forward);
		const std::optional<glm::vec3> upAxis = Utils::TryNormalize(goal.Up);
		if (!forwardAxis.has_value() || !upAxis.has_value())
			return false;
		const glm::quat head = ComputeJointModelRotation(skeleton, pose, joints.Head);
		const glm::vec3 forward = head * *forwardAxis;
		// The yaw axis: Up carried by the head's rest rotation into its parent's frame, so a head its clip tilts (a goat
		// grazing) still turns about its neck's up, and the pitch counts from where the clip holds it.
		const glm::quat rest = Utils::NormalizeAnimationRotation(skeleton.Joints[joints.Head].Rotation);
		const std::optional<glm::vec3> up =
			Utils::TryNormalize(Utils::GetParentModelRotation(skeleton, pose, joints.Head) * (rest * *upAxis));
		if (!up.has_value() || !Utils::PerpendicularPart(*forwardAxis, *upAxis).has_value())
			return false;
		const std::optional<glm::vec3> level = Utils::PerpendicularPart(forward, *up);
		if (!level.has_value())
			return false;
		Utils::LookFrame frame;
		frame.Up = *up;
		frame.Level = *level;
		frame.Side = glm::cross(frame.Up, frame.Level);
		frame.Elevation = DetMath::ATan2(glm::dot(forward, frame.Up), glm::dot(forward, frame.Level));
		const std::optional<glm::vec3> first = Utils::TryNormalize(goal.Point - Utils::GetModelPosition(skeleton, pose, joints.Head));
		if (!first.has_value())
			return false;

		// The joints the look-at poses, and their rotations before it, for the final blend.
		std::vector<uint32_t> posed;
		for (const std::optional<uint32_t>& joint : { joints.Neck, std::optional<uint32_t>(joints.Head), joints.LeftEye, joints.RightEye })
		{
			if (joint.has_value() && std::ranges::find(posed, *joint) == posed.end())
				posed.push_back(*joint);
		}
		std::vector<glm::quat> animated;
		for (const uint32_t joint : posed)
			animated.push_back(pose.Joints[joint].Rotation);
		// The joints this solve turned: only they are blended, so a joint it left keeps its rotation bit for bit.
		std::vector<bool> turned(posed.size(), false);
		const auto markTurned = [&posed, &turned](uint32_t joint)
		{
			turned[static_cast<size_t>(std::ranges::find(posed, joint) - posed.begin())] = true;
		};

		Utils::LookAngles angles = Utils::MeasureLook(frame, *first, goal.MaxYaw, goal.MaxPitch);
		const float share = std::clamp(goal.NeckShare, 0.0f, 1.0f);
		if (joints.Neck.has_value() && *joints.Neck != joints.Head && share > 0.0f)
		{
			const glm::quat neck = ComputeJointModelRotation(skeleton, pose, *joints.Neck);
			pose.Joints[*joints.Neck].Rotation = Utils::MakeLocalRotation(skeleton, pose, *joints.Neck, Utils::MakeLookTurn(frame, angles, share) * neck);
			markTurned(*joints.Neck);
			// The neck moved the head: its own turn is measured again from where it is now.
			if (const std::optional<glm::vec3> again = Utils::TryNormalize(goal.Point - Utils::GetModelPosition(skeleton, pose, joints.Head)))
				angles = Utils::MeasureLook(frame, *again, goal.MaxYaw, goal.MaxPitch);
		}
		const glm::quat turn = Utils::MakeLookTurn(frame, angles, 1.0f);
		pose.Joints[joints.Head].Rotation = Utils::MakeLocalRotation(skeleton, pose, joints.Head, turn * head);
		markTurned(joints.Head);
		const glm::vec3 headForward = Utils::TryNormalize(turn * forward).value_or(forward);
		for (const std::optional<uint32_t>& eye : { joints.LeftEye, joints.RightEye })
		{
			if (!eye.has_value() || *eye == joints.Head)
				continue;
			const glm::quat current = ComputeJointModelRotation(skeleton, pose, *eye);
			const std::optional<glm::vec3> eyeForward = Utils::TryNormalize(current * *forwardAxis);
			const std::optional<glm::vec3> toPoint = Utils::TryNormalize(goal.Point - Utils::GetModelPosition(skeleton, pose, *eye));
			if (!eyeForward.has_value() || !toPoint.has_value())
				continue;
			const glm::vec3 limited = Utils::LimitDirection(headForward, *toPoint, goal.EyeMaxAngle);
			pose.Joints[*eye].Rotation = Utils::MakeLocalRotation(skeleton, pose, *eye, ComputeShortestRotation(*eyeForward, limited) * current);
			markTurned(*eye);
		}
		for (size_t index = 0; index < posed.size(); ++index)
		{
			if (!turned[index])
				continue;
			glm::quat& rotation = pose.Joints[posed[index]].Rotation;
			rotation = Utils::BlendSolved(animated[index], rotation, weight);
		}
		return true;
	}

	glm::vec3 TurnTowards(const glm::vec3& from, const glm::vec3& to, float maxRadians)
	{
		const std::optional<glm::vec3> target = Utils::TryNormalize(to);
		const std::optional<glm::vec3> start = Utils::TryNormalize(from);
		if (!start.has_value())
			return target.value_or(glm::vec3(0.0f));
		if (!target.has_value())
			return *start;
		const float angle = DetMath::ACos(std::clamp(glm::dot(*start, *target), -1.0f, 1.0f));
		if (!(angle > maxRadians))
			return *target;
		if (!(maxRadians > 0.0f))
			return *start;
		const glm::quat turn = SlerpQuaternion(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), ComputeShortestRotation(*start, *target), maxRadians / angle);
		return Utils::TryNormalize(turn * *start).value_or(*start);
	}

	void OffsetJointTranslation(const SkeletonData& skeleton, AnimationPose& pose, uint32_t joint, const glm::vec3& offset)
	{
		ENGINE_CORE_ASSERT(joint < skeleton.Joints.size() && joint < pose.Joints.size(), "OffsetJointTranslation needs a joint of the pose: {} of {}", joint,
			pose.Joints.size());
		glm::vec3 local = offset;
		if (const std::optional<uint32_t> parent = Utils::GetComposedParent(skeleton, joint))
		{
			const glm::mat3 basis(ComputeJointModelTransform(skeleton, pose, *parent));
			const float determinant = glm::determinant(basis);
			if (!std::isfinite(determinant) || !(std::abs(determinant) > 0.0f))
				return;
			local = glm::inverse(basis) * offset;
		}
		const glm::vec3 moved = pose.Joints[joint].Translation + local;
		if (std::isfinite(moved.x) && std::isfinite(moved.y) && std::isfinite(moved.z))
			pose.Joints[joint].Translation = moved;
	}

}
