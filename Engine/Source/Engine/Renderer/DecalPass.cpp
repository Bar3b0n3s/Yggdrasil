#include "EnginePCH.h"
#include "Engine/Renderer/DecalPass.h"

#include "Engine/Graphics/CommandListRecording.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Renderer/LightClusterPass.h"
#include "Engine/Renderer/Private/ForwardPipelines.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Shared/MaterialConstants.h"
#include "Shared/ViewConstants.h"

#include <algorithm>
#include <array>
#include <utility>

namespace Engine {

	namespace Utils {

		constexpr const char* DecalsProgram = "Decals";
		// The mesh passes' AnisoWrap anisotropy (SceneRenderer.cpp's MaxSamplerAnisotropy), which the layer fill's sampler shares.
		constexpr float DecalMaterialAnisotropy = 16.0f;

		[[nodiscard]] static nvrhi::BindingLayoutDesc MakeDecalSetLayout(uint32_t set, nvrhi::ShaderType visibility, std::vector<nvrhi::BindingLayoutItem> items)
		{
			nvrhi::BindingLayoutDesc layout;
			layout.visibility = visibility;
			layout.registerSpace = set;
			layout.registerSpaceIsDescriptorSet = true;
			layout.bindings = std::move(items);
			return layout;
		}

		// A 1 x 1 array of one layer and one mip of `format`, which DecalPass::Create clears to 0: a neutral decal layer array.
		[[nodiscard]] static Result<nvrhi::TextureHandle> CreateNeutralDecalLayers(GraphicsDevice& device, nvrhi::Format format)
		{
			nvrhi::TextureDesc desc;
			desc.dimension = nvrhi::TextureDimension::Texture2DArray;
			desc.width = 1;
			desc.height = 1;
			desc.arraySize = 1;
			desc.format = format;
			desc.isRenderTarget = true;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = "DecalPass.NeutralLayers";
			return device.CreateTexture(desc);
		}

	}

	struct DecalPass::State
	{
		GraphicsDevice* Device = nullptr;                // documented back-reference
		nvrhi::IBindingLayout* MaterialLayout = nullptr; // documented back-reference: the pipeline set's MeshBindingLayouts::Material
		ComputePipeline Clusters{};
		GraphicsPipeline Layer{};
		nvrhi::SamplerHandle MaterialSampler{};
		nvrhi::SamplerHandle LayerSampler{}; // s3 of the mesh and terrain sets
		nvrhi::BindingSetHandle LayerSet{};  // the layer fill's set 0: its sampler
		nvrhi::BufferHandle NeutralConstants{};
		nvrhi::BufferHandle NeutralRecords{};
		nvrhi::BufferHandle NeutralMasks{};
		nvrhi::TextureHandle NeutralBaseColor{};
		nvrhi::TextureHandle NeutralSurface{};
		nvrhi::TextureHandle NeutralEmissive{};
	};

