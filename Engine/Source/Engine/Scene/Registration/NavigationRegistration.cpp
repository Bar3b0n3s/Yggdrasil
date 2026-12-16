#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Random.h"
#include "Engine/Physics/CharacterController.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/ComponentRegistration.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"

#include <format>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// The Navigation category (M30, Docs/Decisions/0045-m30-navigation.md decision 5; ADR 0042's phase-5 ledger: after Terrain,
// in landing order): the scene's Navigation (its baked mesh, agent types and bake settings), the NavModifier boxes that
// mark areas of it and, after them (M51, Docs/Decisions/0070-m51-tiled-navigation.md decision 3D), the NavLink off-mesh
// links. These three are the editor's bake's input, so none is script-visible: scripts reach the baked mesh through the
// Navigation namespace's queries, which name each link a path crosses. After them (M62,
// Docs/Decisions/0083-m62-wildlife-crowds.md decision 3A), the run-time NavAgent and NavObstacle, never the bake's input, are
// the category's script-visible components: the crowd the NavigationAgents phase moves and the shapes it avoids. After them
// (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3A), the NavPassage doorways a bake marks and scripts
// switch at run time, and the NavAccess keys and avoidances an entity's agent and queries carry.

namespace Engine {

	namespace Utils {

		// One to MaxNavAgentTypes agent types with unique names of 1 to MaxNavAgentNameLength bytes, and unique, non-empty
		// layer names.
		static void ValidateNavigation(const NavigationComponent& navigation, ValidationContext& context)
		{
			if (navigation.AgentTypes.empty() || navigation.AgentTypes.size() > MaxNavAgentTypes)
				context.Error("AgentTypes", std::format("must hold 1 to {} agent types, not {}", MaxNavAgentTypes, navigation.AgentTypes.size()));
			std::set<std::string_view> names;
			for (const NavAgentType& agent : navigation.AgentTypes)
			{
				if (agent.Name.empty() || agent.Name.size() > MaxNavAgentNameLength)
				{
					context.Error("AgentTypes", std::format("agent type '{}' must have a name of 1 to {} bytes", agent.Name, MaxNavAgentNameLength));
				}
				else if (!names.insert(agent.Name).second)
				{
					context.Error("AgentTypes", std::format("two agent types are named '{}'", agent.Name));
				}
			}
			std::set<std::string_view> layers;
			for (const std::string& layer : navigation.Layers)
			{
				if (layer.empty())
					context.Error("Layers", "a layer name is empty");
				else if (!layers.insert(layer).second)
					context.Error("Layers", std::format("the layer '{}' is named twice", layer));
			}
		}

		// M51: a Kind of 1 to MaxNavLinkKindLength bytes, and unique, non-empty agent type names.
		static void ValidateNavLink(const NavLinkComponent& link, ValidationContext& context)
		{
			if (link.Kind.empty() || link.Kind.size() > MaxNavLinkKindLength)
				context.Error("Kind", std::format("must have 1 to {} bytes, not {}", MaxNavLinkKindLength, link.Kind.size()));
			std::set<std::string_view> names;
			for (const std::string& agent : link.AgentTypes)
			{
				if (agent.empty())
					context.Error("AgentTypes", "an agent type name is empty");
				else if (!names.insert(agent).second)
					context.Error("AgentTypes", std::format("the agent type '{}' is named twice", agent));
			}
		}

		static void MakeNavLinkValid(NavLinkComponent& link, Random& /*random*/)
		{
			if (link.Kind.empty() || link.Kind.size() > MaxNavLinkKindLength)
				link.Kind = "Jump";
			std::set<std::string> seen;
			std::erase_if(link.AgentTypes, [&seen](const std::string& agent)
			{
				return agent.empty() || !seen.insert(agent).second;
			});
		}

		// M62: an AgentType of at most MaxNavAgentNameLength bytes (empty names the mesh's first).
		static void ValidateNavAgent(const NavAgentComponent& agent, ValidationContext& context)
		{
			if (agent.AgentType.size() > MaxNavAgentNameLength)
				context.Error("AgentType", std::format("must have at most {} bytes, not {}", MaxNavAgentNameLength, agent.AgentType.size()));
		}

