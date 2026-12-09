// Terrain: the terrain passes of the scene renderer (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decisions 13
// and 22; Renderer/TerrainPass.h; Architecture §8.3 and §8.5). A terrain is drawn as its LOD chunks (Renderer/TerrainLod.h):
// each vertex is a heightfield sample, its chunk-local sample coordinates (vertex binding 0, RG16_UINT) plus the chunk's
// origin (the push constants, Shared/TerrainConstants.h), placed by Asset/TerrainGeometry.h's rule from the heightfield's
// R16_UNORM texture (GpuResourceCache::GetHeightfield) and the terrain's World. Every vertex entry computes its clip
// position with Passes/Scene.slang's NoContraction products, so the prepass and the forward pass compute bit-identical
// positions and the forward pass's GreaterOrEqual test against the prepass depth keeps exactly the visible surface:
//   - PSPrepass (TerrainDepthNormal) writes the prepass's targets: the octahedral view-space shading normal (SceneNormals),
//     the camera's motion since the previous frame in scene pixels (SceneVelocity, Common/Motion.slang's ComputeMotionVector
//     of the vertex's SV_Position and its world position through ViewConstants::PreviousViewProjection, both jittered alike:
//     the terrain has no previous world, so its points move only with the camera, and a still camera gives exactly zero),
//     and SSR's composite inputs (SceneRoughness: the forward pass's prefiltered-radiance multiplier and sampled roughness,
//     and the occlusion 1, SceneTargetFormats.h, packed with Common/Motion.slang's PackUnorm4x8), computed with the forward
//     pass's own expressions; PSPicking adds the terrain's pick id (EntityId) in the picking prepass's attachment order;
//   - PSForward (TerrainForward) shades like Passes/Scene.slang's ShadeForward: GGX, the DFG LUT's multi-scatter
//     compensation, geometric specular anti-aliasing, the view's lights through M23's light loop (Common/LightLoop.slang) with
//     the view's shadows when the terrain receives them, the environment's image-based lighting replaced inside their boxes
//     by the baked probes (Common/Probes.slang), and GTAO; a terrain has no emission and no occlusion map; then, in a fogged
//     view, the fog in front of it (M32, Common/Fog.slang). A material debug view (TerrainConstants::DebugView) outputs its
//     quantity, linear, with alpha 1.
// The surface: up to four layers weighted by the splat map's channels (red layer 0 to alpha layer 3) over their sum, layer 0
// alone without a splat map or where the weights sum to 0; each layer's base colour (times its tint) and tangent-space normal
// map tiled every Tiling metres in local XZ, its roughness and metallic constants. M54 (decision 3F): a terrain with a second
// splat map (TerrainFlagSplatMap2) or a Triplanar layer is drawn by EvaluateEightLayerSurface, up to eight layers (layers 4
// to 7 weighed by the second map's channels) and side projections on steep faces, each layer's maps sampled only where it
// weighs (and in the prepass and picking, the base colour maps only where the layers' blended Metallic is above 0); every
// other terrain keeps the four-layer EvaluateFourLayerSurface, whose arithmetic is the one before M54. The smooth geometric
// normal is the heightfield's central difference at each vertex (one-sided at the edges), so two chunks that share a vertex
// share its normal; the tangent is local +X and the bitangent cross(normal, tangent), flipped with a mirroring World (glTF's
// convention, as Scene.slang's MeshVertex tangents with w = 1). The pipelines cull nothing: a back face (the terrain seen from
// below) is shaded with its normals flipped.
// Separate vertex entries per set of outputs, as Scene.slang has, since the validation layer reports a vertex output a
// fragment shader does not read: VSPrepass (with the clip positions of the velocity) for PSPrepass and PSPicking, VSForward
// for PSForward.
// Permutation TERRAIN_HOLES = 1 (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3D) is the pipelines of a
// terrain whose heightfield has holes: the three fragment entries drop a fragment whose triangle holds a hole sample by the
// full-resolution rule at every level (Common/TerrainSurface.slang's IsTerrainHole of its local XZ), writing a zero
// SV_Coverage as Scene.slang's ALPHA_MASK does. A terrain without holes keeps the TERRAIN_HOLES = 0 pipelines, whose
// arithmetic is the one before M54 (and keeps early depth); set 1's t19 (the holes) is declared in both.
// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): EvaluateSurface ends with the view's clustered decals
// (Common/Decals.slang's ApplyDecals, b9, t23 to t27 and s3 of set 0, which the prepass's own set 0 holds too) unless the
// terrain carries TerrainFlagNoDecals (its entity or an ancestor is tagged NoDecals): they blend its base colour, shading
// normal, roughness, metallic and emission (TerrainSurface::Emissive, 0 without a decal, which PSForward adds). The prepass
// and picking also evaluate the base colour where the pixel's cluster holds a decal (DecalsMayCover), so a decal's metallic
// meets the forward pass's F0. A view without decals (DecalConstants::Grid.w 0) runs none of that code.

#if !defined(TERRAIN_HOLES)
	#define TERRAIN_HOLES 0
#endif

#include "Shared/DrawConstants.h"
#include "Shared/EnvironmentConstants.h"
#include "Shared/FogConstants.h"
#include "Shared/InstanceRecord.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/PlanarReflectionConstants.h"
#include "Shared/ProbeConstants.h"
#include "Shared/ShaderLight.h"
#include "Shared/TerrainConstants.h"
#include "Shared/ViewConstants.h"
#include "Shared/WeatherConstants.h"
#include "Shared/WindConstants.h"
#include "Common/ClipPlane.slang"
#include "Common/Shadows.slang"

import Common.Brdf;
import Common.Environment;
import Common.Lighting;
import Common.Gtao;
import Common.Motion;

