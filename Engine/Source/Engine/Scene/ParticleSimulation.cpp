#include "EnginePCH.h"
#include "Engine/Scene/ParticleSimulation.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Hash.h"
#include "Engine/Scene/Wind.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <limits>

// The particle simulation of one emitter (ParticleSimulation.h; M26, stream P-A, Docs/Decisions/0037-m26-contract.md decision
// 5; M33's look, Docs/Decisions/0048-m33-particle-look.md decision 2). On the simulation path: IEEE-exact operations (+, -, *,
// /, sqrt, floor), DetMath and the emitter's two seeded Random streams only, so a step gives the same bits in every
// configuration. M61's world (Docs/Decisions/0082-m61-weather.md decision 3B) adds the wind (Scene/Wind.h, double
// precision) and the ground (terrains, Scene/WaterQueries.h's double arithmetic, a plane), with the same operations.

namespace Engine {

	namespace Utils {

		constexpr float TwoPi = 6.28318530717958647692f;
		constexpr float RadiansPerDegree = 0.0174532925199432957692f;
		constexpr float OneThird = 1.0f / 3.0f;

		// The draws a new particle's Shape takes, whatever the shape (unused ones are drawn all the same), so every particle
		// takes ShapeDraws + 3 draws and one emitter's stream repeats exactly.
		constexpr size_t ShapeDraws = 4;

		// Where a new particle starts and which way it moves, in the emitter's local space.
		struct ParticleSpawn
		{
			glm::vec3 Position{ 0.0f };
			glm::vec3 Direction{ 0.0f, 0.0f, -1.0f };
		};

		// A uniformly random unit vector from two uniform draws in [0, 1): z uniform in (-1, 1], the azimuth uniform.
		static glm::vec3 UniformDirection(float zDraw, float azimuthDraw)
		{
			const float z = 1.0f - 2.0f * zDraw;
			const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
			const SinCosResult<float> azimuth = DetMath::SinCos(TwoPi * azimuthDraw);
			return glm::vec3(radius * azimuth.Cos, radius * azimuth.Sin, z);
		}

		// The shape's start and direction from its ShapeDraws draws (ParticleEmitterShape's comments).
		static ParticleSpawn SpawnInShape(const ParticleEmitterComponent& emitter, const std::array<float, ShapeDraws>& draws)
		{
			ParticleSpawn spawn;
			switch (emitter.Shape)
			{
				case ParticleEmitterShape::Point:
					spawn.Direction = UniformDirection(draws[0], draws[1]);
					break;
				case ParticleEmitterShape::Sphere:
				{
					// Uniform in the ball: the radius goes with the cube root of a uniform draw.
					spawn.Direction = UniformDirection(draws[0], draws[1]);
					const float radius = emitter.ShapeRadius * DetMath::Pow(draws[2], OneThird);
					spawn.Position = spawn.Direction * radius;
					break;
				}
				case ParticleEmitterShape::Cone:
				{
					// Uniform on the base disc in the local XY plane, and uniform over the cap of directions within ConeAngle of -Z.
					const float discRadius = emitter.ShapeRadius * std::sqrt(draws[0]);
					const SinCosResult<float> around = DetMath::SinCos(TwoPi * draws[1]);
					spawn.Position = glm::vec3(discRadius * around.Cos, discRadius * around.Sin, 0.0f);
					const float cosAngle = DetMath::Cos(emitter.ConeAngle * RadiansPerDegree);
					const float cosTilt = 1.0f - draws[2] * (1.0f - cosAngle);
					const float sinTilt = std::sqrt(std::max(0.0f, 1.0f - cosTilt * cosTilt));
					const SinCosResult<float> azimuth = DetMath::SinCos(TwoPi * draws[3]);
					spawn.Direction = glm::vec3(sinTilt * azimuth.Cos, sinTilt * azimuth.Sin, -cosTilt);
					break;
				}
				case ParticleEmitterShape::Box:
					spawn.Position = glm::vec3((2.0f * draws[0] - 1.0f) * emitter.BoxHalfExtents.x, (2.0f * draws[1] - 1.0f) * emitter.BoxHalfExtents.y,
						(2.0f * draws[2] - 1.0f) * emitter.BoxHalfExtents.z);
					break;
			}
			return spawn;
		}

