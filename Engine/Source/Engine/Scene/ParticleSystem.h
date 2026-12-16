#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/ParticleSimulation.h"

#include <entt/entity/fwd.hpp>

#include <cstdint>
#include <optional>
#include <vector>

// The Particles frame phase's system (M26, C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decisions 5 and 6; ADR 0028's
// phase-3 ledger: the presentation phase PlaySessionPhase::Particles, after AudioUpdate and before RenderExtraction).
//
// Step(scene, tick), once per frame phase, in Play and Simulate alike (a system, not a script), whether or not the session
// extracts a game view (so a particle digest never depends on rendering): for every entity holding a ParticleEmitter and
// effectively enabled, in canonical entity order, it
//   1. creates the entity's ParticleStateComponent when it has none (seeded with MakeParticleEmitterSeed);
//   2. anchors a state no phase has stepped yet (LastTick empty: one this phase just created, or one QueueParticleEmit made
//      since the last phase, at whatever tick) at `tick` - 1, or 0 at tick 0: a state starts at its first phase and never
//      catches up the ticks before it, so a new emitter steps once at its first phase (none at tick 0), whoever made its
//      state and whenever; M33: an anchored state takes the next of the system's incarnations (ParticleStateComponent);
//   3. steps the state once per tick between its LastTick and `tick` (none when `tick` is not past LastTick), at most
//      MaxParticleStepsPerPhase times (a longer gap is dropped: the state jumps to `tick`), each step StepParticleEmitter with
//      the session's FixedDelta, the entity's current world matrix (WorldTransform) and its ParticleLook, or null without one
//      (M33, Docs/Decisions/0048-m33-particle-look.md decision 2), and sets LastTick to `tick`.
// So a paused session (no tick) freezes its particles, a lockstep frame of one tick steps once, and a frame that ran N ticks
// steps N times (up to the cap); the frame's delta time is never read. An entity that lost its ParticleEmitter or became
// disabled loses its state (its particles end at once). Nothing it writes is hashed or serialized
// (ParticleStateComponent.h), and no simulation phase reads it, so the phase changes no state hash: "PlaySession: particles
// never change the state hash" pins it.
//
// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3C): after its emitters, whether or not the scene holds one,
// Step records every Trail's points and drops orphaned trail and decal-set state (StepTrails, Scene/TrailSystem.h) with the
// same tick and fixed step, and counts the trails and their points in its stats.
// M61 (Docs/Decisions/0082-m61-weather.md decision 3B): the steps run tick-major. Items 1 and 2 first anchor every emitter's
// state; then each tick from the earliest any emitter is due at to `tick` visits, in canonical order, every emitter due then
// (an emitter of `steps` steps is due at the last `steps` ticks up to `tick`), so an emitter's own steps, digests and stats are
// as before. With an effectively enabled ParticleWorld on the emitter's entity, its step at tick k meets the phase's
// ParticleWorldContext (built once per phase, only when an emitter has one: the effectively enabled Terrains in canonical
// order whose heightfields load through the system's asset manager, none without one; the waters; the Wind) at world time
// k * FixedDelta (ParticleSimulation.h), and each contact queues the ParticleWorld's SubEmitCount particles at its point,
// stamped with k, on the state of its SubEmitter when that names another effectively enabled entity with a ParticleEmitter
// (a stale or invalid one queues nothing; PARTICLE_SUBEMITTER_INVALID). The sub-emitter spawns them at its first step after
// k, so a contact at tick k spawns at tick k + 1 whatever the emitters' canonical order and the ticks a frame runs. It never
// reads or writes the physics world.
//
// Scripts reach the emitters through QueueParticleEmit and ClearParticles (ParticleEmitter:Emit and Clear), whose effects
// show at the next Particles phase; Test.GetParticleDigest reads FindParticleDigest. Main thread only (the ECS, §4.11).
//
// Frozen by the M26 contract C26.1; implemented by stream P-A.

namespace Engine {

	class AssetManager;
	class Entity;
	class Scene;
	struct ParticleStateComponent;

	// The most steps one Particles phase takes for one emitter: one second at the default 60 Hz, twelve times the default
	// MaxStepsPerFrame (5), so no frame loop at the default settings reaches it. It bounds a phase's work when a frame follows
	// more fixed steps than that (a project's MaxStepsPerFrame above it, or fixed steps run without frames); the rest of such
	// a gap is dropped, not caught up later.
	inline constexpr uint64_t MaxParticleStepsPerPhase = 60;

