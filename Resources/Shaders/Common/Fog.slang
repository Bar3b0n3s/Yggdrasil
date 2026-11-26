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

// The fog of the world point `worldPosition` from the view's StartDistance on: rgb its colour, a its amount.
float4 EvaluateFog(float3 worldPosition)
{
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

// The fog of the sky along `direction` from `eye` from the view's StartDistance on.
float4 EvaluateSkyFog(float3 direction, float3 eye)
{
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
