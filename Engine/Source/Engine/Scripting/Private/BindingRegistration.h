#pragma once

#include "Engine/Asset/ScriptData.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Random.h"
#include "Engine/Scene/EntityFingerprint.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/Private/ScriptCall.h"
#include "Engine/Scripting/ScriptReference.h"
#include "Engine/Scripting/ScriptTestHost.h"

#include <string_view>

namespace Engine {

	class AssetManager;

	namespace Detail {

		// The registry owns this tag space. Payloads contain values only; no engine, scene or component addresses.
		enum class ScriptValueTag : int
		{
			Entity = 1,
			Quat = 2,
			Color = 3,
			AssetRef = 4,
			RandomGenerator = 5,
			TaskHandle = 6,
			Field = 7,
			ForwardedError = 8,
			ComponentBegin = 16
		};

		// The hint of a script's lookup of a game's native component ("Native.<Name>", IsNativeComponentName), which has no
		// script proxy (Docs/Decisions/0030-m19-contract.md decision 26; the native test game's friction NT-05): Entity's
		// component lookups (ScriptProxy::GetComponent) and Scene.FindAllWithComponent give it instead of built-in names.
		inline constexpr std::string_view NativeComponentScriptHint = "a script or test suite checks the built-in components a native system writes; automation "
																	  "reads native components with native.getComponents";

		// Registers every built-in binding without freezing, so fixtures can append probes. The public entry freezes.
		[[nodiscard]] Status RegisterBuiltinBindings(ScriptApiRegistry& api, const TypeRegistry& types);

		// Detached metadata from an authenticated constructor result. Module tables with a similar shape do not qualify.
		// Field records and authentication live in the VM registry, are GC traced, and consume the VM allocator budget.
		struct ScriptRegistration
		{
			ScriptKind Kind = ScriptKind::Module;
			std::string Name{};
			std::vector<ScriptFieldSchema> Fields{};
			uint32_t CaseTimeoutTicks = 0;
			// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 2): a Behaviour class's RunsWhileWorldPaused.
			bool RunsWhileWorldPaused = false;
			ErrorLocation Location{};
		};

		[[nodiscard]] Result<ScriptRegistration> InspectScriptRegistration(ScriptCall& call, int index);
		// Reload transaction only, inside protection. Push leaves exactly one opaque record (nil for an ordinary
		// Module); preserve it on a traced stack/table for rollback. Set copies a record returned by Push onto a class
		// identity, or removes authentication for nil. Records must NEVER be exposed to script or modified by callers.
		// Metadata includes the owned name/field schema/location and, for suites, the retained body/default timeout.
		// Root table patching alone does not update this private weak-key association.
		// Set(nil) is allocation-free when the association is already absent, including after a failed first install.
		[[nodiscard]] Status PushScriptRegistrationRecord(ScriptCall& call, int tableIndex);
		[[nodiscard]] Status SetScriptRegistrationRecord(ScriptCall& call, int tableIndex, int recordIndex);
		// A null assignment detaches; a nonnull assignment must load as persistent authenticated Behaviour data.
		[[nodiscard]] Status ValidateBehaviourAssignment(IScriptHost& host, AssetHandle handle);
		// A binding's synchronous load of `handle` (AssetManager::Load) as host time (ScriptEngine::RunHostOperation): the
		// import an uncached asset runs on this thread (EditorAssetManager::Load) runs no Luau of this VM, so its time never
		// counts toward the callback budget, and a callback or test case that loads an uncached asset behaves from a cold
		// import cache as from a warm one (Docs/Decisions/0026-m16-contract.md decision 13, G9). Errors: Load's.
		[[nodiscard]] Result<AssetRef<Asset>> LoadAssetAsHost(ScriptCall& call, AssetManager& assets, AssetHandle handle);
		// Pushes one authenticated suite body. Stack unchanged on failure. Does not execute the function.
		[[nodiscard]] Status PushSuiteBody(ScriptCall& call, int index, ScriptCollectedSuite& suite, uint32_t& defaultTimeout);
		// D registers this callback as Test.Suite (All, Mutates=false); the constructor never runs its body.
		int CreateTestSuite(ScriptCall& call);
		// Private registry initialization, called by Bind before sandboxing.
		void InitializeBindingMetadata(ScriptCall& call);
		[[nodiscard]] int GetScriptValueTag(const ScriptApiRegistry& api, std::string_view type);
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3C): FingerprintOptions (argument
		// `index`): nil, or a table holding only Subtree and Members (booleans), Include and Exclude (arrays of at most
		// MaxFingerprintComponentNames strings) and Body (a FingerprintBody name, read through the calling member's keyed enum
		// slot, ScriptEnumParameter::Key). Raises for another key, a value of another type, a list that is no array or too long
		// and an unknown Body; whether a name is a component is the host's to check. Bindings/Entity.cpp.
		[[nodiscard]] EntityFingerprintOptions CheckFingerprintOptions(ScriptCall& call, int index);
		// Pushes the first of `fingerprints` (`single`) or all of them as an array, each as its 16 lowercase hex digits
		// (FormatEntityFingerprint), and returns 1; raises the host's error instead. Bindings/Entity.cpp.
		int PushFingerprints(ScriptCall& call, const Result<std::vector<uint64_t>>& fingerprints, bool single);
		// The keyed enum slot of FingerprintOptions' Body at argument `index` (Entity:GetFingerprint and Scene.GetFingerprints
		// register it).
		[[nodiscard]] ScriptEnumParameter MakeFingerprintBodySlot(int index);
		[[nodiscard]] ErrorLocation ScriptCallerLocation(ScriptCall& call, int level = 1);

	}

	namespace Lua {

