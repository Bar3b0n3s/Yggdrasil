// The wetness of a surface under a view's Weather (M61, Docs/Decisions/0082-m61-weather.md decision 3E; Architecture §8.3
// "Weather"): at the end of the surface functions of Passes/Scene.slang and Passes/Terrain.slang, which the prepass, the
// forward pass and picking share, so SceneRoughness carries the wet roughness and SSR reflects the wet ground. Included after
// the program's declarations of the view's Weather (b10) and PrecipitationOcclusion (t28).
//   - The exposure: e = Wetness x smoothstep(0.3, 0.8, the geometric normal's y) x the occlusion map's verdict at the point
//     (1 under the open sky, within OcclusionBias of the map's surface, beyond the map or without it; 0 below a surface the
//     map holds), filtered over the 2 x 2 texels round the point.
//   - A dielectric's base colour darkens by 1 - 0.5 e (1 - Metallic) PerceptualRoughness; every perceptual roughness moves
//     toward WetRoughness by e, never above its dry value.
// A uniform branch: without a Weather, or at Wetness 0 (WeatherConstants' Flags or Wetness), a surface runs exactly the
// arithmetic it ran before M61.
#pragma once

#include "Shared/WeatherConstants.h"

// The roughness a fully wet surface glosses toward.
static const float WetRoughness = 0.1;

// Whether the view's surfaces may be wet.
bool IsWeatherWet()
{
	return (Weather.Flags & WeatherFlagEnabled) != 0 && Weather.Wetness > 0.0;
}

// The occlusion map's verdict at `worldPosition`, filtered over the 2 x 2 texels round it: 1 exposed, 0 under a surface.
float GetWetExposure(float3 worldPosition)
{
	if ((Weather.Flags & WeatherFlagOcclusion) == 0)
		return 1.0;
	const float4 clip = mul(Weather.OcclusionViewProjection, float4(worldPosition, 1.0));
	const float2 uv = float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5);
	if (any(uv < 0.0) || any(uv >= 1.0))
		return 1.0;
	uint width;
	uint height;
	PrecipitationOcclusion.GetDimensions(width, height);
	const float2 texel = uv * float2(width, height) - 0.5;
	const int2 base = int2(floor(texel));
	const float2 fraction = texel - float2(base);
	const int2 last = int2(width, height) - 1;
	float verdicts[4];
	for (uint corner = 0; corner < 4; ++corner)
	{
		const int2 coordinate = clamp(base + int2(corner & 1u, corner >> 1u), int2(0), last);
		const float occluder = PrecipitationOcclusion.Load(int3(coordinate, 0));
		verdicts[corner] = occluder > clip.z + Weather.OcclusionBias ? 0.0 : 1.0;
	}
	return lerp(lerp(verdicts[0], verdicts[1], fraction.x), lerp(verdicts[2], verdicts[3], fraction.x), fraction.y);
}

// Wets `baseColor` and `perceptualRoughness` of a surface at `worldPosition` with geometric normal `geometricNormal` (unit, on
// the viewer's side) and metalness `metallic`.
void ApplyWetness(inout float3 baseColor, inout float perceptualRoughness, float metallic, float3 geometricNormal, float3 worldPosition)
{
	if (!IsWeatherWet())
		return;
	const float facing = smoothstep(0.3, 0.8, geometricNormal.y);
	if (!(facing > 0.0))
		return;
	const float exposure = Weather.Wetness * facing * GetWetExposure(worldPosition);
	baseColor *= 1.0 - 0.5 * exposure * (1.0 - metallic) * perceptualRoughness;
	perceptualRoughness = min(perceptualRoughness, lerp(perceptualRoughness, WetRoughness, exposure));
}
