#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// The view's weather (M61, Docs/Decisions/0082-m61-weather.md decision 3F; Renderer/Weather.h, MakeWeatherConstants): one
	// constant buffer per view of a renderer, written once per render from the snapshot's RenderWeather and bound at
	// WeatherConstantsRegister (b10) of set 0 in the forward, mesh prepass and picking layouts and the terrain prepass's view
	// layout (Renderer/Private/ForwardPipelines.h), beside the occlusion map at PrecipitationOcclusionRegister (t28). The
	// Precipitation program draws the drops and splashes from it; the surface functions wet with it (Common/Wetness.slang);
	// the Water program declares it unread. Every time the shader reads is a phase the CPU folds in double precision, so a
	// long session keeps float precision:
	//   - OcclusionViewProjection: render space (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3H: the
	//     world less the snapshot's AnchorOrigin, as every position here) to the occlusion map's clip space (orthographic, looking along FallDirection over a
	//     box of half side 1.75 x Area about the drops' box's centre in the fall direction's frame, holding the whole box);
	//     OcclusionInverseViewProjection: its inverse, which places a splash on the map's top;
	//   - FallDirection: the unit fall direction (-Y slanted by the steady wind, at most 45 degrees); FallSpeed in m/s;
	//   - BoxMin: the camera's position less Area on every axis (the drops' box, metres in render space); Area its half side;
	//   - FallOffset: each axis of FallDirection x FallSpeed x Time modulo 2 Area, in [0, 2 Area); CameraFold: the box's world
	//     corner (BoxMin plus the anchor, in double) modulo 2 Area, in [0, 2 Area). A drop of hashed base b (in [0, 2 Area)) is at BoxMin + mod(b + FallOffset - CameraFold,
	//     2 Area): world-anchored, so a camera's move never moves a drop;
	//   - PreviousFallDelta: FallDirection x FallSpeed x (Time - the previous render's Time), the drops' motion since that
	//     render (0 after a history reset), for their motion vectors; PreviousSwayPhase the same for the snow's sway;
	//   - DropLength, DropWidth, SplashSize, Color (linear, with opacity): the Weather's;
	//   - DropCount: round(Rate x MaxPrecipitationDrops), 0 for None or without drops; SplashCount: round(Rate x
	//     MaxPrecipitationSplashes) for Rain with Splashes, else 0; Seed; Precipitation: 0 None, 1 Rain, 2 Snow;
	//   - SplashPhase and SplashCycle: frac and floor (modulo 2^16) of Time / WeatherSplashSlotSeconds; SwayPhase: frac(Time x
	//     WeatherSnowSwayFrequency);
	//   - Wetness: [0, 1]; OceanHeight: the view's Ocean's base height (drops stop there), with WeatherFlagOcean;
	//   - Flags: WeatherFlag*; OcclusionBias: a texel's depth bias in the map's depth units.
	// Without a Weather every member is 0 and Flags 0, so nothing is drawn and no surface is wet.
	struct WeatherConstants
	{
		Float4x4 OcclusionViewProjection;
		Float4x4 OcclusionInverseViewProjection;
		Float3 FallDirection = Float3(0.0f, 0.0f, 0.0f);
		float FallSpeed = 0.0f;
		Float3 BoxMin = Float3(0.0f, 0.0f, 0.0f);
		float Area = 0.0f;
		Float3 FallOffset = Float3(0.0f, 0.0f, 0.0f);
		float DropLength = 0.0f;
		Float3 CameraFold = Float3(0.0f, 0.0f, 0.0f);
		float DropWidth = 0.0f;
		Float3 PreviousFallDelta = Float3(0.0f, 0.0f, 0.0f);
		float SplashSize = 0.0f;
		Float4 Color = Float4(0.0f, 0.0f, 0.0f, 0.0f);
		uint32_t DropCount = 0;
		uint32_t SplashCount = 0;
		uint32_t Seed = 0;
		uint32_t Precipitation = 0;
		float SplashPhase = 0.0f;
		uint32_t SplashCycle = 0;
		float SwayPhase = 0.0f;
		float PreviousSwayPhase = 0.0f;
		float Wetness = 0.0f;
		float OceanHeight = 0.0f;
		uint32_t Flags = 0;
		float OcclusionBias = 0.0f;
	};

	// The Precipitation program's push constants (Renderer/PrecipitationPass.h), at the forward set's DrawConstants range:
	// Splashes 1 draws the splashes' instances, 0 the drops'; Velocity 1 the drops' motion (the PrecipitationVelocity
	// pipeline), whose vertices skip the lighting.
	struct PrecipitationDrawConstants
	{
		uint32_t Splashes = 0;
		uint32_t Velocity = 0;
		uint32_t Padding0 = 0;
		uint32_t Padding1 = 0;
	};

	// WeatherConstants::Flags.
#if defined(ENGINE_SHADER)
	static const uint WeatherFlagEnabled = 1;   // the view draws a Weather (drops or wetness)
	static const uint WeatherFlagOcclusion = 2; // the occlusion map holds this render's face; without it every point is exposed
	static const uint WeatherFlagOcean = 4;     // OceanHeight is the view's Ocean's base: drops stop there
	static const float WeatherSplashSlotSeconds = 0.25;
	static const float WeatherSnowSwayFrequency = 0.5;
#else
inline constexpr uint32_t WeatherFlagEnabled = 1;
inline constexpr uint32_t WeatherFlagOcclusion = 2;
inline constexpr uint32_t WeatherFlagOcean = 4;
inline constexpr double WeatherSplashSlotSeconds = 0.25;
inline constexpr double WeatherSnowSwayFrequency = 0.5;

static_assert(sizeof(WeatherConstants) == 272, "WeatherConstants must match its 272-byte constant buffer layout");
static_assert(sizeof(PrecipitationDrawConstants) == 16, "PrecipitationDrawConstants take the forward set's 16-byte push-constant range");
static_assert(offsetof(WeatherConstants, OcclusionInverseViewProjection) == 64 && offsetof(WeatherConstants, FallDirection) == 128
	&& offsetof(WeatherConstants, BoxMin) == 144 && offsetof(WeatherConstants, FallOffset) == 160 && offsetof(WeatherConstants, CameraFold) == 176
	&& offsetof(WeatherConstants, PreviousFallDelta) == 192 && offsetof(WeatherConstants, Color) == 208 && offsetof(WeatherConstants, DropCount) == 224
	&& offsetof(WeatherConstants, SplashPhase) == 240 && offsetof(WeatherConstants, Wetness) == 256 && offsetof(WeatherConstants, OcclusionBias) == 268);
}
#endif
