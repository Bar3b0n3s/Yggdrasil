#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Core/Aabb.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticDraws.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/ShadowPass.h"

#include <glm/mat4x4.hpp>
#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

// The renderer's prepared static cells (M43, Docs/Decisions/0061-m43-static-scenery.md decision 3; M67,
// Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3C and 3D; Renderer/SceneRendererStatic.cpp): a cell's
// renderer-independent preparation, which the renderers of one GpuResourceCache share
// (GpuResourceCache::FindPreparedStaticCell) and each maps to its own key tables. An implementation detail of the
// SceneRenderer (Detail), public so the tests can compare a cell's preparation with its items'.

namespace Engine {

	class GpuResourceCache;

	namespace Detail {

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

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): one static cell prepared, keyed by the cell object it holds
		// (RenderStaticSet.h: cell versions are unique only within one scene's set) and the mirrors it was prepared from: its
		// items' camera draws and shadow casters, its box (the world box of its draws' moved bounds, inflated by
		// InflateStaticCellBox; Unbounded when a draw's bounds are empty, which no view culls) and its casters' (CasterBox,
		// CastersUnbounded), its submesh draws (what a view that culls the cell adds to CulledSubmeshes), its distinct
		// materials (R-MATSET's Keep for a culled cell), its items' entities sorted (the selection's lookup), and the first item
		// whose world matrix is not finite. Prepared when its cell first reaches a renderer and again when a mirror it depends
		// on changed. M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3C and 3D): renderer-independent and
		// immutable, shared by every renderer of a cache (GpuResourceCache::FindPreparedStaticCell), each of which maps its
		// distinct keys to its own (SceneRendererStaticCellKeys): Keys and CasterKeys hold the keys of its draws and casters by
		// content, in the order its items first use them, which its draws' Keys and FadeKeys and its casters' Key and Levels'
		// keys index; DefaultMorphs, the items whose mesh morphs by its default weights (each renderer reports an entity once).
		// Prepared per cell (PrepareStaticCell): the items that share their mesh, materials, mirroring, parameters and shadow
		// casting resolve their mesh, materials, keys and casters once.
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
			std::vector<SceneRendererStaticKey> Keys{};
			std::vector<StaticShadowKey> CasterKeys{};
			std::vector<std::pair<UUID, AssetHandle>> DefaultMorphs{};
		};

		// M67 (decision 3C): `cell` prepared from `cache`'s mirrors (SceneRendererStaticCell): each item's camera draws
		// (PrepareViewDraws' rule: the submeshes with indices, each with its material's variants), its shadow casters
		// (ShadowPass::AppendStaticItemCasters), its boxes and the mirrors it reads, once per distinct mesh, materials,
		// mirroring, parameters and shadow casting among the cell's items, each item adding its matrix's part. Main thread (the
		// cache's mirrors).
		[[nodiscard]] Ref<const SceneRendererStaticCell> PrepareStaticCell(GpuResourceCache& cache, const Ref<const RenderStaticCell>& cell);

	}

}
