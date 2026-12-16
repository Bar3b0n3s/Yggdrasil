#include "EnginePCH.h"
#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Core/Profiler.h"
#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RopeStateComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/PhysicsSystemState.h"
#include "Engine/Scene/RopeExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scene/Wind.h"

#include <algorithm>
#include <bit>
#include <format>
#include <string>
#include <utility>
#include <vector>

// The play session's ropes (M70, Docs/Decisions/0094-m70-ropes.md decisions 3E to 3I; PhysicsSystem.h's M70 paragraph): the
// Rope's signals, the synchronization after the foliage bodies, the kept anchors, PreStep's item 4d (the winch and the air),
// the break pass and its dispatch, the RopeStateComponent, the flush, the hash's rope part and the reads of scripts and
// physics.ropeInfo. The hooks that call them are in PhysicsSystem.cpp; the ranks in PhysicsSystemVehicles.cpp.

namespace Engine {

	namespace Utils {

		// The entity's world matrix: WorldTransformComponent, current in the step hooks (PlaySession runs TransformSystem::
		// Update before them), else computed from the parent chain.
		static glm::mat4 GetRopeWorldMatrix(ConstEntity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Matrix;
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		// `point` (world space) in the space of the body whose owner is `owner` (its origin's translation and rotation, the
		// body poses' convention: no scale).
		static glm::vec3 ToRopeBodySpace(ConstEntity owner, const glm::vec3& point)
		{
			const glm::vec3 position(GetRopeWorldMatrix(owner)[3]);
			return glm::conjugate(TransformSystem::GetWorldRotation(owner)) * (point - position);
		}

		// The rope's entity and its ancestors up to its start body's owner, inclusive.
		static std::vector<UUID> GetRopeChain(ConstEntity entity, UUID body)
		{
			std::vector<UUID> chain;
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				chain.push_back(current.GetUUID());
				if (current.GetUUID() == body)
					break;
			}
			return chain;
		}

		static void AppendRopeFloat(std::vector<std::byte>& bytes, float value)
		{
			const auto bits = std::bit_cast<uint32_t>(value);
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(static_cast<std::byte>((bits >> shift) & 0xffu));
		}

		static PhysicsRopeEndReport ToRopeEndReport(const PhysicsRopeEndState& end)
		{
			return PhysicsRopeEndReport{ .Position = end.Position, .Velocity = end.Velocity, .Force = end.Force };
		}

	}

	// --- Signals --------------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::ConnectRopeSignals(entt::registry& registry)
	{
		registry.on_construct<RopeComponent>().connect<&State::OnRopeAddedOrRemoved>(*this);
		registry.on_update<RopeComponent>().connect<&State::OnRopeChanged>(*this);
		registry.on_destroy<RopeComponent>().connect<&State::OnRopeAddedOrRemoved>(*this);
	}

	void PhysicsSystem::State::DisconnectRopeSignals(entt::registry& registry)
	{
		registry.on_construct<RopeComponent>().disconnect(this);
		registry.on_update<RopeComponent>().disconnect(this);
		registry.on_destroy<RopeComponent>().disconnect(this);
	}

	void PhysicsSystem::State::OnRopeChanged(entt::registry& registry, entt::entity entity)
	{
		RopesChanged = true;
		if (const IDComponent* id = registry.try_get<IDComponent>(entity))
			ChangedRopes.insert(id->ID);
	}

	void PhysicsSystem::State::OnRopeAddedOrRemoved(entt::registry& registry, entt::entity entity)
	{
		OnRopeChanged(registry, entity);
		RopePlansStale = true;
	}