// Set 0: the mesh forward passes' per-view set (Passes/Scene.slang, §8.4), which TerrainForward binds as it is; the
// prepass pipelines' own set 0 holds View, DfgLut, LinearClamp, AnisoWrap and the push constants at the same registers.
ConstantBuffer<ViewConstants> View : register(b0, space0);
ConstantBuffer<ShadowConstants> Shadows : register(b1, space0);
ConstantBuffer<EnvironmentConstants> Env : register(b2, space0);
ConstantBuffer<LightClusterConstants> Clusters : register(b3, space0);
StructuredBuffer<ShaderLight> Lights : register(t0, space0);
Texture2DArray<float> ShadowMaps : register(t1, space0);
Texture2D<float> ShadowAtlas : register(t2, space0);
TextureCube<float4> EnvSpecular : register(t3, space0);
Texture2D<float2> DfgLut : register(t5, space0);
Texture2D<float> AmbientOcclusion : register(t6, space0);
Texture2D<float> LinearViewDepth : register(t8, space0);
Texture2D<float2> SceneNormals : register(t9, space0);
StructuredBuffer<InstanceRecord> Instances : register(t10, space0); // the mesh draws' records, which the terrain does not read
StructuredBuffer<uint> LightClusterMasks : register(t11, space0);
TextureCubeArray<float> PointShadowMaps : register(t12, space0);
TextureCubeArray<float> PointShadowMapsHalf : register(t15, space0); // M29: the half tier's point-shadow cubes
ConstantBuffer<ProbeConstants> Probes : register(b4, space0);
StructuredBuffer<float4> IrradianceProbes : register(t13, space0);
TextureCubeArray<float4> ReflectionProbeCubes : register(t14, space0);
Texture2D<float> DissolveNoise : register(t16, space0); // M31: the mesh draws' dissolve noise, which the terrain does not read
// M46: the mesh draws' wind (Shared/WindConstants.h), which the terrain does not read.
ConstantBuffer<WindConstants> Wind : register(b8, space0);
// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 5): the view's fog (Common/Fog.slang), read by PSForward's lit output.
ConstantBuffer<FogConstants> Fog : register(b5, space0);
// M42: the mesh draws' planar reflections, which the terrain does not read (it shares the forward set).
ConstantBuffer<PlanarReflectionConstants> PlanarReflection : register(b7, space0);
Texture2D<float4> PlanarReflections0 : register(t17, space0);
Texture2D<float4> PlanarReflections1 : register(t18, space0);
Texture2D<float4> PlanarReflections2 : register(t19, space0);
Texture2D<float4> PlanarReflections3 : register(t20, space0);
// M43: the mesh draws' static records and their indices, which the terrain does not read (it shares the forward set).
StructuredBuffer<InstanceRecord> StaticInstances : register(t21, space0);
StructuredBuffer<InstanceIndex> InstanceIndices : register(t22, space0);
// M61 (Docs/Decisions/0082-m61-weather.md decision 3F): the view's weather and its precipitation occlusion map, in the
// forward set and the prepass's own set 0 alike.
ConstantBuffer<WeatherConstants> Weather : register(b10, space0);
Texture2D<float> PrecipitationOcclusion : register(t28, space0);
// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): the view's integrated volumetric fog, which Common/Fog.slang
// samples (FOG_VOLUME): the pipeline set's neutral volume in a view without one.
Texture3D<float4> FogVolume : register(t29, space0);
#define FOG_VOLUME 1
SamplerState LinearClamp : register(s0, space0);
SamplerComparisonState ShadowCompare : register(s1, space0);
SamplerState AnisoWrap : register(s2, space0);
[[vk::push_constant]] ConstantBuffer<TerrainDrawConstants> Chunk;

// Set 1: per terrain.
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
// M54 (decision 3F): the second splat map (layers 4 to 7) and layers 4 to 7's maps.
Texture2D<float4> SplatMap2 : register(t10, space1);
Texture2D<float4> LayerBaseColor4 : register(t11, space1);
Texture2D<float4> LayerBaseColor5 : register(t12, space1);
Texture2D<float4> LayerBaseColor6 : register(t13, space1);
Texture2D<float4> LayerBaseColor7 : register(t14, space1);
Texture2D<float4> LayerNormal4 : register(t15, space1);
Texture2D<float4> LayerNormal5 : register(t16, space1);
Texture2D<float4> LayerNormal6 : register(t17, space1);
Texture2D<float4> LayerNormal7 : register(t18, space1);
// M54: 1 for a hole sample (GpuHeightfield::Holes, or the pass's 1 x 1 zero texture without holes), both R8_UINT, which the
// image's declared format matches.
[vk::image_format("r8ui")]
Texture2D<uint> Holes : register(t19, space1);

// The forward pass's light loop and the probes' indirect term over the declarations above, as Scene.slang includes them.
#include "Common/LightLoop.slang"
#include "Common/Probes.slang"
#include "Common/Fog.slang"
#include "Common/TerrainSurface.slang"
// M59: the view's clustered decals of set 0 and ApplyDecals (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F).
#include "Common/Decals.slang"
// M61 (Docs/Decisions/0082-m61-weather.md decision 3E): the wetness of the view's Weather, at EvaluateSurface's end.
#include "Common/Wetness.slang"

struct TerrainVertexInput
{
	uint2 Sample : SAMPLE; // the vertex's sample, relative to the chunk's origin
};

// VSForward's outputs, which PSForward reads (and the surface part of VSPrepass's).
struct TerrainVertexOutput
{
	float4 Position : SV_Position;
	// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the signed distance to ViewConstants::ClipPlane, which
	// clips a mirror view's terrain at its glass; 1 in every other view.
	float ClipDistance : SV_ClipDistance0;
	float3 WorldPosition : WORLDPOSITION;
	float3 WorldNormal : NORMAL;
	float3 WorldTangent : TANGENT;
	float2 LocalXZ : TEXCOORD0; // the point's local X and Z, metres
};

// VSPrepass's outputs, which PSPrepass and PSPicking read: VSForward's and the point's unjittered clip positions in this and
// the previous frame.
struct TerrainPrepassVertexOutput
{
	TerrainVertexOutput Surface;
	float4 CurrentClip : CURRENTCLIP;
	float4 PreviousClip : PREVIOUSCLIP;
};

// What the layers say about the shaded point.
struct TerrainSurface
{
	float3 BaseColor;          // linear
	float Metallic;            // [0, 1]
	float PerceptualRoughness; // clamped to [MinPerceptualRoughness, 1]
	float3 Normal;             // the shading normal (normal-mapped), world space, unit, on the viewer's side
	float3 GeometricNormal;    // the interpolated vertex normal, world space, unit, on the same side
	float3 Emissive;           // M59: the decals' emission (linear radiance), 0 without a decal
};

// The forward pass's specular inputs at a point, shared by PSForward and the prepass's SceneRoughness.
struct TerrainSpecular
{
	float3 View;
	float NDotV;
	float Alpha;     // after geometric specular anti-aliasing
	float Roughness; // sqrt(Alpha): the prefiltered cube's and the DFG LUT's coordinate
	float3 DiffuseColor;
	float3 F0;
	float3 SingleScatter;
	float3 EnergyCompensation;
	float3 Reflection;
};

