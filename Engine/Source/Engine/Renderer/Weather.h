#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Shared/WeatherConstants.h"

#include <glm/glm.hpp>
#include <glm/gtc/type_precision.hpp>

#include <cstdint>
#include <optional>

// The weather's GPU data (Architecture §8.3 "Weather"; M61, Docs/Decisions/0082-m61-weather.md decisions 3D to 3F): the fall
// direction, the drops' box and the precipitation occlusion face of a view, and its WeatherConstants, from the snapshot's
// RenderWeather and RenderWind and the camera's position. Every phase the shaders read is folded on the CPU in double
// precision, so a long session keeps float precision. Pure; the scene renderer calls them once per render of a view.

namespace Engine {

	// The occlusion map's size, texels a side (decision 3D): a D32 map per view that draws a Weather.
	inline constexpr uint32_t PrecipitationOcclusionSize = 1024;
	// The steepest the fall direction leans from straight down, as the tangent of its angle (45 degrees).
	inline constexpr double MaxWeatherFallSlant = 1.0;
	// The occlusion face's half side and half depth in Areas: above sqrt(3), so the drops' box (2 Area a side, centred on the
	// face) lies inside it at any slant (the W61.2 review's finding 2).
	inline constexpr double WeatherOcclusionHalfExtent = 1.75;

	// One render's weather geometry (MakeWeatherFrame):
	//   - FallDirection: unit, straight down slanted by the steady wind (ComputeWeatherFallDirection);
	//   - BoxCell and BoxMin: the camera's cell on the world grid of Area / 2 and the drops' box's lowest corner, the cell's
	//     centre less Area on every axis, so the box moves only when the camera crosses a cell;
	//   - OcclusionCell and OcclusionViewProjection: the drops' box's cell (BoxCell), which the face follows, and the
	//     orthographic world-to-clip matrix, in the fall direction's frame (its right, up and back axes), of a box of half side
	//     and half depth WeatherOcclusionHalfExtent x Area about the drops' box's centre looking along FallDirection, depth 1
	//     at its top (toward the sky) and 0 at its bottom, as the shadow cascades' reverse depth, so every drop of the box
	//     lies inside it; OcclusionTexelDepth is one texel's world size as depth;
	//   - M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3H): Anchor, the world point render space's zero
	//     stands for (the snapshot's AnchorOrigin). The cells lie on the world's grid; BoxMin and OcclusionViewProjection are in
	//     render space (the world's less Anchor, the matrix the world's times T(Anchor), in double), so they are the world's at
	//     an anchor of 0.
	struct WeatherFrame
	{
		glm::dvec3 FallDirection = glm::dvec3(0.0, -1.0, 0.0);
		glm::i64vec3 BoxCell = glm::i64vec3(0);
		glm::dvec3 BoxMin = glm::dvec3(0.0);
		glm::i64vec3 OcclusionCell = glm::i64vec3(0);
		glm::dmat4 OcclusionViewProjection = glm::dmat4(1.0);
		double OcclusionTexelDepth = 0.0;
		glm::dvec3 Anchor = glm::dvec3(0.0); // M68

		bool operator==(const WeatherFrame&) const = default;
	};

	// The fall direction of `weather` in `wind`: (0, -1, 0) tilted toward the wind's steady velocity (its horizontal Direction
	// normalized, times Strength, no gusts) over FallSpeed, the tilt's tangent capped at MaxWeatherFallSlant, normalized; straight
	// down without an enabled wind. Pure, double precision.
	[[nodiscard]] glm::dvec3 ComputeWeatherFallDirection(const RenderWeather& weather, const RenderWind& wind);

	// The frame of `weather` seen from `camera` in `wind`. M68: `camera` is in the render space whose zero stands for the world
	// point `anchor` (a world position at an anchor of 0): the frame is the one of the camera's world position, anchor + camera
	// in double, with BoxMin and the occlusion matrix in render space. Pure.
	[[nodiscard]] WeatherFrame MakeWeatherFrame(const RenderWeather& weather, const RenderWind& wind, const glm::dvec3& camera,
		const glm::dvec3& anchor = glm::dvec3(0.0));

	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3F, as the W68.3 review's measure decided): the
	// precipitation occlusion face of `frame` as absolute data, the static shadow cache's key of it (ShadowRenderInputs::
	// PrecipitationKey): XXH64 of the face's cell (OcclusionCell), the drops' box's world corner (BoxMin plus Anchor) and the
	// fall direction, which place the face in the world whatever the anchor; never 0. Pure.
	[[nodiscard]] uint64_t MakeWeatherOcclusionKey(const WeatherFrame& frame);

	// The view's WeatherConstants for `weather` at its Time in `frame`: the counts, sizes, colour and phases of the file
	// comment, PreviousFallDelta and PreviousSwayPhase from `previousTime` (the view's previous render's Time; none after a
	// history reset: no motion), OceanHeight and WeatherFlagOcean from `oceanHeight`, WeatherFlagOcclusion when `occlusion`
	// (the map holds this render's face). A disabled weather gives the zero constants (Flags 0). Pure.
	[[nodiscard]] WeatherConstants MakeWeatherConstants(const RenderWeather& weather, const WeatherFrame& frame, std::optional<double> previousTime,
		std::optional<float> oceanHeight, bool occlusion);

}