	// --- Synchronization ------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::SynchronizeRopes()
	{
		ENGINE_PROFILE_SCOPE("PhysicsSystem::SynchronizeRopes");
		if (!RopesChanged)
			return;
		RopesChanged = false;
		Scene& scene = *Specification.RuntimeScene;
		const Scene& constScene = scene;

		// The plan is composed again when the bodies or the set of ropes changed, or a changed rope's ConnectedBody moved or its
		// Length entered or left [MinLength, MaxLength] (the composition's "length" reason; the winch keeps it within, so a
		// per-tick Length write composes nothing); a change of anything else (the winch, the length within its range, the
		// material, Attached, Broken) uses the plan it has.
		bool replan = RopePlansStale;
		for (const UUID changed : ChangedRopes)
		{
			if (replan)
				break;
			const auto entry = Ropes.find(changed);
			const ConstEntity entity = constScene.FindEntityByID(changed);
			const RopeComponent* rope = entity.IsReadable() ? entity.TryGetComponent<RopeComponent>() : nullptr;
			replan = entry == Ropes.end() || rope == nullptr || rope->ConnectedBody != entry->second.PlannedConnectedBody
				|| HasValidRopeLength(*rope) != entry->second.PlannedLengthValid;
		}
		ChangedRopes.clear();
		RopePlansStale = false;

		// An entity leaving play: disabled or destroyed since the last FlushDestroyed, which removes what it held.
		const auto isLeaving = [this](UUID entity)
		{
			return entity.IsValid() && FlushCandidates.contains(entity);
		};
		// A rope whose connected entity was destroyed in play: its end hangs free, without a diagnostic (decision 3E).
		const auto lostItsEnd = [this](UUID entity, const PhysicsRopePlan& plan, const RopeComponent& rope)
		{
			const auto found = Ropes.find(entity);
			return plan.ConnectedMissing && found != Ropes.end() && found->second.SeenEnd.IsValid() && found->second.SeenEnd == rope.ConnectedBody;
		};

		std::set<UUID> planned;
		if (replan)
		{
			PhysicsRopeComposition composition = ComposePhysicsRopes(constScene, Composition);
			for (const PhysicsRopePlan& plan : composition.Ropes)
			{
				const ConstEntity entity = constScene.FindEntityByID(plan.Entity);
				const RopeComponent& rope = entity.GetComponent<RopeComponent>();
				if (lostItsEnd(plan.Entity, plan, rope))
				{
					std::erase_if(composition.Diagnostics, [&plan](const PhysicsDiagnostic& diagnostic)
					{
						return diagnostic.Entity == plan.Entity && diagnostic.Subject == "connected";
					});
				}
			}
			for (PhysicsDiagnostic& diagnostic : composition.Diagnostics)
			{
				// A rope whose connected end is leaving play keeps what it has until the flush, which composes the plans again: its
				// reason, if it still has one, is raised then.
				const ConstEntity diagnosed = constScene.FindEntityByID(diagnostic.Entity);
				const RopeComponent* rope = diagnosed.IsReadable() ? diagnosed.TryGetComponent<RopeComponent>() : nullptr;
				if (rope != nullptr && isLeaving(rope->ConnectedBody))
					continue;
				RaiseDiagnostic(std::move(diagnostic));
			}
			for (const PhysicsRopePlan& plan : composition.Ropes)
			{
				PhysicsRopeEntry& entry = Ropes[plan.Entity];
				entry.Entity = plan.Entity;
				entry.Plan = plan;
				const RopeComponent& composed = constScene.FindEntityByID(plan.Entity).GetComponent<RopeComponent>();
				entry.PlannedConnectedBody = composed.ConnectedBody;
				entry.PlannedLengthValid = HasValidRopeLength(composed);
				planned.insert(plan.Entity);
			}
		}

		bool inForceChanged = false;
		const auto stop = [this, &inForceChanged](PhysicsRopeEntry& entry)
		{
			if (!entry.Handle.IsValid())
				return;
			World->DestroyRope(entry.Handle);
			entry.Handle = RopeHandle();
			entry.Body = BodyHandle();
			entry.End = PhysicsRopeEndDescription{ .Attached = false };
			inForceChanged = true;
		};
		const auto refuse = [this](const Entity& entity, const Error& error, std::string_view what)
		{
			RaiseDiagnostic(PhysicsDiagnostic{ .Code = std::string(PhysicsRopeInvalidCode),
				.Severity = DiagnosticSeverity::Error,
				.Entity = entity.GetUUID(),
				.Component = "Rope",
				.Message = std::format("the Rope of '{}' ({}) {}: {}; the rope is not in force", entity.GetName(), entity.GetUUID(), what, error.GetMessageText()),
				.Hint = "correct the rope's anchors, ends, length or settings",
				.Subject = "refused" });
		};

		for (auto rope = Ropes.begin(); rope != Ropes.end();)
		{
			PhysicsRopeEntry& entry = rope->second;
			const UUID id = rope->first;
			const ConstEntity readable = constScene.FindReadableEntityByID(id);
			const RopeComponent* component = readable.IsReadable() ? readable.TryGetComponent<RopeComponent>() : nullptr;
			// A Rope that is gone, on an entity that is gone or stays: the rope and its state go.
			if (component == nullptr)
			{
				stop(entry);
				if (const Entity entity = scene.FindEntityByID(id); entity.IsValid() && entity.HasComponent<RopeStateComponent>())
					entity.RemoveComponent<RopeStateComponent>();
				rope = Ropes.erase(rope);
				continue;
			}
			++rope;
			// A rope whose entity is leaving play keeps what it has until FlushDestroyed; one the last plan did not list (its entity
			// disabled) has nothing in force.
			if (!IsPresent(id))
				continue;
			if (replan && !planned.contains(id))
			{
				stop(entry);
				continue;
			}
			const PhysicsRopePlan& plan = entry.Plan;
			const bool endLost = lostItsEnd(id, plan, *component);
			if (!plan.IsCreatable && !endLost)
			{
				stop(entry);
				continue;
			}
			const PhysicsBodyEntry* body = FindOwnedBody(plan.Body, plan.BodyOrigin);
			if (body == nullptr)
			{
				stop(entry);
				continue;
			}
			// A start leaving play keeps the rope it has until FlushDestroyed.
			if (!IsPresent(plan.Body))
				continue;

			const Entity entity = scene.FindEntityByID(id);
			uint32_t layer = 0;
			if (const std::optional<uint32_t> found = Layers.FindLayer(component->CollisionLayer))
			{
				layer = *found;
			}
			else
			{
				RaiseDiagnostic(PhysicsDiagnostic{ .Code = std::string(PhysicsUnknownLayerCode),
					.Severity = DiagnosticSeverity::Error,
					.Entity = id,
					.Component = "Rope",
					.Field = "CollisionLayer",
					.Message = std::format("the Rope of '{}' ({}) names the layer '{}', which the project's physics settings do not declare; its cable uses "
										   "layer '{}'",
						entity.GetName(), id, component->CollisionLayer, DefaultPhysicsLayerName),
					.Hint = "declare the layer in the project's physics settings (PhysicsSettings.Layers), or use one of its layers" });
			}
			const PhysicsRopeSettings settings = MakePhysicsRopeSettings(*component, layer);

			// The start's kept anchor, formed again when what it was formed from changed.
			const PhysicsRopeStartFormation startFormation{ .Body = plan.Body,
				.BodyOrigin = plan.BodyOrigin,
				.Anchor = component->Anchor,
				.Chain = Utils::GetRopeChain(entity, plan.Body) };
			if (!entry.HasStartAnchor || startFormation != entry.StartFormation)
			{
				const glm::vec3 world(Utils::GetRopeWorldMatrix(entity) * glm::vec4(component->Anchor, 1.0f));
				entry.StartAnchor = Utils::ToRopeBodySpace(constScene.FindEntityByID(plan.Body), world);
				entry.StartFormation = startFormation;
				entry.HasStartAnchor = true;
			}

			// The end wanted: free while Attached is false or Broken, while its connected entity is away (disabled, destroyed in
			// play, its body refused), else held by its body or at the world point. An end whose body is leaving play keeps what it
			// has until the flush removes that body.
			const PhysicsRopeEnd endKind = endLost ? PhysicsRopeEnd::Absent : plan.End;
			const PhysicsBodyEntry* connected = endKind == PhysicsRopeEnd::Body ? FindOwnedBody(plan.Connected, plan.ConnectedOrigin) : nullptr;
			const bool endLeaving = connected != nullptr && !IsPresent(plan.Connected);
			const PhysicsRopeEndFormation endFormation{ .End = endKind,
				.Connected = endKind == PhysicsRopeEnd::Body ? plan.Connected : UUID(),
				.ConnectedOrigin = plan.ConnectedOrigin,
				.ConnectedBody = component->ConnectedBody,
				.ConnectedAnchor = component->ConnectedAnchor };
			if (!endLeaving && (!entry.HasEndAnchor || endFormation != entry.EndFormation))
			{
				if (endKind == PhysicsRopeEnd::World)
				{
					entry.EndAnchor = component->ConnectedAnchor;
				}
				else if (endKind == PhysicsRopeEnd::Body)
				{
					const ConstEntity connectedEntity = constScene.FindEntityByID(component->ConnectedBody);
					const glm::vec3 world(Utils::GetRopeWorldMatrix(connectedEntity) * glm::vec4(component->ConnectedAnchor, 1.0f));
					entry.EndAnchor = Utils::ToRopeBodySpace(constScene.FindEntityByID(plan.Connected), world);
				}
				else
				{
					entry.EndAnchor = glm::vec3(0.0f);
				}
				entry.EndFormation = endFormation;
				entry.HasEndAnchor = true;
			}
			const bool holdable = endKind == PhysicsRopeEnd::World || (endKind == PhysicsRopeEnd::Body && connected != nullptr);
			PhysicsRopeEndDescription end{ .Attached = false };
			if (component->Attached && !component->Broken && holdable)
			{
				end.Attached = true;
				end.ConnectedBody = connected != nullptr ? connected->Handle : BodyHandle();
				end.ConnectedAnchor = entry.EndAnchor;
			}

			// Attaching never yanks (decision 3E): the world lengthens a short rope to its path, which the component takes.
			const auto takeLength = [this, &entity, &entry]()
			{
				const float length = World->GetRopeState(entry.Handle).Length;
				entry.Settings.Length = length;
				RopeComponent& written = entity.GetComponent<RopeComponent>();
				if (written.Length != length)
					written.Length = length;
			};

			if (entry.Handle.IsValid() && World->IsRopeValid(entry.Handle))
			{
				if (entry.Settings != settings)
				{
					if (const Status changed = World->SetRopeSettings(entry.Handle, settings); !changed)
					{
						stop(entry);
						refuse(entity, changed.error(), "cannot take its settings");
						continue;
					}
					entry.Settings = settings;
				}
				bool moved = false;
				if (entry.Body != body->Handle || entry.StartInForce != entry.StartAnchor)
				{
					if (const Status started = World->SetRopeStart(entry.Handle, body->Handle, entry.StartAnchor); !started)
					{
						stop(entry);
						refuse(entity, started.error(), "cannot hold its start");
						continue;
					}
					entry.Body = body->Handle;
					entry.StartInForce = entry.StartAnchor;
					moved = true;
				}
				if (!endLeaving && (end.Attached != entry.End.Attached || (end.Attached && (end.ConnectedBody != entry.End.ConnectedBody || end.ConnectedAnchor != entry.End.ConnectedAnchor))))
				{
					if (const Status ended = World->SetRopeEnd(entry.Handle, end); !ended)
					{
						stop(entry);
						refuse(entity, ended.error(), "cannot hold its end");
						continue;
					}
					entry.End = end;
					moved = true;
				}
				if (moved)
					takeLength();
			}
			else
			{
				// Created, or created again after it was refused or not in force: its cable the catenary through its ends.
				entry.Handle = RopeHandle();
				PhysicsRopeDescription description;
				description.Body = body->Handle;
				description.Anchor = entry.StartAnchor;
				description.End = endLeaving ? PhysicsRopeEndDescription{ .Attached = false } : end;
				description.Settings = settings;
				const Result<RopeHandle> created = World->CreateRope(description);
				if (!created)
				{
					refuse(entity, created.error(), "cannot be made");
					continue;
				}
				entry.Handle = *created;
				entry.Body = body->Handle;
				entry.StartInForce = entry.StartAnchor;
				entry.End = description.End;
				entry.Settings = settings;
				takeLength();
				inForceChanged = true;
			}
			// The connected entity this plan resolved, held or not, so its destruction in play frees the end without a diagnostic.
			if (!plan.ConnectedMissing && plan.End != PhysicsRopeEnd::World)
				entry.SeenEnd = component->ConnectedBody;
		}

		// Every rope in force solves at its entity's rank after the joints and the vehicles (PhysicsSystemVehicles.cpp).
		if (inForceChanged)
			RankConstraints();
	}

