#include "EnginePCH.h"
#include "Engine/Renderer/Weather.h"

#include "Engine/Core/Hash.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace Engine {

	namespace Utils {

		// x - floor(x / period) period, in [0, period): computed in double precision, 0 where the float rounds up to period.
		[[nodiscard]] static float FoldIntoPeriod(double value, double period)
		{
			const double folded = value - std::floor(value / period) * period;
			const auto narrowed = static_cast<float>(folded);
			return narrowed >= 0.0f && narrowed < static_cast<float>(period) ? narrowed : 0.0f;
		}

		// frac(value) as a float in [0, 1).
		[[nodiscard]] static float Fraction(double value)
		{
			return FoldIntoPeriod(value, 1.0);
		}

		// The cell of each coordinate of `point` on a grid of `size`.
		[[nodiscard]] static glm::i64vec3 FindCell(const glm::dvec3& point, double size)
		{
			return glm::i64vec3(static_cast<int64_t>(std::floor(point.x / size)), static_cast<int64_t>(std::floor(point.y / size)),
				static_cast<int64_t>(std::floor(point.z / size)));
		}

		// The cell's centre on a grid of `size`.
		[[nodiscard]] static glm::dvec3 CellCentre(const glm::i64vec3& cell, double size)
		{
			return (glm::dvec3(cell) + glm::dvec3(0.5)) * size;
		}

		[[nodiscard]] static double SanitizedTime(double time)
		{
			return std::isfinite(time) ? time : 0.0;
		}

	}

	glm::dvec3 ComputeWeatherFallDirection(const RenderWeather& weather, const RenderWind& wind)
	{
		if (!wind.Enabled || !(weather.FallSpeed > 0.0f))
			return glm::dvec3(0.0, -1.0, 0.0);
		const double x = wind.Direction.x;
		const double z = wind.Direction.z;
		const double length = std::sqrt(x * x + z * z);
		if (!(length > 0.0) || !std::isfinite(length) || !(wind.Strength > 0.0f))
			return glm::dvec3(0.0, -1.0, 0.0);
		// The tilt's tangent: the wind's steady speed over the fall speed, at most MaxWeatherFallSlant.
		const double slant = std::min(static_cast<double>(wind.Strength) / static_cast<double>(weather.FallSpeed), MaxWeatherFallSlant);
		const glm::dvec3 tilted(x / length * slant, -1.0, z / length * slant);
		const double norm = std::sqrt(tilted.x * tilted.x + tilted.y * tilted.y + tilted.z * tilted.z);
		return tilted / norm;
	}

	WeatherFrame MakeWeatherFrame(const RenderWeather& weather, const RenderWind& wind, const glm::dvec3& camera, const glm::dvec3& anchor)
	{
		WeatherFrame frame;
		frame.FallDirection = ComputeWeatherFallDirection(weather, wind);
		const double area = std::clamp(static_cast<double>(weather.Area), 1.0, 1.0e4);
		const double grid = area * 0.5;

		// M68 (decision 3H): the cells of the camera's world position; the box and the face are built in the world, then moved
		// into render space.
		const bool anchored = anchor != glm::dvec3(0.0);
		frame.Anchor = anchor;
		frame.BoxCell = Utils::FindCell(anchored ? anchor + camera : camera, grid);
		const glm::dvec3 boxMin = Utils::CellCentre(frame.BoxCell, grid) - glm::dvec3(area);
		frame.BoxMin = anchored ? boxMin - anchor : boxMin;

		// The fall direction's frame: right, up and back (toward the sky), right-handed.
		const glm::dvec3 back = -frame.FallDirection;
		const glm::dvec3 right = glm::normalize(glm::cross(glm::dvec3(0.0, 0.0, 1.0), back));
		const glm::dvec3 up = glm::cross(back, right);
		// The W61.2 review's finding 2: the face is centred on the drops' box's centre, so it moves exactly when the box moves,
		// and its half side and half depth are 1.75 Area, above sqrt(3) Area, the longest the box's half diagonal projects on
		// any axis: every drop lies inside it whatever the fall's slant. Casters above its top pancake onto it.
		frame.OcclusionCell = frame.BoxCell;
		const glm::dvec3 boxCentre = boxMin + glm::dvec3(area);
		const glm::dvec3 centre(glm::dot(right, boxCentre), glm::dot(up, boxCentre), glm::dot(back, boxCentre));
		const double extent = WeatherOcclusionHalfExtent * area;
		const double depthHalf = WeatherOcclusionHalfExtent * area;
		const double depthRange = 2.0 * depthHalf;
		glm::dmat4 projection(0.0);
		for (glm::length_t component = 0; component < 3; ++component)
		{
			projection[component][0] = right[component] / extent;
			projection[component][1] = up[component] / extent;
			projection[component][2] = back[component] / depthRange;
		}
		projection[3] = glm::dvec4(-centre.x / extent, -centre.y / extent, (depthHalf - centre.z) / depthRange, 1.0);
		frame.OcclusionViewProjection = anchored ? projection * glm::translate(glm::dmat4(1.0), anchor) : projection;
		frame.OcclusionTexelDepth = 2.0 * extent / static_cast<double>(PrecipitationOcclusionSize) / depthRange;
		return frame;
	}

	uint64_t MakeWeatherOcclusionKey(const WeatherFrame& frame)
	{
		XXH64Hasher hasher;
		const glm::dvec3 corner = frame.BoxMin + frame.Anchor;
		hasher.Update(std::as_bytes(std::span<const glm::i64vec3>(&frame.OcclusionCell, 1)));
		hasher.Update(std::as_bytes(std::span<const glm::dvec3>(&corner, 1)));
		hasher.Update(std::as_bytes(std::span<const glm::dvec3>(&frame.FallDirection, 1)));
		return hasher.Digest() | 1U;
	}

	WeatherConstants MakeWeatherConstants(const RenderWeather& weather, const WeatherFrame& frame, std::optional<double> previousTime,
		std::optional<float> oceanHeight, bool occlusion)
	{
		WeatherConstants constants;
		if (!weather.Enabled)
			return constants;
		const double time = Utils::SanitizedTime(weather.Time);
		const double area = std::clamp(static_cast<double>(weather.Area), 1.0, 1.0e4);
		const double period = 2.0 * area;
		const double speed = weather.FallSpeed;
		const glm::dvec3 fall = frame.FallDirection * speed;

		constants.OcclusionViewProjection = glm::mat4(frame.OcclusionViewProjection);
		constants.OcclusionInverseViewProjection = glm::mat4(glm::inverse(frame.OcclusionViewProjection));
		constants.FallDirection = glm::vec3(frame.FallDirection);
		constants.FallSpeed = weather.FallSpeed;
		constants.BoxMin = glm::vec3(frame.BoxMin);
		constants.Area = static_cast<float>(area);
		constants.FallOffset = glm::vec3(Utils::FoldIntoPeriod(fall.x * time, period), Utils::FoldIntoPeriod(fall.y * time, period),
			Utils::FoldIntoPeriod(fall.z * time, period));
		// M68 (decision 3H): the fold of the box's world corner, so the drops keep their world places at any origin.
		const glm::dvec3 boxMin = frame.Anchor != glm::dvec3(0.0) ? frame.BoxMin + frame.Anchor : frame.BoxMin;
		constants.CameraFold = glm::vec3(Utils::FoldIntoPeriod(boxMin.x, period), Utils::FoldIntoPeriod(boxMin.y, period), Utils::FoldIntoPeriod(boxMin.z, period));
		const double previous = previousTime.has_value() ? Utils::SanitizedTime(*previousTime) : time;
		constants.PreviousFallDelta = glm::vec3(fall * (time - previous));
		constants.DropLength = weather.DropLength;
		constants.DropWidth = weather.DropWidth;
		constants.SplashSize = weather.SplashSize;
		constants.Color = weather.Color;
		const bool falls = weather.Precipitation != RenderPrecipitation::None;
		const double rate = std::clamp(static_cast<double>(weather.Rate), 0.0, 1.0);
		constants.DropCount = falls ? static_cast<uint32_t>(std::lround(rate * MaxPrecipitationDrops)) : 0U;
		constants.SplashCount =
			weather.Precipitation == RenderPrecipitation::Rain && weather.Splashes ? static_cast<uint32_t>(std::lround(rate * MaxPrecipitationSplashes)) : 0U;
		constants.Seed = weather.Seed;
		constants.Precipitation = static_cast<uint32_t>(weather.Precipitation);
		const double slots = time / WeatherSplashSlotSeconds;
		constants.SplashPhase = Utils::Fraction(slots);
		constants.SplashCycle = static_cast<uint32_t>(static_cast<uint64_t>(std::max(0.0, std::floor(slots))) & 0xffffU);
		constants.SwayPhase = Utils::Fraction(time * WeatherSnowSwayFrequency);
		constants.PreviousSwayPhase = Utils::Fraction(previous * WeatherSnowSwayFrequency);
		constants.Wetness = std::clamp(weather.Wetness, 0.0f, 1.0f);
		constants.OceanHeight = oceanHeight.value_or(0.0f);
		constants.OcclusionBias = static_cast<float>(frame.OcclusionTexelDepth);
		const bool enabled = constants.DropCount > 0 || constants.Wetness > 0.0f;
		constants.Flags = (enabled ? WeatherFlagEnabled : 0U) | (enabled && occlusion ? WeatherFlagOcclusion : 0U)
			| (enabled && oceanHeight.has_value() ? WeatherFlagOcean : 0U);
		return constants;
	}

}
