#include "EnginePCH.h"
#include "Engine/Scene/AudioPropagation.h"

#include "Engine/Core/DetMath.h"
#include "Engine/Scene/Components/AudioOccluderComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/AudioRoomComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <entt/entity/registry.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

// The occlusion model (AudioPropagation.h; M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3D).
// Geometry in double from the entities' float matrices; the products of the gains in canonical order (collider UUIDs, the
// path's portals from the listener); no CRT transcendental function (§4.12): square roots, divisions and DetMath::Pow only.

namespace Engine {

	namespace Utils {

		constexpr double Unreached = std::numeric_limits<double>::infinity();

		// ComputeAudioPropagation's memo of one listener side at the simulation poses (AudioPropagation.h), in the scene's
		// registry context: its key (the tick, the scene's revision, structure revision and Transform write count, a copy of
		// the model, the listener point) and the graph it built, whose model back-reference is the memo's own copy.
		struct PropagationMemo
		{
			bool Built = false;
			uint64_t Tick = 0;
			uint64_t Revision = 0;
			uint64_t StructureRevision = 0;
			uint64_t TransformWrites = 0;
			AudioOcclusionModel Model{};
			glm::vec3 Listener{ 0.0f };
			AudioPropagationGraph Graph;
		};

		[[nodiscard]] static bool IsEffectivelyEnabled(ConstEntity entity)
		{
			return !entity.HasComponent<HierarchyDisabledTag>();
		}

		[[nodiscard]] static bool IsFiniteVector(const glm::dvec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		[[nodiscard]] static glm::mat4 GetPose(ConstEntity entity, AudioPoseRule rule)
		{
			return rule == AudioPoseRule::Heard ? ComputeRenderedWorldMatrix(entity, entity.GetScene()->GetInterpolationAlpha())
												: TransformSystem::ComputeWorldMatrix(entity);
		}

		// The room box of `room` at the world matrix `world`; nullopt for a degenerate matrix or extents (such a room holds no
		// point).
		[[nodiscard]] static std::optional<Detail::AudioRoomBox> MakeRoomBox(UUID entity, const AudioRoomComponent& room, const glm::mat4& world)
		{
			Detail::AudioRoomBox box{ .Entity = entity, .Centre = glm::dvec3(world[3]), .Priority = room.Priority, .Outdoor = room.Outdoor };
			if (!IsFiniteVector(box.Centre))
				return std::nullopt;
			double radiusSquared = 0.0;
			for (int axis = 0; axis < 3; ++axis)
			{
				const glm::dvec3 column(world[axis]);
				const double scale = std::sqrt(glm::dot(column, column));
				const double half = static_cast<double>(room.HalfExtents[axis]) * scale;
				if (!std::isfinite(scale) || !(scale > 0.0) || !std::isfinite(half) || !(half > 0.0))
					return std::nullopt;
				box.Axes[static_cast<size_t>(axis)] = column / scale;
				box.HalfExtents[axis] = half;
				radiusSquared += half * half;
			}
			box.RadiusSquared = radiusSquared;
			return box;
		}

		[[nodiscard]] static bool Contains(const Detail::AudioRoomBox& room, const glm::dvec3& point)
		{
			const glm::dvec3 offset = point - room.Centre;
			if (glm::dot(offset, offset) > room.RadiusSquared)
				return false;
			for (size_t axis = 0; axis < 3; ++axis)
			{
				if (std::abs(glm::dot(offset, room.Axes[axis])) > room.HalfExtents[static_cast<glm::length_t>(axis)])
					return false;
			}
			return true;
		}

		// R(point): the index of the highest-priority room holding it, the first in `rooms`' (canonical) order among equals;
		// -1 (Outside) for none.
		[[nodiscard]] static int32_t FindRoom(std::span<const Detail::AudioRoomBox> rooms, const glm::dvec3& point)
		{
			int32_t best = -1;
			for (size_t index = 0; index < rooms.size(); ++index)
			{
				if (!Contains(rooms[index], point))
					continue;
				if (best < 0 || rooms[index].Priority > rooms[static_cast<size_t>(best)].Priority)
					best = static_cast<int32_t>(index);
			}
			return best;
		}

		// The effectively enabled AudioRooms of `handles` (canonical order) at the poses `rule` names.
		static void CollectRooms(const Scene& scene, std::span<const entt::entity> handles, AudioPoseRule rule, std::vector<Detail::AudioRoomBox>& rooms)
		{
			rooms.clear();
			for (const entt::entity handle : handles)
			{
				const ConstEntity entity(handle, &scene);
				if (!IsEffectivelyEnabled(entity))
					continue;
				if (std::optional<Detail::AudioRoomBox> box = MakeRoomBox(entity.GetUUID(), entity.GetComponent<AudioRoomComponent>(), GetPose(entity, rule)))
					rooms.push_back(*box);
			}
		}

		// A portal's centre and its two side points (the -Z side first); nullopt for a degenerate pose or depth.
		struct PortalSides
		{
			glm::dvec3 Centre{ 0.0 };
			std::array<glm::dvec3, 2> Sides{};
		};

		[[nodiscard]] static std::optional<PortalSides> MakePortalSides(const AudioPortalComponent& portal, const glm::mat4& world)
		{
			const glm::dvec3 centre(world[3]);
			const glm::dvec3 axis(world[2]);
			const double scale = std::sqrt(glm::dot(axis, axis));
			const double depth = static_cast<double>(portal.HalfExtents.z) * scale;
			if (!IsFiniteVector(centre) || !std::isfinite(scale) || !(scale > 0.0) || !std::isfinite(depth) || !(depth > 0.0))
				return std::nullopt;
			const glm::dvec3 offset = axis / scale * (depth + AudioPortalSideMargin);
			return PortalSides{ .Centre = centre, .Sides = { centre - offset, centre + offset } };
		}

		// A script may write any Openness: 0 to 1, a value that is not finite closed.
		[[nodiscard]] static double GetOpenness(const AudioPortalComponent& portal)
		{
			return std::isfinite(portal.Openness) ? std::clamp(static_cast<double>(portal.Openness), 0.0, 1.0) : 0.0;
		}

		// The low-pass of the floor: the higher cutoff of the two, 0 (none) counting as the highest.
		[[nodiscard]] static float FloorLowPass(float path, float floor)
		{
			if (path <= 0.0f || floor <= 0.0f)
				return 0.0f;
			return std::max(path, floor);
		}

	}

