#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/PhysicsJoint.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

// A path joint's arc length (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3B): the path's length at
// PhysicsJointPathSamplesPerSpan samples of each span of its Hermite curve (chords, sqrt only), made when the joint is
// created. It maps a motor's target in metres along the path to Jolt's path fraction (a binary search and a lerp; a looping
// path wraps by its length, a non-looping one clamps to it) and a fraction back to metres for the readings. Private to the
// Physics module (PhysicsWorldJoints.cpp). A value type; thread-compatible.

namespace Engine::Detail {

	// The position and the (unnormalized) tangent of the Hermite span from `from` to `to` at `t` in [0, 1], as Jolt's
	// PathConstraintPathHermite computes them.
	void EvaluatePhysicsJointPathSpan(const PhysicsJointPathPoint& from, const PhysicsJointPathPoint& to, float t, glm::vec3& position, glm::vec3& tangent);

	class PhysicsJointPathTable
	{
	public:
		PhysicsJointPathTable() = default;
		// The table of `path` (valid: ValidatePhysicsJointPath).
		explicit PhysicsJointPathTable(const PhysicsJointPath& path);

		// The path's length in metres.
		[[nodiscard]] float GetLength() const;
		// Jolt's fraction at `metres` along the path from its first point: wrapped by the length on a looping path, clamped
		// to [0, length] on another, so it is always a fraction Jolt accepts (PathConstraint::SetTargetPathFraction).
		[[nodiscard]] float ToFraction(float metres) const;
		// The metres along the path from its first point at Jolt's `fraction` (clamped to the path's fractions).
		[[nodiscard]] float ToMetres(float fraction) const;
	private:
		// The length from the first point at each sample: PhysicsJointPathSamplesPerSpan a span, then the last point.
		std::vector<float> m_Lengths{};
		uint32_t m_Spans = 0;
		bool m_Looping = false;
	};

}
