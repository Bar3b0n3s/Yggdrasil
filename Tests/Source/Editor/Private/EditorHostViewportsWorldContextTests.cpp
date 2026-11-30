#include "TestsPCH.h"

#include "Editor/Private/EditorHostViewports.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Viewport/EditorViewportState.h"
#include "EditorCore/Viewport/GizmoController.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderContext.h"
#include "Engine/ImGui/ImGuiRenderer.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/AutomationTestClient.h"
#include "Support/HeadlessGpuFixture.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The scene view's world context (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G and its W50.2 record):
// EditorHostViewports adds the islands around a world's tab and the world around an island's tab, from the open tabs (their
// unsaved edits) or from preview scenes of the saved files, and a click on an island selects its anchor. The cases live apart
// from EditorHostViewportsTests.cpp, which phase 9's later landers also extend.

namespace Engine {

	namespace {

		constexpr std::string_view WorldPath = "Assets/Scenes/Main.scene";
		constexpr std::string_view IslandPath = "Assets/Scenes/Island.scene";

		// The active scene's entity `name` at `position`, an edit drawing the built-in cube, Static when `isStatic`.
		void AddCube(Test::AutomationFixture& setup, std::string_view name, const glm::vec3& position, bool isStatic = false)
		{
			Json components{ { "Transform", Json{ { "Translation", Json::array({ position.x, position.y, position.z }) } } },
				{ "MeshRenderer", Json{ { "Mesh", "engine://Meshes/Cube" } } } };
			if (isStatic)
				components["Static"] = Json::object();
			const Result<Json> cube = setup.Call("entity.create", Json{ { "name", name }, { "components", std::move(components) } });
			REQUIRE_MESSAGE(cube, (cube ? "" : cube.error().ToString()));
		}

		// The open scene of the project path `path` made the active one.
		void Activate(Test::AutomationFixture& setup, std::string_view path)
		{
			const Result<VfsPath> file = VfsPath::Create("project", path);
			REQUIRE(file.has_value());
			const OpenSceneId id = setup.GetEditor().FindOpenScene(*file);
			REQUIRE(id != NoOpenScene);
			REQUIRE(setup.Call("scene.activate", Json{ { "scene", id } }));
		}

		void SetWorldContext(Test::AutomationFixture& setup, std::string_view world)
		{
			const Result<Json> set = setup.Call("viewport.setOptions", Json{ { "worldContext", world }, { "grid", false }, { "icons", false } });
			REQUIRE_MESSAGE(set, (set ? "" : set.error().ToString()));
		}

		// The world Main.scene (active and saved): a primary camera, the mesh Sea, the light Sun and the identity anchor Landfall
		// naming the island Assets/Scenes/Island.scene, saved with the cube Quay at its origin and the static cube Rock at
		// (3, 0, 0), its tab closed. Returns Landfall's id.
		UUID MakeWorldAndIsland(Test::AutomationFixture& setup)
		{
			EditorContext& editor = setup.GetEditor();
			REQUIRE(setup.Call("scene.new", Json{ { "path", IslandPath }, { "keepOpen", true } }));
			AddCube(setup, "Quay", glm::vec3(0.0f));
			AddCube(setup, "Rock", glm::vec3(3.0f, 0.0f, 0.0f), true);
			REQUIRE(setup.Call("scene.close", Json{ { "save", true } }));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			Activate(setup, WorldPath);
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Camera" }, { "components", Json{ { "Camera", Json{ { "Primary", true } } } } } }));
			AddCube(setup, "Sea", glm::vec3(0.0f, -20.0f, 0.0f));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Sun" }, { "components", Json{ { "DirectionalLight", Json::object() } } } }));
			const Result<Json> anchor = setup.Call("entity.create", Json{ { "name", "Landfall" }, { "components", Json{ { "SubScene", Json{ { "Scene", IslandPath } } } } } });
			REQUIRE_MESSAGE(anchor, (anchor ? "" : anchor.error().ToString()));
			REQUIRE(setup.Call("scene.save", Json::object()));
			const Entity landfall = editor.GetScene().FindEntityByPath("/Landfall");
			REQUIRE(landfall.IsValid());
			return landfall.GetUUID();
		}

		// The scene view's extraction at 160 x 90.
		RenderSnapshot ExtractSceneView(EditorHostViewports& host)
		{
			Result<RenderSnapshot> snapshot = host.Extract(ViewportView::Scene, 160, 90);
			REQUIRE_MESSAGE(snapshot.has_value(), (snapshot ? std::string() : snapshot.error().ToString()));
			return std::move(*snapshot);
		}

