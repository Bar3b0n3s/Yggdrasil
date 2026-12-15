#include "TestsPCH.h"

#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Mounts/NativeDirectoryMount.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/FramePacer.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/PipelineFactory.h"
#include "Engine/Graphics/ShaderLibrary.h"
#include "Engine/ImGui/ImGuiRenderer.h"
#include "Engine/Renderer/BlitPass.h"
#include "Engine/Renderer/BloomPass.h"
#include "Engine/Renderer/EnvironmentBaker.h"
#include "Engine/Renderer/QuadBatcher.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/TrianglePass.h"
#include "Engine/Renderer/UpscalePass.h"
#include "Shared/BloomConstants.h"
#include "Shared/DecalConstants.h"
#include "Shared/DrawConstants.h"
#include "Shared/InstanceRecord.h"
#include "Shared/EnvironmentBakeConstants.h"
#include "Shared/EnvironmentConstants.h"
#include "Shared/ExposureConstants.h"
#include "Shared/FogConstants.h"
#include "Shared/ImGuiConstants.h"
#include "Shared/MaterialConstants.h"
#include "Shared/ParticleVertex.h"
#include "Shared/PlanarReflectionConstants.h"
#include "Shared/ProbeConstants.h"
#include "Shared/DepthPyramidConstants.h"
#include "Shared/GtaoConstants.h"
#include "Shared/Light2DConstants.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/ShadowCasterConstants.h"
#include "Shared/ShadowProbeConstants.h"
#include "Shared/SkinningConstants.h"
#include "Shared/SsrConstants.h"
#include "Shared/UiMaskConstants.h"
#include "Shared/DepthOfFieldConstants.h"
#include "Shared/Private/SceneDataViewConstants.h"
#include "Shared/Private/SelectionPassConstants.h"
#include "Shared/Private/UpscaleConstants.h"
#include "Shared/QuadVertex.h"
#include "Shared/ShadowConstants.h"
#include "Shared/ShaderLight.h"
#include "Shared/SkyConstants.h"
#include "Shared/SmokeConstants.h"
#include "Shared/TaaConstants.h"
#include "Shared/TerrainConstants.h"
#include "Shared/TextVertex.h"
#include "Shared/TonemapConstants.h"
#include "Shared/ViewConstants.h"
#include "Shared/VolumetricFogConstants.h"
#include "Shared/WaterConstants.h"
#include "Shared/WeatherConstants.h"
#include "Shared/WindConstants.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/MatrixConventionProgram.h"
#include "Support/SkyCopyProgram.h"
#include "Support/SmokeProgram.h"
#include "Support/TonemapCurvesProgram.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <iterator>
#include <map>
#include <set>
#include <utility>
#include <vector>

// The static shader checks of Architecture §15.1 (T0, "Tests --test-suite=Static"): every engine pipeline's binding
// layouts against slangc's reflection, every shared struct's member offsets against the C++ layout, and the compiled
// output of every Shaders.json variant, all without a GPU. They read this configuration's compiled shaders
// (ENGINE_SHADER_DIRECTORY), which building the Tests project produces through the Shaders project. The GPU check of the
// matrix convention (§8.4) completes them.

namespace Engine {

	namespace {

		// A device-less ShaderLibrary over the compiled shaders, on its own VFS.
		class CompiledShaders
		{
		public:
			CompiledShaders()
			{
				Result<Scope<NativeDirectoryMount>> mount =
					NativeDirectoryMount::Create(std::filesystem::path(ENGINE_SHADER_DIRECTORY), MountAccess::ReadOnly);
				REQUIRE_MESSAGE(mount.has_value(), mount.error().ToString());
				REQUIRE(m_Vfs.Mount(ShaderScheme, std::move(*mount)).has_value());
				const Result<VfsPath> root = VfsPath::Create(ShaderScheme, "");
				REQUIRE(root.has_value());
				m_Library = CreateScope<ShaderLibrary>(nullptr, m_Vfs, *root);
			}

			[[nodiscard]] ShaderLibrary& GetLibrary() { return *m_Library; }
		private:
			VirtualFileSystem m_Vfs;
			Scope<ShaderLibrary> m_Library;
		};

	}

	// Every engine pipeline's layout description; a new pass adds its own here. The scene renderer's set includes the passes
	// it owns (SceneRenderer.h) with the R11G11B10 Bloom permutation; the RGBA16 fallback (§8.1) and the environment bake,
	// which no SceneRendererPipelines creates, are added beside it (M8, Docs/Decisions/0013-m8-decisions.md decision 3). M18's
	// QuadBatcher and UpscalePass (Docs/Decisions/0029-m18-contract.md decisions 6 and 10) are listed with their own
	// descriptions; a layout the set's descriptions also return is only checked twice.
	static std::vector<PipelineLayoutDescription> GetEnginePipelineLayouts()
	{
		std::vector<PipelineLayoutDescription> layouts = {
			TrianglePass::GetLayoutDescription(),
			ImGuiRenderer::GetLayoutDescription(),
			BlitPass::GetLayoutDescription(),
			Test::MakeMatrixConventionLayoutDescription(),
			Test::MakeSmokeLayoutDescription("0"),
			Test::MakeSmokeLayoutDescription("1"),
			Test::MakeTonemapCurvesLayoutDescription(),
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): the Sky program's test entries.
			Test::MakeSkyCopyWriteLayoutDescription(),
			Test::MakeSkyCopyReadLayoutDescription(),
		};
		for (std::vector<PipelineLayoutDescription> more : { SceneRendererPipelines::GetLayoutDescriptions(nvrhi::Format::R11G11B10_FLOAT),
				 BloomPass::GetLayoutDescriptions(nvrhi::Format::RGBA16_FLOAT), EnvironmentBaker::GetLayoutDescriptions(), QuadBatcher::GetLayoutDescriptions(),
				 UpscalePass::GetLayoutDescriptions() })
			layouts.insert(layouts.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
		nvrhi::BindingLayoutDesc shadowProbe;
		shadowProbe.visibility = nvrhi::ShaderType::Compute;
		shadowProbe.registerSpaceIsDescriptorSet = true;
		shadowProbe.bindings = {
			nvrhi::BindingLayoutItem::ConstantBuffer(1), nvrhi::BindingLayoutItem::Texture_SRV(1),
			nvrhi::BindingLayoutItem::Texture_SRV(2), nvrhi::BindingLayoutItem::Sampler(1),
			nvrhi::BindingLayoutItem::Texture_UAV(0), nvrhi::BindingLayoutItem::PushConstants(3, sizeof(ShadowProbeConstants))
		};
		layouts.push_back({ .Name = "ShadowProbe", .Program = "ShadowProbe", .Entries = { "CSMain" }, .BindingLayouts = { shadowProbe }, .StorageImages = { { .Set = 0, .Register = 0, .Format = nvrhi::Format::RGBA32_FLOAT } }, .ConstantBuffers = { { .Set = 0, .Register = 1, .ByteSize = sizeof(ShadowConstants) } } });
		return layouts;
	}

