#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/ContactBuffer.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsWorld.h"
#include "Engine/Physics/Private/PhysicsCollisionGroups.h"
#include "Engine/Physics/Private/PhysicsContactListener.h"
#include "Engine/Physics/Private/PhysicsEdgeRemoval.h"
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
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

#include <cstdint>
#include <map>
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
		// body's motion relative to what it is joined to.
		struct PhysicsJointRecord
		{
			JPH::Ref<JPH::TwoBodyConstraint> Constraint{};
			PhysicsJointType Type = PhysicsJointType::Hinge;
			JPH::BodyID Body{};
			// Invalid for the world.
			JPH::BodyID ConnectedBody{};
			PhysicsJointSettings Settings{};
		};

		// Whether the live joints `joints` hold `body` (Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md, the p9s-s19
		// record): one of them, whatever its type and settings (a slider's free travel and a distance joint's slack
		// included), joins it to the world or to a Static or Kinematic body, directly or through a chain of joined Dynamic
		// bodies (a rope bridge's middle plank, held through its neighbours to the world). A body joined only to Dynamic
		// bodies is not held, one whose translation is locked included. Reads the bodies' motion types through `locks` (the
		// world's no-lock interface): main thread, between steps (PhysicsWorldJoints.cpp;
		// CharacterContactRecorder::IsHeld, M55: then the water).
		[[nodiscard]] bool IsHeldByJoints(const std::map<uint32_t, PhysicsJointRecord>& joints, const JPH::BodyLockInterface& locks, const JPH::BodyID& body);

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
			PhysicsRopeSettings Settings{};
			uint32_t Priority = 0;
			// The winch's speed now (m/s, positive pays out).
			float WinchSpeed = 0.0f;
			// Whether the world's jointed pairs count this rope's end bodies (CollideConnected false between two bodies).
			bool KeepsPairApart = false;
			// The cable is formed again at the next step, between where the ends are then (an end teleported).
			bool Reform = false;
			// Sleep: the ticks the cable has stayed still, whether it sleeps, and whether its air changed since the last step.
			uint32_t StillTicks = 0;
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
		};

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
		void DestroyJointsOf(const JPH::BodyID& body);
		// Tells every joint of `body` that its centre of mass moved by `deltaCenterOfMass` in body space (SetShape).
		void NotifyJointsShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass);
		// Removes every joint from the system without waking anything (the world's destructor, before its bodies).
		void DestroyAllJoints();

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
		// Marks every rope of `body` to form its cable again at the next step (SetPose: a teleport).
		void MarkRopesPlaced(const JPH::BodyID& body);
		// Removes every rope's constraint from the system without waking anything (the world's destructor, before the rest).
		void DestroyAllRopes();
		// Before Jolt's update: each rope's ends where the step starts.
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
		// Wakes `record`'s cable and its bodies.
		void WakeRope(Detail::PhysicsRopeRecord& record);
		// The attach rule (decision 3E): a path longer than Length sets Length to it, at most MaxLength.
		static void ApplyRopeAttachRule(const glm::dvec3& start, const glm::dvec3& end, PhysicsRopeSettings& settings);
		[[nodiscard]] static bool IsRopePointNear(const glm::dvec3& a, const glm::dvec3& b, double distance);
	};

}
