#pragma once

#include "Engine/Core/Aabb.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/PipelineFactory.h"
#include "Engine/Renderer/PassBindingCache.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/TerrainLod.h"
#include "Shared/TerrainConstants.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

// The terrain passes (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decisions 13, 22 and 29; Architecture §8.3,
// §8.5): the snapshot's Terrains drawn as LOD chunks (Renderer/TerrainLod.h) by three pipelines of the program Terrain
// (Passes/Terrain.slang): TerrainDepthNormal's prepass and picking prepass, recorded right after the mesh prepass into the
// DepthNormal stage's final targets (SceneDepth written; SceneNormals, SceneVelocity and SceneRoughness, and EntityId when
// picking, in SceneTargetFormats.h's attachment order), so GTAO, SSR and picking see the terrain; and TerrainForward, recorded
// after ForwardOpaque and before the skybox into SceneColor, depth-tested against the prepass without writing, with the mesh
// forward passes' set 0 (the lights, shadows, environment, GTAO and probes) as it is. M59 (Docs/Decisions/0080-m59-decals-
// and-trails.md decision 3F): the prepass's own set 0 also holds the view's clustered decals (b9, t23 to t27, s3), which every
// entry's surface reads, as the forward set does.
//   - Each frame (Prepare; M54: from the Prepare stage, after the mesh draws, so the Shadows stage can draw what it
//     prepared): every snapshot terrain whose heightfield mirrors
//     (GpuResourceCache::GetHeightfield) with a finite world matrix, a positive finite Size and HeightScale, gets its
//     levels from SelectTerrainLods at the camera's position in its local space (the LodBias clamped to [0.25, 4], 1 when not
//     finite), each chunk's neighbours' levels (a missing neighbour as the chunk's own) and the chunks that meet the view
//     (IsOutsideView of the chunk's cells under every height of [0, HeightScale]); its TerrainConstants (MakeTerrainConstants)
//     are written into a constant buffer of the view's, and its set 1 (the constants, the heightfield, the splat map or the
//     White stand-in, and per layer its base colour map or White and its normal map or FlatNormal, through the cache) is
//     made. A terrain without layers draws one white layer (TerrainLayerItem's defaults). M54 (Docs/Decisions/
//     0074-m54-terrain-for-islands.md decision 3D): a terrain whose heightfield has holes (GpuHeightfield::Holes, bound at
//     set 1's t19, the pass's own 1 x 1 hole-free texture otherwise) draws with the TERRAIN_HOLES variants of the three
//     pipelines, which drop the fragments of its hole triangles; a terrain without holes keeps the others and early depth.
//     M54 (decision 3F): up to eight layers, set 1 holding the second splat map (White without one) and layers 4 to 7's maps
//     after layer 3's; a terrain whose first map and SplatMap2 both are set (TerrainFlagSplatMap2) or that has a Triplanar
//     layer is drawn by Terrain.slang's eight-layer surface (layers 4 to 7, side projections on faces steeper than its
//     TriplanarSlope); every other terrain keeps the four-layer surface's arithmetic.
//   - M54 (decision 3E): the shadows. With TerrainPassInputs::Shadows, each terrain with CastShadows lists every chunk, in
//     view or not, at its view level plus its ShadowLodOffset (at most MaxTerrainLod, its neighbours' levels alike, so the
//     stitching holds), with its local box from the chunk's height range (GpuHeightfield::ChunkHeights); ShadowPass culls them
//     per face (ShadowPass::PrepareTerrainFaces) and records each face's draws, one instanced draw per (face, terrain, chunk
//     mesh), with the TerrainShadow pipeline (Passes/TerrainShadow.slang: depth only, cull none, Shadow.slang's bias and
//     pancake, the holes dropped) through RecordShadowDraws, the chunks' origins in the view's chunk-origin buffer
//     (TerrainViewResources::ShadowOrigins, written once a render by WriteShadowOrigins).
//   - The chunk meshes: BuildTerrainChunkMesh of a chunk, less its first sample, is the same for every chunk of one size at
//     one level with one set of coarser neighbours, so the view keeps one vertex buffer (RG16_UINT chunk-local samples) and
//     one index buffer per (cells along X and Z, level, coarser sides) in TerrainViewResources::Meshes, made and uploaded the
//     first time a render draws it and released when a render draws it no more. A chunk draws its key's mesh with its first
//     sample in the push constants (TerrainDrawConstants), each terrain's chunks in their key's order and then row-major.
//   - The prepass writes the camera's motion alone to SceneVelocity (a terrain has no previous world: a moving terrain
//     ghosts under TAA, a kept limit, Backlog §6) and the forward pass's specular inputs to SceneRoughness; a terrain is drawn
//     neither by the Overdraw data view nor by the wireframe's edges, while its prepass occludes them as it occludes
//     everything behind it. The material debug views shade it with TerrainConstants::DebugView.
// Deterministic for a snapshot on a device: the levels, the chunk order and every value written are functions of the
// snapshot. Its GPU objects follow the placement rule (ADR 0029 decision 27): the pipelines and the binding layouts are the
// pass's, created by SceneRendererPipelines::CreatePipelines (place 1); the chunk meshes, the constant buffers and the
// binding sets are a SceneRenderer's TerrainViewResources (place 2; M54: the chunk-origin buffer too), released with its
// state on a device loss and made again by the next render; the heightfields and the layers' textures are the cache's
// mirrors (place 3). Main thread only.

