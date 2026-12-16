#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Random.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationObstacles.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Scripting/ScriptLimits.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <lua.h>
#include <lualib.h>

#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Navigation script namespace (M30, Docs/Decisions/0045-m30-navigation.md decision 10; World Tree's brief 1): queries of
// the play session's navigation mesh (Navigation/NavigationWorld.h), usable in every callback, the fixed step's included.
// Every argument is checked before any query, so a call raises the same errors whether or not the scene has a mesh; a
// scene without one (no Navigation component, no bake, or a mesh that did not load: NAV_MESH_NOT_BAKED) finds nothing.
// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3G): each query takes NavigationQueryOptions last (the tide's
// MinY), FindPath also returns the off-mesh links its path crosses, and GetAgentTypes lists the mesh's agent types. M62
// (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3F): FindPath takes AroundObstacles, which the other queries refuse,
// and returns four values, the fourth whether a cap cut the path. M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md
// decision 3F): the walking queries (FindPath, Raycast, RandomPoint's spread, IsReachable) take a passage access (Keys,
// Avoid, AvoidPassages and Access, an entity's NavAccess), which ClosestPoint refuses (it locates); FindPath returns a fifth
// value, the passages its path crosses; IsReachable and IsPassageOpen answer from the session's synced passages.

namespace Engine {

	namespace Utils {

		// The longest unknown NavigationQueryOptions key an error quotes (bytes); a longer one is named by its length.
		constexpr size_t MaxShownNavigationOptionKeyBytes = 64;

		// The navigation world and the agent type a query names.
		struct ScriptNavigationTarget
		{
			NavigationWorld* World = nullptr;
			size_t Agent = 0;
		};

		// A query position: finite (Check<vector>) and within MaxNavigationCoordinate of the origin.
		static glm::vec3 CheckNavigationPosition(ScriptCall& call, int index)
		{
			const glm::vec3 position = Lua::Check<glm::vec3>(call, index);
			if (glm::any(glm::greaterThan(glm::abs(position), glm::vec3(MaxNavigationCoordinate))))
				Lua::RaiseError(call, std::format("argument #{} must lie within {} metres of the origin", index, MaxNavigationCoordinate));
			return position;
		}

		// A search distance or radius in (0, MaxNavigationSearchDistance]; `fallback` when omitted.
		static float CheckNavigationDistance(ScriptCall& call, int index, float fallback)
		{
			if (Lua::IsNoneOrNil(call, index))
				return fallback;
			const double value = Lua::Check<double>(call, index);
			if (!(value > 0.0) || value > static_cast<double>(MaxNavigationSearchDistance))
				Lua::RaiseError(call, std::format("argument #{} must be greater than 0 and at most {} metres", index, MaxNavigationSearchDistance));
			return static_cast<float>(value);
		}

		// The agent type argument at `index` (a name, the first agent type when omitted) in the session's navigation world;
		// nullopt when the scene has no navigation mesh. Raises for a name the mesh does not have.
		static std::optional<ScriptNavigationTarget> CheckNavigationAgent(ScriptCall& call, int index)
		{
			std::optional<std::string> name;
			if (!Lua::IsNoneOrNil(call, index))
				name = Lua::CheckBoundedString(call, index, MaxNavAgentNameLength);
			NavigationWorld* world = call.Engine->GetHost().GetNavigation();
			if (world == nullptr)
				return std::nullopt;
			if (!name.has_value())
				return ScriptNavigationTarget{ .World = world, .Agent = 0 };
			const std::optional<size_t> agent = world->FindAgent(*name);
			if (!agent.has_value())
			{
				std::string known;
				for (size_t candidate = 0; candidate < world->GetAgentCount(); ++candidate)
					known += std::format("{}'{}'", candidate == 0 ? "" : ", ", world->GetAgentName(candidate));
				Lua::RaiseError(call, std::format("unknown agent type '{}': the scene's navigation mesh has {}", *name, known));
			}
			return ScriptNavigationTarget{ .World = world, .Agent = *agent };
		}

