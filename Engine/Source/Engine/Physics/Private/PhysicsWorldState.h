#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/ContactBuffer.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsWorld.h"
#include "Engine/Physics/Private/PhysicsCollisionGroups.h"
#include "Engine/Physics/Private/PhysicsContactListener.h"
#include "Engine/Physics/Private/PhysicsEdgeRemoval.h"
#include "Engine/Physics/Private/PhysicsJointCoupling.h"
#include "Engine/Physics/Private/PhysicsJointPath.h"
#include "Engine/Physics/Private/PhysicsLayerFilters.h"
#include "Engine/Physics/Private/PhysicsRopeCable.h"
#include "Engine/Physics/Private/PhysicsRopeConstraint.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Core/Reference.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Constraints/PathConstraintPathHermite.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

// The Jolt side of PhysicsWorld and PhysicsShape (Architecture §9.1), shared by the Physics module's .cpp files: the world
// (PhysicsWorld.cpp), its queries (PhysicsWorldQueries.cpp), joints (PhysicsWorldJoints.cpp), vehicles
// (PhysicsWorldVehicles.cpp), ropes (M70, PhysicsWorldRopes.cpp) and CharacterController, which needs the world's
// JPH::PhysicsSystem and temporary allocator. Private to the Physics module (§3 rule 3: Jolt types never reach a public
// header), so it changes without the contract owner's review (Docs/Decisions/0014-m11-decisions.md decision 17).

namespace Engine {

	// One PhysicsShape: the Jolt shape and its colliders.
	struct PhysicsShape::State
	{
		JPH::RefConst<JPH::Shape> Shape{};
		// ColliderShapeDescription::UserData of each collider, in description order. Several make Shape a
		// JPH::StaticCompoundShape whose sub-shape user data they are; one makes Shape that collider's own shape.
		std::vector<uint32_t> ColliderUserData{};
		// Whether a collider is a triangle mesh or (M26) a height field (a Dynamic body cannot use the shape,
		// PHYSICS_NONCONVEX_DYNAMIC; two such bodies never meet, PhysicsCollisionGroups).
		bool HasMesh = false;
	};

	namespace Detail {

		// One live joint of a PhysicsWorld (M37, PhysicsWorldJoints.cpp). Jolt's body 1 is the connected body (the world's
		// fixed body for none) and its body 2 the joint's body, so a hinge's angle and a slider's position are the joint's
		// body's motion relative to what it is joined to. M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3B): a coupling's
		// Body and ConnectedBody are its first and second joint's bodies (the pair CollideConnected keeps apart); its bodies
		// are the coupling's own (PhysicsJointCoupling::HasBody).
		struct PhysicsJointRecord
		{
			// M69: what it was made from (its frames relative to the body origins, a path's points, a pulley's fixed points, a
			// coupling's joints), so a setting Jolt cannot change in place makes it again on the same handle, a coupling copies
			// a joint's frames, and the readings find a pulley's fixed points.
			PhysicsJointDescription Description{};
			// M69: a path joint's Hermite path, which its constraint references (embedded, so that reference never deletes it;
			// destroyed after the constraint, declared before it), and its arc length.
			Scope<JPH::PathConstraintPathHermite> Path{};
			PhysicsJointPathTable PathTable{};
			// Jolt's constraint, every type but the couplings (M69: a Constraint, which a coupling's record leaves empty).
			JPH::Ref<JPH::Constraint> Constraint{};
			// M69: a gear's or rack and pinion's coupling (embedded, as the vehicles' constraints are).
			Scope<PhysicsJointCoupling> Coupling{};
			PhysicsJointType Type = PhysicsJointType::Hinge;
			JPH::BodyID Body{};
			// Invalid for the world.
			JPH::BodyID ConnectedBody{};
			PhysicsJointSettings Settings{};
			// M69: a pulley's maximum length as the world resolved it (a MaxLength of -1: the length at creation).
			float PulleyMaxLength = 0.0f;

			// The constraint the system holds: the coupling or Jolt's.
			[[nodiscard]] JPH::Constraint& GetConstraint() const { return Coupling != nullptr ? static_cast<JPH::Constraint&>(*Coupling) : *Constraint; }
			// Jolt's two-body constraint of every type but the couplings.
			[[nodiscard]] JPH::TwoBodyConstraint& GetTwoBodyConstraint() const { return static_cast<JPH::TwoBodyConstraint&>(*Constraint); }
		};

