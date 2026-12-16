// Skybox: §8.3 pass 8 (Renderer/SkyboxPass.h). One fullscreen triangle at depth 0, drawn with the depth test GreaterOrEqual
// against SceneDepth and writes off, so it covers exactly the pixels the scene left at the cleared (far) depth. Each pixel
// samples the skybox cube along its view ray, rotated by the environment's Rotation, at SkyboxLod, times Intensity: linear
// radiance into SceneColor (exposure and tonemapping follow). M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 5): in a
// fogged view whose fog has FogSkybox, the sky's fog along the pixel's view ray at infinite depth (Common/Fog.slang); and,
// M32's milestone review, in such a view whose sky is its clear colour (Fog.SkyIsClearColor: no skybox draws), the pass
// draws that colour in the cube's place, so the cleared pixels are fogged as the sky too. M64
// (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): in a view with a volumetric fog that fog is the volume's far slice
// along the ray, then the analytic sky fog beyond the volume (FogVolume, t0, FOG_VOLUME), so the sun's shafts show against a
// fogged sky.

#include "Shared/EnvironmentConstants.h"
#include "Shared/FogConstants.h"
#include "Shared/ViewConstants.h"

import Common.Environment;

ConstantBuffer<ViewConstants> View : register(b0, space0);
ConstantBuffer<EnvironmentConstants> SkyEnvironment : register(b2, space0);
ConstantBuffer<FogConstants> Fog : register(b5, space0);
TextureCube<float4> EnvSkybox : register(t4, space0);
SamplerState LinearClamp : register(s0, space0);
// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): the view's integrated volumetric fog, which Common/Fog.slang
// samples (FOG_VOLUME) for a fogged sky: the pipeline set's neutral volume in a view without one.
Texture3D<float4> FogVolume : register(t0, space0);
#define FOG_VOLUME 1

#include "Common/Fog.slang"

struct SkyboxVaryings
{
	float4 Position : SV_Position;
	float2 Ndc : TEXCOORD0;
};

// The world-space point at normalized device coordinates `ndc` and reverse-Z depth `depth`.
float3 Unproject(float2 ndc, float depth)
{
	const float4 position = mul(View.InverseViewProjection, float4(ndc, depth, 1.0));
	return position.xyz / position.w;
}

// The triangle (-1, -1), (3, -1), (-1, 3) covers the viewport; depth 0 is the far plane (reverse-Z, §8.3).
[shader("vertex")]
SkyboxVaryings VSMain(uint vertexID : SV_VulkanVertexID)
{
	const float2 ndc = float2(vertexID == 1 ? 3.0 : -1.0, vertexID == 2 ? 3.0 : -1.0);
	SkyboxVaryings output;
	output.Position = float4(ndc, 0.0, 1.0);
	output.Ndc = ndc;
	return output;
}

// The view ray per §8.3: per pixel for a perspective camera the direction of the pixel's point at infinity (depth 0 of the
// infinite reverse-Z projection, whose homogeneous w is 0, so no camera position enters it and the ray keeps its precision
// wherever the camera lies in render space: M68, Docs/Decisions/0092-m68-camera-relative-rendering.md's W68.3 record), the
// constant view direction for an orthographic one (its far plane at depth 0 minus its near plane at depth 1).
[shader("fragment")]
float4 PSMain(SkyboxVaryings input) : SV_Target0
{
	float3 ray;
	if (View.ProjectionKind == ProjectionKindOrthographic)
		ray = Unproject(float2(0.0), 0.0) - Unproject(float2(0.0), 1.0);
	else
		ray = mul(View.InverseViewProjection, float4(input.Ndc, 0.0, 1.0)).xyz;
	const float3 lookup = RotateEnvironmentDirection(normalize(ray), SkyEnvironment.RotationSin, SkyEnvironment.RotationCos);
	float3 radiance = Fog.SkyIsClearColor != 0 ? Fog.ClearColor
											  : EnvSkybox.SampleLevel(LinearClamp, lookup, SkyEnvironment.SkyboxLod).rgb * SkyEnvironment.Intensity;
	if (Fog.Enabled != 0 && Fog.FogSkybox != 0)
	{
		// The eye point: the camera, or for an orthographic view the pixel's point on the camera's plane (its point on the near
		// plane, at depth 1, moved back along the view direction by the distance between the two planes).
		const float3 direction = normalize(ray);
		float3 eye = Fog.CameraPosition;
		if (Fog.Orthographic != 0)
		{
			const float3 nearPoint = Unproject(input.Ndc, 1.0);
			eye = nearPoint - Fog.ViewForward * dot(nearPoint - Fog.CameraPosition, Fog.ViewForward);
		}
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): a mirror view fogs its sky from its glass on.
		if (View.ReflectionView != 0)
			radiance = ApplyFog(radiance, EvaluateSkyFogFrom(direction, eye, GetMirrorSkyFogStart(direction, eye, View.ClipPlane)));
		else
			radiance = ApplyFog(radiance, EvaluateSkyFog(direction, eye));
	}
	return float4(radiance, 1.0);
}
