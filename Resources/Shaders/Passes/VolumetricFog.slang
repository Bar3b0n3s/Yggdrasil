// The VolumetricFog program (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3C; Architecture §8.3 "Volumetric
// fog"; Renderer/VolumetricFogPass.h): one compute pipeline that lights and integrates a Lit main view's froxel volume at the
// Ambient stage's end, after the light clusters, the shadow maps and the sky's lighting (the fog's horizon) are ready.
//   - One thread a froxel column (Volume.Grid.x by Volume.Grid.y), its centre ray through the screen uv ((x, y) + 0.5) /
//     Grid.xy, marching its Grid.z slices front to back. Slice k spans the view depths D (k / N)^2 to D ((k + 1) / N)^2
//     (Shared/VolumetricFogConstants.h), cut at the Fog's StartDistance. M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md
//     decision 3C): a group of VolumetricFogGroupSize squared threads marches a tile of VolumetricFogTileSize squared columns,
//     which it writes, and a one-column apron round it (an apron's column, or one past the grid's edge, takes the grid's
//     nearest), whose lights only complete the tile's 3 x 3 neighbourhoods; every thread takes every slice's one barrier.
//   - At each slice, one point at a fixed jittered fraction of it (an interleaved-gradient hash of the froxel's column and
//     slice): the Fog's extinction there, per metre of view depth, its Density plus its height fog at the point's height
//     (Common/Fog.slang's medium); the in-scatter per metre, the extinction times the Fog's colour along the ray without its
//     sun glow (so the volume equals M32's fog where no light shines) plus Scattering times the extinction times the lights
//     of the point's cluster: each light's illuminance, pi times its Radiance times its attenuation (Architecture §8.5: a
//     light of radiance C I delivers pi C I to a surface facing it, Common/Lighting.slang), times its hard visibility
//     (Common/Shadows.slang's GetLightVisibilityHard with the point moved toward the light by half its slice) and
//     Henyey-Greenstein's phase of Anisotropy normalized over the sphere (1 / 4 pi at g 0), SunIntensity times the
//     directional lights' and LightIntensity times the others'. M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md
//     decision 3B): a spot or point light is sampled only within the part of the slice its outer cone and range sphere cover,
//     at that part's same fraction, and weighted by the part's share of the slice (ClipVolumetricFogLight), so a beam a few
//     metres wide crossing a thicker slice lights each froxel by its share rather than all or nothing; a light whose part is
//     empty takes no shadow tap.
//   - M66 (decision 3C): the temporal accumulation of the lights' in-scatter L (the lights' term above, before the extinction
//     and Scattering; never the extinction, the ambient term or the integrated value, which stay the fixed point's and the
//     centre ray's). The lights are sampled on the column's ray moved by the render's jitter (Volume.Temporal.xy, in columns,
//     one offset for every column) at the fraction frac(Volume.Temporal.z + the froxel's hash) of the slice, so frame 0 is
//     M64's sample. Where the history is read (Volume.Temporal.w below 1), the froxel's unjittered centre is reprojected
//     through Volume.PreviousViewProjection into the previous history (two R32_UINT volumes, RGB9E5, Shared/Rgb9e5.h: t3 the
//     previous, u1 this render's), fetched by a trilinear of eight loads, rejected (the render's sample alone) behind the
//     previous camera, outside the previous volume or where a value is not finite, clamped (Volume.Previous.w: a live frame
//     in which the view, a light or the VolumetricFog changed, decision 4.8's keyed clamp) to the min/max box of the 3 x 3
//     columns' current L at that slice (shared through groupshared memory), and blended:
//     L = H + w (L_cur - H). L is written packed to u1, then integrated.
//   - The slice's transmittance e^(-sigma dz) and its in-scatter integrated over it analytically (Hillaire's energy-conserving
//     step): the running in-scatter (rgb, clamped to binary16's largest finite value) and transmittance (a) at the slice's
//     far boundary go to texel (x, y, k) of the integrated volume (RGBA16_SFLOAT), which Common/Fog.slang samples
//     (FOG_VOLUME).

#include "Shared/FogConstants.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/ShaderLight.h"
#include "Shared/ShadowConstants.h"
#include "Shared/Rgb9e5.h"
#include "Shared/ViewConstants.h"
#include "Shared/VolumetricFogConstants.h"
#include "Common/LightClusters.slang"
#include "Common/Shadows.slang"

