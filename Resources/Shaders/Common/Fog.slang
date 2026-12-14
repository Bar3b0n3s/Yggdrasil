// The fog of a view (M32, Docs/Decisions/0047-m32-fog-ssr.md decisions 3 and 5; Renderer/Fog.h; Architecture §8.6). The
// passes that fog include it after declaring the view's fog constants, which it reads by name: Fog
// (ConstantBuffer<FogConstants>, Shared/FogConstants.h; b5 of the forward, skybox and SSR-composite layouts, b1 of the quads'
// and, from M33's merge, of the Particles program's).
// Every caller tests Fog.Enabled first, so a view without fog runs none of it.
//
// A point is fogged along its view ray from its eye point (the camera for a perspective view; the point moved back along the
// camera's forward axis to the camera's plane for an orthographic one) over its view depth z (its distance along the forward
// axis), from StartDistance on: with L = max(z - StartDistance, 0), the optical depth is Density L plus the height fog's
// exact integral along that path, taken from its lower end so that no exponent grows with the path's height:
// HeightDensity e^(-k (h_low - BaseHeight)) L G(k |dH|), where k is HeightFalloff, h_low the lower of the path's heights at
// StartDistance and at z, dH its rise over L and G(x) = (1 - e^(-x)) / x. The fog amount is
// min(1 - e^(-depth), MaxOpacity) and its colour Fog.Color plus the sun glow, SunColor * max(dot(ray, SunDirection), 0) ^
// SunGlowExponent along the view ray; under an enabled Sky (ADR 0067 item 4) Fog.Color is tinted by the sky's horizon toward
// the ray's azimuth, Color * lerp(1, horizon, SkyTint), so the fogged distance meets the sky at the horizon without a seam
// and darkens with it. A blended colour becomes c (1 - a) + F a, an additive one c (1 - a). The sky, at
// infinite depth, takes the limit: MaxOpacity with distance fog, else the height fog's integral to infinity, which converges
// only for a ray that climbs. The density's exponent is clamped to FogMaxExponent, so no term overflows, and a camera high
// above a thin layer of height fog still sees it below (a path's density read at its top would underflow to 0).
//
// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D; Architecture §8.3 "Volumetric fog"): a program that binds the
// view's integrated volume defines FOG_VOLUME before including this file and declares it as FogVolume (Texture3D<float4>,
// RGBA16_SFLOAT: texel (x, y, k) the in-scatter, rgb, and the transmittance, a, from the camera to slice k's far side along
// column (x, y)'s centre ray; Passes/VolumetricFog.slang), with LinearClamp and View (ViewConstants): the forward set 0's
// t29 (Scene, Terrain, Water, the Particles program's PARTICLE_LIT permutation and Precipitation), the Skybox's t0, the Sky
// draw's t6, the SSR composite's t9 and the unlit Particles set's t2 (with LinearClamp at s1). The QuadBatcher's Quad
// program does not. Where Fog.VolumeSlices is not 0 (a Lit main view whose volume the VolumetricFog row wrote) and the view
// is not a mirror view (View.ReflectionView 0), EvaluateFog takes the volume's in-scatter S and transmittance T in front of
// the point, at its screen uv (the column through it, from View's unjittered camera axes, as the program casts them) and at
// its view depth clamped to VolumeDistance (slice boundary N sqrt(z / D)), and M32's analytic fog only from
// max(StartDistance, VolumeDistance) on, of colour F and amount a; it folds them into M32's form, the amount
// 1 - T (1 - a) and the colour (F a T + S) over it, so ApplyFog gives c (1 - a) T + F a T + S, ApplyFogAdditive
// c (1 - a) T and the SSR composite's fade (1 - a) T with no caller changed. The fold is capped at MaxOpacity, which scales
// the added light alike. EvaluateSkyFog takes the volume's far slice along the sky's ray, then the analytic sky fog from
// VolumeDistance (its callers fog the sky only with FogSkybox). Without a volume, or without FOG_VOLUME, every function runs
// M32's arithmetic exactly (a uniform branch), so an image without a volume is byte-identical to M32's.
//
// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3E): every read of the volume, a point's and the sky's far
// slice alike, is filtered across columns and rows by a cubic B-spline (SampleFogVolumeFiltered: four trilinear taps, the
// grid's size from FogVolume's dimensions) and linearly in depth, so a column's edge is smooth even in a reset render; the
// SSR composite's fade and the particles' and the precipitation's fog take the same filter as the surfaces. No depth
// weighting: each pixel reads the volume at its own depth, so the filter mixes only the in-scatter in front of that depth
// along neighbouring rays.
#pragma once