		// Uniform in [range.x, range.y] (range.x when the two are equal) from one draw in [0, 1).
		static float DrawInRange(const glm::vec2& range, float draw)
		{
			return range.x + (range.y - range.x) * draw;
		}

		// M33 (decision 2): the tag MakeParticleLookSeed hashes with the state's seed, "Look" in ASCII.
		constexpr uint64_t ParticleLookSeedTag = 0x6b6f6f4c;

		// A new particle (the header's draw order: shape, speed, lifetime, size, then, with a look, its angle, spin and frame
		// from the second stream), posed by `emitterWorld` in World space.
		static Particle SpawnParticle(const ParticleEmitterComponent& emitter, const ParticleLookComponent* look, const glm::mat4& emitterWorld,
			ParticleEmitterState& state)
		{
			Random& generator = state.Generator;
			std::array<float, ShapeDraws> draws{};
			for (float& draw : draws)
				draw = generator.NextFloat();
			const ParticleSpawn spawn = SpawnInShape(emitter, draws);
			const float speed = DrawInRange(emitter.Speed, generator.NextFloat());
			const float lifetime = DrawInRange(emitter.Lifetime, generator.NextFloat());
			const float size = DrawInRange(emitter.Size, generator.NextFloat());

			Particle particle;
			particle.Position = spawn.Position;
			particle.Velocity = spawn.Direction * speed;
			if (emitter.SimulationSpace == ParticleSimulationSpace::World)
			{
				particle.Position = glm::vec3(emitterWorld * glm::vec4(particle.Position, 1.0f));
				particle.Velocity = glm::vec3(emitterWorld * glm::vec4(particle.Velocity, 0.0f));
			}
			particle.PreviousPosition = particle.Position;
			particle.Age = 0.0f;
			particle.Lifetime = lifetime;
			particle.StartSize = size;
			if (look != nullptr)
			{
				particle.Rotation = DrawInRange(look->StartRotation, state.LookGenerator.NextFloat()) * RadiansPerDegree;
				particle.PreviousRotation = particle.Rotation;
				particle.Spin = DrawInRange(look->Spin, state.LookGenerator.NextFloat()) * RadiansPerDegree;
				particle.FrameDraw = state.LookGenerator.NextFloat();
			}
			particle.Serial = state.Emitted++;
			return particle;
		}

		static uint32_t SaturatingAdd(uint32_t value, uint64_t increment)
		{
			const uint64_t sum = static_cast<uint64_t>(value) + std::min<uint64_t>(increment, std::numeric_limits<uint32_t>::max());
			return static_cast<uint32_t>(std::min<uint64_t>(sum, std::numeric_limits<uint32_t>::max()));
		}

		// Emits up to `count` particles while fewer than `cap` live; the rest are dropped and counted in Capped (drawing nothing).
		static void Emit(const ParticleEmitterComponent& emitter, const ParticleLookComponent* look, const glm::mat4& emitterWorld, uint64_t count,
			size_t cap, ParticleEmitterState& state)
		{
			for (; count > 0 && state.Particles.size() < cap; --count)
				state.Particles.push_back(SpawnParticle(emitter, look, emitterWorld, state));
			state.Capped = SaturatingAdd(state.Capped, count);
		}

