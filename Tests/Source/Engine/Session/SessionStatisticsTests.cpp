#include "TestsPCH.h"
#include "Engine/Session/SessionStatistics.h"

#include "Engine/Asset/AudioClipData.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Platform/ProcessHeap.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/StaticComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <string>
#include <string_view>
#include <vector>

// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): the performance readout. The session's counters
// (SessionStatistics, moved out of Automation/ so that Dist has them), the render part a host adds from its view's
// RenderStats, and Application.GetStats, frame-paced like ParticleEmitter:GetParticleCount.

namespace Engine {

	namespace {

		// A host that reports fixed frame and render observations and keeps every script error.
		class ReadoutHost final : public IPlaySessionHost
		{
		public:
			ScriptEnvironment GetScriptEnvironment() const override { return {}; }
			Status SetScriptCursorMode(CursorMode) override { return {}; }
			CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
			void OnScriptError(const ScriptError& error, bool /*fatal*/) override { Errors.push_back(error); }
			void OnScriptPhase(std::string_view, std::string_view) override {}
			void ReadFrameStatistics(ScriptPerformanceStats& stats) const override
			{
				++Reads;
				stats.Fps = 30.0;
				stats.CpuMilliseconds = 12.5;
				AddRenderStatistics(stats, View);
			}
			RenderStats View{};
			mutable uint32_t Reads = 0;
			std::vector<ScriptError> Errors{};
		};

