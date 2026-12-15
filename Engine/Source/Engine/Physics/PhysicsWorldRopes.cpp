#include "EnginePCH.h"
#include "Engine/Physics/PhysicsWorld.h"

#include "Engine/Core/Assert.h"
#include "Engine/Physics/Private/PhysicsConversions.h"
#include "Engine/Physics/Private/PhysicsEngineState.h"
#include "Engine/Physics/Private/PhysicsWorldState.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Body/MotionProperties.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <string_view>
#include <utility>

// The physics world's ropes (M70, Docs/Decisions/0094-m70-ropes.md decisions 3B to 3E; PhysicsWorld.h's ropes section): the
// load path (Private/PhysicsRopeConstraint.h) solved inside Jolt's update, and the cable (Private/PhysicsRopeCable.h) after
// it. Every value is checked before Jolt sees it (§9.1).

namespace Engine {

	namespace Utils {

		[[nodiscard]] static JPH::Body* FindRopeBody(const JPH::PhysicsSystem& system, BodyHandle body)
		{
			const std::optional<JPH::BodyID> id = Detail::ToJoltBodyID(body);
			if (!id.has_value())
				return nullptr;
			return system.GetBodyLockInterfaceNoLock().TryGetBody(*id);
		}

		[[nodiscard]] static JPH::Body* FindRopeBody(const JPH::PhysicsSystem& system, const JPH::BodyID& body)
		{
			if (body.IsInvalid())
				return nullptr;
			return system.GetBodyLockInterfaceNoLock().TryGetBody(body);
		}

		[[nodiscard]] static Status CheckRopePoint(const glm::vec3& point, std::string_view what)
		{
			if (!Detail::IsFinite(point) || !IsWithinPhysicsRange(point))
				return MakeError(ErrorCode::InvalidArgument, "the {} ({}, {}, {}) is not finite or beyond {} m", what, point.x, point.y, point.z, MaxPhysicsCoordinate);
			return {};
		}

		[[nodiscard]] static Status CheckRopeRange(std::string_view name, float value, float minimum, float maximum)
		{
			if (!Detail::IsFinite(value) || value < minimum || value > maximum)
				return MakeError(ErrorCode::InvalidArgument, "{} must be in [{}, {}] (got {})", name, minimum, maximum, value);
			return {};
		}

		// InvalidArgument unless `settings` is within PhysicsRope.h's ranges and `layerCount`.
		[[nodiscard]] static Status CheckRopeSettings(const PhysicsRopeSettings& settings, uint32_t layerCount)
		{
			ENGINE_TRY(CheckRopeRange("MinLength", settings.MinLength, MinRopeLength, MaxRopeLength));
			ENGINE_TRY(CheckRopeRange("MaxLength", settings.MaxLength, MinRopeLength, MaxRopeLength));
			if (settings.MinLength > settings.MaxLength)
				return MakeError(ErrorCode::InvalidArgument, "MinLength ({}) must be at most MaxLength ({})", settings.MinLength, settings.MaxLength);
			ENGINE_TRY(CheckRopeRange("Length", settings.Length, settings.MinLength, settings.MaxLength));
			ENGINE_TRY(CheckRopeRange("WinchSpeed", settings.WinchSpeed, -MaxRopeWinchSpeed, MaxRopeWinchSpeed));
			ENGINE_TRY(CheckRopeRange("WinchAcceleration", settings.WinchAcceleration, MinRopeWinchAcceleration, MaxRopeWinchAcceleration));
			ENGINE_TRY(CheckRopeRange("WinchMaxForce", settings.WinchMaxForce, 0.0f, MaxRopeForce));
			ENGINE_TRY(CheckRopeRange("MassPerMetre", settings.MassPerMetre, MinRopeMassPerMetre, MaxRopeMassPerMetre));
			ENGINE_TRY(CheckRopeRange("Stiffness", settings.Stiffness, MinRopeStiffness, MaxRopeStiffness));
			ENGINE_TRY(CheckRopeRange("Damping", settings.Damping, 0.0f, MaxRopeDamping));
			ENGINE_TRY(CheckRopeRange("BendStiffness", settings.BendStiffness, 0.0f, 1.0f));
			ENGINE_TRY(CheckRopeRange("Radius", settings.Radius, MinRopeRadius, MaxRopeRadius));
			ENGINE_TRY(CheckRopeRange("SegmentLength", settings.SegmentLength, MinRopeSegmentLength, MaxRopeSegmentLength));
			ENGINE_TRY(CheckRopeRange("DragCoefficient", settings.DragCoefficient, 0.0f, MaxRopeDragCoefficient));
			ENGINE_TRY(CheckRopeRange("Friction", settings.Friction, 0.0f, MaxPhysicsFriction));
			ENGINE_TRY(CheckRopeRange("BreakForce", settings.BreakForce, 0.0f, MaxRopeForce));
			if (settings.VelocitySteps > MaxRopeSolverSteps || settings.PositionSteps > MaxRopeSolverSteps)
			{
				return MakeError(ErrorCode::InvalidArgument, "VelocitySteps and PositionSteps must be at most {} (got {} and {})", MaxRopeSolverSteps,
					settings.VelocitySteps, settings.PositionSteps);
			}
			if (settings.Layer >= layerCount)
				return MakeError(ErrorCode::InvalidArgument, "layer {} is not one of the world's {} layers", settings.Layer, layerCount);
			return {};
		}

