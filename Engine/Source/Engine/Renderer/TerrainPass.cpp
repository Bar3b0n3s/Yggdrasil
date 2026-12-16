#include "EnginePCH.h"
#include "Engine/Renderer/TerrainPass.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Aabb.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Hash.h"
#include "Engine/Graphics/CommandListRecording.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/Private/ForwardPipelines.h"
#include "Engine/Renderer/RenderPrepare.h"
#include "Engine/Renderer/SceneTargetFormats.h"
#include "Engine/Renderer/TerrainLod.h"
#include "Shared/DecalConstants.h"
#include "Shared/DrawConstants.h"
#include "Shared/EnvironmentConstants.h"
#include "Shared/FogConstants.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/PlanarReflectionConstants.h"
#include "Shared/ProbeConstants.h"
#include "Shared/ShadowCasterConstants.h"
#include "Shared/ShadowConstants.h"
#include "Shared/ViewConstants.h"
#include "Shared/WeatherConstants.h"
#include "Shared/WindConstants.h"

#include <glm/matrix.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

// The Terrain program (Passes/Terrain.slang) draws every chunk of every terrain with one of three pipelines; a chunk's draw
// binds the view's set 0 (the prepass's own, or the mesh forward passes'), its terrain's set 1 and its key's chunk mesh, and
// pushes its first sample. The pipelines cull nothing (a mirroring World needs no variant of its own) and the forward one
// tests depth without writing it, as the mesh forward passes do. M54: the TerrainShadow program's pipeline draws a shadow
// face's chunks of one mesh as one instanced draw, its set 0 the caster constants and the chunk origins, its set 1 the
// terrain's, the push constants the draw's first origin.

namespace Engine {

	static_assert(sizeof(TerrainDrawConstants) == sizeof(DrawConstants), "the terrain's push constants take the mesh pipelines' range");

	namespace Utils {

		constexpr std::string_view TerrainProgram = "Terrain";
		// Set 1 of Passes/Terrain.slang: b0 TerrainConstants, t0 the heights, t1 the splat map, t2 to t5 layers 0 to 3's base
		// colour maps, t6 to t9 their normal maps; M54: t10 the second splat map, t11 to t14 layers 4 to 7's base colour maps,
		// t15 to t18 their normal maps (decision 3F), t19 the holes (decision 3D).
		constexpr uint32_t TerrainConstantsRegister = 0;
		constexpr uint32_t TerrainHeightsRegister = 0;
		constexpr uint32_t TerrainSplatMapRegister = 1;
		constexpr uint32_t TerrainSplatMapLayers = 4; // the layers one splat map weighs: each map's block of registers
		constexpr uint32_t TerrainBaseColorRegister = 2;
		constexpr uint32_t TerrainNormalRegister = TerrainBaseColorRegister + TerrainSplatMapLayers;
		constexpr uint32_t TerrainSplatMap2Register = 10;
		constexpr uint32_t TerrainBaseColor2Register = 11;
		constexpr uint32_t TerrainNormal2Register = TerrainBaseColor2Register + TerrainSplatMapLayers;
		constexpr uint32_t TerrainHolesRegister = 19;
		static_assert(MaxTerrainShaderLayers == 2 * TerrainSplatMapLayers && TerrainNormal2Register + TerrainSplatMapLayers == TerrainHolesRegister,
			"set 1 holds two blocks of four layers' maps below the holes");
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3D): the permutation of a heightfield with holes.
		constexpr std::string_view TerrainHolesDefine = "TERRAIN_HOLES";
		// M54 (decision 3E): the shadow casters' program and its set 0: b0 the caster constants, t0 the chunk origins.
		constexpr std::string_view TerrainShadowProgram = "TerrainShadow";
		constexpr uint32_t ShadowCasterConstantsRegister = 0;
		constexpr uint32_t ShadowOriginsRegister = 0;
		// M54: the margin of a shadow chunk's box against the rounding of its heights on the GPU (R16_UNORM texels), in
		// metres per metre of HeightScale, and at least a tenth of a millimetre.
		constexpr float ShadowChunkHeightMargin = 1.0e-4f;
		// The LodBias range of TerrainComponent.h, which a snapshot's value is clamped into.
		constexpr float MinTerrainLodBias = 0.25f;
		constexpr float MaxTerrainLodBias = 4.0f;
		// M54: the TriplanarSlope range and default of TerrainComponent.h, which a snapshot's value is clamped into, in degrees.
		constexpr float MaxTerrainTriplanarSlope = 89.0f;
		constexpr float DefaultTerrainTriplanarSlope = 50.0f;

		// The register of layer `layer`'s base colour map in set 1: t2 to t5 for layers 0 to 3, t11 to t14 for layers 4 to 7.
		[[nodiscard]] static constexpr uint32_t GetLayerBaseColorRegister(uint32_t layer)
		{
			return layer < TerrainSplatMapLayers ? TerrainBaseColorRegister + layer : TerrainBaseColor2Register + (layer - TerrainSplatMapLayers);
		}

		// The register of layer `layer`'s normal map in set 1: t6 to t9 for layers 0 to 3, t15 to t18 for layers 4 to 7.
		[[nodiscard]] static constexpr uint32_t GetLayerNormalRegister(uint32_t layer)
		{
			return layer < TerrainSplatMapLayers ? TerrainNormalRegister + layer : TerrainNormal2Register + (layer - TerrainSplatMapLayers);
		}

		[[nodiscard]] static nvrhi::BindingLayoutDesc MakeTerrainSetLayout(uint32_t set, std::vector<nvrhi::BindingLayoutItem> items)
		{
			nvrhi::BindingLayoutDesc layout;
			layout.visibility = nvrhi::ShaderType::All;
			layout.registerSpace = set;
			layout.registerSpaceIsDescriptorSet = true;
			layout.bindings = std::move(items);
			return layout;
		}

