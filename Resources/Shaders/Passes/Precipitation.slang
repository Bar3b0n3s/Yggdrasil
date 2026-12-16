// Precipitation: the Precipitation pass's rain and snow round the camera and the rain's splashes (M61,
// Docs/Decisions/0082-m61-weather.md decision 3D; Renderer/PrecipitationPass.h, Renderer/Weather.h; Architecture §8.3
// "Weather"), drawn in the Sprites stage after the particles into SceneColor with SceneDepth tested and not written. Set 0 is
// the mesh forward passes' per-view set, which the program declares whole (the items it does not read included), so its
// pipelines take the forward view layout; the drops are a pure function of the view's WeatherConstants (b10), its
// occlusion map (t28) and the instance's index, so two captures at one time draw the same bytes. No vertex buffer: each
// instance is one drop or one splash (SV_VulkanInstanceID, gl_InstanceIndex: every draw's first instance and vertex offset
// are 0, so no draw parameter is needed), its four corners from SV_VulkanVertexID (an index buffer of two triangles).
//   - A drop: its base point hashed from (Seed, index) in [0, 2 Area)^3, at BoxMin + mod(base + FallOffset - CameraFold,
//     2 Area) (world-anchored: a camera's move never moves it); hidden (its corners collapsed off the clip volume) when the
//     occlusion map holds a surface above it (its depth along the fall above the map's by more than OcclusionBias, inside the
//     map), or below the view's Ocean's base. Rain: a streak of DropLength by DropWidth along its velocity (the fall, tilted
//     by the wind's gust at the drop: Common/Wind.slang's along speed less the steady Strength) facing the camera; Snow: a
//     camera-facing disc of DropWidth swaying about its line (WeatherSnowSwayFrequency, its own phase).
//   - A splash (Rain with Splashes): slot i's point hashed from (Seed, i, its cycle) over the drops' box's horizontal extent
//     at its mid-height (world-anchored as the drops are), its fall line's texel of the occlusion map, its point the map's top
//     there (OcclusionInverseViewProjection of the texel's depth); none where the map is empty (depth 0), without it, or
//     below the view's Ocean's base (correction 8: rain on the sea makes no splash). A crown of SplashSize standing on the
//     point, facing the camera, growing and fading over its slot of WeatherSplashSlotSeconds, offset by its own phase.
//   - Lit at each corner through Common/ParticleLighting.slang with a fixed anisotropy (Rain 0.6, Snow 0.2), times Color's
//     RGB, its alpha Color's times the shape's; fogged per fragment as an Alpha particle (Common/Fog.slang; M64: by the view's
//     volumetric fog in front of it where the view has one, the forward set's t29).
//   - PSVelocity: the drop's motion from its previous position (less PreviousFallDelta, the snow's sway at
//     PreviousSwayPhase) through PreviousViewProjection, where the shape's own alpha is at least ParticleVelocityAlpha (its
//     core, whatever Color's opacity: a faint streak still writes its motion, or TAA would ghost it) and Color's alpha is
//     above 0 (the PrecipitationVelocity pipeline, recorded with TAA; its vertices skip the lighting).

#include "Shared/DrawConstants.h"
#include "Shared/EnvironmentConstants.h"
#include "Shared/FogConstants.h"
#include "Shared/InstanceRecord.h"
#include "Shared/LightClusterConstants.h"
#include "Shared/ParticleVertex.h"
#include "Shared/PlanarReflectionConstants.h"
#include "Shared/ProbeConstants.h"
#include "Shared/ShaderLight.h"
#include "Shared/ShadowConstants.h"
#include "Shared/ViewConstants.h"
#include "Shared/WeatherConstants.h"
#include "Common/Shadows.slang"
#include "Common/Wind.slang"

