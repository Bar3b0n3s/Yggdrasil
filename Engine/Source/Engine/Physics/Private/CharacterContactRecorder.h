#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/ContactBuffer.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/SubShapeID.h>

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

// The character's CharacterContactListener (Architecture §9.6): it records the contacts a CharacterVirtual begins and ends
// while CharacterController::Update runs it, and nothing else. CharacterController turns the records into ContactEvents
// (FromCharacter) in the world's ContactBuffer once the update returned, so the character's entity and the other body
// receive collision events with the same sorting and exit rules as bodies (§9.4); it resolves the other body's collider
// then, with no body locked.
//
// What it records: character-versus-body contacts that Jolt reports through OnContactAdded and OnContactRemoved (one each
// per sub-shape contact: CharacterVirtual tracks the contacts it reported and reports each removal once). Sensors are
// refused in OnContactValidate, so they never reach the character's contact list: triggers detect the character through
// its inner body and the world's ContactListener instead (§9.2, §9.6), and a trigger pair is never reported twice. Contacts
// with other characters do not arise (no CharacterVsCharacterCollision is installed).
//
// Light bodies (M34, Docs/Decisions/0049-m34-characters-input.md decision 2; M48,
// Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decisions 3 and 4; the p9s-s19 record of
// Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md): a Dynamic body lighter than the character
// (IsLighterThanCharacter) never pushes it, so the recorder turns
// CharacterContactSettings::mCanPushCharacter off for one in OnContactAdded and OnContactPersisted, but for a contact
// of the body the character stands on (its walkable ground of the last update) whose normal is walkable: that body
// supports the character, Jolt's contact plane and penetration recovery holding it on the surface, so a deck rising
// under it lifts it and an overlap is pushed out within the update. The decision is one per collider of the body
// (Jolt's sub-shape), taken at the contact's first meeting in ExtendedUpdate, or its second when the contact is new to
// the update (Jolt asks OnContactPersisted once more then), and taken again in the controller's own stair step, which
// reads the ground this update found; Jolt reuses it for that collider's later meetings. A box or a convex hull is one
// collider and meets the capsule in one contact a pass, so a compound's walkable floor supports the character while its
// wall, a steep face, is met with no push and no recovery, as if the body stood still. The character still pushes every
// light body (mCanReceiveImpulses stays on). Nor does the character climb a loose light body, one that neither joints nor
// the water hold (IsHeld), by sliding up a surface of it that faces upwards: OnContactSolve meets such a contact as a vertical
// wall, so the character's motion into the body stops and its vertical motion stays as it was, except on the body the
// character stands on, which it moves across as Jolt slides it, and, while the character stands on a light body, on
// another light body's walkable face, which it walks onto as onto any ground (the next plank of a bridge); and whatever
// the wall leaves moving into the contact's plane (a fall onto a steep face) slides along the plane, never lifting the
// character, so the solver never leaves it hanging on the face. A held light body (IsHeld: the p9s-s19 record's joints,
// any live joint, of any type and with any limits, joining it to the world or to a Static or Kinematic body, directly or
// through joined Dynamic bodies, a rope bridge's plank, a hinged ramp, a tethered crate, a cart on a rail; or M55's water,
// Docs/Decisions/0075-m55-riding-and-seating.md decision 3E, which floats it with room for the character, a raft or a
// dinghy) is no wall: Jolt's slide carries the character up its walkable faces and low edges from any ground, and
// CharacterController's stair step climbs its higher ones (CharacterController.cpp).
//
// The ridden body's frame (M55, Docs/Decisions/0075-m55-riding-and-seating.md decision 3B, and the W55.1 review's
// finding 1): while CharacterController::Update rides a body (SetRiddenBody), OnAdjustBodyVelocity reports every moving body
// (Dynamic or Kinematic, not a character's inner body) to the character with the ridden body's velocity at it taken off, so
// Jolt, which reads every body velocity it uses through it (contact planes and their pushes, the supporting contact, the
// ground velocity), runs the update wholly in the ridden body's frame: that body is at rest, and so is whatever moves with
// it (cargo, a jointed hatch, a cabin carried along), which therefore never shoves, squeezes or recedes from the character.
// A Static body keeps its zero velocity. Ride moves the character with the body after the world step.
//
// Private to the Physics module. Main thread only: CharacterVirtual calls it synchronously from ExtendedUpdate, in an order
// that depends only on the world's state, so the records are deterministic.

