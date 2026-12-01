#pragma once

#include "Engine/Animation/AnimationPose.h"
#include "Engine/Asset/Asset.h"
#include "Engine/Asset/SkeletonData.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Time.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/AnimationValidation.h"

#include <entt/entity/fwd.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Inverse kinematics in a scene (M57, Docs/Decisions/0077-m57-ik-and-additive-layers.md decisions 3D to 3H; Architecture
// §5.3, §5.7 step 4c and §9.5): the AnimatorIk component (Scene/Components/AnimatorIkComponent.h) posed by the solving pass,
// the AnimationSystem phase's second pass (Scene/AnimationSystem.h), after every Animator was stepped and posed (root motion
// Apply included) and the SkinnedMesh findings, and before M41's attaching pass and the event dispatch, so the attachments,
// OnAnimationEvent, Animator:GetJointTransform, Test.GetPoseDigest, the skin and PhysicsPreStep read the solved pose. It runs
// while the scene holds an AnimatorIk, in Play and Simulate, not under the world pause (the phase does not run); never in edit
// scenes or for the editor's animation preview (PoseAnimator).
//
// The pass (AnimatorIkPass::Run) visits the AnimatorIk entities in canonical order (Scene::CollectCanonical, counted in
// EntitiesVisited), skipping one pending destruction or effectively disabled, or whose Animator has no pose this tick (the
// stepping pass kept the blended local pose of each Animator whose entity holds an AnimatorIk: AnimatorIkPoses). Per entity,
// with W the Animator entity's world matrix (TransformSystem::ComputeWorldMatrix, after this tick's gameplay writes and every
// Animator's root motion Apply):
//   1. Ground placement, when Ground.Weight is above 0 and a limb has Ground:
//      - The plane: the world height of the origin of the nearest entity at or above the Animator's holding a
//        CharacterController (the capsule's base), else of the Animator entity.
//      - The probes, per grounded limb in list order: one PhysicsSystem::RaycastAll straight down from the animated tip
//        raised by ProbeAbove, over ProbeAbove + ProbeBelow, on the layers Ground.Layers names (empty: every layer; a name
//        the session does not declare is left out). The ground is the first hit whose body is not the character's own (the
//        body of the plane's entity or of an entity below it: the CharacterController's entity, or the Animator's without
//        one) and whose collider entity holds a solid collider or a Foliage and no CharacterController (a trigger is not
//        ground, nor another character's capsule), since queries see them all. A hit does not say which of its entity's
//        bodies it struck, so a trigger collider on an entity that also holds a solid collider is ground (an accepted
//        limit: put such a trigger on its own entity).
//      - The goal: the hit point plus its normal times FootHeight, raised along world +Y by the animated tip's lift (its
//        height above the plane less FootHeight, when above 0), so a stance foot rests FootHeight above the slope along its
//        normal and a swinging foot keeps its lift; its rotation the animated tip's world rotation turned from world up onto
//        the normal by AlignToSlope (SlerpQuaternion from the identity), which the limb's RotationWeight reaches.
//      - The pelvis: the target drop is the smallest (goal height - animated tip height) over the hits, clamped to
//        [-MaxPelvisDrop, 0], 0 without a hit; PelvisOffset moves toward it by at most PelvisSpeed * FixedDelta (at once for
//        a PelvisSpeed of 0). The Pelvis joint's local translation is lowered by PelvisOffset * Ground.Weight along world -Y,
//        brought into its parent's space (OffsetJointTranslation). Then each grounded limb with a hit is solved
//        (SolveTwoBoneIk) by its Weight times Ground.Weight; a missed one stays animated. Without physics every probe misses.
//      Without ground placement (Ground.Weight 0, or no grounded limb), PelvisOffset eases back toward 0 at PelvisSpeed and
//      lowers nothing.
//   2. The other limbs, in list order: the goal is Target's world matrix times T(Position) times R(Rotation), taken into the
//      Animator entity's space through the products of the local matrices below their nearest common ancestor when they
//      share one (so a seated driver's goal on its wheel does not depend on where the vehicle is), through both world
//      matrices otherwise, and through inverse(W) for a world goal (no Target). A Target missing, pending destruction or
//      disabled skips its limb that tick, as does a goal that is not finite. Solved by the limb's Weight with its Pole and
//      RotationWeight; a goal matrix that does not decompose (a Target scaled to nothing) gives its position alone, the tip
//      then keeping its animated rotation (no RotationWeight).
//   3. The look-at, last, when Head names a joint and LookAt.Weight is above 0: the direction from the head (after the limbs)
//      to the point (Position in Target's space, or world space), in the Animator entity's space; LookDirection turns toward
//      it by at most TurnSpeed * FixedDelta (at once for a TurnSpeed of 0, and at the first look, while it is zero); the
//      head, neck and eyes then follow the point along LookDirection at the point's distance (SolveLookAt).
//   4. The joint model and skin matrices are composed once and the entity's AnimationPoseComponent rewritten (runtime-only:
//      no revision). A solved pose that is not finite is dropped for the tick and the stepped pose kept, with one warning per
//      Animator (M23's rule).
//   5. PelvisOffset and LookDirection are patched through the scene only when they differ bit for bit, so a held pose
//      changes no revision.
// A target written in OnFixedUpdate, a task or a native step is reached in the same tick; one written later in the tick from
// the next. A target that is an attached entity, or below one, is read where the last attaching pass placed it.
//
// Findings: ANIMATION_IK_INVALID (FindAnimatorIkIssues' causes), raised once per entity at run time like M41's, and by
// project.validate. The pass skips what a finding names: a limb with a joint its Skeleton lacks or that is no chain, a
// grounded limb without a Pelvis (the whole placement), a look-at whose head is missing.
//
// Determinism: IEEE-exact operations, sqrt and DetMath only (the simulation path), over the Animators' poses (pure functions
// of their fields, the assets and the tick), the scene's Transforms and the sorted, deterministic queries of the physics
// as the last step left them, in canonical order; the only state is the two component fields.
//
// Threading: main thread only, like the scene.

