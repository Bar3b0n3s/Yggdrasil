#include "EnginePCH.h"
#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainLayers.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Scene/Components/ColliderSurfaceComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/PhysicsBodySettings.h"
#include "Engine/Scene/Private/PhysicsSystemState.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

// The scene-level queries and bounds (Architecture §9.5; §11.5 Physics.Raycast, RaycastAll, SphereCast, OverlapSphere,
// OverlapBox, GetBodyBounds, GetColliderBounds, LayerMask, M36's GetSurface and M55's OverlapCapsule) over the session's
// PhysicsWorld. Hits are resolved to the collider entity (the body's collider table indexed by the sub-shape user data,
// §9.2) and the body owner; a character's inner body resolves to the character's entity for both (§9.6). Every query sees
// sensors (ADR 0014 decision 7). Hits and bounds of entities pending destruction or disabled are left out, as the body
// functions treat those entities as having no body (their bodies stay in the world until FlushDestroyed, §5.7 step 8).
//
// Input is bounded as bodies are (§9.1 "nothing invalid reaches Jolt"): a query shape's radius or half extent (a capsule's
// half height) lies between half PhysicsShape::MinColliderSize and half PhysicsShape::MaxColliderSize, as a collider's
// would, and every point a query starts, ends, stands or is centred at lies within MaxPhysicsCoordinate.
//
// Order (§9.5 "results sorted by distance then UUID"): ray and shape-cast hits by distance, then collider UUID, then body
// UUID, then the hit point and normal, a total order, so the result never depends on the order in which Jolt found the hits;
// Raycast is the first hit of that order (it casts as RaycastAll does, so equally close hits are told apart by UUID too).
// Overlaps have no distance: by collider UUID, then body UUID, each (collider, body) once. SphereCast returns the world's
// closest shape-cast hit (PhysicsWorld::ShapeCast chooses among equally close ones by body handle, which bodies get in
// the canonical creation order). M72's CastOcclusion (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md
// decision 3F) has no distance either: by collider UUID, then body UUID and layer.

namespace Engine {

	namespace Utils {

		// The shortest direction a query normalizes (PhysicsSystem.h).
		constexpr float MinDirectionLength = 1.0e-6f;

		// The smallest and largest radius or half extent of a query shape: half the smallest and the largest collider
		// (PhysicsShape::MinColliderSize, MaxColliderSize), beyond which Jolt's collision tolerances break down and its
		// penetration depth overflows as they do for bodies.
		constexpr float MinQueryExtent = PhysicsShape::MinColliderSize / 2.0f;
		constexpr float MaxQueryExtent = PhysicsShape::MaxColliderSize / 2.0f;

		[[nodiscard]] static Status CheckFinite(const glm::vec3& value, std::string_view name)
		{
			if (!IsFinite(value))
				return MakeError(ErrorCode::InvalidArgument, "the query's {} ({}, {}, {}) is not finite", name, value.x, value.y, value.z);
			return {};
		}

		// InvalidArgument unless `value` is finite and within MaxPhysicsCoordinate (a ray's origin or end, a shape's centre).
		[[nodiscard]] static Status CheckPoint(const glm::vec3& value, std::string_view name)
		{
			ENGINE_TRY(CheckFinite(value, name));
			if (!IsWithinPhysicsRange(value))
			{
				return MakeError(ErrorCode::InvalidArgument, "the query's {} ({}, {}, {}) is out of range: each coordinate must be at most {} m", name, value.x,
					value.y, value.z, MaxPhysicsCoordinate);
			}
			return {};
		}

		[[nodiscard]] static Status CheckPositive(float value, std::string_view name)
		{
			if (!std::isfinite(value) || !(value > 0.0f))
				return MakeError(ErrorCode::InvalidArgument, "the query's {} {} is not a finite value above 0", name, value);
			return {};
		}

		// InvalidArgument unless `value` (a radius or half extent) is from MinQueryExtent to MaxQueryExtent.
		[[nodiscard]] static Status CheckExtent(float value, std::string_view name)
		{
			if (!std::isfinite(value) || !(value >= MinQueryExtent) || value > MaxQueryExtent)
				return MakeError(ErrorCode::InvalidArgument, "the query's {} {} is not from {} to {} m", name, value, MinQueryExtent, MaxQueryExtent);
			return {};
		}

