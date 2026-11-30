#include "EnginePCH.h"
#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/Private/PhysicsSystemState.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <format>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

// The foliage bodies of the play session's physics (PhysicsSystem.h's M49 paragraph; Docs/Decisions/0068-m49-scatter.md
// decision 3G): per Foliage entity, one static compound body for each 32 m cell of its instances that holds a collider
// (PhysicsComposition.h's foliage colliders), made in canonical order of the owners and then cell order after the composed
// bodies, kept apart from them (State::Foliage, State::FoliageBodies), teleported with their entity and hashed after the
// vehicles.

namespace Engine {

	namespace Utils {

		static bool SameMatrixBits(const glm::mat4& a, const glm::mat4& b)
		{
			return std::memcmp(&a, &b, sizeof(glm::mat4)) == 0;
		}

		// The entity's world matrix (PhysicsSystem.cpp's rule): WorldTransformComponent, else computed from the parent chain.
		static glm::mat4 GetFoliageWorldMatrix(ConstEntity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Matrix;
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		// The bodies' world pose: the entity's world translation and rotation (every scale is baked into the colliders).
		static PhysicsPose GetFoliageWorldPose(ConstEntity entity, const glm::mat4& world)
		{
			return PhysicsPose{ .Position = glm::vec3(world[3]), .Rotation = TransformSystem::GetWorldRotation(entity) };
		}

		// Whether `entity` is leaving play: pending destruction or effectively disabled.
		static bool IsLeavingPlay(ConstEntity entity)
		{
			return entity.HasComponent<PendingDestroyTag>() || entity.HasComponent<HierarchyDisabledTag>();
		}

		// What the bodies of `entity`'s `foliage` are made of now (PhysicsFoliageKey).
		static PhysicsFoliageKey MakeFoliageKey(ConstEntity entity, const FoliageComponent& foliage, const PhysicsLayerTable& layers, const AssetManager* assets)
		{
			PhysicsFoliageKey key;
			key.Instances = foliage.Instances.GetHandle();
			key.Version = assets != nullptr && key.Instances.IsValid() ? assets->GetVersion(key.Instances) : 0;
			key.Layers.reserve(foliage.Layers.size());
			for (const FoliageLayer& layer : foliage.Layers)
			{
				PhysicsFoliageLayerKey& part = key.Layers.emplace_back();
				part.Mesh = layer.Mesh.GetHandle();
				part.Collider = layer.Collider;
				part.Radius = layer.ColliderRadius;
				part.Height = layer.ColliderHeight;
				part.HalfExtents = layer.ColliderHalfExtents;
				part.Offset = layer.ColliderOffset;
				if (layer.Collider == FoliageCollider::Mesh && part.Mesh.IsValid() && assets != nullptr)
					part.MeshVersion = assets->GetVersion(part.Mesh);
			}
			key.Layer = layers.FindLayer(foliage.CollisionLayer).value_or(0);
			key.Friction = foliage.Friction;
			key.Restitution = foliage.Restitution;
			key.WorldScale = TransformSystem::GetWorldScale(entity);
			return key;
		}

		static void AppendFoliageU32(std::vector<std::byte>& bytes, uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}

		static void AppendFoliageFloat(std::vector<std::byte>& bytes, float value)
		{
			AppendFoliageU32(bytes, std::bit_cast<uint32_t>(value));
		}

	}

	void PhysicsSystem::State::ConnectFoliageSignals(entt::registry& registry)
	{
		registry.on_construct<FoliageComponent>().connect<&State::OnFoliageChanged>(*this);
		registry.on_update<FoliageComponent>().connect<&State::OnFoliageChanged>(*this);
		registry.on_destroy<FoliageComponent>().connect<&State::OnFoliageChanged>(*this);
	}

	void PhysicsSystem::State::DisconnectFoliageSignals(entt::registry& registry)
	{
		registry.on_construct<FoliageComponent>().disconnect(this);
		registry.on_update<FoliageComponent>().disconnect(this);
		registry.on_destroy<FoliageComponent>().disconnect(this);
	}

	void PhysicsSystem::State::OnFoliageChanged(entt::registry& /*registry*/, entt::entity /*entity*/)
	{
		FoliageChanged = true;
	}

