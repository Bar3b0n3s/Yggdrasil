#include "EditorPCH.h"
#include "Editor/Viewport/GizmoOverlay.h"

#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
// ImGuizmo.h uses Dear ImGui's types (ImDrawList, ImGuiContext) without including imgui.h, which must come first.
#include <imgui.h>
#include <ImGuizmo.h>

#include <cmath>

namespace Engine {

	namespace {

		struct ViewportGizmoIdScope
		{
			ViewportGizmoIdScope() { ImGuizmo::PushID(0x4d3130); }
			~ViewportGizmoIdScope() { ImGuizmo::PopID(); }
			ViewportGizmoIdScope(const ViewportGizmoIdScope&) = delete;
			ViewportGizmoIdScope& operator=(const ViewportGizmoIdScope&) = delete;
		};

	}

	namespace Utils {

		static void CancelViewportGizmo(GizmoController& controller)
		{
			controller.Cancel();
			ImGuizmo::Enable(false);
			ImGuizmo::Enable(true);
		}

	}

	uint32_t GetGizmoOperationMask(GizmoOperation operation, bool mode2D)
	{
		// The 2D mode's handles move in X and Y, rotate about Z and scale in X and Y (M21, decision 14).
		ImGuizmo::OPERATION bits = ImGuizmo::TRANSLATE;
		switch (operation)
		{
			case GizmoOperation::Translate: bits = mode2D ? ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y : ImGuizmo::TRANSLATE; break;
			case GizmoOperation::Rotate:    bits = mode2D ? ImGuizmo::ROTATE_Z : ImGuizmo::ROTATE; break;
			case GizmoOperation::Scale:     bits = mode2D ? ImGuizmo::SCALE_X | ImGuizmo::SCALE_Y : ImGuizmo::SCALE; break;
		}
		return static_cast<uint32_t>(bits);
	}

