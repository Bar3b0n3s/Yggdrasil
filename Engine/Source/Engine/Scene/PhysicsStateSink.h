#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3B): the one source of the physics state
// that the session's state hash (PlaySession::ComputeStateHash) and an entity's fingerprint (Scene/EntityFingerprint.h) read.
// Every per-owner part of a physics block (PhysicsSystem's bodies and characters, joint, vehicle, placed-wheel and foliage
// parts; Physics2DSystem's 2D bodies) is one appender that writes through a PhysicsStateSink in the world hash's byte order:
// Owner exactly where the hash writes the owning entity's id, Pose for positions and rotations, State for everything else
// (velocities, sleep bytes, kept frames, other entities' ids, a vehicle's engine state, foliage cells). The world hash's
// part loops call each appender for each owner in the part's order through a WorldHash sink, so its bytes are the
// appenders'; PhysicsSystem::AppendEntityState and Physics2DSystem::AppendEntityState call the same appenders for one
// entity through a Full or Pose sink.
//
// The contract for a later part (Architecture §5.1): a new per-owner part is one appender over this sink, called by both the
// world hash's part loop and AppendEntityState; it writes nothing for a scene without it, so no committed hash moves.
//
// A value type over a caller's byte vector, which it only appends to; not thread-safe (one owner).

namespace Engine {

	// Which physics bytes an entity's fingerprint holds (EntityFingerprintOptions::Body; the script enum FingerprintBody):
	// Full every byte of its parts but its own id; Pose only its parts' positions and rotations (no velocities, sleep flags or
	// kept state); None no physics part at all.
	enum class FingerprintBody : uint8_t
	{
		Full,
		Pose,
		None
	};

	// What a PhysicsStateSink writes: WorldHash every call (the state hash's bytes); Full every call but Owner; Pose only the
	// Pose calls.
	enum class PhysicsStateSinkMode : uint8_t
	{
		WorldHash,
		Full,
		Pose
	};

	class PhysicsStateSink
	{
	public:
		// Appends to `bytes`, which must outlive the sink (a documented back-reference).
		PhysicsStateSink(PhysicsStateSinkMode mode, std::vector<std::byte>& bytes)
			: m_Bytes(&bytes), m_Mode(mode)
		{
		}

		[[nodiscard]] PhysicsStateSinkMode GetMode() const { return m_Mode; }

		// The owning entity's id: 8 little-endian bytes, in the world hash only.
		void Owner(UUID owner)
		{
			if (m_Mode == PhysicsStateSinkMode::WorldHash)
				AppendU64(owner.GetValue());
		}

		// Positions and rotations: the bit patterns of their floats, little endian; a quaternion as x, y, z, w.
		void PoseFloat(float value)
		{
			AppendU32(std::bit_cast<uint32_t>(value));
		}

		void PoseVector(const glm::vec3& value)
		{
			PoseFloat(value.x);
			PoseFloat(value.y);
			PoseFloat(value.z);
		}

		void PoseQuat(const glm::quat& value)
		{
			PoseFloat(value.x);
			PoseFloat(value.y);
			PoseFloat(value.z);
			PoseFloat(value.w);
		}

		// Everything else, in the world hash and a Full fingerprint.
		void StateFloat(float value)
		{
			if (m_Mode != PhysicsStateSinkMode::Pose)
				AppendU32(std::bit_cast<uint32_t>(value));
		}

		void StateVector(const glm::vec3& value)
		{
			StateFloat(value.x);
			StateFloat(value.y);
			StateFloat(value.z);
		}

		void StateByte(uint8_t value)
		{
			if (m_Mode != PhysicsStateSinkMode::Pose)
				m_Bytes->push_back(static_cast<std::byte>(value));
		}

		void StateU32(uint32_t value)
		{
			if (m_Mode != PhysicsStateSinkMode::Pose)
				AppendU32(value);
		}

		// Another entity's id (a vehicle's wheel): 8 little-endian bytes.
		void StateId(UUID id)
		{
			if (m_Mode != PhysicsStateSinkMode::Pose)
				AppendU64(id.GetValue());
		}

		// Bytes another writer laid out (PhysicsWorld::AppendVehicleState), verbatim.
		void StateBytes(std::span<const std::byte> bytes)
		{
			if (m_Mode != PhysicsStateSinkMode::Pose)
				m_Bytes->insert(m_Bytes->end(), bytes.begin(), bytes.end());
		}
	private:
		void AppendU32(uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				m_Bytes->push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}

		void AppendU64(uint64_t value)
		{
			for (uint32_t shift = 0; shift < 64; shift += 8)
				m_Bytes->push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}
	private:
		std::vector<std::byte>* m_Bytes = nullptr; // back-reference: the caller's buffer
		PhysicsStateSinkMode m_Mode = PhysicsStateSinkMode::WorldHash;
	};

	// The sink mode of a fingerprint's body part: Pose for FingerprintBody::Pose, Full otherwise (callers write no part for
	// FingerprintBody::None).
	[[nodiscard]] constexpr PhysicsStateSinkMode GetFingerprintSinkMode(FingerprintBody body)
	{
		return body == FingerprintBody::Pose ? PhysicsStateSinkMode::Pose : PhysicsStateSinkMode::Full;
	}

}