import Common.Lighting;

ConstantBuffer<ViewConstants> View : register(b0, space0);
ConstantBuffer<ShadowConstants> Shadows : register(b1, space0);
ConstantBuffer<LightClusterConstants> Clusters : register(b3, space0);
ConstantBuffer<FogConstants> Fog : register(b5, space0);
ConstantBuffer<VolumetricFogConstants> Volume : register(b11, space0);
StructuredBuffer<ShaderLight> Lights : register(t0, space0);
Texture2DArray<float> ShadowMaps : register(t1, space0);
Texture2D<float> ShadowAtlas : register(t2, space0);
Texture3D<uint> HistoryIn : register(t3, space0); // M66: the previous render's history, loaded, never sampled
StructuredBuffer<uint> LightClusterMasks : register(t11, space0);
TextureCubeArray<float> PointShadowMaps : register(t12, space0);
TextureCubeArray<float> PointShadowMapsHalf : register(t15, space0);
SamplerComparisonState ShadowCompare : register(s1, space0);
[vk::image_format("rgba16f")]
RWTexture3D<float4> IntegratedVolume : register(u0, space0);
[vk::image_format("r32ui")]
RWTexture3D<uint> HistoryOut : register(u1, space0); // M66: this render's history

#include "Common/Fog.slang"

static const float VolumetricFogPi = 3.14159265358979;
// binary16's largest finite value: the stored in-scatter is clamped to it, so a bright light at the top of the multipliers'
// ranges never stores infinity (the W64.3 review's follow-up; Passes/Sky.slang's SkyMaxHalf).
static const float VolumetricFogMaxHalf = 65504.0;

// The fixed jitter of froxel (column, slice) in [0, 1): Jimenez's interleaved gradient noise of the column offset by the
// slice, as the shadows' rotation hashes a pixel (Common/Shadows.slang's ShadowRotation); the same for every render: the
// extinction's point, and (M66) the rotation of the lights' temporal jitter in depth.
float GetVolumetricFogJitter(uint2 column, uint slice)
{
	const float2 position = float2(column) + 5.588238 * float(slice);
	return frac(52.9829189 * frac(dot(position, float2(0.06711056, 0.00583715))));
}

// Henyey-Greenstein's phase of anisotropy `g` at the cosine `cosTheta` between the light's travel and the direction to the
// eye, normalized over the sphere (1 / 4 pi at g 0).
float GetVolumetricFogPhase(float cosTheta, float g)
{
	const float g2 = g * g;
	const float denominator = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4);
	return (1.0 - g2) / (4.0 * VolumetricFogPi * denominator * sqrt(denominator));
}

// The bits of the light list's entries in mask word `word` of a list of `count` lights (Common/LightLoop.slang's
// GetLightListWord): the lights a point visits without clustering.
uint GetVolumetricFogListWord(uint word, uint count)
{
	const uint first = word * 32;
	if (count >= first + 32)
		return 0xFFFFFFFFu;
	return count > first ? (1u << (count - first)) - 1u : 0u;
}

// The roots r1 <= r2 of a t^2 + 2 b t + c = 0 (a not 0), in the form whose roots lose nothing to the cancellation of
// -b +- sqrt(b^2 - a c) (q = -(b + sign(b) sqrt(b^2 - a c)), the roots q / a and c / q); false when it has none.
bool SolveVolumetricFogQuadratic(float a, float b, float c, out float r1, out float r2)
{
	r1 = 0.0;
	r2 = 0.0;
	const float discriminant = b * b - a * c;
	if (!(discriminant >= 0.0))
		return false;
	const float q = -(b + (b >= 0.0 ? 1.0 : -1.0) * sqrt(discriminant));
	if (q == 0.0)
		return true; // b and c are 0: the double root 0
	const float first = q / a;
	const float second = c / q;
	r1 = min(first, second);
	r2 = max(first, second);
	return true;
}

// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3B): clips the view depths [first, last] of the ray
// eye + step t to the part inside `light`'s range sphere, |X - A|^2 <= Range^2, and for a spot its outer cone,
// dot(X - A, a) >= cosOuter |X - A| (the forward nappe of alpha t^2 + 2 beta t + gamma >= 0 with O the ray's origin less A):
// one interval, since the outer cone's half-angle is under 90 degrees (the light list clamps it to 89.9), so the nappe is
// convex. False when that part is empty. The ray is re-centred first at the slice's point nearest the lamp (the W66.1
// review's finding 1): formed from the eye, the coefficients are differences of terms of the order |eye - A|^2 that cancel
// near the apex to the order of the squared distance from it, in binary32 a part wrong by tens of percent to several times
// within a few columns of a lamp, at any distance; formed from the nearest point, they hold their digits.
bool ClipVolumetricFogLight(ShaderLight light, float3 eye, float3 step, inout float first, inout float last)
{
	const float stepSquared = dot(step, step);
	const float nearest = clamp(-dot(eye - light.Position, step) / stepSquared, first, last);
	const float3 offset = eye + step * nearest - light.Position;
	first -= nearest;
	last -= nearest;
	const float offsetStep = dot(offset, step);
	const float offsetSquared = dot(offset, offset);
	float r1;
	float r2;
	if (light.InverseRangeSquared > 0.0)
	{
		if (!SolveVolumetricFogQuadratic(stepSquared, offsetStep, offsetSquared - 1.0 / light.InverseRangeSquared, r1, r2))
			return false;
		first = max(first, r1);
		last = min(last, r2);
	}
	if (light.Type == ShaderLightTypeSpot && light.SpotCosOuter > 0.0)
	{
		const float stepAxis = dot(step, light.Direction);
		const float offsetAxis = dot(offset, light.Direction);
		// The forward half-space, dot(X - A, a) >= 0.
		if (stepAxis != 0.0)
		{
			const float plane = -offsetAxis / stepAxis;
			if (stepAxis > 0.0)
				first = max(first, plane);
			else
				last = min(last, plane);
		}
		else if (offsetAxis < 0.0)
			return false;
		const float cosSquared = light.SpotCosOuter * light.SpotCosOuter;
		const float alpha = stepAxis * stepAxis - cosSquared * stepSquared;
		const float beta = offsetAxis * stepAxis - cosSquared * offsetStep;
		const float gamma = offsetAxis * offsetAxis - cosSquared * offsetSquared;
		if (alpha == 0.0)
		{
			// The ray runs parallel to one of the cone's lines: 2 beta t + gamma >= 0.
			if (beta > 0.0)
				first = max(first, -gamma / (2.0 * beta));
			else if (beta < 0.0)
				last = min(last, -gamma / (2.0 * beta));
			else if (gamma < 0.0)
				return false;
		}
		else if (SolveVolumetricFogQuadratic(alpha, beta, gamma, r1, r2))
		{
			// Between the roots for a ray steeper than the cone; otherwise the root on the forward side, past which the ray
			// stays inside the nappe.
			if (alpha < 0.0)
			{
				first = max(first, r1);
				last = min(last, r2);
			}
			else if (stepAxis > 0.0)
				first = max(first, r2);
			else
				last = min(last, r1);
		}
		else if (alpha < 0.0)
			return false;
	}
	first += nearest;
	last += nearest;
	return first < last;
}

