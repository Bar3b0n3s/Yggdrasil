#include "EnginePCH.h"
#include "Engine/Session/SessionStatistics.h"

#include "Engine/Renderer/RenderStats.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/Physics2DSystem.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/RenderStaticCache.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Session/PlaySession.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace Engine {

	SessionStatistics ReadSessionStatistics(const PlaySession& session)
	{
		SessionStatistics result;
		result.Entities = static_cast<uint32_t>(session.GetScene().GetEntityCount());
		result.Bodies = CountSessionBodies(session);
		const Physics2DSystem* physics2D = session.GetPhysics2D();
		result.ActiveBodies = session.GetPhysics().GetStats().ActiveBodyCount + (physics2D != nullptr ? physics2D->GetStats().ActiveBodyCount : 0);
		if (const ParticleSystem* particles = session.GetParticles(); particles != nullptr)
		{
			result.Particles = particles->GetStats().Particles;
			result.ParticleCollisions = particles->GetStats().Collisions; // M61
		}
		// M43: the last tick's work (its static cell rebuilds those of its own frame phase, never an editor view's) and the
		// static set of the scene's last extraction.
		const auto clamp = [](uint64_t value)
		{
			return static_cast<uint32_t>(std::min<uint64_t>(value, std::numeric_limits<uint32_t>::max()));
		};
		const PlaySessionTickWork work = session.GetLastTickWork();
		result.TransformsUpdated = clamp(work.TransformsUpdated);
		result.EntitiesVisited = clamp(work.EntitiesVisited);
		result.StaticCellRebuilds = clamp(work.StaticCellRebuilds);
		if (const RenderStaticCache* cache = session.GetScene().GetStaticCache(); cache != nullptr)
			result.StaticItems = clamp(cache->GetItemCount());
		// M50: the loaded islands.
		result.SubScenesLoaded = session.GetSubScenes().CountLoaded(session.GetScene());
		result.SubSceneEntities = session.GetSubScenes().CountPlacedEntities(session.GetScene());
		// M65: the structure's and the island streaming's counters.
		result.Structure.Physics = session.GetPhysics().GetCompositionStats();
		if (const ScriptEngine* scripts = session.GetScripts(); scripts != nullptr)
		{
			const ScriptLookupStats lookups = scripts->GetLookupStats();
			result.Structure.LookupRebuilds = lookups.Rebuilds;
			result.Structure.LookupUpdates = lookups.Updates;
		}
		result.Streaming.SubScenes = session.GetSubScenes().GetStreamingStats(session.GetScene());
		result.Streaming.ReleasedAssets = session.GetReleasedAssetCount();
		return result;
	}

	uint32_t CountSessionBodies(const PlaySession& session)
	{
		const Physics2DSystem* physics2D = session.GetPhysics2D();
		return session.GetPhysics().GetStats().BodyCount + (physics2D != nullptr ? physics2D->GetStats().BodyCount : 0);
	}

	void AddRenderStatistics(ScriptPerformanceStats& stats, const RenderStats& view)
	{
		if (!view.Available)
			return;
		stats.RenderAvailable = true;
		stats.GpuAvailable = view.GpuAvailable;
		stats.VisibleLights = view.VisibleLights;
		stats.DroppedLights = view.DroppedLights;
		stats.ShadowedLights = view.ShadowedSpotLights + view.ShadowedPointLights;
		stats.SkinnedMeshes = view.SkinnedMeshes;
		stats.MaxShadedLights = view.MaxShadedLights;
		stats.CachedPointShadows = view.CachedPointShadows;
		stats.CachedSpotShadows = view.CachedSpotShadows;
		stats.PlanarReflections = view.PlanarReflections;
		stats.DroppedPlanarReflections = view.DroppedPlanarReflections;
		stats.StaticCellsVisible = view.StaticCellsVisible; // M43
		stats.SkyUpdates = view.SkyUpdates;
		stats.LodCrossFades = view.LodCrossFades;
		stats.DistanceCulledMeshes = view.DistanceCulledMeshes;
		stats.WaterSurfaces = view.WaterSurfaces;
		stats.FoliageInstances = view.FoliageInstances; // M49
		stats.FoliageInstancesVisible = view.FoliageInstancesVisible;
		stats.TextureViews = view.TextureViews; // M52
		stats.DroppedTextureViews = view.DroppedTextureViews;
		if (view.SsrAreaAvailable)
		{
			stats.SsrTiles = view.SsrTiles;
			stats.SsrTracedTiles = view.SsrTracedTiles;
			stats.SsrTracedPixels = view.SsrTracedPixels;
		}
		for (const RenderPassStats& pass : view.Passes)
		{
			stats.DrawCalls += pass.DrawCalls;
			stats.Triangles += pass.Triangles;
			if (view.GpuAvailable && pass.GpuAvailable)
				stats.GpuMilliseconds += pass.GpuMilliseconds;
		}
	}

}