		struct PhysicsRopeRecord;

		// Whether the live joints `joints` hold `body` (Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md, the p9s-s19
		// record): one of them, whatever its type and settings (a slider's free travel and a distance joint's slack
		// included), joins it to the world or to a Static or Kinematic body, directly or through a chain of joined Dynamic
		// bodies (a rope bridge's middle plank, held through its neighbours to the world). A body joined only to Dynamic
		// bodies is not held, one whose translation is locked included. M69: every type but the couplings, which hold
		// nothing of their own; a pulley's fixed points are in the world, so a pulley holds both its bodies. M70
		// (Docs/Decisions/0094-m70-ropes.md decision 3F): the live ropes `ropes` join bodies too, each attached rope
		// its start's body and its end's (the world for a world point; GetRopeHoldingEdge), so a light platform or
		// bucket hung from a beam is held. Reads the bodies' motion types through `locks` (the world's no-lock
		// interface): main thread, between steps (PhysicsWorldJoints.cpp; CharacterContactRecorder::IsHeld, M55: then
		// the water).
		[[nodiscard]] bool IsHeldByJoints(const std::map<uint32_t, PhysicsJointRecord>& joints, const std::map<uint32_t, PhysicsRopeRecord>& ropes,
			const JPH::BodyLockInterface& locks, const JPH::BodyID& body);

		// One live vehicle of a PhysicsWorld (M44, PhysicsWorldVehicles.cpp). The world owns Jolt's reference-counted objects,
		// each embedded so the system's references never delete it. Members are destroyed in reverse order: the constraint
		// first (the world removed it from the system and its step listeners), then the tester it referenced, then the wheel
		// settings its wheels referenced.
		struct PhysicsVehicleRecord
		{
			std::vector<Scope<JPH::WheelSettingsWV>> Wheels{};
			Scope<JPH::VehicleCollisionTester> Tester{};
			Scope<JPH::VehicleConstraint> Constraint{};
			JPH::BodyID Body{};
		};

		// One wrap run a rope's load path holds between steps (PhysicsRopeRecord::Runs, decision 3C): on a body (or a rope wrap's
		// node), the cable points where the cable meets and leaves it, those points in the body's centre-of-mass space, the
		// cable's material between them (its arc), its bend into the body, the combined friction, and its stick or slip state.
		struct PhysicsRopeRun
		{
			JPH::BodyID Body{};
			// The body's user data (its owner's UUID) and its centre of mass's bits when the run formed (a Foliage's cell bodies
			// share their owner): the hash's name for it.
			uint64_t Owner = 0;
			std::array<uint32_t, 3> Centre{};
			// The rope wrap's node it is (its index in PhysicsWorld::State::RopeNodes), or -1 on a body.
			int32_t Node = -1;
			uint32_t Entry = 0;
			uint32_t Exit = 0;
			glm::vec3 LocalEntry = glm::vec3(0.0f);
			glm::vec3 LocalExit = glm::vec3(0.0f);
			float Arc = 0.0f;
			float Theta = 0.0f;
			float Mu = 0.0f;
			bool Slips = false;
			// +1 while material slides toward the end, -1 toward the start, 0 before it first slid.
			int8_t Direction = 0;
			// While it slides: the material's flow across it at the last step's end (m/s, toward the end positive; the rate of the
			// span's segments after it, from the path bodies' velocities), 0 when it began to, and the steps in a row it flowed
			// slower than RopeStickSpeed without speeding up (UpdateRopeCapstan's stick rule).
			float Flow = 0.0f;
			uint8_t SlowSteps = 0;
			// The cable's material from the entry and exit points to its end (RopeCable::GetMaterialFromEnd): where the run lies
			// along the material (the exit ends its segment), kept through a winch's new point or a new spacing.
			float EntryFromEnd = 0.0f;
			float ExitFromEnd = 0.0f;
			// Whether it continues a run of the step before (the same body or node, its points overlapping), so the load path's
			// materials carry over.
			bool Continues = false;
			// Whether it continues the run of the step before over the same material (its entry and exit at the same points of
			// it): a run whose extent hopped has its load path moved by the hop this step, so its pull waits (PullRopeRuns).
			// Hashed with Slips: it compares with a run the state no longer holds.
			bool Steady = false;
		};

