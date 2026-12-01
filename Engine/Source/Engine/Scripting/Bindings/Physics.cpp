#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scripting/Private/ScriptSurfaceInfo.h"
#include "Engine/Scripting/ScriptEngine.h"

#include <cmath>
#include <optional>
#include <vector>

namespace Engine {

	namespace Utils {

		static PhysicsSystem& ScriptPhysics(ScriptCall& call)
		{
			auto* physics = call.Engine->GetHost().GetPhysics();
			if (!physics)
				Lua::RaiseError(call, "physics is unavailable");
			return *physics;
		}
		static PhysicsLayerMask QueryMask(ScriptCall& call, int index)
		{
			return Lua::IsNoneOrNil(call, index) ? AllPhysicsLayers : Lua::Check<uint32_t>(call, index);
		}
		static void QueryEntity(ScriptCall& call, UUID id)
		{
			Lua::Push(call, ScriptEntityIdentity{ id, call.Engine->GetHost().GetSceneGeneration() });
		}
		static void QueryHit(ScriptCall& call, const PhysicsRaycastHit& hit)
		{
			lua_createtable(call.State, 0, 5);
			QueryEntity(call, hit.Entity);
			lua_setfield(call.State, -2, "Entity");
			QueryEntity(call, hit.Body);
			lua_setfield(call.State, -2, "Body");
			Lua::Push(call, hit.Point);
			lua_setfield(call.State, -2, "Point");
			Lua::Push(call, hit.Normal);
			lua_setfield(call.State, -2, "Normal");
			Lua::Push(call, hit.Distance);
			lua_setfield(call.State, -2, "Distance");
		}
		template<bool All>
		static int PhysicsRaycast(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			const auto origin = Lua::Check<glm::vec3>(call, 1);
			const auto direction = Lua::Check<glm::vec3>(call, 2);
			const float distance = Lua::Check<float>(call, 3);
			const auto mask = QueryMask(call, 4);
			if constexpr (All)
			{
				auto hits = physics.RaycastAll(origin, direction, distance, mask);
				if (!hits)
					return Lua::RaiseError(call, hits.error());
				lua_newtable(call.State);
				int i = 1;
				for (const auto& hit : *hits)
				{
					QueryHit(call, hit);
					lua_rawseti(call.State, -2, i++);
				}
			}
			else
			{
				auto hit = physics.Raycast(origin, direction, distance, mask);
				if (!hit)
					return Lua::RaiseError(call, hit.error());
				if (*hit)
					QueryHit(call, **hit);
				else
					Lua::PushNil(call);
			}
			return 1;
		}
		static int PhysicsSphereCast(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			const auto origin = Lua::Check<glm::vec3>(call, 1);
			const float radius = Lua::Check<float>(call, 2);
			const auto direction = Lua::Check<glm::vec3>(call, 3);
			const float distance = Lua::Check<float>(call, 4);
			const auto mask = QueryMask(call, 5);
			auto hit = physics.SphereCast(origin, radius, direction, distance, mask);
			if (!hit)
				return Lua::RaiseError(call, hit.error());
			if (*hit)
				QueryHit(call, **hit);
			else
				Lua::PushNil(call);
			return 1;
		}
		static int PushOverlap(ScriptCall& call, Result<std::vector<PhysicsOverlapHit>> hits)
		{
			if (!hits)
				return Lua::RaiseError(call, hits.error());
			lua_newtable(call.State);
			int i = 1;
			for (const auto& hit : *hits)
			{
				QueryEntity(call, hit.Entity);
				lua_rawseti(call.State, -2, i++);
			}
			return 1;
		}
		static int PhysicsOverlapSphere(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			const auto center = Lua::Check<glm::vec3>(call, 1);
			const auto radius = Lua::Check<float>(call, 2);
			const auto mask = QueryMask(call, 3);
			return PushOverlap(call, physics.OverlapSphere(center, radius, mask));
		}
		// A query's optional rotation at `index` (identity when absent), normalized in double precision; a zero or non-finite
		// one stays not finite, which the query refuses.
		static glm::quat QueryRotation(ScriptCall& call, int index)
		{
			const glm::quat input = Lua::IsNoneOrNil(call, index) ? glm::quat(1, 0, 0, 0) : Lua::Check<glm::quat>(call, index);
			const glm::dquat rotation{ static_cast<double>(input.w), static_cast<double>(input.x), static_cast<double>(input.y), static_cast<double>(input.z) };
			const auto unit = rotation / std::sqrt(glm::dot(rotation, rotation));
			return glm::quat{ static_cast<float>(unit.w), static_cast<float>(unit.x), static_cast<float>(unit.y), static_cast<float>(unit.z) };
		}
		static int PhysicsOverlapBox(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			const auto center = Lua::Check<glm::vec3>(call, 1);
			const auto halfExtents = Lua::Check<glm::vec3>(call, 2);
			const glm::quat rotation = QueryRotation(call, 3);
			const auto mask = QueryMask(call, 4);
			return PushOverlap(call, physics.OverlapBox(center, halfExtents, rotation, mask));
		}
		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3D): a CharacterController's capsule standing on its base.
		static int PhysicsOverlapCapsule(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			const auto base = Lua::Check<glm::vec3>(call, 1);
			const float height = Lua::Check<float>(call, 2);
			const float radius = Lua::Check<float>(call, 3);
			const glm::quat rotation = QueryRotation(call, 4);
			const auto mask = QueryMask(call, 5);
			return PushOverlap(call, physics.OverlapCapsule(base, height, radius, rotation, mask));
		}
		template<bool Collider>
		static int PhysicsBounds(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			const auto entity = Lua::Check<ScriptEntityIdentity>(call, 1);
			const auto valid = ScriptProxy::ValidateEntity(call.Engine->GetHost(), entity);
			if (!valid)
				return Lua::RaiseError(call, valid.error());
			const auto bounds = Collider ? physics.GetColliderBounds(entity.ID) : physics.GetBodyBounds(entity.ID);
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
		// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 5): the values contacts with a collider use, or nil; nil for
		// nil, so Physics.GetSurface(controller:GetGroundCollider()) reads a character's footing in the air too (the W36.1
		// review's finding 2). M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3I): an optional world point names
		// a terrain cell's surface, its Layer 1-based (nil off a terrain cell) and its Name (nil when the layer names none).
		static int PhysicsGetSurface(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			if (Lua::IsNoneOrNil(call, 1))
			{
				Lua::PushNil(call);
				return 1;
			}
			const auto entity = Lua::Check<ScriptEntityIdentity>(call, 1);
			std::optional<glm::vec3> point;
			if (!Lua::IsNoneOrNil(call, 2))
			{
				point = Lua::Check<glm::vec3>(call, 2);
				if (!std::isfinite(point->x) || !std::isfinite(point->y) || !std::isfinite(point->z))
					return Lua::RaiseError(call, "Physics.GetSurface's point must be finite");
			}
			const auto valid = ScriptProxy::ValidateEntity(call.Engine->GetHost(), entity);
			if (!valid)
				return Lua::RaiseError(call, valid.error());
			Detail::PushSurfaceInfo(call, physics.GetSurface(entity.ID, point));
			return 1;
		}
		static int PhysicsGravity(ScriptCall& call)
		{
			Lua::Push(call, ScriptPhysics(call).GetGravity());
			return 1;
		}
		static int PhysicsSetGravity(ScriptCall& call)
		{
			auto& physics = ScriptPhysics(call);
			const auto gravity = Lua::Check<glm::vec3>(call, 1);
			if (glm::any(glm::greaterThan(glm::abs(gravity), glm::vec3(MaxPhysicsGravity))))
				return Lua::RaiseError(call, "gravity exceeds the physics range");
			auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			auto status = physics.SetGravity(gravity);
			if (!status)
				return Lua::RaiseError(call, status.error());
			return 0;
		}
		static int PhysicsMask(ScriptCall& call)
		{
			std::vector<std::string> names;
			const int count = Lua::GetArgumentCount(call);
			names.reserve(static_cast<size_t>(count));
			for (int i = 1; i <= count; ++i)
				names.push_back(Lua::Check<std::string>(call, i));
			std::vector<std::string_view> views;
			views.reserve(names.size());
			for (const auto& name : names)
				views.emplace_back(name);
			auto mask = ScriptPhysics(call).MakeLayerMask(views);
			if (!mask)
				return Lua::RaiseError(call, mask.error());
			Lua::Push(call, *mask);
			return 1;
		}

	}

