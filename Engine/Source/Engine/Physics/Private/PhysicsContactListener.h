#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/ContactBuffer.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsWorld.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/SubShapeID.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

// The world's JPH::ContactListener (Architecture §9.4) and the per-body data it reads: Jolt calls it on its worker threads
// during PhysicsSystem::Update, and it only appends records to the world's ContactBuffer, counts the step's contacts for the
// limit diagnostics and remembers the speculative contacts that have not touched yet; nothing else happens on workers.
// Contact listener code runs while Jolt holds every body locked and, in MSVC Debug, with floating-point exceptions enabled,
// so it never locks a body and never produces NaN or Inf (§9.1). Private to the Physics module.
//
// Speculative contacts (Physics/ContactBuffer.h, Docs/Decisions/0031-m20-contract.md decision 3): an Added record carries
// whether the contact touches (PhysicsContactTouches); a contact added without touching is remembered until Jolt removes it
// or it touches, and at the first collision step in which OnContactPersisted finds it touching the listener appends one
// Touched record. Which contacts are remembered depends only on the contacts Jolt reports, never on the order its threads
// report them in, so the records stay deterministic once sorted.
//
// Collider surfaces (M36, Docs/Decisions/0053-m36-contact-surfaces.md decision 2; PhysicsWorld::SetColliderSurfaces): in
// OnContactAdded and OnContactPersisted (which Jolt calls with freshly combined settings for every new, cached and
// continuous-collision contact), a contact of which a side's collider has a surface in its body's record gets its
// settings from both sides (ApplySurfaces), each a function of the pair's records and bodies alone, so the result does not
// depend on Jolt's threads. A contact neither of whose colliders has a surface is left as Jolt combined it. M54
// (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H; PhysicsWorld::SetLayerSurfaces): on a height field side whose
// body record holds layer surfaces, the surface of its sub-shape's cell layer (the cell's material index in the field,
// ResolveSubShapeLayer) takes the collider surface's place, read from the immutable shape and the records alone.

namespace Engine {

	namespace Detail {

		// What the world keeps about a body it created (PhysicsWorld::CreateBody), indexed by the body's Jolt index. The main
		// thread writes it between steps; the contact listener reads it during steps. Every body of the world has one,
		// character inner bodies included; a slot whose ID is invalid or names another body is free.
		struct PhysicsBodyRecord
		{
			JPH::BodyID ID{};
			// The shape it was created with or last given (PhysicsWorld::GetShape).
			Ref<const PhysicsShape> Shape{};
			// BodyDescription::Mass of a Dynamic body, which PhysicsWorld::SetShape keeps.
			float Mass = 0.0f;
			// BodyDescription::CollisionGroup, which a new shape's CollisionGroup keeps.
			uint64_t CollisionGroup = 0;
			// The collider index every hit on a one-collider shape reports (ColliderShapeDescription::UserData); unused for a
			// compound, whose sub-shapes carry their own.
			uint32_t Collider = 0;
			bool IsSensor = false;
			// BodyDescription::MotionQuality was LinearCast: the body casts whenever its shape has an inner radius
			// (PhysicsWorld::SetShape decides again for a new shape).
			bool WantsLinearCast = false;
			// BodyDescription::SpheresAsDiscs of a Dynamic body, which PhysicsWorld::SetShape keeps.
			bool SpheresAsDiscs = false;
			// M44: BodyDescription::MassOverride of a Dynamic body (the identity for any other), which PhysicsWorld::SetShape keeps
			// and applies to the new shape.
			PhysicsMassOverride MassOverride{};
			// M36: the surfaces of the body's colliders (PhysicsWorld::SetColliderSurfaces), sorted by collider, at most one
			// each; empty for a body without any (every body until it is given some).
			std::vector<PhysicsColliderSurface> Surfaces{};
			// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3E): the float capacity of a Dynamic body, in kg, as its
			// last PhysicsWorld::ApplyBuoyancy found it: BuoyancyScale * Density * its total volume (the water it would displace
			// whole) when that application submerged part of it, 0 when it submerged none; 0 for a body never applied. A body
			// whose capacity is at least its mass plus a character's is held by the water for that character
			// (CharacterContactRecorder::IsHeld).
			float FloatCapacity = 0.0f;
			// M54: the layer surfaces of the body's height field colliders (PhysicsWorld::SetLayerSurfaces), sorted by
			// (collider, layer), at most one each; empty for a body without any.
			std::vector<PhysicsLayerSurface> LayerSurfaces{};
		};

