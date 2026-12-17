#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Reflection/TypeList.h"
#include "Engine/Scene/Components/AnimatorComponent.h"
#include "Engine/Scene/Components/AnimatorIkComponent.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioOccluderComponent.h"
#include "Engine/Scene/Components/AudioOcclusionComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/AudioReverbZoneComponent.h"
#include "Engine/Scene/Components/AudioRoomComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/AudioSourceEffectsComponent.h"
#include "Engine/Scene/Components/BoneAttachmentComponent.h"
#include "Engine/Scene/Components/BoxCollider2DComponent.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/BuoyancyComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLayersComponent.h"
#include "Engine/Scene/Components/CameraLensComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/CapsuleColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/CircleCollider2DComponent.h"
#include "Engine/Scene/Components/ColliderSurfaceComponent.h"
#include "Engine/Scene/Components/ConeJointComponent.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/DistanceJointComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/FixedJointComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/GearJointComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/IrradianceVolumeComponent.h"
#include "Engine/Scene/Components/Light2DComponent.h"
#include "Engine/Scene/Components/MassPropertiesComponent.h"
#include "Engine/Scene/Components/MaterialParametersComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/NameComponent.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavModifierComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleLookComponent.h"
#include "Engine/Scene/Components/ParticleWorldComponent.h"
#include "Engine/Scene/Components/PathJointComponent.h"
#include "Engine/Scene/Components/PixelPerfectCameraComponent.h"
#include "Engine/Scene/Components/PlanarReflectionComponent.h"
#include "Engine/Scene/Components/PointJointComponent.h"
#include "Engine/Scene/Components/PointLightComponent.h"
#include "Engine/Scene/Components/PolygonCollider2DComponent.h"
#include "Engine/Scene/Components/PostProcessComponent.h"
#include "Engine/Scene/Components/PrefabInstanceComponent.h"
#include "Engine/Scene/Components/PrefabLinkComponent.h"
#include "Engine/Scene/Components/PulleyJointComponent.h"
#include "Engine/Scene/Components/RackAndPinionJointComponent.h"
#include "Engine/Scene/Components/ReflectionProbeComponent.h"
#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Components/RenderDistanceComponent.h"
#include "Engine/Scene/Components/RenderLayerComponent.h"
#include "Engine/Scene/Components/RigidBody2DComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RopeRendererComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SixDofJointComponent.h"
#include "Engine/Scene/Components/SkinnedMeshComponent.h"
#include "Engine/Scene/Components/SkyComponent.h"
#include "Engine/Scene/Components/SliderJointComponent.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/SpotLightComponent.h"
#include "Engine/Scene/Components/SpriteAnimatorComponent.h"
#include "Engine/Scene/Components/SpriteRendererComponent.h"
#include "Engine/Scene/Components/StaticComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/SwingTwistJointComponent.h"
#include "Engine/Scene/Components/TagsComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TextComponent.h"
#include "Engine/Scene/Components/TilemapColliderComponent.h"
#include "Engine/Scene/Components/TilemapRendererComponent.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UiButtonComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiImageComponent.h"
#include "Engine/Scene/Components/UiLayoutComponent.h"
#include "Engine/Scene/Components/UiLayoutElementComponent.h"
#include "Engine/Scene/Components/UiMaskComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Components/UiRotationComponent.h"
#include "Engine/Scene/Components/UiScrollViewComponent.h"
#include "Engine/Scene/Components/UiSliderComponent.h"
#include "Engine/Scene/Components/UiTextComponent.h"
#include "Engine/Scene/Components/UiTextInputComponent.h"
#include "Engine/Scene/Components/UiToggleComponent.h"
#include "Engine/Scene/Components/VehicleWheelComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WeatherComponent.h"
#include "Engine/Scene/Components/WheeledVehicleComponent.h"
#include "Engine/Scene/Components/WindComponent.h"

namespace Engine {

	class TypeRegistry;

