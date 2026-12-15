#include "EnginePCH.h"
#include "Engine/Scene/EntityFingerprint.h"

#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Json/JsonWriter.h"
#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Components/UnknownComponentsComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Physics2DSystem.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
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

		static void AppendFingerprintU32(std::vector<std::byte>& bytes, uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}

		static void AppendFingerprintU64(std::vector<std::byte>& bytes, uint64_t value)
		{
			for (uint32_t shift = 0; shift < 64; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}

		static void AppendFingerprintText(std::vector<std::byte>& bytes, std::string_view text)
		{
			AppendFingerprintU32(bytes, static_cast<uint32_t>(text.size()));
			const std::span<const std::byte> data = std::as_bytes(std::span<const char>(text.data(), text.size()));
			bytes.insert(bytes.end(), data.begin(), data.end());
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
			for (uint32_t i = 0; i < 4; ++i)
				bytes[offset + i] = static_cast<std::byte>((value >> (i * 8)) & 0xffu);
		}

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
		static Status AppendEntityStream(const EntityFingerprintSources& sources, ConstEntity entity, const EntityFingerprintFilter& filter,
			std::vector<std::byte>& bytes)
		{
			if (filter.Members)
			{
				AppendFingerprintText(bytes, entity.GetName());
				AppendFingerprintU64(bytes, entity.GetComponent<RelationshipComponent>().Parent.GetValue());
				bytes.push_back(static_cast<std::byte>(entity.IsActiveSelf() ? 1 : 0));
				const std::span<const std::string> tags = entity.GetTags();
				AppendFingerprintU32(bytes, static_cast<uint32_t>(tags.size()));
				for (const std::string& tag : tags)
					AppendFingerprintText(bytes, tag);
			}

			const size_t countOffset = bytes.size();
			AppendFingerprintU32(bytes, 0);
			uint32_t count = 0;
			for (const ComponentInfo* info : filter.Components)
			{
				const void* object = info->GetHostOps()->GetConst(entity);
				if (object == nullptr)
					continue;
				AppendFingerprintText(bytes, info->GetName());
				Status appended = info->AppendHashBytes(object, bytes);
				if (!appended)
				{
					return std::unexpected(PrefixFingerprintPointer(std::move(appended).error(),
						JsonReader::AppendPointer(JsonReader::AppendPointer("", "Components"), info->GetName())));
				}
				++count;
			}
			if (const UnknownComponentsComponent* preserved = entity.TryGetComponent<UnknownComponentsComponent>())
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
				const UUID id = entity.GetUUID();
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
		ENGINE_CORE_ASSERT(sources.RuntimeScene != nullptr, "ComputeEntityFingerprints needs a scene");
		if (entities.size() > MaxFingerprintEntities)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument,
				std::format("{} entities requested; at most {} are fingerprinted in one call", entities.size(), MaxFingerprintEntities)));
		}
		const Scene& scene = *sources.RuntimeScene;
		std::vector<uint64_t> fingerprints;
		fingerprints.reserve(entities.size());
		std::vector<std::byte> bytes;
		std::vector<std::pair<ConstEntity, uint32_t>> stack;
		std::vector<std::pair<ConstEntity, uint32_t>> members;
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
			bytes.clear();
			if (!filter.Subtree)
			{
				if (Status appended = Utils::AppendEntityStream(sources, entity, filter, bytes); !appended)
					return std::unexpected(Utils::MakeFingerprintEntityError(std::move(appended).error(), scene, entity, index));
				fingerprints.push_back(XXH64(std::span<const std::byte>(bytes)));
				continue;
			}

			// The members in canonical order: the entity, then its descendants depth-first by sibling order.
			members.clear();
			stack.clear();
			stack.emplace_back(entity, 0U);
			while (!stack.empty())
			{
				const auto [member, depth] = stack.back();
				stack.pop_back();
				members.emplace_back(member, depth);
				const std::span<const UUID> children = member.GetChildren();
				for (auto child = children.rbegin(); child != children.rend(); ++child)
				{
					if (const ConstEntity found = pending ? scene.FindReadableEntityByID(*child) : scene.FindEntityByID(*child); found.IsReadable())
						stack.emplace_back(found, depth + 1);
				}
			}
			Utils::AppendFingerprintU32(bytes, static_cast<uint32_t>(members.size()));
			for (const auto& [member, depth] : members)
			{
				Utils::AppendFingerprintU32(bytes, depth);
				if (Status appended = Utils::AppendEntityStream(sources, member, filter, bytes); !appended)
					return std::unexpected(Utils::MakeFingerprintEntityError(std::move(appended).error(), scene, member, index));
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
