#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Random.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/ComponentRegistration.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

// The Terrain category (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 4; ADR 0028's phase-3 ledger: after
// Probes): the Terrain, a heightfield drawn with splatted layers, and the TerrainCollider, its static height field in the 3D
// physics world (the collision split from the drawing, as TilemapCollider is from TilemapRenderer). Registered by the
// contract; no scene of FeatureTest or of the audited projects holds them. M49's Foliage follows the TerrainCollider
// (Docs/Decisions/0068-m49-scatter.md decision 3B; ADR 0060's phase 9 ledger, the components row): a terrain's scatter.

namespace Engine {

	namespace Utils {

		// A terrain holds at most MaxTerrainLayers layers, one per splat map channel; M54: each layer's Surface is at most
		// MaxTerrainSurfaceNameBytes of valid UTF-8.
		static void ValidateTerrain(const TerrainComponent& terrain, ValidationContext& context)
		{
			if (terrain.Layers.size() > MaxTerrainLayers)
				context.Error("Layers", std::format("must hold at most {} layers, not {}", MaxTerrainLayers, terrain.Layers.size()));
			for (size_t index = 0; index < terrain.Layers.size(); ++index)
			{
				const std::string& surface = terrain.Layers[index].Surface;
				if (surface.size() > MaxTerrainSurfaceNameBytes)
					context.Error("Layers", std::format("layer {}'s Surface must hold at most {} bytes, not {}", index, MaxTerrainSurfaceNameBytes, surface.size()));
				else if (!IsValidUtf8(surface))
					context.Error("Layers", std::format("layer {}'s Surface must be valid UTF-8", index));
			}
		}

		static void MakeTerrainValid(TerrainComponent& terrain, Random& /*random*/)
		{
			if (terrain.Layers.size() > MaxTerrainLayers)
				terrain.Layers.resize(MaxTerrainLayers);
			for (TerrainLayer& layer : terrain.Layers)
			{
				if (layer.Surface.size() > MaxTerrainSurfaceNameBytes || !IsValidUtf8(layer.Surface))
					layer.Surface.clear();
			}
		}

		// The Terrain component from version 1 to 2 (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3A, the
		// owner's answer 6): writes "CastShadows": false, so a version 1 terrain casts no shadows until its game sets it, and
		// keeps every other member; Terrain 2's other fields read their defaults, so a migrated terrain draws and collides as
		// before. Errors: Validation (located within the component) for a component that is not an object.
		static Status MigrateTerrainV1(Json& component)
		{
			ENGINE_TRY(JsonReader(component).ExpectType(JsonType::Object));
			component["CastShadows"] = false;
			return {};
		}

		// M49: the largest slope bound, in degrees, and the sink's bound, in metres.
		constexpr double MaxFoliageSlope = 90.0;
		constexpr double MaxFoliageSink = 10.0;
		// M49: a collider's size bound, in metres, at the instance's scale 1.
		constexpr double MaxFoliageColliderSize = 1000.0;

		// A Foliage holds at most MaxFoliageLayers layers; each layer at most MaxTerrainLayers densities, each in [0, 1], and
		// each of its minimum bounds at most its maximum.
		static void ValidateFoliage(const FoliageComponent& foliage, ValidationContext& context)
		{
			if (foliage.Layers.size() > MaxFoliageLayers)
				context.Error("Layers", std::format("must hold at most {} layers, not {}", MaxFoliageLayers, foliage.Layers.size()));
			for (size_t index = 0; index < foliage.Layers.size(); ++index)
			{
				const FoliageLayer& layer = foliage.Layers[index];
				if (layer.LayerDensities.size() > MaxTerrainLayers)
				{
					context.Error("Layers", std::format("layer {} holds {} LayerDensities, more than the {} terrain layers", index, layer.LayerDensities.size(), MaxTerrainLayers));
				}
				for (size_t density = 0; density < layer.LayerDensities.size(); ++density)
				{
					const float value = layer.LayerDensities[density];
					if (!std::isfinite(value) || value < 0.0f || value > 1.0f)
						context.Error("Layers", std::format("layer {}'s LayerDensities[{}] is {}, outside [0, 1]", index, density, value));
				}
				if (layer.MinSlope > layer.MaxSlope)
					context.Error("Layers", std::format("layer {}'s MinSlope {} is above its MaxSlope {}", index, layer.MinSlope, layer.MaxSlope));
				if (layer.MinHeight > layer.MaxHeight)
					context.Error("Layers", std::format("layer {}'s MinHeight {} is above its MaxHeight {}", index, layer.MinHeight, layer.MaxHeight));
				if (layer.MinScale > layer.MaxScale)
					context.Error("Layers", std::format("layer {}'s MinScale {} is above its MaxScale {}", index, layer.MinScale, layer.MaxScale));
			}
		}

