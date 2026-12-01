#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/SkeletonData.h"
#include "Engine/Core/Random.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/ComponentRegistration.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <utility>

// The Animation category (M23, C23.3, C-SKEL, C-MORPH, C-ANIM-BLEND; Docs/Decisions/0034-m23-contract.md decision 28; ADR
// 0028's phase-2 ledger: a milestone's new components go in categories of their own after Scripting): the Animator, which
// poses a skeleton from its layers' clips in the fixed step, and the SkinnedMesh, which deforms its MeshRenderer's mesh by
// that pose and by morph weights. Registered by the contract, so every W23.3 stream builds on the final entries.
// FeatureTest's Animation.scene and the SkinnedPose golden scene hold them; no audited demo does. M41
// (Docs/Decisions/0058-m41-bone-attachments.md decision 3) appends the BoneAttachment, which places its entity on a joint of
// the Animator above it each fixed step (Scene/BoneAttachments.h).
// M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3C) appends the AnimatorIk, which poses its Animator's
// limbs, pelvis and head after the layers' pose (Scene/AnimatorIk.h).

namespace Engine {

	namespace Utils {

		// An Animator's blend stack holds at most MaxAnimatorLayers layers.
		static void ValidateAnimator(const AnimatorComponent& animator, ValidationContext& context)
		{
			if (animator.Layers.size() > MaxAnimatorLayers)
				context.Error("Layers", std::format("must hold at most {} layers, not {}", MaxAnimatorLayers, animator.Layers.size()));
		}

		static void MakeAnimatorValid(AnimatorComponent& animator, Random& /*random*/)
		{
			if (animator.Layers.size() > MaxAnimatorLayers)
				animator.Layers.resize(MaxAnimatorLayers);
		}

		// A SkinnedMesh holds at most MaxMeshMorphTargets morph weights, each finite in [-1, 1].
		static void ValidateSkinnedMesh(const SkinnedMeshComponent& skinned, ValidationContext& context)
		{
			if (skinned.MorphWeights.size() > MaxMeshMorphTargets)
			{
				context.Error("MorphWeights", std::format("must hold at most {} weights, not {}", MaxMeshMorphTargets, skinned.MorphWeights.size()));
			}
			for (size_t index = 0; index < skinned.MorphWeights.size(); ++index)
			{
				const float weight = skinned.MorphWeights[index];
				if (!std::isfinite(weight) || weight < -1.0f || weight > 1.0f)
					context.Error("MorphWeights", std::format("weight {} must be finite and in [-1, 1]", index));
			}
		}

		static void MakeSkinnedMeshValid(SkinnedMeshComponent& skinned, Random& /*random*/)
		{
			if (skinned.MorphWeights.size() > MaxMeshMorphTargets)
				skinned.MorphWeights.resize(MaxMeshMorphTargets);
			for (float& weight : skinned.MorphWeights)
				weight = std::isfinite(weight) ? std::clamp(weight, -1.0f, 1.0f) : 0.0f;
		}

		// M41 (decision 3): a BoneAttachment's Bone is a joint name a Skeleton can hold, at most MaxSkeletonJointNameBytes of
		// valid UTF-8 (empty is valid: the attachment is reported, never refused, ANIMATION_ATTACHMENT_INVALID).
		static void ValidateBoneAttachment(const BoneAttachmentComponent& attachment, ValidationContext& context)
		{
			if (attachment.Bone.size() > MaxSkeletonJointNameBytes)
				context.Error("Bone", std::format("must hold at most {} bytes, not {}", MaxSkeletonJointNameBytes, attachment.Bone.size()));
			else if (!IsValidUtf8(attachment.Bone))
				context.Error("Bone", "must be valid UTF-8");
		}

		static void MakeBoneAttachmentValid(BoneAttachmentComponent& attachment, Random& /*random*/)
		{
			if (attachment.Bone.size() > MaxSkeletonJointNameBytes || !IsValidUtf8(attachment.Bone))
				attachment.Bone.clear();
		}

		// M57 (decision 3C): a joint name a Skeleton can hold, at most MaxSkeletonJointNameBytes of valid UTF-8 (empty is valid:
		// ANIMATION_IK_INVALID reports what it leaves unsolved).
		static bool IsJointName(const std::string& name)
		{
			return name.size() <= MaxSkeletonJointNameBytes && IsValidUtf8(name);
		}

