#include "EnginePCH.h"
#include "Engine/Scripting/Private/ScriptEngineState.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Reflection/FieldInfo.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/UiTextInputComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/Private/BindingRegistration.h"
#include "Engine/Scripting/Private/SandboxAccess.h"
#include "Engine/Scripting/Private/ScriptSlots.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/Watchdog.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace Engine {

	std::vector<ScriptEngine::State::InstanceKey> ScriptEngine::State::MissingInstances(std::span<const UUID> entities) const
	{
		if (entities.empty())
			return {};
		Scene& scene = Engine.GetHost().GetScene();
		std::vector<UUID> ordered;
		if (entities.size() == 1)
			ordered.push_back(entities.front());
		else
		{
			// Visit the requested entities in canonical order without walking the scene's order per creation (M43): their live
			// entities with a Script, once each, sorted by canonical key, which is the canonical order restricted to them (the
			// others make no instance below).
			std::vector<UUID> selected(entities.begin(), entities.end());
			std::sort(selected.begin(), selected.end());
			selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
			std::vector<entt::entity> handles;
			handles.reserve(selected.size());
			for (const UUID id : selected)
			{
				if (const Entity entity = scene.FindEntityByID(id); entity && entity.HasComponent<ScriptComponent>())
					handles.push_back(entity.GetHandle());
			}
			scene.SortCanonical(handles);
			ordered.reserve(handles.size());
			for (const entt::entity handle : handles)
				ordered.push_back(Entity(handle, &scene).GetUUID());
		}
		std::vector<InstanceKey> result;
		for (const UUID id : ordered)
		{
			const Entity entity = scene.FindEntityByID(id);
			const ScriptComponent* component = entity ? entity.TryGetComponent<ScriptComponent>() : nullptr;
			if (component == nullptr)
				continue;
			for (uint32_t slot = 0; slot < Detail::GetScriptSlotCount(*component); ++slot)
			{
				if (Detail::GetScriptSlot(*component, slot).Script.IsValid() && !Instances.contains({ id, slot }))
					result.push_back({ id, slot });
			}
		}
		return result;
	}

	Status ScriptEngine::State::CreateInstances(std::span<const InstanceKey> instances)
	{
		if (instances.empty())
			return {};
		Scene& scene = Engine.GetHost().GetScene();
		struct Created
		{
			int32_t Order = 0;
			InstanceKey Key{};
			uint64_t Serial = 0;
		};
		std::vector<Created> created;
		for (const InstanceKey key : instances)
		{
			if (Instances.contains(key))
				continue;
			// An earlier OnCreate or module top of this batch may have changed the entity's Script list.
			const Entity entity = scene.FindEntityByID(key.Entity);
			const ScriptComponent* component = entity ? entity.TryGetComponent<ScriptComponent>() : nullptr;
			if (component == nullptr || key.Slot >= Detail::GetScriptSlotCount(*component) || !Detail::GetScriptSlot(*component, key.Slot).Script.IsValid())
				continue;
			// Every later entry of a faulted slice fails with the latched fault, so the remaining instances stay uncreated
			// until the next synchronization after recovery creates them.
			if (IsSliceFaulted())
				break;
			const Result<bool> result = CreateInstance(key);
			if (!result)
				Publish(result.error(), key, "OnCreate");
			else if (*result)
			{
				// Capture the identity before later user code runs: a module top can remove or replace any instance.
				const auto current = Instances.find(key);
				created.push_back({ current->second.Order, key, current->second.Serial });
			}
			if (Engine.IsStopped())
				break;
		}
		// `instances` is in canonical entity order and slot order, so a stable sort gives (ExecutionOrder, canonical, slot).
		std::stable_sort(created.begin(), created.end(), [](const Created& left, const Created& right)
		{
			return left.Order < right.Order;
		});
		if (!Engine.IsReadOnly())
		{
			for (const Created& entry : created)
			{
				// Skip instances erased or recreated (with their own OnCreate) by an earlier callback in this batch.
				const auto current = Instances.find(entry.Key);
				if (current == Instances.end() || current->second.Serial != entry.Serial || !scene.FindEntityByID(entry.Key.Entity))
					continue;
				// An earlier OnCreate latched a memory or timeout fault: this one would be aborted at its first call and leave
				// a half-initialized instance with no error of its own, so it runs after recovery instead (M13 review F08).
				if (IsSliceFaulted())
				{
					current->second.CreateDeferred = true;
					HasDeferredCreates = true;
				}
				else
					Invoke(entry.Key, "OnCreate", nullptr, true);
			}
		}
		return {};
	}

	bool ScriptEngine::State::IsSliceFaulted() const
	{
		if (Vm == nullptr || Detail::SandboxAccess::GetWatchdog(*Vm)->GetDepth() == 0)
			return false;
		const ScriptMemoryState memory = Vm->GetMemoryState();
		return PendingSafetyFailure.has_value() || memory.NeedsRecovery || memory.MustStop;
	}

	void ScriptEngine::State::InvokeDeferredCreates()
	{
		if (!HasDeferredCreates || Engine.IsStopped() || Engine.IsReadOnly() || IsSliceFaulted())
			return;
		HasDeferredCreates = false;
		RefreshLifecycleOrder();
		struct Deferred
		{
			int32_t Order = 0;
			InstanceKey Key{};
			uint64_t Serial = 0;
		};
		std::vector<Deferred> deferred;
		for (const InstanceKey key : LifecycleOrder)
		{
			const auto found = Instances.find(key);
			if (found != Instances.end() && found->second.CreateDeferred)
				deferred.push_back({ found->second.Order, key, found->second.Serial });
		}
		// LifecycleOrder is in canonical entity order and slot order, so a stable sort gives (ExecutionOrder, canonical,
		// slot), the order of the original batch.
		std::stable_sort(deferred.begin(), deferred.end(), [](const Deferred& left, const Deferred& right)
		{
			return left.Order < right.Order;
		});
		Scene& scene = Engine.GetHost().GetScene();
		for (const Deferred& entry : deferred)
		{
			const auto current = Instances.find(entry.Key);
			if (current == Instances.end() || current->second.Serial != entry.Serial || !current->second.CreateDeferred)
				continue;
			if (IsSliceFaulted())
			{
				// A deferred OnCreate latched a new fault; the rest wait for the next recovery again.
				HasDeferredCreates = true;
				return;
			}
			current->second.CreateDeferred = false;
			if (scene.FindEntityByID(entry.Key.Entity))
				Invoke(entry.Key, "OnCreate", nullptr, true);
		}
	}

	Result<bool> ScriptEngine::State::CreateInstance(InstanceKey key)
	{
		const Entity entity = Engine.GetHost().GetScene().FindEntityByID(key.Entity);
		const ScriptComponent* component = entity ? entity.TryGetComponent<ScriptComponent>() : nullptr;
		if (component == nullptr || key.Slot >= Detail::GetScriptSlotCount(*component))
			return MakeError(ErrorCode::NotFound, "The script entity, component or slot disappeared");
		// A copy: the module top runs user code, which may change or remove the component.
		const Detail::ScriptSlotView slot = Detail::GetScriptSlot(*component, key.Slot);
		const AssetHandle handle = slot.Script;
		const std::map<std::string, VariantValue> fields = *slot.Fields;
		Instance instance{};
		instance.Handle = handle;
		instance.Name = entity.GetName();
		instance.Order = slot.ExecutionOrder;
		instance.Serial = NextInstanceSerial++;
		instance.Active = entity.IsActive();
		instance.Overrides = fields;
		const uint64_t serial = instance.Serial;
		Instances.emplace(key, std::move(instance));
		LifecycleOrder.push_back(key);
		LifecycleDirty = true;
		AssetManager* assets = Engine.GetHost().GetAssets();
		if (assets == nullptr)
			return MakeError(ErrorCode::NotFound, "A script instance needs an asset manager");
		ENGINE_TRY_ASSIGN(auto asset, assets->Load(handle));
		const auto script = AssetCast<ScriptData>(asset);
		if (script == nullptr || script->Kind != ScriptKind::Behaviour)
			return MakeError(ErrorCode::Validation, "SCRIPT_NOT_A_BEHAVIOUR: an entity needs a Behaviour script");
		Instances.find(key)->second.Script = script;
		ENGINE_TRY_ASSIGN(auto schemas, ScriptFieldSchemaSource::Create({ { handle, script } }));
		const UUID id = key.Entity;
		const auto operation = [this, key, id, serial, script, schemas, handle, &fields](ScriptCall& call) -> int
		{
			const Status loaded = Detail::SandboxAccess::PushModule(call, *script);
			if (!loaded)
				return Lua::RaiseError(call, loaded.error());
			const int classIndex = lua_gettop(call.State);
			const auto registration = Detail::InspectScriptRegistration(call, classIndex);
			if (!registration || registration->Kind != ScriptKind::Behaviour || !lua_istable(call.State, classIndex))
				return Lua::RaiseError(call, "The compiled Behaviour did not return its registered class table");
			lua_pushvalue(call.State, classIndex);
			lua_setfield(call.State, classIndex, "__index");
			lua_createtable(call.State, 0, static_cast<int>(script->Fields.size() + 1));
			const int table = lua_gettop(call.State);
			Lua::Push(call, ScriptEntityIdentity{ id, Engine.GetHost().GetSceneGeneration() });
			lua_setfield(call.State, table, "Entity");
			ResolveContext resolve{};
			resolve.Registry = &Engine.GetHost().GetTypes();
			resolve.Schemas = schemas.get();
			for (const auto& schema : script->Fields)
			{
				const auto fieldResult = schemas->FindField(handle, schema.Name);
				if (!fieldResult)
					return Lua::RaiseError(call, fieldResult.error());
				const FieldInfo& field = **fieldResult;
				auto value = ValueFromJson(JsonReader(schema.DefaultValue.Get()), field.GetType());
				if (!value)
					return Lua::RaiseError(call, value.error());
				const auto overridden = fields.find(schema.Name);
				if (overridden != fields.end())
				{
					auto overrideValue = ValueFromJson(JsonReader(overridden->second.Get()), field.GetType());
					ValidationContext validation;
					if (overrideValue)
						field.ValidateValue(*overrideValue, resolve, validation);
					if (overrideValue && !validation.HasErrors())
						value = std::move(overrideValue);
					else
						ENGINE_CORE_WARN("SCRIPT_FIELD_TYPE_MISMATCH: {}.{} uses its default", id, schema.Name);
				}
				Lua::PushValue(call, *value, field);
				lua_setfield(call.State, table, schema.Name.c_str());
			}
			for (const auto& [name, value] : fields)
			{
				static_cast<void>(value);
				if (!schemas->FindField(handle, name))
					ENGINE_CORE_WARN("SCRIPT_UNKNOWN_FIELD_OVERRIDE: {}.{} is preserved but not applied", id, name);
			}
			lua_pushvalue(call.State, classIndex);
			lua_setmetatable(call.State, table);
			// The module top ran user code that may have removed this instance, or replaced it with one that already
			// owns its table. Either way nothing remains to create; the unreferenced table is collected.
			const auto current = Instances.find(key);
			if (current != Instances.end() && current->second.Serial == serial)
			{
				current->second.Table = lua_ref(call.State, table);
				current->second.RunsWhileWorldPaused = registration->RunsWhileWorldPaused;
			}
			return 0;
		};
		const ScriptTaskOwner owner{ .Entity = key.Entity, .Case = CurrentOwner.Case, .Slot = key.Slot };
		ENGINE_TRY_ASSIGN(auto result, RunNative(operation, ScriptExecutionOrigin::Gameplay, owner, "OnCreate"));
		if (result.Failure)
		{
			Publish(*result.Failure, owner);
			return false;
		}
		// The module top may have removed this instance (or replaced it under the same key) through the runtime API.
		const auto current = Instances.find(key);
		return current != Instances.end() && current->second.Serial == serial && current->second.Table != LUA_NOREF;
	}

	void ScriptEngine::State::Invoke(InstanceKey key, std::string_view callback, const PhysicsEvent* event, bool destroying,
		const AnimationEventRecord* animation, const LocaleChange* locale, const PhysicsJointBreak* jointBreak, const PassageChange* passage, const PhysicsRopeBreak* ropeBreak)
	{
		if (Engine.IsStopped() || Engine.IsReadOnly())
			return;
		const auto found = Instances.find(key);
		if (found == Instances.end() || found->second.FaultDisabled || found->second.Table == LUA_NOREF
			|| (!destroying && (found->second.DestroyPrepared || !found->second.Active)))
			return;
		const Entity entity = Engine.GetHost().GetScene().FindEntityByID(key.Entity);
		if (!destroying && (!entity || !entity.IsActive()))
			return;
		if (callback == "OnCreate")
			found->second.Created = true;
		else if (!found->second.Created)
			return;
		// The table stays on the protected call's stack even when nested user code removes the instance.
		const int tableReference = found->second.Table;
		// Lifecycle callbacks are instance work (§11.3): their tasks belong to the instance and survive test-case
		// boundaries. The active case still receives their errors and test signals as attribution only.
		const ScriptTaskOwner owner{ .Entity = key.Entity, .Case = {}, .Slot = key.Slot };
		const bool outerSignal = std::exchange(TestSignalRaised, false);
		std::optional<ScriptError> callbackFailure;
		const auto operation = [this, tableReference, callback, event, animation, locale, jointBreak, passage, ropeBreak, &callbackFailure](ScriptCall& call) -> int
		{
			lua_getref(call.State, tableReference);
			const int self = lua_gettop(call.State);
			const std::string name(callback);
			lua_getfield(call.State, self, name.c_str());
			if (lua_isnil(call.State, -1))
				return 0;
			if (!lua_isfunction(call.State, -1))
				return Lua::RaiseError(call, "A lifecycle callback must be a function or nil");
			const Status counted = Engine.GetApi().RecordCallback(call, "Behaviour", callback, Engine.GetRunMode());
			if (!counted)
				return Lua::RaiseError(call, counted.error());
			lua_pushvalue(call.State, self);
			int arguments = 1;
			if (callback == "OnFixedUpdate" || callback == "OnUpdate" || callback == "OnLateUpdate")
			{
				const ScriptFrameState frame = Engine.GetHost().GetFrameState();
				Lua::Push(call, callback == "OnFixedUpdate" ? frame.FixedDeltaTime : frame.DeltaTime);
				++arguments;
			}
			if (event != nullptr)
			{
				Lua::Push(call, ScriptEntityIdentity{ event->Other, Engine.GetHost().GetSceneGeneration() });
				++arguments;
				if (event->Type == PhysicsEventType::CollisionEnter)
				{
					lua_createtable(call.State, 0, 5);
					Lua::Push(call, event->Contact.Point);
					lua_setfield(call.State, -2, "Point");
					Lua::Push(call, event->Contact.Normal);
					lua_setfield(call.State, -2, "Normal");
					Lua::Push(call, event->Contact.RelativeSpeed);
					lua_setfield(call.State, -2, "RelativeSpeed");
					Lua::Push(call, ScriptEntityIdentity{ event->Contact.Collider, Engine.GetHost().GetSceneGeneration() });
					lua_setfield(call.State, -2, "Collider");
					Lua::Push(call, ScriptEntityIdentity{ event->Contact.OtherCollider, Engine.GetHost().GetSceneGeneration() });
					lua_setfield(call.State, -2, "OtherCollider");
					++arguments;
				}
			}
			if (animation != nullptr)
			{
				// AnimationEvent {Name, Layer (1-based), Clip, Time} (Docs/Decisions/0034-m23-contract.md decision 31).
				lua_createtable(call.State, 0, 4);
				Lua::PushString(call, animation->Name);
				lua_setfield(call.State, -2, "Name");
				Lua::Push(call, animation->Layer + 1);
				lua_setfield(call.State, -2, "Layer");
				Lua::Push(call, animation->Clip);
				lua_setfield(call.State, -2, "Clip");
				Lua::Push(call, animation->Time);
				lua_setfield(call.State, -2, "Time");
				++arguments;
			}
			if (locale != nullptr)
			{
				// OnLocaleChanged(self, locale, previous) (M38, Docs/Decisions/0055-m38-runtime-locale.md decision 2).
				Lua::PushString(call, locale->Locale);
				Lua::PushString(call, locale->Previous);
				arguments += 2;
			}
			if (jointBreak != nullptr)
			{
				// OnJointBreak(self, force, torque) (M37, Docs/Decisions/0054-m37-joints.md decision 8).
				Lua::Push(call, jointBreak->Force);
				Lua::Push(call, jointBreak->Torque);
				arguments += 2;
			}
			if (passage != nullptr)
			{
				// OnNavPassageChanged(self, passage, open) (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3E).
				Lua::Push(call, ScriptEntityIdentity{ passage->Passage, Engine.GetHost().GetSceneGeneration() });
				Lua::Push(call, passage->Open);
				arguments += 2;
			}
			if (ropeBreak != nullptr)
			{
				// OnRopeBreak(self, tension) (M70, Docs/Decisions/0094-m70-ropes.md decision 3I).
				Lua::Push(call, ropeBreak->Tension);
				arguments += 1;
			}
			const auto result = Lua::ProtectedCall(call, arguments, 0);
			if (!result)
				return Lua::RaiseError(call, result.error());
			callbackFailure = result->Failure;
			return 0;
		};
		const auto result = RunNative(operation, ScriptExecutionOrigin::Gameplay, owner, callback);
		// Nested callbacks consume their own signals, so an outer callback only sees a Fail/Skip it raised itself.
		const bool testSignal = std::exchange(TestSignalRaised, outerSignal);
		const bool safetyFailure = (!result && result.error().GetCode() == ErrorCode::Timeout)
			|| (result && result->Failure && (result->Failure->Kind == ScriptErrorKind::Timeout || result->Failure->Kind == ScriptErrorKind::Memory))
			|| (callbackFailure && (callbackFailure->Kind == ScriptErrorKind::Timeout || callbackFailure->Kind == ScriptErrorKind::Memory));
		// Fail/Skip raised by this callback is a test control outcome that ends the running case, never an instance fault.
		// Other failures publish normally even while the case is already terminal.
		if (testSignal && !safetyFailure)
			return;
		if (!result)
			Publish(result.error(), key, callback);
		else if (result->Failure)
			Publish(*result->Failure, owner);
		else if (callbackFailure)
			Publish(*callbackFailure, owner);
	}

	void ScriptEngine::State::InvokePhysics(InstanceKey key, const PhysicsEvent& event, bool is2D)
	{
		ENGINE_CORE_ASSERT(key.Entity == event.Self, "A physics callback reaches an instance of its receiving entity");
		if (is2D)
		{
			// M21 (Docs/Decisions/0032-m21-contract.md decision 13): the 2D world's callbacks, the contact's vectors in the plane.
			switch (event.Type)
			{
				case PhysicsEventType::CollisionEnter: Invoke(key, "OnCollisionEnter2D", &event); return;
				case PhysicsEventType::CollisionExit:  Invoke(key, "OnCollisionExit2D", &event); return;
				case PhysicsEventType::TriggerEnter:   Invoke(key, "OnTriggerEnter2D", &event); return;
				case PhysicsEventType::TriggerExit:    Invoke(key, "OnTriggerExit2D", &event); return;
			}
			ENGINE_CORE_ASSERT(false, "Unknown 2D physics event");
			return;
		}
		switch (event.Type)
		{
			case PhysicsEventType::CollisionEnter: Invoke(key, "OnCollisionEnter", &event); return;
			case PhysicsEventType::CollisionExit:  Invoke(key, "OnCollisionExit", &event); return;
			case PhysicsEventType::TriggerEnter:   Invoke(key, "OnTriggerEnter", &event); return;
			case PhysicsEventType::TriggerExit:    Invoke(key, "OnTriggerExit", &event); return;
		}
		ENGINE_CORE_ASSERT(false, "Unknown physics event");
	}

	void ScriptEngine::State::InvokeAnimation(InstanceKey key, const AnimationEventRecord& event)
	{
		ENGINE_CORE_ASSERT(key.Entity == event.Entity, "An animation event reaches an instance of its Animator's entity");
		Invoke(key, "OnAnimationEvent", nullptr, false, &event);
	}

	void ScriptEngine::State::InvokeJointBreak(InstanceKey key, const PhysicsJointBreak& jointBreak)
	{
		ENGINE_CORE_ASSERT(key.Entity == jointBreak.Joint, "A joint's break reaches an instance of its joint's entity");
		Invoke(key, "OnJointBreak", nullptr, false, nullptr, nullptr, &jointBreak);
	}

	void ScriptEngine::State::InvokeRopeBreak(InstanceKey key, const PhysicsRopeBreak& ropeBreak)
	{
		ENGINE_CORE_ASSERT(key.Entity == ropeBreak.Rope, "A rope's break reaches an instance of its rope's entity");
		Invoke(key, "OnRopeBreak", nullptr, false, nullptr, nullptr, nullptr, nullptr, &ropeBreak);
	}

	void ScriptEngine::State::InvokeSubScene(InstanceKey key, bool loaded)
	{
		Invoke(key, loaded ? "OnSubSceneLoaded" : "OnSubSceneUnloaded");
	}

	void ScriptEngine::State::DeliverPhysics(const PhysicsEvent& event, bool is2D)
	{
		AssertOwner();
		// Every instance of the receiving entity, in slot order; each holds or discards its own events. A callback may
		// remove a later slot's instance, which then receives nothing.
		for (const InstanceKey key : InstancesOf(event.Self))
		{
			const auto found = Instances.find(key);
			if (found == Instances.end())
				continue;
			if (!found->second.Started || !found->second.PendingEvents.empty())
			{
				// Physics marks this side entered whether or not a script observes it, so dropping the event would leave a
				// later exit unpaired. Hold it (behind any earlier held event of either world or of an Animator) until the
				// instance has started; a removed or faulted instance discards its queue.
				if (!Engine.IsStopped() && !Engine.IsReadOnly() && !found->second.FaultDisabled && !found->second.DestroyPrepared
					&& found->second.Table != LUA_NOREF)
					found->second.PendingEvents.emplace_back(Detail::HeldPhysicsEvent{ .Event = event, .Is2D = is2D });
				continue;
			}
			InvokePhysics(key, event, is2D);
		}
	}

	void ScriptEngine::State::PublishPhysicsDiagnostic(const PhysicsDiagnostic& diagnostic, std::string_view callback)
	{
		AssertOwner();
		if (diagnostic.Severity != DiagnosticSeverity::Error)
			return;
		ScriptError error{};
		error.Kind = ScriptErrorKind::Runtime;
		error.Message = diagnostic.Code + ": " + diagnostic.Message;
		error.Callback = std::string(callback);
		error.Entity = diagnostic.Entity;
		// Physics already logged this diagnostic; retain script observability and policy without a second log entry. The
		// diagnostic belongs to the entity, not to one of its behaviours, so it names, and disables, the entity's first slot
		// that has an instance (a slot without a script has none), as an entity-addressed evaluation does; an entity without
		// an instance is named from the scene.
		const std::vector<InstanceKey> instances = InstancesOf(diagnostic.Entity);
		if (instances.empty())
		{
			if (const Entity entity = Engine.GetHost().GetScene().FindEntityByID(diagnostic.Entity))
				error.EntityName = entity.GetName();
		}
		const uint32_t slot = instances.empty() ? 0 : instances.front().Slot;
		Publish(std::move(error), { .Entity = diagnostic.Entity, .Case = CurrentOwner.Case, .Slot = slot }, false, true);
	}

	bool ScriptEngine::State::InvokeUi(InstanceKey key, const UiEvent& event)
	{
		// Invoke's eligibility, for a started instance only (decision 27: started, enabled instances receive UI events).
		if (Engine.IsStopped() || Engine.IsReadOnly())
			return false;
		const auto found = Instances.find(key);
		if (found == Instances.end() || found->second.FaultDisabled || found->second.Table == LUA_NOREF || found->second.DestroyPrepared
			|| !found->second.Active || !found->second.Created || !found->second.Started)
			return false;
		const Entity entity = Engine.GetHost().GetScene().FindEntityByID(key.Entity);
		if (!entity || !entity.IsActive())
			return false;
		const std::string_view callback = GetUiEventCallbackName(event.Kind);
		const int tableReference = found->second.Table;
		// As Invoke: instance work, whose tasks belong to the instance; the active case receives errors as attribution only.
		const ScriptTaskOwner owner{ .Entity = key.Entity, .Case = {}, .Slot = key.Slot };
		const bool outerSignal = std::exchange(TestSignalRaised, false);
		std::optional<ScriptError> callbackFailure;
		bool stop = false;
		const auto operation = [this, tableReference, callback, &event, &callbackFailure, &stop](ScriptCall& call) -> int
		{
			lua_getref(call.State, tableReference);
			const int self = lua_gettop(call.State);
			const std::string name(callback);
			lua_getfield(call.State, self, name.c_str());
			if (lua_isnil(call.State, -1))
				return 0;
			if (!lua_isfunction(call.State, -1))
				return Lua::RaiseError(call, "A lifecycle callback must be a function or nil");
			const Status counted = Engine.GetApi().RecordCallback(call, "Behaviour", callback, Engine.GetRunMode());
			if (!counted)
				return Lua::RaiseError(call, counted.error());
			lua_pushvalue(call.State, self);
			// The element is the event's target, which a callback earlier in the walk may have destroyed: its identity still
			// reads (the pending-destruction read rule) until the flush.
			Lua::Push(call, ScriptEntityIdentity{ event.Target, Engine.GetHost().GetSceneGeneration() });
			int arguments = 2;
			switch (event.Kind)
			{
				case UiEventKind::Click:
				case UiEventKind::Cancel:
					break;
				case UiEventKind::ValueChanged:
					if (event.HasNumber)
						Lua::Push(call, event.Number);
					else
						Lua::Push(call, event.Flag);
					++arguments;
					break;
				case UiEventKind::Focus:
				case UiEventKind::Hover:
					Lua::Push(call, event.Flag);
					++arguments;
					break;
				case UiEventKind::Scroll:
					Lua::Push(call, glm::vec3(event.Vector, 0.0f));
					++arguments;
					break;
				case UiEventKind::TextChanged:
				case UiEventKind::Submit:
				{
					// C22.3 (Docs/Decisions/0033-m22-contract.md decision 47): the input's Text as it is now, which an earlier
					// callback of the walk may have changed (read while the input is pending destruction too; empty when it
					// no longer holds a UiTextInput).
					const ConstEntity input = std::as_const(Engine.GetHost().GetScene()).FindReadableEntityByID(event.Target);
					const UiTextInputComponent* textInput = input.IsReadable() ? input.TryGetComponent<UiTextInputComponent>() : nullptr;
					Lua::PushString(call, textInput != nullptr ? std::string_view(textInput->Text) : std::string_view{});
					++arguments;
					break;
				}
			}
			const auto result = Lua::ProtectedCall(call, arguments, 1);
			if (!result)
				return Lua::RaiseError(call, result.error());
			callbackFailure = result->Failure;
			// Only the boolean true stops the event; nil, false and any other value let it bubble on.
			if (!result->Failure)
				stop = lua_isboolean(call.State, -1) && lua_toboolean(call.State, -1) != 0;
			return 0;
		};
		const auto result = RunNative(operation, ScriptExecutionOrigin::Gameplay, owner, callback);
		// As Invoke: a Fail or Skip raised by the callback ends the running case and is never an instance fault.
		const bool testSignal = std::exchange(TestSignalRaised, outerSignal);
		const bool safetyFailure = (!result && result.error().GetCode() == ErrorCode::Timeout)
			|| (result && result->Failure && (result->Failure->Kind == ScriptErrorKind::Timeout || result->Failure->Kind == ScriptErrorKind::Memory))
			|| (callbackFailure && (callbackFailure->Kind == ScriptErrorKind::Timeout || callbackFailure->Kind == ScriptErrorKind::Memory));
		if (testSignal && !safetyFailure)
			return false;
		if (!result)
			Publish(result.error(), key, callback);
		else if (result->Failure)
			Publish(*result->Failure, owner);
		else if (callbackFailure)
			Publish(*callbackFailure, owner);
		return result && !result->Failure && !callbackFailure && stop;
	}

	void ScriptEngine::State::DeliverPendingEvents()
	{
		if (std::none_of(Instances.begin(), Instances.end(), [](const auto& entry)
		{
			return !entry.second.PendingEvents.empty();
		}))
			return;
		// Held events are addressed to an entity, as live ones are (decision 17): they reach the entity's slots together, in
		// slot order, at the turn of its slot that comes first in (ExecutionOrder, canonical entity) order, as OnEnable and
		// OnDisable do. The snapshot is in (ExecutionOrder, canonical entity, slot) order, so an entity's first appearance in
		// it is its turn.
		std::vector<InstanceKey> snapshot;
		for (const InstanceKey key : OrderedInstances(false))
		{
			const auto found = Instances.find(key);
			if (found != Instances.end() && found->second.Started && !found->second.PendingEvents.empty())
				snapshot.push_back(key);
		}
		std::map<UUID, size_t> turns;
		for (const InstanceKey key : snapshot)
			turns.try_emplace(key.Entity, turns.size());
		std::ranges::sort(snapshot, [&turns](InstanceKey left, InstanceKey right)
		{
			const size_t leftTurn = turns.find(left.Entity)->second;
			const size_t rightTurn = turns.find(right.Entity)->second;
			return leftTurn != rightTurn ? leftTurn < rightTurn : left.Slot < right.Slot;
		});
		for (const InstanceKey key : snapshot)
		{
			const auto found = Instances.find(key);
			if (found == Instances.end() || !found->second.Started || found->second.PendingEvents.empty())
				continue;
			const uint64_t serial = found->second.Serial;
			const std::vector<HeldEvent> events = std::exchange(found->second.PendingEvents, {});
			for (const HeldEvent& event : events)
			{
				// A callback may remove, replace or fault this instance; its remaining held events are then discarded.
				const auto current = Instances.find(key);
				if (Engine.IsStopped() || current == Instances.end() || current->second.Serial != serial || current->second.FaultDisabled
					|| current->second.DestroyPrepared)
					break;
				if (const Detail::HeldPhysicsEvent* physics = std::get_if<Detail::HeldPhysicsEvent>(&event))
					InvokePhysics(key, physics->Event, physics->Is2D);
				else if (const AnimationEventRecord* animation = std::get_if<AnimationEventRecord>(&event))
					InvokeAnimation(key, *animation);
				else if (const PhysicsJointBreak* jointBreak = std::get_if<PhysicsJointBreak>(&event))
					InvokeJointBreak(key, *jointBreak);
				else if (const PhysicsRopeBreak* ropeBreak = std::get_if<PhysicsRopeBreak>(&event))
					InvokeRopeBreak(key, *ropeBreak);
				else
					InvokeSubScene(key, std::get<Detail::HeldSubSceneEvent>(event).Loaded);
			}
		}
	}

	void ScriptEngine::State::Phase(std::string_view callback)
	{
		AssertOwner();
		if (Engine.IsStopped() || Engine.IsReadOnly())
			return;
		const Status synchronized = Engine.SynchronizeInstances();
		if (!synchronized)
		{
			Publish(synchronized.error());
			return;
		}
		const auto snapshot = OrderedInstances(true);
		// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 2): while the world is paused only the behaviours that
		// run while it is paused receive the phase's callback; the others hold, as the world's systems do.
		const bool worldPaused = Engine.GetHost().GetFrameState().WorldPaused;
		for (const InstanceKey key : snapshot)
		{
			if (worldPaused)
			{
				const auto found = Instances.find(key);
				if (found == Instances.end() || !found->second.RunsWhileWorldPaused)
					continue;
			}
			Invoke(key, callback);
		}
	}

	bool ScriptEngine::State::UsesWorldClock(const ScriptTaskOwner& owner) const
	{
		if (!owner.Entity.IsValid())
			return false;
		const auto found = Instances.find({ owner.Entity, owner.Slot });
		return found == Instances.end() || !found->second.RunsWhileWorldPaused;
	}

	uint64_t ScriptEngine::State::GetClockTick(bool worldClock) const
	{
		const ScriptFrameState frame = Engine.GetHost().GetFrameState();
		// The held ticks never exceed the session's: the world's clock starts with the session's and only falls behind it.
		return worldClock ? frame.Tick - std::min(frame.WorldHeldTicks, frame.Tick) : frame.Tick;
	}

}