#include "Shared/FogConstants.h"

// The largest exponent a fog term takes: e^80 is about 5.5e34, far inside binary32's range.
static const float FogMaxExponent = 80.0;
static const float FogPi = 3.14159265358979;

// G(x) = (1 - e^(-x)) / x for x >= 0, the share of a path's length that a density falling at the rate x over it, from its
// value at the path's start, weighs: 1 at 0, in (0, 1].
float GetFogPathFactor(float x)
{
	if (x < 1e-3)
		return 1.0 - x * (0.5 - x / 6.0);
	return (1.0 - exp(-x)) / x;
}

// The height fog's density per metre at the world height `height`.
float GetFogHeightDensity(float height)
{
	return Fog.HeightDensity * exp(min(-Fog.HeightFalloff * (height - Fog.BaseHeight), FogMaxExponent));
}

// ADR 0067 item 4: the sky's horizon toward the unit world direction `ray`: Fog.Horizon at the ray's azimuth, interpolated as
// the sky-view LUT is (linearly between its columns' centres, wrapping in azimuth, u = atan2(x, -z) / 2 pi + 0.5,
// Common/Atmosphere.slang's GetSkyViewLutUv), faded toward the horizon's mean (the w of Horizon[0], [1] and [2]) by the
// square of the ray's horizontal length, 1 - y^2 (the squared cosine of its elevation): a level ray takes its azimuth's
// horizon, and toward the zenith and the nadir, where every azimuth meets, the mean takes over, so a ray steeply up or down
// shows no pattern by azimuth (1 degree from the zenith, 0.03 % of its azimuth's horizon remains).
float3 GetFogHorizon(float3 ray)
{
	const float3 mean = float3(Fog.Horizon[0].w, Fog.Horizon[1].w, Fog.Horizon[2].w);
	const float horizontal = dot(ray.xz, ray.xz);
	if (!(horizontal > 1e-12))
		return mean;
	const float u = atan2(ray.x, -ray.z) / (2.0 * FogPi) + 0.5;
	const float position = u * float(FogHorizonSamples) - 0.5;
	const float below = floor(position);
	const float weight = position - below;
	int first = int(below);
	if (first < 0)
		first += int(FogHorizonSamples);
	int second = first + 1;
	if (second >= int(FogHorizonSamples))
		second -= int(FogHorizonSamples);
	return lerp(mean, lerp(Fog.Horizon[first].rgb, Fog.Horizon[second].rgb, weight), saturate(horizontal));
}

// The fog's colour along the unit view ray `ray`: Fog.Color, under an enabled Sky tinted by its horizon toward the ray
// (SkyTint), plus the sun glow.
float3 GetFogColor(float3 ray)
{
	float3 color = Fog.Color;
	if (Fog.SkyTint > 0.0)
		color *= lerp(float3(1.0, 1.0, 1.0), GetFogHorizon(ray), Fog.SkyTint);
	return color + Fog.SunColor * pow(saturate(dot(ray, Fog.SunDirection)), Fog.SunGlowExponent);
}

