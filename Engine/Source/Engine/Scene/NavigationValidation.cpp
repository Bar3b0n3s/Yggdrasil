#include "EnginePCH.h"
#include "Engine/Scene/NavigationValidation.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Error.h"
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
#include <string_view>
#include <utility>
#include <vector>

// The navigation checks of a scene (NavigationValidation.h; Docs/Decisions/0045-m30-navigation.md decision 9,
// Docs/Decisions/0070-m51-tiled-navigation.md decisions 3C and 3I).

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

		// `error`'s message and then its contexts, innermost first (Error::ToString's order), so a failed island names its
		// anchor ("the island of the SubScene of <id>").
		[[nodiscard]] static std::string DescribeFailure(const Error& error)
		{
			std::string text = error.GetMessageText();
			for (const std::string& context : error.GetContexts())
				text += std::format("; {}", context);
			return text;
		}

		// The first NAV_LINK_INVALID finding of the NavLink `link` on `entity` (see FindNavigationSceneIssues), `subject` naming
		// it in the message, against the Navigation component `settings` of the scene `sceneName` (its agent types' names
		// `names`) and, when `held` is given (the mesh is current), the entities of the mesh's link table, sorted: its Field,
		// Message and Hint on the NavLink, its entity the caller's to set; none for a link that passes.
		[[nodiscard]] static std::optional<NavigationSceneIssue> CheckNavLink(ConstEntity entity, const NavLinkComponent& link,
			std::string_view subject, std::string_view sceneName, const NavigationComponent& settings, std::span<const std::string> names,
			const std::vector<uint64_t>* held)
		{
			NavigationSceneIssue issue;
			issue.Code = std::string(NavLinkInvalidCode);
			issue.Severity = DiagnosticSeverity::Warning;
			issue.Component = "NavLink";
			for (const std::string& agent : link.AgentTypes)
			{
				if (std::find(names.begin(), names.end(), agent) != names.end())
					continue;
				const std::vector<std::string> suggestions = FuzzySuggest(agent, names);
				issue.Field = "AgentTypes";
				issue.Message = std::format("{} names the agent type '{}'{}, which the scene's Navigation component does not hold, so it "
											"serves no agent of that name",
					subject, agent, suggestions.empty() ? std::string() : std::format(" ({})", MakeDidYouMeanHint(suggestions)));
				issue.Hint = "Name agent types of the Navigation component's AgentTypes, or leave AgentTypes empty to serve every one.";
				return issue;
			}
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
			const glm::vec3 start(world[3]);
			const glm::vec3 end(world * glm::vec4(link.End, 1.0f));
			// Within the navigation grid's reach first, in double: FindNavTileCoordinate converts to int64.
			const auto inReach = [](float value)
			{
				return std::isfinite(value) && std::abs(static_cast<double>(value)) <= static_cast<double>(MaxNavTileReach);
			};
			const bool finite = std::isfinite(start.x) && std::isfinite(start.z) && std::isfinite(end.x) && std::isfinite(end.z);
			issue.Field = "End";
			if (finite && (!inReach(start.x) || !inReach(start.z) || !inReach(end.x) || !inReach(end.z)))
			{
				issue.Message =
					std::format("{} lies beyond {} metres of the origin along X or Z, past the navigation grid's reach", subject, MaxNavTileReach);
				issue.Hint = "Move the NavLink and its End to the walkable geometry within 16,384 m of the origin.";
				return issue;
			}
			if (finite
				&& (std::abs(FindNavTileCoordinate(end.x, settings.CellSize) - FindNavTileCoordinate(start.x, settings.CellSize)) > 1
					|| std::abs(FindNavTileCoordinate(end.z, settings.CellSize) - FindNavTileCoordinate(start.z, settings.CellSize)) > 1))
			{
				issue.Message = std::format("{} ends more than one navigation tile ({:.1f} m) from its start along X or Z, so the bake cannot "
											"join it",
					subject, GetNavTileWidth(settings.CellSize));
				issue.Hint = "Bring End within one tile of the entity, or split the link into links between nearer ledges.";
				return issue;
			}
			if (held == nullptr || std::binary_search(held->begin(), held->end(), entity.GetUUID().GetValue()))
				return std::nullopt;
			issue.Message = std::format("the navigation mesh of scene '{}' holds {} for none of its agent types: the bake could not join one "
										"of its ends to the mesh",
				sceneName, subject);
			issue.Hint = "Put both ends on the navigation mesh within the link's Radius (horizontally) and its agent types' MaxStep "
						 "(vertically), then bake again.";
			return issue;
		}

		// The path of `entity`, which the placement of `island` made in the bake-only copy `copy`, in the island's own scene: its
		// path in the copy below the anchor, its root's segment counted among the island's roots alone (the copy lists the
		// anchor's own children, which may share the root's name, before them).
		[[nodiscard]] static std::string GetIslandEntityPath(const Scene& copy, const NavBakeIsland& island, ConstEntity entity)
		{
			ConstEntity root = entity;
			while (root.GetParent().IsValid() && root.GetParent().GetUUID() != island.Anchor)
				root = root.GetParent();
			const ConstEntity anchor = root.GetParent();
			const std::string path = copy.GetEntityPath(entity);
			if (!anchor.IsValid())
				return path;
			const std::string anchorPath = copy.GetEntityPath(anchor);
			const std::string& name = root.GetName();
			const auto named = [&copy, &name](UUID id)
			{
				return copy.FindEntityByID(id).GetName() == name;
			};
			size_t sharing = 0; // the island's roots named as `root`
			size_t index = 0;   // `root`'s place among them
			for (const UUID id : island.Roots)
			{
				if (!named(id))
					continue;
				if (id == root.GetUUID())
					index = sharing;
				++sharing;
			}
			if (static_cast<size_t>(std::ranges::count_if(anchor.GetChildren(), named)) == sharing)
				return path.substr(anchorPath.size());
			// The anchor's own children share the name, so the copy's segment holds an index the island's file does not.
			const std::string rootPath = copy.GetEntityPath(root);
			std::string segment = rootPath.substr(anchorPath.size() + 1);
			segment.resize(segment.rfind('['));
			if (sharing > 1)
				segment += std::format("[{}]", index);
			return std::format("/{}{}", segment, path.substr(rootPath.size()));
		}

		// NAV_LINK_INVALID for each NavLink of `scene` that the bake reads (effectively enabled in `read`'s scene), on its
		// entity, then for those of each island `read` placed, on its anchor (see FindNavigationSceneIssues): against the
		// Navigation component `settings` and, when `mesh` is current, its link table.
		static void AppendNavLinkIssues(const Scene& scene, const NavigationBakeScene* read, const NavigationComponent& settings,
			const NavMeshData* mesh, std::vector<NavigationSceneIssue>& issues)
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
			const std::vector<uint64_t>* current = mesh != nullptr ? &held : nullptr;
			// The world's own links as the bake reads them (the recheck of the merge review's fixes, follow-up 1): in a world's
			// copy, where a placed island's anchor has its Proxy disabled, so a link under a Proxy is left out as the bake leaves
			// it out; the paths are the world's own.
			const Scene& checked = read != nullptr ? read->GetScene() : scene;
			scene.ForEachCanonical([&scene, &checked, &names, &settings, current, &issues](ConstEntity entity)
			{
				const ConstEntity asBaked = &checked == &scene ? entity : checked.FindEntityByID(entity.GetUUID());
				const NavLinkComponent* link = asBaked.IsValid() && asBaked.IsActive() ? asBaked.TryGetComponent<NavLinkComponent>() : nullptr;
				if (link == nullptr)
					return;
				const std::string subject = std::format("the NavLink of '{}'", scene.GetEntityPath(entity));
				std::optional<NavigationSceneIssue> issue = CheckNavLink(asBaked, *link, subject, scene.GetName(), settings, names, current);
				if (!issue.has_value())
					return;
				issue->Entity = entity.GetUUID();
				issues.push_back(std::move(*issue));
			});
			if (read == nullptr)
				return;
			// The islands' links as the world's bake places them (M51's W51.4; the merge review of phase 9's landing, finding 1): an
			// island's own file has no Navigation to check them against, so they are reported in the world's, on the anchor.
			const Scene& copy = read->GetScene();
			for (const NavBakeIsland& island : read->GetIslands())
			{
				const std::string anchorPath = scene.GetEntityPath(scene.FindEntityByID(island.Anchor));
				for (const UUID id : island.Entities)
				{
					const ConstEntity entity = copy.FindEntityByID(id);
					const NavLinkComponent* link = entity.IsActive() ? entity.TryGetComponent<NavLinkComponent>() : nullptr;
					if (link == nullptr)
						continue;
					const std::string subject = std::format("the NavLink of '{}' in the island '{}' of '{}'", GetIslandEntityPath(copy, island, entity),
						island.Path, anchorPath);
					std::optional<NavigationSceneIssue> issue = CheckNavLink(entity, *link, subject, scene.GetName(), settings, names, current);
					if (!issue.has_value())
						continue;
					issue->Entity = island.Anchor;
					issue->Component = "SubScene";
					issue->Field = "Scene";
					issues.push_back(std::move(*issue));
				}
			}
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
		// The scene as its bake reads it, a world's islands placed once for the staleness check and for their links (M51's
		// W51.4). A world whose islands cannot be placed has its own links checked alone, and the staleness check reports why.
		const Result<NavigationBakeScene> read = NavigationBakeScene::Create(scene, assets);
		const NavigationBakeScene* placed = read.has_value() ? &*read : nullptr;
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
			Utils::AppendNavLinkIssues(scene, placed, settings, nullptr, issues);
			return issues;
		}
		if (layers == nullptr)
		{
			Utils::AppendNavLinkIssues(scene, placed, settings, nullptr, issues);
			return issues;
		}

		const Result<NavigationBakeInput> input =
			placed != nullptr ? CollectNavigationBakeInput(*placed, *layers, assets) : Result<NavigationBakeInput>(std::unexpected(read.error()));
		if (!input.has_value())
		{
			issues.push_back(Utils::MakeNavigationIssue(NavMeshStaleCode, *owner,
				std::format("the navigation mesh of scene '{}' cannot be checked against the scene, whose bake input cannot be read: {}", scene.GetName(),
					Utils::DescribeFailure(input.error()))));
		}
		else if (HashNavigationBakeInput(*input) != mesh->InputHash)
		{
			issues.push_back(Utils::MakeNavigationIssue(NavMeshStaleCode, *owner,
				std::format("the navigation mesh of scene '{}' is stale: its static colliders, NavModifiers, NavLinks, sub-scene islands or Navigation settings changed after the bake",
					scene.GetName())));
		}
		Utils::AppendNavLinkIssues(scene, placed, settings, issues.empty() ? mesh.get() : nullptr, issues);
		return issues;
	}

}
