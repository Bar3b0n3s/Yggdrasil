#include "EnginePCH.h"
#include "Engine/Scene/PhysicsJoints.h"

#include "Engine/Core/Assert.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DisabledTag.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PointJointComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/RigidBody2DComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <string>
#include <tuple>
#include <utility>

namespace Engine {

	namespace {

		// The body plans of a composition by owner, for the joints' lookups (output order comes from the canonical walk).
		struct BodyIndex
		{
			std::map<UUID, const PhysicsBodyPlan*> RigidBodies;
			std::map<UUID, const PhysicsBodyPlan*> StaticOwners;
			// The implicit static body each solid collider entity belongs to (its own, or the one an ancestor gathers it into).
			std::map<UUID, const PhysicsBodyPlan*> StaticColliders;
		};

		// Where one end of a joint resolved to.
		struct ResolvedEnd
		{
			UUID Owner{};
			PhysicsBodyOrigin Origin = PhysicsBodyOrigin::RigidBody;
			// The reason it resolved to no body (a PHYSICS_JOINT_INVALID subject) and the message's middle part; empty when it
			// resolved, or when it cannot be made without a diagnostic of its own (Silent).
			std::string Subject{};
			std::string Reason{};
			bool Silent = false;

			[[nodiscard]] bool IsResolved() const { return Subject.empty() && !Silent; }
		};

	}

	namespace Utils {

		// The smallest axis length a joint accepts (below it the axis has no direction).
		constexpr float MinJointAxisLength = 1.0e-6f;

		// "'Name' (<uuid>)", how diagnostics name an entity (as the body composition's).
		static std::string DescribeJointEntity(ConstEntity entity)
		{
			return std::format("'{}' ({})", entity.GetName(), entity.GetUUID());
		}

		// Whether neither `entity` nor an ancestor holds DisabledTag (the body composition's rule).
		static bool IsEffectivelyEnabled(ConstEntity entity)
		{
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (current.HasComponent<DisabledTag>())
					return false;
			}
			return true;
		}

		static BodyIndex IndexBodies(const PhysicsComposition& bodies)
		{
			BodyIndex index;
			for (const PhysicsBodyPlan& plan : bodies.Bodies)
			{
				if (plan.Origin == PhysicsBodyOrigin::RigidBody)
				{
					index.RigidBodies.emplace(plan.Owner, &plan);
				}
				else if (plan.Origin == PhysicsBodyOrigin::ImplicitStatic)
				{
					index.StaticOwners.emplace(plan.Owner, &plan);
					for (const PhysicsColliderPlan& collider : plan.Colliders)
						index.StaticColliders.emplace(collider.Entity, &plan);
				}
			}
			return index;
		}

