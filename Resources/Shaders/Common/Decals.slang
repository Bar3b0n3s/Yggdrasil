// The clustered decals of the mesh and terrain surface functions (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision
// 3F; Shared/DecalConstants.h; Renderer/DecalPass.h): the view's decal items of set 0 (b9, t23 to t27, s3) and ApplyDecals,
// which Passes/Scene.slang's and Passes/Terrain.slang's EvaluateSurface call at their end, so the prepass, the forward passes
// and picking see the same decals. Passes/Water.slang includes it for the declarations alone: the water shares the forward
// set and takes no decal. The including file declares View (ViewConstants, b0) before it and imports Common.Brdf.
//   - A view without decals (DecalConstants::Grid.w 0) runs none of this code: each caller tests Grid.w first.
//   - A pixel's cluster is the light grid's (Common/LightClusters.slang's GetLightClusterIndex over Decals' grid); its Grid.w
//     mask words, which the Decals pass's CSClusters wrote, name the kept decals whose bounds meet the cluster, and each set
//     bit is applied in ascending order, the order the decals blend in (SortOrder, entity, serial).
//   - A decal applies where the point lies inside its box (WorldToBox into [-0.5, 0.5]^3). Its image is the box's XZ face,
//     u = x + 0.5 and v = z + 0.5, projected along the box's -Y. Its alpha is the base colour layer's alpha (for a Mask
//     material 1 at or above AlphaCutoff and 0 below it) times Opacity, times the angle fade (the geometric normal against
//     Axis: 1 at or within AngleFadeStart, 0 at or past AngleFadeEnd, linear in the cosine between) and the distance fade
//     (the camera's distance: 1 to FadeDistanceStart, 0 from FadeDistanceEnd, linear between; none when FadeDistanceEnd is 0).
//   - Each Affect bit blends its quantity towards the decal's by that alpha: the base colour; the shading normal (the
//     surface layer's tangent normal, xy times NormalScale and z rebuilt from the unscaled xy, in a frame on the shading
//     normal whose tangent is the box's +X made orthogonal to it and whose bitangent points up the image, the box's -Z);
//     the perceptual roughness and metallic (the surface layer's z and w); the emission (the emission layer times
//     EmissiveFactor).
//   - The layers are read with SampleGrad, the gradients the box coordinates' derivatives from the world position's screen
//     derivatives, taken before the per-pixel loop, so the prepass, forward and picking entries compute the same values.
#pragma once

#include "Shared/DecalConstants.h"
#include "Common/LightClusters.slang"

ConstantBuffer<DecalConstants> Decals : register(b9, space0);
StructuredBuffer<DecalRecord> DecalRecords : register(t23, space0);
StructuredBuffer<uint> DecalClusterMasks : register(t24, space0);
Texture2DArray<float4> DecalBaseColorLayers : register(t25, space0);
Texture2DArray<float4> DecalSurfaceLayers : register(t26, space0);
Texture2DArray<float4> DecalEmissiveLayers : register(t27, space0);
SamplerState DecalSampler : register(s3, space0);

// What a decal changes about a shaded point: the including program's surface members, in and out of ApplyDecals.
struct DecalSurface
{
	float3 BaseColor;
	float3 Normal; // the shading normal, world space, unit
	float PerceptualRoughness;
	float Metallic;
	float3 Emissive;
};

// `vector` scaled to unit length, or zero for a zero vector (never NaN).
float3 NormalizeDecalVector(float3 vector)
{
	return vector * rsqrt(max(dot(vector, vector), 1e-20));
}

// The index of the first of the Grid.w mask words of the cluster of scene pixel `pixel` at view depth `viewDepth`.
uint GetDecalClusterOffset(uint2 pixel, float viewDepth)
{
	LightClusterConstants grid;
	grid.Grid = Decals.Grid;
	grid.Slicing = Decals.Slicing;
	grid.Mode = uint4(0, 0, 0, 0);
	return GetLightClusterIndex(grid, pixel, viewDepth) * Decals.Grid.w;
}

// The view depth of `worldPosition` (positive in front of the camera), as the light loop's.
float GetDecalViewDepth(float3 worldPosition)
{
	return -mul(View.View, float4(worldPosition, 1.0)).z;
}

// Whether a decal's bounds meet the cluster of the point `worldPosition` at scene pixel `pixel`: false in a view without
// decals. The terrain prepass reads its base colour there (decision 4's twelfth answer).
bool DecalsMayCover(float3 worldPosition, uint2 pixel)
{
	if (Decals.Grid.w == 0)
		return false;
	const uint offset = GetDecalClusterOffset(pixel, GetDecalViewDepth(worldPosition));
	uint words = 0;
	for (uint word = 0; word < Decals.Grid.w; ++word)
		words |= DecalClusterMasks[offset + word];
	return words != 0;
}

// The fade of a decal whose cosines of AngleFadeStart and AngleFadeEnd are `start` and `end` (start >= end) at a point whose
// geometric normal meets its Axis at the cosine `facing`.
float GetDecalAngleFade(float facing, float start, float end)
{
	if (start > end)
		return saturate((facing - end) / (start - end));
	return facing >= start ? 1.0 : 0.0;
}

