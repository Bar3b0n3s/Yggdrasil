#include "TestsPCH.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include "Engine/Renderer/MeshWind.h"
#include "Engine/Renderer/SkyLighting.h"
#include "Engine/Renderer/WaterGeometry.h"
#include "Engine/Renderer/Weather.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

// The world-anchored patterns in render space (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3H, rule 4):
// each is computed on the CPU in double from the snapshot's AnchorOrigin plus render-space values, so the same world points
// meet the same gusts, clouds, water levels, detail frame, weather fold and sky altitude whatever the render origin.

namespace Engine {

	namespace {

		// Two anchors a few grid steps apart on every axis (multiples of RenderOriginGrid), near the map's corner.
		constexpr std::array<glm::dvec3, 2> Anchors{ glm::dvec3(24576.0, 256.0, 24320.0), glm::dvec3(24832.0, 0.0, 24576.0) };
		// World points around both anchors, exact in float (so a render-space point plus its anchor is the point itself).
		constexpr std::array<glm::dvec3, 4> Points{ glm::dvec3(24700.375, 3.25, 24450.5), glm::dvec3(24601.125, 180.5, 24690.75),
			glm::dvec3(24955.875, 12.0, 24333.25), glm::dvec3(24512.0, 1.5, 24512.0) };

		// The distance between `a` and `b` on a circle of circumference `period`.
		double WrappedDistance(double a, double b, double period)
		{
			const double difference = std::fmod(std::abs(a - b), period);
			return std::min(difference, period - difference);
		}

