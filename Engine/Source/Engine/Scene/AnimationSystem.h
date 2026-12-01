#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/Time.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/AnimationValidation.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Skeletal and morph animation in a scene (M23, C23.3, C-SKEL, C-MORPH, C-ANIM-BLEND; Docs/Decisions/0034-m23-contract.md
// decisions 29 and 30): the AnimationSystem phase of the fixed step (PlaySessionPhase::AnimationSystem, after NativeStep, and
// after M21's SpriteAnimation on the merged tree, before PreStepTransformUpdate; ADR 0028's phase-2 execution order), in Play
// and Simulate alike. It runs after the tick's gameplay code (scripts, tasks, native systems), which starts clips and sets
// weights, so a clip started in OnFixedUpdate is sampled at that tick; one started in a contact callback or OnDestroy (later
// in the tick) advances from the next tick. Root motion it applies reaches physics through PreStepTransformUpdate, as script
// and native writes do.
//
// The step has four passes, as PhysicsSystem's PostStep steps before it dispatches (decision 29; M41's attaching pass,
// Docs/Decisions/0058-m41-bone-attachments.md decision 3, between the two of M23; M57's solving pass,
// Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3D, before it, a reviewed change to C23.3's comment):
//   Stepping, for every entity with an Animator in canonical order (the order taken once at the phase's start), skipping an
//   entity that is pending destruction (PendingDestroyTag, destroyed earlier in the tick) or effectively disabled, whose pose
//   component stays unchanged:
//     1. With Playing, each layer whose clip loads advances its Time (AdvanceAnimationTime by step.FixedDelta * Speed, Loop),
//        written back to the Animator through the scene, so the change tracker and the state hash see it, and the events the
//        advance passes are collected (CollectAnimationEvents), at most MaxAnimationEventsPerStep for the Animator in (layer,
//        firing) order: the rest are dropped, and an Animator's first drop logs one warning for the system's lifetime. A
//        layer whose clip is null or fails to load keeps its Time.
//     2. When the Skeleton loads (through the session's AssetManager), the pose: the rest pose, its morph lists seeded with
//        the SkinnedMesh weights of each Target a loaded layer's clip keys (BlendAnimationPose's base), then each layer in
//        order whose clip loads and whose Weight is above 0, sampled at its Time and blended by its Weight
//        (Animation/AnimationPose.h); with RootMotion Apply or Extract, each such layer's root motion is computed over its
//        step and held out of its pose (Animation/RootMotion.h), and the layers' deltas are blended in order by
//        BlendRootMotion, which blends only the root paths (the root-motion joint's translation and rotation) the layer's
//        clip keys, as poses blend only keyed paths: a layer whose clip keys neither contributes nothing. M57
//        (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3A): an Additive layer is sampled at its Time and at
//        0, both over the rest pose, and adds the difference by its Weight (AddAnimationPose) in its place in the order;
//        under Apply or Extract both samples are held, so it adds no planar root motion to the pose and nothing to the
//        blended delta, and under None its root moves like any joint. The pose's joint model and skin matrices, morph
//        weights and root motion are written to the entity's AnimationPoseComponent (added when missing), with the tick. A
//        skeleton that is null or fails to load removes the component, and nothing below is drawn deformed. So does a pose
//        that holds a value that is not finite (M23's milestone review: a clip or skeleton the validators accept may hold
//        values near the float limit, whose sampling and composition overflow), which also
//        skips step 3, so its Transform keeps its value; the Animator's first such step logs one warning naming its entity,
//        never again for that entity.
//     3. With RootMotion Apply, the entity's Transform moves by the blended delta: Translation += Rotation * (Scale * delta
//        translation), Rotation = Rotation * delta rotation (normalized), through the scene, only when both results are
//        finite: otherwise the Transform keeps its value (a looping clip whose root moves far each cycle cannot carry it past
//        the float range), with step 2's one warning.
//   Then each effectively enabled SkinnedMesh's finding (AnimationValidation.h's checks) is raised once per entity and code
//   (GetDiagnostics), logged as a warning. The stepping keeps the blended local pose of each Animator whose entity holds an
//   AnimatorIk, for the solving pass.
//   Solving (M57), after every Animator was stepped and posed and the SkinnedMesh findings: every AnimatorIk in canonical
//   order solves its limbs, pelvis and look-at over its Animator's local pose, probing the ground through the specification's
//   physics, and rewrites the pose component; its state fields are written through the scene, and its ANIMATION_IK_INVALID
//   finding is raised once per entity like the others (Scene/AnimatorIk.h's AnimatorIkPass).
//   Attaching (M41), after every Animator was stepped, posed and solved: every BoneAttachment in canonical order is placed on its
//   Animator's posed joint, its Transform written through the scene, and its ANIMATION_ATTACHMENT_INVALID finding raised
//   once per entity like the others (Scene/BoneAttachments.h's BoneAttachmentPass).
//   Dispatch, after every Animator was stepped and solved and every attachment placed: the collected events, in (canonical entity,
//   layer, firing) order, reach the listener (SetEventListener: the session's ScriptEngine in Play; none in Simulate) as
//   AnimationEventRecords. So every callback reads every Animator's new pose and every attachment at it, and what a callback
//   changes (a clip started, an Animator destroyed, disabled or created, a bone switched) takes effect from the next tick
//   whatever the entities' order. An event whose entity an earlier callback of the dispatch destroyed (pending destruction)
//   or disabled is dropped, as physics drops a callback whose Self is gone; the dispatch walks its own list, so a callback's
//   Scene.CreateEntity never invalidates it.
// An entity with neither an Animator nor a BoneAttachment is never touched: a scene without them adds no runtime component,
// writes nothing and hashes as before (decision 29's live guard; the attaching pass runs only while the scene holds a
// BoneAttachment, or the state of one it attached before).
//
// Threading: main thread only. Not copyable or movable. Frozen by the M23 contract C23.3; stream B implements it.

