#include "EnginePCH.h"
#include "Engine/Renderer/DepthOfFieldPass.h"

#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Renderer/SceneTargetFormats.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

// The DepthOfField program (Passes/DepthOfField.slang) runs DepthOfFieldPass.h's three steps; its settings are push
// constants (DepthOfFieldConstants), so one pipeline per entry serves every view, each with its own binding layout.

namespace Engine {

	namespace Utils {

		constexpr std::string_view DepthOfFieldProgram = "DepthOfField";
		// The entries' [numthreads(8, 8, 1)].
		constexpr uint32_t DepthOfFieldGroupSize = 8;
		// Set 0 of Passes/DepthOfField.slang: the push constants (slot 0), t0 the source, t1 SceneDepth, t2 the far field, t3
		// the near field, s0 LinearClamp, u0 the output and u1 the gather's near field.
		constexpr uint32_t DepthOfFieldPushConstantsSlot = 0;
		constexpr uint32_t DepthOfFieldSourceSlot = 0;
		constexpr uint32_t DepthOfFieldDepthSlot = 1;
		constexpr uint32_t DepthOfFieldFarSlot = 2;
		constexpr uint32_t DepthOfFieldNearSlot = 3;
		constexpr uint32_t DepthOfFieldOutputSlot = 0;
		constexpr uint32_t DepthOfFieldNearOutputSlot = 1;
		// The half-resolution images' format: the prefiltered colour with its signed radius, and the two fields.
		constexpr nvrhi::Format DepthOfFieldHalfFormat = nvrhi::Format::RGBA16_FLOAT;

		enum class DepthOfFieldStep : uint8_t
		{
			Prefilter,
			Gather,
			Composite
		};

		static nvrhi::BindingLayoutDesc MakeDepthOfFieldLayout(std::vector<nvrhi::BindingLayoutItem> items)
		{
			nvrhi::BindingLayoutDesc layout;
			layout.visibility = nvrhi::ShaderType::Compute;
			layout.registerSpace = 0;
			layout.registerSpaceIsDescriptorSet = true;
			layout.bindings = std::move(items);
			return layout;
		}

		static std::vector<PipelineLayoutDescription> MakeDepthOfFieldDescriptions()
		{
			const nvrhi::BindingLayoutItem constants = nvrhi::BindingLayoutItem::PushConstants(DepthOfFieldPushConstantsSlot, sizeof(DepthOfFieldConstants));
			std::vector<PipelineLayoutDescription> descriptions;
			descriptions.push_back({
				.Name = "DepthOfFieldPrefilter",
				.Program = std::string(DepthOfFieldProgram),
				.Entries = { "CSPrefilter" },
				.BindingLayouts = { MakeDepthOfFieldLayout({
					constants,
					nvrhi::BindingLayoutItem::Texture_SRV(DepthOfFieldSourceSlot),
					nvrhi::BindingLayoutItem::Texture_SRV(DepthOfFieldDepthSlot),
					nvrhi::BindingLayoutItem::Texture_UAV(DepthOfFieldOutputSlot),
				}) },
				.StorageImages = { { .Set = 0, .Register = DepthOfFieldOutputSlot, .Format = DepthOfFieldHalfFormat } },
			});
			descriptions.push_back({
				.Name = "DepthOfFieldGather",
				.Program = std::string(DepthOfFieldProgram),
				.Entries = { "CSGather" },
				.BindingLayouts = { MakeDepthOfFieldLayout({
					constants,
					nvrhi::BindingLayoutItem::Texture_SRV(DepthOfFieldSourceSlot),
					nvrhi::BindingLayoutItem::Texture_UAV(DepthOfFieldOutputSlot),
					nvrhi::BindingLayoutItem::Texture_UAV(DepthOfFieldNearOutputSlot),
				}) },
				.StorageImages = { { .Set = 0, .Register = DepthOfFieldOutputSlot, .Format = DepthOfFieldHalfFormat },
					{ .Set = 0, .Register = DepthOfFieldNearOutputSlot, .Format = DepthOfFieldHalfFormat } },
			});
			descriptions.push_back({
				.Name = "DepthOfFieldComposite",
				.Program = std::string(DepthOfFieldProgram),
				.Entries = { "CSComposite" },
				.BindingLayouts = { MakeDepthOfFieldLayout({
					constants,
					nvrhi::BindingLayoutItem::Texture_SRV(DepthOfFieldSourceSlot),
					nvrhi::BindingLayoutItem::Texture_SRV(DepthOfFieldDepthSlot),
					nvrhi::BindingLayoutItem::Texture_SRV(DepthOfFieldFarSlot),
					nvrhi::BindingLayoutItem::Texture_SRV(DepthOfFieldNearSlot),
					nvrhi::BindingLayoutItem::Sampler(0),
					nvrhi::BindingLayoutItem::Texture_UAV(DepthOfFieldOutputSlot),
				}) },
				.StorageImages = { { .Set = 0, .Register = DepthOfFieldOutputSlot, .Format = SceneColorFormat } },
			});
			return descriptions;
		}

