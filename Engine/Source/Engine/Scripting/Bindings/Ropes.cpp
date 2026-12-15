#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <cstdint>
#include <optional>
#include <string_view>

// The Rope proxy's methods (M70, Docs/Decisions/0094-m70-ropes.md decision 3I; Architecture §9.14, §11.5): GetTension,
// GetPathLength, GetWinchSpeed, GetStartPosition, GetEndPosition, GetStartVelocity, GetEndVelocity, GetStartForce, GetEndForce,
// IsTouching, GetContacts and GetPoints, reads of the play session's rope (PhysicsSystem::GetRopeInfo) as the last physics step
// left it, usable in every callback, the fixed step's included, and the RopeContact alias. Every field (the winch's among them)
// is read and written through the generic proxy; a write takes effect at the next physics pre-step (§9.2, §9.14). The brief's
// "current length" is the Length field (the winch's) and GetPathLength (the path the load hangs on).

namespace Engine {

	namespace Utils {

		// Which reading a Rope method returns.
		enum class RopeReading : uint8_t
		{
			Tension,
			PathLength,
			WinchSpeed,
			StartPosition,
			EndPosition,
			StartVelocity,
			EndVelocity,
			StartForce,
			EndForce,
			Touching,
			Contacts,
			Points
		};

		// The report of the rope in force of the receiver, a Rope proxy of a live entity (a read of the physics system's state,
		// refused for an entity pending destruction as RigidBody's are). Errors: the receiver's; "physics is unavailable" without
		// the session's physics (an edit evaluation); "entity has no rope in force" for a rope that is refused, disabled or not
		// yet created.
		static PhysicsRopeReport ReadRopeReport(ScriptCall& call)
		{
			const auto proxy = Lua::Check<ScriptProxyIdentity>(call, 1);
			IScriptHost& host = call.Engine->GetHost();
			if (const Status valid = ScriptProxy::ValidateComponent(host, proxy); !valid)
				Lua::RaiseError(call, valid.error());
			if (host.GetTypes().GetComponents()[proxy.ComponentTypeIndex]->GetName() != "Rope")
				Lua::RaiseError(call, "wrong component receiver");
			const PhysicsSystem* physics = host.GetPhysics();
			if (physics == nullptr)
				Lua::RaiseError(call, "physics is unavailable");
			std::optional<PhysicsRopeReport> report = physics->GetRopeInfo(proxy.Entity.ID);
			if (!report.has_value() || !report->Created)
				Lua::RaiseError(call, "entity has no rope in force");
			return std::move(*report);
		}

		// Pushes `contact` as a RopeContact table {Point, Normal, Entity, Distance, Wrap}; Entity is left out (nil) when it is
		// gone.
		static void PushRopeContact(ScriptCall& call, const PhysicsRopeContactReport& contact)
		{
			lua_createtable(call.State, 0, 5);
			Lua::Push(call, contact.Point);
			lua_setfield(call.State, -2, "Point");
			Lua::Push(call, contact.Normal);
			lua_setfield(call.State, -2, "Normal");
			if (contact.Entity.IsValid())
			{
				Lua::Push(call, ScriptEntityIdentity{ contact.Entity, call.Engine->GetHost().GetSceneGeneration() });
				lua_setfield(call.State, -2, "Entity");
			}
			Lua::Push(call, contact.Distance);
			lua_setfield(call.State, -2, "Distance");
			Lua::Push(call, contact.Wrap);
			lua_setfield(call.State, -2, "Wrap");
		}

		template<RopeReading Reading>
		static int RopeRead(ScriptCall& call)
		{
			const PhysicsRopeReport report = ReadRopeReport(call);
			switch (Reading)
			{
				case RopeReading::Tension:       Lua::Push(call, report.Tension); break;
				case RopeReading::PathLength:    Lua::Push(call, report.PathLength); break;
				case RopeReading::WinchSpeed:    Lua::Push(call, report.WinchSpeed); break;
				case RopeReading::StartPosition: Lua::Push(call, report.Start.Position); break;
				case RopeReading::EndPosition:   Lua::Push(call, report.End.Position); break;
				case RopeReading::StartVelocity: Lua::Push(call, report.Start.Velocity); break;
				case RopeReading::EndVelocity:   Lua::Push(call, report.End.Velocity); break;
				case RopeReading::StartForce:    Lua::Push(call, report.Start.Force); break;
				case RopeReading::EndForce:      Lua::Push(call, report.End.Force); break;
				case RopeReading::Touching:      Lua::Push(call, !report.Contacts.empty()); break;
				case RopeReading::Contacts:
				{
					lua_createtable(call.State, static_cast<int>(report.Contacts.size()), 0);
					int index = 1;
					for (const PhysicsRopeContactReport& contact : report.Contacts)
					{
						PushRopeContact(call, contact);
						lua_rawseti(call.State, -2, index++);
					}
					break;
				}
				case RopeReading::Points:
				{
					lua_createtable(call.State, static_cast<int>(report.Points.size()), 0);
					int index = 1;
					for (const glm::vec3& point : report.Points)
					{
						Lua::Push(call, point);
						lua_rawseti(call.State, -2, index++);
					}
					break;
				}
			}
			return 1;
		}

	}

