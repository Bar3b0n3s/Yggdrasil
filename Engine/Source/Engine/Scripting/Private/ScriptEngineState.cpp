#include "EnginePCH.h"
#include "Engine/Scripting/Private/ScriptEngineState.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/NameComponent.h"
#include "Engine/Scene/Components/TagsComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scripting/Private/SandboxAccess.h"
#include "Engine/Scripting/ScriptLimits.h"
#include "Engine/Scripting/Watchdog.h"

#include <algorithm>
#include <format>
#include <limits>
#include <unordered_set>
#include <utility>

namespace Engine {

	ScriptEngine::State::State(ScriptEngine& engine)
		: Engine(engine)
	{
	}

	ScriptEngine::State::~State()
	{
		AssertOwner();
		if (Lookup.Connected != nullptr)
		{
			entt::registry& registry = Lookup.Connected->GetRegistry();
			registry.on_construct<NameComponent>().disconnect(&Lookup);
			registry.on_update<NameComponent>().disconnect(&Lookup);
			registry.on_construct<TagsComponent>().disconnect(&Lookup);
			registry.on_update<TagsComponent>().disconnect(&Lookup);
			Lookup.Connected->CloseStructureChangeList(Lookup.StructureChanges);
		}
		Scheduler.reset();
		if (Vm == nullptr)
			return;
		lua_State* state = Detail::SandboxAccess::MainCall(*Vm).State;
		for (const auto& [key, instance] : Instances)
		{
			static_cast<void>(key);
			if (instance.Table != LUA_NOREF)
				lua_unref(state, instance.Table);
		}
		for (const auto& [index, reference] : References)
		{
			static_cast<void>(index);
			if (reference.Root != LUA_NOREF)
				lua_unref(state, reference.Root);
		}
	}

	void ScriptEngine::State::AssertOwner() const
	{
		ENGINE_CORE_ASSERT(OwnerThread == std::this_thread::get_id(), "ScriptEngine must stay on its owner thread");
	}

	void ScriptEngine::State::RefreshLifecycleOrder()
	{
		const Scene& scene = Engine.GetHost().GetScene();
		const uint64_t revision = scene.GetStructureRevision();
		if (Instances.empty())
		{
			LifecycleOrder.clear();
			LifecycleRevision = revision;
			LifecycleDirty = false;
			return;
		}
		// M43: only a structural scene change (creation, destruction, reparenting, sibling order, enabling or disabling)
		// moves the canonical order or the entities in it, and it increments the structure revision; membership changes mark
		// the order dirty. A data write changes neither.
		if (!LifecycleDirty && revision == LifecycleRevision)
			return;
		// Every instance of an entity of the scene, in canonical entity order and slot order (the map's order per entity): the
		// instances' live entities sorted by canonical key (Scene::SortCanonical), which is the canonical order restricted to
		// them, so the refresh costs the instances, never the scene.
		std::vector<entt::entity> handles;
		for (const UUID id : SortedInstanceIDs())
		{
			if (const ConstEntity entity = scene.FindEntityByID(id); entity.IsValid())
				handles.push_back(entity.GetHandle());
		}
		scene.SortCanonical(handles);
		std::vector<InstanceKey> alive;
		for (const entt::entity handle : handles)
		{
			const UUID id = ConstEntity(handle, &scene).GetUUID();
			for (auto instance = Instances.lower_bound({ id, 0 }); instance != Instances.end() && instance->first.Entity == id; ++instance)
				alive.push_back(instance->first);
		}
		std::vector<InstanceKey> aliveSorted = alive;
		std::sort(aliveSorted.begin(), aliveSorted.end());
		// Scene destruction removes lookup/hierarchy entries immediately. Keep each removed instance at its last anchor
		// (the next surviving instance after it in the previous order, or the end), preserving their relative order.
		std::map<InstanceKey, std::vector<InstanceKey>> anchored;
		std::set<InstanceKey> placed;
		InstanceKey anchor{}; // the null entity, which no instance has: the end
		for (auto current = LifecycleOrder.rbegin(); current != LifecycleOrder.rend(); ++current)
		{
			if (std::binary_search(aliveSorted.begin(), aliveSorted.end(), *current))
				anchor = *current;
			else if (Instances.contains(*current) && placed.insert(*current).second)
				anchored[anchor].push_back(*current);
		}
		std::vector<std::pair<uint64_t, InstanceKey>> unanchored;
		for (const auto& [key, instance] : Instances)
		{
			if (!std::binary_search(aliveSorted.begin(), aliveSorted.end(), key) && !placed.contains(key))
				unanchored.emplace_back(instance.Serial, key);
		}
		std::sort(unanchored.begin(), unanchored.end());
		LifecycleOrder.clear();
		const auto emitAnchored = [this, &anchored](InstanceKey key)
		{
			const auto found = anchored.find(key);
			if (found != anchored.end())
				LifecycleOrder.insert(LifecycleOrder.end(), found->second.rbegin(), found->second.rend());
		};
		for (const InstanceKey key : alive)
		{
			emitAnchored(key);
			LifecycleOrder.push_back(key);
		}
		emitAnchored(InstanceKey{});
		for (const auto& [serial, key] : unanchored)
		{
			static_cast<void>(serial);
			LifecycleOrder.push_back(key);
		}
		LifecycleRevision = revision;
		LifecycleDirty = false;
	}