import Common.Brdf;
import Common.Environment;
import Common.Lighting;
import Common.Motion;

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
ConstantBuffer<FogConstants> Fog : register(b5, space0);
ConstantBuffer<PlanarReflectionConstants> PlanarReflection : register(b7, space0); // unread
Texture2D<float4> PlanarReflections0 : register(t17, space0);                      // unread
Texture2D<float4> PlanarReflections1 : register(t18, space0);                      // unread
Texture2D<float4> PlanarReflections2 : register(t19, space0);                      // unread
Texture2D<float4> PlanarReflections3 : register(t20, space0);                      // unread
StructuredBuffer<InstanceRecord> StaticInstances : register(t21, space0);          // unread
StructuredBuffer<InstanceIndex> InstanceIndices : register(t22, space0);           // unread
ConstantBuffer<WeatherConstants> Weather : register(b10, space0);
Texture2D<float> PrecipitationOcclusion : register(t28, space0);
// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): the view's integrated volumetric fog, which Common/Fog.slang
// samples (FOG_VOLUME): the pipeline set's neutral volume in a view without one.
Texture3D<float4> FogVolume : register(t29, space0);
#define FOG_VOLUME 1
SamplerState LinearClamp : register(s0, space0);
SamplerComparisonState ShadowCompare : register(s1, space0);
SamplerState AnisoWrap : register(s2, space0); // unread
[[vk::push_constant]] ConstantBuffer<PrecipitationDrawConstants> Draw;
// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the view's clustered decals (b9, t23 to t27, s3), the mesh
// draws' items of the forward set the precipitation shares (the declaring rule, ADR 0060's phase 11 ledger), unread: the
// drops take no decal.
#include "Common/Decals.slang"

#include "Common/Probes.slang"
#include "Common/Fog.slang"
#include "Common/ParticleLighting.slang"

// The anisotropies of the drops' and splashes' light (decision 3D).
static const float RainAnisotropy = 0.6;
static const float SnowAnisotropy = 0.2;
// The snow's sway about its line, metres.
static const float SnowSwayAmplitude = 0.15;
// The corners of a quad, in [-1, 1]^2: SV_VulkanVertexID 0 to 3 (the index buffer's two triangles 0, 1, 2 and 2, 1, 3).
static const float2 Corners[4] = { float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0), float2(1.0, 1.0) };
// Where a hidden instance's corners go: one point outside the clip volume, so its triangles cover nothing.
static const float4 HiddenPosition = float4(2.0, 2.0, 2.0, 1.0);

// PCG's hash of `value` (M. O'Neill's permuted congruential generator, one step and its output permutation).
uint HashUint(uint value)
{
	const uint state = value * 747796405u + 2891336453u;
	const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

// The top 24 bits of `hash` as a number in [0, 1).
float HashUnit(uint hash)
{
	return float(hash >> 8u) * (1.0 / 16777216.0);
}

// `value` modulo `period`, in [0, period).
float3 WrapPeriod(float3 value, float period)
{
	const float3 wrapped = value - period * floor(value / period);
	return min(wrapped, float3(period * 0.99999994));
}

// The occlusion map's verdict at world point `position`: whether a surface the map holds lies above it along the fall
// (beyond the map, or without it, nothing does).
bool IsOccluded(float3 position)
{
	if ((Weather.Flags & WeatherFlagOcclusion) == 0)
		return false;
	const float4 clip = mul(Weather.OcclusionViewProjection, float4(position, 1.0));
	const float2 uv = float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5);
	if (any(uv < 0.0) || any(uv >= 1.0))
		return false;
	uint width;
	uint height;
	PrecipitationOcclusion.GetDimensions(width, height);
	const float occluder = PrecipitationOcclusion.Load(int3(int2(uv * float2(width, height)), 0));
	return occluder > clip.z + Weather.OcclusionBias;
}

struct VertexOutput
{
	float4 Position : SV_Position;
	float4 Color : COLOR0;
	float2 Corner : TEXCOORD0; // the quad's corner, [-1, 1]^2
	float4 CurrentClip : TEXCOORD1;
	float4 PreviousClip : TEXCOORD2;
	float3 WorldPosition : TEXCOORD3;
	nointerpolation uint Shape : TEXCOORD4; // 0 a streak, 1 a disc, 2 a crown
};

// The camera-facing right axis of a quad at `position` whose up axis is `up` (unit).
float3 GetFacingRight(float3 position, float3 up)
{
	const float3 toEye = View.CameraPosition - position;
	float3 right = cross(up, toEye);
	const float length2 = dot(right, right);
	if (!(length2 > 1e-12))
		right = cross(up, abs(up.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0));
	return normalize(right);
}

// The output of a hidden instance.
VertexOutput HiddenVertex()
{
	VertexOutput output = (VertexOutput)0;
	output.Position = HiddenPosition;
	output.CurrentClip = HiddenPosition;
	output.PreviousClip = HiddenPosition;
	return output;
}

