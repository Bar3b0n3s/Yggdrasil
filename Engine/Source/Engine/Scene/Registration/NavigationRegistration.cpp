#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/ComponentRegistration.h"
#include "Engine/Scene/Components/NavLinkComponent.h"

#include <format>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// The Navigation category (M30, Docs/Decisions/0045-m30-navigation.md decision 5; ADR 0042's phase-5 ledger: after Terrain,
// in landing order): the scene's Navigation (its baked mesh, agent types and bake settings), the NavModifier boxes that
// mark areas of it and, after them (M51, Docs/Decisions/0070-m51-tiled-navigation.md decision 3D), the NavLink off-mesh
// links. All are the editor's bake's input, so none is script-visible: scripts reach the baked mesh through the Navigation
// namespace's queries, which name each link a path crosses.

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
	}

}