bool IsMirrored()
{
	return (Terrain.Flags & TerrainFlagMirrored) != 0;
}

// `vector` scaled to unit length, or zero for a zero vector (never NaN).
float3 SafeNormalize(float3 vector)
{
	return vector * rsqrt(max(dot(vector, vector), 1e-20));
}

// mul(matrix, vector) with SPIR-V's NoContraction on the product (Passes/Scene.slang's MultiplyExact): every pipeline that
// places a terrain vertex computes the same IEEE operations.
float4 MultiplyExact(float4x4 matrix, float4 vector)
{
	return spirv_asm {
		%product:$$float4 = OpVectorTimesMatrix $vector $matrix;
		OpDecorate %product NoContraction;
		result:$$float4 = OpCopyObject %product
	};
}

// The normal matrix of `world`'s upper 3x3: its cofactor matrix, negated for a mirroring world (Scene.slang's).
float3x3 MakeNormalMatrix(float4x4 world, bool mirrored)
{
	const float3x3 linear = (float3x3)world;
	const float3x3 cofactor = float3x3(cross(linear[1], linear[2]), cross(linear[2], linear[0]), cross(linear[0], linear[1]));
	return mirrored ? -cofactor : cofactor;
}

// The octahedral encoding of a unit vector into [-1, 1]^2 (Scene.slang's).
float2 EncodeOctahedral(float3 normal)
{
	const float3 projected = normal / max(abs(normal.x) + abs(normal.y) + abs(normal.z), 1e-20);
	if (projected.z >= 0.0)
		return projected.xy;
	const float2 signs = select(projected.xy >= 0.0, float2(1.0, 1.0), float2(-1.0, -1.0));
	return (1.0 - abs(projected.yx)) * signs;
}

// A unit vector perpendicular to the unit `normal`, for a tangent the frame leaves degenerate.
float3 MakePerpendicular(float3 normal)
{
	const float3 axis = abs(normal.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
	return normalize(cross(axis, normal));
}

// The vertex of the draw's chunk: the sample's local position, the heightfield's central-difference normal there and the
// local +X tangent, placed by World.
TerrainVertexOutput TransformVertex(TerrainVertexInput input)
{
	const int2 sample = int2(Chunk.ChunkOrigin + input.Sample);
	const float3 local = float3(float(sample.x) * Terrain.CellSize.x, LoadHeight(sample), float(sample.y) * Terrain.CellSize.y);
	const int last = int(Terrain.Resolution) - 1;
	const int2 left = int2(max(sample.x - 1, 0), sample.y);
	const int2 right = int2(min(sample.x + 1, last), sample.y);
	const int2 back = int2(sample.x, max(sample.y - 1, 0));
	const int2 front = int2(sample.x, min(sample.y + 1, last));
	const float slopeX = (LoadHeight(right) - LoadHeight(left)) / (float(right.x - left.x) * Terrain.CellSize.x);
	const float slopeZ = (LoadHeight(front) - LoadHeight(back)) / (float(front.y - back.y) * Terrain.CellSize.y);
	const float3 localNormal = float3(-slopeX, 1.0, -slopeZ);

	const float4 world = MultiplyExact(Terrain.World, float4(local, 1.0));
	TerrainVertexOutput output;
	output.Position = MultiplyExact(View.ViewProjection, world);
	output.ClipDistance = GetClipDistance(View.ClipPlane, world);
	output.WorldPosition = world.xyz;
	output.WorldNormal = mul(MakeNormalMatrix(Terrain.World, IsMirrored()), localNormal);
	output.WorldTangent = mul((float3x3)Terrain.World, float3(1.0, 0.0, 0.0));
	output.LocalXZ = local.xz;
	return output;
}

[shader("vertex")]
TerrainVertexOutput VSForward(TerrainVertexInput input)
{
	return TransformVertex(input);
}

[shader("vertex")]
TerrainPrepassVertexOutput VSPrepass(TerrainVertexInput input)
{
	TerrainPrepassVertexOutput output;
	output.Surface = TransformVertex(input);
	// TransformVertex's world point (w is 1 for an affine World, exactly, with its NoContraction products).
	const float4 world = float4(output.Surface.WorldPosition, 1.0);
	output.CurrentClip = output.Surface.Position;
	output.PreviousClip = MultiplyExact(View.PreviousViewProjection, world);
	return output;
}

// The tangent-space normal of a layer's normal map texel (z reconstructed from x and y for a two-channel map), or the exact
// (0, 0, 1) for a layer without a normal map of its own (ADR 0067 item 7: FlatNormal's texel decodes 0.3 degrees off).
float3 DecodeLayerNormal(float4 texel, uint layer)
{
	float3 normal = texel.xyz * 2.0 - 1.0;
	if (Terrain.LayerSurfaces[layer].z != 0.0)
		normal.z = sqrt(saturate(1.0 - dot(normal.xy, normal.xy)));
	if (Terrain.LayerSurfaces[layer].w == 0.0)
		normal = float3(0.0, 0.0, 1.0);
	return normal;
}

// The layers' weights at `localXZ`: the splat map's channels over their sum, the layers past LayerCount weighing nothing, or
// layer 0 alone without a splat map or where they sum to 0.
float4 GetLayerWeights(float2 localXZ)
{
	float4 weights = float4(1.0, 0.0, 0.0, 0.0);
	if ((Terrain.Flags & TerrainFlagSplatMap) != 0)
		weights = SplatMap.Sample(LinearClamp, localXZ * Terrain.InverseSize);
	weights *= float4(Terrain.LayerCount > 0 ? 1.0 : 0.0, Terrain.LayerCount > 1 ? 1.0 : 0.0, Terrain.LayerCount > 2 ? 1.0 : 0.0,
		Terrain.LayerCount > 3 ? 1.0 : 0.0);
	const float sum = weights.x + weights.y + weights.z + weights.w;
	return sum > 0.0 ? weights / sum : float4(1.0, 0.0, 0.0, 0.0);
}

// Blends the first four layers and builds the normal-mapped shading frame. Every map is sampled whatever its weight, so the
// pixel quad's derivatives stay defined.
TerrainSurface EvaluateFourLayerSurface(TerrainVertexOutput input, bool isFrontFace)
{
	const float4 weights = GetLayerWeights(input.LocalXZ);
	const float4 base0 = LayerBaseColor0.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[0].a);
	const float4 base1 = LayerBaseColor1.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[1].a);
	const float4 base2 = LayerBaseColor2.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[2].a);
	const float4 base3 = LayerBaseColor3.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[3].a);
	const float3 normal0 = DecodeLayerNormal(LayerNormal0.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[0].a), 0);
	const float3 normal1 = DecodeLayerNormal(LayerNormal1.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[1].a), 1);
	const float3 normal2 = DecodeLayerNormal(LayerNormal2.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[2].a), 2);
	const float3 normal3 = DecodeLayerNormal(LayerNormal3.Sample(AnisoWrap, input.LocalXZ * Terrain.LayerTints[3].a), 3);

	TerrainSurface surface;
	surface.Emissive = float3(0.0);
	surface.BaseColor = weights.x * base0.rgb * Terrain.LayerTints[0].rgb + weights.y * base1.rgb * Terrain.LayerTints[1].rgb
		+ weights.z * base2.rgb * Terrain.LayerTints[2].rgb + weights.w * base3.rgb * Terrain.LayerTints[3].rgb;
	const float4 roughness = float4(Terrain.LayerSurfaces[0].x, Terrain.LayerSurfaces[1].x, Terrain.LayerSurfaces[2].x, Terrain.LayerSurfaces[3].x);
	const float4 metallic = float4(Terrain.LayerSurfaces[0].y, Terrain.LayerSurfaces[1].y, Terrain.LayerSurfaces[2].y, Terrain.LayerSurfaces[3].y);
	surface.PerceptualRoughness = clamp(dot(weights, roughness), MinPerceptualRoughness, 1.0);
	surface.Metallic = saturate(dot(weights, metallic));
	const float3 tangentNormal = weights.x * normal0 + weights.y * normal1 + weights.z * normal2 + weights.w * normal3;

	// The frame: the tangent made orthogonal to the interpolated normal, the bitangent from their cross product.
	const float3 geometricNormal = SafeNormalize(input.WorldNormal);
	float3 tangent = input.WorldTangent - geometricNormal * dot(geometricNormal, input.WorldTangent);
	const float tangentLengthSquared = dot(tangent, tangent);
	tangent = tangentLengthSquared > 1e-12 ? tangent * rsqrt(tangentLengthSquared) : MakePerpendicular(geometricNormal);
	const float3 bitangent = cross(geometricNormal, tangent) * (IsMirrored() ? -1.0 : 1.0);
	const float3 normal = SafeNormalize(tangentNormal.x * tangent + tangentNormal.y * bitangent + tangentNormal.z * geometricNormal);

	// A back face (the terrain seen from below) is shaded with its normals flipped.
	const bool frontFacing = isFrontFace != IsMirrored();
	surface.Normal = frontFacing ? normal : -normal;
	surface.GeometricNormal = frontFacing ? geometricNormal : -geometricNormal;
	return surface;
}