namespace Engine {

	namespace Detail {

		struct PhysicsBodyRecord;
		struct PhysicsJointRecord;
		struct PhysicsRopeRecord;

	}

	// One contact of a character that began or ended.
	struct CharacterContactRecord
	{
		ContactEventKind Kind = ContactEventKind::Added;
		JPH::BodyID Body{};
		JPH::SubShapeID SubShape{};
		// Added only, world space: the contact point on the body, the normal from the character towards the body (unit) and
		// the relative speed along it (positive when approaching). Finite.
		JPH::RVec3 Point = JPH::RVec3::sZero();
		JPH::Vec3 Normal = -JPH::Vec3::sAxisY();
		float RelativeNormalSpeed = 0.0f;
	};

	// Whether `body` is a Dynamic body lighter than a character of `characterMass` kg (its mass below the character's
	// CharacterControllerDescription::Mass): such a body moves the character only by supporting it where it stands on it
	// (M48, see the file comment); the character pushes it, never steps up onto it unless joints or the water hold it
	// (CharacterContactRecorder::IsHeld, the p9s-s19 record and M55) and puts at most the body's own weight on it
	// (CharacterController.h, M34). A body whose translation is locked has no finite mass and is never light.
	[[nodiscard]] bool IsLighterThanCharacter(const JPH::Body& body, float characterMass);
	// The same for the body `body` read through `locks`; false for a body that no longer exists. Main thread, between
	// steps: the character's update reads through the world's no-lock interface, as CharacterVirtual's own pushes do.
	[[nodiscard]] bool IsLighterThanCharacter(const JPH::BodyLockInterface& locks, const JPH::BodyID& body, float characterMass);
	// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3E): whether the water holds `body` up with room for a character
	// of `characterMass` kg: its record's float capacity (Detail::PhysicsBodyRecord::FloatCapacity, its last buoyancy
	// application's, which submerged part of it) is at least its mass plus the character's. False for a body that is not
	// Dynamic, has no record or cannot translate. Callable while Jolt holds the body locked (it reads the body and the records,
	// written only between steps).
	[[nodiscard]] bool IsHeldByWater(const std::vector<Detail::PhysicsBodyRecord>& bodies, const JPH::Body& body, float characterMass);

	class CharacterContactRecorder final : public JPH::CharacterContactListener
	{
	public:
		// `locks` (a documented back-reference to the world's no-lock interface, which outlives the recorder) reads the mass
		// of the bodies the character touches; `joints` (a documented back-reference to the world's live joints, which
		// outlive it too) and `ropes` (M70, the world's live ropes, the same) tell which of them joints and ropes hold, and
		// `bodies` (M55, a documented back-reference to the world's body records, which outlive it too) which of them the water
		// holds (IsHeld).
		CharacterContactRecorder(const JPH::BodyLockInterface& locks, const std::map<uint32_t, Detail::PhysicsJointRecord>& joints,
			const std::map<uint32_t, Detail::PhysicsRopeRecord>& ropes, const std::vector<Detail::PhysicsBodyRecord>& bodies);

		CharacterContactRecorder(const CharacterContactRecorder&) = delete;
		CharacterContactRecorder& operator=(const CharacterContactRecorder&) = delete;

