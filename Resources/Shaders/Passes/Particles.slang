// Particles: the Particles pass's program (Renderer/ParticlePass.h; M33, Docs/Decisions/0048-m33-particle-look.md decisions 4
// to 6), the snapshot's particles as textured quads in world space after the sprites and the 2D lights. Each vertex
// (Shared/ParticleVertex.h) is transformed by the view's ViewProjection (ViewConstants, b0: jittered with TAA, the camera's
// Projection * View without), and its previous-render position by PreviousViewProjection for the motion. SceneDepth is a
// texture here (t1), not an attachment (§8.3 keeps it in DepthWrite and never attaches it read-only), so the fragment does
// the depth test itself: it covers nothing (a zero SV_Coverage, as Scene.slang's Mask path: a discard needs the
// shaderDemoteToHelperInvocation feature the device does not enable) where its depth is below the scene's (reverse-Z
// GreaterOrEqual, the test the QuadBatcher's pipelines made in hardware on the same SV_Position.z).
//   - The particle's alpha: the texel (the frame's, mixed toward the next frame's by Params.x for a blended flipbook) times
//     the vertex colour, its alpha times the soft fade: with Params.y (the inverse soft distance) above 0,
//     saturate((scene view depth - particle view depth) * Params.y), both linear view depths by §8.3's mappings
//     (perspective Near / depth, orthographic Far - depth (Far - Near)); 1 without, or over the cleared far plane.
//   - PSColor writes the shaded colour into SceneColor (the ParticlesAlpha pipeline blends it), and PSAdditive the same
//     colour for the ParticlesAdditive pipeline.
//   - Fog (M32's fog at M33's merge, Docs/Decisions/0048-m33-particle-look.md decision 10; Common/Fog.slang): with the view's
//     fog enabled (Fog, b1), PSColor blends the shaded colour toward the fog's colour by the fog's amount at the fragment's
//     world position and PSAdditive fades it by that amount (an additive particle's fog colour would otherwise be added
//     twice), alpha unchanged either way, as M32's quads were fogged; a view without fog runs none of it.
//   - PSVelocity writes the fragment's motion (Common/Motion.slang's ComputeMotionVector of its current and previous clip
//     positions) into SceneVelocity where the particle's alpha is at least ParticleVelocityAlpha, covering nothing elsewhere
//     (the ParticlesVelocity pipeline, recorded with TAA). Fog changes no alpha, so it moves no motion.
// Textures are sampled at their first mip level (no mips), as the QuadBatcher samples them, so a particle without a look
// shades exactly as M26's quads did.
// M61 (Docs/Decisions/0082-m61-weather.md decision 3C): the PARTICLE_LIT permutation, the ParticlesAlphaLit and
// ParticlesAdditiveLit pipelines' (a ParticleLook with Lighting Lit). Its set 0 is the mesh forward passes' per-view set,
// declared whole (the items it does not read included), so the pipelines take the forward view layout, and its set 1 the
// particle's texture, sampler and SceneDepth; VSLit is VSMain with the vertex colour times the light at the corner
// (Common/ParticleLighting.slang's ShadeParticleLight with the look's Anisotropy, the push constants' ParticleLitConstants).
// PSColor and PSAdditive are unchanged, so a lit run differs from an unlit one only in its vertex colour; the unlit
// permutation (PARTICLE_LIT 0) keeps today's set 0, and its VSLit is VSMain.
// M64 (Docs/Decisions/0086-m64-volumetric-light.md decisions 3D and 3E): in a view with a volumetric fog the fragments' fog is
// the volume's in front of them, folded with the analytic fog beyond it (Common/Fog.slang, FOG_VOLUME): the unlit set 0 binds
// the view's volume at t2 with LinearClamp at s1 (the particle's own sampler keeps s0), the lit permutation the forward set's
// t29. A view without a volume binds the pipeline set's neutral one, and its fragments run M32's arithmetic exactly.

#if !defined(PARTICLE_LIT)
	#define PARTICLE_LIT 0
#endif

#include "Shared/FogConstants.h"
#include "Shared/ParticleVertex.h"
#include "Shared/ViewConstants.h"

import Common.Motion;

#if PARTICLE_LIT
	#include "Shared/DrawConstants.h"
	#include "Shared/EnvironmentConstants.h"
	#include "Shared/InstanceRecord.h"
	#include "Shared/LightClusterConstants.h"
	#include "Shared/PlanarReflectionConstants.h"
	#include "Shared/ProbeConstants.h"
	#include "Shared/ShaderLight.h"
	#include "Shared/ShadowConstants.h"
	#include "Shared/WeatherConstants.h"
	#include "Common/Shadows.slang"
	#include "Common/Wind.slang"

