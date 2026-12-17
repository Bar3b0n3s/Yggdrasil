#include "EnginePCH.h"
#include "Engine/Scene/PhysicsRopes.h"

#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/DisabledTag.h"
#include "Engine/Scene/Components/RigidBody2DComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <string>
#include <tuple>
#include <utility>

namespace Engine {

	namespace {

		// The body plans of a composition by owner, for the ropes' lookups (output order comes from the canonical walk).
		struct RopeBodyIndex
		{
			std::map<UUID, const PhysicsBodyPlan*> RigidBodies;
			std::map<UUID, const PhysicsBodyPlan*> StaticOwners;
			// The implicit static body each solid collider entity belongs to (its own, or the one an ancestor gathers it into).
			std::map<UUID, const PhysicsBodyPlan*> StaticColliders;
		};

		// Where one end of a rope resolved to: a body, or the reason it resolved to none (a PHYSICS_ROPE_INVALID subject and
		// the message's middle part), or Silent when it cannot be made without a diagnostic of its own.
		struct RopeEndResolution
		{
			UUID Owner{};
			PhysicsBodyOrigin Origin = PhysicsBodyOrigin::RigidBody;
			std::string Subject{};
			std::string Reason{};
			bool Silent = false;

			[[nodiscard]] bool IsResolved() const { return Subject.empty() && !Silent; }
		};

	}

	namespace Utils {

		// "'Name' (<uuid>)", how diagnostics name an entity (as the body composition's).
		static std::string DescribeRopeEntity(ConstEntity entity)
		{
			return std::format("'{}' ({})", entity.GetName(), entity.GetUUID());
		}

		// Whether neither `entity` nor an ancestor holds DisabledTag (the body composition's rule).
		static bool IsRopeEntityEnabled(ConstEntity entity)
		{
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (current.HasComponent<DisabledTag>())
					return false;
			}
			return true;
		}

