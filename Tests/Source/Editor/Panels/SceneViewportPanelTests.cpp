#include "TestsPCH.h"
#include "Editor/Panels/SceneViewportPanel.h"

#include "Editor/PanelInteractionFixture.h"
#include "Editor/Ui/EditorStyle.h"
#include "Editor/Viewport/GizmoOverlay.h"
#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Viewport/EditorCamera.h"
#include "EditorCore/Viewport/TilemapPainting.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/TilemapData.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/PixelPerfectCameraComponent.h"
#include "Engine/Scene/Components/SpriteRendererComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"

#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	namespace {

		// The real toolbar only needs a measured viewport; no image, renderer or picking is involved.
		class SceneToolbarViewport final : public EditorViewportHost
		{
		public:
			[[nodiscard]] EditorViewportImage GetImage(ViewportView view) const override
			{
				CHECK(view == ViewportView::Scene);
				return {};
			}
			void SetRectangle(ViewportView view, const EditorViewportRect& rectangle) override
			{
				CHECK(view == ViewportView::Scene);
				Rectangle = rectangle;
			}
			[[nodiscard]] Status RequestPick(const EditorViewportClick&) override { return MakeError(ErrorCode::Unsupported, "toolbar test has no picking image"); }
			[[nodiscard]] Status ConfigureSceneSnapshot(RenderSnapshot&, const EditorViewportOptions&, std::span<const UUID>) override { return MakeError(ErrorCode::Unsupported, "toolbar test has no renderer"); }
			void SetGameInputFocused(bool) override { FAIL("scene toolbar must not change game input focus"); }

			EditorViewportRect Rectangle{};
		};

		// A displayed scene image without a GPU: an opaque texture key plus the camera extracted for it, so the real panel,
		// gizmo and navigation run unchanged. Picks are recorded instead of read back.
		class ScenePanelViewport final : public EditorViewportHost
		{
		public:
			[[nodiscard]] EditorViewportImage GetImage(ViewportView view) const override { return view == ViewportView::Scene ? Image : EditorViewportImage{}; }
			void SetRectangle(ViewportView view, const EditorViewportRect& rectangle) override
			{
				if (view == ViewportView::Scene)
					Rectangle = rectangle;
			}
			[[nodiscard]] Status RequestPick(const EditorViewportClick& click) override
			{
				Clicks.push_back(click);
				return {};
			}
			[[nodiscard]] Status ConfigureSceneSnapshot(RenderSnapshot&, const EditorViewportOptions&, std::span<const UUID>) override { return MakeError(ErrorCode::Unsupported, "no renderer in panel tests"); }
			void SetGameInputFocused(bool focused) override { CHECK_FALSE(focused); }

			EditorViewportImage Image{};
			EditorViewportRect Rectangle{};
			std::vector<EditorViewportClick> Clicks{};
		};

		// The real SceneViewportPanel in a floating window, next to another panel that can hold focus.
		class ScenePanelHarness
		{
		public:
			// `engineResources` mounts the shipped resources, for the file-backed built-in environments.
			explicit ScenePanelHarness(std::string_view label, bool openScene = true, bool engineResources = false)
				: m_Automation(label, openScene, std::nullopt, engineResources), m_Actions(m_Automation.GetEditor(), m_Automation.GetClient().GetServer()), m_Controls(m_Automation.GetEditor(), m_Automation.GetClient().GetServer()), m_Edits(m_Automation.GetEditor()), m_Thumbnails(m_Automation.GetEditor(), [](const ThumbnailRequest& request)
			{
				return CreateImage(request.Size, request.Size, nvrhi::Format::RGBA8_UNORM);
			}),
				  m_Gizmos(m_Automation.GetEditor()),
				  m_Context{ m_Automation.GetEditor(), m_Automation.GetClient().GetServer(), m_Actions, m_Controls, Viewport, m_Edits, m_Thumbnails, m_Gizmos }
			{
				Utils::ApplyEditorStyle();
				REQUIRE(Frame());
				REQUIRE(Frame());
				// The displayed image matches the measured rectangle, like a rendered frame after a resize.
				const glm::uvec2 size(static_cast<uint32_t>(Viewport.Rectangle.Size.x), static_cast<uint32_t>(Viewport.Rectangle.Size.y));
				REQUIRE(size.x > 0);
				REQUIRE(size.y > 0);
				Viewport.Image = { .Texture = static_cast<ImTextureID>(7), .Width = size.x, .Height = size.y, .Generation = 1, .FrameIndex = 1, .Picking = true };
				RefreshCamera();
				REQUIRE(Frame());
			}

			// The image's camera, as the host copies it from the snapshot it renders.
			void RefreshCamera()
			{
				EditorContext& editor = GetEditor();
				const Scene* scene = editor.GetPlay().GetSession() ? &editor.GetPlay().GetSession()->GetScene() : editor.HasScene() ? &editor.GetScene()
																																	: nullptr;
				if (!scene)
					return;
				const auto snapshot = ExtractRenderSnapshot(*scene, { .Camera = RenderCameraSource::Explicit, .ExplicitCamera = editor.GetSceneViewCamera(), .Width = Viewport.Image.Width, .Height = Viewport.Image.Height });
				REQUIRE(snapshot.has_value());
				Viewport.Image.Camera = snapshot->Camera;
				Viewport.Image.Origin = snapshot->Origin; // M68: the render space of Camera, as the host keeps it
			}

			[[nodiscard]] Status Frame(const std::function<void()>& before = {})
			{
				return m_Ui.Frame([this, &before]() -> Status
				{
					ImGuizmo::BeginFrame();
					if (before)
						before();
					// FirstUseEver keeps the window floating and movable, so a press that became a window move would show.
					ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_FirstUseEver);
					ImGui::SetNextWindowSize(ImVec2(900.0f, 640.0f), ImGuiCond_FirstUseEver);
					ImGui::Begin(Utils::EditorWindowTitle(EditorPanel::SceneViewport), nullptr, SceneViewportPanel::GetWindowFlags());
					const Status status = Panel.Draw(m_Context);
					ImGui::End();
					ImGui::SetNextWindowPos(ImVec2(0.0f, 700.0f), ImGuiCond_FirstUseEver);
					ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f), ImGuiCond_FirstUseEver);
					ImGui::Begin("Other panel");
					ImGui::TextUnformatted("Holds focus");
					ImGui::End();
					return status;
				});
			}

			void FrameOk(const std::function<void()>& before = {})
			{
				const Status status = Frame(before);
				REQUIRE_MESSAGE(status.has_value(), (status ? std::string() : status.error().ToString()));
			}

			void FocusOther()
			{
				FrameOk([]()
				{
					ImGui::SetWindowFocus("Other panel");
				});
				REQUIRE_FALSE(IsSceneFocused());
			}

			void MoveTo(ImVec2 position)
			{
				ImGui::GetIO().AddMousePosEvent(position.x, position.y);
				FrameOk();
			}

			[[nodiscard]] ImVec2 Center() const { return ImVec2(Viewport.Rectangle.Min.x + Viewport.Rectangle.Size.x * 0.5f, Viewport.Rectangle.Min.y + Viewport.Rectangle.Size.y * 0.5f); }
			[[nodiscard]] static ImGuiWindow* SceneWindow() { return ImGui::FindWindowByName(Utils::EditorWindowTitle(EditorPanel::SceneViewport)); }
			[[nodiscard]] static bool IsSceneFocused() { return ImGui::GetCurrentContext()->NavWindow == SceneWindow(); }
			[[nodiscard]] EditorContext& GetEditor() { return m_Context.Editor; }
			[[nodiscard]] EditorPanelContext& GetContext() { return m_Context; }
			[[nodiscard]] Test::AutomationFixture& GetAutomation() { return m_Automation; }
			[[nodiscard]] const ExplicitRenderCamera& Camera() { return GetEditor().GetViewportState().GetCamera(); }

			ScenePanelViewport Viewport{};
			SceneViewportPanel Panel{};
		private:
			Test::AutomationFixture m_Automation;
			EditorActions m_Actions;
			EditorAutomationControls m_Controls;
			ReflectedEditController m_Edits;
			ThumbnailCache m_Thumbnails;
			GizmoController m_Gizmos;
			EditorPanelContext m_Context;
			Test::PanelInteractionUi m_Ui{ false };
		};

		std::vector<std::byte> AssetPayload(AssetHandle handle)
		{
			// Canonical handle text with its trailing NUL, as the content browser sends it.
			const std::string text = handle.ToString();
			std::vector<std::byte> bytes(text.size() + 1, std::byte{ 0 });
			std::ranges::transform(text, bytes.begin(), [](char character)
			{
				return static_cast<std::byte>(character);
			});
			return bytes;
		}

		// Drags an external ENGINE_ASSET payload onto the image centre and releases it there, then runs the queued command
		// and the frame that collects its result. Returns that frame's status (the drop's own errors appear at the drop).
		Status DropOnImage(ScenePanelHarness& harness, std::span<const std::byte> bytes)
		{
			bool dragging = false;
			const auto source = [&dragging, bytes]()
			{
				if (dragging && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern))
				{
					ImGui::SetDragDropPayload("ENGINE_ASSET", bytes.data(), bytes.size());
					ImGui::EndDragDropSource();
				}
			};
			harness.MoveTo(harness.Center());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			dragging = true;
			ENGINE_TRY(harness.Frame(source));
			ENGINE_TRY(harness.Frame(source));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			ENGINE_TRY(harness.Frame(source));
			dragging = false;
			harness.GetContext().Actions.Pump();
			return harness.Frame();
		}

		size_t CountEntities(const Scene& scene)
		{
			return scene.GetCanonicalOrder().size();
		}

		// Activates the toolbar's 2D toggle with the keyboard (Space on the focused button), then runs its queued
		// viewport.setOptions and the frame that collects its result.
		void Toggle2D(ScenePanelHarness& harness)
		{
			harness.FrameOk([]()
			{
				ImGuiWindow* window = ScenePanelHarness::SceneWindow();
				REQUIRE(window != nullptr);
				ImGui::SetWindowFocus(Utils::EditorWindowTitle(EditorPanel::SceneViewport));
				ImGui::SetNavID(window->GetID("2D"), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
				ImGui::SetNavCursorVisible(true);
			});
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
			harness.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
			harness.FrameOk();
			harness.GetContext().Actions.Pump();
			harness.FrameOk();
		}

	}

	TEST_SUITE("Editor")
	{
		TEST_CASE("SceneViewportPanel: consecutive keyboard space toggles retain focus when the coordinate label changes")
		{
			Test::PanelInteractionFixture fixture("SceneToolbarKeyboard");
			auto& services = fixture.GetContext();
			SceneToolbarViewport viewport;
			EditorPanelContext context{ services.Editor, services.Automation, services.Actions, services.AutomationControls,
				viewport, services.InspectorEdits, services.Thumbnails, services.Gizmos };
			Test::PanelInteractionUi ui(false);
			Utils::ApplyEditorStyle();
			SceneViewportPanel panel;
			std::string text;
			bool focusScale = false;
			const char* title = Utils::EditorWindowTitle(EditorPanel::SceneViewport);
			const auto draw = [&panel, &context, &text, &focusScale, title]() -> Status
			{
				ImGuizmo::BeginFrame();
				if (focusScale)
				{
					auto* window = ImGui::FindWindowByName(title);
					REQUIRE(window != nullptr);
					ImGui::SetWindowFocus(title);
					ImGui::SetNavID(window->GetID("Scale"), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
					// SetNavID alone leaves keyboard navigation hidden; the first Tab would only reveal Scale.
					ImGui::SetNavCursorVisible(true);
					focusScale = false;
				}
				ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
				ImGui::SetNextWindowSize(ImVec2(1000.0f, 700.0f));
				ImGui::Begin(title, nullptr, SceneViewportPanel::GetWindowFlags());
				ImGui::LogToBuffer();
				const Status status = panel.Draw(context);
				text = ImGui::GetCurrentContext()->LogBuffer.c_str();
				ImGui::LogFinish();
				ImGui::End();
				return status;
			};
			const auto press = [&ui, &draw](ImGuiKey key)
			{
				ImGui::GetIO().AddKeyEvent(key, true);
				REQUIRE(ui.Frame(draw));
				ImGui::GetIO().AddKeyEvent(key, false);
				REQUIRE(ui.Frame(draw));
			};
			REQUIRE(ui.Frame(draw));
			REQUIRE(ui.Frame(draw));
			CAPTURE(text);
			// ImGui logs button decorations and visible text as separate, space-delimited fragments.
			REQUIRE(text.contains("[ World ]"));
			CHECK_FALSE(text.contains("[ Local ]"));
			focusScale = true;
			REQUIRE(ui.Frame(draw));
			auto* window = ImGui::FindWindowByName(title);
			REQUIRE(window != nullptr);
			auto& gui = *ImGui::GetCurrentContext();
			REQUIRE(gui.NavIdIsAlive);
			REQUIRE(gui.NavId == window->GetID("Scale"));

			// Tab from the preceding control discovers the live space button without assuming its changing label/ID.
			// After this initial focus, both activations use only ordinary key events; no refocus repairs a stale ID.
			press(ImGuiKey_Tab);
			REQUIRE(gui.NavWindow == window);
			REQUIRE(gui.NavIdIsAlive);
			const ImGuiID spaceButton = gui.NavId;
			REQUIRE(spaceButton != window->GetID("Scale"));
			const ImRect button = ImGui::WindowRectRelToAbs(window, window->NavRectRel[ImGuiNavLayer_Main]);
			REQUIRE(button.GetWidth() > 0.0f);
			REQUIRE(button.GetHeight() > 0.0f);
			const auto history = context.Editor.GetHistory().GetUndoCount();
			for (const char* expected : { "Local", "World" })
			{
				press(ImGuiKey_Space);
				CAPTURE(text);
				CHECK(text.contains(std::string("[ ") + expected + " ]"));
				CHECK_FALSE(text.contains(std::string(expected) == "Local" ? "[ World ]" : "[ Local ]"));
				CHECK(gui.NavWindow == window);
				CHECK(gui.NavId == spaceButton);
				CHECK(gui.NavIdIsAlive);
			}
			CHECK(viewport.Rectangle.Size.x > 0.0f);
			CHECK(viewport.Rectangle.Size.y > 0.0f);
			CHECK(context.Editor.GetHistory().GetUndoCount() == history);
		}

		TEST_CASE("SceneViewportPanel: drawing renders into the caller's window instead of beginning its own")
		{
			Test::PanelInteractionFixture fixture("SceneOwnWindow");
			auto& services = fixture.GetContext();
			SceneToolbarViewport viewport;
			EditorPanelContext context{ services.Editor, services.Automation, services.Actions, services.AutomationControls,
				viewport, services.InspectorEdits, services.Thumbnails, services.Gizmos };
			Test::PanelInteractionUi ui(false);
			Utils::ApplyEditorStyle();
			SceneViewportPanel panel;
			ImRect host;
			for (int frame = 0; frame < 2; ++frame)
			{
				REQUIRE(ui.Frame([&panel, &context, &host]() -> Status
				{
					ImGuizmo::BeginFrame();
					ImGui::SetNextWindowPos(ImVec2(20.0f, 30.0f));
					ImGui::SetNextWindowSize(ImVec2(700.0f, 500.0f));
					ImGui::Begin("Viewport host", nullptr, SceneViewportPanel::GetWindowFlags());
					host = ImGui::GetCurrentWindow()->InnerRect;
					const Status status = panel.Draw(context);
					ImGui::End();
					return status;
				}));
			}
			// The host's Begin applies the window flags; a second Begin by the panel would have opened its titled window.
			CHECK(ImGui::FindWindowByName(Utils::EditorWindowTitle(EditorPanel::SceneViewport)) == nullptr);
			const ImGuiWindow* window = ImGui::FindWindowByName("Viewport host");
			REQUIRE(window != nullptr);
			CHECK((window->Flags & ImGuiWindowFlags_NoScrollWithMouse) != 0);
			CHECK((window->Flags & ImGuiWindowFlags_NoScrollbar) != 0);
			CHECK(viewport.Rectangle.Min.x >= host.Min.x);
			CHECK(viewport.Rectangle.Min.y >= host.Min.y);
			CHECK(viewport.Rectangle.Min.x + viewport.Rectangle.Size.x <= host.Max.x + 0.5f);
			CHECK(viewport.Rectangle.Min.y + viewport.Rectangle.Size.y <= host.Max.y + 0.5f);
		}

		TEST_CASE("SceneViewportPanel: Alt and the left button orbit the camera on every frame of the drag")
		{
			ScenePanelHarness test("SceneOrbit");
			const ImVec2 origin = ScenePanelHarness::SceneWindow()->Pos;
			const ExplicitRenderCamera initial = test.Camera();
			const auto distance = static_cast<float>(glm::length(initial.Position - initial.Target));
			test.MoveTo(test.Center());
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			glm::vec3 previous(test.Camera().Position);
			for (int frame = 1; frame <= 30; ++frame)
			{
				CAPTURE(frame);
				test.MoveTo(ImVec2(test.Center().x + 6.0f * static_cast<float>(frame), test.Center().y + 2.0f * static_cast<float>(frame)));
				const ExplicitRenderCamera& camera = test.Camera();
				CHECK(glm::vec3(camera.Position) != previous);
				CHECK(camera.Target == initial.Target);
				CHECK(glm::length(camera.Position - camera.Target) == doctest::Approx(distance).epsilon(1e-4));
				previous = glm::vec3(camera.Position);
			}
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, false);
			test.FrameOk();
			CHECK(test.Viewport.Clicks.empty()); // Alt+click orbits and never picks
			CHECK(ScenePanelHarness::SceneWindow()->Pos.x == origin.x);
			CHECK(ScenePanelHarness::SceneWindow()->Pos.y == origin.y);
		}

		TEST_CASE("SceneViewportPanel: wheel zoom, middle-button pan and right-button fly work without a prior left click")
		{
			ScenePanelHarness test("SceneNavigation");
			test.FocusOther();
			test.MoveTo(test.Center());
			const ExplicitRenderCamera initial = test.Camera();

			// The wheel zooms the hovered view and leaves keyboard focus where it was.
			ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
			test.FrameOk();
			const ExplicitRenderCamera zoomed = test.Camera();
			CHECK(glm::length(zoomed.Position - zoomed.Target) < glm::length(initial.Position - initial.Target));
			CHECK(zoomed.Target == initial.Target);
			CHECK_FALSE(ScenePanelHarness::IsSceneFocused());

			// The middle button pans from the first press, and that press focuses the view.
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
			test.FrameOk();
			CHECK(ScenePanelHarness::IsSceneFocused());
			for (int frame = 1; frame <= 5; ++frame)
				test.MoveTo(ImVec2(test.Center().x + 10.0f * static_cast<float>(frame), test.Center().y));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
			test.FrameOk();
			const ExplicitRenderCamera panned = test.Camera();
			CHECK(panned.Target != zoomed.Target);
			CHECK(glm::length((panned.Position - panned.Target) - (zoomed.Position - zoomed.Target)) < 1.0e-4f);

			// The right button flies with WASD from an unfocused view too, preserving the view direction.
			test.FocusOther();
			test.MoveTo(test.Center());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
			test.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
			for (int frame = 0; frame < 6; ++frame)
				test.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
			test.FrameOk();
			const ExplicitRenderCamera flown = test.Camera();
			const glm::vec3 forward = glm::normalize(panned.Target - panned.Position);
			CHECK(glm::dot(glm::vec3(flown.Position - panned.Position), forward) > 0.1f);
			CHECK(glm::length(glm::normalize(glm::vec3(flown.Target - flown.Position)) - forward) < 1.0e-4f);
			CHECK(test.Viewport.Clicks.empty());
		}

		// M21 (Docs/Decisions/0032-m21-contract.md decision 14): the toolbar's 2D toggle and the 2D mode's navigation.
		TEST_CASE("SceneViewportPanel: the 2D toggle makes a 2D camera that pans with every button and zooms in the plane")
		{
			ScenePanelHarness test("Scene2D");
			const size_t history = test.GetEditor().GetHistory().GetUndoCount();
			Toggle2D(test);
			REQUIRE(test.GetEditor().GetViewportState().GetOptions().Mode2D);
			const ExplicitRenderCamera flat = test.Camera();
			CHECK(flat.Projection == RenderProjection::Orthographic);
			CHECK(flat.Position == glm::dvec3(flat.Target.x, flat.Target.y, EditorCamera::Make2DDistance));
			CHECK(flat.Target.z == 0.0f);
			test.RefreshCamera();

			// The middle button pans: the content follows the pointer, so the camera moves against it, in X only here.
			test.MoveTo(test.Center());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
			test.FrameOk();
			for (int frame = 1; frame <= 4; ++frame)
				test.MoveTo(ImVec2(test.Center().x + 10.0f * static_cast<float>(frame), test.Center().y));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
			test.FrameOk();
			const ExplicitRenderCamera panned = test.Camera();
			CHECK(panned.Target.x < flat.Target.x);
			CHECK(panned.Target.y == flat.Target.y);
			CHECK(panned.Target.z == 0.0f);
			CHECK(panned.Position.z == EditorCamera::Make2DDistance);
			CHECK(panned.OrthographicSize == flat.OrthographicSize);

			// The right button pans too instead of flying, and W moves nothing.
			test.MoveTo(test.Center());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
			test.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
			for (int frame = 1; frame <= 4; ++frame)
				test.MoveTo(ImVec2(test.Center().x, test.Center().y + 10.0f * static_cast<float>(frame)));
			ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
			test.FrameOk();
			const ExplicitRenderCamera dragged = test.Camera();
			CHECK(dragged.Target.x == panned.Target.x);
			CHECK(dragged.Target.y > panned.Target.y);
			CHECK(dragged.Position.z == EditorCamera::Make2DDistance);
			CHECK(dragged.Projection == RenderProjection::Orthographic);

			// The wheel zooms the orthographic size and keeps the pose.
			ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
			test.FrameOk();
			const ExplicitRenderCamera zoomed = test.Camera();
			CHECK(zoomed.OrthographicSize == doctest::Approx(dragged.OrthographicSize / 1.2f));
			CHECK(zoomed.Position == dragged.Position);
			CHECK(test.Viewport.Clicks.empty());

			// Turning the mode off keeps the camera; neither is a scene change.
			Toggle2D(test);
			CHECK_FALSE(test.GetEditor().GetViewportState().GetOptions().Mode2D);
			CHECK(test.Camera().Position == zoomed.Position);
			CHECK(test.Camera().Projection == RenderProjection::Orthographic);
			CHECK(test.GetEditor().GetHistory().GetUndoCount() == history);
		}

		TEST_CASE("SceneViewportPanel: the 2D mode's gizmo moves in X and Y, rotates about Z and scales in X and Y")
		{
			const auto bits = [](ImGuizmo::OPERATION operation)
			{
				return static_cast<uint32_t>(operation);
			};
			CHECK(GetGizmoOperationMask(GizmoOperation::Translate, false) == bits(ImGuizmo::TRANSLATE));
			CHECK(GetGizmoOperationMask(GizmoOperation::Rotate, false) == bits(ImGuizmo::ROTATE));
			CHECK(GetGizmoOperationMask(GizmoOperation::Scale, false) == bits(ImGuizmo::SCALE));
			CHECK(GetGizmoOperationMask(GizmoOperation::Translate, true) == bits(ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y));
			CHECK(GetGizmoOperationMask(GizmoOperation::Rotate, true) == bits(ImGuizmo::ROTATE_Z));
			CHECK(GetGizmoOperationMask(GizmoOperation::Scale, true) == bits(ImGuizmo::SCALE_X | ImGuizmo::SCALE_Y));
		}

		TEST_CASE("SceneViewportPanel: the first left click on an unfocused view focuses it and requests one pick")
		{
			ScenePanelHarness test("ScenePick");
			test.FocusOther();
			test.MoveTo(test.Center());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			CHECK(ScenePanelHarness::IsSceneFocused());
			REQUIRE(test.Viewport.Clicks.size() == 1);
			const EditorViewportClick& click = test.Viewport.Clicks.front();
			CHECK(click.View == ViewportView::Scene);
			CHECK(click.Pixel.X == test.Viewport.Image.Width / 2);
			CHECK(click.Pixel.Y == test.Viewport.Image.Height / 2);
			CHECK(click.FrameIndex == test.Viewport.Image.FrameIndex);
			CHECK(click.ViewGeneration == test.Viewport.Image.Generation);
			CHECK_FALSE(click.ExtendSelection);
			// An image rendered without a picking image (no scene content to pick) takes no pick request.
			test.Viewport.Image.Picking = false;
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			CHECK(test.Viewport.Clicks.size() == 1);
		}

		TEST_CASE("SceneViewportPanel: without a scene the view shows its placeholder and takes no pick")
		{
			ScenePanelHarness test("SceneNoScene", false);
			REQUIRE_FALSE(test.GetEditor().HasScene());
			test.MoveTo(test.Center());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			CHECK(test.Viewport.Clicks.empty());
			CHECK(test.Viewport.Rectangle.ImageSize == glm::uvec2(0));
			CHECK(test.Viewport.Rectangle.Size.x > 0.0f);
		}

		TEST_CASE("SceneViewportPanel: the gizmo shows while another panel has focus and its drag commits one undo step in place")
		{
			ScenePanelHarness test("SceneGizmo");
			EditorContext& editor = test.GetEditor();
			UUID box;
			{
				SceneEdit edit(editor, "Create box");
				box = editor.GetScene().CreateEntity("Box").GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(editor.SetSelection({ box }, SceneTarget::Edit).has_value());
			const size_t history = editor.GetHistory().GetUndoCount();
			const ImVec2 origin = ScenePanelHarness::SceneWindow()->Pos;
			test.FocusOther();
			test.MoveTo(test.Center());
			test.FrameOk();
			// Hovering the unfocused view reaches the gizmo's handle: it is drawn and hit-tested without focus.
			REQUIRE(ImGuizmo::IsOver());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			REQUIRE(test.GetContext().Gizmos.IsDragging());
			CHECK(test.Viewport.Clicks.empty()); // the handle took the press: no background pick
			for (int frame = 1; frame <= 3; ++frame)
				test.MoveTo(ImVec2(test.Center().x + 12.0f * static_cast<float>(frame), test.Center().y));
			CHECK(test.GetContext().Gizmos.IsDragging());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			CHECK_FALSE(test.GetContext().Gizmos.IsDragging());
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetHistory().GetUndoLabel() == "Transform selection");
			const glm::vec3 moved = editor.GetScene().FindEntityByID(box).GetComponent<TransformComponent>().Translation;
			CHECK(moved.x > 0.01f);
			// The drag moved the entity, never the floating window under it.
			CHECK(ScenePanelHarness::SceneWindow()->Pos.x == origin.x);
			CHECK(ScenePanelHarness::SceneWindow()->Pos.y == origin.y);
		}

		TEST_CASE("SceneViewportPanel: a press in the first frame over a gizmo handle starts the drag")
		{
			ScenePanelHarness test("SceneGizmoFirstFrame");
			EditorContext& editor = test.GetEditor();
			UUID box;
			{
				SceneEdit edit(editor, "Create box");
				box = editor.GetScene().CreateEntity("Box").GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(editor.SetSelection({ box }, SceneTarget::Edit).has_value());
			const size_t history = editor.GetHistory().GetUndoCount();
			// The pointer rests on the image's background, away from the handles, for a few frames.
			const ImVec2 corner(test.Viewport.Rectangle.Min.x + 40.0f, test.Viewport.Rectangle.Min.y + 40.0f);
			test.MoveTo(corner);
			test.FrameOk();
			REQUIRE_FALSE(ImGuizmo::IsOver());
			// One slow frame: the pointer reaches the gizmo's centre handle and the left button goes down in it.
			ImGui::GetIO().AddMousePosEvent(test.Center().x, test.Center().y);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			REQUIRE(test.GetContext().Gizmos.IsDragging());
			CHECK(test.Viewport.Clicks.empty()); // the handle took the press: no background pick
			for (int frame = 1; frame <= 3; ++frame)
				test.MoveTo(ImVec2(test.Center().x + 12.0f * static_cast<float>(frame), test.Center().y));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			CHECK_FALSE(test.GetContext().Gizmos.IsDragging());
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetScene().FindEntityByID(box).GetComponent<TransformComponent>().Translation.x > 0.01f);
			CHECK(test.Viewport.Clicks.empty());
		}

		TEST_CASE("SceneViewportPanel: F frames the selection and W E R X switch the gizmo in the focused hovered view")
		{
			ScenePanelHarness test("SceneShortcuts");
			EditorContext& editor = test.GetEditor();
			UUID box;
			{
				SceneEdit edit(editor, "Create box");
				const Entity entity = editor.GetScene().CreateEntity("Box");
				entity.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = { 4.0f, 1.0f, -3.0f };
				});
				box = entity.GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(editor.SetSelection({ box }, SceneTarget::Edit).has_value());
			// Away from the gizmo handles, which would own the pointer.
			const ImVec2 corner(test.Viewport.Rectangle.Min.x + 40.0f, test.Viewport.Rectangle.Min.y + 40.0f);
			test.FrameOk([]()
			{
				ImGui::SetWindowFocus(Utils::EditorWindowTitle(EditorPanel::SceneViewport));
			});
			test.MoveTo(corner);
			const auto press = [&test](ImGuiKey key)
			{
				ImGui::GetIO().AddKeyEvent(key, true);
				test.FrameOk();
				ImGui::GetIO().AddKeyEvent(key, false);
				test.FrameOk();
			};
			press(ImGuiKey_E);
			CHECK(test.Panel.GetGizmoSettings().Operation == GizmoOperation::Rotate);
			press(ImGuiKey_R);
			CHECK(test.Panel.GetGizmoSettings().Operation == GizmoOperation::Scale);
			press(ImGuiKey_W);
			CHECK(test.Panel.GetGizmoSettings().Operation == GizmoOperation::Translate);
			const GizmoSpace space = test.Panel.GetGizmoSettings().Space;
			press(ImGuiKey_X);
			CHECK(test.Panel.GetGizmoSettings().Space != space);
			press(ImGuiKey_F);
			test.GetContext().Actions.Pump();
			test.FrameOk();
			CHECK(glm::vec3(test.Camera().Target) == glm::vec3(4.0f, 1.0f, -3.0f));
			// Unhovered, the same keys reach neither the gizmo nor the camera.
			test.MoveTo(ImVec2(test.Viewport.Rectangle.Min.x - 5.0f, test.Viewport.Rectangle.Min.y - 5.0f));
			press(ImGuiKey_E);
			CHECK(test.Panel.GetGizmoSettings().Operation == GizmoOperation::Translate);
		}

		TEST_CASE("SceneViewportPanel: dropped assets create, update or instantiate through queued commands")
		{
			ScenePanelHarness test("SceneDrop", true, true);
			EditorContext& editor = test.GetEditor();
			Scene& scene = editor.GetScene();
			const size_t entities = CountEntities(scene);
			const size_t history = editor.GetHistory().GetUndoCount();
			SUBCASE("a mesh creates an entity rendering it")
			{
				REQUIRE(DropOnImage(test, AssetPayload(BuiltinAssetHandles::CubeMesh)).has_value());
				REQUIRE(CountEntities(scene) == entities + 1);
				const ConstEntity created = scene.FindEntityByID(scene.GetCanonicalOrder().back());
				CHECK(created.GetName() == "Mesh");
				CHECK(created.GetComponent<MeshRendererComponent>().Mesh.GetHandle() == BuiltinAssetHandles::CubeMesh);
				CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			}
			SUBCASE("a mesh dropped while playing goes to the runtime scene only")
			{
				REQUIRE(test.GetAutomation().Call("play.start", Json{ { "paused", true } }).has_value());
				test.RefreshCamera();
				const Scene& runtime = editor.GetPlay().GetSession()->GetScene();
				const size_t running = CountEntities(runtime);
				REQUIRE(DropOnImage(test, AssetPayload(BuiltinAssetHandles::CubeMesh)).has_value());
				CHECK(CountEntities(runtime) == running + 1);
				CHECK(CountEntities(scene) == entities);
				CHECK(editor.GetHistory().GetUndoCount() == history);
			}
			SUBCASE("a prefab instantiates in the edit scene and is refused while playing")
			{
				REQUIRE(test.GetAutomation().Call("entity.create", Json{ { "name", "Crate" } }).has_value());
				const auto created = test.GetAutomation().Call("prefab.create", Json{ { "entity", "/Crate" }, { "path", "Assets/Prefabs/Crate.prefab" } });
				REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
				const auto prefab = JsonReader((*created)["prefab"]["id"]).ReadUUID();
				REQUIRE(prefab.has_value());
				const size_t before = CountEntities(scene);
				REQUIRE(DropOnImage(test, AssetPayload(*prefab)).has_value());
				CHECK(CountEntities(scene) == before + 1);
				REQUIRE(test.GetAutomation().Call("play.start", Json{ { "paused", true } }).has_value());
				test.RefreshCamera();
				const Status refused = DropOnImage(test, AssetPayload(*prefab));
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::InvalidState);
			}
			SUBCASE("an environment updates the scene's Environment entity or creates one")
			{
				const Status created = DropOnImage(test, AssetPayload(BuiltinAssetHandles::StudioEnvironment));
				REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
				REQUIRE(CountEntities(scene) == entities + 1);
				const UUID environment = scene.GetCanonicalOrder().back();
				CHECK(scene.FindEntityByID(environment).GetName() == "Environment");
				CHECK(scene.FindEntityByID(environment).GetComponent<EnvironmentComponent>().Environment.GetHandle() == BuiltinAssetHandles::StudioEnvironment);
				REQUIRE(DropOnImage(test, AssetPayload(BuiltinAssetHandles::SkyEnvironment)).has_value());
				CHECK(CountEntities(scene) == entities + 1);
				CHECK(scene.FindEntityByID(environment).GetComponent<EnvironmentComponent>().Environment.GetHandle() == BuiltinAssetHandles::SkyEnvironment);
			}
			SUBCASE("a texture or a sprite sheet creates a sprite where the cursor's ray meets z = 0")
			{
				// The default camera looks from (0, 3, 10) at the origin, so the image's centre shows about the origin.
				REQUIRE(DropOnImage(test, AssetPayload(BuiltinAssetHandles::CheckerTexture)).has_value());
				REQUIRE(CountEntities(scene) == entities + 1);
				const ConstEntity textured = scene.FindEntityByID(scene.GetCanonicalOrder().back());
				CHECK(textured.GetName() == "Sprite");
				REQUIRE(textured.HasComponent<SpriteRendererComponent>());
				CHECK(textured.GetComponent<SpriteRendererComponent>().Texture.GetHandle() == BuiltinAssetHandles::CheckerTexture);
				CHECK_FALSE(textured.GetComponent<SpriteRendererComponent>().Sheet.GetHandle().IsValid());
				const glm::vec3 position = textured.GetComponent<TransformComponent>().Translation;
				CHECK(position.z == 0.0f);
				CHECK(std::abs(position.x) < 0.1f);
				CHECK(std::abs(position.y) < 0.1f);
				CHECK(editor.GetHistory().GetUndoCount() == history + 1);

				const auto created = test.GetAutomation().Call("asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sheets/Drop.spritesheet" } });
				REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
				const auto sheet = JsonReader((*created)["asset"]["id"]).ReadUUID();
				REQUIRE(sheet.has_value());
				REQUIRE(DropOnImage(test, AssetPayload(*sheet)).has_value());
				REQUIRE(CountEntities(scene) == entities + 2);
				const ConstEntity sheeted = scene.FindEntityByID(scene.GetCanonicalOrder().back());
				CHECK(sheeted.GetComponent<SpriteRendererComponent>().Sheet.GetHandle() == *sheet);
				CHECK(sheeted.GetComponent<SpriteRendererComponent>().Frame == 0);
				CHECK(sheeted.GetComponent<TransformComponent>().Translation.z == 0.0f);
			}
			SUBCASE("malformed payloads and unknown assets are refused without a command")
			{
				std::vector<std::byte> truncated = AssetPayload(BuiltinAssetHandles::CubeMesh);
				truncated.pop_back();
				const Status malformed = DropOnImage(test, truncated);
				REQUIRE_FALSE(malformed.has_value());
				CHECK(malformed.error().GetCode() == ErrorCode::InvalidArgument);
				const Status unknown = DropOnImage(test, AssetPayload(AssetHandle(0x0123456789abcdefull)));
				REQUIRE_FALSE(unknown.has_value());
				CHECK(unknown.error().GetCode() == ErrorCode::NotFound);
				const Status material = DropOnImage(test, AssetPayload(BuiltinAssetHandles::DefaultMaterial));
				REQUIRE_FALSE(material.has_value());
				CHECK(material.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(CountEntities(scene) == entities);
				CHECK(editor.GetHistory().GetUndoCount() == history);
			}
		}

		// M21 (Docs/Decisions/0032-m21-contract.md decision 26): the tile brush. It needs stream T1's Tilemap asset (its
		// importer, loader and asset.create) and tilemap.paint's registration, so it runs from W21.2's integration (decision 33).
		TEST_CASE("SceneViewportPanel: the tile brush paints a left stroke's cells and erases a right stroke's, each in one tilemap.paint")
		{
			ScenePanelHarness test("SceneTileBrush");
			EditorContext& editor = test.GetEditor();
			Test::AutomationFixture& automation = test.GetAutomation();
			const Json sheet{ { "Texture", "engine://Textures/Checker" },
				{ "Frames", Json::array({ Json{ { "Name", "Ground" }, { "Rect", Json{ { "X", 0 }, { "Y", 0 }, { "Width", 16 }, { "Height", 16 } } } } }) } };
			REQUIRE(automation.Call("asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sheets/Brush.spritesheet" }, { "values", sheet } }).has_value());
			const Json palette = Json::array({ Json{ { "Sheet", "Assets/Sheets/Brush.spritesheet" }, { "Frame", 0 }, { "Solid", true } } });
			const auto tilemap = automation.Call("asset.create", Json{ { "type", "Tilemap" }, { "path", "Assets/Tilemaps/Brush.tilemap" }, { "values", Json{ { "Palette", palette } } } });
			REQUIRE_MESSAGE(tilemap.has_value(), (tilemap ? std::string() : tilemap.error().ToString()));
			const auto created = automation.Call("entity.create", Json{ { "name", "Ground" }, { "components", Json{ { "TilemapRenderer", Json{ { "Tilemap", "Assets/Tilemaps/Brush.tilemap" } } } } } });
			REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
			const auto ground = JsonReader((*created)["entity"]["id"]).ReadUUID();
			REQUIRE(ground.has_value());
			REQUIRE(editor.SetSelection({ *ground }, SceneTarget::Edit).has_value());
			Toggle2D(test);
			test.RefreshCamera();
			test.FrameOk();
			const ExplicitRenderCamera camera = test.Camera();

			// The cells the brush must find: those under three image points, through the displayed image's camera.
			const EditorViewportImage& image = test.Viewport.Image;
			const auto cellAt = [&image](glm::uvec2 pixel)
			{
				const RenderOutputMapping mapping = ComputeRenderOutputMapping(image.Width, image.Height, RenderOutputSettings{});
				const auto ray = ComputeOutputPixelRayInterval(image.Camera, mapping, pixel.x, pixel.y);
				REQUIRE(ray.has_value());
				REQUIRE(ray->has_value());
				// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3K): the ray in world space, as the brush takes it.
				const std::optional<glm::ivec2> cell = IntersectTilemapCell(ToWorldRay((*ray)->Ray, image.Origin), glm::mat4(1.0f), glm::vec2(1.0f));
				REQUIRE(cell.has_value());
				return *cell;
			};
			const auto pointAt = [&test](glm::uvec2 pixel)
			{
				// The image fills the measured rectangle one to one, so pixel p lies at the rectangle's corner plus p.
				return ImVec2(test.Viewport.Rectangle.Min.x + static_cast<float>(pixel.x) + 0.5f, test.Viewport.Rectangle.Min.y + static_cast<float>(pixel.y) + 0.5f);
			};
			const glm::uvec2 middle(image.Width / 2, image.Height / 2);
			const std::vector<glm::uvec2> path = { middle, middle + glm::uvec2(120, 0), middle + glm::uvec2(120, 0) - glm::uvec2(0, 60) };
			std::vector<glm::ivec2> expected;
			for (size_t index = 0; index < path.size(); ++index)
			{
				const std::vector<glm::ivec2> segment = index == 0 ? std::vector<glm::ivec2>{ cellAt(path[0]) } : GetTilemapStrokeCells(cellAt(path[index - 1]), cellAt(path[index]));
				for (const glm::ivec2 cell : segment)
				{
					if (std::ranges::find(expected, cell) == expected.end())
						expected.push_back(cell);
				}
			}
			REQUIRE(expected.size() > 3);
			const auto readCells = [&editor]()
			{
				const VfsPath file = VfsPath::Create("project", "Assets/Tilemaps/Brush.tilemap").value_or(VfsPath());
				const Result<std::string> text = editor.GetVfs().ReadText(file);
				REQUIRE(text.has_value());
				TilemapLoadReport report;
				Result<TilemapData> data = TilemapFromText(*text, editor.GetTypeRegistry(), report, true);
				REQUIRE_MESSAGE(data.has_value(), data.error().ToString());
				return std::move(*data);
			};
			const auto stroke = [&test, &pointAt, &path](ImGuiMouseButton button, size_t points)
			{
				test.MoveTo(pointAt(path[0]));
				ImGui::GetIO().AddMouseButtonEvent(button, true);
				test.FrameOk();
				for (size_t index = 1; index < points; ++index)
					test.MoveTo(pointAt(path[index]));
				ImGui::GetIO().AddMouseButtonEvent(button, false);
				test.FrameOk();
				test.GetContext().Actions.Pump();
				test.FrameOk();
			};

			// Unarmed, the toolbar shows the brush but a left click away from the gizmo still picks.
			test.MoveTo(pointAt(glm::uvec2(40, 40)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			CHECK(test.Viewport.Clicks.size() == 1);
			CHECK(readCells().Chunks.empty());

			// The picker's first entry arms the brush: Space opens it on "Off", Down moves to the entry and Space takes it.
			test.FrameOk([]()
			{
				ImGuiWindow* window = ScenePanelHarness::SceneWindow();
				REQUIRE(window != nullptr);
				ImGui::SetWindowFocus(Utils::EditorWindowTitle(EditorPanel::SceneViewport));
				ImGui::SetNavID(window->GetID("##TilemapBrushTile"), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
				ImGui::SetNavCursorVisible(true);
			});
			for (const ImGuiKey key : { ImGuiKey_Space, ImGuiKey_DownArrow, ImGuiKey_Space })
			{
				ImGui::GetIO().AddKeyEvent(key, true);
				test.FrameOk();
				ImGui::GetIO().AddKeyEvent(key, false);
				test.FrameOk();
			}

			// A left stroke through the three points paints every cell it crossed, once each, as one undo step; it neither
			// picks nor moves the camera, and it starts on the tilemap's origin, where the hidden gizmo's handles were.
			const size_t history = editor.GetHistory().GetUndoCount();
			stroke(ImGuiMouseButton_Left, path.size());
			CHECK(test.Viewport.Clicks.size() == 1);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(test.Camera().Position == camera.Position);
			TilemapData painted = readCells();
			for (const glm::ivec2 cell : expected)
			{
				CAPTURE(cell.x);
				CAPTURE(cell.y);
				CHECK(GetTilemapCell(painted, cell) == 1);
			}

			// A right stroke over the first two points erases what it crossed and keeps the rest, again one step, and the
			// right button flies nowhere.
			stroke(ImGuiMouseButton_Right, 2);
			CHECK(editor.GetHistory().GetUndoCount() == history + 2);
			CHECK(test.Camera().Position == camera.Position);
			const std::vector<glm::ivec2> erased = GetTilemapStrokeCells(cellAt(path[0]), cellAt(path[1]));
			painted = readCells();
			for (const glm::ivec2 cell : expected)
			{
				CAPTURE(cell.x);
				CAPTURE(cell.y);
				CHECK(GetTilemapCell(painted, cell) == (std::ranges::find(erased, cell) == erased.end() ? 1u : 0u));
			}
			REQUIRE(automation.Call("edit.undo", Json::object()).has_value());
			CHECK(GetTilemapCell(readCells(), cellAt(path[0])) == 1);

			// A selection change during a stroke cancels it with a Conflict, and nothing is painted.
			const size_t undone = editor.GetHistory().GetUndoCount();
			const std::string before = editor.GetVfs().ReadText(VfsPath::Create("project", "Assets/Tilemaps/Brush.tilemap").value_or(VfsPath())).value_or(std::string());
			test.MoveTo(pointAt(path[2]));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
			test.FrameOk();
			REQUIRE(editor.SetSelection({}, SceneTarget::Edit).has_value());
			const Status cancelled = test.Frame();
			REQUIRE_FALSE(cancelled.has_value());
			CHECK(cancelled.error().GetCode() == ErrorCode::Conflict);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == undone);
			CHECK(editor.GetVfs().ReadText(VfsPath::Create("project", "Assets/Tilemaps/Brush.tilemap").value_or(VfsPath())).value_or(std::string()) == before);
		}

		// Decision 26 (W21.2's review): the brush finds the cell under the cursor at the pose the displayed image shows, the
		// target's rendered world matrix at the image's interpolation alpha, as the click selection picks tiles among the image's
		// own tilemaps. Between two ticks of a play scene a moving tilemap is drawn behind its current pose, and a click paints
		// the cell the image shows under the cursor, never the one the current pose puts there.
		TEST_CASE("SceneViewportPanel: the tile brush paints the cell the image shows under the cursor on a moving tilemap")
		{
			ScenePanelHarness test("SceneTileBrushMoving");
			EditorContext& editor = test.GetEditor();
			Test::AutomationFixture& automation = test.GetAutomation();
			const Json palette = Json::array({ Json{ { "Sheet", nullptr }, { "Frame", 0 }, { "Solid", true } } });
			const auto tilemap = automation.Call("asset.create", Json{ { "type", "Tilemap" }, { "path", "Assets/Tilemaps/Moving.tilemap" }, { "values", Json{ { "Palette", palette } } } });
			REQUIRE_MESSAGE(tilemap.has_value(), (tilemap ? std::string() : tilemap.error().ToString()));
			// A platform the 2D world carries along +X at 240 units a second, without gravity or damping.
			const Json components{ { "TilemapRenderer", Json{ { "Tilemap", "Assets/Tilemaps/Moving.tilemap" } } },
				{ "RigidBody2D", Json{ { "GravityFactor", 0 }, { "LinearDamping", 0 }, { "InitialLinearVelocity", Json::array({ 240, 0 }) } } },
				{ "BoxCollider2D", Json::object() } };
			const auto created = automation.Call("entity.create", Json{ { "name", "Platform" }, { "components", components } });
			REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
			const auto platform = JsonReader((*created)["entity"]["id"]).ReadUUID();
			REQUIRE(platform.has_value());
			Toggle2D(test);
			const auto started = automation.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } });
			REQUIRE_MESSAGE(started.has_value(), (started ? std::string() : started.error().ToString()));
			REQUIRE(automation.Call("play.step", Json{ { "ticks", 2 } }).has_value());
			REQUIRE(editor.SetSelection({ *platform }, SceneTarget::Play).has_value());
			// The play scene's view sits under its notice line: rendered at the region it measures now, as a host renders it, and
			// halfway between its last two ticks, as a host extracting between ticks shows it.
			test.FrameOk();
			test.Viewport.Image.Width = static_cast<uint32_t>(test.Viewport.Rectangle.Size.x);
			test.Viewport.Image.Height = static_cast<uint32_t>(test.Viewport.Rectangle.Size.y);
			test.RefreshCamera();
			test.Viewport.Image.Alpha = 0.5f;
			test.FrameOk();

			// The cell under the image's middle at the pose the image shows, and the other one the current pose puts there.
			const EditorViewportImage& image = test.Viewport.Image;
			const ConstEntity entity = editor.GetPlay().GetSession()->GetScene().FindEntityByID(*platform);
			REQUIRE(entity.IsValid());
			const ImVec2 pointer(test.Viewport.Rectangle.Min.x + test.Viewport.Rectangle.Size.x * 0.5f, test.Viewport.Rectangle.Min.y + test.Viewport.Rectangle.Size.y * 0.5f);
			const std::optional<EditorViewportPixel> pixel = ToViewportPixel(test.Viewport.Rectangle, glm::vec2(pointer.x, pointer.y));
			REQUIRE(pixel.has_value());
			const RenderOutputMapping mapping = ComputeRenderOutputMapping(image.Width, image.Height, RenderOutputSettings{});
			const auto ray = ComputeOutputPixelRayInterval(image.Camera, mapping, pixel->X, pixel->Y);
			REQUIRE(ray.has_value());
			REQUIRE(ray->has_value());
			// M68 (decision 3K): the ray in world space, as the brush takes it.
			const RenderRay world = ToWorldRay((*ray)->Ray, image.Origin);
			const std::optional<glm::ivec2> shown = IntersectTilemapCell(world, ComputeRenderedWorldMatrix(entity, image.Alpha), glm::vec2(1.0f));
			const std::optional<glm::ivec2> current = IntersectTilemapCell(world, ComputeRenderedWorldMatrix(entity, 1.0f), glm::vec2(1.0f));
			REQUIRE(shown.has_value());
			REQUIRE(current.has_value());
			REQUIRE(*shown != *current);

			// The picker's first entry arms the brush, then a left click at the image's middle paints one cell.
			test.FrameOk([]()
			{
				ImGuiWindow* window = ScenePanelHarness::SceneWindow();
				REQUIRE(window != nullptr);
				ImGui::SetWindowFocus(Utils::EditorWindowTitle(EditorPanel::SceneViewport));
				ImGui::SetNavID(window->GetID("##TilemapBrushTile"), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
				ImGui::SetNavCursorVisible(true);
			});
			for (const ImGuiKey key : { ImGuiKey_Space, ImGuiKey_DownArrow, ImGuiKey_Space })
			{
				ImGui::GetIO().AddKeyEvent(key, true);
				test.FrameOk();
				ImGui::GetIO().AddKeyEvent(key, false);
				test.FrameOk();
			}
			const size_t history = editor.GetHistory().GetUndoCount();
			test.MoveTo(pointer);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			// The click painted, as one undo step, and picked nothing.
			CHECK(test.Viewport.Clicks.empty());
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);

			const Result<std::string> text = editor.GetVfs().ReadText(VfsPath::Create("project", "Assets/Tilemaps/Moving.tilemap").value_or(VfsPath()));
			REQUIRE(text.has_value());
			TilemapLoadReport report;
			const Result<TilemapData> painted = TilemapFromText(*text, editor.GetTypeRegistry(), report, true);
			REQUIRE_MESSAGE(painted.has_value(), painted.error().ToString());
			CHECK(GetTilemapCell(*painted, *shown) == 1);
			CHECK(GetTilemapCell(*painted, *current) == 0);
		}

		// M22 (Docs/Decisions/0033-m22-contract.md decisions 33 and 34): the UI preview shows the game frame letterboxed in the
		// view, without the camera's controls, the gizmo or mesh picking; a click selects the topmost UI element and a handle
		// drag resizes the selected one in one undo step.
		TEST_CASE("SceneViewportPanel: the UI preview letterboxes the game frame, selects an element with a click and resizes it with a handle drag")
		{
			ScenePanelHarness test("SceneUiPreview");
			EditorContext& editor = test.GetEditor();
			REQUIRE(editor.GetViewportState().SetGameResolution(glm::uvec2(400, 300)).has_value());
			UUID panel;
			{
				SceneEdit edit(editor, "Create UI");
				const Entity canvas = editor.GetScene().CreateEntity("Canvas");
				canvas.AddComponent<UiCanvasComponent>();
				// [100, 300] x [50, 150] scene pixels on a canvas of one pixel per unit.
				const Entity element = editor.GetScene().CreateEntity("Panel", canvas);
				element.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f),
					.AnchorMax = glm::vec2(0.0f),
					.Pivot = glm::vec2(0.0f),
					.Position = glm::vec2(100.0f, 50.0f),
					.Size = glm::vec2(200.0f, 100.0f) });
				panel = element.GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(test.GetAutomation().Call("viewport.setOptions", Json{ { "uiPreview", true } }).has_value());
			REQUIRE(editor.SetSelection({}, SceneTarget::Edit).has_value());
			// The host renders the preview at the game frame.
			test.Viewport.Image.Width = 400;
			test.Viewport.Image.Height = 300;
			test.FrameOk();
			const EditorViewportRect frame = test.Viewport.Rectangle;
			CHECK(frame.ImageSize == glm::uvec2(400, 300));
			REQUIRE(frame.Size.x > 0.0f);
			CHECK(frame.Size.x * 300.0f == doctest::Approx(frame.Size.y * 400.0f));
			const float scale = frame.Size.x / 400.0f;
			const auto at = [&frame, scale](glm::vec2 scenePixel)
			{
				return ImVec2(frame.Min.x + scenePixel.x * scale, frame.Min.y + scenePixel.y * scale);
			};
			const ExplicitRenderCamera camera = test.Camera();

			// A click on the element selects it, and requests no mesh pick.
			test.MoveTo(at(glm::vec2(200.0f, 100.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			REQUIRE(editor.GetSelection().size() == 1);
			CHECK(editor.GetSelection().front() == panel);
			CHECK(test.Viewport.Clicks.empty());

			// The right edge dragged 50 scene pixels right: one entity.update at the release, the left edge in place.
			const size_t history = editor.GetHistory().GetUndoCount();
			test.MoveTo(at(glm::vec2(300.0f, 100.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			for (int step = 1; step <= 5; ++step)
				test.MoveTo(at(glm::vec2(300.0f + 10.0f * static_cast<float>(step), 100.0f)));
			CHECK(editor.GetHistory().GetUndoCount() == history);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			const UiRectComponent& resized = editor.GetScene().FindEntityByID(panel).GetComponent<UiRectComponent>();
			CHECK(resized.Size.x == doctest::Approx(250.0f).epsilon(1e-3));
			CHECK(resized.Size.y == 100.0f);
			CHECK(resized.Position == glm::vec2(100.0f, 50.0f));
			// Neither the camera nor the transform gizmo took the presses.
			CHECK(test.Camera().Position == camera.Position);
			CHECK(test.Camera().Target == camera.Target);
			CHECK_FALSE(test.GetContext().Gizmos.IsDragging());
			CHECK(test.Viewport.Clicks.empty());

			// A click over no element clears the selection; without the preview the image fills the view again.
			test.MoveTo(at(glm::vec2(20.0f, 280.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			CHECK(editor.GetSelection().empty());
			REQUIRE(test.GetAutomation().Call("viewport.setOptions", Json{ { "uiPreview", false } }).has_value());
			test.FrameOk();
			const EditorViewportRect full = test.Viewport.Rectangle;
			CHECK(full.Size.x >= frame.Size.x);
			CHECK(full.Size.y >= frame.Size.y);
			CHECK((full.Size.x > frame.Size.x + 1.0f || full.Size.y > frame.Size.y + 1.0f));
		}

		// M22's landing (Docs/Decisions/0033-m22-contract.md decisions 3 and 33, "Landing"): under M21's PixelPerfectCamera the
		// preview's image is the game view, which draws the UI at the camera's reference resolution and upscales it, so the
		// overlay lays the UI out at that resolution and maps it through the same output mapping: a 200 x 150 reference
		// resolution in the 400 x 300 game frame is upscaled twice without bars, so a click selects the element where the
		// upscaled image shows it.
		TEST_CASE("SceneViewportPanel: the UI preview places and picks the UI through a PixelPerfectCamera's upscale")
		{
			ScenePanelHarness test("SceneUiPreviewPixelPerfect");
			EditorContext& editor = test.GetEditor();
			REQUIRE(editor.GetViewportState().SetGameResolution(glm::uvec2(400, 300)).has_value());
			UUID panel;
			{
				SceneEdit edit(editor, "Create UI");
				const Entity camera = editor.GetScene().CreateEntity("Camera");
				camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
				camera.AddComponent<PixelPerfectCameraComponent>(PixelPerfectCameraComponent{ .ReferenceWidth = 200, .ReferenceHeight = 150, .PixelsPerUnit = 16.0f });
				const Entity canvas = editor.GetScene().CreateEntity("Canvas");
				canvas.AddComponent<UiCanvasComponent>();
				// [50, 150] x [25, 75] scene pixels: [100, 300] x [50, 150] frame pixels.
				const Entity element = editor.GetScene().CreateEntity("Panel", canvas);
				element.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f),
					.AnchorMax = glm::vec2(0.0f),
					.Pivot = glm::vec2(0.0f),
					.Position = glm::vec2(50.0f, 25.0f),
					.Size = glm::vec2(100.0f, 50.0f) });
				panel = element.GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(test.GetAutomation().Call("viewport.setOptions", Json{ { "uiPreview", true } }).has_value());
			REQUIRE(editor.SetSelection({}, SceneTarget::Edit).has_value());
			test.Viewport.Image.Width = 400;
			test.Viewport.Image.Height = 300;
			test.FrameOk();
			const EditorViewportRect frame = test.Viewport.Rectangle;
			REQUIRE(frame.Size.x > 0.0f);
			const float scale = frame.Size.x / 400.0f;
			const auto at = [&frame, scale](glm::vec2 framePixel)
			{
				return ImVec2(frame.Min.x + framePixel.x * scale, frame.Min.y + framePixel.y * scale);
			};
			// Frame pixel (280, 140) is scene pixel (140, 70), on the element; drawn at one scene pixel per frame pixel, the element
			// would lie at [50, 150] x [25, 75] frame pixels and the click would miss it.
			test.MoveTo(at(glm::vec2(280.0f, 140.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			REQUIRE(editor.GetSelection().size() == 1);
			CHECK(editor.GetSelection().front() == panel);
		}

		// The milestone review (decisions 33 and 34, the lead's decisions 2 and 10): under a PixelPerfectCamera whose upscale
		// leaves letterbox bars, the preview places, picks and drags the UI through the output mapping's scale and offset: a
		// 200 x 120 reference resolution in the 640 x 360 game frame is upscaled 3 times between 20-pixel bars, so scene pixel
		// p is frame pixel 20 + 3 p across. A drag of the right edge by 30 frame pixels grows the element by 10 canvas units;
		// a click in the left bar selects nothing, though the element "Bleed" reaches past the image's edge into it.
		TEST_CASE("SceneViewportPanel: the UI preview picks and drags through a PixelPerfectCamera's letterboxed upscale, and the letterbox picks nothing")
		{
			ScenePanelHarness test("SceneUiPreviewLetterbox");
			EditorContext& editor = test.GetEditor();
			REQUIRE(editor.GetViewportState().SetGameResolution(glm::uvec2(640, 360)).has_value());
			UUID panel;
			UUID bleed;
			{
				SceneEdit edit(editor, "Create UI");
				const Entity camera = editor.GetScene().CreateEntity("Camera");
				camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
				camera.AddComponent<PixelPerfectCameraComponent>(PixelPerfectCameraComponent{ .ReferenceWidth = 200, .ReferenceHeight = 120, .PixelsPerUnit = 16.0f });
				const Entity canvas = editor.GetScene().CreateEntity("Canvas");
				canvas.AddComponent<UiCanvasComponent>();
				const auto addElement = [&editor, &canvas](std::string_view name, glm::vec2 position, glm::vec2 size)
				{
					const Entity element = editor.GetScene().CreateEntity(name, canvas);
					element.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f),
						.AnchorMax = glm::vec2(0.0f),
						.Pivot = glm::vec2(0.0f),
						.Position = position,
						.Size = size });
					return element.GetUUID();
				};
				// "Panel": scene pixels [50, 150] x [25, 75], frame pixels [170, 470] x [75, 225]. "Bleed": scene pixels
				// [-10, 30] x [90, 110], frame pixels [-10, 110] x [270, 330].
				panel = addElement("Panel", glm::vec2(50.0f, 25.0f), glm::vec2(100.0f, 50.0f));
				bleed = addElement("Bleed", glm::vec2(-10.0f, 90.0f), glm::vec2(40.0f, 20.0f));
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(test.GetAutomation().Call("viewport.setOptions", Json{ { "uiPreview", true } }).has_value());
			REQUIRE(editor.SetSelection({}, SceneTarget::Edit).has_value());
			test.Viewport.Image.Width = 640;
			test.Viewport.Image.Height = 360;
			test.FrameOk();
			const EditorViewportRect frame = test.Viewport.Rectangle;
			REQUIRE(frame.Size.x > 0.0f);
			const float scale = frame.Size.x / 640.0f;
			const auto at = [&frame, scale](glm::vec2 framePixel)
			{
				return ImVec2(frame.Min.x + framePixel.x * scale, frame.Min.y + framePixel.y * scale);
			};
			const auto click = [&test, &at](glm::vec2 framePixel)
			{
				test.MoveTo(at(framePixel));
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
				test.FrameOk();
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
				test.FrameOk();
				test.GetContext().Actions.Pump();
				test.FrameOk();
			};

			// Frame pixel 165 is scene pixel 48.3, left of the panel (at 55 without the bar's offset); 460 is 146.7, on it (153.3).
			click(glm::vec2(165.0f, 150.0f));
			CHECK(editor.GetSelection().empty());
			click(glm::vec2(460.0f, 150.0f));
			REQUIRE(editor.GetSelection().size() == 1);
			CHECK(editor.GetSelection().front() == panel);

			// The right edge, at frame pixel 470, dragged 30 frame pixels right: 10 scene pixels, 10 canvas units.
			const size_t history = editor.GetHistory().GetUndoCount();
			test.MoveTo(at(glm::vec2(470.0f, 150.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			for (int step = 1; step <= 3; ++step)
				test.MoveTo(at(glm::vec2(470.0f + 10.0f * static_cast<float>(step), 150.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			const UiRectComponent& resized = editor.GetScene().FindEntityByID(panel).GetComponent<UiRectComponent>();
			CHECK(resized.Size.x == doctest::Approx(110.0f).epsilon(1e-3));
			CHECK(resized.Size.y == 50.0f);
			CHECK(resized.Position == glm::vec2(50.0f, 25.0f));

			// Frame pixel 40 is scene pixel 6.7, on Bleed; frame pixel 10, in the left bar, is scene pixel -3.3, which Bleed's
			// rectangle holds but the image does not show: the click there clears the selection.
			click(glm::vec2(40.0f, 300.0f));
			REQUIRE(editor.GetSelection().size() == 1);
			CHECK(editor.GetSelection().front() == bleed);
			click(glm::vec2(10.0f, 300.0f));
			CHECK(editor.GetSelection().empty());
		}

		// The milestone review (the lead's decision 10; "Landing" f): where M21's 2D mode meets M22's UI preview, the preview's
		// presses are the UI authoring overlay's, never a stroke of an armed tile brush: a click over a UI element in the
		// preview selects the element and paints no tile.
		TEST_CASE("SceneViewportPanel: an armed tile brush paints nothing when a click lands in the UI preview")
		{
			ScenePanelHarness test("SceneTileBrushUiPreview");
			EditorContext& editor = test.GetEditor();
			Test::AutomationFixture& automation = test.GetAutomation();
			REQUIRE(editor.GetViewportState().SetGameResolution(glm::uvec2(400, 300)).has_value());
			const Json sheet{ { "Texture", "engine://Textures/Checker" },
				{ "Frames", Json::array({ Json{ { "Name", "Ground" }, { "Rect", Json{ { "X", 0 }, { "Y", 0 }, { "Width", 16 }, { "Height", 16 } } } } }) } };
			REQUIRE(automation.Call("asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sheets/Brush.spritesheet" }, { "values", sheet } }).has_value());
			const Json palette = Json::array({ Json{ { "Sheet", "Assets/Sheets/Brush.spritesheet" }, { "Frame", 0 }, { "Solid", true } } });
			const auto tilemap = automation.Call("asset.create", Json{ { "type", "Tilemap" }, { "path", "Assets/Tilemaps/Brush.tilemap" }, { "values", Json{ { "Palette", palette } } } });
			REQUIRE_MESSAGE(tilemap.has_value(), (tilemap ? std::string() : tilemap.error().ToString()));
			const auto created = automation.Call("entity.create", Json{ { "name", "Ground" }, { "components", Json{ { "TilemapRenderer", Json{ { "Tilemap", "Assets/Tilemaps/Brush.tilemap" } } } } } });
			REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
			const auto ground = JsonReader((*created)["entity"]["id"]).ReadUUID();
			REQUIRE(ground.has_value());
			// A UI element over the whole 400 x 300 game frame.
			UUID panel;
			{
				SceneEdit edit(editor, "Create UI");
				const Entity canvas = editor.GetScene().CreateEntity("Canvas");
				canvas.AddComponent<UiCanvasComponent>();
				const Entity element = editor.GetScene().CreateEntity("Panel", canvas);
				element.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(1.0f), .Size = glm::vec2(0.0f) });
				panel = element.GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(editor.SetSelection({ *ground }, SceneTarget::Edit).has_value());
			Toggle2D(test);
			test.RefreshCamera();
			test.FrameOk();
			// The picker's first entry arms the brush, as in the brush's own case.
			test.FrameOk([]()
			{
				ImGuiWindow* window = ScenePanelHarness::SceneWindow();
				REQUIRE(window != nullptr);
				ImGui::SetWindowFocus(Utils::EditorWindowTitle(EditorPanel::SceneViewport));
				ImGui::SetNavID(window->GetID("##TilemapBrushTile"), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
				ImGui::SetNavCursorVisible(true);
			});
			for (const ImGuiKey key : { ImGuiKey_Space, ImGuiKey_DownArrow, ImGuiKey_Space })
			{
				ImGui::GetIO().AddKeyEvent(key, true);
				test.FrameOk();
				ImGui::GetIO().AddKeyEvent(key, false);
				test.FrameOk();
			}
			REQUIRE(test.GetAutomation().Call("viewport.setOptions", Json{ { "uiPreview", true } }).has_value());
			test.Viewport.Image.Width = 400;
			test.Viewport.Image.Height = 300;
			test.FrameOk();
			const EditorViewportRect frame = test.Viewport.Rectangle;
			REQUIRE(frame.Size.x > 0.0f);
			const size_t history = editor.GetHistory().GetUndoCount();
			const std::string before = editor.GetVfs().ReadText(VfsPath::Create("project", "Assets/Tilemaps/Brush.tilemap").value_or(VfsPath())).value_or(std::string());

			test.MoveTo(ImVec2(frame.Min.x + frame.Size.x * 0.5f, frame.Min.y + frame.Size.y * 0.5f));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			REQUIRE(editor.GetSelection().size() == 1);
			CHECK(editor.GetSelection().front() == panel);
			CHECK(editor.GetHistory().GetUndoCount() == history);
			CHECK(editor.GetVfs().ReadText(VfsPath::Create("project", "Assets/Tilemaps/Brush.tilemap").value_or(VfsPath())).value_or(std::string()) == before);
			CHECK(test.Viewport.Clicks.empty());
		}

		// M26 (Docs/Decisions/0037-m26-contract.md decisions 23 and 32 (e); the milestone review): the scene view hosts the
		// terrain brush (Editor/Tools/TerrainBrush.h). Its controls show in the toolbar for a selected terrain; armed, it hides
		// the gizmo, whose handles then own no press, so a stroke that starts where the gizmo's centre handle was is the brush's
		// and queues one terrain.edit, one undo step; and while the tile brush is armed too, the tile brush takes the stroke.
		TEST_CASE("SceneViewportPanel: an armed terrain brush hides the gizmo and a left stroke queues one terrain.edit, unless the tile brush is armed")
		{
			ScenePanelHarness test("SceneTerrainBrush");
			EditorContext& editor = test.GetEditor();
			Test::AutomationFixture& automation = test.GetAutomation();
			// A terrain flat at half its HeightScale (8 m), so the ray to its entity's origin, where the gizmo stands below the
			// surface's corner, meets the surface inside the terrain first.
			Buffer raw;
			for (size_t sample = 0; sample < static_cast<size_t>(33) * 33; ++sample)
			{
				raw.push_back(std::byte{ 0x00 });
				raw.push_back(std::byte{ 0x80 });
			}
			const VfsPath heightmap = VfsPath::Create("project", "Heightmaps/Raised.raw").value_or(VfsPath());
			REQUIRE(editor.CreateProjectDirectory(heightmap.GetParent()).has_value());
			REQUIRE(editor.WriteProjectFile(heightmap, raw).has_value());
			REQUIRE(automation.Call("terrain.importHeightmap", Json{ { "source", "Heightmaps/Raised.raw" }, { "path", "Assets/Terrain/Raised.heightfield" } }).has_value());
			const auto created = automation.Call("entity.create",
				Json{ { "name", "Field" }, { "components", Json{ { "Terrain", Json{ { "Heightfield", "Assets/Terrain/Raised.heightfield" } } } } } });
			REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
			const auto field = JsonReader((*created)["entity"]["id"]).ReadUUID();
			REQUIRE(field.has_value());
			REQUIRE(editor.GetViewportState().SetCamera(ExplicitRenderCamera{ .Position = glm::vec3(40.0f, 30.0f, 70.0f), .Target = glm::vec3(0.0f) }).has_value());
			REQUIRE(editor.SetSelection({ *field }, SceneTarget::Edit).has_value());
			test.RefreshCamera();
			test.FrameOk();
			const ExplicitRenderCamera camera = test.Camera();
			const VfsPath source = VfsPath::Create("project", "Assets/Terrain/Raised.heightfield").value_or(VfsPath());
			// Whether the heightfield's source holds `bytes` (a bool, so a failure does not print every sample).
			const auto sourceHolds = [&editor, &source](const Buffer& bytes)
			{
				return editor.GetVfs().ReadFile(source).value_or(Buffer()) == bytes;
			};
			const auto translation = [&editor, &field]()
			{
				return editor.GetScene().FindEntityByID(*field).GetComponent<TransformComponent>().Translation;
			};
			// Picks the entry `steps` below "Off" of the toolbar picker `id`: Space opens it, Down moves, Space takes it.
			const auto pick = [&test](const char* id, int steps)
			{
				test.FrameOk([id]()
				{
					ImGuiWindow* window = ScenePanelHarness::SceneWindow();
					REQUIRE(window != nullptr);
					ImGui::SetWindowFocus(Utils::EditorWindowTitle(EditorPanel::SceneViewport));
					ImGui::SetNavID(window->GetID(id), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
					ImGui::SetNavCursorVisible(true);
				});
				std::vector<ImGuiKey> keys{ ImGuiKey_Space };
				for (int step = 0; step < steps; ++step)
					keys.push_back(ImGuiKey_DownArrow);
				keys.push_back(ImGuiKey_Space);
				for (const ImGuiKey key : keys)
				{
					ImGui::GetIO().AddKeyEvent(key, true);
					test.FrameOk();
					ImGui::GetIO().AddKeyEvent(key, false);
					test.FrameOk();
				}
			};
			// A left stroke from the image's centre, where the entity's origin is shown, then the queued actions.
			const auto stroke = [&test]()
			{
				test.MoveTo(test.Center());
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
				test.FrameOk();
				test.MoveTo(ImVec2(test.Center().x + 80.0f, test.Center().y + 10.0f));
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
				test.FrameOk();
				test.GetContext().Actions.Pump();
				test.FrameOk();
			};

			// Unarmed, the gizmo stands at the image's centre: the pointer there is over its centre handle.
			test.MoveTo(test.Center());
			test.FrameOk();
			REQUIRE(ImGuizmo::IsOver());
			// The toolbar's picker shows for the selected terrain; its first tool, Raise, arms the brush.
			pick("##TerrainBrushTool", 1);
			const size_t history = editor.GetHistory().GetUndoCount();
			const Buffer before = editor.GetVfs().ReadFile(source).value_or(Buffer());
			REQUIRE_FALSE(before.empty());
			stroke();
			CHECK_FALSE(test.GetContext().Gizmos.IsDragging());
			CHECK(test.Viewport.Clicks.empty());
			CHECK(translation() == glm::vec3(0.0f));
			CHECK(test.Camera().Position == camera.Position);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK_FALSE(sourceHolds(before));
			REQUIRE(automation.Call("edit.undo", Json::object()).has_value());
			CHECK(sourceHolds(before));

			// With the tile brush armed too (the entity also holds a tilemap), the tile brush takes the stroke: one
			// tilemap.paint, and the heightfield keeps its bytes.
			const Json sheet{ { "Texture", "engine://Textures/Checker" },
				{ "Frames", Json::array({ Json{ { "Name", "Ground" }, { "Rect", Json{ { "X", 0 }, { "Y", 0 }, { "Width", 16 }, { "Height", 16 } } } } }) } };
			REQUIRE(automation.Call("asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sheets/Brush.spritesheet" }, { "values", sheet } }).has_value());
			const Json palette = Json::array({ Json{ { "Sheet", "Assets/Sheets/Brush.spritesheet" }, { "Frame", 0 }, { "Solid", true } } });
			REQUIRE(automation.Call("asset.create", Json{ { "type", "Tilemap" }, { "path", "Assets/Tilemaps/Brush.tilemap" }, { "values", Json{ { "Palette", palette } } } }).has_value());
			REQUIRE(automation.Call("entity.update", Json{ { "entity", field->ToString() }, { "components", Json{ { "TilemapRenderer", Json{ { "Tilemap", "Assets/Tilemaps/Brush.tilemap" } } } } } }).has_value());
			REQUIRE(editor.SetSelection({ *field }, SceneTarget::Edit).has_value());
			test.FrameOk();
			pick("##TilemapBrushTile", 1);
			const VfsPath tilemap = VfsPath::Create("project", "Assets/Tilemaps/Brush.tilemap").value_or(VfsPath());
			const std::string cells = editor.GetVfs().ReadText(tilemap).value_or(std::string());
			const size_t painted = editor.GetHistory().GetUndoCount();
			stroke();
			CHECK(editor.GetHistory().GetUndoCount() == painted + 1);
			CHECK(editor.GetVfs().ReadText(tilemap).value_or(std::string()) != cells);
			CHECK(sourceHolds(before));
		}

		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3J; the W49.1 review, finding 6): the foliage brush beside the terrain
		// brush. Armed, it hides the gizmo and a left stroke queues one foliage.edit (one undo step); arming either brush disarms
		// the other, so a stroke goes to the brush armed last.
		TEST_CASE("SceneViewportPanel: an armed foliage brush hides the gizmo and a left stroke queues one foliage.edit, and arming either brush disarms the other")
		{
			ScenePanelHarness test("SceneFoliageBrush");
			EditorContext& editor = test.GetEditor();
			Test::AutomationFixture& automation = test.GetAutomation();
			// The terrain brush case's raised terrain, with a Foliage of one cube layer on a 1 m grid.
			Buffer raw;
			for (size_t sample = 0; sample < static_cast<size_t>(33) * 33; ++sample)
			{
				raw.push_back(std::byte{ 0x00 });
				raw.push_back(std::byte{ 0x80 });
			}
			const VfsPath heightmap = VfsPath::Create("project", "Heightmaps/Raised.raw").value_or(VfsPath());
			REQUIRE(editor.CreateProjectDirectory(heightmap.GetParent()).has_value());
			REQUIRE(editor.WriteProjectFile(heightmap, raw).has_value());
			REQUIRE(automation.Call("terrain.importHeightmap", Json{ { "source", "Heightmaps/Raised.raw" }, { "path", "Assets/Terrain/Raised.heightfield" } }).has_value());
			const Json layers = Json::array({ Json{ { "Mesh", "engine://Meshes/Cube" }, { "Spacing", 1 } } });
			const auto created = automation.Call("entity.create",
				Json{ { "name", "Field" },
					{ "components", Json{ { "Terrain", Json{ { "Heightfield", "Assets/Terrain/Raised.heightfield" } } }, { "Foliage", Json{ { "Layers", layers } } } } } });
			REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
			const auto field = JsonReader((*created)["entity"]["id"]).ReadUUID();
			REQUIRE(field.has_value());
			REQUIRE(editor.GetViewportState().SetCamera(ExplicitRenderCamera{ .Position = glm::vec3(40.0f, 30.0f, 70.0f), .Target = glm::vec3(0.0f) }).has_value());
			REQUIRE(editor.SetSelection({ *field }, SceneTarget::Edit).has_value());
			test.RefreshCamera();
			test.FrameOk();
			const VfsPath heightfield = VfsPath::Create("project", "Assets/Terrain/Raised.heightfield").value_or(VfsPath());
			// The first edit's instances (FoliageEditing.h: next to the heightfield, named after it and the entity).
			const VfsPath instances = VfsPath::Create("project", std::format("Assets/Terrain/Raised.{}.foliage", field->ToString())).value_or(VfsPath());
			const auto read = [&editor](const VfsPath& path)
			{
				return editor.GetVfs().ReadFile(path).value_or(Buffer());
			};
			const auto translation = [&editor, &field]()
			{
				return editor.GetScene().FindEntityByID(*field).GetComponent<TransformComponent>().Translation;
			};
			// The terrain brush case's picker and stroke.
			const auto pick = [&test](const char* id, int steps)
			{
				test.FrameOk([id]()
				{
					ImGuiWindow* window = ScenePanelHarness::SceneWindow();
					REQUIRE(window != nullptr);
					ImGui::SetWindowFocus(Utils::EditorWindowTitle(EditorPanel::SceneViewport));
					ImGui::SetNavID(window->GetID(id), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
					ImGui::SetNavCursorVisible(true);
				});
				// The opened combo's cursor starts on its current entry: `steps` entries down from it, or up when negative.
				std::vector<ImGuiKey> keys{ ImGuiKey_Space };
				for (int step = 0; step < std::abs(steps); ++step)
					keys.push_back(steps > 0 ? ImGuiKey_DownArrow : ImGuiKey_UpArrow);
				keys.push_back(ImGuiKey_Space);
				for (const ImGuiKey key : keys)
				{
					ImGui::GetIO().AddKeyEvent(key, true);
					test.FrameOk();
					ImGui::GetIO().AddKeyEvent(key, false);
					test.FrameOk();
				}
			};
			const auto stroke = [&test]()
			{
				test.MoveTo(test.Center());
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
				test.FrameOk();
				test.MoveTo(ImVec2(test.Center().x + 80.0f, test.Center().y + 10.0f));
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
				test.FrameOk();
				test.GetContext().Actions.Pump();
				test.FrameOk();
			};

			test.MoveTo(test.Center());
			test.FrameOk();
			REQUIRE(ImGuizmo::IsOver());
			// The foliage picker's first tool, Paint: the stroke goes to the brush, not the gizmo, and is one foliage.edit that
			// makes and assigns the instances.
			pick("##FoliageBrushTool", 1);
			const size_t history = editor.GetHistory().GetUndoCount();
			stroke();
			CHECK_FALSE(test.GetContext().Gizmos.IsDragging());
			CHECK(test.Viewport.Clicks.empty());
			CHECK(translation() == glm::vec3(0.0f));
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetScene().FindEntityByID(*field).GetComponent<FoliageComponent>().Instances.IsValid());
			const Buffer painted = read(instances);
			REQUIRE_FALSE(painted.empty());

			// Arming the terrain brush (Raise) disarms the foliage brush: the stroke raises the heightfield and keeps the instances.
			const Buffer flat = read(heightfield);
			pick("##TerrainBrushTool", 1);
			const size_t raised = editor.GetHistory().GetUndoCount();
			stroke();
			CHECK(editor.GetHistory().GetUndoCount() == raised + 1);
			CHECK(read(heightfield) != flat);
			CHECK(read(instances) == painted);
			// The W49.2 CPU review (finding 6): the foliage brush is disarmed, not merely ignored while the terrain brush captures
			// the strokes: with the terrain brush Off no brush is armed, so the gizmo shows again at the centre.
			pick("##TerrainBrushTool", -1); // from Raise up to Off
			test.MoveTo(test.Center());
			test.FrameOk();
			CHECK(ImGuizmo::IsOver());
			pick("##TerrainBrushTool", 1);

			// Arming the foliage brush again (Erase, the third tool) disarms the terrain brush: the stroke thins the instances and
			// keeps the heightfield.
			const Buffer raisedBytes = read(heightfield);
			pick("##FoliageBrushTool", 3);
			const size_t erased = editor.GetHistory().GetUndoCount();
			stroke();
			CHECK(editor.GetHistory().GetUndoCount() == erased + 1);
			CHECK(read(instances) != painted);
			CHECK(read(heightfield) == raisedBytes);
			CHECK(translation() == glm::vec3(0.0f));
		}

		// M22 (decision 34; the review of W22.2): over the UI preview, a click on the selected element's body keeps it
		// selected and writes nothing, a drag of the body moves it by the pointer's delta in one undo step, and a drag that
		// Escape cancels, or whose scene changed after it began (its entity.update's ifRevision), leaves the element as it was.
		TEST_CASE("SceneViewportPanel: the UI preview moves the selected element with a body drag, and a click, Escape or a changed scene writes nothing")
		{
			ScenePanelHarness test("SceneUiPreviewDrag");
			EditorContext& editor = test.GetEditor();
			REQUIRE(editor.GetViewportState().SetGameResolution(glm::uvec2(400, 300)).has_value());
			UUID panel;
			{
				SceneEdit edit(editor, "Create UI");
				const Entity canvas = editor.GetScene().CreateEntity("Canvas");
				canvas.AddComponent<UiCanvasComponent>();
				// [100, 300] x [50, 150] scene pixels on a canvas of one pixel per unit.
				const Entity element = editor.GetScene().CreateEntity("Panel", canvas);
				element.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f),
					.AnchorMax = glm::vec2(0.0f),
					.Pivot = glm::vec2(0.0f),
					.Position = glm::vec2(100.0f, 50.0f),
					.Size = glm::vec2(200.0f, 100.0f) });
				panel = element.GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(test.GetAutomation().Call("viewport.setOptions", Json{ { "uiPreview", true } }).has_value());
			REQUIRE(editor.SetSelection({ panel }, SceneTarget::Edit).has_value());
			test.Viewport.Image.Width = 400;
			test.Viewport.Image.Height = 300;
			test.FrameOk();
			const EditorViewportRect frame = test.Viewport.Rectangle;
			const float scale = frame.Size.x / 400.0f;
			const auto at = [&frame, scale](glm::vec2 scenePixel)
			{
				return ImVec2(frame.Min.x + scenePixel.x * scale, frame.Min.y + scenePixel.y * scale);
			};
			const auto rect = [&editor, panel]()
			{
				return editor.GetScene().FindEntityByID(panel).GetComponent<UiRectComponent>();
			};
			// A press at `from`, the pointer moved to `to` in five steps (past ImGui's drag threshold), the press held.
			const auto pressAndMove = [&test, &at](glm::vec2 from, glm::vec2 to)
			{
				test.MoveTo(at(from));
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
				test.FrameOk();
				for (int step = 1; step <= 5; ++step)
					test.MoveTo(at(from + (to - from) * (static_cast<float>(step) / 5.0f)));
			};
			const auto release = [&test]()
			{
				ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
				test.FrameOk();
				test.GetContext().Actions.Pump();
			};

			// A click on the selected element's body selects it again and writes nothing.
			size_t history = editor.GetHistory().GetUndoCount();
			pressAndMove(glm::vec2(200.0f, 100.0f), glm::vec2(200.0f, 100.0f));
			release();
			test.FrameOk();
			REQUIRE(editor.GetSelection().size() == 1);
			CHECK(editor.GetSelection().front() == panel);
			CHECK(editor.GetHistory().GetUndoCount() == history);
			CHECK(rect().Position == glm::vec2(100.0f, 50.0f));

			// The body dragged 30 right and 20 down: Position follows by (30, 20) canvas units, within the panel pixel ImGui
			// rounds the pointer to, the size kept, one undo step.
			pressAndMove(glm::vec2(200.0f, 100.0f), glm::vec2(230.0f, 120.0f));
			CHECK(editor.GetHistory().GetUndoCount() == history);
			release();
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(std::abs(rect().Position.x - 130.0f) <= 1.0f / scale);
			CHECK(std::abs(rect().Position.y - 70.0f) <= 1.0f / scale);
			CHECK(rect().Size == glm::vec2(200.0f, 100.0f));
			const UiRectComponent moved = rect();

			// The right edge (now at x 330, y 70 to 170) dragged, then Escape before the release: no write.
			history = editor.GetHistory().GetUndoCount();
			const glm::vec2 edge(moved.Position.x + moved.Size.x, moved.Position.y + moved.Size.y * 0.5f);
			pressAndMove(edge, edge + glm::vec2(40.0f, 0.0f));
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
			test.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
			release();
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == history);
			CHECK(rect().Size == moved.Size);
			CHECK(rect().Position == moved.Position);

			// The right edge dragged while another edit changes the scene: the release's entity.update is refused at once by
			// its ifRevision, so only that edit is recorded and the element keeps its size.
			pressAndMove(edge, edge + glm::vec2(40.0f, 0.0f));
			{
				SceneEdit edit(editor, "Add an entity");
				static_cast<void>(editor.GetScene().CreateEntity("Other"));
				REQUIRE(edit.Commit().has_value());
			}
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			const Status refused = test.Frame();
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Conflict);
			test.GetContext().Actions.Pump();
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(rect().Size == moved.Size);
		}

		// C22.3 (the review of C22.3, its major on the consumers of World canvases' pixels; stream W): the UI preview shows
		// and edits Screen canvases' elements only. An element of a World canvas, whose rectangle is in its canvas's own
		// pixels, is neither selected by a click at those pixels nor given the rect tool's handles while selected (a World
		// canvas is placed by its entity's Transform and its elements are edited in the inspector or with entity.update).
		TEST_CASE("SceneViewportPanel: the UI preview neither selects nor resizes an element of a World canvas")
		{
			ScenePanelHarness test("SceneUiPreviewWorld");
			EditorContext& editor = test.GetEditor();
			REQUIRE(editor.GetViewportState().SetGameResolution(glm::uvec2(400, 300)).has_value());
			UUID sign;
			{
				SceneEdit edit(editor, "Create UI");
				const Entity board = editor.GetScene().CreateEntity("Board");
				board.AddComponent<UiCanvasComponent>(UiCanvasComponent{ .RenderMode = UiCanvasRenderMode::World, .WorldWidth = 400, .WorldHeight = 300 });
				// [100, 300] x [50, 150] in the World canvas's own pixels.
				const Entity element = editor.GetScene().CreateEntity("Sign", board);
				element.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f),
					.AnchorMax = glm::vec2(0.0f),
					.Pivot = glm::vec2(0.0f),
					.Position = glm::vec2(100.0f, 50.0f),
					.Size = glm::vec2(200.0f, 100.0f) });
				sign = element.GetUUID();
				REQUIRE(edit.Commit().has_value());
			}
			REQUIRE(test.GetAutomation().Call("viewport.setOptions", Json{ { "uiPreview", true } }).has_value());
			REQUIRE(editor.SetSelection({}, SceneTarget::Edit).has_value());
			test.Viewport.Image.Width = 400;
			test.Viewport.Image.Height = 300;
			test.FrameOk();
			const EditorViewportRect frame = test.Viewport.Rectangle;
			REQUIRE(frame.Size.x > 0.0f);
			const float scale = frame.Size.x / 400.0f;
			const auto at = [&frame, scale](glm::vec2 scenePixel)
			{
				return ImVec2(frame.Min.x + scenePixel.x * scale, frame.Min.y + scenePixel.y * scale);
			};
			const auto rect = [&editor, sign]() -> const UiRectComponent&
			{
				return editor.GetScene().FindEntityByID(sign).GetComponent<UiRectComponent>();
			};

			// A click inside the sign's canvas-pixel rectangle selects nothing.
			test.MoveTo(at(glm::vec2(200.0f, 100.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			CHECK(editor.GetSelection().empty());

			// Selected in the hierarchy, its canvas-pixel right edge takes no handle drag: nothing is written.
			REQUIRE(editor.SetSelection({ sign }, SceneTarget::Edit).has_value());
			test.FrameOk();
			const size_t history = editor.GetHistory().GetUndoCount();
			test.MoveTo(at(glm::vec2(300.0f, 100.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk();
			for (int step = 1; step <= 5; ++step)
				test.MoveTo(at(glm::vec2(300.0f + 10.0f * static_cast<float>(step), 100.0f)));
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			test.GetContext().Actions.Pump();
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == history);
			CHECK(rect().Size == glm::vec2(200.0f, 100.0f));
			CHECK(rect().Position == glm::vec2(100.0f, 50.0f));
		}
	}

}