	void PhysicsSystem::State::SynchronizeRopesAfterRebuild()
	{
		RopePlansStale = true;
		RopesChanged = true;
		SynchronizeRopes();
	}

	void PhysicsSystem::State::RemoveBodyRopes(BodyHandle handle)
	{
		for (auto& [id, entry] : Ropes)
		{
			if (!entry.Handle.IsValid())
				continue;
			// The world frees the rope's ends that the body holds (PhysicsWorld::DestroyBody), keeping its cable.
			if (entry.Body == handle)
				entry.Body = BodyHandle();
			if (entry.End.Attached && entry.End.ConnectedBody == handle)
				entry.End = PhysicsRopeEndDescription{ .Attached = false };
		}
		// Any rope may name the body's owner: the next synchronization sees what is left.
		if (!Ropes.empty())
			RopesChanged = true;
	}

	void PhysicsSystem::State::DestroyAllRopes()
	{
		for (auto& [id, entry] : Ropes)
		{
			if (entry.Handle.IsValid())
				World->DestroyRope(entry.Handle);
			entry.Handle = RopeHandle();
		}
	}

	UUID PhysicsSystem::State::FindRopeEntity(RopeHandle handle) const
	{
		for (const auto& [id, entry] : Ropes)
		{
			if (entry.Handle == handle)
				return id;
		}
		return UUID();
	}

