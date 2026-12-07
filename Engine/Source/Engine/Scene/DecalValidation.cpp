#include "EnginePCH.h"
#include "Engine/Scene/DecalValidation.h"

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <format>
#include <optional>
#include <string_view>
#include <vector>

namespace Engine {

	std::vector<DecalSceneIssue> FindDecalIssues(const Scene& scene)
	{
		std::vector<DecalSceneIssue> issues;
		if (!HasDecals(scene))
			return issues;
		std::vector<AssetHandle> materials;
		std::optional<DecalSceneIssue> crowded;
		scene.ForEachCanonical([&scene, &issues, &materials, &crowded](ConstEntity entity)
		{
			const auto check = [&](std::string_view component, AssetHandle material)
			{
				if (!material.IsValid())
				{
					issues.push_back(DecalSceneIssue{
						.Code = std::string(RenderDecalInvalidCode),
						.Entity = entity.GetUUID(),
						.Component = std::string(component),
						.Field = "Material",
						.Message = std::format("the {} '{}' has no Material, so it draws nothing", component, scene.GetEntityPath(entity)),
						.Hint = std::format("Assign the {}'s Material, the material it projects.", component),
					});
					return;
				}
				if (std::ranges::find(materials, material) != materials.end())
					return;
				materials.push_back(material);
				if (materials.size() == MaxDecalMaterials + 1)
				{
					crowded = DecalSceneIssue{
						.Code = std::string(RenderDecalInvalidCode),
						.Entity = entity.GetUUID(),
						.Component = std::string(component),
						.Field = "Material",
						.Message = std::format("the scene's decals name more than {} materials (the {} '{}' names the {}th): a view draws the decals of "
											   "at most {} materials at once and drops the rest",
							MaxDecalMaterials, component, scene.GetEntityPath(entity), MaxDecalMaterials + 1, MaxDecalMaterials),
						.Hint = std::format("Share materials between decals so the scene names at most {}.", MaxDecalMaterials),
					};
				}
			};
			if (const DecalComponent* decal = entity.TryGetComponent<DecalComponent>())
				check("Decal", decal->Material.GetHandle());
			if (const DecalSetComponent* set = entity.TryGetComponent<DecalSetComponent>())
				check("DecalSet", set->Material.GetHandle());
		});
		if (crowded.has_value())
			issues.push_back(std::move(*crowded));
		return issues;
	}

}
