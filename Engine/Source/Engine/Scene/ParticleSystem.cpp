#include "EnginePCH.h"
#include "Engine/Scene/ParticleSystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Core/Assert.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleLookComponent.h"
#include "Engine/Scene/Components/ParticleStateComponent.h"
#include "Engine/Scene/Components/ParticleWorldComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSimulation.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TrailSystem.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scene/Wind.h"

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

// The Particles phase's system (ParticleSystem.h; M26, stream P-A, Docs/Decisions/0037-m26-contract.md decisions 5 and 6).
// Everything it writes is the runtime ParticleStateComponent, which no simulation phase reads and nothing hashes or
// serializes, so the phase never changes a state hash.

namespace Engine {

	namespace Utils {

		static uint32_t SaturatingAdd(uint32_t value, uint64_t increment)
		{
			const uint64_t sum = static_cast<uint64_t>(value) + std::min<uint64_t>(increment, std::numeric_limits<uint32_t>::max());
			return static_cast<uint32_t>(std::min<uint64_t>(sum, std::numeric_limits<uint32_t>::max()));
		}

		// The emitter's world matrix this frame: the frame's transform update has just written WorldTransformComponent; an
		// entity without one (a scene no transform update has run on) computes it.
		static glm::mat4 GetEmitterWorld(Entity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Matrix;
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): its precise world translation, as GetEmitterWorld.
		static glm::dvec3 GetEmitterTranslation(Entity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Translation;
			return TransformSystem::ComputeWorldTranslation(entity);
		}

		// A ParticleEmitter entity's state, made seeded and unanchored when it has none.
		static ParticleStateComponent& EnsureState(Entity entity, const ParticleEmitterComponent& emitter)
		{
			if (ParticleStateComponent* state = entity.TryGetComponent<ParticleStateComponent>())
				return *state;
			return entity.AddComponent<ParticleStateComponent>(
				ParticleStateComponent{ .State = ParticleEmitterState(MakeParticleEmitterSeed(entity.GetUUID(), emitter.Seed)), .LastTick = std::nullopt });
		}

		// Ends the states of entities that lost their ParticleEmitter or became effectively disabled (their particles end at
		// once). An entity pending destruction keeps its components until the flush destroys it.
		static void EndOrphanedStates(Scene& scene)
		{
			entt::registry& registry = scene.GetRegistry();
			std::vector<entt::entity> ended;
			for (const entt::entity handle : registry.view<ParticleStateComponent>())
			{
				if (!registry.all_of<ParticleEmitterComponent>(handle) || registry.all_of<HierarchyDisabledTag>(handle))
					ended.push_back(handle);
			}
			for (const entt::entity handle : ended)
			{
				const Entity entity(handle, &scene);
				if (entity.IsValid())
					entity.RemoveComponent<ParticleStateComponent>();
			}
		}

		// M61: the world box of a terrain's local box from (0, 0, 0) to (Size.x, HeightScale, Size.y) at `world`.
		static Aabb MakeTerrainWorldBounds(const TerrainComponent& terrain, const glm::mat4& world)
		{
			Aabb bounds;
			for (int corner = 0; corner < 8; ++corner)
			{
				const glm::vec4 local((corner & 1) != 0 ? terrain.Size.x : 0.0f, (corner & 2) != 0 ? terrain.HeightScale : 0.0f,
					(corner & 4) != 0 ? terrain.Size.y : 0.0f, 1.0f);
				bounds.Extend(glm::vec3(world * local));
			}
			return bounds;
		}

		// M61: the highest any of `waters`' surfaces reaches: a base height plus the sum of its waves' amplitudes.
		static double FindWaterCrest(const SceneWaters& waters)
		{
			double crest = -std::numeric_limits<double>::infinity();
			const auto add = [&crest](const ResolvedWater& water)
			{
				double height = water.Surface.Frame.Origin.y;
				for (uint32_t wave = 0; wave < water.Surface.WaveCount && wave < water.Surface.Waves.size(); ++wave)
					height += water.Surface.Waves[wave].Amplitude;
				crest = std::max(crest, height);
			};
			for (const ResolvedWater& water : waters.Rectangles)
				add(water);
			if (waters.Ocean.has_value())
				add(*waters.Ocean);
			return crest;
		}

	}

