#include "EnginePCH.h"
#include "Engine/Renderer/GpuResourceCache.h"

#include "Engine/Asset/AssetDiagnostic.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/EnvironmentData.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/IrradianceVolumeData.h"
#include "Engine/Asset/LutData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/TextureCompression.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Graphics/CommandListRecording.h"
#include "Engine/Graphics/GpuOutOfMemory.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Renderer/RenderFoliage.h"
#include "Engine/Renderer/RenderPrepare.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/TerrainLod.h"
#include "Shared/DrawConstants.h"
#include "Shared/InstanceRecord.h"
#include "Shared/MaterialConstants.h"
#include "Shared/SkyConstants.h"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <compare>
#include <cstring>
#include <deque>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Every mirror is an entry keyed by (handle, version). An asset that is missing, failed to load or has another type gets
// an entry that shares the placeholder's GPU objects (IsPlaceholder; AssetManager::GetOrPlaceholder reported the problem).
// An asset whose upload failed gets one too, and the entry remembers the failure, so the upload is not retried every frame
// and the diagnostic is reported once; a new version of the asset is a new entry and tries again. NVRHI handles are
// reference-counted, so dropping an entry releases its objects only when no other entry shares them, and NVRHI defers the
// destruction until the command lists using them have completed (§8.14 item 2).
//
// Materials (M8) are keyed the same way, but a mirror also depends on its textures: every GetMaterial resolves the five
// slots through GetTexture (which marks those mirrors used and uploads a texture's new version), and a mirror whose resolved
// textures changed takes them with a new Generation, keeping its constants buffer, unless the flags the textures imply
// changed (M23: a BC5 normal map's MaterialFlagNormalMapTwoChannel), which the constants hold: then it writes new constants
// into a new buffer. Every other constant depends on the material's version only, which is the key. Generations come from
// one counter of the cache that only increases. Environments (M8)
// have no placeholder (§7.2): an entry remembers a failed load or upload for its (handle, version), so the failure is
// reported once and nothing is retried until the asset's version changes. LUTs and heightfields (M26) are kept as
// environments are.
//
// The static records (M43, Docs/Decisions/0061-m43-static-scenery.md decision 3) are ranges of one buffer: each held cell's
// range by its first record (StaticRanges, which also finds a free place's neighbours), each cell's first record by its
// object (StaticFirst, for lookups only), and the free places below the high-water mark StaticEnd, coalesced (StaticFree). An
// acquisition plans the new ranges first-fit on copies and commits them only once their records are written, so a failed
// attempt leaves every range as it was; a freed place is reused only by a later acquisition, after the frame that last read
// it was submitted (CollectStale).

namespace Engine {

	namespace {

		struct MirrorKey
		{
			AssetHandle Handle{};
			uint64_t Version = 0;

			std::strong_ordering operator<=>(const MirrorKey&) const = default;
			bool operator==(const MirrorKey&) const = default;
		};

		// M23 (C23.1, C-MESH2; Docs/Decisions/0034-m23-contract.md decision 9): the cache's one shared default attribute
		// stream, the vertex binding 1 of every mesh without MeshData version 2's attribute stream: Count entries of
		// MeshVertexAttributes' defaults (TexCoord1 (0, 0), opaque white), as many as the largest such mesh has vertices. All
		// its entries are equal, so every such mesh binds it at offset 0. A larger mesh replaces it with a larger one; the
		// mirrors that hold the smaller one keep it alive until they are released.
		struct DefaultAttributeStream
		{
			nvrhi::BufferHandle Buffer{};
			uint32_t Count = 0;
		};

		// The services an upload and its failure report need.
		struct UploadContext
		{
			GraphicsDevice* Device = nullptr; // documented back-references of the cache
			AssetManager* Assets = nullptr;
			size_t* UploadFailures = nullptr;
			// M23 (decision 15): whether the cache logged its block-compressed textures' path (once per cache).
			bool* BlockPathLogged = nullptr;
			// M23 (decision 9): the cache's shared default attribute stream, which a mesh upload may grow.
			DefaultAttributeStream* DefaultAttributes = nullptr;
			// M46 (decision 3L): the cache's shared default wind stream (MeshVertexWind zeros), grown the same way.
			DefaultAttributeStream* DefaultWind = nullptr;
			// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3F): the assets the prefetch queue holds, and the late
			// uploads, which a Get's upload of one of them counts (and takes it out of the queue).
			std::set<AssetHandle>* Prefetching = nullptr;
			size_t* LateUploads = nullptr;
		};

		// M65 (decision 3F): a Get's upload of `handle` while it is queued for the prefetch is late: counted, and the queue's
		// item passes by.
		void NoteLateUpload(const UploadContext& context, AssetHandle handle)
		{
			if (context.Prefetching != nullptr && context.Prefetching->erase(handle) > 0)
				++*context.LateUploads;
		}

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): one held static cell's range of the static record buffer:
		// the cell, held so its object (the range's key) is never another cell's, its record count, and whether an
		// AcquireStaticRecords used it since the last CollectStale. M67 (Docs/Decisions/0090-m67-island-frames-and-release.md
		// decision 3D): the cell's shared preparation, kept with the range (GpuResourceCache::StorePreparedStaticCell).
		struct StaticRecordRange
		{
			Ref<const RenderStaticCell> Cell{};
			uint32_t Count = 0;
			bool Used = false;
			Ref<const Detail::SceneRendererStaticCell> Prepared{};
		};

		// M43: the free place [first, first + count) returned to `free`, merged with its free neighbours, or, when it ends at
		// `end`, taken off the high-water mark with the free place before it.
		void FreeStaticPlace(std::map<uint32_t, uint32_t>& free, uint32_t& end, uint32_t first, uint32_t count)
		{
			auto next = free.lower_bound(first);
			if (next != free.begin())
			{
				const auto previous = std::prev(next);
				if (previous->first + previous->second == first)
				{
					first = previous->first;
					count += previous->second;
					free.erase(previous);
				}
			}
			if (next != free.end() && first + count == next->first)
			{
				count += next->second;
				free.erase(next);
			}
			if (first + count == end)
				end = first;
			else
				free[first] = count;
		}

		// M43: the first record of a place of `count` records: the lowest free place that holds it (the rest stays free), else
		// the high-water mark, which moves past it.
		[[nodiscard]] uint32_t TakeStaticPlace(std::map<uint32_t, uint32_t>& free, uint32_t& end, uint32_t count)
		{
			for (auto place = free.begin(); place != free.end(); ++place)
			{
				if (place->second < count)
					continue;
				const uint32_t first = place->first;
				const uint32_t rest = place->second - count;
				free.erase(place);
				if (rest != 0)
					free[first + count] = rest;
				return first;
			}
			const uint32_t first = end;
			end += count;
			return first;
		}

		// M43: the records of `cell`'s items at `first` (GpuResourceCache::AcquireStaticRecords).
		void AppendStaticRecords(const RenderStaticCell& cell, uint32_t first, std::vector<InstanceRecord>& records)
		{
			for (size_t index = 0; index < cell.Items.size(); ++index)
			{
				const MeshDrawItem& item = cell.Items[index];
				// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3E): DrawFlagNoDecals for an item tagged NoDecals.
				InstanceRecord record = MakeMeshInstanceRecord(item, (item.ReceiveShadows ? DrawFlagReceiveShadows : 0U) | (item.ReceiveDecals ? 0U : DrawFlagNoDecals));
				record.EntityId = StaticPickIdBase + first + static_cast<uint32_t>(index);
				// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3E): cell-anchored from the item's precise
				// translation, so the record is the same for every view and origin (Common/RenderSpace.slang rebases it).
				const StaticRecordAnchor anchor = ComputeStaticRecordAnchor(GetStaticItemTranslation(cell, index));
				record.Cell = anchor.Cell;
				record.World[3] = glm::vec4(anchor.Offset, 1.0f);
				record.PreviousWorld[3] = glm::vec4(anchor.Offset, 1.0f);
				records.push_back(record);
			}
		}

