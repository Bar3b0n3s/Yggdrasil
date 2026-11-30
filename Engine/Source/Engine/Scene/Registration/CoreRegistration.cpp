#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentRegistration.h"
#include "Engine/Scene/PrefabInstantiator.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The Core category (Docs/Decisions/0006-m3-decisions.md, decision 9): the override types of prefab instances, then the
// entity-level components (ID, Name, Tags, Relationship), Transform with its virtual world and render fields, and the
// engine-maintained prefab components.

namespace Engine {

	namespace Utils {

		// The entity keys a PrefabOverride of kind EntityKey can name (the field names of PrefabEntityKeys).
		constexpr std::string_view EntityKeyNames[] = { "Name", "Active", "Tags" };

		// Tags are non-empty and unique per entity (TagsComponent): Entity::AddTag asserts against an empty tag, so files
		// and automation must never produce one. Issues are located at <current>/Tags/<index>.
		static void ValidateTagList(const std::vector<std::string>& tags, ValidationContext& context)
		{
			context.PushKey("Tags");
			for (auto tag = tags.begin(); tag != tags.end(); ++tag)
			{
				const std::string index = std::to_string(tag - tags.begin());
				if (tag->empty())
					context.Error(index, "must not be empty");
				else if (std::find(tags.begin(), tag, *tag) != tag)
					context.Error(index, std::format("duplicates the tag '{}' (tags are unique per entity)", *tag));
			}
			context.PopKey();
		}

		// Turns random tags into a valid list: an empty tag becomes "Tag", and a repeated tag gets the smallest "_<n>"
		// suffix that makes it unique. Order is kept.
		static void MakeTagListValid(std::vector<std::string>& tags)
		{
			std::vector<std::string> valid;
			valid.reserve(tags.size());
			for (const std::string& tag : tags)
			{
				const std::string base = tag.empty() ? std::string("Tag") : tag;
				std::string candidate = base;
				for (uint32_t suffix = 1; std::find(valid.begin(), valid.end(), candidate) != valid.end(); ++suffix)
					candidate = std::format("{}_{}", base, suffix);
				valid.push_back(std::move(candidate));
			}
			tags = std::move(valid);
		}

		static void ValidateTags(const TagsComponent& tags, ValidationContext& context)
		{
			ValidateTagList(tags.Tags, context);
		}

		static void MakeTagsValid(TagsComponent& tags, Random& /*random*/)
		{
			MakeTagListValid(tags.Tags);
		}

		static void ValidateEntityKeys(const PrefabEntityKeys& keys, ValidationContext& context)
		{
			ValidateTagList(keys.Tags, context);
		}

		static void MakeEntityKeysValid(PrefabEntityKeys& keys, Random& /*random*/)
		{
			MakeTagListValid(keys.Tags);
		}

		static bool IsEntityKeyName(std::string_view name)
		{
			return std::find(std::begin(EntityKeyNames), std::end(EntityKeyNames), name) != std::end(EntityKeyNames);
		}

		// A random value of the entity key `key` that PrefabEntityKeys' schema accepts.
		static Json MakeRandomEntityKeyValue(std::string_view key, Random& random)
		{
			if (key == "Active")
				return Json(random.NextBool());
			if (key == "Name")
				return Json(std::format("Entity{:04x}", random.NextU32() & 0xffffu));

			std::vector<std::string> tags;
			const int64_t count = random.RangeInt(0, 3);
			for (int64_t index = 0; index < count; ++index)
				tags.push_back(std::format("Tag{}", index));
			return Json(tags);
		}

		// The type-level rules of PrefabOverride (§5.5, ADR 0006 decision 18): the combinations of Kind, Component, Field and
		// Value that contradict each other. Whether Path, Component and Field name something that exists is not a
		// type-level rule: the Value resolver reports an unknown (or empty) component or field, and PrefabInstantiator drops
		// an override whose prefab entity or target no longer exists, with a warning, at the next update (§5.5). A
		// default-constructed override (Kind Field, no names) is therefore a valid, unresolved one, as the registry suite's
		// default round trip requires (§5.4). An entity key is never a stale name, so EntityKey's Field must be one of three.
		static void ValidatePrefabOverride(const PrefabOverride& prefabOverride, ValidationContext& context)
		{
			switch (prefabOverride.Kind)
			{
				case PrefabOverrideKind::Field:
					break;
				case PrefabOverrideKind::AddComponent:
				case PrefabOverrideKind::RemoveComponent:
				{
					const bool removes = prefabOverride.Kind == PrefabOverrideKind::RemoveComponent;
					if (!prefabOverride.Field.empty())
						context.Error("Field", std::format("must be empty for {} override", removes ? "a RemoveComponent" : "an AddComponent"));
					if (removes && !prefabOverride.Value.IsNull())
						context.Error("Value", "must be null for a RemoveComponent override");
					break;
				}
				case PrefabOverrideKind::EntityKey:
				{
					if (!prefabOverride.Component.empty())
						context.Error("Component", "must be empty for an EntityKey override");
					if (!IsEntityKeyName(prefabOverride.Field))
						context.Error("Field", "must be Name, Active or Tags for an EntityKey override");
					break;
				}
				case PrefabOverrideKind::RemoveEntity:
				{
					if (!prefabOverride.Component.empty())
						context.Error("Component", "must be empty for a RemoveEntity override");
					if (!prefabOverride.Field.empty())
						context.Error("Field", "must be empty for a RemoveEntity override");
					if (!prefabOverride.Value.IsNull())
						context.Error("Value", "must be null for a RemoveEntity override");
					break;
				}
			}
		}