	namespace {

		// One member of a shared struct as the C++ compiler lays it out.
		struct SharedField
		{
			std::string Name{};
			size_t Offset = 0;
			size_t Size = 0;
		};

		struct SharedStruct
		{
			std::string Name{};
			size_t Size = 0;
			std::vector<SharedField> Fields{};
			// A variant whose reflection contains the struct.
			std::string Program{};
			std::string Entry{};
			std::vector<ShaderDefine> Permutation{};
		};

	}

	// One SharedField, for ENGINE_TEST_SHARED_FIELD.
	static SharedField MakeSharedField(std::string name, size_t offset, size_t size)
	{
		return { .Name = std::move(name), .Offset = offset, .Size = size };
	}

#define ENGINE_TEST_SHARED_FIELD(type, member) MakeSharedField(#member, offsetof(type, member), sizeof(type::member))

	// Every struct of Resources/Shaders/Shared with the C++ offsets of its members; a new shared struct adds itself here.
	static std::vector<SharedStruct> GetSharedStructs()
	{
		return {
			{ .Name = "DepthPyramidConstants", .Size = sizeof(DepthPyramidConstants), .Fields = {
																						  ENGINE_TEST_SHARED_FIELD(DepthPyramidConstants, SourceSize),
																						  ENGINE_TEST_SHARED_FIELD(DepthPyramidConstants, DestinationSize),
																						  ENGINE_TEST_SHARED_FIELD(DepthPyramidConstants, Near),
																						  ENGINE_TEST_SHARED_FIELD(DepthPyramidConstants, Far),
																						  ENGINE_TEST_SHARED_FIELD(DepthPyramidConstants, ProjectionKind),
																						  ENGINE_TEST_SHARED_FIELD(DepthPyramidConstants, Padding0),
																					  },
				.Program = "DepthPyramid",
				.Entry = "CSLinearize" },
			{ .Name = "GtaoConstants", .Size = sizeof(GtaoConstants), .Fields = {
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, FullSize),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, OutputSize),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, PositionScale),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, Radius),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, Intensity),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, ProjectionKind),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, SliceCount),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, MipCount),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, Axis),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, RadiusScale),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, Padding0),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, Padding1),
																		  ENGINE_TEST_SHARED_FIELD(GtaoConstants, Padding2),
																	  },
				.Program = "Gtao",
				.Entry = "CSMain" },
			// M23 (stream C): the cluster grid, as the LightClusters pass reads it (the forward passes' b3 and the data views' b2
			// hold the same struct).
			{ .Name = "LightClusterConstants", .Size = sizeof(LightClusterConstants), .Fields = {
																						  ENGINE_TEST_SHARED_FIELD(LightClusterConstants, Grid),
																						  ENGINE_TEST_SHARED_FIELD(LightClusterConstants, Slicing),
																						  ENGINE_TEST_SHARED_FIELD(LightClusterConstants, Mode),
																					  },
				.Program = "LightClusters",
				.Entry = "CSMain" },
			// M23 (C23.3, stream C): one Skinning dispatch's push constants.
			{ .Name = "SkinningConstants", .Size = sizeof(SkinningConstants), .Fields = {
																				  ENGINE_TEST_SHARED_FIELD(SkinningConstants, Counts),
																			  },
				.Program = "Skinning",
				.Entry = "CSMain" },
			{ .Name = "ShadowCasterConstants", .Size = sizeof(ShadowCasterConstants), .Fields = {
																						  ENGINE_TEST_SHARED_FIELD(ShadowCasterConstants, ViewProjection),
																						  ENGINE_TEST_SHARED_FIELD(ShadowCasterConstants, Bias),
																						  ENGINE_TEST_SHARED_FIELD(ShadowCasterConstants, OriginCell),
																						  ENGINE_TEST_SHARED_FIELD(ShadowCasterConstants, Padding0),
																					  },
				.Program = "Shadow",
				.Entry = "VSMain",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } } },
			{ .Name = "ShadowProbeConstants", .Size = sizeof(ShadowProbeConstants), .Fields = {
																						ENGINE_TEST_SHARED_FIELD(ShadowProbeConstants, Options),
																						ENGINE_TEST_SHARED_FIELD(ShadowProbeConstants, Parameters),
																					},
				.Program = "ShadowProbe",
				.Entry = "CSMain" },
			{ .Name = "SceneDataViewConstants", .Size = sizeof(SceneDataViewConstants), .Fields = {
																							ENGINE_TEST_SHARED_FIELD(SceneDataViewConstants, Options),
																						},
				.Program = "SceneDataView",
				.Entry = "CSMain" },
			{ .Name = "SelectionMaskConstants", .Size = sizeof(SelectionMaskConstants), .Fields = {
																							ENGINE_TEST_SHARED_FIELD(SelectionMaskConstants, ViewProjection),
																							ENGINE_TEST_SHARED_FIELD(SelectionMaskConstants, FirstInstance),
																							ENGINE_TEST_SHARED_FIELD(SelectionMaskConstants, OriginCellX),
																							ENGINE_TEST_SHARED_FIELD(SelectionMaskConstants, OriginCellY),
																							ENGINE_TEST_SHARED_FIELD(SelectionMaskConstants, OriginCellZ),
																						},
				.Program = "SelectionMask",
				.Entry = "VSMain",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } } },
			{ .Name = "SelectionFilterConstants", .Size = sizeof(SelectionFilterConstants), .Fields = {
																								ENGINE_TEST_SHARED_FIELD(SelectionFilterConstants, Color),
																								ENGINE_TEST_SHARED_FIELD(SelectionFilterConstants, Radius),
																								ENGINE_TEST_SHARED_FIELD(SelectionFilterConstants, Vertical),
																								ENGINE_TEST_SHARED_FIELD(SelectionFilterConstants, Padding),
																							},
				.Program = "SelectionDilate",
				.Entry = "CSDilate" },
			{ .Name = "ShadowConstants", .Size = sizeof(ShadowConstants), .Fields = {
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, CascadeViewProjection),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, CascadeSplits),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, CascadeBlendStarts),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, CascadeTexelWorldSizes),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, CascadeDepthRanges),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, Spots),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, Directional),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, Counts),
																			  ENGINE_TEST_SHARED_FIELD(ShadowConstants, Points),
																		  },
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } } },
			{ .Name = "PointShadowConstants", .Size = sizeof(PointShadowConstants), .Fields = {
																						ENGINE_TEST_SHARED_FIELD(PointShadowConstants, PositionRange),
																						ENGINE_TEST_SHARED_FIELD(PointShadowConstants, DepthSoftness),
																						ENGINE_TEST_SHARED_FIELD(PointShadowConstants, Bias),
																						ENGINE_TEST_SHARED_FIELD(PointShadowConstants, Indices),
																					},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } } },
			{ .Name = "SpotShadowConstants", .Size = sizeof(SpotShadowConstants), .Fields = {
																					  ENGINE_TEST_SHARED_FIELD(SpotShadowConstants, ViewProjection),
																					  ENGINE_TEST_SHARED_FIELD(SpotShadowConstants, UvScaleBias),
																					  ENGINE_TEST_SHARED_FIELD(SpotShadowConstants, DepthSoftness),
																					  ENGINE_TEST_SHARED_FIELD(SpotShadowConstants, Bias),
																					  ENGINE_TEST_SHARED_FIELD(SpotShadowConstants, Indices),
																				  },
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } } },

			{
				.Name = "ViewConstants",
				.Size = sizeof(ViewConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ViewConstants, View),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, Projection),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, ViewProjection),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, InverseProjection),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, InverseViewProjection),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, CameraPosition),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, ProjectionKind),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, OrthoHalfExtents),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, Near),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, Far),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, ViewportSize),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, InverseViewportSize),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, TanHalfFovY),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, AspectRatio),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, Exposure),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, LightCount),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, OriginCellX),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, OriginCellY),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, OriginCellZ),
					// M26 (Docs/Decisions/0037-m26-contract.md decisions 11 and 17, stream X-C): the temporal inputs.
					ENGINE_TEST_SHARED_FIELD(ViewConstants, PreviousViewProjection),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, Jitter),
					// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the mirror views' members.
					ENGINE_TEST_SHARED_FIELD(ViewConstants, ReflectionView),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, Padding5),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, ClipPlane),
					ENGINE_TEST_SHARED_FIELD(ViewConstants, CascadeDepthPlane),
				},
				.Program = "Triangle",
				.Entry = "VSMain",
			},
			{
				.Name = "ImGuiConstants",
				.Size = sizeof(ImGuiConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ImGuiConstants, Scale),
					ENGINE_TEST_SHARED_FIELD(ImGuiConstants, Translate),
				},
				.Program = "ImGui",
				.Entry = "VSMain",
			},
			{
				.Name = "TonemapConstants",
				.Size = sizeof(TonemapConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(TonemapConstants, Tonemapper),
					ENGINE_TEST_SHARED_FIELD(TonemapConstants, Flags),
					ENGINE_TEST_SHARED_FIELD(TonemapConstants, BloomIntensity),
					ENGINE_TEST_SHARED_FIELD(TonemapConstants, LutIntensity),
					ENGINE_TEST_SHARED_FIELD(TonemapConstants, LutScale),
					ENGINE_TEST_SHARED_FIELD(TonemapConstants, LutOffset),
					ENGINE_TEST_SHARED_FIELD(TonemapConstants, Vignette), // M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3G)
				},
				.Program = "Tonemap",
				.Entry = "CSMain",
			},
			// M26 (R-AEX, stream X-A): the Exposure program's push constants and its adapted exposure, which the Tonemap pass
			// reads too (t8).
			{
				.Name = "ExposureConstants",
				.Size = sizeof(ExposureConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, ImageSize),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, InverseImageSize),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, Flags),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, BloomIntensity),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, MinEV),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, MaxEV),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, SpeedUp),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, SpeedDown),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, DeltaTime),
					ENGINE_TEST_SHARED_FIELD(ExposureConstants, Padding0),
				},
				.Program = "Exposure",
				.Entry = "CSAdapt",
			},
			// M26 (Docs/Decisions/0037-m26-contract.md decision 17, stream X-C): the Taa pass's push constants.
			{
				.Name = "TaaConstants",
				.Size = sizeof(TaaConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(TaaConstants, ImageSize),
					ENGINE_TEST_SHARED_FIELD(TaaConstants, InverseImageSize),
					ENGINE_TEST_SHARED_FIELD(TaaConstants, Feedback),
					ENGINE_TEST_SHARED_FIELD(TaaConstants, Flags),
					ENGINE_TEST_SHARED_FIELD(TaaConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(TaaConstants, Padding1),
				},
				.Program = "Taa",
				.Entry = "CSMain",
			},
			{
				.Name = "ExposureState",
				.Size = sizeof(ExposureState),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ExposureState, AdaptedEV),
					ENGINE_TEST_SHARED_FIELD(ExposureState, Multiplier),
					ENGINE_TEST_SHARED_FIELD(ExposureState, TargetEV),
					ENGINE_TEST_SHARED_FIELD(ExposureState, Padding0),
				},
				.Program = "Tonemap",
				.Entry = "CSMain",
			},
			// M26 (R-SSR, stream X-D): the Ssr program's push constants, which its trace and its composite share.
			{
				.Name = "SsrConstants",
				.Size = sizeof(SsrConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(SsrConstants, ImageSize),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, InverseImageSize),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, MaxDistance),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, Thickness),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, MaxRoughness),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, Intensity),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, PyramidLevels),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, HalfResolution),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, Padding1),
					ENGINE_TEST_SHARED_FIELD(SsrConstants, Padding2),
				},
				.Program = "Ssr",
				.Entry = "CSTrace",
			},
			// M26 (C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 22, stream T-C): the terrain passes' constants and
			// push constants.
			{
				.Name = "TerrainConstants",
				.Size = sizeof(TerrainConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, World),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, LayerTints),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, LayerSurfaces),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, CellSize),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, HeightScale),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, Resolution),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, InverseSize),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, LayerCount),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, Flags),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, PickId),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, DebugView),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, TriplanarLayers),
					ENGINE_TEST_SHARED_FIELD(TerrainConstants, TriplanarSlope),
				},
				.Program = "Terrain",
				.Entry = "PSForward",
				.Permutation = { { .Key = "TERRAIN_HOLES", .Value = "0" } },
			},
			{
				.Name = "TerrainDrawConstants",
				.Size = sizeof(TerrainDrawConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(TerrainDrawConstants, ChunkOrigin),
					ENGINE_TEST_SHARED_FIELD(TerrainDrawConstants, FirstChunk),
					ENGINE_TEST_SHARED_FIELD(TerrainDrawConstants, Padding1),
				},
				.Program = "Terrain",
				.Entry = "VSForward",
				.Permutation = { { .Key = "TERRAIN_HOLES", .Value = "0" } },
			},
			{
				.Name = "BloomConstants",
				.Size = sizeof(BloomConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(BloomConstants, SourceTexelSize),
					ENGINE_TEST_SHARED_FIELD(BloomConstants, DestinationTexelSize),
					ENGINE_TEST_SHARED_FIELD(BloomConstants, DestinationSize),
					ENGINE_TEST_SHARED_FIELD(BloomConstants, Scale),
					ENGINE_TEST_SHARED_FIELD(BloomConstants, Padding0),
				},
				.Program = "Bloom",
				.Entry = "CSUpsample",
				.Permutation = { { .Key = "BLOOM_RGBA16", .Value = "0" } },
			},
			{
				.Name = "EnvironmentBakeConstants",
				.Size = sizeof(EnvironmentBakeConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, FaceSize),
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, SourceFaceSize),
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, SourceWidth),
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, SampleCount),
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, Alpha),
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, SourceTexelSolidAngle),
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, SourceMaxLod),
					ENGINE_TEST_SHARED_FIELD(EnvironmentBakeConstants, GroupCount),
				},
				.Program = "EnvironmentBake",
				.Entry = "CSPrefilterSpecular",
			},
			{
				.Name = "DrawConstants",
				.Size = sizeof(DrawConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(DrawConstants, FirstInstance),
					ENGINE_TEST_SHARED_FIELD(DrawConstants, Flags),
					ENGINE_TEST_SHARED_FIELD(DrawConstants, WindResponse),
					ENGINE_TEST_SHARED_FIELD(DrawConstants, Padding1),
				},
				.Program = "Scene",
				.Entry = "VSMain",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				// M23 (R-INST): the element of the Instances structured buffer (std430), which every mesh program's vertex
				// shader reads; M31 (Docs/Decisions/0046-m31-material-parameters.md decision 4): with the material parameters
				// its fragment shaders read.
				.Name = "InstanceRecord",
				.Size = sizeof(InstanceRecord),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, World),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, PreviousWorld),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, EntityId),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, Flags),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, Opacity),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, DissolveAmount),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, Tint),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, DissolveEdgeWidth),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, Emissive),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, DissolveNoiseScale),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, DissolveEdge),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, PlanarReflectionSlot),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, UVOffset),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, LodFade),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, WindResponse),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, Cell),
					ENGINE_TEST_SHARED_FIELD(InstanceRecord, Reserved),
				},
				.Program = "Scene",
				.Entry = "VSMain",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				.Name = "EnvironmentConstants",
				.Size = sizeof(EnvironmentConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, IrradianceSH9),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, AmbientColor),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, Intensity),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, RotationSin),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, RotationCos),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, SpecularMaxLod),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, SkyboxLod),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, HasEnvironment),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, Padding1),
					ENGINE_TEST_SHARED_FIELD(EnvironmentConstants, Padding2),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 5): b5 of the forward passes, the view's fog. M64
			// (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): the two padding words are VolumeDistance and VolumeSlices.
			{
				.Name = "FogConstants",
				.Size = sizeof(FogConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(FogConstants, Color),
					ENGINE_TEST_SHARED_FIELD(FogConstants, Density),
					ENGINE_TEST_SHARED_FIELD(FogConstants, CameraPosition),
					ENGINE_TEST_SHARED_FIELD(FogConstants, StartDistance),
					ENGINE_TEST_SHARED_FIELD(FogConstants, ViewForward),
					ENGINE_TEST_SHARED_FIELD(FogConstants, MaxOpacity),
					ENGINE_TEST_SHARED_FIELD(FogConstants, SunDirection),
					ENGINE_TEST_SHARED_FIELD(FogConstants, SunGlowExponent),
					ENGINE_TEST_SHARED_FIELD(FogConstants, SunColor),
					ENGINE_TEST_SHARED_FIELD(FogConstants, HeightDensity),
					ENGINE_TEST_SHARED_FIELD(FogConstants, HeightFalloff),
					ENGINE_TEST_SHARED_FIELD(FogConstants, BaseHeight),
					ENGINE_TEST_SHARED_FIELD(FogConstants, Enabled),
					ENGINE_TEST_SHARED_FIELD(FogConstants, FogSkybox),
					ENGINE_TEST_SHARED_FIELD(FogConstants, Orthographic),
					ENGINE_TEST_SHARED_FIELD(FogConstants, SkyTint),
					ENGINE_TEST_SHARED_FIELD(FogConstants, VolumeDistance),
					ENGINE_TEST_SHARED_FIELD(FogConstants, VolumeSlices),
					ENGINE_TEST_SHARED_FIELD(FogConstants, ClearColor),
					ENGINE_TEST_SHARED_FIELD(FogConstants, SkyIsClearColor),
					ENGINE_TEST_SHARED_FIELD(FogConstants, Horizon),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): b7 of the forward passes, the view's planar
			// reflections, and the mip chain's push constants.
			{
				.Name = "PlanarReflectionConstants",
				.Size = sizeof(PlanarReflectionConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionConstants, ViewProjections),
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionConstants, MipCounts),
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionConstants, Heights),
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionConstants, SsrMaxRoughness),
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionConstants, Count),
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionConstants, Padding1),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				.Name = "PlanarReflectionMipConstants",
				.Size = sizeof(PlanarReflectionMipConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionMipConstants, SourceSize),
					ENGINE_TEST_SHARED_FIELD(PlanarReflectionMipConstants, DestinationSize),
				},
				.Program = "PlanarReflection",
				.Entry = "CSDownsample",
			},
			// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 16; stream Q-B): b4 of the forward passes.
			{
				.Name = "ProbeConstants",
				.Size = sizeof(ProbeConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ProbeConstants, Volumes),
					ENGINE_TEST_SHARED_FIELD(ProbeConstants, Reflections),
					ENGINE_TEST_SHARED_FIELD(ProbeConstants, Counts),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				.Name = "ProbeVolumeConstants",
				.Size = sizeof(ProbeVolumeConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ProbeVolumeConstants, WorldToLocal),
					ENGINE_TEST_SHARED_FIELD(ProbeVolumeConstants, HalfSize),
					ENGINE_TEST_SHARED_FIELD(ProbeVolumeConstants, AxisScale),
					ENGINE_TEST_SHARED_FIELD(ProbeVolumeConstants, Probes),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				.Name = "ProbeReflectionConstants",
				.Size = sizeof(ProbeReflectionConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ProbeReflectionConstants, WorldToLocal),
					ENGINE_TEST_SHARED_FIELD(ProbeReflectionConstants, LocalToWorld),
					ENGINE_TEST_SHARED_FIELD(ProbeReflectionConstants, HalfSize),
					ENGINE_TEST_SHARED_FIELD(ProbeReflectionConstants, AxisScale),
					ENGINE_TEST_SHARED_FIELD(ProbeReflectionConstants, Lookup),
					ENGINE_TEST_SHARED_FIELD(ProbeReflectionConstants, Indices),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				.Name = "MaterialConstants",
				.Size = sizeof(MaterialConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, BaseColor),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, Emissive),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, Metallic),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, Roughness),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, NormalScale),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, OcclusionStrength),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, AlphaCutoff),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, UVScale),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, UVOffset),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, AlphaMode),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, Flags),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(MaterialConstants, Padding1),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "1" } },
			},
			{
				// The element of the Lights structured buffer (std430; its reflected size is the end of its last member).
				.Name = "ShaderLight",
				.Size = sizeof(ShaderLight),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ShaderLight, Position),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, Type),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, Direction),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, InverseRangeSquared),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, Radiance),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, SourceRadius),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, SpotCosOuter),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, SpotCosInner),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, ShadowSlot),
					ENGINE_TEST_SHARED_FIELD(ShaderLight, Padding1),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				.Name = "QuadConstants",
				.Size = sizeof(QuadConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(QuadConstants, Transform),
					ENGINE_TEST_SHARED_FIELD(QuadConstants, HasNormalMap),
					ENGINE_TEST_SHARED_FIELD(QuadConstants, NormalMapTwoChannel),
					ENGINE_TEST_SHARED_FIELD(QuadConstants, FogMode),
					ENGINE_TEST_SHARED_FIELD(QuadConstants, Padding1),
				},
				.Program = "Quad",
				.Entry = "VSMain",
			},
			{
				// M21 (C21.2): the Lights2D program's push constants.
				.Name = "Light2DConstants",
				.Size = sizeof(Light2DConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(Light2DConstants, ViewProjection),
					ENGINE_TEST_SHARED_FIELD(Light2DConstants, PositionRadius),
					ENGINE_TEST_SHARED_FIELD(Light2DConstants, RadianceFalloff),
					ENGINE_TEST_SHARED_FIELD(Light2DConstants, Height),
					ENGINE_TEST_SHARED_FIELD(Light2DConstants, Type),
					ENGINE_TEST_SHARED_FIELD(Light2DConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(Light2DConstants, Padding1),
				},
				.Program = "Lights2D",
				.Entry = "PSMain",
			},
			{
				// M25's friction F01 (Docs/Decisions/0036-m25-tetris-pixel-art.md): the Text program's push constants.
				.Name = "TextConstants",
				.Size = sizeof(TextConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(TextConstants, Spread),
					ENGINE_TEST_SHARED_FIELD(TextConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(TextConstants, Padding1),
					ENGINE_TEST_SHARED_FIELD(TextConstants, Padding2),
				},
				.Program = "Text",
				.Entry = "PSMain",
			},
			{
				.Name = "UpscaleConstants",
				.Size = sizeof(UpscaleConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(UpscaleConstants, Mapping),
				},
				.Program = "Upscale",
				.Entry = "PSColor",
			},
			{
				.Name = "SmokeConstants",
				.Size = sizeof(SmokeConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(SmokeConstants, ElementCount),
					ENGINE_TEST_SHARED_FIELD(SmokeConstants, Scale),
					ENGINE_TEST_SHARED_FIELD(SmokeConstants, Reserved0),
					ENGINE_TEST_SHARED_FIELD(SmokeConstants, Reserved1),
				},
				.Program = "Smoke",
				.Entry = "CSMain",
				.Permutation = { { .Key = "SMOKE_SATURATE", .Value = "0" } },
			},
			{
				// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the element of a view's InstanceIndices structured
				// buffer (t22), which a static draw's vertex shader reads (Common/Instances.slang); first of phase 8's structs.
				.Name = "InstanceIndex",
				.Size = sizeof(InstanceIndex),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(InstanceIndex, Record),
					ENGINE_TEST_SHARED_FIELD(InstanceIndex, Reserved),
				},
				.Program = "Scene",
				.Entry = "VSMain",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger: after M43's InstanceIndex):
			// the sky's per-view constants.
			{
				.Name = "SkyConstants",
				.Size = sizeof(SkyConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(SkyConstants, RayleighScattering),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, BottomRadius),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, OzoneAbsorption),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, TopRadius),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, GroundAlbedo),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, MieScattering),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, MieExtinction),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, MieAsymmetry),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, CameraAltitude),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, Intensity),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, SunDirection),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, SunCosRadius),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, SunIlluminance),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, SunDiscRadiance),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, MoonDirection),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, MoonCosRadius),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, MoonIlluminance),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, MoonFraction),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, StarFrame0),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, StarFrame1),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, StarFrame2),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, Stars),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, Overcast),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, CloudCoverage),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, CloudHeight),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, CloudOffset),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, HasMoon),
					ENGINE_TEST_SHARED_FIELD(SkyConstants, Padding0),
				},
				.Program = "Sky",
				.Entry = "CSTestCopyWrite",
			},
			// M45 (W45.2): the sky's computes' push constants.
			{
				.Name = "SkyDispatchConstants",
				.Size = sizeof(SkyDispatchConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(SkyDispatchConstants, CloudOffset),
					ENGINE_TEST_SHARED_FIELD(SkyDispatchConstants, Altitude),
					ENGINE_TEST_SHARED_FIELD(SkyDispatchConstants, Face),
					ENGINE_TEST_SHARED_FIELD(SkyDispatchConstants, Count),
					ENGINE_TEST_SHARED_FIELD(SkyDispatchConstants, Mode),
					ENGINE_TEST_SHARED_FIELD(SkyDispatchConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(SkyDispatchConstants, Padding1),
				},
				.Program = "Sky",
				.Entry = "CSSkyCube",
			},
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3G): b8 of every mesh layout.
			{
				.Name = "WindConstants",
				.Size = sizeof(WindConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(WindConstants, Direction),
					ENGINE_TEST_SHARED_FIELD(WindConstants, Strength),
					ENGINE_TEST_SHARED_FIELD(WindConstants, GustStrength),
					ENGINE_TEST_SHARED_FIELD(WindConstants, Turbulence),
					ENGINE_TEST_SHARED_FIELD(WindConstants, InverseGustWavelength),
					ENGINE_TEST_SHARED_FIELD(WindConstants, GustPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, HalfGustPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, BranchPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, FlutterPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(WindConstants, Padding1),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousDirection),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousStrength),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousGustStrength),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousTurbulence),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousInverseGustWavelength),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousGustPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousHalfGustPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousBranchPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, PreviousFlutterPhase),
					ENGINE_TEST_SHARED_FIELD(WindConstants, Padding2),
					ENGINE_TEST_SHARED_FIELD(WindConstants, Padding3),
				},
				.Program = "Scene",
				.Entry = "VSMain",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			// M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: last): the Water pass's records (set 1's t0, a
			// structured buffer) and its per-draw push constants.
			{
				.Name = "WaterRecord",
				.Size = sizeof(WaterRecord),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(WaterRecord, PreviousFromCurrent),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Waves),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, WavePhases),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Origin),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, CameraOffset),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, FrameOrigin),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, AxisX),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, HalfExtents),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Depth),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Headroom),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, BaseHeight),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, WaveCount),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, WaterCount),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Flags),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, ShallowColor),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, DeepColor),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Look),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Detail),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Underwater),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, PickId),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, PlanarSlot),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Padding0),
					ENGINE_TEST_SHARED_FIELD(WaterRecord, Padding1),
				},
				.Program = "Water",
				.Entry = "VSSurface",
			},
			{
				.Name = "WaterDrawConstants",
				.Size = sizeof(WaterDrawConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(WaterDrawConstants, LevelOrigin),
					ENGINE_TEST_SHARED_FIELD(WaterDrawConstants, CellSize),
					ENGINE_TEST_SHARED_FIELD(WaterDrawConstants, Water),
				},
				.Program = "Water",
				.Entry = "VSSurface",
			},
			// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F): the masked UI pipelines' constants, read by both
			// programs' masked entries (the Quad program's at b2).
			{
				.Name = "UiMaskConstants",
				.Size = sizeof(UiMaskConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, MaskX),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, MaskY),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, CanvasX),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, CanvasY),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, ClipRect),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, ImageRect),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, Shape),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, Padding1),
					ENGINE_TEST_SHARED_FIELD(UiMaskConstants, Padding2),
				},
				.Program = "Quad",
				.Entry = "PSLdrMasked",
			},
			// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3F): the DepthOfField pass's constants, read by its three entries.
			{
				.Name = "DepthOfFieldConstants",
				.Size = sizeof(DepthOfFieldConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, ImageSize),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, InverseImageSize),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, HalfSize),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, InverseHalfSize),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, Near),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, FocusDistance),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, CocScale),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, MaxRadius),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, TapCount),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, Padding1),
					ENGINE_TEST_SHARED_FIELD(DepthOfFieldConstants, Padding2),
				},
				.Program = "DepthOfField",
				.Entry = "CSGather",
			},
			// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; ADR 0060's phase-11 ledger: after M60's): the view's
			// clustered decals: its constants and bounds, read by the Decals pass's CSClusters, and its records, read by the mesh
			// surface functions (Common/Decals.slang).
			{
				.Name = "DecalConstants",
				.Size = sizeof(DecalConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(DecalConstants, Grid),
					ENGINE_TEST_SHARED_FIELD(DecalConstants, Slicing),
					ENGINE_TEST_SHARED_FIELD(DecalConstants, Counts),
				},
				.Program = "Decals",
				.Entry = "CSClusters",
			},
			{
				.Name = "DecalRecord",
				.Size = sizeof(DecalRecord),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(DecalRecord, WorldToBox),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, Axis),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, Opacity),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, Fades),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, EmissiveFactor),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, Layer),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, Affect),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, NormalScale),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, AlphaCutoff),
					ENGINE_TEST_SHARED_FIELD(DecalRecord, Padding),
				},
				.Program = "Scene",
				.Entry = "PSForward",
				.Permutation = { { .Key = "ALPHA_MASK", .Value = "0" } },
			},
			{
				.Name = "DecalBounds",
				.Size = sizeof(DecalBounds),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(DecalBounds, Sphere),
					ENGINE_TEST_SHARED_FIELD(DecalBounds, BoxMin),
					ENGINE_TEST_SHARED_FIELD(DecalBounds, BoxMax),
				},
				.Program = "Decals",
				.Entry = "CSClusters",
			},
			// M61 (Docs/Decisions/0082-m61-weather.md decision 3F; ADR 0060's phase 11 ledger: after M58's, M60's and M59's at the
			// merge): the view's weather, b10 of the forward set, and the Precipitation program's push constants.
			{
				.Name = "WeatherConstants",
				.Size = sizeof(WeatherConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, OcclusionViewProjection),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, OcclusionInverseViewProjection),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, FallDirection),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, FallSpeed),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, BoxMin),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, Area),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, FallOffset),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, DropLength),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, CameraFold),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, DropWidth),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, PreviousFallDelta),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, SplashSize),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, Color),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, DropCount),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, SplashCount),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, Seed),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, Precipitation),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, SplashPhase),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, SplashCycle),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, SwayPhase),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, PreviousSwayPhase),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, Wetness),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, OceanHeight),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, Flags),
					ENGINE_TEST_SHARED_FIELD(WeatherConstants, OcclusionBias),
				},
				.Program = "Precipitation",
				.Entry = "VSMain",
			},
			{
				.Name = "PrecipitationDrawConstants",
				.Size = sizeof(PrecipitationDrawConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(PrecipitationDrawConstants, Splashes),
					ENGINE_TEST_SHARED_FIELD(PrecipitationDrawConstants, Velocity),
					ENGINE_TEST_SHARED_FIELD(PrecipitationDrawConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(PrecipitationDrawConstants, Padding1),
				},
				.Program = "Precipitation",
				.Entry = "VSMain",
			},
			// M61 (decision 3C): the lit particles' push constants, the Particles program's PARTICLE_LIT permutation.
			{
				.Name = "ParticleLitConstants",
				.Size = sizeof(ParticleLitConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(ParticleLitConstants, Anisotropy),
					ENGINE_TEST_SHARED_FIELD(ParticleLitConstants, Padding0),
					ENGINE_TEST_SHARED_FIELD(ParticleLitConstants, Padding1),
					ENGINE_TEST_SHARED_FIELD(ParticleLitConstants, Padding2),
				},
				.Program = "Particles",
				.Entry = "VSLit",
				.Permutation = { { .Key = "PARTICLE_LIT", .Value = "1" } },
			},
			// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3F): b11 of the VolumetricFog program, the volume's grid and
			// medium; M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3F): and its history's words.
			{
				.Name = "VolumetricFogConstants",
				.Size = sizeof(VolumetricFogConstants),
				.Fields = {
					ENGINE_TEST_SHARED_FIELD(VolumetricFogConstants, Grid),
					ENGINE_TEST_SHARED_FIELD(VolumetricFogConstants, Slicing),
					ENGINE_TEST_SHARED_FIELD(VolumetricFogConstants, Medium),
					ENGINE_TEST_SHARED_FIELD(VolumetricFogConstants, Temporal),
					ENGINE_TEST_SHARED_FIELD(VolumetricFogConstants, Previous),
					ENGINE_TEST_SHARED_FIELD(VolumetricFogConstants, PreviousViewProjection),
				},
				.Program = "VolumetricFog",
				.Entry = "CSMain",
			},
		};
	}

