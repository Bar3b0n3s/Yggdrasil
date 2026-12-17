#include "EnginePCH.h"
#include "Engine/Automation/Methods/PhysicsMethods.h"

#include "Engine/Automation/Methods/AutomationMethodContext.h"
#include "Engine/Automation/Methods/SharedMethodSupport.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Core/Assert.h"
#include "Engine/Physics/CharacterController.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"

#include <nlohmann/json.hpp>

#include <format>
#include <utility>

// physics.bodyInfo (Docs/Decisions/0014-m11-decisions.md decision 18), physics.jointInfo (M37,
// Docs/Decisions/0054-m37-joints.md decision 10), physics.vehicleInfo (M44, Docs/Decisions/0062-m44-wheeled-vehicles.md
// decision 3) and physics.ropeInfo (M70, Docs/Decisions/0094-m70-ropes.md decision 3I): reads of the play session's
// PhysicsSystem, mapped to the reflected results. Shared by the Editor and the Runtime.

namespace Engine {

	namespace Utils {

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3J): a terrain layer's {layer, name} for groundSurface and a
		// wheel's surface, the name the layer's Surface (empty when it names none or the surface is unknown now).
		static VariantValue MakeSurfaceLayer(int32_t layer, const std::optional<PhysicsSurfaceInfo>& surface)
		{
			return VariantValue(Json{ { "layer", layer }, { "name", surface.has_value() ? surface->Name : std::string() } });
		}

		// {id, name, path} of the entity `id` of `scene`, or just its id when the scene no longer holds it (a partner whose
		// destruction is pending: its pairs close at the next flush).
		static EntitySummary SummarizeEntityId(const AutomationMethodContext& context, const Scene& scene, UUID id)
		{
			const ConstEntity entity = scene.FindEntityByID(id);
			if (entity.IsValid())
				return context.MakeEntitySummary(entity);
			EntitySummary summary;
			summary.Id = FormatOptionalUUID(id);
			return summary;
		}

		static BodyType ToBodyType(PhysicsMotionType type)
		{
			switch (type)
			{
				case PhysicsMotionType::Static:    return BodyType::Static;
				case PhysicsMotionType::Kinematic: return BodyType::Kinematic;
				case PhysicsMotionType::Dynamic:   return BodyType::Dynamic;
			}

			ENGINE_CORE_ASSERT(false, "Unknown PhysicsMotionType {}", std::to_underlying(type));
			return BodyType::Static;
		}

		// SummarizeEntityId's summary as JSON ({id, name, path}, EntitySummary's registered names), or null for the invalid UUID.
		static VariantValue SummarizeNullableEntityId(const AutomationMethodContext& context, const Scene& scene, UUID id)
		{
			if (!id.IsValid())
				return VariantValue();
			const EntitySummary summary = SummarizeEntityId(context, scene, id);
			return VariantValue(Json{ { "id", summary.Id }, { "name", summary.Name }, { "path", summary.Path } });
		}

		// The registry's JointMotorMode of the world's motor.
		static JointMotorMode ToJointMotorMode(PhysicsJointMotor motor)
		{
			switch (motor)
			{
				case PhysicsJointMotor::Off:      return JointMotorMode::Off;
				case PhysicsJointMotor::Velocity: return JointMotorMode::Velocity;
				case PhysicsJointMotor::Position: return JointMotorMode::Position;
			}
			ENGINE_CORE_ASSERT(false, "Unknown PhysicsJointMotor {}", std::to_underlying(motor));
			return JointMotorMode::Off;
		}

