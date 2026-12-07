#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A): the bounds of a Decal's and a DecalSet's registered fields.
	inline constexpr float MinDecalSize = 0.01f;             // metres, each axis of a box
	inline constexpr float MaxDecalSize = 1000.0f;           // metres
	inline constexpr float MaxDecalFadeDistance = 100000.0f; // metres
	inline constexpr int32_t MaxDecalSortOrder = 1000;       // either sign

	// Registry name "Decal", version 1, category Decals (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3A): projects
	// its Material onto the meshes and terrains inside a box. The box is centred on the entity, Size.x and Size.z across the
	// surface and Size.y the projection depth along the entity's -Y, each scaled by the entity's rendered world matrix. A surface
	// inside the box takes the material's base colour and alpha, normal, roughness and metallic, and emission, each where its
	// Affect flag is set, faded by the angle between the surface's geometric normal and the projection's reverse (+Y), from
	// AngleFadeStart to AngleFadeEnd degrees, and by the camera's distance, from FadeDistanceStart to FadeDistanceEnd metres (0
	// and 0: no distance fade), times Opacity. Decals blend in SortOrder, then entity, then placement order. A receiver whose
	// entity or an ancestor holds the tag "NoDecals" takes none (Renderer/RenderSnapshot.h, ReceiveDecals), nor do Blend
	// materials, the water, 2D items, particles, mirror views and probe captures. Drawn in edit scenes and in play;
	// presentation only (a frame-phase write of a field reaches the state hash as any component's data does).
	struct DecalComponent
	{
		TypedAssetHandle<AssetType::Material> Material{}; // null: nothing drawn (RENDER_DECAL_INVALID)
		glm::vec3 Size{ 1.0f };                           // metres, each in [MinDecalSize, MaxDecalSize]
		float Opacity = 1.0f;                             // [0, 1]
		float AngleFadeStart = 60.0f;                     // degrees, [0, 90], <= AngleFadeEnd
		float AngleFadeEnd = 80.0f;                       // degrees, [0, 90]
		float FadeDistanceStart = 0.0f;                   // metres, [0, MaxDecalFadeDistance], <= FadeDistanceEnd
		float FadeDistanceEnd = 0.0f;                     // metres; 0 (with Start 0): no distance fade
		int32_t SortOrder = 0;                            // [-MaxDecalSortOrder, MaxDecalSortOrder]; higher blends later
		bool AffectBaseColor = true;
		bool AffectNormal = true;
		bool AffectRoughness = true; // roughness and metallic
		bool AffectEmissive = true;
	};

}
