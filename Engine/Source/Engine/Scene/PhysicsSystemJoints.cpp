#include "EnginePCH.h"
#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Core/Assert.h"
#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PointJointComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/PhysicsSystemState.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <algorithm>
#include <bit>
#include <format>
#include <map>
#include <utility>
#include <vector>

// The play session's joints (M37, Docs/Decisions/0054-m37-joints.md; PhysicsSystem.h's M37 paragraph): the joint
// components' signals, the synchronization after the bodies, the kept frames, the break pass and its dispatch, the flush,
// the hash's joint part and the reads of scripts and physics.jointInfo. The hooks that call them are in PhysicsSystem.cpp.
// M69 (Docs/Decisions/0093-m69-joints-ii.md decisions 3D and 3E): the eight new components, the couplings synchronized
// after every plain joint, each type's kept state, and the hash's joint part as one function of an entry.

namespace Engine {

	namespace Utils {

		template<typename Component, typename Instance>
		static void ConnectJointComponentSignals(entt::registry& registry, Instance& instance)
		{
			registry.on_construct<Component>().template connect<&Instance::OnJointAddedOrRemoved>(instance);
			registry.on_update<Component>().template connect<&Instance::OnJointChanged>(instance);
			registry.on_destroy<Component>().template connect<&Instance::OnJointAddedOrRemoved>(instance);
		}

		template<typename Component, typename Instance>
		static void DisconnectJointComponentSignals(entt::registry& registry, Instance& instance)
		{
			registry.on_construct<Component>().disconnect(&instance);
			registry.on_update<Component>().disconnect(&instance);
			registry.on_destroy<Component>().disconnect(&instance);
		}

		// The twelve joint components, for the signals.
		template<typename... Components>
		struct JointComponentSet
		{
		};
		using JointComponents = JointComponentSet<HingeJointComponent, SliderJointComponent, DistanceJointComponent, FixedJointComponent, PointJointComponent,
			SwingTwistJointComponent, ConeJointComponent, SixDofJointComponent, PathJointComponent, PulleyJointComponent, GearJointComponent,
			RackAndPinionJointComponent>;

		template<typename Instance, typename... Components>
		static void ConnectJointSignalsOf(entt::registry& registry, Instance& instance, JointComponentSet<Components...> /*components*/)
		{
			(ConnectJointComponentSignals<Components>(registry, instance), ...);
		}

		template<typename Instance, typename... Components>
		static void DisconnectJointSignalsOf(entt::registry& registry, Instance& instance, JointComponentSet<Components...> /*components*/)
		{
			(DisconnectJointComponentSignals<Components>(registry, instance), ...);
		}

		// The entity's world matrix: WorldTransformComponent, current in the step hooks (PlaySession runs TransformSystem::
		// Update before them), else computed from the parent chain.
		static glm::mat4 GetJointWorldMatrix(ConstEntity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Matrix;
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		// A body origin's world pose from its entity (the body poses' convention: translation and rotation, no scale).
		static PhysicsPose GetJointBodyPose(ConstEntity entity)
		{
			return PhysicsPose{ .Position = glm::vec3(GetJointWorldMatrix(entity)[3]), .Rotation = TransformSystem::GetWorldRotation(entity) };
		}

		static PhysicsJointKey MakeJointKey(const PhysicsJointFields& fields)
		{
			PhysicsJointKey key{ .Type = fields.Type,
				.ConnectedBody = fields.ConnectedBody,
				.Anchor = fields.Anchor,
				.Axis = fields.Axis,
				.ConnectedAnchor = fields.ConnectedAnchor,
				.UseLimits = fields.Settings.UseLimits,
				.LowerLimit = fields.Settings.LowerLimit,
				.UpperLimit = fields.Settings.UpperLimit,
				.LimitFrequency = fields.Settings.LimitFrequency,
				.TwistMinAngle = fields.Settings.SwingTwist.TwistMinAngle,
				.TwistMaxAngle = fields.Settings.SwingTwist.TwistMaxAngle,
				.PathPoints = fields.PathPoints,
				.Looping = fields.Looping,
				.FixedPoint = fields.FixedPoint,
				.ConnectedFixedPoint = fields.ConnectedFixedPoint,
				.MinLength = fields.Settings.Pulley.MinLength,
				.MaxLength = fields.Settings.Pulley.MaxLength,
				.Coupled = fields.Coupled };
			for (size_t index = 0; index < key.SixDofLimits.size(); ++index)
			{
				const PhysicsJointSixDofAxis& axis = fields.Settings.SixDof.Axes[index];
				key.SixDofLimits[index] = { static_cast<float>(std::to_underlying(axis.Mode)), axis.Lower, axis.Upper };
			}
			return key;
		}

		// The joint's entity and its ancestors up to its body's owner, inclusive.
		static std::vector<UUID> GetJointChain(ConstEntity entity, UUID body)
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

		// What `plan`'s joint on `entity` is made from now (PhysicsJointFormation; a coupling's is made in the coupling pass).
		static PhysicsJointFormation MakeJointFormation(ConstEntity entity, const PhysicsJointPlan& plan, const PhysicsJointFields& fields)
		{
			return PhysicsJointFormation{ .Type = plan.Type,
				.Body = plan.Body,
				.Connected = plan.Connected,
				.ConnectedOrigin = plan.ConnectedOrigin,
				.ConnectedBody = fields.ConnectedBody,
				.Anchor = fields.Anchor,
				.Axis = fields.Axis,
				.ConnectedAnchor = fields.ConnectedAnchor,
				.Chain = GetJointChain(entity, plan.Body),
				.PathPoints = fields.PathPoints,
				.Looping = fields.Looping,
				.FixedPoint = fields.FixedPoint,
				.ConnectedFixedPoint = fields.ConnectedFixedPoint };
		}

		// Whether `type` keeps two frames formed at its first creation (M37's hinge, slider and fixed joints; M69's point,
		// swing-twist, cone and six-DOF joints).
		static bool KeepsFrames(PhysicsJointType type)
		{
			switch (type)
			{
				case PhysicsJointType::Hinge:
				case PhysicsJointType::Slider:
				case PhysicsJointType::Fixed:
				case PhysicsJointType::Point:
				case PhysicsJointType::SwingTwist:
				case PhysicsJointType::Cone:
				case PhysicsJointType::SixDof:
					return true;
				default:
					return false;
			}
		}

		static void AppendJointBytes(std::vector<std::byte>& bytes, uint64_t value, uint32_t count)
		{
			for (uint32_t shift = 0; shift < count * 8; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffu));
		}