		// M61: emits up to `count` particles placed at the world point `point` (ParticleSimulation.h's step 2): a World
		// emitter's as if its world matrix's translation were the point, a Local emitter's at the point in its space
		// (`inverseWorld`) plus its shape's offset. The rest are dropped and counted in Capped.
		static uint32_t EmitAt(const ParticleEmitterComponent& emitter, const ParticleLookComponent* look, const glm::mat4& emitterWorld,
			const glm::mat4& inverseWorld, const glm::vec3& point, uint64_t count, size_t cap, ParticleEmitterState& state)
		{
			const bool world = emitter.SimulationSpace == ParticleSimulationSpace::World;
			glm::mat4 placed = emitterWorld;
			// M68 (decision 3I): a World emitter's particles are relative to its anchor, the world point exact less it.
			placed[3] = glm::vec4(world ? glm::vec3(glm::dvec3(point) - state.Anchor) : point, 1.0f);
			const glm::vec3 local = glm::vec3(inverseWorld * glm::vec4(point, 1.0f));
			uint32_t spawned = 0;
			for (; count > 0 && state.Particles.size() < cap; --count)
			{
				Particle particle = SpawnParticle(emitter, look, placed, state);
				if (!world)
				{
					particle.Position += local;
					particle.PreviousPosition = particle.Position;
				}
				state.Particles.push_back(particle);
				++spawned;
			}
			state.Capped = SaturatingAdd(state.Capped, count);
			return spawned;
		}

		// Whether every element of `matrix` is finite (an emitter's world matrix whose inverse the world tests can use).
		static bool IsFiniteMatrix(const glm::mat4& matrix)
		{
			for (int column = 0; column < 4; ++column)
			{
				for (int row = 0; row < 4; ++row)
				{
					if (!std::isfinite(matrix[column][row]))
						return false;
				}
			}
			return true;
		}

		// M61: a particle's velocity after a contact with a ground of unit normal `normal`: a particle moving into it keeps
		// `bounce` of its part along the normal, turned away, and 1 - `friction` of its part across it; one moving away keeps
		// its velocity.
		static glm::vec3 BounceVelocity(const glm::vec3& velocity, const glm::vec3& normal, float bounce, float friction)
		{
			const float into = velocity.x * normal.x + velocity.y * normal.y + velocity.z * normal.z;
			if (!(into < 0.0f))
				return velocity;
			const glm::vec3 along = normal * into;
			const glm::vec3 across = velocity - along;
			return across * (1.0f - friction) - along * bounce;
		}

		// The whole particles of a fractional count: at most 2^32 (a count only fields outside their ranges reach), none for a
		// count that is not a number.
		static uint64_t WholeParticles(float count)
		{
			constexpr float Limit = 4294967296.0f;
			if (!(count > 0.0f))
				return 0;
			return static_cast<uint64_t>(std::min(count, Limit));
		}

		// The 4 little-endian bytes of `value`.
		static void HashU32(XXH64Hasher& hasher, uint32_t value)
		{
			const std::array<std::byte, 4> bytes{ static_cast<std::byte>(value & 0xffU), static_cast<std::byte>((value >> 8) & 0xffU),
				static_cast<std::byte>((value >> 16) & 0xffU), static_cast<std::byte>((value >> 24) & 0xffU) };
			hasher.Update(bytes);
		}

		// The little-endian bits of `value`.
		static void HashFloat(XXH64Hasher& hasher, float value)
		{
			HashU32(hasher, std::bit_cast<uint32_t>(value));
		}

		static void HashVector(XXH64Hasher& hasher, const glm::vec3& value)
		{
			HashFloat(hasher, value.x);
			HashFloat(hasher, value.y);
			HashFloat(hasher, value.z);
		}

		// M68: the little-endian bits of each double of `value`.
		static void HashDoubleVector(XXH64Hasher& hasher, const glm::dvec3& value)
		{
			hasher.UpdateU64(std::bit_cast<uint64_t>(value.x));
			hasher.UpdateU64(std::bit_cast<uint64_t>(value.y));
			hasher.UpdateU64(std::bit_cast<uint64_t>(value.z));
		}

