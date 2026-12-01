// TerrainShadow: the terrains' shadow casters (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3E;
// Renderer/TerrainPass.h's RecordShadowDraws, Renderer/ShadowPass.h's TerrainShadows row; Architecture §8.7): a terrain's
// chunks drawn depth only into a shadow map, a directional cascade, a spot tile or a point light's cube face, or any depth
// target a caller binds (phase 11's rain occlusion). Every draw is instanced: instance i of a draw is the chunk whose first
// sample is ChunkOrigins[Chunk.FirstChunk + i] (t0 of set 0, the view's chunk-origin buffer, TerrainViewResources), and
// each vertex is a heightfield sample of the chunk's mesh (vertex binding 0, RG16_UINT, as Passes/Terrain.slang's) placed
// by Asset/TerrainGeometry.h's rule from the heightfield (set 1, the terrain's own set, Common/TerrainSurface.slang) and the
// terrain's World. The caster constants (b0 of set 0, Shared/ShadowCasterConstants.h, the face's slot) project it, and the
// fragment shader takes Passes/Shadow.slang's bias and per-fragment pancake exactly. A terrain with holes
// (TerrainFlagHoles) drops the fragments of its hole triangles by the full-resolution rule at every level, as the drawing
// does, so a hole's shadow opens with it. The pipeline culls nothing (a terrain is seen from both sides by its lights).
// Set 1 declares every binding of the terrain's set (Renderer/TerrainPass.h's layout), which the pipeline shares with the
// terrain's drawing pipelines; only the constants, the heights and the holes are read.

#include "Shared/ShadowCasterConstants.h"
#include "Shared/TerrainConstants.h"

ConstantBuffer<ShadowCasterConstants> Caster : register(b0, space0);
StructuredBuffer<uint2> ChunkOrigins : register(t0, space0);
[[vk::push_constant]] ConstantBuffer<TerrainDrawConstants> Chunk;

// Set 1: the terrain's (Passes/Terrain.slang's declarations).
ConstantBuffer<TerrainConstants> Terrain : register(b0, space1);
Texture2D<float> Heights : register(t0, space1);
Texture2D<float4> SplatMap : register(t1, space1);
Texture2D<float4> LayerBaseColor0 : register(t2, space1);
Texture2D<float4> LayerBaseColor1 : register(t3, space1);
Texture2D<float4> LayerBaseColor2 : register(t4, space1);
Texture2D<float4> LayerBaseColor3 : register(t5, space1);
Texture2D<float4> LayerNormal0 : register(t6, space1);
Texture2D<float4> LayerNormal1 : register(t7, space1);
Texture2D<float4> LayerNormal2 : register(t8, space1);
Texture2D<float4> LayerNormal3 : register(t9, space1);
Texture2D<float4> SplatMap2 : register(t10, space1);
Texture2D<float4> LayerBaseColor4 : register(t11, space1);
Texture2D<float4> LayerBaseColor5 : register(t12, space1);
Texture2D<float4> LayerBaseColor6 : register(t13, space1);
Texture2D<float4> LayerBaseColor7 : register(t14, space1);
Texture2D<float4> LayerNormal4 : register(t15, space1);
Texture2D<float4> LayerNormal5 : register(t16, space1);
Texture2D<float4> LayerNormal6 : register(t17, space1);
Texture2D<float4> LayerNormal7 : register(t18, space1);
[vk::image_format("r8ui")]
Texture2D<uint> Holes : register(t19, space1);

#include "Common/TerrainSurface.slang"

struct TerrainShadowVertexInput
{
	uint2 Sample : SAMPLE; // the vertex's sample, relative to the chunk's origin
};

struct TerrainShadowVertexOutput
{
	float4 Position : SV_Position;
	// The caster's light-space depth, interpolated linearly in screen space exactly as the rasterizer interpolates
	// SV_Position.z (Shadow.slang's): read only when Caster.Bias.z pancakes.
	noperspective float Depth : TEXCOORD1;
	float2 LocalXZ : TEXCOORD0; // the point's local X and Z, metres, for the hole rule
};

// SV_VulkanInstanceID is gl_InstanceIndex, counted from 0 within the draw.
[shader("vertex")]
TerrainShadowVertexOutput VSMain(TerrainShadowVertexInput input, uint instance : SV_VulkanInstanceID)
{
	const int2 sample = int2(ChunkOrigins[Chunk.FirstChunk + instance] + input.Sample);
	const float3 local = float3(float(sample.x) * Terrain.CellSize.x, LoadHeight(sample), float(sample.y) * Terrain.CellSize.y);
	const float4 clip = mul(Caster.ViewProjection, mul(Terrain.World, float4(local, 1.0)));
	TerrainShadowVertexOutput output;
	output.Position = clip;
	output.Depth = clip.z / clip.w;
	// Shadow.slang's per-fragment pancake: a constant mid-range depth for the rasterizer, the exact depth clamped per fragment.
	if (Caster.Bias.z != 0.0)
		output.Position.z = 0.5 * clip.w;
	output.LocalXZ = local.xz;
	return output;
}

struct TerrainShadowPixel
{
	uint Coverage : SV_Coverage;
	float Depth : SV_Depth;
};

[shader("fragment")]
TerrainShadowPixel PSMain(TerrainShadowVertexOutput input)
{
	TerrainShadowPixel output;
	output.Coverage = IsTerrainHole(input.LocalXZ) ? 0 : 1;
	const float depth = Caster.Bias.z != 0.0 ? input.Depth : input.Position.z;
	const float slope = max(abs(ddx(depth)), abs(ddy(depth)));
	// saturate is the pancake: a caster nearer the light than the map's near plane is stored at depth 1.
	output.Depth = saturate(depth - Caster.Bias.x * (slope + Caster.Bias.y));
	return output;
}