		static void AppendJointFloat(std::vector<std::byte>& bytes, float value)
		{
			AppendJointBytes(bytes, std::bit_cast<uint32_t>(value), 4);
		}

		static void AppendJointVector(std::vector<std::byte>& bytes, const glm::vec3& vector)
		{
			AppendJointFloat(bytes, vector.x);
			AppendJointFloat(bytes, vector.y);
			AppendJointFloat(bytes, vector.z);
		}

		static void AppendJointFrame(std::vector<std::byte>& bytes, const PhysicsJointFrame& frame)
		{
			for (const glm::vec3& vector : { frame.Point, frame.Axis, frame.Normal })
				AppendJointVector(bytes, vector);
		}

		// The path of `fields` (in its entity's space) in the space of the connected body at `connectedPose` (world space for the
		// world), its entity's world matrix `entityWorld` applied: the points' positions, tangents and normals.
		static PhysicsJointPath FormJointPath(const glm::mat4& entityWorld, const PhysicsPose& connectedPose, const PhysicsJointFields& fields)
		{
			const glm::quat inverse = glm::conjugate(connectedPose.Rotation);
			const glm::mat3 linear(entityWorld);
			PhysicsJointPath path;
			path.Looping = fields.Looping;
			path.Points.reserve(fields.PathPoints.size());
			for (const PhysicsJointPathPoint& point : fields.PathPoints)
			{
				const glm::vec3 position = glm::vec3(entityWorld * glm::vec4(point.Position, 1.0f));
				path.Points.push_back(PhysicsJointPathPoint{ .Position = inverse * (position - connectedPose.Position),
					.Tangent = inverse * (linear * point.Tangent),
					.Normal = inverse * (linear * point.Normal) });
			}
			return path;
		}

		// Forgets every kept state of `entry` (its frames, path, fixed points, formed length and phase): formed again at its next
		// creation.
		static void ForgetKeptJointState(PhysicsJointEntry& entry)
		{
			entry.HasFrames = false;
			entry.HasPath = false;
			entry.Path = {};
			entry.HasFixedPoints = false;
			entry.FormedLength.reset();
			entry.Phase.reset();
		}

		// M69: marks every coupling of `joints` that names the joint entity `named` and keeps a phase to mesh again where its
		// joints are at its next creation: what a plain joint's break leaves of its couplings.
		static void MarkCouplingsToRemesh(std::map<UUID, PhysicsJointEntry>& joints, UUID named)
		{
			for (auto& [id, entry] : joints)
			{
				if (IsPhysicsJointCoupling(entry.Formation.Type) && entry.Phase.has_value() && (entry.Plan.Coupled[0] == named || entry.Plan.Coupled[1] == named))
					entry.Phase->Remesh = true;
			}
		}

		// Whether `entry` keeps any state (the hash's joint part holds it).
		static bool HasKeptJointState(const PhysicsJointEntry& entry)
		{
			return entry.HasFrames || entry.HasPath || entry.HasFixedPoints || entry.Phase.has_value();
		}

	}

	// --- Signals --------------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::ConnectJointSignals(entt::registry& registry)
	{
		Utils::ConnectJointSignalsOf(registry, *this, Utils::JointComponents{});
	}

	void PhysicsSystem::State::DisconnectJointSignals(entt::registry& registry)
	{
		Utils::DisconnectJointSignalsOf(registry, *this, Utils::JointComponents{});
	}

	void PhysicsSystem::State::OnJointChanged(entt::registry& registry, entt::entity entity)
	{
		JointsChanged = true;
		if (const IDComponent* id = registry.try_get<IDComponent>(entity))
			ChangedJoints.insert(id->ID);
	}

