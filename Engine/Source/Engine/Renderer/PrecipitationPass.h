#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/PipelineFactory.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <vector>

// The Precipitation pass (Architecture §8.3 "Weather"; M61, Docs/Decisions/0082-m61-weather.md decision 3D): a view's rain
// or snow round the camera and the rain's splashes, drawn by the Precipitation program (Passes/Precipitation.slang) in the
// Sprites stage after the particles (its stats row "Precipitation"), so the HDR post chain sees them. The drops and splashes
// are a pure function of the view's WeatherConstants (Shared/WeatherConstants.h, Renderer/Weather.h's MakeWeatherConstants)
// and its precipitation occlusion map, both in the view's forward set (b10 and t28), so the pass keeps no per-view state:
//   - PrecipitationColor: the drops (DropCount instances), then the splashes (SplashCount), two instanced draws of one quad
//     each into SceneColor with SceneDepth tested (reverse-Z GreaterOrEqual) and not written, straight alpha (colour by
//     SrcAlpha and InvSrcAlpha, the target's alpha by One and InvSrcAlpha, as the ParticlesAlpha pipeline), nothing culled;
//   - PrecipitationVelocity, in a view with TAA: the drops again into SceneVelocity with SceneDepth tested, their motion
//     where their shape's core covers.
// Each quad's two triangles come from the pass's index buffer (0, 1, 2, 2, 1, 3), so a corner's lighting is shared; no
// vertex buffer. PrecipitationPass is created once per device at startup and owned by SceneRendererPipelines (place 1 of ADR
// 0029 decision 27): its two pipelines and its index buffer, so the recreation protocol covers it with the pipeline set.
// Main thread. Not copyable or movable.

namespace Engine {

	struct RenderPassCounters;

	class GraphicsDevice;

	struct PrecipitationPassInputs
	{
		// SceneColor with SceneDepth (the forward passes' framebuffer); never null.
		nvrhi::IFramebuffer* ColorFramebuffer = nullptr;
		// SceneVelocity with SceneDepth, for a view with TAA; null draws no motion.
		nvrhi::IFramebuffer* VelocityFramebuffer = nullptr;
		// The view's forward set (set 0: Renderer/Private/ForwardPipelines.h), whose WeatherConstants and occlusion map the
		// drops are drawn from; never null.
		nvrhi::IBindingSet* ViewSet = nullptr;
		uint32_t DropCount = 0;   // WeatherConstants::DropCount
		uint32_t SplashCount = 0; // WeatherConstants::SplashCount
	};

	class PrecipitationPass
	{
	public:
		// PrecipitationColor and PrecipitationVelocity.
		static constexpr uint32_t PipelineCount = 2;

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class PrecipitationPass;
		};

		// Use Create.
		explicit PrecipitationPass(ConstructionKey key);
		~PrecipitationPass();

		PrecipitationPass(const PrecipitationPass&) = delete;
		PrecipitationPass& operator=(const PrecipitationPass&) = delete;

		// Creates the two pipelines (checked against their reflection) on `forwardViewLayout`, the mesh forward passes' set 0, and
		// the index buffer. `device` is a documented back-reference that outlives the pass. Errors: those of PipelineFactory and
		// the GraphicsDevice wrappers (Gpu: an out-of-memory creation, §8.14 item 7).
		[[nodiscard]] static Result<Scope<PrecipitationPass>> Create(GraphicsDevice& device, PipelineFactory& pipelines,
			nvrhi::IBindingLayout& forwardViewLayout);

		// The layout descriptions of the two pipelines, for "Shaders: LayoutsMatchReflection".
		[[nodiscard]] static std::vector<PipelineLayoutDescription> GetLayoutDescriptions();
		[[nodiscard]] uint32_t GetPipelineCount() const;

		// Records the drops and splashes of `inputs` under the caller's stats row ("Precipitation"), as the file comment states,
		// adding the draws and triangles to `counters` (a hidden drop's triangles counted too). Records nothing for no drops and
		// no splashes. Asserts the inputs.
		void Record(nvrhi::ICommandList& commandList, const PrecipitationPassInputs& inputs, RenderPassCounters& counters) const;
	private:
		struct State;
		Scope<State> m_State;
	};

}
