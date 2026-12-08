#include "TestsPCH.h"

#include "Engine/Renderer/Weather.h"

#include <glm/glm.hpp>

#include <cmath>
#include <optional>

// M61's weather constants (Docs/Decisions/0082-m61-weather.md decisions 3D and 3F; Renderer/Weather.h): the drops' box and the
// occlusion face snapped to cells, the fall direction's slant, and the phases folded in double precision.

namespace Engine {

	namespace {

		RenderWeather MakeRain()
		{
			return RenderWeather{ .Enabled = true, .Precipitation = RenderPrecipitation::Rain, .Rate = 1.0f, .Area = 20.0f, .FallSpeed = 9.0f };
		}

	}

	TEST_SUITE("Renderer")
	{
		// Decision 3D: the drops' box is centred on the camera's cell of Area / 2 and the occlusion face on the box (the W61.2
		// review's finding 2), so a camera moving inside a cell moves neither, and one crossing into the next moves both by a cell.
		TEST_CASE("Weather: the drops' box and the occlusion face move only when the camera crosses a cell")
		{
			const RenderWeather rain = MakeRain();
			const RenderWind wind{ .Enabled = true, .Direction = glm::vec3(1.0f, 0.0f, 0.0f), .Strength = 4.0f };
			const WeatherFrame start = MakeWeatherFrame(rain, wind, glm::dvec3(1.0, 2.0, 3.0));
			// Inside the cell [0, 10) on every world axis, and a few centimetres in any direction.
			for (const glm::dvec3 camera : { glm::dvec3(1.02, 2.0, 3.0), glm::dvec3(1.0, 2.03, 2.97), glm::dvec3(0.98, 1.99, 3.01) })
			{
				CAPTURE(camera.x);
				const WeatherFrame moved = MakeWeatherFrame(rain, wind, camera);
				CHECK(moved.BoxMin == start.BoxMin);
				CHECK(moved.BoxCell == start.BoxCell);
				CHECK(moved.OcclusionCell == start.OcclusionCell);
				CHECK(moved.OcclusionViewProjection == start.OcclusionViewProjection);
			}
			CHECK(start.BoxMin == glm::dvec3(5.0 - 20.0));
			// Across a cell's edge along +X: the box moves by a cell.
			const WeatherFrame crossed = MakeWeatherFrame(rain, wind, glm::dvec3(10.5, 2.0, 3.0));
			CHECK(crossed.BoxMin == start.BoxMin + glm::dvec3(10.0, 0.0, 0.0));
			// Walking into another cell moves the occlusion face with the box.
			const WeatherFrame walked = MakeWeatherFrame(rain, wind, glm::dvec3(1.0, 2.0, 40.0));
			CHECK(walked.OcclusionCell != start.OcclusionCell);
			CHECK(walked.OcclusionViewProjection != start.OcclusionViewProjection);
			// The camera's position maps inside the face's clip box, its depth between the bottom (0) and the top (1).
			const glm::dvec4 clip = start.OcclusionViewProjection * glm::dvec4(1.0, 2.0, 3.0, 1.0);
			CHECK(std::abs(clip.x) < 1.0);
			CHECK(std::abs(clip.y) < 1.0);
			CHECK(clip.z > 0.0);
			CHECK(clip.z < 1.0);
			// Higher toward the sky is nearer the top.
			const glm::dvec4 above = start.OcclusionViewProjection * glm::dvec4(glm::dvec3(1.0, 2.0, 3.0) - start.FallDirection * 5.0, 1.0);
			CHECK(above.z > clip.z);

			// The W61.2 review's finding 2: the face follows the drops' box and holds all of it whatever the slant. Straight down,
			// 20 and 45 degrees along X and along the diagonal, over cameras across a cell: every corner of the box maps inside the
			// face's clip box.
			for (const float degrees : { 0.0f, 20.0f, 45.0f })
			{
				for (const glm::vec3 direction : { glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 1.0f), glm::vec3(-1.0f, 0.0f, 0.5f) })
				{
					const RenderWind slanting{ .Enabled = degrees > 0.0f,
						.Direction = direction,
						.Strength = rain.FallSpeed * std::tan(glm::radians(degrees)) };
					for (const double offset : { 0.0, 2.5, 4.99, 7.5 })
					{
						const glm::dvec3 camera(offset, 3.0 + offset, -offset);
						const WeatherFrame frame = MakeWeatherFrame(rain, slanting, camera);
						CHECK(frame.OcclusionCell == frame.BoxCell);
						for (uint32_t corner = 0; corner < 8; ++corner)
						{
							CAPTURE(degrees);
							CAPTURE(offset);
							CAPTURE(corner);
							const glm::dvec3 point = frame.BoxMin
								+ glm::dvec3((corner & 1) != 0 ? 2.0 : 0.0, (corner & 2) != 0 ? 2.0 : 0.0, (corner & 4) != 0 ? 2.0 : 0.0) * static_cast<double>(rain.Area);
							const glm::dvec4 cornerClip = frame.OcclusionViewProjection * glm::dvec4(point, 1.0);
							CHECK(std::abs(cornerClip.x) <= 1.0);
							CHECK(std::abs(cornerClip.y) <= 1.0);
							CHECK(cornerClip.z >= 0.0);
							CHECK(cornerClip.z <= 1.0);
						}
					}
				}
			}
		}