		size_t CountStaticItems(const RenderSnapshot& snapshot)
		{
			size_t items = 0;
			if (snapshot.StaticSet != nullptr)
			{
				for (const Ref<const RenderStaticCell>& cell : snapshot.StaticSet->Cells)
					items += cell->Items.size();
			}
			return items;
		}

		// The host's GPU services over a headless device, with frame-by-frame recording and submission like EditorApp's frame
		// loop (as EditorHostViewportsTests.cpp's harness). Destroyed before the fixture's checks.
		class ContextGpuHarness
		{
		public:
			ContextGpuHarness(Test::HeadlessGpuFixture& gpu, EditorContext& editor)
				: m_Device(gpu.GetDevice()), m_Cache(m_Device, editor.GetAssets()), m_Gizmos(editor), m_Host(editor, m_Gizmos)
			{
				ImGui::GetIO().IniFilename = nullptr;
				ImGui::GetIO().DisplayFramebufferScale = ImVec2(1, 1);
				auto pipelines = SceneRendererPipelines::Create(m_Device, gpu.GetPipelines());
				REQUIRE(pipelines.has_value());
				m_Pipelines = std::move(*pipelines);
				auto renderer = ImGuiRenderer::Create(m_Device, gpu.GetPipelines(), {});
				REQUIRE(renderer.has_value());
				m_Renderer = std::move(*renderer);
				auto command = m_Device.CreateCommandList();
				REQUIRE(command.has_value());
				m_Command = std::move(*command);
				REQUIRE(m_Host.Initialize(m_Device, *m_Pipelines, m_Cache, *m_Renderer).has_value());
			}
			~ContextGpuHarness()
			{
				m_Device.WaitForIdle();
				m_Command = nullptr;
				m_Host.Retire();
				m_Renderer->DestroyTextures();
			}
			ContextGpuHarness(const ContextGpuHarness&) = delete;
			ContextGpuHarness& operator=(const ContextGpuHarness&) = delete;

			// One frame: records both views, requests `click` and submits them; returns Render's status.
			Status Frame(uint64_t frame, std::optional<EditorViewportClick> click = {})
			{
				m_Device.WaitForIdle();
				m_Renderer->BeginFrame(static_cast<uint32_t>(frame % 2));
				m_Command->open();
				RenderContext context{ .Device = &m_Device, .CommandList = m_Command, .FrameIndex = frame };
				const Status rendered = m_Host.Render(context);
				if (click)
					REQUIRE(m_Host.RequestPick(*click).has_value());
				m_Command->close();
				const uint64_t submission = m_Device.ExecuteCommandList(*m_Command);
				REQUIRE(m_Host.Submitted(frame, submission).has_value());
				return rendered;
			}
			// `view`'s final image, read back after the device idles.
			[[nodiscard]] std::vector<std::byte> ReadImage(ViewportView view)
			{
				m_Device.WaitForIdle();
				const SceneRenderer* renderer = m_Host.GetRenderer(view);
				REQUIRE(renderer != nullptr);
				REQUIRE(renderer->GetFinalTexture() != nullptr);
				Readback readback(m_Device);
				const Result<Image> image = readback.ReadTexture(*renderer->GetFinalTexture());
				REQUIRE_MESSAGE(image.has_value(), (image ? std::string() : image.error().ToString()));
				return std::vector<std::byte>(image->Pixels.begin(), image->Pixels.end());
			}
			[[nodiscard]] RenderStats GetStats(ViewportView view) const
			{
				const SceneRenderer* renderer = m_Host.GetRenderer(view);
				REQUIRE(renderer != nullptr);
				const RenderStats stats = renderer->GetRenderStats();
				REQUIRE(stats.Available);
				return stats;
			}
			[[nodiscard]] EditorHostViewports& GetHost() { return m_Host; }
		private:
			struct ImGuiScope
			{
				ImGuiContext* Context = ImGui::CreateContext();
				~ImGuiScope() { ImGui::DestroyContext(Context); }
			};
			// Declared in construction order; the host goes first at destruction, after the destructor retired it.
			ImGuiScope m_Ui{};
			GraphicsDevice& m_Device;
			GpuResourceCache m_Cache;
			Scope<SceneRendererPipelines> m_Pipelines{};
			Scope<ImGuiRenderer> m_Renderer{};
			nvrhi::CommandListHandle m_Command{};
			GizmoController m_Gizmos;
			EditorHostViewports m_Host;
		};

	}