	std::vector<UUID> ScriptEngine::State::SortedInstanceIDs() const
	{
		std::vector<UUID> result;
		result.reserve(Instances.size());
		for (const auto& [key, instance] : Instances)
		{
			static_cast<void>(instance);
			// std::map iterates in key order, so an entity's slots are adjacent.
			if (result.empty() || result.back() != key.Entity)
				result.push_back(key.Entity);
		}
		return result;
	}

	void ScriptEngine::State::SceneLookup::OnNameOrTagsWritten(entt::registry& registry, entt::entity entity)
	{
		// A whole build pending reads every name and tag anyway. Past the change lists' bound (four entries an entity of the
		// scene, at least 4,096: the W65.1 review's finding 2) the next lookup builds whole, so a game that spawns without
		// looking anything up keeps no growing record.
		if (Whole)
			return;
		const IDComponent* id = registry.try_get<IDComponent>(entity);
		if (id == nullptr || !WrittenSet.insert(id->ID).second)
			return;
		Written.push_back(id->ID);
		if (Written.size() > std::max<size_t>(4096, 4 * Connected->GetEntityCount()))
		{
			Whole = true;
			Written = {};
			WrittenSet = {};
		}
	}

	namespace {

		using LookupIndex = std::map<std::string, std::vector<UUID>, std::less<>>;

		// M65: `id` taken out of the bucket `key` (a bucket left empty goes).
		void Unlist(LookupIndex& index, std::string_view key, UUID id)
		{
			const auto bucket = index.find(key);
			if (bucket == index.end())
				return;
			std::erase(bucket->second, id);
			if (bucket->second.empty())
				index.erase(bucket);
		}

		// M65: `entity` put into the bucket `key` at its canonical position, once.
		void List(const Scene& scene, LookupIndex& index, std::string_view key, ConstEntity entity)
		{
			auto bucket = index.find(key);
			if (bucket == index.end())
				bucket = index.emplace(std::string(key), std::vector<UUID>{}).first;
			std::vector<UUID>& ids = bucket->second;
			const CanonicalKey position = scene.GetCanonicalKey(entity);
			const auto at = std::ranges::lower_bound(ids, position, {}, [&scene](UUID id)
			{
				return scene.GetCanonicalKey(scene.FindEntityByID(id));
			});
			if (at == ids.end() || *at != entity.GetUUID())
				ids.insert(at, entity.GetUUID());
		}

	}