		static void MakeFoliageValid(FoliageComponent& foliage, Random& /*random*/)
		{
			if (foliage.Layers.size() > MaxFoliageLayers)
				foliage.Layers.resize(MaxFoliageLayers);
			for (FoliageLayer& layer : foliage.Layers)
			{
				if (layer.LayerDensities.size() > MaxTerrainLayers)
					layer.LayerDensities.resize(MaxTerrainLayers);
				for (float& density : layer.LayerDensities)
					density = std::isfinite(density) ? std::clamp(density, 0.0f, 1.0f) : 0.0f;
				if (layer.MinSlope > layer.MaxSlope)
					std::swap(layer.MinSlope, layer.MaxSlope);
				if (layer.MinHeight > layer.MaxHeight)
					std::swap(layer.MinHeight, layer.MaxHeight);
				if (layer.MinScale > layer.MaxScale)
					std::swap(layer.MinScale, layer.MaxScale);
			}
		}

	}

	void RegisterTerrainComponents(TypeRegistry& registry)
	{
		registry.Struct<TerrainLayer>("TerrainLayer", "One material layer of a Terrain, tiled over its surface where its splat map channel weighs it.")
			.Field("BaseColorMap", &TerrainLayer::BaseColorMap, "The layer's colour texture; null is white, so the layer is its Tint.")
			.Field("NormalMap", &TerrainLayer::NormalMap, "The layer's tangent-space normal map; null is flat.")
			.ColorField("Tint", &TerrainLayer::Tint, "The linear colour that multiplies the layer's base colour.", { .Min = 0.0, .Max = 1.0 })
			.Field("Tiling", &TerrainLayer::Tiling, "The metres one repeat of the layer's maps covers in the terrain's local XZ plane.",
				{ .Min = 0.001, .Max = 1000.0, .Unit = "m" })
			.Field("Roughness", &TerrainLayer::Roughness, "The layer's perceptual roughness.", { .Min = 0.0, .Max = 1.0 })
			.Field("Metallic", &TerrainLayer::Metallic, "The layer's metalness.", { .Min = 0.0, .Max = 1.0 })
			.Field("Triplanar", &TerrainLayer::Triplanar,
				"Whether the layer is drawn from the side on faces steeper than its Terrain's TriplanarSlope, so a cliff shows its maps unstretched; "
				"otherwise its maps are projected from above everywhere.")
			.Field("Surface", &TerrainLayer::Surface,
				"The layer's surface name (at most 64 bytes), which contacts, wheels and the character's ground report where the layer dominates a cell "
				"of a TerrainCollider; empty keeps the collider's surface there.")
			.Field("Friction", &TerrainLayer::Friction,
				"The friction coefficient of the cells the layer dominates, used only when Surface names the layer; a contact uses the geometric mean "
				"of its two sides' values.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxPhysicsFriction) })
			.Field("Restitution", &TerrainLayer::Restitution,
				"The bounciness of the cells the layer dominates, from 0 to 1, used only when Surface names the layer; a contact uses the larger of its "
				"two sides' values.",
				{ .Min = 0.0, .Max = 1.0 });

		RegisterComponent<TerrainComponent>(registry, "Terrain",
			"A heightfield laid out under the entity and drawn with up to eight material layers blended by two splat maps; sculpt, paint and cut "
			"holes in it with terrain.edit.")
			.Category("Terrain")
			.Version(2)
			.Migration(1, &Utils::MigrateTerrainV1)
			.Requires<TransformComponent>()
			.Field("Heightfield", &TerrainComponent::Heightfield,
				"The heightfield whose samples shape the terrain, its holes cut from what is drawn and what collides; null draws nothing.")
			.Field("Size", &TerrainComponent::Size, "The terrain's extent along its local X and Z axes from the entity's origin, in metres.",
				{ .Min = 0.01, .Max = static_cast<double>(MaxTerrainSize), .Unit = "m" })
			.Field("HeightScale", &TerrainComponent::HeightScale, "The height of the largest heightfield sample above the entity's origin, in metres.",
				{ .Min = 0.001, .Max = static_cast<double>(MaxTerrainSize), .Unit = "m" })
			.Field("Layers", &TerrainComponent::Layers,
				"At most eight material layers: the first four weighed by SplatMap's red, green, blue and alpha channels, the next four by "
				"SplatMap2's; empty draws one white layer.")
			.Field("SplatMap", &TerrainComponent::SplatMap,
				"The texture whose channels weigh the first four layers per point (a data texture, imported with Usage Linear and Compression None); "
				"null draws the first layer alone.")
			.Field("SplatMap2", &TerrainComponent::SplatMap2,
				"The texture whose channels weigh the fifth to eighth layers per point, a data texture of SplatMap's size (terrain.edit makes it at "
				"the first paint of one of them); null weighs them nothing.")
			.Field("ReceiveShadows", &TerrainComponent::ReceiveShadows, "Whether shadows fall on the terrain.")
			.Field("CastShadows", &TerrainComponent::CastShadows,
				"Whether the terrain casts shadows from its lights, within each light's ShadowDistance (a terrain made before version 2 casts none "
				"until set).")
			.Field("LodBias", &TerrainComponent::LodBias, "Scales the distances at which the terrain's chunks drop detail; above 1 keeps detail farther.",
				{ .Min = 0.25, .Max = 4.0 })
			.Field("ShadowLodOffset", &TerrainComponent::ShadowLodOffset,
				"How many levels of detail coarser than its view's level each chunk casts its shadow with, clamped to the coarsest level: fewer "
				"triangles for the shadow maps.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxTerrainShadowLodOffset) })
			.Field("TriplanarSlope", &TerrainComponent::TriplanarSlope,
				"The slope from level, in degrees, past which a Triplanar layer blends from its top projection to its side projections, which it "
				"takes alone 10 degrees steeper.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxTerrainTriplanarSlope), .Unit = "deg" })
			.Validate(&Utils::ValidateTerrain)
			.Generate(&Utils::MakeTerrainValid);

		RegisterComponent<TerrainColliderComponent>(registry, "TerrainCollider",
			"The entity's Terrain as a static height field in the physics world, colliding with exactly the surface that is drawn.")
			.Category("Terrain")
			.Version(1)
			.Requires<TerrainComponent>()
			.Field("Layer", &TerrainColliderComponent::Layer,
				"Physics layer name from project settings, of the terrain's own static body (unused when the terrain joins another body: a "
				"RigidBody on or above the entity, or a collider-only ancestor's).")
			.Field("Friction", &TerrainColliderComponent::Friction,
				"The friction coefficient of the terrain's own static body (unused when the terrain joins another body, as Layer, and replaced by "
				"a ColliderSurface on the entity); a contact uses the geometric mean of its two sides' values.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxPhysicsFriction) })
			.Field("Restitution", &TerrainColliderComponent::Restitution,
				"The bounciness of the terrain's own static body, from 0 to 1 (unused when the terrain joins another body, as Layer, and replaced "
				"by a ColliderSurface on the entity); a contact uses the larger of its two sides' values.",
				{ .Min = 0.0, .Max = 1.0 });

		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3B).
		registry.Enum<FoliageCollider>("FoliageCollider", "The static collider each instance of a foliage layer gives its Foliage's physics bodies.")
			.Entry(FoliageCollider::None, "None", "The layer collides with nothing.")
			.Entry(FoliageCollider::Capsule, "Capsule",
				"A capsule along the instance's up axis, ColliderRadius wide and ColliderHeight tall in all, centred at ColliderOffset: a trunk.")
			.Entry(FoliageCollider::Box, "Box", "A box of ColliderHalfExtents centred at ColliderOffset.")
			.Entry(FoliageCollider::Mesh, "Mesh", "The layer mesh's full-detail triangles, exactly as drawn at level 0: a rock.");
		registry.Struct<FoliageLayer>("FoliageLayer",
					"One layer of a Foliage: the mesh its instances draw, how far, their collider and the rules foliage.edit places them by.")
			.Field("Mesh", &FoliageLayer::Mesh, "The mesh every instance of the layer draws; null draws and collides nothing.")
			.Field("Materials", &FoliageLayer::Materials,
				"One material per submesh; an empty list or a null slot uses the mesh's default material for that submesh.")
			.Field("CastShadows", &FoliageLayer::CastShadows, "Whether the instances cast shadows.")
			.Field("ReceiveShadows", &FoliageLayer::ReceiveShadows, "Whether shadows fall on the instances.")
			.Field("CullDistance", &FoliageLayer::CullDistance,
				"Beyond this distance from a view's camera, in metres, an instance draws and casts nothing in that view, fading out across the last "
				"FadeWidth of it; 0 takes the mesh's own draw distance (its import setting), and 0 on both leaves only the camera's FarClip.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxMeshCullDistance), .Unit = "m" })
			.Field("LodBias", &FoliageLayer::LodBias,
				"Multiplies an instance's screen size before its mesh's level switches compare it: 2 keeps each finer level until half its switch size.",
				{ .Min = 0.01, .Max = 100.0 })
			.Field("ShadowLodOffset", &FoliageLayer::ShadowLodOffset,
				"How many levels coarser than its view's level an instance's shadow draws, clamped to the mesh's last level.", { .Min = 0.0, .Max = 4.0 })
			.Field("FadeWidth", &FoliageLayer::FadeWidth,
				"The band around each level switch, and before the cull distance, as a share of it, across which two levels cross-fade by dither (or "
				"the last fades out); 0 switches sharply.",
				{ .Min = 0.0, .Max = 0.5 })
			.Field("Collider", &FoliageLayer::Collider, "The static collider of each instance in the Foliage's physics bodies.")
			.Field("ColliderRadius", &FoliageLayer::ColliderRadius, "A Capsule collider's radius at the instance's scale 1, in metres.",
				{ .Min = static_cast<double>(MinColliderDimension), .Max = Utils::MaxFoliageColliderSize, .Unit = "m" })
			.Field("ColliderHeight", &FoliageLayer::ColliderHeight,
				"A Capsule collider's height in all, its hemispheres included, at the instance's scale 1, in metres; below twice the radius the "
				"capsule is a sphere.",
				{ .Min = static_cast<double>(MinColliderDimension), .Max = Utils::MaxFoliageColliderSize, .Unit = "m" })
			.Field("ColliderHalfExtents", &FoliageLayer::ColliderHalfExtents, "A Box collider's half extents at the instance's scale 1, in metres.",
				{ .Min = static_cast<double>(MinColliderDimension), .Max = Utils::MaxFoliageColliderSize, .Unit = "m" })
			.Field("ColliderOffset", &FoliageLayer::ColliderOffset,
				"The Capsule's or the Box's centre in the instance's frame at its scale 1, in metres (above its base along its up axis by default).",
				{ .Min = -Utils::MaxFoliageColliderSize, .Max = Utils::MaxFoliageColliderSize, .Unit = "m" })
			.Field("Spacing", &FoliageLayer::Spacing,
				"foliage.edit's Fill and Paint: the step of the jittered grid candidates are placed on, in metres; at most one instance a grid cell.",
				{ .Min = 0.05, .Max = 100.0, .Unit = "m" })
			.Field("LayerDensities", &FoliageLayer::LayerDensities,
				"foliage.edit's Fill and Paint: per terrain layer (at most eight), the share of grid cells that grow an instance where that layer covers "
				"the terrain, each from 0 to 1; a missing entry is 0, and the terrain's splat maps weigh the entries.")
			.Field("MinSlope", &FoliageLayer::MinSlope, "foliage.edit's Fill and Paint: the gentlest slope an instance grows on, in degrees from level.",
				{ .Min = 0.0, .Max = Utils::MaxFoliageSlope, .Unit = "deg" })
			.Field("MaxSlope", &FoliageLayer::MaxSlope, "foliage.edit's Fill and Paint: the steepest slope an instance grows on, in degrees from level.",
				{ .Min = 0.0, .Max = Utils::MaxFoliageSlope, .Unit = "deg" })
			.Field("MinHeight", &FoliageLayer::MinHeight,
				"foliage.edit's Fill and Paint: the lowest surface an instance grows on, in metres above the terrain's origin.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxTerrainSize), .Unit = "m" })
			.Field("MaxHeight", &FoliageLayer::MaxHeight,
				"foliage.edit's Fill and Paint: the highest surface an instance grows on, in metres above the terrain's origin.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxTerrainSize), .Unit = "m" })
			.Field("MinScale", &FoliageLayer::MinScale, "foliage.edit's Fill, Paint and Place: the smallest uniform scale an instance takes.",
				{ .Min = 0.001, .Max = static_cast<double>(MaxFoliageScale) })
			.Field("MaxScale", &FoliageLayer::MaxScale, "foliage.edit's Fill, Paint and Place: the largest uniform scale an instance takes.",
				{ .Min = 0.001, .Max = static_cast<double>(MaxFoliageScale) })
			.Field("RandomYaw", &FoliageLayer::RandomYaw, "foliage.edit's Fill, Paint and Place: whether each instance takes a seeded turn about its up axis.")
			.Field("AlignToNormal", &FoliageLayer::AlignToNormal,
				"foliage.edit's Fill, Paint, Place and Snap: how far an instance's up axis leans from the terrain's up towards the surface's normal, "
				"from 0 (upright) to 1.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("SinkDepth", &FoliageLayer::SinkDepth, "foliage.edit: how deep an instance's base sits below the surface, in metres (negative lifts it).",
				{ .Min = -Utils::MaxFoliageSink, .Max = Utils::MaxFoliageSink, .Unit = "m" })
			.Field("Seed", &FoliageLayer::Seed, "foliage.edit's Fill, Paint and Place: the seed of the layer's jitter, keep test, yaw, scale and tilt.");

		RegisterComponent<FoliageComponent>(registry, "Foliage",
			"A terrain's scatter: instances of a few meshes placed by foliage.edit, drawn instanced and culled by cell without an entity each, with "
			"optional static colliders.")
			.Category("Terrain")
			.Version(1)
			.Requires<TerrainComponent>()
			.Field("Instances", &FoliageComponent::Instances,
				"The .foliage asset holding where each layer's instances stand, in the terrain's local space; null draws and collides nothing "
				"(foliage.edit makes one at the first edit).")
			.Field("Layers", &FoliageComponent::Layers,
				"At most sixteen layers; layer k draws and collides the instances' layer k, so reordering or removing layers reassigns or drops their "
				"instances.")
			.Field("CollisionLayer", &FoliageComponent::CollisionLayer, "Physics layer name from project settings, of every foliage body of the entity.")
			.Field("Friction", &FoliageComponent::Friction,
				"The friction coefficient of every foliage body of the entity; a contact uses the geometric mean of its two sides' values.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxPhysicsFriction) })
			.Field("Restitution", &FoliageComponent::Restitution,
				"The bounciness of every foliage body of the entity, from 0 to 1; a contact uses the larger of its two sides' values.", { .Min = 0.0, .Max = 1.0 })
			.Validate(&Utils::ValidateFoliage)
			.Generate(&Utils::MakeFoliageValid);
	}

}