	TEST_SUITE("Editor")
	{
		// The W50.2 record: the world context's scenes. In the world's tab the island joins from a preview of its saved file, or
		// from its open tab with the tab's unsaved edits, its items picked as Landfall; in the island's tab the world joins
		// around it with its sun, not pickable; turned off, the views show their own scene alone.
		TEST_CASE("EditorHostViewports: the world context draws a world's islands from their tabs or files and an island's world around it")
		{
			Test::AutomationFixture setup("HostWorldContext");
			EditorContext& editor = setup.GetEditor();
			const UUID landfall = MakeWorldAndIsland(setup);
			GizmoController gizmos(editor);
			EditorHostViewports host(editor, gizmos);
			const RenderSnapshot alone = ExtractSceneView(host);
			REQUIRE(alone.Meshes.size() == 1); // the sea
			CHECK(CountStaticItems(alone) == 0);

			// The world's tab, the island from its saved file: the quay picked as Landfall, the rock's cell by reference.
			SetWorldContext(setup, WorldPath);
			const RenderSnapshot world = ExtractSceneView(host);
			REQUIRE(world.Meshes.size() == 2);
			CHECK(CountStaticItems(world) == 1);
			const auto quay = std::ranges::find_if(world.Meshes, [](const MeshDrawItem& item)
			{
				return glm::vec3(item.World[3]) == glm::vec3(0.0f);
			});
			REQUIRE(quay != world.Meshes.end());
			REQUIRE(quay->PickId != 0);
			CHECK(world.PickTable[quay->PickId - 1] == landfall);
			// The context changes nothing of the edit scene.
			CHECK_FALSE(editor.GetScene().FindEntityByPath("/Landfall/Quay").IsValid());

			// The island open in a tab with an unsaved cube: the tab is the context scene, its edit shown.
			REQUIRE(setup.Call("scene.open", Json{ { "path", IslandPath }, { "keepOpen", true } }));
			AddCube(setup, "Unsaved", glm::vec3(0.0f, 5.0f, 0.0f));
			Activate(setup, WorldPath);
			const RenderSnapshot withTab = ExtractSceneView(host);
			CHECK(withTab.Meshes.size() == 3);
			CHECK(std::ranges::any_of(withTab.Meshes, [](const MeshDrawItem& item)
			{
				return glm::vec3(item.World[3]) == glm::vec3(0.0f, 5.0f, 0.0f);
			}));

			// The island's tab: the world around it, its sea not pickable, its sun lighting the island, which has none.
			Activate(setup, IslandPath);
			const RenderSnapshot island = ExtractSceneView(host);
			const auto sea = std::ranges::find_if(island.Meshes, [](const MeshDrawItem& item)
			{
				return glm::vec3(item.World[3]) == glm::vec3(0.0f, -20.0f, 0.0f);
			});
			REQUIRE(sea != island.Meshes.end());
			CHECK(sea->PickId == 0);
			CHECK(island.Lights.size() == 1);

			// A stale context draws nothing (the W50.2 review, finding 6c): a second world naming the island, set as the context and
			// then deleted, leaves the island's tab with its own scene alone.
			REQUIRE(setup.Call("scene.new", Json{ { "path", "Assets/Scenes/Other.scene" }, { "keepOpen", true } }));
			AddCube(setup, "Pier", glm::vec3(0.0f, -30.0f, 0.0f));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Cove" }, { "components", Json{ { "SubScene", Json{ { "Scene", IslandPath } } } } } }));
			REQUIRE(setup.Call("scene.close", Json{ { "save", true } }));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			Activate(setup, IslandPath);
			SetWorldContext(setup, "Assets/Scenes/Other.scene");
			const RenderSnapshot other = ExtractSceneView(host);
			CHECK(other.Meshes.size() == 3); // the quay, the unsaved cube and the other world's pier
			REQUIRE(setup.Call("asset.delete", Json{ { "asset", "Assets/Scenes/Other.scene" } }));
			const RenderSnapshot stale = ExtractSceneView(host);
			CHECK(stale.Meshes.size() == 2);
			CHECK(stale.Lights.empty());

			// Turned off, each view shows its own scene alone.
			SetWorldContext(setup, "");
			const RenderSnapshot off = ExtractSceneView(host);
			CHECK(off.Meshes.size() == 2); // the quay and the unsaved cube
			CHECK(off.Lights.empty());
		}

		// Decision 3G and the W50.2 record (gpu): with the context on, the world's tab draws its island (its scene view's dynamic
		// and static items grow by the island's) and a click on the island selects its anchor, while the game view's image stays
		// byte-identical: the context is the scene view's alone.
		TEST_CASE("EditorHostViewports: context islands render in the scene view and leave its other images unchanged" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::AutomationFixture setup("HostWorldContextGpu");
			EditorContext& editor = setup.GetEditor();
			const UUID landfall = MakeWorldAndIsland(setup);
			editor.GetViewportState().SetOptions({ .Grid = false, .Icons = false });
			REQUIRE(editor.GetUiState().SetPanelOpen(EditorPanel::SceneViewport, true).has_value());
			REQUIRE(editor.GetUiState().SetPanelOpen(EditorPanel::GameViewport, true).has_value());
			{
				ContextGpuHarness harness(gpu, editor);
				EditorHostViewports& host = harness.GetHost();
				host.SetRectangle(ViewportView::Scene, { .Size = glm::vec2(96, 64) });
				host.SetRectangle(ViewportView::Game, { .Size = glm::vec2(80, 80) });
				uint64_t frame = 0;
				REQUIRE(harness.Frame(frame++).has_value());
				REQUIRE(harness.Frame(frame++).has_value());
				const RenderStats sceneAlone = harness.GetStats(ViewportView::Scene);
				const std::vector<std::byte> sceneImage = harness.ReadImage(ViewportView::Scene);
				const std::vector<std::byte> gameImage = harness.ReadImage(ViewportView::Game);
				CHECK(sceneAlone.DynamicItems == 1);
				CHECK(sceneAlone.StaticItems == 0);

				SetWorldContext(setup, WorldPath);
				REQUIRE(harness.Frame(frame++).has_value());
				REQUIRE(harness.Frame(frame++).has_value());
				const RenderStats sceneContext = harness.GetStats(ViewportView::Scene);
				CHECK(sceneContext.DynamicItems == 2);
				CHECK(sceneContext.StaticItems == 1);
				CHECK(sceneContext.StaticCells == 1);
				const bool sceneChanged = harness.ReadImage(ViewportView::Scene) != sceneImage;
				CHECK(sceneChanged);
				const bool gameUnchanged = harness.ReadImage(ViewportView::Game) == gameImage;
				CHECK(gameUnchanged);

				// A click on the quay, at the view's centre, selects Landfall in the world's tab.
				const EditorViewportImage image = host.GetImage(ViewportView::Scene);
				const EditorViewportClick click{ .View = ViewportView::Scene,
					.Pixel = { image.Width / 2, image.Height / 2 },
					.FrameIndex = frame,
					.SceneRevision = image.SceneRevision,
					.Sequence = 1,
					.ViewGeneration = image.Generation };
				REQUIRE(harness.Frame(frame++, click).has_value());
				for (int wait = 0; wait < 3; ++wait)
					REQUIRE(harness.Frame(frame++).has_value());
				CHECK(editor.GetSelectionTarget() == SceneTarget::Edit);
				CHECK(std::vector<UUID>(editor.GetSelection().begin(), editor.GetSelection().end()) == std::vector<UUID>{ landfall });

				// The W50.2 review, finding 6a: the static Rock, framed at the view's centre, is a static context item; a click on it
				// also selects Landfall.
				REQUIRE(editor.SetSelection({}, SceneTarget::Edit).has_value());
				const auto clickCentre = [&harness, &host, &frame](uint64_t sequence)
				{
					REQUIRE(harness.Frame(frame++).has_value());
					REQUIRE(harness.Frame(frame++).has_value());
					const EditorViewportImage shown = host.GetImage(ViewportView::Scene);
					const EditorViewportClick centre{ .View = ViewportView::Scene,
						.Pixel = { shown.Width / 2, shown.Height / 2 },
						.FrameIndex = frame,
						.SceneRevision = shown.SceneRevision,
						.Sequence = sequence,
						.ViewGeneration = shown.Generation };
					REQUIRE(harness.Frame(frame++, centre).has_value());
					for (int wait = 0; wait < 3; ++wait)
						REQUIRE(harness.Frame(frame++).has_value());
				};
				ExplicitRenderCamera rockView;
				rockView.Position = { 3.0f, 0.0f, 6.0f };
				rockView.Target = { 3.0f, 0.0f, 0.0f };
				REQUIRE(editor.GetViewportState().SetCamera(rockView));
				clickCentre(2);
				CHECK(std::vector<UUID>(editor.GetSelection().begin(), editor.GetSelection().end()) == std::vector<UUID>{ landfall });

				// Finding 6b: in the island's tab the world's sea is context, which a click selects nothing of: the selection empties.
				REQUIRE(setup.Call("scene.open", Json{ { "path", IslandPath }, { "keepOpen", true } }));
				const UUID quay = editor.GetScene().FindEntityByPath("/Quay").GetUUID();
				REQUIRE(quay.IsValid());
				REQUIRE(editor.SetSelection({ quay }, SceneTarget::Edit).has_value());
				ExplicitRenderCamera seaView;
				seaView.Position = { 0.0f, -20.0f, 6.0f };
				seaView.Target = { 0.0f, -20.0f, 0.0f };
				REQUIRE(editor.GetViewportState().SetCamera(seaView));
				clickCentre(3);
				CHECK(editor.GetSelection().empty());
			}
		}
	}

}