		static void MakeNavAgentValid(NavAgentComponent& agent, Random& /*random*/)
		{
			if (agent.AgentType.size() > MaxNavAgentNameLength)
				agent.AgentType.clear();
		}

		// M73: a Key of at most MaxNavPassageKeyLength bytes (empty: no key passes the passage closed).
		static void ValidateNavPassage(const NavPassageComponent& passage, ValidationContext& context)
		{
			if (passage.Key.size() > MaxNavPassageKeyLength)
				context.Error("Key", std::format("must have at most {} bytes, not {}", MaxNavPassageKeyLength, passage.Key.size()));
		}

		static void MakeNavPassageValid(NavPassageComponent& passage, Random& /*random*/)
		{
			if (passage.Key.size() > MaxNavPassageKeyLength)
				passage.Key.clear();
		}

		// M73: at most MaxNavAccessEntries keys, avoided keys and avoided passages, each key 1 to MaxNavPassageKeyLength bytes.
		static void ValidateNavAccess(const NavAccessComponent& access, ValidationContext& context)
		{
			const auto checkKeys = [&context](std::string_view field, const std::vector<std::string>& keys)
			{
				if (keys.size() > MaxNavAccessEntries)
					context.Error(field, std::format("must hold at most {} keys, not {}", MaxNavAccessEntries, keys.size()));
				for (const std::string& key : keys)
				{
					if (key.empty() || key.size() > MaxNavPassageKeyLength)
						context.Error(field, std::format("a key must have 1 to {} bytes, not {}", MaxNavPassageKeyLength, key.size()));
				}
			};
			checkKeys("Keys", access.Keys);
			checkKeys("Avoid", access.Avoid);
			if (access.AvoidPassages.size() > MaxNavAccessEntries)
				context.Error("AvoidPassages", std::format("must hold at most {} passages, not {}", MaxNavAccessEntries, access.AvoidPassages.size()));
		}

		static void MakeNavAccessValid(NavAccessComponent& access, Random& /*random*/)
		{
			for (std::vector<std::string>* keys : { &access.Keys, &access.Avoid })
			{
				std::erase_if(*keys, [](const std::string& key)
				{
					return key.empty() || key.size() > MaxNavPassageKeyLength;
				});
				if (keys->size() > MaxNavAccessEntries)
					keys->resize(MaxNavAccessEntries);
			}
			if (access.AvoidPassages.size() > MaxNavAccessEntries)
				access.AvoidPassages.resize(MaxNavAccessEntries);
		}

		static void MakeNavigationValid(NavigationComponent& navigation, Random& /*random*/)
		{
			if (navigation.AgentTypes.size() > MaxNavAgentTypes)
				navigation.AgentTypes.resize(MaxNavAgentTypes);
			if (navigation.AgentTypes.empty())
				navigation.AgentTypes.emplace_back();
			for (size_t index = 0; index < navigation.AgentTypes.size(); ++index)
				navigation.AgentTypes[index].Name = std::format("Agent{}", index);
			std::set<std::string> seen;
			std::erase_if(navigation.Layers, [&seen](const std::string& layer)
			{
				return layer.empty() || !seen.insert(layer).second;
			});
		}

	}