// The fog of the world point `worldPosition` fogged from the view depth `startDistance` on: rgb its colour, a its amount.
float4 EvaluateFogFrom(float3 worldPosition, float startDistance)
{
	const float depth = dot(worldPosition - Fog.CameraPosition, Fog.ViewForward);
	const float3 eye = Fog.Orthographic != 0 ? worldPosition - Fog.ViewForward * depth : Fog.CameraPosition;
	const float3 offset = worldPosition - eye;
	const float lengthSquared = dot(offset, offset);
	const float3 ray = Fog.Orthographic != 0 || !(lengthSquared > 1e-20) ? Fog.ViewForward : offset * rsqrt(lengthSquared);
	const float pathLength = max(depth - startDistance, 0.0);
	float opticalDepth = Fog.Density * pathLength;
	if (Fog.HeightDensity > 0.0 && pathLength > 0.0)
	{
		// The height gained per metre of view depth, and the path's heights where the fog begins and at the point: the
		// density falls from the lower end over |rise| L metres of height.
		const float rise = offset.y / depth;
		const float startHeight = eye.y + rise * startDistance;
		const float lowHeight = min(startHeight, startHeight + rise * pathLength);
		opticalDepth += GetFogHeightDensity(lowHeight) * pathLength * GetFogPathFactor(Fog.HeightFalloff * abs(rise) * pathLength);
	}
	return float4(GetFogColor(ray), min(1.0 - exp(-opticalDepth), Fog.MaxOpacity));
}

#if defined(FOG_VOLUME)
// The least amount a point with light added in front of it is fogged by: binary16's step below 1 (2^-11), so the in-scatter in
// front of a point whose stored transmittance rounded to 1 is still added.
static const float FogVolumeMinAmount = 1.0 / 2048.0;

// The point `offset` metres from the camera (world axes) in view space (the camera looks along -Z), on View's camera axes from
// its position, as the VolumetricFog program casts its columns' rays.
float3 GetFogVolumePoint(float3 offset)
{
	return float3(dot(offset, View.View[0].xyz), dot(offset, View.View[1].xyz), dot(offset, View.View[2].xyz));
}

// The screen uv of the view-space point `viewPoint`, unjittered: the column of the volume whose centre ray passes through it.
float2 GetFogVolumeUv(float3 viewPoint)
{
	float2 ndc;
	if (View.ProjectionKind == ProjectionKindOrthographic)
		ndc = viewPoint.xy / View.OrthoHalfExtents;
	else
		ndc = viewPoint.xy / (max(-viewPoint.z, 1e-6) * float2(View.TanHalfFovY * View.AspectRatio, View.TanHalfFovY));
	return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3E): the volume at the screen uv `uv` and the depth
// texel coordinate `w`, filtered by the cubic B-spline across columns and rows and linearly in depth: Sigg and Hadwiger's
// fast form, four trilinear taps whose positions and gains fold in the B-spline's weights of each axis's fraction
// (p = uv size - 0.5). The weights are non-negative, so the result is a convex combination of stored texels (the
// transmittance stays in [0, 1], the in-scatter non-negative), and C2, so a column's edge is a smooth ramp rather than a
// step or bilinear's diamond.
float4 SampleFogVolumeFiltered(float2 uv, float w)
{
	uint width;
	uint height;
	uint depth;
	FogVolume.GetDimensions(width, height, depth);
	const float2 size = float2(float(width), float(height));
	const float2 position = uv * size - 0.5;
	const float2 cell = floor(position);
	const float2 f = position - cell;
	const float2 f2 = f * f;
	const float2 f3 = f2 * f;
	const float2 w0 = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;
	const float2 w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;
	const float2 w2 = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;
	const float2 w3 = f3 / 6.0;
	// Each pair of texels (cell - 1, cell) and (cell + 1, cell + 2) as one linear tap at the gains' centre of weight.
	const float2 g0 = w0 + w1;
	const float2 g1 = w2 + w3;
	const float2 uv0 = (cell - 0.5 + w1 / g0) / size;
	const float2 uv1 = (cell + 1.5 + w3 / g1) / size;
	const float4 top = g0.x * FogVolume.SampleLevel(LinearClamp, float3(uv0.x, uv0.y, w), 0.0) + g1.x * FogVolume.SampleLevel(LinearClamp, float3(uv1.x, uv0.y, w), 0.0);
	const float4 bottom = g0.x * FogVolume.SampleLevel(LinearClamp, float3(uv0.x, uv1.y, w), 0.0) + g1.x * FogVolume.SampleLevel(LinearClamp, float3(uv1.x, uv1.y, w), 0.0);
	return g0.y * top + g1.y * bottom;
}

