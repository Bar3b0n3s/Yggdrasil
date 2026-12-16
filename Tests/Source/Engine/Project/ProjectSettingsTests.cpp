#include "TestsPCH.h"

#include "Engine/Project/ProjectSettings.h"

#include "Engine/Asset/StringTableData.h"
#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Random.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Support/DefaultFields.h"
#include "Support/SceneTestFixture.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <span>

namespace Engine {

	// The sorted pointers of the errors Validate reports for `object`, an object of a registered struct.
	template<typename T>
	static std::vector<std::string> ValidationErrorPointers(const TypeRegistry& registry, const T& object)
	{
		const StructInfo* type = registry.FindStruct<T>();
		REQUIRE(type != nullptr);
		ResolveContext resolve;
		resolve.Registry = &registry;
		ValidationContext context;
		type->Validate(&object, resolve, context);
		std::vector<std::string> pointers;
		for (const ValidationIssue& issue : context.GetIssues())
		{
			if (issue.Severity == DiagnosticSeverity::Error)
				pointers.push_back(issue.JsonPointer);
		}
		std::sort(pointers.begin(), pointers.end());
		return pointers;
	}

	TEST_SUITE("Project")
	{
		// ADR 0022 decision 9: the §15.5 Timing clock [0.004, 0.016, 0.0334, 0.083, 0.5, 0.0] ends with a zero-length frame,
		// so a frame delta may be 0; an all-zero clock stays invalid (ADR 0019 decision 10), now already in the project file.
		TEST_CASE("ProjectSettings: a scripted clock may hold zero deltas but not only zeros")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const auto reload = [&registry](const std::vector<float>& clock) -> Result<ProjectSettings>
			{
				ProjectSettings settings;
				TestSuiteSettings suite;
				suite.Script = "Assets/Tests/Timing/Timing.test.luau";
				suite.Clock = clock;
				settings.Testing.Suites.push_back(suite);
				ENGINE_TRY_ASSIGN(const Json document, ProjectSerializer::ToJson(settings, *registry));
				ProjectLoadReport report;
				return ProjectSerializer::FromJson(document, *registry, ProjectLoadOptions{}, report);
			};
			const std::vector<float> clock = { 0.004f, 0.016f, 0.0334f, 0.083f, 0.5f, 0.0f };
			const Result<ProjectSettings> timing = reload(clock);
			REQUIRE_MESSAGE(timing.has_value(), timing.error().ToString());
			CHECK(timing->Testing.Suites[0].Clock == clock);
			for (const std::vector<float>& valid : { std::vector<float>{ 0.0f, 0.0f, 0.25f }, std::vector<float>{ 0.016f } })
			{
				const Result<ProjectSettings> accepted = reload(valid);
				REQUIRE_MESSAGE(accepted.has_value(), accepted.error().ToString());
				CHECK(accepted->Testing.Suites[0].Clock == valid);
			}

			for (const std::vector<float>& invalid : { std::vector<float>{ 0.0f, 0.0f }, std::vector<float>{ 0.0f }, std::vector<float>{ 0.016f, -0.004f } })
			{
				const Result<ProjectSettings> rejected = reload(invalid);
				REQUIRE_FALSE(rejected.has_value());
				CHECK(rejected.error().GetCode() == ErrorCode::Validation);
				CHECK(rejected.error().ToString().find("Clock") != std::string::npos);
			}
		}

		TEST_CASE("ProjectSettings: AllSettings.eproj sets every field to a non-default value")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const Result<std::string> text = Test::ReadTestDataText("Project/AllSettings.eproj");
			REQUIRE(text.has_value());

			ProjectLoadReport report;
			const Result<ProjectSettings> settings = ProjectSerializer::LoadFromString(*text, *registry, ProjectLoadOptions{}, report);
			REQUIRE(settings.has_value());
			CHECK(report.Diagnostics.empty());

			const StructInfo* type = registry->FindStruct<ProjectSettings>();
			REQUIRE(type != nullptr);
			const Result<Json> actual = type->ToJson(&*settings);
			REQUIRE(actual.has_value());

			std::vector<std::string> uncovered;
			Test::CollectDefaultFields(*type, { &*actual }, type->MakeDefaultJson(), "", uncovered);
			std::string listing;
			for (const std::string& pointer : uncovered)
				listing += pointer + " ";
			INFO("fields still at their default: ", listing);
			CHECK(uncovered.empty());