		std::vector<std::string> TraceNames(Scene& scene)
		{
			std::vector<std::string> names;
			for (const UUID id : scene.GetCanonicalOrder())
			{
				const Entity entity = scene.FindEntityByID(id);
				if (entity && entity.GetName().starts_with("trace:"))
					names.push_back(entity.GetName().substr(6));
			}
			return names;
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("SessionStatistics: AddRenderStatistics sums the view's passes and copies its light and skin counters")
		{
			RenderStats view;
			ScriptPerformanceStats stats;
			AddRenderStatistics(stats, view);
			CHECK_FALSE(stats.RenderAvailable);
			CHECK(stats.DrawCalls == 0);

			view.Available = true;
			view.GpuAvailable = true;
			view.VisibleLights = 256;
			view.DroppedLights = 44;
			view.ShadowedSpotLights = 3;
			view.ShadowedPointLights = 2;
			view.SkinnedMeshes = 5;
			view.PlanarReflections = 3; // M42
			view.DroppedPlanarReflections = 2;
			view.StaticCellsVisible = 7; // M43
			view.SkyUpdates = 1;         // M45
			view.LodCrossFades = 6;      // M46
			view.DistanceCulledMeshes = 8;
			view.WaterSurfaces = 2;        // M47
			view.FoliageInstances = 26000; // M49
			view.FoliageInstancesVisible = 3120;
			view.FoliageCells = 410;
			view.FoliageCellsVisible = 57;
			view.TextureViews = 3; // M52
			view.DroppedTextureViews = 1;
			view.Passes.push_back({ .Name = "Forward", .CpuMilliseconds = 1.0, .GpuMilliseconds = 2.0, .GpuAvailable = true, .DrawCalls = 10, .Dispatches = 0, .Triangles = 300 });
			view.Passes.push_back({ .Name = "Shadows", .CpuMilliseconds = 1.0, .GpuMilliseconds = 0.5, .GpuAvailable = false, .DrawCalls = 4, .Dispatches = 0, .Triangles = 120 });
			view.Passes.push_back({ .Name = "Skinning", .CpuMilliseconds = 1.0, .GpuMilliseconds = 0.25, .GpuAvailable = true, .DrawCalls = 0, .Dispatches = 5, .Triangles = 0 });
			AddRenderStatistics(stats, view);
			CHECK(stats.RenderAvailable);
			CHECK(stats.GpuAvailable);
			CHECK(stats.VisibleLights == 256);
			CHECK(stats.DroppedLights == 44);
			CHECK(stats.ShadowedLights == 5);
			CHECK(stats.SkinnedMeshes == 5);
			CHECK(stats.PlanarReflections == 3);
			CHECK(stats.DroppedPlanarReflections == 2);
			CHECK(stats.StaticCellsVisible == 7);
			CHECK(stats.SkyUpdates == 1);
			CHECK(stats.LodCrossFades == 6);
			CHECK(stats.DistanceCulledMeshes == 8);
			CHECK(stats.WaterSurfaces == 2);
			CHECK(stats.FoliageInstances == 26000);
			CHECK(stats.FoliageInstancesVisible == 3120);
			CHECK(stats.TextureViews == 3);
			CHECK(stats.DroppedTextureViews == 1);
			CHECK(stats.DrawCalls == 14);
			CHECK(stats.Triangles == 420);
			// Only the passes with a GPU sample add to the GPU time.
			CHECK(stats.GpuMilliseconds == doctest::Approx(2.25));
			// M29's light rows and M32's SSR row (ADR 0042's phase-5 ledger, carried at M28's landing): the cap and the cached
			// shadows always, the SSR area only while a completed frame recorded it.
			CHECK(stats.MaxShadedLights == 0);
			CHECK(stats.SsrTiles == 0);
		}

		TEST_CASE("SessionStatistics: AddRenderStatistics copies M29's light rows and M32's SSR area while it is available")
		{
			RenderStats view;
			view.Available = true;
			view.MaxShadedLights = 1024;
			view.CachedPointShadows = 3;
			view.CachedSpotShadows = 2;
			view.SsrTiles = 120;
			view.SsrTracedTiles = 30;
			view.SsrTracedPixels = 1500;
			ScriptPerformanceStats stale;
			AddRenderStatistics(stale, view);
			CHECK(stale.MaxShadedLights == 1024);
			CHECK(stale.CachedPointShadows == 3);
			CHECK(stale.CachedSpotShadows == 2);
			// No completed frame recorded the SSR area: its counts stay 0.
			CHECK(stale.SsrTiles == 0);
			CHECK(stale.SsrTracedTiles == 0);
			CHECK(stale.SsrTracedPixels == 0);

			view.SsrAreaAvailable = true;
			ScriptPerformanceStats stats;
			AddRenderStatistics(stats, view);
			CHECK(stats.SsrTiles == 120);
			CHECK(stats.SsrTracedTiles == 30);
			CHECK(stats.SsrTracedPixels == 1500);
		}

		TEST_CASE("PlaySession: Application.GetStats reads the host's frame statistics and the session's counters outside the fixed step only")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle script(0x7a2801);
			REQUIRE(fixture.AddScript(script, "Assets/Scripts/Readout.luau", R"(
local Readout = {}
function Readout:OnFixedUpdate()
	if self.FixedDone then return end
	self.FixedDone = true
	local ok, message = pcall(Application.GetStats)
	Scene.CreateEntity("trace:fixed:" .. (if ok then "read" elseif string.find(tostring(message), "fixed-step", 1, true) then "refused" else tostring(message)))
end
function Readout:OnUpdate()
	if self.FrameDone then return end
	self.FrameDone = true
	local stats = Application.GetStats()
	Scene.CreateEntity(string.format("trace:frame:%s:%d:%d:%d:%d:%d:%d:%d:%d", tostring(stats.RenderAvailable), stats.Fps, stats.DrawCalls,
		stats.Triangles, stats.VisibleLights, stats.DroppedLights, stats.Bodies, stats.Entities, if stats.ScriptHeapBytes > 0 then 1 else 0))
end
return Script.Define("Readout", Readout)
)"));
			Entity probe = fixture.GetScene().CreateEntity("Probe");
			ScriptSlot slot{};
			slot.Script.SetHandle(script);
			probe.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			Entity crate = fixture.GetScene().CreateEntity("Crate");
			RigidBodyComponent body;
			body.Type = BodyType::Static;
			crate.AddComponent<RigidBodyComponent>(body);
			crate.AddComponent<BoxColliderComponent>();

			ReadoutHost host;
			host.View.Available = true;
			host.View.VisibleLights = 7;
			host.View.DroppedLights = 2;
			host.View.Passes.push_back({ .Name = "Forward", .CpuMilliseconds = 1.0, .GpuMilliseconds = 1.0, .GpuAvailable = false, .DrawCalls = 9, .Dispatches = 0, .Triangles = 600 });
			host.View.MaxShadedLights = 512;
			host.View.CachedPointShadows = 4;
			host.View.CachedSpotShadows = 6;
			host.View.SsrAreaAvailable = true;
			host.View.SsrTiles = 80;
			host.View.SsrTracedTiles = 12;
			host.View.SsrTracedPixels = 700;
			host.View.SkyUpdates = 1;           // M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3)
			host.View.FoliageInstances = 26000; // M49 (Docs/Decisions/0068-m49-scatter.md decision 3J)
			host.View.FoliageInstancesVisible = 3120;
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Seed = 3;
			specification.Serial = 1;
			specification.Host = &host;
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE(created);
			auto session = std::move(*created);
			session->SetExtractionEnabled(false);
			session->FixedStep();
			session->FrameUpdate(FrameTime{ .DeltaTime = session->GetFixedDelta(), .UnscaledDeltaTime = session->GetFixedDelta(), .Alpha = 1.0, .FrameIndex = 0 });
			CHECK(host.Errors.empty());
			// The fixed step's read was refused before it reached the host; the frame's read the host's and the session's
			// counters: Probe, Crate and the fixed step's trace entity, one static body.
			CHECK(host.Reads == 1);
			CHECK(TraceNames(session->GetScene()) == std::vector<std::string>{ "fixed:refused", "frame:true:30:9:600:7:2:1:3:1" });

			// Evaluations and test cases read it in either phase (only fixed-step gameplay is refused).
			const auto evaluated = session->GetScripts()->Evaluate("return Application.GetStats().Entities", {});
			REQUIRE(evaluated);
			CHECK(evaluated->Value.Get() == Json(4));
			// M29's light rows and M32's SSR area reach the readout (ADR 0042's phase-5 ledger, carried at M28's landing).
			const auto rows = session->GetScripts()->Evaluate(
				"local s = Application.GetStats() return {s.MaxShadedLights, s.CachedPointShadows, s.CachedSpotShadows, s.SsrTiles, s.SsrTracedTiles, s.SsrTracedPixels}",
				{});
			REQUIRE(rows);
			CHECK(rows->Value.Get() == Json::array({ 512, 4, 6, 80, 12, 700 }));
			// M45's SkyUpdates reaches the readout.
			const auto sky = session->GetScripts()->Evaluate("return Application.GetStats().SkyUpdates", {});
			REQUIRE(sky);
			CHECK(sky->Value.Get() == Json(1));
			// M49's scatter counters reach the readout.
			const auto foliage = session->GetScripts()->Evaluate("local s = Application.GetStats() return {s.FoliageInstances, s.FoliageInstancesVisible}", {});
			REQUIRE(foliage);
			CHECK(foliage->Value.Get() == Json::array({ 26000, 3120 }));
		}

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3H): the five island-streaming members of the readout. The
		// setup's composition, then one more for a collider's new size; an island Preparing for its delay of four ticks; its
		// activation without a stall (prepared inline at its request); its unload releasing the one asset only it loaded (a
		// mesh registered but Unloaded before), once the host applies the release queue; and a fixed-step gameplay callback's
		// read refused.
		TEST_CASE("ApplicationBindings: GetStats reports PhysicsCompositions, SubScenesPreparing, SubSceneStalls, SubSceneStallMilliseconds and ReleasedAssets, and raises in a fixed-step callback")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle script(0x7a6501);
			REQUIRE(fixture.AddScript(script, "Assets/Scripts/Streaming.luau", R"(
local Streaming = {}
function Streaming:OnFixedUpdate()
	if self.FixedDone then return end
	self.FixedDone = true
	local ok, message = pcall(Application.GetStats)
	Scene.CreateEntity("trace:fixed:" .. (if ok then "read" elseif string.find(tostring(message), "fixed-step", 1, true) then "refused" else tostring(message)))
end
return Script.Define("Streaming", Streaming)
)"));
			constexpr AssetHandle Island{ 0x7a6502 };
			constexpr AssetHandle Boulder{ 0x7a6503 };
			Test::InMemoryAssetManager& assets = fixture.GetAssetManager();
			assets.Publish(Boulder, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), "Assets/Models/Boulder.mesh");
			REQUIRE(assets.Release(Boulder).has_value());
			{
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0x7a65);
				const Scope<Scene> island = Scene::Create({ .Name = "Island", .Seed = 0, .Registry = &fixture.GetTypes(), .IdGenerator = &ids, .Runtime = false });
				MeshRendererComponent renderer;
				renderer.Mesh.SetHandle(Boulder);
				island->CreateEntity("Boulder").AddComponent<MeshRendererComponent>(renderer);
				Result<Json> document = SceneSerializer::ToJson(*island);
				REQUIRE(document.has_value());
				const Ref<SceneData> data = CreateRef<SceneData>();
				data->Document = CreateRef<const Json>(std::move(*document));
				assets.Publish(Island, data, "Assets/Scenes/Island.scene");
			}
			Entity probe = fixture.GetScene().CreateEntity("Probe");
			ScriptSlot slot{};
			slot.Script.SetHandle(script);
			probe.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			Entity crate = fixture.GetScene().CreateEntity("Crate");
			RigidBodyComponent body;
			body.Type = BodyType::Static;
			crate.AddComponent<RigidBodyComponent>(body);
			crate.AddComponent<BoxColliderComponent>();
			SubSceneComponent anchor{ .ActivationDelayTicks = 4 };
			anchor.Scene.SetHandle(Island);
			fixture.GetScene().CreateEntity("Cove").AddComponent<SubSceneComponent>(anchor);

