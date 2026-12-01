// UiMask: the coverage of M58's masked UI pipelines (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F), which
// the Quad program's VSMasked and PSLdrMasked and the Text program's VSMasked and PSMasked include after declaring
// UiMask (UiMaskConstants), UiMaskImage and UiMaskSampler. A record's mask and clip coordinates are affine rows of the
// vertex's batch-space position (Shared/UiMaskConstants.h); the fragment's coverage is the shape's times the clip's:
//   - Rectangle: each axis's distance to the unit square's nearer edge over the coordinate's change across one pixel (the
//     length of its screen-space gradient), plus a half, saturated: 1 from half a pixel inside the edge, 0 from half a
//     pixel outside, the two axes multiplied;
//   - Ellipse: the inscribed ellipse's implicit function f = |2 m - 1|^2 - 1 over the length of its gradient, likewise;
//   - Image: the image's alpha at the coordinate's place in ImageRect, sampled bilinearly, times the rectangle's coverage;
//   - None: 1.
// The clip is 1 where the canvas coordinate lies in ClipRect ([x0, x1) x [y0, y1)), else 0. A coverage of 1 multiplies
// exactly, so inside its mask a masked pipeline draws its unmasked twin's bytes. The derivatives are taken before any
// branch, in uniform control flow.

#pragma once

#include "Shared/UiMaskConstants.h"

// The smallest gradient length a distance divides by, so a degenerate coordinate (a zero-area mask) gives no coverage.
static const float UiMaskMinGradient = 1.0e-20;

// The rectangle's coverage at the unit-square coordinate `mask` whose screen-space derivatives are `alongX` and `alongY`.
float GetUiMaskRectangleCoverage(float2 mask, float2 alongX, float2 alongY)
{
	const float2 distance = min(mask, 1.0 - mask);
	const float2 gradient = max(sqrt(alongX * alongX + alongY * alongY), UiMaskMinGradient);
	const float2 coverage = saturate(distance / gradient + 0.5);
	return coverage.x * coverage.y;
}

// The inscribed ellipse's coverage at `mask` (as GetUiMaskRectangleCoverage).
float GetUiMaskEllipseCoverage(float2 mask, float2 alongX, float2 alongY)
{
	const float2 centred = 2.0 * mask - 1.0;
	const float implicit = dot(centred, centred) - 1.0;
	// d f / d screen = 2 centred . (2 d mask / d screen)
	const float2 gradient = float2(dot(centred, alongX), dot(centred, alongY)) * 4.0;
	return saturate(-implicit / max(length(gradient), UiMaskMinGradient) + 0.5);
}

// The coverage of the record's mask and clip at the mask coordinate `mask` and the canvas coordinate `canvas`.
float GetUiMaskCoverage(float2 mask, float2 canvas)
{
	const float2 alongX = ddx(mask);
	const float2 alongY = ddy(mask);
	const float rectangle = GetUiMaskRectangleCoverage(mask, alongX, alongY);
	const float ellipse = GetUiMaskEllipseCoverage(mask, alongX, alongY);
	const float2 imageCoordinate = lerp(UiMask.ImageRect.xy, UiMask.ImageRect.zw, mask);
	const float image = UiMaskImage.SampleLevel(UiMaskSampler, imageCoordinate, 0.0).a;
	float shape = 1.0;
	if (UiMask.Shape == UiMaskShapeRectangle)
		shape = rectangle;
	else if (UiMask.Shape == UiMaskShapeEllipse)
		shape = ellipse;
	else if (UiMask.Shape == UiMaskShapeImage)
		shape = rectangle * image;
	const bool clipped = all(canvas >= UiMask.ClipRect.xy) && all(canvas < UiMask.ClipRect.zw);
	return clipped ? shape : 0.0;
}

// The mask and canvas coordinates of a vertex at the batch-space position `position`.
float4 GetUiMaskCoordinates(float3 position)
{
	const float4 point = float4(position, 1.0);
	return float4(dot(UiMask.MaskX, point), dot(UiMask.MaskY, point), dot(UiMask.CanvasX, point), dot(UiMask.CanvasY, point));
}
