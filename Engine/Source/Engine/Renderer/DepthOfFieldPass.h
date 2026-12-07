#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/PipelineFactory.h"
#include "Engine/Renderer/PassBindingCache.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStats.h"
#include "Shared/DepthOfFieldConstants.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <vector>

// The DepthOfField pass (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3F; Architecture §8.3): a camera lens's depth
// of field, three compute pipelines of the program DepthOfField (Passes/DepthOfField.slang) in the HdrPost stage after TAA
// and before Bloom, recorded under the stats row DepthOfField only when the render's camera has a lens with DepthOfField on,
// in a Lit view with a perspective camera, outside the wireframe and pixel-art mode and never in a Simple texture view
// (SceneRenderer's RecordDepthOfField). It follows TAA's resolve, so TAA's history keeps the unblurred image, and bloom,
// exposure and the tonemap read the blurred one:
//   1. CSPrefilter: SceneColor and each pixel's signed blur radius (from SceneDepth, the thin lens of
//      Shared/DepthOfFieldConstants.h) at half resolution into the first DepthOfFieldHalf image;
//   2. CSGather: the far and near fields over a disc of the lens's taps (16, 32 or 48 by its quality), each tap the texel
//      nearest its position, into the second and third;
//   3. CSComposite: SceneColor blended with the fields at full resolution into DepthOfFieldColor, the far field upsampled
//      from the texels whose own blur reaches past a pixel (so a sharp foreground keeps no halo of its own colour), which
//      the pass then copies into SceneColor (SceneColor is no storage image, as for TAA's resolve).
// A pixel in focus that no near blur covers keeps its bytes. No history: a render's result depends only on its inputs, so
// captures are byte-identical whatever their warm-up.
//
// The pass is created by SceneRendererPipelines::CreatePipelines (the placement rule's place 1, ADR 0029 decision 27); its
// targets are each SceneRenderer's (place 2: SceneRendererTargets' DepthOfFieldHalf and DepthOfFieldColor, from GetHalfDesc
// and GetColorDesc), acquired from the view's pool by its first render with depth of field at a size and dropped with its
// targets (a resize, ReleaseTargets, a device loss's release). The pass keeps no binding sets: each Record takes them from
// the view's PassBindingCache. Main thread only; not copyable or movable.

namespace Engine {

	class GraphicsDevice;

	// The gather's taps per RenderLensQuality (Low, Medium, High).
	inline constexpr std::array<uint32_t, 3> DepthOfFieldTapCounts = { 16, 32, 48 };
	// The sensor height of the thin lens, in millimetres (a full-frame sensor's): the focal length of a vertical field of view
	// fov is DepthOfFieldSensorHeight / 2 / tan(fov / 2).
	inline constexpr float DepthOfFieldSensorHeight = 24.0f;
	// The image height MaxBlur is given for: a lens's largest radius is MaxBlur * height / DepthOfFieldReferenceHeight pixels.
	inline constexpr float DepthOfFieldReferenceHeight = 1080.0f;

	// The push constants of a render of `lens` through a perspective camera of `verticalFov` degrees and near plane
	// `nearClip` metres into a `width` x `height` SceneColor (Shared/DepthOfFieldConstants.h). Every value is bounded first, a
	// non-finite one taking its CameraLens default: the field of view to [1, 179] degrees, the near plane above 0, the focus
	// to [0.1, 10,000] m and then to at least twice the focal length (the thin lens forms no image nearer), the f-number to
	// [0.7, 32], MaxBlur to [1, 64]; an unknown quality takes Medium's taps. Pure.
	[[nodiscard]] DepthOfFieldConstants MakeDepthOfFieldConstants(const RenderLens& lens, float verticalFov, float nearClip, uint32_t width, uint32_t height);

	// One record's resources, borrowed for the call.
	struct DepthOfFieldPassInputs
	{
		// The resolved HDR image (SceneColorFormat, shader-readable and a copy destination): the pass reads it and copies the
		// composite back into it. Never null.
		nvrhi::ITexture* SceneColor = nullptr;
		nvrhi::ITexture* SceneDepth = nullptr; // SceneDepthFormat at SceneColor's size; never null
		// The three half-resolution images (GetHalfDesc at SceneColor's size): the prefiltered image, the far field and the near
		// field. Never null, each distinct.
		std::array<nvrhi::ITexture*, 3> Half{};
		nvrhi::ITexture* Color = nullptr; // the composite (GetColorDesc at SceneColor's size); never null
		DepthOfFieldConstants Constants{};
	};

	class DepthOfFieldPass
	{
	public:
		// CSPrefilter, CSGather and CSComposite.
		static constexpr uint32_t PipelineCount = 3;

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class DepthOfFieldPass;
		};

		// Use Create.
		explicit DepthOfFieldPass(ConstructionKey key);
		~DepthOfFieldPass();

		DepthOfFieldPass(const DepthOfFieldPass&) = delete;
		DepthOfFieldPass& operator=(const DepthOfFieldPass&) = delete;

		// Creates the three pipelines (each checked against its reflection) and the LinearClamp sampler. `device` is a
		// documented back-reference that outlives the pass. Errors: those of PipelineFactory and the GraphicsDevice wrappers (a
		// Gpu error is an out-of-memory creation, FatalError(OutOfMemory) for a caller at startup, §8.14 item 7).
		[[nodiscard]] static Result<Scope<DepthOfFieldPass>> Create(GraphicsDevice& device, PipelineFactory& pipelines);

		// The layout descriptions of the three pipelines, for "Shaders: LayoutsMatchReflection": set 0 holds the push
		// constants and, for CSPrefilter, t0 SceneColor, t1 SceneDepth and u0 the prefiltered image; for CSGather, t0 the
		// prefiltered image, u0 the far field and u1 the near field; for CSComposite, t0 SceneColor, t1 SceneDepth, t2 the far
		// field, t3 the near field, s0 LinearClamp and u0 the composite (each storage image RGBA16_FLOAT).
		[[nodiscard]] static std::vector<PipelineLayoutDescription> GetLayoutDescriptions();

		// One DepthOfFieldHalf image of a `width` x `height` SceneColor: (width + 1) / 2 x (height + 1) / 2, RGBA16_FLOAT,
		// shader-readable and a storage image, kept in ShaderResource between command lists.
		[[nodiscard]] static nvrhi::TextureDesc GetHalfDesc(uint32_t width, uint32_t height);
		// The DepthOfFieldColor image of a `width` x `height` SceneColor: SceneColorFormat, shader-readable, a storage image
		// and a copy source, kept in ShaderResource between command lists.
		[[nodiscard]] static nvrhi::TextureDesc GetColorDesc(uint32_t width, uint32_t height);

		// The pipelines Create made (PipelineCount).
		[[nodiscard]] uint32_t GetPipelineCount() const;

		// Records the three steps over inputs.SceneColor into `commandList` (open), with binding sets from the view's
		// `bindings`, then the copy of inputs.Color into inputs.SceneColor, adding 3 to counters.Dispatches. Errors, with
		// nothing recorded: InvalidArgument for a missing input, two equal half images, or a depth, half or composite image or
		// constants' ImageSize that is not the one SceneColor's size gives; those of creating a binding set for new resources
		// (Gpu). Main thread.
		[[nodiscard]] Status Record(nvrhi::ICommandList& commandList, PassBindingCache& bindings, const DepthOfFieldPassInputs& inputs,
			RenderPassCounters& counters);
	private:
		// The back-reference, the pipelines and the sampler (DepthOfFieldPass.cpp).
		struct State;
		Scope<State> m_State;
	};

}
