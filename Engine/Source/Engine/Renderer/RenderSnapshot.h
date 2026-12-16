#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Renderer/UiDrawList.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The render snapshot (Architecture §8.2): everything the renderer needs to draw one view, as plain data. Scene's render
// extraction (Scene/RenderExtraction.h) builds it from the ECS, so the renderer never sees the scene and is tested with
// synthetic snapshots. This header is one of the Renderer headers Scene may include (§3 rule 3, with DebugDrawList.h and
// M22's UiDrawList.h, both of which it includes): it includes nothing beyond Core, Asset, glm and the standard library, and
// in particular no NVRHI (the SnapshotHeaders rule of Scripts/ModuleRules.json, checked by Lint.py).
//
// Conventions (§5.2, §8.3): right-handed, +Y up, metres; cameras and lights look down their local -Z; colours are linear;
// angles are degrees; depth is reverse-Z (perspective projections have an infinite far plane, orthographic ones the finite
// range of §8.3) and clip-space +Y is up (NVRHI's viewport performs the Vulkan Y flip, ADR 0009 decision 23).
//
// Frozen by the M7 contract (Docs/Decisions/0012-m7-decisions.md decision 6) with the members the walking skeleton
// extracts. The M8 contract added the texts, the debug draw list and the debug view (Docs/Decisions/0013-m8-decisions.md
// decision 5); M9 added the pick table, the view flags, the selected entities, the annotations and their draw list, the
// quality settings, the icons and the frame and scene revision stamps (ADR 0017). The M18 contract (C18.1,
// Docs/Decisions/0029-m18-contract.md decisions 5 to 8) added the output stage (RenderOutputSettings, the view-to-scene
// mapping) and the memory resource of the containers (decision 9). The M23 contract (C23.1,
// Docs/Decisions/0034-m23-contract.md decisions 2 to 5) changed existing members only, as phase 2's ledger lets it: the mesh
// draw item's PreviousWorld for its instance record, the point lights' shadows and the quality settings' two reference
// paths; its C23.3 (decision 27) the mesh draw item's deformation (JointPalette, MorphWeights). The M21 contract (C21.1,
// Docs/Decisions/0032-m21-contract.md decision 4) added the sprites (SpriteItem, Sprites) after Output, as ADR 0028's
// phase-2 ledger places phase 2's members, and C21.2 (decisions 21, 22 and 24) the tilemaps and the 2D lights after them
// (TilemapItem, Tilemaps, Light2DItem, Lights2D) and a sprite's normal map. The M22 contract (C22.1,
// Docs/Decisions/0033-m22-contract.md decision 7) added the UI draw list (Ui, Renderer/UiDrawList.h) after M21's members, in
// landing order. The M26 contract (C26.1, Docs/Decisions/0037-m26-contract.md decisions 7, 10, 11, 12, 16 and 22) added,
// after M22's member and in ADR 0028's phase-3 ledger's order, the particles (ParticleEmitterItem, ParticleItem), the probes
// (IrradianceVolumeItem, ReflectionProbeItem) and the terrains (TerrainItem); the camera's temporal inputs (the previous
// view-projection, the jitter and the frame's delta time, the temporal-state section, decision 10) and the mesh item's
// PreviousWorld filled from the view's history (decision 11); and PostProcess version 2's settings, where the AntiAliasing
// enum replaces FxaaEnabled (decision 12). M32 (Docs/Decisions/0047-m32-fog-ssr.md decisions 4 and 12; ADR 0042's phase-5
// ledger) added the fog (RenderFog, Fog) after the terrains and the half-resolution SSR trace to the quality settings after
// SsaoHalfResolution. M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3; its ledger) added the planar
// reflections (PlanarReflectionItem, PlanarReflections) after the fog. M43 (Docs/Decisions/0061-m43-static-scenery.md
// decision 3; phase 8's ledger) added the static set (StaticSet, Renderer/RenderStaticSet.h) after them: the meshes of the
// scene's static entities, which Meshes then leaves out. M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3;
// ADR 0060's phase-8 ledger: after M43's StaticSet) added the sky (RenderSky, Sky) and its two functions (ResolveSkyLights,
// ApplySkyLightDriving). M47's contract (C47, Docs/Decisions/0065-m47-water.md decisions 2 and 3; phase 8's ledger) added
// the waters (MaxWaterWaves, RenderWaterShape, WaterWaveItem, WaterItem, Waters). M49 (Docs/Decisions/0068-m49-scatter.md
// decision 3E; phase 9's ledger, which gives M49 the snapshot for the phase) added the scatter (FoliageLayerItem, FoliageItem,
// Foliage): one item per Foliage, which the renderer expands into static cells (Renderer/RenderFoliage.h), since extraction
// never reads an asset. M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3D; ADR 0060's phase-9
// ledger: after M49) added the render layers (MaxRenderLayers, DefaultRenderLayerMask, AllRenderLayers; CameraData::LayerMask
// and a LayerMask last in the mesh, text, sprite, tilemap, particle emitter, terrain and water items, and at its merge in
// M49's foliage item, the ledger's LayerMask rule) and the texture views (the bounds, RenderTextureViewPath,
// TextureViewItem, TextureViews) last. M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3; ADR 0060's phase-10
// ledger: M54 alone) added TerrainLayerItem::Triplanar and the TerrainItem's CastShadows, SplatMap2, ShadowLodOffset and
// TriplanarSlope after its LayerMask. M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D; ADR 0060's phase 11
// ledger, which gives M59 the snapshot for the phase) added ReceiveDecals last in the mesh, terrain and foliage items, the
// decals and trails (MaxDecalsPerView, MaxDecalMaterials, DecalAffect, DecalItem, RenderTrailAlignment,
// RenderTrailTextureMode, TrailItem, TrailPointItem) after the foliage item, and their members (Decals, Trails, TrailPoints)
// last; M61 (Docs/Decisions/0082-m61-weather.md decisions 3C, 3D and 3G; ADR 0060's phase-11 ledger: after M59's members)
// the weather (MaxPrecipitationDrops, MaxPrecipitationSplashes, RenderPrecipitation, RenderWeather after RenderWind,
// Weather last) and ParticleEmitterItem's Lit and Anisotropy after its LayerMask. Additions are frozen-header changes
// reviewed by their contract owner; no member here changes meaning, but for M68's one reviewed change of meaning below.
//
// Render space (Architecture §8.2 "Render space"; M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3B to
// 3D, amending ADR 0012 decision 6's rule): every position and matrix of a snapshot's own members is relative to its Origin, a double that
// render extraction snaps to the RenderOriginGrid (SelectRenderOrigin): the camera (View, Position, PreviousViewProjection),
// every item's World, PreviousWorld, JointPalette and Position, DebugDraw, AnnotationDraw, the Ui's World canvases, Icons,
// a texture view's Camera, and RenderFog::BaseHeight; directions, sizes and times are unchanged. An Origin of 0, which every
// snapshot built by hand has, is the meaning before M68. The members that stay anchored to the world, origin-independent,
// are the static set's (RenderStaticSet.h: absolute float World and the precise Translations) and FoliageItem's (its World
// relative to its Cell), since the renderer caches them across frames and views. Render space's six rules, which every
// renderer change from M68 on follows, are ADR 0092 decision 3D's: the origin is exact; per-frame positions are computed once
// in double as (absolute - Origin) and rounded once; cross-frame GPU data is cell-anchored and rebased on the GPU only by
// one GPU function (Common/RenderSpace.slang's ApplyRenderSpace); world-anchored patterns are computed from AnchorOrigin in
// double; previous-frame data lives in the current origin; caches keyed on render-space data include the origin or are
// cell-anchored.
// A plain value type: copyable, movable, thread-compatible.
//
// Containers (M18, R-ARENA): the snapshot's own containers that grow with the scene (Meshes, Lights, Texts, PickTable,
// Icons, M21's Sprites, Tilemaps and Lights2D, the commands of DebugDraw and AnnotationDraw, and M22's Ui items and
// annotations) are std::pmr containers. A snapshot built with RenderSnapshot(resource) allocates them from that memory
// resource, which must outlive the snapshot; a default-constructed one, and every copy (std::pmr's copy construction),
// allocates from std::pmr::get_default_resource(), the global heap unless a host changed it. Assignment keeps the target's
// resource. SelectedEntities (a handful of UUIDs, copied from the host's selection) and the nested containers (a mesh
// item's Materials, JointPalette and MorphWeights, a text's Text, the annotations' label list, a terrain item's Layers)
// keep the default allocator; M26's ParticleEmitters, Particles, IrradianceVolumes, ReflectionProbes and Terrains, M42's
// PlanarReflections, M47's Waters, M49's Foliage, M52's TextureViews and M59's Decals, Trails and TrailPoints are the
// snapshot's own containers and follow the rule (a foliage item's Layers keep the default allocator). M43's StaticSet is no
// container of the snapshot's: it is shared, immutable data (Ref<const RenderStaticSet>) that snapshots of the same scene
// hold together.
//
// The output stage (M18, decisions 5 to 8): a view renders its scene at the scene resolution of RenderOutputSettings (the
// view's size by default, which renders exactly as before the output stage), then the output stage upscales the scene image
// by the largest integer factor that fits the view, with point sampling, centred in a letterbox. Picking, CPU rays,
// captures and UI hit testing map view pixels to scene pixels with RenderOutputMapping (ComputeRenderOutputMapping and the
// Map* functions below). UI is laid out and hit-tested in scene pixels (M22: the Ui member, drawn at the scene resolution
// before the upscale).

namespace Engine {

	// Per-view switches. None preserves a clean game/capture view. EditorOverlays gates Grid, Icons and Selection;
	// Colliders, Picking and Wireframe are independent. Flags affect this snapshot only, never the scene or UI state.
	// Wireframe replaces Lit mesh color with portable one-pixel triangle edges over camera ClearColor; normal solid
	// depth/EntityId prepass still runs, so picking/selection remain geometry-based. No fillModeNonSolid requirement.
	// DebugView != Lit takes precedence over Wireframe. Full wireframe/color/count rules are frozen in ADR0017.
	// M30 (Docs/Decisions/0045-m30-navigation.md decision 12): Navigation draws the scene's baked navigation mesh as polygon
	// edges in AnnotationDraw (Scene/NavigationDebugDraw.h), independent like Colliders.
	enum class RenderViewFlags : uint32_t
	{
		None = 0,
		EditorOverlays = 1U << 0,
		Grid = 1U << 1,
		Selection = 1U << 2,
		Colliders = 1U << 3,
		Icons = 1U << 4,
		Picking = 1U << 5,
		Wireframe = 1U << 6,
		Navigation = 1U << 7
	};

	template<>
	inline constexpr bool EnableFlagOperators<RenderViewFlags> = true;

	enum class RenderAnnotationLabels : uint8_t
	{
		None,
		All,
		Selected,
		Explicit
	};

	// Capture-only annotations. Collider annotations use Flags::Colliders; Selected refers to SelectedEntities.
	struct RenderAnnotations
	{
		RenderAnnotationLabels Labels = RenderAnnotationLabels::None;
		std::vector<UUID> LabelEntities{}; // Explicit only: owned, sorted/deduplicated; no editor-selection mutation
		bool Bounds = false;
		bool Axes = false;
	};

	enum class RenderIconKind : uint8_t
	{
		Camera,
		DirectionalLight,
		PointLight,
		SpotLight,
		AudioSource,
		AudioListener
	};

	// Renderer-owned world glyphs; Editor/Icons.cpp supplies UI glyphs separately. No UI font/ImGui dependency.
	struct RenderIcon
	{
		RenderIconKind Kind = RenderIconKind::Camera;
		glm::vec3 Position = glm::vec3(0.0f);
		glm::vec4 Color = glm::vec4(1.0f);
		float Size = 20.0f; // framebuffer pixels, constant apparent size in either projection
		UUID Entity{};
	};

	// M29 (Docs/Decisions/0044-m29-light-limits.md decision 1): the lights one view shades by default
	// (RenderQualitySettings::MaxShadedLights, ProjectSettings.Rendering.MaxShadedLights), and the largest cap a project may
	// set. More visible lights than the cap drop the least important (RenderPrepare.h's CullLights, RENDER_LIGHT_LIMIT_EXCEEDED).
	inline constexpr uint32_t DefaultMaxShadedLights = 256;
	inline constexpr uint32_t MaxShadedLightsCeiling = 2048;

	// Whether `value` is a shaded-light cap a view takes: 256, 512, 1024 or 2048 (the cluster masks hold a whole number of
	// 32-bit words per cluster, Shared/LightClusterConstants.h).
	[[nodiscard]] constexpr bool IsValidMaxShadedLights(uint32_t value)
	{
		return value == 256 || value == 512 || value == 1024 || value == 2048;
	}

