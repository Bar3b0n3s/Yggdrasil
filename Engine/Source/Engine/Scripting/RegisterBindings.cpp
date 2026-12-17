#include "EnginePCH.h"
#include "Engine/Scripting/RegisterBindings.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scripting/Private/BindingRegistration.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

namespace Engine {

	namespace Detail {

		Status RegisterBuiltinBindings(ScriptApiRegistry& api, const TypeRegistry& types)
		{
			if (!types.IsFrozen() || api.IsFrozen() || !api.GetModules().empty() || !api.GetTypes().empty() || !api.GetEnums().empty() || !api.GetAliases().empty())
				return MakeError(ErrorCode::InvalidState, "built-in registration requires frozen reflected types and an empty mutable API registry");
			ENGINE_TRY(ScriptBindings::RegisterScript(api));
			ENGINE_TRY(ScriptBindings::RegisterEntity(api));
			ENGINE_TRY(ScriptBindings::RegisterComponents(api));
			ENGINE_TRY(ScriptBindings::RegisterSprites(api));
			ENGINE_TRY(ScriptBindings::RegisterScene(api));
			ENGINE_TRY(ScriptBindings::RegisterInput(api));
			ENGINE_TRY(ScriptBindings::RegisterTime(api));
			ENGINE_TRY(ScriptBindings::RegisterPhysics(api));
			ENGINE_TRY(ScriptBindings::RegisterPhysics2D(api));
			ENGINE_TRY(ScriptBindings::RegisterAudio(api));
			ENGINE_TRY(ScriptBindings::RegisterAssets(api));
			ENGINE_TRY(ScriptBindings::RegisterTask(api));
			ENGINE_TRY(ScriptBindings::RegisterRandom(api));
			ENGINE_TRY(ScriptBindings::RegisterMath(api));
			ENGINE_TRY(ScriptBindings::RegisterQuat(api));
			ENGINE_TRY(ScriptBindings::RegisterColor(api));
			ENGINE_TRY(ScriptBindings::RegisterDebug(api));
			ENGINE_TRY(ScriptBindings::RegisterLog(api));
			ENGINE_TRY(ScriptBindings::RegisterApplication(api));
			ENGINE_TRY(ScriptBindings::RegisterTest(api));
			// M22 (Docs/Decisions/0033-m22-contract.md decision 11); phase 2's modules append in landing order.
			ENGINE_TRY(ScriptBindings::RegisterLoc(api));
			// M22 (decision 28): the Ui module, after Loc.
			ENGINE_TRY(ScriptBindings::RegisterUi(api));
			// M23 (Docs/Decisions/0034-m23-contract.md decision 31): the Animator and SkinnedMesh proxies' methods, after M21's
			// and M22's registrations (landing order).
			ENGINE_TRY(ScriptBindings::RegisterAnimation(api));
			// M26 (Docs/Decisions/0037-m26-contract.md decision 26): the ParticleEmitter proxy's methods, after the earlier
			// milestones' registrations (landing order).
			ENGINE_TRY(ScriptBindings::RegisterParticles(api));
			// M26 (Docs/Decisions/0037-m26-contract.md decision 26): the Terrain proxy's methods, after the earlier milestones'
			// registrations (landing order).
			ENGINE_TRY(ScriptBindings::RegisterTerrain(api));
			// M28 (Docs/Decisions/0043-m28-game-services.md decision 8): the SaveData module, after RegisterTerrain (phase 5's
			// ledger: before M30's RegisterNavigation).
			ENGINE_TRY(ScriptBindings::RegisterSaveData(api));
			// M30 (Docs/Decisions/0045-m30-navigation.md decision 10): the Navigation module, after the earlier milestones'
			// registrations (landing order: after M28's RegisterSaveData, ADR 0042's ledger).
			ENGINE_TRY(ScriptBindings::RegisterNavigation(api));
			// M37 (Docs/Decisions/0054-m37-joints.md decision 8): the joint proxies' methods, after M30's RegisterNavigation (ADR
			// 0052's ledger: the only new line).
			ENGINE_TRY(ScriptBindings::RegisterJoints(api));
			// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): the WheeledVehicle and VehicleWheel proxies' methods,
			// after M37's RegisterJoints (ADR 0060's phase 8 ledger: the first of the phase's three lines).
			ENGINE_TRY(ScriptBindings::RegisterVehicles(api));
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3J): the Wind proxy's method, after M44's
			// RegisterVehicles (ADR 0060's phase-8 ledger; M47's RegisterWater follows).
			ENGINE_TRY(ScriptBindings::RegisterWind(api));
			// M47 (Docs/Decisions/0065-m47-water.md decision 3): the Water proxy's methods, Physics.SampleWater and the WaterSample
			// alias, last (phase 8's ledger: after M44's RegisterVehicles and M46's RegisterWind).
			ENGINE_TRY(ScriptBindings::RegisterWater(api));
			// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E): the SubScene proxy's methods, after M47's
			// RegisterWater (ADR 0060's phase 9 ledger: the phase's one line).
			ENGINE_TRY(ScriptBindings::RegisterSubScenes(api));
			// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3A): the Photos module and its two aliases, after M50's
			// RegisterSubScenes (ADR 0060's phase 11 ledger: the first of the phase's two lines, M59's RegisterDecals after it).
			ENGINE_TRY(ScriptBindings::RegisterPhotos(api));
			// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3I): the DecalSet and Trail proxies' methods, after M50's
			// RegisterSubScenes (ADR 0060's phase 11 ledger: after M60's RegisterPhotos at the merge).
			ENGINE_TRY(ScriptBindings::RegisterDecals(api));
			// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): the Rope proxy's methods and the RopeContact alias, last (ADR 0091's
			// phase 14 ledger: the phase's one line).
			ENGINE_TRY(ScriptBindings::RegisterRopes(api));
			return {};
		}

	}

	Status RegisterBindings(ScriptApiRegistry& api, const TypeRegistry& types, std::function<Status(ScriptApiRegistry&)> configure)
	{
		ENGINE_TRY(Detail::RegisterBuiltinBindings(api, types));
		if (configure)
			ENGINE_TRY(configure(api));
		return api.Freeze(types);
	}

}
