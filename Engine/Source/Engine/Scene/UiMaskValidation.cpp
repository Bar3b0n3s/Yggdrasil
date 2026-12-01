#include "EnginePCH.h"
#include "Engine/Scene/UiMaskValidation.h"

#include "Engine/Scene/Components/UiImageComponent.h"
#include "Engine/Scene/Components/UiMaskComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <format>
#include <string_view>

namespace Engine {

	namespace Utils {

		// Why an Image mask on `entity` has no image to mask by, or empty when it has one (UiMaskDiagnosticCodes' rule).
		static std::string_view FindMissingUiMaskImage(ConstEntity entity)
		{
			if (const UiImageComponent* image = entity.TryGetComponent<UiImageComponent>())
				return image->Sheet.IsValid() ? std::string_view() : "its UiImage has no Sheet";
			if (const UiRawImageComponent* raw = entity.TryGetComponent<UiRawImageComponent>())
			{
				if (raw->Camera.IsValid())
					return "its UiRawImage shows a Camera, whose texture view masks by its rectangle";
				return raw->Texture.IsValid() ? std::string_view() : "its UiRawImage has no Texture";
			}
			return "it has no UiImage or UiRawImage";
		}

	}

	std::vector<UiMaskSceneIssue> FindUiMaskIssues(const Scene& scene)
	{
		std::vector<UiMaskSceneIssue> issues;
		if (scene.GetRegistry().view<UiMaskComponent>().empty())
			return issues;
		scene.ForEachCanonical([&scene, &issues](ConstEntity entity)
		{
			const UiMaskComponent* mask = entity.TryGetComponent<UiMaskComponent>();
			if (mask == nullptr || mask->Shape != UiMaskShape::Image)
				return;
			const std::string_view missing = Utils::FindMissingUiMaskImage(entity);
			if (missing.empty())
				return;
			issues.push_back(UiMaskSceneIssue{
				.Code = std::string(UiMaskInvalidCode),
				.Entity = entity.GetUUID(),
				.Component = "UiMask",
				.Field = "Shape",
				.Message = std::format("the UI mask '{}' masks by its image's alpha, but {}; it masks by its rectangle", scene.GetEntityPath(entity), missing),
				.Hint = "Give the element a UiImage with a Sheet or a UiRawImage with a Texture, or set UiMask.Shape to Rectangle or Ellipse.",
			});
		});
		return issues;
	}

}