		// M36: the record of the body `body` names, or null when it has none (a free or reused slot). Any thread, while no
		// record is written (the main thread writes them only between steps).
		[[nodiscard]] const PhysicsBodyRecord* FindPhysicsBodyRecord(const std::vector<PhysicsBodyRecord>& bodies, const JPH::BodyID& body);

		// M36: the surface of the collider `collider` in `record` (PhysicsBodyRecord::Surfaces), or null. Any thread.
		[[nodiscard]] const PhysicsColliderSurface* FindColliderSurface(const PhysicsBodyRecord& record, uint32_t collider);

		// M54: the surface of layer `layer` of the collider `collider` in `record` (PhysicsBodyRecord::LayerSurfaces), or
		// null. Any thread.
		[[nodiscard]] const PhysicsLayerSurface* FindLayerSurface(const PhysicsBodyRecord& record, uint32_t collider, uint32_t layer);

		// M54: whether `subShape` names a sub-shape of `shape` (Jolt's shapes assert on decoding any other ID): it uses at most
		// the shape's sub-shape ID bits with every bit above them set, names a sub-shape of a compound and, below a height
		// field, one of its cells (the W54.1 review's finding 4). Any thread.
		[[nodiscard]] bool IsSubShapeIDOf(const JPH::Shape& shape, const JPH::SubShapeID& subShape);

		// M54: the terrain layer of `subShape` on a body whose Jolt shape is `shape`: the cell layer of the height field
		// sub-shape (the cell's material index in a field with cell layers, PhysicsShape.h), or NoTerrainLayer for any other
		// sub-shape, a field without cell layers and an ID IsSubShapeIDOf refuses. Any thread: reads only the immutable shape.
		[[nodiscard]] uint32_t ResolveSubShapeLayer(const JPH::Shape& shape, const JPH::SubShapeID& subShape);

		// The collider index of `subShape` on a body whose Jolt shape is `shape` (PhysicsShape.h "Collider identity"): for a
		// compound, the compound's sub-shape user data of the SubShapeID's first level (never the leaf's own user data, which
		// colliders sharing a cached shape have in common); for any other shape, or an ID that names no sub-shape of the
		// compound, `singleCollider` (the one collider's UserData). M44: a body's OffsetCenterOfMassShape (its mass override,
		// UnwrapBodyShape) is seen through first; it passes sub-shape IDs through unchanged. The one rule behind contacts,
		// query hits and character contacts. Any thread: reads only the immutable shape.
		[[nodiscard]] uint32_t ResolveColliderIndex(const JPH::Shape& shape, const JPH::SubShapeID& subShape, uint32_t singleCollider);

		// The collider index of `subShape` on `body` (ResolveColliderIndex with the one collider of the body's record; 0 for a
		// body without a record). Callable while Jolt holds the body locked (it only reads the body's shape and the records).
		[[nodiscard]] uint32_t ResolvePhysicsCollider(const std::vector<PhysicsBodyRecord>& bodies, const JPH::Body& body, const JPH::SubShapeID& subShape);

		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): the friction of the ground a vehicle's wheel stands on, its
		// body `body` and sub-shape `subShape`: M54, the surface friction of the sub-shape's terrain layer on its collider
		// (ResolveSubShapeLayer, then FindLayerSurface) when the body has one; else the surface friction of the collider there
		// (ResolvePhysicsCollider, then FindColliderSurface); else the body's own friction (a terrain's implicit static body has
		// its TerrainCollider's). The one resolver of a wheel's ground. Callable from a vehicle's step listener while Jolt holds
		// the body locked (it only reads the body, its shape and the records, written only between steps).
		[[nodiscard]] float ResolveGroundFriction(const std::vector<PhysicsBodyRecord>& bodies, const JPH::Body& body, const JPH::SubShapeID& subShape);

		// The key of a sub-shape contact: (body pair, sub-shape pair), each packed with the lower body ID's half first, so a
		// contact has one key whichever order Jolt reports its bodies in. Pure; any thread.
		[[nodiscard]] std::pair<uint64_t, uint64_t> MakePhysicsContactKey(const JPH::BodyID& body1, const JPH::SubShapeID& subShape1,
			const JPH::BodyID& body2, const JPH::SubShapeID& subShape2);