		// Refuses sensors (see the file comment).
		bool OnContactValidate(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact) override;
		// Records the contact; a light body cannot push the character but where it supports it (see the file comment).
		void OnContactAdded(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact, JPH::CharacterContactSettings& settings) override;
		// A light body cannot push the character but where it supports it (see the file comment); nothing is recorded.
		void OnContactPersisted(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact,
			JPH::CharacterContactSettings& settings) override;
		// A loose light body's upward-facing surface is a vertical wall to the character (see the file comment).
		void OnContactSolve(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& subShape,
			JPH::RVec3Arg contactPosition, JPH::Vec3Arg contactNormal, JPH::Vec3Arg contactVelocity, const JPH::PhysicsMaterial* contactMaterial,
			JPH::Vec3Arg characterVelocity, JPH::Vec3& newCharacterVelocity) override;
		void OnContactRemoved(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& subShape) override;
		// M55: every moving body's velocity in the ridden body's frame (see the file comment); unchanged without a ridden body.
		void OnAdjustBodyVelocity(const JPH::CharacterVirtual* character, const JPH::Body& body, JPH::Vec3& linearVelocity, JPH::Vec3& angularVelocity) override;

		// M55: the body the character's update rides (an invalid ID for none) with its linear and angular velocity and its
		// centre of mass as the update begins, whose frame OnAdjustBodyVelocity reports every moving body in.
		// CharacterController::Update sets it before the update moves the character and clears it at the update's end. Main
		// thread.
		void SetRiddenBody(const JPH::BodyID& body, JPH::Vec3Arg linearVelocity = JPH::Vec3::sZero(), JPH::Vec3Arg angularVelocity = JPH::Vec3::sZero(),
			JPH::RVec3Arg centerOfMass = JPH::RVec3::sZero());

		// The records since the last Drain, in callback order, and empties the list.
		[[nodiscard]] std::vector<CharacterContactRecord> Drain();

		// The p9s-s19 record (Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md): whether `body` is held, so that the
		// character climbs it as any ground rather than push it aside, and (M55) rides it (see the file comment): held by
		// joints (Detail::IsHeldByJoints: any live joint, of any type and with any limits, or M70's attached rope, joins it to the
		// world or to a Static or Kinematic body, directly or through joined Dynamic bodies), or, M55 (Docs/Decisions/0075-m55-riding-and-seating.md
		// decision 3E), by the water (IsHeldByWater for a character of `characterMass` kg). Found once per body in an update and
		// kept until BeginUpdate. Main thread.
		[[nodiscard]] bool IsHeld(const JPH::BodyID& body, float characterMass);
		// Forgets what IsHeld found: CharacterController::Update calls it as each update begins, since joints are created and
		// destroyed, and buoyancy applied, only between updates.
		void BeginUpdate();
	private:
		// M55 (the lead's decision on the W55.1 review): whether joints join `body`, directly or through joined Dynamic bodies,
		// to a Dynamic body the water holds for a character of `characterMass` kg (IsHeldByWater): a plank fixed on a floating
		// hull. A walk over the world's joints in creation order, then its ropes (M70), as Detail::IsHeldByJoints walks them.
		[[nodiscard]] bool IsJoinedToFloatingBody(const JPH::BodyID& body, float characterMass) const;
		// Turns mCanPushCharacter off for a light body, but for the walkable surface of the one the character stands on.
		void ApplyLightBodyRule(const JPH::CharacterVirtual& character, const JPH::CharacterContact& contact, JPH::CharacterContactSettings& settings) const;
	private:
		const JPH::BodyLockInterface* m_Locks = nullptr;
		const std::map<uint32_t, Detail::PhysicsJointRecord>* m_Joints = nullptr;
		const std::map<uint32_t, Detail::PhysicsRopeRecord>* m_Ropes = nullptr; // M70
		std::vector<CharacterContactRecord> m_Records;
		const std::vector<Detail::PhysicsBodyRecord>* m_Bodies = nullptr;
		// IsHeld's answers in this update, in the order asked.
		std::vector<std::pair<JPH::BodyID, bool>> m_Held;
		// M55: SetRiddenBody's body and its motion.
		JPH::BodyID m_RiddenBody{};
		JPH::Vec3 m_RiddenLinearVelocity = JPH::Vec3::sZero();
		JPH::Vec3 m_RiddenAngularVelocity = JPH::Vec3::sZero();
		JPH::RVec3 m_RiddenCenterOfMass = JPH::RVec3::sZero();
	};

}
