#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <cstdint>
#include <optional>
#include <string_view>

// The joint proxies' methods (M37, Docs/Decisions/0054-m37-joints.md decision 8; Architecture §11.5): HingeJoint:GetAngle,
// SliderJoint:GetPosition, DistanceJoint:GetDistance and each type's GetForce (and, but on DistanceJoint, GetTorque): reads of
// the play session's joint (PhysicsSystem::GetJointInfo) as the last physics step left it, and a teleport since, usable in
// every callback, the fixed step's included. Every field is read and written through the generic proxy; a write takes effect
// at the next physics pre-step (§9.2). M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3F): the eight new joints' 22 reads
// on the same pattern.

namespace Engine {

	namespace Utils {

		// Which reading a joint method returns.
		enum class JointReading : uint8_t
		{
			Angle,
			Position,
			Distance,
			Force,
			Torque,
			// M69:
			Twist,
			Swing,
			Translation,
			Rotation,
			PathPosition,
			PathLength,
			Length,
			Error
		};

		// The reading `Reading` of the receiver's joint in force: a joint component of `Type` of a live entity (a read of the
		// physics system's state, refused for an entity pending destruction as RigidBody's are). Errors: the receiver's;
		// "physics is unavailable" without the session's physics
		// (an edit evaluation); "entity has no joint in force" for a refused, broken, disabled or not yet created joint.
		template<PhysicsJointType Type, JointReading Reading>
		static int JointRead(ScriptCall& call)
		{
			const auto proxy = Lua::Check<ScriptProxyIdentity>(call, 1);
			IScriptHost& host = call.Engine->GetHost();
			if (const Status valid = ScriptProxy::ValidateComponent(host, proxy); !valid)
				Lua::RaiseError(call, valid.error());
			if (host.GetTypes().GetComponents()[proxy.ComponentTypeIndex]->GetName() != GetPhysicsJointComponentName(Type))
				Lua::RaiseError(call, "wrong component receiver");
			const PhysicsSystem* physics = host.GetPhysics();
			if (physics == nullptr)
				Lua::RaiseError(call, "physics is unavailable");
			const std::optional<PhysicsJointReport> report = physics->GetJointInfo(proxy.Entity.ID);
			if (!report.has_value() || !report->Created)
				Lua::RaiseError(call, "entity has no joint in force");
			switch (Reading)
			{
				case JointReading::Angle:    Lua::Push(call, report->Angle); break;
				case JointReading::Position: Lua::Push(call, report->Position); break;
				case JointReading::Distance: Lua::Push(call, report->Distance); break;
				case JointReading::Force:    Lua::Push(call, report->Force); break;
				case JointReading::Torque:   Lua::Push(call, report->Torque); break;
				case JointReading::Twist:    Lua::Push(call, report->Twist); break;
				case JointReading::Swing:
					Lua::Push(call, report->Swing.x);
					Lua::Push(call, report->Swing.y);
					return 2;
				case JointReading::Translation:  Lua::Push(call, report->Translation); break;
				case JointReading::Rotation:     Lua::Push(call, report->Rotation); break;
				case JointReading::PathPosition: Lua::Push(call, report->PathPosition); break;
				case JointReading::PathLength:   Lua::Push(call, report->PathLength); break;
				case JointReading::Length:       Lua::Push(call, report->Length); break;
				case JointReading::Error:        Lua::Push(call, report->Error); break;
			}
			return 1;
		}

	}

	namespace ScriptBindings {