	// The one list of reflected component types (Architecture §5.4), in registration order, which is the §5.3 table order
	// and the canonical order of components in files ("Components" and "ComponentVersions" keys, §6). Adding a component
	// means adding it here, in its category's registration file and to its category's position below; the registry suite
	// then tests it with no further code. Shared integration file: one owner per milestone (Roadmap rule 4).
	using BuiltinComponents = TypeList<
		// Core (Registration/CoreRegistration.cpp)
		// M50's SubScene follows Static (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3A; ADR 0060's phase 9
		// ledger, the components row).
		IDComponent, NameComponent, TagsComponent, RelationshipComponent, TransformComponent, PrefabInstanceComponent,
		PrefabLinkComponent, StaticComponent, SubSceneComponent,
		// Rendering (Registration/RenderingRegistration.cpp). M45's Sky follows the Environment
		// (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger, the components row). M52's
		// CameraTarget, CameraLayers and RenderLayer follow the Camera (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md
		// decision 3A; ADR 0060's phase-9 ledger, the components row). M60's CameraLens follows CameraLayers
		// (Docs/Decisions/0081-m60-photo-mode.md decision 3E; ADR 0060's phase 11 ledger, the components row).
		MeshRendererComponent, CameraComponent, CameraTargetComponent, CameraLayersComponent, CameraLensComponent, RenderLayerComponent,
		DirectionalLightComponent, PointLightComponent, SpotLightComponent, EnvironmentComponent, SkyComponent, PostProcessComponent,
		TextComponent,
		// Physics (Registration/PhysicsRegistration.cpp). M36's ColliderSurface follows CharacterController
		// (Docs/Decisions/0053-m36-contact-surfaces.md decision 1; ADR 0052's phase-6 ledger, the categories row), and M44's
		// MassProperties follows it (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3; ADR 0060's phase-8 ledger).
		RigidBodyComponent, BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, MeshColliderComponent,
		CharacterControllerComponent, ColliderSurfaceComponent, MassPropertiesComponent,
		// Audio (Registration/AudioRegistration.cpp). M56's AudioSourceEffects and AudioReverbZone follow AudioListener
		// (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3F; ADR 0060's phase 10 ledger). M72's AudioOccluder,
		// AudioRoom, AudioPortal and AudioOcclusion follow AudioReverbZone
		// (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3E; ADR 0091's phase 14 ledger).
		AudioSourceComponent, AudioListenerComponent, AudioSourceEffectsComponent, AudioReverbZoneComponent, AudioOccluderComponent,
		AudioRoomComponent, AudioPortalComponent, AudioOcclusionComponent,
		// Scripting (Registration/ScriptingRegistration.cpp)
		ScriptComponent,
		// Rendering2D (Registration/Rendering2DRegistration.cpp; M21, Docs/Decisions/0032-m21-contract.md decisions 3, 5, 6,
		// 20 and 24)
		SpriteRendererComponent, SpriteAnimatorComponent, PixelPerfectCameraComponent, Light2DComponent, TilemapRendererComponent,
		// Physics2D (Registration/Physics2DRegistration.cpp; M21, Docs/Decisions/0032-m21-contract.md decisions 9 and 25)
		RigidBody2DComponent, BoxCollider2DComponent, CircleCollider2DComponent, PolygonCollider2DComponent, TilemapColliderComponent,
		// Ui (Registration/UiRegistration.cpp; M22, Docs/Decisions/0033-m22-contract.md decision 2: phase 2's categories go
		// after Scripting in landing order, ADR 0028's phase-2 ledger, so after M21's; C22.2's widgets appended, decision 21;
		// C22.3's text input appended, decision 45). M52's UiRawImage follows the UiImage (ADR 0071 decision 3A; ADR 0060's
		// phase-9 ledger). M58's UiRotation and UiMask follow the UiRect (Docs/Decisions/0078-m58-ui-rotation-and-masks.md
		// decision 3A; ADR 0060's phase 10 ledger).
		UiCanvasComponent, UiRectComponent, UiRotationComponent, UiMaskComponent, UiImageComponent, UiRawImageComponent, UiTextComponent,
		UiLayoutComponent, UiLayoutElementComponent, UiButtonComponent, UiToggleComponent, UiSliderComponent, UiScrollViewComponent,
		UiTextInputComponent,
		// Animation (Registration/AnimationRegistration.cpp; M23, Docs/Decisions/0034-m23-contract.md decision 28). ADR 0028's
		// phase-2 ledger: a milestone's new components go in categories of their own after Scripting, appended in landing
		// order, so M23, the last lander, appended this category after M21's and M22's at its merge. M41's BoneAttachment
		// follows the SkinnedMesh (Docs/Decisions/0058-m41-bone-attachments.md decision 3; its ledger's BuiltinComponents row).
		// M57's AnimatorIk follows the BoneAttachment (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3C; ADR 0060's
		// phase 10 ledger, the components row).
		AnimatorComponent, SkinnedMeshComponent, BoneAttachmentComponent, AnimatorIkComponent,
		// Particles (Registration/ParticlesRegistration.cpp), Probes (Registration/ProbesRegistration.cpp) and Terrain
		// (Registration/TerrainRegistration.cpp; M26, Docs/Decisions/0037-m26-contract.md decision 4). ADR 0028's phase-3
		// ledger: M26's components go in categories of their own after Animation, in that order; M24 adds none. M33's
		// ParticleLook follows the ParticleEmitter in Particles (Docs/Decisions/0048-m33-particle-look.md decision 1; ADR 0042's
		// phase-5 ledger, the ParticleEmitter and categories rows). M42's PlanarReflection follows the ReflectionProbe in Probes
		// (Docs/Decisions/0059-m42-planar-reflections.md decision 3; its ledger's BuiltinComponents row). M49's Foliage follows the
		// TerrainCollider in Terrain (Docs/Decisions/0068-m49-scatter.md decision 3B; ADR 0060's phase 9 ledger, the components row).
		// M59's Trail follows the ParticleLook in Particles (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A; ADR 0060's
		// phase 11 ledger, the components row).
		// M61's ParticleWorld follows the ParticleLook (and M59's Trail) in Particles (Docs/Decisions/0082-m61-weather.md decision
		// 3A; ADR 0060's phase 11 ledger, the components row).
		ParticleEmitterComponent, ParticleLookComponent, TrailComponent, ParticleWorldComponent, IrradianceVolumeComponent, ReflectionProbeComponent, PlanarReflectionComponent,
		TerrainComponent, TerrainColliderComponent, FoliageComponent,
		// MaterialParameters (Registration/MaterialParametersRegistration.cpp; M31, Docs/Decisions/0046-m31-material-parameters.md
		// decision 1). ADR 0042's phase-5 ledger: phase 5's categories (M30's Navigation, M31's MaterialParameters, M32's Fog)
		// are appended after Terrain in landing order.
		MaterialParametersComponent,
		// Fog (Registration/FogRegistration.cpp; M32, Docs/Decisions/0047-m32-fog-ssr.md decision 2). ADR 0042's phase-5 ledger:
		// M30's Navigation, M31's MaterialParameters and M32's Fog categories go after Terrain, in landing order. M64's
		// VolumetricFog follows the Fog in Fog (Docs/Decisions/0086-m64-volumetric-light.md decision 3A; ADR 0060's phase 12 ledger).
		FogComponent, VolumetricFogComponent,
		// Navigation (Registration/NavigationRegistration.cpp; M30, Docs/Decisions/0045-m30-navigation.md decision 5). ADR 0042's
		// phase-5 ledger: phase 5's new categories go after Terrain in landing order (M30's Navigation, M31's
		// MaterialParameters, M32's Fog); M30 lands last, after batch 1's MaterialParameters and Fog. M51's NavLink
		// (Docs/Decisions/0070-m51-tiled-navigation.md decision 3D) after NavModifier (ADR 0060's phase 9 ledger). M62's NavAgent
		// and NavObstacle (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3A) after NavLink (ADR 0060's phase 11 ledger). M73's
		// NavPassage and NavAccess (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3A) after NavObstacle (ADR 0091's
		// phase 14 ledger).
		NavigationComponent, NavModifierComponent, NavLinkComponent, NavAgentComponent, NavObstacleComponent, NavPassageComponent, NavAccessComponent,
		// Joints (Registration/JointsRegistration.cpp; M37, Docs/Decisions/0054-m37-joints.md decision 1). ADR 0052's phase-6
		// ledger: a sixteenth category after Navigation, in landing order. M69's eight (Docs/Decisions/0093-m69-joints-ii.md
		// decision 3A) after FixedJoint (ADR 0091's phase 14 ledger).
		HingeJointComponent, SliderJointComponent, DistanceJointComponent, FixedJointComponent, PointJointComponent, SwingTwistJointComponent,
		ConeJointComponent, SixDofJointComponent, PathJointComponent, PulleyJointComponent, GearJointComponent, RackAndPinionJointComponent,
		// Vehicles (Registration/VehiclesRegistration.cpp; M44, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3). ADR
		// 0060's phase-8 ledger: a seventeenth category after Joints, the first of phase 8's four new categories.
		WheeledVehicleComponent, VehicleWheelComponent,
		// RenderDistance (Registration/RenderDistanceRegistration.cpp) and Wind (Registration/WindRegistration.cpp; M46,
		// Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decisions 3C and 3F). ADR 0060's phase-8 ledger: each in
		// a category of its own, appended after M44's Vehicles in train order (M47's Water follows).
		RenderDistanceComponent, WindComponent,
		// Water (Registration/WaterRegistration.cpp; M47, Docs/Decisions/0065-m47-water.md decision 3). Phase 8's ledger
		// (Docs/Decisions/0060-skerries-engine-program.md): the twentieth category, after M44's Vehicles and M46's
		// RenderDistance and Wind, in the train order.
		WaterComponent, BuoyancyComponent,
		// Decals (Registration/DecalsRegistration.cpp; M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3A). Phase 11's
		// ledger (Docs/Decisions/0060-skerries-engine-program.md): the twenty-first category, after M47's Water.
		DecalComponent, DecalSetComponent,
		// Weather (Registration/WeatherRegistration.cpp; M61, Docs/Decisions/0082-m61-weather.md decision 3A). Phase 11's ledger
		// (Docs/Decisions/0060-skerries-engine-program.md): the 22nd category, after M47's Water and M59's Decals.
		WeatherComponent,
		// Ropes (Registration/RopesRegistration.cpp; M70, Docs/Decisions/0094-m70-ropes.md decision 3A). Phase 14's ledger
		// (Docs/Decisions/0091-updraft-ninth-bell-engine-program.md): the 23rd category, after M61's Weather, the last in train
		// order.
		RopeComponent, RopeRendererComponent>;

