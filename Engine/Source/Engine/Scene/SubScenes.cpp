#include "EnginePCH.h"
#include "Engine/Scene/SubScenes.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/PrefabLinkComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/EntityDocument.h"
#include "Engine/Scene/Private/EntityRefRemapper.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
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

	SubSceneSystem::SubSceneSystem(const SubSceneSystemSpecification& specification)
		: m_Specification(specification)
	{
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
					m_Prepared.erase(anchor);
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
				m_Prepared.erase(anchor);
				Utils::SetSubSceneState(entity, SubSceneState::Unloaded);
				return {};
			case SubSceneState::Unloaded:
			case SubSceneState::Unloading:
			case SubSceneState::Failed:    return {};
		}
		return {};
	}

	Result<Ref<const SubSceneDocument>> SubSceneSystem::Prepare(const Scene& scene, AssetHandle handle) const
	{
		ENGINE_PROFILE_SCOPE("SubScenes::Prepare");
		if (!handle.IsValid())
			return MakeError(ErrorCode::InvalidArgument, "the SubScene names no scene");
		const std::string path = m_Specification.Assets != nullptr ? m_Specification.Assets->GetReferencePath(handle) : std::string();
		LoadReport report;
		if (m_Specification.Documents != nullptr)
		{
			if (const auto open = m_Specification.Documents->find(handle); open != m_Specification.Documents->end() && open->second != nullptr)
				return ReadSubSceneDocument(scene.GetTypeRegistry(), *open->second, m_Specification.Schemas, path, report);
		}
		if (m_Specification.Assets == nullptr)
			return MakeError(ErrorCode::InvalidState, "loading a sub-scene requires an asset manager");
		ENGINE_TRY_ASSIGN(const AssetRef<Asset> loaded, m_Specification.Assets->Load(handle));
		const AssetRef<SceneData> data = AssetCast<SceneData>(loaded);
		if (data == nullptr || data->Document == nullptr)
			return MakeError(ErrorCode::Validation, "the SubScene's asset {} is not a Scene", handle);
		return ReadSubSceneDocument(scene.GetTypeRegistry(), *data->Document, m_Specification.Schemas, path, report);
	}

	void SubSceneSystem::Fail(const Scene& scene, Entity anchor, const Error& error)
	{
		m_Prepared.erase(anchor.GetUUID());
		Utils::SetSubSceneState(anchor, SubSceneState::Failed);
		ENGINE_CORE_ERROR("The SubScene anchor '{}' failed to load its island: {}", scene.GetEntityPath(anchor), error);
	}

	bool SubSceneSystem::Activate(Scene& scene, Entity anchor, const SubSceneDocument& document, SubSceneEvent& event)
	{
		LoadReport report;
		const SubScenePlacementOptions options{ .Schemas = m_Specification.Schemas, .SourcePath = document.SourcePath, .MaxEntities = m_Specification.MaxEntities };
		Result<SubScenePlacement> placed = PlaceSubScene(scene, anchor, document, options, report);
		if (!placed)
		{
			Fail(scene, anchor, placed.error());
			return false;
		}
		m_Prepared.erase(anchor.GetUUID());
		m_Placed[anchor.GetUUID()] = static_cast<uint32_t>(std::min<size_t>(placed->Entities.size(), std::numeric_limits<uint32_t>::max()));
		if (placed->ProxyWasActive.has_value())
			m_ProxyActive[anchor.GetUUID()] = *placed->ProxyWasActive;
		else
			m_ProxyActive.erase(anchor.GetUUID());
		event = SubSceneEvent{ .Anchor = anchor.GetUUID(), .Loaded = true, .Created = std::move(placed->Entities) };
		return true;
	}

	void SubSceneSystem::Step(Scene& scene, uint64_t worldTick, std::vector<SubSceneEvent>& events)
	{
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

		// 2. Each request's first preparation.
		for (const Entity anchor : anchors)
		{
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			if (subScene.State != SubSceneState::Preparing)
				continue;
			const auto found = m_Prepared.find(anchor.GetUUID());
			if (found != m_Prepared.end() && found->second.Scene == subScene.Scene.GetHandle())
				continue;
			const AssetHandle handle = subScene.Scene.GetHandle();
			Result<Ref<const SubSceneDocument>> prepared = Prepare(scene, handle);
			if (!prepared)
			{
				Fail(scene, anchor, prepared.error());
				continue;
			}
			m_Prepared[anchor.GetUUID()] = Prepared{ .Scene = handle, .Document = std::move(*prepared) };
		}

		// 3. The unloads, then 4. the activations whose tick has come; events in canonical order of their anchors.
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
			ordered.emplace_back(index, SubSceneEvent{ .Anchor = anchor.GetUUID(), .Loaded = false, .Created = {} });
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
			const Ref<const SubSceneDocument> document = found->second.Document;
			SubSceneEvent event;
			if (Activate(scene, anchor, *document, event))
				ordered.emplace_back(index, std::move(event));
		}
		std::stable_sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right)
		{
			return left.first < right.first;
		});
		for (auto& [index, event] : ordered)
			events.push_back(std::move(event));

		// What no longer waits: the preparations of anchors gone or no longer Preparing, the counts of anchors gone.
		for (auto entry = m_Prepared.begin(); entry != m_Prepared.end();)
		{
			const Entity anchor = scene.FindEntityByID(entry->first);
			const SubSceneComponent* subScene = anchor.IsValid() ? anchor.TryGetComponent<SubSceneComponent>() : nullptr;
			entry = subScene == nullptr || subScene->State != SubSceneState::Preparing ? m_Prepared.erase(entry) : std::next(entry);
		}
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
		for (const Entity anchor : starts)
		{
			Result<Ref<const SubSceneDocument>> prepared = Prepare(scene, anchor.GetComponent<SubSceneComponent>().Scene.GetHandle());
			if (!prepared)
			{
				Fail(scene, anchor, prepared.error());
				continue;
			}
			anchor.Patch<SubSceneComponent>([](SubSceneComponent& subScene)
			{
				subScene.ActivationTick = 0;
			});
			SubSceneEvent event;
			if (Activate(scene, anchor, **prepared, event))
				events.push_back(std::move(event));
		}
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
