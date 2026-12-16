// The wind's displacement of a mesh vertex (M46, Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3G):
// the one function every vertex entry that draws meshes calls for an instance with DrawFlagWind (Scene.slang's VSMain,
// VSPrepass, VSPicking and VSOverdraw, Shadow.slang's VSMain and Selection.slang's VSMain), in render space (M68,
// Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3H: relative to the snapshot's Origin, the space the World
// product and the record's rebase give) after the World product and before the view-projection product. Included by those
// programs, it declares the view's WindConstants at b8 of set 0 (Shared/WindConstants.h).
// Bit-identical positions: every product and sum is written once here with SPIR-V's NoContraction (as Scene.slang's
// MultiplyExact), and the other operations are frac, abs, min, max and conversions, all exact; no division, no square root
// and no transcendental function (the bend's sine and cosine are series in the angle's square). So every pipeline computes
// the same bits, the forward pass's GreaterOrEqual test keeps exactly the prepass's surface, and the selection mask's depth
// test agrees with it. A draw without DrawFlagWind never calls it, so it runs exactly the arithmetic it ran before M46.
// The displacement, from the vertex's render-space position p, its entity's origin o (World's translation, in render space
// too), its normal through World's upper 3 x 3, its _WIND weights (MeshVertexWind: x branch, y phase, z flutter, w bend
// mask; zeros for a mesh without them) and its record's WindResponse (Bend, Branch, Flutter and Stiffness, InstanceRecord.h):
//   - the gusts: at the point's world coordinates a and c along and across the wind, in gust wavelengths (M68: p's own
//     coordinates plus the anchor's, WindConstants' OriginAlong and OriginAcross, the coordinates of the world point render
//     space's zero stands for, the snapshot's AnchorOrigin, wrapped in double on the CPU; p's own at an anchor of 0, so the
//     gusts stay where they are in the world whatever the render origin), the along speed is
//     Strength + GustStrength G(GustPhase - a + Turbulence G(c / 2)) and the sideways one Turbulence GustStrength
//     W(HalfGustPhase - a / 2 + c + 1/4), as Scene/Wind.h's SampleWind models them (G the smoothed triangle wave in
//     [0, 1], W = 2 G - 1);
//   - the responses: x = clamp(speed (1 - Stiffness) / 10 m/s, -1, 1) and r = x (2 - |x|), so a calm wind gives exactly 0,
//     a supple plant (Stiffness 0) saturates at 10 m/s and a rigid one (Stiffness 1) never moves;
//   - the bend (Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md item 6): the vertex turns about the origin, in the
//     vertical plane along the lean, by the angle k |(r_along, r_across)| with k = min(Bend (1 - mask) h, WindMaxBend) and
//     h = max(p.y - o.y, 0) its height above the origin, toward the responses along and across the wind, so it keeps its
//     distance from the origin and a blade bends along an arc (a vertex straight above the origin moves by h sin and drops
//     by h (1 - cos) of the angle, about Bend h^2 and half that squared over h for a small one);
//   - the branch sway: weights.x Branch r W(BranchPhase + weights.y - a / 2) along the wind;
//   - the flutter: weights.z Flutter r W(FlutterPhase + weights.y + c) along the normal.

#include "Shared/DrawConstants.h"
#include "Shared/WindConstants.h"

ConstantBuffer<WindConstants> Wind : register(b8, space0);

// mul(matrix, vector) with NoContraction (Scene.slang's MultiplyExact): the origin and the normal every entry passes in.
float4 WindTransform(float4x4 matrix, float4 vector)
{
	return spirv_asm {
		%product:$$float4 = OpVectorTimesMatrix $vector $matrix;
		OpDecorate %product NoContraction;
		result:$$float4 = OpCopyObject %product
	};
}

// One render's wind: a half of WindConstants.
struct WindFrame
{
	float2 Direction;
	float Strength;
	float GustStrength;
	float Turbulence;
	float InverseGustWavelength;
	float GustPhase;
	float HalfGustPhase;
	float BranchPhase;
	float FlutterPhase;
	float OriginAlong;  // M68: the anchor's coordinates along and across the wind, in gust wavelengths (WindConstants)
	float OriginAcross;
};