	std::span<const UUID> ScriptEngine::State::FindSceneEntities(std::string_view name, bool tags)
	{
		Scene& scene = Engine.GetHost().GetScene();
		if (Lookup.Connected == nullptr)
		{
			entt::registry& registry = scene.GetRegistry();
			registry.on_construct<NameComponent>().connect<&SceneLookup::OnNameOrTagsWritten>(Lookup);
			registry.on_update<NameComponent>().connect<&SceneLookup::OnNameOrTagsWritten>(Lookup);
			registry.on_construct<TagsComponent>().connect<&SceneLookup::OnNameOrTagsWritten>(Lookup);
			registry.on_update<TagsComponent>().connect<&SceneLookup::OnNameOrTagsWritten>(Lookup);
			Lookup.StructureChanges = scene.OpenStructureChangeList();
			Lookup.Connected = &scene;
			Lookup.Whole = true;
		}
		ENGINE_CORE_ASSERT(Lookup.Connected == &scene, "The script engine's host changed its scene; the VM's scene is fixed");
		const Scene& entities = scene;
		// M65 (decision 3C): what changed since the last lookup. A move changes canonical order, so the index is built whole.
		std::vector<StructureChange> changes;
		if (!scene.TakeStructureChanges(Lookup.StructureChanges, changes) || std::ranges::any_of(changes, [](const StructureChange& change)
		{
			return change.Kind == StructureChangeKind::Moved;
		}))
			Lookup.Whole = true;
		const auto unlist = [this](UUID id)
		{
			const auto listed = Lookup.Listed.find(id);
			if (listed == Lookup.Listed.end())
				return;
			Unlist(Lookup.Names, listed->second.first, id);
			for (const std::string& tag : listed->second.second)
				Unlist(Lookup.Tags, tag, id);
			Lookup.Listed.erase(listed);
		};
		const auto list = [this, &entities](ConstEntity entity)
		{
			std::vector<std::string> listedTags;
			List(entities, Lookup.Names, entity.GetName(), entity);
			for (const std::string& tag : entity.GetTags())
			{
				List(entities, Lookup.Tags, tag, entity);
				listedTags.push_back(tag);
			}
			Lookup.Listed.insert_or_assign(entity.GetUUID(), std::make_pair(std::string(entity.GetName()), std::move(listedTags)));
		};
		if (Lookup.Whole)
		{
			ENGINE_PROFILE_SCOPE("ScriptEngine::RebuildSceneLookup");
			// An entity is listed once under each key it holds, so a bucket's last entry tells whether it is listed already.
			const auto add = [](LookupIndex& index, std::string_view key, UUID id)
			{
				auto entry = index.find(key);
				if (entry == index.end())
					entry = index.emplace(std::string(key), std::vector<UUID>{}).first;
				if (entry->second.empty() || entry->second.back() != id)
					entry->second.push_back(id);
			};
			Lookup.Names.clear();
			Lookup.Tags.clear();
			Lookup.Listed.clear();
			for (const UUID id : entities.GetCanonicalOrder())
			{
				const ConstEntity entity = entities.FindEntityByID(id);
				add(Lookup.Names, entity.GetName(), id);
				for (const std::string& tag : entity.GetTags())
					add(Lookup.Tags, tag, id);
				const std::span<const std::string> held = entity.GetTags();
				Lookup.Listed.emplace(id, std::make_pair(std::string(entity.GetName()), std::vector<std::string>(held.begin(), held.end())));
			}
			Lookup.Whole = false;
			++Lookup.Rebuilds;
		}
		else if (!changes.empty() || !Lookup.Written.empty())
		{
			// The destroyed entities' entries first, then those of the created, renamed and retagged ones still in the scene,
			// each put back at its canonical place (an entity destroyed and created again with its id, as an island placed
			// again, is listed anew).
			std::vector<UUID> relisted;
			for (const StructureChange& change : changes)
			{
				if (change.Kind == StructureChangeKind::Destroyed)
				{
					unlist(change.Entity);
					++Lookup.Updates;
				}
				else if (change.Kind == StructureChangeKind::Created)
				{
					relisted.push_back(change.Entity);
				}
			}
			relisted.insert(relisted.end(), Lookup.Written.begin(), Lookup.Written.end());
			std::unordered_set<UUID> done;
			for (const UUID id : relisted)
			{
				const ConstEntity entity = entities.FindEntityByID(id);
				if (!entity.IsValid() || !done.insert(id).second)
					continue;
				unlist(id);
				list(entity);
				++Lookup.Updates;
			}
		}
		Lookup.Written.clear();
		Lookup.WrittenSet.clear();
		const LookupIndex& index = tags ? Lookup.Tags : Lookup.Names;
		const auto found = index.find(name);
		if (found == index.end())
			return {};
		return found->second;
	}