#undef ENGINE_TEST_SHARED_FIELD

	TEST_SUITE("Static")
	{
		TEST_CASE("Shaders: LayoutsMatchReflection")
		{
			CompiledShaders shaders;
			std::set<std::string> covered;
			for (const PipelineLayoutDescription& description : GetEnginePipelineLayouts())
			{
				CAPTURE(description.Name);
				const Status valid = ValidatePipelineLayout(description, shaders.GetLibrary());
				CHECK_MESSAGE(valid.has_value(), (valid.has_value() ? std::string() : valid.error().ToString()));
				covered.insert(description.Program);
			}

			// Every program of Shaders.json has a pipeline whose layout is checked.
			const Result<std::string> manifest = FileSystem::ReadText(std::filesystem::path(ENGINE_REPO_ROOT) / "Resources/Shaders/Shaders.json");
			REQUIRE_MESSAGE(manifest.has_value(), manifest.error().ToString());
			const Result<Json> document = JsonReader::Parse(*manifest);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			const Result<JsonReader> programs = JsonReader(*document).GetMember("Programs");
			REQUIRE(programs.has_value());
			const Result<size_t> count = programs->GetArraySize();
			REQUIRE(count.has_value());
			for (size_t index = 0; index < *count; ++index)
			{
				const Result<JsonReader> program = programs->GetElement(index);
				REQUIRE(program.has_value());
				const Result<std::string> name = program->ReadMember<std::string>("Name");
				REQUIRE(name.has_value());
				CHECK_MESSAGE(covered.contains(*name), "program '" << *name << "' has no layout description in GetEnginePipelineLayouts");
			}

			// A layout that disagrees with the reflection is caught: the Triangle layout without its constant buffer.
			PipelineLayoutDescription broken = TrianglePass::GetLayoutDescription();
			REQUIRE_FALSE(broken.BindingLayouts.empty());
			broken.BindingLayouts[0].bindings.clear();
			const Status mismatch = ValidatePipelineLayout(broken, shaders.GetLibrary());
			REQUIRE_FALSE(mismatch.has_value());
			CHECK(mismatch.error().GetCode() == ErrorCode::Validation);
			CHECK(mismatch.error().ToString().contains("View"));
		}

		TEST_CASE("Shaders: RW texture image formats match the C++ formats")
		{
			// §8.4: every RWTexture declares its storage format with [vk::image_format], and the reflection check compares it
			// with the format the C++ pass creates (PipelineLayoutDescription::StorageImages). Beyond the per-pipeline check of
			// "Shaders: LayoutsMatchReflection", this pins down which formats the M8 passes write as storage images, both
			// Bloom permutations included: LdrColor RGBA8 (tonemap, FXAA), the bloom chain in R11G11B10 or its RGBA16 fallback
			// (§8.1), the environment bake's RGBA16 cubes, the DFG LUT's RG16 and M26's SsrColor
			// RGBA16 (stream X-D).
			CompiledShaders shaders;
			std::map<std::string, std::set<nvrhi::Format>> formatsByProgram;
			for (const PipelineLayoutDescription& description : GetEnginePipelineLayouts())
			{
				CAPTURE(description.Name);
				const Status valid = ValidatePipelineLayout(description, shaders.GetLibrary());
				CHECK_MESSAGE(valid.has_value(), (valid.has_value() ? std::string() : valid.error().ToString()));
				for (const StorageImageFormat& image : description.StorageImages)
					formatsByProgram[description.Program].insert(image.Format);
			}
			const std::vector<std::pair<std::string, nvrhi::Format>> expected = {
				{ "Tonemap", nvrhi::Format::RGBA8_UNORM },
				{ "Fxaa", nvrhi::Format::RGBA8_UNORM },
				{ "Bloom", nvrhi::Format::R11G11B10_FLOAT },
				{ "Bloom", nvrhi::Format::RGBA16_FLOAT },
				{ "EnvironmentBake", nvrhi::Format::RGBA16_FLOAT },
				{ "BrdfLut", nvrhi::Format::RG16_FLOAT },
				{ "Ssr", nvrhi::Format::RGBA16_FLOAT },
				{ "DepthOfField", nvrhi::Format::RGBA16_FLOAT }, // M60: its half images and composite
			};
			for (const auto& [program, format] : expected)
			{
				CAPTURE(program);
				CAPTURE(std::string(nvrhi::getFormatInfo(format).name));
				CHECK(formatsByProgram[program].contains(format));
			}
		}

		TEST_CASE("Shaders: SharedStructsMatchReflection")
		{
			CompiledShaders shaders;
			for (const SharedStruct& shared : GetSharedStructs())
			{
				CAPTURE(shared.Name);
				const Result<const ShaderReflection*> reflection =
					shaders.GetLibrary().GetReflection(shared.Program, shared.Entry, shared.Permutation);
				REQUIRE_MESSAGE(reflection.has_value(), reflection.error().ToString());
				const ShaderStruct* reflected = (*reflection)->FindStruct(shared.Name);
				REQUIRE_MESSAGE(reflected != nullptr, "the reflection of " << shared.Program << "/" << shared.Entry << " has no struct " << shared.Name);
				CHECK(reflected->Size == shared.Size);
				REQUIRE(reflected->Fields.size() == shared.Fields.size());
				for (size_t index = 0; index < shared.Fields.size(); ++index)
				{
					CAPTURE(shared.Fields[index].Name);
					CHECK(reflected->Fields[index].Name == shared.Fields[index].Name);
					CHECK(reflected->Fields[index].Offset == shared.Fields[index].Offset);
					CHECK(reflected->Fields[index].Size == shared.Fields[index].Size);
				}
			}
		}

		TEST_CASE("Shaders: every Shaders.json variant was compiled and passed spirv-val")
		{
			// CompileShaders.py runs spirv-val on every output and writes the stamp only after every program of a complete
			// run compiled and validated (§8.12), so a stamp of this configuration proves the whole manifest is spirv-val
			// clean; each variant then has its .spv and .refl.json.
			const std::filesystem::path directory(ENGINE_SHADER_DIRECTORY);
			const Result<std::string> stamp = FileSystem::ReadText(directory / ".stamp");
			REQUIRE_MESSAGE(stamp.has_value(), stamp.error().ToString());
			const Result<Json> document = JsonReader::Parse(*stamp);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			const Result<std::string> configuration = JsonReader(*document).ReadMember<std::string>("Configuration");
			REQUIRE(configuration.has_value());
#if defined(ENGINE_DEBUG)
			CHECK(*configuration == "Debug");
#else
			CHECK(*configuration == "Release");
#endif
			const std::array<std::string_view, 17> variants = {
				"Blit/VSMain",
				"Blit/PSMain",
				"BrdfLut/CSMain",
				"ImGui/VSMain",
				"ImGui/PSMain",
				"MatrixConvention/CSMain",
				"Scene/VSMain.ALPHA_MASK-0",
				"Scene/VSMain.ALPHA_MASK-1",
				"Scene/PSPrepass.ALPHA_MASK-0",
				"Scene/PSPrepass.ALPHA_MASK-1",
				"Scene/PSForward.ALPHA_MASK-0",
				"Scene/PSForward.ALPHA_MASK-1",
				"Triangle/VSMain",
				"Triangle/PSMain",
				"Smoke/CSMain.SMOKE_SATURATE-0",
				"Smoke/CSMain.SMOKE_SATURATE-1",
				"Tonemap/CSMain",
			};
			for (const std::string_view variant : variants)
			{
				CAPTURE(std::string(variant));
				CHECK(FileSystem::Exists(directory / std::format("{}.spv", variant)));
				CHECK(FileSystem::Exists(directory / std::format("{}.refl.json", variant)));
			}
		}

		TEST_CASE("Shaders: matrix convention transforms known vectors" * doctest::test_suite(Test::GpuSuite))
		{
			// §8.4: glm's column-major matrices, uploaded through a shared struct (ViewConstants::ViewProjection) and compiled
			// with -matrix-layout-column-major, give mul(M, v) == M * v. A matrix with sixteen distinct entries tells M * v
			// from the transposed product, and the small integers keep every product exact.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Result<ComputePipeline> pipeline = gpu.GetPipelines().CreateComputePipeline({ .Layout = Test::MakeMatrixConventionLayoutDescription() });
			REQUIRE_MESSAGE(pipeline.has_value(), pipeline.error().ToString());

			ViewConstants constants{};
			constants.ViewProjection = glm::mat4(glm::vec4(1.0f, 2.0f, 3.0f, 4.0f), glm::vec4(5.0f, 6.0f, 7.0f, 8.0f),
				glm::vec4(9.0f, 10.0f, 11.0f, 12.0f), glm::vec4(13.0f, 14.0f, 15.0f, 16.0f));
			const std::array<glm::vec4, 6> vectors = {
				glm::vec4(1.0f, 0.0f, 0.0f, 0.0f),
				glm::vec4(0.0f, 1.0f, 0.0f, 0.0f),
				glm::vec4(0.0f, 0.0f, 1.0f, 0.0f),
				glm::vec4(0.0f, 0.0f, 0.0f, 1.0f),
				glm::vec4(1.0f, 2.0f, 3.0f, 1.0f),
				glm::vec4(-0.5f, 0.25f, 2.0f, 1.0f),
			};
			const size_t byteSize = sizeof(vectors);

			nvrhi::BufferDesc constantsDesc;
			constantsDesc.byteSize = sizeof(ViewConstants);
			constantsDesc.isConstantBuffer = true;
			constantsDesc.initialState = nvrhi::ResourceStates::ConstantBuffer;
			constantsDesc.keepInitialState = true;
			constantsDesc.debugName = "MatrixConvention.View";
			Result<nvrhi::BufferHandle> constantBuffer = device.CreateBuffer(constantsDesc);
			REQUIRE_MESSAGE(constantBuffer.has_value(), constantBuffer.error().ToString());

			nvrhi::BufferDesc vectorsDesc;
			vectorsDesc.byteSize = byteSize;
			vectorsDesc.structStride = sizeof(glm::vec4);
			vectorsDesc.canHaveUAVs = true;
			vectorsDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
			vectorsDesc.keepInitialState = true;
			vectorsDesc.debugName = "MatrixConvention.Vectors";
			Result<nvrhi::BufferHandle> vectorBuffer = device.CreateBuffer(vectorsDesc);
			REQUIRE_MESSAGE(vectorBuffer.has_value(), vectorBuffer.error().ToString());

			nvrhi::BufferDesc readbackDesc;
			readbackDesc.byteSize = byteSize;
			readbackDesc.cpuAccess = nvrhi::CpuAccessMode::Read;
			readbackDesc.initialState = nvrhi::ResourceStates::CopyDest;
			readbackDesc.keepInitialState = true;
			readbackDesc.debugName = "MatrixConvention.Readback";
			Result<nvrhi::BufferHandle> readbackBuffer = device.CreateBuffer(readbackDesc);
			REQUIRE_MESSAGE(readbackBuffer.has_value(), readbackBuffer.error().ToString());

			nvrhi::BindingSetDesc bindings;
			bindings.bindings = {
				nvrhi::BindingSetItem::ConstantBuffer(0, *constantBuffer),
				nvrhi::BindingSetItem::StructuredBuffer_UAV(0, *vectorBuffer),
			};
			REQUIRE(pipeline->BindingLayouts.size() == 1);
			Result<nvrhi::BindingSetHandle> bindingSet = device.CreateBindingSet(bindings, *pipeline->BindingLayouts[0]);
			REQUIRE_MESSAGE(bindingSet.has_value(), bindingSet.error().ToString());

			Result<nvrhi::CommandListHandle> commandList = device.CreateCommandList();
			REQUIRE_MESSAGE(commandList.has_value(), commandList.error().ToString());
			(*commandList)->open();
			(*commandList)->writeBuffer(*constantBuffer, &constants, sizeof(constants));
			(*commandList)->writeBuffer(*vectorBuffer, vectors.data(), byteSize);
			nvrhi::ComputeState state;
			state.pipeline = pipeline->Pipeline;
			state.bindings = { *bindingSet };
			(*commandList)->setComputeState(state);
			(*commandList)->dispatch(1);
			(*commandList)->copyBuffer(*readbackBuffer, 0, *vectorBuffer, 0, byteSize);
			(*commandList)->close();
			WaitForSubmission(device, device.ExecuteCommandList(**commandList), "the matrix-convention test");

			const void* mapped = device.GetNvrhiDevice()->mapBuffer(*readbackBuffer, nvrhi::CpuAccessMode::Read);
			REQUIRE(mapped != nullptr);
			std::array<glm::vec4, 6> transformed{};
			std::memcpy(transformed.data(), mapped, byteSize);
			device.GetNvrhiDevice()->unmapBuffer(*readbackBuffer);
			for (size_t index = 0; index < vectors.size(); ++index)
			{
				CAPTURE(index);
				const glm::vec4 expected = constants.ViewProjection * vectors[index];
				for (glm::length_t component = 0; component < 4; ++component)
				{
					CAPTURE(component);
					CHECK(transformed[index][component] == expected[component]);
				}
			}
		}
	}

}
