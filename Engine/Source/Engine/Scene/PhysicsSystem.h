#pragma once

#include "Engine/Core/Aabb.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/Time.h"
#include "Engine/Core/UUID.h"
#include "Engine/Physics/CharacterController.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/PhysicsRope.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/PhysicsStateSink.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The play session's physics (Architecture §9.2 to §9.6, §5.7 steps 5 to 8): the bridge between a runtime scene and its
// PhysicsWorld. It creates, rebuilds and removes bodies and characters from the scene's components under the composition
// rules (PhysicsComposition.h), keeps them in step with the scene around each PhysicsWorld::Step, turns the world's raw
// contacts into sorted per-entity events, answers the scene-level queries of scripts and automation, and reports what
// cannot be simulated as diagnostics, never asserts (§9.1).
//
// The step (§5.7; PlaySession calls each hook in its phase, in Play and Simulate alike):
//   - PreStep (step 5, right after TransformSystem::Update, so world matrices hold every Transform write made earlier in
//     the tick), in canonical order of the owners:
//       1. Rebuilds (§9.2: EnTT signals and the scene's structure mark owners dirty; bodies are created in canonical order,
//          so component order never matters; M65, Docs/Decisions/0087-m65-island-streaming.md decisions 3A and 3B: a mark
//          whose entity's composition inputs hold their bits, and a toggle whose subtree's effective state is as it was,
//          compose nothing, and what does compose is composed by units, the subtrees it can alter, unless the whole scene
//          must be: §9.2 "Marks and units"). A body or character is created, rebuilt or removed when, since the last
//          PreStep: its owner's RigidBody or CharacterController changed, was added or removed; one of its colliders (its
//          own or a gathered one) changed, was added or removed; the hierarchy changed above or below a collider (a
//          reparent moves colliders into or out of a compound); the world scale of the owner or of a gathered collider's
//          entity changed (scale is baked into shapes); the MeshRenderer.Mesh of an entity whose MeshCollider has no Mesh
//          changed; a collider's mesh got a new asset version (a hot reload, §7.5); a TerrainCollider's Terrain changed or
//          its Heightfield got a new asset version (M26: terrain.edit, a reimport; Docs/Decisions/0037-m26-contract.md
//          decision 21); an entity became effectively enabled; or a gathered collider moved relative to its body. A
//          rebuild caused by colliders alone (their components, the hierarchy, scales, meshes, moves) that leaves the
//          body's motion type and sensor flag as they were replaces its shape in place (PhysicsWorld::SetShape: handle,
//          pose, velocities and Jolt's contact bookkeeping kept); any other rebuild (a RigidBody or CharacterController
//          change) destroys the body and creates it again with its current linear and angular velocity. The RigidBody's
//          Initial* velocities apply only to a Dynamic body created for an owner that had none (session start, a new
//          component or entity, a re-enabled entity); a Kinematic body follows its Transform. An entity that became
//          disabled or is pending destruction keeps the body it has until FlushDestroyed (step 8), which closes its
//          pairs, and gets none created; PreStep never removes it.
//       2. Pairs across rebuilds. Active pairs are keyed by the two owners' UUIDs and their kind (collision or trigger),
//          never by body handle. When PreStep destroys a body (a rebuild, or a removal: the RigidBody or the last collider
//          removed, a body refused after an edit), each active pair of that owner loses its sub-shape counts and becomes
//          unconfirmed, and PreStep wakes the partners (sensors never sleep), so the step reports every contact that
//          still touches. At that tick's PostStep, an unconfirmed pair that a contact re-established stays active without
//          a new enter; one that none re-established ends with a synthesized exit, dispatched with that PostStep's events
//          in their sorted order.
//       3. Kinematic bodies (Static sensor RigidBodies included) and implicit sensor bodies MoveKinematic to their
//          entity's world pose over the fixed delta, with the velocities that carry resting bodies (§9.3); one whose
//          entity carries InterpolationResetTag (teleported in steps 1 to 4 of this tick: Teleport,
//          PlaySession::MarkTeleported) is placed with PhysicsWorld::SetPose instead, at rest, so a teleport never flings
//          what rests on it.
//       4. Teleports (§9.3 "Transform write in OnFixedUpdate teleports the body in the same tick"), compared bit for bit
//          against values the engine wrote, so a body at rest is never teleported by its own write-back: a Dynamic body
//          when its owner's local TransformComponent Translation or Rotation differs from what PostStep last wrote there
//          (or what the body was created from), so a moving parent never drags it (PHYSICS_DYNAMIC_UNDER_MOVING_PARENT);
//          a Static body when its owner's world matrix differs from the one it was created or last teleported at; a
//          character as a Dynamic body, moved with CharacterController::SetPose. A teleported body keeps its velocity
//          unless it was set too; a Dynamic one is woken, and a Static one wakes the bodies around its old and new place.
//          A pose that is not IsPlaceablePhysicsPose (a Transform written beyond MaxPhysicsCoordinate) is not applied:
//          the entity's local Translation and Rotation go back to the body's (the values PostStep last wrote, or those
//          the body was placed from; a Kinematic body's current pose, where it then stops).
//       4b. M44: vehicles (the M44 paragraph) take their driver input, in canonical order of their entities.
//       4c. M47 (Docs/Decisions/0065-m47-water.md decision 3; Scene/PhysicsSystemBuoyancy.cpp; after M44's 4b at the merge):
//          buoyancy. Every effectively enabled Buoyancy, in canonical order of the owners, whose owner holds a created
//          Dynamic body that can translate takes per collider the plane of its water's surface (Scene/WaterQueries.h: the
//          Buoyancy's Water, a Rectangle's only within its volume, else the water that holds the collider's world bounds'
//          centre) at the tick's world time (SimStep::Time, held by the world pause), and PhysicsWorld::ApplyBuoyancy floats
//          the body with the density of the named water, else of the first collider's water in collider order. A named Water
//          that is effectively disabled holds no point: every plane is out of water and the body falls, unreported. Any other
//          Buoyancy is skipped and reported once (PHYSICS_BUOYANCY_INVALID, a Warning, on the component and field
//          project.validate names: Buoyancy.Water, RigidBody.Type, RigidBody.LockTranslation, else Buoyancy). A body whose
//          planes and settings (the density, BuoyancyScale and drags) are bit-identical to its last tick's may sleep and is
//          skipped while asleep, keeping its last report; one whose planes changed (waves, a tide, a WaveScale write) or whose
//          settings changed (a BuoyancyScale or drag write, its water's Density) is woken first, and so is one a grounded
//          character stood on in its last update (phase 8's landing: item 5's ground push would wake it after this item, for a
//          step without buoyancy), so a ridden body stays awake. The planes are runtime state, never hashed, and a scene
//          without a Buoyancy runs nothing. M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3E): each
//          application records the body's float capacity (PhysicsWorld::ApplyBuoyancy), which item 5's characters read
//          (the water holds a light body that could float them); a body the last tick applied and this one does not (its
//          Buoyancy removed or disabled, skipped as invalid, the scene without any) takes one application on no plane,
//          which submerges nothing, applies no impulse and clears it.
//       5. Characters run CharacterController::Update with the velocity of their last MoveCharacter, which it consumes,
//          and (M48, Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3) that call's
//          CharacterMoveMode, consumed with it: Walk when the tick made no call.
//     M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 3): between items 1-2 and 3, the collider surfaces. A
//     ColliderSurface's signals mark its entity (never a composition mark, so a surface write never recomposes the scene), and
//     PreStep sends the surfaces of every body holding a marked collider (PhysicsWorld::SetColliderSurfaces, the velocity
//     turned into the body's axes); a body created or whose shape is replaced gets its surfaces at once. A write in the fixed
//     step is in force at that tick's PreStep, one in the frame phase at the next tick's (§9.2).
//   - Step (step 6): PhysicsWorld::Step(fixedDelta, max(1, ceil(60 / FixedHz))).
//   - PostStep (step 7): Dynamic bodies that are active or have a parent write their world pose back as their entity's
//     local Transform (through the parent's current inverse, so the entity stays where the body is even when the parent
//     moved), and characters theirs, each character riding first (M55, Docs/Decisions/0075-m55-riding-and-seating.md
//     decision 3C: CharacterController::Ride moves it with the body its update rode, so the entity shows the ridden pose and
//     the ride never reads as a teleport), visiting bodies in canonical order, never in Jolt's active-body order; then the
//     contacts are drained, mapped to owners, collapsed into body-pair begin and end events with a per-pair reference
//     count of sub-shape contacts (net over the step's records: a pair whose count rises from zero enters, once it holds a
//     touching contact (the M20 paragraph), one whose count falls to zero exits), sorted by PhysicsEventOrderKey, and
//     dispatched (§9.4 steps 1 to 4, PhysicsEvent, IPhysicsEventListener). Sleeping never ends a pair: a Removed record
//     for a contact whose bodies fell asleep leaves it dormant (it still counts), and a dormant contact is dropped only
//     after a step that began with one of its bodies awake and did not report it again.
//   - FlushDestroyed (step 8, and the frame phase's destroy flush, before Scene::FlushPendingDestroys and after the
//     scripts' OnDestroy): every active pair involving an entity marked for destruction (PendingDestroyTag) or effectively
//     disabled is closed, each surviving side that received the pair's enter getting a synthesized exit (§9.4 "Exit on
//     destroy, disable and character contacts"), dispatched in sorted order; then those entities' bodies and characters
//     are removed (a re-enabled entity gets its body back at the next PreStep or SynchronizeBodies). The listener may
//     destroy or disable more entities during that dispatch, so the flush repeats its close, dispatch and remove pass
//     until a pass finds nothing left to do; each entity is handled once, which bounds the passes by the entity count
//     (M13's OnDestroy for entities destroyed there joins the same loop). When it returns, no entity pending destruction
//     or disabled has a body, a character or an active pair.
//
// M20 (Docs/Decisions/0031-m20-contract.md decisions 2 and 3):
//   - The pending enter (W-P03). A contact that Jolt added without touching (ContactEvent::Touching false: a speculative
//     contact, Physics/ContactBuffer.h) counts for its pair's lifetime but cannot start it: a pair enters at the first
//     PostStep after which it holds a touching contact (an Added record that touches, or a Touched record), its enter's
//     contact being the first of its touching contacts of that step by the same total order as today. A pair whose
//     contacts all end before one touched reports nothing, neither enter nor exit; an entered pair exits when its last
//     contact, touching or not, ends. The rule runs inside PostStep; it adds no PlaySessionPhase.
//   - Collider events (W-P01). A scripted gathered collider, an entity whose Script component names a script (Script
//     version 1: a valid Script handle; version 2: a slot with a script, decision 17) and whose solid colliders are
//     gathered into another owner's body (a RigidBody's compound or an implicit static body's tree; it is in the body's
//     PhysicsBodyEntry::Colliders and is not the body's owner), receives events of its own. The system reads the component
//     alone, never the script or a VM, so a Simulate session decides the same way. A collider pair, keyed by
//     (the collider entity, the partner's body owner, kind), counts only the contacts of the collider's own sub-shapes and
//     follows every body-pair rule (the pending enter, dormant contacts, rebuilds and unconfirmed pairs, the drop rules,
//     synthesized exits at the destroy and disable flushes of either side) with the collider entity as its only receiving
//     side: PhysicsEvent::Self is the collider entity, SelfBody its body's owner, Other the partner's body owner, and the
//     contact names the collider itself and the partner's collider of the first sub-shape pair, its normal pointing from
//     the collider's body towards the partner. The partner and the body's owner keep their body-pair events unchanged. A
//     collider that stops being a scripted gathered collider (its Script component removed or naming no script any more, a
//     RigidBody of its own, moved out of the body) ends its collider pairs at the next PostStep with synthesized exits, and
//     one that becomes one while touching enters at the next PostStep. A collider pair is a collision or a trigger pair as
//     its body pair is, and it counts the sub-shape contacts Jolt reports: Jolt's manifold reduction merges a body pair's
//     contacts whose normals agree into the manifold of the first sub-shape pair it found, so of two coplanar pieces under
//     one body, only that one counts the merged contact.
//   - Order. Pair events are sorted by PhysicsEventOrderKey (Low owner, High owner, type, receiving collider); a body
//     event's key has the null collider, so body events keep their relative order and a scene without scripted gathered
//     colliders dispatches exactly as before. M21's 2D world and M26's height fields dispatch with the same key.
//
// M37 (Docs/Decisions/0054-m37-joints.md; Architecture §9.10; the work in Scene/PhysicsSystemJoints.cpp): joints.
//   - Synchronization. After the bodies of every rebuild, and in PreStep and SynchronizeBodies whenever a joint component
//     changed or a body was created or removed, the joints are brought in step with ComposePhysicsJoints (Scene/
//     PhysicsJoints.h) in canonical order of their entities: a joint whose plan is creatable, whose component is not Broken
//     and whose two bodies exist is created (PhysicsWorld::CreateJoint) or, when it lives already, has its settings applied
//     in place (PhysicsWorld::SetJointSettings, waking its bodies); any other is not in force. A joint whose entity or end
//     is leaving play (pending destruction or disabled) keeps what it has until FlushDestroyed, and a reason its plan has
//     then is raised after the flush, which composes the plans again. The plan is composed again
//     only when the bodies were rebuilt, a joint component was added or removed, or a changed joint's type, ConnectedBody,
//     Anchor, Axis, ConnectedAnchor or limits differ from what the last plan read, so a script writing a motor target every
//     tick changes the live joint and composes nothing. Its PHYSICS_JOINT_INVALID diagnostics are raised as the body
//     composition's are. Every joint in force gets its entity's rank in UUID order as its solver priority, refreshed
//     whenever the joints in force change.
//   - Kept frames. A hinge's, slider's or fixed joint's two frames are formed when it is first created, from the poses of
//     that moment (PhysicsJoints.h's MakePhysicsJointWorldFrame, expressed in each body's space relative to its origin),
//     and kept once the creation succeeds: a body created again (a RigidBody change, a re-enabled entity, a refusal undone) gets its joints back at
//     the same frames, so a door that swung keeps its zero and its limits. They are formed again when the joint's type,
//     ConnectedBody, Anchor or Axis, the bodies its ends resolve to, or the entities between its entity and its body
//     change. A distance joint keeps nothing: its two anchors are read from the scene at every creation, and it is made
//     again when the same fields or its ConnectedAnchor change. Frames are dropped with the joint component or its entity.
//   - Bodies first. RemoveBody destroys the body's joints before the body (the world would too), on every removal path: a
//     RigidBody change, a refusal, the disable and destroy flushes and the session's end.
//   - Breaking. At the start of PostStep, every joint in force with a BreakForce or BreakTorque compares its force and
//     torque of the last collision step (PhysicsWorld::GetJointState) with them, in UUID order; one over either is removed
//     (its bodies woken), Broken is written into its component (scene data, so hashed), and its PhysicsJointBreak is
//     dispatched (IPhysicsEventListener::OnPhysicsJointBreak) after that PostStep's pair events. A Broken joint is never
//     created; Broken written false mends it at the next synchronization, at its kept frames.
//   - FlushDestroyed removes the joints of entities that left play: a destroyed entity's joint and frames go; a disabled
//     one's joint goes and its frames stay for its return.
//   - M69 (Docs/Decisions/0093-m69-joints-ii.md decisions 3D and 3E): the twelve joint components. Point, swing-twist, cone
//     and six-DOF joints keep frames as a hinge does; a path joint keeps its path in its connected body's space and the
//     fraction its body rides at (it attaches at the path point nearest its anchor at every creation); a pulley keeps its two
//     world fixed points and, for a MaxLength of -1, the length it was formed at, and reads its anchors at each creation as a
//     distance joint does. A coupling (GearJoint, RackAndPinionJoint) is synchronized after every plain joint, in UUID order:
//     it is in force while both joints it names are, made with its kept phase (copied from the world after every step and
//     before every destruction, so a body made again keeps the train's phase and its counted turns), and meshes again where
//     its joints are when its names, its ratio or a named joint's frames change, when it is mended, and (the world's
//     PhysicsWorld::SetPose) when a body of it is placed. Priorities: the plain joints in force by UUID rank, then the
//     couplings by UUID rank, then the vehicles. The hash's joint part is one function of each entry with kept state
//     (State::AppendJointEntryHash): its UUID, then its kept frames, path and fraction, fixed points and formed length, or
//     phase.
//
// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3; Architecture §9.11; the work in Scene/PhysicsSystemVehicles.cpp):
// wheeled vehicles.
//   - Synchronization. After the bodies and joints of every rebuild, and in PreStep and SynchronizeBodies whenever a vehicle
//     component changed or a body was created or removed, the vehicles are brought in step with ComposePhysicsVehicles (Scene/
//     PhysicsVehicles.h): a vehicle whose plan is creatable and whose body exists is created (PhysicsWorld::CreateVehicle) or,
//     when it lives on the same body with the same wheels, wheel fields, cast and anti-roll bars' wheels, has its engine,
//     transmission, differentials, bar stiffness and MaxPitchRollAngle applied in place (PhysicsWorld::SetVehicleSettings,
//     keeping its motion); a change of a wheel's field, the wheel set, the cast or the bars' wheels (a bar added, removed or
//     moved: Jolt keeps a wheel's last anti-roll impulse while no bar covers it), or its body made again, makes it again on
//     the body, carrying over its RPM, gear, clutch and each kept wheel's spin and angle (PhysicsWorld::RestoreVehicleMotion,
//     by wheel entity). Any other is not in force. The two components' signals mark the vehicles, never the bodies, and the plan is
//     composed again only when the bodies were rebuilt, a vehicle component was added or removed, a VehicleWheel changed, or
//     a WheeledVehicle's fields beyond its driver input differ from what the last plan read, so a script writing Throttle
//     every tick composes nothing. Its PHYSICS_VEHICLE_INVALID diagnostics are raised as the body composition's are, and a
//     description the world refuses raises one with Subject "refused". A vehicle whose entity or one of whose wheels is
//     leaving play keeps what it has until FlushDestroyed, and a reason its plan has then is raised after the flush.
//   - Kept frames. Each wheel's neutral frame (its centre, up and forward in the body's space, Scene/PhysicsVehicles.h's
//     PhysicsVehicleWheelFrame, the vehicle's world scale included) is formed from the scene's transforms when its vehicle is
//     first created with it, and kept once the creation succeeds, so a vehicle made again mid-play (a RigidBody change, a
//     re-enabled entity, a wheel added) gets each kept wheel back where it was authored, although the engine has since written
//     the wheels' Transforms. A frame lasts the session while its wheel belongs to that vehicle (the nearest WheeledVehicle
//     above it): through a reparent below the vehicle, its VehicleWheel or the vehicle's WheeledVehicle removed and added back,
//     and the wheel disabled; the vehicle's entry, not in force, keeps the frames while its WheeledVehicle is away. A frame
//     goes when its wheel's entity is destroyed or another vehicle holds the wheel, and all of them when the vehicle's entity is
//     destroyed. A frame is never formed again from a Transform the engine wrote: a wheel's authored local pose is kept when
//     its first frame is, and a frame formed for it later (it joins another vehicle) comes from that pose under its chain then.
//     The authored poses are hashed after the vehicles.
//   - Driver input (PreStep item 4b, after the kinematic moves, teleports and wakes and before the characters): each vehicle
//     in force, in canonical order, takes its WheeledVehicle's Throttle, Steering, Brake, HandBrake, Gear and Clutch
//     (PhysicsWorld::SetVehicleInput); a sleeping body wakes when Throttle is not 0 or the input differs from the last one
//     applied, since Jolt keeps a vehicle awake only while its wheels spin. Simulate runs no script, so a vehicle keeps its
//     authored input.
//   - Wheel poses (PostStep, after the write-back and before the pair events): each wheel entity of a vehicle in force gets
//     its wheel's pose (suspension, steer and spin; PhysicsVehicleWheelState::LocalPose) as its local Translation and
//     Rotation, through the chain of local matrices below the vehicle's entity (its world scale included), written directly and
//     only when they differ bit for bit, each write marked (M43's Scene::MarkTransformWritten), so collision callbacks see the
//     wheels placed and render interpolation draws them in the rendered pose. A wheel's Scale stays its own.
//   - Bodies first. RemoveBody destroys the body's vehicle before its joints and the body (the world would too), on every
//     removal path: a RigidBody change, a refusal, the disable and destroy flushes and the session's end. FlushDestroyed
//     removes the vehicles of entities that left play: a destroyed entity's vehicle and frames go; a disabled one's vehicle
//     goes and its frames stay for its return.
//   - Priorities. Every joint in force solves at its entity's rank in UUID order among the joints, and every vehicle in force
//     after them at its entity's rank among the vehicles, so no two constraints share a priority; both are refreshed whenever
//     either set in force changes.
//
// M49 (Docs/Decisions/0068-m49-scatter.md decision 3G; Architecture §9.13; the work in Scene/PhysicsSystemFoliage.cpp): the
// foliage bodies.
//   - Bodies. Every Foliage whose entity is effectively enabled and whose Instances load gets one Static body per 32 m cell of
//     its instances holding a collider (PhysicsComposition.h's foliage colliders, PhysicsBodyOrigin::Foliage), at its
//     entity's world pose, on its CollisionLayer (an unknown name: layer 0 with PHYSICS_UNKNOWN_LAYER) with its Friction and
//     Restitution. They are made after every composed body, in canonical order of the Foliage entities and then cell order,
//     each Foliage's as one batch (PhysicsWorld::CreateBodies, all or none), and kept apart from the composition's bodies:
//     physics.bodyInfo of a Foliage's entity reports its composed body, never a cell's. A Foliage whose bodies do not all
//     fit MaxBodies beside the bodies the world holds makes none and reports PHYSICS_LIMIT_EXCEEDED (Subject "bodies") on its
//     entity, and is made again at each synchronization at which they fit, in canonical order; bodies composed later in a
//     session that the world refuses follow MaxBodies' first-come rule, as every body does. One whose instances do not load
//     or whose cell shape is refused makes none and reports PHYSICS_INVALID_SHAPE.
//   - Synchronization. After the vehicles of every rebuild, in SynchronizeBodies whenever it runs (a component, joint,
//     vehicle or Foliage change), and in PreStep: each visits every Foliage when one changed or the scene's structure revision
//     or the asset manager's version revision moved, and otherwise the Foliage refused for MaxBodies whose bodies now fit and,
//     in PreStep, the Foliage entities whose world matrix changed. A visited Foliage is compared with what its bodies were
//     made of (its Instances and their version, its layers' collider fields and a Mesh collider's mesh version, its layer,
//     material and world scale): a difference makes them again (a new version of the instances at the next tick, as a mesh
//     collider's mesh rebuilds), and a world matrix that alone changed teleports them, as an implicit static body's write
//     does. A Foliage's signals mark the foliage bodies, never the composed ones. A Foliage whose entity is leaving play keeps
//     its bodies until FlushDestroyed, which closes their pairs and removes them. The visits count in
//     Scene::AddEntitiesVisited; a visit of every Foliage that an asset event alone caused counts what the pass without it
//     would have visited, so the count is a rendering session's and a headless one's alike (M43's rule).
//   - Hits and contacts. A ray, a cast, an overlap, a contact and a character's ground on a foliage body name the Foliage's
//     entity as both Entity and Body (the collider and the body owner).
//   - The state hash's foliage part, after the vehicle part: per Foliage entity in canonical order, each body in cell order,
//     its owner, cell and pose. The block's early return also requires no foliage body, so a scene without Foliage hashes
//     as before.
//
// M70 (Docs/Decisions/0094-m70-ropes.md decisions 3E to 3I; Architecture §9.14; the work in Scene/PhysicsSystemRopes.cpp): ropes.
//   - Synchronization. After the foliage bodies of every rebuild, and in PreStep and SynchronizeBodies whenever a Rope changed or
//     a body was created or removed, the ropes are brought in step with ComposePhysicsRopes (Scene/PhysicsRopes.h) in UUID order
//     of their entities: a rope whose plan is creatable and whose start's body exists is created (PhysicsWorld::CreateRope, its
//     cable the catenary) or, when it lives, has its settings applied in place (SetRopeSettings: the length, the winch, the
//     material) and its ends re-targeted (SetRopeStart, SetRopeEnd); any other is not in force (its rope destroyed). The Rope's
//     signals mark the ropes, never the bodies, and the plan is composed again only when the bodies were rebuilt, a Rope was
//     added or removed, or a changed rope's ConnectedBody or Length rule (Length within [MinLength, MaxLength]) differs from what
//     the last plan read, so a per-tick WinchSpeed or Length write within its range composes nothing. Its PHYSICS_ROPE_INVALID
//     diagnostics are raised as the body composition's are, a description or change the world refuses raises one with Subject
//     "refused", and an unknown CollisionLayer raises PHYSICS_UNKNOWN_LAYER (layer 0). The anchors are formed in their bodies'
//     spaces (the Anchor through the rope entity's world matrix, the ConnectedAnchor through ConnectedBody's, scale baked in)
//     when a rope is created or an end re-targeted, and kept while the Anchor, ConnectedAnchor, ConnectedBody, the resolved
//     bodies and the entities between the rope and its body hold: a body created again (a RigidBody change, a refusal undone)
//     keeps its ropes, the world re-targeting the freed end to the new body at the same place, so the cable, its length and its
//     winch speed are kept (its wraps are found again at the next step).
//   - Ends. The end is held while Attached is true, Broken false and its end resolves (a world point, or a present body); a
//     connected entity leaving play (destroyed, disabled, its island unloaded) frees it at the flush that removes its body, with
//     no diagnostic and no break, and its return attaches it again. Attaching never yanks: a path longer than Length writes
//     Length (at most MaxLength) into the component (the attach rule, decision 3E), as a runtime system writes its scene.
//   - PreStep's item 4d (after 4c's buoyancy, before 5's characters): each rope in force, in canonical order of the ropes'
//     entities, runs its winch (PhysicsWorld::StepRopeWinch: the speed ramps to WinchSpeed, stops at MinLength and MaxLength,
//     and stalls reeling in while the start's tension exceeds WinchMaxForce), writing the new Length into its component when it
//     moved, then takes the air at each cable point (SetRopeAir): the air source's (SetAirSource) at the tick's world time, at the
//     cable anchor plus the point in double, else the scene's Wind (SampleWind of FindSceneWind), zero without one.
//   - The world's Step places the rope wraps' nodes before Jolt's update and solves the capstans and the cables after it
//     (PhysicsWorld.h's ropes section).
//   - PostStep. After the joints' breaks, every rope in force with a BreakForce whose world step let go of its end (PhysicsRopeState
//     ::Broke) writes Broken true into its component and records a PhysicsRopeBreak, dispatched
//     (IPhysicsEventListener::OnPhysicsRopeBreak) after the joint breaks; the cable hangs from its start. Broken written false
//     attaches it again under the attach rule; written true lets go without a break. Then each rope entity's RopeStateComponent is
//     written (its cable anchor, this step's and the last step's cable, its ends' bodies and anchors), and removed from one whose
//     rope is not in force.
//   - Hash (decision 3G). AppendStateHash's rope part follows its foliage part: for every rope in force in canonical
//     order of its entity, the entity's UUID, the bits of its kept start and end anchors, and the world's rope state
//     (PhysicsWorld::AppendRopeState: the winch's speed, the attachment, the sleep state, the cable's anchor, points,
//     previous points, velocities and air, its material, the wraps' runs, spans and nodes, and the impulses pending on
//     bodies); nothing without one, so a scene without ropes hashes as before. At the landing the part is one per-owner
//     appender over M71's PhysicsStateSink (State::AppendRopePart), which AppendEntityState calls too: a Full
//     fingerprint takes the whole part but the entity's id, a Pose one only the cable's anchor and points.
//   - Priorities. Every rope in force solves at its entity's rank in UUID order after the joints and the vehicles (decision 3F),
//     refreshed whenever a set in force changes; the world solves cables and rope pairs in that order.
//   - FlushDestroyed removes the ropes of entities that left play (their RopeStateComponent with them); a rope whose end's body
//     goes keeps its cable and hangs free.
//   - In-place mass (decision 3H). A Dynamic body whose rebuild changes its RigidBody.Mass or MassProperties alone (its motion
//     type, sensor flag and every other setting as they were) keeps its body: PhysicsWorld::SetBodyMass applies the new mass in
//     place, keeping the handle, velocities, contacts, joints, vehicle and ropes; a refusal takes the body-again path (the body
//     made again and refused with its diagnostic).
//
// Determinism (§9.1): bodies, characters, write-back, events and the state hash all follow canonical order or UUID order;
// nothing iterates an unordered container to produce output; results do not depend on the worker thread count.
//
// Threading: main thread only (§4.11). Not copyable or movable. The system reads and writes its scene directly (a runtime
// system, §5.1), so its writes do not count in the scene's revision.
//
// Frozen by the M11 contract (Docs/Decisions/0014-m11-decisions.md decisions 11 to 13); M20, which owns the contact path in
// phase 1, extends it (the M20 paragraph above; Docs/Decisions/0031-m20-contract.md); M36 adds the collider surfaces (the
// step's M36 paragraph), PhysicsCharacterState's GroundCollider, IsSqueezed and SqueezedBy, PhysicsSurfaceInfo and GetSurface
// (Docs/Decisions/0053-m36-contact-surfaces.md decisions 3 to 5 and 12), M37 appends its joints (the M37 paragraph
// above), M44 appends PhysicsBodyReport::CenterOfMass and its vehicles (the M44 paragraph above; Docs/Decisions/
// 0062-m44-wheeled-vehicles.md decision 3), M47 appends PhysicsBodyReport::Buoyancy and item 4c (Docs/Decisions/
// 0065-m47-water.md decision 3), and M48 adds MoveCharacter's mode and PhysicsCharacterState's LastMove
// (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3), M49 appends its foliage bodies
// (the M49 paragraph above; Docs/Decisions/0068-m49-scatter.md decision 3G), M55 adds the ride in PostStep's write-back,
// PhysicsCharacterState's RideBody and AirMomentum, item 4c's float capacities and OverlapCapsule
// (Docs/Decisions/0075-m55-riding-and-seating.md decisions 3C to 3E), and M54 appends the terrain layers' surfaces:
// PhysicsCharacterState::GroundLayer, PhysicsSurfaceInfo's Layer and Name, PhysicsVehicleWheelReport::Layer, GetSurface's
// point and GetTerrainLayerSurface (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H), and M72 appends
// PhysicsOcclusionHit and CastOcclusion (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3F),
// each reviewed as a change to a frozen interface. M70 appends its ropes (the M70 paragraph above: PhysicsRopeBreak,
// PhysicsRopeReport, the listener's OnPhysicsRopeBreak, IPhysicsAirSource, SetAirSource, GetRopeInfo and
// GetLastRopeBreaks; Docs/Decisions/0094-m70-ropes.md decisions 3F to 3I), a reviewed change to a frozen interface.

