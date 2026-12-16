#pragma once

#include "EditorCore/Terrain/TerrainEditing.h"
#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// The scene view's terrain sculpt and paint tool (M26, C-TERR-EDIT; Docs/Decisions/0037-m26-contract.md decision 23): a
// file of its own that SceneViewportPanel only calls (ADR 0028's phase-3 ledger: SceneViewportPanel is M24's). The tool is
// TerrainBrush, not "TerrainTool", which names terrain.edit's tools (EditorCore/Terrain/TerrainEditing.h). Each stroke,
// press to release, is one terrain.edit with the world points the cursor picked on the surface, the method's own action, so
// a stroke made in the editor writes exactly the bytes terrain.edit writes for those points, with the method's checks and
// its one undo step (Roadmap rule 5).

namespace Engine {

	struct EditorPanelContext;
	struct EditorViewportImage;
	struct EditorViewportRect;

	// The most points one stroke of the brush holds: terrain.edit's limit.
	inline constexpr size_t MaxTerrainBrushPoints = 4096;
	// The most layers the brush's Paint slider offers: terrain.edit's layers 0 to 7 (TerrainComponent.h's MaxTerrainLayers; M54,
	// Docs/Decisions/0074-m54-terrain-for-islands.md decision 3G). The slider runs to the target's layer count
	// (GetTerrainBrushPaintLayers).
	inline constexpr uint32_t TerrainBrushPaintLayers = 8;

	// M54: the layers the brush's Paint slider offers for a Terrain of `layers` layers: their count, at least 1 (a terrain
	// without layers draws one white layer) and at most TerrainBrushPaintLayers. Pure.
	[[nodiscard]] uint32_t GetTerrainBrushPaintLayers(size_t layers);

	// M54 (the W54.3 review's finding 5): the Paint layer a stroke of the brush paints on a Terrain of `layers` layers: `layer`,
	// at most the last layer the slider offers (GetTerrainBrushPaintLayers(layers) - 1), so a layer picked on another terrain
	// never paints past this one's layers (a SplatMap2 for a layer that never shows). Pure.
	[[nodiscard]] uint32_t ClampTerrainBrushPaintLayer(uint32_t layer, size_t layers);

	// The point where `ray` (world space, a unit direction) first meets the surface of a terrain whose entity has the world
	// matrix `world`: the ray taken to the terrain's local space, marched across the terrain's box [0, Size.x] x
	// [0, HeightScale] x [0, Size.y] in steps of half a cell until it passes below SampleTerrainHeight, the crossing refined by
	// bisection, then taken back to world space. nullopt when the ray misses the box or the surface, starts below the surface,
	// or the matrix is not invertible. M54: the heightfield's holes are ignored (TerrainHoles::Ignore), so the brush reaches a
	// hole's ground to fill it. Pure.
	[[nodiscard]] std::optional<glm::vec3> IntersectTerrainSurface(const RenderRay& ray, const glm::mat4& world, const HeightfieldData& heightfield,
		const TerrainExtent& extent);

	// Draws a brush's circle of `radius` metres around the world point `centre`, laid on the surface of a terrain whose entity
	// has the world matrix `world`, over the displayed image `image` in `rectangle`; nothing for an empty image or a circle
	// behind the camera. The terrain brush's and, since M49, the foliage brush's (Editor/Tools/FoliageBrush.h). Main thread
	// inside ImGui.
	void DrawTerrainBrushCircle(const EditorViewportRect& rectangle, const EditorViewportImage& image, const glm::mat4& world, const HeightfieldData& heightfield,
		const TerrainExtent& extent, const glm::vec3& centre, float radius);

	// The points of a brush's circle (DrawTerrainBrushCircle's).
	inline constexpr uint32_t TerrainBrushCircleSegments = 48;

	// The points DrawTerrainBrushCircle draws, in pixels of a `size` view (x right, y down from its top-left): the circle of
	// `radius` metres around the world point `centre` in the terrain's local XZ plane, each point at the terrain's height there
	// (its own height where the terrain has none), projected through `camera`, which is in the render space of `origin` (the
	// displayed snapshot's Origin; ADR 0092 decision 3K). M68 (the W68.2 review's finding 1): each point is taken from the
	// terrain's local space to render space in double (the absolute world matrix less the origin), rounded once, so the circle
	// surrounds the cursor's point wherever the view's origin lies. nullopt when a point is behind the camera. Pure.
	[[nodiscard]] std::optional<std::array<glm::vec2, TerrainBrushCircleSegments>> ComputeTerrainBrushCircle(const CameraData& camera, const glm::dvec3& origin,
		const glm::vec2& size, const glm::mat4& world, const HeightfieldData& heightfield, const TerrainExtent& extent, const glm::vec3& centre, float radius);

	// What one stroke of the brush does: terrain.edit's tool, radius, strength, height and layer.
	struct TerrainBrushSettings
	{
		TerrainTool Tool = TerrainTool::Raise;
		float Radius = 2.0f;   // metres, (0, 1000]
		float Strength = 0.5f; // [0, 1]
		float Height = 0.0f;   // Flatten's target, metres above the terrain's origin
		uint32_t Layer = 0;    // Paint's layer, 0 to 7
	};

