#include "EnginePCH.h"
#include "Engine/Automation/Methods/StatsMethods.h"

#include "Engine/Automation/Methods/AutomationMethodContext.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Platform/ProcessHeap.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PhotoAlbum.h"
#include "Engine/Session/PlaySession.h"
#include "Engine/Session/SessionStatistics.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace Engine {

	float ToStatsTelemetry(double value)
	{
		if (!(value > 0.0))
			return 0.0f;
		constexpr float Maximum = std::numeric_limits<float>::max();
		return value >= static_cast<double>(Maximum) ? Maximum : static_cast<float>(value);
	}

	Result<StatsGetResult> Automation::StatsGet(AutomationMethodContext& context, const StatsGetParams& params)
	{
		ENGINE_TRY_ASSIGN(StatsGetResult result, context.GetHostStatistics());
		if (!params.Views)
			result.Views.clear();
		// M21's milestone review: the bodies of both physics worlds, so the hardening soak's no-growth rule sees 2D bodies too;
		// M28: their awake bodies and the live particles (SessionStatistics).
		if (const PlaySession* session = context.GetPlaySession(); session != nullptr)
		{
			const SessionStatistics counters = ReadSessionStatistics(*session);
			result.Bodies = counters.Bodies;
			result.ActiveBodies = counters.ActiveBodies;
			result.Particles = counters.Particles;
			// M43: the last tick's work and the last extraction's static cell rebuilds.
			result.TransformsUpdated = counters.TransformsUpdated;
			result.EntitiesVisited = counters.EntitiesVisited;
			result.StaticCellRebuilds = counters.StaticCellRebuilds;
			// M50: the loaded islands.
			result.SubScenesLoaded = counters.SubScenesLoaded;
			result.SubSceneEntities = counters.SubSceneEntities;
			// M60: the session's photos.
			const PhotoAlbumStats photos = session->GetPhotos().GetStats();
			result.Photos = StatsPhotos{ .Pending = static_cast<uint32_t>(std::min<uint64_t>(photos.Pending, std::numeric_limits<uint32_t>::max())),
				.Shown = static_cast<uint32_t>(std::min<uint64_t>(photos.Shown, std::numeric_limits<uint32_t>::max())),
				.ShownBytes = ToStatsTelemetry(static_cast<double>(photos.ShownBytes)),
				.LastCaptureMilliseconds = ToStatsTelemetry(photos.LastCaptureMilliseconds) };
			// M61: the last Particles phase's ParticleWorld contacts.
			result.ParticleCollisions = counters.ParticleCollisions;
			// M65: the structure's counters, and the session's part of the island streaming's (the host filled the prefetch's and
			// the released mirrors).
			const PhysicsCompositionStats& physics = counters.Structure.Physics;
			StatsStructure& structure = result.Structure;
			structure.PhysicsCompositions = ToAutomationCounter(physics.Compositions);
			structure.PhysicsWholeCompositions = ToAutomationCounter(physics.WholeCompositions);
			structure.PhysicsUnitsComposed = physics.LastUnits;
			structure.PhysicsWritesIgnored = ToAutomationCounter(physics.WritesIgnored);
			structure.AssetCompositions = ToAutomationCounter(physics.AssetCompositions);
			structure.LastCompositionTick = ToAutomationCounter(physics.LastComposition.Tick);
			structure.LastCompositionCause = std::string(PhysicsCompositionCauseToString(physics.LastComposition.Cause));
			structure.LastCompositionComponent = physics.LastComposition.Component;
			const Scene& scene = session->GetScene();
			if (physics.LastComposition.Entity.IsValid())
			{
				structure.LastCompositionEntity.Id = physics.LastComposition.Entity.ToString();
				if (const ConstEntity entity = scene.FindEntityByID(physics.LastComposition.Entity); entity.IsValid())
				{
					structure.LastCompositionEntity.Name = entity.GetName();
					structure.LastCompositionEntity.Path = scene.GetEntityPath(entity);
				}
			}
			structure.LastIgnored.Tick = ToAutomationCounter(physics.LastIgnored.Tick);
			structure.LastIgnored.Cause = std::string(PhysicsCompositionCauseToString(physics.LastIgnored.Cause));
			structure.LastIgnored.Component = physics.LastIgnored.Component;
			if (physics.LastIgnored.Entity.IsValid())
			{
				structure.LastIgnored.Entity = physics.LastIgnored.Entity.ToString();
				if (const ConstEntity entity = scene.FindEntityByID(physics.LastIgnored.Entity); entity.IsValid())
					structure.LastIgnored.Path = scene.GetEntityPath(entity);
			}
			structure.LookupRebuilds = ToAutomationCounter(counters.Structure.LookupRebuilds);
			structure.LookupUpdates = ToAutomationCounter(counters.Structure.LookupUpdates);
			const SubSceneStreamingStats& streaming = counters.Streaming.SubScenes;
			result.SubSceneStreaming.Preparing = streaming.Preparing;
			result.SubSceneStreaming.Stalls = ToAutomationCounter(streaming.Stalls);
			result.SubSceneStreaming.LastStallMilliseconds = ToStatsTelemetry(streaming.LastStallMilliseconds);
			result.SubSceneStreaming.MaxStallMilliseconds = ToStatsTelemetry(streaming.MaxStallMilliseconds);
			result.SubSceneStreaming.ReleasedAssets = ToAutomationCounter(counters.Streaming.ReleasedAssets);
		}
		if (const PlaySession* session = context.GetPlaySession(); session != nullptr && session->GetScripts() != nullptr)
		{
			const ScriptMemoryState memory = session->GetScripts()->GetMemoryState();
			result.ScriptAvailable = true;
			result.ScriptHeapBytes = ToStatsTelemetry(static_cast<double>(memory.UsedBytes));
			result.ScriptSoftLimitBytes = ToStatsTelemetry(static_cast<double>(memory.SoftLimitBytes));
			result.ScriptHardLimitBytes = ToStatsTelemetry(static_cast<double>(memory.HardLimitBytes));
		}
		// M25's soak (ADR 0036, "The soak"): the C runtime heap's committed bytes, in both hosts, from the process itself.
		if (const Result<uint64_t> heap = ProcessHeap::GetCommittedBytes(); heap.has_value())
		{
			result.ProcessHeapAvailable = true;
			result.ProcessHeapCommittedBytes = ToStatsTelemetry(static_cast<double>(*heap));
		}
		result.Fps = ToStatsTelemetry(result.Fps);
		result.CpuMilliseconds = ToStatsTelemetry(result.CpuMilliseconds);
		result.DroppedSeconds = ToStatsTelemetry(result.DroppedSeconds);
		result.ScriptHeapBytes = ToStatsTelemetry(result.ScriptHeapBytes);
		result.ScriptSoftLimitBytes = ToStatsTelemetry(result.ScriptSoftLimitBytes);
		result.ScriptHardLimitBytes = ToStatsTelemetry(result.ScriptHardLimitBytes);
		for (auto& view : result.Views)
		{
			view.CpuMilliseconds = ToStatsTelemetry(view.CpuMilliseconds);
			for (auto& pass : view.Passes)
			{
				pass.CpuMilliseconds = ToStatsTelemetry(pass.CpuMilliseconds);
				pass.GpuMilliseconds = ToStatsTelemetry(pass.GpuMilliseconds);
				pass.LastGpuMilliseconds = ToStatsTelemetry(pass.LastGpuMilliseconds);
			}
		}
		return result;
	}

	StatsViewSummary MakeStatsViewSummary(std::string name, const RenderStats& stats)
	{
		StatsViewSummary result;
		result.Name = std::move(name);
		if (!stats.Available)
			return result;
		result.Available = true;
		result.Frame = std::to_string(stats.FrameIndex);
		result.GpuAvailable = stats.GpuAvailable;
		result.GpuFrame = stats.GpuAvailable ? std::to_string(stats.GpuFrameIndex) : std::string();
		result.Width = stats.Width;
		result.Height = stats.Height;
		result.CpuMilliseconds = ToStatsTelemetry(stats.CpuMilliseconds);
		result.ShadowDraws = stats.ShadowDraws;
		result.ShadowedSpotLights = stats.ShadowedSpotLights;
		result.DroppedSpotShadows = stats.DroppedSpotShadows;
		result.ShadowedPointLights = stats.ShadowedPointLights;
		result.DroppedPointShadows = stats.DroppedPointShadows;
		result.ShadowMapSize = stats.ShadowMapSize;
		result.SsaoHalfResolution = stats.SsaoHalfResolution;
		result.HistoryFrames = stats.HistoryFrames;
		result.MaxShadedLights = stats.MaxShadedLights;
		result.CachedPointShadows = stats.CachedPointShadows;
		result.CachedSpotShadows = stats.CachedSpotShadows;
		result.SsrHalfResolution = stats.SsrHalfResolution;
		result.SsrAreaFrame = stats.SsrAreaAvailable ? std::to_string(stats.SsrAreaFrameIndex) : std::string();
		result.SsrTiles = stats.SsrTiles;
		result.SsrTracedTiles = stats.SsrTracedTiles;
		result.SsrTracedPixels = stats.SsrTracedPixels;
		result.Lights = stats.VisibleLights;
		result.DroppedLights = stats.DroppedLights;
		result.SkinnedMeshes = stats.SkinnedMeshes;
		result.PlanarReflections = stats.PlanarReflections;
		result.DroppedPlanarReflections = stats.DroppedPlanarReflections;
		result.CulledPlanarReflections = stats.CulledPlanarReflections;
		for (const UUID& entity : stats.PlanarReflectionEntities)
			result.PlanarReflectionEntities.push_back(entity.ToString());
		result.StaticItems = stats.StaticItems;
		result.StaticCells = stats.StaticCells;
		result.StaticCellsVisible = stats.StaticCellsVisible;
		result.DynamicItems = stats.DynamicItems;
		result.SkyUpdates = stats.SkyUpdates;
		result.RelitIrradianceVolumes = stats.RelitIrradianceVolumes;
		result.MeshLodDraws.assign(stats.MeshLodDraws.begin(), stats.MeshLodDraws.end());
		result.LodCrossFades = stats.LodCrossFades;
		result.DistanceCulledMeshes = stats.DistanceCulledMeshes;
		result.WaterSurfaces = stats.WaterSurfaces;
		result.Underwater = stats.Underwater;
		result.FoliageInstances = stats.FoliageInstances; // M49
		result.FoliageCells = stats.FoliageCells;
		result.FoliageCellsVisible = stats.FoliageCellsVisible;
		result.FoliageInstancesVisible = stats.FoliageInstancesVisible;
		result.TextureViews = stats.TextureViews; // M52 (decision 3M)
		result.SkippedTextureViews = stats.SkippedTextureViews;
		result.DroppedTextureViews = stats.DroppedTextureViews;
		for (const UUID& camera : stats.TextureViewCameras)
			result.TextureViewCameras.push_back(camera.ToString());
		result.TerrainChunks = stats.TerrainChunks; // M54 (decision 3J)
		result.TerrainShadowChunks = stats.TerrainShadowChunks;
		result.TerrainShadowDraws = stats.TerrainShadowDraws;
		result.Decals = stats.Decals; // M59 (decision 3J)
		result.DroppedDecals = stats.DroppedDecals;
		result.DecalMaterials = stats.DecalMaterials;
		result.TrailSegments = stats.TrailSegments;
		result.PrecipitationDrops = stats.PrecipitationDrops; // M61 (decision 3J)
		result.PrecipitationSplashes = stats.PrecipitationSplashes;
		result.LitParticles = stats.LitParticles;
		result.VolumetricFroxels = stats.VolumetricFroxels; // M64 (decision 3J)
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B).
		result.StaticCellsPrepared = stats.StaticCellsPrepared;
		result.StaticItemsPrepared = stats.StaticItemsPrepared;
		result.StaticCellsPending = stats.StaticCellsPending;
		result.StaticRecordsWritten = stats.StaticRecordsWritten;
		result.DeformEntriesCreated = stats.DeformEntriesCreated;
		result.RenderOrigin = glm::vec3(stats.RenderOrigin); // M68 (decision 3K)
		for (const RenderPassStats& pass : stats.Passes)
		{
			const bool available = stats.GpuAvailable && pass.GpuAvailable;
			result.Passes.push_back({
				.Name = pass.Name,
				.CpuMilliseconds = ToStatsTelemetry(pass.CpuMilliseconds),
				.GpuMilliseconds = available ? ToStatsTelemetry(pass.GpuMilliseconds) : 0.0f,
				.GpuAvailable = available,
				.DrawCalls = pass.DrawCalls,
				.Dispatches = pass.Dispatches,
				.Triangles = pass.Triangles,
				.LastGpuMilliseconds = pass.LastGpuAvailable ? ToStatsTelemetry(pass.LastGpuMilliseconds) : 0.0f,
				.LastGpuFrame = pass.LastGpuAvailable ? std::to_string(pass.LastGpuFrameIndex) : std::string(),
			});
		}
		return result;
	}

	void RegisterStatsMethodTypes(TypeRegistry& registry)
	{
		registry.Struct<StatsGetParams>("StatsGetParams", "Which statistics stats.get reports.")
			.Field("views", &StatsGetParams::Views,
				"Optional: false leaves out the per-view render statistics (views is empty), for a counter read such as a soak check's "
				"entities, bodies, voices and heap; true, the default, reports them.");
		registry.Struct<StatsPassSummary>("StatsPassSummary", "One pass of a displayed view; GPU time may belong to its separately identified delayed GPU frame.")
			.Field("name", &StatsPassSummary::Name, "Stable pass name.")
			.Field("cpuMilliseconds", &StatsPassSummary::CpuMilliseconds, "Approximate CPU recording time in milliseconds.")
			.Field("gpuMilliseconds", &StatsPassSummary::GpuMilliseconds, "Approximate completed GPU duration in milliseconds when available.")
			.Field("gpuAvailable", &StatsPassSummary::GpuAvailable, "Whether this pass has a completed GPU sample.")
			.Field("drawCalls", &StatsPassSummary::DrawCalls, "Recorded draw calls in the CPU frame.")
			.Field("dispatches", &StatsPassSummary::Dispatches, "Recorded compute dispatches in the CPU frame.")
			.Field("triangles", &StatsPassSummary::Triangles, "Submitted triangles in the CPU frame.")
			.Field("lastGpuMilliseconds", &StatsPassSummary::LastGpuMilliseconds,
				"Approximate GPU duration in milliseconds of the pass in lastGpuFrame, the last completed GPU frame that timed it, kept "
				"across the frames that do not record it; 0 when none has. gpuMilliseconds belongs to the view's gpuFrame alone, which "
				"a pass recorded only on some frames may never meet: a texture view's TextureView<k> row, recorded on its "
				"UpdateInterval's renders only, reads its GPU time here. Application.GetStats' GPU time sums the gpuAvailable rows' "
				"gpuMilliseconds, never this.")
			.Field("lastGpuFrame", &StatsPassSummary::LastGpuFrame,
				"Exact decimal frame of lastGpuMilliseconds: gpuFrame when gpuAvailable, an earlier completed GPU frame otherwise; empty "
				"while no completed GPU frame of the view has timed the pass.");
		registry.Struct<StatsViewSummary>("StatsViewSummary", "Latest observations for one displayed view; transient screenshots never replace it.")
			.Field("name", &StatsViewSummary::Name, "View name: scene or game.")
			.Field("available", &StatsViewSummary::Available, "Whether a displayed frame has been recorded.")
			.Field("frame", &StatsViewSummary::Frame, "Exact decimal CPU frame index, empty when unavailable.")
			.Field("gpuFrame", &StatsViewSummary::GpuFrame, "Exact decimal source frame of delayed GPU samples, empty when unavailable.")
			.Field("gpuAvailable", &StatsViewSummary::GpuAvailable, "Whether any completed GPU frame is available.")
			.Field("width", &StatsViewSummary::Width, "Rendered framebuffer width.")
			.Field("height", &StatsViewSummary::Height, "Rendered framebuffer height.")
			.Field("cpuMilliseconds", &StatsViewSummary::CpuMilliseconds, "Approximate total CPU recording time in milliseconds.")
			.Field("passes", &StatsViewSummary::Passes, "Pass observations in render order.")
			.Field("shadowDraws", &StatsViewSummary::ShadowDraws, "Depth caster draw calls.")
			.Field("shadowedSpotLights", &StatsViewSummary::ShadowedSpotLights, "Allocated spot shadow tiles.")
			.Field("droppedSpotShadows", &StatsViewSummary::DroppedSpotShadows, "Contributing spot shadows beyond atlas capacity.")
			.Field("shadowedPointLights", &StatsViewSummary::ShadowedPointLights, "Point lights the frame rendered with shadows.")
			.Field("droppedPointShadows", &StatsViewSummary::DroppedPointShadows,
				"Visible shadow-casting point lights beyond the budget of four, lit without shadows.")
			.Field("shadowMapSize", &StatsViewSummary::ShadowMapSize, "Shadow map size the frame rendered with (the project's Rendering.ShadowMapSize); 0 when unavailable.")
			.Field("ssaoHalfResolution", &StatsViewSummary::SsaoHalfResolution, "Whether the frame rendered with the project's Rendering.SsaoHalfResolution set.")
			.Field("historyFrames", &StatsViewSummary::HistoryFrames,
				"Renders since the view's temporal history (motion vectors, TAA's jitter and history, auto-exposure's adaptation) last started afresh: 0 at "
				"its first render, after a scene change, play starting or stopping, or a camera cut; one more each render after.")
			.Field("maxShadedLights", &StatsViewSummary::MaxShadedLights,
				"The most lights the frame shaded (the project's Rendering.MaxShadedLights: 256, 512, 1024 or 2048); 0 when unavailable.")
			.Field("cachedPointShadows", &StatsViewSummary::CachedPointShadows,
				"Shadowed point lights whose shadow maps the frame reused unchanged, drawing no caster (the static shadow cache).")
			.Field("cachedSpotShadows", &StatsViewSummary::CachedSpotShadows,
				"Shadowed spot lights whose atlas tiles the frame reused unchanged (the atlas is reused whole or redrawn whole).")
			.Field("ssrHalfResolution", &StatsViewSummary::SsrHalfResolution, "Whether the frame rendered with the project's Rendering.SsrHalfResolution set.")
			.Field("ssrAreaFrame", &StatsViewSummary::SsrAreaFrame,
				"Exact decimal source frame of the SSR area below, a completed GPU frame; empty while no completed frame recorded SSR.")
			.Field("ssrTiles", &StatsViewSummary::SsrTiles,
				"The SSR trace image's 8 x 8 tiles in the frame of ssrAreaFrame: the scene image's, or a quarter of them at half resolution; 0 when "
				"unavailable.")
			.Field("ssrTracedTiles", &StatsViewSummary::SsrTracedTiles,
				"The tiles the SSR trace covered, those holding a glossy pixel (roughness at most SsrMaxRoughness, the sky excluded); 0 when unavailable.")
			.Field("ssrTracedPixels", &StatsViewSummary::SsrTracedPixels,
				"The trace pixels that traced a reflection in the covered tiles (at half resolution each stands for four scene pixels); 0 when "
				"unavailable.")
			.Field("lights", &StatsViewSummary::Lights, "Lights the frame shaded after culling, at most maxShadedLights.")
			.Field("droppedLights", &StatsViewSummary::DroppedLights,
				"Visible lights beyond maxShadedLights, left unshaded (RENDER_LIGHT_LIMIT_EXCEEDED's).")
			.Field("skinnedMeshes", &StatsViewSummary::SkinnedMeshes, "Meshes with a skin the frame deformed (morph-only meshes are not counted).")
			.Field("planarReflections", &StatsViewSummary::PlanarReflections,
				"Planar reflections the frame drew, at most 4: PlanarReflection mirrors in view and facing the camera, each rendered from the "
				"camera mirrored in its plane; its cost is the pass row PlanarReflection<k> of its slot k.")
			.Field("droppedPlanarReflections", &StatsViewSummary::DroppedPlanarReflections,
				"Planar reflections in view and facing the camera beyond the 4 the frame draws (the smallest on screen), or whose GPU objects, "
				"or the view's probe constants, could not be created this render (the render reports that error); they reflect the probes and "
				"screen-space reflections instead.")
			.Field("culledPlanarReflections", &StatsViewSummary::CulledPlanarReflections,
				"Planar reflections the frame did not consider: out of view, seen from behind their reflecting side, or in a view that draws "
				"none (a debug view or the wireframe); they cost nothing.")
			.Field("planarReflectionEntities", &StatsViewSummary::PlanarReflectionEntities,
				"The entities of the drawn planar reflections, in slot order (the largest on screen first), their ids as text.")
			.Field("staticItems", &StatsViewSummary::StaticItems,
				"Mesh items of the frame's static set: the MeshRenderers of entities a Static makes static scenery (skinned, mirrored-glass "
				"and scrolling items stay dynamic), which render extraction does not visit and the renderer prepares once per cell.")
			.Field("staticCells", &StatsViewSummary::StaticCells, "Cells of the frame's static set: 32 m squares on the XZ plane, each holding the static items whose origin lies in it.")
			.Field("staticCellsVisible", &StatsViewSummary::StaticCellsVisible,
				"Static cells the view's camera did not cull whole: the view's static work follows them, testing only their items.")
			.Field("dynamicItems", &StatsViewSummary::DynamicItems, "Mesh items render extraction visited for the frame: every MeshRenderer that is not static scenery.")
			.Field("skyUpdates", &StatsViewSummary::SkyUpdates,
				"1 when the frame regenerated its Sky's image-based light (its cube, specular prefilter and irradiance) because what it is "
				"made of changed: the atmosphere (Haze, Overcast, GroundAlbedo), the Sun light's direction, colour or intensity, the Moon "
				"light's, or the cloud layer's coverage or its drift past a 1 s step; else 0, and 0 without a Sky. Its cost is in the pass "
				"row SkyIbl.")
			.Field("relitIrradianceVolumes", &StatsViewSummary::RelitIrradianceVolumes,
				"The irradiance volumes baked under a Sky (relightable) that the frame relit by its sky, because the sky's image-based "
				"light was regenerated, its Intensity changed or the volumes' data was copied to the view again; 0 otherwise. Its cost is in "
				"the pass row ProbeRelight.")
			.Field("meshLodDraws", &StatsViewSummary::MeshLodDraws,
				"The frame's mesh draws per level of detail, levels 0 to 4 (5 counts): one per submesh and level drawn, a mesh without "
				"levels counting at level 0 and an item inside a fade band once at each of its two levels.")
			.Field("lodCrossFades", &StatsViewSummary::LodCrossFades,
				"Mesh items the frame drew inside a fade band, cross-fading two levels of detail with complementary dither.")
			.Field("distanceCulledMeshes", &StatsViewSummary::DistanceCulledMeshes,
				"Mesh items the frame did not draw because the camera is at or beyond their RenderDistance's CullDistance.")
			.Field("waterSurfaces", &StatsViewSummary::WaterSurfaces,
				"Water surfaces the frame drew: every effectively enabled Water of the view's snapshot (one Ocean at most) on a layer the "
				"camera draws, in a Lit view with a camera outside the wireframe; 0 in data and debug views, the wireframe and a frame whose "
				"Water pass failed. Their cost is the WaterRefraction and Water rows.")
			.Field("underwater", &StatsViewSummary::Underwater,
				"Whether the frame recorded the Underwater pass: the camera's near plane may lie under a water's surface (its cost is the "
				"Underwater row).")
			.Field("foliageInstances", &StatsViewSummary::FoliageInstances,
				"Instances of the frame's scatter: those of every Foliage the view's snapshot holds whose instances loaded, in the cells of its "
				"layers with a mesh. They draw through the static set's cells but never count in staticItems, staticCells, "
				"staticCellsVisible or visibleMeshes.")
			.Field("foliageCells", &StatsViewSummary::FoliageCells,
				"Cells of the frame's scatter: one per Foliage layer with a mesh and 32 m square of the terrain's local XZ plane holding its "
				"instances.")
			.Field("foliageCellsVisible", &StatsViewSummary::FoliageCellsVisible,
				"Foliage cells the view's camera did not cull whole, neither outside its frustum nor wholly beyond their instances' draw "
				"distance.")
			.Field("foliageInstancesVisible", &StatsViewSummary::FoliageInstancesVisible,
				"Foliage instances the view drew a submesh of. The scatter's draws and their cost are the pass rows'; its instances also count "
				"in meshLodDraws, lodCrossFades, distanceCulledMeshes and culledSubmeshes (a whole culled cell's submeshes included), as "
				"static items do.")
			.Field("textureViews", &StatsViewSummary::TextureViews,
				"Texture views the frame rendered: cameras with a CameraTarget that a drawn UiRawImage shows, each a child render of the "
				"view's snapshot timed by its TextureView<k> row; at most four a view, none in data views.")
			.Field("skippedTextureViews", &StatsViewSummary::SkippedTextureViews,
				"Texture views waiting for their UpdateInterval this frame: their raw images show the image of their last render.")
			.Field("droppedTextureViews", &StatsViewSummary::DroppedTextureViews,
				"Texture views not rendered this frame: past the view's four, or whose child renderer or image could not be created or "
				"whose render recorded nothing; their raw images draw their Color.")
			.Field("textureViewCameras", &StatsViewSummary::TextureViewCameras,
				"The cameras of the view's texture view slots (entity UUID text), in slot order: the snapshot's first four texture views.")
			.Field("terrainChunks", &StatsViewSummary::TerrainChunks,
				"Terrain chunks the view drew: the TerrainDepthNormal row's chunk draws, one per chunk of a terrain its camera's frustum "
				"and layers keep, at the chunk's level.")
			.Field("terrainShadowChunks", &StatsViewSummary::TerrainShadowChunks,
				"Terrain chunks the view's shadow maps drew (the TerrainShadows row), each face's counted: every chunk of a terrain with "
				"CastShadows, in view or not, that a face's frustum (and a spot or point light's reach) keeps, at its shadow level. A map "
				"the shadow cache kept draws none.")
			.Field("terrainShadowDraws", &StatsViewSummary::TerrainShadowDraws,
				"Instanced draws of the TerrainShadows row: one per face, terrain and chunk mesh it drew. shadowDraws counts the mesh "
				"casters' rows alone.")
			.Field("decals", &StatsViewSummary::Decals,
				"Decals the view drew (Decal components and DecalSet placements): those its camera's layers and frustum kept, at most "
				"1,024, the most important, each of a material that took one of the 16 decal layers. Mirror views and probe captures "
				"draw none.")
			.Field("droppedDecals", &StatsViewSummary::DroppedDecals,
				"Decals in the view's layers and frustum that it did not draw: past its cap of 1,024 (the least important), of a "
				"material that found none of the 16 decal layers free (the layers are shared by every view a frame renders), or "
				"with the view when a decal layer or buffer could not be created or the view's Decals row could not be "
				"recorded.")
			.Field("decalMaterials", &StatsViewSummary::DecalMaterials,
				"Decal material layers the view's drawn decals use, at most 16.")
			.Field("trailSegments", &StatsViewSummary::TrailSegments,
				"Trail segments the view's Particles row drew: one between each two adjacent points of a Trail its camera's layers "
				"keep, inside the view.")
			.Field("precipitationDrops", &StatsViewSummary::PrecipitationDrops,
				"Rain or snow drops the view's Precipitation row drew: round(Rate x 65,536) of a Weather with drops in a Lit view with a "
				"camera outside the wireframe, those under a roof or below the Ocean's base included (they draw nothing); 0 in a view that "
				"draws none (mirror and texture views, probe captures, the data views).")
			.Field("precipitationSplashes", &StatsViewSummary::PrecipitationSplashes,
				"Splash slots the view's Precipitation row drew: round(Rate x 4,096) of a Rain Weather with Splashes, those over no "
				"surface of the occlusion map included (they draw nothing); 0 otherwise.")
			.Field("litParticles", &StatsViewSummary::LitParticles,
				"Particles the view's Particles row drew lit: those of emitters whose ParticleLook has Lighting Lit, shaded at their quads' "
				"corners by the view's lights and ambient; 0 without one.")
			.Field("volumetricFroxels", &StatsViewSummary::VolumetricFroxels,
				"Froxels of the view's volumetric fog its VolumetricFog row lit and integrated (columns x rows x slices of a VolumetricFog's "
				"grid over the view); 0 when the view lights no volume (no VolumetricFog or no Fog, a view other than Lit, a texture view).")
			.Field("staticCellsPrepared", &StatsViewSummary::StaticCellsPrepared,
				"Static cells (the static set's and the scatter's) this render prepared or mapped for its view, its texture views' "
				"child renders included: cells it met for the first time, or again after a mirror they draw changed; 0 in a steady "
				"frame.")
			.Field("staticItemsPrepared", &StatsViewSummary::StaticItemsPrepared,
				"Items of those cells whose preparation ran in this render (their meshes, materials, draw keys and shadow casters "
				"resolved, once per cell for the items that share them); 0 when another view of the same cache prepared them, and "
				"in a steady frame.")
			.Field("staticCellsPending", &StatsViewSummary::StaticCellsPending,
				"Static cells of the view's set that the frame's preparation budget left for a later render: a new one neither drawn "
				"nor cast until prepared, one whose preparation a reloaded asset made stale drawn as it was; 0 when every cell is "
				"prepared.")
			.Field("staticRecordsWritten", &StatsViewSummary::StaticRecordsWritten,
				"Static instance records this render's acquisition wrote to the shared record buffer: the new cells' (a grown "
				"buffer copies the held cells' on the GPU); 0 in a steady frame.")
			.Field("deformEntriesCreated", &StatsViewSummary::DeformEntriesCreated,
				"Deformation entries (a skinned or morphed item's buffers) this render created; 0 when every deformed item kept or "
				"reused its entry.")
			.Field("renderOrigin", &StatsViewSummary::RenderOrigin,
				"The render origin of the view's last render: the world point its camera-relative rendering is relative to, a "
				"multiple of 256 m on every axis, kept while the camera stays within 256 m of it on every axis; (0, 0, 0) near the "
				"world origin.");
		registry.Struct<StatsPhotos>("StatsPhotos", "The play session's photo album (Photos): its waiting photos, its shown images and its last capture.")
			.Field("pending", &StatsPhotos::Pending, "Photos waiting to be captured or written.")
			.Field("shown", &StatsPhotos::Shown, "Photo images the album keeps to show in UI (at most 64).")
			.Field("shownBytes", &StatsPhotos::ShownBytes, "The bytes of those images.")
			.Field("lastCaptureMilliseconds", &StatsPhotos::LastCaptureMilliseconds,
				"How long the host's last photo capture took in milliseconds (its warm-up renders and read-back), the hitch a player sees; 0 "
				"before the first.");
		registry.Struct<StatsIgnoredMark>("StatsIgnoredMark", "The last physics mark the play session ignored: a write that held its composition inputs' bits.")
			.Field("tick", &StatsIgnoredMark::Tick, "The world tick of the PreStep that read it; 0 before the first.")
			.Field("cause", &StatsIgnoredMark::Cause, "Written, Added or Removed; None before the first ignored mark.")
			.Field("entity", &StatsIgnoredMark::Entity, "The entity's id (16 lowercase hex digits); empty before the first.")
			.Field("path", &StatsIgnoredMark::Path, "The entity's path; empty once the entity is gone.")
			.Field("component", &StatsIgnoredMark::Component, "The component's registry name.");
		registry.Struct<StatsStructure>("StatsStructure",
					"The play session's structure counters: what composed its physics and what kept its scripts' name and tag index.")
			.Field("physicsCompositions", &StatsStructure::PhysicsCompositions,
				"Physics compositions since the session started, by units and whole, the setup's included (Application.GetStats' "
				"PhysicsCompositions); deterministic.")
			.Field("physicsWholeCompositions", &StatsStructure::PhysicsWholeCompositions,
				"Of them, the whole ones: the setup, a structure change of everything, a composition that would pass MaxBodies, and every "
				"composition while a refused body or Foliage cell is kept.")
			.Field("physicsUnitsComposed", &StatsStructure::PhysicsUnitsComposed, "The subtrees the last composition composed; 0 when it was whole.")
			.Field("physicsWritesIgnored", &StatsStructure::PhysicsWritesIgnored,
				"Physics component writes whose entity's composition inputs held their bits (a write of the same values, or of a field "
				"the composition never reads), passed by without a composition.")
			.Field("assetCompositions", &StatsStructure::AssetCompositions,
				"PreSteps whose RefreshShapes asset versions alone caused (a load or hot reload of a mesh or heightfield a body uses), "
				"no transform written: never a composition, so counted apart.")
			.Field("lastCompositionTick", &StatsStructure::LastCompositionTick, "The world tick of the last composition (the last PreStep's; 0 for the setup).")
			.Field("lastCompositionCause", &StatsStructure::LastCompositionCause,
				"What caused the last composition: Setup, Written, Added, Removed, Enabled, Disabled, Moved, Destroyed or Everything.")
			.Field("lastCompositionEntity", &StatsStructure::LastCompositionEntity,
				"The entity that caused it (its id, name and path; the name and path empty once it is gone); all empty for the setup "
				"and for everything.")
			.Field("lastCompositionComponent", &StatsStructure::LastCompositionComponent,
				"The component that caused it (registry name; Active for an enable or disable); empty for a move, a destruction or everything.")
			.Field("lastIgnored", &StatsStructure::LastIgnored, "The last ignored mark.")
			.Field("lookupRebuilds", &StatsStructure::LookupRebuilds,
				"Whole builds of the scripts' name and tag index: its first lookup, and after a reparent, a sibling move or everything.")
			.Field("lookupUpdates", &StatsStructure::LookupUpdates,
				"Entities whose own index entries a creation, a destruction, a rename or a retag updated, without a whole build.");
		registry.Struct<StatsSubSceneStreaming>("StatsSubSceneStreaming",
					"The island streaming's counters: the play session's preparations, activation waits and released assets, and the host's "
					"GPU prefetch and released mirrors.")
			.Field("preparing", &StatsSubSceneStreaming::Preparing, "SubScene anchors Preparing (Application.GetStats' SubScenesPreparing); 0 without a session.")
			.Field("stalls", &StatsSubSceneStreaming::Stalls,
				"Activations of the current scene that waited for their preparation (Application.GetStats' SubSceneStalls): 0 when the "
				"anchors' ActivationDelayTicks cover the preparations.")
			.Field("lastStallMilliseconds", &StatsSubSceneStreaming::LastStallMilliseconds, "The last such wait's wall time in milliseconds.")
			.Field("maxStallMilliseconds", &StatsSubSceneStreaming::MaxStallMilliseconds,
				"The longest such wait in milliseconds (Application.GetStats' SubSceneStallMilliseconds).")
			.Field("prefetchQueued", &StatsSubSceneStreaming::PrefetchQueued,
				"Meshes, textures and materials of preparing islands queued for upload over the frames before their activation; 0 with "
				"renderer none.")
			.Field("prefetchUploadedBytes", &StatsSubSceneStreaming::PrefetchUploadedBytes,
				"Bytes the prefetch uploaded since the host started, at most 8 MiB a frame past its first mirror.")
			.Field("lateUploads", &StatsSubSceneStreaming::LateUploads,
				"Mirrors a draw uploaded while their asset was still queued for the prefetch (a draw before its turn).")
			.Field("releasedAssets", &StatsSubSceneStreaming::ReleasedAssets,
				"Assets the session released since it started (Application.GetStats' ReleasedAssets): those only unloaded islands "
				"loaded, released at the host's safe point; 0 without a session.")
			.Field("releasedMirrors", &StatsSubSceneStreaming::ReleasedMirrors,
				"GPU mirrors the host dropped with released assets since it started; 0 with renderer none.");
		registry.Struct<StatsGetResult>("StatsGetResult", "A nonblocking copy of host observations; unavailable services are identified explicitly.")
			.Field("fps", &StatsGetResult::Fps, "Approximate observed host frames per second.")
			.Field("cpuMilliseconds", &StatsGetResult::CpuMilliseconds, "Approximate observed host CPU frame time in milliseconds.")
			.Field("droppedSeconds", &StatsGetResult::DroppedSeconds, "Approximate accumulated scheduler time dropped in this session.")
			.Field("entities", &StatsGetResult::Entities, "Active target scene entity count.")
			.Field("bodies", &StatsGetResult::Bodies, "Live physics body count of the play session: the 3D world's bodies and the 2D world's together; 0 without a session.")
			.Field("voices", &StatsGetResult::Voices, "Live audio voice count.")
			.Field("scriptAvailable", &StatsGetResult::ScriptAvailable, "Whether the scripting heap service exists.")
			.Field("scriptHeapBytes", &StatsGetResult::ScriptHeapBytes, "Approximate current script heap bytes when available.")
			.Field("scriptSoftLimitBytes", &StatsGetResult::ScriptSoftLimitBytes, "Approximate script heap soft limit in bytes when available.")
			.Field("scriptHardLimitBytes", &StatsGetResult::ScriptHardLimitBytes, "Approximate script heap hard limit in bytes when available.")
			.Field("processHeapAvailable", &StatsGetResult::ProcessHeapAvailable,
				"Whether the host measured the heap the C runtime allocates from: false on Linux and macOS, which have no measure, and "
				"when the query fails.")
			.Field("processHeapCommittedBytes", &StatsGetResult::ProcessHeapCommittedBytes,
				"Approximate committed bytes of the heap the C runtime allocates from (malloc and new: the engine's own memory and that of "
				"every library allocating through the C runtime; on Windows the process heap, its large blocks included), when available. "
				"What a graphics driver keeps in allocations of its own is not in it, nor, in an AddressSanitizer build, what the C "
				"runtime or HeapAlloc allocates, which the sanitizer's allocator serves. The hardening soak's memory rule measures it.")
			.Field("memoryAllocationCount", &StatsGetResult::MemoryAllocationCount,
				"Current Vulkan device memory allocation count, which counts what the frame released until the frame's garbage collection "
				"frees it at the frame's end.")
			.Field("maxMemoryAllocationCount", &StatsGetResult::MaxMemoryAllocationCount, "Vulkan device allocation limit, zero without a device.")
			.Field("views", &StatsGetResult::Views,
				"The scene then the game view, as the editor's displayed viewport panels: a view whose panel is not displayed is unavailable, and a "
				"headless editor displays only the Scene view of its default layout, so game is unavailable there unless the editor was started "
				"with --headless-game-view, whose game view renders every frame at the project's window size (or viewport.setOptions' "
				"gameResolution). The Runtime supplies game only.")
			.Field("deviceLosses", &StatsGetResult::DeviceLosses,
				"The GPU device losses this host recovered from since it started, each also a GpuDeviceLost event; 0 with renderer none.")
			.Field("activeBodies", &StatsGetResult::ActiveBodies, "Awake physics bodies of the play session, the 3D world's and the 2D world's together; 0 without a session.")
			.Field("particles", &StatsGetResult::Particles, "Live particles of the play session after its last Particles phase; 0 without a session.")
			.Field("transformsUpdated", &StatsGetResult::TransformsUpdated,
				"World matrices the play session's last tick and the frame phase after it recomputed: the subtrees of the transforms written "
				"since the previous update, physics' write-back of every awake or parented dynamic body and every character included; 0 for a "
				"tick that writes no transform; 0 without a session.")
			.Field("entitiesVisited", &StatsGetResult::EntitiesVisited,
				"Entities the per-tick passes of the play session's last tick visited, summed: the owners of kinematic, dynamic and "
				"character bodies, the bodies whose transforms were written, scripted entities, audio sources, animators, skinned meshes, "
				"emitters, sprite animators, bone attachments and UI canvas trees. Static scenery adds none, so the count does not grow "
				"with the static entities; 0 without a session.")
			.Field("staticCellRebuilds", &StatsGetResult::StaticCellRebuilds,
				"Static cells the play session's scene rebuilt or removed during its last tick (a write to a static entity rebuilds its "
				"cell at the next extraction): its frame phase's extraction, or a script's capture inside the tick; 0 when nothing in the "
				"tick extracted; an extraction between ticks (an editor view's, a capture's or a query's) never counts; 0 without a "
				"session.")
			.Field("subScenesLoaded", &StatsGetResult::SubScenesLoaded,
				"SubScene anchors of the play scene whose island is Loaded (Application.GetStats' SubScenesLoaded); 0 without a session.")
			.Field("subSceneEntities", &StatsGetResult::SubSceneEntities,
				"Entities the loaded islands' placements created, counted at each placement (Application.GetStats' SubSceneEntities); 0 "
				"without a session.")
			.Field("photos", &StatsGetResult::Photos, "The play session's photos (Photos.Take, UiRawImage:SetPresentationImage); zeros without a session.")
			.Field("particleCollisions", &StatsGetResult::ParticleCollisions,
				"Particles that reached the ground of their emitter's ParticleWorld (a terrain, the water or its plane) in the play session's "
				"last Particles phase; 0 without a session.")
			.Field("structure", &StatsGetResult::Structure,
				"The play session's structure counters: its physics compositions with the cause, entity and component of the last one and "
				"of the last ignored write, and its scripts' name and tag index builds; zeros without a session.")
			.Field("subSceneStreaming", &StatsGetResult::SubSceneStreaming,
				"The island streaming's counters: the play session's preparations, stalls and released assets, and the host's GPU "
				"prefetch and released mirrors; zeros without a session but for the host's.");
	}

	void RegisterStatsMethods(MethodRegistry& methods)
	{
		methods.Add({ .Name = "stats.get", .Description = "Reads host and displayed-view statistics without waiting for the GPU or advancing a frame; views: false leaves the per-view render statistics out.", .SupportsDryRun = true, .AvailableInRuntime = true, .AllowedInBatch = true, .Examples = { { .Description = "Inspect current host and renderer observations.", .Params = Json::object() }, { .Description = "Read the counters only, without the per-view render statistics.", .Params = Json{ { "views", false } } } } }, &Automation::StatsGet);
	}

}