		// One over-life curve at `normalizedAge`: the first key's value at or before its Time, the last key's after its Time,
		// linear between keys; `fallback` without keys. A NaN age reads as 0.
		template<typename Key, typename T, typename Read>
		static T EvaluateCurve(const std::vector<Key>& keys, float normalizedAge, const T& fallback, Read read)
		{
			if (keys.empty())
				return fallback;
			const float age = normalizedAge >= 0.0f ? std::min(normalizedAge, 1.0f) : 0.0f;
			if (age <= keys.front().Time)
				return read(keys.front());
			for (size_t index = 0; index + 1 < keys.size(); ++index)
			{
				// Here age >= keys[index].Time, so the span below is positive.
				const Key& next = keys[index + 1];
				if (age < next.Time)
				{
					const Key& key = keys[index];
					const float fraction = (age - key.Time) / (next.Time - key.Time);
					const T from = read(key);
					return from + (read(next) - from) * fraction;
				}
			}
			return read(keys.back());
		}

	}

	glm::dvec3 SelectParticleAnchor(const glm::dvec3& translation, const glm::dvec3& anchor)
	{
		const glm::dvec3 offset = translation - anchor;
		if (std::abs(offset.x) <= ParticleAnchorGrid && std::abs(offset.y) <= ParticleAnchorGrid && std::abs(offset.z) <= ParticleAnchorGrid)
			return anchor;
		return glm::dvec3(ParticleAnchorGrid * std::round(translation.x / ParticleAnchorGrid), ParticleAnchorGrid * std::round(translation.y / ParticleAnchorGrid),
			ParticleAnchorGrid * std::round(translation.z / ParticleAnchorGrid));
	}

	uint64_t MakeParticleLookSeed(uint64_t seed)
	{
		XXH64Hasher hasher;
		hasher.UpdateU64(seed);
		hasher.UpdateU64(Utils::ParticleLookSeedTag);
		return hasher.Digest();
	}

	uint64_t MakeParticleEmitterSeed(UUID entity, uint32_t seed)
	{
		XXH64Hasher hasher;
		hasher.UpdateU64(entity.GetValue());
		hasher.UpdateU64(seed);
		return hasher.Digest();
	}

	std::optional<ParticleGround> FindParticleGround(const ParticleWorldComponent& particleWorld, const ParticleWorldContext& context, const glm::dvec3& point,
		double time)
	{
		std::optional<ParticleGround> ground;
		const auto take = [&ground](float height, const glm::vec3& normal)
		{
			if (!ground.has_value() || height > ground->Height)
				ground = ParticleGround{ .Height = height, .Normal = normal };
		};
		if (particleWorld.CollideTerrain)
		{
			for (const ParticleWorldTerrain& terrain : context.Terrains)
			{
				const Aabb& bounds = terrain.Bounds;
				if (!(point.x >= bounds.Min.x && point.x <= bounds.Max.x && point.z >= bounds.Min.z && point.z <= bounds.Max.z && point.y <= bounds.Max.y))
					continue;
				// M68 (decision 3I): in double, rounded once, so a point far from the origin keeps its place on the terrain. A point
				// that is a float (an unanchored particle's) takes the float product it took before M68.
				const glm::vec3 local = point == glm::dvec3(glm::vec3(point)) ? glm::vec3(terrain.InverseWorld * glm::vec4(glm::vec3(point), 1.0f))
																			  : glm::vec3(glm::dmat4(terrain.InverseWorld) * glm::dvec4(point, 1.0));
				const std::optional<TerrainSurfaceSample> surface =
					SampleValidatedTerrainSurface(*terrain.Heightfield, terrain.Extent, glm::vec2(local.x, local.z));
				if (!surface.has_value())
					continue;
				const glm::vec4 onSurface = terrain.World * glm::vec4(local.x, surface->Height, local.z, 1.0f);
				const glm::vec3 normal = terrain.NormalMatrix * surface->Normal;
				const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
				take(onSurface.y, length > 0.0f ? glm::vec3(normal.x / length, normal.y / length, normal.z / length) : glm::vec3(0.0f, 1.0f, 0.0f));
			}
		}
		if (particleWorld.CollideWater && point.y <= context.WaterCrest)
		{
			if (const std::optional<SceneWaterSample> water = SampleSceneWater(context.Waters, point, time); water.has_value())
				take(static_cast<float>(water->Height), glm::vec3(water->Normal));
		}
		if (particleWorld.CollidePlane)
			take(particleWorld.PlaneHeight, glm::vec3(0.0f, 1.0f, 0.0f));
		return ground;
	}