// The volume's in-scatter (rgb) and transmittance (a) from the camera to the view depth `depth` along the column at `uv`: the
// slice boundary b = N sqrt(min(depth, VolumeDistance) / VolumeDistance) (Renderer/VolumetricFog.h's
// GetVolumetricFogDepthSlice); texel k holds boundary k + 1, so the texel coordinate (b - 0.5) / N interpolates between
// boundaries, and before the first one the camera's (0, 1) is interpolated toward texel 0. A depth not in front of the camera
// takes the camera's. M66: filtered across columns by SampleFogVolumeFiltered's B-spline.
float4 SampleFogVolume(float2 uv, float depth)
{
	const float slices = float(Fog.VolumeSlices);
	const float boundary = slices * sqrt(depth > 0.0 ? min(depth / Fog.VolumeDistance, 1.0) : 0.0);
	const float4 texel = SampleFogVolumeFiltered(uv, (max(boundary, 1.0) - 0.5) / slices);
	return boundary >= 1.0 ? texel : lerp(float4(0.0, 0.0, 0.0, 1.0), texel, boundary);
}

// The volume's in-scatter S and transmittance T in front of a point (`volume`) and the analytic fog beyond the volume (`far`:
// colour F, amount a) as one fog of M32's form: the amount 1 - T (1 - a), at least FogVolumeMinAmount where light is added,
// and the colour (F a T + S) over it, so ApplyFog gives c (1 - a) T + F a T + S and ApplyFogAdditive c (1 - a) T; the amount
// capped at MaxOpacity, which scales the added light alike.
float4 FoldFogVolume(float4 volume, float4 far)
{
	const float transmittance = saturate(volume.a);
	const float3 added = far.rgb * (far.a * transmittance) + max(volume.rgb, float3(0.0, 0.0, 0.0));
	float amount = 1.0 - transmittance * (1.0 - far.a);
	if (any(added > 0.0))
		amount = max(amount, FogVolumeMinAmount);
	return float4(amount > 0.0 ? added / amount : added, min(amount, Fog.MaxOpacity));
}

// The fog of the world point `worldPosition` in a view with a volume: the volume in front of it, then the analytic fog from
// max(StartDistance, VolumeDistance) on.
float4 EvaluateVolumeFog(float3 worldPosition)
{
	const float3 viewPoint = GetFogVolumePoint(worldPosition - View.CameraPosition);
	const float4 volume = SampleFogVolume(GetFogVolumeUv(viewPoint), -viewPoint.z);
	return FoldFogVolume(volume, EvaluateFogFrom(worldPosition, max(Fog.StartDistance, Fog.VolumeDistance)));
}
#endif

// The fog of the world point `worldPosition` from the view's StartDistance on: rgb its colour, a its amount. M64: with
// FOG_VOLUME, in a view with a volume that is not a mirror view, the volume's fog folded with the analytic fog beyond it.
float4 EvaluateFog(float3 worldPosition)
{
#if defined(FOG_VOLUME)
	if (Fog.VolumeSlices != 0 && View.ReflectionView == 0)
		return EvaluateVolumeFog(worldPosition);
#endif
	return EvaluateFogFrom(worldPosition, Fog.StartDistance);
}

// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): a mirror view fogs only the path from the glass to the
// reflected point, since the main view fogs the path from its camera to the glass. The view depth from which a mirror view
// (whose camera, the main camera mirrored in the glass's plane, lies behind the glass) fogs `worldPosition`: where the
// point's view ray from its eye point crosses `plane` (the mirror view's ViewConstants::ClipPlane), or StartDistance when
// that lies farther. Every depth of a mirror view is the main camera's depth of the reflection's image, so the fog between
// the crossing and the point is the fog along the reflected path.
float GetMirrorFogStart(float3 worldPosition, float4 plane)
{
	const float depth = dot(worldPosition - Fog.CameraPosition, Fog.ViewForward);
	const float3 eye = Fog.Orthographic != 0 ? worldPosition - Fog.ViewForward * depth : Fog.CameraPosition;
	const float3 offset = worldPosition - eye;
	const float along = dot(plane.xyz, offset);
	const float fraction = abs(along) > 1e-20 ? saturate(-(dot(plane.xyz, eye) + plane.w) / along) : 0.0;
	return max(Fog.StartDistance, fraction * depth);
}

