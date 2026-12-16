#include "EditorPCH.h"
#include "Editor/Tools/FoliageBrush.h"

#include "Editor/EditorPanelContext.h"
#include "Editor/Ui/EditorStyle.h"
#include "Editor/Viewport/EditorViewportHost.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Foliage/FoliageEditing.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Viewport/EditorViewportState.h"
#include "EditorCore/Viewport/GizmoController.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace Engine {

	namespace {

		// The tool picker's entries after "Off": the stroke tools, in the registry's order (Fill and Clear are the inspector's).
		constexpr std::array<std::pair<FoliageTool, std::string_view>, 4> BrushTools = { { { FoliageTool::Paint, "Paint" }, { FoliageTool::Place, "Place" },
			{ FoliageTool::Erase, "Erase" }, { FoliageTool::Snap, "Snap" } } };

		// Continues the toolbar's row when an item of `width` still fits before `toolbarRight` (SceneViewportPanel's rule).
		void PlaceToolbarItem(float toolbarRight, float width)
		{
			if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= toolbarRight)
				ImGui::SameLine();
		}

		// foliage.edit's name of `tool` (the registry's).
		std::string_view GetToolName(FoliageTool tool)
		{
			switch (tool)
			{
				case FoliageTool::Fill:  return "Fill";
				case FoliageTool::Paint: return "Paint";
				case FoliageTool::Place: return "Place";
				case FoliageTool::Erase: return "Erase";
				case FoliageTool::Snap:  return "Snap";
				case FoliageTool::Clear: return "Clear";
			}
			return "Paint";
		}

	}

	Json MakeFoliageEditParams(UUID entity, const FoliageBrushSettings& settings, std::span<const glm::vec3> points)
	{
		Json params{ { "entity", entity.ToString() }, { "tool", GetToolName(settings.Tool) }, { "layer", settings.Layer } };
		if (!points.empty())
		{
			Json list = Json::array();
			for (const glm::vec3& point : points)
				list.push_back(Json::array({ point.x, point.y, point.z }));
			params["points"] = std::move(list);
			params["radius"] = settings.Radius;
			params["strength"] = settings.Strength;
		}
		return params;
	}

	std::optional<Json> DrawFoliageLayerActions(EditorPanelContext& context, UUID entity)
	{
		EditorContext& editor = context.Editor;
		if (editor.ShowsPlayScene() || !editor.HasScene())
			return std::nullopt;
		const ConstEntity found = std::as_const(editor.GetScene()).FindEntityByID(entity);
		const FoliageComponent* foliage = found.IsValid() ? found.TryGetComponent<FoliageComponent>() : nullptr;
		if (foliage == nullptr)
			return std::nullopt;
		// The instances as loaded: their counts per layer (nothing loaded reads as none).
		AssetRef<FoliageData> data;
		if (const AssetHandle handle = foliage->Instances.GetHandle(); handle.IsValid())
		{
			if (const Result<AssetRef<Asset>> loaded = editor.GetAssets().Load(handle); loaded)
				data = AssetCast<FoliageData>(*loaded);
		}
		std::optional<Json> pressed;
		const bool disabled = editor.IsReadOnly() || editor.GetPlay().IsPlaying();
		for (uint32_t layer = 0; layer < foliage->Layers.size(); ++layer)
		{
			const size_t count = data != nullptr && layer < data->Layers.size() ? data->Layers[layer].size() : 0;
			ImGui::TextUnformatted(std::format("Layer {}: {} instance(s)", layer, count).c_str());
			ImGui::SameLine();
			ImGui::BeginDisabled(disabled || !foliage->Layers[layer].Mesh.GetHandle().IsValid());
			const FoliageBrushSettings fill{ .Tool = FoliageTool::Fill, .Layer = layer };
			if (Utils::EditorToolbarButton(std::format("Fill###FoliageFill{}", layer).c_str(),
					"Fills the whole terrain with the layer by its placement rules, replacing its instances: one undoable foliage.edit"))
				pressed = MakeFoliageEditParams(entity, fill, {});
			ImGui::SameLine();
			const FoliageBrushSettings clear{ .Tool = FoliageTool::Clear, .Layer = layer };
			if (Utils::EditorToolbarButton(std::format("Clear###FoliageClear{}", layer).c_str(), "Removes every instance of the layer: one undoable foliage.edit"))
				pressed = MakeFoliageEditParams(entity, clear, {});
			ImGui::EndDisabled();
		}
		return pressed;
	}

	bool FoliageBrush::DrawControls(EditorPanelContext& context, float toolbarRight)
	{
		m_Target.reset();
		m_Enabled = false;
		EditorContext& editor = context.Editor;
		// The edit scene only, while the scene view shows it: a play scene's foliage is never edited.
		const Scene* scene = !editor.ShowsPlayScene() && editor.HasScene() ? &editor.GetScene() : nullptr;
		const std::span<const UUID> selection = editor.GetSelection();
		ConstEntity entity;
		if (scene != nullptr && editor.GetSelectionTarget() == SceneTarget::Edit && selection.size() == 1)
			entity = scene->FindEntityByID(selection.front());
		const FoliageComponent* foliage = entity.IsValid() ? entity.TryGetComponent<FoliageComponent>() : nullptr;
		const TerrainComponent* terrain = entity.IsValid() ? entity.TryGetComponent<TerrainComponent>() : nullptr;
		if (foliage == nullptr || foliage->Layers.empty() || terrain == nullptr || !terrain->Heightfield.GetHandle().IsValid())
		{
			m_PickedFor = UUID();
			m_Active = false;
			m_Heightfield.reset();
			return false;
		}
		if (m_PickedFor != entity.GetUUID())
		{
			m_PickedFor = entity.GetUUID();
			m_Active = false;
		}
		const AssetHandle handle = terrain->Heightfield.GetHandle();
		EditorAssetManager& assets = editor.GetAssets();
		const uint64_t version = assets.GetVersion(handle);
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		const AssetRef<HeightfieldData> heightfield = loaded ? AssetCast<HeightfieldData>(*loaded) : AssetRef<HeightfieldData>();
		if (!heightfield)
		{
			// The terrain brush shows why ("Terrain unavailable"); the foliage brush shows nothing without a surface.
			m_Active = false;
			m_Heightfield.reset();
			return false;
		}
		if (!m_Heightfield.has_value() || m_HeightfieldHandle != handle || m_HeightfieldVersion != version)
		{
			m_Heightfield = *heightfield;
			m_HeightfieldHandle = handle;
			m_HeightfieldVersion = version;
		}
		const uint32_t layers = static_cast<uint32_t>(foliage->Layers.size());
		m_Settings.Layer = std::min(m_Settings.Layer, layers - 1);
		m_Target = Target{ .Entity = entity.GetUUID(),
			.Heightfield = handle,
			.World = TransformSystem::ComputeWorldMatrix(entity),
			.Extent = TerrainExtent{ .Size = terrain->Size, .HeightScale = terrain->HeightScale },
			.Layers = layers };

		const float scale = Utils::EditorUiScale();
		const float pickerWidth = 120.0f * scale;
		PlaceToolbarItem(toolbarRight, pickerWidth);
		bool picked = false;
		const bool disabled = editor.IsReadOnly() || context.Gizmos.IsDragging() || editor.GetPlay().IsPlaying();
		ImGui::BeginDisabled(disabled);
		ImGui::SetNextItemWidth(pickerWidth);
		const std::string preview = m_Active ? std::format("Foliage: {}", GetToolName(m_Settings.Tool)) : std::string("Foliage: off");
		if (ImGui::BeginCombo("##FoliageBrushTool", preview.c_str()))
		{
			if (ImGui::Selectable("Off###FoliageBrushOff", !m_Active))
				m_Active = false;
			if (!m_Active)
				ImGui::SetItemDefaultFocus();
			for (const auto& [tool, name] : BrushTools)
			{
				const bool current = m_Active && m_Settings.Tool == tool;
				const std::string label = std::format("{}###FoliageBrush{}", name, name);
				if (ImGui::Selectable(label.c_str(), current))
				{
					m_Settings.Tool = tool;
					m_Active = true;
					picked = true;
				}
				if (current)
					ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Foliage tool: the left button paints, places, erases or snaps a layer's instances under the cursor, each stroke one undoable foliage.edit");
		PlaceToolbarItem(toolbarRight, ImGui::CalcTextSize("Brush").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (Utils::EditorToolbarButton("Brush###FoliageBrushSettings", "The foliage brush's layer, radius and strength"))
			ImGui::OpenPopup("FoliageBrushSettings");
		if (ImGui::BeginPopup("FoliageBrushSettings"))
		{
			int layer = static_cast<int>(m_Settings.Layer);
			ImGui::SetNextItemWidth(160.0f * scale);
			if (ImGui::SliderInt("Layer", &layer, 0, static_cast<int>(layers) - 1, "%d", ImGuiSliderFlags_AlwaysClamp))
				m_Settings.Layer = static_cast<uint32_t>(std::clamp(layer, 0, static_cast<int>(layers) - 1));
			ImGui::SetNextItemWidth(160.0f * scale);
			ImGui::DragFloat("Radius (m)", &m_Settings.Radius, 0.05f, 0.05f, MaxFoliageBrushRadius, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SetNextItemWidth(160.0f * scale);
			ImGui::SliderFloat("Strength", &m_Settings.Strength, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::EndPopup();
		}
		ImGui::EndDisabled();
		m_Enabled = !disabled;
		return picked;
	}

	bool FoliageBrush::IsArmed() const
	{
		return m_Target.has_value() && m_Active;
	}

	Result<std::optional<glm::vec3>> FoliageBrush::FindCursorPoint(const EditorViewportRect& rectangle, const EditorViewportImage& image) const
	{
		const ImVec2 pointer = ImGui::GetIO().MousePos;
		const std::optional<EditorViewportPixel> pixel = ToViewportPixel(rectangle, { pointer.x, pointer.y });
		if (!pixel || image.Width == 0 || image.Height == 0 || !m_Target.has_value() || !m_Heightfield.has_value())
			return std::optional<glm::vec3>();
		// The scene view's editor camera has no PixelPerfectCamera output: the identity mapping, as the view's drop uses.
		const RenderOutputMapping mapping = ComputeRenderOutputMapping(image.Width, image.Height, RenderOutputSettings{});
		ENGINE_TRY_ASSIGN(const std::optional<RenderRayInterval> ray, ComputeOutputPixelRayInterval(image.Camera, mapping, pixel->X, pixel->Y));
		if (!ray)
			return std::optional<glm::vec3>();
		// M68 (decision 3K): the terrain's matrix is the world's, so the ray leaves the image's render space first.
		return IntersectTerrainSurface(ToWorldRay(ray->Ray, image.Origin), m_Target->World, *m_Heightfield, m_Target->Extent);
	}

	Status FoliageBrush::ExtendStroke(const EditorViewportRect& rectangle, const EditorViewportImage& image)
	{
		ENGINE_TRY_ASSIGN(const std::optional<glm::vec3> point, FindCursorPoint(rectangle, image));
		if (!point)
			return {};
		Stroke& stroke = *m_Stroke;
		const glm::vec3 local(glm::affineInverse(m_Target->World) * glm::vec4(*point, 1.0f));
		const glm::vec2 localXZ(local.x, local.z);
		if (stroke.LastLocal.has_value())
		{
			// Place puts one instance a radius; the other tools take a dab every quarter of the radius.
			const float step = stroke.Settings.Tool == FoliageTool::Place ? stroke.Settings.Radius : 0.25f * stroke.Settings.Radius;
			const glm::vec2 moved = localXZ - *stroke.LastLocal;
			if (glm::dot(moved, moved) < step * step)
				return {};
		}
		if (stroke.Points.size() == MaxFoliageStrokePoints)
			return MakeError(ErrorCode::InvalidArgument, "The foliage brush stroke holds more than {} points; paint in shorter strokes", MaxFoliageStrokePoints);
		stroke.Points.push_back(*point);
		stroke.LastLocal = localXZ;
		return {};
	}

	Result<std::optional<Json>> FoliageBrush::Update(const EditorViewportRect& rectangle, const EditorViewportImage& image, const TerrainBrush::PointerInput& input)
	{
		if (m_Stroke)
		{
			const bool sameTarget = m_Target && m_Active && m_Enabled && m_Target->Entity == m_Stroke->Entity && m_Target->Heightfield == m_Stroke->Heightfield;
			if (!sameTarget || !input.ImageShown)
			{
				m_Stroke.reset();
				return MakeError(ErrorCode::Conflict, "The foliage brush stroke was cancelled: its terrain, the selection, play or the scene view changed");
			}
			const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
			if (const Status extended = ExtendStroke(rectangle, image); !extended)
			{
				m_Stroke.reset();
				return std::unexpected(extended.error());
			}
			if (held)
			{
				if (const auto point = FindCursorPoint(rectangle, image); point && point->has_value())
					DrawTerrainBrushCircle(rectangle, image, m_Target->World, *m_Heightfield, m_Target->Extent, **point, m_Settings.Radius);
				return std::optional<Json>();
			}
			const Stroke stroke = std::move(*m_Stroke);
			m_Stroke.reset();
			if (stroke.Points.empty())
				return std::optional<Json>();
			return std::optional<Json>(MakeFoliageEditParams(stroke.Entity, stroke.Settings, stroke.Points));
		}
		if (!IsArmed() || !m_Enabled || !input.ImageShown || input.Captured)
			return std::optional<Json>();
		if (rectangle.Hovered)
		{
			if (const Result<std::optional<glm::vec3>> hovered = FindCursorPoint(rectangle, image); hovered && hovered->has_value())
				DrawTerrainBrushCircle(rectangle, image, m_Target->World, *m_Heightfield, m_Target->Extent, **hovered, m_Settings.Radius);
		}
		// Alt with the left button stays the camera's (orbit).
		if (!input.LeftPressed || ImGui::GetIO().KeyAlt)
			return std::optional<Json>();
		m_Stroke = Stroke{ .Entity = m_Target->Entity, .Heightfield = m_Target->Heightfield, .Settings = m_Settings, .Points = {}, .LastLocal = std::nullopt };
		if (const Status extended = ExtendStroke(rectangle, image); !extended)
		{
			m_Stroke.reset();
			return std::unexpected(extended.error());
		}
		return std::optional<Json>();
	}

}
