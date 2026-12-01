#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace Engine {

	// M26 (C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 20): a terrain's material layers, one per channel of
	// its splat maps. M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3A): eight, layers 0 to 3 weighed by
	// SplatMap's red, green, blue and alpha, layers 4 to 7 by SplatMap2's.
	inline constexpr uint32_t MaxTerrainLayers = 8;
	inline constexpr float MaxTerrainSize = 100000.0f;
	// M54: the longest Surface name a TerrainLayer holds, in bytes.
	inline constexpr uint32_t MaxTerrainSurfaceNameBytes = 64;
	// M54: the steepest TriplanarSlope, in degrees, and the band past it over which a Triplanar layer blends from its top
	// projection to its side projections.
	inline constexpr float MaxTerrainTriplanarSlope = 89.0f;
	inline constexpr float TerrainTriplanarBlendDegrees = 10.0f;
	// M54: the most levels coarser than its view's that a terrain's shadow chunks draw (Renderer/TerrainLod.h's MaxTerrainLod).
	inline constexpr uint32_t MaxTerrainShadowLodOffset = 5;

	// Registry struct "TerrainLayer": one material layer of a Terrain, tiled over its surface.
	struct TerrainLayer
	{
		TypedAssetHandle<AssetType::Texture> BaseColorMap{}; // null: white (the layer is its Tint)
		TypedAssetHandle<AssetType::Texture> NormalMap{};    // null: flat
		glm::vec3 Tint = glm::vec3(1.0f);                    // linear, multiplies the base colour
		float Tiling = 4.0f;                                 // metres per repeat of the layer's maps, (0, 1000]
		float Roughness = 0.9f;                              // perceptual, [0, 1]
		float Metallic = 0.0f;                               // [0, 1]
		// M54 (decision 3A): drawn from the side on faces steeper than the terrain's TriplanarSlope (see TerrainComponent).
		bool Triplanar = false;
		// M54 (decision 3H): the layer's surface name, at most MaxTerrainSurfaceNameBytes; empty keeps the TerrainCollider's
		// surface on the cells the layer dominates. Friction and Restitution apply only when Surface names one.
		std::string Surface{};
		float Friction = 0.5f;    // [0, MaxPhysicsFriction]
		float Restitution = 0.0f; // [0, 1]
	};

	// Registry name "Terrain", version 2, category Terrain (M26, C26.1, C-TERR; decisions 4, 20, 21 and 22; M54's Terrain 2,
	// Docs/Decisions/0074-m54-terrain-for-islands.md decision 3A): a heightfield laid out under the entity and drawn with up to
	// eight splatted material layers. Requires Transform.
	//   - The surface: Heightfield's samples spread over Size metres along local X and Z from the entity's origin, heights up
	//     to HeightScale metres along local +Y (Asset/TerrainGeometry.h states the placement, the triangulation and the hole
	//     rule that the drawing, the physics and the queries share). Null or failing to load (TERRAIN_NO_HEIGHTFIELD): nothing is
	//     drawn and a TerrainCollider makes no body. M54: the heightfield's holes (HeightfieldData::Holes) are cut from every one
	//     of them alike, a triangle with a hole sample having no surface.
	//   - The look: Layers (at most MaxTerrainLayers) blended per pixel by the splat maps' channels (SplatMap's red layer 0,
	//     green 1, blue 2, alpha 3; SplatMap2's layers 4 to 7), each weight divided by their sum (all zero, or a null SplatMap:
	//     layer 0 alone; a null SplatMap2: layers 4 to 7 weigh nothing); a layer's maps tile every Tiling metres in the
	//     terrain's local XZ plane, projected from above, and a Triplanar layer from the side on faces steeper than
	//     TriplanarSlope (blended over the next TerrainTriplanarBlendDegrees). A splat map is a data texture: a Texture imported
	//     with Usage Linear and Compression None (RGBA8Unorm), so the shader samples the painted bytes as they are (Usage Color
	//     would decode R, G and B through the sRGB EOTF) and a stroke reads back byte-identical (ADR 0028's phase-3 ledger:
	//     Compression None); every path that makes one sets both (terrain.edit's first paint, and so the editor's paint tool),
	//     and one imported otherwise is TERRAIN_SPLAT_NOT_RAW. It draws in its own passes (TerrainDepthNormal, TerrainForward),
	//     lit like a mesh by M23's light loop and the probes, receiving shadows when ReceiveShadows, and, M54, casting into the
	//     directional cascades, the spot tiles and the point faces when CastShadows (TerrainShadows), its shadow chunks
	//     ShadowLodOffset levels coarser than the view's; a terrain casts nothing beyond its light's ShadowDistance.
	//   - Surfaces (M54, decision 3H): a TerrainCollider's cells take the layer whose weight is largest at the cell's centre
	//     (Asset/TerrainLayers.h); a layer that names a Surface gives its cells its Friction and Restitution in place of the
	//     collider's, for contacts, wheels and the character's ground, and unnamed layers keep the collider's.
	//   - Detail: chunks of the heightfield drawn at a level of detail by their distance to the camera, without cracks between
	//     levels (Renderer/TerrainLod.h); LodBias scales the distances at which a chunk drops detail (above 1 keeps detail
	//     farther).
	//   - Editing: terrain.edit (and the editor's sculpt, paint and hole tools, which call it) rewrites the heightfield's and
	//     the splat maps' source files; there are no run-time edits (a kept limit, Backlog §6), so a terrain is component data
	//     and assets, which the scene's serialization and the asset files cover.
	//   - Version 2 (M54): SplatMap2, CastShadows, ShadowLodOffset, TriplanarSlope and the layers' Triplanar, Surface, Friction
	//     and Restitution. A version 1 terrain migrates with CastShadows false (MigrateTerrainV1, the owner's answer 6), so it
	//     draws, casts and collides as before; a new terrain casts.
	struct TerrainComponent
	{
		TypedAssetHandle<AssetType::Heightfield> Heightfield{};
		glm::vec2 Size{ 64.0f };            // metres along local X and Z, each in [0.01, MaxTerrainSize]
		float HeightScale = 16.0f;          // metres at the largest sample, [0.001, MaxTerrainSize]
		std::vector<TerrainLayer> Layers{}; // at most MaxTerrainLayers; empty draws one white layer
		TypedAssetHandle<AssetType::Texture> SplatMap{};
		TypedAssetHandle<AssetType::Texture> SplatMap2{}; // M54: layers 4 to 7; null: they weigh nothing
		bool ReceiveShadows = true;
		bool CastShadows = true;      // M54; false for a migrated version 1 terrain
		float LodBias = 1.0f;         // [0.25, 4]
		uint32_t ShadowLodOffset = 0; // M54: [0, MaxTerrainShadowLodOffset]
		float TriplanarSlope = 50.0f; // M54: degrees, [0, MaxTerrainTriplanarSlope]
	};

	// M54 (decision 3H): whether a layer of `terrain` names a Surface, so its TerrainCollider's cells carry their layers and
	// the named layers' surfaces apply. Pure.
	[[nodiscard]] inline bool HasNamedTerrainLayer(const TerrainComponent& terrain)
	{
		return std::ranges::any_of(terrain.Layers, [](const TerrainLayer& layer)
		{
			return !layer.Surface.empty();
		});
	}

}
