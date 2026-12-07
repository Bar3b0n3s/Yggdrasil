#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TrailSystem.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <format>
#include <string_view>

// The DecalSet and Trail proxies' methods (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3I): DecalSet:Place,
// Clear and GetCount, which write and read a set's runtime ring (Scene/DecalSets.h), and Trail:Clear and GetPointCount, which
// write and read a trail's runtime points (Scene/TrailSystem.h). Both are presentation: no simulated state changes, so neither
// the scene's revision nor the state hash moves and no external mutation is reported. Place and the two Clears still count as
// writes, so a read-only evaluation (an edit scene's) refuses them and edit scenes never hold placements or points.
// DecalSet:GetCount reads the ring at the world's time (Time.GetTime), which a fixed step sees as the frame phase does, so it
// is readable in any callback; Trail:GetPointCount reads what the frame phase recorded and raises in a fixed-step callback, as
// ParticleEmitter:GetParticleCount does.

namespace Engine {

	namespace Utils {

		// The receiver of a decal-set or trail method: the named component on a live entity (ValidateComponent refuses one
		// pending destruction), or for a read one that is still readable (ValidateComponentForRead).
		static Entity DecalsSelf(ScriptCall& call, std::string_view component, bool read)
		{
			const auto proxy = Lua::Check<ScriptProxyIdentity>(call, 1);
			IScriptHost& host = call.Engine->GetHost();
			const Status valid = read ? ScriptProxy::ValidateComponentForRead(host, proxy) : ScriptProxy::ValidateComponent(host, proxy);
			if (!valid)
				Lua::RaiseError(call, valid.error());
			if (host.GetTypes().GetComponents()[proxy.ComponentTypeIndex]->GetName() != component)
				Lua::RaiseError(call, "wrong component receiver");
			return read ? host.GetScene().FindReadableEntityByID(proxy.Entity.ID) : host.GetScene().FindEntityByID(proxy.Entity.ID);
		}

		// The world's time, as Time.GetTime reads it.
		static double GetDecalWorldTime(ScriptCall& call)
		{
			const ScriptFrameState frame = call.Engine->GetHost().GetFrameState();
			return static_cast<double>(GetWorldTick(frame)) * frame.FixedDeltaTime;
		}

		// DecalSet:Place(position, rotation?, size?, opacity?): the next placement of the set (PlaceDecal) at the world's time.
		static int DecalSetPlace(ScriptCall& call)
		{
			const Entity entity = DecalsSelf(call, "DecalSet", false);
			DecalPlacement placement;
			placement.Position = Lua::Check<glm::vec3>(call, 2);
			placement.Rotation = Lua::IsNoneOrNil(call, 3) ? glm::quat(1.0f, 0.0f, 0.0f, 0.0f) : Lua::Check<glm::quat>(call, 3);
			placement.Size = Lua::IsNoneOrNil(call, 4) ? entity.GetComponent<DecalSetComponent>().Size : Lua::Check<glm::vec3>(call, 4);
			placement.Opacity = Lua::IsNoneOrNil(call, 5) ? 1.0f : Lua::Check<float>(call, 5);
			const Result<uint64_t> serial = PlaceDecal(entity, placement, GetDecalWorldTime(call));
			if (!serial)
				return Lua::RaiseError(call, serial.error());
			Lua::Push(call, static_cast<double>(*serial));
			return 1;
		}

		// DecalSet:Clear(): the ring emptied (ClearDecals).
		static int DecalSetClear(ScriptCall& call)
		{
			const Entity entity = DecalsSelf(call, "DecalSet", false);
			if (const Status cleared = ClearDecals(entity); !cleared)
				return Lua::RaiseError(call, cleared.error());
			return 0;
		}

		// DecalSet:GetCount(): the placements alive at the world's time (CountLiveDecals).
		static int DecalSetGetCount(ScriptCall& call)
		{
			const Entity entity = DecalsSelf(call, "DecalSet", true);
			Lua::Push(call, CountLiveDecals(entity, GetDecalWorldTime(call)));
			return 1;
		}

		// Trail:Clear(): the recorded points dropped (ClearTrail).
		static int TrailClear(ScriptCall& call)
		{
			const Entity entity = DecalsSelf(call, "Trail", false);
			if (const Status cleared = ClearTrail(entity); !cleared)
				return Lua::RaiseError(call, cleared.error());
			return 0;
		}

		// Trail:GetPointCount(): the points after the last Particles phase (CountTrailPoints). The phase records in the frame
		// phase, so the count a fixed step would see depends on frame pacing: gameplay code of the fixed step is refused, as
		// ParticleEmitter:GetParticleCount refuses it.
		static int TrailGetPointCount(ScriptCall& call)
		{
			const Entity entity = DecalsSelf(call, "Trail", true);
			const bool gameplay = call.Execution != nullptr && call.Execution->Origin == ScriptExecutionOrigin::Gameplay;
			if (gameplay && call.Engine->GetHost().GetFrameState().Phase == InputPhase::Step)
			{
				return Lua::RaiseError(call, "a trail's points are presentation state that the frame phase records, so a fixed-step callback (OnFixedUpdate, "
											 "a task, a physics, animation or UI event) cannot read their count; read it in OnUpdate or OnLateUpdate");
			}
			Lua::Push(call, CountTrailPoints(entity));
			return 1;
		}

	}

	namespace ScriptBindings {

		Status RegisterDecals(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			const ScriptMemberOptions write{};
			api.Type("DecalSet")
				.Method("Place", Utils::DecalSetPlace, "(self: DecalSet, position: vector, rotation: Quat?, size: vector?, opacity: number?) -> number",
					std::format("Place a decal of the set at a world position, turned by rotation (none by default) so the box projects down its -Y, "
								"size metres across X and Z and deep along Y (the set's Size by default, each from {} to {}) and of opacity 0 to 1 (1 "
								"by default), at the world's time; returns its serial, counting from 1. Past Capacity it recycles the oldest. A "
								"non-finite input or a value outside its range raises an error. Decals are presentation, so the simulated state does "
								"not change; in a play session only.",
						MinDecalSize, MaxDecalSize),
					write)
				.Method("Clear", Utils::DecalSetClear, "(self: DecalSet) -> ()", "Remove every placement of the set; serials go on from the last.", write)
				.Method("GetCount", Utils::DecalSetGetCount, "(self: DecalSet) -> number",
					"Read the placements alive at the world's time (Time.GetTime): those placed and not yet past the set's Lifetime, at most Capacity.",
					read);
			api.Type("Trail")
				.Method("Clear", Utils::TrailClear, "(self: Trail) -> ()",
					"Drop every recorded point of the trail; it records on from its entity's next position.", write)
				.Method("GetPointCount", Utils::TrailGetPointCount, "(self: Trail) -> number",
					"Read the trail's recorded points after the last Particles phase (0 before the first). Trails are presentation state the frame "
					"phase records, so the count depends on frame pacing: it raises an error in a fixed-step callback (OnFixedUpdate, a task, a "
					"physics, animation or UI event) and is read in OnUpdate, OnLateUpdate or a test case; never let it drive gameplay.",
					read);
			return {};
		}

	}

}
