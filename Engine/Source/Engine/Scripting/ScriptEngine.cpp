#include "EnginePCH.h"
#include "Engine/Scripting/ScriptEngine.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationPassages.h"
#include "Engine/Scripting/Private/BindingRegistration.h"
#include "Engine/Scripting/Private/SandboxAccess.h"
#include "Engine/Scripting/Private/ScriptEngineState.h"
#include "Engine/Scripting/Private/ScriptSlots.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <lua.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace {

		// Counts one level of a nested call for its scope: increments `depth` and decrements it at the scope's end (the
		// creation depth of NotifyCreated, the synchronization depth of SynchronizeInstances). The counter outlives it.
		class DepthScope
		{
		public:
			explicit DepthScope(uint32_t& depth)
				: m_Depth(depth)
			{
				++m_Depth;
			}
			~DepthScope() { --m_Depth; }
			DepthScope(const DepthScope&) = delete;
			DepthScope& operator=(const DepthScope&) = delete;
		private:
			uint32_t& m_Depth; // documented back-reference
		};

		// One list of ReadInstanceValues' result, kept to the MaxScriptInstanceValues byte-wise smallest keys while it is
		// filled, so a huge table costs at most twice that many entries of host memory, and none of the VM's.
		struct InstanceValueList
		{
			std::vector<ScriptInstanceValue> Values{};
			bool Truncated = false;

			void Add(ScriptInstanceValue value)
			{
				Values.push_back(std::move(value));
				if (Values.size() >= 2 * MaxScriptInstanceValues)
					Trim();
			}

			void Trim()
			{
				if (Values.size() <= MaxScriptInstanceValues)
					return;
				const auto limit = Values.begin() + static_cast<std::ptrdiff_t>(MaxScriptInstanceValues);
				std::ranges::nth_element(Values, limit, {}, &ScriptInstanceValue::Key);
				Values.erase(limit, Values.end());
				Truncated = true;
			}

			// The kept values, byte-wise by key (a Lua table's keys are unique, so the order is total).
			[[nodiscard]] std::vector<ScriptInstanceValue> Finish()
			{
				Trim();
				std::ranges::sort(Values, {}, &ScriptInstanceValue::Key);
				return std::move(Values);
			}
		};

	}

	namespace Utils {

		struct ScriptEvaluationOwnerScope
		{
			ScriptTaskOwner& Owner;
			ScriptTaskOwner Previous{};

			ScriptEvaluationOwnerScope(ScriptTaskOwner& owner, ScriptTaskOwner next)
				: Owner(owner), Previous(owner)
			{
				Owner = next;
			}
			~ScriptEvaluationOwnerScope() { Owner = Previous; }
		};

		// Finite components as a JSON array of numbers (reflection's spelling of a vector, a Color or a Quat); null when any
		// component is not finite.
		template<size_t Count>
		static VariantValue MakeComponentsValue(const std::array<float, Count>& components)
		{
			Json array = Json::array();
			for (const float component : components)
			{
				if (!std::isfinite(component))
					return VariantValue();
				array.push_back(static_cast<double>(component));
			}
			return VariantValue(std::move(array));
		}

		// The value at `index` of `state` as ReadInstanceValues reports it (ScriptEngine.h): read by its type, never converted
		// (Luau's lua_tolstring would turn a number into a string in place) and never through a metamethod; the type names are
		// Luau's static ones and the userdata names its registry's own interned strings, so nothing is pushed or allocated.
		static ScriptInstanceValue ReadInstanceValue(lua_State* state, int index, std::string key)
		{
			ScriptInstanceValue result{ .Key = std::move(key), .TypeName = {}, .Value = {} };
			const int type = lua_type(state, index);
			result.TypeName = lua_typename(state, type);
			switch (type)
			{
				case LUA_TBOOLEAN:
					result.Value = VariantValue(Json(lua_toboolean(state, index) != 0));
					break;
				case LUA_TNUMBER:
				{
					const double number = lua_tonumber(state, index);
					if (std::isfinite(number))
						result.Value = VariantValue(Json(number));
					break;
				}
				case LUA_TSTRING:
				{
					size_t length = 0;
					const char* text = lua_tolstring(state, index, &length);
					const std::string_view view(text, length);
					if (IsValidUtf8(view))
						result.Value = VariantValue(Json(std::string(view)));
					break;
				}
				case LUA_TVECTOR:
				{
					const float* vector = lua_tovector(state, index);
					result.Value = MakeComponentsValue(std::array{ vector[0], vector[1], vector[2] });
					break;
				}
				case LUA_TUSERDATA:
				{
					const int tag = lua_userdatatag(state, index);
					if (tag < 0 || tag >= LUA_UTAG_LIMIT)
						break;
					result.TypeName = lua_getuserdataname(state, tag);
					const void* payload = lua_touserdatatagged(state, index, tag);
					switch (static_cast<Detail::ScriptValueTag>(tag))
					{
						case Detail::ScriptValueTag::Entity:
							result.Value = VariantValue(Json(static_cast<const ScriptEntityIdentity*>(payload)->ID.ToString()));
							break;
						case Detail::ScriptValueTag::AssetRef:
							result.Value = VariantValue(Json(static_cast<const AssetHandle*>(payload)->ToString()));
							break;
						case Detail::ScriptValueTag::Color:
						{
							const glm::vec4& color = *static_cast<const glm::vec4*>(payload);
							result.Value = MakeComponentsValue(std::array{ color.r, color.g, color.b, color.a });
							break;
						}
						case Detail::ScriptValueTag::Quat:
						{
							const glm::quat& rotation = *static_cast<const glm::quat*>(payload);
							result.Value = MakeComponentsValue(std::array{ rotation.x, rotation.y, rotation.z, rotation.w });
							break;
						}
						default:
							break; // a component proxy, a RandomGenerator, a TaskHandle: named, with no value
					}
					break;
				}
				default:
					break; // a table, a function, a thread, a buffer: named, with no value
			}
			return result;
		}

		// The string key at `index` of `state`, or nullopt for a key of another type (which is never converted).
		static std::optional<std::string_view> ReadStringKey(lua_State* state, int index)
		{
			if (lua_type(state, index) != LUA_TSTRING)
				return std::nullopt;
			size_t length = 0;
			const char* text = lua_tolstring(state, index, &length);
			return std::string_view(text, length);
		}

	}

	ScriptEngine::ScriptEngine(ConstructionKey /*key*/, const ScriptEngineSpecification& specification)
		: m_Specification(specification), m_Locale(specification.Locale)
	{
		m_State = CreateScope<State>(*this);
		m_State->TestHost = specification.TestHost;
	}

	ScriptEngine::~ScriptEngine()
	{
		Stop();
		// State teardown needs the specification and error stream, which otherwise die before the first member.
		m_State.reset();
	}

	Result<Scope<ScriptEngine>> ScriptEngine::Create(const ScriptEngineSpecification& specification)
	{
		if (specification.Host == nullptr || specification.Api == nullptr || specification.Settings.MemoryLimitMB == 0
			|| specification.Settings.CallbackBudgetMs == 0 || specification.Host->GetSceneGeneration() == 0
			|| (specification.Mode != RunModes::Editor && specification.Mode != RunModes::Release && specification.Mode != RunModes::Dist)
			|| (specification.TestHost != nullptr && !specification.TestMode))
			return MakeError(ErrorCode::InvalidArgument, "ScriptEngine needs a host, registry, valid limits and one run mode");
		if (!Detail::IsScriptingRuntimeInitialized() || !specification.Api->IsFrozen())
			return MakeError(ErrorCode::InvalidState, "ScriptEngine needs process scripting startup and a frozen API registry");
		ENGINE_TRY(specification.Api->Freeze(specification.Host->GetTypes()));
		auto engine = CreateScope<ScriptEngine>(ConstructionKey{}, specification);
		SandboxSpecification vm{};
		vm.Mode = SandboxMode::Runtime;
		vm.MemoryLimitMB = specification.Settings.MemoryLimitMB;
		vm.CallbackBudgetMs = specification.Settings.CallbackBudgetMs;
		vm.IsTestRun = specification.TestMode;
		vm.ReadOnly = specification.ReadOnly;
		vm.ClockSeconds = specification.ClockSeconds;
		vm.CpuClockSeconds = specification.CpuClockSeconds;
		vm.Host = specification.Host;
		vm.Engine = engine.get();
		vm.Api = specification.Api;
		vm.RandomStream = &specification.Host->GetRandom();
		vm.CookedModules = [host = specification.Host](const VfsPath& path) -> Result<Ref<const ScriptData>>
		{
			AssetManager* assets = host->GetAssets();
			if (assets == nullptr)
				return MakeError(ErrorCode::NotFound, "No asset manager supplies required scripts");
			const auto handle = assets->Resolve(path.GetScheme() == "project" ? path.GetPath() : path.ToString());
			if (!handle)
				return MakeError(ErrorCode::NotFound, "Required script '{}' is not registered", path.ToString());
			ENGINE_TRY_ASSIGN(auto asset, assets->Load(*handle));
			auto script = AssetCast<ScriptData>(asset);
			if (script == nullptr)
				return MakeError(ErrorCode::Validation, "The required asset '{}' is not a script", path.ToString());
			return script;
		};
		ENGINE_TRY_ASSIGN(auto sandbox, Sandbox::Create(vm));
		engine->m_State->Vm = std::move(sandbox);
		engine->m_State->Scheduler = CreateScope<TaskScheduler>(*engine);
		return engine;
	}

	Status ScriptEngine::InitializeInstances()
	{
		m_State->AssertOwner();
		if (m_State->Initialized || IsStopped())
			return MakeError(ErrorCode::InvalidState, "Script instances are already initialized or the engine stopped");
		m_State->Initialized = true;
		return m_State->CreateInstances(m_State->MissingInstances(GetHost().GetScene().GetCanonicalOrder()));
	}

	Status ScriptEngine::SynchronizeInstances()
	{
		m_State->AssertOwner();
		if (!m_State->Initialized || IsStopped())
			return MakeError(ErrorCode::InvalidState, "Script instances are not running");
		const DepthScope depth(m_State->SynchronizationDepth);
		const bool outermost = m_State->SynchronizationDepth == 1;
		Scene& scene = GetHost().GetScene();
		m_State->RefreshLifecycleOrder();
		// Only entities with a Script component and existing instances can change, so only those are visited, in canonical
		// order. The refreshed lifecycle order already lists every instance canonically; only when a scripted entity may need
		// a new instance are the candidates sorted by canonical key (M43: never a scene walk). Large scenes with few scripts
		// therefore cost no per-entity work.
		using InstanceKey = State::InstanceKey;
		const auto mayCreate = [this](Entity entity, InstanceKey key)
		{
			return entity.IsActive() || !m_State->DisabledHistory.contains(key);
		};
		entt::registry& registry = scene.GetRegistry();
		std::vector<UUID> unplaced;
		// M43: the Script view's entities and, below, the entities this synchronization visits count in the scene's
		// EntitiesVisited.
		size_t visited = 0;
		for (const entt::entity handle : registry.view<const ScriptComponent>())
		{
			++visited;
			const UUID id = registry.get<const IDComponent>(handle).ID;
			const ScriptComponent& component = registry.get<const ScriptComponent>(handle);
			for (uint32_t slot = 0; slot < Detail::GetScriptSlotCount(component); ++slot)
			{
				const InstanceKey key{ id, slot };
				if (!Detail::GetScriptSlot(component, slot).Script.IsValid() || m_State->Instances.contains(key))
					continue;
				const Entity entity = scene.FindEntityByID(id);
				if (!entity)
					break;
				if (mayCreate(entity, key))
				{
					unplaced.push_back(id);
					break;
				}
			}
		}
		std::vector<UUID> snapshot;
		if (unplaced.empty())
		{
			// The refreshed lifecycle order keeps an entity's slots together; removed instances in it are skipped below.
			for (const InstanceKey key : m_State->LifecycleOrder)
			{
				if (snapshot.empty() || snapshot.back() != key.Entity)
					snapshot.push_back(key.Entity);
			}
		}
		else
		{
			std::vector<UUID> candidates = m_State->SortedInstanceIDs();
			candidates.insert(candidates.end(), unplaced.begin(), unplaced.end());
			std::sort(candidates.begin(), candidates.end());
			candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
			// M43: the candidates' live entities sorted by canonical key, which is the canonical order restricted to them.
			std::vector<entt::entity> handles;
			handles.reserve(candidates.size());
			for (const UUID id : candidates)
			{
				if (const Entity entity = scene.FindEntityByID(id))
					handles.push_back(entity.GetHandle());
			}
			scene.SortCanonical(handles);
			snapshot.reserve(handles.size());
			for (const entt::entity handle : handles)
				snapshot.push_back(registry.get<const IDComponent>(handle).ID);
		}
		scene.AddEntitiesVisited(visited + snapshot.size());
		struct ActiveTransition
		{
			InstanceKey Key{};
			bool Active = false;
			int32_t Order = 0;
			int Table = LUA_NOREF;
		};
		std::vector<InstanceKey> missing;
		std::vector<InstanceKey> enabled;
		std::vector<ActiveTransition> transitions;
		for (const UUID id : snapshot)
		{
			Entity entity = scene.FindEntityByID(id);
			if (!entity)
				continue;
			// A write of the Script list keeps an instance whose slot still holds the same script; the others are destroyed,
			// in reverse slot order as a removed component's, and recreated below (decision 17's list writes).
			const std::vector<InstanceKey> existing = m_State->InstancesOf(id);
			for (auto current = existing.rbegin(); current != existing.rend(); ++current)
			{
				auto found = m_State->Instances.find(*current);
				// A disable already observed owns a teardown even if the entity was enabled again before the flush.
				// Its replacement receives OnCreate/OnEnable after FinishDestroyFlush removes the old instance.
				if (found == m_State->Instances.end() || found->second.DestroyPrepared || m_State->DisabledHistory.contains(*current))
					continue;
				// An earlier slot's OnDestroy may have destroyed the entity: its remaining instances belong to the flush.
				entity = scene.FindEntityByID(id);
				if (!entity)
					break;
				const ScriptComponent* component = entity.TryGetComponent<ScriptComponent>();
				const AssetHandle handle = component != nullptr && current->Slot < Detail::GetScriptSlotCount(*component)
					? Detail::GetScriptSlot(*component, current->Slot).Script
					: AssetHandle{};
				if (found->second.Handle == handle)
					continue;
				found->second.DestroyPrepared = true;
				if (!IsReadOnly())
					m_State->Invoke(*current, "OnDestroy", nullptr, true);
				m_State->Scheduler->CancelInstance(current->Entity, current->Slot);
				found = m_State->Instances.find(*current);
				if (found != m_State->Instances.end())
					m_State->EraseInstance(found);
			}
			// OnDestroy may have destroyed the entity or changed its component.
			entity = scene.FindEntityByID(id);
			const ScriptComponent* component = entity ? entity.TryGetComponent<ScriptComponent>() : nullptr;
			if (component == nullptr)
				continue;
			const bool active = entity.IsActive();
			for (uint32_t slot = 0; slot < Detail::GetScriptSlotCount(*component); ++slot)
			{
				const InstanceKey key{ id, slot };
				const auto found = m_State->Instances.find(key);
				const Detail::ScriptSlotView view = Detail::GetScriptSlot(*component, slot);
				if (found != m_State->Instances.end() && found->second.DestroyPrepared)
					continue;
				if (found != m_State->Instances.end() && m_State->DisabledHistory.contains(key))
				{
					// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 8; Architecture §11.3): a disable observed but
					// not flushed yet, whose entity is active again and whose slot still holds the instance's script, is undone:
					// the instance keeps its table, fields, start state and tasks, and receives the OnEnable that pairs its
					// OnDisable, so the instance GetScript returned is the one that starts or goes on. Only the outermost
					// synchronization does it (SynchronizationDepth); otherwise, or with another script in the slot, the
					// observed disable keeps its teardown at the next flush and a new instance follows, as before.
					if (!outermost || !active || found->second.Handle != view.Script)
						continue;
					m_State->DisabledHistory.erase(key);
					found->second.Order = view.ExecutionOrder;
					found->second.Name = entity.GetName();
					found->second.Active = true;
					transitions.push_back({ key, true, found->second.Order, found->second.Table });
					continue;
				}
				if (found == m_State->Instances.end())
				{
					if (view.Script.IsValid() && mayCreate(entity, key))
					{
						missing.push_back(key);
						if (m_State->DisabledHistory.contains(key))
							enabled.push_back(key);
					}
					continue;
				}
				found->second.Order = view.ExecutionOrder;
				found->second.Name = entity.GetName();
				if (found->second.Active == active)
					continue;
				found->second.Active = active;
				if (!active)
					m_State->DisabledHistory.insert(key);
				transitions.push_back({ key, active, found->second.Order, found->second.Table });
			}
		}
		// Observe the entire hierarchy before callbacks can change it again. A parent's OnDisable may
		// re-enable its subtree; every descendant must still complete the disable already observed.
		// OnEnable and OnDisable are addressed to an entity: they reach its instances together, in slot order, at the turn
		// of its slot that comes first in (ExecutionOrder, canonical entity) order (decision 17), which for one slot per
		// entity is (ExecutionOrder, canonical entity) order. `transitions` lists an entity's slots together, in canonical
		// entity order and slot order.
		struct TransitionGroup
		{
			size_t Begin = 0;
			size_t End = 0;
			int32_t Order = 0; // the lowest ExecutionOrder of the group's slots
		};
		std::vector<TransitionGroup> groups;
		for (size_t index = 0; index < transitions.size(); ++index)
		{
			if (groups.empty() || transitions[groups.back().Begin].Key.Entity != transitions[index].Key.Entity)
				groups.push_back({ index, index, transitions[index].Order });
			groups.back().End = index + 1;
			groups.back().Order = std::min(groups.back().Order, transitions[index].Order);
		}
		std::stable_sort(groups.begin(), groups.end(), [](const TransitionGroup& left, const TransitionGroup& right)
		{
			return left.Order < right.Order;
		});
		if (!IsReadOnly())
		{
			for (const TransitionGroup& group : groups)
			{
				for (size_t index = group.Begin; index < group.End; ++index)
				{
					const ActiveTransition& transition = transitions[index];
					const auto current = m_State->Instances.find(transition.Key);
					if (current != m_State->Instances.end() && current->second.Table == transition.Table && !current->second.DestroyPrepared)
						m_State->Invoke(transition.Key, transition.Active ? "OnEnable" : "OnDisable", nullptr, true);
				}
			}
		}
		// OnCreate callbacks a faulted slice deferred run first, as members of the earlier batch they belong to.
		m_State->InvokeDeferredCreates();
		ENGINE_TRY(m_State->CreateInstances(missing));
		for (const InstanceKey key : enabled)
		{
			m_State->DisabledHistory.erase(key);
			if (!IsReadOnly())
				m_State->Invoke(key, "OnEnable");
		}
		return {};
	}

	Status ScriptEngine::NotifyCreated(std::span<const UUID> entities)
	{
		m_State->AssertOwner();
		if (IsStopped())
			return MakeError(ErrorCode::InvalidState, "The script engine has stopped");
		for (const UUID id : entities)
		{
			if (!GetHost().GetScene().FindEntityByID(id))
				return MakeError(ErrorCode::NotFound, "A newly created script entity no longer exists");
		}
		if (m_State->CreationDepth >= 16)
			return MakeError(ErrorCode::Script, "Nested script creation exceeds the maximum depth of 16");
		const DepthScope depth(m_State->CreationDepth);
		return m_State->CreateInstances(m_State->MissingInstances(entities));
	}

	void ScriptEngine::StartPending()
	{
		m_State->AssertOwner();
		if (IsStopped() || IsReadOnly())
			return;
		// ADR 0038 decision 14: rounds until no instance waits, so the instances this flush's own callbacks create or enable
		// start in it too, and the bodies synchronized before each round, so every entity has its body by its OnStart.
		for (uint32_t round = 0;; ++round)
		{
			const Status synchronized = SynchronizeInstances();
			if (!synchronized)
			{
				m_State->Publish(synchronized.error());
				return;
			}
			GetHost().SynchronizePhysicsBodies();
			std::vector<State::InstanceKey> waiting;
			for (const State::InstanceKey key : m_State->OrderedInstances(false))
			{
				const auto found = m_State->Instances.find(key);
				if (found != m_State->Instances.end() && !found->second.Started)
					waiting.push_back(key);
			}
			if (waiting.empty())
				break;
			if (round == MaxScriptStartRounds)
			{
				const Error runaway = Error(ErrorCode::Script,
					std::format("OnStart not run: the start flush reached its limit of {} rounds, so OnStart callbacks keep creating scripted entities whose OnStart creates more",
						MaxScriptStartRounds))
										  .WithHint("end the chain, or create the next generation in a later tick (OnFixedUpdate or a task)");
				for (const State::InstanceKey key : waiting)
					m_State->Publish(runaway, key, "OnStart");
				break;
			}
			for (const State::InstanceKey key : waiting)
			{
				const auto found = m_State->Instances.find(key);
				if (found == m_State->Instances.end() || found->second.Started || found->second.FaultDisabled || found->second.DestroyPrepared)
					continue;
				const Entity entity = GetHost().GetScene().FindEntityByID(key.Entity);
				if (!entity || !entity.IsActive())
					continue;
				found->second.Started = true;
				m_State->Invoke(key, "OnStart");
			}
			if (IsStopped())
				return;
		}
		// Physics callbacks and animation events belong to the fixed step. Contacts that began before an instance's OnStart
		// follow the whole start flush of the next fixed step (frame-rate independent), before FixedUpdate, so each side sees
		// its enter before the matching exit (§9.4); held animation events follow it the same way.
		if (GetHost().GetFrameState().Phase == InputPhase::Step)
			m_State->DeliverPendingEvents();
	}

	void ScriptEngine::FixedUpdate()
	{
		m_State->Phase("OnFixedUpdate");
	}
	void ScriptEngine::Update()
	{
		m_State->Phase("OnUpdate");
	}
	void ScriptEngine::LateUpdate()
	{
		m_State->Phase("OnLateUpdate");
	}

	void ScriptEngine::ResumeTasks()
	{
		m_State->AssertOwner();
		if (!IsStopped() && !IsReadOnly())
			m_State->Scheduler->ResumeDue();
	}

	uint32_t ScriptEngine::PrepareDestroyFlush()
	{
		m_State->AssertOwner();
		if (m_State->Initialized && !IsStopped())
		{
			const Status synchronized = SynchronizeInstances();
			if (!synchronized)
				m_State->Publish(synchronized.error());
		}
		m_State->RefreshLifecycleOrder();
		// Reverse canonical entity order and reverse slot order: children first, and an entity's slots last to first.
		const std::vector<State::InstanceKey> snapshot = m_State->LifecycleOrder;
		uint32_t handled = 0;
		for (auto current = snapshot.rbegin(); current != snapshot.rend(); ++current)
		{
			const auto found = m_State->Instances.find(*current);
			if (found == m_State->Instances.end() || found->second.DestroyPrepared)
				continue;
			const Entity entity = GetHost().GetScene().FindEntityByID(current->Entity);
			if (entity && !m_State->DisabledHistory.contains(*current))
				continue;
			found->second.DestroyPrepared = true;
			++handled;
			if (!IsReadOnly() && !IsStopped())
				m_State->Invoke(*current, "OnDestroy", nullptr, true);
			m_State->Scheduler->CancelInstance(current->Entity, current->Slot);
		}
		return handled;
	}

	void ScriptEngine::FinishDestroyFlush()
	{
		m_State->AssertOwner();
		for (auto current = m_State->Instances.begin(); current != m_State->Instances.end();)
		{
			if (!current->second.DestroyPrepared)
			{
				++current;
				continue;
			}
			// A script fault cannot be cured by toggling Active. Preserve its disabled record until explicit reload.
			if (current->second.FaultDisabled && GetHost().GetScene().FindEntityByID(current->first.Entity))
			{
				current->second.DestroyPrepared = false;
				m_State->DisabledHistory.erase(current->first);
				++current;
				continue;
			}
			if (!GetHost().GetScene().FindEntityByID(current->first.Entity))
				m_State->DisabledHistory.erase(current->first);
			current = m_State->EraseInstance(current);
		}
	}

	void ScriptEngine::OnPhysicsEvent(const PhysicsEvent& event)
	{
		m_State->DeliverPhysics(event, false);
	}

	void ScriptEngine::OnPhysicsJointBreak(const PhysicsJointBreak& jointBreak)
	{
		m_State->AssertOwner();
		// Every instance of the joint's entity, in slot order, as physics callbacks and animation events (ADR 0031 decision 17).
		for (const State::InstanceKey key : m_State->InstancesOf(jointBreak.Joint))
		{
			const auto found = m_State->Instances.find(key);
			if (found == m_State->Instances.end())
				continue;
			if (!found->second.Started || !found->second.PendingEvents.empty())
			{
				if (!IsStopped() && !IsReadOnly() && !found->second.FaultDisabled && !found->second.DestroyPrepared && found->second.Table != LUA_NOREF)
					found->second.PendingEvents.emplace_back(jointBreak);
				continue;
			}
			m_State->InvokeJointBreak(key, jointBreak);
		}
	}

	void ScriptEngine::OnPhysicsRopeBreak(const PhysicsRopeBreak& ropeBreak)
	{
		m_State->AssertOwner();
		// Every instance of the rope's entity, in slot order, as a joint's break.
		for (const State::InstanceKey key : m_State->InstancesOf(ropeBreak.Rope))
		{
			const auto found = m_State->Instances.find(key);
			if (found == m_State->Instances.end())
				continue;
			if (!found->second.Started || !found->second.PendingEvents.empty())
			{
				if (!IsStopped() && !IsReadOnly() && !found->second.FaultDisabled && !found->second.DestroyPrepared && found->second.Table != LUA_NOREF)
					found->second.PendingEvents.emplace_back(ropeBreak);
				continue;
			}
			m_State->InvokeRopeBreak(key, ropeBreak);
		}
	}

	void ScriptEngine::NotifySubScene(UUID anchor, bool loaded)
	{
		m_State->AssertOwner();
		// Every instance of the anchor's entity, in slot order, as a joint's break (decision 3E).
		for (const State::InstanceKey key : m_State->InstancesOf(anchor))
		{
			const auto found = m_State->Instances.find(key);
			if (found == m_State->Instances.end())
				continue;
			if (!found->second.Started || !found->second.PendingEvents.empty())
			{
				if (!IsStopped() && !IsReadOnly() && !found->second.FaultDisabled && !found->second.DestroyPrepared && found->second.Table != LUA_NOREF)
					found->second.PendingEvents.emplace_back(Detail::HeldSubSceneEvent{ .Loaded = loaded });
				continue;
			}
			m_State->InvokeSubScene(key, loaded);
		}
	}

	// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 27; ADR 0031 decision 18). An event's walk is the chain of its
	// target and the target's ancestors as they are when the walk starts (all live then: a pending entity's subtree is
	// pending with it), so a callback that reparents an entity cannot lengthen or repeat the walk, and an ancestor that a
	// callback of the event destroyed (pending destruction when its turn comes) is passed over, the walk going on to the
	// ancestor above it.
	void ScriptEngine::DispatchUiEvents(std::span<const UiEvent> events)
	{
		m_State->AssertOwner();
		if (IsStopped() || IsReadOnly())
			return;
		Scene& scene = GetHost().GetScene();
		std::vector<UUID> walk;
		for (const UiEvent& event : events)
		{
			if (IsStopped())
				return;
			// An element the scene no longer holds, or holds pending destruction, receives nothing: the event is dropped.
			const Entity target = scene.FindEntityByID(event.Target);
			if (!target)
				continue;
			walk.clear();
			for (Entity entity = target; entity; entity = entity.GetParent())
				walk.push_back(entity.GetUUID());
			for (const UUID id : walk)
			{
				if (IsStopped())
					return;
				if (!scene.FindEntityByID(id))
					continue;
				// Every slot of the entity hears it, in slot order, even after one of them returned true.
				bool stop = false;
				for (const State::InstanceKey key : m_State->InstancesOf(id))
					stop = m_State->InvokeUi(key, event) || stop;
				if (stop)
					break;
			}
		}
	}

	void ScriptEngine::OnPhysicsDiagnostic(const PhysicsDiagnostic& diagnostic)
	{
		m_State->PublishPhysicsDiagnostic(diagnostic, "Physics");
	}

	void ScriptEngine::OnPhysics2DEvent(const PhysicsEvent& event)
	{
		m_State->DeliverPhysics(event, true);
	}

	void ScriptEngine::OnPhysics2DDiagnostic(const PhysicsDiagnostic& diagnostic)
	{
		m_State->PublishPhysicsDiagnostic(diagnostic, "Physics2D");
	}

	void ScriptEngine::OnAnimationEvent(const AnimationEventRecord& event)
	{
		m_State->AssertOwner();
		// Every instance of the Animator's entity, in slot order, as physics callbacks (ADR 0031 decision 17): a started
		// instance at once; an unstarted one, or one still holding earlier events, holds it behind them until the next fixed
		// step's start flush, so it never arrives before OnStart or out of order.
		for (const State::InstanceKey key : m_State->InstancesOf(event.Entity))
		{
			const auto found = m_State->Instances.find(key);
			if (found == m_State->Instances.end())
				continue;
			if (!found->second.Started || !found->second.PendingEvents.empty())
			{
				if (!IsStopped() && !IsReadOnly() && !found->second.FaultDisabled && !found->second.DestroyPrepared && found->second.Table != LUA_NOREF)
					found->second.PendingEvents.emplace_back(event);
				continue;
			}
			m_State->InvokeAnimation(key, event);
		}
	}

	Status ScriptEngine::CheckLocaleChange() const
	{
		if (m_State->LocaleDispatching)
		{
			return std::unexpected(Error(ErrorCode::InvalidState, "Loc.SetLocale cannot change the locale while OnLocaleChanged is being delivered")
					.WithHint("OnLocaleChanged receives the new locale: redraw there, and change the locale again from another callback"));
		}
		if (m_State->Stopping || IsStopped())
			return MakeError(ErrorCode::InvalidState, "Loc.SetLocale cannot change the locale while the script engine stops");
		return {};
	}

	Status ScriptEngine::NotifyLocaleChanged(std::string_view previous)
	{
		m_State->AssertOwner();
		ENGINE_TRY(CheckLocaleChange());
		if (IsReadOnly())
			return {};
		// The snapshot: the started, enabled instances, in (ExecutionOrder, canonical entity, slot) order, with their serials,
		// so an instance a callback creates under a snapshotted key receives nothing.
		std::vector<std::pair<State::InstanceKey, uint64_t>> snapshot;
		for (const State::InstanceKey key : m_State->OrderedInstances(true))
			snapshot.emplace_back(key, m_State->Instances.find(key)->second.Serial);
		const std::string locale = m_Locale;
		const std::string before(previous);
		const State::LocaleChange change{ .Locale = locale, .Previous = before };
		m_State->LocaleDispatching = true;
		for (const auto& [key, serial] : snapshot)
		{
			if (IsStopped())
				break;
			const auto found = m_State->Instances.find(key);
			if (found == m_State->Instances.end() || found->second.Serial != serial || !found->second.Started)
				continue;
			m_State->Invoke(key, "OnLocaleChanged", nullptr, false, nullptr, &change);
		}
		m_State->LocaleDispatching = false;
		return {};
	}

	void ScriptEngine::DispatchNavPassageChanges(std::span<const NavPassageChange> changes)
	{
		m_State->AssertOwner();
		if (changes.empty() || IsReadOnly() || IsStopped())
			return;
		// A zone only a tick that switched a passage holds: Perf.py's navigation/Town45/switchTickMs finds its ticks by it.
		ENGINE_PROFILE_SCOPE("ScriptEngine::DispatchNavPassageChanges");
		// The snapshot, as NotifyLocaleChanged's: the started, enabled instances in (ExecutionOrder, canonical entity, slot)
		// order with their serials, so an instance a callback creates receives nothing.
		std::vector<std::pair<State::InstanceKey, uint64_t>> snapshot;
		for (const State::InstanceKey key : m_State->OrderedInstances(true))
			snapshot.emplace_back(key, m_State->Instances.find(key)->second.Serial);
		for (const NavPassageChange& change : changes)
		{
			const State::PassageChange arguments{ .Passage = change.Passage, .Open = change.Open };
			for (const auto& [key, serial] : snapshot)
			{
				if (IsStopped())
					return;
				const auto found = m_State->Instances.find(key);
				if (found == m_State->Instances.end() || found->second.Serial != serial || !found->second.Started)
					continue;
				m_State->Invoke(key, "OnNavPassageChanged", nullptr, false, nullptr, nullptr, nullptr, &arguments);
			}
		}
	}

	void ScriptEngine::Stop()
	{
		if (m_State == nullptr || m_State->Vm == nullptr || m_State->Stopping)
			return;
		m_State->AssertOwner();
		m_State->Stopping = true;
		m_State->RefreshLifecycleOrder();
		const std::vector<State::InstanceKey> snapshot = m_State->LifecycleOrder;
		for (auto current = snapshot.rbegin(); current != snapshot.rend(); ++current)
		{
			const auto found = m_State->Instances.find(*current);
			if (found == m_State->Instances.end() || found->second.DestroyPrepared)
				continue;
			found->second.DestroyPrepared = true;
			if (!IsReadOnly() && !IsStopped())
				m_State->Invoke(*current, "OnDestroy", nullptr, true);
		}
		m_State->Scheduler->CancelAll();
		EndSuite();
		m_State->Stopped = true;
	}

	Result<ScriptEvaluation> ScriptEngine::Evaluate(std::string_view source, const VfsPath& path, std::optional<UUID> entity,
		std::string_view behaviour, std::optional<ScriptError>* failure)
	{
		m_State->AssertOwner();
		if (IsStopped())
			return MakeError(ErrorCode::InvalidState, "The script engine has stopped");
		uint32_t slot = 0;
		if (entity.has_value() && !behaviour.empty())
		{
			const std::vector<State::InstanceKey> instances = m_State->InstancesOf(*entity);
			const auto named = std::ranges::find_if(instances, [this, behaviour](State::InstanceKey key)
			{
				const State::Instance& instance = m_State->Instances.find(key)->second;
				return instance.Script != nullptr && instance.Script->Name == behaviour;
			});
			if (named == instances.end())
			{
				std::string names;
				for (const State::InstanceKey key : instances)
				{
					const State::Instance& instance = m_State->Instances.find(key)->second;
					if (instance.Script != nullptr)
						names += std::format("{}{} (slot {})", names.empty() ? "" : ", ", instance.Script->Name, key.Slot);
				}
				return std::unexpected(Error(ErrorCode::NotFound, std::format("entity {} has no script slot whose behaviour is named '{}'", *entity, behaviour))
						.WithHint(names.empty() ? std::string("the entity has no behaviour instance") : "its behaviours: " + names));
			}
			slot = named->Slot;
		}
		// Tasks the evaluation spawns belong to its instance, and to a case only when evaluated from that case's work. The
		// owner's slot is also the instance `self` binds to (ScriptEngineAccess::PushInstance).
		Utils::ScriptEvaluationOwnerScope owner(m_State->CurrentOwner, { entity.value_or(UUID{}), m_State->CurrentOwner.Case, slot });
		m_State->CallerFailure.reset();
		if (failure != nullptr)
			failure->reset();
		auto result = m_State->Vm->Evaluate(source, path, entity);
		if (!result)
		{
			// The caller's error (ADR 0038, friction F01): logged and handed back, never retained as the game's.
			const auto raised = m_State->Vm->GetLastError();
			if (raised)
				m_State->Publish(*raised, { .Entity = entity.value_or(UUID{}), .Case = m_State->ActiveCase, .Slot = slot }, false, false, State::FaultPolicy::CallerOnly);
			if (failure != nullptr)
				*failure = std::move(m_State->CallerFailure);
			m_State->CallerFailure.reset();
		}
		return result;
	}

	Result<ScriptEvaluation> ScriptEngine::ExecuteBytecode(const ScriptData& script, std::optional<UUID> entity)
	{
		m_State->AssertOwner();
		if (IsStopped())
			return MakeError(ErrorCode::InvalidState, "The script engine has stopped");
		Utils::ScriptEvaluationOwnerScope owner(m_State->CurrentOwner, { entity.value_or(UUID{}), m_State->CurrentOwner.Case });
		auto result = m_State->Vm->ExecuteBytecode(script, entity);
		if (!result)
		{
			const auto failure = m_State->Vm->GetLastError();
			if (failure)
				m_State->Publish(*failure, { .Entity = entity.value_or(UUID{}), .Case = m_State->ActiveCase }, false, false, State::FaultPolicy::ReportOnly);
		}
		return result;
	}

	IScriptHost& ScriptEngine::GetHost() const
	{
		return *m_Specification.Host;
	}
	ScriptApiRegistry& ScriptEngine::GetApi() const
	{
		return *m_Specification.Api;
	}
	const ScriptingSettings& ScriptEngine::GetSettings() const
	{
		return m_Specification.Settings;
	}
	std::string_view ScriptEngine::GetLocale() const
	{
		return m_Locale;
	}
	void ScriptEngine::SetLocale(std::string locale)
	{
		m_Locale = std::move(locale);
	}
	RunModes ScriptEngine::GetRunMode() const
	{
		return m_Specification.Mode;
	}
	bool ScriptEngine::IsTestMode() const
	{
		return m_Specification.TestMode;
	}
	Status ScriptEngine::RunHostOperation(const std::function<Status()>& operation)
	{
		ENGINE_CORE_ASSERT(operation, "RunHostOperation needs an operation");
		ENGINE_CORE_ASSERT(m_State->Vm != nullptr, "the engine's Sandbox exists from Create on");
		Detail::SandboxAccess::BeginHostTime(*m_State->Vm);
		Status result = operation();
		Detail::SandboxAccess::EndHostTime(*m_State->Vm);
		return result;
	}
	bool ScriptEngine::IsReadOnly() const
	{
		return m_Specification.ReadOnly;
	}
	bool ScriptEngine::IsStopped() const
	{
		return m_State->Stopped || m_State->Vm == nullptr || m_State->Vm->IsStopped();
	}
	uint64_t ScriptEngine::GetGeneration() const
	{
		return m_State->Vm != nullptr ? Detail::SandboxAccess::GetGeneration(*m_State->Vm) : 0;
	}

	ScriptLookupStats ScriptEngine::GetLookupStats() const
	{
		return ScriptLookupStats{ .Rebuilds = m_State->Lookup.Rebuilds, .Updates = m_State->Lookup.Updates };
	}

	ScriptMemoryState ScriptEngine::GetMemoryState() const
	{
		return m_State->Vm != nullptr ? m_State->Vm->GetMemoryState() : ScriptMemoryState{};
	}

	std::vector<ScriptInstanceInfo> ScriptEngine::GetInstances() const
	{
		m_State->AssertOwner();
		std::vector<ScriptInstanceInfo> result;
		for (const UUID id : GetHost().GetScene().GetCanonicalOrder())
		{
			for (const State::InstanceKey key : m_State->InstancesOf(id))
			{
				const State::Instance& instance = m_State->Instances.find(key)->second;
				result.push_back({ id, instance.Handle, instance.Started, instance.FaultDisabled || !instance.Active || instance.DestroyPrepared,
					instance.Order, key.Slot });
			}
		}
		return result;
	}

	ScriptErrorStream& ScriptEngine::GetErrors()
	{
		return m_Errors;
	}
	const ScriptErrorStream& ScriptEngine::GetErrors() const
	{
		return m_Errors;
	}
	TaskScheduler* ScriptEngine::GetTaskScheduler()
	{
		return IsStopped() ? nullptr : m_State->Scheduler.get();
	}
	IScriptTestHost* ScriptEngine::GetTestHost() const
	{
		return m_State->TestHost;
	}

	Result<ScriptInstanceValues> ScriptEngine::ReadInstanceValues(UUID entity, uint32_t slot) const
	{
		m_State->AssertOwner();
		if (IsStopped())
			return MakeError(ErrorCode::InvalidState, "The script engine has stopped");
		Sandbox& vm = *m_State->Vm;
		if (Detail::SandboxAccess::GetExecution(vm) != nullptr)
		{
			return std::unexpected(Error(ErrorCode::InvalidState, "an instance's values are read between phases, not inside a script call")
					.WithHint("read them from the host between frames, as graph.liveValues does"));
		}
		const auto found = m_State->Instances.find({ entity, slot });
		if (found == m_State->Instances.end() || found->second.Table == LUA_NOREF)
		{
			std::string names;
			for (const State::InstanceKey key : m_State->InstancesOf(entity))
			{
				const State::Instance& instance = m_State->Instances.find(key)->second;
				if (instance.Script != nullptr && instance.Table != LUA_NOREF)
					names += std::format("{}{} (slot {})", names.empty() ? "" : ", ", instance.Script->Name, key.Slot);
			}
			return std::unexpected(Error(ErrorCode::NotFound, std::format("entity {} has no behaviour instance in slot {}", entity, slot))
					.WithHint(names.empty() ? std::string("the entity has no behaviour instance") : "its behaviours: " + names));
		}

		// Raw reads of the instance table and of its live-value table only: lua_rawgeti and lua_rawiter push existing values
		// (at most five slots, which an idle main thread's stack holds without growing) and run no metamethod, and keys are
		// compared as they are, so nothing is interned, allocated or collected, and the session goes on as it would have.
		lua_State* state = Detail::SandboxAccess::MainCall(vm).State;
		const int top = lua_gettop(state);
		if (!lua_checkstack(state, 5))
			return MakeError(ErrorCode::InvalidState, "the script VM's stack has no room to read an instance");
		InstanceValueList members;
		InstanceValueList live;
		lua_getref(state, found->second.Table);
		const int table = lua_gettop(state);
		for (int member = 0; (member = lua_rawiter(state, table, member)) != -1; lua_settop(state, table))
		{
			const std::optional<std::string_view> key = Utils::ReadStringKey(state, -2);
			if (!key.has_value())
				continue;
			members.Add(Utils::ReadInstanceValue(state, -1, std::string(*key)));
			if (*key != ScriptLiveValuesKey || lua_type(state, -1) != LUA_TTABLE)
				continue;
			const int values = lua_gettop(state);
			for (int entry = 0; (entry = lua_rawiter(state, values, entry)) != -1; lua_settop(state, values))
			{
				if (const std::optional<std::string_view> name = Utils::ReadStringKey(state, -2); name.has_value())
					live.Add(Utils::ReadInstanceValue(state, -1, std::string(*name)));
			}
		}
		lua_settop(state, top);
		ScriptInstanceValues result;
		result.Members = members.Finish();
		result.LiveValues = live.Finish();
		result.Truncated = members.Truncated || live.Truncated;
		return result;
	}

}