// The fade of a decal with FadeDistanceStart `start` and FadeDistanceEnd `end` at the camera distance `distance`.
float GetDecalDistanceFade(float distance, float start, float end)
{
	if (!(end > 0.0))
		return 1.0;
	if (end > start)
		return saturate((end - distance) / (end - start));
	return distance <= end ? 1.0 : 0.0;
}

// `record`'s decal over `surface` at `worldPosition`, whose screen derivatives are `worldX` and `worldY`, whose geometric
// normal is `geometricNormal` and whose distance from the camera is `distance` (the file comment).
void ApplyDecal(DecalRecord record, float3 worldPosition, float3 worldX, float3 worldY, float3 geometricNormal, float distance, inout DecalSurface surface)
{
	const float3 local = mul(record.WorldToBox, float4(worldPosition, 1.0)).xyz;
	if (any(abs(local) > float3(0.5, 0.5, 0.5)))
		return;
	const float fade = record.Opacity * GetDecalAngleFade(dot(geometricNormal, record.Axis), record.Fades.x, record.Fades.y)
		* GetDecalDistanceFade(distance, record.Fades.z, record.Fades.w);
	if (!(fade > 0.0))
		return;
	const float3x3 toBox = (float3x3)record.WorldToBox;
	const float3 coordinates = float3(local.xz + 0.5, float(record.Layer));
	const float2 gradientX = mul(toBox, worldX).xz;
	const float2 gradientY = mul(toBox, worldY).xz;
	const float4 baseColor = DecalBaseColorLayers.SampleGrad(DecalSampler, coordinates, gradientX, gradientY);
	const float coverage = record.AlphaCutoff > 0.0 ? (baseColor.a >= record.AlphaCutoff ? 1.0 : 0.0) : baseColor.a;
	const float alpha = coverage * fade;
	if (!(alpha > 0.0))
		return;
	if ((record.Affect & DecalAffectBaseColorBit) != 0)
		surface.BaseColor = lerp(surface.BaseColor, baseColor.rgb, alpha);
	if ((record.Affect & (DecalAffectNormalBit | DecalAffectRoughnessBit)) != 0)
	{
		const float4 layer = DecalSurfaceLayers.SampleGrad(DecalSampler, coordinates, gradientX, gradientY);
		if ((record.Affect & DecalAffectNormalBit) != 0)
		{
			const float2 encoded = layer.xy * 2.0 - 1.0;
			const float z = sqrt(saturate(1.0 - dot(encoded, encoded)));
			const float2 xy = encoded * record.NormalScale;
			// The frame on the shading normal: the box's +X (the gradient of its local x) made orthogonal to it, and the
			// bitangent up the image (the box's -Z), whatever the box's handedness.
			const float3 across = NormalizeDecalVector(record.WorldToBox[0].xyz);
			const float3 up = -NormalizeDecalVector(record.WorldToBox[2].xyz);
			float3 tangent = across - surface.Normal * dot(surface.Normal, across);
			if (dot(tangent, tangent) <= 1e-12)
				tangent = up - surface.Normal * dot(surface.Normal, up);
			tangent = NormalizeDecalVector(tangent);
			float3 bitangent = cross(surface.Normal, tangent);
			if (dot(bitangent, up) < 0.0)
				bitangent = -bitangent;
			const float3 normal = NormalizeDecalVector(xy.x * tangent + xy.y * bitangent + z * surface.Normal);
			const float3 blended = NormalizeDecalVector(lerp(surface.Normal, normal, alpha));
			if (dot(blended, blended) > 0.0)
				surface.Normal = blended;
		}
		if ((record.Affect & DecalAffectRoughnessBit) != 0)
		{
			surface.PerceptualRoughness = clamp(lerp(surface.PerceptualRoughness, layer.z, alpha), MinPerceptualRoughness, 1.0);
			surface.Metallic = saturate(lerp(surface.Metallic, layer.w, alpha));
		}
	}
	if ((record.Affect & DecalAffectEmissiveBit) != 0)
	{
		const float3 emission = DecalEmissiveLayers.SampleGrad(DecalSampler, coordinates, gradientX, gradientY).rgb * record.EmissiveFactor;
		surface.Emissive = lerp(surface.Emissive, emission, alpha);
	}
}

// The view's decals over `surface` at `worldPosition` (scene pixel `pixel`, geometric normal `geometricNormal`), each in its
// blend order. The caller tests Decals.Grid.w and its own exclusions (a Blend material, DrawFlagNoDecals,
// TerrainFlagNoDecals) first, in control flow uniform over the primitive, so the derivatives below are defined.
void ApplyDecals(float3 worldPosition, uint2 pixel, float3 geometricNormal, inout DecalSurface surface)
{
	const float3 worldX = ddx(worldPosition);
	const float3 worldY = ddy(worldPosition);
	const float distance = length(View.CameraPosition - worldPosition);
	const uint offset = GetDecalClusterOffset(pixel, GetDecalViewDepth(worldPosition));
	for (uint word = 0; word < Decals.Grid.w; ++word)
	{
		uint mask = DecalClusterMasks[offset + word];
		while (mask != 0)
		{
			const uint bit = firstbitlow(mask);
			mask &= mask - 1;
			const uint index = word * 32 + bit;
			if (index < Decals.Counts.x)
				ApplyDecal(DecalRecords[index], worldPosition, worldX, worldY, geometricNormal, distance, surface);
		}
	}
}
