#include "EnginePCH.h"
#include "Engine/Scene/AudioOcclusionValidation.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Scene/AudioPropagation.h"
#include "Engine/Scene/Components/AudioOccluderComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <format>
#include <set>
#include <string>
#include <tuple>

namespace Engine {

	std::vector<AudioOcclusionSceneIssue> FindAudioOcclusionSceneIssues(const Scene& scene, const PhysicsLayerTable& layers)
	{
		std::vector<AudioOcclusionSceneIssue> issues;
		std::vector<entt::entity> handles;

		scene.CollectCanonical<AudioPortalComponent>(handles);
		for (const entt::entity handle : handles)
		{
			const ConstEntity entity(handle, &scene);
			if (entity.HasComponent<HierarchyDisabledTag>())
				continue;
			const std::optional<std::array<UUID, 2>> rooms = FindAudioPortalRooms(entity);
			if (rooms.has_value() && (*rooms)[0] != (*rooms)[1])
				continue;
			const bool outside = rooms.has_value() && !(*rooms)[0].IsValid();
			AudioOcclusionSceneIssue issue{ .Code = std::string(AudioPortalOneRoomCode), .Entity = entity.GetUUID(), .Component = "AudioPortal", .Field = "HalfExtents" };
			if (!rooms.has_value())
			{
				issue.Message = std::format("the AudioPortal of '{}' has no depth along its Z (a zero scale or HalfExtents.z), so it joins no rooms and never "
											"carries sound",
					scene.GetEntityPath(entity));
			}
			else if (outside)
			{
				issue.Message = std::format("both sides of the AudioPortal of '{}' lie outside every AudioRoom, so it joins nothing and never carries sound",
					scene.GetEntityPath(entity));
			}
			else
			{
				const ConstEntity room = scene.FindEntityByID((*rooms)[0]);
				issue.Message = std::format("both sides of the AudioPortal of '{}' lie in the AudioRoom '{}', so it joins nothing and never carries sound",
					scene.GetEntityPath(entity), room.IsValid() ? scene.GetEntityPath(room) : std::string("?"));
			}
			issue.Hint = "place the portal in the doorway between two rooms with its Z through the wall, its HalfExtents.z about half the wall's "
						 "thickness, or shrink the room boxes so each side of the doorway lies in its own";
			issues.push_back(std::move(issue));
		}

		// PHYSICS_SURFACE_UNUSED's rule: the entities whose solid colliders a creatable, non-sensor body holds, and those
		// bodies' entities.
		std::set<UUID> used;
		for (const PhysicsBodyPlan& plan : ComposePhysicsBodies(scene, layers).Bodies)
		{
			if (!plan.IsCreatable || plan.IsSensor)
				continue;
			for (const PhysicsColliderPlan& collider : plan.Colliders)
			{
				if (collider.IsTrigger)
					continue;
				used.insert(collider.Entity);
				used.insert(plan.Owner);
			}
		}
		// A Foliage's instance bodies (M49), which the session makes per cell and ComposePhysicsBodies never plans, name its
		// entity as both collider and body, so the occlusion model reads the Foliage's AudioOccluder (the W72.2 review's finding 2).
		std::vector<entt::entity> foliages;
		scene.CollectCanonical<FoliageComponent>(foliages);
		for (const entt::entity handle : foliages)
			used.insert(ConstEntity(handle, &scene).GetUUID());
		scene.CollectCanonical<AudioOccluderComponent>(handles);
		for (const entt::entity handle : handles)
		{
			const ConstEntity entity(handle, &scene);
			if (entity.HasComponent<HierarchyDisabledTag>() || used.contains(entity.GetUUID()))
				continue;
			issues.push_back(AudioOcclusionSceneIssue{ .Code = std::string(AudioOccluderNoColliderCode),
				.Entity = entity.GetUUID(),
				.Component = "AudioOccluder",
				.Message = std::format("the AudioOccluder of '{}' names no collider: the entity holds no solid collider of a body the scene creates, "
									   "is no such body's entity and holds no Foliage, so no sound is muffled by it",
					scene.GetEntityPath(entity)),
				.Hint = "put the AudioOccluder on the wall's collider entity, on its body's entity (a RigidBody, or a static collider) or on a "
						"Foliage's entity, or give its entity a solid collider" });
		}

		std::sort(issues.begin(), issues.end(), [](const AudioOcclusionSceneIssue& a, const AudioOcclusionSceneIssue& b)
		{
			return std::tie(a.Code, a.Entity) < std::tie(b.Code, b.Entity);
		});
		return issues;
	}

	std::vector<AudioOcclusionLayerIssue> FindAudioOcclusionUnknownLayers(const std::vector<std::string>& physicsLayers,
		const std::vector<std::string>& occlusionLayers, const std::vector<std::string>& layerMaterialNames)
	{
		const auto unknown = [&physicsLayers](const std::string& name)
		{
			return std::find(physicsLayers.begin(), physicsLayers.end(), name) == physicsLayers.end();
		};
		std::vector<AudioOcclusionLayerIssue> issues;
		for (size_t index = 0; index < occlusionLayers.size(); ++index)
		{
			if (unknown(occlusionLayers[index]))
				issues.push_back(AudioOcclusionLayerIssue{ .Name = occlusionLayers[index],
					.Field = std::format("Audio.Occlusion.Layers[{}]", index),
					.Pointer = JsonReader::AppendPointer("/Audio/Occlusion/Layers", index) });
		}
		for (const std::string& name : layerMaterialNames)
		{
			if (unknown(name))
				issues.push_back(AudioOcclusionLayerIssue{ .Name = name,
					.Field = std::format("Audio.Occlusion.LayerMaterials.{}", name),
					.Pointer = JsonReader::AppendPointer("/Audio/Occlusion/LayerMaterials", name) });
		}
		return issues;
	}

}
