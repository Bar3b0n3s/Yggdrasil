#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <cstdint>

namespace Engine {

	// Registry enum "ParticleCollisionResponse" (M61, Docs/Decisions/0082-m61-weather.md decision 3A): what a ParticleWorld
	// does to a particle that reaches the ground.
	enum class ParticleCollisionResponse : uint8_t
	{
		Kill,  // the particle dies at once
		Bounce // the particle is put on the surface, its velocity reflected about the ground's normal
	};

	// The bounds of the ParticleWorld component's fields (its registry ranges, Scene/Registration/ParticlesRegistration.cpp).
	inline constexpr float MaxParticlePlaneHeight = 100000.0f; // metres, either sign
	inline constexpr uint32_t MinParticleSubEmitCount = 1;
	inline constexpr uint32_t MaxParticleSubEmitCount = 64;
	inline constexpr float MaxParticleWindInfluence = 10.0f; // per second

	// Registry name "ParticleWorld", version 1, category Particles (M61, Docs/Decisions/0082-m61-weather.md decision 3A and
	// 3B; Architecture §5.3, §5.7 step 3a): how the entity's ParticleEmitter's particles meet the world, beside the emitter so
	// that it stays version 1. Requires ParticleEmitter. Presentation only, like the emitter: its fields are scene data, while
	// what it does to the particles is runtime state that is never hashed, and it never reads or writes the physics world.
	//   - The ground under a particle is the highest of the enabled grounds at its world X and Z: every effectively enabled
	//     Terrain whose heightfield loads (CollideTerrain; holes let particles through), the water that holds the point
	//     (CollideWater; Scene/WaterQueries.h, at the step's world time) and the horizontal plane at PlaneHeight (CollidePlane).
	//     Meshes are never collided. A particle below the ground after its move reaches it: Kill removes it; Bounce puts it on
	//     the surface with its velocity reflected about the ground's normal (the terrain triangle's, the water's, +Y), Bounce
	//     times its part along the normal and 1 - Friction times its part across it.
	//   - SubEmitter names an entity with a ParticleEmitter (null: none): each contact queues SubEmitCount particles on it,
	//     which it spawns at the contact point at the tick after the contact, with its own draws (project.validate's
	//     PARTICLE_SUBEMITTER_INVALID names a SubEmitter that holds no ParticleEmitter, or the emitter itself).
	//   - WindInfluence pulls each particle's horizontal velocity toward the scene Wind at its position, that share per second
	//     (0: no wind).
	struct ParticleWorldComponent
	{
		bool CollideTerrain = true;
		bool CollideWater = true;
		bool CollidePlane = false;
		float PlaneHeight = 0.0f; // world metres, [-MaxParticlePlaneHeight, MaxParticlePlaneHeight]
		ParticleCollisionResponse Response = ParticleCollisionResponse::Kill;
		float Bounce = 0.3f;        // [0, 1], along the normal
		float Friction = 0.2f;      // [0, 1], across it
		UUID SubEmitter{};          // EntityRef: an entity with a ParticleEmitter; null: none
		uint32_t SubEmitCount = 4;  // [MinParticleSubEmitCount, MaxParticleSubEmitCount]
		float WindInfluence = 0.0f; // per second, [0, MaxParticleWindInfluence]
	};

}