// The current render's wind, or with `previous` the previous render's (the motion vectors').
WindFrame GetWindFrame(bool previous)
{
	WindFrame frame;
	frame.Direction = previous ? Wind.PreviousDirection : Wind.Direction;
	frame.Strength = previous ? Wind.PreviousStrength : Wind.Strength;
	frame.GustStrength = previous ? Wind.PreviousGustStrength : Wind.GustStrength;
	frame.Turbulence = previous ? Wind.PreviousTurbulence : Wind.Turbulence;
	frame.InverseGustWavelength = previous ? Wind.PreviousInverseGustWavelength : Wind.InverseGustWavelength;
	frame.GustPhase = previous ? Wind.PreviousGustPhase : Wind.GustPhase;
	frame.HalfGustPhase = previous ? Wind.PreviousHalfGustPhase : Wind.HalfGustPhase;
	frame.BranchPhase = previous ? Wind.PreviousBranchPhase : Wind.BranchPhase;
	frame.FlutterPhase = previous ? Wind.PreviousFlutterPhase : Wind.FlutterPhase;
	frame.OriginAlong = previous ? Wind.PreviousOriginAlong : Wind.OriginAlong;
	frame.OriginAcross = previous ? Wind.PreviousOriginAcross : Wind.OriginAcross;
	return frame;
}

// Whether an instance with draw flags `flags` moves in the wind.
bool HasWind(uint flags)
{
	return (flags & DrawFlagWind) != 0;
}

// a x b, a + b and a - b with NoContraction: no implementation may fuse them with each other or with other operations.
float WindMul(float a, float b)
{
	return spirv_asm {
		%product:$$float = OpFMul $a $b;
		OpDecorate %product NoContraction;
		result:$$float = OpCopyObject %product
	};
}

float WindAdd(float a, float b)
{
	return spirv_asm {
		%sum:$$float = OpFAdd $a $b;
		OpDecorate %sum NoContraction;
		result:$$float = OpCopyObject %sum
	};
}

float WindSub(float a, float b)
{
	return spirv_asm {
		%difference:$$float = OpFSub $a $b;
		OpDecorate %difference NoContraction;
		result:$$float = OpCopyObject %difference
	};
}

// The smoothed triangle wave G(x) in [0, 1] of period 1: u = 1 - |2 frac(x) - 1|, then u^2 (3 - 2 u).
float WindGust(float x)
{
	const float u = WindSub(1.0, abs(WindSub(WindMul(2.0, frac(x)), 1.0)));
	return WindMul(WindMul(u, u), WindSub(3.0, WindMul(2.0, u)));
}

// The same wave in [-1, 1]: 2 G(x) - 1.
float WindWave(float x)
{
	return WindSub(WindMul(2.0, WindGust(x)), 1.0);
}

// The response x (2 - |x|) to a speed (m/s) of a plant whose resistance gives `scale` = (1 - Stiffness) / 10, x the
// speed times scale clamped to [-1, 1]: 0 for a calm wind, saturating at +-1.
float WindResponse(float speed, float scale)
{
	const float x = clamp(WindMul(speed, scale), -1.0, 1.0);
	return WindMul(x, WindSub(2.0, abs(x)));
}

// The bend's rotation without a sine, a cosine, a square root or a division: of the angle t whose square is `angle2`,
// sin(t) / t and (1 - cos(t)) / t^2 as their Taylor series in t^2 to t^8, each within 1e-6 of the function up to t^2 = 2
// (the bend's largest, 2 WindMaxBend^2), by Horner's rule.
float WindSinOverAngle(float angle2)
{
	const float inner = WindAdd(-1.0 / 5040.0, WindMul(angle2, 1.0 / 362880.0));
	return WindAdd(1.0, WindMul(angle2, WindAdd(-1.0 / 6.0, WindMul(angle2, WindAdd(1.0 / 120.0, WindMul(angle2, inner))))));
}

float WindVersineOverAngleSquared(float angle2)
{
	const float inner = WindAdd(-1.0 / 40320.0, WindMul(angle2, 1.0 / 3628800.0));
	return WindAdd(0.5, WindMul(angle2, WindAdd(-1.0 / 24.0, WindMul(angle2, WindAdd(1.0 / 720.0, WindMul(angle2, inner))))));
}