	AudioMaterial GetAudioOccluderMaterial(const AudioOccluderComponent& occluder)
	{
		switch (occluder.Material)
		{
			case AudioOccluderMaterial::Custom:
			{
				const float transmission = std::isfinite(occluder.Transmission) ? std::clamp(occluder.Transmission, 0.0f, 1.0f) : 0.0f;
				const float lowPass = std::isfinite(occluder.LowPass) && occluder.LowPass > 0.0f ? occluder.LowPass : 0.0f;
				return AudioMaterial{ .Transmission = transmission, .LowPass = lowPass };
			}
			case AudioOccluderMaterial::Stone: return AudioMaterial{ .Transmission = 0.06f, .LowPass = 350.0f };
			case AudioOccluderMaterial::Wood:  return AudioMaterial{ .Transmission = 0.35f, .LowPass = 1200.0f };
			case AudioOccluderMaterial::Glass: return AudioMaterial{ .Transmission = 0.5f, .LowPass = 3000.0f };
			case AudioOccluderMaterial::Cloth: return AudioMaterial{ .Transmission = 0.7f, .LowPass = 5000.0f };
			case AudioOccluderMaterial::Metal: return AudioMaterial{ .Transmission = 0.15f, .LowPass = 600.0f };
		}
		return AudioMaterial{ .Transmission = 0.06f, .LowPass = 350.0f };
	}

	bool AudioPropagationGraph::IsOutdoors(int32_t room) const
	{
		return room < 0 || m_Rooms[static_cast<size_t>(room)].Outdoor;
	}