		Status RegisterJoints(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			constexpr std::string_view ForceDescription =
				"The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it "
				"against BreakForce.";
			constexpr std::string_view TorqueDescription =
				"The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test "
				"measures it against BreakTorque.";
			api.Type("HingeJoint")
				.Method("GetAngle", Utils::JointRead<PhysicsJointType::Hinge, Utils::JointReading::Angle>, "(self: HingeJoint) -> number",
					"The hinge's angle in degrees from the pose it was made in, positive by the right-hand rule about Axis, after the last "
					"physics step.",
					read)
				.Method("GetForce", Utils::JointRead<PhysicsJointType::Hinge, Utils::JointReading::Force>, "(self: HingeJoint) -> number", ForceDescription, read)
				.Method("GetTorque", Utils::JointRead<PhysicsJointType::Hinge, Utils::JointReading::Torque>, "(self: HingeJoint) -> number", TorqueDescription,
					read);
			api.Type("SliderJoint")
				.Method("GetPosition", Utils::JointRead<PhysicsJointType::Slider, Utils::JointReading::Position>, "(self: SliderJoint) -> number",
					"The slider's position in metres along Axis from the pose it was made in, after the last physics step.", read)
				.Method("GetForce", Utils::JointRead<PhysicsJointType::Slider, Utils::JointReading::Force>, "(self: SliderJoint) -> number", ForceDescription,
					read)
				.Method("GetTorque", Utils::JointRead<PhysicsJointType::Slider, Utils::JointReading::Torque>, "(self: SliderJoint) -> number",
					TorqueDescription, read);
			api.Type("DistanceJoint")
				.Method("GetDistance", Utils::JointRead<PhysicsJointType::Distance, Utils::JointReading::Distance>, "(self: DistanceJoint) -> number",
					"The distance in metres between the joint's two anchors after the last physics step.", read)
				.Method("GetForce", Utils::JointRead<PhysicsJointType::Distance, Utils::JointReading::Force>, "(self: DistanceJoint) -> number",
					ForceDescription, read);
			api.Type("FixedJoint")
				.Method("GetForce", Utils::JointRead<PhysicsJointType::Fixed, Utils::JointReading::Force>, "(self: FixedJoint) -> number", ForceDescription, read)
				.Method("GetTorque", Utils::JointRead<PhysicsJointType::Fixed, Utils::JointReading::Torque>, "(self: FixedJoint) -> number", TorqueDescription,
					read);
			// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3F).
			using Utils::JointRead;
			using Utils::JointReading;
			api.Type("PointJoint")
				.Method("GetForce", JointRead<PhysicsJointType::Point, JointReading::Force>, "(self: PointJoint) -> number", ForceDescription, read);
			api.Type("SwingTwistJoint")
				.Method("GetTwistAngle", JointRead<PhysicsJointType::SwingTwist, JointReading::Twist>, "(self: SwingTwistJoint) -> number",
					"The joint's twist about its twist axis (the entity's X axis) in degrees from the pose it was made in, after the last physics step.",
					read)
				.Method("GetSwingAngles", JointRead<PhysicsJointType::SwingTwist, JointReading::Swing>, "(self: SwingTwistJoint) -> (number, number)",
					"The joint's swing in degrees from the pose it was made in, after the last physics step: about the entity's Y axis (limited by "
					"PlaneHalfConeAngle) and about its Z axis (limited by NormalHalfConeAngle).",
					read)
				.Method("GetForce", JointRead<PhysicsJointType::SwingTwist, JointReading::Force>, "(self: SwingTwistJoint) -> number", ForceDescription, read)
				.Method("GetTorque", JointRead<PhysicsJointType::SwingTwist, JointReading::Torque>, "(self: SwingTwistJoint) -> number", TorqueDescription,
					read);
			api.Type("ConeJoint")
				.Method("GetAngle", JointRead<PhysicsJointType::Cone, JointReading::Angle>, "(self: ConeJoint) -> number",
					"The angle in degrees between the joint's Axis and where the other body holds it, after the last physics step (at most "
					"HalfConeAngle, up to the solver's correction).",
					read)
				.Method("GetForce", JointRead<PhysicsJointType::Cone, JointReading::Force>, "(self: ConeJoint) -> number", ForceDescription, read)
				.Method("GetTorque", JointRead<PhysicsJointType::Cone, JointReading::Torque>, "(self: ConeJoint) -> number", TorqueDescription, read);
			api.Type("SixDofJoint")
				.Method("GetTranslation", JointRead<PhysicsJointType::SixDof, JointReading::Translation>, "(self: SixDofJoint) -> vector",
					"The joint's translation in metres along its X, Y and Z axes from the pose it was made in, after the last physics step.", read)
				.Method("GetRotation", JointRead<PhysicsJointType::SixDof, JointReading::Rotation>, "(self: SixDofJoint) -> vector",
					"The joint's rotation in degrees from the pose it was made in, after the last physics step: its twist about X and its swing "
					"about Y and Z.",
					read)
				.Method("GetForce", JointRead<PhysicsJointType::SixDof, JointReading::Force>, "(self: SixDofJoint) -> number", ForceDescription, read)
				.Method("GetTorque", JointRead<PhysicsJointType::SixDof, JointReading::Torque>, "(self: SixDofJoint) -> number", TorqueDescription, read);
			api.Type("PathJoint")
				.Method("GetPathPosition", JointRead<PhysicsJointType::Path, JointReading::PathPosition>, "(self: PathJoint) -> number",
					"Where the body rides, in metres along the path from its first point, after the last physics step.", read)
				.Method("GetPathLength", JointRead<PhysicsJointType::Path, JointReading::PathLength>, "(self: PathJoint) -> number",
					"The path's length in metres (a looping path's back to its first point).", read)
				.Method("GetForce", JointRead<PhysicsJointType::Path, JointReading::Force>, "(self: PathJoint) -> number", ForceDescription, read)
				.Method("GetTorque", JointRead<PhysicsJointType::Path, JointReading::Torque>, "(self: PathJoint) -> number",
					"The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test "
					"measures it against BreakTorque. It leaves out the turning the path does at each position step, so a body a ToPath track "
					"turns at a steady rate reads near 0.",
					read);
			api.Type("PulleyJoint")
				.Method("GetLength", JointRead<PhysicsJointType::Pulley, JointReading::Length>, "(self: PulleyJoint) -> number",
					"The rope's length in metres after the last physics step: the connected side's segment plus Ratio times this body's.", read)
				.Method("GetForce", JointRead<PhysicsJointType::Pulley, JointReading::Force>, "(self: PulleyJoint) -> number", ForceDescription, read);
			api.Type("GearJoint")
				.Method("GetError", JointRead<PhysicsJointType::Gear, JointReading::Error>, "(self: GearJoint) -> number",
					"How far the gears are out of mesh after the last physics step, in degrees of Hinge's turn: its turn from where they meshed "
					"less Ratio times ConnectedHinge's (0 in mesh; the solver keeps it near 0).",
					read)
				.Method("GetTorque", JointRead<PhysicsJointType::Gear, JointReading::Torque>, "(self: GearJoint) -> number",
					"The torque the coupling applied to Hinge's gear over the last collision step of the last physics step, in newton metres, as "
					"the break test measures it against BreakTorque.",
					read);
			api.Type("RackAndPinionJoint")
				.Method("GetError", JointRead<PhysicsJointType::RackAndPinion, JointReading::Error>, "(self: RackAndPinionJoint) -> number",
					"How far the rack is out of mesh after the last physics step, in metres: the pinion's turns times MetresPerTurn less the rack's "
					"travel, from where they meshed (0 in mesh).",
					read)
				.Method("GetForce", JointRead<PhysicsJointType::RackAndPinion, JointReading::Force>, "(self: RackAndPinionJoint) -> number",
					"The force the coupling applied along the rack over the last collision step of the last physics step, in newtons, as the "
					"break test measures it against BreakForce.",
					read);
			return {};
		}

	}

}