		// M73: a query's passage access as its options name it (Keys, Avoid, AvoidPassages, Access), resolved against the world
		// once the query has one (ResolvePassageAccess).
		struct ScriptPassageRequest
		{
			std::vector<std::string> Keys{};
			std::vector<std::string> Avoid{};
			std::vector<UUID> AvoidPassages{};
			std::optional<UUID> Access{};

			[[nodiscard]] bool IsEmpty() const { return Keys.empty() && Avoid.empty() && AvoidPassages.empty() && !Access.has_value(); }
		};

		// M73: options.<field> (at the top of the stack): nil, or a sequence of at most MaxNavAccessEntries keys of 1 to
		// MaxNavPassageKeyLength bytes. Raises otherwise.
		static std::vector<std::string> CheckPassageKeys(ScriptCall& call, std::string_view field)
		{
			std::vector<std::string> keys;
			if (lua_isnil(call.State, -1))
				return keys;
			if (!lua_istable(call.State, -1))
				Lua::RaiseError(call, std::format("options.{} expected {{string}}, got {}", field, luaL_typename(call.State, -1)));
			const int length = lua_objlen(call.State, -1);
			if (length < 0 || static_cast<size_t>(length) > MaxNavAccessEntries)
				Lua::RaiseError(call, std::format("options.{} holds {} keys; at most {}", field, length, MaxNavAccessEntries));
			for (int slot = 1; slot <= length; ++slot)
			{
				lua_rawgeti(call.State, -1, slot);
				if (lua_type(call.State, -1) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("options.{}[{}] expected string, got {}", field, slot, luaL_typename(call.State, -1)));
				size_t bytes = 0;
				const char* text = lua_tolstring(call.State, -1, &bytes);
				if (bytes == 0 || bytes > MaxNavPassageKeyLength)
					Lua::RaiseError(call, std::format("options.{}[{}] has {} bytes; a key has 1 to {}", field, slot, bytes, MaxNavPassageKeyLength));
				keys.emplace_back(text, bytes);
				lua_pop(call.State, 1);
			}
			return keys;
		}

