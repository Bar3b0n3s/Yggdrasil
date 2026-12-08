#include "TestsPCH.h"

#include "Engine/Scene/ParticleSimulation.h"
#include "Engine/Scene/ParticleSystem.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleStateComponent.h"
#include "Engine/Scene/Components/ParticleWorldComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scene/WaterQueries.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// M61's ParticleWorld (Docs/Decisions/0082-m61-weather.md decision 3B): the collisions with terrains, holes, a plane and the
// water, the bounce, the wind, the positioned sub-emits and their digest (Scene/ParticleSimulation.h), and the Particles
// phase's tick-major stepping that spawns a sub-emit at the tick after its contact (Scene/ParticleSystem.h).

namespace Engine {

	namespace {

		constexpr float FixedDelta = 1.0f / 60.0f;

		// A 9 x 9 terrain 8 m square at the origin, flat at 1 m (16384 of a 4 m HeightScale), the triangles round sample (6, 6)
		// a hole (world (6, 6) and around).
		Ref<HeightfieldData> MakeHoledField()
		{
			Ref<HeightfieldData> field = CreateRef<HeightfieldData>(MakeFlatHeightfield(9, 16384));
			field->Holes.assign(81, 0);
			field->Holes[6 + 9 * 6] = 1;
			return field;
		}

		ParticleWorldTerrain MakeWorldTerrain(Ref<HeightfieldData> field, const glm::mat4& world)
		{
			const glm::mat4 inverse = glm::affineInverse(world);
			Aabb bounds;
			for (int corner = 0; corner < 8; ++corner)
				bounds.Extend(glm::vec3(world * glm::vec4((corner & 1) != 0 ? 8.0f : 0.0f, (corner & 2) != 0 ? 4.0f : 0.0f, (corner & 4) != 0 ? 8.0f : 0.0f, 1.0f)));
			return ParticleWorldTerrain{ .Heightfield = std::move(field),
				.Extent = TerrainExtent{ .Size = glm::vec2(8.0f), .HeightScale = 4.0f },
				.World = world,
				.InverseWorld = inverse,
				.NormalMatrix = glm::transpose(glm::mat3(inverse)),
				.Bounds = bounds };
		}