		// InvalidArgument unless `end` is a valid connected end for a rope that starts on `start` (null: a start DestroyBody
		// freed); `connected` gets its body (the world's fixed body for a world point, null for a free end).
		[[nodiscard]] static Status CheckRopeEnd(const JPH::PhysicsSystem& system, const PhysicsRopeEndDescription& end, const JPH::Body* start, JPH::Body*& connected)
		{
			connected = nullptr;
			if (!end.Attached)
				return {};
			ENGINE_TRY(CheckRopePoint(end.ConnectedAnchor, "connected anchor"));
			connected = &JPH::Body::sFixedToWorld;
			if (end.ConnectedBody.IsValid())
			{
				connected = FindRopeBody(system, end.ConnectedBody);
				if (connected == nullptr)
					return MakeError(ErrorCode::InvalidArgument, "the connected body 0x{:08x} names no live body of this world", end.ConnectedBody.GetValue());
				if (connected == start)
					return MakeError(ErrorCode::InvalidArgument, "a rope joins two bodies, and both of its ends are 0x{:08x}", end.ConnectedBody.GetValue());
			}
			return {};
		}

		// `anchor`'s (relative to the body's origin) arm from the body's centre of mass, world space.
		[[nodiscard]] static JPH::Vec3 GetRopeArm(const JPH::Body& body, const glm::vec3& anchor)
		{
			return body.GetRotation() * (Detail::ToJolt(anchor) - body.GetShape()->GetCenterOfMass());
		}

		// `anchor` (relative to the body's origin) on `body`, in world space, double: the body's centre of mass plus the arm,
		// added in double, so the attachment keeps the arm's precision far from the origin (a float sum there would round it to
		// the coordinate's float step).
		[[nodiscard]] static glm::dvec3 GetRopeAttachment(const JPH::Body& body, const glm::vec3& anchor)
		{
			const JPH::RVec3 centre = body.GetCenterOfMassPosition();
			const JPH::Vec3 arm = GetRopeArm(body, anchor);
			return glm::dvec3(centre.GetX(), centre.GetY(), centre.GetZ()) + glm::dvec3(arm.GetX(), arm.GetY(), arm.GetZ());
		}

		// The load path's point for `anchor` on `body`: relative to its centre of mass (world space for the fixed body).
		[[nodiscard]] static Detail::RopePathPoint MakePathPoint(JPH::Body& body, const glm::vec3& anchor)
		{
			if (&body == &JPH::Body::sFixedToWorld)
				return Detail::RopePathPoint{ .Body = &body, .LocalPoint = Detail::ToJolt(anchor) };
			return Detail::RopePathPoint{ .Body = &body, .LocalPoint = Detail::ToJolt(anchor) - body.GetShape()->GetCenterOfMass() };
		}

		static void WakeRopeBody(JPH::PhysicsSystem& system, const JPH::BodyID& id)
		{
			if (id.IsInvalid())
				return;
			const JPH::Body* body = system.GetBodyLockInterfaceNoLock().TryGetBody(id);
			if (body != nullptr && !body->IsStatic())
				system.GetBodyInterface().ActivateBody(id);
		}

	}