import Common.Brdf;
import Common.Environment;
import Common.Lighting;

// Set 0: the mesh forward passes' per-view set (Renderer/Private/ForwardPipelines.h), declared whole.
ConstantBuffer<ViewConstants> View : register(b0, space0);
ConstantBuffer<ShadowConstants> Shadows : register(b1, space0);
ConstantBuffer<EnvironmentConstants> Env : register(b2, space0);
ConstantBuffer<LightClusterConstants> Clusters : register(b3, space0);
StructuredBuffer<ShaderLight> Lights : register(t0, space0);
Texture2DArray<float> ShadowMaps : register(t1, space0);
Texture2D<float> ShadowAtlas : register(t2, space0);
TextureCube<float4> EnvSpecular : register(t3, space0);             // unread
Texture2D<float2> DfgLut : register(t5, space0);                    // unread
Texture2D<float> AmbientOcclusion : register(t6, space0);           // unread
Texture2D<float> LinearViewDepth : register(t8, space0);            // unread
Texture2D<float2> SceneNormals : register(t9, space0);              // unread
StructuredBuffer<InstanceRecord> Instances : register(t10, space0); // the mesh draws' records, unread
StructuredBuffer<uint> LightClusterMasks : register(t11, space0);
TextureCubeArray<float> PointShadowMaps : register(t12, space0);
TextureCubeArray<float> PointShadowMapsHalf : register(t15, space0);
ConstantBuffer<ProbeConstants> Probes : register(b4, space0);
StructuredBuffer<float4> IrradianceProbes : register(t13, space0);
TextureCubeArray<float4> ReflectionProbeCubes : register(t14, space0);
Texture2D<float> DissolveNoise : register(t16, space0); // unread
// The view's fog (FogConstants, Shared/FogConstants.h): Enabled 0 in a view without fog.
ConstantBuffer<FogConstants> Fog : register(b5, space0);
ConstantBuffer<PlanarReflectionConstants> PlanarReflection : register(b7, space0); // unread
Texture2D<float4> PlanarReflections0 : register(t17, space0);                      // unread
Texture2D<float4> PlanarReflections1 : register(t18, space0);                      // unread
Texture2D<float4> PlanarReflections2 : register(t19, space0);                      // unread
Texture2D<float4> PlanarReflections3 : register(t20, space0);                      // unread
StructuredBuffer<InstanceRecord> StaticInstances : register(t21, space0);          // unread
StructuredBuffer<InstanceIndex> InstanceIndices : register(t22, space0);           // unread
ConstantBuffer<WeatherConstants> Weather : register(b10, space0);                  // unread
Texture2D<float> PrecipitationOcclusion : register(t28, space0);                   // unread
// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): the view's integrated volumetric fog, which Common/Fog.slang
// samples (FOG_VOLUME) for the fragments: the forward set's t29.
Texture3D<float4> FogVolume : register(t29, space0);
SamplerState LinearClamp : register(s0, space0);
SamplerComparisonState ShadowCompare : register(s1, space0);
SamplerState AnisoWrap : register(s2, space0); // unread
[[vk::push_constant]] ConstantBuffer<ParticleLitConstants> LitParticle;
// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the view's clustered decals (b9, t23 to t27, s3), the mesh
// draws' items of the forward set the lit permutation shares (the declaring rule, ADR 0060's phase 11 ledger), unread: a
// particle takes no decal.
	#include "Common/Decals.slang"

// Set 1: the particle's texture, its sampler and SceneDepth.
Texture2D<float4> ParticleTexture : register(t0, space1);
SamplerState ParticleSampler : register(s0, space1);
Texture2D<float> ParticleSceneDepth : register(t1, space1);

	#include "Common/Probes.slang"
	#include "Common/ParticleLighting.slang"
#else
ConstantBuffer<ViewConstants> View : register(b0, space0);
Texture2D<float4> ParticleTexture : register(t0, space0);
SamplerState ParticleSampler : register(s0, space0);
Texture2D<float> ParticleSceneDepth : register(t1, space0);
// The view's fog (FogConstants, Shared/FogConstants.h): Enabled 0 in a view without fog.
ConstantBuffer<FogConstants> Fog : register(b1, space0);
// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): the view's integrated volumetric fog, which Common/Fog.slang
// samples (FOG_VOLUME) with LinearClamp: the pipeline set's neutral volume in a view without one.
Texture3D<float4> FogVolume : register(t2, space0);
SamplerState LinearClamp : register(s1, space0);
#endif

#define FOG_VOLUME 1

#include "Common/ClipPlane.slang"
#include "Common/Fog.slang"

