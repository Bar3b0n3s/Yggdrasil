#pragma once

#include "EditorCore/Foliage/FoliagePlacement.h"
#include "EditorCore/OpenSceneId.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <cstdint>
#include <string>
#include <string_view>

// Foliage editing (M49, Docs/Decisions/0068-m49-scatter.md decision 3C; Architecture §6.14): the one implementation of a
// foliage stroke, which foliage.edit, the editor's foliage brush (Editor/Tools/FoliageBrush, a tool of its own that
// SceneViewportPanel only calls) and the inspector's Fill and Clear all run, so a stroke through foliage.edit is
// byte-identical to the same stroke made in the editor. terrain.edit's model (EditorCore/Terrain/TerrainEditing.h):
//   - The stroke places, thins or snaps one layer's instances by FoliagePlacement.h's rules on the Terrain of the Foliage's
//     entity (its heightfield's and its splat map's sources as they are on disk), and rewrites the Foliage's Instances
//     source (WriteFoliageSource, canonical) and reimports it; one undo step ("Fill Foliage", "Paint Foliage", "Place
//     Foliage", "Erase Foliage", "Snap Foliage" or "Clear Foliage") restores the previous bytes (and the Foliage's Instances
//     when the stroke made them) and reimports. A stroke that changes no byte writes nothing and records no step.
//   - A Foliage without Instances gets them at its first edit: `<heightfield's folder>/<heightfield's stem>.<entity id>.foliage`
//     (the Foliage's entity id, 16 lowercase hexadecimal digits; when that file or its .meta exists already, the first free
//     `<stem>.<entity id>-<n>.foliage` from n = 2: an existing file is never overwritten), assigned to the Foliage in the
//     same step.
//   - No run-time edits: only edit scenes (a kept limit, Backlog §6).

namespace Engine {

	class EditorContext;

	// The most points one stroke holds, and the largest radius.
	inline constexpr uint32_t MaxFoliageStrokePoints = 4096;
	inline constexpr float MaxFoliageBrushRadius = 1000.0f;

	// What EditFoliage wrote.
	struct FoliageEditResult
	{
		std::string Path{};            // the Foliage's Instances source, project-relative
		bool CreatedInstances = false; // the stroke made and assigned the Foliage's Instances
		uint32_t Added = 0;            // instances the stroke added to its layer
		uint32_t Removed = 0;          // instances it removed from its layer
		uint32_t Moved = 0;            // Snap: instances whose position or rotation it changed
		uint32_t Instances = 0;        // the instances of every layer after the stroke
	};

	// Applies `stroke` to the Foliage of `entity` in the open edit scene `scene` and records its undo step (see the file
	// comment). Stroke rules: Paint, Place and Erase take 1 to MaxFoliageStrokePoints points, Snap at most that many (none
	// snaps every instance of the layer), Fill and Clear none; every point finite; Radius in [MinFoliageBrushRadius, MaxFoliageBrushRadius];
	// Strength in [0, 1]; Layer below the Foliage's Layers, with a Mesh. Errors: NotFound for an unknown scene or entity, a
	// Terrain without a Heightfield, or a heightfield, splat map or instances source that is not in the project; InvalidArgument
	// for an entity without a Foliage (or a Foliage without a Terrain), a stroke outside its rules (located at /points,
	// /points/<i>, /radius, /strength or /layer), a Fill or Paint past MaxFoliageStrokeCandidates grid cells, instances past
	// MaxFoliageInstances, a splat map that is not a .png, or an Instances asset that is not a project .foliage; InvalidState
	// for the play scene; ImportFailed for a source that does not read; those of the write (Io) and the reimport
	// (ImportFailed), after which the source is restored.
	[[nodiscard]] Result<FoliageEditResult> EditFoliage(EditorContext& editor, OpenSceneId scene, UUID entity, const FoliageStroke& stroke);

	// The undo step's label of `tool`: "Fill Foliage", "Paint Foliage", ... "Clear Foliage".
	[[nodiscard]] std::string_view GetFoliageToolLabel(FoliageTool tool);

}