	DecalPass::DecalPass(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	DecalPass::~DecalPass() = default;

	Result<Scope<DecalPass>> DecalPass::Create(GraphicsDevice& device, PipelineFactory& pipelines, nvrhi::IBindingLayout& materialLayout)
	{
		Scope<DecalPass> pass = CreateScope<DecalPass>(ConstructionKey());
		State& state = *pass->m_State;
		state.Device = &device;
		state.MaterialLayout = &materialLayout;
		std::vector<PipelineLayoutDescription> descriptions = GetLayoutDescriptions();
		ENGINE_TRY_ASSIGN(state.Clusters, pipelines.CreateComputePipeline({ .Layout = std::move(descriptions[0]) }));

		GraphicsPipelineSpecification layer;
		layer.Layout = std::move(descriptions[1]);
		layer.SharedBindingLayouts = { nullptr, nvrhi::BindingLayoutHandle(&materialLayout) };
		layer.RenderState.rasterState.setCullMode(nvrhi::RasterCullMode::None).setFrontCounterClockwise(true);
		layer.RenderState.depthStencilState.setDepthTestEnable(false).setDepthWriteEnable(false).setStencilEnable(false);
		layer.Framebuffer.addColorFormat(DecalBaseColorFormat).addColorFormat(DecalSurfaceFormat).addColorFormat(DecalEmissiveFormat);
		ENGINE_TRY_ASSIGN(state.Layer, pipelines.CreateGraphicsPipeline(layer));

		// The materials' sampler: the mesh passes' anisotropic, repeating one (their AnisoWrap), so a layer samples its maps as a
		// mesh does.
		ENGINE_TRY_ASSIGN(state.MaterialSampler,
			device.CreateSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Wrap).setMaxAnisotropy(Utils::DecalMaterialAnisotropy)));
		ENGINE_TRY_ASSIGN(state.LayerSampler,
			device.CreateSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setMaxAnisotropy(Utils::DecalMaterialAnisotropy)));
		nvrhi::BindingSetDesc set;
		set.bindings = { nvrhi::BindingSetItem::Sampler(0, state.MaterialSampler) };
		ENGINE_TRY_ASSIGN(state.LayerSet, device.CreateBindingSet(set, *state.Layer.BindingLayouts.front()));

		// The neutral items: Grid.w 0, so no surface function reads the others. Every one is created before the command list
		// opens (the W59.2 review's finding 1), which then only writes and clears them and always ends with Execute.
		ENGINE_TRY_ASSIGN(state.NeutralConstants, device.CreateBuffer(GetConstantsDesc()));
		ENGINE_TRY_ASSIGN(state.NeutralRecords, device.CreateBuffer(GetRecordBufferDesc(1)));
		ENGINE_TRY_ASSIGN(state.NeutralMasks, device.CreateBuffer(GetMaskBufferDesc(1, 1)));
		ENGINE_TRY_ASSIGN(state.NeutralBaseColor, Utils::CreateNeutralDecalLayers(device, DecalBaseColorFormat));
		ENGINE_TRY_ASSIGN(state.NeutralSurface, Utils::CreateNeutralDecalLayers(device, DecalSurfaceFormat));
		ENGINE_TRY_ASSIGN(state.NeutralEmissive, Utils::CreateNeutralDecalLayers(device, DecalEmissiveFormat));
		ENGINE_TRY_ASSIGN(const nvrhi::CommandListHandle commandList, device.CreateCommandList(nvrhi::CommandListParameters().setEnableImmediateExecution(false)));
		CommandListRecording recording(device, *commandList);
		const DecalConstants constants{};
		commandList->writeBuffer(state.NeutralConstants, &constants, sizeof(constants));
		const DecalRecord record{};
		commandList->writeBuffer(state.NeutralRecords, &record, sizeof(record));
		const uint32_t word = 0;
		commandList->writeBuffer(state.NeutralMasks, &word, sizeof(word));
		commandList->clearTextureFloat(state.NeutralBaseColor, nvrhi::AllSubresources, nvrhi::Color(0.0f));
		commandList->clearTextureFloat(state.NeutralSurface, nvrhi::AllSubresources, nvrhi::Color(0.0f));
		commandList->clearTextureFloat(state.NeutralEmissive, nvrhi::AllSubresources, nvrhi::Color(0.0f));
		recording.Execute();
		return pass;
	}

	std::vector<PipelineLayoutDescription> DecalPass::GetLayoutDescriptions()
	{
		const nvrhi::BindingLayoutDesc clusters = Utils::MakeDecalSetLayout(0, nvrhi::ShaderType::Compute, {
																											   nvrhi::BindingLayoutItem::ConstantBuffer(0),
																											   nvrhi::BindingLayoutItem::ConstantBuffer(1),
																											   nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0),
																											   nvrhi::BindingLayoutItem::StructuredBuffer_UAV(0),
																										   });
		const nvrhi::BindingLayoutDesc layer = Utils::MakeDecalSetLayout(0, nvrhi::ShaderType::All, { nvrhi::BindingLayoutItem::Sampler(0) });
		return {
			{
				.Name = "DecalClusters",
				.Program = Utils::DecalsProgram,
				.Entries = { "CSClusters" },
				.BindingLayouts = { clusters },
				.ConstantBuffers = {
					{ .Set = 0, .Register = 0, .ByteSize = sizeof(ViewConstants) },
					{ .Set = 0, .Register = 1, .ByteSize = sizeof(DecalConstants) },
				},
			},
			{
				.Name = "DecalLayer",
				.Program = Utils::DecalsProgram,
				.Entries = { "VSLayer", "PSLayer" },
				.BindingLayouts = { layer, Utils::GetMaterialLayout() },
				.ConstantBuffers = { { .Set = 1, .Register = Utils::MaterialConstantsRegister, .ByteSize = sizeof(MaterialConstants) } },
			},
		};
	}

	nvrhi::BufferDesc DecalPass::GetConstantsDesc()
	{
		nvrhi::BufferDesc desc;
		desc.byteSize = sizeof(DecalConstants);
		desc.isConstantBuffer = true;
		desc.initialState = nvrhi::ResourceStates::ConstantBuffer;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.DecalConstants";
		return desc;
	}

	nvrhi::BufferDesc DecalPass::GetRecordBufferDesc(uint32_t count)
	{
		nvrhi::BufferDesc desc;
		desc.byteSize = static_cast<uint64_t>(std::max(count, 1U)) * sizeof(DecalRecord);
		desc.structStride = sizeof(DecalRecord);
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.DecalRecords";
		return desc;
	}

	nvrhi::BufferDesc DecalPass::GetBoundsBufferDesc(uint32_t count)
	{
		nvrhi::BufferDesc desc;
		desc.byteSize = static_cast<uint64_t>(std::max(count, 1U)) * sizeof(DecalBounds);
		desc.structStride = sizeof(DecalBounds);
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.DecalBounds";
		return desc;
	}

	nvrhi::BufferDesc DecalPass::GetMaskBufferDesc(uint32_t clusterCount, uint32_t wordCount)
	{
		nvrhi::BufferDesc desc;
		desc.byteSize = static_cast<uint64_t>(std::max(clusterCount, 1U)) * std::max(wordCount, 1U) * sizeof(uint32_t);
		desc.structStride = sizeof(uint32_t);
		desc.canHaveUAVs = true;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.DecalClusterMasks";
		return desc;
	}

	Status DecalPass::Record(nvrhi::ICommandList& commandList, RenderRecordingContext& recording, PassBindingCache& bindings,
		const DecalPassInputs& inputs) const
	{
		constexpr uint32_t MaxWords = MaxDecalsPerView / 32;
		const uint32_t clusterCount = GetLightClusterCount(inputs.Grid);
		if (inputs.ViewConstants == nullptr || inputs.DecalConstants == nullptr || inputs.Bounds == nullptr || inputs.Masks == nullptr || clusterCount == 0
			|| inputs.WordCount == 0 || inputs.WordCount > MaxWords || inputs.Masks->getDesc().byteSize < GetMaskBufferDesc(clusterCount, inputs.WordCount).byteSize)
		{
			return MakeError(ErrorCode::InvalidArgument,
				"the Decals pass needs its buffers, 1 to {} mask words per cluster and a mask buffer for the {} clusters of its grid", MaxWords, clusterCount);
		}
		const State& state = *m_State;
		nvrhi::BindingSetDesc desc;
		desc.bindings = {
			nvrhi::BindingSetItem::ConstantBuffer(0, inputs.ViewConstants),
			nvrhi::BindingSetItem::ConstantBuffer(1, inputs.DecalConstants),
			nvrhi::BindingSetItem::StructuredBuffer_SRV(0, inputs.Bounds),
			nvrhi::BindingSetItem::StructuredBuffer_UAV(0, inputs.Masks),
		};
		ENGINE_TRY_ASSIGN(nvrhi::IBindingSet * set, bindings.GetOrCreate(*state.Device, desc, *state.Clusters.BindingLayouts.front()));
		recording.BeginPass("Decals", &commandList);
		nvrhi::ComputeState compute;
		compute.pipeline = state.Clusters.Pipeline;
		compute.bindings = { set };
		commandList.setComputeState(compute);
		// x: every tile's words of one slice (Passes/Decals.slang), y: the slices.
		const uint32_t threads = inputs.Grid.TilesX * inputs.Grid.TilesY * inputs.WordCount;
		commandList.dispatch((threads + ThreadGroupSize - 1) / ThreadGroupSize, inputs.Grid.Slices);
		RenderPassCounters counters;
		counters.Dispatches = 1;
		recording.EndPass(counters);
		return {};
	}

	Result<DecalLayerFillObjects> DecalPass::PrepareLayerFill(const GpuMaterial& material, const DecalLayerArrays& arrays,
		uint32_t layer) const
	{
		if (layer >= arrays.Capacity || arrays.BaseColor == nullptr || arrays.Surface == nullptr || arrays.Emissive == nullptr || material.Constants == nullptr)
		{
			return MakeError(ErrorCode::InvalidArgument, "a decal layer fill needs a layer below the arrays' capacity of {} (got {}) and a material with constants",
				arrays.Capacity, layer);
		}
		const State& state = *m_State;
		GraphicsDevice& device = *state.Device;
		nvrhi::BindingSetDesc materialDesc;
		materialDesc.bindings = {
			nvrhi::BindingSetItem::ConstantBuffer(Utils::MaterialConstantsRegister, material.Constants),
			nvrhi::BindingSetItem::Texture_SRV(0, material.BaseColorMap),
			nvrhi::BindingSetItem::Texture_SRV(1, material.MetallicRoughnessMap),
			nvrhi::BindingSetItem::Texture_SRV(2, material.NormalMap),
			nvrhi::BindingSetItem::Texture_SRV(3, material.OcclusionMap),
			nvrhi::BindingSetItem::Texture_SRV(4, material.EmissiveMap),
		};
		DecalLayerFillObjects fill;
		ENGINE_TRY_ASSIGN(fill.MaterialSet, device.CreateBindingSet(materialDesc, *state.MaterialLayout));
		for (uint32_t mip = 0; mip < DecalLayerMipCount; ++mip)
		{
			nvrhi::FramebufferDesc framebufferDesc;
			framebufferDesc.addColorAttachment(nvrhi::FramebufferAttachment().setTexture(arrays.BaseColor).setArraySlice(layer).setMipLevel(mip))
				.addColorAttachment(nvrhi::FramebufferAttachment().setTexture(arrays.Surface).setArraySlice(layer).setMipLevel(mip))
				.addColorAttachment(nvrhi::FramebufferAttachment().setTexture(arrays.Emissive).setArraySlice(layer).setMipLevel(mip));
			ENGINE_TRY_ASSIGN(fill.Framebuffers[mip], device.CreateFramebuffer(framebufferDesc));
		}
		return fill;
	}

	void DecalPass::RecordLayerFill(nvrhi::ICommandList& commandList, const DecalLayerFillObjects& fill) const
	{
		const State& state = *m_State;
		for (uint32_t mip = 0; mip < DecalLayerMipCount; ++mip)
		{
			const float size = static_cast<float>(std::max(DecalLayerSize >> mip, 1U));
			nvrhi::GraphicsState graphics;
			graphics.pipeline = state.Layer.Pipeline;
			graphics.framebuffer = fill.Framebuffers[mip];
			graphics.viewport.addViewportAndScissorRect(nvrhi::Viewport(size, size));
			graphics.bindings = { state.LayerSet, fill.MaterialSet };
			commandList.setGraphicsState(graphics);
			commandList.draw(nvrhi::DrawArguments().setVertexCount(3));
		}
	}

	DecalNeutralItems DecalPass::GetNeutralItems() const
	{
		const State& state = *m_State;
		return { .Constants = state.NeutralConstants,
			.Records = state.NeutralRecords,
			.Masks = state.NeutralMasks,
			.BaseColor = state.NeutralBaseColor,
			.Surface = state.NeutralSurface,
			.Emissive = state.NeutralEmissive,
			.Sampler = state.LayerSampler };
	}

}