		// One place another rope's link (or this rope's own) touched a rope's link in the last step (its last substep that did).
		struct PhysicsRopeTouch
		{
			uint32_t Link = 0;
			float Along = 0.0f;
			RopeHandle Other{};
			glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
		};

		// A rope wrap (decision 3C): a taut cable (Hanging) bent over another rope's taut span (Supporter) at a node both load
		// paths run through, a massless point kept relative to the supporter's cable anchor, placed before each step at the
		// minimum of the two paths' stretch energy and fixed through it; each side's bend and its capstan state.
		struct PhysicsRopeNode
		{
			RopeHandle Hanging{};
			RopeHandle Supporter{};
			uint32_t HangingPoint = 0;
			uint32_t SupporterPoint = 0;
			glm::vec3 Position = glm::vec3(0.0f);
			float HangingTheta = 0.0f;
			float SupporterTheta = 0.0f;
			float Mu = 0.0f;
			bool HangingSlips = false;
			bool SupporterSlips = false;
			int8_t HangingDirection = 0;
			int8_t SupporterDirection = 0;
			float HangingFlow = 0.0f;
			float SupporterFlow = 0.0f;
			uint8_t HangingSlowSteps = 0;
			uint8_t SupporterSlowSteps = 0;
			// Whether it continues the node of the step before for the same two ropes (their materials carry over).
			bool Continues = false;
		};

		// An impulse a rope's cable gives a Dynamic body at the next step's start: the body, the impulse (N s, world space) and
		// its arm from the body's centre of mass (world space).
		struct PhysicsRopeImpulse
		{
			JPH::BodyID Body{};
			glm::vec3 Impulse = glm::vec3(0.0f);
			glm::vec3 Arm = glm::vec3(0.0f);
		};

		// Two stepping ropes' links that may touch in a step (PhysicsWorld::State::GatherRopePairs): A before B in the solve
		// order (a rope's own links A < B), B's anchor less A's, the side each began on, the ropes' places in the order and their
		// handles, and where they touched.
		struct RopeLinkPair
		{
			PhysicsRopeRecord* A = nullptr;
			uint32_t LinkA = 0;
			PhysicsRopeRecord* B = nullptr;
			uint32_t LinkB = 0;
			glm::vec3 Offset = glm::vec3(0.0f);
			// The direction from B's link to A's when the step began (unit, or zero when they met): the side each keeps.
			glm::vec3 Side = glm::vec3(0.0f);
			uint32_t RopeA = 0;
			uint32_t RopeB = 0;
			RopeHandle HandleA{};
			RopeHandle HandleB{};
			// Where they touched in the last substep that they did.
			std::optional<RopeLinkTouch> Touch{};
		};