// The light scattered toward the eye per unit of scattering extinction in the slice [sliceNear, sliceFar] of the ray
// eye + step t (scene pixel `pixel`, the eye along `toEye`), at the froxel's point of fraction `fraction` of the slice: each
// light's illuminance (pi its Radiance times its attenuation, as the surfaces take it) times its visibility (the point moved
// toward the light by half the slice; M66, the W66.2 review's follow-up 8: for a spot or point light by at most half the
// point's distance to it, so a point near its lamp never passes the apex, where the shadow tap reads no shadow, and the
// lamp's own occluders shadow the beam's first slice) and phase. M66 (decision 3B): each spot and point light is sampled
// within the part of the slice its cone and range cover (ClipVolumetricFogLight), at that part's same fraction, and weighted
// by its share of the slice, so a beam narrower than the slice adds its share rather than all or nothing; a light whose part
// is empty adds nothing and takes no shadow tap. Directional lights, and the cluster lookup, take the froxel's point.
float3 GetVolumetricFogLights(float3 eye, float3 step, float sliceNear, float sliceFar, float fraction, uint2 pixel, float3 toEye)
{
	const float thickness = sliceFar - sliceNear;
	const float depth = sliceNear + thickness * fraction;
	const float3 froxelPoint = eye + step * depth;
	const float shadowOffset = 0.5 * thickness;
	const bool clustered = Clusters.Mode.x == LightClusterModeClustered;
	const uint maskOffset = clustered ? GetLightClusterIndex(Clusters, pixel, max(depth, View.Near)) * Clusters.Grid.w : 0;
	float3 radiance = float3(0.0);
	for (uint word = 0; word * 32 < View.LightCount; ++word)
	{
		uint mask = clustered ? LightClusterMasks[maskOffset + word] : GetVolumetricFogListWord(word, View.LightCount);
		while (mask != 0)
		{
			const uint index = word * 32 + firstbitlow(mask);
			mask &= mask - 1;
			const ShaderLight light = Lights[index];
			float3 worldPosition = froxelPoint;
			float viewDepth = depth;
			float share = 1.0;
			float3 direction = -light.Direction;
			float attenuation = Volume.Medium.z;
			float lightOffset = shadowOffset;
			if (light.Type != ShaderLightTypeDirectional)
			{
				float first = sliceNear;
				float last = sliceFar;
				if (!ClipVolumetricFogLight(light, eye, step, first, last))
					continue;
				viewDepth = first + (last - first) * fraction;
				worldPosition = eye + step * viewDepth;
				share = (last - first) / thickness;
				const float3 toLight = light.Position - worldPosition;
				const float distanceSquared = dot(toLight, toLight);
				direction = toLight * rsqrt(max(distanceSquared, 1e-12));
				lightOffset = min(shadowOffset, 0.5 * sqrt(distanceSquared));
				attenuation = Volume.Medium.w * WindowedInverseSquare(distanceSquared, light.InverseRangeSquared, light.SourceRadius);
				if (light.Type == ShaderLightTypeSpot)
					attenuation *= SpotConeAttenuation(dot(-direction, light.Direction), light.SpotCosOuter, light.SpotCosInner);
			}
			if (attenuation <= 0.0)
				continue;
			const float visibility = GetLightVisibilityHard(ShadowMaps, ShadowAtlas, PointShadowMaps, PointShadowMapsHalf, ShadowCompare, Shadows, light, index,
				worldPosition + direction * lightOffset, viewDepth);
			if (visibility <= 0.0)
				continue;
			radiance += light.Radiance
				* (VolumetricFogPi * attenuation * visibility * share * GetVolumetricFogPhase(dot(-direction, toEye), Volume.Medium.y));
		}
	}
	return radiance;
}

// A ray of the volume through the screen uv `uv`, in world space from View's unjittered camera axes (the camera looks along
// -Z): its point at view depth 0 (`eye`: the camera, or for an orthographic view its point on the camera's plane) and its
// world metres per metre of view depth (`step`: a perspective view's spreads from the camera, an orthographic view's runs along
// -Z).
struct VolumetricFogRay
{
	float3 Eye;
	float3 Step;
};

VolumetricFogRay GetVolumetricFogRay(float2 uv)
{
	const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
	const bool orthographic = View.ProjectionKind == ProjectionKindOrthographic;
	const float2 spread = orthographic ? float2(0.0) : ndc * float2(View.TanHalfFovY * View.AspectRatio, View.TanHalfFovY);
	const float2 planeOffset = orthographic ? ndc * View.OrthoHalfExtents : float2(0.0);
	const float3 right = View.View[0].xyz;
	const float3 up = View.View[1].xyz;
	const float3 back = View.View[2].xyz;
	VolumetricFogRay result;
	result.Eye = View.CameraPosition + right * planeOffset.x + up * planeOffset.y;
	result.Step = right * spread.x + up * spread.y - back;
	return result;
}

// The scene pixel of the screen uv `uv`, for the light clusters.
uint2 GetVolumetricFogPixel(float2 uv)
{
	return uint2(min(saturate(uv) * View.ViewportSize, max(View.ViewportSize - 1.0, float2(0.0))));
}

// M66 (decision 3C): the froxels' current lights of the group's columns at the slice being marched, in two buffers that
// alternate by the slice's parity: slice k writes buffer k mod 2, takes the slice's one barrier and reads its 3 x 3
// neighbourhood there, so the barrier orders every write before the reads that need it, and a thread reaches slice k + 2's
// write to the same buffer only after slice k + 1's barrier, which every thread reaches after its slice k reads.
groupshared float3 VolumetricFogGroupLights[2][VolumetricFogGroupSize][VolumetricFogGroupSize];

