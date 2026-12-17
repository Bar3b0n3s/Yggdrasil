# 0093 — M69 Joints II

- **Status:** accepted, the milestone's plan and record, in phase 14 of the Updraft and Ninth Bell program (ADR 0091, drafted beside this record).
  - **The record.** M69's builder amends this record on `milestone/m69` as each wave lands, in "The W69.1 record" to "The W69.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - **Extends ADR 0054** (M37's joints): its decisions 1 to 11 hold for the four M37 components and are extended here to twelve joint types; its "one joint per entity" stays.
  - Lead-owned.
- **Date:** 2026-12-14.
- **Decided by:**
  - the product owner: every item of every brief delivered in full, nothing to `Docs/Backlog.md` as deferred work or an accepted limit (2026-12-14); the phase plan "As proposed" (Joints II in phase 14); ragdolls as an extra milestone of their own in phase 15, on M69's joints; hardening once, at phase 16's last lander (ADR 0091, "The owner's answers");
  - the lead: cone, six-DOF and path joints and `Docs/Backlog.md` §2's "Joint tuning" row in M69 (`bin/Reviews/P14/planning-notes.md`, "Lead's decisions on the research questions", Physics); the waves, the design defaults below, the research's open choices (decision 4), the train order (M73, M72, M71, M68, **M69**, M70: fifth), the IdSeed block 6600-6699; recorded by the lead.
- **Base:** main `f33b9b52`, engine 0.14.0 (`Engine/Source/Engine/Core/BuildId.h:48`): phase 13's gated tree. Every value this record calls today's was read at `f33b9b52`.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11, 12 and 17; ADR 0051;
  - ADR 0091 (the program, its owner's answers and its "Phase 14 reservation ledger");
  - ADR 0054 (M37), ADR 0062 (M44: vehicles rank after the joints, Architecture §9.11), ADR 0014 (M11's frozen `PhysicsWorld.h`), ADR 0030 decision 2 (the replay's start fingerprint);
  - Architecture §5.3, §9.1, §9.7, §9.10, §9.11, §11.5, §13.5, §13.7, §15.5 and §15.6.
- **Briefs:**
  - Ninth Bell's N02 (`git show game/ninthbell:Projects/NinthBell/Design/EngineTasks/N02-GearRackAndPulleyJoints.md`, found on 0.12.0, `d09eb189`), its six items and three checks; Ninth Bell `Design.md` §9 "Clockwork puzzles" (eight to ten mechanisms: the sacristy's gear lock, the tower's gear train, the mine's lift cage, the funicular and its counterweight, the sluice gates, the sawmill wheel);
  - Updraft's U01 item 7 (`Projects/Updraft/Design/EngineTasks/U01-RopeAndCable.md:28`): point and swing-twist joints usable on their own; items 1 to 6 are M70's (ADR 0094);
  - `Docs/Backlog.md` §2 Physics rows `:117` ("Jolt's other constraints … and ragdolls") and `:118` ("Joint tuning").
