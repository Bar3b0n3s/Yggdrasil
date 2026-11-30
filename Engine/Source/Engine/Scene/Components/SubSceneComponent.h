#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry enum "SubSceneMode" (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3A): what loads an
	// anchor's island.
	enum class SubSceneMode : uint8_t
	{
		Manual,  // SubScene:Load and SubScene:Unload, or LoadOnStart at the session's start
		Distance // Source coming within LoadDistance of Center, and going beyond UnloadDistance
	};

	// Registry enum "SubSceneState" (M50, decision 3A): where an anchor's island is, written by the engine only.
	enum class SubSceneState : uint8_t
	{
		Unloaded,  // no island under the anchor
		Preparing, // requested: placed at ActivationTick
		Loaded,    // placed under the anchor
		Unloading, // requested: destroyed at the next SubScenes phase
		Failed     // the last load failed (a null or unreadable scene, the entity cap); a new load retries
	};

	// The smallest and largest ActivationDelayTicks: at least one tick between a request and its placement, at most ten
	// minutes at 60 Hz.
	inline constexpr uint32_t MinSubSceneActivationDelayTicks = 1;
	inline constexpr uint32_t MaxSubSceneActivationDelayTicks = 36000;

	// Registry name "SubScene" (Architecture §5.3, §5.5 "Sub-scenes"; M50, decision 3A): an anchor of a world scene whose island,
	// another scene, a play session places into its one scene under the anchor (Scene/SubScenes.h): every island entity a
	// child or descendant of the anchor, with an id derived from the anchor's, at a world tick the simulation fixes, by script
	// (Manual), by the distance of a moving entity (Distance) or at the session's start (LoadOnStart), and destroyed again at
	// an unload. Islands are authored in world space under anchors with the identity transform; the anchor's transform moves
	// its island as a parent's does. Proxy is the island's far silhouette, which the engine disables while the island is
	// loaded. State and ActivationTick are read-only (FieldMeta::ReadOnly): written by the engine, serialized and hashed, so
	// the state hash covers what is loaded and what is pending.
	struct SubSceneComponent
	{
		TypedAssetHandle<AssetType::Scene> Scene{};
		SubSceneMode Mode = SubSceneMode::Manual;
		bool LoadOnStart = false;
		UUID Source{};                      // EntityRef: Distance's moving entity
		glm::vec3 Center = glm::vec3(0.0f); // anchor space: the point Distance measures to
		float LoadDistance = 500.0f;
		float UnloadDistance = 600.0f;
		uint32_t ActivationDelayTicks = 120;
		UUID Proxy{}; // EntityRef: the island's far silhouette, disabled while it is loaded
		SubSceneState State = SubSceneState::Unloaded;
		uint32_t ActivationTick = 0;
	};

}