	void RegisterNavigationComponents(TypeRegistry& registry)
	{
		registry.Enum<NavModifierKind>("NavModifierKind", "What a NavModifier does to the navigation mesh inside its box.")
			.Entry(NavModifierKind::NotWalkable, "NotWalkable", "No agent walks there: the box cuts a hole in the navigation mesh.")
			.Entry(NavModifierKind::Cost, "Cost", "Walkable at Cost times the distance, so paths avoid it unless no cheaper way exists.")
			.Entry(NavModifierKind::HeightBands, "HeightBands",
				"Walkable as around it, its polygons cut along height contours every 0.25 m, so a query's MinY (a tide's line) follows the surface closely.");

		registry.Struct<NavAgentType>("NavAgentType", "One kind of agent the scene's navigation mesh is baked for, which queries name.")
			.Field("Name", &NavAgentType::Name, "The name queries give (Navigation.FindPath's agent); unique in its component.")
			.Field("Radius", &NavAgentType::Radius, "The clearance the agent's paths keep from walls and edges, in metres.",
				{ .Min = static_cast<double>(MinNavAgentRadius), .Max = static_cast<double>(MaxNavAgentRadius), .Unit = "m" })
			.Field("Height", &NavAgentType::Height, "The headroom the agent needs to pass under an obstacle, in metres.",
				{ .Min = static_cast<double>(MinNavAgentHeight), .Max = static_cast<double>(MaxNavAgentHeight), .Unit = "m" })
			.Field("MaxSlope", &NavAgentType::MaxSlope, "The steepest slope the agent walks up, in degrees.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxNavAgentSlope), .Unit = "deg" })
			.Field("MaxStep", &NavAgentType::MaxStep,
				"The highest ledge the agent steps onto, in metres; a bake refuses one below the Navigation component's CellHeight.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxNavAgentStep), .Unit = "m" });

		RegisterComponent<NavigationComponent>(registry, "Navigation",
			"The scene's navigation mesh (one per scene): its agent types and bake settings, and the mesh navigation.bake builds from the "
			"scene's static colliders for the Navigation script namespace's queries.")
			.Category("Navigation")
			.Version(1)
			.Flags(ComponentFlags::UniquePerScene)
			.RemoveFlags(ComponentFlags::ScriptVisible)
			.Field("NavMesh", &NavigationComponent::NavMesh, "The baked navigation mesh, which navigation.bake writes and assigns; null finds no path.")
			.Field("AgentTypes", &NavigationComponent::AgentTypes, "One to four agent types, each baked into a mesh of its own.")
			.Field("Layers", &NavigationComponent::Layers,
				"The physics layers whose static colliders the bake reads, by name from project settings; empty reads every layer.")
			.Field("CellSize", &NavigationComponent::CellSize,
				"The width of the bake's voxels, in metres: smaller follows walls more closely and bakes more slowly.",
				{ .Min = static_cast<double>(MinNavCellSize), .Max = static_cast<double>(MaxNavCellSize), .Unit = "m" })
			.Field("CellHeight", &NavigationComponent::CellHeight,
				"The height of the bake's voxels, in metres: the precision of steps and slopes; at most every agent type's MaxStep.",
				{ .Min = static_cast<double>(MinNavCellSize), .Max = static_cast<double>(MaxNavCellSize), .Unit = "m" })
			.Field("MinRegionArea", &NavigationComponent::MinRegionArea,
				"Walkable islands smaller than this many square metres are left out of the mesh (a table top, a narrow ledge).",
				{ .Min = 0.0, .Max = 10000.0, .Unit = "m2" })
			.Validate(&Utils::ValidateNavigation)
			.Generate(&Utils::MakeNavigationValid);

		RegisterComponent<NavModifierComponent>(registry, "NavModifier",
			"A box around the entity that marks the navigation mesh at the next bake: not walkable, walkable at a cost that paths avoid, or cut into "
			"height bands that a query's MinY follows.")
			.Category("Navigation")
			.Version(1)
			.RemoveFlags(ComponentFlags::ScriptVisible)
			.Requires<TransformComponent>()
			.Field("Kind", &NavModifierComponent::Kind, "Whether the box is not walkable, walkable at Cost, or cut into HeightBands.")
			.Field("Cost", &NavModifierComponent::Cost, "How many times the distance a path inside the box costs (Kind Cost).",
				{ .Min = 1.0, .Max = static_cast<double>(MaxNavAreaCost) })
			.Field("HalfExtents", &NavModifierComponent::HalfExtents,
				"Half the box's size along the entity's axes, in metres; the entity's scale applies and its rotation's yaw turns it.",
				{ .Min = 0.01, .Max = 10000.0, .Unit = "m" });

		RegisterComponent<NavLinkComponent>(registry, "NavLink",
			"An off-mesh link from the entity to End (a jump, a drop) that the next bake joins to the navigation mesh, which paths take "
			"and Navigation.FindPath reports so a script plays the leap.")
			.Category("Navigation")
			.Version(1)
			.RemoveFlags(ComponentFlags::ScriptVisible)
			.Requires<TransformComponent>()
			.Field("End", &NavLinkComponent::End, "The link's far end in the entity's space, in metres; its near end is the entity's position.", { .Unit = "m" })
			.Field("Bidirectional", &NavLinkComponent::Bidirectional, "Whether paths take the link both ways; false: from the entity to End only.")
			.Field("Radius", &NavLinkComponent::Radius, "How far each end looks for the navigation mesh horizontally, in metres.",
				{ .Min = static_cast<double>(MinNavLinkRadius), .Max = static_cast<double>(MaxNavLinkRadius), .Unit = "m" })
			.Field("Cost", &NavLinkComponent::Cost, "How many times its length the link costs a path that takes it.", { .Min = 1.0, .Max = static_cast<double>(MaxNavAreaCost) })
			.Field("AgentTypes", &NavLinkComponent::AgentTypes, "The Navigation component's agent types the link serves, by name; empty serves every one.")
			.Field("Kind", &NavLinkComponent::Kind, "What the link is to scripts (Jump, Leap, Drop), reported with each crossing; 1 to 32 bytes.")
			.Validate(&Utils::ValidateNavLink)
			.Generate(&Utils::MakeNavLinkValid);

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3A): the crowd's agents and obstacles, after NavLink.
		registry.Enum<NavAgentMove>("NavAgentMove", "How the engine moves a NavAgent at its avoidance velocity each tick.")
			.Entry(NavAgentMove::Engine, "Engine", "Along its agent type's navigation mesh: the entity is placed on the mesh's surface, sliding along walls.")
			.Entry(NavAgentMove::Character, "Character", "Through its CharacterController: the avoidance velocity is the character's walk.")
			.Entry(NavAgentMove::Report, "Report", "Nowhere: the engine only writes Velocity, and the script moves the entity (a leap across a link).");
		registry.Enum<NavObstacleShape>("NavObstacleShape", "The shape of a NavObstacle.")
			.Entry(NavObstacleShape::Cylinder, "Cylinder", "Radius and Height, centred on the entity: a moving obstacle, avoided at its velocity.")
			.Entry(NavObstacleShape::Box, "Box", "HalfExtents, centred on the entity and turned by its yaw: a parked vehicle, avoided as standing still.");

		RegisterComponent<NavAgentComponent>(registry, "NavAgent",
			"An agent of the crowd: each tick the engine avoids every other agent and NavObstacle at DesiredVelocity, moves the entity by "
			"Move and writes Velocity.")
			.Category("Navigation")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("AgentType", &NavAgentComponent::AgentType,
				"The Navigation component's agent type whose mesh an Engine agent walks and whose height (and radius when Radius is 0) it takes, "
				"at most 64 bytes; empty: the mesh's first.")
			.Field("Radius", &NavAgentComponent::Radius, "The agent's radius in the crowd, in metres; 0 takes its agent type's (0.5 m without one).",
				{ .Min = 0.0, .Max = static_cast<double>(MaxNavAgentRadius), .Unit = "m" })
			.Field("MaxSpeed", &NavAgentComponent::MaxSpeed, "The fastest the agent moves, in metres per second.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxNavAgentSpeed), .Unit = "m/s" })
			.Field("MaxAcceleration", &NavAgentComponent::MaxAcceleration, "How fast the agent's velocity changes, in metres per second squared.",
				{ .Min = static_cast<double>(MinNavAgentAcceleration), .Max = static_cast<double>(MaxNavAgentAcceleration), .Unit = "m/s^2" })
			.Field("DesiredVelocity", &NavAgentComponent::DesiredVelocity,
				"The velocity the script wants, in metres per second (toward its path's next corner); its horizontal part is avoided with.",
				{ .Min = -static_cast<double>(MaxCharacterSpeed), .Max = static_cast<double>(MaxCharacterSpeed), .Unit = "m/s" })
			.Field("Velocity", &NavAgentComponent::Velocity,
				"The horizontal velocity the engine gave the agent at the last tick, in metres per second; written by the engine only.",
				{ .Min = -static_cast<double>(MaxCharacterSpeed), .Max = static_cast<double>(MaxCharacterSpeed), .Unit = "m/s", .ReadOnly = true })
			.Field("Avoidance", &NavAgentComponent::Avoidance,
				"Whether the agent avoids the others; false walks DesiredVelocity through the crowd, its neighbours taking the whole avoidance.")
			.Field("Priority", &NavAgentComponent::Priority,
				"Of two neighbours apart, the one of lower Priority takes the whole avoidance and equals take half each; two that already overlap "
				"share it, and their separation, equally.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxNavAgentPriority) })
			.Field("Move", &NavAgentComponent::Move, "How the engine moves the agent: along the mesh, through its CharacterController, or not at all.")
			.Field("MinY", &NavAgentComponent::MinY,
				"An Engine agent never enters the mesh where its surface dips below this height, in metres (a tide's water line).",
				{ .Min = static_cast<double>(NavAgentNoMinY), .Max = -static_cast<double>(NavAgentNoMinY), .Unit = "m" })
			.Validate(&Utils::ValidateNavAgent)
			.Generate(&Utils::MakeNavAgentValid);

		RegisterComponent<NavObstacleComponent>(registry, "NavObstacle",
			"A cylinder or box that every NavAgent avoids and Navigation.FindPath {AroundObstacles = true} routes round; it never changes the "
			"navigation mesh.")
			.Category("Navigation")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Shape", &NavObstacleComponent::Shape, "A cylinder (Radius and Height) or a box (HalfExtents), centred on the entity.")
			.Field("Radius", &NavObstacleComponent::Radius, "The cylinder's radius, in metres.", { .Min = 0.05, .Max = 100.0, .Unit = "m" })
			.Field("Height", &NavObstacleComponent::Height, "The cylinder's height, centred on the entity, in metres.", { .Min = 0.01, .Max = 1000.0, .Unit = "m" })
			.Field("HalfExtents", &NavObstacleComponent::HalfExtents,
				"Half the box's size along the entity's axes, in metres; the entity's scale applies and its rotation's yaw turns it.",
				{ .Min = 0.01, .Max = 1000.0, .Unit = "m" });

		// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3A): the passages, after NavObstacle. HalfExtents and
		// Cost are the bake's input, hidden from scripts (a write would change nothing until a rebake).
		RegisterComponent<NavPassageComponent>(registry, "NavPassage",
			"A doorway, gate or bridge the next bake marks in the navigation mesh, which scripts open and close at run time: a closed passage "
			"is a wall to paths and the crowd, except for the queries and agents that hold its Key.")
			.Category("Navigation")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("HalfExtents", &NavPassageComponent::HalfExtents,
				"Half the passage's box along the entity's axes, in metres, which the next bake marks; the entity's scale applies and its "
				"rotation's yaw turns it. Reach below the doorway's floor and across its threshold.",
				{ .Min = 0.01, .Max = 10000.0, .Unit = "m", .Scriptable = false })
			.Field("Cost", &NavPassageComponent::Cost, "How many times its length a path through the passage costs, from the next bake.",
				{ .Min = 1.0, .Max = static_cast<double>(MaxNavAreaCost), .Scriptable = false })
			.Field("Open", &NavPassageComponent::Open,
				"Whether paths and Engine agents pass; a closed passage is a wall but to the queries and agents that hold its Key, from the "
				"next NavigationAgents phase.")
			.Field("Key", &NavPassageComponent::Key,
				"The key that passes the passage while it is closed (NavAccess.Keys, a query's Keys), at most 32 bytes; empty: none passes it "
				"closed (a jammed lock).")
			.Field("ClosedByObstacles", &NavPassageComponent::ClosedByObstacles,
				"Whether a Box NavObstacle covering the passage's baked box also closes it (a handcart in a lane); a Cylinder (a walker) never "
				"does.")
			.Validate(&Utils::ValidateNavPassage)
			.Generate(&Utils::MakeNavPassageValid);

		RegisterComponent<NavAccessComponent>(registry, "NavAccess",
			"The passages the entity may use and avoid: an Engine NavAgent's moves follow it, and a query's options take it with Access.")
			.Category("Navigation")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Keys", &NavAccessComponent::Keys,
				"The keys the entity holds: a closed NavPassage whose Key is one of them passes; at most 32 keys of 1 to 32 bytes.")
			.Field("Avoid", &NavAccessComponent::Avoid,
				"Keys whose NavPassages the entity never passes, open or not (a cellar's ladder it keeps off); at most 32 keys of 1 to 32 bytes.")
			.Field("AvoidPassages", &NavAccessComponent::AvoidPassages,
				"NavPassages the entity never passes, open or not (a footbridge without a key); at most 32.")
			.Validate(&Utils::ValidateNavAccess)
			.Generate(&Utils::MakeNavAccessValid);
	}

}