	namespace Detail {

		void PushSurfaceInfo(ScriptCall& call, const std::optional<PhysicsSurfaceInfo>& surface)
		{
			if (!surface.has_value())
			{
				Lua::PushNil(call);
				return;
			}
			lua_createtable(call.State, 0, 5);
			Lua::Push(call, surface->Friction);
			lua_setfield(call.State, -2, "Friction");
			Lua::Push(call, surface->Restitution);
			lua_setfield(call.State, -2, "Restitution");
			Lua::Push(call, surface->SurfaceVelocity);
			lua_setfield(call.State, -2, "SurfaceVelocity");
			// M54: the terrain cell's layer, 1-based as Animator layers, and its Surface name; nil fields are left out.
			if (surface->Layer >= 0)
			{
				Lua::Push(call, static_cast<double>(surface->Layer) + 1.0);
				lua_setfield(call.State, -2, "Layer");
			}
			if (!surface->Name.empty())
			{
				Lua::Push(call, surface->Name);
				lua_setfield(call.State, -2, "Name");
			}
		}

	}

	namespace ScriptBindings {

		Status RegisterPhysics(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			ENGINE_TRY(api.RegisterAlias("RaycastHit", "{Entity: Entity, Body: Entity, Point: vector, Normal: vector, Distance: number}", "A query hit distinguishes the collider entity from its body owner."));
			ENGINE_TRY(api.RegisterAlias("SurfaceInfo", "{Friction: number, Restitution: number, SurfaceVelocity: vector, Layer: number?, Name: string?}",
				"The values contacts with a collider use: its ColliderSurface's friction and restitution and its surface velocity in world space (m/s), or "
				"its body's friction and restitution with no velocity. On a terrain cell, Layer is the cell's terrain layer (1-based) and Name that "
				"layer's Surface, whose Friction and Restitution then apply with no velocity; both are nil elsewhere, and Name for a layer without one."));
			api.Module("Physics", "Queries and gravity for the active scene's physics system.")
				.Function("Raycast", Utils::PhysicsRaycast<false>, "(origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?", "Closest hit, including sensors; normalize direction and reject invalid finite ranges.", read)
				.Function("RaycastAll", Utils::PhysicsRaycast<true>, "(origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> {RaycastHit}", "All hits sorted by distance then collider UUID.", read)
				.Function("SphereCast", Utils::PhysicsSphereCast, "(origin: vector, radius: number, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?", "Closest swept sphere hit; radius obeys collider size bounds.", read)
				.Function("OverlapSphere", Utils::PhysicsOverlapSphere, "(center: vector, radius: number, layerMask: number?) -> {Entity}", "Unique overlapping collider entities sorted by UUID.", read)
				.Function("OverlapBox", Utils::PhysicsOverlapBox, "(center: vector, halfExtents: vector, rotation: Quat?, layerMask: number?) -> {Entity}", "Unique overlapping collider entities sorted by UUID; default identity rotation.", read)
				.Function("OverlapCapsule", Utils::PhysicsOverlapCapsule, "(base: vector, height: number, radius: number, rotation: Quat?, layerMask: number?) -> {Entity}",
					"Unique overlapping collider entities sorted by UUID, of a capsule standing on base along the rotation's up axis (default identity), "
					"height its total height and radius its radius, as a CharacterController's.",
					read)
				.Function("GetBodyBounds", Utils::PhysicsBounds<false>, "(entity: Entity) -> (vector?, vector?)", "World AABB of the body's complete compound, or nil if no body is owned.", read)
				.Function("GetColliderBounds", Utils::PhysicsBounds<true>, "(entity: Entity) -> (vector?, vector?)", "World AABB of this entity's collider sub-shapes, or nil if absent.", read)
				.Function("GetSurface", Utils::PhysicsGetSurface, "(collider: Entity?, point: vector?) -> SurfaceInfo?",
					"The friction, restitution and world-space surface velocity contacts with the entity's solid colliders use (of the velocity, its "
					"part along the surface alone), as its ColliderSurface holds them now (a write reaches contacts at the next physics step), or "
					"its body's material with no velocity; nil for nil, for a "
					"disabled entity and for one without a solid collider in a body (a character's capsule, triggers alone); a destroyed entity is an "
					"error. Physics.GetSurface(controller:GetGroundCollider()) reads what a character stands on, nil while it is in the air. With a "
					"world point on a TerrainCollider's entity (a hit's Point), the surface of the terrain cell under it, with its Layer and Name; nil "
					"over a hole or off the terrain.",
					read)
				.Function("GetGravity", Utils::PhysicsGravity, "() -> vector", "Current world gravity.", read)
				.Function("SetGravity", Utils::PhysicsSetGravity, "(gravity: vector) -> ()", "Set finite gravity within physics bounds for the session.")
				.Function("LayerMask", Utils::PhysicsMask, "(...string) -> number", "Combine named project layers; omitted query masks include every layer.", read);
			return {};
		}

	}
}
