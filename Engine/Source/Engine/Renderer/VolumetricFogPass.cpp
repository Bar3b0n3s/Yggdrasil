#include "EnginePCH.h"
#include "Engine/Renderer/VolumetricFogPass.h"

#include "Engine/Graphics/GraphicsDevice.h"
#include "Shared/FogConstants.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/ShadowConstants.h"
#include "Shared/ViewConstants.h"
#include "Shared/VolumetricFogConstants.h"

#include <algorithm>
#include <utility>

namespace Engine {

	struct VolumetricFogPass::State
	{
		GraphicsDevice* Device = nullptr; // documented back-reference
		ComputePipeline Pipeline{};
	};

	VolumetricFogPass::VolumetricFogPass(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	VolumetricFogPass::~VolumetricFogPass() = default;

	Result<Scope<VolumetricFogPass>> VolumetricFogPass::Create(GraphicsDevice& device, PipelineFactory& pipelines)
	{
		Scope<VolumetricFogPass> pass = CreateScope<VolumetricFogPass>(ConstructionKey());
		pass->m_State->Device = &device;
		std::vector<PipelineLayoutDescription> descriptions = GetLayoutDescriptions();
		ENGINE_TRY_ASSIGN(pass->m_State->Pipeline, pipelines.CreateComputePipeline({ .Layout = std::move(descriptions.front()) }));
		return pass;
	}

	std::vector<PipelineLayoutDescription> VolumetricFogPass::GetLayoutDescriptions()
	{
		nvrhi::BindingLayoutDesc layout;
		layout.visibility = nvrhi::ShaderType::Compute;
		layout.registerSpace = 0;
		layout.registerSpaceIsDescriptorSet = true;
		layout.bindings = {
			nvrhi::BindingLayoutItem::ConstantBuffer(0),
			nvrhi::BindingLayoutItem::ConstantBuffer(1),
			nvrhi::BindingLayoutItem::ConstantBuffer(3),
			nvrhi::BindingLayoutItem::ConstantBuffer(5),
			nvrhi::BindingLayoutItem::ConstantBuffer(11),
			nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0),
			nvrhi::BindingLayoutItem::Texture_SRV(1),
			nvrhi::BindingLayoutItem::Texture_SRV(2),
			nvrhi::BindingLayoutItem::Texture_SRV(3),
			nvrhi::BindingLayoutItem::StructuredBuffer_SRV(11),
			nvrhi::BindingLayoutItem::Texture_SRV(12),
			nvrhi::BindingLayoutItem::Texture_SRV(15),
			nvrhi::BindingLayoutItem::Sampler(1),
			nvrhi::BindingLayoutItem::Texture_UAV(0),
			nvrhi::BindingLayoutItem::Texture_UAV(1),
		};
		return { {
			.Name = "VolumetricFog",
			.Program = "VolumetricFog",
			.Entries = { "CSMain" },
			.BindingLayouts = { layout },
			.StorageImages = { { .Set = 0, .Register = 0, .Format = VolumetricFogPass::VolumeFormat },
				{ .Set = 0, .Register = 1, .Format = VolumetricFogPass::HistoryFormat } },
			.ConstantBuffers = {
				{ .Set = 0, .Register = 0, .ByteSize = sizeof(ViewConstants) },
				{ .Set = 0, .Register = 1, .ByteSize = sizeof(ShadowConstants) },
				{ .Set = 0, .Register = 3, .ByteSize = sizeof(LightClusterConstants) },
				{ .Set = 0, .Register = 5, .ByteSize = sizeof(FogConstants) },
				{ .Set = 0, .Register = 11, .ByteSize = sizeof(VolumetricFogConstants) },
			},
		} };
	}

	nvrhi::BufferDesc VolumetricFogPass::GetConstantsDesc()
	{
		nvrhi::BufferDesc desc;
		desc.byteSize = sizeof(VolumetricFogConstants);
		desc.isConstantBuffer = true;
		desc.initialState = nvrhi::ResourceStates::ConstantBuffer;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.VolumetricFogConstants";
		return desc;
	}

	nvrhi::TextureDesc VolumetricFogPass::GetVolumeDesc(const VolumetricFogGrid& grid)
	{
		nvrhi::TextureDesc desc;
		desc.width = std::max(grid.Columns, 1U);
		desc.height = std::max(grid.Rows, 1U);
		desc.depth = std::max(grid.Slices, 1U);
		desc.dimension = nvrhi::TextureDimension::Texture3D;
		desc.format = VolumeFormat;
		desc.isUAV = true;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.VolumetricFog";
		return desc;
	}

	nvrhi::TextureDesc VolumetricFogPass::GetHistoryDesc(const VolumetricFogGrid& grid)
	{
		nvrhi::TextureDesc desc = GetVolumeDesc(grid);
		desc.format = HistoryFormat;
		desc.debugName = "SceneRenderer.VolumetricFogHistory";
		return desc;
	}