			ReadoutHost host;
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &assets;
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Seed = 5;
			specification.Serial = 1;
			specification.Host = &host;
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE(created);
			auto session = std::move(*created);
			session->SetExtractionEnabled(false);
			const auto read = [&session]()
			{
				const auto evaluated = session->GetScripts()->Evaluate(
					"local s = Application.GetStats() return {s.PhysicsCompositions, s.SubScenesPreparing, s.SubSceneStalls, s.SubSceneStallMilliseconds, s.ReleasedAssets}",
					{});
				REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
				return evaluated->Value.Get();
			};
			const auto tick = [&session](uint32_t count)
			{
				for (uint32_t index = 0; index < count; ++index)
				{
					session->FixedStep();
					session->FrameUpdate(FrameTime{ .DeltaTime = session->GetFixedDelta(), .UnscaledDeltaTime = session->GetFixedDelta(), .Alpha = 1.0, .FrameIndex = 0 });
				}
			};
			const auto run = [&session](std::string_view code)
			{
				REQUIRE(session->GetScripts()->Evaluate(code, {}).has_value());
			};
			CHECK(read() == Json::array({ 1, 0, 0, 0.0, 0 }));
			tick(1);
			CHECK(host.Errors.empty());
			CHECK(TraceNames(session->GetScene()) == std::vector<std::string>{ "fixed:refused" });