	void PhysicsSystem::State::OnJointAddedOrRemoved(entt::registry& registry, entt::entity entity)
	{
		OnJointChanged(registry, entity);
		JointPlansStale = true;
	}

	// --- Kept state -----------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::KeepJointStates()
	{
		for (auto& [id, entry] : Joints)
		{
			if (!entry.Handle.IsValid() || !World->IsJointValid(entry.Handle))
				continue;
			if (entry.Formation.Type == PhysicsJointType::Gear || entry.Formation.Type == PhysicsJointType::RackAndPinion)
				entry.Phase = World->GetJointCouplingPhase(entry.Handle);
			else if (entry.Formation.Type == PhysicsJointType::Path && entry.HasPath)
				entry.Path.Fraction = World->GetJointState(entry.Handle).PathFraction;
		}
	}

	void PhysicsSystem::State::DestroyJoint(PhysicsJointEntry& entry)
	{
		if (!entry.Handle.IsValid())
			return;
		KeepJointStates();
		World->DestroyJoint(entry.Handle);
		entry.Handle = JointHandle();
		// The world destroyed the couplings over a hinge or slider before it.
		for (auto& [id, other] : Joints)
		{
			if (other.Handle.IsValid() && !World->IsJointValid(other.Handle))
				other.Handle = JointHandle();
		}
	}

