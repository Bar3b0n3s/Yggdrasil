#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Core/Utf8.h"
#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/EntityBounds.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scripting/Private/ScriptEngineAccess.h"
#include "Engine/Scripting/Private/ScriptSlots.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptLimits.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <lua.h>
#include <lualib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		static void EntityChecked(ScriptCall& call, Status status)
		{
			if (!status)
				Lua::RaiseError(call, status.error());
		}
		// The receiver of a mutating member: a live entity (ValidateEntity refuses one pending destruction).
		static Entity EntitySelf(ScriptCall& call)
		{
			if (!call.Engine)
				Lua::RaiseError(call, "requires an active script engine");
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, 1);
			EntityChecked(call, ScriptProxy::ValidateEntity(call.Engine->GetHost(), identity));
			return call.Engine->GetHost().GetScene().FindEntityByID(identity.ID);
		}
		// The receiver of a member registered as not mutating: live, or pending destruction until the flush (M20, W-P02).
		static Entity EntityReadSelf(ScriptCall& call)
		{
			if (!call.Engine)
				Lua::RaiseError(call, "requires an active script engine");
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, 1);
			EntityChecked(call, ScriptProxy::ValidateEntityForRead(call.Engine->GetHost(), identity));
			return call.Engine->GetHost().GetScene().FindReadableEntityByID(identity.ID);
		}
		// M71 (decision 3C): Entity:GetFingerprint(options?): the entity's fingerprint, or its subtree's with Subtree.
		static int EntityGetFingerprint(ScriptCall& call)
		{
			// A read: an entity pending destruction is read until the flush, as every Entity read is (M20).
			const Entity entity = EntityReadSelf(call);
			const EntityFingerprintOptions options = Detail::CheckFingerprintOptions(call, 2);
			const UUID entities[] = { entity.GetUUID() };
			return Detail::PushFingerprints(call, call.Engine->GetHost().ComputeEntityFingerprints(entities, options), true);
		}

		// The longest unknown FingerprintOptions key an error quotes (bytes); a longer one is named by its length.
		constexpr size_t MaxShownFingerprintOptionKeyBytes = 32;

		// A FingerprintOptions boolean member (absent: `fallback`).
		static bool CheckFingerprintBoolean(ScriptCall& call, int index, const char* key, bool fallback)
		{
			lua_rawgetfield(call.State, index, key);
			bool value = fallback;
			if (!lua_isnil(call.State, -1))
			{
				if (!lua_isboolean(call.State, -1))
					Lua::RaiseError(call, std::format("options.{} expected boolean, got {}", key, luaL_typename(call.State, -1)));
				value = lua_toboolean(call.State, -1) != 0;
			}
			lua_pop(call.State, 1);
			return value;
		}

		// A FingerprintOptions name list (absent: nullopt): an array of at most MaxFingerprintComponentNames strings.
		static std::optional<std::vector<std::string>> CheckFingerprintNames(ScriptCall& call, int index, const char* key)
		{
			lua_rawgetfield(call.State, index, key);
			if (lua_isnil(call.State, -1))
			{
				lua_pop(call.State, 1);
				return std::nullopt;
			}
			if (!lua_istable(call.State, -1))
				Lua::RaiseError(call, std::format("options.{} expected {{string}}, got {}", key, luaL_typename(call.State, -1)));
			const int list = lua_gettop(call.State);
			const size_t count = static_cast<size_t>(lua_objlen(call.State, list));
			if (count > MaxFingerprintComponentNames)
				Lua::RaiseError(call, std::format("options.{} names {} components; at most {} are allowed", key, count, MaxFingerprintComponentNames));
			size_t members = 0;
			lua_pushnil(call.State);
			while (lua_next(call.State, list) != 0)
			{
				++members;
				lua_pop(call.State, 1);
			}
			if (members != count)
				Lua::RaiseError(call, std::format("options.{} must be an array of component names", key));
			std::vector<std::string> names;
			names.reserve(count);
			for (size_t i = 1; i <= count; ++i)
			{
				lua_rawgeti(call.State, list, static_cast<int>(i));
				if (lua_type(call.State, -1) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("options.{}[{}] expected string, got {}", key, i, luaL_typename(call.State, -1)));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -1, &length);
				names.emplace_back(text, length);
				lua_pop(call.State, 1);
			}
			lua_pop(call.State, 1);
			return names;
		}

		static void PushEntity(ScriptCall& call, Entity entity)
		{
			Lua::Push(call, ScriptEntityIdentity{ entity.IsReadable() ? entity.GetUUID() : UUID{}, call.Engine->GetHost().GetSceneGeneration() });
		}
		static void EntityMutation(ScriptCall& call)
		{
			EntityChecked(call, call.PrepareHostMutation());
		}
		static std::string Tag(ScriptCall& call)
		{
			auto name = Lua::CheckBoundedString(call, 2, MaxScriptTagBytes);
			if (name.empty() || !IsValidUtf8(name) || name.find('\0') != std::string::npos)
				Lua::RaiseError(call, "tag must be nonempty UTF-8 without NUL");
			return name;
		}
		static int EntityID(ScriptCall& call)
		{
			Lua::PushString(call, Lua::Check<ScriptEntityIdentity>(call, 1).ID.ToString());
			return 1;
		}
		static int EntityName(ScriptCall& call)
		{
			Lua::PushString(call, EntityReadSelf(call).GetName());
			return 1;
		}
		static int EntitySetName(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			const auto name = Lua::CheckBoundedString(call, 2, MaxScriptEntityNameBytes);
			if (!IsValidUtf8(name) || name.find('\0') != std::string::npos)
				return Lua::RaiseError(call, "name must be UTF-8 without NUL");
			EntityMutation(call);
			entity.SetName(name);
			return 0;
		}
		static int EntityValid(ScriptCall& call)
		{
			Lua::Push(call, ScriptProxy::IsValid(call.Engine->GetHost(), Lua::Check<ScriptEntityIdentity>(call, 1)));
			return 1;
		}
		static int EntityActive(ScriptCall& call)
		{
			Lua::Push(call, EntityReadSelf(call).IsActive());
			return 1;
		}
		static int EntityActiveSelf(ScriptCall& call)
		{
			Lua::Push(call, EntityReadSelf(call).IsActiveSelf());
			return 1;
		}
		static int EntitySetActive(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			const bool active = Lua::Check<bool>(call, 2);
			if (entity.IsActiveSelf() != active)
			{
				EntityMutation(call);
				entity.SetActive(active);
				EntityChecked(call, call.Engine->SynchronizeInstances());
			}
			return 0;
		}
		static int EntityHasTag(ScriptCall& call)
		{
			const Entity entity = EntityReadSelf(call);
			Lua::Push(call, entity.HasTag(Tag(call)));
			return 1;
		}
		static int EntityAddTag(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			const auto tag = Tag(call);
			if (!entity.HasTag(tag))
			{
				if (entity.GetTags().size() >= MaxScriptEntityTags)
					return Lua::RaiseError(call, std::format("entity already has the maximum of {} tags", MaxScriptEntityTags));
				EntityMutation(call);
				entity.AddTag(tag);
			}
			return 0;
		}
		static int EntityRemoveTag(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			const auto tag = Tag(call);
			if (entity.HasTag(tag))
			{
				EntityMutation(call);
				entity.RemoveTag(tag);
			}
			return 0;
		}
		static int EntityTags(ScriptCall& call)
		{
			const Entity entity = EntityReadSelf(call);
			lua_newtable(call.State);
			int i = 1;
			for (const auto& tag : entity.GetTags())
			{
				Lua::PushString(call, tag);
				lua_rawseti(call.State, -2, i++);
			}
			return 1;
		}
		static int EntityComponent(ScriptCall& call)
		{
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, 1);
			const auto name = Lua::Check<std::string>(call, 2);
			auto proxy = ScriptProxy::GetComponent(call.Engine->GetHost(), identity, name);
			if (!proxy)
				return Lua::RaiseError(call, proxy.error());
			if (*proxy)
				Lua::Push(call, **proxy);
			else
				Lua::PushNil(call);
			return 1;
		}
		static int EntityHasComponent(ScriptCall& call)
		{
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, 1);
			const auto name = Lua::Check<std::string>(call, 2);
			auto proxy = ScriptProxy::GetComponent(call.Engine->GetHost(), identity, name);
			if (!proxy)
				return Lua::RaiseError(call, proxy.error());
			Lua::Push(call, proxy->has_value());
			return 1;
		}
		static const ComponentInfo& EntityComponentType(ScriptCall& call, std::string_view name)
		{
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, 1);
			auto allowed = ScriptProxy::GetComponent(call.Engine->GetHost(), identity, name);
			if (!allowed)
				Lua::RaiseError(call, allowed.error());
			return *call.Engine->GetHost().GetTypes().FindComponent(name);
		}
		static int EntityAddComponent(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			const auto name = Lua::Check<std::string>(call, 2);
			const auto& info = EntityComponentType(call, name);
			if (info.GetHostOps()->Has(entity))
				return Lua::RaiseError(call, "entity already has '" + name + "'");
			for (const auto* required : info.GetRequires())
				if (!required->GetHostOps()->Has(entity))
					return Lua::RaiseError(call, "component requires '" + required->GetName() + "'");
			for (const auto* excluded : info.GetExcludes())
				if (excluded->GetHostOps()->Has(entity))
					return Lua::RaiseError(call, "component excludes '" + excluded->GetName() + "'");
			if (info.HasFlag(ComponentFlags::UniquePerScene))
				for (UUID id : entity.GetScene()->GetCanonicalOrder())
				{
					const Entity other = entity.GetScene()->FindEntityByID(id);
					if (other.IsValid() && info.GetHostOps()->Has(other))
						return Lua::RaiseError(call, "component must be unique in the scene");
				}
			auto candidate = info.CreateDefault();
			if (!Lua::IsNoneOrNil(call, 3))
			{
				if (!lua_istable(call.State, 3))
					return Lua::RaiseError(call, "component values must be a table");
				lua_pushnil(call.State);
				while (lua_next(call.State, 3))
				{
					const auto key = Lua::Check<std::string>(call, -2);
					const auto* field = info.FindField(key);
					if (!field || !field->GetMeta().Scriptable || field->GetMeta().Hidden || field->IsReadOnly() || field->IsVirtual() || !HasFlag(field->GetMeta().Modes, call.Engine->GetRunMode()))
						return Lua::RaiseError(call, "field '" + key + "' cannot be initialized");
					lua_pop(call.State, 1);
				}
				ResolveContext resolve{ .Registry = &call.Engine->GetHost().GetTypes(), .Owner = candidate.get(), .OwnerType = &info, .Key = {}, .Schemas = call.Engine->GetHost().GetFieldSchemas() };
				for (const auto& field : info.GetFields())
				{
					lua_rawgetfield(call.State, 3, field->GetName().c_str());
					if (!lua_isnil(call.State, -1))
					{
						const auto value = Lua::CheckValueForOwner(call, -1, *field, resolve);
						EntityChecked(call, ScriptProxy::ValidateAssetTypes(call.Engine->GetHost(), info.GetName(), field->GetName(), field->GetType(), value));
						EntityChecked(call, field->SetValue({ candidate.get(), nullptr }, value));
					}
					lua_pop(call.State, 1);
				}
			}
			auto json = info.ToJson(candidate.get());
			if (!json)
				return Lua::RaiseError(call, json.error());
			auto checked = info.CreateDefault();
			ReadContext context;
			context.Schemas = call.Engine->GetHost().GetFieldSchemas();
			context.Strict = true;
			EntityChecked(call, info.FromJson(checked.get(), JsonReader(*json), context));
			if (name == "Script")
			{
				// Every slot's script must be a Behaviour. Loading a script asset (an import when it is not cached) is host
				// time (Detail::LoadAssetAsHost).
				const ScriptComponent& component = *static_cast<const ScriptComponent*>(checked.get());
				EntityChecked(call, call.Engine->RunHostOperation([&call, &component]() -> Status
				{
					for (uint32_t slot = 0; slot < Detail::GetScriptSlotCount(component); ++slot)
						ENGINE_TRY(Detail::ValidateBehaviourAssignment(call.Engine->GetHost(), Detail::GetScriptSlot(component, slot).Script));
					return {};
				}));
			}
			EntityMutation(call);
			EntityChecked(call, ComponentAccess::AddComponent(entity, name, &*json, context.Schemas));
			if (name == "Script")
				EntityChecked(call, call.Engine->SynchronizeInstances());
			// The new Script's OnCreate may destroy its entity, as Scene.CreateEntity's may; the add succeeded, so this
			// returns nil instead of raising for the now-stale identity (M13 review F24).
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, 1);
			if (!ScriptProxy::IsValid(call.Engine->GetHost(), identity))
			{
				Lua::PushNil(call);
				return 1;
			}
			auto proxy = ScriptProxy::GetComponent(call.Engine->GetHost(), identity, name);
			if (!proxy)
				return Lua::RaiseError(call, proxy.error());
			if (*proxy)
				Lua::Push(call, **proxy);
			else
				Lua::PushNil(call);
			return 1;
		}
		static int EntityRemoveComponent(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			const auto name = Lua::Check<std::string>(call, 2);
			const auto& info = EntityComponentType(call, name);
			if (!info.GetHostOps()->Has(entity))
				return Lua::RaiseError(call, "component is absent");
			if (!info.HasFlag(ComponentFlags::Removable))
				return Lua::RaiseError(call, "component cannot be removed");
			for (const auto* other : call.Engine->GetHost().GetTypes().GetComponents())
				if (other->GetHostOps() && other->GetHostOps()->Has(entity) && std::ranges::find(other->GetRequires(), &info) != other->GetRequires().end())
					return Lua::RaiseError(call, "component is required by '" + other->GetName() + "'");
			EntityMutation(call);
			EntityChecked(call, ComponentAccess::RemoveComponent(entity, name));
			return 0;
		}
		static int EntityScript(ScriptCall& call)
		{
			const Entity entity = EntityReadSelf(call);
			std::optional<std::string> name;
			if (!Lua::IsNoneOrNil(call, 2))
				name = Lua::Check<std::string>(call, 2);
			EntityChecked(call, Detail::ScriptEngineAccess::PushScript(call, entity.GetUUID(), name));
			return 1;
		}
		static int EntityScripts(ScriptCall& call)
		{
			const Entity entity = EntityReadSelf(call);
			EntityChecked(call, Detail::ScriptEngineAccess::PushScripts(call, entity.GetUUID()));
			return 1;
		}
		static int EntityParent(ScriptCall& call)
		{
			PushEntity(call, EntityReadSelf(call).GetParent());
			return 1;
		}
		static int EntitySetParent(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			Entity parent;
			if (!Lua::IsNoneOrNil(call, 2))
			{
				const auto identity = Lua::Check<ScriptEntityIdentity>(call, 2);
				EntityChecked(call, ScriptProxy::ValidateEntity(call.Engine->GetHost(), identity));
				parent = entity.GetScene()->FindEntityByID(identity.ID);
			}
			const bool keepWorld = Lua::IsNoneOrNil(call, 3) || Lua::Check<bool>(call, 3);
			for (Entity ancestor = parent; ancestor.IsValid(); ancestor = ancestor.GetParent())
				if (ancestor == entity)
					return Lua::RaiseError(call, "an entity cannot become its own descendant");
			if (keepWorld && entity.GetParent() != parent)
			{
				auto local = TransformSystem::DecomposeMatrix(glm::affineInverse(parent ? TransformSystem::ComputeWorldMatrix(parent) : glm::mat4(1.0f)) * TransformSystem::ComputeWorldMatrix(entity));
				if (!local)
					return Lua::RaiseError(call, local.error());
			}
			EntityMutation(call);
			EntityChecked(call, entity.GetScene()->SetParent(entity, parent, {}, keepWorld));
			EntityChecked(call, call.Engine->SynchronizeInstances());
			return 0;
		}
		static int EntityChildren(ScriptCall& call)
		{
			// A live entity's children are live; those of an entity pending destruction are pending and readable too.
			const Entity entity = EntityReadSelf(call);
			lua_newtable(call.State);
			int i = 1;
			for (UUID id : entity.GetChildren())
			{
				const auto child = entity.GetScene()->FindReadableEntityByID(id);
				if (child.IsReadable())
				{
					PushEntity(call, child);
					lua_rawseti(call.State, -2, i++);
				}
			}
			return 1;
		}
		static int EntityFindChild(ScriptCall& call)
		{
			const Entity entity = EntityReadSelf(call);
			const auto name = Lua::Check<std::string>(call, 2);
			const bool recursive = !Lua::IsNoneOrNil(call, 3) && Lua::Check<bool>(call, 3);
			std::vector<UUID> pending(entity.GetChildren().rbegin(), entity.GetChildren().rend());
			while (!pending.empty())
			{
				const UUID id = pending.back();
				pending.pop_back();
				const auto child = entity.GetScene()->FindReadableEntityByID(id);
				if (!child.IsReadable())
					continue;
				if (child.GetName() == name)
				{
					PushEntity(call, child);
					return 1;
				}
				if (recursive)
					pending.insert(pending.end(), child.GetChildren().rbegin(), child.GetChildren().rend());
			}
			Lua::PushNil(call);
			return 1;
		}
		static int EntityBounds(ScriptCall& call)
		{
			const Entity entity = EntityReadSelf(call);
			auto* assets = call.Engine->GetHost().GetAssets();
			// Loading the meshes (an import when one is not cached) is host time (Detail::LoadAssetAsHost).
			std::optional<Aabb> bounds;
			if (assets != nullptr)
			{
				static_cast<void>(call.Engine->RunHostOperation([&bounds, &entity, assets]() -> Status
				{
					bounds = ComputeEntityWorldBounds(entity, *assets, { .IncludeDescendants = false });
					return {};
				}));
			}
			if (bounds)
			{
				Lua::Push(call, bounds->Min);
				Lua::Push(call, bounds->Max);
			}
			else
			{
				Lua::PushNil(call);
				Lua::PushNil(call);
			}
			return 2;
		}
		static int EntityDestroy(ScriptCall& call)
		{
			const Entity entity = EntitySelf(call);
			EntityMutation(call);
			entity.GetScene()->DestroyEntity(entity);
			return 0;
		}
		static int EntityEqual(ScriptCall& call)
		{
			const auto lhs = Lua::Check<ScriptEntityIdentity>(call, 1);
			const auto rhs = Lua::Check<ScriptEntityIdentity>(call, 2);
			Lua::Push(call, lhs.ID == rhs.ID);
			return 1;
		}

	}

	namespace Detail {

		EntityFingerprintOptions CheckFingerprintOptions(ScriptCall& call, int index)
		{
			EntityFingerprintOptions options;
			if (Lua::IsNoneOrNil(call, index))
				return options;
			if (!lua_istable(call.State, index))
				Lua::RaiseError(call, std::format("argument #{} expected FingerprintOptions table, got {}", index, luaL_typename(call.State, index)));
			constexpr std::string_view ExpectedKeys = "Subtree, Include, Exclude, Members or Body";
			lua_pushnil(call.State);
			while (lua_next(call.State, index) != 0)
			{
				if (lua_type(call.State, -2) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("options has a {} key: expected the FingerprintOptions key {}", luaL_typename(call.State, -2), ExpectedKeys));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -2, &length);
				const std::string_view key(text, length);
				if (key != "Subtree" && key != "Include" && key != "Exclude" && key != "Members" && key != "Body")
				{
					const std::string shown = length <= Utils::MaxShownFingerprintOptionKeyBytes ? std::string(key) : std::format("a key of {} bytes", length);
					Lua::RaiseError(call, std::format("unknown FingerprintOptions key '{}': expected {}", shown, ExpectedKeys));
				}
				lua_pop(call.State, 1);
			}
			options.Subtree = Utils::CheckFingerprintBoolean(call, index, "Subtree", false);
			options.Members = Utils::CheckFingerprintBoolean(call, index, "Members", true);
			options.Include = Utils::CheckFingerprintNames(call, index, "Include");
			options.Exclude = Utils::CheckFingerprintNames(call, index, "Exclude").value_or(std::vector<std::string>{});
			options.Body = static_cast<FingerprintBody>(Lua::CheckEnumField(call, index, "Body", "FingerprintBody"));
			return options;
		}

		int PushFingerprints(ScriptCall& call, const Result<std::vector<uint64_t>>& fingerprints, bool single)
		{
			if (!fingerprints)
				return Lua::RaiseError(call, fingerprints.error());
			// FormatEntityFingerprint's 16 lowercase hex digits, pushed from the stack (no heap string per entity; the W71.2
			// review).
			const auto push = [&call](uint64_t fingerprint)
			{
				constexpr std::string_view Digits = "0123456789abcdef";
				std::array<char, 16> text{};
				for (size_t i = 0; i < text.size(); ++i)
					text[i] = Digits[(fingerprint >> ((text.size() - 1 - i) * 4)) & 0xfu];
				lua_pushlstring(call.State, text.data(), text.size());
			};
			if (single)
			{
				push(fingerprints->front());
				return 1;
			}
			lua_createtable(call.State, static_cast<int>(fingerprints->size()), 0);
			for (size_t i = 0; i < fingerprints->size(); ++i)
			{
				push((*fingerprints)[i]);
				lua_rawseti(call.State, -2, static_cast<int>(i + 1));
			}
			return 1;
		}

		ScriptEnumParameter MakeFingerprintBodySlot(int index)
		{
			return ScriptEnumParameter{ .ArgumentIndex = index, .EnumName = "FingerprintBody", .Optional = true, .DefaultValue = "Full", .Key = "Body" };
		}

	}

	namespace ScriptBindings {

		Status RegisterEntity(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			const ScriptMemberOptions write{};
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3C): FingerprintBody and
			// FingerprintOptions, which Scene.GetFingerprints shares.
			EnumInfo bodies("FingerprintBody", "What physics state an entity fingerprint holds (Entity:GetFingerprint, Scene.GetFingerprints).");
			bodies.AddEntry({ "Full", std::to_underlying(FingerprintBody::Full),
				"Every byte of its physics state but its own id, as the state hash reads it: its bodies' poses, velocities and sleep flags, its "
				"character, kept joint and vehicle frames, a placed wheel's authored pose and its foliage bodies." });
			bodies.AddEntry({ "Pose", std::to_underlying(FingerprintBody::Pose),
				"Only its bodies' positions and rotations: no velocity, sleep flag or kept state, so a prop at rest in either loop compares by where it lies." });
			bodies.AddEntry({ "None", std::to_underlying(FingerprintBody::None), "No physics state: its components and members alone." });
			ENGINE_TRY(api.RegisterEnum(bodies));
			ENGINE_TRY(api.RegisterAlias("FingerprintOptions", "{Subtree: boolean?, Include: {string}?, Exclude: {string}?, Members: boolean?, Body: FingerprintBody?}",
				std::format("What a fingerprint covers: Subtree the entity and its descendants (default false: the entity alone); Include only these "
							"components and Exclude these, by registry name, at most {} each (default: every component, unknown preserved ones "
							"included); Members its name, parent, active flag and tags (default true); Body its physics state, Full (the default), Pose "
							"or None.",
					MaxFingerprintComponentNames)));
			const ScriptMemberOptions fingerprint{ .Mutates = false, .EnumParameters = { Detail::MakeFingerprintBodySlot(2) } };
			const std::string addComponent = std::format("Validate and add a component and return its proxy; Script instances are synchronized before returning, and nil is "
														 "returned when the new Script's OnCreate destroyed the entity. Each value holds at most {} bytes of text (strings, "
														 "map keys and Variant text together).",
				MaxScriptComponentStringBytes);
			api.Type("Entity", "A UUID and scene generation identifying an entity; no native address is exposed. After a Destroy, the entity's reads keep working "
							   "until the destruction flush, while IsValid is false and its writes raise.")
				.Property("ID", Utils::EntityID, nullptr, "string", "The immutable 16-digit hexadecimal UUID.", read)
				.Property("Name", Utils::EntityName, Utils::EntitySetName, "string", std::format("The entity name; a written name is UTF-8 without NUL and at most {} bytes.", MaxScriptEntityNameBytes), read)
				.Method("IsValid", Utils::EntityValid, "(self: Entity) -> boolean", "Whether this identity still names a live entity in this scene.", read)
				.Method("IsActive", Utils::EntityActive, "(self: Entity) -> boolean", "The effective active state including every ancestor.", read)
				.Method("IsActiveSelf", Utils::EntityActiveSelf, "(self: Entity) -> boolean", "The entity's local active state.", read)
				.Method("SetActive", Utils::EntitySetActive, "(self: Entity, active: boolean) -> ()", "Change local active state and dispatch effective lifecycle transitions before returning.", write)
				.Method("HasTag", Utils::EntityHasTag, "(self: Entity, tag: string) -> boolean", "Check an exact tag.", read)
				.Method("AddTag", Utils::EntityAddTag, "(self: Entity, tag: string) -> ()", std::format("Add a nonempty tag of at most {} bytes if absent; an entity carries at most {} tags.", MaxScriptTagBytes, MaxScriptEntityTags), write)
				.Method("RemoveTag", Utils::EntityRemoveTag, "(self: Entity, tag: string) -> ()", "Remove a tag if present.", write)
				.Method("GetTags", Utils::EntityTags, "(self: Entity) -> {string}", "Copy tags in insertion order.", read)
				.Method("HasComponent", Utils::EntityHasComponent, "(self: Entity, name: string) -> boolean", "Check an exposed component by its exact registry name.", read)
				.Method("GetComponent", Utils::EntityComponent, "(self: Entity, name: string) -> any", "Get a component proxy, or nil when absent.", read)
				.Method("AddComponent", Utils::EntityAddComponent, "(self: Entity, name: string, values: {[string]: any}?) -> any", addComponent, write)
				.Method("RemoveComponent", Utils::EntityRemoveComponent, "(self: Entity, name: string) -> ()", "Remove a removable component when no present component requires it.", write)
				.Method("GetScript", Utils::EntityScript, "(self: Entity, name: string?) -> any", "Get the instance of the first script slot whose behaviour has this name, or of the first slot without a name; nil when there is none.", read)
				.Method("GetScripts", Utils::EntityScripts, "(self: Entity) -> {any}", "Get the live instances of the entity's script slots, in slot order.", read)
				.Method("GetParent", Utils::EntityParent, "(self: Entity) -> Entity?", "Get the parent, or nil for a root.", read)
				.Method("SetParent", Utils::EntitySetParent, "(self: Entity, parent: Entity?, keepWorld: boolean?) -> ()", "Reparent to the last sibling, preserving world pose by default; synchronize effective lifecycle transitions.", write)
				.Method("GetChildren", Utils::EntityChildren, "(self: Entity) -> {Entity}", "Copy the children in sibling order.", read)
				.Method("FindChild", Utils::EntityFindChild, "(self: Entity, name: string, recursive: boolean?) -> Entity?", "Find the first exact child name in depth-first sibling order; recursive defaults false.", read)
				.Method("GetWorldBounds", Utils::EntityBounds, "(self: Entity) -> (vector?, vector?)", "Get the world AABB of what this entity draws: its render mesh, its sprite's quad and its tilemap's drawn tiles; nil without any of them.", read)
				.Method("Destroy", Utils::EntityDestroy, "(self: Entity) -> ()", "Mark this subtree for the normal destruction flush.", write)
				.Method("GetFingerprint", Utils::EntityGetFingerprint, "(self: Entity, options: FingerprintOptions?) -> string",
					"Returns the entity's fingerprint, or its subtree's with Subtree, as 16 lowercase hex digits: a 64-bit value of its simulated "
					"state (its members, the components the options keep, field by field, and its physics state as Body says), without the tick, "
					"the world's other state or its own id, so equal state gives an equal value at any tick, in every configuration. Script "
					"tables are in no fingerprint. Reads a play session only: an edit evaluation raises, as do an unknown component name, a list "
					"over the limit and a non-finite value; an entity pending destruction is read until the flush, with its subtree.",
					fingerprint)
				.Operator("__eq", Utils::EntityEqual, "(self: Entity, other: Entity) -> boolean", "Compare UUIDs; equality does not authorize access to an expired scene.", read);
			return {};
		}

	}

}
