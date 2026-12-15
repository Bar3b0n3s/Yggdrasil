#include "TestsPCH.h"

#include "Editor/Tools/FoliageBrush.h"

#include "Editor/PanelInteractionFixture.h"
#include "Editor/Viewport/EditorViewportHost.h"
#include "EditorCore/Commands/CommandHistory.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The scene view's foliage brush and the inspector's foliage actions (M49, Docs/Decisions/0068-m49-scatter.md decision 3J): a
// stroke made in the view becoming the one foliage.edit of the points it picked, and a layer's Fill and Clear each one
// foliage.edit, as TerrainBrushTests.cpp tests the terrain brush.

namespace Engine {

	namespace {

		// The brush drawn into one window, over a displayed image of the edit scene seen from above at an angle, beside the
		// inspector's layer actions of `ActionsFor` (when set).
		class FoliageHarness
		{
		public:
			explicit FoliageHarness(std::string_view label)
				: m_Fixture(label)
			{
				Rectangle = EditorViewportRect{ .Min = glm::vec2(100.0f, 400.0f), .Size = glm::vec2(640.0f, 360.0f), .ImageSize = glm::uvec2(640, 360), .Focused = true, .Hovered = true };
				Image.Texture = static_cast<ImTextureID>(7);
				Image.Width = 640;
				Image.Height = 360;
			}

			void RefreshCamera()
			{
				const ExplicitRenderCamera camera{ .Position = glm::vec3(32.0f, 40.0f, 90.0f), .Target = glm::vec3(32.0f, 0.0f, 32.0f) };
				const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(GetEditor().GetScene(),
					{ .Camera = RenderCameraSource::Explicit, .ExplicitCamera = camera, .Width = Image.Width, .Height = Image.Height });
				REQUIRE(snapshot.has_value());
				Image.Camera = snapshot->Camera;
				Image.Origin = snapshot->Origin; // M68: the render space of Camera, as the host keeps it
			}

			void FrameOk(bool leftPressed = false, const std::function<void()>& before = {})
			{
				const Status status = m_Ui.Frame([this, leftPressed, &before]() -> Status
				{
					if (before)
						before();
					static_cast<void>(Brush.DrawControls(m_Fixture.GetContext(), 1000.0f));
					Last = Brush.Update(Rectangle, Image, { .ImageShown = true, .Captured = false, .LeftPressed = leftPressed });
					if (ActionsFor.has_value())
					{
						// The frame a button is pressed returns its params; the others return nothing.
						if (std::optional<Json> pressed = DrawFoliageLayerActions(m_Fixture.GetContext(), *ActionsFor))
							Action = std::move(pressed);
					}
					return {};
				});
				REQUIRE_MESSAGE(status.has_value(), (status ? std::string() : status.error().ToString()));
			}

			// Presses the item `id` of the window with the keyboard: Space on it once it holds the navigation.
			void PressWithKeyboard(std::string_view id)
			{
				FrameOk(false, [id]()
				{
					ImGuiWindow* window = ImGui::GetCurrentWindow();
					ImGui::SetWindowFocus();
					ImGui::SetNavID(window->GetID(std::string(id).c_str()), ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect());
					ImGui::SetNavCursorVisible(true);
				});
			}

			void Key(ImGuiKey key)
			{
				ImGui::GetIO().AddKeyEvent(key, true);
				FrameOk();
				ImGui::GetIO().AddKeyEvent(key, false);
				FrameOk();
			}

			// Picks the tool picker's entry `steps` below "Off" (Paint, Place, Erase, Snap).
			void PickTool(int steps)
			{
				PressWithKeyboard("##FoliageBrushTool");
				Key(ImGuiKey_Space);
				for (int step = 0; step < steps; ++step)
					Key(ImGuiKey_DownArrow);
				Key(ImGuiKey_Space);
			}

			void MoveTo(glm::vec2 position)
			{
				ImGui::GetIO().AddMousePosEvent(position.x, position.y);
				FrameOk();
			}