	// --- Synchronization ------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::SynchronizeJoints()
	{
		if (!JointsChanged)
			return;
		JointsChanged = false;
		const Scene& scene = *Specification.RuntimeScene;
		// M69: a destruction below may take couplings with their joints, and a creation needs each joint's state: kept first.
		KeepJointStates();

		// The plan is composed again when the bodies or the set of joints changed, or a changed joint's key moved; a change
		// of anything else (a motor target, a threshold, Broken) uses the plan it has.
		bool replan = JointPlansStale;
		for (const UUID changed : ChangedJoints)
		{
			if (replan)
				break;
			const auto entry = Joints.find(changed);
			const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(scene.FindEntityByID(changed));
			replan = entry == Joints.end() || !fields.has_value() || Utils::MakeJointKey(*fields) != entry->second.PlannedKey;
		}
		ChangedJoints.clear();
		JointPlansStale = false;

		// An entity leaving play: disabled or destroyed since the last FlushDestroyed, which removes what it held.
		const auto isLeaving = [this](UUID entity)
		{
			return entity.IsValid() && FlushCandidates.contains(entity);
		};

		std::set<UUID> planned;
		if (replan)
		{
			PhysicsJointComposition composition = ComposePhysicsJoints(scene, Composition);
			for (PhysicsDiagnostic& diagnostic : composition.Diagnostics)
			{
				// A joint whose connected end is leaving play keeps what it has until the flush, which composes the plans again
				// (RemoveLeavingJoints): its reason, if it still has one, is raised then.
				const std::optional<PhysicsJointFields> diagnosed = ReadPhysicsJoint(scene.FindEntityByID(diagnostic.Entity));
				if (diagnosed.has_value() && isLeaving(diagnosed->ConnectedBody))
					continue;
				RaiseDiagnostic(std::move(diagnostic));
			}
			for (const PhysicsJointPlan& plan : composition.Joints)
			{
				PhysicsJointEntry& entry = Joints[plan.Entity];
				entry.Entity = plan.Entity;
				entry.Plan = plan;
				if (const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(scene.FindEntityByID(plan.Entity)))
					entry.PlannedKey = Utils::MakeJointKey(*fields);
				planned.insert(plan.Entity);
			}
		}

		bool inForceChanged = false;
		const auto stop = [this, &inForceChanged](PhysicsJointEntry& entry)
		{
			if (!entry.Handle.IsValid())
				return;
			DestroyJoint(entry);
			inForceChanged = true;
		};
		const auto refused = [this](UUID id, ConstEntity entity, PhysicsJointType type, std::string_view message, std::string_view hint,
								 std::string_view subject = "refused")
		{
			RaiseDiagnostic(PhysicsDiagnostic{ .Code = std::string(PhysicsJointInvalidCode),
				.Severity = DiagnosticSeverity::Error,
				.Entity = id,
				.Component = std::string(GetPhysicsJointComponentName(type)),
				.Message = std::format("the {} of '{}' ({}) {}", GetPhysicsJointComponentName(type), entity.GetName(), id, message),
				.Hint = std::string(hint),
				.Subject = std::string(subject) });
		};

		// M69: the plain joints first, then the couplings over them (decision 3D), each in UUID order.
		for (const bool couplings : { false, true })
		{
			for (auto joint = Joints.begin(); joint != Joints.end();)
			{
				PhysicsJointEntry& entry = joint->second;
				const UUID id = joint->first;
				const ConstEntity readable = scene.FindReadableEntityByID(id);
				const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(readable);
				// A joint component that is gone, on an entity that is gone or stays: the joint and its frames go (in the first
				// pass, whatever it was).
				if (!readable.IsReadable() || !fields.has_value())
				{
					if (couplings)
					{
						++joint;
						continue;
					}
					stop(entry);
					joint = Joints.erase(joint);
					continue;
				}
				++joint;
				if (IsPhysicsJointCoupling(fields->Type) != couplings)
					continue;
				// A joint whose entity is leaving play keeps what it has until FlushDestroyed; one the last plan did not list
				// (its entity disabled) has nothing in force.
				if (!IsPresent(id))
					continue;
				if (replan && !planned.contains(id))
				{
					stop(entry);
					continue;
				}
				const PhysicsJointPlan& plan = entry.Plan;
				const ConstEntity entity = scene.FindEntityByID(id);
				if (couplings)
				{
					SynchronizeCoupling(id, entity, entry, *fields, inForceChanged);
					continue;
				}

				// A connected end leaving play keeps the joint it has until FlushDestroyed, as the joint's own entity does above
				// and as its body steps until then.
				if (isLeaving(fields->ConnectedBody))
					continue;

				// What no longer holds is made again (PhysicsJointFormation): a joint's kept state is formed again, and a distance
				// joint in force is made again from both anchors as they are now (M69: a pulley's anchors the same way).
				if (plan.IsCreatable)
				{
					// A joint in force is compared too, whatever it keeps: a component swapped for another type in one tick (a
					// distance joint, which keeps nothing, for a point joint) must not take the new type's settings in place.
					const bool formed = entry.Handle.IsValid() || Utils::HasKeptJointState(entry);
					if (formed && Utils::MakeJointFormation(entity, plan, *fields) != entry.Formation)
					{
						stop(entry);
						Utils::ForgetKeptJointState(entry);
					}
				}
				if (!plan.IsCreatable || fields->Broken || fields->Type != plan.Type)
				{
					stop(entry);
					continue;
				}

				// Both ends need their bodies; an end that is leaving play keeps the joint it has until FlushDestroyed.
				const PhysicsBodyEntry* body = FindOwnedBody(plan.Body, PhysicsBodyOrigin::RigidBody);
				const PhysicsBodyEntry* connected = plan.Connected.IsValid() ? FindOwnedBody(plan.Connected, plan.ConnectedOrigin) : nullptr;
				if (body == nullptr || (plan.Connected.IsValid() && connected == nullptr))
				{
					stop(entry);
					continue;
				}
				if (!IsPresent(plan.Body) || (plan.Connected.IsValid() && !IsPresent(plan.Connected)))
					continue;
				const BodyHandle connectedHandle = connected != nullptr ? connected->Handle : BodyHandle();

				// M69: a pulley's MaxLength of -1 is the length it was formed at, once it was; written -1 while in force with
				// another maximum, it keeps that one (what the world keeps), so the kept, hashed length is always the maximum in force.
				PhysicsJointSettings settings = fields->Settings;
				if (plan.Type == PhysicsJointType::Pulley && settings.Pulley.MaxLength == -1.0f)
				{
					if (!entry.FormedLength.has_value() && entry.Handle.IsValid() && World->IsJointValid(entry.Handle) && entry.Settings.Pulley.MaxLength >= 0.0f)
						entry.FormedLength = entry.Settings.Pulley.MaxLength;
					if (entry.FormedLength.has_value())
						settings.Pulley.MaxLength = *entry.FormedLength;
				}

				// In force with the same bodies: its settings change in place.
				if (entry.Handle.IsValid() && World->IsJointValid(entry.Handle) && entry.Body == body->Handle && entry.Connected == connectedHandle)
				{
					if (entry.Settings == settings)
						continue;
					if (const Status changed = World->SetJointSettings(entry.Handle, settings); !changed)
					{
						stop(entry);
						refused(id, entity, plan.Type, std::format("cannot take its settings: {}; the joint is not in force", changed.error().GetMessageText()),
							"correct the joint's limits, motor or spring");
						continue;
					}
					entry.Settings = settings;
					continue;
				}

				// Created, or created again after a body of it was: from the kept frames, formed now when there are none.
				stop(entry);
				const glm::mat4 entityWorld = Utils::GetJointWorldMatrix(entity);
				const std::optional<PhysicsJointFrame> world = MakePhysicsJointWorldFrame(entityWorld, *fields);
				PhysicsJointFrame frame;
				PhysicsJointFrame connectedFrame;
				const PhysicsPose bodyPose = Utils::GetJointBodyPose(scene.FindEntityByID(plan.Body));
				const PhysicsPose connectedPose = plan.Connected.IsValid() ? Utils::GetJointBodyPose(scene.FindEntityByID(plan.Connected)) : PhysicsPose{};
				if (!world.has_value())
				{
					refused(id, entity, plan.Type,
						"cannot be made: its axis or anchor vanishes or is not finite under its entity's transform; the joint is not created",
						"give the joint's entity a scale that keeps the axis, and a finite anchor", "frame");
					continue;
				}
				PhysicsJointDescription description;
				if (plan.Type == PhysicsJointType::Distance || plan.Type == PhysicsJointType::Pulley)
				{
					// Both anchors are read from the scene at every creation; nothing is kept (M69: a pulley keeps its fixed points).
					frame = ToPhysicsJointBodyFrame(bodyPose, *world);
					const ConstEntity connectedEntity = fields->ConnectedBody.IsValid() ? scene.FindEntityByID(fields->ConnectedBody) : ConstEntity();
					const glm::mat4 connectedWorld = connectedEntity.IsValid() ? Utils::GetJointWorldMatrix(connectedEntity) : glm::mat4(1.0f);
					PhysicsJointFrame other = *world;
					other.Point = glm::vec3(connectedWorld * glm::vec4(fields->ConnectedAnchor, 1.0f));
					connectedFrame = ToPhysicsJointBodyFrame(connectedPose, other);
				}
				else if (entry.HasFrames)
				{
					frame = entry.Frame;
					connectedFrame = entry.ConnectedFrame;
				}
				else
				{
					// Formed now, and kept only once the joint is made: a refused creation keeps nothing.
					frame = ToPhysicsJointBodyFrame(bodyPose, *world);
					connectedFrame = ToPhysicsJointBodyFrame(connectedPose, *world);
				}
				if (plan.Type == PhysicsJointType::Path)
					description.Path = entry.HasPath ? entry.Path : Utils::FormJointPath(entityWorld, connectedPose, *fields);
				if (plan.Type == PhysicsJointType::Pulley)
				{
					description.FixedPoints = entry.HasFixedPoints
						? entry.FixedPoints
						: std::array<glm::vec3, 2>{ glm::vec3(entityWorld * glm::vec4(fields->FixedPoint, 1.0f)), glm::vec3(entityWorld * glm::vec4(fields->ConnectedFixedPoint, 1.0f)) };
				}

				description.Type = plan.Type;
				description.Body = body->Handle;
				description.ConnectedBody = connectedHandle;
				description.Frame = frame;
				description.ConnectedFrame = connectedFrame;
				description.Settings = settings;
				const Result<JointHandle> created = World->CreateJoint(description);
				if (!created)
				{
					// A path the composition passed in its entity's space but the world refuses in its connected body's (its
					// entity's scale or its distance from the origin) is the path's fault, named as the composition names it.
					const bool pathRefused = plan.Type == PhysicsJointType::Path && !ValidatePhysicsJointPath(description.Path).has_value();
					refused(id, entity, plan.Type, std::format("cannot be made: {}; the joint is not created", created.error().GetMessageText()),
						pathRefused ? "correct the path's points: apart, with tangents and normals that keep a direction along it"
									: "correct the joint's anchors, axis, limits, motor or spring",
						pathRefused ? "path" : "refused");
					continue;
				}
				entry.Handle = *created;
				entry.Body = body->Handle;
				entry.Connected = connectedHandle;
				entry.Settings = settings;
				entry.Formation = Utils::MakeJointFormation(entity, plan, *fields);
				if (Utils::KeepsFrames(plan.Type))
				{
					entry.Frame = frame;
					entry.ConnectedFrame = connectedFrame;
					entry.HasFrames = true;
				}
				if (plan.Type == PhysicsJointType::Path)
				{
					// M69: the path as made, at the fraction the body attached at.
					entry.Path = description.Path;
					entry.Path.Fraction = World->GetJointState(entry.Handle).PathFraction;
					entry.HasPath = true;
				}
				if (plan.Type == PhysicsJointType::Pulley)
				{
					entry.FixedPoints = description.FixedPoints;
					entry.HasFixedPoints = true;
					if (fields->Settings.Pulley.MaxLength == -1.0f && !entry.FormedLength.has_value())
					{
						// M69: the length it was formed at, from now on its maximum (decision 4.12).
						entry.FormedLength = World->GetJointState(entry.Handle).Value;
						entry.Settings.Pulley.MaxLength = *entry.FormedLength;
					}
				}
				inForceChanged = true;
			}
		}

		// §9.10: each joint in force solves at its entity's rank in UUID order among them, so the solver's order does not depend
		// on the order the joints were made in (M44: the vehicles' ranks follow, PhysicsSystemVehicles.cpp; M69: the couplings'
		// between them).
		if (inForceChanged)
			RankConstraints();
	}