// M54: the eight layers' weights at `localXZ`: the first splat map's channels (layers 0 to 3) and, under
// TerrainFlagSplatMap2, the second's (layers 4 to 7) over their sum, the layers past LayerCount weighing nothing, or layer 0
// alone without the first map or where they sum to 0 (GetLayerWeights over eight layers).
void GetEightLayerWeights(float2 localXZ, out float4 first, out float4 second)
{
	first = float4(1.0, 0.0, 0.0, 0.0);
	second = float4(0.0, 0.0, 0.0, 0.0);
	if ((Terrain.Flags & TerrainFlagSplatMap) != 0)
	{
		const float2 uv = localXZ * Terrain.InverseSize;
		first = SplatMap.Sample(LinearClamp, uv);
		if ((Terrain.Flags & TerrainFlagSplatMap2) != 0)
			second = SplatMap2.Sample(LinearClamp, uv);
	}
	first *= float4(Terrain.LayerCount > 0 ? 1.0 : 0.0, Terrain.LayerCount > 1 ? 1.0 : 0.0, Terrain.LayerCount > 2 ? 1.0 : 0.0,
		Terrain.LayerCount > 3 ? 1.0 : 0.0);
	second *= float4(Terrain.LayerCount > 4 ? 1.0 : 0.0, Terrain.LayerCount > 5 ? 1.0 : 0.0, Terrain.LayerCount > 6 ? 1.0 : 0.0,
		Terrain.LayerCount > 7 ? 1.0 : 0.0);
	const float sum = dot(first, float4(1.0)) + dot(second, float4(1.0));
	if (sum > 0.0)
	{
		first /= sum;
		second /= sum;
	}
	else
	{
		first = float4(1.0, 0.0, 0.0, 0.0);
		second = float4(0.0, 0.0, 0.0, 0.0);
	}
}

// M54: the unit world tangent of the local direction `localTangent`, made orthogonal to the unit `geometricNormal` (any
// perpendicular when they are parallel).
float3 MakeSurfaceTangent(float3 geometricNormal, float3 localTangent)
{
	const float3 worldTangent = mul((float3x3)Terrain.World, localTangent);
	const float3 tangent = worldTangent - geometricNormal * dot(geometricNormal, worldTangent);
	const float lengthSquared = dot(tangent, tangent);
	return lengthSquared > 1e-12 ? tangent * rsqrt(lengthSquared) : MakePerpendicular(geometricNormal);
}

// M54: the tangent-space `tangentNormal` in the world frame of `tangent` and `geometricNormal` (the bitangent their cross
// product, flipped with a mirroring World), unnormalized.
float3 ToWorldNormal(float3 tangentNormal, float3 tangent, float3 geometricNormal)
{
	const float3 bitangent = cross(geometricNormal, tangent) * (IsMirrored() ? -1.0 : 1.0);
	return tangentNormal.x * tangent + tangentNormal.y * bitangent + tangentNormal.z * geometricNormal;
}

// M54: layer `layer`'s weight, from GetEightLayerWeights' `first` (layers 0 to 3) or `second` (layers 4 to 7).
float GetLayerWeight(float4 first, float4 second, uint layer)
{
	return layer < 4 ? first[layer & 3] : second[layer & 3];
}