	// --- The step -------------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::CollectRopeOwners(std::vector<entt::entity>& owners) const
	{
		std::vector<UUID> ids;
		ids.reserve(Ropes.size());
		for (const auto& [id, entry] : Ropes)
			ids.push_back(id);
		CollectOwnerHandles(ids, owners);
	}

	void PhysicsSystem::State::ApplyRopeItem(const SimStep& step)
	{
		ENGINE_PROFILE_SCOPE("PhysicsSystem::ApplyRopeItem");
		if (Ropes.empty())
			return;
		Scene& scene = *Specification.RuntimeScene;
		std::vector<entt::entity> owners;
		CollectRopeOwners(owners);
		scene.AddEntitiesVisited(owners.size());
		const WindComponent* wind = AirSource == nullptr ? FindSceneWind(scene) : nullptr;
		const auto deltaTime = static_cast<float>(step.FixedDelta);
		std::vector<glm::dvec3> points;
		std::vector<glm::dvec3> velocities;
		std::vector<glm::vec3> air;
		for (const entt::entity handle : owners)
		{
			const Entity entity(handle, &scene);
			const UUID id = entity.GetUUID();
			PhysicsRopeEntry& entry = Ropes.at(id);
			if (!entry.Handle.IsValid() || !IsPresent(id))
				continue;
			// The winch: its Length written into the component when it moved (a runtime system's write, §5.1).
			if (const Result<float> length = World->StepRopeWinch(entry.Handle, deltaTime))
			{
				entry.Settings.Length = *length;
				RopeComponent& rope = entity.GetComponent<RopeComponent>();
				if (rope.Length != *length)
					rope.Length = *length;
			}
			// The air at each cable point, at the cable anchor plus the point in double.
			const glm::dvec3 anchor = World->GetRopeCableAnchor(entry.Handle);
			const std::vector<glm::vec3> relative = World->GetRopePoints(entry.Handle);
			points.resize(relative.size());
			velocities.assign(relative.size(), glm::dvec3(0.0));
			for (size_t index = 0; index < relative.size(); ++index)
				points[index] = anchor + glm::dvec3(relative[index]);
			if (AirSource != nullptr)
			{
				AirSource->SampleAir(points, step.Time, velocities);
			}
			else if (wind != nullptr)
			{
				for (size_t index = 0; index < points.size(); ++index)
					velocities[index] = SampleWind(*wind, points[index], step.Time);
			}
			air.resize(velocities.size());
			for (size_t index = 0; index < velocities.size(); ++index)
				air[index] = glm::vec3(velocities[index]);
			// A source's samples are finite by its contract (IPhysicsAirSource), as SampleWind's are; the world refuses any other,
			// keeping the last air.
			const Status applied = World->SetRopeAir(entry.Handle, air);
			ENGINE_CORE_ASSERT(applied.has_value(), "the air of the rope of {} was refused: {}", id, applied.has_value() ? std::string() : applied.error().ToString());
			static_cast<void>(applied);
		}
	}