namespace Engine {

	class AssetManager;
	class ConstEntity;
	class Entity;
	class PhysicsSystem;
	class Scene;

	// The most findings a system keeps (GetDiagnostics), since a script can write a new clip every tick: past it a finding is
	// neither kept nor logged, and one warning says so.
	inline constexpr size_t MaxAnimationSystemDiagnostics = 1024;
	// The most events one Animator delivers in one step (the file comment's step 1), so a clip of many events looping many
	// times a step (an imported file controls both) cannot flood the listener: the events past it are dropped, and the
	// Animator's first drop logs one Warn line naming its entity's id (UUID::ToString), never again for that entity
	// (decisions 26 and 29).
	inline constexpr uint32_t MaxAnimationEventsPerStep = 256;

	// One animation event of a fixed step (CollectAnimationEvents' order within a layer).
	struct AnimationEventRecord
	{
		UUID Entity{};      // the Animator's entity
		uint32_t Layer = 0; // the layer's index in Layers
		AssetHandle Clip{}; // the layer's clip
		std::string Name{}; // AnimationEvent::Name
		float Time = 0.0f;  // AnimationEvent::Time, seconds into the clip
		uint64_t Tick = 0;  // the fixed step

		bool operator==(const AnimationEventRecord&) const = default;
	};

	// The receiver of a step's animation events: the play session's ScriptEngine, which calls OnAnimationEvent on every slot of
	// the event's entity in slot order (ADR 0031 decision 17), as it dispatches physics callbacks.
	class IAnimationEventListener
	{
	public:
		virtual ~IAnimationEventListener() = default;

		virtual void OnAnimationEvent(const AnimationEventRecord& event) = 0;
	};

	// The receiver of the events is not part of the specification: the play session creates the system before its
	// ScriptEngine and replaces that engine at a scene transition, so it sets the receiver with SetEventListener.
	struct AnimationSystemSpecification
	{
		// Required, outliving the system (documented back-reference): the play session's runtime scene.
		Scene* RuntimeScene = nullptr;
		// The play session's asset manager, outliving the system (documented back-reference), or null for a session without
		// one (PlaySessionSpecification::Assets): then no skeleton or clip loads, so no layer advances and no Animator is
		// posed, while the phase still runs (PlaySession::GetAnimation is never null).
		AssetManager* Assets = nullptr;
		// M57 (decision 3G): the physics the solving pass's ground probes query (PhysicsSystem::RaycastAll), outliving the system
		// (documented back-reference): the play session's, of the same scene, created before it (at the start and at a scene
		// transition). Null: every probe misses.
		const PhysicsSystem* Physics = nullptr;
	};