	namespace ScriptBindings {

		Status RegisterRopes(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			ENGINE_TRY(api.RegisterAlias("RopeContact", "{Point: vector, Normal: vector, Entity: Entity?, Distance: number, Wrap: boolean}",
				"Where a rope's cable touches a collider or another rope after the last physics step: the world point, the surface's normal "
				"(toward the cable), the collider's entity or the other rope's (nil when it is disabled or destroyed), the distance along the "
				"cable from its start in metres, and whether the taut cable wraps round it there, carrying its load along the wrapped path."));
			api.Type("Rope")
				.Method("GetTension", Utils::RopeRead<Utils::RopeReading::Tension>, "(self: Rope) -> number",
					"The tension at the rope's start after the last physics step, in newtons: the load's pull along the cable and the cable's own "
					"weight (what a hoist's drum feels, and what WinchMaxForce compares); 0 while the rope is slack or its end hangs free.",
					read)
				.Method("GetPathLength", Utils::RopeRead<Utils::RopeReading::PathLength>, "(self: Rope) -> number",
					"The length of the path the load hangs on after the last physics step, in metres, along its wraps (the stretched length of a "
					"taut rope); the cable's length while the end hangs free. Length is the unstretched length the winch sets.",
					read)
				.Method("GetWinchSpeed", Utils::RopeRead<Utils::RopeReading::WinchSpeed>, "(self: Rope) -> number",
					"The winch's speed after the last physics step, in metres per second (positive paying out): it ramps toward WinchSpeed and is "
					"0 at a stop or while stalled.",
					read)
				.Method("GetStartPosition", Utils::RopeRead<Utils::RopeReading::StartPosition>, "(self: Rope) -> vector",
					"The rope's start in world space after the last physics step (the sheave on its body).", read)
				.Method("GetEndPosition", Utils::RopeRead<Utils::RopeReading::EndPosition>, "(self: Rope) -> vector",
					"The rope's end in world space after the last physics step: the hook on ConnectedBody, the world point, or the free end.", read)
				.Method("GetStartVelocity", Utils::RopeRead<Utils::RopeReading::StartVelocity>, "(self: Rope) -> vector",
					"The velocity of the rope's start in metres per second after the last physics step.", read)
				.Method("GetEndVelocity", Utils::RopeRead<Utils::RopeReading::EndVelocity>, "(self: Rope) -> vector",
					"The velocity of the rope's end in metres per second after the last physics step.", read)
				.Method("GetStartForce", Utils::RopeRead<Utils::RopeReading::StartForce>, "(self: Rope) -> vector",
					"The force the rope pulls its start's body with after the last physics step, in newtons (world space): the load's pull and the "
					"cable's weight and drag.",
					read)
				.Method("GetEndForce", Utils::RopeRead<Utils::RopeReading::EndForce>, "(self: Rope) -> vector",
					"The force the rope pulls its end's body with after the last physics step, in newtons (world space).", read)
				.Method("IsTouching", Utils::RopeRead<Utils::RopeReading::Touching>, "(self: Rope) -> boolean",
					"Whether the cable touched a collider or another rope in the last physics step.", read)
				.Method("GetContacts", Utils::RopeRead<Utils::RopeReading::Contacts>, "(self: Rope) -> {RopeContact}",
					"Where the cable touched colliders and other ropes in the last physics step, from its start to its end.", read)
				.Method("GetPoints", Utils::RopeRead<Utils::RopeReading::Points>, "(self: Rope) -> {vector}",
					"The cable's points in world space after the last physics step, from its start to its end.", read);
			return {};
		}

	}

}
