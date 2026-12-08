#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry enum "WeatherPrecipitation" (M61, Docs/Decisions/0082-m61-weather.md decision 3A): what a Weather lets fall.
	enum class WeatherPrecipitation : uint8_t
	{
		None, // nothing falls; Wetness still wets
		Rain, // streaks DropLength long, with splashes where they land
		Snow  // soft flakes DropWidth wide that sway as they fall, without splashes
	};

	// The bounds of the Weather component's fields (its registry ranges, Scene/Registration/WeatherRegistration.cpp).
	inline constexpr float MinWeatherArea = 5.0f;   // metres, the box's half side
	inline constexpr float MaxWeatherArea = 100.0f; // metres
	inline constexpr float MinWeatherFallSpeed = 0.1f;
	inline constexpr float MaxWeatherFallSpeed = 50.0f; // m/s
	inline constexpr float MaxWeatherDropLength = 2.0f; // metres
	inline constexpr float MinWeatherDropWidth = 0.001f;
	inline constexpr float MaxWeatherDropWidth = 0.1f;  // metres
	inline constexpr float MaxWeatherSplashSize = 1.0f; // metres

	// Registry name "Weather", version 1, category Weather (M61, Docs/Decisions/0082-m61-weather.md decision 3A; Architecture
	// §5.3, §8.3 "Weather" and "Wetness"): the scene's precipitation and wetness, unique per scene, in a category of its own;
	// script-visible through its generated proxy. Presentation only: nothing it draws is simulated or hashed, while its fields
	// are ordinary scene data, which the scene's serialization (and so the state hash) covers.
	//   - The drops: round(Rate * MaxPrecipitationDrops) (Renderer/RenderSnapshot.h, 65,536) rain streaks or snow flakes
	//     in a box of half side Area round the camera, falling at FallSpeed along the fall direction (straight down, slanted
	//     by the scene Wind's steady velocity, at most 45 degrees), each a pure function of Seed, its index, the world time
	//     and the camera's cell, so a capture at one time is exact. They stop at what casts a shadow and at every terrain
	//     (the occlusion map above the camera), at the Ocean's base plane, and at the box. Rain draws streaks DropLength
	//     long and DropWidth wide; Snow draws discs DropWidth wide swaying about their line. Color is their linear albedo
	//     and opacity, lit by the view's lights.
	//   - Splashes (Rain with Splashes): crowns SplashSize wide on the tops the occlusion map holds, round(Rate *
	//     MaxPrecipitationSplashes) slots (4,096) of 0.25 s each.
	//   - Wetness: from 0 (dry) to 1 (soaked), every Opaque and Mask surface facing up and open to the sky darkens and
	//     glosses; a game ramps it with the rain in OnFixedUpdate. Scene-wide, whatever Precipitation says.
	// In edit scenes the drops stand still at time 0; in play they follow the world's clock, so a world pause holds them.
	struct WeatherComponent
	{
		WeatherPrecipitation Precipitation = WeatherPrecipitation::Rain;
		float Rate = 0.5f;                                    // [0, 1], the share of MaxPrecipitationDrops drawn
		float Area = 25.0f;                                   // metres, [MinWeatherArea, MaxWeatherArea]
		float FallSpeed = 9.0f;                               // m/s, [MinWeatherFallSpeed, MaxWeatherFallSpeed]; snow about 1
		float DropLength = 0.4f;                              // metres, [0, MaxWeatherDropLength]; Rain only
		float DropWidth = 0.01f;                              // metres, [MinWeatherDropWidth, MaxWeatherDropWidth]
		glm::vec4 Color = glm::vec4(1.0f, 1.0f, 1.0f, 0.25f); // linear RGB and opacity, each [0, 1]
		bool Splashes = true;                                 // Rain only
		float SplashSize = 0.15f;                             // metres, [0, MaxWeatherSplashSize]
		float Wetness = 0.0f;                                 // [0, 1]
		uint32_t Seed = 0;
	};

}