		// One live rope of a PhysicsWorld (M70, Docs/Decisions/0094-m70-ropes.md decision 3B; PhysicsWorldRopes.cpp).
		struct PhysicsRopeRecord
		{
			// The load path while both ends are attached, embedded (SetEmbedded) and removed from the system before any body
			// it names; null while either end is free.
			Scope<RopeConstraint> Constraint{};
			RopeCable Cable{};
			// The start's body and the start in its space (relative to its origin); the body is invalid while DestroyBody
			// left the start free, until SetRopeStart or DestroyRope.
			JPH::BodyID Body{};
			glm::vec3 Anchor = glm::vec3(0.0f);
			// The connected end: its body (invalid for a world point), its anchor (in that body's space, else world space),
			// and whether it is attached.
			JPH::BodyID ConnectedBody{};
			glm::vec3 ConnectedAnchor = glm::vec3(0.0f);
			bool Attached = false;
			// The body a free end was let go from (SetRopeEnd, a break), while the end's point lies inside it: the one body that
			// holds a free end inside it (GatherRopeContacts); invalid once the point leaves it, and for an attached end. Hashed
			// by its owner's UUID.
			JPH::BodyID ReleasedFrom{};
			PhysicsRopeSettings Settings{};
			uint32_t Priority = 0;
			// The winch's speed now (m/s, positive pays out).
			float WinchSpeed = 0.0f;
			// Whether the world's jointed pairs count this rope's end bodies (CollideConnected false between two bodies).
			bool KeepsPairApart = false;
			// The cable is formed again at the next step, between where the ends are then (an end teleported).
			bool Reform = false;
			// Sleep: the steps of the cable's still window (0 when none is open), its points when the window began (relative to
			// the cable anchor), whether it sleeps, and whether its air changed since the last step.
			uint32_t StillTicks = 0;
			std::vector<glm::vec3> StillFrom{};
			bool Sleeping = false;
			bool AirChanged = false;
			// The ends' attachments at the start of the step being taken (world space).
			glm::dvec3 StartFrom = glm::dvec3(0.0);
			glm::dvec3 EndFrom = glm::dvec3(0.0);
			// The last step's readings (PhysicsRopeState): the start's tension (the magnitude of its force while the load path
			// pulls), the load path's at the start and its largest span's.
			float Tension = 0.0f;
			float PathTension = 0.0f;
			float MaxTension = 0.0f;
			float PathLength = 0.0f;
			glm::vec3 StartDirection = glm::vec3(0.0f);
			glm::vec3 EndDirection = glm::vec3(0.0f);
			glm::vec3 StartImpulse = glm::vec3(0.0f);
			glm::vec3 EndImpulse = glm::vec3(0.0f);
			float StepDelta = 0.0f;
			bool Broke = false;
			float BreakTension = 0.0f;
			// Its handle (what other ropes' touches and nodes name it by).
			RopeHandle Handle{};
			// This step's body contacts (PhysicsWorld::State::GatherRopeContacts), the bodies their Target indexes, each
			// contact's collider, and the rope touches of the step.
			std::vector<RopeBodyContact> Contacts{};
			std::vector<JPH::BodyID> ContactBodies{};
			std::vector<uint32_t> ContactColliders{};
			std::vector<PhysicsRopeTouch> RopeTouches{};
			// The load path's wraps for the next step: the runs (body runs and rope wraps' nodes, by cable point), each segment's
			// material (one more than the runs), and the cable points the start's and the end's folds reach to (0 and the last
			// point without a fold).
			std::vector<PhysicsRopeRun> Runs{};
			std::vector<float> Materials{};
			uint32_t StartFold = 0;
			uint32_t EndFold = 0;
			bool EndFolded = false;
			// The layout the Materials belong to: the material from each break of the path (its start, each run's exit, its end)
			// to the cable's end, and whether its ends were folded. A step with the same layout moves each segment's material by
			// how far its breaks moved along the cable; a new layout takes the cable's material between its breaks.
			std::vector<float> BreakFromEnd{};
			// The path's material less its cable's between its breaks (m): the model's own length errors that a layout change
			// keeps in the materials rather than stepping a span's stretch, returning to 0 through the first segment while the
			// cable moves along its path (ApplyRopePath). Hashed.
			float MaterialExcess = 0.0f;
			bool PathStartFolded = false;
			bool PathEndFolded = false;
			// Each fold's point on its body (centre-of-mass space), the material from it to the cable's end (-1 without one) and
			// the cable it holds (its points' polyline from the attachment, the path's fold): kept while the fold leaves the cable
			// at the same material.
			glm::vec3 StartFoldPoint = glm::vec3(0.0f);
			float StartFoldFromEnd = -1.0f;
			float StartFoldArc = 0.0f;
			glm::vec3 EndFoldPoint = glm::vec3(0.0f);
			float EndFoldFromEnd = -1.0f;
			float EndFoldArc = 0.0f;
			// The last segment's tension (the end's), beside Tension (the start's).
			float EndTension = 0.0f;
			// Each run's press on its body after the last step (N): its sides' mean tension times its turning, 0 for a rope wrap's
			// node; empty without a load path. Read from the load path each step, never hashed (RopeBodyContact::Press).
			std::vector<float> RunPresses{};
			// Each run's sides' tensions after the last step (N; x before it, y after it), beside RunPresses: what pulls it along its
			// body (PullRopeRuns). Never hashed.
			std::vector<glm::vec2> RunPulls{};
			// The load path's pulls on its runs this step (PullRopeRuns, the cable's RopeCableStepInput::Pulls). Never hashed.
			std::vector<RopeRunPull> Pulls{};
			// What the cable gives its bodies at the next step's start (PrepareRopes), in the order the step found them.
			std::vector<PhysicsRopeImpulse> Pending{};
		};