	std::vector<ScriptEngine::State::InstanceKey> ScriptEngine::State::InstancesOf(UUID entity) const
	{
		std::vector<InstanceKey> result;
		for (auto instance = Instances.lower_bound({ entity, 0 }); instance != Instances.end() && instance->first.Entity == entity; ++instance)
			result.push_back(instance->first);
		return result;
	}

	int ScriptEngine::State::FindLiveTable(InstanceKey key) const
	{
		const auto found = Instances.find(key);
		return found == Instances.end() || found->second.DestroyPrepared ? LUA_NOREF : found->second.Table;
	}

	std::vector<ScriptEngine::State::InstanceKey> ScriptEngine::State::OrderedInstances(bool startedOnly)
	{
		RefreshLifecycleOrder();
		Scene& scene = Engine.GetHost().GetScene();
		std::vector<std::pair<int32_t, InstanceKey>> eligible;
		for (const InstanceKey key : LifecycleOrder)
		{
			const auto instance = Instances.find(key);
			if (instance == Instances.end() || instance->second.FaultDisabled || instance->second.DestroyPrepared || !instance->second.Active
				|| (startedOnly && !instance->second.Started))
				continue;
			const Entity entity = scene.FindEntityByID(key.Entity);
			if (entity && entity.IsActive())
				eligible.emplace_back(instance->second.Order, key);
		}
		// LifecycleOrder lists surviving instances in canonical entity order and slot order, so a stable sort gives
		// (ExecutionOrder, canonical entity, slot).
		std::stable_sort(eligible.begin(), eligible.end(), [](const auto& left, const auto& right)
		{
			return left.first < right.first;
		});
		std::vector<InstanceKey> result;
		result.reserve(eligible.size());
		for (const auto& [order, key] : eligible)
		{
			static_cast<void>(order);
			result.push_back(key);
		}
		return result;
	}

	std::map<ScriptEngine::State::InstanceKey, ScriptEngine::State::Instance>::iterator ScriptEngine::State::EraseInstance(
		std::map<InstanceKey, Instance>::iterator instance)
	{
		if (instance->second.Table != LUA_NOREF)
			lua_unref(Detail::SandboxAccess::MainCall(*Vm).State, instance->second.Table);
		LifecycleDirty = true;
		return Instances.erase(instance);
	}

	int ScriptEngine::State::InvokeNative(ScriptCall& call)
	{
		ENGINE_CORE_VERIFY(call.Engine != nullptr && call.Engine->m_State->NativeOperation != nullptr,
			"Missing protected engine operation");
		return (*call.Engine->m_State->NativeOperation)(call);
	}

