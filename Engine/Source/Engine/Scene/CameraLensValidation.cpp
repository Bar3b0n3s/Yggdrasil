#include "EnginePCH.h"
#include "Engine/Scene/CameraLensValidation.h"

#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLensComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <format>

namespace Engine {

	std::vector<CameraLensSceneIssue> FindCameraLensIssues(const Scene& scene)
	{
		std::vector<CameraLensSceneIssue> issues;
		if (scene.GetRegistry().view<CameraLensComponent>().empty())
			return issues;
		scene.ForEachCanonical([&scene, &issues](ConstEntity entity)
		{
			const CameraLensComponent* lens = entity.TryGetComponent<CameraLensComponent>();
			if (lens == nullptr)
				return;
			const CameraTargetComponent* target = entity.TryGetComponent<CameraTargetComponent>();
			if (target != nullptr && target->Path == CameraTargetPath::Simple)
			{
				issues.push_back(CameraLensSceneIssue{
					.Code = std::string(RenderCameraLensIgnoredCode),
					.Entity = entity.GetUUID(),
					.Component = "CameraLens",
					.Message = std::format("the camera '{}' renders a Simple texture view, which applies no lens, so its CameraLens draws nothing",
						scene.GetEntityPath(entity)),
					.Hint = "Set the camera's CameraTarget.Path to Full, or remove its CameraLens.",
				});
				return;
			}
			const CameraComponent* camera = entity.TryGetComponent<CameraComponent>();
			if (lens->DepthOfField && camera != nullptr && camera->Projection == ProjectionType::Orthographic)
			{
				issues.push_back(CameraLensSceneIssue{
					.Code = std::string(RenderCameraLensIgnoredCode),
					.Entity = entity.GetUUID(),
					.Component = "CameraLens",
					.Field = "DepthOfField",
					.Message = std::format("the camera '{}' is orthographic, so its CameraLens's depth of field draws nothing (its vignette still does)",
						scene.GetEntityPath(entity)),
					.Hint = "Give the camera a Perspective projection, or turn CameraLens.DepthOfField off.",
				});
			}
		});
		return issues;
	}

}
