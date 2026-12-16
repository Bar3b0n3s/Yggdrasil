#pragma once

#include "Engine/Asset/Asset.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/Aabb.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Random.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleLookComponent.h"
#include "Engine/Scene/Components/ParticleWorldComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/WaterQueries.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

// The particle simulation of one emitter (M26, C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 5), ECS-agnostic:
// pure functions over a ParticleEmitterComponent's fields, the emitter's world matrix and its state. The Particles frame
// phase (Scene/ParticleSystem.h) calls StepParticleEmitter once per fixed step the session ran, so an emitter's particles
// are a function of its fields, its seed, its poses at the frames that stepped it and the tick count, never of the frame
// rate within a frame or of the configuration. On the simulation path (Scene), so DetMath only: no CRT transcendental
// function, no glm function built on one; directions are drawn from the seeded Random and DetMath's Sin, Cos and Pow.
//
// One step of dt seconds (FixedDelta), in this order:
//   1. every live particle: PreviousPosition = Position; Velocity += Acceleration * dt; Velocity *= max(0, 1 - Drag * dt);
//      Position += Velocity * dt; Age += dt; (M33) PreviousRotation = Rotation; Rotation += Spin * dt; a particle whose Age
//      reaches its Lifetime dies (removed, the survivors keeping their order);
//   2. emission, in this order, each particle while fewer than MaxParticles live (the rest of a step's emits dropped,
//      counted in Capped): while Playing and (Loop or Cycles == 0), the cycle's Burst when CycleTime is 0 (the cycle's
//      first step: the state's first step and every step after a wrap, which restarts CycleTime at exactly 0), then Rate *
//      dt added to EmitAccumulator and its whole part emitted; then, always, the PendingEmits a script queued
//      (ParticleEmitter:Emit), whatever Playing, Loop and the cycle say, so Emit works on a stopped or finished emitter;
//   3. while Playing, CycleTime advances by dt; when it reaches Duration a cycle is complete (Cycles + 1): a looping
//      emitter's CycleTime restarts at exactly 0 (the remainder dropped, so a cycle lasts a whole number of steps, at least
//      one, and every cycle's first step emits its Burst), and a one-shot emitter's stays at Duration (it emits nothing
//      more but queued emits).
// A new particle draws, in this order, from the emitter's Random: its position and direction (Shape: four NextFloat draws
// whatever the shape, those it does not use included), its speed, its lifetime and its size (one draw each, uniform in its
// range), so every particle takes seven draws and a dropped emit takes none; it starts with Age 0 and PreviousPosition =
// Position. With SimulationSpace World its position and velocity are transformed by the emitter's world matrix at the step
// (a point and a direction); with Local they stay in the emitter's space.
//
// M33 (Docs/Decisions/0048-m33-particle-look.md decision 2): with the entity's ParticleLook, a new particle then takes three
// draws from the state's second stream, LookGenerator, in this order: its start angle (uniform in StartRotation, in
// radians), its spin (uniform in Spin, radians per second) and its FrameDraw (uniform in [0, 1)); without a look all three
// are 0 and LookGenerator is not drawn, so the first stream, and with it every particle's motion, is the same with a look or
// without. Every new particle takes Serial = Emitted, which then increases. The first step taken with a look sets HasLook.
//
// M61 (Docs/Decisions/0082-m61-weather.md decision 3B): a step may take the world its particles meet (ParticleStepWorld):
//   - in step 1, with the entity's ParticleWorld, after the drag and before the move, each particle's horizontal velocity
//     takes min(1, WindInfluence * dt) of its difference from the scene Wind at its world position at the step's world time
//     (SampleWind; nothing without a Wind or at WindInfluence 0); after the move, a particle still alive is tested against
//     the ground at its world X and Z (ParticleWorldComponent.h's rule; FindParticleGround): one below it is a contact,
//     appended to the step's Contacts as the point on the surface, and is removed (Kill, the survivors keeping their order)
//     or put on the surface with its velocity reflected (Bounce: Bounce times its part into the ground's normal, 1 - Friction
//     times its part across it; a particle already moving away from the ground keeps its velocity). A Local emitter's
//     particles are tested and blown in world space through the emitter's world matrix at the step (and nothing when that
//     matrix has no inverse);
//   - in step 2, after the queued emits, the positioned emits a contact queued on the state at a tick before the step's
//     (PositionedEmits), in order: each spawns its Count particles as any emit does (the same draws, the cap and Capped),
//     each placed at its point: a World emitter's as if its world matrix's translation were the point (so its shape's
//     offset and direction keep the emitter's rotation), a Local emitter's at the point taken into its space plus the
//     shape's offset. Those of the step's tick or later wait.
// Without a ParticleWorld in the step's world step 1 is M26's; the positioned emits stamped at the step's Tick or later still
// wait. Without a ParticleStepWorld at all, step 1 is M26's and every positioned emit spawns.
//
// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): a World emitter's particles are stepped relative to
// its state's Anchor, a double on the ParticleAnchorGrid, so their float steps keep their precision far from the origin.
// Before step 1, the Anchor moves when the emitter's precise translation (StepParticleEmitter's `emitterTranslation`) lies
// farther than ParticleAnchorGrid from it on an axis: to ParticleAnchorGrid times that translation over ParticleAnchorGrid,
// rounded per axis, every live particle's Position and PreviousPosition shifted by the exact difference. The step then runs
// with the emitter's matrix whose translation is its precise translation less the Anchor (rounded once), so it emits, moves
// and bounces in the anchor's space; the wind and the grounds are sampled at Anchor + Position in double, a contact is
// reported (Contacts) and a positioned emit placed as a world point. An emitter that stays within ParticleAnchorGrid of the
// world origin keeps an Anchor of 0, where every step is the one before M68. A Local emitter's particles are in its space and
// never anchored.