	// The category registration functions, each registering its enums, structs and components in BuiltinComponents order
	// through RegisterComponent<T> (Scene/ComponentRegistration.h). Each is called exactly once per registry, in this
	// order, by RegisterBuiltinComponents.
	void RegisterCoreComponents(TypeRegistry& registry);
	void RegisterRenderingComponents(TypeRegistry& registry);
	void RegisterPhysicsComponents(TypeRegistry& registry);
	void RegisterAudioComponents(TypeRegistry& registry);
	void RegisterScriptingComponents(TypeRegistry& registry);
	// M21 (ADR 0028's phase-2 ledger: a milestone's new components go in categories of their own after Scripting).
	void RegisterRendering2DComponents(TypeRegistry& registry);
	void RegisterPhysics2DComponents(TypeRegistry& registry);
	// M22 (ADR 0028's phase-2 ledger: after M21's categories, in landing order).
	void RegisterUiComponents(TypeRegistry& registry);
	// M23 (Docs/Decisions/0034-m23-contract.md decision 28), after M21's and M22's categories.
	void RegisterAnimationComponents(TypeRegistry& registry);
	// M26 (Docs/Decisions/0037-m26-contract.md decision 4), after Animation, in ADR 0028's phase-3 ledger's order.
	void RegisterParticlesComponents(TypeRegistry& registry);
	void RegisterProbesComponents(TypeRegistry& registry);
	void RegisterTerrainComponents(TypeRegistry& registry);
	// M31 (Docs/Decisions/0046-m31-material-parameters.md decision 1), after Terrain, in ADR 0042's phase-5 ledger's landing
	// order.
	void RegisterMaterialParametersComponents(TypeRegistry& registry);
	// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 2), after Terrain, in ADR 0042's phase-5 ledger's landing order.
	void RegisterFogComponents(TypeRegistry& registry);
	// M30 (Docs/Decisions/0045-m30-navigation.md decision 5), after Terrain, in ADR 0042's phase-5 ledger's landing order.
	void RegisterNavigationComponents(TypeRegistry& registry);
	// M37 (Docs/Decisions/0054-m37-joints.md decision 1), after Navigation, in ADR 0052's phase-6 ledger's landing order.
	void RegisterJointsComponents(TypeRegistry& registry);
	// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3), after Joints, in ADR 0060's phase-8 ledger's order.
	void RegisterVehiclesComponents(TypeRegistry& registry);
	// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decisions 3C and 3F), after M44's Vehicles, in ADR
	// 0060's phase-8 ledger's train order.
	void RegisterRenderDistanceComponents(TypeRegistry& registry);
	void RegisterWindComponents(TypeRegistry& registry);
	// M47 (Docs/Decisions/0065-m47-water.md decision 3), in phase 8's ledger's train order.
	void RegisterWaterComponents(TypeRegistry& registry);
	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A), after M47's Water, in ADR 0060's phase 11 ledger's order.
	void RegisterDecalsComponents(TypeRegistry& registry);
	// M61 (Docs/Decisions/0082-m61-weather.md decision 3A), last, after M59's Decals in phase 11's ledger's train order.
	void RegisterWeatherComponents(TypeRegistry& registry);
	// M70 (Docs/Decisions/0094-m70-ropes.md decision 3A), last, after M61's Weather in phase 14's ledger's train order.
	void RegisterRopesComponents(TypeRegistry& registry);

	// Registers every built-in component (the twenty-three functions above, in order) into a registry that is not frozen yet, then
	// asserts that every BuiltinComponents type is registered and that the registration order equals the list order
	// (the startup check of §5.4). The caller adds its own types (project settings, automation structs) and then freezes
	// the registry.
	void RegisterBuiltinComponents(TypeRegistry& registry);

}
