#pragma once

#include "Engine/Automation/Methods/AutomationTypes.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace Engine {

	class AutomationMethodContext;
	class MethodRegistry;
	class TypeRegistry;
	struct RenderStats;

	struct StatsGetParams
	{
		// ADR 0038 (friction F09): false leaves the per-view render statistics out (StatsGetResult::Views stays empty), for a
		// counter read such as the soak check's; true, the default, reports them.
		bool Views = true;
	};

	// Approximate diagnostic telemetry, never simulation state. Converts nonnegative observations to finite float:
	// NaN and negative values become zero; positive overflow (including infinity) saturates to float's maximum.
	// Hosts use this before narrowing their double observations or byte counters. Frame identities stay exact strings.
	[[nodiscard]] float ToStatsTelemetry(double value);

	struct StatsPassSummary
	{
		std::string Name{};
		float CpuMilliseconds = 0.0f;
		float GpuMilliseconds = 0.0f;
		bool GpuAvailable = false;
		uint32_t DrawCalls = 0;
		uint32_t Dispatches = 0;
		uint32_t Triangles = 0;
		// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 3): RenderPassStats'
		// LastGpuMilliseconds and LastGpuFrameIndex (exact decimal; 0 and empty while LastGpuAvailable is false).
		float LastGpuMilliseconds = 0.0f;
		std::string LastGpuFrame{};
	};

	struct StatsViewSummary
	{
		std::string Name{}; // "scene" or "game"; never the transient screenshot view
		bool Available = false;
		std::string Frame{}; // exact decimal uint64, not rounded through JSON's floating number
		std::string GpuFrame{};
		bool GpuAvailable = false;
		uint32_t Width = 0;
		uint32_t Height = 0;
		float CpuMilliseconds = 0.0f;
		std::vector<StatsPassSummary> Passes{};
		uint32_t ShadowDraws = 0;
		uint32_t ShadowedSpotLights = 0;
		uint32_t DroppedSpotShadows = 0;
		uint32_t ShadowedPointLights = 0; // M23 (R-PLS): RenderStats::ShadowedPointLights
		uint32_t DroppedPointShadows = 0;
		// The quality settings the recorded frame rendered with (RenderStats; the project's ProjectSettings.Rendering, in
		// the Editor and in an exported Runtime alike); 0 and false while unavailable.
		uint32_t ShadowMapSize = 0;
		bool SsaoHalfResolution = false;
		// M26 (W26.2's review): RenderStats::HistoryFrames, the renders since the view's temporal history started afresh.
		uint32_t HistoryFrames = 0;
		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 5): RenderStats::MaxShadedLights, the shaded-light cap in force.
		uint32_t MaxShadedLights = 0;
		// M29 (decision 4): RenderStats::CachedPointShadows and CachedSpotShadows.
		uint32_t CachedPointShadows = 0;
		uint32_t CachedSpotShadows = 0;
		// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 13; ADR 0042's phase-5 ledger: appended in landing order):
		// RenderStats::SsrHalfResolution, and the SSR trace's area in the completed frame SsrAreaFrame (exact decimal, empty while
		// unavailable): the trace image's tiles, the tiles traced and the trace pixels that traced, 0 while unavailable.
		bool SsrHalfResolution = false;
		std::string SsrAreaFrame{};
		uint32_t SsrTiles = 0;
		uint32_t SsrTracedTiles = 0;
		uint32_t SsrTracedPixels = 0;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 4; appended after M29's and M32's rows, which landed first):
		// RenderStats::VisibleLights, DroppedLights and SkinnedMeshes.
		uint32_t Lights = 0;
		uint32_t DroppedLights = 0;
		uint32_t SkinnedMeshes = 0;
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3; its ledger: appended after M28's rows):
		// RenderStats::PlanarReflections, DroppedPlanarReflections, CulledPlanarReflections and PlanarReflectionEntities (each
		// entity's id as UUID::ToString gives it, in slot order).
		uint32_t PlanarReflections = 0;
		uint32_t DroppedPlanarReflections = 0;
		uint32_t CulledPlanarReflections = 0;
		std::vector<std::string> PlanarReflectionEntities{};
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3; ADR 0060's ledger: first of phase 8's rows): RenderStats'
		// StaticItems, StaticCells, StaticCellsVisible and DynamicItems.
		uint32_t StaticItems = 0;
		uint32_t StaticCells = 0;
		uint32_t StaticCellsVisible = 0;
		uint32_t DynamicItems = 0;
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger: appended after M43's
		// rows): RenderStats::SkyUpdates and RelitIrradianceVolumes.
		uint32_t SkyUpdates = 0;
		uint32_t RelitIrradianceVolumes = 0;
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K; ADR 0060's phase-8 ledger: appended after
		// M43's and M45's fields): RenderStats::MeshLodDraws (one count per level, 0 to MaxMeshLods - 1), LodCrossFades and
		// DistanceCulledMeshes.
		std::vector<uint32_t> MeshLodDraws{};
		uint32_t LodCrossFades = 0;
		uint32_t DistanceCulledMeshes = 0;
		// M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: after M46's fields): RenderStats::WaterSurfaces and
		// Underwater.
		uint32_t WaterSurfaces = 0;
		bool Underwater = false;
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3K; phase 9's ledger: first of phase 9's fields, after M47's):
		// RenderStats' FoliageInstances, FoliageCells, FoliageCellsVisible and FoliageInstancesVisible.
		uint32_t FoliageInstances = 0;
		uint32_t FoliageCells = 0;
		uint32_t FoliageCellsVisible = 0;
		uint32_t FoliageInstancesVisible = 0;
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3M; phase 9's ledger: after M47's fields and
		// M49's): RenderStats::TextureViews, SkippedTextureViews, DroppedTextureViews and TextureViewCameras (UUID text, slot
		// order).
		uint32_t TextureViews = 0;
		uint32_t SkippedTextureViews = 0;
		uint32_t DroppedTextureViews = 0;
		std::vector<std::string> TextureViewCameras{};
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3J; phase 10's ledger: after M52's fields):
		// RenderStats' TerrainChunks, TerrainShadowChunks and TerrainShadowDraws.
		uint32_t TerrainChunks = 0;
		uint32_t TerrainShadowChunks = 0;
		uint32_t TerrainShadowDraws = 0;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3J; phase 11's ledger: after M54's fields): RenderStats'
		// Decals, DroppedDecals, DecalMaterials and TrailSegments.
		uint32_t Decals = 0;
		uint32_t DroppedDecals = 0;
		uint32_t DecalMaterials = 0;
		uint32_t TrailSegments = 0;
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3J; ADR 0060's phase 11 ledger: after M54's fields, M59's four at the
		// merge): RenderStats' PrecipitationDrops and PrecipitationSplashes.
		uint32_t PrecipitationDrops = 0;
		uint32_t PrecipitationSplashes = 0;
		uint32_t LitParticles = 0; // M61 (decision 3C): RenderStats::LitParticles
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3J; ADR 0060's phase 12 ledger: after M61's LitParticles):
		// RenderStats::VolumetricFroxels.
		uint32_t VolumetricFroxels = 0;
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B; ADR 0088's ledger: after M64's
		// VolumetricFroxels): RenderStats' StaticCellsPrepared, StaticItemsPrepared, StaticCellsPending, StaticRecordsWritten
		// and DeformEntriesCreated.
		uint32_t StaticCellsPrepared = 0;
		uint32_t StaticItemsPrepared = 0;
		uint32_t StaticCellsPending = 0;
		uint32_t StaticRecordsWritten = 0;
		uint32_t DeformEntriesCreated = 0;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3K; ADR 0091's ledger: after M67's fields):
		// RenderStats::RenderOrigin, exact in float (a multiple of 256 m).
		glm::vec3 RenderOrigin = glm::vec3(0.0f);
	};

	// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3I): the play session's photo album (PhotoAlbum::GetStats): the
	// photos waiting for a capture or a write, the images kept to show and their bytes, and the host's last capture time.
	struct StatsPhotos
	{
		uint32_t Pending = 0;
		uint32_t Shown = 0;
		float ShownBytes = 0.0f;
		float LastCaptureMilliseconds = 0.0f;
	};

	// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3H): the last physics mark the play session ignored
	// (PhysicsCompositionStats::LastIgnored): its world tick, cause, entity (16 hex digits, empty for none), the entity's path
	// (Scene::GetEntityPath, empty once it is gone) and component.
	struct StatsIgnoredMark
	{
		uint32_t Tick = 0;
		std::string Cause{};
		std::string Entity{};
		std::string Path{};
		std::string Component{};
	};

	// M65 (decision 3H; phase 12's ledger: after StatsPhotos): the structure's counters of the play session: its physics
	// compositions (PhysicsSystem::GetCompositionStats) and its scripts' name and tag index (ScriptEngine::GetLookupStats).
	struct StatsStructure
	{
		uint32_t PhysicsCompositions = 0;
		uint32_t PhysicsWholeCompositions = 0;
		uint32_t PhysicsUnitsComposed = 0;
		uint32_t PhysicsWritesIgnored = 0;
		uint32_t AssetCompositions = 0;
		uint32_t LastCompositionTick = 0;
		std::string LastCompositionCause{};
		EntitySummary LastCompositionEntity{};
		std::string LastCompositionComponent{};
		StatsIgnoredMark LastIgnored{};
		uint32_t LookupRebuilds = 0;
		uint32_t LookupUpdates = 0;
	};

	// M65 (decision 3H; after StatsStructure): the island streaming's counters: the play session's preparations and activation
	// waits (SubSceneSystem::GetStreamingStats) and released assets (PlaySession::GetReleasedAssetCount), and the host's GPU
	// prefetch and released mirrors (GpuResourceCacheStats, GpuResourceCache::CollectReleased).
	struct StatsSubSceneStreaming
	{
		uint32_t Preparing = 0;
		uint32_t Stalls = 0;
		float LastStallMilliseconds = 0.0f;
		float MaxStallMilliseconds = 0.0f;
		uint32_t PrefetchQueued = 0;
		float PrefetchUploadedBytes = 0.0f;
		uint32_t LateUploads = 0;
		uint32_t ReleasedAssets = 0;
		uint32_t ReleasedMirrors = 0;
	};

	struct StatsGetResult
	{
		float Fps = 0.0f;
		float CpuMilliseconds = 0.0f;
		float DroppedSeconds = 0.0f; // accumulated scheduler dropped time; reset with the session
		uint32_t Entities = 0;
		uint32_t Bodies = 0;
		uint32_t Voices = 0;
		bool ScriptAvailable = false; // false means there is no live script VM, not "zero memory used"
		float ScriptHeapBytes = 0.0f;
		float ScriptSoftLimitBytes = 0.0f;
		float ScriptHardLimitBytes = 0.0f;
		// M25's soak (Docs/Decisions/0036-m25-tetris-pixel-art.md, "The soak"): the committed bytes of the heap the C runtime
		// allocates from (ProcessHeap, Platform/ProcessHeap.h), which the hardening soak's memory rule measures; false and 0
		// where the platform has no measure (Linux and macOS, ADR 0028 decision 10) and when the query fails.
		bool ProcessHeapAvailable = false;
		float ProcessHeapCommittedBytes = 0.0f;
		uint32_t MemoryAllocationCount = 0;
		uint32_t MaxMemoryAllocationCount = 0;
		std::vector<StatsViewSummary> Views{}; // scene then game; Runtime game only
		// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decision 31; the plan's device-loss counter): the device losses the
		// host recovered from since it started (GraphicsDevice::GetRecoveryCount), in the Editor and the Runtime; 0 with
		// renderer none. Filled and registered ("deviceLosses") by W18.3's integration.
		uint32_t DeviceLosses = 0;
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the play session's awake bodies of both worlds and its
		// live particles (SessionStatistics); 0 without a session.
		uint32_t ActiveBodies = 0;
		uint32_t Particles = 0;
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3; first of phase 8's top-level fields): the play session's
		// last tick's work (PlaySession::GetLastTickWork: the world matrices recomputed in it and its frame phase, the
		// entities its per-tick passes visited, and the static cells its frame phase's extraction rebuilt or removed, never an
		// editor view's); 0 without a session.
		uint32_t TransformsUpdated = 0;
		uint32_t EntitiesVisited = 0;
		uint32_t StaticCellRebuilds = 0;
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3H; phase 9's only top-level fields, the first): the
		// play session's SubScene anchors whose island is Loaded and the entities those islands' placements created
		// (SessionStatistics); 0 without a session.
		uint32_t SubScenesLoaded = 0;
		uint32_t SubSceneEntities = 0;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3I; phase 11's ledger: after subSceneEntities): the play
		// session's photos (StatsPhotos); zeros without a session.
		StatsPhotos Photos{};
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3J; ADR 0060's phase 11 ledger: after M60's photos): the play
		// session's ParticleWorld contacts in its last Particles phase (SessionStatistics); 0 without a session.
		uint32_t ParticleCollisions = 0;
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3H; phase 12's ledger: after particleCollisions, and so after
		// M64's view field on the merged tree): the structure's counters and the island streaming's; zeros without a session,
		// but for the host's prefetch and released mirrors.
		StatsStructure Structure{};
		StatsSubSceneStreaming SubSceneStreaming{};
	};

	// Owned diagnostic copy of one displayed renderer's history, preserving both CPU and delayed GPU identities.
	// No rendering, waits, asset access or mutation. An unavailable history produces only the supplied view name.
	[[nodiscard]] StatsViewSummary MakeStatsViewSummary(std::string name, const RenderStats& stats);

	namespace Automation {

		// Copies host observations only: no GPU wait, render, frame advance, cache eviction, or simulation mutation.
		// Main thread. CPU/body/voice data remains available with renderer none; view.Available/GpuAvailable report absent
		// samples explicitly. InvalidState without an open project/host; Unsupported only for a host lacking the service.
		[[nodiscard]] Result<StatsGetResult> StatsGet(AutomationMethodContext& context, const StatsGetParams& params);

	}

	void RegisterStatsMethodTypes(TypeRegistry& registry);
	// stats.get: read-only, AllowedInBatch, SupportsDryRun, Runtime subset, not launcher, not MCP tool.
	void RegisterStatsMethods(MethodRegistry& methods);

}
