#include "EnginePCH.h"
#include "Engine/Scene/JointDebugDraw.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PointJointComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace Engine {

	namespace Utils {

		// Whether `registry` holds any of the twelve joint components.
		template<typename... Components>
		static bool HoldsAnyJoint(const entt::registry& registry)
		{
			return (!registry.view<Components>().empty() || ...);
		}

		// The matrix an entity is drawn at (as the colliders' records are: ColliderDebugDrawOptions::Alpha): in a runtime scene
		// below alpha 1, its rendered pose; otherwise its world matrix.
		static glm::mat4 GetJointDrawnMatrix(ConstEntity entity, float alpha)
		{
			if (alpha < 1.0f && entity.GetScene()->IsRuntime())
				return ComputeRenderedWorldMatrix(entity, alpha);
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		static bool IsFiniteJointVector(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// The matrix that moves a world point of the body `owner` (the invalid UUID: the world) from where the body is now to
		// where it is drawn: the identity at alpha 1 and for the world.
		static glm::mat4 GetJointDrawnFromCurrent(const Scene& scene, UUID owner, float alpha)
		{
			const ConstEntity entity = owner.IsValid() ? scene.FindEntityByID(owner) : ConstEntity();
			if (!entity.IsValid() || alpha >= 1.0f)
				return glm::mat4(1.0f);
			return GetJointDrawnMatrix(entity, alpha) * glm::affineInverse(TransformSystem::ComputeWorldMatrix(entity));
		}

		// A world point of the body `owner` moved from where the body is now to where it is drawn.
		static glm::vec3 ToDrawnPoint(const Scene& scene, UUID owner, const glm::vec3& point, float alpha)
		{
			return glm::vec3(GetJointDrawnFromCurrent(scene, owner, alpha) * glm::vec4(point, 1.0f));
		}

		// As ToDrawnPoint, for a direction (kept unit length).
		static glm::vec3 ToDrawnDirection(const Scene& scene, UUID owner, const glm::vec3& direction, float alpha)
		{
			if (direction == glm::vec3(0.0f))
				return direction;
			const ConstEntity entity = owner.IsValid() ? scene.FindEntityByID(owner) : ConstEntity();
			if (!entity.IsValid() || alpha >= 1.0f)
				return direction;
			const glm::vec3 local = glm::inverse(glm::mat3(TransformSystem::ComputeWorldMatrix(entity))) * direction;
			return glm::normalize(glm::mat3(GetJointDrawnMatrix(entity, alpha)) * local);
		}

		// Appends the Hermite curve through `points` (world space) to `polyline`, JointDebugPathSegments a span, as Jolt's
		// PathConstraintPathHermite evaluates it; a looping path's last span runs back to its first point.
		static void AppendJointPathCurve(std::span<const PhysicsJointPathPoint> points, bool looping, std::vector<glm::vec3>& polyline)
		{
			if (points.size() < 2)
				return;
			const size_t spans = looping ? points.size() : points.size() - 1;
			polyline.reserve(spans * JointDebugPathSegments + 1);
			polyline.push_back(points.front().Position);
			for (size_t span = 0; span < spans; ++span)
			{
				const PhysicsJointPathPoint& from = points[span];
				const PhysicsJointPathPoint& to = points[(span + 1) % points.size()];
				for (uint32_t segment = 1; segment <= JointDebugPathSegments; ++segment)
				{
					const float t = static_cast<float>(segment) / static_cast<float>(JointDebugPathSegments);
					const float t2 = t * t;
					const float t3 = t2 * t;
					polyline.push_back((2.0f * t3 - 3.0f * t2 + 1.0f) * from.Position + (t3 - 2.0f * t2 + t) * from.Tangent
						+ (-2.0f * t3 + 3.0f * t2) * to.Position + (t3 - t2) * to.Tangent);
				}
			}
		}

		// The world point of the joint the coupling names as `named` (its frame's point on its body, as its components place
		// it, at the drawn pose), or nullopt when the entity holds no joint whose frame can be made.
		static std::optional<glm::vec3> GetCoupledJointPoint(const Scene& scene, UUID named, float alpha)
		{
			const ConstEntity entity = named.IsValid() ? scene.FindEntityByID(named) : ConstEntity();
			const std::optional<PhysicsJointFields> fields = entity.IsValid() ? ReadPhysicsJoint(entity) : std::nullopt;
			if (!fields.has_value() || IsPhysicsJointCoupling(fields->Type))
				return std::nullopt;
			const std::optional<PhysicsJointFrame> frame = MakePhysicsJointWorldFrame(GetJointDrawnMatrix(entity, alpha), *fields);
			return frame.has_value() ? std::optional<glm::vec3>(frame->Point) : std::nullopt;
		}

		// M69: whether a joint the coupling `fields` names is Broken (the coupling then waits out of force, without a diagnostic).
		static bool IsCoupledJointBroken(const Scene& scene, const PhysicsJointFields& fields)
		{
			return std::ranges::any_of(fields.Coupled, [&scene](UUID named)
			{
				const ConstEntity entity = named.IsValid() ? scene.FindEntityByID(named) : ConstEntity();
				const std::optional<PhysicsJointFields> namedFields = entity.IsValid() ? ReadPhysicsJoint(entity) : std::nullopt;
				return namedFields.has_value() && namedFields->Broken;
			});
		}

		static bool HasJointTwistAxis(PhysicsJointType type)
		{
			return type == PhysicsJointType::Hinge || type == PhysicsJointType::Slider || type == PhysicsJointType::SwingTwist || type == PhysicsJointType::Cone
				|| type == PhysicsJointType::SixDof;
		}

	}

	glm::vec4 GetJointDebugColor(JointDebugState state)
	{
		switch (state)
		{
			case JointDebugState::InForce: return glm::vec4(0.0f, 0.75f, 0.8f, 1.0f);
			case JointDebugState::Broken:  return glm::vec4(1.0f, 0.45f, 0.0f, 1.0f);
			case JointDebugState::Refused: return glm::vec4(0.85f, 0.0f, 0.35f, 1.0f);
		}
		ENGINE_CORE_ASSERT(false, "Unknown JointDebugState {}", std::to_underlying(state));
		return glm::vec4(1.0f);
	}

	std::vector<JointDebugShape> BuildJointDebugDraw(const Scene& scene, const PhysicsLayerTable& layers, const PhysicsSystem* physics, float alpha)
	{
		ENGINE_CORE_ASSERT(alpha >= 0.0f && alpha <= 1.0f, "BuildJointDebugDraw: the alpha {} is outside [0, 1]", alpha);
		std::vector<JointDebugShape> shapes;
		if (!Utils::HoldsAnyJoint<HingeJointComponent, SliderJointComponent, DistanceJointComponent, FixedJointComponent, PointJointComponent,
				SwingTwistJointComponent, ConeJointComponent, SixDofJointComponent, PathJointComponent, PulleyJointComponent, GearJointComponent,
				RackAndPinionJointComponent>(scene.GetRegistry()))
		{
			return shapes;
		}
		const PhysicsJointComposition joints = ComposePhysicsJoints(scene, ComposePhysicsBodies(scene, layers));
		for (const PhysicsJointPlan& plan : joints.Joints)
		{
			const ConstEntity entity = scene.FindEntityByID(plan.Entity);
			const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(entity);
			if (!fields.has_value())
				continue;
			JointDebugShape shape;
			shape.Entity = plan.Entity;
			shape.Type = plan.Type;
			shape.State = !plan.IsCreatable ? JointDebugState::Refused : (fields->Broken ? JointDebugState::Broken : JointDebugState::InForce);
			if (plan.Type == PhysicsJointType::Cone)
				shape.Angle = fields->Settings.Cone.HalfConeAngle;

			const std::optional<PhysicsJointReport> report = physics != nullptr ? physics->GetJointInfo(plan.Entity) : std::nullopt;
			if (report.has_value() && report->Created)
			{
				// Where the bodies hold it, moved to where they are drawn. A coupling has no body of its own: its points are its two
				// joints' points on their bodies.
				UUID pointOwner = report->Body;
				UUID connectedOwner = report->Connected;
				if (IsPhysicsJointCoupling(plan.Type))
				{
					const std::optional<PhysicsJointReport> first = physics->GetJointInfo(fields->Coupled[0]);
					const std::optional<PhysicsJointReport> second = physics->GetJointInfo(fields->Coupled[1]);
					pointOwner = first.has_value() ? first->Body : UUID();
					connectedOwner = second.has_value() ? second->Body : UUID();
				}
				shape.Point = Utils::ToDrawnPoint(scene, pointOwner, report->Point, alpha);
				shape.ConnectedPoint = Utils::ToDrawnPoint(scene, connectedOwner, report->ConnectedPoint, alpha);
				shape.Axis = Utils::ToDrawnDirection(scene, report->Connected, report->Axis, alpha);
				if (plan.Type == PhysicsJointType::Cone || plan.Type == PhysicsJointType::SixDof)
					shape.Normal = Utils::ToDrawnDirection(scene, report->Connected, report->Normal, alpha);
				if (plan.Type == PhysicsJointType::Path)
				{
					// The kept path where its connected body is drawn.
					const glm::mat4 drawn = Utils::GetJointDrawnFromCurrent(scene, report->Connected, alpha);
					std::vector<PhysicsJointPathPoint> points = report->Path;
					for (PhysicsJointPathPoint& point : points)
					{
						point.Position = glm::vec3(drawn * glm::vec4(point.Position, 1.0f));
						point.Tangent = glm::mat3(drawn) * point.Tangent;
					}
					Utils::AppendJointPathCurve(points, report->PathLooping, shape.Path);
				}
				if (plan.Type == PhysicsJointType::Pulley)
					shape.Path = { shape.Point, report->FixedPoint, report->ConnectedFixedPoint, shape.ConnectedPoint };
			}
			else
			{
				// From the components: where the session would make it now. Not in force in play: refused, but a coupling waiting
				// for a joint it names that is broken (W69.3's review), which is drawn broken.
				if (physics != nullptr && shape.State == JointDebugState::InForce)
				{
					const bool waiting = IsPhysicsJointCoupling(plan.Type) && Utils::IsCoupledJointBroken(scene, *fields);
					shape.State = waiting ? JointDebugState::Broken : JointDebugState::Refused;
				}
				const glm::mat4 world = Utils::GetJointDrawnMatrix(entity, alpha);
				if (IsPhysicsJointCoupling(plan.Type))
				{
					// A coupling has no frame of its own: its line joins the two joints it couples, each at its own entity's
					// place when it holds a joint, at the coupling's entity otherwise.
					shape.Point = Utils::GetCoupledJointPoint(scene, fields->Coupled[0], alpha).value_or(glm::vec3(world[3]));
					shape.ConnectedPoint = Utils::GetCoupledJointPoint(scene, fields->Coupled[1], alpha).value_or(glm::vec3(world[3]));
				}
				else if (const std::optional<PhysicsJointFrame> frame = MakePhysicsJointWorldFrame(world, *fields))
				{
					shape.Point = frame->Point;
					if (Utils::HasJointTwistAxis(plan.Type))
						shape.Axis = frame->Axis;
					if (plan.Type == PhysicsJointType::Cone || plan.Type == PhysicsJointType::SixDof)
						shape.Normal = frame->Normal;
					// The world refuses a frame beyond its range (PhysicsWorld::CreateJoint), as the session would.
					if (!IsWithinPhysicsRange(frame->Point) && shape.State == JointDebugState::InForce)
						shape.State = JointDebugState::Refused;
				}
				else
				{
					// An axis the entity's transform makes vanish: the session's "frame" refusal.
					shape.Point = glm::vec3(world[3]);
					if (shape.State == JointDebugState::InForce)
						shape.State = JointDebugState::Refused;
				}
				if (!IsPhysicsJointCoupling(plan.Type))
					shape.ConnectedPoint = shape.Point;
				if (plan.Type == PhysicsJointType::Distance || plan.Type == PhysicsJointType::Pulley)
				{
					const ConstEntity connected = fields->ConnectedBody.IsValid() ? scene.FindEntityByID(fields->ConnectedBody) : ConstEntity();
					const glm::mat4 connectedWorld = connected.IsValid() ? Utils::GetJointDrawnMatrix(connected, alpha) : glm::mat4(1.0f);
					shape.ConnectedPoint = glm::vec3(connectedWorld * glm::vec4(fields->ConnectedAnchor, 1.0f));
				}
				if (plan.Type == PhysicsJointType::Pulley)
				{
					shape.Path = { shape.Point, glm::vec3(world * glm::vec4(fields->FixedPoint, 1.0f)), glm::vec3(world * glm::vec4(fields->ConnectedFixedPoint, 1.0f)),
						shape.ConnectedPoint };
				}
				if (plan.Type == PhysicsJointType::Path)
				{
					// The path in its entity's space, as the session forms it.
					std::vector<PhysicsJointPathPoint> points = fields->PathPoints;
					for (PhysicsJointPathPoint& point : points)
					{
						point.Position = glm::vec3(world * glm::vec4(point.Position, 1.0f));
						point.Tangent = glm::mat3(world) * point.Tangent;
					}
					Utils::AppendJointPathCurve(points, fields->Looping, shape.Path);
				}
			}
			const bool finite = Utils::IsFiniteJointVector(shape.Point) && Utils::IsFiniteJointVector(shape.ConnectedPoint) && Utils::IsFiniteJointVector(shape.Axis)
				&& Utils::IsFiniteJointVector(shape.Normal) && std::ranges::all_of(shape.Path, Utils::IsFiniteJointVector);
			if (!finite)
				continue;
			shapes.push_back(std::move(shape));
		}
		return shapes;
	}

	void AppendJointDebugDraw(std::span<const JointDebugShape> shapes, DebugDrawList& list)
	{
		constexpr float Half = JointDebugCrossSize * 0.5f;
		constexpr float HalfAxis = JointDebugAxisLength * 0.5f;
		for (const JointDebugShape& shape : shapes)
		{
			const glm::vec4 color = GetJointDebugColor(shape.State);
			for (const glm::vec3& axis : { glm::vec3(Half, 0.0f, 0.0f), glm::vec3(0.0f, Half, 0.0f), glm::vec3(0.0f, 0.0f, Half) })
				list.AddLine(shape.Point - axis, shape.Point + axis, color, 0.0f, DebugDepthMode::OnTop);
			if (shape.Axis != glm::vec3(0.0f))
				list.AddLine(shape.Point - shape.Axis * HalfAxis, shape.Point + shape.Axis * HalfAxis, color, 0.0f, DebugDepthMode::OnTop);
			if (shape.Axis != glm::vec3(0.0f) && shape.Normal != glm::vec3(0.0f))
			{
				const glm::vec3 binormal = glm::cross(shape.Axis, shape.Normal);
				if (shape.Type == PhysicsJointType::SixDof)
				{
					for (const glm::vec3& other : { shape.Normal, binormal })
						list.AddLine(shape.Point - other * HalfAxis, shape.Point + other * HalfAxis, color, 0.0f, DebugDepthMode::OnTop);
				}
				else if (shape.Type == PhysicsJointType::Cone)
				{
					const SinCosResult<float> cone = DetMath::SinCos(shape.Angle);
					for (const glm::vec3& out : { shape.Normal, binormal, -shape.Normal, -binormal })
						list.AddLine(shape.Point, shape.Point + (shape.Axis * cone.Cos + out * cone.Sin) * HalfAxis, color, 0.0f, DebugDepthMode::OnTop);
				}
			}
			if (shape.ConnectedPoint != shape.Point && shape.Type != PhysicsJointType::Pulley)
				list.AddLine(shape.Point, shape.ConnectedPoint, color, 0.0f, DebugDepthMode::OnTop);
			for (size_t index = 1; index < shape.Path.size(); ++index)
				list.AddLine(shape.Path[index - 1], shape.Path[index], color, 0.0f, DebugDepthMode::OnTop);
		}
	}

}