	void PhysicsSystem::State::SynchronizeCoupling(UUID id, ConstEntity entity, PhysicsJointEntry& entry, const PhysicsJointFields& fields, bool& inForceChanged)
	{
		const PhysicsJointPlan& plan = entry.Plan;
		const auto stop = [this, &inForceChanged](PhysicsJointEntry& stopped)
		{
			if (!stopped.Handle.IsValid())
				return;
			DestroyJoint(stopped);
			inForceChanged = true;
		};
		// An entity whose joint was another type: what that one kept goes.
		if (entry.Formation.Type != plan.Type && Utils::HasKeptJointState(entry))
		{
			stop(entry);
			Utils::ForgetKeptJointState(entry);
		}
		if (!plan.IsCreatable || fields.Broken || fields.Type != plan.Type)
		{
			stop(entry);
			// Broken, it keeps no phase: mended, it meshes where its joints are then (decision 3D). Out of force otherwise, it
			// meshes where its joints are when it returns (the W69.2 review): its gears may have turned, or a body of it been
			// placed, meanwhile, and a kept phase would turn the train back.
			if (fields.Broken)
				entry.Phase.reset();
			else if (entry.Phase.has_value())
				entry.Phase->Remesh = true;
			return;
		}
		// Not in force, without a diagnostic, while either named joint is not.
		const auto first = Joints.find(plan.Coupled[0]);
		const auto second = Joints.find(plan.Coupled[1]);
		const auto live = [this](const auto& found)
		{
			return found != Joints.end() && found->second.Handle.IsValid() && World->IsJointValid(found->second.Handle);
		};
		if (!live(first) || !live(second))
		{
			stop(entry);
			// Out of force while a named joint is: it meshes where its joints are when it returns (a body made again in this
			// synchronization has its joints back before this pass, so it keeps its phase and counts).
			if (entry.Phase.has_value())
				entry.Phase->Remesh = true;
			return;
		}
		const PhysicsJointEntry& hinge = first->second;
		const PhysicsJointEntry& other = second->second;
		const PhysicsJointFormation formation{ .Type = plan.Type,
			.Coupled = plan.Coupled,
			.Ratio = fields.Settings.Coupling.Ratio,
			.CoupledFrames = { hinge.Frame, hinge.ConnectedFrame, other.Frame, other.ConnectedFrame } };
		// Its names, its ratio or a named joint's frames formed again: it meshes again where its joints are.
		if (entry.Phase.has_value() && formation != entry.Formation)
		{
			stop(entry);
			entry.Phase.reset();
		}
		const std::array<JointHandle, 2> handles = { hinge.Handle, other.Handle };
		if (entry.Handle.IsValid() && World->IsJointValid(entry.Handle) && entry.CoupledHandles == handles)
		{
			if (entry.Settings == fields.Settings)
				return;
			if (const Status changed = World->SetJointSettings(entry.Handle, fields.Settings); !changed)
			{
				stop(entry);
				RaiseDiagnostic(PhysicsDiagnostic{ .Code = std::string(PhysicsJointInvalidCode),
					.Severity = DiagnosticSeverity::Error,
					.Entity = id,
					.Component = std::string(GetPhysicsJointComponentName(plan.Type)),
					.Message = std::format("the {} of '{}' ({}) cannot take its settings: {}; the joint is not in force", GetPhysicsJointComponentName(plan.Type),
						entity.GetName(), id, changed.error().GetMessageText()),
					.Hint = "correct the coupling's ratio or steps",
					.Subject = "refused" });
				return;
			}
			entry.Settings = fields.Settings;
			return;
		}

		stop(entry);
		PhysicsJointDescription description;
		description.Type = plan.Type;
		description.Settings = fields.Settings;
		description.Coupled = handles;
		description.Phase = entry.Phase;
		const Result<JointHandle> created = World->CreateJoint(description);
		if (!created)
		{
			RaiseDiagnostic(PhysicsDiagnostic{ .Code = std::string(PhysicsJointInvalidCode),
				.Severity = DiagnosticSeverity::Error,
				.Entity = id,
				.Component = std::string(GetPhysicsJointComponentName(plan.Type)),
				.Message = std::format("the {} of '{}' ({}) cannot be made: {}; the joint is not created", GetPhysicsJointComponentName(plan.Type), entity.GetName(),
					id, created.error().GetMessageText()),
				.Hint = "couple a HingeJoint with another HingeJoint (gear) or a SliderJoint (rack and pinion) on another body",
				.Subject = "refused" });
			return;
		}
		entry.Handle = *created;
		entry.CoupledHandles = handles;
		entry.Settings = fields.Settings;
		entry.Formation = formation;
		entry.Phase = World->GetJointCouplingPhase(entry.Handle);
		inForceChanged = true;
	}

