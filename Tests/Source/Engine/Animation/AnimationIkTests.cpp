#include "TestsPCH.h"

#include "Engine/Animation/AnimationIk.h"

#include "Engine/Animation/AnimationPose.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Hash.h"
#include "Support/GlmApprox.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

// The IK solvers over a pose (M57, Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3B): the two-bone limb, the
// look-at with its neck and eyes, the look's smoothing and their determinism.

namespace Engine {

	namespace {

		constexpr double Pi = 3.14159265358979323846;
		constexpr float DegreesToRadians = static_cast<float>(Pi / 180.0);

		// The joints of the rig below (indices into its Joints).
		constexpr uint32_t Pelvis = 0;
		constexpr uint32_t Thigh = 1;
		constexpr uint32_t Twist = 2;
		constexpr uint32_t Shin = 3;
		constexpr uint32_t Foot = 4;
		constexpr uint32_t Toe = 5;
		constexpr uint32_t Spine = 6;
		constexpr uint32_t Neck = 7;
		constexpr uint32_t Head = 8;
		constexpr uint32_t EyeL = 9;
		constexpr uint32_t EyeR = 10;
		constexpr TwoBoneIkChain Leg{ .Root = Thigh, .Mid = Shin, .Tip = Foot };

		glm::quat About(const glm::vec3& axis, double degrees)
		{
			const double half = degrees * Pi / 360.0;
			const float sine = static_cast<float>(DetMath::Sin(half));
			return glm::quat(static_cast<float>(DetMath::Cos(half)), axis.x * sine, axis.y * sine, axis.z * sine);
		}