		// NavigationQueryOptions (argument `index`, M51 decision 3G): nil, or a table holding only MinY, a finite number within
		// MaxNavigationCoordinate of the origin, (M62, FindPath's only: `aroundObstacles` set) AroundObstacles, a boolean
		// stored there, and (M73, the walking queries': `passages` set) Keys and Avoid ({string}, CheckPassageKeys),
		// AvoidPassages ({Entity}, at most MaxNavAccessEntries) and Access (an Entity), stored there. Raises for another key, a
		// value of another type, one out of range, and AroundObstacles or a passage key where a query does not take it.
		static NavigationQueryOptions CheckNavigationOptions(ScriptCall& call, int index, bool* aroundObstacles = nullptr, ScriptPassageRequest* passages = nullptr)
		{
			NavigationQueryOptions options;
			if (aroundObstacles != nullptr)
				*aroundObstacles = false;
			if (Lua::IsNoneOrNil(call, index))
				return options;
			if (!lua_istable(call.State, index))
				Lua::RaiseError(call, std::format("argument #{} expected NavigationQueryOptions table, got {}", index, luaL_typename(call.State, index)));
			// The keys this query takes: AroundObstacles is FindPath's only (the W62.2 review, finding 8); M73's passage keys
			// the walking queries' only.
			std::string expected = "MinY";
			if (aroundObstacles != nullptr)
				expected += passages != nullptr ? ", AroundObstacles" : " or AroundObstacles";
			if (passages != nullptr)
				expected += ", Keys, Avoid, AvoidPassages or Access";
			lua_pushnil(call.State);
			while (lua_next(call.State, index) != 0)
			{
				if (lua_type(call.State, -2) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("options has a {} key: expected the NavigationQueryOptions key {}", luaL_typename(call.State, -2), expected));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -2, &length);
				const std::string_view key(text, length);
				if (key == "AroundObstacles" && aroundObstacles == nullptr)
					Lua::RaiseError(call, "options.AroundObstacles is Navigation.FindPath's only: the other queries do not go round obstacles");
				const bool passageKey = key == "Keys" || key == "Avoid" || key == "AvoidPassages" || key == "Access";
				if (passageKey && passages == nullptr)
				{
					Lua::RaiseError(call, std::format("options.{} is a walking query's (FindPath, Raycast, RandomPoint, IsReachable): this query locates a "
													  "point, whatever the passages' state",
											  key));
				}
				if (key != "MinY" && key != "AroundObstacles" && !passageKey)
				{
					const std::string shown = length <= MaxShownNavigationOptionKeyBytes ? std::string(key) : std::format("a key of {} bytes", length);
					Lua::RaiseError(call, std::format("unknown NavigationQueryOptions key '{}': expected {}", shown, expected));
				}
				lua_pop(call.State, 1);
			}
			if (passages != nullptr)
			{
				lua_rawgetfield(call.State, index, "Keys");
				passages->Keys = CheckPassageKeys(call, "Keys");
				lua_pop(call.State, 1);
				lua_rawgetfield(call.State, index, "Avoid");
				passages->Avoid = CheckPassageKeys(call, "Avoid");
				lua_pop(call.State, 1);
				lua_rawgetfield(call.State, index, "AvoidPassages");
				if (!lua_isnil(call.State, -1))
				{
					if (!lua_istable(call.State, -1))
						Lua::RaiseError(call, std::format("options.AvoidPassages expected {{Entity}}, got {}", luaL_typename(call.State, -1)));
					const int count = lua_objlen(call.State, -1);
					if (count < 0 || static_cast<size_t>(count) > MaxNavAccessEntries)
						Lua::RaiseError(call, std::format("options.AvoidPassages holds {} entities; at most {}", count, MaxNavAccessEntries));
					const int table = lua_gettop(call.State);
					for (int slot = 1; slot <= count; ++slot)
					{
						lua_rawgeti(call.State, table, slot);
						passages->AvoidPassages.push_back(Lua::Check<ScriptEntityIdentity>(call, lua_gettop(call.State)).ID);
						lua_pop(call.State, 1);
					}
				}
				lua_pop(call.State, 1);
				lua_rawgetfield(call.State, index, "Access");
				if (!lua_isnil(call.State, -1))
				{
					const ScriptEntityIdentity entity = Lua::Check<ScriptEntityIdentity>(call, lua_gettop(call.State));
					const Status readable = ScriptProxy::ValidateEntityForRead(call.Engine->GetHost(), entity);
					if (!readable)
						Lua::RaiseError(call, readable.error());
					passages->Access = entity.ID;
				}
				lua_pop(call.State, 1);
			}
			if (aroundObstacles != nullptr)
			{
				lua_rawgetfield(call.State, index, "AroundObstacles");
				if (!lua_isnil(call.State, -1))
				{
					if (!lua_isboolean(call.State, -1))
						Lua::RaiseError(call, std::format("options.AroundObstacles expected boolean, got {}", luaL_typename(call.State, -1)));
					*aroundObstacles = lua_toboolean(call.State, -1) != 0;
				}
				lua_pop(call.State, 1);
			}
			lua_rawgetfield(call.State, index, "MinY");
			if (!lua_isnil(call.State, -1))
			{
				if (lua_type(call.State, -1) != LUA_TNUMBER)
					Lua::RaiseError(call, std::format("options.MinY expected number, got {}", luaL_typename(call.State, -1)));
				const double minY = lua_tonumber(call.State, -1);
				if (!std::isfinite(minY) || std::abs(minY) > static_cast<double>(MaxNavigationCoordinate))
					Lua::RaiseError(call, std::format("options.MinY must be finite and within {} metres of the origin", MaxNavigationCoordinate));
				options.MinY = static_cast<float>(minY);
			}
			lua_pop(call.State, 1);
			return options;
		}

