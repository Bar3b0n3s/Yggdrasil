#include "EnginePCH.h"
#include "Engine/Scene/TrailSystem.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/Hash.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TrailStateComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSimulation.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

// Trails (TrailSystem.h; M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3C). Everything written is runtime state
// (TrailStateComponent, DecalSetStateComponent), which no simulation phase reads and nothing hashes or serializes.

namespace Engine {

	namespace Utils {

		static uint32_t SaturatingCount(size_t value)
		{
			return static_cast<uint32_t>(std::min<size_t>(value, std::numeric_limits<uint32_t>::max()));
		}

		// Removes component T from every entity that lost its owner component Owner or became effectively disabled. An entity
		// pending destruction keeps its components until the flush destroys it.
		template<typename T, typename Owner>
		static void EndOrphanedStates(Scene& scene)
		{
			entt::registry& registry = scene.GetRegistry();
			if (registry.view<T>().empty())
				return;
			std::vector<entt::entity> ended;
			for (const entt::entity handle : registry.view<T>())
			{
				if (!registry.all_of<Owner>(handle) || registry.all_of<HierarchyDisabledTag>(handle))
					ended.push_back(handle);
			}
			for (const entt::entity handle : ended)
			{
				const Entity entity(handle, &scene);
				if (entity.IsValid())
					entity.RemoveComponent<T>();
			}
		}

		// The entity's world position this frame (its WorldTransformComponent, which the frame's transform update has just
		// written; computed for an entity without one) and at the tick before (its PreviousWorldTransformComponent, or this
		// frame's without one).
		// M68 (decision 3I): the precise translation, in double.
		static glm::dvec3 GetCurrentPosition(Entity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Translation;
			return TransformSystem::ComputeWorldTranslation(entity);
		}

		static bool ShouldRecord(const TrailComponent& trail, const TrailStateComponent& state, const glm::vec3& position, uint64_t tick, float fixedDelta)
		{
			if (state.Points.empty() || trail.Interval <= 0.0f)
				return true;
			const TrailPoint& last = state.Points.back();
			if (trail.Spacing == TrailSpacing::Time)
				return static_cast<double>(tick - last.Tick) * static_cast<double>(fixedDelta) >= static_cast<double>(trail.Interval);
			const glm::dvec3 offset = glm::dvec3(position) - glm::dvec3(last.Position);
			return glm::dot(offset, offset) >= static_cast<double>(trail.Interval) * static_cast<double>(trail.Interval);
		}

		static void Record(const TrailComponent& trail, TrailStateComponent& state, const glm::vec3& position, uint64_t tick, float fixedDelta)
		{
			if (trail.Emitting && ShouldRecord(trail, state, position, tick, fixedDelta))
				state.Points.push_back(TrailPoint{ .Position = position, .Tick = tick, .Time = static_cast<double>(tick) * static_cast<double>(fixedDelta) });
		}

		static void DropOldPoints(const TrailComponent& trail, TrailStateComponent& state, uint64_t tick, float fixedDelta)
		{
			const auto lifetime = static_cast<double>(trail.Lifetime);
			const auto expired = std::ranges::find_if(state.Points, [tick, fixedDelta, lifetime](const TrailPoint& point)
			{
				return static_cast<double>(tick - point.Tick) * static_cast<double>(fixedDelta) < lifetime;
			});
			state.Points.erase(state.Points.begin(), expired);
			if (state.Points.size() > trail.MaxPoints)
				state.Points.erase(state.Points.begin(), state.Points.end() - static_cast<std::ptrdiff_t>(trail.MaxPoints));
		}

