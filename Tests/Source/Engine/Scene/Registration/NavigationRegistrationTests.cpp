#include "TestsPCH.h"

#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <vector>

// The Navigation category's passages (M73, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3A): NavPassage and
// NavAccess after NavObstacle, the passage's bake fields hidden from scripts, and the rules their Validate and Generate keep.

namespace Engine {

	namespace {

		// The JSON pointers of the errors `type`'s rules find in `object`.
		std::vector<std::string> ValidatePassage(const TypeRegistry& registry, const StructInfo& type, const void* object)
		{
			ResolveContext resolve;
			resolve.Registry = &registry;
			ValidationContext context;
			type.Validate(object, resolve, context);
			std::vector<std::string> pointers;
			for (const ValidationIssue& issue : context.GetIssues())
			{
				if (issue.Severity == DiagnosticSeverity::Error)
					pointers.push_back(issue.JsonPointer);
			}
			return pointers;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("NavigationRegistration: NavPassage and NavAccess follow NavObstacle in Navigation, their ranges and lengths enforced")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			std::vector<std::string> navigation;
			for (const ComponentInfo* component : registry->GetComponents())
			{
				if (component->GetCategory() == "Navigation")
					navigation.push_back(component->GetName());
			}
			CHECK(navigation == std::vector<std::string>{ "Navigation", "NavModifier", "NavLink", "NavAgent", "NavObstacle", "NavPassage", "NavAccess" });

			const ComponentInfo* passage = registry->FindComponent("NavPassage");
			REQUIRE(passage != nullptr);
			CHECK(passage->GetVersion() == 1);
			// The bake's input: its box and cost, within their ranges, which scripts never see.
			const FieldInfo* halfExtents = passage->FindField("HalfExtents");
			const FieldInfo* cost = passage->FindField("Cost");
			REQUIRE(halfExtents != nullptr);
			REQUIRE(cost != nullptr);
			CHECK(halfExtents->GetMeta().Min == std::optional<double>(0.01));
			CHECK(halfExtents->GetMeta().Max == std::optional<double>(10000.0));
			CHECK_FALSE(halfExtents->GetMeta().Scriptable);
			CHECK(cost->GetMeta().Min == std::optional<double>(1.0));
			CHECK(cost->GetMeta().Max == std::optional<double>(static_cast<double>(MaxNavAreaCost)));
			CHECK_FALSE(cost->GetMeta().Scriptable);
			for (const std::string_view field : { "Open", "Key", "ClosedByObstacles" })
			{
				CAPTURE(field);
				REQUIRE(passage->FindField(field) != nullptr);
				CHECK(passage->FindField(field)->GetMeta().Scriptable);
			}
			// The Key: 0 to 32 bytes; Generate clears a longer one.
			NavPassageComponent door;
			CHECK(ValidatePassage(*registry, *passage, &door).empty());
			door.Key = std::string(MaxNavPassageKeyLength, 'k');
			CHECK(ValidatePassage(*registry, *passage, &door).empty());
			door.Key.push_back('k');
			CHECK(ValidatePassage(*registry, *passage, &door) == std::vector<std::string>{ "/Key" });
			Random random(1);
			passage->Generate(&door, random);
			CHECK(door.Key.empty());
			CHECK(ValidatePassage(*registry, *passage, &door).empty());

			const ComponentInfo* access = registry->FindComponent("NavAccess");
			REQUIRE(access != nullptr);
			CHECK(access->GetVersion() == 1);
			NavAccessComponent keys;
			keys.Keys = { "Workshop" };
			keys.Avoid = { "Cellar" };
			keys.AvoidPassages = { UUID(0x1) };
			CHECK(ValidatePassage(*registry, *access, &keys).empty());
			keys.Keys.push_back("");
			keys.Avoid.push_back(std::string(MaxNavPassageKeyLength + 1, 'a'));
			CHECK(ValidatePassage(*registry, *access, &keys) == std::vector<std::string>{ "/Keys", "/Avoid" });
			// Generate drops the empty and the long keys, keeping the others in order.
			access->Generate(&keys, random);
			CHECK(keys.Keys == std::vector<std::string>{ "Workshop" });
			CHECK(keys.Avoid == std::vector<std::string>{ "Cellar" });
			CHECK(ValidatePassage(*registry, *access, &keys).empty());
			NavAccessComponent many;
			many.Keys.assign(MaxNavAccessEntries + 1, "Inn");
			many.Avoid.assign(MaxNavAccessEntries, "Inn");
			many.AvoidPassages.assign(MaxNavAccessEntries + 1, UUID(0x2));
			CHECK(ValidatePassage(*registry, *access, &many) == std::vector<std::string>{ "/Keys", "/AvoidPassages" });
			// Generate cuts each list to its 32 entries.
			access->Generate(&many, random);
			CHECK(many.Keys.size() == MaxNavAccessEntries);
			CHECK(many.Avoid.size() == MaxNavAccessEntries);
			CHECK(many.AvoidPassages.size() == MaxNavAccessEntries);
			CHECK(ValidatePassage(*registry, *access, &many).empty());
		}
	}

}
