#include "EnginePCH.h"
#include "Engine/Scene/Weather.h"

#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/WeatherComponent.h"
#include "Engine/Scene/Scene.h"

#include <entt/entt.hpp>

namespace Engine {

	SceneWeather FindSceneWeather(const Scene& scene)
	{
		const entt::registry& registry = scene.GetRegistry();
		SceneWeather found;
		for (const auto [entity, weather, id] : registry.view<const WeatherComponent, const IDComponent>().each())
		{
			if (registry.all_of<HierarchyDisabledTag>(entity))
				continue;
			if (found.Weather == nullptr || id.ID < found.Entity)
				found = SceneWeather{ .Weather = &weather, .Entity = id.ID };
		}
		return found;
	}

}
