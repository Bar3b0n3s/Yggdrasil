#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <vector>

// Trails (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3C): the Particles frame phase's recording of every
// Trail's points, and the sweep of orphaned trail and decal-set state.
//
// StepTrails(scene, tick, fixedDelta, scratch), called last by ParticleSystem::Step, outside its emitter guard, so the
// Particles phase's one call covers it, a scene without a ParticleEmitter included: it first drops the
// TrailStateComponent of every entity that lost its Trail or became effectively disabled, and the
// DecalSetStateComponent of every entity that lost its DecalSet or became effectively disabled; then, for every
// effectively enabled Trail in canonical order (counted in EntitiesVisited), it
//   1. creates the entity's TrailStateComponent when it has none, and anchors it at its first phase: LastTick `tick`, its
//      position the entity's, and, while Emitting, a first point there (no tick before its first phase is caught up);
//   2. otherwise, for each world tick k after LastTick up to `tick` (at most MaxTrailStepsPerPhase of the latest; a longer
//      gap's older ticks are dropped), takes the entity's position at k: its WorldTransformComponent's at `tick`, its
//      PreviousWorldTransformComponent's at `tick` - 1, and on the straight line between LastPosition (at LastTick) and that for
//      older ticks; while Emitting, it records a point there when the trail holds none, when Interval is 0, or when the
//      position lies at least Interval metres from the last point (Distance) or k lies at least Interval seconds after it
//      (Time, (k - its tick) fixed steps);
//   3. drops the points at least Lifetime old at `tick` ((tick - point's tick) fixed steps) and the oldest past MaxPoints.
// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): the positions are the entity's precise translations
// (WorldTransformComponent::Translation and PreviousWorldTransformComponent::Translation) less the state's Anchor, rounded
// once; before step 2 the Anchor follows the entity's precise translation by SelectParticleAnchor (Scene/ParticleSimulation.h),
// the points and LastPosition shifted by its exact move, so a trail far from the origin keeps the precision it has at home,
// where its Anchor stays 0.
// A world pause runs no Particles phase, so it holds every trail; the phase's tick is the world's. Everything written is
// runtime state outside the state hash ("PlaySession: decals and trails never change the state hash"). Main thread only.

namespace Engine {

	class ConstEntity;
	class Entity;
	class Scene;
	struct TrailComponent;

	// The most ticks one Particles phase records for one trail, as MaxParticleStepsPerPhase bounds an emitter's steps.
	inline constexpr uint64_t MaxTrailStepsPerPhase = 60;

	// What one StepTrails did.
	struct TrailStepStats
	{
		uint32_t Trails = 0; // the effectively enabled trails the phase visited
		uint32_t Points = 0; // their points after the step
	};

	// The phase's work (the file comment). `fixedDelta` is the session's fixed step (> 0, finite); `trails` is the caller's
	// scratch list, kept to reuse its capacity.
	[[nodiscard]] TrailStepStats StepTrails(Scene& scene, uint64_t tick, float fixedDelta, std::vector<entt::entity>& trails);

	// Trail:Clear: drops every recorded point; the trail records on from its entity's next position. NotFound when `entity`
	// is not valid or holds no Trail.
	[[nodiscard]] Status ClearTrail(Entity entity);

	// The points `entity`'s Trail held after the last Particles phase (0 before its first, or without a Trail).
	[[nodiscard]] uint32_t CountTrailPoints(const ConstEntity& entity);

	// The width of `trail`'s ribbon at `position` along its CurveAxis (an age over Lifetime, or a distance from the head over
	// the trail's length; clamped to [0, 1]): Width times the WidthKeys' factor, held before the first key and after the last,
	// linear between keys, Width without keys. Pure.
	[[nodiscard]] float EvaluateTrailWidth(const TrailComponent& trail, float position);

	// The colour at `position`, as EvaluateTrailWidth: Color times the ColorKeys' colour (white without keys), its RGB times
	// Intensity. Pure.
	[[nodiscard]] glm::vec4 EvaluateTrailColor(const TrailComponent& trail, float position);

	// The trail's hash (Test.GetTrailDigest): the XXH64 of its points (position and tick each), its LastTick and LastPosition,
	// and (M68) its Anchor's three doubles only when it is not 0; nullopt without a Trail or before its first Particles phase.
	// The same in every configuration. Pure read.
	[[nodiscard]] std::optional<uint64_t> FindTrailDigest(const ConstEntity& entity);

}