		// Detached JSON for host scene parameters: nil maps to null, dense positive integer keys to arrays, string
		// keys to objects (an empty table is an object). Rejects mixed/sparse keys, cycles, nonfinite numbers and
		// non-JSON values. Neither conversion invokes table metamethods; strings and keys retain embedded NULs.
		// Uses SandboxAccess's bounded JSON conversion; raises a located error before any host mutation on failure.
		[[nodiscard]] Json CheckJson(ScriptCall& call, int index);
		void PushJson(ScriptCall& call, const Json& value);

		// Construction-time conversion before the candidate component exists in the ECS, with CheckValue's allowance. A
		// resolve.OwnerType (the component) applies CheckValue's component text limit.
		[[nodiscard]] Value CheckValueForOwner(ScriptCall& call, int index, const FieldInfo& field, const ResolveContext& resolve);
		// Check<std::string> for text the host retains (ScriptLimits.h): the length is checked before any copy, and a string
		// longer than maximumBytes raises "argument #<index> is <n> bytes; the limit is <maximumBytes>" before host effects.
		[[nodiscard]] std::string CheckBoundedString(ScriptCall& call, int index, size_t maximumBytes);
		// Check<std::string> for diagnostic text the host keeps (Test.Fail/Skip/Expect* messages): at most
		// MaxScriptLogMessageBytes bytes of the string are copied, private chunk locations become authored ones and longer
		// text is truncated and marked like a log entry (SandboxAccess::BoundScriptText), so length never fails the call.
		[[nodiscard]] std::string CheckDiagnosticText(ScriptCall& call, int index);

		// Borrowed for the native entry only. Setters validate their candidate before assigning. No host mutation guard:
		// these are local value payloads. Constructors use Push<T>, ordinary reads use Check<T>.
		[[nodiscard]] glm::vec4& CheckColorStorage(ScriptCall& call, int index);
		[[nodiscard]] glm::quat& CheckQuatStorage(ScriptCall& call, int index);
		[[nodiscard]] Random& CheckRandomStorage(ScriptCall& call, int index);
		void PushRandomGenerator(ScriptCall& call, const Random& random);
		void PushTaskHandle(ScriptCall& call, ScriptReference reference);

	}

	namespace ScriptBindings {

		[[nodiscard]] Status RegisterScript(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterEntity(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterComponents(ScriptApiRegistry& api);
		// M21 (Docs/Decisions/0032-m21-contract.md decision 13): the SpriteRenderer and SpriteAnimator proxies' methods.
		[[nodiscard]] Status RegisterSprites(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterScene(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterInput(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterTime(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterPhysics(ScriptApiRegistry& api);
		// M21 (Docs/Decisions/0032-m21-contract.md decision 13): the RigidBody2D proxy and the Physics2D module.
		[[nodiscard]] Status RegisterPhysics2D(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterAudio(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterAssets(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterTask(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterRandom(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterMath(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterQuat(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterColor(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterDebug(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterLog(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterApplication(ScriptApiRegistry& api);
		[[nodiscard]] Status RegisterTest(ScriptApiRegistry& api);
		// M22 (C22.1, Docs/Decisions/0033-m22-contract.md decision 11): the Loc module.
		[[nodiscard]] Status RegisterLoc(ScriptApiRegistry& api);
		// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 28): the Ui module and its UiElementRect alias.
		[[nodiscard]] Status RegisterUi(ScriptApiRegistry& api);
		// M23 (Docs/Decisions/0034-m23-contract.md decision 31): the Animator and SkinnedMesh proxies' methods.
		[[nodiscard]] Status RegisterAnimation(ScriptApiRegistry& api);
		// M26 (Docs/Decisions/0037-m26-contract.md decision 26): the ParticleEmitter proxy's methods.
		[[nodiscard]] Status RegisterParticles(ScriptApiRegistry& api);
		// M26 (Docs/Decisions/0037-m26-contract.md decision 26): the Terrain proxy's methods.
		[[nodiscard]] Status RegisterTerrain(ScriptApiRegistry& api);
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 8): the SaveData module.
		[[nodiscard]] Status RegisterSaveData(ScriptApiRegistry& api);
		// M30 (Docs/Decisions/0045-m30-navigation.md decision 10): the Navigation module and its NavigationRaycast alias.
		[[nodiscard]] Status RegisterNavigation(ScriptApiRegistry& api);
		// M37 (Docs/Decisions/0054-m37-joints.md decision 8): the HingeJoint, SliderJoint, DistanceJoint and FixedJoint proxies'
		// methods; M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3F): the eight new joints' 22 reads.
		[[nodiscard]] Status RegisterJoints(ScriptApiRegistry& api);
		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): the WheeledVehicle and VehicleWheel proxies' methods.
		[[nodiscard]] Status RegisterVehicles(ScriptApiRegistry& api);
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3J): the Wind proxy's Sample method.
		[[nodiscard]] Status RegisterWind(ScriptApiRegistry& api);
		// M47 (Docs/Decisions/0065-m47-water.md decision 3): the Water proxy's methods, Physics.SampleWater (reopening the Physics
		// module) and the WaterSample alias.
		[[nodiscard]] Status RegisterWater(ScriptApiRegistry& api);
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E): the SubScene proxy's Load and Unload.
		[[nodiscard]] Status RegisterSubScenes(ScriptApiRegistry& api);
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3A): the Photos module (Take, GetStatus, Delete, List) and the
		// PhotoOptions and PhotoStatus aliases.
		[[nodiscard]] Status RegisterPhotos(ScriptApiRegistry& api);
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3I): the DecalSet and Trail proxies' methods.
		[[nodiscard]] Status RegisterDecals(ScriptApiRegistry& api);
		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): the Rope proxy's twelve methods and the RopeContact alias.
		[[nodiscard]] Status RegisterRopes(ScriptApiRegistry& api);

	}

}
