#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/PipelineFactory.h"
#include "Engine/Renderer/AsyncPicker.h"
#include "Engine/Renderer/RenderPassDeclaration.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStats.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// The scene renderer (Architecture §8.2, §8.3): it renders a RenderSnapshot, never the ECS, through a fixed pass list (no
// render graph). The pass list (Roadmap M8/M9; Docs/Decisions/0013-m8-decisions.md and 0017-m9-contract.md):
//   1. Prepare (CPU, RenderPrepare.h): every MeshDrawItem resolved through the GpuResourceCache (meshes, materials with their
//      textures, the environment; placeholders for missing assets, §7.2), submeshes culled against the view frustum by their
//      bounds, opaque draws (AlphaMode Opaque and Mask) sorted by pipeline, then material, then mesh, then submesh (M23),
//      transparent draws (AlphaMode Blend) back to front with ties by entity UUID; the lights culled and packed, at most
//      the snapshot's Quality.MaxShadedLights (M29), logging RENDER_LIGHT_LIMIT_EXCEEDED once per renderer when more are visible; the per-view constants
//      written (ViewConstants b0, EnvironmentConstants b2, the Lights structured buffer t0, and from M23 the Instances
//      structured buffer t10: one instance record per submesh draw of the view, every mesh pass drawing maximal runs of
//      adjacent equal draws as one instanced draw, which renders exactly what one draw per submesh draw renders).
//      Then M23's Deform stage, the Skinning pass (SkinningPass.h): one compute dispatch per skinned or morphed item, its
//      deformed vertices bound as vertex binding 0 by every later pass instead of the mesh's, its previous positions kept.
//   2. Directional cascades and 3. spot shadow atlas: shared shadow pipelines, per-view depth targets and constants (b1).
//      Then M23's point-light shadow cubes (PointShadowMaps.h, the PointShadows row after SpotShadows): six faces for each of
//      at most 16 shadow-casting point lights in two tiers (M29), drawn with the shadow casters' pipelines.
//   4. Depth/normal prepass: SceneDepth (reverse-Z) and SceneNormals (octahedral view-space normals, normal-mapped); Mask
//      materials discard below AlphaCutoff here and in the forward pass. Picking adds the same visible surfaces to EntityId.
//      M26 (Docs/Decisions/0037-m26-contract.md decisions 11 and 14): also SceneVelocity, the motion vectors (from the
//      instance records' PreviousWorld, a deformed item's previous positions and CameraData::PreviousViewProjection), and
//      SceneRoughness, the forward pass's specular inputs SSR's composite replaces (SceneTargetFormats.h).
//      Then M26's TerrainDepthNormal (TerrainPass.h): the snapshot's terrains as LOD chunks into the same targets.
//   5. Linear view-depth pyramid and 6. GTAO: projection-aware, with optional half resolution and edge-aware filtering.
//      Then M23's light clusters (LightClusterPass.h): the masks of the lights each cluster of the view may receive.
//   7. Forward opaque: SceneColor cleared to the camera's ClearColor; PBR (§8.5: GGX, height-correlated Smith, Schlick,
//      Lambert, multi-scatter energy compensation from the DFG LUT (BrdfLut.h), perceptual roughness >= 0.045, geometric
//      specular anti-aliasing) with the visible lights of the pixel's light cluster (artist units, windowed inverse-square
//      falloff, smoothstep cones, SourceRadius widening; the clustered sum equals the sum over every light) and IBL (§8.6:
//      SH9 diffuse, split-sum specular from the prefiltered cube, specular and horizon occlusion), or the constant ambient
//      FallbackColor * Intensity without an environment map; inside M26's baked probes' boxes (Private/ProbeShading.h,
//      Common/Probes.slang; not with RenderQualitySettings::Probes false, as in a bake's captures) an irradiance volume's SH9
//      replaces the diffuse term and a reflection probe's box-projected cube the prefiltered specular; emissive added.
//      Then M26's TerrainForward (TerrainPass.h): the terrains' chunks shaded the same way, with their splatted layers.
//   8. Skybox (SkyboxPass.h): when the camera clears to the skybox and the environment has a map and ShowSkybox. M45
//      (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): in a view an enabled Sky lights, the Sky pass in its place
//      (SkyPass.h), after the Ambient stage's SkyLighting rows made the sky's LUTs and its image-based light, which lights
//      the view in the Environment's place (SkyLighting.h: its specular cube at t3, its SH9 copied into b2).
//      Then M26's SSR (SsrPass.h): with PostProcessSettings::SsrEnabled in a Lit view outside the wireframe, glossy
//      reflections traced over the opaque image with the depth pyramid (recorded for it without GTAO too) and composited into
//      SceneColor in place of the probes' or environment's specular, which stays where a ray misses.
//   9. Forward transparent: the Blend draws sorted back to front, alpha blended, depth tested without writes.
//  10. M26's Taa pass (TaaPass.h): with PostProcessSettings::AntiAliasing Taa in a Lit view outside the wireframe and
//      pixel-art mode, whose scene passes then rasterize with CameraData::Jitter, SceneColor resolved against the view's
//      TaaHistory, reprojected by SceneVelocity. Bloom (BloomPass.h): when PostProcessSettings::BloomEnabled. Then M26's
//      Exposure pass (ExposurePass.h): with
//      PostProcessSettings::ExposureMode Auto in a Lit view outside the wireframe and pixel-art mode, the luminance histogram
//      of the image the tonemap exposes and the adapted exposure, starting afresh when the snapshot's history was reset.
//  11. Tonemap + encode (TonemapPass.h): exposure 2^ExposureEV (times the adapted exposure with Auto), the snapshot's
//      tonemapper, M26's grading LUT (PostProcessSettings::Lut, outside pixel-art mode), the sRGB OETF, blue-noise dither
//      (the BlueNoise built-in through the GpuResourceCache). The renderer asks for it only when
//      AssetManager::GetAssetType(BuiltinAssetHandles::BlueNoiseTexture) is AssetType::Texture, which records no
//      diagnostic, and passes no blue noise (no dither) when that check fails or the mirror IsPlaceholder: a manager
//      without the built-in (InMemoryAssetManager, a test's AssetTestFixture without the engine resources) must not log
//      GetOrPlaceholder's ASSET_MISSING error on every render.
//  12. FXAA (FxaaPass.h): when PostProcessSettings::AntiAliasing is Fxaa (M26: FxaaEnabled before PostProcess version 2),
//      LdrColor into its ping-pong partner.
//  13. Wireframe edges, selection mask/dilation/composite, then grid/icons and the snapshot's DebugDrawList, depth-tested
//      against SceneDepth or on top. Grid/icons/selection require EditorOverlays and their respective flags.
//  14. Text (TextRenderer.h): world texts (depth-tested), then screen texts, then the debug list's labels.
// Debug views (RenderSnapshot::DebugView other than Lit) specialize the forward pipelines and fix the post chain: no skybox,
// bloom, FXAA or dither, exposure 1, the Linear tonemapper, the OETF only for Albedo and Emissive. Existing M8 material
// views retain overlays/text. M9 AO/ShadowCascades/Overdraw and M23 LightCount suppress them except explicit capture
// annotations (ADR0017); Overdraw uses a dedicated depth-independent additive pass, not the forward shading specialization.
// A snapshot without a camera clears SceneColor to the default ClearColor and draws nothing but screen texts.
// Rendering is deterministic for a snapshot on a given device (§8.3), which the golden images rely on. M26's temporal effects
// keep a per-view state (auto-exposure's adapted exposure, TAA's history), which a snapshot whose history was reset
// (CameraData::PreviousViewProjection empty: every capture's first warm-up render, Docs/Decisions/0037-m26-contract.md
// decision 10) starts afresh, so a capture's image never depends on the renders before it. M67
// (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3E): a render that continues its view's history, of a
// renderer that holds prepared static cells, prepares new static cells only within its host's frame budget
// (GpuResourceCache::BeginStaticPreparationFrame), the cells its view can draw first, the others waiting
// (RenderStats::StaticCellsPending), but a new cell at a place its last render drew (a rebuilt static cell, a Foliage's cells
// built again) at once; every other render (a reset, the renderer's first, its first after a device loss) and
// every render of a cache without a host frame prepares every cell at once, so a capture or a golden still depends on its
// own snapshot only.
//
// Pipelines (§8.5, §8.12). SceneRendererPipelines holds every pipeline of the pass list, created once per device at startup
// and shared by every SceneRenderer of that device (Docs/Decisions/0012-m7-decisions.md decision 7): the scene's own mesh
// pipelines, {Opaque, Mask} prepass and forward variants and the Blend transparent variants, each for CullBack (front
// faces counter-clockwise, §8.3), CullFront (a mirroring world matrix, whose front faces turn clockwise on screen; the
// shaders flip the normal by the instance record's DrawFlagMirrored) and CullNone (double-sided materials; the shaders flip back faces'
// normals), plus picking and overdraw, 24 in all; plus the passes it owns: SkyboxPass, BloomPass (for the device's Bloom
// format, §8.1), TonemapPass, FxaaPass, DebugRenderer, TextRenderer, shadows, depth pyramid, GTAO, selection, data views and
// BrdfLut (which generates the DFG LUT once at Create). Material binding sets
// (set 1) are shared by every variant through shared binding layouts (PipelineFactory.h). A non-Lit debug view's
// pipelines (the 9 forward opaque and transparent variants specialized with the view) are created the first time a
// snapshot asks for that view and kept: debug views are a debugging path, like ImGui's per-format pipelines (ADR 0009
// decision 25), and creating them at startup would multiply the startup count by six (decision 12): Render creates them
// through SceneRendererPipelines::EnsureDebugView, which a host may also call ahead of time. The pipeline count is logged at
// creation and asserted by "Pipelines: count matches the expected total".
//
// Binding sets. The passes the set owns keep none of their own: every SceneRenderer keeps one PassBindingCache per pass
// with its per-view targets, clears them in Resize, releases the sets its last Render did not use at the end of every
// Render, and destroys them with itself, so views never evict each other's sets and no view's old targets outlive it.
// Material sets (set 1) are released the same way, except that a material whose every draw a Render culls keeps its set
// while it stays in the snapshot and its mirror is current (M18, R-MATSET), so a material that leaves the view and returns
// makes no new set. A renderer clears every binding set and material set before its first Render after a CreatePipelines
// of its set (GetGeneration), whose binding layouts replaced those the sets were made for.
//
// Stale mirrors (§8.14 items 1 and 2; Docs/Decisions/0013-m8-decisions.md decision 7). Every host that renders (EditorApp,
// RuntimeApp) calls GpuResourceCache::CollectStale() and SceneRendererPipelines::CollectStale(assets) once per frame after
// the frame's renders were recorded and executed, which releases the mirrors of replaced asset versions (hot reload,
// reimport); and, after the first frame rendered once a scene was opened, closed or swapped (play mode included), the same
// two calls with releaseUnused = true, which releases what the previous scene alone used. StaleMirrorSchedule.h decides
// which collection that is, for both hosts.
//
// Main thread only (NVRHI recording, §4.11); not copyable or movable. Destroyed before the SceneRendererPipelines, the
// GpuResourceCache and the device (§8.14 item 4).
//
// M18 (C18.1, Docs/Decisions/0029-m18-contract.md decisions 1 to 8). Stages: Render runs one stage function per RenderStage
// (RenderStage.h) in order, each recording its passes in their declared order, between the GPU-zone hook's
// RenderRecordingContext::BeginStage and EndStage; the passes above keep their order, except that game Text now draws in
// the SceneOverlay stage, before the editor overlays (wireframe, selection, debug lines, annotations, grid, icons) of the
// EditorOverlay stage, and the debug and annotation labels draw last of the overlays, in that stage (the "Labels" row),
// followed at a scaled output by the letterbox repaint that clips the overlays to the scene image ("Letterbox"). Pass declarations:
// RenderPassDeclaration.h declares every pass (name, pipeline count, programs, stats rows and position, targets); the stats
// order is RenderStatsOrder; every pipeline is created by SceneRendererPipelines::CreatePipelines, which startup, shader
// reload and device-loss recovery call. The output stage: the scene stages render at the snapshot's scene resolution
// (RenderOutputSettings, the renderer's size by default), the Output stage upscales the scene image to the renderer's size
// (UpscalePass.h; nothing is recorded when the sizes are equal, which renders exactly as before), and the EditorOverlay
// stage draws at the renderer's size; GetOutputMapping maps view pixels to scene pixels. The 2D colour path:
// RenderOutputSettings::PixelArt fixes the post chain to Linear at exposure 1 with the OETF, no dither, bloom or FXAA.
//
// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decisions 26 and 27): device-loss recovery. SceneRendererPipelines and
// every SceneRenderer register themselves with their device's recreation registry (Graphics/GpuRecreation.h) at Create: the
// set releases every pass and is created again through CreatePipelines; a renderer releases its per-view objects and
// creates its size-dependent ones again. They are two of the placement rule's three places: a later milestone's pass is
// declared (RenderPassDeclaration.h) and owned by the set, and a later per-view object lives in SceneRenderer::State, so
// neither needs a registration of its own.
//
// M18 (C18.4, Docs/Decisions/0029-m18-contract.md decisions 42 to 44): out-of-memory after startup. A renderer's
// registration trims its pool's free targets (GpuRecreationHooks::TrimUnused, RenderTargetPool::TrimUnused). Resize and a
// debug-view switch (the debug view's first pipelines) trim and retry once (RetryAfterTrim, Graphics/GpuOutOfMemory.h), and
// then fail alone with ErrorCode::OutOfMemory: Resize keeps the previous size and targets, and Render renders the previous
// debug view. A Render whose lazily created target or binding set runs out of memory returns the error as before, and its
// host trims after the frame and renders again at the next frame (decision 44). The set's CreatePipelines at startup and in
// a recovery stays fatal on out-of-memory; ReloadShaders keeps returning it. ReleaseTargets drops a renderer's
// size-dependent targets for an owner whose image nothing displays between renders (ViewportCapture, decision 43).
//
// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F to 3L; Architecture §8.3 "Texture views"):
// texture views and render layers. A view renders the snapshot's TextureViews (the target cameras its drawn raw images name)
// first in its Deform stage, the first MaxTextureViewsPerView of them (Renderer/TextureViews.h), each due one through a child
// SceneRenderer of its state (SceneRendererTextureViews.cpp) at its target's size, under the row TextureView<k>: the child
// renders the same snapshot through the texture view's camera, on its Simple or Full path, Lit, without flags, Screen
// canvases, screen texts, debug draw or editor overlays, and its image is copied into the slot's sRGB image, which the view's
// Ui pass samples for those raw images. The children are not registered with the recreation registry: the view's Release
// drops them with its state, its next Render creates them again, its TrimUnused trims their pools, and its ReleaseTargets
// drops them. Every pass of every view leaves out an item whose LayerMask shares no bit with its camera's (CameraData::
// LayerMask), first, before the item resolves through the cache; a scene without layers passes every item, so it renders as
// before.

