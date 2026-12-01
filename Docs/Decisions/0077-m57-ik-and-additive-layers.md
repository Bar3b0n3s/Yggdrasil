# 0077 — M57 IK and additive layers

- **Status:** accepted. M57's plan and milestone record, in phase 10 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M57's builder amends this record on `milestone/m57` as each wave lands, in "The W57.1 record" to "The W57.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-11-30.
- **Decided by:**
  - the product owner: the program, M57's design default and its gate (ADR 0060 decisions 2, 4 and 7), the phase's three re-hashes in one phase (the owner's answer 3) and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's open choices (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `8338a426`, engine 0.10.0, with phase 10's setup (`Docs/Decisions/0073-phase-10-setup-follow-ups.md`) to land before the fork. Every value this record calls today's was read at `8338a426`. The setup touches none of M57's files but `Scripts/Perf.py` and `Scripts/Lib/perf.py` (its item 3), whose lines move; the builder re-reads its regions on the fork base. `Docs/Backlog.md`'s lines are cited at phase 10's documents commit (`4ad300c1`), after its §1 rows, so four lines past those at `8338a426` from its line 55 on.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17;
  - ADR 0060 decisions 2, 4, 6, 7, 8 and 9, the owner's answers 3 and 8;
  - ADR 0034 decisions 22 and 26 to 31 (M23's animation, the frozen C23.3); ADR 0058 (M41's attaching pass, decision R); ADR 0069's W50.1 record (read-only stored fields);
  - Architecture §1.2, §5.3, §5.7, §9.5, §9.6, §11.5, §13.7 and §15.5.
- **Brief:** Skerries' S12 (`Projects/Skerries/Design/EngineTasks/S12-AnimationIk.md`).
- **Research:** `bin/Reviews/P8/research/life.md`, its S12 section (`:255-505`) and "Across the group", re-verified at `8338a426`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** Two-bone IK (legs, arms) to a target with a pole, a ground helper (a ray per foot, the pelvis lowered to the lower foot) and weights scripts animate; a look-at for a head and eyes within limits; additive layers that add a clip's difference from a reference pose; evaluated after the animation pose and before skinning, deterministic. Its checks: the cartographer's soles on a 30° dune within 2 cm, hands on the buggy's wheel through an autopilot lap within 2 cm, a goat's head following the player, every replay still verifying.
- **What the engine has today** (each fact checked at `8338a426`):
  - **The Animation module** is layer 3 over Core and Asset, ECS-agnostic and on the simulation path, so DetMath, `sqrt` and IEEE arithmetic only (`Scripts/ModuleRules.json:341-347`; `Animation/AnimationSampling.h:17-21`). DetMath has `Sin`, `Cos`, `SinCos`, `ASin`, `ACos` and `ATan2` (`Core/DetMath.h:42-61`).
  - **The pose functions** are M23's frozen C23.3 (`Animation/AnimationPose.h:15-24`): `MakeRestPose`, `SampleAnimationClip`, `BlendAnimationPose` (an override of the keyed paths, nlerp on the shorter arc, `:63-73`), `ComputeJointModelTransforms`, `ComputeSkinMatrices`, `ComputeAnimationPoseDigest` (`:53-88`). No function adds a pose or poses a joint to a goal.
  - **The AnimationSystem phase** (4c, `Session/PlaySession.cpp:2166-2170`, not under the world pause, `:2159`) has three passes (`Scene/AnimationSystem.h:27-68`): stepping (`AnimationSystem.cpp:206-294`: the layers advance, `ComputeAnimatorPose` blends the local pose, `:72-116`, the model and skin matrices are written, `:277`, then root motion Apply moves the Transform, `:278-293`), the SkinnedMesh findings, M41's attaching pass (`:396-404`), then the event dispatch (`:406-416`). The blended local pose is not kept: `AnimationPoseComponent` holds model matrices only (`Scene/Components/AnimationPoseComponent.h:28-36`), runtime-only, never hashed.
  - **The Animator** (`Scene/Components/AnimatorComponent.h:30-53`): at most 8 `AnimatorLayer {Clip, Time, Speed, Weight, Loop}`, `Playing`, `RootMotion`; registered at `Registration/AnimationRegistration.cpp:90-110`. Root motion is held out of a layer's sample by `HoldRootMotion` and blended by `BlendRootMotion` (`Animation/RootMotion.h:51-67`).
  - **The script API** (`Scripting/Bindings/Animation.cpp:220-250`; `Resources/Scripting/Engine.d.luau:380-399`): `Play`, `SetWeight`, `GetJointTransform` (the cached world matrix times the last pose's joint, `AnimationSystem.cpp:469-479`), `GetRootMotion`. `Play` and `SetWeight` write the whole `Layers` array through `MakeLayerValue`, which names the struct's five fields (`Animation.cpp:69-83`). No call lists joint names (`Docs/Backlog.md:122`, M41's §2 row, "scheduled: M57").
  - **Physics queries** are sorted and deterministic, see sensors, and resolve a character's inner capsule to the character's entity (`Scene/PhysicsSystem.h:689-705`; `Scene/PhysicsSystemQueries.cpp:18-22`). A character's origin is its capsule's base (`Docs/Architecture.md:1497`), and characters update in PhysicsPreStep, after 4c.
  - **The session creates the AnimationSystem** after physics at the start (`PlaySession.cpp:1982`, `:1998`) but before the new scene's physics at a transition (`:1204`, `:1214`), though `PlaySession.h:666-667` says "after the physics systems".
  - **Tools M57 builds on:** `TransformSystem::ComputeWorldMatrix` walks the parent chain now (`Scene/TransformSystem.h:59-60`); M41's chain placement through local matrices (`Scene/BoneAttachments.h:37-40`) and its pass class with a joint cache (`:101-127`); M50's read-only stored fields (`Reflection/FieldInfo.h:46`; `Registration/CoreRegistration.cpp:707-709`); a struct-typed field (`UiLayout.Padding`, `Scene/Components/UiLayoutComponent.h:44-52`); nested EntityRefs remapped by prefabs and placement (`Scene/Private/EntityRefRemapper.h:33`); a physics layer list whose empty value means every layer (`NavigationComponent::Layers`, `Scene/Components/NavigationComponent.h:30-39`).
  - **The importer writes the Animator into a rigged model's cooked prefab with every field** (`AssetPipeline/Importers/GltfImporter.cpp:3566-3577`, `:3632`, `:3655-3657`), at `GltfImporter::Version` 5 (`GltfImporter.h:243`). A change that alters cooked bytes at an unchanged payload version bumps the importer's version (`Asset/CookedFormat.h:24-28`).
  - **Rigs.** FeatureTest's `Skinned.gltf` is a two-joint chain and `SkinnedRigs.gltf` holds `Hips` → `Spine` and a `Tail` (`Tests/Data/Generate/MakeGltfFixtures.py:58-63`): no thigh, shin and foot. The validation fixtures' `Rig.gltf` has `Root` → `Mid` → `Tip` (`MakeValidationFixtures.py:977-982`).
  - **Animators in tracked data.** FeatureTest's `Animation.scene`, `BoneAttachments.scene`, `WorldPause.scene` and `GoldenSkinnedPose/SkinnedPose.scene`; their replays `Animation.replay`, `BoneAttachments.replay` and `WorldPause.replay`. No demo (RollingBall, Tetris, `Tests/Projects`) holds an Animator or a glTF. The validation fixtures' Animators hold no layer (`MakeValidationFixtures.py:992`, `:1086`).
- **Corrections to the brief** (each goes to the Skerries session through the product owner at the phase's end; the first five are ADR 0060 decision 9's):
  1. **Animation is fixed-step only.** There is no rendered-pose evaluation to fall back on: IK runs in the fixed step and is deterministic everywhere. Between ticks the solved pose draws by the skin's rule, as every pose does (`Docs/Backlog.md:325`).
  2. **The foot check measures the sole:** the foot joint at `FootHeight` above the ground along its normal, not the ankle on the ground.
  3. **Hands on the wheel stay exact only when the driver is in the vehicle's hierarchy** (M55's seating, decision 3K); a driver following the seat by script lags one tick of the vehicle's motion.
  4. **An additive layer's reference pose is its clip's first frame.**
  5. **The look-at carries the head's forward and up axes as fields;** rigs differ.
  6. **Ground placement needs the rig's soles at the character's origin** (the capsule's base): the plane the feet are measured from. Joint names come from `Animator:GetJointNames()`.
  7. **"Weights scripts animate"** are the component's fields, hashed: scripts write them each tick or through the three helpers.
  8. **Every glTF of the game re-imports once** (GltfImporter 6, decision 3J), with the phase's re-hashes.

## Decisions

### 1. Scope

S12, as one milestone M57 in phase 10 (ADR 0060 decision 2, "any"). It delivers:
- `Additive` Animator layers over their clip's first frame;
- an `AnimatorIk` component: up to four two-bone limbs (targets, poles, weights, ground placement with the pelvis), a look-at for a head, a neck and two eyes, solved in the AnimationSystem phase before M41's attaching pass, in Play and Simulate;
- `Animator:GetJointNames()` and three `AnimatorIk` helpers; `ANIMATION_IK_INVALID`; two perf metrics; FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing):
- chains of more than two bones (spines, tails, a heron's neck), full-body IK and joint limits beyond the look-at's;
- foot locking (a stance foot pinned in world space across ticks) and shape-cast probes;
- a post-physics IK pass, which would remove the moving character's lag (decision 4, question 3);
- IK in edit scenes and in `animation.preview`, and an IK overlay in the scene view;
- additive reference poses other than the first frame, and clips imported as deltas;
- IK in native modules (`NativeApiVersion` stays 1) and in 2D;
- kept from M41's row (`Docs/Backlog.md:122`): a bone picker and a rendered-pose joint read; its joint-name list closes.

**Accepted at landing** (§6):
- a moving character's feet lag one tick: solved where it stood at 4c, then moved in PhysicsPreStep (about 2.5 cm horizontally and 1.4 cm on 30° at 1.5 m/s and 60 Hz; none standing);
- hands on a moving vehicle are exact only when the driver is in its hierarchy;
- probes read colliders as the last physics step left them; a target that is an attached entity, or below one, is read where the last attaching pass placed it;
- between ticks a target that moves relative to the Animator (a turning wheel's grip) draws up to one tick of that motion apart from the hand (about 9 mm for a grip 0.18 m out on a wheel turning 180°/s at 60 Hz), as M41's `:402` row has it for attachments;
- beyond its limits a look-at holds at the limit; an additive layer's reference is its clip's first frame.

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 10 | M57 | IK and additive layers | S12 | "any" (ADR 0060 decision 2): **third** in phase 10's fixed train order (M55, M56, M57, M58, M54; ADR 0060's phase 10 ledger); the later of M55 and M57, it adds the seated driver's lap and the recipe's `Ground.Weight` step at its merge (decision 3K), and rebases its `ConsumeRequests` hunk over M56's | phase 10's batch `CI.py --require-clang-cl` | ~6.5–7 (W57.1 ~2.5, W57.2 ~2.5, W57.3 ~1.5–2), +0.25 at its merge for the seated lap (decision 3K) |

One builder, on `milestone/m57` in `D:/Engine/.claude/worktrees/m57`, works the waves in order. No contract (ADR 0060 decision 7 gives one only to M47).
- **W57.1, the pose (CPU; Animation, Scene, Scripting, AssetPipeline):** `Animation/AnimationIk.{h,cpp}` with the solvers and their unit cases and digest; `AddAnimationPose`; `AnimatorLayer.Additive` in `ComputeAnimatorPose`, its registration, `MakeLayerValue` and root-motion rule; GltfImporter 6; `IkRig.gltf` in `MakeGltfFixtures.py`.
- **W57.2, the component and the pass (CPU; Scene, Session, Scripting, EditorCore):** `AnimatorIk` with its structs and read-only state; `Scene/AnimatorIk.{h,cpp}` (the solving pass, ground probes, targets, the look-at); the physics in the specification and the transition's creation order; `ANIMATION_IK_INVALID` with its fixture; `GetJointNames` and the helpers; the attachment and dispatch ordering cases.
- **W57.3, coverage and documents:** FeatureTest's scaffolds, suite and replay, the three re-recorded replays; `test_animation.py`; Perf.py's part; Architecture, the Roadmap, the Backlog, the skills, the generated references.

### 3. Design defaults: M57 IK and additive layers

**What M57 adds:** a component with three registry structs and two read-only stored fields; a field of `AnimatorLayer`; a validation code; four script methods; a specification member; GltfImporter 6; two perf metrics; two FeatureTest scaffolds; a generated rig.
**What it does not add:** a namespace, a callback, an `IScriptHost` member, an automation method or MCP tool, a settings section, an `AssetType`, a `PlaySessionPhase`, a state-hash block, a stats field, a render pass, pipeline or shader, a snapshot member, a golden, a fuzz target, a module or a vendored library.

**A. Additive layers.**
- `AnimatorLayer::Additive` (Bool, false) after `Loop` (`AnimatorComponent.h:30-37`; `AnimationRegistration.cpp:90-98`). The Animator stays version 1: an added field with its default needs no migration (the add-component skill).
- `ComputeAnimatorPose` (`AnimationSystem.cpp:93-109`) samples an additive layer at its Time and at 0, both over the rest pose, and applies `AddAnimationPose(result, layer, reference, weight)` (appended to `AnimationPose.h` after `BlendAnimationPose`, a reviewed change to C23.3) in layer order. For each path the layer keys: translation += w(t − t₀); rotation = r · nlerp(identity, q₀⁻¹q, w) on the shorter arc; scale ×= mix(1, s / s₀, w), a path whose s₀ has a component below `MinTransformScaleMagnitude` left as it is; morph weights += w(m − m₀). The path becomes keyed. Weight 0, or a sample at the first frame, changes nothing.
- **Root motion.** Under Apply or Extract an additive layer's sample and reference are both held (`HoldRootMotion`), so its root's planar motion is zero, and it adds nothing to `BlendRootMotion`; under None its root moves like any joint.
- `PoseAnimator` (`animation.preview`) poses additive layers as the phase does (`AnimationSystem.cpp:429-459`).
- `MakeLayerValue` gains `Additive`, so `Play` and `SetWeight` keep it; `Play`'s appended layer is not additive. No `SetAdditive`: the `Layers` property writes it. `Weight`'s and `SetWeight`'s descriptions name the additive meaning.

**B. The solvers** (`Animation/AnimationIk.{h,cpp}`, new; pure, ECS-agnostic, over `SkeletonData` and an `AnimationPose`, in the Animator entity's space):
- `SolveTwoBoneIk`: the bone lengths from the pose; the reach clamped to [|l1 − l2|(1 + 1e-4), (l1 + l2)(1 − 1e-4)], so a straight limb never flips; the middle joint's goal from the triangle's projection (arithmetic and `sqrt`, no trigonometry) in the plane of the root, the goal and the pole; the root and middle bones each turned by the shortest rotation between two unit vectors (arithmetic and `sqrt`); joints between them keep their local transforms (a twist joint); the tip's model rotation toward the goal's by `RotationWeight`; the result blended from the animated local rotations by `Weight` on the shorter arc (BlendAnimationPose's nlerp). Weight 0 skips the solve, so the pose stays bit for bit. A zero-length bone or a goal on the root leaves the chain animated.
- `SolveLookAt`: yaw about the head's parent's up and pitch from `DetMath::ATan2` relative to the head's animated forward, each clamped to its limit, `NeckShare` of both to the neck and the rest to the head, rotations from `DetMath::SinCos` of half angles, blended by `Weight`; then each eye toward the point within `EyeMaxAngle` of the head's new forward. Every `ACos` and `ASin` argument clamped to [−1, 1].
- `TurnTowards(from, to, maxRadians)`, the look's smoothing: `DetMath::ACos` of the clamped dot, `SlerpQuaternion` by the allowed share.
- A committed `ComputeAnimationPoseDigest` over 600 solved steps, in the Debug and Release unit runs (ADR 0058 decision 5's form).

**C. `AnimatorIk`** (`Scene/Components/AnimatorIkComponent.h`), version 1, category Animation, after `BoneAttachment` (`BuiltinComponents.h:131`; `AnimationRegistration.cpp` after `:122-138`); default flags; `Requires<AnimatorComponent>`; every run mode. Joint names follow M41's rule (at most `MaxSkeletonJointNameBytes` of UTF-8, `Asset/SkeletonData.h:48`, matched as `FindSkeletonJoint` matches, `:91`).
- **`Limbs`:** at most `MaxAnimatorIkLimbs` (4) `AnimatorIkLimb`, a type rule:
  - `Root`, `Mid`, `Tip` (strings): the chain (thigh, shin, foot; upper arm, forearm, hand);
  - `Target` (EntityRef, null); `Position` (Vec3, m, 0) and `Rotation` (Quat, identity): the tip's goal in the Target's space, or in world space without one;
  - `Pole` (Vec3, 0): the direction the middle joint bends toward, in the Animator entity's space; zero keeps the animated pose's bend plane (the Animator entity's +Z for a straight chain);
  - `Weight` ([0, 1], 1); `RotationWeight` ([0, 1], 0);
  - `Ground` (Bool, false): the goal comes from the ground under the animated tip (E), and `Target`, `Position` and `Rotation` are not read.
- **`LookAt`** (`AnimatorIkLookAt`): `Head` (empty: no look-at), `Neck`, `LeftEye`, `RightEye` (optional); `Target` (EntityRef) and `Position` (Vec3, m); `Forward` (0, 0, 1) and `Up` (0, 1, 0) in the head joint's own space, the eyes taking the same axes in theirs (non-zero and not parallel, a type rule); `MaxYaw` (deg, 70, [0, 180]), `MaxPitch` (deg, 40, [0, 90]), `EyeMaxAngle` (deg, 25, [0, 90]); `NeckShare` ([0, 1], 0.4); `TurnSpeed` (deg/s, 0: at once, [0, 3600]); `Weight` ([0, 1], 1).
- **`Ground`** (`AnimatorIkGround`): `Pelvis` (the joint lowered); `Layers` (physics layer names, empty: every layer); `ProbeAbove` (m, 0.5, [0, 10]) and `ProbeBelow` (m, 0.75, [0, 10]); `FootHeight` (m, 0.08, [0, 1]: the tip joint's height above the sole); `MaxPelvisDrop` (m, 0.4, [0, 2]); `PelvisSpeed` (m/s, 1.6, [0, 100], 0: at once); `AlignToSlope` ([0, 1], 1); `Weight` ([0, 1], 1).
- **Engine-written, read-only stored fields** (`FieldMeta::ReadOnly`, M50's rule: the inspector, the proxy and every JSON write path refuse a change; the loader and the engine's `Patch` write them), serialized and hashed: `PelvisOffset` (Float, m, 0, at most 0) and `LookDirection` (Vec3, 0 until the first solve; unit, in the Animator entity's space). They carry the easing between ticks, so replays stay exact with no hidden state.

**D. The solving pass** (`Scene/AnimatorIk.{h,cpp}`, new: `AnimatorIkPass`, owned by the AnimationSystem as `BoneAttachmentPass` is, with its joint cache per Skeleton and name and its reported entities):
- **Place.** A pass of `AnimationSystem::Step` (`AnimationSystem.cpp:361-417`) after the stepping pass and the SkinnedMesh findings (`:393-394`), before the attaching pass (`:396-404`). It runs while the scene holds an `AnimatorIk` (one view emptiness check); in Play and Simulate; not under the world pause; never in edit scenes or `PoseAnimator`. `AnimationSystem.h`'s file comment (`:27-68`) names four passes, a reviewed change to C23.3's frozen header, comment and specification only.
- **The local pose.** The stepping pass keeps the blended local pose of each Animator whose entity holds an `AnimatorIk` (the step's scratch, keyed by entity), since the pose component holds model matrices only.
- **Order.** The `AnimatorIk` entities in canonical order (`Scene::CollectCanonical`, counted in M43's `EntitiesVisited`), skipping one pending destruction or effectively disabled, or whose Animator has no pose this tick. Per entity:
  1. `W`, the Animator entity's world matrix by `ComputeWorldMatrix`, after this tick's gameplay writes and every Animator's root motion Apply;
  2. ground placement (E), when `Ground.Weight` is above 0 and a limb has `Ground`;
  3. the other limbs, in list order (F);
  4. the look-at (F), last;
  5. the model and skin matrices composed once and the pose component rewritten (runtime-only: no revision). A solved pose that is not finite is dropped for the tick and the stepped pose kept, with one warning per Animator (M23's rule);
  6. `PelvisOffset` and `LookDirection` patched through the scene only when they differ bit for bit (M41's rule).
- **So** the attaching pass, the dispatch's `OnAnimationEvent`, `GetJointTransform`, `Test.GetPoseDigest`, the skin and PhysicsPreStep read the solved pose.

**E. Ground placement.**
- **The plane:** the origin height of the nearest CharacterController's entity at or above the Animator's (the capsule's base), else the Animator entity's.
- **The probes,** per grounded limb in list order: one `PhysicsSystem::RaycastAll` along world −Y from the animated tip raised by `ProbeAbove`, over `ProbeAbove + ProbeBelow`, on `Ground.Layers`. The ground is the first hit that is neither the character's own (a body owned by that CharacterController's entity, the Animator's entity or an entity below it) nor a trigger (a collider entity whose colliders are all triggers), since queries see both.
- **The goal:** the hit point plus its normal × `FootHeight`, raised by the animated tip's lift above the plane when it has one, so a stance foot rests `FootHeight` above the slope along its normal and a swinging foot keeps its lift; its rotation the animated tip's, turned from world up onto the normal by `AlignToSlope`.
- **The pelvis:** the target drop is the smallest (goal height − animated tip height) over the hits, clamped to [−`MaxPelvisDrop`, 0]; `PelvisOffset` moves toward it by at most `PelvisSpeed` × FixedDelta; the `Pelvis` joint's local translation is lowered by it along world −Y in its parent's space; then each grounded limb is solved (B) by its `Weight` × `Ground.Weight`.
- **A miss** leaves that tip animated and out of the minimum; with no hit the pelvis eases back to 0. Without physics every probe misses.

**F. Targets and the look-at.**
- **A target's pose** (its world matrix × T(`Position`) × R(`Rotation`)) is taken into the Animator entity's space through the local chains below their nearest common ancestor when they share one, so a seated driver's goal on its wheel does not depend on where the vehicle is; through `ComputeWorldMatrix` of both otherwise; through inverse(`W`) for a world goal. A target pending destruction, disabled or missing skips its limb that tick.
- **Timing.** A target written in `OnFixedUpdate`, a task or a native step is reached in the same tick; one written later from the next.
- **The look-at.** The goal direction from the head (after the limbs) to the point, in the Animator entity's space; `LookDirection` turns toward it by at most `TurnSpeed` × FixedDelta (set to it at the first solve); the head, neck and eyes follow it as B says.

**G. Physics in the specification.** `AnimationSystemSpecification` (`AnimationSystem.h:113-121`) appends `const PhysicsSystem* Physics` (a documented back-reference; null: every probe misses). The session sets it in `Prepare` (`PlaySession.cpp:1998`, after `:1982`) and at a transition in `ConsumeRequests`, whose AnimationSystem is now created after the new scene's physics (`:1204` moved after `:1214`), as `PlaySession.h:666-667` says.

**H. Validation: `ANIMATION_IK_INVALID`** (Warning, not fixable).
- **Where.** `FindAnimatorIkIssues(scene, assets, physicsLayers)` and the array `AnimatorIkDiagnosticCodes` (1) in `Scene/AnimatorIk.h`; `CheckAnimation` appends its findings after `FindBoneAttachmentIssues` (`EditorCore/Project/ProjectValidator.cpp:1450-1471`, `:1459`), passing the project's physics layers; both tables after the phase's earlier landers' codes (`:280`, `:650`). The pass raises the same at run time once per entity (`RaiseIssue`'s code map, `AnimationSystem.cpp:310-315`).
- **Causes,** the first per entity: a joint name a loading Skeleton lacks, with up to three close names (`Reflection/FuzzySuggest.h`, M41's message form); a limb whose `Root`, `Mid` and `Tip` are not a chain of ancestors; a grounded limb with an empty `Ground.Pelvis`; a `Ground.Layers` name the project does not declare; a `LookAt` naming a neck or eyes without a `Head`.
- **Not this code:** a dangling `Target` (`ENTITY_DANGLING_REFERENCE`); five limbs or zero or parallel axes (type rules, refused on write).

**I. Scripts** (`Scripting/Bindings/Animation.cpp`, inside `RegisterAnimation`, `:220-250`: `RegisterBindings.cpp` unchanged):
- `Animator:GetJointNames() -> {string}`: the Skeleton's joint names in joint order (parents first, `SkeletonData.h:24-28`), the Skeleton loaded through the host's asset manager as `SkinnedMesh:SetMorphWeight` loads its mesh (`Animation.cpp:177-187`), so it answers before the first pose; `{}` for a null Skeleton; an error naming the asset when it does not load. Not mutating.
- `AnimatorIk:SetLimbTarget(limb: number, target: Entity | vector, rotation: Quat?)`: an Entity sets `Target` with `Position` 0; a vector clears `Target` and sets the world `Position`; `Rotation` the given one or identity; a grounded limb raises.
- `AnimatorIk:SetLimbWeight(limb: number, weight: number, rotationWeight: number?)`.
- `AnimatorIk:SetLookAt(target: Entity | vector | nil, weight: number?)`: nil sets `LookAt.Weight` 0.
- The three are mutating writes through `ScriptProxy::WriteField` (validated, recorded), 1-based, refusing a limb out of range; they spare a whole-array write each tick, as `SetWeight` spares `Layers`. The generated `AnimatorIk` proxy, `Entity.AnimatorIk` and the graph nodes follow.

**J. Automation, the editor and the importer.**
- **No method** (129, `Docs/Architecture.md:1998`; 87 MCP tools). The component goes through `entity.*`, `edit.batch`, `component.schema` and `prefab.*`; `entity.get {target: "play"}` reads the solved state; `entity.update` refuses a change to the two read-only fields.
- **The editor:** the generic inspector (joint names as text fields, the validator's suggestions; the structs folded), Add Component's Animation group. No overlay.
- **GltfImporter 6** (`GltfImporter.h:239-243`; accepted by the lead, ADR 0060 decision 6's M57 row amended in phase 10's documents commit): a rigged model's cooked prefab writes its Animator's layers with every field, so `Additive` changes its bytes at an unchanged payload version, which `Asset/CookedFormat.h:24-28` gives to the importer's version (without it, a cache from before M57 keeps the old bytes beside a fresh clone's). FeatureTest's 21 glTF `.meta`s are rewritten by `Scaffold.py` (M49's precedent); the validation fixtures' metas already name version 1; no demo holds a glTF. `GltfImporterTests.cpp:1641`'s check moves to 6. `SceneImporter` and `PrefabImporter` stay at version 1 (the lead's decision on phase 10's cross-check finding 12): as for every field added since M23, a cached scene or prefab artifact written before `Additive` loads, through the field's default, to the same scene, and no tracked `.prefab` holds an Animator; only GltfImporter's cooked prefab bytes change from an unchanged source.

**K. Meeting M55 (riding and seating), and M54.** Same-phase milestones are independent (ADR 0060 "Context"); they meet in the game and at the later one's merge.
- **What M57 proves alone.** FeatureTest parents its driver rig under a moving Kinematic cart with `Entity:SetParent`, no M55 code: the hands stay on the wheel's grips at every tick.
- **M55's seating recipe gives that hierarchy** (remove the CharacterController, parent to the seat, re-add at a checked exit spot; ADR 0060 decision 4). The goal's chain below the vehicle (F) cancels the vehicle's pose; physics then moves the vehicle and the driver rigidly, so the hands hold through the step. The game steers its wheel prop in `OnFixedUpdate`, beside `WheeledVehicle.Steering` (`WheeledVehicleComponent.h:81`), so 4c reads the grips where the tick put them.
- **Seated, the driver has no CharacterController:** the plane falls back to the Animator's origin and the probes would find the vehicle's floor, so the recipe sets `Ground.Weight` 0 when seating and back after the exit.
- **A standing rider on a deck (`RideGround`):** the probes read the deck as the last step left it, and M55 carries the character by the deck's pose change over the step, in PhysicsPostStep's write-back (M55's plan, ADR 0075 decision 3), so feet solved at 4c ride the step with the deck, as a seated driver's hands do. A walking rider keeps the moving character's one-tick lag; M57 adds no residual of its own.
- **M57, the later lander of M55 and M57** in phase 10's train order (about 0.25 session, an adaptation commit at its merge, reviewed in the merge review), adds on its merged tree a case to its `AnimationIk.jsonl` suite: "a driver seated by M55's recipe holds its hands within 2 cm of the grips through a lap, and stands on grounded feet after its exit" (the seat by M55's recipe, the exit through M55's `Physics.OverlapCapsule`); and the `Ground.Weight` step (0 while seated, restored at the exit) in luau-gameplay `characters-and-input.md`'s seating recipe, a `DocExamples` fence (ADR 0075 decision 3F). Were the order swapped, the step and the lap would be M55's at its merge: the rule is the later lander's (the ledger).
- **M54:** probes hit terrains like any collider; a hole lets a probe through, a miss.
- **No shared function:** M55 owns `PhysicsSystemCharacters.cpp` for the phase (the phase 8 ledger, `0060:615`); M57 reads the CharacterController component and the hierarchy only.

**L. Perf** (`Scripts/Perf.py`, `Scripts/Lib/perf.py`, warning-only): a new capture part `animation`, appended to `CAPTURE_PARTS` (`Perf.py:191`) in the train order. Both metrics are CPU tick times, so ADR 0073 item 3's fixed GPU state does not bear on them; they go through the setup's `cpu_metric` (`look_metric`'s new name) and follow its output form (the capture's format 2). The builder re-reads the setup's `Scripts/Perf.py` and `Scripts/Lib/perf.py` on the fork base (UNVERIFIED until `p10s-perf` lands); `animation` follows M56's `audio` in `CAPTURE_PARTS`.
- `animation/IkCharacters100/tickMs`, budget 2.0 ms (UNVERIFIED until measured): generated in Perf.py's copy, 100 instances of FeatureTest's `IkRig` walking in place on a 30° static slope, each with two grounded legs and a look-at following a moving target; lockstep `play.step` with render None after a warm-up (`water/Buoyancy64/tickMs`'s form).
- `animation/Characters100/tickMs` (no budget): the same scene without `AnimatorIk`; the difference is printed with the pass's profiler zone (`AnimatorIkPass::Run`).

**M. FeatureTest and Python** (IdSeeds 5401 and 5402 in M57's block 5400-5499, phase 10's ledger's blocks by milestone number; the scaffolds listed after M56's, third in the train order; every gate in each mode).
- **The rig.** `IkRig.gltf` from `MakeGltfFixtures.py` (a maker after `make_lod_mismatch`, `:1254`, and its docstring row): 18 joints (`Pelvis`, the root-motion joint; `Spine`, `Neck`, `Head`, `EyeL`, `EyeR`; `UpperArm`, `Forearm`, `Hand`, `Thigh`, `Shin`, `Foot`, each `L` and `R`), boxes skinned rigidly, the soles at its origin, clips `Stand`, `Walk` (in place, the swing foot lifted) and `Lean` (the spine rolled from a rest first frame); copied byte for byte to `Scaffold/Sources/Gltf/` as `SkinnedRigs.gltf` is.
- **`AnimationIk.jsonl`** (5401) makes `AnimationIk.scene`: the Dune, a 30° static box; the Stander, a CharacterController with an `IkRig` instance whose grounded legs and Pelvis stand on it, and the Walker crossing it on input; the Cart, a Kinematic body on a loop with a Wheel turned by input, `GripL` and `GripR` on its rim, and the Driver under it with its arms on the grips (non-default `Position`, `Rotation`, `Pole`, `RotationWeight`), an additive `Lean` layer weighted by the turn and a `Lamp` BoneAttachment on `HandR`; the Goat, an `IkRig` look-at (neck, eyes, axes, limits, `NeckShare`, `TurnSpeed`) watching the Visitor, with a `Bell` on its `Head`. Every `AnimatorIk` field is non-default somewhere.
- **The `AnimationIk` suite** (Editor, Release, Dist; case isolation): each sole within 2 cm of the dune along its normal (`GetJointTransform`, `Physics.Raycast`) and `PelvisOffset` below 0; each hand within 2 cm of its grip (1 mm expected) through 120 ticks of the lap; the Goat's head within 1° of the Visitor inside its limits and at its limit beyond; the Driver's spine at the base pose's rotation times the Lean's delta, and at the base pose at weight 0; the helpers in force at the tick a task wrote them; `GetJointNames`; the world pause holding the pose and the state; the Lamp on the solved hand; and, added at M57's merge over M55 (K), the seated driver's lap in the buggy seated by M55's recipe.
- **`AnimationIkReplay.jsonl`** (5402) records `AnimationIk.replay` from `Record.AnimationIk` (Editor): planned input steers the cart, moves the Visitor and starts the walk. The solved pose reaches the hash through the Lamp, the Bell, `PelvisOffset` and `LookDirection`, so it fails without its input.
- **Re-recorded:** `Animation.replay`, `BoneAttachments.replay` and `WorldPause.replay` move hashes (`Additive` in their scenes' canonical form), each with its reason in the W57.3 record.
- **Gates:** 1 (every `AnimatorIk` field; `Animator/Layers/*/Additive`), 2 (the four methods and `Entity.AnimatorIk`), 4 (the fields, the two read-only ones read), 6 (the fixture), 7 (descriptions); 1b, 3, 5, 8 and 9 nothing.
- **Python.** `Tests/Automation/test_animation.py`'s `test_animator_ik_solves_in_play_and_reports_its_state`: imports `IkRig.gltf`, adds an `AnimatorIk` with `entity.create`, the edit scene unsolved, a lockstep play whose `entity.get {target: "play"}` reports `PelvisOffset` and `LookDirection`, a hand on its target (`script.eval`), `GetJointNames`, `entity.update` refusing `PelvisOffset`, and `project.validate` reporting `ANIMATION_IK_INVALID` for a misspelt joint.

**N. Documents.**
- **Architecture:** §5.3 (the Animator row's `Additive`; the `AnimatorIk` row after `BoneAttachment`, `:584-586`); §5.7 step 4c's solving pass (`:705`); §9.5 (the probes as a reader); §11.5 (the Animator row's `GetJointNames`, the `AnimatorIk` row, `:1715`); §13.7 (the code); §15.5 (`AnimationIk.scene`, beside `:2324`).
- **The Roadmap's M57 section; `Docs/Backlog.md`** (§1's M57 row `:57`; decision 1's rows; `:122`'s joint-name list closed).
- **Skills:** luau-gameplay `animation.md` (IK, additive layers, `GetJointNames`, a `DocExamples`-checked example) and its index line extended in place (`SKILL.md:14`), after M56's new index line: the file has about 0.9 KB of room under `docs.get`'s 49,152-byte offload (`DefaultOffloadThresholdBytes`, `Automation/Protocol/ResultOffload.h:35`), as "DocExamples: every skill document has the docs.get frontmatter and fits inline" measures the escaped JSON; M56's one short line comes first and M57's extension takes what is left; M57, the later of the two, runs the case at its merge and, if the two do not fit, moves the line's detail to `animation.md`; `characters-and-input.md`'s seating recipe takes the `Ground.Weight` step at M57's merge (K), after M55's recipe and before M54's footsteps; game-building `animation.md` (an `AnimatorIk` on a model instance's Animator, the soles' plane); game-debugging `validation-codes.md`.
- **Header comments** of `AnimationSystem.h`, `AnimationPose.h`, `AnimatorComponent.h`, `AnimationPoseComponent.h` (its readers) and `PlaySession.h` (4c, `:118`); the generated references.

### 4. The research's questions, decided

1. **Additive as a field** (question 6): yes, the owner's answer 8 and ADR 0060 decision 4.
2. **IK in edit scenes and the preview** (question 7): no, as M41; `GetJointNames` added. The preview poses additive layers.
3. **The animation phase, not a post-physics pass** (question 8): the lag is §6's. A later pass would leave the attachments, `GetJointTransform` and the dispatch a pre-IK pose.
4. **The reference pose:** the first frame (ADR 0060 decision 9).
5. **Departure: a pass of its own**, not inside each Animator's step before its pose is written: a target moved by another Animator's root motion this tick is read where it went, whatever the canonical order. The stepping pass keeps the local pose for it.
6. **Departure: `Pole` is a direction, zero by default**, keeping the animated bend plane, not a point: one default fits legs and arms and keeps a walk's own knees.
7. **Departure: the probes skip the character's own bodies and triggers** instead of relying on `Layers` and a validator warning: queries see both (`PhysicsSystemQueries.cpp:18-22`), so the default works.
8. **Departure: a swinging foot keeps its lift** over the slope; the research's goal (ground plus `FootHeight` for every grounded foot) would glue a walk's swing foot down.
9. **Targets:** `Position` and `Rotation` in the Target's space or world space (the research's `TargetOffset` and `TargetRotation`), through the common ancestor's chain (F).
10. **The state fields** are M50's read-only stored fields, so every write path refuses them.
11. **The code** lives in `CheckAnimation` beside M41's; a dangling target stays `ENTITY_DANGLING_REFERENCE`; unknown layers need the project's layers.
12. **No `Animator:SetAdditive`** (the research's optional one).
13. **The IK overlay** is out (§2).
14. **Look-at spread:** one `NeckShare`, not per-joint weight arrays; `PelvisSpeed` replaces the fixed 0.25 s easing.
15. **Perf:** the research's metric, plus a twin without IK that isolates the pass.
16. **Departure: GltfImporter 6.** The research found no asset format change; the cook rule needs the importer's version (3J).

### 5. Approvals

None. Nothing is downloaded or vendored; the rig comes from a committed generator.

### 6. Determinism, platforms and goldens

- **Determinism.** IEEE arithmetic, `sqrt` and DetMath; sorted queries; canonical order; the only state in component fields. The committed 600-step digests (B, and the scene case) hold in Debug and Release; `AnimationIk.replay` verifies at one hash in Debug, Release and Dist.
- **Hashes.** `AnimatorIk` is new (version 1) and moves nothing. `Additive` changes the canonical form of every Animator, so FeatureTest's three replays above move, re-recorded by `Scaffold.py` with their reason; no demo holds an Animator (ADR 0060 decision 6's row). GltfImporter 6 moves no hash: FeatureTest's glTF `.meta`s and its replays' start fingerprints are regenerated. `SceneImporter` and `PrefabImporter` stay at 1 (3J). ADR 0060 decision 6's M57 row is amended in phase 10's documents commit (GltfImporter 6; the three replays).
- **`project.upgrade`.** No demo needs one. World Tree and Skerries take the canonical form, the re-import of every glTF and their re-recordings after phase 10, with `RideGround` and Terrain 2 (ADR 0060 decision 6's games paragraph, amended in phase 10's documents commit).
- **Platforms.** Windows only is verified (ADR 0028 decision 10); no platform capability.
- **Goldens.** None added; the 66 on `nvidia-62x` stay byte-identical (`GoldenSkinnedPose`'s layer is not additive). No editor-UI capture opens Add Component.
- **Fuzz.** No reader (54 targets). Seeds: `Tests/Data/Scenes/AllComponents.scene` gains an Animator with an additive layer and an `AnimatorIk` ("SceneSerializer: 10,000 seeded mutations of a scene file never crash", `SceneSerializerTests.cpp:376`); "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (`ScriptBindingFuzzTests.cpp:317`) gains the four methods.

### 7. Process

As ADR 0060 decision 7:
- **One builder,** its own worktree, the waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Frozen headers.** `AnimationPose.h`, `AnimationSystem.h` and `AnimatorComponent.h` (M23's C23.3) change only as decision 3 names, as reviewed changes.
- **GPU discipline.** W57.1 and W57.2 are CPU only. W57.3 runs the feature suite, the filtered automation tests and Perf.py's part under the machine locks.
- **Checkpoint commits** run their targeted checks; the feature suite is red from W57.1 (gate 1's `Additive`) to W57.3's scaffold, as M43's was.
- **The landing.** Phase 10's one batch, in the train order the ledger fixes (M55, M56, M57, M58, M54), M57 third, with one merge review; the gate is `CI.py --require-clang-cl`. At its merge (an adaptation commit, reviewed in the merge review): its `ConsumeRequests` hunk rebased over M56's mix hand-over; the seated lap and the recipe's `Ground.Weight` step (K). It runs the animation unit cases (the two digests in Debug and Release), "PlaySession: the AnimationSystem probes the physics of the scene a transition loads", `GltfImporter:*`, `test_animation.py`, `DocExamples*`, `Scaffold.py` and `--check` (the 21 glTF `.meta`s at GltfImporter 6; `Animation`, `BoneAttachments`, `WorldPause` re-recorded) and the determinism suite. `EngineVersionString` 0.11.0 is M54's, the last lander's. The hardening runs once, at the program's last phase.

### 8. Reservation needs

Today's values at `8338a426` (phase 9's merged totals). "+" counts M57's own, on its branch. ADR 0060's "Phase 10 reservation ledger" is the rule: it gives the merged totals and places M57's entries third in the train order, after M55's and M56's and before M58's and M54's.

| Allocation | Today (`8338a426`) | M57 |
|---|---|---|
| ADR | 0073, phase 10's setup | 0077 |
| Components, categories | 80 in 20 (`BuiltinComponentsTests.cpp:54`, `:909-911`); Animation ends with `BoneAttachment` (`BuiltinComponents.h:131`) | +1, no category: `AnimatorIk` after `BoneAttachment` (mid-list), 81 on its branch, **85 after phase 10**; structs `AnimatorIkLimb`, `AnimatorIkLookAt`, `AnimatorIkGround`; no enum; `COMPONENT_ORDER` +`"AnimatorIk"` after `"BoneAttachment"` (`MakeValidationFixtures.py:96`); `COMPONENT_VERSIONS` unchanged (`:105`) |
| Fields of existing components | `AnimatorLayer` ends with `Loop` (`AnimatorComponent.h:36`) | `Additive` after `Loop`; Animator stays version 1 |
| Validation codes | 93, the last `RENDER_LAYER_UNKNOWN` (`ProjectValidator.cpp:280`, `:650`; `ProjectValidatorTests.cpp:1400-1405`, `:1498-1499`) | +1 Warning, `ANIMATION_IK_INVALID`, the first of phase 10's codes (M55 and M56 add none): 94 on its branch, **97 after phase 10** (M58's and M54's after it); `AnimatorIkDiagnosticCodes` (1) first of the phase's arrays in the count line; inside `CheckAnimation` (`:1459`), so no new call; its fixture block after `RENDER_LAYER_UNKNOWN`'s (`MakeValidationFixtures.py:1224-1230`), the first of the phase's four |
| Settings sections | 13, `RenderLayers` last (`ProjectSettings.h:315`) | none |
| Script namespaces, proxies, methods | 22 namespaces (`Engine.d.luau:688-2806`); 30 callbacks (the reserved names, `Asset/ScriptData.cpp:64-77`); `RegisterBindings.cpp` ends with `RegisterSubScenes` (`:69`); `Animator` 4 methods (`Bindings/Animation.cpp:224-243`) | none; +1 proxy (`AnimatorIk`) and `Entity.AnimatorIk`; +4 methods in `RegisterAnimation`: `Animator:GetJointNames` (`Animator` **5**), `AnimatorIk:SetLimbTarget`, `SetLimbWeight`, `SetLookAt`; the `Layers` struct type gains `Additive` |
| `IScriptHost`, `ScriptPerformanceStats` | ends with `RequestSubScene` (`ScriptHost.h:265`); 39 members (ADR 0060's phase 9 ledger) | none |
| Automation methods, MCP tools, stats | 129 (`Docs/Architecture.md:1998`), 87; `stats.get` 23 top-level and 51 view fields, 52 pass rows (phase 9's ledger) | none (129 and 87 after phase 10) |
| Passes, pipelines, programs; `ViewConstants`, `DrawConstants`, draw flags; snapshot | 39, 91, 36; 512 and 16 bytes, flags 1 to 32; `TextureViews` last (phase 9's ledger) | none (skinning reads only the palette) |
| `PlaySessionPhase`, state-hash blocks, `AssetType` | 31 phases, the physics block ending with the foliage part, `Foliage` = 20 (phase 9's ledger) | none (`PelvisOffset` and `LookDirection` are scene data, in the scene block); `AnimationSystemSpecification` +`Physics` after `Assets` (`AnimationSystem.h:113-121`) |
| Format versions | `GltfImporter::Version` 5 (`GltfImporter.h:243`); `SceneImporter` and `PrefabImporter` 1; entity document 1, replay 5 | **GltfImporter 6** (decision 3J, the lead's decision); `AnimatorIk` version 1; `SceneImporter` and `PrefabImporter` stay 1; nothing else |
| Goldens | 66 (`Tests/Golden/nvidia-62x/`) | none (70 after phase 10) |
| Perf metrics | 16 budgets (`Scripts/Lib/perf.py:65-69`), 24 metrics (phase 9's ledger), 9 parts (`Scripts/Perf.py:191`) | +2 metrics, +1 budget (`animation/IkCharacters100/tickMs` 2.0; `animation/Characters100/tickMs` none) in a new part `animation`, after M56's `audio`: 17, 26 and 10 on its branch; **21, 31 and 12 after phase 10**; `test_perf.py` cases |
| Fuzz targets | 54 (`Tests/Data/Fuzz/Targets.json`) | none; two seeds extended |
| Fixture generators | 12 (`Tests/Data/Generate/`) | none new; `MakeGltfFixtures.py` +`IkRig.gltf`; `MakeValidationFixtures.py` +1 block |
| FeatureTest | 128 scaffolds, the highest IdSeed 5001, none in 5100-5999; 131 suites, 35 replays, 125 scenes, 21 glTF `.meta`s | `AnimationIk.jsonl` 5401, `AnimationIkReplay.jsonl` 5402 (M57's block 5400-5499, the ledger's), listed after M56's; +1 suite, +1 `Record.AnimationIk` (Editor), +1 replay, +1 scene; 3 replays re-recorded; the 21 `.meta`s rewritten at GltfImporter 6 and `Sources/Gltf/IkRig.gltf` (22 glTF `.meta`s); the seated lap added to `AnimationIk.jsonl` at its merge; after phase 10 141 scaffolds, 140 suites, 39 replays, 135 scenes |
| `EngineVersionString` | 0.10.0 (`Core/BuildId.h:41`) | none: 0.11.0 is M54's, the last lander's |

**Contended files and M57's regions** (line numbers at `8338a426`; the ledger's "Contended files" is the rule):
- **M57's alone in phase 10, expected:** `Animation/AnimationPose.{h,cpp}` (`AddAnimationPose` after `BlendAnimationPose`, `.h:63-73`); `Animation/AnimationIk.{h,cpp}` (new); `Scene/AnimationSystem.{h,cpp}` (the comment `:27-68`, the specification `:113-121`; `ComputeAnimatorPose` `.cpp:72-116`, `StepAnimator` `:206-294`, `RaiseIssue` `:310-315`, `Step` `:361-417`); `Scene/Components/AnimatorComponent.h` (`:30-37`); `Scene/Components/AnimationPoseComponent.h` (its readers' comment); `Scene/Components/AnimatorIkComponent.h`, `Scene/AnimatorIk.{h,cpp}` (new); `Registration/AnimationRegistration.cpp` (`:90-98`, after `:122-138`); `Scripting/Bindings/Animation.cpp` (`:69-83`, `:220-250`); `AssetPipeline/Importers/GltfImporter.h` (`:239-243`) and `GltfImporterTests.cpp:1641`; `MakeGltfFixtures.py`; `CheckAnimation` in `ProjectValidator.cpp` (`:1450-1471`).
- **`Session/PlaySession.{h,cpp}`** (ADR 0060 decision 8 names M56, M57 and M62 here; M56, the first of its two phase 10 landers, owns it for the phase, and M57 rebases its `ConsumeRequests` hunk over M56's at its merge): M57's regions are the two `AnimationSystem::Create` calls, in `Prepare` (`.cpp:1998`) and in `ConsumeRequests` (`:1204`, moved after `:1214`), and the header's comments (`.h:118`, `:666-667`). M56's mix hand-over (`.cpp:1251`, `:1287-1291`) is later in `ConsumeRequests`; M57 touches neither it nor `FixedStep`.
- **Shared, appended in train order:** `BuiltinComponents.{h,cpp}` and `BuiltinComponentsTests.cpp` (Animation, mid-list); `ProjectValidator.cpp`'s two tables, `ProjectValidatorTests.cpp`'s count and order lines, `MakeValidationFixtures.py`, `Tests/Data/Validation/`, the `validation-codes` page; `Tests/Data/Scenes/AllComponents.scene`, `ScriptBindingFuzzTests.cpp`, `ScriptProxyTests.cpp`; `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `test_perf.py` (after the setup's item 3 and M56's `audio`); FeatureTest's `Scaffolds.json` and `Suites.jsonl` (`AnimationIk.jsonl` takes the seated lap at M57's merge); Architecture, the Roadmap, the Backlog and the skills (luau-gameplay `SKILL.md`'s line after M56's index line; `characters-and-input.md`'s `Ground.Weight` step after M55's recipe, M54's footsteps after it).
- **Not touched:** `PhysicsSystem*.cpp` and `PhysicsSystem.h` (M57 calls the public `RaycastAll`), `PhysicsSystemCharacters.cpp` (M55's), `ShadowPass` and `Terrain.slang` (M54's), the renderer, the shaders, `RegisterBindings.cpp`, `RegisterMethods.cpp`, premake and `ModuleRules.json` (new files in existing modules). One that must is a ledger amendment.
- **The generated references** are regenerated on the merged tree, never merged.

## Acceptance

- "AnimationIk: a two-bone chain puts its tip on a reachable goal within 0.1 mm"
- "AnimationIk: an unreachable goal straightens the chain toward it without flipping"
- "AnimationIk: the pole chooses the side the middle joint bends to, and no pole keeps the animated bend"
- "AnimationIk: weight 0 leaves the pose bit for bit, and the rotation weight turns the tip to the goal's rotation"
- "AnimationIk: a degenerate chain or goal leaves the pose finite and animated"
- "AnimationIk: a look-at turns the head toward its goal within its yaw and pitch limits, shared with the neck"
- "AnimationIk: the eyes turn toward the goal within their own limit"
- "AnimationIk: solved poses hash to their committed digest in every configuration" (Debug and Release)
- "AnimationPose: an additive layer adds its difference from its clip's first frame by its weight"
- "AnimationPose: an additive layer at weight 0, or sampled at its first frame, changes nothing"
- "AnimationSystem: an additive layer holds its root motion and adds no root delta"
- "AnimationSystem: the preview poses additive layers as the phase does and solves no IK"
- "AnimatorIk: on a 30-degree slope both soles rest on the ground within 2 cm and the pelvis lowers"
- "AnimatorIk: a swinging foot keeps its lift, and a probe that misses leaves its foot animated"
- "AnimatorIk: the probes skip the character's own bodies and triggers and hit only their layers"
- "AnimatorIk: a target moved in OnFixedUpdate is reached in the same tick"
- "AnimatorIk: hands on the wheel of a moving parent stay on its grips at every tick"
- "AnimatorIk: a look-at follows a target across its view at its turn speed and holds at its limits"
- "AnimatorIk: a BoneAttachment on a solved joint follows the solved pose, and animation events read it"
- "AnimatorIk: PelvisOffset and LookDirection are hashed engine state that a held pose leaves unchanged"
- "AnimatorIk: scripts, automation and the inspector read PelvisOffset and LookDirection and cannot write them"
- "AnimatorIk: the world pause holds the solved pose, Simulate solves, and edit scenes do not"
- "AnimatorIk: FindAnimatorIkIssues reports each cause of ANIMATION_IK_INVALID once per entity"
- "AnimatorIk: a character stepped 600 ticks on a slope ends at its committed hash" (Debug and Release)
- "AnimationRegistration: a layer's Additive defaults to false, and an AnimatorIk requires an Animator and holds at most four limbs"
- "ScriptAnimation: GetJointNames lists the Skeleton's joints in joint order"
- "ScriptAnimation: Play and SetWeight keep a layer's Additive"
- "ScriptAnimation: SetLimbTarget, SetLimbWeight and SetLookAt write what the next solve reads, and bad arguments are refused"
- "PlaySession: the AnimationSystem probes the physics of the scene a transition loads"
- "GltfImporter: version 6 writes a rigged model's Animator layers with Additive"
- "ProjectValidator: ANIMATION_IK_INVALID reports a missing joint, a broken chain, a limb without a pelvis and an unknown layer"
- The whole-list cases at 81 components; "SceneSerializer: 10,000 seeded mutations of a scene file never crash" and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" with their seeds; every golden byte-identical (66); every committed replay at its hash but the three re-recorded with their reason.
- `test_animation.py`'s IK case; the `AnimationIk` suite in the editor, Release and Dist, with the seated lap added at M57's merge (3K); `AnimationIk.replay` at one hash in Debug, Release and Dist, failing without its input.
- Perf.py's `animation/IkCharacters100/tickMs` within 2.0 ms at the gate's capture and `animation/Characters100/tickMs` recorded (warning-only).

**S12's "How the game will check it":**
- **Soles on a 30° dune within 2 cm, and a screenshot:** "AnimatorIk: on a 30-degree slope both soles rest ..." and the suite's sole case (the foot joint at `FootHeight` along the normal, correction 2). The screenshot is the game's.
- **Hands on the buggy's wheel through a lap within 2 cm:** "AnimatorIk: hands on the wheel of a moving parent stay on its grips at every tick" and the suite's 120-tick lap; the game's own lap needs M55's seating, and M57, the later lander of M55 and M57, adds the seated lap at its merge (decision 3K).
- **A goat's head follows the player across its view:** "AnimatorIk: a look-at follows a target across its view ..." and the suite's Goat case.
- **Every replay still verifies:** `AnimationIk.replay` in the determinism suite's four runs; FeatureTest's three Animator replays re-recorded with their reason; the games re-record after phase 10 (ADR 0060 decision 6).

## Risks

- **Determinism.** Near-degenerate chains and look-at axes: every inverse-trigonometric argument clamped, the projection free of trigonometry, two committed digests in Debug and Release, and the replay in four runs.
- **Ordering with M41 and the dispatch.** The pass must stay before the attaching pass; "AnimatorIk: a BoneAttachment on a solved joint ..." guards it. Three frozen headers change, each reviewed.
- **A silent reset of `Additive`.** `MakeLayerValue` names its fields; a missed one resets the flag at every `Play`. "ScriptAnimation: Play and SetWeight keep a layer's Additive" guards it.
- **Model instances after the field.** A rigged instance must reopen clean (`rebuiltInstances` empty, not dirty), as brief 21's third fix requires; W57.1 checks it in `test_animation.py`'s existing reopen case.
- **The importer bump.** Every glTF of World Tree and Skerries re-imports once after phase 10: time and provenance in the game sessions, reported through the owner.
- **Probe hits.** A probe meeting the character's own bodies or a trigger would lift a foot; the skip rule and its case cover it, and the skill says to keep a seated driver's `Ground.Weight` at 0.
- **The lag on slopes** at running speed is visible only on fast slopes; §6 records it.
- **Perf.** Two rays, three solves and one recomposition per character; 100 characters should cost well under a millisecond (UNVERIFIED until the part runs).
- **The rig.** A generated walk is simple sines; the cases measure joints, not looks.

## Before milestone completion

- [ ] W57.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W57.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W57.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: third in phase 10's batch (M55, M56, M57, M58, M54), the seated lap and the recipe's `Ground.Weight` step at its merge (decision 3K), the merge review's findings fixed, FeatureTest regenerated, every golden byte-identical against main's build, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture, the Roadmap, the skills, the Backlog (§2, §6, the joint-name list closed) and the generated references describe what landed.
- [ ] S12's "How the game will check it" mapped to the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above (the importer bump among them).