namespace Engine {

	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): the grid of a World emitter's anchor and of a
	// trail's (Scene/TrailSystem.h), in metres: a power of two, fixed whatever the render origin's grid is.
	inline constexpr double ParticleAnchorGrid = 256.0;

	// M68 (decision 3I): the anchor kept for a precise translation `translation` whose last anchor is `anchor`: `anchor` while
	// the translation lies within ParticleAnchorGrid of it on every axis, else ParticleAnchorGrid times translation over
	// ParticleAnchorGrid rounded per axis (halves away from zero). Pure.
	[[nodiscard]] glm::dvec3 SelectParticleAnchor(const glm::dvec3& translation, const glm::dvec3& anchor);

	// M33 (decision 2): the seed of a state's second stream, LookGenerator, from the state's seed (MakeParticleEmitterSeed's
	// result): XXH64 (seed 0) over `seed` and the tag 0x6b6f6f4c ("Look"), both as little-endian 64-bit values. Pure.
	[[nodiscard]] uint64_t MakeParticleLookSeed(uint64_t seed);

	// One live particle. Positions and velocities are world-space (SimulationSpace World; M68: positions relative to the
	// state's Anchor) or the emitter's local space (Local).
	struct Particle
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 PreviousPosition{ 0.0f }; // the position one step before, for the drawing's interpolation (alpha, §5.2)
		glm::vec3 Velocity{ 0.0f };
		float Age = 0.0f;       // seconds
		float Lifetime = 1.0f;  // seconds
		float StartSize = 0.1f; // metres
		// M33 (decision 2): the angle at this step and at the one before (radians, counter-clockwise as seen), the spin
		// (radians per second) and the Random frame mode's pick, all 0 for a particle born without a ParticleLook; and the
		// particle's ordinal among its emitter's emissions, which matches it across the view's renders for its motion
		// vectors (Renderer/TemporalHistory.h).
		float Rotation = 0.0f;
		float PreviousRotation = 0.0f;
		float Spin = 0.0f;
		float FrameDraw = 0.0f;
		uint64_t Serial = 0;

		bool operator==(const Particle&) const = default;
	};

	// M61: one sub-emit a contact queued (ParticleEmitterState::PositionedEmits): Count particles at the world point Position,
	// spawned at the first step after Tick.
	struct ParticlePositionedEmit
	{
		glm::vec3 Position{ 0.0f };
		uint64_t Tick = 0;
		uint32_t Count = 0;

		bool operator==(const ParticlePositionedEmit&) const = default;
	};

	// One emitter's live particles and its random stream: the runtime state ParticleStateComponent holds.
	struct ParticleEmitterState
	{
		explicit ParticleEmitterState(uint64_t seed)
			: Generator(seed), LookGenerator(MakeParticleLookSeed(seed))
		{
		}

		Random Generator;
		std::vector<Particle> Particles{}; // in emission order
		float CycleTime = 0.0f;            // seconds into the current cycle: exactly 0 at its first step (step 3)
		uint32_t Cycles = 0;               // completed cycles
		float EmitAccumulator = 0.0f;      // the fractional particle Rate has carried
		uint32_t PendingEmits = 0;         // queued by ParticleEmitter:Emit, spawned at the next step
		uint64_t Steps = 0;                // the steps this state has taken
		uint32_t Capped = 0;               // emits dropped at MaxParticles since the state was made
		// M33 (decision 2): the second stream a ParticleLook draws a new particle's angle, spin and frame from (seeded from
		// the first stream's seed, so it exists for every state), whether a step has run with a look, and the emissions so far
		// (the next particle's Serial).
		Random LookGenerator;
		bool HasLook = false;
		uint64_t Emitted = 0;
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3B): the particles another emitter's contacts queued here (its
		// ParticleWorld's SubEmitter), in the order they were queued, each spawned at the state's first step after its tick.
		std::vector<ParticlePositionedEmit> PositionedEmits{};
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): the world position a World emitter's particle
		// positions are relative to, a multiple of ParticleAnchorGrid on every axis (the file comment); 0 at home.
		glm::dvec3 Anchor = glm::dvec3(0.0);
	};

	// M61: one Terrain a ParticleWorld meets, resolved once per Particles phase: its heightfield (checked with
	// ValidateHeightfieldData), its extent, its world matrix, that matrix's inverse and its normal matrix (the inverse's
	// transpose), and Bounds, the world box of its local box from (0, 0, 0) to (Size.x, HeightScale, Size.y).
	struct ParticleWorldTerrain
	{
		AssetRef<HeightfieldData> Heightfield{};
		TerrainExtent Extent{};
		glm::mat4 World{ 1.0f };
		glm::mat4 InverseWorld{ 1.0f };
		glm::mat3 NormalMatrix{ 1.0f };
		Aabb Bounds{};
	};

	// M61: what the ParticleWorlds of one Particles phase meet (ParticleSystem.h builds it): the effectively enabled Terrains
	// whose heightfields load, in canonical order; the scene's waters (CollectSceneWaters) and WaterCrest, the highest any of
	// their surfaces reaches (a base height plus its waves' amplitudes; no particle above it samples them); and the scene's
	// Wind (FindSceneWind), if any.
	struct ParticleWorldContext
	{
		std::vector<ParticleWorldTerrain> Terrains{};
		SceneWaters Waters{};
		double WaterCrest = -std::numeric_limits<double>::infinity();
		std::optional<WindComponent> Wind{};
	};

	// M61: the ground FindParticleGround finds under a point: its world height and unit normal.
	struct ParticleGround
	{
		float Height = 0.0f;
		glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
	};

	// M61: the world one step of an emitter meets, and what the step reports. In: Tick, the step's tick (the positioned emits
	// queued at an earlier one spawn; the default spawns them all); World, the entity's ParticleWorld or null; Context, the
	// phase's (required with World); Time, the step's world time in seconds. Out, appended by the step: Contacts, each
	// contact's point on the ground, in particle order; SubEmitted, the particles spawned from positioned emits.
	struct ParticleStepWorld
	{
		uint64_t Tick = std::numeric_limits<uint64_t>::max();
		const ParticleWorldComponent* World = nullptr;
		const ParticleWorldContext* Context = nullptr;
		double Time = 0.0;
		std::vector<glm::vec3> Contacts{};
		uint32_t SubEmitted = 0;
	};

	// The emitter's random seed: XXH64 (seed 0) over the entity's UUID and `seed` (ParticleEmitter.Seed), both as
	// little-endian 64-bit values, so two emitters with one Seed differ and an emitter's particles are the same in every
	// configuration and run. Pure.
	[[nodiscard]] uint64_t MakeParticleEmitterSeed(UUID entity, uint32_t seed);

	// Advances `state` by one step of `deltaTime` seconds (> 0, finite) for `emitter` posed at `emitterWorld` (the entity's
	// world matrix at the step), with the entity's ParticleLook `look` or null (M33), as the file comment states. M68: with
	// the entity's precise world translation `emitterTranslation` (WorldTransformComponent::Translation; empty: emitterWorld's
	// translation), from which a World emitter's anchor and emission are taken. Pure apart from `state`; deterministic in
	// every configuration.
	void StepParticleEmitter(const ParticleEmitterComponent& emitter, const glm::mat4& emitterWorld, float deltaTime, ParticleEmitterState& state,
		const ParticleLookComponent* look = nullptr, ParticleStepWorld* world = nullptr, const std::optional<glm::dvec3>& emitterTranslation = std::nullopt);

	// M61: the ground of `particleWorld` under the world point at `time` seconds of world time: the highest of its enabled
	// grounds at the point's X and Z (ParticleWorldComponent.h): a terrain of `context` whose Bounds hold the point's X and Z
	// and reach its height, sampled with SampleValidatedTerrainSurface (holes respected) in its local space and carried back by
	// its world matrix; the water that holds the point (SampleSceneWater), for a point no higher than WaterCrest; the plane at
	// PlaneHeight. Terrains first in their order, then the water, then the plane, a later one taken only when strictly higher.
	// Nullopt where none is. Pure; IEEE-exact operations and sqrt, and the water's double arithmetic. M68 (decision 3I): the
	// point in double (an anchored particle's Anchor + Position), its terrain-local position taken in double and rounded once.
	[[nodiscard]] std::optional<ParticleGround> FindParticleGround(const ParticleWorldComponent& particleWorld, const ParticleWorldContext& context,
		const glm::dvec3& point, double time);

	// ColorOverLife at `normalizedAge` (Age / Lifetime, clamped to [0, 1]): white and opaque without keys, held before the
	// first key and after the last, linear between keys. Pure.
	[[nodiscard]] glm::vec4 EvaluateParticleColor(const ParticleEmitterComponent& emitter, float normalizedAge);

	// SizeOverLife at `normalizedAge`, as EvaluateParticleColor: 1 without keys. Pure.
	[[nodiscard]] float EvaluateParticleSize(const ParticleEmitterComponent& emitter, float normalizedAge);

	// The seeded particle hash (the acceptance "the seeded particle hash is equal across configurations"): XXH64 (seed 0) over
	// the particle count (8 bytes) and every live particle's Position, PreviousPosition, Velocity, Age, Lifetime and StartSize
	// as the little-endian bits of their floats (4 bytes each), in order, then the Random state (its four 64-bit words),
	// CycleTime, Cycles, EmitAccumulator, PendingEmits (4 bytes each) and Steps (8 bytes), every value little-endian; then,
	// only when HasLook (M33, decision 2), every live particle's Rotation, PreviousRotation, Spin and FrameDraw as the bits of
	// their floats, in order, and LookGenerator's state (its four 64-bit words), so an emitter that never had a ParticleLook
	// hashes exactly as before M33. Serial and Emitted are not hashed. M61: then, only when PositionedEmits is not empty, their
	// count (8 bytes) and each one's Position (the bits of its floats), Tick (8 bytes) and Count (4 bytes), so a state without
	// them hashes exactly as before M61. M68 (decision 3I): then, only when Anchor is not 0, its three coordinates as the
	// little-endian bits of their doubles, so a state at home hashes exactly as before M68. Test.GetParticleDigest returns it
	// as 16 hexadecimal digits. Pure.
	[[nodiscard]] uint64_t ComputeParticleDigest(const ParticleEmitterState& state);

}
