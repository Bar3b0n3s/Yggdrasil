#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/MeshDeform.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Aabb.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/HostImageUpload.h"

#include <glm/glm.hpp>
#include <nvrhi/nvrhi.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

// The GPU mirrors of mesh, texture, material and environment assets (Architecture §7.2, §8.14 item 1). M6 delivered mesh and
// texture uploads through the M5 upload paths: textures through HostImageUpload (Vulkan 1.4 host image copy, staging
// fallback), meshes through GraphicsDevice::CreateBuffer and one command list's writeBuffer. M8 adds materials (their
// constants and resolved textures; the renderer caches one set-1 binding set per material generation, §8.4) and
// environments (the skybox and specular cubes, uploaded through HostImageUpload like textures, and the SH9 irradiance).
// Frozen by the M6 contract; the M8 contract added the material and environment members (Docs/Decisions/0013-m8-decisions.md
// decision 7).

namespace Engine {

	class AssetManager;
	class GraphicsDevice;
	struct FoliageItem;
	struct RenderStaticCell;
	struct RenderStaticSet;

	namespace Detail {

		// M67: a static cell's renderer-independent preparation (Renderer/SceneRendererStaticCell.h).
		struct SceneRendererStaticCell;

	}

	// One submesh of a GPU mesh (MeshSubmesh without the CPU data). M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md
	// decisions 3E and 3L): Lods holds its range of each further level (MeshData::Lods[k].Submeshes[submesh]) into the one
	// index buffer, whose level 0 indices come first (so each IndexOffset is MeshData::Indices' size plus the level's
	// offset into LodIndices), and Bounds covers the submesh's triangles of every level, which the views cull by.
	struct GpuSubmesh
	{
		uint32_t IndexOffset = 0;
		uint32_t IndexCount = 0;
		uint32_t MaterialSlot = 0;
		Aabb Bounds{};
		std::vector<MeshLodRange> Lods{};
	};

