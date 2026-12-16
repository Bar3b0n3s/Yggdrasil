#include "EnginePCH.h"
#include "Engine/Physics/Private/PhysicsJointPath.h"

#include "Engine/Physics/PhysicsTypes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace Engine {

	namespace {

		// A span's frame as polynomials in t on [0, 1], in power coefficients: |T(t)|^2 of the Hermite tangent (T quadratic),
		// |n(t)|^2 of the interpolated normal (n linear) and |n(t) x T(t)|^2, the vector Jolt normalizes into the binormal.
		struct PathSpanPolynomials
		{
			std::array<double, 5> TangentSquared{};
			std::array<double, 3> NormalSquared{};
			std::array<double, 7> CrossSquared{};
		};

	}

	namespace Utils {

		// The shortest tangent of the curve Jolt normalizes (PathConstraintPathHermite::GetPointOnPath), and the shortest
		// interpolated normal and sine between it and the tangent: Jolt normalizes the normal's cross product with the tangent.
		// The tangent's floor grows with the span's coordinates (MinPathTangentScale): Jolt evaluates the curve in float, whose
		// rounding of the tangent is about 2^-21 of 1.5 |p1| + |m1| + 1.5 |p2| + |m2|, so a tangent near that size far from
		// the origin can point backwards in Jolt's evaluation.
		constexpr double MinPathTangentLength = 1.0e-6;
		constexpr double MinPathTangentScale = 1.0 / 262144.0; // 2^-18, eight times the float evaluation's rounding
		constexpr double MinPathNormalLength = 1.0e-3;
		constexpr double MinPathNormalSine = 1.0e-3;
		// The most halvings IsBernsteinPositive makes of an interval its coefficients do not settle (an interval 2^-16 of a span).
		constexpr uint32_t MaxPathCertifyDepth = 16;

		[[nodiscard]] static bool IsFinitePathVector(const glm::vec3& vector)
		{
			return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
		}

		[[nodiscard]] static uint32_t GetPathSpanCount(const PhysicsJointPath& path)
		{
			const auto count = static_cast<uint32_t>(path.Points.size());
			return path.Looping ? count : count - 1;
		}

		[[nodiscard]] static double GetBinomial(size_t n, size_t k)
		{
			double value = 1.0;
			for (size_t index = 1; index <= k; ++index)
				value = value * static_cast<double>(n - k + index) / static_cast<double>(index);
			return value;
		}

		// Whether the polynomial whose Bernstein coefficients on an interval are `bernstein` stays above 0 on it: the
		// coefficients bound it from below (the convex hull property) and the first and last are its values at the ends; an
		// interval they do not settle is halved (de Casteljau), down to MaxPathCertifyDepth halvings, below which it counts as
		// not positive. NaN is not positive.
		template<size_t Count>
		[[nodiscard]] static bool IsBernsteinPositive(const std::array<double, Count>& bernstein, uint32_t depth)
		{
			if (!(bernstein.front() > 0.0) || !(bernstein.back() > 0.0))
				return false;
			const auto isPositive = [](double coefficient)
			{
				return coefficient > 0.0;
			};
			if (std::all_of(bernstein.begin(), bernstein.end(), isPositive))
				return true;
			if (depth == MaxPathCertifyDepth)
				return false;
			std::array<double, Count> left{};
			std::array<double, Count> right{};
			std::array<double, Count> row = bernstein;
			for (size_t level = 0; level < Count; ++level)
			{
				left[level] = row[0];
				right[Count - 1 - level] = row[Count - 1 - level];
				for (size_t index = 0; index + level + 1 < Count; ++index)
					row[index] = 0.5 * (row[index] + row[index + 1]);
			}
			return IsBernsteinPositive(left, depth + 1) && IsBernsteinPositive(right, depth + 1);
		}

		// Whether sum_k power[k] t^k stays above 0 for every t in [0, 1].
		template<size_t Count>
		[[nodiscard]] static bool IsPositiveOnUnitInterval(const std::array<double, Count>& power)
		{
			std::array<double, Count> bernstein{};
			for (size_t j = 0; j < Count; ++j)
			{
				for (size_t k = 0; k <= j; ++k)
					bernstein[j] += GetBinomial(j, k) / GetBinomial(Count - 1, k) * power[k];
			}
			return IsBernsteinPositive(bernstein, 0);
		}

		// The power coefficients of |sum_i vectors[i] t^i|^2.
		template<size_t Count>
		[[nodiscard]] static std::array<double, 2 * Count - 1> GetSquaredLength(const std::array<glm::dvec3, Count>& vectors)
		{
			std::array<double, 2 * Count - 1> power{};
			for (size_t i = 0; i < Count; ++i)
			{
				for (size_t j = 0; j < Count; ++j)
					power[i + j] += glm::dot(vectors[i], vectors[j]);
			}
			return power;
		}

		// The span from `from` to `to` as PathSpanPolynomials: T(t) = a0 + a1 t + a2 t^2 (Detail::EvaluatePhysicsJointPathSpan's
		// tangent), n(t) = b0 + b1 t, and their cross product, a cubic.
		[[nodiscard]] static PathSpanPolynomials MakePathSpanPolynomials(const PhysicsJointPathPoint& from, const PhysicsJointPathPoint& to)
		{
			const glm::dvec3 p1(from.Position);
			const glm::dvec3 m1(from.Tangent);
			const glm::dvec3 p2(to.Position);
			const glm::dvec3 m2(to.Tangent);
			const std::array<glm::dvec3, 3> tangent = { m1, -6.0 * p1 - 4.0 * m1 + 6.0 * p2 - 2.0 * m2, 6.0 * p1 + 3.0 * m1 - 6.0 * p2 + 3.0 * m2 };
			const std::array<glm::dvec3, 2> normal = { glm::dvec3(from.Normal), glm::dvec3(to.Normal) - glm::dvec3(from.Normal) };
			const std::array<glm::dvec3, 4> cross = { glm::cross(normal[0], tangent[0]), glm::cross(normal[0], tangent[1]) + glm::cross(normal[1], tangent[0]),
				glm::cross(normal[0], tangent[2]) + glm::cross(normal[1], tangent[1]), glm::cross(normal[1], tangent[2]) };
			return PathSpanPolynomials{ .TangentSquared = GetSquaredLength(tangent), .NormalSquared = GetSquaredLength(normal), .CrossSquared = GetSquaredLength(cross) };
		}

		// Which of a span's frame checks fails anywhere on it (between any samples included), as Jolt evaluates the curve at
		// whatever fraction the body rides: the tangent at least MinPathTangentLength long (or MinPathTangentScale of the
		// span's coordinates, when that is longer), the normal at least
		// MinPathNormalLength, and the sine between them at least MinPathNormalSine (|n x T|^2 - sine^2 |n|^2 |T|^2 above 0,
		// a polynomial of degree 6). Empty when none does.
		[[nodiscard]] static std::string_view FindPathSpanFault(const PhysicsJointPathPoint& from, const PhysicsJointPathPoint& to)
		{
			const PathSpanPolynomials span = MakePathSpanPolynomials(from, to);
			const double magnitude = 1.5 * glm::length(glm::dvec3(from.Position)) + glm::length(glm::dvec3(from.Tangent)) + 1.5 * glm::length(glm::dvec3(to.Position))
				+ glm::length(glm::dvec3(to.Tangent));
			const double shortest = std::max(MinPathTangentLength, MinPathTangentScale * magnitude);
			std::array<double, 5> tangent = span.TangentSquared;
			tangent[0] -= shortest * shortest;
			if (!IsPositiveOnUnitInterval(tangent))
				return "its tangent vanishes";
			std::array<double, 3> normal = span.NormalSquared;
			normal[0] -= MinPathNormalLength * MinPathNormalLength;
			if (!IsPositiveOnUnitInterval(normal))
				return "its normal vanishes";
			std::array<double, 7> sine = span.CrossSquared;
			for (size_t i = 0; i < span.NormalSquared.size(); ++i)
			{
				for (size_t j = 0; j < span.TangentSquared.size(); ++j)
					sine[i + j] -= MinPathNormalSine * MinPathNormalSine * span.NormalSquared[i] * span.TangentSquared[j];
			}
			if (!IsPositiveOnUnitInterval(sine))
				return "its normal lies along its tangent";
			return {};
		}

	}

	Status ValidatePhysicsJointPath(const PhysicsJointPath& path)
	{
		if (path.Points.size() < 2)
			return MakeError(ErrorCode::InvalidArgument, "the path has {} points; it needs at least 2", path.Points.size());
		if (!std::isfinite(path.Fraction))
			return MakeError(ErrorCode::InvalidArgument, "the path's fraction is not finite");
		for (size_t index = 0; index < path.Points.size(); ++index)
		{
			const PhysicsJointPathPoint& point = path.Points[index];
			if (!Utils::IsFinitePathVector(point.Position) || !IsWithinPhysicsRange(point.Position) || !Utils::IsFinitePathVector(point.Tangent)
				|| !Utils::IsFinitePathVector(point.Normal))
			{
				return MakeError(ErrorCode::InvalidArgument, "point {} of the path is not finite or beyond {} m", index, MaxPhysicsCoordinate);
			}
			// Jolt measures both in float: a vector beyond MaxPhysicsCoordinate is refused before its length can overflow.
			if (!(glm::length(point.Tangent) <= MaxPhysicsCoordinate) || !(glm::length(point.Normal) <= MaxPhysicsCoordinate))
				return MakeError(ErrorCode::InvalidArgument, "point {} of the path has a tangent or normal longer than {}", index, MaxPhysicsCoordinate);
		}
		const uint32_t spans = Utils::GetPathSpanCount(path);
		for (uint32_t span = 0; span < spans; ++span)
		{
			const size_t next = (span + 1) % path.Points.size();
			const PhysicsJointPathPoint& from = path.Points[span];
			const PhysicsJointPathPoint& to = path.Points[next];
			if (!(glm::length(to.Position - from.Position) >= MinPhysicsJointPathSpacing))
				return MakeError(ErrorCode::InvalidArgument, "points {} and {} of the path are within {} m of each other", span, next, MinPhysicsJointPathSpacing);
			if (const std::string_view fault = Utils::FindPathSpanFault(from, to); !fault.empty())
				return MakeError(ErrorCode::InvalidArgument, "the path's span {} (between points {} and {}): {} somewhere along it", span, span, next, fault);
		}
		return {};
	}

	namespace Detail {

		void EvaluatePhysicsJointPathSpan(const PhysicsJointPathPoint& from, const PhysicsJointPathPoint& to, float t, glm::vec3& position, glm::vec3& tangent)
		{
			// The cubic Hermite spline (PathConstraintPathHermite's sCalculatePositionAndTangent).
			const float t2 = t * t;
			const float t3 = t * t2;
			const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
			const float h10 = t3 - 2.0f * t2 + t;
			const float h01 = -2.0f * t3 + 3.0f * t2;
			const float h11 = t3 - t2;
			const float dh00 = 6.0f * (t2 - t);
			const float dh10 = 3.0f * t2 - 4.0f * t + 1.0f;
			const float dh01 = -dh00;
			const float dh11 = 3.0f * t2 - 2.0f * t;
			position = h00 * from.Position + h10 * from.Tangent + h01 * to.Position + h11 * to.Tangent;
			tangent = dh00 * from.Position + dh10 * from.Tangent + dh01 * to.Position + dh11 * to.Tangent;
		}

		PhysicsJointPathTable::PhysicsJointPathTable(const PhysicsJointPath& path)
			: m_Spans(Utils::GetPathSpanCount(path)), m_Looping(path.Looping)
		{
			m_Lengths.reserve(static_cast<size_t>(m_Spans) * PhysicsJointPathSamplesPerSpan + 1);
			m_Lengths.push_back(0.0f);
			float length = 0.0f;
			glm::vec3 previous = path.Points.front().Position;
			for (uint32_t span = 0; span < m_Spans; ++span)
			{
				const PhysicsJointPathPoint& from = path.Points[span];
				const PhysicsJointPathPoint& to = path.Points[(span + 1) % path.Points.size()];
				for (uint32_t sample = 1; sample <= PhysicsJointPathSamplesPerSpan; ++sample)
				{
					const float t = static_cast<float>(sample) / static_cast<float>(PhysicsJointPathSamplesPerSpan);
					glm::vec3 position(0.0f);
					glm::vec3 tangent(0.0f);
					EvaluatePhysicsJointPathSpan(from, to, t, position, tangent);
					length += glm::length(position - previous);
					m_Lengths.push_back(length);
					previous = position;
				}
			}
		}

		float PhysicsJointPathTable::GetLength() const
		{
			return m_Lengths.empty() ? 0.0f : m_Lengths.back();
		}

		float PhysicsJointPathTable::ToFraction(float metres) const
		{
			const float length = GetLength();
			if (!(length > 0.0f))
				return 0.0f;
			float along = metres;
			if (m_Looping)
			{
				along = std::fmod(metres, length);
				if (along < 0.0f)
					along += length;
			}
			along = std::clamp(along, 0.0f, length);
			// The last sample at or below `along`, then the place between it and the next.
			const auto above = std::upper_bound(m_Lengths.begin(), m_Lengths.end(), along);
			const auto sample = static_cast<size_t>(std::max<std::ptrdiff_t>(std::distance(m_Lengths.begin(), above) - 1, 0));
			if (sample + 1 >= m_Lengths.size())
				return static_cast<float>(m_Spans);
			const float start = m_Lengths[sample];
			const float chord = m_Lengths[sample + 1] - start;
			const float within = chord > 0.0f ? (along - start) / chord : 0.0f;
			const float fraction = (static_cast<float>(sample) + within) / static_cast<float>(PhysicsJointPathSamplesPerSpan);
			// A looping path's end is its start: Jolt's fractions run in [0, spans).
			if (m_Looping && fraction >= static_cast<float>(m_Spans))
				return 0.0f;
			return std::min(fraction, static_cast<float>(m_Spans));
		}

		float PhysicsJointPathTable::ToMetres(float fraction) const
		{
			if (m_Lengths.size() < 2)
				return 0.0f;
			const auto spans = static_cast<float>(m_Spans);
			float place = fraction;
			if (m_Looping)
			{
				place = std::fmod(fraction, spans);
				if (place < 0.0f)
					place += spans;
			}
			place = std::clamp(place, 0.0f, spans) * static_cast<float>(PhysicsJointPathSamplesPerSpan);
			const auto sample = std::min(static_cast<size_t>(place), m_Lengths.size() - 2);
			const float within = place - static_cast<float>(sample);
			return m_Lengths[sample] + (m_Lengths[sample + 1] - m_Lengths[sample]) * within;
		}

	}

}
