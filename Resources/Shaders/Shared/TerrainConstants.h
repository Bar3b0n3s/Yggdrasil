#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// The terrain passes' shared structs (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 22, stream T-C;
	// Renderer/TerrainPass.h, Passes/Terrain.slang): one TerrainConstants per drawn terrain and view (b0 of the terrain's set
	// 1), and one TerrainDrawConstants per chunk draw (the push constants, at the mesh pipelines' DrawConstants slot and size,
	// so the forward pipeline binds the mesh forward passes' set 0 as it is).
	//
	// TerrainConstants: World places the terrain's local space (Asset/TerrainGeometry.h: sample (x, z) at (x CellSize.x,
	// texel HeightScale, z CellSize.y)); the prepass writes the camera's motion alone to SceneVelocity from ViewConstants'
	// view-projections (a terrain has no previous world, RenderSnapshot.h's TerrainItem). Layer i (below LayerCount; the
	// others weigh nothing): LayerTints[i] its linear tint (rgb) and the inverse of its Tiling (a: local metres to its maps'
	// coordinates), LayerSurfaces[i] its perceptual Roughness (x) and Metallic (y), z 1 when its normal map holds x and y
	// only (a BC5 map: z is reconstructed, as MaterialFlagNormalMapTwoChannel does for meshes), and w 1 when it has a normal
	// map of its own (ADR 0067 item 7: without one, the layer's normal is the exact (0, 0, 1), not FlatNormal's texel, as
	// MaterialFlagNormalMap does for meshes). InverseSize maps local XZ to the splat map's coordinates (1 / Size).
	// Flags: TerrainFlag*. PickId: the picking prepass's EntityId. DebugView: RenderDebugView's value, Lit or a material
	// view (the forward pass outputs that view's quantity, as the Scene program's specialization does). M54
	// (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3D): TerrainFlagHoles, the heightfield has holes (set 1's t19,
	// Common/TerrainSurface.slang's rule): the pipelines of the TERRAIN_HOLES permutation, and TerrainShadow, drop a fragment
	// whose triangle holds a hole sample.
	// M54 (decision 3F): eight layers, layers 4 to 7 weighed by the second splat map (set 1's t10) under TerrainFlagSplatMap2,
	// which is set only with TerrainFlagSplatMap (without the first map layer 0 is drawn alone, as the physics' cell layers
	// name it, Asset/TerrainLayers.h); their maps are t11 to t14 (base colour) and t15 to t18 (normal). TriplanarLayers: bit i
	// for a Triplanar layer i, drawn from the side on steep faces; TriplanarSlope: the cosine of the terrain's TriplanarSlope,
	// from which such a layer blends to its side projections over the next TerrainShaderTriplanarBlendDegrees
	// (Passes/Terrain.slang's EvaluateEightLayerSurface).
#if defined(ENGINE_SHADER)
	static const uint MaxTerrainShaderLayers = 8;
	static const uint TerrainFlagReceiveShadows = 1;
	static const uint TerrainFlagSplatMap = 2;
	static const uint TerrainFlagMirrored = 4;
	static const uint TerrainFlagSplatMap2 = 8;
	static const uint TerrainFlagHoles = 16;
	static const uint TerrainFlagNoDecals = 32;
	static const float TerrainShaderTriplanarBlendDegrees = 10.0;
#else
inline constexpr uint32_t MaxTerrainShaderLayers = 8;
inline constexpr uint32_t TerrainFlagReceiveShadows = 1; // the forward pass samples the view's shadow maps
inline constexpr uint32_t TerrainFlagSplatMap = 2;       // the splat map weighs the layers; without it layer 0 alone
inline constexpr uint32_t TerrainFlagMirrored = 4;       // World's determinant is negative: normals and the bitangent flip
inline constexpr uint32_t TerrainFlagSplatMap2 = 8;      // M54: the second splat map weighs layers 4 to 7 (t10 of set 1)
inline constexpr uint32_t TerrainFlagHoles = 16;         // M54: the heightfield has holes (t19 of set 1)
inline constexpr uint32_t TerrainFlagNoDecals = 32;      // M59: the terrain's entity or an ancestor is tagged NoDecals
// M54: the band past TriplanarSlope over which a Triplanar layer blends to its side projections (TerrainComponent.h's
// TerrainTriplanarBlendDegrees).
inline constexpr float TerrainShaderTriplanarBlendDegrees = 10.0f;
#endif

	struct TerrainConstants
	{
		Float4x4 World;
		Float4 LayerTints[8];
		Float4 LayerSurfaces[8];
		Float2 CellSize; // metres per cell along local X and Z: Size / (Resolution - 1)
		float HeightScale = 16.0f;
		uint32_t Resolution = 0;
		Float2 InverseSize;
		uint32_t LayerCount = 1;
		uint32_t Flags = 0;
		uint32_t PickId = 0;
		uint32_t DebugView = 0;
		uint32_t TriplanarLayers = 0; // M54: bit i, layer i is Triplanar
		float TriplanarSlope = 0.0f;  // M54: the cosine of the slope past which a Triplanar layer blends to its sides
	};

	// The per-chunk push constants: the sample its local vertices (Renderer/TerrainLod.h's samples less the chunk's first)
	// start from. M54 (decision 3E): an instanced shadow draw takes its chunks' origins from its view's chunk-origin buffer,
	// instance i's at FirstChunk + i (Passes/TerrainShadow.slang), and ChunkOrigin is unread.
	struct TerrainDrawConstants
	{
		UInt2 ChunkOrigin;
		uint32_t FirstChunk = 0;
		uint32_t Padding1 = 0;
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(TerrainConstants) == 368, "TerrainConstants must match its 368-byte constant-buffer layout");
	static_assert(offsetof(TerrainConstants, LayerTints) == 64 && offsetof(TerrainConstants, LayerSurfaces) == 192
			&& offsetof(TerrainConstants, CellSize) == 320 && offsetof(TerrainConstants, InverseSize) == 336
			&& offsetof(TerrainConstants, PickId) == 352 && offsetof(TerrainConstants, TriplanarSlope) == 364,
		"TerrainConstants members must sit where the constant-buffer layout puts them");
	static_assert(sizeof(TerrainDrawConstants) == 16, "TerrainDrawConstants must match the 16-byte push-constant range of DrawConstants");

}
#endif
