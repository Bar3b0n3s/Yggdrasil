#include "EnginePCH.h"
#include "Engine/Scene/VolumetricFogValidation.h"

#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <format>

namespace Engine {

	std::vector<VolumetricFogSceneIssue> FindVolumetricFogIssues(const Scene& scene)
	{
		std::vector<VolumetricFogSceneIssue> issues;
		if (scene.GetRegistry().view<VolumetricFogComponent>().empty())
			return issues;
		scene.ForEachCanonical([&scene, &issues](ConstEntity entity)
		{
			const VolumetricFogComponent* volume = entity.TryGetComponent<VolumetricFogComponent>();
			const FogComponent* fog = entity.TryGetComponent<FogComponent>();
			if (volume == nullptr || fog == nullptr)
				return;
			const bool noMedium = !(fog->Density > 0.0f) && !(fog->HeightDensity > 0.0f);
			const bool startsBeyond = fog->StartDistance >= volume->MaxDistance;
			if (!noMedium && !startsBeyond)
				return;
			const std::string path = scene.GetEntityPath(entity);
			issues.push_back(VolumetricFogSceneIssue{
				.Code = std::string(RenderVolumetricFogEmptyCode),
				.Entity = entity.GetUUID(),
				.Component = "VolumetricFog",
				.Field = noMedium ? std::string() : std::string("MaxDistance"),
				.Message = noMedium
					? std::format("the VolumetricFog of '{}' draws nothing: its Fog's Density and HeightDensity are both 0", path)
					: std::format("the VolumetricFog of '{}' draws nothing: its Fog starts at {} m, at or beyond its MaxDistance of {} m", path,
						  fog->StartDistance, volume->MaxDistance),
				.Hint = noMedium ? "Give the Fog a Density or a HeightDensity above 0 (ramp Fog.Density with the weather), or remove the VolumetricFog."
								 : "Raise VolumetricFog.MaxDistance past Fog.StartDistance, or lower the Fog's StartDistance.",
			});
		});
		return issues;
	}

}