			[[nodiscard]] glm::vec3 SurfaceAt(glm::vec2 position, UUID entity)
			{
				const std::optional<EditorViewportPixel> pixel = ToViewportPixel(Rectangle, position);
				REQUIRE(pixel.has_value());
				const RenderOutputMapping mapping = ComputeRenderOutputMapping(Image.Width, Image.Height, RenderOutputSettings{});
				const auto ray = ComputeOutputPixelRayInterval(Image.Camera, mapping, pixel->X, pixel->Y);
				REQUIRE(ray.has_value());
				REQUIRE(ray->has_value());
				const ConstEntity found = GetEditor().GetScene().FindEntityByID(entity);
				const TerrainComponent& terrain = found.GetComponent<TerrainComponent>();
				const Result<AssetRef<Asset>> loaded = GetEditor().GetAssets().Load(terrain.Heightfield.GetHandle());
				REQUIRE(loaded.has_value());
				const std::optional<glm::vec3> point = IntersectTerrainSurface((*ray)->Ray, TransformSystem::ComputeWorldMatrix(found), *AssetCast<HeightfieldData>(*loaded),
					{ .Size = terrain.Size, .HeightScale = terrain.HeightScale });
				REQUIRE(point.has_value());
				return *point;
			}

			// Queues `params` as the scene view and the inspector queue them (the user's origin) and returns the result.
			[[nodiscard]] Json Submit(const Json& params)
			{
				const Result<uint64_t> ticket = GetContext().Actions.Submit("foliage.edit", params);
				REQUIRE(ticket.has_value());
				GetContext().Actions.Pump();
				const auto completion = GetContext().Actions.TakeResult(*ticket);
				REQUIRE(completion.has_value());
				REQUIRE(completion->has_value());
				REQUIRE_MESSAGE((*completion)->has_value(), (**completion).error().ToString());
				return ***completion;
			}

			[[nodiscard]] EditorContext& GetEditor() { return m_Fixture.GetContext().Editor; }
			[[nodiscard]] EditorPanelContext& GetContext() { return m_Fixture.GetContext(); }
			[[nodiscard]] Test::AutomationFixture& GetAutomation() { return m_Fixture.GetAutomation(); }

			FoliageBrush Brush{};
			EditorViewportImage Image{};
			EditorViewportRect Rectangle{};
			Result<std::optional<Json>> Last = std::optional<Json>();
			std::optional<UUID> ActionsFor{};
			std::optional<Json> Action{};
		private:
			Test::PanelInteractionFixture m_Fixture;
			Test::PanelInteractionUi m_Ui{ false };
		};

		// A flat 64 m terrain with a Foliage of one cube layer spaced 2 m.
		UUID CreateMeadow(FoliageHarness& test)
		{
			Test::AutomationFixture& automation = test.GetAutomation();
			REQUIRE(automation.Call("asset.create", Json{ { "type", "Heightfield" }, { "path", "Assets/Terrain/Field.heightfield" } }).has_value());
			const Json components{ { "Terrain", Json{ { "Heightfield", "Assets/Terrain/Field.heightfield" } } },
				{ "Foliage", Json{ { "Layers", Json::array({ Json{ { "Mesh", "engine://Meshes/Cube" }, { "Spacing", 2 } } }) } } } };
			const auto created = automation.Call("entity.create", Json{ { "name", "Field" }, { "components", components } });
			REQUIRE_MESSAGE(created.has_value(), (created ? std::string() : created.error().ToString()));
			const auto field = JsonReader((*created)["entity"]["id"]).ReadUUID();
			REQUIRE(field.has_value());
			return *field;
		}

		// The instances of every layer of the Foliage of `entity`, as loaded.
		size_t CountInstances(EditorContext& editor, UUID entity)
		{
			const FoliageComponent& foliage = editor.GetScene().FindEntityByID(entity).GetComponent<FoliageComponent>();
			if (!foliage.Instances.IsValid())
				return 0;
			const Result<AssetRef<Asset>> loaded = editor.GetAssets().Load(foliage.Instances.GetHandle());
			REQUIRE(loaded.has_value());
			return CountFoliageInstances(*AssetCast<FoliageData>(*loaded));
		}

	}