			// Spot checks of the typed values.
			CHECK(settings->Simulation.MaxEntities == 4096);
			CHECK(settings->Export.Version == "2.3.4");
			CHECK(settings->Input.Actions.at("MoveX").Invert);
			REQUIRE(settings->Testing.Suites.size() == 1);
			CHECK(settings->Testing.Suites[0].Overrides.PauseOnError == TestSuiteOverrides::PauseOnErrorOverride::Continue);
			const std::vector<TestSuiteSettings::Mode> modes = { TestSuiteSettings::Mode::Editor, TestSuiteSettings::Mode::Release };
			CHECK(settings->Testing.Suites[0].Modes == modes);
		}

		TEST_CASE("ProjectSettings: every settings struct and enum is registered")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const std::array<std::string_view, 15> structs = {
				"ProjectSettings",
				"WindowSettings",
				"SimulationSettings",
				"PhysicsSettings",
				"InputSettings",
				"InputAction",
				"RenderingSettings",
				"ScriptingSettings",
				"ExportSettings",
				"TestingSettings",
				"TestSuite",
				"TestSuiteOverrides",
				"SortingLayersSettings",
				"Physics2DSettings",
				"LocalizationSettings",
			};
			for (const std::string_view name : structs)
			{
				INFO(std::string(name));
				CHECK(registry->FindStruct(name) != nullptr);
			}
			for (const std::string_view name : { "InputActionType", "TestIsolation", "TestMode", "TestPauseOnError" })
			{
				INFO(std::string(name));
				CHECK(registry->FindEnum(name) != nullptr);
			}

			const FieldInfo* actions = registry->FindStruct("InputSettings")->FindField("Actions");
			REQUIRE(actions != nullptr);
			CHECK(actions->GetKind() == FieldType::Map);
			CHECK(actions->GetType().GetElement()->GetStruct() == registry->FindStruct("InputAction"));
			CHECK(registry->FindStruct("TestSuite")->FindField("Parameters")->GetKind() == FieldType::Variant);
		}

		TEST_CASE("ProjectSettings: validators reject out-of-range settings")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const StructInfo* type = registry->FindStruct<ProjectSettings>();
			REQUIRE(type != nullptr);

			const auto validate = [&](ProjectSettings settings)
			{
				ResolveContext resolve;
				resolve.Registry = registry.get();
				ValidationContext context;
				type->Validate(&settings, resolve, context);
				return context.HasErrors();
			};

			CHECK_FALSE(validate(ProjectSettings{}));

			ProjectSettings fixedHz;
			fixedHz.Simulation.FixedHz = 0;
			CHECK(validate(fixedHz));
			fixedHz.Simulation.FixedHz = 100001;
			CHECK(validate(fixedHz));

			ProjectSettings budget;
			budget.Scripting.CallbackBudgetMs = 9;
			CHECK(validate(budget));

			ProjectSettings layers;
			layers.Physics.Collisions.push_back({ "Default", "Missing" });
			CHECK(validate(layers));

			ProjectSettings version;
			version.Export.Version = "1.0";
			CHECK(validate(version));

			ProjectSettings shadow;
			shadow.Rendering.ShadowMapSize = 3000;
			CHECK(validate(shadow));
		}

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3H, correction 9): Export.Version takes
		// the exporter's rule (Core/VersionText.h's ParseVersionTriple) at load and at project.setSettings, so a project the
		// editor opens always exports and Application.GetGameVersion always reads three parts.
		TEST_CASE("ProjectSettings: Export.Version takes the exporter's rule")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			ExportSettings settings;
			for (const std::string_view version : { "0.0.0", "1.0.0", "0.3.14", "65535.65535.65535" })
			{
				CAPTURE(std::string(version));
				settings.Version = std::string(version);
				CHECK(ValidationErrorPointers(*registry, settings).empty());
			}
			// What the exporter always refused and the project's digit runs accepted before M71.
			for (const std::string_view version : { "01.0.0", "1.00.0", "1.0.00", "1.0.65536", "99999.0.0", "000.1.2" })
			{
				CAPTURE(std::string(version));
				settings.Version = std::string(version);
				CHECK(ValidationErrorPointers(*registry, settings) == std::vector<std::string>{ "/Version" });
			}

			// The .eproj loader refuses it at its pointer.
			ProjectLoadReport report;
			const Result<ProjectSettings> rejected = ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1, "Export": { "Version": "1.0.65536" } })",
				*registry, ProjectLoadOptions{}, report);
			REQUIRE_FALSE(rejected.has_value());
			CHECK(rejected.error().GetCode() == ErrorCode::Validation);
			CHECK(rejected.error().GetLocation().JsonPointer == "/Export/Version");
			const Result<ProjectSettings> loaded = ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1, "Export": { "Version": "0.3.0" } })",
				*registry, ProjectLoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK(loaded->Export.Version == "0.3.0");
		}

		// The M15 review's M02: one host-independent rule for Export.Company, reported at /Export/Company by the settings
		// validation (project.setSettings, the .eproj loader) instead of by one OS's resource writer after cooking.
		TEST_CASE("ProjectSettings: Export.Company is valid UTF-8 without control characters, U+FFFE or U+FFFF and at most MaxCompanyBytes bytes")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			ExportSettings settings;
			// U+FFFD, the noncharacters U+FDD0 and U+1FFFE and U+10FFFF are XML 1.0 characters, so Info.plist carries them.
			for (const std::string& company : { std::string(), std::string("Fixture Studio"), std::string("Soci\xC3\xA9t\xC3\xA9 \xE2\x9C\x93 \xF0\x9F\x8E\xAE"),
					 std::string("Acme \xEF\xBF\xBD \xEF\xB7\x90 \xF0\x9F\xBF\xBE \xF4\x8F\xBF\xBF"), std::string(ExportSettings::MaxCompanyBytes, 'a') })
			{
				CAPTURE(company.size());
				settings.Company = company;
				CHECK(ValidationErrorPointers(*registry, settings).empty());
				CHECK_FALSE(FindExportCompanyProblem(company).has_value());
			}
			// The M15 fix review's C7: U+FFFE and U+FFFF, which XML 1.0 excludes, are refused like the control characters.
			for (const std::string& company : { std::string("Acme\tGames"), std::string("Acme\nGames"), std::string("Acme\0Games", 10), std::string("Acme\x7FGames"),
					 std::string("Acme\x1F"), std::string("Acme \xC3\x28"), std::string("\xED\xA0\x80"), std::string("Acme \xEF\xBF\xBE"),
					 std::string("\xEF\xBF\xBF Games"), std::string(ExportSettings::MaxCompanyBytes + 1, 'a') })
			{
				CAPTURE(company.size());
				settings.Company = company;
				CHECK(ValidationErrorPointers(*registry, settings) == std::vector<std::string>{ "/Company" });
				CHECK(FindExportCompanyProblem(company).has_value());
			}
			CHECK(FindExportCompanyProblem("Acme\tGames").value_or("").contains("U+0009 at byte 4"));
			CHECK(FindExportCompanyProblem("Acme \xEF\xBF\xBE").value_or("").contains("U+FFFE at byte 5"));
			CHECK(FindExportCompanyProblem("\xEF\xBF\xBF Games").value_or("").contains("U+FFFF at byte 0"));
			CHECK(FindExportTextProblem("Caf\xC3\xA9\x01").value_or("").contains("U+0001 at byte 5"));
			CHECK_FALSE(FindExportTextProblem("\xEF\xBF\xBD").has_value());

			// A project file that holds such a Company does not load, and the error names the setting.
			ProjectSettings project;
			Result<Json> document = ProjectSerializer::ToJson(project, *registry);
			REQUIRE(document.has_value());
			(*document)["Export"]["Company"] = "Acme\tGames";
			ProjectLoadReport report;
			const Result<ProjectSettings> loaded = ProjectSerializer::FromJson(*document, *registry, {}, report);
			REQUIRE_FALSE(loaded.has_value());
			CHECK(loaded.error().GetCode() == ErrorCode::Validation);
			CHECK(loaded.error().ToString().contains("/Export/Company"));
		}

		// M22 (Docs/Decisions/0033-m22-contract.md decision 11): Localization.Locale is empty or a string table's locale tag,
		// refused with a Validation error located at /Localization/Locale otherwise.
		TEST_CASE("ProjectSettings: Localization.Locale is empty or a locale tag, located at /Localization/Locale")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const StructInfo* type = registry->FindStruct<ProjectSettings>();
			REQUIRE(type != nullptr);
			const auto issues = [&](std::string locale)
			{
				ProjectSettings settings;
				settings.Localization.Locale = std::move(locale);
				ResolveContext resolve;
				resolve.Registry = registry.get();
				ValidationContext context;
				type->Validate(&settings, resolve, context);
				std::vector<std::string> pointers;
				for (const ValidationIssue& issue : context.GetIssues())
					pointers.push_back(issue.JsonPointer);
				return pointers;
			};
			// Project cannot include Asset, so the rule is written twice: a non-empty locale passes exactly when a string table
			// accepts it as a locale tag.
			const auto tableAccepts = [](std::string_view locale)
			{
				StringTableData table;
				table.Locales = { std::string(locale) };
				return ValidateStringTable(table).has_value();
			};
			for (const std::string_view valid : { "", "fr", "pt-BR", "zh-Hant-TW", "x", "abcdefghijklmnopqrstuvwxyz012345678" })
			{
				CAPTURE(valid);
				CHECK(issues(std::string(valid)).empty());
				CHECK((valid.empty() || tableAccepts(valid)));
				// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 1): the rule a session's locale follows, public in Asset.
				CHECK((valid.empty() || IsLocaleTag(valid)));
			}
			for (const std::string_view invalid : { "-fr", "1en", "fr_CA", "f r", "pt-BR\n", "abcdefghijklmnopqrstuvwxyz0123456789" })
			{
				CAPTURE(invalid);
				CHECK(issues(std::string(invalid)) == std::vector<std::string>{ "/Localization/Locale" });
				CHECK_FALSE(tableAccepts(invalid));
				CHECK_FALSE(IsLocaleTag(invalid));
			}
		}

		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 6): a suite's Locale is empty (the run's locale, else the
		// project's) or a tag, refused with a Validation error located at /Testing/Suites/<i>/Locale otherwise.
		TEST_CASE("ProjectSettings: a suite's Locale is empty or a locale tag, located at /Testing/Suites/<i>/Locale")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const StructInfo* type = registry->FindStruct<ProjectSettings>();
			REQUIRE(type != nullptr);
			const auto issues = [&](std::string locale)
			{
				ProjectSettings settings;
				TestSuiteSettings suite;
				suite.Script = "Assets/Tests/Strings.test.luau";
				settings.Testing.Suites = { suite, suite };
				settings.Testing.Suites[1].Locale = std::move(locale);
				ResolveContext resolve;
				resolve.Registry = registry.get();
				ValidationContext context;
				type->Validate(&settings, resolve, context);
				std::vector<std::string> pointers;
				for (const ValidationIssue& issue : context.GetIssues())
					pointers.push_back(issue.JsonPointer);
				return pointers;
			};
			for (const std::string_view valid : { "", "de", "ar", "pt-BR" })
			{
				CAPTURE(valid);
				CHECK(issues(std::string(valid)).empty());
			}
			for (const std::string_view invalid : { "de_DE", "-ar", "1de", "abcdefghijklmnopqrstuvwxyz0123456789" })
			{
				CAPTURE(invalid);
				CHECK(issues(std::string(invalid)) == std::vector<std::string>{ "/Testing/Suites/1/Locale" });
			}
		}

		// M22 C22.2 (Docs/Decisions/0033-m22-contract.md decision 30): the Ui section, registered right after Localization
		// (ADR 0028's phase-2 ledger appends M21's sections after M22's or before them, in landing order, so only the relative
		// order is checked); each binding list holds at most 16 unique, non-empty names, located at /Ui/<list>/<index> (the
		// names themselves are checked against the key and gamepad tables when a play session starts, as an action's bindings
		// are).
		TEST_CASE("ProjectSettings: the Ui section's binding lists hold at most 16 unique names, located at /Ui")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const StructInfo* type = registry->FindStruct<ProjectSettings>();
			REQUIRE(type != nullptr);
			REQUIRE(registry->FindStruct("UiSettings") != nullptr);
			REQUIRE(type->FindField("Ui") != nullptr);
			const std::span<const Scope<FieldInfo>> fields = type->GetFields();
			const auto localization = std::ranges::find_if(fields, [](const Scope<FieldInfo>& field)
			{
				return field->GetName() == "Localization";
			});
			REQUIRE(localization != fields.end());
			REQUIRE(std::next(localization) != fields.end());
			CHECK((*std::next(localization))->GetName() == "Ui");
			const auto issues = [&](const UiSettings& ui)
			{
				ProjectSettings settings;
				settings.Ui = ui;
				ResolveContext resolve;
				resolve.Registry = registry.get();
				ValidationContext context;
				type->Validate(&settings, resolve, context);
				std::vector<std::string> pointers;
				for (const ValidationIssue& issue : context.GetIssues())
					pointers.push_back(issue.JsonPointer);
				return pointers;
			};
			CHECK(issues(UiSettings{}).empty());
			CHECK(issues(UiSettings{ .Submit = { "Key.Enter", "Key.Enter" } }) == std::vector<std::string>{ "/Ui/Submit/1" });
			CHECK(issues(UiSettings{ .Cancel = { "" } }) == std::vector<std::string>{ "/Ui/Cancel/0" });
			UiSettings many;
			many.Next.clear();
			for (int key = 0; key < 17; ++key)
				many.Next.push_back(std::format("Key.F{}", key + 1));
			CHECK(issues(many) == std::vector<std::string>{ "/Ui/Next" });
			many.Next.pop_back();
			CHECK(issues(many).empty());
		}

		TEST_CASE("ProjectSettings: physics layers are 1 to 16 unique names starting with Default, and collisions pair declared layers")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const std::vector<std::string> errors = ValidationErrorPointers(*registry, PhysicsSettings{});
			CHECK(errors.empty());

			const auto pointersOf = [&](const PhysicsSettings& physics)
			{
				return ValidationErrorPointers(*registry, physics);
			};

			PhysicsSettings noLayers;
			noLayers.Layers.clear();
			noLayers.Collisions.clear();
			CHECK(pointersOf(noLayers) == std::vector<std::string>{ "/Layers" });

			PhysicsSettings wrongFirst;
			wrongFirst.Layers = { "Ball", "Default" };
			wrongFirst.Collisions.clear();
			CHECK(pointersOf(wrongFirst) == std::vector<std::string>{ "/Layers/0" });

			PhysicsSettings duplicate;
			duplicate.Layers = { "Default", "Ball", "", "Ball" };
			duplicate.Collisions.clear();
			CHECK(pointersOf(duplicate) == std::vector<std::string>{ "/Layers/2", "/Layers/3" });

			// The physics module's limit (Architecture §9.2; ADR 0014 decision 4): 16 layers are accepted, 17 are not.
			static_assert(MaxPhysicsLayers == 16, "the settings validator and the physics layer table share one layer limit");
			PhysicsSettings full;
			full.Layers.clear();
			full.Collisions.clear();
			full.Layers.push_back("Default");
			for (uint32_t layer = 1; layer < MaxPhysicsLayers; ++layer)
				full.Layers.push_back(std::format("Layer{}", layer));
			CHECK(pointersOf(full).empty());

			PhysicsSettings tooMany = full;
			tooMany.Layers.push_back("OneTooMany");
			CHECK(pointersOf(tooMany) == std::vector<std::string>{ "/Layers" });

			PhysicsSettings collisions;
			collisions.Layers = { "Default", "Ball" };
			collisions.Collisions = { { "Default", "Ball" }, { "Ball" }, { "Ball", "Track" } };
			CHECK(pointersOf(collisions) == std::vector<std::string>{ "/Collisions/1", "/Collisions/2/1" });
		}

		// M21 (Docs/Decisions/0032-m21-contract.md decision 4): the sorting layers follow the physics layers' rules, with
		// SortingLayersSettings::MaxSortingLayers names.
		TEST_CASE("ProjectSettings: sorting layers are 1 to 32 unique non-empty names starting with Default")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const auto pointersOf = [&registry](std::vector<std::string> layers)
			{
				return ValidationErrorPointers(*registry, SortingLayersSettings{ .Layers = std::move(layers) });
			};
			CHECK(ValidationErrorPointers(*registry, SortingLayersSettings{}).empty());
			CHECK(pointersOf({ "Default", "Background", "Foreground" }).empty());
			CHECK(pointersOf({}) == std::vector<std::string>{ "/Layers" });
			CHECK(pointersOf({ "Background", "Default" }) == std::vector<std::string>{ "/Layers/0" });
			CHECK(pointersOf({ "Default", "Sky", "", "Sky" }) == std::vector<std::string>{ "/Layers/2", "/Layers/3" });

			static_assert(SortingLayersSettings::MaxSortingLayers == 32);
			std::vector<std::string> full = { "Default" };
			for (uint32_t layer = 1; layer < SortingLayersSettings::MaxSortingLayers; ++layer)
				full.push_back(std::format("Layer{}", layer));
			CHECK(pointersOf(full).empty());
			full.push_back("OneTooMany");
			CHECK(pointersOf(full) == std::vector<std::string>{ "/Layers" });

			// The section is registered after Testing, so a project without it (every .eproj before M21's upgrade) loads with
			// the default list, and the 2D world's section with its default gravity.
			ProjectLoadReport report;
			const Result<ProjectSettings> older = ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1 })", *registry, ProjectLoadOptions{}, report);
			REQUIRE_MESSAGE(older.has_value(), older.error().ToString());
			CHECK(older->SortingLayers.Layers == std::vector<std::string>{ "Default" });
			CHECK(older->Physics2D.Gravity == glm::vec2(0.0f, -9.81f));
			const Result<ProjectSettings> loaded =
				ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1, "SortingLayers": { "Layers": ["Default", "Sky"] } })", *registry,
					ProjectLoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK(loaded->SortingLayers.Layers == std::vector<std::string>{ "Default", "Sky" });
			const Result<ProjectSettings> rejected =
				ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1, "SortingLayers": { "Layers": ["Sky"] } })", *registry,
					ProjectLoadOptions{}, report);
			REQUIRE_FALSE(rejected.has_value());
			CHECK(rejected.error().GetLocation().JsonPointer == "/SortingLayers/Layers/0");
		}

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3B; the W52.1 review's finding 5): the render
		// layers follow the sorting layers' rules, with RenderLayersSettings::MaxRenderLayers names.
		TEST_CASE("ProjectSettings: render layers are 1 to 32 unique non-empty names starting with Default")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const auto pointersOf = [&registry](std::vector<std::string> layers)
			{
				return ValidationErrorPointers(*registry, RenderLayersSettings{ .Layers = std::move(layers) });
			};
			CHECK(ValidationErrorPointers(*registry, RenderLayersSettings{}).empty());
			CHECK(pointersOf({ "Default", "Minimap", "Monitor" }).empty());
			CHECK(pointersOf({}) == std::vector<std::string>{ "/Layers" });
			CHECK(pointersOf({ "Minimap", "Default" }) == std::vector<std::string>{ "/Layers/0" });
			CHECK(pointersOf({ "Default", "Map", "", "Map" }) == std::vector<std::string>{ "/Layers/2", "/Layers/3" });

			static_assert(RenderLayersSettings::MaxRenderLayers == 32);
			std::vector<std::string> full = { "Default" };
			for (uint32_t layer = 1; layer < RenderLayersSettings::MaxRenderLayers; ++layer)
				full.push_back(std::format("Layer{}", layer));
			CHECK(pointersOf(full).empty());
			full.push_back("OneTooMany");
			CHECK(pointersOf(full) == std::vector<std::string>{ "/Layers" });

			// The section is registered after Ui, so a project without it (every .eproj before M52's upgrade) loads with the
			// default list.
			ProjectLoadReport report;
			const Result<ProjectSettings> older = ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1 })", *registry, ProjectLoadOptions{}, report);
			REQUIRE_MESSAGE(older.has_value(), older.error().ToString());
			CHECK(older->RenderLayers.Layers == std::vector<std::string>{ "Default" });
			const Result<ProjectSettings> loaded =
				ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1, "RenderLayers": { "Layers": ["Default", "Minimap"] } })", *registry,
					ProjectLoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK(loaded->RenderLayers.Layers == std::vector<std::string>{ "Default", "Minimap" });
			const Result<ProjectSettings> rejected =
				ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1, "RenderLayers": { "Layers": ["Minimap"] } })", *registry,
					ProjectLoadOptions{}, report);
			REQUIRE_FALSE(rejected.has_value());
			CHECK(rejected.error().GetLocation().JsonPointer == "/RenderLayers/Layers/0");
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3E).
		TEST_CASE("ProjectSettings: the Audio section defaults to occlusion off and refuses out-of-range values")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			for (const std::string_view name : { "AudioSettings", "AudioOcclusionSettings", "AudioMaterialSettings" })
			{
				INFO(std::string(name));
				CHECK(registry->FindStruct(name) != nullptr);
			}
			// The defaults: occlusion off, every layer, the default material, the outdoor floor and the search's bounds.
			const AudioOcclusionSettings defaults;
			CHECK_FALSE(defaults.Enabled);
			CHECK(defaults.Layers.empty());
			CHECK(defaults.Default.Transmission == 0.25f);
			CHECK(defaults.Default.LowPass == 1200.0f);
			CHECK(defaults.LayerMaterials.empty());
			CHECK(defaults.Diffraction.Transmission == 0.35f);
			CHECK(defaults.Diffraction.LowPass == 2500.0f);
			CHECK(defaults.MaxDistance == 100.0f);
			CHECK(defaults.MaxPortals == 4);
			// The bounds Project cannot include agree with the audio engine's and the physics'.
			static_assert(AudioOcclusionSettings::MaxLayers == MaxPhysicsLayers);
			const FieldMeta& cutoff = registry->FindStruct("AudioMaterialSettings")->FindField("LowPass")->GetMeta();
			CHECK(cutoff.Max == static_cast<double>(MaxAudioFilterHz));

			const auto pointersOf = [&registry](AudioOcclusionSettings occlusion)
			{
				return ValidationErrorPointers(*registry, AudioSettings{ .Occlusion = std::move(occlusion) });
			};
			CHECK(pointersOf(defaults).empty());
			AudioOcclusionSettings edges;
			edges.Default = { .Transmission = 0.0f, .LowPass = 0.0f };
			edges.Diffraction = { .Transmission = 1.0f, .LowPass = 10.0f };
			edges.MaxDistance = 2000.0f;
			edges.MaxPortals = 8;
			edges.LayerMaterials["Stone"] = { .Transmission = 1.0f, .LowPass = 20000.0f };
			CHECK(pointersOf(edges).empty());

			// A material's cutoff below the floor and its level out of range, in each place a material stands (a struct's own
			// rule runs once its fields are in range, so each object holds one kind of error).
			AudioOcclusionSettings low;
			low.Default.LowPass = 5.0f;
			low.Diffraction.Transmission = 1.5f;
			CHECK(pointersOf(low) == std::vector<std::string>{ "/Occlusion/Default/LowPass", "/Occlusion/Diffraction/Transmission" });
			AudioOcclusionSettings layerLevel;
			layerLevel.LayerMaterials["Stone"] = { .Transmission = -0.5f, .LowPass = 800.0f };
			CHECK(pointersOf(layerLevel) == std::vector<std::string>{ "/Occlusion/LayerMaterials/Stone/Transmission" });
			AudioOcclusionSettings layerCutoff;
			layerCutoff.LayerMaterials["Stone"] = { .Transmission = 0.5f, .LowPass = 9.0f };
			CHECK(pointersOf(layerCutoff) == std::vector<std::string>{ "/Occlusion/LayerMaterials/Stone/LowPass" });
			// The W72.2 review's finding 8: the floor is the audio engine's own, MinAudioFilterHz.
			AudioOcclusionSettings atFloor;
			atFloor.Default.LowPass = MinAudioFilterHz;
			CHECK(pointersOf(atFloor).empty());
			AudioOcclusionSettings belowFloor;
			belowFloor.Default.LowPass = std::nextafter(MinAudioFilterHz, 0.0f);
			CHECK(pointersOf(belowFloor) == std::vector<std::string>{ "/Occlusion/Default/LowPass" });
			for (const float distance : { 0.5f, 2001.0f })
			{
				AudioOcclusionSettings far;
				far.MaxDistance = distance;
				CHECK(pointersOf(far) == std::vector<std::string>{ "/Occlusion/MaxDistance" });
			}
			for (const uint32_t portals : { 0u, 9u })
			{
				AudioOcclusionSettings hops;
				hops.MaxPortals = portals;
				CHECK(pointersOf(hops) == std::vector<std::string>{ "/Occlusion/MaxPortals" });
			}
			AudioOcclusionSettings named;
			named.Layers = { "Walls", "", "Walls" };
			named.LayerMaterials[""] = {};
			CHECK(pointersOf(named) == std::vector<std::string>{ "/Occlusion/LayerMaterials/", "/Occlusion/Layers/1", "/Occlusion/Layers/2" });
			AudioOcclusionSettings many;
			for (uint32_t layer = 0; layer <= AudioOcclusionSettings::MaxLayers; ++layer)
			{
				many.Layers.push_back(std::format("Layer{}", layer));
				many.LayerMaterials[std::format("Layer{}", layer)] = {};
			}
			CHECK(pointersOf(many) == std::vector<std::string>{ "/Occlusion/LayerMaterials", "/Occlusion/Layers" });

			// The Generate hooks keep the unique non-empty names, at most MaxLayers of each, and turn a cutoff below the floor off.
			Random random(5);
			registry->FindStruct<AudioOcclusionSettings>()->Generate(&named, random);
			CHECK(named.Layers == std::vector<std::string>{ "Walls" });
			CHECK(named.LayerMaterials.empty());
			registry->FindStruct<AudioOcclusionSettings>()->Generate(&many, random);
			CHECK(many.Layers.size() == AudioOcclusionSettings::MaxLayers);
			CHECK(many.LayerMaterials.size() == AudioOcclusionSettings::MaxLayers);
			AudioMaterialSettings material{ .Transmission = 0.5f, .LowPass = 5.0f };
			registry->FindStruct<AudioMaterialSettings>()->Generate(&material, random);
			CHECK(material.LowPass == 0.0f);

			// A project without the section loads its defaults (every .eproj before M72's upgrade); a value out of range is
			// refused at its pointer.
			ProjectLoadReport report;
			const Result<ProjectSettings> older = ProjectSerializer::LoadFromString(R"({ "Format": "Project", "Version": 1 })", *registry, ProjectLoadOptions{}, report);
			REQUIRE_MESSAGE(older.has_value(), older.error().ToString());
			CHECK_FALSE(older->Audio.Occlusion.Enabled);
			CHECK(older->Audio.Occlusion.MaxPortals == 4);
			const Result<ProjectSettings> rejected = ProjectSerializer::LoadFromString(
				R"({ "Format": "Project", "Version": 1, "Audio": { "Occlusion": { "MaxPortals": 9 } } })", *registry, ProjectLoadOptions{}, report);
			REQUIRE_FALSE(rejected.has_value());
			CHECK(rejected.error().GetLocation().JsonPointer == "/Audio/Occlusion/MaxPortals");
		}

		TEST_CASE("ProjectSettings: each physics gravity component is at most MaxPhysicsGravity in magnitude")
		{
			// The physics world refuses a stronger gravity (ADR 0014 decision 34); the settings stop it at every write.
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			PhysicsSettings strongest;
			strongest.Gravity = glm::vec3(MaxPhysicsGravity, -MaxPhysicsGravity, 0.0f);
			CHECK(ValidationErrorPointers(*registry, strongest).empty());
			PhysicsSettings tooStrong;
			tooStrong.Gravity = glm::vec3(0.0f, -1.0e37f, 0.0f);
			const std::vector<std::string> pointers = ValidationErrorPointers(*registry, tooStrong);
			REQUIRE(pointers.size() == 1);
			CHECK(pointers[0].starts_with("/Gravity"));
		}

		TEST_CASE("ProjectSettings: each Physics2D gravity component is at most MaxPhysicsGravity in magnitude")
		{
			// The 2D world refuses a stronger gravity as the 3D one does (Physics2DSystem::Create); the settings stop it at every
			// write (Docs/Decisions/0032-m21-contract.md decision 9, Architecture §9.9).
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			CHECK(ValidationErrorPointers(*registry, Physics2DSettings{}).empty());
			Physics2DSettings strongest;
			strongest.Gravity = glm::vec2(MaxPhysicsGravity, -MaxPhysicsGravity);
			CHECK(ValidationErrorPointers(*registry, strongest).empty());
			Physics2DSettings tooStrong;
			tooStrong.Gravity = glm::vec2(0.0f, -1.0e37f);
			const std::vector<std::string> pointers = ValidationErrorPointers(*registry, tooStrong);
			REQUIRE(pointers.size() == 1);
			CHECK(pointers[0].starts_with("/Gravity"));
		}

		TEST_CASE("ProjectSettings: test suites need non-negative frame deltas with one positive, unique modes, object parameters and a budget of 0 or at least 10")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			CHECK(ValidationErrorPointers(*registry, TestSuiteSettings{}).empty());

			TestSuiteSettings suite;
			suite.Clock = { 0.016f, 0.0f, -1.0f };
			suite.Modes = { TestSuiteSettings::Mode::Editor, TestSuiteSettings::Mode::Editor };
			suite.Parameters = VariantValue(Json::array({ 1, 2 }));
			CHECK(ValidationErrorPointers(*registry, suite) == std::vector<std::string>{ "/Clock/2", "/Modes/1", "/Parameters" });

			// A zero frame is valid (the §15.5 Timing clock ends with one); a clock of zero frames only never steps.
			TestSuiteSettings zeros;
			zeros.Clock = { 0.0f, 0.0f };
			CHECK(ValidationErrorPointers(*registry, zeros) == std::vector<std::string>{ "/Clock" });
			zeros.Clock = { 0.0f, 0.004f, 0.0f };
			CHECK(ValidationErrorPointers(*registry, zeros).empty());

			// A suite's own rules run only once its fields, the nested Overrides struct included, are valid (type-level
			// validators assume valid fields), so an invalid budget is reported alone.
			suite.Overrides.CallbackBudgetMs = 9;
			CHECK(ValidationErrorPointers(*registry, suite) == std::vector<std::string>{ "/Overrides/CallbackBudgetMs" });

			TestSuiteSettings noModes;
			noModes.Modes.clear();
			noModes.Parameters = VariantValue(Json::object());
			noModes.Overrides.CallbackBudgetMs = 10;
			CHECK(ValidationErrorPointers(*registry, noModes) == std::vector<std::string>{ "/Modes" });

			InputSettings input;
			input.Actions[""] = InputActionSettings{};
			CHECK(ValidationErrorPointers(*registry, input) == std::vector<std::string>{ "/Actions/" });

			ExportSettings exportSettings;
			for (const std::string_view version : { "1.0.0", "10.20.300" })
			{
				exportSettings.Version = std::string(version);
				CHECK(ValidationErrorPointers(*registry, exportSettings).empty());
			}
			for (const std::string_view version : { "", "1", "1.0", "1.0.0.0", "1..0", "a.b.c", "1.0.0-beta", ".1.0" })
			{
				INFO(std::string(version));
				exportSettings.Version = std::string(version);
				CHECK(ValidationErrorPointers(*registry, exportSettings) == std::vector<std::string>{ "/Version" });
			}
		}

		TEST_CASE("ProjectSettings: the Generate hooks turn randomized settings into valid ones")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Random random(0x5e77);

			PhysicsSettings physics;
			physics.Layers = { "", "Ball", "Ball", "Track" };
			physics.Collisions = { { "Nope" }, { "A", "B", "C" } };
			registry->FindStruct<PhysicsSettings>()->Generate(&physics, random);
			CHECK(ValidationErrorPointers(*registry, physics).empty());
			CHECK(physics.Layers == std::vector<std::string>{ "Default", "Ball", "Track" });
			CHECK(physics.Collisions.size() == 2);

			InputSettings input;
			input.Actions[""] = InputActionSettings{};
			input.Actions["Jump"] = InputActionSettings{};
			registry->FindStruct<InputSettings>()->Generate(&input, random);
			CHECK(ValidationErrorPointers(*registry, input).empty());
			CHECK(input.Actions.contains("Jump"));

			RenderingSettings rendering;
			rendering.ShadowMapSize = 3000;
			registry->FindStruct<RenderingSettings>()->Generate(&rendering, random);
			CHECK(ValidationErrorPointers(*registry, rendering).empty());

			ExportSettings exportSettings;
			exportSettings.Version = "not a version";
			exportSettings.Company = "Acme\tGames";
			registry->FindStruct<ExportSettings>()->Generate(&exportSettings, random);
			CHECK(ValidationErrorPointers(*registry, exportSettings).empty());

			TestSuiteSettings suite;
			suite.Clock = { 0.0f, 0.5f };
			suite.Modes = { TestSuiteSettings::Mode::Dist, TestSuiteSettings::Mode::Dist };
			suite.Parameters = VariantValue(Json(3));
			suite.Overrides.CallbackBudgetMs = 5;
			registry->FindStruct<TestSuiteOverrides>()->Generate(&suite.Overrides, random);
			registry->FindStruct<TestSuiteSettings>()->Generate(&suite, random);
			CHECK(ValidationErrorPointers(*registry, suite).empty());
			CHECK(suite.Clock == std::vector<float>{ 0.0f, 0.5f });
			CHECK(suite.Modes == std::vector<TestSuiteSettings::Mode>{ TestSuiteSettings::Mode::Dist });

			TestSuiteSettings stalled;
			stalled.Clock = { 0.0f, -2.0f };
			registry->FindStruct<TestSuiteSettings>()->Generate(&stalled, random);
			CHECK(ValidationErrorPointers(*registry, stalled).empty());
			CHECK(stalled.Clock[0] == 0.0f);
			CHECK(stalled.Clock[1] > 0.0f);
			stalled.Clock = { 0.0f, 0.0f };
			registry->FindStruct<TestSuiteSettings>()->Generate(&stalled, random);
			CHECK(ValidationErrorPointers(*registry, stalled).empty());
			CHECK(stalled.Clock[0] > 0.0f);
			CHECK(stalled.Clock[1] == 0.0f);

			TestSuiteSettings noModes;
			noModes.Modes.clear();
			registry->FindStruct<TestSuiteSettings>()->Generate(&noModes, random);
			CHECK(noModes.Modes.size() == 1);
		}
	}

}
