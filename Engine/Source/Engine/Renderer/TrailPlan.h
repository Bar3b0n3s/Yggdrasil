#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Renderer/ParticlePass.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>

// The trails' plan (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3G): a snapshot's trails (RenderSnapshot::Trails
// and TrailPoints) as runs and quads of the Particles pass's plan, appended after its emitters' (PlanParticlePass), so the
// Particles pass draws them after every emitter's particles with its pipelines, unlit and fogged as particles are; no
// pipeline, vertex or shader of its own.
//
// Each trail the camera's layers draw gives one run (its Texture, BuiltinAssetHandles::WhiteTexture for a null one; its Blend;
// Wrap for a Tile trail, whose v repeats: the W59.3 review) and one quad a segment between two consecutive points, head first.
// A point's edge lies across the trail at it: its tangent is the direction from the nearest later point at another position
// to the nearest earlier one (the segment's own at the ends), so the points of a run where the entity stood still lay one
// edge, which the segments either side share (the W59.3 review), and the edge runs along
// cross(tangent, the view vector to the point) for a Camera trail (the view direction for an orthographic camera), along
// cross(SurfaceNormal, tangent) for a Surface one, normalized, Width long and centred on the point, so adjacent segments share
// their edge corners exactly. A quad's top corners are its head end's edge, its bottom corners its tail end's, as the
// camera's QuadDraw order names them; Color is its head point's colour and EndColor its tail point's; its texture rectangle
// runs across the trail in u (0 to 1) and along it in v, from its head point's to its tail point's: their distances from the
// head over the trail's length (Stretch) or over TileLength (Tile). Its previous corners are its corners (a trail's points
// are fixed in the world, so its motion is the camera's), its inverse soft distance 0 (a hard cut). An Alpha trail's quads
// draw back to front by their middle's view depth (ties in segment order), an Additive one's in segment order. A segment
// whose ends coincide, whose edge has no direction, whose corners are not finite or whose end has a colour that is not
// finite is skipped; one wholly outside the clip volume is culled. Pure, deterministic and thread-compatible.

namespace Engine {

	// What AppendTrailQuads added.
	struct TrailPlanResult
	{
		uint32_t Segments = 0; // the trails' quads appended
		Status Error{};        // InvalidArgument naming the first trail whose points' range lies outside `points` (skipped)
	};

	// Appends `trails` (each TrailItem's range of `points`) that `cameraLayers` draw, seen through `view` (world to view) and
	// `viewProjection` (world to clip, reverse-Z), to `plan` as the file comment states, after its runs.
	[[nodiscard]] TrailPlanResult AppendTrailQuads(std::span<const TrailItem> trails, std::span<const TrailPointItem> points, const glm::mat4& view,
		const glm::mat4& viewProjection, uint32_t cameraLayers, ParticlePassPlan& plan);

}
