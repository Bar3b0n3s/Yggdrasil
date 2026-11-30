#include "EditorPCH.h"
#include "Editor/Private/EditorHostViewports.h"

#include "Editor/Ui/UiPreview.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Viewport/EditorGrid2D.h"
#include "EditorCore/Viewport/GizmoController.h"
#include "Engine/App/EngineContext.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Graphics/GpuOutOfMemory.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/RenderContext.h"
#include "Engine/ImGui/ImGuiRenderer.h"
#include "Engine/Platform/GlfwLibrary.h"
#include "Engine/Platform/Window.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/RenderContextExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SpritePicking.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>
#include <string>
#include <utility>

namespace Engine {

	namespace Utils {

		// M24 (Docs/Decisions/0035-m24-contract.md decision 18, the coordinate audit): where Dear ImGui's coordinates start in
		// the main window's client area. With platform windows on they are the desktop's, so the main window's client area
		// starts at the main viewport's position; without them the main viewport is at (0, 0). A native window event's cursor
		// position is relative to the client area, while the views' rectangles are in Dear ImGui's coordinates.
		[[nodiscard]] static glm::vec2 GetUiOrigin()
		{
			if (ImGui::GetCurrentContext() == nullptr)
				return glm::vec2(0.0f);
			const ImVec2 origin = ImGui::GetMainViewport()->Pos;
			return glm::vec2(origin.x, origin.y);
		}

	}

