// The VolumetricFog program (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3C; Architecture §8.3 "Volumetric
// fog"; Renderer/VolumetricFogPass.h): one compute pipeline that lights and integrates a Lit main view's froxel volume at the
// Ambient stage's end, after the light clusters, the shadow maps and the sky's lighting (the fog's horizon) are ready.
//   - One thread a froxel column (Volume.Grid.x by Volume.Grid.y, in VolumetricFogGroupSize x VolumetricFogGroupSize groups),
//     its centre ray through the screen uv ((x, y) + 0.5) / Grid.xy, marching its Grid.z slices front to back. Slice k spans
//     the view depths D (k / N)^2 to D ((k + 1) / N)^2 (Shared/VolumetricFogConstants.h), cut at the Fog's StartDistance.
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
//   - The slice's transmittance e^(-sigma dz) and its in-scatter integrated over it analytically (Hillaire's energy-conserving
//     step): the running in-scatter (rgb, clamped to binary16's largest finite value) and transmittance (a) at the slice's
//     far boundary go to texel (x, y, k) of the integrated volume (RGBA16_SFLOAT), which Common/Fog.slang samples
//     (FOG_VOLUME).

#include "Shared/FogConstants.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/ShaderLight.h"
#include "Shared/ShadowConstants.h"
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
StructuredBuffer<uint> LightClusterMasks : register(t11, space0);
TextureCubeArray<float> PointShadowMaps : register(t12, space0);
TextureCubeArray<float> PointShadowMapsHalf : register(t15, space0);
SamplerComparisonState ShadowCompare : register(s1, space0);
[vk::image_format("rgba16f")]
RWTexture3D<float4> IntegratedVolume : register(u0, space0);

#include "Common/Fog.slang"

static const float VolumetricFogPi = 3.14159265358979;
// binary16's largest finite value: the stored in-scatter is clamped to it, so a bright light at the top of the multipliers'
// ranges never stores infinity (the W64.3 review's follow-up; Passes/Sky.slang's SkyMaxHalf).
static const float VolumetricFogMaxHalf = 65504.0;

// The fixed jitter of froxel (column, slice) in [0, 1): Jimenez's interleaved gradient noise of the column offset by the
// slice, as the shadows' rotation hashes a pixel (Common/Shadows.slang's ShadowRotation); the same for every render.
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

// The roots r1 <= r2 of a t^2 + 2 b t + c = 0 (a not 0), in the form that loses no precision to cancellation; false when it
// has none.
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
// dot(X - A, a) >= cosOuter |X - A| (the forward nappe of alpha t^2 + 2 beta t + gamma >= 0 with O = eye - A): one interval,
// since the outer cone's half-angle is under 90 degrees (the light list clamps it to 89.9), so the nappe is convex. False
// when that part is empty.
bool ClipVolumetricFogLight(ShaderLight light, float3 eye, float3 step, inout float first, inout float last)
{
	const float3 offset = eye - light.Position;
	const float stepSquared = dot(step, step);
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
	return first < last;
}

// The light scattered toward the eye per unit of scattering extinction in the slice [sliceNear, sliceFar] of the ray
// eye + step t (scene pixel `pixel`, the eye along `toEye`), at the froxel's point of fraction `fraction` of the slice: each
// light's illuminance (pi its Radiance times its attenuation, as the surfaces take it) times its visibility (the point moved
// toward the light by half the slice) and phase. M66 (decision 3B): each spot and point light is sampled within the part of
// the slice its cone and range cover (ClipVolumetricFogLight), at that part's same fraction, and weighted by its share of the
// slice, so a beam narrower than the slice adds its share rather than all or nothing; a light whose part is empty adds
// nothing and takes no shadow tap. Directional lights, and the cluster lookup, take the froxel's point.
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
				attenuation = Volume.Medium.w * WindowedInverseSquare(distanceSquared, light.InverseRangeSquared, light.SourceRadius);
				if (light.Type == ShaderLightTypeSpot)
					attenuation *= SpotConeAttenuation(dot(-direction, light.Direction), light.SpotCosOuter, light.SpotCosInner);
			}
			if (attenuation <= 0.0)
				continue;
			const float visibility = GetLightVisibilityHard(ShadowMaps, ShadowAtlas, PointShadowMaps, PointShadowMapsHalf, ShadowCompare, Shadows, light, index,
				worldPosition + direction * shadowOffset, viewDepth);
			if (visibility <= 0.0)
				continue;
			radiance += light.Radiance
				* (VolumetricFogPi * attenuation * visibility * share * GetVolumetricFogPhase(dot(-direction, toEye), Volume.Medium.y));
		}
	}
	return radiance;
}

[numthreads(VolumetricFogGroupSize, VolumetricFogGroupSize, 1)]
void CSMain(uint3 thread : SV_DispatchThreadID)
{
	if (thread.x >= Volume.Grid.x || thread.y >= Volume.Grid.y)
		return;
	const uint2 column = thread.xy;
	const float2 uv = (float2(column) + 0.5) / float2(Volume.Grid.xy);
	const uint2 pixel = uint2(min(uv * View.ViewportSize, max(View.ViewportSize - 1.0, float2(0.0))));
	// The column's centre ray in view space per metre of view depth (the camera looks along -Z): a perspective view's spreads
	// from the camera, an orthographic view's runs along -Z from its point on the camera's plane.
	const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
	const bool orthographic = View.ProjectionKind == ProjectionKindOrthographic;
	const float2 spread = orthographic ? float2(0.0) : ndc * float2(View.TanHalfFovY * View.AspectRatio, View.TanHalfFovY);
	const float2 planeOffset = orthographic ? ndc * View.OrthoHalfExtents : float2(0.0);
	const float3 right = View.View[0].xyz;
	const float3 up = View.View[1].xyz;
	const float3 back = View.View[2].xyz;
	const float3 eye = View.CameraPosition + right * planeOffset.x + up * planeOffset.y;
	const float3 step = right * spread.x + up * spread.y - back; // world metres per metre of view depth
	const float3 toEye = orthographic ? back : -normalize(step);
	const float3 ray = -toEye;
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
		if (thickness > 0.0)
		{
			const float fraction = GetVolumetricFogJitter(column, slice);
			const float3 worldPosition = eye + step * (sliceNear + thickness * fraction);
			float extinction = Fog.Density;
			if (Fog.HeightDensity > 0.0)
				extinction += GetFogHeightDensity(worldPosition.y);
			if (extinction > 0.0)
			{
				const float3 lights = scattering > 0.0 ? GetVolumetricFogLights(eye, step, sliceNear, sliceFar, fraction, pixel, toEye) : float3(0.0);
				// The in-scatter per metre over the extinction, integrated over the slice: (S / sigma) (1 - e^(-sigma dz)).
				const float sliceTransmittance = exp(-min(extinction * thickness, FogMaxExponent));
				inScatter += transmittance * (ambient + scattering * lights) * (1.0 - sliceTransmittance);
				transmittance *= sliceTransmittance;
			}
		}
		IntegratedVolume[uint3(column, slice)] = float4(min(inScatter, float3(VolumetricFogMaxHalf)), transmittance);
	}
}