// The render-space position of the vertex at render-space position `position` of an instance whose World has the
// render-space translation `origin`, with its normal through World's upper 3 x 3 `normal`, its _WIND weights `weights` and
// its record's WindResponse `response`, displaced by the wind `wind` (see the file comment: its gusts at the world point
// `position` stands for, through the anchor's OriginAlong and OriginAcross).
float3 ApplyWind(WindFrame wind, float3 position, float3 origin, float3 normal, float4 weights, uint response)
{
	// The material's wind block (InstanceRecord::WindResponse's unorm8 bytes over their ranges).
	const float bend = WindMul(float(response & 0xFFu), 1.0 / 255.0);
	const float branch = WindMul(float((response >> 8) & 0xFFu), 1.0 / 255.0);
	const float flutter = WindMul(float((response >> 16) & 0xFFu), WindFlutterRange / 255.0);
	const float stiffness = WindMul(float(response >> 24), 1.0 / 255.0);

	// The point's coordinates along and across the wind, in gust wavelengths, and the gusted speeds there. M68: `position` is
	// in render space, so the anchor's coordinates are added (x + 0, the point's own, at an anchor of 0).
	const float2 along = wind.Direction;
	const float2 across = float2(-along.y, along.x);
	const float a = WindAdd(wind.OriginAlong, WindMul(WindAdd(WindMul(position.x, along.x), WindMul(position.z, along.y)), wind.InverseGustWavelength));
	const float c = WindAdd(wind.OriginAcross, WindMul(WindAdd(WindMul(position.x, across.x), WindMul(position.z, across.y)), wind.InverseGustWavelength));
	const float gust = WindGust(WindAdd(WindSub(wind.GustPhase, a), WindMul(wind.Turbulence, WindGust(WindMul(c, 0.5)))));
	const float alongSpeed = WindAdd(wind.Strength, WindMul(wind.GustStrength, gust));
	const float sideways = WindWave(WindAdd(WindAdd(WindSub(wind.HalfGustPhase, WindMul(a, 0.5)), c), 0.25));
	const float acrossSpeed = WindMul(WindMul(wind.Turbulence, wind.GustStrength), sideways);
	const float scale = WindMul(WindSub(1.0, stiffness), 0.1);
	const float alongResponse = WindResponse(alongSpeed, scale);
	const float acrossResponse = WindResponse(acrossSpeed, scale);

	// The bend: the lean (leanX, leanZ) is k times the responses along and across the wind, its length the angle t, and the
	// vertex's offset q from the origin turns by the rotation vector w = (leanZ, 0, -leanX), which takes a vertex straight
	// above the origin toward the lean. Rodrigues' formula, q' = q + A (w x q) + B (w (w . q) - t^2 q), with A = sin(t) / t,
	// B = (1 - cos(t)) / t^2, w x q = (leanX q.y, -(leanX q.x + leanZ q.z), leanZ q.y) and w . q = leanZ q.x - leanX q.z.
	// A calm wind's lean is 0, so is the bend.
	const float height = max(WindSub(position.y, origin.y), 0.0);
	const float bendScale = WindMul(bend, WindSub(1.0, weights.w));
	const float bendAngle = min(WindMul(bendScale, height), WindMaxBend);
	const float leanX = WindMul(WindAdd(WindMul(alongResponse, along.x), WindMul(acrossResponse, across.x)), bendAngle);
	const float leanZ = WindMul(WindAdd(WindMul(alongResponse, along.y), WindMul(acrossResponse, across.y)), bendAngle);
	const float angle2 = WindAdd(WindMul(leanX, leanX), WindMul(leanZ, leanZ));
	const float sinOverAngle = WindSinOverAngle(angle2);
	const float versineOverAngle2 = WindVersineOverAngleSquared(angle2);
	const float3 relative = float3(WindSub(position.x, origin.x), WindSub(position.y, origin.y), WindSub(position.z, origin.z));
	const float toward = WindAdd(WindMul(leanX, relative.x), WindMul(leanZ, relative.z));
	const float twist = WindSub(WindMul(leanZ, relative.x), WindMul(leanX, relative.z));
	const float bendX = WindAdd(WindMul(sinOverAngle, WindMul(leanX, relative.y)),
		WindMul(versineOverAngle2, WindSub(WindMul(leanZ, twist), WindMul(angle2, relative.x))));
	const float bendY = WindSub(0.0, WindAdd(WindMul(sinOverAngle, toward), WindMul(versineOverAngle2, WindMul(angle2, relative.y))));
	const float bendZ = WindAdd(WindMul(sinOverAngle, WindMul(leanZ, relative.y)),
		WindMul(versineOverAngle2, WindSub(WindSub(0.0, WindMul(leanX, twist)), WindMul(angle2, relative.z))));

	// The branch sway along the wind and the flutter along the normal.
	const float branchWave = WindWave(WindSub(WindAdd(wind.BranchPhase, weights.y), WindMul(a, 0.5)));
	const float sway = WindMul(WindMul(WindMul(weights.x, branch), alongResponse), branchWave);
	const float flutterWave = WindWave(WindAdd(WindAdd(wind.FlutterPhase, weights.y), c));
	const float flutterScale = WindMul(WindMul(WindMul(weights.z, flutter), alongResponse), flutterWave);

	const float3 offset = float3(WindAdd(WindAdd(bendX, WindMul(sway, along.x)), WindMul(flutterScale, normal.x)),
		WindAdd(bendY, WindMul(flutterScale, normal.y)), WindAdd(WindAdd(bendZ, WindMul(sway, along.y)), WindMul(flutterScale, normal.z)));
	return float3(WindAdd(position.x, offset.x), WindAdd(position.y, offset.y), WindAdd(position.z, offset.z));
}
