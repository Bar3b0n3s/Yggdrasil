#include "EnginePCH.h"
#include "Engine/Scene/EntityFingerprint.h"

#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Json/JsonWriter.h"
#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/DisabledTag.h"
#include "Engine/Scene/Components/NameComponent.h"
#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Components/TagsComponent.h"
#include "Engine/Scene/Components/UnknownComponentsComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Physics2DSystem.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"

#include <entt/entity/registry.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		// The components an entity's "Components" holds (SceneSerializer's rule): Serializable, not entity-level, hosted.
		static bool IsFingerprintedComponent(const ComponentInfo& info)
		{
			return info.HasFlag(ComponentFlags::Serializable) && !info.HasFlag(ComponentFlags::EntityLevel) && info.GetHostOps() != nullptr;
		}

		// The stream's appenders: each value appended whole, its bytes as the platform stores them, which is the stream's
		// little-endian order on every supported platform (§16).
		static_assert(std::endian::native == std::endian::little, "the fingerprint stream appends values' bytes as stored: little endian");

		static void AppendFingerprintRaw(std::vector<std::byte>& bytes, const void* data, size_t size)
		{
			const std::byte* first = static_cast<const std::byte*>(data);
			bytes.insert(bytes.end(), first, first + size);
		}

		static void AppendFingerprintU32(std::vector<std::byte>& bytes, uint32_t value)
		{
			AppendFingerprintRaw(bytes, &value, sizeof(value));
		}

		static void AppendFingerprintText(std::vector<std::byte>& bytes, std::string_view text)
		{
			AppendFingerprintU32(bytes, static_cast<uint32_t>(text.size()));
			AppendFingerprintRaw(bytes, text.data(), text.size());
		}

		// A location at `pointer`, naming `entity` when it is valid.
		static ErrorLocation MakeFingerprintLocation(std::string pointer, UUID entity = UUID())
		{
			ErrorLocation location;
			location.JsonPointer = std::move(pointer);
			location.Entity = entity;
			return location;
		}

		// `error` with `prefix` put in front of its JSON pointer (an unset pointer counts as "").
		static Error PrefixFingerprintPointer(Error error, std::string_view prefix)
		{
			std::string pointer = std::string(prefix) + error.GetLocation().JsonPointer.value_or(std::string());
			return std::move(error).WithLocation(MakeFingerprintLocation(std::move(pointer)));
		}

		static void PatchFingerprintU32(std::vector<std::byte>& bytes, size_t offset, uint32_t value)
		{
			std::memcpy(bytes.data() + offset, &value, sizeof(value));
		}

		// The room a call's byte buffer is given at once: a town citizen's ten-entity subtree streams about 1.4 KB.
		constexpr size_t InitialFingerprintBytes = 4096;

		// The entity-level components' pools, each looked up once per call (the W71.2 review): every entity holds a name, a
		// relationship and tags (Scene::CreateEntity), so those pools exist whenever an entity does; the DisabledTag and
		// UnknownComponentsComponent pools may be absent.
		struct FingerprintPools
		{
			const entt::registry::storage_for_type<NameComponent>* Names = nullptr;
			const entt::registry::storage_for_type<RelationshipComponent>* Relationships = nullptr;
			const entt::registry::storage_for_type<TagsComponent>* Tags = nullptr;
			const entt::registry::storage_for_type<DisabledTag>* Disabled = nullptr;
			const entt::registry::storage_for_type<UnknownComponentsComponent>* Unknown = nullptr;
		};

		static FingerprintPools GetFingerprintPools(const entt::registry& registry)
		{
			return FingerprintPools{ .Names = registry.storage<NameComponent>(),
				.Relationships = registry.storage<RelationshipComponent>(),
				.Tags = registry.storage<TagsComponent>(),
				.Disabled = registry.storage<DisabledTag>(),
				.Unknown = registry.storage<UnknownComponentsComponent>() };
		}

		// A kept registered component and its pool in the call's scene, found once a call (the W71.2 review's finding 5):
		// the components no entity holds are dropped, so an entity's stream tests only the pools that exist.
		struct FingerprintComponentPool
		{
			const ComponentInfo* Info = nullptr;
			const entt::sparse_set* Pool = nullptr;
		};

		// One entity of a stream: its handle and its id (the caller's, so no lookup reads it again).
		struct FingerprintMember
		{
			ConstEntity Entity{};
			UUID ID{};
			uint32_t Depth = 0;
		};

		// One list of names (Include or Exclude) resolved: the registered components it names (by registry index) and the
		// native ones, sorted.
		static Status ResolveFingerprintNames(const TypeRegistry& registry, std::span<const std::string> nativeNames, std::span<const std::string> names,
			std::string_view member, std::vector<bool>& registered, std::vector<std::string>& preserved)
		{
			const std::string listPointer = JsonReader::AppendPointer("", member);
			if (names.size() > MaxFingerprintComponentNames)
			{
				return std::unexpected(Error(ErrorCode::InvalidArgument,
					std::format("{} names {} components; at most {} are allowed", member, names.size(), MaxFingerprintComponentNames))
						.WithLocation(MakeFingerprintLocation(listPointer)));
			}
			registered.assign(registry.GetComponents().size(), false);
			for (size_t i = 0; i < names.size(); ++i)
			{
				const std::string& name = names[i];
				if (const ComponentInfo* info = registry.FindComponent(name); info != nullptr && IsFingerprintedComponent(*info))
				{
					registered[info->GetIndex()] = true;
					continue;
				}
				if (std::ranges::find(nativeNames, name) != nativeNames.end())
				{
					preserved.push_back(name);
					continue;
				}
				std::vector<std::string> candidates;
				for (const ComponentInfo* info : registry.GetComponents())
				{
					if (IsFingerprintedComponent(*info))
						candidates.push_back(info->GetName());
				}
				candidates.insert(candidates.end(), nativeNames.begin(), nativeNames.end());
				std::vector<std::string> suggestions = FuzzySuggest(name, std::span<const std::string>(candidates));
				std::string hint = MakeDidYouMeanHint(suggestions);
				const std::string pointer = JsonReader::AppendPointer(listPointer, i);
				return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("unknown component '{}' in {}", name, member))
						.WithHint(hint)
						.WithLocation(MakeFingerprintLocation(pointer))
						.WithIssue(ErrorIssue{ .JsonPointer = pointer,
							.Message = std::format("unknown component '{}'", name),
							.Hint = std::move(hint),
							.Suggestions = std::move(suggestions) }));
			}
			std::ranges::sort(preserved);
			const auto [first, last] = std::ranges::unique(preserved);
			preserved.erase(first, last);
			return {};
		}

		// The members of `filter` that apply to the preserved component `name`.
		static bool KeepsPreserved(const EntityFingerprintFilter& filter, const std::string& name)
		{
			if (!filter.IncludeAbsent)
				return std::ranges::binary_search(filter.IncludedPreserved, name);
			return !std::ranges::binary_search(filter.ExcludedPreserved, name);
		}

		// Appends the stream of one entity (EntityFingerprint.h, layout 1).
		static Status AppendEntityStream(const EntityFingerprintSources& sources, const FingerprintPools& pools,
			std::span<const FingerprintComponentPool> components, ConstEntity entity, UUID id, const EntityFingerprintFilter& filter,
			std::vector<std::byte>& bytes)
		{
			const entt::entity handle = entity.GetHandle();
			if (filter.Members)
			{
				AppendFingerprintText(bytes, pools.Names->get(handle).Name);
				// The parent's id, the active byte and the tag count, in one append.
				const uint64_t parent = pools.Relationships->get(handle).Parent.GetValue();
				const std::vector<std::string>& tags = pools.Tags->get(handle).Tags;
				const uint32_t tagCount = static_cast<uint32_t>(tags.size());
				std::array<std::byte, sizeof(parent) + 1 + sizeof(tagCount)> tail{};
				std::memcpy(tail.data(), &parent, sizeof(parent));
				tail[sizeof(parent)] = static_cast<std::byte>(pools.Disabled == nullptr || !pools.Disabled->contains(handle) ? 1 : 0);
				std::memcpy(tail.data() + sizeof(parent) + 1, &tagCount, sizeof(tagCount));
				AppendFingerprintRaw(bytes, tail.data(), tail.size());
				for (const std::string& tag : tags)
					AppendFingerprintText(bytes, tag);
			}

			const size_t countOffset = bytes.size();
			AppendFingerprintU32(bytes, 0);
			uint32_t count = 0;
			for (const auto& [info, pool] : components)
			{
				if (!pool->contains(handle))
					continue;
				const void* object = pool->value(handle);
				const std::span<const std::byte> name = info->GetHashName();
				AppendFingerprintRaw(bytes, name.data(), name.size());
				Status appended = info->AppendHashBytes(object, bytes);
				if (!appended)
				{
					return std::unexpected(PrefixFingerprintPointer(std::move(appended).error(),
						JsonReader::AppendPointer(JsonReader::AppendPointer("", "Components"), info->GetName())));
				}
				++count;
			}
			if (const UnknownComponentsComponent* preserved = pools.Unknown != nullptr && pools.Unknown->contains(handle) ? &pools.Unknown->get(handle) : nullptr)
			{
				for (const UnknownComponentData& data : preserved->Components)
				{
					if (!KeepsPreserved(filter, data.Name))
						continue;
					Result<std::string> text = JsonWriter::Write(data.Data.Get(), JsonStyle::Minified);
					if (!text)
					{
						return std::unexpected(PrefixFingerprintPointer(std::move(text).error(),
							JsonReader::AppendPointer(JsonReader::AppendPointer("", "Components"), data.Name)));
					}
					AppendFingerprintText(bytes, data.Name);
					AppendFingerprintText(bytes, *text);
					++count;
				}
			}
			PatchFingerprintU32(bytes, countOffset, count);

			if (filter.Body != FingerprintBody::None)
			{
				const size_t sizeOffset = bytes.size();
				AppendFingerprintU32(bytes, 0);
				if (sources.Physics != nullptr)
					sources.Physics->AppendEntityState(id, filter.Body, bytes);
				if (sources.Physics2D != nullptr)
					sources.Physics2D->AppendEntityState(id, filter.Body, bytes);
				PatchFingerprintU32(bytes, sizeOffset, static_cast<uint32_t>(bytes.size() - sizeOffset - 4));
			}
			return {};
		}

		// `error` (a component's, located below the entity) as the call's: the entity, component and field named, located at
		// "/<index>" followed by the error's pointer.
		static Error MakeFingerprintEntityError(Error error, const Scene& scene, ConstEntity entity, size_t index)
		{
			const std::string below = error.GetLocation().JsonPointer.value_or(std::string());
			const std::string pointer = JsonReader::AppendPointer("", index) + below;
			const std::string message = std::format("cannot fingerprint entity '{}' ({}): {} {}", entity.IsValid() ? scene.GetEntityPath(entity) : entity.GetName(), entity.GetUUID().ToString(),
				below, error.GetMessageText());
			return Error(error.GetCode(), message).WithLocation(MakeFingerprintLocation(pointer, entity.GetUUID()));
		}

	}

	Result<EntityFingerprintFilter> ResolveEntityFingerprintFilter(const TypeRegistry& registry, std::span<const std::string> nativeComponentNames,
		const EntityFingerprintOptions& options)
	{
		EntityFingerprintFilter filter;
		filter.Subtree = options.Subtree;
		filter.Members = options.Members;
		filter.Body = options.Body;
		filter.IncludeAbsent = !options.Include.has_value();

		std::vector<bool> included;
		if (options.Include.has_value())
			ENGINE_TRY(Utils::ResolveFingerprintNames(registry, nativeComponentNames, *options.Include, "Include", included, filter.IncludedPreserved));
		std::vector<bool> excluded;
		ENGINE_TRY(Utils::ResolveFingerprintNames(registry, nativeComponentNames, options.Exclude, "Exclude", excluded, filter.ExcludedPreserved));

		filter.Components.reserve(registry.GetComponents().size());
		for (const ComponentInfo* info : registry.GetComponents())
		{
			if (!Utils::IsFingerprintedComponent(*info))
				continue;
			if (options.Include.has_value() && !included[info->GetIndex()])
				continue;
			if (excluded[info->GetIndex()])
				continue;
			filter.Components.push_back(info);
		}
		if (options.Include.has_value())
		{
			std::erase_if(filter.IncludedPreserved, [&filter](const std::string& name)
			{
				return std::ranges::binary_search(filter.ExcludedPreserved, name);
			});
		}
		return filter;
	}

	Result<std::vector<uint64_t>> ComputeEntityFingerprints(const EntityFingerprintSources& sources, std::span<const UUID> entities,
		const EntityFingerprintFilter& filter)
	{
		if (entities.size() > MaxFingerprintEntities)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument,
				std::format("{} entities requested; at most {} are fingerprinted in one call", entities.size(), MaxFingerprintEntities)));
		}
		return ComputeEntityFingerprintTable(sources, entities, filter);
	}

	Result<std::vector<uint64_t>> ComputeEntityFingerprintTable(const EntityFingerprintSources& sources, std::span<const UUID> entities,
		const EntityFingerprintFilter& filter)
	{
		ENGINE_CORE_ASSERT(sources.RuntimeScene != nullptr, "ComputeEntityFingerprints needs a scene");
		const Scene& scene = *sources.RuntimeScene;
		const Utils::FingerprintPools pools = Utils::GetFingerprintPools(scene.GetRegistry());
		std::vector<Utils::FingerprintComponentPool> components;
		components.reserve(filter.Components.size());
		for (const ComponentInfo* info : filter.Components)
		{
			if (const entt::sparse_set* pool = info->GetHostOps()->Storage(scene); pool != nullptr && !pool->empty())
				components.push_back(Utils::FingerprintComponentPool{ .Info = info, .Pool = pool });
		}
		std::vector<uint64_t> fingerprints;
		fingerprints.reserve(entities.size());
		std::vector<std::byte> bytes;
		bytes.reserve(Utils::InitialFingerprintBytes);
		std::vector<Utils::FingerprintMember> stack;
		std::vector<Utils::FingerprintMember> members;
		for (size_t index = 0; index < entities.size(); ++index)
		{
			// An entity pending destruction is read until the flush, as every read of one is (M20; Scene.h), its pending
			// subtree with it.
			const ConstEntity entity = scene.FindReadableEntityByID(entities[index]);
			const bool pending = entity.IsReadable() && !entity.IsValid();
			if (!entity.IsReadable())
			{
				return std::unexpected(Error(ErrorCode::NotFound, std::format("entity {} does not exist", entities[index].ToString()))
						.WithLocation(Utils::MakeFingerprintLocation(JsonReader::AppendPointer("", index))));
			}
			// Every entity holds these (GetFingerprintPools), so a readable one means they exist.
			ENGINE_CORE_ASSERT(pools.Names != nullptr && pools.Relationships != nullptr && pools.Tags != nullptr, "An entity without its name, relationship or tags");
			bytes.clear();
			if (!filter.Subtree)
			{
				if (Status appended = Utils::AppendEntityStream(sources, pools, components, entity, entities[index], filter, bytes); !appended)
					return std::unexpected(Utils::MakeFingerprintEntityError(std::move(appended).error(), scene, entity, index));
				fingerprints.push_back(XXH64(std::span<const std::byte>(bytes)));
				continue;
			}

			// The members in canonical order: the entity, then its descendants depth-first by sibling order.
			members.clear();
			stack.clear();
			stack.push_back(Utils::FingerprintMember{ .Entity = entity, .ID = entities[index], .Depth = 0 });
			while (!stack.empty())
			{
				const Utils::FingerprintMember member = stack.back();
				stack.pop_back();
				members.push_back(member);
				const std::vector<UUID>& children = pools.Relationships->get(member.Entity.GetHandle()).Children;
				for (auto child = children.rbegin(); child != children.rend(); ++child)
				{
					if (const ConstEntity found = pending ? scene.FindReadableEntityByID(*child) : scene.FindEntityByID(*child); found.IsReadable())
						stack.push_back(Utils::FingerprintMember{ .Entity = found, .ID = *child, .Depth = member.Depth + 1 });
				}
			}
			Utils::AppendFingerprintU32(bytes, static_cast<uint32_t>(members.size()));
			for (const Utils::FingerprintMember& member : members)
			{
				Utils::AppendFingerprintU32(bytes, member.Depth);
				if (Status appended = Utils::AppendEntityStream(sources, pools, components, member.Entity, member.ID, filter, bytes); !appended)
					return std::unexpected(Utils::MakeFingerprintEntityError(std::move(appended).error(), scene, member.Entity, index));
			}
			fingerprints.push_back(XXH64(std::span<const std::byte>(bytes)));
		}
		return fingerprints;
	}

	std::string FormatEntityFingerprint(uint64_t fingerprint)
	{
		return std::format("{:016x}", fingerprint);
	}

}
