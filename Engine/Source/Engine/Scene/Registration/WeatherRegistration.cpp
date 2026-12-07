#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentRegistration.h"

// The Weather category (M61, Docs/Decisions/0082-m61-weather.md decision 3A; ADR 0060's phase 11 ledger: the 22nd category,
// after M47's Water and M59's Decals): the Weather component, the scene's rain, snow and wetness, which the renderer's
// Precipitation pass, its occlusion face and the surface functions' wetness read (Renderer/Weather.h).

namespace Engine {

	void RegisterWeatherComponents(TypeRegistry& registry)
	{
		registry.Enum<WeatherPrecipitation>("WeatherPrecipitation", "What a Weather lets fall round the camera.")
			.Entry(WeatherPrecipitation::None, "None", "Nothing falls; Wetness still wets the surfaces.")
			.Entry(WeatherPrecipitation::Rain, "Rain", "Streaks DropLength long that splash where they land.")
			.Entry(WeatherPrecipitation::Snow, "Snow", "Soft flakes DropWidth wide that sway as they fall, without splashes.");

		RegisterComponent<WeatherComponent>(registry, "Weather",
			"The scene's rain or snow round the camera, which stops at what casts a shadow and at terrains, and its wetness, which darkens and "
			"glosses the surfaces open to the sky (one per scene). Presentation only.")
			.Category("Weather")
			.Version(1)
			.Flags(ComponentFlags::UniquePerScene)
			.Field("Precipitation", &WeatherComponent::Precipitation, "What falls: nothing, rain or snow.")
			.Field("Rate", &WeatherComponent::Rate, "The share of the most drops (65,536) that fall round the camera, from none (0) to all (1).",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Area", &WeatherComponent::Area, "The half side of the box of drops round the camera, in metres.",
				{ .Min = static_cast<double>(MinWeatherArea), .Max = static_cast<double>(MaxWeatherArea), .Unit = "m" })
			.Field("FallSpeed", &WeatherComponent::FallSpeed, "How fast the drops fall, in metres per second: rain about 9, snow about 1.",
				{ .Min = static_cast<double>(MinWeatherFallSpeed), .Max = static_cast<double>(MaxWeatherFallSpeed), .Unit = "m/s" })
			.Field("DropLength", &WeatherComponent::DropLength, "The length of a rain streak, in metres; snow ignores it.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxWeatherDropLength), .Unit = "m" })
			.Field("DropWidth", &WeatherComponent::DropWidth, "The width of a rain streak or the diameter of a snow flake, in metres.",
				{ .Min = static_cast<double>(MinWeatherDropWidth), .Max = static_cast<double>(MaxWeatherDropWidth), .Unit = "m" })
			.ColorField("Color", &WeatherComponent::Color,
				"The linear colour of the drops and splashes, lit by the view's lights, with their opacity in the fourth component.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Splashes", &WeatherComponent::Splashes, "Whether rain splashes on the tops it lands on.")
			.Field("SplashSize", &WeatherComponent::SplashSize, "The width of a splash's crown, in metres.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxWeatherSplashSize), .Unit = "m" })
			.Field("Wetness", &WeatherComponent::Wetness,
				"How wet the surfaces facing up and open to the sky are, from dry (0) to soaked (1): they darken and gloss. Ramp it with the rain.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Seed", &WeatherComponent::Seed, "Seeds where the drops and splashes fall, so a capture at one time is the same in every build.");
	}

}
