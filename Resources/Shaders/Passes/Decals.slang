// Decals: the Decals pass of the clustered decals (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3F;
// Renderer/DecalPass.h), first in the DepthNormal stage, so the prepass's surface functions (Common/Decals.slang) read what
// it writes:
//   - CSClusters writes the view's decal cluster masks: one thread per cluster and mask word (x every tile's Grid.w words of
//     one slice, y the slices), each testing the 32 kept decals of its word against its cluster and the only writer of its
//     word, as Passes/LightClusters.slang does for lights. The test is conservative: the cluster is its tile widened by a
//     pixel on every side, times its slice's view depths widened by a thousandth at either end (slice 0 from depth 0, the
//     last slice open beyond the far clip), and a decal's bounding sphere and its view-space box (DecalBounds), each widened
//     by the rounding of the positions' magnitudes, must both meet it over the depths they share.
//   - VSLayer and PSLayer fill one mip of one layer of the decal texture arrays (GpuResourceCache's) from a material, three
//     targets at once: base colour (SRGBA8: the base colour map times its factor, alpha included), surface (RGBA8: the normal
//     map's tangent x and y in [0, 1], 0.5 for a material without one, then the perceptual roughness and metallic times their
//     factors) and emission (SRGBA8: the emissive map, or white without one; the factor goes in the decal's record). A
//     triangle covers the target, its texture coordinates over [0, 1] across it through the material's UV transform, so the
//     maps are sampled at the target's resolution (their implicit derivatives). The material's set 1 is the Scene program's
//     (Passes/Scene.slang).

#include "Shared/DecalConstants.h"
#include "Shared/MaterialConstants.h"
#include "Shared/ViewConstants.h"
#include "Common/LightClusters.slang"

// CSClusters' set 0.
ConstantBuffer<ViewConstants> View : register(b0, space0);
ConstantBuffer<DecalConstants> Decals : register(b1, space0);
StructuredBuffer<DecalBounds> Bounds : register(t0, space0);
RWStructuredBuffer<uint> Masks : register(u0, space0);

// The layer fill's set 0 (its sampler) and set 1 (the material's).
SamplerState MaterialSampler : register(s0, space0);
ConstantBuffer<MaterialConstants> Material : register(b0, space1);
Texture2D<float4> BaseColorMap : register(t0, space1);
Texture2D<float4> MetallicRoughnessMap : register(t1, space1);
Texture2D<float4> NormalMap : register(t2, space1);
Texture2D<float4> OcclusionMap : register(t3, space1);
Texture2D<float4> EmissiveMap : register(t4, space1);

static const float DecalClusterInfinity = 3.402823466e+38;

// The view-space bounds of one cluster: the tile's extent per unit of view depth (perspective) or in view units
// (orthographic), and its depth range (Passes/LightClusters.slang's).
struct DecalClusterBounds
{
	float2 LateralMin;
	float2 LateralMax;
	float NearDepth;
	float FarDepth;
	bool Perspective;
};

float3 UnprojectNdc(float2 ndc, bool perspective)
{
	const float4 position = mul(View.InverseProjection, float4(ndc, perspective ? 1.0 : 0.5, 1.0));
	return position.xyz / position.w;
}

DecalClusterBounds GetClusterBounds(uint tile, uint slice)
{
	const bool perspective = View.ProjectionKind != ProjectionKindOrthographic;
	const uint2 tileXY = uint2(tile % Decals.Grid.x, tile / Decals.Grid.x);
	const float2 pixelMin = float2(tileXY * LightClusterTileSize) - 1.0;
	const float2 pixelMax = min(float2((tileXY + 1) * LightClusterTileSize), View.ViewportSize) + 1.0;
	// NVRHI's flipped viewport puts NDC y = +1 on pixel row 0.
	const float2 ndcMin = pixelMin * View.InverseViewportSize * float2(2.0, -2.0) + float2(-1.0, 1.0);
	const float2 ndcMax = pixelMax * View.InverseViewportSize * float2(2.0, -2.0) + float2(-1.0, 1.0);
	DecalClusterBounds bounds;
	bounds.Perspective = perspective;
	bounds.LateralMin = float2(DecalClusterInfinity, DecalClusterInfinity);
	bounds.LateralMax = -bounds.LateralMin;
	for (uint corner = 0; corner < 4; ++corner)
	{
		const float2 ndc = float2((corner & 1) != 0 ? ndcMax.x : ndcMin.x, (corner & 2) != 0 ? ndcMax.y : ndcMin.y);
		const float3 unprojected = UnprojectNdc(ndc, perspective);
		const float2 lateral = perspective ? unprojected.xy / -unprojected.z : unprojected.xy;
		bounds.LateralMin = min(bounds.LateralMin, lateral);
		bounds.LateralMax = max(bounds.LateralMax, lateral);
	}
	const float scale = Decals.Slicing.z;
	const float bias = Decals.Slicing.w;
	bounds.NearDepth = 0.0;
	bounds.FarDepth = DecalClusterInfinity;
	if (scale > 0.0)
	{
		if (slice > 0)
			bounds.NearDepth = exp2((float(slice) - bias) / scale) * 0.999;
		if (slice + 1 < Decals.Grid.z)
			bounds.FarDepth = exp2((float(slice + 1) - bias) / scale) * 1.001;
	}
	return bounds;
}