		static void StepTrail(Entity entity, const TrailComponent& trail, uint64_t tick, float fixedDelta)
		{
			TrailStateComponent* found = entity.TryGetComponent<TrailStateComponent>();
			TrailStateComponent& state = found != nullptr ? *found : entity.AddComponent<TrailStateComponent>();
			// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): the anchor follows the precise translation, the
			// recorded positions shifted by its exact move, and every position is taken in its space.
			const glm::dvec3 precise = GetCurrentPosition(entity);
			if (const glm::dvec3 anchor = SelectParticleAnchor(precise, state.Anchor); anchor != state.Anchor)
			{
				const glm::vec3 shift(state.Anchor - anchor);
				for (TrailPoint& point : state.Points)
					point.Position += shift;
				state.LastPosition += shift;
				state.Anchor = anchor;
			}
			const glm::vec3 current(precise - state.Anchor);
			if (!state.LastTick.has_value())
			{
				Record(trail, state, current, tick, fixedDelta);
			}
			else if (tick > *state.LastTick)
			{
				const uint64_t last = *state.LastTick;
				const PreviousWorldTransformComponent* previousWorld = entity.TryGetComponent<PreviousWorldTransformComponent>();
				const glm::vec3 previous = previousWorld != nullptr ? glm::vec3(previousWorld->Translation - state.Anchor) : current;
				const uint64_t first = tick - last > MaxTrailStepsPerPhase ? tick - MaxTrailStepsPerPhase + 1 : last + 1;
				for (uint64_t at = first; at <= tick; ++at)
				{
					glm::vec3 position = current;
					if (at + 1 == tick)
					{
						position = previous;
					}
					else if (at + 1 < tick)
					{
						// Between LastPosition at `last` and `previous` at `tick` - 1, in double.
						const double t = static_cast<double>(at - last) / static_cast<double>(tick - 1 - last);
						position = glm::vec3(glm::dvec3(state.LastPosition) + (glm::dvec3(previous) - glm::dvec3(state.LastPosition)) * t);
					}
					Record(trail, state, position, at, fixedDelta);
				}
			}
			state.LastTick = tick;
			state.LastPosition = current;
			DropOldPoints(trail, state, tick, fixedDelta);
		}

		// A key curve at `position` (clamped to [0, 1]): `fallback` without keys, held before the first key and after the last,
		// linear between keys (as a ParticleEmitter's curves, Scene/ParticleSimulation.h).
		template<typename T, typename Key, typename Read>
		static T EvaluateTrailCurve(const std::vector<Key>& keys, float position, const T& fallback, Read read)
		{
			if (keys.empty())
				return fallback;
			const float at = position >= 0.0f ? std::min(position, 1.0f) : 0.0f;
			if (at <= keys.front().Time)
				return read(keys.front());
			for (size_t index = 0; index + 1 < keys.size(); ++index)
			{
				const Key& next = keys[index + 1];
				if (at < next.Time)
				{
					const Key& key = keys[index];
					const float fraction = (at - key.Time) / (next.Time - key.Time);
					const T from = read(key);
					return from + (read(next) - from) * fraction;
				}
			}
			return read(keys.back());
		}

		static void HashU32(XXH64Hasher& hasher, uint32_t value)
		{
			const std::array<std::byte, 4> bytes{ static_cast<std::byte>(value & 0xffU), static_cast<std::byte>((value >> 8) & 0xffU),
				static_cast<std::byte>((value >> 16) & 0xffU), static_cast<std::byte>((value >> 24) & 0xffU) };
			hasher.Update(bytes);
		}

		static void HashVector(XXH64Hasher& hasher, const glm::vec3& value)
		{
			for (int axis = 0; axis < 3; ++axis)
				HashU32(hasher, std::bit_cast<uint32_t>(value[axis]));
		}

	}