	void PhysicsSystem::State::SynchronizeFoliage(bool all, bool transforms, std::set<UUID>& woken)
	{
		ENGINE_PROFILE_SCOPE("PhysicsSystem::SynchronizeFoliage");
		Scene& scene = *Specification.RuntimeScene;
		const uint64_t structure = scene.GetStructureRevision();
		const uint64_t assets = Specification.Assets != nullptr ? Specification.Assets->GetVersionRevision() : 0;
		// A visit of every Foliage is counted when the scene caused it; one that only follows an asset event (a load, a hot
		// reload: not simulation input, and different in a rendering and a headless session) is not, so the counters stay
		// deterministic (M43's rule, PhysicsSystem.cpp's FindWrittenShapeChanges).
		const bool counted = all || FoliageChanged || FoliageStructure != structure;
		if (counted || (!Foliage.empty() && FoliageAssets != assets))
		{
			FoliageChanged = false;
			FoliageStructure = structure;
			std::vector<entt::entity> holders;
			scene.CollectCanonical<FoliageComponent>(holders);
			// A visit an asset event alone caused counts what the pass without it would have visited (the W49.2 CPU review's
			// finding 3), so a moved Foliage counts alike in a rendering and a headless session.
			scene.AddEntitiesVisited(counted ? holders.size() : CollectFoliageVisits(transforms).size());
			std::set<UUID> visited;
			for (const entt::entity handle : holders)
			{
				visited.insert(scene.GetRegistry().get<IDComponent>(handle).ID);
				SynchronizeFoliageOwner(handle, woken);
			}
			// A Foliage removed (or an entity gone without a flush, which cannot happen in a session) takes its bodies with it; an
			// entity leaving play keeps them until FlushDestroyed.
			std::vector<UUID> stale;
			for (const auto& [owner, entry] : Foliage)
			{
				static_cast<void>(entry);
				const ConstEntity entity = std::as_const(scene).FindEntityByID(owner);
				if (!visited.contains(owner) && (!entity.IsValid() || !Utils::IsLeavingPlay(entity)))
					stale.push_back(owner);
			}
			for (const UUID owner : stale)
				RemoveFoliage(owner, woken);
			MeshShapes.Prune();
			// After the pass: the loads it made moved the revision.
			FoliageAssets = Specification.Assets != nullptr ? Specification.Assets->GetVersionRevision() : 0;
			return;
		}
		const std::vector<entt::entity> owners = CollectFoliageVisits(transforms);
		scene.AddEntitiesVisited(owners.size());
		for (const entt::entity handle : owners)
			SynchronizeFoliageOwner(handle, woken);
	}

	std::vector<entt::entity> PhysicsSystem::State::CollectFoliageVisits(bool transforms) const
	{
		// The Foliage refused for MaxBodies whose bodies now fit (the W49.2 CPU review's finding 2: each takes them at the first
		// synchronization they fit at, in canonical order), and in PreStep those whose world matrix changed since the last
		// PreStep (M43's world-change list).
		std::vector<UUID> ids;
		ids.reserve(Foliage.size());
		for (const auto& [owner, entry] : Foliage)
		{
			if (transforms || (entry.RefusedCells != 0 && FoliageFits(entry.RefusedCells)))
				ids.push_back(owner);
		}
		std::vector<entt::entity> owners;
		if (ids.empty())
			return owners;
		CollectOwnerHandles(ids, owners);
		const Scene& scene = *Specification.RuntimeScene;
		std::erase_if(owners, [this, transforms, &scene](entt::entity handle)
		{
			const PhysicsFoliageEntry& entry = Foliage.at(scene.GetRegistry().get<IDComponent>(handle).ID);
			if (entry.RefusedCells != 0 && FoliageFits(entry.RefusedCells))
				return false;
			return !transforms
				|| (!ChangedTransformsAll && std::find(ChangedTransforms.begin(), ChangedTransforms.end(), handle) == ChangedTransforms.end());
		});
		return owners;
	}

	bool PhysicsSystem::State::FoliageFits(size_t cells) const
	{
		const uint32_t held = World->GetStats().BodyCount;
		const uint32_t maxBodies = Specification.Limits.MaxBodies;
		return held <= maxBodies && cells <= maxBodies - held;
	}

