#include "EnginePCH.h"
#include "Engine/Physics/Private/CharacterContactRecorder.h"

#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/Private/PhysicsContactListener.h"
#include "Engine/Physics/Private/PhysicsWorldState.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/MotionProperties.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Engine {

	namespace Utils {

		[[nodiscard]] static bool IsFinite(JPH::Vec3Arg value)
		{
			return std::isfinite(value.GetX()) && std::isfinite(value.GetY()) && std::isfinite(value.GetZ());
		}

		// The length below which a contact normal's horizontal part has no direction: the surface faces straight up or down.
		constexpr float MinWallNormalLength = 1.0e-3f;

		// Whether `character`'s last update stood on `body`: its walkable ground (Jolt's OnGround and ground body), which both
		// light-body rules except.
		[[nodiscard]] static bool StandsOn(const JPH::CharacterVirtual& character, const JPH::BodyID& body)
		{
			return character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && character.GetGroundBodyID() == body;
		}

	}

	bool IsLighterThanCharacter(const JPH::Body& body, float characterMass)
	{
		if (!body.IsDynamic())
			return false;
		// mass < characterMass, without dividing: Jolt keeps the inverse mass (0 when translation is locked).
		return body.GetMotionProperties()->GetInverseMass() * characterMass > 1.0f;
	}

	bool IsLighterThanCharacter(const JPH::BodyLockInterface& locks, const JPH::BodyID& body, float characterMass)
	{
		const JPH::BodyLockRead lock(locks, body);
		return lock.SucceededAndIsInBroadPhase() && IsLighterThanCharacter(lock.GetBody(), characterMass);
	}

	bool IsHeldByWater(const std::vector<Detail::PhysicsBodyRecord>& bodies, const JPH::Body& body, float characterMass)
	{
		if (!body.IsDynamic())
			return false;
		const Detail::PhysicsBodyRecord* record = Detail::FindPhysicsBodyRecord(bodies, body.GetID());
		const float inverseMass = body.GetMotionProperties()->GetInverseMass();
		if (record == nullptr || !(record->FloatCapacity > 0.0f) || !(inverseMass > 0.0f))
			return false;
		return record->FloatCapacity >= 1.0f / inverseMass + characterMass;
	}

	CharacterContactRecorder::CharacterContactRecorder(const JPH::BodyLockInterface& locks, const std::map<uint32_t, Detail::PhysicsJointRecord>& joints,
		const std::map<uint32_t, Detail::PhysicsRopeRecord>& ropes, const std::vector<Detail::PhysicsBodyRecord>& bodies)
		: m_Locks(&locks), m_Joints(&joints), m_Ropes(&ropes), m_Bodies(&bodies)
	{
	}

	bool CharacterContactRecorder::IsHeld(const JPH::BodyID& body, float characterMass)
	{
		const auto found = std::find_if(m_Held.begin(), m_Held.end(), [&body](const std::pair<JPH::BodyID, bool>& entry)
		{
			return entry.first == body;
		});
		if (found != m_Held.end())
			return found->second;
		// The joints first (the p9s-s19 record), then the water (M55), then joints to a body the water holds.
		bool held = Detail::IsHeldByJoints(*m_Joints, *m_Ropes, *m_Locks, body);
		if (!held)
		{
			const JPH::BodyLockRead lock(*m_Locks, body);
			held = lock.SucceededAndIsInBroadPhase() && IsHeldByWater(*m_Bodies, lock.GetBody(), characterMass);
		}
		if (!held)
			held = IsJoinedToFloatingBody(body, characterMass);
		m_Held.emplace_back(body, held);
		return held;
	}

	bool CharacterContactRecorder::IsJoinedToFloatingBody(const JPH::BodyID& body, float characterMass) const
	{
		// The Dynamic bodies reached through joints so far, `body` first; each is walked once, in the order reached.
		std::vector<JPH::BodyID> reached{ body };
		for (size_t next = 0; next < reached.size(); ++next)
		{
			const JPH::BodyID current = reached[next];
			// Whether `other`, joined to the body being walked, is a Dynamic body the water holds; else walked next.
			const auto visit = [this, &reached, characterMass](const JPH::BodyID& other)
			{
				if (other.IsInvalid() || std::find(reached.begin(), reached.end(), other) != reached.end())
					return false;
				const JPH::BodyLockRead lock(*m_Locks, other);
				if (!lock.SucceededAndIsInBroadPhase() || !lock.GetBody().IsDynamic())
					return false;
				if (IsHeldByWater(*m_Bodies, lock.GetBody(), characterMass))
					return true;
				reached.push_back(other);
				return false;
			};
			for (const auto& [handle, record] : *m_Joints)
			{
				static_cast<void>(handle);
				if (record.Body != current && record.ConnectedBody != current)
					continue;
				if (visit(record.Body == current ? record.ConnectedBody : record.Body))
					return true;
			}
			for (const auto& [handle, record] : *m_Ropes)
			{
				static_cast<void>(handle);
				JPH::BodyID other;
				if (Detail::GetRopeHoldingEdge(record, current, other) && visit(other))
					return true;
			}
		}
		return false;
	}

	void CharacterContactRecorder::BeginUpdate()
	{
		m_Held.clear();
	}

	bool CharacterContactRecorder::OnContactValidate(const JPH::CharacterVirtual* /*character*/, const JPH::CharacterContact& contact)
	{
		return !contact.mIsSensorB;
	}

	void CharacterContactRecorder::ApplyLightBodyRule(const JPH::CharacterVirtual& character, const JPH::CharacterContact& contact,
		JPH::CharacterContactSettings& settings) const
	{
		if (contact.mMotionTypeB != JPH::EMotionType::Dynamic || !IsLighterThanCharacter(*m_Locks, contact.mBodyB, character.GetMass()))
			return;
		// M48: the walkable surface of the light body the character stands on supports it; its steep faces, and every other
		// light body, never push it (see the file comment).
		settings.mCanPushCharacter = Utils::StandsOn(character, contact.mBodyB) && !character.IsSlopeTooSteep(contact.mContactNormal);
	}

	void CharacterContactRecorder::OnContactPersisted(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact,
		JPH::CharacterContactSettings& settings)
	{
		ApplyLightBodyRule(*character, contact, settings);
	}

	void CharacterContactRecorder::OnContactSolve(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& /*subShape*/,
		JPH::RVec3Arg /*contactPosition*/, JPH::Vec3Arg contactNormal, JPH::Vec3Arg /*contactVelocity*/, const JPH::PhysicsMaterial* /*contactMaterial*/,
		JPH::Vec3Arg characterVelocity, JPH::Vec3& newCharacterVelocity)
	{
		// Jolt slides the character along the contact's plane, which for a surface facing upwards (a shard's sloped top, a
		// box's edge below the capsule's middle) carries it up onto the body. A surface facing downwards or straight up keeps
		// Jolt's answer, which never lifts the character, and so does the body the character stands on (its ground of the
		// last update, walkable): the rule stops a character getting onto a light body, never moving across the one it is on,
		// such as up a tilted plank. M48 (decision 4): nor does it stop a character standing on a light body walking onto
		// another light body's walkable face, as onto any ground (the next plank of a bridge, where the deck climbs). The
		// p9s-s19 record: nor a held light body (IsHeld: joints, or M55's water), from any ground: a bridge's end plank whose
		// edge stands above the rim, a hinged ramp, a floating raft. The held test comes last, since the cheaper tests settle
		// most contacts.
		const JPH::Vec3 up = character->GetUp();
		const float upwards = contactNormal.Dot(up);
		JPH::Vec3 across = contactNormal - upwards * up;
		const float length = across.Length();
		if (!(upwards > 0.0f) || !(length > Utils::MinWallNormalLength) || Utils::StandsOn(*character, body)
			|| !IsLighterThanCharacter(*m_Locks, body, character->GetMass()))
		{
			return;
		}
		const bool onLightGround = character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround
			&& IsLighterThanCharacter(*m_Locks, character->GetGroundBodyID(), character->GetMass());
		if (onLightGround && !character->IsSlopeTooSteep(contactNormal))
			return;
		if (IsHeld(body, character->GetMass()))
			return;
		across /= length;
		const float into = characterVelocity.Dot(across);
		JPH::Vec3 velocity = characterVelocity - std::min(0.0f, into) * across;
		// What still moves into the contact's plane (a fall onto a steep face, with no motion into the body across) slides along it
		// instead: Jolt would meet the same contact again at once with nowhere to go, and the character would hang on the face.
		// The vertical part only moves towards zero (the normal faces upwards), so this never lifts the character.
		const float intoPlane = velocity.Dot(contactNormal);
		if (intoPlane < 0.0f)
			velocity -= intoPlane * contactNormal;
		newCharacterVelocity = velocity;
	}

	void CharacterContactRecorder::OnContactAdded(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact,
		JPH::CharacterContactSettings& settings)
	{
		ApplyLightBodyRule(*character, contact, settings);

		// Jolt's contact normal points towards the character; the record's points from it to the body. A degenerate normal
		// (an exactly touching contact) falls back to straight down, where the character's support is.
		JPH::Vec3 normal = -contact.mContactNormal;
		if (!Utils::IsFinite(normal) || normal.LengthSq() < 0.25f)
			normal = -character->GetUp();
		else
			normal = normal.Normalized();
		const float speed = (character->GetLinearVelocity() - contact.mLinearVelocity).Dot(normal);

		m_Records.push_back(CharacterContactRecord{ .Kind = ContactEventKind::Added,
			.Body = contact.mBodyB,
			.SubShape = contact.mSubShapeIDB,
			.Point = Utils::IsFinite(contact.mPosition) ? contact.mPosition : character->GetPosition(),
			.Normal = normal,
			.RelativeNormalSpeed = std::isfinite(speed) ? speed : 0.0f });
	}

	void CharacterContactRecorder::OnContactRemoved(const JPH::CharacterVirtual* /*character*/, const JPH::BodyID& body, const JPH::SubShapeID& subShape)
	{
		m_Records.push_back(CharacterContactRecord{ .Kind = ContactEventKind::Removed, .Body = body, .SubShape = subShape });
	}

	void CharacterContactRecorder::OnAdjustBodyVelocity(const JPH::CharacterVirtual* /*character*/, const JPH::Body& body, JPH::Vec3& linearVelocity,
		JPH::Vec3& angularVelocity)
	{
		// A Static body stays at rest, and a character's inner body is placed, never moved at a velocity of its own.
		if (m_RiddenBody.IsInvalid() || body.IsStatic()
			|| GetPhysicsObjectKind(static_cast<PhysicsObjectLayer>(body.GetObjectLayer())) == PhysicsObjectKind::Character)
		{
			return;
		}
		if (body.GetID() == m_RiddenBody)
		{
			linearVelocity = JPH::Vec3::sZero();
			angularVelocity = JPH::Vec3::sZero();
			return;
		}
		// The ridden body's velocity field at this body's centre of mass, and its spin, taken off: the point velocities
		// Jolt makes from the result are this body's less the ridden body's at the same point.
		linearVelocity -= m_RiddenLinearVelocity + m_RiddenAngularVelocity.Cross(JPH::Vec3(body.GetCenterOfMassPosition() - m_RiddenCenterOfMass));
		angularVelocity -= m_RiddenAngularVelocity;
	}

	void CharacterContactRecorder::SetRiddenBody(const JPH::BodyID& body, JPH::Vec3Arg linearVelocity, JPH::Vec3Arg angularVelocity,
		JPH::RVec3Arg centerOfMass)
	{
		m_RiddenBody = body;
		m_RiddenLinearVelocity = linearVelocity;
		m_RiddenAngularVelocity = angularVelocity;
		m_RiddenCenterOfMass = centerOfMass;
	}

	std::vector<CharacterContactRecord> CharacterContactRecorder::Drain()
	{
		return std::exchange(m_Records, {});
	}

}