	void StepParticleEmitter(const ParticleEmitterComponent& emitter, const glm::mat4& posedWorld, float deltaTime, ParticleEmitterState& state,
		const ParticleLookComponent* look, ParticleStepWorld* world, const std::optional<glm::dvec3>& emitterTranslation)
	{
		ENGINE_CORE_ASSERT(std::isfinite(deltaTime) && deltaTime > 0.0f, "A particle step of {} s", deltaTime);
		ENGINE_CORE_ASSERT(world == nullptr || world->World == nullptr || world->Context != nullptr, "A ParticleWorld step needs its phase's context");
		if (look != nullptr)
			state.HasLook = true;

		// M61: the world the step meets. A Local emitter's particles reach it through its world matrix and that matrix's inverse;
		// one whose inverse is not finite meets nothing.
		const bool local = emitter.SimulationSpace == ParticleSimulationSpace::Local;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): a World emitter's anchor follows its precise
		// translation, its particles shifted by the anchor's exact move, and the step runs in the anchor's space: emitterWorld's
		// translation is the precise translation less the anchor, rounded once (the float translation itself at an anchor of 0
		// for a root, so the step is the one before M68).
		glm::mat4 emitterWorld = posedWorld;
		if (!local)
		{
			const glm::dvec3 translation = emitterTranslation.value_or(glm::dvec3(glm::vec3(posedWorld[3])));
			const glm::dvec3 anchor = SelectParticleAnchor(translation, state.Anchor);
			if (anchor != state.Anchor)
			{
				const glm::vec3 shift(state.Anchor - anchor);
				for (Particle& particle : state.Particles)
				{
					particle.Position += shift;
					particle.PreviousPosition += shift;
				}
				state.Anchor = anchor;
			}
			emitterWorld[3] = glm::vec4(glm::vec3(translation - state.Anchor), 1.0f);
		}
		const glm::mat4 inverseWorld = glm::affineInverse(emitterWorld);
		const ParticleWorldComponent* particleWorld = world != nullptr ? world->World : nullptr;
		const ParticleWorldContext* context = world != nullptr ? world->Context : nullptr;
		if (particleWorld != nullptr && (context == nullptr || (local && !Utils::IsFiniteMatrix(inverseWorld))))
			particleWorld = nullptr;
		const glm::mat3 toWorld = glm::mat3(emitterWorld);
		const glm::mat3 fromWorld = glm::mat3(inverseWorld);
		const WindComponent* wind = particleWorld != nullptr && particleWorld->WindInfluence > 0.0f && context->Wind.has_value() ? &*context->Wind : nullptr;
		const float windShare = std::min(1.0f, (particleWorld != nullptr ? particleWorld->WindInfluence : 0.0f) * deltaTime);
		const double time = world != nullptr ? world->Time : 0.0;
		const bool collides = particleWorld != nullptr && (particleWorld->CollideTerrain || particleWorld->CollideWater || particleWorld->CollidePlane);