	Result<ScriptCallResult> ScriptEngine::State::RunNative(const std::function<int(ScriptCall&)>& operation,
		ScriptExecutionOrigin origin, ScriptTaskOwner owner, std::string_view callback)
	{
		AssertOwner();
		if (Vm == nullptr || Stopped)
			return MakeError(ErrorCode::InvalidState, "The script engine has stopped");
		ENGINE_TRY(Detail::SandboxAccess::EnterProtected(*Vm, origin));
		struct ExecutionScope
		{
			State& StateOwner;
			const std::function<int(ScriptCall&)>* PreviousOperation = nullptr;
			ScriptTaskOwner PreviousOwner{};
			lua_State* PreviousThread = nullptr;
			bool HasContext = false;
			~ExecutionScope()
			{
				StateOwner.NativeOperation = PreviousOperation;
				StateOwner.CurrentOwner = PreviousOwner;
				StateOwner.ActiveThread = PreviousThread;
				if (HasContext)
					Detail::SandboxAccess::PopContext(*StateOwner.Vm);
				Detail::SandboxAccess::LeaveProtected(*StateOwner.Vm);
			}
		} scope{ *this, NativeOperation, CurrentOwner, ActiveThread, false };
		NativeOperation = &operation;
		CurrentOwner = owner;
		Detail::SandboxExecutionContext context{};
		context.Callback = std::string(callback);
		context.Entity = owner.Entity;
		context.Tick = Engine.GetHost().GetFrameState().Tick;
		const auto instance = Instances.find({ owner.Entity, owner.Slot });
		if (instance != Instances.end())
		{
			context.Script = instance->second.Script != nullptr ? instance->second.Script->SourceMap.Path : std::string();
			context.EntityName = instance->second.Name;
		}
		ENGINE_TRY(Detail::SandboxAccess::PushContext(*Vm, context));
		scope.HasContext = true;
		ENGINE_TRY_ASSIGN(auto call, Detail::SandboxAccess::ThreadCall(*Vm, ActiveThread != nullptr ? ActiveThread : Detail::SandboxAccess::MainCall(*Vm).State));
		ActiveThread = call.State;
		call.MemberName = callback;
		return Lua::ProtectedCall(call, &State::InvokeNative);
	}

	void ScriptEngine::State::LogScriptError(const ScriptError& occurrence, bool answeredToCaller)
	{
		// Physics logs before notifying its listener. Other errors log here; host histories are data-only copies.
		LogContext context = LogContextScope::GetCurrent();
		context.Tick = occurrence.Tick;
		context.Entity = occurrence.Entity;
		context.ScriptFile = occurrence.Script;
		context.ScriptLine = occurrence.Line;
		context.AnsweredToCaller = answeredToCaller;
		const LogContextScope scope(context);
		std::string message = std::format("{}: {}", ScriptErrorKindToString(occurrence.Kind), occurrence.Message);
		if (!occurrence.Callback.empty())
			message += std::format("\nCallback: {}", occurrence.Callback);
		if (!occurrence.EntityName.empty())
			message += std::format("\nEntity: {} ({})", occurrence.EntityName, occurrence.Entity);
		for (const ScriptTraceFrame& frame : occurrence.Traceback)
			message += std::format("\n  at {}:{} ({})", frame.Script, frame.Line, frame.Function);
		const int line = static_cast<int>(std::min(occurrence.Line, static_cast<uint32_t>(std::numeric_limits<int>::max())));
		Detail::LogWrite(LogChannel::Script, LogLevel::Error, occurrence.Script.c_str(), line, occurrence.Callback.c_str(), "{}", message);
	}