		static RopeBodyIndex IndexRopeBodies(const PhysicsComposition& bodies)
		{
			RopeBodyIndex index;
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

		// The body at `entity`: the RigidBody at or above it with no CharacterController or RigidBody2D on the way, else the
		// implicit static body its own colliders belong to (for the start, else the one an ancestor's colliders belong to). `start`
		// chooses that, the subjects and the messages' wording.
		static RopeEndResolution ResolveRopeEnd(ConstEntity entity, const RopeBodyIndex& index, bool start)
		{
			const std::string_view role = start ? "start" : "end";
			RopeEndResolution end;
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
							end.Subject = start ? "body" : "connected";
							end.Reason = std::format("the RigidBody of {} makes no body: it has no solid collider", DescribeRopeEntity(current));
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
					end.Reason = std::format("its {} {} is under the CharacterController of {}, and a character is no body (hang a Dynamic body on "
											 "the rope instead)",
						role, DescribeRopeEntity(entity), DescribeRopeEntity(current));
					return end;
				}
				if (current.HasComponent<RigidBody2DComponent>())
				{
					end.Subject = "2d";
					end.Reason = std::format("its {} {} is under the RigidBody2D of {}, which belongs to the 2D world", role, DescribeRopeEntity(entity),
						DescribeRopeEntity(current));
					return end;
				}
			}
			// The static body the entity's own solid colliders belong to; for the start, else an ancestor's (a sheave below a beam).
			const PhysicsBodyPlan* plan = nullptr;
			for (ConstEntity current = entity; current.IsValid() && plan == nullptr; current = start ? current.GetParent() : ConstEntity())
			{
				const UUID id = current.GetUUID();
				if (const auto owned = index.StaticOwners.find(id); owned != index.StaticOwners.end())
					plan = owned->second;
				else if (const auto gathered = index.StaticColliders.find(id); gathered != index.StaticColliders.end())
					plan = gathered->second;
			}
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
			end.Subject = start ? "body" : "connected";
			end.Reason = start ? std::format("{} has no RigidBody and no solid collider at or above it, so the rope has no start",
									 DescribeRopeEntity(entity))
							   : std::format("its ConnectedBody {} has no RigidBody at or above it and no solid collider of its own, so it is no body",
									 DescribeRopeEntity(entity));
			return end;
		}

		static PhysicsDiagnostic MakeRopeDiagnostic(ConstEntity entity, std::string_view field, std::string_view subject, std::string_view reason, std::string hint)
		{
			PhysicsDiagnostic diagnostic;
			diagnostic.Code = std::string(PhysicsRopeInvalidCode);
			diagnostic.Severity = DiagnosticSeverity::Error;
			diagnostic.Entity = entity.GetUUID();
			diagnostic.Component = "Rope";
			diagnostic.Field = std::string(field);
			diagnostic.Subject = std::string(subject);
			diagnostic.Message = std::format("the Rope of {} cannot be made: {}; the rope is not created", DescribeRopeEntity(entity), reason);
			diagnostic.Hint = std::move(hint);
			return diagnostic;
		}

	}

	PhysicsRopeComposition ComposePhysicsRopes(const Scene& scene, const PhysicsComposition& bodies)
	{
		PhysicsRopeComposition composition;
		const RopeBodyIndex index = Utils::IndexRopeBodies(bodies);
		for (const UUID id : scene.GetCanonicalOrder())
		{
			const ConstEntity entity = scene.FindEntityByID(id);
			const RopeComponent* rope = entity.IsReadable() ? entity.TryGetComponent<RopeComponent>() : nullptr;
			if (rope == nullptr || !Utils::IsRopeEntityEnabled(entity))
				continue;

			PhysicsRopePlan plan;
			plan.Entity = id;
			const auto refuse = [&composition, &plan, entity](std::string_view field, std::string_view subject, std::string_view reason, std::string hint)
			{
				composition.Diagnostics.push_back(Utils::MakeRopeDiagnostic(entity, field, subject, reason, std::move(hint)));
				plan.IsCreatable = false;
			};

			const RopeEndResolution start = Utils::ResolveRopeEnd(entity, index, true);
			if (!start.IsResolved())
			{
				if (!start.Silent)
				{
					refuse("", start.Subject, start.Reason,
						"put the rope on the entity of a RigidBody with a collider or a child of it, or on or below an entity with a solid collider "
						"(a static beam), outside any CharacterController or RigidBody2D");
				}
				plan.IsCreatable = false;
				composition.Ropes.push_back(plan);
				continue;
			}
			plan.Body = start.Owner;
			plan.BodyOrigin = start.Origin;

			if (rope->ConnectedBody.IsValid())
			{
				const ConstEntity connected = scene.FindEntityByID(rope->ConnectedBody);
				if (!connected.IsValid())
				{
					plan.ConnectedMissing = true;
					refuse("ConnectedBody", "connected", std::format("its ConnectedBody {} names no entity of the scene", rope->ConnectedBody),
						"set ConnectedBody to an entity of the scene, or null to hold the end at the world point ConnectedAnchor");
					composition.Ropes.push_back(plan);
					continue;
				}
				if (!Utils::IsRopeEntityEnabled(connected))
				{
					// Its end hangs free until the entity is enabled again (decision 3E).
					plan.End = PhysicsRopeEnd::Absent;
				}
				else
				{
					const RopeEndResolution other = Utils::ResolveRopeEnd(connected, index, false);
					if (!other.IsResolved())
					{
						if (!other.Silent)
						{
							refuse("ConnectedBody", other.Subject, other.Reason,
								"name an entity with a RigidBody at or above it, or one whose solid colliders form a static body, or null for a world point");
							composition.Ropes.push_back(plan);
							continue;
						}
						// A connected body a body diagnostic refused: the end hangs free, as for an absent entity.
						plan.End = PhysicsRopeEnd::Absent;
					}
					else
					{
						plan.End = PhysicsRopeEnd::Body;
						plan.Connected = other.Owner;
						plan.ConnectedOrigin = other.Origin;
						if (plan.Connected == plan.Body && plan.ConnectedOrigin == plan.BodyOrigin)
						{
							refuse("ConnectedBody", "same",
								std::format("both of its ends are the body of {}", Utils::DescribeRopeEntity(scene.FindEntityByID(plan.Body))),
								"name an entity of another body in ConnectedBody, or null for a world point");
							composition.Ropes.push_back(plan);
							continue;
						}
					}
				}
			}

			if (!HasValidRopeLength(*rope))
			{
				refuse("Length", "length",
					std::format("its Length {} lies outside [MinLength {}, MaxLength {}]", rope->Length, rope->MinLength, rope->MaxLength),
					"set MinLength at or below MaxLength and Length between them");
			}
			composition.Ropes.push_back(plan);
		}

		std::sort(composition.Diagnostics.begin(), composition.Diagnostics.end(), [](const PhysicsDiagnostic& a, const PhysicsDiagnostic& b)
		{
			return std::tie(a.Entity, a.Code, a.Subject) < std::tie(b.Entity, b.Code, b.Subject);
		});
		return composition;
	}

	PhysicsRopeSettings MakePhysicsRopeSettings(const RopeComponent& rope, uint32_t layer)
	{
		return PhysicsRopeSettings{ .Length = rope.Length,
			.MinLength = rope.MinLength,
			.MaxLength = rope.MaxLength,
			.WinchSpeed = rope.WinchSpeed,
			.WinchAcceleration = rope.WinchAcceleration,
			.WinchMaxForce = rope.WinchMaxForce,
			.MassPerMetre = rope.MassPerMetre,
			.Stiffness = rope.Stiffness,
			.Damping = rope.Damping,
			.BendStiffness = rope.BendStiffness,
			.Radius = rope.Radius,
			.SegmentLength = rope.SegmentLength,
			.DragCoefficient = rope.DragCoefficient,
			.Collide = rope.Collide,
			.CollideRopes = rope.CollideRopes,
			.Layer = layer,
			.Friction = rope.Friction,
			.CollideConnected = rope.CollideConnected,
			.BreakForce = rope.BreakForce,
			.VelocitySteps = rope.VelocitySteps,
			.PositionSteps = rope.PositionSteps };
	}

	std::vector<glm::dvec3> MakePhysicsRopeRestCable(const RopeComponent& rope, const glm::dvec3& start, const std::optional<glm::dvec3>& end)
	{
		const double length = static_cast<double>(rope.Length);
		const double spacing = std::max(static_cast<double>(rope.SegmentLength), static_cast<double>(MinRopeSegmentLength));
		const double links = std::ceil(length / spacing);
		const size_t count = std::clamp<size_t>(static_cast<size_t>(links) + 1, 2, MaxRopePoints);
		std::vector<glm::dvec3> points(count);
		const glm::dvec3 down(0.0, -1.0, 0.0);
		ComputeRopeCatenary(start, end.value_or(start + down * length), length, down, points);
		return points;
	}

	bool HasValidRopeLength(const RopeComponent& rope)
	{
		return rope.MinLength <= rope.MaxLength && rope.Length >= rope.MinLength && rope.Length <= rope.MaxLength;
	}

}