	void PhysicsSystem::State::BreakRopes(uint64_t tick)
	{
		ENGINE_PROFILE_SCOPE("PhysicsSystem::BreakRopes");
		LastRopeBreaks.clear();
		Scene& scene = *Specification.RuntimeScene;
		for (auto& [id, entry] : Ropes)
		{
			// A rope whose entity is leaving play goes at the flush, unbroken: its component cannot be written any more.
			if (!entry.Handle.IsValid() || !entry.End.Attached || !IsPresent(id) || entry.Settings.BreakForce <= 0.0f)
				continue;
			const PhysicsRopeState reading = World->GetRopeState(entry.Handle);
			if (!reading.Broke)
				continue;
			// The world let go of the end in its step (decision 3E); the component records it, so the next synchronization holds
			// the end free.
			entry.End = PhysicsRopeEndDescription{ .Attached = false };
			scene.FindEntityByID(id).GetComponent<RopeComponent>().Broken = true;
			LastRopeBreaks.push_back(PhysicsRopeBreak{ .Rope = id, .Tension = reading.BreakTension, .Tick = tick });
		}
	}

	void PhysicsSystem::State::WriteRopeStates()
	{
		ENGINE_PROFILE_SCOPE("PhysicsSystem::WriteRopeStates");
		if (Ropes.empty())
			return;
		Scene& scene = *Specification.RuntimeScene;
		std::vector<entt::entity> owners;
		CollectRopeOwners(owners);
		scene.AddEntitiesVisited(owners.size());
		for (const entt::entity handle : owners)
		{
			const Entity entity(handle, &scene);
			const UUID id = entity.GetUUID();
			const PhysicsRopeEntry& entry = Ropes.at(id);
			if (!IsPresent(id))
				continue;
			if (!entry.Handle.IsValid())
			{
				if (entity.HasComponent<RopeStateComponent>())
					entity.RemoveComponent<RopeStateComponent>();
				continue;
			}
			RopeStateComponent* found = entity.TryGetComponent<RopeStateComponent>();
			RopeStateComponent& state = found != nullptr ? *found : entity.AddComponent<RopeStateComponent>();
			state.CableAnchor = World->GetRopeCableAnchor(entry.Handle);
			state.Points = World->GetRopePoints(entry.Handle);
			state.PreviousPoints = World->GetRopePreviousPoints(entry.Handle);
			state.StartBody = entry.Plan.Body;
			state.StartAnchor = entry.StartAnchor;
			state.EndAttached = entry.End.Attached;
			state.EndBody = entry.End.Attached && entry.End.ConnectedBody.IsValid() ? entry.Plan.Connected : UUID();
			state.EndAnchor = entry.End.Attached ? entry.End.ConnectedAnchor : glm::vec3(0.0f);
			// The tube's frame carried from the last step onto the new start tangent (RopeExtraction.h); a new state starts it from
			// its step before's cable.
			const glm::dvec3 previousNormal = found != nullptr ? glm::dvec3(state.FrameNormal) : CarryRopeFrameNormal(glm::dvec3(0.0), GetRopeStartTangent(state.PreviousPoints));
			state.PreviousFrameNormal = glm::vec3(previousNormal);
			state.FrameNormal = glm::vec3(CarryRopeFrameNormal(previousNormal, GetRopeStartTangent(state.Points)));
		}
	}