	TrailStepStats StepTrails(Scene& scene, uint64_t tick, float fixedDelta, std::vector<entt::entity>& trails)
	{
		ENGINE_CORE_ASSERT(std::isfinite(fixedDelta) && fixedDelta > 0.0f, "A trail step of {} s", fixedDelta);
		Utils::EndOrphanedStates<TrailStateComponent, TrailComponent>(scene);
		Utils::EndOrphanedStates<DecalSetStateComponent, DecalSetComponent>(scene);
		TrailStepStats stats;
		entt::registry& registry = scene.GetRegistry();
		// A scene without trails (every scene before M59) costs one empty view.
		if (registry.view<TrailComponent>().empty())
			return stats;

		// The effectively enabled trails in canonical order, gathered first so the states added below never run while the view
		// is being read.
		scene.CollectCanonical<TrailComponent>(trails);
		scene.AddEntitiesVisited(trails.size());
		std::erase_if(trails, [&registry](entt::entity handle)
		{
			return registry.all_of<HierarchyDisabledTag>(handle);
		});
		size_t points = 0;
		for (const entt::entity handle : trails)
		{
			const Entity entity(handle, &scene);
			Utils::StepTrail(entity, entity.GetComponent<TrailComponent>(), tick, fixedDelta);
			points += entity.GetComponent<TrailStateComponent>().Points.size();
		}
		stats.Trails = Utils::SaturatingCount(trails.size());
		stats.Points = Utils::SaturatingCount(points);
		return stats;
	}

	Status ClearTrail(Entity entity)
	{
		if (!entity.IsValid())
			return MakeError(ErrorCode::NotFound, "the entity whose trail to clear no longer exists");
		if (!entity.HasComponent<TrailComponent>())
			return MakeError(ErrorCode::NotFound, "the entity '{}' holds no Trail", entity.GetName());
		if (TrailStateComponent* state = entity.TryGetComponent<TrailStateComponent>())
			state->Points.clear();
		return {};
	}

	uint32_t CountTrailPoints(const ConstEntity& entity)
	{
		if (!entity.IsValid() || !entity.HasComponent<TrailComponent>())
			return 0;
		const TrailStateComponent* state = entity.TryGetComponent<TrailStateComponent>();
		return state != nullptr ? Utils::SaturatingCount(state->Points.size()) : 0;
	}

	float EvaluateTrailWidth(const TrailComponent& trail, float position)
	{
		return trail.Width * Utils::EvaluateTrailCurve(trail.WidthKeys, position, 1.0f, [](const ParticleSizeKey& key)
		{
			return key.Size;
		});
	}

	glm::vec4 EvaluateTrailColor(const TrailComponent& trail, float position)
	{
		glm::vec4 color = trail.Color * Utils::EvaluateTrailCurve(trail.ColorKeys, position, glm::vec4(1.0f), [](const ParticleColorKey& key)
		{
			return key.Color;
		});
		color.r *= trail.Intensity;
		color.g *= trail.Intensity;
		color.b *= trail.Intensity;
		return color;
	}

	std::optional<uint64_t> FindTrailDigest(const ConstEntity& entity)
	{
		if (!entity.IsValid() || !entity.HasComponent<TrailComponent>())
			return std::nullopt;
		const TrailStateComponent* state = entity.TryGetComponent<TrailStateComponent>();
		if (state == nullptr || !state->LastTick.has_value())
			return std::nullopt;
		XXH64Hasher hasher;
		hasher.UpdateU64(state->Points.size());
		for (const TrailPoint& point : state->Points)
		{
			Utils::HashVector(hasher, point.Position);
			hasher.UpdateU64(point.Tick);
		}
		hasher.UpdateU64(*state->LastTick);
		Utils::HashVector(hasher, state->LastPosition);
		// M68 (decision 3I): the anchor, only away from home, so a trail at home hashes as before M68.
		if (state->Anchor != glm::dvec3(0.0))
		{
			hasher.UpdateU64(std::bit_cast<uint64_t>(state->Anchor.x));
			hasher.UpdateU64(std::bit_cast<uint64_t>(state->Anchor.y));
			hasher.UpdateU64(std::bit_cast<uint64_t>(state->Anchor.z));
		}
		return hasher.Digest();
	}

}