	void PhysicsSystem::State::SynchronizeFoliageOwner(entt::entity handle, std::set<UUID>& woken)
	{
		const Scene& scene = *Specification.RuntimeScene;
		const ConstEntity entity(handle, &scene);
		const FoliageComponent* foliage = entity.TryGetComponent<FoliageComponent>();
		if (foliage == nullptr || Utils::IsLeavingPlay(entity))
			return;
		const UUID id = entity.GetUUID();
		const glm::mat4 world = Utils::GetFoliageWorldMatrix(entity);
		const PhysicsFoliageKey key = Utils::MakeFoliageKey(entity, *foliage, Layers, Specification.Assets);
		if (const auto found = Foliage.find(id); found != Foliage.end() && found->second.Key == key
			&& (found->second.RefusedCells == 0 || !FoliageFits(found->second.RefusedCells)))
		{
			// The same bodies: teleported when the entity's world matrix changed, as an implicit static body is.
			PhysicsFoliageEntry& entry = found->second;
			if (Utils::SameMatrixBits(world, entry.PlacedMatrix))
				return;
			const PhysicsPose target = Utils::GetFoliageWorldPose(entity, world);
			if (!IsPlaceablePhysicsPose(target))
				return;
			for (const PhysicsFoliageBody& body : entry.Bodies)
				World->SetPose(body.Handle, target, true);
			entry.PlacedMatrix = world;
			if (!entry.Bodies.empty())
				CollectPartners(id, woken);
			return;
		}

		RemoveFoliage(id, woken);
		PhysicsFoliageEntry entry;
		entry.PlacedMatrix = world;
		entry.Bodies = MakeFoliageBodies(handle, key.Layer, world, entry.RefusedCells);
		// The versions the making loaded (an asset is at version 0 until its first load).
		entry.Key = Utils::MakeFoliageKey(entity, *foliage, Layers, Specification.Assets);
		Foliage.emplace(id, std::move(entry));
	}

	std::vector<PhysicsFoliageBody> PhysicsSystem::State::MakeFoliageBodies(entt::entity handle, uint32_t layer, const glm::mat4& world, uint32_t& refusedCells)
	{
		refusedCells = 0;
		const Scene& scene = *Specification.RuntimeScene;
		const ConstEntity entity(handle, &scene);
		const FoliageComponent& foliage = entity.GetComponent<FoliageComponent>();
		if (!foliage.Instances.IsValid() || !HasFoliageColliders(foliage))
			return {};
		const UUID id = entity.GetUUID();
		PhysicsBodyPlan plan;
		plan.Owner = id;
		plan.Origin = PhysicsBodyOrigin::Foliage;
		plan.MotionType = PhysicsMotionType::Static;
		plan.Layer = layer;
		if (!Layers.FindLayer(foliage.CollisionLayer).has_value())
		{
			PhysicsDiagnostic diagnostic;
			diagnostic.Code = std::string(PhysicsUnknownLayerCode);
			diagnostic.Severity = DiagnosticSeverity::Error;
			diagnostic.Entity = id;
			diagnostic.Component = "Foliage";
			diagnostic.Field = "CollisionLayer";
			diagnostic.Message = std::format("the Foliage of '{}' ({}) names the layer '{}', which the project's physics settings do not declare; its bodies use "
											 "layer '{}'",
				entity.GetName(), id, foliage.CollisionLayer, DefaultPhysicsLayerName);
			diagnostic.Hint = "declare the layer in the project's physics settings (PhysicsSettings.Layers), or use one of its layers";
			RaiseDiagnostic(std::move(diagnostic));
		}
		if (Specification.Assets == nullptr)
		{
			RaiseBodyError(plan, Error(ErrorCode::Validation, std::format("{}: its Instances cannot load without an asset manager", PhysicsInvalidShapeCode)),
				"Instances");
			return {};
		}
		const AssetHandle asset = foliage.Instances.GetHandle();
		const Result<AssetRef<Asset>> loaded = Specification.Assets->Load(asset);
		const AssetRef<FoliageData> instances = loaded.has_value() ? AssetCast<FoliageData>(*loaded) : nullptr;
		if (instances == nullptr)
		{
			const std::string reason = loaded.has_value() ? std::string("it is not a foliage asset") : std::string(loaded.error().GetMessageText());
			RaiseBodyError(plan,
				Error(ErrorCode::Validation,
					std::format("{}: its Instances {} do not load: {}", PhysicsInvalidShapeCode, Specification.Assets->GetReferencePath(asset), reason)),
				"Instances");
			return {};
		}
		Result<std::vector<FoliageColliderCell>> cells = DescribeFoliageColliders(entity, *instances, Specification.Assets, &MeshShapes);
		if (!cells)
		{
			RaiseBodyError(plan, cells.error());
			return {};
		}
		if (cells->empty())
			return {};

		// The limit: after the composed bodies and every body the world already holds (characters' inner bodies included).
		if (!FoliageFits(cells->size()))
		{
			const uint32_t held = World->GetStats().BodyCount;
			const uint32_t maxBodies = Specification.Limits.MaxBodies;
			refusedCells = static_cast<uint32_t>(cells->size());
			RaiseBodyError(plan,
				Error(ErrorCode::InvalidState,
					std::format("{}: its {} cell bodies do not fit beside the {} bodies the world holds, at most {} in all", PhysicsLimitExceededCode, cells->size(),
						held, maxBodies))
					.WithHint("thin the Foliage's colliding layers, give fewer layers a Collider, or remove bodies elsewhere in the scene"));
			return {};
		}
		// Each cell's shape, then the cells' bodies made as one batch in cell order (decision 3G): all of them or none, so the
		// Foliage collides as a whole or not at all.
		BodyDescription body;
		body.MotionType = PhysicsMotionType::Static;
		body.Pose = Utils::GetFoliageWorldPose(entity, world);
		body.Layer = layer;
		body.Friction = foliage.Friction;
		body.Restitution = foliage.Restitution;
		body.UserData = id.GetValue();
		std::vector<BodyDescription> descriptions(cells->size(), body);
		{
			ENGINE_PROFILE_SCOPE("PhysicsFoliage::Shapes");
			for (size_t index = 0; index < cells->size(); ++index)
			{
				const FoliageColliderCell& cell = (*cells)[index];
				Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create(cell.Shape);
				if (!shape)
				{
					RaiseBodyError(plan, std::move(shape).error().WithContext(std::format("in the foliage cell ({}, {})", cell.Key.x, cell.Key.y)));
					return {};
				}
				descriptions[index].Shape = std::move(*shape);
			}
		}
		const Result<std::vector<BodyHandle>> made = [this, &descriptions]()
		{
			ENGINE_PROFILE_SCOPE("PhysicsFoliage::Bodies");
			return World->CreateBodies(descriptions);
		}();
		if (!made)
		{
			RaiseBodyError(plan, made.error());
			return {};
		}
		std::vector<PhysicsFoliageBody> bodies;
		bodies.reserve(made->size());
		for (size_t index = 0; index < made->size(); ++index)
		{
			const BodyHandle cellBody = (*made)[index];
			bodies.push_back(PhysicsFoliageBody{ .Cell = (*cells)[index].Key, .Handle = cellBody });
			FoliageBodies[cellBody.GetValue()] = id;
		}
		return bodies;
	}