	void AudioPropagationGraph::Build(Scene& scene, const AudioOcclusionModel& model, const glm::vec3& listener, AudioPoseRule poses)
	{
		m_Scene = &scene;
		m_Model = &model;
		m_Listener = listener;
		m_Portals.clear();

		// M43's rule: the AudioRoom and AudioPortal views in canonical order, counted in the scene's EntitiesVisited.
		scene.CollectCanonical<AudioRoomComponent>(m_Handles);
		scene.AddEntitiesVisited(m_Handles.size());
		Utils::CollectRooms(scene, m_Handles, poses, m_Rooms);

		const glm::dvec3 origin(listener);
		if (!Utils::IsFiniteVector(origin))
		{
			m_ListenerRoom = Outside;
			return;
		}
		m_ListenerRoom = Utils::FindRoom(m_Rooms, origin);

		scene.CollectCanonical<AudioPortalComponent>(m_Handles);
		scene.AddEntitiesVisited(m_Handles.size());
		const double maxDistance = static_cast<double>(model.MaxDistance);
		for (const entt::entity handle : m_Handles)
		{
			const ConstEntity entity(handle, &scene);
			if (!Utils::IsEffectivelyEnabled(entity))
				continue;
			const AudioPortalComponent& component = entity.GetComponent<AudioPortalComponent>();
			const double openness = Utils::GetOpenness(component);
			if (!(openness > 0.0))
				continue;
			const std::optional<Utils::PortalSides> sides = Utils::MakePortalSides(component, Utils::GetPose(entity, poses));
			if (!sides.has_value() || glm::distance(sides->Centre, origin) > maxDistance)
				continue;
			m_Portals.push_back(Portal{ .Id = entity.GetUUID(),
				.Centre = sides->Centre,
				.Openness = openness,
				.Rooms = { Utils::FindRoom(m_Rooms, sides->Sides[0]), Utils::FindRoom(m_Rooms, sides->Sides[1]) },
				.Distance = Utils::Unreached });
		}
		std::sort(m_Portals.begin(), m_Portals.end(), [](const Portal& a, const Portal& b)
		{
			return a.Id < b.Id;
		});

		// Round 1: the portals of the listener's room. Each further round extends the previous round's paths by one portal
		// sharing a room (a hop-bounded shortest path; the earlier portal in UUID order keeps a tie, as does a path already
		// found).
		const auto borders = [](const Portal& portal, int32_t room)
		{
			return portal.Rooms[0] == room || portal.Rooms[1] == room;
		};
		for (uint32_t index = 0; index < m_Portals.size(); ++index)
		{
			Portal& portal = m_Portals[index];
			if (!borders(portal, m_ListenerRoom))
				continue;
			portal.Distance = glm::distance(origin, portal.Centre);
			portal.Gain = portal.Openness;
			portal.First = index;
		}
		for (uint32_t round = 1; round < model.MaxPortals; ++round)
		{
			m_Relaxed = m_Portals;
			bool changed = false;
			for (Portal& next : m_Portals)
			{
				for (const Portal& reached : m_Relaxed)
				{
					if (reached.Distance == Utils::Unreached || reached.Id == next.Id)
						continue;
					if (!borders(next, reached.Rooms[0]) && !borders(next, reached.Rooms[1]))
						continue;
					const double distance = reached.Distance + glm::distance(reached.Centre, next.Centre);
					if (distance < next.Distance)
					{
						next.Distance = distance;
						next.Gain = reached.Gain * next.Openness;
						next.First = reached.First;
						changed = true;
					}
				}
			}
			if (!changed)
				break;
		}
	}

