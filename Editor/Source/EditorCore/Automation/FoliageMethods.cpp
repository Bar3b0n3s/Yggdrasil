#include "EditorPCH.h"
#include "EditorCore/Automation/FoliageMethods.h"

#include "EditorCore/Automation/EditorMethodContext.h"
#include "EditorCore/Automation/Private/MethodSupport.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Foliage/FoliageEditing.h"
#include "Engine/Automation/Methods/SharedMethodSupport.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <format>
#include <string>
#include <utility>
#include <vector>

// foliage.edit (FoliageMethods.h; Docs/Decisions/0068-m49-scatter.md decision 3C), terrain.edit's model
// (EditorCore/Automation/TerrainMethods.cpp).

namespace Engine {

	namespace Automation {

		Result<FoliageEditMethodResult> FoliageEditMethod(EditorMethodContext& context, const FoliageEditParams& params)
		{
			EditorContext& editor = context.GetEditor();
			ENGINE_TRY_ASSIGN(Scene * scene, context.ResolveRequestScene());
			ENGINE_TRY_ASSIGN(const Entity entity, context.ResolveEntity(*scene, params.Entity, "/entity"));
			const EntitySummary summary = context.MakeEntitySummary(entity);

			// The world points in the terrain's local space (the entity's world matrix as its transform gives it now), their
			// local Y dropped: a point picked on the surface, as the editor's foliage brush picks it, works as is.
			const glm::mat4 toLocal = glm::affineInverse(TransformSystem::ComputeWorldMatrix(entity));
			FoliageStroke stroke{ .Tool = params.Tool, .Layer = params.Layer, .Points = {}, .Radius = params.Radius, .Strength = params.Strength };
			stroke.Points.reserve(params.Points.size());
			for (size_t index = 0; index < params.Points.size(); ++index)
			{
				const glm::vec3 point = params.Points[index];
				if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
				{
					return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, std::format("/points/{}", index),
						std::format("point {} of the stroke is not finite", index)));
				}
				const glm::vec4 local = toLocal * glm::vec4(point, 1.0f);
				if (!std::isfinite(local.x) || !std::isfinite(local.z))
				{
					return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/entity",
						std::format("the transform of '{}' is not invertible, so no point reaches its terrain's local space", summary.Path),
						"give the entity's Transform a scale without zeros"));
				}
				stroke.Points.emplace_back(local.x, local.z);
			}

			Result<FoliageEditResult> edited = EditFoliage(editor, editor.GetAddressedSceneId(), entity.GetUUID(), stroke);
			if (!edited.has_value())
			{
				// EditFoliage locates a stroke's refusal at its param; what else it refuses with InvalidArgument or NotFound
				// concerns the entity's Foliage or Terrain (no Foliage, a missing heightfield, instances it cannot read).
				const Error& error = edited.error();
				const ErrorCode code = error.GetCode();
				if (!error.GetLocation().JsonPointer.has_value() && (code == ErrorCode::InvalidArgument || code == ErrorCode::NotFound))
					return std::unexpected(Utils::LocateAtParam(error, "/entity"));
				return std::unexpected(std::move(edited).error());
			}
			return FoliageEditMethodResult{ .Entity = summary,
				.Path = edited->Path,
				.CreatedInstances = edited->CreatedInstances,
				.Added = edited->Added,
				.Removed = edited->Removed,
				.Moved = edited->Moved,
				.Instances = edited->Instances };
		}

	}

	void RegisterFoliageMethodTypes(TypeRegistry& registry)
	{
		registry.Enum<FoliageTool>("FoliageTool", "What a foliage stroke does to one layer of a Foliage.")
			.Entry(FoliageTool::Fill, "Fill",
				"Makes the layer's instances every grid cell's candidate its rules keep over the whole terrain (replacing what the layer held), "
				"Strength scaling the density.")
			.Entry(FoliageTool::Paint, "Paint",
				"Adds the candidates the layer's rules keep in the grid cells under the brush that hold none of its instances yet, so painting twice "
				"adds nothing.")
			.Entry(FoliageTool::Place, "Place", "Adds one instance at each point, on the surface, its yaw and scale seeded by the point.")
			.Entry(FoliageTool::Erase, "Erase", "Removes the layer's instances under the brush, each with the chance Strength (1 removes them all).")
			.Entry(FoliageTool::Snap, "Snap",
				"Puts the layer's instances under the brush (every one without points) back on the surface and re-tilts them, keeping their yaw: "
				"after a resculpt.")
			.Entry(FoliageTool::Clear, "Clear", "Removes every instance of the layer.");
		registry.Struct<FoliageEditParams>("FoliageEditParams", "The params of foliage.edit.")
			.Field("entity", &FoliageEditParams::Entity, "The entity whose Foliage to edit (it holds its Terrain): its id, a unique id prefix or its path.")
			.Field("tool", &FoliageEditParams::Tool, "The stroke's tool.")
			.Field("layer", &FoliageEditParams::Layer, "The Foliage's layer the stroke edits, from 0; it must have a Mesh.", { .Min = 0.0, .Max = 15.0 })
			.Field("points", &FoliageEditParams::Points,
				"The brush's centres (Place's points) in world space, in stroke order; their height above the terrain is ignored. Paint, Place and "
				"Erase take 1 to 4,096, Snap at most 4,096 (none snaps the whole layer), Fill and Clear none.",
				{ .Unit = "m" })
			.Field("radius", &FoliageEditParams::Radius, "The brush's radius in metres in the terrain's local space.", { .Min = static_cast<double>(MinFoliageBrushRadius), .Max = static_cast<double>(MaxFoliageBrushRadius), .Unit = "m" })
			.Field("strength", &FoliageEditParams::Strength,
				"The stroke's strength, from 0 to 1: Fill's and Paint's share of the density, Erase's chance of removing each instance.", { .Min = 0.0, .Max = 1.0 });
		registry.Struct<FoliageEditMethodResult>("FoliageEditMethodResult", "What foliage.edit wrote.")
			.Field("entity", &FoliageEditMethodResult::Entity, "The edited Foliage's entity.")
			.Field("path", &FoliageEditMethodResult::Path, "The rewritten instances' source, project-relative.")
			.Field("createdInstances", &FoliageEditMethodResult::CreatedInstances, "Whether the stroke made and assigned the Foliage's Instances.")
			.Field("added", &FoliageEditMethodResult::Added, "The instances the stroke added to its layer.")
			.Field("removed", &FoliageEditMethodResult::Removed, "The instances the stroke removed from its layer.")
			.Field("moved", &FoliageEditMethodResult::Moved, "Snap: the instances whose height or tilt changed.")
			.Field("instances", &FoliageEditMethodResult::Instances, "The instances of every layer after the stroke.");
	}

	void RegisterFoliageMethods(MethodRegistry& methods)
	{
		methods.Add(
			{
				.Name = "foliage.edit",
				.Description = "Fills, paints, places, erases, snaps or clears one layer of an edit scene's Foliage with one stroke, exactly as the "
							   "editor's foliage brush does: rewrites the Foliage's .foliage instances (making them at the first edit) and records "
							   "one undo step.",
				.RequiredParams = { "entity", "tool", "layer" },
				.ExposeAsTool = true,
				.Mutates = true,
				.SupportsSceneTarget = true,
				.Examples = { { .Description = "Fill the terrain with its first layer's grass.", .Params = { { "entity", "/Terrain" }, { "tool", "Fill" }, { "layer", 0 } } },
					{ .Description = "Paint pines along a ridge.",
						.Params = { { "entity", "/Terrain" }, { "tool", "Paint" }, { "layer", 1 }, { "points", Json::array({ Json::array({ 40, 0, 32 }), Json::array({ 48, 0, 36 }) }) },
							{ "radius", 6 } } } },
			},
			&Automation::FoliageEditMethod);
	}

}
