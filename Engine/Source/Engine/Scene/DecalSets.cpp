#include "EnginePCH.h"
#include "Engine/Scene/DecalSets.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/Hash.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <vector>

// Decal sets (DecalSets.h; M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3B).

namespace Engine {

	namespace Utils {

		static bool IsFiniteVector(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// Puts the ring's placements in placement order from slot 0, the newest `capacity` of them, so the next placement
		// appends (fewer than `capacity` held) or overwrites slot 0 (full). Only a ring that must change shape is rebuilt: a
		// full one overwrites its oldest slot (Next) in place and one appending in order appends (the W59.1 review's finding
		// 2), so only a lowered Capacity, or one raised after the ring wrapped, copies it.
		static void Linearize(DecalSetStateComponent& state, uint32_t capacity)
		{
			if ((state.Ring.size() == capacity && state.Next < capacity) || (state.Next == 0 && state.Ring.size() < capacity))
				return;
			std::vector<DecalPlacement> ordered;
			ordered.reserve(std::min<size_t>(state.Ring.size(), capacity));
			ForEachDecalPlacement(state, capacity, [&ordered](const DecalPlacement& placement, uint32_t /*rank*/)
			{
				ordered.push_back(placement);
			});
			state.Ring = std::move(ordered);
			state.Next = 0;
		}

		static void HashU32(XXH64Hasher& hasher, uint32_t value)
		{
			const std::array<std::byte, 4> bytes{ static_cast<std::byte>(value & 0xffU), static_cast<std::byte>((value >> 8) & 0xffU),
				static_cast<std::byte>((value >> 16) & 0xffU), static_cast<std::byte>((value >> 24) & 0xffU) };
			hasher.Update(bytes);
		}

		static void HashFloat(XXH64Hasher& hasher, float value)
		{
			HashU32(hasher, std::bit_cast<uint32_t>(value));
		}

	}

	bool ResolveReceiveDecals(const ConstEntity& entity)
	{
		ENGINE_CORE_ASSERT(entity.IsValid(), "ResolveReceiveDecals needs a valid entity");
		for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
		{
			if (current.HasTag(NoDecalsTag))
				return false;
		}
		return true;
	}

	bool HasDecals(const Scene& scene)
	{
		const entt::registry& registry = scene.GetRegistry();
		return !registry.view<DecalComponent>().empty() || !registry.view<DecalSetComponent>().empty();
	}

	Result<uint64_t> PlaceDecal(Entity entity, DecalPlacement placement, double worldTime)
	{
		if (!entity.IsValid())
			return MakeError(ErrorCode::NotFound, "the entity whose DecalSet to place in no longer exists");
		const DecalSetComponent* set = entity.TryGetComponent<DecalSetComponent>();
		if (set == nullptr)
			return MakeError(ErrorCode::NotFound, "the entity '{}' holds no DecalSet", entity.GetName());
		if (!Utils::IsFiniteVector(placement.Position) || !IsWithinPhysicsRange(placement.Position) || !std::isfinite(worldTime))
			return MakeError(ErrorCode::InvalidArgument, "DecalSet:Place needs a finite position within {} m of the origin on each axis", MaxPhysicsCoordinate);
		const glm::vec4 rotation(placement.Rotation.x, placement.Rotation.y, placement.Rotation.z, placement.Rotation.w);
		const double length = std::sqrt(glm::dot(glm::dvec4(rotation), glm::dvec4(rotation)));
		if (!std::isfinite(length) || !(length > 0.0))
			return MakeError(ErrorCode::InvalidArgument, "DecalSet:Place needs a finite rotation of a length above zero");
		for (int axis = 0; axis < 3; ++axis)
		{
			if (!(placement.Size[axis] >= MinDecalSize && placement.Size[axis] <= MaxDecalSize))
			{
				return MakeError(ErrorCode::InvalidArgument, "DecalSet:Place needs a size from {} to {} metres on each axis, not ({}, {}, {})", MinDecalSize,
					MaxDecalSize, placement.Size.x, placement.Size.y, placement.Size.z);
			}
		}
		if (!(placement.Opacity >= 0.0f && placement.Opacity <= 1.0f))
			return MakeError(ErrorCode::InvalidArgument, "DecalSet:Place needs an opacity from 0 to 1, not {}", placement.Opacity);

		const glm::dvec4 normalized = glm::dvec4(rotation) / length;
		placement.Rotation = glm::quat(static_cast<float>(normalized.w), static_cast<float>(normalized.x), static_cast<float>(normalized.y),
			static_cast<float>(normalized.z));
		DecalSetStateComponent* state = entity.TryGetComponent<DecalSetStateComponent>();
		if (state == nullptr)
			state = &entity.AddComponent<DecalSetStateComponent>();
		// At least one slot, whatever a write past the registry's range (Capacity [1, MaxDecalSetCapacity]) left.
		const uint32_t capacity = std::max(set->Capacity, 1U);
		Utils::Linearize(*state, capacity);
		placement.Time = worldTime;
		placement.Serial = ++state->LastSerial;
		if (state->Ring.size() < capacity)
		{
			state->Ring.push_back(placement);
		}
		else
		{
			state->Ring[state->Next] = placement;
			state->Next = (state->Next + 1) % capacity;
		}
		return placement.Serial;
	}