namespace Engine {

	class AssetManager;
	class PhysicsLayerTable;
	class PhysicsSystem;
	class Scene;

	// Warning, not fixable: an AnimatorIk cannot pose what it names: a joint name (a limb's Root, Mid or Tip, Ground.Pelvis, or
	// a LookAt joint) its Animator's Skeleton (one that loads) lacks, with up to three close names; a limb whose Root, Mid and
	// Tip are not a chain of ancestors (or name no joint); a grounded limb with an empty Ground.Pelvis; a Ground.Layers name the
	// project's physics layers do not declare; a LookAt naming a Neck or eyes without a Head. Appended after M52's
	// RENDER_LAYER_UNKNOWN in both of ProjectValidator.cpp's tables (ADR 0060's phase 10 ledger), an array of its own.
	inline constexpr std::string_view AnimationIkInvalidCode = "ANIMATION_IK_INVALID";
	inline constexpr std::array<std::string_view, 1> AnimatorIkDiagnosticCodes = { AnimationIkInvalidCode };

	// The ANIMATION_IK_INVALID findings of `scene`'s AnimatorIks (effectively enabled entities, canonical order), at most one per
	// entity, the first cause in the order of AnimationIkInvalidCode's comment; each an AnimationSceneIssue on the entity,
	// Component "AnimatorIk", Field "Limbs", "Ground" or "LookAt", Severity Warning. The Skeleton loads through `assets` (a
	// null or failing one checks no joint name); `layers` null checks no layer name. What project.validate reports. Pure; main
	// thread.
	[[nodiscard]] std::vector<AnimationSceneIssue> FindAnimatorIkIssues(
		const Scene& scene, AssetManager& assets, const PhysicsLayerTable* layers);

	// The blended local poses the stepping pass kept this tick, by Animator entity: those of the Animators whose entity holds an
	// AnimatorIk and whose pose was written (the AnimationSystem's scratch).
	using AnimatorIkPoses = std::map<UUID, AnimationPose>;

	// The solving pass and what it keeps across ticks (owned by the AnimationSystem, as BoneAttachmentPass is): the joint
	// indices found per Skeleton and name, the entities whose finding was reported and those whose solved pose was not finite.
	// Not copyable.
	class AnimatorIkPass
	{
	public:
		AnimatorIkPass() = default;
		AnimatorIkPass(const AnimatorIkPass&) = delete;
		AnimatorIkPass& operator=(const AnimatorIkPass&) = delete;

		// The pass over `scene` (a runtime scene) for `step`, as the file comment describes, with the probes on `physics` (null:
		// every probe misses). The finding of each entity not reported before is appended to `findings` (the AnimationSystem
		// raises it), at most once per entity and for at most MaxAnimationSystemDiagnostics entities.
		void Run(Scene& scene, const PhysicsSystem* physics, const SimStep& step, const AnimatorIkPoses& poses,
			std::vector<AnimationSceneIssue>& findings);

		// Releases the joint cache and the Skeletons it holds: the AnimationSystem's step without Animators, where Run does not
		// run (an AnimatorIk requires an Animator).
		void ReleaseJoints();
	private:
		// One Skeleton's joint indices by name, kept while a pass uses it (the reference keeps its address unique).
		struct SkeletonJoints
		{
			AssetRef<SkeletonData> Skeleton{};
			std::map<std::string, uint32_t, std::less<>> Joints{}; // names found; a missing name is looked up each time
			bool Used = false;
		};

		[[nodiscard]] std::optional<uint32_t> FindJoint(const AssetRef<SkeletonData>& skeleton, std::string_view name);
	private:
		std::vector<SkeletonJoints> m_Skeletons{};
		std::set<UUID> m_Reported{};
		std::set<UUID> m_NonFiniteLogged{};
		// M43: the pass's AnimatorIks in canonical order (Scene::CollectCanonical), kept to reuse its capacity.
		std::vector<entt::entity> m_Holders{};
	};

}
