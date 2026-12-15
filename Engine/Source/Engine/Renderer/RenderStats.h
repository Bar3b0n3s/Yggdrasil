#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Graphics/GpuProfiler.h"
#include "Engine/Renderer/RenderStage.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Value snapshots for §8.2 and §13.7. Timings are diagnostic, never simulation input or part of a state hash.
namespace Engine {

	struct RenderPassStats
	{
		std::string Name{}; // fixed pass-list order, stable names in ADR 0017
		double CpuMilliseconds = 0.0;
		double GpuMilliseconds = 0.0;
		bool GpuAvailable = false; // false means no completed sample, not zero GPU cost
		uint32_t DrawCalls = 0;
		uint32_t Dispatches = 0;
		uint32_t Triangles = 0;
		// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 3): the pass's GPU time in the last
		// completed GPU frame that timed a scope of its name (summed as GpuMilliseconds is), and that frame, which
		// RenderStatsHistory keeps across the frames that do not record the pass. GpuMilliseconds belongs to GpuFrameIndex
		// alone, the render as many renders before the latest as there are frames in flight, so a pass recorded only on some
		// frames may not meet it: a texture view's TextureView<k> row (Renderer/TextureViews.h) meets it when the render that
		// many renders before drew the view too, which in steady state happens only when its UpdateInterval divides the frames
		// in flight (GraphicsSpecification::FramesInFlight, 2 by default), and otherwise only after a render off the interval
		// (the slot's first image, a history reset, a new size or projection). LastGpuAvailable is false, and the others 0,
		// while no completed frame timed the name since the history started or was reset. Never part of the frame's GPU sum
		// (the GpuAvailable rows' GpuMilliseconds, AddRenderStatistics).
		bool LastGpuAvailable = false;
		double LastGpuMilliseconds = 0.0;
		uint64_t LastGpuFrameIndex = 0;
	};

