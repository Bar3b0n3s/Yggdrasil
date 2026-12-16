#include "EnginePCH.h"
#include "Engine/Scene/NavigationValidation.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Error.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationBakeInput.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The navigation checks of a scene (NavigationValidation.h; Docs/Decisions/0045-m30-navigation.md decision 9,
// Docs/Decisions/0070-m51-tiled-navigation.md decisions 3C and 3I, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3H).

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

		// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3H): NAV_PASSAGE_EMPTY for each NavPassage of `scene`
		// that the bake reads (effectively enabled in `read`'s scene) whose entity `mesh` holds no polygon or link of, on its entity,
		// then for those of each island `read` placed, on its anchor (see FindNavigationSceneIssues).
		static void AppendNavPassageIssues(const Scene& scene, const NavigationBakeScene* read, const NavMeshData& mesh, std::vector<NavigationSceneIssue>& issues)
		{
			// The entities of the passage table's entries some polygon or link names, sorted once and searched per passage.
			std::vector<uint8_t> marked(mesh.Passages.size(), 0);
			for (const NavMeshAgent& agent : mesh.Agents)
			{
				for (const NavMeshTile& tile : agent.Tiles)
				{
					for (const uint16_t passage : tile.PolygonPassages)
					{
						if (passage != 0)
							marked[passage - 1U] = 1;
					}
					for (const NavMeshTileLink& link : tile.Links)
					{
						if (link.Passage != 0)
							marked[link.Passage - 1U] = 1;
					}
				}
			}
			std::vector<uint64_t> held;
			for (size_t index = 0; index < mesh.Passages.size(); ++index)
			{
				if (marked[index] != 0)
					held.push_back(mesh.Passages[index].Entity.GetValue());
			}
			std::sort(held.begin(), held.end());
			const auto isHeld = [&held](UUID id)
			{
				return std::binary_search(held.begin(), held.end(), id.GetValue());
			};
			const auto makeIssue = [&scene](std::string subject) -> NavigationSceneIssue
			{
				NavigationSceneIssue issue;
				issue.Code = std::string(NavPassageEmptyCode);
				issue.Severity = DiagnosticSeverity::Warning;
				issue.Component = "NavPassage";
				issue.Field = "HalfExtents";
				issue.Message = std::format("the navigation mesh of scene '{}' holds no polygon or link of {} for any agent type, so opening and closing it "
											"changes nothing",
					scene.GetName(), subject);
				issue.Hint = "Make the passage's box reach below the doorway's floor and across its threshold, widen a doorway narrower than twice "
							 "an agent type's Radius, then bake again (navigation.bake).";
				return issue;
			};
			const Scene& checked = read != nullptr ? read->GetScene() : scene;
			scene.ForEachCanonical([&scene, &checked, &isHeld, &makeIssue, &issues](ConstEntity entity)
			{
				const ConstEntity asBaked = &checked == &scene ? entity : checked.FindEntityByID(entity.GetUUID());
				if (!asBaked.IsValid() || !asBaked.IsActive() || !asBaked.HasComponent<NavPassageComponent>() || isHeld(entity.GetUUID()))
					return;
				NavigationSceneIssue issue = makeIssue(std::format("the NavPassage of '{}'", scene.GetEntityPath(entity)));
				issue.Entity = entity.GetUUID();
				issues.push_back(std::move(issue));
			});
			if (read == nullptr)
				return;
			const Scene& copy = read->GetScene();
			for (const NavBakeIsland& island : read->GetIslands())
			{
				const std::string anchorPath = scene.GetEntityPath(scene.FindEntityByID(island.Anchor));
				for (const UUID id : island.Entities)
				{
					const ConstEntity entity = copy.FindEntityByID(id);
					if (!entity.IsActive() || !entity.HasComponent<NavPassageComponent>() || isHeld(id))
						continue;
					NavigationSceneIssue issue = makeIssue(
						std::format("the NavPassage of '{}' in the island '{}' of '{}'", GetIslandEntityPath(copy, island, entity), island.Path, anchorPath));
					issue.Entity = island.Anchor;
					issue.Component = "SubScene";
					issue.Field = "Scene";
					issues.push_back(std::move(issue));
				}
			}
		}

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3G): NAV_AGENT_INVALID for each NavAgent of an effectively
		// enabled entity, in canonical order (see FindNavigationSceneIssues), against `settings` (the Navigation component the
		// bake reads; null without one) or, for an island, `islandWorlds`.
		static void AppendNavAgentIssues(const Scene& scene, const NavigationComponent* settings, const NavAgentWorldCheck& islandWorlds,
			std::vector<NavigationSceneIssue>& issues)
		{
			if (scene.GetRegistry().view<NavAgentComponent>().empty())
				return;
			std::vector<std::string> names;
			if (settings != nullptr)
			{
				for (const NavAgentType& type : settings->AgentTypes)
					names.push_back(type.Name);
			}
			scene.ForEachCanonical([&scene, settings, &islandWorlds, &names, &issues](ConstEntity entity)
			{
				const NavAgentComponent* agent = entity.IsActive() ? entity.TryGetComponent<NavAgentComponent>() : nullptr;
				if (agent == nullptr)
					return;
				const std::string subject = std::format("the NavAgent of '{}'", scene.GetEntityPath(entity));
				NavigationSceneIssue issue;
				issue.Code = std::string(NavAgentInvalidCode);
				issue.Severity = DiagnosticSeverity::Warning;
				issue.Entity = entity.GetUUID();
				issue.Component = "NavAgent";
				issue.Field = "Move";
				const bool engine = agent->Move == NavAgentMove::Engine;
				if (islandWorlds)
				{
					if (engine)
					{
						if (const std::optional<std::string> lacking = islandWorlds(NavAgentWorldNeed::Navigation, {}))
						{
							issue.Message = std::format("{} moves along the navigation mesh of the world that places the island, but of the worlds "
														"that name it, {}: it stands",
								subject, *lacking);
							issue.Hint = "Give each world that names the island a baked Navigation component, or set Move to Character or Report.";
							issues.push_back(std::move(issue));
							return;
						}
					}
					if (!agent->AgentType.empty())
					{
						if (const std::optional<std::string> lacking = islandWorlds(NavAgentWorldNeed::AgentType, agent->AgentType))
						{
							issue.Field = "AgentType";
							issue.Message = std::format("{} names the agent type '{}', but of the worlds that name the island, {}", subject,
								agent->AgentType, *lacking);
							issue.Hint = "Name an agent type of the worlds' Navigation components, or leave AgentType empty for the mesh's first.";
							issues.push_back(std::move(issue));
							return;
						}
					}
				}
				else
				{
					if (engine && settings == nullptr)
					{
						issue.Message = std::format("{} moves along the navigation mesh, but scene '{}' has no Navigation component: it stands", subject,
							scene.GetName());
						issue.Hint = "Add a Navigation component and bake it (navigation.bake), or set Move to Character or Report.";
						issues.push_back(std::move(issue));
						return;
					}
					if (settings != nullptr && !agent->AgentType.empty() && std::find(names.begin(), names.end(), agent->AgentType) == names.end())
					{
						const std::vector<std::string> suggestions = FuzzySuggest(agent->AgentType, names);
						issue.Field = "AgentType";
						issue.Message = std::format("{} names the agent type '{}'{}, which the scene's Navigation component does not hold{}", subject,
							agent->AgentType, suggestions.empty() ? std::string() : std::format(" ({})", MakeDidYouMeanHint(suggestions)),
							engine ? ": it stands" : ": it takes the default radius and height");
						issue.Hint = "Name an agent type of the Navigation component's AgentTypes, or leave AgentType empty for the mesh's first.";
						issues.push_back(std::move(issue));
						return;
					}
				}
				if (agent->Move == NavAgentMove::Character && !entity.HasComponent<CharacterControllerComponent>())
				{
					issue.Message = std::format("{} moves through a CharacterController, but its entity holds none: the crowd leaves it out", subject);
					issue.Hint = "Add a CharacterController (a seated character's stand adds it back), or set Move to Engine or Report.";
					issues.push_back(std::move(issue));
					return;
				}
				const RigidBodyComponent* body = entity.TryGetComponent<RigidBodyComponent>();
				if (engine && (entity.HasComponent<CharacterControllerComponent>() || (body != nullptr && body->Type == BodyType::Dynamic)))
				{
					issue.Message = std::format("{} moves along the navigation mesh, but the physics writes its entity's Transform (a {}): the two "
												"fight over it",
						subject, entity.HasComponent<CharacterControllerComponent>() ? "CharacterController" : "Dynamic RigidBody");
					issue.Hint = "Set Move to Character for a CharacterController, or remove the Dynamic RigidBody.";
					issues.push_back(std::move(issue));
					return;
				}
				if (entity.HasComponent<NavObstacleComponent>())
				{
					issue.Component = "NavObstacle";
					issue.Field.clear();
					issue.Message = std::format("{} shares its entity with a NavObstacle, which the crowd leaves out: the agent already counts", subject);
					issue.Hint = "Remove the NavObstacle, or move it to another entity.";
					issues.push_back(std::move(issue));
				}
			});
		}

		// M73 (decision 3H): NAV_ACCESS_UNKNOWN_KEY for each NavAccess of an effectively enabled entity of `scene`, in canonical
		// order (see FindNavigationSceneIssues), on its entity, then for each of its islands' as the world's bake places them, on
		// their anchor (the W73.1 review's note 2): against the keys and entities of the NavPassages of the scene as its bake
		// reads it (a world's islands placed), so an island's access may name its world's passages and the world's its islands'.
		static void AppendNavAccessIssues(const Scene& scene, AssetManager& assets, std::vector<NavigationSceneIssue>& issues)
		{
			if (scene.GetRegistry().view<NavAccessComponent>().empty() && scene.GetRegistry().view<SubSceneComponent>().empty())
				return;
			const Result<NavigationBakeScene> read = NavigationBakeScene::Create(scene, assets);
			const Scene& placed = read.has_value() ? read->GetScene() : scene;
			std::set<std::string_view> keys;
			std::set<UUID> passages;
			placed.ForEachCanonical([&keys, &passages](ConstEntity entity)
			{
				if (const NavPassageComponent* passage = entity.TryGetComponent<NavPassageComponent>())
				{
					passages.insert(entity.GetUUID());
					if (!passage->Key.empty())
						keys.insert(passage->Key);
				}
			});
			// The first entry of `access` that no passage answers, as the issue `subject` names, or nothing.
			const auto check = [&scene, &keys, &passages](const NavAccessComponent& access, const std::string& subject) -> std::optional<NavigationSceneIssue>
			{
				NavigationSceneIssue issue;
				issue.Code = std::string(NavAccessUnknownKeyCode);
				issue.Severity = DiagnosticSeverity::Warning;
				issue.Component = "NavAccess";
				for (const auto& [field, list] : { std::pair<std::string_view, const std::vector<std::string>*>("Keys", &access.Keys),
						 std::pair<std::string_view, const std::vector<std::string>*>("Avoid", &access.Avoid) })
				{
					for (const std::string& key : *list)
					{
						if (keys.contains(key))
							continue;
						issue.Field = std::string(field);
						issue.Message = std::format("{} names the key '{}' in {}, which no NavPassage of scene '{}' holds, so it {} nothing", subject, key, field,
							scene.GetName(), field == "Keys" ? "passes" : "avoids");
						issue.Hint = "Name a Key that a NavPassage of the scene holds (or one of its islands'), or remove the key.";
						return issue;
					}
				}
				for (const UUID passage : access.AvoidPassages)
				{
					if (passages.contains(passage))
						continue;
					issue.Field = "AvoidPassages";
					issue.Message =
						std::format("{} avoids the entity {}, which holds no NavPassage of scene '{}', so it avoids nothing", subject, passage.ToString(), scene.GetName());
					issue.Hint = "Name entities that hold a NavPassage in AvoidPassages, or remove the entry.";
					return issue;
				}
				return std::nullopt;
			};
			scene.ForEachCanonical([&scene, &check, &issues](ConstEntity entity)
			{
				const NavAccessComponent* access = entity.IsActive() ? entity.TryGetComponent<NavAccessComponent>() : nullptr;
				if (access == nullptr)
					return;
				std::optional<NavigationSceneIssue> issue = check(*access, std::format("the NavAccess of '{}'", scene.GetEntityPath(entity)));
				if (!issue.has_value())
					return;
				issue->Entity = entity.GetUUID();
				issues.push_back(std::move(*issue));
			});
			// Each island's NavAccess, as the world's bake places it (its AvoidPassages remapped with its entities), on its anchor.
			if (!read.has_value())
				return;
			for (const NavBakeIsland& island : read->GetIslands())
			{
				const std::string anchorPath = scene.GetEntityPath(scene.FindEntityByID(island.Anchor));
				for (const UUID id : island.Entities)
				{
					const ConstEntity entity = placed.FindEntityByID(id);
					const NavAccessComponent* access = entity.IsValid() && entity.IsActive() ? entity.TryGetComponent<NavAccessComponent>() : nullptr;
					if (access == nullptr)
						continue;
					std::optional<NavigationSceneIssue> issue = check(*access,
						std::format("the NavAccess of '{}' in the island '{}' of '{}'", GetIslandEntityPath(placed, island, entity), island.Path, anchorPath));
					if (!issue.has_value())
						continue;
					issue->Entity = island.Anchor;
					issue->Component = "SubScene";
					issue->Field = "Scene";
					issues.push_back(std::move(*issue));
				}
			}
		}

		// The mesh's and the links' checks of FindNavigationSceneIssues on the Navigation component of `owner`, appended to `issues`
		// (empty).
		static void AppendNavigationMeshIssues(const Scene& scene, AssetManager& assets, const PhysicsLayerTable* layers, ConstEntity owner,
			std::vector<NavigationSceneIssue>& issues)
		{
			const NavigationComponent& settings = owner.GetComponent<NavigationComponent>();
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
				issues.push_back(Utils::MakeNavigationIssue(NavMeshNotBakedCode, owner,
					handle.IsValid()
						? std::format("the navigation mesh of scene '{}' ({}) does not load: every navigation query finds nothing", scene.GetName(), handle.ToString())
						: std::format("the navigation of scene '{}' is not baked: every navigation query finds nothing", scene.GetName())));
				Utils::AppendNavLinkIssues(scene, placed, settings, nullptr, issues);
				return;
			}
			if (layers == nullptr)
			{
				Utils::AppendNavLinkIssues(scene, placed, settings, nullptr, issues);
				Utils::AppendNavPassageIssues(scene, placed, *mesh, issues);
				return;
			}

			const Result<NavigationBakeInput> input =
				placed != nullptr ? CollectNavigationBakeInput(*placed, *layers, assets) : Result<NavigationBakeInput>(std::unexpected(read.error()));
			if (!input.has_value())
			{
				issues.push_back(Utils::MakeNavigationIssue(NavMeshStaleCode, owner,
					std::format("the navigation mesh of scene '{}' cannot be checked against the scene, whose bake input cannot be read: {}", scene.GetName(),
						Utils::DescribeFailure(input.error()))));
			}
			else if (HashNavigationBakeInput(*input) != mesh->InputHash)
			{
				issues.push_back(Utils::MakeNavigationIssue(NavMeshStaleCode, owner,
					std::format("the navigation mesh of scene '{}' is stale: its static colliders, NavModifiers, NavLinks, sub-scene islands or Navigation settings changed after the bake",
						scene.GetName())));
			}
			Utils::AppendNavLinkIssues(scene, placed, settings, issues.empty() ? mesh.get() : nullptr, issues);
			// M73: the passages, whether or not the mesh is stale.
			Utils::AppendNavPassageIssues(scene, placed, *mesh, issues);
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

	std::vector<NavigationSceneIssue> FindNavigationSceneIssues(const Scene& scene, AssetManager& assets, const PhysicsLayerTable* layers,
		const NavAgentWorldCheck& islandWorlds)
	{
		std::vector<NavigationSceneIssue> issues;
		std::optional<ConstEntity> owner;
		if (!scene.GetRegistry().view<NavigationComponent>().empty())
		{
			scene.ForEachCanonical([&owner](ConstEntity entity)
			{
				if (!owner.has_value() && entity.IsActive() && entity.HasComponent<NavigationComponent>())
					owner = entity;
			});
		}
		if (owner.has_value())
			Utils::AppendNavigationMeshIssues(scene, assets, layers, *owner, issues);
		// M62: the agents, after the mesh's and the links' codes.
		Utils::AppendNavAgentIssues(scene, owner.has_value() ? &owner->GetComponent<NavigationComponent>() : nullptr, islandWorlds, issues);
		// M73: the access keys, after the agents; an island's keys may name its worlds' passages.
		if (!islandWorlds)
			Utils::AppendNavAccessIssues(scene, assets, issues);
		return issues;
	}

}
