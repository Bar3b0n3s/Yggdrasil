#pragma once

#include <cstdint>

// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the performance readout's struct, in a header of M28's own so
// that the readout rows phase 5's ledger gives M29 (its light rows) and M32 (its SSR row) join it at their merges, appended
// in landing order, without touching Scripting/ScriptHost.h, whose ledger row closes it to them. ScriptHost.h includes it.

namespace Engine {

	// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): Application.GetStats, the performance readout. Frame-paced
	// observations, never simulation state: a fixed-step gameplay callback cannot read them (ParticleEmitter:GetParticleCount's
	// rule). The render counters are the game view's last rendered frame (its passes' draw calls, triangles and GPU times,
	// the GPU times of the frame the profiler last read back); without a renderer RenderAvailable is false and they are 0.
	struct ScriptPerformanceStats
	{
		bool RenderAvailable = false;
		bool GpuAvailable = false;
		double Fps = 0.0;
		double CpuMilliseconds = 0.0;
		double GpuMilliseconds = 0.0;
		uint32_t VisibleLights = 0;
		uint32_t DroppedLights = 0;
		uint32_t ShadowedLights = 0; // the shadowed spot and point lights
		uint32_t DrawCalls = 0;
		uint64_t Triangles = 0;
		uint32_t Particles = 0; // the live particles after the last Particles phase
		uint32_t SkinnedMeshes = 0;
		uint32_t Bodies = 0; // the 3D and 2D worlds' bodies
		uint32_t ActiveBodies = 0;
		uint32_t Entities = 0;
		uint64_t ScriptHeapBytes = 0;
		// M29's light rows (Docs/Decisions/0044-m29-light-limits.md decisions 4 and 5; ADR 0042's phase-5 ledger, carried by M28
		// at its later landing): the shaded-light cap the frame rendered with, and the shadowed point and spot lights whose maps
		// it reused from the static shadow cache.
		uint32_t MaxShadedLights = 0;
		uint32_t CachedPointShadows = 0;
		uint32_t CachedSpotShadows = 0;
		// M32's SSR row (Docs/Decisions/0047-m32-fog-ssr.md decision 13, carried the same way): the area the SSR trace covered
		// in the last completed GPU frame that recorded it: the trace image's 8 x 8 tiles, those it traced and the trace
		// pixels that traced; 0 while unavailable (no completed frame with SSR).
		uint32_t SsrTiles = 0;
		uint32_t SsrTracedTiles = 0;
		uint32_t SsrTracedPixels = 0;
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the planar reflections the frame drew and those it dropped
		// past the cap of 4 or for want of their GPU objects or the view's probe constants (RenderStats' PlanarReflections and
		// DroppedPlanarReflections).
		uint32_t PlanarReflections = 0;
		uint32_t DroppedPlanarReflections = 0;
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3; ADR 0060's ledger: first of phase 8's members): the
		// session's last tick's work (PlaySession::GetLastTickWork: TransformsUpdated, the world matrices recomputed;
		// EntitiesVisited, the entities its per-tick passes visited; StaticCellRebuilds, the static cells its frame phase's
		// extraction rebuilt or removed, never an editor view's), the static items of its scene's last render extraction's set
		// (StaticItems; both in every mode, a renderer or not: extraction runs either way), and the static cells the game
		// view's camera did not cull whole (StaticCellsVisible, RenderStats').
		uint32_t TransformsUpdated = 0;
		uint32_t EntitiesVisited = 0;
		uint32_t StaticCellRebuilds = 0;
		uint32_t StaticItems = 0;
		uint32_t StaticCellsVisible = 0;
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger: after M43's members): 1 when
		// the frame regenerated its Sky's image-based light, else 0 (RenderStats::SkyUpdates).
		uint32_t SkyUpdates = 0;
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K; ADR 0060's phase-8 ledger: appended after
		// M45's SkyUpdates): the mesh items the frame drew cross-fading two levels of detail and those it culled by their
		// RenderDistance's CullDistance (RenderStats' LodCrossFades and DistanceCulledMeshes).
		uint32_t LodCrossFades = 0;
		uint32_t DistanceCulledMeshes = 0;
		// M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: after M46's members): the water surfaces the frame
		// drew (RenderStats' WaterSurfaces).
		uint32_t WaterSurfaces = 0;
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E; phase 9's ledger: the first of the phase's
		// members): the SubScene anchors whose island is Loaded, and the entities those islands' placements created
		// (SubSceneSystem::CountLoaded and CountPlacedEntities); deterministic, in every mode.
		uint32_t SubScenesLoaded = 0;
		uint32_t SubSceneEntities = 0;
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3J; phase 9's ledger: after M50's members): the scatter's instances in
		// the game view's frame and those it drew a submesh of (RenderStats' FoliageInstances and FoliageInstancesVisible).
		uint32_t FoliageInstances = 0;
		uint32_t FoliageInstancesVisible = 0;
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3M; phase 9's ledger: after M50's and M49's
		// members): the texture views the frame rendered and those it could not render (past the cap, or not created):
		// RenderStats' TextureViews and DroppedTextureViews; a texture view waiting for its interval is in neither.
		uint32_t TextureViews = 0;
		uint32_t DroppedTextureViews = 0;
		// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 4; after M52's members): the
		// process's memory and its audio, read in every host as stats.get reads them. ProcessHeapBytes: the committed bytes of
		// the heap the C runtime allocates from (Platform/ProcessHeap.h, stats.get's processHeapCommittedBytes), with
		// ProcessHeapAvailable false and the bytes 0 where the platform has no measure (Linux and macOS) or the query fails.
		// Voices: the audio engine's live voices (AudioEngineStats::LiveVoices, stats.get's voices), playing or paused; 0 in a
		// session without an audio engine.
		bool ProcessHeapAvailable = false;
		uint64_t ProcessHeapBytes = 0;
		uint32_t Voices = 0;
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3H; phase 12's ledger: after Voices): the physics compositions
		// the session's scene caused since it started (PhysicsCompositionStats::Compositions, the setup's included;
		// deterministic); the SubScene anchors Preparing (deterministic); the activations of the current scene that waited for
		// their preparation and the longest wait in milliseconds (wall time); and the assets the session released at its host's
		// safe points (PlaySession::GetReleasedAssetCount). The last three are outside the state hash.
		uint32_t PhysicsCompositions = 0;
		uint32_t SubScenesPreparing = 0;
		uint32_t SubSceneStalls = 0;
		double SubSceneStallMilliseconds = 0.0;
		uint32_t ReleasedAssets = 0;
	};

}
