#pragma once

#include "Editor/Tools/TerrainBrush.h"
#include "EditorCore/Foliage/FoliagePlacement.h"
#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// The scene view's foliage brush and the inspector's foliage actions (M49, Docs/Decisions/0068-m49-scatter.md decision 3J): a
// file of its own that SceneViewportPanel and InspectorPanel only call, TerrainBrush's model (Editor/Tools/TerrainBrush.h).
// Each stroke, press to release, is one foliage.edit with the world points the cursor picked on the surface, and each of
// the inspector's Fill and Clear one foliage.edit without points: the method's own action, so a stroke made in the editor
// writes exactly the bytes foliage.edit writes for those points, with the method's checks and its one undo step (Roadmap
// rule 5).

namespace Engine {

	struct EditorPanelContext;
	struct EditorViewportImage;
	struct EditorViewportRect;

	// What one stroke of the brush does: foliage.edit's tool, layer, radius and strength.
	struct FoliageBrushSettings
	{
		FoliageTool Tool = FoliageTool::Paint;
		uint32_t Layer = 0;
		float Radius = 4.0f;   // metres, (0, 1000]
		float Strength = 1.0f; // [0, 1]
	};

	// foliage.edit's params of a stroke of `settings` through the world points `points` on the edit scene's `entity`:
	// {entity, tool, layer, points, radius, strength}, without points when `points` is empty (Fill, Clear). Pure.
	[[nodiscard]] Json MakeFoliageEditParams(UUID entity, const FoliageBrushSettings& settings, std::span<const glm::vec3> points);

	// The inspector's foliage actions for the edit scene's `entity` (InspectorPanel calls it above the Foliage's fields, for
	// one selected entity of the edit scene): each layer's instance count in its Instances as loaded, with a Fill and a Clear
	// button (disabled for a layer without a Mesh, and while the editor is read-only or playing). Returns the pressed
	// button's foliage.edit params for the caller to queue, nullopt otherwise. Main thread inside ImGui.
	[[nodiscard]] std::optional<Json> DrawFoliageLayerActions(EditorPanelContext& context, UUID entity);

	// The brush. Its target is the one selected entity of the edit scene, shown in the scene view (no run-time edits, Backlog
	// §6), when it holds a Foliage with at least one layer and a Terrain whose Heightfield loads: only then do its controls
	// show in the scene view's toolbar, so no editor-UI golden changes: a tool picker ("Off", Paint, Place, Erase, Snap; the
	// inspector holds Fill and Clear) and a Brush popup with the layer, the radius and the strength. Picking a tool arms it and
	// disarms the terrain brush, and arming the terrain brush disarms it (SceneViewportPanel). Armed, it hides the gizmo and
	// takes the image's left presses (Alt with the left button still orbits; the right and middle buttons still navigate), and
	// draws its circle on the surface under the cursor. A stroke adds the surface point under the cursor (IntersectTerrainSurface
	// through the displayed image's camera) at the press and whenever the cursor has moved a quarter of the radius from the
	// last point (Place: the whole radius), the release's point included, and on release becomes one foliage.edit
	// (MakeFoliageEditParams). A selection, terrain or scene change, play starting or the image going away during a stroke
	// cancels it with a Conflict, editing nothing; a stroke past MaxFoliageStrokePoints points is refused when it crosses the
	// limit. Main thread inside ImGui; keeps only UI presentation state (the settings, the stroke's points), no entity,
	// component or asset pointer across frames.
	class FoliageBrush
	{
	public:
		// Finds the target and, when there is one, draws the controls in the toolbar's row (wrapping before `toolbarRight` as
		// the other tools do), disabled while the editor is read-only, playing or a gizmo drag runs. A new target keeps the
		// settings and turns the tool off. Returns whether a tool was picked in this frame (the caller disarms the terrain
		// brush).
		[[nodiscard]] bool DrawControls(EditorPanelContext& context, float toolbarRight);
		// Whether the brush takes the image's left presses (see the class comment).
		[[nodiscard]] bool IsArmed() const;
		// Whether a stroke holds the pointer.
		[[nodiscard]] bool IsStroking() const { return m_Stroke.has_value(); }
		// Turns the tool off; a stroke in progress is cancelled at the next Update.
		void Disarm() { m_Active = false; }
		// Begins, extends and ends strokes and draws the brush's circle; call it once per frame after the image item, with
		// `rectangle` and `image` the displayed image's. Returns a finished stroke's foliage.edit params for the caller to
		// submit, nullopt otherwise. Errors: those of the image's ray (ComputeOutputPixelRayInterval); Conflict for a stroke
		// cancelled by a change of its target; InvalidArgument for a stroke past MaxFoliageStrokePoints points.
		[[nodiscard]] Result<std::optional<Json>> Update(const EditorViewportRect& rectangle, const EditorViewportImage& image, const TerrainBrush::PointerInput& input);
	private:
		// This frame's target: values only, read again every frame.
		struct Target
		{
			UUID Entity{};
			AssetHandle Heightfield{};
			glm::mat4 World = glm::mat4(1.0f);
			TerrainExtent Extent{};
			uint32_t Layers = 0;
		};
		struct Stroke
		{
			UUID Entity{};
			AssetHandle Heightfield{};
			FoliageBrushSettings Settings{};
			std::vector<glm::vec3> Points{};      // world space, in stroke order
			std::optional<glm::vec2> LastLocal{}; // the last point in the terrain's local XZ plane
		};

		// The surface point under the cursor, or nullopt.
		[[nodiscard]] Result<std::optional<glm::vec3>> FindCursorPoint(const EditorViewportRect& rectangle, const EditorViewportImage& image) const;
		// Adds the cursor's point to the stroke when it is the first or far enough from the last.
		[[nodiscard]] Status ExtendStroke(const EditorViewportRect& rectangle, const EditorViewportImage& image);

		std::optional<Target> m_Target{};
		std::optional<Stroke> m_Stroke{};
		// A copy of the target's heightfield as loaded at its version (FindCursorPoint and the circle sample it).
		std::optional<HeightfieldData> m_Heightfield{};
		AssetHandle m_HeightfieldHandle{};
		uint64_t m_HeightfieldVersion = 0;
		UUID m_PickedFor{};    // the target entity the picked tool belongs to
		bool m_Active = false; // a tool is picked (m_Settings.Tool)
		FoliageBrushSettings m_Settings{};
		bool m_Enabled = false; // the controls drew enabled in this frame
	};

}