	// A mesh's GPU mirror: a vertex buffer of MeshVertex (48 bytes each, §6.8), an attribute buffer and a uint32 index
	// buffer, each in its shader-readable state (keepInitialState: VertexBuffer and IndexBuffer).
	struct GpuMesh
	{
		nvrhi::BufferHandle VertexBuffer{};
		// M23 (C23.1, C-MESH2; Docs/Decisions/0034-m23-contract.md decision 9): vertex binding 1, MeshVertexAttributes (24
		// bytes each), bound at offset 0: the mesh's attribute stream (MeshData::Attributes), or for a mesh without one the
		// cache's shared default stream (TexCoord1 (0, 0), opaque white), which holds at least as many entries as the vertex
		// buffer (MeshData::Vertices then LodVertices; VertexCount stays level 0's), all equal.
		nvrhi::BufferHandle AttributeBuffer{};
		nvrhi::BufferHandle IndexBuffer{};
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decisions 3E, 3G and 3L): vertex binding 3,
		// MeshVertexWind (4 bytes each), bound at offset 0: the mesh's wind stream (MeshData::Wind, then LodWind), or for a mesh
		// without one the cache's shared default stream of zeros, which holds at least as many entries as the vertex buffer.
		// The vertex buffer holds MeshData::Vertices then LodVertices, the attribute stream Attributes then LodAttributes, and
		// the index buffer Indices then LodIndices; the further levels' switch sizes are LodScreenSizes (MeshLod::ScreenSize,
		// strictly decreasing, empty for a mesh without levels), their ranges each GpuSubmesh's Lods.
		nvrhi::BufferHandle WindBuffer{};
		std::vector<float> LodScreenSizes{};
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3D): the mesh's own draw distance (MeshData::CullDistance), which an
		// item or foliage layer without its own CullDistance takes (Renderer/MeshLod.h's ResolveMeshDrawDistance); 0: none.
		float CullDistance = 0.0f;
		// M23 (C23.3, C-SKEL, C-MORPH; Docs/Decisions/0034-m23-contract.md decision 27; stream C): the mesh's skin (a raw
		// buffer of VertexCount MeshSkinVertex, 24 bytes each) and morph deltas (a raw buffer of MorphTargetCount x VertexCount
		// MeshMorphDelta, 36 bytes each, target by target), which the Skinning pass reads, null for a mesh without them; their
		// counts; and the bounds the Prepare stage culls a deformed item with (ComputeMeshDeformBounds, a CPU copy), whose
		// DefaultWeights are the morph targets' defaults the Prepare stage resolves each item's MorphWeights against
		// (ResolveMorphWeights), so they travel with the GPU mesh. A mesh with either also has a VertexBuffer that the Skinning
		// pass can read as a raw buffer (its source vertices), and refuses to upload when its vertices or morph deltas exceed
		// the pass's 32-bit byte offsets (4 GiB). DeformBounds is empty for a mesh with neither.
		nvrhi::BufferHandle SkinBuffer{};
		nvrhi::BufferHandle MorphBuffer{};
		uint32_t SkinJointCount = 0;
		uint32_t MorphTargetCount = 0;
		MeshDeformBounds DeformBounds{};
		uint32_t VertexCount = 0;
		uint32_t IndexCount = 0;
		std::vector<GpuSubmesh> Submeshes{};
		std::vector<AssetHandle> DefaultMaterials{}; // per material slot (MeshMaterialSlot::DefaultMaterial)
		Aabb Bounds{};
		uint64_t Version = 0;       // the asset version it mirrors (AssetManager::GetVersion)
		bool IsPlaceholder = false; // the asset was missing or failed, or its upload failed: this is the placeholder's mirror
	};

	// A texture's GPU mirror: an immutable sampled texture in the ShaderResource state (keepInitialState, ADR 0009 decision 21).
	struct GpuTexture
	{
		nvrhi::TextureHandle Texture{}; // null only when even the placeholder could not be created (draws using it are skipped)
		TextureUploadPath Path = TextureUploadPath::Staging;
		// M23 (C23.1, Docs/Decisions/0034-m23-contract.md decisions 10 and 15): the TextureFormat of the asset whose texels
		// Texture holds (the placeholder's when the placeholder stands in), whether it uploaded as it is or through the decode
		// fallback, whose RGBA8 or R8 texture no longer tells a BC5 normal map from an RGBA8 one: GetMaterial's two-channel
		// normal flag reads it.
		TextureFormat Format = TextureFormat::RGBA8Unorm;
		uint64_t Version = 0;
		bool IsPlaceholder = false;
	};

	// A material's GPU mirror (§8.4 set 1, §8.5): its constants buffer (Shared/MaterialConstants.h, written once per
	// generation) and its five maps resolved to textures, an empty slot bound to White (base colour, metallic-roughness,
	// occlusion), FlatNormal (normal) or Black (emissive), a missing or failed texture to its placeholder; plus the members
	// the renderer selects pipelines and sorts by.
	struct GpuMaterial
	{
		nvrhi::BufferHandle Constants{}; // keepInitialState ConstantBuffer; null only when even the placeholder failed
		nvrhi::TextureHandle BaseColorMap{};
		nvrhi::TextureHandle MetallicRoughnessMap{};
		nvrhi::TextureHandle NormalMap{};
		nvrhi::TextureHandle OcclusionMap{};
		nvrhi::TextureHandle EmissiveMap{};
		Engine::AlphaMode AlphaMode = Engine::AlphaMode::Opaque; // the type is spelled Engine:: (GCC's "changes meaning")
		float AlphaCutoff = 0.5f;
		bool DoubleSided = false;
		// The Flags of Constants (Shared/MaterialConstants.h) as the mirror wrote them. M23 (C23.1, decision 10 of
		// Docs/Decisions/0034-m23-contract.md, stream X): MaterialFlagNormalMapTwoChannel follows the bound normal map's
		// TextureFormat (BC5Unorm), so when a texture change alone changes a flag (a placeholder replaced by a BC5 texture, a
		// Compression setting changed), the mirror writes new constants and takes a new Generation, never keeping stale ones.
		uint32_t Flags = 0;
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3G): the material's wind block, which the
		// renderer writes into a wind draw's instance record (Renderer/MeshWind.h's PackWindResponse); disabled for the Error
		// material.
		MaterialWind Wind{};
		uint64_t Version = 0; // the material asset's version it mirrors
		// A new value whenever the mirror is built or rebuilt (a new material version, or a new version of one of its
		// textures), from one counter of the cache that only increases (starting at 1), so no Generation is ever reused
		// during the cache's lifetime, not even by a mirror that CollectStale released and a later GetMaterial rebuilt: the
		// renderer's binding-set cache keys on (handle, Generation) and can never find a set that holds older textures.
		uint64_t Generation = 0;
		bool IsPlaceholder = false; // the material was missing or failed: this mirrors the Error material
	};

	// An environment's GPU mirror (§8.6): EnvironmentData's cubes as immutable sampled cube textures (every mip,
	// ShaderResource: RGBA16_FLOAT, or for a BC6H cube BC6H_UFLOAT, or RGBA16_FLOAT through the decode fallback on a device
	// without BC support, M23) and its SH9 coefficients (EnvironmentData.h's convention) for EnvironmentConstants.
	struct GpuEnvironment
	{
		nvrhi::TextureHandle Skybox{};
		nvrhi::TextureHandle Specular{};
		uint32_t SkyboxMipCount = 0;
		uint32_t SpecularMipCount = 0;
		std::array<glm::vec3, 9> IrradianceSH9{};
		uint64_t Version = 0;
	};

	// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 16, stream Q-B): an irradiance volume's GPU mirror
	// (Asset/IrradianceVolumeData.h): its probes' SH9 coefficients as a structured buffer of CountX * CountY * CountZ * 9
	// float4 (xyz the coefficient, w 0), probes in the asset's order, which Common/Probes.slang reads trilinearly. M45
	// (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3, "Relit probes"): a relightable volume's relight block too, as a
	// structured buffer of SkyRelightProbeVectors float4 a probe (Shared/SkyConstants.h's layout), which the view's ProbeRelight
	// row reads (Passes/Sky.slang's CSProbeRelight), and its probes' baked constant terms (SH9[0]), from which the view's
	// reflection probes' relit scale is taken; null and empty for a volume without one.
	struct GpuIrradianceVolume
	{
		nvrhi::BufferHandle Probes{};
		uint32_t CountX = 0;
		uint32_t CountY = 0;
		uint32_t CountZ = 0;
		uint64_t Version = 0;
		nvrhi::BufferHandle Relight{};
		std::vector<glm::vec3> ConstantTerms{};
	};

	// M26 (C26.1, R-LUT; decision 15, stream X-B): a LUT's GPU mirror: its table as a Size^3 3D texture, RGBA16_FLOAT (rgb
	// the entry, a 1), ShaderResource, with the domain the tonemap pass maps its input through.
	struct GpuLut
	{
		nvrhi::TextureHandle Texture{};
		uint32_t Size = 0;
		glm::vec3 DomainMin{ 0.0f };
		glm::vec3 DomainMax{ 1.0f };
		uint64_t Version = 0;
	};

	// M26 (C26.1, C-TERR; decision 22, stream T-C): a heightfield's GPU mirror: its samples as a Resolution^2 R16_UNORM
	// texture (sample / 65535, so a shader's height is the texel times HeightScale), ShaderResource, which the terrain's
	// vertex shaders read per chunk vertex (Renderer/TerrainLod.h). M54 (Docs/Decisions/0074-m54-terrain-for-islands.md
	// decision 3D): Holes, its hole samples as a Resolution^2 R8_UINT texture (1 a hole), ShaderResource, uploaded whole with
	// the heights; null for a heightfield without holes. ChunkHeights (decision 3E): per chunk of Renderer/TerrainLod.h's
	// layout (TerrainChunkCells cells a side, row-major), the lowest and highest of its samples, its edges' included, as
	// texels (sample / MaxHeightfieldSample), which bound the chunk's shadow box at every level.
	struct GpuHeightfield
	{
		nvrhi::TextureHandle Heights{};
		uint32_t Resolution = 0;
		uint64_t Version = 0;
		nvrhi::TextureHandle Holes{};          // M54
		std::vector<glm::vec2> ChunkHeights{}; // M54
	};

	// M49 (Docs/Decisions/0068-m49-scatter.md decision 3F): a foliage asset's mirror, the CPU data the renderers expand into
	// static cells (Renderer/RenderFoliage.h): the loaded instances, each layer's runs of one cell (GetFoliageCellRanges) and
	// the asset version they are of. It holds no GPU object: the instances' records live in the static record buffer
	// (AcquireStaticRecords), as every static cell's.
	struct GpuFoliage
	{
		AssetRef<FoliageData> Data{};
		std::vector<std::vector<FoliageCellRange>> Cells{};
		uint64_t Version = 0;
	};

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; §8.14's third place): the decal texture arrays, which
	// GpuResourceCache::GetDecalLayer fills, a layer per decal material: DecalLayerSize texels a side with DecalLayerMipCount
	// mips (down to 1 x 1), in the three layer formats (base colour and alpha; the normal's tangent x and y, roughness and
	// metallic; the emission), DecalLayerCapacities layers in turn as they grow, at most MaxDecalLayers (RenderSnapshot.h's
	// MaxDecalMaterials).
	inline constexpr uint32_t DecalLayerSize = 512;
	inline constexpr uint32_t DecalLayerMipCount = 10;
	inline constexpr uint32_t MaxDecalLayers = 16;
	inline constexpr std::array<uint32_t, 3> DecalLayerCapacities = { 4, 8, 16 };
	inline constexpr nvrhi::Format DecalBaseColorFormat = nvrhi::Format::SRGBA8_UNORM;
	inline constexpr nvrhi::Format DecalSurfaceFormat = nvrhi::Format::RGBA8_UNORM;
	inline constexpr nvrhi::Format DecalEmissiveFormat = nvrhi::Format::SRGBA8_UNORM;

	// M59: the decal texture arrays as GetDecalLayers gives them (null before the first layer and after a release), and their
	// capacity in layers.
	struct DecalLayerArrays
	{
		nvrhi::ITexture* BaseColor = nullptr;
		nvrhi::ITexture* Surface = nullptr;
		nvrhi::ITexture* Emissive = nullptr;
		uint32_t Capacity = 0;
	};

	// M59: records a prepared decal layer fill into the open command list `commandList` (DecalPass::RecordLayerFill): it
	// creates nothing and cannot fail. An empty one records nothing.
	using DecalLayerFillRecorder = std::function<void(nvrhi::ICommandList& commandList)>;
	// M59: prepares the fill of layer `layer` of `arrays` from `material`, every mip: creates every object the fill needs
	// (DecalPass::PrepareLayerFill) before GetDecalLayer opens its command list, and returns what records it. The scene
	// renderer passes it to GetDecalLayer.
	using DecalLayerFill =
		std::function<Result<DecalLayerFillRecorder>(const GpuMaterial& material, const DecalLayerArrays& arrays, uint32_t layer)>;

	struct GpuResourceCacheStats
	{
		size_t MeshCount = 0; // live mirrors, placeholders included
		size_t TextureCount = 0;
		size_t UploadFailures = 0; // since construction
		// M8 additions.
		size_t MaterialCount = 0;
		size_t EnvironmentCount = 0;
		// M26 (C26.1; Docs/Decisions/0037-m26-contract.md decisions 15, 16 and 22): the live mirrors of M26's types, so the
		// cache tests can show CollectStale, TrimUnused and a scene unload releasing them.
		size_t IrradianceVolumeCount = 0;
		size_t LutCount = 0;
		size_t HeightfieldCount = 0;
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the static cells holding a range of the static record
		// buffer, the records those ranges hold, and the buffer's capacity in records (0 without one).
		size_t StaticCellCount = 0;
		size_t StaticRecordCount = 0;
		size_t StaticRecordCapacity = 0;
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3F): the live foliage mirrors.
		size_t FoliageCount = 0;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D; phase 11's ledger: after FoliageCount): the live
		// presentation texture mirrors (GetPresentationTexture), failed uploads included.
		size_t PresentationTextureCount = 0;
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3F; phase 12's ledger: after PresentationTextureCount): the
		// prefetch queue's items now (QueuePrefetch), the bytes UploadPrefetched uploaded since construction, and the mirrors a
		// Get uploaded while their asset was still queued (late uploads: a draw needed it before its turn).
		size_t PrefetchQueued = 0;
		uint64_t PrefetchUploadedBytes = 0;
		size_t LateUploads = 0;
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3B and 3D; ADR 0088's ledger: after LateUploads):
		// the live shared prepared static cells (the renderer-independent preparation the renderers of this cache share), and
		// the static record buffer's growths since construction (a larger buffer replacing one that held records; its first
		// creation, and its creation again after a TrimUnused, Clear or device loss, are none).
		size_t SharedStaticCellCount = 0;
		size_t StaticRecordGrowths = 0;
	};

	// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3F, decision 4.4's constant): the bytes
	// GpuResourceCache::UploadPrefetched uploads at most in a frame past its first mirror, 8 MiB.
	inline constexpr uint64_t MaxStreamingUploadBytesPerFrame = 8ULL * 1024 * 1024;

	// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3E and its W67.3 record; ADR 0088's ledger): the
	// static items a host's renderers prepare at most in a frame between them (GpuResourceCache::BeginStaticPreparationFrame;
	// the last cell a render takes while some of the budget is left may pass it, and a new cell at a place a renderer's last
	// render drew is prepared at once, outside it). In Perf's swap world in a rendering Release editor on the gate machine,
	// about 4.5 ms of preparation in the preparing view and 5.6 to 6.0 ms across a frame's views.
	inline constexpr uint32_t MaxStaticItemsPreparedPerFrame = 2048;

	// Owns every asset GPU mirror (§8.14 item 1), keyed by (handle, version): a hot reload bumps the asset's version, the
	// next Get uploads the new version and the old mirror is released by CollectStale (NVRHI defers the destruction until the
	// command lists using it complete, §8.14 item 2). Assets come from AssetManager::GetOrPlaceholder, so a missing or failed
	// asset gets its placeholder's mirror. A failed upload (Gpu, also --gpu-inject-fault=oom-texture, ADR 0009 decision 8)
	// never crashes: the placeholder's mirror is used and the AssetManager records an AssetUploadFailedCode diagnostic
	// (§8.14 item 7), logged once per asset. Placeholder mirrors are created on first need; if even that fails, the texture
	// mirror's handle is null and the caller skips draws using it. M18 (C18.3, Docs/Decisions/0029-m18-contract.md decision
	// 28): an upload that fails while the device is lost (GraphicsDevice::IsLost) is the loss, not the asset's failure: the
	// stand-in mirror is used as above, but nothing is counted in UploadFailures or reported, and the device's recovery
	// drops the stand-in (ReleaseGpuObjects), so the next Get uploads the asset again.
	//
	// Main thread only (NVRHI command recording, §4.11). Destroyed before the device (§8.14 item 4: SceneRenderer, then
	// GpuResourceCache). Not copyable.
	class GpuResourceCache
	{
	public:
		// `device` and `assets` are documented back-references that outlive the cache.
		GpuResourceCache(GraphicsDevice& device, AssetManager& assets);
		~GpuResourceCache();

		GpuResourceCache(const GpuResourceCache&) = delete;
		GpuResourceCache& operator=(const GpuResourceCache&) = delete;

		// The mirror of mesh `handle` at its current version, uploading it when needed (one command list, executed at once).
		// A null handle gives the placeholder (Cube) mirror without a diagnostic. M23 (decision 9): a mesh without the
		// attribute stream binds the cache's shared default stream, created at the first such mesh and replaced by a longer
		// one when a mesh has more vertices than it holds; Clear and ReleaseGpuObjects drop it with the mirrors, and
		// CollectStale and TrimUnused once no mesh mirror binds it. The reference stays valid until the next call that
		// uploads, CollectStale or Clear.
		[[nodiscard]] const GpuMesh& GetMesh(AssetHandle handle);

		// The mirror of texture `handle`, as GetMesh (placeholder: the Missing texture). TextureFormat maps to RGBA8_UNORM,
		// SRGBA8_UNORM and R8_UNORM with every mip uploaded. M23 (C23.1, Docs/Decisions/0034-m23-contract.md decision 15): a
		// block-compressed texture uploads its blocks on a device with BC support (GraphicsDeviceInfo::TextureCompressionBC):
		// BC1_UNORM, BC1_UNORM_SRGB, BC4_UNORM, BC5_UNORM, BC7_UNORM and BC7_UNORM_SRGB. Without it, the decode fallback
		// decompresses every level (DecompressTextureBlocks, Asset/TextureCompression.h) into RGBA8_UNORM (BC1Unorm, BC5Unorm,
		// as (x, y, 0, 255), and BC7Unorm), SRGBA8_UNORM (BC1Srgb and BC7Srgb) or R8_UNORM (BC4Unorm), so a BC texture is
		// never replaced by its placeholder for want of the feature. The cache logs one Info line naming the path at its first
		// block-compressed texture or BC6H environment cube (GetEnvironment).
		[[nodiscard]] const GpuTexture& GetTexture(AssetHandle handle);

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D; the placement rule's place 3, §8.14 item 10): the mirror of a
		// presentation image (UiDrawItem::PresentationImage, a photo a play session's album loaded or captured: one RGBA8Srgb
		// level), keyed by the image and uploaded once through the texture upload path, holding a reference to it. A photo is
		// no asset: an upload that fails leaves a mirror whose Texture is null (counted in UploadFailures unless the device is
		// lost, never reported as an asset's diagnostic), which the Ui pass skips rather than drawing a placeholder photo; it
		// is not tried again while the mirror lives. CollectStale releases a mirror once the cache holds its image's last
		// reference (the album released it), and with `releaseUnused` one not used since the previous CollectStale; TrimUnused
		// releases one not used since the previous CollectStale; Clear and ReleaseGpuObjects release every one, and the next
		// draw uploads again from the snapshot's image. The reference stays valid until the next CollectStale, TrimUnused or
		// Clear.
		[[nodiscard]] const GpuTexture& GetPresentationTexture(const Ref<const TextureData>& image);

		// M8: the mirror of material `handle` at its current version (a null handle: the Default material; a missing or failed
		// one: the Error material's mirror with IsPlaceholder), resolving and uploading its textures through GetTexture and
		// writing its constants through one command list executed at once. Rebuilt when the material's version or one of its
		// textures' versions changes; M23 (decision 10): when the flags its resolved textures imply (a BC5 normal map's
		// MaterialFlagNormalMapTwoChannel) differ from GpuMaterial::Flags, the mirror writes new constants into a new buffer
		// under a new Generation, so a texture change alone (a placeholder replaced, a new version, a Compression change)
		// never leaves stale flags. A constants buffer that cannot be created records an AssetUploadFailedCode diagnostic
		// once per material and leaves Constants null (its draws are skipped). The reference stays valid until the next call
		// that uploads, CollectStale or Clear.
		[[nodiscard]] const GpuMaterial& GetMaterial(AssetHandle handle);

		// M8: the mirror of environment `handle` at its current version, or nullptr for a null handle or an environment that
		// cannot be loaded (AssetManager::Load fails, or the asset is not an environment: environments have no placeholder,
		// §7.2) or uploaded; the renderer then lights with RenderEnvironment::FallbackColor (§5.3). The cache reports every
		// failure itself through AssetManager::ReportDiagnostic, whatever the manager (the editor's, the Runtime's or a test's),
		// once per (handle, version), with GetOrPlaceholder's codes: AssetMissingCode for an unknown handle (Load's NotFound),
		// AssetTypeMismatchCode for an asset of another type, AssetImportFailedCode for any other load error, and
		// AssetUploadFailedCode for an upload failure; each is logged once (Error) by the manager. The pointer stays valid
		// until the next call that uploads, CollectStale or Clear.
		[[nodiscard]] const GpuEnvironment* GetEnvironment(AssetHandle handle);

		// M26 (C26.1; Docs/Decisions/0037-m26-contract.md decisions 15, 16 and 22): the mirrors of M26's asset types, each as
		// GetEnvironment: the mirror of `handle` at its current version, or nullptr for a null handle or an asset that cannot be
		// loaded (none of the three has a placeholder: an irradiance volume that fails lights with the Environment, a LUT that
		// fails grades nothing, a heightfield that fails draws no terrain) or uploaded, each failure reported once per (handle,
		// version) through AssetManager::ReportDiagnostic with GetOrPlaceholder's codes. The pointer stays valid until the next
		// call that uploads, CollectStale, Clear, ReleaseGpuObjects or TrimUnused, which release these mirrors with the others
		// (the placement rule's place 3, so a device loss drops them and the next Get uploads them again).
		[[nodiscard]] const GpuIrradianceVolume* GetIrradianceVolume(AssetHandle handle);
		[[nodiscard]] const GpuLut* GetLut(AssetHandle handle);
		[[nodiscard]] const GpuHeightfield* GetHeightfield(AssetHandle handle);
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3F; §8.14's third place, beside the heightfields): the mirror of the
		// foliage instances `handle` at its current version, or nullptr for a null handle or an asset that cannot be loaded as
		// Foliage (no placeholder: its scatter is not drawn), each failure reported once per (handle, version) through
		// AssetManager::ReportDiagnostic with GetOrPlaceholder's codes, as GetHeightfield's. Renderers share it; the pointer
		// stays valid until the next call that uploads, CollectStale, Clear, ReleaseGpuObjects or TrimUnused, which release it
		// with the other mirrors.
		[[nodiscard]] const GpuFoliage* GetFoliage(AssetHandle handle);
		// M49 (decision 3L): the cells of `item` over its instances' mirror (GetFoliage; Renderer/RenderFoliage.h's
		// BuildFoliageCells), built once per (instances version, entity, World bits, layers) and kept with the mirror, so every
		// renderer that draws the same scatter (the editor's views, captures and probes) shares the cell objects and therefore
		// their record ranges (AcquireStaticRecords keys a range by its cell), as the renderers of one scene share its static
		// set's; nullptr when the mirror failed (reported by GetFoliage). A build no call asked for since the previous
		// CollectStale is released by it; the cells go with their mirror. The pointer stays valid until the next
		// GetFoliageCells, CollectStale, Clear, ReleaseGpuObjects or TrimUnused.
		[[nodiscard]] const std::vector<Ref<const RenderStaticCell>>* GetFoliageCells(const FoliageItem& item);

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3; §8.14's third place): the GPU-resident instance records of
		// the static sets the renderers draw (Renderer/RenderStaticSet.h), in one device-local structured buffer of
		// InstanceRecord (t21 of set 0, StaticInstances), shared by every renderer and scene of the cache. Each cell, keyed by
		// its object (which the cache holds while the cell has its range), takes a range of consecutive records, one per item
		// in item order, written once when the cell takes it and never rewritten: a changed cell is a new object with a range of
		// its own. A record is MakeMeshInstanceRecord's (RenderPrepare.h) of its item with DrawFlagReceiveShadows for an item that
		// receives shadows, its PreviousWorld its World (a static item has no motion) and its EntityId StaticPickIdBase plus
		// its index in the buffer, the static pick id the renderer resolves against the cell's PickTable (AsyncPicker.h).
		// AcquireStaticRecords gives `set`'s cells their ranges (new ones written through one command list executed at once,
		// as the mirrors' uploads are) and returns each cell's first record, in the set's order; a range kept from an earlier
		// call stays where it is. The buffer grows geometrically (at least StaticRecordMinimumCapacity records), a grown one
		// taking every held range's records at its place from the old one (M67, decision 3G: a GPU copy of each run of
		// adjacent held ranges, never a free place below the mark, which a new range may take, recorded before the new ranges'
		// writes; a growth, StaticRecordGrowths, zoned GpuResourceCache::GrowStaticRecords), and never shrinks but
		// through TrimUnused, Clear and ReleaseGpuObjects, which drop it with every range (the next call writes the ranges it
		// needs again; a renderer that recorded with the old buffer holds it until its command list completes). The creation
		// and the writes go through RetryAfterTrim (Graphics/GpuOutOfMemory.h), whose trim is this cache's TrimUnused among
		// others: called by a render's Prepare stage, before it holds a mirror reference. Errors: OutOfMemory after the trim
		// and retry (Gpu on a lost device), with every range as it was; InvalidArgument when the set holds more records than a
		// static pick id can number (2^31). M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B): with
		// `written`, the records the call wrote from the CPU (the new ranges'; a growth copies the held ones on the GPU; 0 for
		// a steady set or a failure).
		[[nodiscard]] Result<std::vector<uint32_t>> AcquireStaticRecords(const RenderStaticSet& set, uint32_t* written = nullptr);
		// M43: the static record buffer AcquireStaticRecords' last success left, null before it and after a TrimUnused, Clear
		// or ReleaseGpuObjects.
		[[nodiscard]] nvrhi::IBuffer* GetStaticRecordBuffer() const;
		// M43: the smallest capacity, in records, of the static record buffer (256 records, 52 KiB).
		static constexpr uint32_t StaticRecordMinimumCapacity = 256;
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3D; §8.14's third place): the static cells'
		// renderer-independent preparations (SceneRenderer's: each item's draws and casters with their keys' contents, which
		// hold the mirrors' GPU objects), shared by every renderer of the cache, so a texture view's child, an editor's other
		// views and the captures map what another renderer prepared instead of preparing it again. One per cell that holds a
		// record range, kept with the range: FindPreparedStaticCell gives the one StorePreparedStaticCell left for `cell` (null
		// without), which the renderer checks against the current mirrors and prepares again when one moved (a hot reload);
		// StorePreparedStaticCell keeps `prepared` for `cell` while the cell holds its range, nothing for a cell without one.
		// They go with their ranges: by CollectStale when no AcquireStaticRecords used the cell since the previous one, and
		// with every range by TrimUnused, Clear and ReleaseGpuObjects (a device loss); a renderer holds those it draws until it
		// lets go of their cells. Main thread.
		[[nodiscard]] Ref<const Detail::SceneRendererStaticCell> FindPreparedStaticCell(const RenderStaticCell& cell) const;
		void StorePreparedStaticCell(const RenderStaticCell& cell, Ref<const Detail::SceneRendererStaticCell> prepared);

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; §8.14's third place): the layer of the decal texture
		// arrays that holds material `material` (GetMaterial's mirror, the Default material for a null handle), shared by every
		// renderer of the cache. A layer is keyed by the material and its mirror's Generation, so a changed material takes a
		// new layer. A material without one takes, in turn: a layer the arrays have never held; the first held layer no call
		// asked for since the previous CollectStale; or a layer of arrays grown to the next of DecalLayerCapacities, every held
		// layer filled again into them. The arrays are created aside and every fill prepared through `fill` (its objects
		// created) before one command list opens, into which the fills are recorded and which is executed at once
		// (CommandListRecording), the whole through RetryAfterTrim (Graphics/GpuOutOfMemory.h), so it runs in a render's
		// Prepare stage before the render holds a mirror reference. Errors: Unsupported when every one
		// of the MaxDecalLayers layers holds a material asked for since the previous CollectStale (the caller drops that
		// material's decals); OutOfMemory after the trim and retry (Gpu on a lost device) and those of `fill`, with every layer
		// as it was.
		[[nodiscard]] Result<uint32_t> GetDecalLayer(AssetHandle material, const DecalLayerFill& fill);
		// M59: the decal texture arrays GetDecalLayer's last success left, all null before it and after their release: by
		// Clear and ReleaseGpuObjects, and by TrimUnused and CollectStale(true) when no layer was asked for since the previous
		// CollectStale. The handles stay valid until the next GetDecalLayer, CollectStale, Clear, ReleaseGpuObjects or
		// TrimUnused.
		[[nodiscard]] DecalLayerArrays GetDecalLayers() const;

		// Releases mirrors (meshes, textures, materials, environments, irradiance volumes, LUTs, heightfields) whose version
		// is older than their asset's current version, and those not used through Get since the previous CollectStale when
		// `releaseUnused` is true (scene unload: "GpuResourceCache: live counts return to baseline after unloading a scene",
		// M8). Every host that renders calls it once per frame, and with `releaseUnused` after the first frame of a newly
		// opened scene (SceneRenderer.h, "Stale mirrors"). M43: also frees the static record ranges of the cells no
		// AcquireStaticRecords used since the previous CollectStale, whatever `releaseUnused` says, so a later call may reuse
		// them: called when the frame's renders were submitted, so no recorded command list reads a range it frees.
		void CollectStale(bool releaseUnused = false);

		// Releases every mirror, placeholders included (M43: and the static record buffer with its ranges).
		void Clear();

		// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decisions 26 and 27): the cache's Release hook in the recreation
		// protocol; the constructor registers the cache with its device (as "GpuResourceCache"), the placement rule's place
		// for asset mirrors. Drops every mirror, placeholders included (Clear), and every handle a mirror's upload still holds,
		// while keeping the material generation counter (no GpuMaterial::Generation is ever reused, so no renderer's binding
		// set from before the loss is ever found again) and GetStats().UploadFailures. There is no Recreate: the next Get
		// uploads each mirror again from the asset manager's loaded data, as on first use. Main thread, from
		// GraphicsDevice::Recover.
		void ReleaseGpuObjects();

		// M18 (C18.4, Docs/Decisions/0029-m18-contract.md decision 43): the cache's TrimUnused hook (its registration calls
		// it) when a request ran out of GPU memory: releases what CollectStale() releases (the mirrors of replaced versions)
		// and the mirrors of assets the asset manager no longer has loaded (AssetManager::GetState is Unloaded: released or
		// unknown), placeholders and built-in assets excepted. A mirror of a loaded, current asset stays, since the next
		// Render would upload it again at once; a dropped one is uploaded again by its next Get. M43: drops the static record
		// buffer with every range (rebuilt by the next AcquireStaticRecords from the cells, compacted). Keeps the material
		// generation counter and GetStats().UploadFailures, as ReleaseGpuObjects does. Like CollectStale it ends the validity
		// of the references Get handed out, so it runs only between recordings (GraphicsDevice::TrimUnused). Main thread.
		void TrimUnused();

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3F): queues the meshes, textures and materials among
		// `handles` (an island preparation's loaded assets, PlaySession::TakeStreamingPrefetch) for UploadPrefetched, in order;
		// other types and handles queued already are left out. Main thread.
		void QueuePrefetch(std::span<const AssetHandle> handles);
		// M65 (decision 3F): uploads the queued mirrors in queue order while the bytes of this call stay within `budgetBytes`,
		// and at least one: an item whose asset is Loaded (a material's once each texture it names is Loaded or Failed) uploads
		// as GetMesh, GetTexture or GetMaterial would, its bytes those of the CPU data it copies (a mesh's vertex, attribute,
		// skin, morph, wind and index data of every level; a texture's texels; a material's textures not resident yet and its
		// constants); a resident mirror passes for nothing; an item whose asset is Loading stays queued for a later frame; one
		// whose asset was released, failed or is gone is dropped. Each upload runs inside RetryAfterTrim (Graphics/GpuOutOfMemory.h):
		// an upload that still fails after the trim and retry is left to the draw that needs it (dropped, with one Warn line
		// unless the device is lost), and the call ends. The hosts call it once a frame before their renders, at the place a render's
		// Prepare stage runs (between recordings, holding no mirror reference). A Get of a queued asset uploads it at once, as
		// before, and counts a late upload. ReleaseGpuObjects and Clear empty the queue. Returns the bytes uploaded.
		uint64_t UploadPrefetched(uint64_t budgetBytes = MaxStreamingUploadBytesPerFrame);
		// M65 (decision 3G): releases the mirrors (meshes, textures, materials, environments, irradiance volumes, LUTs,
		// heightfields, foliage) of the assets the asset manager no longer has loaded (Unloaded: released), placeholders and
		// built-ins excepted, and those of replaced versions: TrimUnused's rule, without the static records, the decal arrays
		// and the presentation textures. The hosts call it after PlaySession::ReleaseStreamedAssets at their safe point, after
		// the frame's renders executed. Returns the mirrors released. Main thread.
		size_t CollectReleased();
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3E): the frame's static preparation budget, one for
		// the renderers of this cache. A host sets it to `items` once a frame before its renders (beside UploadPrefetched). A
		// renderer's budgeted render (SceneRenderer.h: one that continues its view's history and holds prepared cells) prepares
		// the static cells no renderer of the cache has prepared, in the order its view needs them, while the budget is above 0,
		// each spending its items (SpendStaticPreparationBudget), so the frame's last such cell may take more than was left and
		// a frame prepares at least one; the others wait for a later frame, but for a new cell at a place the renderer's last
		// render drew, which it prepares at once, outside the budget (the W67.3 review's finding 2). Before the first call a
		// cache has no budget (GetStaticPreparationBudget is empty): its renderers prepare every cell at once, as every reset
		// render does (tests and tools that drive a renderer without a host). Main thread.
		void BeginStaticPreparationFrame(uint32_t items = MaxStaticItemsPreparedPerFrame);
		// M67 (decision 3E): the items the frame's static preparation budget has left; empty before BeginStaticPreparationFrame.
		[[nodiscard]] std::optional<uint32_t> GetStaticPreparationBudget() const;
		// M67 (decision 3E): spends `items` of the frame's budget, at most what it has left; nothing without a budget.
		void SpendStaticPreparationBudget(uint32_t items);
		// M67 (decision 3E; the W67.3 review's finding 4): the TrimUnused calls since the cache was made, so a renderer can tell
		// whether a call that may trim (AcquireStaticRecords, an upload, through RetryAfterTrim) let go of the mirrors and the
		// shared preparations it looked up before it.
		[[nodiscard]] uint64_t GetTrimCount() const;

		[[nodiscard]] GpuResourceCacheStats GetStats() const;
	private:
		// The device and asset-manager back-references and the mirror tables (GpuResourceCache.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

}