	void PhysicsSystem::State::RemoveFoliage(UUID owner, std::set<UUID>& woken)
	{
		const auto found = Foliage.find(owner);
		if (found == Foliage.end())
			return;
		for (const PhysicsFoliageBody& body : found->second.Bodies)
		{
			const uint32_t handle = body.Handle.GetValue();
			PurgeBodyContacts(handle, woken);
			World->DestroyBody(body.Handle);
			FoliageBodies.erase(handle);
		}
		Foliage.erase(found);
	}

	UUID PhysicsSystem::State::FindFoliageOwner(BodyHandle body) const
	{
		const auto found = FoliageBodies.find(body.GetValue());
		return found != FoliageBodies.end() ? found->second : UUID();
	}

	void PhysicsSystem::State::AppendFoliageHash(std::vector<std::byte>& bytes) const
	{
		// Per owner in canonical order, each body in cell order: the owner, the cell and the pose (a static body has no motion).
		std::vector<UUID> ids;
		for (const auto& [owner, entry] : Foliage)
		{
			if (!entry.Bodies.empty())
				ids.push_back(owner);
		}
		std::vector<entt::entity> owners;
		CollectOwnerHandles(ids, owners);
		const entt::registry& registry = Specification.RuntimeScene->GetRegistry();
		for (const entt::entity handle : owners)
		{
			const UUID id = registry.get<IDComponent>(handle).ID;
			const auto found = Foliage.find(id);
			if (found == Foliage.end())
				continue;
			for (const PhysicsFoliageBody& body : found->second.Bodies)
			{
				const uint64_t value = id.GetValue();
				Utils::AppendFoliageU32(bytes, static_cast<uint32_t>(value & 0xffffffffu));
				Utils::AppendFoliageU32(bytes, static_cast<uint32_t>(value >> 32));
				Utils::AppendFoliageU32(bytes, std::bit_cast<uint32_t>(body.Cell.x));
				Utils::AppendFoliageU32(bytes, std::bit_cast<uint32_t>(body.Cell.y));
				const PhysicsPose pose = World->GetPose(body.Handle);
				Utils::AppendFoliageFloat(bytes, pose.Position.x);
				Utils::AppendFoliageFloat(bytes, pose.Position.y);
				Utils::AppendFoliageFloat(bytes, pose.Position.z);
				Utils::AppendFoliageFloat(bytes, pose.Rotation.x);
				Utils::AppendFoliageFloat(bytes, pose.Rotation.y);
				Utils::AppendFoliageFloat(bytes, pose.Rotation.z);
				Utils::AppendFoliageFloat(bytes, pose.Rotation.w);
			}
		}
	}

	void PhysicsSystem::State::DestroyAllFoliage()
	{
		for (const auto& [handle, owner] : FoliageBodies)
		{
			static_cast<void>(owner);
			World->DestroyBody(BodyHandle(handle));
		}
		FoliageBodies.clear();
		Foliage.clear();
	}

}