	void PhysicsSystem::State::SynchronizeJointsAfterRebuild(PhysicsComposition composition)
	{
		Composition = std::move(composition);
		JointPlansStale = true;
		JointsChanged = true;
		SynchronizeJoints();
	}

	void PhysicsSystem::State::RemoveBodyJoints(BodyHandle handle)
	{
		for (auto& [id, entry] : Joints)
		{
			if (!entry.Handle.IsValid() || (entry.Body != handle && entry.Connected != handle))
				continue;
			DestroyJoint(entry);
		}
		JointsChanged = true;
	}

	void PhysicsSystem::State::DestroyAllJoints()
	{
		for (auto& [id, entry] : Joints)
			DestroyJoint(entry);
	}

	// --- Breaking -------------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::BreakJoints(uint64_t tick)
	{
		LastJointBreaks.clear();
		Scene& scene = *Specification.RuntimeScene;
		bool broke = false;
		for (auto& [id, entry] : Joints)
		{
			// A joint whose entity is leaving play goes at the flush, unbroken: its component cannot be written any more.
			if (!entry.Handle.IsValid() || !IsPresent(id))
				continue;
			const Entity entity = scene.FindEntityByID(id);
			const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(entity);
			if (!fields.has_value() || (fields->BreakForce <= 0.0f && fields->BreakTorque <= 0.0f))
				continue;
			const PhysicsJointState reading = World->GetJointState(entry.Handle);
			const bool overForce = fields->BreakForce > 0.0f && reading.Force > fields->BreakForce;
			const bool overTorque = fields->BreakTorque > 0.0f && reading.Torque > fields->BreakTorque;
			if (!overForce && !overTorque)
				continue;
			DestroyJoint(entry);
			// M69: a slipped gear meshes where its joints are when it is mended (decision 4.8); a coupling that went with a
			// broken hinge or slider meshes where its joints are when that joint is mended (the W69.2 review's finding 1).
			entry.Phase.reset();
			if (!IsPhysicsJointCoupling(entry.Formation.Type))
				Utils::MarkCouplingsToRemesh(Joints, id);
			WritePhysicsJointBroken(entity, true);
			LastJointBreaks.push_back(PhysicsJointBreak{ .Joint = id, .Force = reading.Force, .Torque = reading.Torque, .Tick = tick });
			broke = true;
		}
		// M69: the step that just ran moved each coupling's phase and each path joint's fraction: kept after the break pass
		// (decision 3D; a break above kept every state before it destroyed anything).
		KeepJointStates();
		if (broke)
			RankConstraints();
	}