namespace Engine {

	class GpuResourceCache;
	class GraphicsDevice;

	// One chunk mesh of a view's library: the chunk's cells along local X and Z (TerrainChunkCells, or fewer for the last
	// chunks), its level and its coarser sides (bit i for TerrainNeighbourLods' side i: -X, +X, -Z, +Z).
	struct TerrainChunkMeshKey
	{
		uint32_t CellsX = 0;
		uint32_t CellsZ = 0;
		uint32_t Lod = 0;
		uint32_t Stitch = 0;

		std::strong_ordering operator<=>(const TerrainChunkMeshKey&) const = default;
		bool operator==(const TerrainChunkMeshKey&) const = default;
	};

	// A chunk mesh on the GPU: its chunk-local samples (RG16_UINT) and its triangle list (R32_UINT).
	struct TerrainChunkMeshBuffers
	{
		nvrhi::BufferHandle Vertices{};
		nvrhi::BufferHandle Indices{};
		uint32_t IndexCount = 0;
		bool IsUsed = false; // drawn by the current render
	};

	// One chunk the render draws: its mesh and its first sample.
	struct TerrainChunkDraw
	{
		TerrainChunkMeshKey Mesh{};
		glm::uvec2 Origin{ 0 };
	};

	// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3E): one chunk a terrain's shadows may draw: its mesh at its
	// shadow level, its first sample, and its local box (its cells under its samples' height range), which the faces cull.
	struct TerrainShadowChunk
	{
		TerrainChunkMeshKey Mesh{};
		glm::uvec2 Origin{ 0 };
		Aabb Bounds{};
	};

	// M54: one instanced draw of a shadow face's terrain chunks (ShadowPass::PrepareTerrainFaces): Count chunks of the render's
	// terrain Terrain (an index of TerrainViewResources::Draws), all of mesh Mesh, whose first samples are the render's
	// shadow origins [First, First + Count) (TerrainViewResources::ShadowOrigins).
	struct TerrainShadowDraw
	{
		uint32_t Terrain = 0;
		TerrainChunkMeshKey Mesh{};
		uint32_t First = 0;
		uint32_t Count = 0;
	};