	void PhysicsSystem::State::DispatchRopeBreaks()
	{
		if (Listener == nullptr || LastRopeBreaks.empty())
			return;
		Dispatching = true;
		for (const PhysicsRopeBreak& ropeBreak : LastRopeBreaks)
		{
			// The drop rule of OnPhysicsEvent: a rope whose entity an earlier callback destroyed or disabled hears nothing.
			if (IsPresent(ropeBreak.Rope))
				Listener->OnPhysicsRopeBreak(ropeBreak);
		}
		Dispatching = false;
	}

	// --- Flush and hash -------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::RemoveLeavingRopes(const std::set<UUID>& candidates)
	{
		Scene& scene = *Specification.RuntimeScene;
		// What left play may have been a rope's end, freed with its body: the plans are composed again at the next
		// synchronization.
		if (!candidates.empty() && !Ropes.empty())
		{
			RopePlansStale = true;
			RopesChanged = true;
		}
		for (const UUID candidate : candidates)
		{
			const auto found = Ropes.find(candidate);
			if (found == Ropes.end() || IsPresent(candidate))
				continue;
			PhysicsRopeEntry& entry = found->second;
			if (entry.Handle.IsValid())
				World->DestroyRope(entry.Handle);
			entry.Handle = RopeHandle();
			entry.Body = BodyHandle();
			entry.End = PhysicsRopeEndDescription{ .Attached = false };
			const Entity entity = scene.FindEntityByID(candidate);
			if (entity.IsValid() && entity.HasComponent<RopeStateComponent>())
				entity.RemoveComponent<RopeStateComponent>();
			// A destroyed entity's rope goes with its anchors; a disabled one's rope is made again at its return.
			if (!entity.IsValid())
				Ropes.erase(found);
		}
	}