	void PhysicsSystem::State::DispatchJointBreaks()
	{
		if (Listener == nullptr || LastJointBreaks.empty())
			return;
		Dispatching = true;
		for (const PhysicsJointBreak& jointBreak : LastJointBreaks)
		{
			// The drop rule of OnPhysicsEvent: a joint whose entity an earlier callback destroyed or disabled hears nothing.
			if (IsPresent(jointBreak.Joint))
				Listener->OnPhysicsJointBreak(jointBreak);
		}
		Dispatching = false;
	}

	// --- Flush and hash -------------------------------------------------------------------------------------------------

	void PhysicsSystem::State::RemoveLeavingJoints(const std::set<UUID>& candidates)
	{
		const Scene& scene = *Specification.RuntimeScene;
		// What left play may have been a joint's connected end, kept until now: the plans are composed again at the next
		// synchronization, which raises a reason deferred while it was leaving.
		if (!candidates.empty() && !Joints.empty())
		{
			JointPlansStale = true;
			JointsChanged = true;
		}
		for (const UUID candidate : candidates)
		{
			const auto found = Joints.find(candidate);
			if (found == Joints.end() || IsPresent(candidate))
				continue;
			PhysicsJointEntry& entry = found->second;
			DestroyJoint(entry);
			JointsChanged = true;
			// A destroyed entity's joint goes with its frames; a disabled one keeps its frames for its return. M69: a disabled
			// coupling meshes where its joints are when it returns (the W69.2 review's finding 1).
			if (!scene.FindEntityByID(candidate).IsValid())
				Joints.erase(found);
			else if (entry.Phase.has_value())
				entry.Phase->Remesh = true;
		}
	}

	bool PhysicsSystem::State::HasKeptJointFrames() const
	{
		return std::any_of(Joints.begin(), Joints.end(), [](const auto& joint)
		{
			return Utils::HasKeptJointState(joint.second);
		});
	}

	void PhysicsSystem::State::AppendJointEntryHash(UUID entity, const PhysicsJointEntry& entry, std::vector<std::byte>& bytes) const
	{
		const bool inForce = entry.Handle.IsValid() && World->IsJointValid(entry.Handle);
		Utils::AppendJointBytes(bytes, entity.GetValue(), 8);
		if (entry.HasFrames)
		{
			Utils::AppendJointFrame(bytes, entry.Frame);
			Utils::AppendJointFrame(bytes, entry.ConnectedFrame);
		}
		if (entry.HasPath)
		{
			// The path as kept, and Jolt's fraction where its body rides (history-dependent).
			Utils::AppendJointBytes(bytes, entry.Path.Points.size(), 4);
			for (const PhysicsJointPathPoint& point : entry.Path.Points)
			{
				Utils::AppendJointVector(bytes, point.Position);
				Utils::AppendJointVector(bytes, point.Tangent);
				Utils::AppendJointVector(bytes, point.Normal);
			}
			Utils::AppendJointBytes(bytes, entry.Path.Looping ? 1u : 0u, 1);
			Utils::AppendJointFloat(bytes, inForce ? World->GetJointState(entry.Handle).PathFraction : entry.Path.Fraction);
		}
		if (entry.HasFixedPoints)
		{
			Utils::AppendJointVector(bytes, entry.FixedPoints[0]);
			Utils::AppendJointVector(bytes, entry.FixedPoints[1]);
			Utils::AppendJointBytes(bytes, entry.FormedLength.has_value() ? 1u : 0u, 1);
			Utils::AppendJointFloat(bytes, entry.FormedLength.value_or(0.0f));
		}
		if (entry.Phase.has_value())
		{
			// The world's while in force: a placement since the step left it about to mesh again.
			const PhysicsJointCouplingPhase phase = inForce ? World->GetJointCouplingPhase(entry.Handle) : *entry.Phase;
			for (const float value : { phase.Zero1, phase.Zero2, phase.Last1, phase.Last2 })
				Utils::AppendJointFloat(bytes, value);
			Utils::AppendJointBytes(bytes, std::bit_cast<uint64_t>(phase.Turns1), 8);
			Utils::AppendJointBytes(bytes, std::bit_cast<uint64_t>(phase.Turns2), 8);
			Utils::AppendJointBytes(bytes, phase.Remesh ? 1u : 0u, 1);
		}
	}