	Status ClearDecals(Entity entity)
	{
		if (!entity.IsValid())
			return MakeError(ErrorCode::NotFound, "the entity whose DecalSet to clear no longer exists");
		if (!entity.HasComponent<DecalSetComponent>())
			return MakeError(ErrorCode::NotFound, "the entity '{}' holds no DecalSet", entity.GetName());
		if (DecalSetStateComponent* state = entity.TryGetComponent<DecalSetStateComponent>())
		{
			state->Ring.clear();
			state->Next = 0;
		}
		return {};
	}

	std::optional<float> ComputeDecalOpacity(const DecalSetComponent& set, const DecalPlacement& placement, double worldTime, uint32_t rank, uint32_t held)
	{
		const double age = std::max(worldTime - placement.Time, 0.0);
		const auto lifetime = static_cast<double>(set.Lifetime);
		if (lifetime > 0.0 && !(age < lifetime))
			return std::nullopt;
		double opacity = static_cast<double>(set.Opacity) * static_cast<double>(placement.Opacity);
		if (set.FadeInTime > 0.0f)
			opacity *= std::min(age / static_cast<double>(set.FadeInTime), 1.0);
		if (lifetime > 0.0 && set.FadeOutTime > 0.0f)
			opacity *= std::min((lifetime - age) / static_cast<double>(set.FadeOutTime), 1.0);
		if (held >= set.Capacity)
		{
			const double fading = static_cast<double>(set.RecycleFade) * static_cast<double>(set.Capacity);
			if (static_cast<double>(rank) < fading)
				opacity *= static_cast<double>(rank) / fading;
		}
		return static_cast<float>(opacity);
	}

	uint32_t CountLiveDecals(const ConstEntity& entity, double worldTime)
	{
		if (!entity.IsValid())
			return 0;
		const DecalSetComponent* set = entity.TryGetComponent<DecalSetComponent>();
		const DecalSetStateComponent* state = entity.TryGetComponent<DecalSetStateComponent>();
		if (set == nullptr || state == nullptr)
			return 0;
		const double lifetime = set->Lifetime;
		uint32_t live = 0;
		ForEachDecalPlacement(*state, set->Capacity, [&live, lifetime, worldTime](const DecalPlacement& placement, uint32_t /*rank*/)
		{
			if (lifetime <= 0.0 || std::max(worldTime - placement.Time, 0.0) < lifetime)
				++live;
		});
		return live;
	}

	std::optional<uint64_t> FindDecalSetDigest(const ConstEntity& entity)
	{
		if (!entity.IsValid())
			return std::nullopt;
		const DecalSetComponent* set = entity.TryGetComponent<DecalSetComponent>();
		const DecalSetStateComponent* state = entity.TryGetComponent<DecalSetStateComponent>();
		if (set == nullptr || state == nullptr)
			return std::nullopt;
		XXH64Hasher hasher;
		uint32_t held = 0;
		ForEachDecalPlacement(*state, set->Capacity, [&hasher, &held](const DecalPlacement& placement, uint32_t /*rank*/)
		{
			++held;
			for (int axis = 0; axis < 3; ++axis)
				Utils::HashFloat(hasher, placement.Position[axis]);
			for (int component = 0; component < 4; ++component)
				Utils::HashFloat(hasher, placement.Rotation[component]);
			for (int axis = 0; axis < 3; ++axis)
				Utils::HashFloat(hasher, placement.Size[axis]);
			Utils::HashFloat(hasher, placement.Opacity);
			hasher.UpdateU64(std::bit_cast<uint64_t>(placement.Time));
			hasher.UpdateU64(placement.Serial);
		});
		hasher.UpdateU64(held);
		hasher.UpdateU64(state->LastSerial);
		return hasher.Digest();
	}

}