	// What the last Step did (for the session's stats and the tests).
	struct ParticleSystemStats
	{
		uint32_t Emitters = 0;  // emitters stepped: the effectively enabled emitters the phase visited, whether a tick passed or not
		uint32_t Particles = 0; // live particles after the step
		uint32_t Steps = 0;     // emitter steps taken (emitters times ticks)
		uint32_t Capped = 0;    // emits dropped at MaxParticles during the step
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3C; ADR 0060's phase 11 ledger: appended): the effectively
		// enabled Trails the phase visited and their points after it (Scene/TrailSystem.h).
		uint32_t Trails = 0;
		uint32_t TrailPoints = 0;
		// M61 (decision 3B): the ParticleWorld contacts of the phase (stats.get's particleCollisions) and the particles their
		// positioned emits spawned.
		uint32_t Collisions = 0;
		uint32_t SubEmits = 0;
	};

	class ParticleSystem
	{
	public:
		// `fixedDelta`: the session's fixed step in seconds (> 0 as a float, finite, asserted); each step takes it as a float.
		// M61: a step at tick k reads the world time k * fixedDelta in double precision, as every other reader of the world's
		// clock does (scripts, water sampling, the renderer); `assets`, the session's asset manager, loads the terrains a
		// ParticleWorld meets (null: none is met), as PhysicsSystemSpecification::Assets does.
		explicit ParticleSystem(double fixedDelta, AssetManager* assets = nullptr);

		// The phase's work (see the file comment). `tick` is the session's tick after the frame's fixed steps.
		void Step(Scene& scene, uint64_t tick);

		[[nodiscard]] const ParticleSystemStats& GetStats() const { return m_Stats; }
		[[nodiscard]] float GetFixedDelta() const { return m_FixedDelta; }
	private:
		// M61: what the phase's tick-major loop keeps per emitter (Step's comment).
		struct EmitterStep
		{
			entt::entity Handle{};
			ParticleStateComponent* State = nullptr;
			uint64_t FirstTick = 0; // the first tick it steps at this phase
			uint64_t Steps = 0;     // how many
			glm::mat4 World{ 1.0f };
			glm::dvec3 Translation{ 0.0 }; // M68: the emitter's precise world translation (its anchor's input)
			const ParticleLookComponent* Look = nullptr;
			const ParticleWorldComponent* ParticleWorld = nullptr;
			ParticleEmitterState* SubEmitter = nullptr; // the state its contacts queue on, or null
			uint32_t CappedBefore = 0;
		};

		// M61's tick-major steps of the effectively enabled emitters (items 1 to 3 above), which Step runs when the scene holds a
		// ParticleEmitter, before M59's trails.
		void StepEmitters(Scene& scene, uint64_t tick);
		void BuildWorldContext(const Scene& scene);

		float m_FixedDelta = 0.0f;
		double m_WorldFixedDelta = 0.0;   // M61: the session's, for the world time of a ParticleWorld's steps
		AssetManager* m_Assets = nullptr; // M61: the session's (not owned)
		ParticleSystemStats m_Stats{};
		uint64_t m_Incarnations = 0;            // M33: the last incarnation an anchored state took
		std::vector<entt::entity> m_Emitters{}; // the step's emitters in canonical order (M43: the view), kept to reuse its capacity
		std::vector<entt::entity> m_Trails{};   // M59: StepTrails' scratch list of the step's trails
		std::vector<EmitterStep> m_Steps{};     // M61: the phase's emitters with their steps, in canonical order
		ParticleWorldContext m_WorldContext{};  // M61: the phase's, rebuilt when an emitter has a ParticleWorld
		ParticleStepWorld m_StepWorld{};        // M61: one step's world, reused
	};

	// ParticleEmitter:Emit: queues `count` particles (1 to MaxParticlesPerEmitter) for the emitter's next Particles phase,
	// whether Playing or not (and whatever its Loop and cycle: ParticleSimulation.h's step 2). An emitter without a state gets
	// one, seeded and unanchored (LastTick empty), which its next phase anchors and steps once (Step's item 2), so particles
	// emitted from an emitter made mid-session spawn at that phase and none of the session's earlier ticks is caught up. Writes
	// only runtime state, so the scene's revision and state hash stay. Errors: InvalidArgument for a count outside its range;
	// NotFound when `entity` holds no ParticleEmitter.
	[[nodiscard]] Status QueueParticleEmit(Entity entity, uint32_t count);

	// ParticleEmitter:Clear: kills every live particle and drops the queued emits; the emitter's cycle and random stream go
	// on. An emitter without a state is left without one (nothing to clear). Errors: NotFound when `entity` holds no
	// ParticleEmitter.
	[[nodiscard]] Status ClearParticles(Entity entity);

	// The seeded particle hash of `entity`'s emitter (ComputeParticleDigest of its state), or nullopt before its first
	// Particles phase (no state, or a state Emit made that no phase has anchored yet) or without a ParticleEmitter. Pure read.
	[[nodiscard]] std::optional<uint64_t> FindParticleDigest(const Entity& entity);

}
