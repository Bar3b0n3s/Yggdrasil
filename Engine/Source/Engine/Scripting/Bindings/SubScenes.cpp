#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Scripting/ScriptProxy.h"

// The SubScene proxy's methods (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E; Architecture §11.4):
// SubScene:Load and SubScene:Unload, requests of the anchor's island at the world's clock through the play session
// (IScriptHost::RequestSubScene; Scene/SubScenes.h's SubSceneSystem::Request). Both write the anchor's State and
// ActivationTick, scene data in the state hash, so they are mutating: a read-only evaluation (an edit scene's) refuses them,
// and every other host refuses them with Unsupported.

namespace Engine {

	namespace Utils {

		// SubScene:Load() (`load`) and SubScene:Unload(): the receiver a SubScene of a live entity.
		template<bool Load>
		static int SubSceneRequest(ScriptCall& call)
		{
			const auto proxy = Lua::Check<ScriptProxyIdentity>(call, 1);
			IScriptHost& host = call.Engine->GetHost();
			if (const Status valid = ScriptProxy::ValidateComponent(host, proxy); !valid)
				return Lua::RaiseError(call, valid.error());
			if (host.GetTypes().GetComponents()[proxy.ComponentTypeIndex]->GetName() != "SubScene")
				return Lua::RaiseError(call, "wrong component receiver");
			if (const Status requested = host.RequestSubScene(proxy.Entity.ID, Load); !requested)
				return Lua::RaiseError(call, requested.error());
			return 0;
		}

	}

	namespace ScriptBindings {

		Status RegisterSubScenes(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions write{};
			api.Type("SubScene")
				.Method("Load", Utils::SubSceneRequest<true>, "(self: SubScene) -> ()",
					"Request this anchor's island: an Unloaded or Failed anchor goes Preparing with ActivationTick the world's tick now plus "
					"ActivationDelayTicks, and the SubScenes phase of that tick places it (OnSubSceneLoaded then follows); a load while Unloading "
					"keeps the island. Preparing and Loaded anchors are unchanged. Works in a play session.",
					write)
				.Method("Unload", Utils::SubSceneRequest<false>, "(self: SubScene) -> ()",
					"Release this anchor's island: a Loaded anchor goes Unloading and the next SubScenes phase destroys the island "
					"(OnSubSceneUnloaded then follows); a Preparing one is cancelled to Unloaded. Unloaded, Unloading and Failed anchors are "
					"unchanged. Works in a play session.",
					write);
			return {};
		}

	}

}