// A drop's corner `corner` of instance `index`.
VertexOutput DropVertex(uint index, float2 corner)
{
	const float period = 2.0 * Weather.Area;
	const uint hash = HashUint(Weather.Seed ^ HashUint(index));
	const float3 base = float3(HashUnit(hash), HashUnit(HashUint(hash + 1u)), HashUnit(HashUint(hash + 2u))) * period;
	const float sway = HashUnit(HashUint(hash + 3u));
	float3 centre = Weather.BoxMin + WrapPeriod(base + Weather.FallOffset - Weather.CameraFold, period);
	if (IsOccluded(centre) || ((Weather.Flags & WeatherFlagOcean) != 0 && centre.y < Weather.OceanHeight))
		return HiddenVertex();
	const bool snow = Weather.Precipitation == 2u;
	float3 previousCentre = centre - Weather.PreviousFallDelta;
	float3 up;
	float halfLength;
	float halfWidth = 0.5 * Weather.DropWidth;
	if (snow)
	{
		// The sway, about the drop's line: a circle of SnowSwayAmplitude in the horizontal plane.
		const float angle = 6.28318530718 * (Weather.SwayPhase + sway);
		const float previousAngle = 6.28318530718 * (Weather.PreviousSwayPhase + sway);
		centre += SnowSwayAmplitude * float3(cos(angle), 0.0, sin(angle));
		previousCentre += SnowSwayAmplitude * float3(cos(previousAngle), 0.0, sin(previousAngle));
		up = normalize(cross(View.CameraPosition - centre, GetFacingRight(centre, float3(0.0, 1.0, 0.0))));
		halfLength = halfWidth;
	}
	else
	{
		// The gust tilts the streak along the wind (the steady part is the fall direction's own slant). M68: the drop's
		// render-space coordinates plus the anchor's (Common/Wind.slang).
		const float2 direction = Wind.Direction;
		const float along = Wind.OriginAlong + dot(centre.xz, direction) * Wind.InverseGustWavelength;
		const float across = Wind.OriginAcross + dot(centre.xz, float2(-direction.y, direction.x)) * Wind.InverseGustWavelength;
		const float gust = Wind.GustStrength * WindGust(Wind.GustPhase - along + Wind.Turbulence * WindGust(across * 0.5));
		const float3 velocity = Weather.FallDirection * Weather.FallSpeed + float3(direction.x, 0.0, direction.y) * gust;
		up = dot(velocity, velocity) > 1e-12 ? -normalize(velocity) : -Weather.FallDirection;
		halfLength = 0.5 * Weather.DropLength + halfWidth;
	}
	const float3 right = GetFacingRight(centre, up);
	const float3 offset = right * (corner.x * halfWidth) + up * (corner.y * halfLength);
	VertexOutput output;
	output.WorldPosition = centre + offset;
	output.Position = mul(View.ViewProjection, float4(output.WorldPosition, 1.0));
	output.CurrentClip = output.Position;
	output.PreviousClip = mul(View.PreviousViewProjection, float4(previousCentre + offset, 1.0));
	output.Corner = corner;
	output.Shape = snow ? 1u : 0u;
	output.Color = float4(Weather.Color.rgb, Weather.Color.a);
	if (Draw.Velocity == 0u)
		output.Color.rgb *= ShadeParticleLight(output.WorldPosition, output.Position, snow ? SnowAnisotropy : RainAnisotropy);
	return output;
}

