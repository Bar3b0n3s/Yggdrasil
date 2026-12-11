#include "TestsPCH.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// The Fog category (M32, Docs/Decisions/0047-m32-fog-ssr.md decision 2): M64's VolumetricFog after the Fog
// (Docs/Decisions/0086-m64-volumetric-light.md decision 3A; ADR 0060's phase 12 ledger).

namespace Engine {

	namespace {

		// The JSON pointers of the errors a validation of `volume` reports.
		std::vector<std::string> ValidateVolumetricFog(const TypeRegistry& registry, const ComponentInfo& info, const VolumetricFogComponent& volume)
		{
			ResolveContext resolve;
			resolve.Registry = &registry;
			ValidationContext context;
			info.Validate(&volume, resolve, context);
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
		TEST_CASE("FogRegistration: the VolumetricFog follows the Fog in Fog, requires it and is unique per scene, its ranges enforced")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* found = registry->FindComponent("VolumetricFog");
			const ComponentInfo* fog = registry->FindComponent("Fog");
			REQUIRE(found != nullptr);
			REQUIRE(fog != nullptr);
			const ComponentInfo& volume = *found;
			CHECK(volume.GetCategory() == "Fog");
			CHECK(volume.GetVersion() == 1);
			CHECK(volume.HasFlag(ComponentFlags::UniquePerScene));
			CHECK(volume.HasFlag(ComponentFlags::ScriptVisible));
			CHECK(volume.HasFlag(ComponentFlags::EditorVisible));
			CHECK(volume.HasFlag(ComponentFlags::Removable));
			CHECK(volume.HasFlag(ComponentFlags::Serializable));
			REQUIRE(volume.GetRequires().size() == 1);
			CHECK(volume.GetRequires().front() == fog);
			CHECK(volume.GetExcludes().empty());
			// Right after the Fog, the category's two components.
			CHECK(fog->GetIndex() + 1 == volume.GetIndex());
			std::vector<std::string_view> inCategory;
			for (const ComponentInfo* component : registry->GetComponents())
			{
				if (component->GetCategory() == "Fog")
					inCategory.push_back(component->GetName());
			}
			const std::vector<std::string_view> expectedCategory = { "Fog", "VolumetricFog" };
			CHECK(inCategory == expectedCategory);

			const FieldInfo* quality = volume.FindField("Quality");
			REQUIRE(quality != nullptr);
			CHECK(quality->GetKind() == FieldType::Enum);
			const EnumInfo* qualities = registry->FindEnum("VolumetricFogQuality");
			REQUIRE(qualities != nullptr);
			std::vector<std::string> names;
			for (const EnumEntry& entry : qualities->GetEntries())
				names.push_back(entry.Name);
			// In cost order (M66, Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3A: Ultra appended).
			const std::vector<std::string> expectedNames = { "Low", "Medium", "High", "Ultra" };
			CHECK(names == expectedNames);
			const auto range = [&volume](std::string_view field, double min, double max, std::string_view unit)
			{
				INFO(std::string(field));
				const FieldInfo* info = volume.FindField(field);
				REQUIRE(info != nullptr);
				CHECK(info->GetKind() == FieldType::Float);
				CHECK(info->GetMeta().Min == min);
				CHECK(info->GetMeta().Max == max);
				CHECK(info->GetMeta().Unit == unit);
			};
			range("MaxDistance", 10.0, 1000.0, "m");
			range("Scattering", 0.0, 1.0, "");
			range("Anisotropy", -static_cast<double>(0.9f), static_cast<double>(0.9f), "");
			range("SunIntensity", 0.0, 100.0, "");
			range("LightIntensity", 0.0, 100.0, "");

			// The defaults are valid; a value outside its range is refused, field by field.
			const VolumetricFogComponent defaults;
			CHECK(defaults.Quality == VolumetricFogQuality::Medium);
			CHECK(defaults.MaxDistance == 150.0f);
			CHECK(defaults.Anisotropy == 0.3f);
			CHECK(ValidateVolumetricFog(*registry, volume, defaults).empty());
			VolumetricFogComponent wild = defaults;
			wild.MaxDistance = 5.0f;
			wild.Scattering = 1.5f;
			wild.Anisotropy = -0.95f;
			wild.SunIntensity = -1.0f;
			wild.LightIntensity = 101.0f;
			std::vector<std::string> errors = ValidateVolumetricFog(*registry, volume, wild);
			std::ranges::sort(errors);
			const std::vector<std::string> expected = { "/Anisotropy", "/LightIntensity", "/MaxDistance", "/Scattering", "/SunIntensity" };
			CHECK(errors == expected);
		}
	}

}
