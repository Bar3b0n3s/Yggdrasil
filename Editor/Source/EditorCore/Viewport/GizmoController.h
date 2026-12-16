#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>

namespace Engine {

	class EditorContext;
	class Scene;

	enum class GizmoOperation : uint8_t
	{
		Translate,
		Rotate,
		Scale
	};
	enum class GizmoSpace : uint8_t
	{
		Local,
		World
	};

	struct GizmoSettings
	{
		GizmoOperation Operation = GizmoOperation::Translate;
		GizmoSpace Space = GizmoSpace::World;
		bool Snap = false;
		float TranslationSnap = 0.5f; // metres
		float RotationSnap = 15.0f;   // degrees
		float ScaleSnap = 0.1f;
	};

	// CPU logic only; ImGuizmo calls live in Editor/Viewport/GizmoOverlay. Main thread, non-copyable.
	// Stores UUIDs and an owned preview scene copy, never a live component reference. context outlives the controller.
	// Begin captures the base revision and scene; Update edits only the preview, used by the scene viewport's extraction.
	// End applies the final poses with one short SceneEdit. In play/simulate, while the editor shows the play scene, it
	// targets only the runtime scene and returns index 0 (transient, no history); in another open scene's tab it edits that
	// tab's edit scene as in Edit mode (M20, Docs/Decisions/0031-m20-contract.md decisions 13 and 23: a drag edits the scene
	// the scene view shows, EditorContext::ShowsPlayScene). No live tracker spans frames, so agent commands can interleave.
	// An intervening agent/UI edit, undo, scene swap or tab switch, play transition or runtime scene replacement (Scene.Load:
	// the session's serial plus scene generation identify the runtime scene) discards the preview with Conflict before writing.
	class GizmoController
	{
	public:
		explicit GizmoController(EditorContext& context);
		~GizmoController();
		GizmoController(const GizmoController&) = delete;
		GizmoController& operator=(const GizmoController&) = delete;

		// Capture the selection's root-most entities (selected descendants follow ancestors once), pivot and revision.
		// InvalidState without a scene or during a drag; PermissionDenied read-only; NotFound unknown
		// UUID; InvalidArgument empty selection/invalid settings/non-finite or singular pivot. No scene change yet.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3K): the pivot, and every pivot Update takes, is in
		// the render space of `origin` (the displayed image's; the world at an origin of 0), so the gizmo's motion is a small
		// delta in double; each root's pose and its parent's are taken from their precise translations, so a root's new pose,
		// composed in double, is rounded once to its float Transform.
		[[nodiscard]] Status Begin(std::span<const UUID> entities, const glm::mat4& worldPivot, const GizmoSettings& settings,
			const glm::dvec3& origin = glm::dvec3(0.0));
		// Absolute manipulated pivot since Begin, in Begin's render space, not a per-frame delta. Converts through each parent's
		// inverse; all decompositions are validated before any write. Validation for shear/non-invertible parent or bad scale.
		// Changes only the preview. Failed validation keeps the prior preview pose and the drag can continue.
		[[nodiscard]] Status Update(const glm::mat4& worldPivot);
		// Merges the whole gesture into one undo entry at release, 0 for no movement; InvalidState idle, Conflict stale.
		[[nodiscard]] Result<uint64_t> End();
		// ESC/focus loss discards the preview. No-op idle; no live mutation, history entry or rollback of another edit.
		void Cancel();
		[[nodiscard]] bool IsDragging() const;
		// Borrowed until Update/End/Cancel; nullptr idle. For scene-viewport extraction only, never simulation/autosave.
		[[nodiscard]] const Scene* GetPreviewScene() const;
	private:
		[[nodiscard]] bool HasCurrentSource() const;
	private:
		struct DragState;
		EditorContext* m_Context = nullptr; // documented back-reference; context outlives this controller
		Scope<DragState> m_Drag{};
	};

}