// Texel `texel` of the previous history, clamped to the grid, unpacked.
float3 LoadVolumetricFogHistory(int3 texel)
{
	const int3 clamped = clamp(texel, int3(0, 0, 0), int3(Volume.Grid.xyz) - int3(1, 1, 1));
	return UnpackRgb9e5(HistoryIn.Load(int4(clamped, 0)));
}

// The previous history at the continuous texel coordinate `position` (texel centres at integers), trilinear over its eight
// nearest texels: packed texels cannot be filtered by a sampler.
float3 SampleVolumetricFogHistory(float3 position)
{
	const float3 cell = floor(position);
	const float3 f = position - cell;
	const int3 base = int3(cell);
	const float3 front = lerp(lerp(LoadVolumetricFogHistory(base), LoadVolumetricFogHistory(base + int3(1, 0, 0)), f.x),
		lerp(LoadVolumetricFogHistory(base + int3(0, 1, 0)), LoadVolumetricFogHistory(base + int3(1, 1, 0)), f.x), f.y);
	const float3 behind = lerp(lerp(LoadVolumetricFogHistory(base + int3(0, 0, 1)), LoadVolumetricFogHistory(base + int3(1, 0, 1)), f.x),
		lerp(LoadVolumetricFogHistory(base + int3(0, 1, 1)), LoadVolumetricFogHistory(base + int3(1, 1, 1)), f.x), f.y);
	return lerp(front, behind, f.z);
}

// M66 (decision 3C steps 2 and 3): the continuous texel coordinate of the previous history at which `worldPosition` (a
// froxel's unjittered centre) lay in the previous render, through Volume.PreviousViewProjection: its previous uv times the
// grid, and its previous slice coordinate N sqrt(z' / D'), each less a half (texel k holds slice k's centre), z' the previous
// view depth (clip.w for a perspective view, Previous.y clip.z + Previous.z for an orthographic one). False, the history
// rejected, when the point lay behind the previous camera, outside the previous volume (uv outside [0, 1]^2, the slice
// coordinate outside [0, N]) or a value is not finite.
bool ReprojectVolumetricFogHistory(float3 worldPosition, out float3 position)
{
	position = float3(0.0, 0.0, 0.0);
	const float4 clip = mul(Volume.PreviousViewProjection, float4(worldPosition, 1.0));
	if (!(clip.w > 0.0))
		return false;
	const float2 ndc = clip.xy / clip.w;
	const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
	const float depth = Volume.Previous.y != 0.0 ? Volume.Previous.y * clip.z + Volume.Previous.z : clip.w;
	const float slice = float(Volume.Grid.z) * sqrt(max(depth, 0.0) / Volume.Previous.x);
	if (!(all(uv >= 0.0) && all(uv <= 1.0) && depth >= 0.0 && slice <= float(Volume.Grid.z)))
		return false;
	position = float3(uv * float2(Volume.Grid.xy), slice) - 0.5;
	return all(isfinite(position));
}