	struct RenderStats
	{
		bool Available = false;     // no completed render/renderer none -> false and empty passes
		uint64_t FrameIndex = 0;    // CPU counters' frame
		uint64_t GpuFrameIndex = 0; // completed GPU timing frame; never relabel old samples as current
		bool GpuAvailable = false;
		uint32_t Width = 0;
		uint32_t Height = 0;
		// The snapshot's RenderQualitySettings this frame rendered with (RenderSnapshot::Quality: the project's
		// ProjectSettings.Rendering in every host); 0 and false while unavailable.
		uint32_t ShadowMapSize = 0;
		bool SsaoHalfResolution = false;
		// M26 (W26.2's review; Docs/Decisions/0037-m26-contract.md decision 10): the renders since the view's temporal
		// history (Renderer/TemporalHistory.h: its motion, TAA's jitter and history, auto-exposure's adaptation) last started
		// afresh: 0 for a render whose snapshot's history was reset (no camera or no CameraData::PreviousViewProjection: a
		// view's first render, a scene change, a camera cut, a capture's first render), else one more than this renderer's
		// previous render's, saturating. A host that applies its view's history on every render counts up; 0 every frame
		// means it does not.
		uint32_t HistoryFrames = 0;
		double CpuMilliseconds = 0.0;
		std::vector<RenderPassStats> Passes{};
		uint32_t VisibleMeshes = 0;
		uint32_t CulledSubmeshes = 0;
		uint32_t ShadowDraws = 0;
		uint32_t ShadowedSpotLights = 0;
		uint32_t DroppedSpotShadows = 0;
		// M23 (R-PLS, Docs/Decisions/0034-m23-contract.md decision 3): the point lights the frame shadowed (the plan's lights,
		// at most MaxPointShadowLights) and the visible shadow-casting point lights beyond that budget, lit unshadowed.
		uint32_t ShadowedPointLights = 0;
		uint32_t DroppedPointShadows = 0;
		uint32_t MemoryAllocationCount = 0; // tracked Vulkan device allocations, not NVRHI object count
		uint32_t MaxMemoryAllocationCount = 0;
		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 5): the snapshot's RenderQualitySettings::MaxShadedLights the
		// frame shaded at most (the project's Rendering.MaxShadedLights in every host); 0 while unavailable.
		uint32_t MaxShadedLights = 0;
		// M29 (decision 4): the shadowed point and spot lights whose maps the frame reused from the static shadow cache, without
		// drawing a caster (of ShadowedPointLights and ShadowedSpotLights; the spot atlas is reused whole or not at all).
		uint32_t CachedPointShadows = 0;
		uint32_t CachedSpotShadows = 0;
		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decisions 11 and 13; ADR 0042's phase-5 ledger: appended after M29's rows in
		// landing order, M28's following at its later landing): the snapshot's RenderQualitySettings::SsrHalfResolution this frame rendered with; and the SSR
		// trace's area in the completed GPU frame SsrAreaFrameIndex (read back, as the GPU timings are, once that frame's
		// submission completed): the trace image's 8 x 8 tiles (SsrTiles), those the trace covered (SsrTracedTiles) and the
		// trace pixels that traced in them (SsrTracedPixels; at half resolution each stands for four scene pixels), and the
		// trace's dispatch, its groups along x and its rows (SsrTraceGroups and SsrTraceRows, SsrPass::GetTraceGroups of
		// SsrTracedTiles; M32's milestone review). SsrAreaAvailable is false, and the counts 0, while no completed frame
		// recorded SSR, or the last completed frame recorded none.
		bool SsrHalfResolution = false;
		bool SsrAreaAvailable = false;
		uint64_t SsrAreaFrameIndex = 0;
		uint32_t SsrTiles = 0;
		uint32_t SsrTracedTiles = 0;
		uint32_t SsrTracedPixels = 0;
		uint32_t SsrTraceGroups = 0;
		uint32_t SsrTraceRows = 0;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 4; ADR 0042's phase-5 ledger: appended after M29's and M32's
		// rows, which landed first): the lights the frame shaded after culling (at most MaxShadedLights, M29's cap), the
		// visible lights beyond that cap (RENDER_LIGHT_LIMIT_EXCEEDED's), and the skinned meshes the Deform stage deformed for
		// the frame (a mesh with a skin; a morph-only mesh is not counted).
		uint32_t VisibleLights = 0;
		uint32_t DroppedLights = 0;
		uint32_t SkinnedMeshes = 0;
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3; its ledger: appended after M28's rows): the frame's
		// planar reflections (Renderer/PlanarReflections.h). PlanarReflections: those drawn (at most
		// MaxPlanarReflectionsPerView); DroppedPlanarReflections: the candidates (in view, facing the camera, in a Lit view
		// outside the wireframe) past that cap, or whose GPU objects, or the view's probe constants, could not be created this
		// render (the render returns that error), which fall back to the probes and SSR; CulledPlanarReflections: the
		// snapshot's others (out of view, facing away, a plane that is not finite, or in a view that draws none);
		// PlanarReflectionEntities: the drawn reflections' entities in slot order, slot k's cost the pass row
		// PlanarReflection<k>.
		uint32_t PlanarReflections = 0;
		uint32_t DroppedPlanarReflections = 0;
		uint32_t CulledPlanarReflections = 0;
		std::vector<UUID> PlanarReflectionEntities{};
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3; ADR 0060's ledger: first of phase 8's rows): the snapshot's
		// static set the frame rendered (RenderSnapshot::StaticSet: its items and its cells), the cells the camera's view did
		// not cull (its static work follows them), and the snapshot's dynamic mesh items (RenderSnapshot::Meshes). VisibleMeshes
		// and CulledSubmeshes count the static items and submeshes as they count the dynamic ones.
		uint32_t StaticItems = 0;
		uint32_t StaticCells = 0;
		uint32_t StaticCellsVisible = 0;
		uint32_t DynamicItems = 0;
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger: appended after M43's
		// rows): SkyUpdates, 1 when the render regenerated its Sky's image-based light (the sky's key changed, SkyLightingKey:
		// its atmosphere, its Sun's and Moon's directions and authored colours, its cloud layer's coverage, or the clouds' drift
		// past a SkyCloudLightingStep) and 0 otherwise; RelitIrradianceVolumes, the view's irradiance volumes the render relit by
		// its sky (Renderer/ProbeRelight.h).
		uint32_t SkyUpdates = 0;
		uint32_t RelitIrradianceVolumes = 0;
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K; ADR 0060's phase-8 ledger: appended):
		// the main view's mesh levels of detail (Renderer/MeshLod.h). MeshLodDraws: the submesh draws of each level (0 to
		// MaxMeshLods - 1), both draws of a cross-fade counted; LodCrossFades: the items drawn inside a fade band (two
		// levels); DistanceCulledMeshes: the items at or beyond their RenderDistance's CullDistance from the camera. All
		// deterministic for a fixed camera.
		std::array<uint32_t, 5> MeshLodDraws{};
		uint32_t LodCrossFades = 0;
		uint32_t DistanceCulledMeshes = 0;
		// M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: after M46's fields): WaterSurfaces, the snapshot's
		// waters when the Water pass's RecordSurface succeeds (it draws every one), 0 when it does not record or fails; Underwater,
		// whether the Underwater pass recorded (the camera's near plane may lie under a water and the Water pass drew).
		uint32_t WaterSurfaces = 0;
		bool Underwater = false;
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3K; phase 9's ledger: after M47's fields): the scatter
		// (Renderer/RenderFoliage.h). FoliageInstances and FoliageCells: the instances and cells of the render's Foliage items;
		// FoliageCellsVisible: the foliage cells the camera's view did not cull; FoliageInstancesVisible: the instances it drew a
		// submesh of. Foliage instances also count in MeshLodDraws, LodCrossFades, DistanceCulledMeshes and CulledSubmeshes (a
		// whole culled cell's submeshes included), as static items do, and never in StaticItems, StaticCells, StaticCellsVisible
		// or VisibleMeshes.
		uint32_t FoliageInstances = 0;
		uint32_t FoliageCells = 0;
		uint32_t FoliageCellsVisible = 0;
		uint32_t FoliageInstancesVisible = 0;
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3M; ADR 0060's phase-9 ledger: after M47's
		// fields and M49's foliage fields): the view's texture views (RenderSnapshot::TextureViews, Renderer/TextureViews.h).
		// TextureViews: the slots rendered this render; SkippedTextureViews: the slots waiting for their interval;
		// DroppedTextureViews: the texture views past the cap of four, and the slots whose renderer or image could not be
		// created; TextureViewCameras: the slots' cameras, in slot order.
		uint32_t TextureViews = 0;
		uint32_t SkippedTextureViews = 0;
		uint32_t DroppedTextureViews = 0;
		std::vector<UUID> TextureViewCameras{};
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3J; ADR 0060's phase-10 ledger: after M52's fields): the
		// terrains (Renderer/TerrainPass.h). TerrainChunks: the chunk draws of the view's TerrainDepthNormal; TerrainShadowChunks:
		// the terrain chunks the shadow faces drew, each face's counted; TerrainShadowDraws: the instanced draws they took, one per
		// (face, terrain, chunk mesh). ShadowDraws keeps counting the mesh casters' rows alone.
		uint32_t TerrainChunks = 0;
		uint32_t TerrainShadowChunks = 0;
		uint32_t TerrainShadowDraws = 0;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3J; ADR 0060's phase-11 ledger: after M54's fields): the
		// view's decals (Renderer/DecalPrepare.h) and trails (Renderer/TrailPlan.h). Decals: the decals the view drew; DroppedDecals:
		// those its layers and frustum kept but its cap of MaxDecalsPerView, the material layers the frame's views share, or a
		// failed creation dropped; DecalMaterials: the material layers its drawn decals use; TrailSegments: the trail segments the
		// Particles row drew.
		uint32_t Decals = 0;
		uint32_t DroppedDecals = 0;
		uint32_t DecalMaterials = 0;
		uint32_t TrailSegments = 0;
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3J; ADR 0060's phase 11 ledger: after M54's fields, M59's four at the
		// merge): the view's Precipitation row's drops and splashes drawn (their instances; 0 when the view draws none).
		uint32_t PrecipitationDrops = 0;
		uint32_t PrecipitationSplashes = 0;
		// M61 (decision 3C): the particles the view's Particles row drew lit (their emitters' ParticleLook Lit).
		uint32_t LitParticles = 0;
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3J; ADR 0060's phase 12 ledger: after M61's LitParticles):
		// the froxels of the view's volumetric fog grid (columns x rows x slices; 0 when the view lights no volume).
		uint32_t VolumetricFroxels = 0;
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B; ADR 0088's ledger: after M64's
		// VolumetricFroxels): this render's static preparation and deformations, which name an island's frames without wall
		// time: the static cells it prepared or mapped from the cache's shared preparations (StaticCellsPrepared, foliage cells
		// included: cells it met for the first time or again after a mirror moved), the items whose shared preparation ran in
		// it (StaticItemsPrepared: 0 when another renderer of the cache prepared them), the cells of its set the frame's
		// preparation budget left unprepared (StaticCellsPending), the static records its acquisition wrote
		// (StaticRecordsWritten: the new cells'; a grown buffer copies the held ones on the GPU) and the deformation entries
		// whose buffers it created (DeformEntriesCreated).
		uint32_t StaticCellsPrepared = 0;
		uint32_t StaticItemsPrepared = 0;
		uint32_t StaticCellsPending = 0;
		uint32_t StaticRecordsWritten = 0;
		uint32_t DeformEntriesCreated = 0;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3K; ADR 0091's ledger: after M67's fields): the
		// render origin of the view's snapshot (RenderSnapshot::Origin), a multiple of RenderOriginGrid on every axis; 0 for a
		// view whose camera lies within 128 m of the world origin.
		glm::dvec3 RenderOrigin = glm::dvec3(0.0);
	};

	// M32 (decision 13): the SSR area of one completed frame, which RenderStatsHistory::PublishSsrArea merges into the
	// latest stats: unavailable when the frame recorded no SSR.
	struct RenderSsrAreaSample
	{
		bool Available = false;
		uint64_t FrameIndex = 0;
		uint32_t Tiles = 0;
		uint32_t TracedTiles = 0;
		uint32_t TracedPixels = 0;
		uint32_t TraceGroups = 0;
		uint32_t TraceRows = 0;
	};

	struct RenderPassCounters
	{
		uint32_t DrawCalls = 0;
		uint32_t Dispatches = 0;
		uint32_t Triangles = 0;
	};

	// Borrowed per-view recording boundary, owned on the stack by SceneRenderer::Render. stats/profiler outlive it;
	// passes retain neither this object nor its command list. Main thread. No Graphics -> Renderer dependency.
	// nowSeconds is an owned callback to a monotonic CPU diagnostic clock, never a simulation clock. CPU-only tests
	// inject a manual clock and null profiler/list. Production passes supply the view's profiler and open list.
	class RenderRecordingContext
	{
	public:
		RenderRecordingContext(RenderStats& stats, std::function<double()> nowSeconds, GpuProfiler* profiler = nullptr);
		~RenderRecordingContext();
		RenderRecordingContext(const RenderRecordingContext&) = delete;
		RenderRecordingContext& operator=(const RenderRecordingContext&) = delete;
		// Flat, nonnested scopes; names/order are ADR0017's pass list. Copies name. A repeated name accumulates CPU time
		// and counters into the same row; GPU samples of that name sum. Null list means CPU-only (Prepare).
		// A non-null list always gets debug markers, even with a null profiler (busy timing slot); it outlives this scope.
		// Begin/End pairing, finite monotonic clock and no open scope at destruction are asserted programmer invariants.
		void BeginPass(std::string_view name, nvrhi::ICommandList* commandList = nullptr);
		// Ends GPU scope/marker and adds measured CPU duration plus saturating uint32 counters to the current CPU frame.
		// Every success/error path closes a begun scope; counts describe work actually recorded, not candidate draws.
		void EndPass(const RenderPassCounters& counters);
		// M18 (C18.1, the GPU-zone hook; Docs/Decisions/0029-m18-contract.md decision 4). SceneRenderer::Render calls
		// BeginStage before a stage's first pass and EndStage after its last, for every RenderStage in order, whether or not
		// the stage records a pass, so a hook sees every boundary of every Render. With a non-null `commandList` (null for
		// Prepare, which records no GPU work) and a profiler, the stage is one GPU zone named "Stage:<RenderStageToString>"
		// that the stage's pass scopes nest in (depth 1); with a non-null list it always gets its debug marker. Every stage is
		// also a CPU zone of the same name in the process profiler (Profiler::RecordZone), so profiler.capture shows the
		// stages on both timelines. A stage is never a stats row (no pass is named "Stage:..."). Stages do not nest, and
		// BeginPass and EndPass stay valid outside any stage (the context's CPU-only users). Asserted: no BeginStage while a
		// stage or a pass is open; EndStage only for an open stage without an open pass. No stage may be open at destruction,
		// unless an exception unwinds the recording (M18's milestone review): a vk::SystemError thrown out of NVRHI in the
		// middle of a pass or a stage (a device loss that an upload's first write meets) on its way to the frame boundary,
		// which recovers the device. The destructor then ends the open stage's CPU zone and leaves its GPU scopes open: the
		// device-loss release replaces the renderer's GpuProfiler, and the list is retired without being submitted.
		void BeginStage(RenderStage stage, nvrhi::ICommandList* commandList = nullptr);
		void EndStage();
	private:
		struct State;
		Scope<State> m_State{};
	};

	// A CPU copy of one view's samples. No global or shared "last viewport": scene, game and captures own separate
	// histories. The per-view renderer owns a GpuProfiler (reuse Graphics' query pool) for command recording; this value
	// collector merges completed samples without polling/waiting itself. Main thread, never retains caller-owned sample storage.
	class RenderStatsHistory
	{
	public:
		RenderStatsHistory() = default;
		void PublishCpu(RenderStats stats);
		// Consumes only GpuProfiler::GetLastFrameResult(), never an inferred slot/frame plus GetLastFrameSamples().
		// Copies values, retains no reference. Unavailable clears GPU availability/timings (FrameIndex is then ignored);
		// available older frames are ignored. Match by pass name, summing repeated scopes; absent names stay unavailable.
		// PublishCpu retains source-tagged GPU values only for matching names, never invents timing for newly enabled passes.
		// M18 (C18.1, R-PROF; decision 11): an available frame's samples (stages and passes) are also merged into the
		// process profiler's timeline (Profiler::SubmitGpuZones), each at its frame's recording start on the profiler's clock
		// plus its StartMilliseconds, with its Depth, so profiler.capture's Chrome trace shows them beside the CPU zones; a
		// frame is merged once, however often it is published.
		void PublishGpu(const GpuTimingFrame& frame);
		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 13): the SSR area of a completed frame, as PublishGpu publishes its
		// timings: a sample older than the last published one is ignored; otherwise it sets RenderStats' SsrArea members (the
		// counts 0 when unavailable), which PublishCpu then keeps.
		void PublishSsrArea(const RenderSsrAreaSample& sample);
		// Owns this value; reference valid until the next Publish/Reset. A renderer keeps one history for its lifetime (a scene
		// replacement does not reset it: rows carry their frame indices); Reset returns it to the unavailable state.
		//
		// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 3): beside the GPU frame's own
		// values, every row carries the last GPU sample of its name (RenderPassStats' LastGpu members). PublishGpu keeps, for
		// each scope name an available frame timed (its repeated scopes summed; the stages' names too, which no row reads), the
		// time and that frame, replacing what an earlier frame left; an unavailable frame and an older one change nothing kept.
		// PublishCpu and PublishGpu give each row the sample of its name. Reset forgets them.
		[[nodiscard]] const RenderStats& GetLatest() const;
		void Reset();
	private:
		// The last GPU sample of one scope name: its time summed over the frame's scopes of the name, and that frame.
		struct LastGpuSample
		{
			double Milliseconds = 0.0;
			uint64_t FrameIndex = 0;
		};

		// Gives `pass` the last sample of its name, or none.
		void ApplyLastGpuSample(RenderPassStats& pass) const;
	private:
		RenderStats m_Latest{};
		std::map<std::string, LastGpuSample, std::less<>> m_LastGpuSamples{};
		uint64_t m_LastGpuFrameIndex = 0;
		bool m_HasGpuFrame = false;
		uint64_t m_LastSsrAreaFrameIndex = 0;
		bool m_HasSsrArea = false;
	};

}