		static void ValidateJointName(std::string_view field, const std::string& name, ValidationContext& context)
		{
			if (name.size() > MaxSkeletonJointNameBytes)
				context.Error(field, std::format("must hold at most {} bytes, not {}", MaxSkeletonJointNameBytes, name.size()));
			else if (!IsValidUtf8(name))
				context.Error(field, "must be valid UTF-8");
		}

		// The look-at's axes frame the head: each at least MinAnimatorIkAxisLength long, and the sine of the angle between them
		// at least MinAnimatorIkAxisSine.
		static bool AreLookAxesUsable(const glm::vec3& forward, const glm::vec3& up)
		{
			const float forwardLength = glm::length(forward);
			const float upLength = glm::length(up);
			if (!(forwardLength >= MinAnimatorIkAxisLength) || !(upLength >= MinAnimatorIkAxisLength))
				return false;
			return glm::length(glm::cross(forward / forwardLength, up / upLength)) >= MinAnimatorIkAxisSine;
		}

		// An AnimatorIk holds at most MaxAnimatorIkLimbs limbs, joint names a Skeleton can hold, a look-at frame its axes
		// define, and unique, non-empty layer names.
		static void ValidateAnimatorIk(const AnimatorIkComponent& ik, ValidationContext& context)
		{
			if (ik.Limbs.size() > MaxAnimatorIkLimbs)
				context.Error("Limbs", std::format("must hold at most {} limbs, not {}", MaxAnimatorIkLimbs, ik.Limbs.size()));
			context.PushKey("Limbs");
			for (size_t index = 0; index < ik.Limbs.size(); ++index)
			{
				const AnimatorIkLimb& limb = ik.Limbs[index];
				context.PushKey(std::to_string(index));
				ValidateJointName("Root", limb.Root, context);
				ValidateJointName("Mid", limb.Mid, context);
				ValidateJointName("Tip", limb.Tip, context);
				context.PopKey();
			}
			context.PopKey();
			context.PushKey("LookAt");
			ValidateJointName("Head", ik.LookAt.Head, context);
			ValidateJointName("Neck", ik.LookAt.Neck, context);
			ValidateJointName("LeftEye", ik.LookAt.LeftEye, context);
			ValidateJointName("RightEye", ik.LookAt.RightEye, context);
			if (!AreLookAxesUsable(ik.LookAt.Forward, ik.LookAt.Up))
			{
				std::string message = std::format("Forward and Up must each be at least {} long and not parallel (the sine of their angle at least {})",
					MinAnimatorIkAxisLength, MinAnimatorIkAxisSine);
				context.Error("Forward", std::move(message));
			}
			context.PopKey();
			context.PushKey("Ground");
			ValidateJointName("Pelvis", ik.Ground.Pelvis, context);
			std::set<std::string_view> layers;
			for (const std::string& layer : ik.Ground.Layers)
			{
				if (layer.empty())
					context.Error("Layers", "a layer name is empty");
				else if (!layers.insert(layer).second)
					context.Error("Layers", std::format("the layer '{}' is named twice", layer));
			}
			context.PopKey();
		}

		static void MakeAnimatorIkValid(AnimatorIkComponent& ik, Random& /*random*/)
		{
			if (ik.Limbs.size() > MaxAnimatorIkLimbs)
				ik.Limbs.resize(MaxAnimatorIkLimbs);
			const auto clean = [](std::string& name)
			{
				if (!IsJointName(name))
					name.clear();
			};
			for (AnimatorIkLimb& limb : ik.Limbs)
			{
				clean(limb.Root);
				clean(limb.Mid);
				clean(limb.Tip);
			}
			for (std::string* name : { &ik.LookAt.Head, &ik.LookAt.Neck, &ik.LookAt.LeftEye, &ik.LookAt.RightEye, &ik.Ground.Pelvis })
				clean(*name);
			if (!AreLookAxesUsable(ik.LookAt.Forward, ik.LookAt.Up))
			{
				ik.LookAt.Forward = glm::vec3(0.0f, 0.0f, 1.0f);
				ik.LookAt.Up = glm::vec3(0.0f, 1.0f, 0.0f);
			}
			std::set<std::string> seen;
			std::erase_if(ik.Ground.Layers, [&seen](const std::string& layer)
			{
				return layer.empty() || !seen.insert(layer).second;
			});
		}

	}

