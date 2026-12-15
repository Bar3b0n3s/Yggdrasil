#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/UnknownComponentsComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/Private/ScriptEngineAccess.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Scripting/ScriptLimits.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <lua.h>
#include <lualib.h>
#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		static std::string SceneText(ScriptCall& call, int index)
		{
			auto value = Lua::Check<std::string>(call, index);
			if (!IsValidUtf8(value) || value.find('\0') != std::string::npos)
				Lua::RaiseError(call, "expected UTF-8 without embedded NULs");
			return value;
		}

		static UUID SceneParent(ScriptCall& call, int index)
		{
			if (Lua::IsNoneOrNil(call, index))
				return {};
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, index);
			const auto valid = ScriptProxy::ValidateEntity(call.Engine->GetHost(), identity);
			if (!valid)
				Lua::RaiseError(call, valid.error());
			return identity.ID;
		}

		static void ScenePushEntity(ScriptCall& call, UUID id)
		{
			auto& host = call.Engine->GetHost();
			if (!host.GetScene().FindEntityByID(id))
				Lua::PushNil(call);
			else
				Lua::Push(call, ScriptEntityIdentity{ id, host.GetSceneGeneration() });
		}

		static AssetHandle SceneAsset(ScriptCall& call, int index, AssetType type)
		{
			const auto handle = Lua::Check<AssetHandle>(call, index);
			auto* assets = call.Engine->GetHost().GetAssets();
			if (assets == nullptr)
				Lua::RaiseError(call, "asset service is unavailable");
			if (assets->GetAssetType(handle) != type)
				Lua::RaiseError(call, std::format("expected a registered {} asset", AssetTypeToString(type)));
			return handle;
		}

		static int SceneCreate(ScriptCall& call)
		{
			std::string name("Entity");
			if (!Lua::IsNoneOrNil(call, 1))
			{
				// The entity retains its name in host memory (F17).
				name = Lua::CheckBoundedString(call, 1, MaxScriptEntityNameBytes);
				if (!IsValidUtf8(name) || name.find('\0') != std::string::npos)
					return Lua::RaiseError(call, "expected UTF-8 without embedded NULs");
			}
			const auto parent = SceneParent(call, 2);
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			const auto created = call.Engine->GetHost().CreateEntity(name, parent);
			if (!created)
				return Lua::RaiseError(call, created.error());
			const auto notified = call.Engine->NotifyCreated(std::array{ *created });
			if (!notified)
				return Lua::RaiseError(call, notified.error());
			Lua::Push(call, ScriptEntityIdentity{ *created, call.Engine->GetHost().GetSceneGeneration() });
			return 1;
		}

		static int SceneInstantiate(ScriptCall& call)
		{
			const auto prefab = SceneAsset(call, 1, AssetType::Prefab);
			std::optional<glm::vec3> position;
			std::optional<glm::quat> rotation;
			if (!Lua::IsNoneOrNil(call, 2))
				position = Lua::Check<glm::vec3>(call, 2);
			if (!Lua::IsNoneOrNil(call, 3))
			{
				const auto value = Lua::Check<glm::quat>(call, 3);
				const glm::dquat wide(value.w, value.x, value.y, value.z);
				const auto unit = wide / std::sqrt(glm::dot(wide, wide));
				rotation = glm::quat(static_cast<float>(unit.w), static_cast<float>(unit.x), static_cast<float>(unit.y), static_cast<float>(unit.z));
			}
			const auto parent = SceneParent(call, 4);
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			// The prefab is loaded first as host time (an import when it is not cached; Detail::LoadAssetAsHost), so only
			// the instantiation itself counts toward the callback budget. A load failure is reported by Instantiate.
			if (auto* assets = call.Engine->GetHost().GetAssets(); assets != nullptr)
				static_cast<void>(Detail::LoadAssetAsHost(call, *assets, prefab));
			const auto root = call.Engine->GetHost().Instantiate(prefab, position, rotation, parent);
			if (!root)
				return Lua::RaiseError(call, root.error());
			// Snapshot the new subtree before OnCreate, which may make structural changes. Never retain component data.
			std::vector<UUID> created{ *root };
			for (size_t index = 0; index < created.size(); ++index)
			{
				const auto entity = call.Engine->GetHost().GetScene().FindEntityByID(created[index]);
				if (entity)
				{
					const auto children = entity.GetChildren();
					created.insert(created.end(), children.begin(), children.end());
				}
			}
			const auto notified = call.Engine->NotifyCreated(created);
			if (!notified)
				return Lua::RaiseError(call, notified.error());
			Lua::Push(call, ScriptEntityIdentity{ *root, call.Engine->GetHost().GetSceneGeneration() });
			return 1;
		}

		static int SceneDestroy(ScriptCall& call)
		{
			const auto identity = Lua::Check<ScriptEntityIdentity>(call, 1);
			auto& host = call.Engine->GetHost();
			const auto valid = ScriptProxy::ValidateEntity(host, identity);
			if (!valid)
				return Lua::RaiseError(call, valid.error());
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			host.GetScene().DestroyEntity(host.GetScene().FindEntityByID(identity.ID));
			return 0;
		}

		static int SceneFindID(ScriptCall& call)
		{
			const auto id = UUID::FromString(SceneText(call, 1));
			if (!id)
				return Lua::RaiseError(call, "id must contain exactly 16 hexadecimal digits");
			ScenePushEntity(call, *id);
			return 1;
		}

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): through the script engine's name and tag index
		// (ScriptEngineAccess::FindSceneEntities), which lists what the canonical walk found: every live entity with the name
		// or tag, disabled ones included, in canonical order.
		template<bool Tags, bool All>
		static int SceneFind(ScriptCall& call)
		{
			const auto name = SceneText(call, 1);
			auto& host = call.Engine->GetHost();
			const std::span<const UUID> found = Detail::ScriptEngineAccess::FindSceneEntities(*call.Engine, name, Tags);
			if constexpr (All)
			{
				lua_newtable(call.State);
				int index = 1;
				for (const UUID id : found)
				{
					Lua::Push(call, ScriptEntityIdentity{ id, host.GetSceneGeneration() });
					lua_rawseti(call.State, -2, index++);
				}
			}
			else if (found.empty())
				Lua::PushNil(call);
			else
				Lua::Push(call, ScriptEntityIdentity{ found.front(), host.GetSceneGeneration() });
			return 1;
		}

		static int SceneFindPath(ScriptCall& call)
		{
			const auto path = SceneText(call, 1);
			const auto entity = call.Engine->GetHost().GetScene().FindEntityByPath(path);
			ScenePushEntity(call, entity ? entity.GetUUID() : UUID{});
			return 1;
		}

		static int SceneFindComponent(ScriptCall& call)
		{
			const auto name = SceneText(call, 1);
			auto& host = call.Engine->GetHost();
			const auto* component = host.GetTypes().FindComponent(name);
			// A game's native components have no script proxy: the hint says so instead of suggesting a built-in name.
			if (component == nullptr && IsNativeComponentName(name))
				return Lua::RaiseError(call, Error(ErrorCode::NotFound, std::format("unknown script-visible component '{}': a native component has no script proxy", name)).WithHint(std::string(Detail::NativeComponentScriptHint)));
			if (component == nullptr || !component->HasFlag(ComponentFlags::ScriptVisible) || component->HasFlag(ComponentFlags::Hidden))
			{
				std::string message = std::format("unknown script-visible component '{}'", name);
				const auto suggestions = host.GetTypes().SuggestComponentNames(name);
				if (!suggestions.empty())
					message += std::format("; did you mean '{}' ?", suggestions.front());
				return Lua::RaiseError(call, message);
			}
			const auto* operations = component->GetHostOps();
			if (operations == nullptr || operations->Has == nullptr || operations->CollectCanonical == nullptr)
				return Lua::RaiseError(call, "component has no scene operations");
			// M43: the component's view in canonical order (ComponentHostOps::CollectCanonical), never a walk of the scene.
			const Scene& scene = host.GetScene();
			std::vector<entt::entity> holders;
			operations->CollectCanonical(scene, holders);
			lua_newtable(call.State);
			int index = 1;
			for (const entt::entity handle : holders)
			{
				Lua::Push(call, ScriptEntityIdentity{ ConstEntity(handle, &scene).GetUUID(), host.GetSceneGeneration() });
				lua_rawseti(call.State, -2, index++);
			}
			return 1;
		}

		static int SceneCamera(ScriptCall& call)
		{
			auto& host = call.Engine->GetHost();
			// M43: the Camera view in canonical order, never a walk of the scene.
			const Scene& scene = host.GetScene();
			std::vector<entt::entity> cameras;
			scene.CollectCanonical<CameraComponent>(cameras);
			for (const entt::entity handle : cameras)
			{
				const ConstEntity entity(handle, &scene);
				// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3D): a camera with a CameraTarget never
				// renders the game view, so it is never the primary camera (FindPrimaryCamera's rule).
				if (entity.IsActive() && entity.GetComponent<CameraComponent>().Primary && !entity.HasComponent<CameraTargetComponent>())
				{
					Lua::Push(call, ScriptEntityIdentity{ entity.GetUUID(), host.GetSceneGeneration() });
					return 1;
				}
			}
			Lua::PushNil(call);
			return 1;
		}

		static int SceneName(ScriptCall& call)
		{
			Lua::Push(call, call.Engine->GetHost().GetScene().GetName());
			return 1;
		}

		static int SceneCount(ScriptCall& call)
		{
			Lua::Push(call, static_cast<double>(call.Engine->GetHost().GetScene().GetEntityCount()));
			return 1;
		}

		static int SceneLoad(ScriptCall& call)
		{
			const auto asset = SceneAsset(call, 1, AssetType::Scene);
			auto parameters = Lua::IsNoneOrNil(call, 2) ? Json::object() : Lua::CheckJson(call, 2);
			if (!parameters.is_object())
				return Lua::RaiseError(call, "load parameters must be a JSON-serializable object table");
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			const auto result = call.Engine->GetHost().RequestSceneLoad(asset, std::move(parameters));
			if (!result)
				return Lua::RaiseError(call, result.error());
			return 0;
		}

		static int SceneReload(ScriptCall& call)
		{
			std::optional<Json> parameters;
			if (!Lua::IsNoneOrNil(call, 1))
			{
				parameters = Lua::CheckJson(call, 1);
				if (!parameters->is_object())
					return Lua::RaiseError(call, "load parameters must be a JSON-serializable object table");
			}
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			const auto result = call.Engine->GetHost().RequestSceneReload(std::move(parameters));
			if (!result)
				return Lua::RaiseError(call, result.error());
			return 0;
		}

		static int SceneCurrent(ScriptCall& call)
		{
			// nil for the invalid handle: a scene without an asset.
			Lua::Push(call, call.Engine->GetHost().GetCurrentScene());
			return 1;
		}

		static int SceneParameters(ScriptCall& call)
		{
			Lua::PushJson(call, call.Engine->GetHost().GetLoadParameters());
			return 1;
		}

	}

	namespace Utils {

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3C): Scene.GetFingerprints(entities,
		// options?): one filter resolution and one host crossing for up to MaxFingerprintEntities entities.
		static int SceneGetFingerprints(ScriptCall& call)
		{
			if (!lua_istable(call.State, 1))
				return Lua::RaiseError(call, std::format("argument #1 expected {{Entity}}, got {}", luaL_typename(call.State, 1)));
			const size_t count = static_cast<size_t>(lua_objlen(call.State, 1));
			if (count > MaxFingerprintEntities)
				return Lua::RaiseError(call, std::format("{} entities requested; at most {} are fingerprinted in one call", count, MaxFingerprintEntities));
			size_t members = 0;
			lua_pushnil(call.State);
			while (lua_next(call.State, 1) != 0)
			{
				++members;
				lua_pop(call.State, 1);
			}
			if (members != count)
				return Lua::RaiseError(call, "argument #1 must be an array of entities");
			IScriptHost& host = call.Engine->GetHost();
			std::vector<UUID> ids;
			ids.reserve(count);
			for (size_t i = 1; i <= count; ++i)
			{
				lua_rawgeti(call.State, 1, static_cast<int>(i));
				if (lua_userdatatag(call.State, -1) != std::to_underlying(Detail::ScriptValueTag::Entity))
					return Lua::RaiseError(call, std::format("entities[{}] expected Entity, got {}", i, luaL_typename(call.State, -1)));
				const auto identity = Lua::Check<ScriptEntityIdentity>(call, lua_gettop(call.State));
				if (const Status live = ScriptProxy::ValidateEntity(host, identity); !live)
					return Lua::RaiseError(call, std::format("entities[{}]: {}", i, live.error().GetMessageText()));
				ids.push_back(identity.ID);
				lua_pop(call.State, 1);
			}
			const EntityFingerprintOptions options = Detail::CheckFingerprintOptions(call, 2);
			return Detail::PushFingerprints(call, host.ComputeEntityFingerprints(ids, options), false);
		}

	}

	namespace ScriptBindings {

		Status RegisterScene(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			api.Module("Scene", "Active-scene operations; searches return canonical order and never expose pending destruction.")
				.Function("CreateEntity", &Utils::SceneCreate, "(name: string?, parent: Entity?) -> Entity", std::format("Creates immediately with a seeded ID and default name Entity (a name is at most {} bytes). Runs OnCreate before returning; use IsValid if it may destroy itself. Its OnStart runs at the next start flush, before its first update: the running one when called from an OnStart or an OnCreate it runs, the scene's startup flush when called from a startup OnCreate, otherwise the next fixed step's, before that tick's OnFixedUpdate; never in the frame phase, so OnUpdate and OnLateUpdate pass it by until then (while the time scale is 0, until the first tick after it returns), and a physics body it is given (3D or 2D) exists from that OnStart on, wherever it was created; before that OnStart (in the creating callback, for example) it need not exist yet: Physics.GetBodyBounds is nil and the body methods raise 'has no physics body' (RigidBody2D's 'has no 2D physics body').", MaxScriptEntityNameBytes))
				.Function("Instantiate", &Utils::SceneInstantiate, "(prefab: AssetRef, position: vector?, rotation: Quat?, parent: Entity?) -> Entity", "Instantiates through the shared prefab path and invokes OnCreate for the complete subtree before returning. A position that cannot be represented under the parent raises a located error before anything is created. Its OnStart callbacks and physics bodies follow Scene.CreateEntity's rule: the bodies exist from OnStart on.")
				.Function("Destroy", &Utils::SceneDestroy, "(entity: Entity) -> ()", "Marks the entity and descendants immediately; the session performs lifecycle teardown and destruction at its safe point.")
				.Function("FindByID", &Utils::SceneFindID, "(id: string) -> Entity?", "Finds an exact 16-digit hexadecimal UUID; malformed IDs error, absent entities return nil.", read)
				.Function("FindByName", &Utils::SceneFind<false, false>, "(name: string) -> Entity?", "Returns the first matching name in canonical scene order, or nil.", read)
				.Function("FindAllByName", &Utils::SceneFind<false, true>, "(name: string) -> {Entity}", "Returns all matching names in canonical scene order.", read)
				.Function("FindByPath", &Utils::SceneFindPath, "(path: string) -> Entity?", "Resolves an escaped absolute hierarchy path; missing, malformed or ambiguous paths return nil.", read)
				.Function("FindByTag", &Utils::SceneFind<true, false>, "(tag: string) -> Entity?", "Returns the first tagged entity in canonical scene order, or nil.", read)
				.Function("FindAllByTag", &Utils::SceneFind<true, true>, "(tag: string) -> {Entity}", "Returns all tagged entities in canonical scene order.", read)
				.Function("FindAllWithComponent", &Utils::SceneFindComponent, "(name: string) -> {Entity}", "Returns every entity carrying a script-visible component; unknown names raise a located error.", read)
				.Function("GetPrimaryCamera", &Utils::SceneCamera, "() -> Entity?", "Returns the first active Primary camera in canonical order without a CameraTarget (a target camera never renders the game view), or nil.", read)
				.Function("GetName", &Utils::SceneName, "() -> string", "Returns the scene name.", read)
				.Function("GetEntityCount", &Utils::SceneCount, "() -> number", "Returns the number of live entities, excluding pending destruction.", read)
				.Function("Load", &Utils::SceneLoad, "(scene: AssetRef, parameters: {[string]: any}?) -> ()", "Requests a scene/VM replacement with copied JSON parameters; never destroys the calling VM inline. Requested in a fixed step (OnFixedUpdate, an OnStart there, a physics, animation or UI callback, a task, a test case), it applies after that tick: the frame runs no further fixed step and replaces the scene at its end, whatever the frame rate; requested by a scene's startup OnCreate or OnStart, after the next tick; requested in OnUpdate or OnLateUpdate, at that frame's end. Until then another Scene.Load or Scene.Reload raises InvalidState: keep a flag once a transition is requested (two behaviours may request in one tick) and request nothing more.")
				.Function("Reload", &Utils::SceneReload, "(parameters: {[string]: any}?) -> ()", "Requests a restart of the current scene from the document it started from; parameters replace the load parameters, absent keeps them. It applies when Scene.Load's request would: after the requesting tick for a fixed step's request, after the next tick for a startup callback's, at that frame's end for OnUpdate's or OnLateUpdate's. Until then another Scene.Load or Scene.Reload raises InvalidState: keep a flag once a transition is requested and request nothing more.")
				.Function("GetCurrent", &Utils::SceneCurrent, "() -> AssetRef?", "Returns the scene asset the current scene came from, or nil for a scene without one.", read)
				.Function("GetLoadParameters", &Utils::SceneParameters, "() -> {[string]: any}", "Returns a detached copy of the parameters passed to the current scene.", read)
				.Function("GetFingerprints", &Utils::SceneGetFingerprints, "(entities: {Entity}, options: FingerprintOptions?) -> {string}",
					std::format("Returns the fingerprints of up to {} entities under one FingerprintOptions, in order, as Entity:GetFingerprint gives "
								"each: one filter resolution and one call for a town's citizens and props. Raises as GetFingerprint does, naming the "
								"entity's index; the entities must be live (one pending destruction is refused).",
						MaxFingerprintEntities),
					{ .Mutates = false, .EnumParameters = { Detail::MakeFingerprintBodySlot(2) } });
			return {};
		}

	}

}