	// M54: the shadow chunks of a terrain of `layout` whose chunks' view levels are `lods` (SelectTerrainLods'): every chunk, at
	// its view level plus `shadowLodOffset` (at most MaxTerrainLod, its neighbours' levels alike, so the stitching holds), keyed
	// as TerrainPass::Prepare keys a chunk mesh, with its local box: its cells of `cellSize` under its samples' height range
	// (`chunkHeights`, GpuHeightfield::ChunkHeights; [0, 1] for a chunk it lacks) times `heightScale`, widened against the
	// rounding of the GPU's heights by a ten-thousandth of `heightScale` and at least a tenth of a millimetre; sorted by mesh
	// key, row-major within a key. Pure.
	[[nodiscard]] std::vector<TerrainShadowChunk> MakeTerrainShadowChunks(const TerrainLodLayout& layout, std::span<const uint32_t> lods, uint32_t shadowLodOffset,
		const glm::vec2& cellSize, float heightScale, std::span<const glm::vec2> chunkHeights);

	// One terrain the render draws, prepared by TerrainPass::Prepare.
	struct TerrainDraw
	{
		size_t SnapshotIndex = 0;
		nvrhi::IBindingSet* Set = nullptr; // its set 1, held by TerrainViewResources::Bindings until the next Prepare
		std::vector<TerrainChunkDraw> Chunks{};
		bool Holes = false; // M54: its heightfield has holes, so it draws with the TERRAIN_HOLES pipelines
		// M54 (decision 3E): with TerrainPassInputs::Shadows and the terrain's CastShadows, every chunk at its shadow level, in
		// mesh key order and row-major within a key (none otherwise); the terrain's World; and the M29 signature of what its
		// chunks put into a depth map beyond their meshes and origins: its heightfield's handle and GpuHeightfield::Version,
		// World, Size and HeightScale.
		std::vector<TerrainShadowChunk> ShadowChunks{};
		glm::mat4 World = glm::mat4(1.0f);
		uint64_t ShadowSignature = 0;
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3D; ADR 0060's phase 11 ledger, d54b6d22): the terrain's CastShadows.
		// With TerrainPassInputs::PrecipitationOcclusion a terrain without it lists its ShadowChunks too, which only the
		// precipitation occlusion face draws (ShadowPass::PrepareTerrainFaces). True by default, as a Terrain's.
		bool CastShadows = true;
	};

	// A SceneRenderer's terrain state (place 2; see the file comment): its chunk meshes, its terrains' constant buffers (one
	// per terrain the render draws, grown and kept), their sets, and the render's prepared terrains. M54: ShadowOrigins, the
	// render's shadow chunk origins (a structured buffer of uint2, TerrainShadow's t0 of set 0), grown and kept.
	struct TerrainViewResources
	{
		std::map<TerrainChunkMeshKey, TerrainChunkMeshBuffers> Meshes{};
		std::vector<nvrhi::BufferHandle> Constants{};
		PassBindingCache Bindings{};
		std::vector<TerrainDraw> Draws{};
		nvrhi::BufferHandle ShadowOrigins{};
	};