	void RegisterAnimationComponents(TypeRegistry& registry)
	{
		registry.Enum<AnimatorRootMotion>("AnimatorRootMotion", "What an Animator does with its skeleton's root motion.")
			.Entry(AnimatorRootMotion::None, "None", "The root motion stays in the pose, so the mesh moves away from the entity.")
			.Entry(AnimatorRootMotion::Apply, "Apply", "The root motion moves the entity's Transform each fixed step; the mesh stays at the entity.")
			.Entry(AnimatorRootMotion::Extract, "Extract",
				"The root motion is held out of the pose and only reported by Animator:GetRootMotion, for a script to apply.");

		registry.Struct<AnimatorLayer>("AnimatorLayer", "One layer of an Animator's blend stack: a clip played at a time, speed and weight.")
			.Field("Clip", &AnimatorLayer::Clip, "The animation clip the layer plays; null plays nothing.")
			.Field("Time", &AnimatorLayer::Time, "How far into the clip the layer is, in seconds; advanced each fixed step by the step times Speed.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAnimatorTime), .Unit = "s" })
			.Field("Speed", &AnimatorLayer::Speed, "How fast the layer's time advances; 0 holds it.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAnimatorSpeed) })
			.Field("Weight", &AnimatorLayer::Weight,
				"How much the layer's animated joints override the layers before it, from 0 (none) to 1 (fully); for an Additive layer, how much of "
				"its clip's difference from the clip's first frame is added.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Loop", &AnimatorLayer::Loop, "Whether the clip starts again at its end; otherwise its last pose holds.")
			.Field("Additive", &AnimatorLayer::Additive,
				"Whether the layer adds its clip's difference from the clip's first frame to the layers before it (a lean or a breath on top of a "
				"walk), by its Weight, instead of overriding them; an additive layer's root moves no entity.");

		RegisterComponent<AnimatorComponent>(registry, "Animator",
			"Poses a skeleton from layers of animation clips, blended by their weights, each fixed step; skinned meshes on the entity and below it follow.")
			.Category("Animation")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Skeleton", &AnimatorComponent::Skeleton, "The skeleton the layers' clips pose; null poses nothing.")
			.Field("Layers", &AnimatorComponent::Layers, "The layers, at most eight, blended in order over the skeleton's rest pose.")
			.Field("Playing", &AnimatorComponent::Playing, "Whether the layers' times advance each fixed step; the pose follows the times either way.")
			.Field("RootMotion", &AnimatorComponent::RootMotion, "What happens to the skeleton's root motion: kept in the pose, applied to the entity or only reported.")
			.Validate(&Utils::ValidateAnimator)
			.Generate(&Utils::MakeAnimatorValid);

		RegisterComponent<SkinnedMeshComponent>(registry, "SkinnedMesh",
			"Deforms the entity's MeshRenderer mesh: its skin follows the nearest Animator on the entity or above it, and its morph targets take weights.")
			.Category("Animation")
			.Version(1)
			.Requires<MeshRendererComponent>()
			.Field("MorphWeights", &SkinnedMeshComponent::MorphWeights,
				"One weight in [-1, 1] per morph target of the mesh, in order; a missing weight is the target's default, and an animated weight overrides it.")
			.Validate(&Utils::ValidateSkinnedMesh)
			.Generate(&Utils::MakeSkinnedMeshValid);

		RegisterComponent<BoneAttachmentComponent>(registry, "BoneAttachment",
			"Places the entity on a joint of the Animator's Skeleton (a bone), the Animator being the nearest one above the entity, each fixed step "
			"after the pose is sampled; the entity and its children draw with the skin.")
			.Category("Animation")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Bone", &BoneAttachmentComponent::Bone,
				"The name of a joint of the Animator's Skeleton (a bone), matched exactly as Animator:GetJointTransform matches it; empty attaches to "
				"nothing.")
			.Field("Offset", &BoneAttachmentComponent::Offset,
				"The entity's position relative to the joint it attaches to, a joint of the Animator's Skeleton (a bone), in metres along the joint's "
				"axes, in the Animator entity's units.",
				{ .Unit = "m" })
			.Field("Rotation", &BoneAttachmentComponent::Rotation,
				"The entity's rotation relative to the joint it attaches to, a joint of the Animator's Skeleton (a bone): a unit quaternion.")
			.Validate(&Utils::ValidateBoneAttachment)
			.Generate(&Utils::MakeBoneAttachmentValid);

		// M57 (decision 3C): the AnimatorIk and its three structs, after the BoneAttachment.
		registry.Struct<AnimatorIkLimb>("AnimatorIkLimb",
					"One two-bone chain an AnimatorIk poses (a thigh, its shin and its foot; an upper arm, its forearm and its hand), put on a goal.")
			.Field("Root", &AnimatorIkLimb::Root, "The chain's first joint (a thigh, an upper arm), named as the Animator's Skeleton names it, matched exactly.")
			.Field("Mid", &AnimatorIkLimb::Mid, "The chain's middle joint (a shin, a forearm), below Root; it bends toward Pole.")
			.Field("Tip", &AnimatorIkLimb::Tip, "The chain's last joint (a foot, a hand), below Mid; it is put on the goal.")
			.Field("Target", &AnimatorIkLimb::Target,
				"The entity whose space Position and Rotation are in; none puts them in world space. Not read when the limb is grounded.")
			.Field("Position", &AnimatorIkLimb::Position,
				"The tip's goal, in metres in Target's space (in world space without a Target). Not read when the limb is grounded.", { .Unit = "m" })
			.Field("Rotation", &AnimatorIkLimb::Rotation,
				"The tip's goal rotation in Target's space (in world space without a Target), a unit quaternion that RotationWeight reaches. Not "
				"read when the limb is grounded.")
			.Field("Pole", &AnimatorIkLimb::Pole,
				"The direction the middle joint bends toward, in the Animator entity's space; zero keeps the animated bend (+Z for a straight chain).")
			.Field("Weight", &AnimatorIkLimb::Weight,
				"How much of the solved chain replaces the animated one, from 0 (none) to 1 (all); a grounded limb's is multiplied by Ground.Weight.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("RotationWeight", &AnimatorIkLimb::RotationWeight,
				"How far the tip turns to the goal's rotation, from 0 (it keeps its own, turning with its parent) to 1 (exactly); a grounded tip's goal "
				"rotation is its animated one turned onto the slope by Ground.AlignToSlope.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Ground", &AnimatorIkLimb::Ground,
				"Whether the goal comes from the ground under the animated tip (the AnimatorIk's Ground settings) instead of Target, Position and Rotation.");

		registry.Struct<AnimatorIkLookAt>("AnimatorIkLookAt", "A head, with a neck above it and two eyes below it, turned toward a point within limits.")
			.Field("Head", &AnimatorIkLookAt::Head, "The head joint, named as the Animator's Skeleton names it; empty looks at nothing.")
			.Field("Neck", &AnimatorIkLookAt::Neck, "The neck joint above the head, which takes NeckShare of the turn; empty for none.")
			.Field("LeftEye", &AnimatorIkLookAt::LeftEye, "The left eye joint below the head, turned toward the point within EyeMaxAngle; empty for none.")
			.Field("RightEye", &AnimatorIkLookAt::RightEye, "The right eye joint below the head, turned toward the point within EyeMaxAngle; empty for none.")
			.Field("Target", &AnimatorIkLookAt::Target, "The entity whose space Position is in; none puts it in world space.")
			.Field("Position", &AnimatorIkLookAt::Position, "The point looked at, in metres in Target's space (in world space without a Target).",
				{ .Unit = "m" })
			.Field("Forward", &AnimatorIkLookAt::Forward,
				"The head's forward axis in the head joint's own space (the eyes take it in theirs); not zero and not parallel to Up.")
			.Field("Up", &AnimatorIkLookAt::Up,
				"The head's up axis in the head joint's own space, about which it turns left and right; not zero and not parallel to Forward.")
			.Field("MaxYaw", &AnimatorIkLookAt::MaxYaw, "The most the head turns left or right of its animated forward, in degrees; beyond it the head holds there.",
				{ .Min = 0.0, .Max = 180.0, .Unit = "deg" })
			.Field("MaxPitch", &AnimatorIkLookAt::MaxPitch, "The most the head tilts up or down from its animated forward, in degrees.",
				{ .Min = 0.0, .Max = 90.0, .Unit = "deg" })
			.Field("EyeMaxAngle", &AnimatorIkLookAt::EyeMaxAngle, "The most the eyes look away from the head's new forward, in degrees.",
				{ .Min = 0.0, .Max = 90.0, .Unit = "deg" })
			.Field("NeckShare", &AnimatorIkLookAt::NeckShare, "The share of the turn the neck takes, from 0 to 1; the head takes the rest.", { .Min = 0.0, .Max = 1.0 })
			.Field("TurnSpeed", &AnimatorIkLookAt::TurnSpeed, "How fast the look turns toward a moving point, in degrees per second; 0 turns at once.",
				{ .Min = 0.0, .Max = 3600.0, .Unit = "deg/s" })
			.Field("Weight", &AnimatorIkLookAt::Weight, "How much of the solved look replaces the animated head, neck and eyes, from 0 (none) to 1 (all).",
				{ .Min = 0.0, .Max = 1.0 });

		registry.Struct<AnimatorIkGround>("AnimatorIkGround", "How an AnimatorIk's grounded limbs find the ground, and how far its pelvis drops to reach it.")
			.Field("Pelvis", &AnimatorIkGround::Pelvis, "The joint lowered toward the lower foot (the hips), named as the Animator's Skeleton names it.")
			.Field("Layers", &AnimatorIkGround::Layers,
				"The physics layers the ground probes hit, by name from project settings; empty probes every layer. The character's own bodies and "
				"triggers are never ground.")
			.Field("ProbeAbove", &AnimatorIkGround::ProbeAbove, "How far above the animated tip a ground probe starts, in metres.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAnimatorIkProbeLength), .Unit = "m" })
			.Field("ProbeBelow", &AnimatorIkGround::ProbeBelow, "How far below the animated tip a ground probe reaches, in metres.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAnimatorIkProbeLength), .Unit = "m" })
			.Field("FootHeight", &AnimatorIkGround::FootHeight,
				"The tip joint's height above its sole, in metres: a grounded foot rests this far above the ground along its normal.",
				{ .Min = 0.0, .Max = 1.0, .Unit = "m" })
			.Field("MaxPelvisDrop", &AnimatorIkGround::MaxPelvisDrop, "The most the pelvis drops toward the lower foot, in metres.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAnimatorIkPelvisDrop), .Unit = "m" })
			.Field("PelvisSpeed", &AnimatorIkGround::PelvisSpeed, "How fast the pelvis's drop eases, in metres per second; 0 drops at once.",
				{ .Min = 0.0, .Max = 100.0, .Unit = "m/s" })
			.Field("AlignToSlope", &AnimatorIkGround::AlignToSlope,
				"How far a grounded tip's goal rotation turns from world up onto the ground's normal, from 0 (level) to 1 (along the slope).",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Weight", &AnimatorIkGround::Weight,
				"How much of the ground placement applies, from 0 (none: the pelvis eases back) to 1 (all); each grounded limb's Weight multiplies it.",
				{ .Min = 0.0, .Max = 1.0 });

		RegisterComponent<AnimatorIkComponent>(registry, "AnimatorIk",
			"Inverse kinematics on the entity's Animator each fixed step, after its layers' pose: two-bone limbs put on targets or the ground, the "
			"pelvis lowered to the lower foot, and a head and eyes turned toward a point.")
			.Category("Animation")
			.Version(1)
			.Requires<AnimatorComponent>()
			.Field("Limbs", &AnimatorIkComponent::Limbs, "At most four two-bone chains (legs, arms), solved in order after the ground placement.")
			.Field("LookAt", &AnimatorIkComponent::LookAt, "The head, neck and eyes turned toward a point, solved after the limbs.")
			.Field("Ground", &AnimatorIkComponent::Ground, "How the grounded limbs probe the ground and how far the pelvis drops.")
			.Field("PelvisOffset", &AnimatorIkComponent::PelvisOffset,
				"The pelvis's current drop toward the ground, in metres (0 or below); written by the engine only.",
				{ .Min = -static_cast<double>(MaxAnimatorIkPelvisDrop), .Max = 0.0, .Unit = "m", .ReadOnly = true })
			.Field("LookDirection", &AnimatorIkComponent::LookDirection,
				"The direction the head looks, a unit vector in the Animator entity's space (zero before its first look); written by the engine only.",
				{ .ReadOnly = true })
			.Validate(&Utils::ValidateAnimatorIk)
			.Generate(&Utils::MakeAnimatorIkValid);
	}

}