namespace Engine {

	class AssetManager;
	class Scene;
	class XXH64Hasher;

	// What a system is created with. The play session fills it from its specification.
	struct PhysicsSystemSpecification
	{
		// Required, outliving the system (a documented back-reference, §4.7): the play session's runtime scene.
		Scene* RuntimeScene = nullptr;
		// The project's PhysicsSettings (§6.1), copied member by member (Scene does not include Project, §3).
		glm::vec3 Gravity = glm::vec3(0.0f, -9.81f, 0.0f);
		std::vector<std::string> Layers = { std::string(DefaultPhysicsLayerName) };
		std::vector<std::vector<std::string>> Collisions = { { std::string(DefaultPhysicsLayerName), std::string(DefaultPhysicsLayerName) } };
		// Simulation.FixedHz (>= 1): the collision steps of each world step.
		uint32_t FixedHz = 60;
		// The session's asset manager, outliving the system: MeshCollider meshes and (M26) the heightfields of
		// TerrainColliders' Terrains. Null makes every mesh and terrain collider a PHYSICS_INVALID_SHAPE diagnostic.
		AssetManager* Assets = nullptr;
		// The world's capacities (§9.1 defaults; tests lower them).
		PhysicsWorldLimits Limits{};
	};

	// The four callbacks of §9.4.
	enum class PhysicsEventType : uint8_t
	{
		CollisionEnter,
		CollisionExit,
		TriggerEnter,
		TriggerExit
	};