		// M73: the access of `request` in `world`: its keys and avoidances, with its Access entity's NavAccess (none without one)
		// added to them.
		static NavigationPassageAccess ResolvePassageAccess(ScriptCall& call, const NavigationWorld& world, const ScriptPassageRequest& request)
		{
			std::vector<std::string> keys = request.Keys;
			std::vector<std::string> avoid = request.Avoid;
			std::vector<UUID> avoidPassages = request.AvoidPassages;
			if (request.Access.has_value())
			{
				const ConstEntity entity = std::as_const(call.Engine->GetHost().GetScene()).FindEntityByID(*request.Access);
				if (const NavAccessComponent* access = entity.IsValid() ? entity.TryGetComponent<NavAccessComponent>() : nullptr)
				{
					keys.insert(keys.end(), access->Keys.begin(), access->Keys.end());
					avoid.insert(avoid.end(), access->Avoid.begin(), access->Avoid.end());
					avoidPassages.insert(avoidPassages.end(), access->AvoidPassages.begin(), access->AvoidPassages.end());
				}
			}
			return world.MakePassageAccess(keys, avoid, avoidPassages);
		}

		static int PushNavigationPoint(ScriptCall& call, const std::optional<glm::vec3>& point)
		{
			if (point.has_value())
				Lua::Push(call, *point);
			else
				Lua::PushNil(call);
			return 1;
		}

		// M62 (decision 3F): the scene's effectively enabled NavObstacles in canonical order as FindPath's obstacles
		// (Scene/NavigationObstacles.h: one on an agent's entity left out).
		static std::vector<NavigationObstacle> CollectScriptObstacles(ScriptCall& call)
		{
			std::vector<NavigationObstacle> obstacles;
			std::vector<NavObstacleFootprint> footprints;
			static_cast<void>(CollectNavObstacles(call.Engine->GetHost().GetScene(), footprints));
			obstacles.reserve(footprints.size());
			for (const NavObstacleFootprint& footprint : footprints)
			{
				obstacles.push_back(NavigationObstacle{ .Shape = footprint.Shape == NavObstacleShape::Box ? NavigationObstacleShape::Box : NavigationObstacleShape::Cylinder,
					.Center = glm::vec2(footprint.Center.x, footprint.Center.z),
					.MinY = footprint.MinY,
					.MaxY = footprint.MaxY,
					.Radius = footprint.Radius,
					.AxisX = footprint.AxisX,
					.AxisZ = footprint.AxisZ,
					.HalfExtents = footprint.HalfExtents });
			}
			return obstacles;
		}