		// `direction` scaled to unit length: by its largest component first, so a long but finite vector never overflows.
		[[nodiscard]] static Result<glm::vec3> NormalizeDirection(const glm::vec3& direction)
		{
			ENGINE_TRY(CheckFinite(direction, "direction"));
			const float largest = std::max(std::abs(direction.x), std::max(std::abs(direction.y), std::abs(direction.z)));
			const glm::vec3 scaled = largest > 0.0f ? direction / largest : glm::vec3(0.0f);
			const float length = glm::length(scaled);
			if (!(largest * length >= MinDirectionLength))
			{
				return MakeError(ErrorCode::InvalidArgument, "the query's direction ({}, {}, {}) is shorter than {} and has no direction", direction.x,
					direction.y, direction.z, MinDirectionLength);
			}
			return scaled / length;
		}

		// A rotation normalized like a direction: a zero or non-finite quaternion is refused.
		[[nodiscard]] static Result<glm::quat> NormalizeRotation(const glm::quat& rotation)
		{
			if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z) || !std::isfinite(rotation.w))
				return MakeError(ErrorCode::InvalidArgument, "the query's rotation is not finite");
			const float largest = std::max(std::max(std::abs(rotation.x), std::abs(rotation.y)), std::max(std::abs(rotation.z), std::abs(rotation.w)));
			if (!(largest > 0.0f))
				return MakeError(ErrorCode::InvalidArgument, "the query's rotation is the zero quaternion");
			const glm::quat scaled(rotation.w / largest, rotation.x / largest, rotation.y / largest, rotation.z / largest);
			const float length = glm::length(scaled);
			if (!(largest * length >= MinDirectionLength))
				return MakeError(ErrorCode::InvalidArgument, "the query's rotation is shorter than {}", MinDirectionLength);
			return glm::normalize(scaled);
		}

		// A ray of the world (direction normalized). Errors: non-finite values, a direction without length, a distance <= 0,
		// or an origin or end point beyond MaxPhysicsCoordinate.
		[[nodiscard]] static Result<PhysicsRay> MakeRay(const glm::vec3& origin, const glm::vec3& direction, float maxDistance)
		{
			ENGINE_TRY(CheckPoint(origin, "origin"));
			ENGINE_TRY_ASSIGN(const glm::vec3 unit, NormalizeDirection(direction));
			ENGINE_TRY(CheckPositive(maxDistance, "distance"));
			ENGINE_TRY(CheckPoint(origin + unit * maxDistance, "end point"));
			return PhysicsRay{ .Origin = origin, .Direction = unit, .MaxDistance = maxDistance };
		}

		[[nodiscard]] static bool IsBefore(const PhysicsRaycastHit& a, const PhysicsRaycastHit& b)
		{
			return std::tie(a.Distance, a.Entity, a.Body, a.Point.x, a.Point.y, a.Point.z, a.Normal.x, a.Normal.y, a.Normal.z)
				< std::tie(b.Distance, b.Entity, b.Body, b.Point.x, b.Point.y, b.Point.z, b.Normal.x, b.Normal.y, b.Normal.z);
		}

		[[nodiscard]] static bool IsBefore(const PhysicsOverlapHit& a, const PhysicsOverlapHit& b)
		{
			return std::tie(a.Entity, a.Body) < std::tie(b.Entity, b.Body);
		}

	}

	std::optional<PhysicsOverlapHit> PhysicsSystem::State::ResolveHit(BodyHandle body, uint32_t collider) const
	{
		if (const auto found = Bodies.find(body.GetValue()); found != Bodies.end())
		{
			const PhysicsBodyEntry& entry = found->second;
			const UUID entity = collider < entry.Colliders.size() ? entry.Colliders[collider] : entry.Owner;
			if (!IsPresent(entry.Owner) || !IsPresent(entity))
				return std::nullopt;
			return PhysicsOverlapHit{ .Entity = entity, .Body = entry.Owner };
		}
		if (const UUID character = FindCharacterOwner(body); character.IsValid() && IsPresent(character))
			return PhysicsOverlapHit{ .Entity = character, .Body = character };
		// M49: a foliage body's hit names its Foliage's entity on both counts (PhysicsSystemFoliage.cpp).
		if (const UUID foliage = FindFoliageOwner(body); foliage.IsValid() && IsPresent(foliage))
			return PhysicsOverlapHit{ .Entity = foliage, .Body = foliage };
		return std::nullopt;
	}

	BodyHandle PhysicsSystem::State::FindOwnedBodyHandle(UUID owner) const
	{
		if (const PhysicsBodyEntry* body = FindOwnedBody(owner, PhysicsBodyOrigin::RigidBody))
			return body->Handle;
		if (const auto character = Characters.find(owner); character != Characters.end())
			return character->second.Controller->GetInnerBody();
		if (const PhysicsBodyEntry* body = FindOwnedBody(owner, PhysicsBodyOrigin::ImplicitStatic))
			return body->Handle;
		if (const PhysicsBodyEntry* body = FindOwnedBody(owner, PhysicsBodyOrigin::ImplicitSensor))
			return body->Handle;
		return BodyHandle();
	}

	Result<std::optional<PhysicsRaycastHit>> PhysicsSystem::Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
		PhysicsLayerMask layers) const
	{
		ENGINE_TRY_ASSIGN(std::vector<PhysicsRaycastHit> hits, RaycastAll(origin, direction, maxDistance, layers));
		if (hits.empty())
			return std::optional<PhysicsRaycastHit>();
		return std::optional<PhysicsRaycastHit>(hits.front());
	}

	Result<std::vector<PhysicsRaycastHit>> PhysicsSystem::RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
		PhysicsLayerMask layers) const
	{
		ENGINE_TRY_ASSIGN(const PhysicsRay ray, Utils::MakeRay(origin, direction, maxDistance));
		std::vector<PhysicsRaycastHit> hits;
		if (m_State->World == nullptr)
			return hits;
		for (const PhysicsQueryHit& hit : m_State->World->RaycastAll(ray, { .Layers = layers }))
		{
			if (const std::optional<PhysicsOverlapHit> owner = m_State->ResolveHit(hit.Body, hit.Collider))
				hits.push_back(PhysicsRaycastHit{ .Entity = owner->Entity, .Body = owner->Body, .Point = hit.Point, .Normal = hit.Normal, .Distance = hit.Distance });
		}
		std::sort(hits.begin(), hits.end(), [](const PhysicsRaycastHit& a, const PhysicsRaycastHit& b)
		{
			return Utils::IsBefore(a, b);
		});
		return hits;
	}

	Result<std::vector<PhysicsOcclusionHit>> PhysicsSystem::CastOcclusion(const glm::vec3& from, const glm::vec3& to, PhysicsLayerMask layers,
		const std::array<UUID, 2>& ignoredEntities) const
	{
		ENGINE_TRY(Utils::CheckPoint(from, "start"));
		ENGINE_TRY(Utils::CheckPoint(to, "end point"));
		std::vector<PhysicsOcclusionHit> hits;
		if (m_State->World == nullptr || from == to)
			return hits;
		PhysicsOcclusionFilter filter{ .Layers = layers };
		for (size_t index = 0; index < ignoredEntities.size(); ++index)
		{
			if (ignoredEntities[index].IsValid())
				filter.IgnoreBodies[index] = m_State->FindOwnedBodyHandle(ignoredEntities[index]);
		}
		for (const PhysicsOcclusionCrossing& crossing : m_State->World->CastOcclusion(from, to, filter))
		{
			const std::optional<PhysicsOverlapHit> owner = m_State->ResolveHit(crossing.Body, crossing.Collider);
			if (!owner.has_value())
				continue;
			// The W72.2 review's finding 1: an ignored entity's own colliders never occlude it, also where they are part of an
			// ancestor's body (a collider child of a RigidBody, or gathered into a parent's static body), which owns them.
			if (std::ranges::find(ignoredEntities, owner->Entity) != ignoredEntities.end())
				continue;
			const uint32_t crossings = std::max(crossing.Forward, crossing.Backward);
			const auto same = std::find_if(hits.begin(), hits.end(), [&owner, &crossing](const PhysicsOcclusionHit& hit)
			{
				return hit.Entity == owner->Entity && hit.Body == owner->Body && hit.LayerIndex == crossing.LayerIndex;
			});
			if (same != hits.end())
				same->Crossings += crossings;
			else
				hits.push_back(PhysicsOcclusionHit{ .Entity = owner->Entity, .Body = owner->Body, .LayerIndex = crossing.LayerIndex, .Crossings = crossings });
		}
		std::sort(hits.begin(), hits.end(), [](const PhysicsOcclusionHit& a, const PhysicsOcclusionHit& b)
		{
			return std::tie(a.Entity, a.Body, a.LayerIndex) < std::tie(b.Entity, b.Body, b.LayerIndex);
		});
		return hits;
	}

	Result<std::optional<PhysicsRaycastHit>> PhysicsSystem::SphereCast(const glm::vec3& origin, float radius, const glm::vec3& direction,
		float maxDistance, PhysicsLayerMask layers) const
	{
		ENGINE_TRY(Utils::CheckExtent(radius, "radius"));
		ENGINE_TRY_ASSIGN(const PhysicsRay ray, Utils::MakeRay(origin, direction, maxDistance));
		if (m_State->World == nullptr)
			return std::optional<PhysicsRaycastHit>();
		const std::optional<PhysicsQueryHit> hit =
			m_State->World->ShapeCast(SphereShapeGeometry{ .Radius = radius }, { .Position = ray.Origin }, ray.Direction, ray.MaxDistance, { .Layers = layers });
		if (!hit.has_value())
			return std::optional<PhysicsRaycastHit>();
		const std::optional<PhysicsOverlapHit> owner = m_State->ResolveHit(hit->Body, hit->Collider);
		if (!owner.has_value())
			return std::optional<PhysicsRaycastHit>();
		return std::optional<PhysicsRaycastHit>(
			PhysicsRaycastHit{ .Entity = owner->Entity, .Body = owner->Body, .Point = hit->Point, .Normal = hit->Normal, .Distance = hit->Distance });
	}

	Result<std::vector<PhysicsOverlapHit>> PhysicsSystem::OverlapSphere(const glm::vec3& center, float radius, PhysicsLayerMask layers) const
	{
		ENGINE_TRY(Utils::CheckPoint(center, "centre"));
		ENGINE_TRY(Utils::CheckExtent(radius, "radius"));
		std::vector<PhysicsOverlapHit> hits;
		if (m_State->World == nullptr)
			return hits;
		for (const PhysicsOverlap& overlap : m_State->World->Overlap(SphereShapeGeometry{ .Radius = radius }, { .Position = center }, { .Layers = layers }))
		{
			if (const std::optional<PhysicsOverlapHit> owner = m_State->ResolveHit(overlap.Body, overlap.Collider))
				hits.push_back(*owner);
		}
		std::sort(hits.begin(), hits.end(), [](const PhysicsOverlapHit& a, const PhysicsOverlapHit& b)
		{
			return Utils::IsBefore(a, b);
		});
		hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
		return hits;
	}

	Result<std::vector<PhysicsOverlapHit>> PhysicsSystem::OverlapBox(const glm::vec3& center, const glm::vec3& halfExtents, const glm::quat& rotation,
		PhysicsLayerMask layers) const
	{
		ENGINE_TRY(Utils::CheckPoint(center, "centre"));
		ENGINE_TRY(Utils::CheckExtent(halfExtents.x, "half extent x"));
		ENGINE_TRY(Utils::CheckExtent(halfExtents.y, "half extent y"));
		ENGINE_TRY(Utils::CheckExtent(halfExtents.z, "half extent z"));
		ENGINE_TRY_ASSIGN(const glm::quat unit, Utils::NormalizeRotation(rotation));
		std::vector<PhysicsOverlapHit> hits;
		if (m_State->World == nullptr)
			return hits;
		for (const PhysicsOverlap& overlap :
			m_State->World->Overlap(BoxShapeGeometry{ .HalfExtents = halfExtents }, { .Position = center, .Rotation = unit }, { .Layers = layers }))
		{
			if (const std::optional<PhysicsOverlapHit> owner = m_State->ResolveHit(overlap.Body, overlap.Collider))
				hits.push_back(*owner);
		}
		std::sort(hits.begin(), hits.end(), [](const PhysicsOverlapHit& a, const PhysicsOverlapHit& b)
		{
			return Utils::IsBefore(a, b);
		});
		hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
		return hits;
	}

	Result<std::vector<PhysicsOverlapHit>> PhysicsSystem::OverlapCapsule(const glm::vec3& base, float height, float radius, const glm::quat& rotation,
		PhysicsLayerMask layers) const
	{
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3D): a CharacterController's capsule (its base, total
		// height and radius), standing along the rotation's up axis; its centre half its height up that axis.
		ENGINE_TRY(Utils::CheckPoint(base, "base"));
		ENGINE_TRY(Utils::CheckExtent(radius, "radius"));
		ENGINE_TRY(Utils::CheckExtent(0.5f * height, "half height"));
		if (!(height > 2.0f * radius))
		{
			return MakeError(ErrorCode::InvalidArgument, "the query's capsule needs a height above twice its radius (height {} m, radius {} m)", height,
				radius);
		}
		ENGINE_TRY_ASSIGN(const glm::quat unit, Utils::NormalizeRotation(rotation));
		const glm::vec3 center = base + unit * glm::vec3(0.0f, 0.5f * height, 0.0f);
		ENGINE_TRY(Utils::CheckPoint(center, "centre"));
		std::vector<PhysicsOverlapHit> hits;
		if (m_State->World == nullptr)
			return hits;
		const CapsuleShapeGeometry capsule{ .HalfHeight = 0.5f * height - radius, .Radius = radius };
		for (const PhysicsOverlap& overlap : m_State->World->Overlap(capsule, { .Position = center, .Rotation = unit }, { .Layers = layers }))
		{
			if (const std::optional<PhysicsOverlapHit> owner = m_State->ResolveHit(overlap.Body, overlap.Collider))
				hits.push_back(*owner);
		}
		std::sort(hits.begin(), hits.end(), [](const PhysicsOverlapHit& a, const PhysicsOverlapHit& b)
		{
			return Utils::IsBefore(a, b);
		});
		hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
		return hits;
	}

	std::optional<Aabb> PhysicsSystem::GetBodyBounds(UUID entity) const
	{
		if (m_State->World == nullptr || !m_State->IsPresent(entity))
			return std::nullopt;
		const BodyHandle body = m_State->FindOwnedBodyHandle(entity);
		if (!body.IsValid())
			return std::nullopt;
		return m_State->World->GetBodyBounds(body);
	}

	std::optional<Aabb> PhysicsSystem::GetColliderBounds(UUID entity) const
	{
		if (m_State->World == nullptr || !entity.IsValid() || !m_State->IsPresent(entity))
			return std::nullopt;
		// An entity's colliders may sit in two bodies: its solid ones in an ancestor's compound, its triggers in its own
		// implicit sensor body (§5.3). Every one counts.
		Aabb bounds;
		for (const auto& [value, entry] : m_State->Bodies)
		{
			if (!m_State->IsPresent(entry.Owner))
				continue;
			for (size_t index = 0; index < entry.Colliders.size(); ++index)
			{
				if (entry.Colliders[index] != entity)
					continue;
				if (const std::optional<Aabb> collider = m_State->World->GetSubShapeBounds(entry.Handle, static_cast<uint32_t>(index)))
					bounds.Extend(*collider);
			}
		}
		if (bounds.IsEmpty())
			return std::nullopt;
		return bounds;
	}

	std::optional<PhysicsSurfaceInfo> PhysicsSystem::GetSurface(UUID entity, std::optional<glm::vec3> point) const
	{
		const State& state = *m_State;
		if (state.World == nullptr || !entity.IsValid() || !state.IsPresent(entity))
			return std::nullopt;
		const PhysicsBodyEntry* body = state.FindColliderBody(entity);
		if (body == nullptr || !state.IsPresent(body->Owner))
			return std::nullopt;
		// The component as it is now, which the world takes at the next PreStep (M36, PhysicsSystemSurfaces.cpp).
		const ConstEntity collider = std::as_const(*state.Specification.RuntimeScene).FindEntityByID(entity);
		PhysicsSurfaceInfo info{ .Friction = body->Settings.Friction, .Restitution = body->Settings.Restitution };
		if (const ColliderSurfaceComponent* surface = collider.TryGetComponent<ColliderSurfaceComponent>())
		{
			info = PhysicsSurfaceInfo{ .Friction = surface->Friction,
				.Restitution = surface->Restitution,
				.SurfaceVelocity = TransformSystem::GetWorldRotation(collider) * surface->SurfaceVelocity };
		}
		// M54: a point on a TerrainCollider names its cell (Asset/TerrainLayers.h), as the terrain is now.
		if (!point.has_value() || !collider.HasComponent<TerrainColliderComponent>())
			return info;
		const TerrainComponent& terrain = collider.GetComponent<TerrainComponent>();
		AssetManager* assets = state.Specification.Assets;
		if (assets == nullptr || !terrain.Heightfield.IsValid() || !Utils::IsFinite(*point))
			return std::nullopt;
		const auto load = [assets](AssetHandle handle) -> AssetRef<Asset>
		{
			if (!handle.IsValid())
				return nullptr;
			Result<AssetRef<Asset>> loaded = assets->Load(handle);
			return loaded.has_value() ? std::move(*loaded) : nullptr;
		};
		const AssetRef<HeightfieldData> heightfield = AssetCast<HeightfieldData>(load(terrain.Heightfield.GetHandle()));
		if (heightfield == nullptr || !ValidateHeightfieldData(*heightfield).has_value())
			return std::nullopt;
		const glm::vec3 local(glm::affineInverse(TransformSystem::ComputeWorldMatrix(collider)) * glm::vec4(*point, 1.0f));
		const TerrainExtent extent{ .Size = terrain.Size, .HeightScale = terrain.HeightScale };
		if (!FindTerrainSurfaceCell(*heightfield, extent, glm::vec2(local.x, local.z)).has_value())
			return std::nullopt;
		const AssetRef<TextureData> splat = AssetCast<TextureData>(load(terrain.SplatMap.GetHandle()));
		const AssetRef<TextureData> splat2 = AssetCast<TextureData>(load(terrain.SplatMap2.GetHandle()));
		TerrainSplatMaps maps;
		AddTerrainSplatMap(maps, 0, splat.get());
		AddTerrainSplatMap(maps, 1, splat2.get());
		const uint32_t layerCount = static_cast<uint32_t>(std::min<size_t>(terrain.Layers.size(), MaxTerrainLayers));
		const std::optional<uint32_t> layer = SampleTerrainLayer(*heightfield, extent, glm::vec2(local.x, local.z), maps, layerCount);
		if (!layer.has_value())
			return info;
		return GetTerrainLayerSurface(entity, static_cast<int32_t>(*layer));
	}

	std::optional<PhysicsSurfaceInfo> PhysicsSystem::GetTerrainLayerSurface(UUID entity, int32_t layer) const
	{
		std::optional<PhysicsSurfaceInfo> info = GetSurface(entity);
		if (!info.has_value() || layer < 0)
			return info;
		const ConstEntity collider = std::as_const(*m_State->Specification.RuntimeScene).FindEntityByID(entity);
		const TerrainComponent* terrain = collider.TryGetComponent<TerrainComponent>();
		if (terrain == nullptr || static_cast<size_t>(layer) >= std::min<size_t>(terrain->Layers.size(), MaxTerrainLayers))
			return info;
		info->Layer = layer;
		const TerrainLayer& named = terrain->Layers[static_cast<size_t>(layer)];
		if (!named.Surface.empty())
		{
			info->Name = named.Surface;
			info->Friction = named.Friction;
			info->Restitution = named.Restitution;
			info->SurfaceVelocity = glm::vec3(0.0f);
		}
		return info;
	}

	Result<PhysicsLayerMask> PhysicsSystem::MakeLayerMask(std::span<const std::string_view> names) const
	{
		return m_State->Layers.MakeMask(names);
	}

}