	void ScriptEngine::State::Publish(ScriptError error, ScriptTaskOwner owner, bool caseBody, bool alreadyLogged, FaultPolicy policy)
	{
		const bool nested = Vm != nullptr && Detail::SandboxAccess::GetWatchdog(*Vm)->GetDepth() != 0;
		if (nested && (error.Kind == ScriptErrorKind::Timeout || error.Kind == ScriptErrorKind::Memory))
		{
			// Safety faults remain latched across nested protected entries. The outer owner publishes once after unwind, so a
			// latched evaluation fault is published as ReportOnly publishes it: the outer entry fails with it too.
			if (!PendingSafetyFailure.has_value())
				PendingSafetyFailure = PendingFailure{ std::move(error), owner, caseBody, policy == FaultPolicy::CallerOnly ? FaultPolicy::ReportOnly : policy };
			return;
		}
		if (!nested && PendingSafetyFailure.has_value())
		{
			error = std::move(PendingSafetyFailure->Error);
			owner = PendingSafetyFailure->Owner;
			caseBody = PendingSafetyFailure->CaseBody;
			policy = PendingSafetyFailure->Policy;
			PendingSafetyFailure.reset();
			alreadyLogged = false;
		}
		if (!error.Entity.IsValid())
			error.Entity = owner.Entity;
		// The owner is the instance whose callback, task or evaluation raised the error, so an error of the owner's entity
		// names the owner's slot; an error naming another entity keeps the slot it carries.
		if (error.Entity.IsValid() && error.Entity == owner.Entity)
			error.Slot = owner.Slot;
		error.Tick = Engine.GetHost().GetFrameState().Tick;
		const auto instance = error.Entity.IsValid() ? Instances.find({ error.Entity, error.Slot }) : Instances.end();
		if (instance != Instances.end())
		{
			if (error.EntityName.empty())
				error.EntityName = instance->second.Name;
		}
		// An external evaluation is not a callback of the addressed instance (§11.7 disables only the faulting instance).
		// Its failure is recorded and logged, but never attributed to the behaviour's file, disables it or cancels its tasks.
		if (instance != Instances.end() && policy == FaultPolicy::DisableInstance)
		{
			if (error.Script.empty() && instance->second.Script != nullptr)
				error.Script = instance->second.Script->SourceMap.Path;
			instance->second.FaultDisabled = true;
			instance->second.PendingEvents.clear();
			if (Scheduler != nullptr)
				Scheduler->CancelInstance(error.Entity, error.Slot);
			if (error.Kind == ScriptErrorKind::Memory && instance->second.Table != LUA_NOREF && !nested)
			{
				lua_unref(Detail::SandboxAccess::MainCall(*Vm).State, instance->second.Table);
				instance->second.Table = LUA_NOREF;
			}
		}
		Recover();
		const bool fatal = Vm != nullptr && Vm->IsStopped();
		if (policy == FaultPolicy::CallerOnly && !fatal)
		{
			// The caller's own error (ADR 0038, friction F01): logged and returned to it, never the game's script error, and its
			// entry marked so that the response's "_meta" diagnostics, which the error data already answers, leave it out (F13).
			BoundScriptError(error);
			if (!alreadyLogged)
				LogScriptError(error, true);
			CallerFailure = std::move(error);
			return;
		}
		const ScriptError occurrence = Engine.m_Errors.Add(std::move(error));
		if (!alreadyLogged)
			LogScriptError(occurrence, false);
		// Only a nonfatal error outside the case body can be claimed. Past the cap it cannot, and the runner reports it as
		// an unexpected error of the case.
		const ScriptReference currentCase = !owner.Case.IsNull() ? owner.Case : ActiveCase;
		if (!currentCase.IsNull() && !fatal && !caseBody && ObservedErrors.size() < MaxScriptTestUnclaimedErrors)
			ObservedErrors.push_back({ currentCase, occurrence });
		Engine.GetHost().OnScriptError(occurrence, fatal);
		if (TestHost != nullptr)
			TestHost->OnScriptError(occurrence, fatal);
		// Test runs never pause: the runner owns time, so Editor, Release and Dist runs observe the same audio and alpha.
		// External evaluations report their failure to the caller and leave the running game's time untouched.
		if (Engine.m_Specification.Settings.PauseOnError && Engine.GetHost().GetEnvironment().IsEditor && !Engine.IsTestMode()
			&& policy == FaultPolicy::DisableInstance)
			Engine.GetHost().RequestPause();
		if (fatal)
		{
			Stopped = true;
			if (Scheduler != nullptr)
				Scheduler->CancelAll();
		}
	}

