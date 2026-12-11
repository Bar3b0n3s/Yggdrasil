#pragma once

#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Asset/MeshData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/AsyncPicker.h"
#include "Engine/Renderer/BloomPass.h"
#include "Engine/Renderer/BrdfLut.h"
#include "Engine/Renderer/DecalPass.h"
#include "Engine/Renderer/DecalPrepare.h"
#include "Engine/Renderer/DebugRenderer.h"
#include "Engine/Renderer/DepthOfFieldPass.h"
#include "Engine/Renderer/DepthPyramidPass.h"
#include "Engine/Renderer/ExposurePass.h"
#include "Engine/Renderer/FxaaPass.h"
#include "Engine/Renderer/GtaoPass.h"
#include "Engine/Renderer/LightClusterPass.h"
#include "Engine/Renderer/LightClusters.h"
#include "Engine/Renderer/Lights2DPass.h"
#include "Engine/Renderer/MeshWind.h"
#include "Engine/Renderer/ParticlePass.h"
#include "Engine/Renderer/PassBindingCache.h"
#include "Engine/Renderer/PlanarReflectionPass.h"
#include "Engine/Renderer/PlanarReflections.h"
#include "Engine/Renderer/PointShadowMaps.h"
#include "Engine/Renderer/PrecipitationPass.h"
#include "Engine/Renderer/Private/ForwardPipelines.h"
#include "Engine/Renderer/Private/MaterialBindingCache.h"
#include "Engine/Renderer/Private/ProbeShading.h"
#include "Engine/Renderer/Private/TilemapDrawCache.h"
#include "Engine/Renderer/QuadBatcher.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticDraws.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SelectionPass.h"
#include "Engine/Renderer/ShadowCascades.h"
#include "Engine/Renderer/ShadowPass.h"
#include "Engine/Renderer/SkinningPass.h"
#include "Engine/Renderer/SkyLighting.h"
#include "Engine/Renderer/SkyPass.h"
#include "Engine/Renderer/SkyboxPass.h"
#include "Engine/Renderer/SpotShadowAtlas.h"
#include "Engine/Renderer/SsrPass.h"
#include "Engine/Renderer/TaaPass.h"
#include "Engine/Renderer/TerrainPass.h"
#include "Engine/Renderer/TextRenderer.h"
#include "Engine/Renderer/TextureViews.h"
#include "Engine/Renderer/TonemapPass.h"
#include "Engine/Renderer/UpscalePass.h"
#include "Engine/Renderer/VolumetricFog.h"
#include "Engine/Renderer/VolumetricFogPass.h"
#include "Engine/Renderer/WaterPass.h"
#include "Engine/Renderer/Weather.h"
#include "Shared/DecalConstants.h"
#include "Shared/EnvironmentConstants.h"
#include "Shared/FogConstants.h"
#include "Shared/InstanceRecord.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/PlanarReflectionConstants.h"
#include "Shared/ShaderLight.h"
#include "Shared/ShadowConstants.h"
#include "Shared/ViewConstants.h"
#include "Shared/WeatherConstants.h"
#include "Shared/WindConstants.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	struct SpriteSheetData;

	namespace Detail {

		// One submesh draw of the frame, resolved by pass 1.
		struct SceneRendererDraw
		{
			nvrhi::IBuffer* VertexBuffer = nullptr; // held by the GpuResourceCache for the render
			// M23 (C23.1, C-MESH2; Docs/Decisions/0034-m23-contract.md decision 9): vertex binding 1, the mesh's attribute stream
			// or the cache's shared default stream (GpuMesh::AttributeBuffer), a function of the mesh; held by the cache.
			nvrhi::IBuffer* AttributeBuffer = nullptr;
			nvrhi::IBuffer* IndexBuffer = nullptr;
			uint32_t IndexOffset = 0;
			uint32_t IndexCount = 0;
			nvrhi::IBindingSet* Material = nullptr; // held by the renderer's material cache for the render
			uint32_t ForwardVariant = 0;
			uint32_t PrepassVariant = 0; // opaque draws only
			// M23 (C23.1, R-INST; Docs/Decisions/0034-m23-contract.md decision 2): the draw's instance record (its world matrix,
			// pick id and draw flags) at index Instance of the view's Instances buffer, and the instanced draw it belongs to: a
			// draw that starts one has Batch, the number of its draws (itself and the next Batch - 1 draws of its list, whose
			// records follow its own); the others have 0. Set by the Prepare stage after sorting (GroupMeshInstances, or 1 for
			// every draw without instancing).
			uint32_t Instance = 0;
			uint32_t Batch = 1;
			// M23 (C23.3, Docs/Decisions/0034-m23-contract.md decision 27; stream C): 0 when VertexBuffer is the mesh's own
			// vertices; for a deformed item's draw, the VertexStream of its SceneRendererDeformedMesh, whose Vertices it binds
			// (MeshInstanceKey::VertexStream, so a deformed draw never shares an instanced draw with another item's).
			uint32_t VertexStream = 0;
			// M26 (C26.1, R-TAA-VEL; Docs/Decisions/0037-m26-contract.md decision 11; stream X-C): a deformed item's draw's
			// previous positions (its SceneRendererDeformedMesh's PreviousPositions, held by the renderer for the render), which
			// the prepass variants bind as vertex binding 2 (Utils::PreviousPositionSlot); null for every other draw, which
			// binds VertexBuffer there instead (ForwardPipelines.h).
			nvrhi::IBuffer* PreviousPositions = nullptr;
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decisions 3E and 3G): the mesh's wind stream
			// (GpuMesh::WindBuffer, held by the cache for the render), vertex binding 3 of every mesh pipeline; the draw's level
			// (its index range is that level's) and signed fade (InstanceRecord::LodFade); and, for a draw whose material has wind
			// in a scene with a Wind, its record's WindResponse (Renderer/MeshWind.h) with DrawFlagWind.
			nvrhi::IBuffer* WindBuffer = nullptr;
			uint32_t Lod = 0;
			float LodFade = 0.0f;
			bool Wind = false;
			uint32_t WindResponse = 0;
			// Sort keys (§8.3 pass 1).
			AssetHandle MaterialHandle{};
			AssetHandle Mesh{};
			UUID Entity{};
			uint32_t Submesh = 0;
			size_t SnapshotIndex = 0;
			float ViewDepth = 0.0f; // transparent draws: the view depth of the submesh bounds' centre
			// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the bounds the draw was culled by (its submesh's,
			// or a deformed item's deformed bounds) in the item's local space, whose rectangle on screen ranks a planar
			// reflection's glass.
			Aabb Bounds{};
			// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the static instances the draw stands for, 0 for a
			// dynamic draw. A static draw reads its records from the static set's (GpuResourceCache::GetStaticRecordBuffer)
			// through the view's InstanceIndices (DrawConstantsStaticInstances): Instance is its first entry there. An opaque
			// static draw stands for every instance of its key (RenderStaticDrawKey) the view sees, so it is one indexed draw of
			// that many instances; a transparent one for one instance (1), and the runs of adjacent transparent static draws of
			// one key batch as the dynamic draws do (Batch). Its Entity is its item's (a transparent draw's) or invalid (an
			// opaque draw's, which stands for several), and its SnapshotIndex is unused.
			uint32_t StaticInstances = 0;
		};

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the MeshInstanceKey::VertexStream of a static draw, which
		// no dynamic draw has (0 is a mesh's own vertices, a deformed item's count up from 1), so GroupMeshInstances never
		// batches a static draw with a dynamic one.
		inline constexpr uint32_t StaticVertexStream = std::numeric_limits<uint32_t>::max();

		// M43: what the static draws of one key of the camera's passes draw with (RenderStaticDrawKey: the forward variant, the
		// material, the mesh and the submesh): its mesh's buffers and submesh range, its prepass variant (Opaque and Mask
		// keys) and whether it is a Blend key, resolved when a cell holding it is prepared (SceneRenderer::State::StaticKeys).
		struct SceneRendererStaticKey
		{
			RenderStaticDrawKey Key{};
			nvrhi::BufferHandle VertexBuffer{};
			nvrhi::BufferHandle AttributeBuffer{};
			nvrhi::BufferHandle IndexBuffer{};
			uint32_t IndexOffset = 0;
			uint32_t IndexCount = 0;
			uint32_t PrepassVariant = 0;
			bool Blend = false;
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3E and its W46.4 record): the mesh's wind
			// stream (GpuMesh::WindBuffer, vertex binding 3), and whether the key's material has wind, with its WindResponse: a
			// static record serves every submesh of its item, so the key's draws carry the response (DrawConstantsWind) in a
			// render whose snapshot has a Wind.
			nvrhi::BufferHandle WindBuffer{};
			bool Wind = false;
			uint32_t WindResponse = 0;
		};

		// M46 (W46.4): a SceneRendererStaticDraw's key at a level where its submesh has no indices (it draws nothing there).
		inline constexpr uint32_t NoStaticDrawKey = std::numeric_limits<uint32_t>::max();

		// M43: one submesh draw of a prepared static cell's item: its keys (into StaticKeys) and its submesh's local bounds
		// (GpuSubmesh::Bounds, which cover every level). M46 (W46.4): its key at each level of its mesh, Levels of them (Keys[0]
		// level 0's), unfaded and while the level fades (FadeKeys: SelectMeshAlphaMode's variants for a fading draw, the Mask
		// variants for an Opaque material), NoStaticDrawKey where the submesh has no indices at the level.
		struct SceneRendererStaticDraw
		{
			std::array<uint32_t, MaxMeshLods> Keys{};
			std::array<uint32_t, MaxMeshLods> FadeKeys{};
			uint32_t Levels = 1;
			uint32_t Submesh = 0;
			Aabb Bounds{};
		};

		// M43: one item of a prepared static cell: its world matrix, whether it is finite (a non-finite one draws nothing and
		// is the render's error, as a dynamic item's), and its draws (Draws[FirstDraw, FirstDraw + DrawCount)). M46 (W46.4):
		// whether its mesh's buffers exist (Drawable: what the dynamic path measures, culls by distance and counts), and what
		// chooses its levels in a view (SelectViewMeshLod: its mesh's switch sizes, LodCount of them, its mesh's level 0 bounds
		// and its RenderDistance resolved against its mesh's own (M49: ResolveMeshDrawDistance, by PrepareStaticCell)).
		struct SceneRendererStaticItem
		{
			glm::mat4 World = glm::mat4(1.0f);
			uint32_t FirstDraw = 0;
			uint32_t DrawCount = 0;
			bool Finite = true;
			bool Drawable = false;
			std::array<float, MaxMeshLods - 1> LodScreenSizes{};
			uint32_t LodCount = 0;
			Aabb MeshBounds{};
			MeshDrawDistance Distance{};
		};

		// M43: a mirror a prepared cell depends on: a mesh's GpuMesh at its Version with its vertex buffer (held, so the
		// comparison cannot meet a reused address), or a material's GpuMaterial::Generation.
		struct SceneRendererStaticAsset
		{
			AssetHandle Handle{};
			uint64_t Version = 0;
			nvrhi::BufferHandle Vertices{};
		};

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): one static cell prepared for this renderer, keyed by the
		// cell object it holds (RenderStaticSet.h: cell versions are unique only within one scene's set) and the mirrors it
		// was prepared from: its items' camera draws and shadow casters, its box (the world box of its draws' moved bounds,
		// inflated by InflateStaticCellBox; Unbounded when a draw's bounds are empty, which no view culls) and its casters'
		// (CasterBox, CastersUnbounded), its submesh draws (what a view that culls the cell adds to CulledSubmeshes), its
		// distinct materials (R-MATSET's Keep for a culled cell), its items' entities sorted (the selection's lookup), and
		// the first item whose world matrix is not finite. Prepared when its cell first reaches the renderer and again when
		// a mirror it depends on changed; released by the first render whose set does not hold it.
		struct SceneRendererStaticCell
		{
			Ref<const RenderStaticCell> Cell{};
			std::vector<SceneRendererStaticItem> Items{};
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3E, W46.4): its drawable items, those of
			// them with a CullDistance, the largest CullDistance of its drawable items (infinite when one has none) and the box of
			// their level spheres' centres (MeshLod.h's ComputeMeshLodSphere), so a view whose camera is beyond that distance from
			// every centre culls the cell's items by distance before it looks at them.
			uint32_t DrawableItems = 0;
			uint32_t DistanceItems = 0;
			float MaxCullDistance = 0.0f;
			Aabb Centres{};
			std::vector<SceneRendererStaticDraw> Draws{};
			std::vector<StaticShadowCaster> Casters{};
			Aabb Box{};
			bool Unbounded = false;
			Aabb CasterBox{};
			bool CastersUnbounded = false;
			uint32_t SubmeshCount = 0;
			std::vector<AssetHandle> Materials{};
			std::vector<SceneRendererStaticAsset> Meshes{};
			std::vector<SceneRendererStaticAsset> MaterialGenerations{};
			std::vector<std::pair<UUID, uint32_t>> Entities{};
			std::optional<UUID> NonFinite{};
			bool Used = false; // the render being prepared holds it
		};

		// M43: a cell of the render's static set: its preparation and its first record in the static record buffer. M49
		// (Docs/Decisions/0068-m49-scatter.md decision 3F): Foliage marks a cell of a FoliageItem's (Renderer/RenderFoliage.h),
		// which the selection never copies and the static counters never count (the foliage counters do).
		struct SceneRendererStaticCellRef
		{
			const SceneRendererStaticCell* Prepared = nullptr;
			uint32_t FirstRecord = 0;
			bool Foliage = false;
		};

		// A material of the frame, resolved once per render: its set, or null when its draws are skipped.
		struct SceneRendererMaterial
		{
			nvrhi::IBindingSet* Set = nullptr;
			Engine::AlphaMode Mode = Engine::AlphaMode::Opaque; // the type is spelled Engine:: (GCC's "changes meaning")
			bool DoubleSided = false;
			MaterialWind Wind{}; // M46 (decision 3G): the material's wind block (GpuMaterial::Wind)
		};

		// M23 (C23.3, C-SKEL, C-MORPH; Docs/Decisions/0034-m23-contract.md decision 27; stream C): one deformed item's GPU
		// state, kept by its SceneRenderer across renders (the placement rule's place 2, SceneRenderer::State::DeformedMeshes),
		// keyed by the item's Entity and Mesh, which is how its previous positions survive from one render to the next: each
		// deformed item of a snapshot carries its own Entity (render extraction gives every item its entity, and a snapshot
		// built by hand gives each deformed item one, as the tests do), so two deformed items never share an entry (two items
		// of one key in one snapshot take two entries, in snapshot order), and each entry's VertexStream keeps its draws out of
		// every other item's instanced draw (each has its own pose). The Prepare stage acquires it (AcquireDeformedMesh) when
		// one of the item's draws survives culling, creating it at the item's first deformation and growing its buffers with
		// the mesh's vertex and joint counts; the Deform stage writes it each render that draws the item; one that a render
		// did not use is released at that render's end (with ReleaseUnusedBindings), so an item that leaves the view deforms
		// afresh, its previous positions its new ones, when it returns. A device loss's release drops every entry with the
		// state.
		struct SceneRendererDeformedMesh
		{
			UUID Entity{};
			AssetHandle Mesh{};
			uint64_t MeshVersion = 0;                // the GpuMesh's Version it was made for; another version deforms afresh
			nvrhi::BufferHandle Vertices{};          // SkinningPass::GetVerticesDesc: the deformed vertices, vertex binding 0 of its draws
			nvrhi::BufferHandle PreviousPositions{}; // SkinningPass::GetPreviousPositionsDesc: the last render's deformed positions
			nvrhi::BufferHandle Palette{};           // SkinningPass::GetPaletteDesc: the item's JointPalette
			nvrhi::BufferHandle MorphWeights{};      // SkinningPass::GetMorphWeightsDesc: the item's MorphWeights
			uint32_t VertexStream = 0;               // never 0: SceneRendererDraw::VertexStream of its draws, unique per renderer
			uint64_t LastRender = 0;                 // the render that last deformed it
			bool Deformed = false;                   // a deformation was recorded since its creation (otherwise FirstDeform)
			size_t SnapshotIndex = 0;                // the item of the LastRender's snapshot it deforms (SceneRenderer::State::ItemDeforms)
		};

		// M23 (C23.3, decision 27; stream C): how one snapshot item is drawn this render, resolved once by the Prepare stage
		// from its mesh's GPU mirror (SceneRenderer::State::ResolveItemDeform) by MeshDrawItem's rule: deformed when the mesh
		// has a skin that JointPalette covers, or morph targets with a resolved weight that is not 0. It holds what the Deform
		// stage dispatches with, so the mirror may change meanwhile, and is dropped at the render's end.
		struct SceneRendererItemDeform
		{
			bool Resolved = false;
			bool Deformed = false;
			// The item's deformation cannot be drawn this render (a palette matrix or morph weight that is not finite, its
			// buffers' creation failed, or its dispatch failed): none of its draws is recorded, and the error is the render's.
			bool Skipped = false;
			std::optional<size_t> Entry{}; // its DeformedMeshes entry, once acquired this render
			Aabb Bounds{};                 // ComputeDeformedBounds in the item's local space, which culls its draws
			std::vector<float> Weights{};  // ResolveMorphWeights against the mesh's defaults, MorphTargetCount of them
			nvrhi::BufferHandle SourceVertices{};
			nvrhi::BufferHandle Skin{};
			nvrhi::BufferHandle Morphs{};
			uint64_t MeshVersion = 0;
			uint32_t VertexCount = 0;
			uint32_t SkinJointCount = 0; // the mesh's when JointPalette covers its skin, else 0 (no skinning)
			uint32_t MorphTargetCount = 0;
		};

		// Which mesh pass RecordMeshPass records.
		enum class SceneRendererMeshPass : uint8_t
		{
			Prepass,
			ForwardOpaque,
			ForwardTransparent,
			Picking,
			Overdraw
		};

		// The size-dependent targets of a renderer.
		struct SceneRendererTargets
		{
			uint32_t Width = 0;
			uint32_t Height = 0;
			nvrhi::TextureHandle SceneDepth{};
			nvrhi::TextureHandle SceneNormals{};
			// M26 (C26.1, R-TAA-VEL, R-SSR-IN; Docs/Decisions/0037-m26-contract.md decision 14; stream X-C): the prepass's motion
			// vectors and SSR's specular inputs (SceneTargetFormats.h), attachments of PrepassFramebuffer and
			// PickingFramebuffer after SceneNormals (and EntityId), cleared to zero by RecordViewSetup.
			nvrhi::TextureHandle SceneVelocity{};
			nvrhi::TextureHandle SceneRoughness{};
			nvrhi::TextureHandle SceneColor{};
			std::array<nvrhi::TextureHandle, 2> Ldr{}; // LdrColor and its FXAA ping-pong partner
			nvrhi::TextureHandle EntityId{};
			nvrhi::TextureHandle ViewDepth{};
			nvrhi::TextureHandle Occlusion{};
			nvrhi::TextureHandle AoScratch{};
			nvrhi::TextureHandle Cascades{};
			nvrhi::TextureHandle SpotAtlas{};
			std::vector<nvrhi::FramebufferHandle> CascadeFramebuffers{}; // ShadowPass::CreateFramebuffers(Cascades)
			nvrhi::FramebufferHandle SpotAtlasFramebuffer{};
			// M23 (C23.1, Docs/Decisions/0034-m23-contract.md decision 3; stream B): the PointShadowMaps cube array (6 x
			// MaxPointShadowLights layers of GetPointShadowFaceSize texels, the Shadows declaration's depth format), created
			// while a point light is planned, and one framebuffer per face layer.
			nvrhi::TextureHandle PointShadowMaps{};
			std::vector<nvrhi::FramebufferHandle> PointShadowFramebuffers{};
			// M29 (Docs/Decisions/0044-m29-light-limits.md decision 2): the PointShadowMapsHalf cube array (6 x
			// MaxHalfPointShadowLights layers of GetPointShadowHalfFaceSize texels), created while a Half-tier light is planned,
			// and one framebuffer per face layer.
			nvrhi::TextureHandle PointShadowMapsHalf{};
			std::vector<nvrhi::FramebufferHandle> PointShadowHalfFramebuffers{};
			nvrhi::TextureHandle SelectionMask{};
			nvrhi::TextureHandle SelectionScratch{};
			nvrhi::TextureHandle Overdraw{};
			nvrhi::FramebufferHandle PickingFramebuffer{};
			nvrhi::FramebufferHandle OverdrawFramebuffer{};
			nvrhi::TextureHandle Bloom{}; // BloomPass::GetChainDesc
			nvrhi::FramebufferHandle PrepassFramebuffer{};
			nvrhi::FramebufferHandle ForwardFramebuffer{};
			// M33 (Docs/Decisions/0048-m33-particle-look.md decision 4): the Particles pass's targets, SceneColor alone and
			// SceneVelocity alone (no depth attachment: the particles read SceneDepth as a texture).
			nvrhi::FramebufferHandle ParticleColorFramebuffer{};
			nvrhi::FramebufferHandle ParticleVelocityFramebuffer{};
			// M61 (Docs/Decisions/0082-m61-weather.md decision 3D): the Precipitation pass's motion target, SceneVelocity with
			// SceneDepth (tested, not written); its colour pipeline draws into ForwardFramebuffer.
			nvrhi::FramebufferHandle PrecipitationVelocityFramebuffer{};
			std::array<nvrhi::FramebufferHandle, 2> OverlayFramebuffers{}; // each LDR target with SceneDepth (tested, not written)
			// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 22): the Lights2D pass's targets, created by the first
			// render that draws a lit 2D item (SceneRenderer::State::EnsureLights2DTargets) and kept like the other lazily
			// created targets until the size changes.
			nvrhi::TextureHandle Lights2DNormals{};                // Lights2DNormalsFormat
			nvrhi::TextureHandle Lights2DLight{};                  // Lights2DLightFormat
			nvrhi::FramebufferHandle Lights2DNormalsFramebuffer{}; // Lights2DNormals with SceneDepth (tested, not written)
			nvrhi::FramebufferHandle Lights2DLightFramebuffer{};   // Lights2DLight alone
			// M26 (C26.1, R-TAA; Docs/Decisions/0037-m26-contract.md decisions 17 and 29; stream X-C): TAA's history, the
			// declaration's TaaHistory (TaaPass::GetHistoryDesc), two images the Taa pass ping-pongs between (it reads the
			// previous resolved image from one and writes the new one into the other), created by the first render with TAA at
			// this size and kept like the other lazily created targets (the placement rule's place 2); SceneRenderer::State's
			// TaaHistoryValid says which one holds the view's history.
			std::array<nvrhi::TextureHandle, 2> TaaHistory{};
			// M26 (C26.1, R-SSR; Docs/Decisions/0037-m26-contract.md decisions 18 and 29, stream X-D): SSR's traced reflections
			// (SsrPass::GetTargetDesc) and the composite's framebuffer (SceneColor alone, SsrPass::GetCompositeFramebufferInfo),
			// created by the first render with SSR (SceneRenderer::State::EnsureSsrTargets) and kept like the other lazily created
			// targets until the size changes or a device loss's release drops them.
			nvrhi::TextureHandle SsrColor{};
			nvrhi::FramebufferHandle SsrFramebuffer{};
			// M47 (Docs/Decisions/0065-m47-water.md decision 3 and the W47.2 record): the Water pass's copy of SceneColor
			// (WaterRefraction, SceneColorFormat, from the pool) and the surfaces' framebuffers (SceneColor, SceneNormals,
			// SceneVelocity and SceneRoughness with SceneDepth, and the picking one with EntityId after them), created by the first
			// render that draws water (SceneRenderer::State::EnsureWaterTargets) and dropped by the first that draws none.
			nvrhi::TextureHandle WaterRefraction{};
			nvrhi::FramebufferHandle WaterFramebuffer{};
			nvrhi::FramebufferHandle WaterPickingFramebuffer{};
			// W47.3: the Underwater pass's framebuffer, SceneColor alone, created by the first render it records in and dropped
			// with the water's.
			nvrhi::FramebufferHandle UnderwaterFramebuffer{};
			// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3F): the DepthOfField pass's targets, the declaration's
			// DepthOfFieldHalf (DepthOfFieldPass::GetHalfDesc: the prefiltered image, the far field and the near field) and
			// DepthOfFieldColor (GetColorDesc, the composite it copies into SceneColor), from the pool, created by the first
			// render with depth of field at this size (SceneRenderer::State::EnsureDepthOfFieldTargets) and kept while each
			// render applies it; a render without depth of field gives them back to the pool (RecordDepthOfField), as do a size
			// change, ReleaseTargets and a device loss's release.
			std::array<nvrhi::TextureHandle, 3> DepthOfFieldHalf{};
			nvrhi::TextureHandle DepthOfFieldColor{};
		};

		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 13): one timing slot's SSR area readback: the copy of the arguments
		// buffer (SsrPass::GetAreaReadbackDesc) a render that recorded SSR in the slot made, created on its first use, and what the
		// slot's last submitted render recorded (OnSubmitted sets it from SceneRenderer::State's PendingSsrArea).
		struct SceneRendererSsrAreaSlot
		{
			nvrhi::BufferHandle Readback{};
			uint64_t FrameIndex = 0;
			bool Submitted = false; // a render used the slot since its last collection
			bool Recorded = false;  // that render copied its arguments into Readback
		};

		// M18 (C18.1, Docs/Decisions/0029-m18-contract.md decision 6): the output stage's per-view objects at the renderer's
		// (view) size, owned by stream F (SceneRendererOutput.cpp) and created only while the output mapping is not the
		// identity; at the identity the editor overlays draw into the scene's LDR target with SceneDepth, as before.
		struct SceneRendererOutputTargets
		{
			uint32_t Width = 0;
			uint32_t Height = 0;
			nvrhi::TextureHandle Color{};                  // OutputColor: LdrColorFormat (UpscalePass::GetColorFramebufferInfo)
			nvrhi::TextureHandle Depth{};                  // OutputDepth: SceneDepthFormat, created when an editor overlay needs depth
			nvrhi::FramebufferHandle ColorFramebuffer{};   // Color alone: UpscalePassInputs::Color
			nvrhi::FramebufferHandle DepthFramebuffer{};   // Depth alone: UpscalePassInputs::Depth
			nvrhi::FramebufferHandle OverlayFramebuffer{}; // Color with Depth: the EditorOverlay stage's target
			// The ViewConstants of the editor overlays: the overlay camera's (SceneRendererOutput.cpp: the scene camera whose
			// projection maps the scene's clip volume onto the upscaled scene rectangle, Scale times the scene size, of the
			// view-size viewport), so lines and labels keep their pixel sizes at the view's resolution.
			nvrhi::BufferHandle OverlayViewConstants{};
			// The 1 x 1 LdrColorFormat texel the letterbox repaint clears to the letterbox colour and upscales over the
			// letterbox bars after the editor overlays (UpscalePass::RecordLetterbox), created with OverlayViewConstants.
			nvrhi::TextureHandle LetterboxTexel{};
			// Stream F: the selection outline's mask and dilation scratch at the view size (SelectionPass::GetMaskDesc), created
			// when a selection is drawn; the EditorOverlay stage draws the outline at the view's resolution.
			nvrhi::TextureHandle SelectionMask{};
			nvrhi::TextureHandle SelectionScratch{};
			// Stream F: a 1 x 1 EntityId texel cleared to 0 by every picking render, which a pick of a letterbox pixel reads
			// (SceneRenderer::RequestPick: the background's result).
			nvrhi::TextureHandle LetterboxEntityId{};
		};

		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): where RecordMeshPass draws a mirror view's draws: its
		// framebuffer of `Width` x `Height` pixels, rasterization limited to `Scissor`. A mirror view's draws add nothing to
		// SceneRenderStats, which describes the main view.
		struct SceneRendererMeshTarget
		{
			nvrhi::IFramebuffer* Framebuffer = nullptr;
			uint32_t Width = 0;
			uint32_t Height = 0;
			nvrhi::Rect Scissor{};
		};

		// M42: what PrepareViewDraws leaves out of a mirror view besides its cull camera's frustum: the reflection's own entity
		// (a reflection never draws its own glass; a water's reflection, whose glass is its surface, excludes none) and the
		// submeshes wholly behind its clip plane.
		struct SceneRendererMirrorCull
		{
			UUID Excluded{};
			glm::vec4 ClipPlane = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3D): the mirror view's own camera, whose
			// projection chooses its items' levels of detail; the cull camera's projection is cropped to the glass's rectangle,
			// which would inflate every screen size. Borrowed for the PrepareViewDraws call; null chooses by the cull camera.
			const CameraData* View = nullptr;
		};

		// M42: the prepass targets of the mirror views of one size (the declaration's PlanarReflectionDepth, Normals, Velocity
		// and Roughness, SceneTargetFormats.h's formats, from the renderer's pool) with their framebuffer: the slots of one
		// size share them, since slots render in sequence. Kept across renders while a slot of the size is drawn
		// (ReleaseUnusedReflections).
		struct SceneRendererReflectionScratch
		{
			uint32_t Width = 0;
			uint32_t Height = 0;
			nvrhi::TextureHandle Depth{};
			nvrhi::TextureHandle Normals{};
			nvrhi::TextureHandle Velocity{};
			nvrhi::TextureHandle Roughness{};
			nvrhi::FramebufferHandle PrepassFramebuffer{};
			bool Used = false; // a slot of this render uses it
		};

		// M42 (decision 3): one planar reflection slot of a renderer (the placement rule's place 2,
		// SceneRenderer::State::ReflectionSlots): the mirror view the Prepare stage plans for the reflection drawn in the slot
		// this render (PrepareReflectionSlot), which the Forward stage records (RecordPlanarReflections), and its GPU objects,
		// kept across renders while the slot is drawn and released by the first render that does not draw it
		// (ReleaseUnusedReflections).
		struct SceneRendererReflectionSlot
		{
			// Set by the Prepare stage for a drawn slot.
			bool Drawn = false;
			UUID Entity{};
			CameraData Camera{}; // the mirror camera at the slot's size (MakePlanarReflectionCamera)
			ViewConstants View{};
			FogConstants Fog{};
			LightClusterGrid Clusters{};
			// The mirror view's light list: the main view's (Lights, at their indices, with their shadow slots), then the lights
			// only the mirror view sees, unshadowed, up to the snapshot's MaxShadedLights.
			std::vector<ShaderLight> Lights{};
			std::vector<SceneRendererDraw> OpaqueDraws{};
			std::vector<SceneRendererDraw> TransparentDraws{};
			// The glass's rectangle widened by the blur's footprint (ComputePlanarReflectionBlurMargin, from the slot's chain),
			// mirrored into the reflection's pixels: the rectangle its draws are culled to and rasterized in.
			nvrhi::Rect Scissor{};
			size_t Scratch = 0; // its SceneRenderer::State::ReflectionScratch entry
			// The GPU objects: the reflection (PlanarReflectionPass::GetColorDesc of the slot's size and chain, from the pool), its
			// level 0 with the scratch's depth (the forward passes' and the skybox's framebuffer) and alone (the particles'),
			// and the mirror view's constants, light list and light clusters.
			nvrhi::TextureHandle Color{};
			nvrhi::FramebufferHandle ForwardFramebuffer{};
			nvrhi::FramebufferHandle ParticleFramebuffer{};
			nvrhi::BufferHandle ViewConstantsBuffer{};
			nvrhi::BufferHandle FogConstantsBuffer{};
			nvrhi::BufferHandle LightBuffer{};
			nvrhi::BufferHandle LightClusterConstantsBuffer{};
			nvrhi::BufferHandle LightClusterBuffer{};
			// The mirror view's terrain state (TerrainPass.h) and particle plan, as the main view's.
			TerrainViewResources TerrainResources{};
			ParticlePassPlan ParticlePlan{};
		};

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F and 3G): what a child renderer renders its
		// parent's snapshot as (SceneRenderer::State::TextureViewOverride, set by the parent around the child's Render), read in
		// place of the snapshot's camera, post-processing and flags: Camera, the texture view's (TextureViewItem::Camera with the
		// slot's camera history: its previous unjittered view-projection, its jitter and the delta time since its last render);
		// Path; Post, the snapshot's (Full) or the Simple path's (no GTAO, SSR, bloom, TAA or FXAA, Manual exposure); and, for a
		// Simple view, AdaptedExposure, the parent's adapted exposure of its last render (its ExposureStateBuffer) when the
		// parent exposes by Auto and continues its history, else null (ExposureEV alone). A child draws Lit with no flags, at
		// the default output stage, with no Screen canvas, screen text, debug draw, annotation or editor overlay, and renders
		// no texture view of its own.
		struct TextureViewOverride
		{
			CameraData Camera{};
			RenderTextureViewPath Path = RenderTextureViewPath::Simple;
			PostProcessSettings Post{};
			nvrhi::IBuffer* AdaptedExposure = nullptr;
		};

		// M52 (decisions 3F to 3H and 3L): one texture view slot of a view (SceneRenderer::State::TextureViewSlots,
		// SceneRendererTextureViews.cpp): the camera it renders (its entity), its child renderer at the target's size (created
		// without a recreation registration: the parent's hooks cover it, GpuRecreation.h), its image (TextureViewImageFormat at
		// the target's size: the child's final image copied after each of its renders, kept between them; HasImage once one was
		// copied), and the camera history its child renders with: the previous unjittered view-projection (empty before its
		// first render and after a reset), the jitter's frame, the delta time summed since its last render, and the projection
		// kind and size the history was made for. TextureViewImageFormat: the image's format, the sRGB view of the child's final
		// image (LdrColorFormat), so the Ldr quads that sample it decode the display-encoded bytes the copy reinterprets and
		// encode them again unchanged (decision 3F).
		inline constexpr nvrhi::Format TextureViewImageFormat = nvrhi::Format::SRGBA8_UNORM;
		struct SceneRendererTextureViewSlot
		{
			UUID Camera{};
			Scope<SceneRenderer> Renderer{};
			nvrhi::TextureHandle Image{};
			bool HasImage = false;
			std::optional<glm::mat4> PreviousViewProjection{};
			uint32_t JitterFrame = 0;
			float DeltaTime = 0.0f;
			RenderProjection ProjectionKind = RenderProjection::Perspective;
			uint32_t Width = 0;
			uint32_t Height = 0;
		};

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; the placement rule's place 2): a view's decals,
		// SceneRenderer::State::Decals, one per renderer (a texture view's child renderer has its own). Set by the Prepare stage
		// (PrepareDecals): the selection's counts (the kept decals, those dropped past the cap, by the material limit, or with the
		// view when its layers or buffers failed, and the layers they use), the grid (ComputeLightClusterGrid with
		// MaxDecalsPerView), the constants (Grid.w the mask words, 0 without a kept decal), records and bounds in blend order,
		// the decal texture arrays the records' layers index (the cache's at the Prepare stage, held for the render) and Drawn:
		// the view keeps a decal and its buffers exist, so the DepthNormal stage records the Decals row (RecordDecals) and the
		// mesh and terrain sets bind its items; cleared when the row fails (its error kept, its kept decals counted dropped), so
		// they bind the neutral items. RenderStats' Decals, DroppedDecals and DecalMaterials read the counts.
		// History is the last render's kept keys (SelectDecals' hysteresis). The buffers (DecalPass's descs) are created by the
		// first render that keeps a decal, grown to its needs and never shrunk, and dropped with the state by a device loss.
		struct SceneRendererDecals
		{
			uint32_t Kept = 0;
			uint32_t Dropped = 0;
			uint32_t Materials = 0;
			LightClusterGrid Grid{};
			DecalConstants Constants{};
			std::vector<DecalRecord> Records{};
			std::vector<DecalBounds> Bounds{};
			nvrhi::TextureHandle BaseColorLayers{};
			nvrhi::TextureHandle SurfaceLayers{};
			nvrhi::TextureHandle EmissiveLayers{};
			bool Drawn = false;
			std::vector<DecalKey> History{};
			nvrhi::BufferHandle ConstantsBuffer{};
			nvrhi::BufferHandle RecordBuffer{};
			nvrhi::BufferHandle BoundsBuffer{};
			nvrhi::BufferHandle MaskBuffer{};
		};

		// M59: the seven decal items of a mesh or terrain set 0 (Private/ForwardPipelines.h's DecalConstantsRegister and the six
		// after it): a view's own (SceneRendererDecals with Drawn) or the pipeline set's neutral ones (DecalPass::GetNeutralItems).
		struct SceneRendererDecalBindings
		{
			nvrhi::IBuffer* Constants = nullptr;
			nvrhi::IBuffer* Records = nullptr;
			nvrhi::IBuffer* Masks = nullptr;
			nvrhi::ITexture* BaseColor = nullptr;
			nvrhi::ITexture* Surface = nullptr;
			nvrhi::ITexture* Emissive = nullptr;
			nvrhi::ISampler* Sampler = nullptr;
		};

		// M59: appends `decals`' seven items to `desc` at their registers, in DecalConstantsRegister's order.
		void AppendDecalBindings(nvrhi::BindingSetDesc& desc, const SceneRendererDecalBindings& decals);

		// M18 (C18.1, decision 1): what the stage functions of one Render share (SceneRenderer::State's Record*Stage). Render
		// fills the first group before the Prepare stage; each later group is filled by the stage it names and read by the
		// stages after it. These members are the frozen hand-over between stream A (Prepare to LdrPost) and stream F
		// (SceneOverlay, Output, EditorOverlay); stream A may add members that only its own stages read.
		struct SceneRendererFrame
		{
			// Set by Render before the Prepare stage.
			const RenderSnapshot* Snapshot = nullptr;
			nvrhi::ICommandList* CommandList = nullptr; // open, never null (the Prepare stage records nothing into it)
			RenderRecordingContext* Recording = nullptr;
			// ComputeRenderOutputMapping of the renderer's size and Snapshot->Output.
			RenderOutputMapping Output{};
			RenderDebugView DebugView = RenderDebugView::Lit;
			bool IsLit = true;       // DebugView == Lit
			bool IsDataView = false; // AO, ShadowCascades, Overdraw or LightCount
			bool IsOverdraw = false;
			bool Wireframe = false; // Lit with RenderViewFlags::Wireframe
			bool Picking = false;   // RenderViewFlags::Picking
			bool Selection = false; // the selection outline is drawn (EditorOverlays and Selection with a selection, not a data view)
			bool PixelArt = false;  // RenderOutputSettings::PixelArt: the 2D colour path (decision 7)
			// Set by the Prepare stage.
			bool HasCamera = false; // the snapshot's camera, false also for one with a non-finite matrix (the view is cleared)
			CameraData Camera{};    // the snapshot's camera with its viewport at the scene resolution
			// Set by the Tonemap and LdrPost stages: the index of the scene-resolution LDR target holding the scene image
			// (SceneRendererTargets::Ldr), which the SceneOverlay stage draws into through OverlayFramebuffers.
			size_t SceneTarget = 0;
			// Set by the Output stage: the editor overlays' target and the depth they test against, at the renderer's size:
			// the scene's LDR target with SceneDepth at the identity, OutputColor with OutputDepth otherwise.
			nvrhi::ITexture* ViewColor = nullptr;
			nvrhi::IFramebuffer* ViewOverlayFramebuffer = nullptr;
			nvrhi::IBuffer* ViewOverlayConstants = nullptr;
			// The first partial error of the render, returned by Render (Architecture §8.2).
			Status FirstError{};

			// Stream A's hand-over between its own stages (Prepare to LdrPost), which no later stage reads.
			// Set by the Prepare stage: GTAO and its resolution; the per-view constants Render writes before the Deform stage
			// (ViewConstants b0, EnvironmentConstants b2, ShadowConstants b1); the shadow plans; the environment's cubes (the
			// black cube without a map) and the blue noise of the dither (null without one).
			bool Ao = false;
			bool HalfAo = false;
			// M26 (C26.1, R-SSR; decision 18, stream X-D): SSR records this render (PostProcessSettings::SsrEnabled in a Lit view
			// with a camera outside the wireframe), so the Ambient stage records the depth pyramid it traces over even without
			// GTAO; cleared when its targets or the pyramid fail (their error kept), so the Forward stage records no SSR pass.
			bool Ssr = false;
			// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 11): the trace at half resolution
			// (RenderQualitySettings::SsrHalfResolution).
			bool HalfSsr = false;
			// M47 (Docs/Decisions/0065-m47-water.md decision 3): the Water pass records this render (a snapshot with water in a Lit
			// view with a camera outside the wireframe), so the Ambient stage records the depth pyramid for it; cleared when its
			// targets or the pyramid fail (their error kept), so the Forward stage draws no water. Set by the Forward stage:
			// WaterSurfaces, the waters it drew (RenderStats::WaterSurfaces).
			bool Water = false;
			uint32_t WaterSurfaces = 0;
			// W47.3: the view set the Water pass drew with (a set of ViewBindings, alive for the render), which the Underwater pass
			// binds too; and whether the Underwater pass recorded (RenderStats::Underwater).
			nvrhi::IBindingSet* WaterViewSet = nullptr;
			bool Underwater = false;
			// M32's milestone review: the skybox draws over the cleared pixels (a Lit view clearing to a skybox it has and shows).
			bool DrawsSkybox = false;
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; Renderer/SkyLighting.h): set by the Prepare stage: a
			// Sky lights the view (an enabled Sky in a Lit view with a camera outside the wireframe whose resources exist), the Sky
			// pass draws over the cleared pixels (it lights the view and the camera clears to the skybox), the atmosphere's LUTs
			// and the image-based light are regenerated this render (their keys changed), and the view's SkyConstants and the
			// light's key. SkyUpdates is RenderStats::SkyUpdates, and RelitIrradianceVolumes (W45.3) the volumes its ProbeRelight row
			// relit (RenderStats::RelitIrradianceVolumes).
			bool Sky = false;
			bool DrawsSky = false;
			bool SkyLutUpdate = false;
			bool SkyUpdate = false;
			uint32_t SkyUpdates = 0;
			uint32_t RelitIrradianceVolumes = 0;
			SkyConstants SkyView{};
			SkyLutKey SkyLuts{};
			SkyLightingKey SkyLighting{};
			ViewConstants View{};
			EnvironmentConstants Environment{};
			// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 5): the view's fog (Renderer/Fog.h), Enabled only in a Lit view
			// with a camera outside the wireframe whose snapshot holds fog.
			FogConstants Fog{};
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3G): the renderer's wind (b8 of every mesh
			// layout, written with the per-view constants) and whether the snapshot has a Wind, which sets DrawFlagWind on the
			// draws of the materials with wind.
			WindConstants Wind{};
			bool HasWind = false;
			ShadowConstants Shadow{};
			ShadowCascadeSet Cascades{};
			SpotShadowAtlas Spots{};
			// M23 (C23.1, decisions 3 and 5; streams B and C): the point-shadow plan (ShadowConstants' Points), and the cluster
			// grid the LightClusters pass and the forward passes read (LightClusterConstants b3).
			PointShadowSet Points{};
			LightClusterGrid Clusters{};
			// M29 (decision 4): set by the Shadows stage: the planned point and spot lights whose maps the static shadow cache
			// gave (RenderStats::CachedPointShadows and CachedSpotShadows).
			uint32_t CachedPointShadows = 0;
			uint32_t CachedSpotShadows = 0;
			// M23 (C23.3, decision 27; stream C): set by the Prepare stage: the indices into SceneRenderer::State::DeformedMeshes
			// of the items the Deform stage deforms this render (every deformed item one of whose draws survived culling, the
			// shadow casters' included), in snapshot order.
			std::vector<size_t> Deforms{};
			// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): set by the Deform stage: the items with a skin it
			// deformed this render (RenderStats::SkinnedMeshes).
			uint32_t SkinnedMeshes = 0;
			nvrhi::TextureHandle EnvironmentSpecular{};
			nvrhi::TextureHandle EnvironmentSkybox{};
			nvrhi::TextureHandle BlueNoise{};
			// M31 (Docs/Decisions/0046-m31-material-parameters.md decision 6): set by the Prepare stage: the dissolve noise the
			// prepass, forward and shadow sets bind at Utils::DissolveNoiseRegister: the built-in DissolveNoise texture's mirror
			// while an item of the snapshot dissolves, else (and when the mirror is a placeholder or missing) the neutral white
			// texture: unread without a dissolve; with a dissolve and a placeholder mirror, only an amount of 1 dissolves.
			nvrhi::TextureHandle DissolveNoise{};
			// Set by the DepthNormal stage: the view's prepass set (null without a camera or when it cannot be created), and
			// (M26: the overdraw pipelines' own set 0, Private/ForwardPipelines.h) the set the Overdraw data view draws with
			// (null outside it).
			nvrhi::IBindingSet* PrepassSet = nullptr;
			nvrhi::IBindingSet* OverdrawSet = nullptr;
			// M26 (C26.1, R-TAA; Docs/Decisions/0037-m26-contract.md decisions 10 and 17; stream X-C): set by the Prepare stage.
			// Taa: the Taa pass resolves this render (PostProcessSettings::AntiAliasing Taa in a Lit view with a camera, outside
			// the wireframe and pixel-art mode), so the scene passes' matrices in View include the snapshot's jitter
			// (ViewConstants::Jitter); OverlayView: the unjittered ViewConstants the passes after the HDR post chain draw with
			// (game Text, the Ui, and the editor overlays at the identity output mapping), the view's ViewConstantsBuffer when
			// nothing is jittered, else its UnjitteredViewConstantsBuffer, which RecordViewSetup writes with OverlayConstants.
			bool Taa = false;
			nvrhi::IBuffer* OverlayView = nullptr;
			ViewConstants OverlayConstants{};
			// Set by the Ambient stage: the occlusion and linear depth the forward pass and the data views read (the neutral
			// white AO and far depth when GTAO did not run).
			nvrhi::ITexture* Occlusion = nullptr;
			nvrhi::ITexture* LinearDepth = nullptr;
			// Set by the HdrPost stage: the bloom chain's result for the Tonemap stage (null without bloom) and its intensity.
			nvrhi::ITexture* Bloom = nullptr;
			float BloomIntensity = 0.0f;
			// M26 (C26.1, R-AEX; Docs/Decisions/0037-m26-contract.md decision 15, stream X-A): set by the HdrPost stage: the
			// Exposure pass's adapted exposure for the Tonemap stage (SceneRenderer::State::ExposureStateBuffer), null when the
			// pass did not run (Manual exposure, a debug view, the wireframe, pixel-art mode, or its error).
			nvrhi::IBuffer* AdaptedExposure = nullptr;
			// M23 (C23.1, R-INST; Docs/Decisions/0034-m23-contract.md decision 2): set by the Prepare stage with the view's
			// instance records (SceneRenderer::State::Instances, after the camera's draws'): the shadow casters the Shadows stage
			// records (ShadowPass::PrepareCasters; empty without a planned shadow) and the selection mask's draws the
			// EditorOverlay stage records (SelectionPass::PrepareDraws; empty without frame.Selection).
			ShadowCasterSet ShadowCasters{};
			SelectionDrawSet SelectionDraws{};
			// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 16; stream Q-B): set by the Prepare stage: the
			// view's probes (Private/ProbeShading.h), which RecordViewSetup uploads into the renderer's ProbeResources and the
			// forward passes read (b4, t13 and t14 of set 0).
			Utils::ProbeShadingInputs Probes{};
			// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): set by the Prepare stage: the main view's light list
			// as indices into the snapshot's Lights (CullLights' Visible, Lights' order), which every mirror view's list starts
			// with; the reflections drawn this render (the slots 0 to PlanarReflectionCount - 1 of
			// SceneRenderer::State::ReflectionSlots) and the view's PlanarReflectionConstants (b7 of the forward set); and
			// RenderStats' DroppedPlanarReflections, CulledPlanarReflections and PlanarReflectionEntities.
			std::vector<uint32_t> VisibleLights{};
			uint32_t PlanarReflectionCount = 0;
			PlanarReflectionConstants PlanarReflections{};
			uint32_t DroppedPlanarReflections = 0;
			uint32_t CulledPlanarReflections = 0;
			std::vector<UUID> PlanarReflectionEntities{};
			// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): set by the Prepare stage (PrepareStaticSet): the static
			// set's cells this render draws, in the set's order, and the static record buffer they index (empty and null without
			// a static set, or when its records could not be acquired, the error kept: no static draw then); the set's items and
			// cells (RenderStats' StaticItems and StaticCells); the cells the camera's view did not cull and the static items it
			// drew a submesh of (StaticCellsVisible, and VisibleMeshes' static part); and the static casters' draws per shadow
			// face (ShadowPass::PrepareStaticFaces) with their cells.
			std::vector<SceneRendererStaticCellRef> StaticCells{};
			nvrhi::BufferHandle StaticInstances{};
			uint32_t StaticItems = 0;
			uint32_t StaticCellCount = 0;
			uint32_t StaticCellsVisible = 0;
			uint32_t StaticVisibleItems = 0;
			// M49 (decision 3K): the foliage cells' counters, as the static set's above (RenderStats' Foliage fields).
			uint32_t FoliageInstances = 0;
			uint32_t FoliageCellCount = 0;
			uint32_t FoliageCellsVisible = 0;
			uint32_t FoliageInstancesVisible = 0;
			StaticShadowSet StaticShadows{};
			std::vector<StaticShadowCell> StaticShadowCells{};
			// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F and 3I; ADR 0060's phase-9 ledger: after
			// M49's frame foliage range). Set by Render before the Prepare stage: the texture view this render draws as a child
			// renderer (null for a view's own render), and what every stage reads in place of the snapshot's members: Flags (the
			// snapshot's; none in a child) and Post (the snapshot's, or the child's path's; never null once Render set it). Set by
			// the Prepare stage (PrepareStaticShadows): the shadow casters of a mixed static cell's items that the camera's layers
			// draw (a cell some of whose items' layers the camera leaves out), which StaticShadowCells' spans borrow for the
			// render. Set by the Deform stage's TextureViews rows (RecordTextureViews): the image each slot shows this render
			// (null for a slot without one: its raw images draw their Color), which the Ui pass samples, and RenderStats' four
			// texture-view fields.
			const TextureViewOverride* TextureView = nullptr;
			RenderViewFlags Flags = RenderViewFlags::None;
			const PostProcessSettings* Post = nullptr;
			std::vector<std::vector<StaticShadowCaster>> StaticShadowCasterLists{};
			std::array<nvrhi::ITexture*, MaxTextureViewsPerView> TextureViewImages{};
			uint32_t TextureViewsRendered = 0;
			uint32_t SkippedTextureViews = 0;
			uint32_t DroppedTextureViews = 0;
			std::vector<UUID> TextureViewCameras{};
			// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decisions 3E and 3J; ADR 0060's phase-10 ledger: after M52's
			// members). Set by the Prepare stage: the terrains' shadow draws per face (ShadowPass::PrepareTerrainFaces), whose
			// origins it wrote. Set by the DepthNormal stage: whether the TerrainDepthNormal row recorded (TerrainForward tests
			// against its depth, so it draws only then) and its chunk draws. Set by the Shadows stage: the TerrainShadows row's
			// chunks and draws (RenderStats' three terrain fields).
			TerrainShadowSet TerrainShadows{};
			bool TerrainPrepassRecorded = false;
			uint32_t TerrainChunks = 0;
			uint32_t TerrainShadowChunks = 0;
			uint32_t TerrainShadowDraws = 0;
			// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3G; ADR 0060's phase-11 ledger: after M54's members): set by
			// the Particles row: the trail segments it drew (AppendTrailQuads' Segments; RenderStats::TrailSegments).
			uint32_t TrailSegments = 0;
			// M61 (Docs/Decisions/0082-m61-weather.md decisions 3D and 3F; ADR 0060's phase 11 ledger: after M54's members, M59's
			// at the merge). Set by the Prepare stage (PrepareWeather): whether the view shades with its snapshot's Weather (an
			// enabled Weather with drops or wetness in a Lit view with a camera outside the wireframe, a texture view's child
			// included), whether it draws its drops and splashes (Precipitation: not a child) and their occlusion face
			// (PrecipitationOcclusion: the map and its framebuffer exist; its view-projection), the weather the constants are
			// made of (WeatherSource: the snapshot's, without drops in a child), the render's weather geometry, the previous
			// render's weather time (none when the render starts a new history) and the view's Ocean's base height. Set by the
			// Shadows stage: whether the occlusion map holds this render's face and the view's WeatherConstants (zero without a
			// Weather), which it writes. Set by the Sprites stage: the drops and splashes drawn (RenderStats' two Precipitation
			// fields).
			bool Weather = false;
			bool Precipitation = false;
			bool PrecipitationOcclusion = false;
			bool PrecipitationOcclusionRecorded = false;
			RenderWeather WeatherSource{};
			WeatherFrame WeatherGeometry{};
			std::optional<double> WeatherPreviousTime{};
			std::optional<float> WeatherOcean{};
			glm::mat4 PrecipitationViewProjection = glm::mat4(1.0f);
			WeatherConstants WeatherView{};
			uint32_t PrecipitationDrops = 0;
			uint32_t PrecipitationSplashes = 0;
			// M61 (decision 3C): set by the Sprites stage: the particles its lit runs drew (RenderStats::LitParticles).
			uint32_t LitParticles = 0;
			// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3C; ADR 0060's phase 12 ledger): set by
			// PrepareVolumetricFog in the Prepare stage: whether the view lights its volumetric fog this render (its volume
			// exists), its grid and the pass's constants; VolumetricFroxels the grid's froxels the Ambient stage's VolumetricFog
			// row integrated (RenderStats::VolumetricFroxels), 0 when the row did not run.
			bool VolumetricFog = false;
			VolumetricFogGrid VolumeGrid{};
			VolumetricFogConstants VolumeConstants{};
			uint32_t VolumetricFroxels = 0;

			// Keeps `result` when it is the render's first error.
			void KeepFirstError(Status result)
			{
				if (!result && FirstError)
					FirstError = std::move(result);
			}
		};

	}

	namespace Detail {

		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 2): whether the plan holds a Half-tier light, whose faces need
		// PointShadowMapsHalf. M64: shared by SceneRendererVolumetricFog.cpp's binding of the point shadow maps.
		[[nodiscard]] bool HasHalfTierPointShadow(const PointShadowSet& points);

		// M42: SceneRenderer.cpp's helpers that the renderer's other files share (SceneRendererReflections.cpp).
		// A `width` x `height` attachment of `format` from `pool`, sampled by later passes and kept between command lists in its
		// writing state (RenderTarget, or DepthWrite for SceneDepthFormat), named "SceneRenderer.<name>".
		[[nodiscard]] Result<nvrhi::TextureHandle> CreateSceneAttachment(RenderTargetPool& pool, uint32_t width, uint32_t height, nvrhi::Format format,
			std::string_view name);
		// A buffer of `size` bytes kept in the renderer's state between command lists (keepInitialState): a constant buffer, or
		// a structured buffer of `structStride`-byte elements (SceneRendererRecovery.cpp's, which the per-view buffers and each
		// planar reflection slot's use). Errors: those of GraphicsDevice::CreateBuffer (Gpu).
		[[nodiscard]] Result<nvrhi::BufferHandle> CreateViewBuffer(GraphicsDevice& device, size_t size, uint32_t structStride, std::string debugName);
		// The ViewConstants of `camera` for a `width` x `height` target without jitter, with `exposure` (SceneRenderer.cpp's
		// MakeViewConstants).
		[[nodiscard]] ViewConstants MakeSceneViewConstants(const CameraData& camera, uint32_t width, uint32_t height, float exposure);
		// M43 (SceneRendererStatic.cpp): SceneRenderer.cpp's material choice of a submesh: the material slot `slot` of `item`
		// drawing a submesh of a mesh with `defaults`: the item's slot when it is set, else the mesh's default material, else
		// the built-in Default material.
		[[nodiscard]] AssetHandle SelectSubmeshMaterial(const MeshDrawItem& item, std::span<const AssetHandle> defaults, uint32_t slot);
		// M43: whether every element of `matrix` is finite (SceneRenderer.cpp's test of an item's world matrix).
		[[nodiscard]] bool IsFiniteMatrix(const glm::mat4& matrix);
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3I): whether a view whose camera draws the
		// render layers `cameraMask` (CameraData::LayerMask) draws an item of the layers `itemMask`: the layer filter's one test,
		// which every pass makes first, before the item resolves through the cache. A scene without layers passes every item
		// (its items' Default bit against a camera of every layer).
		[[nodiscard]] constexpr bool IsDrawnByLayers(uint32_t itemMask, uint32_t cameraMask)
		{
			return (itemMask & cameraMask) != 0;
		}
		// M52: `items` as a camera of `cameraMask` draws them: `items` itself when it draws all of them (no copy: the path of
		// every scene without layers), else the ones it draws, in order, copied into `drawn`, which the span then borrows.
		template<typename Item>
		[[nodiscard]] std::span<const Item> FilterByLayers(std::span<const Item> items, uint32_t cameraMask, std::vector<Item>& drawn)
		{
			const auto isDrawn = [cameraMask](const Item& item)
			{
				return IsDrawnByLayers(item.LayerMask, cameraMask);
			};
			if (std::ranges::all_of(items, isDrawn))
				return items;
			drawn.clear();
			std::ranges::copy_if(items, std::back_inserter(drawn), isDrawn);
			return drawn;
		}

	}

	struct SceneRendererPipelines::State
	{
		GraphicsDevice* Device = nullptr;   // documented back-reference
		PipelineFactory* Factory = nullptr; // documented back-reference (EnsureDebugView)
		Utils::MeshBindingLayouts Layouts{};
		std::array<GraphicsPipeline, Utils::PrepassVariantCount> Prepass{};
		std::array<GraphicsPipeline, Utils::PrepassVariantCount> Picking{};
		std::array<GraphicsPipeline, Utils::MeshCullModeCount> Overdraw{};
		ComputePipeline DataView{};
		// The forward variants of each debug view, indexed by RenderDebugView (Lit's at startup, the others by
		// EnsureDebugView).
		std::array<std::array<GraphicsPipeline, Utils::ForwardVariantCount>, RenderDebugViewCount> Forward{};
		std::array<bool, RenderDebugViewCount> HasView{};
		nvrhi::SamplerHandle LinearClamp{};
		nvrhi::SamplerHandle AnisoWrap{};
		nvrhi::TextureHandle BlackCube{};
		nvrhi::TextureHandle EmptyCascades{};
		nvrhi::TextureHandle EmptyAtlas{};
		// M23 (R-PLS): the neutral PointShadowMaps (t12) of a view without a planned point light (SceneRenderer.cpp).
		nvrhi::TextureHandle EmptyPointShadows{};
		// M26 (C26.1, R-GI-PROBE; stream Q-B): the neutral IrradianceProbes (t13) and ReflectionProbeCubes (t14) of a view
		// without irradiance volumes or reflection probes (Private/ProbeShading.h).
		nvrhi::BufferHandle EmptyIrradianceProbes{};
		nvrhi::TextureHandle EmptyReflectionProbeCubes{};
		nvrhi::TextureHandle WhiteAo{};
		nvrhi::TextureHandle FarDepth{};
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3C): the neutral volumetric fog, a 1 x 1 x 1 RGBA16_SFLOAT 3D
		// image of in-scatter 0 and transmittance 1, which the views without a volume bind where a fogged layout declares one.
		nvrhi::TextureHandle NeutralFogVolume{};
		nvrhi::SamplerHandle ShadowCompare{};
		Scope<ShadowPass> Shadows{};
		Scope<DepthPyramidPass> DepthPyramid{};
		Scope<GtaoPass> Gtao{};
		// M23 (C23.1, Docs/Decisions/0034-m23-contract.md decision 5; stream C): the LightClusters pass (the placement rule's
		// place 1).
		Scope<LightClusterPass> LightClusters{};
		// M23 (C23.3, decision 27; stream C): the Skinning pass of the Deform stage (place 1), created by CreatePipelines.
		Scope<SkinningPass> Skinning{};
		Scope<SelectionPass> Selection{};
		// The passes the set owns (SceneRenderer.h).
		Scope<SkyboxPass> Skybox;
		Scope<BloomPass> Bloom;
		Scope<TonemapPass> Tonemap;
		Scope<FxaaPass> Fxaa;
		Scope<DebugRenderer> Debug;
		Scope<TextRenderer> Text;
		Scope<BrdfLut> DfgLut;
		// M18 (C18.1): the QuadBatcher and the output stage's upscale (stream F), created by CreatePipelines once the wave
		// integrates them.
		Scope<QuadBatcher> Quads{};
		Scope<UpscalePass> Upscale{};
		// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 22): the 2D lights' accumulation (place 1 of ADR 0029
		// decision 27).
		Scope<Lights2DPass> Lights2D{};
		// M26 (C26.1, R-AEX; Docs/Decisions/0037-m26-contract.md decisions 15 and 29, stream X-A): histogram auto-exposure's
		// Exposure pass (place 1).
		Scope<ExposurePass> Exposure{};
		// M26 (C26.1, R-SSR; decisions 18 and 29, stream X-D): the SSR pass's trace and composite (place 1).
		Scope<SsrPass> Ssr{};
		// M26 (C26.1, R-TAA; decisions 17 and 29, stream X-C): the Taa pass (place 1).
		Scope<TaaPass> Taa{};
		// M26 (C26.1, C-TERR; decisions 22 and 29, stream T-C): the terrain passes' pipelines and layouts (place 1).
		Scope<TerrainPass> Terrain{};
		// M33 (Docs/Decisions/0048-m33-particle-look.md decision 4): the Particles pass's pipelines, samplers and buffers
		// (place 1).
		Scope<ParticlePass> Particles{};
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the planar reflections' mip chain (place 1), and the
		// forward set's neutral 1 x 1 black reflection (SceneColorFormat), which a mirror view, and a main view's slot without
		// a drawn reflection, binds at t17 to t20.
		Scope<PlanarReflectionPass> PlanarReflections{};
		nvrhi::TextureHandle EmptyPlanarReflection{};
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): the sky's lighting computes and its pass (place 1).
		Scope<SkyLightingPass> SkyLighting{};
		Scope<SkyPass> Sky{};
		// M47 (Docs/Decisions/0065-m47-water.md decision 3): the Water pass's pipelines and clipmap meshes (place 1).
		Scope<WaterPass> Water{};
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3F; ADR 0060's phase 11 ledger): the DepthOfField pass (place 1).
		Scope<DepthOfFieldPass> DepthOfField{};
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the Decals pass's pipelines, the layers' sampler and
		// the mesh and terrain sets' neutral decal items (place 1).
		Scope<DecalPass> Decals{};
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3D): the Precipitation pass's two pipelines (place 1).
		Scope<PrecipitationPass> Precipitation{};
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3C; ADR 0060's phase 12 ledger): the VolumetricFog pass's
		// one pipeline (place 1).
		Scope<VolumetricFogPass> VolumetricFog{};
		uint32_t PipelineCount = 0;
		// M18 (C18.1): SceneRendererPipelines::GetGeneration: 0 until Create's CreatePipelines, which makes it 1, and increased
		// by every later successful CreatePipelines.
		uint64_t Generation = 0;
		// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decision 26): the set's registration with its device's recreation
		// registry (Create); kept by ReleaseGpuObjects like the back-references and the generation.
		GpuRecreationRegistration Recreation{};
	};

	struct SceneRenderer::State
	{
		// Documented back-references.
		GraphicsDevice* Device = nullptr;
		SceneRendererPipelines* PipelineSet = nullptr; // EnsureDebugView
		SceneRendererPipelines::State* Pipelines = nullptr;
		GpuResourceCache* Cache = nullptr;
		AssetManager* Assets = nullptr;

		// The view's binding sets (PassBindingCache.h): its own set-0 sets, those of each shared pass, the materials'.
		PassBindingCache ViewBindings{};
		PassBindingCache SkyboxBindings{};
		// M45 (decision 3): the sky's computes' sets and the Sky pass's (the main view's and its mirror slots').
		PassBindingCache SkyLightingBindings{};
		PassBindingCache SkyBindings{};
		PassBindingCache BloomBindings{};
		PassBindingCache TonemapBindings{};
		PassBindingCache FxaaBindings{};
		PassBindingCache DebugBindings{};
		PassBindingCache TextBindings{}; // also the Ui pass's glyph runs (the same atlases and ViewConstants as game Text)
		// M22 (C22.1, Docs/Decisions/0033-m22-contract.md decision 7): the Ui pass's quad sets (UiPass.h, QuadBatcher::Record:
		// one per texture and sampler), released with the others (ClearBindings, ReleaseUnusedBindings).
		PassBindingCache UiQuadBindings{};
		// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F): the Ui pass's mask buffer (UiPassInputs::
		// MaskConstants), UiMaskCapacity slots of UiMaskConstantsStride bytes, made and grown at the Prepare stage to the
		// frame's CountUiMaskRecords (PrepareUiMasks), never shrunk, at most 2^20 slots (past them, the masked runs beyond its
		// capacity draw nothing); released with the state on a device loss.
		nvrhi::BufferHandle UiMaskBuffer{};
		uint32_t UiMaskCapacity = 0;
		PassBindingCache ShadowBindings{};
		PassBindingCache DepthBindings{};
		PassBindingCache GtaoBindings{};
		PassBindingCache SelectionBindings{};
		PassBindingCache DataViewBindings{};
		PassBindingCache SkinningBindings{};     // M23 (C23.3, stream C): the Skinning pass's sets
		PassBindingCache LightClusterBindings{}; // M23 (stream C): the LightClusters pass's sets
		PassBindingCache DecalBindings{};        // M59: the Decals pass's sets (its view's buffers)
		// M21 (Docs/Decisions/0032-m21-contract.md decision 4): the Sprites stage's sets, the QuadBatcher's one per texture and
		// sampler (place 2 of ADR 0029 decision 27: released with the state on a device loss, like every set above).
		PassBindingCache SpriteBindings{};
		// M21 (C21.2, decision 22): the Lights2D pass's set (its view's Lights2DNormals).
		PassBindingCache Lights2DBindings{};
		// M26 (C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 7): the Particles pass's sets, one per texture and
		// sampler (place 2 of ADR 0029 decision 27; M33's own program since Docs/Decisions/0048-m33-particle-look.md decision 4,
		// each with the view's constants and SceneDepth), released with the others (ClearBindings, ReleaseUnusedBindings).
		PassBindingCache ParticleBindings{};
		// M26 (C26.1, R-AEX; decision 15, stream X-A): the Exposure pass's two sets (its view's SceneColor, bloom chain and
		// exposure buffers).
		PassBindingCache ExposureBindings{};
		// M26 (C26.1, R-SSR; decision 18, stream X-D): the SSR pass's sets (its view's prepass targets, pyramid, SsrColor and
		// SceneColor; M32: three, with the classification's tile list and arguments).
		PassBindingCache SsrBindings{};
		Scope<RenderTargetPool> TargetPool{};
		Scope<AsyncPicker> Picker{};
		Scope<GpuProfiler> Profiler{};
		RenderStatsHistory History{};
		std::vector<uint64_t> TimingSubmissions{};
		uint32_t NextTimingSlot = 0;
		std::optional<uint32_t> PendingTimingSlot{};
		uint64_t Generation = 1;
		uint64_t ImageFrame = 0;
		uint64_t ImageRevision = 0;
		uint64_t ImageGeneration = 0;
		std::vector<UUID> ImagePickTable{};
		bool PendingSubmission = false;
		bool RecordedPicking = false;
		bool SubmittedPicking = false;
		bool SpotLimitLogged = false;
		bool ShadowRejectionLogged = false; // a light the shadow planners reject is reported once per renderer
		bool WireframeBudgetLogged = false; // wireframe edges beyond the debug draw budget are reported once per renderer
		bool AllocationLimitLogged = false;
		bool Light2DLimitLogged = false; // lights beyond MaxVisibleLights2D are reported once per renderer (M21, C21.2)
		bool TileLimitLogged = false;    // tiles beyond MaxTileQuadsPerView are reported once per renderer (M21's milestone review)
		nvrhi::BufferHandle ShadowConstantsBuffer{};
		nvrhi::BufferHandle ShadowCasterConstantsBuffer{}; // ShadowPass::GetCasterConstantsDesc
		Utils::MaterialBindingCache Materials{};

		Detail::SceneRendererTargets Targets{};
		// The renderer's (view) size: Targets are at the scene resolution of the last Render's output mapping.
		uint32_t ViewWidth = 1;
		uint32_t ViewHeight = 1;
		size_t FinalTarget = 0; // the index of the LDR target holding the last image
		// M18 (C18.1): the output stage (stream F): its targets, its binding sets and the last Render's mapping
		// (SceneRenderer::GetOutputMapping); and the pipeline generation this renderer's binding sets were made for.
		Detail::SceneRendererOutputTargets OutputTargets{};
		PassBindingCache UpscaleBindings{};
		RenderOutputMapping OutputMapping{};
		// M18's milestone review: the last Render's output settings (the defaults before the first), at whose scene resolution
		// Resize and the device-loss recovery create the targets, so the next Render with the same settings keeps them. CPU
		// state that a device loss's release keeps (SceneRendererRecovery.cpp).
		RenderOutputSettings OutputSettings{};
		uint64_t PipelineGeneration = 0;
		nvrhi::BufferHandle ViewConstantsBuffer{};
		nvrhi::BufferHandle EnvironmentConstantsBuffer{};
		// M32 (decision 5): the view's FogConstants (b5 of the forward, skybox and SSR-composite sets, b1 of the Sprites stage's
		// quads), written with the other per-view constants.
		nvrhi::BufferHandle FogConstantsBuffer{};
		nvrhi::BufferHandle LightBuffer{};
		// M23 (C23.1, Docs/Decisions/0034-m23-contract.md decisions 2 and 5): the mesh path's per-view buffers (the placement
		// rule's place 2), null until their streams create them: the Instances structured buffer of InstanceRecord (stream
		// A: t10 of set 0, grown to the view's instance count), the cluster masks (stream C: t11 of set 0, the LightClusters
		// pass's u0) and the cluster grid's constants (stream C: b3 of set 0).
		nvrhi::BufferHandle InstanceBuffer{};
		nvrhi::BufferHandle LightClusterBuffer{};
		nvrhi::BufferHandle LightClusterConstantsBuffer{};
		// M26 (C26.1, R-AEX; Docs/Decisions/0037-m26-contract.md decisions 10, 15 and 29, stream X-A): the view's exposure
		// buffers (place 2), created by the first render with auto-exposure (EnsureExposureBuffers): the Exposure pass's
		// histogram and its adapted exposure (ExposureState, which the next render's pass adapts from and the Tonemap pass
		// reads). ExposureValid says the state buffer holds this view's adapted exposure of its previous render: false until a
		// render records the pass, after a render that did not (Manual exposure, a debug view, the wireframe, pixel-art mode, a
		// failed record), and in the new state a device loss's release makes, so the next pass starts afresh (a reset).
		nvrhi::BufferHandle ExposureHistogramBuffer{};
		nvrhi::BufferHandle ExposureStateBuffer{};
		bool ExposureValid = false;
		// M26 (C26.1, R-TAA; Docs/Decisions/0037-m26-contract.md decisions 10, 17 and 29, stream X-C): the unjittered
		// ViewConstants of a render with TAA's jitter (place 2), created by the first such render; the Taa pass's binding sets;
		// and which of Targets.TaaHistory holds the view's resolved image of its previous render (TaaHistoryIndex), valid only
		// while TaaHistoryValid: false until a render records the pass, after a render that did not (TAA off, a debug view,
		// the wireframe, pixel-art mode, a failed record), whenever the history targets are created again (a new size, a
		// device loss's release, ReleaseTargets), so the next pass starts afresh (a reset).
		nvrhi::BufferHandle UnjitteredViewConstantsBuffer{};
		PassBindingCache TaaBindings{};
		uint32_t TaaHistoryIndex = 0;
		bool TaaHistoryValid = false;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3F): the DepthOfField pass's sets (its targets, SceneColor and
		// SceneDepth).
		PassBindingCache DepthOfFieldBindings{};
		// M26 (W26.2's review): RenderStats::HistoryFrames of the last render, which the next continues; 0 in the new state a
		// device loss's release makes.
		uint32_t HistoryFrames = 0;
		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decisions 10 and 13): the SSR pass's tile list (grown to the trace image's
		// tiles, never shrunk) and arguments buffer, created by the first render with SSR (EnsureSsrTargets); one readback slot
		// per timing slot (resized with TimingSubmissions); and what the render awaiting OnSubmitted recorded in its timing slot
		// (Recorded with the frame's index), which OnSubmitted moves into the slot. A device loss's release drops them all.
		nvrhi::BufferHandle SsrTiles{};
		nvrhi::BufferHandle SsrArguments{};
		std::vector<Detail::SceneRendererSsrAreaSlot> SsrAreaSlots{};
		Detail::SceneRendererSsrAreaSlot PendingSsrArea{};
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the planar reflections (the placement rule's place 2):
		// the view's PlanarReflectionConstants (b7 of the forward set, written by every Render, created with the other per-view
		// buffers), the slots and the mirror views' shared prepass targets (both released when a render leaves them unused,
		// ReleaseUnusedReflections), the mip chain's binding sets, and whether the reflections dropped at the cap were logged
		// (once per renderer).
		nvrhi::BufferHandle PlanarReflectionConstantsBuffer{};
		std::array<Detail::SceneRendererReflectionSlot, MaxPlanarReflectionsPerView> ReflectionSlots{};
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decisions 3G and 3L): the renderer's WindConstants
		// (b8 of every mesh layout, created with the other per-view buffers and written by every Render), and the last render's
		// wind (Renderer/MeshWind.h), the next render's previous wind unless its camera starts a new history.
		nvrhi::BufferHandle WindConstantsBuffer{};
		WindFrame PreviousWind{};
		bool HasPreviousWind = false;
		std::vector<Detail::SceneRendererReflectionScratch> ReflectionScratch{};
		PassBindingCache ReflectionBindings{};
		bool PlanarReflectionLimitLogged = false;
		// M18 (C18.3, decision 26): the renderer's registration with its device's recreation registry (Create); kept by
		// ReleaseGpuObjects like the back-references.
		GpuRecreationRegistration Recreation{};
		// Reused by every Render.
		std::vector<Detail::SceneRendererDraw> OpaqueDraws{};
		std::vector<Detail::SceneRendererDraw> TransparentDraws{};
		// M21: the Sprites stage's quads in the snapshot's draw order, their textures borrowed from the GpuResourceCache's
		// mirrors for the render, and, one per quad, whether it is lit (C21.2, decision 22: 1 for a lit sprite or tile, which
		// draws with the HdrLit pipeline); AddSpriteQuad appends to both.
		std::vector<QuadDraw> SpriteQuads{};
		std::vector<uint8_t> SpriteQuadLit{};
		// C21.2: the lit quads of SpriteQuads, in order, for the Normals record, and the 2D lights the view draws.
		std::vector<QuadDraw> LitSpriteQuads{};
		std::vector<Light2DItem> VisibleLights2D{};
		// M21's milestone review: the tiles this render's Sprites stage has drawn and dropped (SceneRenderer::
		// MaxTileQuadsPerView), counted by AppendTilemapQuads. The quad vectors above hold at most that many tiles and the
		// snapshot's sprites during a render, and keep room for at most QuadBatcher::MaxQuadsPerRecord quads after it
		// (ReleaseOutsizedSpriteQuads).
		uint32_t TileQuadsDrawn = 0;
		uint32_t TileQuadsDropped = 0;
		// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 24): the Sprites stage's chunk bounds of each tilemap it
		// drew in its last render (TilemapDrawCache.h; a render without drawn 2D items keeps none), and its scratch flags of
		// the chunks that meet the view. CPU state; a device loss's release drops it with the rest of the state, and the next
		// render rebuilds it.
		std::vector<Detail::TilemapDrawCache> TilemapCaches{};
		std::vector<uint8_t> TilemapChunksDrawn{};
		// M26 (C26.1, C-PART; decision 7): the Particles pass's plan of the render (ParticlePass.h), and M33's flipbooks of its
		// emitters (Docs/Decisions/0048-m33-particle-look.md decision 5). CPU state reused by every render, keeping room for at
		// most ParticlePass::MaxQuadsPerBatch quads after it (RecordParticles); a device loss's release drops it with the rest
		// of the state.
		ParticlePassPlan ParticlePlan{};
		std::vector<ParticleFlipbook> ParticleFlipbooks{};
		std::vector<ShaderLight> Lights{};
		bool LightLimitLogged = false; // RENDER_LIGHT_LIMIT_EXCEEDED is logged once per renderer
		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 3): the previous render's shaded point and spot lights
		// (LightCullResult::Shaded), which CullLights' hysteresis reads in a render that continues the view's history
		// (CameraData::PreviousViewProjection); any other render clears it first, and a device loss's release drops it.
		std::vector<LightKey> ShadedLightHistory{};
		// M29 (decision 3): the previous render's spot and point shadow plans, which AllocateSpotShadowAtlas' and
		// AllocatePointShadows' hysteresis and stable slots read under the same rule (empty after any other render).
		SpotShadowAtlas SpotShadowHistory{};
		PointShadowSet PointShadowHistory{};
		// M29 (decision 4): the static shadow cache (ShadowPass.h's ShadowMapCache), cleared by a render that does not continue
		// the view's history, by EnsureFrameTargets when it creates or re-acquires a spot or point shadow target, by a shader
		// reload (Render's pipeline-generation check) and, with the state, by a device loss's release.
		ShadowMapCache ShadowCache{};
		// M23 (C23.1): the view's instance records, reused by every Render (stream A: the opaque draws', then the transparent
		// draws', the shadow casters' and the selection's, written into InstanceBuffer by RecordViewSetup), and
		// RENDER_POINT_SHADOW_BUDGET logged once per renderer (stream B).
		std::vector<InstanceRecord> Instances{};
		bool PointShadowLimitLogged = false;
		// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 16; stream Q-B): the view's copies of its probes'
		// mirrors (Private/ProbeShading.h, the placement rule's place 2), and whether the probes a view dropped (beyond its
		// limits, or a reflection probe whose cube's format or size differs from the first's) were logged, once per renderer
		// each.
		Utils::ProbeViewResources ProbeResources{};
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; Renderer/SkyLighting.h): the view's sky resources (the
		// placement rule's place 2), created by the first render with a Sky and dropped with the state on a device loss.
		std::optional<SkyViewResources> SkyResources{};
		bool ProbeLimitLogged = false;
		bool ProbeFormatLogged = false;
		// M26 (C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decisions 22 and 29; stream T-C): the view's terrain state
		// (TerrainPass.h, the placement rule's place 2): its chunk meshes, its terrains' constants and sets, and the render's
		// prepared terrains, which the DepthNormal stage prepares and the Forward stage draws again.
		TerrainViewResources TerrainResources{};
		// M47 (Docs/Decisions/0065-m47-water.md decision 3): the view's water records and their sets (WaterPass.h, place 2).
		WaterViewResources WaterResources{};
		// M23 (C23.3, Docs/Decisions/0034-m23-contract.md decision 27; stream C): the deformed items' GPU state (place 2), the
		// next VertexStream value to give a new entry (from 1), and the render count that stamps LastRender. A skinned item
		// whose palette is shorter than its mesh's skin draws its bind pose, which is logged once per renderer
		// (RenderSkinMismatchCode): ReleaseGpuObjects keeps SkinMismatchLogged with the other once-per-renderer flags
		// (SceneRendererRecovery.cpp's kept members, stream C), so a recovered renderer does not warn again.
		std::vector<Detail::SceneRendererDeformedMesh> DeformedMeshes{};
		uint32_t NextVertexStream = 1;
		uint64_t DeformRender = 0;
		bool SkinMismatchLogged = false;
		// The render's items' deformations, one per snapshot item (ResolveItemDeform), cleared at the render's end.
		std::vector<Detail::SceneRendererItemDeform> ItemDeforms{};
		SceneRenderStats Stats{};
		// M18 (C18.4, Docs/Decisions/0029-m18-contract.md decision 44): the debug view the last Render recorded (Lit before the
		// first), which a Render records instead of a debug view whose first pipelines ran out of memory after their trim and
		// retry (SceneRenderer::GetRenderedDebugView); and the views whose switch failed that way, logged once per renderer and
		// view. CPU state that a device loss's release keeps (SceneRendererRecovery.cpp).
		RenderDebugView RenderedDebugView = RenderDebugView::Lit;
		std::array<bool, RenderDebugViewCount> DebugViewFailureLogged{};
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the static path (the placement rule's place 2,
		// SceneRendererStatic.cpp): the prepared cells by their object; the camera's keys and the casters' keys, each with its
		// lookup and the prepared draws or casters that use it, which a cell prepared again refreshes; a key no prepared cell
		// uses lets go of its mirrors' GPU objects (so a scene unload's collection and a trim release them), and the tables
		// start afresh, every cell prepared again, without a static set or once they hold more than twice the keys in use
		// (StaticKeysInUse, both tables') and 256 more; the per-view buckets of visible static records by key and the keys
		// touched, and the shadow faces' (ShadowPass::PrepareStaticFaces), each empty between uses; the view's InstanceIndices
		// (written by RecordViewSetup) and its buffer (t22, grown to them, never shrunk; a device loss's release drops it);
		// the picked image's static cells (AsyncPicker's StaticPickRange); and the entities whose static mesh morphs by its
		// default weights, which this renderer reported once each (kept across a device loss, as the other once-per-renderer
		// reports).
		std::map<const RenderStaticCell*, Detail::SceneRendererStaticCell> StaticCells{};
		std::vector<Detail::SceneRendererStaticKey> StaticKeys{};
		std::map<RenderStaticDrawKey, uint32_t> StaticKeyIndex{};
		std::vector<uint32_t> StaticKeyUses{};
		std::vector<StaticShadowKey> StaticCasterKeys{};
		std::map<RenderStaticDrawKey, uint32_t> StaticCasterKeyIndex{};
		std::vector<uint32_t> StaticCasterKeyUses{};
		size_t StaticKeysInUse = 0;
		std::vector<std::vector<InstanceIndex>> StaticBuckets{}; // M46: each entry with its view's fade (InstanceIndex::Reserved)
		std::vector<uint32_t> StaticTouched{};
		StaticShadowBuckets StaticFaceBuckets{};
		std::vector<InstanceIndex> InstanceIndices{};
		nvrhi::BufferHandle InstanceIndexBuffer{};
		std::vector<StaticPickRange> ImageStaticPicks{};
		std::set<UUID> StaticMorphLogged{};
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F, 3H and 3L; ADR 0060's phase-9 ledger:
		// after M49's): the texture views (the placement rule's place 2, SceneRendererTextureViews.cpp): the slots, each with its
		// child renderer and image, which a device loss's release drops with the state; the view's renders the slots' rate
		// counts (IsTextureViewDue's renderIndex); whether the texture views past MaxTextureViewsPerView were logged (once per
		// renderer, kept across a device loss); the specification's TextureViewsEveryRender (kept across a device loss); and, in
		// a child renderer only, the override its parent sets for the duration of the child's Render (null otherwise).
		std::array<Detail::SceneRendererTextureViewSlot, MaxTextureViewsPerView> TextureViewSlots{};
		uint64_t TextureViewRenders = 0;
		bool TextureViewLimitLogged = false;
		bool TextureViewsEveryRender = false;
		const Detail::TextureViewOverride* TextureViewOverride = nullptr;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; ADR 0060's phase-11 ledger): the view's decals (place
		// 2, Detail::SceneRendererDecals), and whether a view's decals dropped by a failed layer or buffer, or by the cache's
		// full layers, were logged (once per renderer each, kept across a device loss).
		Detail::SceneRendererDecals Decals{};
		bool DecalFailureLogged = false;
		bool DecalLayerLimitLogged = false;
		// M61 (Docs/Decisions/0082-m61-weather.md decisions 3D and 3F; ADR 0060's phase 11 ledger: after M60's and M59's
		// members): the renderer's WeatherConstants (b10 of the forward, mesh prepass and picking sets and the terrain prepass's,
		// created with the other per-view buffers, since every one of those sets binds it, and written by every Render: zero
		// without a Weather); the last render's weather time, the drops' previous time for their motion vectors unless the
		// render starts a new history; and the precipitation occlusion map and its framebuffer (ShadowPass::
		// GetPrecipitationTargetDesc, from the target pool through RetryAfterTrim at the view's first render that draws the
		// face, before any pass records, and kept, whatever the view's size, until a device loss releases it with the state),
		// whose signature the static shadow cache keeps (ShadowMapCache::Precipitation, cleared when the map is created).
		nvrhi::BufferHandle WeatherConstantsBuffer{};
		std::optional<double> PreviousWeatherTime{};
		nvrhi::TextureHandle PrecipitationOcclusionTarget{};
		nvrhi::FramebufferHandle PrecipitationOcclusionFramebuffer{};
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3C; place 2): the view's integrated volumetric fog
		// (VolumetricFogPass::GetVolumeDesc of FogVolumeGrid), its constant buffer and the pass's binding sets, created by
		// PrepareVolumetricFog through RetryAfterTrim at the view's first render that lights a volume and again when its grid's
		// size changes, and dropped with the state by a device loss's release; the volume the last render recorded, null when
		// it recorded none (GetVolumetricFogTexture).
		nvrhi::TextureHandle FogVolume{};
		VolumetricFogGrid FogVolumeGrid{};
		nvrhi::BufferHandle VolumetricFogConstantsBuffer{};
		PassBindingCache VolumetricFogBindings{};
		nvrhi::TextureHandle RecordedFogVolume{};
		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decisions 3C and 3D; ADR 0088's ledger: beside FogVolume): the
		// view's two volume histories (VolumetricFogPass::GetHistoryDesc of FogVolumeGrid, ping-pong), created in the same
		// RetryAfterTrim attempt as the volume and committed with it, and dropped with the state by a device loss's release;
		// FogVolumeHistoryIndex the one holding the last render's light, valid only while FogVolumeHistoryValid: true after a
		// render that recorded the volume and its history, false after a render without the volume (a debug view, the wireframe,
		// the component removed, a texture view's render never touches it), after a failed record, whenever the volumes are
		// created again (a new grid) and in the new state a loss's release makes, so the next render starts afresh;
		// FogVolumeHistoryFrames the renders it holds since it last started afresh (n); the recorded render's unjittered
		// Projection * View, projection kind, far depth and camera clip planes, through which the next reprojects (kept at the
		// record, so a render that returns before recording never moves them: the W66.2 review's finding 1); and its light list
		// and VolumetricFog, against which the next render decides whether the scene that lights the volume changed (decision
		// 4.8's keyed clamp, IsVolumetricFogLightingChanged). FogVolumeHistoryRead: the renders this render's history holds,
		// set by PrepareVolumetricFog (0 for a reset render, whose sample starts the history afresh) and read by
		// RecordVolumetricFog.
		std::array<nvrhi::TextureHandle, 2> FogVolumeHistory{};
		uint32_t FogVolumeHistoryIndex = 0;
		bool FogVolumeHistoryValid = false;
		uint32_t FogVolumeHistoryFrames = 0;
		glm::mat4 FogVolumeHistoryViewProjection = glm::mat4(1.0f);
		bool FogVolumeHistoryOrthographic = false;
		float FogVolumeHistoryFarDepth = 0.0f;
		float FogVolumeHistoryNearClip = 0.0f;
		float FogVolumeHistoryFarClip = 0.0f;
		std::vector<ShaderLight> FogVolumeHistoryLights{};
		RenderVolumetricFog FogVolumeHistoryMedium{};
		uint32_t FogVolumeHistoryRead = 0;

		// The targets of `width` x `height` with their framebuffers.
		[[nodiscard]] Result<Detail::SceneRendererTargets> CreateTargets(uint32_t width, uint32_t height) const;
		// `pointShadowFaceSize`: the PointShadowMaps' face size while a point light is planned (GetPointShadowFaceSize), else 0;
		// M29: `pointShadowHalfFaceSize` the PointShadowMapsHalf's while a Half-tier light is (GetPointShadowHalfFaceSize), else 0.
		[[nodiscard]] Status EnsureFrameTargets(bool picking, bool ao, bool halfAo, uint32_t shadowSize, bool spots, uint32_t pointShadowFaceSize,
			uint32_t pointShadowHalfFaceSize, bool selection, bool overdraw);
		// Clears every binding-set cache that references the targets.
		void ClearTargetBindings();
		// Clears every binding-set cache and the material sets: Render calls it before its first recording with a new
		// generation of the pipeline set (SceneRendererPipelines::GetGeneration), whose binding layouts replaced those the
		// sets were made for.
		void ClearBindings();
		// The material `handle` of this render: its mirror's set, created or found in the material cache; an empty
		// Detail::SceneRendererMaterial (no set: its draws are skipped) when the mirror lacks GPU objects, which the cache reported.
		// Errors: those of the material cache's GetOrCreate (Gpu), with the material named.
		[[nodiscard]] Result<Detail::SceneRendererMaterial> ResolveMaterial(AssetHandle handle);
		// Pass 1: the draws of `snapshot` seen by `camera` into OpaqueDraws and TransparentDraws, culled, resolved and sorted;
		// then (M23) their instance records into Instances and their instanced draws (SceneRendererDraw's Instance and Batch).
		// A material of a culled submesh keeps the set it already has while its mirror is current (R-MATSET,
		// MaterialBindingCache::Keep), so it makes no new set when it re-enters the view; a culled material never gets one.
		// M23 (C23.3, stream C): a deformed item's submeshes are culled by its deformed bounds, and its surviving draws bind
		// its DeformedMeshes entry's vertices with its VertexStream (AcquireDeformedMesh, into frame.Deforms).
		// Returns the first non-finite world matrix's error, after skipping that draw, or a material set's creation error,
		// or a deformation's (ResolveItemDeform, AcquireDeformedMesh), after skipping that item's draws.
		[[nodiscard]] Status PrepareDraws(Detail::SceneRendererFrame& frame, const RenderSnapshot& snapshot, const CameraData& camera);
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): PrepareDraws' work into `opaque` and `transparent`:
		// the main view's without `mirror`; with it a mirror view's, culled by `camera` (its cull camera), without `mirror`'s
		// excluded entity and the submeshes wholly behind its clip plane, counting no culled submesh in Stats, its instance
		// records appended to Instances after those already there.
		[[nodiscard]] Status PrepareViewDraws(Detail::SceneRendererFrame& frame, const RenderSnapshot& snapshot, const CameraData& camera,
			std::vector<Detail::SceneRendererDraw>& opaque, std::vector<Detail::SceneRendererDraw>& transparent, const Detail::SceneRendererMirrorCull* mirror);
		// M23 (C23.3, decision 27; stream C): resolves ItemDeforms[index] (a valid mesh handle) once per render from the item's
		// mesh mirror (GetMesh, which may upload: the caller holds no mirror reference across it), logging a palette shorter
		// than a skin once per renderer (RenderSkinMismatchCode; an empty palette is the bind pose without a warning). Errors,
		// with the item Skipped: InvalidArgument for a palette matrix or a morph weight that is not finite.
		[[nodiscard]] Status ResolveItemDeform(const RenderSnapshot& snapshot, size_t index);
		// M23 (C23.3): the DeformedMeshes entry of the resolved, deformed ItemDeforms[index], acquired once per render: the
		// first entry of the item's Entity and Mesh this render has not acquired, or a new one with the next VertexStream, its
		// buffers created or grown for the item's mesh (a new mesh version deforms afresh), its index added to frame.Deforms.
		// Errors, with the item Skipped: those of GraphicsDevice::CreateBuffer (Gpu), naming the entity.
		[[nodiscard]] Result<size_t> AcquireDeformedMesh(Detail::SceneRendererFrame& frame, size_t index);
		// M23 (C23.3): what the draws of snapshot items `indices` bind (SkinningPass.h's DeformedVertexSource), acquiring
		// the deformed ones' entries (their errors kept in frame), for the shadow casters and the selection mask.
		[[nodiscard]] std::vector<DeformedVertexSource> PrepareVertexSources(Detail::SceneRendererFrame& frame, std::span<const size_t> indices);
		// M23 (C23.3): the draws of the DeformedMeshes entry `entry` are not recorded this render (its dispatch failed): the
		// camera's draws of its VertexStream, and the shadow casters' and the selection's batches that bind its vertices.
		void SkipDeformedDraws(Detail::SceneRendererFrame& frame, const Detail::SceneRendererDeformedMesh& entry);
		// M23 (C23.3): releases the DeformedMeshes entries the last render did not acquire, and the render's ItemDeforms.
		void ReleaseUnusedDeforms();
		// Passes 4, 7 and 9: `draws` with the pipelines of `pass` (the forward ones of `view`) and the view set `viewSet`, one
		// instanced draw per batch of `draws` (M23, R-INST).
		// M42: with `target`, a mirror view's draws into its framebuffer and scissor, added to no SceneRenderStats count.
		void RecordMeshPass(nvrhi::ICommandList& commandList, Detail::SceneRendererMeshPass pass, std::span<const Detail::SceneRendererDraw> draws, nvrhi::IBindingSet& viewSet,
			RenderDebugView view, RenderPassCounters& counters, const Detail::SceneRendererMeshTarget* target = nullptr);
		// Drops what the render did not use from every binding-set cache.
		void ReleaseUnusedBindings();
		// M23 (C23.1, R-INST): grows InstanceBuffer, the view's Instances structured buffer (null after a device loss's
		// release, so the next Render creates it again), to hold Instances (at least one record, so every set binds a buffer).
		// Errors: Gpu when the buffer cannot be created (the previous one stays).
		[[nodiscard]] Status EnsureInstanceBuffer();
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3; SceneRendererStatic.cpp): the start of the Prepare stage:
		// the snapshot's static set's records acquired (GpuResourceCache::AcquireStaticRecords) and each of its cells
		// prepared for this renderer when it was not or a mirror it depends on changed (PrepareStaticCell), into
		// frame.StaticCells; the cells the set no longer holds released. Without a set, or when its records cannot be
		// acquired (the error kept in frame), nothing static is drawn.
		// M49 (decision 3F): the snapshot's Foliage items' cells, in snapshot order then cell order, appended after the static set's
		// cells as one set (the records of both acquired together), each reference marked Foliage.
		void PrepareStaticSet(Detail::SceneRendererFrame& frame);
		// M58 (decision 3F): ensures UiMaskBuffer holds at least CountUiMaskRecords(snapshot.Ui) slots, creating or doubling it
		// (at least UiMaskInitialRecords) through RetryAfterTrim before the passes record; nothing when the list masks nothing
		// or the buffer is large enough. Errors: InvalidArgument past 2^20 slots, or the creation's; the current buffer is
		// kept, and the Ui pass's masked runs beyond its capacity draw nothing.
		[[nodiscard]] Status PrepareUiMasks(const RenderSnapshot& snapshot);
		// M49 (decisions 3F and 3L): the cells of the snapshot's Foliage items whose instances load, the cache's
		// (GpuResourceCache::GetFoliageCells: built once per instances version, entity, World bits and layers, and shared by the
		// renderers), each build once. Appends them to CombinedStaticSet in snapshot order and counts them and their instances
		// into frame (FoliageCellCount, FoliageInstances).
		void PrepareFoliageCells(Detail::SceneRendererFrame& frame);
		// M49 (the W49.3 review's finding 9): PrepareStaticSet's storage, kept with its capacity across frames and emptied at
		// its end, so no cell reference outlives the frame: the snapshot's static cells then the foliage cells, as one set, and
		// the first cell of each foliage build taken this frame.
		RenderStaticSet CombinedStaticSet{};
		std::vector<const RenderStaticCell*> TakenFoliageBuilds{};
		// M43: `cell` prepared for this renderer: its items' camera draws (PrepareViewDraws' rule: the submeshes with indices,
		// each with its material's variants), its shadow casters (ShadowPass::AppendStaticItemCasters), its boxes and the
		// mirrors it reads, the keys interned into StaticKeys and StaticCasterKeys; an item whose mesh morphs by its default
		// weights draws undeformed, reported once per entity (StaticMorphLogged).
		[[nodiscard]] Detail::SceneRendererStaticCell PrepareStaticCell(const Ref<const RenderStaticCell>& cell);
		// M43: the uses of the keys of `cell` (a prepared cell about to be dropped or replaced) released: a key left unused
		// lets go of the GPU objects it holds and keeps its place in its table.
		void ReleaseStaticCellKeys(const Detail::SceneRendererStaticCell& cell);
		// M43: every prepared cell and both key tables dropped.
		void ClearStaticKeys();
		// M43: the static draws of the view of `camera` (with `mirror`, a mirror view's, as PrepareViewDraws) into `opaque` (one
		// per visible key, before the dynamic draws, their indices appended to InstanceIndices) and `transparent` (one per
		// visible Blend submesh, its record in Instance until PrepareViewDraws orders them): each cell classified by its box
		// (ClassifyStaticCell, the mirror's clip plane), a culled one adding its submesh draws to CulledSubmeshes (main view)
		// and keeping its materials' sets (R-MATSET), the draws of a partial cell tested one by one with IsOutsideView (and
		// the clip plane), as the dynamic path tests them. `materials` and `culledMaterials` are PrepareViewDraws'; `status`
		// takes the first error (a non-finite item, a material set's creation). M46 (W46.4): each visible item's levels are the
		// view's (SelectViewMeshLod by its camera, a mirror view's own), one draw per level and its fade in the item's entries;
		// a cell beyond every item's CullDistance is culled by distance whole; the counters follow the dynamic path's.
		void AppendStaticViewDraws(Detail::SceneRendererFrame& frame, const CameraData& camera, const Detail::SceneRendererMirrorCull* mirror,
			std::vector<Detail::SceneRendererDraw>& opaque, std::vector<Detail::SceneRendererDraw>& transparent,
			std::map<AssetHandle, Detail::SceneRendererMaterial>& materials, std::set<AssetHandle>& culledMaterials, Status& status);
		// M43: the static casters' draws of every shadow face the frame plans (ShadowPass::PrepareStaticFaces), their indices
		// appended to InstanceIndices, into frame.StaticShadows. M46 (W46.4): `view`, the dynamic casters' (its camera chooses
		// the casters' levels, its wind the faces' wind).
		void PrepareStaticShadows(Detail::SceneRendererFrame& frame, const ShadowCasterView& view);
		// M43: copies of the static set's items whose entity the snapshot selects, in cell order then item order (the
		// selection mask's static items, SelectionPass::PrepareDraws).
		[[nodiscard]] std::vector<MeshDrawItem> CollectSelectedStaticItems(const Detail::SceneRendererFrame& frame) const;
		// M43: the end of the Prepare stage: InstanceIndexBuffer grown to InstanceIndices (at least 64 entries, so every set binds
		// one); when it cannot grow, every static draw of the render is dropped (the camera's, the mirror views' and the shadow
		// faces') and the error is kept, an earlier buffer bound. Errors: Gpu when no buffer exists and none can be created.
		[[nodiscard]] Status EnsureInstanceIndexBuffer(Detail::SceneRendererFrame& frame);
		// M43: drops every static draw of the render (a failed InstanceIndices buffer's growth): no static item or cell is
		// then visible in the render's stats.
		void DropStaticDraws(Detail::SceneRendererFrame& frame);
		// M43: the static records a view's sets bind at t21: the frame's static record buffer, or the view's Instances in its
		// place (nothing reads it then).
		[[nodiscard]] nvrhi::IBuffer* GetStaticInstancesBinding(const Detail::SceneRendererFrame& frame) const;
		// What Render records between the Prepare stage and the Deform stage: the per-view constants the Prepare stage made
		// (frame's View, Environment and Shadow, the packed Lights and the instance records), then the clears of SceneColor (the camera's
		// ClearColor), SceneDepth (0, the far plane), SceneNormals and, for a picking view, EntityId.
		void RecordViewSetup(Detail::SceneRendererFrame& frame);

		// M18 (C18.1, decision 1): Render's stage functions, one per RenderStage, called in that order between
		// RenderRecordingContext::BeginStage and EndStage; each records its stage's declared passes in their declared order,
		// or none, keeping partial errors in frame.FirstError. Stream A owns Prepare to LdrPost (SceneRenderer.cpp), stream F
		// SceneOverlay, Output and EditorOverlay (SceneRendererOutput.cpp).
		// Prepare (CPU): validates the snapshot, culls and sorts the draws, packs the lights, plans the shadows, writes the
		// per-view constants and ensures the frame's targets at the scene resolution. An error returned here is one of
		// Render's errors before recording: Render returns it and records nothing.
		[[nodiscard]] Status RecordPrepareStage(Detail::SceneRendererFrame& frame);
		// M23 (C23.3, decision 27; stream C): the Skinning pass, one dispatch per entry of frame.Deforms in one Record (one
		// pass scope for the stage, W23.3's integration), each writing the item's DeformedMeshes entry; an entry whose
		// dispatch fails keeps its error in frame.FirstError and its draws are skipped this render (SkipDeformedDraws).
		// Records nothing without a deformed item.
		void RecordDeformStage(Detail::SceneRendererFrame& frame);
		void RecordShadowsStage(Detail::SceneRendererFrame& frame);
		void RecordDepthNormalStage(Detail::SceneRendererFrame& frame);
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3E): in the Prepare stage, after the mesh draws, a view
		// with a camera and terrains whose prepass records (not the Overdraw data view's without picking) or that draws shadow
		// maps prepares its terrains (TerrainPass::Prepare into TerrainResources, its first error kept), listing the shadow
		// chunks when it draws shadow maps; then, with the other shadow casters, the terrains' faces (frame.TerrainShadows) and
		// their origins.
		void PrepareTerrains(Detail::SceneRendererFrame& frame);
		void PrepareTerrainShadows(Detail::SceneRendererFrame& frame);
		// M61 (Docs/Decisions/0082-m61-weather.md decisions 3D and 3F): in the Prepare stage, after the camera and before any
		// pass records: the view's weather (frame.Weather, Precipitation, PrecipitationOcclusion, WeatherGeometry and
		// WeatherView) from the snapshot's Weather and Wind and the camera's position, its previous time from
		// PreviousWeatherTime, and, for a view that draws drops or wetness, the occlusion map (PrecipitationOcclusionTarget)
		// through RetryAfterTrim. A map that cannot be created keeps its error and leaves the view without a Weather this render
		// (nothing drops, nothing wets).
		void PrepareWeather(Detail::SceneRendererFrame& frame);
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3C): in the Prepare stage, after PrepareWeather and before the
		// fog's constants: a Lit main view with a camera outside the wireframe whose Fog is enabled and whose snapshot's
		// VolumetricFog is enabled lights a volume (frame.VolumetricFog, VolumeGrid, VolumeConstants): its grid over the scene
		// resolution, the volume and its constants created or resized through RetryAfterTrim. A volume that cannot be created
		// keeps its error and leaves the view with the analytic fog this render; a texture view's or a mirror view's render
		// has none.
		void PrepareVolumetricFog(Detail::SceneRendererFrame& frame);
		// M64: the Ambient stage's VolumetricFog row after the sky's lighting, for a view that lights a volume: the pass into
		// FogVolume. An error is kept as frame's, and the view then fogs analytically (its FogConstants' two fields cleared).
		void RecordVolumetricFog(Detail::SceneRendererFrame& frame);
		// M64: the volume a fogged layout binds for `frame`: the view's when it lights one, else the neutral volume.
		[[nodiscard]] nvrhi::ITexture* GetFogVolumeBinding(const Detail::SceneRendererFrame& frame) const;
		// M61: the texture t28 binds for `frame`: the occlusion map when the view draws its face, else the pipeline set's empty
		// atlas (depth 0: nothing occludes).
		[[nodiscard]] nvrhi::ITexture* GetPrecipitationOcclusionBinding(const Detail::SceneRendererFrame& frame) const;
		// M61: the Shadows stage's maps (RecordShadowsStage before M61), the occlusion face included.
		void RecordShadowMaps(Detail::SceneRendererFrame& frame);
		// M61 (decision 3D): the Sprites stage's Precipitation row after the particles, for a view that draws them: the drops
		// and splashes into ForwardFramebuffer and, with frame.Taa, the drops' motion into PrecipitationVelocityFramebuffer,
		// with the view's forward set (ViewBindings). An error is kept as frame's.
		void RecordPrecipitation(Detail::SceneRendererFrame& frame);
		// M61: the view's forward set (RecordForwardStage's desc, from ViewBindings), which the Precipitation pass and the lit
		// particles bind. Errors: InvalidState without the light clusters or the probe constants; the set's creation's.
		[[nodiscard]] Result<nvrhi::IBindingSet*> GetViewForwardSet(const Detail::SceneRendererFrame& frame);
		// M26 (C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 22, stream T-C): the end of the DepthNormal stage,
		// whenever the mesh prepass records: with terrains prepared (M54: by PrepareTerrains), records the TerrainDepthNormal row
		// into the prepass's framebuffer, or the picking prepass's when picking, with the view's terrain prepass set
		// (ViewBindings).
		void RecordTerrainDepthNormal(Detail::SceneRendererFrame& frame);
		void RecordAmbientStage(Detail::SceneRendererFrame& frame);
		// M23 (C23.1, decision 5; stream C): the end of the Ambient stage. Computes frame.Clusters at the scene resolution,
		// makes LightClusterConstantsBuffer and grows LightClusterBuffer to the grid (EnsureLightClusterBuffers), then records
		// the LightClusters pass, which writes the clustered constants, when Quality.ClusteredLights is on, the light list
		// holds a point or spot light (with directional lights alone every cluster would hold the whole list) and a pass reads
		// the masks (the Lit view's forward passes with a camera, or the LightCount view); otherwise, or when the pass cannot be
		// recorded (its error kept), it writes the brute-force constants. Without both buffers (their creation error kept) it
		// writes nothing, and the forward passes and the data views' composite, which bind them, are skipped.
		void RecordLightClusters(Detail::SceneRendererFrame& frame);
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; SceneRendererSky.cpp): the Prepare stage's sky inputs
		// (after the environment's), the Ambient stage's SkyLighting rows (its end) and the Sky pass of a view (the main view's,
		// or a mirror slot's with its framebuffer, constants and scissor; M64: with the view's volume, GetFogVolumeBinding, or a
		// mirror slot's neutral one).
		void PrepareSky(Detail::SceneRendererFrame& frame, const RenderSnapshot& snapshot, const CameraData& camera, bool lit);
		void RecordSkyLighting(Detail::SceneRendererFrame& frame);
		// M45's W45.3: the ProbeRelight row (SceneRendererSky.cpp), at the end of RecordSkyLighting.
		void RecordProbeRelight(Detail::SceneRendererFrame& frame);
		[[nodiscard]] Status RecordSky(nvrhi::ICommandList& commandList, nvrhi::IFramebuffer& framebuffer, nvrhi::IBuffer& viewConstants, nvrhi::IBuffer& fogConstants,
			nvrhi::ITexture& fogVolume, const std::optional<nvrhi::Rect>& scissor);
		// LightClusterConstantsBuffer when it is null, and LightClusterBuffer when it is null or holds fewer than
		// `clusterCount` clusters of `wordCount` words (LightClusterPass's descs; M29: the grid's WordCount), each replacing
		// the member only when its creation succeeded. Errors: those of GraphicsDevice::CreateBuffer (Gpu).
		[[nodiscard]] Status EnsureLightClusterBuffers(uint32_t clusterCount, uint32_t wordCount);
		// The planar reflections' mirror views first (RecordPlanarReflections), then the main view's forward passes.
		void RecordForwardStage(Detail::SceneRendererFrame& frame);
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the forward set 0 of a view (Private/ForwardPipelines.h)
		// with the frame's shadows, environment, probes and dissolve noise, and the view's own `viewConstants`, `fog`, `lights`,
		// light clusters (`clusterConstants`, `clusterMasks`), occlusion and linear depth, `sceneNormals` and the planar
		// reflections it samples (the neutral black texture for a slot without one); M59: and its `decals` (GetDecalBindings); M64
		// (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): and its `fogVolume` at t29 (GetFogVolumeBinding, or the
		// neutral volume for a mirror view).
		[[nodiscard]] nvrhi::BindingSetDesc MakeForwardSetDesc(const Detail::SceneRendererFrame& frame, nvrhi::IBuffer* viewConstants, nvrhi::IBuffer* fog,
			nvrhi::IBuffer* lights, nvrhi::IBuffer* clusterConstants, nvrhi::IBuffer* clusterMasks, nvrhi::ITexture* occlusion, nvrhi::ITexture* linearDepth,
			nvrhi::ITexture* sceneNormals, const std::array<nvrhi::ITexture*, MaxPlanarReflectionsPerView>& planarReflections,
			const Detail::SceneRendererDecalBindings& decals, nvrhi::ITexture* fogVolume) const;
		// M42 (decision 3; SceneRendererReflections.cpp): the end of the Prepare stage, after the main view's draws, shadow
		// casters and selection: the snapshot's planar reflections that the view draws, ranked and capped
		// (RankPlanarReflections; the drops logged once per renderer), each prepared in its slot (PrepareReflectionSlot) or,
		// when its objects or the view's probe constants cannot be created, falling back (the error kept, counted as dropped);
		// then the main view's records of a drawn reflection's entity flagged with its slot (DrawFlagPlanarReflection) and
		// frame.PlanarReflections written.
		// In a view other than a Lit view with a camera outside the wireframe, every reflection is culled.
		void PreparePlanarReflections(Detail::SceneRendererFrame& frame);
		// M42: the mirror view of snapshot reflection `item` (its world plane `plane`, its glass's rectangle `rect` on the main
		// view) in `slot`: its camera, scissor, GPU objects (EnsureReflectionSlot), draws (PrepareViewDraws), light list,
		// constants, fog and cluster grid. Errors: those of EnsureReflectionSlot, with the slot not drawn.
		[[nodiscard]] Status PrepareReflectionSlot(Detail::SceneRendererFrame& frame, Detail::SceneRendererReflectionSlot& slot, size_t item,
			const PlanarReflectionPlane& plane, const PlanarReflectionScreenRect& rect);
		// M42: `slot`'s GPU objects for a `width` x `height` reflection of `mipCount` levels: its colour (replaced at another
		// size or chain), the scratch of that size (found or created), its framebuffers, its constant buffers and light list,
		// and its cluster buffers grown to `clusters`. Errors: those of the pool, the framebuffer and the buffer creations (Gpu).
		[[nodiscard]] Status EnsureReflectionSlot(Detail::SceneRendererReflectionSlot& slot, uint32_t width, uint32_t height, uint32_t mipCount,
			const LightClusterGrid& clusters);
		// M42: the Forward stage's mirror views, slot by slot, each under its one row PlanarReflection<k>, which times its whole
		// view: the clears, the prepass and TerrainDepthNormal, the slot's light clusters (LightClusterPass::RecordInRow), then
		// ForwardOpaque, TerrainForward, the skybox, ForwardTransparent, the particles and the mip chain. A slot's error is the
		// render's; its reflection then holds what was recorded.
		void RecordPlanarReflections(Detail::SceneRendererFrame& frame);
		// M42: releases the slots the last render did not draw and the scratch it did not use, and the drawn slots' unused
		// terrain resources; called at the render's end.
		void ReleaseUnusedReflections();
		// M26 (C26.1, R-SSR; Docs/Decisions/0037-m26-contract.md decision 18, stream X-D): the SSR row, after the skybox and before
		// the transparent pass, with frame.Ssr: SsrPass::Record of the view's SceneDepth, SceneNormals, SceneRoughness, depth
		// pyramid, SceneColor (with SsrFramebuffer) and SsrColor, and the forward passes' specular inputs (the view's
		// constants, frame's occlusion, its depth and environment cube, and the reflection probes' cubes or the neutral array).
		// A record error is the render's, and SceneColor keeps the forward passes' image.
		void RecordSsr(Detail::SceneRendererFrame& frame);
		// M47 (Docs/Decisions/0065-m47-water.md decision 3): with frame.Water, after the skybox and before SSR: the copy of
		// SceneColor into WaterRefraction (row WaterRefraction), then WaterPass::RecordSurface (row Water) with the forward set
		// `forwardDesc` with SceneNormals and the ambient occlusion swapped for the neutral textures, the depth pyramid and the
		// surfaces' framebuffer (the picking one with frame.Picking); frame.WaterSurfaces counts the snapshot's waters when it
		// succeeds. An error is the render's, and nothing of the water is drawn.
		void RecordWater(Detail::SceneRendererFrame& frame, const nvrhi::BindingSetDesc& forwardDesc);
		// M47: WaterRefraction at the scene resolution, the surfaces' framebuffer (with `picking` the picking one, with EntityId),
		// and the depth pyramid's ViewDepth when GTAO and SSR did not create it, each created when missing. Errors: those of the
		// pool and the framebuffer creations (Gpu).
		[[nodiscard]] Status EnsureWaterTargets(bool picking);
		// M47 (W47.3): first in HdrPost, before TAA: with the Water pass's surfaces drawn and the camera's near plane possibly
		// under a water (IsNearPlaneUnderWater), WaterPass::RecordUnderwater under the Underwater row into SceneColor
		// (UnderwaterFramebuffer, created when missing) with the Water pass's view set and the pass's own set over SceneDepth
		// (WaterPass::PrepareUnderwater, taken before the row begins); frame.Underwater says it recorded. An error is the
		// render's, SceneColor keeps its image, and a framebuffer or set that cannot be created leaves no Underwater row.
		void RecordUnderwater(Detail::SceneRendererFrame& frame);
		// M26 (stream X-D): SsrColor and SsrFramebuffer at the scene resolution (Targets), and the depth pyramid's ViewDepth when
		// GTAO did not create it, each created when missing. M32: SsrColor at the trace image's size (SsrPass::GetTraceSize with
		// `halfResolution`), replaced when it has another size; the tile list when missing or too small for the trace image's
		// tiles; the arguments buffer when missing. Errors: those of the pool, the framebuffer and the buffer creations (Gpu,
		// OutOfMemory after its trim and retry).
		[[nodiscard]] Status EnsureSsrTargets(bool halfResolution);
		// M32 (decision 13): the SSR area of the render the timing slot `slot` last held, which has completed: its readback's
		// counts when that render recorded SSR, unavailable when it did not (or the map failed); nullopt when no render used
		// the slot since its last collection. Clears the slot's flags.
		[[nodiscard]] std::optional<RenderSsrAreaSample> CollectSsrArea(uint32_t slot);
		// M21's Sprites pass (Docs/Decisions/0032-m21-contract.md decision 4): in a Lit view with a camera (not the wireframe),
		// the snapshot's sprites in its draw order, one QuadBatcher quad each in world space (Asset/SpriteGeometry.h's quad of
		// the frame or texture this stage resolves through the GpuResourceCache, the camera's view-projection, the Point
		// sampler, Color as the quad's colour), with the Hdr pipeline into SceneColor depth-tested against SceneDepth, under
		// the Sprites row; a sprite whose quad lies wholly outside the view is culled. C21.2's tilemaps draw in the same order,
		// each before Sprites[DrawPosition], their tiles' quads appended by AppendTilemapQuads. C21.2 (decision 22): when a
		// drawn quad is lit, the Lights2D pass first (RecordLights2D), then the quads in runs of one lit-ness
		// (RecordSpriteQuads). M21's milestone review: at most SceneRenderer::MaxTileQuadsPerView tiles a render (the rest are
		// counted in Stats.DroppedTiles and logged once per renderer); a render without drawn 2D items releases every tilemap
		// cache, and every render releases its outsized quad vectors (ReleaseOutsizedSpriteQuads).
		// M26 (C26.1, decision 7): the stage then draws the particles (RecordParticles), whatever the sprites drew.
		void RecordSpritesStage(Detail::SceneRendererFrame& frame);
		// The sprites and tilemaps of RecordSpritesStage, with C21.2's 2D lights (the Sprites and Lights2D rows).
		void RecordSpritesAndTilemaps(Detail::SceneRendererFrame& frame);
		// M26 (C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 7): the Particles row, in a Lit view with a camera
		// (not the wireframe) whose snapshot holds particles: M33's flipbooks resolved into ParticleFlipbooks
		// (Docs/Decisions/0048-m33-particle-look.md decision 5: each emitter's Sheet through the AssetManager, a missing or
		// failed one reported as the sprites' are, and its texture's size through the GpuResourceCache), PlanParticlePass of
		// the snapshot's ParticleEmitters and Particles with the frame's camera into ParticlePlan, then the Particles pass's
		// Record into ParticleColorFramebuffer and, with frame.Taa, ParticleVelocityFramebuffer, with the view's constants,
		// SceneDepth, ParticleBindings, the Linear sampler and the Point one in pixel-art mode (ParticlePass.h). A plan without
		// quads records nothing (no row). A planning or recording error is kept as frame's error; the plan keeps room for at
		// most ParticlePass::MaxQuadsPerBatch quads afterwards.
		void RecordParticles(Detail::SceneRendererFrame& frame);
		// M33 (decision 5): ParticleFlipbooks for `emitters`: empty when none has a Sheet, else one per emitter, each with a
		// Sheet resolved to its texture and its range's texture rectangles (none for a sheet that is missing, fails to load or
		// whose range does not fit it).
		void ResolveParticleFlipbooks(std::span<const ParticleEmitterItem> emitters);
		// C21.2 (decision 22): appends `quad` to SpriteQuads and its lit-ness to SpriteQuadLit, in the 2D draw order.
		void AddSpriteQuad(const QuadDraw& quad, bool lit);
		// M21 (C21.2, decision 24): appends to SpriteQuads the quads of `tilemap`'s tiles that the Sprites stage draws, in the
		// tilemap's draw order (Asset/TilemapDrawOrder.h): every tile of each chunk whose bounds (TilemapCaches, rebuilt when
		// stale) meet the clip volume of `viewProjection`, each the quad of the sprite TilemapRendererComponent.h describes,
		// its sheet resolved through `resolveSheet` (the stage's sheets of the render: null for one that is missing or fails
		// to load, reported there). A tilemap that is missing or fails to load draws nothing and is reported with
		// GetOrPlaceholder's codes; a non-finite world matrix or PixelsPerUnit draws nothing and is kept as frame's error.
		// M21's milestone review: once the render has drawn MaxTileQuadsPerView tiles (TileQuadsDrawn), a further tile adds no
		// quad and counts in TileQuadsDropped.
		void AppendTilemapQuads(Detail::SceneRendererFrame& frame, const TilemapItem& tilemap, const glm::mat4& viewProjection,
			const std::function<const SpriteSheetData*(AssetHandle)>& resolveSheet);
		// M21 (C21.2, decision 24): drops the tilemap caches the render did not draw, and clears the others' Used flags.
		void ReleaseUnusedTilemaps();
		// M21's milestone review: releases each of the Sprites stage's quad vectors (and its chunk flags) whose capacity a render
		// grew past QuadBatcher::MaxQuadsPerRecord quads, so an outsized render keeps no memory after it.
		void ReleaseOutsizedSpriteQuads();
		// C21.2: the Lights2D targets and their framebuffers at the scene resolution (Targets), created when missing.
		// Errors: those of the pool and the framebuffer creation (Gpu, OutOfMemory after its trim and retry).
		[[nodiscard]] Status EnsureLights2DTargets();
		// C21.2, the Lights2D row, recorded when a quad of SpriteQuads is lit: Lights2DNormals cleared to the flat normal and,
		// when a lit quad has a normal map, every lit quad's normal drawn into it in draw order (the QuadBatcher's Normals
		// pipeline); then Lights2DLight cleared and the lights the view draws added (Lights2DPass: the snapshot's Lights2D that
		// reach the view of `viewProjection`, in their order, at most MaxVisibleLights2D, the first skip logged once per
		// renderer). Returns the light accumulation the lit quads sample, or null when no quad is lit, or when its targets or
		// its pass failed (the error kept in frame.FirstError).
		[[nodiscard]] nvrhi::ITexture* RecordLights2D(Detail::SceneRendererFrame& frame, const glm::mat4& viewProjection);
		// C21.2, the Sprites row: SpriteQuads in their order, each run of one lit-ness one QuadBatcher record (Hdr, or HdrLit
		// sampling `light`); a lit run without `light` is not drawn (RecordLights2D kept its error).
		void RecordSpriteQuads(Detail::SceneRendererFrame& frame, const glm::mat4& viewProjection, nvrhi::ITexture* light);
		// M47's Underwater pass, M26's Taa pass (RecordTaa), M60's DepthOfField pass (RecordDepthOfField), then Bloom, then
		// M26's Exposure pass (RecordExposure).
		void RecordHdrPostStage(Detail::SceneRendererFrame& frame);
		// M26 (C26.1, R-TAA; decisions 10 and 17, stream X-C): the TAA row, with frame.Taa: Targets.TaaHistory created when
		// missing (EnsureTaaHistory), then the Taa pass resolving SceneColor against the view's history (from scratch when the
		// snapshot's history was reset, CameraData::PreviousViewProjection empty, or TaaHistoryValid is false) into the other
		// history image, which it copies back into SceneColor for bloom, exposure and the tonemap. Sets TaaHistoryIndex and
		// TaaHistoryValid; without frame.Taa only clears TaaHistoryValid. A creation or record error is the render's, and the
		// chain then reads the unresolved SceneColor.
		void RecordTaa(Detail::SceneRendererFrame& frame);
		// M26 (stream X-C): Targets.TaaHistory at the scene resolution when they are missing, clearing TaaHistoryValid.
		// Errors: those of the pool (Gpu, OutOfMemory after its trim and retry).
		[[nodiscard]] Status EnsureTaaHistory();
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decisions 3E and 3F): the DepthOfField row, after the TAA row, when the
		// render applies a lens (Utils::GetAppliedLens in SceneRenderer.cpp) with DepthOfField through a perspective camera:
		// its targets created when missing (EnsureDepthOfFieldTargets), then the pass from the camera's lens
		// (MakeDepthOfFieldConstants at the scene resolution). A creation or record error is the render's (§8.14 item 7: the
		// host trims), and the chain then reads the unblurred SceneColor; the next render tries again.
		void RecordDepthOfField(Detail::SceneRendererFrame& frame);
		// M60: Targets' DepthOfFieldHalf and DepthOfFieldColor at the scene resolution when any is missing, each replaced only
		// when every creation succeeded. Errors: those of the pool (Gpu, OutOfMemory after its trim and retry).
		[[nodiscard]] Status EnsureDepthOfFieldTargets();
		// M26 (C26.1, R-AEX; decisions 10 and 15, stream X-A): the Exposure row, with ExposureMode Auto in a Lit view outside the
		// wireframe and pixel-art mode (where Auto acts as Manual), from the view's exposure buffers (EnsureExposureBuffers),
		// resetting the adapted exposure when the snapshot's history was reset (CameraData::PreviousViewProjection empty) or
		// ExposureValid is false; sets frame.AdaptedExposure and ExposureValid. A creation or record error is the render's,
		// and the Tonemap stage then exposes manually.
		void RecordExposure(Detail::SceneRendererFrame& frame);
		// M26 (stream X-A): ExposureHistogramBuffer and ExposureStateBuffer when they are null (ExposurePass's descs), each
		// replacing the member only when its creation succeeded. Errors: those of GraphicsDevice::CreateBuffer.
		[[nodiscard]] Status EnsureExposureBuffers();
		// Tonemap (or the data views' composite); with frame.PixelArt the 2D colour path (decision 7).
		void RecordTonemapStage(Detail::SceneRendererFrame& frame);
		// FXAA, never with frame.PixelArt or a debug view.
		void RecordLdrPostStage(Detail::SceneRendererFrame& frame);
		// Game Text (world, then screen), then M22's Ui (UiPass.h), at the scene resolution into the scene LDR target. M52: in a
		// child renderer the world texts and the World canvases only; in every view only the texts and World canvases whose
		// LayerMask shares a bit with the camera's.
		void RecordSceneOverlayStage(Detail::SceneRendererFrame& frame);
		// The upscale when frame.Output is not the identity (UpscalePass); sets frame's ViewColor, ViewOverlayFramebuffer and
		// ViewOverlayConstants either way.
		void RecordOutputStage(Detail::SceneRendererFrame& frame);
		// Wireframe, the selection outline, the debug lines with annotations, grid and icons, then the labels, at the
		// renderer's size into frame.ViewOverlayFramebuffer. When frame.Output is not the identity they draw over the whole
		// view with the overlay camera (the scene camera whose projection maps the scene's clip volume onto the upscaled
		// scene rectangle, partly outside the view for a cropped scene), so inside the rectangle every overlay lands where
		// that rectangle's viewport would put it; then, when the mapping has a letterbox, the letterbox repaint (the
		// "Letterbox" row, UpscalePass::RecordLetterbox) gives the bars their letterbox colour again, which clips the
		// overlays to the rectangle as its scissor, intersected with the view, would.
		void RecordEditorOverlayStage(Detail::SceneRendererFrame& frame);

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F to 3H and 3L;
		// SceneRendererTextureViews.cpp): the TextureViews rows, first in the Deform stage of a view's own render (never a
		// child's) that draws UI (not a data view): the snapshot's first MaxTextureViewsPerView texture views take the slots in
		// list order (a slot keeps its camera's renderer and history when the list's order moves it), the rest are dropped
		// (logged once per renderer); each due slot (IsTextureViewDue, a slot without an image, a reset history, or every slot
		// with TextureViewsEveryRender) renders its child under its row TextureView<k> and copies the child's image into its own;
		// the slots the snapshot does not list are dropped. Fills frame's TextureViewImages and texture-view counts. A child or
		// image that cannot be created, or a child's render that fails before recording, leaves its slot without an image this
		// render (counted as dropped) and keeps the error as the render's.
		void RecordTextureViews(Detail::SceneRendererFrame& frame);
		// M52: slot `slot`'s child render of `view` (its row open), its history starting afresh with `reset`; returns the child's
		// Render status and sets `recorded` when the child recorded (a partial error keeps its image).
		[[nodiscard]] Status RenderTextureView(Detail::SceneRendererFrame& frame, uint32_t slot, const TextureViewItem& view, bool reset, bool& recorded);
		// M52: slot `slot` ready for `view`: its child created, or resized, at the target's size and its image created at that
		// size, each only when missing or of another size. Errors: those of the creations (Gpu), the slot left without what failed.
		[[nodiscard]] Status EnsureTextureViewSlot(uint32_t slot, const TextureViewItem& view);
		// M52: a child renderer of `width` x `height`: SceneRenderer::Create's renderer, without its recreation registration
		// (decision 3F: a registration cannot be dropped while the registry runs, so the parent's Release could not drop a
		// registered child; the parent's hooks cover it instead). Errors: those of its per-view objects' creation (Gpu).
		[[nodiscard]] Result<Scope<SceneRenderer>> CreateTextureViewRenderer(uint32_t width, uint32_t height) const;
		// M52: OnSubmitted forwarded to every child awaiting it (SceneRendererQueries.cpp).
		void SubmitTextureViews(uint64_t frameIndex, uint64_t submissionId);
		// M52: the children of a render that an exception unwinds await no OnSubmitted either (Render's AbandonOnUnwind).
		void AbandonTextureViews();
		// M52: each child's RenderTargetPool trimmed (the registration's TrimUnused hook, after the parent's own).
		void TrimTextureViews();
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3E): the Prepare stage's decals of a view seen by `camera`
		// (none without `hasCamera`): SelectDecals with the view's history, each kept material's layer
		// (GpuResourceCache::GetDecalLayer with the Decals pass's fill; the decals of a material the cache's full layers refuse
		// are dropped, logged once), the records with the materials' factors, the bounds, the constants and the view's buffers
		// (through RetryAfterTrim). A layer or buffer that fails drops the view's decals for the render, logged once. Runs before
		// the render takes a mirror reference (the creations may trim). Errors: the failure that dropped them.
		[[nodiscard]] Status PrepareDecals(Detail::SceneRendererFrame& frame, const CameraData& camera, bool hasCamera);
		// M59: the DepthNormal stage's Decals row, first in the stage: the view's constants, records and bounds written, then
		// the Decals pass's CSClusters, when the view keeps a decal (Decals.Drawn), which a failure clears (its error kept).
		void RecordDecals(Detail::SceneRendererFrame& frame);
		// M59: the view's decal items when Decals.Drawn, else the neutral ones (`neutral` forces them: mirror views).
		[[nodiscard]] Detail::SceneRendererDecalBindings GetDecalBindings(bool neutral = false) const;
	};

}