		glm::vec3 ToRelative(const glm::dvec3& point, const glm::dvec3& anchor)
		{
			return glm::vec3(point - anchor);
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("RenderAnchoring: the gusts, the clouds, the water's levels and detail frame, the weather's fold and the sky's altitude are one absolute field at two origins")
		{
			// The gusts: a render-space point's coordinates along and across the wind (as Common/Wind.slang computes them, in
			// float) plus the anchor's are the world point's, modulo the waves' period 2.
			const RenderWind wind{ .Enabled = true, .Direction = glm::vec3(0.6f, 0.0f, 0.8f), .Strength = 6.0f, .GustStrength = 4.0f, .GustFrequency = 0.3f, .Turbulence = 0.25f, .Time = 12.5 };
			const WindFrame calm = MakeWindFrame(wind);
			const WindFrame home = AnchorWindFrame(calm, glm::dvec3(0.0));
			CHECK(home.OriginAlong == 0.0f);
			CHECK(home.OriginAcross == 0.0f);
			CHECK(home == calm);
			const glm::dvec2 along(calm.Direction);
			const glm::dvec2 across(-along.y, along.x);
			const auto inverse = static_cast<double>(calm.InverseGustWavelength);
			for (const glm::dvec3& anchor : Anchors)
			{
				const WindFrame frame = AnchorWindFrame(calm, anchor);
				CHECK(frame.OriginAlong >= 0.0f);
				CHECK(frame.OriginAlong < 2.0f);
				CHECK(frame.OriginAcross >= 0.0f);
				CHECK(frame.OriginAcross < 2.0f);
				for (const glm::dvec3& point : Points)
				{
					const glm::vec3 relative = ToRelative(point, anchor);
					const float a = frame.OriginAlong + (relative.x * frame.Direction.x + relative.z * frame.Direction.y) * frame.InverseGustWavelength;
					const float c = frame.OriginAcross + (relative.x * -frame.Direction.y + relative.z * frame.Direction.x) * frame.InverseGustWavelength;
					CHECK(WrappedDistance(a, (point.x * along.x + point.z * along.y) * inverse, 2.0) < 1.0e-4);
					CHECK(WrappedDistance(c, (point.x * across.x + point.z * across.y) * inverse, 2.0) < 1.0e-4);
				}
			}

			// The clouds and the sky's altitude: the cloud layer's point over a render-space eye is the world eye's, modulo the
			// noise's period, the eye's world height is its render-space height plus AnchorHeight, and the altitude is the
			// world's at every anchor.
			RenderSky sky;
			sky.Enabled = true;
			sky.Clouds = 0.6f;
			sky.CloudSpeed = glm::vec2(5.0f, -3.0f);
			sky.SimulationTime = 1234.5;
			constexpr double CloudPeriod = 1024000.0;
			const glm::dvec2 drift = glm::dvec2(5.0, -3.0) * sky.SimulationTime;
			for (const glm::dvec3& point : Points)
			{
				CameraData homeCamera;
				homeCamera.Position = glm::vec3(point);
				const SkyConstants world = MakeSkyConstants(sky, {}, homeCamera);
				CHECK(world.AnchorHeight == 0.0f);
				for (const glm::dvec3& anchor : Anchors)
				{
					CameraData camera;
					camera.Position = ToRelative(point, anchor);
					const SkyConstants constants = MakeSkyConstants(sky, {}, camera, anchor);
					CHECK(constants.CameraAltitude == world.CameraAltitude);
					CHECK(camera.Position.y + constants.AnchorHeight == static_cast<float>(point.y));
					for (glm::length_t axis = 0; axis < 2; ++axis)
					{
						const float eye = axis == 0 ? camera.Position.x : camera.Position.z;
						const double worldEye = axis == 0 ? point.x : point.z;
						CHECK(WrappedDistance(static_cast<double>(constants.CloudOffset[axis] + eye), drift[axis] + worldEye, CloudPeriod) < 0.02);
					}
				}
			}

			// The water's levels lie on the world's grid at every anchor, and the detail frame is one world point.
			WaterItem water;
			water.Shape = RenderWaterShape::Ocean;
			water.DetailScale = 4.0f;
			const glm::dvec3 waterOrigin(24000.0, 0.0, 24000.0);
			for (const glm::dvec3& point : Points)
			{
				const std::array<WaterLevelPlacement, WaterLevelCount> worldLevels = PlaceWaterLevels(glm::dvec2(point.x, point.z));
				std::optional<glm::dvec2> detailFrame;
				for (const glm::dvec3& anchor : Anchors)
				{
					const glm::dvec2 flatAnchor(anchor.x, anchor.z);
					const glm::vec3 relative = ToRelative(point, anchor);
					const glm::dvec2 camera(relative.x, relative.z);
					const std::array<WaterLevelPlacement, WaterLevelCount> levels = PlaceAnchoredWaterLevels(camera, flatAnchor);
					for (size_t level = 0; level < WaterLevelCount; ++level)
					{
						CHECK(levels[level].Corner + flatAnchor == worldLevels[level].Corner);
						CHECK(levels[level].Hole == worldLevels[level].Hole);
					}
					water.World = glm::translate(glm::mat4(1.0f), ToRelative(waterOrigin, anchor)) * glm::rotate(glm::mat4(1.0f), glm::radians(30.0f), glm::vec3(0.0f, 1.0f, 0.0f));
					const WaterRecord record = MakeWaterRecord(water, levels[0].Corner, camera, 1);
					const glm::dvec2 frame = glm::dvec2(record.DetailFrameOrigin) + levels[0].Corner + flatAnchor;
					if (detailFrame.has_value())
						CHECK(glm::length(frame - *detailFrame) < 1.0e-3);
					detailFrame = frame;
				}
			}

			// The weather: the same cells, the box's and the face's world places and the same fold at every anchor.
			RenderWeather rain;
			rain.Enabled = true;
			rain.Time = 10.0;
			for (const glm::dvec3& point : Points)
			{
				const WeatherFrame world = MakeWeatherFrame(rain, wind, point);
				const WeatherConstants worldConstants = MakeWeatherConstants(rain, world, std::nullopt, std::nullopt, true);
				for (const glm::dvec3& anchor : Anchors)
				{
					const WeatherFrame frame = MakeWeatherFrame(rain, wind, glm::dvec3(ToRelative(point, anchor)), anchor);
					CHECK(frame.BoxCell == world.BoxCell);
					CHECK(frame.OcclusionCell == world.OcclusionCell);
					CHECK(frame.BoxMin + anchor == world.BoxMin);
					const WeatherConstants constants = MakeWeatherConstants(rain, frame, std::nullopt, std::nullopt, true);
					CHECK(constants.CameraFold == worldConstants.CameraFold);
					for (const glm::dvec3& corner : { world.BoxMin, world.BoxMin + glm::dvec3(2.0 * rain.Area), world.BoxMin + glm::dvec3(rain.Area, 0.0, 0.0) })
					{
						const glm::dvec4 expected = world.OcclusionViewProjection * glm::dvec4(corner, 1.0);
						const glm::dvec4 actual = frame.OcclusionViewProjection * glm::dvec4(corner - anchor, 1.0);
						CHECK(glm::length(actual - expected) < 1.0e-9);
					}
				}
			}
		}

		// Decision 3F, as the W68.3 review's measure decided: the precipitation occlusion face's cache key is its world place, so a
		// view whose origin moves keeps it, and a camera that crosses into the next cell of the drops' box gets another.
		TEST_CASE("RenderAnchoring: the precipitation face's cache key is one absolute key at two origins")
		{
			RenderWeather rain;
			rain.Enabled = true;
			const RenderWind wind{};
			for (const glm::dvec3& point : Points)
			{
				const uint64_t world = MakeWeatherOcclusionKey(MakeWeatherFrame(rain, wind, point));
				CHECK(world != 0);
				for (const glm::dvec3& anchor : Anchors)
					CHECK(MakeWeatherOcclusionKey(MakeWeatherFrame(rain, wind, glm::dvec3(ToRelative(point, anchor)), anchor)) == world);
				// The next cell along X (the box's cells are Area / 2 wide): another face, another key.
				const glm::dvec3 next = point + glm::dvec3(static_cast<double>(rain.Area) * 0.5, 0.0, 0.0);
				CHECK(MakeWeatherOcclusionKey(MakeWeatherFrame(rain, wind, next)) != world);
			}
		}
	}

}
