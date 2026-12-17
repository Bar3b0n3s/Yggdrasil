#include "EnginePCH.h"
#include "Engine/Scene/RopeExtraction.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Core/Assert.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RopeRendererComponent.h"
#include "Engine/Scene/Components/RopeStateComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsRopes.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace Engine {

	namespace Utils {

		static bool IsFiniteRopePoint(const glm::dvec3& point)
		{
			return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
		}

		// `anchor` (in the space of the body whose owner is `owner`: its origin's translation and rotation, no scale) at the
		// owner's rendered pose in the render space of `origin` (M68: its ComputeRenderedRelativeMatrix); nullopt when the owner
		// is gone or its rendered matrix does not decompose.
		static std::optional<glm::dvec3> GetRenderedBodyPoint(const Scene& scene, UUID owner, const glm::vec3& anchor, float alpha, const glm::dvec3& origin)
		{
			const ConstEntity body = scene.FindEntityByID(owner);
			if (!body.IsValid())
				return std::nullopt;
			const glm::mat4 rendered = ComputeRenderedRelativeMatrix(body, alpha, origin);
			const Result<TransformDecomposition> pose = TransformSystem::DecomposeMatrix(rendered);
			if (!pose.has_value())
				return std::nullopt;
			return glm::dvec3(pose->Translation) + glm::dvec3(pose->Rotation * anchor);
		}

		// The centres of a rope in force (the RopeStateComponent's two cables, see the file comment) and its rendered start, in
		// the render space of `origin`: each point relative to the cable's anchor less `origin`, in double.
		static std::vector<glm::dvec3> MakeStateCentres(const Scene& scene, const RopeStateComponent& state, float alpha, const glm::dvec3& origin, glm::dvec3& start)
		{
			const glm::dvec3 anchor = state.CableAnchor - origin;
			const auto toRender = [&anchor](std::span<const glm::vec3> points)
			{
				std::vector<glm::dvec3> relative;
				relative.reserve(points.size());
				for (const glm::vec3& point : points)
					relative.push_back(anchor + glm::dvec3(point));
				return relative;
			};
			const std::vector<glm::dvec3> current = toRender(state.Points);
			const std::vector<glm::dvec3> previous = state.PreviousPoints.size() == state.Points.size() ? toRender(state.PreviousPoints) : current;
			const std::vector<glm::dvec3> to = ResampleRopeCable(current, RopeTubeRings);
			const std::vector<glm::dvec3> from = ResampleRopeCable(previous, RopeTubeRings);
			const double blend = static_cast<double>(alpha);
			std::vector<glm::dvec3> centres(RopeTubeRings);
			for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
				centres[ring] = from[ring] + (to[ring] - from[ring]) * blend;

			const glm::dvec3 simulatedStart = centres.front();
			const glm::dvec3 simulatedEnd = centres.back();
			const std::optional<glm::dvec3> renderedStart = GetRenderedBodyPoint(scene, state.StartBody, state.StartAnchor, alpha, origin);
			std::optional<glm::dvec3> renderedEnd;
			if (state.EndAttached)
				renderedEnd = state.EndBody.IsValid() ? GetRenderedBodyPoint(scene, state.EndBody, state.EndAnchor, alpha, origin)
													  : std::optional<glm::dvec3>(glm::dvec3(state.EndAnchor) - origin);
			const glm::dvec3 startDifference = renderedStart.has_value() ? *renderedStart - simulatedStart : glm::dvec3(0.0);
			const glm::dvec3 endDifference = renderedEnd.has_value() ? *renderedEnd - simulatedEnd : glm::dvec3(0.0);
			constexpr double Last = static_cast<double>(RopeTubeRings - 1);
			for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
			{
				const double along = static_cast<double>(ring) / Last;
				centres[ring] += startDifference * (1.0 - along) + endDifference * along;
			}
			if (renderedStart.has_value())
				centres.front() = *renderedStart;
			if (renderedEnd.has_value())
				centres.back() = *renderedEnd;
			start = centres.front();
			return centres;
		}

		// The centres of a rope at rest (an edit scene, or a rope not in force): its catenary between its ends' rendered places,
		// the start's Anchor through its entity's matrix and the end's ConnectedAnchor through ConnectedBody's (a world point
		// without one), free while it is not attached, Broken, or its ConnectedBody names no entity; and its start. In the
		// render space of `origin` (M68: the matrices' ComputeRenderedRelativeMatrix, a world point less `origin`).
		static std::vector<glm::dvec3> MakeRestCentres(const Scene& scene, ConstEntity entity, const RopeComponent& rope, float alpha, const glm::dvec3& origin, glm::dvec3& start)
		{
			start = glm::dvec3(glm::vec3(ComputeRenderedRelativeMatrix(entity, alpha, origin) * glm::vec4(rope.Anchor, 1.0f)));
			std::optional<glm::dvec3> end;
			if (rope.Attached && !rope.Broken)
			{
				if (!rope.ConnectedBody.IsValid())
					end = glm::dvec3(rope.ConnectedAnchor) - origin;
				else if (const ConstEntity connected = scene.FindEntityByID(rope.ConnectedBody); connected.IsValid())
					end = glm::dvec3(glm::vec3(ComputeRenderedRelativeMatrix(connected, alpha, origin) * glm::vec4(rope.ConnectedAnchor, 1.0f)));
			}
			return ResampleRopeCable(MakePhysicsRopeRestCable(rope, start, end), RopeTubeRings);
		}

		// The unit axis of the world axes least aligned with `tangent`, less its part along it: a normal to start a frame from.
		static glm::dvec3 MakeRopeNormal(const glm::dvec3& tangent)
		{
			const glm::dvec3 reach = glm::abs(tangent);
			const glm::dvec3 axis = reach.x <= reach.y && reach.x <= reach.z ? glm::dvec3(1.0, 0.0, 0.0) : (reach.y <= reach.z ? glm::dvec3(0.0, 1.0, 0.0) : glm::dvec3(0.0, 0.0, 1.0));
			return glm::normalize(axis - tangent * glm::dot(tangent, axis));
		}

		// Each centre's unit tangent: its neighbours' difference (one-sided at the ends); a centre whose neighbours coincide takes
		// the nearest earlier tangent, or the first later one, or +Y when the whole cable has no length.
		static std::vector<glm::dvec3> MakeRopeTangents(std::span<const glm::dvec3> centres)
		{
			const size_t count = centres.size();
			std::vector<glm::dvec3> tangents(count, glm::dvec3(0.0));
			std::optional<size_t> first;
			for (size_t ring = 0; ring < count; ++ring)
			{
				const glm::dvec3 difference = centres[std::min(ring + 1, count - 1)] - centres[ring > 0 ? ring - 1 : 0];
				const double length = glm::length(difference);
				if (length > 1.0e-12)
				{
					tangents[ring] = difference / length;
					if (!first.has_value())
						first = ring;
				}
				else if (first.has_value())
				{
					tangents[ring] = tangents[ring - 1];
				}
			}
			const glm::dvec3 lead = first.has_value() ? tangents[*first] : glm::dvec3(0.0, 1.0, 0.0);
			for (size_t ring = 0; ring < first.value_or(count); ++ring)
				tangents[ring] = lead;
			return tangents;
		}

	}

	std::vector<glm::dvec3> ResampleRopeCable(std::span<const glm::dvec3> points, uint32_t count)
	{
		ENGINE_CORE_ASSERT(!points.empty(), "ResampleRopeCable needs at least one point");
		ENGINE_CORE_ASSERT(count >= 2, "ResampleRopeCable needs at least two samples, got {}", count);
		std::vector<glm::dvec3> samples;
		if (points.empty() || count < 2)
			return samples;
		std::vector<double> arcs(points.size(), 0.0);
		for (size_t index = 1; index < points.size(); ++index)
			arcs[index] = arcs[index - 1] + glm::length(points[index] - points[index - 1]);
		const double total = arcs.back();
		samples.reserve(count);
		size_t segment = 0;
		for (uint32_t sample = 0; sample < count; ++sample)
		{
			if (total <= 0.0)
			{
				samples.push_back(points.front());
				continue;
			}
			if (sample + 1 == count)
			{
				samples.push_back(points.back());
				continue;
			}
			const double arc = total * static_cast<double>(sample) / static_cast<double>(count - 1);
			while (segment + 2 < points.size() && arcs[segment + 1] < arc)
				++segment;
			const double span = arcs[segment + 1] - arcs[segment];
			const double fraction = span > 0.0 ? std::clamp((arc - arcs[segment]) / span, 0.0, 1.0) : 0.0;
			samples.push_back(points[segment] + (points[segment + 1] - points[segment]) * fraction);
		}
		return samples;
	}

	float ComputeRopeDrawnRadius(float radius, float minScreenWidth, const CameraData* camera, const glm::dvec3& centre)
	{
		if (camera == nullptr || !(minScreenWidth > 0.0f) || camera->ViewportHeight == 0)
			return radius;
		const double height = static_cast<double>(camera->ViewportHeight);
		double least = 0.0;
		if (camera->ProjectionKind == RenderProjection::Orthographic)
		{
			least = static_cast<double>(minScreenWidth) * static_cast<double>(camera->OrthographicSize) / height;
		}
		else
		{
			const double focal = std::abs(static_cast<double>(camera->Projection[1][1]));
			if (!(focal > 0.0))
				return radius;
			least = static_cast<double>(minScreenWidth) * glm::length(centre - glm::dvec3(camera->Position)) / (focal * height);
		}
		return std::max(radius, static_cast<float>(least));
	}

	glm::dvec3 CarryRopeFrameNormal(const glm::dvec3& normal, const glm::dvec3& tangent)
	{
		const glm::dvec3 carried = normal - tangent * glm::dot(tangent, normal);
		const double length = glm::length(carried);
		return length > 1.0e-6 ? carried / length : Utils::MakeRopeNormal(tangent);
	}

	glm::dvec3 GetRopeStartTangent(std::span<const glm::vec3> points)
	{
		for (size_t index = 1; index < points.size(); ++index)
		{
			const glm::dvec3 link = glm::dvec3(points[index]) - glm::dvec3(points[index - 1]);
			const double length = glm::length(link);
			if (length > 1.0e-9)
				return link / length;
		}
		return glm::dvec3(0.0, 1.0, 0.0);
	}

	void AppendRopeDrawItem(ConstEntity entity, float alpha, uint32_t layerMask, bool receiveDecals, RenderSnapshot& snapshot)
	{
		ENGINE_CORE_ASSERT(alpha >= 0.0f && alpha <= 1.0f, "AppendRopeDrawItem needs an alpha in [0, 1], got {}", alpha);
		const RopeComponent* rope = entity.TryGetComponent<RopeComponent>();
		const RopeRendererComponent* renderer = entity.TryGetComponent<RopeRendererComponent>();
		if (rope == nullptr || renderer == nullptr)
			return;
		const Scene& scene = *entity.GetScene();
		glm::dvec3 start(0.0);
		const RopeStateComponent* state = entity.TryGetComponent<RopeStateComponent>();
		if (state != nullptr && state->Points.size() < 2)
			return;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3D, this form ADR 0094 decision 3J's): every centre
		// in the render space of the snapshot's Origin, which extraction sets before its items.
		const glm::dvec3 origin = snapshot.Origin;
		const std::vector<glm::dvec3> centres = state != nullptr ? Utils::MakeStateCentres(scene, *state, alpha, origin, start)
																 : Utils::MakeRestCentres(scene, entity, *rope, alpha, origin, start);
		if (centres.size() != RopeTubeRings || !Utils::IsFiniteRopePoint(start) || !std::all_of(centres.begin(), centres.end(), Utils::IsFiniteRopePoint))
			return;

		// The translation the item is drawn at (the start's in render space, rounded once), and the rings relative to it in
		// double, each rounded once, so the palette's translations stay small.
		const glm::vec3 translation(start);
		const glm::dvec3 base(translation);
		const std::vector<glm::dvec3> tangents = Utils::MakeRopeTangents(centres);
		const CameraData* camera = snapshot.HasCamera ? &snapshot.Camera : nullptr;
		MeshDrawItem item;
		item.World = glm::mat4(1.0f);
		item.World[3] = glm::vec4(translation, 1.0f);
		item.Mesh = BuiltinAssetHandles::RopeTubeMesh;
		item.Materials = { renderer->Material.GetHandle() };
		item.CastShadows = renderer->CastShadows;
		item.ReceiveShadows = renderer->ReceiveShadows;
		item.Entity = entity.GetUUID();
		item.LayerMask = layerMask;
		item.ReceiveDecals = receiveDecals;
		item.JointPalette.reserve(RopeTubeRings);
		// Ring 0's normal: a rope in force carries its state's frame (its two steps' blended at the alpha) onto ring 0's tangent.
		glm::dvec3 normal = Utils::MakeRopeNormal(tangents.front());
		if (state != nullptr && glm::dot(state->FrameNormal, state->FrameNormal) > 0.0f)
		{
			const glm::dvec3 to(state->FrameNormal);
			const glm::dvec3 from = glm::dot(state->PreviousFrameNormal, state->PreviousFrameNormal) > 0.0f ? glm::dvec3(state->PreviousFrameNormal) : to;
			normal = CarryRopeFrameNormal(from + (to - from) * static_cast<double>(alpha), tangents.front());
		}
		constexpr double Last = static_cast<double>(RopeTubeRings - 1);
		for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
		{
			const glm::dvec3& tangent = tangents[ring];
			if (ring > 0)
			{
				// Parallel transport: the last normal less its part along the new tangent.
				normal = CarryRopeFrameNormal(normal, tangent);
			}
			const glm::dvec3 binormal = glm::cross(normal, tangent);
			// The mesh's ring lies at y = ring / Last - 0.5 with radius 0.5: x and z scale by twice the drawn radius, and the ring
			// moves from its own height onto its centre.
			const double scale = 2.0 * static_cast<double>(ComputeRopeDrawnRadius(rope->Radius, renderer->MinScreenWidth, camera, centres[ring]));
			const double height = static_cast<double>(ring) / Last - 0.5;
			const glm::dvec3 relative = centres[ring] - base;
			glm::mat4 joint(1.0f);
			joint[0] = glm::vec4(glm::vec3(normal * scale), 0.0f);
			joint[1] = glm::vec4(glm::vec3(tangent), 0.0f);
			joint[2] = glm::vec4(glm::vec3(binormal * scale), 0.0f);
			joint[3] = glm::vec4(glm::vec3(relative - tangent * height), 1.0f);
			item.JointPalette.push_back(joint);
		}

		const UUID id = entity.GetUUID();
		if (snapshot.PickTable.empty() || snapshot.PickTable.back() != id)
			snapshot.PickTable.push_back(id);
		item.PickId = static_cast<uint32_t>(snapshot.PickTable.size());
		snapshot.Meshes.push_back(std::move(item));
	}

}