	void ScriptEngine::State::Publish(const Error& error, InstanceKey instance, std::string_view callback)
	{
		ScriptError report{};
		report.Kind = error.GetCode() == ErrorCode::CompileFailed ? ScriptErrorKind::Compile
			: error.GetCode() == ErrorCode::Timeout               ? ScriptErrorKind::Timeout
																  : ScriptErrorKind::Runtime;
		report.Message = error.ToString();
		report.Entity = instance.Entity;
		report.Slot = instance.Slot;
		report.Callback = std::string(callback);
		const ErrorLocation& location = error.GetLocation();
		report.Script = location.File;
		report.Line = location.Line;
		report.Column = location.Column;
		report.JsonPointer = location.JsonPointer.value_or("");
		Publish(std::move(report), { .Entity = instance.Entity, .Case = CurrentOwner.Case, .Slot = instance.Slot });
	}

	void ScriptEngine::State::Recover()
	{
		if (Vm == nullptr || Stopped || !Vm->GetMemoryState().NeedsRecovery)
			return;
		// A nested failure cannot collect/reset the VM while an outer native/Luau frame is still live.
		if (Detail::SandboxAccess::GetWatchdog(*Vm)->GetDepth() != 0)
			return;
		const Status recovered = Detail::SandboxAccess::RecoverMemory(*Vm);
		if (!recovered)
		{
			Stopped = true;
			if (Scheduler != nullptr)
				Scheduler->CancelAll();
		}
	}

	ScriptReference ScriptEngine::State::Retain(lua_State* state, int index, ReferenceKind kind)
	{
		ENGINE_CORE_VERIFY(NextReference != std::numeric_limits<uint64_t>::max(), "Script reference space exhausted");
		const ScriptReference id{ Engine.GetGeneration(), NextReference++ };
		Reference reference{};
		reference.Kind = kind;
		reference.Root = lua_ref(state, index);
		References.emplace(id.Index, reference);
		return id;
	}

	Result<ScriptEngine::State::Reference*> ScriptEngine::State::FindReference(ScriptReference reference, ReferenceKind kind)
	{
		if (reference.IsNull() || reference.VMGeneration != Engine.GetGeneration())
			return MakeError(ErrorCode::InvalidArgument, "The reference belongs to a different script VM");
		const auto found = References.find(reference.Index);
		if (found == References.end() || found->second.Kind != kind || found->second.Cancelled)
			return MakeError(ErrorCode::InvalidArgument, "The script reference is released or has the wrong kind");
		return &found->second;
	}

	ScriptEngine::State::Reference* ScriptEngine::State::FindThread(lua_State* state)
	{
		const auto thread = ThreadReferences.find(state);
		if (thread == ThreadReferences.end())
			return nullptr;
		const auto found = References.find(thread->second);
		ENGINE_CORE_ASSERT(found != References.end() && found->second.Thread == state,
			"A live coroutine's reference was released without discarding its thread");
		return found != References.end() ? &found->second : nullptr;
	}

	void ScriptEngine::State::DiscardThreadContents(Reference& reference)
	{
		ENGINE_CORE_ASSERT(!reference.Running, "An executing coroutine must unwind before releasing its roots");
		const auto wait = reference.Wait;
		reference.Wait.reset();
		if (wait.has_value())
		{
			if (wait->Kind == Detail::ScriptWaitKind::Audio && TestHost != nullptr)
				TestHost->CancelAudioCapture();
			Release(wait->Predicate);
		}
		if (reference.Root != LUA_NOREF)
			lua_unref(Detail::SandboxAccess::MainCall(*Vm).State, reference.Root);
		reference.Root = LUA_NOREF;
		if (reference.Thread != nullptr)
			ThreadReferences.erase(reference.Thread);
		reference.Thread = nullptr;
	}

	void ScriptEngine::State::Release(ScriptReference reference)
	{
		if (Vm == nullptr || reference.VMGeneration != Engine.GetGeneration())
			return;
		const auto found = References.find(reference.Index);
		if (found == References.end())
			return;
		if (found->second.Running)
		{
			found->second.Cancelled = true;
			return;
		}
		DiscardThreadContents(found->second);
		References.erase(found);
	}

}