		// The play session, or InvalidState "not playing" naming what needs one.
		static Result<PlaySession*> RequirePhysicsSession(AutomationMethodContext& context, std::string_view what)
		{
			PlaySession* session = context.GetPlaySession();
			if (session == nullptr)
			{
				return std::unexpected(Error(ErrorCode::InvalidState, std::format("not playing: {} exist only in a play session", what))
						.WithHint("start one with play.start {mode: \"simulate\"} (physics without scripts and audio) or play.start, then step it"));
			}
			return session;
		}

	}

	namespace Automation {

		Result<PhysicsBodyInfoResult> PhysicsBodyInfo(AutomationMethodContext& context, const PhysicsBodyInfoParams& params)
		{
			PlaySession* session = context.GetPlaySession();
			if (session == nullptr)
			{
				return std::unexpected(Error(ErrorCode::InvalidState, "not playing: physics bodies exist only in a play session")
						.WithHint("start one with play.start {mode: \"simulate\"} (physics without scripts and audio) or play.start, then step it"));
			}
			Scene& scene = session->GetScene();
			ENGINE_TRY_ASSIGN(const Entity entity, context.ResolveEntity(scene, params.Entity, "/entity"));
			const std::optional<PhysicsBodyReport> report = session->GetPhysics().GetBodyInfo(entity.GetUUID());
			if (!report.has_value())
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::NotFound, "/entity",
					std::format("entity '{}' ({}) has no physics body", entity.GetName(), entity.GetUUID().ToString()),
					"bodies come from a RigidBody, a CharacterController or colliders on an active entity; project.validate lists the bodies "
					"a diagnostic refuses"));
			}

			PhysicsBodyInfoResult result;
			result.Entity = context.MakeEntitySummary(entity);
			result.Body = Utils::SummarizeEntityId(context, scene, report->Owner);
			result.Origin = report->Origin;
			result.Type = Utils::ToBodyType(report->MotionType);
			result.IsSensor = report->IsSensor;
			result.Layer = report->LayerName;
			result.Colliders.reserve(report->Colliders.size());
			for (const UUID collider : report->Colliders)
				result.Colliders.push_back(Utils::SummarizeEntityId(context, scene, collider));
			result.Position = report->Pose.Position;
			result.Rotation = report->Pose.Rotation;
			result.LinearVelocity = report->LinearVelocity;
			result.AngularVelocity = report->AngularVelocity;
			result.Sleeping = report->IsSleeping;
			if (!report->Bounds.IsEmpty())
			{
				result.BoundsMin = report->Bounds.Min;
				result.BoundsMax = report->Bounds.Max;
			}
			result.Contacts.reserve(report->Contacts.size());
			for (const PhysicsContactInfo& contact : report->Contacts)
			{
				result.Contacts.push_back(PhysicsContactSummary{
					.Other = Utils::SummarizeEntityId(context, scene, contact.Other),
					.Collider = Utils::SummarizeEntityId(context, scene, contact.Collider),
					.OtherCollider = Utils::SummarizeEntityId(context, scene, contact.OtherCollider),
					.IsTrigger = contact.IsTrigger,
					.SinceTick = ToAutomationCounter(contact.SinceTick),
				});
			}
			if (report->Character.has_value())
			{
				result.Grounded = report->Character->IsGrounded;
				result.GroundNormal = report->Character->GroundNormal;
				if (report->Character->GroundCollider.IsValid())
					result.GroundCollider = Utils::SummarizeEntityId(context, scene, report->Character->GroundCollider);
				result.Squeezed = report->Character->IsSqueezed;
				if (report->Character->SqueezedBy.IsValid())
					result.SqueezedBy = Utils::SummarizeEntityId(context, scene, report->Character->SqueezedBy);
				result.LastMove = report->Character->LastMove == CharacterMoveMode::Free ? "Free" : "Walk";
				// M55: the ride.
				if (report->Character->RideBody.IsValid())
					result.RideBody = Utils::SummarizeEntityId(context, scene, report->Character->RideBody);
				result.AirMomentum = report->Character->AirMomentum;
				// M54: the terrain layer underfoot, with its name.
				if (report->Character->IsGrounded && report->Character->GroundLayer >= 0)
				{
					const std::optional<PhysicsSurfaceInfo> ground =
						session->GetPhysics().GetTerrainLayerSurface(report->Character->GroundCollider, report->Character->GroundLayer);
					result.GroundSurface = Utils::MakeSurfaceLayer(report->Character->GroundLayer, ground);
				}
			}
			result.CenterOfMass = report->CenterOfMass;
			// M47: the buoyancy item's last application.
			if (report->Buoyancy.has_value())
			{
				result.Buoyancy = VariantValue(Json{ { "water", Utils::SummarizeNullableEntityId(context, scene, report->Buoyancy->Water).Get() },
					{ "submergedVolume", report->Buoyancy->SubmergedVolume },
					{ "totalVolume", report->Buoyancy->TotalVolume } });
			}
			result.Tick = ToAutomationCounter(session->GetTick());
			return result;
		}

		Result<PhysicsJointInfoResult> PhysicsJointInfo(AutomationMethodContext& context, const PhysicsJointInfoParams& params)
		{
			ENGINE_TRY_ASSIGN(PlaySession* const session, Utils::RequirePhysicsSession(context, "joints"));
			Scene& scene = session->GetScene();
			ENGINE_TRY_ASSIGN(const Entity entity, context.ResolveEntity(scene, params.Entity, "/entity"));
			const std::optional<PhysicsJointReport> report = session->GetPhysics().GetJointInfo(entity.GetUUID());
			if (!report.has_value())
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::NotFound, "/entity",
					std::format("entity '{}' ({}) has no joint", entity.GetName(), entity.GetUUID().ToString()),
					"a joint is a HingeJoint, SliderJoint, DistanceJoint, FixedJoint, PointJoint, SwingTwistJoint, ConeJoint, SixDofJoint, PathJoint, "
					"PulleyJoint, GearJoint or RackAndPinionJoint component; physics.bodyInfo reports bodies"));
			}

			PhysicsJointInfoResult result;
			result.Entity = context.MakeEntitySummary(entity);
			result.Type = report->Type;
			result.Body = Utils::SummarizeNullableEntityId(context, scene, report->Body);
			result.ConnectedBody = Utils::SummarizeNullableEntityId(context, scene, report->Connected);
			result.Created = report->Created;
			result.Broken = report->Broken;
			result.Angle = report->Angle;
			result.Position = report->Position;
			result.Distance = report->Distance;
			result.Force = report->Force;
			result.Torque = report->Torque;
			result.Motor = Utils::ToJointMotorMode(report->Motor);
			result.Tick = ToAutomationCounter(session->GetTick());
			// M69.
			result.Twist = report->Twist;
			result.Swing = report->Swing;
			result.Translation = report->Translation;
			result.Rotation = report->Rotation;
			result.PathPosition = report->PathPosition;
			result.Length = report->Length;
			result.Error = report->Error;
			return result;
		}

		Result<PhysicsVehicleInfoResult> PhysicsVehicleInfo(AutomationMethodContext& context, const PhysicsVehicleInfoParams& params)
		{
			ENGINE_TRY_ASSIGN(PlaySession* const session, Utils::RequirePhysicsSession(context, "vehicles"));
			Scene& scene = session->GetScene();
			ENGINE_TRY_ASSIGN(const Entity entity, context.ResolveEntity(scene, params.Entity, "/entity"));
			const std::optional<PhysicsVehicleReport> report = session->GetPhysics().GetVehicleInfo(entity.GetUUID());
			if (!report.has_value())
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::NotFound, "/entity",
					std::format("entity '{}' ({}) is neither a vehicle nor a wheel", entity.GetName(), entity.GetUUID().ToString()),
					"a vehicle is a WheeledVehicle on a body's entity and its wheels are VehicleWheel entities below it; physics.bodyInfo "
					"reports bodies"));
			}

			PhysicsVehicleInfoResult result;
			result.Entity = Utils::SummarizeEntityId(context, scene, report->Entity);
			result.Body = Utils::SummarizeNullableEntityId(context, scene, report->Body);
			result.Created = report->Created;
			result.Speed = report->Speed;
			result.EngineRpm = report->EngineRpm;
			result.Gear = report->Gear;
			result.Clutch = report->Clutch;
			result.Shifting = report->Shifting;
			result.Wheels.reserve(report->Wheels.size());
			for (const PhysicsVehicleWheelReport& wheel : report->Wheels)
			{
				// M54: the touched cell's terrain layer, with its name.
				VariantValue surface;
				if (wheel.Touching && wheel.Layer >= 0)
					surface = Utils::MakeSurfaceLayer(wheel.Layer, session->GetPhysics().GetTerrainLayerSurface(wheel.Collider, wheel.Layer));
				result.Wheels.push_back(PhysicsVehicleWheelSummary{
					.Entity = Utils::SummarizeEntityId(context, scene, wheel.Entity),
					.Touching = wheel.Touching,
					.Point = wheel.Point,
					.Normal = wheel.Normal,
					.Collider = Utils::SummarizeNullableEntityId(context, scene, wheel.Collider),
					.SuspensionLength = wheel.SuspensionLength,
					.SuspensionForce = wheel.SuspensionForce,
					.Rotation = wheel.Rotation,
					.SteerAngle = wheel.SteerAngle,
					.AngularVelocity = wheel.AngularVelocity,
					.LongitudinalSlip = wheel.LongitudinalSlip,
					.LateralSlip = wheel.LateralSlip,
					.Surface = std::move(surface),
				});
			}
			result.Tick = ToAutomationCounter(session->GetTick());
			return result;
		}

		Result<PhysicsRopeInfoResult> PhysicsRopeInfo(AutomationMethodContext& context, const PhysicsRopeInfoParams& params)
		{
			ENGINE_TRY_ASSIGN(PlaySession* const session, Utils::RequirePhysicsSession(context, "ropes"));
			Scene& scene = session->GetScene();
			ENGINE_TRY_ASSIGN(const Entity entity, context.ResolveEntity(scene, params.Entity, "/entity"));
			std::optional<PhysicsRopeReport> report = session->GetPhysics().GetRopeInfo(entity.GetUUID());
			if (!report.has_value())
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::NotFound, "/entity",
					std::format("entity '{}' ({}) has no rope", entity.GetName(), entity.GetUUID().ToString()),
					"a rope is a Rope component; physics.jointInfo reports joints and physics.bodyInfo bodies"));
			}

			const auto summarizeEnd = [](const PhysicsRopeEndReport& end)
			{
				return PhysicsRopeEndSummary{ .Position = end.Position, .Velocity = end.Velocity, .Force = end.Force };
			};
			PhysicsRopeInfoResult result;
			result.Entity = context.MakeEntitySummary(entity);
			result.Body = Utils::SummarizeNullableEntityId(context, scene, report->Body);
			result.ConnectedBody = Utils::SummarizeNullableEntityId(context, scene, report->Connected);
			result.Created = report->Created;
			result.Broken = report->Broken;
			result.Attached = report->Attached;
			result.Length = report->Length;
			result.PathLength = report->PathLength;
			result.Tension = report->Tension;
			result.WinchSpeed = report->WinchSpeed;
			result.MaterialExcess = report->MaterialExcess;
			result.Start = summarizeEnd(report->Start);
			result.End = summarizeEnd(report->End);
			result.Points = std::move(report->Points);
			result.Contacts.reserve(report->Contacts.size());
			for (const PhysicsRopeContactReport& contact : report->Contacts)
			{
				result.Contacts.push_back(PhysicsRopeContactSummary{ .Point = contact.Point,
					.Normal = contact.Normal,
					.Entity = Utils::SummarizeNullableEntityId(context, scene, contact.Entity),
					.Distance = contact.Distance,
					.Wrap = contact.Wrap });
			}
			result.Wraps = report->Wraps;
			result.Sleeping = report->Sleeping;
			result.Tick = ToAutomationCounter(session->GetTick());
			return result;
		}

	}

	void RegisterPhysicsMethodTypes(TypeRegistry& registry)
	{
		registry.Enum<PhysicsBodyOrigin>("PhysicsBodyOrigin", "Why a physics body exists (§5.3 composition rules).")
			.Entry(PhysicsBodyOrigin::RigidBody, "RigidBody", "The owner's RigidBody, with its own colliders and those of collider-only descendants.")
			.Entry(PhysicsBodyOrigin::ImplicitStatic, "ImplicitStatic", "Solid colliders without a RigidBody above them: a static body.")
			.Entry(PhysicsBodyOrigin::ImplicitSensor, "ImplicitSensor",
				"Trigger colliders on an entity without its own RigidBody: a kinematic sensor that follows the entity.")
			.Entry(PhysicsBodyOrigin::Character, "Character", "The owner's CharacterController; its body is the controller's inner capsule.")
			.Entry(PhysicsBodyOrigin::Foliage, "Foliage",
				"One 32 m cell of a Foliage's instance colliders: a static compound body beside the composition's, which physics.bodyInfo never "
				"reports.");

		registry.Struct<PhysicsBodyInfoParams>("PhysicsBodyInfoParams", "The params of physics.bodyInfo.")
			.Field("entity", &PhysicsBodyInfoParams::Entity, "An entity of the play scene: 16 hex digits, a unique id prefix or a path.");

		registry.Struct<PhysicsContactSummary>("PhysicsContactSummary", "One active contact pair of a body, from its side.")
			.Field("other", &PhysicsContactSummary::Other, "The partner body's owner.")
			.Field("collider", &PhysicsContactSummary::Collider, "This body's collider entity of the first sub-shape pair that touched.")
			.Field("otherCollider", &PhysicsContactSummary::OtherCollider, "The partner's collider entity of that sub-shape pair.")
			.Field("isTrigger", &PhysicsContactSummary::IsTrigger, "A sensor pair (trigger events), not a collision.")
			.Field("sinceTick", &PhysicsContactSummary::SinceTick, "The world's tick whose physics step reported the pair's enter (play.state's worldTick, which holds while the world is paused, so after a world pause it is behind play.state's tick).");

		registry.Struct<PhysicsBodyInfoResult>("PhysicsBodyInfoResult", "The physics body of an entity of the play scene.")
			.Field("entity", &PhysicsBodyInfoResult::Entity, "The entity asked about.")
			.Field("body", &PhysicsBodyInfoResult::Body, "The body's owner: the entity itself, or the ancestor whose compound holds its colliders.")
			.Field("origin", &PhysicsBodyInfoResult::Origin, "Why the body exists.")
			.Field("type", &PhysicsBodyInfoResult::Type, "How the body moves; a Static RigidBody whose colliders are triggers is Kinematic.")
			.Field("isSensor", &PhysicsBodyInfoResult::IsSensor, "Whether the body is a trigger (detects overlaps without colliding).")
			.Field("layer", &PhysicsBodyInfoResult::Layer, "The body's physics layer (a name of the project's PhysicsSettings.Layers).")
			.Field("colliders", &PhysicsBodyInfoResult::Colliders, "The collider entities of the body, in sub-shape order; empty for a character.")
			.Field("position", &PhysicsBodyInfoResult::Position, "The body origin's world position in metres (a character's base).")
			.Field("rotation", &PhysicsBodyInfoResult::Rotation, "The body's world rotation.")
			.Field("linearVelocity", &PhysicsBodyInfoResult::LinearVelocity, "The linear velocity in m/s.")
			.Field("angularVelocity", &PhysicsBodyInfoResult::AngularVelocity, "The angular velocity in rad/s.")
			.Field("sleeping", &PhysicsBodyInfoResult::Sleeping, "Whether the body is asleep (at rest, not simulated until something wakes it).")
			.Field("boundsMin", &PhysicsBodyInfoResult::BoundsMin, "The minimum corner of the body's world bounding box, in metres.")
			.Field("boundsMax", &PhysicsBodyInfoResult::BoundsMax, "The maximum corner of the body's world bounding box, in metres.")
			.Field("contacts", &PhysicsBodyInfoResult::Contacts, "The body's active contact pairs, sorted by the partner's id.")
			.Field("grounded", &PhysicsBodyInfoResult::Grounded, "A character standing on walkable ground; false for other bodies.")
			.Field("groundNormal", &PhysicsBodyInfoResult::GroundNormal, "The normal of a grounded character's ground; (0, 1, 0) otherwise.")
			.Field("groundCollider", &PhysicsBodyInfoResult::GroundCollider,
				"The collider entity a grounded character's last update stood on (another character's entity when it stood on one), as "
				"CharacterController:GetGroundCollider reads it; empty for other bodies, a character in the air, and a ground that is disabled or "
				"destroyed.")
			.Field("squeezed", &PhysicsBodyInfoResult::Squeezed,
				"Whether a character's last update found it squeezed (a Kinematic body, or a Dynamic one not lighter than it, pushing it while "
				"something else holds it), as CharacterController:IsSqueezed reads it; false for other bodies.")
			.Field("squeezedBy", &PhysicsBodyInfoResult::SqueezedBy,
				"The owner of the body that squeezed a character in its last update, as CharacterController:GetSqueezingBody reads it; empty "
				"when it is not squeezed, for other bodies, and when that entity is disabled or destroyed.")
			.Field("centerOfMass", &PhysicsBodyInfoResult::CenterOfMass,
				"The world position of the body's centre of mass, in metres: its colliders' centre of mass, moved by a MassProperties' "
				"CenterOfMassOffset (a character's capsule centre).")
			.Field("buoyancy", &PhysicsBodyInfoResult::Buoyancy,
				"For a body whose owner holds a Buoyancy, what the physics last floated it with: {water (the Buoyancy's Water when set; else "
				"the water whose planes held the most of the submerged volume, null when nothing was submerged; as {id, name, path}), "
				"submergedVolume, totalVolume (m^3)}, kept while it sleeps and 0 while it is skipped as invalid; null for any other body.")
			.Field("lastMove", &PhysicsBodyInfoResult::LastMove,
				"\"Free\" when a character's last update was a free move (CharacterController:MoveFree while the character was not grounded "
				"as the update began: on walkable ground and not leaving it faster than 0.1 m/s), so it can read \"Free\" beside grounded true "
				"in the update that lands; \"Walk\" otherwise; empty for other bodies.")
			.Field("rideBody", &PhysicsBodyInfoResult::RideBody,
				"The owner of the body a character rode in its last physics step (CharacterController.RideGround), as "
				"CharacterController:GetRideBody reads it; empty when it rode none, for other bodies, and when that entity is disabled or "
				"destroyed.")
			.Field("airMomentum", &PhysicsBodyInfoResult::AirMomentum,
				"A character's air momentum in m/s: the horizontal velocity a ride that ended in the air (a jump or a step off the body it "
				"rode) left it, which each of its updates in the air adds until it lands, is teleported or makes a free move; zero otherwise "
				"and for other bodies.")
			.Field("groundSurface", &PhysicsBodyInfoResult::GroundSurface,
				"For a grounded character on a TerrainCollider whose layers name surfaces, the terrain layer of the cell underfoot, as "
				"CharacterController:GetGroundSurface reads it: {layer (0-based), name (its Surface, empty when it names none)}; null otherwise "
				"and for other bodies.")
			.Field("tick", &PhysicsBodyInfoResult::Tick, "The play session's tick when the body was read.");

		// M37 (Docs/Decisions/0054-m37-joints.md decision 10).
		registry.Struct<PhysicsJointInfoParams>("PhysicsJointInfoParams", "The params of physics.jointInfo.")
			.Field("entity", &PhysicsJointInfoParams::Entity, "An entity of the play scene holding a joint: 16 hex digits, a unique id prefix or a path.");

		registry.Struct<PhysicsJointInfoResult>("PhysicsJointInfoResult", "The joint of an entity of the play scene, as the play session holds it.")
			.Field("entity", &PhysicsJointInfoResult::Entity, "The joint's entity.")
			.Field("type", &PhysicsJointInfoResult::Type, "Which joint component the entity holds.")
			.Field("body", &PhysicsJointInfoResult::Body,
				"The owner of the joint's body, the RigidBody at or above the joint's entity, as {id, name, path}; null when the joint has none "
				"and for a gear or rack and pinion, which joins two joints rather than bodies.")
			.Field("connectedBody", &PhysicsJointInfoResult::ConnectedBody,
				"The owner of the body the joint joins its body to, as {id, name, path}; null when it joins the world (or the end resolves to "
				"no body) and for a gear or rack and pinion.")
			.Field("created", &PhysicsJointInfoResult::Created,
				"Whether the joint is in force; false for a joint that is refused (PHYSICS_JOINT_INVALID), broken, disabled or not made yet.")
			.Field("broken", &PhysicsJointInfoResult::Broken, "The component's Broken: the joint broke (or was written broken) and joins nothing.")
			.Field("angle", &PhysicsJointInfoResult::Angle,
				"A hinge's angle in degrees from the pose it was made in, or a cone joint's angle between its axes, after the last physics step; "
				"0 for the other types and while not in force.")
			.Field("position", &PhysicsJointInfoResult::Position,
				"A slider's position in metres along its axis from the pose it was made in, after the last physics step; 0 otherwise.")
			.Field("distance", &PhysicsJointInfoResult::Distance,
				"A distance joint's distance in metres between its anchors, after the last physics step; 0 otherwise.")
			.Field("force", &PhysicsJointInfoResult::Force,
				"The force the joint applied over the last collision step, in newtons, as the break test measures it; 0 while not in force.")
			.Field("torque", &PhysicsJointInfoResult::Torque,
				"The torque the joint applied over the last collision step, in newton metres; 0 for a distance joint and while not in force.")
			.Field("motor", &PhysicsJointInfoResult::Motor, "A hinge's, slider's or path joint's motor; Off for the other types.")
			.Field("tick", &PhysicsJointInfoResult::Tick, "The play session's tick when the joint was read.")
			// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3G).
			.Field("twist", &PhysicsJointInfoResult::Twist,
				"A swing-twist joint's twist in degrees about its twist axis from the pose it was made in, after the last physics step; 0 "
				"otherwise.")
			.Field("swing", &PhysicsJointInfoResult::Swing,
				"A swing-twist joint's swing in degrees about its Y axis and its Z axis from the pose it was made in, after the last physics "
				"step; 0 otherwise.")
			.Field("translation", &PhysicsJointInfoResult::Translation,
				"A six-DOF joint's translation in metres along its X, Y and Z axes from the pose it was made in, after the last physics step; 0 "
				"otherwise.")
			.Field("rotation", &PhysicsJointInfoResult::Rotation,
				"A six-DOF joint's rotation in degrees from the pose it was made in, its twist about X and swing about Y and Z, after the last "
				"physics step; 0 otherwise.")
			.Field("pathPosition", &PhysicsJointInfoResult::PathPosition,
				"Where a path joint's body rides, in metres along its path from the first point, after the last physics step; 0 otherwise.")
			.Field("length", &PhysicsJointInfoResult::Length,
				"A pulley joint's rope length in metres (the connected side's segment plus Ratio times its own), after the last physics step; 0 "
				"otherwise.")
			.Field("error", &PhysicsJointInfoResult::Error,
				"How far a coupling is out of mesh after the last physics step: a gear joint's phase error in degrees, a rack and pinion's in "
				"metres; 0 otherwise.");

		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3).
		registry.Struct<PhysicsVehicleInfoParams>("PhysicsVehicleInfoParams", "The params of physics.vehicleInfo.")
			.Field("entity", &PhysicsVehicleInfoParams::Entity,
				"An entity of the play scene holding a WheeledVehicle, or a VehicleWheel below one: 16 hex digits, a unique id prefix or a "
				"path.");

		registry.Struct<PhysicsVehicleWheelSummary>("PhysicsVehicleWheelSummary", "One wheel of a vehicle, after the last physics step.")
			.Field("entity", &PhysicsVehicleWheelSummary::Entity, "The wheel's entity (its VehicleWheel's).")
			.Field("touching", &PhysicsVehicleWheelSummary::Touching, "Whether the wheel's cast found ground within its suspension.")
			.Field("point", &PhysicsVehicleWheelSummary::Point, "Where the wheel touches the ground, in world space and metres; zero in the air.")
			.Field("normal", &PhysicsVehicleWheelSummary::Normal, "The ground's normal at that point; zero in the air.")
			.Field("collider", &PhysicsVehicleWheelSummary::Collider,
				"The collider entity the wheel stands on, as {id, name, path}; null in the air, and when that collider or its body's owner is "
				"disabled or destroyed.")
			.Field("suspensionLength", &PhysicsVehicleWheelSummary::SuspensionLength,
				"The suspension's length in metres, from its attachment point to the wheel's centre (SuspensionMaxLength in the air).")
			.Field("suspensionForce", &PhysicsVehicleWheelSummary::SuspensionForce, "The force the suspension pushed the body with, in newtons.")
			.Field("rotation", &PhysicsVehicleWheelSummary::Rotation, "The wheel's spin about its axle in degrees, in [0, 360).")
			.Field("steerAngle", &PhysicsVehicleWheelSummary::SteerAngle, "The wheel's steer angle in degrees, positive to the right as Steering is.")
			.Field("angularVelocity", &PhysicsVehicleWheelSummary::AngularVelocity,
				"The wheel's spin speed about its axle in degrees per second, positive rolling forward.")
			.Field("longitudinalSlip", &PhysicsVehicleWheelSummary::LongitudinalSlip,
				"The longitudinal slip ratio: how far the tread's speed differs from the ground's, relative to it (0 rolling freely).")
			.Field("lateralSlip", &PhysicsVehicleWheelSummary::LateralSlip, "The lateral slip angle in degrees, in [0, 90].")
			.Field("surface", &PhysicsVehicleWheelSummary::Surface,
				"On a TerrainCollider whose layers name surfaces, the terrain layer of the cell the tyre touched, as VehicleWheel:GetContactSurface "
				"reads it: {layer (0-based), name (its Surface, empty when it names none)}; null in the air and elsewhere.");

		registry.Struct<PhysicsVehicleInfoResult>("PhysicsVehicleInfoResult", "The vehicle an entity of the play scene holds or is a wheel of, as the play session holds it.")
			.Field("entity", &PhysicsVehicleInfoResult::Entity, "The vehicle's entity (its WheeledVehicle's), whether the vehicle or one of its wheels was asked about.")
			.Field("body", &PhysicsVehicleInfoResult::Body,
				"The owner of the vehicle's body (its own entity) as {id, name, path}; null when its RigidBody makes no Dynamic body.")
			.Field("created", &PhysicsVehicleInfoResult::Created,
				"Whether the vehicle is in force; false for one refused (PHYSICS_VEHICLE_INVALID), disabled or not made yet, whose readings are 0.")
			.Field("speed", &PhysicsVehicleInfoResult::Speed,
				"The body's speed along its forward (local -Z) in metres per second after the last physics step, negative backward.")
			.Field("engineRpm", &PhysicsVehicleInfoResult::EngineRpm, "The engine's revolutions per minute after the last physics step.")
			.Field("gear", &PhysicsVehicleInfoResult::Gear, "The transmission's gear after the last physics step: positive forward, negative reverse, 0 neutral.")
			.Field("clutch", &PhysicsVehicleInfoResult::Clutch, "The clutch's friction after the last physics step, in [0, 1] (1 engaged).")
			.Field("shifting", &PhysicsVehicleInfoResult::Shifting, "Whether a gear change is in progress after the last physics step.")
			.Field("wheels", &PhysicsVehicleInfoResult::Wheels, "The vehicle's wheels in its wheel order (canonical order below the vehicle).")
			.Field("tick", &PhysicsVehicleInfoResult::Tick, "The play session's tick when the vehicle was read.");

		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I).
		registry.Struct<PhysicsRopeInfoParams>("PhysicsRopeInfoParams", "The params of physics.ropeInfo.")
			.Field("entity", &PhysicsRopeInfoParams::Entity, "An entity of the play scene holding a Rope: 16 hex digits, a unique id prefix or a path.");

		registry.Struct<PhysicsRopeEndSummary>("PhysicsRopeEndSummary", "One end of a rope after the last physics step.")
			.Field("position", &PhysicsRopeEndSummary::Position, "The end's world position, in metres.")
			.Field("velocity", &PhysicsRopeEndSummary::Velocity, "The end's velocity, in metres per second.")
			.Field("force", &PhysicsRopeEndSummary::Force,
				"The force the rope pulls the end's body with, in newtons (world space): the load's pull along the cable and the cable's own "
				"weight and drag.");

		registry.Struct<PhysicsRopeContactSummary>("PhysicsRopeContactSummary", "Where a rope's cable touched a collider or another rope in the last physics step.")
			.Field("point", &PhysicsRopeContactSummary::Point, "The contact's world point, in metres.")
			.Field("normal", &PhysicsRopeContactSummary::Normal, "The surface's normal, pointing toward the cable.")
			.Field("entity", &PhysicsRopeContactSummary::Entity,
				"The collider entity touched, or the other rope's entity, as {id, name, path}; null when it or its body's owner is disabled or "
				"destroyed.")
			.Field("distance", &PhysicsRopeContactSummary::Distance, "The distance along the cable from its start, in metres.")
			.Field("wrap", &PhysicsRopeContactSummary::Wrap, "Whether the taut cable wraps round it there, carrying its load along the wrapped path.");

		registry.Struct<PhysicsRopeInfoResult>("PhysicsRopeInfoResult", "The Rope of an entity of the play scene, as the play session holds it.")
			.Field("entity", &PhysicsRopeInfoResult::Entity, "The rope's entity.")
			.Field("body", &PhysicsRopeInfoResult::Body, "The owner of the start's body as {id, name, path}; null when the rope has no start.")
			.Field("connectedBody", &PhysicsRopeInfoResult::ConnectedBody,
				"The owner of the end's body as {id, name, path}; null for a world point, an end whose ConnectedBody is away, and none.")
			.Field("created", &PhysicsRopeInfoResult::Created, "Whether the rope is in force: false for a refused, disabled or not yet created rope.")
			.Field("broken", &PhysicsRopeInfoResult::Broken, "The Rope's Broken: it let go of its end above its BreakForce.")
			.Field("attached", &PhysicsRopeInfoResult::Attached, "Whether the end is held now; false while it hangs free.")
			.Field("length", &PhysicsRopeInfoResult::Length, "The Rope's Length, the unstretched length the winch sets, in metres.")
			.Field("pathLength", &PhysicsRopeInfoResult::PathLength,
				"The length of the path the load hangs on after the last physics step, in metres, along its wraps; the cable's for a free end.")
			.Field("tension", &PhysicsRopeInfoResult::Tension,
				"The tension at the start after the last physics step, in newtons (the load's pull and the cable's weight); 0 while slack or free.")
			.Field("winchSpeed", &PhysicsRopeInfoResult::WinchSpeed, "The winch's speed after the last physics step, in metres per second, positive paying out.")
			.Field("materialExcess", &PhysicsRopeInfoResult::MaterialExcess,
				"The load path's material less the cable's after the last physics step, in metres: the model's geometric error, which a "
				"wrap forming, sliding or going leaves (a few centimetres an event) and the rope returns while its cable moves along the "
				"span; it never passes 3 % of Length. 0 while the rope is not in force.")
			.Field("start", &PhysicsRopeInfoResult::Start, "The rope's start (on its body).")
			.Field("end", &PhysicsRopeInfoResult::End, "The rope's end (on ConnectedBody, at the world point, or free).")
			.Field("points", &PhysicsRopeInfoResult::Points, "The cable's points in world space, from the start to the end.")
			.Field("contacts", &PhysicsRopeInfoResult::Contacts, "Where the cable touched colliders and ropes, from its start.")
			.Field("wraps", &PhysicsRopeInfoResult::Wraps, "The wrap runs the rope's load path holds (edges, trunks and ropes it bends round).")
			.Field("sleeping", &PhysicsRopeInfoResult::Sleeping, "Whether the cable is asleep (still, not simulated until something wakes it).")
			.Field("tick", &PhysicsRopeInfoResult::Tick, "The play session's tick when the rope was read.");
	}

	void RegisterPhysicsMethods(MethodRegistry& methods)
	{
		Json example = Json::object();
		example["entity"] = "/Ball";
		methods.Add(
			{
				.Name = "physics.bodyInfo",
				.Description = "Reports the physics body of an entity of the play scene (the body it owns, or the compound its colliders belong "
							   "to): type, layer, colliders, pose, velocities, sleeping state, bounds and active contacts. Needs a play session.",
				.RequiredParams = { "entity" },
				.AvailableInRuntime = true,
				.AllowedInBatch = true,
				.Examples = { { .Description = "Check whether the ball rests on the ground.", .Params = example } },
			},
			&Automation::PhysicsBodyInfo);

		// M37 (Docs/Decisions/0054-m37-joints.md decision 10).
		Json jointExample = Json::object();
		jointExample["entity"] = "/TrapDoor";
		methods.Add(
			{
				.Name = "physics.jointInfo",
				.Description = "Reports the joint (any of the twelve joint components) of an entity of the play scene: the bodies it joins, "
							   "whether it is in force or broken, its type's reading (an angle, position, distance, twist and swing, translation "
							   "and rotation, path position, length or coupling error), its force and torque of the last physics step and its "
							   "motor. Needs a play session.",
				.RequiredParams = { "entity" },
				.AvailableInRuntime = true,
				.AllowedInBatch = true,
				.Examples = { { .Description = "Read how far the trap door has opened.", .Params = jointExample } },
			},
			&Automation::PhysicsJointInfo);

		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3).
		Json vehicleExample = Json::object();
		vehicleExample["entity"] = "/Buggy";
		methods.Add(
			{
				.Name = "physics.vehicleInfo",
				.Description = "Reports the vehicle (WheeledVehicle) an entity of the play scene holds or is a wheel of: its body, whether it is "
							   "in force, its speed, engine RPM, gear, clutch and shifting, and each wheel's contact (point, normal, collider), "
							   "suspension length and force, spin, steer and slip after the last physics step. Needs a play session.",
				.RequiredParams = { "entity" },
				.AvailableInRuntime = true,
				.AllowedInBatch = true,
				.Examples = { { .Description = "Check that the buggy's four wheels touch the ground.", .Params = vehicleExample } },
			},
			&Automation::PhysicsVehicleInfo);

		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I).
		Json ropeExample = Json::object();
		ropeExample["entity"] = "/Helicopter/Hoist";
		methods.Add(
			{
				.Name = "physics.ropeInfo",
				.Description = "Reports the rope (Rope) of an entity of the play scene: its bodies, whether it is in force, broken or attached, its "
							   "length, path length, tension and winch speed, each end's position, velocity and force, and its cable's points, "
							   "contacts and wraps after the last physics step. Needs a play session.",
				.RequiredParams = { "entity" },
				.AvailableInRuntime = true,
				.AllowedInBatch = true,
				.Examples = { { .Description = "Read the hoist cable's tension and length as the rescuer is lowered.", .Params = ropeExample } },
			},
			&Automation::PhysicsRopeInfo);
	}

}