		static bool HasSize(const nvrhi::ITexture* texture, uint32_t width, uint32_t height)
		{
			return texture->getDesc().width == width && texture->getDesc().height == height;
		}

		// `value` bounded to [min, max], `fallback` when it is not finite.
		static float BoundedOr(float value, float min, float max, float fallback)
		{
			return std::isfinite(value) ? std::clamp(value, min, max) : fallback;
		}

		static uint32_t GetGroupCount(uint32_t extent)
		{
			return (extent + DepthOfFieldGroupSize - 1) / DepthOfFieldGroupSize;
		}

	}

	DepthOfFieldConstants MakeDepthOfFieldConstants(const RenderLens& lens, float verticalFov, float nearClip, uint32_t width, uint32_t height)
	{
		const RenderLens defaults;
		const uint32_t imageWidth = std::max(width, 1U);
		const uint32_t imageHeight = std::max(height, 1U);
		DepthOfFieldConstants constants;
		constants.ImageSize = UInt2(imageWidth, imageHeight);
		constants.InverseImageSize = 1.0f / glm::vec2(static_cast<float>(imageWidth), static_cast<float>(imageHeight));
		constants.HalfSize = UInt2((imageWidth + 1) / 2, (imageHeight + 1) / 2);
		constants.InverseHalfSize = 1.0f / glm::vec2(static_cast<float>(constants.HalfSize.x), static_cast<float>(constants.HalfSize.y));
		constants.Near = std::isfinite(nearClip) && nearClip > 0.0f ? nearClip : 0.1f;

		const float fov = Utils::BoundedOr(verticalFov, 1.0f, 179.0f, 60.0f) * std::numbers::pi_v<float> / 180.0f;
		const float focalLength = DepthOfFieldSensorHeight * 0.5f / std::tan(fov * 0.5f); // millimetres
		const float focus = std::max(Utils::BoundedOr(lens.FocusDistance, 0.1f, 10000.0f, defaults.FocusDistance) * 1000.0f, 2.0f * focalLength);
		const float fStop = Utils::BoundedOr(lens.FStop, 0.7f, 32.0f, defaults.FStop);
		const float imageHeightPixels = static_cast<float>(imageHeight);
		constants.FocusDistance = focus / 1000.0f;
		constants.CocScale = focalLength * focalLength * imageHeightPixels / (DepthOfFieldSensorHeight * fStop * (focus - focalLength));
		constants.MaxRadius = Utils::BoundedOr(lens.MaxBlur, 1.0f, 64.0f, defaults.MaxBlur) * imageHeightPixels / DepthOfFieldReferenceHeight;
		const auto quality = static_cast<size_t>(std::to_underlying(lens.Quality));
		constants.TapCount = quality < DepthOfFieldTapCounts.size() ? DepthOfFieldTapCounts[quality]
																	: DepthOfFieldTapCounts[std::to_underlying(RenderLensQuality::Medium)];
		return constants;
	}