[numthreads(VolumetricFogGroupSize, VolumetricFogGroupSize, 1)]
void CSMain(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
	// The group's tile and its apron: every thread marches a column and takes every barrier (no early return); only the
	// tile's threads inside the grid read the history and write.
	const int2 signedColumn = int2(group.xy * VolumetricFogTileSize + local.xy) - int2(1, 1);
	const int2 lastColumn = int2(Volume.Grid.xy) - int2(1, 1);
	const uint2 column = uint2(clamp(signedColumn, int2(0, 0), lastColumn));
	const bool writes = all(local.xy >= 1) && all(local.xy <= VolumetricFogTileSize) && all(signedColumn <= lastColumn);
	// The column's centre ray (the extinction, the ambient term, the integration and the reprojection) and its ray moved by
	// the render's jitter (the lights).
	const float2 uv = (float2(column) + 0.5) / float2(Volume.Grid.xy);
	const VolumetricFogRay centre = GetVolumetricFogRay(uv);
	const float3 eye = centre.Eye;
	const float3 step = centre.Step; // world metres per metre of view depth
	const bool orthographic = View.ProjectionKind == ProjectionKindOrthographic;
	const float3 back = View.View[2].xyz;
	const float3 toEye = orthographic ? back : -normalize(step);
	const float3 ray = -toEye;
	const float2 jitteredUv = (float2(column) + 0.5 + Volume.Temporal.xy) / float2(Volume.Grid.xy);
	const VolumetricFogRay jittered = GetVolumetricFogRay(jitteredUv);
	const uint2 pixel = GetVolumetricFogPixel(jitteredUv);
	const float3 jitteredToEye = orthographic ? back : -normalize(jittered.Step);
	const bool readsHistory = Volume.Temporal.w < 1.0;
	const bool clamps = Volume.Previous.w > 0.0;
	// The Fog's colour along the ray, under an enabled Sky tinted by its horizon (Common/Fog.slang's GetFogColor without the sun
	// glow, which the shadowed sun's in-scatter replaces).
	float3 ambient = Fog.Color;
	if (Fog.SkyTint > 0.0)
		ambient *= lerp(float3(1.0, 1.0, 1.0), GetFogHorizon(ray), Fog.SkyTint);
	const float scattering = Volume.Medium.x;
	const float farDepth = Volume.Slicing.x;
	const float slices = float(Volume.Grid.z);
	float3 inScatter = float3(0.0);
	float transmittance = 1.0;
	for (uint slice = 0; slice < Volume.Grid.z; ++slice)
	{
		const float nearT = float(slice) / slices;
		const float farT = float(slice + 1) / slices;
		const float sliceFar = farDepth * farT * farT;
		const float sliceNear = max(farDepth * nearT * nearT, Fog.StartDistance);
		const float thickness = max(sliceFar - sliceNear, 0.0);
		// 1. The froxel's medium at its fixed point (M64's), and the lights' current in-scatter at its jittered sample; every
		// thread computes them, 0 where the slice holds none.
		const float hash = GetVolumetricFogJitter(column, slice);
		float extinction = 0.0;
		float3 current = float3(0.0, 0.0, 0.0);
		if (thickness > 0.0)
		{
			extinction = Fog.Density;
			if (Fog.HeightDensity > 0.0)
				extinction += GetFogHeightDensity((eye + step * (sliceNear + thickness * hash)).y);
			if (extinction > 0.0 && scattering > 0.0)
				current = GetVolumetricFogLights(jittered.Eye, jittered.Step, sliceNear, sliceFar, frac(Volume.Temporal.z + hash), pixel, jitteredToEye);
		}
		const uint parity = slice & 1u;
		VolumetricFogGroupLights[parity][local.y][local.x] = current;
		GroupMemoryBarrierWithGroupSync();
		if (writes)
		{
			// 2 to 5. The history at the froxel's reprojected centre, clamped to the 3 x 3 neighbourhood in a live frame in
			// which the view, a light or the VolumetricFog changed (Volume.Previous.w) and blended; the render's sample alone on
			// a reset and where the history is rejected.
			float3 light = current;
			if (readsHistory)
			{
				float3 position;
				const float depth = farDepth * ((float(slice) + 0.5) / slices) * ((float(slice) + 0.5) / slices);
				if (ReprojectVolumetricFogHistory(eye + step * depth, position))
				{
					float3 history = SampleVolumetricFogHistory(position);
					if (clamps)
					{
						float3 low = current;
						float3 high = current;
						for (uint y = local.y - 1; y <= local.y + 1; ++y)
						{
							for (uint x = local.x - 1; x <= local.x + 1; ++x)
							{
								const float3 neighbour = VolumetricFogGroupLights[parity][y][x];
								low = min(low, neighbour);
								high = max(high, neighbour);
							}
						}
						history = clamp(history, low, high);
					}
					if (all(isfinite(history)))
						light = history + Volume.Temporal.w * (current - history);
				}
			}
			HistoryOut[uint3(column, slice)] = PackRgb9e5(light);
			if (thickness > 0.0 && extinction > 0.0)
			{
				// The in-scatter per metre over the extinction, integrated over the slice: (S / sigma) (1 - e^(-sigma dz)).
				const float sliceTransmittance = exp(-min(extinction * thickness, FogMaxExponent));
				inScatter += transmittance * (ambient + scattering * light) * (1.0 - sliceTransmittance);
				transmittance *= sliceTransmittance;
			}
			IntegratedVolume[uint3(column, slice)] = float4(min(inScatter, float3(VolumetricFogMaxHalf)), transmittance);
		}
	}
}