		// Whether a contact touches (Physics/ContactBuffer.h, Docs/Decisions/0031-m20-contract.md decision 3): a sensor contact
		// always (Jolt adds sensor contacts only for overlapping shapes); any other when its manifold's penetration depth is at
		// least 0, or when Jolt's solver acts on it within the collision step, its relative normal speed (positive when
		// approaching) times the collision step's delta time being at least its separation (the negated penetration depth).
		// Jolt applies a speculative contact's impulse and restitution by that test (ContactConstraintManager's
		// CalculateNonPenetrationConstraintProperties), so a body that bounces or stops on a speculative contact touches at
		// that step. Pure; any thread.
		[[nodiscard]] bool PhysicsContactTouches(bool isSensor, float penetrationDepth, float relativeNormalSpeed, float collisionStepDelta);

		// The contacts of the last step, counted by the listener for PhysicsWorldStats and the limit diagnostics: each
		// sub-shape contact (manifold) and each body pair that reported OnContactAdded or OnContactPersisted. Thread-safe.
		class PhysicsStepContacts
		{
		public:
			PhysicsStepContacts() = default;

			PhysicsStepContacts(const PhysicsStepContacts&) = delete;
			PhysicsStepContacts& operator=(const PhysicsStepContacts&) = delete;

			// Main thread, before a step.
			void Reset();
			// Any thread, during a step.
			void Record(const JPH::BodyID& body1, const JPH::SubShapeID& subShape1, const JPH::BodyID& body2, const JPH::SubShapeID& subShape2);
			// Main thread, after a step: the distinct body pairs and sub-shape contacts recorded since Reset.
			[[nodiscard]] std::pair<uint32_t, uint32_t> CountBodyPairsAndContacts();
		private:
			std::mutex m_Mutex; // guards m_Contacts
			// (body pair, sub-shape pair) of each record, the lower body ID first.
			std::vector<std::pair<uint64_t, uint64_t>> m_Contacts;
		};

		class PhysicsContactListener final : public JPH::ContactListener
		{
		public:
			// Documented back-references to members of the same PhysicsWorld, which outlive the listener's registration.
			PhysicsContactListener(ContactBuffer& buffer, const std::vector<PhysicsBodyRecord>& bodies, PhysicsStepContacts& stepContacts);

			PhysicsContactListener(const PhysicsContactListener&) = delete;
			PhysicsContactListener& operator=(const PhysicsContactListener&) = delete;

			// Main thread, before each world step: the delta time of one collision step (the step's delta over its collision
			// steps, as Jolt divides it), which the touching test uses.
			void SetCollisionStepDelta(float deltaTime);

			void OnContactAdded(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override;
			// Counts the contact; appends one Touched record when it is a speculative contact that touches now.
			void OnContactPersisted(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override;
			void OnContactRemoved(const JPH::SubShapeIDPair& subShapePair) override;
		private:
			// A sub-shape contact (MakePhysicsContactKey).
			using ContactKey = std::pair<uint64_t, uint64_t>;

			// Whether the record of `body` says it is a sensor (Removed records, whose bodies Jolt does not let it touch).
			[[nodiscard]] bool IsRecordedSensor(const JPH::BodyID& body) const;
			// The Added or Touched record of a manifold, its Touching set by PhysicsContactTouches.
			[[nodiscard]] ContactEvent MakeRecord(ContactEventKind kind, const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold) const;
			// M36: when a side's collider of the manifold has a surface, sets the contact's combined friction (the geometric
			// mean), combined restitution (the larger) and relative linear surface velocity (body 2's side's minus body 1's,
			// each turned by its body's rotation) from both sides, each side's value its surface's or else its body's; a sensor
			// contact, or one without a surface on either collider, is left as Jolt combined it.
			void ApplySurfaces(const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) const;
		private:
			ContactBuffer* m_Buffer = nullptr;
			const std::vector<PhysicsBodyRecord>* m_Bodies = nullptr;
			PhysicsStepContacts* m_StepContacts = nullptr;
			// Written on the main thread between steps, read by workers during them.
			float m_CollisionStepDelta = 1.0f / 60.0f;
			// The contacts added without touching that have neither touched nor been removed since.
			std::mutex m_SpeculativeMutex; // guards m_Speculative
			std::set<ContactKey> m_Speculative;
			// m_Speculative's size, so OnContactPersisted skips the lock while no contact waits (the common case). A contact's
			// own Added callback happens before its Persisted callbacks (Jolt's step phases are separated by job barriers), so
			// a stale count can only concern other contacts.
			std::atomic<size_t> m_SpeculativeCount = 0;
		};

	}

}
