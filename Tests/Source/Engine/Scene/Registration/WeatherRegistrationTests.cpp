#include "TestsPCH.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// The Weather category (M61, Docs/Decisions/0082-m61-weather.md decision 3A; ADR 0060's phase 11 ledger: the 22nd category,
// after M47's Water and M59's Decals): the Weather component.

namespace Engine {

	namespace {

		// The JSON pointers of the errors a validation of `weather` reports.
		std::vector<std::string> ValidateWeather(const TypeRegistry& registry, const ComponentInfo& info, const WeatherComponent& weather)
		{
			ResolveContext resolve;
			resolve.Registry = &registry;
			ValidationContext context;
			info.Validate(&weather, resolve, context);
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
		TEST_CASE("WeatherRegistration: the Weather is unique per scene in a category of its own, its ranges enforced")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* found = registry->FindComponent("Weather");
			REQUIRE(found != nullptr);
			const ComponentInfo& weather = *found;
			CHECK(weather.GetCategory() == "Weather");
			CHECK(weather.GetVersion() == 1);
			CHECK(weather.HasFlag(ComponentFlags::UniquePerScene));
			CHECK(weather.HasFlag(ComponentFlags::ScriptVisible));
			CHECK(weather.HasFlag(ComponentFlags::EditorVisible));
			CHECK(weather.HasFlag(ComponentFlags::Removable));
			CHECK(weather.GetRequires().empty());
			CHECK(weather.GetExcludes().empty());
			// The category's only component, registered last of phase 11 (ADR 0060's phase 11 ledger); phase 14's M70 appends the
			// Ropes category's two after it (ADR 0091's phase 14 ledger).
			CHECK(weather.GetIndex() + 3 == registry->GetComponents().size());
			CHECK(registry->GetComponents()[weather.GetIndex() + 1]->GetCategory() == "Ropes");
			const size_t inCategory = static_cast<size_t>(std::ranges::count_if(registry->GetComponents(), [](const ComponentInfo* component)
			{
				return component->GetCategory() == "Weather";
			}));
			CHECK(inCategory == 1);

			const auto kind = [&weather](std::string_view field, FieldType expected)
			{
				INFO(std::string(field));
				const FieldInfo* info = weather.FindField(field);
				REQUIRE(info != nullptr);
				CHECK(info->GetKind() == expected);
			};
			kind("Precipitation", FieldType::Enum);
			kind("Color", FieldType::Color4);
			kind("Splashes", FieldType::Bool);
			kind("Seed", FieldType::UInt32);
			const auto range = [&weather](std::string_view field, double min, double max)
			{
				INFO(std::string(field));
				const FieldInfo* info = weather.FindField(field);
				REQUIRE(info != nullptr);
				CHECK(info->GetMeta().Min == min);
				CHECK(info->GetMeta().Max == max);
			};
			range("Rate", 0.0, 1.0);
			range("Area", 5.0, 100.0);
			range("FallSpeed", static_cast<double>(0.1f), 50.0);
			range("DropLength", 0.0, 2.0);
			range("DropWidth", static_cast<double>(0.001f), static_cast<double>(0.1f));
			range("Color", 0.0, 1.0);
			range("SplashSize", 0.0, 1.0);
			range("Wetness", 0.0, 1.0);
			const EnumInfo* precipitation = registry->FindEnum("WeatherPrecipitation");
			REQUIRE(precipitation != nullptr);
			CHECK(precipitation->GetEntries().size() == 3);

			// The defaults are valid; a value outside its range is refused, field by field.
			const WeatherComponent defaults;
			CHECK(defaults.Precipitation == WeatherPrecipitation::Rain);
			CHECK(defaults.Wetness == 0.0f);
			CHECK(ValidateWeather(*registry, weather, defaults).empty());
			WeatherComponent wild = defaults;
			wild.Rate = 1.5f;
			wild.Area = 2.0f;
			wild.FallSpeed = 0.0f;
			wild.DropWidth = 0.5f;
			wild.Wetness = -0.25f;
			wild.Color = glm::vec4(1.0f, 2.0f, 1.0f, 1.0f);
			std::vector<std::string> errors = ValidateWeather(*registry, weather, wild);
			std::ranges::sort(errors);
			const std::vector<std::string> expected = { "/Area", "/Color/1", "/DropWidth", "/FallSpeed", "/Rate", "/Wetness" };
			CHECK(errors == expected);
		}
	}

}