		// The end at `entity`: the RigidBody at or above it with no CharacterController or RigidBody2D on the way, else (when
		// `allowStatic`, for ConnectedBody) the implicit static body its own colliders belong to. `role` names the end in the
		// messages.
		static ResolvedEnd ResolveEnd(ConstEntity entity, const BodyIndex& index, bool allowStatic, std::string_view role)
		{
			ResolvedEnd end;
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (current.HasComponent<RigidBodyComponent>())
				{
					const auto plan = index.RigidBodies.find(current.GetUUID());
					if (plan == index.RigidBodies.end() || !plan->second->IsCreatable)
					{
						// A RigidBody without colliders is listed but makes no body, without a diagnostic of its own; one a body
						// diagnostic refused (it has colliders) has its diagnostic already.
						if (plan != index.RigidBodies.end() && plan->second->Colliders.empty())
						{
							end.Subject = role == "joint" ? "body" : "connected";
							end.Reason = std::format("the RigidBody of {} makes no body: it has no solid collider", DescribeJointEntity(current));
						}
						else
						{
							end.Silent = true;
						}
						return end;
					}
					end.Owner = current.GetUUID();
					end.Origin = PhysicsBodyOrigin::RigidBody;
					return end;
				}
				if (current.HasComponent<CharacterControllerComponent>())
				{
					end.Subject = "character";
					end.Reason = std::format("its {} end {} is under the CharacterController of {}, and a character is no body", role,
						DescribeJointEntity(entity), DescribeJointEntity(current));
					return end;
				}
				if (current.HasComponent<RigidBody2DComponent>())
				{
					end.Subject = "2d";
					end.Reason = std::format("its {} end {} is under the RigidBody2D of {}, which belongs to the 2D world", role, DescribeJointEntity(entity),
						DescribeJointEntity(current));
					return end;
				}
			}
			if (allowStatic)
			{
				const UUID id = entity.GetUUID();
				const PhysicsBodyPlan* plan = nullptr;
				if (const auto owned = index.StaticOwners.find(id); owned != index.StaticOwners.end())
					plan = owned->second;
				else if (const auto gathered = index.StaticColliders.find(id); gathered != index.StaticColliders.end())
					plan = gathered->second;
				if (plan != nullptr)
				{
					if (!plan->IsCreatable)
					{
						end.Silent = true;
						return end;
					}
					end.Owner = plan->Owner;
					end.Origin = PhysicsBodyOrigin::ImplicitStatic;
					return end;
				}
				end.Subject = "connected";
				end.Reason = std::format("its ConnectedBody {} has no RigidBody at or above it and no solid collider of its own, so it is no body",
					DescribeJointEntity(entity));
				return end;
			}
			end.Subject = "body";
			end.Reason = std::format("{} has no RigidBody at or above it, so the joint has no body", DescribeJointEntity(entity));
			return end;
		}

		static PhysicsDiagnostic MakeJointDiagnostic(ConstEntity entity, PhysicsJointType type, std::string_view field, std::string_view subject,
			std::string_view reason, std::string hint)
		{
			PhysicsDiagnostic diagnostic;
			diagnostic.Code = std::string(PhysicsJointInvalidCode);
			diagnostic.Severity = DiagnosticSeverity::Error;
			diagnostic.Entity = entity.GetUUID();
			diagnostic.Component = std::string(GetPhysicsJointComponentName(type));
			diagnostic.Field = std::string(field);
			diagnostic.Subject = std::string(subject);
			diagnostic.Message = std::format("the {} of {} cannot be made: {}; the joint is not created", GetPhysicsJointComponentName(type), DescribeJointEntity(entity),
				reason);
			diagnostic.Hint = std::move(hint);
			return diagnostic;
		}

		// The world axis least aligned with `axis` (a unit vector), crossed with it and normalized: a unit vector perpendicular
		// to it, by cross products only.
		static glm::vec3 MakePerpendicular(const glm::vec3& axis)
		{
			const glm::vec3 magnitude = glm::abs(axis);
			glm::vec3 other(0.0f, 0.0f, 1.0f);
			if (magnitude.x <= magnitude.y && magnitude.x <= magnitude.z)
				other = glm::vec3(1.0f, 0.0f, 0.0f);
			else if (magnitude.y <= magnitude.z)
				other = glm::vec3(0.0f, 1.0f, 0.0f);
			return glm::normalize(glm::cross(axis, other));
		}

		static bool IsFiniteVector(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// `axis` normalized and `normal` made perpendicular to it and normalized (Gram-Schmidt), falling back to a constructed
		// perpendicular when `normal` is (nearly) parallel to it.
		static std::pair<glm::vec3, glm::vec3> Orthonormalize(const glm::vec3& axis, const glm::vec3& normal)
		{
			const glm::vec3 unitAxis = glm::normalize(axis);
			const glm::vec3 projected = normal - unitAxis * glm::dot(unitAxis, normal);
			const float length = glm::length(projected);
			if (!(length > 1.0e-4f))
				return { unitAxis, MakePerpendicular(unitAxis) };
			return { unitAxis, projected / length };
		}

		// M69: the types whose frame is a point alone.
		[[nodiscard]] static bool IsPointFrameJoint(PhysicsJointType type)
		{
			return type == PhysicsJointType::Distance || type == PhysicsJointType::Point || type == PhysicsJointType::Path || type == PhysicsJointType::Pulley;
		}

		// M69: the first of a six-DOF joint's Limited axes whose lower limit is above its upper one, by its field name; empty for
		// none.
		[[nodiscard]] static std::string_view FindCrossedSixDofAxis(const PhysicsJointSixDofSettings& settings)
		{
			constexpr std::array<std::string_view, 6> Names = { "TranslationX", "TranslationY", "TranslationZ", "RotationX", "RotationY", "RotationZ" };
			for (size_t index = 0; index < settings.Axes.size(); ++index)
			{
				const PhysicsJointSixDofAxis& axis = settings.Axes[index];
				if (axis.Mode == PhysicsJointAxisMode::Limited && axis.Lower > axis.Upper)
					return Names[index];
			}
			return {};
		}

		// M69: the shared fields every joint component has: CollideConnected, Broken and the solver steps.
		template<typename Component>
		static void ReadCommonJointFields(const Component& component, PhysicsJointFields& fields)
		{
			fields.Settings.CollideConnected = component.CollideConnected;
			fields.Broken = component.Broken;
			fields.Settings.VelocitySteps = component.VelocitySteps;
			fields.Settings.PositionSteps = component.PositionSteps;
			if constexpr (requires { component.BreakForce; })
				fields.BreakForce = component.BreakForce;
			if constexpr (requires { component.BreakTorque; })
				fields.BreakTorque = component.BreakTorque;
		}

		template<typename Enum>
		[[nodiscard]] static PhysicsJointMotor ToPhysicsMotor(Enum motor)
		{
			return static_cast<PhysicsJointMotor>(std::to_underlying(motor));
		}

		[[nodiscard]] static PhysicsJointMotorDirection ToPhysicsDirection(JointMotorDirection direction)
		{
			return static_cast<PhysicsJointMotorDirection>(std::to_underlying(direction));
		}

		[[nodiscard]] static PhysicsJointSixDofAxis ReadTranslationAxis(const SixDofTranslationAxis& axis)
		{
			return PhysicsJointSixDofAxis{ .Mode = static_cast<PhysicsJointAxisMode>(std::to_underlying(axis.Mode)),
				.Lower = axis.LowerLimit,
				.Upper = axis.UpperLimit,
				.LimitFrequency = axis.LimitFrequency,
				.LimitDamping = axis.LimitDamping,
				.MaxFriction = axis.MaxFriction,
				.Motor = ToPhysicsMotor(axis.Motor),
				.MotorDirection = ToPhysicsDirection(axis.MotorDirection),
				.MotorTargetVelocity = axis.MotorTargetVelocity,
				.MotorTargetPosition = axis.MotorTargetPosition };
		}

		[[nodiscard]] static PhysicsJointSixDofAxis ReadRotationAxis(const SixDofRotationAxis& axis)
		{
			return PhysicsJointSixDofAxis{ .Mode = static_cast<PhysicsJointAxisMode>(std::to_underlying(axis.Mode)),
				.Lower = axis.LowerAngle * JointDegreesToRadians,
				.Upper = axis.UpperAngle * JointDegreesToRadians,
				.MaxFriction = axis.MaxFriction,
				.Motor = ToPhysicsMotor(axis.Motor),
				.MotorDirection = ToPhysicsDirection(axis.MotorDirection),
				.MotorTargetVelocity = axis.MotorTargetVelocity * JointDegreesToRadians,
				.MotorTargetPosition = axis.MotorTargetAngle * JointDegreesToRadians };
		}

	}

	PhysicsJointComposition ComposePhysicsJoints(const Scene& scene, const PhysicsComposition& bodies)
	{
		PhysicsJointComposition composition;
		const BodyIndex index = Utils::IndexBodies(bodies);
		// M69: each plain joint's place in the list, and the couplings' places, resolved after the loop.
		std::map<UUID, size_t> plainPlans;
		std::vector<size_t> couplings;
		for (const UUID id : scene.GetCanonicalOrder())
		{
			const ConstEntity entity = scene.FindEntityByID(id);
			const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(entity);
			if (!fields.has_value() || !Utils::IsEffectivelyEnabled(entity))
				continue;

			PhysicsJointPlan plan;
			plan.Entity = id;
			plan.Type = fields->Type;
			// M69: a coupling is resolved once every plain joint has its plan.
			if (IsPhysicsJointCoupling(fields->Type))
			{
				plan.Coupled = fields->Coupled;
				couplings.push_back(composition.Joints.size());
				composition.Joints.push_back(plan);
				continue;
			}
			const auto refuse = [&composition, &plan, entity](std::string_view field, std::string_view subject, std::string_view reason, std::string hint)
			{
				composition.Diagnostics.push_back(Utils::MakeJointDiagnostic(entity, plan.Type, field, subject, reason, std::move(hint)));
				plan.IsCreatable = false;
			};
			plainPlans.emplace(id, composition.Joints.size());

			const ResolvedEnd body = Utils::ResolveEnd(entity, index, false, "joint");
			if (!body.IsResolved())
			{
				if (!body.Silent)
				{
					refuse("", body.Subject, body.Reason,
						"put the joint on the entity of a RigidBody with a collider, or on a child of it, outside any CharacterController or "
						"RigidBody2D");
				}
				plan.IsCreatable = false;
				composition.Joints.push_back(plan);
				continue;
			}
			plan.Body = body.Owner;

			if (fields->ConnectedBody.IsValid())
			{
				const ConstEntity connected = scene.FindEntityByID(fields->ConnectedBody);
				if (!connected.IsValid())
				{
					refuse("ConnectedBody", "connected", std::format("its ConnectedBody {} names no entity of the scene", fields->ConnectedBody),
						"set ConnectedBody to an entity of the scene, or null to join the body to the world");
					composition.Joints.push_back(plan);
					continue;
				}
				if (!Utils::IsEffectivelyEnabled(connected))
				{
					// It joins when its connected entity is enabled again, as a body comes back with its entity.
					plan.IsCreatable = false;
					composition.Joints.push_back(plan);
					continue;
				}
				const ResolvedEnd other = Utils::ResolveEnd(connected, index, true, "connected");
				if (!other.IsResolved())
				{
					if (!other.Silent)
					{
						refuse("ConnectedBody", other.Subject, other.Reason,
							"name an entity with a RigidBody at or above it, or one whose solid colliders form a static body, or null for the world");
					}
					plan.IsCreatable = false;
					composition.Joints.push_back(plan);
					continue;
				}
				plan.Connected = other.Owner;
				plan.ConnectedOrigin = other.Origin;
				if (plan.Connected == plan.Body && plan.ConnectedOrigin == PhysicsBodyOrigin::RigidBody)
				{
					refuse("ConnectedBody", "same", std::format("both of its ends are the body of {}", Utils::DescribeJointEntity(scene.FindEntityByID(plan.Body))),
						"name an entity of another body in ConnectedBody, or null for the world");
					composition.Joints.push_back(plan);
					continue;
				}
			}

			const bool limited = fields->Type == PhysicsJointType::Hinge || fields->Type == PhysicsJointType::Slider;
			const bool hasAxis = limited || fields->Type == PhysicsJointType::Cone;
			const std::string_view crossedAxis = fields->Type == PhysicsJointType::SixDof ? Utils::FindCrossedSixDofAxis(fields->Settings.SixDof) : std::string_view();
			const PhysicsJointPulleySettings& pulley = fields->Settings.Pulley;
			Status path{};
			if (fields->Type == PhysicsJointType::Path)
				path = ValidatePhysicsJointPath(PhysicsJointPath{ .Points = fields->PathPoints, .Looping = fields->Looping });
			if (hasAxis && !(glm::length(fields->Axis) >= Utils::MinJointAxisLength))
			{
				refuse("Axis", "axis", "its Axis is zero, so it has no direction", "give Axis a direction, (1, 0, 0) for the entity's X axis");
			}
			else if (limited && fields->Settings.UseLimits && fields->Settings.LowerLimit == fields->Settings.UpperLimit && !(fields->Settings.LimitFrequency > 0.0f))
			{
				// M69: equal limits are valid while a LimitFrequency springs them (a spring holding a pose).
				const bool hinge = fields->Type == PhysicsJointType::Hinge;
				refuse(hinge ? "UpperAngle" : "UpperLimit", "limits", "its limits are equal without a LimitFrequency, so it cannot move",
					"use a FixedJoint for a joint that does not move, give the limits a LimitFrequency to hold the pose like a spring, or separate the "
					"limits");
			}
			else if (!crossedAxis.empty())
			{
				refuse(crossedAxis, "limits", std::format("its {} is Limited with its lower limit above its upper one", crossedAxis),
					"set the axis's lower limit at or below its upper one");
			}
			else if (fields->Type == PhysicsJointType::Distance && fields->Settings.LowerLimit > fields->Settings.UpperLimit)
			{
				refuse("MinDistance", "distance",
					std::format("its MinDistance {} is above its MaxDistance {}", fields->Settings.LowerLimit, fields->Settings.UpperLimit),
					"set MinDistance at or below MaxDistance");
			}
			else if (fields->Type == PhysicsJointType::SwingTwist && fields->Settings.SwingTwist.TwistMinAngle > fields->Settings.SwingTwist.TwistMaxAngle)
			{
				refuse("TwistMinAngle", "twist",
					std::format("its TwistMinAngle {} is above its TwistMaxAngle {} degrees", fields->Settings.SwingTwist.TwistMinAngle * JointRadiansToDegrees,
						fields->Settings.SwingTwist.TwistMaxAngle * JointRadiansToDegrees),
					"set TwistMinAngle at or below TwistMaxAngle");
			}
			else if (!path)
			{
				refuse("Points", "path", std::format("its path cannot be followed: {}", path.error().GetMessageText()),
					"give the path at least 2 points at least 1 mm apart (and a looping path's ends), each with a nonzero tangent and a normal across it");
			}
			else if (fields->Type == PhysicsJointType::Pulley && pulley.MaxLength < 0.0f && pulley.MaxLength != -1.0f)
			{
				refuse("MaxLength", "pulley", std::format("its MaxLength {} is neither -1 nor at least 0", pulley.MaxLength),
					"set MaxLength to -1 for the length when the joint is first made, or to a length of at least 0");
			}
			else if (fields->Type == PhysicsJointType::Pulley && pulley.MaxLength != -1.0f && pulley.MinLength > pulley.MaxLength)
			{
				refuse("MinLength", "pulley", std::format("its MinLength {} is above its MaxLength {}", pulley.MinLength, pulley.MaxLength),
					"set MinLength at or below MaxLength, or MaxLength to -1 for the length when the joint is first made");
			}
			composition.Joints.push_back(plan);
		}

		// M69: the couplings, over the plain joints' plans.
		for (const size_t place : couplings)
		{
			PhysicsJointPlan& plan = composition.Joints[place];
			const ConstEntity entity = scene.FindEntityByID(plan.Entity);
			const bool gear = plan.Type == PhysicsJointType::Gear;
			const std::string_view secondField = gear ? "ConnectedHinge" : "Slider";
			const auto refuse = [&composition, &plan, entity](std::string_view field, std::string_view subject, std::string_view reason, std::string hint)
			{
				composition.Diagnostics.push_back(Utils::MakeJointDiagnostic(entity, plan.Type, field, subject, reason, std::move(hint)));
				plan.IsCreatable = false;
			};
			const auto namedType = [&scene](UUID named)
			{
				const ConstEntity holder = named.IsValid() ? scene.FindEntityByID(named) : ConstEntity();
				const std::optional<PhysicsJointFields> joint = holder.IsValid() ? ReadPhysicsJoint(holder) : std::nullopt;
				return joint.has_value() ? std::optional<PhysicsJointType>(joint->Type) : std::nullopt;
			};
			const std::optional<PhysicsJointType> first = namedType(plan.Coupled[0]);
			const std::optional<PhysicsJointType> second = namedType(plan.Coupled[1]);
			if (first != PhysicsJointType::Hinge)
			{
				refuse("Hinge", "hinge", std::format("its Hinge {} names no entity holding a HingeJoint", plan.Coupled[0]),
					"name the entity of a HingeJoint in Hinge");
				continue;
			}
			if (gear && second != PhysicsJointType::Hinge)
			{
				refuse("ConnectedHinge", "hinge", std::format("its ConnectedHinge {} names no entity holding a HingeJoint", plan.Coupled[1]),
					"name the entity of the other gear's HingeJoint in ConnectedHinge");
				continue;
			}
			if (!gear && second != PhysicsJointType::Slider)
			{
				refuse("Slider", "slider", std::format("its Slider {} names no entity holding a SliderJoint", plan.Coupled[1]),
					"name the entity of the rack's SliderJoint in Slider");
				continue;
			}
			if (plan.Coupled[0] == plan.Coupled[1])
			{
				refuse(secondField, "coupled", "both of its names are one joint", "name two joints, each on its own body");
				continue;
			}
			// A named joint without a plan (its entity disabled) or not creatable leaves the coupling not creatable, silently.
			const auto firstPlan = plainPlans.find(plan.Coupled[0]);
			const auto secondPlan = plainPlans.find(plan.Coupled[1]);
			if (firstPlan == plainPlans.end() || secondPlan == plainPlans.end() || !composition.Joints[firstPlan->second].IsCreatable
				|| !composition.Joints[secondPlan->second].IsCreatable)
			{
				plan.IsCreatable = false;
				continue;
			}
			if (composition.Joints[firstPlan->second].Body == composition.Joints[secondPlan->second].Body)
			{
				refuse(secondField, "coupled", std::format("its two joints are on one body, {}", Utils::DescribeJointEntity(scene.FindEntityByID(composition.Joints[firstPlan->second].Body))),
					"couple two joints whose bodies differ");
			}
		}

		std::sort(composition.Diagnostics.begin(), composition.Diagnostics.end(), [](const PhysicsDiagnostic& a, const PhysicsDiagnostic& b)
		{
			return std::tie(a.Entity, a.Code, a.Subject) < std::tie(b.Entity, b.Code, b.Subject);
		});
		return composition;
	}

	std::string_view GetPhysicsJointComponentName(PhysicsJointType type)
	{
		switch (type)
		{
			case PhysicsJointType::Hinge:    return "HingeJoint";
			case PhysicsJointType::Slider:   return "SliderJoint";
			case PhysicsJointType::Distance: return "DistanceJoint";
			case PhysicsJointType::Fixed:    return "FixedJoint";
			// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3A).
			case PhysicsJointType::Point:         return "PointJoint";
			case PhysicsJointType::SwingTwist:    return "SwingTwistJoint";
			case PhysicsJointType::Cone:          return "ConeJoint";
			case PhysicsJointType::SixDof:        return "SixDofJoint";
			case PhysicsJointType::Path:          return "PathJoint";
			case PhysicsJointType::Pulley:        return "PulleyJoint";
			case PhysicsJointType::Gear:          return "GearJoint";
			case PhysicsJointType::RackAndPinion: return "RackAndPinionJoint";
		}
		return "";
	}

	bool IsPhysicsJointCoupling(PhysicsJointType type)
	{
		return type == PhysicsJointType::Gear || type == PhysicsJointType::RackAndPinion;
	}

	std::optional<PhysicsJointFields> ReadPhysicsJoint(ConstEntity entity)
	{
		// A runtime entity marked for destruction is still read (until the flush that destroys it).
		if (!entity.IsReadable())
			return std::nullopt;
		PhysicsJointFields fields;
		if (const HingeJointComponent* hinge = entity.TryGetComponent<HingeJointComponent>())
		{
			fields.Type = PhysicsJointType::Hinge;
			fields.ConnectedBody = hinge->ConnectedBody;
			fields.Anchor = hinge->Anchor;
			fields.Axis = hinge->Axis;
			fields.Settings.UseLimits = hinge->UseLimits;
			fields.Settings.LowerLimit = hinge->LowerAngle * JointDegreesToRadians;
			fields.Settings.UpperLimit = hinge->UpperAngle * JointDegreesToRadians;
			fields.Settings.MaxFriction = hinge->MaxFrictionTorque;
			fields.Settings.Motor = static_cast<PhysicsJointMotor>(std::to_underlying(hinge->Motor));
			fields.Settings.MotorTargetVelocity = hinge->MotorTargetVelocity * JointDegreesToRadians;
			fields.Settings.MotorTargetPosition = hinge->MotorTargetAngle * JointDegreesToRadians;
			fields.Settings.MotorMaxForce = hinge->MotorMaxTorque;
			fields.Settings.MotorFrequency = hinge->MotorFrequency;
			fields.Settings.MotorDamping = hinge->MotorDamping;
			fields.Settings.LimitFrequency = hinge->LimitFrequency;
			fields.Settings.LimitDamping = hinge->LimitDamping;
			fields.Settings.MotorDirection = Utils::ToPhysicsDirection(hinge->MotorDirection);
			Utils::ReadCommonJointFields(*hinge, fields);
			return fields;
		}
		if (const SliderJointComponent* slider = entity.TryGetComponent<SliderJointComponent>())
		{
			fields.Type = PhysicsJointType::Slider;
			fields.ConnectedBody = slider->ConnectedBody;
			fields.Anchor = slider->Anchor;
			fields.Axis = slider->Axis;
			fields.Settings.UseLimits = slider->UseLimits;
			fields.Settings.LowerLimit = slider->LowerLimit;
			fields.Settings.UpperLimit = slider->UpperLimit;
			fields.Settings.MaxFriction = slider->MaxFrictionForce;
			fields.Settings.Motor = static_cast<PhysicsJointMotor>(std::to_underlying(slider->Motor));
			fields.Settings.MotorTargetVelocity = slider->MotorTargetVelocity;
			fields.Settings.MotorTargetPosition = slider->MotorTargetPosition;
			fields.Settings.MotorMaxForce = slider->MotorMaxForce;
			fields.Settings.MotorFrequency = slider->MotorFrequency;
			fields.Settings.MotorDamping = slider->MotorDamping;
			fields.Settings.LimitFrequency = slider->LimitFrequency;
			fields.Settings.LimitDamping = slider->LimitDamping;
			fields.Settings.MotorDirection = Utils::ToPhysicsDirection(slider->MotorDirection);
			Utils::ReadCommonJointFields(*slider, fields);
			return fields;
		}
		if (const DistanceJointComponent* distance = entity.TryGetComponent<DistanceJointComponent>())
		{
			fields.Type = PhysicsJointType::Distance;
			fields.ConnectedBody = distance->ConnectedBody;
			fields.Anchor = distance->Anchor;
			fields.ConnectedAnchor = distance->ConnectedAnchor;
			fields.Settings.LowerLimit = distance->MinDistance;
			fields.Settings.UpperLimit = distance->MaxDistance;
			fields.Settings.LimitFrequency = distance->Frequency;
			fields.Settings.LimitDamping = distance->Damping;
			Utils::ReadCommonJointFields(*distance, fields);
			return fields;
		}
		if (const FixedJointComponent* fixed = entity.TryGetComponent<FixedJointComponent>())
		{
			fields.Type = PhysicsJointType::Fixed;
			fields.ConnectedBody = fixed->ConnectedBody;
			fields.Anchor = fixed->Anchor;
			Utils::ReadCommonJointFields(*fixed, fields);
			return fields;
		}
		// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3A).
		if (const PointJointComponent* point = entity.TryGetComponent<PointJointComponent>())
		{
			fields.Type = PhysicsJointType::Point;
			fields.ConnectedBody = point->ConnectedBody;
			fields.Anchor = point->Anchor;
			Utils::ReadCommonJointFields(*point, fields);
			return fields;
		}
		if (const SwingTwistJointComponent* swingTwist = entity.TryGetComponent<SwingTwistJointComponent>())
		{
			fields.Type = PhysicsJointType::SwingTwist;
			fields.ConnectedBody = swingTwist->ConnectedBody;
			fields.Anchor = swingTwist->Anchor;
			fields.Settings.SwingTwist = PhysicsJointSwingTwistSettings{ .SwingType = static_cast<PhysicsJointSwingType>(std::to_underlying(swingTwist->SwingType)),
				.NormalHalfConeAngle = swingTwist->NormalHalfConeAngle * JointDegreesToRadians,
				.PlaneHalfConeAngle = swingTwist->PlaneHalfConeAngle * JointDegreesToRadians,
				.TwistMinAngle = swingTwist->TwistMinAngle * JointDegreesToRadians,
				.TwistMaxAngle = swingTwist->TwistMaxAngle * JointDegreesToRadians,
				.SwingMotor = Utils::ToPhysicsMotor(swingTwist->SwingMotor),
				.TwistMotor = Utils::ToPhysicsMotor(swingTwist->TwistMotor),
				.MotorTargetRotation = swingTwist->MotorTargetRotation,
				.MotorTargetAngularVelocity = swingTwist->MotorTargetAngularVelocity * JointDegreesToRadians };
			fields.Settings.MaxFriction = swingTwist->MaxFrictionTorque;
			fields.Settings.MotorMaxForce = swingTwist->MotorMaxTorque;
			fields.Settings.MotorFrequency = swingTwist->MotorFrequency;
			fields.Settings.MotorDamping = swingTwist->MotorDamping;
			Utils::ReadCommonJointFields(*swingTwist, fields);
			return fields;
		}
		if (const ConeJointComponent* cone = entity.TryGetComponent<ConeJointComponent>())
		{
			fields.Type = PhysicsJointType::Cone;
			fields.ConnectedBody = cone->ConnectedBody;
			fields.Anchor = cone->Anchor;
			fields.Axis = cone->Axis;
			fields.Settings.Cone.HalfConeAngle = cone->HalfConeAngle * JointDegreesToRadians;
			Utils::ReadCommonJointFields(*cone, fields);
			return fields;
		}
		if (const SixDofJointComponent* sixDof = entity.TryGetComponent<SixDofJointComponent>())
		{
			fields.Type = PhysicsJointType::SixDof;
			fields.ConnectedBody = sixDof->ConnectedBody;
			fields.Anchor = sixDof->Anchor;
			PhysicsJointSixDofSettings& own = fields.Settings.SixDof;
			own.SwingType = static_cast<PhysicsJointSwingType>(std::to_underlying(sixDof->SwingType));
			own.Axes = { Utils::ReadTranslationAxis(sixDof->TranslationX), Utils::ReadTranslationAxis(sixDof->TranslationY), Utils::ReadTranslationAxis(sixDof->TranslationZ),
				Utils::ReadRotationAxis(sixDof->RotationX), Utils::ReadRotationAxis(sixDof->RotationY), Utils::ReadRotationAxis(sixDof->RotationZ) };
			own.MotorMaxTorque = sixDof->MotorMaxTorque;
			fields.Settings.MotorMaxForce = sixDof->MotorMaxForce;
			fields.Settings.MotorFrequency = sixDof->MotorFrequency;
			fields.Settings.MotorDamping = sixDof->MotorDamping;
			Utils::ReadCommonJointFields(*sixDof, fields);
			return fields;
		}
		if (const PathJointComponent* path = entity.TryGetComponent<PathJointComponent>())
		{
			fields.Type = PhysicsJointType::Path;
			fields.ConnectedBody = path->ConnectedBody;
			fields.Anchor = path->Anchor;
			fields.PathPoints.reserve(path->Points.size());
			for (const PathJointPoint& point : path->Points)
				fields.PathPoints.push_back(PhysicsJointPathPoint{ .Position = point.Position, .Tangent = point.Tangent, .Normal = point.Normal });
			fields.Looping = path->Looping;
			fields.Settings.Path.Rotation = static_cast<PhysicsJointPathRotation>(std::to_underlying(path->Rotation));
			fields.Settings.MaxFriction = path->MaxFrictionForce;
			fields.Settings.Motor = Utils::ToPhysicsMotor(path->Motor);
			fields.Settings.MotorDirection = Utils::ToPhysicsDirection(path->MotorDirection);
			fields.Settings.MotorTargetVelocity = path->MotorTargetVelocity;
			fields.Settings.MotorTargetPosition = path->MotorTargetPosition;
			fields.Settings.MotorMaxForce = path->MotorMaxForce;
			fields.Settings.MotorFrequency = path->MotorFrequency;
			fields.Settings.MotorDamping = path->MotorDamping;
			Utils::ReadCommonJointFields(*path, fields);
			return fields;
		}
		if (const PulleyJointComponent* pulley = entity.TryGetComponent<PulleyJointComponent>())
		{
			fields.Type = PhysicsJointType::Pulley;
			fields.ConnectedBody = pulley->ConnectedBody;
			fields.Anchor = pulley->Anchor;
			fields.ConnectedAnchor = pulley->ConnectedAnchor;
			fields.FixedPoint = pulley->FixedPoint;
			fields.ConnectedFixedPoint = pulley->ConnectedFixedPoint;
			fields.Settings.Pulley = PhysicsJointPulleySettings{ .Ratio = pulley->Ratio, .MinLength = pulley->MinLength, .MaxLength = pulley->MaxLength };
			Utils::ReadCommonJointFields(*pulley, fields);
			return fields;
		}
		if (const GearJointComponent* gear = entity.TryGetComponent<GearJointComponent>())
		{
			fields.Type = PhysicsJointType::Gear;
			fields.Coupled = { gear->Hinge, gear->ConnectedHinge };
			fields.Settings.Coupling.Ratio = gear->Ratio;
			Utils::ReadCommonJointFields(*gear, fields);
			return fields;
		}
		if (const RackAndPinionJointComponent* rack = entity.TryGetComponent<RackAndPinionJointComponent>())
		{
			fields.Type = PhysicsJointType::RackAndPinion;
			fields.Coupled = { rack->Hinge, rack->Slider };
			fields.Settings.Coupling.Ratio = rack->MetresPerTurn;
			Utils::ReadCommonJointFields(*rack, fields);
			return fields;
		}
		return std::nullopt;
	}

	void WritePhysicsJointBroken(Entity entity, bool broken)
	{
		if (HingeJointComponent* hinge = entity.TryGetComponent<HingeJointComponent>())
			hinge->Broken = broken;
		else if (SliderJointComponent* slider = entity.TryGetComponent<SliderJointComponent>())
			slider->Broken = broken;
		else if (DistanceJointComponent* distance = entity.TryGetComponent<DistanceJointComponent>())
			distance->Broken = broken;
		else if (FixedJointComponent* fixed = entity.TryGetComponent<FixedJointComponent>())
			fixed->Broken = broken;
		else if (PointJointComponent* point = entity.TryGetComponent<PointJointComponent>())
			point->Broken = broken;
		else if (SwingTwistJointComponent* swingTwist = entity.TryGetComponent<SwingTwistJointComponent>())
			swingTwist->Broken = broken;
		else if (ConeJointComponent* cone = entity.TryGetComponent<ConeJointComponent>())
			cone->Broken = broken;
		else if (SixDofJointComponent* sixDof = entity.TryGetComponent<SixDofJointComponent>())
			sixDof->Broken = broken;
		else if (PathJointComponent* path = entity.TryGetComponent<PathJointComponent>())
			path->Broken = broken;
		else if (PulleyJointComponent* pulley = entity.TryGetComponent<PulleyJointComponent>())
			pulley->Broken = broken;
		else if (GearJointComponent* gear = entity.TryGetComponent<GearJointComponent>())
			gear->Broken = broken;
		else if (RackAndPinionJointComponent* rack = entity.TryGetComponent<RackAndPinionJointComponent>())
			rack->Broken = broken;
		else
			ENGINE_CORE_ASSERT(false, "WritePhysicsJointBroken: entity {} holds no joint component", entity.GetUUID());
	}

	std::optional<PhysicsJointFrame> MakePhysicsJointWorldFrame(const glm::mat4& entityWorld, const PhysicsJointFields& fields)
	{
		if (IsPhysicsJointCoupling(fields.Type))
			return std::nullopt;
		PhysicsJointFrame frame;
		frame.Point = glm::vec3(entityWorld * glm::vec4(fields.Anchor, 1.0f));
		if (Utils::IsPointFrameJoint(fields.Type))
		{
			// A distance joint has no axis: only its point, whatever the entity's scale (M69: a point, path or pulley joint too).
			if (!Utils::IsFiniteVector(frame.Point))
				return std::nullopt;
			frame.Axis = glm::vec3(1.0f, 0.0f, 0.0f);
			frame.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
			return frame;
		}
		const glm::vec3 worldAxis = glm::mat3(entityWorld) * fields.Axis;
		const float length = glm::length(worldAxis);
		if (!(length >= Utils::MinJointAxisLength) || !Utils::IsFiniteVector(frame.Point) || !Utils::IsFiniteVector(worldAxis))
			return std::nullopt;
		frame.Axis = worldAxis / length;
		frame.Normal = Utils::MakePerpendicular(frame.Axis);
		if (fields.Type == PhysicsJointType::SwingTwist || fields.Type == PhysicsJointType::SixDof)
		{
			// M69: the entity's Y axis, made perpendicular to the X axis (their swing limits differ by axis).
			// Normalized first, so a small uniform scale (the axis down to MinJointAxisLength) keeps the entity's own Y axis rather
			// than Orthonormalize's fallback (the W69.2 review's finding 5).
			const glm::vec3 worldNormal = glm::mat3(entityWorld) * glm::vec3(0.0f, 1.0f, 0.0f);
			const float normalLength = glm::length(worldNormal);
			if (!(normalLength >= Utils::MinJointAxisLength) || !Utils::IsFiniteVector(worldNormal))
				return std::nullopt;
			std::tie(frame.Axis, frame.Normal) = Utils::Orthonormalize(frame.Axis, worldNormal / normalLength);
		}
		if (!Utils::IsFiniteVector(frame.Axis) || !Utils::IsFiniteVector(frame.Normal))
			return std::nullopt;
		return frame;
	}

	PhysicsJointFrame ToPhysicsJointBodyFrame(const PhysicsPose& pose, const PhysicsJointFrame& frame)
	{
		const glm::quat inverse = glm::conjugate(pose.Rotation);
		PhysicsJointFrame local;
		local.Point = inverse * (frame.Point - pose.Position);
		std::tie(local.Axis, local.Normal) = Utils::Orthonormalize(inverse * frame.Axis, inverse * frame.Normal);
		return local;
	}

	PhysicsJointFrame ToPhysicsJointWorldFrame(const PhysicsPose& pose, const PhysicsJointFrame& frame)
	{
		PhysicsJointFrame world;
		world.Point = pose.Position + pose.Rotation * frame.Point;
		std::tie(world.Axis, world.Normal) = Utils::Orthonormalize(pose.Rotation * frame.Axis, pose.Rotation * frame.Normal);
		return world;
	}

}