	// The contact of an event, from the receiving entity's side (§9.4: contact = {Point, Normal, RelativeSpeed, Collider,
	// OtherCollider}). Collider and OtherCollider are the collider entities of the first sub-shape pair that touched,
	// resolved through the sub-shape user data (§9.2); they differ from the body owners for compounds. Point, Normal and
	// RelativeSpeed are those of that first contact for CollisionEnter, and zero (Normal (0, 1, 0)) for the other types.
	struct PhysicsContact
	{
		glm::vec3 Point = glm::vec3(0.0f);              // world space
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f); // unit, pointing from the receiving body towards the other one
		float RelativeSpeed = 0.0f;                     // m/s along Normal, positive when approaching
		UUID Collider{};                                // the receiving body's collider entity
		UUID OtherCollider{};                           // the other body's collider entity

		bool operator==(const PhysicsContact&) const = default;
	};

	// One callback for one entity of a body pair. Pair events are per body pair, never per sub-shape: a ball rolling from
	// one piece of a compound track to the next stays in contact with the same body and gets no new CollisionEnter (§9.4).
	struct PhysicsEvent
	{
		PhysicsEventType Type = PhysicsEventType::CollisionEnter;
		// The body owner receiving the callback (scripts on it run OnCollision* / OnTrigger*, M13).
		UUID Self{};
		// The partner's body owner (`other` of §9.4). For a synthesized exit it may be destroyed (Scene::FindEntityByID no
		// longer finds it: `other:IsValid() == false`) or disabled (`other:IsActive() == false`).
		UUID Other{};
		PhysicsContact Contact{};
		// An exit the system made instead of Jolt: at a destroy or disable flush (FlushDestroyed), or at the PostStep after
		// PreStep destroyed a body of the pair and no contact re-established it (see the file comment).
		bool Synthesized = false;
		// The tick whose PostStep or flush produced it.
		uint64_t Tick = 0;
		// M20 (Docs/Decisions/0031-m20-contract.md decision 2): the owner of the body the event concerns on Self's side:
		// for a collider event, whose Self is the scripted gathered collider (see the file comment), that body's owner; for a
		// body event Self, or the null UUID (the default), which also means a body event, so an event built without it
		// (a test's, or a later milestone's dispatch) is a body event. The system sets it to Self on every body event.
		UUID SelfBody{};

		// Whether this is a collider event: SelfBody is set and differs from Self.
		[[nodiscard]] bool IsColliderEvent() const { return SelfBody.IsValid() && SelfBody != Self; }

		bool operator==(const PhysicsEvent&) const = default;
	};

	// The canonical order of pair events (§9.4 step 2, Docs/Decisions/0031-m20-contract.md decision 2): every system that
	// dispatches PhysicsEvents sorts its pair events by this key, ascending, compared member by member (UUIDs by value).
	// Low and High are the pair's two body owners, the lower UUID first; Collider is the null UUID for a body event and the
	// receiving collider entity for a collider event. A body event delivers its callbacks to Low, then High; a collider
	// event its one callback to Collider.
	struct PhysicsEventOrderKey
	{
		UUID Low{};
		UUID High{};
		PhysicsEventType Type = PhysicsEventType::CollisionEnter;
		UUID Collider{};

		auto operator<=>(const PhysicsEventOrderKey&) const = default;
	};

	// The key of the pair event `event` was delivered for: Low and High from Self's body owner (SelfBody, or Self when
	// SelfBody is null) and Other, Collider = Self for a collider event and the null UUID otherwise. Both callbacks of a body
	// event map to one key, whether or not they set SelfBody.
	[[nodiscard]] PhysicsEventOrderKey GetPhysicsEventOrderKey(const PhysicsEvent& event);

	// M37 (Docs/Decisions/0054-m37-joints.md decision 6): a joint that broke at a PostStep: its force or torque over the last
	// collision step passed its BreakForce or BreakTorque, so the system removed it and wrote Broken into its component.
	struct PhysicsJointBreak
	{
		UUID Joint{};        // the joint's entity
		float Force = 0.0f;  // N, as measured (PhysicsJointState::Force)
		float Torque = 0.0f; // N m
		uint64_t Tick = 0;   // the tick whose PostStep broke it

		bool operator==(const PhysicsJointBreak&) const = default;
	};

	// M37 (Docs/Decisions/0054-m37-joints.md decision 7): what scripts and physics.jointInfo read of a joint
	// (PhysicsSystem::GetJointInfo).
	struct PhysicsJointReport
	{
		UUID Entity{};
		PhysicsJointType Type = PhysicsJointType::Hinge;
		// The owners of the joint's body and of the connected body, as the joint composition resolved them (invalid when an
		// end has none; Connected is also invalid for the world).
		UUID Body{};
		UUID Connected{};
		// Whether the joint is in force: false for a refused, broken, disabled or not yet created joint.
		bool Created = false;
		// The component's Broken.
		bool Broken = false;
		// While Created, the reading after the last step (and a teleport since): a hinge's angle in degrees, a slider's position
		// in metres, a distance joint's distance in metres; the force (N) and torque (N m) of the last collision step, as the
		// break test measures them. Zero otherwise, and the readings of the other types are zero.
		float Angle = 0.0f;
		float Position = 0.0f;
		float Distance = 0.0f;
		float Force = 0.0f;
		float Torque = 0.0f;
		// A hinge's or slider's motor (Off for the other types). M69: a path's motor too.
		PhysicsJointMotor Motor = PhysicsJointMotor::Off;
		// While Created, the joint in world space as the bodies hold it (PhysicsJointState::Point, ConnectedPoint and Axis): its
		// point on its body and on the connected body, and a hinge's or slider's axis (M69: a swing-twist's, cone's or six-DOF's
		// twist axis; a coupling's two points are its two joints' points on their bodies); zero otherwise. The debug view draws
		// them in play.
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 ConnectedPoint = glm::vec3(0.0f);
		glm::vec3 Axis = glm::vec3(0.0f);
		// M69 (Docs/Decisions/0093-m69-joints-ii.md decisions 3F and 3G), while Created, each zero outside its type: Angle also
		// carries a cone's angle in degrees; a swing-twist's twist and swings about Y and Z in degrees; a six-DOF's translation
		// in metres and rotation in degrees about X, Y and Z; a path's position along it and its length in metres; a pulley's
		// length in metres; a gear's phase error in degrees and a rack's in metres.
		float Twist = 0.0f;
		glm::vec2 Swing = glm::vec2(0.0f);
		glm::vec3 Translation = glm::vec3(0.0f);
		glm::vec3 Rotation = glm::vec3(0.0f);
		float PathPosition = 0.0f;
		float PathLength = 0.0f;
		float Length = 0.0f;
		float Error = 0.0f;
		// M69 (decision 3H), while Created, what the debug view draws of the new types, zero or empty otherwise: a swing-twist's,
		// cone's or six-DOF's normal axis (Y) as ConnectedBody holds it; a path's points in world space where ConnectedBody holds
		// them now, and whether it loops (a read of a path joint allocates them); a pulley's two fixed points.
		glm::vec3 Normal = glm::vec3(0.0f);
		std::vector<PhysicsJointPathPoint> Path{};
		bool PathLooping = false;
		glm::vec3 FixedPoint = glm::vec3(0.0f);
		glm::vec3 ConnectedFixedPoint = glm::vec3(0.0f);
	};

	// M70 (Docs/Decisions/0094-m70-ropes.md decision 3E): a rope that let go of its connected end at a PostStep: its largest span
	// tension over the last collision step passed its BreakForce, so the world freed the end and the system wrote Broken.
	struct PhysicsRopeBreak
	{
		UUID Rope{};          // the rope's entity
		float Tension = 0.0f; // N, the span tension it broke at (PhysicsRopeState::BreakTension)
		uint64_t Tick = 0;    // the tick whose PostStep reported it

		bool operator==(const PhysicsRopeBreak&) const = default;
	};

	// M70 (decision 3I): one place a rope's cable touches a collider or another rope after the last step (PhysicsRopeReport).
	struct PhysicsRopeContactReport
	{
		// World space; Normal points from the surface toward the cable.
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Normal = glm::vec3(0.0f);
		// The collider entity touched (a foliage body's Foliage entity, a character's entity), or the other rope's entity; the null
		// UUID when that entity or its body's owner is disabled or pending destruction now.
		UUID Entity{};
		// Metres along the cable from its start.
		float Distance = 0.0f;
		// Whether the taut cable bends round it, carrying its load along the wrapped path.
		bool Wrap = false;
	};

	// M70 (decision 3I): one end of a PhysicsRopeReport after the last step: its world position and velocity, and the force the
	// rope applies to it (N, world space: its load path's pull and the cable's own weight and drag).
	struct PhysicsRopeEndReport
	{
		glm::vec3 Position = glm::vec3(0.0f);
		glm::vec3 Velocity = glm::vec3(0.0f);
		glm::vec3 Force = glm::vec3(0.0f);
	};

	// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): what scripts and physics.ropeInfo read of a rope
	// (PhysicsSystem::GetRopeInfo).
	struct PhysicsRopeReport
	{
		UUID Entity{};
		// The owners of the start's body and of the end's, as the rope composition resolved them: invalid when an end has none,
		// a world point, or a ConnectedBody that is away (disabled, destroyed, refused); while the end hangs free by Attached
		// false or Broken, Connected names the body the end would hold.
		UUID Body{};
		UUID Connected{};
		// Whether the rope is in force: false for a refused, disabled or not yet created rope.
		bool Created = false;
		// The component's Broken; whether the end is held now (false while it hangs free).
		bool Broken = false;
		bool Attached = false;
		// The unstretched length (the component's), and while Created the reading after the last step: the load path's length
		// along its wraps (the cable's for a free end), the start's tension (N; 0 while slack or free) and the winch's speed (m/s,
		// positive paying out). Zero otherwise.
		float Length = 0.0f;
		float PathLength = 0.0f;
		float Tension = 0.0f;
		float WinchSpeed = 0.0f;
		// While Created, the load path's material excess after the last step (m; PhysicsRopeState::MaterialExcess, the model's
		// geometric error, decision 3C); 0 otherwise.
		float MaterialExcess = 0.0f;
		PhysicsRopeEndReport Start{};
		PhysicsRopeEndReport End{};
		// While Created: the cable's points in world space from the start to the end, where it touches colliders and ropes (by
		// distance from the start), the wrap runs its load path holds and whether it sleeps.
		std::vector<glm::vec3> Points{};
		std::vector<PhysicsRopeContactReport> Contacts{};
		uint32_t Wraps = 0;
		bool Sleeping = false;
	};

	// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): one wheel of a PhysicsVehicleReport, after the last step.
	struct PhysicsVehicleWheelReport
	{
		UUID Entity{}; // the wheel's entity
		// While its vehicle is Created: whether it found ground in the last step, where (world space; zero otherwise) and the
		// collider entity it stands on (the null UUID without one, or when that collider or its body's owner is disabled or
		// pending destruction now).
		bool Touching = false;
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Normal = glm::vec3(0.0f);
		UUID Collider{};
		// Metres from the suspension's attachment point to the wheel's centre, and the suspension's force in newtons.
		float SuspensionLength = 0.0f;
		float SuspensionForce = 0.0f;
		// Degrees: the spin in [0, 360), the steer (positive to the right, as Steering), the spin's speed in degrees per second
		// (positive rolling forward) and the slip angle; the slip ratio.
		float Rotation = 0.0f;
		float SteerAngle = 0.0f;
		float AngularVelocity = 0.0f;
		float LongitudinalSlip = 0.0f;
		float LateralSlip = 0.0f;
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): the terrain layer of the cell the wheel touched
		// (PhysicsVehicleWheelState::ContactLayer: only on a TerrainCollider with a named layer), -1 without one.
		int32_t Layer = -1;
	};

	// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): what scripts and physics.vehicleInfo read of a vehicle
	// (PhysicsSystem::GetVehicleInfo).
	struct PhysicsVehicleReport
	{
		UUID Entity{}; // the vehicle's entity (the WheeledVehicle's)
		// The owner of its body as the vehicle composition resolved it (its own entity), invalid when it has none.
		UUID Body{};
		// Whether the vehicle is in force: false for a refused, disabled or not yet created vehicle.
		bool Created = false;
		// While Created, the reading after the last step: its speed along its forward (local -Z) in m/s, signed; the engine's
		// RPM; the gear (negative reverse, 0 neutral); the clutch's friction in [0, 1]; whether a gear change is in progress.
		// Zero otherwise.
		float Speed = 0.0f;
		float EngineRpm = 0.0f;
		int32_t Gear = 0;
		float Clutch = 0.0f;
		bool Shifting = false;
		// Its wheels in the world's wheel order (the plan's while not Created, with zero readings).
		std::vector<PhysicsVehicleWheelReport> Wheels{};
	};

	// Receives the sorted events and the run-time diagnostics (the interface scripting consumes in M13: the ScriptEngine
	// dispatches each event to the scripts on Self, and turns diagnostics about refused bodies into script errors, §9.1).
	// Implementations live outside Scene; tests record them.
	class IPhysicsEventListener
	{
	public:
		virtual ~IPhysicsEventListener() = default;

		// Called on the main thread from PostStep and FlushDestroyed, once per event, in this order: pair events sorted by
		// PhysicsEventOrderKey, and for each body event first the callback whose Self is the lower UUID, then the other (a
		// collider event has one callback, to its collider). What is dropped (§9.4 step 3):
		//   - the events of a pair with an entity that is already pending destruction or effectively disabled when the
		//     dispatch starts (destroyed or disabled earlier in the tick, while its body still simulated): an enter is not
		//     delivered and the pair is not recorded as active, so it never gets an exit; an exit is left to FlushDestroyed,
		//     which closes the pair with synthesized exits;
		//   - a callback whose Self was destroyed or disabled by an earlier callback of the same dispatch; its partner's
		//     callback is still delivered (its Other is then invalid or inactive, as in a synthesized exit), and that
		//     partner gets its exit at the next flush.
		// Each side of a pair that got the enter gets exactly one exit, unless its own entity is destroyed or disabled first;
		// a side that did not get the enter gets no exit. The listener may change the scene (components, entity creation,
		// deferred destruction, §5.7) and call the PhysicsSystem's body, character and query functions; it must not call
		// PreStep, Step, PostStep, FlushDestroyed or SetEventListener (asserted). Destroying an entity here is safe (§9.7
		// "destroy inside a callback is safe"): it is deferred to the next flush, which synthesizes its exits, also when
		// that flush is the one dispatching.
		virtual void OnPhysicsEvent(const PhysicsEvent& event) = 0;

		// Called on the main thread once for each diagnostic the system raises while the listener is set (PreStep's
		// creations and rebuilds, Step's limits), in the order raised, right after it was logged; the rules of
		// OnPhysicsEvent apply. The diagnostics Create raised precede any listener: GetDiagnostics holds them. The default
		// ignores them.
		virtual void OnPhysicsDiagnostic(const PhysicsDiagnostic& /*diagnostic*/) {}

		// M37 (Docs/Decisions/0054-m37-joints.md decision 6): called on the main thread from PostStep, after that PostStep's pair
		// events, once per joint that broke there (PhysicsJointBreak), in UUID order of the joints' entities; the rules of
		// OnPhysicsEvent apply (a break whose joint entity an earlier callback destroyed or disabled is not delivered). The
		// default ignores them.
		virtual void OnPhysicsJointBreak(const PhysicsJointBreak& /*jointBreak*/) {}

		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3F): called on the main thread from PostStep, after that PostStep's joint
		// breaks, once per rope that let go of its end there (PhysicsRopeBreak), in UUID order of the ropes' entities; the rules
		// of OnPhysicsEvent apply (a break whose rope entity an earlier callback destroyed or disabled is not delivered). The
		// default ignores them.
		virtual void OnPhysicsRopeBreak(const PhysicsRopeBreak& /*ropeBreak*/) {}
	};

	// M70 (Docs/Decisions/0094-m70-ropes.md decision 3F, the air hook): where a rope's cable takes its air from, the seam a local
	// wind field feeds (phase 15's U04). PreStep's item 4d calls it once a tick for each rope in force, in canonical order of the
	// ropes' entities, with every cable point (world space, double: the cable anchor plus the point) and the tick's world time,
	// and passes the velocities (m/s, world space) to the cable's drag. A source is a pure function of simulation state, double
	// and the same bits in every configuration; without one (the default) each point takes the scene's Wind (SampleWind), zero
	// without a Wind. Main thread.
	class IPhysicsAirSource
	{
	public:
		virtual ~IPhysicsAirSource() = default;

		// Fills `velocities` (the size of `points`) with the air's velocity at each point at `time` (seconds).
		virtual void SampleAir(std::span<const glm::dvec3> points, double time, std::span<glm::dvec3> velocities) const = 0;
	};

	// A ray or shape-cast hit (§9.5, §11.5 RaycastHit {Entity, Body, Point, Normal, Distance}).
	struct PhysicsRaycastHit
	{
		UUID Entity{}; // the collider entity that was hit
		UUID Body{};   // the owner of the body it belongs to
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
		float Distance = 0.0f;

		bool operator==(const PhysicsRaycastHit&) const = default;
	};

	// One collider that overlaps a query shape.
	struct PhysicsOverlapHit
	{
		UUID Entity{}; // the collider entity
		UUID Body{};   // the owner of its body

		bool operator==(const PhysicsOverlapHit&) const = default;
	};

	// M72 (decision 3F): one collider entity an occlusion cast crossed (CastOcclusion): its body's owner, the body's project
	// layer index and its crossings, the larger of its front-face hits from `from` to `to` and back (a single-sided wall
	// counts from either side, a closed shape once). A collider entity that several bodies' sub-shapes resolve to (a
	// Foliage's instances) sums them per body and layer.
	struct PhysicsOcclusionHit
	{
		UUID Entity{}; // the collider entity
		UUID Body{};   // the owner of its body
		uint32_t LayerIndex = 0;
		uint32_t Crossings = 0;

		bool operator==(const PhysicsOcclusionHit&) const = default;
	};

	// A character's state (§9.6 CharacterController:IsGrounded, GetGroundNormal, GetVelocity; M36's GetGroundCollider).
	struct PhysicsCharacterState
	{
		bool IsGrounded = false;
		glm::vec3 GroundNormal = glm::vec3(0.0f, 1.0f, 0.0f);
		glm::vec3 Velocity = glm::vec3(0.0f);
		// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 4): the collider entity the last update stood on (another
		// character's entity when it stood on one); the null UUID when it was not grounded, or when that entity or its body's
		// owner is disabled or pending destruction now.
		UUID GroundCollider{};
		// M36 W36.2 (Docs/Decisions/0053-m36-contact-surfaces.md decision 12): whether the last update found the character
		// squeezed (CharacterController::GetSqueeze), and the owner of the squeezing body; SqueezedBy is the null UUID when it
		// is not squeezed, or when that owner is disabled or pending destruction now.
		bool IsSqueezed = false;
		UUID SqueezedBy{};
		// M48 (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3): how the last update moved
		// the character (CharacterController::GetLastMove): Free for a free move, a MoveFree while the character was not
		// grounded as the update began (on walkable ground and not leaving it faster than 0.1 m/s), so it can read Free beside
		// IsGrounded in the update that lands; Walk otherwise. Derived, like IsSqueezed, and not hashed.
		CharacterMoveMode LastMove = CharacterMoveMode::Walk;
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3C): the owner of the body the character rode in its
		// last tick (CharacterController::GetRide: the body whose pose change moved it); the null UUID when it rode none, or
		// when that owner is disabled or pending destruction now. Derived, and not hashed.
		UUID RideBody{};
		// M55: the character's air momentum (m/s, horizontal; CharacterController::GetRide), hashed with the character.
		glm::vec3 AirMomentum = glm::vec3(0.0f);
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): the terrain layer of the cell the last update stood
		// on (CharacterGroundState::GroundLayer: only on a TerrainCollider with a named layer), -1 otherwise. Derived, not hashed.
		int32_t GroundLayer = -1;
	};

	// M47 (Docs/Decisions/0065-m47-water.md decision 3; physics.bodyInfo's buoyancy): what PreStep's buoyancy item (4c) found
	// the last time it applied a body whose owner holds a Buoyancy: the water its planes came from (the Buoyancy's Water when
	// set, else the water whose planes held the most of the body's submerged volume, PhysicsBuoyancyResult's per-plane volumes
	// summed by water, ties to the lowest collider index; the null UUID when nothing was submerged) and the body's submerged and
	// total volumes (m^3). A body skipped while asleep keeps the values of the last tick it was applied; one skipped as invalid
	// (PHYSICS_BUOYANCY_INVALID), and one never applied yet, reports 0 and the null UUID.
	struct PhysicsBuoyancyReport
	{
		UUID Water{};
		float SubmergedVolume = 0.0f;
		float TotalVolume = 0.0f;
	};

	// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 5; §11.5 Physics.GetSurface's SurfaceInfo): what contacts
	// with a collider use. M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): on a terrain cell, its layer and
	// the layer's Surface name.
	struct PhysicsSurfaceInfo
	{
		float Friction = 0.5f;
		float Restitution = 0.0f;
		glm::vec3 SurfaceVelocity = glm::vec3(0.0f); // world space, m/s
		int32_t Layer = -1;                          // M54: the terrain cell's layer, 0-based; -1 off a terrain cell
		std::string Name{};                          // M54: that layer's Surface; empty when it names none
	};

	// One active contact pair of a body (physics.bodyInfo "contacts", §13.5).
	struct PhysicsContactInfo
	{
		UUID Other{};         // the partner's body owner
		UUID Collider{};      // this body's collider entity of the first sub-shape pair that touched
		UUID OtherCollider{}; // the partner's
		bool IsTrigger = false;
		uint64_t SinceTick = 0; // the tick whose PostStep reported the enter
	};

	// What physics.bodyInfo reports about one body (§13.5: velocity, sleeping, contacts, layer). Not named after the method:
	// Automation::PhysicsBodyInfo, its handler, would hide the type inside namespace Automation.
	struct PhysicsBodyReport
	{
		UUID Owner{};
		// M65: the body's handle (a character's inner body's), which no method reports: what tests compare between sessions
		// (Docs/Decisions/0087-m65-island-streaming.md decision 3B's differential case).
		BodyHandle Handle{};
		PhysicsBodyOrigin Origin = PhysicsBodyOrigin::RigidBody;
		PhysicsMotionType MotionType = PhysicsMotionType::Static; // PhysicsBodyPlan::MotionType
		bool IsSensor = false;
		uint32_t Layer = 0;
		std::string LayerName{};
		// The collider entities in sub-shape user data order (empty for characters).
		std::vector<UUID> Colliders{};
		// The body origin's world pose; a character's base (CharacterController::GetPose), not its inner body's centre.
		PhysicsPose Pose{};
		glm::vec3 LinearVelocity = glm::vec3(0.0f);
		glm::vec3 AngularVelocity = glm::vec3(0.0f);
		bool IsSleeping = false;
		Aabb Bounds{}; // world space
		// The body's active pairs, sorted by Other.
		std::vector<PhysicsContactInfo> Contacts{};
		// Characters only.
		std::optional<PhysicsCharacterState> Character{};
		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): the world position of the body's centre of mass
		// (PhysicsWorld::GetCenterOfMassPosition; a MassProperties' offset included), a character's inner body's.
		glm::vec3 CenterOfMass = glm::vec3(0.0f);
		// M47 (decision 3): bodies whose owner holds a Buoyancy only (empty otherwise).
		std::optional<PhysicsBuoyancyReport> Buoyancy{};
	};

	struct PhysicsSystemStats
	{
		uint32_t BodyCount = 0;       // bodies in the world, character inner bodies included
		uint32_t ActiveBodyCount = 0; // awake bodies
		uint32_t CharacterCount = 0;
		uint32_t ContactPairCount = 0; // active body pairs (§9.4)
	};

	// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3A): what made the physics composition run, or what a mark
	// that composed nothing was.
	enum class PhysicsCompositionCause : uint8_t
	{
		None,
		Setup,     // the session's first composition (PhysicsSystem::Create)
		Written,   // a physics component's write (EnTT on_update)
		Added,     // a physics component added (on_construct)
		Removed,   // a physics component removed (on_destroy)
		Enabled,   // an entity's DisabledTag removed (Scene's structure change list)
		Disabled,  // an entity's DisabledTag added
		Moved,     // an entity reparented or moved among its siblings
		Destroyed, // an entity destroyed whose colliders a kept body held
		Everything // the structure change list's "everything" (a Relationship write, its overflow, Clear)
	};

	// M65: one composition or ignored mark: the world tick (the last PreStep's; 0 before the first), the cause, and the
	// entity and component (registry name, "Active" for a toggle; empty for a move, a destruction or "everything"). A
	// composition's cause is its first dirty mark in signal order, else its first destroyed gathered collider, else its first
	// move, else its first toggle (or an owner the destroy flush left without its body), each in the structure change list's
	// order; an ignored mark's is its own.
	struct PhysicsCompositionEvent
	{
		uint64_t Tick = 0;
		PhysicsCompositionCause Cause = PhysicsCompositionCause::None;
		UUID Entity{};
		std::string Component{};
	};

	// M65 (decision 3A): the composition's cause record, monotonic over the session (PhysicsSystem::GetCompositionStats).
	// Every count is deterministic: a composition counts when the scene caused it, and the reshapes that an asset event alone
	// caused (a load or a hot reload moving an asset version, which differs between a rendering and a headless session) are
	// counted apart, in AssetCompositions.
	struct PhysicsCompositionStats
	{
		uint64_t Compositions = 0;      // by units and whole, the setup's included
		uint64_t WholeCompositions = 0; // of them, the whole ones
		uint32_t LastUnits = 0;         // the units of the last composition; 0 when it was whole
		uint64_t WritesIgnored = 0;     // marks whose entity's composition inputs held their bits
		// The PreSteps whose RefreshShapes (reshapes outside a composition) asset versions alone caused, no transform written:
		// never a composition by units or whole, which Compositions counts.
		uint64_t AssetCompositions = 0;
		PhysicsCompositionEvent LastComposition{};
		PhysicsCompositionEvent LastIgnored{};
	};

	// "None", "Setup", "Written", "Added", "Removed", "Enabled", "Disabled", "Moved", "Destroyed" or "Everything".
	[[nodiscard]] std::string_view PhysicsCompositionCauseToString(PhysicsCompositionCause cause);

	class PhysicsSystem
	{
	public:
		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class PhysicsSystem;
		};

		// Use Create.
		explicit PhysicsSystem(ConstructionKey key);
		// Removes every body and character (no events), then destroys the world.
		~PhysicsSystem();

		PhysicsSystem(const PhysicsSystem&) = delete;
		PhysicsSystem& operator=(const PhysicsSystem&) = delete;

		// The physics of `specification.RuntimeScene`: the layer table (PhysicsLayerTable::Create), the PhysicsWorld, and
		// every body and character of the scene's current components, created in canonical order (§5.6 "Session setup:
		// physics bodies are created in canonical order"), so physics.bodyInfo and queries work at tick 0. Content problems
		// become diagnostics (GetDiagnostics), never errors. Errors: InvalidArgument for a missing scene, a FixedHz of 0 or a
		// Gravity component that is not finite or above MaxPhysicsGravity in magnitude (the project's Physics.Gravity); the
		// layer table's Validation errors; PhysicsWorld::Create's errors.
		[[nodiscard]] static Result<Scope<PhysicsSystem>> Create(const PhysicsSystemSpecification& specification);

		// --- The step (see the file comment) ------------------------------------------------------------------------------
		void PreStep(const SimStep& step);
		// PreStep's rebuilds (its item 1, with item 2's pairs across rebuilds and the partners it wakes) alone, without its
		// kinematic moves, teleports and character updates, when a component change marked an owner since the last PreStep
		// or synchronization; nothing otherwise. The play session runs it before every round of a start flush (§5.7 step 2,
		// and the startup flushes of the session and of Scene.Load and Scene.Reload; ADR 0038 decision 14), after a
		// TransformSystem::Update, so an entity has its body from its OnStart on, wherever it was created, and every physics
		// component or Active change made after a tick's PreStep is in force at the next tick's OnFixedUpdate. Diagnostics are
		// heard by the listener as PreStep's are. Not from a listener callback (asserted).
		void SynchronizeBodies();
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3E): an island the SubScenes phase placed: the shapes its
		// preparation built join the session's shape cache (PhysicsMeshShapeCache::Insert), and the next composition creates
		// the new bodies of `placed` (the entities the placement created) through one PhysicsWorld::CreateBodies per run of
		// consecutive creations in canonical order, so each handle is the one creating them one at a time gives; a batch the
		// world refuses is made one at a time. Forgotten at the next PreStep's end.
		void AddPlacedIsland(std::span<const UUID> placed, std::span<const PreparedPhysicsShape> shapes);
		// M65 (decision 3G): drops the session shape cache's terrain and mesh shapes that no body or Foliage cell holds any more
		// (PhysicsMeshShapeCache::Prune, as every composition does): PlaySession::ReleaseStreamedAssets calls it after an
		// island's unload, whose bodies the destroy flush removed and which composes nothing. A shape built again is built from
		// the same inputs, so nothing a body is depends on when it runs. Main thread, between ticks.
		void PruneShapeCache();
		// A step error (PHYSICS_LIMIT_EXCEEDED) is recorded as a diagnostic and logged once; the session keeps running.
		void Step(const SimStep& step);
		void PostStep(const SimStep& step);
		// `tick`: the tick the flush belongs to (the session's current tick in the frame phase).
		void FlushDestroyed(uint64_t tick);

		// The listener PostStep and FlushDestroyed dispatch to; null (the default) dispatches to nobody. Not owned; it must
		// outlive the system or be replaced first.
		void SetEventListener(IPhysicsEventListener* listener);
		// The events of the last PostStep and of the flushes since, in dispatch order, dropped ones excluded (what tests and
		// observability read; cleared at the start of each PostStep).
		[[nodiscard]] std::span<const PhysicsEvent> GetLastEvents() const;
		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3F): the air source PreStep's item 4d samples the ropes' air from; null
		// (the default) samples the scene's Wind. Not owned (a documented back-reference, §4.7, as the listener): it must outlive
		// the system or be replaced first.
		void SetAirSource(const IPhysicsAirSource* source);

		// --- Bodies (§11.5 RigidBody; `entity` owns a RigidBody body) ------------------------------------------------------
		// Errors of every function in this group: NotFound "entity <id> has no physics body" when the entity owns no
		// created body (no RigidBody, refused by a diagnostic, or disabled); InvalidArgument for a non-finite or out-of-range
		// value; InvalidState naming the body's motion type when the operation needs another (forces, impulses, torques and
		// setting velocities: Dynamic, since a Kinematic body's velocity comes from its Transform at every step;
		// MoveKinematic: Kinematic).
		[[nodiscard]] Status AddForce(UUID entity, const glm::vec3& force);
		[[nodiscard]] Status AddForceAtPosition(UUID entity, const glm::vec3& force, const glm::vec3& position);
		[[nodiscard]] Status AddTorque(UUID entity, const glm::vec3& torque);
		[[nodiscard]] Status AddImpulse(UUID entity, const glm::vec3& impulse);
		[[nodiscard]] Status AddAngularImpulse(UUID entity, const glm::vec3& angularImpulse);
		[[nodiscard]] Result<glm::vec3> GetLinearVelocity(UUID entity) const;
		[[nodiscard]] Status SetLinearVelocity(UUID entity, const glm::vec3& velocity);
		[[nodiscard]] Result<glm::vec3> GetAngularVelocity(UUID entity) const;
		[[nodiscard]] Status SetAngularVelocity(UUID entity, const glm::vec3& velocity);
		// Kinematic bodies: sets the entity's world pose to the target (through its parent's inverse), so the next PreStep's
		// MoveKinematic carries the body there over the step (§9.6 moving platforms). `rotation` unit.
		[[nodiscard]] Status MoveKinematic(UUID entity, const glm::vec3& position, const glm::quat& rotation);
		// Any body or character: sets the entity's world pose (rotation kept when nullopt) and the body's at once
		// (PhysicsWorld::SetPose, also for a Kinematic body, which is not swept there; CharacterController::SetPose), without
		// interpolation (InterpolationResetTag, as PlaySession::MarkTeleported) and keeping its velocity (§9.3, §11.5
		// RigidBody:Teleport; a respawn sets the velocity to zero separately). A Static body wakes the bodies around its old
		// and new place. InvalidArgument, with nothing changed, when the world position the entity gets under its parent is
		// not within MaxPhysicsCoordinate.
		[[nodiscard]] Status Teleport(UUID entity, const glm::vec3& position, std::optional<glm::quat> rotation);
		[[nodiscard]] Result<bool> IsSleeping(UUID entity) const;
		[[nodiscard]] Status WakeUp(UUID entity);

		// --- Characters (§9.6, §11.5 CharacterController) -------------------------------------------------------------------
		// Sets the velocity of the character's next PreStep update (CharacterController::Update's desired velocity), which is
		// consumed by that update: a script calls Move in every OnFixedUpdate it wants the character to move. M48: and that
		// update's mode (CharacterMoveMode::Free for CharacterController:MoveFree), consumed with it; the last call of a tick
		// decides both, also when the tick writes a field that creates the character again (the move waits apart from the
		// character, so the one created again takes it). M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3D): a present
		// entity's CharacterController whose character the physics has not made yet (one added this tick, which the next PreStep
		// makes, or one it refuses) takes the move too, which the character's first update consumes, or which goes with the
		// controller. Errors, with nothing changed: NotFound "entity <id> has no character" when the entity owns no created
		// character and holds no CharacterController (or is disabled); InvalidArgument for a non-finite velocity or one with a
		// component above MaxCharacterSpeed (Physics/CharacterController.h).
		[[nodiscard]] Status MoveCharacter(UUID entity, const glm::vec3& velocity, CharacterMoveMode mode = CharacterMoveMode::Walk);
		// The state after the last update; M62 (decision 3D): until the physics makes the character of a CharacterController
		// (as MoveCharacter), the default PhysicsCharacterState, a character in the air (not grounded, the up normal, zero
		// velocity, no ground collider, squeeze, ride body or air momentum, no layer). Errors: as MoveCharacter.
		[[nodiscard]] Result<PhysicsCharacterState> GetCharacterState(UUID entity) const;

		// --- Queries (§9.5; between steps) ----------------------------------------------------------------------------------
		// Hits report the collider entity and the owning body entity. Results are sorted by distance, then by collider UUID
		// (overlaps, which have no distance: by collider UUID, each collider once). Every query sees sensors (implicit sensor
		// bodies and triggers; Raycast through a checkpoint hits it). Entities pending destruction or disabled are not hit
		// (their bodies stay until FlushDestroyed). Errors of every query: InvalidArgument for a non-finite value, a direction
		// that is not normalizable (length below 1e-6; it is normalized otherwise), a distance <= 0, a radius or half extent
		// outside [PhysicsShape::MinColliderSize / 2, PhysicsShape::MaxColliderSize / 2] (a collider's sizes), or an origin,
		// end point or centre beyond MaxPhysicsCoordinate.
		[[nodiscard]] Result<std::optional<PhysicsRaycastHit>> Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
			PhysicsLayerMask layers = AllPhysicsLayers) const;
		[[nodiscard]] Result<std::vector<PhysicsRaycastHit>> RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
			PhysicsLayerMask layers = AllPhysicsLayers) const;
		[[nodiscard]] Result<std::optional<PhysicsRaycastHit>> SphereCast(const glm::vec3& origin, float radius, const glm::vec3& direction,
			float maxDistance, PhysicsLayerMask layers = AllPhysicsLayers) const;
		[[nodiscard]] Result<std::vector<PhysicsOverlapHit>> OverlapSphere(const glm::vec3& center, float radius, PhysicsLayerMask layers = AllPhysicsLayers) const;
		[[nodiscard]] Result<std::vector<PhysicsOverlapHit>> OverlapBox(const glm::vec3& center, const glm::vec3& halfExtents, const glm::quat& rotation,
			PhysicsLayerMask layers = AllPhysicsLayers) const;
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3D; §11.5 Physics.OverlapCapsule): a CharacterController's
		// capsule, `height` its total height and `radius` its radius, standing on `base` along `rotation`'s up axis (its centre
		// half the height up that axis). Errors: as every query's, the radius and half the height bounded as a radius, the
		// base and the centre as points, plus InvalidArgument for a capsule without a cylinder (height <= 2 * radius).
		[[nodiscard]] Result<std::vector<PhysicsOverlapHit>> OverlapCapsule(const glm::vec3& base, float height, float radius, const glm::quat& rotation,
			PhysicsLayerMask layers = AllPhysicsLayers) const;
		// M72 (decision 3F; §10.2's direct path): the solid colliders between `from` and `to`, cast both ways
		// (PhysicsWorld::CastOcclusion) over `layers`, sensors, characters, the bodies `ignoredEntities` own and their own
		// colliders in an ancestor's body left out (an invalid UUID ignores none), one hit per collider entity, body and layer,
		// sorted by collider UUID, then body UUID and layer. Unlike the other queries, it never sees sensors. Equal points cast
		// nothing. Errors: as every query's for the two points.
		[[nodiscard]] Result<std::vector<PhysicsOcclusionHit>> CastOcclusion(const glm::vec3& from, const glm::vec3& to, PhysicsLayerMask layers,
			const std::array<UUID, 2>& ignoredEntities) const;
		// The world AABB of the body `entity` owns (§9.5 GetBodyBounds); nullopt when it owns none or is pending destruction
		// or disabled.
		[[nodiscard]] std::optional<Aabb> GetBodyBounds(UUID entity) const;
		// The world AABB of `entity`'s own collider sub-shapes, whether they form a standalone body or part of an
		// ancestor's compound (§9.5 GetColliderBounds); nullopt when the entity has no collider in a created body, or is
		// pending destruction or disabled.
		[[nodiscard]] std::optional<Aabb> GetColliderBounds(UUID entity) const;
		// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 5; §11.5 Physics.GetSurface): the values contacts with
		// `entity`'s solid colliders use: its ColliderSurface's Friction and Restitution and its SurfaceVelocity turned into
		// world space by the entity's world rotation, as the component holds them now (the world takes a write at the next
		// PreStep), or else its body's friction and restitution with no velocity; nullopt when the entity has no solid
		// collider in a created body (a character's capsule, triggers alone, 2D colliders) or is pending destruction or
		// disabled. M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): with `point` (world space) on an entity
		// holding a TerrainCollider, the surface of the cell under it (Asset/TerrainLayers.h): its Layer, and when that layer
		// names a Surface, its Name, Friction and Restitution with no velocity; nullopt over a hole or outside the terrain's
		// square. A terrain whose splat maps are not raw has no Layer (-1). Another entity ignores the point.
		[[nodiscard]] std::optional<PhysicsSurfaceInfo> GetSurface(UUID entity, std::optional<glm::vec3> point = std::nullopt) const;
		// M54: GetSurface(entity) on a cell of terrain layer `layer` of the entity's Terrain (a character's GroundLayer, a
		// wheel's Layer): with Layer set, and the layer's Name, Friction and Restitution when it names a Surface; as
		// GetSurface(entity) for a layer of -1 or past the Terrain's layers, or an entity without a Terrain.
		[[nodiscard]] std::optional<PhysicsSurfaceInfo> GetTerrainLayerSurface(UUID entity, int32_t layer) const;
		// Physics.LayerMask(...names) (§11.5): PhysicsLayerTable::MakeMask over the session's layers.
		[[nodiscard]] Result<PhysicsLayerMask> MakeLayerMask(std::span<const std::string_view> names) const;
		[[nodiscard]] const PhysicsLayerTable& GetLayers() const;

		[[nodiscard]] glm::vec3 GetGravity() const;
		// Errors: InvalidArgument for a gravity component that is not finite or above MaxPhysicsGravity in magnitude.
		[[nodiscard]] Status SetGravity(const glm::vec3& gravity);

		// --- Observability (§13.5 physics.bodyInfo, §13.7 stats.get) ------------------------------------------------------
		// The body `entity` owns (its RigidBody, character or implicit static body, before its implicit sensor body when it
		// owns both), else the body its colliders were gathered into; nullopt when neither exists, or when the entity or that
		// body's owner is pending destruction or disabled.
		[[nodiscard]] std::optional<PhysicsBodyReport> GetBodyInfo(UUID entity) const;
		// Every diagnostic the session has raised, each (code, severity, entity, component, subject) once (a limit's Warning near
		// it and its Error at it are two), sorted by (entity, code, component, subject, severity). Each
		// is logged once when raised, at Error or Warn by its severity, as "<CODE>: <message>" with the entity's name and id,
		// so "_meta" counts it (§13.4) and tests can expect it (Test::ExpectLog), and then passed to the listener
		// (IPhysicsEventListener::OnPhysicsDiagnostic).
		[[nodiscard]] std::span<const PhysicsDiagnostic> GetDiagnostics() const;
		[[nodiscard]] PhysicsSystemStats GetStats() const;
		// M65 (decision 3A): the composition's cause record.
		[[nodiscard]] const PhysicsCompositionStats& GetCompositionStats() const;
		// Appends the physics state to the session's state hash (§5.1 "+ physics velocities at runtime",
		// PlaySession::ComputeStateHash): for every created body and character in canonical order of its owner (and origin),
		// the owner's UUID, the body's position, rotation, linear and angular velocity (as the bit patterns of their floats,
		// little endian) and its sleeping flag, and for a character then (M55, Docs/Decisions/0075-m55-riding-and-seating.md
		// decision 3C) its air momentum (CharacterController::GetRide, three floats). A scene without bodies appends nothing,
		// so its hash stays that of M7. M37 (Docs/Decisions/0054-m37-joints.md decision 5): then the joint part, for every
		// joint whose state the session keeps, in canonical order of its entity: the entity's UUID and the bits of its two
		// kept frames (point, axis and normal on the joint's body, then on the connected body), and (M69,
		// Docs/Decisions/0093-m69-joints-ii.md decision 3E; State::AppendJointEntryHash) a path joint's kept path and
		// fraction, a pulley's fixed points and formed length or a coupling's phase; nothing without one, so a scene without
		// joints hashes as before. M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): then the vehicle part, for
		// every vehicle whose wheel frames the session keeps, in canonical order of its entity: the entity's UUID, each kept
		// frame in UUID order of its wheel (the wheel's UUID and the bits of its centre, up and forward), and while it is in
		// force its engine's, transmission's and wheels' state (PhysicsWorld::AppendVehicleState); then each placed wheel's
		// authored pose in UUID order of its wheel (its UUID and the bits of its local Translation and Rotation); nothing
		// without either, so a scene without vehicles hashes as before. M49: then the foliage part, for every Foliage owner's
		// bodies in canonical order of the owner and cell order: the owner's UUID, the cell and the body's position and
		// rotation. M70 (Docs/Decisions/0094-m70-ropes.md decision 3G): then the rope part, for every rope in force in
		// canonical order of its entity (the M70 paragraph above), through M71's sink since the landing; nothing without one,
		// so a scene without ropes hashes as before. M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md
		// decision 3B): every part is written per owner through one appender over PhysicsStateSink
		// (Scene/PhysicsStateSink.h), which AppendEntityState calls too, so these bytes are exactly the per-owner parts' in
		// part order and owner order: the contract a later part follows (Architecture §5.1).
		void AppendStateHash(XXH64Hasher& hasher) const;
		// M71 (decision 3B): appends `entity`'s physics state to `bytes` (an entity fingerprint's body part, Scene/
		// EntityFingerprint.h): its parts in AppendStateHash's part order, each through the per-owner appender the hash uses,
		// in the sink mode of `body` (FingerprintBody::Full: every byte but the entity's own id; Pose: only the positions and
		// rotations); its bodies in BodyOrigins order, then its character, its joint, vehicle and placed-wheel parts and its
		// foliage bodies, then (M70) its rope part. Nothing for FingerprintBody::None or an entity without physics state. Pure.
		void AppendEntityState(UUID entity, FingerprintBody body, std::vector<std::byte>& bytes) const;

		// --- Joints (M37, Docs/Decisions/0054-m37-joints.md; Scene/PhysicsSystemJoints.cpp) ---------------------------------
		// The joint of `entity` (any of its twelve joint components) as the joint proxies' reads and physics.jointInfo read it;
		// nullopt when the entity does not exist or holds no joint component.
		[[nodiscard]] std::optional<PhysicsJointReport> GetJointInfo(UUID entity) const;
		// The joints that broke at the last PostStep, in UUID order of their entities (cleared at the start of each PostStep;
		// what tests and observability read).
		[[nodiscard]] std::span<const PhysicsJointBreak> GetLastJointBreaks() const;

		// --- Vehicles (M44, Docs/Decisions/0062-m44-wheeled-vehicles.md; Scene/PhysicsSystemVehicles.cpp) --------------------
		// The vehicle `entity` is (its WheeledVehicle's entity) or is a wheel of (a VehicleWheel's, its vehicle the nearest
		// WheeledVehicle above it), as scripts (WheeledVehicle:GetSpeed, VehicleWheel:GetContact and the others) and
		// physics.vehicleInfo read it; nullopt when the entity does not exist or is neither.
		[[nodiscard]] std::optional<PhysicsVehicleReport> GetVehicleInfo(UUID entity) const;

		// --- Ropes (M70, Docs/Decisions/0094-m70-ropes.md; Scene/PhysicsSystemRopes.cpp) ---------------------------------------
		// The rope of `entity` (its Rope) as scripts (Rope:GetTension and the others) and physics.ropeInfo read it; nullopt when
		// the entity does not exist or holds no Rope.
		[[nodiscard]] std::optional<PhysicsRopeReport> GetRopeInfo(UUID entity) const;
		// The ropes that broke at the last PostStep, in UUID order of their entities (cleared at the start of each PostStep).
		[[nodiscard]] std::span<const PhysicsRopeBreak> GetLastRopeBreaks() const;
	private:
		// The world, the body and character tables, the contact pairs, the events and the diagnostics
		// (Scene/Private/PhysicsSystemState.h, shared by the system's .cpp files).
		struct State;
	private:
		Scope<State> m_State;
	};

	// "CollisionEnter", "CollisionExit", "TriggerEnter" or "TriggerExit".
	[[nodiscard]] std::string_view PhysicsEventTypeToString(PhysicsEventType type);

}