	// terrain.edit's params of a stroke of `settings` through the world points `points` on the edit scene's `entity`:
	// {entity, tool, points, radius, strength, height, layer}. Pure.
	[[nodiscard]] Json MakeTerrainEditParams(UUID entity, const TerrainBrushSettings& settings, std::span<const glm::vec3> points);

	// The tool. Its target is the one selected entity of the edit scene, shown in the scene view (no run-time edits, Backlog
	// §6), when it holds a Terrain whose Heightfield loads: only then do its controls show in the scene view's toolbar, so no
	// editor-UI golden changes: a tool picker ("Off", Raise, Lower, Smooth, Flatten, Paint, M54's Hole and Fill) and a
	// Brush popup with the radius, strength, Flatten's height and Paint's layer. The brush is armed while its controls show
	// and a tool is picked; armed, it
	// hides the gizmo and takes the image's left presses (Alt with the left button still orbits; the right and middle buttons
	// still navigate), and draws its circle on the surface under the cursor. A stroke adds the surface point under the cursor
	// (IntersectTerrainSurface through the displayed image's camera, with the target's world matrix) at the press and whenever
	// the cursor has moved a quarter of the radius from the last point, the release's point included, and on release becomes
	// one terrain.edit (MakeTerrainEditParams). A selection, terrain or scene change, play starting or the image going away
	// during a stroke cancels it with a Conflict, editing nothing; a stroke past MaxTerrainBrushPoints points is refused when
	// it crosses the limit. Main thread inside ImGui; keeps only UI presentation state (the settings, the stroke's points), no
	// entity, component or asset pointer across frames.
	class TerrainBrush
	{
	public:
		// What the scene view saw of its image this frame.
		struct PointerInput
		{
			bool ImageShown = false;  // the scene image is displayed
			bool Captured = false;    // text input, another item, a popup, a drag-drop or the gizmo owns the pointer
			bool LeftPressed = false; // the image item was pressed with the left button in this frame
		};

		// Finds the target and, when there is one, draws the controls in the toolbar's row (wrapping before `toolbarRight` as
		// the other tools do), disabled while the editor is read-only or a gizmo drag runs. A new target keeps the settings
		// and turns the tool off.
		void DrawControls(EditorPanelContext& context, float toolbarRight);
		// Whether the brush takes the image's left presses (see the class comment).
		[[nodiscard]] bool IsArmed() const;
		// Whether a stroke holds the pointer.
		[[nodiscard]] bool IsStroking() const { return m_Stroke.has_value(); }
		// Turns the tool off (M49: arming the foliage brush disarms the terrain brush, Editor/Tools/FoliageBrush.h); a stroke in
		// progress is cancelled at the next Update.
		void Disarm() { m_Active = false; }
		// Begins, extends and ends strokes and draws the brush's circle; call it once per frame after the image item, with
		// `rectangle` and `image` the displayed image's. Returns a finished stroke's terrain.edit params for the caller to
		// submit, nullopt otherwise. Errors: those of the image's ray (ComputeOutputPixelRayInterval); Conflict for a stroke
		// cancelled by a change of its target; InvalidArgument for a stroke past MaxTerrainBrushPoints points.
		[[nodiscard]] Result<std::optional<Json>> Update(const EditorViewportRect& rectangle, const EditorViewportImage& image, const PointerInput& input);
	private:
		// This frame's target: values only, read again every frame.
		struct Target
		{
			UUID Entity{};
			AssetHandle Heightfield{};
			glm::mat4 World = glm::mat4(1.0f);
			TerrainExtent Extent{};
			uint32_t PaintLayers = 1; // M54: the layers the Paint slider offers, the Terrain's layer count in [1, 8]
		};
		struct Stroke
		{
			UUID Entity{};
			AssetHandle Heightfield{};
			TerrainBrushSettings Settings{};
			std::vector<glm::vec3> Points{};      // world space, in stroke order
			std::optional<glm::vec2> LastLocal{}; // the last point in the terrain's local XZ plane
		};

		// The surface point under the cursor, or nullopt.
		[[nodiscard]] Result<std::optional<glm::vec3>> FindCursorPoint(const EditorViewportRect& rectangle, const EditorViewportImage& image) const;
		// Adds the cursor's point to the stroke when it is the first or a quarter of the radius from the last.
		[[nodiscard]] Status ExtendStroke(const EditorViewportRect& rectangle, const EditorViewportImage& image);
		// Draws the brush's circle around the local point `centre` over the image.
		void DrawCircle(const EditorViewportRect& rectangle, const EditorViewportImage& image, const glm::vec3& centre) const;

		std::optional<Target> m_Target{};
		std::optional<Stroke> m_Stroke{};
		// A copy of the target's heightfield as loaded at its version (FindCursorPoint and the circle sample it).
		std::optional<HeightfieldData> m_Heightfield{};
		AssetHandle m_HeightfieldHandle{};
		uint64_t m_HeightfieldVersion = 0;
		UUID m_PickedFor{};    // the target entity the picked tool belongs to
		bool m_Active = false; // a tool is picked (m_Settings.Tool)
		TerrainBrushSettings m_Settings{};
		bool m_Enabled = false; // the controls drew enabled in this frame
	};

}
