#include "EnginePCH.h"
#include "Engine/Renderer/PrecipitationPass.h"

#include "Engine/Core/Assert.h"
#include "Engine/Graphics/CommandListRecording.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Renderer/Private/ForwardPipelines.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneTargetFormats.h"
#include "Shared/DecalConstants.h"
#include "Shared/DrawConstants.h"
#include "Shared/EnvironmentConstants.h"
#include "Shared/FogConstants.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/PlanarReflectionConstants.h"
#include "Shared/ProbeConstants.h"
#include "Shared/ShadowConstants.h"
#include "Shared/ViewConstants.h"
#include "Shared/WeatherConstants.h"
#include "Shared/WindConstants.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace Engine {

	static_assert(sizeof(PrecipitationDrawConstants) == sizeof(DrawConstants), "the precipitation's push constants take the mesh pipelines' range");

	namespace Utils {

		constexpr std::string_view PrecipitationProgram = "Precipitation";
		// One quad's two triangles over its corners 0 to 3 (Passes/Precipitation.slang's Corners).
		constexpr std::array<uint16_t, 6> PrecipitationQuadIndices = { 0, 1, 2, 2, 1, 3 };

		// The colour pipeline's description, or with `velocity` the velocity pipeline's: set 0 the forward view layout.
		[[nodiscard]] static PipelineLayoutDescription MakePrecipitationDescription(bool velocity)
		{
			return {
				.Name = velocity ? "PrecipitationVelocity" : "PrecipitationColor",
				.Program = std::string(PrecipitationProgram),
				.Entries = { "VSMain", velocity ? "PSVelocity" : "PSColor" },
				.BindingLayouts = { GetForwardViewLayout() },
				.ConstantBuffers = {
					{ .Set = 0, .Register = ViewConstantsRegister, .ByteSize = sizeof(ViewConstants) },
					{ .Set = 0, .Register = EnvironmentConstantsRegister, .ByteSize = sizeof(EnvironmentConstants) },
					{ .Set = 0, .Register = ShadowConstantsRegister, .ByteSize = sizeof(ShadowConstants) },
					{ .Set = 0, .Register = LightClusterConstantsRegister, .ByteSize = sizeof(LightClusterConstants) },
					{ .Set = 0, .Register = ProbeConstantsRegister, .ByteSize = sizeof(ProbeConstants) },
					{ .Set = 0, .Register = FogConstantsRegister, .ByteSize = sizeof(FogConstants) },
					{ .Set = 0, .Register = PlanarReflectionConstantsRegister, .ByteSize = sizeof(PlanarReflectionConstants) },
					{ .Set = 0, .Register = WindConstantsRegister, .ByteSize = sizeof(WindConstants) },
					// M59's decals (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the forward set's, declared unread by
					// Precipitation.slang (the declaring rule, phase 11's landing).
					{ .Set = 0, .Register = DecalConstantsRegister, .ByteSize = sizeof(DecalConstants) },
					{ .Set = 0, .Register = WeatherConstantsRegister, .ByteSize = sizeof(WeatherConstants) },
				},
			};
		}

		// A pipeline: quads without vertex attributes, nothing culled, SceneDepth tested with GreaterOrEqual (reverse-Z) and not
		// written; the colour pipeline into SceneColor with straight alpha (colour SrcAlpha / InvSrcAlpha, alpha One /
		// InvSrcAlpha), the velocity one into SceneVelocity, replacing the motion where it covers.
		[[nodiscard]] static GraphicsPipelineSpecification MakePrecipitationSpecification(bool velocity, nvrhi::IBindingLayout& forwardViewLayout)
		{
			GraphicsPipelineSpecification specification;
			specification.Layout = MakePrecipitationDescription(velocity);
			specification.SharedBindingLayouts = { nvrhi::BindingLayoutHandle(&forwardViewLayout) };
			specification.Primitive = nvrhi::PrimitiveType::TriangleList;
			specification.RenderState.rasterState.setCullNone();
			specification.RenderState.depthStencilState.setDepthTestEnable(true)
				.setDepthWriteEnable(false)
				.setDepthFunc(nvrhi::ComparisonFunc::GreaterOrEqual)
				.setStencilEnable(false);
			if (!velocity)
			{
				specification.RenderState.blendState.targets[0]
					.enableBlend()
					.setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
					.setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
					.setBlendOp(nvrhi::BlendOp::Add)
					.setSrcBlendAlpha(nvrhi::BlendFactor::One)
					.setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha)
					.setBlendOpAlpha(nvrhi::BlendOp::Add);
			}
			specification.Framebuffer.addColorFormat(velocity ? SceneVelocityFormat : SceneColorFormat).setDepthFormat(SceneDepthFormat);
			return specification;
		}

	}

	struct PrecipitationPass::State
	{
		GraphicsPipeline Color{};
		GraphicsPipeline Velocity{};
		nvrhi::BufferHandle Indices{};
		uint32_t PipelineCount = 0;
	};

	PrecipitationPass::PrecipitationPass(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	PrecipitationPass::~PrecipitationPass() = default;

	Result<Scope<PrecipitationPass>> PrecipitationPass::Create(GraphicsDevice& device, PipelineFactory& pipelines, nvrhi::IBindingLayout& forwardViewLayout)
	{
		Scope<PrecipitationPass> pass = CreateScope<PrecipitationPass>(ConstructionKey());
		State& state = *pass->m_State;
		ENGINE_TRY_ASSIGN(state.Color, pipelines.CreateGraphicsPipeline(Utils::MakePrecipitationSpecification(false, forwardViewLayout)));
		ENGINE_TRY_ASSIGN(state.Velocity, pipelines.CreateGraphicsPipeline(Utils::MakePrecipitationSpecification(true, forwardViewLayout)));
		nvrhi::BufferDesc indexDesc;
		indexDesc.byteSize = sizeof(Utils::PrecipitationQuadIndices);
		indexDesc.isIndexBuffer = true;
		indexDesc.initialState = nvrhi::ResourceStates::IndexBuffer;
		indexDesc.keepInitialState = true;
		indexDesc.debugName = "PrecipitationPass.Indices";
		ENGINE_TRY_ASSIGN(state.Indices, device.CreateBuffer(indexDesc));
		ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle commandList, device.CreateCommandList());
		CommandListRecording recording(device, *commandList);
		commandList->writeBuffer(state.Indices, Utils::PrecipitationQuadIndices.data(), indexDesc.byteSize);
		recording.Execute();
		state.PipelineCount = PipelineCount;
		return pass;
	}

	std::vector<PipelineLayoutDescription> PrecipitationPass::GetLayoutDescriptions()
	{
		return { Utils::MakePrecipitationDescription(false), Utils::MakePrecipitationDescription(true) };
	}

	uint32_t PrecipitationPass::GetPipelineCount() const
	{
		return m_State->PipelineCount;
	}

	void PrecipitationPass::Record(nvrhi::ICommandList& commandList, const PrecipitationPassInputs& inputs, RenderPassCounters& counters) const
	{
		ENGINE_CORE_ASSERT(inputs.ColorFramebuffer != nullptr && inputs.ViewSet != nullptr, "the Precipitation pass needs its framebuffer and the view's forward set");
		const State& state = *m_State;
		// One instanced draw of `count` quads with `pipeline` into `framebuffer`.
		const auto draw = [&commandList, &inputs, &state, &counters](const GraphicsPipeline& pipeline, nvrhi::IFramebuffer& framebuffer, uint32_t count,
							  bool splashes, bool velocity)
		{
			if (count == 0)
				return;
			const nvrhi::FramebufferInfoEx& info = framebuffer.getFramebufferInfo();
			nvrhi::GraphicsState graphics;
			graphics.pipeline = pipeline.Pipeline;
			graphics.framebuffer = &framebuffer;
			graphics.viewport.addViewportAndScissorRect(nvrhi::Viewport(static_cast<float>(info.width), static_cast<float>(info.height)));
			graphics.bindings = { inputs.ViewSet };
			graphics.setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(state.Indices).setFormat(nvrhi::Format::R16_UINT));
			commandList.setGraphicsState(graphics);
			const PrecipitationDrawConstants push{ .Splashes = splashes ? 1U : 0U, .Velocity = velocity ? 1U : 0U };
			commandList.setPushConstants(&push, sizeof(push));
			commandList.drawIndexed(nvrhi::DrawArguments().setVertexCount(static_cast<uint32_t>(Utils::PrecipitationQuadIndices.size())).setInstanceCount(count));
			++counters.DrawCalls;
			counters.Triangles += 2 * count;
		};
		draw(state.Color, *inputs.ColorFramebuffer, inputs.DropCount, false, false);
		draw(state.Color, *inputs.ColorFramebuffer, inputs.SplashCount, true, false);
		if (inputs.VelocityFramebuffer != nullptr)
			draw(state.Velocity, *inputs.VelocityFramebuffer, inputs.DropCount, false, true);
	}

}