		// M18 (C18.4, Docs/Decisions/0029-m18-contract.md decision 43): whether GpuResourceCache::TrimUnused releases the mirror
		// `key`: a replaced version (as CollectStale), or the mirror of an asset the manager no longer has loaded (released or
		// unknown), unless it is a built-in (the placeholders among them) or a stand-in sharing its placeholder's objects
		// (`isPlaceholder`), which frees nothing. A loaded, current asset's mirror stays: the next Render would upload it again.
		[[nodiscard]] bool IsTrimmable(const AssetManager& assets, const MirrorKey& key, bool isPlaceholder)
		{
			if (assets.GetVersion(key.Handle) != key.Version)
				return true;
			return !IsBuiltinAssetHandle(key.Handle) && !isPlaceholder && assets.GetState(key.Handle) == AssetState::Unloaded;
		}

	}

	namespace Utils {

		// The readable name of `handle` for debug names and diagnostics: its reference path, or its 16 hex digits.
		static std::string GetAssetName(const AssetManager& assets, AssetHandle handle)
		{
			std::string path = assets.GetReferencePath(handle);
			return path.empty() ? handle.ToString() : path;
		}

		// Whether an upload that just failed on `device` is the asset's own failure (§8.14 item 7: counted, reported once and
		// not retried until the asset changes). On a lost device it is not (M18, Docs/Decisions/0029-m18-contract.md decision
		// 28: a Gpu error on a lost device is the loss, never out-of-memory): it is neither counted nor reported, and the
		// recovery's ReleaseGpuObjects drops the stand-in mirror, so the next Get uploads the asset again.
		[[nodiscard]] static bool IsUploadFailure(const GraphicsDevice& device)
		{
			return !device.IsLost();
		}

		// The GPU format a texture of `format` uploads as, its blocks included (a device with BC support).
		static Result<nvrhi::Format> ToNvrhiFormat(TextureFormat format)
		{
			switch (format)
			{
				case TextureFormat::RGBA8Unorm: return nvrhi::Format::RGBA8_UNORM;
				case TextureFormat::RGBA8Srgb:  return nvrhi::Format::SRGBA8_UNORM;
				case TextureFormat::R8Unorm:    return nvrhi::Format::R8_UNORM;
				case TextureFormat::BC1Unorm:   return nvrhi::Format::BC1_UNORM;
				case TextureFormat::BC1Srgb:    return nvrhi::Format::BC1_UNORM_SRGB;
				case TextureFormat::BC4Unorm:   return nvrhi::Format::BC4_UNORM;
				case TextureFormat::BC5Unorm:   return nvrhi::Format::BC5_UNORM;
				case TextureFormat::BC7Unorm:   return nvrhi::Format::BC7_UNORM;
				case TextureFormat::BC7Srgb:    return nvrhi::Format::BC7_UNORM_SRGB;
			}
			return MakeError(ErrorCode::InvalidArgument, "unknown texture format {}", std::to_underlying(format));
		}

		// M23 (decision 15): the GPU format the decode fallback uploads a block-compressed `format` as, on a device without BC
		// support: what a sampler returns from the BC format, at 8 bits per channel.
		static Result<nvrhi::Format> ToFallbackFormat(TextureFormat format)
		{
			switch (format)
			{
				case TextureFormat::BC1Unorm:
				case TextureFormat::BC5Unorm:
				case TextureFormat::BC7Unorm:   return nvrhi::Format::RGBA8_UNORM;
				case TextureFormat::BC1Srgb:
				case TextureFormat::BC7Srgb:    return nvrhi::Format::SRGBA8_UNORM;
				case TextureFormat::BC4Unorm:   return nvrhi::Format::R8_UNORM;
				case TextureFormat::RGBA8Unorm:
				case TextureFormat::RGBA8Srgb:
				case TextureFormat::R8Unorm:    break;
			}
			return MakeError(ErrorCode::InvalidArgument, "texture format {} is not block-compressed", TextureFormatToString(format));
		}

		// The decode fallback's texels of one level: DecompressTextureBlocks' RGBA8, or for BC4 its red channel alone, which an
		// R8_UNORM texture samples as (r, 0, 0, 1), as the GPU samples BC4. Errors: those of DecompressTextureBlocks.
		static Result<Buffer> DecodeLevel(TextureBlockCodec codec, const TextureMip& mip, std::span<const std::byte> blocks)
		{
			ENGINE_TRY_ASSIGN(Buffer texels, DecompressTextureBlocks(codec, mip.Width, mip.Height, blocks));
			if (codec != TextureBlockCodec::BC4)
				return texels;
			Buffer red(texels.size() / 4);
			for (size_t texel = 0; texel < red.size(); ++texel)
				red[texel] = texels[texel * 4];
			return red;
		}

		// Logs, once per cache, the path its block-compressed textures take on its device.
		static void LogBlockPath(const UploadContext& context, bool decode)
		{
			if (*context.BlockPathLogged)
				return;
			*context.BlockPathLogged = true;
			if (decode)
			{
				ENGINE_CORE_INFO("GpuResourceCache: the device has no BC texture support, so block-compressed textures and environment cubes "
								 "are decompressed at upload (the decode fallback: RGBA8, R8 or RGBA16F, more GPU memory)");
			}
			else
			{
				ENGINE_CORE_INFO("GpuResourceCache: block-compressed textures upload as their BC blocks");
			}
		}

		// Creates a vertex or index buffer of `size` bytes, kept in its shader-readable state between command lists, and
		// records its upload into `commandList`. M23 (C23.3): `rawViews` lets a deformable mesh's vertex buffer be the
		// Skinning pass's raw source too (SkinningPass.h).
		static Result<nvrhi::BufferHandle> CreateGeometryBuffer(GraphicsDevice& device, nvrhi::ICommandList& commandList, const void* data,
			size_t size, bool isIndexBuffer, std::string debugName, bool rawViews = false)
		{
			nvrhi::BufferDesc desc;
			desc.byteSize = size;
			desc.isVertexBuffer = !isIndexBuffer;
			desc.isIndexBuffer = isIndexBuffer;
			desc.canHaveRawViews = rawViews;
			desc.initialState = isIndexBuffer ? nvrhi::ResourceStates::IndexBuffer : nvrhi::ResourceStates::VertexBuffer;
			desc.keepInitialState = true;
			desc.debugName = std::move(debugName);
			ENGINE_TRY_ASSIGN(nvrhi::BufferHandle buffer, device.CreateBuffer(desc));
			commandList.writeBuffer(buffer, data, size);
			return buffer;
		}

		// M23 (C23.3, decision 27): a raw buffer of `size` bytes the Skinning pass reads (a mesh's skin or morph deltas), kept
		// in ShaderResource between command lists; the caller records its contents.
		static Result<nvrhi::BufferHandle> CreateDeformBuffer(GraphicsDevice& device, uint64_t size, std::string debugName)
		{
			nvrhi::BufferDesc desc;
			desc.byteSize = size;
			desc.canHaveRawViews = true;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = std::move(debugName);
			return device.CreateBuffer(desc);
		}

		// The constants of `material` (Shared/MaterialConstants.h).
		static MaterialConstants MakeMaterialConstants(const MaterialData& material)
		{
			MaterialConstants constants{};
			constants.BaseColor = material.BaseColor;
			constants.Emissive = material.Emissive * material.EmissiveStrength;
			constants.Metallic = material.Metallic;
			constants.Roughness = material.Roughness;
			constants.NormalScale = material.NormalScale;
			constants.OcclusionStrength = material.OcclusionStrength;
			constants.AlphaCutoff = material.AlphaCutoff;
			constants.UVScale = material.UVScale;
			constants.UVOffset = material.UVOffset;
			constants.AlphaMode = static_cast<uint32_t>(std::to_underlying(material.AlphaMode));
			constants.Flags = material.EmissiveMap.IsValid() ? MaterialFlagEmissiveMap : 0U;
			// ADR 0067 item 7: a normal map of its own; without one the shader takes the exact flat normal, not FlatNormal's texel.
			if (material.NormalMap.IsValid() && material.NormalMap.GetHandle() != BuiltinAssetHandles::FlatNormalTexture)
				constants.Flags |= MaterialFlagNormalMap;
			// M23 (Material version 2, decision 10): the maps that sample the second UV set.
			const std::array<std::pair<TextureCoordinateSet, uint32_t>, 5> uvSets = {
				std::pair(material.BaseColorUVSet, MaterialFlagBaseColorUV1),
				std::pair(material.MetallicRoughnessUVSet, MaterialFlagMetallicRoughnessUV1),
				std::pair(material.NormalUVSet, MaterialFlagNormalUV1),
				std::pair(material.OcclusionUVSet, MaterialFlagOcclusionUV1),
				std::pair(material.EmissiveUVSet, MaterialFlagEmissiveUV1),
			};
			for (const auto& [set, flag] : uvSets)
			{
				if (set == TextureCoordinateSet::UV1)
					constants.Flags |= flag;
			}
			return constants;
		}

		// A constant buffer holding `constants`, kept in the ConstantBuffer state between command lists and written through
		// one command list executed at once.
		static Result<nvrhi::BufferHandle> CreateMaterialConstants(GraphicsDevice& device, const MaterialConstants& constants, std::string debugName)
		{
			nvrhi::BufferDesc desc;
			desc.byteSize = sizeof(MaterialConstants);
			desc.isConstantBuffer = true;
			desc.initialState = nvrhi::ResourceStates::ConstantBuffer;
			desc.keepInitialState = true;
			desc.debugName = std::move(debugName);
			ENGINE_TRY_ASSIGN(nvrhi::BufferHandle buffer, device.CreateBuffer(desc));
			// Not an immediate command list: the scene renderer resolves its materials while the frame's immediate list is open.
			ENGINE_TRY_ASSIGN(const nvrhi::CommandListHandle commandList,
				device.CreateCommandList(nvrhi::CommandListParameters().setEnableImmediateExecution(false)));
			CommandListRecording recording(device, *commandList);
			commandList->writeBuffer(buffer, &constants, sizeof(constants));
			recording.Execute();
			return buffer;
		}

		// An immutable cube texture with every mip of `cube` (CubeMapData's layout), through HostImageUpload: RGBA16_FLOAT for
		// an Rgba16Float cube; for a BC6HUfloat cube (M23, Docs/Decisions/0034-m23-contract.md decisions 14 and 15) its blocks
		// as BC6H_UFLOAT on a device with BC support, or on a device without it each face level decompressed with
		// DecompressTextureBlocks to RGBA16_FLOAT (the decode fallback, logged once per cache with the textures' path).
		// Errors: InvalidArgument for a cube whose format or sizes do not describe its texels; those of
		// DecompressTextureBlocks, naming the level and face; those of HostImageUpload::CreateTexture.
		static Result<nvrhi::TextureHandle> UploadCube(const UploadContext& context, const CubeMapData& cube, std::string debugName)
		{
			GraphicsDevice& device = *context.Device;
			const auto fullMipCount = static_cast<uint32_t>(std::bit_width(cube.FaceSize));
			const bool blocks = cube.Format == CubeMapFormat::BC6HUfloat;
			if ((!blocks && cube.Format != CubeMapFormat::Rgba16Float) || cube.FaceSize == 0 || cube.MipCount == 0 || cube.MipCount > fullMipCount
				|| cube.Texels.size() != ComputeCubeMapByteSize(cube.FaceSize, cube.MipCount, cube.Format))
			{
				return MakeError(ErrorCode::InvalidArgument, "the {} cube '{}' of face size {} and {} mips does not hold its {} bytes of texels",
					CubeMapFormatToString(cube.Format), debugName, cube.FaceSize, cube.MipCount, cube.Texels.size());
			}
			const bool decode = blocks && !device.GetInfo().TextureCompressionBC;
			if (blocks)
				LogBlockPath(context, decode);
			nvrhi::TextureDesc desc;
			desc.width = cube.FaceSize;
			desc.height = cube.FaceSize;
			desc.arraySize = CubeMapData::FaceCount;
			desc.mipLevels = cube.MipCount;
			desc.format = blocks && !decode ? nvrhi::Format::BC6H_UFLOAT : nvrhi::Format::RGBA16_FLOAT;
			desc.dimension = nvrhi::TextureDimension::TextureCube;
			desc.debugName = std::move(debugName);
			// The decode fallback's face levels, which the subresources view until the upload returns.
			std::vector<Buffer> decoded;
			std::vector<TextureSubresourceData> subresources;
			subresources.reserve(static_cast<size_t>(cube.MipCount) * CubeMapData::FaceCount);
			if (decode)
				decoded.reserve(static_cast<size_t>(cube.MipCount) * CubeMapData::FaceCount);
			size_t offset = 0;
			for (uint32_t level = 0; level < cube.MipCount; ++level)
			{
				const uint32_t edge = std::max(1U, cube.FaceSize >> level);
				const size_t faceBytes = ComputeCubeMapFaceByteSize(cube.FaceSize, level, cube.Format);
				for (uint32_t face = 0; face < CubeMapData::FaceCount; ++face)
				{
					std::span<const std::byte> data(cube.Texels.data() + offset, faceBytes);
					if (decode)
					{
						Result<Buffer> texels = DecompressTextureBlocks(TextureBlockCodec::BC6H, edge, edge, data);
						if (!texels.has_value())
						{
							return std::unexpected(std::move(texels).error().WithContext(
								std::format("while decoding mip level {}, face {} of the cube '{}'", level, face, desc.debugName)));
						}
						decoded.push_back(std::move(*texels));
						data = decoded.back();
					}
					subresources.push_back({
						.MipLevel = level,
						.ArraySlice = face,
						.Data = data,
						.RowPitch = 0,
						.DepthPitch = 0,
					});
					offset += faceBytes;
				}
			}
			ENGINE_TRY_ASSIGN(TextureUpload upload, device.GetHostImageUpload().CreateTexture(desc, subresources));
			return std::move(upload.Texture);
		}

		// The GPU mirror of `environment`: both cubes and the SH9.
		static Result<GpuEnvironment> UploadEnvironment(const UploadContext& context, const EnvironmentData& environment, const std::string& name)
		{
			GpuEnvironment mirror;
			ENGINE_TRY_ASSIGN(mirror.Skybox, UploadCube(context, environment.Skybox, std::format("{} (skybox)", name)));
			ENGINE_TRY_ASSIGN(mirror.Specular, UploadCube(context, environment.Specular, std::format("{} (specular)", name)));
			mirror.SkyboxMipCount = environment.Skybox.MipCount;
			mirror.SpecularMipCount = environment.Specular.MipCount;
			mirror.IrradianceSH9 = environment.IrradianceSH9;
			return mirror;
		}

		// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 16, stream Q-B): the GPU mirror of `volume`, its
		// probes' coefficients as float4s (xyz the coefficient, w 0) in the asset's order, written by one command list executed
		// at once (not the immediate list: the scene renderer resolves its probes inside the frame, as its meshes). A volume
		// whose counts are outside the format's limits or disagree with its probes (one no loader made, since every loader
		// validates it) is refused, so the shader never reads past the buffer.
		static Result<GpuIrradianceVolume> UploadIrradianceVolume(const UploadContext& context, const IrradianceVolumeData& volume, const std::string& name)
		{
			const auto isCount = [](uint32_t count)
			{
				return count >= MinIrradianceProbesPerAxis && count <= MaxIrradianceProbesPerAxis;
			};
			const size_t probeCount = static_cast<size_t>(volume.CountX) * volume.CountY * volume.CountZ;
			if (!isCount(volume.CountX) || !isCount(volume.CountY) || !isCount(volume.CountZ) || volume.Probes.size() != probeCount)
			{
				return MakeError(ErrorCode::InvalidArgument, "the irradiance volume '{}' of {} x {} x {} probes holds {} probes", name, volume.CountX, volume.CountY,
					volume.CountZ, volume.Probes.size());
			}
			std::vector<glm::vec4> coefficients;
			coefficients.reserve(probeCount * std::tuple_size_v<decltype(IrradianceProbe::SH9)>);
			for (const IrradianceProbe& probe : volume.Probes)
			{
				for (const glm::vec3& coefficient : probe.SH9)
					coefficients.emplace_back(coefficient, 0.0f);
			}
			GraphicsDevice& device = *context.Device;
			nvrhi::BufferDesc desc;
			desc.byteSize = coefficients.size() * sizeof(glm::vec4);
			desc.structStride = sizeof(glm::vec4);
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = std::format("{} (probes)", name);
			ENGINE_TRY_ASSIGN(nvrhi::BufferHandle buffer, device.CreateBuffer(desc));
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): a relightable volume's relight block, in
			// Shared/SkyConstants.h's layout (each probe's nine local coefficients, then its transfer four values a float4), and
			// its probes' baked constant terms. A block whose size disagrees with the probes is refused as the counts are.
			GpuIrradianceVolume mirror{ .Probes = std::move(buffer), .CountX = volume.CountX, .CountY = volume.CountY, .CountZ = volume.CountZ };
			std::vector<glm::vec4> relight;
			if (!volume.Relight.empty())
			{
				if (volume.Relight.size() != probeCount)
				{
					return MakeError(ErrorCode::InvalidArgument, "the irradiance volume '{}' of {} probes holds {} relight blocks", name, probeCount,
						volume.Relight.size());
				}
				relight.reserve(probeCount * SkyRelightProbeVectors);
				for (const IrradianceProbeRelight& block : volume.Relight)
				{
					for (const glm::vec3& coefficient : block.Local)
						relight.emplace_back(coefficient, 0.0f);
					for (size_t index = 0; index < block.Transfer.size(); index += 4)
					{
						glm::vec4 values(0.0f);
						for (size_t component = 0; component < 4 && index + component < block.Transfer.size(); ++component)
							values[static_cast<glm::length_t>(component)] = block.Transfer[index + component];
						relight.push_back(values);
					}
				}
				mirror.ConstantTerms.reserve(probeCount);
				for (const IrradianceProbe& probe : volume.Probes)
					mirror.ConstantTerms.push_back(probe.SH9[0]);
				nvrhi::BufferDesc relightDesc = desc;
				relightDesc.byteSize = relight.size() * sizeof(glm::vec4);
				relightDesc.debugName = std::format("{} (relight)", name);
				ENGINE_TRY_ASSIGN(mirror.Relight, device.CreateBuffer(relightDesc));
			}
			ENGINE_TRY_ASSIGN(const nvrhi::CommandListHandle commandList,
				device.CreateCommandList(nvrhi::CommandListParameters().setEnableImmediateExecution(false)));
			CommandListRecording recording(device, *commandList);
			commandList->writeBuffer(mirror.Probes, coefficients.data(), desc.byteSize);
			if (mirror.Relight != nullptr)
				commandList->writeBuffer(mirror.Relight, relight.data(), relight.size() * sizeof(glm::vec4));
			recording.Execute();
			return mirror;
		}

		// M26 (C26.1, R-LUT; Docs/Decisions/0037-m26-contract.md decision 15, stream X-B): the GPU mirror of `lut` (GpuLut): its
		// entries as a Size^3 RGBA16_FLOAT 3D texture, x red, y green and z blue (the table's red-fastest order is the texture's
		// row-major order), alpha 1. Each value is rounded to the nearest binary16 (glm's integer conversion, identical on every
		// run and configuration), clamped first to binary16's finite range so trilinear filtering never meets an infinity.
		static Result<GpuLut> UploadLut(const UploadContext& context, const LutData& lut, const std::string& name)
		{
			constexpr float MaxHalf = 65504.0f;
			const uint16_t one = glm::packHalf1x16(1.0f);
			std::vector<uint16_t> texels;
			texels.reserve(lut.Values.size() * 4);
			for (const glm::vec3& value : lut.Values)
			{
				for (glm::length_t channel = 0; channel < 3; ++channel)
					texels.push_back(glm::packHalf1x16(std::clamp(value[channel], -MaxHalf, MaxHalf)));
				texels.push_back(one);
			}
			nvrhi::TextureDesc desc;
			desc.dimension = nvrhi::TextureDimension::Texture3D;
			desc.width = lut.Size;
			desc.height = lut.Size;
			desc.depth = lut.Size;
			desc.format = nvrhi::Format::RGBA16_FLOAT;
			desc.isShaderResource = true;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = name;
			const std::array<TextureSubresourceData, 1> subresources = { { { .MipLevel = 0,
				.ArraySlice = 0,
				.Data = std::as_bytes(std::span<const uint16_t>(texels)),
				.RowPitch = static_cast<size_t>(lut.Size) * 4 * sizeof(uint16_t),
				.DepthPitch = static_cast<size_t>(lut.Size) * lut.Size * 4 * sizeof(uint16_t) } } };
			ENGINE_TRY_ASSIGN(TextureUpload upload, context.Device->GetHostImageUpload().CreateTexture(desc, subresources));
			GpuLut mirror;
			mirror.Texture = std::move(upload.Texture);
			mirror.Size = lut.Size;
			mirror.DomainMin = lut.DomainMin;
			mirror.DomainMax = lut.DomainMax;
			return mirror;
		}

		// M26 (C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 22, stream T-C): the GPU mirror of `heightfield`
		// (GpuHeightfield): its samples as a Resolution^2 R16_UNORM texture, sample (x, z) at texel (x, z), so a shader's texel
		// is sample / MaxHeightfieldSample, as Asset/TerrainGeometry.h places it. A heightfield whose resolution is outside the
		// format's limits or disagrees with its samples (one no loader made, since every loader validates it) is refused, so
		// the shader never reads past the texture.
		static Result<GpuHeightfield> UploadHeightfield(const UploadContext& context, const HeightfieldData& heightfield, const std::string& name)
		{
			const uint32_t resolution = heightfield.Resolution;
			if (resolution < MinHeightfieldResolution || resolution > MaxHeightfieldResolution
				|| heightfield.Heights.size() != static_cast<size_t>(resolution) * resolution)
			{
				return MakeError(ErrorCode::InvalidArgument, "the heightfield '{}' of {} samples a side holds {} samples", name, resolution,
					heightfield.Heights.size());
			}
			nvrhi::TextureDesc desc;
			desc.width = resolution;
			desc.height = resolution;
			desc.format = nvrhi::Format::R16_UNORM;
			desc.isShaderResource = true;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = name;
			const std::array<TextureSubresourceData, 1> subresources = { { { .MipLevel = 0,
				.ArraySlice = 0,
				.Data = std::as_bytes(std::span<const uint16_t>(heightfield.Heights)),
				.RowPitch = static_cast<size_t>(resolution) * sizeof(uint16_t) } } };
			ENGINE_TRY_ASSIGN(TextureUpload upload, context.Device->GetHostImageUpload().CreateTexture(desc, subresources));
			GpuHeightfield mirror{ .Heights = std::move(upload.Texture), .Resolution = resolution };
			// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3D): the hole samples, one whole upload, only when one
			// sample is a hole (a heightfield the loaders validated holds none or Resolution^2 flags).
			if (HasHeightfieldHoles(heightfield) && heightfield.Holes.size() == heightfield.Heights.size())
			{
				nvrhi::TextureDesc holesDesc = desc;
				holesDesc.format = nvrhi::Format::R8_UINT;
				holesDesc.debugName = name + ".Holes";
				const std::array<TextureSubresourceData, 1> holes = { { { .MipLevel = 0,
					.ArraySlice = 0,
					.Data = std::as_bytes(std::span<const uint8_t>(heightfield.Holes)),
					.RowPitch = static_cast<size_t>(resolution) } } };
				ENGINE_TRY_ASSIGN(TextureUpload holesUpload, context.Device->GetHostImageUpload().CreateTexture(holesDesc, holes));
				mirror.Holes = std::move(holesUpload.Texture);
			}
			// M54 (decision 3E): each chunk's height range, its edge samples (which its neighbours share) included.
			const TerrainLodLayout layout = ComputeTerrainLodLayout(resolution);
			const uint32_t cells = resolution - 1;
			mirror.ChunkHeights.reserve(static_cast<size_t>(layout.ChunksPerSide) * layout.ChunksPerSide);
			for (uint32_t chunkZ = 0; chunkZ < layout.ChunksPerSide; ++chunkZ)
			{
				for (uint32_t chunkX = 0; chunkX < layout.ChunksPerSide; ++chunkX)
				{
					const glm::uvec2 first = glm::uvec2(chunkX, chunkZ) * TerrainChunkCells;
					const glm::uvec2 last = glm::min(first + TerrainChunkCells, glm::uvec2(cells));
					uint16_t lowest = std::numeric_limits<uint16_t>::max();
					uint16_t highest = 0;
					for (uint32_t z = first.y; z <= last.y; ++z)
					{
						for (uint32_t x = first.x; x <= last.x; ++x)
						{
							const uint16_t sample = heightfield.Heights[x + static_cast<size_t>(resolution) * z];
							lowest = std::min(lowest, sample);
							highest = std::max(highest, sample);
						}
					}
					constexpr float Scale = 1.0f / static_cast<float>(MaxHeightfieldSample);
					mirror.ChunkHeights.emplace_back(static_cast<float>(lowest) * Scale, static_cast<float>(highest) * Scale);
				}
			}
			return mirror;
		}

	}

	namespace {

		// The mesh half of the cache: a vertex and an index buffer, and the attribute stream (M23: the mesh's own, or the
		// shared default stream, grown when needed), filled by one command list (§8.14 item 1). M23 (C23.3, decision 27): a
		// mesh with a skin or morph targets also gets its skin and morph buffers, its vertex buffer is a raw buffer too (the
		// Skinning pass's source), and its deform bounds are computed once (MeshDeform.h).
		struct MeshTraits
		{
			using Data = MeshData;
			using Mirror = GpuMesh;
			static constexpr std::string_view Kind = "mesh";

			// M65 (decision 3F): the bytes of the CPU data an upload copies: every level's vertices, attribute, skin, morph and
			// wind streams and indices.
			[[nodiscard]] static uint64_t GetUploadBytes(const MeshData& mesh)
			{
				uint64_t bytes = std::span(mesh.Vertices).size_bytes() + std::span(mesh.Attributes).size_bytes() + std::span(mesh.Skin).size_bytes()
					+ std::span(mesh.Indices).size_bytes() + std::span(mesh.Wind).size_bytes() + std::span(mesh.LodVertices).size_bytes()
					+ std::span(mesh.LodAttributes).size_bytes() + std::span(mesh.LodWind).size_bytes() + std::span(mesh.LodIndices).size_bytes();
				for (const MeshMorphTarget& target : mesh.MorphTargets)
					bytes += std::span(target.Deltas).size_bytes();
				return bytes;
			}

			[[nodiscard]] static bool HasGpuObjects(const GpuMesh& mirror)
			{
				return mirror.VertexBuffer != nullptr && mirror.AttributeBuffer != nullptr && mirror.IndexBuffer != nullptr && mirror.WindBuffer != nullptr;
			}

			// M46 (decision 3E): `levelZero` followed by `levels`, or `levelZero` itself (no copy) without levels.
			template<typename T>
			[[nodiscard]] static std::span<const T> JoinLevels(const std::vector<T>& levelZero, const std::vector<T>& levels, std::vector<T>& joined)
			{
				if (levels.empty())
					return levelZero;
				joined.reserve(levelZero.size() + levels.size());
				joined.assign(levelZero.begin(), levelZero.end());
				joined.insert(joined.end(), levels.begin(), levels.end());
				return joined;
			}

			// M46 (decision 3L): the wind stream of `mesh` (binding 3): its own buffer of Wind then LodWind, written by
			// `commandList`; or the shared default stream of zeros, a new one of `count` entries when the current one is
			// shorter, which `grown` receives (the caller makes it the shared one once the list has executed).
			[[nodiscard]] static Result<nvrhi::BufferHandle> CreateWindBuffer(const UploadContext& context, nvrhi::ICommandList& commandList,
				const MeshData& mesh, uint32_t count, const std::string& name, DefaultAttributeStream& grown)
			{
				if (!mesh.Wind.empty())
				{
					std::vector<MeshVertexWind> joined;
					const std::span<const MeshVertexWind> wind = JoinLevels(mesh.Wind, mesh.LodWind, joined);
					return Utils::CreateGeometryBuffer(*context.Device, commandList, wind.data(), wind.size_bytes(), false, std::format("{} (wind)", name));
				}
				const DefaultAttributeStream& shared = *context.DefaultWind;
				if (shared.Buffer != nullptr && shared.Count >= count)
					return shared.Buffer;
				const std::vector<MeshVertexWind> zeros(count);
				ENGINE_TRY_ASSIGN(grown.Buffer, Utils::CreateGeometryBuffer(*context.Device, commandList, zeros.data(), zeros.size() * sizeof(MeshVertexWind), false, "GpuResourceCache.DefaultWind"));
				grown.Count = count;
				return grown.Buffer;
			}

			// The attribute stream of `mesh` (binding 1): its own buffer, written by `commandList`; or the shared default
			// stream, a new one of the mesh's vertex count written by `commandList` when the current one is shorter. `grown`
			// receives that new stream, which the caller makes the shared one once the list has executed.
			// M46 (decision 3L): the stream covers the levels' own vertices too (Attributes then LodAttributes).
			[[nodiscard]] static Result<nvrhi::BufferHandle> CreateAttributeBuffer(const UploadContext& context, nvrhi::ICommandList& commandList,
				const MeshData& mesh, uint32_t count, const std::string& name, DefaultAttributeStream& grown)
			{
				if (!mesh.Attributes.empty())
				{
					std::vector<MeshVertexAttributes> joined;
					const std::span<const MeshVertexAttributes> attributes = JoinLevels(mesh.Attributes, mesh.LodAttributes, joined);
					return Utils::CreateGeometryBuffer(*context.Device, commandList, attributes.data(), attributes.size_bytes(), false,
						std::format("{} (attributes)", name));
				}
				const DefaultAttributeStream& shared = *context.DefaultAttributes;
				if (shared.Buffer != nullptr && shared.Count >= count)
					return shared.Buffer;
				const std::vector<MeshVertexAttributes> defaults(count);
				ENGINE_TRY_ASSIGN(grown.Buffer, Utils::CreateGeometryBuffer(*context.Device, commandList, defaults.data(), defaults.size() * sizeof(MeshVertexAttributes), false, "GpuResourceCache.DefaultAttributes"));
				grown.Count = count;
				return grown.Buffer;
			}

			[[nodiscard]] static Result<GpuMesh> Upload(const UploadContext& context, const MeshData& mesh, const std::string& name)
			{
				GraphicsDevice& device = *context.Device;
				if (mesh.Vertices.empty() || mesh.Indices.empty())
					return MakeError(ErrorCode::InvalidArgument, "mesh '{}' has no vertices or no indices", name);
				// Not an immediate command list: the scene renderer resolves its meshes inside the frame (§8.3 pass 1), while the
				// frame's immediate list is open, and NVRHI's validation allows one open immediate list at a time.
				// M23 (C23.3): the Skinning pass addresses a deformable mesh's bytes with 32-bit offsets (Passes/Skinning.slang).
				const bool skinned = !mesh.Skin.empty() && mesh.SkinJointCount > 0;
				const bool morphed = !mesh.MorphTargets.empty();
				const uint64_t vertexBytes = static_cast<uint64_t>(mesh.Vertices.size()) * sizeof(MeshVertex);
				const uint64_t morphTargetBytes = static_cast<uint64_t>(mesh.Vertices.size()) * sizeof(MeshMorphDelta);
				const uint64_t morphBytes = mesh.MorphTargets.size() * morphTargetBytes;
				if ((skinned || morphed) && std::max(vertexBytes, morphBytes) > std::numeric_limits<uint32_t>::max())
					return MakeError(ErrorCode::InvalidArgument, "mesh '{}' is too large to deform: its vertices or morph deltas exceed 4 GiB", name);
				ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle commandList,
					device.CreateCommandList(nvrhi::CommandListParameters().setEnableImmediateExecution(false)));
				CommandListRecording recording(device, *commandList);
				// M46 (decisions 3E and 3L): the levels' own vertices and indices follow level 0's in the same buffers; a mesh
				// without levels uploads exactly its earlier bytes.
				std::vector<MeshVertex> joinedVertices;
				const std::span<const MeshVertex> allVertices = JoinLevels(mesh.Vertices, mesh.LodVertices, joinedVertices);
				std::vector<uint32_t> joinedIndices;
				const std::span<const uint32_t> allIndices = JoinLevels(mesh.Indices, mesh.LodIndices, joinedIndices);
				const auto vertexCount = static_cast<uint32_t>(allVertices.size());
				Result<nvrhi::BufferHandle> vertices = Utils::CreateGeometryBuffer(device, *commandList, allVertices.data(), allVertices.size_bytes(), false,
					std::format("{} (vertices)", name), skinned || morphed);
				Result<nvrhi::BufferHandle> indices = vertices
					? Utils::CreateGeometryBuffer(device, *commandList, allIndices.data(), allIndices.size_bytes(), true, std::format("{} (indices)", name))
					: Result<nvrhi::BufferHandle>(nvrhi::BufferHandle());
				DefaultAttributeStream grown;
				Result<nvrhi::BufferHandle> attributes =
					indices ? CreateAttributeBuffer(context, *commandList, mesh, vertexCount, name, grown) : Result<nvrhi::BufferHandle>(nvrhi::BufferHandle());
				DefaultAttributeStream grownWind;
				Result<nvrhi::BufferHandle> wind =
					attributes ? CreateWindBuffer(context, *commandList, mesh, vertexCount, name, grownWind) : Result<nvrhi::BufferHandle>(nvrhi::BufferHandle());
				Result<nvrhi::BufferHandle> skin = nvrhi::BufferHandle();
				if (wind && skinned)
				{
					skin = Utils::CreateDeformBuffer(device, mesh.Skin.size() * sizeof(MeshSkinVertex), std::format("{} (skin)", name));
					if (skin)
						commandList->writeBuffer(*skin, mesh.Skin.data(), mesh.Skin.size() * sizeof(MeshSkinVertex));
				}
				Result<nvrhi::BufferHandle> morphs = nvrhi::BufferHandle();
				if (wind && skin && morphed)
				{
					// Target by target, each of one delta per vertex.
					morphs = Utils::CreateDeformBuffer(device, morphBytes, std::format("{} (morph targets)", name));
					for (size_t target = 0; morphs && target < mesh.MorphTargets.size(); ++target)
						commandList->writeBuffer(*morphs, mesh.MorphTargets[target].Deltas.data(), morphTargetBytes, target * morphTargetBytes);
				}
				// The list is executed whatever the buffers' results: a list that never executes keeps itself, and the buffer
				// it wrote, alive (CommandListRecording), which would fail the next device loss's recovery. Without every
				// buffer its writes are discarded with them.
				recording.Execute();
				if (!vertices)
					return std::unexpected(std::move(vertices).error());
				if (!indices)
					return std::unexpected(std::move(indices).error());
				if (!attributes)
					return std::unexpected(std::move(attributes).error());
				if (!wind)
					return std::unexpected(std::move(wind).error());
				if (!skin)
					return std::unexpected(std::move(skin).error());
				if (!morphs)
					return std::unexpected(std::move(morphs).error());
				if (grown.Buffer != nullptr)
					*context.DefaultAttributes = std::move(grown);
				if (grownWind.Buffer != nullptr)
					*context.DefaultWind = std::move(grownWind);

				GpuMesh mirror;
				mirror.VertexBuffer = std::move(*vertices);
				mirror.AttributeBuffer = std::move(*attributes);
				mirror.IndexBuffer = std::move(*indices);
				mirror.WindBuffer = std::move(*wind);
				if (skinned || morphed)
				{
					mirror.SkinBuffer = std::move(*skin);
					mirror.MorphBuffer = std::move(*morphs);
					mirror.SkinJointCount = skinned ? mesh.SkinJointCount : 0;
					mirror.MorphTargetCount = static_cast<uint32_t>(mesh.MorphTargets.size());
					mirror.DeformBounds = ComputeMeshDeformBounds(mesh);
				}
				mirror.VertexCount = static_cast<uint32_t>(mesh.Vertices.size());
				mirror.IndexCount = static_cast<uint32_t>(mesh.Indices.size());
				mirror.Submeshes.reserve(mesh.Submeshes.size());
				for (size_t submeshIndex = 0; submeshIndex < mesh.Submeshes.size(); ++submeshIndex)
				{
					const MeshSubmesh& submesh = mesh.Submeshes[submeshIndex];
					GpuSubmesh gpu{
						.IndexOffset = submesh.IndexOffset,
						.IndexCount = submesh.IndexCount,
						.MaterialSlot = submesh.MaterialSlot,
						.Bounds = submesh.Bounds,
					};
					// M46 (decision 3E): each further level's range, past level 0's indices, and bounds over every level.
					for (const MeshLod& lod : mesh.Lods)
					{
						const MeshLodRange& range = lod.Submeshes[submeshIndex];
						gpu.Lods.push_back({ .IndexOffset = static_cast<uint32_t>(mesh.Indices.size()) + range.IndexOffset, .IndexCount = range.IndexCount });
						for (uint32_t position = range.IndexOffset; position < range.IndexOffset + range.IndexCount; ++position)
							gpu.Bounds.Extend(allVertices[mesh.LodIndices[position]].Position);
					}
					mirror.Submeshes.push_back(std::move(gpu));
				}
				mirror.LodScreenSizes.reserve(mesh.Lods.size());
				for (const MeshLod& lod : mesh.Lods)
					mirror.LodScreenSizes.push_back(lod.ScreenSize);
				mirror.CullDistance = mesh.CullDistance; // M49
				mirror.DefaultMaterials.reserve(mesh.Slots.size());
				for (const MeshMaterialSlot& slot : mesh.Slots)
					mirror.DefaultMaterials.push_back(slot.DefaultMaterial);
				mirror.Bounds = mesh.Bounds;
				return mirror;
			}
		};

		// The texture half: an immutable sampled texture with every mip, through HostImageUpload (host image copy where the
		// device allows it, staging otherwise). M23 (decision 15): a block-compressed texture uploads its blocks, or on a
		// device without BC support its decompressed levels (the decode fallback).
		struct TextureTraits
		{
			using Data = TextureData;
			using Mirror = GpuTexture;
			static constexpr std::string_view Kind = "texture";

			// M65 (decision 3F): the bytes of every level's texels.
			[[nodiscard]] static uint64_t GetUploadBytes(const TextureData& texture) { return texture.Pixels.size(); }

			[[nodiscard]] static bool HasGpuObjects(const GpuTexture& mirror) { return mirror.Texture != nullptr; }

			[[nodiscard]] static Result<GpuTexture> Upload(const UploadContext& context, const TextureData& texture, const std::string& name)
			{
				GraphicsDevice& device = *context.Device;
				if (texture.Mips.empty())
					return MakeError(ErrorCode::InvalidArgument, "texture '{}' has no mip levels", name);
				const std::optional<TextureBlockCodec> codec = GetTextureBlockCodec(texture.Format);
				const bool decode = codec.has_value() && !device.GetInfo().TextureCompressionBC;
				if (codec.has_value())
					Utils::LogBlockPath(context, decode);
				ENGINE_TRY_ASSIGN(const nvrhi::Format format, decode ? Utils::ToFallbackFormat(texture.Format) : Utils::ToNvrhiFormat(texture.Format));
				// The decode fallback's levels, which the subresources view until the upload returns.
				std::vector<Buffer> decoded;
				if (decode)
				{
					decoded.reserve(texture.Mips.size());
					for (uint32_t level = 0; level < texture.Mips.size(); ++level)
					{
						Result<Buffer> texels = Utils::DecodeLevel(*codec, texture.Mips[level], GetMipPixels(texture, level));
						if (!texels.has_value())
							return std::unexpected(std::move(texels).error().WithContext(std::format("while decoding mip level {} of texture '{}'", level, name)));
						decoded.push_back(std::move(*texels));
					}
				}
				nvrhi::TextureDesc desc;
				desc.width = texture.Width;
				desc.height = texture.Height;
				desc.mipLevels = static_cast<uint32_t>(texture.Mips.size());
				desc.format = format;
				desc.dimension = nvrhi::TextureDimension::Texture2D;
				desc.debugName = name;
				std::vector<TextureSubresourceData> subresources;
				subresources.reserve(texture.Mips.size());
				for (uint32_t level = 0; level < desc.mipLevels; ++level)
				{
					subresources.push_back({
						.MipLevel = level,
						.ArraySlice = 0,
						.Data = decode ? std::span<const std::byte>(decoded[level]) : GetMipPixels(texture, level),
						.RowPitch = 0,
						.DepthPitch = 0,
					});
				}
				ENGINE_TRY_ASSIGN(TextureUpload upload, device.GetHostImageUpload().CreateTexture(desc, subresources));
				GpuTexture mirror;
				mirror.Texture = std::move(upload.Texture);
				mirror.Path = upload.Path;
				mirror.Format = texture.Format;
				return mirror;
			}
		};

		// The mirrors of one asset type, keyed by (handle, version).
		template<typename Traits>
		class MirrorTable
		{
		public:
			using Data = typename Traits::Data;
			using Mirror = typename Traits::Mirror;

			// The mirror of `handle` at its current version; null gives the placeholder's own mirror without a diagnostic
			// (GpuResourceCache.h).
			[[nodiscard]] const Mirror& Get(const UploadContext& context, AssetHandle handle)
			{
				if (!handle.IsValid())
					return Resolve(context, GetPlaceholderHandle(Data::StaticType), false);
				return Resolve(context, handle, true);
			}

			void CollectStale(const AssetManager& assets, bool releaseUnused)
			{
				std::erase_if(m_Entries, [&assets, releaseUnused](const auto& item)
				{
					return assets.GetVersion(item.first.Handle) != item.first.Version || (releaseUnused && !item.second.IsUsed);
				});
				for (auto& [key, entry] : m_Entries)
					entry.IsUsed = false;
			}

			// M18 (C18.4): GpuResourceCache::TrimUnused for this table (IsTrimmable); the use flags of CollectStale's period
			// stay as they are.
			size_t TrimUnused(const AssetManager& assets)
			{
				return std::erase_if(m_Entries, [&assets](const auto& item)
				{
					return IsTrimmable(assets, item.first, item.second.Value.IsPlaceholder);
				});
			}

			// M65 (decision 3F): whether the mirror of `handle` at its current version is resident.
			[[nodiscard]] bool Contains(const AssetManager& assets, AssetHandle handle) const
			{
				return m_Entries.contains({ .Handle = handle, .Version = assets.GetVersion(handle) });
			}

			// M65 (decision 3F): the prefetch's upload of `handle` (Loaded): nothing when its mirror is resident or it is not of
			// this type; else its upload, inserted only when it succeeded, so a failure leaves the table as it was (RetryAfterTrim
			// tries again after its trim; the draw that needs it reports a failure as Get does). Returns the bytes it copied.
			[[nodiscard]] Result<uint64_t> Prefetch(const UploadContext& context, AssetHandle handle)
			{
				AssetManager& assets = *context.Assets;
				const MirrorKey key = { .Handle = handle, .Version = assets.GetVersion(handle) };
				if (m_Entries.contains(key))
					return uint64_t{ 0 };
				const Result<AssetRef<Asset>> loaded = assets.Load(handle);
				const AssetRef<Data> data = loaded.has_value() ? AssetCast<Data>(*loaded) : nullptr;
				if (data == nullptr)
					return uint64_t{ 0 };
				ENGINE_TRY_ASSIGN(Mirror mirror, Traits::Upload(context, *data, Utils::GetAssetName(assets, handle)));
				mirror.Version = key.Version;
				Entry entry;
				entry.Value = std::move(mirror);
				entry.IsUsed = true;
				m_Entries.insert_or_assign(key, std::move(entry));
				return Traits::GetUploadBytes(*data);
			}

			void Clear() { m_Entries.clear(); }

			[[nodiscard]] size_t GetCount() const { return m_Entries.size(); }

			// Whether a mirror of the table satisfies `predicate` (M23: whether a mesh still binds the shared default stream).
			template<typename Predicate>
			[[nodiscard]] bool AnyMirror(Predicate predicate) const
			{
				return std::ranges::any_of(m_Entries, [&predicate](const auto& item)
				{
					return predicate(item.second.Value);
				});
			}
		private:
			struct Entry
			{
				Mirror Value{};
				std::string UploadError{}; // why this asset's own upload failed; empty when it did not
				bool IsUsed = false;       // got through Get since the last CollectStale
				bool IsReported = false;   // the upload failure was reported to the asset manager
			};
		private:
			// `isDirect`: the caller asked for `handle` itself, not for the placeholder of another asset; only a direct use
			// reports an upload failure under the asset's own handle.
			const Mirror& Resolve(const UploadContext& context, AssetHandle handle, bool isDirect)
			{
				AssetManager& assets = *context.Assets;
				const AssetRef<Data> data = assets.GetOrPlaceholder<Data>(handle);
				const MirrorKey key = { .Handle = handle, .Version = assets.GetVersion(handle) };
				if (const auto found = m_Entries.find(key); found != m_Entries.end())
				{
					Entry& entry = found->second;
					entry.IsUsed = true;
					if (entry.Value.IsPlaceholder)
						MarkPlaceholderUsed(assets);
					if (isDirect)
						ReportFailure(context, handle, entry);
					return entry.Value;
				}

				const AssetHandle placeholder = GetPlaceholderHandle(Data::StaticType);
				const bool isPlaceholderAsset = handle == placeholder;
				if (isDirect)
					NoteLateUpload(context, handle);
				Entry entry;
				entry.IsUsed = true;
				if (!isPlaceholderAsset && data == AssetCast<Data>(assets.GetPlaceholder(Data::StaticType)))
				{
					// Missing, failed or of another type: GetOrPlaceholder recorded the diagnostic.
					entry.Value = Resolve(context, placeholder, false);
					entry.Value.IsPlaceholder = true;
				}
				else
				{
					const std::string name = Utils::GetAssetName(assets, handle);
					Result<Mirror> uploaded = Traits::Upload(context, *data, name);
					if (uploaded)
					{
						entry.Value = std::move(*uploaded);
					}
					else
					{
						// The placeholder's mirror stands in; when the placeholder's own upload failed, its GPU objects stay null.
						// On a lost device the failure is the loss, not the asset's (Utils::IsUploadFailure).
						if (Utils::IsUploadFailure(*context.Device))
						{
							++*context.UploadFailures;
							entry.UploadError = uploaded.error().ToString();
						}
						if (!isPlaceholderAsset)
							entry.Value = Resolve(context, placeholder, false);
						entry.Value.IsPlaceholder = true;
					}
				}
				entry.Value.Version = key.Version;
				const auto inserted = m_Entries.insert_or_assign(key, std::move(entry)).first;
				if (isDirect)
					ReportFailure(context, handle, inserted->second);
				return inserted->second.Value;
			}

			void MarkPlaceholderUsed(const AssetManager& assets)
			{
				const AssetHandle placeholder = GetPlaceholderHandle(Data::StaticType);
				if (const auto found = m_Entries.find({ .Handle = placeholder, .Version = assets.GetVersion(placeholder) }); found != m_Entries.end())
					found->second.IsUsed = true;
			}

			// Reports the failed upload of `handle` once (§8.14 item 7): ASSET_UPLOAD_FAILED, Error, logged once by the asset
			// manager.
			void ReportFailure(const UploadContext& context, AssetHandle handle, Entry& entry)
			{
				if (entry.UploadError.empty() || entry.IsReported)
					return;
				entry.IsReported = true;
				AssetManager& assets = *context.Assets;
				const std::string name = Utils::GetAssetName(assets, handle);
				const AssetHandle placeholder = GetPlaceholderHandle(Data::StaticType);
				const std::string placeholderName = Utils::GetAssetName(assets, placeholder);
				std::string fallback;
				if (handle == placeholder)
					fallback = std::format("it is the {} placeholder, so draws that need it are skipped", Traits::Kind);
				else if (!Traits::HasGpuObjects(entry.Value))
					fallback = std::format("its placeholder '{}' could not be uploaded either, so draws using it are skipped", placeholderName);
				else
					fallback = std::format("its placeholder '{}' is drawn instead", placeholderName);

				// The failure belongs to this process's device, not to the project: the code is runtime-only and does not
				// count for AssetManager::HasErrorDiagnostics.
				AssetDiagnostic diagnostic;
				diagnostic.Severity = DiagnosticSeverity::Error;
				diagnostic.Code = std::string(AssetUploadFailedCode);
				diagnostic.Asset = handle;
				diagnostic.Path = name.substr(0, name.find('#'));
				diagnostic.Message = std::format("cannot upload {} '{}' to the GPU: {}; {}", Traits::Kind, name, entry.UploadError, fallback);
				diagnostic.Hint = "the upload is tried again when the asset changes; when the device is out of memory, use smaller or fewer "
								  "textures";
				assets.ReportDiagnostic(std::move(diagnostic));
			}
		private:
			std::map<MirrorKey, Entry> m_Entries; // node-based: a returned reference survives insertions
		};

	}

	namespace {

		// One material mirror (M8).
		struct MaterialEntry
		{
			GpuMaterial Value{};
			std::string UploadError{}; // why the constants buffer could not be created; empty when it was
			bool IsUsed = false;       // got through GetMaterial since the last CollectStale
			bool IsReported = false;   // the upload failure was reported to the asset manager
		};

		// One environment mirror (M8), or the remembered failure of its (handle, version).
		struct EnvironmentEntry
		{
			GpuEnvironment Value{};
			bool IsValid = false; // the cubes were uploaded
			bool IsUsed = false;
		};

		// M26 (C26.1, stream Q-B): one irradiance volume mirror, or the remembered failure of its (handle, version), as an
		// environment's.
		struct IrradianceVolumeEntry
		{
			GpuIrradianceVolume Value{};
			bool IsValid = false; // the coefficients were uploaded
			bool IsUsed = false;
		};

		// One LUT mirror (M26, stream X-B), or the remembered failure of its (handle, version), as an environment's.
		struct LutEntry
		{
			GpuLut Value{};
			bool IsValid = false; // the 3D texture was uploaded
			bool IsUsed = false;
		};

		// One heightfield mirror (M26, stream T-C), or the remembered failure of its (handle, version), as an environment's.
		struct HeightfieldEntry
		{
			GpuHeightfield Value{};
			bool IsValid = false; // the height texture was uploaded
			bool IsUsed = false;
		};

		// M49 (decision 3L): one build of a Foliage item's cells over a mirror: the entity, World and layers it was built for
		// (the entity names every PickTable slot and item of its cells; World compared bit for bit, the layers by value), its
		// cells, and whether a GetFoliageCells asked for it since the previous CollectStale. M52's merge (the LayerMask
		// rule): the item's LayerMask, which its cells and their items carry, is part of the key, so a Foliage moved to
		// another render layer is built again.
		struct FoliageCellsEntry
		{
			UUID Entity{};
			glm::ivec3 Cell = glm::ivec3(0); // M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): the item's
			glm::mat4 World = glm::mat4(1.0f);
			std::vector<FoliageLayerItem> Layers{};
			uint32_t LayerMask = DefaultRenderLayerMask;
			std::vector<Ref<const RenderStaticCell>> Cells{};
			bool IsUsed = false;
			bool ReceiveDecals = true; // M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): the item's, every cell item's
		};

		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3F): one foliage mirror, or the remembered failure of its (handle,
		// version), as a heightfield's, with its items' cells (decision 3L).
		struct FoliageEntry
		{
			GpuFoliage Value{};
			bool IsValid = false; // the instances loaded
			bool IsUsed = false;
			std::vector<FoliageCellsEntry> Cells{};
		};

		// Removes the entries of `entries` (materials, environments, irradiance volumes, LUTs or heightfields) whose version is
		// no longer their asset's, and with `releaseUnused` those not used since the previous call, then starts the next
		// period.
		template<typename Entry>
		void CollectStaleEntries(std::map<MirrorKey, Entry>& entries, const AssetManager& assets, bool releaseUnused)
		{
			std::erase_if(entries, [&assets, releaseUnused](const auto& item)
			{
				return assets.GetVersion(item.first.Handle) != item.first.Version || (releaseUnused && !item.second.IsUsed);
			});
			for (auto& [key, entry] : entries)
				entry.IsUsed = false;
		}

	}

	struct GpuResourceCache::State
	{
		GraphicsDevice* Device = nullptr; // documented back-reference
		AssetManager* Assets = nullptr;   // documented back-reference
		MirrorTable<MeshTraits> Meshes;
		MirrorTable<TextureTraits> Textures;
		std::map<MirrorKey, MaterialEntry> Materials; // node-based: a returned reference survives insertions
		std::map<MirrorKey, EnvironmentEntry> Environments;
		std::map<MirrorKey, IrradianceVolumeEntry> IrradianceVolumes; // M26 (stream Q-B)
		std::map<MirrorKey, LutEntry> Luts;                           // M26, stream X-B
		std::map<MirrorKey, HeightfieldEntry> Heightfields;           // M26, stream T-C
		std::map<MirrorKey, FoliageEntry> Foliage;                    // M49
		// M60 (decision 3D): the presentation textures by their image, each holding its image, its mirror and whether a draw
		// used it since the previous CollectStale.
		struct PresentationEntry
		{
			Ref<const TextureData> Image{};
			GpuTexture Mirror{};
			bool IsUsed = false;
		};
		std::map<const TextureData*, PresentationEntry> Presentation;
		uint64_t NextFoliageCellVersion = 1; // M49: the foliage cells' Version, unique in the cache
		size_t UploadFailures = 0;
		uint64_t NextGeneration = 1; // GpuMaterial::Generation: only increases
		// M23 (decision 9): the shared default attribute stream of the meshes without one. Dropped with every mirror (Clear,
		// ReleaseGpuObjects); the next mesh upload creates it again. M46 (decision 3L): the shared default wind stream, alike.
		DefaultAttributeStream DefaultAttributes{};
		DefaultAttributeStream DefaultWind{};
		// M23 (decision 15): the Info line naming the block-compressed textures' path was logged. Kept across a device loss:
		// the recovered device has the same specification, so the same path.
		bool BlockPathLogged = false;
		// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decision 26): the cache's registration with its device.
		GpuRecreationRegistration Recreation{};
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the static record buffer and its ranges (the file comment):
		// its capacity and high-water mark in records, each held range by its first record, each held cell's first record and
		// the free places below the mark, by their first record with their counts.
		nvrhi::BufferHandle StaticRecords{};
		uint32_t StaticCapacity = 0;
		uint32_t StaticEnd = 0;
		std::map<uint32_t, StaticRecordRange> StaticRanges;
		std::map<const RenderStaticCell*, uint32_t> StaticFirst;
		std::map<uint32_t, uint32_t> StaticFree;
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B): the static record buffer's growths since
		// construction (GpuResourceCacheStats::StaticRecordGrowths).
		uint64_t StaticRecordGrowths = 0;
		// M67 (decision 3E): the frame's static preparation budget (BeginStaticPreparationFrame), empty until a host sets one.
		std::optional<uint32_t> StaticPreparationBudget{};
		// M67 (the W67.3 review's finding 4): the TrimUnused calls since construction (GetTrimCount).
		uint64_t Trims = 0;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the decal texture arrays (null until the first
		// GetDecalLayer), their capacity in layers, and each held layer's material, its mirror's Generation and whether a
		// GetDecalLayer asked for it since the previous CollectStale, by layer.
		struct DecalLayerEntry
		{
			AssetHandle Material{};
			uint64_t Generation = 0;
			bool Used = false;
		};
		nvrhi::TextureHandle DecalBaseColor{};
		nvrhi::TextureHandle DecalSurface{};
		nvrhi::TextureHandle DecalEmissive{};
		uint32_t DecalCapacity = 0;
		std::vector<DecalLayerEntry> DecalLayers{};
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3F): the prefetch queue in order (an item whose handle left
		// Prefetching passes by), the handles it still holds, the bytes UploadPrefetched uploaded and the late uploads.
		std::deque<AssetHandle> Prefetch{};
		std::set<AssetHandle> Prefetching{};
		uint64_t PrefetchUploadedBytes = 0;
		size_t LateUploads = 0;

		[[nodiscard]] UploadContext GetContext()
		{
			return { .Device = Device,
				.Assets = Assets,
				.UploadFailures = &UploadFailures,
				.BlockPathLogged = &BlockPathLogged,
				.DefaultAttributes = &DefaultAttributes,
				.DefaultWind = &DefaultWind,
				.Prefetching = &Prefetching,
				.LateUploads = &LateUploads };
		}
		// M65 (decision 3F): what UploadPrefetched does with `handle` now, with the bytes its upload would copy.
		enum class PrefetchStep : uint8_t
		{
			Upload, // its asset (and a material's textures) are Loaded or Failed, and its mirror is not resident
			Wait,   // its asset or one of a material's textures is Loading: a later frame
			Drop    // resident, released, failed or gone: nothing to upload
		};
		[[nodiscard]] PrefetchStep GetPrefetchStep(AssetHandle handle, uint64_t& bytes);
		// The texture mirror of `slot`, or of the built-in `fallback` when the slot is empty.
		[[nodiscard]] const GpuTexture& ResolveSlot(const TypedAssetHandle<AssetType::Texture>& slot, AssetHandle fallback);
		// Writes `entry`'s constants: MakeMaterialConstants of `material` with `flags`, into a new buffer, recording a failure
		// as GetMaterial documents (counted and reported once, never on a lost device).
		void WriteMaterialConstants(AssetHandle handle, const MaterialData& material, uint32_t flags, MaterialEntry& entry);
		// Reports the failed constants buffer of material `handle` once (§8.14 item 7).
		void ReportMaterialFailure(AssetHandle handle, MaterialEntry& entry);
		// Reports why `handle` has no mirror, an environment's or an M26 type's (GpuResourceCache.h): once per (handle, version),
		// as its entry is made.
		void ReportMirrorFailure(AssetHandle handle, std::string code, std::string message, std::string hint);
		// M23 (decision 9): drops the shared default attribute stream once no mesh mirror binds it, so a collection or a trim
		// that released every mesh without a stream leaves none of the cache's buffers alive; the next such mesh creates it
		// again. M46 (decision 3L): the shared default wind stream, alike.
		void ReleaseUnboundDefaultAttributes();
		// M43: one attempt of AcquireStaticRecords (RetryAfterTrim's): plans `set`'s new ranges on copies, creates a grown buffer
		// aside, writes the new ranges' records (a grown buffer's every range) through one command list executed at once, and
		// only then commits, `firsts` holding each cell's first record. Errors: those of the creations (Gpu), with nothing
		// changed.
		[[nodiscard]] Status TryAcquireStaticRecords(const RenderStaticSet& set, std::vector<uint32_t>& firsts, uint32_t& recordsWritten);
		// M43: the held ranges' first records of `set`'s cells into `firsts`, and the indices of the cells with an item that
		// hold none, in the set's order.
		[[nodiscard]] std::vector<size_t> FindHeldStaticRecords(const RenderStaticSet& set, std::vector<uint32_t>& firsts) const;
		// M43: marks the ranges of `set`'s cells that have an item, at `firsts`, used since the last CollectStale.
		void MarkStaticRecordsUsed(const RenderStaticSet& set, std::span<const uint32_t> firsts);
		// M43: drops the static record buffer with every range.
		void ClearStaticRecords();
		// M43: the records the held static ranges hold.
		[[nodiscard]] size_t CountStaticRecords() const;
		// M67: the ranges that keep a shared preparation (GpuResourceCacheStats::SharedStaticCellCount).
		[[nodiscard]] size_t CountPreparedStaticCells() const;
		// M59: drops the decal texture arrays with every layer.
		void ClearDecalLayers();
		// M59: whether a GetDecalLayer asked for a held decal layer since the previous CollectStale.
		[[nodiscard]] bool IsAnyDecalLayerUsed() const;
	};

	GpuResourceCache::GpuResourceCache(GraphicsDevice& device, AssetManager& assets)
		: m_State(CreateScope<State>())
	{
		m_State->Device = &device;
		m_State->Assets = &assets;
		// M18 (C18.3, decisions 26 and 27): released with every mirror; the next Get uploads each one again.
		GpuResourceCache* owner = this;
		GpuRecreationHooks hooks;
		hooks.Name = "GpuResourceCache";
		hooks.Release = [owner]()
		{
			owner->ReleaseGpuObjects();
		};
		// M18 (C18.4, decision 43): stale and unloaded mirrors, when a request ran out of GPU memory.
		hooks.TrimUnused = [owner]()
		{
			owner->TrimUnused();
		};
		m_State->Recreation = device.GetRecreation().Register(std::move(hooks));
	}

	GpuResourceCache::~GpuResourceCache() = default;

	const GpuMesh& GpuResourceCache::GetMesh(AssetHandle handle)
	{
		return m_State->Meshes.Get(m_State->GetContext(), handle);
	}

	const GpuTexture& GpuResourceCache::GetTexture(AssetHandle handle)
	{
		return m_State->Textures.Get(m_State->GetContext(), handle);
	}

	const GpuTexture& GpuResourceCache::GetPresentationTexture(const Ref<const TextureData>& image)
	{
		ENGINE_CORE_ASSERT(image != nullptr, "GetPresentationTexture takes an image");
		State& state = *m_State;
		const auto [entry, inserted] = state.Presentation.try_emplace(image.get());
		entry->second.IsUsed = true;
		if (!inserted)
			return entry->second.Mirror;
		entry->second.Image = image;
		Result<GpuTexture> uploaded = TextureTraits::Upload(state.GetContext(), *image, "Photo");
		if (uploaded.has_value())
			entry->second.Mirror = std::move(*uploaded);
		else if (Utils::IsUploadFailure(*state.Device))
		{
			++state.UploadFailures;
			ENGINE_CORE_WARN("Cannot upload a photo of {}x{} texels (its element draws nothing until the album releases it): {}", image->Width, image->Height,
				uploaded.error());
		}
		return entry->second.Mirror;
	}

	const GpuTexture& GpuResourceCache::State::ResolveSlot(const TypedAssetHandle<AssetType::Texture>& slot, AssetHandle fallback)
	{
		return Textures.Get(GetContext(), slot.IsValid() ? slot.GetHandle() : fallback);
	}

	void GpuResourceCache::State::WriteMaterialConstants(AssetHandle handle, const MaterialData& material, uint32_t flags, MaterialEntry& entry)
	{
		MaterialConstants constants = Utils::MakeMaterialConstants(material);
		constants.Flags = flags;
		entry.Value.Flags = flags;
		Result<nvrhi::BufferHandle> created = Utils::CreateMaterialConstants(*Device, constants, std::format("{} (constants)", Utils::GetAssetName(*Assets, handle)));
		if (created.has_value())
		{
			entry.Value.Constants = std::move(*created);
			entry.UploadError.clear();
			return;
		}
		// The previous constants (a rebuild's) hold other flags: draws using the material are skipped instead.
		entry.Value.Constants = nullptr;
		if (Utils::IsUploadFailure(*Device))
		{
			++UploadFailures;
			entry.UploadError = created.error().ToString();
			entry.IsReported = false;
		}
	}

	void GpuResourceCache::State::ReportMaterialFailure(AssetHandle handle, MaterialEntry& entry)
	{
		if (entry.UploadError.empty() || entry.IsReported)
			return;
		entry.IsReported = true;
		const std::string name = Utils::GetAssetName(*Assets, handle);
		AssetDiagnostic diagnostic;
		diagnostic.Severity = DiagnosticSeverity::Error;
		diagnostic.Code = std::string(AssetUploadFailedCode);
		diagnostic.Asset = handle;
		diagnostic.Path = name.substr(0, name.find('#'));
		diagnostic.Message = std::format("cannot create the GPU constants of material '{}': {}; draws using it are skipped", name, entry.UploadError);
		diagnostic.Hint = "the creation is tried again when the material changes; when the device is out of memory, use fewer materials or textures";
		Assets->ReportDiagnostic(std::move(diagnostic));
	}

	void GpuResourceCache::State::ReportMirrorFailure(AssetHandle handle, std::string code, std::string message, std::string hint)
	{
		const std::string name = Utils::GetAssetName(*Assets, handle);
		AssetDiagnostic diagnostic;
		diagnostic.Severity = DiagnosticSeverity::Error;
		diagnostic.Code = std::move(code);
		diagnostic.Asset = handle;
		diagnostic.Path = name.substr(0, name.find('#'));
		diagnostic.Message = std::move(message);
		diagnostic.Hint = std::move(hint);
		Assets->ReportDiagnostic(std::move(diagnostic));
	}

	void GpuResourceCache::State::ReleaseUnboundDefaultAttributes()
	{
		if (DefaultAttributes.Buffer != nullptr)
		{
			const nvrhi::IBuffer* shared = DefaultAttributes.Buffer.Get();
			const bool bound = Meshes.AnyMirror([shared](const GpuMesh& mirror)
			{
				return mirror.AttributeBuffer.Get() == shared;
			});
			if (!bound)
				DefaultAttributes = {};
		}
		if (DefaultWind.Buffer != nullptr)
		{
			const nvrhi::IBuffer* shared = DefaultWind.Buffer.Get();
			const bool bound = Meshes.AnyMirror([shared](const GpuMesh& mirror)
			{
				return mirror.WindBuffer.Get() == shared;
			});
			if (!bound)
				DefaultWind = {};
		}
	}

	const GpuMaterial& GpuResourceCache::GetMaterial(AssetHandle handle)
	{
		State& state = *m_State;
		AssetManager& assets = *state.Assets;
		// A null handle is the Default material (a MeshRenderer slot without a material), without a diagnostic.
		const AssetHandle resolved = handle.IsValid() ? handle : BuiltinAssetHandles::DefaultMaterial;
		const AssetRef<MaterialData> material = assets.GetOrPlaceholder<MaterialData>(resolved);
		const bool isPlaceholder =
			resolved != BuiltinAssetHandles::ErrorMaterial && material == AssetCast<MaterialData>(assets.GetPlaceholder(AssetType::Material));

		// The five maps, empty slots bound to White, FlatNormal or Black (§8.4), each texture at its current version, resolved
		// in slot order.
		const nvrhi::TextureHandle baseColorMap = state.ResolveSlot(material->BaseColorMap, BuiltinAssetHandles::WhiteTexture).Texture;
		const nvrhi::TextureHandle metallicRoughnessMap = state.ResolveSlot(material->MetallicRoughnessMap, BuiltinAssetHandles::WhiteTexture).Texture;
		const GpuTexture& normalMap = state.ResolveSlot(material->NormalMap, BuiltinAssetHandles::FlatNormalTexture);
		// M23 (decision 10): the flags the resolved textures imply. A BC5 normal map holds x and y only, on a device with BC
		// and through the decode fallback alike, so the shader reconstructs z.
		const uint32_t textureFlags = normalMap.Format == TextureFormat::BC5Unorm ? MaterialFlagNormalMapTwoChannel : 0U;
		const std::array<nvrhi::TextureHandle, 5> textures = {
			baseColorMap,
			metallicRoughnessMap,
			normalMap.Texture,
			state.ResolveSlot(material->OcclusionMap, BuiltinAssetHandles::WhiteTexture).Texture,
			state.ResolveSlot(material->EmissiveMap, BuiltinAssetHandles::BlackTexture).Texture,
		};
		const auto assignTextures = [&textures](GpuMaterial& mirror)
		{
			mirror.BaseColorMap = textures[0];
			mirror.MetallicRoughnessMap = textures[1];
			mirror.NormalMap = textures[2];
			mirror.OcclusionMap = textures[3];
			mirror.EmissiveMap = textures[4];
		};

		const MirrorKey key = { .Handle = resolved, .Version = assets.GetVersion(resolved) };
		if (const auto found = state.Materials.find(key); found != state.Materials.end())
		{
			MaterialEntry& entry = found->second;
			entry.IsUsed = true;
			const GpuMaterial& mirror = entry.Value;
			const std::array<nvrhi::TextureHandle, 5> current = {
				mirror.BaseColorMap,
				mirror.MetallicRoughnessMap,
				mirror.NormalMap,
				mirror.OcclusionMap,
				mirror.EmissiveMap,
			};
			// The material's own flags are its version's, which the key fixes; only the textures' can change here.
			const uint32_t flags = (mirror.Flags & ~MaterialFlagNormalMapTwoChannel) | textureFlags;
			if (current != textures || flags != mirror.Flags)
			{
				// A texture changed (a new version, or its placeholder replaced by the asset): new textures, the same constants
				// unless the flags the textures imply changed (decision 10), which the constants hold.
				assignTextures(entry.Value);
				if (flags != entry.Value.Flags)
				{
					state.WriteMaterialConstants(resolved, *material, flags, entry);
					state.ReportMaterialFailure(resolved, entry);
				}
				entry.Value.Generation = state.NextGeneration++;
			}
			return entry.Value;
		}

		if (handle.IsValid())
			NoteLateUpload(state.GetContext(), resolved);
		MaterialEntry entry;
		entry.IsUsed = true;
		assignTextures(entry.Value);
		entry.Value.AlphaMode = material->AlphaMode;
		entry.Value.AlphaCutoff = material->AlphaCutoff;
		entry.Value.DoubleSided = material->DoubleSided;
		entry.Value.Wind = material->Wind;
		entry.Value.Version = key.Version;
		entry.Value.Generation = state.NextGeneration++;
		entry.Value.IsPlaceholder = isPlaceholder;
		state.WriteMaterialConstants(resolved, *material, Utils::MakeMaterialConstants(*material).Flags | textureFlags, entry);
		MaterialEntry& inserted = state.Materials.insert_or_assign(key, std::move(entry)).first->second;
		state.ReportMaterialFailure(resolved, inserted);
		return inserted.Value;
	}

	const GpuEnvironment* GpuResourceCache::GetEnvironment(AssetHandle handle)
	{
		if (!handle.IsValid())
			return nullptr;
		State& state = *m_State;
		AssetManager& assets = *state.Assets;
		// Load first: it publishes the first version (GetVersion is 0 before it), and remembers a failure itself (§7.2).
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		const MirrorKey key = { .Handle = handle, .Version = assets.GetVersion(handle) };
		if (const auto found = state.Environments.find(key); found != state.Environments.end())
		{
			found->second.IsUsed = true;
			return found->second.IsValid ? &found->second.Value : nullptr;
		}

		EnvironmentEntry entry;
		entry.IsUsed = true;
		const std::string id = handle.ToString();
		if (!loaded.has_value())
		{
			// GetOrPlaceholder's codes (AssetManager.h), so every manager reports alike.
			const Error& error = loaded.error();
			if (error.GetCode() == ErrorCode::NotFound)
			{
				state.ReportMirrorFailure(handle, std::string(AssetMissingCode),
					std::format("environment {} is missing; the view is lit with its fallback colour", id), "restore the asset, or assign another one");
			}
			else if (error.GetCode() == ErrorCode::InvalidArgument)
			{
				state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
					std::format("asset {} cannot be used as an Environment; the view is lit with its fallback colour", id),
					"assign an asset of type Environment");
			}
			else
			{
				state.ReportMirrorFailure(handle, std::string(AssetImportFailedCode),
					std::format("environment {} failed to load; the view is lit with its fallback colour: {}", id,
						Error(error).WithHint(std::string()).ToString()),
					error.GetHint());
			}
		}
		else if (const AssetRef<EnvironmentData> environment = AssetCast<EnvironmentData>(*loaded))
		{
			const std::string name = Utils::GetAssetName(assets, handle);
			Result<GpuEnvironment> uploaded = Utils::UploadEnvironment(state.GetContext(), *environment, name);
			if (uploaded.has_value())
			{
				entry.Value = std::move(*uploaded);
				entry.IsValid = true;
			}
			else if (Utils::IsUploadFailure(*state.Device))
			{
				++state.UploadFailures;
				state.ReportMirrorFailure(handle, std::string(AssetUploadFailedCode),
					std::format("cannot upload environment '{}' to the GPU: {}; the view is lit with its fallback colour", name, uploaded.error().ToString()),
					"the upload is tried again when the asset changes; when the device is out of memory, use smaller environments");
			}
		}
		else
		{
			state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
				std::format("asset {} is a {}, not an Environment; the view is lit with its fallback colour", id,
					AssetTypeToString(assets.GetAssetType(handle))),
				"assign an asset of type Environment");
		}
		entry.Value.Version = key.Version;
		EnvironmentEntry& inserted = state.Environments.insert_or_assign(key, std::move(entry)).first->second;
		return inserted.IsValid ? &inserted.Value : nullptr;
	}

	void GpuResourceCache::CollectStale(bool releaseUnused)
	{
		ENGINE_PROFILE_SCOPE("GpuResourceCache::CollectStale");
		// A mirror whose version differs from the asset's current one is stale; besides older versions, that covers the
		// versions a dry run published and then rolled back (AssetManager::RestoreSharedState).
		CollectStaleEntries(m_State->Materials, *m_State->Assets, releaseUnused);
		CollectStaleEntries(m_State->Environments, *m_State->Assets, releaseUnused);
		CollectStaleEntries(m_State->IrradianceVolumes, *m_State->Assets, releaseUnused);
		CollectStaleEntries(m_State->Luts, *m_State->Assets, releaseUnused);
		CollectStaleEntries(m_State->Heightfields, *m_State->Assets, releaseUnused);
		CollectStaleEntries(m_State->Foliage, *m_State->Assets, releaseUnused);
		// M49 (decision 3L): the cells no GetFoliageCells asked for since the previous collection go (a moved or edited Foliage
		// left them behind); the rest start the next period.
		for (FoliageEntry& foliage : m_State->Foliage | std::views::values)
		{
			std::erase_if(foliage.Cells, [](const FoliageCellsEntry& cells)
			{
				return !cells.IsUsed;
			});
			for (FoliageCellsEntry& cells : foliage.Cells)
				cells.IsUsed = false;
		}
		m_State->Meshes.CollectStale(*m_State->Assets, releaseUnused);
		m_State->Textures.CollectStale(*m_State->Assets, releaseUnused);
		m_State->ReleaseUnboundDefaultAttributes();
		// M60: a presentation texture whose image only the cache still holds, and with `releaseUnused` one no draw used.
		std::erase_if(m_State->Presentation, [releaseUnused](const auto& item)
		{
			return item.second.Image.use_count() == 1 || (releaseUnused && !item.second.IsUsed);
		});
		for (auto& [image, entry] : m_State->Presentation)
			entry.IsUsed = false;
		// M43: the static ranges no acquisition used since the last collection are free from now on, in record order.
		State& state = *m_State;
		for (auto range = state.StaticRanges.begin(); range != state.StaticRanges.end();)
		{
			if (range->second.Used)
			{
				range->second.Used = false;
				++range;
				continue;
			}
			state.StaticFirst.erase(range->second.Cell.get());
			FreeStaticPlace(state.StaticFree, state.StaticEnd, range->first, range->second.Count);
			range = state.StaticRanges.erase(range);
		}
		// M59: a scene unload releases the decal arrays no render asked for since the previous collection; the held layers
		// start the next period unused, the first a new material takes when the arrays are full.
		if (releaseUnused && !state.IsAnyDecalLayerUsed())
			state.ClearDecalLayers();
		for (State::DecalLayerEntry& layer : state.DecalLayers)
			layer.Used = false;
	}

	void GpuResourceCache::Clear()
	{
		m_State->Materials.clear();
		m_State->Environments.clear();
		m_State->IrradianceVolumes.clear();
		m_State->Luts.clear();
		m_State->Heightfields.clear();
		m_State->Foliage.clear();
		m_State->Presentation.clear(); // M60
		m_State->Meshes.Clear();
		m_State->Textures.Clear();
		m_State->DefaultAttributes = {};
		m_State->ClearStaticRecords(); // M43
		m_State->DefaultWind = {};
		m_State->ClearDecalLayers(); // M59
		// M65: the prefetch queue; the next frames' draws upload what they need.
		m_State->Prefetch.clear();
		m_State->Prefetching.clear();
	}

	void GpuResourceCache::ReleaseGpuObjects()
	{
		// The mirrors and the shared default attribute stream hold every GPU object of the cache: an upload's command list is
		// executed at once and dropped, and the host images of HostImageUpload are the device's, which GraphicsDevice::Recover
		// releases. NextGeneration and UploadFailures stay, so no material generation from before the loss is ever made again.
		Clear();
	}

	void GpuResourceCache::TrimUnused()
	{
		++m_State->Trims;
		// Only what nothing current needs; the use flags of the host's CollectStale period, the material generation counter
		// and UploadFailures stay, and the shared default attribute stream while a remaining mesh binds it
		// (GpuResourceCache.h): the mirrors of replaced versions and released assets (M65: CollectReleased's rule), then the
		// rest below.
		static_cast<void>(CollectReleased());
		// M60: the presentation textures no draw used since the previous CollectStale; the next draw uploads one again.
		std::erase_if(m_State->Presentation, [](const auto& item)
		{
			return !item.second.IsUsed;
		});
		// M43: the static records are rebuilt from their cells by the next acquisition, compacted, so the buffer goes with its
		// free places; a command list recorded with it holds it until it completes.
		m_State->ClearStaticRecords();
		// M59: the decal arrays, when no render asked for a layer since the host's last collection (the next GetDecalLayer
		// creates and fills them again).
		if (!m_State->IsAnyDecalLayerUsed())
			m_State->ClearDecalLayers();
	}

	size_t GpuResourceCache::CollectReleased()
	{
		ENGINE_PROFILE_SCOPE("GpuResourceCache::CollectReleased");
		State& state = *m_State;
		const AssetManager& assets = *state.Assets;
		const auto trimmable = [&assets](const auto& item)
		{
			return IsTrimmable(assets, item.first, false);
		};
		size_t released = std::erase_if(state.Materials, [&assets](const auto& item)
		{
			return IsTrimmable(assets, item.first, item.second.Value.IsPlaceholder);
		});
		released += std::erase_if(state.Environments, trimmable);
		released += std::erase_if(state.IrradianceVolumes, trimmable);
		released += std::erase_if(state.Luts, trimmable);
		released += std::erase_if(state.Heightfields, trimmable);
		released += std::erase_if(state.Foliage, trimmable);
		released += state.Meshes.TrimUnused(assets);
		released += state.Textures.TrimUnused(assets);
		state.ReleaseUnboundDefaultAttributes();
		return released;
	}

	void GpuResourceCache::QueuePrefetch(std::span<const AssetHandle> handles)
	{
		State& state = *m_State;
		for (const AssetHandle handle : handles)
		{
			const AssetType type = state.Assets->GetAssetType(handle);
			if (type != AssetType::Mesh && type != AssetType::Texture && type != AssetType::Material)
				continue;
			if (state.Prefetching.insert(handle).second)
				state.Prefetch.push_back(handle);
		}
	}

	GpuResourceCache::State::PrefetchStep GpuResourceCache::State::GetPrefetchStep(AssetHandle handle, uint64_t& bytes)
	{
		bytes = 0;
		const AssetState asset = Assets->GetState(handle);
		if (asset == AssetState::Loading)
			return PrefetchStep::Wait;
		if (asset != AssetState::Loaded)
			return PrefetchStep::Drop;
		// Loaded: Load gives what the manager holds, without loading.
		const AssetRef<Asset> loaded = Assets->Load(handle).value_or(nullptr);
		if (const AssetRef<MeshData> mesh = AssetCast<MeshData>(loaded))
		{
			if (Meshes.Contains(*Assets, handle))
				return PrefetchStep::Drop;
			bytes = MeshTraits::GetUploadBytes(*mesh);
			return PrefetchStep::Upload;
		}
		if (const AssetRef<TextureData> texture = AssetCast<TextureData>(loaded))
		{
			if (Textures.Contains(*Assets, handle))
				return PrefetchStep::Drop;
			bytes = TextureTraits::GetUploadBytes(*texture);
			return PrefetchStep::Upload;
		}
		const AssetRef<MaterialData> material = AssetCast<MaterialData>(loaded);
		if (material == nullptr || Materials.contains({ .Handle = handle, .Version = Assets->GetVersion(handle) }))
			return PrefetchStep::Drop;
		bytes = sizeof(MaterialConstants);
		for (const TypedAssetHandle<AssetType::Texture>* slot : { &material->BaseColorMap, &material->MetallicRoughnessMap, &material->NormalMap,
				 &material->OcclusionMap, &material->EmissiveMap })
		{
			if (!slot->IsValid())
				continue;
			// A texture still loading waits; one nobody loaded is left to the draw (the prefetch never loads).
			const AssetState slotState = Assets->GetState(slot->GetHandle());
			if (slotState == AssetState::Loading)
				return PrefetchStep::Wait;
			if (slotState == AssetState::Unloaded)
				return PrefetchStep::Drop;
			if (slotState != AssetState::Loaded || Textures.Contains(*Assets, slot->GetHandle()))
				continue;
			if (const AssetRef<TextureData> texture = AssetCast<TextureData>(Assets->Load(slot->GetHandle()).value_or(nullptr)))
				bytes += TextureTraits::GetUploadBytes(*texture);
		}
		return PrefetchStep::Upload;
	}

	uint64_t GpuResourceCache::UploadPrefetched(uint64_t budgetBytes)
	{
		ENGINE_PROFILE_SCOPE("GpuResourceCache::UploadPrefetched");
		State& state = *m_State;
		// One item's upload: a mesh or texture mirror, or a material's textures then its mirror (GetMaterial).
		const auto prefetch = [this, &state](AssetHandle handle) -> Result<uint64_t>
		{
			const UploadContext context = state.GetContext();
			switch (state.Assets->GetAssetType(handle))
			{
				case AssetType::Mesh:    return state.Meshes.Prefetch(context, handle);
				case AssetType::Texture: return state.Textures.Prefetch(context, handle);
				case AssetType::Material:
				{
					const AssetRef<MaterialData> material = AssetCast<MaterialData>(state.Assets->Load(handle).value_or(nullptr));
					if (material == nullptr)
						return uint64_t{ 0 };
					uint64_t bytes = sizeof(MaterialConstants);
					for (const TypedAssetHandle<AssetType::Texture>* slot : { &material->BaseColorMap, &material->MetallicRoughnessMap, &material->NormalMap,
							 &material->OcclusionMap, &material->EmissiveMap })
					{
						if (!slot->IsValid())
							continue;
						state.Prefetching.erase(slot->GetHandle());
						ENGINE_TRY_ASSIGN(const uint64_t copied, state.Textures.Prefetch(context, slot->GetHandle()));
						bytes += copied;
					}
					static_cast<void>(GetMaterial(handle));
					return bytes;
				}
				default: return uint64_t{ 0 };
			}
		};

		uint64_t uploaded = 0;
		bool any = false;
		std::vector<AssetHandle> waiting;
		while (!state.Prefetch.empty())
		{
			const AssetHandle handle = state.Prefetch.front();
			// Uploaded by a draw meanwhile (a late upload), or dropped.
			if (!state.Prefetching.contains(handle))
			{
				state.Prefetch.pop_front();
				continue;
			}
			uint64_t bytes = 0;
			const State::PrefetchStep step = state.GetPrefetchStep(handle, bytes);
			if (step == State::PrefetchStep::Wait)
			{
				waiting.push_back(handle);
				state.Prefetch.pop_front();
				continue;
			}
			if (step == State::PrefetchStep::Drop)
			{
				state.Prefetching.erase(handle);
				state.Prefetch.pop_front();
				continue;
			}
			// At least one mirror a frame, then while the budget holds.
			if (any && uploaded + bytes > budgetBytes)
				break;
			state.Prefetch.pop_front();
			state.Prefetching.erase(handle);
			uint64_t copied = 0;
			const Status status = RetryAfterTrim(*state.Device, "the streaming prefetch", [&prefetch, handle, &copied]() -> Status
			{
				ENGINE_TRY_ASSIGN(copied, prefetch(handle));
				return {};
			});
			if (!status)
			{
				// Left to the draw that needs it, which uploads it (or reports its failure) as before.
				if (!state.Device->IsLost())
					ENGINE_CORE_WARN("The streaming prefetch leaves '{}' to its first draw: {}", Utils::GetAssetName(*state.Assets, handle), status.error());
				break;
			}
			uploaded += copied;
			any = true;
		}
		// The items still loading keep their places, ahead of the rest.
		state.Prefetch.insert(state.Prefetch.begin(), waiting.begin(), waiting.end());
		state.PrefetchUploadedBytes += uploaded;
		return uploaded;
	}

	void GpuResourceCache::BeginStaticPreparationFrame(uint32_t items)
	{
		m_State->StaticPreparationBudget = items;
	}

	std::optional<uint32_t> GpuResourceCache::GetStaticPreparationBudget() const
	{
		return m_State->StaticPreparationBudget;
	}

	void GpuResourceCache::SpendStaticPreparationBudget(uint32_t items)
	{
		if (std::optional<uint32_t>& budget = m_State->StaticPreparationBudget; budget.has_value())
			*budget -= std::min(*budget, items);
	}

	uint64_t GpuResourceCache::GetTrimCount() const
	{
		return m_State->Trims;
	}

	GpuResourceCacheStats GpuResourceCache::GetStats() const
	{
		return {
			.MeshCount = m_State->Meshes.GetCount(),
			.TextureCount = m_State->Textures.GetCount(),
			.UploadFailures = m_State->UploadFailures,
			.MaterialCount = m_State->Materials.size(),
			.EnvironmentCount = m_State->Environments.size(),
			.IrradianceVolumeCount = m_State->IrradianceVolumes.size(),
			.LutCount = m_State->Luts.size(),
			.HeightfieldCount = m_State->Heightfields.size(),
			.StaticCellCount = m_State->StaticRanges.size(),
			.StaticRecordCount = m_State->CountStaticRecords(),
			.StaticRecordCapacity = m_State->StaticCapacity,
			.FoliageCount = m_State->Foliage.size(),
			.PresentationTextureCount = m_State->Presentation.size(),
			.PrefetchQueued = m_State->Prefetching.size(),
			.PrefetchUploadedBytes = m_State->PrefetchUploadedBytes,
			.LateUploads = m_State->LateUploads,
			.SharedStaticCellCount = m_State->CountPreparedStaticCells(),
			.StaticRecordGrowths = static_cast<size_t>(m_State->StaticRecordGrowths),
		};
	}

	Result<std::vector<uint32_t>> GpuResourceCache::AcquireStaticRecords(const RenderStaticSet& set, uint32_t* written)
	{
		ENGINE_PROFILE_SCOPE("GpuResourceCache::AcquireStaticRecords");
		State& state = *m_State;
		uint64_t records = 0;
		for (const Ref<const RenderStaticCell>& cell : set.Cells)
			records += cell->Items.size();
		// Every record's pick id must stay below 2^32, after StaticPickIdBase.
		if (records >= StaticPickIdBase)
			return MakeError(ErrorCode::InvalidArgument, "a static set of {} instance records exceeds the {} static pick ids", records, StaticPickIdBase);
		std::vector<uint32_t> firsts(set.Cells.size(), 0);
		if (written != nullptr)
			*written = 0;
		// A steady set, all of whose cells are held, takes no place and writes nothing: it only marks its ranges used, with no
		// attempt to retry after a trim.
		if (state.FindHeldStaticRecords(set, firsts).empty())
		{
			state.MarkStaticRecordsUsed(set, firsts);
			return firsts;
		}
		uint32_t recordsWritten = 0;
		ENGINE_TRY(RetryAfterTrim(*state.Device, std::format("the static set's {} instance records", records), [&state, &set, &firsts, &recordsWritten]()
		{
			return state.TryAcquireStaticRecords(set, firsts, recordsWritten);
		}));
		if (written != nullptr)
			*written = recordsWritten;
		return firsts;
	}

	std::vector<size_t> GpuResourceCache::State::FindHeldStaticRecords(const RenderStaticSet& set, std::vector<uint32_t>& firsts) const
	{
		std::vector<size_t> missing;
		for (size_t index = 0; index < set.Cells.size(); ++index)
		{
			const RenderStaticCell& cell = *set.Cells[index];
			if (const auto found = StaticFirst.find(&cell); found != StaticFirst.end())
				firsts[index] = found->second;
			else if (!cell.Items.empty()) // no record, no range (a published cell always holds an item)
				missing.push_back(index);
		}
		return missing;
	}

	void GpuResourceCache::State::MarkStaticRecordsUsed(const RenderStaticSet& set, std::span<const uint32_t> firsts)
	{
		for (size_t index = 0; index < set.Cells.size(); ++index)
		{
			if (const auto range = StaticRanges.find(firsts[index]); !set.Cells[index]->Items.empty() && range != StaticRanges.end())
				range->second.Used = true;
		}
	}

	nvrhi::IBuffer* GpuResourceCache::GetStaticRecordBuffer() const
	{
		return m_State->StaticRecords.Get();
	}

	Status GpuResourceCache::State::TryAcquireStaticRecords(const RenderStaticSet& set, std::vector<uint32_t>& firsts, uint32_t& recordsWritten)
	{
		recordsWritten = 0;
		// The held ranges first (a trim before a retry may have dropped them).
		const std::vector<size_t> missing = FindHeldStaticRecords(set, firsts);
		// The new ranges, planned on copies of the free places and the mark (first-fit, in the set's order).
		std::map<uint32_t, uint32_t> free = missing.empty() ? std::map<uint32_t, uint32_t>() : StaticFree;
		uint32_t end = StaticEnd;
		std::vector<std::pair<size_t, uint32_t>> added; // (the cell's index in the set, its first record)
		for (const size_t index : missing)
		{
			firsts[index] = TakeStaticPlace(free, end, static_cast<uint32_t>(set.Cells[index]->Items.size()));
			added.emplace_back(index, firsts[index]);
		}

		// A buffer that cannot hold the mark is made aside: the first one (or the first after a trim, a Clear or a loss), or a
		// growth of the one that holds the kept ranges (M67, the W67.2 review's finding 8: only that is a growth, zoned and
		// counted in StaticRecordGrowths).
		nvrhi::BufferHandle buffer = StaticRecords;
		uint32_t capacity = StaticCapacity;
		const bool replaces = end > StaticCapacity;
		const bool grows = replaces && StaticRecords != nullptr;
		const auto create = [this, end, &buffer, &capacity]() -> Status
		{
			const uint64_t grown = std::max({ uint64_t{ StaticRecordMinimumCapacity }, std::bit_ceil(uint64_t{ end }), uint64_t{ StaticCapacity } * 2 });
			capacity = static_cast<uint32_t>(std::min<uint64_t>(grown, StaticPickIdBase));
			nvrhi::BufferDesc desc;
			desc.byteSize = uint64_t{ capacity } * sizeof(InstanceRecord);
			desc.structStride = sizeof(InstanceRecord);
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = "GpuResourceCache.StaticInstances";
			ENGINE_TRY_ASSIGN(buffer, Device->CreateBuffer(desc));
			return {};
		};
		if (grows)
		{
			ENGINE_PROFILE_SCOPE("GpuResourceCache::GrowStaticRecords");
			ENGINE_TRY(create());
		}
		else if (replaces)
			ENGINE_TRY(create());
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3G): a grown buffer takes the held ranges from the
		// old one by a GPU copy, recorded before the new ranges' writes, instead of their records written again from the CPU.
		// The W67.3 review's finding 1: only the held ranges, each run of adjacent ones one copy at the same place, never a
		// free place below the mark, which a new range of this acquisition may take: the copies and the writes touch disjoint
		// records, so the list needs no barrier between them.
		std::vector<std::pair<uint32_t, const RenderStaticCell*>> written; // (first record, cell), in record order
		for (const auto& [index, first] : added)
			written.emplace_back(first, set.Cells[index].get());
		std::ranges::sort(written);
		const bool copies = grows && !StaticRanges.empty();
		if (!written.empty() || copies)
		{
			// Each run of adjacent ranges is one write.
			ENGINE_TRY_ASSIGN(const nvrhi::CommandListHandle commandList,
				Device->CreateCommandList(nvrhi::CommandListParameters().setEnableImmediateExecution(false)));
			CommandListRecording recording(*Device, *commandList);
			if (copies)
			{
				uint32_t copyFirst = StaticRanges.begin()->first;
				uint32_t copyCount = 0;
				const auto copy = [&commandList, &buffer, this, &copyFirst, &copyCount]()
				{
					const uint64_t offset = uint64_t{ copyFirst } * sizeof(InstanceRecord);
					commandList->copyBuffer(buffer, offset, StaticRecords, offset, uint64_t{ copyCount } * sizeof(InstanceRecord));
				};
				for (const auto& [first, range] : StaticRanges)
				{
					if (first != copyFirst + copyCount)
					{
						copy();
						copyFirst = first;
						copyCount = 0;
					}
					copyCount += range.Count;
				}
				copy();
			}
			std::vector<InstanceRecord> records;
			uint32_t runFirst = written.empty() ? 0 : written.front().first;
			const auto write = [&commandList, &buffer, &records, &runFirst, &recordsWritten]()
			{
				commandList->writeBuffer(buffer, records.data(), records.size() * sizeof(InstanceRecord), uint64_t{ runFirst } * sizeof(InstanceRecord));
				recordsWritten += static_cast<uint32_t>(records.size());
				records.clear();
			};
			for (const auto& [first, cell] : written)
			{
				if (first != runFirst + records.size())
				{
					write();
					runFirst = first;
				}
				AppendStaticRecords(*cell, first, records);
			}
			if (!records.empty())
				write();
			recording.Execute();
		}

		// Committed: every range of the set is held and used.
		if (!missing.empty())
		{
			StaticRecords = std::move(buffer);
			if (grows)
				++StaticRecordGrowths;
			StaticCapacity = capacity;
			StaticEnd = end;
			StaticFree = std::move(free);
		}
		for (const auto& [index, first] : added)
		{
			StaticRanges[first] = StaticRecordRange{ .Cell = set.Cells[index], .Count = static_cast<uint32_t>(set.Cells[index]->Items.size()) };
			StaticFirst[set.Cells[index].get()] = first;
		}
		MarkStaticRecordsUsed(set, firsts);
		return {};
	}

	void GpuResourceCache::State::ClearDecalLayers()
	{
		DecalBaseColor = nullptr;
		DecalSurface = nullptr;
		DecalEmissive = nullptr;
		DecalCapacity = 0;
		DecalLayers.clear();
	}

	bool GpuResourceCache::State::IsAnyDecalLayerUsed() const
	{
		return std::ranges::any_of(DecalLayers, [](const DecalLayerEntry& layer)
		{
			return layer.Used;
		});
	}

	Result<uint32_t> GpuResourceCache::GetDecalLayer(AssetHandle material, const DecalLayerFill& fill)
	{
		static_assert(MaxDecalLayers == MaxDecalMaterials && DecalLayerCapacities.back() == MaxDecalLayers);
		State& state = *m_State;
		const AssetHandle resolved = material.IsValid() ? material : BuiltinAssetHandles::DefaultMaterial;
		const auto findHeld = [&state, resolved](uint64_t generation) -> std::optional<uint32_t>
		{
			for (size_t layer = 0; layer < state.DecalLayers.size(); ++layer)
			{
				if (state.DecalLayers[layer].Material == resolved && state.DecalLayers[layer].Generation == generation)
					return static_cast<uint32_t>(layer);
			}
			return std::nullopt;
		};
		if (const std::optional<uint32_t> held = findHeld(GetMaterial(resolved).Generation))
		{
			state.DecalLayers[*held].Used = true;
			return *held;
		}
		uint32_t taken = 0;
		ENGINE_TRY(RetryAfterTrim(*state.Device, std::format("the decal layer of material {}", resolved), [this, &state, resolved, &fill, &taken, &findHeld]() -> Status
		{
			// Each attempt plans again: a trim before a retry may have released the arrays.
			const GpuMaterial mirror = GetMaterial(resolved);
			if (const std::optional<uint32_t> held = findHeld(mirror.Generation))
			{
				state.DecalLayers[*held].Used = true;
				taken = *held;
				return {};
			}
			std::optional<uint32_t> place;
			if (state.DecalLayers.size() < state.DecalCapacity)
				place = static_cast<uint32_t>(state.DecalLayers.size());
			for (size_t layer = 0; !place.has_value() && layer < state.DecalLayers.size(); ++layer)
			{
				if (!state.DecalLayers[layer].Used)
					place = static_cast<uint32_t>(layer);
			}
			uint32_t capacity = state.DecalCapacity;
			const bool grows = !place.has_value();
			if (grows)
			{
				const auto next = std::ranges::find_if(DecalLayerCapacities, [capacity](uint32_t count)
				{
					return count > capacity;
				});
				if (next == DecalLayerCapacities.end())
				{
					return MakeError(ErrorCode::Unsupported, "every one of the {} decal layers holds a material a render asked for since the last collection",
						MaxDecalLayers);
				}
				capacity = *next;
				place = static_cast<uint32_t>(state.DecalLayers.size());
			}

			// Grown arrays are created aside, and every held layer is filled into them with the new one.
			DecalLayerArrays arrays{ .BaseColor = state.DecalBaseColor, .Surface = state.DecalSurface, .Emissive = state.DecalEmissive, .Capacity = capacity };
			std::array<nvrhi::TextureHandle, 3> created{};
			if (grows)
			{
				constexpr std::array<nvrhi::Format, 3> Formats = { DecalBaseColorFormat, DecalSurfaceFormat, DecalEmissiveFormat };
				constexpr std::array<const char*, 3> Names = { "GpuResourceCache.DecalBaseColor", "GpuResourceCache.DecalSurface", "GpuResourceCache.DecalEmissive" };
				for (size_t index = 0; index < created.size(); ++index)
				{
					nvrhi::TextureDesc desc;
					desc.dimension = nvrhi::TextureDimension::Texture2DArray;
					desc.width = DecalLayerSize;
					desc.height = DecalLayerSize;
					desc.arraySize = capacity;
					desc.mipLevels = DecalLayerMipCount;
					desc.format = Formats[index];
					desc.isRenderTarget = true;
					desc.initialState = nvrhi::ResourceStates::ShaderResource;
					desc.keepInitialState = true;
					desc.debugName = Names[index];
					ENGINE_TRY_ASSIGN(created[index], state.Device->CreateTexture(desc));
				}
				arrays.BaseColor = created[0];
				arrays.Surface = created[1];
				arrays.Emissive = created[2];
			}
			// Every fill's objects are created before the command list opens (the W59.2 review's finding 1), so the recording
			// only records and always ends with Execute, and a failure returns with nothing committed: every layer as it was.
			std::vector<DecalLayerFillRecorder> recorders;
			std::vector<uint64_t> refilled;
			if (grows)
			{
				for (size_t layer = 0; layer < state.DecalLayers.size(); ++layer)
				{
					const GpuMaterial held = GetMaterial(state.DecalLayers[layer].Material);
					Result<DecalLayerFillRecorder> refill = fill(held, arrays, static_cast<uint32_t>(layer));
					if (!refill)
						return std::unexpected(std::move(refill).error());
					recorders.push_back(std::move(*refill));
					refilled.push_back(held.Generation);
				}
			}
			// The fills' results are checked by hand, here and above: the attempt lies within one source line, the ENGINE_TRY
			// around RetryAfterTrim, so ENGINE_TRY_ASSIGN's locals would share the command list's __LINE__.
			Result<DecalLayerFillRecorder> newLayer = fill(mirror, arrays, *place);
			if (!newLayer)
				return std::unexpected(std::move(newLayer).error());
			recorders.push_back(std::move(*newLayer));
			ENGINE_TRY_ASSIGN(const nvrhi::CommandListHandle commandList,
				state.Device->CreateCommandList(nvrhi::CommandListParameters().setEnableImmediateExecution(false)));
			CommandListRecording recording(*state.Device, *commandList);
			for (const DecalLayerFillRecorder& record : recorders)
			{
				if (record)
					record(*commandList);
			}
			recording.Execute();

			// Committed: the arrays, the refilled layers' generations and the new layer.
			if (grows)
			{
				state.DecalBaseColor = std::move(created[0]);
				state.DecalSurface = std::move(created[1]);
				state.DecalEmissive = std::move(created[2]);
				state.DecalCapacity = capacity;
				for (size_t layer = 0; layer < refilled.size(); ++layer)
					state.DecalLayers[layer].Generation = refilled[layer];
			}
			if (*place == state.DecalLayers.size())
				state.DecalLayers.emplace_back();
			state.DecalLayers[*place] = { .Material = resolved, .Generation = mirror.Generation, .Used = true };
			taken = *place;
			return {};
		}));
		return taken;
	}

	DecalLayerArrays GpuResourceCache::GetDecalLayers() const
	{
		const State& state = *m_State;
		return { .BaseColor = state.DecalBaseColor, .Surface = state.DecalSurface, .Emissive = state.DecalEmissive, .Capacity = state.DecalCapacity };
	}

	void GpuResourceCache::State::ClearStaticRecords()
	{
		StaticRecords = nullptr;
		StaticCapacity = 0;
		StaticEnd = 0;
		StaticRanges.clear();
		StaticFirst.clear();
		StaticFree.clear();
	}

	size_t GpuResourceCache::State::CountPreparedStaticCells() const
	{
		return static_cast<size_t>(std::ranges::count_if(StaticRanges | std::views::values, [](const StaticRecordRange& range)
		{
			return range.Prepared != nullptr;
		}));
	}

	Ref<const Detail::SceneRendererStaticCell> GpuResourceCache::FindPreparedStaticCell(const RenderStaticCell& cell) const
	{
		const State& state = *m_State;
		const auto first = state.StaticFirst.find(&cell);
		if (first == state.StaticFirst.end())
			return nullptr;
		const auto range = state.StaticRanges.find(first->second);
		return range != state.StaticRanges.end() ? range->second.Prepared : nullptr;
	}

	void GpuResourceCache::StorePreparedStaticCell(const RenderStaticCell& cell, Ref<const Detail::SceneRendererStaticCell> prepared)
	{
		State& state = *m_State;
		const auto first = state.StaticFirst.find(&cell);
		if (first == state.StaticFirst.end())
			return;
		if (const auto range = state.StaticRanges.find(first->second); range != state.StaticRanges.end())
			range->second.Prepared = std::move(prepared);
	}

	size_t GpuResourceCache::State::CountStaticRecords() const
	{
		size_t records = 0;
		for (const StaticRecordRange& range : StaticRanges | std::views::values)
			records += range.Count;
		return records;
	}

	// M26 (C26.1, Docs/Decisions/0037-m26-contract.md decision 16; stream Q-B): as GetEnvironment, an irradiance volume without a
	// placeholder: a missing or failed one lights with the Environment.
	const GpuIrradianceVolume* GpuResourceCache::GetIrradianceVolume(AssetHandle handle)
	{
		if (!handle.IsValid())
			return nullptr;
		State& state = *m_State;
		AssetManager& assets = *state.Assets;
		// Load first: it publishes the first version (GetVersion is 0 before it), and remembers a failure itself (§7.2).
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		const MirrorKey key = { .Handle = handle, .Version = assets.GetVersion(handle) };
		if (const auto found = state.IrradianceVolumes.find(key); found != state.IrradianceVolumes.end())
		{
			found->second.IsUsed = true;
			return found->second.IsValid ? &found->second.Value : nullptr;
		}

		IrradianceVolumeEntry entry;
		entry.IsUsed = true;
		const std::string id = handle.ToString();
		if (!loaded.has_value())
		{
			// GetOrPlaceholder's codes (AssetManager.h), so every manager reports alike.
			const Error& error = loaded.error();
			if (error.GetCode() == ErrorCode::NotFound)
			{
				state.ReportMirrorFailure(handle, std::string(AssetMissingCode),
					std::format("irradiance volume {} is missing; its probes light nothing", id), "bake the scene's lighting again, or assign another volume");
			}
			else if (error.GetCode() == ErrorCode::InvalidArgument)
			{
				state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
					std::format("asset {} cannot be used as an IrradianceVolume; its probes light nothing", id), "assign an asset of type IrradianceVolume");
			}
			else
			{
				state.ReportMirrorFailure(handle, std::string(AssetImportFailedCode),
					std::format("irradiance volume {} failed to load; its probes light nothing: {}", id, Error(error).WithHint(std::string()).ToString()),
					error.GetHint());
			}
		}
		else if (const AssetRef<IrradianceVolumeData> volume = AssetCast<IrradianceVolumeData>(*loaded))
		{
			const std::string name = Utils::GetAssetName(assets, handle);
			Result<GpuIrradianceVolume> uploaded = Utils::UploadIrradianceVolume(state.GetContext(), *volume, name);
			if (uploaded.has_value())
			{
				entry.Value = std::move(*uploaded);
				entry.IsValid = true;
			}
			else if (Utils::IsUploadFailure(*state.Device))
			{
				++state.UploadFailures;
				state.ReportMirrorFailure(handle, std::string(AssetUploadFailedCode),
					std::format("cannot upload irradiance volume '{}' to the GPU: {}; its probes light nothing", name, uploaded.error().ToString()),
					"the upload is tried again when the asset changes; when the device is out of memory, use fewer or smaller volumes");
			}
		}
		else
		{
			state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
				std::format("asset {} is a {}, not an IrradianceVolume; its probes light nothing", id, AssetTypeToString(assets.GetAssetType(handle))),
				"assign an asset of type IrradianceVolume");
		}
		entry.Value.Version = key.Version;
		IrradianceVolumeEntry& inserted = state.IrradianceVolumes.insert_or_assign(key, std::move(entry)).first->second;
		return inserted.IsValid ? &inserted.Value : nullptr;
	}

	const GpuLut* GpuResourceCache::GetLut(AssetHandle handle)
	{
		// M26 (stream X-B, decision 15): kept as GetEnvironment keeps environments; a LUT has no placeholder, so a failure
		// grades nothing.
		if (!handle.IsValid())
			return nullptr;
		State& state = *m_State;
		AssetManager& assets = *state.Assets;
		// Load first: it publishes the first version (GetVersion is 0 before it), and remembers a failure itself (§7.2).
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		const MirrorKey key = { .Handle = handle, .Version = assets.GetVersion(handle) };
		if (const auto found = state.Luts.find(key); found != state.Luts.end())
		{
			found->second.IsUsed = true;
			return found->second.IsValid ? &found->second.Value : nullptr;
		}

		LutEntry entry;
		entry.IsUsed = true;
		const std::string id = handle.ToString();
		if (!loaded.has_value())
		{
			// GetOrPlaceholder's codes (AssetManager.h), so every manager reports alike.
			const Error& error = loaded.error();
			if (error.GetCode() == ErrorCode::NotFound)
			{
				state.ReportMirrorFailure(handle, std::string(AssetMissingCode), std::format("LUT {} is missing; the image is not graded", id),
					"restore the asset, or assign another one");
			}
			else if (error.GetCode() == ErrorCode::InvalidArgument)
			{
				state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
					std::format("asset {} cannot be used as a LUT; the image is not graded", id), "assign an asset of type Lut");
			}
			else
			{
				state.ReportMirrorFailure(handle, std::string(AssetImportFailedCode),
					std::format("LUT {} failed to load; the image is not graded: {}", id, Error(error).WithHint(std::string()).ToString()),
					error.GetHint());
			}
		}
		else if (const AssetRef<LutData> lut = AssetCast<LutData>(*loaded))
		{
			const std::string name = Utils::GetAssetName(assets, handle);
			Result<GpuLut> uploaded = Utils::UploadLut(state.GetContext(), *lut, name);
			if (uploaded.has_value())
			{
				entry.Value = std::move(*uploaded);
				entry.IsValid = true;
			}
			else if (Utils::IsUploadFailure(*state.Device))
			{
				++state.UploadFailures;
				state.ReportMirrorFailure(handle, std::string(AssetUploadFailedCode),
					std::format("cannot upload LUT '{}' to the GPU: {}; the image is not graded", name, uploaded.error().ToString()),
					"the upload is tried again when the asset changes; when the device is out of memory, use a smaller LUT");
			}
		}
		else
		{
			state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
				std::format("asset {} is a {}, not a LUT; the image is not graded", id, AssetTypeToString(assets.GetAssetType(handle))),
				"assign an asset of type Lut");
		}
		entry.Value.Version = key.Version;
		LutEntry& inserted = state.Luts.insert_or_assign(key, std::move(entry)).first->second;
		return inserted.IsValid ? &inserted.Value : nullptr;
	}

	const GpuHeightfield* GpuResourceCache::GetHeightfield(AssetHandle handle)
	{
		// M26 (stream T-C, decision 22): kept as GetEnvironment keeps environments; a heightfield has no placeholder, so a
		// failure draws no terrain.
		if (!handle.IsValid())
			return nullptr;
		State& state = *m_State;
		AssetManager& assets = *state.Assets;
		// Load first: it publishes the first version (GetVersion is 0 before it), and remembers a failure itself (§7.2).
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		const MirrorKey key = { .Handle = handle, .Version = assets.GetVersion(handle) };
		if (const auto found = state.Heightfields.find(key); found != state.Heightfields.end())
		{
			found->second.IsUsed = true;
			return found->second.IsValid ? &found->second.Value : nullptr;
		}

		HeightfieldEntry entry;
		entry.IsUsed = true;
		const std::string id = handle.ToString();
		if (!loaded.has_value())
		{
			// GetOrPlaceholder's codes (AssetManager.h), so every manager reports alike.
			const Error& error = loaded.error();
			if (error.GetCode() == ErrorCode::NotFound)
			{
				state.ReportMirrorFailure(handle, std::string(AssetMissingCode), std::format("heightfield {} is missing; its terrain is not drawn", id),
					"restore the asset, or assign another heightfield");
			}
			else if (error.GetCode() == ErrorCode::InvalidArgument)
			{
				state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
					std::format("asset {} cannot be used as a Heightfield; its terrain is not drawn", id), "assign an asset of type Heightfield");
			}
			else
			{
				state.ReportMirrorFailure(handle, std::string(AssetImportFailedCode),
					std::format("heightfield {} failed to load; its terrain is not drawn: {}", id, Error(error).WithHint(std::string()).ToString()),
					error.GetHint());
			}
		}
		else if (const AssetRef<HeightfieldData> heightfield = AssetCast<HeightfieldData>(*loaded))
		{
			const std::string name = Utils::GetAssetName(assets, handle);
			Result<GpuHeightfield> uploaded = Utils::UploadHeightfield(state.GetContext(), *heightfield, name);
			if (uploaded.has_value())
			{
				entry.Value = std::move(*uploaded);
				entry.IsValid = true;
			}
			else if (Utils::IsUploadFailure(*state.Device))
			{
				++state.UploadFailures;
				state.ReportMirrorFailure(handle, std::string(AssetUploadFailedCode),
					std::format("cannot upload heightfield '{}' to the GPU: {}; its terrain is not drawn", name, uploaded.error().ToString()),
					"the upload is tried again when the asset changes; when the device is out of memory, use a smaller heightfield");
			}
		}
		else
		{
			state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
				std::format("asset {} is a {}, not a Heightfield; its terrain is not drawn", id, AssetTypeToString(assets.GetAssetType(handle))),
				"assign an asset of type Heightfield");
		}
		entry.Value.Version = key.Version;
		HeightfieldEntry& inserted = state.Heightfields.insert_or_assign(key, std::move(entry)).first->second;
		return inserted.IsValid ? &inserted.Value : nullptr;
	}

	const GpuFoliage* GpuResourceCache::GetFoliage(AssetHandle handle)
	{
		// M49 (decision 3F): kept as GetHeightfield keeps heightfields; the instances have no placeholder, so a failure draws no
		// scatter. The mirror holds only CPU data: the loaded instances and their cells.
		if (!handle.IsValid())
			return nullptr;
		State& state = *m_State;
		AssetManager& assets = *state.Assets;
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		const MirrorKey key = { .Handle = handle, .Version = assets.GetVersion(handle) };
		if (const auto found = state.Foliage.find(key); found != state.Foliage.end())
		{
			found->second.IsUsed = true;
			return found->second.IsValid ? &found->second.Value : nullptr;
		}

		FoliageEntry entry;
		entry.IsUsed = true;
		const std::string id = handle.ToString();
		if (!loaded.has_value())
		{
			const Error& error = loaded.error();
			if (error.GetCode() == ErrorCode::NotFound)
			{
				state.ReportMirrorFailure(handle, std::string(AssetMissingCode), std::format("foliage instances {} are missing; their scatter is not drawn", id),
					"restore the asset, or clear the Foliage's Instances");
			}
			else if (error.GetCode() == ErrorCode::InvalidArgument)
			{
				state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
					std::format("asset {} cannot be used as Foliage instances; its scatter is not drawn", id), "assign an asset of type Foliage");
			}
			else
			{
				state.ReportMirrorFailure(handle, std::string(AssetImportFailedCode),
					std::format("foliage instances {} failed to load; their scatter is not drawn: {}", id, Error(error).WithHint(std::string()).ToString()),
					error.GetHint());
			}
		}
		else if (const AssetRef<FoliageData> foliage = AssetCast<FoliageData>(*loaded))
		{
			entry.Value.Data = foliage;
			entry.Value.Cells = GetFoliageCellRanges(*foliage);
			entry.IsValid = true;
		}
		else
		{
			state.ReportMirrorFailure(handle, std::string(AssetTypeMismatchCode),
				std::format("asset {} is a {}, not Foliage instances; its scatter is not drawn", id, AssetTypeToString(assets.GetAssetType(handle))),
				"assign an asset of type Foliage");
		}
		entry.Value.Version = key.Version;
		FoliageEntry& inserted = state.Foliage.insert_or_assign(key, std::move(entry)).first->second;
		return inserted.IsValid ? &inserted.Value : nullptr;
	}

	const std::vector<Ref<const RenderStaticCell>>* GpuResourceCache::GetFoliageCells(const FoliageItem& item)
	{
		ENGINE_PROFILE_SCOPE("GpuResourceCache::GetFoliageCells");
		const GpuFoliage* mirror = GetFoliage(item.Instances);
		if (mirror == nullptr)
			return nullptr;
		State& state = *m_State;
		const auto found = state.Foliage.find(MirrorKey{ .Handle = item.Instances, .Version = mirror->Version });
		if (found == state.Foliage.end())
			return nullptr;
		std::vector<FoliageCellsEntry>& builds = found->second.Cells;
		const auto build = std::ranges::find_if(builds, [&item](const FoliageCellsEntry& cells)
		{
			// M68 (decision 3C): keyed by the item's Cell and its World relative to it, which no render origin changes.
			return cells.Entity == item.Entity && cells.Cell == item.Cell && std::memcmp(&cells.World, &item.World, sizeof(glm::mat4)) == 0
				&& cells.Layers == item.Layers && cells.LayerMask == item.LayerMask && cells.ReceiveDecals == item.ReceiveDecals;
		});
		if (build != builds.end())
		{
			build->IsUsed = true;
			return &build->Cells;
		}
		FoliageCellsEntry& made = builds.emplace_back();
		made.Entity = item.Entity;
		made.Cell = item.Cell; // M68
		made.World = item.World;
		made.Layers = item.Layers;
		made.LayerMask = item.LayerMask;
		made.ReceiveDecals = item.ReceiveDecals; // M59
		{
			ENGINE_PROFILE_SCOPE("GpuResourceCache::BuildFoliageCells");
			made.Cells = BuildFoliageCells(item, *mirror->Data, mirror->Cells, state.NextFoliageCellVersion);
		}
		state.NextFoliageCellVersion += made.Cells.size();
		made.IsUsed = true;
		return &made.Cells;
	}

}