		// Decision 3D: the fall leans toward the steady wind by its speed over the fall speed (no gusts), at most 45 degrees.
		TEST_CASE("Weather: the fall direction slants with the steady wind, capped at 45 degrees")
		{
			RenderWeather rain = MakeRain();
			CHECK(ComputeWeatherFallDirection(rain, RenderWind{}) == glm::dvec3(0.0, -1.0, 0.0));
			// 3 m/s across a 9 m/s fall: a tangent of 1/3 toward +X; gusts change nothing.
			const RenderWind breeze{ .Enabled = true, .Direction = glm::vec3(2.0f, 0.0f, 0.0f), .Strength = 3.0f, .GustStrength = 10.0f };
			const glm::dvec3 slanted = ComputeWeatherFallDirection(rain, breeze);
			CHECK(slanted.x / -slanted.y == doctest::Approx(1.0 / 3.0));
			CHECK(slanted.z == 0.0);
			CHECK(glm::length(slanted) == doctest::Approx(1.0));
			RenderWind gusty = breeze;
			gusty.GustStrength = 0.0f;
			CHECK(ComputeWeatherFallDirection(rain, gusty) == slanted);
			// A gale over slow snow leans 45 degrees, no more.
			rain.FallSpeed = 1.0f;
			const RenderWind gale{ .Enabled = true, .Direction = glm::vec3(0.0f, 0.0f, -1.0f), .Strength = 30.0f };
			const glm::dvec3 capped = ComputeWeatherFallDirection(rain, gale);
			CHECK(-capped.z / -capped.y == doctest::Approx(1.0));
			CHECK(capped.x == 0.0);
		}

		// Decision 3D: every phase the shaders read is folded in double precision, so a session of a week draws with the same
		// float precision as one of a minute: the drops' offsets, the splash slots and the snow's sway at a time T and at T plus
		// whole periods of each are equal.
		TEST_CASE("Weather: the constants fold the world time in double, so a long session's phases match a short one's")
		{
			RenderWeather rain = MakeRain();
			rain.Precipitation = RenderPrecipitation::Snow;
			rain.FallSpeed = 1.0f;
			const WeatherFrame frame = MakeWeatherFrame(rain, RenderWind{}, glm::dvec3(0.0));
			rain.Time = 12.25;
			const WeatherConstants minute = MakeWeatherConstants(rain, frame, std::nullopt, std::nullopt, true);
			// A week later by whole periods: the fall's 2 Area / FallSpeed = 40 s, the splash slots' 0.25 s and the sway's 2 s
			// all divide 40 s.
			rain.Time = 12.25 + 40.0 * 15120.0;
			const WeatherConstants week = MakeWeatherConstants(rain, frame, std::nullopt, std::nullopt, true);
			CHECK(week.FallOffset.y == doctest::Approx(minute.FallOffset.y).epsilon(1e-5));
			CHECK(week.SwayPhase == doctest::Approx(minute.SwayPhase).epsilon(1e-5));
			CHECK(week.SplashPhase == doctest::Approx(minute.SplashPhase).epsilon(1e-5));
			// The folded values stay in their periods, where a float of the raw time could not hold a millimetre.
			CHECK(week.FallOffset.y >= 0.0f);
			CHECK(week.FallOffset.y < 40.0f);
			CHECK(static_cast<float>(rain.Time) == static_cast<float>(rain.Time + 0.001));
			// The previous render's time gives the drops' motion since it; none after a history reset.
			const WeatherConstants moving = MakeWeatherConstants(rain, frame, rain.Time - 0.5, std::nullopt, true);
			CHECK(moving.PreviousFallDelta.y == doctest::Approx(-0.5));
			CHECK(week.PreviousFallDelta == glm::vec3(0.0f));
			// The counts and flags: snow draws Rate of the drops and no splash; occlusion and the ocean as given.
			CHECK(week.DropCount == MaxPrecipitationDrops);
			CHECK(week.SplashCount == 0);
			CHECK(week.Flags == (WeatherFlagEnabled | WeatherFlagOcclusion));
			CHECK(MakeWeatherConstants(rain, frame, std::nullopt, 0.5f, false).Flags == (WeatherFlagEnabled | WeatherFlagOcean));
			CHECK(MakeWeatherConstants(RenderWeather{}, frame, std::nullopt, std::nullopt, true).Flags == 0);
		}
	}

}
