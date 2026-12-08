// DepthOfField (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3F; Renderer/DepthOfFieldPass.h): a camera lens's depth
// of field over the resolved HDR image, in three steps, each pixel's signed blur radius from its depth (SignedCoc, the thin
// lens Shared/DepthOfFieldConstants.h folds):
//   - CSPrefilter: SceneColor at half resolution, each texel the mean of its 2 x 2 pixels, with the nearest of their radii
//     (the most negative), into the prefiltered image (u0);
//   - CSGather: over a disc of TapCount taps (a golden-angle spiral) of the prefiltered image, each tap the texel nearest its
//     position (so no tap blends a sharp texel's radius with a blurred one's), the far field (the texel's own far radius,
//     from the far taps that reach it; alpha the texel's radius) into u0 and the near field (the largest radius, from the near
//     taps that reach the texel, each weighted as its blur spreads it, and their coverage as alpha) into u1;
//   - CSComposite: at full resolution, SceneColor blended towards the far field from a radius of 1 pixel to 2, the far field
//     upsampled from the four texels around the pixel weighted bilinearly and by how blurred each texel is (a texel in focus,
//     an edge of something sharp, gives none, so a sharp foreground keeps no halo of its own colour), then the near field over
//     it by its coverage, into the composite (u0), which the pass copies back into SceneColor.
// A pixel in focus with no near blur over it keeps its SceneColor exactly. No temporal state: a render's result depends only
// on its inputs.

#include "Shared/DepthOfFieldConstants.h"

[[vk::push_constant]] ConstantBuffer<DepthOfFieldConstants> Constants;
// CSPrefilter and CSComposite: SceneColor; CSGather: the prefiltered image.
Texture2D<float4> Source : register(t0, space0);
// CSPrefilter and CSComposite: SceneDepth (reverse-Z).
Texture2D<float> SceneDepth : register(t1, space0);
// CSComposite: the gather's far and near fields.
Texture2D<float4> FarField : register(t2, space0);
Texture2D<float4> NearField : register(t3, space0);
SamplerState LinearClamp : register(s0, space0);
[vk::image_format("rgba16f")]
RWTexture2D<float4> Output : register(u0, space0);
// CSGather: the near field.
[vk::image_format("rgba16f")]
RWTexture2D<float4> NearOutput : register(u1, space0);

// The largest finite binary16 value: a radiance outside it (or NaN, made 0) is clamped, so no tap spreads Inf or NaN.
static const float MaxRadiance = 65504.0;
// The golden angle in radians: consecutive spiral taps turn by it, spreading any count evenly over the disc.
static const float GoldenAngle = 2.39996323;

// The signed blur radius in full-resolution pixels of a pixel of reverse-Z depth `depth`: negative nearer than the focus,
// positive farther, CocScale at infinity (depth 0, the sky).
float SignedCoc(float depth)
{
	const float coc = Constants.CocScale * (1.0 - Constants.FocusDistance * depth / Constants.Near);
	return clamp(coc, -Constants.MaxRadius, Constants.MaxRadius);
}

float3 FiniteRadiance(float3 radiance)
{
	return clamp(select(isnan(radiance), float3(0.0), radiance), 0.0, MaxRadiance);
}

// The prefiltered texel nearest `position` (half-resolution texels), clamped to the image.
float4 LoadNearest(float2 position)
{
	const int2 texel = clamp(int2(floor(position + 0.5)), int2(0), int2(Constants.HalfSize) - 1);
	return Source.Load(int3(texel, 0));
}

