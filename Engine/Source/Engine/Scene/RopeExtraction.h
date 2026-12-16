#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

// The ropes' drawing (M70, Docs/Decisions/0094-m70-ropes.md decision 3J; Architecture §8.2, §9.14): each effectively enabled
// Rope with a RopeRenderer draws as one deformed MeshDrawItem of the built-in engine://Meshes/RopeTube (RopeTubeRings rings of
// RopeTubeSides sides along +Y, ring j at y = j / (RopeTubeRings - 1) - 0.5 skinned to joint j), which render extraction
// appends right after the entity's own mesh item (RenderExtraction.cpp), so RenderViewHistory pairs it with its own previous
// world, and which takes the existing deform path: lighting, every shadow, fog, decals, the selection outline and pick, TAA
// motion vectors, deformed bounds for culling, the pooled deformation entries and their loss recovery. No pass, pipeline,
// shader or snapshot member of its own.
//
// The item: World is the translation of the rope's rendered start, and JointPalette places ring j at its centre relative to
// that start (in double, rounded once), turned so the tube's +Y runs along the cable and scaled to the ring's drawn radius in
// its plane only, so the mesh's radial normals stay right:
//   - centres: with a RopeStateComponent (a rope in force in play), its two cables (the step's and the one before, each the
//     cable anchor plus its points), each resampled to RopeTubeRings points evenly spaced along its arc length, blended at
//     `alpha`; then each end's difference between its rendered point (its body owner's rendered pose times its anchor, or the
//     end's world point) and that blended point, spread along the arc (the start's weight 1 - j / 255, the end's j / 255), so
//     the cable meets its hook and a winch's inserted point moves no ring. A free end adds no difference. Without one (an edit
//     scene, or a rope not in force), the catenary MakePhysicsRopeRestCable gives between its ends at their rendered poses
//     (Scene/PhysicsRopes.h), resampled alike;
//   - frames: parallel transport along the centres (each ring's tangent its neighbours' difference, the normal carried over by
//     removing its part along the new tangent; sqrt only, no transcendental);
//   - radius: max(Radius, MinScreenWidth d / (|P[1][1]| ViewportHeight)), d the ring centre's distance from the snapshot
//     camera's Position (orthographic: MinScreenWidth OrthographicSize / ViewportHeight), so a rope is never drawn narrower
//     than MinScreenWidth pixels on that view; Radius alone without a camera. Presentation only.
// The item takes the entity's PickId (its mesh item's, or a new PickTable entry), the renderer's CastShadows, ReceiveShadows and
// Material (Materials[0]; null draws the Default material), and the layer mask and decal flag the caller resolved. A rope whose
// points are not finite, or that has fewer than two, draws nothing.
//
// Determinism: presentation only; never read by the simulation. Main thread (the scene).

namespace Engine {

	class ConstEntity;

	// `points` resampled to `count` points (at least 2, asserted) evenly spaced along the polyline's arc length: the first and
	// last are its ends, and a polyline of no length gives `count` copies of its first point. `points` holds at least one point
	// (asserted). Pure.
	[[nodiscard]] std::vector<glm::dvec3> ResampleRopeCable(std::span<const glm::dvec3> points, uint32_t count);

	// The radius a ring centred at `centre` is drawn at on `camera`'s view (`camera` null: none): `radius`, or the radius that
	// spans `minScreenWidth` pixels there where that is wider (see the file comment). Pure.
	[[nodiscard]] float ComputeRopeDrawnRadius(float radius, float minScreenWidth, const CameraData* camera, const glm::dvec3& centre);

	// Appends `entity`'s rope tube to `snapshot.Meshes` when it holds a Rope and a RopeRenderer (see the file comment), at
	// interpolation alpha `alpha` in [0, 1] (asserted), the snapshot's camera (when HasCamera) sizing its rings, with
	// `layerMask` and `receiveDecals` resolved by the caller; adds the entity to PickTable unless its last entry is the entity
	// (its mesh item's). Main thread.
	void AppendRopeDrawItem(ConstEntity entity, float alpha, uint32_t layerMask, bool receiveDecals, RenderSnapshot& snapshot);

}
