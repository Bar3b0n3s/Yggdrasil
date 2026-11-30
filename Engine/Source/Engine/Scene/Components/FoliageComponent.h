#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace Engine {

	// Registry enum "FoliageCollider" (M49, Docs/Decisions/0068-m49-scatter.md decision 3B): the static collider each instance
	// of a foliage layer gives its Foliage's physics bodies (Scene/PhysicsSystemFoliage.cpp).
	enum class FoliageCollider : uint8_t
	{
		None,    // the layer collides with nothing
		Capsule, // a capsule along the instance's local Y: ColliderRadius, ColliderHeight in all, centred at ColliderOffset
		Box,     // a box of ColliderHalfExtents centred at ColliderOffset
		Mesh     // the layer mesh's level 0 triangles (static, so a non-convex mesh is valid)
	};

	// Registry struct "FoliageLayer" (M49, decision 3B): one layer of a Foliage, which draws and collides the instances of the
	// Foliage's Instances asset's layer of the same position, and which foliage.edit places by its rules.
	//   - The look: Mesh (null: the layer draws and collides nothing; FOLIAGE_INVALID when it holds instances) and Materials (one
	//     per submesh, an empty list or a null slot taking the mesh's default), as a MeshRenderer's, and CastShadows and
	//     ReceiveShadows.
	//   - The distance: RenderDistance's four fields with their ranges (Scene/Components/RenderDistanceComponent.h), per
	//     instance and view; CullDistance 0 takes the mesh's own draw distance (GltfImporter's CullDistance setting), and 0 on
	//     both leaves only the camera's FarClip.
	//   - The collider: every size scales with the instance's Scale, and the shape turns with its Rotation.
	//   - The placement rules, read only by foliage.edit's Fill, Paint and Snap (EditorCore/Foliage/FoliagePlacement.h):
	//     candidates on a jittered grid of Spacing metres in the terrain's local XZ plane, at most one a grid cell, kept by the
	//     density the terrain's splat map gives (the sum of each terrain layer's weight times its LayerDensities entry, missing
	//     entries 0), within the slope and height bounds, with a seeded yaw, scale and tilt, sunk SinkDepth below the surface.
	struct FoliageLayer
	{
		TypedAssetHandle<AssetType::Mesh> Mesh{};
		std::vector<TypedAssetHandle<AssetType::Material>> Materials{};
		bool CastShadows = true;
		bool ReceiveShadows = true;
		float CullDistance = 0.0f;    // m, [0, 100000]; 0 takes the mesh's
		float LodBias = 1.0f;         // [0.01, 100]
		uint32_t ShadowLodOffset = 1; // [0, 4]
		float FadeWidth = 0.1f;       // [0, 0.5]
		FoliageCollider Collider = FoliageCollider::None;
		float ColliderRadius = 0.25f;                 // m, Capsule
		float ColliderHeight = 2.0f;                  // m, Capsule, the capsule's total height (its hemispheres included)
		glm::vec3 ColliderHalfExtents{ 0.5f };        // m, Box
		glm::vec3 ColliderOffset{ 0.0f, 1.0f, 0.0f }; // m, the shape's centre in the instance's frame (above its base)
		float Spacing = 2.0f;                         // m, [0.05, 100], the jitter grid's step
		std::vector<float> LayerDensities{ 1.0f };    // per terrain layer, [0, 1]; at most MaxTerrainLayers entries
		float MinSlope = 0.0f;                        // degrees from level, [0, 90]
		float MaxSlope = 90.0f;                       // degrees, [MinSlope, 90]
		float MinHeight = 0.0f;                       // m above the terrain's origin, [0, MaxTerrainSize]
		float MaxHeight = 100000.0f;                  // m, [MinHeight, MaxTerrainSize]
		float MinScale = 1.0f;                        // [0.001, MaxFoliageScale]
		float MaxScale = 1.0f;                        // [MinScale, MaxFoliageScale]
		bool RandomYaw = true;                        // a seeded turn about the local up axis
		float AlignToNormal = 0.0f;                   // [0, 1]: 0 upright, 1 along the surface's normal
		float SinkDepth = 0.0f;                       // m, [-10, 10], below the surface
		uint32_t Seed = 0;
	};

	// Registry name "Foliage", version 1, category Terrain after TerrainCollider (M49, Docs/Decisions/0068-m49-scatter.md
	// decision 3B; Architecture §5.3, §6.14, §8.3 "Scatter", §9.13): a terrain's scatter of instanced meshes, drawn and
	// collided without an entity each. Requires Terrain (COMPONENT_MISSING_REQUIREMENT without one).
	//   - Instances (a .foliage asset, Asset/FoliageData.h): where each layer's instances stand, in the terrain's local space,
	//     so they move with the entity's transform; null draws and collides nothing. foliage.edit (and the editor's foliage
	//     brush and the inspector's Fill and Clear) rewrites it, making and assigning one at a Foliage's first edit.
	//   - Layers (at most MaxFoliageLayers): layer k draws and collides the asset's layer k, identified by position, as a
	//     tilemap's palette is: reordering or removing layers reassigns or drops their instances (FOLIAGE_INVALID names an
	//     asset layer the component does not define).
	//   - The drawing: every instance through the render static set (Renderer/RenderFoliage.h), culled by 32 m cell and by
	//     instance, with its mesh's levels, fades and wind, in every mesh view; picking one selects the Foliage's entity.
	//   - The physics: one static compound body per 32 m cell holding a layer's colliders, at the entity's world pose, on
	//     CollisionLayer with Friction and Restitution (TerrainCollider's precedent); a hit, a contact or a character's ground on
	//     one names the Foliage's entity. The navigation bake reads the colliders as obstacles.
	// No run-time edits: placement is edit-time only (a kept limit, Backlog §6).
	struct FoliageComponent
	{
		TypedAssetHandle<AssetType::Foliage> Instances{};
		std::vector<FoliageLayer> Layers{};
		std::string CollisionLayer = "Default"; // a project physics layer (PhysicsSettings.Layers)
		float Friction = 0.5f;                  // [0, MaxPhysicsFriction], as RigidBody's
		float Restitution = 0.0f;               // [0, 1]
	};

}
