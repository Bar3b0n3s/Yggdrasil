// The light at a lit particle's vertex (M61, Docs/Decisions/0082-m61-weather.md decision 3C; Architecture §8.3 "Weather"): a
// particle has no normal, so it scatters each light toward the eye by Henyey-Greenstein's phase of its anisotropy, normalized
// to 1 at an anisotropy of 0, and takes the ambient light averaged over every direction. Included by the programs that
// draw lit particles on the forward view set (Passes/Precipitation.slang's drops and splashes, and from W61.3 the Particles
// program's PARTICLE_LIT permutation) after their declarations of that set, whose View, Lights, Clusters,
// LightClusterMasks, Shadows, ShadowMaps, ShadowAtlas, PointShadowMaps, PointShadowMapsHalf, ShadowCompare, Env, Probes and
// IrradianceProbes it reads. The includer imports Common.Brdf, Common.Environment, Common.Lighting and Common.Motion.
//   - ShadeParticleLights: the lights of the vertex's cluster (its clip position's pixel, clamped to the viewport, and its
//     view depth; every light of the list without clustering), each one's radiance times its distance and cone attenuation,
//     its shadow visibility (the sun's cascades, the spot and point shadows: Common/Shadows.slang's GetLightVisibility,
//     the receiver's offset toward the light) and the phase between the light's travel and the direction to the eye.
//   - ShadeParticleAmbient: the irradiance / pi of the view's environment (its SH9, a Sky's included, or the constant
//     ambient) with the irradiance volumes inside their boxes blended over it, averaged over the six axes, which is exactly
//     the SH9's constant term: no normal.
// A lit colour is the texel times the vertex colour times (ShadeParticleLights + ShadeParticleAmbient): a white particle
// facing a light from the side (phase 1) shines as a white Lambertian surface facing it.
#pragma once

#include "Common/LightLoop.slang"
#include "Common/Probes.slang"

// Henyey-Greenstein's phase of anisotropy `g` (-1 to 1) at the cosine `cosTheta` between the light's travel and the direction
// to the eye, times 4 pi: 1 for every angle at g 0, brighter toward the light for g above 0.
float GetParticlePhase(float cosTheta, float g)
{
	const float g2 = g * g;
	const float denominator = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4);
	return (1.0 - g2) / (denominator * sqrt(denominator));
}

// The direct light scattered toward the eye at `worldPosition` (clip position `clip`) with anisotropy `g`; `toEye` is the
// unit direction from the point to the eye.
float3 ShadeParticleLights(float3 worldPosition, float4 clip, float3 toEye, float g)
{
	const float2 pixelPosition = clamp(ClipToScenePixel(clip, View.ViewportSize, float2(0.0)), float2(0.0), max(View.ViewportSize - 1.0, float2(0.0)));
	const uint2 pixel = uint2(pixelPosition);
	const float viewDepth = max(-mul(View.View, float4(worldPosition, 1.0)).z, View.Near);
	const float cascadeDepth = GetCascadeDepth(worldPosition, viewDepth);
	const bool clustered = Clusters.Mode.x == LightClusterModeClustered;
	const uint maskOffset = clustered ? GetLightClusterIndex(Clusters, pixel, viewDepth) * Clusters.Grid.w : 0;
	float3 radiance = float3(0.0);
	for (uint word = 0; word * 32 < View.LightCount; ++word)
	{
		uint mask = clustered ? LightClusterMasks[maskOffset + word] : GetLightListWord(word, View.LightCount);
		while (mask != 0)
		{
			const uint index = word * 32 + firstbitlow(mask);
			mask &= mask - 1;
			const ShaderLight light = Lights[index];
			float3 direction = -light.Direction;
			float attenuation = 1.0;
			if (light.Type != ShaderLightTypeDirectional)
			{
				const float3 toLight = light.Position - worldPosition;
				const float distanceSquared = dot(toLight, toLight);
				direction = toLight * rsqrt(max(distanceSquared, 1e-12));
				attenuation = WindowedInverseSquare(distanceSquared, light.InverseRangeSquared, light.SourceRadius);
				if (light.Type == ShaderLightTypeSpot)
					attenuation *= SpotConeAttenuation(dot(-direction, light.Direction), light.SpotCosOuter, light.SpotCosInner);
			}
			if (attenuation <= 0.0)
				continue;
			const float visibility = GetLightVisibility(ShadowMaps, ShadowAtlas, PointShadowMaps, PointShadowMapsHalf, ShadowCompare, Shadows, light, index,
				worldPosition, direction, cascadeDepth, pixel);
			radiance += light.Radiance * (attenuation * visibility * GetParticlePhase(dot(-direction, toEye), g));
		}
	}
	return radiance;
}

// The ambient irradiance / pi at `worldPosition` without a normal: Scene.slang's environment term and its volumes, averaged
// over the six axes.
float3 ShadeParticleAmbient(float3 worldPosition)
{
	const float3 axes[6] = { float3(1.0, 0.0, 0.0), float3(-1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), float3(0.0, -1.0, 0.0), float3(0.0, 0.0, 1.0),
		float3(0.0, 0.0, -1.0) };
	float3 sum = float3(0.0);
	for (uint axis = 0; axis < 6; ++axis)
	{
		float3 environment = Env.AmbientColor;
		if (Env.HasEnvironment != 0)
			environment = EvaluateIrradianceSH9(Env.IrradianceSH9, RotateEnvironmentDirection(axes[axis], Env.RotationSin, Env.RotationCos));
		sum += ShadeProbeIrradiance(worldPosition, axes[axis], environment);
	}
	return sum / 6.0;
}

// The light a lit particle's vertex takes: its direct and ambient light.
float3 ShadeParticleLight(float3 worldPosition, float4 clip, float g)
{
	const float3 toEye = normalize(View.CameraPosition - worldPosition);
	return ShadeParticleLights(worldPosition, clip, toEye, g) + ShadeParticleAmbient(worldPosition);
}