		// A calm Ocean at `height`.
		ResolvedWater MakeOcean(float height)
		{
			return ResolveWater(WaterComponent{}, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, height, 0.0f)), UUID(0x5ea));
		}

		// One particle that falls from where the emitter stands, at rest, under gravity, for a long life.
		ParticleEmitterComponent MakeDropper()
		{
			ParticleEmitterComponent emitter;
			emitter.Rate = 0.0f;
			emitter.Burst = 1;
			emitter.MaxParticles = 4;
			emitter.Loop = false;
			emitter.Shape = ParticleEmitterShape::Box;
			emitter.BoxHalfExtents = glm::vec3(0.0f);
			emitter.Speed = glm::vec2(0.0f);
			emitter.Lifetime = glm::vec2(100.0f);
			emitter.Acceleration = glm::vec3(0.0f, -10.0f, 0.0f);
			emitter.Drag = 0.0f;
			return emitter;
		}

		struct DropResult
		{
			ParticleEmitterState State{ 0 };
			std::vector<glm::vec3> Contacts{};
			uint32_t FirstContactStep = 0; // 0: none
		};

		// `steps` steps of `emitter` at `start` meeting `particleWorld` in `context`.
		// `steps` steps of `emitter` under `world` with `particleWorld` in `context`.
		DropResult DropUnder(const ParticleEmitterComponent& emitter, const glm::mat4& world, const ParticleWorldComponent& particleWorld,
			const ParticleWorldContext& context, uint32_t steps)
		{
			DropResult result;
			result.State = ParticleEmitterState(MakeParticleEmitterSeed(UUID(0x61), emitter.Seed));
			ParticleStepWorld stepWorld{ .World = &particleWorld, .Context = &context };
			for (uint32_t step = 1; step <= steps; ++step)
			{
				stepWorld.Tick = step;
				stepWorld.Time = static_cast<double>(step) * FixedDelta;
				stepWorld.Contacts.clear();
				StepParticleEmitter(emitter, world, FixedDelta, result.State, nullptr, &stepWorld);
				if (!stepWorld.Contacts.empty() && result.FirstContactStep == 0)
					result.FirstContactStep = step;
				result.Contacts.insert(result.Contacts.end(), stepWorld.Contacts.begin(), stepWorld.Contacts.end());
			}
			return result;
		}

		DropResult Drop(const ParticleEmitterComponent& emitter, const glm::vec3& start, const ParticleWorldComponent& particleWorld,
			const ParticleWorldContext& context, uint32_t steps)
		{
			return DropUnder(emitter, glm::translate(glm::mat4(1.0f), start), particleWorld, context, steps);
		}

		// A fountain that meets a ParticleWorld: a cone of fast particles under gravity, a burst and a rate.
		ParticleEmitterComponent MakeWorldFountain()
		{
			ParticleEmitterComponent emitter;
			emitter.Rate = 90.0f;
			emitter.Burst = 12;
			emitter.MaxParticles = 400;
			emitter.Seed = 61;
			emitter.Speed = glm::vec2(2.0f, 6.0f);
			emitter.Lifetime = glm::vec2(2.0f, 4.0f);
			emitter.ConeAngle = 35.0f;
			emitter.Acceleration = glm::vec3(0.0f, -9.81f, 0.0f);
			emitter.Drag = 0.1f;
			return emitter;
		}

		// The live digest of `entity`'s emitter after its last phase.
		std::string DigestOf(const Entity& entity)
		{
			const std::optional<uint64_t> digest = FindParticleDigest(entity);
			REQUIRE(digest.has_value());
			return std::format("{:016x}", *digest);
		}

	}

	TEST_SUITE("Scene")
	{
		// Decision 3B: a particle below the ground after its move is a contact at the surface under it; Kill removes it, Bounce
		// puts it on the surface with its velocity reflected; a terrain's hole lets it through; the plane and the water stop it.
		TEST_CASE("ParticleSimulation: a ParticleWorld kills or bounces a particle at a terrain, lets it through a hole, and stops it at a plane and at the water")
		{
			ParticleWorldContext context;
			context.Terrains.push_back(MakeWorldTerrain(MakeHoledField(), glm::mat4(1.0f)));
			const std::optional<float> surface = SampleTerrainHeight(*context.Terrains[0].Heightfield, context.Terrains[0].Extent, glm::vec2(2.25f, 1.75f));
			REQUIRE(surface.has_value());
			const float ground = *surface;
			const ParticleEmitterComponent emitter = MakeDropper();

			// Kill: the particle falls from 3 m and dies on the terrain, its contact on the surface under it.
			const ParticleWorldComponent kill{ .CollideWater = false };
			const DropResult killed = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), kill, context, 90);
			REQUIRE(killed.FirstContactStep > 0);
			REQUIRE(killed.Contacts.size() == 1);
			CHECK(killed.Contacts[0] == glm::vec3(2.25f, ground, 1.75f));
			CHECK(killed.State.Particles.empty());

			// Bounce: on the surface at the contact, moving up at half its speed into the ground, sliding nowhere.
			const ParticleWorldComponent bounce{ .CollideWater = false, .Response = ParticleCollisionResponse::Bounce, .Bounce = 0.5f, .Friction = 0.0f };
			const DropResult bounced = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), bounce, context, killed.FirstContactStep);
			REQUIRE(bounced.Contacts.size() == 1);
			REQUIRE(bounced.State.Particles.size() == 1);
			const Particle& particle = bounced.State.Particles[0];
			CHECK(particle.Position == glm::vec3(2.25f, ground, 1.75f));
			const DropResult before = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), ParticleWorldComponent{ .CollideTerrain = false, .CollideWater = false },
				context, killed.FirstContactStep);
			REQUIRE(before.State.Particles.size() == 1);
			CHECK(particle.Velocity.y == -0.5f * before.State.Particles[0].Velocity.y);
			CHECK(particle.Velocity.x == 0.0f);
			CHECK(particle.Velocity.z == 0.0f);

			// A hole: the particle falls through the terrain where the triangles round sample (6, 6) are holes.
			const DropResult through = Drop(emitter, glm::vec3(6.0f, 3.0f, 6.0f), kill, context, 90);
			CHECK(through.Contacts.empty());
			REQUIRE(through.State.Particles.size() == 1);
			CHECK(through.State.Particles[0].Position.y < ground - 1.0f);

			// The plane: below the hole the plane at -2 m stops it.
			const ParticleWorldComponent plane{ .CollideWater = false, .CollidePlane = true, .PlaneHeight = -2.0f };
			const DropResult planed = Drop(emitter, glm::vec3(6.0f, 3.0f, 6.0f), plane, context, 120);
			REQUIRE(planed.Contacts.size() == 1);
			CHECK(planed.Contacts[0] == glm::vec3(6.0f, -2.0f, 6.0f));
			CHECK(planed.State.Particles.empty());

			// The water: a calm Ocean at 1.5 m, above the terrain, stops it there; with CollideWater off the terrain does.
			context.Waters.Ocean = MakeOcean(1.5f);
			context.WaterCrest = 1.5;
			const DropResult wet = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), ParticleWorldComponent{}, context, 90);
			REQUIRE(wet.Contacts.size() == 1);
			CHECK(wet.Contacts[0] == glm::vec3(2.25f, 1.5f, 1.75f));
			const DropResult dry = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), kill, context, 90);
			REQUIRE(dry.Contacts.size() == 1);
			CHECK(dry.Contacts[0].y == ground);

			// Off every ground (no collision flag set), nothing is met.
			const DropResult free = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), ParticleWorldComponent{ .CollideTerrain = false, .CollideWater = false }, context, 90);
			CHECK(free.Contacts.empty());
			CHECK(free.State.Particles.size() == 1);
		}

		// Decision 3B: after the drag and before the move, a particle's horizontal velocity takes min(1, WindInfluence dt) of its
		// difference from the wind at its position; its vertical velocity is untouched. A Local emitter's particles are blown in
		// world space, and neither no wind nor WindInfluence 0 changes anything.
		TEST_CASE("ParticleSimulation: WindInfluence pulls a particle's horizontal velocity toward the scene wind")
		{
			ParticleWorldContext context;
			context.Wind = WindComponent{ .Direction = glm::vec3(1.0f, 0.0f, 0.0f), .Strength = 6.0f, .GustStrength = 0.0f, .GustFrequency = 0.0f, .Turbulence = 0.0f };
			ParticleEmitterComponent emitter = MakeDropper();
			emitter.Acceleration = glm::vec3(0.0f, -1.0f, 0.0f);
			const ParticleWorldComponent blown{ .CollideTerrain = false, .CollideWater = false, .WindInfluence = 3.0f };

			// The burst spawns at step 1 after step 1's move, so step 2 is the first to blow it.
			const DropResult once = Drop(emitter, glm::vec3(0.0f, 10.0f, 0.0f), blown, context, 2);
			REQUIRE(once.State.Particles.size() == 1);
			const float share = std::min(1.0f, 3.0f * FixedDelta);
			CHECK(once.State.Particles[0].Velocity.x == doctest::Approx(6.0f * share));
			CHECK(once.State.Particles[0].Velocity.z == 0.0f);
			CHECK(once.State.Particles[0].Velocity.y == doctest::Approx(-1.0f * FixedDelta));
			const DropResult settled = Drop(emitter, glm::vec3(0.0f, 10.0f, 0.0f), blown, context, 600);
			REQUIRE(settled.State.Particles.size() == 1);
			CHECK(settled.State.Particles[0].Velocity.x == doctest::Approx(6.0f).epsilon(0.001));

			// WindInfluence 0, and no wind, leave the particle falling straight.
			CHECK(Drop(emitter, glm::vec3(0.0f, 10.0f, 0.0f), ParticleWorldComponent{ .CollideTerrain = false, .CollideWater = false }, context, 60)
					  .State.Particles[0]
					  .Velocity.x
				== 0.0f);
			const ParticleWorldContext calm;
			CHECK(Drop(emitter, glm::vec3(0.0f, 10.0f, 0.0f), blown, calm, 60).State.Particles[0].Velocity.x == 0.0f);

			// A Local emitter turned a quarter about +Y: world +X is its local -Z, so its particles' local velocity goes to -Z.
			emitter.SimulationSpace = ParticleSimulationSpace::Local;
			ParticleEmitterState state(MakeParticleEmitterSeed(UUID(0x62), emitter.Seed));
			const glm::mat4 turned = glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			ParticleStepWorld stepWorld{ .World = &blown, .Context = &context };
			for (uint32_t step = 1; step <= 600; ++step)
			{
				stepWorld.Tick = step;
				stepWorld.Time = step * FixedDelta;
				StepParticleEmitter(emitter, turned, FixedDelta, state, nullptr, &stepWorld);
			}
			REQUIRE(state.Particles.size() == 1);
			CHECK(state.Particles[0].Velocity.z == doctest::Approx(-6.0f).epsilon(0.001));
			const glm::vec3 worldVelocity = glm::mat3(turned) * state.Particles[0].Velocity;
			CHECK(worldVelocity.x == doctest::Approx(6.0f).epsilon(0.001));
			CHECK(worldVelocity.z == doctest::Approx(0.0f).epsilon(0.001));
		}

		// The acceptance "both unit runs": the digest committed from Debug and confirmed in Release; FeatureTest's Weather suite
		// pins its ParticleWorld emitters' digests in the Editor, Release and Dist runs (decision 3K). A fountain over the holed
		// terrain, an Ocean with a wave, a plane and a gusting wind bounces, kills and sub-emits onto itself through positioned
		// emits queued by hand, so every part of the digest is in it.
		TEST_CASE("ParticleSimulation: an emitter with a ParticleWorld hashes to its committed digest in every configuration")
		{
			ParticleWorldContext context;
			context.Terrains.push_back(MakeWorldTerrain(MakeHoledField(), glm::translate(glm::mat4(1.0f), glm::vec3(-4.0f, 0.0f, -4.0f))));
			WaterComponent ocean;
			ocean.Waves = { WaterWave{ .Direction = 30.0f, .Wavelength = 6.0f, .Amplitude = 0.2f, .Steepness = 0.4f } };
			context.Waters.Ocean = ResolveWater(ocean, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.5f, 0.0f)), UUID(0x5eb));
			context.WaterCrest = 0.7;
			context.Wind = WindComponent{ .Direction = glm::vec3(1.0f, 0.0f, 1.0f), .Strength = 4.0f, .GustStrength = 3.0f, .GustFrequency = 0.5f, .Turbulence = 0.5f };
			const ParticleWorldComponent particleWorld{ .CollidePlane = true,
				.PlaneHeight = -1.0f,
				.Response = ParticleCollisionResponse::Bounce,
				.Bounce = 0.4f,
				.Friction = 0.3f,
				.WindInfluence = 1.5f };
			const ParticleEmitterComponent emitter = MakeWorldFountain();
			ParticleEmitterState state(MakeParticleEmitterSeed(UUID(0x7a1c3e5f20b4d608), emitter.Seed));
			ParticleStepWorld stepWorld{ .World = &particleWorld, .Context = &context };
			uint32_t contacts = 0;
			for (uint32_t step = 1; step <= 240; ++step)
			{
				const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(0.05f * static_cast<float>(step) - 3.0f, 2.0f, 0.5f));
				stepWorld.Tick = step;
				stepWorld.Time = static_cast<double>(step) * FixedDelta;
				stepWorld.Contacts.clear();
				StepParticleEmitter(emitter, world, FixedDelta, state, nullptr, &stepWorld);
				contacts += static_cast<uint32_t>(stepWorld.Contacts.size());
				// The first contact of every tenth step sub-emits two particles back onto the fountain, at the next step.
				if (step % 10 == 0 && !stepWorld.Contacts.empty())
					state.PositionedEmits.push_back(ParticlePositionedEmit{ .Position = stepWorld.Contacts[0], .Tick = step, .Count = 2 });
			}
			CHECK(contacts > 0);
			CHECK_FALSE(state.Particles.empty());
			// A pending one, which the digest covers.
			state.PositionedEmits.push_back(ParticlePositionedEmit{ .Position = glm::vec3(0.5f, -1.0f, 0.25f), .Tick = 241, .Count = 3 });
			CHECK(std::format("{:016x}", ComputeParticleDigest(state)) == std::string("e292146dd0fe964e"));
		}

		// Decision 3B: tick-major stepping keeps an emitter's own steps, so an emitter without a ParticleWorld, stepped by the
		// phase with others and over frames of several ticks, holds the particles of StepParticleEmitter run tick by tick.
		TEST_CASE("ParticleSystem: an emitter without a ParticleWorld steps and hashes as before")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity first = scene.CreateEntityWithID(UUID(0x6101), "First");
			first.AddComponent<ParticleEmitterComponent>(MakeWorldFountain());
			Entity second = scene.CreateEntityWithID(UUID(0x6102), "Second");
			ParticleEmitterComponent other = MakeWorldFountain();
			other.Seed = 5;
			other.Shape = ParticleEmitterShape::Sphere;
			second.AddComponent<ParticleEmitterComponent>(other);
			second.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.0f, 1.0f, -2.0f);
			});
			ParticleSystem system(FixedDelta);
			// Frames of 1, 3 and 5 ticks: anchored at tick 0, then stepped to 1, 4, 9, ..., 99.
			system.Step(scene, 0);
			uint64_t tick = 0;
			for (uint64_t frame = 0; tick < 99; ++frame)
			{
				tick = std::min<uint64_t>(99, tick + 1 + 2 * (frame % 3));
				system.Step(scene, tick);
			}
			CHECK(system.GetStats().Collisions == 0);
			CHECK(system.GetStats().SubEmits == 0);
			for (const auto& [entity, component] : { std::pair{ first, MakeWorldFountain() }, std::pair{ second, other } })
			{
				ParticleEmitterState reference(MakeParticleEmitterSeed(entity.GetUUID(), component.Seed));
				const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
				for (uint32_t step = 0; step < 99; ++step)
					StepParticleEmitter(component, world, FixedDelta, reference);
				CHECK(std::format("{:016x}", ComputeParticleDigest(reference)) == DigestOf(entity));
			}
		}

		// Decision 3B: a contact at tick k queues the sub-emits on the sub-emitter's state, stamped with k, and the sub-emitter
		// spawns them at its first step after k: the tick after the contact whether it comes before or after the contact's
		// emitter in canonical order, and whatever ticks the frames run.
		TEST_CASE("ParticleSystem: a sub-emit spawns at the tick after its contact, whatever the frames and the emitters' order")
		{
			// The run: a dropper over the plane, killed there, sub-emitting 3 particles on a still splash emitter.
			const auto run = [](bool splashFirst, uint64_t ticksPerFrame, uint64_t& contactTick, uint64_t& spawnTick)
			{
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				const auto addSplash = [&scene]()
				{
					Entity splash = scene.CreateEntityWithID(UUID(0x5a1), "Splash");
					ParticleEmitterComponent emitter;
					emitter.Playing = false;
					emitter.Rate = 0.0f;
					emitter.Burst = 0;
					emitter.Seed = 3;
					emitter.Shape = ParticleEmitterShape::Sphere;
					emitter.ShapeRadius = 0.1f;
					emitter.Lifetime = glm::vec2(30.0f);
					emitter.Speed = glm::vec2(0.0f);
					splash.AddComponent<ParticleEmitterComponent>(emitter);
					return splash;
				};
				const auto addRain = [&scene]()
				{
					Entity rain = scene.CreateEntityWithID(UUID(0x5a2), "Rain");
					rain.Patch<TransformComponent>([](TransformComponent& transform)
					{
						transform.Translation = glm::vec3(1.0f, 1.0f, 0.0f);
					});
					rain.AddComponent<ParticleEmitterComponent>(MakeDropper());
					rain.AddComponent<ParticleWorldComponent>(
						ParticleWorldComponent{ .CollideTerrain = false, .CollideWater = false, .CollidePlane = true, .SubEmitter = UUID(0x5a1), .SubEmitCount = 3 });
					return rain;
				};
				Entity splash = splashFirst ? addSplash() : addRain();
				Entity rain = splashFirst ? addRain() : addSplash();
				if (!splashFirst)
					std::swap(splash, rain);
				// The emitters' canonical order is their creation order: the splash before the rain, or after it.
				REQUIRE_FALSE(scene.GetCanonicalOrder().empty());
				CHECK(scene.GetCanonicalOrder().front() == (splashFirst ? UUID(0x5a1) : UUID(0x5a2)));
				ParticleSystem system(FixedDelta);
				system.Step(scene, 0);
				contactTick = 0;
				spawnTick = 0;
				for (uint64_t tick = ticksPerFrame; tick <= 60; tick += ticksPerFrame)
				{
					system.Step(scene, tick);
					if (contactTick == 0 && system.GetStats().Collisions > 0)
						contactTick = tick;
					if (spawnTick == 0 && system.GetStats().SubEmits > 0)
						spawnTick = tick;
				}
				CHECK(rain.GetComponent<ParticleStateComponent>().State.Particles.empty());
				const ParticleEmitterState& state = splash.GetComponent<ParticleStateComponent>().State;
				CHECK(state.PositionedEmits.empty());
				REQUIRE(state.Particles.size() == 3);
				for (const Particle& particle : state.Particles)
					CHECK(glm::length(particle.Position - glm::vec3(1.0f, 0.0f, 0.0f)) <= 0.1f + 1e-4f);
				return DigestOf(splash);
			};
			uint64_t contact = 0;
			uint64_t spawn = 0;
			const std::string reference = run(true, 1, contact, spawn);
			// The dropper falls 1 m at 10 m/s^2 from its burst at tick 1: below the plane after its 27th step, at tick 28.
			CHECK(contact == 28);
			CHECK(spawn == contact + 1);
			run(false, 1, contact, spawn);
			CHECK(contact == 28);
			CHECK(spawn == 29);
			for (const uint64_t frames : { 2u, 3u, 4u, 5u })
			{
				CAPTURE(frames);
				CHECK(run(true, frames, contact, spawn) == reference);
				CHECK(run(false, frames, contact, spawn) == reference);
			}
		}

		// Decision 3B (the W61.1 review's finding 2): a Local emitter's particles meet the ground in world space through its world
		// matrix, and a bounce puts the particle back in the emitter's space at the contact, its velocity reflected there.
		TEST_CASE("ParticleSimulation: a Local emitter's particles meet the ground in world space, the bounce taken back into its space")
		{
			ParticleWorldContext context;
			context.Terrains.push_back(MakeWorldTerrain(MakeHoledField(), glm::mat4(1.0f)));
			const std::optional<float> surface = SampleTerrainHeight(*context.Terrains[0].Heightfield, context.Terrains[0].Extent, glm::vec2(2.25f, 1.75f));
			REQUIRE(surface.has_value());
			ParticleEmitterComponent emitter = MakeDropper();
			emitter.SimulationSpace = ParticleSimulationSpace::Local;
			const ParticleWorldComponent bounce{ .CollideWater = false, .Response = ParticleCollisionResponse::Bounce, .Bounce = 0.5f, .Friction = 0.0f };
			const DropResult killed = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), ParticleWorldComponent{ .CollideWater = false }, context, 90);
			REQUIRE(killed.FirstContactStep > 0);
			REQUIRE(killed.Contacts.size() == 1);
			CHECK(killed.Contacts[0] == glm::vec3(2.25f, *surface, 1.75f));
			CHECK(killed.State.Particles.empty());

			const DropResult bounced = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), bounce, context, killed.FirstContactStep);
			const DropResult before = Drop(emitter, glm::vec3(2.25f, 3.0f, 1.75f), ParticleWorldComponent{ .CollideTerrain = false, .CollideWater = false },
				context, killed.FirstContactStep);
			REQUIRE(bounced.State.Particles.size() == 1);
			REQUIRE(before.State.Particles.size() == 1);
			// In the emitter's space: the contact less the emitter's translation.
			const Particle& particle = bounced.State.Particles[0];
			CHECK(particle.Position.x == doctest::Approx(0.0f));
			CHECK(particle.Position.y == doctest::Approx(*surface - 3.0f));
			CHECK(particle.Position.z == doctest::Approx(0.0f));
			CHECK(particle.Velocity.y == doctest::Approx(-0.5f * before.State.Particles[0].Velocity.y));

			// The W61.2 review's finding 6: under a matrix turned 30 degrees about Z and scaled by 2, the local gravity falls
			// slanted in world space; the bounce reflects the world velocity (Bounce 0.5 along the flat ground's +Y, 1 - Friction
			// 0.8 across it) and carries it back into the emitter's space, the particle at the world contact.
			const glm::mat4 turned = glm::translate(glm::mat4(1.0f), glm::vec3(2.25f, 3.0f, 1.75f))
				* glm::rotate(glm::mat4(1.0f), glm::radians(30.0f), glm::vec3(0.0f, 0.0f, 1.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
			const glm::mat3 toWorld(turned);
			const ParticleWorldComponent slantedBounce{ .CollideWater = false, .Response = ParticleCollisionResponse::Bounce, .Bounce = 0.5f, .Friction = 0.2f };
			const DropResult slantedKill = DropUnder(emitter, turned, ParticleWorldComponent{ .CollideWater = false }, context, 90);
			REQUIRE(slantedKill.FirstContactStep > 0);
			REQUIRE(slantedKill.Contacts.size() == 1);
			const DropResult slanted = DropUnder(emitter, turned, slantedBounce, context, slantedKill.FirstContactStep);
			const DropResult slantedBefore = DropUnder(emitter, turned, ParticleWorldComponent{ .CollideTerrain = false, .CollideWater = false }, context,
				slantedKill.FirstContactStep);
			REQUIRE(slanted.State.Particles.size() == 1);
			REQUIRE(slantedBefore.State.Particles.size() == 1);
			const glm::vec3 contact = slantedKill.Contacts[0];
			CHECK(contact.x > 2.25f + 0.5f); // the fall leaned toward +X
			const glm::vec3 worldPosition(turned * glm::vec4(slanted.State.Particles[0].Position, 1.0f));
			CHECK(worldPosition.x == doctest::Approx(contact.x));
			CHECK(worldPosition.y == doctest::Approx(contact.y));
			CHECK(worldPosition.z == doctest::Approx(contact.z));
			const glm::vec3 incoming = toWorld * slantedBefore.State.Particles[0].Velocity;
			const glm::vec3 outgoing = toWorld * slanted.State.Particles[0].Velocity;
			REQUIRE(incoming.y < 0.0f);
			CHECK(outgoing.x == doctest::Approx(0.8f * incoming.x));
			CHECK(outgoing.y == doctest::Approx(-0.5f * incoming.y));
			CHECK(outgoing.z == doctest::Approx(0.8f * incoming.z).epsilon(1e-4));
		}

		// The W61.2 review's finding 11: a ParticleWorld step reads the waters at world time tick x FixedDelta in double, so an
		// hour into a session (tick 216,000 at 60 Hz) a particle bounced onto a moving sea sits at the double time's surface:
		// the system's digest is a reference's stepped at the double times, and not one stepped at the float delta's.
		TEST_CASE("ParticleSystem: a ParticleWorld's step reads the waters at the session's world time in double")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			WaterComponent ocean;
			ocean.Waves = { WaterWave{ .Direction = 30.0f, .Wavelength = 6.0f, .Amplitude = 0.4f, .Steepness = 0.4f } };
			Entity sea = scene.CreateEntityWithID(UUID(0x6111), "Sea");
			sea.AddComponent<WaterComponent>(ocean);
			Entity spray = scene.CreateEntityWithID(UUID(0x6112), "Spray");
			ParticleEmitterComponent emitter = MakeDropper();
			spray.AddComponent<ParticleEmitterComponent>(emitter);
			const ParticleWorldComponent particleWorld{ .CollideTerrain = false, .Response = ParticleCollisionResponse::Bounce, .Bounce = 0.3f };
			spray.AddComponent<ParticleWorldComponent>(particleWorld);
			spray.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.7f, -3.0f, 0.3f);
			});
			constexpr uint64_t Start = 216000;
			constexpr double Delta = 1.0 / 60.0;
			ParticleSystem system(Delta);
			system.Step(scene, Start);
			system.Step(scene, Start + 4);
			CHECK(system.GetStats().Collisions > 0);
			const auto reference = [&scene, &spray, &emitter, &particleWorld](bool doubleTime)
			{
				ParticleWorldContext context;
				context.Waters = CollectSceneWaters(scene);
				context.WaterCrest = std::numeric_limits<double>::infinity();
				ParticleEmitterState state(MakeParticleEmitterSeed(spray.GetUUID(), emitter.Seed));
				const glm::mat4 world = TransformSystem::ComputeWorldMatrix(spray);
				ParticleStepWorld stepWorld{ .World = &particleWorld, .Context = &context };
				// The system's first phase steps its new state once, at Start (its anchor is the tick before), then Start + 1 to
				// Start + 4.
				for (uint64_t tick = Start; tick <= Start + 4; ++tick)
				{
					stepWorld.Tick = tick;
					stepWorld.Time = static_cast<double>(tick) * (doubleTime ? Delta : static_cast<double>(static_cast<float>(Delta)));
					stepWorld.Contacts.clear();
					StepParticleEmitter(emitter, world, static_cast<float>(Delta), state, nullptr, &stepWorld);
				}
				return std::format("{:016x}", ComputeParticleDigest(state));
			};
			CHECK(DigestOf(spray) == reference(true));
			CHECK(reference(true) != reference(false));
		}

		// Decision 3B (the W61.1 review's finding 2): a Local emitter whose world matrix has no inverse meets nothing: its
		// particles are neither tested against the ground nor blown.
		TEST_CASE("ParticleSimulation: a Local emitter whose world matrix cannot be inverted meets nothing")
		{
			ParticleWorldContext context;
			context.Wind = WindComponent{ .Strength = 6.0f, .GustStrength = 0.0f };
			ParticleEmitterComponent emitter = MakeDropper();
			emitter.SimulationSpace = ParticleSimulationSpace::Local;
			// A plane far above: every particle the emitter maps to the world is below it.
			const ParticleWorldComponent above{ .CollideTerrain = false, .CollideWater = false, .CollidePlane = true, .PlaneHeight = 100.0f, .WindInfluence = 5.0f };
			ParticleEmitterState state(MakeParticleEmitterSeed(UUID(0x63), emitter.Seed));
			const glm::mat4 flattened = glm::scale(glm::mat4(1.0f), glm::vec3(0.0f));
			ParticleStepWorld stepWorld{ .World = &above, .Context = &context };
			for (uint32_t step = 1; step <= 30; ++step)
			{
				stepWorld.Tick = step;
				stepWorld.Time = step * FixedDelta;
				StepParticleEmitter(emitter, flattened, FixedDelta, state, nullptr, &stepWorld);
			}
			CHECK(stepWorld.Contacts.empty());
			REQUIRE(state.Particles.size() == 1);
			CHECK(state.Particles[0].Velocity.x == 0.0f);

			// The same emitter with an invertible matrix stops at the plane at once.
			ParticleEmitterState placed(MakeParticleEmitterSeed(UUID(0x63), emitter.Seed));
			uint32_t contacts = 0;
			for (uint32_t step = 1; step <= 2; ++step)
			{
				stepWorld.Tick = step;
				stepWorld.Contacts.clear();
				StepParticleEmitter(emitter, glm::mat4(1.0f), FixedDelta, placed, nullptr, &stepWorld);
				contacts += static_cast<uint32_t>(stepWorld.Contacts.size());
			}
			CHECK(contacts == 1);
		}

		// Decision 3B (the W61.1 review's finding 2): a positioned emit spawns at its point, a World emitter's particles there and
		// a Local emitter's at the point taken into its space; past MaxParticles the rest are dropped and counted in Capped; and an
		// emit stamped at the step's tick waits for a later step.
		TEST_CASE("ParticleSimulation: a positioned emit spawns at its point in the emitter's space, past MaxParticles counted in Capped")
		{
			ParticleEmitterComponent emitter = MakeDropper();
			emitter.Burst = 0;
			emitter.Playing = false;
			emitter.Acceleration = glm::vec3(0.0f);
			const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f));
			const glm::vec3 point(1.0f, 2.0f, 3.0f);

			ParticleEmitterState state(MakeParticleEmitterSeed(UUID(0x64), emitter.Seed));
			state.PositionedEmits = { ParticlePositionedEmit{ .Position = point, .Tick = 0, .Count = 10 },
				ParticlePositionedEmit{ .Position = point, .Tick = 1, .Count = 2 } };
			ParticleStepWorld stepWorld{ .Tick = 1 };
			StepParticleEmitter(emitter, world, FixedDelta, state, nullptr, &stepWorld);
			REQUIRE(state.Particles.size() == emitter.MaxParticles);
			for (const Particle& particle : state.Particles)
				CHECK(particle.Position == point);
			CHECK(state.Capped == 10 - emitter.MaxParticles);
			CHECK(stepWorld.SubEmitted == emitter.MaxParticles);
			// The tick-1 emit waits for the step after tick 1.
			REQUIRE(state.PositionedEmits.size() == 1);
			CHECK(state.PositionedEmits[0].Tick == 1);

			emitter.SimulationSpace = ParticleSimulationSpace::Local;
			ParticleEmitterState local(MakeParticleEmitterSeed(UUID(0x65), emitter.Seed));
			local.PositionedEmits = { ParticlePositionedEmit{ .Position = point, .Tick = 0, .Count = 2 } };
			ParticleStepWorld localWorld{ .Tick = 1 };
			StepParticleEmitter(emitter, world, FixedDelta, local, nullptr, &localWorld);
			REQUIRE(local.Particles.size() == 2);
			for (const Particle& particle : local.Particles)
				CHECK(particle.Position == point - glm::vec3(5.0f, 0.0f, 0.0f));
			CHECK(local.Capped == 0);
		}

		// Decision 3B (the W61.1 review's finding 2): the phase queues a contact's sub-emits only on another effectively enabled
		// entity with a ParticleEmitter; naming the emitter itself, a disabled emitter or an entity without one queues nothing.
		TEST_CASE("ParticleSystem: a contact queues nothing on a SubEmitter that is the emitter itself, disabled or without a ParticleEmitter")
		{
			for (const int target : { 0, 1, 2 })
			{
				CAPTURE(target);
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				Entity disabled = scene.CreateEntityWithID(UUID(0x5b1), "Disabled");
				disabled.AddComponent<ParticleEmitterComponent>(ParticleEmitterComponent{ .Playing = false, .Burst = 0 });
				disabled.SetActive(false);
				Entity plain = scene.CreateEntityWithID(UUID(0x5b2), "Plain");
				Entity rain = scene.CreateEntityWithID(UUID(0x5b3), "Rain");
				rain.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 1.0f, 0.0f);
				});
				rain.AddComponent<ParticleEmitterComponent>(MakeDropper());
				const UUID subEmitter = target == 0 ? rain.GetUUID() : target == 1 ? disabled.GetUUID()
																				   : plain.GetUUID();
				rain.AddComponent<ParticleWorldComponent>(
					ParticleWorldComponent{ .CollideTerrain = false, .CollideWater = false, .CollidePlane = true, .SubEmitter = subEmitter, .SubEmitCount = 3 });
				ParticleSystem system(FixedDelta);
				uint32_t collisions = 0;
				uint32_t subEmits = 0;
				for (uint64_t tick = 0; tick <= 60; ++tick)
				{
					system.Step(scene, tick);
					collisions += system.GetStats().Collisions;
					subEmits += system.GetStats().SubEmits;
				}
				CHECK(collisions == 1);
				CHECK(subEmits == 0);
				const ParticleEmitterState& state = rain.GetComponent<ParticleStateComponent>().State;
				CHECK(state.PositionedEmits.empty());
				CHECK(state.Particles.empty());
				CHECK_FALSE(disabled.HasComponent<ParticleStateComponent>());
				CHECK_FALSE(plain.HasComponent<ParticleStateComponent>());
			}
		}
	}

}
