#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Scene/Components/DecalComponent.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A): the bounds of a DecalSet's registered fields.
	inline constexpr uint32_t MaxDecalSetCapacity = 4096;
	inline constexpr float MaxDecalLifetime = 3600.0f; // seconds
	inline constexpr float MaxDecalFadeTime = 60.0f;   // seconds

	// Registry name "DecalSet", version 1, category Decals, after Decal (M59; Docs/Decisions/0080-m59-decals-and-trails.md
	// decisions 3A and 3B): many decals of one Material placed by script at run time (DecalSet:Place), for tyre tracks and
	// footprints: a ring of at most Capacity placements in world space, a placement past Capacity recycling the oldest. Each
	// placement draws as a Decal's box of its own position, rotation and size (Size by default), its opacity Opacity times its
	// own times its fades by its age on the world's clock (Time.GetTime): in over FadeInTime, out over the last FadeOutTime of
	// its Lifetime (0: forever), dead past Lifetime; while the ring is full its oldest RecycleFade share fades out by rank, so
	// the placement the next Place recycles is already invisible. The fades by angle and distance, SortOrder and the Affect
	// flags are a Decal's. The placements are runtime state (Components/DecalSetStateComponent.h: never serialized, hashed or
	// copied into play), made by the first Place, dropped with the component, at the Particles phase after its entity is
	// disabled, and with the entity; an edit scene holds none.
	struct DecalSetComponent
	{
		TypedAssetHandle<AssetType::Material> Material{}; // null: nothing drawn (RENDER_DECAL_INVALID)
		uint32_t Capacity = 256;                          // [1, MaxDecalSetCapacity]
		glm::vec3 Size{ 0.5f };                           // Place's default box, metres, each in [MinDecalSize, MaxDecalSize]
		float Opacity = 1.0f;                             // [0, 1]
		float Lifetime = 30.0f;                           // seconds, [0, MaxDecalLifetime]; 0: forever
		float FadeInTime = 0.0f;                          // seconds, [0, MaxDecalFadeTime]
		float FadeOutTime = 1.0f;                         // seconds, [0, MaxDecalFadeTime]
		float RecycleFade = 0.1f;                         // [0, 1]: the share of a full ring that fades out by rank
		float AngleFadeStart = 60.0f;
		float AngleFadeEnd = 80.0f;
		float FadeDistanceStart = 0.0f;
		float FadeDistanceEnd = 0.0f;
		int32_t SortOrder = 0;
		bool AffectBaseColor = true;
		bool AffectNormal = true;
		bool AffectRoughness = true;
		bool AffectEmissive = true;
	};

}
