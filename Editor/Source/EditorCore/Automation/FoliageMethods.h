#pragma once

#include "EditorCore/Foliage/FoliagePlacement.h"
#include "Engine/Automation/Methods/AutomationTypes.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

// foliage.edit (M49, Docs/Decisions/0068-m49-scatter.md decision 3C; Architecture §13.5): the editor's foliage tools as a
// method (Roadmap rule 5). It is the foliage brush's and the inspector's Fill and Clear's one action
// (EditorCore/Foliage/FoliageEditing.h's EditFoliage behind it), so a stroke through it is byte-identical to the same stroke
// made in the editor. It rewrites an asset source and records one undo step: Mutates, no dry run (a stroke's result is its
// files), not a batch op (it writes files directly); it addresses an open edit scene's entity, so it takes M20's scene
// target (the scene-target inventory's relation "the target scene's entity"). Not available in the Runtime (no run-time
// edits, a kept limit). An MCP tool (foliage_edit).

namespace Engine {

	class EditorMethodContext;
	class MethodRegistry;
	class TypeRegistry;

	// foliage.edit {entity, tool, layer, points?, radius?, strength?} (and "scene", the reserved scene target).
	struct FoliageEditParams
	{
		std::string Entity{}; // required: an entity of the target scene holding a Terrain and a Foliage (an EntityRef)
		FoliageTool Tool = FoliageTool::Fill;
		uint32_t Layer = 0;              // required: the Foliage's layer
		std::vector<glm::vec3> Points{}; // the dabs' centres (Place's points) in world space, each taken to the terrain's local
										 // XZ plane (its local Y ignored): 1 to 4,096 for Paint, Place and Erase, at most 4,096
										 // for Snap (none snaps every instance), none for Fill and Clear
		float Radius = 4.0f;             // metres in the terrain's local space, (0, 1000]
		float Strength = 1.0f;           // [0, 1]
	};

	struct FoliageEditMethodResult
	{
		EntitySummary Entity{};
		std::string Path{};            // the instances' source, project-relative
		bool CreatedInstances = false; // the stroke made and assigned the Foliage's Instances
		uint32_t Added = 0;
		uint32_t Removed = 0;
		uint32_t Moved = 0;
		uint32_t Instances = 0; // the instances of every layer after the stroke
	};

	namespace Automation {

		// foliage.edit: EditFoliage on the target scene's `entity` with the params as a FoliageStroke. Errors: those of
		// EditFoliage, located at the param they concern (/entity, /tool, /layer, /points, /radius, /strength); InvalidState for
		// the play scene as the target.
		[[nodiscard]] Result<FoliageEditMethodResult> FoliageEditMethod(EditorMethodContext& context, const FoliageEditParams& params);

	}

	// Registers the structs above and the registry enum FoliageTool.
	void RegisterFoliageMethodTypes(TypeRegistry& registry);

	// Registers foliage.edit (mutating, no dry run, not a batch op, SupportsSceneTarget, an MCP tool); not in the Runtime.
	void RegisterFoliageMethods(MethodRegistry& methods);

}
