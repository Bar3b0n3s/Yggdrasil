#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <memory_resource>
#include <optional>
#include <string>
#include <vector>

// Render extraction (Architecture §5.2, §5.7 frame phase step 4, §8.2): builds the plain RenderSnapshot of one view from a
// scene, so the renderer never sees the ECS. The play session extracts its game view at the end of every frame phase
// (PlaySession, Session/PlaySession.h); screenshots extract their view afresh for the call (§8.13), through
// PlaySession::ExtractView for the play scene, which brings its transforms up to date first; the editor's viewport (M10)
// extracts its scene view every frame.
//
// Render interpolation (§5.2). In a runtime scene (SceneSpecification::Runtime) an entity renders between its
// PreviousWorldTransform and its WorldTransform at Alpha: the translation lerped; when both matrices decompose
// (TransformSystem::DecomposeMatrix) the rotation slerped (shortest arc) and the scale lerped, otherwise (a degenerate
// scale) the current matrix's rotation and scale. It renders at its WorldTransform instead (no interpolation) when:
//   - it or an ancestor has InterpolationResetTag (written in the frame phase, created or enabled since the last step,
//     teleported; the play session sets the tag, PlaySession.h);
//   - it has no PreviousWorldTransformComponent yet (created after the last interpolation snapshot);
//   - the scene is an edit scene.
// Entities without a WorldTransformComponent (none was computed yet) render at TransformSystem::ComputeWorldMatrix.
// This is the rule of TransformSystem::GetRenderPosition and GetRenderRotation (scripts' Transform.RenderPosition and
// RenderRotation, §11.5): the same start pose, the same tags, the same fallback for a previous pose that does not
// decompose. They interpolate towards the freshly computed world pose where extraction reads the cached
// WorldTransformComponent; the two are equal wherever a play session extracts, because FrameTransformUpdate and
// PlaySession::ExtractView run TransformSystem::Update first, so a follow camera placed from RenderPosition (M13) and the
// rendered image agree.
//
// Attached subtrees (M41, Docs/Decisions/0058-m41-bone-attachments.md decision R; Scene/BoneAttachments.h). At an Alpha
// below 1, an entity at or below an entity the last attaching pass attached (it holds BoneAttachmentStateComponent and its
// recorded Animator's entity A is still its ancestor; the nearest such entity counts) renders at A's rendered world matrix
// (this rule again, so a rider on a mount works) times its current pose relative to A (ComputeAttachedRelativeMatrix, the
// product of the local matrices below A), whatever reset tags lie below A: the skinned palette's rule, so a held object
// stays in the hand between ticks. At Alpha 1 it renders at its current pose, as every entity does. FindAttachedRenderAnimator
// finds A; a scene without any BoneAttachmentStateComponent takes the rule above unchanged (one view emptiness check).
// TransformSystem::GetRenderPosition and GetRenderRotation follow it too.
//
// Skinned items (M23, Docs/Decisions/0034-m23-contract.md decision 27): a SkinnedMesh's item carries its driving Animator's
// palette (the runtime AnimationPoseComponent's skin matrices taken into the item's space at the rendered poses) and its
// morph weights, the pose's channel for the entity's path overriding the component's (RenderSnapshot.h's MeshDrawItem).
//
// Particles (M26, Docs/Decisions/0037-m26-contract.md decision 7): every effectively enabled ParticleEmitter whose entity
// holds its runtime ParticleStateComponent (a play scene's, from its first Particles phase on; edit scenes hold none, so
// their views draw no particles) gives one ParticleEmitterItem, even without a live particle, and its live particles in
// emission order: each at Alpha between its PreviousPosition and its Position (Position at Alpha 1), through the emitter's
// rendered world matrix for a Local emitter, its size its StartSize times SizeOverLife and its colour ColorOverLife at its
// age over its lifetime (ParticleSimulation.h's EvaluateParticleSize and EvaluateParticleColor). M33
// (Docs/Decisions/0048-m33-particle-look.md decision 3): each particle also takes its angle at Alpha between its last two
// steps', its world velocity (a Local emitter's through its rendered world matrix), its flipbook phase and its serial, and,
// with the entity's ParticleLook, its colour's RGB times the look's Intensity; the item takes the look's flipbook range,
// alignment, stretch and soft distance, and a Flat look's plane from the emitter's rendered world matrix (an emitter without
// a look takes ParticleEmitterItem's defaults, which draw as M26 did).
//
// Planar reflections (M42, Docs/Decisions/0059-m42-planar-reflections.md decision 3): an effectively enabled entity that
// holds a PlanarReflection and a MeshRenderer that is Visible with a mesh gives one PlanarReflectionItem, in canonical
// order, in every view (an edit scene's included), at the rendered world matrix its mesh item draws at, so the reflection
// follows the glass between ticks; without a drawn mesh the component gives none (RENDER_REFLECTION_INVALID,
// Scene/PlanarReflectionValidation.h). M47's opt-in: on an entity whose Water is drawn, the component gives the water's base
// plane instead (its rendered translation, Normal (0, 1, 0), Offset 0), whatever the entity's meshes, which the renderer
// never takes for its glass.
//
// Waters (M47, Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger): every effectively enabled Water but an Ocean
// after the scene's first gives one WaterItem, in canonical order, in every view (an edit scene's included), at its rendered
// world matrix, so a tide written in the fixed step moves smoothly; its waves are resolved as the queries resolve them
// (Scene/WaterQueries.h's ResolveWater, Physics/WaterWaves.h), with their phases at request.SimulationTime (0 in an edit view,
// so an edit scene shows the waves at time 0), and its detail drift at that time wrapped by its DetailScale.
//
// Foliage (M49, Docs/Decisions/0068-m49-scatter.md decision 3E; phase 9's ledger): every effectively enabled Foliage with
// Instances gives one FoliageItem, in canonical order, in every view (an edit scene's included), at its entity's rendered
// world matrix, with its layers' look and distance as they are; extraction never reads the instances, which the renderer
// expands into static cells (Renderer/RenderFoliage.h). The pass runs after the Wind, over the Foliage components alone, so a
// scene without one extracts exactly as before.
//
// Static scenery (M43, Docs/Decisions/0061-m43-static-scenery.md decision 3, W43.2). Extraction visits, in canonical order,
// only the entities that hold a component it draws or lights from (the holders of MeshRenderer, the three lights, Text,
// Environment, PostProcess, Fog, SpriteRenderer, Light2D, TilemapRenderer, ParticleEmitter, IrradianceVolume,
// ReflectionProbe, PlanarReflection, Terrain and M47's Water, each once), not every entity: the whole-scene walk's order of the
// entities that draw, so a scene without Static extracts exactly as before. A scene that holds a Static has a render static
// cache (Scene/RenderStaticCache.h), which each extraction refreshes (Scene::RefreshStaticSet) and hands every view as the
// snapshot's StaticSet: the MeshRenderer of an entity the set holds gives no item in Meshes and no PickTable entry, and
// such an entity is not visited at all unless it holds another of those components (a light, a text, a terrain), which
// extracts as before. A static item renders at its entity's current world matrix, without interpolation (decision 1's
// accepted limit).
//
// Render space (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3A to 3C; RenderSnapshot.h's file
// comment). Every position and matrix extraction writes is relative to the snapshot's Origin (RenderExtractionRequest::Origin,
// else the view's selection), computed in double from the precise translations (WorldTransformComponent::Translation, and the
// previous pose's for interpolation; ComputeRenderedRelativeMatrix) less the origin and rounded once: the camera, every item,
// the lights, the World canvases, the texture views' cameras, a skinned palette (inverse(World) * the Animator's render-space
// matrix * Skin, in double) and the fog's BaseHeight; a world-space particle's and a trail point's from their anchor
// (Scene/ParticleSimulation.h, Scene/TrailSystem.h) less the origin; a DecalSet placement's float position less it. A Foliage's
// item is relative to its Cell instead (origin-independent), and the static set stays absolute with its precise Translations
// (RenderStaticSet.h). A water's waves resolve at its absolute float matrix, as before. AnchorOrigin is the Origin.
//
// The sky (M45, Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): after the canonical loop, the scene's one
// effectively enabled Sky gives RenderSnapshot::Sky in every view (an edit scene's included), its Sun and Moon resolved against
// the extracted lights and, with DriveLights, their rendered colours driven by the atmosphere (Scene/SkyExtraction.h); a scene
// without a Sky extracts exactly as before.
//
// Pure function of the scene's components and the request: no asset access, no clock, no randomness; vectors in canonical
// order (§5.1), so a deterministic scene gives an identical snapshot in every configuration. Only IEEE-exact operations and
// Core/DetMath (Scene is on the simulation path's lint scope, §4.12). Main thread, like the scene (§4.11). The one state it
// changes is the scene's static cache, a cache beside the registry.

