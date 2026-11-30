#include "EnginePCH.h"
#include "Engine/Renderer/TextureViews.h"

namespace Engine {

	bool IsTextureViewDue(uint64_t renderIndex, uint32_t slot, uint32_t interval)
	{
		const uint64_t period = interval == 0 ? 1u : interval;
		return (renderIndex + slot) % period == 0;
	}

}