// Whether the decal of `bounds` may cover a point of the cluster `cluster` describes: its sphere and its view-space box both
// meet the cluster over the depths they share.
bool DecalReachesCluster(DecalBounds bounds, DecalClusterBounds cluster)
{
	const float margin = 1e-5 * (length(bounds.Sphere.xyz) + bounds.Sphere.w + 1.0);
	const float3 boxMin = bounds.BoxMin.xyz - margin;
	const float3 boxMax = bounds.BoxMax.xyz + margin;
	const float radius = bounds.Sphere.w * 1.001 + margin;
	const float nearDepth = max(cluster.NearDepth, max(-boxMax.z, -bounds.Sphere.z - radius));
	const float farDepth = min(cluster.FarDepth, min(-boxMin.z, -bounds.Sphere.z + radius));
	if (!(nearDepth <= farDepth))
		return false;
	// The cluster's box over those depths: in perspective the tile's extent grows linearly with depth.
	const float2 lateralMin = cluster.Perspective ? min(cluster.LateralMin * nearDepth, cluster.LateralMin * farDepth) : cluster.LateralMin;
	const float2 lateralMax = cluster.Perspective ? max(cluster.LateralMax * nearDepth, cluster.LateralMax * farDepth) : cluster.LateralMax;
	if (any(boxMax.xy < lateralMin) || any(boxMin.xy > lateralMax))
		return false;
	const float3 closest = clamp(bounds.Sphere.xyz, float3(lateralMin, -farDepth), float3(lateralMax, -nearDepth));
	const float3 offset = bounds.Sphere.xyz - closest;
	return dot(offset, offset) <= radius * radius;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void CSClusters(uint3 thread : SV_DispatchThreadID)
{
	const uint tilesPerSlice = Decals.Grid.x * Decals.Grid.y;
	const uint wordsPerSlice = tilesPerSlice * Decals.Grid.w;
	if (thread.x >= wordsPerSlice || thread.y >= Decals.Grid.z)
		return;
	const uint tile = thread.x / Decals.Grid.w;
	const uint word = thread.x % Decals.Grid.w;
	const uint slice = thread.y;
	uint mask = 0;
	// A degenerate grid (Slicing.z 0) puts every depth in slice 0; the other slices hold nothing anyone reads.
	if (Decals.Slicing.z > 0.0 || slice == 0)
	{
		const DecalClusterBounds cluster = GetClusterBounds(tile, slice);
		const uint first = word * 32;
		const uint end = min(Decals.Counts.x, first + 32);
		for (uint index = first; index < end; ++index)
		{
			if (DecalReachesCluster(Bounds[index], cluster))
				mask |= 1u << (index - first);
		}
	}
	Masks[slice * wordsPerSlice + thread.x] = mask;
}

struct LayerVertexOutput
{
	float4 Position : SV_Position;
	float2 TexCoord : TEXCOORD0;
};

// One triangle over the target: vertex 0 at its top left, 1 two widths right, 2 two heights down; texture coordinates
// (0, 0) at the top left and (1, 1) at the bottom right.
[shader("vertex")]
LayerVertexOutput VSLayer(uint vertex : SV_VulkanVertexID)
{
	const float2 texCoord = float2((vertex & 1) != 0 ? 2.0 : 0.0, (vertex & 2) != 0 ? 2.0 : 0.0);
	LayerVertexOutput output;
	output.Position = float4(texCoord.x * 2.0 - 1.0, 1.0 - texCoord.y * 2.0, 0.0, 1.0);
	output.TexCoord = texCoord;
	return output;
}

struct LayerOutput
{
	float4 BaseColor : SV_Target0;
	float4 Surface : SV_Target1;
	float4 Emissive : SV_Target2;
};

[shader("fragment")]
LayerOutput PSLayer(LayerVertexOutput input)
{
	const float2 texCoord = input.TexCoord * Material.UVScale + Material.UVOffset;
	const float4 metallicRoughness = MetallicRoughnessMap.Sample(MaterialSampler, texCoord);
	float2 normal = float2(0.0, 0.0);
	if ((Material.Flags & MaterialFlagNormalMap) != 0)
		normal = NormalMap.Sample(MaterialSampler, texCoord).xy * 2.0 - 1.0;
	LayerOutput output;
	output.BaseColor = BaseColorMap.Sample(MaterialSampler, texCoord) * Material.BaseColor;
	output.Surface = float4(saturate(normal * 0.5 + 0.5), saturate(Material.Roughness * metallicRoughness.g), saturate(Material.Metallic * metallicRoughness.b));
	output.Emissive = (Material.Flags & MaterialFlagEmissiveMap) != 0 ? float4(EmissiveMap.Sample(MaterialSampler, texCoord).rgb, 1.0) : float4(1.0, 1.0, 1.0, 1.0);
	return output;
}