namespace Engine {

	class AssetManager;
	class GpuResourceCache;
	class GraphicsDevice;

	struct SceneRendererSpecification
	{
		// The size of the targets, both >= 1 (asserted).
		uint32_t Width = 1;
		uint32_t Height = 1;
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3H): every texture view of the snapshot renders
		// on every Render, whatever its UpdateInterval, so two captures of a texture view scene are byte-identical
		// (ViewportCapture's renderer sets it); otherwise each renders on its interval's renders (Renderer/TextureViews.h).
		bool TextureViewsEveryRender = false;
	};

	// The legacy draw summary of the last Render; GetRenderStats supplies the per-pass detail.
	struct SceneRenderStats
	{
		uint32_t MeshDraws = 0;       // submesh draws recorded by the forward passes (opaque and transparent)
		uint32_t CulledSubmeshes = 0; // submeshes outside the frustum
		uint32_t Lights = 0;          // lights used after culling (at most Quality.MaxShadedLights, RenderPrepare.h)
		// M8 additions.
		uint32_t TransparentDraws = 0;  // of MeshDraws, the Blend draws of pass 9
		uint32_t CulledLights = 0;      // LightCullResult::Culled: outside the view, or zero or non-finite radiance or range
		uint32_t DroppedLights = 0;     // visible lights beyond Quality.MaxShadedLights (RENDER_LIGHT_LIMIT_EXCEEDED)
		uint32_t TextDraws = 0;         // text items and debug labels drawn
		uint32_t DebugLineVertices = 0; // vertices of the debug lines drawn
		// M21's milestone review: the visible tiles (of chunks that meet the view) past SceneRenderer::MaxTileQuadsPerView,
		// which the Sprites stage did not draw.
		uint32_t DroppedTiles = 0;
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K): the main view's mesh levels of detail,
		// which RenderStats' MeshLodDraws, LodCrossFades and DistanceCulledMeshes report.
		std::array<uint32_t, 5> MeshLodDraws{};
		uint32_t LodCrossFades = 0;
		uint32_t DistanceCulledMeshes = 0;
	};

	// The pipelines of the pass list (see the file comment), created once per device at startup and shared by every
	// SceneRenderer of that device. Destroyed after the renderers that use it and before the device. Main thread only; not
	// copyable or movable.
	class SceneRendererPipelines
	{
	public:
		// The scene's own mesh pipelines at startup: prepass {Opaque, Mask} x {CullBack, CullFront, CullNone} (6), forward
		// opaque the same (6), forward transparent (3), picking prepass (6), depth-independent overdraw (3).
		static constexpr uint32_t MeshPipelineCount = 24;
		// The pipelines one M8 material debug view adds: 6 forward opaque and 3 transparent variants. M9 data views use
		// their dedicated passes (ADR0017).
		// Data-view pipelines are included in StartupPipelineCount.
		static constexpr uint32_t DebugViewPipelineCount = 9;
		// Every pipeline Create makes: the mesh pipelines plus SkinningPass (1, M23), SkyboxPass (1), BloomPass (3),
		// TonemapPass (1), FxaaPass (1), DebugRenderer (2), TextRenderer (4: its two and M58's TextOnTopMasked and
		// TextTestedMasked), BrdfLut (1), ShadowPass (6), DepthPyramid (2), GTAO (2), LightClusterPass (1, M23), Selection (8),
		// the data-view composite (1), QuadBatcher (7: M18's 2, M21's HdrLit and Normals, M22's LdrDepth and M58's LdrMasked
		// and LdrDepthMasked; M26's HdrAdditive was removed at M33's merge), UpscalePass (2), M21's Lights2DPass (1), M26's
		// ExposurePass (2), M26's TaaPass (1), SsrPass (3: M26's trace and composite and M32's tile classification),
		// TerrainPass (7: TerrainDepthNormal's prepass and picking prepass and TerrainForward's forward pass, M54's
		// TERRAIN_HOLES variant of each and its TerrainShadows caster), M33's ParticlePass (5: M61's two lit pipelines),
		// M42's PlanarReflectionPass (1, the planar reflections' mip chain), M45's SkyLightingPass (10: the Sky program's six
		// computes and EnvironmentBake's four) and SkyPass (1), and M47's WaterPass (3: the Water pass's two surfaces and the
		// Underwater pass); M60's DepthOfFieldPass (3: the prefilter, the gather and the composite;
		// Docs/Decisions/0081-m60-photo-mode.md decision 3F), M59's DecalPass (2: the decal cluster masks and the decal layers'
		// fill; Docs/Decisions/0080-m59-decals-and-trails.md decision 3F) and M61's PrecipitationPass (2: the drops' and splashes'
		// colour and the drops' motion; Docs/Decisions/0082-m61-weather.md decision 3D) and M64's VolumetricFogPass (1: the
		// volume's lighting and integration; Docs/Decisions/0086-m64-volumetric-light.md decision 3C): 109, the declarations'
		// sum (GetDeclaredPipelineCount, RenderPassDeclaration.h), which SceneRenderer.cpp checks against each pass's
		// PipelineCount.
		static constexpr uint32_t StartupPipelineCount = GetDeclaredPipelineCount();

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class SceneRendererPipelines;
		};

		// Use Create.
		explicit SceneRendererPipelines(ConstructionKey key);
		~SceneRendererPipelines();

		SceneRendererPipelines(const SceneRendererPipelines&) = delete;
		SceneRendererPipelines& operator=(const SceneRendererPipelines&) = delete;

		// Creates every pipeline of the pass list through `pipelines`, checking each layout against its reflection
		// (ValidatePipelineLayout), with their binding layouts and samplers, and the passes it owns (BloomPass for
		// device.GetInfo().BloomFormat; BrdfLut generates the DFG LUT, executing one command list). Logs the pipeline count at
		// Info. `device` and `pipelines` are documented back-references that outlive the set (EnsureDebugView creates
		// pipelines through `pipelines` after Create). Errors: those of PipelineFactory, the passes' Create and the
		// GraphicsDevice wrappers; a Gpu error is an out-of-memory creation, which a caller creating the set at startup turns
		// into FatalError(OutOfMemory) (§8.14 item 7).
		[[nodiscard]] static Result<Scope<SceneRendererPipelines>> Create(GraphicsDevice& device, PipelineFactory& pipelines);

		// For M8 material views creates DebugViewPipelineCount forward variants; M9 data views ensure their dedicated
		// pass resources instead (ADR0017, integration). Variants are specialized with view unless they exist (Lit's are the
		// startup pipelines: no effect); logs the new pipeline count at Info. SceneRenderer::Render calls it the first time a
		// snapshot asks for a view, and a host may call it ahead of time. Errors: InvalidArgument for a view this build has no
		// pipelines for (not below RenderDebugViewCount); InvalidState between ReleaseGpuObjects and CreatePipelines (a
		// programmer error, also asserted); those of PipelineFactory, where a Gpu error is an out-of-memory creation, which
		// the caller turns into FatalError(OutOfMemory) (§8.14 item 7), or on a lost device the loss (M18, C18.3 decision 28).
		// Nothing is kept on failure, so a later call tries again. M18 (C18.4, decisions 42 and 44): after startup the caller
		// runs it through RetryAfterTrim (SceneRenderer::Render does), so an out-of-memory failure is trimmed and retried once
		// and then returned as OutOfMemory, never fatal.
		[[nodiscard]] Status EnsureDebugView(RenderDebugView view);

		// Actual pipelines created so far: startup plus each lazily created material-view family, counted once.
		[[nodiscard]] uint32_t GetPipelineCount() const;

		// M18 (C18.1, R-PASS; Docs/Decisions/0029-m18-contract.md decision 2): the one creation entry of the pass list's
		// pipelines. Creates every pass ScenePassDeclarations declares (RenderPassDeclaration.h), each with its PipelineCount
		// pipelines and its binding layouts, samplers and startup resources (the DFG LUT, the neutral textures, the
		// QuadBatcher's white texture), through the set's PipelineFactory, aside from the current ones. Only when every
		// creation succeeds do they replace the current passes: the lazily created debug-view pipelines are dropped
		// (EnsureDebugView creates them again on first use), GetGeneration increases and the count is logged at Info. On any
		// error nothing changes and the current pipelines stay in use. Create (startup), ReloadShaders (shader hot reload) and
		// the device-loss recovery (C18.3) create pipelines through it, and nothing else creates the set's pipelines; command
		// lists already recorded keep the replaced pipelines alive until they retire (§8.14 item 2). Main thread, with no
		// Render of the set's renderers awaiting its command list's close. Errors: those of PipelineFactory and the passes'
		// Create; a Gpu error is an out-of-memory creation, which a caller at startup turns into FatalError(OutOfMemory)
		// (§8.14 item 7), while ReloadShaders returns it.
		[[nodiscard]] Status CreatePipelines();

		// M18 (C18.1): 1 after Create, increased by every successful CreatePipelines. A SceneRenderer that last recorded with
		// an earlier generation clears its binding-set caches and its material sets before its next Render, since they were
		// made for the replaced binding layouts.
		[[nodiscard]] uint64_t GetGeneration() const;

		// M18 (C18.1, R-SHR, shaders.reload; decision 3): the editor's shader hot reload. The factory's ShaderLibrary begins a
		// reload (ShaderLibrary::BeginReload: every variant is read again from the compiled output, which CompileShaders.py or
		// a build of the Shaders project rewrote), then CreatePipelines runs. On success the library keeps what it read
		// (EndReload(true)) and the new pipelines are used from the next Render of every renderer of the set (ViewportCapture's
		// included). On failure the library restores its earlier variants (EndReload(false)), the old pipelines stay in use,
		// and the error is returned with the context "while reloading the shaders; the previous pipelines stay in use". It
		// compiles nothing and starts no process (§13.2). Main thread, between frames. Errors: those of CreatePipelines
		// (Validation for a layout that no longer matches its reflection, NotFound for a variant the build did not write, Gpu
		// for a failed creation, which is not fatal here).
		[[nodiscard]] Status ReloadShaders();

		// The layout description of every pipeline Create makes, its passes' included, with the BloomPass pipelines for
		// `bloomFormat` (R11G11B10_FLOAT or RGBA16_FLOAT, §8.1), for the CPU-only reflection test ("Shaders:
		// LayoutsMatchReflection", PipelineFactory.h). A debug view's pipelines share their Lit variant's description.
		[[nodiscard]] static std::vector<PipelineLayoutDescription> GetLayoutDescriptions(nvrhi::Format bloomFormat = nvrhi::Format::R11G11B10_FLOAT);

		// Releases what the owned passes cache per asset version (the TextRenderer's font atlases): mirrors of old versions,
		// and with `releaseUnused` those no Render used since the previous call (a scene unload, with
		// GpuResourceCache::CollectStale; "GpuResourceCache: live counts return to baseline after unloading a scene"). Hosts
		// call it as the file comment says.
		void CollectStale(const AssetManager& assets, bool releaseUnused = false);

		// M18 (C18.3, decisions 26 and 27): the set's Release hook in the recreation protocol (registered by Create, as
		// "SceneRendererPipelines"): drops every pass, pipeline, binding layout, sampler and startup resource, the lazily
		// created debug-view pipelines included, by resetting every member of the set's state except its back-references, its
		// registration and its generation, so a pass a later milestone adds to the state is released without code of its own. GetPipelineCount
		// is 0 afterwards. Its Recreate hook is CreatePipelines, which creates every declared pass again and increases
		// GetGeneration, so every renderer of the set clears its binding sets before its next Render. Main thread, from
		// GraphicsDevice::Recover; renders of the set's renderers in between are a programmer error (asserted).
		void ReleaseGpuObjects();
	private:
		// SceneRenderer records with the set's pipelines, passes, binding layouts and samplers (State, SceneRenderer.cpp).
		friend class SceneRenderer;
		// The back-reference, the pipelines, the passes, their binding layouts and the samplers (SceneRenderer.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

	class SceneRenderer
	{
	public:
		// M21's milestone review: the most tiles one Render's Sprites stage draws, two of the QuadBatcher's batches
		// (2 x QuadBatcher::MaxQuadsPerRecord, checked in SceneRenderer.cpp), so the stage's CPU working set has a bound that
		// tilemaps cannot raise, beside the vertex buffer's GPU bound. The tiles of a view are counted in its one 2D draw order
		// across its tilemaps, only those of chunks that meet the view; the tiles past the limit are not drawn
		// (SceneRenderStats::DroppedTiles), which the renderer logs once, while every sprite, those drawn after the tiles
		// included, still draws. Between renders the stage keeps room for at most QuadBatcher::MaxQuadsPerRecord quads
		// (GetSpriteQuadCapacity): a render that needed more releases its vectors.
		static constexpr uint32_t MaxTileQuadsPerView = 1U << 19;

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class SceneRenderer;
		};

		// Use Create.
		explicit SceneRenderer(ConstructionKey key);
		~SceneRenderer();

		SceneRenderer(const SceneRenderer&) = delete;
		SceneRenderer& operator=(const SceneRenderer&) = delete;

		// Creates the per-view buffers and the targets of the specification's size (SceneTargetFormats.h; LdrColor and its
		// FXAA partner, the bloom chain of BloomPass::GetChainDesc); it records with the shared `pipelines` and creates no
		// pipeline itself (Render extends `pipelines` through EnsureDebugView, which every renderer of the device then
		// shares). `device`, `pipelines`, `cache` and `assets` are documented back-references that outlive the renderer.
		// Errors: those of the GraphicsDevice wrappers; a Gpu error is an out-of-memory creation, which a caller creating the
		// renderer at startup turns into FatalError(OutOfMemory) (§8.14 item 7).
		[[nodiscard]] static Result<Scope<SceneRenderer>> Create(GraphicsDevice& device, SceneRendererPipelines& pipelines, GpuResourceCache& cache,
			AssetManager& assets, const SceneRendererSpecification& specification);

		// Recreates the size-dependent targets for `width` x `height` (both >= 1, asserted) and clears the renderer's binding
		// sets (which reference the old targets); no effect at the current size. The scene-resolution targets are created at
		// the scene size that the last Render's RenderOutputSettings give the new size (ComputeRenderOutputMapping; the new
		// size itself before the first Render and for the default settings), so the next Render with the same settings keeps
		// them; the output stage's view-size targets follow at that Render (M18's milestone review: a scaled view resized, or
		// recovered after a device loss, never creates a view-size scene set it does not use). Errors: InvalidState while a Render awaits its
		// OnSubmitted (also asserted); those of the target creation (M18, C18.4: OutOfMemory after its trim and retry, below;
		// on a lost device Gpu, the loss).
		// M18 (C18.4, decisions 42 and 44): a view's new size after startup. Resize creates the new size's targets aside and
		// replaces the current ones only when every creation succeeded, through RetryAfterTrim: an out-of-memory creation
		// trims and retries once, and a second one returns OutOfMemory with the renderer unchanged (its size, targets,
		// binding sets, final texture and pick generation), never fatal. Every call tries again; a host that resizes a view
		// every frame asks for a size that failed only once its view's size changed (decision 44), and a capture tries at
		// every request. A target is never made smaller than asked.
		[[nodiscard]] Status Resize(uint32_t width, uint32_t height);
		// M18 (C18.4, decision 43): drops the renderer's size-dependent targets (the scene-resolution targets and their
		// framebuffers, the output stage's targets, the entity-id target, the frame targets it holds from its pool, M42's
		// planar reflection slots with their targets) and the binding sets that reference them, keeping its size,
		// pipelines, per-view buffers and material sets; the pooled ones become free in its RenderTargetPool, and it
		// releases the pool's free targets whose last submission has completed (RenderTargetPool::ReleaseFree), so what
		// nothing pending uses goes at once (its memory with its last reference: at once in Dist, at the next garbage
		// collection where the resource tracker counts). For an owner whose image nothing displays between renders
		// (ViewportCapture, before it resizes to another size and from its trim hook): it calls nothing on the device but
		// the release of handles and GetCompletedSubmissionID, never waits and cannot fail, so a TrimUnused hook may call
		// it. Pending picks resolve as cancelled (CancelPicks), and GetFinalTexture and GetEntityIdTexture return null
		// until the next Render, which creates the targets of its size again (a Resize to the current size has no effect,
		// and one to another size creates that size's). Between Renders: not while a Render awaits its OnSubmitted
		// (asserted). Main thread.
		void ReleaseTargets();

		// Records the pass list for `snapshot` into `commandList` (open, asserted). The snapshot's camera viewport should
		// match the scene resolution (M18: RenderOutputSettings, the renderer's size by default); a different one renders at
		// the scene resolution with the snapshot's projection. Uploads
		// the assets it needs through the GpuResourceCache first, and creates a debug view's pipelines the first time it is
		// asked for (SceneRendererPipelines::EnsureDebugView: a debug-view switch, M18 C18.4 below; on a lost device a Gpu
		// error there is the loss and returned, M18 C18.3 decision 28).
		// Afterwards GetFinalTexture holds the image.
		// Errors returned before recording (nothing recorded, no OnSubmitted needed): InvalidState while the previous Render
		// awaits its OnSubmitted (also asserted), or between the pipeline set's ReleaseGpuObjects and its CreatePipelines (a
		// programmer error, also asserted); InvalidArgument for a debug view outside RenderDebugView or a
		// Quality.ShadowMapSize that is not a power of two in [256, 8192] or (M29) a Quality.MaxShadedLights other than 256, 512,
		// 1024 or 2048 (IsValidMaxShadedLights); a debug view's pipeline error other than Gpu (an
		// invalid shader), or its Gpu error on a lost device; Gpu when a lazily created target of the Prepare stage or (M23)
		// the view's instance buffer cannot be created. Partial errors (the view is still recorded, the first error is
		// returned): InvalidArgument for a non-finite camera matrix (the view clears as without a camera) or world matrix
		// (that draw is skipped, the error names the entity), or invalid wireframe, overlay or selection data; Gpu when a
		// binding set, a lazily created target or the light clusters' buffers cannot be created (M23: without them the
		// forward passes and the data views' composite, which bind them, are skipped; a mask buffer that cannot grow for a
		// larger view keeps the smaller one, and the frame shades every light through the brute-force loop, the same image).
		// Data the schemas accept is never a render error: a missing asset draws its placeholder, a missing environment the
		// fallback ambient, and a shadow-casting light the shadow planners reject stays lit without shadows (warned once per
		// renderer).
		// M18 (C18.4, decisions 42 and 44): a debug-view switch after startup. The debug view's first pipelines are created
		// through RetryAfterTrim, before anything is recorded; when they run out of memory again after the trim, the view is
		// recorded with the debug view the renderer last rendered (Lit before its first Render, and Lit when that view's
		// pipelines are gone too: a CreatePipelines since, by a shader reload or a recovery, dropped them) and Render returns
		// OutOfMemory as a partial error naming the view that stayed (one Warn line per renderer and view), so the image
		// stays on its previous mode and the host reverts its setting to GetRenderedDebugView (decision 44); the next Render
		// that asks for the view tries again. A partial Gpu error of a lazily created target, buffer or binding set on a device
		// that is not lost is out-of-memory too: returned as now, never fatal, and its host trims after the frame
		// (GraphicsDevice::TrimUnused) and renders again at the next frame.
		// M18's milestone review (decision 39): a vk::SystemError that NVRHI throws in the middle of the recording (on a really
		// lost device, an upload's first write asks the queue's timeline what completed) unwinds Render to the frame boundary
		// or an automation method's handler, which report the loss. The render is abandoned on the way: its recording
		// context ends with its stage and pass open (RenderStats.h), the renderer awaits no OnSubmitted for it, and its GPU
		// profiler, whose scopes stay open, is replaced, so a Render before the recovery runs as any Render on the lost device.
		[[nodiscard]] Status Render(nvrhi::ICommandList& commandList, const RenderSnapshot& snapshot);

		// The LDR target holding the last Render's image (RGBA8_UNORM, display-encoded values, §8.9), at the renderer's size:
		// LdrColor, or its FXAA partner when FXAA ran, when the output mapping is the identity; otherwise OutputColor, the
		// upscaled scene image in its letterbox with the editor overlays (M18). What BlitPass presents and ViewportCapture reads
		// back.
		[[nodiscard]] nvrhi::ITexture* GetFinalTexture() const;
		// The renderer's size: the view's (GetFinalTexture's). The scene resolution is the snapshot's (GetOutputMapping).
		[[nodiscard]] uint32_t GetWidth() const;
		[[nodiscard]] uint32_t GetHeight() const;
		// M18 (C18.1, R-2D-PIXEL; decision 6): the output stage's mapping of the last Render, ComputeRenderOutputMapping of the
		// renderer's size and the snapshot's Output: which view pixels of GetFinalTexture show which scene pixels. The
		// identity at the renderer's size before the first Render and after Resize.
		[[nodiscard]] RenderOutputMapping GetOutputMapping() const;
		[[nodiscard]] const SceneRenderStats& GetLastStats() const;
		// M21's milestone review: the quads the Sprites stage's vectors keep room for between renders (the largest of their
		// capacities): at most QuadBatcher::MaxQuadsPerRecord, since a render that needed more releases them (MaxTileQuadsPerView).
		[[nodiscard]] size_t GetSpriteQuadCapacity() const;
		// M18 (C18.4, decision 44): the debug view the last recorded Render drew in (Lit before the first): the snapshot's,
		// or, after a debug-view switch that ran out of memory, the view Render stayed on. A device loss's release and
		// recreation keep it. A host whose switch failed sets its setting back to it, so the next frames do not try again.
		[[nodiscard]] RenderDebugView GetRenderedDebugView() const;

		// M9: borrowed R32_UINT target of the last view with Flags::Picking, otherwise null. Valid until Resize/destruction.
		// Transparent geometry and text do not write EntityId; Opaque/Mask use the same discard and cull rules as depth.
		// M18: at the scene resolution (GetOutputMapping).
		[[nodiscard]] nvrhi::ITexture* GetEntityIdTexture() const;
		// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 8, stream Q-A): the last Render's SceneColor
		// (SceneColorFormat: linear HDR radiance after the forward passes, the skybox and the Sprites stage, before the HDR post
		// chain), at the scene resolution, borrowed until the next Render, Resize, ReleaseTargets or destruction; null before
		// the first Render. ProbeCapture reads a bake's faces back from it.
		[[nodiscard]] nvrhi::ITexture* GetSceneColorTexture() const;
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3, "Relit probes"): the last Render's SceneDepth
		// (SceneDepthFormat, D32, reverse-Z: 0 where nothing was drawn), borrowed as GetSceneColorTexture's; null before the first
		// Render. A relight capture (ProbeCapture) reads its sky visibility back from it.
		[[nodiscard]] nvrhi::ITexture* GetSceneDepthTexture() const;
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3C): the view's integrated volumetric fog the last Render
		// recorded (RGBA16_SFLOAT 3D, the grid's columns x rows x slices: the in-scatter and transmittance from the camera to each
		// slice's far side, Renderer/VolumetricFogPass.h), borrowed as GetSceneColorTexture's; null when the last Render lit no
		// volume (and before the first).
		[[nodiscard]] nvrhi::ITexture* GetVolumetricFogTexture() const;
		// M45: the view's sky radiance totals (SkyViewResources::Totals, Renderer/SkyLighting.h: ten float4, the radiance SH9's
		// nine sums in xyz, then the solid angle in x, before the Sky's Intensity), what the view's last render with a Sky
		// regenerated or kept, borrowed until the next Render, a device loss's release or destruction; null before the view's
		// first render with a Sky. A relight capture reads the bake's sky from it (Renderer/ProbeRelight.h's MakeSkyRadianceSH9).
		[[nodiscard]] nvrhi::IBuffer* GetSkyRadianceTotals() const;
		// M26 (C26.1, R-TAA-VEL, R-SSR-IN; Docs/Decisions/0037-m26-contract.md decision 14, stream X-C): the last Render's
		// SceneVelocity (SceneVelocityFormat: the prepass's motion vectors) and SceneRoughness (SceneRoughnessFormat: SSR's
		// specular inputs), at the scene resolution, borrowed as GetSceneColorTexture's; null before the first Render. For
		// tests and diagnostics: the renderer's own passes read them directly.
		[[nodiscard]] nvrhi::ITexture* GetSceneVelocityTexture() const;
		[[nodiscard]] nvrhi::ITexture* GetSceneRoughnessTexture() const;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md, the W59.2 record): the last Render's SceneNormals
		// (SceneNormalsFormat: the prepass's octahedral view-space shading normals, the decals' included), borrowed as
		// GetSceneColorTexture's; null before the first Render. For tests and diagnostics.
		[[nodiscard]] nvrhi::ITexture* GetSceneNormalsTexture() const;
		// Monotonic, nonzero; increments after actual resize or CancelPicks, never wraps/reuses a generation.
		// Host calls CancelPicks on camera change, scene replacement, play target switch and hidden/minimized transition.
		// M10 image.Generation is exactly this value; options that change visible geometry also invalidate it.
		[[nodiscard]] uint64_t GetViewGeneration() const;
		// UI drawing only queues an owned click. Application::OnRenderSubmitted(frameIndex, submissionId) first calls
		// OnSubmitted on each view recorded in that frame, then drains matching clicks before any Render/Resize.
		// Uses that submitted image's copied PickTable, FrameIndex, SceneRevision and generation, not a newer camera/table.
		// InvalidState before a submitted picking render (including a newer recorded-but-unsubmitted Render); Conflict
		// when request FrameIndex/SceneRevision/ViewGeneration differs from that image. A rejected stale miss never clears
		// selection. Other errors follow AsyncPicker::Request. Pixel coordinates are framebuffer
		// pixels, not logical ImGui coordinates. The UI suppresses requests while ImGuizmo is hovered/active.
		// M18 (decision 6): X and Y are view pixels of GetFinalTexture; the pick reads EntityId at MapViewPixelToScenePixel
		// of the submitted image's output mapping, and a view pixel in the letterbox picks nothing (a PickResult with the
		// invalid UUID and PickId 0, like the background). M18's milestone review: a render whose output targets ran out of
		// memory keeps the letterbox texel of an earlier picking render; at the first scaled picking render, which has none,
		// a letterbox pixel's request fails alone with InvalidState.
		[[nodiscard]] Result<PickTicket> RequestPick(const PickRequest& request);
		[[nodiscard]] Result<std::optional<PickResult>> PollPick(PickTicket ticket, uint64_t currentFrameIndex);
		void CancelPicks();
		// Copy of this view's counters/timings, never a shared last-render value. Screenshot renderer owns separate history.
		[[nodiscard]] RenderStats GetRenderStats() const;
		// After the host submits the command list containing this view's Render, stamp this view's RenderTargetPool and
		// profiling frame with its actual submission. Main thread; nonzero submissionId belongs to this device (asserted).
		// Called for each rendered view, including ViewportCapture's private renderer, before another Render/Resize.
		// Does not wait. Required even for a no-camera clear, which NVRHI may not retain as a texture reference.
		// With pending recorded work, frameIndex must equal snapshot.FrameIndex (asserted); stamp once per Render, including
		// partial/error renders. Without pending work, no-op, so hosts can notify after an attempt that failed before recording.
		// Skipped frames receive no notification. Captures notify directly.
		// The application pacer covers GetLastSubmissionID AFTER its hook drains pick-copy submissions.
		void OnSubmitted(uint64_t frameIndex, uint64_t submissionId);

		// M18 (C18.3, decisions 26 and 27): the renderer's hooks in the recreation protocol (registered by Create, as
		// "SceneRenderer"). Release drops every per-view GPU object of the state, by resetting every member except its
		// back-references, its registration, its size, its stats history, its once-per-renderer log flags and its counters: the targets and the
		// output stage's targets, every target of its RenderTargetPool (RenderTargetPool::ReleaseAll), its binding-set caches
		// and material sets, its per-view buffers, its picker's staging copies and its profiler's queries; a pending Render
		// (awaiting OnSubmitted) is forgotten, the view generation increases (CancelPicks: every pending pick resolves as
		// cancelled), and GetFinalTexture and GetEntityIdTexture return null until the next Render. A per-view object a later
		// milestone adds to the state is released without code of its own. Recreate creates the per-view buffers and the
		// targets of the renderer's size again, as Create does, so GetFinalTexture is valid again; everything else is created
		// by the next Render. Errors: those of the creation (Gpu). Main thread, from GraphicsDevice::Recover. M18 (C18.4,
		// decision 43): the registration's TrimUnused hook trims the renderer's RenderTargetPool (its free targets).
		void ReleaseGpuObjects();
		[[nodiscard]] Status RecreateGpuObjects();
	private:
		// Create's renderer without its recreation registration: the back-references, the pool, the picker, the profiler, the
		// timing slots, the size, then RecreateGpuObjects. Create registers what it returns; a texture view's child (M52,
		// Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3F), which its parent's state owns, is never
		// registered, so the two share this one setup. Errors: RecreateGpuObjects' (Gpu).
		[[nodiscard]] static Result<Scope<SceneRenderer>> CreateUnregistered(GraphicsDevice& device, SceneRendererPipelines& pipelines, GpuResourceCache& cache,
			AssetManager& assets, uint32_t width, uint32_t height);
		// The back-references (the shared pipelines among them), the targets, the per-view and material buffers and the
		// stats (SceneRenderer.cpp).
		struct State;
	private:
		Scope<State> m_State;
	};

}