- **Research:** `bin/Reviews/P14/research/physics.md` §1 to §3 and §5 (r14-physics), re-verified at `f33b9b52`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **What N02 asks** (priority medium to high: the slice's sacristy lock):
  1. a gear joint between two bodies on their own hinges, a ratio (negative for meshing gears), torque both ways, so a jammed gear stops the train and the crank resists;
  2. a rack-and-pinion joint between a hinged pinion and a sliding rack, a ratio in metres per turn;
  3. a pulley joint between two bodies over two fixed points, a ratio (block and tackle), a total length with minimum and maximum;
  4. no drift: a train of six or more gears in phase over a 35-minute loop ("Jolt's option to tie a gear or rack to its hinge and slider constraints, or an equivalent");
  5. works with motors on the driving hinge, limits on any hinge, `BreakTorque` and the script reads;
  6. in the state hash, identical in Debug, Release and Dist; shown in the collider view and `physics.jointInfo`.
  - Checks: the sacristy lock (a crank turned by forces drives five gears to three tumblers; a wedged gear stops the train and the crank); the funicular (a car on a slider, a counterweight on a pulley, a Velocity motor on the drum; it stops at both stations without drift after 20 round trips); a rack sluice opened and closed by a hand wheel; replays of each verifying in every configuration.
- **What U01 item 7 asks** (priority highest): point (ball-and-socket) and swing-twist joints usable on their own: a stretcher on a four-point sling, a bucket's bail.
- **The Backlog rows:** `:117` lists cone, six degrees of freedom and path beside the briefs' types, and ragdolls; `:118` asks soft limits on hinges and sliders, push-only motors and per-joint solver iterations ("long chains with large mass ratios stretch at Jolt's default iterations"). `:119` ("More of joints": joints to characters, accumulated damage, viewport handles, physics in native modules) is asked by no brief and stays.
- **What the engine has today** (each read at `f33b9b52`):
  - **Four joints** (M37, ADR 0054): `HingeJoint`, `SliderJoint`, `DistanceJoint`, `FixedJoint`, category Joints, version 1 each, each excluding the other three (`Scene/Registration/JointsRegistration.cpp:72`, `:112`, `:152`, `:181`); registry enums `JointMotorMode` (`:59`) and `JointType` {Hinge, Slider, Distance, Fixed} (`:66-70`); `BuiltinComponents` lists them after `NavObstacleComponent` (`Scene/Components/BuiltinComponents.h:181`). 94 components in 22 categories, 53 component-field enums, 17 component structs (`Docs/Reference/Components.md`'s struct list, `:3203`; enums `:3443`; settings structs are counted apart).
  - **The world:** `PhysicsJointType` (`Physics/PhysicsJoint.h:47-53`), `PhysicsJointFrame` / `Settings` / `Description` / `State` (`:66-145`); the joints section of M11's frozen `PhysicsWorld.h` (`Physics/PhysicsWorld.h:374-406`); the record holds a `JPH::Ref<JPH::TwoBodyConstraint>` (`Physics/Private/PhysicsWorldState.h:54-62`); `CheckSettings` refuses what Jolt would assert on (`Physics/PhysicsWorldJoints.cpp:104-176`), equal hinge or slider limits among them (`:133-134`); frames converted to centre-of-mass space (`MakeConstraint`, `:251-319`); `IsHeldByJoints` (`:348-373`); `DestroyJointsOf` (`:375-399`); readings and forces from the lambdas over the collision step (`:517-576`).
  - **The session:** `ComposePhysicsJoints` and its reasons "body", "character", "2d", "connected", "same", "axis", "limits", "distance" under `PHYSICS_JOINT_INVALID` (`Scene/PhysicsJoints.h:23-42`, `:54-58`); the joint key, formation and entry (`Scene/Private/PhysicsSystemState.h:219-270`) and the joints section (`:698-735`); kept frames, UUID-rank priorities, breaking at PostStep's start (ADR 0054 decisions 5 and 6).
  - **The hash:** the play session hashes the canonical scene JSON first (`Session/PlaySession.cpp:2821`), then the physics block (`:2833`), whose joint part follows the bodies and characters (`Scene/PhysicsSystem.cpp:3679`), each kept joint's UUID and two frames in canonical order (`Scene/PhysicsSystemJoints.cpp:488-510`); the block's early return needs no kept frame (`PhysicsSystem.cpp:3626`).
  - **Reads:** `HingeJoint:GetAngle`, `SliderJoint:GetPosition`, `DistanceJoint:GetDistance`, `GetForce`, `GetTorque` (`Scripting/Bindings/Joints.cpp:69-104`, registered at `Scripting/RegisterBindings.cpp:57`); `OnJointBreak` (`Scripting/Bindings/Script.cpp:649`); `physics.jointInfo` (`Automation/Methods/PhysicsMethods.cpp:183`, result `PhysicsMethods.h:117-135`), one of 129 methods (`Docs/Reference/Automation.md:5`); the debug view, lines under the Colliders flag (`Scene/JointDebugDraw.h:39-70`).
  - **No solver tuning:** the engine sets no solver step counts (Jolt's 10 velocity and 2 position steps, `Vendor/JoltPhysics/Jolt/Physics/PhysicsSettings.h:84`, `:87`); motors are symmetric (`MakeMotorSettings`, `PhysicsWorldJoints.cpp:193-200`).
  - **No committed demo holds a joint:** of the tracked projects only FeatureTest does, in `Joints.scene` and `CharacterMoves.scene`, recorded by `Joints.replay` and `CharacterMoves.replay`; `Tests/Source/Engine/Session/JointDeterminismTests.cpp:29` commits `CommittedMachinesHash`.
- **Jolt 5.6.0 as vendored** (`Vendor/JoltPhysics/VENDOR.md`; every constraint compiled, research §1):
  - `GearConstraint`, `RackAndPinionConstraint`, `PulleyConstraint`, `PathConstraint`, `SwingTwistConstraint`, `ConeConstraint`, `PointConstraint` and `SixDOFConstraint` are all `final` (`GearConstraint.h:52`, `RackAndPinionConstraint.h:54`, `PulleyConstraint.h:59`, `PathConstraint.h:79`, …).
  - The gear's position step corrects `CenterAngleAroundZero(fmod(angle1 + ratio · angle2, 2π))` from each hinge's wrapped angle (`GearConstraint.cpp:128`), exact only for whole-number `ratio · turns` from a common zero; the rack's the same (`RackAndPinionConstraint.cpp:129`). The gear's ratio means `Gear1 = -ratio · Gear2` (`GearConstraint.h:24`).
  - `EConstraintSubType::User1` to `User4` are the application's (`Constraint.h:50-53`); every constraint has `mNumVelocityStepsOverride` and `mNumPositionStepsOverride` below 256, an island taking the largest (`Constraint.h:84-88`, `:142-147`).
  - Assert sites content could reach: a hinge's or slider's equal limits without a limit spring (`HingeConstraint.cpp:83`, `SliderConstraint.cpp:159`); swing and twist limits (`ConstraintPart/SwingTwistConstraintPart.h:54-58`); invalid motors (`SwingTwistConstraint.cpp:161`, `:175`; `SixDOFConstraint.cpp:312`; `MotorSettings.h:54-57`); the cone's half angle (`ConeConstraint.h:98`); limit springs on six-DOF translation axes only (`SixDOFConstraint.h:155-156`); a looping path's coinciding ends (`PathConstraintPathHermite.cpp:178`), its normal (`:291`), a target fraction off a non-looping path (`PathConstraint.h:129`); `PathConstraint::GetConstraintSettings` unimplemented (`PathConstraint.cpp:454-456`); the pulley's lengths (`PulleyConstraint.h:87`; `-1` meaning "from the pose", `:48-51`).
- **Corrections to the briefs** (to the Ninth Bell and Updraft sessions through the product owner at the phase's end):
  1. **Jolt's drift fix is not the answer** (N02.4): it holds only for whole-number ratios from a common zero, so a 12:18 pair slips by half a turn at each wrap, and a gear made after its hinges (a mended one) starts wrong. The engine's couplings count each hinge's whole turns exactly ("an equivalent").
  2. **The ratio's sign is the brief's:** `GearJoint.Ratio` is this hinge's turn per turn of the connected one, each about its own hinge's `Axis`, negative when they turn opposite ways (two meshing external gears with parallel axes: `-teethConnected / teethThis`); Jolt's sign is the opposite and the engine converts.
  3. **One joint per entity stays:** a coupling (`GearJoint`, `RackAndPinionJoint`) is a joint component on its own entity, usually a child of the mechanism, naming the two joint entities it couples; a gear meshing with two neighbours has two couplings.
  4. **The funicular's drum is a rack and pinion:** the drum's `HingeJoint` (with its Velocity motor) couples to the car's `SliderJoint` through a `RackAndPinionJoint` of `MetresPerTurn` 2πR; the car and the counterweight share a `PulleyJoint`.
  5. **A coupling meshes where its gears are:** its zero is the two joints' readings when it is formed; a gear that slipped (`BreakTorque`) and is mended, or a gear or frame placed by a teleport, meshes where it then is. A wedge is a `FixedJoint` added where the gear stands and removed to free it, so every wedge holds the gear where it is (a mended joint would pull it back to its first frames).
  6. **A jam's firmness is the solver's:** a long train jammed by a wedge creeps slightly under a strong crank at Jolt's default steps; `VelocitySteps` on the train's joints makes it firm (the skill's recipe).
  7. **Item 7's joints are not the rope's building block** (U01): M70's rope is a constraint of its own; `PointJoint` and `SwingTwistJoint` serve the sling and the bail. A light hook between heavy bodies needs `VelocitySteps` on its joints, or a hook of at least a tenth of the load.
  8. **The four M37 joints gain fields** (decision 3A), so a scene holding one changes its canonical form: a game re-saves it with `project.upgrade` and records its replays over it again.

## Decisions

### 1. Scope

N02 whole, U01 item 7, the cone, six-DOF and path joints, and the "Joint tuning" row, as one milestone M69 in phase 14, fifth in its train (ADR 0091's ledger). It delivers:
- **eight joint components:** `PointJoint`, `SwingTwistJoint`, `ConeJoint`, `SixDofJoint`, `PathJoint`, `PulleyJoint` on Jolt's constraints, and `GearJoint` and `RackAndPinionJoint` as the engine's own couplings (a Jolt user constraint) that count whole turns exactly and couple relative to a moving frame;
- **joint tuning on all twelve:** `VelocitySteps` and `PositionSteps`; soft limits (`LimitFrequency`, `LimitDamping`) on hinges and sliders; one-way motors (`MotorDirection`);
- the session's composition, kept state, priorities, breaking, hash part and validation subjects; 22 script reads; `physics.jointInfo` extended; the debug view; FeatureTest's `Mechanisms` scene, suite and replay; one Perf metric; the documents.

| Item | Delivered by |
|---|---|
| N02.1 gear | `GearJoint` (3A), the coupling (3C): bilateral, `BreakTorque`, the jam |
| N02.2 rack and pinion | `RackAndPinionJoint`, `MetresPerTurn` |
| N02.3 pulley | `PulleyJoint`: `Ratio`, `MinLength`, `MaxLength` |
| N02.4 no drift | the coupling's whole-turn count (3C); the 35-minute case |
| N02.5 works with what exists | couplings act on `HingeJoint` and `SliderJoint` bodies, so motors, limits, breaking and reads keep working |
| N02.6 hash, collider view, `physics.jointInfo` | 3E, 3H, 3G |
| U01.7 point and swing-twist | `PointJoint`, `SwingTwistJoint`; the sling and the bail in `Mechanisms` |
| Backlog `:117` (less ragdolls) | the eight components; `:117`'s constraints delivered; the row stays for M80's ragdolls (the W69.3 record) |
| Backlog `:118` | the tuning fields; `:118` closes |

**Out:** nothing of the briefs or rows. Ragdolls are the owner's phase 15 extra milestone, on M69's frozen joints (3M). `:119` stays (asked by no brief). No row is added to §2 or §6; §6's four joint rows (`Docs/Backlog.md:514-517`) are amended in place to name the new types (3L).

### 2. Structure: one milestone, three waves

| Phase | # | Name | Briefs | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 14 | M69 | Joints II | N02, U01 item 7, Backlog `:117`, `:118` | **fifth** in phase 14's train (M73, M72, M71, M68, M69, M70): it appends after M68's entries in the shared lists, adds its joint state to M71's per-entity appender at its merge, and precedes M70, which owns `PhysicsSystem.*` and `PhysicsWorld.*` for the phase | phase 14's batch gate: M70's `CI.py --require-clang-cl`, no hardening (ADR 0091) | ~9.5, +1 at risk (W69.1 ~3.5, W69.2 ~2.75, W69.3 ~3.25) |

One builder, on `milestone/m69` in its own worktree, works the waves in order; one independent review per wave. No contract.
- **W69.1, the world (~3.5):** the six Jolt-backed types in `PhysicsWorldJoints.cpp` (the path's arc-length table among them); the couplings (exact phase, whole-turn counts unwrapped at Setup and recounted and committed in each position iteration (the W69.1 record's departure 1), the frame-relative form with coinciding bodies merged, re-meshing a placed body, breaking, the phase read and restore); the tuning settings; every refusal; the readings; the world unit cases, the drift regression first.
- **W69.2, components and the session (~2.75):** the eight components, three structs and four enums; the four M37 components' new fields; the exclusion group; composition and the new subjects; synchronization (couplings after plain joints, kept phases, the path's fraction, the pulley's formed length, priorities); the hash part as one function of an entry; breaking; the session, validator and determinism cases with the re-committed and new constants; the validation fixtures' generator.
- **W69.3, reads, tools, coverage and documents (~3.25):** the script reads; `physics.jointInfo`; the debug view; FeatureTest's `Mechanisms` and `MechanismsReplay` scaffolds and the two moved replays; `test_physics.py`; Perf's `joints` part; Architecture, the Backlog, the skills, the references.
- **At risk (+1):** six-DOF's breadth, the path's arc-length motor target, the jam's firmness through five couplings.

### 3. Design defaults: M69 Joints II

**What M69 adds:** 8 components, 3 component structs, 4 component-field enums, 8 `JointType` values, 14 fields on the four M37 components, a Jolt user constraint subtype (`User1`), 6 `PHYSICS_JOINT_INVALID` subjects, 22 proxy methods, 7 `physics.jointInfo` members, one world member, one Perf part and metric, two FeatureTest scaffolds, two suites, one replay and one scene.

**What it does not add:** a category, component version or migration, format golden, validation code, settings section, script namespace, function or callback, `IScriptHost` member, automation method or MCP tool, stats field, pass, pipeline, program, shader, golden, state-hash block, `PlaySessionPhase`, fuzz target, module, library or format version. It touches no renderer, Session, asset or editor-panel file, and no `RegisterBindings.cpp`, `RegisterMethods.cpp`, `ModuleRules.json` or premake line.

**A. The components** (category Joints, version 1, `RunModes::All`, every field scriptable, units as ADR 0054 decision 1: degrees, metres, N, N·m; headers `Scene/Components/<Name>Component.h`; `BuiltinComponents` after `FixedJointComponent`, `BuiltinComponents.h:181`, in this order):
- **Exclusion group.** Every joint excludes the other eleven through one helper in `JointsRegistration.cpp` (`ExcludesJoints<Self>()`), so one joint per entity stays; `ReadPhysicsJoint` reads the first of the twelve in `BuiltinComponents` order (`Scene/PhysicsJoints.h:110-112`; `PhysicsJointFields` `:86-105`).
- **Common fields,** after each component's own: `CollideConnected` (false; on a coupling it keeps the two coupled bodies apart, so meshing gears' colliders may overlap), `BreakForce` (0, ≥ 0) where it carries force, `BreakTorque` (0, ≥ 0) where it carries torque, `Broken` (false), `VelocitySteps` and `PositionSteps` (uint32 0, [0, 255]; 0 is the world's 10 and 2).

| Component | Its own fields (type, default, range) | Jolt |
|---|---|---|
| `PointJoint` | `ConnectedBody`; `Anchor` (±1e9 m); force only | `PointConstraint` |
| `SwingTwistJoint` | `ConnectedBody`, `Anchor`; the entity's X axis is the twist axis, its Y axis Jolt's plane axis; `SwingType` (`JointSwingType` Cone); `NormalHalfConeAngle`, `PlaneHalfConeAngle` (45, [0, 180] deg); `TwistMinAngle` (-45), `TwistMaxAngle` (45) ([-180, 180] deg); `MaxFrictionTorque` (0, ≥ 0); `SwingMotor`, `TwistMotor` (`JointMotorMode` Off); `MotorTargetRotation` (quat identity, the joint's rotation in its frame; normalized when used, a zero one the identity); `MotorTargetAngularVelocity` (vec3 0, ±1e6 deg/s); `MotorMaxTorque` (1000, [0, 1e12]); `MotorFrequency` (2, [0.001, 1000] Hz); `MotorDamping` (1, [0, 1000]) | `SwingTwistConstraint` |
| `ConeJoint` | `ConnectedBody`, `Anchor`, `Axis` (1, 0, 0; zero is "axis"), `HalfConeAngle` (45, [0, 180] deg) | `ConeConstraint` |
| `SixDofJoint` | `ConnectedBody`, `Anchor`; the entity's X and Y axes as the frame (X the twist axis); `SwingType` (Cone); `TranslationX`, `TranslationY`, `TranslationZ` (struct `SixDofTranslationAxis`); `RotationX`, `RotationY`, `RotationZ` (struct `SixDofRotationAxis`); `MotorMaxForce`, `MotorMaxTorque` (1000, [0, 1e12]); `MotorFrequency` (2), `MotorDamping` (1) | `SixDOFConstraint` |
| `PathJoint` | `ConnectedBody` (the path's body; null the world); `Anchor` (the point of this body that rides the path); `Points` (list of struct `PathJointPoint`, default two points (0, 0, 0) and (1, 0, 0), tangents (1, 0, 0), normals (0, 1, 0)); `Looping` (false); `Rotation` (`PathJointRotation` Free); `MaxFrictionForce` (0); `Motor` (`JointMotorMode` Off), `MotorDirection` (Both), `MotorTargetVelocity` (0, ±1e6 m/s), `MotorTargetPosition` (0, ±1e9 m along the path from its first point), `MotorMaxForce` (1000), `MotorFrequency` (2), `MotorDamping` (1) | `PathConstraint`, `PathConstraintPathHermite` |
| `PulleyJoint` | `ConnectedBody`; `Anchor`; `ConnectedAnchor` (in `ConnectedBody`'s entity's space, as `DistanceJoint`'s); `FixedPoint`, `ConnectedFixedPoint` (in the joint entity's space, fixed in the world where they stand when the joint is formed); `Ratio` (1, [0.001, 1000]); `MinLength` (0, [0, 1e9] m); `MaxLength` (-1, [-1, 1e9] m; -1: the length at formation, Jolt's convention); force only | `PulleyConstraint` |
| `GearJoint` | `Hinge` (EntityRef: the entity of this gear's `HingeJoint`), `ConnectedHinge` (EntityRef); `Ratio` (-1, [-1000, 1000], `MinMagnitude` 0.001: this hinge's turn per turn of the connected one); torque only | the coupling (3C) |
| `RackAndPinionJoint` | `Hinge` (the pinion's `HingeJoint` entity), `Slider` (the rack's `SliderJoint` entity); `MetresPerTurn` (0.1, [-1000, 1000], `MinMagnitude` 0.0001: rack travel along its slider's `Axis` per pinion turn about its hinge's `Axis`; a drum or pinion of radius R gives 2πR); force only | the coupling (3C) |

- **Structs:** `PathJointPoint {Position, Tangent, Normal}` (vec3 each, in the joint entity's space at formation; the tangent along the path, the normal across it); `SixDofTranslationAxis {Mode (SixDofAxisMode Free), LowerLimit (0), UpperLimit (0) (±1e9 m), LimitFrequency, LimitDamping (0, [0, 1000]), MaxFriction (0 N), Motor (Off), MotorDirection (Both), MotorTargetVelocity (m/s), MotorTargetPosition (m)}`; `SixDofRotationAxis {Mode (Free), LowerAngle (0), UpperAngle (0) ([-180, 180] deg), MaxFriction (0 N·m), Motor (Off), MotorDirection (Both), MotorTargetVelocity (deg/s), MotorTargetAngle (deg)}`. A rotation axis has no limit spring: Jolt's six-DOF springs only translation limits (`SixDOFConstraint.h:155-156`). The rotation axes' Position targets compose one target orientation (twist about X, then the swing about Y and Z) with Jolt's `Quat::sRotation` (Jolt's trigonometry, no CRT, §9.1).
- **Enums:** `SixDofAxisMode` {Free, Limited, Fixed}; `JointSwingType` {Cone, Pyramid} (Jolt's `ESwingType`); `PathJointRotation` {Free, AroundTangent, AroundNormal, AroundBinormal, ToPath, Fixed} (Jolt's `EPathRotationConstraintType`, `PathConstraint.h:21-29`); `JointMotorDirection` {Both, Positive, Negative}. `JointType` appends Point, SwingTwist, Cone, SixDof, Path, Pulley, Gear, RackAndPinion, and `PhysicsJointType` the same, so no existing value moves.
- **The four M37 components** (no version bump, no migration: an added field with a default needs none, `.claude/skills/add-component/SKILL.md` step 5; the research proposed bumps, decision 4): `HingeJoint` and `SliderJoint` gain `LimitFrequency` and `LimitDamping` (0, [0, 1000]; 0 is a hard limit), `MotorDirection` (Both), `VelocitySteps` and `PositionSteps`; `DistanceJoint` and `FixedJoint` gain `VelocitySteps` and `PositionSteps`. Equal hinge or slider limits become valid while `LimitFrequency` is above 0 (a spring holding a pose, Jolt's own rule, `HingeConstraint.cpp:83`); without a spring they stay "limits".
- **`MotorDirection`** maps to Jolt's asymmetric limits (`MotorSettings::SetForceLimits` / `SetTorqueLimits`, `MotorSettings.h:54-57`): Both `[-Max, Max]` (today's), Positive `[0, Max]`, Negative `[-Max, 0]`, so a motor pushes one way and lets the joint go the other.

**B. The world** (`Physics/PhysicsJoint.h`, the joints section of `PhysicsWorld.h`, `Physics/PhysicsWorldJoints.cpp`; M11's frozen header appended in its joints section, a reviewed change):
- **Types.** `PhysicsJointType` appends the eight. `PhysicsJointFrame` is unchanged (`Axis` the twist or cone axis, `Normal` the plane axis). `PhysicsJointSettings` appends `VelocitySteps`, `PositionSteps` (uint8), `MotorDirection`, and one member struct per new type, each read only by its type: `SwingTwist` (swing type, half angles, twist limits in radians, friction, two motors, the target rotation and angular velocity), `Cone` (half angle), `SixDof` (six axes, swing type, the shared motor values), `Path` (rotation, friction, motor), `Pulley` (ratio, lengths), `Coupling` (ratio, or metres per turn). `PhysicsJointDescription` appends `Path` (`PhysicsJointPath {std::vector<PhysicsJointPathPoint> Points; bool Looping; float Fraction}` in the connected body's space), `FixedPoints` (two world points), `Coupled` (two `JointHandle`s) and `Phase` (`std::optional<PhysicsJointCouplingPhase>`: absent, the coupling forms its zero at creation).
- **`PhysicsJointCouplingPhase {float Zero1, Zero2, Last1, Last2; int64_t Turns1, Turns2}`** and **`PhysicsWorld::GetJointCouplingPhase(JointHandle) -> PhysicsJointCouplingPhase`** (zero for a dead handle or another type): the one new world member.
- **Refused before Jolt** (`InvalidArgument`, nothing created or changed; ADR 0054 decision 2's rule): steps above 255; an unknown `MotorDirection`, swing type, axis mode or rotation; swing or twist limits outside ±π after clamping or crossed; a cone half angle outside [0, π]; a six-DOF Limited axis with its lower above its upper, a rotation limit outside ±π; a path with fewer than 2 points, a non-finite value, a zero tangent, consecutive points within 1e-3 m, a looping path whose ends lie within 1e-3 m (`PathConstraintPathHermite.cpp:178`), or any of 32 samples a span whose tangent is shorter than 1e-6 or whose interpolated normal is shorter than 1e-3 or within 1e-3 of the tangent's direction (Jolt's normalizations, `:279-291`); a pulley ratio outside [0.001, 1000] or lengths not `0 <= min <= max` after `-1` is resolved; a coupling that names a dead joint, a joint of the wrong type, the same joint twice, two joints on one body, or a ratio below 0.001 in magnitude; motor settings that are not `IsValid` (`MotorSettings.h:66`) before any `SetMotorState`. Equal hinge or slider limits pass while their `LimitFrequency` is above 0. A target path position is clamped to a non-looping path's length, so `SetTargetPathFraction` never asserts (`PathConstraint.h:129`); `PathConstraint::GetConstraintSettings` is never called.
- **The path's arc length** (`Physics/Private/PhysicsJointPath.{h,cpp}`): a table of the path's length at 32 samples a span (chords, `sqrt` only), made when the joint is created; it maps a motor target in metres to Jolt's fraction (a binary search and a lerp; a looping path wraps by its length) and the fraction back to metres for the readings.
- **Readings** (`PhysicsJointState` appends `Twist`, `Swing` (vec2), `Translation` (vec3), `Rotation` (vec3) and `PathFraction`; `Value` carries the cone's angle, the path position in metres, the pulley's `L1 + ratio · L2`, a gear's phase error in radians or a rack's in metres): swing-twist and six-DOF rotations from `GetRotationInConstraintSpace` through Jolt's `Quat::GetSwingTwist` and `ATan2`/`ACos` (no CRT); six-DOF translation from the two frames; force and torque from each type's position, rotation and limit lambdas over the collision step, the motors' and friction's left out (ADR 0054 decision 2's measuring rule); a coupling's torque (gear) or force (rack: the pinion's torque times 2π / `MetresPerTurn`) from its own lambda.
- **Bodies and couplings first.** `DestroyJoint` of a hinge or slider, `DestroyJointsOf` and the destructor destroy every coupling that names a joint before the joint (the destructor's one line before `DestroyAllJoints`, `PhysicsWorld.cpp:504`, M70's file); `NotifyJointsShapeChanged` tells couplings too. `Detail::PhysicsJointRecord` holds `JPH::Ref<JPH::Constraint>` (a coupling may span four bodies) and the coupled handles; `IsHeldByJoints` walks every type but the couplings, which hold nothing of their own.
- **Placed bodies re-mesh.** `PhysicsWorld::SetPose`, the world's placement (every teleport of §9.3: PreStep items 3-4's and `PhysicsSystem::Teleport`'s), marks each coupling over that body (a coupled joint's body or frame) to form its zero again at its next Setup from the angles then, as at a mend (`State::NotifyJointsPlaced` in `PhysicsWorldJoints.cpp`; one line in `SetPose`, `PhysicsWorld.cpp:983-1000`, M70's file). An unwrap across a placement would count whole turns from the angle before it, and Baumgarte would turn the train back by them.

**C. The couplings** (`Physics/Private/PhysicsJointCoupling.{h,cpp}`: `Detail::PhysicsJointCoupling : JPH::Constraint`, `EConstraintSubType::User1`):
- **What it holds.** Copies of the coupled joints' frames in their bodies' centre-of-mass space (never pointers to Jolt's hinge or slider), its bodies (each joint's body and, for the frame-relative form, each joint's connected body: two to four), its ratio, and its phase.
- **Whole turns** (amended by the W69.1 record's departure 1 and the lead's review finding 1). Each coupled hinge's angle `a` is measured as `HingeConstraint::GetCurrentAngle` measures it, from the kept frames and the bodies' rotations (Jolt's `ATan2`). In `SetupVelocityConstraint`, which may read positions only, it is unwrapped onto the branch nearest the last committed angle (nothing moved the bodies since the last position iteration committed it, but a placement, which re-meshes); the velocity solve records each hinge's relative angular velocity about its axis, each body's clamped to its `MaxAngularVelocity` as Jolt's integration clamps it; each position iteration re-measures at the integrated pose, unwraps onto the branch nearest Setup's angle plus that velocity times the step, and commits `Turns` and `Last`, so `Turns` stays right at any speed a body reaches (`RigidBody.MaxAngularVelocity` has no upper bound, `Scene/Registration/PhysicsRegistration.cpp:69-71`) and whatever its clamp holds it to; a slider's position needs no unwrap.
- **The position step's recount.** Jolt runs, in one collision step, the velocity setup, the velocity iterations, the integration and then the position iterations (`Vendor/JoltPhysics/Jolt/Physics/PhysicsSystem.cpp:362`, `:494`, `:523`, `:558`), and a coupling's position error must be measured at the integrated pose, as Jolt's own gear re-measures its angles there (`GearConstraint.cpp:100-128`). `SolvePositionConstraint` re-measures each hinge's angle and unwraps it onto the branch nearest Setup's unwrapped angle plus the solved relative angular velocity about the axis times the step, and commits that count and angle (departure 1: Jolt's setup reads no velocity, so the next Setup counts from this commit). A hinge crossing ±π during the step's integration (every ~20 steps at the 35-minute case's 20 rad/s, every step at 1,000 rad/s) so keeps its whole turn; with Setup's count and the re-measured wrapped angle `e` would be off by 2π (or 2πR) and Baumgarte (0.2) would turn the train by about 1.26 rad.
- **The error.** Gear: `e = (a1 - Zero1) - R (a2 - Zero2) + 2π (Turns1 - R · Turns2)` (the committed counts at Setup, the step's local counts in the position step); rack: `e = (a - Zero1) + 2π · Turns1 - 2π (x - Zero2) / MetresPerTurn`. The whole-turn term is evaluated in `double` from the integer counts, exact while a count stays below 2^29 turns (a 24-bit ratio times the count within 53 bits), and never reduced modulo a turn, so nothing accumulates over a 35-minute loop and any ratio holds.
- **The solve.** Velocity: `(ω1 - ωF1) · a1 - R (ω2 - ωF2) · a2 = 0` (rack: the pinion's relative angular velocity against `2π / MetresPerTurn` times the rack's relative velocity along its axis), bilateral, so torque flows both ways; with both frames the world or Static it is exactly Jolt's `GearConstraintPart` / `RackAndPinionConstraintPart` at ratio `-R` (reused), else the engine's own part over up to four bodies after `AngleConstraintPart`'s pattern, which accumulates each unique body's linear and angular Jacobian before forming `K = J M^-1 J^T`: a body that appears twice (two gears on one plate, so both frames are one body, or a frame that is the other gear's body) is one body in `K`, its cross term kept, so the effective mass is right and sequential impulses converge (per-term effective masses would underestimate `K` up to 2× at R = -1 and overshoot). Position: Baumgarte on `e` measured at the position step's recount, as Jolt's parts do. Islands link every Dynamic body of it (`LinkBodies`, as `VehicleConstraint` does, `Vehicle/VehicleConstraint.cpp:328-384`), splits by `AssignSplit` for two bodies and `AssignToNonParallelSplit` beyond; `IsActive` while any Dynamic body of it is awake.
- **Torque both ways** (N02.1): a gear held still (a `FixedJoint` wedge, a hinge limit, friction) stops the train, and a crank driven by a torque accelerates as the train's reflected inertia gives (`I_crank + Σ I_i r_i²`); the jam's firmness rises with `VelocitySteps` (decision 4.5).
- **Determinism:** the coupling writes only its own state inside its own calls, as Jolt's constraints do; `double` and `sqrt` are IEEE-exact, the trigonometry Jolt's.

**D. The session** (`Scene/PhysicsJoints.{h,cpp}`, `Scene/PhysicsSystemJoints.cpp`, the joint structs of `Scene/Private/PhysicsSystemState.h`):
- **Composition.** Point, swing-twist, cone, six-DOF and path resolve their ends by M37's rule (ADR 0054 decision 3). `MakePhysicsJointWorldFrame` takes swing-twist's and six-DOF's normal from the entity's Y axis (Gram-Schmidt), never the least-aligned world axis, since their limits differ by axis. A coupling resolves `Hinge`, `ConnectedHinge` and `Slider` to joint plans; its bodies are theirs (and their connected bodies); it is creatable only while both named joints are of the right type and creatable; its own entity needs no body.
- **Validation subjects** (`PHYSICS_JOINT_INVALID`, appended after "distance" in its reason order, no new code): "hinge" (a `Hinge` or `ConnectedHinge` naming no entity holding a `HingeJoint`), "slider" (`Slider` naming none holding a `SliderJoint`), "coupled" (both names one joint, or the two joints on one body), "twist" (`TwistMinAngle` above `TwistMaxAngle`), "path" (decision 3B's path refusals), "pulley" (`MinLength` above a `MaxLength` that is not -1). A zero cone `Axis` is "axis"; a six-DOF Limited axis crossed is "limits"; the session keeps "frame" and "refused". A coupling whose named joint is not creatable is not creatable, with no second diagnostic.
- **Synchronization.** Plain joints first in UUID order (ADR 0054 decision 5), then the couplings in UUID order: a coupling is created once both named joints are in force and is not in force otherwise, without a diagnostic, coming back with them. Settings changes (steps, soft limits, motors, direction, friction, targets, the cone angle, a pulley's lengths and ratio) apply in place; a coupling's `Ratio` or `MetresPerTurn`, its names, or a named joint's frames formed again form its zero again.
- **Kept state** (beside the kept frames, set only by a creation that succeeds): point, swing-twist, cone and six-DOF keep two frames as hinges do; the path keeps its points in the connected body's space and its fraction; the pulley keeps its two world fixed points and, for `MaxLength` -1, its formed length; a coupling keeps its phase, copied from the world after every step (PostStep, after the break pass) and before every destruction, and passed back at every re-creation, so a body made again keeps the train's phase and its counts. A coupling's zero forms at its first creation, at a change above, at a mend (`Broken` written false) and when a body its coupled joints hold is placed (3B): it meshes where its joints are.
- **The path's attachment:** at every creation the body attaches at the path point nearest its `Anchor` (Jolt's `GetClosestPoint`, the kept fraction as its hint), so a body made again where it was rides on unchanged.
- **Priorities:** the plain joints in force rank from 0 in UUID order, then the couplings in UUID order, then the vehicles (§9.11's rule; M70's ropes after them), so no two constraints share a priority and the solve order is a function of the state. The one function that assigns the ranks is `State::RankConstraints` (`Scene/PhysicsSystemVehicles.cpp:420-434`: the joints' loop, then the vehicles'): M69 adds the couplings' loop between the two, and M70 later adds the ropes' loop after the vehicles'.
- **Breaking** (ADR 0054 decision 6, unchanged): every type's force and torque as measured; a broken coupling is a slipped gear, `Broken` written and `OnJointBreak` dispatched as for any joint.

**E. The hash** (the physics block's joint part; ADR 0054 decision 5's order kept):
- Each joint entity's bytes come from **one function of its entry**, on the branch `PhysicsSystem::State::AppendJointEntryHash(UUID, const PhysicsJointEntry&, std::vector<std::byte>&)`: today's UUID and two kept frames for the hinge, slider and fixed joints (byte for byte); the same for point, swing-twist, cone and six-DOF; for a path its UUID, point count, each kept point's bits, the looping byte and the fraction's bits (Jolt's `mPathFraction`, history-dependent); for a pulley its UUID, the fixed points and the formed length; for a coupling its UUID, `Zero1`, `Zero2`, `Last1`, `Last2`, `Turns1`, `Turns2` (little-endian) and its pending re-mesh byte (set by a placement, 3B, cleared at the next Setup; a script's `Teleport` after the step leaves it set across a checkpoint). `AppendJointHash` calls it in canonical order; `HasKeptJointFrames` (the block's guard, `PhysicsSystem.cpp:3626`) becomes "any kept joint state", in `PhysicsSystemJoints.cpp`, so `PhysicsSystem.cpp` takes no hunk.
- **M71's per-entity appender** (ADR 0095 decision 3B; `PhysicsSystem::AppendEntityState`'s joint part under `Body` "Full", M71 landing first, which makes `State::AppendJointHash`, `PhysicsSystemJoints.cpp:488-511`, a per-owner appender through its `PhysicsStateSink`): at M69's merge the per-entry function takes M71's sink in place of the byte vector, `AppendJointEntryHash(UUID, const PhysicsJointEntry&, PhysicsStateSink&)`, writing the UUID through `Owner` and the frames, the path, the pulley's and the coupling's state through `State`, its world-hash bytes exactly the list above; the world hash's part loop and `AppendEntityState` both call it, so a gear's fingerprint holds its phase and counts, a path joint's its fraction (the lens's "stop a gear", Ninth Bell `Design.md` §9).
- Every field of the twelve components is hashed through the scene JSON (`PlaySession.cpp:2821`).

**F. Scripts** (`Scripting/Bindings/Joints.cpp`'s `RegisterJoints`, reusing `JointRead<>`; not mutating, `RunModes::All`; "entity has no joint in force" and "physics is unavailable" as M37's): `PointJoint:GetForce`; `SwingTwistJoint:GetTwistAngle`, `GetSwingAngles` (two numbers, about Y and Z), `GetForce`, `GetTorque`; `ConeJoint:GetAngle`, `GetForce`, `GetTorque`; `SixDofJoint:GetTranslation` (Vector3 m), `GetRotation` (Vector3 deg), `GetForce`, `GetTorque`; `PathJoint:GetPathPosition` (m), `GetPathLength` (m), `GetForce`, `GetTorque`; `PulleyJoint:GetLength`, `GetForce`; `GearJoint:GetError` (deg), `GetTorque`; `RackAndPinionJoint:GetError` (m), `GetForce`. No callback: `OnJointBreak` covers every type (its description names "the entity's joint").

**G. `physics.jointInfo`** (`PhysicsMethods.{h,cpp}`; same flags, Runtime subset and errors, ADR 0054 decision 10): `type` takes the eight values; `angle` also carries a cone's angle; `motor` a path's motor; the result appends `twist`, `swing` (2), `translation` (3), `rotation` (3), `pathPosition`, `length` and `error` (degrees or metres), each 0 outside its type and while not `created`.

**H. The debug view and the editor** (`Scene/JointDebugDraw.{h,cpp}`, lines only, Colliders flag, no golden): `JointDebugShape` appends `Normal`, `Angle` and `Path` (a polyline); point, swing-twist and cone draw the cross and the twist axis, the cone four lines of its rim; six-DOF three axes; path the Hermite curve at 32 segments a span; pulley the two segments through its fixed points; gear and rack a line between the two coupled joints' points; colours from `JointDebugState`. The inspector is registry-driven (`Hinge`, `ConnectedHinge` and `Slider` as entity pickers, `Points` as a list); no gizmo (Backlog `:119`, not asked).

**I. FeatureTest** (every gate in each mode; IdSeeds from M69's block 6600-6699):
- **`Scaffold/Mechanisms.jsonl`** (IdSeed **6601**, `Renderer` none): `Assets/Scripts/Mechanisms/MechanismController.luau` (keys: C turns the crank by a torque, W wedges a gear by adding a `FixedJoint` to the wedge entity, its frames formed where the gear then stands, U frees it by removing that joint (its kept frames go with it, ADR 0054 decision 5), F runs the funicular's drum, G turns the sluice's hand wheel by a torque, P drives the path cart); `Assets/Scenes/Mechanisms.scene`: the sacristy lock (a crank, five gears on hinges at ratios -1.5, -2/3, -0.75, -4/3, -1.25 and three tumbler wheels with limits, a wedge entity with a static body and no joint until W, `VelocitySteps` 20 on the train); the funicular (drum hinge with a Velocity motor, a `RackAndPinionJoint` of 2πR to the car's `SliderJoint`, whose limits are the stations, and a `PulleyJoint` counterweight); the sluice (hand wheel, rack, gate slider); a stretcher on a four-point sling of `PointJoint` legs from a hook under a static crane; a bucket on a `SwingTwistJoint` bail; a `ConeJoint` pendulum; a `SixDofJoint` drawer; a `PathJoint` mine cart on a looping track; spares carrying every field the machines leave at its default, the four M37 components' new fields among them; and `Assets/Tests/Mechanisms/Mechanisms.test.luau` (`Isolation` Case): the crank sets the tumblers; the wedge stops the train and the crank, and a second wedge at another angle after `U` holds the gear where it then stands (its motion bounded: no pull back to the first wedge's pose); the funicular makes 20 round trips and stops at both stations within 1 mm; the sluice opens and closes; the stretcher hangs level; the bail swings within its cone and turns freely; the cone pendulum stays in its cone; the drawer slides on its one free axis; the cart laps its track; every method of the eight types and every field through the proxy; the errors of a joint not in force. Bound in `Suites.jsonl`.
- **`Scaffold/MechanismsReplay.jsonl`** (IdSeed **6602**): the recording suite `Assets/Tests/Record/Mechanisms.test.luau` (Editor only, the `IslandStreamingReplay.jsonl` pattern) records `Assets/Tests/Replays/Mechanisms.replay` (crank, wedge on and off, two funicular trips, the sluice, the cart), with checkpoints at each; listed in `Scaffolds.json` only (`Replays.jsonl`, M-era's scaffold, is never touched: every replay since has its own `*Replay.jsonl`, ADR 0088's rule); the determinism suite verifies it, and its input check fails without its input.
- **Gates:** 1 (every serialized field of the eight and the four's new fields non-default somewhere), 1b (`SixDofAxisMode`, `JointSwingType`, `PathJointRotation`, `JointMotorDirection` and `JointMotorMode` on the new components), 2 (the 22 methods), 4 (every field through a proxy), 5 (`test_physics.py`), 6 (the existing fixture), 7 (every description); 3 has nothing new.
- **Moved replays:** `Joints.replay` and `CharacterMoves.replay` take new hashes, their scenes' joints gaining default fields; nothing else in them moves. `Scaffold.py` records them again; the landing compares every other replay's hashes with main's.

**J. Python.** `Tests/Automation/test_physics.py::test_joint_info_reads_a_gear_and_a_pulley_in_play`: the new `type` values, a gear's `error` and `torque`, a pulley's `length`, a six-DOF joint's `translation` and `rotation`. Before appending, the builder greps `Tests/` and `Tools/MCP/tests` for pinned component, enum and `JointType` lists.

**K. Perf** (`Scripts/Perf.py`, `Scripts/Lib/perf.py`, `Tests/Automation/test_perf.py`; warning-only): a new part **`joints`** (after the earlier landers' parts, before M70's) in a `--renderer none` editor's lockstep ticks: a 20-gear clock train (`VelocitySteps` 30) driven at 20 rad/s beside the sacristy lock, the funicular, the sluice, the sling and the cart; **`joints/Mechanisms/tickMs` 1.0 ms**, the median tick over 600 ticks. Budget UNVERIFIED until W69.3 measures it on `nvidia-62x`; its pin is relative to the entry before (`budgets.index(...) + 1`, as M66's at `Tests/Automation/test_perf.py:2136-2137`).

**L. Documents:**
- **Architecture:** §5.3 (the eight components, the four's fields), §9.10 (the types, the couplings and their whole turns, tuning, kept state, priorities, the hash), §9.7 (the mechanisms' committed constant), §9.11 (couplings rank before vehicles), §11.5 (the proxies' methods), §13.5 (`physics.jointInfo`'s members), §13.7 (`PHYSICS_JOINT_INVALID`'s subjects), §15.5 (`Mechanisms.scene`), §18's M69 row.
- **`Docs/Backlog.md`:** §2 `:117`'s constraints delivered; the row stays for M80's ragdolls (the W69.3 record); `:118` closed; §6 `:514` (every type, the couplings included), `:515` (a mended coupling meshes where its joints are; no pull), `:516` (the new types' kept state) and `:517` (a destroyed entity a coupling names raises "hinge" or "slider" once) amended in place; §1's M69 row's landed note.
- **The skills:** luau-gameplay's `joints.md` (each type; recipes: a meshing gear train with a crank turned by forces, the wedge (a `FixedJoint` added where the gear stands, removed to free it, never a mended one, which pulls back to its first frames), the sacristy lock, the rack sluice, the funicular, the four-point sling, the bail, a mine cart on a path, `VelocitySteps` for long trains and light hooks); its `SKILL.md` index line reworded within its current bytes (about 37 left, ADR 0090 decision 3L); game-building's machines line within its bytes; game-debugging's `validation-codes.md` row for the new subjects.
- **Header comments** of `PhysicsJoint.h`, `PhysicsWorld.h`'s joints section, `PhysicsJoints.h`, `PhysicsSystemState.h`, `JointDebugDraw.h`; `ProjectValidator.cpp`'s `PHYSICS_JOINT_INVALID` row (`Editor/Source/EditorCore/Project/ProjectValidator.cpp:588-594`), amended in place.
- **The generated references:** `Docs/Reference/Components.md`, `ScriptAPI.md`, `Automation.md`, `Methods.json`, `Validation.md`, `Schemas/*`, `Resources/Scripting/Engine.d.luau`. `Tools/MCP/catalog.json` does not change (`physics.jointInfo` is no MCP tool; only M71 changes the catalog this phase); `GenerateDocs.py --check` confirms it.

**M. What M69 freezes for the ragdolls milestone** (phase 15, the owner's extra; frozen by landing, AGENTS.md rule 3):
- `Physics/PhysicsJoint.h`'s types and `PhysicsJointType`'s order; the joints section of `PhysicsWorld.h` (creation from a description, settings in place so a powered ragdoll's motor targets written every tick cost no re-creation, `GetJointState` with twist and swing);
- `SwingTwistJoint`, `ConeJoint`, `PointJoint` and `HingeJoint` version 1 (fields, units, the X twist and Y plane axes), `JointSwingType`, `JointMotorMode`, `JointMotorDirection`; `MotorTargetRotation` as the swing-twist motor's Position target;
- the session's rules: kept frames formed at first creation, the priority ranks (joints, couplings, vehicles, M70's ropes; a ragdoll's joints rank where the ragdoll milestone places them after these), `CollideConnected` false keeping a pair apart in both collision passes, `IsHeldByJoints`;
- the hash's per-entry function and M71's per-entity joint part; `physics.jointInfo`'s result.
- A ragdoll's own needs (a skeleton-to-body map, group filtering of non-adjacent bones, animation blending) are that milestone's.

### 4. The research's questions, decided

1. **Ragdolls** (research question 1): the owner's extra, its own phase 15 milestone on M69's joints (3M); `:117`'s constraints delivered; the row stays for M80's ragdolls (the W69.3 record).
2. **Cone, six-DOF and path** (question 2): delivered (the lead).
3. **Joint tuning** (question 3): delivered, **as fields without version bumps**: the research proposed bumps, migrations and format goldens, but an added field with a default needs none (the add-component skill, step 5), and five components only have ever bumped (`.Version(2)` in `CoreRegistration.cpp:642`, `RenderingRegistration.cpp:345`, `:437`, `ScriptingRegistration.cpp:97`, `TerrainRegistration.cpp:153`).
4. **Questions 4 to 8** (in-place mass, the broken rope's end, rope-on-rope contact, capstan friction, the drawn minimum width) are M70's (ADR 0094).
5. **The jam's firmness:** the couplings rank after every plain joint (a departure from the research's shared UUID ranks: solved last, they keep the train's phase firmest) and `VelocitySteps` is the lever; the jam case bounds the crank's creep.
6. **Whole turns by the predicted branch,** not by the angular-velocity clamp the research relied on: `MaxAngularVelocity` has no upper bound (`PhysicsRegistration.cpp:69-71`), so a fast gear could pass π a collision step; the case at 1,000 rad/s pins it. The count is unwrapped at the velocity setup from the last commit and recounted and committed in each position iteration from Setup's angle and the solved velocity as the integration uses it, clamped (3C as amended; the plan review's finding: Jolt's position iterations follow the integration, so a count from Setup alone is a whole turn off when a hinge crosses ±π inside the step; the W69.1 review's finding 1: a body its clamp holds back turns slower than the solve's velocity says).
7. **The frame-relative form is delivered** (the research designed it but called it a correction of scope): a gear on a cart or a swinging mechanism couples correctly.
8. **A mended coupling meshes where its joints are** (a slipped gear's teeth engage where they stand), unlike M37's mended joint, pulled back to its kept frames.
9. **The path attaches at the nearest point at every creation:** Jolt's `PathConstraint` is `final` and derives its attachment from the bodies' poses (`PathConstraint.cpp:84-104`), so the kept state is the path and its fraction.
10. **One-way motors as `MotorDirection`** (Both, Positive, Negative), not a `MotorMinTorque` that would not follow a changed `MotorMaxTorque`; on hinges, sliders, path joints and each six-DOF axis.
11. **Six-DOF per axis** (two component structs), not the research's vec3 groups and per-group motors, so every axis has Jolt's full mode, motor and direction.
12. **The pulley's `MaxLength` -1** (the length at formation, Jolt's own default) so a default pulley never yanks.
13. **The 35-minute case at full length** (126,000 ticks), not the research's 20,000-tick equivalent; and a Perf metric (the research's optional one).
14. **No "ratio" subject:** `MinMagnitude` refuses a zero `Ratio` or `MetresPerTurn` on every write path (`Reflection/FieldInfo.h:41`); no second validation fixture (one directory per code).
15. **User subtypes:** the couplings take `User1`; M70's rope constraint takes `User2` (the research gave both `User1`; ADR 0091's ledger).

### 5. Approvals

None. No library is downloaded or vendored; Jolt 5.6.0's constraints are already compiled, and the couplings, the arc-length table and the session code are first-party.

### 6. Determinism, platforms and goldens

- **Determinism.** Every new joint field is scene data; every kept state is in the joint part (3E), a coupling's pending re-mesh included; the couplings run inside Jolt's step, writing only their own state, their whole turns committed in each position iteration from Setup's unwrap and the clamped solved velocity (3C as amended); `double` only for the whole-turn term, exact; no CRT transcendental, no unordered output. The 0, 1 and 8 thread case and the two-histories case cover the new types.
- **Hash moves:** FeatureTest's `Joints.replay` and `CharacterMoves.replay` (their scenes' canonical JSON gains the four components' default fields; the simulation is bit-identical, every new field defaulting to today's behaviour) and `CommittedMachinesHash` (`JointDeterminismTests.cpp:29`), re-committed with that reason. No committed demo holds a joint (`git ls-files Projects Tests/Projects` outside FeatureTest), so no demo hash moves.
- **`project.upgrade`:** none for the demos (the games suite's dry run confirms); the games' own scenes with M37 joints re-save (correction 8).
- **Goldens:** none added; every golden byte-identical (78, the six editor-UI images included).
- **Fuzz:** no reader, no target (55 stay); the scene target reaches the new fields through the registry.
- **The next hardened gate's subjects** (phase 16, ADR 0091): `Mechanisms.scene` for the soak; the couplings' and paths' units and the random-joints case in the sharded ASan run.
- **Platforms.** Windows only is verified; nothing platform-specific.

### 7. Process

- **One builder** in its own worktree, the three waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Frozen headers.** `PhysicsWorld.h`'s joints section (M11's), `PhysicsSystem.h` (M11's: `PhysicsJointReport`'s members) and `PhysicsMethods.h` (M11's wire format: `physics.jointInfo`'s result) change only as decision 3 names, as reviewed changes.
- **Checkpoint commits** run their targeted checks: the joint, coupling, registry, validator, fixture, bindings, debug-draw and `PhysicsMethods` cases in Debug and Release, each regression case alone against the code without its fix (ADR 0023); the unfiltered Debug unit suite once per wave that changes Physics or Scene; `Scaffold.py` and `--check`; the feature suite in Debug (Release at W69.3); `test_physics.py` and `test_perf.py`; the determinism suite at W69.3; `GenerateDocs.py --check`; `Format.py --check`; `Lint.py`.
- **The landing.** Phase 14's one batch, M69 fifth (ADR 0091's train). Its merge takes M73's, M72's, M71's and M68's hunks; writes its per-entry hash function through M71's `PhysicsStateSink` (3E: `Owner`, `State`; the world hash's bytes unchanged) and runs M71's "every serialized field reaches the fingerprint" case over the new components; appends its components, scaffolds (after M68's), suites, Perf part and budget (after M68's) and Architecture text after the earlier landers'; and runs the joint cases, the feature and determinism suites and `test_physics.py`. M70, which owns `PhysicsSystem.*` and `PhysicsWorld.*` for the phase, lands after it and takes the last lander's duties (0.15.0, FeatureTest regenerated in M71's replay format, the references).
- **The gate:** M70's `CI.py --require-clang-cl` from the landing worktree, after the merge review's findings are fixed (ADR 0091).

### 8. Reservation needs

Today's values are read at `f33b9b52`. ADR 0091's "Phase 14 reservation ledger" is the rule.

| Allocation | Today (`f33b9b52`) | M69 |
|---|---|---|
| ADR | 0090, M67 | 0093 |
| Components, categories | 94, in 22; Joints 4 | **+8** after `FixedJoint` (102 on its branch); category unchanged |
| Component structs (`Components.md`'s list; settings structs counted apart); component-field enums | 17; 53 | **+3** (`PathJointPoint`, `SixDofTranslationAxis`, `SixDofRotationAxis`: 20 after phase 14); **+4** (`SixDofAxisMode`, `JointSwingType`, `PathJointRotation`, `JointMotorDirection`) |
| `JointType` / `PhysicsJointType` | {Hinge, Slider, Distance, Fixed} | **+8 values**, appended |
| M37 components' fields | Hinge 17, Slider 17, Distance 10, Fixed 6 (`JointsRegistration.cpp:72-199`) | **+5, +5, +2, +2**; versions stay 1 |
| Validation codes; settings sections | 102 (`Docs/Reference/Validation.md`); 13 (ADR 0089 decision 8) | none; `PHYSICS_JOINT_INVALID` **+6 subjects** |
| Script API | `RegisterJoints`: 10 methods on four proxies | **+22** methods on eight proxies; no namespace, function or callback |
| Methods, MCP tools | 129, 87 | none; `physics.jointInfo` **+7 result members** |
| World API | the joints section (`PhysicsWorld.h:374-406`) | **+`GetJointCouplingPhase`** |
| Jolt user constraint subtypes | none (`EConstraintSubType::User*` unused) | **`User1`** (couplings); M70 `User2` |
| Solver priorities | joints by UUID rank, then vehicles (`State::RankConstraints`, `PhysicsSystemVehicles.cpp:420-434`) | joints, **then couplings**, then vehicles (M70's ropes after): a couplings' loop in `RankConstraints` |
| Physics hash | joint part: UUID and two frames a kept joint | the same per entry, each new type's tail (3E); no new block |
| Committed constants | `CommittedMachinesHash` (`JointDeterminismTests.cpp:29`) | re-committed; **+`CommittedMechanismsHash`** |
| Stats, passes, pipelines, goldens | — ; 45, 58, 109, 41; 78 | none; 78 byte-identical |
| Perf | 36 budgets, 47 metrics, 16 parts (`Scripts/Lib/perf.py:106-119`, `Scripts/Perf.py:380-381`; ADR 0089 decision 8) | **+1 part `joints`, +1 `joints/Mechanisms/tickMs` (1.0 ms)**, after M68's |
| Fuzz targets | 55 | none |
| FeatureTest | 158 scaffolds (highest IdSeed 6401), 152 suites, 43 replays, 153 scenes | **+2 scaffolds (6601, 6602), +2 suites, +1 replay, +1 scene**: 160, 6602, 154, 44, 154 on its branch; 2 replays re-recorded |
| Soak subjects (phase 16) | — | +1 scene |
| `EngineVersionString` | 0.14.0 | none (0.15.0 is M70's) |

**Contended files and M69's regions** (line numbers at `f33b9b52`; ADR 0091's ledger is the rule):
- **Owned by M70, M69 appending before it:** `Physics/PhysicsWorld.h` (the joints section, `:374-406`: `GetJointCouplingPhase` and comments); `Physics/Private/PhysicsWorldState.h` (the joint record and `IsHeldByJoints`, `:51-71`; the tables `:111-118`); `Scene/PhysicsSystem.h` (`PhysicsJointReport`'s members, `:389-417`, and its M37 paragraph); `Scene/Private/PhysicsSystemState.h` (the joint structs `:219-270`, the joints section `:698-735`); `Physics/PhysicsWorld.cpp`, two one-line hunks (3B): the destructor destroys the couplings before `DestroyAllJoints` (`:504`), kept by M70 when it adds the ropes' removal, and `SetPose` (`:983-1000`) tells the couplings of a placed body (`NotifyJointsPlaced`); `Scene/PhysicsSystemVehicles.cpp`'s `State::RankConstraints` (`:420-434`), the same function edited by M69 then M70: M69's couplings' loop between the joints' loop and the vehicles' loop, M70's ropes' loop after the vehicles' (M71's region of that file, `:555-588`, stays M71's). `PhysicsSystem.cpp` takes no hunk (3E), confirmed at W69.2's checkpoint.
- **Owned by M71, M69 adding its part at its merge:** M71's per-entity appender (`PhysicsSystem::AppendEntityState`'s joint part); the replay format (FeatureTest re-recorded at the landing).
- **Appended in train order:** `BuiltinComponents.h` (after `FixedJointComponent`, before M70's `Rope`); `Tests/Data/Generate/MakeValidationFixtures.py`'s `COMPONENT_ORDER` (`:85-103`); `Scaffolds.json` (6601, 6602 after M68's, before M70's), `Suites.jsonl` (never `Replays.jsonl`); Perf's three files; `ProjectValidator.cpp` (one row amended in place, `:588-594`; no append); Architecture, the Roadmap, the Backlog, the skills; the generated references, regenerated.
- **M69's alone:** `Physics/PhysicsJoint.h`, `PhysicsWorldJoints.cpp`, `Physics/Private/PhysicsJointCoupling.*`, `PhysicsJointPath.*`; `Scene/PhysicsJoints.*`, `Scene/PhysicsSystemJoints.cpp` (M71's per-owner `State::AppendJointHash`, `:488-511`, kept: the same function, M71 then M69), `Scene/JointDebugDraw.*` (its lines absolute floats, which M68's one rebase brings into render space where they enter the snapshot; no M68 hunk), `Scene/Registration/JointsRegistration.cpp`, the twelve joint component headers; `Scripting/Bindings/Joints.cpp`; `PhysicsMethods.*`' `physics.jointInfo`; their tests (`PhysicsWorldJointsTests.cpp`, `PhysicsJointsTests.cpp`, `PhysicsSystemJointsTests.cpp`, `JointDeterminismTests.cpp`, `JointsTests.cpp`, `JointDebugDrawTests.cpp`, `PhysicsMethodsTests.cpp`, `ProjectValidatorTests.cpp`'s case); `test_physics.py`; `Scaffold/Mechanisms.jsonl`, `MechanismsReplay.jsonl`; luau-gameplay's `joints.md`.
- **None:** the renderer, `RenderSnapshot.h`, the shaders, `Session/*`, `AudioSystem`, navigation, `RegisterBindings.cpp`, `RegisterMethods.cpp`, `ModuleRules.json`, the premake files, `Dependencies.lua`, `Vendor/`.

## Acceptance

The Roadmap's M69 acceptance, each a named test or check (new unless marked):
- "PhysicsWorld: a point joint pendulum swings with the period of the analytic pendulum"
- "PhysicsWorld: a swing-twist joint holds its body within its swing cones and twist limits, and its motors drive it to a target rotation"
- "PhysicsWorld: a cone joint keeps its body's axis within its half angle"
- "PhysicsWorld: a six-DOF joint frees, limits and fixes each axis by its mode, and its translation limits give by their spring"
- "PhysicsWorld: a path joint's motor drives its body around a looping path to a position in metres along it"
- "PhysicsWorld: a pulley holds its first length plus ratio times its second between its minimum and maximum"
- "PhysicsWorld: a gear pair at ratio -1.5 stays in phase across 5,000 turns" (fails with Jolt's `GearConstraint` and `SetConstraints` in its place: correction 1's regression)
- "PhysicsWorld: a six-gear train stays within 1e-3 rad of phase over a 35-minute loop" (126,000 ticks at 60 Hz, driven at 20 rad/s, ratios -1.5, -2/3, -0.75, -4/3, -1.25)
- "PhysicsWorld: a coupling counts its hinges' whole turns at 1,000 rad/s" (fails with the nearest-branch unwrap)
- "PhysicsWorld: a coupling's position step keeps the phase when a hinge crosses ±π inside a step" (a gear pair whose hinge crosses ±π during the step's integration, every step for 600 steps: the phase within 1e-3 rad; **fails with Setup's counts** and the re-measured wrapped angle)
- "PhysicsWorld: a gear pair on a swinging frame couples the gears' turns relative to the frame" (fails with world angular velocities)
- "PhysicsWorld: two equal gears on one light swinging plate stay in phase" (R = -1, both frames the plate, the plate one-tenth of a gear's inertia; **fails with per-term effective masses**, which overshoot)
- "PhysicsWorld: a crank driving a gear train accelerates as the train's reflected inertia gives"
- "PhysicsWorld: a gear welded to the world stops its train and the crank under a constant torque" (the crank's creep under 50 N·m within a bound)
- "PhysicsWorld: a rack travels MetresPerTurn along its slider for each turn of its pinion"
- "PhysicsWorld: destroying a coupled joint or its body destroys the coupling first, and its handle goes invalid"
- "PhysicsWorld: soft hinge and slider limits give by their spring, and equal soft limits hold like a spring"
- "PhysicsWorld: a one-way motor drives its joint one way only and lets it go the other"
- "PhysicsWorld: per-joint solver steps keep a long chain under a heavy load from stretching" (ten 1 kg links under 100 kg; fails at 0 steps)
- M37's "PhysicsWorld: joint descriptions and settings Jolt would assert on are refused, and nothing reaches Jolt" and "PhysicsWorld: joints given the same priorities step identically whatever order they were created in" (extended: every new type, the couplings)
- "PhysicsJoints: a coupling formed after its hinges meshes where its gears are and keeps that phase"
- "PhysicsJoints: a coupled gear's body created again keeps the train's phase and its counted turns"
- "PhysicsJoints: a coupling whose named joint is not in force is not in force, and returns with it"
- "PhysicsJoints: a gear coupling slips above its BreakTorque, and mended meshes where its gears then are"
- "PhysicsJoints: a teleported gear re-meshes where it is placed and the train does not turn back" (a driven gear teleported by more than half a turn about its hinge: the train's next 120 ticks turn it no more than the drive does; **fails without the re-mesh**)
- "PhysicsJoints: a path joint attaches its body at the path point nearest its anchor at every creation"
- "PhysicsJoints: a pulley whose MaxLength is -1 keeps the length it was formed at"
- "JointsRegistration: the twelve joints exclude each other, and the four M37 joints' new fields default to today's behaviour"
- M37's "PhysicsJoints: each joint that cannot be made gets one PHYSICS_JOINT_INVALID naming its reason" (extended: the six subjects; equal soft limits valid), "PhysicsSystem: the state hash's joint part holds each joint's kept frames, and nothing without a joint" (extended: each type's state, a coupling's phase), "PhysicsJoints: one state reached through two histories steps identically", "PhysicsJoints: every path that removes a jointed body removes its joints first" (couplings first) and "PhysicsSystem: random joints and edits never reach a Jolt assert" (twelve types, under Jolt's asserts in Debug and Release)
- "PhysicsJoints: a sacristy lock, a funicular, a sluice and a sling end in one state with 0, 1 and 8 Jolt threads" and "PhysicsJoints: the mechanisms' state hash equals the committed constant in every configuration" (`JointDeterminismTests.cpp`)
- M37's "PhysicsJoints: the machines' state hash equals the committed constant in every configuration" (its constant re-committed: the scene JSON's new default fields only)
- "ProjectValidator: PHYSICS_JOINT_INVALID reports a coupling naming no hinge, a degenerate path and a pulley's crossed lengths"
- "JointBindings: each new joint type reads its readings, force and torque after the last step"; M37's "JointBindings: a joint not in force and a session without physics raise instead of reading" (extended)
- "JointDebugDraw: each new joint type draws its shape in its state's colour"
- "PhysicsMethods: physics.jointInfo reports a gear's error, a pulley's length and a six-DOF joint's translation and rotation in play"
- `test_physics.py` passes; the `Mechanisms` suite passes in the editor, Release and Dist; `Mechanisms.replay` verifies at one hash in Debug, Release and Dist and fails without its input; `Joints.replay` and `CharacterMoves.replay` re-recorded, every other replay at its kept hash; every golden byte-identical (78).
- Perf.py's `joints/Mechanisms/tickMs` within 1.0 ms (warning-only), its measurement recorded in the W69.3 record.

**The briefs' "How the game will check it":**
- **The sacristy lock: a crank turned by forces drives five gears to three tumblers; a wedged gear stops the train and the crank.** The `Mechanisms` suite's lock cases and `Mechanisms.replay`; "…a crank driving a gear train accelerates as the train's reflected inertia gives" (the crank resists) and "…a gear welded to the world stops its train and the crank…".
- **The funicular: 20 round trips, stopping at both stations without drift.** The suite's funicular case (within 1 mm after 20 trips), "…a rack travels MetresPerTurn…", "…a pulley holds…", and the 35-minute train case for drift.
- **A rack sluice opened and closed by a hand wheel.** The suite's sluice case and the replay.
- **Replays of each verify in Debug, Release and Dist.** `Mechanisms.replay` in the determinism suite, with the thread and committed-constant cases.
- **U01 item 7: a stretcher on a four-point sling, the bucket's bail.** The suite's sling and bail cases (`PointJoint`, `SwingTwistJoint`); M70 adds "a stretcher on a four-point `PointJoint` sling under a winched `Rope`" at its merge (ADR 0094).

## Risks

- **The jam's firmness** through five couplings at Jolt's default steps: the couplings rank last and `VelocitySteps` is the lever; the jam case bounds the creep; an island takes its largest override, so a heavy setting costs the whole island (Perf's metric watches it).
- **Jolt asserts from new content:** decision 3B's refusals and the random-joints case under Jolt's asserts and Debug's floating-point traps; the path's sampled refusals are conservative (32 samples a span), and the random case draws degenerate paths.
- **The coupling's custom Jolt constraint:** island linking, splits and sleeping over up to four bodies, coinciding bodies merged in `K`, the turn count recounted in the position step; the frame-relative, shared-plate, ±π-crossing, teleport and thread-count cases cover it.
- **The path's attachment** follows the body's pose at each creation (decision 4.9): a body made again where it was rides on unchanged; the re-creation case pins it.
- **Six-DOF's breadth** (six axes, each mode, motor and direction): +1 at risk.
- **Gate time:** about 33 unit cases; the 35-minute case runs 126,000 ticks of a small world (UNVERIFIED: about 2 s in Release, up to 20 s in Debug, measured at W69.1); the feature suite gains one scene per mode, the funicular's 20 trips about 12,000 ticks; the determinism suite one replay × 4 runs.
- **The merge with M71:** the per-entry hash function must stay the one both appenders call; M71's property case over the new components runs at the merge.
- **The SKILL.md index bytes:** the luau-gameplay line is reworded within its length, never grown.

## The W69.1 record

W69.1, the world, on `milestone/m69` (the builder, 2026-12-14). Decision 3B and 3C, exact:

- **Types** (`Physics/PhysicsJoint.h`): `PhysicsJointType` appends `Point`, `SwingTwist`, `Cone`, `SixDof`, `Path`, `Pulley`, `Gear`, `RackAndPinion` (values 4 to 11). New enums `PhysicsJointMotorDirection` {Both, Positive, Negative}, `PhysicsJointSwingType` {Cone, Pyramid}, `PhysicsJointAxisMode` {Free, Limited, Fixed}, `PhysicsJointPathRotation` {Free, AroundTangent, AroundNormal, AroundBinormal, ToPath, Fixed}, each in its registry enum's order. `PhysicsJointSettings` appends `VelocitySteps`, `PositionSteps` (uint32, refused above `MaxPhysicsJointSolverSteps` 255), `MotorDirection`, and the per-type structs `SwingTwist` (`PhysicsJointSwingTwistSettings`: swing type, the two half angles, twist limits, the two motors, `MotorTargetRotation` (quat), `MotorTargetAngularVelocity` (rad/s)), `Cone` (`HalfConeAngle`), `SixDof` (`PhysicsJointSixDofSettings`: swing type, six `PhysicsJointSixDofAxis` {Mode, Lower, Upper, LimitFrequency, LimitDamping, MaxFriction, Motor, MotorDirection, MotorTargetVelocity, MotorTargetPosition}, `MotorMaxTorque`), `Path` (`Rotation`), `Pulley` (`Ratio`, `MinLength`, `MaxLength`, -1 the length at creation), `Coupling` (`Ratio`: a gear's ratio or a rack's metres per turn). The existing members are reused where their meaning is the type's: `LimitFrequency`/`LimitDamping` are the hinge's and slider's limit springs (M37's distance spring), `MaxFriction` a swing-twist's friction torque and a path's friction force, `Motor`, the targets, `MotorMaxForce`, `MotorFrequency` and `MotorDamping` a path's motor (and the swing-twist's and six-DOF's motor drive; a six-DOF's translation motors read `MotorMaxForce`, its rotation motors `SixDof.MotorMaxTorque`). `PhysicsJointDescription` appends `Path` (`PhysicsJointPath {Points, Looping, Fraction}`, points `PhysicsJointPathPoint {Position, Tangent, Normal}` in the connected body's space), `FixedPoints` (world, Body's segment's then ConnectedBody's), `Coupled` (two handles) and `Phase` (optional). `PhysicsJointState` appends `Twist`, `Swing` (vec2), `Translation`, `Rotation` (vec3), `PathFraction` and `PathLength`. Constants: `MaxPhysicsJointSolverSteps` 255, `MinPhysicsJointRatio` 0.001, `MaxPhysicsJointRatio` 1000, `MinPhysicsRackMetresPerTurn` 0.0001, `MinPhysicsJointPathSpacing` 1 mm, `PhysicsJointPathSamplesPerSpan` 32; and `ValidatePhysicsJointPath`, the path checks the joint composition reuses.
- **The world** (`PhysicsWorld.h`'s joints section, M11's frozen header, a reviewed change): `GetJointCouplingPhase` appended; the section's comment names the couplings, their destruction before the joints they name, and the re-mesh of a placed body. `Detail::PhysicsJointRecord` holds `JPH::Ref<JPH::Constraint>` (Jolt's types) or `Scope<PhysicsJointCoupling>` (embedded, as M44's vehicles are), the description it was made from, a path's embedded `PathConstraintPathHermite` and arc-length table, and a pulley's resolved maximum length. `PhysicsWorld.cpp` takes **one** hunk (the `SetPose` line `NotifyJointsPlaced`); the destructor takes none, since `DestroyAllJoints` itself removes the couplings first.
- **Refusals** (`CheckSettings` and `CreateJoint`, `InvalidArgument`, nothing created): decision 3B's list, and every new float finite. A gear's or rack's ratio by magnitude (`MinPhysicsJointRatio`, `MinPhysicsRackMetresPerTurn`); a pulley's `Ratio` positive; a pulley `MaxLength` below 0 other than -1.
- **Settings Jolt fixes at construction** (a pulley's ratio, a path's rotation, a swing-twist's or six-DOF's swing type) make the Jolt constraint again on the same handle and priority in `SetJointSettings` (a path attaches again at the point nearest its anchor, from the fraction it rides at); a coupling's ratio changed in place meshes it again at its next setup. A pulley's `MaxLength` of -1 in `SetJointSettings` keeps the length it was formed at.
- **The arc-length table** (`Physics/Private/PhysicsJointPath.{h,cpp}`): the Hermite curve evaluated as Jolt's `sCalculatePositionAndTangent` does, 32 chords a span; `ToFraction` wraps a looping path's target by its length and clamps another's to `[0, length]`; `ToMetres` maps the fraction back.
- **A path's frame along each whole span** (`ValidatePhysicsJointPath`, the review's fix): decision 3B's 33 samples a span would let the tangent or the interpolated normal vanish between two samples (normals `(0, 1, 0)` and `(0, -63, 0)` cancel exactly at 1/64 of a span; tangents 0.73 and 3.97 along a 1 m chord stop at 0.3 of it), where `PathConstraintPathHermite::GetPointOnPath` would normalize a zero vector and assert. Each span's `|T(t)|^2`, `|n(t)|^2` and `|n x T|^2 - sine^2 |n|^2 |T|^2` are polynomials in `t` (degrees 4, 2 and 6); each, less its bound's square (the tangent 1e-6 m, the normal 1e-3, the sine 1e-3, the samples' own bounds), must stay above 0 on `[0, 1]`, which its Bernstein coefficients certify, halving an interval they do not settle down to 2^-16 of the span (which then counts as not certified). A point's tangent and normal are also refused beyond `MaxPhysicsCoordinate` in length, before Jolt's float length could overflow. `PhysicsJointPathSamplesPerSpan` stays the arc-length table's.
- **Readings:** a swing-twist's and six-DOF's rotation split by `Quat::GetSwingTwist`, each angle `2 ATan2(component, w)` with `w >= 0` (Jolt's trigonometry); a six-DOF's translation is the body frame's point in the connected frame; a cone's angle `ACos` of its two axes' dot; a path's `ConnectedPoint` is the path point it rides; a pulley's length is computed from the bodies (not Jolt's `GetCurrentLength`, which reads its last step's points); a coupling's error from the bodies now on the branch nearest its last count, its points its two joints'. Forces and torques from each type's position, rotation and limit lambdas (motors and friction left out).
- **The couplings** (`Physics/Private/PhysicsJointCoupling.{h,cpp}`), with three departures from decision 3C, each forced by Jolt's job graph:
  1. **Turn counting.** Decision 3C reads each hinge's relative angular velocity at the velocity setup. Jolt's setup job may read positions only (`JobSetupVelocityConstraints` grants position reads, `Vendor/JoltPhysics/Jolt/Physics/PhysicsSystem.cpp:793-797`) and runs beside `JobApplyGravity`, which writes the velocities (`:350-362`); the position step may read no velocity (`:2570`). So: the setup unwraps each hinge onto the branch nearest its last count (no velocity: nothing moved the bodies since the last position iteration counted them, unless a placement, which re-meshes); the velocity solve records each hinge's relative angular velocity about its axis after each iteration (each body's clamped to its `MaxAngularVelocity` as Jolt's integration clamps it: the review fixes' item 1); each position iteration re-measures at the integrated pose, unwraps onto the branch nearest the setup's angle plus that velocity times the step, and **commits** the count and angle, so `Turns` and `Last` always describe the pose the last step ended at. The hash list is decision 3E's, unchanged.
  2. **Jolt's two-body parts are not reused.** `GearConstraintPart` applies the second body's impulse without the ratio (`ConstraintPart/GearConstraintPart.h:55`, `:169`), so a gear of a ratio other than 1 would not carry its torque. One part, the engine's, serves every form: the Jacobian over each unique body (two to four; Jolt's fixed world body left out), linear and angular (a slider's rate is `SliderConstraint`'s position differentiated, its frame turning with body 1), the effective mass from the summed shares, Baumgarte on the position step's error.
  3. **`PhysicsJointCouplingPhase` gains `Remesh`**: a placement's pending re-mesh must survive a re-creation (the session passes the kept phase back) and is in the hash, as decision 3E lists.
  - `IsActive`: Jolt's two-body rule over all its bodies (one awake, one Dynamic). Islands: every Dynamic body linked; splits by `AssignSplit` for two bodies, the non-parallel split for three or four. Load: a gear's torque is its accumulated impulse on the first hinge over the collision step; a rack's force is that times `2 pi / MetresPerTurn`.
- **`IsHeldByJoints`** walks every type but the couplings; a pulley holds both its bodies (its fixed points are in the world), so a character on a counterweight is held as on a rope bridge.
- **Tests** (Debug; `Tests/Source/Engine/Physics/PhysicsWorldJointsTests.cpp` and the new `PhysicsJointCouplingTests.cpp`): the Acceptance's nineteen world cases by name, one more, "PhysicsWorld: a setting Jolt fixes at construction makes the joint again on its handle, where its bodies are" (a pulley's ratio, a path's rotation and a swing type changed in place, each shown in force), and M37's refusal and priority cases extended (every new type's refusals, the couplings' five; the priority case runs an island of every new type and both couplings in two creation orders). M37's refusal case changes one line: its "unknown type" was `PhysicsJointType` 9, now `Pulley`, so it is 99. Test setups the record fixes:
  - the cone case hangs a 1 m rod (a bob far below its pivot, whose own inertia is 250 times smaller than its swing's, leaves Jolt's angle part and point part fighting, and the cone gives by 75 %);
  - the solver-steps case lets the chain go from rest (kicked at 2 m/s, a 100 kg load on 1 kg links diverges even at 60 velocity steps): at 0 steps it stretches 0.53 m, at 200 velocity and 50 position steps 0.019 m;
  - the jam case's creep is a transient at the torque's first steps, from which the crank creeps back while the jam holds (1.5e-4, 7e-5 and 7e-5 rad after 10 s at 0, 20 and 60 velocity steps); its first give is 0.18, 0.062 and 0.0048 rad (1 kg gears of 0.3 m): the lever decision 4.5 names. The case checks the end within 1e-3 rad, the give at 20 steps below 0.1 rad, and the give falling as the steps rise;
  - the light-plate case puts the plate and both gears on one axis (the plate hinged to the world at its centre, swinging on its hinge's spring), see the proofs below;
  - the pulley case's minimum is checked on a second pair made with it: Jolt's pulley acts once a limit is passed at a step's start, so a fall onto it overshoots by a step (5.49 m against 5.5) before it is pushed back.
- **The 35-minute case** takes 75 to 135 s in Debug on the loaded machine (126,000 ticks of six gears and eleven constraints, and the test's own tracking; the risk's estimate was up to 20 s), past the Tests binary's default 120 s limit, so it raises its own limit to 600 s (`Test::SetTestCaseTimeLimit`, as "SceneEditCommand: 10,000 random operations…" does), and 6 to 8 s in Release.
- **Regression proofs** (each case alone against the code without its fix, through a temporary environment switch never committed, `bin/Reviews/P14/scratch/M69-builder/proof_patch.py`; logs in `logs/unit-w1-proof-*.log`):
  - "…a gear pair at ratio -1.5 stays in phase across 5,000 turns" with Jolt's `GearConstraint` and `SetConstraints` in the coupling's place: the phase slips by 2.67 rad (`-jolt`);
  - "…counts its hinges' whole turns at 1,000 rad/s" with the position step's branch nearest the setup's angle (no velocity): 748 rad (`-nearest`);
  - "…keeps the phase when a hinge crosses ±π inside a step" with the setup's counts and the re-measured angle: 29.9 rad (`-setupcounts`). The case runs at ratio -0.5: at -1 both hinges cross ±π together and their missed turns cancel;
  - "…a gear pair on a swinging frame…" with the frames' shares left out (world angular velocities): 0.15 rad (`-world`);
  - "…two equal gears on one light swinging plate…" with each body's share counted alone: 8.5e-4 rad against the case's bound of 1e-4 (the summed shares hold 1.4e-6; `-perterm`). The ADR's "overshoot" shows only where the plate turns freely about the coupling's axis: hung from a pivot away from its centre, or with the gears off its axis, the plate's turn is bound to the gears' and its own translation by its hinges, and per-term shares (a larger effective mass) converge no worse, so the case puts the plate and both gears on one axis;
  - "…per-joint solver steps…" fails at 0 steps by its own first half;
  - the refusal case's two whole-span paths with the samples' check in the certification's place: both accepted, and the joints they make counted (`-samples`, `proof_path_patch.py`).
- **Documents:** Architecture §9.10's world bullet gains the world's M69 sentences (the types, the couplings, tuning, the path's certification, the remake); the components, the session, the scripts and the skills follow in W69.2 and W69.3 (decision 2's split), the Backlog rows at W69.3. No reference changes: no component or registry entry is added before W69.2.
- **Review** (the `commit-review` pass on the wave's diff, `Docs/ReviewChecklist.md` §0 to §13): seven findings, all fixed in the pass. (1, major) the path checks at 33 samples a span let a tangent or normal vanish between samples, a Jolt assert from scene content: the whole-span certification above, with two regression cases in the refusal test. (2) The in-place remake of a setting Jolt fixes at construction had no test: the twentieth case above. (3) `PhysicsJointCoupling.cpp` kept its helper functions in an unnamed namespace (CodeStyle: file-local helpers are `static` in `Utils`, only types unnamed). (4) `DestroyCouplingsOf` returned a `bool` nothing read: `void`. (5) The couplings' body pointers were not documented as back-references: `PhysicsCoupledJoint`'s comment names the world's destruction order. (6) The error term's comment claimed exactness it does not have. (7) Two test comments named the wrong gear and the wrong bound.
- **Runs** (logs in `bin/Reviews/P14/scratch/M69-builder/logs/`), on the final tree: the Debug and Release `Tests` builds, 0 warnings (`build-debug10.log`, `build-release2-final.log`, `build-release3.log`); the joint cases (`PhysicsWorld: *`, `PhysicsJoints: *`, `PhysicsSystem: *joint*`, `PhysicsSystem: random joints*`) in Debug, 145 of 145 (`unit-w1-debug-targeted3.log`), and in Release, 145 of 145 (`unit-w1-release-targeted2.log`); each regression case alone without its fix, failing (six, above); the unfiltered Debug unit suite, sharded (`--parallel 4 --timeout 14400 --test-timeout-scale 3`, the lead's rule while six builders share the machine), 6244 of 6244, 48 child targets skipped (`unit-w1-debug-full3.log`; the run before the review's fixes, `unit-w1-debug-full.log`, ended unrelated shards on per-case time limits under load, and a second was stopped for the lead's rule); `GenerateDocs.py --check` (no reference changes), `Format.py --check` and `Lint.py` (0 findings) green (`gendocs-check-w1b.log`, `format-check-w1b.log`, `lint-w1b.log`).

## The W69.1 review fixes

The lead's review of `6c36ac28` (`bin/Reviews/P14/M69-W1-review.md`: 0 blockers, 1 major, 3 minors, 4 nits; departures 1 to 6 accepted) is fixed in W69.2's commit, listed there apart from the wave:

1. **(major) The prediction from the integrated velocity.** The velocity solve recorded the solve's own angular velocities, but Jolt clamps each Dynamic body's angular velocity to its `MaxAngularVelocity` in its integration job before turning the rotation (`MotionProperties::ClampAngularVelocity`), so a body its clamp held back by more than π a step had its turn predicted on the wrong branch, a whole turn a step, and the coupling reported a false phase. `PhysicsJointCoupling` now records each body's angular velocity clamped by the same formula (`Utils::GetIntegratedAngularVelocity`; any other body's as it is). Departure 1 of the W69.1 record and decisions 3C, 4.6 and 6 are amended to match. Case: "PhysicsWorld: a coupling keeps its turn count when a gear's MaxAngularVelocity holds it below its train's speed" (the review's crank at 12 rad/s and 1 kg gear at -25 with the component's default 47.12 rad/s: the lag reported as it is, then closed with the count right); it fails without the clamp (`-unclamped`, below). The review's watch item: W69.2's random-joints case gives half its gears a ratio within ±0.012.
2. **The tangent's floor follows Jolt's float rounding.** The certification subtracts `max(1e-6 m, 2^-18 (1.5 |p1| + |m1| + 1.5 |p2| + |m2|))^2` from `|T|^2`, eight times the float evaluation's rounding of the tangent at the span's coordinates, so a short tangent far from the origin (the review's 1 cm span 1 km out, tangent 2 microns at its least, which Jolt's float evaluation turns backwards) is refused. `PhysicsJoint.h` and §9.10 say so. The refusal case holds the span; it is accepted without the scale (`-absolute`).
3. **The missing cases:** the refusals (a swing-twist's and a path's negative friction, a six-DOF's unknown swing type and an axis's limit spring and negative friction, a path's invalid motor, a pulley's negative ratio and lengths beyond `MaxPhysicsCoordinate`, `SetJointSettings`' pulley `MinLength` above its formed length, and `ValidatePhysicsJointPath`'s non-finite fraction or point, a point beyond range and a tangent or normal longer than `MaxPhysicsCoordinate`); the remake case's six-DOF swing type; the path case's non-looping path driven beyond each end; "PhysicsWorld: a coupling meshes again where its gears are when its ratio changes or a body of it is placed"; the jam case's crank mesh torque, 50 / 1.5 N·m.
4. **The swing-twist target normalized in double** (`ToUnitRotation`): a finite quaternion whose float squared length overflows was a zero quaternion. The swing-twist case drives a `(1e30, 0, 0, 0)` target to its twist limit with finite readings; it fails with the float normalization (`-floatquat`).
5. `Scripts/Lib/shards.py`: seven cases raise their limit to 600 s.
6. The 35-minute case's time range: 75 to 135 s in Debug, in the case and the record alike.
7. Architecture §9.10's tuning sentence names the motors that take a direction.
8. The ledger (ADR 0091's `PhysicsWorld` row) is amended on main by the lead (`af65ead6`): M69's `PhysicsWorldState.h` includes and joint-function block, no destructor hunk; "Fixed step 6" follows departure 1.

## The W69.2 record

W69.2, the components and the session, on `milestone/m69` (the builder, 2026-12-15), committed with the W69.1 review fixes above. Decisions 3A, 3D and 3E, exact:

- **Components** (`Scene/Components/<Name>Component.h`, category Joints, version 1, `RunModes::All`): `PointJoint`,
  `SwingTwistJoint`, `ConeJoint`, `SixDofJoint`, `PathJoint`, `PulleyJoint`, `GearJoint`, `RackAndPinionJoint` after
  `FixedJoint` in `BuiltinComponents` (102 on the branch), with decision 3A's fields in its order, the common fields last
  (`CollideConnected`, `BreakForce` where it carries force, `BreakTorque` where torque, `Broken`, `VelocitySteps`,
  `PositionSteps`). Enums `JointMotorDirection` (`HingeJointComponent.h`, shared), `JointSwingType`
  (`SwingTwistJointComponent.h`), `SixDofAxisMode` (`SixDofJointComponent.h`), `PathJointRotation`
  (`PathJointComponent.h`); structs `SixDofTranslationAxis`, `SixDofRotationAxis`, `PathJointPoint`. The four M37
  components append their fields after `Broken` (no version bump). `JointsRegistration.cpp`: `ExcludesOtherJoints` over one
  type list, `AddCommonJointFields`; a `GearJoint`'s `Ratio` and a rack's `MetresPerTurn` carry `MinMagnitude` (0.001,
  0.0001); `PathJoint.MotorTargetPosition` is bounded by the motor target bound (1e6 m, `MaxPhysicsJointMotorTarget`) rather
  than decision 3A's 1e9, since the world refuses a motor target beyond it.
- **Composition** (`Scene/PhysicsJoints.{h,cpp}`): the twelve components read in `BuiltinComponents` order; point,
  swing-twist, cone, six-DOF, path and pulley joints resolve their ends as M37's do; a coupling's plan lists its named joint
  entities (`Coupled`) and no body of its own, and is creatable only while both are of the right type and creatable (no
  second diagnostic). `PHYSICS_JOINT_INVALID`'s new subjects after "distance": "hinge", "slider", "coupled", then "twist",
  "path" (`ValidatePhysicsJointPath`), "pulley"; a cone's zero `Axis` is "axis", a six-DOF's crossed Limited axis "limits";
  equal hinge or slider limits are valid while `LimitFrequency` is above 0. `ReadPhysicsJoint` reads every type (degrees to
  radians, a six-DOF rotation axis's targets too), `WritePhysicsJointBroken` every type; `MakePhysicsJointWorldFrame` gives
  a swing-twist's and six-DOF's normal as the entity's Y axis made perpendicular to its X axis (Gram-Schmidt).
- **Session** (`Scene/PhysicsSystemJoints.cpp`, `PhysicsSystem.h`'s M69 paragraph): plain joints synchronize first in UUID
  order, then the couplings (`SynchronizeCoupling`); kept state: frames for point, swing-twist, cone and six-DOF joints as
  for a hinge; a path's points in its connected body's space and its fraction; a pulley's world fixed points and formed
  length; a coupling's phase, copied after every step (`KeepJointStates`, after the break pass) and before every
  destruction, passed back at every re-creation. A coupling meshes again when its names, ratio or a named joint's frames
  change, when mended, and when `SetPose` places a body of it. Ranks (`RankConstraints`): plain joints in force by UUID,
  then couplings by UUID, then vehicles. The hash's joint part (`AppendJointEntryHash`, one function of each entry with kept
  state): its UUID, then its frames, or its path's point count, points, looping byte and fraction (the world's while in
  force), or its fixed points, a has-formed byte and formed length, or its phase's four floats, two turn counts (int64,
  little-endian) and re-mesh byte. `PhysicsJointReport` appends `Twist`, `Swing`, `Translation`, `Rotation`, `PathPosition`,
  `PathLength`, `Length`, `Error` (degrees where angles).
- **Departures:** a coupling written `Broken` keeps no phase (it meshes where its joints are when mended, decision 3D's
  mend), so its hash part goes while broken; a pulley's anchors are read at each creation and its kept fixed points and
  formed length formed again when its formation (anchors, fixed points, ends) changes.
  The path joint's motor is Jolt's: its spring forms from the body's effective mass at the anchor's path point, rotation
  included, so a far anchor on a light body softens it (the session case anchors 0.2 m from a 0.3 m ball and holds its
  rotation; the skill says so at W69.3).
- **Hashes** (`JointDeterminismTests.cpp`): `CommittedMachinesHash` re-committed `0x578c12c37e30690b` to `0x1ef3d8f52c26e602`
  (the four M37 joints' new fields, at their defaults, enter the scene's canonical JSON; at those defaults the joints' Jolt
  settings are what they were, the W69.1 review's §6); `CommittedMechanismsHash` new, over the sacristy lock, funicular, sluice,
  sling, and (the W69.2 review) a swing-twist bail, a cone pendulum, a six-DOF drawer and a cart on a looping path; both equal
  in Debug and Release.
- **The wave's own review** (a fresh reviewer on the W69.2 diff; 1 major, 4 minor, 5 nits, all fixed): (1, major) a joint
  component swapped for another type in one tick took the new type's settings in place on the old constraint (a distance joint
  became a zero-length rope under a `PointJoint`): every joint in force now compares its formation; case "PhysicsJoints: a
  joint component swapped for another type in one tick is made as the new type". (2) A coupling out of force kept its phase
  and pulled the train back when it returned (a hinge mended after its gear turned, a body placed meanwhile): it is marked to
  mesh again whenever it leaves force but by its own break (which drops the phase); "…returns with it" turns A half a turn
  while B's hinge is broken. (3) A pulley written -1 in play without a formed length hashed no maximum and re-resolved it at a
  body rebuild: it keeps the maximum in force as its formed length; the -1 case's second pair. (4) A path refused by the world
  in its connected body's space (scale, distance from the origin) was reported as "refused": it is "path"; case "PhysicsJoints:
  a path the world refuses in its connected body's space is reported as the path's". (5) Coverage: the swing-twist and six-DOF
  frames (Gram-Schmidt) and a coupling's absent frame; the other new types in the thread-count and committed-hash runs; a
  coupling's ratio written in play ("PhysicsJoints: a coupling's ratio written in play meshes it again where its gears are");
  a swing-twist's motor target written every tick ("PhysicsJoints: a swing-twist's motor target written every tick changes the
  joint in place"). (6 to 10) Mojibake in two comments, stale "four joints" comments and `JointMotorMode`'s descriptions, a
  test helper `static`, `ConstEntity` passed by value, `REQUIRE`s before optional dereferences, and a `MaxLength` in (-1, 0)
  named as `MaxLength`'s fault.
- **Runs** (logs in `bin/Reviews/P14/scratch/M69-builder/logs/`), on the final tree: the Debug and Release `Tests` builds, 0
  warnings (`build-w2-debug9.log`, `build-w2-release3.log`); the joint, registration, validator and built-in component cases
  (`PhysicsWorld: *`, `PhysicsJoints: *`, `PhysicsSystem: *joint*`, `PhysicsSystem: random joints*`, `JointsRegistration: *`,
  `BuiltinComponents: *`, `ProjectValidator: PHYSICS_JOINT_INVALID*`) with `ScriptApi: *` and `DocExamples: *` in Debug, 192 of
  192 (`unit-w2-f.log`), and the joint cases in Release, 184 of 184 (`unit-w2-release2.log`), the committed hashes equal in
  both; the four regression cases alone without their fixes, failing (`unit-w2-proof-unclamped`, `-absolute`, `-floatquat`,
  `-noplace`; the last proves "…a teleported gear re-meshes…" without `SetPose`'s re-mesh); the unfiltered Debug unit suite,
  sharded with `--test-timeout-scale 3` (`unit-w2-debug-full2.log`; only the play-copy case below red); `GenerateDocs.py`
  regenerated (7, then 3 references) and `--check`, `MakeValidationFixtures.py --check`, `Format.py --check` and `Lint.py`
  (0 findings after its 3 were fixed: a one-argument `glm::dquat`, an unused lambda capture, a long Python line) green
  (`gendocs-check-w2b.log`, `fixtures-check-w2.log`, `format-check-w2.log`, `lint-w2b.log`).
- **Red until W69.3, by plan (decision 2):** the feature suite's coverage gates (gate 1: the eight components' fields and the
  four's new fields; gate 1b: the four new enums) and FeatureTest's `Joints.replay` and `CharacterMoves.replay` (their scenes'
  canonical JSON gains the four joints' fields, so the feature, determinism and export suites' replay checks move), and for the
  same reason the unit case "PlaySession: the play copy of each FeatureTest scene keeps its document, load diagnostics and
  state hash" for `Joints.scene` and `CharacterMoves.scene` (their committed documents lack the new fields until regenerated);
  W69.3's scaffolds, `Scaffold.py` regeneration and re-recording turn them green. The feature, determinism and export suites
  are not run at this checkpoint. Also red for the same reasons (the W69.2 review's finding 2): `Scaffold.py --check` and the
  automation case that runs it, `test_scaffolds_reproduce_the_project_byte_for_byte` (FeatureTest not regenerated: its
  `Joints.scene` and `CharacterMoves.scene` lack the four joints' new fields), and the feature suite's gates 2 and 4 (no suite
  reaches the 22 reads, the eight `Entity.<Joint>` properties, `GetComponent`'s eight new names or the new fields' proxies until
  the `Mechanisms` suite); W69.3 turns each green.

## The W69.2 review fixes

The lead's review of `310f299e` (`bin/Reviews/P14/M69-W2-review.md`: 0 blockers, 1 major, 2 minors, 6 nits) is fixed in
W69.3's first commit, listed here apart from the wave:

1. **(major) A coupling taken out of force meshes where its joints are when it returns, on every path but its own break.**
   Two paths kept the old phase: (a) a hinge or slider broken by the physics (`BreakJoints`), whose couplings the world
   destroys with it, and which `WritePhysicsJointBroken` writes without a signal; (b) the coupling's own entity disabled
   (`RemoveLeavingJoints`). Mended or enabled again, the coupling was made from its old phase and pulled the train back by what
   the gears turned meanwhile. `BreakJoints` now marks every coupling naming a broken plain joint to mesh again
   (`Utils::MarkCouplingsToRemesh`), and `RemoveLeavingJoints` marks a disabled coupling's kept phase; a body rebuild
   (`RemoveBodyJoints`) still keeps it. "PhysicsJoints: a coupling whose named joint is not in force is not in force, and
   returns with it" gains (a) B's hinge broken by the physics (its weight against a `BreakForce` of 0.01 N) while A's motor
   turns A a quarter turn, then mended, and (b) `/Mesh` disabled while A turns a quarter turn, then enabled: each `Error` below
   5 degrees; each fails alone without its fix (below).
2. **The red list** above names `Scaffold.py --check`, its automation case and gates 2 and 4.
3. **The missing assertions:** "PhysicsJoints: a joint component is read in the world's units" reads the four M37 joints' new
   fields (soft limits, directions, steps), a cone, a path (points, looping, rotation, friction, motor), a pulley (anchors, fixed
   points, ratio, lengths) and a rack and pinion (names, `MetresPerTurn`, `BreakForce` and no `BreakTorque`), and writes each
   broken; "…each joint that cannot be made gets one PHYSICS_JOINT_INVALID…" adds a pulley whose `MaxLength` is -0.5 (subject
   "pulley", field `MaxLength`), and `ProjectValidator.cpp`'s row names it.
4. **Fresh logs** of `Format.py --check` and `MakeValidationFixtures.py --check` on the final tree (W69.3's runs).
5. **A small scale keeps the swing limits' axes:** `MakePhysicsJointWorldFrame` normalizes the entity's Y axis before
   `Orthonormalize`, whose absolute fallback test otherwise took the least-aligned world axis for a uniform scale of 1e-4 or
   less, swapping `PlaneHalfConeAngle`'s and `NormalHalfConeAngle`'s axes. Fixed rather than refused: such a scale is valid
   content (its axis passes `MinJointAxisLength`). The frame case checks the sheared matrix scaled by 1e-5 (`Normal.y` 1); it
   fails without the fix (below).
6. **`KeepJointStates` after the break pass**, as decision 3D and the ledger say (`BreakJoints` keeps every state before a
   break destroys anything, so the outcome is unchanged).
7. **The ledger's `PhysicsSystem` row** names M69's header-comment paragraph: amended on main by the lead (`c9ed0cc6`).
8. **Comments:** `JointsRegistration.cpp`'s exclusion sentence, one exclusion sentence per M37 header.
9. **`JointDeterminismTests.cpp`'s includes** in order.
- **The lead's note on the path motor:** its softness with a far anchor is a property of the technique, documented in
  `PathJoint.Anchor`'s description (the generated reference), Architecture §9.10 and luau-gameplay's `joints.md`.

## The W69.3 record

W69.3, reads, tools, coverage and documents, on `milestone/m69` (the builder, 2026-12-15), committed with the W69.2 review
fixes above. Decisions 3F to 3L, exact:

- **Reads** (`Scripting/Bindings/Joints.cpp`, 3F): the 22 methods on M37's `JointRead<>`, its `JointReading` appending
  `Twist`, `Swing` (two returns), `Translation`, `Rotation`, `PathPosition`, `PathLength`, `Length` and `Error`; the errors
  M37's. Case "JointBindings: each new joint type reads its readings, force and torque after the last step" (the eight types
  in the coverage fixture every mode runs, the 22 methods counted) and M37's error case extended (a `PathJoint` authored
  broken, a `GearJoint` without physics).
- **`physics.jointInfo`** (3G): `twist`, `swing`, `translation`, `rotation`, `pathPosition`, `length` and `error` appended,
  each 0 outside its type; a coupling's `body` and `connectedBody` are null (it joins two joints, no body of its own; the
  members' descriptions say so). Case "PhysicsMethods: physics.jointInfo reports a gear's error, a pulley's length and a
  six-DOF joint's translation and rotation in play" (also a swing-twist's twist and swings, a cone's angle and a path's
  position); `test_physics.py::test_joint_info_reads_a_gear_and_a_pulley_in_play` (3J).
- **The debug view** (`Scene/JointDebugDraw.{h,cpp}`, 3H): `JointDebugShape` appends `Normal`, `Angle` (a cone's half angle)
  and `Path` (a polyline), `JointDebugPathSegments` 32; the early return checks the twelve components; the lines are absolute
  floats in world space (M68 rebases them at the landing, ADR 0091's ledger). Case "JointDebugDraw: each new joint type draws
  its shape in its state's colour" (an edit scene and a play session: each type's record, its lines' count and colour, the
  cone's rim at its half angle, the six-DOF's third axis, the path's curve and the pulley's rope in play, a refused coupling).
  Departures:
  1. **`PhysicsJointReport` appends `Normal`, `Path`, `PathLooping`, `FixedPoint` and `ConnectedFixedPoint`** (M69's region
     of M70's `PhysicsSystem.h`, ADR 0091's row): in play the view needs a path's kept points (in its connected body's
     space, the session's state) where the connected body is now, a pulley's kept fixed points and a six-DOF's Y axis as the
     connected body holds it, which nothing public gave. `GetJointInfo` fills them while the joint is in force.
  2. **A pulley's rope is one polyline** from its body's point over its two fixed points to the connected point (decision
     3H's two segments and the rope between the fixed points), and draws no line between its two bodies.
  3. **A coupling in play** draws its two points at its two joints' bodies' drawn poses (it has no body of its own).
- **A swing-twist joint's constraint space is its frame** (a departure from decision 3A's "its Y axis Jolt's plane axis",
  found by the reads' case): the world gave Jolt the frame's Y axis as its plane axis, so Jolt's constraint space was (X,
  −Z, Y) and `PlaneHalfConeAngle` limited the swing about the entity's Z axis, `NormalHalfConeAngle` about its Y axis, the
  reverse of the component's descriptions, with the motor target and `GetSwingAngles` in that turned space. The world now
  gives Jolt `Axis × Normal` (the frame's Z) as its plane axis, so Jolt's constraint space is the frame: `PlaneHalfConeAngle`
  limits the swing about the entity's Y axis and `NormalHalfConeAngle` about its Z axis, as the descriptions say, and
  `MotorTargetRotation`, `MotorTargetAngularVelocity` and the readings are the frame's. The W69.1 world case's assertions,
  written in Jolt's constraint space, hold unchanged; `CommittedMechanismsHash` is re-committed `0x0928a2bc786b038c` to
  `0x4baa132557372ab1` (the bucket's 10/50 degree cone now limits the axes its fields name), equal in Debug and Release.
  The six-DOF joint was already in its frame (Jolt's `mAxisX`, `mAxisY`). Decision 3M's frozen "X twist and Y plane axes"
  reads (the W69.3 review's finding 3: "plane axis" means one thing): the entity's X axis is the twist axis;
  `PlaneHalfConeAngle` limits its swing about the entity's Y axis and `NormalHalfConeAngle` about its Z axis; Jolt's plane
  axis is the entity's Z, and Jolt's normal axis (plane × twist) its Y, so a ragdoll mapping Jolt's settings maps
  `mPlaneAxis` to the frame's Z.
- **FeatureTest** (3I; drafted and proven on a scratch copy, then generated here by `Scaffold.py`):
  - `Scaffold/Mechanisms.jsonl` (IdSeed 6601, `Renderer` none) writes `Assets/Scripts/Mechanisms/MechanismController.luau`
    (C turns the crank by a torque while held, W adds the wedge's `FixedJoint` to the lock's last gear where it stands, U
    removes it, F reverses the funicular's drum, G and H turn the sluice's wheel by a torque, P starts the cart),
    `Assets/Scenes/Mechanisms.scene` (bodies are scaled unit meshes with unit colliders, as `Joints.scene`'s; `/Lock`: the
    crank, `Gear0`-`Gear4` on `Mesh0`-`Mesh4` at the five ratios with `VelocitySteps` 20, `Tumbler0`-`Tumbler2` with limits
    ±90 on `TumblerMesh0`-`TumblerMesh2` (ratio −0.2), a static wedge; `/Funicular`: the drum (Velocity motor, target 0
    until F), the car on its slider between stations −1 and +1 m, the `Winch` rack and pinion of 2π·0.3 m, the counterweight
    on a `PulleyJoint` (`MaxLength` −1); `/Sluice`: the wheel (friction holding the gate), the gate on a vertical slider with
    soft limits (20 Hz), the `Rack` (0.2 m a turn, `CollideConnected` true); `/Sling`: crane, hook, spreader, four legs with
    `Foot` children, the stretcher; `/Bail`: a bucket turned so its twist axis is up, on a 30/30 degree `SwingTwistJoint`;
    the `ConeJoint` pendulum; the `SixDofJoint` drawer in a static cabinet; `/Mine/Cart` on a looping four-point path,
    `ToPath`; `/Spares`: sixteen joints authored `Broken` and valid, carrying every field the machines leave at its default
    and every value of `SixDofAxisMode`, `JointSwingType`, `PathJointRotation` and `JointMotorDirection`) and
    `Assets/Tests/Mechanisms/Mechanisms.test.luau`.
  - The `Mechanisms` suite (`Isolation` Case, every mode), eleven cases: the crank turned by a torque sets the tumblers
    through the gear train; a wedge stops the train and the crank, and a second wedge holds the gear where it then stands;
    the funicular makes 20 round trips and stops at both stations within 1 mm (41 trips, the car and the winch's `GetError`
    within 1 mm at every station); the sluice opens and shuts; the stretcher hangs level; the bucket swings within its
    cone and turns freely; the pendulum stays in its cone; the drawer slides on its one free axis; the cart laps its track;
    every new field read and written through its proxy; a new joint not in force has no reading (about 9,000 ticks).
  - `Scaffold/MechanismsReplay.jsonl` (IdSeed 6602): the Editor-only `Assets/Tests/Record/Mechanisms.test.luau` records
    `Assets/Tests/Replays/Mechanisms.replay` (935 ticks: C, W, C, U, F twice, G, H, P), expectations at ticks 60 (wedged),
    110 (freed), 270 (the car at the upper station), 430 (the lower), 620 (the gate open), 810 (shut) and 930 (the cart
    running); without its input every checkpoint differs (the input check).
  - `Scaffolds.json` lists both after the IdSeed 6301 entry; `Suites.jsonl` appends `Mechanisms` and `Record.Mechanisms`.
  - **Moved replays:** `Joints.replay` and `CharacterMoves.replay` take new hashes, recorded again by `Scaffold.py`: M69's
    default fields of the four M37 joints enter their scenes' canonical JSON (the simulation is unchanged at the defaults).
- **Perf** (3K): the part `joints` after `volumetric`; `joints/Mechanisms/tickMs` (budget 1.0 ms) after
  `volumetric/StormUltra/gpuCostMs`: FeatureTest's Mechanisms scene with a 20-gear clock train (`VelocitySteps` 30) driven
  at 20 rad/s, the funicular's drum and the cart started, the median of 20 calls of 30 lockstep ticks (600) in the
  `--renderer none` editor; `test_perf.py`'s case pins the part, the budget, the train and the sampling.
- **Documents** (3L): Architecture §5.3 (the eight rows, the four's new fields, "excludes the eleven other joints"), §9.7,
  §9.10 (the Joints II bullet: types, tuning, the session, the hash, reads and tools, the techniques' behaviours), §9.11,
  §11.5, §13.5, §13.7, §15.5; luau-gameplay's `joints.md` (every type; gears, racks and pulleys; the recipes; the
  techniques' behaviours) and its `SKILL.md` line (284 bytes, was 303); game-building's machines line (530 bytes, was
  534); game-debugging's `PHYSICS_JOINT_INVALID` row; `Docs/Backlog.md` §2 `:118` closed and `:117`'s constraints
  delivered, §6's four joint rows amended. The behaviours of the techniques the suite met, documented as design (ADR 0091
  decision 7): a path joint's torque reading leaves out the position step's turning (a cart a `ToPath` track turns steadily
  reads near 0 N m), a train run into a limit rebounds before it settles, and Jolt's path motor forms its spring from the
  effective mass at the anchor's path point (`PathJoint.Anchor`'s description, §9.10, `joints.md`).
- **Departure, the Backlog's `:117`:** the row stays scheduled for M80's ragdolls, its constraints marked delivered by M69:
  the row's own rule ("the later lander closes the row") and ADR 0091's split (M69 takes `:117`'s constraints, M80 its
  ragdolls) rule over decision 3L's "closed". §1's M69 row takes its landed note at the landing.
- **Review** (a fresh reviewer on the wave's diff, `Docs/ReviewChecklist.md` §0 to §13): 1 blocker, 3 minors, 4 nits, all
  fixed. (1, blocker) The record named FeatureTest regenerated before `Scaffold.py` had run: the commit follows the
  regeneration, its check and the suites (runs below). (2) The runs, the proofs, Perf's measurement and the completion line
  on `:117`. (3) `OnJointBreak`'s and `physics.jointInfo`'s descriptions named M37's four joints (decision 3F): reworded.
  (4) The view's play checks ran at alpha 1 only: the case adds a view at alpha 0.5 (a coupling over gears on a falling frame
  drawn at its joints' bodies' drawn poses, a path held by a falling rail drawn at the rail's) and a swing-twist joint in
  force. (5) Stale comments (`PhysicsJointReport::Axis`, the `PhysicsJointInfo` error, `RegisterJoints`): reworded;
  `PhysicsSystem::GetJointInfo`'s declaration comment, outside M69's region of M70's header, goes to the lead. (6) The
  cone's rim lines worded as drawn. (7) A path joint's read allocates its draw points: said in `PhysicsJointReport`. (8) The
  bail recipe follows the tested bail.
- **The replays.** `Mechanisms.replay`: 935 ticks, `FinalStateHash` `704183d0f81d409a`; `Joints.replay` `72d2f99d6fa9d5a1` to
  `db58bb9e709dff24` and `CharacterMoves.replay` `2d8021afbbd6da91` to `baae619e8f0c94ea`, recorded again by `Scaffold.py`
  (M69's default fields of the four M37 joints in their scenes' canonical JSON); every other replay byte-identical.
- **Runs** (logs in `bin/Reviews/P14/scratch/M69-builder/logs/`), on the final tree: the Debug and Release builds of every
  project, 0 warnings (`build-w3-debug-final4.log`, `build-w3-release-final4.log`); the joint, registration, validator,
  bindings, proxy, debug-draw, `PhysicsMethods`, `ScriptApi` and `DocExamples` cases in Debug, 341 of 341 before the review's
  fixes (`unit-w3-debug-final.log`) and 143 of 143 after them (`unit-w3-debug-final2.log`), and in Release, 241 of 241
  (`unit-w3-release2.log`), the committed hashes equal in both; the regression cases alone without their fixes, failing:
  the review's fix 1(a) (51.8 degrees out of mesh, `unit-w3-proofA-returns2.log`), 1(b) (54.4, `unit-w3-proofB-returns.log`)
  and 5 (`unit-w3-proofA-frame.log`), and the swing-twist frame (the reads' case before the fix, `unit-w3-a.log`), through
  `proof_w3_patch.py` (never committed); the unfiltered Debug unit suite, sharded with `--test-timeout-scale 3`, 6262 of
  6264 (`unit-w3-debug-full.log`: the play-copy case, green after `Scaffold.py`, `unit-w3-playcopy.log`, and `ScriptProxy`'s
  completeness case, whose member list now holds the 22 reads, green in `unit-w3-debug-final2.log`); `Scaffold.py` with the
  Release editor and `Scaffold.py --check` (`scaffold-w3.log`, `scaffold-check-w3.log`); the three replays verified with
  `strictHash` and failing their input check in the Release and Debug editors (`replay-w3-*.log`); the feature suite in
  Debug, the six editor-mode gates green and FeatureTest unchanged (`feature-debug-w3.log`);
  `test_joint_info_reads_a_gear_and_a_pulley_in_play` passed against the Release editor through `unittest`
  (`automation-w3-direct.log`), and Perf.py's `joints` part ran through its own code path in a `--renderer none` Release
  editor (`perf_joints_direct.py`), both outside the GPU queue since neither renders (the lead's answer), on the final code
  (`797a8129`): see "Perf's measurement" below;
  `GenerateDocs.py` (8, 3 and 4 references) and `--check`, `MakeValidationFixtures.py --check`, `Format.py --check` (after
  `Format.py` rewrote two files) and `Lint.py` (0 findings) green (`gendocs-check-w3b.log`, `fixtures-check-w3.log`,
  `format-check-w3b.log`, `lint-w3b.log`); `test_perf.py` alone, 64 tests. Not run here (the gate's): the export suite (the
  `Mechanisms` suite in Release and Dist packages) and the unfiltered determinism suite, and the feature suite in Release (decision 7), left to the gate by `P14-build.md`'s
  rule. The Acceptance's "the `Mechanisms`
  suite passes in … Release and Dist" stays open for the landing gate's export suite (the lead's answer).

- **Perf's measurement** (`joints/Mechanisms/tickMs`, budget 1.0 ms, warning-only), two runs on the final code, each
  direct (outside the GPU queue: `perf_joints_direct.py` calls Perf.py's own `copy_project`, `run_editor` with renderer
  "none" and `Capture.joints`: 20 calls of 30 lockstep ticks after the warm-up) in the Release editor, on a machine at
  100 % CPU with 8 or 9 Editor and Tests processes of the other builders running:
  - median **1.107 ms**, over the budget (mean 1.35, p95 3.40; `perf-joints-w3-direct.log`);
  - median **0.718 ms**, within it (mean 1.13, p95 2.93; `perf-joints-w3-direct2.log`).
  The p95 of about 3 ms in both and the spread between the medians are the other processes' preemption. The logs keep
  each run's summary only (median, mean, p95, max), not its chunks, so the fastest chunk is not recorded. The lead
  re-measures `joints/Mechanisms/tickMs` with Perf.py on the landing tree, the machine otherwise idle; a median over 1.0 ms
  there goes back to M69's owner before the gate.

## The W69.3 review fixes

The lead's review of `3dd43697` (`bin/Reviews/P14/M69-W3-review.md`: 0 blockers, 0 majors, 1 minor, 6 nits), fixed in one
follow-up commit with the wave's last runs:

1. **(minor) The unit cases that read FeatureTest's files ran before `Scaffold.py` wrote it:** the unfiltered Debug unit
   suite runs again after the last edit (below).
2. **`PhysicsSystem::GetJointInfo`'s declaration comment** names every joint it reads (M69's region by the ledger's
   `1adc67d5`).
3. **"Plane axis" means one thing:** the registration's two descriptions, `SwingTwistJointComponent.h`, `joints.md`,
   Architecture §5.3, the world case's comment and the record's reading of 3M say: X is the twist axis;
   `PlaneHalfConeAngle` limits the swing about the entity's Y axis and `NormalHalfConeAngle` about its Z axis; Jolt's plane
   axis is the entity's Z.
4. **A coupling waiting for a broken joint draws orange, not crimson:** in play, a coupling whose plan is creatable and
   whose own `Broken` is false is drawn `Broken` while a joint it names is `Broken` (it is out of force without a
   diagnostic); the legend (`JointDebugDraw.h`), game-debugging's `SKILL.md` and Architecture (the colliders' overlay, §9.10)
   say so. "JointDebugDraw: each new joint type draws its shape in its state's colour" breaks `/First` and checks `/Mesh`;
   it fails without the fix (`Refused` for `Broken`, `unit-w3r-proofC.log`).
5. **The ledger's rows:** amended on main by the lead (`b5e05e8f`).
6. **The ADR:** decision 1's row, 3L and 4.1 say `:117`'s constraints are delivered and the row stays for M80's ragdolls;
   the record names the feature suite in Release as the gate's.
7. **`test_perf.py`** runs whole on the final tree with a log (`test-perf-w3r.log`, 64 tests).

## Before milestone completion

- [x] W69.1 committed; [x] the lead's review pass taken and every finding fixed (in W69.2's commit).
- [x] W69.2 committed, with `CommittedMachinesHash` re-committed and its reason; [x] the lead's review pass taken and every finding fixed (in W69.3's commit).
- [x] W69.3 committed, with Perf's measurement; [x] the lead's review pass taken and every finding fixed (`797a8129`).
- [x] The landing: phase 14's batch, M69 fifth in ADR 0091's train, reviewed in the merge review; its appends after M68's; its joint state in M71's per-entity appender; the merge review's findings fixed; M70's `CI.py --require-clang-cl` green from the landing worktree; main fast-forwarded and pushed (ADR 0091, "The phase 14 gate").
- [x] Architecture, the Roadmap, the skills, the Backlog (§1 at the landing, §2 `:118` closed and `:117`'s constraints delivered, §6 `:514-517` amended) and the generated references describe what landed.
- [ ] N02's and U01 item 7's "How the game will check it" met in the cases, suite, replay and metric above, and reported to the Ninth Bell and Updraft sessions through the product owner, with corrections 1 to 8.
