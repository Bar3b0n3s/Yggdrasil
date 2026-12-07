#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace Engine {

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A): the bounds of a Trail's registered fields.
	inline constexpr float MinTrailLifetime = 0.01f; // seconds
	inline constexpr float MaxTrailLifetime = 60.0f;
	inline constexpr float MaxTrailInterval = 100.0f; // metres or seconds
	inline constexpr uint32_t MinTrailPoints = 2;
	inline constexpr uint32_t MaxTrailPoints = 1024;
	inline constexpr float MinTrailWidth = 0.001f; // metres
	inline constexpr float MaxTrailWidth = 100.0f;
	inline constexpr float MaxTrailIntensity = 100.0f;
	inline constexpr float MinTrailTileLength = 0.01f; // metres
	inline constexpr float MaxTrailTileLength = 100.0f;

	// Registry enum "TrailSpacing": when a Trail records a new point.
	enum class TrailSpacing : uint8_t
	{
		Distance, // once its entity is Interval metres from the last point
		Time      // Interval seconds after the last point
	};

	// Registry enum "TrailCurveAxis": what a Trail's width and colour keys' Time measures.
	enum class TrailCurveAxis : uint8_t
	{
		Age,   // a point's age over the trail's Lifetime, 0 new, 1 dying
		Length // a point's distance from the head over the trail's length, 0 the head, 1 the tail
	};

	// Registry enum "TrailTextureMode": how a Trail's texture runs along it.
	enum class TrailTextureMode : uint8_t
	{
		Stretch, // once over the whole trail, head to tail
		Tile     // repeating every TileLength metres from the head
	};

	// Registry enum "TrailAlignment": how a Trail's ribbon is laid.
	enum class TrailAlignment : uint8_t
	{
		Camera, // each segment's width across the view direction, facing the camera
		Surface // each segment's width across SurfaceNormal, lying flat on that plane (a wake on water)
	};

	// Registry name "Trail", version 1, category Particles, after ParticleLook (M59; Docs/Decisions/0080-m59-decals-and-trails.md
	// decisions 3A, 3C and 3G): a ribbon behind its entity. The Particles frame phase records the entity's world positions
	// (Scene/TrailSystem.h): a point every Interval metres (Distance) or seconds (Time), or every tick at 0, while Emitting, at
	// most MaxPoints, each dropped once older than Lifetime. The Particles pass draws it after every emitter's particles, unlit
	// and fogged, as one quad a segment from the head (the entity's rendered position) to the oldest point: Width times the
	// WidthKeys' factor wide, Color times the ColorKeys' colour (RGB times Intensity), the keys' Time a point's age over
	// Lifetime or its distance from the head over the trail's length (CurveAxis), facing the camera or flat across
	// SurfaceNormal, Texture (white when null) stretched over the trail or tiled every TileLength metres, blended as Blend says.
	// Presentation only: its points are runtime state (Components/TrailStateComponent.h: never serialized or hashed), the
	// component's fields scene data like any other's.
	struct TrailComponent
	{
		bool Emitting = true;
		float Lifetime = 1.0f; // seconds, [MinTrailLifetime, MaxTrailLifetime]
		TrailSpacing Spacing = TrailSpacing::Distance;
		float Interval = 0.25f;                    // metres (Distance) or seconds (Time), [0, MaxTrailInterval]; 0: a point every tick
		uint32_t MaxPoints = 256;                  // [MinTrailPoints, MaxTrailPoints]
		float Width = 0.5f;                        // metres, [MinTrailWidth, MaxTrailWidth]
		std::vector<ParticleSizeKey> WidthKeys{};  // at most MaxParticleCurveKeys, Times in [0, 1] ascending; factors of Width
		glm::vec4 Color = glm::vec4(1.0f);         // linear RGB, straight alpha
		std::vector<ParticleColorKey> ColorKeys{}; // at most MaxParticleCurveKeys, Times in [0, 1] ascending; multiply Color
		TrailCurveAxis CurveAxis = TrailCurveAxis::Age;
		float Intensity = 1.0f;                         // [0, MaxTrailIntensity], multiplies the RGB
		TypedAssetHandle<AssetType::Texture> Texture{}; // null: white
		TrailTextureMode TextureMode = TrailTextureMode::Stretch;
		float TileLength = 1.0f; // metres, [MinTrailTileLength, MaxTrailTileLength]
		TrailAlignment Alignment = TrailAlignment::Camera;
		glm::vec3 SurfaceNormal{ 0.0f, 1.0f, 0.0f }; // world space, not zero (Surface)
		ParticleBlend Blend = ParticleBlend::Alpha;
	};

}
