#include "EditorPCH.h"
#include "EditorCore/Automation/NavigationMethods.h"

#include "EditorCore/Automation/EditorMethodContext.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Navigation/NavigationBake.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <nlohmann/json.hpp>

#include <format>
#include <utility>

// navigation.bake (Docs/Decisions/0045-m30-navigation.md decision 8): BakeNavigation on the request's scene, its result as the
// method's summaries.

namespace Engine {

	namespace Automation {

		namespace Utils {

			// The summary of the baked scene's entity `id`. A world scene's bake also reads its SubScene islands (M51's W51.4), whose
			// entities the scene does not hold: one of them is reported by the id its placement under its anchor gives it (the id a
			// play session's placed island holds), with no name or path.
			static EntitySummary SummarizeBakedEntity(const EditorMethodContext& context, const Scene& scene, UUID id)
			{
				const ConstEntity entity = scene.FindEntityByID(id);
				if (entity.IsValid())
					return context.MakeEntitySummary(entity);
				return EntitySummary{ .Id = id.ToString(), .Name = {}, .Path = {} };
			}

		}

		Result<NavigationBakeMethodResult> NavigationBakeMethod(EditorMethodContext& context, const NoParams& /*params*/)
		{
			ENGINE_TRY_ASSIGN(const OpenSceneId scene, context.ResolveSceneTarget());
			ENGINE_TRY_ASSIGN(const NavigationBakeResult baked, BakeNavigation(context.GetEditor(), scene));
			const Scene& bakedScene = context.GetEditor().GetScene();
			NavigationBakeMethodResult result;
			result.Entity = context.MakeEntitySummary(bakedScene.FindEntityByID(baked.Entity));
			result.Path = baked.Path;
			result.Asset = AssetSummary{ .Id = baked.Asset.ToString(), .Path = baked.Path, .Type = AssetType::NavMesh };
			result.Changed = baked.Changed;
			result.InputHash = std::format("{:016x}", baked.InputHash);
			for (const NavigationBakeAgentSummary& agent : baked.Agents)
				result.Agents.push_back(
					{ .Name = agent.Name, .Polygons = agent.Polygons, .Vertices = agent.Vertices, .Tiles = agent.Tiles, .Links = agent.Links, .Passages = agent.Passages });
			for (const UUID& owner : baked.SkippedBodies)
				result.SkippedBodies.push_back(Utils::SummarizeBakedEntity(context, bakedScene, owner));
			for (const UUID& link : baked.UnconnectedLinks)
				result.UnconnectedLinks.push_back(Utils::SummarizeBakedEntity(context, bakedScene, link));
			for (const UUID& passage : baked.EmptyPassages)
				result.EmptyPassages.push_back(Utils::SummarizeBakedEntity(context, bakedScene, passage));
			return result;
		}

	}

	void RegisterNavigationMethodTypes(TypeRegistry& registry)
	{
		registry.Struct<NavigationBakeAgent>("NavigationBakeAgent", "One agent type's baked navigation mesh.")
			.Field("name", &NavigationBakeAgent::Name, "The agent type's name.")
			.Field("polygons", &NavigationBakeAgent::Polygons, "The mesh's walkable polygons (0 when the agent type walks nowhere).")
			.Field("vertices", &NavigationBakeAgent::Vertices, "The mesh's polygon vertices.")
			.Field("tiles", &NavigationBakeAgent::Tiles, "The mesh's tiles on the world grid, each 256 cells of CellSize a side (0 when it walks nowhere).")
			.Field("links", &NavigationBakeAgent::Links, "The NavLink off-mesh links the mesh joined for this agent type.")
			.Field("passages", &NavigationBakeAgent::Passages,
				"The mesh's polygons a NavPassage marked, which scripts open and close at run time (0 when the scene has no passage).");
		registry.Struct<NavigationBakeMethodResult>("NavigationBakeMethodResult", "The navigation mesh navigation.bake baked.")
			.Field("entity", &NavigationBakeMethodResult::Entity, "The entity whose Navigation component now references the mesh.")
			.Field("path", &NavigationBakeMethodResult::Path,
				"The written source file, project-relative: Assets/Navigation/<the scene's path below Assets/ without .scene>.navmesh.")
			.Field("asset", &NavigationBakeMethodResult::Asset, "The baked NavMesh asset, which the Navigation component's NavMesh now references.")
			.Field("changed", &NavigationBakeMethodResult::Changed, "Whether the file's bytes changed (false when a rebake found the same input).")
			.Field("inputHash", &NavigationBakeMethodResult::InputHash,
				"The bake input's hash (16 lowercase hex digits), which project.validate compares to report NAV_MESH_STALE.")
			.Field("agents", &NavigationBakeMethodResult::Agents, "Each agent type's mesh, in the Navigation component's order.")
			.Field("skippedBodies", &NavigationBakeMethodResult::SkippedBodies,
				"Static bodies whose shape could not be described (PHYSICS_INVALID_SHAPE in project.validate), then the Foliage entities whose "
				"colliders could not be, left out of the bake. An entity of a world scene's SubScene island has the id its placement under its "
				"anchor gives it, and no name or path.")
			.Field("unconnectedLinks", &NavigationBakeMethodResult::UnconnectedLinks,
				"NavLinks the bake could not join to the mesh for any of their agent types (an end without a polygon within its Radius, ends more "
				"than a tile apart), left out of the mesh (NAV_LINK_INVALID in project.validate); an island's NavLink is named as skippedBodies "
				"names an island's entity.")
			.Field("emptyPassages", &NavigationBakeMethodResult::EmptyPassages,
				"NavPassages that marked no polygon and no link for any agent type (a doorway narrower than twice an agent's radius, a box off the "
				"floor), so they switch nothing (NAV_PASSAGE_EMPTY in project.validate); an island's NavPassage is named as skippedBodies names "
				"an island's entity.");
	}

	void RegisterNavigationMethods(MethodRegistry& methods)
	{
		methods.Add(
			{
				.Name = "navigation.bake",
				.Description = "Bakes an edit scene's navigation mesh: voxelizes the static colliders on the Navigation component's layers for each "
							   "of its agent types, marks its NavModifiers, writes the mesh for the saved scene "
							   "(Assets/Navigation/<the scene's path below Assets/ without .scene>.navmesh, so Assets/Scenes/Arena.scene bakes "
							   "into Assets/Navigation/Scenes/Arena.navmesh), imports it and sets the component's NavMesh in one undoable edit. "
							   "CPU only. Two bakes of one scene write byte-identical files.",
				.ExposeAsTool = true,
				.Mutates = true,
				.SupportsSceneTarget = true,
				.TimeoutSeconds = 600,
				.Examples = { { .Description = "Bake the active scene's navigation mesh.", .Params = Json::object() } },
			},
			&Automation::NavigationBakeMethod);
	}

}
