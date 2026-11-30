#include "EnginePCH.h"
#include "Engine/Scene/NavigationValidation.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationBakeInput.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>

// The navigation checks of a scene (NavigationValidation.h; Docs/Decisions/0045-m30-navigation.md decision 9,
// Docs/Decisions/0070-m51-tiled-navigation.md decision 3I).

namespace Engine {

	namespace Utils {

		constexpr std::string_view NavigationBakeHint = "Bake the scene's navigation with navigation.bake (the editor's Bake Navigation) and save the scene.";

		[[nodiscard]] static NavigationSceneIssue MakeNavigationIssue(std::string_view code, ConstEntity entity, std::string message)
		{
			NavigationSceneIssue issue;
			issue.Code = std::string(code);
			issue.Severity = DiagnosticSeverity::Warning;
			issue.Entity = entity.GetUUID();
			issue.Message = std::move(message);
			issue.Hint = std::string(NavigationBakeHint);
			return issue;
		}

		// NAV_LINK_INVALID for each effectively enabled NavLink of `scene` (see FindNavigationSceneIssues), against the
		// Navigation component `settings` and, when `mesh` is current, its link table.
		static void AppendNavLinkIssues(const Scene& scene, const NavigationComponent& settings, const NavMeshData* mesh, std::vector<NavigationSceneIssue>& issues)
		{
			std::vector<std::string> names;
			for (const NavAgentType& agent : settings.AgentTypes)
				names.push_back(agent.Name);
			// The link table's entities, sorted once and searched per link.
			std::vector<uint64_t> held;
			if (mesh != nullptr)
			{
				for (const NavMeshLink& link : mesh->Links)
					held.push_back(link.Entity.GetValue());
				std::sort(held.begin(), held.end());
			}
			scene.ForEachCanonical([&scene, &names, &settings, mesh, &held, &issues](ConstEntity entity)
			{
				if (!entity.IsActive())
					return;
				const NavLinkComponent* link = entity.TryGetComponent<NavLinkComponent>();
				if (link == nullptr)
					return;
				NavigationSceneIssue issue;
				issue.Code = std::string(NavLinkInvalidCode);
				issue.Severity = DiagnosticSeverity::Warning;
				issue.Entity = entity.GetUUID();
				issue.Component = "NavLink";
				const std::string path = scene.GetEntityPath(entity);
				for (const std::string& agent : link->AgentTypes)
				{
					if (std::find(names.begin(), names.end(), agent) != names.end())
						continue;
					const std::vector<std::string> suggestions = FuzzySuggest(agent, std::span<const std::string>(names));
					issue.Field = "AgentTypes";
					issue.Message = std::format("the NavLink of '{}' names the agent type '{}'{}, which the scene's Navigation component does not hold, so it serves "
												"no agent of that name",
						path, agent, suggestions.empty() ? std::string() : std::format(" ({})", MakeDidYouMeanHint(suggestions)));
					issue.Hint = "Name agent types of the Navigation component's AgentTypes, or leave AgentTypes empty to serve every one.";
					issues.push_back(std::move(issue));
					return;
				}
				const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
				const glm::vec3 start(world[3]);
				const glm::vec3 end(world * glm::vec4(link->End, 1.0f));
				// Within the navigation grid's reach first, in double: FindNavTileCoordinate converts to int64.
				const auto inReach = [](float value)
				{
					return std::isfinite(value) && std::abs(static_cast<double>(value)) <= static_cast<double>(MaxNavTileReach);
				};
				const bool finite = std::isfinite(start.x) && std::isfinite(start.z) && std::isfinite(end.x) && std::isfinite(end.z);
				if (finite && (!inReach(start.x) || !inReach(start.z) || !inReach(end.x) || !inReach(end.z)))
				{
					issue.Field = "End";
					issue.Message = std::format("the NavLink of '{}' lies beyond {} metres of the origin along X or Z, past the navigation grid's reach", path,
						MaxNavTileReach);
					issue.Hint = "Move the NavLink and its End to the walkable geometry within 16,384 m of the origin.";
					issues.push_back(std::move(issue));
					return;
				}
				if (finite
					&& (std::abs(FindNavTileCoordinate(end.x, settings.CellSize) - FindNavTileCoordinate(start.x, settings.CellSize)) > 1
						|| std::abs(FindNavTileCoordinate(end.z, settings.CellSize) - FindNavTileCoordinate(start.z, settings.CellSize)) > 1))
				{
					issue.Field = "End";
					issue.Message = std::format("the NavLink of '{}' ends more than one navigation tile ({:.1f} m) from its start along X or Z, so the bake cannot join it",
						path, GetNavTileWidth(settings.CellSize));
					issue.Hint = "Bring End within one tile of the entity, or split the link into links between nearer ledges.";
					issues.push_back(std::move(issue));
					return;
				}
				if (mesh == nullptr)
					return;
				if (std::binary_search(held.begin(), held.end(), entity.GetUUID().GetValue()))
					return;
				issue.Field = "End";
				issue.Message = std::format("the navigation mesh of scene '{}' holds the NavLink of '{}' for none of its agent types: the bake could not join one of its "
											"ends to the mesh",
					scene.GetName(), path);
				issue.Hint = "Put both ends on the navigation mesh within the link's Radius (horizontally) and its agent types' MaxStep (vertically), then bake again.";
				issues.push_back(std::move(issue));
			});
		}

	}