// M54: what every layer of EvaluateEightLayerSurface shares at the shaded point. Every derivative in it was taken in uniform
// control flow, before any branch on a weight, so a layer is sampled only where it weighs, with SampleGrad.
struct TerrainLayerSampling
{
	float2 LocalXZ;
	float2 PlanarX; // the derivatives of LocalXZ
	float2 PlanarY;
	bool BaseColor; // whether the layers' base colour maps are sampled
	// The Triplanar layers' side weight s (EvaluateEightLayerSurface); 0 where their side projections are not sampled, and
	// then the members below are 0 too.
	float Side;
	float SideWeightX; // the ZY projection's share of the sides, |n.x| / (|n.x| + |n.z|)
	float SideWeightZ; // the XY projection's, |n.z| / (|n.x| + |n.z|)
	float2 UvX;        // the ZY projection's uv and its derivatives, before the layer's inverse Tiling
	float2 UvXGradientX;
	float2 UvXGradientY;
	float2 UvZ; // the XY projection's
	float2 UvZGradientX;
	float2 UvZGradientY;
	float3 TangentX; // the side projections' world tangents
	float3 TangentZ;
	float3 GeometricNormal; // unit, world space
};

// M54: the layers' sums of EvaluateEightLayerSurface.
struct TerrainLayerSums
{
	float3 BaseColor;
	float3 TopNormal;  // tangent space, the top projection's frame
	float3 SideNormal; // world space
};

// M54: the Triplanar layers' side weight at the point, and where it is above 0 the side projections' shares, uv, their
// derivatives and tangents (EvaluateEightLayerSurface), into `sampling`. `worldX` and `worldY` are the world point's
// derivatives, taken in uniform control flow: the local height's are theirs through World's inverse.
void SetSideProjections(TerrainVertexOutput input, float3 worldX, float3 worldY, inout TerrainLayerSampling sampling)
{
	const float3x3 linear = (float3x3)Terrain.World;
	const float3 localNormal = SafeNormalize(mul(transpose(linear), input.WorldNormal));
	const float slopeCosine = Terrain.TriplanarSlope;
	const float slopeSine = sqrt(saturate(1.0 - slopeCosine * slopeCosine));
	const float blend = radians(TerrainShaderTriplanarBlendDegrees);
	const float endCosine = slopeCosine * cos(blend) - slopeSine * sin(blend);
	const float side = saturate((slopeCosine - localNormal.y) / (slopeCosine - endCosine));
	if (!(side > 0.0))
		return;

	// The point's local height: World's linear inverse is the transposed cofactor matrix over the determinant.
	const float3x3 cofactor = MakeNormalMatrix(Terrain.World, false);
	const float3 origin = mul(Terrain.World, float4(0.0, 0.0, 0.0, 1.0)).xyz;
	const float determinant = dot(linear[0], cofactor[0]);
	const float3 heightRow = float3(cofactor[0].y, cofactor[1].y, cofactor[2].y);
	const float localHeight = dot(heightRow, input.WorldPosition - origin) / determinant;
	const float heightX = dot(heightRow, worldX) / determinant;
	const float heightY = dot(heightRow, worldY) / determinant;
	const float horizontal = max(abs(localNormal.x) + abs(localNormal.z), 1e-6);
	const float signX = localNormal.x >= 0.0 ? 1.0 : -1.0;
	const float signZ = localNormal.z >= 0.0 ? 1.0 : -1.0;
	sampling.Side = side;
	sampling.SideWeightX = abs(localNormal.x) / horizontal;
	sampling.SideWeightZ = abs(localNormal.z) / horizontal;
	sampling.UvX = float2(-signX * input.LocalXZ.y, -localHeight);
	sampling.UvXGradientX = float2(-signX * sampling.PlanarX.y, -heightX);
	sampling.UvXGradientY = float2(-signX * sampling.PlanarY.y, -heightY);
	sampling.UvZ = float2(signZ * input.LocalXZ.x, -localHeight);
	sampling.UvZGradientX = float2(signZ * sampling.PlanarX.x, -heightX);
	sampling.UvZGradientY = float2(signZ * sampling.PlanarY.x, -heightY);
	sampling.TangentX = MakeSurfaceTangent(sampling.GeometricNormal, float3(0.0, 0.0, -signX));
	sampling.TangentZ = MakeSurfaceTangent(sampling.GeometricNormal, float3(signZ, 0.0, 0.0));
}

// M54: adds a side projection of layer `layer` (its maps `baseColorMap` and `normalMap`) weighing `projected` at `uv` (the
// layer's Tiling applied) to `sums`, its tangent-space normal taken to world space in the frame of `tangent`.
void AddSideProjection(Texture2D<float4> baseColorMap, Texture2D<float4> normalMap, uint layer, float projected, float2 uv, float2 gradientX,
	float2 gradientY, float3 tangent, TerrainLayerSampling sampling, inout TerrainLayerSums sums)
{
	if (sampling.BaseColor)
		sums.BaseColor += projected * baseColorMap.SampleGrad(AnisoWrap, uv, gradientX, gradientY).rgb * Terrain.LayerTints[layer].rgb;
	const float3 normal = DecodeLayerNormal(normalMap.SampleGrad(AnisoWrap, uv, gradientX, gradientY), layer);
	sums.SideNormal += projected * ToWorldNormal(normal, tangent, sampling.GeometricNormal);
}

// M54 (decision 3F; the Layers8 fix): adds layer `layer` of weight `weight` (its maps `baseColorMap` and `normalMap`) to
// `sums`. Nothing where it weighs 0; its top projection where it weighs and its side weight is below 1; its side projections
// where it is Triplanar, the side weight is above 0 and so is the projection's share. Every map with SampleGrad, from the
// derivatives in `sampling` times the layer's inverse Tiling.
void AddLayer(Texture2D<float4> baseColorMap, Texture2D<float4> normalMap, uint layer, float weight, TerrainLayerSampling sampling,
	inout TerrainLayerSums sums)
{
	if (!(weight > 0.0))
		return;
	const float tiling = Terrain.LayerTints[layer].a;
	const float layerSide = (Terrain.TriplanarLayers & (1u << layer)) != 0 ? sampling.Side : 0.0;
	const float topWeight = weight * (1.0 - layerSide);
	if (topWeight > 0.0)
	{
		const float2 uv = sampling.LocalXZ * tiling;
		const float2 gradientX = sampling.PlanarX * tiling;
		const float2 gradientY = sampling.PlanarY * tiling;
		if (sampling.BaseColor)
			sums.BaseColor += topWeight * baseColorMap.SampleGrad(AnisoWrap, uv, gradientX, gradientY).rgb * Terrain.LayerTints[layer].rgb;
		sums.TopNormal += topWeight * DecodeLayerNormal(normalMap.SampleGrad(AnisoWrap, uv, gradientX, gradientY), layer);
	}
	if (layerSide > 0.0)
	{
		if (sampling.SideWeightX > 0.0)
			AddSideProjection(baseColorMap, normalMap, layer, weight * layerSide * sampling.SideWeightX, sampling.UvX * tiling, sampling.UvXGradientX * tiling,
				sampling.UvXGradientY * tiling, sampling.TangentX, sampling, sums);
		if (sampling.SideWeightZ > 0.0)
			AddSideProjection(baseColorMap, normalMap, layer, weight * layerSide * sampling.SideWeightZ, sampling.UvZ * tiling, sampling.UvZGradientX * tiling,
				sampling.UvZGradientY * tiling, sampling.TangentZ, sampling, sums);
	}
}