	TEST_SUITE("Editor")
	{
		TEST_CASE("FoliageBrush: a left stroke in the scene view is one foliage.edit of the points it picked on the surface, one undo step")
		{
			FoliageHarness test("FoliageBrushStroke");
			EditorContext& editor = test.GetEditor();
			const UUID field = CreateMeadow(test);
			test.RefreshCamera();

			// Without a selected Foliage there are no controls, and the brush takes nothing.
			test.FrameOk();
			CHECK_FALSE(test.Brush.IsArmed());
			REQUIRE(editor.SetSelection({ field }, SceneTarget::Edit).has_value());
			test.FrameOk();
			CHECK_FALSE(test.Brush.IsArmed());
			// The picker's first tool, Paint, arms it.
			test.PickTool(1);
			REQUIRE(test.Brush.IsArmed());

			const glm::vec2 start = test.Rectangle.Min + glm::vec2(320.0f, 180.0f);
			const glm::vec2 end = start + glm::vec2(120.0f, 20.0f);
			const std::vector<glm::vec3> expected{ test.SurfaceAt(start, field), test.SurfaceAt(end, field) };
			test.MoveTo(start);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk(true);
			REQUIRE(test.Last.has_value());
			CHECK_FALSE(test.Last->has_value());
			CHECK(test.Brush.IsStroking());
			test.MoveTo(end);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			REQUIRE(test.Last.has_value());
			REQUIRE(test.Last->has_value());
			CHECK_FALSE(test.Brush.IsStroking());
			const Json params = **test.Last;
			CHECK(params == MakeFoliageEditParams(field, FoliageBrushSettings{}, expected));

			// Queued as the scene view queues it, the stroke is one foliage.edit, one undo step of the user's, that makes the
			// Foliage's instances.
			const size_t history = editor.GetHistory().GetUndoCount();
			const Json painted = test.Submit(params);
			CHECK(painted["createdInstances"] == Json(true));
			CHECK(JsonReader(painted["added"]).ReadUInt32().value_or(0) > 0);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetHistory().GetEntries(1).front().Origin == CommandOrigin::User);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Paint Foliage");

			// A selection change during a stroke cancels it with a Conflict, and nothing is queued.
			test.MoveTo(start);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			test.FrameOk(true);
			REQUIRE(test.Brush.IsStroking());
			REQUIRE(editor.SetSelection({}, SceneTarget::Edit).has_value());
			test.FrameOk();
			REQUIRE_FALSE(test.Last.has_value());
			CHECK(test.Last.error().GetCode() == ErrorCode::Conflict);
			CHECK_FALSE(test.Brush.IsStroking());
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			test.FrameOk();
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			// Disarm turns the tool off.
			REQUIRE(editor.SetSelection({ field }, SceneTarget::Edit).has_value());
			test.FrameOk();
			test.PickTool(2);
			REQUIRE(test.Brush.IsArmed());
			test.Brush.Disarm();
			CHECK_FALSE(test.Brush.IsArmed());
		}

		TEST_CASE("FoliageBrush: the inspector's Fill and Clear of a layer are each one foliage.edit of that layer")
		{
			FoliageHarness test("FoliageLayerActions");
			EditorContext& editor = test.GetEditor();
			const UUID field = CreateMeadow(test);
			test.ActionsFor = field;
			test.FrameOk();
			CHECK_FALSE(test.Action.has_value());
			// Fill: the 64 m terrain's 32 x 32 grid cells at the layer's default density.
			test.PressWithKeyboard("Fill###FoliageFill0");
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
			test.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
			test.FrameOk();
			REQUIRE(test.Action.has_value());
			const Json fill = *test.Action;
			CHECK(fill == MakeFoliageEditParams(field, FoliageBrushSettings{ .Tool = FoliageTool::Fill, .Layer = 0 }, {}));
			CHECK_FALSE(fill.contains("points"));
			const Json filled = test.Submit(fill);
			CHECK(filled["added"] == Json(1024));
			CHECK(CountInstances(editor, field) == 1024);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Fill Foliage");
			// Clear empties the layer.
			test.Action.reset();
			test.PressWithKeyboard("Clear###FoliageClear0");
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
			test.FrameOk();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
			test.FrameOk();
			REQUIRE(test.Action.has_value());
			const Json cleared = test.Submit(*test.Action);
			CHECK(cleared["removed"] == Json(1024));
			CHECK(CountInstances(editor, field) == 0);
		}
	}

}