		// M70: whether the rope `record` joins `current` to another body or the world (an attached rope whose start's body is
		// live: its start's body and its end's), and that other end in `other` (the invalid ID for a world point). The held walk's
		// rope edges (IsHeldByJoints, CharacterContactRecorder).
		[[nodiscard]] bool GetRopeHoldingEdge(const PhysicsRopeRecord& record, const JPH::BodyID& current, JPH::BodyID& other);

	}

	// One PhysicsWorld. Members are destroyed in reverse order: the system (and the bodies still in it) first, then the
	// allocator, the listener and the filters it uses.
	struct PhysicsWorld::State
	{
		PhysicsWorldSpecification Specification{};
		ContactBuffer Contacts;
		// Jolt's three layer filters over Specification.Layers (§9.2 "Layers").
		Detail::PhysicsBroadPhaseLayerMap BroadPhaseLayers{};
		Detail::PhysicsObjectVsBroadPhaseLayerFilter ObjectVsBroadPhaseLayerFilter{ Specification.Layers };
		Detail::PhysicsObjectLayerPairFilter ObjectLayerPairFilter{ Specification.Layers };
		// BodyDescription::CollisionGroup and the mesh-pair rule.
		Detail::PhysicsCollisionGroups CollisionGroups;
		// The bodies CreateBody made, by Jolt body index (grown on demand, at most Specification.Limits.MaxBodies): every body
		// of the world, character inner bodies included.
		std::vector<Detail::PhysicsBodyRecord> Bodies{};
		Detail::PhysicsStepContacts StepContacts;
		Detail::PhysicsContactListener ContactListener{ Contacts, Bodies, StepContacts };
		// The last step's distinct body pairs and sub-shape contacts in contact (GetStats).
		uint32_t LastStepBodyPairs = 0;
		uint32_t LastStepContacts = 0;
		// PHYSICS_LIMIT_EXCEEDED warnings already logged (once per world and limit).
		bool HasWarnedBodies = false;
		bool HasWarnedBodyPairs = false;
		bool HasWarnedContactConstraints = false;
		// --- Joints (M37, PhysicsWorldJoints.cpp) ---------------------------------------------------------------------
		// The live joints by JointHandle value (ordered, so every walk over them is in creation order), the next handle
		// value, the body pairs they keep apart (read by the body-pair hook and the filter during a step; the system and its
		// hook are destroyed first) and the duration of the last step's collision steps (their forces' divisor).
		std::map<uint32_t, Detail::PhysicsJointRecord> Joints{};
		uint32_t NextJoint = 1;
		Detail::PhysicsJointedPairs JointedPairs{};
		Detail::PhysicsJointedPairFilter JointedPairFilter{ JointedPairs };
		float CollisionStepDelta = 0.0f;
		// --- Vehicles (M44, PhysicsWorldVehicles.cpp) ------------------------------------------------------------------
		// The live vehicles by VehicleHandle value (ordered, so every walk over them is in creation order) and the next handle
		// value. Destroyed with the state, after the world's destructor removed them from the system.
		std::map<uint32_t, Detail::PhysicsVehicleRecord> Vehicles{};
		uint32_t NextVehicle = 1;
		// --- Ropes (M70, PhysicsWorldRopes.cpp) ---------------------------------------------------------------------
		// The live ropes by RopeHandle value and the next handle value. Every walk that changes state goes in priority order
		// (OrderRopes), never by handle. Destroyed with the state, after the world's destructor removed their constraints.
		std::map<uint32_t, Detail::PhysicsRopeRecord> Ropes{};
		uint32_t NextRope = 1;
		// This step's rope wraps, in the order the hanging ropes solve (BuildRopeNodes).
		std::vector<Detail::PhysicsRopeNode> RopeNodes{};
		// A TempAllocatorImpl of Specification.Limits.TempAllocatorBytes (§9.1, 16 MB by default) that falls back to the heap
		// when a step needs more, so no content can exhaust it (JPH::TempAllocatorImpl aborts the process when it is full).
		Scope<JPH::TempAllocator> TempAllocator;
		Scope<JPH::PhysicsSystem> System;

