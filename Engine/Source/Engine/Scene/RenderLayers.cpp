#include "EnginePCH.h"
#include "Engine/Scene/RenderLayers.h"

#include "Engine/Core/Assert.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/CameraLayersComponent.h"
#include "Engine/Scene/Components/RenderLayerComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <cstddef>

namespace Engine {

	uint32_t FindRenderLayerBit(std::string_view layer, std::span<const std::string> layers)
	{
		const size_t count = std::min<size_t>(layers.size(), MaxRenderLayers);
		for (size_t index = 0; index < count; ++index)
		{
			if (layers[index] == layer)
				return 1u << index;
		}
		return 0;
	}

	uint32_t ResolveRenderLayerMask(ConstEntity entity, std::span<const std::string> layers)
	{
		ENGINE_CORE_ASSERT(entity.IsValid(), "ResolveRenderLayerMask needs a valid entity");
		for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
		{
			if (const RenderLayerComponent* layer = current.TryGetComponent<RenderLayerComponent>())
			{
				const uint32_t bit = FindRenderLayerBit(layer->Layer, layers);
				return bit != 0 ? bit : DefaultRenderLayerMask;
			}
		}
		return DefaultRenderLayerMask;
	}

	uint32_t ComputeCameraLayerMask(ConstEntity camera, std::span<const std::string> layers)
	{
		ENGINE_CORE_ASSERT(camera.IsValid(), "ComputeCameraLayerMask needs a valid entity");
		const CameraLayersComponent* cameraLayers = camera.TryGetComponent<CameraLayersComponent>();
		if (cameraLayers == nullptr || layers.empty())
			return AllRenderLayers;
		uint32_t mask = 0;
		for (const std::string& layer : cameraLayers->Layers)
			mask |= FindRenderLayerBit(layer, layers);
		return mask;
	}

	bool HasRenderLayers(const Scene& scene)
	{
		return !scene.GetRegistry().view<RenderLayerComponent>().empty();
	}

}
