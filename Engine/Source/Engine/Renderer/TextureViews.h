#pragma once

#include "Engine/Core/Base.h"

#include <cstdint>

// The texture views of one view (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F and 3H;
// Architecture §8.3 "Texture views"): the rules a SceneRenderer follows for the snapshot's TextureViews
// (Renderer/RenderSnapshot.h), each rendered by a child SceneRenderer of its own (SceneRendererTextureViews.cpp) into an
// image the view's Ui pass samples for the raw images that name it. Pure: integer arithmetic only.
//
//   - Slots. The first MaxTextureViewsPerView texture views of the snapshot, in its order, take the slots 0 to 3, keyed by
//     their camera's UUID; the rest are dropped (counted in RenderStats::DroppedTextureViews, logged once per renderer),
//     and their raw images draw their Color.
//   - The rate. A slot renders on the view's render `renderIndex` when IsTextureViewDue holds, when it has no image yet,
//     or when its history starts afresh (the view's own history reset, or its camera's projection, size or entity
//     changed); between its renders its raw images sample its last image. A renderer whose specification sets
//     TextureViewsEveryRender (ViewportCapture's) renders every slot on every render.

namespace Engine {

	// The most texture views one view renders.
	inline constexpr uint32_t MaxTextureViewsPerView = 4;

	// Whether slot `slot` (0 to MaxTextureViewsPerView - 1) renders on the view's render `renderIndex` (counting the view's
	// renders from 0) at UpdateInterval `interval` (>= 1; 0 reads as 1): (renderIndex + slot) % interval == 0, so the slots
	// of one interval render on different renders.
	[[nodiscard]] bool IsTextureViewDue(uint64_t renderIndex, uint32_t slot, uint32_t interval);

}