// M54 (decision 3F): the surface of a terrain with a second splat map or a Triplanar layer: EvaluateFourLayerSurface over
// eight layers (GetEightLayerWeights), with side projections.
//   - The top projection, local XZ times the layer's inverse Tiling, as the four-layer surface's. Every layer, 0 to 7, is
//     sampled only where it weighs, with SampleGrad (AddLayer; before the Layers8 fix of
//     Docs/Decisions/0074-m54-terrain-for-islands.md, layers 0 to 3 were sampled whatever their weight, as the four-layer
//     surface samples them).
//   - A Triplanar layer (bit i of TriplanarLayers) blends from its top projection to its side projections by the side weight
//     s: 0 while the geometric normal's angle from the terrain's local up is at most TriplanarSlope (cosine c0), rising
//     linearly in the normal's local up component n.y to 1 at TriplanarSlope + TerrainShaderTriplanarBlendDegrees (cosine
//     c1): s = saturate((c0 - n.y) / (c0 - c1)), 1 beyond. The local normal is the interpolated world normal taken back
//     through the transpose of World's linear part (the cofactor normal matrix's inverse up to a positive scale).
//   - The side projections: ZY, uv (-sign(n.x) z, -y), weighed by |n.x|, and XY, uv (sign(n.z) x, -y), weighed by |n.z|,
//     over their sum, each times the layer's inverse Tiling, sampled with SampleGrad only where the layer weighs and s and
//     the projection's weight are above 0. Their tangents are the local directions of u, (0, 0, -sign(n.x)) and (sign(n.z),
//     0, 0), each made orthogonal to the geometric normal, with the bitangent cross(normal, tangent) (flipped with a mirroring
//     World) as the top projection's +X tangent has: every projection reads its maps upright (v down the face) and
//     unmirrored from outside. A side's tangent-space normal is taken to world space in its own frame and blended there.
//     The local normal, s, the local height and the side frames are worked out only for a terrain with a Triplanar layer (a
//     uniform branch), and per pixel only where a Triplanar layer weighs (SetSideProjections).
//   - The gradients: the derivatives of local XZ, and for a terrain with a Triplanar layer of the world point, taken in
//     uniform control flow before any branch on a weight; the local height's are the world point's through World's inverse.
//     Each is times the layer's inverse Tiling.
//   - `withBaseColor` false (the prepass and picking, which read the base colour only through F0 = lerp(0.04, BaseColor,
//     Metallic)): the base colour maps are sampled only where the blended Metallic is above 0, and BaseColor is 0 elsewhere.
TerrainSurface EvaluateEightLayerSurface(TerrainVertexOutput input, bool isFrontFace, bool withBaseColor)
{
	float4 first;
	float4 second;
	GetEightLayerWeights(input.LocalXZ, first, second);
	float roughness = 0.0;
	float metallic = 0.0;
	[ForceUnroll]
	for (uint layer = 0; layer < MaxTerrainShaderLayers; ++layer)
	{
		const float weight = GetLayerWeight(first, second, layer);
		roughness += weight * Terrain.LayerSurfaces[layer].x;
		metallic += weight * Terrain.LayerSurfaces[layer].y;
	}

	const float3 geometricNormal = SafeNormalize(input.WorldNormal);
	TerrainLayerSampling sampling;
	sampling.LocalXZ = input.LocalXZ;
	sampling.PlanarX = ddx(input.LocalXZ);
	sampling.PlanarY = ddy(input.LocalXZ);
	sampling.BaseColor = withBaseColor || metallic > 0.0;
	sampling.Side = 0.0;
	sampling.SideWeightX = 0.0;
	sampling.SideWeightZ = 0.0;
	sampling.UvX = float2(0.0);
	sampling.UvXGradientX = float2(0.0);
	sampling.UvXGradientY = float2(0.0);
	sampling.UvZ = float2(0.0);
	sampling.UvZGradientX = float2(0.0);
	sampling.UvZGradientY = float2(0.0);
	sampling.TangentX = float3(0.0);
	sampling.TangentZ = float3(0.0);
	sampling.GeometricNormal = geometricNormal;
	if (Terrain.TriplanarLayers != 0)
	{
		const float3 worldX = ddx(input.WorldPosition);
		const float3 worldY = ddy(input.WorldPosition);
		float triplanarWeight = 0.0;
		[ForceUnroll]
		for (uint layer = 0; layer < MaxTerrainShaderLayers; ++layer)
			triplanarWeight += (Terrain.TriplanarLayers & (1u << layer)) != 0 ? GetLayerWeight(first, second, layer) : 0.0;
		if (triplanarWeight > 0.0)
			SetSideProjections(input, worldX, worldY, sampling);
	}

	TerrainLayerSums sums;
	sums.BaseColor = float3(0.0);
	sums.TopNormal = float3(0.0);
	sums.SideNormal = float3(0.0);
	AddLayer(LayerBaseColor0, LayerNormal0, 0, first.x, sampling, sums);
	AddLayer(LayerBaseColor1, LayerNormal1, 1, first.y, sampling, sums);
	AddLayer(LayerBaseColor2, LayerNormal2, 2, first.z, sampling, sums);
	AddLayer(LayerBaseColor3, LayerNormal3, 3, first.w, sampling, sums);
	AddLayer(LayerBaseColor4, LayerNormal4, 4, second.x, sampling, sums);
	AddLayer(LayerBaseColor5, LayerNormal5, 5, second.y, sampling, sums);
	AddLayer(LayerBaseColor6, LayerNormal6, 6, second.z, sampling, sums);
	AddLayer(LayerBaseColor7, LayerNormal7, 7, second.w, sampling, sums);

	TerrainSurface surface;
	surface.Emissive = float3(0.0);
	surface.BaseColor = sums.BaseColor;
	surface.PerceptualRoughness = clamp(roughness, MinPerceptualRoughness, 1.0);
	surface.Metallic = saturate(metallic);
	const float3 topTangent = MakeSurfaceTangent(geometricNormal, float3(1.0, 0.0, 0.0));
	const float3 normal = SafeNormalize(ToWorldNormal(sums.TopNormal, topTangent, geometricNormal) + sums.SideNormal);
	// A back face (the terrain seen from below) is shaded with its normals flipped.
	const bool frontFacing = isFrontFace != IsMirrored();
	surface.Normal = frontFacing ? normal : -normal;
	surface.GeometricNormal = frontFacing ? geometricNormal : -geometricNormal;
	return surface;
}