			run("Scene.FindByName('Crate').BoxCollider.HalfExtents = vector.create(2, 2, 2)");
			tick(1);
			CHECK(read()[0] == Json(2));
			run("Scene.FindByName('Cove').SubScene:Load()");
			tick(1);
			CHECK(read() == Json::array({ 2, 1, 0, 0.0, 0 }));
			tick(5);
			const Json loaded = read();
			CHECK(loaded[1] == Json(0));
			CHECK(loaded[2] == Json(0)); // prepared inline at its request: no wait
			CHECK(loaded[3] == Json(0.0));
			CHECK(session->GetScene().FindEntityByPath("/Cove/Boulder").IsValid());

			run("Scene.FindByName('Cove').SubScene:Unload()");
			tick(1);
			CHECK(read()[4] == Json(0)); // released only where the host applies the release queue
			CHECK(session->ReleaseStreamedAssets() == 1);
			CHECK(read() == Json::array({ 2, 0, 0, 0.0, 1 }));
			CHECK(assets.GetState(Boulder) == AssetState::Unloaded);
		}

		TEST_CASE("PlaySession: the performance readout without a host reports the session's counters with no render")
		{
			Test::ScriptTestFixture fixture;
			static_cast<void>(fixture.GetScene().CreateEntity("Only"));
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE(created);
			auto session = std::move(*created);
			const SessionStatistics counters = ReadSessionStatistics(*session);
			CHECK(counters.Entities == 1);
			CHECK(counters.Bodies == 0);
			CHECK(counters.ActiveBodies == 0);
			CHECK(counters.Particles == 0);
			const auto evaluated = session->GetScripts()->Evaluate("local s = Application.GetStats() return {s.RenderAvailable, s.Fps, s.DrawCalls, s.Entities}", {});
			REQUIRE(evaluated);
			CHECK(evaluated->Value.Get() == Json::array({ false, 0, 0, 1 }));
			// M43: no tick yet and no Static: the static scenery's counters are 0.
			const auto staticCounters = session->GetScripts()->Evaluate(
				"local s = Application.GetStats() return {s.TransformsUpdated, s.EntitiesVisited, s.StaticCellRebuilds, s.StaticItems, s.StaticCellsVisible}", {});
			REQUIRE(staticCounters);
			CHECK(staticCounters->Value.Get() == Json::array({ 0, 0, 0, 0, 0 }));
			// M49 (Docs/Decisions/0068-m49-scatter.md decision 3J): no renderer: the scatter's counters are 0.
			const auto foliageCounters = session->GetScripts()->Evaluate("local s = Application.GetStats() return {s.FoliageInstances, s.FoliageInstancesVisible}", {});
			REQUIRE(foliageCounters);
			CHECK(foliageCounters->Value.Get() == Json::array({ 0, 0 }));
		}

		// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 4; Skerries' S06): the readout's
		// process heap is ProcessHeap's committed bytes, available where the platform measures them, and its voices the session's
		// audio engine's live voices, as stats.get reads both; a session without an audio engine reports none.
		TEST_CASE("PlaySession: Application.GetStats reports the process heap and the audio engine's voices as stats.get reads them")
		{
			VirtualFileSystem vfs;
			Result<Scope<AudioEngine>> audio = AudioEngine::Create({ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(audio.has_value(), audio.error().ToString());
			Test::ScriptTestFixture fixture;
			const AssetHandle clip(0x7a2810);
			fixture.GetAssetManager().Publish(clip, CreateRef<AudioClipData>(CreateSilentAudioClip()));
			for (const char* name : { "Surf", "Gulls" })
			{
				AudioSourceComponent source{};
				source.Clip.SetHandle(clip);
				source.Loop = true;
				source.PlayOnStart = true;
				fixture.GetScene().CreateEntity(name).AddComponent<AudioSourceComponent>(source);
			}
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Audio = audio->get();
			specification.OwnsAudioTime = true;
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE(created);
			auto session = std::move(*created);
			session->SetExtractionEnabled(false);
			session->Tick();
			session->Tick();
			const auto read = [&session]()
			{
				const auto evaluated = session->GetScripts()->Evaluate(
					"local s = Application.GetStats() return {s.Voices, s.ProcessHeapAvailable, s.ProcessHeapBytes > 0, s.ProcessHeapBytes == 0}", {});
				REQUIRE(evaluated);
				return evaluated->Value.Get();
			};
			const Result<uint64_t> heap = ProcessHeap::GetCommittedBytes();
			const bool measured = heap.has_value();
			const uint32_t playing = (*audio)->GetStats().LiveVoices;
			CHECK(playing == 2);
			CHECK(read() == Json::array({ playing, measured, measured, !measured }));
			// A stopped source's voice goes, and the readout follows the engine.
			REQUIRE(session->GetAudioSystem() != nullptr);
			REQUIRE(session->GetAudioSystem()->Stop(session->GetScene().FindEntityByPath("/Gulls")).has_value());
			CHECK((*audio)->GetStats().LiveVoices == playing - 1);
			CHECK(read() == Json::array({ playing - 1, measured, measured, !measured }));
#if defined(ENGINE_PLATFORM_WINDOWS)
			// Windows measures the heap the C runtime allocates from (ADR 0028 decision 10: Windows backends only).
			CHECK(measured);
#endif

			// Without an audio engine the session has no voices; the heap is the process's either way.
			specification.Audio = nullptr;
			specification.OwnsAudioTime = false;
			auto silent = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE(silent);
			const auto quiet = (*silent)->GetScripts()->Evaluate("local s = Application.GetStats() return {s.Voices, s.ProcessHeapAvailable}", {});
			REQUIRE(quiet);
			CHECK(quiet->Value.Get() == Json::array({ 0, measured }));
		}

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the readout's StaticItems is the session scene's static
		// set as its last render extraction refreshed it, any extraction's; its StaticCellRebuilds is the last tick's (the lead's
		// W43.3 review), so a view's extraction outside a tick rebuilds the cells without counting them.
		TEST_CASE("SessionStatistics: the static items are the session scene's last extraction's set")
		{
			Test::ScriptTestFixture fixture;
			Entity root = fixture.GetScene().CreateEntity("Scenery");
			root.AddComponent<StaticComponent>();
			for (int index = 0; index < 3; ++index)
			{
				Entity rock = fixture.GetScene().CreateEntity("Rock", root);
				rock.AddComponent<MeshRendererComponent>().Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
				rock.Patch<TransformComponent>([index](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(40.0f * static_cast<float>(index), 0.0f, 0.0f);
				});
			}
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE(created);
			auto session = std::move(*created);
			const SessionStatistics before = ReadSessionStatistics(*session);
			CHECK(before.StaticItems == 0);
			CHECK(before.StaticCellRebuilds == 0);
			const RenderExtractionRequest request{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Alpha = 0.0f };
			REQUIRE(session->ExtractView(request).has_value());
			const SessionStatistics first = ReadSessionStatistics(*session);
			CHECK(first.StaticItems == 3);
			CHECK(first.StaticCellRebuilds == 0); // the first refresh built the three cells, outside any tick
			CHECK(session->GetScene().GetStaticCellRebuilds() == 3);
			REQUIRE(session->ExtractView(request).has_value());
			const SessionStatistics second = ReadSessionStatistics(*session);
			CHECK(second.StaticItems == 3);
			CHECK(second.StaticCellRebuilds == 0);
		}

		// M43 (the lead's W43.3 review, finding 1): the readout's StaticCellRebuilds is the static cells the last tick's own
		// frame phase rebuilt (PlaySessionTickWork), so the editor's Scene view, which extracts a test run's session once per
		// editor frame between ticks, takes nothing out of it, and a quiet tick reports 0.
		TEST_CASE("SessionStatistics: the static cell rebuilds are the last tick's, whatever extracts the session's scene between ticks")
		{
			Test::ScriptTestFixture fixture;
			Entity root = fixture.GetScene().CreateEntity("Scenery");
			root.AddComponent<StaticComponent>();
			for (int index = 0; index < 3; ++index)
			{
				Entity rock = fixture.GetScene().CreateEntity("Rock" + std::to_string(index), root);
				rock.AddComponent<MeshRendererComponent>().Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
				rock.Patch<TransformComponent>([index](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(40.0f * static_cast<float>(index), 0.0f, 0.0f);
				});
			}
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			auto created = PlaySession::CreateFromScene(specification, fixture.GetScene());
			REQUIRE(created);
			auto session = std::move(*created);
			// The Scene view's request (an explicit camera), and a tick with its frame phase, which extracts the game view.
			const RenderExtractionRequest view{ .Camera = RenderCameraSource::Explicit, .Width = 64, .Height = 64, .Alpha = 0.0f };
			uint64_t frameIndex = 0;
			const auto tick = [&session, &frameIndex]()
			{
				session->FixedStep();
				const double delta = session->GetFixedDelta();
				session->FrameUpdate(FrameTime{ .DeltaTime = delta, .UnscaledDeltaTime = delta, .Alpha = 1.0f, .FrameIndex = ++frameIndex });
			};

			// The first tick's frame phase builds the three cells; the Scene view's extraction after it changes nothing.
			tick();
			CHECK(ReadSessionStatistics(*session).StaticCellRebuilds == 3);
			REQUIRE(session->ExtractView(view).has_value());
			CHECK(ReadSessionStatistics(*session).StaticCellRebuilds == 3);

			// A rock moved: the next tick's frame phase rebuilds its cell, and the Scene view's extraction after it keeps the 1.
			Entity rock = session->GetScene().FindEntityByPath("/Scenery/Rock1");
			REQUIRE(rock);
			rock.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.y = 2.0f;
			});
			tick();
			REQUIRE(session->ExtractView(view).has_value());
			CHECK(ReadSessionStatistics(*session).StaticCellRebuilds == 1);
			CHECK(ReadSessionStatistics(*session).TransformsUpdated == 1);

			// A quiet tick between two of the view's extractions rebuilds nothing.
			REQUIRE(session->ExtractView(view).has_value());
			tick();
			REQUIRE(session->ExtractView(view).has_value());
			CHECK(ReadSessionStatistics(*session).StaticCellRebuilds == 0);
			CHECK(ReadSessionStatistics(*session).StaticItems == 3);
		}
	}

}