		// The prepass's set 0: the view's constants, the DFG LUT, the two samplers and the push constants, at the registers of
		// the mesh forward passes' set 0; M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): and the view's clustered
		// decals, b9, t23 to t27 and s3; M61 (Docs/Decisions/0082-m61-weather.md decision 3F): and the view's WeatherConstants
		// (b10) and precipitation occlusion map (t28), which the surface's wetness reads.
		[[nodiscard]] static nvrhi::BindingLayoutDesc MakeTerrainPrepassViewLayout()
		{
			return MakeTerrainSetLayout(0, {
											   nvrhi::BindingLayoutItem::ConstantBuffer(ViewConstantsRegister),
											   nvrhi::BindingLayoutItem::Texture_SRV(BrdfLutRegister),
											   nvrhi::BindingLayoutItem::ConstantBuffer(DecalConstantsRegister),
											   nvrhi::BindingLayoutItem::StructuredBuffer_SRV(DecalsRegister),
											   nvrhi::BindingLayoutItem::StructuredBuffer_SRV(DecalClusterMasksRegister),
											   nvrhi::BindingLayoutItem::Texture_SRV(DecalBaseColorRegister),
											   nvrhi::BindingLayoutItem::Texture_SRV(DecalSurfaceRegister),
											   nvrhi::BindingLayoutItem::Texture_SRV(DecalEmissiveRegister),
											   nvrhi::BindingLayoutItem::Sampler(DecalSamplerRegister),
											   nvrhi::BindingLayoutItem::ConstantBuffer(WeatherConstantsRegister),
											   nvrhi::BindingLayoutItem::Texture_SRV(PrecipitationOcclusionRegister),
											   nvrhi::BindingLayoutItem::Sampler(LinearClampRegister),
											   nvrhi::BindingLayoutItem::Sampler(AnisoWrapRegister),
											   nvrhi::BindingLayoutItem::PushConstants(DrawConstantsSlot, sizeof(TerrainDrawConstants)),
										   });
		}

		[[nodiscard]] static nvrhi::BindingLayoutDesc MakeTerrainLayout()
		{
			std::vector<nvrhi::BindingLayoutItem> items = {
				nvrhi::BindingLayoutItem::ConstantBuffer(TerrainConstantsRegister),
				nvrhi::BindingLayoutItem::Texture_SRV(TerrainHeightsRegister),
				nvrhi::BindingLayoutItem::Texture_SRV(TerrainSplatMapRegister),
				nvrhi::BindingLayoutItem::Texture_SRV(TerrainSplatMap2Register),
			};
			for (uint32_t layer = 0; layer < MaxTerrainShaderLayers; ++layer)
				items.push_back(nvrhi::BindingLayoutItem::Texture_SRV(GetLayerBaseColorRegister(layer)));
			for (uint32_t layer = 0; layer < MaxTerrainShaderLayers; ++layer)
				items.push_back(nvrhi::BindingLayoutItem::Texture_SRV(GetLayerNormalRegister(layer)));
			items.push_back(nvrhi::BindingLayoutItem::Texture_SRV(TerrainHolesRegister));
			return MakeTerrainSetLayout(1, std::move(items));
		}

		// M54: the TerrainShadow pipeline's set 0.
		[[nodiscard]] static nvrhi::BindingLayoutDesc MakeTerrainShadowViewLayout()
		{
			return MakeTerrainSetLayout(0, {
											   nvrhi::BindingLayoutItem::ConstantBuffer(ShadowCasterConstantsRegister),
											   nvrhi::BindingLayoutItem::StructuredBuffer_SRV(ShadowOriginsRegister),
											   nvrhi::BindingLayoutItem::PushConstants(DrawConstantsSlot, sizeof(TerrainDrawConstants)),
										   });
		}

		// M54: the levels of a chunk mesh's neighbours (-X, +X, -Z, +Z) as its key's stitch names them: one coarser on a set
		// bit, its own otherwise, which is all BuildTerrainChunkMesh reads of them.
		[[nodiscard]] static TerrainNeighbourLods MakeStitchedNeighbours(const TerrainChunkMeshKey& key)
		{
			TerrainNeighbourLods neighbours{};
			for (uint32_t side = 0; side < neighbours.size(); ++side)
				neighbours[side] = (key.Stitch & (1U << side)) != 0 ? key.Lod + 1 : key.Lod;
			return neighbours;
		}

		[[nodiscard]] static std::vector<ShaderDefine> MakeTerrainPermutation(bool holes)
		{
			return { { .Key = std::string(TerrainHolesDefine), .Value = holes ? "1" : "0" } };
		}

		[[nodiscard]] static PipelineLayoutDescription MakeTerrainPrepassDescription(bool picking, bool holes)
		{
			return {
				.Name = std::string(picking ? "TerrainPicking" : "TerrainPrepass") + (holes ? "Holes" : ""),
				.Program = std::string(TerrainProgram),
				.Entries = { "VSPrepass", picking ? "PSPicking" : "PSPrepass" },
				.Permutation = MakeTerrainPermutation(holes),
				.BindingLayouts = { MakeTerrainPrepassViewLayout(), MakeTerrainLayout() },
				.ConstantBuffers = {
					{ .Set = 0, .Register = ViewConstantsRegister, .ByteSize = sizeof(ViewConstants) },
					{ .Set = 0, .Register = DecalConstantsRegister, .ByteSize = sizeof(DecalConstants) }, // M59
					{ .Set = 0, .Register = WeatherConstantsRegister, .ByteSize = sizeof(WeatherConstants) },
					{ .Set = 1, .Register = TerrainConstantsRegister, .ByteSize = sizeof(TerrainConstants) },
				},
			};
		}

		[[nodiscard]] static PipelineLayoutDescription MakeTerrainForwardDescription(bool holes)
		{
			return {
				.Name = holes ? "TerrainForwardHoles" : "TerrainForward",
				.Program = std::string(TerrainProgram),
				.Entries = { "VSForward", "PSForward" },
				.Permutation = MakeTerrainPermutation(holes),
				.BindingLayouts = { GetForwardViewLayout(), MakeTerrainLayout() },
				.ConstantBuffers = {
					{ .Set = 0, .Register = ViewConstantsRegister, .ByteSize = sizeof(ViewConstants) },
					{ .Set = 0, .Register = EnvironmentConstantsRegister, .ByteSize = sizeof(EnvironmentConstants) },
					{ .Set = 0, .Register = ShadowConstantsRegister, .ByteSize = sizeof(ShadowConstants) },
					{ .Set = 0, .Register = LightClusterConstantsRegister, .ByteSize = sizeof(LightClusterConstants) },
					{ .Set = 0, .Register = ProbeConstantsRegister, .ByteSize = sizeof(ProbeConstants) },
					{ .Set = 0, .Register = FogConstantsRegister, .ByteSize = sizeof(FogConstants) },
					{ .Set = 0, .Register = PlanarReflectionConstantsRegister, .ByteSize = sizeof(PlanarReflectionConstants) },
					// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3G): the mesh draws' wind, declared unread.
					{ .Set = 0, .Register = WindConstantsRegister, .ByteSize = sizeof(WindConstants) },
					// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the view's clustered decals.
					{ .Set = 0, .Register = DecalConstantsRegister, .ByteSize = sizeof(DecalConstants) },
					// M61 (Docs/Decisions/0082-m61-weather.md decision 3F): the view's weather, which the surface's wetness reads.
					{ .Set = 0, .Register = WeatherConstantsRegister, .ByteSize = sizeof(WeatherConstants) },
					{ .Set = 1, .Register = TerrainConstantsRegister, .ByteSize = sizeof(TerrainConstants) },
				},
			};
		}