		// --- Queries and character contacts --------------------------------------------------------------------------
		// The collider index (ColliderShapeDescription::UserData) of the sub-shape `subShape` (a JPH::SubShapeID value) of a
		// body whose shape is `shape` (§9.2 "Collider identity in compounds", PhysicsShape.h): Detail::ResolveColliderIndex
		// (the rule the contact listener uses too) with the shape's first collider as the single collider. Used by the
		// queries (PhysicsWorldQueries.cpp) and by the character's contact records (CharacterController.cpp); defined in
		// PhysicsWorldQueries.cpp. Any thread: reads only the immutable shape.
		[[nodiscard]] static uint32_t ResolveColliderUserData(const PhysicsShape& shape, uint32_t subShape);

		// --- Joints (M37; defined in PhysicsWorldJoints.cpp) ------------------------------------------------------------
		// Destroys every joint of `body` (DestroyBody calls it before it removes the body), waking the bodies they joined.
		// M69: every coupling over the body first.
		void DestroyJointsOf(const JPH::BodyID& body);
		// Tells every joint of `body` that its centre of mass moved by `deltaCenterOfMass` in body space (SetShape).
		void NotifyJointsShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass);
		// Removes every joint from the system without waking anything (the world's destructor, before its bodies; M69: the
		// couplings first).
		void DestroyAllJoints();
		// M69: marks every coupling over `body` (a coupled joint's body or connected body) to mesh again where its joints are at
		// its next velocity setup (SetPose: a placed body).
		void NotifyJointsPlaced(const JPH::BodyID& body);
		// M69: destroys every coupling that names `joint` (before the joint goes), waking its bodies.
		void DestroyCouplingsOf(uint32_t joint);
		// M69: removes the joint `found` names from the system and the tables, waking its bodies unless `wake` is false; the
		// caller refreshes the simulation shape filter.
		void RemoveJoint(std::map<uint32_t, Detail::PhysicsJointRecord>::iterator found, bool wake);

		// --- Vehicles (M44; defined in PhysicsWorldVehicles.cpp) ---------------------------------------------------------
		// Removes a vehicle's step listener and constraint from the system (its record is erased by the caller).
		void RemoveVehicle(Detail::PhysicsVehicleRecord& record);
		// Destroys the vehicle of `body` (DestroyBody calls it before the body's joints and the body), waking nothing.
		void DestroyVehiclesOf(const JPH::BodyID& body);
		// Removes every vehicle from the system without waking anything (the world's destructor, before its joints).
		void DestroyAllVehicles();