	struct DepthOfFieldPass::State
	{
		GraphicsDevice* Device = nullptr; // documented back-reference
		// Indexed by Utils::DepthOfFieldStep.
		std::vector<ComputePipeline> Pipelines{};
		nvrhi::SamplerHandle LinearClamp{};
	};

	DepthOfFieldPass::DepthOfFieldPass(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	DepthOfFieldPass::~DepthOfFieldPass() = default;

	Result<Scope<DepthOfFieldPass>> DepthOfFieldPass::Create(GraphicsDevice& device, PipelineFactory& pipelines)
	{
		Scope<DepthOfFieldPass> pass = CreateScope<DepthOfFieldPass>(ConstructionKey());
		State& state = *pass->m_State;
		state.Device = &device;
		for (PipelineLayoutDescription& description : Utils::MakeDepthOfFieldDescriptions())
		{
			ENGINE_TRY_ASSIGN(ComputePipeline pipeline, pipelines.CreateComputePipeline({ .Layout = std::move(description) }));
			state.Pipelines.push_back(std::move(pipeline));
		}
		ENGINE_TRY_ASSIGN(state.LinearClamp,
			device.CreateSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp)));
		return pass;
	}

	std::vector<PipelineLayoutDescription> DepthOfFieldPass::GetLayoutDescriptions()
	{
		return Utils::MakeDepthOfFieldDescriptions();
	}

	nvrhi::TextureDesc DepthOfFieldPass::GetHalfDesc(uint32_t width, uint32_t height)
	{
		nvrhi::TextureDesc desc;
		desc.width = (std::max(width, 1U) + 1) / 2;
		desc.height = (std::max(height, 1U) + 1) / 2;
		desc.format = Utils::DepthOfFieldHalfFormat;
		desc.dimension = nvrhi::TextureDimension::Texture2D;
		desc.isShaderResource = true;
		desc.isUAV = true;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.DepthOfFieldHalf";
		return desc;
	}

	nvrhi::TextureDesc DepthOfFieldPass::GetColorDesc(uint32_t width, uint32_t height)
	{
		nvrhi::TextureDesc desc;
		desc.width = width;
		desc.height = height;
		desc.format = SceneColorFormat;
		desc.dimension = nvrhi::TextureDimension::Texture2D;
		desc.isShaderResource = true;
		desc.isUAV = true;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.DepthOfFieldColor";
		return desc;
	}

	uint32_t DepthOfFieldPass::GetPipelineCount() const
	{
		return static_cast<uint32_t>(m_State->Pipelines.size());
	}

	Status DepthOfFieldPass::Record(nvrhi::ICommandList& commandList, PassBindingCache& bindings, const DepthOfFieldPassInputs& inputs,
		RenderPassCounters& counters)
	{
		const auto [prefiltered, farField, nearField] = inputs.Half;
		if (inputs.SceneColor == nullptr || inputs.SceneDepth == nullptr || prefiltered == nullptr || farField == nullptr || nearField == nullptr
			|| inputs.Color == nullptr || prefiltered == farField || prefiltered == nearField || farField == nearField)
			return MakeError(ErrorCode::InvalidArgument, "the DepthOfField pass needs SceneColor, SceneDepth, three distinct half-resolution images and a composite");
		const nvrhi::TextureDesc& image = inputs.SceneColor->getDesc();
		const nvrhi::TextureDesc half = GetHalfDesc(image.width, image.height);
		if (!Utils::HasSize(inputs.SceneDepth, image.width, image.height) || !Utils::HasSize(inputs.Color, image.width, image.height)
			|| !Utils::HasSize(prefiltered, half.width, half.height) || !Utils::HasSize(farField, half.width, half.height)
			|| !Utils::HasSize(nearField, half.width, half.height) || inputs.Constants.ImageSize != UInt2(image.width, image.height))
		{
			return MakeError(ErrorCode::InvalidArgument,
				"the DepthOfField pass's depth, composite and constants must have SceneColor's size {}x{}, and its half images {}x{}", image.width,
				image.height, half.width, half.height);
		}
		State& state = *m_State;
		const auto pushConstants = nvrhi::BindingSetItem::PushConstants(Utils::DepthOfFieldPushConstantsSlot, sizeof(DepthOfFieldConstants));
		nvrhi::BindingSetDesc prefilterDesc;
		prefilterDesc.bindings = {
			pushConstants,
			nvrhi::BindingSetItem::Texture_SRV(Utils::DepthOfFieldSourceSlot, inputs.SceneColor),
			nvrhi::BindingSetItem::Texture_SRV(Utils::DepthOfFieldDepthSlot, inputs.SceneDepth),
			nvrhi::BindingSetItem::Texture_UAV(Utils::DepthOfFieldOutputSlot, prefiltered),
		};
		nvrhi::BindingSetDesc gatherDesc;
		gatherDesc.bindings = {
			pushConstants,
			nvrhi::BindingSetItem::Texture_SRV(Utils::DepthOfFieldSourceSlot, prefiltered),
			nvrhi::BindingSetItem::Texture_UAV(Utils::DepthOfFieldOutputSlot, farField),
			nvrhi::BindingSetItem::Texture_UAV(Utils::DepthOfFieldNearOutputSlot, nearField),
		};
		nvrhi::BindingSetDesc compositeDesc;
		compositeDesc.bindings = {
			pushConstants,
			nvrhi::BindingSetItem::Texture_SRV(Utils::DepthOfFieldSourceSlot, inputs.SceneColor),
			nvrhi::BindingSetItem::Texture_SRV(Utils::DepthOfFieldDepthSlot, inputs.SceneDepth),
			nvrhi::BindingSetItem::Texture_SRV(Utils::DepthOfFieldFarSlot, farField),
			nvrhi::BindingSetItem::Texture_SRV(Utils::DepthOfFieldNearSlot, nearField),
			nvrhi::BindingSetItem::Sampler(0, state.LinearClamp),
			nvrhi::BindingSetItem::Texture_UAV(Utils::DepthOfFieldOutputSlot, inputs.Color),
		};
		const auto layoutOf = [&state](Utils::DepthOfFieldStep step) -> nvrhi::IBindingLayout&
		{
			return *state.Pipelines[std::to_underlying(step)].BindingLayouts[0];
		};
		// Every set first, so an error records nothing.
		ENGINE_TRY_ASSIGN(nvrhi::IBindingSet * prefilterSet, bindings.GetOrCreate(*state.Device, prefilterDesc, layoutOf(Utils::DepthOfFieldStep::Prefilter)));
		ENGINE_TRY_ASSIGN(nvrhi::IBindingSet * gatherSet, bindings.GetOrCreate(*state.Device, gatherDesc, layoutOf(Utils::DepthOfFieldStep::Gather)));
		ENGINE_TRY_ASSIGN(nvrhi::IBindingSet * compositeSet, bindings.GetOrCreate(*state.Device, compositeDesc, layoutOf(Utils::DepthOfFieldStep::Composite)));

		const auto dispatch = [&commandList, &state, &inputs](Utils::DepthOfFieldStep step, nvrhi::IBindingSet* set, uint32_t width, uint32_t height)
		{
			nvrhi::ComputeState compute;
			compute.pipeline = state.Pipelines[std::to_underlying(step)].Pipeline;
			compute.bindings = { set };
			commandList.setComputeState(compute);
			commandList.setPushConstants(&inputs.Constants, sizeof(DepthOfFieldConstants));
			commandList.dispatch(Utils::GetGroupCount(width), Utils::GetGroupCount(height));
		};
		commandList.beginMarker("DepthOfField");
		dispatch(Utils::DepthOfFieldStep::Prefilter, prefilterSet, half.width, half.height);
		dispatch(Utils::DepthOfFieldStep::Gather, gatherSet, half.width, half.height);
		dispatch(Utils::DepthOfFieldStep::Composite, compositeSet, image.width, image.height);
		commandList.copyTexture(inputs.SceneColor, nvrhi::TextureSlice(), inputs.Color, nvrhi::TextureSlice());
		commandList.endMarker();
		counters.Dispatches += PipelineCount;
		return {};
	}

}