		// M54 (decision 3E): the shadow casters' pipeline.
		[[nodiscard]] static PipelineLayoutDescription MakeTerrainShadowDescription()
		{
			return {
				.Name = "TerrainShadow",
				.Program = std::string(TerrainShadowProgram),
				.Entries = { "VSMain", "PSMain" },
				.BindingLayouts = { MakeTerrainShadowViewLayout(), MakeTerrainLayout() },
				.ConstantBuffers = {
					{ .Set = 0, .Register = ShadowCasterConstantsRegister, .ByteSize = sizeof(ShadowCasterConstants) },
					{ .Set = 1, .Register = TerrainConstantsRegister, .ByteSize = sizeof(TerrainConstants) },
				},
			};
		}

		// A terrain pipeline: the chunk-local samples (RG16_UINT) at vertex binding 0, nothing culled, counter-clockwise front
		// faces (§8.3), reverse-Z depth tested with GreaterOrEqual and written by the prepasses only.
		[[nodiscard]] static GraphicsPipelineSpecification MakeTerrainPipelineSpecification(PipelineLayoutDescription layout,
			std::vector<nvrhi::BindingLayoutHandle> sharedLayouts, bool prepass)
		{
			GraphicsPipelineSpecification specification;
			specification.Layout = std::move(layout);
			specification.SharedBindingLayouts = std::move(sharedLayouts);
			specification.VertexAttributes = {
				nvrhi::VertexAttributeDesc().setName("SAMPLE").setFormat(nvrhi::Format::RG16_UINT).setOffset(0).setElementStride(2 * sizeof(uint16_t)),
			};
			specification.RenderState.rasterState.setCullNone().setFrontCounterClockwise(true);
			specification.RenderState.depthStencilState.setDepthTestEnable(true)
				.setDepthWriteEnable(prepass)
				.setDepthFunc(nvrhi::ComparisonFunc::GreaterOrEqual)
				.setStencilEnable(false);
			return specification;
		}

		// Whether a snapshot terrain can be drawn: a finite World, and a Size and HeightScale positive and finite.
		[[nodiscard]] static bool IsDrawable(const TerrainItem& terrain)
		{
			for (glm::length_t column = 0; column < 4; ++column)
			{
				for (glm::length_t row = 0; row < 4; ++row)
				{
					if (!std::isfinite(terrain.World[column][row]))
						return false;
				}
			}
			const auto positive = [](float value)
			{
				return std::isfinite(value) && value > 0.0f;
			};
			return positive(terrain.Size.x) && positive(terrain.Size.y) && positive(terrain.HeightScale);
		}