	// Copied from ProjectSettings.Rendering by the host; no Project dependency in Renderer.
	struct RenderQualitySettings
	{
		uint32_t ShadowMapSize = 2048; // power of two, [256, 8192]
		bool SsaoHalfResolution = false;
		// M29 (decision 1): the most lights one view shades, IsValidMaxShadedLights (ExtractRenderSnapshot refuses others).
		uint32_t MaxShadedLights = DefaultMaxShadedLights;
		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 11; ADR 0042's phase-5 ledger: the members copied from Rendering
		// settings after SsaoHalfResolution, in landing order): ProjectSettings.Rendering.SsrHalfResolution, the SSR pass's trace
		// at half resolution (Renderer/SsrPass.h).
		bool SsrHalfResolution = false;
		// M23 (C23.1, decisions 2 and 5): the reference paths the renderer's tests compare its fast paths with, on in every
		// host (no project setting copies them). Instancing false draws every mesh item's submesh with its own draw, which an
		// instanced render equals byte for byte (R-INST); ClusteredLights false shades every pixel with every light of the
		// light list, which a clustered render equals byte for byte (R-CLC).
		bool Instancing = true;
		bool ClusteredLights = true;
		// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 8): whether the forward passes add the probes'
		// indirect term (IrradianceVolumes and ReflectionProbes). True in every host; lighting.bake's captures turn it off, so a
		// bake sees the scene's direct light, its Environment and its emission, never an earlier bake (one bounce, and two
		// bakes in a row are byte-identical).
		bool Probes = true;
	};

	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3B): the render origin's grid, in metres: a power of
	// two and a multiple of StaticCellSize (RenderStaticSet.h), so a float position less a multiple of it is exact wherever the
	// result fits the position's own precision; and the reach within which a view keeps its last origin on every axis.
	inline constexpr double RenderOriginGrid = 256.0;
	inline constexpr double RenderOriginReach = RenderOriginGrid;

	// M68 (decision 3J): a texture view whose camera lies farther than this from its parent's origin (on any axis) gets a
	// snapshot of its own (TextureViewItem::Snapshot), extracted at its own origin.
	inline constexpr double RenderTextureViewOwnOriginDistance = 2048.0;

	// M68 (decision 3B): the snap-within-reach rule of the render origin (SelectRenderOrigin) and of Scene's particle and trail
	// anchors (ParticleSimulation.h's SelectParticleAnchor): `current` while `position` lies within `reach` of it on every axis
	// (inclusive), else `grid` times position / grid rounded to the nearest integer on each axis (halves away from zero); the
	// plain rounding without `current`. `grid` is a positive power of two, so the division and the product are exact. Pure,
	// IEEE-exact operations only.
	[[nodiscard]] glm::dvec3 SnapWithinReach(const glm::dvec3& position, const std::optional<glm::dvec3>& current, double grid, double reach);

	// M68 (decision 3B): the render origin of a view whose camera's rendered absolute translation is `camera` (in double):
	// `previous` (the view's last origin) while the camera lies within RenderOriginReach of it on every axis, else
	// RenderOriginGrid times camera / RenderOriginGrid rounded to the nearest integer (halves away from zero) on each axis; the
	// plain rounding without `previous` (a capture, a reset, a bake). Pure, IEEE-exact operations only.
	[[nodiscard]] glm::dvec3 SelectRenderOrigin(const glm::dvec3& camera, const std::optional<glm::dvec3>& previous);

	// M68 (decision 3C): `position` (absolute, float) in the render space of `origin`: position - origin in double, rounded once
	// to float, which is exact wherever the result fits the position's own precision (origin a multiple of RenderOriginGrid).
	[[nodiscard]] glm::vec3 ToRenderSpace(const glm::vec3& position, const glm::dvec3& origin);

	// M68 (decision 3C, rule 2; the W68.2 review's finding 6): the point `local` of an entity whose world matrix is `world`
	// (absolute, float) and whose precise translation is `translation` (WorldTransformComponent::Translation,
	// ComputeRenderedTranslation), in the render space of `origin`: translation + world's linear part times local, less the
	// origin, in double, rounded once, so a point far from the world's origin never rounds at its magnitude; at an origin of 0
	// the float product world * local, as before M68, bit for bit.
	[[nodiscard]] glm::vec3 ToRenderSpacePoint(const glm::mat4& world, const glm::dvec3& translation, const glm::vec3& local, const glm::dvec3& origin);

	// M68 (decision 3C, the one rebase point of the debug drawings): appends every command of `source` (absolute, as its
	// producers emit them) to `target` with its positions in the render space of `origin` (DebugDrawList::Rebase of a copy, so
	// each command keeps its duration and remaining time); target.Append(source) at an origin of 0.
	void AppendRebasedDebugDraw(DebugDrawList& target, const DebugDrawList& source, const glm::dvec3& origin);

	// A ray. Camera pixel rays (ComputeViewPixelRay) are in the render space of their camera's snapshot (M68, relative to its
	// Origin; ToWorldRay takes one into world space) and normalized; SceneRaycast takes a world-space ray and also accepts and
	// normalizes non-unit directions.
	struct RenderRay
	{
		glm::vec3 Origin = glm::vec3(0.0f);
		glm::vec3 Direction = glm::vec3(0.0f, 0.0f, -1.0f);
	};

	// How a camera projects (CameraComponent::Projection, without including Scene).
	enum class RenderProjection : uint8_t
	{
		Perspective,
		Orthographic
	};

	// The tonemapper of PostProcessComponent::Tonemap (§8.9): AgX (Base look, the default), ACES (Hill's RRT+ODT fit), Khronos
	// PBR Neutral and Linear (clamp; debugging). TonemapPass applies it (M8); the walking skeleton applied Linear whatever the
	// value.
	enum class RenderTonemapper : uint8_t
	{
		AgX,
		Aces,
		PbrNeutral,
		Linear
	};

	// PostProcessComponent::SsaoQuality (§8.8; used from M9).
	enum class RenderSsaoQuality : uint8_t
	{
		Low,
		Medium,
		High
	};

	enum class RenderLightType : uint8_t
	{
		Directional,
		Point,
		Spot
	};

	// What the forward passes output (§8.5 debug views; viewport.screenshot "debugView"). Lit is the image; the others show
	// one material or geometry quantity per pixel through a Vulkan specialization constant of the forward pipelines (the
	// enumerator's value is the constant's value). With a view other than Lit the post chain is fixed (SceneRenderer.h):
	// no skybox, bloom, FXAA or dither, exposure 1, the Linear tonemapper, and the sRGB OETF only for the colour views
	// (Albedo, Emissive), so a data view's value v is stored as round(255 v). Overdraw bypasses the forward-depth test
	// and counts geometric coverage in its dedicated additive pass; it is not a forward shading specialization alone.
	// AO/ShadowCascades/Overdraw/LightCount suppress ordinary overlays and text; explicit capture annotations append
	// afterwards. M9 appends AO, ShadowCascades and Overdraw after Emissive (Docs/Decisions/0013-m8-decisions.md decision 12),
	// and M23 LightCount after Overdraw (Docs/Decisions/0034-m23-contract.md decision 5), a data view like them.
	enum class RenderDebugView : uint8_t
	{
		Lit,            // the shaded image
		Albedo,         // base colour (factor times map, linear), alpha ignored
		Normals,        // the shading normal (normal-mapped, world space) as N * 0.5 + 0.5
		Roughness,      // perceptual roughness (after the 0.045 clamp, §8.5) as grey
		Metallic,       // metallic as grey
		Emissive,       // emitted radiance (Emissive times map times EmissiveStrength), clamped to [0, 1]
		AO,             // final denoised/upscaled GTAO (before materialAO), scalar grey; disabled/background = white
		ShadowCascades, // receiver cascade index colors, blended/faded exactly like shadow visibility; no allocation = black
		Overdraw,       // accepted fragment count before depth rejection, palette specified in ADR0017; background black
		// M23 (R-CLC): the number of lights the pixel's light cluster holds (LightClusters.h; every light of the list when the
		// forward passes loop over all of them), in GetLightCountDebugColor's palette; background black
		LightCount
	};

	// The number of debug views: RenderDebugView's last enumerator plus one, so the view that M23 appends last is named here.
	// The view names (RenderDebugViewToString), the forward pipelines per view (SceneRendererPipelines::EnsureDebugView) and
	// viewport.screenshot's list of valid names all follow it.
	inline constexpr uint32_t RenderDebugViewCount = static_cast<uint32_t>(RenderDebugView::LightCount) + 1;

	// Where a TextItem is laid out (TextComponent::Space, §5.3, §8.10).
	enum class RenderTextSpace : uint8_t
	{
		Screen, // laid out on the viewport from Anchor, Pivot and Offset
		World   // laid out in the entity's local XY plane at its rendered world matrix
	};

	// TextComponent::Alignment: how the lines of a multi-line text align within the text block.
	enum class RenderTextAlignment : uint8_t
	{
		Left,
		Center,
		Right,
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 11): MeasureText aligns each line by its paragraph's resolved
		// base direction (Start: Left for left to right, Right for right to left; End the opposite); TextLayout, which lays
		// out unshaped left-to-right text, reads them as Left and Right.
		Start,
		End
	};

	// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3C): render layers. An item draws in a view only
	// when its LayerMask and the camera's share a bit (the layer filter, Architecture §8.3): bit i is the project's
	// RenderLayers.Layers[i] (Scene/RenderLayers.h resolves the masks), at most MaxRenderLayers of them, the first "Default".
	// An item without a RenderLayer above its entity is in Default; a camera without CameraLayers draws every layer.
	inline constexpr uint32_t MaxRenderLayers = 32;
	inline constexpr uint32_t DefaultRenderLayerMask = 1u;
	inline constexpr uint32_t AllRenderLayers = 0xFFFFFFFFu;
	static_assert(DefaultRenderLayerMask == 1u, "UiWorldCanvas::LayerMask's default (UiDrawList.h, included above) spells it");

	// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3E; ADR 0060's phase 11 ledger: M60's region of the snapshot): the
	// depth-of-field quality of a lens, the CameraLens component's DepthOfFieldQuality: 16, 32 or 48 gather taps.
	enum class RenderLensQuality : uint8_t
	{
		Low,
		Medium,
		High
	};

	// M60 (decision 3E): a camera's lens, its CameraLens component as render extraction resolves it (Scene/RenderExtraction.h)
	// for the Primary and Entity sources and for each texture view's camera, never for the Explicit camera (the editor's
	// scene view, thumbnails, bakes). Enabled is false without the component, and a disabled lens draws nothing. Applied only
	// in a Lit view outside wireframe and pixel-art mode, and never in a Simple texture view: the DepthOfField pass (HdrPost,
	// after TAA) blurs by DepthOfField, FocusDistance, FStop, Quality and MaxBlur for a perspective camera; Tonemap darkens
	// the corners by VignetteIntensity (0 off) over VignetteSmoothness. The defaults are CameraLens's.
	struct RenderLens
	{
		bool Enabled = false;
		bool DepthOfField = false;
		float FocusDistance = 10.0f; // metres, 0.1 to 10,000
		float FStop = 5.6f;          // 0.7 to 32
		RenderLensQuality Quality = RenderLensQuality::Medium;
		float MaxBlur = 16.0f;           // the largest blur radius, in pixels of a 1080-pixel-high image (scaled by the view's height)
		float VignetteIntensity = 0.0f;  // 0 to 1; 0 is off
		float VignetteSmoothness = 0.5f; // 0.01 to 1

		bool operator==(const RenderLens&) const = default;
	};

	// The view's camera (§8.2 "view, projection (reverse-Z), position, viewport, exposure").
	struct CameraData
	{
		// Render space -> view (M68: relative to the snapshot's Origin): the inverse of the camera's rendered world matrix, scale
		// removed, its translation from the camera's rendered position less the Origin.
		glm::mat4 View = glm::mat4(1.0f);
		glm::mat4 Projection = glm::mat4(1.0f); // view -> clip, reverse-Z (§8.3); ComputeReverseZProjection
		glm::vec3 Position = glm::vec3(0.0f);   // render space (M68: the camera's rendered position less the snapshot's Origin)
		RenderProjection ProjectionKind = RenderProjection::Perspective;
		float VerticalFov = 60.0f;      // degrees, perspective
		float OrthographicSize = 10.0f; // half the view height in metres, orthographic
		float NearClip = 0.1f;
		float FarClip = 1000.0f; // the orthographic depth range and the culling distance of both projections
		// The viewport the projection was made for: the scene resolution (M18: RenderOutputSettings, the view's size by
		// default). Pixel rays (ComputeViewPixelRay) take scene pixels of this size.
		uint32_t ViewportWidth = 1;
		uint32_t ViewportHeight = 1;
		// CameraComponent::ClearColor, linear. SceneColor is cleared to it; with ClearToSkybox and an environment map the
		// skybox pass draws over every pixel the scene left at depth 0 (M8).
		glm::vec3 ClearColor = glm::vec3(0.05f, 0.05f, 0.06f);
		bool ClearToSkybox = true; // CameraComponent::Clear == ClearMode::Skybox
		UUID Entity{};             // the camera entity; the invalid UUID for an explicit camera (the editor's scene view)
		// M26 (C26.1, R-TAA-VEL; Docs/Decisions/0037-m26-contract.md decision 10, the temporal-state section): the view's
		// temporal inputs, which its RenderViewHistory (Renderer/TemporalHistory.h) fills before each Render and nothing else
		// writes. PreviousViewProjection: Projection * View of the view's previous rendered frame, unjittered; empty when the
		// history was reset (the first frame of a view, a capture's first warm-up frame, a camera cut, a scene change), and the
		// renderer then starts its temporal state afresh: zero motion, the current image as TAA's history, an exposure that
		// converges at once and (M66, Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3D) a volumetric fog's
		// light read from no history. Jitter: the sub-pixel offset, in scene pixels in [-0.5, 0.5], the renderer adds to the
		// projection for TAA (GetTaaJitter of the history's frame); (0, 0) without TAA, in pixel-art mode, and in every
		// snapshot no history filled. DeltaTime: seconds since the view's previous rendered frame (0 after a reset), what
		// auto-exposure adapts over (M66: a volumetric fog's history is clamped only in a frame of positive delta time).
		std::optional<glm::mat4> PreviousViewProjection{};
		glm::vec2 Jitter = glm::vec2(0.0f);
		float DeltaTime = 0.0f;
		// M52 (decision 3D; ADR 0060's phase-9 ledger: after DeltaTime): the render layers the view draws, the camera's
		// CameraLayers resolved (ComputeCameraLayerMask) for the Primary and Entity sources, ExplicitRenderCamera::LayerMask
		// for Explicit (every layer by default).
		uint32_t LayerMask = AllRenderLayers;
		// M60 (decision 3E; ADR 0060's phase 11 ledger: after LayerMask): the camera's lens (RenderLens), disabled without a
		// CameraLens and for the Explicit source.
		RenderLens Lens{};
	};

	// M31 (Docs/Decisions/0046-m31-material-parameters.md decisions 2 and 3): an item's per-entity material parameters, its
	// MaterialParameters component as render extraction resolves it (RenderExtraction.h), applied on top of every material of
	// the item's submeshes. The defaults are neutral: an item that holds them draws exactly as one without the component
	// (MakeMeshInstanceRecord leaves DrawFlagMaterialParameters clear, RenderPrepare.h). Every value is finite.
	//   - Tint: linear, multiplies the base colour's RGB (after the material's factor, its map and the vertex colour).
	//   - Emissive: linear radiance added to the material's emission (the component's Emissive times EmissiveStrength).
	//   - UVOffset: added to every map's texture coordinates after the material's UV transform (the component's UVOffset plus
	//     UVScroll times the request's simulation time), each component wrapped into [0, 1), since every map samples with a
	//     repeating sampler.
	//   - DissolveAmount in [0, 1]: the fragments whose dissolve noise (BuiltinAssetHandles::DissolveNoiseTexture, sampled at
	//     the first texture coordinates times DissolveNoiseScale) lies below it are clipped; DissolveEdge (linear radiance,
	//     the component's DissolveEdgeColor times DissolveEdgeStrength) is added where the noise lies below DissolveAmount +
	//     DissolveEdgeWidth. Without a dissolve (DissolveAmount 0) the three edge values are neutral.
	//   - Opacity in [0, 1]: the fade, a dithered clip of an Opaque or Mask material (shadows unchanged) and a factor of a
	//     Blend material's alpha.
	struct MeshMaterialParameters
	{
		glm::vec3 Tint = glm::vec3(1.0f);
		glm::vec3 Emissive = glm::vec3(0.0f);
		glm::vec2 UVOffset = glm::vec2(0.0f);
		float DissolveAmount = 0.0f;
		glm::vec3 DissolveEdge = glm::vec3(0.0f);
		float DissolveEdgeWidth = 0.0f;
		float DissolveNoiseScale = 1.0f;
		float Opacity = 1.0f;

		// Whether these are the neutral defaults, which draw as no parameters at all.
		[[nodiscard]] bool IsNeutral() const { return *this == MeshMaterialParameters{}; }
		bool operator==(const MeshMaterialParameters&) const = default;
	};

	// M43: the scene's static set (Renderer/RenderStaticSet.h), which RenderSnapshot::StaticSet holds.
	struct RenderStaticSet;
	// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3C): a MeshRenderer's RenderDistance component
	// (Scene/Components/RenderDistanceComponent.h) as extraction copied it, the component's defaults without one. Each view
	// chooses the item's level of detail and cull by its own camera (Renderer/MeshLod.h).
	struct MeshDrawDistance
	{
		float CullDistance = 0.0f; // metres from the view's camera; 0: the mesh's own (MeshLod.h's ResolveMeshDrawDistance), only FarClip without one
		float LodBias = 1.0f;
		uint32_t ShadowLodOffset = 1;
		float FadeWidth = 0.1f;

		bool operator==(const MeshDrawDistance&) const = default;
	};

	// One MeshRenderer to draw (§8.2 "world matrix, mesh handle+version, material per submesh, flags"). The renderer resolves
	// the asset versions, the mesh's default materials and placeholders through the AssetManager and its GpuResourceCache,
	// so extraction never touches assets. M23 (C23.1, decision 2): each of its submesh draws is one instance record
	// (Shared/InstanceRecord.h), and draws whose mesh, submesh, material and pipeline agree share an instanced draw.
	struct MeshDrawItem
	{
		// The rendered (interpolated, §5.2) world matrix; M68: in render space (its translation the precise rendered translation
		// less the snapshot's Origin, rounded once), but in a static cell (RenderStaticSet.h), where it is absolute.
		glm::mat4 World = glm::mat4(1.0f);
		// M23 (C23.1): the item's world matrix at the previous frame's render, for motion vectors (M26's TAA): the instance
		// record's PreviousWorld. Empty means no motion (the record takes World). M26 (C26.1, decision 11): extraction still
		// leaves it empty; the view's RenderViewHistory fills it from the item's World at the view's previous rendered frame,
		// by Entity (empty for an item it did not see then, and after a reset).
		std::optional<glm::mat4> PreviousWorld{};
		AssetHandle Mesh{}; // a null handle draws nothing
		// MeshRendererComponent::Materials: one slot per submesh; a missing or null slot uses the mesh's default material.
		std::vector<AssetHandle> Materials{};
		bool CastShadows = true;
		bool ReceiveShadows = true;
		UUID Entity{};
		uint32_t PickId = 0; // 0: not pickable; otherwise PickTable[PickId - 1] is Entity, stable within this snapshot
		// M23 (C23.3, C-SKEL, C-MORPH; Docs/Decisions/0034-m23-contract.md decision 27): a SkinnedMesh's deformation, which the
		// Deform stage's Skinning pass applies to the mesh's vertices (Asset/MeshDeform.h's rule) before every pass draws them.
		// JointPalette: one matrix per joint of its Animator's pose, from the mesh's bind space into this item's local space at
		// the rendered (interpolated) poses: inverse(World) * the Animator entity's rendered world matrix *
		// AnimationPoseComponent::Skin[j]; empty without a pose (the bind pose). MorphWeights: the SkinnedMesh's weights, each
		// replaced by the weight the pose's blended channel for the entity holds at its index (as long as the longer of the two);
		// empty without a SkinnedMesh. Extraction does not load the mesh, so the list may hold fewer weights than the mesh's
		// targets (or more): the renderer resolves it against the targets' defaults the GPU mesh keeps (ResolveMorphWeights with
		// GpuMesh::DeformBounds.DefaultWeights), so a missing weight, every weight of an item without a SkinnedMesh, is its
		// target's DefaultWeight. A weight is any finite value (a clip's sampled weight may leave [-1, 1]; the deformed bounds
		// cover it). An item is deformed when its mesh has a skin and JointPalette covers the skin's joints, or has morph targets
		// and a resolved weight is not 0; otherwise it draws the mesh's own vertices. A deformed item's GPU state is keyed by its
		// Entity and Mesh, so each deformed item of a snapshot has its own Entity (render extraction gives every item its entity;
		// a snapshot built by hand must too), and deformed items are never instanced together (each has its own pose). Render
		// extraction fills them (RenderExtraction.h).
		std::vector<glm::mat4> JointPalette{};
		std::vector<float> MorphWeights{};
		// M31 (Docs/Decisions/0046-m31-material-parameters.md decision 3): the entity's MaterialParameters as extraction resolved
		// them; neutral without the component. They ride in the item's instance records, so items that differ only in them
		// still share instanced draws, but a dissolving or fading item of an Opaque material draws with the Mask variants
		// (SelectMeshAlphaMode, RenderPrepare.h).
		MeshMaterialParameters Parameters{};
		// M46 (decision 3C; ADR 0060's phase-8 ledger: appended): the entity's RenderDistance, or its defaults.
		MeshDrawDistance Distance{};
		// M52 (decision 3D; ADR 0060's phase-9 ledger: last): the entity's render layer (ResolveRenderLayerMask).
		uint32_t LayerMask = DefaultRenderLayerMask;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D; ADR 0060's phase 11 ledger: last): false when the entity
		// or an ancestor holds the tag NoDecals (ResolveReceiveDecals, Scene/RenderExtraction.h), so no decal draws on it.
		bool ReceiveDecals = true;
	};

	// One light (§8.2: directional, point, spot). The renderer culls them on the CPU and lights with at most
	// RenderQualitySettings::MaxShadedLights of them (RenderPrepare.h, RENDER_LIGHT_LIMIT_EXCEEDED); the walking skeleton used the first
	// directional light only. M23 (C23.1): the forward passes shade them through the view's cluster grid
	// (LightClusters.h), and point lights cast shadows (PointShadowMaps.h).
	struct LightData
	{
		RenderLightType Type = RenderLightType::Directional;
		glm::vec3 Color = glm::vec3(1.0f); // linear; radiance scale = Color * Intensity (§8.5 artist units)
		float Intensity = 1.0f;
		glm::vec3 Position = glm::vec3(0.0f);               // render space (point, spot)
		glm::vec3 Direction = glm::vec3(0.0f, 0.0f, -1.0f); // world space, unit: where the light shines (its local -Z)
		float Range = 10.0f;                                // metres (point, spot)
		float InnerConeAngle = 20.0f;                       // degrees (spot)
		float OuterConeAngle = 30.0f;                       // degrees (spot)
		float SourceRadius = 0.05f;                         // metres (point, spot)
		float LightAngle = 1.0f;                            // degrees (directional; PCSS from M9)
		bool CastShadows = false;
		UUID Entity{};
		// DirectionalLightComponent's shadow settings. Spot and point maps use DepthBias/NormalBias defaults; a point light casts
		// shadows from M23 (PointLightComponent::CastShadows, PointLight version 2), at most MaxPointShadowLights of them.
		float ShadowDistance = 100.0f;
		uint32_t CascadeCount = 4;
		float CascadeSplitLambda = 0.75f;
		float DepthBias = 1.0f;
		float NormalBias = 1.0f;
	};

	// The scene's EnvironmentComponent (§5.3, §8.6), or its defaults when the scene has none. With an environment map the
	// forward pass lights with its SH9 irradiance and prefiltered specular cube and the skybox pass draws its skybox cube
	// (M8); without one, or when the map fails to load, FallbackColor * Intensity is a constant ambient and the camera's
	// ClearColor shows where the sky would be (Shared/EnvironmentConstants.h).
	struct RenderEnvironment
	{
		AssetHandle Environment{}; // null: no map, FallbackColor is the ambient
		float Intensity = 1.0f;
		float Rotation = 0.0f; // degrees about +Y
		bool ShowSkybox = true;
		float SkyboxBlur = 0.0f;
		glm::vec3 FallbackColor = glm::vec3(0.2f, 0.22f, 0.25f); // linear
	};

	// M26 (C26.1, R-TAA; Docs/Decisions/0037-m26-contract.md decision 12): PostProcess version 2's AntiAliasing, which replaces
	// version 1's FxaaEnabled (true is Fxaa, false None). Taa is opt-in and acts as None in the output stage's pixel-art mode.
	enum class RenderAntiAliasing : uint8_t
	{
		None,
		Fxaa, // FXAA on the LDR image (the default, so every existing image stays as it was)
		Taa   // the jittered HDR image resolved against its history, first in HdrPost (Renderer/TaaPass.h)
	};

	// M26 (C26.1, R-AEX; decision 12): PostProcess version 2's ExposureMode.
	enum class RenderExposureMode : uint8_t
	{
		Manual, // the image times 2^ExposureEV, as version 1 did
		Auto    // the histogram's adapted exposure (Renderer/AutoExposure.h), compensated by ExposureEV
	};

	// The scene's PostProcessComponent (§5.3), or its defaults when the scene has none. M8 applies the exposure, the
	// tonemapper (with the blue-noise dither), bloom and FXAA; the Ssao members take effect with GTAO (M9). M26 (C26.1,
	// decision 12): PostProcess version 2's members, whose defaults render as version 1 did (the manual ExposureEV, no LUT,
	// SSR off, FXAA): render extraction copies every member from the component (a version 1 component loads through its
	// migration, FxaaEnabled as Fxaa or None), and each takes effect with its stream (X-A the exposure, X-B the LUT, X-C TAA,
	// X-D SSR).
	struct PostProcessSettings
	{
		float ExposureEV = 0.0f; // multiplier 2^ExposureEV; with Auto, the compensation added to the adapted exposure
		RenderExposureMode ExposureMode = RenderExposureMode::Manual;
		float AutoExposureMinEV = -6.0f; // the adapted exposure's range, in EV (the multiplier's log2)
		float AutoExposureMaxEV = 12.0f;
		float AutoExposureSpeedUp = 3.0f;   // EV per second towards a brighter target
		float AutoExposureSpeedDown = 1.0f; // EV per second towards a darker target
		RenderTonemapper Tonemap = RenderTonemapper::AgX;
		AssetHandle Lut{};         // the grading LUT (Asset/LutData.h); null grades nothing
		float LutIntensity = 1.0f; // [0, 1]: the graded value's share
		bool SsaoEnabled = true;
		float SsaoRadius = 0.5f;
		float SsaoIntensity = 1.0f;
		RenderSsaoQuality SsaoQuality = RenderSsaoQuality::Medium;
		bool SsrEnabled = false;      // glossy screen-space reflections (Renderer/SsrPass.h)
		float SsrIntensity = 1.0f;    // [0, 1]
		float SsrMaxDistance = 50.0f; // metres a reflected ray travels
		float SsrThickness = 0.2f;    // metres a surface is assumed thick behind its depth
		float SsrMaxRoughness = 0.6f; // perceptual roughness above which only the probes reflect
		bool BloomEnabled = true;
		float BloomIntensity = 0.04f;
		RenderAntiAliasing AntiAliasing = RenderAntiAliasing::Fxaa;
	};

	// World text pixels per metre: a world TextItem of Size s has an em of s / WorldTextPixelsPerMetre metres before the
	// entity's scale (the default Size 32 is 0.32 m).
	inline constexpr float WorldTextPixelsPerMetre = 100.0f;

	// One TextComponent to draw (§5.3, §8.10), from render extraction (M8). TextRenderer lays it out with TextLayout.h and
	// draws it as signed-distance-field glyph quads (smoothstep over fwidth).
	struct TextItem
	{
		std::string Text{}; // UTF-8; a line feed starts a new line; glyphs the font lacks are skipped
		AssetHandle Font{}; // null: the Default font (BuiltinAssetHandles::DefaultFont); a missing font draws with its placeholder
		// Pixels per em at the 1080p reference height. Screen text is scaled by viewport height / 1080; world text has an em of
		// Size / WorldTextPixelsPerMetre metres in the entity's local space (so the entity's scale applies).
		float Size = 32.0f;
		glm::vec4 Color = glm::vec4(1.0f); // linear RGB and straight alpha
		RenderTextSpace Space = RenderTextSpace::Screen;
		// Screen: the viewport point the text block is placed at, normalized ((0, 0) top left, (1, 1) bottom right).
		glm::vec2 Anchor = glm::vec2(0.5f);
		// The point of the text block placed at the anchor (Screen) or at the entity's origin (World), normalized to the block
		// ((0, 0) its top left, (1, 1) its bottom right).
		glm::vec2 Pivot = glm::vec2(0.5f);
		// Screen: pixels at the 1080p reference added to the anchor, +x right and +y down (scaled like Size).
		glm::vec2 Offset = glm::vec2(0.0f);
		RenderTextAlignment Alignment = RenderTextAlignment::Center;
		// World: the block faces the camera (its plane parallel to the view plane, the camera's up as its up) instead of the
		// entity's local +Z, keeping the entity's position and scale.
		bool Billboard = false;
		glm::mat4 World = glm::mat4(1.0f); // World: the entity's rendered world matrix (§5.2); unused for Screen
		UUID Entity{};
		uint32_t LayerMask = DefaultRenderLayerMask; // M52 (decision 3D): the entity's render layer, Screen and World texts alike
	};

	// The output stage of one view (M18, C18.1, R-2D-PIXEL; Docs/Decisions/0029-m18-contract.md decisions 5 to 8). Its
	// defaults render the scene at the view's size with the snapshot's post-processing, exactly as before the output stage.
	// M18 sets it from tests only; M21's PixelPerfectCamera sets it from the scene.
	struct RenderOutputSettings
	{
		// The scene resolution: the size of every scene-resolution target (depth, normals, colour, EntityId, the LDR targets)
		// and of the camera's viewport (CameraData::ViewportWidth and ViewportHeight). A 0 component takes the view's. When it
		// differs from the view, the output stage upscales the scene image by the integer factor of ComputeRenderOutputMapping
		// with point sampling, centred in a letterbox of LetterboxColor.
		uint32_t SceneWidth = 0;
		uint32_t SceneHeight = 0;
		// The 2D colour path (decision 7): the post chain runs the Linear tonemapper at exposure 1 (2^0) with the sRGB OETF
		// and without the blue-noise dither, bloom or FXAA, whatever Post says, so a texel drawn into SceneColor (a sprite's,
		// M21) reaches the output unchanged. GTAO still follows Post (it shades meshes only). M26 (C26.1; Docs/Decisions/
		// 0037-m26-contract.md decision 10) keeps the rule for its post-processing: in pixel-art mode TAA acts as None (no
		// jitter, no resolve), ExposureMode Auto as Manual at exposure 1 (no Exposure pass) and no LUT grades the image, so
		// a pixel-art capture needs the temporal warm-up only for a volumetric fog (NeedsTemporalWarmup; M66's accumulation).
		bool PixelArt = false;
		// The letterbox around the upscaled scene image: linear RGB, encoded with the sRGB OETF like a clear colour.
		glm::vec3 LetterboxColor = glm::vec3(0.0f);

		bool operator==(const RenderOutputSettings&) const = default;
	};

	// Where the scene image lands in the view (ComputeRenderOutputMapping): view pixel (x, y) shows scene pixel
	// (floor((x - OffsetX) / Scale), floor((y - OffsetY) / Scale)) when that lies in the scene image, and the letterbox
	// otherwise. Top-left origin, +y down, in both spaces.
	struct RenderOutputMapping
	{
		uint32_t ViewWidth = 1;
		uint32_t ViewHeight = 1;
		uint32_t SceneWidth = 1;
		uint32_t SceneHeight = 1;
		// View pixels per scene pixel along each axis, at least 1.
		uint32_t Scale = 1;
		// The view pixel of the scene image's top-left corner: floor((View - Scale * Scene) / 2) per axis, rounded toward
		// negative infinity (not C++'s truncating division), so an odd leftover pixel goes to the right or bottom letterbox;
		// negative when a scene larger than the view is cropped, and then an odd surplus pixel is cropped from the left or
		// top (a 161-pixel scene in a 100-pixel view has offset -31: 31 pixels cropped on the left, 30 on the right).
		int32_t OffsetX = 0;
		int32_t OffsetY = 0;

		// True when the scene image is the view (equal sizes, so Scale 1 and no offset): the output stage records nothing.
		[[nodiscard]] bool IsIdentity() const { return ViewWidth == SceneWidth && ViewHeight == SceneHeight; }

		bool operator==(const RenderOutputMapping&) const = default;
	};

	// One SpriteRenderer to draw (M21, C21.1; Docs/Decisions/0032-m21-contract.md decisions 3 and 4), from render extraction.
	// The renderer resolves the sheet's frame (its texel rectangle and pivot) and the texture through the AssetManager and its
	// GpuResourceCache, so extraction never touches assets, and draws the sprite in the Sprites stage as one QuadBatcher quad
	// in render space (M68: relative to the snapshot's Origin; Asset/SpriteGeometry.h gives its corners from World),
	// depth-tested against the opaque meshes without writing depth.
	// A texture that is missing or fails to load (Texture, or the sheet's) draws its placeholder, the Missing checker, whole
	// over the sprite's quad (the frame's, or the placeholder's 64 x 64 texels centred); a sheet that is missing or fails to
	// load, or an out-of-range Frame, draws nothing (Scene/Components/SpriteRendererComponent.h states the one rule, which
	// picking and bounds follow).
	struct SpriteItem
	{
		glm::mat4 World = glm::mat4(1.0f); // the rendered (interpolated, §5.2) world matrix
		AssetHandle Sheet{};               // the sprite sheet; null draws Texture whole
		uint32_t Frame = 0;                // the index of the sheet's frame
		// The texture drawn whole when Sheet is null; null draws the built-in white square (engine://Textures/SpriteSquare).
		AssetHandle Texture{};
		glm::vec4 Color = glm::vec4(1.0f); // linear RGB, straight alpha; multiplies every texel
		bool FlipX = false;
		bool FlipY = false;
		float PixelsPerUnit = 16.0f; // texels per unit of the entity's local space
		// The sprite's sorting layer: its index in the project's SortingLayers.Layers (RenderExtractionRequest::SortingLayers),
		// 0 for an undeclared name.
		uint32_t SortingLayer = 0;
		int32_t OrderInLayer = 0;
		// C21.2 (decision 22): the sprite takes the view's 2D lights (Lights2D): each texel is multiplied by the light
		// accumulated at its pixel.
		bool Lit = false;
		// C21.2 (decision 21): a lit sprite's tangent-space normal map (a linear texture laid like the image's); null for the
		// flat normal. Unlit sprites ignore it.
		AssetHandle NormalMap{};
		UUID Entity{};
		uint32_t LayerMask = DefaultRenderLayerMask; // M52 (decision 3D): the entity's render layer
	};

	// M21 (C21.2; Docs/Decisions/0032-m21-contract.md decision 20): what a 2D light lights (Light2DComponent's Light2DType).
	enum class RenderLight2DType : uint8_t
	{
		Point,
		Global
	};

	// One Light2D to draw (C21.2, decision 22), from render extraction: the Lights2D pass adds its light into the view's light
	// accumulation (Renderer/Light2DShading.h states the formula), which lit sprites and tilemaps sample.
	struct Light2DItem
	{
		RenderLight2DType Type = RenderLight2DType::Point;
		// The rendered position in render space (M68: less the snapshot's Origin); a Point light lights in the plane
		// z = Position.z.
		glm::vec3 Position = glm::vec3(0.0f);
		glm::vec3 Color = glm::vec3(1.0f); // linear
		float Intensity = 1.0f;
		float Radius = 5.0f;  // Point: world units
		float Falloff = 0.5f; // Point: [0, 1]
		float Height = 1.0f;  // Point: world units above the lit plane, for normal-mapped sprites
		UUID Entity{};
	};

	// One TilemapRenderer to draw (C21.2, decision 24), from render extraction. The renderer resolves the tilemap, its
	// palette's sheets and their textures through its AssetManager and GpuResourceCache, as for sprites, and draws every
	// non-empty cell's tile as the sprite TilemapRendererComponent.h describes (world matrix World times the translation to
	// the cell's centre), in the Sprites stage through the QuadBatcher, in the tilemap's cell order: the chunks whose bounds
	// (the union of their tiles' quads) meet the view only. A tilemap that is missing or fails to load draws nothing.
	struct TilemapItem
	{
		glm::mat4 World = glm::mat4(1.0f); // the rendered (interpolated, §5.2) world matrix
		AssetHandle Tilemap{};
		glm::vec4 Color = glm::vec4(1.0f); // linear RGB, straight alpha; multiplies every tile's texels
		float PixelsPerUnit = 16.0f;
		uint32_t SortingLayer = 0; // as SpriteItem's
		int32_t OrderInLayer = 0;
		bool Lit = false;
		// Where the tilemap draws among the snapshot's sprites: before Sprites[DrawPosition] (after all of them at
		// Sprites.size()), the sprites and tilemaps forming one draw order sorted by (SortingLayer, OrderInLayer, canonical
		// entity order). Tilemaps of one DrawPosition draw in their order in Tilemaps.
		uint32_t DrawPosition = 0;
		UUID Entity{};
		uint32_t LayerMask = DefaultRenderLayerMask; // M52 (decision 3D): the entity's render layer
	};

	// M26 (C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 7): how a ParticleEmitter's particles are blended
	// (ParticleEmitterComponent::Blend).
	enum class RenderParticleBlend : uint8_t
	{
		Alpha,   // straight alpha, the emitter's particles back to front in the view
		Additive // added (colour times alpha), in any order
	};

	// M33 (Docs/Decisions/0048-m33-particle-look.md decision 3): how an emitter's particle quads are laid (ParticleLookComponent's
	// ParticleAlignment; Camera without a look).
	enum class RenderParticleAlignment : uint8_t
	{
		Camera,   // a square facing the camera, turned by the particle's Rotation
		Velocity, // stretched along the particle's Velocity across the view
		Flat      // a square in the emitter's plane (PlaneRight, PlaneUp), turned by the particle's Rotation
	};

	// M33 (Docs/Decisions/0048-m33-particle-look.md decision 6): what a particle's quad was drawn from in a view's render: its
	// position, size, angle and velocity (the stretch of a Velocity particle), from which the Particles pass lays its previous
	// corners for the motion vectors.
	struct ParticleDrawState
	{
		glm::vec3 Position = glm::vec3(0.0f);
		float Size = 0.1f;
		float Rotation = 0.0f;
		glm::vec3 Velocity = glm::vec3(0.0f);

		bool operator==(const ParticleDrawState&) const = default;
	};

	// One live particle to draw (decision 7): a quad in render space (M68: relative to the snapshot's Origin), by its emitter's
	// alignment (M33).
	struct ParticleItem
	{
		glm::vec3 Position = glm::vec3(0.0f); // render space, at the extraction's alpha between the particle's last two steps
		float Size = 0.1f;                    // the quad's side, metres
		// Linear RGB, straight alpha; multiplies the texture. M33: its RGB times the look's Intensity, so it may exceed 1.
		glm::vec4 Color = glm::vec4(1.0f);
		// M33 (Docs/Decisions/0048-m33-particle-look.md decisions 3 and 6), appended: the angle in radians (counter-clockwise as
		// seen) at the extraction's alpha between the particle's last two steps; its velocity in world space (metres per second,
		// a Local emitter's through its rendered world matrix), which a Velocity emitter stretches it along; the flipbook's
		// phase (OverLife: the particle's age over its lifetime as of its last step, below 1, times FrameCycles; Random: its
		// pick in [0, 1)), which the renderer turns into a frame of its emitter's range; its serial among its emitter's
		// emissions; and how the view's previous render drew it, matched by its emitter's entity and incarnation and its serial
		// (RenderViewHistory::Apply; empty for a particle that render did not draw, after a reset and in every snapshot no
		// history filled), from which the Particles pass lays its previous corners for the motion vectors.
		float Rotation = 0.0f;
		glm::vec3 Velocity = glm::vec3(0.0f);
		float FramePhase = 0.0f;
		uint64_t Serial = 0;
		std::optional<ParticleDrawState> Previous{};
	};

	// One ParticleEmitter's live particles (decision 7), from render extraction: RenderSnapshot::Particles[First, First +
	// Count). The Particles pass (the Sprites stage, after Lights2D) draws each emitter's particles as QuadBatcher quads with its
	// texture (the built-in particle texture, BuiltinAssetHandles::ParticleTexture, when null), depth-tested against SceneDepth
	// without writing it, in the order of ParticleEmitters; an Alpha emitter's particles back to front in the view (by view
	// depth, ties by index), an Additive one's in its order.
	struct ParticleEmitterItem
	{
		AssetHandle Texture{};
		RenderParticleBlend Blend = RenderParticleBlend::Alpha;
		uint32_t First = 0;
		uint32_t Count = 0;
		UUID Entity{};
		// M33 (Docs/Decisions/0048-m33-particle-look.md decisions 3 to 5), appended, from the emitter's ParticleLook (these
		// defaults without one, which draw as M26 did): the flipbook's sheet (null: Texture drawn whole), the first frame of
		// its range and its length (0: to the sheet's last frame), whether a particle cross-fades into the next frame
		// (OverLife's BlendFrames), the alignment, the stretch of a Velocity particle (seconds), the soft distance (metres; 0:
		// a hard cut) and, for Flat, the emitter's rendered local +X and -Z axes, normalized: the plane's right and up; then how
		// many times OverLife plays the range over a life (FrameCycles, so the last frame of the last play is held rather than
		// blended into the first), and the incarnation of the emitter's particle state (ParticleStateComponent::Incarnation),
		// which the view history matches with the serials, so a state made again never takes its predecessor's positions.
		AssetHandle Sheet{};
		uint32_t FirstFrame = 0;
		uint32_t FrameCount = 0;
		bool BlendFrames = false;
		RenderParticleAlignment Alignment = RenderParticleAlignment::Camera;
		float VelocityStretch = 0.1f;
		float SoftDistance = 0.0f;
		glm::vec3 PlaneRight = glm::vec3(1.0f, 0.0f, 0.0f);
		glm::vec3 PlaneUp = glm::vec3(0.0f, 0.0f, -1.0f);
		float FrameCycles = 1.0f;
		uint64_t Incarnation = 0;
		uint32_t LayerMask = DefaultRenderLayerMask; // M52 (decision 3D): the emitter entity's render layer
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3C), appended, from the emitter's ParticleLook (false and 0 without
		// one): whether the Particles pass lights its particles (ParticleLook's Lighting Lit) and Henyey-Greenstein's g of their
		// phase (Anisotropy).
		bool Lit = false;
		float Anisotropy = 0.0f;
	};

	// One IrradianceVolume to light with (M26, C26.1, R-GI-PROBE; decision 16), from render extraction: every effectively
	// enabled IrradianceVolume whose Data is set, in canonical entity order. The forward passes shade the diffuse indirect
	// term inside its box from its probes (Common/Probes.slang), the renderer resolving Data through its GpuResourceCache.
	struct IrradianceVolumeItem
	{
		glm::mat4 World = glm::mat4(1.0f); // the rendered world matrix; the box is Size centred on its origin, in its axes
		glm::vec3 Size = glm::vec3(10.0f, 4.0f, 10.0f);
		AssetHandle Data{};
		float Intensity = 1.0f;
		float BlendDistance = 1.0f;
		UUID Entity{};
	};

	// One ReflectionProbe to reflect (decision 16), from render extraction: every effectively enabled ReflectionProbe whose
	// Data is set, in canonical entity order. Data is an Environment; the forward passes sample its prefiltered specular cube
	// inside the box (box-projected with BoxProjection), and SSR falls back to it.
	struct ReflectionProbeItem
	{
		glm::mat4 World = glm::mat4(1.0f); // the rendered world matrix; the box is Size centred on its origin, in its axes
		glm::vec3 Size = glm::vec3(10.0f, 5.0f, 10.0f);
		AssetHandle Data{};
		bool BoxProjection = true;
		float Intensity = 1.0f;
		float BlendDistance = 1.0f;
		UUID Entity{};
	};

	// One material layer of a TerrainItem (TerrainComponent's TerrainLayer).
	struct TerrainLayerItem
	{
		AssetHandle BaseColorMap{}; // null: white
		AssetHandle NormalMap{};    // null: flat
		glm::vec3 Tint = glm::vec3(1.0f);
		float Tiling = 4.0f;
		float Roughness = 0.9f;
		float Metallic = 0.0f;
		bool Triplanar = false; // M54 (decision 3F): drawn from the side past the terrain's TriplanarSlope
	};

	// One Terrain to draw (M26, C26.1, C-TERR; decision 22), from render extraction: every effectively enabled Terrain whose
	// Heightfield is set, in canonical entity order. The renderer resolves the heightfield and the splat map through its
	// GpuResourceCache and draws the terrain's LOD chunks (Renderer/TerrainLod.h) in TerrainDepthNormal (the prepass's
	// targets, picking included) and TerrainForward (lit by M23's light loop and the probes), with Asset/TerrainGeometry.h's
	// placement; a heightfield that is missing or fails to load draws nothing. It has no PreviousWorld (the view's history
	// keeps the mesh items' only): TerrainDepthNormal writes the camera's motion alone to SceneVelocity, as for an item whose
	// world did not change, so a terrain that moves (under a moving parent, or moved by a script) ghosts under TAA, a kept
	// limit (decision 22, Backlog §6).
	struct TerrainItem
	{
		glm::mat4 World = glm::mat4(1.0f); // the rendered world matrix; the terrain spans [0, Size.x] x [0, Size.y] in local XZ
		AssetHandle Heightfield{};
		glm::vec2 Size = glm::vec2(64.0f);
		float HeightScale = 16.0f;
		std::vector<TerrainLayerItem> Layers{}; // at most MaxTerrainLayers (eight); empty draws one white layer
		AssetHandle SplatMap{};                 // null: the first layer alone
		bool ReceiveShadows = true;
		float LodBias = 1.0f;
		UUID Entity{};
		uint32_t PickId = 0;                         // 0: not pickable; otherwise PickTable[PickId - 1] is Entity, as a mesh item's
		uint32_t LayerMask = DefaultRenderLayerMask; // M52 (decision 3D): the entity's render layer
		// M54 (decision 3): whether the terrain casts into its lights' shadow maps (TerrainShadows), the weights of layers 4 to 7
		// (null: none), its shadow chunks' levels past the view's (TerrainComponent::ShadowLodOffset) and the slope in degrees
		// past which its Triplanar layers blend to their side projections.
		bool CastShadows = true;
		AssetHandle SplatMap2{};
		uint32_t ShadowLodOffset = 0;
		float TriplanarSlope = 50.0f;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): false when the entity or an ancestor holds the tag
		// NoDecals, as a mesh item's.
		bool ReceiveDecals = true;
	};

	// M32 (Docs/Decisions/0047-m32-fog-ssr.md decisions 3 and 4): the scene's FogComponent, from render extraction: the first
	// effectively enabled one in canonical order (it is unique per scene), with Enabled set; Enabled false (the defaults) when
	// the scene has none, which renders exactly as a renderer without fog did. The renderer fogs a Lit view with a camera
	// (Renderer/Fog.h: the model, the passes it reaches; Shared/FogConstants.h: the constants); lighting.bake's probe
	// captures turn it off (Renderer/ProbeCapture.h). The members are the component's (Scene/Components/FogComponent.h); colours are linear.
	struct RenderFog
	{
		bool Enabled = false;
		glm::vec3 Color = glm::vec3(0.5f, 0.55f, 0.6f);
		float AmbientTint = 0.0f;
		float Density = 0.02f;      // per metre of view depth
		float StartDistance = 0.0f; // metres of view depth
		float MaxOpacity = 1.0f;    // [0, 1]
		float HeightDensity = 0.0f; // per metre at BaseHeight
		float HeightFalloff = 0.5f; // per metre of height
		float BaseHeight = 0.0f;    // world metres
		// A multiple of the glow light's Color * Intensity (GetSkyGlowLight: an enabled Sky's Sun, else the first directional
		// light).
		float SunGlow = 0.0f;
		float SunGlowExponent = 8.0f;
		bool FogSkybox = true;
	};

	// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3A): a VolumetricFog's quality (Scene's VolumetricFogQuality):
	// the froxel's size in view pixels and the volume's slices (Renderer/VolumetricFog.h's grid). M66
	// (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3A): Ultra appended.
	enum class RenderVolumetricFogQuality : uint8_t
	{
		Low,    // 16-pixel froxels, 64 slices
		Medium, // 8-pixel froxels, 64 slices
		High,   // 8-pixel froxels, 128 slices
		Ultra   // 4-pixel froxels, 64 slices
	};

	// M64 (decision 3A): the bounds of the VolumetricFog component's fields (Scene/Components/VolumetricFogComponent.h), which
	// its registration enforces and MakeVolumetricFogConstants clamps to (Renderer/VolumetricFog.h).
	inline constexpr float MinVolumetricFogMaxDistance = 10.0f;   // metres of view depth
	inline constexpr float MaxVolumetricFogMaxDistance = 1000.0f; // metres of view depth
	inline constexpr float MaxVolumetricFogAnisotropy = 0.9f;     // |g|
	inline constexpr float MaxVolumetricFogIntensity = 100.0f;    // SunIntensity and LightIntensity

	// M64 (Docs/Decisions/0086-m64-volumetric-light.md decisions 3B and 3C; ADR 0060's phase 12 ledger: after RenderFog): the
	// VolumetricFog on the entity whose Fog the view takes (RenderSnapshot::Fog), with Enabled set; Enabled false (the defaults)
	// without one, or without a Fog, and in probe captures (Renderer/ProbeCapture.h). A Lit main view with a camera outside the
	// wireframe whose fog is enabled lights the Fog's medium in a froxel volume out to MaxDistance (Renderer/VolumetricFog.h);
	// mirror views and texture views keep the analytic fog. The members are the component's.
	struct RenderVolumetricFog
	{
		bool Enabled = false;
		RenderVolumetricFogQuality Quality = RenderVolumetricFogQuality::Medium;
		float MaxDistance = 150.0f;  // metres of view depth
		float Scattering = 1.0f;     // [0, 1], the share of the extinction that scatters the lights
		float Anisotropy = 0.3f;     // Henyey-Greenstein's g toward the eye
		float SunIntensity = 1.0f;   // the directional lights' in-scatter multiplier
		float LightIntensity = 1.0f; // the point and spot lights' in-scatter multiplier

		bool operator==(const RenderVolumetricFog&) const = default;
	};

	// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the bounds of PlanarReflectionItem::ResolutionScale, the
	// PlanarReflection component's field (Scene/Components/PlanarReflectionComponent.h), and its default.
	inline constexpr float MinPlanarReflectionResolutionScale = 0.25f;
	inline constexpr float MaxPlanarReflectionResolutionScale = 1.0f;
	inline constexpr float DefaultPlanarReflectionResolutionScale = 0.5f;

	// One PlanarReflection to render (M42, decision 3), from render extraction: every effectively enabled entity that holds a
	// PlanarReflection and a MeshRenderer that is Visible with a mesh, in canonical entity order, in every view (an edit
	// scene's included). World is the rendered world matrix its mesh item draws at; the plane passes through the local point
	// Normal * Offset with the local normal Normal (the component's, normalized by the renderer; a zero or non-finite one
	// renders no reflection), facing its reflecting side, and the renderer takes it into the world through World
	// (Renderer/PlanarReflections.h: ComputePlanarReflectionPlane), so a non-uniform scale is handled and a moving glass is
	// followed. ResolutionScale, in [MinPlanarReflectionResolutionScale, MaxPlanarReflectionResolutionScale], sizes the
	// reflection's target from the view's scene resolution. The renderer
	// reflects in the plane the draws of every mesh item but the reflection's own Entity, whose draws sample the reflection
	// (§8.3, "Planar reflections"); lighting.bake's captures clear the list (Renderer/ProbeCapture.h).
	struct PlanarReflectionItem
	{
		glm::mat4 World = glm::mat4(1.0f);
		glm::vec3 Normal = glm::vec3(0.0f, 0.0f, 1.0f);
		float Offset = 0.0f;
		float ResolutionScale = DefaultPlanarReflectionResolutionScale;
		UUID Entity{};
	};

	// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): the scene's Sky component (Scene/Components/SkyComponent.h),
	// from render extraction (Scene/SkyExtraction.h): the scene's one effectively enabled Sky, with Enabled set, in every view (an
	// edit scene's at SimulationTime 0); Enabled false (the defaults) when the scene has none, which renders exactly as a
	// renderer without a sky did. The members up to CloudSpeed are the component's (colours linear, angles degrees); the rest
	// are the resolved roles (ResolveSkyLights below):
	//   - SunLight: the index in RenderSnapshot::Lights of the directional light whose Entity is Sun, or of the first directional
	//     light for a null Sun; empty when there is none. SunLightColor: that light's Color as authored (with its Intensity, the
	//     sun's illuminance the atmosphere scatters), which ApplySkyLightDriving starts from, so driving is idempotent.
	//   - MoonLight and MoonLightColor: likewise for the directional light whose Entity is Moon (empty for a null Moon, a Moon
	//     that is the Sun's entity, or one that holds no light). HasMoon and MoonDirection (unit, toward the moon: the Moon's
	//     local +Z, the opposite of its light's Direction): a Moon entity that is enabled and not the Sun's, taken from its
	//     light, else from its rendered world matrix by render extraction.
	// The renderer draws the sky in a Lit view whose camera clears to the skybox and lights the view from it in the
	// Environment's place (Renderer/SkyLighting.h); its Sun owns the fog's glow and its Sun and Moon the cascades
	// (Renderer/SkyAtmosphere.h: GetSkyGlowLight, OrderShadowCandidates).
	struct RenderSky
	{
		bool Enabled = false;
		UUID Sun{};
		UUID Moon{};
		float Intensity = 1.0f;
		bool DriveLights = true;
		float Haze = 1.0f;
		float Overcast = 0.0f;
		glm::vec3 GroundAlbedo = glm::vec3(0.3f);
		float SunDisc = 1.0f;
		float MoonSize = 0.52f; // degrees
		float Stars = 1.0f;
		float Latitude = 45.0f;  // degrees
		float NorthAngle = 0.0f; // degrees about +Y from -Z
		float Clouds = 0.0f;
		glm::vec2 CloudSpeed = glm::vec2(5.0f, 0.0f); // metres per second, world XZ
		double SimulationTime = 0.0;                  // the request's (RenderExtractionRequest::SimulationTime), seconds; 0 in edit scenes
		UUID Entity{};                                // the Sky's entity
		std::optional<uint32_t> SunLight{};
		glm::vec3 SunLightColor = glm::vec3(1.0f);
		std::optional<uint32_t> MoonLight{};
		glm::vec3 MoonLightColor = glm::vec3(1.0f);
		bool HasMoon = false;
		glm::vec3 MoonDirection = glm::vec3(0.0f, 1.0f, 0.0f);
	};

	// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3G): the scene's Wind component
	// (Scene/Components/WindComponent.h), from render extraction: the effectively enabled one (Scene/Wind.h's FindSceneWind),
	// its fields as they are with Enabled set, and Time, the request's SimulationTime (the world clock's rendered time in play,
	// 0 at edit time and in bakes); Enabled false (the defaults) without one. The renderer turns it into the view's
	// WindConstants (Shared/WindConstants.h), which bend, sway and flutter the meshes whose material has wind enabled.
	struct RenderWind
	{
		bool Enabled = false;
		glm::vec3 Direction = glm::vec3(1.0f, 0.0f, 0.0f);
		float Strength = 5.0f;      // m/s
		float GustStrength = 3.0f;  // m/s
		float GustFrequency = 0.2f; // Hz
		float Turbulence = 0.25f;
		double Time = 0.0; // seconds

		bool operator==(const RenderWind&) const = default;
	};

	// M61 (Docs/Decisions/0082-m61-weather.md decision 3D; ADR 0060's phase 11 ledger: after M46's RenderWind): the most drops
	// a Weather draws (Rate 1) and the most splash slots (Rate 1, Rain with Splashes), the GPU path's counts (ADR 0060 decision
	// 9), here so that Scene and Renderer share them.
	inline constexpr uint32_t MaxPrecipitationDrops = 65536;
	inline constexpr uint32_t MaxPrecipitationSplashes = 4096;

	// M61: what a Weather lets fall (WeatherComponent::Precipitation).
	enum class RenderPrecipitation : uint8_t
	{
		None,
		Rain,
		Snow
	};

	// M61 (decision 3G): the scene's Weather component (Scene/Components/WeatherComponent.h), from render extraction: the
	// effectively enabled one (Scene/Weather.h's FindSceneWeather), its fields as they are with Enabled set, Time, the request's
	// SimulationTime (the world clock's rendered time in play, 0 at edit time and in bakes), and its entity; Enabled false (the
	// defaults) without one. The renderer turns it into the view's WeatherConstants (Shared/WeatherConstants.h), which the
	// Precipitation pass draws, the PrecipitationOcclusion face is drawn for and the surface functions wet with.
	struct RenderWeather
	{
		bool Enabled = false;
		RenderPrecipitation Precipitation = RenderPrecipitation::Rain;
		float Rate = 0.5f;
		float Area = 25.0f;     // metres, the box's half side
		float FallSpeed = 9.0f; // m/s
		float DropLength = 0.4f;
		float DropWidth = 0.01f;
		glm::vec4 Color = glm::vec4(1.0f, 1.0f, 1.0f, 0.25f);
		bool Splashes = true;
		float SplashSize = 0.15f;
		float Wetness = 0.0f;
		uint32_t Seed = 0;
		double Time = 0.0; // seconds
		UUID Entity{};

		bool operator==(const RenderWeather&) const = default;
	};

	// M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: after M46's RenderWind): the most waves a water sums,
	// the Water component's bound (Scene/Components/WaterComponent.h) and the wave function's (Physics/WaterWaves.h:
	// MaxWaterSurfaceWaves, which equals it), here so that Scene and Renderer share it.
	inline constexpr uint32_t MaxWaterWaves = 8;

	// What a WaterItem covers (the WaterShape of Scene/Components/WaterComponent.h).
	enum class RenderWaterShape : uint8_t
	{
		Ocean,    // unbounded in X and Z, the scene's one Ocean
		Rectangle // Size along local X and Z centred on World's origin, from Depth below the base to Headroom above it
	};

	// One wave of a WaterItem, resolved by Physics/WaterWaves.h's ResolveWaterSurface: its world unit direction (x, z), wave
	// number k (rad/m), amplitude (m, the water's WaveScale applied), steepness Q (scaled by the fold limit) and phase at the
	// view's time (radians in [0, 2 pi): ComputeWaterWavePhases at RenderExtractionRequest::SimulationTime). A particle at rest
	// at world (x, z) = x0 is displaced to x0 + Q A D cos(th) horizontally and A sin(th) above the base, with
	// th = k dot(D, x0 - origin) + Phase, origin the XZ of World's translation.
	struct WaterWaveItem
	{
		glm::vec2 Direction = glm::vec2(1.0f, 0.0f);
		float WaveNumber = 0.0f;
		float Amplitude = 0.0f;
		float Steepness = 0.0f;
		float Phase = 0.0f;
	};

	// One water to draw (M47, decision 3), from render extraction: every effectively enabled Water but a second Ocean, in
	// canonical entity order, in every view (an edit scene's included, at time 0), at the rendered world matrix (so a tide
	// written in the fixed step moves smoothly). The base height is World's translation's Y and only its yaw orients the
	// water; a Rectangle's footprint is Size times World's X and Z column lengths. The renderer draws it in the Forward stage's
	// Water pass and fogs the view under it in HdrPost's Underwater pass (Architecture §8.3 "Water"); lighting.bake's captures
	// clear the list (Renderer/ProbeCapture.h) and M42's mirror views never draw it. The look members are the component's;
	// colours are linear.
	struct WaterItem
	{
		glm::mat4 World = glm::mat4(1.0f);
		RenderWaterShape Shape = RenderWaterShape::Ocean;
		glm::vec2 Size = glm::vec2(20.0f); // Rectangle: local X and Z extent
		float Depth = 5.0f;                // Rectangle: metres below the base
		float Headroom = 10.0f;            // Rectangle: metres above the base
		std::array<WaterWaveItem, MaxWaterWaves> Waves{};
		uint32_t WaveCount = 0; // the first WaveCount of Waves are summed; 0 is a calm surface
		glm::vec3 ShallowColor = glm::vec3(0.10f, 0.55f, 0.50f);
		glm::vec3 DeepColor = glm::vec3(0.01f, 0.07f, 0.12f);
		float Clarity = 4.0f; // metres
		float Roughness = 0.05f;
		float RefractionStrength = 0.3f;
		float FoamAmount = 0.5f;
		float ShoreFoamDepth = 0.5f; // metres
		float DetailNormalStrength = 0.5f;
		float DetailScale = 4.0f; // metres
		// The detail normals' offset at the view's time: DetailDrift * time in the water's local X and Z, each wrapped into
		// [0, WaterDetailCommonPeriod x DetailScale) in double precision (WrapWaterDetailDrift; M68).
		glm::vec2 DetailOffset = glm::vec2(0.0f);
		glm::vec3 UnderwaterColor = glm::vec3(0.07f, 0.30f, 0.33f);
		float UnderwaterVisibility = 15.0f; // metres
		AssetHandle NormalMap{};            // null: the built-in WaterNormal
		AssetHandle FoamTexture{};          // null: the built-in WaterFoam
		// The item's World and wave phases at the view's previous rendered frame, for motion vectors: extraction leaves them
		// empty, and the view's RenderViewHistory fills them by Entity (empty for a water it did not see then, and after a
		// reset), as a mesh item's PreviousWorld.
		std::optional<glm::mat4> PreviousWorld{};
		std::optional<std::array<float, MaxWaterWaves>> PreviousPhases{};
		UUID Entity{};
		uint32_t PickId = 0; // 0: not pickable; otherwise PickTable[PickId - 1] is Entity, after the terrains'
		// M52 (decision 3D): the entity's render layer; a water the view's camera leaves out is no planar candidate either.
		uint32_t LayerMask = DefaultRenderLayerMask;
	};

	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3H): the water's three detail layers' common period, in
	// DetailScale (Passes/Water.slang): the first layer's tile is DetailScale, the foam's twice it (WaterFoamTiling), and the
	// second layer, scaled by 1.7 and drifting at 0.75 of the first's, turns by (0.8, 0.6), so a shift of 34 DetailScale moves
	// the first by 34 tiles, the foam by 17, the second's drift by 15 and its turned frame by (16p - 12q, 12p + 16q) tiles for
	// a shift of (34p, 34q) DetailScale: whole tiles of every layer, which a wrap or a lattice step therefore never shows.
	inline constexpr double WaterDetailCommonPeriod = 34.0;

	// M68 (decision 3H, the drift's wrap fix): the detail drift of `speed` (m/s) at `time` (s) for a water of `detailScale`
	// (m): speed x time wrapped into [0, WaterDetailCommonPeriod x detailScale) in double, rounded once (0 where it rounds up to
	// the period, or for a non-finite or non-positive input). Before M68 it wrapped at detailScale, where the foam and the
	// second layer jumped by 0.5 and 0.44 of their tiles. Pure.
	[[nodiscard]] float WrapWaterDetailDrift(float speed, float detailScale, double time);

	// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3A and 3D; ADR 0060's phase-9 ledger: after
	// M49's foliage types): the bounds of a CameraTarget, shared by its registration and the renderer: a texture view's width
	// and height in pixels, and the largest UpdateInterval.
	inline constexpr uint32_t MinTextureViewSize = 16;
	inline constexpr uint32_t MaxTextureViewSize = 2048;
	inline constexpr uint32_t MaxTextureViewInterval = 60;

	// M52 (decision 3G): CameraTargetPath, without including Scene.
	enum class RenderTextureViewPath : uint8_t
	{
		Simple, // the view's post without GTAO, SSR, bloom, TAA or FXAA; no shadows or planar reflections
		Full    // the view's post with the texture view's own TAA and exposure history, shadows and planar reflections
	};

	struct RenderSnapshot;

	// M52 (decision 3D): one texture view of the snapshot: a camera with a CameraTarget whose image a drawn raw image shows
	// (UiDrawItem::TextureView indexes it). Camera is the target camera's CameraData at its rendered pose, made for Width x
	// Height with its LayerMask, its temporal inputs empty (the renderer's texture view keeps its own camera history). A
	// renderer draws the first MaxTextureViewsPerView of them (Renderer/TextureViews.h), each on its interval.
	struct TextureViewItem
	{
		CameraData Camera{};         // M68: in the render space of Snapshot when it is set, else of the parent snapshot
		uint32_t Width = 256;        // MinTextureViewSize to MaxTextureViewSize
		uint32_t Height = 256;       // MinTextureViewSize to MaxTextureViewSize
		uint32_t UpdateInterval = 1; // 1 to MaxTextureViewInterval
		RenderTextureViewPath Path = RenderTextureViewPath::Simple;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3J): null, the view renders its parent's snapshot;
		// set, a snapshot of its own (a camera farther than RenderTextureViewOwnOriginDistance from the parent's Origin): a full
		// extraction from its camera at its own Origin, without texture views or Screen UI, which the view renders instead.
		Ref<const RenderSnapshot> Snapshot{};
	};

	// M49 (Docs/Decisions/0068-m49-scatter.md decision 3E): one layer of a Foliage as its instances draw: the FoliageLayer's
	// look and distance (Scene/Components/FoliageComponent.h), its placement rules and collider left out. A null Mesh draws
	// nothing.
	struct FoliageLayerItem
	{
		AssetHandle Mesh{};
		std::vector<AssetHandle> Materials{}; // one slot per submesh; a missing or null slot uses the mesh's default
		bool CastShadows = true;
		bool ReceiveShadows = true;
		MeshDrawDistance Distance{}; // the layer's CullDistance (0: the mesh's own), LodBias, ShadowLodOffset and FadeWidth

		bool operator==(const FoliageLayerItem&) const = default;
	};

	// M49 (decision 3E): one Foliage to draw, from render extraction: every effectively enabled Foliage with Instances, in
	// canonical entity order, in every view, at its entity's rendered world matrix. Instances names the .foliage asset of its
	// instances in the terrain's local space; the renderer reads it through its GpuResourceCache (GetFoliage) and draws layer
	// k's instances with Layers[k] (a layer the item lacks draws none).
	struct FoliageItem
	{
		UUID Entity{};
		AssetHandle Instances{};
		glm::mat4 World = glm::mat4(1.0f);
		std::vector<FoliageLayerItem> Layers{};
		// M52, at its merge (the LayerMask rule, ADR 0060 decision 2;
		// Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 7): the Foliage entity's render layer
		// (ResolveRenderLayerMask), which every instance takes: the renderer sets it on each of the item's cells and
		// their items (Renderer/RenderFoliage.h), so the layer filter of the static path leaves the whole scatter out
		// of a camera whose layers miss it.
		uint32_t LayerMask = DefaultRenderLayerMask;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): false when the Foliage entity or an ancestor holds the
		// tag NoDecals, which every instance takes as the LayerMask (Renderer/RenderFoliage.h).
		bool ReceiveDecals = true;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): World's translation is relative to Cell times
		// StaticCellSize (the Foliage's precise rendered translation less it, in [0, StaticCellSize) on each axis), so the item,
		// which the renderer caches by its bits, does not change with the snapshot's Origin; (0, 0, 0): World is absolute.
		glm::ivec3 Cell = glm::ivec3(0);
	};

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decisions 3D and 3E): a view draws at most MaxDecalsPerView decals, the
	// most important (Renderer/DecalPrepare.h), and the decals of at most MaxDecalMaterials materials at once.
	inline constexpr uint32_t MaxDecalsPerView = 1024;
	inline constexpr uint32_t MaxDecalMaterials = 16;

	// M59 (decision 3D): what a decal blends into the surface, the bits of DecalItem::Affect (the Decal's and DecalSet's Affect
	// flags).
	enum class DecalAffect : uint32_t
	{
		None = 0,
		BaseColor = 1, // the material's base colour
		Normal = 2,    // its normal map, reoriented on the surface's normal
		Roughness = 4, // its roughness and metallic
		Emissive = 8,  // its emission
		All = 15
	};

	template<>
	inline constexpr bool EnableFlagOperators<DecalAffect> = true;

	// M59 (decision 3D): one decal to draw, from render extraction: every effectively enabled Decal with a Material, then each
	// effectively enabled DecalSet's live placements oldest first, in canonical order of their entities (RenderSnapshot::Decals).
	// World maps the unit box [-0.5, 0.5]^3 onto the decal's box: a Decal's rendered world matrix times its Size, a placement's
	// position, rotation and size; the box projects along its -Y. Opacity is after the fades by time (a placement's in, out and
	// recycle fades, DecalSets.h); the fades by angle (degrees) and distance (metres, 0 and 0: none) are the renderer's.
	struct DecalItem
	{
		glm::mat4 World = glm::mat4(1.0f);
		AssetHandle Material{};
		float Opacity = 1.0f;
		float AngleFadeStart = 60.0f;
		float AngleFadeEnd = 80.0f;
		float FadeDistanceStart = 0.0f;
		float FadeDistanceEnd = 0.0f;
		int32_t SortOrder = 0;
		uint32_t Affect = static_cast<uint32_t>(DecalAffect::All); // DecalAffect bits
		UUID Entity{};
		uint64_t Serial = 0;                         // a DecalSet placement's serial; 0 for a Decal
		uint32_t LayerMask = DefaultRenderLayerMask; // the entity's render layer
	};

	// M59 (decision 3G): how a trail's ribbon is laid (TrailComponent's TrailAlignment) and how its texture runs along it
	// (TrailTextureMode).
	enum class RenderTrailAlignment : uint8_t
	{
		Camera, // each segment's width across the view direction
		Surface // each segment's width across SurfaceNormal
	};

	enum class RenderTrailTextureMode : uint8_t
	{
		Stretch, // once over the trail, head (V 0) to tail (V 1)
		Tile     // repeating every TileLength metres from the head
	};

	// M59 (decision 3D): one Trail to draw, from render extraction: every effectively enabled Trail with at least one recorded
	// point (a play scene's: edit scenes hold no points), in canonical order (RenderSnapshot::Trails). Its points are
	// RenderSnapshot::TrailPoints[First, First + Count), the head (its entity's rendered position) first. The Particles pass draws
	// the trails after every emitter's particles, unlit and fogged (Renderer/TrailPlan.h).
	struct TrailItem
	{
		UUID Entity{};
		uint32_t First = 0;
		uint32_t Count = 0;
		AssetHandle Texture{}; // null: white
		RenderParticleBlend Blend = RenderParticleBlend::Alpha;
		RenderTrailAlignment Alignment = RenderTrailAlignment::Camera;
		glm::vec3 SurfaceNormal = glm::vec3(0.0f, 1.0f, 0.0f); // normalized (Surface)
		RenderTrailTextureMode TextureMode = RenderTrailTextureMode::Stretch;
		float TileLength = 1.0f;
		uint32_t LayerMask = DefaultRenderLayerMask; // the entity's render layer
	};

	// M59 (decision 3D): one point of a trail's ribbon, head first: its position in render space (M68: relative to the
	// snapshot's Origin), its width (Width times the WidthKeys' factor) and colour (Color times the ColorKeys' colour, RGB
	// times Intensity, straight alpha) at its age or its distance from the head over the trail's length (CurveAxis), and its
	// distance from the head along the trail, metres.
	struct TrailPointItem
	{
		glm::vec3 Position = glm::vec3(0.0f);
		float Width = 0.5f;
		glm::vec4 Color = glm::vec4(1.0f);
		float Distance = 0.0f;
	};

	// One view's render snapshot (§8.2). Vectors are in canonical entity order (§5.1), so a snapshot of a deterministic scene
	// is deterministic; Sprites (M21) are in draw order instead.
	struct RenderSnapshot
	{
		// The containers allocate from the default memory resource (see the file comment).
		RenderSnapshot() = default;
		// M18 (R-ARENA, decision 9): the containers allocate from `resource` (not null, asserted), which outlives the snapshot;
		// a host measures or uses a per-frame arena through it. Copies allocate from the default resource.
		explicit RenderSnapshot(std::pmr::memory_resource* resource);

		// False when the view has no camera (a game view of a scene without a primary camera): the renderer then clears to
		// the default ClearColor and draws nothing but screen texts (M8, TextRenderInputs::HasCamera).
		bool HasCamera = false;
		CameraData Camera{};
		std::pmr::vector<MeshDrawItem> Meshes{};
		std::pmr::vector<LightData> Lights{};
		RenderEnvironment Environment{};
		PostProcessSettings Post{};
		// The interpolation alpha the poses were extracted at (§5.2): the frame's Alpha for the game view (1 for ManualClock
		// frames and lockstep ticks); PlaySession::GetViewAlpha for a view of the play scene between ticks (screenshots: 1
		// while paused, in lockstep or after a ManualClock frame, otherwise the last frame's Alpha); 1 for an edit scene. Read
		// by the FeatureTest Timing suite (Test.GetLastExtraction, M13).
		float Alpha = 1.0f;
		// M8: every effectively enabled TextComponent with non-empty Text, in canonical entity order (screen and world texts
		// together; the text pass draws the world ones, depth-tested, then the screen ones, §8.3 pass 14).
		std::pmr::vector<TextItem> Texts{};
		// M8: the ordinary debug primitives of this view (DebugDrawList.h): M13's scripts through the session's persistent list,
		// the editor's gizmos. Extraction leaves it empty; its producers append to it. The AO, ShadowCascades, Overdraw and
		// LightCount data views leave it out (ADR 0017).
		DebugDrawList DebugDraw{};
		// M9: the view's annotations (Scene/RenderAnnotations.h: entity labels, bounds, axes and collider outlines, for a capture
		// or the editor's viewport options). Drawn in every debug view after DebugDraw, data views included.
		DebugDrawList AnnotationDraw{};
		// M8: what the forward passes output; Lit except a viewport.screenshot with "debugView" or the editor's debug view.
		RenderDebugView DebugView = RenderDebugView::Lit;
		// M9: assigned once in canonical mesh-entity order before visibility culling; no duplicate or invalid UUIDs.
		std::pmr::vector<UUID> PickTable{};
		RenderViewFlags Flags = RenderViewFlags::None;
		std::vector<UUID> SelectedEntities{}; // copied, canonicalized; unknown ids ignored; never component references
		RenderAnnotations Annotations{};
		RenderQualitySettings Quality{};
		std::pmr::vector<RenderIcon> Icons{};
		uint64_t FrameIndex = 0;    // host frame for nonblocking timings; capture hosts use their own sequence
		uint64_t SceneRevision = 0; // opaque host revision stamped alongside FrameIndex before Render, echoed by picking
		// M18 (C18.1): the output stage (RenderOutputSettings); the default renders the scene at the view's size.
		RenderOutputSettings Output{};
		// M21 (C21.1, Docs/Decisions/0032-m21-contract.md decision 4): every effectively enabled SpriteRenderer, in draw order:
		// sorted by (SortingLayer, OrderInLayer), ties in canonical entity order (a stable sort of the canonical list), so the
		// Sprites stage draws them back to front exactly in this order.
		std::pmr::vector<SpriteItem> Sprites{};
		// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 24): every effectively enabled TilemapRenderer with a
		// Tilemap, in draw order (sorted as Sprites, each placed among them by its DrawPosition).
		std::pmr::vector<TilemapItem> Tilemaps{};
		// M21 (C21.2, decision 22): every effectively enabled Light2D, in canonical entity order, the order the Lights2D pass
		// adds them in.
		std::pmr::vector<Light2DItem> Lights2D{};
		// M22 (C22.1, Docs/Decisions/0033-m22-contract.md decision 7): the view's UI (UiDrawList.h): every effectively enabled
		// canvas laid out at the scene resolution of Output (the view's size by default), its visible elements' images and
		// texts in draw order, and a capture's UI annotations; empty without a canvas, and in the editor's scene view, which
		// draws no Screen canvas, but for C22.3's World canvases (ExtractRenderSnapshot). The Ui pass draws it after game
		// Text in the SceneOverlay stage; the data views (AO, ShadowCascades, Overdraw) show none, as they show no Text.
		UiDrawList Ui{};
		// M26 (C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 7), in ADR 0028's phase-3 ledger's order after Ui: the
		// play scene's live particles (an edit scene has none), per emitter in canonical entity order, drawn in a Lit view by the
		// Particles pass (the data views and the Overdraw view draw none, as they draw no sprites).
		std::pmr::vector<ParticleEmitterItem> ParticleEmitters{};
		std::pmr::vector<ParticleItem> Particles{};
		// M26 (C26.1, R-GI-PROBE; decision 16): the probes the forward passes light and reflect with.
		std::pmr::vector<IrradianceVolumeItem> IrradianceVolumes{};
		std::pmr::vector<ReflectionProbeItem> ReflectionProbes{};
		// M26 (C26.1, C-TERR; decision 22): the terrains, drawn in TerrainDepthNormal and TerrainForward. A pickable terrain's
		// PickId follows the meshes' in PickTable.
		std::pmr::vector<TerrainItem> Terrains{};
		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 4; ADR 0042's phase-5 ledger: new members after Terrains): the scene's
		// fog, drawn by the forward passes, the terrains, the skybox, the SSR composite and the Sprites stage's quads of a Lit view.
		RenderFog Fog{};
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3; its ledger: after the fog): the planar reflections of
		// the view, each rendered by the Forward stage's PlanarReflections pass for a Lit view outside the wireframe, at most
		// MaxPlanarReflectionsPerView of them (Renderer/PlanarReflections.h).
		std::pmr::vector<PlanarReflectionItem> PlanarReflections{};
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3; phase 8's ledger: after the planar reflections): the
		// scene's static set (Renderer/RenderStaticSet.h), shared between snapshots and immutable; null when the scene holds no
		// Static. Its items are not in Meshes, which keeps the dynamic items.
		Ref<const RenderStaticSet> StaticSet{};
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger: after M43's StaticSet): the
		// scene's sky, drawn by the Forward stage's Sky pass in the Skybox's place and lighting the view in the Environment's
		// (Renderer/SkyLighting.h).
		RenderSky Sky{};
		// M46 (decision 3G; ADR 0060's phase-8 ledger: after M43's StaticSet and M45's Sky): the scene's wind.
		RenderWind Wind{};
		// M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: after M46's Wind): the waters of the view, drawn
		// by the Forward stage's Water pass and fogged under by HdrPost's Underwater pass in a Lit view with a camera outside the
		// wireframe. A pickable water's PickId follows the terrains' in PickTable.
		std::pmr::vector<WaterItem> Waters{};
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3E; phase 9's ledger: after M47's Waters): the scene's scatters, one
		// item per effectively enabled Foliage with Instances, in canonical order; the renderer draws their instances as static
		// cells (Renderer/RenderFoliage.h), so they take static pick ids and no entry of PickTable.
		std::pmr::vector<FoliageItem> Foliage{};
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3D; ADR 0060's phase-9 ledger: after M49's
		// Foliage, the last member): one item per effectively enabled camera with a CameraTarget that a drawn raw image names
		// (UiDrawItem::TextureView indexes it), in canonical order of the cameras, each once. The renderer renders the first
		// four into images its Ui pass samples (Renderer/TextureViews.h); a camera nothing shows renders nothing.
		std::pmr::vector<TextureViewItem> TextureViews{};
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D; ADR 0060's phase 11 ledger: after M52's TextureViews):
		// the view's decals (DecalItem: the Decals, then each DecalSet's live placements, in canonical order of their entities),
		// trails (TrailItem, in canonical order) and the trails' points (TrailPointItem, each trail's run head first). Probe
		// captures clear all three (Renderer/ProbeCapture.h).
		std::pmr::vector<DecalItem> Decals{};
		std::pmr::vector<TrailItem> Trails{};
		std::pmr::vector<TrailPointItem> TrailPoints{};
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3G; ADR 0060's phase 11 ledger: after M59's members): the scene's
		// weather, which a Lit view with a camera outside the wireframe draws (its Precipitation pass and occlusion face) and wets
		// its surfaces with; probe captures clear it, so a bake is dry.
		RenderWeather Weather{};
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3B; ADR 0060's phase 12 ledger: after M61's Weather): the
		// VolumetricFog of the entity whose Fog the view takes, which a Lit main view lights in its froxel volume; probe captures
		// clear it with the Fog, so a bake is unchanged.
		RenderVolumetricFog VolumetricFog{};
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C; after M64's VolumetricFog): the render origin, a
		// multiple of RenderOriginGrid on every axis, to which every position and matrix of the snapshot's own members is
		// relative (the file comment's render space); 0 in a snapshot built by hand, the meaning before M68.
		glm::dvec3 Origin = glm::dvec3(0.0);
		// M68 (decision 3C): the world position render space's zero stands for in the patterns anchored to the world (the wind's
		// gusts, the clouds, the water's coarse levels and detail frame, the weather's fold, the sky's altitude, the cascades'
		// texel grid): render extraction sets it to Origin; it differs only where a test places a scene's coordinates away from
		// the world's (the far-twin goldens) or a later floating origin offsets the scene.
		glm::dvec3 AnchorOrigin = glm::dvec3(0.0);
	};

	// World ray through pixel centre (x + 0.5, y + 0.5), top-left origin, in Camera.ViewportWidth/Height: scene pixels (M18:
	// a view pixel maps to them through MapViewPixelToScenePixel first). M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md
	// decision 3K): in the render space of the camera's snapshot, so a caller that raycasts the scene takes it into world
	// space with ToWorldRay and its snapshot's Origin; one that meets the snapshot's own items keeps it.
	// Perspective starts at Position; orthographic starts on the near plane and uses constant forward direction.
	// Pure, thread-safe, deterministic (DetMath). InvalidArgument: non-finite/singular camera, invalid clip range,
	// zero extent or pixel outside [0, width) x [0, height). No viewport or GPU state is read.
	[[nodiscard]] Result<RenderRay> ComputeViewPixelRay(const CameraData& camera, uint32_t x, uint32_t y);

	// M68 (decision 3K): `ray`, in the render space of a snapshot whose Origin is `origin`, in world space: its origin plus
	// `origin` in double, rounded once to float; its direction unchanged (at an origin of 0, the ray itself). Pure.
	[[nodiscard]] RenderRay ToWorldRay(const RenderRay& ray, const glm::dvec3& origin);

	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3L): the render-space point `point` as the camera draws
	// it, with the vertex shader's float operations: (Projection * View) * point (MakeViewConstants' unjittered
	// ViewProjection), divided by w and mapped to scene pixels of Camera.ViewportWidth x ViewportHeight (x right and y down
	// from the top-left corner), and z its view depth, -(View * point).z; empty when that depth is not positive or lies
	// nearer than Camera.NearClip (a point the near plane clips, which the vertex stage never draws: the camera's own position
	// among them), or the result is not finite. Test.GetProjectedPosition's projection. Pure, thread-safe.
	[[nodiscard]] std::optional<glm::vec3> ProjectRenderSpacePoint(const CameraData& camera, const glm::vec3& point);

	// M18 (C18.1, decision 6): the output stage's mapping for a view of `viewWidth` x `viewHeight` (both >= 1, asserted) and
	// `settings`. The scene resolution is the settings' (a 0 component takes the view's); Scale is the largest integer s >= 1
	// with s * SceneWidth <= ViewWidth and s * SceneHeight <= ViewHeight, or 1 when the scene does not fit the view (then the
	// scene image is centred and cropped); the offsets centre the scaled image (RenderOutputMapping). Default settings give
	// the identity. Pure, thread-safe and deterministic (integer arithmetic only).
	[[nodiscard]] RenderOutputMapping ComputeRenderOutputMapping(uint32_t viewWidth, uint32_t viewHeight, const RenderOutputSettings& settings);

	// The scene pixel that view pixel (x, y) shows under `mapping`; nullopt for a pixel of the letterbox (outside the scene
	// image) or outside the view. Picking (SceneRenderer::RequestPick), CPU rays (viewport.pick) and captures map view pixels
	// to scene pixels with it. Pure, thread-safe.
	[[nodiscard]] std::optional<glm::uvec2> MapViewPixelToScenePixel(const RenderOutputMapping& mapping, uint32_t x, uint32_t y);

	// The UI coordinate space (decision 8): a view point (pixel units, top-left origin; (x + 0.5, y + 0.5) is the centre of
	// pixel (x, y)) in scene pixel units, (point - Offset) / Scale, without clamping: a point of the letterbox maps outside
	// [0, SceneWidth) x [0, SceneHeight). UI hit testing maps the pointer's view position with it. Pure, thread-safe,
	// deterministic (IEEE-exact operations only).
	[[nodiscard]] glm::vec2 MapViewPointToScenePoint(const RenderOutputMapping& mapping, glm::vec2 viewPoint);

	// Canonical debug-view spelling, including M9's AO, ShadowCascades and Overdraw and M23's LightCount.
	[[nodiscard]] std::string_view RenderDebugViewToString(RenderDebugView view);

	// The debug view named `name`, ignoring ASCII case; nullopt for any other name. All enumerated views are supported
	// by rendering and capture.
	[[nodiscard]] std::optional<RenderDebugView> ParseRenderDebugView(std::string_view name);

	// The reverse-Z projection of §8.3 for a `width` x `height` viewport (both > 0, asserted by callers):
	//   perspective:  m[0][0] = f / aspect, m[1][1] = f, m[2][3] = -1, m[3][2] = NearClip, every other entry 0, with
	//                 f = 1 / tan(VerticalFov / 2) and an infinite far plane;
	//   orthographic: x and y scaled by 1 / (OrthographicSize * aspect) and 1 / OrthographicSize, and
	//                 d = (FarClip + zView) / (FarClip - NearClip), so d = 1 at the near plane and 0 at the far plane.
	// Clip-space +Y is up (no Y flip). Implemented in Renderer/RenderSnapshot.cpp with Core/DetMath (Tan), not <cmath>, so
	// Scene's render extraction, which is on the simulation path's lint scope (§4.12), may call it and the result is
	// identical in every configuration.
	[[nodiscard]] glm::mat4 ComputeReverseZProjection(RenderProjection projection, float verticalFovDegrees, float orthographicSize,
		float nearClip, float farClip, uint32_t width, uint32_t height);

	// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): the roles of `snapshot.Sky` resolved against
	// `snapshot.Lights` (RenderSky's comment): SunLight and SunLightColor, MoonLight and MoonLightColor, and, for a Moon that
	// holds a light, HasMoon and MoonDirection from it (a Moon without one keeps what render extraction set). Nothing without an
	// enabled Sky. Render extraction calls it once the lights are extracted; a snapshot built by hand calls it after setting
	// Sun and Moon. Precondition: the lights hold their authored colours, so call it before ApplySkyLightDriving; on a driven
	// snapshot (an extracted one) it would take the driven colours as authored and the next driving would dim them twice, so
	// to resolve an extracted snapshot again, first restore Lights[*SunLight].Color = SunLightColor and
	// Lights[*MoonLight].Color = MoonLightColor (a snapshot whose lights were only turned needs no resolving: driving again
	// suffices). Implemented in Renderer/SkyAtmosphere.cpp. Pure, deterministic.
	void ResolveSkyLights(RenderSnapshot& snapshot);

	// M45 (decision 3): with an enabled Sky whose DriveLights is set, the rendered colours of its roles: the Sun light's Color
	// becomes SunLightColor times the atmosphere's transmittance toward it, and the Moon light's MoonLightColor times the
	// transmittance toward it times its illuminated fraction (Renderer/SkyAtmosphere.h: ComputeSkyTransmittance from the
	// camera's altitude, ComputeMoonIlluminatedFraction; 1 without a Sun light); MoonDirection follows the Moon light's
	// Direction. Every consumer of the light list (shading, culling, fog, mirror views, captures) then sees the driven
	// colours, and the components keep theirs. Idempotent: it starts from the authored colours RenderSky keeps, so a snapshot
	// whose Sun was turned is driven again by calling it again. Nothing without an enabled Sky or with DriveLights clear.
	// Implemented in Renderer/SkyAtmosphere.cpp with Core/DetMath, not <cmath>, so render extraction (on the simulation
	// path's lint scope, §4.12) may call it and the result is identical in every configuration.
	void ApplySkyLightDriving(RenderSnapshot& snapshot);

	struct RenderRayInterval
	{
		RenderRay Ray{};
		float MinDistance = 0.0f;
		float MaxDistance = 0.0f;
	};

	// ComputeViewPixelRay plus inclusive camera clipping. For perspective let c = -viewDirection.z of the normalized
	// world ray transformed by View (rotation only): [NearClip/c, FarClip/c]. Orthographic origin is already on the near
	// plane: [0, FarClip-NearClip]. Distances refer to Ray.Origin, not view-axis depth. Pure, same errors as pixel ray;
	// InvalidArgument for an unrepresentable interval. Narrow-phase queries reject out-of-interval hits while searching,
	// so a near-clipped foreground triangle cannot hide a valid farther triangle.
	[[nodiscard]] Result<RenderRayInterval> ComputeViewPixelRayInterval(const CameraData& camera, uint32_t x, uint32_t y);

	// M18 (C18.1, decision 6): the camera-clipped ray through the centre of view pixel (x, y) of a view under `mapping`:
	// ComputeViewPixelRayInterval of `camera` with its viewport set to the scene resolution (mapping's SceneWidth x
	// SceneHeight, as the renderer sets it, whatever viewport the camera came with: a snapshot's camera has the request's
	// view size) at the scene pixel MapViewPixelToScenePixel gives, the mapping applied exactly once; nullopt for a pixel of
	// the letterbox or outside the view, which shows no scene (no hit). viewport.pick's CPU ray goes through it. Pure,
	// thread-safe, deterministic. Errors: those of ComputeViewPixelRayInterval.
	[[nodiscard]] Result<std::optional<RenderRayInterval>> ComputeOutputPixelRayInterval(const CameraData& camera, const RenderOutputMapping& mapping,
		uint32_t x, uint32_t y);

	// Pure data-view palette helpers, thread-safe. Display-encoded colors, bypass OETF/dither. Counts: 0 black,
	// 1 blue, 2 cyan, 3 green, 4 yellow, >=5 red (unit RGB primaries). Input is accepted-fragment count per pixel.
	[[nodiscard]] glm::vec3 GetOverdrawDebugColor(uint32_t count);
	// Cascade 0 red, 1 green, 2 blue, 3 yellow; invalid index asserted. Blend/fade weights applied by renderer.
	[[nodiscard]] glm::vec3 GetShadowCascadeDebugColor(uint32_t cascadeIndex);

}
