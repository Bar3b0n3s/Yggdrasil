#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/FieldInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/PrefabInstanceComponent.h"
#include "Engine/Scene/Components/PrefabLinkComponent.h"

#include <nlohmann/json.hpp>

#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The entity-reference remapper that prefab instantiation and sub-scene placement share inside the Scene module (M50,
// Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3B: moved from PrefabInstantiator.cpp without a change of
// behaviour, so an island's references follow the prefab rule).

namespace Engine {

	namespace Utils {

		// A mapping between IDs of two spaces (prefab-local, instance, document; a sub-scene's and its placed island's), in
		// either direction. Lookup only, never iterated to produce output (§5.1).
		using EntityIdMap = std::unordered_map<UUID, UUID>;

		// Rewrites the entity references inside canonical entity and component JSON through an EntityIdMap: "ID", "Parent", every
		// EntityRef value of a registered component (nested structs, arrays and maps included) and every Variant value whose
		// resolved schema contains EntityRefs (Entity-kind script fields through IFieldSchemaSource, §5.5). A reference the
		// map does not contain (an entity outside the instance, a value that cannot be resolved) is kept as it is. The
		// engine-maintained Prefab and PrefabLink components are never remapped: their IDs are prefab-local or paths, and
		// whoever builds an instance or a document writes them.
		//
		// Mapping instance IDs back to prefab-local IDs is ambiguous for a reference the map does not contain whose UUID is a
		// prefab-local ID: kept as it is, it would name a prefab entity, and the next update would point it at the instance's
		// own member. Such references are appended to `ambiguous` when the caller passes the prefab's IDs as `reserved`.
		class EntityRefRemapper
		{
		public:
			EntityRefRemapper(const TypeRegistry& registry, const IFieldSchemaSource* schemas, const EntityIdMap& map)
				: m_Registry(registry),
				  m_Schemas(schemas),
				  m_Map(map),
				  m_Link(registry.FindComponent<PrefabLinkComponent>()),
				  m_Instance(registry.FindComponent<PrefabInstanceComponent>())
			{
			}

			// Also reports every reference the map does not contain but `reserved` does to `ambiguous`, which the caller owns
			// and reads after each remap (both outlive the remapper).
			EntityRefRemapper(const TypeRegistry& registry, const IFieldSchemaSource* schemas, const EntityIdMap& map,
				const std::unordered_set<UUID>& reserved, std::vector<UUID>& ambiguous)
				: EntityRefRemapper(registry, schemas, map)
			{
				m_Reserved = &reserved;
				m_Ambiguous = &ambiguous;
			}

			// "ID", "Parent" and every registered component of the entity object `entity`.
			void RemapEntity(Json& entity) const
			{
				if (const auto id = entity.find("ID"); id != entity.end())
					RemapUUID(*id);
				if (const auto parent = entity.find("Parent"); parent != entity.end())
					RemapUUID(*parent);
				RemapComponents(entity);
			}

			// Every registered component of the entity object `entity` but Prefab and PrefabLink.
			void RemapComponents(Json& entity) const
			{
				const auto components = entity.find("Components");
				if (components == entity.end() || !components->is_object())
					return;
				for (auto component = components->begin(); component != components->end(); ++component)
				{
					const ComponentInfo* info = m_Registry.FindComponent(component.key());
					if (info != nullptr && info != m_Link && info != m_Instance)
						RemapStruct(*component, *info);
				}
			}

			// Every serialized stored field of the object `object` of `type`.
			void RemapStruct(Json& object, const StructInfo& type) const
			{
				if (!object.is_object())
					return;
				for (const Scope<FieldInfo>& field : type.GetFields())
				{
					if (!field->IsStored() || !field->GetMeta().Serialized)
						continue;
					if (const auto member = object.find(field->GetName()); member != object.end())
						RemapValue(*member, field->GetType(), *field, &type, &object, {});
				}
			}

			// The value `value` of `field`, a field of `ownerType` whose JSON object is `ownerJson` (Variant resolution reads
			// the members declared before the field from it).
			void RemapField(Json& value, const FieldInfo& field, const StructInfo& ownerType, const Json& ownerJson) const
			{
				RemapValue(value, field.GetType(), field, &ownerType, &ownerJson, {});
			}
		private:
			void RemapUUID(Json& value) const
			{
				if (!value.is_string())
					return;
				const Result<UUID> id = JsonReader(value).ReadUUID();
				if (!id)
					return;
				if (const auto mapped = m_Map.find(*id); mapped != m_Map.end())
					value = mapped->second.ToString();
				else if (m_Reserved != nullptr && m_Reserved->contains(*id))
					m_Ambiguous->push_back(*id);
			}

			void RemapValue(Json& value, const TypeInfo& type, const FieldInfo& field, const StructInfo* ownerType, const Json* ownerJson,
				std::string_view key) const
			{
				switch (type.GetKind())
				{
					case FieldType::EntityRef:
						RemapUUID(value);
						return;
					case FieldType::Struct:
					{
						if (type.GetStruct() != nullptr)
							RemapStruct(value, *type.GetStruct());
						return;
					}
					case FieldType::Array:
					{
						if (!value.is_array() || type.GetElement() == nullptr)
							return;
						for (Json& element : value)
							RemapValue(element, *type.GetElement(), field, ownerType, ownerJson, {});
						return;
					}
					case FieldType::Map:
					{
						if (!value.is_object() || type.GetElement() == nullptr)
							return;
						for (auto element = value.begin(); element != value.end(); ++element)
							RemapValue(*element, *type.GetElement(), field, ownerType, ownerJson, element.key());
						return;
					}
					case FieldType::Variant:
					{
						if (field.GetResolver() == nullptr || ownerJson == nullptr)
							return; // free-form JSON has no references to follow
						const JsonReader owner(*ownerJson);
						ResolveContext context;
						context.Registry = &m_Registry;
						context.OwnerType = ownerType;
						context.OwnerJson = &owner;
						context.Key = key;
						context.Schemas = m_Schemas;
						const Result<const FieldInfo*> resolved = field.ResolveVariant(context);
						if (!resolved || *resolved == &field)
							return; // unresolvable: kept verbatim, as every reader keeps it
						const FieldInfo& schema = **resolved;
						// A struct schema descends with the nested object as the owner (ResolveContext); RemapValue's Struct case
						// does exactly that.
						RemapValue(value, schema.GetType(), schema, ownerType, ownerJson, {});
						return;
					}
					case FieldType::Bool:
					case FieldType::Int32:
					case FieldType::UInt32:
					case FieldType::Float:
					case FieldType::Vec2:
					case FieldType::Vec3:
					case FieldType::Vec4:
					case FieldType::Quat:
					case FieldType::Color3:
					case FieldType::Color4:
					case FieldType::Bool3:
					case FieldType::String:
					case FieldType::AssetRef:
					case FieldType::Enum:
						return; // no entity references
				}
				ENGINE_CORE_ASSERT(false, "Unknown FieldType {}", std::to_underlying(type.GetKind()));
			}
		private:
			const TypeRegistry& m_Registry;
			const IFieldSchemaSource* m_Schemas = nullptr;
			const EntityIdMap& m_Map;
			const ComponentInfo* m_Link = nullptr;                // PrefabLink, never remapped
			const ComponentInfo* m_Instance = nullptr;            // Prefab, never remapped
			const std::unordered_set<UUID>* m_Reserved = nullptr; // lookup only
			std::vector<UUID>* m_Ambiguous = nullptr;             // the caller's output
		};

	}

}