		// A chunk-local mesh's samples as RG16_UINT pairs: BuildTerrainChunkMesh's, less the chunk's first sample.
		[[nodiscard]] static std::vector<uint16_t> MakeChunkVertices(const TerrainChunkMesh& mesh, const glm::uvec2& origin)
		{
			std::vector<uint16_t> vertices;
			vertices.reserve(mesh.Samples.size() * 2);
			for (const glm::uvec2& sample : mesh.Samples)
			{
				vertices.push_back(static_cast<uint16_t>(sample.x - origin.x));
				vertices.push_back(static_cast<uint16_t>(sample.y - origin.y));
			}
			return vertices;
		}

	}

	TerrainConstants MakeTerrainConstants(const TerrainItem& terrain, uint32_t resolution, RenderDebugView debugView, bool splatMap, uint32_t twoChannel,
		uint32_t normalMaps, bool holes, bool splatMap2)
	{
		TerrainConstants constants{};
		constants.World = terrain.World;
		const TerrainLayerItem whiteLayer{};
		const size_t layerCount = std::min<size_t>(terrain.Layers.size(), MaxTerrainShaderLayers);
		for (uint32_t index = 0; index < MaxTerrainShaderLayers; ++index)
		{
			if (index >= std::max<size_t>(layerCount, 1))
			{
				constants.LayerTints[index] = glm::vec4(0.0f);
				constants.LayerSurfaces[index] = glm::vec4(0.0f);
				continue;
			}
			const TerrainLayerItem& layer = layerCount == 0 ? whiteLayer : terrain.Layers[index];
			// The values the registry's ranges keep, for a snapshot built by hand: a Tiling that is not positive and finite takes
			// the default, and Roughness and Metallic are clamped to [0, 1] (the defaults when not finite).
			const float tiling = std::isfinite(layer.Tiling) && layer.Tiling > 0.0f ? layer.Tiling : whiteLayer.Tiling;
			const float roughness = std::isfinite(layer.Roughness) ? std::clamp(layer.Roughness, 0.0f, 1.0f) : whiteLayer.Roughness;
			const float metallic = std::isfinite(layer.Metallic) ? std::clamp(layer.Metallic, 0.0f, 1.0f) : whiteLayer.Metallic;
			constants.LayerTints[index] = glm::vec4(layer.Tint, 1.0f / tiling);
			constants.LayerSurfaces[index] = glm::vec4(roughness, metallic, (twoChannel & (1U << index)) != 0 ? 1.0f : 0.0f,
				(normalMaps & (1U << index)) != 0 ? 1.0f : 0.0f);
			// M54 (decision 3F): a Triplanar layer's bit.
			constants.TriplanarLayers |= layer.Triplanar ? 1U << index : 0U;
		}
		const auto cells = static_cast<float>(resolution > 1 ? resolution - 1 : 1);
		constants.CellSize = terrain.Size / cells;
		constants.HeightScale = terrain.HeightScale;
		constants.Resolution = resolution;
		constants.InverseSize = 1.0f / terrain.Size;
		constants.LayerCount = static_cast<uint32_t>(std::max<size_t>(layerCount, 1));
		// M54: the second map weighs layers 4 to 7 only beside the first (without it layer 0 is drawn alone).
		constants.Flags = (terrain.ReceiveShadows ? TerrainFlagReceiveShadows : 0U) | (splatMap ? TerrainFlagSplatMap : 0U)
			| (glm::determinant(glm::mat3(terrain.World)) < 0.0f ? TerrainFlagMirrored : 0U) | (splatMap && splatMap2 ? TerrainFlagSplatMap2 : 0U)
			| (holes ? TerrainFlagHoles : 0U) | (terrain.ReceiveDecals ? 0U : TerrainFlagNoDecals);
		constants.PickId = terrain.PickId;
		constants.DebugView = static_cast<uint32_t>(debugView);
		// M54: the slope's cosine, a slope that is not finite taking the default and the rest clamped to [0, 89] degrees.
		const float slope = std::isfinite(terrain.TriplanarSlope) ? std::clamp(terrain.TriplanarSlope, 0.0f, Utils::MaxTerrainTriplanarSlope)
																  : Utils::DefaultTerrainTriplanarSlope;
		constants.TriplanarSlope = std::cos(glm::radians(slope));
		return constants;
	}

	std::vector<TerrainShadowChunk> MakeTerrainShadowChunks(const TerrainLodLayout& layout, std::span<const uint32_t> lods, uint32_t shadowLodOffset,
		const glm::vec2& cellSize, float heightScale, std::span<const glm::vec2> chunkHeights)
	{
		const uint32_t chunks = layout.ChunksPerSide;
		ENGINE_CORE_ASSERT(lods.size() == static_cast<size_t>(chunks) * chunks, "a level per chunk");
		std::vector<TerrainShadowChunk> result;
		if (lods.size() != static_cast<size_t>(chunks) * chunks || layout.Resolution < 2)
			return result;
		const uint32_t cells = layout.Resolution - 1;
		const uint32_t offset = std::min(shadowLodOffset, MaxTerrainLod);
		const auto shadowLod = [&lods, chunks, offset](uint32_t x, uint32_t z)
		{
			return std::min(lods[static_cast<size_t>(z) * chunks + x] + offset, MaxTerrainLod);
		};
		const float margin = std::max(heightScale * Utils::ShadowChunkHeightMargin, 1.0e-4f);
		result.reserve(lods.size());
		for (uint32_t chunkZ = 0; chunkZ < chunks; ++chunkZ)
		{
			for (uint32_t chunkX = 0; chunkX < chunks; ++chunkX)
			{
				const glm::uvec2 first = glm::uvec2(chunkX, chunkZ) * TerrainChunkCells;
				const glm::uvec2 last = glm::min(first + TerrainChunkCells, glm::uvec2(cells));
				const uint32_t lod = shadowLod(chunkX, chunkZ);
				const TerrainNeighbourLods neighbours = {
					chunkX > 0 ? shadowLod(chunkX - 1, chunkZ) : lod,
					chunkX + 1 < chunks ? shadowLod(chunkX + 1, chunkZ) : lod,
					chunkZ > 0 ? shadowLod(chunkX, chunkZ - 1) : lod,
					chunkZ + 1 < chunks ? shadowLod(chunkX, chunkZ + 1) : lod,
				};
				uint32_t stitch = 0;
				for (uint32_t side = 0; side < neighbours.size(); ++side)
					stitch |= neighbours[side] > lod ? 1U << side : 0U;
				const size_t chunk = static_cast<size_t>(chunkZ) * chunks + chunkX;
				const glm::vec2 range = chunk < chunkHeights.size() ? chunkHeights[chunk] : glm::vec2(0.0f, 1.0f);
				const Aabb bounds{ .Min = glm::vec3(static_cast<float>(first.x) * cellSize.x, range.x * heightScale - margin, static_cast<float>(first.y) * cellSize.y),
					.Max = glm::vec3(static_cast<float>(last.x) * cellSize.x, range.y * heightScale + margin, static_cast<float>(last.y) * cellSize.y) };
				result.push_back({ .Mesh = { .CellsX = last.x - first.x, .CellsZ = last.y - first.y, .Lod = lod, .Stitch = stitch }, .Origin = first, .Bounds = bounds });
			}
		}
		std::ranges::stable_sort(result, [](const TerrainShadowChunk& left, const TerrainShadowChunk& right)
		{
			return left.Mesh < right.Mesh;
		});
		return result;
	}

	struct TerrainPass::State
	{
		GraphicsDevice* Device = nullptr; // documented back-reference
		nvrhi::BindingLayoutHandle PrepassViewLayout{};
		nvrhi::BindingLayoutHandle TerrainLayout{};
		GraphicsPipeline Prepass{};
		GraphicsPipeline Picking{};
		GraphicsPipeline Forward{};
		// M54: the TERRAIN_HOLES variants, and the 1 x 1 zero R8_UINT texture a terrain without holes binds at t19.
		GraphicsPipeline PrepassHoles{};
		GraphicsPipeline PickingHoles{};
		GraphicsPipeline ForwardHoles{};
		nvrhi::TextureHandle NoHoles{};
		// M54 (decision 3E): the shadow casters' pipeline and its set-0 layout.
		nvrhi::BindingLayoutHandle ShadowViewLayout{};
		GraphicsPipeline Shadow{};
		uint32_t PipelineCount = 0;

		// The chunk mesh of `key` in `resources`, made from chunk (chunkX, chunkZ) of `layout` and uploaded through
		// `commandList` the first time; marked used. Errors: those of the buffers' creation (Gpu).
		[[nodiscard]] Status EnsureChunkMesh(nvrhi::ICommandList& commandList, TerrainViewResources& resources, const TerrainChunkMeshKey& key,
			const TerrainLodLayout& layout, uint32_t chunkX, uint32_t chunkZ, const TerrainNeighbourLods& neighbours) const;
		// Records `resources`' chunks with the view's set 0: a terrain's with `pipeline`, or `holesPipeline` (M54) when its
		// heightfield has holes.
		void RecordChunks(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, const GraphicsPipeline& pipeline,
			const GraphicsPipeline& holesPipeline, nvrhi::IFramebuffer& framebuffer, nvrhi::IBindingSet& viewSet, RenderPassCounters& counters,
			const std::optional<nvrhi::Rect>& scissor) const;
	};

	TerrainPass::TerrainPass(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	TerrainPass::~TerrainPass() = default;

	Result<Scope<TerrainPass>> TerrainPass::Create(GraphicsDevice& device, PipelineFactory& pipelines, nvrhi::IBindingLayout& forwardViewLayout)
	{
		Scope<TerrainPass> pass = CreateScope<TerrainPass>(ConstructionKey());
		State& state = *pass->m_State;
		state.Device = &device;
		ENGINE_TRY_ASSIGN(const std::vector<nvrhi::BindingLayoutHandle> layouts, pipelines.CreateBindingLayouts(Utils::MakeTerrainPrepassDescription(false, false)));
		state.PrepassViewLayout = layouts[0];
		state.TerrainLayout = layouts[1];

		// Each pipeline and, M54, its TERRAIN_HOLES variant (the same state: the variant writes SV_Coverage).
		for (const bool holes : { false, true })
		{
			GraphicsPipelineSpecification prepass = Utils::MakeTerrainPipelineSpecification(Utils::MakeTerrainPrepassDescription(false, holes),
				{ state.PrepassViewLayout, state.TerrainLayout }, true);
			// SceneTargetFormats.h's attachment order: SceneNormals, SceneVelocity, SceneRoughness; picking adds EntityId second.
			prepass.Framebuffer.addColorFormat(SceneNormalsFormat).addColorFormat(SceneVelocityFormat).addColorFormat(SceneRoughnessFormat).setDepthFormat(SceneDepthFormat);
			ENGINE_TRY_ASSIGN((holes ? state.PrepassHoles : state.Prepass), pipelines.CreateGraphicsPipeline(prepass));

			GraphicsPipelineSpecification picking = Utils::MakeTerrainPipelineSpecification(Utils::MakeTerrainPrepassDescription(true, holes),
				{ state.PrepassViewLayout, state.TerrainLayout }, true);
			picking.Framebuffer.addColorFormat(SceneNormalsFormat)
				.addColorFormat(EntityIdFormat)
				.addColorFormat(SceneVelocityFormat)
				.addColorFormat(SceneRoughnessFormat)
				.setDepthFormat(SceneDepthFormat);
			ENGINE_TRY_ASSIGN((holes ? state.PickingHoles : state.Picking), pipelines.CreateGraphicsPipeline(picking));

			GraphicsPipelineSpecification forward = Utils::MakeTerrainPipelineSpecification(Utils::MakeTerrainForwardDescription(holes),
				{ nvrhi::BindingLayoutHandle(&forwardViewLayout), state.TerrainLayout }, false);
			forward.Framebuffer = GetSceneColorFramebufferInfo();
			ENGINE_TRY_ASSIGN((holes ? state.ForwardHoles : state.Forward), pipelines.CreateGraphicsPipeline(forward));
		}

		// M54 (decision 3E): the shadow casters' pipeline, depth only in the shadows' format: nothing culled (a light sees a
		// terrain from either side), depth clipped (Shadow.slang's pancake is per fragment), reverse-Z GreaterOrEqual written.
		ENGINE_TRY_ASSIGN(const std::vector<nvrhi::BindingLayoutHandle> shadowLayouts, pipelines.CreateBindingLayouts(Utils::MakeTerrainShadowDescription()));
		state.ShadowViewLayout = shadowLayouts[0];
		GraphicsPipelineSpecification shadow = Utils::MakeTerrainPipelineSpecification(Utils::MakeTerrainShadowDescription(),
			{ state.ShadowViewLayout, state.TerrainLayout }, true);
		shadow.RenderState.rasterState.setDepthClipEnable(true);
		shadow.Framebuffer.setDepthFormat(ShadowDepthFormat);
		ENGINE_TRY_ASSIGN(state.Shadow, pipelines.CreateGraphicsPipeline(shadow));

		// M54: a terrain without holes binds a hole-free texture at t19, the variant-free pipelines never reading it.
		nvrhi::TextureDesc noHoles;
		noHoles.width = 1;
		noHoles.height = 1;
		noHoles.format = nvrhi::Format::R8_UINT;
		noHoles.isRenderTarget = true;
		noHoles.initialState = nvrhi::ResourceStates::ShaderResource;
		noHoles.keepInitialState = true;
		noHoles.debugName = "TerrainPass.NoHoles";
		ENGINE_TRY_ASSIGN(state.NoHoles, device.CreateTexture(noHoles));
		ENGINE_TRY_ASSIGN(const nvrhi::CommandListHandle list, device.CreateCommandList(nvrhi::CommandListParameters().setEnableImmediateExecution(false)));
		CommandListRecording recording(device, *list);
		list->clearTextureUInt(state.NoHoles, nvrhi::AllSubresources, 0);
		recording.Execute();
		state.PipelineCount = PipelineCount;
		return pass;
	}

	std::vector<PipelineLayoutDescription> TerrainPass::GetLayoutDescriptions()
	{
		return { Utils::MakeTerrainPrepassDescription(false, false), Utils::MakeTerrainPrepassDescription(true, false), Utils::MakeTerrainForwardDescription(false),
			Utils::MakeTerrainPrepassDescription(false, true), Utils::MakeTerrainPrepassDescription(true, true), Utils::MakeTerrainForwardDescription(true),
			Utils::MakeTerrainShadowDescription() };
	}

	uint32_t TerrainPass::GetPipelineCount() const
	{
		return m_State->PipelineCount;
	}

	nvrhi::IBindingLayout& TerrainPass::GetPrepassViewLayout() const
	{
		return *m_State->PrepassViewLayout;
	}

	nvrhi::IBindingLayout& TerrainPass::GetShadowViewLayout() const
	{
		return *m_State->ShadowViewLayout;
	}

	nvrhi::BindingSetDesc TerrainPass::MakeShadowViewSetDesc(nvrhi::IBuffer* casterConstants, const nvrhi::BufferRange& range, nvrhi::IBuffer* origins)
	{
		nvrhi::BindingSetDesc desc;
		desc.bindings = {
			nvrhi::BindingSetItem::ConstantBuffer(Utils::ShadowCasterConstantsRegister, casterConstants, range),
			nvrhi::BindingSetItem::StructuredBuffer_SRV(Utils::ShadowOriginsRegister, origins),
			nvrhi::BindingSetItem::PushConstants(Utils::DrawConstantsSlot, sizeof(TerrainDrawConstants)),
		};
		return desc;
	}

	Status TerrainPass::State::EnsureChunkMesh(nvrhi::ICommandList& commandList, TerrainViewResources& resources, const TerrainChunkMeshKey& key,
		const TerrainLodLayout& layout, uint32_t chunkX, uint32_t chunkZ, const TerrainNeighbourLods& neighbours) const
	{
		if (const auto found = resources.Meshes.find(key); found != resources.Meshes.end())
		{
			found->second.IsUsed = true;
			return {};
		}
		const TerrainChunkMesh mesh = BuildTerrainChunkMesh(layout, chunkX, chunkZ, key.Lod, neighbours);
		const std::vector<uint16_t> vertices = Utils::MakeChunkVertices(mesh, glm::uvec2(chunkX, chunkZ) * TerrainChunkCells);
		const std::string name = std::format("SceneRenderer.TerrainChunk{}x{}.Lod{}.Stitch{}", key.CellsX, key.CellsZ, key.Lod, key.Stitch);
		nvrhi::BufferDesc vertexDesc;
		vertexDesc.byteSize = vertices.size() * sizeof(uint16_t);
		vertexDesc.isVertexBuffer = true;
		vertexDesc.initialState = nvrhi::ResourceStates::VertexBuffer;
		vertexDesc.keepInitialState = true;
		vertexDesc.debugName = name + ".Vertices";
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle vertexBuffer, Device->CreateBuffer(vertexDesc));
		nvrhi::BufferDesc indexDesc;
		indexDesc.byteSize = mesh.Indices.size() * sizeof(uint32_t);
		indexDesc.isIndexBuffer = true;
		indexDesc.initialState = nvrhi::ResourceStates::IndexBuffer;
		indexDesc.keepInitialState = true;
		indexDesc.debugName = name + ".Indices";
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle indexBuffer, Device->CreateBuffer(indexDesc));
		commandList.writeBuffer(vertexBuffer, vertices.data(), vertexDesc.byteSize);
		commandList.writeBuffer(indexBuffer, mesh.Indices.data(), indexDesc.byteSize);
		resources.Meshes.emplace(key, TerrainChunkMeshBuffers{ .Vertices = std::move(vertexBuffer), .Indices = std::move(indexBuffer), .IndexCount = static_cast<uint32_t>(mesh.Indices.size()), .IsUsed = true });
		return {};
	}

	Status TerrainPass::Prepare(nvrhi::ICommandList& commandList, GpuResourceCache& cache, TerrainViewResources& resources, const TerrainPassInputs& inputs)
	{
		ENGINE_CORE_ASSERT(inputs.Snapshot != nullptr && inputs.Camera != nullptr, "TerrainPass::Prepare needs the snapshot and the camera");
		State& state = *m_State;
		resources.Draws.clear();
		if (inputs.Snapshot == nullptr || inputs.Camera == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "the terrain pass needs a snapshot and a camera");
		const RenderSnapshot& snapshot = *inputs.Snapshot;
		const CameraData& camera = *inputs.Camera;
		Status status;
		const auto keepFirst = [&status](Status result)
		{
			if (!result && status)
				status = std::move(result);
		};

		for (size_t index = 0; index < snapshot.Terrains.size(); ++index)
		{
			const TerrainItem& terrain = snapshot.Terrains[index];
			// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3I): first, a terrain on a layer the camera
			// leaves out draws nothing in its view (a mirror view's camera keeps its view's mask).
			if ((terrain.LayerMask & camera.LayerMask) == 0)
				continue;
			if (!terrain.Heightfield.IsValid())
				continue; // nothing to draw (extraction lists none)
			if (!Utils::IsDrawable(terrain))
			{
				keepFirst(MakeError(ErrorCode::InvalidArgument,
					"the terrain of entity {} in the render snapshot has a world matrix that is not finite, or a Size or HeightScale that is not positive; "
					"it is not drawn",
					terrain.Entity));
				continue;
			}
			// The mirrors are valid until the next upload: their textures are taken at once.
			const GpuHeightfield* heightfield = cache.GetHeightfield(terrain.Heightfield);
			if (heightfield == nullptr || heightfield->Heights == nullptr)
				continue; // missing, of another type or failed (reported by the cache): no terrain
			const nvrhi::TextureHandle heights = heightfield->Heights;
			const uint32_t resolution = heightfield->Resolution;
			// M54 (decision 3E): the chunks' height ranges, for the shadow chunks' boxes.
			// M61 (Docs/Decisions/0082-m61-weather.md decision 3D): every terrain for the precipitation occlusion face.
			const bool shadows = (inputs.Shadows && terrain.CastShadows) || inputs.PrecipitationOcclusion;
			const uint64_t heightfieldVersion = heightfield->Version;
			std::vector<glm::vec2> chunkHeights;
			if (shadows)
				chunkHeights = heightfield->ChunkHeights;
			// M54: the hole samples, or the pass's hole-free texture.
			const bool holes = heightfield->Holes != nullptr;
			const nvrhi::TextureHandle holeSamples = holes ? heightfield->Holes : state.NoHoles;
			const bool splatMap = terrain.SplatMap.IsValid();
			const nvrhi::TextureHandle splat = cache.GetTexture(splatMap ? terrain.SplatMap : BuiltinAssetHandles::WhiteTexture).Texture;
			// M54 (decision 3F): the second splat map, or white (unread without TerrainFlagSplatMap2).
			const bool splatMap2 = terrain.SplatMap2.IsValid();
			const nvrhi::TextureHandle splat2 = cache.GetTexture(splatMap2 ? terrain.SplatMap2 : BuiltinAssetHandles::WhiteTexture).Texture;
			std::array<nvrhi::TextureHandle, MaxTerrainShaderLayers> baseColors{};
			std::array<nvrhi::TextureHandle, MaxTerrainShaderLayers> normals{};
			uint32_t twoChannel = 0;
			uint32_t normalMaps = 0;
			for (uint32_t layer = 0; layer < MaxTerrainShaderLayers; ++layer)
			{
				const bool present = layer < terrain.Layers.size();
				const AssetHandle baseColor = present && terrain.Layers[layer].BaseColorMap.IsValid() ? terrain.Layers[layer].BaseColorMap : BuiltinAssetHandles::WhiteTexture;
				const AssetHandle normal = present && terrain.Layers[layer].NormalMap.IsValid() ? terrain.Layers[layer].NormalMap : BuiltinAssetHandles::FlatNormalTexture;
				// ADR 0067 item 7: a layer with a normal map of its own; any other takes the exact flat normal.
				if (normal != BuiltinAssetHandles::FlatNormalTexture)
					normalMaps |= 1U << layer;
				baseColors[layer] = cache.GetTexture(baseColor).Texture;
				const GpuTexture& normalMirror = cache.GetTexture(normal);
				normals[layer] = normalMirror.Texture;
				if (normalMirror.Format == TextureFormat::BC5Unorm)
					twoChannel |= 1U << layer;
			}
			const bool texturesExist = splat != nullptr && splat2 != nullptr && std::ranges::all_of(baseColors, [](const nvrhi::TextureHandle& texture)
			{
				return texture != nullptr;
			}) && std::ranges::all_of(normals, [](const nvrhi::TextureHandle& texture)
			{
				return texture != nullptr;
			});
			if (!texturesExist)
				continue; // not even a placeholder could be created (reported by the cache)

			// The terrain's constants, in a buffer of the view's that this render writes once.
			const size_t slot = resources.Draws.size();
			if (resources.Constants.size() <= slot)
			{
				nvrhi::BufferDesc desc;
				desc.byteSize = sizeof(TerrainConstants);
				desc.isConstantBuffer = true;
				desc.initialState = nvrhi::ResourceStates::ConstantBuffer;
				desc.keepInitialState = true;
				desc.debugName = std::format("SceneRenderer.TerrainConstants{}", slot);
				Result<nvrhi::BufferHandle> created = state.Device->CreateBuffer(desc);
				if (!created.has_value())
				{
					keepFirst(std::unexpected(std::move(created).error()));
					continue;
				}
				resources.Constants.push_back(std::move(*created));
			}
			const nvrhi::BufferHandle& constantsBuffer = resources.Constants[slot];
			const TerrainConstants constants = MakeTerrainConstants(terrain, resolution, inputs.DebugView, splatMap, twoChannel, normalMaps, holes, splatMap2);
			commandList.writeBuffer(constantsBuffer, &constants, sizeof(constants));

			nvrhi::BindingSetDesc desc;
			desc.bindings = {
				nvrhi::BindingSetItem::ConstantBuffer(Utils::TerrainConstantsRegister, constantsBuffer),
				nvrhi::BindingSetItem::Texture_SRV(Utils::TerrainHeightsRegister, heights),
				nvrhi::BindingSetItem::Texture_SRV(Utils::TerrainSplatMapRegister, splat),
				nvrhi::BindingSetItem::Texture_SRV(Utils::TerrainSplatMap2Register, splat2),
			};
			for (uint32_t layer = 0; layer < MaxTerrainShaderLayers; ++layer)
				desc.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(Utils::GetLayerBaseColorRegister(layer), baseColors[layer]));
			for (uint32_t layer = 0; layer < MaxTerrainShaderLayers; ++layer)
				desc.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(Utils::GetLayerNormalRegister(layer), normals[layer]));
			desc.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(Utils::TerrainHolesRegister, holeSamples));
			Result<nvrhi::IBindingSet*> set = resources.Bindings.GetOrCreate(*state.Device, desc, *state.TerrainLayout);
			if (!set.has_value())
			{
				keepFirst(std::unexpected(std::move(set).error()));
				continue;
			}

			// The chunks' levels at the camera's position in the terrain's local space, and the chunks that meet the view.
			const TerrainLodLayout layout = ComputeTerrainLodLayout(resolution);
			const TerrainExtent extent{ .Size = terrain.Size, .HeightScale = terrain.HeightScale };
			const glm::vec3 cameraLocal = glm::vec3(glm::inverse(terrain.World) * glm::vec4(camera.Position, 1.0f));
			const float lodBias = std::isfinite(terrain.LodBias) ? std::clamp(terrain.LodBias, Utils::MinTerrainLodBias, Utils::MaxTerrainLodBias) : 1.0f;
			const std::vector<uint32_t> lods = SelectTerrainLods(layout, extent, cameraLocal, lodBias);
			const uint32_t chunks = layout.ChunksPerSide;
			const uint32_t cells = resolution - 1;
			const glm::vec2 cellSize = terrain.Size / static_cast<float>(cells);
			TerrainDraw draw{ .SnapshotIndex = index, .Set = *set, .Holes = holes };
			for (uint32_t chunkZ = 0; chunkZ < chunks; ++chunkZ)
			{
				for (uint32_t chunkX = 0; chunkX < chunks; ++chunkX)
				{
					const glm::uvec2 first = glm::uvec2(chunkX, chunkZ) * TerrainChunkCells;
					const glm::uvec2 last = glm::min(first + TerrainChunkCells, glm::uvec2(cells));
					const Aabb bounds{ .Min = glm::vec3(static_cast<float>(first.x) * cellSize.x, 0.0f, static_cast<float>(first.y) * cellSize.y),
						.Max = glm::vec3(static_cast<float>(last.x) * cellSize.x, terrain.HeightScale, static_cast<float>(last.y) * cellSize.y) };
					if (IsOutsideView(bounds, terrain.World, camera))
						continue;
					const uint32_t lod = lods[static_cast<size_t>(chunkZ) * chunks + chunkX];
					const auto neighbourLod = [&lods, chunks, lod](bool exists, uint32_t x, uint32_t z)
					{
						return exists ? lods[static_cast<size_t>(z) * chunks + x] : lod;
					};
					const TerrainNeighbourLods neighbours = {
						neighbourLod(chunkX > 0, chunkX - 1, chunkZ),
						neighbourLod(chunkX + 1 < chunks, chunkX + 1, chunkZ),
						neighbourLod(chunkZ > 0, chunkX, chunkZ - 1),
						neighbourLod(chunkZ + 1 < chunks, chunkX, chunkZ + 1),
					};
					uint32_t stitch = 0;
					for (uint32_t side = 0; side < neighbours.size(); ++side)
						stitch |= neighbours[side] > lod ? 1U << side : 0U;
					const TerrainChunkMeshKey key{ .CellsX = last.x - first.x, .CellsZ = last.y - first.y, .Lod = lod, .Stitch = stitch };
					const Status ensured = state.EnsureChunkMesh(commandList, resources, key, layout, chunkX, chunkZ, neighbours);
					if (!ensured.has_value())
					{
						keepFirst(ensured);
						continue;
					}
					draw.Chunks.push_back({ .Mesh = key, .Origin = first });
				}
			}
			// Each key's chunks together (fewer state changes), row-major within a key.
			std::ranges::stable_sort(draw.Chunks, [](const TerrainChunkDraw& left, const TerrainChunkDraw& right)
			{
				return left.Mesh < right.Mesh;
			});
			draw.World = terrain.World;
			draw.CastShadows = terrain.CastShadows; // M61
			// M54 (decision 3E): every chunk at its shadow level, in view or not, each key's chunks together as the view's; a
			// chunk whose mesh cannot be made casts nothing this render.
			if (shadows)
			{
				draw.ShadowChunks = MakeTerrainShadowChunks(layout, lods, terrain.ShadowLodOffset, cellSize, terrain.HeightScale, chunkHeights);
				std::erase_if(draw.ShadowChunks, [&](const TerrainShadowChunk& chunk)
				{
					const Status ensured = state.EnsureChunkMesh(commandList, resources, chunk.Mesh, layout, chunk.Origin.x / TerrainChunkCells,
						chunk.Origin.y / TerrainChunkCells, Utils::MakeStitchedNeighbours(chunk.Mesh));
					if (ensured.has_value())
						return false;
					keepFirst(ensured);
					return true;
				});
				// M29's signature (decision 3E): what places the chunks' vertices, beyond their meshes and origins. M68
				// (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3F, as the W68.3 review's measure decided): the
				// world matrix with its translation in the world (the snapshot's Origin added back, rounded to the float at world
				// magnitude), so the faces holding a still terrain keep their keys across an origin move.
				glm::mat4 world = terrain.World;
				world[3] = glm::vec4(glm::vec3(glm::dvec3(glm::vec3(terrain.World[3])) + snapshot.Origin), terrain.World[3].w);
				XXH64Hasher signature;
				signature.UpdateU64(terrain.Heightfield.GetValue());
				signature.UpdateU64(heightfieldVersion);
				signature.Update(std::as_bytes(std::span<const glm::mat4>(&world, 1)));
				signature.Update(std::as_bytes(std::span<const glm::vec2>(&terrain.Size, 1)));
				signature.Update(std::as_bytes(std::span<const float>(&terrain.HeightScale, 1)));
				draw.ShadowSignature = signature.Digest();
			}
			resources.Draws.push_back(std::move(draw));
		}
		return status;
	}

	void TerrainPass::State::RecordChunks(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, const GraphicsPipeline& pipeline,
		const GraphicsPipeline& holesPipeline, nvrhi::IFramebuffer& framebuffer, nvrhi::IBindingSet& viewSet, RenderPassCounters& counters,
		const std::optional<nvrhi::Rect>& scissor) const
	{
		const nvrhi::Viewport viewport = framebuffer.getFramebufferInfo().getViewport();
		for (const TerrainDraw& draw : resources.Draws)
		{
			const TerrainChunkMeshBuffers* bound = nullptr;
			for (const TerrainChunkDraw& chunk : draw.Chunks)
			{
				const auto found = resources.Meshes.find(chunk.Mesh);
				ENGINE_CORE_ASSERT(found != resources.Meshes.end(), "a prepared chunk's mesh exists until the render ends");
				if (found == resources.Meshes.end())
					continue;
				const TerrainChunkMeshBuffers& mesh = found->second;
				if (&mesh != bound)
				{
					// setGraphicsState also invalidates the push constants, which every draw sets.
					nvrhi::GraphicsState graphics;
					graphics.pipeline = draw.Holes ? holesPipeline.Pipeline : pipeline.Pipeline;
					graphics.framebuffer = &framebuffer;
					if (scissor)
						graphics.viewport.addViewport(viewport).addScissorRect(*scissor);
					else
						graphics.viewport.addViewportAndScissorRect(viewport);
					graphics.bindings = { &viewSet, draw.Set };
					graphics.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mesh.Vertices).setSlot(0).setOffset(0));
					graphics.setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(mesh.Indices).setFormat(nvrhi::Format::R32_UINT).setOffset(0));
					commandList.setGraphicsState(graphics);
					bound = &mesh;
				}
				TerrainDrawConstants constants{};
				constants.ChunkOrigin = chunk.Origin;
				commandList.setPushConstants(&constants, sizeof(constants));
				commandList.drawIndexed(nvrhi::DrawArguments().setVertexCount(mesh.IndexCount));
				++counters.DrawCalls;
				counters.Triangles += mesh.IndexCount / 3;
			}
		}
	}

	void TerrainPass::RecordDepthNormal(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, nvrhi::IFramebuffer& framebuffer, bool picking,
		nvrhi::IBindingSet& viewSet, RenderPassCounters& counters, const std::optional<nvrhi::Rect>& scissor) const
	{
		const State& state = *m_State;
		state.RecordChunks(commandList, resources, picking ? state.Picking : state.Prepass, picking ? state.PickingHoles : state.PrepassHoles, framebuffer, viewSet,
			counters, scissor);
	}

	void TerrainPass::RecordForward(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, nvrhi::IFramebuffer& framebuffer,
		nvrhi::IBindingSet& forwardSet, RenderPassCounters& counters, const std::optional<nvrhi::Rect>& scissor) const
	{
		const State& state = *m_State;
		state.RecordChunks(commandList, resources, state.Forward, state.ForwardHoles, framebuffer, forwardSet, counters, scissor);
	}

	Status TerrainPass::WriteShadowOrigins(nvrhi::ICommandList& commandList, TerrainViewResources& resources, std::span<const glm::uvec2> origins) const
	{
		if (origins.empty())
			return {};
		const uint64_t byteSize = origins.size_bytes();
		if (resources.ShadowOrigins == nullptr || resources.ShadowOrigins->getDesc().byteSize < byteSize)
		{
			// Grown to the next power of two of origins, so a view whose chunk count varies does not make one every render.
			uint64_t capacity = 64;
			while (capacity < origins.size())
				capacity *= 2;
			nvrhi::BufferDesc desc;
			desc.byteSize = capacity * sizeof(glm::uvec2);
			desc.structStride = sizeof(glm::uvec2);
			desc.canHaveRawViews = false;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = "SceneRenderer.TerrainShadowOrigins";
			resources.ShadowOrigins = nullptr;
			ENGINE_TRY_ASSIGN(resources.ShadowOrigins, m_State->Device->CreateBuffer(desc));
		}
		commandList.writeBuffer(resources.ShadowOrigins, origins.data(), byteSize);
		return {};
	}

	void TerrainPass::RecordShadowDraws(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, std::span<const TerrainShadowDraw> draws,
		nvrhi::IFramebuffer& framebuffer, const nvrhi::Viewport& viewport, nvrhi::IBindingSet& shadowViewSet, RenderPassCounters& counters) const
	{
		const State& state = *m_State;
		for (const TerrainShadowDraw& draw : draws)
		{
			ENGINE_CORE_ASSERT(draw.Terrain < resources.Draws.size(), "a terrain shadow draw names a prepared terrain");
			const auto found = resources.Meshes.find(draw.Mesh);
			ENGINE_CORE_ASSERT(found != resources.Meshes.end(), "a prepared shadow chunk's mesh exists until the render ends");
			if (draw.Terrain >= resources.Draws.size() || found == resources.Meshes.end() || draw.Count == 0)
				continue;
			const TerrainChunkMeshBuffers& mesh = found->second;
			nvrhi::GraphicsState graphics;
			graphics.pipeline = state.Shadow.Pipeline;
			graphics.framebuffer = &framebuffer;
			graphics.viewport.addViewportAndScissorRect(viewport);
			graphics.bindings = { &shadowViewSet, resources.Draws[draw.Terrain].Set };
			graphics.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mesh.Vertices).setSlot(0).setOffset(0));
			graphics.setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(mesh.Indices).setFormat(nvrhi::Format::R32_UINT).setOffset(0));
			commandList.setGraphicsState(graphics);
			TerrainDrawConstants constants{};
			constants.FirstChunk = draw.First;
			commandList.setPushConstants(&constants, sizeof(constants));
			commandList.drawIndexed(nvrhi::DrawArguments().setVertexCount(mesh.IndexCount).setInstanceCount(draw.Count));
			++counters.DrawCalls;
			counters.Triangles += mesh.IndexCount / 3 * draw.Count;
		}
	}

	void TerrainPass::ReleaseUnused(TerrainViewResources& resources)
	{
		std::erase_if(resources.Meshes, [](const auto& item)
		{
			return !item.second.IsUsed;
		});
		for (auto& [key, mesh] : resources.Meshes)
			mesh.IsUsed = false;
		resources.Bindings.ReleaseUnused();
		// The constant buffers of the terrains this render drew stay for the next one; the others go.
		if (resources.Constants.size() > resources.Draws.size())
			resources.Constants.resize(resources.Draws.size());
		resources.Draws.clear();
	}

}
