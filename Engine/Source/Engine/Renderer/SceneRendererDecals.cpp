#include "EnginePCH.h"
#include "Engine/Renderer/Private/SceneRendererState.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Core/Log.h"
#include "Engine/Graphics/GpuOutOfMemory.h"
#include "Engine/Renderer/DecalPass.h"
#include "Engine/Renderer/DecalPrepare.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Shared/MaterialConstants.h"

#include <algorithm>
#include <bit>
#include <format>
#include <optional>
#include <utility>
#include <vector>

// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decisions 3E and 3F): a view's clustered decals in the scene renderer.
// The Prepare stage (PrepareDecals) selects the view's decals (Renderer/DecalPrepare.h), takes each kept material's layer of
// the cache's decal texture arrays (GpuResourceCache::GetDecalLayer, filled by the Decals pass), makes the records, bounds
// and constants and ensures the view's buffers; the DepthNormal stage's Decals row (RecordDecals) writes them and records the
// cluster masks; and every mesh and terrain set 0 of the view binds them (GetDecalBindings), or the pipeline set's neutral
// items without a kept decal, in a mirror view and for the water. A texture view's child renderer does all of it with its
// own camera, cap and history; probe captures render a snapshot without decals.

namespace Engine {

	void Detail::AppendDecalBindings(nvrhi::BindingSetDesc& desc, const SceneRendererDecalBindings& decals)
	{
		desc.bindings.push_back(nvrhi::BindingSetItem::ConstantBuffer(Utils::DecalConstantsRegister, decals.Constants));
		desc.bindings.push_back(nvrhi::BindingSetItem::StructuredBuffer_SRV(Utils::DecalsRegister, decals.Records));
		desc.bindings.push_back(nvrhi::BindingSetItem::StructuredBuffer_SRV(Utils::DecalClusterMasksRegister, decals.Masks));
		desc.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(Utils::DecalBaseColorRegister, decals.BaseColor));
		desc.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(Utils::DecalSurfaceRegister, decals.Surface));
		desc.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(Utils::DecalEmissiveRegister, decals.Emissive));
		desc.bindings.push_back(nvrhi::BindingSetItem::Sampler(Utils::DecalSamplerRegister, decals.Sampler));
	}

	Detail::SceneRendererDecalBindings SceneRenderer::State::GetDecalBindings(bool neutral) const
	{
		const DecalNeutralItems items = Pipelines->Decals->GetNeutralItems();
		if (neutral || !Decals.Drawn)
		{
			return { .Constants = items.Constants,
				.Records = items.Records,
				.Masks = items.Masks,
				.BaseColor = items.BaseColor,
				.Surface = items.Surface,
				.Emissive = items.Emissive,
				.Sampler = items.Sampler };
		}
		return { .Constants = Decals.ConstantsBuffer,
			.Records = Decals.RecordBuffer,
			.Masks = Decals.MaskBuffer,
			.BaseColor = Decals.BaseColorLayers,
			.Surface = Decals.SurfaceLayers,
			.Emissive = Decals.EmissiveLayers,
			.Sampler = items.Sampler };
	}

	Status SceneRenderer::State::PrepareDecals(Detail::SceneRendererFrame& frame, const CameraData& camera, bool hasCamera)
	{
		Detail::SceneRendererDecals& decals = Decals;
		decals.Kept = 0;
		decals.Dropped = 0;
		decals.Materials = 0;
		decals.Constants = {};
		decals.Records.clear();
		decals.Bounds.clear();
		decals.BaseColorLayers = nullptr;
		decals.SurfaceLayers = nullptr;
		decals.EmissiveLayers = nullptr;
		decals.Drawn = false;
		const RenderSnapshot& snapshot = *frame.Snapshot;
		if (!hasCamera || snapshot.Decals.empty() || Pipelines->Decals == nullptr)
		{
			decals.History.clear();
			return {};
		}
		const DecalSelection selection = SelectDecals(snapshot.Decals, camera, MaxDecalsPerView, decals.History);
		decals.History = selection.KeptKeys;
		decals.Dropped = selection.Dropped + selection.MaterialDropped;
		if (selection.Kept.empty())
			return {};

		// A failure of a layer or a buffer drops every kept decal of the view for the render: the view's dropped decals are
		// the selection's and every kept one, each counted once (the W59.2 review's finding 5).
		const auto dropView = [this, &decals, &selection](Status failure) -> Status
		{
			decals.Dropped = selection.Dropped + selection.MaterialDropped + static_cast<uint32_t>(selection.Kept.size());
			decals.Kept = 0;
			decals.Materials = 0;
			decals.Constants = {};
			decals.Records.clear();
			decals.Bounds.clear();
			if (!DecalFailureLogged)
			{
				DecalFailureLogged = true;
				ENGINE_CORE_WARN("{} decal(s) of the view are not drawn this render: {} (logged once per renderer)", selection.Kept.size(), failure.error().ToString());
			}
			return failure;
		};

		// Each kept material's layer, and the factors its records take.
		const DecalPass& pass = *Pipelines->Decals;
		const DecalLayerFill fill =
			[&pass](const GpuMaterial& material, const DecalLayerArrays& arrays, uint32_t layer) -> Result<DecalLayerFillRecorder>
		{
			ENGINE_TRY_ASSIGN(DecalLayerFillObjects objects, pass.PrepareLayerFill(material, arrays, layer));
			return DecalLayerFillRecorder([&pass, objects](nvrhi::ICommandList& commandList)
			{
				pass.RecordLayerFill(commandList, objects);
			});
		};
		std::vector<std::optional<uint32_t>> layers(selection.Materials.size());
		std::vector<DecalMaterialFactors> factors(selection.Materials.size());
		for (size_t slot = 0; slot < selection.Materials.size(); ++slot)
		{
			const AssetHandle handle = selection.Materials[slot];
			Result<uint32_t> layer = Cache->GetDecalLayer(handle, fill);
			if (!layer && layer.error().GetCode() == ErrorCode::Unsupported)
			{
				if (!DecalLayerLimitLogged)
				{
					DecalLayerLimitLogged = true;
					ENGINE_CORE_WARN("the decals of material {} are not drawn: {} (logged once per renderer)", handle, layer.error().ToString());
				}
				continue;
			}
			if (!layer)
				return dropView(std::unexpected(std::move(layer).error()));
			layers[slot] = *layer;
			++decals.Materials;
			// The W59.2 review's finding 2: a material without a normal map of its own (ADR 0067 item 7) blends no normal.
			const AssetHandle mirrored = handle.IsValid() ? handle : BuiltinAssetHandles::DefaultMaterial;
			const bool hasNormalMap = (Cache->GetMaterial(mirrored).Flags & MaterialFlagNormalMap) != 0;
			const AssetRef<MaterialData> material = Assets->GetOrPlaceholder<MaterialData>(handle.IsValid() ? handle : BuiltinAssetHandles::DefaultMaterial);
			factors[slot] = { .EmissiveFactor = material->Emissive * material->EmissiveStrength,
				.NormalScale = material->NormalScale,
				.AlphaCutoff = material->AlphaMode == Engine::AlphaMode::Mask ? material->AlphaCutoff : 0.0f,
				.HasNormalMap = hasNormalMap };
		}

		// The records and bounds in blend order, without the decals of a material that took no layer.
		for (size_t index = 0; index < selection.Kept.size(); ++index)
		{
			const std::optional<uint32_t>& layer = layers[selection.MaterialSlots[index]];
			if (!layer.has_value())
			{
				++decals.Dropped;
				continue;
			}
			const DecalItem& decal = snapshot.Decals[selection.Kept[index]];
			decals.Records.push_back(MakeDecalRecord(decal, *layer, factors[selection.MaterialSlots[index]]));
			decals.Bounds.push_back(MakeDecalBounds(decal, camera.View));
		}
		decals.Kept = static_cast<uint32_t>(decals.Records.size());
		if (decals.Kept == 0)
		{
			decals.Materials = 0;
			return {};
		}
		decals.Grid = ComputeLightClusterGrid(camera, Targets.Width, Targets.Height, MaxDecalsPerView);
		decals.Constants = MakeDecalConstants(decals.Grid, decals.Kept, Cache->GetDecalLayers().Capacity);

		// The view's buffers, grown aside to this render's needs (the records to a power of two) and kept only once all exist.
		const uint32_t capacity = std::bit_ceil(decals.Kept);
		const uint32_t clusters = GetLightClusterCount(decals.Grid);
		const uint32_t words = decals.Constants.Grid.w;
		const Status ensured = RetryAfterTrim(*Device, std::format("the view's {} decals", decals.Kept), [this, &decals, capacity, clusters, words]() -> Status
		{
			nvrhi::BufferHandle constants = decals.ConstantsBuffer;
			nvrhi::BufferHandle records = decals.RecordBuffer;
			nvrhi::BufferHandle bounds = decals.BoundsBuffer;
			nvrhi::BufferHandle masks = decals.MaskBuffer;
			if (constants == nullptr)
			{
				ENGINE_TRY_ASSIGN(constants, Device->CreateBuffer(DecalPass::GetConstantsDesc()));
			}
			if (records == nullptr || records->getDesc().byteSize < DecalPass::GetRecordBufferDesc(capacity).byteSize)
			{
				ENGINE_TRY_ASSIGN(records, Device->CreateBuffer(DecalPass::GetRecordBufferDesc(capacity)));
			}
			if (bounds == nullptr || bounds->getDesc().byteSize < DecalPass::GetBoundsBufferDesc(capacity).byteSize)
			{
				ENGINE_TRY_ASSIGN(bounds, Device->CreateBuffer(DecalPass::GetBoundsBufferDesc(capacity)));
			}
			const nvrhi::BufferDesc maskDesc = DecalPass::GetMaskBufferDesc(clusters, std::bit_ceil(words));
			if (masks == nullptr || masks->getDesc().byteSize < DecalPass::GetMaskBufferDesc(clusters, words).byteSize)
			{
				ENGINE_TRY_ASSIGN(masks, Device->CreateBuffer(maskDesc));
			}
			decals.ConstantsBuffer = std::move(constants);
			decals.RecordBuffer = std::move(records);
			decals.BoundsBuffer = std::move(bounds);
			decals.MaskBuffer = std::move(masks);
			return {};
		});
		if (!ensured)
			return dropView(ensured);
		// The arrays read after the buffers' RetryAfterTrim, whose trim may release what GetDecalLayers gave before it (the
		// W59.2 review's finding 6).
		const DecalLayerArrays arrays = Cache->GetDecalLayers();
		decals.BaseColorLayers = arrays.BaseColor;
		decals.SurfaceLayers = arrays.Surface;
		decals.EmissiveLayers = arrays.Emissive;
		decals.Drawn = true;
		return {};
	}

	void SceneRenderer::State::RecordDecals(Detail::SceneRendererFrame& frame)
	{
		Detail::SceneRendererDecals& decals = Decals;
		if (!decals.Drawn)
			return;
		nvrhi::ICommandList& commandList = *frame.CommandList;
		commandList.writeBuffer(decals.ConstantsBuffer, &decals.Constants, sizeof(DecalConstants));
		commandList.writeBuffer(decals.RecordBuffer, decals.Records.data(), decals.Records.size() * sizeof(DecalRecord));
		commandList.writeBuffer(decals.BoundsBuffer, decals.Bounds.data(), decals.Bounds.size() * sizeof(DecalBounds));
		const Status recorded = Pipelines->Decals->Record(commandList, *frame.Recording, DecalBindings,
			{ .Grid = decals.Grid,
				.WordCount = decals.Constants.Grid.w,
				.ViewConstants = ViewConstantsBuffer,
				.DecalConstants = decals.ConstantsBuffer,
				.Bounds = decals.BoundsBuffer,
				.Masks = decals.MaskBuffer });
		if (!recorded)
		{
			// The view draws none of its decals: RenderStats counts them dropped.
			decals.Drawn = false;
			decals.Dropped += decals.Kept;
			decals.Kept = 0;
			decals.Materials = 0;
			frame.KeepFirstError(recorded);
		}
	}

}
