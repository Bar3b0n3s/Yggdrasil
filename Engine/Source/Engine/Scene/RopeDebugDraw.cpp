#include "EnginePCH.h"
#include "Engine/Scene/RopeDebugDraw.h"

#include "Engine/Core/Assert.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RopeStateComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/PhysicsRopes.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace Engine {

	namespace Utils {

		// The matrix an entity is drawn at (as the colliders' and joints' records are): in a runtime scene below alpha 1, its
		// rendered pose; otherwise its world matrix.
		static glm::mat4 GetRopeDrawnMatrix(ConstEntity entity, float alpha)
		{
			if (alpha < 1.0f && entity.GetScene()->IsRuntime())
				return ComputeRenderedWorldMatrix(entity, alpha);
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		static bool IsFiniteRopeVector(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// The catenary of `rope` between its ends' drawn places: the start's Anchor through its entity's matrix, the end's
		// ConnectedAnchor through ConnectedBody's (a world point without one), or a free end while it is not attached, Broken, or
		// its ConnectedBody names no entity. `taut` whether the ends lie at least Length apart.
		static std::vector<glm::vec3> MakeRestPoints(const Scene& scene, ConstEntity entity, const RopeComponent& rope, float alpha, bool& taut)
		{
			const glm::dvec3 start(glm::vec3(GetRopeDrawnMatrix(entity, alpha) * glm::vec4(rope.Anchor, 1.0f)));
			std::optional<glm::dvec3> end;
			if (rope.Attached && !rope.Broken)
			{
				if (!rope.ConnectedBody.IsValid())
				{
					end = glm::dvec3(rope.ConnectedAnchor);
				}
				else if (const ConstEntity connected = scene.FindEntityByID(rope.ConnectedBody); connected.IsValid())
				{
					end = glm::dvec3(glm::vec3(GetRopeDrawnMatrix(connected, alpha) * glm::vec4(rope.ConnectedAnchor, 1.0f)));
				}
			}
			taut = end.has_value() && glm::length(*end - start) >= static_cast<double>(rope.Length);
			std::vector<glm::vec3> points;
			for (const glm::dvec3& point : MakePhysicsRopeRestCable(rope, start, end))
				points.push_back(glm::vec3(point));
			return points;
		}

	}

	glm::vec4 GetRopeDebugColor(RopeDebugState state)
	{
		switch (state)
		{
			case RopeDebugState::Taut:    return glm::vec4(1.0f, 0.8f, 0.0f, 1.0f);
			case RopeDebugState::Slack:   return glm::vec4(0.45f, 0.85f, 0.3f, 1.0f);
			case RopeDebugState::Broken:  return glm::vec4(1.0f, 0.45f, 0.0f, 1.0f);
			case RopeDebugState::Refused: return glm::vec4(0.85f, 0.0f, 0.35f, 1.0f);
		}
		ENGINE_CORE_ASSERT(false, "Unknown RopeDebugState {}", std::to_underlying(state));
		return glm::vec4(1.0f);
	}

	std::vector<RopeDebugShape> BuildRopeDebugDraw(const Scene& scene, const PhysicsLayerTable& layers, const PhysicsSystem* physics, float alpha)
	{
		ENGINE_CORE_ASSERT(alpha >= 0.0f && alpha <= 1.0f, "BuildRopeDebugDraw: the alpha {} is outside [0, 1]", alpha);
		std::vector<RopeDebugShape> shapes;
		if (scene.GetRegistry().view<RopeComponent>().empty())
			return shapes;
		const PhysicsRopeComposition ropes = ComposePhysicsRopes(scene, ComposePhysicsBodies(scene, layers));
		for (const PhysicsRopePlan& plan : ropes.Ropes)
		{
			const ConstEntity entity = scene.FindEntityByID(plan.Entity);
			const RopeComponent& rope = entity.GetComponent<RopeComponent>();
			RopeDebugShape shape;
			shape.Entity = plan.Entity;
			const std::optional<PhysicsRopeReport> report = physics != nullptr ? physics->GetRopeInfo(plan.Entity) : std::nullopt;
			const RopeStateComponent* state = entity.TryGetComponent<RopeStateComponent>();
			if (report.has_value() && report->Created)
			{
				// The session's cable, its last two steps interpolated at the snapshot's alpha; before its first PostStep wrote its
				// RopeStateComponent (a rope made at the session's start or by a mid-tick synchronization), the cable as the world
				// holds it.
				shape.State = rope.Broken ? RopeDebugState::Broken : (report->Tension > 0.0f ? RopeDebugState::Taut : RopeDebugState::Slack);
				if (state != nullptr && state->Points.size() == state->PreviousPoints.size())
				{
					for (size_t index = 0; index < state->Points.size(); ++index)
					{
						const glm::dvec3 previous = state->CableAnchor + glm::dvec3(state->PreviousPoints[index]);
						const glm::dvec3 current = state->CableAnchor + glm::dvec3(state->Points[index]);
						shape.Points.push_back(glm::vec3(previous + (current - previous) * static_cast<double>(alpha)));
					}
				}
				else
				{
					shape.Points = report->Points;
				}
				for (const PhysicsRopeContactReport& contact : report->Contacts)
					shape.Contacts.push_back(RopeDebugContact{ .Point = contact.Point, .Normal = contact.Normal, .Wrap = contact.Wrap });
			}
			else
			{
				// The catenary it would start from: Refused in play (not in force) and when the composition refuses it.
				bool taut = false;
				shape.Points = Utils::MakeRestPoints(scene, entity, rope, alpha, taut);
				if (!plan.IsCreatable || (physics != nullptr && !rope.Broken))
					shape.State = RopeDebugState::Refused;
				else
					shape.State = rope.Broken ? RopeDebugState::Broken : (taut ? RopeDebugState::Taut : RopeDebugState::Slack);
			}
			if (!std::all_of(shape.Points.begin(), shape.Points.end(), Utils::IsFiniteRopeVector))
				continue;
			shapes.push_back(std::move(shape));
		}
		return shapes;
	}

	void AppendRopeDebugDraw(std::span<const RopeDebugShape> shapes, DebugDrawList& list)
	{
		constexpr float Half = RopeDebugCrossSize * 0.5f;
		for (const RopeDebugShape& shape : shapes)
		{
			const glm::vec4 color = GetRopeDebugColor(shape.State);
			for (size_t index = 1; index < shape.Points.size(); ++index)
				list.AddLine(shape.Points[index - 1], shape.Points[index], color, 0.0f, DebugDepthMode::OnTop);
			for (const RopeDebugContact& contact : shape.Contacts)
			{
				if (contact.Wrap)
				{
					for (const glm::vec3& axis : { glm::vec3(Half, 0.0f, 0.0f), glm::vec3(0.0f, Half, 0.0f), glm::vec3(0.0f, 0.0f, Half) })
						list.AddLine(contact.Point - axis, contact.Point + axis, color, 0.0f, DebugDepthMode::OnTop);
				}
				list.AddLine(contact.Point, contact.Point + contact.Normal * RopeDebugNormalLength, color, 0.0f, DebugDepthMode::OnTop);
			}
		}
	}

}