	Status VolumetricFogPass::Record(nvrhi::ICommandList& commandList, RenderRecordingContext& recording, PassBindingCache& bindings,
		const VolumetricFogPassInputs& inputs)
	{
		const VolumetricFogGrid& grid = inputs.Grid;
		const auto covers = [&grid](const nvrhi::ITexture* texture)
		{
			return texture != nullptr && texture->getDesc().width >= grid.Columns && texture->getDesc().height >= grid.Rows && texture->getDesc().depth >= grid.Slices;
		};
		if (inputs.ViewConstants == nullptr || inputs.ShadowConstants == nullptr || inputs.ClusterConstants == nullptr || inputs.FogConstants == nullptr
			|| inputs.VolumeConstants == nullptr || inputs.Lights == nullptr || inputs.ShadowCascades == nullptr || inputs.ShadowAtlas == nullptr
			|| inputs.ClusterMasks == nullptr || inputs.PointShadows == nullptr || inputs.PointShadowsHalf == nullptr || inputs.ShadowCompare == nullptr || grid.IsEmpty()
			|| !covers(inputs.Volume) || !covers(inputs.HistoryIn) || !covers(inputs.HistoryOut) || inputs.HistoryIn == inputs.HistoryOut)
		{
			return MakeError(ErrorCode::InvalidArgument,
				"the VolumetricFog pass needs its buffers and textures, a grid of at least one froxel, and a volume and two distinct histories of its grid's size");
		}
		const State& state = *m_State;
		nvrhi::BindingSetDesc desc;
		desc.bindings = {
			nvrhi::BindingSetItem::ConstantBuffer(0, inputs.ViewConstants),
			nvrhi::BindingSetItem::ConstantBuffer(1, inputs.ShadowConstants),
			nvrhi::BindingSetItem::ConstantBuffer(3, inputs.ClusterConstants),
			nvrhi::BindingSetItem::ConstantBuffer(5, inputs.FogConstants),
			nvrhi::BindingSetItem::ConstantBuffer(11, inputs.VolumeConstants),
			nvrhi::BindingSetItem::StructuredBuffer_SRV(0, inputs.Lights),
			nvrhi::BindingSetItem::Texture_SRV(1, inputs.ShadowCascades),
			nvrhi::BindingSetItem::Texture_SRV(2, inputs.ShadowAtlas),
			nvrhi::BindingSetItem::Texture_SRV(3, inputs.HistoryIn),
			nvrhi::BindingSetItem::StructuredBuffer_SRV(11, inputs.ClusterMasks),
			nvrhi::BindingSetItem::Texture_SRV(12, inputs.PointShadows),
			nvrhi::BindingSetItem::Texture_SRV(15, inputs.PointShadowsHalf),
			nvrhi::BindingSetItem::Sampler(1, inputs.ShadowCompare),
			nvrhi::BindingSetItem::Texture_UAV(0, inputs.Volume),
			nvrhi::BindingSetItem::Texture_UAV(1, inputs.HistoryOut),
		};
		ENGINE_TRY_ASSIGN(nvrhi::IBindingSet * set, bindings.GetOrCreate(*state.Device, desc, *state.Pipeline.BindingLayouts.front()));
		// M66 (the W66.2 review's finding 2): the next render's set too, the histories exchanged, so the cache keeps both
		// ping-pong sets (each render uses both, and ReleaseUnused drops neither) and no render creates one again.
		nvrhi::BindingSetDesc next = desc;
		for (nvrhi::BindingSetItem& item : next.bindings)
		{
			if (item.type == nvrhi::ResourceType::Texture_SRV && item.slot == 3)
				item.resourceHandle = inputs.HistoryOut;
			else if (item.type == nvrhi::ResourceType::Texture_UAV && item.slot == 1)
				item.resourceHandle = inputs.HistoryIn;
		}
		ENGINE_TRY(bindings.GetOrCreate(*state.Device, next, *state.Pipeline.BindingLayouts.front()));
		recording.BeginPass("VolumetricFog", &commandList);
		RenderPassCounters counters;
		commandList.writeBuffer(inputs.VolumeConstants, &inputs.Constants, sizeof(inputs.Constants));
		nvrhi::ComputeState compute;
		compute.pipeline = state.Pipeline.Pipeline;
		compute.bindings = { set };
		commandList.setComputeState(compute);
		// M66: one group a tile of VolumetricFogTileSize squared columns (its apron's threads only read).
		commandList.dispatch((grid.Columns + VolumetricFogTileSize - 1) / VolumetricFogTileSize, (grid.Rows + VolumetricFogTileSize - 1) / VolumetricFogTileSize);
		++counters.Dispatches;
		recording.EndPass(counters);
		return {};
	}

}