	void PhysicsSystem::State::AppendJointHash(std::vector<std::byte>& bytes) const
	{
		if (!HasKeptJointFrames())
			return;
		// M43: the joints with kept state, in canonical order of their live entities (Docs/Decisions/0061-m43-static-scenery.md).
		std::vector<UUID> ids;
		for (const auto& [id, joint] : Joints)
		{
			if (Utils::HasKeptJointState(joint))
				ids.push_back(id);
		}
		std::vector<entt::entity> handles;
		CollectOwnerHandles(ids, handles);
		for (const entt::entity handle : handles)
		{
			const UUID id = Specification.RuntimeScene->GetRegistry().get<IDComponent>(handle).ID;
			AppendJointEntryHash(id, Joints.find(id)->second, bytes);
		}
	}

	// --- Reads ----------------------------------------------------------------------------------------------------------

	std::optional<PhysicsJointReport> PhysicsSystem::GetJointInfo(UUID entity) const
	{
		const State& state = *m_State;
		const ConstEntity found = std::as_const(*state.Specification.RuntimeScene).FindEntityByID(entity);
		const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(found);
		if (!fields.has_value())
			return std::nullopt;

		PhysicsJointReport report;
		report.Entity = entity;
		report.Type = fields->Type;
		report.Broken = fields->Broken;
		const bool motorized = fields->Type == PhysicsJointType::Hinge || fields->Type == PhysicsJointType::Slider || fields->Type == PhysicsJointType::Path;
		report.Motor = motorized ? fields->Settings.Motor : PhysicsJointMotor::Off;
		const auto joint = state.Joints.find(entity);
		if (joint == state.Joints.end())
			return report;
		const PhysicsJointEntry& entry = joint->second;
		report.Body = entry.Plan.Body;
		report.Connected = entry.Plan.Connected;
		report.Created = entry.Handle.IsValid() && state.World->IsJointValid(entry.Handle) && state.IsPresent(entity);
		if (!report.Created)
			return report;
		const PhysicsJointState reading = state.World->GetJointState(entry.Handle);
		switch (fields->Type)
		{
			case PhysicsJointType::Hinge:    report.Angle = reading.Value * JointRadiansToDegrees; break;
			case PhysicsJointType::Slider:   report.Position = reading.Value; break;
			case PhysicsJointType::Distance: report.Distance = reading.Value; break;
			case PhysicsJointType::Fixed:
			case PhysicsJointType::Point:
				break;
			case PhysicsJointType::SwingTwist:
				report.Twist = reading.Twist * JointRadiansToDegrees;
				report.Swing = reading.Swing * JointRadiansToDegrees;
				break;
			case PhysicsJointType::Cone: report.Angle = reading.Value * JointRadiansToDegrees; break;
			case PhysicsJointType::SixDof:
				report.Translation = reading.Translation;
				report.Rotation = reading.Rotation * JointRadiansToDegrees;
				break;
			case PhysicsJointType::Path:
				report.PathPosition = reading.Value;
				report.PathLength = reading.PathLength;
				break;
			case PhysicsJointType::Pulley:        report.Length = reading.Value; break;
			case PhysicsJointType::Gear:          report.Error = reading.Value * JointRadiansToDegrees; break;
			case PhysicsJointType::RackAndPinion: report.Error = reading.Value; break;
		}
		report.Force = reading.Force;
		report.Torque = reading.Torque;
		report.Point = reading.Point;
		report.ConnectedPoint = reading.ConnectedPoint;
		report.Axis = reading.Axis;
		// M69: what the debug view draws of the new types, where the connected body (the world without one) holds them now.
		const bool framed = fields->Type == PhysicsJointType::SwingTwist || fields->Type == PhysicsJointType::Cone || fields->Type == PhysicsJointType::SixDof;
		const bool posed = (framed && entry.HasFrames) || (fields->Type == PhysicsJointType::Path && entry.HasPath);
		const PhysicsPose connected = posed && entry.Connected.IsValid() ? state.World->GetPose(entry.Connected) : PhysicsPose{};
		if (framed && entry.HasFrames)
			report.Normal = connected.Rotation * entry.ConnectedFrame.Normal;
		if (fields->Type == PhysicsJointType::Path && entry.HasPath)
		{
			report.PathLooping = entry.Path.Looping;
			report.Path.reserve(entry.Path.Points.size());
			for (const PhysicsJointPathPoint& point : entry.Path.Points)
			{
				report.Path.push_back(PhysicsJointPathPoint{ .Position = connected.Position + connected.Rotation * point.Position,
					.Tangent = connected.Rotation * point.Tangent,
					.Normal = connected.Rotation * point.Normal });
			}
		}
		if (fields->Type == PhysicsJointType::Pulley && entry.HasFixedPoints)
		{
			report.FixedPoint = entry.FixedPoints[0];
			report.ConnectedFixedPoint = entry.FixedPoints[1];
		}
		return report;
	}

	std::span<const PhysicsJointBreak> PhysicsSystem::GetLastJointBreaks() const
	{
		return m_State->LastJointBreaks;
	}

}