	Result<AudioPropagation> AudioPropagationGraph::Compute(const PhysicsSystem& physics, const glm::vec3& source, const std::array<UUID, 2>& ignoredEntities) const
	{
		ENGINE_CORE_ASSERT(m_Scene != nullptr && m_Model != nullptr, "AudioPropagationGraph::Compute: Build was not called");
		const glm::dvec3 point(source);
		const glm::dvec3 listener(m_Listener);
		if (!Utils::IsFiniteVector(point) || !Utils::IsFiniteVector(listener))
		{
			return MakeError(ErrorCode::InvalidArgument, "the propagation needs a finite source and listener (got ({}, {}, {}) and ({}, {}, {}))", source.x,
				source.y, source.z, m_Listener.x, m_Listener.y, m_Listener.z);
		}
		const AudioOcclusionModel& model = *m_Model;
		const double straight = glm::distance(point, listener);
		AudioPropagation direct{ .Gain = 1.0f, .LowPass = 0.0f, .Distance = static_cast<float>(straight), .Position = source };
		if (straight > static_cast<double>(model.MaxDistance))
			return direct;

		// The direct path: each crossed collider entity's material, in collider-UUID order.
		ENGINE_TRY_ASSIGN(const std::vector<PhysicsOcclusionHit> hits, physics.CastOcclusion(source, m_Listener, model.LayerMask, ignoredEntities));
		double gain = 1.0;
		float lowPass = 0.0f;
		for (const PhysicsOcclusionHit& hit : hits)
		{
			AudioMaterial material = model.Default;
			const ConstEntity collider = m_Scene->FindEntityByID(hit.Entity);
			const ConstEntity body = m_Scene->FindEntityByID(hit.Body);
			if (collider.IsValid() && collider.HasComponent<AudioOccluderComponent>())
				material = GetAudioOccluderMaterial(collider.GetComponent<AudioOccluderComponent>());
			else if (body.IsValid() && body.HasComponent<AudioOccluderComponent>())
				material = GetAudioOccluderMaterial(body.GetComponent<AudioOccluderComponent>());
			else if (hit.LayerIndex < model.LayerMaterials.size() && model.LayerMaterials[hit.LayerIndex].has_value())
				material = *model.LayerMaterials[hit.LayerIndex];
			for (uint32_t crossing = 0; crossing < hit.Crossings; ++crossing)
				gain *= static_cast<double>(material.Transmission);
			if (hit.Crossings > 0 && material.LowPass > 0.0f && (lowPass == 0.0f || material.LowPass < lowPass))
				lowPass = material.LowPass;
		}
		direct.Gain = static_cast<float>(std::clamp(gain, 0.0, 1.0));
		direct.LowPass = lowPass;

		const int32_t sourceRoom = Utils::FindRoom(m_Rooms, point);
		if (IsOutdoors(sourceRoom) && IsOutdoors(m_ListenerRoom))
		{
			direct.Gain = std::max(direct.Gain, std::clamp(model.Diffraction.Transmission, 0.0f, 1.0f));
			direct.LowPass = Utils::FloorLowPass(direct.LowPass, model.Diffraction.LowPass);
		}
		if (sourceRoom == m_ListenerRoom)
			return direct;

		// The portal path: the shortest relaxed path ending at a portal of the source's room.
		const Portal* last = nullptr;
		double best = Utils::Unreached;
		for (const Portal& portal : m_Portals)
		{
			if (portal.Distance == Utils::Unreached || (portal.Rooms[0] != sourceRoom && portal.Rooms[1] != sourceRoom))
				continue;
			const double distance = portal.Distance + glm::distance(portal.Centre, point);
			if (distance < best)
			{
				best = distance;
				last = &portal;
			}
		}
		if (last == nullptr || !(static_cast<float>(last->Gain) > direct.Gain))
			return direct;

		const Portal& first = m_Portals[last->First];
		glm::dvec3 toward = first.Centre - listener;
		double length = std::sqrt(glm::dot(toward, toward));
		if (!(length > 0.0))
		{
			toward = point - listener;
			length = std::sqrt(glm::dot(toward, toward));
		}
		const glm::dvec3 heard = length > 0.0 ? listener + toward / length * best : listener;
		return AudioPropagation{ .Gain = static_cast<float>(last->Gain),
			.LowPass = 0.0f,
			.Distance = static_cast<float>(best),
			.Position = glm::vec3(heard),
			.Portal = first.Id,
			.Direct = false };
	}