	bool PhysicsSystem::State::HasRopesInForce() const
	{
		return std::any_of(Ropes.begin(), Ropes.end(), [](const auto& rope)
		{
			return rope.second.Handle.IsValid();
		});
	}

	void PhysicsSystem::State::AppendRopeHash(std::vector<std::byte>& bytes) const
	{
		if (!HasRopesInForce())
			return;
		std::vector<entt::entity> owners;
		CollectRopeOwners(owners);
		for (const entt::entity handle : owners)
		{
			const UUID id = Specification.RuntimeScene->GetRegistry().get<IDComponent>(handle).ID;
			const PhysicsRopeEntry& entry = Ropes.at(id);
			if (!entry.Handle.IsValid())
				continue;
			const uint64_t value = id.GetValue();
			for (uint32_t shift = 0; shift < 64; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
			for (const glm::vec3& anchor : { entry.StartAnchor, entry.EndAnchor })
			{
				Utils::AppendRopeFloat(bytes, anchor.x);
				Utils::AppendRopeFloat(bytes, anchor.y);
				Utils::AppendRopeFloat(bytes, anchor.z);
			}
			World->AppendRopeState(entry.Handle, bytes);
		}
	}

	// --- Reads ----------------------------------------------------------------------------------------------------------

	void PhysicsSystem::SetAirSource(const IPhysicsAirSource* source)
	{
		m_State->AirSource = source;
	}

	std::optional<PhysicsRopeReport> PhysicsSystem::GetRopeInfo(UUID entity) const
	{
		const State& state = *m_State;
		const ConstEntity found = std::as_const(*state.Specification.RuntimeScene).FindEntityByID(entity);
		const RopeComponent* rope = found.IsReadable() ? found.TryGetComponent<RopeComponent>() : nullptr;
		if (rope == nullptr)
			return std::nullopt;

		PhysicsRopeReport report;
		report.Entity = entity;
		report.Broken = rope->Broken;
		report.Length = rope->Length;
		const auto ropeEntry = state.Ropes.find(entity);
		if (ropeEntry == state.Ropes.end())
			return report;
		const PhysicsRopeEntry& entry = ropeEntry->second;
		report.Body = entry.Plan.Body;
		report.Connected = entry.Plan.End == PhysicsRopeEnd::Body ? entry.Plan.Connected : UUID();
		report.Created = entry.Handle.IsValid() && state.World->IsRopeValid(entry.Handle) && state.IsPresent(entity);
		if (!report.Created)
			return report;
		const PhysicsRopeState reading = state.World->GetRopeState(entry.Handle);
		report.Attached = reading.Attached;
		report.PathLength = reading.PathLength;
		report.Tension = reading.Tension;
		report.WinchSpeed = reading.WinchSpeed;
		report.MaterialExcess = reading.MaterialExcess;
		report.Start = Utils::ToRopeEndReport(reading.Start);
		report.End = Utils::ToRopeEndReport(reading.End);
		report.Wraps = reading.Wraps;
		report.Sleeping = reading.Sleeping;
		const glm::dvec3 anchor = state.World->GetRopeCableAnchor(entry.Handle);
		for (const glm::vec3& point : state.World->GetRopePoints(entry.Handle))
			report.Points.push_back(glm::vec3(anchor + glm::dvec3(point)));
		for (const PhysicsRopeContact& contact : reading.Contacts)
		{
			PhysicsRopeContactReport touched{ .Point = contact.Point, .Normal = contact.Normal, .Distance = contact.Distance, .Wrap = contact.Wrap };
			if (contact.Rope.IsValid())
			{
				if (const UUID other = state.FindRopeEntity(contact.Rope); other.IsValid() && state.IsPresent(other))
					touched.Entity = other;
			}
			else if (const std::optional<PhysicsOverlapHit> hit = state.ResolveHit(contact.Body, contact.Collider))
			{
				touched.Entity = hit->Entity;
			}
			report.Contacts.push_back(touched);
		}
		return report;
	}

	std::span<const PhysicsRopeBreak> PhysicsSystem::GetLastRopeBreaks() const
	{
		return m_State->LastRopeBreaks;
	}

}
