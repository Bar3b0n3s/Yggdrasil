#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// The view's clustered decals (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; Common/Decals.slang): written
	// once per decal-drawing view by the scene renderer from its prepared decals (Renderer/DecalPrepare.h) and bound at b9 of
	// set 0 in the forward, prepass and terrain prepass layouts (the Water program declares it unread).
	//   - Grid: the light grid's tiles across x and y and its slices (ComputeLightClusterGrid with MaxDecalsPerView), and in w
	//     the decal mask words of a cluster, ceil(kept decals / 32); 0 draws no decal, so a view without decals runs none of
	//     the decal code;
	//   - Slicing: the grid's Near, Far, slice scale and slice bias, as LightClusterConstants::Slicing;
	//   - Counts: x the kept decals (DecalRecord and DecalBounds entries), y the layers of the decal texture arrays.
	struct DecalConstants
	{
		UInt4 Grid = UInt4(0u);
		Float4 Slicing = Float4(0.0f);
		UInt4 Counts = UInt4(0u);
	};

	// One kept decal (decision 3F), in the order the view's decals blend in (SortOrder, entity, serial): the structured buffer
	// at t23.
	//   - WorldToBox: the inverse of the decal's box matrix (DecalItem::World), so a position in render space (M68: relative to
	//     the snapshot's Origin; Renderer/RenderSnapshot.h, §8.2) inside the box maps into
	//     [-0.5, 0.5]^3; the box projects along its -Y;
	//   - Axis: the projection's reverse, the box's +Y in world space, normalized: a surface whose geometric normal turns from it
	//     by more than the angle fade's start fades;
	//   - Opacity: the item's, after its fades by time;
	//   - Fades: x and y the cosines of AngleFadeStart and AngleFadeEnd, z and w FadeDistanceStart and FadeDistanceEnd (both 0:
	//     no distance fade);
	//   - EmissiveFactor and NormalScale: the material's, applied when the layer is read (the layers hold its maps times its
	//     other factors);
	//   - Layer: the decal texture arrays' layer of its material; Affect: DecalAffect's bits (Renderer/RenderSnapshot.h);
	//   - AlphaCutoff: a Mask material's cutoff, 0 blending by alpha.
	struct DecalRecord
	{
		Float4x4 WorldToBox = Float4x4(1.0f);
		Float3 Axis = Float3(0.0f, 1.0f, 0.0f);
		float Opacity = 1.0f;
		Float4 Fades = Float4(0.0f);
		Float3 EmissiveFactor = Float3(0.0f);
		uint32_t Layer = 0;
		uint32_t Affect = 0;
		float NormalScale = 1.0f;
		float AlphaCutoff = 0.0f;
		uint32_t Padding = 0;
	};

	// DecalRecord::Affect's bits (W59.2), RenderSnapshot.h's DecalAffect for the shaders (Renderer/DecalPrepare.cpp checks both
	// agree): the base colour, the normal, the roughness and metallic, the emission.
#if defined(ENGINE_SHADER)
	static const uint DecalAffectBaseColorBit = 1;
	static const uint DecalAffectNormalBit = 2;
	static const uint DecalAffectRoughnessBit = 4;
	static const uint DecalAffectEmissiveBit = 8;
#else
inline constexpr uint32_t DecalAffectBaseColorBit = 1;
inline constexpr uint32_t DecalAffectNormalBit = 2;
inline constexpr uint32_t DecalAffectRoughnessBit = 4;
inline constexpr uint32_t DecalAffectEmissiveBit = 8;
#endif

	// A kept decal's view-space bounds (decision 3F), at the same index as its record: the structured buffer the Decals pass's
	// CSClusters reads. Sphere: the box's bounding sphere (xyz its centre, w its radius); BoxMin and BoxMax: the view-space box
	// around its eight corners (w unused).
	struct DecalBounds
	{
		Float4 Sphere = Float4(0.0f);
		Float4 BoxMin = Float4(0.0f);
		Float4 BoxMax = Float4(0.0f);
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(DecalConstants) == 48, "DecalConstants must match its 48-byte constant-buffer layout");
	static_assert(offsetof(DecalConstants, Slicing) == 16 && offsetof(DecalConstants, Counts) == 32,
		"DecalConstants members must sit where the constant-buffer layout puts them");
	static_assert(sizeof(DecalRecord) == 128, "DecalRecord must match its 128-byte structured-buffer layout");
	static_assert(offsetof(DecalRecord, Axis) == 64 && offsetof(DecalRecord, Opacity) == 76 && offsetof(DecalRecord, Fades) == 80
			&& offsetof(DecalRecord, EmissiveFactor) == 96 && offsetof(DecalRecord, Layer) == 108 && offsetof(DecalRecord, Affect) == 112
			&& offsetof(DecalRecord, NormalScale) == 116 && offsetof(DecalRecord, AlphaCutoff) == 120,
		"DecalRecord members must sit where the structured-buffer layout puts them");
	static_assert(sizeof(DecalBounds) == 48, "DecalBounds must match its 48-byte structured-buffer layout");

}
#endif