	Status DrawGizmoOverlay(EditorContext& context, GizmoController& controller, const CameraData& camera,
		const EditorViewportRect& rectangle, GizmoSettings& settings, bool& ownsPointer, const glm::dvec3& origin)
	{
		ownsPointer = false;
		const ViewportGizmoIdScope idScope;
		const ImGuiIO& io = ImGui::GetIO();
		const bool inputCaptured = io.WantTextInput || ImGui::GetDragDropPayload() != nullptr
			|| ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)
			|| io.KeyAlt || ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
		// An unfocused view still shows the gizmo of its selection; only an active drag ends when focus moves elsewhere.
		if (rectangle.Size.x <= 0.0f || rectangle.Size.y <= 0.0f || rectangle.ImageSize.x == 0
			|| rectangle.ImageSize.y == 0 || !context.GetViewportState().GetOptions().Gizmos || context.IsReadOnly()
			|| ImGui::IsKeyPressed(ImGuiKey_Escape) || (controller.IsDragging() && (inputCaptured || !rectangle.Focused)))
		{
			Utils::CancelViewportGizmo(controller);
			return {};
		}
		// The scene the scene view shows, which the drag edits (GizmoController; M20 decisions 13 and 23): the play scene only
		// while the editor shows it.
		PlaySession* session = context.ShowsPlayScene() ? context.GetPlay().GetSession() : nullptr;
		const SceneTarget target = session ? SceneTarget::Play : SceneTarget::Edit;
		const Scene* scene = session ? &session->GetScene() : context.HasScene() ? &context.GetScene()
																				 : nullptr;
		if (!scene || context.GetSelectionTarget() != target || context.GetSelection().empty())
		{
			Utils::CancelViewportGizmo(controller);
			return {};
		}
		if (controller.IsDragging())
		{
			scene = controller.GetPreviewScene();
			if (!scene)
			{
				Utils::CancelViewportGizmo(controller);
				return MakeError(ErrorCode::Conflict, "The scene changed during the gizmo drag");
			}
		}
		if (!inputCaptured && rectangle.Focused && rectangle.Hovered && !ImGui::IsAnyItemActive() && !controller.IsDragging())
		{
			if (ImGui::IsKeyPressed(ImGuiKey_W))
				settings.Operation = GizmoOperation::Translate;
			if (ImGui::IsKeyPressed(ImGuiKey_E))
				settings.Operation = GizmoOperation::Rotate;
			if (ImGui::IsKeyPressed(ImGuiKey_R))
				settings.Operation = GizmoOperation::Scale;
			if (ImGui::IsKeyPressed(ImGuiKey_X))
				settings.Space = settings.Space == GizmoSpace::World ? GizmoSpace::Local : GizmoSpace::World;
		}
		glm::dvec3 center(0.0);
		glm::mat4 pivot(1.0f);
		size_t count = 0;
		for (const UUID id : context.GetSelection())
		{
			const ConstEntity entity = scene->FindEntityByID(id);
			if (!entity)
			{
				Utils::CancelViewportGizmo(controller);
				return MakeError(ErrorCode::Conflict, "The gizmo selection is no longer available");
			}
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
			if (count == 0)
				pivot = world;
			center += glm::dvec3(world[3]);
			++count;
		}
		pivot[3] = glm::vec4(glm::vec3(center / static_cast<double>(count)), 1.0f);
		const glm::mat4 initial = pivot;
		// M68 (decision 3K): ImGuizmo works in the camera's render space; the controller takes world matrices.
		pivot[3] = glm::vec4(glm::vec3(center / static_cast<double>(count) - origin), 1.0f);
		const auto toWorld = [&origin](glm::mat4 matrix)
		{
			matrix[3] = glm::vec4(glm::vec3(glm::dvec3(glm::vec3(matrix[3])) + origin), 1.0f);
			return matrix;
		};
		if (!std::isfinite(camera.NearClip) || !std::isfinite(camera.FarClip) || camera.NearClip <= 0.0f || camera.FarClip <= camera.NearClip
			|| camera.ViewportWidth == 0 || camera.ViewportHeight == 0)
			return MakeError(ErrorCode::InvalidArgument, "The displayed gizmo camera is invalid");
		// ImGuizmo unprojects a conventional OpenGL [-1,+1] forward-depth projection. Rebuild that convention using
		// the displayed camera, replacing reverse-Z instead of handing it the renderer's matrix.
		const float aspect = static_cast<float>(camera.ViewportWidth) / static_cast<float>(camera.ViewportHeight);
		const glm::mat4 projection = camera.ProjectionKind == RenderProjection::Perspective
			? glm::perspectiveRH_NO(glm::radians(camera.VerticalFov), aspect, camera.NearClip, camera.FarClip)
			: glm::orthoRH_NO(-camera.OrthographicSize * aspect, camera.OrthographicSize * aspect,
				  -camera.OrthographicSize, camera.OrthographicSize, camera.NearClip, camera.FarClip);
		const auto operation = static_cast<ImGuizmo::OPERATION>(GetGizmoOperationMask(settings.Operation, context.GetViewportState().GetOptions().Mode2D));
		ImGuizmo::SetDrawlist();
		ImGuizmo::SetRect(rectangle.Min.x, rectangle.Min.y, rectangle.Size.x, rectangle.Size.y);
		ImGuizmo::SetOrthographic(camera.ProjectionKind == RenderProjection::Orthographic);
		const bool interactive = !inputCaptured && (!ImGui::IsAnyItemActive() || controller.IsDragging())
			&& (controller.IsDragging() || rectangle.Hovered);
		ImGuizmo::Enable(interactive);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const int clipDepth = drawList->_ClipRectStack.Size;
		const float step = settings.Operation == GizmoOperation::Translate ? settings.TranslationSnap
			: settings.Operation == GizmoOperation::Rotate                 ? settings.RotationSnap
																		   : settings.ScaleSnap;
		const glm::vec3 snap(step);
		const bool changed = ImGuizmo::Manipulate(glm::value_ptr(camera.View), glm::value_ptr(projection), operation,
			settings.Space == GizmoSpace::Local ? ImGuizmo::LOCAL : ImGuizmo::WORLD, glm::value_ptr(pivot), nullptr,
			(settings.Snap || io.KeyCtrl) ? glm::value_ptr(snap) : nullptr);
		// The pinned upstream has a behind-camera early return before PopClipRect (Vendor/ImGuizmo/VENDOR.md).
		while (drawList->_ClipRectStack.Size > clipDepth)
			drawList->PopClipRect();
		const bool usingGizmo = ImGuizmo::IsUsing();
		// Evaluated inside the gizmo's ID scope, for this frame's pointer: a disabled gizmo (Alt orbit, RMB fly) never
		// claims the press, so navigation that starts over a handle still reaches the view.
		ownsPointer = ImGuizmo::IsUsingAny() || (interactive && ImGuizmo::IsOver(operation));
		if (usingGizmo && !controller.IsDragging())
		{
			GizmoSettings gesture = settings;
			// The UI adapter snaps while Ctrl is held, including mid-drag changes. CPU callers can use Begin's fixed snap.
			gesture.Snap = false;
			const Status begun = controller.Begin(context.GetSelection(), initial, gesture);
			if (!begun)
			{
				Utils::CancelViewportGizmo(controller);
				return begun;
			}
		}
		if (changed && controller.IsDragging())
		{
			const Status updated = controller.Update(toWorld(pivot));
			if (!updated)
			{
				if (updated.error().GetCode() == ErrorCode::Conflict)
					Utils::CancelViewportGizmo(controller);
				return updated;
			}
		}
		if (!usingGizmo && controller.IsDragging())
		{
			ENGINE_TRY(controller.End());
		}
		return {};
	}

}