// The layers blended and the normal-mapped shading frame: the four-layer surface, or M54's eight-layer one for a terrain with
// a second splat map or a Triplanar layer (a uniform branch). `withBaseColor` false (the prepass and picking) lets the
// eight-layer surface leave the base colour out where nothing reads it (EvaluateEightLayerSurface); the four-layer surface
// keeps the arithmetic before M54. M59: then the view's decals (the file comment), the base colour read wherever the pixel's
// cluster holds a decal.
TerrainSurface EvaluateSurface(TerrainVertexOutput input, bool isFrontFace, bool withBaseColor)
{
	const bool decals = Decals.Grid.w != 0 && (Terrain.Flags & TerrainFlagNoDecals) == 0;
	TerrainSurface surface;
	if ((Terrain.Flags & TerrainFlagSplatMap2) != 0 || Terrain.TriplanarLayers != 0)
		surface = EvaluateEightLayerSurface(input, isFrontFace, withBaseColor || (decals && DecalsMayCover(input.WorldPosition, uint2(input.Position.xy))));
	else
		surface = EvaluateFourLayerSurface(input, isFrontFace);
	if (decals)
	{
		DecalSurface decal;
		decal.BaseColor = surface.BaseColor;
		decal.Normal = surface.Normal;
		decal.PerceptualRoughness = surface.PerceptualRoughness;
		decal.Metallic = surface.Metallic;
		decal.Emissive = surface.Emissive;
		ApplyDecals(input.WorldPosition, uint2(input.Position.xy), surface.GeometricNormal, decal);
		surface.BaseColor = decal.BaseColor;
		surface.Normal = decal.Normal;
		surface.PerceptualRoughness = decal.PerceptualRoughness;
		surface.Metallic = decal.Metallic;
		surface.Emissive = decal.Emissive;
	}
	// M61 (Docs/Decisions/0082-m61-weather.md decision 3E): the terrain wets under the view's Weather as a mesh does (a uniform
	// branch: without one, or at Wetness 0, the surface is the one above).
	ApplyWetness(surface.BaseColor, surface.PerceptualRoughness, surface.Metallic, surface.GeometricNormal, input.WorldPosition);
	return surface;
}

// ShadeForward's specular inputs (Passes/Scene.slang) for `surface` at `worldPosition`.
TerrainSpecular EvaluateSpecular(TerrainSurface surface, float3 worldPosition)
{
	TerrainSpecular specular;
	// Towards the viewer: per pixel for perspective cameras, the camera's backward axis for orthographic ones (§8.3).
	specular.View = View.ProjectionKind == ProjectionKindOrthographic ? SafeNormalize(View.View[2].xyz) : SafeNormalize(View.CameraPosition - worldPosition);
	specular.NDotV = max(dot(surface.Normal, specular.View), 1e-4);
	specular.Alpha = ApplySpecularAntiAliasing(surface.GeometricNormal, surface.PerceptualRoughness * surface.PerceptualRoughness);
	specular.Roughness = sqrt(specular.Alpha);
	specular.DiffuseColor = surface.BaseColor * (1.0 - surface.Metallic);
	specular.F0 = lerp(float3(0.04), surface.BaseColor, surface.Metallic);
	const float2 dfg = DfgLut.SampleLevel(LinearClamp, float2(specular.NDotV, specular.Roughness), 0.0);
	specular.SingleScatter = lerp(dfg.xxx, dfg.yyy, specular.F0);
	specular.EnergyCompensation = float3(1.0) + specular.F0 * (1.0 / max(dfg.y, 1e-4) - 1.0);
	specular.Reflection = reflect(-specular.View, surface.Normal);
	return specular;
}

// SceneRoughness (SceneTargetFormats.h): word 0 the prefiltered radiance's multiplier before its specular occlusion (rgb) and
// the sampled roughness (a), word 1 the occlusion (1: a terrain has no occlusion map).
uint2 EncodeSpecularInputs(TerrainSurface surface, TerrainSpecular specular)
{
	const float3 multiplier = specular.SingleScatter * specular.EnergyCompensation * HorizonOcclusion(specular.Reflection, surface.GeometricNormal);
	return uint2(PackUnorm4x8(float4(multiplier, specular.Roughness)), PackUnorm4x8(float4(1.0, 0.0, 0.0, 0.0)));
}

struct TerrainPrepassOutput
{
	float2 Normal : SV_Target0;
	float2 Velocity : SV_Target1;
	uint2 Roughness : SV_Target2;
#if TERRAIN_HOLES
	uint Coverage : SV_Coverage;
#endif
};

struct TerrainPickingOutput
{
	float2 Normal : SV_Target0;
	uint EntityId : SV_Target1;
	float2 Velocity : SV_Target2;
	uint2 Roughness : SV_Target3;
#if TERRAIN_HOLES
	uint Coverage : SV_Coverage;
#endif
};

// M54: the coverage of a fragment of the TERRAIN_HOLES pipelines: none on a hole triangle, all of it otherwise.
uint GetHoleCoverage(float2 localXZ)
{
	return IsTerrainHole(localXZ) ? 0u : 0xFFFFFFFFu;
}