		// FindPath's five values (M62, decision 3F; M73): the corners (nil when no path is found), whether the path reaches the
		// goal, the links it crosses (nil when it crosses none), whether a cap cut it (false when no path is found) and the
		// passages it crosses (nil when none).
		static int ScriptNavigationFindPath(ScriptCall& call)
		{
			const glm::vec3 from = CheckNavigationPosition(call, 1);
			const glm::vec3 to = CheckNavigationPosition(call, 2);
			const std::optional<ScriptNavigationTarget> target = CheckNavigationAgent(call, 3);
			bool aroundObstacles = false;
			ScriptPassageRequest passages;
			NavigationQueryOptions options = CheckNavigationOptions(call, 4, &aroundObstacles, &passages);
			std::optional<NavigationPath> path;
			NavigationPassageAccess access;
			if (target.has_value())
			{
				if (!passages.IsEmpty())
				{
					access = ResolvePassageAccess(call, *target->World, passages);
					options.Access = &access;
				}
				std::vector<NavigationObstacle> obstacles;
				if (aroundObstacles)
				{
					obstacles = CollectScriptObstacles(call);
					options.Obstacles = obstacles;
				}
				path = target->World->FindPath(target->Agent, from, to, MaxScriptNavigationPathCorners, options);
			}
			if (!path.has_value())
			{
				Lua::PushNil(call);
				Lua::Push(call, false);
				Lua::PushNil(call);
				Lua::Push(call, false);
				Lua::PushNil(call);
				return 5;
			}
			lua_createtable(call.State, static_cast<int>(path->Corners.size()), 0);
			int slot = 1;
			for (const glm::vec3& corner : path->Corners)
			{
				Lua::Push(call, corner);
				lua_rawseti(call.State, -2, slot++);
			}
			Lua::Push(call, path->Complete);
			if (path->Crossings.empty())
			{
				Lua::PushNil(call);
			}
			else
			{
				// The links crossed, each {Corner, Link, Kind}: corners[Corner] starts it, corners[Corner + 1] ends it.
				lua_createtable(call.State, static_cast<int>(path->Crossings.size()), 0);
				int crossing = 1;
				for (const NavigationLinkCrossing& crossed : path->Crossings)
				{
					const NavMeshLink& link = target->World->GetLink(crossed.Link);
					lua_createtable(call.State, 0, 3);
					Lua::Push(call, static_cast<double>(crossed.Corner + 1));
					lua_setfield(call.State, -2, "Corner");
					Lua::Push(call, ScriptEntityIdentity{ link.Entity, call.Engine->GetHost().GetSceneGeneration() });
					lua_setfield(call.State, -2, "Link");
					Lua::Push(call, link.Kind);
					lua_setfield(call.State, -2, "Kind");
					lua_rawseti(call.State, -2, crossing++);
				}
			}
			Lua::Push(call, path->Cut);
			if (path->Passages.empty())
			{
				Lua::PushNil(call);
				return 5;
			}
			// M73: the passages crossed, each {Corner, Passage, Key, Open}: corners[Corner] is the last corner before the path
			// enters it.
			lua_createtable(call.State, static_cast<int>(path->Passages.size()), 0);
			int crossing = 1;
			for (const NavigationPassageCrossing& crossed : path->Passages)
			{
				lua_createtable(call.State, 0, 4);
				Lua::Push(call, static_cast<double>(crossed.Corner + 1));
				lua_setfield(call.State, -2, "Corner");
				Lua::Push(call, ScriptEntityIdentity{ target->World->GetPassage(crossed.Passage).Entity, call.Engine->GetHost().GetSceneGeneration() });
				lua_setfield(call.State, -2, "Passage");
				Lua::PushString(call, target->World->GetPassageKey(crossed.Passage));
				lua_setfield(call.State, -2, "Key");
				Lua::Push(call, crossed.Open);
				lua_setfield(call.State, -2, "Open");
				lua_rawseti(call.State, -2, crossing++);
			}
			return 5;
		}

		static int ScriptNavigationClosestPoint(ScriptCall& call)
		{
			const glm::vec3 position = CheckNavigationPosition(call, 1);
			const float maxDistance = CheckNavigationDistance(call, 2, NavigationEndpointSearchDistance);
			const std::optional<ScriptNavigationTarget> target = CheckNavigationAgent(call, 3);
			const NavigationQueryOptions options = CheckNavigationOptions(call, 4);
			if (!target.has_value())
				return PushNavigationPoint(call, std::nullopt);
			return PushNavigationPoint(call, target->World->FindClosestPoint(target->Agent, position, maxDistance, options));
		}

		static int ScriptNavigationRaycast(ScriptCall& call)
		{
			const glm::vec3 from = CheckNavigationPosition(call, 1);
			const glm::vec3 to = CheckNavigationPosition(call, 2);
			const std::optional<ScriptNavigationTarget> target = CheckNavigationAgent(call, 3);
			ScriptPassageRequest passages;
			NavigationQueryOptions options = CheckNavigationOptions(call, 4, nullptr, &passages);
			std::optional<NavigationRaycast> ray;
			NavigationPassageAccess access;
			if (target.has_value())
			{
				if (!passages.IsEmpty())
				{
					access = ResolvePassageAccess(call, *target->World, passages);
					options.Access = &access;
				}
				ray = target->World->Raycast(target->Agent, from, to, options);
			}
			if (!ray.has_value())
			{
				Lua::PushNil(call);
				return 1;
			}
			lua_createtable(call.State, 0, 4);
			Lua::Push(call, ray->Clear);
			lua_setfield(call.State, -2, "Clear");
			Lua::Push(call, ray->Point);
			lua_setfield(call.State, -2, "Point");
			Lua::Push(call, ray->Normal);
			lua_setfield(call.State, -2, "Normal");
			Lua::Push(call, ray->Fraction);
			lua_setfield(call.State, -2, "Fraction");
			return 1;
		}