		// A pelvis 1 m up with a leg below it: the thigh 0.1 m to the side, a twist joint half way down the thigh, the shin
		// 0.5 m below the thigh and the foot 0.45 m below the shin, a toe in front; above it a spine, a neck, a head and two
		// eyes in front of the head. At rest the leg is straight and every joint faces +Z.
		SkeletonData MakeRig()
		{
			SkeletonData skeleton;
			skeleton.Joints.push_back({ .Name = "Pelvis", .Translation = { 0.0f, 1.0f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "Thigh", .Parent = 0, .Translation = { 0.1f, 0.0f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "Twist", .Parent = 1, .Translation = { 0.0f, -0.25f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "Shin", .Parent = 2, .Translation = { 0.0f, -0.25f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "Foot", .Parent = 3, .Translation = { 0.0f, -0.45f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "Toe", .Parent = 4, .Translation = { 0.0f, 0.0f, 0.12f } });
			skeleton.Joints.push_back({ .Name = "Spine", .Parent = 0, .Translation = { 0.0f, 0.3f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "Neck", .Parent = 6, .Translation = { 0.0f, 0.3f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "Head", .Parent = 7, .Translation = { 0.0f, 0.12f, 0.0f } });
			skeleton.Joints.push_back({ .Name = "EyeL", .Parent = 8, .Translation = { -0.03f, 0.06f, 0.08f } });
			skeleton.Joints.push_back({ .Name = "EyeR", .Parent = 8, .Translation = { 0.03f, 0.06f, 0.08f } });
			return skeleton;
		}

		glm::vec3 Position(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint)
		{
			return glm::vec3(ComputeJointModelTransform(skeleton, pose, joint)[3]);
		}

		// The middle joint's offset from the line of the root and the tip: the side the chain bends to.
		glm::vec3 BendOffset(const SkeletonData& skeleton, const AnimationPose& pose)
		{
			const glm::vec3 root = Position(skeleton, pose, Thigh);
			const glm::vec3 line = glm::normalize(Position(skeleton, pose, Foot) - root);
			const glm::vec3 upper = Position(skeleton, pose, Shin) - root;
			return upper - line * glm::dot(upper, line);
		}

		// The angle between two unit directions, in degrees.
		double AngleDegrees(const glm::vec3& a, const glm::vec3& b)
		{
			const double dot = std::clamp(static_cast<double>(glm::dot(glm::normalize(a), glm::normalize(b))), -1.0, 1.0);
			return DetMath::ACos(dot) * 180.0 / Pi;
		}

		// The yaw (about +Y from +Z toward +X) and the pitch (toward +Y) of a direction, in degrees.
		double YawDegrees(const glm::vec3& direction)
		{
			return DetMath::ATan2(static_cast<double>(direction.x), static_cast<double>(direction.z)) * 180.0 / Pi;
		}

		double PitchDegrees(const glm::vec3& direction)
		{
			const double horizontal = std::sqrt(static_cast<double>(direction.x) * direction.x + static_cast<double>(direction.z) * direction.z);
			return DetMath::ATan2(static_cast<double>(direction.y), horizontal) * 180.0 / Pi;
		}

		// The direction of `yaw` and `pitch` degrees (YawDegrees' and PitchDegrees' convention).
		glm::vec3 Direction(double yaw, double pitch)
		{
			const double yawRadians = yaw * Pi / 180.0;
			const double pitchRadians = pitch * Pi / 180.0;
			return glm::vec3(static_cast<float>(DetMath::Cos(pitchRadians) * DetMath::Sin(yawRadians)), static_cast<float>(DetMath::Sin(pitchRadians)),
				static_cast<float>(DetMath::Cos(pitchRadians) * DetMath::Cos(yawRadians)));
		}

		glm::vec3 Forward(const SkeletonData& skeleton, const AnimationPose& pose, uint32_t joint)
		{
			return ComputeJointModelRotation(skeleton, pose, joint) * glm::vec3(0.0f, 0.0f, 1.0f);
		}

		LookAtIkGoal MakeLook(const glm::vec3& point, double maxYaw = 70.0, double maxPitch = 40.0, double eyeMax = 25.0, float neckShare = 0.0f)
		{
			LookAtIkGoal goal;
			goal.Point = point;
			goal.MaxYaw = static_cast<float>(maxYaw) * DegreesToRadians;
			goal.MaxPitch = static_cast<float>(maxPitch) * DegreesToRadians;
			goal.EyeMaxAngle = static_cast<float>(eyeMax) * DegreesToRadians;
			goal.NeckShare = neckShare;
			return goal;
		}

	}

	TEST_SUITE("Animation")
	{
		// Decision 3B: reachable goals in front, beside and behind the straight leg, with and without a pole, put the foot on
		// the goal within 0.1 mm; only the thigh's, the shin's and the foot's rotations change (the twist joint between the
		// thigh and the shin keeps its local transform), so the bones keep their lengths.
		TEST_CASE("AnimationIk: a two-bone chain puts its tip on a reachable goal within 0.1 mm")
		{
			const SkeletonData rig = MakeRig();
			const AnimationPose rest = MakeRestPose(rig);
			const glm::vec3 goals[] = { { 0.1f, 0.3f, 0.2f }, { 0.3f, 0.4f, -0.1f }, { -0.1f, 0.6f, 0.4f }, { 0.12f, 0.1f, 0.0f }, { 0.5f, 0.9f, 0.3f } };
			const glm::vec3 poles[] = { glm::vec3(0.0f), { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, -0.3f, -1.0f } };
			for (const glm::vec3& goal : goals)
			{
				for (const glm::vec3& pole : poles)
				{
					CAPTURE(goal);
					CAPTURE(pole);
					AnimationPose pose = rest;
					REQUIRE(SolveTwoBoneIk(rig, pose, Leg, TwoBoneIkGoal{ .Position = goal, .Pole = pole }));
					CHECK(glm::length(Position(rig, pose, Foot) - goal) < 1e-4f);
					CHECK(std::abs(glm::length(Position(rig, pose, Shin) - Position(rig, pose, Thigh)) - 0.5f) < 1e-5f);
					CHECK(std::abs(glm::length(Position(rig, pose, Foot) - Position(rig, pose, Shin)) - 0.45f) < 1e-5f);
					for (const uint32_t untouched : { Pelvis, Twist, Toe, Spine, Neck, Head, EyeL, EyeR })
						CHECK(pose.Joints[untouched] == rest.Joints[untouched]);
					CHECK(pose.Joints[Foot] == rest.Joints[Foot]);
				}
			}
		}

		// Beyond the leg's reach the chain points at the goal, straightened to (l1 + l2)(1 - 1e-4) of it, its knee still a
		// hair toward the bend side; inside its shortest reach it folds to |l1 - l2|(1 + 1e-4), the same side. A goal swept
		// past straight never turns the knee over.
		TEST_CASE("AnimationIk: an unreachable goal straightens the chain toward it without flipping")
		{
			const SkeletonData rig = MakeRig();
			const glm::vec3 root(0.1f, 1.0f, 0.0f);
			const float longest = 0.95f * (1.0f - TwoBoneIkReachMargin);
			const float shortest = 0.05f * (1.0f + TwoBoneIkReachMargin);
			for (const glm::vec3& goal : { glm::vec3(0.1f, -2.0f, 0.0f), glm::vec3(0.1f, -1.0f, 2.0f), glm::vec3(2.0f, 0.0f, 0.0f) })
			{
				CAPTURE(goal);
				AnimationPose pose = MakeRestPose(rig);
				REQUIRE(SolveTwoBoneIk(rig, pose, Leg, TwoBoneIkGoal{ .Position = goal, .Pole = glm::vec3(0.0f, 0.0f, 1.0f) }));
				const glm::vec3 expected = root + glm::normalize(goal - root) * longest;
				CHECK(glm::length(Position(rig, pose, Foot) - expected) < 1e-4f);
				const glm::vec3 bend = BendOffset(rig, pose);
				CHECK(glm::length(bend) > 0.0f);
				CHECK(glm::length(bend) < 0.02f);
				// The knee leans toward the pole's side of the goal's direction.
				const glm::vec3 direction = glm::normalize(goal - root);
				const glm::vec3 pole = glm::vec3(0.0f, 0.0f, 1.0f) - direction * glm::dot(glm::vec3(0.0f, 0.0f, 1.0f), direction);
				if (glm::length(pole) > 1e-3f)
					CHECK(glm::dot(bend, pole) > 0.0f);
			}
			{
				AnimationPose pose = MakeRestPose(rig);
				const glm::vec3 goal(0.1f, 0.99f, 0.0f);
				REQUIRE(SolveTwoBoneIk(rig, pose, Leg, TwoBoneIkGoal{ .Position = goal }));
				CHECK(glm::length(Position(rig, pose, Foot) - (root + glm::vec3(0.0f, -1.0f, 0.0f) * shortest)) < 1e-4f);
				// Folded all but the margin: the knee a few millimetres forward of the thigh's line, never behind it.
				CHECK(Position(rig, pose, Shin).z > 1e-3f);
				CHECK(Position(rig, pose, Shin).z < 0.02f);
			}
			// A goal swept down past the straight leg and back: the knee stays forward at every step.
			AnimationPose pose = MakeRestPose(rig);
			for (int step = 0; step <= 60; ++step)
			{
				CAPTURE(step);
				const float depth = 0.6f + 0.6f * static_cast<float>(step <= 30 ? step : 60 - step) / 30.0f;
				AnimationPose solved = pose;
				REQUIRE(SolveTwoBoneIk(rig, solved, Leg, TwoBoneIkGoal{ .Position = glm::vec3(0.1f, 1.0f - depth, 0.05f) }));
				CHECK(BendOffset(rig, solved).z >= 0.0f);
				CHECK(Position(rig, solved, Shin).z > 0.0f);
			}
		}

		// The pole chooses the bend: +Z bends the knee forward, -Z backward, +X outward. Without one the pose's own bend
		// decides (a knee the walk bent forward stays forward, one bent backward stays backward), and +Z for a straight leg.
		TEST_CASE("AnimationIk: the pole chooses the side the middle joint bends to, and no pole keeps the animated bend")
		{
			const SkeletonData rig = MakeRig();
			const glm::vec3 goal(0.1f, 0.3f, 0.05f);
			const auto knee = [&rig](const AnimationPose& start, const glm::vec3& target, const glm::vec3& pole)
			{
				AnimationPose pose = start;
				REQUIRE(SolveTwoBoneIk(rig, pose, Leg, TwoBoneIkGoal{ .Position = target, .Pole = pole }));
				CHECK(glm::length(Position(rig, pose, Foot) - target) < 1e-4f);
				return BendOffset(rig, pose);
			};
			const AnimationPose straight = MakeRestPose(rig);
			CHECK(knee(straight, goal, glm::vec3(0.0f, 0.0f, 1.0f)).z > 0.1f);
			CHECK(knee(straight, goal, glm::vec3(0.0f, 0.0f, -1.0f)).z < -0.1f);
			const glm::vec3 outward = knee(straight, glm::vec3(0.1f, 0.3f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
			CHECK(outward.x > 0.1f);
			CHECK(std::abs(outward.z) < 1e-4f);
			CHECK(knee(straight, goal, glm::vec3(0.0f)).z > 0.1f);

			AnimationPose forward = MakeRestPose(rig);
			forward.Joints[Thigh].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), -20.0);
			forward.Joints[Shin].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), 40.0);
			CHECK(BendOffset(rig, forward).z > 0.0f);
			CHECK(knee(forward, goal, glm::vec3(0.0f)).z > 0.1f);
			AnimationPose backward = MakeRestPose(rig);
			backward.Joints[Thigh].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), 20.0);
			backward.Joints[Shin].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), -40.0);
			CHECK(BendOffset(rig, backward).z < 0.0f);
			CHECK(knee(backward, goal, glm::vec3(0.0f)).z < -0.1f);
			// A pole along the goal's direction defines no plane: the pose's bend decides.
			CHECK(knee(backward, glm::vec3(0.1f, 0.3f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)).z < -0.1f);
		}

		// Weight 0 solves nothing; RotationWeight 1 gives the foot the goal's model rotation, 0 keeps the foot's local
		// rotation (it turns with the shin), and 0.5 turns it half way; Weight 0.5 blends each solved local rotation half way
		// from the pose's, so the foot stops short of the goal.
		TEST_CASE("AnimationIk: weight 0 leaves the pose bit for bit, and the rotation weight turns the tip to the goal's rotation")
		{
			const SkeletonData rig = MakeRig();
			AnimationPose bent = MakeRestPose(rig);
			bent.Joints[Thigh].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), -15.0);
			bent.Joints[Shin].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), 30.0);
			bent.Joints[Foot].Rotation = About(glm::vec3(0.0f, 1.0f, 0.0f), 10.0);
			const glm::vec3 goal(0.2f, 0.35f, 0.25f);
			const glm::quat target = About(glm::normalize(glm::vec3(1.0f, 0.0f, 1.0f)), 35.0);

			AnimationPose unchanged = bent;
			CHECK_FALSE(SolveTwoBoneIk(rig, unchanged, Leg, TwoBoneIkGoal{ .Position = goal, .Rotation = target, .Weight = 0.0f, .RotationWeight = 1.0f }));
			CHECK(unchanged == bent);

			AnimationPose turned = bent;
			REQUIRE(SolveTwoBoneIk(rig, turned, Leg, TwoBoneIkGoal{ .Position = goal, .Rotation = target, .RotationWeight = 1.0f }));
			CHECK(glm::length(Position(rig, turned, Foot) - goal) < 1e-4f);
			const glm::quat reached = ComputeJointModelRotation(rig, turned, Foot);
			for (const glm::vec3 axis : { glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f) })
				CHECK(Test::ApproxEqual(reached * axis, target * axis, 1e-5f));

			AnimationPose kept = bent;
			REQUIRE(SolveTwoBoneIk(rig, kept, Leg, TwoBoneIkGoal{ .Position = goal, .Rotation = target }));
			CHECK(kept.Joints[Foot] == bent.Joints[Foot]);

			AnimationPose half = bent;
			REQUIRE(SolveTwoBoneIk(rig, half, Leg, TwoBoneIkGoal{ .Position = goal, .Rotation = target, .RotationWeight = 0.5f }));
			const glm::vec3 halfForward = ComputeJointModelRotation(rig, half, Foot) * glm::vec3(0.0f, 0.0f, 1.0f);
			const glm::vec3 keptForward = ComputeJointModelRotation(rig, kept, Foot) * glm::vec3(0.0f, 0.0f, 1.0f);
			const glm::vec3 targetForward = target * glm::vec3(0.0f, 0.0f, 1.0f);
			const double toKept = AngleDegrees(halfForward, keptForward);
			const double toTarget = AngleDegrees(halfForward, targetForward);
			CHECK(toKept > 1.0);
			CHECK(std::abs(toKept - toTarget) < 0.5);

			AnimationPose weighted = bent;
			REQUIRE(SolveTwoBoneIk(rig, weighted, Leg, TwoBoneIkGoal{ .Position = goal, .Weight = 0.5f }));
			const float missed = glm::length(Position(rig, weighted, Foot) - goal);
			CHECK(missed > 0.01f);
			CHECK(missed < glm::length(Position(rig, bent, Foot) - goal));
			// Without a rotation weight the foot keeps its local rotation bit for bit at any weight: over rotations about +Y from
			// 1 to 89 degrees, many of which a blend of a rotation with itself renormalizes in their last bits (30 degrees'
			// length rounds to 0.99999994f).
			CHECK(weighted.Joints[Foot] == bent.Joints[Foot]);
			size_t changed = 0;
			size_t solves = 0;
			for (int degrees = 1; degrees < 90; ++degrees)
			{
				for (const float tipWeight : { 0.25f, 0.5f, 0.75f })
				{
					AnimationPose pose = bent;
					pose.Joints[Foot].Rotation = About(glm::vec3(0.0f, 1.0f, 0.0f), degrees);
					const glm::quat tip = pose.Joints[Foot].Rotation;
					REQUIRE(SolveTwoBoneIk(rig, pose, Leg, TwoBoneIkGoal{ .Position = goal, .Weight = tipWeight }));
					++solves;
					changed += pose.Joints[Foot].Rotation == tip ? 0 : 1;
				}
			}
			CHECK(solves == 267);
			CHECK(changed == 0);
		}

		// Decision 3B: a zero-length bone, a goal on the root, a goal that is not finite, joints that are not a chain of
		// ancestors, and look-at axes that are zero or parallel leave the pose as it was; a pole that is not finite falls
		// back to the pose's bend, and the smoothing of degenerate directions stays finite.
		TEST_CASE("AnimationIk: a degenerate chain or goal leaves the pose finite and animated")
		{
			SkeletonData rig = MakeRig();
			AnimationPose pose = MakeRestPose(rig);
			pose.Joints[Thigh].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), -10.0);
			const AnimationPose animated = pose;
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const float infinity = std::numeric_limits<float>::infinity();
			const std::vector<TwoBoneIkGoal> refused = {
				TwoBoneIkGoal{ .Position = glm::vec3(0.1f, 1.0f, 0.0f) },
				TwoBoneIkGoal{ .Position = glm::vec3(nan, 0.5f, 0.0f) },
				TwoBoneIkGoal{ .Position = glm::vec3(infinity, 0.5f, 0.0f) },
			};
			for (const TwoBoneIkGoal& goal : refused)
			{
				AnimationPose solved = pose;
				CHECK_FALSE(SolveTwoBoneIk(rig, solved, Leg, goal));
				CHECK(solved == animated);
			}
			for (const TwoBoneIkChain& chain : { TwoBoneIkChain{ .Root = Thigh, .Mid = Spine, .Tip = Foot }, TwoBoneIkChain{ .Root = Shin, .Mid = Thigh, .Tip = Foot },
					 TwoBoneIkChain{ .Root = Thigh, .Mid = Thigh, .Tip = Foot }, TwoBoneIkChain{ .Root = Thigh, .Mid = Shin, .Tip = 99 } })
			{
				CHECK_FALSE(IsTwoBoneIkChain(rig, chain));
				AnimationPose solved = pose;
				CHECK_FALSE(SolveTwoBoneIk(rig, solved, chain, TwoBoneIkGoal{ .Position = glm::vec3(0.1f, 0.4f, 0.1f) }));
				CHECK(solved == animated);
			}
			{
				AnimationPose solved = pose;
				REQUIRE(SolveTwoBoneIk(rig, solved, Leg, TwoBoneIkGoal{ .Position = glm::vec3(0.1f, 0.4f, 0.1f), .Pole = glm::vec3(infinity, nan, 0.0f) }));
				for (const glm::mat4& model : ComputeJointModelTransforms(rig, solved))
					for (glm::length_t column = 0; column < 4; ++column)
						for (glm::length_t row = 0; row < 4; ++row)
							CHECK(std::isfinite(model[column][row]));
				CHECK(glm::length(Position(rig, solved, Foot) - glm::vec3(0.1f, 0.4f, 0.1f)) < 1e-4f);
			}
			// A foot on its shin's joint: a bone of zero length.
			SkeletonData folded = rig;
			folded.Joints[Foot].Translation = glm::vec3(0.0f);
			AnimationPose flat = MakeRestPose(folded);
			const AnimationPose flatBefore = flat;
			CHECK_FALSE(SolveTwoBoneIk(folded, flat, Leg, TwoBoneIkGoal{ .Position = glm::vec3(0.1f, 0.6f, 0.2f) }));
			CHECK(flat == flatBefore);

			const LookAtIkJoints head{ .Head = Head, .Neck = Neck, .LeftEye = EyeL, .RightEye = EyeR };
			for (const auto& [forward, up] : { std::pair{ glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f) }, std::pair{ glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f) },
					 std::pair{ glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, -2.0f) } })
			{
				LookAtIkGoal goal = MakeLook(glm::vec3(1.0f, 1.8f, 2.0f), 70.0, 40.0, 25.0, 0.4f);
				goal.Forward = forward;
				goal.Up = up;
				AnimationPose solved = pose;
				CHECK_FALSE(SolveLookAt(rig, solved, head, goal));
				CHECK(solved == animated);
			}
			{
				AnimationPose solved = pose;
				CHECK_FALSE(SolveLookAt(rig, solved, head, MakeLook(Position(rig, pose, Head))));
				CHECK(solved == animated);
				CHECK_FALSE(SolveLookAt(rig, solved, LookAtIkJoints{ .Head = 42 }, MakeLook(glm::vec3(0.0f, 2.0f, 3.0f))));
				CHECK(solved == animated);
			}

			// A pose shorter than the skeleton is refused by both solvers.
			{
				AnimationPose shorter = pose;
				shorter.Joints.resize(Foot);
				shorter.Keyed.resize(Foot);
				const AnimationPose before = shorter;
				CHECK_FALSE(SolveTwoBoneIk(rig, shorter, Leg, TwoBoneIkGoal{ .Position = glm::vec3(0.1f, 0.4f, 0.1f) }));
				CHECK_FALSE(SolveLookAt(rig, shorter, LookAtIkJoints{ .Head = Twist }, MakeLook(glm::vec3(0.0f, 2.0f, 3.0f))));
				CHECK(shorter == before);
			}

			CHECK(TurnTowards(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 2.0f), 0.1f) == glm::vec3(0.0f, 0.0f, 1.0f));
			// Neither a direction: zero, the "no direction yet" a look starts from, never a value that is not finite.
			CHECK(TurnTowards(glm::vec3(0.0f), glm::vec3(0.0f), 0.1f) == glm::vec3(0.0f));
			CHECK(TurnTowards(glm::vec3(0.0f), glm::vec3(nan, 0.0f, 0.0f), 0.1f) == glm::vec3(0.0f));
			CHECK(TurnTowards(glm::vec3(infinity, 0.0f, 0.0f), glm::vec3(1e-9f, 0.0f, 0.0f), 0.1f) == glm::vec3(0.0f));
			CHECK(TurnTowards(glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.0f), 0.1f) == glm::vec3(1.0f, 0.0f, 0.0f));
			const glm::vec3 opposite = TurnTowards(glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, -1.0f), 0.5f);
			CHECK(std::abs(glm::length(opposite) - 1.0f) < 1e-6f);
			CHECK(std::abs(AngleDegrees(opposite, glm::vec3(0.0f, 0.0f, 1.0f)) - 0.5 * 180.0 / Pi) < 1e-3);
		}

		// OffsetJointTranslation (decision 3E's pelvis drop): a model-space offset moves a joint by exactly that offset, its local
		// translation taking it through its parent's rotation and scale (here the pelvis turned 90 degrees about +Y and scaled
		// 2); a root takes it directly; a parent scaled to nothing, or an offset that is not finite, leaves the joint as it was.
		TEST_CASE("AnimationIk: a model-space offset moves a joint through its parent's rotation and scale, and a degenerate parent leaves it")
		{
			const SkeletonData rig = MakeRig();
			AnimationPose pose = MakeRestPose(rig);
			pose.Joints[Pelvis].Rotation = About(glm::vec3(0.0f, 1.0f, 0.0f), 90.0);
			pose.Joints[Pelvis].Scale = glm::vec3(2.0f);
			const glm::vec3 offset(0.0f, -0.1f, 0.05f);
			const glm::vec3 thigh = Position(rig, pose, Thigh);
			const glm::vec3 foot = Position(rig, pose, Foot);
			OffsetJointTranslation(rig, pose, Thigh, offset);
			CHECK(Test::ApproxEqual(Position(rig, pose, Thigh), thigh + offset, 1e-6f));
			CHECK(Test::ApproxEqual(Position(rig, pose, Foot), foot + offset, 1e-6f));
			// The local translation takes the offset through the inverse of the parent's rotation and scale.
			CHECK(Test::ApproxEqual(pose.Joints[Thigh].Translation, glm::vec3(0.1f, 0.0f, 0.0f) + glm::vec3(-0.025f, -0.05f, 0.0f), 1e-6f));

			const glm::vec3 pelvis = pose.Joints[Pelvis].Translation;
			OffsetJointTranslation(rig, pose, Pelvis, offset);
			CHECK(pose.Joints[Pelvis].Translation == pelvis + offset);

			AnimationPose flat = MakeRestPose(rig);
			flat.Joints[Pelvis].Scale = glm::vec3(1.0f, 0.0f, 1.0f);
			const AnimationPose flatBefore = flat;
			OffsetJointTranslation(rig, flat, Thigh, offset);
			CHECK(flat == flatBefore);
			AnimationPose plain = MakeRestPose(rig);
			const AnimationPose plainBefore = plain;
			OffsetJointTranslation(rig, plain, Thigh, glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f));
			OffsetJointTranslation(rig, plain, Thigh, glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f));
			CHECK(plain == plainBefore);
		}

		// TurnTowards (decision 3F's smoothing): within its angle a direction reaches its goal; beyond it, it turns by exactly
		// that angle toward it, in the plane of the two; an angle of 0 holds it.
		TEST_CASE("AnimationIk: a direction turns toward another by at most its angle")
		{
			const glm::vec3 from(0.0f, 0.0f, 1.0f);
			const glm::vec3 to = Direction(60.0, 20.0);
			const glm::vec3 near = TurnTowards(from, to, 90.0f * DegreesToRadians);
			CHECK(Test::ApproxEqual(near, to, 1e-6f));
			const glm::vec3 partial = TurnTowards(from, to * 3.0f, 10.0f * DegreesToRadians);
			CHECK(std::abs(AngleDegrees(partial, from) - 10.0) < 1e-3);
			CHECK(std::abs(AngleDegrees(partial, to) - (AngleDegrees(from, to) - 10.0)) < 1e-3);
			CHECK(std::abs(glm::dot(partial, glm::cross(from, to))) < 1e-6f);
			CHECK(TurnTowards(from, to, 0.0f) == from);
			// Repeated, the turns add up to the angle between the two.
			glm::vec3 look = from;
			int steps = 0;
			while (AngleDegrees(look, to) > 1e-4 && steps < 100)
			{
				look = TurnTowards(look, to, 5.0f * DegreesToRadians);
				++steps;
			}
			CHECK(steps == static_cast<int>(std::ceil(AngleDegrees(from, to) / 5.0 - 1e-6)));
		}

		// The head turns its forward (+Z) toward the point; with NeckShare 0.4 the neck takes about 40% of the yaw and pitch
		// and the head still aims at the point from where the neck moved it. Beyond MaxYaw (70) and MaxPitch (40) the head
		// holds at them; the head's up stays in the plane of its forward and the yaw axis.
		TEST_CASE("AnimationIk: a look-at turns the head toward its goal within its yaw and pitch limits, shared with the neck")
		{
			const SkeletonData rig = MakeRig();
			const AnimationPose rest = MakeRestPose(rig);
			const glm::vec3 head = Position(rig, rest, Head);
			const glm::vec3 point = head + Direction(30.0, 10.0) * 2.0f;
			{
				AnimationPose pose = rest;
				REQUIRE(SolveLookAt(rig, pose, LookAtIkJoints{ .Head = Head }, MakeLook(point)));
				CHECK(AngleDegrees(Forward(rig, pose, Head), point - head) < 1e-3);
				CHECK(pose.Joints[Neck] == rest.Joints[Neck]);
			}
			{
				AnimationPose pose = rest;
				REQUIRE(SolveLookAt(rig, pose, LookAtIkJoints{ .Head = Head, .Neck = Neck }, MakeLook(point, 70.0, 40.0, 25.0, 0.4f)));
				const glm::vec3 neckForward = Forward(rig, pose, Neck);
				CHECK(std::abs(YawDegrees(neckForward) - 12.0) < 0.5);
				CHECK(std::abs(PitchDegrees(neckForward) - 4.0) < 0.5);
				const glm::vec3 moved = Position(rig, pose, Head);
				CHECK(glm::length(moved - head) > 1e-3f);
				CHECK(AngleDegrees(Forward(rig, pose, Head), point - moved) < 1e-3);
			}
			for (const auto& [yaw, pitch, expectedYaw, expectedPitch] : { std::tuple{ 120.0, 0.0, 70.0, 0.0 }, std::tuple{ -150.0, 10.0, -70.0, 10.0 },
					 std::tuple{ 20.0, 60.0, 20.0, 40.0 }, std::tuple{ -30.0, -75.0, -30.0, -40.0 } })
			{
				CAPTURE(yaw);
				CAPTURE(pitch);
				AnimationPose pose = rest;
				REQUIRE(SolveLookAt(rig, pose, LookAtIkJoints{ .Head = Head }, MakeLook(head + Direction(yaw, pitch) * 3.0f)));
				const glm::vec3 forward = Forward(rig, pose, Head);
				CHECK(std::abs(YawDegrees(forward) - expectedYaw) < 1e-2);
				CHECK(std::abs(PitchDegrees(forward) - expectedPitch) < 1e-2);
				const glm::vec3 up = ComputeJointModelRotation(rig, pose, Head) * glm::vec3(0.0f, 1.0f, 0.0f);
				CHECK(std::abs(glm::dot(up, glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), forward))) < 1e-5f);
			}
			// A head joint whose rest rotation makes its own -X face +Z and its own +Z point up looks with those axes.
			{
				SkeletonData turnedRig = rig;
				turnedRig.Joints[Head].Rotation = About(glm::vec3(0.0f, 1.0f, 0.0f), 90.0) * About(glm::vec3(1.0f, 0.0f, 0.0f), -90.0);
				const AnimationPose turnedRest = MakeRestPose(turnedRig);
				LookAtIkGoal goal = MakeLook(head + Direction(30.0, 10.0) * 2.0f);
				goal.Forward = glm::vec3(-1.0f, 0.0f, 0.0f);
				goal.Up = glm::vec3(0.0f, 0.0f, 1.0f);
				AnimationPose pose = turnedRest;
				REQUIRE(SolveLookAt(turnedRig, pose, LookAtIkJoints{ .Head = Head }, goal));
				const glm::vec3 forward = ComputeJointModelRotation(turnedRig, pose, Head) * glm::vec3(-1.0f, 0.0f, 0.0f);
				CHECK(AngleDegrees(forward, goal.Point - head) < 1e-3);
			}
			// Decision 3B: a head its clip tilts 30 degrees down (a goat grazing) still yaws about its neck's up, and its pitch
			// counts from the tilt: a visitor 60 degrees round at the head's height is looked at level (a pitch of +30), and with
			// MaxPitch 20 the head stops 10 degrees below level.
			for (const auto& [maxPitch, elevation] : { std::pair{ 40.0, 0.0 }, std::pair{ 20.0, -10.0 } })
			{
				CAPTURE(maxPitch);
				AnimationPose pose = rest;
				pose.Joints[Head].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), 30.0);
				REQUIRE(PitchDegrees(Forward(rig, pose, Head)) < -29.9);
				REQUIRE(
					SolveLookAt(rig, pose, LookAtIkJoints{ .Head = Head }, MakeLook(head + Direction(60.0, 0.0) * 3.0f, 70.0, maxPitch)));
				const glm::vec3 forward = Forward(rig, pose, Head);
				CHECK(std::abs(YawDegrees(forward) - 60.0) < 1e-2);
				CHECK(std::abs(PitchDegrees(forward) - elevation) < 1e-2);
			}
			// A neck the look does not turn (NeckShare 0) keeps its rotation bit for bit at any weight.
			for (const float weight : { 0.25f, 0.5f, 0.75f })
			{
				CAPTURE(weight);
				AnimationPose pose = rest;
				pose.Joints[Neck].Rotation = About(glm::vec3(0.0f, 1.0f, 0.0f), 30.0);
				const glm::quat neck = pose.Joints[Neck].Rotation;
				LookAtIkGoal goal = MakeLook(point);
				goal.Weight = weight;
				REQUIRE(SolveLookAt(rig, pose, LookAtIkJoints{ .Head = Head, .Neck = Neck }, goal));
				CHECK(pose.Joints[Neck].Rotation == neck);
			}
			// Weight 0.5 turns the head part of the way.
			AnimationPose half = rest;
			LookAtIkGoal goal = MakeLook(point);
			goal.Weight = 0.5f;
			REQUIRE(SolveLookAt(rig, half, LookAtIkJoints{ .Head = Head }, goal));
			const double halfYaw = YawDegrees(Forward(rig, half, Head));
			CHECK(halfYaw > 5.0);
			CHECK(halfYaw < 25.0);
			goal.Weight = 0.0f;
			AnimationPose none = rest;
			CHECK_FALSE(SolveLookAt(rig, none, LookAtIkJoints{ .Head = Head }, goal));
			CHECK(none == rest);
		}

		// The eyes, below the head, each turn their own forward (+Z) to the point from where they are: exactly when it lies
		// within EyeMaxAngle of the head's new forward, and to that angle toward it beyond.
		TEST_CASE("AnimationIk: the eyes turn toward the goal within their own limit")
		{
			const SkeletonData rig = MakeRig();
			const AnimationPose rest = MakeRestPose(rig);
			const LookAtIkJoints joints{ .Head = Head, .Neck = Neck, .LeftEye = EyeL, .RightEye = EyeR };
			const glm::vec3 head = Position(rig, rest, Head);
			{
				const glm::vec3 point = head + Direction(25.0, -5.0) * 1.0f;
				AnimationPose pose = rest;
				REQUIRE(SolveLookAt(rig, pose, joints, MakeLook(point, 70.0, 40.0, 25.0, 0.3f)));
				for (const uint32_t eye : { EyeL, EyeR })
				{
					CAPTURE(eye);
					CHECK(AngleDegrees(Forward(rig, pose, eye), point - Position(rig, pose, eye)) < 1e-2);
				}
				// Each converges on the point from its own side.
				CHECK(AngleDegrees(Forward(rig, pose, EyeL), Forward(rig, pose, EyeR)) > 0.5);
			}
			{
				// The head holds at a yaw of 20 degrees; the point is 60 degrees round, so each eye stops 25 degrees past the head.
				const glm::vec3 point = head + Direction(60.0, 0.0) * 4.0f;
				AnimationPose pose = rest;
				REQUIRE(SolveLookAt(rig, pose, joints, MakeLook(point, 20.0, 40.0, 25.0, 0.0f)));
				const glm::vec3 headForward = Forward(rig, pose, Head);
				CHECK(std::abs(YawDegrees(headForward) - 20.0) < 1e-2);
				for (const uint32_t eye : { EyeL, EyeR })
				{
					CAPTURE(eye);
					const glm::vec3 eyeForward = Forward(rig, pose, eye);
					CHECK(std::abs(AngleDegrees(eyeForward, headForward) - 25.0) < 1e-2);
					CHECK(YawDegrees(eyeForward) > YawDegrees(headForward));
				}
			}
		}

		// Determinism (decisions 3B and 6): 600 steps of a leg reaching for a goal circling it (with a moving pole, a varying
		// weight and a rotation goal) and a head, neck and eyes following a point, each step solved over the same bent pose,
		// hash every step's joint model matrices to one committed digest in Debug and Release.
		TEST_CASE("AnimationIk: solved poses hash to their committed digest in every configuration")
		{
			const SkeletonData rig = MakeRig();
			AnimationPose bent = MakeRestPose(rig);
			bent.Joints[Thigh].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), -12.0);
			bent.Joints[Shin].Rotation = About(glm::vec3(1.0f, 0.0f, 0.0f), 24.0);
			bent.Joints[Spine].Rotation = About(glm::vec3(0.0f, 0.0f, 1.0f), 7.0);
			const LookAtIkJoints joints{ .Head = Head, .Neck = Neck, .LeftEye = EyeL, .RightEye = EyeR };
			XXH64Hasher hasher;
			glm::vec3 look(0.0f);
			for (int step = 0; step < 600; ++step)
			{
				const double angle = static_cast<double>(step) * 0.05;
				const SinCosResult<double> turn = DetMath::SinCos(angle);
				AnimationPose pose = bent;
				TwoBoneIkGoal goal;
				goal.Position = glm::vec3(0.1f + 0.35f * static_cast<float>(turn.Cos), 0.45f + 0.2f * static_cast<float>(turn.Sin), 0.3f * static_cast<float>(turn.Sin));
				goal.Rotation = About(glm::vec3(0.0f, 1.0f, 0.0f), 30.0 * turn.Cos);
				goal.Pole = glm::vec3(static_cast<float>(turn.Sin), 0.0f, 1.0f);
				goal.Weight = 0.5f + 0.5f * static_cast<float>(turn.Cos * turn.Cos);
				goal.RotationWeight = 0.75f;
				static_cast<void>(SolveTwoBoneIk(rig, pose, Leg, goal));
				const glm::vec3 point(2.0f * static_cast<float>(turn.Sin), 1.6f + 0.5f * static_cast<float>(turn.Cos), 1.5f * static_cast<float>(turn.Cos));
				look = TurnTowards(look, point - Position(rig, pose, Head), 3.0f * DegreesToRadians);
				static_cast<void>(SolveLookAt(rig, pose, joints, MakeLook(Position(rig, pose, Head) + look * 2.0f, 70.0, 40.0, 25.0, 0.4f)));
				const std::vector<glm::mat4> model = ComputeJointModelTransforms(rig, pose);
				const uint64_t digest = ComputeAnimationPoseDigest(model, pose.Morphs);
				hasher.Update(std::as_bytes(std::span(&digest, 1)));
			}
			// Committed from Debug and confirmed in Release.
			CHECK(std::format("{:016x}", hasher.Digest()) == "8a71a81dfc26f83c");
		}
	}

}