// Tap `index` of `count` on the unit disc: a golden-angle spiral with equal area per tap.
float2 DiscTap(uint index, uint count)
{
	const float radius = sqrt((float(index) + 0.5) / float(count));
	const float angle = float(index) * GoldenAngle;
	return radius * float2(cos(angle), sin(angle));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSPrefilter(uint3 threadID : SV_DispatchThreadID)
{
	const uint2 texel = threadID.xy;
	if (any(texel >= Constants.HalfSize))
		return;
	float3 colour = float3(0.0);
	float coc = Constants.MaxRadius;
	for (uint index = 0; index < 4; ++index)
	{
		const uint2 pixel = min(texel * 2 + uint2(index & 1, index >> 1), Constants.ImageSize - 1);
		colour += FiniteRadiance(Source.Load(int3(pixel, 0)).rgb);
		coc = min(coc, SignedCoc(SceneDepth.Load(int3(pixel, 0))));
	}
	Output[texel] = float4(colour * 0.25, coc);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSGather(uint3 threadID : SV_DispatchThreadID)
{
	const uint2 texel = threadID.xy;
	if (any(texel >= Constants.HalfSize))
		return;
	const float4 centre = Source.Load(int3(texel, 0));
	// Radii in half-resolution pixels.
	const float maxRadius = Constants.MaxRadius * 0.5;
	const float farRadius = max(centre.a, 0.0) * 0.5;
	float3 farSum = centre.rgb;
	float farWeight = 1.0;
	float3 nearSum = float3(0.0);
	float nearWeight = 0.0;
	for (uint index = 0; index < Constants.TapCount; ++index)
	{
		const float2 disc = DiscTap(index, Constants.TapCount);
		if (farRadius > 0.5)
		{
			// A far tap counts as far as its own blur reaches: a sharper tap does not smear into a blurred texel.
			const float2 offset = disc * farRadius;
			const float4 tap = LoadNearest(float2(texel) + offset);
			const float weight = saturate(max(tap.a, 0.0) * 0.5 - length(offset) + 0.5);
			farSum += tap.rgb * weight;
			farWeight += weight;
		}
		// A near tap whose blur reaches the texel spreads over its blur's area: its weight is 1 over that area (in units of the
		// disc's area per tap, below), so a uniform near field covers fully whatever its radius.
		const float2 offset = disc * maxRadius;
		const float4 tap = LoadNearest(float2(texel) + offset);
		const float reach = max(-tap.a, 0.0) * 0.5;
		const float cover = saturate(reach - length(offset) + 0.5) * saturate(reach - 0.5);
		const float weight = cover / max(reach * reach, 1.0);
		nearSum += tap.rgb * weight;
		nearWeight += weight;
	}
	const float coverage = saturate(nearWeight * maxRadius * maxRadius / float(Constants.TapCount));
	Output[texel] = float4(farSum / farWeight, centre.a);
	NearOutput[texel] = float4(nearWeight > 0.0 ? nearSum / nearWeight : float3(0.0), coverage);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void CSComposite(uint3 threadID : SV_DispatchThreadID)
{
	const uint2 pixel = threadID.xy;
	if (any(pixel >= Constants.ImageSize))
		return;
	const float4 scene = Source.Load(int3(pixel, 0));
	const float coc = SignedCoc(SceneDepth.Load(int3(pixel, 0)));
	const float2 uv = (float2(pixel) + 0.5) * Constants.InverseImageSize;
	float3 colour = scene.rgb;
	const float farMix = saturate(coc - 1.0);
	if (farMix > 0.0)
	{
		// The four far-field texels around the pixel, weighted bilinearly and by their own blur (alpha, the texel's radius).
		const float2 position = float2(pixel) * 0.5 - 0.25;
		const float2 base = floor(position);
		const float2 fraction = position - base;
		float3 far = float3(0.0);
		float weight = 0.0;
		for (uint index = 0; index < 4; ++index)
		{
			const uint2 corner = uint2(index & 1, index >> 1);
			const int2 texel = clamp(int2(base) + int2(corner), int2(0), int2(Constants.HalfSize) - 1);
			const float4 field = FarField.Load(int3(texel, 0));
			const float2 bilinear = select(corner == uint2(1, 1), fraction, 1.0 - fraction);
			const float tapWeight = bilinear.x * bilinear.y * saturate(field.a - 1.0);
			far += field.rgb * tapWeight;
			weight += tapWeight;
		}
		if (weight > 0.0)
			colour = lerp(colour, far / weight, farMix);
	}
	const float4 nearField = NearField.SampleLevel(LinearClamp, uv, 0.0);
	if (nearField.a > 0.0)
		colour = lerp(colour, nearField.rgb, nearField.a);
	Output[pixel] = float4(colour, scene.a);
}
