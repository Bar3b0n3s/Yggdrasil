#include "TestsPCH.h"

#include "Engine/Automation/Methods/StatsMethods.h"

#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "Engine/Automation/Methods/Private/RenderQueryTestContext.h"
#include "Engine/Automation/Methods/RaycastMethods.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderStats.h"
#include "Support/AutomationTestClient.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"

#include <cmath>
#include <format>
#include <limits>
#include <variant>

namespace Engine {

	TEST_SUITE("Automation")
	{
		TEST_CASE("StatsGet: renderer summaries preserve exact frame identifiers and hide unavailable samples")
		{
			RenderStats stats;
			stats.Available = true;
			stats.FrameIndex = std::numeric_limits<uint64_t>::max();
			stats.GpuAvailable = true;
			stats.GpuFrameIndex = stats.FrameIndex - 2;
			stats.Width = 320;
			stats.Height = 240;
			stats.ShadowMapSize = 1024;
			stats.SsaoHalfResolution = true;
			stats.HistoryFrames = 7;
			stats.MaxShadedLights = 1024;
			stats.CachedPointShadows = 3;
			stats.CachedSpotShadows = 5;
			// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 13): the SSR trace's half resolution and the area of its frame.
			stats.SsrHalfResolution = true;
			stats.SsrAreaAvailable = true;
			stats.SsrAreaFrameIndex = stats.FrameIndex - 3;
			stats.SsrTiles = 1200;
			stats.SsrTracedTiles = 90;
			stats.SsrTracedPixels = 4321;
			// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the lights shaded and dropped, and the skinned meshes.
			stats.VisibleLights = 11;
			stats.DroppedLights = 3;
			stats.SkinnedMeshes = 5;
			// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): the planar reflections drawn, dropped and culled.
			stats.PlanarReflections = 2;
			stats.DroppedPlanarReflections = 1;
			stats.CulledPlanarReflections = 6;
			stats.WaterSurfaces = 3; // M47
			stats.Underwater = true;
			// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3M): the texture views.
			stats.TextureViews = 2;
			stats.SkippedTextureViews = 1;
			stats.DroppedTextureViews = 3;
			stats.TextureViewCameras = { UUID(0x31), UUID(0x32), UUID(0x33) };
			stats.PlanarReflectionEntities = { UUID(0x2a), UUID(0x17) };
			// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the static set, its cells seen, the dynamic items.
			stats.StaticItems = 20000;
			stats.StaticCells = 64;
			stats.StaticCellsVisible = 9;
			stats.DynamicItems = 31;
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): the sky's light regenerated and the volumes relit.
			stats.SkyUpdates = 1;
			stats.RelitIrradianceVolumes = 2;
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3K): the draws per level, the cross-fades
			// and the items culled by distance.
			stats.MeshLodDraws = { 12, 7, 0, 2, 1 };
			stats.LodCrossFades = 4;
			stats.DistanceCulledMeshes = 9;
			// M49 (Docs/Decisions/0068-m49-scatter.md decision 3K): the scatter's instances and cells, held and drawn.
			stats.FoliageInstances = 26000;
			stats.FoliageCells = 410;
			stats.FoliageCellsVisible = 57;
			stats.FoliageInstancesVisible = 3120;
			// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3J): the terrain chunks drawn and the shadows'.
			stats.TerrainChunks = 61;
			stats.TerrainShadowChunks = 140;
			stats.TerrainShadowDraws = 23;
			// M61 (Docs/Decisions/0082-m61-weather.md decision 3J): the view's drops and splashes.
			stats.PrecipitationDrops = 65536;
			stats.PrecipitationSplashes = 4096;
			stats.LitParticles = 12;
			stats.Passes.push_back({ .Name = "Prepare", .CpuMilliseconds = 2.5, .GpuMilliseconds = 7.0, .GpuAvailable = false });
			stats.Passes.push_back({ .Name = "Opaque",
				.CpuMilliseconds = 1.5,
				.GpuMilliseconds = 3.0,
				.GpuAvailable = true,
				.DrawCalls = 9,
				.LastGpuAvailable = true,
				.LastGpuMilliseconds = 3.0,
				.LastGpuFrameIndex = stats.GpuFrameIndex });
			// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 3): a texture view's row from a
			// frame that rendered it, whose GPU time is the last frame's that did.
			stats.Passes.push_back({ .Name = "TextureView0", .GpuMilliseconds = 6.0, .LastGpuAvailable = true, .LastGpuMilliseconds = 0.75, .LastGpuFrameIndex = stats.FrameIndex - 4 });
			const auto summary = MakeStatsViewSummary("scene", stats);
			CHECK(summary.Frame == "18446744073709551615");
			CHECK(summary.GpuFrame == "18446744073709551613");
			CHECK(summary.Width == 320);
			CHECK(summary.ShadowMapSize == 1024);
			CHECK(summary.SsaoHalfResolution);
			CHECK(summary.HistoryFrames == 7);
			CHECK(summary.MaxShadedLights == 1024); // M29 (Docs/Decisions/0044-m29-light-limits.md decisions 4 and 5)
			CHECK(summary.CachedPointShadows == 3);
			CHECK(summary.CachedSpotShadows == 5);
			CHECK(summary.SsrHalfResolution);
			CHECK(summary.SsrAreaFrame == "18446744073709551612");
			CHECK(summary.SsrTiles == 1200);
			CHECK(summary.SsrTracedTiles == 90);
			CHECK(summary.SsrTracedPixels == 4321);
			CHECK(summary.Lights == 11);
			CHECK(summary.DroppedLights == 3);
			CHECK(summary.SkinnedMeshes == 5);
			CHECK(summary.PlanarReflections == 2);
			CHECK(summary.DroppedPlanarReflections == 1);
			CHECK(summary.CulledPlanarReflections == 6);
			CHECK(summary.WaterSurfaces == 3);
			CHECK(summary.Underwater);
			CHECK(summary.TextureViews == 2);
			CHECK(summary.SkippedTextureViews == 1);
			CHECK(summary.DroppedTextureViews == 3);
			CHECK(summary.TextureViewCameras == std::vector<std::string>{ UUID(0x31).ToString(), UUID(0x32).ToString(), UUID(0x33).ToString() });
			CHECK(summary.TerrainChunks == 61);
			CHECK(summary.TerrainShadowChunks == 140);
			CHECK(summary.TerrainShadowDraws == 23);
			CHECK(summary.PrecipitationDrops == 65536);
			CHECK(summary.PrecipitationSplashes == 4096);
			CHECK(summary.LitParticles == 12);
			CHECK(summary.PlanarReflectionEntities == std::vector<std::string>{ UUID(0x2a).ToString(), UUID(0x17).ToString() });
			CHECK(summary.StaticItems == 20000);
			CHECK(summary.StaticCells == 64);
			CHECK(summary.StaticCellsVisible == 9);
			CHECK(summary.DynamicItems == 31);
			CHECK(summary.SkyUpdates == 1);
			CHECK(summary.RelitIrradianceVolumes == 2);
			CHECK(summary.MeshLodDraws == std::vector<uint32_t>{ 12, 7, 0, 2, 1 });
			CHECK(summary.LodCrossFades == 4);
			CHECK(summary.DistanceCulledMeshes == 9);
			CHECK(summary.FoliageInstances == 26000);
			CHECK(summary.FoliageCells == 410);
			CHECK(summary.FoliageCellsVisible == 57);
			CHECK(summary.FoliageInstancesVisible == 3120);
			REQUIRE(summary.Passes.size() == 3);
			CHECK_FALSE(summary.Passes[0].GpuAvailable);
			CHECK(summary.Passes[0].GpuMilliseconds == 0.0f);
			CHECK(summary.Passes[0].LastGpuMilliseconds == 0.0f);
			CHECK(summary.Passes[0].LastGpuFrame.empty());
			CHECK(summary.Passes[1].GpuMilliseconds == 3.0f);
			CHECK(summary.Passes[1].DrawCalls == 9);
			CHECK(summary.Passes[1].LastGpuMilliseconds == 3.0f);
			CHECK(summary.Passes[1].LastGpuFrame == summary.GpuFrame);
			CHECK_FALSE(summary.Passes[2].GpuAvailable);
			CHECK(summary.Passes[2].GpuMilliseconds == 0.0f);
			CHECK(summary.Passes[2].LastGpuMilliseconds == 0.75f);
			CHECK(summary.Passes[2].LastGpuFrame == "18446744073709551611");
			stats.GpuAvailable = false;
			stats.SsrAreaAvailable = false;
			const auto cpuOnly = MakeStatsViewSummary("game", stats);
			CHECK(cpuOnly.GpuFrame.empty());
			CHECK(cpuOnly.SsrAreaFrame.empty());
			CHECK_FALSE(cpuOnly.Passes[1].GpuAvailable);
			CHECK(cpuOnly.Passes[1].GpuMilliseconds == 0.0f);
			// The last sample is tagged with its own frame, so it stays without a GPU frame of the view.
			CHECK(cpuOnly.Passes[2].LastGpuMilliseconds == 0.75f);
			CHECK(cpuOnly.Passes[2].LastGpuFrame == "18446744073709551611");
			stats.Available = false;
			const auto unavailable = MakeStatsViewSummary("game", stats);
			CHECK(unavailable.Name == "game");
			CHECK_FALSE(unavailable.Available);
			CHECK(unavailable.Passes.empty());
			CHECK(unavailable.Frame.empty());
			CHECK(unavailable.Width == 0);
			CHECK(unavailable.ShadowMapSize == 0);
			CHECK_FALSE(unavailable.SsaoHalfResolution);
			CHECK(unavailable.HistoryFrames == 0);
			CHECK(unavailable.MaxShadedLights == 0);
			CHECK(unavailable.CachedPointShadows == 0);
			CHECK(unavailable.CachedSpotShadows == 0);
			CHECK_FALSE(unavailable.SsrHalfResolution);
			CHECK(unavailable.SsrTiles == 0);
			CHECK(unavailable.Lights == 0);
			CHECK(unavailable.DroppedLights == 0);
			CHECK(unavailable.SkinnedMeshes == 0);
			CHECK(unavailable.PlanarReflections == 0);
			CHECK(unavailable.PlanarReflectionEntities.empty());
			CHECK(unavailable.StaticItems == 0);
			CHECK(unavailable.StaticCells == 0);
			CHECK(unavailable.StaticCellsVisible == 0);
			CHECK(unavailable.DynamicItems == 0);
			CHECK(unavailable.SkyUpdates == 0);
			CHECK(unavailable.RelitIrradianceVolumes == 0);
			CHECK(unavailable.WaterSurfaces == 0);
			CHECK_FALSE(unavailable.Underwater);
			CHECK(unavailable.FoliageInstances == 0);
			CHECK(unavailable.FoliageCells == 0);
			CHECK(unavailable.FoliageCellsVisible == 0);
			CHECK(unavailable.FoliageInstancesVisible == 0);
			CHECK(unavailable.TextureViews == 0);
			CHECK(unavailable.TextureViewCameras.empty());
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3J): the view's decals drawn, dropped and their material
		// layers, and the trail segments its Particles row drew.
		TEST_CASE("StatsGet: stats.get reports a view's decals, dropped decals, decal materials and trail segments")
		{
			RenderStats stats;
			stats.Available = true;
			stats.Decals = 1000;
			stats.DroppedDecals = 24;
			stats.DecalMaterials = 3;
			stats.TrailSegments = 412;
			const auto summary = MakeStatsViewSummary("game", stats);
			CHECK(summary.Decals == 1000);
			CHECK(summary.DroppedDecals == 24);
			CHECK(summary.DecalMaterials == 3);
			CHECK(summary.TrailSegments == 412);
			stats.Available = false;
			const auto unavailable = MakeStatsViewSummary("game", stats);
			CHECK(unavailable.Decals == 0);
			CHECK(unavailable.DroppedDecals == 0);
			CHECK(unavailable.DecalMaterials == 0);
			CHECK(unavailable.TrailSegments == 0);

			// The method reports the four fields of every view by their names.
			Test::AutomationFixture setup("StatsDecals");
			const auto result = setup.Call("stats.get", Json::object());
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			REQUIRE((*result)["views"].size() == 2);
			for (const auto& view : (*result)["views"])
			{
				for (const char* field : { "decals", "droppedDecals", "decalMaterials", "trailSegments" })
				{
					INFO(field);
					REQUIRE(view.contains(field));
					CHECK(view[field] == Json(0));
				}
			}
		}

		TEST_CASE("StatsGet: play reports the live script heap and limits without advancing time")
		{
			Test::AutomationFixture setup("ScriptHeapStatistics");
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
			const auto before = setup.Call("play.state", Json::object());
			REQUIRE(before);
			const auto stats = setup.Call("stats.get", Json::object());
			REQUIRE(stats);
			CHECK((*stats)["scriptAvailable"] == Json(true));
			CHECK((*stats)["scriptHeapBytes"] > Json(0));
			CHECK((*stats)["scriptSoftLimitBytes"] > (*stats)["scriptHeapBytes"]);
			CHECK((*stats)["scriptHardLimitBytes"] > (*stats)["scriptSoftLimitBytes"]);
			const auto after = setup.Call("play.state", Json::object());
			REQUIRE(after);
			CHECK((*after)["tick"] == (*before)["tick"]);
			REQUIRE(setup.Call("play.stop", Json::object()));
			const auto stopped = setup.Call("stats.get", Json::object());
			REQUIRE(stopped);
			CHECK((*stopped)["scriptAvailable"] == Json(false));
			CHECK((*stopped)["scriptHeapBytes"] == Json(0));
		}

		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3J): a view's volumetric fog froxels reach its summary, after
		// the lit particles; a view without a volume reports 0. The renderer's count is the gpu cases' ("VolumetricFog: ...").
		TEST_CASE("StatsGet: the view summary reports the volume's froxels")
		{
			RenderStats stats;
			stats.Available = true;
			stats.LitParticles = 3;
			stats.VolumetricFroxels = 240 * 135 * 64;
			const auto summary = MakeStatsViewSummary("game", stats);
			CHECK(summary.VolumetricFroxels == 240U * 135U * 64U);
			CHECK(summary.LitParticles == 3);
			CHECK(MakeStatsViewSummary("scene", RenderStats{ .Available = true }).VolumetricFroxels == 0);
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B): a view's static preparation and deformation
		// counters reach its summary after the volume's froxels, each under its own name; a view without them reports 0. The
		// renderer's counts are the gpu cases' ("StaticScenery: ...", "TextureViews: ...", "SceneRenderer: ...").
		TEST_CASE("StatsGet: the view summary reports the static preparation's and the deformations' counters")
		{
			RenderStats stats;
			stats.Available = true;
			stats.VolumetricFroxels = 7;
			stats.StaticCellsPrepared = 1200;
			stats.StaticItemsPrepared = 26760;
			stats.StaticCellsPending = 300;
			stats.StaticRecordsWritten = 53520;
			stats.DeformEntriesCreated = 60;
			const auto summary = MakeStatsViewSummary("game", stats);
			CHECK(summary.VolumetricFroxels == 7);
			CHECK(summary.StaticCellsPrepared == 1200);
			CHECK(summary.StaticItemsPrepared == 26760);
			CHECK(summary.StaticCellsPending == 300);
			CHECK(summary.StaticRecordsWritten == 53520);
			CHECK(summary.DeformEntriesCreated == 60);
			const auto none = MakeStatsViewSummary("scene", RenderStats{ .Available = true });
			CHECK(none.StaticCellsPrepared == 0);
			CHECK(none.StaticItemsPrepared == 0);
			CHECK(none.StaticCellsPending == 0);
			CHECK(none.StaticRecordsWritten == 0);
			CHECK(none.DeformEntriesCreated == 0);

			// The result's names, through the registry that serializes stats.get.
			Test::AutomationFixture setup("StatsStaticCounters");
			const Result<Json> got = setup.Call("stats.get", Json::object());
			REQUIRE_MESSAGE(got, (got ? "" : got.error().ToString()));
			REQUIRE((*got)["views"].size() == 2);
			for (const Json& view : (*got)["views"])
			{
				for (const char* name : { "staticCellsPrepared", "staticItemsPrepared", "staticCellsPending", "staticRecordsWritten", "deformEntriesCreated" })
				{
					INFO(name);
					REQUIRE(view.contains(name));
					CHECK(view[name] == Json(0));
				}
			}
		}

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3K): a view's render origin reaches its summary after
		// M67's counters, exact (a multiple of 256 m), and (0, 0, 0) for a view near the world origin; the result names it.
		TEST_CASE("StatsGet: the view summary reports the render origin")
		{
			RenderStats stats;
			stats.Available = true;
			stats.RenderOrigin = glm::dvec3(24576.0, -256.0, 99840.0);
			const auto summary = MakeStatsViewSummary("game", stats);
			CHECK(summary.RenderOrigin == glm::vec3(24576.0f, -256.0f, 99840.0f));
			CHECK(MakeStatsViewSummary("scene", RenderStats{ .Available = true }).RenderOrigin == glm::vec3(0.0f));

			Test::AutomationFixture setup("StatsRenderOrigin");
			const Result<Json> got = setup.Call("stats.get", Json::object());
			REQUIRE_MESSAGE(got, (got ? "" : got.error().ToString()));
			REQUIRE((*got)["views"].size() == 2);
			for (const Json& view : (*got)["views"])
			{
				REQUIRE(view.contains("renderOrigin"));
				CHECK(view["renderOrigin"] == Json::array({ 0.0, 0.0, 0.0 }));
			}
		}

		// M61 (Docs/Decisions/0082-m61-weather.md decision 3J): a view's precipitation drops, splashes and lit particles reach
		// its summary, and the session's last Particles phase's contacts its particleCollisions: an emitter whose ParticleWorld
		// plane lies above it kills each particle at its first step, so every phase counts contacts, and none once play stops.
		TEST_CASE("StatsGet: the view summary reports precipitation drops, splashes and lit particles, and the session its particle collisions")
		{
			RenderStats stats;
			stats.Available = true;
			stats.PrecipitationDrops = 16384;
			stats.PrecipitationSplashes = 1024;
			stats.LitParticles = 37;
			const auto summary = MakeStatsViewSummary("game", stats);
			CHECK(summary.PrecipitationDrops == 16384);
			CHECK(summary.PrecipitationSplashes == 1024);
			CHECK(summary.LitParticles == 37);
			const auto none = MakeStatsViewSummary("game", RenderStats{ .Available = true });
			CHECK(none.PrecipitationDrops == 0);
			CHECK(none.LitParticles == 0);

			Test::AutomationFixture setup("StatsParticleCollisions");
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Spray" }, { "components", Json{ { "ParticleEmitter", Json{ { "Rate", 200 } } }, { "ParticleWorld", Json{ { "CollidePlane", true }, { "PlaneHeight", 5 }, { "CollideTerrain", false }, { "CollideWater", false } } } } } }));
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 10 } }));
			const auto playing = setup.Call("stats.get", Json::object());
			REQUIRE(playing);
			CHECK((*playing)["particleCollisions"] > Json(0));
			REQUIRE(setup.Call("play.stop", Json::object()));
			const auto stopped = setup.Call("stats.get", Json::object());
			REQUIRE(stopped);
			CHECK((*stopped)["particleCollisions"] == Json(0));
		}

		// M21's milestone review: bodies counts both physics worlds of the play session (the soak's no-growth rule reads it).
		TEST_CASE("StatsGet: play counts the bodies of the 3D and the 2D world")
		{
			Test::AutomationFixture setup("StatsBothWorlds");
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Cube" }, { "components", Json{ { "RigidBody", Json{ { "Type", "Static" } } }, { "BoxCollider", Json::object() } } } }));
			for (int index = 0; index < 3; ++index)
			{
				REQUIRE(setup.Call("entity.create", Json{ { "name", std::format("Crate{}", index) }, { "components", Json{ { "Transform", Json{ { "Translation", Json::array({ 3 * index, 0, 0 }) } } }, { "RigidBody2D", Json{ { "Type", "Static" } } }, { "BoxCollider2D", Json::object() } } } }));
			}
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } }));
			const auto playing = setup.Call("stats.get", Json::object());
			REQUIRE(playing);
			CHECK((*playing)["bodies"] == Json(4));
			REQUIRE(setup.Call("play.stop", Json::object()));
			const auto stopped = setup.Call("stats.get", Json::object());
			REQUIRE(stopped);
			CHECK((*stopped)["bodies"] == Json(0));
		}

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3I): the play session's photos, zeros without a session.
		TEST_CASE("StatsGet: stats.get reports the session's photos")
		{
			Test::AutomationFixture setup("StatsPhotos");
			EditorPlayController& play = setup.GetEditor().GetPlay();
			play.SetPhotoCapture([](const RenderSnapshot&, uint32_t width, uint32_t height)
			{
				return CreateImage(width, height, nvrhi::Format::RGBA8_UNORM);
			});
			const Json zeros{ { "pending", 0 }, { "shown", 0 }, { "shownBytes", 0.0 }, { "lastCaptureMilliseconds", 0.0 } };
			const auto photos = [&setup]()
			{
				const Result<Json> stats = setup.Call("stats.get", Json{ { "views", false } });
				REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
				return (*stats)["photos"];
			};
			CHECK(photos() == zeros);
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
			REQUIRE(setup.Call("script.eval", Json{ { "context", "play" }, { "code", R"(Photos.Take("One", { Width = 32, Height = 16 }) Photos.Take("Two", { Width = 16, Height = 16 }))" } }));
			CHECK(photos()["pending"] == Json(2));
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 }, { "render", "none" } }));
			// One served: its image is shown at once; the second still waits.
			const Json served = photos();
			CHECK(served["shown"] == Json(1));
			CHECK(served["shownBytes"] == Json(32.0 * 16.0 * 4.0));
			CHECK(served["pending"].is_number_unsigned());
			CHECK(served["lastCaptureMilliseconds"].is_number());
			REQUIRE(setup.Call("play.stop", Json::object()));
			CHECK(photos() == zeros);
		}

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3H): the structure's counters (the setup's composition, a write
		// of a collider's own value ignored and named, a new value composed and named, the name index built once and then
		// updated per entity) and the island streaming's (an island Preparing, then Loaded, its stalls reported, nothing
		// released); zeros without a session.
		TEST_CASE("StatsGet: stats.get reports the structure's and the streaming's counters")
		{
			Test::AutomationFixture setup("StatsStructure");
			REQUIRE(setup.Call("scene.new", Json{ { "path", "Assets/Scenes/Islet.scene" }, { "keepOpen", true } }));
			const OpenSceneId islet = setup.GetEditor().GetActiveSceneId();
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Rock" } }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			const Result<VfsPath> mainPath = VfsPath::Parse("project://Assets/Scenes/Main.scene");
			REQUIRE(mainPath.has_value());
			REQUIRE(setup.Call("scene.activate", Json{ { "scene", setup.GetEditor().FindOpenScene(*mainPath) } }));
			CHECK(islet != setup.GetEditor().GetActiveSceneId());
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Crate" }, { "components", Json{ { "RigidBody", Json{ { "Type", "Static" } } }, { "BoxCollider", Json::object() } } } }));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Islet" }, { "components", Json{ { "SubScene", Json{ { "Scene", "Assets/Scenes/Islet.scene" }, { "ActivationDelayTicks", 3 } } } } } }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			const auto read = [&setup]()
			{
				const Result<Json> stats = setup.Call("stats.get", Json{ { "views", false } });
				REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
				return *stats;
			};
			const auto eval = [&setup](std::string_view code)
			{
				const Result<Json> evaluated = setup.Call("script.eval", Json{ { "context", "play" }, { "code", code } });
				REQUIRE_MESSAGE(evaluated.has_value(), evaluated.error().ToString());
			};
			const Json idle = read();
			CHECK(idle["structure"]["physicsCompositions"] == Json(0));
			CHECK(idle["structure"]["lastCompositionCause"] == Json(""));
			CHECK(idle["subSceneStreaming"]["preparing"] == Json(0));
			CHECK(idle["subSceneStreaming"]["releasedAssets"] == Json(0));

			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 } }));
			const Json started = read();
			CHECK(started["structure"]["physicsCompositions"] == Json(1));
			CHECK(started["structure"]["physicsWholeCompositions"] == Json(1));
			CHECK(started["structure"]["lastCompositionCause"] == Json("Setup"));
			CHECK(started["structure"]["lastIgnored"]["cause"] == Json("None"));

			// A collider written with its own value: ignored, named.
			eval("local crate = Scene.FindByName('Crate') crate.BoxCollider.HalfExtents = crate.BoxCollider.HalfExtents");
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 } }));
			const Json ignored = read();
			CHECK(ignored["structure"]["physicsCompositions"] == Json(1));
			CHECK(ignored["structure"]["physicsWritesIgnored"] == Json(1));
			CHECK(ignored["structure"]["lastIgnored"]["cause"] == Json("Written"));
			CHECK(ignored["structure"]["lastIgnored"]["path"] == Json("/Crate"));
			CHECK(ignored["structure"]["lastIgnored"]["component"] == Json("BoxCollider"));
			CHECK(ignored["structure"]["lastIgnored"]["tick"].is_number_unsigned());
			CHECK(ignored["structure"]["lookupRebuilds"] == Json(1)); // the first lookup builds the index
			const Json lookupUpdates = ignored["structure"]["lookupUpdates"];

			// A new value: one composition by units, named; a new entity updates the index without a whole build.
			eval("Scene.FindByName('Crate').BoxCollider.HalfExtents = vector.create(2, 2, 2) Scene.CreateEntity('Gull') local _ = Scene.FindByName('Gull')");
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 } }));
			const Json composed = read();
			CHECK(composed["structure"]["physicsCompositions"] == Json(2));
			CHECK(composed["structure"]["physicsUnitsComposed"] == Json(1));
			CHECK(composed["structure"]["lastCompositionCause"] == Json("Written"));
			CHECK(composed["structure"]["lastCompositionEntity"]["path"] == Json("/Crate"));
			CHECK(composed["structure"]["lastCompositionEntity"]["name"] == Json("Crate"));
			CHECK(composed["structure"]["lastCompositionComponent"] == Json("BoxCollider"));
			CHECK(composed["structure"]["lookupRebuilds"] == Json(1));
			CHECK(composed["structure"]["lookupUpdates"] > lookupUpdates);

			// The island: Preparing until its activation, then Loaded; its stalls and longest wait reported as numbers (a stall
			// is wall time: test_sub_scenes.py steps a window that publishes its loads and finds none); nothing released.
			eval("Scene.FindByName('Islet').SubScene:Load()");
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 } }));
			CHECK(read()["subSceneStreaming"]["preparing"] == Json(1));
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 4 } }));
			const Json loaded = read();
			CHECK(loaded["subSceneStreaming"]["preparing"] == Json(0));
			CHECK(loaded["subScenesLoaded"] == Json(1));
			CHECK(loaded["subSceneStreaming"]["stalls"].is_number_unsigned());
			CHECK(loaded["subSceneStreaming"]["maxStallMilliseconds"].is_number());
			CHECK(loaded["subSceneStreaming"]["releasedAssets"] == Json(0));
			for (const char* member : { "prefetchQueued", "prefetchUploadedBytes", "lateUploads", "releasedMirrors" })
				CHECK(loaded["subSceneStreaming"].contains(member));

			REQUIRE(setup.Call("play.stop", Json::object()));
			const Json stopped = read();
			CHECK(stopped["structure"]["physicsCompositions"] == Json(0));
			CHECK(stopped["structure"]["lastIgnored"]["cause"] == Json(""));
			CHECK(stopped["subSceneStreaming"]["preparing"] == Json(0));
		}

		TEST_CASE("StatsGet: telemetry conversion stays finite and range safe")
		{
			CHECK(ToStatsTelemetry(1.25) == 1.25f);
			CHECK(ToStatsTelemetry(16777217.0) == 16777216.0f); // byte telemetry is approximate
			CHECK(ToStatsTelemetry(std::numeric_limits<double>::max()) == std::numeric_limits<float>::max());
			CHECK(ToStatsTelemetry(std::numeric_limits<double>::infinity()) == std::numeric_limits<float>::max());
			CHECK(ToStatsTelemetry(-std::numeric_limits<double>::infinity()) == 0.0f);
			CHECK(ToStatsTelemetry(std::numeric_limits<double>::quiet_NaN()) == 0.0f);
			CHECK(ToStatsTelemetry(-1.0) == 0.0f);
			CHECK_FALSE(std::signbit(ToStatsTelemetry(-0.0)));
			CHECK(std::isfinite(ToStatsTelemetry(std::numeric_limits<double>::max())));
		}
		TEST_CASE("StatsGet: renderer none reports counts with unavailable GPU samples")
		{
			Test::AutomationFixture setup("StatsWithoutGpu");
			REQUIRE(setup.Call("entity.create", Json{ { "name", "One" } }));
			const auto before = setup.Call("scene.tree", Json::object());
			REQUIRE(before);
			const auto result = setup.Call("stats.get", Json::object());
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			CHECK((*result)["entities"] == Json(1));
			CHECK((*result)["bodies"] == Json(0));
			CHECK((*result)["voices"] == Json(0));
			CHECK((*result)["scriptAvailable"] == Json(false));
			CHECK((*result)["memoryAllocationCount"] == Json(0));
			CHECK((*result)["deviceLosses"] == Json(0)); // M18: no device, so no loss to recover from
			REQUIRE((*result)["views"].size() == 2);
			for (const auto& view : (*result)["views"])
			{
				CHECK(view["available"] == Json(false));
				CHECK(view["gpuAvailable"] == Json(false));
			}
			const auto after = setup.Call("scene.tree", Json::object());
			REQUIRE(after);
			CHECK((*after)["scene"] == (*before)["scene"]);
		}
		// ADR 0038, friction F09: a counter read (the soak check's entities, bodies, voices and heap) received every view's
		// per-pass render statistics too. views: false leaves them out; without it, or with true, they are reported.
		TEST_CASE("StatsGet: views false leaves out the per-view statistics and keeps the counters")
		{
			Test::AutomationFixture setup("StatsWithoutViews");
			REQUIRE(setup.Call("entity.create", Json{ { "name", "One" } }));
			const auto counters = setup.Call("stats.get", Json{ { "views", false } });
			REQUIRE_MESSAGE(counters.has_value(), counters.error().ToString());
			CHECK((*counters)["entities"] == Json(1));
			CHECK((*counters)["views"] == Json::array());
			for (const Json& params : { Json::object(), Json{ { "views", true } } })
			{
				const auto full = setup.Call("stats.get", params);
				REQUIRE_MESSAGE(full.has_value(), full.error().ToString());
				CHECK((*full)["entities"] == Json(1));
				CHECK((*full)["views"].size() == 2);
			}
		}

		TEST_CASE("StatsGet: reports the committed bytes of the C runtime's heap where the platform measures them")
		{
			// Docs/Decisions/0036-m25-tetris-pixel-art.md, "The soak": the soak's memory rule reads these fields. Windows
			// measures the heap (ProcessHeap); Linux and macOS have no backend (ADR 0028 decision 10) and say so.
			Test::AutomationFixture setup("StatsProcessHeap");
			const auto result = setup.Call("stats.get", Json::object());
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
#if defined(ENGINE_PLATFORM_WINDOWS)
			CHECK((*result)["processHeapAvailable"] == Json(true));
	#if defined(__SANITIZE_ADDRESS__)
			// The AddressSanitizer build serves malloc, operator new and HeapAlloc from the sanitizer's allocator, so the
			// process heap holds only what Windows allocates on it below those hooks, a few hundred KiB ("ProcessHeap: the
			// AddressSanitizer build allocates outside the process heap").
			CHECK((*result)["processHeapCommittedBytes"] > Json(0));
	#else
			CHECK((*result)["processHeapCommittedBytes"] > Json(1024 * 1024));
	#endif
#else
			CHECK((*result)["processHeapAvailable"] == Json(false));
			CHECK((*result)["processHeapCommittedBytes"] == Json(0));
#endif
		}
		TEST_CASE("StatsGet: per-view pass summaries retain delayed GPU frame identities")
		{
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			ProjectSettings settings;
			TypeRegistry types;
			RegisterAutomationSharedTypes(types);
			RegisterStatsMethodTypes(types);
			types.Freeze();
			MethodRegistry methods(types);
			RegisterStatsMethods(methods);
			methods.Freeze();
			const auto* method = methods.Find("stats.get");
			REQUIRE(method != nullptr);
			Test::RenderQueryTestContext context(fixture.GetScene(), assets, settings, { .Method = method, .Params = Json::object(), .Registry = &methods });
			context.Statistics.Fps = ToStatsTelemetry(59.123456789);
			context.Statistics.Views = { { .Name = "scene", .Available = true, .Frame = "9007199254740997", .GpuFrame = "9007199254740993", .GpuAvailable = true, .Width = 640, .Height = 360, .CpuMilliseconds = 1.25, .Passes = { { .Name = "Forward", .CpuMilliseconds = 0.25, .GpuMilliseconds = 1.75, .GpuAvailable = true, .DrawCalls = 2, .Triangles = 24, .LastGpuMilliseconds = 1.75, .LastGpuFrame = "9007199254740993" } } },
				{ .Name = "game", .Available = true, .Frame = "42", .GpuFrame = "40", .GpuAvailable = true, .Width = 320, .Height = 180, .ShadowMapSize = 512, .SsaoHalfResolution = true, .MaxShadedLights = 2048, .CachedPointShadows = 7, .CachedSpotShadows = 2 } };
			const auto result = methods.Invoke(context);
			REQUIRE(std::holds_alternative<Json>(result));
			const auto& json = std::get<Json>(result);
			CHECK(json["fps"] == Json(context.Statistics.Fps));
			CHECK(json["views"][0]["frame"] == Json("9007199254740997"));
			CHECK(json["views"][0]["gpuFrame"] == Json("9007199254740993"));
			CHECK(json["views"][1]["frame"] == Json("42"));
			CHECK(json["views"][0]["shadowMapSize"] == Json(0));
			CHECK(json["views"][0]["ssaoHalfResolution"] == Json(false));
			CHECK(json["views"][1]["shadowMapSize"] == Json(512));
			CHECK(json["views"][1]["ssaoHalfResolution"] == Json(true));
			CHECK(json["views"][0]["maxShadedLights"] == Json(0));
			CHECK(json["views"][1]["maxShadedLights"] == Json(2048));
			CHECK(json["views"][1]["cachedPointShadows"] == Json(7));
			CHECK(json["views"][1]["cachedSpotShadows"] == Json(2));
			CHECK(json["views"][0]["passes"][0]["gpuMilliseconds"] == Json(1.75));
			CHECK(json["views"][0]["passes"][0]["lastGpuMilliseconds"] == Json(1.75));
			CHECK(json["views"][0]["passes"][0]["lastGpuFrame"] == Json("9007199254740993"));
			CHECK(context.StatisticsReads == 1);
			CHECK(method->Specification.SupportsDryRun);
			CHECK(method->Specification.AllowedInBatch);
			CHECK(method->Specification.AvailableInRuntime);
			context.Statistics.Fps = std::numeric_limits<float>::infinity();
			context.Statistics.CpuMilliseconds = -1.0f;
			context.Statistics.DroppedSeconds = std::numeric_limits<float>::quiet_NaN();
			context.Statistics.ScriptHeapBytes = std::numeric_limits<float>::infinity();
			context.Statistics.ScriptSoftLimitBytes = -1.0f;
			context.Statistics.ScriptHardLimitBytes = std::numeric_limits<float>::quiet_NaN();
			context.Statistics.Views[0].CpuMilliseconds = -1.0f;
			context.Statistics.Views[0].Passes[0].CpuMilliseconds = std::numeric_limits<float>::quiet_NaN();
			context.Statistics.Views[0].Passes[0].GpuMilliseconds = std::numeric_limits<float>::infinity();
			context.Statistics.Views[0].Passes[0].LastGpuMilliseconds = std::numeric_limits<float>::quiet_NaN();
			const auto sanitized = methods.Invoke(context);
			REQUIRE(std::holds_alternative<Json>(sanitized));
			const auto& safe = std::get<Json>(sanitized);
			CHECK(safe["fps"] == Json(std::numeric_limits<float>::max()));
			CHECK(safe["cpuMilliseconds"] == Json(0.0f));
			CHECK(safe["droppedSeconds"] == Json(0.0f));
			CHECK(safe["scriptHeapBytes"] == Json(std::numeric_limits<float>::max()));
			CHECK(safe["scriptSoftLimitBytes"] == Json(0.0f));
			CHECK(safe["scriptHardLimitBytes"] == Json(0.0f));
			CHECK(safe["views"][0]["cpuMilliseconds"] == Json(0.0f));
			CHECK(safe["views"][0]["passes"][0]["cpuMilliseconds"] == Json(0.0f));
			CHECK(safe["views"][0]["passes"][0]["gpuMilliseconds"] == Json(std::numeric_limits<float>::max()));
			CHECK(safe["views"][0]["passes"][0]["lastGpuMilliseconds"] == Json(0.0f));
			CHECK(safe["views"][0]["frame"] == Json("9007199254740997"));
			CHECK(safe["views"][0]["gpuFrame"] == Json("9007199254740993"));
			context.HasStatistics = false;
			const auto absent = Automation::StatsGet(context, {});
			REQUIRE_FALSE(absent);
			CHECK(absent.error().GetCode() == ErrorCode::Unsupported);
		}
		TEST_CASE("StatsGet: deviceLosses reports the device losses the host recovered from")
		{
			// M18 (Docs/Decisions/0029-m18-contract.md decision 31): the host's GraphicsDevice::GetRecoveryCount, passed through.
			Test::SceneTestFixture fixture;
			Test::InMemoryAssetManager assets;
			ProjectSettings settings;
			TypeRegistry types;
			RegisterAutomationSharedTypes(types);
			RegisterStatsMethodTypes(types);
			types.Freeze();
			MethodRegistry methods(types);
			RegisterStatsMethods(methods);
			methods.Freeze();
			const auto* method = methods.Find("stats.get");
			REQUIRE(method != nullptr);
			Test::RenderQueryTestContext context(fixture.GetScene(), assets, settings, { .Method = method, .Params = Json::object(), .Registry = &methods });
			const auto none = methods.Invoke(context);
			REQUIRE(std::holds_alternative<Json>(none));
			CHECK(std::get<Json>(none)["deviceLosses"] == Json(0));
			context.Statistics.DeviceLosses = 2;
			const auto recovered = methods.Invoke(context);
			REQUIRE(std::holds_alternative<Json>(recovered));
			CHECK(std::get<Json>(recovered)["deviceLosses"] == Json(2));
		}
	}

}