// A splash's corner `corner` of slot `index`.
VertexOutput SplashVertex(uint index, float2 corner)
{
	if ((Weather.Flags & WeatherFlagOcclusion) == 0)
		return HiddenVertex();
	const uint slot = HashUint(Weather.Seed ^ HashUint(index ^ 0x9E3779B9u));
	const float offset = HashUnit(slot);
	const float phase = Weather.SplashPhase + offset;
	const uint cycle = Weather.SplashCycle + (phase >= 1.0 ? 1u : 0u);
	const float age = frac(phase);
	const uint hash = HashUint(slot ^ HashUint(cycle));
	// The W61.2 review's finding 1: a point of the drops' box (world-anchored, its horizontal extent at mid-height), whose
	// fall line meets the map at its texel; the box lies inside the map at any slant (Renderer/Weather.h).
	const float period = 2.0 * Weather.Area;
	const float2 base = float2(HashUnit(hash), HashUnit(HashUint(hash + 1u))) * period;
	const float2 anchored = base - float2(Weather.CameraFold.x, Weather.CameraFold.z);
	const float2 wrapped = min(anchored - period * floor(anchored / period), float2(period * 0.99999994));
	const float3 boxPoint = float3(Weather.BoxMin.x + wrapped.x, Weather.BoxMin.y + Weather.Area, Weather.BoxMin.z + wrapped.y);
	const float4 boxClip = mul(Weather.OcclusionViewProjection, float4(boxPoint, 1.0));
	const float2 uv = float2(boxClip.x * 0.5 + 0.5, 0.5 - boxClip.y * 0.5);
	if (any(uv < 0.0) || any(uv >= 1.0))
		return HiddenVertex();
	uint width;
	uint height;
	PrecipitationOcclusion.GetDimensions(width, height);
	const int2 texel = int2(uv * float2(width, height));
	const float depth = PrecipitationOcclusion.Load(int3(texel, 0));
	if (!(depth > 0.0))
		return HiddenVertex();
	const float2 texelUv = (float2(texel) + 0.5) / float2(width, height);
	const float4 point = mul(Weather.OcclusionInverseViewProjection, float4(texelUv.x * 2.0 - 1.0, 1.0 - texelUv.y * 2.0, depth, 1.0));
	const float3 ground = point.xyz / point.w;
	// The W61.2 review's finding 3: as the drops, no splash below the view's Ocean's base (on the seabed under the sea).
	if ((Weather.Flags & WeatherFlagOcean) != 0 && ground.y < Weather.OceanHeight)
		return HiddenVertex();
	const float size = Weather.SplashSize * (0.4 + 0.6 * age);
	const float3 up = float3(0.0, 1.0, 0.0);
	const float3 right = GetFacingRight(ground, up);
	VertexOutput output;
	output.WorldPosition = ground + right * (corner.x * size) + up * ((corner.y * 0.5 + 0.5) * size);
	output.Position = mul(View.ViewProjection, float4(output.WorldPosition, 1.0));
	output.CurrentClip = output.Position;
	output.PreviousClip = mul(View.PreviousViewProjection, float4(output.WorldPosition, 1.0));
	output.Corner = corner;
	output.Shape = 2u;
	output.Color = float4(Weather.Color.rgb, Weather.Color.a * (1.0 - age));
	if (Draw.Velocity == 0u)
		output.Color.rgb *= ShadeParticleLight(output.WorldPosition, output.Position, RainAnisotropy);
	return output;
}

[shader("vertex")]
VertexOutput VSMain(uint vertexId : SV_VulkanVertexID, uint instanceId : SV_VulkanInstanceID)
{
	const float2 corner = Corners[vertexId & 3u];
	return Draw.Splashes != 0u ? SplashVertex(instanceId, corner) : DropVertex(instanceId, corner);
}

// The shape's alpha at the quad's corner coordinates: a streak fading across its width and toward its ends, a soft disc, or
// a crown (an upper half ring).
float GetShapeAlpha(float2 corner, uint shape)
{
	if (shape == 0u)
		return (1.0 - corner.x * corner.x) * (1.0 - smoothstep(0.6, 1.0, abs(corner.y)));
	const float radius = length(shape == 1u ? corner : float2(corner.x, corner.y * 0.5 + 0.5));
	if (shape == 1u)
		return 1.0 - smoothstep(0.5, 1.0, radius);
	return smoothstep(0.55, 0.75, radius) * (1.0 - smoothstep(0.85, 1.0, radius));
}

struct ColorOutput
{
	float4 Color : SV_Target0;
};

[shader("fragment")]
ColorOutput PSColor(VertexOutput input)
{
	ColorOutput output;
	output.Color = float4(input.Color.rgb, input.Color.a * GetShapeAlpha(input.Corner, input.Shape));
	if (Fog.Enabled != 0)
		output.Color.rgb = ApplyFog(output.Color.rgb, EvaluateViewFog(input.WorldPosition, View.ReflectionView != 0, View.ClipPlane));
	return output;
}

struct VelocityOutput
{
	float2 Velocity : SV_Target0;
	uint Coverage : SV_Coverage;
};

[shader("fragment")]
VelocityOutput PSVelocity(VertexOutput input)
{
	VelocityOutput output;
	output.Velocity = ComputeMotionVector(input.CurrentClip, input.PreviousClip, View.ViewportSize);
	output.Coverage = input.Color.a > 0.0 && GetShapeAlpha(input.Corner, input.Shape) >= ParticleVelocityAlpha ? 0xffffffffu : 0u;
	return output;
}