	class AnimationSystem
	{
	public:
		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class AnimationSystem;
		};

		// Use Create.
		explicit AnimationSystem(ConstructionKey key);
		~AnimationSystem();

		AnimationSystem(const AnimationSystem&) = delete;
		AnimationSystem& operator=(const AnimationSystem&) = delete;

		// Errors: InvalidArgument for a missing scene.
		[[nodiscard]] static Result<Scope<AnimationSystem>> Create(const AnimationSystemSpecification& specification);

		// The AnimationSystem phase (see the file comment) for `step` (its Tick and FixedDelta).
		void Step(const SimStep& step);
		// The listener the dispatch delivers to; null (the default) delivers to nobody, and the events are collected and
		// dropped (Simulate). Not owned; it must outlive the system or be replaced first. The play session sets its
		// ScriptEngine whenever it creates one (at its start, Scene.Load and Scene.Reload: PrepareScripts, beside
		// PhysicsSystem::SetEventListener) and clears it before that engine is destroyed (the transition and ~PlaySession,
		// before Scripts.reset()), so the system never delivers to a destroyed engine (decision 29). Never called from the
		// dispatch.
		void SetEventListener(IAnimationEventListener* listener);
		// The findings raised so far, in the order raised: FindAnimationSceneIssues' codes, raised once per entity and code at
		// run time, M41's ANIMATION_ATTACHMENT_INVALID (FindBoneAttachmentIssues' code, Scene/BoneAttachments.h) and M57's
		// ANIMATION_IK_INVALID (FindAnimatorIkIssues' code, Scene/AnimatorIk.h), each raised once per entity whatever its
		// cause.
		[[nodiscard]] std::span<const AnimationSceneIssue> GetDiagnostics() const;
	private:
		// The back-references, the diagnostics raised and the step's scratch poses (Scene/AnimationSystem.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

	// Writes the pose of the Animator on `animator` (valid, holding an Animator) into its AnimationPoseComponent (step 2 of
	// the file comment, Tick 0, no root motion and no events), each layer sampled at its Time advanced by `previewTime`
	// seconds (finite, in [0, MaxAnimatorTime], the range of a layer's own Time) times its Speed, wrapped or held at its
	// clip's end as AdvanceAnimationTime does (0: the layers' times): the editor's preview of an edit scene
	// (EditorCore/Animation/AnimationPreview.h). Writes nothing to the Animator, whatever Playing says. Errors: NotFound when
	// the Skeleton is null or fails to load (the component is removed), naming the asset; InvalidArgument for a
	// `previewTime` that is not finite or outside [0, MaxAnimatorTime]; Validation when the pose holds a value that is not
	// finite (the component is removed, as the phase removes it: step 2 of the file comment).
	[[nodiscard]] Status PoseAnimator(Entity animator, AssetManager& assets, float previewTime = 0.0f);

	// The Animator that poses `entity`'s SkinnedMesh: `entity` itself or its nearest ancestor holding an Animator; an invalid
	// handle when there is none. Pure.
	[[nodiscard]] ConstEntity FindDrivingAnimator(ConstEntity entity);

	// The world transform of the joint named `joint` (FindSkeletonJoint) of `animator`'s last pose: the Animator entity's
	// world matrix (WorldTransformComponent, as the last transform update left it) times the joint's model transform;
	// nullopt when the entity holds no AnimationPoseComponent or its skeleton has no such joint. What Animator:GetJointTransform
	// reads in scripts: the pose of the last AnimationSystem phase, deterministic since the phase runs in the fixed step.
	// Pure.
	[[nodiscard]] std::optional<glm::mat4> FindAnimatorJointWorldTransform(ConstEntity animator, std::string_view joint);

}