		// 1. Integrate and age every live particle; those that reach their lifetime die, the survivors keeping their order.
		// M61: the wind after the drag, the ground after the move; a killed particle's age is set past its lifetime, so the
		// removal below takes it with those that died of age.
		const float drag = std::max(0.0f, 1.0f - emitter.Drag * deltaTime);
		const glm::vec3 acceleration = emitter.Acceleration * deltaTime;
		for (Particle& particle : state.Particles)
		{
			particle.PreviousPosition = particle.Position;
			particle.Velocity += acceleration;
			particle.Velocity *= drag;
			if (wind != nullptr)
			{
				// M68: a World particle's world position is its anchor plus its position, in double.
				const glm::dvec3 position = local ? glm::dvec3(glm::vec3(emitterWorld * glm::vec4(particle.Position, 1.0f))) : state.Anchor + glm::dvec3(particle.Position);
				const glm::vec3 blow = glm::vec3(SampleWind(*wind, position, time));
				glm::vec3 velocity = local ? toWorld * particle.Velocity : particle.Velocity;
				velocity.x += (blow.x - velocity.x) * windShare;
				velocity.z += (blow.z - velocity.z) * windShare;
				particle.Velocity = local ? fromWorld * velocity : velocity;
			}
			particle.Position += particle.Velocity * deltaTime;
			particle.Age += deltaTime;
			particle.PreviousRotation = particle.Rotation;
			particle.Rotation += particle.Spin * deltaTime;
			if (!collides || !(particle.Age < particle.Lifetime))
				continue;
			const glm::dvec3 position = local ? glm::dvec3(glm::vec3(emitterWorld * glm::vec4(particle.Position, 1.0f))) : state.Anchor + glm::dvec3(particle.Position);
			const std::optional<ParticleGround> ground = FindParticleGround(*particleWorld, *context, position, time);
			if (!ground.has_value() || !(position.y < static_cast<double>(ground->Height)))
				continue;
			// The contact as a world point (a float, as a positioned emit takes it), and for a World particle in its anchor's space.
			const glm::vec3 contact(glm::dvec3(position.x, static_cast<double>(ground->Height), position.z));
			world->Contacts.push_back(contact);
			if (particleWorld->Response == ParticleCollisionResponse::Kill)
			{
				particle.Age = std::numeric_limits<float>::infinity();
				continue;
			}
			const glm::vec3 velocity = Utils::BounceVelocity(local ? toWorld * particle.Velocity : particle.Velocity, ground->Normal,
				particleWorld->Bounce, particleWorld->Friction);
			particle.Position = local ? glm::vec3(inverseWorld * glm::vec4(contact, 1.0f))
									  : glm::vec3(particle.Position.x, static_cast<float>(static_cast<double>(ground->Height) - state.Anchor.y), particle.Position.z);
			particle.Velocity = local ? fromWorld * velocity : velocity;
		}
		std::erase_if(state.Particles, [](const Particle& particle)
		{
			return particle.Age >= particle.Lifetime;
		});

		// 2. Emission: the cycle's burst and rate while the cycle runs, then the queued emits whatever the cycle says.
		const size_t cap = std::min(emitter.MaxParticles, MaxParticlesPerEmitter);
		const bool cycling = emitter.Playing && (emitter.Loop || state.Cycles == 0);
		if (cycling)
		{
			if (state.CycleTime == 0.0f)
				Utils::Emit(emitter, look, emitterWorld, emitter.Burst, cap, state);
			if (std::isfinite(emitter.Rate) && emitter.Rate > 0.0f)
			{
				state.EmitAccumulator += emitter.Rate * deltaTime;
				const float whole = std::floor(state.EmitAccumulator);
				state.EmitAccumulator -= whole;
				Utils::Emit(emitter, look, emitterWorld, Utils::WholeParticles(whole), cap, state);
			}
		}
		const uint32_t pending = state.PendingEmits;
		state.PendingEmits = 0;
		Utils::Emit(emitter, look, emitterWorld, pending, cap, state);
		// M61: then the positioned emits queued before the step's tick, in order; later ones wait.
		if (!state.PositionedEmits.empty())
		{
			const uint64_t tick = world != nullptr ? world->Tick : std::numeric_limits<uint64_t>::max();
			size_t kept = 0;
			for (size_t index = 0; index < state.PositionedEmits.size(); ++index)
			{
				const ParticlePositionedEmit entry = state.PositionedEmits[index];
				if (entry.Tick >= tick)
				{
					state.PositionedEmits[kept++] = entry;
					continue;
				}
				const uint32_t spawned = Utils::EmitAt(emitter, look, emitterWorld, inverseWorld, entry.Position, entry.Count, cap, state);
				if (world != nullptr)
					world->SubEmitted = Utils::SaturatingAdd(world->SubEmitted, spawned);
			}
			state.PositionedEmits.resize(kept);
		}