		// The Generate hook of PrefabOverride: makes randomized Field and Value agree with the kind. An entity key that had to
		// be chosen gets a Value drawn for it. Random component and field names stay: they do not resolve, so the free-form
		// Value drawn for them is kept with a diagnostic, as a stale override's would be.
		static void MakePrefabOverrideValid(PrefabOverride& prefabOverride, Random& random)
		{
			switch (prefabOverride.Kind)
			{
				case PrefabOverrideKind::Field:
					break;
				case PrefabOverrideKind::AddComponent:
				case PrefabOverrideKind::RemoveComponent:
				{
					prefabOverride.Field.clear();
					if (prefabOverride.Kind == PrefabOverrideKind::RemoveComponent)
						prefabOverride.Value = VariantValue();
					break;
				}
				case PrefabOverrideKind::EntityKey:
				{
					prefabOverride.Component.clear();
					if (!IsEntityKeyName(prefabOverride.Field))
					{
						const auto index = static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(std::size(EntityKeyNames)) - 1));
						prefabOverride.Field = std::string(EntityKeyNames[index]);
						prefabOverride.Value = VariantValue(MakeRandomEntityKeyValue(prefabOverride.Field, random));
					}
					break;
				}
				case PrefabOverrideKind::RemoveEntity:
				{
					prefabOverride.Component.clear();
					prefabOverride.Field.clear();
					prefabOverride.Value = VariantValue();
					break;
				}
			}
		}

		// A schema-only Variant type without a resolver: free-form JSON.
		static TypeInfo::Specification MakeFreeFormVariantType()
		{
			TypeInfo::Specification specification;
			specification.Kind = FieldType::Variant;
			specification.Name = std::string(FieldTypeToString(FieldType::Variant));
			return specification;
		}

		// The schema-only field describing a RemoveComponent override's Value.
		static FieldInfo::Specification MakeRemovedComponentValueField(const TypeInfo& type)
		{
			FieldInfo::Specification specification;
			specification.Name = "Value";
			specification.Description = "A RemoveComponent override has no value: null.";
			specification.Type = &type;
			return specification;
		}

		// The schema of a RemoveComponent override's Value: free-form JSON, which ValidatePrefabOverride restricts to null.
		// Immutable constants after their thread-safe first-use initialization; they outlive every resolution.
		static const FieldInfo& GetRemovedComponentValueSchema()
		{
			static const TypeInfo RemovedValueType(MakeFreeFormVariantType());
			static const FieldInfo RemovedValueField(MakeRemovedComponentValueField(RemovedValueType));
			return RemovedValueField;
		}

		// The schema-only field describing a RemoveEntity override's Value.
		static FieldInfo::Specification MakeRemovedEntityValueField(const TypeInfo& type)
		{
			FieldInfo::Specification specification;
			specification.Name = "Value";
			specification.Description = "A RemoveEntity override has no value: null.";
			specification.Type = &type;
			return specification;
		}

		// The schema of a RemoveEntity override's Value: free-form JSON, which ValidatePrefabOverride restricts to null.
		// Immutable constants after their thread-safe first-use initialization; they outlive every resolution.
		static const FieldInfo& GetRemovedEntityValueSchema()
		{
			static const TypeInfo RemovedValueType(MakeFreeFormVariantType());
			static const FieldInfo RemovedValueField(MakeRemovedEntityValueField(RemovedValueType));
			return RemovedValueField;
		}

		// The schema-only field describing the Value of a Field override whose target field resolves its values against the
		// object that holds them (a script slot's Fields, against the slot's Script handle).
		static FieldInfo::Specification MakeComponentResolvedValueField(const TypeInfo& type)
		{
			FieldInfo::Specification specification;
			specification.Name = "Value";
			specification.Description = "The overridden values of a field whose values resolve against their owner (a script slot's Fields): checked on "
										"the instance member's own slot when the override is applied.";
			specification.Type = &type;
			return specification;
		}

		// The schema of such a Field override's Value: free-form JSON. An override has no slot to resolve it against (its
		// owner is the PrefabOverride), so it is checked where it is applied: PrefabInstantiator applies it to the member's
		// own slot, whose read resolves each value and reports an unknown or mismatching one there, and the member's
		// flattened component in a scene file is read the same way (ADR 0026, amending ADR 0006 decision 6).
		// Immutable constants after their thread-safe first-use initialization; they outlive every resolution.
		static const FieldInfo& GetComponentResolvedValueSchema()
		{
			static const TypeInfo ResolvedValueType(MakeFreeFormVariantType());
			static const FieldInfo ResolvedValueField(MakeComponentResolvedValueField(ResolvedValueType));
			return ResolvedValueField;
		}

		// What an override resolver reads from its owner: the kind and the names that precede Value.
		struct PrefabOverrideTarget
		{
			PrefabOverrideKind Kind = PrefabOverrideKind::Field;
			std::string Component;
			std::string Field;
		};

		// Reads the target from the PrefabOverride object or, without one, from its JSON object (members are optional: an
		// absent one has its default, as StructInfo::FromJson reads it).
		static Result<PrefabOverrideTarget> ReadPrefabOverrideTarget(const ResolveContext& context, const TypeRegistry& registry)
		{
			if (context.Owner != nullptr)
			{
				const auto& prefabOverride = *static_cast<const PrefabOverride*>(context.Owner);
				return PrefabOverrideTarget{ prefabOverride.Kind, prefabOverride.Component, prefabOverride.Field };
			}
			if (context.OwnerJson == nullptr)
				return MakeError(ErrorCode::InvalidArgument, "a prefab override value resolves only with its override object or JSON");

			PrefabOverrideTarget target;
			if (const std::optional<JsonReader> kind = context.OwnerJson->FindMember("Kind"))
			{
				ENGINE_TRY_ASSIGN(const std::string kindName, kind->ReadString());
				const EnumInfo* kinds = registry.FindEnum<PrefabOverrideKind>();
				ENGINE_CORE_ASSERT(kinds != nullptr, "PrefabOverrideKind is registered before PrefabOverride");
				const EnumEntry* entry = kinds != nullptr ? kinds->FindByName(kindName) : nullptr;
				if (entry == nullptr)
				{
					const std::vector<std::string> suggestions = kinds != nullptr ? kinds->SuggestNames(kindName) : std::vector<std::string>();
					Error error = kind->MakeLocatedError(ErrorCode::Validation, std::format("unknown override kind '{}'", kindName));
					return std::unexpected(std::move(error).WithHint(MakeDidYouMeanHint(suggestions)));
				}
				target.Kind = static_cast<PrefabOverrideKind>(entry->Value);
			}
			if (const std::optional<JsonReader> component = context.OwnerJson->FindMember("Component"))
			{
				ENGINE_TRY_ASSIGN(target.Component, component->ReadString());
			}
			if (const std::optional<JsonReader> field = context.OwnerJson->FindMember("Field"))
			{
				ENGINE_TRY_ASSIGN(target.Field, field->ReadString());
			}
			return target;
		}

		// A component that overrides can target: registered, serialized under "Components" (not an entity-level component,
		// whose changes are EntityKey overrides) and not engine-maintained. Hidden components (Prefab, PrefabLink) are never
		// overridden, as PrefabInstantiator applies overrides; resolving them would also let an override's Value hold a
		// whole prefab instance whose overrides hold another, nesting the resolution as deep as a file chooses.
		static Result<const ComponentInfo*> FindOverridableComponent(const TypeRegistry& registry, const std::string& name)
		{
			const ComponentInfo* component = registry.FindComponent(name);
			if (component == nullptr)
			{
				const std::string message = std::format("unknown component '{}'", name);
				return std::unexpected(Error(ErrorCode::NotFound, message).WithHint(MakeDidYouMeanHint(registry.SuggestComponentNames(name))));
			}
			if (component->HasFlag(ComponentFlags::EntityLevel) || !component->HasFlag(ComponentFlags::Serializable))
				return MakeError(ErrorCode::NotFound, "component '{}' is not written under \"Components\", so it has no overrides", name);
			if (component->HasFlag(ComponentFlags::Hidden))
				return MakeError(ErrorCode::NotFound, "component '{}' is maintained by the engine, so it has no overrides", name);
			return component;
		}

		// The member of one script slot that a Field override of the Script component names, "Scripts/<slot>/<member>"
		// (Docs/Decisions/0031-m20-contract.md decision 19): the ScriptSlot field; null for every other component and field.
		static const FieldInfo* FindScriptSlotMember(const TypeRegistry& registry, const ComponentInfo& component, std::string_view field)
		{
			if (&component != registry.FindComponent<ScriptComponent>())
				return nullptr;
			const std::optional<ScriptSlotField> slot = PrefabInstantiator::ParseScriptSlotField(field);
			const StructInfo* slotType = slot.has_value() ? registry.FindStruct<ScriptSlot>() : nullptr;
			return slotType != nullptr ? slotType->FindField(slot->Member) : nullptr;
		}

		// The VariantSchemaResolver of PrefabOverride.Value (§5.4): the overridden field's schema for Field (free-form JSON
		// for a field whose own values resolve against their owner, GetComponentResolvedValueSchema; a script slot's member
		// for "Scripts/<slot>/<member>", its Fields free-form as Script.Fields was, and the list's schema for "Scripts"), the
		// component's whole schema for AddComponent, null for RemoveComponent (of a component that exists) and RemoveEntity,
		// the PrefabEntityKeys field for EntityKey.
		static Result<const FieldInfo*> ResolvePrefabOverrideValue(const ResolveContext& context)
		{
			if (context.OwnerType == nullptr || context.OwnerType->GetType().GetKey() != TypeKeyOf<PrefabOverride>())
			{
				const std::string owner = context.OwnerType != nullptr ? context.OwnerType->GetName() : std::string("none");
				return MakeError(ErrorCode::InvalidArgument, "a prefab override value resolves only on a PrefabOverride (owner type '{}')", owner);
			}

			const TypeRegistry& registry = context.Registry != nullptr ? *context.Registry : context.OwnerType->GetRegistry();
			ENGINE_TRY_ASSIGN(const PrefabOverrideTarget target, ReadPrefabOverrideTarget(context, registry));
			switch (target.Kind)
			{
				case PrefabOverrideKind::Field:
				{
					ENGINE_TRY_ASSIGN(const ComponentInfo* component, FindOverridableComponent(registry, target.Component));
					if (const FieldInfo* slotMember = FindScriptSlotMember(registry, *component, target.Field); slotMember != nullptr)
						return slotMember->GetResolver() != nullptr ? &GetComponentResolvedValueSchema() : slotMember;
					const FieldInfo* field = component->FindField(target.Field);
					if (field != nullptr && field->IsStored() && field->GetMeta().Serialized)
						return field->GetResolver() != nullptr ? &GetComponentResolvedValueSchema() : field;

					const std::string message = std::format("component '{}' has no serialized field '{}'", target.Component, target.Field);
					return std::unexpected(Error(ErrorCode::NotFound, message).WithHint(MakeDidYouMeanHint(component->SuggestFieldNames(target.Field))));
				}
				case PrefabOverrideKind::AddComponent:
				{
					ENGINE_TRY_ASSIGN(const ComponentInfo* component, FindOverridableComponent(registry, target.Component));
					return &component->GetSelfField();
				}
				case PrefabOverrideKind::RemoveComponent:
				{
					ENGINE_TRY(FindOverridableComponent(registry, target.Component));
					return &GetRemovedComponentValueSchema();
				}
				case PrefabOverrideKind::EntityKey:
				{
					const StructInfo* keys = registry.FindStruct<PrefabEntityKeys>();
					ENGINE_CORE_ASSERT(keys != nullptr, "PrefabEntityKeys is registered before PrefabOverride");
					const FieldInfo* field = keys != nullptr ? keys->FindField(target.Field) : nullptr;
					if (field == nullptr)
						return MakeError(ErrorCode::NotFound, "'{}' is not an entity key (Name, Active or Tags)", target.Field);
					return field;
				}
				case PrefabOverrideKind::RemoveEntity:
					return &GetRemovedEntityValueSchema();
			}

			ENGINE_CORE_ASSERT(false, "Unknown PrefabOverrideKind {}", std::to_underlying(target.Kind));
			return MakeError(ErrorCode::InvalidArgument, "unknown prefab override kind {}", std::to_underlying(target.Kind));
		}

		// Transform's virtual fields (§5.2). With an owning entity they go through TransformSystem, which walks the parent
		// chain and patches the local transform (change tracker, revision); without one the object is a root, so its
		// world pose is its local pose.
		static TransformComponent& GetTransform(const FieldContext& context)
		{
			return *static_cast<TransformComponent*>(context.Object);
		}

		// A unit quaternion from a written rotation. Errors: Validation for a zero-length (or non-finite) quaternion,
		// which no rotation represents.
		static Result<glm::quat> NormalizeRotation(const glm::quat& rotation)
		{
			const float lengthSquared = glm::dot(rotation, rotation);
			if (!(lengthSquared > 0.0f) || !std::isfinite(lengthSquared))
				return MakeError(ErrorCode::Validation, "a rotation must be a non-zero, finite quaternion");
			return glm::normalize(rotation);
		}

		static Value GetEulerAngles(const FieldContext& context)
		{
			return Value::FromVec3(TransformSystem::EulerDegreesFromQuaternion(GetTransform(context).Rotation));
		}

		static Status SetEulerAngles(const FieldContext& context, const Value& value)
		{
			const glm::quat rotation = TransformSystem::QuaternionFromEulerDegrees(value.AsVec3());
			if (context.Owner == nullptr)
			{
				GetTransform(context).Rotation = rotation;
				return {};
			}
			const Entity owner = *context.Owner;
			owner.Patch<TransformComponent>([rotation](TransformComponent& transform)
			{
				transform.Rotation = rotation;
			});
			return {};
		}

		static Value GetWorldPosition(const FieldContext& context)
		{
			if (context.Owner == nullptr)
				return Value::FromVec3(GetTransform(context).Translation);
			return Value::FromVec3(TransformSystem::GetWorldPosition(*context.Owner));
		}

		// Fails when TransformSystem::SetWorldPosition could not store `position` for `owner`: the translation relative to the
		// parent (the position through the inverse of the parent's world matrix, computed as SetWorldPosition computes it) is
		// not finite, because the position lies beyond what the parent chain can express in float or the parent's world
		// matrix cannot be inverted. External input never reaches SetWorldPosition's assert, nor stores a non-finite value.
		static Status CheckWorldPositionRepresentable(Entity owner, const glm::vec3& position)
		{
			const Entity parent = owner.GetParent();
			if (!parent.IsValid())
				return {};
			const glm::vec3 local(glm::affineInverse(TransformSystem::ComputeWorldMatrix(parent)) * glm::vec4(position, 1.0f));
			if (!glm::any(glm::isnan(local)) && !glm::any(glm::isinf(local)))
				return {};
			return MakeError(ErrorCode::Validation,
				"the world position ({}, {}, {}) is not representable: its translation relative to the parent is not finite", position.x,
				position.y, position.z);
		}

		static Status SetWorldPosition(const FieldContext& context, const Value& value)
		{
			const glm::vec3 position = value.AsVec3();
			if (context.Owner == nullptr)
			{
				GetTransform(context).Translation = position;
				return {};
			}
			ENGINE_TRY(CheckWorldPositionRepresentable(*context.Owner, position));
			TransformSystem::SetWorldPosition(*context.Owner, position);
			return {};
		}

		static Value GetWorldRotation(const FieldContext& context)
		{
			if (context.Owner == nullptr)
				return Value::FromQuat(glm::normalize(GetTransform(context).Rotation));
			return Value::FromQuat(TransformSystem::GetWorldRotation(*context.Owner));
		}

		static Status SetWorldRotation(const FieldContext& context, const Value& value)
		{
			ENGINE_TRY_ASSIGN(const glm::quat rotation, NormalizeRotation(value.AsQuat()));
			if (context.Owner == nullptr)
				GetTransform(context).Rotation = rotation;
			else
				TransformSystem::SetWorldRotation(*context.Owner, rotation);
			return {};
		}

		static Value GetWorldScale(const FieldContext& context)
		{
			if (context.Owner == nullptr)
				return Value::FromVec3(GetTransform(context).Scale);
			return Value::FromVec3(TransformSystem::GetWorldScale(*context.Owner));
		}

		static Value GetRenderPosition(const FieldContext& context)
		{
			if (context.Owner == nullptr)
				return Value::FromVec3(GetTransform(context).Translation);
			return Value::FromVec3(TransformSystem::GetRenderPosition(*context.Owner));
		}

		static Value GetRenderRotation(const FieldContext& context)
		{
			if (context.Owner == nullptr)
				return Value::FromQuat(glm::normalize(GetTransform(context).Rotation));
			return Value::FromQuat(TransformSystem::GetRenderRotation(*context.Owner));
		}

		// The Prefab component from version 1 to 2 (Docs/Decisions/0031-m20-contract.md decision 10): each override's
		// "PrefabEntityID": X becomes "Path": [X] at the same position, its other members unchanged. Errors: Validation
		// (located within the component) for "Overrides" that is not an array or an override that is not an object.
		static Status MigratePrefabInstanceV1(Json& component)
		{
			const JsonReader reader(component);
			ENGINE_TRY(reader.ExpectType(JsonType::Object));
			const std::optional<JsonReader> overrides = reader.FindMember("Overrides");
			if (!overrides)
				return {};
			ENGINE_TRY_ASSIGN(const size_t count, overrides->GetArraySize());
			Json migrated = Json::array();
			for (size_t index = 0; index < count; ++index)
			{
				ENGINE_TRY_ASSIGN(const JsonReader entry, overrides->GetElement(index));
				ENGINE_TRY(entry.ExpectType(JsonType::Object));
				Json upgraded = Json::object();
				for (auto member = entry.GetValue().begin(); member != entry.GetValue().end(); ++member)
				{
					if (member.key() == "PrefabEntityID")
						upgraded["Path"] = Json::array({ *member });
					else
						upgraded[member.key()] = *member;
				}
				migrated.push_back(std::move(upgraded));
			}
			component["Overrides"] = std::move(migrated);
			return {};
		}

		// M50 (decision 3A): a Distance anchor unloads farther away than it loads, so its island never loads and unloads at once.
		static void ValidateSubScene(const SubSceneComponent& subScene, ValidationContext& context)
		{
			if (subScene.UnloadDistance < subScene.LoadDistance)
				context.Error("UnloadDistance", std::format("must be at least LoadDistance ({}), not {}", subScene.LoadDistance, subScene.UnloadDistance));
		}

		static void MakeSubSceneValid(SubSceneComponent& subScene, Random& /*random*/)
		{
			if (subScene.UnloadDistance < subScene.LoadDistance)
				std::swap(subScene.LoadDistance, subScene.UnloadDistance);
		}

	}

	void RegisterCoreComponents(TypeRegistry& registry)
	{
		registry.Enum<PrefabOverrideKind>("PrefabOverrideKind", "What a prefab override changes on one prefab entity of an instance.")
			.Entry(PrefabOverrideKind::Field, "Field", "One field of one component; Value is the field's value.")
			.Entry(PrefabOverrideKind::AddComponent, "AddComponent", "A component added to the prefab entity; Value is the whole component.")
			.Entry(PrefabOverrideKind::RemoveComponent, "RemoveComponent", "A component of the prefab entity removed from it; Value is null.")
			.Entry(PrefabOverrideKind::EntityKey, "EntityKey", "An entity key (Name, Active or Tags); Value is the key's value.")
			.Entry(PrefabOverrideKind::RemoveEntity, "RemoveEntity", "A prefab entity removed from the instance with its prefab descendants; Value is null.");

		registry.Struct<PrefabEntityKeys>("PrefabEntityKeys", "The entity keys an EntityKey prefab override can change, with their file spelling.")
			.Field("Name", &PrefabEntityKeys::Name, "The entity's display name (the entity key \"Name\").")
			.Field("Active", &PrefabEntityKeys::Active, "Whether the entity itself is active (the entity key \"Active\").")
			.Field("Tags", &PrefabEntityKeys::Tags, "The entity's gameplay tags, non-empty and unique (the entity key \"Tags\").")
			.Validate(&Utils::ValidateEntityKeys)
			.Generate(&Utils::MakeEntityKeysValid);

		registry.Struct<PrefabOverride>("PrefabOverride", "One recorded difference between an outermost prefab instance and its prefab.")
			.Field("Path", &PrefabOverride::Path,
				"The entity the override applies to: its id in the outermost prefab, or the ids of the nested instance roots on the way and then its id in its own prefab.")
			.Field("Kind", &PrefabOverride::Kind,
				"What the override changes: a field, an added or removed component, an entity key, or the entity removed from the instance.")
			.Field("Component", &PrefabOverride::Component,
				"The registry name of the component for Field, AddComponent and RemoveComponent; empty for EntityKey and RemoveEntity.")
			.Field("Field", &PrefabOverride::Field, "The field name for Field; Name, Active or Tags for EntityKey; empty otherwise.")
			.VariantField("Value", &PrefabOverride::Value,
				"The overriding value, checked against the schema of its target: the field, the whole component, or the entity key.",
				&Utils::ResolvePrefabOverrideValue)
			.Validate(&Utils::ValidatePrefabOverride)
			.Generate(&Utils::MakePrefabOverrideValid);

		RegisterComponent<IDComponent>(registry, "ID", "The entity's persistent identity, written as the entity key \"ID\".")
			.Category("Core")
			.Version(1)
			.Flags(ComponentFlags::Required | ComponentFlags::Hidden | ComponentFlags::EntityLevel)
			.RemoveFlags(ComponentFlags::Removable)
			.Field("ID", &IDComponent::ID, "The entity's UUID; set at creation and never changed.", { .ReadOnly = true });

		RegisterComponent<NameComponent>(registry, "Name", "The entity's display name, written as the entity key \"Name\".")
			.Category("Core")
			.Version(1)
			.Flags(ComponentFlags::Required | ComponentFlags::EntityLevel)
			.RemoveFlags(ComponentFlags::Removable)
			.Field("Name", &NameComponent::Name, "The display name used by entity paths; names need not be unique.");

		RegisterComponent<TagsComponent>(registry, "Tags", "The entity's gameplay tags, written as the entity key \"Tags\".")
			.Category("Core")
			.Version(1)
			.Flags(ComponentFlags::EntityLevel)
			.RemoveFlags(ComponentFlags::Removable)
			.Field("Tags", &TagsComponent::Tags, "Free-form tags such as \"Player\"; non-empty, unique, in insertion order.")
			.Validate(&Utils::ValidateTags)
			.Generate(&Utils::MakeTagsValid);

		RegisterComponent<RelationshipComponent>(registry, "Relationship",
			"The entity's place in the hierarchy; its parent is written as the entity key \"Parent\".")
			.Category("Core")
			.Version(1)
			.Flags(ComponentFlags::Required | ComponentFlags::Hidden | ComponentFlags::EntityLevel)
			.RemoveFlags(ComponentFlags::Removable)
			.Field("Parent", &RelationshipComponent::Parent, "The parent entity; null for a root entity.", { .ReadOnly = true })
			.Field("Children", &RelationshipComponent::Children,
				"The children in sibling order; rebuilt from the children's parents on load, so never written.",
				{ .ReadOnly = true, .Serialized = false });

		RegisterComponent<TransformComponent>(registry, "Transform", "Positions, rotates and scales the entity relative to its parent.")
			.Category("Core")
			.Version(1)
			.Flags(ComponentFlags::Required)
			.RemoveFlags(ComponentFlags::Removable)
			.Field("Translation", &TransformComponent::Translation, "Position relative to the parent, in metres.", { .Unit = "m" })
			.Field("Rotation", &TransformComponent::Rotation, "Rotation relative to the parent: a unit quaternion written [x, y, z, w].")
			.Field("Scale", &TransformComponent::Scale, "Scale along the local axes; each component's magnitude is at least 0.0001.",
				{ .MinMagnitude = MinTransformScaleMagnitude })
			.VirtualField<glm::vec3>("EulerAngles", "Rotation relative to the parent as Euler angles in degrees, applied Z, then X, then Y.",
				&Utils::GetEulerAngles, &Utils::SetEulerAngles, { .Unit = "deg" })
			.VirtualField<glm::vec3>("WorldPosition", "Position in world space, in metres; writing it moves the entity through its parent.",
				&Utils::GetWorldPosition, &Utils::SetWorldPosition, { .Unit = "m" })
			.VirtualField<glm::quat>("WorldRotation", "Rotation in world space; writing it rotates the entity through its parent.",
				&Utils::GetWorldRotation, &Utils::SetWorldRotation)
			.VirtualField<glm::vec3>("WorldScale", "Approximate scale in world space (read-only: a sheared parent chain has no exact one).",
				&Utils::GetWorldScale, nullptr)
			.VirtualField<glm::vec3>("RenderPosition", "The rendered world position, interpolated between fixed steps, in metres (read-only).",
				&Utils::GetRenderPosition, nullptr, { .Unit = "m" })
			.VirtualField<glm::quat>("RenderRotation", "The rendered world rotation, interpolated between fixed steps (read-only).",
				&Utils::GetRenderRotation, nullptr);

		RegisterComponent<PrefabInstanceComponent>(registry, "Prefab",
			"Marks the root of a prefab instance; an outermost one records the overrides of its instance and of the instances nested in it.")
			.Category("Core")
			.Version(2)
			.Flags(ComponentFlags::Hidden)
			.RemoveFlags(ComponentFlags::EditorVisible | ComponentFlags::Removable)
			.Migration(1, &Utils::MigratePrefabInstanceV1)
			.Field("Prefab", &PrefabInstanceComponent::Prefab, "The prefab asset the instance was created from.")
			.Field("Overrides", &PrefabInstanceComponent::Overrides,
				"The differences of an outermost instance from its prefab, sorted by path, component, kind and field; empty on a nested instance root.");

		RegisterComponent<PrefabLinkComponent>(registry, "PrefabLink",
			"Links an entity of a prefab instance, its root included, to its entity in the prefab of its innermost instance.")
			.Category("Core")
			.Version(1)
			.Flags(ComponentFlags::Hidden)
			.RemoveFlags(ComponentFlags::EditorVisible | ComponentFlags::Removable)
			.Field("PrefabEntityID", &PrefabLinkComponent::PrefabEntityID, "The entity's ID in the prefab of its innermost instance.")
			.Field("InstanceRoot", &PrefabLinkComponent::InstanceRoot,
				"The root of the entity's innermost instance (an instance root names itself), which has the Prefab component.")
			.Field("OuterPrefabEntityID", &PrefabLinkComponent::OuterPrefabEntityID,
				"On a nested instance root: its id in the prefab of the instance that encloses it; null on every other entity.");

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): after PrefabLink, the last of Core.
		registry.Enum<StaticScope>("StaticScope", "The part of the hierarchy a Static component covers.")
			.Entry(StaticScope::Subtree, "Subtree", "The entity and its descendants are static.")
			.Entry(StaticScope::EntityOnly, "EntityOnly", "The entity alone is static; its descendants follow the Static components above it.")
			.Entry(StaticScope::NotStatic, "NotStatic", "The entity and its descendants are not static, even below a static ancestor.");

		RegisterComponent<StaticComponent>(registry, "Static",
			"Marks scenery that rarely moves, so the renderer keeps its meshes in the static set instead of extracting them every frame; "
			"moving a static entity is correct but rebuilds its cell and renders it without interpolation.")
			.Category("Core")
			.Version(1)
			.Field("Scope", &StaticComponent::Scope,
				"What the component covers: the entity and its descendants, the entity alone, or nothing below it (an opt-out inside a static subtree).");

		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3A; ADR 0060's phase 9 ledger): after Static.
		registry.Enum<SubSceneMode>("SubSceneMode", "What loads a SubScene anchor's island.")
			.Entry(SubSceneMode::Manual, "Manual", "SubScene:Load and SubScene:Unload, or LoadOnStart at the session's start.")
			.Entry(SubSceneMode::Distance, "Distance",
				"The Source entity coming within LoadDistance of Center loads it, and going beyond UnloadDistance unloads it.");
		registry.Enum<SubSceneState>("SubSceneState", "Where a SubScene anchor's island is; written by the engine only.")
			.Entry(SubSceneState::Unloaded, "Unloaded", "No island is under the anchor.")
			.Entry(SubSceneState::Preparing, "Preparing", "A load was requested: the island is placed at ActivationTick.")
			.Entry(SubSceneState::Loaded, "Loaded", "The island is placed under the anchor.")
			.Entry(SubSceneState::Unloading, "Unloading", "An unload was requested: the island is destroyed at the next SubScenes phase.")
			.Entry(SubSceneState::Failed, "Failed", "The last load failed (a null or unreadable scene, the entity cap); a new load retries.");

		RegisterComponent<SubSceneComponent>(registry, "SubScene",
			"An anchor whose island, another scene, a play session places under it at a tick the simulation fixes, by script, by distance or at "
			"the start, and destroys again at an unload; the island's entities get ids derived from the anchor's.")
			.Category("Core")
			.Version(1)
			.Field("Scene", &SubSceneComponent::Scene,
				"The island: a scene authored in world space, placed under this anchor (keep the anchor's transform the identity).")
			.Field("Mode", &SubSceneComponent::Mode, "What loads the island: scripts (Manual) or the Source entity's distance (Distance).")
			.Field("LoadOnStart", &SubSceneComponent::LoadOnStart, "A Manual anchor's island is placed at the session's start, with the world.")
			.Field("Source", &SubSceneComponent::Source, "Distance's moving entity (the boat, the player), whose world position is measured.")
			.Field("Center", &SubSceneComponent::Center, "The point Distance measures to, in the anchor's space.", { .Unit = "m" })
			.Field("LoadDistance", &SubSceneComponent::LoadDistance, "Distance loads the island when Source comes within this distance of Center.",
				{ .Min = 0.0, .Unit = "m" })
			.Field("UnloadDistance", &SubSceneComponent::UnloadDistance,
				"Distance unloads the island when Source goes beyond this distance of Center; at least LoadDistance.", { .Min = 0.0, .Unit = "m" })
			.Field("ActivationDelayTicks", &SubSceneComponent::ActivationDelayTicks,
				"World ticks from a load request to the island's placement: the window its preparation has.",
				{ .Min = static_cast<double>(MinSubSceneActivationDelayTicks), .Max = static_cast<double>(MaxSubSceneActivationDelayTicks), .Unit = "ticks" })
			.Field("Proxy", &SubSceneComponent::Proxy, "The island's far silhouette, which the engine disables while the island is loaded; null for none.")
			.Field("State", &SubSceneComponent::State, "Where the island is; written by the engine only.", { .ReadOnly = true })
			.Field("ActivationTick", &SubSceneComponent::ActivationTick,
				"The world tick the pending or last load placed, or places, the island at; written by the engine only.", { .Unit = "ticks", .ReadOnly = true })
			.Validate(&Utils::ValidateSubScene)
			.Generate(&Utils::MakeSubSceneValid);
	}

}