	// One frame's inputs, borrowed for the call.
	struct TerrainPassInputs
	{
		const RenderSnapshot* Snapshot = nullptr; // never null
		const CameraData* Camera = nullptr;       // the frame's camera, its viewport at the scene resolution; never null
		RenderDebugView DebugView = RenderDebugView::Lit;
		// M54 (decision 3E): the view draws shadow maps, so each terrain with CastShadows lists its shadow chunks (a mirror
		// view's terrains list none: it shades with its view's maps).
		bool Shadows = false;
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3D): the view draws the precipitation occlusion face, which holds
		// every terrain whatever its CastShadows, so every terrain lists its shadow chunks.
		bool PrecipitationOcclusion = false;
	};

	// The constants of `terrain` drawn with a heightfield of `resolution` samples a side in `debugView`
	// (Shared/TerrainConstants.h): its World, its first MaxTerrainShaderLayers layers (one white layer without any) with their
	// tints, the inverse of their Tiling, their Roughness and Metallic, z 1 for the layers whose normal map `twoChannel` flags
	// and w 1 for the layers `normalMaps` flags as having a normal map of their own (bit i for layer i in both; ADR 0067 item
	// 7), CellSize and InverseSize from Size, the flags (ReceiveShadows, `splatMap`, a mirroring World and, M54,
	// TerrainFlagHoles when `holes`: its heightfield has hole samples, and TerrainFlagSplatMap2 when `splatMap2` beside
	// `splatMap`: the second map weighs layers 4 to 7) and PickId; M54 (decision 3F): its Triplanar layers' bits and the cosine
	// of its TriplanarSlope (clamped to [0, 89] degrees, 50 when not finite); M59 (Docs/Decisions/0080-m59-decals-and-trails.md
	// decision 3E): TerrainFlagNoDecals for a terrain that does not ReceiveDecals. Pure.
	[[nodiscard]] TerrainConstants MakeTerrainConstants(const TerrainItem& terrain, uint32_t resolution, RenderDebugView debugView, bool splatMap,
		uint32_t twoChannel, uint32_t normalMaps, bool holes = false, bool splatMap2 = false);

	class TerrainPass
	{
	public:
		// The prepass and the picking prepass (TerrainDepthNormal), and the forward pass (TerrainForward); M54
		// (Docs/Decisions/0074-m54-terrain-for-islands.md decisions 3D and 3E): each with its TERRAIN_HOLES variant, and the
		// shadow casters' pipeline (TerrainShadows).
		static constexpr uint32_t DepthNormalPipelineCount = 4;
		static constexpr uint32_t ForwardPipelineCount = 2;
		static constexpr uint32_t ShadowPipelineCount = 1;
		static constexpr uint32_t PipelineCount = DepthNormalPipelineCount + ForwardPipelineCount + ShadowPipelineCount;

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class TerrainPass;
		};

		// Use Create.
		explicit TerrainPass(ConstructionKey key);
		~TerrainPass();

		TerrainPass(const TerrainPass&) = delete;
		TerrainPass& operator=(const TerrainPass&) = delete;

		// Creates the pipelines (checked against their reflection; M54: each of the three with its TERRAIN_HOLES variant) and
		// their binding layouts: the prepass's set 0 and the terrains' set 1, which both passes share, and for the forward
		// pass's set 0 `forwardViewLayout`, the mesh forward passes' (Private/ForwardPipelines.h), so a forward set of the view
		// serves both; M54: and the 1 x 1 hole-free texture. `device` is a documented
		// back-reference that outlives the pass. Errors: those of PipelineFactory (a Gpu error is an out-of-memory creation,
		// FatalError(OutOfMemory) for a caller at startup, §8.14 item 7).
		[[nodiscard]] static Result<Scope<TerrainPass>> Create(GraphicsDevice& device, PipelineFactory& pipelines, nvrhi::IBindingLayout& forwardViewLayout);

		// The layout descriptions of the three pipelines, the prepass's, the picking prepass's, then the forward pass's, for
		// "Shaders: LayoutsMatchReflection": the prepass's set 0 holds b0 ViewConstants, t5 the DFG LUT, s0 LinearClamp, s2
		// AnisoWrap and the push constants (at the mesh pipelines' slot); the forward pass's set 0 is the mesh forward
		// passes'; set 1 holds b0 TerrainConstants, t0 the heights, t1 the splat map, t2 to t5 layers 0 to 3's base colour maps,
		// t6 to t9 their normal maps and, M54, t10 the second splat map, t11 to t14 layers 4 to 7's base colour maps, t15 to
		// t18 their normal maps and t19 the holes. Then the three TERRAIN_HOLES variants, in the same order, and
		// (M54) the shadow casters' TerrainShadow: its set 0 holds b0 the caster constants (ShadowCasterConstants), t0 the
		// chunk origins and the push constants; its set 1 is the terrains'.
		[[nodiscard]] static std::vector<PipelineLayoutDescription> GetLayoutDescriptions();

		// The pipelines Create made (PipelineCount).
		[[nodiscard]] uint32_t GetPipelineCount() const;
		// The prepass's set-0 layout, which a view's prepass set is made for.
		[[nodiscard]] nvrhi::IBindingLayout& GetPrepassViewLayout() const;
		// M54: the TerrainShadow pipeline's set-0 layout, which MakeShadowViewSetDesc's sets are made for.
		[[nodiscard]] nvrhi::IBindingLayout& GetShadowViewLayout() const;
		// M54: a TerrainShadow set 0: `casterConstants`' range `range` (a ShadowCasterConstants: the view-projection a shadow
		// draw projects with and Shadow.slang's bias, its z the pancake) and the chunk origins `origins`
		// (TerrainViewResources::ShadowOrigins).
		[[nodiscard]] static nvrhi::BindingSetDesc MakeShadowViewSetDesc(nvrhi::IBuffer* casterConstants, const nvrhi::BufferRange& range, nvrhi::IBuffer* origins);

		// Prepares the render's terrains into resources.Draws (see the file comment), recording the new chunk meshes' and the
		// terrains' constants' uploads into `commandList` (open). The first error is returned and the render goes on: a
		// terrain whose values cannot be drawn (a non-finite World, a Size or HeightScale not positive and finite) is left
		// out (InvalidArgument, naming its entity); a buffer or a set that cannot be created leaves out its terrain or chunk
		// (Gpu). Main thread.
		[[nodiscard]] Status Prepare(nvrhi::ICommandList& commandList, GpuResourceCache& cache, TerrainViewResources& resources, const TerrainPassInputs& inputs);

		// Records resources.Draws' chunks into `framebuffer` (the prepass's, or with `picking` the picking prepass's) with the
		// view's prepass set `viewSet` (made for GetPrepassViewLayout), adding their draws and triangles to `counters`. M42
		// (Docs/Decisions/0059-m42-planar-reflections.md decision 3): rasterization limited to `scissor` (a mirror view's glass
		// rectangle), or the whole framebuffer without one; likewise RecordForward.
		void RecordDepthNormal(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, nvrhi::IFramebuffer& framebuffer, bool picking,
			nvrhi::IBindingSet& viewSet, RenderPassCounters& counters, const std::optional<nvrhi::Rect>& scissor = std::nullopt) const;
		// Records resources.Draws' chunks into `framebuffer` (SceneColor with SceneDepth) with the view's forward set
		// `forwardSet` (made for the mesh forward passes' set-0 layout), adding to `counters`.
		void RecordForward(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, nvrhi::IFramebuffer& framebuffer,
			nvrhi::IBindingSet& forwardSet, RenderPassCounters& counters, const std::optional<nvrhi::Rect>& scissor = std::nullopt) const;

		// M54 (decision 3E): writes `origins` (the render's shadow chunk origins, TerrainShadowSet::Origins) into
		// resources.ShadowOrigins through `commandList` (open), made or grown to hold them first; nothing for none. Errors: the
		// buffer's creation (Gpu), the origins then unwritten.
		[[nodiscard]] Status WriteShadowOrigins(nvrhi::ICommandList& commandList, TerrainViewResources& resources, std::span<const glm::uvec2> origins) const;
		// M54: records `draws` (of resources.Draws' terrains, whose origins WriteShadowOrigins wrote) into `framebuffer`, any
		// depth target of the shadows' format, within `viewport`, with the TerrainShadow pipeline and `shadowViewSet` (a set of
		// MakeShadowViewSetDesc), adding their draws and triangles to `counters`.
		void RecordShadowDraws(nvrhi::ICommandList& commandList, const TerrainViewResources& resources, std::span<const TerrainShadowDraw> draws,
			nvrhi::IFramebuffer& framebuffer, const nvrhi::Viewport& viewport, nvrhi::IBindingSet& shadowViewSet, RenderPassCounters& counters) const;

		// Drops the chunk meshes and the sets the last render did not use and forgets its terrains, ending the render.
		static void ReleaseUnused(TerrainViewResources& resources);
	private:
		// The back-reference, the pipelines and the layouts (TerrainPass.cpp).
		struct State;
		Scope<State> m_State;
	};

}