		static int ScriptNavigationRandomPoint(ScriptCall& call)
		{
			std::optional<glm::vec3> center;
			float radius = 0.0f;
			if (!Lua::IsNoneOrNil(call, 1))
			{
				center = CheckNavigationPosition(call, 1);
				if (Lua::IsNoneOrNil(call, 2))
					Lua::RaiseError(call, "a center needs a radius (argument #2)");
				radius = CheckNavigationDistance(call, 2, 0.0f);
			}
			else if (!Lua::IsNoneOrNil(call, 2))
			{
				Lua::RaiseError(call, "a radius needs a center (argument #1)");
			}
			const std::optional<ScriptNavigationTarget> target = CheckNavigationAgent(call, 3);
			Random* random = Lua::IsNoneOrNil(call, 4) ? nullptr : &Lua::CheckRandomStorage(call, 4);
			ScriptPassageRequest passages;
			NavigationQueryOptions options = CheckNavigationOptions(call, 5, nullptr, &passages);
			if (!target.has_value())
				return PushNavigationPoint(call, std::nullopt);
			// M73: the spread round a center walks, so it takes the access; a draw anywhere locates and ignores it.
			NavigationPassageAccess access;
			if (!passages.IsEmpty())
			{
				access = ResolvePassageAccess(call, *target->World, passages);
				options.Access = &access;
			}
			if (random == nullptr)
			{
				// The session's stream, a shared random write (as Random.Number).
				const Status permission = call.PrepareHostMutation();
				if (!permission)
					return Lua::RaiseError(call, permission.error());
				random = &call.Engine->GetHost().GetRandom();
			}
			if (center.has_value())
				return PushNavigationPoint(call, target->World->FindRandomPointAround(target->Agent, *center, radius, *random, options));
			return PushNavigationPoint(call, target->World->FindRandomPoint(target->Agent, *random, options));
		}

		// Navigation.GetAgentTypes (M51): the mesh's agent types in order, each {Name, Radius, Height, MaxSlope, MaxStep}; an
		// empty table without a mesh.
		static int ScriptNavigationGetAgentTypes(ScriptCall& call)
		{
			NavigationWorld* world = call.Engine->GetHost().GetNavigation();
			const size_t count = world == nullptr ? 0 : world->GetAgentCount();
			lua_createtable(call.State, static_cast<int>(count), 0);
			for (size_t agent = 0; agent < count; ++agent)
			{
				const NavigationAgentType& type = world->GetAgentType(agent);
				lua_createtable(call.State, 0, 5);
				Lua::Push(call, type.Name);
				lua_setfield(call.State, -2, "Name");
				Lua::Push(call, static_cast<double>(type.Radius));
				lua_setfield(call.State, -2, "Radius");
				Lua::Push(call, static_cast<double>(type.Height));
				lua_setfield(call.State, -2, "Height");
				Lua::Push(call, static_cast<double>(type.MaxSlope));
				lua_setfield(call.State, -2, "MaxSlope");
				Lua::Push(call, static_cast<double>(type.MaxStep));
				lua_setfield(call.State, -2, "MaxStep");
				lua_rawseti(call.State, -2, static_cast<int>(agent + 1));
			}
			return 1;
		}

