#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Project/ProjectManager.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SubSceneValidation.h"
#include "Support/EditorTestFixture.h"
#include "Support/TestData.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <format>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The sub-scene codes of project.validate (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3I;
// Scene/SubSceneValidation.h), in a file of their own: ProjectValidatorTests.cpp is at MSVC's section limit.

namespace Engine {

	// Every diagnostic as "<file> <code> <entity> <component>.<field>: <message>", for failure messages.
	static std::string DescribeSubSceneDiagnostics(const ValidationReport& report)
	{
		std::string text;
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
			text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
		return text;
	}

	TEST_SUITE("EditorCore")
	{
		// M50 (Scene/SubSceneValidation.h, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3I): an anchor without a
		// scene, a Distance anchor without a Source and one whose Proxy is its parent are reported once each, on their fields; an
		// anchor that can load is not.
		TEST_CASE("ProjectValidator: SUBSCENE_INVALID reports an anchor that can never load")
		{
			Test::EditorTestFixture fixture("ValidatorSubScenes");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Anchors");
				Scene& scene = editor.GetScene();
				const Entity boat = scene.CreateEntity("Boat");
				SubSceneComponent loads{};
				loads.Scene.SetHandle(AssetHandle(0x51));
				loads.Mode = SubSceneMode::Distance;
				loads.Source = boat.GetUUID();
				scene.CreateEntity("Loads").AddComponent<SubSceneComponent>(loads);
				scene.CreateEntity("NoScene").AddComponent<SubSceneComponent>();
				SubSceneComponent noSource = loads;
				noSource.Source = UUID();
				scene.CreateEntity("NoSource").AddComponent<SubSceneComponent>(noSource);
				const Entity group = scene.CreateEntity("Group");
				SubSceneComponent hidden{};
				hidden.Scene.SetHandle(AssetHandle(0x51));
				hidden.Proxy = group.GetUUID();
				scene.CreateEntity("Hidden", group).AddComponent<SubSceneComponent>(hidden);
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeSubSceneDiagnostics(*report));
			std::set<std::pair<std::string, std::string>> found;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != SubSceneInvalidCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK(diagnostic.Component == "SubScene");
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(found.emplace(diagnostic.Entity, diagnostic.Field).second);
			}
			const auto id = [&editor](std::string_view path)
			{
				return editor.GetScene().FindEntityByPath(path).GetUUID().ToString();
			};
			CHECK(found
				== std::set<std::pair<std::string, std::string>>{ { id("/NoScene"), "Scene" }, { id("/NoSource"), "Source" }, { id("/Group/Hidden"), "Proxy" } });
		}

		// The validation fixture of SUBSCENE_SETTINGS_IGNORED (a world whose anchor names Assets/Scenes/Island.scene) copied with
		// `island` as the island's file, opened in a fresh editor and validated with the project scope: its diagnostics.
		static std::vector<ProjectDiagnostic> ValidateSubSceneProject(std::string_view island)
		{
			Test::EditorTestFixture fixture("ValidatorSubSceneIslands");
			const std::filesystem::path project = fixture.GetDirectory().GetPath() / "Project";
			std::error_code error;
			std::filesystem::copy(Test::GetTestDataPath("Validation/SUBSCENE_SETTINGS_IGNORED/Project"), project, std::filesystem::copy_options::recursive, error);
			REQUIRE_MESSAGE(!error, error.message());
			REQUIRE(FileSystem::WriteFileAtomic(project / "Assets" / "Scenes" / "Island.scene", std::as_bytes(std::span(island.data(), island.size()))).has_value());
			EditorContext& editor = fixture.GetEditor();
			auto opened = ProjectManager::OpenProject(project / "Validation.eproj", {}, editor.GetTypeRegistry());
			REQUIRE_MESSAGE(opened.has_value(), opened.error().ToString());
			REQUIRE(editor.OpenProject(std::move(*opened)).has_value());
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			return report->Diagnostics;
		}

		// An island that holds a SubScene is SUBSCENE_NESTED (an Error) on that entity in the island's file; so is a world named by
		// a SubScene, here the island's own, on the world's anchor.
		TEST_CASE("ProjectValidator: SUBSCENE_NESTED reports a sub-scene that holds a SubScene")
		{
			const std::vector<ProjectDiagnostic> diagnostics = ValidateSubSceneProject(R"({
	"Format": "Scene",
	"Version": 1,
	"Name": "Island",
	"Seed": 0,
	"ComponentVersions": {
		"SubScene": 1
	},
	"Entities": [
		{
			"ID": "e000000000000201",
			"Name": "Inner",
			"Parent": null,
			"Active": true,
			"Tags": [],
			"Components": {
				"SubScene": {
					"Scene": "5ca1e00000000001"
				}
			}
		}
	]
}
)");
			std::set<std::pair<std::string, std::string>> sites;
			for (const ProjectDiagnostic& diagnostic : diagnostics)
			{
				if (diagnostic.Code != SubSceneNestedCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Error);
				CHECK(diagnostic.Component == "SubScene");
				sites.emplace(diagnostic.File, diagnostic.Entity);
			}
			// The island's inner anchor (the island named from Main.scene), and Main.scene's anchor (Main.scene named from the
			// island's anchor).
			CHECK(sites
				== std::set<std::pair<std::string, std::string>>{ { "Assets/Scenes/Island.scene", "e000000000000201" }, { "Assets/Scenes/Main.scene", "e000000000000042" } });
		}

		// Each setting an island leaves to its world is one finding on its component, in the island's file: the left-out
		// Environment and Fog, and the demoted primary Camera and AudioListener (on Primary); a Rectangle Water is kept.
		TEST_CASE("ProjectValidator: SUBSCENE_SETTINGS_IGNORED reports each setting an island leaves to its world")
		{
			const std::vector<ProjectDiagnostic> diagnostics = ValidateSubSceneProject(R"({
	"Format": "Scene",
	"Version": 1,
	"Name": "Island",
	"Seed": 0,
	"ComponentVersions": {
		"Camera": 1,
		"DirectionalLight": 1,
		"Environment": 1,
		"AudioListener": 1,
		"Fog": 1,
		"Water": 1
	},
	"Entities": [
		{
			"ID": "e000000000000201",
			"Name": "IslandCamera",
			"Parent": null,
			"Active": true,
			"Tags": [],
			"Components": {
				"Camera": {
					"Primary": true
				},
				"DirectionalLight": {},
				"Environment": {},
				"AudioListener": {
					"Primary": true
				},
				"Fog": {},
				"Water": {
					"Shape": "Rectangle"
				}
			}
		}
	]
}
)");
			std::set<std::pair<std::string, std::string>> findings;
			for (const ProjectDiagnostic& diagnostic : diagnostics)
			{
				if (diagnostic.Code != SubSceneSettingsIgnoredCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK(diagnostic.File == "Assets/Scenes/Island.scene");
				CHECK(diagnostic.Entity == "e000000000000201");
				CHECK(findings.emplace(diagnostic.Component, diagnostic.Field).second);
			}
			CHECK(findings
				== std::set<std::pair<std::string, std::string>>{ { "Camera", "Primary" }, { "Environment", "" }, { "AudioListener", "Primary" }, { "Fog", "" } });
		}
	}

}