	ParticleSystem::ParticleSystem(double fixedDelta, AssetManager* assets)
		: m_FixedDelta(static_cast<float>(fixedDelta)), m_WorldFixedDelta(fixedDelta), m_Assets(assets)
	{
		ENGINE_CORE_ASSERT(std::isfinite(fixedDelta) && m_FixedDelta > 0.0f, "A particle step of {} s", fixedDelta);
	}

	void ParticleSystem::BuildWorldContext(const Scene& scene)
	{
		ParticleWorldContext& context = m_WorldContext;
		// The heightfields the last phase validated, kept by identity: an asset never changes in place (a reimport loads a new
		// one), so one held here is still valid and its O(size) check is not repeated every phase.
		std::vector<ParticleWorldTerrain> previous = std::move(context.Terrains);
		context.Terrains.clear();
		if (m_Assets != nullptr)
		{
			const entt::registry& registry = scene.GetRegistry();
			std::vector<entt::entity> terrains;
			scene.CollectCanonical<TerrainComponent>(terrains);
			for (const entt::entity handle : terrains)
			{
				if (registry.all_of<HierarchyDisabledTag>(handle))
					continue;
				const TerrainComponent& terrain = registry.get<TerrainComponent>(handle);
				if (!terrain.Heightfield.IsValid())
					continue;
				// A heightfield that does not load as one is skipped, as it draws and collides nothing (TERRAIN_NO_HEIGHTFIELD).
				const Result<AssetRef<Asset>> loaded = m_Assets->Load(terrain.Heightfield.GetHandle());
				AssetRef<HeightfieldData> heightfield = loaded.has_value() ? AssetCast<HeightfieldData>(*loaded) : nullptr;
				if (heightfield == nullptr)
					continue;
				const bool known = std::ranges::any_of(previous, [&heightfield](const ParticleWorldTerrain& kept)
				{
					return kept.Heightfield == heightfield;
				});
				if (!known && !ValidateHeightfieldData(*heightfield).has_value())
					continue;
				const ConstEntity entity(handle, &scene);
				const WorldTransformComponent* transform = entity.TryGetComponent<WorldTransformComponent>();
				const glm::mat4 world = transform != nullptr ? transform->Matrix : TransformSystem::ComputeWorldMatrix(entity);
				const glm::mat4 inverse = glm::affineInverse(world);
				context.Terrains.push_back(ParticleWorldTerrain{
					.Heightfield = std::move(heightfield),
					.Extent = TerrainExtent{ .Size = terrain.Size, .HeightScale = terrain.HeightScale },
					.World = world,
					.InverseWorld = inverse,
					.NormalMatrix = glm::transpose(glm::mat3(inverse)),
					.Bounds = Utils::MakeTerrainWorldBounds(terrain, world),
				});
			}
		}
		context.Waters = CollectSceneWaters(scene);
		context.WaterCrest = Utils::FindWaterCrest(context.Waters);
		const WindComponent* wind = FindSceneWind(scene);
		context.Wind = wind != nullptr ? std::optional<WindComponent>(*wind) : std::nullopt;
	}

