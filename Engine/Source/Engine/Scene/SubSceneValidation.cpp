#include "EnginePCH.h"
#include "Engine/Scene/SubSceneValidation.h"

#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SubScenes.h"

#include <nlohmann/json.hpp>

#include <format>
#include <string>
#include <utility>
#include <vector>

namespace Engine {

	std::vector<SubSceneIssue> FindSubSceneIssues(const Scene& scene)
	{
		std::vector<SubSceneIssue> issues;
		scene.ForEachCanonical([&scene, &issues](ConstEntity anchor)
		{
			const SubSceneComponent* subScene = anchor.TryGetComponent<SubSceneComponent>();
			if (subScene == nullptr)
				return;
			const std::string path = scene.GetEntityPath(anchor);
			const auto add = [&issues, anchor](std::string field, std::string message, std::string hint)
			{
				issues.push_back(SubSceneIssue{ .Code = std::string(SubSceneInvalidCode),
					.Severity = DiagnosticSeverity::Warning,
					.Entity = anchor.GetUUID(),
					.Component = "SubScene",
					.Field = std::move(field),
					.Message = std::move(message),
					.Hint = std::move(hint) });
			};
			if (!subScene->Scene.IsValid())
			{
				add("Scene", std::format("the SubScene of '{}' names no scene, so its island never loads (a load sets Failed)", path),
					"set SubScene.Scene to the island's scene asset");
			}
			if (subScene->Mode == SubSceneMode::Distance && !scene.FindEntityByID(subScene->Source).IsValid())
			{
				add("Source", std::format("the Distance SubScene of '{}' has no Source entity in the scene, so no distance ever loads its island", path),
					"set SubScene.Source to the moving entity (the boat, the player), or make the anchor Manual");
			}
			const ConstEntity proxy = scene.FindEntityByID(subScene->Proxy);
			bool holdsAnchor = false;
			for (ConstEntity current = anchor; proxy.IsValid() && current.IsValid() && !holdsAnchor; current = current.GetParent())
				holdsAnchor = current == proxy;
			if (holdsAnchor)
			{
				add("Proxy",
					std::format("the SubScene of '{}' names itself or an ancestor as its Proxy, which the engine disables while the island is loaded, so the "
								"island would be disabled with it",
						path),
					"make the Proxy a separate silhouette entity outside the anchor's ancestors, or null");
			}
		});
		return issues;
	}

	std::vector<SubSceneIssue> FindSubSceneIslandIssues(const Scene& island, std::string_view world)
	{
		std::vector<SubSceneIssue> issues;
		const TypeRegistry& registry = island.GetTypeRegistry();
		island.ForEachCanonical([&island, &issues, &registry, world](ConstEntity entity)
		{
			const std::string path = island.GetEntityPath(entity);
			for (const ComponentInfo* info : registry.GetComponents())
			{
				if (info->GetHostOps() == nullptr || !info->GetHostOps()->Has(entity))
					continue;
				const Result<Json> value = ComponentAccess::GetComponentJson(entity, info->GetName());
				if (!value)
					continue;
				const SubSceneSettingRule rule = GetSubSceneSettingRule(*info, *value);
				if (rule == SubSceneSettingRule::Kept)
					continue;
				SubSceneIssue issue{ .Entity = entity.GetUUID(), .Component = std::string(info->GetName()) };
				if (info->GetName() == "SubScene")
				{
					issue.Code = std::string(SubSceneNestedCode);
					issue.Severity = DiagnosticSeverity::Error;
					issue.Message = std::format("'{}' holds a SubScene, but this scene is the island of a SubScene in '{}' and sub-scenes nest one level, so a "
												"placement leaves it out",
						path, world);
					issue.Hint = "move the anchor into the world scene, or stop naming this scene from a SubScene";
				}
				else if (rule == SubSceneSettingRule::Demoted)
				{
					issue.Code = std::string(SubSceneSettingsIgnoredCode);
					issue.Field = "Primary";
					issue.Message = std::format("'{}' holds a primary {}, which a placement under a SubScene of '{}' makes non-primary: the world's is used", path,
						info->GetName(), world);
					issue.Hint = "keep it for playing the island alone, or clear Primary";
				}
				else
				{
					issue.Code = std::string(SubSceneSettingsIgnoredCode);
					issue.Message = std::format("'{}' holds a {}, a scene setting a placement under a SubScene of '{}' leaves out: the world's is used", path,
						info->GetName(), world);
					issue.Hint = "keep it for playing or editing the island alone, or move the setting into the world scene";
				}
				issues.push_back(std::move(issue));
			}
		});
		return issues;
	}

}