		// --- Ropes (M70; defined in PhysicsWorldRopes.cpp) ---------------------------------------------------------------
		// The live ropes in solve order: by priority, then by handle.
		[[nodiscard]] std::vector<Detail::PhysicsRopeRecord*> OrderRopes();
		// Frees every rope end `body` holds (DestroyBody calls it before the body): a rope's connected end hangs free, a
		// start waits for SetRopeStart; their constraints go, the other bodies woken.
		void FreeRopeEndsOf(const JPH::BodyID& body);
		// Tells every rope of `body` that its centre of mass moved by `deltaCenterOfMass` in body space (SetShape, SetBodyMass).
		void NotifyRopesShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass);
		// Marks every rope of `body` to form its cable again at the next step, and drops every run on it (SetPose: a teleport).
		void MarkRopesPlaced(const JPH::BodyID& body);
		// Drops every wrap run on `body` from the ropes' load paths, in solve order (DestroyBody, before the body; SetPose): each
		// run's two segments become one (the second's material, which holds the run's arc, added to the first's) and the rest of
		// the path is set again, so no load path keeps a pointer to the body; the rope wakes.
		void DropRopeRunsOn(const JPH::BodyID& body);
		// Removes every rope's constraint from the system without waking anything (the world's destructor, before the rest).
		void DestroyAllRopes();
		// Before Jolt's update: what each cable gave its bodies in the last step, the rope wraps' nodes, each rope's ends where the
		// step starts.
		void PrepareRopes();
		// After Jolt's update: each rope's readings and break, then its cable over `deltaTime`, in priority order.
		void StepRopes(float deltaTime);
		// Removes `record`'s load path from the system (and its pair from the jointed pairs), waking its bodies.
		void RemoveRopeConstraint(Detail::PhysicsRopeRecord& record);
		// Makes `record`'s load path when both of its ends are attached (its start's body live), with its settings and
		// priority, keeping its end bodies apart when CollideConnected is false.
		void AddRopeConstraint(Detail::PhysicsRopeRecord& record);
		// Where `record`'s ends are now (world space): the start's attachment (the cable's first point while the start is
		// free) and the end's; false for a free end.
		[[nodiscard]] bool GetRopeEnds(const Detail::PhysicsRopeRecord& record, glm::dvec3& start, glm::dvec3& end) const;
		// Forms `record`'s cable again at rest between its ends now.
		void FormRopeCable(Detail::PhysicsRopeRecord& record) const;
		// After every formation of `record`'s cable (RopeCable::Form): each point after the first, but a pinned end's, whose link
		// from the point before it runs through a body other than its ends' own for more than four radii moves onto the face that
		// link enters by, unless it lies beyond the body and the cable as formed never comes back into it, or it lies pinched
		// between that body and another (PhysicsWorldRopes.cpp).
		void ClearRopeFormation(Detail::PhysicsRopeRecord& record) const;
		// Wakes `record`'s cable and its bodies.
		void WakeRope(Detail::PhysicsRopeRecord& record);
		// The attach rule (decision 3E): a path longer than Length sets Length to it, at most MaxLength.
		static void ApplyRopeAttachRule(const glm::dvec3& start, const glm::dvec3& end, PhysicsRopeSettings& settings);
		[[nodiscard]] static bool IsRopePointNear(const glm::dvec3& a, const glm::dvec3& b, double distance);
		// The record's body contacts for this step: one broad-phase query of the cable's swept box on its layer, then each
		// link's capsule and each point's sphere against each candidate body in that body's frame, in canonical order
		// (DetectRopeWraps reads them).
		void GatherRopeContacts(Detail::PhysicsRopeRecord& record, float deltaTime, const glm::dvec3& start, const glm::dvec3* end);
		// Before the cable's step: each steady body run's pull, its sides' tensions across the cable in the body's surface, as a
		// force on the cable between the nodes either side with the reach to its statics under that pull, its cone and the
		// cable's weight (decision 3D).
		void PullRopeRuns(Detail::PhysicsRopeRecord& record, const glm::vec3& gravity);
		// The link pairs of the stepping ropes `ropes` (in solve order) that may touch this step, in canonical order.
		[[nodiscard]] std::vector<Detail::RopeLinkPair> GatherRopePairs(std::span<Detail::PhysicsRopeRecord* const> ropes, float deltaTime) const;
		// After Jolt's step: the capstan's stick and slip and the sliding spans' material.
		void UpdateRopeCapstan(Detail::PhysicsRopeRecord& record);
		// After the cables' step: a rope's body wraps and folds for the next step.
		void DetectRopeWraps(Detail::PhysicsRopeRecord& record);
		// After every cable's wraps: the rope wraps between them, each a node run on both ropes.
		void BuildRopeNodes(std::span<Detail::PhysicsRopeRecord* const> ropes);
		// The node runs' capstan state back on their nodes.
		void KeepRopeNodeStates(const Detail::PhysicsRopeRecord& record);
		// Before Jolt's update: each node at the minimum of its ropes' stretch energy.
		void PlaceRopeNodes();
		// The load path for the next step from the wraps, folds, nodes and materials; a step of `deltaTime` (0 for an edit's)
		// also moves the path's material by its share of the way back to its cable's.
		void ApplyRopePath(Detail::PhysicsRopeRecord& record, float deltaTime);
		// No wraps, folds or materials: the load path straight between the attachments, of the whole Length.
		void ClearRopePath(Detail::PhysicsRopeRecord& record);
		// A new Length (`delta` from the last, the winch's or a setting's) or SegmentLength in `settings`: the start's segment
		// takes the change unless the start is folded, and the cable's material follows.
		void ChangeRopeLength(Detail::PhysicsRopeRecord& record, const PhysicsRopeSettings& settings, float delta);
	};

}