	void ParticleSystem::Step(Scene& scene, uint64_t tick)
	{
		m_Stats = {};
		m_Steps.clear();
		entt::registry& registry = scene.GetRegistry();
		if (!registry.view<ParticleStateComponent>().empty())
			Utils::EndOrphanedStates(scene);
		// A scene without emitters (every scene before M26) costs two empty views.
		if (!registry.view<ParticleEmitterComponent>().empty())
			StepEmitters(scene, tick);
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3C): the trails and the orphaned decal-set states, last and
		// outside the emitter guard above, so a scene without a ParticleEmitter records its trails (the W59.1 review's finding
		// 5: the ledger's place, which M61's tick-major steps keep: ADR 0060's phase 11 ledger, the landing).
		const TrailStepStats trails = StepTrails(scene, tick, m_FixedDelta, m_Trails);
		m_Stats.Trails = trails.Trails;
		m_Stats.TrailPoints = trails.Points;
	}

	void ParticleSystem::StepEmitters(Scene& scene, uint64_t tick)
	{
		entt::registry& registry = scene.GetRegistry();
		// The effectively enabled emitters in canonical order (M43: the ParticleEmitter view, counted in EntitiesVisited),
		// gathered first so the states added below never run while the view is being read.
		scene.CollectCanonical<ParticleEmitterComponent>(m_Emitters);
		scene.AddEntitiesVisited(m_Emitters.size());
		std::erase_if(m_Emitters, [&registry](entt::entity handle)
		{
			return registry.all_of<HierarchyDisabledTag>(handle);
		});

		// Items 1 and 2 for every emitter first (M61: so no state is added while another is stepped, and every sub-emitter's
		// state exists before a contact queues on it).
		bool anyWorld = false;
		for (const entt::entity handle : m_Emitters)
		{
			const Entity entity(handle, &scene);
			const ParticleEmitterComponent& emitter = entity.GetComponent<ParticleEmitterComponent>();
			ParticleStateComponent& state = Utils::EnsureState(entity, emitter);
			// A state no phase has stepped starts here: one step at this phase (none at tick 0), never the ticks before it.
			if (!state.LastTick.has_value())
			{
				state.LastTick = tick > 0 ? tick - 1 : 0;
				state.Incarnation = ++m_Incarnations;
			}
			const uint64_t due = tick > *state.LastTick ? tick - *state.LastTick : 0;
			const uint64_t steps = std::min(due, MaxParticleStepsPerPhase);
			EmitterStep step{ .Handle = handle, .FirstTick = tick - steps + 1, .Steps = steps };
			if (steps > 0)
			{
				step.World = Utils::GetEmitterWorld(entity);
				step.Translation = Utils::GetEmitterTranslation(entity); // M68
				// M33 (Docs/Decisions/0048-m33-particle-look.md decision 2): the look draws its particles' angles and frames.
				step.Look = entity.TryGetComponent<ParticleLookComponent>();
				step.ParticleWorld = entity.TryGetComponent<ParticleWorldComponent>();
				anyWorld = anyWorld || step.ParticleWorld != nullptr;
			}
			m_Steps.push_back(step);
		}
		// The states' addresses are stable from here: no ParticleStateComponent is added or removed until the phase ends.
		uint64_t earliest = tick + 1;
		for (EmitterStep& step : m_Steps)
		{
			step.State = &registry.get<ParticleStateComponent>(step.Handle);
			step.CappedBefore = step.State->State.Capped;
			if (step.Steps > 0)
				earliest = std::min(earliest, step.FirstTick);
			if (step.ParticleWorld == nullptr || !step.ParticleWorld->SubEmitter.IsValid())
				continue;
			// The sub-emitter: another effectively enabled entity with a ParticleEmitter, whose state exists by now.
			const Entity target = scene.FindEntityByID(step.ParticleWorld->SubEmitter);
			if (!target.IsValid() || target.GetHandle() == step.Handle || target.HasComponent<HierarchyDisabledTag>())
				continue;
			if (ParticleStateComponent* subState = target.TryGetComponent<ParticleStateComponent>(); subState != nullptr && target.HasComponent<ParticleEmitterComponent>())
				step.SubEmitter = &subState->State;
		}
		if (anyWorld)
			BuildWorldContext(scene);

		// M61: tick-major, each tick visiting the emitters due at it in canonical order.
		for (uint64_t at = earliest; at <= tick; ++at)
		{
			for (EmitterStep& step : m_Steps)
			{
				if (step.Steps == 0 || at < step.FirstTick)
					continue;
				const ParticleEmitterComponent& emitter = registry.get<ParticleEmitterComponent>(step.Handle);
				ParticleStepWorld* stepWorld = nullptr;
				if (step.ParticleWorld != nullptr || !step.State->State.PositionedEmits.empty())
				{
					m_StepWorld.Tick = at;
					m_StepWorld.World = step.ParticleWorld;
					m_StepWorld.Context = &m_WorldContext;
					m_StepWorld.Time = static_cast<double>(at) * m_WorldFixedDelta;
					m_StepWorld.Contacts.clear();
					m_StepWorld.SubEmitted = 0;
					stepWorld = &m_StepWorld;
				}
				StepParticleEmitter(emitter, step.World, m_FixedDelta, step.State->State, step.Look, stepWorld, step.Translation);
				if (stepWorld == nullptr)
					continue;
				m_Stats.Collisions = Utils::SaturatingAdd(m_Stats.Collisions, stepWorld->Contacts.size());
				m_Stats.SubEmits = Utils::SaturatingAdd(m_Stats.SubEmits, stepWorld->SubEmitted);
				if (step.SubEmitter == nullptr)
					continue;
				for (const glm::vec3& contact : stepWorld->Contacts)
					step.SubEmitter->PositionedEmits.push_back(ParticlePositionedEmit{ .Position = contact, .Tick = at, .Count = step.ParticleWorld->SubEmitCount });
			}
		}

		for (const EmitterStep& step : m_Steps)
		{
			ParticleStateComponent& state = *step.State;
			m_Stats.Steps = Utils::SaturatingAdd(m_Stats.Steps, step.Steps);
			m_Stats.Capped = Utils::SaturatingAdd(m_Stats.Capped, state.State.Capped - step.CappedBefore);
			state.LastTick = tick;
			m_Stats.Emitters = Utils::SaturatingAdd(m_Stats.Emitters, 1);
			m_Stats.Particles = Utils::SaturatingAdd(m_Stats.Particles, state.State.Particles.size());
		}
	}

	Status QueueParticleEmit(Entity entity, uint32_t count)
	{
		if (count < 1 || count > MaxParticlesPerEmitter)
			return MakeError(ErrorCode::InvalidArgument, "ParticleEmitter:Emit needs a count from 1 to {}, not {}", MaxParticlesPerEmitter, count);
		if (!entity.IsValid())
			return MakeError(ErrorCode::NotFound, "the entity whose particles to emit no longer exists");
		const ParticleEmitterComponent* emitter = entity.TryGetComponent<ParticleEmitterComponent>();
		if (emitter == nullptr)
			return MakeError(ErrorCode::NotFound, "the entity '{}' holds no ParticleEmitter", entity.GetName());
		ParticleStateComponent& state = Utils::EnsureState(entity, *emitter);
		state.State.PendingEmits = Utils::SaturatingAdd(state.State.PendingEmits, count);
		return {};
	}

	Status ClearParticles(Entity entity)
	{
		if (!entity.IsValid())
			return MakeError(ErrorCode::NotFound, "the entity whose particles to clear no longer exists");
		if (!entity.HasComponent<ParticleEmitterComponent>())
			return MakeError(ErrorCode::NotFound, "the entity '{}' holds no ParticleEmitter", entity.GetName());
		if (ParticleStateComponent* state = entity.TryGetComponent<ParticleStateComponent>())
		{
			state->State.Particles.clear();
			state->State.PendingEmits = 0;
			state->State.PositionedEmits.clear(); // M61: the sub-emits queued on it too
		}
		return {};
	}

	std::optional<uint64_t> FindParticleDigest(const Entity& entity)
	{
		if (!entity.IsReadable() || !entity.HasComponent<ParticleEmitterComponent>())
			return std::nullopt;
		const ParticleStateComponent* state = entity.TryGetComponent<ParticleStateComponent>();
		if (state == nullptr || !state->LastTick.has_value())
			return std::nullopt;
		return ComputeParticleDigest(state->State);
	}

}