// The fog of `worldPosition` in a view that is a mirror view when `mirrorView` (ViewConstants::ReflectionView), with its
// clip plane `clipPlane`: EvaluateFog's in every other view.
float4 EvaluateViewFog(float3 worldPosition, bool mirrorView, float4 clipPlane)
{
	if (mirrorView)
		return EvaluateFogFrom(worldPosition, GetMirrorFogStart(worldPosition, clipPlane));
	return EvaluateFog(worldPosition);
}

// The fog of the sky along the unit world direction `direction`, seen from the eye point `eye` (the camera for a
// perspective view; the pixel's point on the camera's plane for an orthographic one, whose direction is ViewForward), fogged
// from the view depth `startDistance` on.
float4 EvaluateSkyFogFrom(float3 direction, float3 eye, float startDistance)
{
	if (Fog.Density > 0.0)
		return float4(GetFogColor(direction), Fog.MaxOpacity);
	float amount = 0.0;
	if (Fog.HeightDensity > 0.0)
	{
		const float rise = Fog.Orthographic != 0 ? Fog.ViewForward.y : direction.y / max(dot(direction, Fog.ViewForward), 1e-6);
		const float atStart = GetFogHeightDensity(eye.y + rise * startDistance);
		const float rate = Fog.HeightFalloff * rise;
		amount = rate > 1e-6 ? min(1.0 - exp(-atStart / rate), Fog.MaxOpacity) : Fog.MaxOpacity;
	}
	return float4(GetFogColor(direction), amount);
}

// The fog of the sky along `direction` from `eye` from the view's StartDistance on. M64: with FOG_VOLUME, in a view with a volume
// that is not a mirror view, the volume's far slice along the ray folded with the analytic sky fog from max(StartDistance,
// VolumeDistance) on.
float4 EvaluateSkyFog(float3 direction, float3 eye)
{
#if defined(FOG_VOLUME)
	if (Fog.VolumeSlices != 0 && View.ReflectionView == 0)
	{
		const float slices = float(Fog.VolumeSlices);
		const float2 uv = GetFogVolumeUv(GetFogVolumePoint((eye - View.CameraPosition) + direction));
		const float4 volume = SampleFogVolumeFiltered(uv, (slices - 0.5) / slices);
		return FoldFogVolume(volume, EvaluateSkyFogFrom(direction, eye, max(Fog.StartDistance, Fog.VolumeDistance)));
	}
#endif
	return EvaluateSkyFogFrom(direction, eye, Fog.StartDistance);
}

// M42: the view depth from which a mirror view fogs the sky along `direction` from `eye`: where the ray crosses `plane`
// (GetMirrorFogStart's rule), or StartDistance when that lies farther or the ray does not cross it.
float GetMirrorSkyFogStart(float3 direction, float3 eye, float4 plane)
{
	const float along = dot(plane.xyz, direction);
	const float distance = along > 1e-6 ? max(-(dot(plane.xyz, eye) + plane.w) / along, 0.0) : 0.0;
	return max(Fog.StartDistance, distance * dot(direction, Fog.ViewForward));
}

// `color` behind the fog `fog` (EvaluateFog's): blended toward its colour by its amount.
float3 ApplyFog(float3 color, float4 fog)
{
	return color * (1.0 - fog.a) + fog.rgb * fog.a;
}

// An additive `color` behind the fog `fog`: faded by its amount, so the fog's own colour is not added twice.
float3 ApplyFogAdditive(float3 color, float4 fog)
{
	return color * (1.0 - fog.a);
}
