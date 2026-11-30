#include "EnginePCH.h"
#include "Engine/Scene/CameraTargetValidation.h"

#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLayersComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/RenderLayerComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <format>

namespace Engine {

	namespace Utils {

		static bool IsDeclaredRenderLayer(const std::string& layer, std::span<const std::string> renderLayers)
		{
			return std::ranges::find(renderLayers, layer) != renderLayers.end();
		}

		// RENDER_CAMERA_TARGET_INVALID of `entity`'s CameraTarget and UiRawImage.
		static void FindTargetIssues(const Scene& scene, ConstEntity entity, std::vector<CameraTargetSceneIssue>& issues)
		{
			const CameraComponent* camera = entity.TryGetComponent<CameraComponent>();
			if (entity.HasComponent<CameraTargetComponent>() && camera != nullptr && camera->Primary)
			{
				issues.push_back(CameraTargetSceneIssue{
					.Code = std::string(RenderCameraTargetInvalidCode),
					.Entity = entity.GetUUID(),
					.Component = "CameraTarget",
					.Message = std::format("the camera '{}' is Primary and has a CameraTarget; a target camera renders into its texture view, never the game view",
						scene.GetEntityPath(entity)),
					.Hint = "Clear Camera.Primary on the target camera and make another camera the scene's primary one, or remove the CameraTarget.",
				});
			}
			const UiRawImageComponent* image = entity.TryGetComponent<UiRawImageComponent>();
			if (image == nullptr || !image->Camera.IsValid())
				return;
			// A Camera naming no entity is ENTITY_DANGLING_REFERENCE's.
			if (const ConstEntity named = scene.FindEntityByID(image->Camera);
				named.IsValid() && (!named.HasComponent<CameraComponent>() || !named.HasComponent<CameraTargetComponent>()))
			{
				issues.push_back(CameraTargetSceneIssue{
					.Code = std::string(RenderCameraTargetInvalidCode),
					.Entity = entity.GetUUID(),
					.Component = "UiRawImage",
					.Field = "Camera",
					.Message = std::format("the raw image '{}' shows '{}', which has no {}; it draws its Color", scene.GetEntityPath(entity),
						scene.GetEntityPath(named), named.HasComponent<CameraComponent>() ? "CameraTarget" : "Camera and CameraTarget"),
					.Hint = "Add a CameraTarget to that camera, or name a camera that has one.",
				});
			}
			if (image->Texture.IsValid())
			{
				issues.push_back(CameraTargetSceneIssue{
					.Code = std::string(RenderCameraTargetInvalidCode),
					.Entity = entity.GetUUID(),
					.Component = "UiRawImage",
					.Field = "Texture",
					.Message = std::format("the raw image '{}' has both a Texture and a Camera; it shows the camera's texture view", scene.GetEntityPath(entity)),
					.Hint = "Clear Texture, or clear Camera to show the texture.",
				});
			}
		}

		// RENDER_LAYER_UNKNOWN of `entity`'s RenderLayer and CameraLayers.
		static void FindLayerIssues(const Scene& scene, ConstEntity entity, std::span<const std::string> renderLayers, std::vector<CameraTargetSceneIssue>& issues)
		{
			if (const RenderLayerComponent* layer = entity.TryGetComponent<RenderLayerComponent>(); layer != nullptr && !IsDeclaredRenderLayer(layer->Layer, renderLayers))
			{
				issues.push_back(CameraTargetSceneIssue{
					.Code = std::string(RenderLayerUnknownCode),
					.Entity = entity.GetUUID(),
					.Component = "RenderLayer",
					.Field = "Layer",
					.Message = std::format("'{}' names the render layer '{}', which RenderLayers.Layers does not declare; it and its descendants draw in Default",
						scene.GetEntityPath(entity), layer->Layer),
					.Hint = "Declare the layer with project.setSettings, or correct the name.",
				});
			}
			const CameraLayersComponent* cameraLayers = entity.TryGetComponent<CameraLayersComponent>();
			if (cameraLayers == nullptr)
				return;
			// One finding a component (a diagnostic's id is its code and site), naming each undeclared name once, in list order.
			std::vector<std::string> unknown;
			for (const std::string& name : cameraLayers->Layers)
			{
				if (!IsDeclaredRenderLayer(name, renderLayers) && std::ranges::find(unknown, name) == unknown.end())
					unknown.push_back(name);
			}
			if (unknown.empty())
				return;
			std::string names;
			for (const std::string& name : unknown)
				names += std::format("{}'{}'", names.empty() ? "" : ", ", name);
			issues.push_back(CameraTargetSceneIssue{
				.Code = std::string(RenderLayerUnknownCode),
				.Entity = entity.GetUUID(),
				.Component = "CameraLayers",
				.Field = "Layers",
				.Message = std::format("the camera '{}' names the render layer(s) {}, which RenderLayers.Layers does not declare; it draws no layer for them",
					scene.GetEntityPath(entity), names),
				.Hint = "Declare the layers with project.setSettings, or correct the names.",
			});
		}

	}

	std::vector<CameraTargetSceneIssue> FindCameraTargetIssues(const Scene& scene, std::span<const std::string> renderLayers)
	{
		std::vector<CameraTargetSceneIssue> issues;
		const entt::registry& registry = scene.GetRegistry();
		if (registry.view<CameraTargetComponent>().empty() && registry.view<UiRawImageComponent>().empty() && registry.view<RenderLayerComponent>().empty()
			&& registry.view<CameraLayersComponent>().empty())
			return issues;
		scene.ForEachCanonical([&scene, &issues, renderLayers](ConstEntity entity)
		{
			Utils::FindTargetIssues(scene, entity, issues);
			Utils::FindLayerIssues(scene, entity, renderLayers, issues);
		});
		return issues;
	}

}