		// 3. The cycle: a looping emitter restarts at exactly 0 (so every cycle bursts), a one-shot one stays at Duration.
		if (cycling)
		{
			state.CycleTime += deltaTime;
			if (state.CycleTime >= emitter.Duration)
			{
				state.Cycles = Utils::SaturatingAdd(state.Cycles, 1);
				state.CycleTime = emitter.Loop ? 0.0f : emitter.Duration;
			}
		}
		++state.Steps;
	}

	glm::vec4 EvaluateParticleColor(const ParticleEmitterComponent& emitter, float normalizedAge)
	{
		return Utils::EvaluateCurve(emitter.ColorOverLife, normalizedAge, glm::vec4(1.0f), [](const ParticleColorKey& key)
		{
			return key.Color;
		});
	}

	float EvaluateParticleSize(const ParticleEmitterComponent& emitter, float normalizedAge)
	{
		return Utils::EvaluateCurve(emitter.SizeOverLife, normalizedAge, 1.0f, [](const ParticleSizeKey& key)
		{
			return key.Size;
		});
	}

	uint64_t ComputeParticleDigest(const ParticleEmitterState& state)
	{
		XXH64Hasher hasher;
		hasher.UpdateU64(state.Particles.size());
		for (const Particle& particle : state.Particles)
		{
			Utils::HashVector(hasher, particle.Position);
			Utils::HashVector(hasher, particle.PreviousPosition);
			Utils::HashVector(hasher, particle.Velocity);
			Utils::HashFloat(hasher, particle.Age);
			Utils::HashFloat(hasher, particle.Lifetime);
			Utils::HashFloat(hasher, particle.StartSize);
		}
		for (const uint64_t word : state.Generator.GetState())
			hasher.UpdateU64(word);
		Utils::HashFloat(hasher, state.CycleTime);
		Utils::HashU32(hasher, state.Cycles);
		Utils::HashFloat(hasher, state.EmitAccumulator);
		Utils::HashU32(hasher, state.PendingEmits);
		hasher.UpdateU64(state.Steps);
		// M33 (decision 2): the look's part, only for a state a ParticleLook has stepped, so M26's digests keep their values.
		if (state.HasLook)
		{
			for (const Particle& particle : state.Particles)
			{
				Utils::HashFloat(hasher, particle.Rotation);
				Utils::HashFloat(hasher, particle.PreviousRotation);
				Utils::HashFloat(hasher, particle.Spin);
				Utils::HashFloat(hasher, particle.FrameDraw);
			}
			for (const uint64_t word : state.LookGenerator.GetState())
				hasher.UpdateU64(word);
		}
		// M61 (decision 3B): the pending positioned emits, only when there are any, so M26's and M33's digests keep their values.
		if (!state.PositionedEmits.empty())
		{
			hasher.UpdateU64(state.PositionedEmits.size());
			for (const ParticlePositionedEmit& entry : state.PositionedEmits)
			{
				Utils::HashVector(hasher, entry.Position);
				hasher.UpdateU64(entry.Tick);
				Utils::HashU32(hasher, entry.Count);
			}
		}
		// M68 (decision 3I): the anchor, only away from home, so a state at home hashes as before M68.
		if (state.Anchor != glm::dvec3(0.0))
			Utils::HashDoubleVector(hasher, state.Anchor);
		return hasher.Digest();
	}

}
