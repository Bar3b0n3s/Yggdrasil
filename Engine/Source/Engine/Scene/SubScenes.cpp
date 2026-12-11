#include "EnginePCH.h"
#include "Engine/Scene/SubScenes.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Clock.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/PrefabLinkComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/DocumentAssetReferences.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/EntityDocument.h"
#include "Engine/Scene/Private/EntityRefRemapper.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/TransformSystem.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		// The registry names decision 3D's rule names besides the UniquePerScene flag.
		constexpr std::string_view SubSceneComponentName = "SubScene";
		constexpr std::string_view WaterComponentName = "Water";
		constexpr std::string_view CameraComponentName = "Camera";
		constexpr std::string_view AudioListenerComponentName = "AudioListener";

		// M65 (W65.3): the assets a loaded asset makes the renderer load besides itself, which a preparation loads in its next
		// round: a mesh's slots' default materials and a material's five textures (the null handle left out).
		static void AppendRenderDependencies(const AssetRef<Asset>& asset, std::vector<AssetHandle>& handles)
		{
			if (const AssetRef<MeshData> mesh = AssetCast<MeshData>(asset))
			{
				for (const MeshMaterialSlot& slot : mesh->Slots)
				{
					if (slot.DefaultMaterial.IsValid())
						handles.push_back(slot.DefaultMaterial);
				}
			}
			else if (const AssetRef<MaterialData> material = AssetCast<MaterialData>(asset))
			{
				for (const TypedAssetHandle<AssetType::Texture>* texture : { &material->BaseColorMap, &material->MetallicRoughnessMap, &material->NormalMap,
						 &material->OcclusionMap, &material->EmissiveMap })
				{
					if (texture->IsValid())
						handles.push_back(texture->GetHandle());
				}
			}
		}

		// M65 (W65.3): the next round of a preparation's loads: the render dependencies of this round's loaded assets that
		// `assets` (sorted) does not hold yet, sorted and unique.
		static std::vector<AssetHandle> NextLoadRound(std::span<const AssetHandle> round, const std::map<AssetHandle, AssetRef<Asset>>& loaded,
			std::span<const AssetHandle> assets)
		{
			std::vector<AssetHandle> next;
			for (const AssetHandle handle : round)
			{
				if (const auto found = loaded.find(handle); found != loaded.end())
					AppendRenderDependencies(found->second, next);
			}
			std::ranges::sort(next);
			const auto [first, last] = std::ranges::unique(next);
			next.erase(first, last);
			std::erase_if(next, [assets](AssetHandle handle)
			{
				return std::ranges::binary_search(assets, handle);
			});
			return next;
		}

		// M65 (decision 3G): whether a preparation that finds an asset in `state` when its round starts loads it as the
		// islands' own: Unloaded, or Loading (the W65.3 review's finding 2a: the editor imports a whole source at once, so a
		// sibling artifact of one the island's round asked for reads Loading until that import publishes them all).
		static bool IsStreamable(AssetState state)
		{
			return state == AssetState::Unloaded || state == AssetState::Loading;
		}

		// True when `ancestor` is `entity` or one of its ancestors.
		static bool IsSelfOrAncestor(ConstEntity ancestor, ConstEntity entity)
		{
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (current == ancestor)
					return true;
			}
			return false;
		}

		// The anchor's Proxy, when it names an entity of the scene that neither is the anchor nor holds it (SUBSCENE_INVALID's
		// case, which would disable the island with it); an invalid handle otherwise.
		static Entity FindProxy(Scene& scene, Entity anchor)
		{
			const Entity proxy = scene.FindEntityByID(anchor.GetComponent<SubSceneComponent>().Proxy);
			if (!proxy.IsValid() || IsSelfOrAncestor(proxy, anchor))
				return {};
			return proxy;
		}

		static void SetSubSceneState(Entity anchor, SubSceneState state)
		{
			anchor.Patch<SubSceneComponent>([state](SubSceneComponent& subScene)
			{
				subScene.State = state;
			});
		}

		// The world position of `entity` from its world matrix as the last transform update left it.
		static glm::dvec3 GetWorldPosition(const Scene& scene, entt::entity entity)
		{
			const WorldTransformComponent* world = scene.GetRegistry().try_get<WorldTransformComponent>(entity);
			return world != nullptr ? glm::dvec3(glm::vec3(world->Matrix[3])) : glm::dvec3(0.0);
		}

		// The squared distance from a Distance anchor's Source to its Center, from the world matrices as the phase finds them;
		// nullopt without a live Source.
		static std::optional<double> GetSourceDistanceSquared(const Scene& scene, Entity anchor)
		{
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			const ConstEntity source = scene.FindEntityByID(subScene.Source);
			if (!source.IsValid())
				return std::nullopt;
			const WorldTransformComponent* world = scene.GetRegistry().try_get<WorldTransformComponent>(anchor.GetHandle());
			const glm::mat4 matrix = world != nullptr ? world->Matrix : glm::mat4(1.0f);
			const glm::dvec3 center(glm::vec3(matrix * glm::vec4(subScene.Center, 1.0f)));
			const glm::dvec3 offset = GetWorldPosition(scene, source.GetHandle()) - center;
			return glm::dot(offset, offset);
		}

		// Checks the cap before a placement creates `additional` entities, as PlaySession::CheckEntityCapacity checks a creation.
		static Status CheckSubSceneCapacity(const Scene& scene, uint32_t limit, size_t additional)
		{
			if (limit == 0)
				return {};
			const size_t count = scene.GetEntityCount();
			if (count > limit || additional > limit - count)
			{
				return std::unexpected(Error(ErrorCode::InvalidState,
					std::format("entity limit {} reached: the island's {} entities would join the scene's {}", limit, additional, count))
						.WithHint("raise the project setting Simulation.MaxEntities, unload another island first, or split the island"));
			}
			const size_t pending = scene.GetPendingDestroyCount();
			if (pending > 2 * static_cast<size_t>(limit) - (count + additional))
			{
				return std::unexpected(Error(ErrorCode::InvalidState,
					std::format("entity limit {} reached: {} entities destroyed this tick still wait for the end-of-tick flush beside {} live ones, and the island's {} more were asked for",
						limit, pending, count, additional))
						.WithHint("load the island in a later tick, or raise the project setting Simulation.MaxEntities"));
			}
			return {};
		}

		// Decision 3D on the "Components" object of a placed entity: the world's settings removed, primaries demoted.
		static void ApplySubSceneSettingRule(const TypeRegistry& registry, Json& entity)
		{
			const auto components = entity.find("Components");
			if (components == entity.end() || !components->is_object())
				return;
			std::vector<std::string> leftOut;
			for (auto component = components->begin(); component != components->end(); ++component)
			{
				const ComponentInfo* info = registry.FindComponent(component.key());
				if (info == nullptr)
					continue;
				switch (GetSubSceneSettingRule(*info, *component))
				{
					case SubSceneSettingRule::Kept:    break;
					case SubSceneSettingRule::LeftOut: leftOut.push_back(component.key()); break;
					case SubSceneSettingRule::Demoted: (*component)["Primary"] = false; break;
				}
			}
			for (const std::string& name : leftOut)
				components->erase(name);
		}

	}

	SubSceneSettingRule GetSubSceneSettingRule(const ComponentInfo& component, const Json& value)
	{
		const std::string_view name = component.GetName();
		if (component.HasFlag(ComponentFlags::UniquePerScene) || name == Utils::SubSceneComponentName)
			return SubSceneSettingRule::LeftOut;
		if (name == Utils::WaterComponentName)
		{
			// A Water without its Shape is the default's, an Ocean.
			const std::optional<JsonReader> shape = JsonReader(value).FindMember("Shape");
			return !shape.has_value() || shape->ReadString().value_or(std::string()) == "Ocean" ? SubSceneSettingRule::LeftOut : SubSceneSettingRule::Kept;
		}
		if (name == Utils::CameraComponentName || name == Utils::AudioListenerComponentName)
		{
			// An AudioListener's Primary defaults to true, a Camera's to false.
			const std::optional<JsonReader> primary = JsonReader(value).FindMember("Primary");
			const bool isPrimary = primary.has_value() ? primary->ReadBool().value_or(false) : name == Utils::AudioListenerComponentName;
			return isPrimary ? SubSceneSettingRule::Demoted : SubSceneSettingRule::Kept;
		}
		return SubSceneSettingRule::Kept;
	}

	std::vector<AssetHandle> FindSubSceneAssets(const Json& document)
	{
		std::vector<AssetHandle> islands;
		const std::optional<JsonReader> entities = JsonReader(document).FindMember("Entities");
		const size_t count = entities.has_value() && entities->IsArray() ? entities->GetArraySize().value_or(0) : 0;
		for (size_t index = 0; index < count; ++index)
		{
			const Result<JsonReader> entity = entities->GetElement(index);
			const std::optional<JsonReader> components = entity.has_value() ? entity->FindMember("Components") : std::nullopt;
			const std::optional<JsonReader> subScene = components.has_value() ? components->FindMember("SubScene") : std::nullopt;
			const std::optional<JsonReader> scene = subScene.has_value() ? subScene->FindMember("Scene") : std::nullopt;
			const Result<UUID> handle = scene.has_value() ? scene->ReadUUID() : Result<UUID>(UUID());
			if (handle.has_value() && handle->IsValid() && std::ranges::find(islands, AssetHandle(*handle)) == islands.end())
				islands.emplace_back(*handle);
		}
		return islands;
	}

	UUID DeriveSubSceneEntityID(UUID anchor, UUID islandEntity)
	{
		return UUID(Hash64(anchor.GetValue(), islandEntity.GetValue()));
	}

	Result<Ref<const SubSceneDocument>> ReadSubSceneDocument(const TypeRegistry& registry, const Json& document, const IFieldSchemaSource* schemas,
		std::string_view sourcePath, LoadReport& report)
	{
		LoadOptions options;
		options.Mode = LoadMode::Strict;
		options.Schemas = schemas;
		options.SourcePath = std::string(sourcePath);
		ENGINE_TRY_ASSIGN(Json validated, SceneSerializer::ReadDocument(registry, document, options, report));
		const auto entities = validated.find("Entities");
		const size_t count = entities != validated.end() && entities->is_array() ? entities->size() : 0;
		return CreateRef<const SubSceneDocument>(SubSceneDocument{
			.Validated = CreateRef<const Json>(std::move(validated)), .SourcePath = std::string(sourcePath), .EntityCount = count });
	}

	Result<SubSceneRead> ReadSubScenePreparation(const TypeRegistry& registry, const Json& document, const IFieldSchemaSource* schemas, std::string_view sourcePath)
	{
		LoadReport report;
		ENGINE_TRY_ASSIGN(Ref<const SubSceneDocument> read, ReadSubSceneDocument(registry, document, schemas, sourcePath, report));
		// The references of what a placement keeps: the world's settings are never placed, so never loaded for it.
		Json placed = *read->Validated;
		if (const auto entities = placed.find("Entities"); entities != placed.end() && entities->is_array())
		{
			for (Json& entity : *entities)
				Utils::ApplySubSceneSettingRule(registry, entity);
		}
		std::vector<AssetHandle> assets = CollectDocumentAssetReferences(placed, registry, schemas);
		return SubSceneRead{ .Document = std::move(read), .Assets = std::move(assets) };
	}

	Result<SubScenePlacement> PlaceSubScene(Scene& scene, Entity anchor, const Json& document, const SubScenePlacementOptions& options,
		LoadReport& report)
	{
		ENGINE_TRY_ASSIGN(const Ref<const SubSceneDocument> read,
			ReadSubSceneDocument(scene.GetTypeRegistry(), document, options.Schemas, options.SourcePath, report));
		return PlaceSubScene(scene, anchor, *read, options, report);
	}

	Result<SubScenePlacement> PlaceSubScene(Scene& scene, Entity anchor, const SubSceneDocument& document, const SubScenePlacementOptions& options,
		LoadReport& report)
	{
		ENGINE_PROFILE_SCOPE("SubScenes::Place");
		if (!anchor.IsValid() || anchor.GetScene() != &scene || !anchor.HasComponent<SubSceneComponent>())
			return MakeError(ErrorCode::InvalidArgument, "a sub-scene is placed under a live entity of the scene with a SubScene component");
		const TypeRegistry& registry = scene.GetTypeRegistry();
		const UUID anchorID = anchor.GetUUID();
		ENGINE_CORE_ASSERT(document.Validated != nullptr, "A read sub-scene document holds its validated document");
		const Json& validated = *document.Validated;
		const auto entitiesMember = validated.find("Entities");
		const Json empty = Json::array();
		const Json& entities = entitiesMember != validated.end() && entitiesMember->is_array() ? *entitiesMember : empty;
		const auto versionsMember = validated.find("ComponentVersions");
		const Json* componentVersions = versionsMember != validated.end() && versionsMember->is_object() ? &*versionsMember : nullptr;

		// Everything that can fail is checked before the first entity is made.
		ENGINE_TRY(Utils::CheckSubSceneCapacity(scene, options.MaxEntities, entities.size()));
		Utils::EntityIdMap ids;
		ids.reserve(entities.size());
		for (const Json& entity : entities)
		{
			const UUID id = Utils::ReadEntityUUID(entity, "ID");
			const UUID derived = DeriveSubSceneEntityID(anchorID, id);
			if (scene.FindEntityByID(derived).IsValid())
			{
				return MakeError(ErrorCode::InvalidState, "the island's entity {} would get the id {} under the anchor {}, which the scene already uses", id,
					derived, anchorID);
			}
			ids.emplace(id, derived);
		}

		const Utils::EntityRefRemapper remapper(registry, options.Schemas, ids);
		const ComponentInfo* linkInfo = registry.FindComponent<PrefabLinkComponent>();
		LoadOptions loadOptions;
		loadOptions.Mode = LoadMode::Strict;
		loadOptions.Schemas = options.Schemas;
		loadOptions.SourcePath = document.SourcePath;
		SubScenePlacement placement;
		placement.Entities.reserve(entities.size());
		std::vector<Entity> roots;
		for (size_t index = 0; index < entities.size(); ++index)
		{
			Json entity = entities[index];
			const bool root = !Utils::ReadEntityUUID(entity, "Parent").IsValid();
			remapper.RemapEntity(entity);
			// The remapper leaves the engine-maintained links alone; a placed member's InstanceRoot names the placed root.
			if (const auto components = entity.find("Components"); linkInfo != nullptr && components != entity.end() && components->is_object())
			{
				if (const auto link = components->find(linkInfo->GetName()); link != components->end() && link->is_object())
				{
					if (const auto instanceRoot = link->find("InstanceRoot"); instanceRoot != link->end())
					{
						if (const auto mapped = ids.find(Utils::ReadEntityUUID(*link, "InstanceRoot")); mapped != ids.end())
							*instanceRoot = mapped->second.ToString();
					}
				}
			}
			if (root)
				entity["Parent"] = anchorID.ToString();
			Utils::ApplySubSceneSettingRule(registry, entity);

			Result<Entity> created =
				Utils::EntityFromJson(scene, JsonReader(entity, JsonReader::AppendPointer("/Entities", index)), std::nullopt, componentVersions, loadOptions, report);
			if (!created)
			{
				// Defensive: a document the strict read accepted creates every entity. Whatever was made goes again.
				for (auto made = roots.rbegin(); made != roots.rend(); ++made)
				{
					if (made->IsValid())
						scene.DestroyEntity(*made);
				}
				return std::unexpected(Utils::WithSourceFile(std::move(created).error(), document.SourcePath));
			}
			placement.Entities.push_back(created->GetUUID());
			scene.GetRegistry().emplace<SubSceneMemberTag>(created->GetHandle(), SubSceneMemberTag{ .Anchor = anchorID, .Root = root });
			if (root)
			{
				roots.push_back(*created);
				placement.Roots.push_back(created->GetUUID());
			}
		}

		if (const Entity proxy = Utils::FindProxy(scene, anchor))
		{
			placement.ProxyWasActive = proxy.IsActiveSelf();
			proxy.SetActive(false);
		}
		Utils::SetSubSceneState(anchor, SubSceneState::Loaded);
		return placement;
	}

	void CollectSubSceneMembers(const Scene& scene, UUID anchor, bool rootsOnly, std::vector<entt::entity>& members)
	{
		members.clear();
		for (const auto [entity, tag] : scene.GetRegistry().view<const SubSceneMemberTag>(entt::exclude<PendingDestroyTag>).each())
		{
			if (tag.Anchor == anchor && (tag.Root || !rootsOnly))
				members.push_back(entity);
		}
		scene.SortCanonical(members);
	}

	void CollectSubSceneRoots(const Scene& scene, UUID anchor, std::vector<entt::entity>& roots)
	{
		CollectSubSceneMembers(scene, anchor, true, roots);
	}

	size_t UnloadSubScene(Scene& scene, Entity anchor, const std::map<UUID, bool>& proxyStates)
	{
		ENGINE_PROFILE_SCOPE("SubScenes::Unload");
		ENGINE_CORE_ASSERT(anchor.IsValid() && anchor.GetScene() == &scene && anchor.HasComponent<SubSceneComponent>(),
			"UnloadSubScene needs a live SubScene anchor of the scene");
		const UUID anchorID = anchor.GetUUID();
		const auto isMember = [&scene, anchorID](entt::entity entity)
		{
			const SubSceneMemberTag* tag = scene.GetRegistry().try_get<SubSceneMemberTag>(entity);
			return tag != nullptr && tag->Anchor == anchorID;
		};
		size_t destroyed = 0;
		std::vector<entt::entity> members;
		CollectSubSceneMembers(scene, anchorID, false, members);
		// The lead's W50.2 review (finding 2): a nested island goes with its anchor, unloaded first (its own nested ones before
		// it), in canonical order, so none of it is left at the world's root with its derived ids.
		for (const entt::entity handle : members)
		{
			const Entity inner(handle, &scene);
			const SubSceneComponent* subScene = inner.IsValid() ? inner.TryGetComponent<SubSceneComponent>() : nullptr;
			if (subScene != nullptr && (subScene->State == SubSceneState::Loaded || subScene->State == SubSceneState::Unloading))
				destroyed += UnloadSubScene(scene, inner, proxyStates);
		}
		// A world entity never dies with an island: each entity that is not the island's but whose parent is one of its members
		// (the player on an island's raft, a world object a script parented there) moves to the world's root first, keeping its
		// world transform, in canonical order.
		CollectSubSceneMembers(scene, anchorID, false, members);
		std::vector<entt::entity> guests;
		for (const entt::entity member : members)
		{
			for (const UUID child : Entity(member, &scene).GetChildren())
			{
				const Entity entity = scene.FindEntityByID(child);
				if (entity.IsValid() && !isMember(entity.GetHandle()))
					guests.push_back(entity.GetHandle());
			}
		}
		scene.SortCanonical(guests);
		for (const entt::entity guest : guests)
		{
			const Entity entity(guest, &scene);
			// A world matrix the root cannot hold as a local transform (a degenerate scale) keeps the local one instead, which
			// cannot fail: a live entity moved to the root with its local transform (a guest is never an ancestor of the root).
			if (!scene.SetParent(entity, Entity(), std::nullopt, true).has_value())
			{
				const Status moved = scene.SetParent(entity, Entity(), std::nullopt, false);
				ENGINE_CORE_VERIFY(moved.has_value(), "moving the world entity '{}' out of an island to the root failed: {}", entity.GetName(),
					moved ? std::string() : moved.error().ToString());
			}
		}
		// Every member goes: the roots in canonical order with their subtrees, then each member a script moved out of them.
		std::vector<entt::entity> roots;
		CollectSubSceneRoots(scene, anchorID, roots);
		for (const entt::entity handle : roots)
		{
			const Entity root(handle, &scene);
			if (!root.IsValid())
				continue;
			scene.DestroyEntity(root);
			++destroyed;
		}
		CollectSubSceneMembers(scene, anchorID, false, members);
		for (const entt::entity handle : members)
		{
			const Entity member(handle, &scene);
			if (!member.IsValid())
				continue;
			scene.DestroyEntity(member);
			++destroyed;
		}
		if (const Entity proxy = Utils::FindProxy(scene, anchor))
		{
			const auto saved = proxyStates.find(anchorID);
			proxy.SetActive(saved == proxyStates.end() || saved->second);
		}
		Utils::SetSubSceneState(anchor, SubSceneState::Unloaded);
		return destroyed;
	}

	void JoinParentSubScene(Scene& scene, Entity entity)
	{
		ENGINE_CORE_ASSERT(entity.IsValid() && entity.GetScene() == &scene, "JoinParentSubScene needs a live entity of the scene");
		const Entity parent = entity.GetParent();
		const SubSceneMemberTag* tag = parent.IsValid() ? scene.GetRegistry().try_get<SubSceneMemberTag>(parent.GetHandle()) : nullptr;
		if (tag == nullptr)
			return;
		const UUID anchor = tag->Anchor;
		std::vector<Entity> pending{ entity };
		while (!pending.empty())
		{
			const Entity member = pending.back();
			pending.pop_back();
			scene.GetRegistry().emplace_or_replace<SubSceneMemberTag>(member.GetHandle(), SubSceneMemberTag{ .Anchor = anchor, .Root = false });
			for (const UUID child : member.GetChildren())
			{
				if (const Entity next = scene.FindEntityByID(child))
					pending.push_back(next);
			}
		}
	}

	SubSceneAssetOwners::~SubSceneAssetOwners()
	{
		ENGINE_CORE_ASSERT(m_Systems.empty(), "An island-asset owner record went before {} of its sub-scene systems", m_Systems.size());
	}

	uint32_t SubSceneAssetOwners::TakeEndReleases()
	{
		return std::exchange(m_EndReleases, 0);
	}

	SubSceneSystem::SubSceneSystem(const SubSceneSystemSpecification& specification)
		: m_Specification(specification)
	{
		if (m_Specification.Owners != nullptr)
			m_Specification.Owners->m_Systems.push_back(this);
	}

	SubSceneSystem::~SubSceneSystem()
	{
		// Decision 3D's cancellation: every job a preparation started ends before the system goes, and its result is taken
		// and released here, on the main thread (a PhysicsShape is released on the main thread).
		for (auto& [anchor, preparation] : m_Prepared)
			TakeJobs(preparation);
		for (Preparation& preparation : m_Abandoned)
			TakeJobs(preparation);
		LeaveOwners();
	}

	void SubSceneSystem::TakeJobs(Preparation& preparation)
	{
		if (preparation.DocumentLoad.IsValid())
			static_cast<void>(std::exchange(preparation.DocumentLoad, {}).Take());
		if (preparation.Read.IsValid())
			static_cast<void>(std::exchange(preparation.Read, {}).Take());
		for (JobHandle<AssetRef<Asset>>& load : preparation.Loads)
		{
			if (load.IsValid())
				static_cast<void>(std::exchange(load, {}).Take());
		}
		if (preparation.ShapesJob.IsValid())
			static_cast<void>(std::exchange(preparation.ShapesJob, {}).Take());
	}

	void SubSceneSystem::LeaveOwners()
	{
		if (m_Specification.Owners == nullptr)
			return;
		std::erase(m_Specification.Owners->m_Systems, this);
		m_Specification.Owners = nullptr;
	}

	Status SubSceneSystem::Request(Scene& scene, UUID anchor, bool load, uint64_t worldTick)
	{
		const Entity entity = scene.FindEntityByID(anchor);
		if (!entity.IsValid() || !entity.HasComponent<SubSceneComponent>())
			return MakeError(ErrorCode::NotFound, "no live SubScene anchor {} in the scene", anchor);
		const SubSceneComponent& subScene = entity.GetComponent<SubSceneComponent>();
		if (load)
		{
			switch (subScene.State)
			{
				case SubSceneState::Unloaded:
				case SubSceneState::Failed:
				{
					const uint64_t activation = worldTick + subScene.ActivationDelayTicks;
					if (activation > std::numeric_limits<uint32_t>::max())
						return MakeError(ErrorCode::InvalidState, "the activation tick {} is beyond ActivationTick's range", activation);
					Abandon(anchor);
					entity.Patch<SubSceneComponent>([activation](SubSceneComponent& component)
					{
						component.State = SubSceneState::Preparing;
						component.ActivationTick = static_cast<uint32_t>(activation);
					});
					return {};
				}
				case SubSceneState::Unloading: Utils::SetSubSceneState(entity, SubSceneState::Loaded); return {};
				case SubSceneState::Preparing:
				case SubSceneState::Loaded:    return {};
			}
			return {};
		}
		switch (subScene.State)
		{
			case SubSceneState::Loaded: Utils::SetSubSceneState(entity, SubSceneState::Unloading); return {};
			case SubSceneState::Preparing:
				Abandon(anchor);
				Utils::SetSubSceneState(entity, SubSceneState::Unloaded);
				return {};
			case SubSceneState::Unloaded:
			case SubSceneState::Unloading:
			case SubSceneState::Failed:    return {};
		}
		return {};
	}

	Status SubSceneSystem::Start(Entity anchor, AssetHandle handle, bool buildShapes)
	{
		ENGINE_PROFILE_SCOPE("SubScenes::Prepare");
		if (!handle.IsValid())
			return MakeError(ErrorCode::InvalidArgument, "the SubScene names no scene");
		Preparation preparation;
		preparation.Scene = handle;
		preparation.SourcePath = m_Specification.Assets != nullptr ? m_Specification.Assets->GetReferencePath(handle) : std::string();
		// Where the island will stand: its anchor's world matrix and mirror parity now, as TransformSystem::GetWorldScale reads
		// them (a prepared shape whose scale differs at the activation tick is built again then).
		preparation.AnchorWorld = TransformSystem::ComputeWorldMatrix(anchor);
		for (ConstEntity current = anchor; current.IsValid(); current = current.GetParent())
		{
			const glm::vec3& scale = current.GetComponent<TransformComponent>().Scale;
			for (glm::length_t axis = 0; axis < 3; ++axis)
			{
				if (scale[axis] < 0.0f)
					preparation.AnchorMirror[axis] = !preparation.AnchorMirror[axis];
			}
		}
		preparation.BuildShapes = buildShapes;

		Ref<const Json> open;
		if (m_Specification.Documents != nullptr)
		{
			if (const auto found = m_Specification.Documents->find(handle); found != m_Specification.Documents->end())
				open = found->second;
		}
		if (open == nullptr)
		{
			if (m_Specification.Assets == nullptr)
				return MakeError(ErrorCode::InvalidState, "loading a sub-scene requires an asset manager");
			const AssetType type = m_Specification.Assets->GetAssetType(handle);
			if (type == AssetType::None)
				return MakeError(ErrorCode::NotFound, "the SubScene's scene {} is no asset of the project", handle);
			if (type != AssetType::Scene)
				return MakeError(ErrorCode::Validation, "the SubScene's asset {} is not a Scene", handle);
		}

		preparation.Registry = &anchor.GetScene()->GetTypeRegistry();
		if (m_Specification.Jobs == nullptr)
		{
			PrepareInline(preparation);
		}
		else if (open != nullptr)
		{
			const TypeRegistry* registry = preparation.Registry;
			preparation.Read = m_Specification.Jobs->Submit(
				[registry, open, schemas = m_Specification.Schemas, path = preparation.SourcePath]() -> Result<SubSceneRead>
			{
				return ReadSubScenePreparation(*registry, *open, schemas.get(), path);
			});
			preparation.Stage = PreparationStage::Read;
		}
		else
		{
			// M65 (decision 3G): a scene asset nobody had loaded is the island's to release.
			if (m_Specification.Assets->GetState(handle) == AssetState::Unloaded)
				preparation.Streamed.push_back(handle);
			preparation.DocumentLoad = m_Specification.Assets->LoadAsync(handle);
		}
		// What is done already (a document loaded or read inline) goes on to its next stage at once.
		if (m_Specification.Jobs != nullptr)
			static_cast<void>(Advance(preparation));
		m_Prepared.insert_or_assign(anchor.GetUUID(), std::move(preparation));
		return {};
	}

	void SubSceneSystem::PrepareInline(Preparation& preparation) const
	{
		// Without jobs every stage runs now, M50's synchronous preparation; a failure still waits for the activation tick.
		preparation.Stage = PreparationStage::Done;
		Ref<const Json> document;
		if (m_Specification.Documents != nullptr)
		{
			if (const auto open = m_Specification.Documents->find(preparation.Scene); open != m_Specification.Documents->end())
				document = open->second;
		}
		if (document == nullptr)
		{
			if (m_Specification.Assets->GetState(preparation.Scene) == AssetState::Unloaded)
				preparation.Streamed.push_back(preparation.Scene);
			Result<AssetRef<Asset>> loaded = m_Specification.Assets->Load(preparation.Scene);
			if (!loaded)
			{
				preparation.Failure = std::move(loaded).error();
				return;
			}
			const AssetRef<SceneData> data = AssetCast<SceneData>(*loaded);
			if (data == nullptr || data->Document == nullptr)
			{
				preparation.Failure = Error(ErrorCode::Validation, std::format("the SubScene's asset {} is not a Scene", preparation.Scene));
				return;
			}
			document = data->Document;
		}
		const TypeRegistry* registry = preparation.Registry;
		Result<SubSceneRead> read = ReadSubScenePreparation(*registry, *document, m_Specification.Schemas.get(), preparation.SourcePath);
		if (!read)
		{
			preparation.Failure = std::move(read).error();
			return;
		}
		preparation.Document = std::move(read->Document);
		preparation.Assets = std::move(read->Assets);
		if (m_Specification.Assets != nullptr)
		{
			// The document's references, then their render dependencies in rounds (M65, W65.3), each round in handle order.
			std::vector<AssetHandle> round = preparation.Assets;
			while (!round.empty())
			{
				for (const AssetHandle handle : round)
				{
					if (Utils::IsStreamable(m_Specification.Assets->GetState(handle)))
						preparation.Streamed.push_back(handle);
					if (Result<AssetRef<Asset>> asset = m_Specification.Assets->Load(handle); asset.has_value() && *asset != nullptr)
						preparation.Loaded.emplace(handle, std::move(*asset));
				}
				std::vector<AssetHandle> next = Utils::NextLoadRound(round, preparation.Loaded, preparation.Assets);
				preparation.Assets.insert(preparation.Assets.end(), next.begin(), next.end());
				std::ranges::sort(preparation.Assets);
				round = std::move(next);
			}
			for (const AssetHandle handle : preparation.Assets)
			{
				if (preparation.Loaded.contains(handle))
					preparation.Prefetch.push_back(handle);
			}
		}
		if (preparation.BuildShapes)
			preparation.Shapes = PreparePhysicsShapes(*registry, *preparation.Document->Validated, preparation.AnchorWorld, preparation.AnchorMirror, preparation.Loaded);
	}

	bool SubSceneSystem::Advance(Preparation& preparation) const
	{
		const TypeRegistry* registry = preparation.Registry;
		for (;;)
		{
			switch (preparation.Stage)
			{
				case PreparationStage::Document:
				{
					if (!preparation.DocumentLoad.IsReady())
						return false;
					Result<AssetRef<Asset>> loaded = std::exchange(preparation.DocumentLoad, {}).Take();
					const AssetRef<SceneData> data = loaded.has_value() ? AssetCast<SceneData>(*loaded) : nullptr;
					if (!loaded || data == nullptr || data->Document == nullptr)
					{
						preparation.Failure = loaded ? Error(ErrorCode::Validation, std::format("the SubScene's asset {} is not a Scene", preparation.Scene))
													 : std::move(loaded).error();
						preparation.Stage = PreparationStage::Done;
						continue;
					}
					preparation.Read = m_Specification.Jobs->Submit(
						[registry, document = data->Document, schemas = m_Specification.Schemas, path = preparation.SourcePath]() -> Result<SubSceneRead>
					{
						return ReadSubScenePreparation(*registry, *document, schemas.get(), path);
					});
					preparation.Stage = PreparationStage::Read;
					continue;
				}
				case PreparationStage::Read:
				{
					if (!preparation.Read.IsReady())
						return false;
					Result<SubSceneRead> read = std::exchange(preparation.Read, {}).Take();
					if (!read)
					{
						preparation.Failure = std::move(read).error();
						preparation.Stage = PreparationStage::Done;
						continue;
					}
					preparation.Document = std::move(read->Document);
					preparation.Assets = std::move(read->Assets);
					if (m_Specification.Assets != nullptr)
						StartLoadRound(preparation, preparation.Assets);
					preparation.Stage = PreparationStage::Assets;
					continue;
				}
				case PreparationStage::Assets:
				{
					const bool loaded = std::ranges::all_of(preparation.Loads, [](const JobHandle<AssetRef<Asset>>& load)
					{
						return load.IsReady();
					});
					if (!loaded)
						return false;
					// A load that failed is no failure of the island: whatever uses the asset reports it, as without a preparation.
					for (size_t index = 0; index < preparation.Loads.size(); ++index)
					{
						Result<AssetRef<Asset>> asset = std::exchange(preparation.Loads[index], {}).Take();
						if (asset.has_value() && *asset != nullptr)
							preparation.Loaded.emplace(preparation.Round[index], std::move(*asset));
					}
					preparation.Loads.clear();
					// M65 (W65.3): the render dependencies of this round's assets, the next round, until a round adds none.
					std::vector<AssetHandle> next = Utils::NextLoadRound(preparation.Round, preparation.Loaded, preparation.Assets);
					preparation.Round.clear();
					if (!next.empty())
					{
						preparation.Assets.insert(preparation.Assets.end(), next.begin(), next.end());
						std::ranges::sort(preparation.Assets);
						StartLoadRound(preparation, next);
						continue;
					}
					for (const AssetHandle handle : preparation.Assets)
					{
						if (preparation.Loaded.contains(handle))
							preparation.Prefetch.push_back(handle);
					}
					if (!preparation.BuildShapes)
					{
						preparation.Stage = PreparationStage::Done;
						continue;
					}
					preparation.ShapesJob = m_Specification.Jobs->Submit([registry, document = preparation.Document->Validated, world = preparation.AnchorWorld,
																			 mirror = preparation.AnchorMirror, assets = preparation.Loaded]() -> Result<std::vector<PreparedPhysicsShape>>
					{
						return PreparePhysicsShapes(*registry, *document, world, mirror, assets);
					});
					preparation.Stage = PreparationStage::Shapes;
					continue;
				}
				case PreparationStage::Shapes:
				{
					if (!preparation.ShapesJob.IsReady())
						return false;
					Result<std::vector<PreparedPhysicsShape>> shapes = std::exchange(preparation.ShapesJob, {}).Take();
					if (shapes.has_value())
						preparation.Shapes = std::move(*shapes);
					preparation.Stage = PreparationStage::Done;
					continue;
				}
				case PreparationStage::Done: return true;
			}
			return true;
		}
	}

	void SubSceneSystem::StartLoadRound(Preparation& preparation, std::span<const AssetHandle> handles) const
	{
		preparation.Round.assign(handles.begin(), handles.end());
		preparation.Loads.reserve(preparation.Loads.size() + handles.size());
		for (const AssetHandle handle : preparation.Round)
		{
			// M65 (decision 3G): an asset nobody had loaded is the islands' to release.
			if (Utils::IsStreamable(m_Specification.Assets->GetState(handle)))
				preparation.Streamed.push_back(handle);
			preparation.Loads.push_back(m_Specification.Assets->LoadAsync(handle));
		}
	}

	void SubSceneSystem::WaitForStage(const Preparation& preparation)
	{
		switch (preparation.Stage)
		{
			case PreparationStage::Document: static_cast<void>(preparation.DocumentLoad.Wait()); return;
			case PreparationStage::Read:     static_cast<void>(preparation.Read.Wait()); return;
			case PreparationStage::Assets:
				for (const JobHandle<AssetRef<Asset>>& load : preparation.Loads)
				{
					if (load.IsValid())
						static_cast<void>(load.Wait());
				}
				return;
			case PreparationStage::Shapes: static_cast<void>(preparation.ShapesJob.Wait()); return;
			case PreparationStage::Done:   return;
		}
	}

	void SubSceneSystem::Wait(UUID anchor, Preparation& preparation, bool activation)
	{
		ENGINE_PROFILE_SCOPE("SubScenes::Wait");
		const bool ready = Advance(preparation);
		SystemClock clock;
		if (!ready)
		{
			// Only the SubScenes phase's activations (the W65.2 review's finding 5): a start island's wait is the session's
			// creation's or a transition's, whose anchor is not yet the session's scene's.
			if (activation && m_Specification.OnWait)
				m_Specification.OnWait(anchor);
			static_cast<void>(clock.Delta());
			// On the preparation's own jobs alone: a job never waits for the main thread, so each ends.
			while (!Advance(preparation))
				WaitForStage(preparation);
		}
		// Its loads published (AssetManager::WaitFor drains the main-thread queue), so the placement and its bodies find them
		// loaded at the versions the shapes were keyed for; nothing the drain runs touches the session (decision 3D).
		if (m_Specification.Assets != nullptr)
		{
			std::vector<AssetHandle> handles = preparation.Assets;
			handles.push_back(preparation.Scene);
			m_Specification.Assets->WaitFor(handles);
		}
		if (!ready && activation)
		{
			const double milliseconds = clock.Delta() * 1000.0;
			++m_Streaming.Stalls;
			m_Streaming.LastStallMilliseconds = milliseconds;
			m_Streaming.MaxStallMilliseconds = std::max(m_Streaming.MaxStallMilliseconds, milliseconds);
		}
	}

	void SubSceneSystem::Abandon(UUID anchor)
	{
		const auto found = m_Prepared.find(anchor);
		if (found == m_Prepared.end())
			return;
		Preparation& preparation = found->second;
		// M65 (decision 3G): what it loaded is released unless an island uses it.
		NoteStreamed(preparation, true);
		const bool running = preparation.DocumentLoad.IsValid() || preparation.Read.IsValid() || preparation.ShapesJob.IsValid()
			|| std::ranges::any_of(preparation.Loads, [](const JobHandle<AssetRef<Asset>>& load)
		{
			return load.IsValid();
		});
		if (running)
			m_Abandoned.push_back(std::move(preparation));
		m_Prepared.erase(found);
	}

	void SubSceneSystem::Poll()
	{
		for (auto& [anchor, preparation] : m_Prepared)
			static_cast<void>(Advance(preparation));
		// A cancelled preparation goes once its jobs have ended, their results taken here.
		std::erase_if(m_Abandoned, [](Preparation& preparation)
		{
			const bool ended = (!preparation.DocumentLoad.IsValid() || preparation.DocumentLoad.IsReady()) && (!preparation.Read.IsValid() || preparation.Read.IsReady())
				&& (!preparation.ShapesJob.IsValid() || preparation.ShapesJob.IsReady())
				&& std::ranges::all_of(preparation.Loads, [](const JobHandle<AssetRef<Asset>>& load)
			{
				return !load.IsValid() || load.IsReady();
			});
			if (!ended)
				return false;
			if (preparation.DocumentLoad.IsValid())
				static_cast<void>(preparation.DocumentLoad.Take());
			if (preparation.Read.IsValid())
				static_cast<void>(preparation.Read.Take());
			for (JobHandle<AssetRef<Asset>>& load : preparation.Loads)
			{
				if (load.IsValid())
					static_cast<void>(load.Take());
			}
			if (preparation.ShapesJob.IsValid())
				static_cast<void>(preparation.ShapesJob.Take());
			return true;
		});
	}

	SubSceneStreamingStats SubSceneSystem::GetStreamingStats(const Scene& scene) const
	{
		SubSceneStreamingStats stats = m_Streaming;
		stats.Preparing = 0;
		stats.Prepared = 0;
		stats.Releasing = static_cast<uint32_t>(m_Abandoned.size());
		for (const auto [entity, subScene] : scene.GetRegistry().view<const SubSceneComponent>(entt::exclude<PendingDestroyTag>).each())
		{
			if (subScene.State != SubSceneState::Preparing)
				continue;
			++stats.Preparing;
			const ConstEntity anchor(entity, &scene);
			if (IsPrepared(anchor.GetUUID()))
				++stats.Prepared;
		}
		return stats;
	}

	bool SubSceneSystem::IsPrepared(UUID anchor) const
	{
		const auto found = m_Prepared.find(anchor);
		return found != m_Prepared.end() && found->second.Stage == PreparationStage::Done;
	}

	void SubSceneSystem::Fail(const Scene& scene, Entity anchor, const Error& error)
	{
		Abandon(anchor.GetUUID());
		Utils::SetSubSceneState(anchor, SubSceneState::Failed);
		ENGINE_CORE_ERROR("The SubScene anchor '{}' failed to load its island: {}", scene.GetEntityPath(anchor), error);
	}

	bool SubSceneSystem::Activate(Scene& scene, Entity anchor, Preparation& preparation, SubSceneEvent& event)
	{
		if (preparation.Failure.has_value())
		{
			const Error failure = *preparation.Failure;
			Fail(scene, anchor, failure);
			return false;
		}
		ENGINE_CORE_ASSERT(preparation.Document != nullptr, "A complete preparation without a failure holds its document");
		// The W65.2 review's finding 1 (gate 9): the island's loads are observed here, at its activation, once each, whenever
		// their publications ran (the wait's drains observe nothing): its scene asset, unless an open tab's document stood in,
		// and every asset its preparation loaded. Each is loaded already, so this is a lookup.
		if (m_Specification.Assets != nullptr)
		{
			const bool open = m_Specification.Documents != nullptr && m_Specification.Documents->contains(preparation.Scene);
			if (!open)
				static_cast<void>(m_Specification.Assets->Load(preparation.Scene));
			for (const auto& [handle, asset] : preparation.Loaded)
				static_cast<void>(m_Specification.Assets->Load(handle));
		}
		const Ref<const SubSceneDocument> document = preparation.Document;
		LoadReport report;
		const SubScenePlacementOptions options{ .Schemas = m_Specification.Schemas.get(), .SourcePath = document->SourcePath, .MaxEntities = m_Specification.MaxEntities };
		Result<SubScenePlacement> placed = PlaceSubScene(scene, anchor, *document, options, report);
		if (!placed)
		{
			Fail(scene, anchor, placed.error());
			return false;
		}
		std::vector<PreparedPhysicsShape> shapes = std::move(preparation.Shapes);
		// M65 (decision 3G): the island's references stay loaded while it is placed; what its preparation loaded is streamed.
		NoteStreamed(preparation, false);
		std::vector<AssetHandle> references = preparation.Assets;
		references.push_back(preparation.Scene);
		std::ranges::sort(references);
		m_IslandAssets[anchor.GetUUID()] = std::move(references);
		m_Prepared.erase(anchor.GetUUID());
		m_Placed[anchor.GetUUID()] = static_cast<uint32_t>(std::min<size_t>(placed->Entities.size(), std::numeric_limits<uint32_t>::max()));
		if (placed->ProxyWasActive.has_value())
			m_ProxyActive[anchor.GetUUID()] = *placed->ProxyWasActive;
		else
			m_ProxyActive.erase(anchor.GetUUID());
		event = SubSceneEvent{ .Anchor = anchor.GetUUID(), .Loaded = true, .Created = std::move(placed->Entities), .Shapes = std::move(shapes) };
		return true;
	}

	void SubSceneSystem::Step(Scene& scene, uint64_t worldTick, std::vector<SubSceneEvent>& events)
	{
		Poll();
		std::vector<entt::entity> handles;
		scene.CollectCanonical<SubSceneComponent>(handles);
		scene.AddEntitiesVisited(handles.size());
		std::vector<Entity> anchors;
		anchors.reserve(handles.size());
		for (const entt::entity handle : handles)
		{
			const Entity anchor(handle, &scene);
			if (anchor.IsActive())
				anchors.push_back(anchor);
		}

		// 1. Distance's requests.
		for (const Entity anchor : anchors)
		{
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			if (subScene.Mode != SubSceneMode::Distance)
				continue;
			const std::optional<double> distanceSquared = Utils::GetSourceDistanceSquared(scene, anchor);
			if (!distanceSquared.has_value())
				continue;
			const double load = subScene.LoadDistance;
			const double unload = subScene.UnloadDistance;
			// The lead's W50.1 review: a Failed anchor beyond UnloadDistance returns to Unloaded, so coming back retries it.
			if (subScene.State == SubSceneState::Failed && *distanceSquared > unload * unload)
			{
				Utils::SetSubSceneState(anchor, SubSceneState::Unloaded);
				continue;
			}
			const bool request = subScene.State == SubSceneState::Unloaded && *distanceSquared <= load * load;
			const bool release = (subScene.State == SubSceneState::Loaded || subScene.State == SubSceneState::Preparing) && *distanceSquared > unload * unload;
			if (request || release)
			{
				if (const Status requested = Request(scene, anchor.GetUUID(), request, worldTick); !requested)
					Fail(scene, anchor, requested.error());
			}
		}

		// 2. Each request's start (M65, decision 3D): its preparation starts, or fails now for a null, unknown or non-scene
		// Scene; a Scene changed while Preparing starts another.
		for (const Entity anchor : anchors)
		{
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			if (subScene.State != SubSceneState::Preparing)
				continue;
			const auto found = m_Prepared.find(anchor.GetUUID());
			if (found != m_Prepared.end() && found->second.Scene == subScene.Scene.GetHandle())
				continue;
			Abandon(anchor.GetUUID());
			if (const Status started = Start(anchor, subScene.Scene.GetHandle(), true); !started)
				Fail(scene, anchor, started.error());
		}

		// 3. The unloads, then 4. the activations whose tick has come, each after its preparation is complete; events in
		// canonical order of their anchors.
		std::vector<std::pair<size_t, SubSceneEvent>> ordered;
		for (size_t index = 0; index < anchors.size(); ++index)
		{
			const Entity anchor = anchors[index];
			// An anchor inside an island an earlier unload of this phase destroyed went with it.
			if (!anchor.IsValid() || anchor.GetComponent<SubSceneComponent>().State != SubSceneState::Unloading)
				continue;
			UnloadSubScene(scene, anchor, m_ProxyActive);
			m_Placed.erase(anchor.GetUUID());
			m_ProxyActive.erase(anchor.GetUUID());
			// M65 (decision 3G): the streamed assets the island referenced are queued for release.
			if (const auto island = m_IslandAssets.find(anchor.GetUUID()); island != m_IslandAssets.end())
			{
				QueueReleases(island->second);
				m_IslandAssets.erase(island);
			}
			ordered.emplace_back(index, SubSceneEvent{ .Anchor = anchor.GetUUID(), .Loaded = false, .Created = {}, .Shapes = {} });
		}
		for (size_t index = 0; index < anchors.size(); ++index)
		{
			const Entity anchor = anchors[index];
			if (!anchor.IsValid())
				continue;
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			if (subScene.State != SubSceneState::Preparing || subScene.ActivationTick > worldTick)
				continue;
			const auto found = m_Prepared.find(anchor.GetUUID());
			if (found == m_Prepared.end())
				continue;
			Wait(anchor.GetUUID(), found->second, true);
			SubSceneEvent event;
			if (Activate(scene, anchor, found->second, event))
				ordered.emplace_back(index, std::move(event));
		}
		std::stable_sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right)
		{
			return left.first < right.first;
		});
		for (auto& [index, event] : ordered)
			events.push_back(std::move(event));

		// What no longer waits: the preparations of anchors gone or no longer Preparing, the counts of anchors gone.
		std::vector<UUID> stale;
		for (const auto& [id, preparation] : m_Prepared)
		{
			const Entity anchor = scene.FindEntityByID(id);
			const SubSceneComponent* subScene = anchor.IsValid() ? anchor.TryGetComponent<SubSceneComponent>() : nullptr;
			if (subScene == nullptr || subScene->State != SubSceneState::Preparing)
				stale.push_back(id);
		}
		for (const UUID id : stale)
			Abandon(id);
		// The lead's W50.2 review (finding 3): an island stays placed while its anchor is Loaded or Unloading (a disabled anchor's
		// unload waits), so its count and its Proxy's saved state go only with the anchor or once it is Unloaded, Preparing or
		// Failed.
		for (auto entry = m_Placed.begin(); entry != m_Placed.end();)
		{
			const Entity anchor = scene.FindEntityByID(entry->first);
			const SubSceneComponent* subScene = anchor.IsValid() ? anchor.TryGetComponent<SubSceneComponent>() : nullptr;
			const bool placed = subScene != nullptr && (subScene->State == SubSceneState::Loaded || subScene->State == SubSceneState::Unloading);
			entry = placed ? std::next(entry) : m_Placed.erase(entry);
		}
		for (auto entry = m_ProxyActive.begin(); entry != m_ProxyActive.end();)
			entry = m_Placed.contains(entry->first) ? std::next(entry) : m_ProxyActive.erase(entry);
		// M65: an island whose anchor went (or that is no longer placed) queues its streamed assets as an unload does.
		for (auto entry = m_IslandAssets.begin(); entry != m_IslandAssets.end();)
		{
			if (m_Placed.contains(entry->first))
			{
				++entry;
				continue;
			}
			QueueReleases(entry->second);
			entry = m_IslandAssets.erase(entry);
		}
	}

	void SubSceneSystem::PlaceStartIslands(Scene& scene, std::vector<SubSceneEvent>& events)
	{
		std::vector<entt::entity> handles;
		scene.CollectCanonical<SubSceneComponent>(handles);
		scene.AddEntitiesVisited(handles.size());
		// State and ActivationTick are runtime state: every anchor of a document starts Unloaded at 0 (the lead's W50.1 review).
		for (const entt::entity handle : handles)
		{
			const Entity anchor(handle, &scene);
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			if (subScene.State == SubSceneState::Unloaded && subScene.ActivationTick == 0)
				continue;
			anchor.Patch<SubSceneComponent>([](SubSceneComponent& component)
			{
				component.State = SubSceneState::Unloaded;
				component.ActivationTick = 0;
			});
		}
		// Decided from the world as it loaded, before any island joins it.
		std::vector<Entity> starts;
		for (const entt::entity handle : handles)
		{
			const Entity anchor(handle, &scene);
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			if (!anchor.IsActive() || subScene.State != SubSceneState::Unloaded)
				continue;
			bool start = subScene.Mode == SubSceneMode::Manual && subScene.LoadOnStart;
			if (subScene.Mode == SubSceneMode::Distance)
			{
				const std::optional<double> distanceSquared = Utils::GetSourceDistanceSquared(scene, anchor);
				const double load = subScene.LoadDistance;
				start = distanceSquared.has_value() && *distanceSquared <= load * load;
			}
			if (start)
				starts.push_back(anchor);
		}
		// Every start island's preparation first, so their jobs run together; then each waited for and placed in turn.
		for (const Entity anchor : starts)
		{
			if (const Status started = Start(anchor, anchor.GetComponent<SubSceneComponent>().Scene.GetHandle(), false); !started)
				Fail(scene, anchor, started.error());
		}
		for (const Entity anchor : starts)
		{
			const auto found = m_Prepared.find(anchor.GetUUID());
			if (found == m_Prepared.end())
				continue;
			Wait(anchor.GetUUID(), found->second, false);
			anchor.Patch<SubSceneComponent>([](SubSceneComponent& subScene)
			{
				subScene.ActivationTick = 0;
			});
			SubSceneEvent event;
			if (Activate(scene, anchor, found->second, event))
				events.push_back(std::move(event));
		}
	}

	void SubSceneSystem::NoteStreamed(Preparation& preparation, bool release)
	{
		m_Streamed.insert(preparation.Streamed.begin(), preparation.Streamed.end());
		preparation.Streamed.clear();
		if (!release)
			return;
		QueueReleases(preparation.Assets);
		QueueReleases(std::span<const AssetHandle>(&preparation.Scene, 1));
	}

	void SubSceneSystem::QueueReleases(std::span<const AssetHandle> references)
	{
		for (const AssetHandle handle : references)
		{
			if (m_Streamed.contains(handle))
				m_Releases.insert(handle);
		}
	}

	std::vector<AssetHandle> SubSceneSystem::TakePrefetch(const Scene& scene)
	{
		std::vector<std::pair<CanonicalKey, UUID>> anchors;
		for (const auto& [anchor, preparation] : m_Prepared)
		{
			if (preparation.Prefetch.empty())
				continue;
			const ConstEntity entity = scene.FindEntityByID(anchor);
			if (entity.IsValid())
				anchors.emplace_back(scene.GetCanonicalKey(entity), anchor);
		}
		std::ranges::sort(anchors);
		std::vector<AssetHandle> handles;
		for (const auto& [key, anchor] : anchors)
		{
			std::vector<AssetHandle>& prefetch = m_Prepared.find(anchor)->second.Prefetch;
			handles.insert(handles.end(), prefetch.begin(), prefetch.end());
			prefetch.clear();
		}
		return handles;
	}

	const std::vector<AssetHandle>& SubSceneSystem::ReadWorldAssets(const TypeRegistry& registry)
	{
		if (!m_WorldAssets.has_value())
		{
			// Read once: the world's own references stay loaded for the system's life.
			std::vector<AssetHandle> world;
			if (m_Specification.WorldDocument != nullptr)
				world = CollectDocumentAssetReferences(*m_Specification.WorldDocument, registry, m_Specification.Schemas.get());
			std::ranges::sort(world);
			m_WorldAssets = std::move(world);
		}
		return *m_WorldAssets;
	}

	uint32_t SubSceneSystem::ReleaseAssets(const Scene& scene)
	{
		if (m_Releases.empty() || m_Specification.Assets == nullptr)
			return 0;
		return ApplyReleases(scene, false);
	}

	uint32_t SubSceneSystem::ReleaseAll(const Scene& scene, SubSceneSystem* heir)
	{
		// Every preparation ends as a cancellation does: its streamed assets join the ledger, and its running jobs are kept
		// among the cancelled ones. No island of the system is a user from now on.
		while (!m_Prepared.empty())
			Abandon(m_Prepared.begin()->first);
		m_IslandAssets.clear();
		uint32_t released = 0;
		if (heir != nullptr && heir != this)
		{
			// A transition's hand-off: the heir's next ReleaseAssets keeps what its islands use and releases the rest.
			heir->m_Streamed.insert(m_Streamed.begin(), m_Streamed.end());
			heir->m_Releases.insert(m_Streamed.begin(), m_Streamed.end());
		}
		else
		{
			// The preparations' jobs and the streamed assets' loads end first, so nothing is Loading when the release comes.
			for (Preparation& preparation : m_Abandoned)
				TakeJobs(preparation);
			m_Abandoned.clear();
			if (m_Specification.Assets != nullptr && !m_Streamed.empty())
			{
				const std::vector<AssetHandle> streamed(m_Streamed.begin(), m_Streamed.end());
				m_Specification.Assets->WaitFor(streamed);
				m_Releases = m_Streamed;
				released = ApplyReleases(scene, true);
				if (m_Specification.Owners != nullptr)
					m_Specification.Owners->m_EndReleases += released;
			}
		}
		// What is left (a release refused for now) stays loaded: no ledger holds it any more.
		m_Streamed.clear();
		m_Releases.clear();
		LeaveOwners();
		return released;
	}

	uint32_t SubSceneSystem::ApplyReleases(const Scene& scene, bool ended)
	{
		const TypeRegistry& registry = scene.GetTypeRegistry();
		// M67 (decision 3A): the live systems of the owner record, in the order they joined, this one aside.
		std::vector<SubSceneSystem*> others;
		if (m_Specification.Owners != nullptr)
		{
			for (SubSceneSystem* other : m_Specification.Owners->m_Systems)
			{
				if (other != this)
					others.push_back(other);
			}
		}
		// What the worlds draw stays loaded (the W65.3 review's finding 1): their references, and the render dependencies of
		// those loaded now (a mesh's slots' default materials and a material's textures, then the textures of the materials
		// found), as a preparation finds them. A lookup of a loaded asset only: an unloaded one is not drawn yet, and its first
		// draw loads its dependencies.
		const std::vector<AssetHandle>& own = ReadWorldAssets(registry);
		std::set<AssetHandle> world(own.begin(), own.end());
		for (SubSceneSystem* other : others)
		{
			const std::vector<AssetHandle>& theirs = other->ReadWorldAssets(registry);
			world.insert(theirs.begin(), theirs.end());
		}
		std::vector<AssetHandle> round(world.begin(), world.end());
		for (int depth = 0; depth < 2 && !round.empty(); ++depth)
		{
			std::vector<AssetHandle> dependencies;
			for (const AssetHandle handle : round)
			{
				if (m_Specification.Assets->GetState(handle) != AssetState::Loaded)
					continue;
				if (Result<AssetRef<Asset>> asset = m_Specification.Assets->Load(handle); asset.has_value() && *asset != nullptr)
					Utils::AppendRenderDependencies(*asset, dependencies);
			}
			round.clear();
			for (const AssetHandle handle : dependencies)
			{
				if (world.insert(handle).second)
					round.push_back(handle);
			}
		}
		// The islands that use an asset: this system's (none once its ledger ended), then each other live system's, the first in
		// the order they joined.
		const auto collectUsers = [](const SubSceneSystem& system, std::set<AssetHandle>& handles)
		{
			for (const auto& [anchor, references] : system.m_IslandAssets)
				handles.insert(references.begin(), references.end());
			for (const auto& [anchor, preparation] : system.m_Prepared)
			{
				handles.insert(preparation.Assets.begin(), preparation.Assets.end());
				handles.insert(preparation.Scene);
			}
		};
		std::set<AssetHandle> used;
		if (!ended)
			collectUsers(*this, used);
		std::map<AssetHandle, SubSceneSystem*> heirs;
		for (SubSceneSystem* other : others)
		{
			std::set<AssetHandle> theirs;
			collectUsers(*other, theirs);
			for (const AssetHandle handle : theirs)
				heirs.try_emplace(handle, other);
		}
		uint32_t released = 0;
		for (auto entry = m_Releases.begin(); entry != m_Releases.end();)
		{
			const AssetHandle handle = *entry;
			// An island that uses it releases it at its own unload; the world's are never released.
			if (used.contains(handle) || !m_Streamed.contains(handle))
			{
				entry = m_Releases.erase(entry);
				continue;
			}
			// M67 (rule 2): another live system's island uses it, so it passes to that system's ledger, which releases it at that
			// island's unload.
			if (const auto heir = heirs.find(handle); heir != heirs.end())
			{
				heir->second->m_Streamed.insert(handle);
				m_Streamed.erase(handle);
				entry = m_Releases.erase(entry);
				continue;
			}
			if (world.contains(handle))
			{
				m_Streamed.erase(handle);
				entry = m_Releases.erase(entry);
				continue;
			}
			const AssetState state = m_Specification.Assets->GetState(handle);
			if (state == AssetState::Loading)
			{
				++entry;
				continue;
			}
			const Status status = m_Specification.Assets->Release(handle);
			// A release refused for now (InvalidState: the editor's source importing or its last import failed, a dry run)
			// stays queued and streamed, retried at the next call (the W65.3 review's finding 2b).
			if (!status.has_value() && status.error().GetCode() == ErrorCode::InvalidState)
			{
				++entry;
				continue;
			}
			if (status.has_value() && state == AssetState::Loaded)
				++released;
			m_Streamed.erase(handle);
			entry = m_Releases.erase(entry);
		}
		return released;
	}

	uint32_t SubSceneSystem::CountLoaded(const Scene& scene) const
	{
		uint32_t count = 0;
		for (const auto [entity, subScene] : scene.GetRegistry().view<const SubSceneComponent>(entt::exclude<PendingDestroyTag>).each())
		{
			if (subScene.State == SubSceneState::Loaded)
				++count;
		}
		return count;
	}

	uint32_t SubSceneSystem::CountPlacedEntities(const Scene& scene) const
	{
		uint64_t count = 0;
		for (const auto& [anchor, placed] : m_Placed)
		{
			const ConstEntity entity = scene.FindEntityByID(anchor);
			const SubSceneComponent* subScene = entity.IsValid() ? entity.TryGetComponent<SubSceneComponent>() : nullptr;
			if (subScene != nullptr && subScene->State == SubSceneState::Loaded)
				count += placed;
		}
		return static_cast<uint32_t>(std::min<uint64_t>(count, std::numeric_limits<uint32_t>::max()));
	}

}
