#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

// The scene's weather (Architecture §8.3 "Weather"; M61, Docs/Decisions/0082-m61-weather.md decision 3G): finding a scene's
// Weather, which render extraction copies into the snapshot (RenderWeather) for the renderer's Precipitation pass, its
// occlusion face and the surface functions' wetness (Renderer/Weather.h).

namespace Engine {

	class Scene;
	struct WeatherComponent;

	// A scene's Weather and its entity: null and a null UUID without one.
	struct SceneWeather
	{
		const WeatherComponent* Weather = nullptr;
		UUID Entity{};
	};

	// The scene's effectively enabled Weather (no HierarchyDisabledTag). Weather is UniquePerScene, so a scene holds at most
	// one; with several (a hand-edited file that SCENE_DUPLICATE_UNIQUE_COMPONENT reports), the one on the entity of the
	// lowest UUID, so the choice is the same on every run (FindSceneWind's rule).
	[[nodiscard]] SceneWeather FindSceneWeather(const Scene& scene);

}
