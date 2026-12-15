#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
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
		// Whether the State calls write (WorldHash and Full): an appender reads the state they write only when they do, so a
		// Pose fingerprint skips the reads it would drop (the W71.2 review).
		[[nodiscard]] bool WritesState() const { return m_Mode != PhysicsStateSinkMode::Pose; }

		// The owning entity's id: 8 little-endian bytes, in the world hash only.
		void Owner(UUID owner)
		{
			if (m_Mode == PhysicsStateSinkMode::WorldHash)
				AppendU64(owner.GetValue());
		}

		// Positions and rotations: the bit patterns of their floats, little endian; a quaternion as x, y, z, w.
		void PoseFloat(float value)
		{
			Append(&value, sizeof(value));
		}

		void PoseVector(const glm::vec3& value)
		{
			const std::array<float, 3> floats = { value.x, value.y, value.z };
			Append(floats.data(), sizeof(floats));
		}

		void PoseQuat(const glm::quat& value)
		{
			const std::array<float, 4> floats = { value.x, value.y, value.z, value.w };
			Append(floats.data(), sizeof(floats));
		}

		// Everything else, in the world hash and a Full fingerprint.
		void StateFloat(float value)
		{
			if (WritesState())
				Append(&value, sizeof(value));
		}

		void StateVector(const glm::vec3& value)
		{
			if (WritesState())
			{
				const std::array<float, 3> floats = { value.x, value.y, value.z };
				Append(floats.data(), sizeof(floats));
			}
		}

		void StateByte(uint8_t value)
		{
			if (WritesState())
				m_Bytes->push_back(static_cast<std::byte>(value));
		}

		void StateU32(uint32_t value)
		{
			if (WritesState())
				Append(&value, sizeof(value));
		}

		// Another entity's id (a vehicle's wheel): 8 little-endian bytes.
		void StateId(UUID id)
		{
			if (WritesState())
				AppendU64(id.GetValue());
		}

		// Bytes another writer laid out (PhysicsWorld::AppendVehicleState), verbatim.
		void StateBytes(std::span<const std::byte> bytes)
		{
			if (WritesState())
				m_Bytes->insert(m_Bytes->end(), bytes.begin(), bytes.end());
		}
	private:
		// Appends a value whole, its bytes as the platform stores them: the stream's little-endian order on every supported
		// platform (§16).
		static_assert(std::endian::native == std::endian::little, "the physics state streams append values' bytes as stored: little endian");

		void Append(const void* data, size_t size)
		{
			const std::byte* first = static_cast<const std::byte*>(data);
			m_Bytes->insert(m_Bytes->end(), first, first + size);
		}

		void AppendU64(uint64_t value)
		{
			Append(&value, sizeof(value));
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