namespace Engine {

	class ConstEntity;
	class Scene;
	struct MaterialParametersComponent;
	struct TextureData;
	struct UiInteractionState;

	// The camera a view renders through.
	enum class RenderCameraSource : uint8_t
	{
		Primary, // the scene's primary camera (FindPrimaryCamera): the game view
		Entity,  // the camera entity RenderExtractionRequest::CameraEntity (viewport.screenshot "camera")
		Explicit // RenderExtractionRequest::ExplicitCamera: the editor's scene view
	};

	// A camera that is not an entity: the editor's scene view (§8.13). Until the editor camera of M10 (viewport.camera) the
	// editor renders its scene view through the default below (Docs/Decisions/0012-m7-decisions.md decision 9): a perspective
	// camera at (0, 3, 10) looking at the origin with +Y up.
	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3A): Position and Target are absolute world positions
	// in double, so the editor's scene view, thumbnails and bakes are precise far from the origin.
	struct ExplicitRenderCamera
	{
		glm::dvec3 Position = glm::dvec3(0.0, 3.0, 10.0);
		glm::dvec3 Target = glm::dvec3(0.0); // must differ from Position; the camera looks from Position at Target, +Y up
		RenderProjection Projection = RenderProjection::Perspective;
		float VerticalFov = 60.0f;      // degrees
		float OrthographicSize = 10.0f; // half height, metres
		float NearClip = 0.1f;
		float FarClip = 1000.0f;
		glm::vec3 ClearColor = glm::vec3(0.05f, 0.05f, 0.06f); // linear
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3D): the render layers the view draws
		// (CameraData::LayerMask): every layer, so the editor's scene view and thumbnails show every entity. A bake takes its
		// scene's primary camera's (ComputeCameraLayerMask), so what only a map camera shows never bakes into probes.
		uint32_t LayerMask = AllRenderLayers;
	};

	struct RenderExtractionRequest
	{
		RenderCameraSource Camera = RenderCameraSource::Primary;
		UUID CameraEntity{};                   // RenderCameraSource::Entity
		ExplicitRenderCamera ExplicitCamera{}; // RenderCameraSource::Explicit
		uint32_t Width = 1;                    // the view's size in pixels (the projection's aspect ratio), both >= 1
		uint32_t Height = 1;
		float Alpha = 1.0f; // the interpolation factor in [0, 1] (FrameTime::Alpha; 1 for ManualClock frames and lockstep)
		// M31 (Docs/Decisions/0046-m31-material-parameters.md decision 3): the simulation time the view renders at, in
		// seconds, finite and >= 0, by which a MaterialParameters' UVScroll advances. The play session passes its rendered
		// time ((Tick - 1 + Alpha) fixed steps, between its last two simulated states that Alpha interpolates; 0 before its
		// first tick) for its game view and every view it extracts (PlaySession::ExtractView); every other request (the edit
		// scene's views, thumbnails, bakes) leaves 0, so edit-time images show UVOffset alone and never move.
		double SimulationTime = 0.0;
		RenderViewFlags Flags = RenderViewFlags::None;
		std::vector<UUID> SelectedEntities{};
		RenderAnnotations Annotations{};
		RenderQualitySettings Quality{}; // host copies ProjectSettings.Rendering, including screenshot and Runtime paths
		// M21 (C21.1, Docs/Decisions/0032-m21-contract.md decision 4): the project's SortingLayers.Layers, which every host
		// copies as it copies Quality; a sprite's sorting layer is its name's index here (SpriteItem::SortingLayer), 0 for a
		// name it lacks (SPRITE_UNKNOWN_SORTING_LAYER). Empty: every sprite is in layer 0.
		std::vector<std::string> SortingLayers{};
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3B): the project's RenderLayers.Layers, which
		// every host copies after SortingLayers: bit i of a layer mask is its name i (Scene/RenderLayers.h). Empty: every item
		// is in Default and every camera draws every layer.
		std::vector<std::string> RenderLayers{};
		// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 25): the play session's UI interaction state, whose widget
		// states pick the UI's tints (AppendUiDrawItems, Scene/UiExtraction.h); a borrowed pointer valid for the call. The
		// session sets it for its game view and its views between ticks (PlaySession's RenderExtraction phase and
		// ExtractView); null (every other host, the edit scene) draws every widget Normal, or Disabled when not interactable.
		const UiInteractionState* UiInteraction = nullptr;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 5): the play session's UI presentation texts (UiSystem),
		// drawn in place of their elements' Text; a borrowed pointer valid for the call, set where UiInteraction is, null
		// elsewhere (every element then draws its Text).
		const std::map<UUID, std::string>* UiPresentation = nullptr; // a UiPresentationTexts (Scene/UiInteraction.h)
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D; ADR 0060's phase 11 ledger, appended): the play session's
		// presentation images, the photos its album has loaded for the elements that show one (UiRawImage:SetPresentationImage),
		// by element id, each drawn in place of its raw image's Texture or Camera (UiDrawItem::PresentationImage); a borrowed
		// pointer valid for the call, set where UiPresentation is, null elsewhere (every raw image then draws as authored). A
		// raw image that shows one names no texture view, so its camera renders no view for it.
		const std::map<UUID, Ref<const TextureData>>* UiPresentationImages = nullptr; // a UiPresentationImages (Scene/UiExtraction.h)
		// M60 (decision 3D): whether the view draws its Screen canvases; false (a photo without UI, PhotoRequest::Ui) draws only
		// the World canvases, as the Explicit source does.
		bool ScreenUi = true;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3B; after M60's ScreenUi): the view's last render
		// origin, which SelectRenderOrigin keeps while the camera stays within reach of it (a host passes its view's last
		// origin; empty for a capture, a reset, a bake), and an override of the origin (a multiple of RenderOriginGrid on every
		// axis: a bake's probe volume, a test), which replaces the selection. ExtractRenderSnapshot refuses either when it is
		// not a finite multiple of the grid (InvalidArgument).
		std::optional<glm::dvec3> PreviousOrigin{};
		std::optional<glm::dvec3> Origin{};
	};

	// M31 (Docs/Decisions/0046-m31-material-parameters.md decision 3): `component` as the renderer draws it at `time` seconds
	// of simulation time (finite, >= 0; RenderSnapshot.h's MeshMaterialParameters): Tint and Opacity as they are, Emissive
	// times EmissiveStrength, UVOffset plus UVScroll times `time` in double precision, each component wrapped into [0, 1)
	// (value - floor(value), and 0 for a result that rounds to 1 as a float), and, while DissolveAmount is above 0, the edge
	// (DissolveEdgeColor times DissolveEdgeStrength), its width and the noise scale; without a dissolve those three keep
	// their neutral values. So the component's defaults resolve to the neutral parameters at any time. IEEE-exact operations
	// only. Pure.
	[[nodiscard]] MeshMaterialParameters ResolveMaterialParameters(const MaterialParametersComponent& component, double time);

	// The scene's primary camera: the first entity in canonical order (§5.1) that is effectively enabled (no
	// HierarchyDisabledTag) and has a CameraComponent with Primary set (§5.3; the validator reports SCENE_NO_PRIMARY_CAMERA
	// and SCENE_MULTIPLE_PRIMARY_CAMERAS), M52: and no CameraTarget (a target camera renders into a texture view, never the
	// game view; RENDER_CAMERA_TARGET_INVALID). An invalid handle when there is none.
	[[nodiscard]] ConstEntity FindPrimaryCamera(const Scene& scene);

	// The rendered world matrix of `entity` (valid, asserted) at `alpha` in [0, 1] (asserted): the interpolation rule of the
	// file comment, over the entity's WorldTransformComponent as it is (callers refresh it first). Pure. Float at world
	// magnitude: audio, raycasts and scripts read it; M68's render extraction takes ComputeRenderedRelativeMatrix.
	[[nodiscard]] glm::mat4 ComputeRenderedWorldMatrix(ConstEntity entity, float alpha);

	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3A): the rendered world matrix of `entity` at `alpha`
	// in the render space of `origin`, by ComputeRenderedWorldMatrix's rule with the translation from the precise translations
	// (WorldTransformComponent::Translation and PreviousWorldTransformComponent::Translation, the chain walk's
	// TransformSystem::ComputeWorldTranslation before the first update): lerped in double, less `origin`, rounded once to
	// float; the rotation slerped and the scale lerped as there. An attached subtree's (M41) is its Animator's relative matrix
	// times its pose relative to that Animator's entity, composed in double. Pure.
	[[nodiscard]] glm::mat4 ComputeRenderedRelativeMatrix(ConstEntity entity, float alpha, const glm::dvec3& origin);

	// M68 (decision 3A): the rendered absolute translation of `entity` at `alpha`, in double: ComputeRenderedRelativeMatrix's
	// translation before the origin is taken off. Pure.
	[[nodiscard]] glm::dvec3 ComputeRenderedTranslation(ConstEntity entity, float alpha);

	// M22's landing (Docs/Decisions/0033-m22-contract.md decisions 3 and 24, "Landing"; ADR 0028's phase-2 ledger): the
	// output-stage settings render extraction gives a view through `camera` (a valid entity, asserted): its
	// PixelPerfectCamera's (ComputePixelPerfectView's Output, which the camera's position does not change) when the entity
	// holds a PixelPerfectCameraComponent, else the defaults (the scene resolution is the view's size). It is the one place
	// a camera's scene resolution is decided: ExtractRenderSnapshot sets RenderSnapshot::Output from it for the Primary and
	// Entity sources, and the play session's UiLayout and FrameUiLayout phases, UiInput's pointer mapping, ui.tree and the
	// editor's UI preview take the primary camera's through ComputeGameViewOutputMapping, so the layout the session
	// hit-tests is the one the game view draws. Pure.
	[[nodiscard]] RenderOutputSettings GetCameraOutputSettings(ConstEntity camera);

	// The output mapping of the scene's game view (RenderCameraSource::Primary) in a `viewSize` view (each >= 1, asserted):
	// ComputeRenderOutputMapping with the primary camera's GetCameraOutputSettings, or the defaults (the identity) without
	// a primary camera. Its SceneWidth x SceneHeight is the scene resolution the game view lays its UI out at. Pure.
	[[nodiscard]] RenderOutputMapping ComputeGameViewOutputMapping(const Scene& scene, glm::uvec2 viewSize);

	// The snapshot of one view of `scene` (§8.2):
	//   - Camera: per request.Camera. Primary without a primary camera is not an error: HasCamera is false and the renderer
	//     clears to the default clear colour. View = the inverse of the camera's rendered world matrix with its scale
	//     removed (cameras look down local -Z, +Y up); Projection = ComputeReverseZProjection for request.Width x Height
	//     from the camera's Projection, VerticalFov, OrthographicSize, NearClip and FarClip; ClearColor and ClearToSkybox
	//     from its Clear mode. The camera entity's own HierarchyDisabledTag does not stop an Entity request (a screenshot
	//     through a disabled camera is allowed), but does exclude it from Primary.
	//   - Meshes: every effectively enabled entity with a MeshRendererComponent whose Visible is set and whose Mesh is not
	//     null, at its rendered world matrix, with its Materials, CastShadows and ReceiveShadows; M31 (decision 3): with its
	//     MaterialParametersComponent resolved into Parameters (ResolveMaterialParameters at request.SimulationTime), neutral
	//     without one; M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3C): with its
	//     RenderDistanceComponent copied into Distance, the defaults without one. M43: except the MeshRenderers the scene's
	//     static set holds (StaticSet below).
	//   - StaticSet (M43, Docs/Decisions/0061-m43-static-scenery.md decision 3): the scene's static set refreshed
	//     (Scene::RefreshStaticSet with request.RenderLayers; Scene/RenderStaticCache.h), the same Ref for every view until the
	//     scene changes it; null
	//     for a scene that never held a Static. Its items are the static entities' meshes at their current world matrices,
	//     with no PickId (the renderer gives static items theirs, StaticPickIdBase); M46: each with its Distance as above.
	//   - Lights: every effectively enabled DirectionalLight, PointLight and SpotLight, at its rendered world pose (position
	//     from the matrix's translation, direction its normalized -Z axis), with the component's fields.
	//   - Environment and Post: the first effectively enabled EnvironmentComponent and PostProcessComponent in canonical
	//     order (both are unique per scene, §5.3), or their defaults when there is none.
	//   - Fog (M32, Docs/Decisions/0047-m32-fog-ssr.md decision 4): the first effectively enabled FogComponent in canonical
	//     order (unique per scene), its fields as they are with Enabled set; the defaults (Enabled false) without one, in
	//     every view and every scene, edit scenes included. M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3B):
	//     VolumetricFog from that Fog's entity's VolumetricFogComponent, Enabled set; the defaults (Enabled false) without a Fog
	//     or when that entity holds none, so an earlier Fog without a volume leaves it disabled.
	//   - Wind (M46, Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3G): the effectively enabled
	//     WindComponent (FindSceneWind, Scene/Wind.h), its fields with Enabled set and Time = request.SimulationTime; the
	//     defaults (Enabled false) without one, in every view and scene.
	//   - Alpha: request.Alpha.
	//   - Texts (M8): every effectively enabled entity with a TextComponent whose Text is not empty, with its fields mapped to
	//     TextItem (Space, Alignment and the font handle as they are; World = the rendered world matrix, used by World
	//     texts). DebugDraw stays empty (its producers append: M11's colliders, M13's scripts) and DebugView is Lit (a
	//     screenshot sets it).
	//   - Sprites (M21, C21.1; Docs/Decisions/0032-m21-contract.md decision 4): every effectively enabled entity with a
	//     SpriteRendererComponent, at its rendered world matrix, with Sheet, Frame, Texture, Color, FlipX, FlipY,
	//     PixelsPerUnit, OrderInLayer and Lit as they are and SortingLayer resolved against request.SortingLayers, sorted
	//     stably by (SortingLayer, OrderInLayer) from canonical order (RenderSnapshot::Sprites); NormalMap as it is (C21.2,
	//     decision 21; stream L).
	//   - Tilemaps (M21, C21.2; decision 24, stream T1): every effectively enabled entity with a TilemapRendererComponent whose
	//     Tilemap is not null, at its rendered world matrix, with Tilemap, Color, PixelsPerUnit, OrderInLayer and Lit as they
	//     are and SortingLayer resolved as a sprite's, sorted stably by (SortingLayer, OrderInLayer) from canonical order; each
	//     one's DrawPosition is the number of sprites before it in the one order of sprites and tilemaps by (SortingLayer,
	//     OrderInLayer, canonical entity order) (RenderSnapshot::Tilemaps).
	//   - Lights2D (M21, C21.2; decision 22, stream L): every effectively enabled entity with a Light2DComponent, in canonical
	//     order, Position its rendered world matrix's translation, with Type, Color, Intensity, Radius, Falloff and Height as
	//     they are (RenderSnapshot::Lights2D).
	//   - ParticleEmitters and Particles (M26, Docs/Decisions/0037-m26-contract.md decision 7): every effectively enabled
	//     entity with a ParticleEmitterComponent and its runtime ParticleStateComponent, in canonical order, by the rule of
	//     the file comment's Particles paragraph; an edit scene holds no particle state, so its views draw none.
	//   - IrradianceVolumes and ReflectionProbes (M26, decision 16): every effectively enabled entity's IrradianceVolume and
	//     ReflectionProbe whose Data is set, in canonical order, at its rendered world matrix, with Size, Data, Intensity and
	//     BlendDistance (and a reflection probe's BoxProjection) as they are, in every view and every scene, edit scenes
	//     included, so baked lighting shows while editing; whether the data loads is the renderer's concern.
	//   - Terrains (M26, decision 22): every effectively enabled entity's Terrain whose Heightfield is set, in canonical order,
	//     at its rendered world matrix, with Heightfield, Size, HeightScale, SplatMap, ReceiveShadows and LodBias (M54: and
	//     CastShadows, SplatMap2, ShadowLodOffset and TriplanarSlope) as they are and its first MaxTerrainLayers Layers (their
	//     maps' handles, Tint, Tiling, Roughness, Metallic, M54's Triplanar); each is pickable, its
	//     PickId after the meshes' (the entity's mesh PickId when its MeshRenderer gave an item in Meshes, else a PickTable
	//     entry appended after every mesh's, in the terrains' order: M43, also for a static entity's terrain), in every view
	//     and every scene, edit scenes included.
	//   - Waters (M47, Docs/Decisions/0065-m47-water.md decision 3): every effectively enabled entity's Water but an Ocean
	//     after the first, in canonical order, by the rule of the file comment's Waters paragraph, with Shape, Size, Depth,
	//     Headroom and the look as they are, and NormalMap and FoamTexture as handles; each is pickable, its PickId after the
	//     terrains' (the entity's existing PickTable entry when it has one, else one appended after every terrain's, in the
	//     waters' order), in every view and every scene, edit scenes included. PreviousWorld and PreviousPhases stay empty: the
	//     view's RenderViewHistory fills them.
	//   - PixelPerfectCamera (M21, decision 6): for the Primary and Entity sources, when the camera entity holds a
	//     PixelPerfectCameraComponent, Output, the camera's position and its orthographic projection come from
	//     ComputePixelPerfectView (Scene/PixelPerfectCamera.h), at the reference resolution's aspect, whatever the Camera's
	//     own Projection and OrthographicSize, and the camera's viewport is the reference resolution (the scene resolution);
	//     Explicit cameras ignore it. Without one, Output keeps its defaults.
	// M9 additions: copy Flags, Quality, Annotations and SelectedEntities (sort/unique/filter unknown ids), assign mesh
	// PickIds/PickTable in canonical entity order before GPU culling, and copy all five directional shadow fields.
	// M22 (C22.1, Docs/Decisions/0033-m22-contract.md decision 7): Ui, every effectively enabled canvas laid out at the scene
	// resolution of the snapshot's Output (ComputeUiLayout, Scene/UiLayout.h; the view's size by default) and its visible
	// elements' draw items appended in draw order (AppendUiDrawItems, Scene/UiExtraction.h), for the Primary and Entity camera
	// sources (the game view and a camera's view; a view without a primary camera draws its UI too, as it draws its screen
	// texts). The editor's scene view (Explicit) draws no Screen canvas. C22.3 (decision 51, stream W): World canvases
	// (UiCanvasComponent::RenderMode) draw in every view that draws the world, the editor's scene view included
	// (AppendUiDrawItems' worldOnly for the Explicit source), at their render pose at request.Alpha, as the meshes (the
	// milestone review); Screen canvases still draw in the Primary and Entity views only.
	// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3C and 3D): render layers and texture views.
	//   - Camera.LayerMask: ComputeCameraLayerMask of the camera entity against request.RenderLayers for the Primary and Entity
	//     sources, ExplicitCamera.LayerMask for Explicit; every layer for a view without a camera.
	//   - LayerMask of every mesh, text, sprite, tilemap, particle emitter, terrain and water item, of each static item (the
	//     cache's) and of each World canvas (UiWorldCanvas, its canvas entity's): ResolveRenderLayerMask of its entity against
	//     request.RenderLayers, resolved only in a scene that holds a RenderLayer (HasRenderLayers), DefaultRenderLayerMask
	//     otherwise, so a scene without RenderLayer extracts as before.
	//   - Ui's raw images (UiDrawKind::RawImage, AppendUiDrawItems) and TextureViews: one TextureViewItem per effectively
	//     enabled camera with a Camera and a CameraTarget that a drawn raw image's Camera names (a raw image of a World canvas
	//     the camera's layers leave out is not drawn), in canonical order of the cameras, each once: the camera's CameraData
	//     at its rendered pose at request.Alpha, made for the target's Width x Height (its PixelPerfectCamera not applied),
	//     with its own ComputeCameraLayerMask and empty temporal inputs, and the target's UpdateInterval and Path. Each such
	//     raw image's item names its view (UiDrawItem::TextureView); a raw image whose Camera names any other entity keeps
	//     UiNoTextureView and draws its Color. M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3J): a
	//     camera farther than RenderTextureViewOwnOriginDistance from the snapshot's Origin on any axis gets its own snapshot
	//     (TextureViewItem::Snapshot, its Camera in that snapshot's render space): this extraction from that camera (the
	//     Entity source) at the target's size, without Screen UI and without texture views of its own, at the render origin
	//     SelectRenderOrigin(camera, no previous origin), from the default memory resource; a nearer one's Snapshot is null
	//     and its Camera is in the snapshot's own render space. An error of that extraction is the request's.
	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): decals and trails, after the scatters.
	//   - Decals: every effectively enabled Decal with a Material, in canonical order, its box its rendered world matrix times
	//     its Size; then every effectively enabled DecalSet's placements alive at request.SimulationTime, oldest first, in
	//     canonical order of their entities, with their fades by time (Scene/DecalSets.h); each with its entity's layer.
	//   - Trails and TrailPoints: every effectively enabled Trail with a recorded point (play scenes only), in canonical order: a
	//     head at its entity's rendered position at request.Alpha while Emitting, then its points newest first, each with its
	//     distance from the head and its width and colour at its age (request.SimulationTime) over Lifetime or its distance over
	//     the trail's length (Scene/TrailSystem.h's EvaluateTrailWidth and EvaluateTrailColor). At an Alpha below 1 a drawn head
	//     lies behind the trail's last tick's pose, so the points recorded at that tick are left out.
	//   - ReceiveDecals of every mesh, terrain and foliage item (and the static cache's items): false for an entity that or
	//     whose ancestor holds the tag NoDecals (ResolveReceiveDecals), resolved only in a scene that holds a Decal or DecalSet
	//     (HasDecals; the cache's while the scene holds a tagged entity), true otherwise.
	// Asset-dependent overlays are appended afterwards with AppendRenderAnnotations at the snapshot's Alpha.
	// Errors: InvalidArgument for a zero Width or Height, an Alpha that is not finite or outside [0, 1] or (M31) a
	// SimulationTime that is not finite or is negative; NotFound for an
	// Entity request whose CameraEntity names no entity of the scene, and InvalidArgument when that entity has no
	// CameraComponent (both name the id); InvalidArgument for an Explicit camera whose Target equals its Position.
	// Also rejects unknown flag bits, invalid annotation enums, invalid ShadowMapSize and (M29) a Quality.MaxShadedLights that
	// is not IsValidMaxShadedLights before copying
	// options. Explicit label IDs are copied, sorted/deduplicated and unknown IDs filtered; other label modes require
	// an empty LabelEntities vector. Returned values own selection and label storage.
	// M18 (R-ARENA; Docs/Decisions/0029-m18-contract.md decision 9): the snapshot is built over `resource` (not null,
	// asserted; RenderSnapshot(resource)), which must outlive it, so a host can extract into a per-frame arena such as a
	// std::pmr::monotonic_buffer_resource it releases once the frame is rendered; the result keeps the resource while it is
	// moved (a copy allocates from the default resource). The default resource is the global heap, as before. The call is a
	// CPU zone of the process profiler ("ExtractRenderSnapshot"), which the arena's measurement reads.
	[[nodiscard]] Result<RenderSnapshot> ExtractRenderSnapshot(const Scene& scene, const RenderExtractionRequest& request,
		std::pmr::memory_resource* resource = std::pmr::get_default_resource());

}