	AssetHandle FindSceneNavMesh(const Scene& scene)
	{
		if (scene.GetRegistry().view<NavigationComponent>().empty())
			return {};
		AssetHandle handle{};
		bool found = false;
		scene.ForEachCanonical([&handle, &found](ConstEntity entity)
		{
			if (!found && entity.IsActive() && entity.HasComponent<NavigationComponent>())
			{
				handle = entity.GetComponent<NavigationComponent>().NavMesh.GetHandle();
				found = true;
			}
		});
		return handle;
	}

	std::vector<NavigationSceneIssue> FindNavigationSceneIssues(const Scene& scene, AssetManager& assets, const PhysicsLayerTable* layers)
	{
		std::vector<NavigationSceneIssue> issues;
		if (scene.GetRegistry().view<NavigationComponent>().empty())
			return issues;
		std::optional<ConstEntity> owner;
		scene.ForEachCanonical([&owner](ConstEntity entity)
		{
			if (!owner.has_value() && entity.IsActive() && entity.HasComponent<NavigationComponent>())
				owner = entity;
		});
		if (!owner.has_value())
			return issues;

		const NavigationComponent& settings = owner->GetComponent<NavigationComponent>();
		const AssetHandle handle = settings.NavMesh.GetHandle();
		AssetRef<NavMeshData> mesh;
		if (handle.IsValid())
		{
			const Result<AssetRef<Asset>> loaded = assets.Load(handle);
			if (loaded.has_value())
				mesh = AssetCast<NavMeshData>(*loaded);
		}
		if (mesh == nullptr)
		{
			issues.push_back(Utils::MakeNavigationIssue(NavMeshNotBakedCode, *owner,
				handle.IsValid()
					? std::format("the navigation mesh of scene '{}' ({}) does not load: every navigation query finds nothing", scene.GetName(), handle.ToString())
					: std::format("the navigation of scene '{}' is not baked: every navigation query finds nothing", scene.GetName())));
			Utils::AppendNavLinkIssues(scene, settings, nullptr, issues);
			return issues;
		}
		if (layers == nullptr)
		{
			Utils::AppendNavLinkIssues(scene, settings, nullptr, issues);
			return issues;
		}

		const Result<NavigationBakeInput> input = CollectNavigationBakeInput(scene, *layers, assets);
		if (!input.has_value())
		{
			issues.push_back(Utils::MakeNavigationIssue(NavMeshStaleCode, *owner,
				std::format("the navigation mesh of scene '{}' cannot be checked against the scene, whose bake input cannot be read: {}", scene.GetName(),
					input.error().GetMessageText())));
		}
		else if (HashNavigationBakeInput(*input) != mesh->InputHash)
		{
			issues.push_back(Utils::MakeNavigationIssue(NavMeshStaleCode, *owner,
				std::format("the navigation mesh of scene '{}' is stale: its static colliders, NavModifiers, NavLinks, sub-scene islands or Navigation settings changed after the bake",
					scene.GetName())));
		}
		Utils::AppendNavLinkIssues(scene, settings, issues.empty() ? mesh.get() : nullptr, issues);
		return issues;
	}

}
