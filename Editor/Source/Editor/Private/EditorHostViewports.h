#pragma once

#include "Editor/Viewport/EditorViewportHost.h"
#include "EditorCore/ShownSceneTracker.h"
#include "Engine/Asset/Asset.h"
#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Graphics/GpuRecreation.h"
#include "Engine/Platform/Events.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/TemporalHistory.h"
#include "Engine/Scene/NavigationDebugDraw.h"
#include "Engine/Scene/RenderContextExtraction.h"

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Engine {

	class EditorContext;
	class GizmoController;
	class ImGuiRenderer;
	class PlaySession;
	class Scene;
	class ViewportCapture;
	struct RenderContext;
	struct RenderExtractionRequest;

	// EditorApp-owned adapter. All services are borrowed, main-thread-only and outlive this adapter.
	// Each view owns its renderer and ImGui registration; Retire withdraws registrations before GPU teardown.
	// M18 (C18.3, Docs/Decisions/0029-m18-contract.md decisions 26 and 33): the views' ImGui texture keys are one owner of
	// the device's GPU objects ("EditorHostViewports", registered by Initialize after the ImGui renderer and the views'
	// renderers, so a recovery releases it first). Its Release removes both keys (counted as withdrawals) and forgets the
	// images, the queued and pending picks and the recorded frame, which never completes; the renderers release and recreate
	// themselves (SceneRenderer, the placement rule's place 2), and the next Render registers the recreated images again.
	//
	// M18 (C18.4, Docs/Decisions/0029-m18-contract.md decisions 42 and 44): out-of-memory after startup fails only its request.
	// A view whose new size runs out of memory after its renderer's trim and retry (SceneRenderer::Resize's OutOfMemory) goes
	// on rendering at its previous size, which its panel shows scaled into the view's area and maps clicks through (the
	// image's size is the rendered size), with one Warn line per failed size; the size is asked for again only once the
	// view's size changes. A debug-view switch whose pipelines run out of memory (Render's OutOfMemory) sets the scene view's
	// debug-view setting back to the mode its renderer stayed on (SceneRenderer::GetRenderedDebugView), so the next frames do
	// not try again. A view's per-frame render that runs out of memory (a lazily created target or binding set) is trimmed
	// for once after the frame's submission (Submitted), and the next frame renders again.
	//
	// M20 (Docs/Decisions/0031-m20-contract.md decisions 13 and 23): the views show the active open scene. The Scene view shows
	// its edit scene, or the play scene while the editor shows it (EditorContext::ShowsPlayScene: the active tab is the played
	// scene, or a test run owns the editor); the Game view shows a running session's play scene whatever tab is active, and
	// otherwise the active scene. A pick selects in the scene its view shows, so a click in another tab's Scene view while a
	// session plays selects in that tab's edit scene. A device loss recovers the views and nothing of a scene, so every open
	// scene's view renders again as it rendered before the loss when its tab is next shown.
	//
	// M21 (Docs/Decisions/0032-m21-contract.md decisions 4 and 14): both views extract in the project's sorting layers
	// (SortingLayers.Layers, copied into the request as the rendering quality is), in edit and in play. In the 2D mode
	// (EditorViewportOptions::Mode2D) the Scene view draws its grid in the plane z = 0 (EditorGrid2D) instead of the ground
	// grid. A click selects the sprite its pixel shows first (PickSprite, through the image's camera and output mapping, in
	// the project's sorting layers), and the mesh the GPU pick read only when it shows no sprite: sprites write no EntityId,
	// so a sprite wins over a mesh in front of it (Backlog §6). The sprite is picked in the clicked image itself: each view
	// keeps its displayed image's sprites in draw order (the snapshot's), and the click's sprite is picked from them when its
	// GPU pick is requested, in the frame that rendered the image, so a sprite that moves on before the pick completes (a
	// playing session's) is still the one selected. The selection is made when the GPU pick completes, under its staleness
	// rules, so a click selects one thing once. Those rules take an edit scene's revision, never a play scene's: a play
	// scene's ticks move its revision (a playing SpriteAnimator's frames, scripts' proxy writes), while the sprite and the
	// GPU pick are both resolved against the clicked image, so a click in a playing scene selects what its pixel showed, as
	// long as that entity still exists (M21's milestone review); a shown scene replaced, or a session started or stopped,
	// still cancels the views' clicks. M21 (C21.2, decision 24): a tile is picked as a sprite of its tilemap's entity, in the
	// one draw order of the image's sprites and tilemaps, so a click on a tile selects its tilemap.
	//
	// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G and its W50.2 record): the world context. While
	// EditorViewportOptions::WorldContext names a world scene and the Scene view shows an edit scene (not the UI preview), Extract
	// adds the context scenes around it (Scene/RenderContextExtraction.h): the world's islands in the world's tab, the world and
	// its other islands in an island's tab. A context scene is the open tab holding its file (its unsaved edits show), else a
	// preview scene loaded from its asset, kept while the context draws it and made again when the asset is reloaded, at most
	// MaxWorldContextPreviews of them; they are released when the context is off, without a project and whenever the shown
	// scene changes (a scene opened, closed or activated, play started or stopped). A click on a context item selects its anchor
	// in the world's tab and clears the selection in an island's tab, resolved against the clicked image's context.
	class EditorHostViewports final : public EditorViewportHost
	{
	public:
		EditorHostViewports(EditorContext& editor, GizmoController& gizmos);
		~EditorHostViewports() override;
		[[nodiscard]] Status Initialize(GraphicsDevice& device, SceneRendererPipelines& pipelines, GpuResourceCache& cache, ImGuiRenderer& imgui);
		// Renders every displayed view and notifies its renderer, even when another view fails: the first error is returned
		// after both views ran, a Gpu error before any other (M18, C18.4: out-of-memory of a lazily created target or binding
		// set, for which Submitted trims after the frame, never fatal; on a lost device the loss). A view that is not displayed
		// withdraws its image; when the shown scene changes while it is hidden, it also releases its renderer, whose binding
		// caches would otherwise keep the previous scene's GPU textures alive, and gets a new one when displayed again.
		// M26 (Docs/Decisions/0037-m26-contract.md decision 10; the milestone review): a view's history goes on between its
		// renders, its delta time the steady clock's since its previous render. With `capture`, the frame is a capture of the
		// editor UI (editor.screenshot's fresh frame, EditorApp::RequestFreshUiFrame): each displayed view renders as every
		// capture does, through the capture's warm-up (ViewportCapture::RenderWarmup), its history reset and, for a snapshot
		// that NeedsTemporalWarmup, CaptureWarmupFrames renders with delta time 0, the frame's own render the last, so two
		// captures of an unchanged scene show byte-identical views; the live frames after it go on from that history. An error
		// of a warm-up render is the view's, after its own render. `capture` outlives the call.
		[[nodiscard]] Status Render(RenderContext& context, ViewportCapture* capture = nullptr);
		// Notifies every view recorded in the frame of its submission and requests its queued pick. M18 (C18.4, decision 44):
		// then, when the frame's Render returned an out-of-memory error (IsGpuOutOfMemory: a Gpu error on a device that is
		// not lost), runs GraphicsDevice::TrimUnused once, which waits for that submission before any owner drops what it can
		// rebuild; a later frame whose Render succeeds trims nothing.
		[[nodiscard]] Status Submitted(uint64_t frameIndex, uint64_t submissionId);
		void Retire();
		void Invalidate();
		// The window was minimized (a zero framebuffer): withdraws both images and publishes zero extents. Until
		// SetAvailable, frames forced while minimized (editor.screenshot) still render the images for the UI capture
		// but never publish their extents, so the views stay unavailable to viewport.pick and stats.
		void SetUnavailable();
		// The window has a usable framebuffer again: the next render publishes the views' extents.
		void SetAvailable();
		// M19 --headless-game-view (EditorLaunchOptions::HeadlessGameView; Docs/Decisions/0030-m19-contract.md decision 11,
		// R-SOAK): from the next Render on, the Game view renders every frame as if its panel were displayed, at the project's
		// Window.Width x Window.Height (or the viewport state's game resolution when one is set), and publishes its extent and
		// statistics as a displayed view does (stats.get's "game"); it follows the shown scene (the play scene while playing)
		// and recreates its renderer like any view. EditorApp calls it once, after construction, for a headless editor started
		// with the option. Errors: InvalidState without a headless window (a windowed editor's panels decide).
		[[nodiscard]] Status ForceGameView();
		// Whether every shown view's image has the size it renders at (GetTargetSize: its panel's, or the forced Game view's
		// whatever its panel does, M18's merge with M19), or (M18, C18.4) the size it stays at because that size ran out of
		// memory. A forced Game view counts once it has rendered, also when its panel is open but not drawn (a headless
		// editor's default layout keeps the Game tab behind the Scene view), so editor.screenshot's fresh UI frame completes.
		[[nodiscard]] bool IsLayoutReady() const;
		// How many times registered view images were withdrawn outside a render (minimizing, retiring). A UI frame whose
		// draw data was built before the latest withdrawal references removed textures and must not be captured.
		[[nodiscard]] uint64_t GetTextureWithdrawalCount() const { return m_Withdrawals; }
		// The snapshot of the scene `view` shows (GetShownSession), at `width` x `height`; an empty snapshot without a scene.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3B): `previousOrigin` is the view's last render
		// origin (RenderViewHistory::GetOrigin), empty for a capture, which chooses its origin afresh.
		[[nodiscard]] Result<RenderSnapshot> Extract(ViewportView view, uint32_t width, uint32_t height, const std::optional<glm::dvec3>& previousOrigin = std::nullopt);
		[[nodiscard]] SceneRenderer* GetRenderer(ViewportView view) const;
		[[nodiscard]] bool IsGameInputFocused() const override { return m_GameFocused; }
		// A native window event as game input in the play session's view coordinates (PlaySession.h), or nullopt when it is
		// not game input: the Game view does not own input, the event is no device input, or it is a button press outside
		// the displayed game image (letterbox bars included) while the cursor is not Locked. Cursor positions map through
		// the displayed image (fixed resolution, letterbox and framebuffer scale), unclamped so motion beyond the image and
		// Locked-cursor deltas stay continuous; releases always pass. Every cursor event updates the tracked pointer. M24
		// (Docs/Decisions/0035-m24-contract.md decision 18): a cursor position is relative to the main window's client area
		// and the rectangles are in Dear ImGui's coordinates, which with platform windows on are the desktop's, so the main
		// viewport's position is added first (it is (0, 0) without them).
		[[nodiscard]] std::optional<Event> ToGameEvent(const Event& event);
		[[nodiscard]] EditorViewportImage GetImage(ViewportView view) const override;
		void SetRectangle(ViewportView view, const EditorViewportRect& rectangle) override;
		[[nodiscard]] Status RequestPick(const EditorViewportClick& click) override;
		[[nodiscard]] Status ConfigureSceneSnapshot(RenderSnapshot& snapshot, const EditorViewportOptions& options, std::span<const UUID> selection) override;
		// Capturing queues the pointer's current position as the game's cursor. Releasing restores the Normal cursor and,
		// for an ordinary (not lockstep) session without exclusive test/replay ownership, releases all held game input.
		// While the captured game has Locked the cursor, ImGui ignores the mouse (ImGuiConfigFlags_NoMouse), so presses at
		// the hidden cursor's position never reach other panels.
		void SetGameInputFocused(bool focused) override;
	private:
		struct PendingPick
		{
			PickTicket Ticket{};
			EditorViewportClick Click{};
			// M21: the sprite the click's pixel shows in the clicked image (PickSpriteAt when the pick was requested), the
			// invalid UUID for none; selected before the mesh the GPU pick reads.
			UUID Sprite{};
			// M50: the clicked image's world-context cells (View::ContextCells).
			std::vector<RenderContextCell> ContextCells{};
		};
		struct View
		{
			Scope<SceneRenderer> Renderer{};
			EditorViewportImage Image{};
			glm::uvec2 RequestedSize = glm::uvec2(640, 360);
			nvrhi::ITexture* RegisteredTexture = nullptr; // renderer owns; ImGui holds its own retained handle
			const Scene* Source = nullptr;                // identity only; never dereferenced across frames
			RenderViewFlags Flags = RenderViewFlags::None;
			std::optional<EditorViewportClick> Queued{};
			std::vector<PendingPick> Pending{};
			uint64_t LatestSequence = 0;
			bool Recorded = false;
			bool HoldsSceneResources = false; // rendered since its renderer was created
			// M18 (C18.4, decision 44): the requested size whose Resize ran out of memory (0x0: none), not asked for again
			// until the requested size changes.
			glm::uvec2 FailedSize = glm::uvec2(0);
			// M21: the displayed image's sprites in their draw order (RenderSnapshot::Sprites, at the image's pose and in the
			// project's sorting layers), the ones a click on it picks among, and (C21.2, Docs/Decisions/0032-m21-contract.md
			// decision 24) its tilemaps placed among them (RenderSnapshot::Tilemaps), whose tiles a click picks as sprites.
			std::vector<SpriteItem> Sprites{};
			std::vector<TilemapItem> Tilemaps{};
			// M26 (C26.1; Docs/Decisions/0037-m26-contract.md decision 10, stream X-C): the view's history (TAA's jitter and
			// motion, auto-exposure's delta time), reset when the shown scene changes (a scene opened, closed or swapped, play
			// started or stopped), when the view gets a new renderer and (the milestone review) by a capture's frame, which
			// renders the capture's warm-up (Render's capture); and when it last rendered (the steady clock's seconds), so its
			// delta time is the time since its previous render.
			RenderViewHistory History{};
			std::optional<double> LastRenderSeconds{};
			// M50: the displayed image's world-context cells (RenderContextResult::Cells), held by reference in its static set, each
			// with what a click on one of its items selects (invalid: nothing). Empty without a context.
			std::vector<RenderContextCell> ContextCells{};
		};
		// M50: one preview scene of the world context, made from a scene asset that no open tab holds.
		struct ContextPreview
		{
			AssetRef<Asset> Source{};   // the loaded asset it was made from; another one (a reload) makes it again
			Scope<Scene> SceneObject{}; // null: the asset does not load as a scene (warned once)
		};
		// M50: the most preview scenes the world context keeps; islands beyond them are not drawn (warned once).
		static constexpr size_t MaxWorldContextPreviews = 32;
		[[nodiscard]] static size_t Index(ViewportView view);
		// The size view `index` (0 the Scene view, 1 the Game view) renders at: the forced Game view's (ForceGameView: the game
		// resolution, or the project's deterministic window size) whatever its panel does; otherwise the size its open panel
		// asked for (0 x 0 for an open panel that is not drawn); nullopt for a view that is not shown (its panel closed, or no
		// project). RenderView and IsLayoutReady share it (M18's milestone review).
		[[nodiscard]] std::optional<glm::uvec2> GetTargetSize(size_t index) const;
		void Cancel(View& view);
		// The recreation owner's Release (see the class comment): no GPU call.
		void ReleaseGpuObjects();
		// The play session whose scene `view` shows, or nullptr when it shows the active scene's edit scene (M20,
		// Docs/Decisions/0031-m20-contract.md decisions 13 and 23): the Game view shows a running session whatever tab is
		// active, and the Scene view only while the editor shows the play scene (EditorContext::ShowsPlayScene: the active
		// tab is the played scene, or a test run owns the editor), as the hierarchy does.
		[[nodiscard]] PlaySession* GetShownSession(ViewportView view) const;
		// Completes `view`'s pending picks (the view `kind`) and selects what they hit in the scene the view shows.
		[[nodiscard]] Status Poll(View& view, ViewportView kind, uint64_t frameIndex);
		// M21: the sprite, or the tilemap of the tile (C21.2), that `click`'s pixel of `view`'s displayed image shows among the
		// image's sprites and tilemaps (PickSprite over View::Sprites and View::Tilemaps), or the invalid UUID when it shows
		// none.
		[[nodiscard]] Result<UUID> PickSpriteAt(const View& view, const EditorViewportClick& click) const;
		// M21: the project's sorting layers (SortingLayers.Layers), empty without a project.
		[[nodiscard]] std::vector<std::string> GetSortingLayers() const;
		[[nodiscard]] Status RenderView(size_t index, RenderContext& context, bool sceneChanged, ViewportCapture* capture);
		// M50: the world context added to `snapshot`, the extraction of `viewScene` (the active edit scene, or the gizmo's preview
		// of it) with `request`, its cells kept in m_ExtractedContextCells; the previews it no longer draws released.
		void AppendWorldContext(RenderSnapshot& snapshot, const Scene& viewScene, const RenderExtractionRequest& request);
		// M50: the preview scene of the scene asset `handle`, its world matrices current, made or made again from its loaded
		// asset; null when it does not load as a scene or the previews are at their bound.
		[[nodiscard]] const Scene* FindContextPreview(AssetHandle handle);
		// M50: releases every preview scene.
		void ReleaseContextPreviews();
		[[nodiscard]] bool IsCursorLocked() const;
	private:
		EditorContext& m_Editor;
		GizmoController& m_Gizmos;
		GraphicsDevice* m_Device = nullptr;            // borrowed from Initialize until Retire
		SceneRendererPipelines* m_Pipelines = nullptr; // borrowed from Initialize until Retire
		GpuResourceCache* m_Cache = nullptr;           // borrowed from Initialize until Retire
		ImGuiRenderer* m_ImGui = nullptr;
		std::array<View, 2> m_Views{};
		ShownSceneTracker m_ShownScenes{};
		EditorViewportRect m_GameRectangle{};
		std::optional<glm::vec2> m_Pointer{}; // the native cursor's last window position
		uint64_t m_Withdrawals = 0;
		bool m_Unavailable = false;
		bool m_GameFocused = false;
		bool m_TrimAfterSubmission = false;       // the last Render ran out of memory: Submitted trims (M18, C18.4 decision 44)
		bool m_GameForced = false;                // ForceGameView: the Game view renders whether or not its panel is displayed
		GpuRecreationRegistration m_Recreation{}; // from Initialize until Retire
		// M50: the world context's preview scenes by asset, the generator of their repairs' ids, the picks of the last Extract
		// of the Scene view (RenderView moves them to the view), and whether the previews' bound was reported.
		// Declared before the previews, whose scenes hold it (SceneSpecification::IdGenerator), so it outlives them.
		UUIDGenerator m_ContextIds = UUIDGenerator::CreateDeterministic(0);
		std::map<AssetHandle, ContextPreview> m_ContextPreviews{};
		std::vector<RenderContextCell> m_ExtractedContextCells{};
		// The Scene view's static decisions between its extractions (RenderContextCache).
		RenderContextCache m_ContextCache{};
		bool m_ContextBoundWarned = false;
		// The navigation view's report of a mesh's lines past the debug draw list's cap, logged once per mesh (ADR 0079
		// decision 1, item 1(b)); only the Scene view draws the view.
		NavigationDebugDrawLog m_NavigationLog{};
	};

}