// ParticleVertex member by member (locations 0 to 4).
struct VertexInput
{
	float3 Position : POSITION;
	float3 PreviousPosition : TEXCOORD0;
	float4 Color : COLOR0;
	float4 TexCoords : TEXCOORD1;
	float2 Params : TEXCOORD2;
};

struct VertexOutput
{
	float4 Position : SV_Position;
	// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the signed distance to ViewConstants::ClipPlane, which
	// clips a mirror view's particles at its glass; 1 in every other view.
	float ClipDistance : SV_ClipDistance0;
	float4 Color : COLOR0;
	float4 TexCoords : TEXCOORD0;
	float2 Params : TEXCOORD1;
	float4 CurrentClip : TEXCOORD2;
	float4 PreviousClip : TEXCOORD3;
	float3 WorldPosition : TEXCOORD4;
};

[shader("vertex")]
VertexOutput VSMain(VertexInput input)
{
	VertexOutput output;
	output.Position = mul(View.ViewProjection, float4(input.Position, 1.0));
	output.ClipDistance = GetClipDistance(View.ClipPlane, float4(input.Position, 1.0));
	output.Color = input.Color;
	output.TexCoords = input.TexCoords;
	output.Params = input.Params;
	output.CurrentClip = output.Position;
	output.PreviousClip = mul(View.PreviousViewProjection, float4(input.PreviousPosition, 1.0));
	output.WorldPosition = input.Position;
	return output;
}

// M61 (decision 3C): VSMain with, in the PARTICLE_LIT permutation, the vertex colour times the light at the corner.
[shader("vertex")]
VertexOutput VSLit(VertexInput input)
{
	VertexOutput output = VSMain(input);
#if PARTICLE_LIT
	output.Color.rgb *= ShadeParticleLight(input.Position, output.Position, LitParticle.Anisotropy);
#endif
	return output;
}

// The linear view depth of reverse-Z `depth` (§8.3).
float GetViewDepth(float depth)
{
	return View.ProjectionKind == ProjectionKindOrthographic ? View.Far - depth * (View.Far - View.Near) : View.Near / depth;
}

// What both entries shade: the particle's colour with its faded alpha, and whether the scene's depth at the fragment's pixel
// hides it.
struct ParticleShade
{
	float4 Color;
	bool Hidden;
};

ParticleShade ShadeParticle(VertexOutput input)
{
	const float sceneDepth = ParticleSceneDepth.Load(int3(int2(input.Position.xy), 0));
	float4 texel = ParticleTexture.SampleLevel(ParticleSampler, input.TexCoords.xy, 0.0);
	if (input.Params.x > 0.0)
		texel = lerp(texel, ParticleTexture.SampleLevel(ParticleSampler, input.TexCoords.zw, 0.0), input.Params.x);
	ParticleShade shade;
	shade.Color = texel * input.Color;
	// The cleared far plane (depth 0) is no surface to fade against.
	if (input.Params.y > 0.0 && sceneDepth > 0.0)
		shade.Color.a *= saturate((GetViewDepth(sceneDepth) - GetViewDepth(input.Position.z)) * input.Params.y);
	shade.Hidden = !(input.Position.z >= sceneDepth);
	return shade;
}

struct ColorOutput
{
	float4 Color : SV_Target0;
	uint Coverage : SV_Coverage;
};

// The shaded colour behind the view's fog: blended toward the fog's colour, or for an additive particle faded by its amount.
ColorOutput ShadeParticleColor(VertexOutput input, bool additive)
{
	const ParticleShade shade = ShadeParticle(input);
	ColorOutput output;
	output.Color = shade.Color;
	if (Fog.Enabled != 0)
	{
		const float4 fog = EvaluateViewFog(input.WorldPosition, View.ReflectionView != 0, View.ClipPlane);
		output.Color.rgb = additive ? ApplyFogAdditive(shade.Color.rgb, fog) : ApplyFog(shade.Color.rgb, fog);
	}
	output.Coverage = shade.Hidden ? 0u : 0xffffffffu;
	return output;
}

[shader("fragment")]
ColorOutput PSColor(VertexOutput input)
{
	return ShadeParticleColor(input, false);
}

[shader("fragment")]
ColorOutput PSAdditive(VertexOutput input)
{
	return ShadeParticleColor(input, true);
}

struct VelocityOutput
{
	float2 Velocity : SV_Target0;
	uint Coverage : SV_Coverage;
};

[shader("fragment")]
VelocityOutput PSVelocity(VertexOutput input)
{
	const ParticleShade shade = ShadeParticle(input);
	VelocityOutput output;
	output.Velocity = ComputeMotionVector(input.CurrentClip, input.PreviousClip, View.ViewportSize);
	output.Coverage = shade.Hidden || !(shade.Color.a >= ParticleVelocityAlpha) ? 0u : 0xffffffffu;
	return output;
}