	std::vector<Detail::PhysicsRopeRecord*> PhysicsWorld::State::OrderRopes()
	{
		std::vector<std::pair<uint32_t, Detail::PhysicsRopeRecord*>> ordered;
		ordered.reserve(Ropes.size());
		for (auto& [handle, record] : Ropes)
			ordered.emplace_back(handle, &record);
		std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b)
		{
			return a.second->Priority < b.second->Priority;
		});
		std::vector<Detail::PhysicsRopeRecord*> records;
		records.reserve(ordered.size());
		for (const auto& [handle, record] : ordered)
			records.push_back(record);
		return records;
	}

	// Removes `record`'s load path from the system (and its pair from the jointed pairs), waking its bodies.
	void PhysicsWorld::State::RemoveRopeConstraint(Detail::PhysicsRopeRecord& record)
	{
		if (record.KeepsPairApart)
		{
			JointedPairs.Remove(record.Body, record.ConnectedBody);
			System->SetSimShapeFilter(JointedPairs.IsEmpty() ? nullptr : &JointedPairFilter);
			if (System->GetBodyLockInterfaceNoLock().TryGetBody(record.Body) != nullptr)
				System->GetBodyInterface().InvalidateContactCache(record.Body);
			record.KeepsPairApart = false;
		}
		if (record.Constraint != nullptr)
		{
			System->RemoveConstraint(record.Constraint.get());
			record.Constraint.reset();
		}
		Utils::WakeRopeBody(*System, record.Body);
		Utils::WakeRopeBody(*System, record.ConnectedBody);
		record.Tension = 0.0f;
		record.PathTension = 0.0f;
		record.MaxTension = 0.0f;
	}

	// Makes `record`'s load path when both of its ends are attached (its start's body live), with its settings and
	// priority, and keeps its end bodies apart when CollideConnected is false.
	void PhysicsWorld::State::AddRopeConstraint(Detail::PhysicsRopeRecord& record)
	{
		JPH::Body* start = Utils::FindRopeBody(*System, record.Body);
		if (start == nullptr || !record.Attached)
			return;
		JPH::Body* end = record.ConnectedBody.IsInvalid() ? &JPH::Body::sFixedToWorld : Utils::FindRopeBody(*System, record.ConnectedBody);
		if (end == nullptr)
			return;
		Detail::RopeConstraintSettings settings;
		settings.mConstraintPriority = record.Priority;
		settings.mNumVelocityStepsOverride = record.Settings.VelocitySteps;
		settings.mNumPositionStepsOverride = record.Settings.PositionSteps;
		record.Constraint = CreateScope<Detail::RopeConstraint>(settings, Utils::MakePathPoint(*start, record.Anchor), Utils::MakePathPoint(*end, record.ConnectedAnchor),
			record.Settings.Length, record.Settings.Stiffness, record.Settings.Damping);
		record.Constraint->SetEmbedded();
		System->AddConstraint(record.Constraint.get());
		if (!record.Settings.CollideConnected && !record.ConnectedBody.IsInvalid())
		{
			JointedPairs.Add(record.Body, record.ConnectedBody);
			System->SetSimShapeFilter(&JointedPairFilter);
			System->GetBodyInterface().InvalidateContactCache(record.Body);
			record.KeepsPairApart = true;
		}
		Utils::WakeRopeBody(*System, record.Body);
		Utils::WakeRopeBody(*System, record.ConnectedBody);
	}

	// Where `record`'s ends are now (world space): the start's attachment (the cable's first point while the start is
	// free) and the end's (null for a free end).
	bool PhysicsWorld::State::GetRopeEnds(const Detail::PhysicsRopeRecord& record, glm::dvec3& start, glm::dvec3& end) const
	{
		const JPH::Body* startBody = Utils::FindRopeBody(*System, record.Body);
		start = startBody != nullptr ? Utils::GetRopeAttachment(*startBody, record.Anchor) : record.Cable.GetWorldPoint(0);
		if (!record.Attached)
			return false;
		if (record.ConnectedBody.IsInvalid())
		{
			end = glm::dvec3(record.ConnectedAnchor);
			return true;
		}
		const JPH::Body* endBody = Utils::FindRopeBody(*System, record.ConnectedBody);
		if (endBody == nullptr)
			return false;
		end = Utils::GetRopeAttachment(*endBody, record.ConnectedAnchor);
		return true;
	}

	// The attach rule (decision 3E): a path longer than Length sets Length to it, at most MaxLength.
	void PhysicsWorld::State::ApplyRopeAttachRule(const glm::dvec3& start, const glm::dvec3& end, PhysicsRopeSettings& settings)
	{
		const glm::dvec3 delta = end - start;
		const float path = static_cast<float>(std::sqrt(glm::dot(delta, delta)));
		if (path > settings.Length)
			settings.Length = std::min(path, settings.MaxLength);
	}

	// Forms `record`'s cable again at rest between its ends now.
	void PhysicsWorld::State::FormRopeCable(Detail::PhysicsRopeRecord& record) const
	{
		glm::dvec3 start(0.0);
		glm::dvec3 end(0.0);
		const bool attached = GetRopeEnds(record, start, end);
		record.Cable.Form(start, attached ? &end : nullptr, record.Settings, Detail::ToGlm(System->GetGravity()));
		record.StillTicks = 0;
		record.Sleeping = false;
	}

	bool PhysicsWorld::State::IsRopePointNear(const glm::dvec3& a, const glm::dvec3& b, double distance)
	{
		const glm::dvec3 delta = a - b;
		return glm::dot(delta, delta) <= distance * distance;
	}

	void PhysicsWorld::State::WakeRope(Detail::PhysicsRopeRecord& record)
	{
		record.Sleeping = false;
		record.StillTicks = 0;
		Utils::WakeRopeBody(*System, record.Body);
		Utils::WakeRopeBody(*System, record.ConnectedBody);
	}

	void PhysicsWorld::State::FreeRopeEndsOf(const JPH::BodyID& body)
	{
		for (auto& [handle, record] : Ropes)
		{
			if (record.Body != body && !(record.Attached && record.ConnectedBody == body))
				continue;
			RemoveRopeConstraint(record);
			if (record.Body == body)
				record.Body = JPH::BodyID();
			if (record.Attached && record.ConnectedBody == body)
			{
				record.Attached = false;
				record.ConnectedBody = JPH::BodyID();
			}
			record.Sleeping = false;
			record.StillTicks = 0;
		}
	}

	void PhysicsWorld::State::NotifyRopesShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass)
	{
		for (auto& [handle, record] : Ropes)
		{
			if (record.Constraint != nullptr)
				record.Constraint->NotifyShapeChanged(body, deltaCenterOfMass);
		}
	}

	void PhysicsWorld::State::MarkRopesPlaced(const JPH::BodyID& body)
	{
		for (auto& [handle, record] : Ropes)
		{
			if (record.Body == body || (record.Attached && record.ConnectedBody == body))
				record.Reform = true;
		}
	}

	void PhysicsWorld::State::DestroyAllRopes()
	{
		for (auto& [handle, record] : Ropes)
		{
			if (record.Constraint != nullptr)
				System->RemoveConstraint(record.Constraint.get());
		}
		Ropes.clear();
	}

	void PhysicsWorld::State::PrepareRopes()
	{
		for (Detail::PhysicsRopeRecord* record : OrderRopes())
		{
			glm::dvec3 start(0.0);
			glm::dvec3 end(0.0);
			const bool attached = GetRopeEnds(*record, start, end);
			record->StartFrom = start;
			record->EndFrom = attached ? end : record->Cable.GetWorldPoint(record->Cable.GetPoints().size() - 1);
		}
	}

	void PhysicsWorld::State::StepRopes(float deltaTime)
	{
		const glm::vec3 gravity = Detail::ToGlm(System->GetGravity());
		const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();
		for (Detail::PhysicsRopeRecord* pointer : OrderRopes())
		{
			Detail::PhysicsRopeRecord& record = *pointer;
			record.Broke = false;
			record.StepDelta = deltaTime;

			// The load path's readings: its impulses over the last collision step.
			if (record.Constraint != nullptr && CollisionStepDelta > 0.0f)
			{
				record.PathTension = record.Constraint->GetStartImpulse() / CollisionStepDelta;
				record.MaxTension = record.Constraint->GetMaxImpulse() / CollisionStepDelta;
				record.PathLength = record.Constraint->ComputePathLength();
				record.StartDirection = Detail::ToGlm(record.Constraint->GetStartDirection());
				record.EndDirection = Detail::ToGlm(record.Constraint->GetEndDirection());
			}
			else
			{
				record.PathTension = 0.0f;
				record.MaxTension = 0.0f;
			}

			// The break (decision 3E): above BreakForce the connected end lets go; the cable hangs from its start.
			if (record.Attached && record.Settings.BreakForce > 0.0f && record.MaxTension > record.Settings.BreakForce)
			{
				record.BreakTension = record.MaxTension;
				RemoveRopeConstraint(record);
				record.Attached = false;
				record.ConnectedBody = JPH::BodyID();
				record.Broke = true;
				record.Sleeping = false;
				record.StillTicks = 0;
			}

			glm::dvec3 start(0.0);
			glm::dvec3 end(0.0);
			const bool endPinned = GetRopeEnds(record, start, end);
			const JPH::Body* startBody = Utils::FindRopeBody(*System, record.Body);
			const JPH::Body* endBody = endPinned ? Utils::FindRopeBody(*System, record.ConnectedBody) : nullptr;
			record.Cable.Reanchor(start);
			if (record.Reform)
			{
				record.Reform = false;
				record.Cable.Form(start, endPinned ? &end : nullptr, record.Settings, gravity);
				record.Sleeping = false;
				record.StillTicks = 0;
				record.StartFrom = start;
				record.EndFrom = end;
			}
			if (!endPinned || record.Constraint == nullptr)
				record.PathLength = record.Cable.ComputeLength();

			// Sleep: a still cable whose ends sleep or cannot move stays as it is until an end, its air or a setting wakes it.
			const auto isAwake = [](const JPH::Body* body)
			{
				return body != nullptr && body->IsActive();
			};
			// The start's tension: the load path's pull along its first segment and the cable's weight and drag the start takes
			// (a sleeping cable keeps its last step's), 0 while the load path is slack or free.
			const auto readTension = [&record]()
			{
				record.Tension = 0.0f;
				if (record.PathTension > 0.0f)
					record.Tension = glm::length(record.PathTension * record.StartDirection + record.StartImpulse / record.StepDelta);
			};
			const bool endsAwake = isAwake(startBody) || isAwake(endBody);
			if (record.Sleeping && !endsAwake && !record.AirChanged)
			{
				record.Cable.Hold();
				readTension();
				continue;
			}
			// A cable woken (by its air or an end) counts its still ticks again.
			if (record.Sleeping)
			{
				record.Sleeping = false;
				record.StillTicks = 0;
			}
			record.AirChanged = false;

			Detail::RopeCableStepInput input;
			input.DeltaTime = deltaTime;
			input.Gravity = gravity;
			input.Start = Detail::RopeCableEnd{ .Pinned = startBody != nullptr, .From = record.StartFrom, .To = start };
			input.End = Detail::RopeCableEnd{ .Pinned = endPinned, .From = record.EndFrom, .To = end };
			input.PathLength = record.Constraint != nullptr ? record.PathLength : 0.0f;
			input.Tension = record.PathTension;
			input.Taut = record.Constraint != nullptr && record.PathTension > 0.0f;
			const Detail::RopeCableStepResult result = record.Cable.Step(input, record.Settings);
			record.StartImpulse = result.StartImpulse;
			record.EndImpulse = result.EndImpulse;
			readTension();

			// What the cable gives its Dynamic ends, at their attachments. A sleeping end takes it only when it would move faster
			// than Jolt's sleep threshold: smaller pulls on a resting body are what its contacts hold anyway.
			const float wakeSpeed = System->GetPhysicsSettings().mPointVelocitySleepThreshold;
			const auto give = [this, &locks, wakeSpeed](const JPH::BodyID& id, const glm::vec3& impulse, const glm::vec3& anchor)
			{
				if (id.IsInvalid() || impulse == glm::vec3(0.0f))
					return;
				const JPH::BodyLockWrite lock(locks, id);
				if (!lock.Succeeded() || !lock.GetBody().IsDynamic())
					return;
				JPH::Body& body = lock.GetBody();
				const float change = glm::length(impulse) * body.GetMotionProperties()->GetInverseMass();
				if (!body.IsActive() && change < wakeSpeed)
					return;
				const JPH::Vec3 joltImpulse = Detail::ToJolt(impulse);
				body.AddImpulse(joltImpulse);
				body.AddAngularImpulse(Utils::GetRopeArm(body, anchor).Cross(joltImpulse));
				if (!body.IsActive())
					System->GetBodyInterfaceNoLock().ActivateBody(id);
			};
			if (startBody != nullptr)
				give(record.Body, result.StartImpulse, record.Anchor);
			if (endPinned)
				give(record.ConnectedBody, result.EndImpulse, record.ConnectedAnchor);

			const bool endsStill = !isAwake(startBody) && !isAwake(endBody);
			if (endsStill && result.MaxSpeed < RopeSleepSpeed)
			{
				if (++record.StillTicks >= RopeSleepTicks)
				{
					record.Sleeping = true;
					record.Cable.Stop();
				}
			}
			else
				record.StillTicks = 0;
		}
	}

	Result<RopeHandle> PhysicsWorld::CreateRope(const PhysicsRopeDescription& description)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(Detail::IsPhysicsMainThread(), "PhysicsWorld::CreateRope called off the main thread");
		JPH::Body* start = Utils::FindRopeBody(*state.System, description.Body);
		if (start == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "the rope's body 0x{:08x} names no live body of this world", description.Body.GetValue());
		ENGINE_TRY(Utils::CheckRopePoint(description.Anchor, "anchor"));
		JPH::Body* connected = nullptr;
		ENGINE_TRY(Utils::CheckRopeEnd(*state.System, description.End, start, connected));
		ENGINE_TRY(Utils::CheckRopeSettings(description.Settings, state.Specification.Layers.GetLayerCount()));
		if (description.Points.size() == 1 || description.Points.size() > MaxRopePoints)
			return MakeError(ErrorCode::InvalidArgument, "a rope's points number 2 to {} (got {})", MaxRopePoints, description.Points.size());
		for (const glm::dvec3& point : description.Points)
		{
			const bool finite = std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
			const double limit = static_cast<double>(MaxPhysicsCoordinate);
			if (!finite || std::abs(point.x) > limit || std::abs(point.y) > limit || std::abs(point.z) > limit)
				return MakeError(ErrorCode::InvalidArgument, "a rope's point ({}, {}, {}) is not finite or beyond {} m", point.x, point.y, point.z, MaxPhysicsCoordinate);
		}

		Detail::PhysicsRopeRecord record;
		record.Body = start->GetID();
		record.Anchor = description.Anchor;
		record.Attached = description.End.Attached;
		record.ConnectedBody = connected != nullptr && connected != &JPH::Body::sFixedToWorld ? connected->GetID() : JPH::BodyID();
		record.ConnectedAnchor = description.End.ConnectedAnchor;
		record.Settings = description.Settings;
		record.Priority = description.Priority;

		glm::dvec3 startPoint(0.0);
		glm::dvec3 endPoint(0.0);
		const bool attached = state.GetRopeEnds(record, startPoint, endPoint);
		if (attached)
			State::ApplyRopeAttachRule(startPoint, endPoint, record.Settings);
		record.Cable.Form(startPoint, attached ? &endPoint : nullptr, record.Settings, Detail::ToGlm(state.System->GetGravity()), description.Points);
		state.AddRopeConstraint(record);
		Utils::WakeRopeBody(*state.System, record.Body);

		const RopeHandle handle(state.NextRope++);
		state.Ropes.emplace(handle.GetValue(), std::move(record));
		return handle;
	}

	void PhysicsWorld::DestroyRope(RopeHandle rope)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return;
		state.RemoveRopeConstraint(found->second);
		state.Ropes.erase(found);
	}

	bool PhysicsWorld::IsRopeValid(RopeHandle rope) const
	{
		return m_State->Ropes.contains(rope.GetValue());
	}

	Status PhysicsWorld::SetRopeSettings(RopeHandle rope, const PhysicsRopeSettings& settings)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		ENGINE_TRY(Utils::CheckRopeSettings(settings, state.Specification.Layers.GetLayerCount()));
		Detail::PhysicsRopeRecord& record = found->second;
		const PhysicsRopeSettings previous = record.Settings;
		record.Settings = settings;
		const bool rebuild = previous.CollideConnected != settings.CollideConnected || previous.VelocitySteps != settings.VelocitySteps
			|| previous.PositionSteps != settings.PositionSteps;
		if (rebuild && record.Constraint != nullptr)
		{
			state.RemoveRopeConstraint(record);
			state.AddRopeConstraint(record);
		}
		else if (record.Constraint != nullptr)
			record.Constraint->SetMaterial(settings.Length, settings.Stiffness, settings.Damping);
		if (previous.Length != settings.Length || previous.SegmentLength != settings.SegmentLength)
			record.Cable.UpdateMaterial(settings);
		state.WakeRope(record);
		return {};
	}

	Status PhysicsWorld::SetRopeEnd(RopeHandle rope, const PhysicsRopeEndDescription& end)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		Detail::PhysicsRopeRecord& record = found->second;
		const JPH::Body* start = Utils::FindRopeBody(*state.System, record.Body);
		JPH::Body* connected = nullptr;
		ENGINE_TRY(Utils::CheckRopeEnd(*state.System, end, start, connected));

		state.RemoveRopeConstraint(record);
		const glm::dvec3 cableEnd = record.Cable.GetWorldPoint(record.Cable.GetPoints().size() - 1);
		record.Attached = end.Attached;
		record.ConnectedBody = connected != nullptr && connected != &JPH::Body::sFixedToWorld ? connected->GetID() : JPH::BodyID();
		record.ConnectedAnchor = end.ConnectedAnchor;
		if (record.Attached)
		{
			glm::dvec3 startPoint(0.0);
			glm::dvec3 endPoint(0.0);
			if (state.GetRopeEnds(record, startPoint, endPoint))
			{
				State::ApplyRopeAttachRule(startPoint, endPoint, record.Settings);
				record.Cable.UpdateMaterial(record.Settings);
				// A body made again where the end already was keeps the cable; an end attached elsewhere forms it again.
				if (!State::IsRopePointNear(cableEnd, endPoint, record.Cable.GetSpacing()))
					state.FormRopeCable(record);
			}
			state.AddRopeConstraint(record);
		}
		state.WakeRope(record);
		return {};
	}

	Status PhysicsWorld::SetRopeStart(RopeHandle rope, BodyHandle body, const glm::vec3& anchor)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		Detail::PhysicsRopeRecord& record = found->second;
		JPH::Body* start = Utils::FindRopeBody(*state.System, body);
		if (start == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "the rope's body 0x{:08x} names no live body of this world", body.GetValue());
		if (record.Attached && start->GetID() == record.ConnectedBody)
			return MakeError(ErrorCode::InvalidArgument, "a rope joins two bodies, and both of its ends are 0x{:08x}", body.GetValue());
		ENGINE_TRY(Utils::CheckRopePoint(anchor, "anchor"));

		state.RemoveRopeConstraint(record);
		const glm::dvec3 cableStart = record.Cable.GetWorldPoint(0);
		record.Body = start->GetID();
		record.Anchor = anchor;
		// A body made again where the start already was keeps the cable; a start elsewhere forms it again under the attach rule.
		if (!State::IsRopePointNear(cableStart, Utils::GetRopeAttachment(*start, anchor), record.Cable.GetSpacing()))
		{
			glm::dvec3 startPoint(0.0);
			glm::dvec3 endPoint(0.0);
			if (state.GetRopeEnds(record, startPoint, endPoint))
			{
				State::ApplyRopeAttachRule(startPoint, endPoint, record.Settings);
				record.Cable.UpdateMaterial(record.Settings);
			}
			state.FormRopeCable(record);
		}
		state.AddRopeConstraint(record);
		state.WakeRope(record);
		return {};
	}

	void PhysicsWorld::SetRopePriority(RopeHandle rope, uint32_t priority)
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		if (found == m_State->Ropes.end())
			return;
		found->second.Priority = priority;
		if (found->second.Constraint != nullptr)
			found->second.Constraint->SetConstraintPriority(priority);
	}

	Status PhysicsWorld::SetRopeAir(RopeHandle rope, std::span<const glm::vec3> air)
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		if (found == m_State->Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		Detail::PhysicsRopeRecord& record = found->second;
		if (air.size() != record.Cable.GetPoints().size())
			return MakeError(ErrorCode::InvalidArgument, "a rope of {} points takes {} air velocities (got {})", record.Cable.GetPoints().size(),
				record.Cable.GetPoints().size(), air.size());
		for (const glm::vec3& velocity : air)
		{
			if (!Detail::IsFinite(velocity) || !IsWithinPhysicsRange(velocity))
				return MakeError(ErrorCode::InvalidArgument, "an air velocity ({}, {}, {}) is not finite or beyond {} m/s", velocity.x, velocity.y, velocity.z,
					MaxPhysicsCoordinate);
		}
		if (!std::equal(air.begin(), air.end(), record.Cable.GetAir().begin(), record.Cable.GetAir().end()))
		{
			record.Cable.SetAir(air);
			record.AirChanged = true;
		}
		return {};
	}

	Result<float> PhysicsWorld::StepRopeWinch(RopeHandle rope, float deltaTime)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		if (!Detail::IsFinite(deltaTime) || deltaTime <= 0.0f)
			return MakeError(ErrorCode::InvalidArgument, "a winch step needs a finite, positive duration (got {} s)", deltaTime);
		Detail::PhysicsRopeRecord& record = found->second;
		PhysicsRopeSettings& settings = record.Settings;

		// The target: WinchSpeed, or no faster than standing while reeling in against a start's tension above WinchMaxForce
		// (a stall).
		float target = settings.WinchSpeed;
		if (settings.WinchMaxForce > 0.0f && record.Tension > settings.WinchMaxForce)
			target = std::max(target, 0.0f);
		const float ramp = settings.WinchAcceleration * deltaTime;
		record.WinchSpeed = std::clamp(target, record.WinchSpeed - ramp, record.WinchSpeed + ramp);
		if (record.WinchSpeed == 0.0f)
			return settings.Length;

		float length = settings.Length + record.WinchSpeed * deltaTime;
		if (length <= settings.MinLength)
		{
			length = settings.MinLength;
			record.WinchSpeed = std::max(record.WinchSpeed, 0.0f);
		}
		if (length >= settings.MaxLength)
		{
			length = settings.MaxLength;
			record.WinchSpeed = std::min(record.WinchSpeed, 0.0f);
		}
		if (length != settings.Length)
		{
			settings.Length = length;
			if (record.Constraint != nullptr)
				record.Constraint->SetMaterial(settings.Length, settings.Stiffness, settings.Damping);
			record.Cable.UpdateMaterial(settings);
			state.WakeRope(record);
		}
		return settings.Length;
	}

	PhysicsRopeState PhysicsWorld::GetRopeState(RopeHandle rope) const
	{
		const State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return {};
		const Detail::PhysicsRopeRecord& record = found->second;
		const Detail::RopeCable& cable = record.Cable;
		PhysicsRopeState reading;
		reading.Tension = record.Tension;
		reading.MaxTension = record.MaxTension;
		reading.PathLength = record.PathLength;
		reading.Length = record.Settings.Length;
		reading.WinchSpeed = record.WinchSpeed;
		reading.Attached = record.Attached;
		reading.Broke = record.Broke;
		reading.BreakTension = record.Broke ? record.BreakTension : 0.0f;
		reading.Sleeping = record.Sleeping;
		reading.Wraps = record.Constraint != nullptr ? static_cast<uint32_t>(record.Constraint->GetRuns().size()) : 0;

		const float inverseDelta = record.StepDelta > 0.0f ? 1.0f / record.StepDelta : 0.0f;
		const auto readEnd = [&state, &cable](const JPH::BodyID& id, const glm::vec3& anchor, bool isStart, PhysicsRopeEndState& end)
		{
			const JPH::Body* body = Utils::FindRopeBody(*state.System, id);
			if (body != nullptr)
			{
				end.Position = glm::vec3(Utils::GetRopeAttachment(*body, anchor));
				end.Velocity = body->IsStatic() ? glm::vec3(0.0f) : Detail::ToGlm(body->GetPointVelocityCOM(Utils::GetRopeArm(*body, anchor)));
				return;
			}
			const size_t index = isStart ? 0 : cable.GetPoints().size() - 1;
			end.Position = glm::vec3(cable.GetWorldPoint(index));
			end.Velocity = cable.GetVelocities()[index];
		};
		readEnd(record.Body, record.Anchor, true, reading.Start);
		if (record.Attached && record.ConnectedBody.IsInvalid())
			reading.End.Position = record.ConnectedAnchor;
		else
			readEnd(record.Attached ? record.ConnectedBody : JPH::BodyID(), record.ConnectedAnchor, false, reading.End);
		const float pull = record.Constraint != nullptr ? record.PathTension : 0.0f;
		reading.Start.Force = pull * record.StartDirection + record.StartImpulse * inverseDelta;
		reading.End.Force = pull * record.EndDirection + record.EndImpulse * inverseDelta;
		return reading;
	}

	std::vector<glm::vec3> PhysicsWorld::GetRopePoints(RopeHandle rope) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		return found == m_State->Ropes.end() ? std::vector<glm::vec3>() : found->second.Cable.GetPoints();
	}

	std::vector<glm::vec3> PhysicsWorld::GetRopePreviousPoints(RopeHandle rope) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		return found == m_State->Ropes.end() ? std::vector<glm::vec3>() : found->second.Cable.GetPreviousPoints();
	}

	glm::dvec3 PhysicsWorld::GetRopeCableAnchor(RopeHandle rope) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		return found == m_State->Ropes.end() ? glm::dvec3(0.0) : found->second.Cable.GetAnchor();
	}

	void PhysicsWorld::AppendRopeState(RopeHandle rope, std::vector<std::byte>& bytes) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		if (found == m_State->Ropes.end())
			return;
		const Detail::PhysicsRopeRecord& record = found->second;
		Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(record.WinchSpeed));
		Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>(record.Attached ? 1 : 0));
		Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>(record.Sleeping ? 1 : 0));
		Detail::AppendRopeHashValue(bytes, record.StillTicks);
		record.Cable.AppendState(bytes);
	}

	uint32_t PhysicsWorld::GetRopeCount() const
	{
		return static_cast<uint32_t>(m_State->Ropes.size());
	}

}