	EditorHostViewports::EditorHostViewports(EditorContext& editor, GizmoController& gizmos)
		: m_Editor(editor), m_Gizmos(gizmos)
	{
	}
	EditorHostViewports::~EditorHostViewports()
	{
		Retire();
	}
	size_t EditorHostViewports::Index(ViewportView view)
	{
		return view == ViewportView::Game ? 1 : 0;
	}
	Status EditorHostViewports::Initialize(GraphicsDevice& device, SceneRendererPipelines& pipelines, GpuResourceCache& cache, ImGuiRenderer& imgui)
	{
		for (View& view : m_Views)
		{
			ENGINE_TRY_ASSIGN(view.Renderer, SceneRenderer::Create(device, pipelines, cache, m_Editor.GetAssets(), { .Width = 640, .Height = 360 }));
			view.HoldsSceneResources = false;
		}
		m_Device = &device;
		m_Pipelines = &pipelines;
		m_Cache = &cache;
		m_ImGui = &imgui;
		// After the ImGui renderer and the views' renderers: released before them (GpuRecreation.h).
		m_Recreation = device.GetRecreation().Register({
			.Name = "EditorHostViewports",
			.Release = [this]()
		{
			ReleaseGpuObjects();
		},
			.Recreate = {},
		});
		return {};
	}
	void EditorHostViewports::ReleaseGpuObjects()
	{
		// The recovery releases everything, so the lost frame's trim is not needed.
		m_TrimAfterSubmission = false;
		for (View& view : m_Views)
		{
			// The renderer resolves its own pending picks as cancelled in its release; the host's tickets, its queued click
			// and its recorded frame name a submission that never completes.
			view.Queued.reset();
			view.Pending.clear();
			view.Recorded = false;
			if (m_ImGui && view.Image.Texture != 0)
			{
				m_ImGui->RemoveTexture(view.Image.Texture);
				++m_Withdrawals;
			}
			view.Image = {};
			view.Sprites.clear();
			view.Tilemaps.clear();
			view.ContextPicks.clear();
			view.RegisteredTexture = nullptr;
			view.HoldsSceneResources = false;
		}
	}
	void EditorHostViewports::Cancel(View& view)
	{
		if (view.Renderer)
			view.Renderer->CancelPicks();
		view.Queued.reset();
		view.Pending.clear();
	}
	void EditorHostViewports::Invalidate()
	{
		for (View& view : m_Views)
		{
			Cancel(view);
			view.Source = nullptr;
		}
		m_Gizmos.Cancel();
		SetGameInputFocused(false);
	}
	void EditorHostViewports::Retire()
	{
		m_Recreation.Reset();
		m_TrimAfterSubmission = false;
		for (View& view : m_Views)
		{
			Cancel(view);
			if (m_ImGui && view.Image.Texture != 0)
			{
				m_ImGui->RemoveTexture(view.Image.Texture);
				++m_Withdrawals;
			}
			view.Image = {};
			view.RegisteredTexture = nullptr;
			view.Renderer.reset();
			view.HoldsSceneResources = false;
		}
		m_ImGui = nullptr;
		m_Device = nullptr;
		m_Pipelines = nullptr;
		m_Cache = nullptr;
	}
	void EditorHostViewports::SetUnavailable()
	{
		Invalidate();
		m_Unavailable = true;
		for (size_t i = 0; i < m_Views.size(); ++i)
		{
			View& view = m_Views[i];
			if (m_ImGui && view.Image.Texture != 0)
			{
				m_ImGui->RemoveTexture(view.Image.Texture);
				++m_Withdrawals;
			}
			view.Image = {};
			view.RegisteredTexture = nullptr;
			const Status status = m_Editor.GetViewportState().SetPixelSize(i == 0 ? ViewportView::Scene : ViewportView::Game, glm::uvec2(0));
			ENGINE_VERIFY(status.has_value(), "valid viewport extent");
		}
	}
	void EditorHostViewports::SetAvailable()
	{
		m_Unavailable = false;
	}
	Status EditorHostViewports::ForceGameView()
	{
		// A native window displays the panels the user arranged; only a headless window (or none, in process) has no
		// Game panel on screen to decide for.
		if (m_Editor.GetEngine().GetWindow() != nullptr && GlfwLibrary::GetMode() != WindowMode::Headless)
			return MakeError(ErrorCode::InvalidState, "the Game view is forced only in a headless editor (--headless-game-view needs --headless): a windowed editor renders the Game view its panel displays");
		m_GameForced = true;
		return {};
	}
	std::optional<glm::uvec2> EditorHostViewports::GetTargetSize(size_t index) const
	{
		if (!m_Editor.HasProject())
			return std::nullopt;
		// A forced Game view (--headless-game-view) renders at the size lockstep and replay sessions use as view coordinates,
		// or at the fixed game resolution when one is set, whatever its panel does; at most 8192 pixels a side, as a panel.
		if (index == 1 && m_GameForced)
		{
			const glm::uvec2 resolution = m_Editor.GetViewportState().GetGameResolution();
			return glm::min(resolution.x != 0 ? resolution : GetDeterministicViewSize(m_Editor.GetProject().GetSettings().Window), glm::uvec2(8192));
		}
		const auto panel = index == 0 ? EditorPanel::SceneViewport : EditorPanel::GameViewport;
		const auto panels = m_Editor.GetUiState().GetOpenPanels();
		if (std::ranges::find(panels, panel) == panels.end())
			return std::nullopt;
		return m_Views[index].RequestedSize;
	}
	bool EditorHostViewports::IsLayoutReady() const
	{
		for (size_t i = 0; i < m_Views.size(); ++i)
		{
			const std::optional<glm::uvec2> size = GetTargetSize(i);
			if (!size.has_value())
				continue;
			const View& view = m_Views[i];
			// A size that ran out of memory renders at the size the view stays at (M18, C18.4 decision 44).
			const bool atFailedSize = view.FailedSize == *size && view.Renderer != nullptr && view.Image.Width == view.Renderer->GetWidth()
				&& view.Image.Height == view.Renderer->GetHeight();
			if (!atFailedSize && (size->x != view.Image.Width || size->y != view.Image.Height))
				return false;
		}
		return true;
	}
	SceneRenderer* EditorHostViewports::GetRenderer(ViewportView view) const
	{
		return m_Views[Index(view)].Renderer.get();
	}
	EditorViewportImage EditorHostViewports::GetImage(ViewportView view) const
	{
		return m_Views[Index(view)].Image;
	}
	void EditorHostViewports::SetRectangle(ViewportView view, const EditorViewportRect& rectangle)
	{
		glm::uvec2 size(0);
		const ImVec2 scale = ImGui::GetCurrentContext() != nullptr ? ImGui::GetIO().DisplayFramebufferScale : ImVec2(1.0f, 1.0f);
		if (std::isfinite(rectangle.Size.x) && std::isfinite(rectangle.Size.y) && rectangle.Size.x > 0 && rectangle.Size.y > 0
			&& std::isfinite(scale.x) && std::isfinite(scale.y) && scale.x > 0 && scale.y > 0)
		{
			size = glm::uvec2(static_cast<uint32_t>(std::clamp(std::floor(rectangle.Size.x * scale.x), 1.0f, 8192.0f)),
				static_cast<uint32_t>(std::clamp(std::floor(rectangle.Size.y * scale.y), 1.0f, 8192.0f)));
			if (view == ViewportView::Game && m_Editor.GetViewportState().GetGameResolution().x != 0)
				size = m_Editor.GetViewportState().GetGameResolution();
			// M22 (decision 33): the UI preview renders the scene view at the game frame, which its panel letterboxes.
			if (view == ViewportView::Scene)
				size = GetUiPreviewRenderSize(m_Editor).value_or(size);
		}
		if (view == ViewportView::Game)
			m_GameRectangle = rectangle;
		// A view without area is not interactive (ADR 0018): a gizmo drag in it ends without writing anything.
		if (view == ViewportView::Scene && size == glm::uvec2(0) && m_Gizmos.IsDragging())
			m_Gizmos.Cancel();
		View& state = m_Views[Index(view)];
		if (state.RequestedSize != size)
			Cancel(state);
		state.RequestedSize = size;
	}
	Status EditorHostViewports::ConfigureSceneSnapshot(RenderSnapshot& snapshot, const EditorViewportOptions& options, std::span<const UUID> selection)
	{
		snapshot.Flags = RenderViewFlags::EditorOverlays | RenderViewFlags::Picking;
		// The 2D mode's grid lies in z = 0, which Extract draws itself (EditorGrid2D); the renderer's grid lies in y = 0.
		if (options.Grid && !options.Mode2D)
			snapshot.Flags |= RenderViewFlags::Grid;
		if (options.Colliders)
			snapshot.Flags |= RenderViewFlags::Colliders;
		if (options.Icons)
			snapshot.Flags |= RenderViewFlags::Icons;
		if (options.Wireframe)
			snapshot.Flags |= RenderViewFlags::Wireframe;
		// M30 (Docs/Decisions/0045-m30-navigation.md decision 12): the baked navigation mesh, which the annotations draw.
		if (options.NavMesh)
			snapshot.Flags |= RenderViewFlags::Navigation;
		if (!selection.empty())
			snapshot.Flags |= RenderViewFlags::Selection;
		snapshot.SelectedEntities.assign(selection.begin(), selection.end());
		return {};
	}
	PlaySession* EditorHostViewports::GetShownSession(ViewportView view) const
	{
		PlaySession* session = m_Editor.GetPlay().GetSession();
		if (session == nullptr || (view == ViewportView::Scene && !m_Editor.ShowsPlayScene()))
			return nullptr;
		return session;
	}
	Result<RenderSnapshot> EditorHostViewports::Extract(ViewportView view, uint32_t width, uint32_t height)
	{
		PlaySession* session = GetShownSession(view);
		const Scene* preview = view == ViewportView::Scene ? m_Gizmos.GetPreviewScene() : nullptr;
		const Scene* scene = preview ? preview : session ? &session->GetScene()
			: m_Editor.HasScene()                        ? &m_Editor.GetScene()
														 : nullptr;
		if (!scene)
			return RenderSnapshot{};
		RenderExtractionRequest request{ .Camera = view == ViewportView::Scene ? RenderCameraSource::Explicit : RenderCameraSource::Primary,
			.ExplicitCamera = m_Editor.GetSceneViewCamera(),
			.Width = width,
			.Height = height };
		// Only the scene view picks (SceneViewportPanel); the game view renders like the game, without an EntityId target.
		request.Flags = RenderViewFlags::None;
		RenderSnapshot options;
		if (view == ViewportView::Scene)
		{
			const SceneTarget target = session ? SceneTarget::Play : SceneTarget::Edit;
			const std::span<const UUID> selected = m_Editor.GetSelectionTarget() == target ? m_Editor.GetSelection() : std::span<const UUID>();
			ENGINE_TRY(ConfigureSceneSnapshot(options, m_Editor.GetViewportState().GetOptions(), selected));
			request.Flags = options.Flags;
			request.SelectedEntities = std::move(options.SelectedEntities);
		}
		// M22 (decision 33): the UI preview frames the scene as the game does, through its primary camera.
		const bool uiPreview = view == ViewportView::Scene && ConfigureUiPreviewRequest(m_Editor, request);
		if (m_Editor.HasProject())
		{
			const auto& rendering = m_Editor.GetProject().GetSettings().Rendering;
			request.Quality = { .ShadowMapSize = rendering.ShadowMapSize,
				.SsaoHalfResolution = rendering.SsaoHalfResolution,
				.MaxShadedLights = rendering.MaxShadedLights,
				.SsrHalfResolution = rendering.SsrHalfResolution };
			// M21 (decision 4): sprites sort in the project's layers, in edit and in play (ExtractView takes the request as it is).
			request.SortingLayers = GetSortingLayers();
		}
		if (!session && !preview)
			TransformSystem::Update(m_Editor.GetScene());
		ENGINE_TRY_ASSIGN(RenderSnapshot snapshot, session && !preview ? session->ExtractView(request) : ExtractRenderSnapshot(*scene, request));
		snapshot.SceneRevision = scene->GetRevision();
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G): the world context around an edit scene.
		m_ExtractedContextPicks.clear();
		if (view == ViewportView::Scene && !session && !uiPreview)
			AppendWorldContext(snapshot, *scene, request);
		if (view == ViewportView::Scene && !uiPreview)
		{
			snapshot.DebugView = m_Editor.GetViewportState().GetDebugView();
			// M21 (decision 14): the 2D mode's grid, in the plane z = 0 (ConfigureSceneSnapshot leaves the ground grid off).
			const EditorViewportOptions& sceneOptions = m_Editor.GetViewportState().GetOptions();
			if (sceneOptions.Mode2D && sceneOptions.Grid && snapshot.HasCamera)
				ENGINE_TRY(AppendEditorGrid2D(snapshot.Camera, snapshot.DebugDraw));
		}
		if (m_Editor.HasProject())
		{
			const auto& physics = m_Editor.GetProject().GetSettings().Physics;
			ENGINE_TRY_ASSIGN(const PhysicsLayerTable layers, PhysicsLayerTable::Create(physics.Layers, physics.Collisions));
			ENGINE_TRY(AppendRenderAnnotations(*scene, m_Editor.GetAssets(), layers, session && !preview ? &session->GetPhysics() : nullptr, snapshot,
				session && !preview ? session->GetPhysics2D() : nullptr));
		}
		return snapshot;
	}
	void EditorHostViewports::AppendWorldContext(RenderSnapshot& snapshot, const Scene& viewScene, const RenderExtractionRequest& request)
	{
		const std::string& context = m_Editor.GetViewportState().GetOptions().WorldContext;
		const Result<VfsPath> worldPath = VfsPath::Create("project", context);
		if (context.empty() || !m_Editor.HasProject() || !worldPath)
		{
			ReleaseContextPreviews();
			return;
		}
		const AssetRegistry& registry = m_Editor.GetAssets().GetRegistry();
		// The scene asset registered for `path`, the null handle for none.
		const auto findSceneAsset = [&registry](const VfsPath& path)
		{
			const AssetRecord* record = registry.FindBySourcePath(path);
			const bool scene = record != nullptr && record->Metadata.Kind == AssetMetaKind::Asset && record->Metadata.Type == AssetType::Scene;
			return scene ? record->Metadata.Handle : AssetHandle();
		};
		// The open tab holding the file `path`, its world matrices brought up to date; null when none does.
		const auto findOpen = [this](const VfsPath& path) -> const Scene*
		{
			const OpenSceneId id = m_Editor.FindOpenScene(path);
			Scene* open = id != NoOpenScene ? m_Editor.FindScene(id) : nullptr;
			if (open != nullptr)
				static_cast<void>(TransformSystem::Update(*open));
			return open;
		};
		// A stale context (a path that no longer names a scene of the project: moved, deleted) draws nothing and picks nothing.
		const AssetHandle worldAsset = findSceneAsset(*worldPath);
		if (!worldAsset.IsValid())
		{
			ReleaseContextPreviews();
			return;
		}
		const std::optional<VfsPath>& activePath = m_Editor.GetScenePath();
		const bool activeIsWorld = activePath.has_value() && *activePath == *worldPath;
		const AssetHandle activeAsset = activePath.has_value() ? findSceneAsset(*activePath) : AssetHandle();
		std::set<AssetHandle> drawn; // the previews this extraction draws: the others go
		const auto findIsland = [this, &registry, &findOpen, &drawn, activeAsset](AssetHandle handle) -> const Scene*
		{
			const AssetRecord* record = handle.IsValid() ? registry.Find(handle) : nullptr;
			if (record == nullptr || record->Metadata.Kind != AssetMetaKind::Asset || record->Metadata.Type != AssetType::Scene || handle == activeAsset)
				return nullptr;
			if (const Scene* open = findOpen(record->SourcePath))
				return open;
			drawn.insert(handle);
			return FindContextPreview(handle);
		};
		const Scene* world = activeIsWorld ? &viewScene : findOpen(*worldPath);
		if (world == nullptr)
		{
			drawn.insert(worldAsset);
			world = FindContextPreview(worldAsset);
		}
		std::vector<RenderContextScene> plan;
		if (world != nullptr)
			plan = PlanRenderContext(*world, worldAsset, activeIsWorld, activeAsset, findIsland);
		std::erase_if(m_ContextPreviews, [&drawn](const auto& entry)
		{
			return !drawn.contains(entry.first);
		});
		if (plan.empty())
			return;
		m_ExtractedContextPicks = AppendRenderContext(snapshot, viewScene, plan, request).Picks;
	}
	const Scene* EditorHostViewports::FindContextPreview(AssetHandle handle)
	{
		EditorAssetManager& assets = m_Editor.GetAssets();
		Result<AssetRef<Asset>> loaded = assets.Load(handle);
		// Kept while its asset is the loaded one (or while it still fails to load).
		const auto found = m_ContextPreviews.find(handle);
		if (found != m_ContextPreviews.end() && (loaded ? found->second.Source == *loaded : found->second.Source == nullptr))
			return found->second.SceneObject.get();
		if (found == m_ContextPreviews.end() && m_ContextPreviews.size() >= MaxWorldContextPreviews)
		{
			if (!std::exchange(m_ContextBoundWarned, true))
				ENGINE_WARN("The world context draws at most {} scenes that no tab holds open: '{}' and the scenes after it are not drawn", MaxWorldContextPreviews,
					assets.GetReferencePath(handle));
			return nullptr;
		}
		ContextPreview& preview = m_ContextPreviews[handle];
		preview.Source = loaded ? *loaded : nullptr;
		preview.SceneObject.reset();
		const std::string path = assets.GetReferencePath(handle);
		if (!loaded)
		{
			ENGINE_WARN("The world context leaves out '{}': {}", path, loaded.error());
			return nullptr;
		}
		const AssetRef<SceneData> data = AssetCast<SceneData>(*loaded);
		if (data == nullptr || data->Document == nullptr)
		{
			ENGINE_WARN("The world context leaves out '{}': it is not a scene", path);
			return nullptr;
		}
		SceneSpecification specification;
		specification.Name = path;
		specification.Registry = &m_Editor.GetTypeRegistry();
		specification.IdGenerator = &m_ContextIds;
		Scope<Scene> scene = Scene::Create(specification);
		LoadOptions options;
		options.Mode = LoadMode::Repair;
		options.RepairIdGenerator = &m_ContextIds;
		options.SourcePath = path;
		LoadReport report;
		if (const Status read = SceneSerializer::FromJson(*scene, *data->Document, options, report); !read)
		{
			ENGINE_WARN("The world context leaves out '{}': {}", path, read.error());
			return nullptr;
		}
		static_cast<void>(TransformSystem::Update(*scene));
		preview.SceneObject = std::move(scene);
		return preview.SceneObject.get();
	}
	void EditorHostViewports::ReleaseContextPreviews()
	{
		m_ContextPreviews.clear();
		m_ContextBoundWarned = false;
	}
	Status EditorHostViewports::RequestPick(const EditorViewportClick& click)
	{
		if (click.View != ViewportView::Scene && click.View != ViewportView::Game)
			return MakeError(ErrorCode::InvalidArgument, "Unknown viewport");
		View& view = m_Views[Index(click.View)];
		if (!view.Renderer || view.Image.Texture == 0 || !view.Image.Picking)
			return MakeError(ErrorCode::Unsupported, "This viewport has no picking image");
		const EditorViewportImage& image = view.Image;
		if (click.FrameIndex != image.FrameIndex || click.SceneRevision != image.SceneRevision || click.ViewGeneration != image.Generation
			|| click.Sequence <= view.LatestSequence || image.Generation != view.Renderer->GetViewGeneration())
			return MakeError(ErrorCode::Conflict, "The clicked image is no longer current");
		if (click.Pixel.X >= image.Width || click.Pixel.Y >= image.Height)
			return MakeError(ErrorCode::InvalidArgument, "The click is outside the image");
		view.LatestSequence = click.Sequence;
		view.Queued = click;
		return {};
	}
	Status EditorHostViewports::Poll(View& view, ViewportView kind, uint64_t frameIndex)
	{
		for (auto item = view.Pending.begin(); item != view.Pending.end();)
		{
			auto result = view.Renderer->PollPick(item->Ticket, frameIndex);
			if (!result)
			{
				if (result.error().GetCode() != ErrorCode::Cancelled && result.error().GetCode() != ErrorCode::NotFound)
					return std::unexpected(std::move(result).error());
				item = view.Pending.erase(item);
				continue;
			}
			if (!result->has_value())
			{
				++item;
				continue;
			}
			const PickResult picked = **result;
			const EditorViewportClick click = item->Click;
			const UUID sprite = item->Sprite;
			const std::map<UUID, UUID> contextPicks = std::move(item->ContextPicks);
			item = view.Pending.erase(item);
			// The scene the view shows (GetShownSession), which the pick's image rendered: a pick in another open scene's tab
			// while a session plays selects in that tab's edit scene.
			PlaySession* session = GetShownSession(kind);
			Scene* scene = session ? &session->GetScene() : m_Editor.HasScene() ? &m_Editor.GetScene()
																				: nullptr;
			// M21's milestone review: a play scene's revision moves with its ticks (a playing SpriteAnimator, scripts' proxy
			// writes), and the pick resolves against the clicked image itself (its sprites, tilemaps and PickTable), so only an
			// edit scene's revision makes a completed pick stale; the hit must still exist either way.
			if (!scene || scene != view.Source || (session == nullptr && scene->GetRevision() != picked.SceneRevision)
				|| picked.Sequence != view.LatestSequence || picked.FrameIndex != click.FrameIndex || picked.SceneRevision != click.SceneRevision
				|| picked.ViewGeneration != view.Renderer->GetViewGeneration())
				continue;
			const SceneTarget target = session ? SceneTarget::Play : SceneTarget::Edit;
			// M21 (decision 14): the sprite the pixel showed in the clicked image first; the mesh the GPU pick read only when it
			// showed none. M50 (decision 3G): a static item of the world context names its scene's entity, which selects what the
			// clicked image's context gives it (the anchor in the world's tab, nothing in an island's); a dynamic one's pick id is
			// its anchor's already, or none.
			UUID hit = sprite.IsValid() ? sprite : picked.Entity;
			if (const auto context = contextPicks.find(hit); !sprite.IsValid() && context != contextPicks.end())
				hit = context->second;
			std::vector<UUID> selection;
			if (hit.IsValid())
			{
				if (!scene->FindEntityByID(hit))
					continue;
				if (click.ExtendSelection && m_Editor.GetSelectionTarget() == target)
					selection.assign(m_Editor.GetSelection().begin(), m_Editor.GetSelection().end());
				if (std::ranges::find(selection, hit) == selection.end())
					selection.push_back(hit);
			}
			ENGINE_TRY(m_Editor.SetSelection(selection, target));
		}
		return {};
	}
	Result<UUID> EditorHostViewports::PickSpriteAt(const View& view, const EditorViewportClick& click) const
	{
		if (view.Sprites.empty() && view.Tilemaps.empty())
			return UUID();
		// The pixel's ray through the displayed image's camera and the renderer's output mapping, as the GPU pick maps it; a
		// pixel of the letterbox shows no scene.
		ENGINE_TRY_ASSIGN(const std::optional<RenderRayInterval> ray, ComputeOutputPixelRayInterval(view.Image.Camera, view.Renderer->GetOutputMapping(), click.Pixel.X, click.Pixel.Y));
		if (!ray)
			return UUID();
		const SpritePickRequest request{ .Ray = ray->Ray, .MaxDistance = ray->MaxDistance, .MinDistance = ray->MinDistance };
		ENGINE_TRY_ASSIGN(const std::optional<SceneRaycastHit> hit, PickSprite(view.Sprites, view.Tilemaps, m_Editor.GetAssets(), request));
		return hit ? hit->Entity : UUID();
	}
	std::vector<std::string> EditorHostViewports::GetSortingLayers() const
	{
		if (!m_Editor.HasProject())
			return {};
		return m_Editor.GetProject().GetSettings().SortingLayers.Layers;
	}
	Status EditorHostViewports::Render(RenderContext& context, ViewportCapture* capture)
	{
		if (m_Device == nullptr)
			return {};
		PlaySession* session = m_Editor.GetPlay().GetSession();
		const bool sceneChanged = m_ShownScenes.Update(m_Editor.HasScene() ? &m_Editor.GetScene() : nullptr,
			session ? &session->GetScene() : nullptr, m_Editor.GetEngine().GetEventLog());
		// M50: a scene opened, closed or activated (a project's close closes every scene), or play started or stopped: the world
		// context's previews go, and the next Extract makes those it draws again.
		if (sceneChanged)
			ReleaseContextPreviews();
		// One view's failure (a partial render error, an extraction or pick failure) never keeps the other from rendering.
		std::optional<Error> failure;
		for (size_t i = 0; i < m_Views.size(); ++i)
		{
			Status rendered = RenderView(i, context, sceneChanged, capture);
			if (rendered)
				continue;
			// A Gpu error comes first: the host trims for it after the frame (M18, C18.4 decision 44).
			if (!failure || (failure->GetCode() != ErrorCode::Gpu && rendered.error().GetCode() == ErrorCode::Gpu))
				failure = std::move(rendered).error();
		}
		// M18 (C18.4, decision 44): a view whose lazily created target or binding set ran out of memory (a Gpu error on a
		// device that is not lost) asks for one trim after the frame's submission (Submitted), however many views failed.
		m_TrimAfterSubmission = failure.has_value() && IsGpuOutOfMemory(*failure, *m_Device);
		return failure ? Status(std::unexpected(std::move(*failure))) : Status{};
	}
	Status EditorHostViewports::RenderView(size_t index, RenderContext& context, bool sceneChanged, ViewportCapture* capture)
	{
		View& view = m_Views[index];
		const ViewportView kind = index == 0 ? ViewportView::Scene : ViewportView::Game;
		const glm::uvec2 size = GetTargetSize(index).value_or(glm::uvec2(0));
		if (size.x == 0 || size.y == 0)
		{
			if (view.Image.Texture != 0)
			{
				m_ImGui->RemoveTexture(view.Image.Texture);
				Cancel(view);
			}
			view.Image = {};
			view.Sprites.clear();
			view.Tilemaps.clear();
			view.ContextPicks.clear();
			view.RegisteredTexture = nullptr;
			// A hidden view renders nothing, so its renderer would never drop the bindings that keep the previous scene's
			// textures alive (they go one render after their last use): release it and recreate it when displayed again.
			if (sceneChanged && view.HoldsSceneResources)
			{
				Cancel(view);
				view.Renderer.reset();
				view.HoldsSceneResources = false;
				view.Source = nullptr;
			}
			return m_Editor.GetViewportState().SetPixelSize(kind, glm::uvec2(0));
		}
		if (!view.Renderer)
		{
			ENGINE_TRY_ASSIGN(view.Renderer, SceneRenderer::Create(*m_Device, *m_Pipelines, *m_Cache, m_Editor.GetAssets(), { .Width = size.x, .Height = size.y }));
			view.FailedSize = glm::uvec2(0);
			view.History.Reset();
		}
		// M26 (decision 10): a shown scene replaced, or a session started or stopped, starts the view's history afresh.
		if (sceneChanged)
			view.History.Reset();
		// M18 (C18.4, decision 44): a new size is a request. When it runs out of memory after the renderer's trim and retry,
		// the view goes on at its previous size, shown scaled into the panel, and the size is asked for again only once the
		// requested size changes. Resizing cancels the renderer's picks (a new generation), as the size check below would.
		if (size != view.FailedSize)
		{
			const Status resized = view.Renderer->Resize(size.x, size.y);
			if (!resized)
			{
				if (resized.error().GetCode() != ErrorCode::OutOfMemory)
					return resized;
				ENGINE_WARN("The {} view stays at {}x{}: its {}x{} targets could not be created: {}", kind == ViewportView::Scene ? "scene" : "game",
					view.Renderer->GetWidth(), view.Renderer->GetHeight(), size.x, size.y, resized.error());
				view.FailedSize = size;
			}
			else
			{
				view.FailedSize = glm::uvec2(0);
			}
		}
		const glm::uvec2 rendered(view.Renderer->GetWidth(), view.Renderer->GetHeight());
		ENGINE_TRY_ASSIGN(RenderSnapshot snapshot, Extract(kind, rendered.x, rendered.y));
		PlaySession* session = GetShownSession(kind);
		const Scene* source = session ? &session->GetScene() : m_Editor.HasScene() ? &m_Editor.GetScene()
																				   : nullptr;
		// Cancel before polling: a proportional resize keeps the camera matrices equal, but the old pixel no longer
		// identifies the image about to be rendered. A Resize above has already cancelled the renderer's picks and
		// incremented its generation; this cancels the view's queued and pending clicks too. M21's milestone review: an edit
		// scene's new revision cancels them, a play scene's does not (its ticks move it, and Poll resolves the pick against
		// the clicked image), while a shown scene replaced or a session started or stopped (sceneChanged, which also sees
		// one at the same address) always does.
		if (view.Image.Width != rendered.x || view.Image.Height != rendered.y || view.Source != source || sceneChanged
			|| (session == nullptr && view.Image.SceneRevision != snapshot.SceneRevision) || view.Image.Camera.View != snapshot.Camera.View
			|| view.Image.Camera.Projection != snapshot.Camera.Projection || view.Flags != snapshot.Flags || m_Gizmos.IsDragging())
			Cancel(view);
		view.Source = source;
		view.Flags = snapshot.Flags;
		ENGINE_TRY(Poll(view, kind, context.FrameIndex));
		// M26 (decision 10): the view's temporal inputs, its delta time the seconds since its previous render (presentation
		// only: auto-exposure's adaptation). A capture's frame renders the capture's warm-up instead (the milestone review):
		// its history reset, the warm-up's renders submitted on their own, and this render its last, at delta time 0.
		const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		const double elapsed = view.LastRenderSeconds.has_value() ? std::max(now - *view.LastRenderSeconds, 0.0) : 0.0;
		view.LastRenderSeconds = now;
		Status warmed{};
		if (capture != nullptr)
			warmed = capture->RenderWarmup(*view.Renderer, view.History, snapshot);
		else
			view.History.Apply(snapshot, static_cast<float>(elapsed));
		snapshot.FrameIndex = context.FrameIndex;
		view.Recorded = true;
		view.HoldsSceneResources = true;
		Status recorded = view.Renderer->Render(*context.CommandList, snapshot);
		// M18 (C18.4, decision 44): a debug-view switch that ran out of memory recorded the view in the debug view its renderer
		// stayed on (the one it last rendered, or Lit when a shader reload or a recovery has dropped that one's pipelines),
		// which the renderer reported once; the setting goes back to that view, so the next frames do not try again, and a
		// later switch does.
		if (!recorded && recorded.error().GetCode() == ErrorCode::OutOfMemory)
		{
			if (kind == ViewportView::Scene)
				ENGINE_TRY(m_Editor.GetViewportState().SetDebugView(view.Renderer->GetRenderedDebugView()));
			recorded = {};
		}
		nvrhi::ITexture* texture = view.Renderer->GetFinalTexture();
		if (texture != view.RegisteredTexture)
		{
			if (view.Image.Texture != 0)
				m_ImGui->RemoveTexture(view.Image.Texture);
			view.Image.Texture = m_ImGui->AddTexture(*texture);
			view.RegisteredTexture = texture;
		}
		view.Image.Width = rendered.x;
		view.Image.Height = rendered.y;
		view.Image.Generation = view.Renderer->GetViewGeneration();
		view.Image.FrameIndex = context.FrameIndex;
		view.Image.SceneRevision = snapshot.SceneRevision;
		view.Image.Camera = snapshot.Camera;
		view.Image.Picking = HasFlag(snapshot.Flags, RenderViewFlags::Picking);
		view.Image.Alpha = snapshot.Alpha;
		view.Sprites.assign(snapshot.Sprites.begin(), snapshot.Sprites.end());
		view.Tilemaps.assign(snapshot.Tilemaps.begin(), snapshot.Tilemaps.end());
		view.ContextPicks = std::exchange(m_ExtractedContextPicks, {});
		// A frame forced while minimized renders the images for the UI capture only (ADR 0018: screenshot captures do not
		// publish viewport extents); the views stay unavailable until the window is restored.
		if (!m_Unavailable)
			ENGINE_TRY(m_Editor.GetViewportState().SetPixelSize(kind, rendered));
		// A warm-up render's error is the view's after its own render, which shows the frame either way.
		return recorded ? warmed : recorded;
	}
	Status EditorHostViewports::Submitted(uint64_t frameIndex, uint64_t submissionId)
	{
		std::optional<Error> failure;
		for (View& view : m_Views)
		{
			if (!view.Renderer || !view.Recorded)
				continue;
			view.Renderer->OnSubmitted(frameIndex, submissionId);
			view.Recorded = false;
			if (!view.Queued)
				continue;
			const EditorViewportClick click = *view.Queued;
			view.Queued.reset();
			if (click.FrameIndex != frameIndex || click.ViewGeneration != view.Renderer->GetViewGeneration())
				continue;
			// A frame that lost the device ran nothing a pick could read, and the recovery's release cancels the view's picks:
			// the click is dropped, since a pick's objects cannot be created on the lost device, and that refusal is the loss,
			// not a failure to report (decision 28).
			if (m_Device != nullptr && m_Device->IsLost())
				continue;
			// M21 (decision 14): the sprite the clicked pixel shows, picked now among the sprites of the image the click names
			// (the frame just submitted rendered it), so the selection is the clicked sprite even if it moves on before the
			// GPU pick completes.
			const Result<UUID> sprite = PickSpriteAt(view, click);
			if (!sprite)
			{
				if (!failure)
					failure = sprite.error();
				continue;
			}
			const auto ticket = view.Renderer->RequestPick({ .X = click.Pixel.X, .Y = click.Pixel.Y, .FrameIndex = click.FrameIndex, .SceneRevision = click.SceneRevision, .Sequence = click.Sequence, .ViewGeneration = click.ViewGeneration });
			if (!ticket)
			{
				if (!failure && ticket.error().GetCode() != ErrorCode::Cancelled && ticket.error().GetCode() != ErrorCode::Conflict)
					failure = ticket.error();
				continue;
			}
			view.Pending.push_back({ .Ticket = *ticket, .Click = click, .Sprite = *sprite, .ContextPicks = view.ContextPicks });
		}
		// M18 (C18.4, decision 44): after the frame's submission and the views' notifications, the trim an out-of-memory view
		// render asked for. It waits for the device's last submission before any owner drops what it can rebuild, and does
		// nothing on a lost device.
		if (std::exchange(m_TrimAfterSubmission, false) && m_Device != nullptr)
			m_Device->TrimUnused();
		return failure ? Status(std::unexpected(*failure)) : Status{};
	}
	bool EditorHostViewports::IsCursorLocked() const
	{
		const Window* window = m_Editor.GetEngine().GetWindow();
		return window != nullptr && window->GetCursorMode() == CursorMode::Locked;
	}
	std::optional<Event> EditorHostViewports::ToGameEvent(const Event& event)
	{
		if (const auto* move = std::get_if<MouseMoveEvent>(&event))
			m_Pointer = move->Position;
		if (!m_GameFocused)
			return std::nullopt;
		// The window's cursor positions in the game rectangle's coordinates, Dear ImGui's (M24, decision 18).
		const glm::vec2 origin = Utils::GetUiOrigin();
		if (const auto* move = std::get_if<MouseMoveEvent>(&event))
		{
			const std::optional<glm::vec2> position =
				MapToViewCoordinates(move->Position + origin, m_GameRectangle.Min, m_GameRectangle.Size, m_GameRectangle.ImageSize);
			if (!position)
				return std::nullopt;
			return Event(MouseMoveEvent{ .Position = *position });
		}
		if (const auto* button = std::get_if<MouseButtonEvent>(&event))
		{
			// A press in the letterbox bars, or anywhere off the game image, is not a press on the game.
			if (button->Action == ButtonAction::Pressed && !IsCursorLocked() && (!m_Pointer || !ToViewportPixel(m_GameRectangle, *m_Pointer + origin)))
				return std::nullopt;
			return event;
		}
		if (std::holds_alternative<KeyEvent>(event) || std::holds_alternative<CharEvent>(event) || std::holds_alternative<MouseScrollEvent>(event)
			|| std::holds_alternative<GamepadEvent>(event))
			return event;
		return std::nullopt;
	}
	void EditorHostViewports::SetGameInputFocused(bool focused)
	{
		// Game keys must not also navigate ImGui, which can move focus away and synthesize game-key releases.
		// This also restores editor navigation when the view closes, the native window blurs or Play stops.
		if (ImGui::GetCurrentContext() != nullptr)
		{
			ImGuiIO& io = ImGui::GetIO();
			if (focused)
				io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
			else
				io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			// A Locked cursor's unbounded virtual position means nothing to the UI: presses must not land on other panels.
			if (focused && IsCursorLocked())
				io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
			else
				io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
		}
		const bool captured = focused && !m_GameFocused;
		if (m_GameFocused && !focused)
		{
			const EditorPlayController& play = m_Editor.GetPlay();
			if (Window* window = m_Editor.GetEngine().GetWindow(); window != nullptr && play.IsPlaying())
				window->SetCursorMode(CursorMode::Normal);
			// Native input never reaches a lockstep session (its owner injects all of its input), so a UI focus change
			// must not inject releases into it either.
			if (PlaySession* session = play.GetSession(); session != nullptr && !play.IsLiveInputSuppressed() && !session->IsLockstep())
				session->GetInput().QueueReleaseAll(session->GetTick());
		}
		m_GameFocused = focused;
		if (!captured)
			return;
		// The capturing press itself is not game input; the game's cursor starts where that press happened.
		std::optional<glm::vec2> pointer = m_Pointer;
		// Dear ImGui's position in the window's coordinates, which ToGameEvent takes (M24, decision 18).
		if (!pointer && ImGui::GetCurrentContext() != nullptr && ImGui::IsMousePosValid())
			pointer = glm::vec2(ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y) - Utils::GetUiOrigin();
		if (!pointer)
			return;
		if (const std::optional<Event> move = ToGameEvent(MouseMoveEvent{ .Position = *pointer }))
			m_Editor.GetPlay().OnInputEvent(*move, true);
	}

}