[shader("fragment")]
TerrainPrepassOutput PSPrepass(TerrainPrepassVertexOutput input, bool isFrontFace : SV_IsFrontFace)
{
	const TerrainSurface surface = EvaluateSurface(input.Surface, isFrontFace, false);
	const TerrainSpecular specular = EvaluateSpecular(surface, input.Surface.WorldPosition);
	TerrainPrepassOutput output;
	output.Normal = EncodeOctahedral(SafeNormalize(mul((float3x3)View.View, surface.Normal)));
	output.Velocity = ComputeMotionVector(input.CurrentClip, input.PreviousClip, View.ViewportSize);
	output.Roughness = EncodeSpecularInputs(surface, specular);
#if TERRAIN_HOLES
	output.Coverage = GetHoleCoverage(input.Surface.LocalXZ);
#endif
	return output;
}

[shader("fragment")]
TerrainPickingOutput PSPicking(TerrainPrepassVertexOutput input, bool isFrontFace : SV_IsFrontFace)
{
	const TerrainSurface surface = EvaluateSurface(input.Surface, isFrontFace, false);
	const TerrainSpecular specular = EvaluateSpecular(surface, input.Surface.WorldPosition);
	TerrainPickingOutput output;
	output.Normal = EncodeOctahedral(SafeNormalize(mul((float3x3)View.View, surface.Normal)));
	output.EntityId = Terrain.PickId;
	output.Velocity = ComputeMotionVector(input.CurrentClip, input.PreviousClip, View.ViewportSize);
	output.Roughness = EncodeSpecularInputs(surface, specular);
#if TERRAIN_HOLES
	output.Coverage = GetHoleCoverage(input.Surface.LocalXZ);
#endif
	return output;
}

// The quantity a material debug view outputs (RenderDebugView), linear: a terrain's emission is its decals' (M59).
float3 GetDebugViewValue(TerrainSurface surface)
{
	switch (Terrain.DebugView)
	{
		case SceneDebugViewAlbedo:    return surface.BaseColor;
		case SceneDebugViewNormals:   return surface.Normal * 0.5 + 0.5;
		case SceneDebugViewRoughness: return float3(surface.PerceptualRoughness);
		case SceneDebugViewMetallic:  return float3(surface.Metallic);
		case SceneDebugViewEmissive:  return saturate(surface.Emissive);
		default:                      return float3(0.0);
	}
}

// The forward pass's colour of a point (PSForward's).
float4 ShadeTerrainForward(TerrainVertexOutput input, bool isFrontFace)
{
	const TerrainSurface surface = EvaluateSurface(input, isFrontFace, true);
	const TerrainSpecular specular = EvaluateSpecular(surface, input.WorldPosition);
	if (Terrain.DebugView != SceneDebugViewLit)
		return float4(GetDebugViewValue(surface), 1.0);

	// Receiver depth follows the triangle plane (Scene.slang's shadow normal), oriented to the geometric normal's side.
	float3 shadowNormal = cross(ddx(input.WorldPosition), ddy(input.WorldPosition));
	const float shadowNormalLength = dot(shadowNormal, shadowNormal);
	shadowNormal = shadowNormalLength > 1e-20 ? shadowNormal * rsqrt(shadowNormalLength) : surface.GeometricNormal;
	shadowNormal *= dot(shadowNormal, surface.GeometricNormal) < 0.0 ? -1.0 : 1.0;

	const float viewDepth = -mul(View.View, float4(input.WorldPosition, 1.0)).z;
	float3 radiance = ShadeDirectLights(input.WorldPosition, uint2(input.Position.xy), viewDepth, GetCascadeDepth(input.WorldPosition, viewDepth),
		(Terrain.Flags & TerrainFlagReceiveShadows) != 0, shadowNormal, surface.Normal, specular.View, specular.NDotV, specular.DiffuseColor, specular.F0, specular.EnergyCompensation, specular.Alpha,
		specular.Reflection);

	// Image-based lighting (§8.6), or the constant ambient as a uniform environment, then the probes inside their boxes.
	float3 irradiance = Env.AmbientColor;
	float3 prefiltered = Env.AmbientColor;
	if (Env.HasEnvironment != 0)
	{
		irradiance = EvaluateIrradianceSH9(Env.IrradianceSH9, RotateEnvironmentDirection(surface.Normal, Env.RotationSin, Env.RotationCos));
		const float3 lookup = RotateEnvironmentDirection(specular.Reflection, Env.RotationSin, Env.RotationCos);
		prefiltered = EnvSpecular.SampleLevel(LinearClamp, lookup, specular.Roughness * Env.SpecularMaxLod).rgb * Env.Intensity;
	}
	irradiance = ShadeProbeIrradiance(input.WorldPosition, surface.Normal, irradiance);
	prefiltered = ShadeProbeSpecular(input.WorldPosition, specular.Reflection, specular.Roughness, prefiltered);
	const float3 multiScatter = specular.SingleScatter * specular.EnergyCompensation;
	const float occlusion = SampleGtao(AmbientOcclusion, LinearViewDepth, SceneNormals, uint2(input.Position.xy));
	radiance += irradiance * specular.DiffuseColor * saturate(float3(1.0) - multiScatter) * MultiBounceAmbientOcclusion(occlusion, specular.DiffuseColor);
	radiance += prefiltered * multiScatter * (SpecularOcclusion(specular.NDotV, occlusion, specular.Alpha) * HorizonOcclusion(specular.Reflection, surface.GeometricNormal));
	// M59: the decals' emission, in a view with decals.
	if (Decals.Grid.w != 0)
		radiance += surface.Emissive;
	if (Fog.Enabled != 0)
		radiance = ApplyFog(radiance, EvaluateViewFog(input.WorldPosition, View.ReflectionView != 0, View.ClipPlane));
	return float4(radiance, 1.0);
}

#if TERRAIN_HOLES
// M54: PSForward's colour, and no coverage on a hole triangle.
struct TerrainForwardOutput
{
	float4 Color : SV_Target0;
	uint Coverage : SV_Coverage;
};

[shader("fragment")]
TerrainForwardOutput PSForward(TerrainVertexOutput input, bool isFrontFace : SV_IsFrontFace)
{
	TerrainForwardOutput output;
	output.Color = ShadeTerrainForward(input, isFrontFace);
	output.Coverage = GetHoleCoverage(input.LocalXZ);
	return output;
}
#else
[shader("fragment")]
float4 PSForward(TerrainVertexOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target0
{
	return ShadeTerrainForward(input, isFrontFace);
}
#endif