		// Navigation.IsReachable (M73, decision 3F): whether the agent type walks from from's point on the mesh to to's under
		// the options' passages; nil when either end is more than 2 m from the mesh or there is no mesh.
		static int ScriptNavigationIsReachable(ScriptCall& call)
		{
			const glm::vec3 from = CheckNavigationPosition(call, 1);
			const glm::vec3 to = CheckNavigationPosition(call, 2);
			const std::optional<ScriptNavigationTarget> target = CheckNavigationAgent(call, 3);
			ScriptPassageRequest passages;
			NavigationQueryOptions options = CheckNavigationOptions(call, 4, nullptr, &passages);
			if (!target.has_value())
			{
				Lua::PushNil(call);
				return 1;
			}
			NavigationPassageAccess access;
			if (!passages.IsEmpty())
			{
				access = ResolvePassageAccess(call, *target->World, passages);
				options.Access = &access;
			}
			const std::optional<bool> reachable = target->World->IsReachable(target->Agent, from, to, options);
			if (reachable.has_value())
				Lua::Push(call, *reachable);
			else
				Lua::PushNil(call);
			return 1;
		}

		// Navigation.IsPassageOpen (M73, decision 3F): the passage's synced open state; nil for an entity the session's mesh has
		// no passage of, or without a mesh.
		static int ScriptNavigationIsPassageOpen(ScriptCall& call)
		{
			const ScriptEntityIdentity passage = Lua::Check<ScriptEntityIdentity>(call, 1);
			const NavigationWorld* world = call.Engine->GetHost().GetNavigation();
			const std::optional<size_t> entry = world != nullptr ? world->FindPassage(passage.ID) : std::nullopt;
			if (!entry.has_value())
			{
				Lua::PushNil(call);
				return 1;
			}
			Lua::Push(call, world->IsPassageOpen(*entry));
			return 1;
		}

	}

	namespace ScriptBindings {

		Status RegisterNavigation(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			ENGINE_TRY(api.RegisterAlias("NavigationRaycast", "{Clear: boolean, Point: vector, Normal: vector, Fraction: number}",
				"A walk along the navigation surface: Clear when nothing blocks it, Point where it ends on the surface, the blocking edge's horizontal Normal "
				"(pointing back along the walk; zero when Clear) and the Fraction of the way it got in XZ."));
			ENGINE_TRY(api.RegisterAlias("NavigationQueryOptions",
				"{MinY: number?, AroundObstacles: boolean?, Keys: {string}?, Avoid: {string}?, AvoidPassages: {Entity}?, Access: Entity?}",
				"A navigation query's options: MinY leaves out every polygon of the surface that dips below it (a tide's water line), so nothing the query "
				"returns lies below it. AroundObstacles, FindPath's only (the other queries refuse it), routes the path round the scene's NavObstacles "
				"where the way round is walkable (a parked vehicle in the open), also from a start or to a goal right beside one; an obstacle that closes "
				"the only way, or one the start or the goal lies in, leaves the path across it (mark a lane it may block with a ClosedByObstacles "
				"NavPassage). The walking queries' passage keys (FindPath, Raycast, RandomPoint's spread, IsReachable; ClosestPoint refuses them): Keys "
				"pass the closed NavPassages holding one of them, Avoid keeps out of the NavPassages holding one of them and AvoidPassages out of those "
				"NavPassages, open or not (each at most 32 entries, keys of 1 to 32 bytes), and Access adds that entity's NavAccess to them."));
			ENGINE_TRY(api.RegisterAlias("NavigationPassageCrossing", "{Corner: number, Passage: Entity, Key: string, Open: boolean}",
				"A NavPassage a path crosses: corners[Corner] is the last corner before the path enters it, Passage its entity, Key its key and Open "
				"whether it was open when the path was found (a closed one is crossed with its key). Re-plan in OnNavPassageChanged when one changes."));
			ENGINE_TRY(api.RegisterAlias("NavigationLinkCrossing", "{Corner: number, Link: Entity, Kind: string}",
				"An off-mesh link a path crosses: corners[Corner] is where it starts and corners[Corner + 1] where it ends, Link the NavLink's entity and Kind "
				"its Kind (Jump, Leap, Drop), so the script plays the leap. A link of a world's SubScene island, which the world's bake joins, names the id "
				"its placement under the anchor gives it, an entity that exists only while the island is loaded."));
			ENGINE_TRY(api.RegisterAlias("NavigationAgentType", "{Name: string, Radius: number, Height: number, MaxSlope: number, MaxStep: number}",
				"An agent type of the scene's navigation mesh as it was baked: its name, clearance, headroom, steepest slope (degrees) and highest step, in metres."));
			api.Module("Navigation", "Queries of the play session's baked navigation mesh (the scene's Navigation component), deterministic and usable in every callback.")
				.Function("FindPath", Utils::ScriptNavigationFindPath,
					"(from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> ({vector}?, boolean, {NavigationLinkCrossing}?, boolean, "
					"{NavigationPassageCrossing}?)",
					"Five values: the path's corners (at most 256) from from's point on the mesh to to's, whether it reaches to, the off-mesh links it crosses "
					"(nil when none), whether a cap cut it and the NavPassages it crosses (nil when none). A closed passage is a wall but to the options' keys; "
					"the ends are found whatever the passages' state, so a goal behind a closed one is unreachable (false, not cut; ask IsReachable first, "
					"which costs no search). An unreachable goal gives the partial path to the closest reachable point, not cut. The search "
					"visits the polygons of a tiled mesh's agent type it can reach (at most 65,535; 8,192 on a single-tile mesh baked before 0.10.0) and keeps "
					"a corridor of at most 4,096: a search that runs out ends at the polygon it reached nearest the goal, a longer corridor where it is cut, "
					"and a path at 256 corners; each reports that it does not reach to and that it was cut, so plan on from the path's end. With "
					"AroundObstacles the path goes round the scene's NavObstacles. nil, false, nil, false and nil when either end is more than 2 m from the "
					"mesh or the scene has no mesh. agent names an agent type of the Navigation component (default: its first).",
					read)
				.Function("ClosestPoint", Utils::ScriptNavigationClosestPoint,
					"(position: vector, maxDistance: number?, agent: string?, options: NavigationQueryOptions?) -> vector?",
					"The point of the agent type's surface nearest to position within maxDistance metres (default 2, at most 10,000), or nil; whatever the "
					"NavPassages' state (it refuses the passage keys).",
					read)
				.Function("Raycast", Utils::ScriptNavigationRaycast, "(from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> NavigationRaycast?",
					"A straight walk along the surface from from's point on the mesh toward to's XZ: whether it is clear, where it stops and the blocking edge's normal; "
					"nil when from is more than 2 m from the mesh.",
					read)
				.Function("RandomPoint", Utils::ScriptNavigationRandomPoint,
					"(center: vector?, radius: number?, agent: string?, generator: RandomGenerator?, options: NavigationQueryOptions?) -> vector?",
					"A random point of the surface, uniform over its area: anywhere, or within radius metres (in XZ) of center on polygons reachable from it by "
					"walking, never across an off-mesh link. Draws from generator, or from the session's Random stream when omitted; nil, without a draw, when "
					"there is no area to draw from.")
				.Function("GetAgentTypes", Utils::ScriptNavigationGetAgentTypes, "() -> {NavigationAgentType}",
					"The agent types of the scene's navigation mesh in its order, each as it was baked; empty when the scene has no mesh.", read)
				.Function("IsReachable", Utils::ScriptNavigationIsReachable, "(from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> boolean?",
					"Whether the agent type can walk from from's point on the mesh to to's under the NavPassages' state and the options' keys, without a "
					"search (a walk of the mesh's reachability graph): a beat's precondition before FindPath. It agrees with FindPath's second value "
					"wherever no cap cuts the search. nil when either end is more than 2 m from the mesh or the scene has no mesh.",
					read)
				.Function("IsPassageOpen", Utils::ScriptNavigationIsPassageOpen, "(passage: Entity) -> boolean?",
					"Whether a NavPassage is open as the paths and the crowd see it: its Open, unless a Box NavObstacle covers a ClosedByObstacles "
					"passage, as the last NavigationAgents phase synced it (a write reaches it at the next fixed step's). nil for an entity the scene's "
					"mesh has no passage of.",
					read);
			return {};
		}

	}

}