	std::optional<std::array<UUID, 2>> FindAudioPortalRooms(ConstEntity portal)
	{
		ENGINE_CORE_ASSERT(portal.IsValid() && portal.HasComponent<AudioPortalComponent>(), "FindAudioPortalRooms: needs an entity with an AudioPortal");
		const Scene& scene = *portal.GetScene();
		const std::optional<Utils::PortalSides> sides =
			Utils::MakePortalSides(portal.GetComponent<AudioPortalComponent>(), Utils::GetPose(portal, AudioPoseRule::Simulation));
		if (!sides.has_value())
			return std::nullopt;
		std::vector<entt::entity> handles;
		scene.CollectCanonical<AudioRoomComponent>(handles);
		std::vector<Detail::AudioRoomBox> rooms;
		Utils::CollectRooms(scene, handles, AudioPoseRule::Simulation, rooms);
		std::array<UUID, 2> result{};
		for (size_t side = 0; side < result.size(); ++side)
		{
			const int32_t room = Utils::FindRoom(rooms, sides->Sides[side]);
			if (room >= 0)
				result[side] = rooms[static_cast<size_t>(room)].Entity;
		}
		return result;
	}

	Result<AudioPropagation> ComputeAudioPropagation(Scene& scene, const PhysicsSystem& physics, const AudioOcclusionModel& model,
		const AudioPropagationRequest& request)
	{
		// The W72.3 review's finding 1: the heard poses read the interpolation alpha and the previous poses, which the memo's
		// key does not follow, so a Heard request builds a graph of its own.
		if (request.Poses != AudioPoseRule::Simulation)
		{
			AudioPropagationGraph graph;
			graph.Build(scene, model, request.To, request.Poses);
			return graph.Compute(physics, request.From, request.IgnoredEntities);
		}
		entt::registry& registry = scene.GetRegistry();
		Utils::PropagationMemo* memo = registry.ctx().find<Utils::PropagationMemo>();
		if (memo == nullptr)
			memo = &registry.ctx().emplace<Utils::PropagationMemo>();
		// The Transform write count follows the physics' direct writes (the step's write-back, MoveKinematic, Teleport),
		// which move no revision.
		const bool current = memo->Built && memo->Tick == request.Tick && memo->Revision == scene.GetRevision()
			&& memo->StructureRevision == scene.GetStructureRevision() && memo->TransformWrites == scene.GetTransformWriteCount()
			&& memo->Model == model && memo->Listener == request.To;
		if (!current)
		{
			memo->Tick = request.Tick;
			memo->Revision = scene.GetRevision();
			memo->StructureRevision = scene.GetStructureRevision();
			memo->TransformWrites = scene.GetTransformWriteCount();
			memo->Model = model;
			memo->Listener = request.To;
			memo->Graph.Build(scene, memo->Model, request.To, AudioPoseRule::Simulation);
			memo->Built = true;
		}
		return memo->Graph.Compute(physics, request.From, request.IgnoredEntities);
	}

	float ComputeAudioAudibility(const AudioPropagation& propagation, const AudioSpatialization& spatialization)
	{
		const double minimum = spatialization.MinDistance;
		const double maximum = spatialization.MaxDistance;
		const double rolloff = spatialization.Rolloff;
		double law = 1.0;
		if (spatialization.Model != Attenuation::None && minimum < maximum)
		{
			const double distance = std::clamp(static_cast<double>(propagation.Distance), minimum, maximum);
			switch (spatialization.Model)
			{
				case Attenuation::Inverse:     law = minimum / (minimum + rolloff * (distance - minimum)); break;
				case Attenuation::Linear:      law = 1.0 - rolloff * (distance - minimum) / (maximum - minimum); break;
				case Attenuation::Exponential: law = DetMath::Pow(distance / minimum, -rolloff); break;
				case Attenuation::None:        break;
			}
		}
		const double audibility = static_cast<double>(propagation.Gain) * law;
		return std::isfinite(audibility) ? static_cast<float>(std::clamp(audibility, 0.0, 1.0)) : 0.0f;
	}

}
