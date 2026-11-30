#include "TestsPCH.h"

#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Automation/RegisterMethods.h"
#include "EditorCore/Commands/CommandHistory.h"
#include "EditorCore/Commands/ProjectSettingsCommand.h"
#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Project/ProjectManager.h"
#include "EditorCore/Scripting/EditorScriptService.h"
#include "Engine/App/EngineContext.h"
#include "Engine/Asset/AssetMetadata.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/ScriptData.h"
#include "Engine/Asset/TilemapData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/AssetPipeline/Graph/GraphNodeLibrary.h"
#include "Engine/AssetPipeline/Importers/EnvironmentImporter.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/PointShadowMaps.h"
#include "Engine/Renderer/RenderPrepare.h"
#include "Engine/Renderer/SpotShadowAtlas.h"
#include "Engine/Scene/AnimationValidation.h"
#include "Engine/Scene/CameraTargetValidation.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/BoneAttachments.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/ComponentRegistration.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/PointLightComponent.h"
#include "Engine/Scene/Components/ReflectionProbeComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SpotLightComponent.h"
#include "Engine/Scene/Components/StaticComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/LoadReport.h"
#include "Engine/Scene/NavigationValidation.h"
#include "Engine/Scene/Physics2DValidation.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/PhysicsMassValidation.h"
#include "Engine/Scene/PhysicsSurfaceValidation.h"
#include "Engine/Scene/PhysicsVehicles.h"
#include "Engine/Scene/PlanarReflectionValidation.h"
#include "Engine/Scene/ProbeValidation.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SkyValidation.h"
#include "Engine/Scene/SpriteValidation.h"
#include "Engine/Scene/StaticScenery.h"
#include "Engine/Scene/TerrainValidation.h"
#include "Engine/Scene/WaterValidation.h"
#include "Engine/Scripting/ScriptAssetLoads.h"
#include "Support/AssetTestFixture.h"
#include "Support/AutomationTestClient.h"
#include "Support/EditorTestFixture.h"
#include "Support/ExpectLog.h"
#include "Support/ScriptOverrideProject.h"
#include "Support/TestData.h"
#include "Support/ValidatorTestTypes.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace Engine {

	static Json ParseValidatorJson(std::string_view text)
	{
		Result<Json> json = JsonReader::Parse(text);
		REQUIRE(json.has_value());
		return std::move(*json);
	}

	// Two primary cameras in the open scene, and a build scene that does not exist.
	static void MakeTwoProblems(EditorContext& editor)
	{
		{
			SceneEdit edit(editor, "Cameras");
			for (const std::string_view name : { "CameraA", "CameraB" })
			{
				const Entity camera = editor.GetScene().CreateEntity(name);
				const Json primary = ParseValidatorJson(R"({"Primary":true})");
				REQUIRE(ComponentAccess::AddComponent(camera, "Camera", &primary).has_value());
			}
			REQUIRE(edit.Commit().has_value());
		}
		Result<Scope<ProjectSettingsCommand>> settings = ProjectSettingsCommand::CreateFromPatch(editor,
			ParseValidatorJson(R"({"Export":{"BuildScenes":["Assets/Scenes/Main.scene","Assets/Scenes/Gone.scene"]}})"), "Build scenes");
		REQUIRE(settings.has_value());
		REQUIRE(editor.Execute(std::move(*settings)).has_value());
	}

	static const ProjectDiagnostic* FindDiagnostic(const ValidationReport& report, std::string_view code)
	{
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
		{
			if (diagnostic.Code == code)
				return &diagnostic;
		}
		return nullptr;
	}

	// The diagnostic of `code` reported for the project file `file`, or null.
	static const ProjectDiagnostic* FindFileDiagnostic(const ValidationReport& report, std::string_view file, std::string_view code)
	{
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
		{
			if (diagnostic.File == file && diagnostic.Code == code)
				return &diagnostic;
		}
		return nullptr;
	}

	// Every diagnostic as "<file> <code> <entity> <component>.<field>", for failure messages.
	static std::string DescribeDiagnostics(const ValidationReport& report)
	{
		std::string text;
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
			text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
		return text;
	}

	// Writes `text` to the project file `path` (project-relative).
	static void WriteValidatorFile(EditorContext& editor, std::string_view path, std::string_view text)
	{
		const Result<VfsPath> file = VfsPath::Create("project", path);
		REQUIRE(file.has_value());
		REQUIRE(editor.WriteProjectFile(*file, std::as_bytes(std::span(text.data(), text.size()))).has_value());
	}

	// The entity named `name` in a scene document, or null.
	static Json* FindDocumentEntity(Json& document, std::string_view name)
	{
		for (Json& entity : document["Entities"])
		{
			if (entity["Name"] == Json(name))
				return &entity;
		}
		return nullptr;
	}

	// The Camera component of the entity at `path` in the open scene.
	static Json GetCameraJson(EditorContext& editor, std::string_view path)
	{
		Result<Json> camera = ComponentAccess::GetComponentJson(editor.GetScene().FindEntityByPath(path), "Camera");
		REQUIRE_MESSAGE(camera.has_value(), camera.error().ToString());
		return std::move(*camera);
	}

	// Writes an empty scene at `path` (project-relative) and opens it as an additional open scene (EditorContext::AddScene,
	// M20); returns its id.
	static OpenSceneId AddValidatorOpenScene(EditorContext& editor, std::string_view path)
	{
		const Result<VfsPath> file = VfsPath::Create("project", path);
		REQUIRE(file.has_value());
		Scope<Scene> scene = editor.CreateScene(std::string(file->GetStem()));
		const Result<std::string> text = SceneSerializer::SaveToString(*scene);
		REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
		WriteValidatorFile(editor, path, *text);
		const Result<OpenSceneId> added = editor.AddScene(std::move(scene), *file);
		REQUIRE_MESSAGE(added.has_value(), added.error().ToString());
		return *added;
	}

	// One node of MakeValidatorGraph: its id, kind and input literals (a JSON object).
	struct ValidatorGraphNode
	{
		uint32_t Id = 0;
		std::string_view Kind{};
		std::string_view Values = "{}";
	};

	// One link of MakeValidatorGraph: (from node, output pin) to (to node, input pin).
	struct ValidatorGraphLink
	{
		uint32_t From = 0;
		std::string_view Output{};
		uint32_t To = 0;
		std::string_view Input{};
	};

	// The text of a .graph document named `name` without fields or variables (Docs/Decisions/0035-m24-contract.md decision 4):
	// `nodes` and `links`, each given in the canonical order.
	static std::string MakeValidatorGraph(std::string_view name, std::initializer_list<ValidatorGraphNode> nodes, std::initializer_list<ValidatorGraphLink> links)
	{
		std::string text = std::format(R"({{"Format": "Graph", "Version": 1, "Name": "{}", "Fields": [], "Variables": [], "Nodes": [)", name);
		std::string_view separator;
		for (const ValidatorGraphNode& node : nodes)
		{
			text += std::format(R"({}{{"Id": {}, "Kind": "{}", "Position": [0, 0], "Values": {}}})", separator, node.Id, node.Kind, node.Values);
			separator = ", ";
		}
		text += R"(], "Links": [)";
		separator = {};
		for (const ValidatorGraphLink& link : links)
		{
			text += std::format(R"({}{{"From": {{"Node": {}, "Pin": "{}"}}, "To": {{"Node": {}, "Pin": "{}"}}}})", separator, link.From, link.Output, link.To, link.Input);
			separator = ", ";
		}
		return text + "]}\n";
	}

	// Writes the graph `text` at `path` (project-relative), refreshes the assets so it is a registered Script asset of the Graph
	// importer, and returns its handle.
	static AssetHandle WriteValidatorGraph(EditorContext& editor, std::string_view path, std::string_view text)
	{
		WriteValidatorFile(editor, path, text);
		REQUIRE(editor.GetAssets().Refresh().has_value());
		const std::optional<AssetHandle> handle = editor.GetAssets().Resolve(path);
		REQUIRE(handle.has_value());
		REQUIRE(editor.GetAssets().GetAssetType(*handle) == AssetType::Script);
		return *handle;
	}

	// The diagnostics of `code` on the project file `file`, in report order.
	static std::vector<ProjectDiagnostic> FindFileDiagnostics(const ValidationReport& report, std::string_view file, std::string_view code)
	{
		std::vector<ProjectDiagnostic> found;
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
		{
			if (diagnostic.File == file && diagnostic.Code == code)
				found.push_back(diagnostic);
		}
		return found;
	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("ProjectValidator: script overrides and non-Behaviour assignments are diagnosed without changing stored values")
		{
			Test::EditorTestFixture fixture("ValidatorScriptFields");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			REQUIRE(editor.GetScriptService() != nullptr);
			const auto path = VfsPath::Create("project", "Assets/Fields.luau");
			const auto modulePath = VfsPath::Create("project", "Assets/Module.luau");
			REQUIRE(path);
			REQUIRE(modulePath);
			const auto script = editor.GetScriptService()->Write(*path,
				"return Script.Define(\"Fields\", {Fields = {Speed = Field.Number(3), Rows = Field.Array(Field.Number(2, {Min = 1}))}})");
			const auto module = editor.GetScriptService()->Write(*modulePath, "return {}");
			REQUIRE(script);
			REQUIRE(module);
			const Entity entity = editor.GetScene().CreateEntity("Fields");
			ScriptSlot legacy;
			legacy.Script = TypedAssetHandle<AssetType::Script>(script->Script);
			legacy.Fields.emplace("Speed", VariantValue(Json("bad")));
			legacy.Fields.emplace("Rows", VariantValue(Json::array({ 0 })));
			legacy.Fields.emplace("Obsolete", VariantValue(Json(7)));
			entity.AddComponent<ScriptComponent>(ScriptComponent{ { std::move(legacy) } });
			const Entity wrongKind = editor.GetScene().CreateEntity("Module");
			const Json wrong{ { "Scripts", Json::array({ Json{ { "Script", module->Script.ToString() } } }) } };
			REQUIRE(ComponentAccess::AddComponent(wrongKind, "Script", &wrong));
			const auto before = ComponentAccess::GetComponentJson(entity, "Script");
			REQUIRE(before);
			const uint64_t revision = editor.GetRevision();
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report);
			INFO(DescribeDiagnostics(*report));
			const auto* unknown = FindDiagnostic(*report, "SCRIPT_UNKNOWN_FIELD_OVERRIDE");
			const auto* mismatch = FindDiagnostic(*report, "SCRIPT_FIELD_TYPE_MISMATCH");
			const auto* kind = FindDiagnostic(*report, "SCRIPT_NOT_A_BEHAVIOUR");
			REQUIRE(unknown != nullptr);
			REQUIRE(mismatch != nullptr);
			REQUIRE(kind != nullptr);
			CHECK(unknown->Entity == entity.GetUUID().ToString());
			CHECK(unknown->Field == "Scripts[0].Fields.Obsolete");
			CHECK(kind->Entity == wrongKind.GetUUID().ToString());
			CHECK_FALSE(unknown->AutoFixable);
			CHECK_FALSE(mismatch->AutoFixable);
			CHECK(std::ranges::any_of(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.Code == "SCRIPT_FIELD_TYPE_MISMATCH" && diagnostic.Field == "Scripts[0].Fields.Rows" && diagnostic.Message.contains("/0");
			}));
			const auto after = ComponentAccess::GetComponentJson(entity, "Script");
			REQUIRE(after);
			CHECK(*after == *before);
			CHECK(editor.GetRevision() == revision);
		}

		TEST_CASE("ProjectValidator: script field load diagnostics map to the script override codes only at an entity's own Script component")
		{
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantUnresolvedCode, "/Entities/3/Components/Script/Scripts/0/Fields/Pointz") == "SCRIPT_UNKNOWN_FIELD_OVERRIDE");
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantSchemaMismatchCode, "/Entities/0/Components/Script/Scripts/0/Fields/Rows/1") == "SCRIPT_FIELD_TYPE_MISMATCH");
			// Every slot's values (Script version 2, Docs/Decisions/0031-m20-contract.md decision 17).
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantUnresolvedCode, "/Entities/2/Components/Script/Scripts/12/Fields/Pointz") == "SCRIPT_UNKNOWN_FIELD_OVERRIDE");
			// An override's value is checked on the member it applies to, which reports it; other codes and places map to nothing.
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantUnresolvedCode, "/Entities/0/Components/Prefab/Overrides/1/Value/Points").empty());
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantUnresolvedCode, "/Entities/0/Components/Prefab/Overrides/0/Value/Components/Script/Scripts/0/Fields/X").empty());
			CHECK(ProjectValidator::MapScriptFieldLoadCode(UnknownFieldCode, "/Entities/0/Components/Script/Scripts/0/Fields/Pointz").empty());
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantUnresolvedCode, "/Entities/0/Components/Script/Scripts/0/Script").empty());
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantUnresolvedCode, "/Components/Script/Scripts/0/Fields/Pointz").empty());
			CHECK(ProjectValidator::MapScriptFieldLoadCode(VariantUnresolvedCode, "/Entities/0/Components/Script/Fields/Pointz").empty());
		}

		// S1-04: one invalid override, one code and one place, whichever reports it. project.validate names the instance
		// member's entity and "Scripts[<slot>].Fields.<name>"; FindScriptFieldProblems, which the strict open and the exporter's strict load
		// report, names the same code for the same entity at that field's JSON pointer. A valid override is reported by none.
		TEST_CASE("ProjectValidator: an invalid script field override of a prefab instance has the same code and place in validate and in the strict readers")
		{
			Test::EditorTestFixture fixture("ValidatorScriptOverride");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			Test::WriteScriptOverrideProject(fixture.GetProjectRoot());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const Result<VfsPath> scene = VfsPath::Create("project", Test::ScriptOverrideScene);
			REQUIRE(scene.has_value());

			const auto overrideDiagnostics = [&editor]()
			{
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				INFO(DescribeDiagnostics(*report));
				std::vector<ProjectDiagnostic> found;
				for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
				{
					if (diagnostic.Code.starts_with("SCRIPT_") || diagnostic.Code.starts_with("PREFAB_"))
						found.push_back(diagnostic);
				}
				return found;
			};
			CHECK(overrideDiagnostics().empty());
			const Result<std::vector<LoadDiagnostic>> valid = ProjectValidator::FindScriptFieldProblems(editor, *scene);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			CHECK(valid->empty());

			Test::WriteScriptOverrideProject(fixture.GetProjectRoot(), "Pointz");
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const std::vector<ProjectDiagnostic> validated = overrideDiagnostics();
			REQUIRE(validated.size() == 1);
			CHECK(validated[0].Code == "SCRIPT_UNKNOWN_FIELD_OVERRIDE");
			CHECK(validated[0].File == Test::ScriptOverrideScene);
			CHECK(validated[0].Entity == Test::ScriptOverrideInstanceID.ToString());
			CHECK(validated[0].Component == "Script");
			CHECK(validated[0].Field == "Scripts[0].Fields.Pointz");

			const Result<std::vector<LoadDiagnostic>> problems = ProjectValidator::FindScriptFieldProblems(editor, *scene);
			REQUIRE_MESSAGE(problems.has_value(), problems.error().ToString());
			REQUIRE(problems->size() == 1);
			CHECK((*problems)[0].Code == validated[0].Code);
			CHECK((*problems)[0].Entity.ToString() == validated[0].Entity);
			CHECK((*problems)[0].JsonPointer == std::string(Test::ScriptOverrideFieldsPointer) + "Pointz");
			CHECK((*problems)[0].Message.contains("Pointz"));
		}

		// S1-04, the prefab half: an invalid script field value inside a .prefab file, which the strict open and the exporter
		// name (FindScriptFieldProblems), is reported by project.validate too, under the same code for the same prefab entity,
		// with the file, component "Script" and field "Scripts[<slot>].Fields.<name>" a scene's value gets.
		TEST_CASE("ProjectValidator: an invalid script field value in a prefab file has the same code and place in validate and in the strict readers")
		{
			Test::EditorTestFixture fixture("ValidatorPrefabScriptFields");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			Test::WriteScriptOverrideProject(fixture.GetProjectRoot());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const Result<VfsPath> prefab = VfsPath::Create("project", Test::ScriptOverridePrefab);
			REQUIRE(prefab.has_value());

			const auto prefabDiagnostics = [&editor]()
			{
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				INFO(DescribeDiagnostics(*report));
				std::vector<ProjectDiagnostic> found;
				for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
				{
					if (diagnostic.File == Test::ScriptOverridePrefab && diagnostic.Code.starts_with("SCRIPT_"))
						found.push_back(diagnostic);
				}
				return found;
			};
			CHECK(prefabDiagnostics().empty());

			// The prefab root's Points becomes a string, and it gains a field the script does not declare.
			const std::filesystem::path prefabFile = fixture.GetProjectRoot() / FileSystem::PathFromUtf8(Test::ScriptOverridePrefab);
			Result<std::string> text = FileSystem::ReadText(prefabFile);
			REQUIRE(text.has_value());
			const size_t points = text->find("\"Points\": 1");
			REQUIRE(points != std::string::npos);
			text->replace(points, std::string_view("\"Points\": 1").size(), "\"Points\": \"five\",\n\t\t\t\t\t\t\"Pointz\": 2");
			REQUIRE(editor.GetVfs().WriteFileAtomic(*prefab, AsBytes(*text)).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());

			const Result<std::vector<LoadDiagnostic>> problems = ProjectValidator::FindScriptFieldProblems(editor, *prefab);
			REQUIRE_MESSAGE(problems.has_value(), problems.error().ToString());
			REQUIRE(problems->size() == 2);
			const std::vector<ProjectDiagnostic> validated = prefabDiagnostics();
			REQUIRE(validated.size() == 2);
			for (const LoadDiagnostic& problem : *problems)
			{
				const std::string name = problem.JsonPointer.substr(problem.JsonPointer.rfind('/') + 1);
				CAPTURE(problem.JsonPointer);
				const auto match = std::ranges::find(validated, problem.Code, &ProjectDiagnostic::Code);
				REQUIRE(match != validated.end());
				CHECK(match->Entity == problem.Entity.ToString());
				CHECK(match->Component == "Script");
				CHECK(match->Field == "Scripts[0].Fields." + name);
				CHECK(match->Message.contains(name));
			}
			CHECK(std::ranges::count(validated, std::string("SCRIPT_UNKNOWN_FIELD_OVERRIDE"), &ProjectDiagnostic::Code) == 1);
			CHECK(std::ranges::count(validated, std::string("SCRIPT_FIELD_TYPE_MISMATCH"), &ProjectDiagnostic::Code) == 1);
			const auto unknown = std::ranges::find(validated, std::string("Scripts[0].Fields.Pointz"), &ProjectDiagnostic::Field);
			REQUIRE(unknown != validated.end());
			CHECK(unknown->Code == "SCRIPT_UNKNOWN_FIELD_OVERRIDE");
		}

		// S1-04 and Docs/Decisions/0031-m20-contract.md decision 17: the strict readers report a value's pointer in the
		// migrated document, where Script version 2 holds a list of slots, so a file still at version 1 (every project saved
		// before M20, until project.upgrade) is read migrated too, and validate, the strict readers and the exporter name the
		// same code for it, in a prefab file and in a scene file alike.
		TEST_CASE("ProjectValidator: a script field value of a file still at Script version 1 has the validator code in validate and in the strict readers")
		{
			Test::EditorTestFixture fixture("ValidatorScriptFieldsVersion1");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			Test::WriteScriptOverrideProject(fixture.GetProjectRoot(), "Pointz");
			// The prefab root's Points becomes a string, and it gains a field the script does not declare.
			const std::filesystem::path prefabFile = fixture.GetProjectRoot() / FileSystem::PathFromUtf8(Test::ScriptOverridePrefab);
			Result<std::string> text = FileSystem::ReadText(prefabFile);
			REQUIRE(text.has_value());
			const size_t points = text->find("\"Points\": 1");
			REQUIRE(points != std::string::npos);
			text->replace(points, std::string_view("\"Points\": 1").size(), "\"Points\": \"five\", \"Pointz\": 2");
			REQUIRE(FileSystem::WriteFileAtomic(prefabFile, AsBytes(*text), { .KeepBackup = false }).has_value());
			Test::RewriteScriptOverrideProjectAtScriptVersion1(fixture.GetProjectRoot());
			REQUIRE(FileSystem::ReadText(prefabFile).value_or(std::string()).contains("\"Script\": 1"));
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const Result<VfsPath> scene = VfsPath::Create("project", Test::ScriptOverrideScene);
			const Result<VfsPath> prefab = VfsPath::Create("project", Test::ScriptOverridePrefab);
			REQUIRE(scene.has_value());
			REQUIRE(prefab.has_value());

			const Result<std::vector<LoadDiagnostic>> sceneProblems = ProjectValidator::FindScriptFieldProblems(editor, *scene);
			REQUIRE_MESSAGE(sceneProblems.has_value(), sceneProblems.error().ToString());
			REQUIRE(sceneProblems->size() == 1);
			CHECK((*sceneProblems)[0].Code == "SCRIPT_UNKNOWN_FIELD_OVERRIDE");
			CHECK((*sceneProblems)[0].JsonPointer == std::string(Test::ScriptOverrideFieldsPointer) + "Pointz");
			const Result<std::vector<LoadDiagnostic>> prefabProblems = ProjectValidator::FindScriptFieldProblems(editor, *prefab);
			REQUIRE_MESSAGE(prefabProblems.has_value(), prefabProblems.error().ToString());
			REQUIRE(prefabProblems->size() == 2);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const auto codesIn = [&report](std::string_view file)
			{
				std::vector<std::string> codes;
				for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
				{
					if (diagnostic.File == file && diagnostic.Code.starts_with("SCRIPT_"))
						codes.push_back(diagnostic.Code);
				}
				std::ranges::sort(codes);
				return codes;
			};
			CHECK(codesIn(Test::ScriptOverridePrefab) == std::vector<std::string>{ "SCRIPT_FIELD_TYPE_MISMATCH", "SCRIPT_UNKNOWN_FIELD_OVERRIDE" });
			CHECK(std::ranges::count(codesIn(Test::ScriptOverrideScene), std::string("SCRIPT_UNKNOWN_FIELD_OVERRIDE")) == 1);
			for (const LoadDiagnostic& problem : *prefabProblems)
			{
				CAPTURE(problem.JsonPointer);
				const std::string name = problem.JsonPointer.substr(problem.JsonPointer.rfind('/') + 1);
				CHECK(std::ranges::any_of(report->Diagnostics, [&problem, &name](const ProjectDiagnostic& diagnostic)
				{
					return diagnostic.File == Test::ScriptOverridePrefab && diagnostic.Code == problem.Code && diagnostic.Field == "Scripts[0].Fields." + name;
				}));
			}
		}

		// M16 review R24: the strict readers labelled every unresolved Script.Fields value SCRIPT_UNKNOWN_FIELD_OVERRIDE, also
		// when the script itself did not resolve (it failed to import, or it is a Module), where project.validate reports
		// the script and never the values, and the hint told the agent to remove valid overrides. FindScriptFieldProblems
		// names a value only as validate does: an unknown field as SCRIPT_UNKNOWN_FIELD_OVERRIDE, a type mismatch as
		// SCRIPT_FIELD_TYPE_MISMATCH, and nothing for a script whose fields do not resolve.
		TEST_CASE("ProjectValidator: the strict readers name a script field value only under the code validate reports for it")
		{
			Test::EditorTestFixture fixture("ValidatorScriptFieldAgreement");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const Result<VfsPath> scene = VfsPath::Create("project", Test::ScriptOverrideScene);
			REQUIRE(scene.has_value());
			const auto scriptDiagnostics = [&editor]()
			{
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				INFO(DescribeDiagnostics(*report));
				std::vector<ProjectDiagnostic> found;
				for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
				{
					if (diagnostic.Code.starts_with("SCRIPT_"))
						found.push_back(diagnostic);
				}
				return found;
			};
			const auto codesOf = [](const auto& diagnostics)
			{
				std::vector<std::string> codes;
				for (const auto& diagnostic : diagnostics)
					codes.push_back(diagnostic.Code);
				std::ranges::sort(codes);
				return codes;
			};

			// A value of the wrong type: both name it a type mismatch, at the same entity.
			Test::WriteScriptOverrideProject(fixture.GetProjectRoot(), "Points", "\"five\"");
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const std::vector<ProjectDiagnostic> mismatched = scriptDiagnostics();
			const Result<std::vector<LoadDiagnostic>> mismatch = ProjectValidator::FindScriptFieldProblems(editor, *scene);
			REQUIRE_MESSAGE(mismatch.has_value(), mismatch.error().ToString());
			REQUIRE(mismatch->size() == 1);
			CHECK((*mismatch)[0].Code == "SCRIPT_FIELD_TYPE_MISMATCH");
			CHECK((*mismatch)[0].JsonPointer == std::string(Test::ScriptOverrideFieldsPointer) + "Points");
			CHECK(codesOf(mismatched) == std::vector<std::string>{ "SCRIPT_FIELD_TYPE_MISMATCH" });
			REQUIRE_FALSE(mismatched.empty());
			CHECK(mismatched[0].Entity == (*mismatch)[0].Entity.ToString());

			// A script that resolves no fields, in a project where it never imported as a Behaviour (a script that fails to
			// import from the start, or a Module): validate names the script, never the values, and so do the strict readers,
			// whether the override names a declared field or not.
			uint32_t project = 0;
			for (const std::string_view source : { Test::ScriptOverrideBrokenSource, Test::ScriptOverrideModuleSource })
			{
				for (const std::string_view field : { "Points", "Pointz" })
				{
					CAPTURE(std::string(source));
					CAPTURE(std::string(field));
					std::optional<Test::ExpectLog> importFailure;
					if (source == Test::ScriptOverrideBrokenSource)
						importFailure.emplace(LogLevel::Error, "ASSET_IMPORT_FAILED Assets/Scripts/Brick.luau");
					Test::EditorTestFixture unresolved(std::format("ValidatorScriptFieldUnresolved{}", project++));
					unresolved.CreateAndOpenProject();
					Test::WriteScriptOverrideProject(unresolved.GetProjectRoot(), field);
					Test::WriteScriptOverrideScript(unresolved.GetProjectRoot(), source);
					REQUIRE(unresolved.GetEditor().GetAssets().Refresh().has_value());
					const Result<ValidationReport> report = ProjectValidator::Validate(unresolved.GetEditor(), ValidationScope::Project);
					REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
					INFO(DescribeDiagnostics(*report));
					CHECK(std::ranges::any_of(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
					{
						return diagnostic.File == Test::ScriptOverrideScript || diagnostic.Code == "SCRIPT_NOT_A_BEHAVIOUR";
					}));
					CHECK(std::ranges::none_of(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
					{
						return diagnostic.Code == "SCRIPT_UNKNOWN_FIELD_OVERRIDE" || diagnostic.Code == "SCRIPT_FIELD_TYPE_MISMATCH";
					}));
					const Result<std::vector<LoadDiagnostic>> problems = ProjectValidator::FindScriptFieldProblems(unresolved.GetEditor(), *scene);
					REQUIRE_MESSAGE(problems.has_value(), problems.error().ToString());
					CHECK(problems->empty());
				}
			}
		}

		TEST_CASE("ProjectValidator: script references use effective schemas recursively without changing read snapshots")
		{
			Test::EditorTestFixture fixture("ValidatorScriptReferences");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			const auto path = Test::ParseVfsPath("project://Assets/References.luau");
			REQUIRE(editor.GetScriptService() != nullptr);
			const auto written = editor.GetScriptService()->Write(path, R"(return Script.Define("References", {Fields = {
	Asset = Field.Asset("Script"), Assets = Field.Array(Field.Array(Field.Asset("Script"))),
	Target = Field.Entity(), Entities = Field.Array(Field.Array(Field.Entity())),
	Wrong = Field.Array(Field.Array(Field.Asset("Texture"))),
	BrokenAssets = Field.Array(Field.Array(Field.Asset("Script"))),
	BrokenEntities = Field.Array(Field.Array(Field.Entity())),
	DefaultAsset = Field.Asset("Script"), DefaultEntity = Field.Entity(),
	DefaultArray = Field.Array(Field.Array(Field.Entity())),
	Text = Field.String("ffffffffffffff01"),
}}))");
			REQUIRE_MESSAGE(written, (written ? "" : written.error().ToString()));
			const auto pinned = editor.GetScriptService()->GetFields(written->Script);
			REQUIRE(pinned);
			const auto pinnedSchemas = ScriptFieldSchemaSource::Create({ { written->Script, *pinned } });
			REQUIRE(pinnedSchemas);
			const UUID missing(0xffffffffffffff01ull);
			const UUID existing = editor.GetScene().CreateEntity("Target").GetUUID();
			const Entity entity = editor.GetScene().CreateEntity("References");
			const UUID id = entity.GetUUID();
			ScriptSlot component;
			component.Script = TypedAssetHandle<AssetType::Script>(written->Script);
			component.Fields = {
				{ "Asset", VariantValue(Json(missing.ToString())) },
				{ "Assets", VariantValue(Json::array({ Json::array({ written->Script.ToString(), missing.ToString(), nullptr }) })) },
				{ "Target", VariantValue(Json(missing.ToString())) },
				{ "Entities", VariantValue(Json::array({ Json::array({ missing.ToString(), existing.ToString(), nullptr, missing.ToString() }) })) },
				{ "Wrong", VariantValue(Json::array({ Json::array({ written->Script.ToString() }) })) },
				{ "BrokenAssets", VariantValue(Json::array({ Json::array({ missing.ToString(), 42 }) })) },
				{ "BrokenEntities", VariantValue(Json::array({ Json::array({ missing.ToString(), 42 }) })) },
				{ "Unknown", VariantValue(Json(missing.ToString())) },
			};
			entity.AddComponent<ScriptComponent>(ScriptComponent{ { std::move(component) } });
			const auto before = ComponentAccess::GetComponentJson(entity, "Script");
			REQUIRE(before);
			const auto sourceBefore = editor.GetScriptService()->Read(path);
			REQUIRE(sourceBefore);
			const uint64_t revision = editor.GetRevision();
			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report, (report ? "" : report.error().ToString()));
			INFO(DescribeDiagnostics(*report));
			const std::map<std::string, std::string> expected{
				{ "Scripts[0].Fields.Asset", std::string(AssetMissingCode) },
				{ "Scripts[0].Fields.Assets[0][1]", std::string(AssetMissingCode) },
				{ "Scripts[0].Fields.Target", std::string(EntityDanglingReferenceCode) },
				{ "Scripts[0].Fields.Entities[0][0]", std::string(EntityDanglingReferenceCode) },
				{ "Scripts[0].Fields.Entities[0][3]", std::string(EntityDanglingReferenceCode) },
				{ "Scripts[0].Fields.Wrong[0][0]", std::string(AssetTypeMismatchCode) },
			};
			std::map<std::string, std::string> actual;
			std::vector<std::string> ids;
			for (const auto& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != AssetMissingCode && diagnostic.Code != AssetTypeMismatchCode && diagnostic.Code != EntityDanglingReferenceCode)
					continue;
				CHECK(diagnostic.Entity == id.ToString());
				CHECK(diagnostic.Component == "Script");
				CHECK(diagnostic.File == "Assets/Scenes/Main.scene");
				CHECK(diagnostic.AutoFixable == (diagnostic.Code == EntityDanglingReferenceCode));
				if (diagnostic.Code == AssetMissingCode)
					CHECK(diagnostic.Asset == missing.ToString());
				if (diagnostic.Code == AssetTypeMismatchCode)
				{
					CHECK(diagnostic.Asset == written->Script.ToString());
					CHECK(diagnostic.Message.contains("Texture"));
				}
				CHECK(actual.emplace(diagnostic.Field, diagnostic.Code).second);
				ids.push_back(diagnostic.Id);
			}
			CHECK(actual == expected);
			CHECK(std::ranges::count_if(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.Code == "SCRIPT_FIELD_TYPE_MISMATCH";
			}) == 2);
			const auto repeated = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(repeated);
			for (const std::string& diagnosticId : ids)
				CHECK(std::ranges::count(repeated->Diagnostics, diagnosticId, &ProjectDiagnostic::Id) == 1);
			const auto fixed = ProjectValidator::Fix(editor, ValidationScope::Scene,
				{ .All = false, .IdsOrCodes = { std::string(AssetMissingCode), std::string(AssetTypeMismatchCode) } });
			REQUIRE(fixed);
			CHECK(fixed->Fixed.empty());
			CHECK(fixed->UndoIndex == 0);
			const auto after = ComponentAccess::GetComponentJson(editor.GetScene().FindEntityByID(id), "Script");
			REQUIRE(after);
			CHECK(*after == *before);
			const auto sourceAfter = editor.GetScriptService()->Read(path);
			REQUIRE(sourceAfter);
			CHECK(*sourceAfter == *sourceBefore);
			CHECK(editor.GetRevision() == revision);
			CHECK(editor.GetHistory().GetUndoCount() == undoCount);
			const auto defaultArray = (*pinnedSchemas)->FindSchema(written->Script, "DefaultArray");
			REQUIRE(defaultArray);
			CHECK((*defaultArray)->DefaultValue.Get() == Json::array());
			const auto defaultEntity = (*pinnedSchemas)->FindSchema(written->Script, "DefaultEntity");
			REQUIRE(defaultEntity);
			CHECK((*defaultEntity)->DefaultValue.IsNull());

			const auto saved = SceneSerializer::SaveToString(editor.GetScene());
			REQUIRE(saved);
			WriteValidatorFile(editor, "Assets/Scenes/Closed.scene", *saved);
			const auto project = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(project, (project ? "" : project.error().ToString()));
			INFO(DescribeDiagnostics(*project));
			std::map<std::string, std::string> closed;
			for (const auto& diagnostic : project->Diagnostics)
			{
				if (diagnostic.File != "Assets/Scenes/Closed.scene" || diagnostic.Component != "Script"
					|| (diagnostic.Code != AssetMissingCode && diagnostic.Code != AssetTypeMismatchCode && diagnostic.Code != EntityDanglingReferenceCode))
					continue;
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(closed.emplace(diagnostic.Field, diagnostic.Code).second);
			}
			CHECK(closed == expected);
			const auto savedAfter = editor.GetVfs().ReadText(Test::ParseVfsPath("project://Assets/Scenes/Closed.scene"));
			REQUIRE(savedAfter);
			CHECK(*savedAfter == *saved);
		}

		TEST_CASE("ProjectValidator: script dangling reference fixes clear only selected elements and undo preserves legacy overrides")
		{
			Test::EditorTestFixture fixture("ValidatorScriptReferenceFix");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			const auto path = Test::ParseVfsPath("project://Assets/ReferenceFix.luau");
			REQUIRE(editor.GetScriptService() != nullptr);
			const auto written = editor.GetScriptService()->Write(path,
				"return Script.Define(\"References\", {Fields = {Targets = Field.Array(Field.Array(Field.Entity())), Speed = Field.Number(1)}})");
			REQUIRE_MESSAGE(written, (written ? "" : written.error().ToString()));
			const UUID existing = editor.GetScene().CreateEntity("Target").GetUUID();
			const UUID missing(0xffffffffffffff02ull);
			const Entity entity = editor.GetScene().CreateEntity("References");
			const UUID id = entity.GetUUID();
			ScriptSlot component;
			component.Script = TypedAssetHandle<AssetType::Script>(written->Script);
			component.Fields = {
				{ "Targets", VariantValue(Json::array({ Json::array({ missing.ToString(), existing.ToString() }), Json::array({ missing.ToString() }) })) },
				{ "Speed", VariantValue(Json("preserve mismatch")) },
				{ "Unknown", VariantValue(Json{ { "Legacy", Json::array({ missing.ToString(), 7 }) } }) },
			};
			const auto original = component.Fields;
			entity.AddComponent<ScriptComponent>(ScriptComponent{ { std::move(component) } });
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report);
			std::map<std::string, std::string> dangling;
			for (const auto& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == EntityDanglingReferenceCode)
					dangling.emplace(diagnostic.Field, diagnostic.Id);
			}
			REQUIRE(dangling.size() == 2);
			REQUIRE(dangling.contains("Scripts[0].Fields.Targets[0][0]"));
			REQUIRE(dangling.contains("Scripts[0].Fields.Targets[1][0]"));
			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const auto selected = ProjectValidator::Fix(editor, ValidationScope::Scene,
				{ .All = false, .IdsOrCodes = { dangling.find("Scripts[0].Fields.Targets[0][0]")->second } });
			REQUIRE_MESSAGE(selected, (selected ? "" : selected.error().ToString()));
			CHECK(selected->Fixed == std::vector<std::string>{ dangling.find("Scripts[0].Fields.Targets[0][0]")->second });
			const auto* remaining = FindDiagnostic(selected->After, EntityDanglingReferenceCode);
			REQUIRE(remaining != nullptr);
			CHECK(remaining->Id == dangling.find("Scripts[0].Fields.Targets[1][0]")->second);
			auto expected = original;
			expected.find("Targets")->second.Set(Json::array({ Json::array({ nullptr, existing.ToString() }), Json::array({ missing.ToString() }) }));
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.front().Fields == expected);
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
			REQUIRE(editor.GetHistory().Undo(editor));
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.front().Fields == original);
			REQUIRE(editor.GetHistory().Redo(editor));
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.front().Fields == expected);
			const auto all = ProjectValidator::Fix(editor, ValidationScope::Scene,
				{ .All = false, .IdsOrCodes = { std::string(EntityDanglingReferenceCode) } });
			REQUIRE_MESSAGE(all, (all ? "" : all.error().ToString()));
			CHECK(all->Fixed == std::vector<std::string>{ dangling.find("Scripts[0].Fields.Targets[1][0]")->second });
			CHECK(FindDiagnostic(all->After, EntityDanglingReferenceCode) == nullptr);
			expected.find("Targets")->second.Set(Json::array({ Json::array({ nullptr, existing.ToString() }), Json::array({ nullptr }) }));
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.front().Fields == expected);
			REQUIRE(editor.GetHistory().Undo(editor));
			REQUIRE(editor.GetHistory().Undo(editor));
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.front().Fields == original);
			const auto together = ProjectValidator::Fix(editor, ValidationScope::Scene,
				{ .All = false, .IdsOrCodes = { std::string(EntityDanglingReferenceCode) } });
			REQUIRE_MESSAGE(together, (together ? "" : together.error().ToString()));
			CHECK(together->Fixed.size() == 2);
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.front().Fields == expected);
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
			REQUIRE(editor.GetHistory().Undo(editor));
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.front().Fields == original);
		}

		// Docs/Decisions/0031-m20-contract.md decision 17: every slot of a Script component is checked against its own
		// script, each diagnostic naming its slot, and a reference fix clears the reference in its own slot only.
		TEST_CASE("ProjectValidator: every script slot is checked against its own script and a fix changes only its slot")
		{
			Test::EditorTestFixture fixture("ValidatorScriptSlots");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			REQUIRE(editor.GetScriptService() != nullptr);
			const auto speed = editor.GetScriptService()->Write(Test::ParseVfsPath("project://Assets/Speed.luau"),
				"return Script.Define(\"Speed\", {Fields = {Speed = Field.Number(1)}})");
			const auto aim = editor.GetScriptService()->Write(Test::ParseVfsPath("project://Assets/Aim.luau"),
				"return Script.Define(\"Aim\", {Fields = {Target = Field.Entity(), Count = Field.Number(1)}})");
			const auto module = editor.GetScriptService()->Write(Test::ParseVfsPath("project://Assets/Shared.luau"), "return {}");
			REQUIRE(speed);
			REQUIRE(aim);
			REQUIRE(module);
			const UUID missing(0xffffffffffffff03ull);
			const auto slot = [](AssetHandle script, std::map<std::string, VariantValue> fields)
			{
				ScriptSlot made;
				made.Script = TypedAssetHandle<AssetType::Script>(script);
				made.Fields = std::move(fields);
				return made;
			};
			const Entity entity = editor.GetScene().CreateEntity("Turret");
			const UUID id = entity.GetUUID();
			entity.AddComponent<ScriptComponent>(ScriptComponent{ {
				slot(speed->Script, { { "Speed", VariantValue(Json(2)) } }),
				slot(aim->Script, { { "Target", VariantValue(Json(missing.ToString())) }, { "Count", VariantValue(Json("bad")) }, { "Obsolete", VariantValue(Json(1)) } }),
				slot(speed->Script, { { "Speed", VariantValue(Json("bad")) } }),
				slot(module->Script, {}),
			} });
			const std::vector<ScriptSlot> original = entity.GetComponent<ScriptComponent>().Scripts;

			const auto report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report);
			INFO(DescribeDiagnostics(*report));
			std::set<std::pair<std::string, std::string>> found;
			std::string danglingId;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Entity != id.ToString() || diagnostic.Component != "Script")
					continue;
				found.emplace(diagnostic.Field, diagnostic.Code);
				if (diagnostic.Code == EntityDanglingReferenceCode)
					danglingId = diagnostic.Id;
			}
			const std::set<std::pair<std::string, std::string>> expected{
				{ "Scripts[1].Fields.Target", std::string(EntityDanglingReferenceCode) },
				{ "Scripts[1].Fields.Count", "SCRIPT_FIELD_TYPE_MISMATCH" },
				{ "Scripts[1].Fields.Obsolete", "SCRIPT_UNKNOWN_FIELD_OVERRIDE" },
				{ "Scripts[2].Fields.Speed", "SCRIPT_FIELD_TYPE_MISMATCH" },
				{ "Scripts[3].Script", "SCRIPT_NOT_A_BEHAVIOUR" },
			};
			CHECK(found == expected);

			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const auto fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, { .All = false, .IdsOrCodes = { danglingId } });
			REQUIRE_MESSAGE(fixed, (fixed ? "" : fixed.error().ToString()));
			CHECK(fixed->Fixed == std::vector<std::string>{ danglingId });
			const std::vector<ScriptSlot>& after = editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts;
			REQUIRE(after.size() == original.size());
			CHECK(after[0].Fields == original[0].Fields);
			CHECK(after[2].Fields == original[2].Fields);
			CHECK(after[1].Fields.at("Target").Get().is_null());
			CHECK(after[1].Fields.at("Count") == original[1].Fields.at("Count"));
			CHECK(after[1].Fields.at("Obsolete") == original[1].Fields.at("Obsolete"));
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
			REQUIRE(editor.GetHistory().Undo(editor));
			CHECK(editor.GetScene().FindEntityByID(id).GetComponent<ScriptComponent>().Scripts[1].Fields == original[1].Fields);
		}

		TEST_CASE("ProjectValidator: input actions are found by AST scan excluding comments dynamic names and local shadows")
		{
			Test::EditorTestFixture fixture("ValidatorInputActions");
			fixture.CreateAndOpenProject();
			auto& editor = fixture.GetEditor();
			const auto path = VfsPath::Create("project", "Assets/Input.luau");
			REQUIRE(path);
			REQUIRE(editor.GetScriptService() != nullptr);
			auto command = ProjectSettingsCommand::CreateFromPatch(editor,
				Json{ { "Input", Json{ { "Actions", Json{ { "Jump", Json{ { "Type", "Button" } } } } } } } }, "Input action");
			REQUIRE(command);
			REQUIRE(editor.Execute(std::move(*command)));
			const auto written = editor.GetScriptService()->Write(*path, R"(--!strict
-- Input.IsActionDown("Comment")
return function(dynamic: string)
    Input.IsActionDown("Jump")
    Input.IsActionPressed("Missing")
    Input["GetAxis"]("MissingAxis")
    Input.IsActionReleased(dynamic)
    local Input = {GetAxis = function(_: string): number return 0 end}
    Input.GetAxis("Shadow")
end
)");
			REQUIRE(written);
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report);
			std::vector<ProjectDiagnostic> actions;
			for (const auto& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == "INPUT_UNKNOWN_ACTION")
					actions.push_back(diagnostic);
			}
			REQUIRE(actions.size() == 2);
			CHECK(actions[0].File == "Assets/Input.luau");
			CHECK(actions[0].Id != actions[1].Id);
			CHECK(std::ranges::any_of(actions, [](const ProjectDiagnostic& action)
			{
				return action.Line == 5 && action.Message.contains("Missing");
			}));
			CHECK(std::ranges::any_of(actions, [](const ProjectDiagnostic& action)
			{
				return action.Line == 6 && action.Message.contains("MissingAxis");
			}));
			const auto repeated = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(repeated);
			const auto* first = FindDiagnostic(*repeated, "INPUT_UNKNOWN_ACTION");
			REQUIRE(first != nullptr);
			CHECK(first->Id == actions.front().Id);
		}

		TEST_CASE("ProjectValidator: syntax type and invalid test suite findings retain source attribution")
		{
			Test::EditorTestFixture fixture("ValidatorScriptFailures");
			fixture.CreateAndOpenProject();
			auto& editor = fixture.GetEditor();
			REQUIRE(editor.GetScriptService() != nullptr);
			const auto syntaxPath = VfsPath::Create("project", "Assets/Syntax.luau");
			const auto typePath = VfsPath::Create("project", "Assets/Type.luau");
			REQUIRE(syntaxPath);
			REQUIRE(typePath);
			const auto syntax = editor.GetScriptService()->Write(*syntaxPath, "return {}");
			REQUIRE(syntax);
			REQUIRE(editor.GetScriptService()->GetFields(syntax->Script));
			const auto typed = editor.GetScriptService()->Write(*typePath, "--!strict\nlocal count: number = \"bad\"\nreturn count");
			REQUIRE(typed);
			REQUIRE(editor.GetVfs().WriteFileAtomic(*syntaxPath, AsBytes("return function(\n")));
			{
				Test::ExpectLog expected(LogLevel::Error, "Syntax.luau");
				CHECK_FALSE(editor.GetAssets().Reimport(syntax->Script));
			}
			auto settings = ProjectSettingsCommand::CreateFromPatch(editor,
				Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Type.luau" }, { "Scene", "Assets/Scenes/Missing.scene" } } }) } } } }, "Invalid suite");
			REQUIRE(settings);
			REQUIRE(editor.Execute(std::move(*settings)));
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report);
			INFO(DescribeDiagnostics(*report));
			const auto* compile = FindFileDiagnostic(*report, "Assets/Syntax.luau", "SCRIPT_COMPILE_ERROR");
			const auto* type = FindFileDiagnostic(*report, "Assets/Type.luau", "SCRIPT_TYPE_ERROR");
			REQUIRE(compile != nullptr);
			REQUIRE(type != nullptr);
			CHECK(compile->Line > 0);
			CHECK(type->Line == 2);
			// The checker's syntax error keeps its own code and is reported once, not again by the source scan.
			CHECK(FindFileDiagnostic(*report, "Assets/Syntax.luau", "SCRIPT_TYPE_ERROR") == nullptr);
			CHECK(std::ranges::count_if(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.File == "Assets/Syntax.luau" && diagnostic.Code == "SCRIPT_COMPILE_ERROR";
			}) == 1);
			CHECK(std::ranges::count_if(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.Code == "TEST_SUITE_INVALID";
			}) == 2);
			CHECK(std::ranges::find(ProjectValidator::GetCodes(), std::string_view("SCRIPT_NOT_A_BEHAVIOUR")) != ProjectValidator::GetCodes().end());
		}

		TEST_CASE("ProjectValidator: missing and misspelled requires are located findings, not a failed validation")
		{
			Test::EditorTestFixture fixture("ValidatorRequires");
			fixture.CreateAndOpenProject();
			auto& editor = fixture.GetEditor();
			REQUIRE(editor.GetScriptService() != nullptr);
			WriteValidatorFile(editor, "Assets/Board.luau", "return { Value = 1 }\n");
			WriteValidatorFile(editor, "Assets/Requires.luau", "local Missing = require(\"./Missing\")\nlocal Board = require(\"./Bord\")\nreturn Script.Define(\"Requires\", {})\n");
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), (report ? std::string() : report.error().ToString()));
			INFO(DescribeDiagnostics(*report));
			for (const uint32_t line : { 1u, 2u })
			{
				CAPTURE(line);
				CHECK(std::ranges::any_of(report->Diagnostics, [line](const ProjectDiagnostic& diagnostic)
				{
					return diagnostic.File == "Assets/Requires.luau" && diagnostic.Line == line && diagnostic.Severity == DiagnosticSeverity::Error
						&& (diagnostic.Code == "SCRIPT_TYPE_ERROR" || diagnostic.Code == "SCRIPT_COMPILE_ERROR");
				}));
			}
			CHECK(std::ranges::none_of(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.File == "Assets/Board.luau";
			}));
		}

		TEST_CASE("ProjectValidator: multiple primary cameras are reported and fixed keeping the first")
		{
			Test::EditorTestFixture fixture("ValidatorCameras");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			MakeTwoProblems(fixture.GetEditor());

			const Result<ValidationReport> report = ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* cameras = FindDiagnostic(*report, SceneMultiplePrimaryCamerasCode);
			REQUIRE(cameras != nullptr);
			CHECK(cameras->Severity == DiagnosticSeverity::Error);
			CHECK(cameras->AutoFixable);
			CHECK(cameras->File == "Assets/Scenes/Main.scene");
			CHECK(FindDiagnostic(*report, BuildSceneMissingCode) == nullptr); // scope "scene" leaves the settings alone

			const Result<FixReport> fixed = ProjectValidator::Fix(fixture.GetEditor(), ValidationScope::Scene, FixSelection{ .All = true, .IdsOrCodes = {} });
			REQUIRE(fixed.has_value());
			CHECK(fixed->Fixed == std::vector<std::string>{ cameras->Id });
			CHECK(FindDiagnostic(fixed->After, SceneMultiplePrimaryCamerasCode) == nullptr);
			const Result<Json> first = ComponentAccess::GetComponentJson(fixture.GetEditor().GetScene().FindEntityByPath("/CameraA"), "Camera");
			REQUIRE(first.has_value());
			CHECK((*first)["Primary"] == Json(true));
		}

		TEST_CASE("ProjectValidator: diagnostic ids depend only on the code, location and subject")
		{
			const std::string id = ProjectValidator::MakeDiagnosticId(SceneMultiplePrimaryCamerasCode, "Assets/Scenes/Main.scene", "", "Camera", "Primary");
			CHECK(id.starts_with("SCENE_MULTIPLE_PRIMARY_CAMERAS-"));
			CHECK(id.size() == std::string_view("SCENE_MULTIPLE_PRIMARY_CAMERAS-").size() + 12);
			// The frozen format (ADR 0008 decision 17): the first 12 hex digits of XXH64 over "code|file|entity|component|field|subject".
			const std::string digest = std::format("{:016x}", XXH64("SCENE_MULTIPLE_PRIMARY_CAMERAS|Assets/Scenes/Main.scene||Camera|Primary|"));
			CHECK(id == "SCENE_MULTIPLE_PRIMARY_CAMERAS-" + digest.substr(0, 12));
			CHECK(id == ProjectValidator::MakeDiagnosticId(SceneMultiplePrimaryCamerasCode, "Assets/Scenes/Main.scene", "", "Camera", "Primary"));
			CHECK(id != ProjectValidator::MakeDiagnosticId(SceneMultiplePrimaryCamerasCode, "Assets/Scenes/Other.scene", "", "Camera", "Primary"));
			CHECK(id != ProjectValidator::MakeDiagnosticId(SceneMultiplePrimaryCamerasCode, "Assets/Scenes/Main.scene", "", "Camera", "Primary", "x"));
			CHECK(id != ProjectValidator::MakeDiagnosticId(SceneNoPrimaryCameraCode, "Assets/Scenes/Main.scene", "", "Camera", "Primary"));
			CHECK(ProjectValidator::MakeDiagnosticId(BuildSceneMissingCode, "Game.eproj", "", "", "Export.BuildScenes", "Assets/Scenes/A.scene")
				!= ProjectValidator::MakeDiagnosticId(BuildSceneMissingCode, "Game.eproj", "", "", "Export.BuildScenes", "Assets/Scenes/B.scene"));
		}

		TEST_CASE("ProjectValidator: diagnostic ids are stable across validations")
		{
			Test::EditorTestFixture fixture("ValidatorIds");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			MakeTwoProblems(fixture.GetEditor());
			const Result<ValidationReport> first = ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Project);
			const Result<ValidationReport> second = ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Project);
			REQUIRE(first.has_value());
			REQUIRE(second.has_value());
			REQUIRE(first->Diagnostics.size() == second->Diagnostics.size());
			for (size_t index = 0; index < first->Diagnostics.size(); ++index)
				CHECK(first->Diagnostics[index].Id == second->Diagnostics[index].Id);
		}

		TEST_CASE("ProjectValidator: two missing build scenes have distinct ids, and fixing one keeps the other's id")
		{
			Test::EditorTestFixture fixture("ValidatorTwoMissing");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Result<Scope<ProjectSettingsCommand>> settings = ProjectSettingsCommand::CreateFromPatch(editor,
				ParseValidatorJson(R"({"Export":{"BuildScenes":["Assets/Scenes/Main.scene","Assets/Scenes/GoneA.scene","Assets/Scenes/GoneB.scene"]}})"),
				"Build scenes");
			REQUIRE(settings.has_value());
			REQUIRE(editor.Execute(std::move(*settings)).has_value());

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report.has_value());
			std::vector<std::string> missing;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == BuildSceneMissingCode)
					missing.push_back(diagnostic.Id);
			}
			REQUIRE(missing.size() == 2);
			CHECK(missing[0] != missing[1]);

			// Fixing the first removes its entry, which moves the second one up the list: its id must not change.
			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Project, FixSelection{ .All = false, .IdsOrCodes = { missing[0] } });
			REQUIRE(fixed.has_value());
			CHECK(fixed->Fixed == std::vector<std::string>{ missing[0] });
			const ProjectDiagnostic* remaining = FindDiagnostic(fixed->After, BuildSceneMissingCode);
			REQUIRE(remaining != nullptr);
			CHECK(remaining->Id == missing[1]);
		}

		TEST_CASE("ProjectValidator: fixes inside an open transaction join it")
		{
			Test::EditorTestFixture fixture("ValidatorJoin");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			MakeTwoProblems(editor);
			const size_t undoCount = editor.GetHistory().GetUndoCount();
			EditorTransaction batch(editor, "Batch"); // an op project.validate {fix: true} of edit.batch
			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Project, FixSelection{ .All = true, .IdsOrCodes = {} });
			REQUIRE(fixed.has_value());
			CHECK_FALSE(fixed->Fixed.empty());
			CHECK(fixed->UndoIndex == 0);
			CHECK(batch.GetCommandCount() >= 1);
			CHECK(batch.Commit() != 0);
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
		}

		TEST_CASE("ProjectValidator: fixing selected ids leaves the other diagnostics, in one undoable command")
		{
			Test::EditorTestFixture fixture("ValidatorSelected");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			MakeTwoProblems(editor);
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* missing = FindDiagnostic(*report, BuildSceneMissingCode);
			REQUIRE(missing != nullptr);
			CHECK(missing->AutoFixable);

			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const Result<FixReport> fixed =
				ProjectValidator::Fix(editor, ValidationScope::Project, FixSelection{ .All = false, .IdsOrCodes = { missing->Id } });
			REQUIRE(fixed.has_value());
			CHECK(fixed->Fixed == std::vector<std::string>{ missing->Id });
			CHECK(FindDiagnostic(fixed->After, BuildSceneMissingCode) == nullptr);
			CHECK(FindDiagnostic(fixed->After, SceneMultiplePrimaryCamerasCode) != nullptr);
			CHECK(editor.GetProject().GetSettings().Export.BuildScenes == std::vector<std::string>{ "Assets/Scenes/Main.scene" });
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
			CHECK(fixed->UndoIndex == editor.GetHistory().GetCurrentSequence());

			CHECK(editor.GetHistory().Undo(editor) == 1u);
			CHECK(editor.GetProject().GetSettings().Export.BuildScenes.size() == 2);

			const Result<FixReport> unknown =
				ProjectValidator::Fix(editor, ValidationScope::Project, FixSelection{ .All = false, .IdsOrCodes = { "NOT_A_CODE" } });
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::InvalidArgument);
		}

		TEST_CASE("ProjectValidator: structural defects of scene files are reported under the validator codes")
		{
			Test::EditorTestFixture fixture("ValidatorFiles");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const std::array<std::pair<std::string_view, std::string_view>, 3> fixtures = { {
				{ "Scenes/Invalid/DuplicateIds.scene", EntityDuplicateIdCode },
				{ "Scenes/Invalid/ParentCycle.scene", SceneInvalidHierarchyCode },
				{ "Scenes/Invalid/DuplicateUniqueComponent.scene", SceneDuplicateUniqueComponentCode },
			} };
			for (const auto& [file, code] : fixtures)
			{
				const Result<std::string> text = Test::ReadTestDataText(file);
				REQUIRE(text.has_value());
				const Result<VfsPath> path = VfsPath::Create("project", std::format("Assets/Scenes/{}", std::filesystem::path(file).filename().string()));
				REQUIRE(path.has_value());
				REQUIRE(editor.WriteProjectFile(*path, std::as_bytes(std::span(text->data(), text->size()))).has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report.has_value());
			for (const auto& [file, code] : fixtures)
			{
				INFO(std::string(file));
				const ProjectDiagnostic* diagnostic = FindDiagnostic(*report, code);
				REQUIRE(diagnostic != nullptr);
				CHECK_FALSE(diagnostic->AutoFixable);
				CHECK(diagnostic->Hint.contains("repair"));
			}
		}

		TEST_CASE("ProjectValidator: a scene without a Primary camera is a warning, fixable only when it has exactly one camera")
		{
			Test::EditorTestFixture fixture("ValidatorNoPrimary");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Player");
				static_cast<void>(scene.CreateEntity("Player"));
				REQUIRE(edit.Commit().has_value());
			}
			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* none = FindDiagnostic(*report, SceneNoPrimaryCameraCode);
			REQUIRE(none != nullptr);
			CHECK(none->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(none->AutoFixable); // no camera to make Primary
			CHECK(none->File == "Assets/Scenes/Main.scene");
			CHECK(none->Component == "Camera");
			CHECK(none->Field == "Primary");
			CHECK(none->Entity.empty());

			{
				SceneEdit edit(editor, "Camera");
				const Json notPrimary = ParseValidatorJson(R"({"Primary":false})");
				REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Camera"), "Camera", &notPrimary).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* one = FindDiagnostic(*report, SceneNoPrimaryCameraCode);
			REQUIRE(one != nullptr);
			CHECK(one->AutoFixable);
			const std::string id = one->Id;
			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = false, .IdsOrCodes = { id } });
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK(fixed->Fixed == std::vector<std::string>{ id });
			CHECK(FindDiagnostic(fixed->After, SceneNoPrimaryCameraCode) == nullptr);
			CHECK(GetCameraJson(editor, "/Camera")["Primary"] == Json(true));
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
			REQUIRE(editor.GetHistory().Undo(editor) == 1u);
			CHECK(GetCameraJson(editor, "/Camera")["Primary"] == Json(false));

			{
				SceneEdit edit(editor, "Second camera");
				const Json notPrimary = ParseValidatorJson(R"({"Primary":false})");
				REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Spare"), "Camera", &notPrimary).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* two = FindDiagnostic(*report, SceneNoPrimaryCameraCode);
			REQUIRE(two != nullptr);
			CHECK_FALSE(two->AutoFixable); // which of two cameras renders is the author's choice
			CHECK(two->Id == id);          // the same code at the same location keeps its id
		}

		TEST_CASE("ProjectValidator: a reference to an entity that is gone is reported, and the fix clears it in one undo step")
		{
			Test::EditorTestFixture fixture("ValidatorDangling", {}, &Test::RegisterValidatorTestTypes);
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			UUID target;
			UUID follower;
			{
				SceneEdit edit(editor, "Follower");
				const Entity targetEntity = scene.CreateEntity("Target");
				const Entity followerEntity = scene.CreateEntity("Follower");
				target = targetEntity.GetUUID();
				follower = followerEntity.GetUUID();
				const Json reference = ParseValidatorJson(std::format(R"({{"Target":"{}"}})", target.ToString()));
				REQUIRE(ComponentAccess::AddComponent(followerEntity, "ValidatorTarget", &reference).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			CHECK(FindDiagnostic(*report, EntityDanglingReferenceCode) == nullptr);

			{
				SceneEdit edit(editor, "Destroy the target");
				scene.DestroyEntity(scene.FindEntityByID(target));
				REQUIRE(edit.Commit().has_value());
			}
			report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* dangling = FindDiagnostic(*report, EntityDanglingReferenceCode);
			REQUIRE_MESSAGE(dangling != nullptr, DescribeDiagnostics(*report));
			CHECK(dangling->Severity == DiagnosticSeverity::Warning);
			CHECK(dangling->AutoFixable);
			CHECK(dangling->File == "Assets/Scenes/Main.scene");
			CHECK(dangling->Entity == follower.ToString());
			CHECK(dangling->Component == "ValidatorTarget");
			CHECK(dangling->Field == "Target");
			CHECK(dangling->Message.contains(target.ToString()));

			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const Result<FixReport> fixed =
				ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = false, .IdsOrCodes = { std::string(EntityDanglingReferenceCode) } });
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK(fixed->Fixed.size() == 1);
			CHECK(FindDiagnostic(fixed->After, EntityDanglingReferenceCode) == nullptr);
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
			const auto readTarget = [&editor, follower]()
			{
				const Result<Json> component = ComponentAccess::GetComponentJson(editor.GetScene().FindEntityByID(follower), "ValidatorTarget");
				REQUIRE(component.has_value());
				return (*component)["Target"];
			};
			CHECK(readTarget().is_null()); // the invalid UUID: no entity
			REQUIRE(editor.GetHistory().Undo(editor) == 1u);
			CHECK(readTarget() == Json(target.ToString()));
		}

		TEST_CASE("ProjectValidator: scene files report order, prefab links, component problems and unloadable files under the validator codes")
		{
			Test::EditorTestFixture fixture("ValidatorFileCodes", {}, &Test::RegisterValidatorTestTypes);
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			for (const auto& [file, target] : std::array<std::pair<std::string_view, std::string_view>, 2>{ {
					 { "Scenes/Invalid/ChildBeforeParent.scene", "Assets/Scenes/ChildBeforeParent.scene" },
					 { "Scenes/Invalid/PrefabLinkMissingRoot.scene", "Assets/Scenes/PrefabLinkMissingRoot.scene" },
				 } })
			{
				const Result<std::string> text = Test::ReadTestDataText(file);
				REQUIRE(text.has_value());
				WriteValidatorFile(editor, target, *text);
			}

			// Component problems, made from a valid scene document: a body, a character and a follower with default values.
			{
				SceneEdit edit(editor, "Bodies");
				REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Body"), "RigidBody", nullptr).has_value());
				REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Character"), "CharacterController", nullptr).has_value());
				const Entity follower = scene.CreateEntity("Follower");
				REQUIRE(ComponentAccess::AddComponent(follower, "ValidatorTarget", nullptr).has_value());
				REQUIRE(ComponentAccess::AddComponent(follower, "ValidatorFollower", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const Result<std::string> saved = SceneSerializer::SaveToString(scene);
			REQUIRE(saved.has_value());
			Json valid = ParseValidatorJson(*saved);
			const auto writeVariant = [&editor, &valid](std::string_view path, std::string_view entity, const auto& change)
			{
				Json document = valid;
				Json* changed = FindDocumentEntity(document, entity);
				REQUIRE(changed != nullptr);
				change(document, *changed);
				WriteValidatorFile(editor, path, document.dump(1, '\t'));
			};
			writeVariant("Assets/Scenes/OutOfRange.scene", "Body", [](Json& /*document*/, Json& body)
			{
				body["Components"]["RigidBody"]["Friction"] = -1.0;
			});
			writeVariant("Assets/Scenes/Conflict.scene", "Body", [](Json& document, Json& body)
			{
				body["Components"]["CharacterController"] = (*FindDocumentEntity(document, "Character"))["Components"]["CharacterController"];
			});
			writeVariant("Assets/Scenes/Requirement.scene", "Follower", [](Json& /*document*/, Json& follower)
			{
				follower["Components"].erase("ValidatorTarget");
			});
			WriteValidatorFile(editor, "Assets/Scenes/Unreadable.scene", "{\"Format\": \"Scene\", ");
			const std::string bodyId = JsonReader((*FindDocumentEntity(valid, "Body"))["ID"]).ReadString().value_or(std::string());
			const std::string followerId = JsonReader((*FindDocumentEntity(valid, "Follower"))["ID"]).ReadString().value_or(std::string());

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			struct Expected
			{
				std::string_view File;
				std::string_view Code;
				DiagnosticSeverity Severity = DiagnosticSeverity::Error;
				std::string_view Entity;
				std::string_view Component;
				std::string_view Field;
			};
			const std::array<Expected, 6> expectations = { {
				{ "Assets/Scenes/ChildBeforeParent.scene", SceneNonCanonicalOrderCode, DiagnosticSeverity::Warning, "4d00000000000002", "", "" },
				{ "Assets/Scenes/PrefabLinkMissingRoot.scene", SceneInconsistentPrefabLinkCode, DiagnosticSeverity::Error, "4d00000000000001", "", "" },
				{ "Assets/Scenes/OutOfRange.scene", ComponentFieldOutOfRangeCode, DiagnosticSeverity::Error, bodyId, "RigidBody", "Friction" },
				{ "Assets/Scenes/Conflict.scene", ComponentConflictCode, DiagnosticSeverity::Error, bodyId, "CharacterController", "" },
				{ "Assets/Scenes/Requirement.scene", ComponentMissingRequirementCode, DiagnosticSeverity::Error, followerId, "ValidatorFollower", "" },
				{ "Assets/Scenes/Unreadable.scene", AssetImportFailedCode, DiagnosticSeverity::Error, "", "", "" },
			} };
			for (const Expected& expected : expectations)
			{
				INFO(std::string(expected.File));
				const ProjectDiagnostic* diagnostic = FindFileDiagnostic(*report, expected.File, expected.Code);
				REQUIRE(diagnostic != nullptr);
				CHECK(diagnostic->Severity == expected.Severity);
				CHECK_FALSE(diagnostic->AutoFixable); // files that are not open are fixed by opening them (M6: file-edit commands)
				CHECK(diagnostic->Entity == expected.Entity);
				CHECK(diagnostic->Component == expected.Component);
				CHECK(diagnostic->Field == expected.Field);
				CHECK_FALSE(diagnostic->Hint.empty());
			}
		}

		TEST_CASE("ProjectValidator: a missing start scene is an error that cannot be fixed")
		{
			Test::EditorTestFixture fixture("ValidatorStartScene");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			Result<Scope<ProjectSettingsCommand>> settings =
				ProjectSettingsCommand::CreateFromPatch(editor, ParseValidatorJson(R"({"StartScene":"Assets/Scenes/Main.scene"})"), "Start");
			REQUIRE(settings.has_value());
			REQUIRE(editor.Execute(std::move(*settings)).has_value());
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* start = FindDiagnostic(*report, BuildStartSceneMissingCode);
			REQUIRE(start != nullptr);
			CHECK(start->Severity == DiagnosticSeverity::Error);
			CHECK_FALSE(start->AutoFixable);
			CHECK(report->ErrorCount >= 1);

			fixture.CreateAndOpenScene("Assets/Scenes/Main.scene");
			const Result<ValidationReport> after = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(after.has_value());
			CHECK(FindDiagnostic(*after, BuildStartSceneMissingCode) == nullptr);
		}

		TEST_CASE("ProjectValidator: validating needs an open project and, for the scene scope, an open scene")
		{
			Test::EditorTestFixture fixture("ValidatorState");
			CHECK(ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Project).error().GetCode() == ErrorCode::InvalidState);
			fixture.CreateAndOpenProject();
			CHECK(ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Scene).error().GetCode() == ErrorCode::InvalidState);
			CHECK(ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Project).has_value());
		}

		TEST_CASE("ProjectValidator: MapLoadCode follows ADR 0006 decision 35")
		{
			CHECK(ProjectValidator::MapLoadCode(SceneDuplicateIdCode) == EntityDuplicateIdCode);
			CHECK(ProjectValidator::MapLoadCode(SceneDanglingParentCode) == SceneInvalidHierarchyCode);
			CHECK(ProjectValidator::MapLoadCode(SceneParentCycleCode) == SceneInvalidHierarchyCode);
			CHECK(ProjectValidator::MapLoadCode(SceneDuplicateUniqueComponentCode) == "SCENE_DUPLICATE_UNIQUE_COMPONENT");
			CHECK(ProjectValidator::MapLoadCode(SceneNonCanonicalOrderCode) == "SCENE_NONCANONICAL_ORDER");
			CHECK(ProjectValidator::MapLoadCode(SceneInconsistentPrefabLinkCode) == "SCENE_INCONSISTENT_PREFAB_LINK");
			CHECK(ProjectValidator::MapLoadCode(SceneUnknownComponentCode).empty());
			CHECK(ProjectValidator::MapLoadCode(SceneUnknownKeyCode).empty());
			CHECK(ProjectValidator::MapLoadCode(SceneInvalidComponentCode).empty());
		}

		TEST_CASE("ProjectValidator: GetCodes lists the codes the validator reports, each once")
		{
			const std::span<const std::string_view> codes = ProjectValidator::GetCodes();
			// M4's 14 codes, M6's 11 (the asset codes but the runtime-only ASSET_UPLOAD_FAILED, and PREFAB_MISSING_ASSET), M8's
			// RENDER_LIGHT_LIMIT_EXCEEDED, M9's two render warnings, M11's 10 physics codes, M12's 2 audio codes, M13's 7,
			// M19's SCRIPT_COMPUTED_ASSET_LOAD, M20's PREFAB_CYCLE, M21's three sprite codes and 2D physics codes, its
			// TILEMAP_FRAME_OUT_OF_RANGE and its milestone review's SPRITE_FRAME_OUTSIDE_TEXTURE, M22's three UI codes, M23's
			// RENDER_POINT_SHADOW_BUDGET and two animation codes, M24's two graph codes, M26's PROBE_NOT_BAKED and two terrain
			// codes, M34's INPUT_INVALID_ACTION, M33's PARTICLE_FRAME_OUT_OF_RANGE and M30's two navigation codes; phase 6's
			// arrays of their own (M36's PhysicsSurfaceDiagnosticCodes, then M37's PhysicsJointDiagnosticCodes), and phase 7's (M41's
			// BoneAttachmentDiagnosticCodes, then M42's PlanarReflectionDiagnosticCodes), and phase 8's in train order (M43's
			// StaticSceneryDiagnosticCodes, then M44's PhysicsMassDiagnosticCodes and PhysicsVehicleDiagnosticCodes, then M45's
			// SkyDiagnosticCodes, then M47's WaterDiagnosticCodes), and phase 9's in train order (M52's
			// CameraTargetDiagnosticCodes last); M46's ASSET_LOD_INVALID, an asset code (Asset/AssetDiagnostic.h), counted in the
			// constant.
			CHECK(codes.size()
				== 60 + PhysicsDiagnosticCodes.size() + Physics2DDiagnosticCodes.size() + PhysicsSurfaceDiagnosticCodes.size() + PhysicsJointDiagnosticCodes.size()
					+ BoneAttachmentDiagnosticCodes.size() + PlanarReflectionDiagnosticCodes.size() + StaticSceneryDiagnosticCodes.size()
					+ PhysicsMassDiagnosticCodes.size() + PhysicsVehicleDiagnosticCodes.size() + SkyDiagnosticCodes.size()
					+ WaterDiagnosticCodes.size() + CameraTargetDiagnosticCodes.size());
			std::vector<std::string_view> sorted(codes.begin(), codes.end());
			std::sort(sorted.begin(), sorted.end());
			CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
			CHECK(std::find(codes.begin(), codes.end(), BuildSceneMissingCode) != codes.end());
			CHECK(std::find(codes.begin(), codes.end(), AssetImportFailedCode) != codes.end());
			// §13.7 order across the milestones merged in parallel (Docs/Decisions/0016-m8-m11-m12-integration.md decision 2):
			// the physics codes, then audio, then render, then build.
			const auto position = [&codes](std::string_view code)
			{
				return std::find(codes.begin(), codes.end(), code) - codes.begin();
			};
			CHECK(position(PhysicsLimitExceededCode) < position(AudioNoListenerCode));
			CHECK(position(PhysicsLimitExceededCode) + 1 == position("SCRIPT_COMPILE_ERROR"));
			CHECK(position("INPUT_UNKNOWN_ACTION") + 1 == position(AudioNoListenerCode));
			// The codes of later milestones are appended in landing order (Docs/Decisions/0028-backlog-program.md, the reservation
			// ledger): M19's after TEST_SUITE_INVALID, then M20's. Phase 2's milestones append their blocks after PREFAB_CYCLE in
			// landing order, so M22's codes come before or after M21's: M21's block is checked by its relative order and its
			// own chain only, never by an absolute neighbour or the last code, which a sibling's block can take (M22's C22.2
			// lesson; Docs/Decisions/0032-m21-contract.md decisions 12 and 30): the sprite codes, then the 2D physics codes, then
			// TILEMAP_FRAME_OUT_OF_RANGE, then the milestone review's SPRITE_FRAME_OUTSIDE_TEXTURE, one after another. M23, the
			// last lander, appends its block after its siblings' (Docs/Decisions/0034-m23-contract.md decisions 18 and 30): after
			// M22's, then its own chain, which ends the list.
			CHECK(position("TEST_SUITE_INVALID") + 1 == position(ScriptComputedAssetLoadCode));
			CHECK(position(ScriptComputedAssetLoadCode) + 1 == position(PrefabCycleCode));
			CHECK(position(PrefabCycleCode) < position(SpriteUnknownSortingLayerCode));
			CHECK(position(SpriteUnknownSortingLayerCode) + 1 == position(SpriteFrameOutOfRangeCode));
			CHECK(position(SpriteFrameOutOfRangeCode) + 1 == position(SpriteUnknownClipCode));
			CHECK(position(SpriteUnknownClipCode) + 1 == position(Physics2DMixedWorldsCode));
			CHECK(position(Physics2DMixedWorldsCode) + 1 == position(Physics2DOffPlaneCode));
			CHECK(position(Physics2DOffPlaneCode) + 1 == position(TilemapFrameOutOfRangeCode));
			CHECK(position(TilemapFrameOutOfRangeCode) + 1 == position(SpriteFrameOutsideTextureCode));
			// M22's block follows M21's, which landed first (Docs/Decisions/0033-m22-contract.md decisions 13 and 35, "Landing").
			CHECK(position(SpriteFrameOutsideTextureCode) + 1 == position("UI_ELEMENT_WITHOUT_CANVAS"));
			CHECK(position("UI_ELEMENT_WITHOUT_CANVAS") + 1 == position("UI_IMAGE_FRAME_OUT_OF_RANGE"));
			CHECK(position("UI_IMAGE_FRAME_OUT_OF_RANGE") + 1 == position("UI_WIDGET_PART_INVALID"));
			// M23's block follows M22's, at M23's landing (Docs/Decisions/0034-m23-contract.md, "Landing").
			CHECK(position("UI_WIDGET_PART_INVALID") + 1 == position(RenderPointShadowBudgetCode));
			CHECK(position(RenderPointShadowBudgetCode) + 1 == position(AnimationNoAnimatorCode));
			CHECK(position(AnimationNoAnimatorCode) + 1 == position(AnimationSkeletonMismatchCode));
			// Phase 3's blocks follow M23's in landing order (ADR 0028's phase-3 ledger): M24's graph codes right after M23's
			// (Docs/Decisions/0035-m24-contract.md decision 5), then M26's, which lands last (Docs/Decisions/0037-m26-contract.md
			// decision 9): PROBE_NOT_BAKED, then the terrain codes. Phase 5's follow in landing order (ADR 0042's ledger).
			CHECK(position(AnimationSkeletonMismatchCode) + 1 == position(GraphInvalidCode));
			CHECK(position(GraphInvalidCode) + 1 == position(GraphUnreachableNodeCode));
			CHECK(position(GraphUnreachableNodeCode) + 1 == position(ProbeNotBakedCode));
			CHECK(position(ProbeNotBakedCode) + 1 == position(TerrainNoHeightfieldCode));
			CHECK(position(TerrainNoHeightfieldCode) + 1 == position(TerrainSplatNotRawCode));
			// Phase 5's codes follow M26's in landing order (ADR 0042's phase 5 ledger): M34's INPUT_INVALID_ACTION
			// (Docs/Decisions/0049-m34-characters-input.md decision 7) after them, then M33's PARTICLE_FRAME_OUT_OF_RANGE
			// (Docs/Decisions/0048-m33-particle-look.md decision 9), and M30's two (Docs/Decisions/0045-m30-navigation.md
			// decision 9), the last lander's block ending the list.
			CHECK(position(TerrainSplatNotRawCode) + 1 == position("INPUT_INVALID_ACTION"));
			CHECK(position("INPUT_INVALID_ACTION") + 1 == position(ParticleFrameOutOfRangeCode));
			CHECK(position(ParticleFrameOutOfRangeCode) + 1 == position(NavMeshNotBakedCode));
			CHECK(position(NavMeshNotBakedCode) + 1 == position(NavMeshStaleCode));
			// Phase 6's codes follow phase 5's in landing order (ADR 0052's phase-6 ledger, the validation row): M36's
			// PHYSICS_SURFACE_UNUSED (Docs/Decisions/0053-m36-contact-surfaces.md decision 6) first, then M37's
			// PHYSICS_JOINT_INVALID (Docs/Decisions/0054-m37-joints.md decision 9), which lands after M36. Phase 7's follow (ADR 0058's
			// ledger): M41's ANIMATION_ATTACHMENT_INVALID (Docs/Decisions/0058-m41-bone-attachments.md decision 3), then M42's
			// RENDER_REFLECTION_INVALID (Docs/Decisions/0059-m42-planar-reflections.md, its ledger's validation row), which lands after
			// M41. Phase 8's follow in train order (ADR 0060's ledger): M43's SCENE_STATIC_MOVES
			// (Docs/Decisions/0061-m43-static-scenery.md decision 3), then M44's PHYSICS_MASS_UNUSED and PHYSICS_VEHICLE_INVALID
			// (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3), then M45's SKY_LIGHT_INVALID, SKY_ENVIRONMENT_IGNORED and
			// PROBE_NOT_RELIGHTABLE (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3), then M46's ASSET_LOD_INVALID
			// (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3I), then M47's WATER_INVALID,
			// WATER_WAVES_TOO_STEEP and PHYSICS_BUOYANCY_INVALID (Docs/Decisions/0065-m47-water.md decision 3); phase 9's in train
			// order, M52's RENDER_CAMERA_TARGET_INVALID and RENDER_LAYER_UNKNOWN
			// (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E) last, the last lander's block ending the list.
			CHECK(position(NavMeshStaleCode) + 1 == position(PhysicsSurfaceUnusedCode));
			CHECK(position(PhysicsSurfaceUnusedCode) + 1 == position(PhysicsJointInvalidCode));
			CHECK(position(PhysicsJointInvalidCode) + 1 == position(AnimationAttachmentInvalidCode));
			CHECK(position(AnimationAttachmentInvalidCode) + 1 == position(RenderReflectionInvalidCode));
			CHECK(position(RenderReflectionInvalidCode) + 1 == position(SceneStaticMovesCode));
			CHECK(position(SceneStaticMovesCode) + 1 == position(PhysicsMassUnusedCode));
			CHECK(position(PhysicsMassUnusedCode) + 1 == position(PhysicsVehicleInvalidCode));
			CHECK(position(PhysicsVehicleInvalidCode) + 1 == position(SkyLightInvalidCode));
			CHECK(position(SkyLightInvalidCode) + 1 == position(SkyEnvironmentIgnoredCode));
			CHECK(position(SkyEnvironmentIgnoredCode) + 1 == position(ProbeNotRelightableCode));
			CHECK(position(ProbeNotRelightableCode) + 1 == position(AssetLodInvalidCode));
			CHECK(position(AssetLodInvalidCode) + 1 == position(WaterInvalidCode));
			CHECK(position(WaterInvalidCode) + 1 == position(WaterWavesTooSteepCode));
			CHECK(position(WaterWavesTooSteepCode) + 1 == position(PhysicsBuoyancyInvalidCode));
			CHECK(position(PhysicsBuoyancyInvalidCode) + 1 == position(RenderCameraTargetInvalidCode));
			CHECK(position(RenderCameraTargetInvalidCode) + 1 == position(RenderLayerUnknownCode));
			CHECK(codes.back() == RenderLayerUnknownCode);
			CHECK(position(AudioNoListenerCode) + 1 == position(AudioMultiplePrimaryListenersCode));
			CHECK(position(AudioMultiplePrimaryListenersCode) < position(RenderLightLimitExceededCode));
			CHECK(position(RenderLightLimitExceededCode) < position(BuildStartSceneMissingCode));
		}

		TEST_CASE("ProjectValidator: the asset scan diagnostics are reported under their codes and fixed in one undo step")
		{
			Test::EditorTestFixture fixture("ValidatorAssetScan");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			// A copy-pasted texture pair (duplicate handle) and an orphan .meta, written outside the editor's knowledge.
			const std::string meta = R"({
	"Format": "AssetMeta",
	"Version": 1,
	"Handle": "1111222233334444",
	"Type": "Texture",
	"Importer": "Texture",
	"ImporterVersion": 1,
	"Settings": {
		"Usage": "Color",
		"GenerateMips": true
	},
	"SubAssets": []
}
)";
			WriteValidatorFile(editor, "Assets/A.png", "not decoded by the scan");
			WriteValidatorFile(editor, "Assets/A.png.meta", meta);
			WriteValidatorFile(editor, "Assets/B.png", "not decoded by the scan");
			WriteValidatorFile(editor, "Assets/B.png.meta", meta);
			WriteValidatorFile(editor, "Assets/Gone.png.meta", meta);
			REQUIRE(editor.GetAssets().Refresh().has_value());

			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* duplicate = FindFileDiagnostic(*report, "Assets/B.png.meta", AssetDuplicateHandleCode);
			REQUIRE(duplicate != nullptr);
			CHECK(duplicate->AutoFixable);
			CHECK(duplicate->Asset == "1111222233334444");
			const ProjectDiagnostic* orphan = FindFileDiagnostic(*report, "Assets/Gone.png.meta", AssetOrphanMetaCode);
			REQUIRE(orphan != nullptr);
			CHECK(orphan->Severity == DiagnosticSeverity::Warning);

			Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Project, { .All = true, .IdsOrCodes = {} });
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK(fixed->Fixed.size() == 2);
			CHECK(fixed->UndoIndex != 0);
			CHECK(FindDiagnostic(fixed->After, AssetDuplicateHandleCode) == nullptr);
			CHECK(FindDiagnostic(fixed->After, AssetOrphanMetaCode) == nullptr);
			// The orphan went to the trash, never deleted (§12.3); undo restores both files.
			REQUIRE(editor.GetHistory().Undo(editor).has_value());
			Result<ValidationReport> undone = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(undone.has_value());
			CHECK(FindDiagnostic(*undone, AssetDuplicateHandleCode) != nullptr);
			CHECK(FindDiagnostic(*undone, AssetOrphanMetaCode) != nullptr);
		}

		TEST_CASE("ProjectValidator: a .meta whose importer disagrees with its source is rewritten by the fix, keeping its handle")
		{
			Test::EditorTestFixture fixture("ValidatorTypeMismatch");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			// A material's .meta beside a texture (a .meta copied onto the wrong file): ASSET_TYPE_MISMATCH, an Error that
			// blocks play and export until the .meta names the Texture importer (§7.2, §7.3).
			const std::string meta = R"({
	"Format": "AssetMeta",
	"Version": 1,
	"Handle": "5555666677778888",
	"Type": "Material",
	"Importer": "Material",
	"ImporterVersion": 1,
	"Settings": null,
	"SubAssets": []
}
)";
			const auto projectPath = [](std::string_view relative)
			{
				Result<VfsPath> path = VfsPath::Create("project", relative);
				REQUIRE(path.has_value());
				return *path;
			};
			const auto readText = [&editor, &projectPath](std::string_view relative)
			{
				Result<Buffer> bytes = editor.GetVfs().ReadFile(projectPath(relative));
				REQUIRE(bytes.has_value());
				return std::string(AsStringView(*bytes));
			};
			// Written by another program; the refresh imports the new asset with the importer its .meta names, which fails.
			REQUIRE(editor.GetVfs().WriteFileAtomic(projectPath("Assets/Wood.png.meta"), AsBytes(meta)).has_value());
			REQUIRE(editor.GetVfs().WriteFileAtomic(projectPath("Assets/Wood.png"), Test::MakeTestPng(4, 4)).has_value());
			const Test::ExpectLog importFailure(LogLevel::Error, "ASSET_IMPORT_FAILED Assets/Wood.png");
			REQUIRE(editor.GetAssets().Refresh().has_value());

			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* mismatch = FindFileDiagnostic(*report, "Assets/Wood.png.meta", AssetTypeMismatchCode);
			REQUIRE(mismatch != nullptr);
			CHECK(mismatch->Severity == DiagnosticSeverity::Error);
			CHECK(mismatch->AutoFixable);

			Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Project, { .All = false, .IdsOrCodes = { std::string(AssetTypeMismatchCode) } });
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK(fixed->Fixed.size() == 1);
			CHECK(fixed->UndoIndex != 0);
			CHECK(FindDiagnostic(fixed->After, AssetTypeMismatchCode) == nullptr);
			// The Texture importer's .meta with the same handle and its complete default settings; the texture imports.
			const Result<AssetMetadata> rewritten = ParseAssetMetadata(readText("Assets/Wood.png.meta"));
			REQUIRE(rewritten.has_value());
			CHECK(rewritten->Handle == AssetHandle(0x5555666677778888ull));
			CHECK(rewritten->Type == AssetType::Texture);
			CHECK(rewritten->Importer == "Texture");
			REQUIRE(rewritten->Settings.Get().is_object());
			CHECK(rewritten->Settings.Get().contains("Usage"));
			CHECK(editor.GetAssets().Load(AssetHandle(0x5555666677778888ull)).has_value());

			// One undo step restores the old .meta.
			REQUIRE(editor.GetHistory().Undo(editor).has_value());
			CHECK(readText("Assets/Wood.png.meta") == meta);
		}

		TEST_CASE("ProjectValidator: a reference to an unregistered asset is ASSET_MISSING")
		{
			// The render validation scan resolves the same missing mesh to its CPU placeholder and logs it once.
			const Test::ExpectLog missingMesh(LogLevel::Error, "ASSET_MISSING: asset 7777000077770000");
			Test::EditorTestFixture fixture("ValidatorAssetMissing");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Add Renderer");
				Entity entity = editor.GetScene().CreateEntity("Box");
				REQUIRE(ComponentAccess::AddComponent(entity, "MeshRenderer", nullptr).has_value());
				REQUIRE(ComponentAccess::PatchComponentJson(entity, "MeshRenderer", ParseValidatorJson(R"({"Mesh": "7777000077770000"})")).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			const ProjectDiagnostic* missing = FindDiagnostic(*report, AssetMissingCode);
			REQUIRE(missing != nullptr);
			CHECK(missing->Severity == DiagnosticSeverity::Error);
			CHECK(missing->Component == "MeshRenderer");
			CHECK(missing->Field == "Mesh");
			CHECK(missing->Asset == "7777000077770000");
			CHECK(missingMesh.GetMatchCount() == 1);
			// A built-in reference is never missing.
			{
				SceneEdit edit(editor, "Use Cube");
				REQUIRE(ComponentAccess::PatchComponentJson(editor.GetScene().FindEntityByPath("/Box"), "MeshRenderer",
					ParseValidatorJson(R"({"Mesh": "0000000000000101"})"))
						.has_value());
				REQUIRE(edit.Commit().has_value());
			}
			Result<ValidationReport> fixedReport = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(fixedReport.has_value());
			CHECK(FindDiagnostic(*fixedReport, AssetMissingCode) == nullptr);
		}

		// M18 (Docs/Decisions/0029-m18-contract.md decision 17): a sprite sheet's texture reference is checked as a material's.
		TEST_CASE("ProjectValidator: a sprite sheet's texture that is missing or not a texture is ASSET_MISSING or ASSET_TYPE_MISMATCH")
		{
			Test::EditorTestFixture fixture("ValidatorSpriteSheet");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const auto meta = [](std::string_view handle, std::string_view type)
			{
				return std::format(R"({{"Format": "AssetMeta", "Version": 1, "Handle": "{}", "Type": "{}", "Importer": "{}", "ImporterVersion": 1, "Settings": null, "SubAssets": []}})",
					handle, type, type);
			};
			const auto sheet = [](std::string_view texture)
			{
				return std::format(R"({{"Format": "SpriteSheet", "Version": 1, "Texture": "{}", "Frames": [{{"Rect": {{"Width": 4, "Height": 4}}}}], "Clips": []}})", texture);
			};
			WriteValidatorFile(editor, "Assets/Red.material", R"({"Format": "Material", "Version": 1})");
			WriteValidatorFile(editor, "Assets/Red.material.meta", meta("5b5e0000000000a1", "Material"));
			WriteValidatorFile(editor, "Assets/Missing.spritesheet", sheet("7777000077770001"));
			WriteValidatorFile(editor, "Assets/Missing.spritesheet.meta", meta("5b5e0000000000a2", "SpriteSheet"));
			WriteValidatorFile(editor, "Assets/Wrong.spritesheet", sheet("5b5e0000000000a1"));
			WriteValidatorFile(editor, "Assets/Wrong.spritesheet.meta", meta("5b5e0000000000a3", "SpriteSheet"));
			REQUIRE(editor.GetAssets().Refresh().has_value());

			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* missing = FindFileDiagnostic(*report, "Assets/Missing.spritesheet", AssetMissingCode);
			REQUIRE(missing != nullptr);
			CHECK(missing->Severity == DiagnosticSeverity::Error);
			CHECK(missing->Field == "Texture");
			CHECK(missing->Asset == "7777000077770001");
			const ProjectDiagnostic* mismatch = FindFileDiagnostic(*report, "Assets/Wrong.spritesheet", AssetTypeMismatchCode);
			REQUIRE(mismatch != nullptr);
			CHECK(mismatch->Field == "Texture");
			CHECK(mismatch->Asset == "5b5e0000000000a1");
			CHECK(FindFileDiagnostic(*report, "Assets/Wrong.spritesheet", AssetMissingCode) == nullptr);
			CHECK(FindFileDiagnostic(*report, "Assets/Missing.spritesheet", AssetTypeMismatchCode) == nullptr);
		}

		// Docs/Decisions/0032-m21-contract.md decision 23: a tilemap's palette sheets are checked as a sprite sheet's texture is,
		// each reported on the tilemap's file at its Palette field and naming the sheet (the validator's rule for a reference in
		// an array); a null Sheet is valid (it draws nothing) and is not reported.
		TEST_CASE("ProjectValidator: a tilemap's palette sheet that is missing or not a sprite sheet is ASSET_MISSING or ASSET_TYPE_MISMATCH")
		{
			Test::EditorTestFixture fixture("ValidatorTilemapSheets");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const auto meta = [](std::string_view handle, std::string_view type)
			{
				return std::format(R"({{"Format": "AssetMeta", "Version": 1, "Handle": "{}", "Type": "{}", "Importer": "{}", "ImporterVersion": 1, "Settings": null, "SubAssets": []}})",
					handle, type, type);
			};
			// A palette of a null entry, then the entry `sheet` names.
			const auto tilemap = [](std::string_view sheet)
			{
				return std::format(R"({{"Format": "Tilemap", "Version": 1, "CellSize": [1, 1], "ChunkSize": 1, "Palette": [{{"Sheet": null, "Frame": 0, "Solid": true}},
					{{"Sheet": {}, "Frame": 0, "Solid": true}}], "Chunks": [{{"X": 0, "Y": 0, "Tiles": [2]}}]}})",
					sheet);
			};
			WriteValidatorFile(editor, "Assets/Red.material", R"({"Format": "Material", "Version": 1})");
			WriteValidatorFile(editor, "Assets/Red.material.meta", meta("5b5e0000000000b1", "Material"));
			WriteValidatorFile(editor, "Assets/Tiles.spritesheet", R"({"Format": "SpriteSheet", "Version": 1, "Texture": null, "Frames": [{"Rect": {"Width": 4, "Height": 4}}], "Clips": []})");
			WriteValidatorFile(editor, "Assets/Tiles.spritesheet.meta", meta("5b5e0000000000b2", "SpriteSheet"));
			WriteValidatorFile(editor, "Assets/Missing.tilemap", tilemap("\"7777000077770002\""));
			WriteValidatorFile(editor, "Assets/Missing.tilemap.meta", meta("5b5e0000000000b3", "Tilemap"));
			WriteValidatorFile(editor, "Assets/Wrong.tilemap", tilemap("\"5b5e0000000000b1\""));
			WriteValidatorFile(editor, "Assets/Wrong.tilemap.meta", meta("5b5e0000000000b4", "Tilemap"));
			WriteValidatorFile(editor, "Assets/Fine.tilemap", tilemap("\"5b5e0000000000b2\""));
			WriteValidatorFile(editor, "Assets/Fine.tilemap.meta", meta("5b5e0000000000b5", "Tilemap"));
			WriteValidatorFile(editor, "Assets/Blank.tilemap", tilemap("null"));
			WriteValidatorFile(editor, "Assets/Blank.tilemap.meta", meta("5b5e0000000000b6", "Tilemap"));
			REQUIRE(editor.GetAssets().Refresh().has_value());

			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* missing = FindFileDiagnostic(*report, "Assets/Missing.tilemap", AssetMissingCode);
			REQUIRE(missing != nullptr);
			CHECK(missing->Severity == DiagnosticSeverity::Error);
			CHECK(missing->Field == "Palette");
			CHECK(missing->Asset == "7777000077770002");
			const ProjectDiagnostic* mismatch = FindFileDiagnostic(*report, "Assets/Wrong.tilemap", AssetTypeMismatchCode);
			REQUIRE(mismatch != nullptr);
			CHECK(mismatch->Severity == DiagnosticSeverity::Error);
			CHECK(mismatch->Field == "Palette");
			CHECK(mismatch->Asset == "5b5e0000000000b1");
			// Each file gets only its own code, and a palette of a sprite sheet and null entries gets none.
			CHECK(FindFileDiagnostic(*report, "Assets/Wrong.tilemap", AssetMissingCode) == nullptr);
			CHECK(FindFileDiagnostic(*report, "Assets/Missing.tilemap", AssetTypeMismatchCode) == nullptr);
			for (const std::string_view file : { std::string_view("Assets/Fine.tilemap"), std::string_view("Assets/Blank.tilemap") })
			{
				CAPTURE(file);
				CHECK(FindFileDiagnostic(*report, file, AssetMissingCode) == nullptr);
				CHECK(FindFileDiagnostic(*report, file, AssetTypeMismatchCode) == nullptr);
			}
		}

		// M21's milestone review: a sprite sheet's frame past its texture's size is reported on the sheet, and a tilemap's palette
		// entry naming it on the tilemap, once each, as SPRITE_FRAME_OUTSIDE_TEXTURE; the texture's size is its imported data's.
		TEST_CASE("ProjectValidator: a sprite sheet frame past its texture, and a tilemap entry naming it, are SPRITE_FRAME_OUTSIDE_TEXTURE")
		{
			Test::EditorTestFixture fixture("ValidatorFrameOutsideTexture");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const auto meta = [](std::string_view handle, std::string_view type)
			{
				return std::format(R"({{"Format": "AssetMeta", "Version": 1, "Handle": "{}", "Type": "{}", "Importer": "{}", "ImporterVersion": 1, "Settings": null, "SubAssets": []}})",
					handle, type, type);
			};
			// The 16 x 16 built-in SpriteSquare texture: frame 0 covers it, frame 1, 16 x 16 texels at (8, 8), ends at (24, 24).
			WriteValidatorFile(editor, "Assets/Tiles.spritesheet",
				std::format(R"({{"Format": "SpriteSheet", "Version": 1, "Texture": "{}", "Frames": [{{"Rect": {{"X": 0, "Y": 0, "Width": 16, "Height": 16}}}},
					{{"Rect": {{"X": 8, "Y": 8, "Width": 16, "Height": 16}}}}], "Clips": []}})",
					BuiltinAssetHandles::SpriteSquareTexture.ToString()));
			WriteValidatorFile(editor, "Assets/Tiles.spritesheet.meta", meta("5b5e0000000000c1", "SpriteSheet"));
			WriteValidatorFile(editor, "Assets/Level.tilemap",
				R"({"Format": "Tilemap", "Version": 1, "CellSize": [1, 1], "ChunkSize": 1, "Palette": [{"Sheet": "5b5e0000000000c1", "Frame": 0, "Solid": true},
					{"Sheet": "5b5e0000000000c1", "Frame": 1, "Solid": true}], "Chunks": [{"X": 0, "Y": 0, "Tiles": [1]}, {"X": 1, "Y": 0, "Tiles": [2]}]})");
			WriteValidatorFile(editor, "Assets/Level.tilemap.meta", meta("5b5e0000000000c2", "Tilemap"));
			REQUIRE(editor.GetAssets().Refresh().has_value());

			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* frame = FindFileDiagnostic(*report, "Assets/Tiles.spritesheet", SpriteFrameOutsideTextureCode);
			REQUIRE(frame != nullptr);
			CHECK(frame->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(frame->AutoFixable);
			CHECK(frame->Field == "Frames[1].Rect");
			CHECK(frame->Asset == "5b5e0000000000c1");
			const ProjectDiagnostic* entry = FindFileDiagnostic(*report, "Assets/Level.tilemap", SpriteFrameOutsideTextureCode);
			REQUIRE(entry != nullptr);
			CHECK(entry->Severity == DiagnosticSeverity::Warning);
			CHECK(entry->Field == "Palette[1].Frame");
			CHECK(entry->Asset == "5b5e0000000000c2");
			// Frame 0 and palette entry 0 lie inside the texture: one diagnostic on each file.
			const auto reported = std::ranges::count_if(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.Code == SpriteFrameOutsideTextureCode;
			});
			CHECK(reported == 2);
		}

		TEST_CASE("ProjectValidator: an instance of an unregistered prefab is PREFAB_MISSING_ASSET")
		{
			Test::EditorTestFixture fixture("ValidatorPrefabMissing");
			fixture.CreateAndOpenProject();
			Result<std::string> scene = Test::ReadTestDataText("Scenes/AllComponents.scene");
			REQUIRE(scene.has_value());
			// AllComponents.scene holds a prefab instance whose prefab asset this project does not have.
			WriteValidatorFile(fixture.GetEditor(), "Assets/Scenes/Instances.scene", *scene);
			Result<ValidationReport> report = ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			const ProjectDiagnostic* missing = FindFileDiagnostic(*report, "Assets/Scenes/Instances.scene", PrefabMissingAssetCode);
			REQUIRE(missing != nullptr);
			CHECK(missing->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(missing->AutoFixable);
		}

		// Docs/Decisions/0031-m20-contract.md decision 8: PREFAB_CYCLE is an error on each prefab on a nesting cycle. A.prefab
		// and B.prefab nest each other, and C.prefab nests A without being on the cycle, so A and B are reported and C is not.
		TEST_CASE("ProjectValidator: PREFAB_CYCLE is reported on each prefab of a cycle and not on a prefab nesting it")
		{
			Test::EditorTestFixture fixture("ValidatorPrefabCycleOfTwo");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			// `name`.prefab with root `root` and one child `inner`, an instance of the prefab `nested` whose root is `nestedRoot`.
			const auto write = [&editor](std::string_view name, std::string_view handle, std::string_view root, std::string_view inner,
								   std::string_view nested, std::string_view nestedRoot)
			{
				constexpr std::string_view Transform = R"("Transform": { "Translation": [0, 0, 0], "Rotation": [0, 0, 0, 1], "Scale": [1, 1, 1] })";
				WriteValidatorFile(editor, std::format("Assets/Prefabs/{}.prefab", name),
					std::format(R"({{ "Format": "Prefab", "Version": 1, "Name": "{0}", "Root": "{1}", "ComponentVersions": {{ "Transform": 1, "Prefab": 2, "PrefabLink": 1 }}, "Entities": [
	{{ "ID": "{1}", "Name": "{0}", "Parent": null, "Active": true, "Tags": [], "Components": {{ {5} }} }},
	{{ "ID": "{2}", "Name": "Inner", "Parent": "{1}", "Active": true, "Tags": [], "Components": {{ {5}, "Prefab": {{ "Prefab": "{3}", "Overrides": [] }},
		"PrefabLink": {{ "PrefabEntityID": "{4}", "InstanceRoot": "{2}", "OuterPrefabEntityID": null }} }} }} ] }}
)",
						name, root, inner, nested, nestedRoot, Transform));
				WriteValidatorFile(editor, std::format("Assets/Prefabs/{}.prefab.meta", name),
					std::format(R"({{ "Format": "AssetMeta", "Version": 1, "Handle": "{}", "Type": "Prefab", "Importer": "Prefab", "ImporterVersion": 1, "Settings": null, "SubAssets": [] }})",
						handle));
			};
			write("A", "3a7e00000000a001", "00000000000000a1", "00000000000000a2", "3a7e00000000b001", "00000000000000b1");
			write("B", "3a7e00000000b001", "00000000000000b1", "00000000000000b2", "3a7e00000000a001", "00000000000000a1");
			write("C", "3a7e00000000c001", "00000000000000c1", "00000000000000c2", "3a7e00000000a001", "00000000000000a1");
			REQUIRE(editor.GetAssets().Refresh().has_value());

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			std::vector<std::string> files;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != "PREFAB_CYCLE")
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Error);
				files.push_back(diagnostic.File);
			}
			std::ranges::sort(files);
			CHECK(files == std::vector<std::string>{ "Assets/Prefabs/A.prefab", "Assets/Prefabs/B.prefab" });
		}

		// Docs/Decisions/0033-m22-contract.md decision 13 (the W22.1 review: the fixtures check only which codes a project
		// reports): each faulty element is named once, at its entity and component, and valid UI stays quiet: an element
		// reached through a grouping entity without a UiRect, one below a nested canvas, an image at its sheet's last frame
		// and a plain image (a null sheet) whatever its Frame.
		TEST_CASE("ProjectValidator: UI_ELEMENT_WITHOUT_CANVAS and UI_IMAGE_FRAME_OUT_OF_RANGE name the element and stay quiet for valid UI")
		{
			Test::EditorTestFixture fixture("ValidatorUi");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			// Plain.spritesheet: three frames, no texture.
			Result<std::string> sheet = Test::ReadTestDataText("Assets/SpriteSheets/Plain.spritesheet");
			REQUIRE(sheet.has_value());
			WriteValidatorFile(editor, "Assets/Ui/Plain.spritesheet", *sheet);
			WriteValidatorFile(editor, "Assets/Ui/Plain.spritesheet.meta",
				R"({"Format": "AssetMeta", "Version": 1, "Handle": "3a7e000000000009", "Type": "SpriteSheet", "Importer": "SpriteSheet", "ImporterVersion": 1, "Settings": null, "SubAssets": []})");
			REQUIRE(editor.GetAssets().Refresh().has_value());

			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "UI");
				// `name` below `parent` (the scene root when invalid) with `components`, each added with its JSON in order.
				const auto add = [&scene](std::string_view name, Entity parent, std::initializer_list<std::pair<std::string_view, std::string_view>> components)
				{
					const Entity entity = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
					for (const auto& [component, json] : components)
					{
						const Json value = ParseValidatorJson(json);
						const Status added = ComponentAccess::AddComponent(entity, component, &value);
						REQUIRE_MESSAGE(added.has_value(), added.error().ToString());
					}
					return entity;
				};
				const Entity hud = add("Hud", Entity(), { { "UiCanvas", "{}" } });
				const Entity group = add("Group", hud, {});
				add("LastFrame", group, { { "UiRect", "{}" }, { "UiImage", R"({"Sheet": "3a7e000000000009", "Frame": 2})" } });
				const Entity panel = add("Panel", hud, { { "UiRect", "{}" } });
				const Entity inner = add("Inner", panel, { { "UiCanvas", "{}" } });
				add("Plain", inner, { { "UiRect", "{}" }, { "UiImage", R"({"Frame": 7})" } });
				add("PastLast", hud, { { "UiRect", "{}" }, { "UiImage", R"({"Sheet": "3a7e000000000009", "Frame": 3})" } });
				const Entity loose = add("Loose", Entity(), {});
				add("Stray", loose, { { "UiRect", "{}" }, { "UiText", R"({"Text": "Score"})" } });
				REQUIRE(edit.Commit().has_value());
			}

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			std::vector<const ProjectDiagnostic*> found;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code.starts_with("UI_"))
					found.push_back(&diagnostic);
			}
			REQUIRE(found.size() == 2);
			const ProjectDiagnostic* withoutCanvas = FindDiagnostic(*report, "UI_ELEMENT_WITHOUT_CANVAS");
			REQUIRE(withoutCanvas != nullptr);
			CHECK(withoutCanvas->Severity == DiagnosticSeverity::Warning);
			CHECK(withoutCanvas->File == "Assets/Scenes/Main.scene");
			CHECK(withoutCanvas->Entity == scene.FindEntityByPath("/Loose/Stray").GetUUID().ToString());
			CHECK(withoutCanvas->Component == "UiRect");
			CHECK(withoutCanvas->Field.empty());
			CHECK_FALSE(withoutCanvas->AutoFixable);
			const ProjectDiagnostic* frame = FindDiagnostic(*report, "UI_IMAGE_FRAME_OUT_OF_RANGE");
			REQUIRE(frame != nullptr);
			CHECK(frame->Severity == DiagnosticSeverity::Warning);
			CHECK(frame->File == "Assets/Scenes/Main.scene");
			CHECK(frame->Entity == scene.FindEntityByPath("/Hud/PastLast").GetUUID().ToString());
			CHECK(frame->Component == "UiImage");
			CHECK(frame->Field == "Frame");
			CHECK_FALSE(frame->AutoFixable);
		}

		// M22 C22.2 (Docs/Decisions/0033-m22-contract.md decision 35; stream B, the review's m9): a widget part (a UiToggle's
		// Graphic, a UiSlider's Fill or Handle, a UiScrollView's Content, and C22.3's UiTextInput TextElement and Placeholder,
		// decision 53) that is not a UI element below its widget in the same canvas is named once, at its widget's entity,
		// component and field; valid parts and null parts stay quiet.
		TEST_CASE("ProjectValidator: UI_WIDGET_PART_INVALID names each widget part that is not an element below its widget and stays quiet for valid parts")
		{
			Test::EditorTestFixture fixture("ValidatorUiParts");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "UI parts");
				const auto add = [&scene](std::string_view name, Entity parent, std::string_view component, const std::string& json)
				{
					const Entity entity = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
					if (!component.empty())
					{
						const Json value = ParseValidatorJson(json);
						const Status added = ComponentAccess::AddComponent(entity, component, &value);
						REQUIRE_MESSAGE(added.has_value(), added.error().ToString());
					}
					return entity;
				};
				const auto addWidget = [](Entity entity, std::string_view component, const std::string& json)
				{
					const Json value = ParseValidatorJson(json);
					const Status added = ComponentAccess::AddComponent(entity, component, &value);
					REQUIRE_MESSAGE(added.has_value(), added.error().ToString());
				};
				const Entity hud = add("Hud", Entity(), "UiCanvas", "{}");
				const Entity other = add("Other", Entity(), "UiCanvas", "{}");
				const Entity elsewhere = add("Elsewhere", other, "UiRect", "{}");
				const Entity loose = add("Loose", Entity(), "", "");
				const Entity panel = add("Panel", hud, "UiRect", "{}");
				// Faulty: a Graphic in another canvas, a Fill that is the slider's parent element, a Handle that is no element.
				const Entity toggle = add("Toggle", panel, "UiRect", "{}");
				addWidget(toggle, "UiToggle", std::format(R"({{"Graphic": "{}"}})", elsewhere.GetUUID().ToString()));
				const Entity slider = add("Slider", panel, "UiRect", "{}");
				addWidget(slider, "UiSlider", std::format(R"({{"Fill": "{}", "Handle": "{}"}})", panel.GetUUID().ToString(), loose.GetUUID().ToString()));
				// Quiet: a toggle whose Graphic is its child, a slider whose parts are its children, a scroll view without content.
				const Entity valid = add("Valid", hud, "UiRect", "{}");
				const Entity check = add("Check", valid, "UiRect", "{}");
				addWidget(valid, "UiToggle", std::format(R"({{"Graphic": "{}"}})", check.GetUUID().ToString()));
				const Entity volume = add("Volume", hud, "UiRect", "{}");
				const Entity fill = add("Fill", volume, "UiRect", "{}");
				const Entity handle = add("Handle", volume, "UiRect", "{}");
				addWidget(volume, "UiSlider", std::format(R"({{"Fill": "{}", "Handle": "{}"}})", fill.GetUUID().ToString(), handle.GetUUID().ToString()));
				const Entity scroll = add("Scroll", hud, "UiRect", "{}");
				addWidget(scroll, "UiScrollView", "{}");
				// Faulty: a scroll view whose Content is an element of its canvas outside it. Quiet: a toggle whose Graphic names
				// no entity, which is ENTITY_DANGLING_REFERENCE's.
				const Entity list = add("List", hud, "UiRect", "{}");
				addWidget(list, "UiScrollView", std::format(R"({{"Content": "{}"}})", panel.GetUUID().ToString()));
				const Entity dangling = add("Dangling", hud, "UiRect", "{}");
				addWidget(dangling, "UiToggle", R"({"Graphic": "7e57000000000123"})");
				// C22.3. Faulty: a text input whose TextElement is in another canvas and whose Placeholder is the input itself.
				// Quiet: a text input whose two parts are its children.
				const Entity strayInput = add("Field", hud, "UiRect", "{}");
				addWidget(strayInput, "UiTextInput",
					std::format(R"({{"TextElement": "{}", "Placeholder": "{}"}})", elsewhere.GetUUID().ToString(), strayInput.GetUUID().ToString()));
				const Entity validInput = add("Name", hud, "UiRect", "{}");
				const Entity shown = add("Shown", validInput, "UiRect", "{}");
				const Entity hint = add("Hint", validInput, "UiRect", "{}");
				addWidget(validInput, "UiTextInput",
					std::format(R"({{"TextElement": "{}", "Placeholder": "{}"}})", shown.GetUUID().ToString(), hint.GetUUID().ToString()));
				REQUIRE(edit.Commit().has_value());
			}

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			std::vector<std::string> found;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != "UI_WIDGET_PART_INVALID")
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK(diagnostic.File == "Assets/Scenes/Main.scene");
				CHECK_FALSE(diagnostic.AutoFixable);
				found.push_back(std::format("{} {}.{}", diagnostic.Entity, diagnostic.Component, diagnostic.Field));
			}
			std::ranges::sort(found);
			std::vector<std::string> expected = {
				std::format("{} UiToggle.Graphic", scene.FindEntityByPath("/Hud/Panel/Toggle").GetUUID().ToString()),
				std::format("{} UiSlider.Fill", scene.FindEntityByPath("/Hud/Panel/Slider").GetUUID().ToString()),
				std::format("{} UiSlider.Handle", scene.FindEntityByPath("/Hud/Panel/Slider").GetUUID().ToString()),
				std::format("{} UiScrollView.Content", scene.FindEntityByPath("/Hud/List").GetUUID().ToString()),
				std::format("{} UiTextInput.TextElement", scene.FindEntityByPath("/Hud/Field").GetUUID().ToString()),
				std::format("{} UiTextInput.Placeholder", scene.FindEntityByPath("/Hud/Field").GetUUID().ToString()),
			};
			std::ranges::sort(expected);
			CHECK(found == expected);
		}

		TEST_CASE("ProjectValidator: GetCodes lists the M6 asset codes")
		{
			const std::span<const std::string_view> codes = ProjectValidator::GetCodes();
			for (const std::string_view code : GetAssetDiagnosticCodes())
			{
				CAPTURE(std::string(code));
				const bool listed = std::find(codes.begin(), codes.end(), code) != codes.end();
				// Every asset code but the two of this process (the upload failure and the deferred environment bake) is a
				// validator code.
				CHECK(listed == (code != AssetUploadFailedCode && code != AssetBakeDeferredCode));
			}
			CHECK(std::find(codes.begin(), codes.end(), PrefabMissingAssetCode) != codes.end());
		}

		// World Tree brief 14 (§7.4): an editor without a graphics device (every test editor) defers the bake of a reflection
		// probe's environment that no cache holds. The probe is baked already, so its PROBE_NOT_BAKED says the bake is deferred
		// to an editor with a GPU and carries the GPU hint, never the hint to bake the lighting again, which cannot run here.
		TEST_CASE("ProjectValidator: in an editor without a GPU a reflection probe whose environment bake is deferred names the deferral and the GPU hint")
		{
			Test::EditorTestFixture fixture("ValidatorDeferredProbe");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const Result<Buffer> hdr = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Environments/Gradient.hdr"));
			REQUIRE_MESSAGE(hdr.has_value(), hdr.error().ToString());
			const Result<VfsPath> path = VfsPath::Create("project", "Assets/Lighting/Scenes/Main/Probe.hdr");
			REQUIRE(path.has_value());
			REQUIRE(editor.WriteProjectFile(*path, *hdr).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const AssetHandle data = editor.GetAssets().Resolve("Assets/Lighting/Scenes/Main/Probe.hdr").value_or(AssetHandle());
			REQUIRE(data.IsValid());
			ReflectionProbeComponent probe;
			probe.Data = TypedAssetHandle<AssetType::Environment>(data);
			editor.GetScene().CreateEntity("Probe").AddComponent<ReflectionProbeComponent>(std::move(probe));

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* deferred = FindDiagnostic(*report, ProbeNotBakedCode);
			REQUIRE(deferred != nullptr);
			CHECK(deferred->Severity == DiagnosticSeverity::Warning);
			CHECK(deferred->Message.contains("deferred"));
			CHECK(deferred->Hint == EnvironmentImporter::GpuHint);
			// The deferral is no asset error (ASSET_BAKE_DEFERRED is no project.validate code).
			CHECK(FindDiagnostic(*report, AssetImportFailedCode) == nullptr);
			CHECK(FindDiagnostic(*report, AssetBakeDeferredCode) == nullptr);
		}

		TEST_CASE("ProjectValidator: more lights than the renderer shades per view is RENDER_LIGHT_LIMIT_EXCEEDED, a warning without a fix")
		{
			// M8 (§13.7; Docs/Decisions/0013-m8-decisions.md decision 7): the scene's effectively enabled lights are counted.
			Test::EditorTestFixture fixture("ValidatorLightLimit");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Lights");
				for (uint32_t index = 0; index < DefaultMaxShadedLights; ++index)
					REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Light"), "PointLight", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			CHECK(FindDiagnostic(*report, RenderLightLimitExceededCode) == nullptr); // exactly the limit is fine
			UUID sunId;
			{
				SceneEdit edit(editor, "One more");
				const Entity sun = scene.CreateEntity("Sun");
				sunId = sun.GetUUID();
				REQUIRE(ComponentAccess::AddComponent(sun, "DirectionalLight", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* limit = FindDiagnostic(*report, RenderLightLimitExceededCode);
			REQUIRE(limit != nullptr);
			CHECK(limit->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(limit->AutoFixable);
			CHECK(limit->File == "Assets/Scenes/Main.scene");
			CHECK(limit->Entity.empty());
			CHECK(limit->Message.contains("257"));
			const std::span<const std::string_view> codes = ProjectValidator::GetCodes();
			CHECK(std::find(codes.begin(), codes.end(), RenderLightLimitExceededCode) != codes.end());

			// An inactive entity's light is not effectively enabled, so it does not count.
			{
				SceneEdit edit(editor, "Disable one");
				const Entity sun = scene.FindEntityByID(sunId);
				REQUIRE(sun.IsValid());
				sun.SetActive(false);
				REQUIRE(edit.Commit().has_value());
			}
			report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			CHECK(FindDiagnostic(*report, RenderLightLimitExceededCode) == nullptr);
		}

		// M29 (Docs/Decisions/0044-m29-light-limits.md decision 6): the scene's lights are counted against the project's
		// Rendering.MaxShadedLights, whatever it is set to.
		TEST_CASE("ProjectValidator: the light limit follows the project's MaxShadedLights")
		{
			Test::EditorTestFixture fixture("ValidatorLightCap");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Lights");
				for (uint32_t index = 0; index < 600; ++index)
					REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Light"), "PointLight", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const auto setCap = [&editor](uint32_t cap)
			{
				auto command = ProjectSettingsCommand::CreateFromPatch(editor, Json{ { "Rendering", Json{ { "MaxShadedLights", cap } } } }, "Light cap");
				REQUIRE(command.has_value());
				REQUIRE(editor.Execute(std::move(*command)).has_value());
				REQUIRE(editor.GetProject().GetSettings().Rendering.MaxShadedLights == cap);
			};
			for (const uint32_t cap : { 256U, 512U })
			{
				CAPTURE(cap);
				setCap(cap);
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
				REQUIRE(report.has_value());
				const ProjectDiagnostic* limit = FindDiagnostic(*report, RenderLightLimitExceededCode);
				REQUIRE(limit != nullptr);
				CHECK(limit->Message.contains("600"));
				CHECK(limit->Message.contains(std::to_string(cap)));
			}
			for (const uint32_t cap : { 1024U, 2048U })
			{
				CAPTURE(cap);
				setCap(cap);
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
				REQUIRE(report.has_value());
				CHECK(FindDiagnostic(*report, RenderLightLimitExceededCode) == nullptr);
			}
			// A value outside the four is refused before it reaches the project.
			CHECK_FALSE(ProjectSettingsCommand::CreateFromPatch(editor, Json{ { "Rendering", Json{ { "MaxShadedLights", 300 } } } }, "Bad cap").has_value());
		}

		TEST_CASE("ProjectValidator: render warnings have stable IDs and no automatic fixes")
		{
			Test::EditorTestFixture fixture;
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene("Assets/Scenes/Dark.scene");
			EditorContext& editor = fixture.GetEditor();
			editor.GetScene().CreateEntity("Environment").AddComponent<EnvironmentComponent>().FallbackColor = glm::vec3(0.0f);
			editor.GetScene().CreateEntity("Cube").AddComponent<MeshRendererComponent>().Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			REQUIRE(SceneSerializer::SaveToFile(editor.GetScene(), editor.GetVfs(), *editor.GetScenePath()));
			const auto openDark = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(openDark);
			const auto dark = std::ranges::find(openDark->Diagnostics, RenderNoLightingCode, &ProjectDiagnostic::Code);
			REQUIRE(dark != openDark->Diagnostics.end());
			const std::string darkId = dark->Id;
			fixture.CreateAndOpenScene("Assets/Scenes/Spots.scene");
			for (uint32_t light = 0; light < MaxSpotShadowLights + 1; ++light)
				editor.GetScene().CreateEntity("Spot").AddComponent<SpotLightComponent>().CastShadows = true;
			const auto before = SceneSerializer::ToJson(editor.GetScene());
			REQUIRE(before);
			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Project);
			const auto repeated = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report);
			REQUIRE(repeated);
			for (std::string_view code : { RenderNoLightingCode, RenderSpotShadowBudgetCode })
			{
				const auto found = std::ranges::find(report->Diagnostics, code, &ProjectDiagnostic::Code);
				const auto again = std::ranges::find(repeated->Diagnostics, code, &ProjectDiagnostic::Code);
				REQUIRE(found != report->Diagnostics.end());
				REQUIRE(again != repeated->Diagnostics.end());
				CHECK(found->Id == again->Id);
				CHECK(found->Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(found->AutoFixable);
				CHECK(found->Entity.empty());
				CHECK(found->File == (code == RenderNoLightingCode ? "Assets/Scenes/Dark.scene" : "Assets/Scenes/Spots.scene"));
				if (code == RenderNoLightingCode)
					CHECK(found->Id == darkId);
			}
			const auto fixed = ProjectValidator::Fix(editor, ValidationScope::Project,
				{ .IdsOrCodes = { std::string(RenderNoLightingCode), std::string(RenderSpotShadowBudgetCode) } });
			REQUIRE(fixed);
			CHECK(fixed->Fixed.empty());
			CHECK(fixed->UndoIndex == 0);
			CHECK(editor.GetHistory().GetUndoCount() == undoCount);
			const auto after = SceneSerializer::ToJson(editor.GetScene());
			REQUIRE(after);
			CHECK(*before == *after);
		}

		// M23 (R-PLS; Docs/Decisions/0034-m23-contract.md decision 18): a scene whose enabled shadow-casting point lights
		// outnumber what one view shadows (MaxPointShadowLights: 16 since M29) is warned once, without a fix; a point light without
		// CastShadows or on an inactive entity does not count.
		TEST_CASE("ProjectValidator: more shadow-casting point lights than a view shadows is RENDER_POINT_SHADOW_BUDGET, a warning without a fix")
		{
			Test::EditorTestFixture fixture("ValidatorPointShadowBudget");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			for (uint32_t light = 0; light < MaxPointShadowLights; ++light)
				scene.CreateEntity("Bulb").AddComponent<PointLightComponent>().CastShadows = true;
			scene.CreateEntity("Unshadowed").AddComponent<PointLightComponent>();
			Entity inactive = scene.CreateEntity("Inactive");
			inactive.AddComponent<PointLightComponent>().CastShadows = true;
			inactive.SetActive(false);
			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			CHECK(FindDiagnostic(*report, RenderPointShadowBudgetCode) == nullptr); // exactly the budget is fine

			scene.CreateEntity("Bulb").AddComponent<PointLightComponent>().CastShadows = true;
			const size_t undoCount = editor.GetHistory().GetUndoCount();
			report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			const ProjectDiagnostic* budget = FindDiagnostic(*report, RenderPointShadowBudgetCode);
			REQUIRE(budget != nullptr);
			CHECK(budget->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(budget->AutoFixable);
			CHECK(budget->File == "Assets/Scenes/Main.scene");
			CHECK(budget->Entity.empty());
			const Result<ValidationReport> repeated = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(repeated.has_value());
			const ProjectDiagnostic* again = FindDiagnostic(*repeated, RenderPointShadowBudgetCode);
			REQUIRE(again != nullptr);
			CHECK(again->Id == budget->Id);
			const auto fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, { .IdsOrCodes = { std::string(RenderPointShadowBudgetCode) } });
			REQUIRE(fixed);
			CHECK(fixed->Fixed.empty());
			CHECK(editor.GetHistory().GetUndoCount() == undoCount);
		}

		TEST_CASE("ProjectValidator: an invalid illumination scan returns its error with the scene path")
		{
			Test::EditorTestFixture fixture;
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			fixture.GetEditor().GetScene().CreateEntity("Environment").AddComponent<EnvironmentComponent>().Intensity = std::numeric_limits<float>::quiet_NaN();
			const auto report = ProjectValidator::Validate(fixture.GetEditor(), ValidationScope::Scene);
			REQUIRE_FALSE(report);
			CHECK(report.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(report.error().ToString().contains("Assets/Scenes/Main.scene"));
		}

		TEST_CASE("ProjectValidator: Basic3D illumination has no render errors or false lighting warning")
		{
			Test::EditorTestFixture fixture;
			auto engine = EngineContext::Create({ .EngineResourcesDirectory = Test::GetRepositoryRoot() / "Resources", .RegisterTypes = &RegisterEditorMethodTypes });
			REQUIRE(engine);
			auto context = EditorContext::Create(**engine, { .IdGeneratorState = Test::EditorTestIdState });
			REQUIRE(context);
			EditorContext& editor = **context;
			const auto created = ProjectManager::CreateProject({ .Directory = fixture.GetProjectRoot(), .Name = "TestProject", .Template = ProjectTemplate::Basic3D, .TemplatesDirectory = Test::GetRepositoryRoot() / "Resources/Templates/Projects" }, editor.GetTypeRegistry());
			REQUIRE(created);
			auto opened = ProjectManager::OpenProject(created->ProjectFile, {}, editor.GetTypeRegistry());
			REQUIRE(opened);
			REQUIRE(editor.OpenProject(std::move(*opened)));
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report);
			CHECK(report->ErrorCount == 0);
			for (const auto& diagnostic : report->Diagnostics)
			{
				INFO(diagnostic.Code, ": ", diagnostic.Message);
				CHECK(diagnostic.Code != RenderNoLightingCode);
				CHECK(diagnostic.Code != RenderSpotShadowBudgetCode);
			}
		}

		TEST_CASE("ProjectValidator: GetCodes lists the M11 physics codes right after PREFAB_MISSING_ASSET")
		{
			const std::span<const std::string_view> codes = ProjectValidator::GetCodes();
			const auto prefab = std::find(codes.begin(), codes.end(), PrefabMissingAssetCode);
			REQUIRE(prefab != codes.end());
			// §13.7 lists the physics codes right after PREFAB_MISSING_ASSET, in PhysicsDiagnosticCodes' order.
			REQUIRE(static_cast<size_t>(codes.end() - prefab) > PhysicsDiagnosticCodes.size());
			for (size_t index = 0; index < PhysicsDiagnosticCodes.size(); ++index)
			{
				CAPTURE(std::string(PhysicsDiagnosticCodes[index]));
				CHECK(*(prefab + 1 + static_cast<std::ptrdiff_t>(index)) == PhysicsDiagnosticCodes[index]);
			}
		}

		// M11: the physics checks of Scene/PhysicsValidation.h through project.validate (Docs/Decisions/0014-m11-decisions.md
		// decision 15): the diagnostics of the open scene under their codes, and the fix of PHYSICS_ADJACENT_STATIC_BODIES.
		TEST_CASE("ProjectValidator: physics diagnostics of the open scene are reported under their codes")
		{
			Test::EditorTestFixture fixture("ValidatorPhysics");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Physics problems");
				const Entity locked = editor.GetScene().CreateEntity("Locked");
				const Json body = ParseValidatorJson(R"({"Type":"Dynamic","LockTranslation":[true,true,true],"LockRotation":[true,true,true]})");
				REQUIRE(ComponentAccess::AddComponent(locked, "RigidBody", &body).has_value());
				REQUIRE(ComponentAccess::AddComponent(locked, "BoxCollider", nullptr).has_value());
				const Entity stray = editor.GetScene().CreateEntity("Stray");
				const Json strayBody = ParseValidatorJson(R"({"Layer":"NoSuchLayer"})");
				REQUIRE(ComponentAccess::AddComponent(stray, "RigidBody", &strayBody).has_value());
				REQUIRE(ComponentAccess::AddComponent(stray, "SphereCollider", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* locked = FindDiagnostic(*report, PhysicsAllDofsLockedCode);
			REQUIRE(locked != nullptr);
			CHECK(locked->Severity == DiagnosticSeverity::Error);
			CHECK(locked->Entity == editor.GetScene().FindEntityByPath("/Locked").GetUUID().ToString());
			CHECK(locked->Component == "RigidBody");
			CHECK(locked->File == "Assets/Scenes/Main.scene");
			CHECK_FALSE(locked->AutoFixable);
			const ProjectDiagnostic* layer = FindDiagnostic(*report, PhysicsUnknownLayerCode);
			REQUIRE(layer != nullptr);
			CHECK(layer->Field == "Layer");
		}

		// M37 (Scene/PhysicsJoints.h, Docs/Decisions/0054-m37-joints.md decision 9): the joint composition's diagnostics.
		TEST_CASE("ProjectValidator: PHYSICS_JOINT_INVALID reports a joint without a body, with equal limits or with a zero axis")
		{
			Test::EditorTestFixture fixture("ValidatorJoints");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const auto addBody = [&editor](std::string_view name, std::string_view joint, std::string_view fields)
			{
				const Entity entity = editor.GetScene().CreateEntity(name);
				const Json body = ParseValidatorJson(R"({"Type":"Dynamic"})");
				REQUIRE(ComponentAccess::AddComponent(entity, "RigidBody", &body).has_value());
				REQUIRE(ComponentAccess::AddComponent(entity, "BoxCollider", nullptr).has_value());
				const Json value = ParseValidatorJson(fields);
				REQUIRE(ComponentAccess::AddComponent(entity, joint, &value).has_value());
			};
			{
				SceneEdit edit(editor, "Joints");
				const Entity loose = editor.GetScene().CreateEntity("Loose");
				REQUIRE(ComponentAccess::AddComponent(loose, "FixedJoint", nullptr).has_value());
				addBody("Locked", "HingeJoint", R"({"UseLimits":true,"LowerAngle":0,"UpperAngle":0})");
				addBody("Pointless", "SliderJoint", R"({"Axis":[0,0,0]})");
				addBody("Door", "HingeJoint", R"({"Axis":[0,1,0],"UseLimits":true})");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::map<std::string, const ProjectDiagnostic*> joints;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == PhysicsJointInvalidCode)
					joints.emplace(diagnostic.Entity, &diagnostic);
			}
			REQUIRE(joints.size() == 3);
			const auto check = [&editor, &joints](std::string_view path, std::string_view component, std::string_view field)
			{
				CAPTURE(path);
				const auto found = joints.find(editor.GetScene().FindEntityByPath(path).GetUUID().ToString());
				REQUIRE(found != joints.end());
				const ProjectDiagnostic& diagnostic = *found->second;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Error);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == component);
				CHECK(diagnostic.Field == field);
				CHECK(diagnostic.File == "Assets/Scenes/Main.scene");
			};
			check("/Loose", "FixedJoint", "");
			check("/Locked", "HingeJoint", "UpperAngle");
			check("/Pointless", "SliderJoint", "Axis");
			CHECK_FALSE(joints.contains(editor.GetScene().FindEntityByPath("/Door").GetUUID().ToString()));
		}

		// M44 (Scene/PhysicsMassValidation.h, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): a MassProperties on a Static,
		// a Kinematic and a trigger body, and on a Dynamic RigidBody that makes no body, is reported once each; a Dynamic body's
		// and a disabled entity's are not.
		TEST_CASE("ProjectValidator: PHYSICS_MASS_UNUSED reports MassProperties on a body that is not Dynamic")
		{
			Test::EditorTestFixture fixture("ValidatorMassProperties");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const auto addBody = [&editor](std::string_view name, std::string_view body, std::string_view collider)
			{
				Entity entity = editor.GetScene().CreateEntity(name);
				const Json bodyValue = ParseValidatorJson(body);
				REQUIRE(ComponentAccess::AddComponent(entity, "RigidBody", &bodyValue).has_value());
				if (!collider.empty())
				{
					const Json colliderValue = ParseValidatorJson(collider);
					REQUIRE(ComponentAccess::AddComponent(entity, "BoxCollider", &colliderValue).has_value());
				}
				const Json mass = ParseValidatorJson(R"({"CenterOfMassOffset":[0,-0.25,0]})");
				REQUIRE(ComponentAccess::AddComponent(entity, "MassProperties", &mass).has_value());
				return entity;
			};
			{
				SceneEdit edit(editor, "Masses");
				static_cast<void>(addBody("Buggy", R"({"Type":"Dynamic"})", "{}"));
				static_cast<void>(addBody("Wall", R"({"Type":"Static"})", "{}"));
				static_cast<void>(addBody("Lift", R"({"Type":"Kinematic"})", "{}"));
				static_cast<void>(addBody("Zone", R"({"Type":"Dynamic"})", R"({"IsTrigger":true})"));
				static_cast<void>(addBody("Bare", R"({"Type":"Dynamic"})", ""));
				Entity parked = addBody("Parked", R"({"Type":"Static"})", "{}");
				parked.SetActive(false);
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::map<std::string, const ProjectDiagnostic*> masses;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == PhysicsMassUnusedCode)
					CHECK(masses.emplace(diagnostic.Entity, &diagnostic).second);
			}
			const auto reported = [&editor, &masses](std::string_view path)
			{
				return masses.contains(editor.GetScene().FindEntityByPath(path).GetUUID().ToString());
			};
			CHECK(masses.size() == 4);
			CHECK(reported("/Wall"));
			CHECK(reported("/Lift"));
			CHECK(reported("/Zone"));
			CHECK(reported("/Bare"));
			CHECK_FALSE(reported("/Buggy"));
			CHECK_FALSE(reported("/Parked"));
			for (const auto& [entity, diagnostic] : masses)
			{
				CHECK(diagnostic->Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic->AutoFixable);
				CHECK(diagnostic->Component == "MassProperties");
				CHECK(diagnostic->File == "Assets/Scenes/Main.scene");
			}
		}

		// M52 (Scene/CameraTargetValidation.h, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E): a Primary
		// target camera, a raw image naming a camera without a target (or an entity without a camera) and one with both sources
		// are reported, one each; a valid target, a valid raw image and a dangling Camera (ENTITY_DANGLING_REFERENCE's) are not,
		// and the Primary rules leave the target camera out.
		TEST_CASE("ProjectValidator: RENDER_CAMERA_TARGET_INVALID reports a Primary target camera, a raw image's camera without a target and both sources set")
		{
			Test::EditorTestFixture fixture("ValidatorCameraTargets");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			std::string mapId;
			std::string mainId;
			std::string crateId;
			{
				SceneEdit edit(editor, "Targets");
				Entity main = scene.CreateEntity("Main");
				const Json primary = ParseValidatorJson(R"({"Primary":true})");
				REQUIRE(ComponentAccess::AddComponent(main, "Camera", &primary).has_value());
				Entity map = scene.CreateEntity("Map");
				REQUIRE(ComponentAccess::AddComponent(map, "Camera", nullptr).has_value());
				REQUIRE(ComponentAccess::AddComponent(map, "CameraTarget", nullptr).has_value());
				Entity spy = scene.CreateEntity("Spy");
				REQUIRE(ComponentAccess::AddComponent(spy, "Camera", &primary).has_value());
				REQUIRE(ComponentAccess::AddComponent(spy, "CameraTarget", nullptr).has_value());
				Entity crate = scene.CreateEntity("Crate");
				Entity hud = scene.CreateEntity("Hud");
				REQUIRE(ComponentAccess::AddComponent(hud, "UiCanvas", nullptr).has_value());
				mapId = map.GetUUID().ToString();
				mainId = main.GetUUID().ToString();
				crateId = crate.GetUUID().ToString();
				const auto addImage = [&scene, &hud](std::string_view name, const std::string& value)
				{
					Entity image = scene.CreateEntity(name, hud);
					REQUIRE(ComponentAccess::AddComponent(image, "UiRect", nullptr).has_value());
					const Json raw = ParseValidatorJson(value);
					REQUIRE(ComponentAccess::AddComponent(image, "UiRawImage", &raw).has_value());
				};
				addImage("Minimap", std::format(R"({{"Camera":"{}"}})", mapId));
				addImage("Mirror", std::format(R"({{"Camera":"{}"}})", mainId));
				addImage("Box", std::format(R"({{"Camera":"{}"}})", crateId));
				addImage("Doubled", std::format(R"({{"Camera":"{}","Texture":"{}"}})", mapId, BuiltinAssetHandles::WhiteTexture.ToString()));
				addImage("Lost", R"({"Camera":"00000000000052fe"})");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::vector<std::pair<std::string, std::string>> targets; // (entity path, field)
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				// The target camera is left out of the Primary rules: one Primary camera that can render remains.
				CHECK(diagnostic.Code != SceneMultiplePrimaryCamerasCode);
				CHECK(diagnostic.Code != SceneNoPrimaryCameraCode);
				if (diagnostic.Code != RenderCameraTargetInvalidCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.File == "Assets/Scenes/Main.scene");
				const ConstEntity entity = scene.FindEntityByID(*UUID::FromString(diagnostic.Entity));
				targets.emplace_back(scene.GetEntityPath(entity), diagnostic.Field);
			}
			std::ranges::sort(targets);
			const std::vector<std::pair<std::string, std::string>> expected = {
				{ "/Hud/Box", "Camera" },
				{ "/Hud/Doubled", "Texture" },
				{ "/Hud/Mirror", "Camera" },
				{ "/Spy", "" },
			};
			CHECK(targets == expected);
		}

		// M52 (decision 3E): a RenderLayer's undeclared name, and a CameraLayers' undeclared names in one finding naming each
		// once, against the project's RenderLayers.
		TEST_CASE("ProjectValidator: RENDER_LAYER_UNKNOWN reports a layer name the project does not declare")
		{
			Test::EditorTestFixture fixture("ValidatorRenderLayers");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				Result<Scope<ProjectSettingsCommand>> command =
					ProjectSettingsCommand::CreateFromPatch(editor, ParseValidatorJson(R"({"RenderLayers":{"Layers":["Default","Minimap"]}})"), "Set Layers");
				REQUIRE(command.has_value());
				REQUIRE(editor.Execute(std::move(*command)).has_value());
				REQUIRE(editor.GetProject().GetSettings().RenderLayers.Layers.size() == 2);
			}
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Layers");
				const auto addLayer = [&scene](std::string_view name, std::string_view layer)
				{
					Entity entity = scene.CreateEntity(name);
					const Json value = ParseValidatorJson(std::format(R"({{"Layer":"{}"}})", layer));
					REQUIRE(ComponentAccess::AddComponent(entity, "RenderLayer", &value).has_value());
				};
				addLayer("Icons", "Minimap");
				addLayer("Radar", "Radar");
				addLayer("Plain", "Default");
				Entity camera = scene.CreateEntity("Camera");
				const Json primary = ParseValidatorJson(R"({"Primary":true})");
				REQUIRE(ComponentAccess::AddComponent(camera, "Camera", &primary).has_value());
				const Json layers = ParseValidatorJson(R"({"Layers":["Default","Sonar","Minimap","Sonar","Radar"]})");
				REQUIRE(ComponentAccess::AddComponent(camera, "CameraLayers", &layers).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::vector<std::pair<std::string, std::string>> unknown; // (entity path, component)
			std::string cameraMessage;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != RenderLayerUnknownCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				const ConstEntity entity = scene.FindEntityByID(*UUID::FromString(diagnostic.Entity));
				unknown.emplace_back(scene.GetEntityPath(entity), diagnostic.Component);
				if (diagnostic.Component == "CameraLayers")
					cameraMessage = diagnostic.Message;
			}
			std::ranges::sort(unknown);
			const std::vector<std::pair<std::string, std::string>> expected = {
				{ "/Camera", "CameraLayers" },
				{ "/Radar", "RenderLayer" },
			};
			CHECK(unknown == expected);
			// The camera's finding names each undeclared layer once, in its list's order.
			CHECK(cameraMessage.contains("'Sonar', 'Radar'"));
			CHECK_FALSE(cameraMessage.contains("Minimap"));
		}

		// M44 (Scene/PhysicsVehicles.h, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): a vehicle on a Static body, one
		// without wheels and one with a collider on a wheel are reported, one each; a valid one and a disabled one are not.
		TEST_CASE("ProjectValidator: PHYSICS_VEHICLE_INVALID reports a vehicle without a Dynamic body, without wheels or with a collider on a wheel")
		{
			Test::EditorTestFixture fixture("ValidatorVehicles");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const auto addVehicle = [&editor](std::string_view name, std::string_view body, int wheels, bool wheelCollider)
			{
				Entity entity = editor.GetScene().CreateEntity(name);
				const Json bodyValue = ParseValidatorJson(body);
				REQUIRE(ComponentAccess::AddComponent(entity, "RigidBody", &bodyValue).has_value());
				REQUIRE(ComponentAccess::AddComponent(entity, "BoxCollider", nullptr).has_value());
				std::vector<std::string> ids;
				for (int index = 0; index < wheels; ++index)
				{
					Entity wheel = editor.GetScene().CreateEntity(std::format("Wheel{}", index), entity);
					REQUIRE(ComponentAccess::AddComponent(wheel, "VehicleWheel", nullptr).has_value());
					if (wheelCollider)
						REQUIRE(ComponentAccess::AddComponent(wheel, "SphereCollider", nullptr).has_value());
					ids.push_back(wheel.GetUUID().ToString());
				}
				// The first two wheels driven through one differential.
				const Json vehicle = ParseValidatorJson(ids.size() < 2 ? std::string("{}")
																	   : std::format(R"({{"Differentials":[{{"LeftWheel":"{}","RightWheel":"{}"}}]}})", ids[0], ids[1]));
				REQUIRE(ComponentAccess::AddComponent(entity, "WheeledVehicle", &vehicle).has_value());
				return entity;
			};
			{
				SceneEdit edit(editor, "Vehicles");
				static_cast<void>(addVehicle("Buggy", R"({"Type":"Dynamic"})", 4, false));
				static_cast<void>(addVehicle("Statue", R"({"Type":"Static"})", 4, false));
				static_cast<void>(addVehicle("Sled", R"({"Type":"Dynamic"})", 0, false));
				static_cast<void>(addVehicle("Bumpy", R"({"Type":"Dynamic"})", 4, true));
				Entity parked = addVehicle("Parked", R"({"Type":"Static"})", 0, false);
				parked.SetActive(false);
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::map<std::string, const ProjectDiagnostic*> vehicles;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == PhysicsVehicleInvalidCode)
					CHECK(vehicles.emplace(diagnostic.Entity, &diagnostic).second);
			}
			// Each reason's Subject is the composition's (PhysicsVehiclesTests.cpp); here, which vehicles are reported.
			const auto reported = [&editor, &vehicles](std::string_view path)
			{
				return vehicles.contains(editor.GetScene().FindEntityByPath(path).GetUUID().ToString());
			};
			CHECK(vehicles.size() == 3);
			CHECK(reported("/Statue"));
			CHECK(reported("/Sled"));
			CHECK(reported("/Bumpy"));
			CHECK_FALSE(reported("/Buggy"));
			CHECK_FALSE(reported("/Parked"));
			for (const auto& [entity, diagnostic] : vehicles)
			{
				CHECK(diagnostic->Severity == DiagnosticSeverity::Error);
				CHECK_FALSE(diagnostic->AutoFixable);
				CHECK(diagnostic->Component == "WheeledVehicle");
				CHECK(diagnostic->File == "Assets/Scenes/Main.scene");
			}
		}

		// M42 (Scene/PlanarReflectionValidation.h, Docs/Decisions/0059-m42-planar-reflections.md decision 3): a mirror without a
		// drawn mesh, and one whose plane misses its glass, with the axis the glass is thinnest along and its face's Offset,
		// which clears the finding; a mesh too thick for any plane is named so; a glass within 5 cm of its plane after the
		// entity's scale is not reported; a hidden MeshRenderer is checked as a shown one, and a disabled mirror is not.
		TEST_CASE("ProjectValidator: SCENE_STATIC_MOVES reports a static entity that moves every tick")
		{
			// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): one Warning an effectively static entity that a component
			// moves every tick, naming the first such component; Static bodies, NotStatic parts and entities outside every static
			// subtree are not reported.
			Test::EditorTestFixture fixture("ValidatorStaticScenery");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const auto add = [&editor](std::string_view name, std::string_view parent, std::string_view component, std::string_view value)
			{
				const Entity entity = parent.empty() ? editor.GetScene().CreateEntity(name)
													 : editor.GetScene().CreateEntity(name, editor.GetScene().FindEntityByPath(parent));
				if (!component.empty())
				{
					const Json json = ParseValidatorJson(value);
					REQUIRE(ComponentAccess::AddComponent(entity, component, &json).has_value());
				}
				return entity;
			};
			{
				SceneEdit edit(editor, "Island");
				add("Island", "", "Static", "{}");
				add("Rock", "/Island", "RigidBody", R"({"Type":"Static"})");
				add("Crate", "/Island", "RigidBody", R"({"Type":"Dynamic"})");
				add("Lift", "/Island", "RigidBody", R"({"Type":"Kinematic"})");
				add("Walker", "/Island", "CharacterController", "{}");
				add("Dancer", "/Island", "Animator", R"({"RootMotion":"Apply"})");
				add("Statue", "/Island", "Animator", R"({"RootMotion":"None"})");
				// M44's VehicleWheel (appended at its merge): its vehicle's physics writes the wheel's pose every tick it moves.
				add("Wheel", "/Island", "VehicleWheel", "{}");
				// The opt-out: a NotStatic mill whose sail is Kinematic is not reported.
				add("Mill", "/Island", "Static", R"({"Scope":"NotStatic"})");
				add("Sail", "/Island/Mill", "RigidBody", R"({"Type":"Kinematic"})");
				// Outside every static subtree.
				add("Ball", "", "RigidBody", R"({"Type":"Dynamic"})");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::map<std::string, const ProjectDiagnostic*> moving;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == SceneStaticMovesCode)
					CHECK(moving.emplace(diagnostic.Entity, &diagnostic).second);
			}
			CHECK(moving.size() == 5);
			for (const auto& [path, component, field] : { std::tuple<std::string_view, std::string_view, std::string_view>{ "/Island/Crate", "RigidBody", "Type" },
					 { "/Island/Lift", "RigidBody", "Type" }, { "/Island/Walker", "CharacterController", "" }, { "/Island/Dancer", "Animator", "RootMotion" },
					 { "/Island/Wheel", "VehicleWheel", "" } })
			{
				CAPTURE(path);
				const auto found = moving.find(editor.GetScene().FindEntityByPath(path).GetUUID().ToString());
				REQUIRE(found != moving.end());
				const ProjectDiagnostic& diagnostic = *found->second;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == component);
				CHECK(diagnostic.Field == field);
				CHECK(diagnostic.File == "Assets/Scenes/Main.scene");
				CHECK_FALSE(diagnostic.Hint.empty());
			}
		}

		TEST_CASE("ProjectValidator: SCENE_STATIC_MOVES reads a scene file's NotStatic body as not static")
		{
			// M43 (the lead's W43.1 review, finding 1): project.validate loads a scene that is not open into a scratch scene
			// (CheckSceneFile). The loader added a Static default-constructed and copied its Scope in unseen, so a Dynamic body
			// that itself holds Static {NotStatic} under a static root, the opt-out SCENE_STATIC_MOVES' hint gives, was still
			// reported from the file; the same body without the opt-out is.
			Test::EditorTestFixture fixture("ValidatorStaticSceneryFile");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const Scope<Scene> scene = editor.CreateScene("Island");
			const Entity island = scene->CreateEntity("Island");
			island.AddComponent<StaticComponent>();
			const Entity crate = scene->CreateEntity("Crate", island);
			crate.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Dynamic });
			crate.AddComponent<StaticComponent>(StaticComponent{ .Scope = StaticScope::NotStatic });
			const Entity barrel = scene->CreateEntity("Barrel", island);
			barrel.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Dynamic });
			const Result<std::string> text = SceneSerializer::SaveToString(*scene);
			REQUIRE(text.has_value());
			const Result<VfsPath> path = VfsPath::Create("project", "Assets/Scenes/Island.scene");
			REQUIRE(path.has_value());
			REQUIRE(editor.WriteProjectFile(*path, std::as_bytes(std::span(text->data(), text->size()))).has_value());
			REQUIRE(editor.GetScenePath() != std::optional<VfsPath>(*path));

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			std::vector<std::string> reported;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != SceneStaticMovesCode)
					continue;
				CHECK(diagnostic.File == "Assets/Scenes/Island.scene");
				reported.push_back(diagnostic.Entity);
			}
			CHECK(reported == std::vector<std::string>{ barrel.GetUUID().ToString() });
		}

		TEST_CASE("ProjectValidator: RENDER_REFLECTION_INVALID reports a mirror without a mesh or off its glass, with the glass's axis")
		{
			Test::EditorTestFixture fixture("ValidatorPlanarReflections");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const auto addMirror = [&editor](std::string_view name, std::string_view mesh, std::string_view transform, std::string_view reflection)
			{
				const Entity entity = editor.GetScene().CreateEntity(name);
				if (!transform.empty())
					REQUIRE(ComponentAccess::PatchComponentJson(entity, "Transform", ParseValidatorJson(transform)).has_value());
				if (!mesh.empty())
				{
					const Json renderer = ParseValidatorJson(std::format(R"({{"Mesh":"{}"}})", mesh));
					REQUIRE(ComponentAccess::AddComponent(entity, "MeshRenderer", &renderer).has_value());
				}
				const Json value = ParseValidatorJson(reflection);
				REQUIRE(ComponentAccess::AddComponent(entity, "PlanarReflection", &value).has_value());
			};
			const std::string quad = BuiltinAssetHandles::QuadMesh.ToString();
			const std::string cube = BuiltinAssetHandles::CubeMesh.ToString();
			{
				SceneEdit edit(editor, "Mirrors");
				addMirror("Bare", "", "", "{}");
				addMirror("Unmeshed", "", "", "{}");
				REQUIRE(ComponentAccess::AddComponent(editor.GetScene().FindEntityByPath("/Unmeshed"), "MeshRenderer", nullptr).has_value());
				addMirror("Sideways", quad, "", R"({"Normal":[0,1,0]})");
				addMirror("Glass", quad, R"({"Scale":[2.5,3.15,1]})", "{}");
				addMirror("Slab", cube, R"({"Scale":[2,2,0.04]})", R"({"Offset":0.5})");
				addMirror("Block", cube, R"({"Scale":[2,2,0.5]})", R"({"Normal":[0,0,-1],"Offset":0.5})");
				// A slab thin along Y whose Normal names Z, and the same slab with the hint's Normal and Offset applied.
				addMirror("WrongAxis", cube, R"({"Scale":[2,0.04,2]})", "{}");
				addMirror("HintApplied", cube, R"({"Scale":[2,0.04,2]})", R"({"Normal":[0,1,0],"Offset":0.5})");
				// The Sideways quad's mirror twice more: behind a hidden MeshRenderer, and on a disabled entity.
				addMirror("Hidden", quad, "", R"({"Normal":[0,1,0]})");
				const Entity hidden = editor.GetScene().FindEntityByPath("/Hidden");
				REQUIRE(ComponentAccess::PatchComponentJson(hidden, "MeshRenderer", ParseValidatorJson(R"({"Visible":false})")).has_value());
				addMirror("Disabled", quad, "", R"({"Normal":[0,1,0]})");
				editor.GetScene().FindEntityByPath("/Disabled").SetActive(false);
				// M47 (Docs/Decisions/0065-m47-water.md decision 3, W47.3): a Water's mirror is its base plane, which needs no mesh.
				addMirror("Lake", "", "", "{}");
				REQUIRE(ComponentAccess::AddComponent(editor.GetScene().FindEntityByPath("/Lake"), "Water", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::map<std::string, const ProjectDiagnostic*> mirrors;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == RenderReflectionInvalidCode)
					CHECK(mirrors.emplace(diagnostic.Entity, &diagnostic).second);
			}
			CHECK(mirrors.size() == 6);
			CHECK_FALSE(mirrors.contains(editor.GetScene().FindEntityByPath("/Lake").GetUUID().ToString()));
			const auto check = [&editor, &mirrors](std::string_view path, std::string_view component, std::string_view field) -> const ProjectDiagnostic*
			{
				CAPTURE(path);
				const auto found = mirrors.find(editor.GetScene().FindEntityByPath(path).GetUUID().ToString());
				REQUIRE(found != mirrors.end());
				const ProjectDiagnostic& diagnostic = *found->second;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == component);
				CHECK(diagnostic.Field == field);
				CHECK(diagnostic.File == "Assets/Scenes/Main.scene");
				return &diagnostic;
			};
			check("/Bare", "PlanarReflection", "");
			check("/Unmeshed", "MeshRenderer", "Mesh");
			// The Quad lies in its XY plane: the finding names local Z, its own Normal's sign kept where it has one.
			CHECK(check("/Sideways", "PlanarReflection", "Normal")->Hint.find("Normal (0, 0, 1), Offset 0)") != std::string::npos);
			// A thick block: 0.5 m even along its thinnest axis, so no plane on a face holds it.
			const std::string& block = check("/Block", "PlanarReflection", "Normal")->Hint;
			CHECK(block.find("0.5 m thick even along local Z") != std::string::npos);
			CHECK(block.find("Offset") == std::string::npos);
			// The slab's face on its thinnest axis, Y, which the HintApplied twin follows and is not reported.
			const std::string& wrongAxis = check("/WrongAxis", "PlanarReflection", "Normal")->Hint;
			CHECK(wrongAxis.find("thinnest along local Y (Normal (0, 1, 0), Offset 0.5)") != std::string::npos);
			CHECK_FALSE(mirrors.contains(editor.GetScene().FindEntityByPath("/HintApplied").GetUUID().ToString()));
			CHECK(check("/Hidden", "PlanarReflection", "Normal")->Hint.find("Normal (0, 0, 1), Offset 0)") != std::string::npos);
			CHECK_FALSE(mirrors.contains(editor.GetScene().FindEntityByPath("/Disabled").GetUUID().ToString()));
			CHECK_FALSE(mirrors.contains(editor.GetScene().FindEntityByPath("/Glass").GetUUID().ToString()));
			// A 4 cm slab whose front face carries the plane lies within 5 cm of it once scaled.
			CHECK_FALSE(mirrors.contains(editor.GetScene().FindEntityByPath("/Slab").GetUUID().ToString()));
		}

		TEST_CASE("ProjectValidator: fixing PHYSICS_ADJACENT_STATIC_BODIES adds a Static RigidBody to the common parent in one undo step")
		{
			Test::EditorTestFixture fixture("ValidatorAdjacentStatic");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Track");
				const Entity track = editor.GetScene().CreateEntity("Track");
				for (const std::string_view translation : { R"({"Translation":[0,0,0]})", R"({"Translation":[1,0,0]})" })
				{
					const Entity piece = editor.GetScene().CreateEntity("Piece", track);
					const Json transform = ParseValidatorJson(translation);
					REQUIRE(ComponentAccess::PatchComponentJson(piece, "Transform", transform).has_value());
					REQUIRE(ComponentAccess::AddComponent(piece, "BoxCollider", nullptr).has_value());
				}
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* adjacent = FindDiagnostic(*report, PhysicsAdjacentStaticBodiesCode);
			REQUIRE(adjacent != nullptr);
			CHECK(adjacent->Severity == DiagnosticSeverity::Warning);
			CHECK(adjacent->AutoFixable);

			const size_t undoCount = editor.GetHistory().GetUndoCount();
			const Result<FixReport> fixed =
				ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = false, .IdsOrCodes = { std::string(PhysicsAdjacentStaticBodiesCode) } });
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK(fixed->Fixed == std::vector<std::string>{ adjacent->Id });
			CHECK(FindDiagnostic(fixed->After, PhysicsAdjacentStaticBodiesCode) == nullptr);
			CHECK(editor.GetHistory().GetUndoCount() == undoCount + 1);
			const Result<Json> body = ComponentAccess::GetComponentJson(editor.GetScene().FindEntityByPath("/Track"), "RigidBody");
			REQUIRE(body.has_value());
			CHECK((*body)["Type"] == Json("Static"));
			REQUIRE(editor.GetHistory().Undo(editor) == 1u);
			CHECK_FALSE(ComponentAccess::GetComponentJson(editor.GetScene().FindEntityByPath("/Track"), "RigidBody").has_value());
		}

		TEST_CASE("ProjectValidator: fixing nested adjacent groups gives only the outermost common parent a RigidBody")
		{
			// Level holds two groups of two touching pieces, and the groups touch each other: the groups' pairs name the groups,
			// the pair across them names Level. One Static RigidBody on Level makes all four pieces one compound.
			Test::EditorTestFixture fixture("ValidatorNestedAdjacent");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Level");
				Scene& scene = editor.GetScene();
				const Entity level = scene.CreateEntity("Level");
				float x = 0.0f;
				for (const std::string_view group : { "GroupA", "GroupB" })
				{
					const Entity parent = scene.CreateEntity(group, level);
					for (int index = 0; index < 2; ++index, x += 1.0f)
					{
						const Entity piece = scene.CreateEntity("Piece", parent);
						Json transform = Json::object();
						transform["Translation"] = Json::array({ x, 0.0f, 0.0f });
						REQUIRE(ComponentAccess::PatchComponentJson(piece, "Transform", transform).has_value());
						REQUIRE(ComponentAccess::AddComponent(piece, "BoxCollider", nullptr).has_value());
					}
				}
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			std::vector<std::string> adjacent;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == PhysicsAdjacentStaticBodiesCode)
				{
					CHECK(diagnostic.AutoFixable);
					adjacent.push_back(diagnostic.Id);
				}
			}
			REQUIRE(adjacent.size() == 3);

			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = true, .IdsOrCodes = {} });
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK(fixed->Fixed.size() == 3);
			CHECK(FindDiagnostic(fixed->After, PhysicsAdjacentStaticBodiesCode) == nullptr);
			const Scene& scene = editor.GetScene();
			const Result<Json> body = ComponentAccess::GetComponentJson(scene.FindEntityByPath("/Level"), "RigidBody");
			REQUIRE(body.has_value());
			CHECK((*body)["Type"] == Json("Static"));
			CHECK_FALSE(scene.FindEntityByPath("/Level/GroupA").HasComponent<RigidBodyComponent>());
			CHECK_FALSE(scene.FindEntityByPath("/Level/GroupB").HasComponent<RigidBodyComponent>());
		}

		TEST_CASE("ProjectValidator: physics diagnostics of a scene file that is not open are reported without a fix")
		{
			Test::EditorTestFixture fixture("ValidatorPhysicsFile");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Track");
				const Entity track = editor.GetScene().CreateEntity("Track");
				for (const std::string_view translation : { R"({"Translation":[0,0,0]})", R"({"Translation":[1,0,0]})" })
				{
					const Entity piece = editor.GetScene().CreateEntity("Piece", track);
					const Json transform = ParseValidatorJson(translation);
					REQUIRE(ComponentAccess::PatchComponentJson(piece, "Transform", transform).has_value());
					REQUIRE(ComponentAccess::AddComponent(piece, "BoxCollider", nullptr).has_value());
				}
				REQUIRE(edit.Commit().has_value());
			}
			// The track goes into a second scene file; the open scene loses it again.
			const std::span<const UUID> pieces = editor.GetScene().FindEntityByPath("/Track").GetChildren();
			REQUIRE(pieces.size() == 2);
			const std::string first = pieces[0].ToString();
			const std::string second = pieces[1].ToString();
			const Result<std::string> saved = SceneSerializer::SaveToString(editor.GetScene());
			REQUIRE(saved.has_value());
			WriteValidatorFile(editor, "Assets/Scenes/Track.scene", *saved);
			REQUIRE(editor.GetHistory().Undo(editor) == 1u);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report.has_value());
			INFO(DescribeDiagnostics(*report));
			CHECK(FindFileDiagnostic(*report, "Assets/Scenes/Main.scene", PhysicsAdjacentStaticBodiesCode) == nullptr);
			const ProjectDiagnostic* adjacent = FindFileDiagnostic(*report, "Assets/Scenes/Track.scene", PhysicsAdjacentStaticBodiesCode);
			REQUIRE(adjacent != nullptr);
			CHECK(adjacent->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(adjacent->AutoFixable);
			// On the piece first in canonical order; the id is made from the file, that piece and the other one (the subject),
			// so it is the same in every run.
			CHECK(adjacent->Entity == first);
			CHECK(adjacent->Id == ProjectValidator::MakeDiagnosticId(PhysicsAdjacentStaticBodiesCode, "Assets/Scenes/Track.scene", first, "", "", second));
		}

		// M12 (Docs/Decisions/0015-m12-decisions.md decision 12; Architecture §10.2, §13.7): the audio codes of
		// Scene/AudioSystem.h (FindAudioSceneIssues), reported and fixed by the validator and listed by GetCodes.

		TEST_CASE("ProjectValidator: several primary audio listeners are reported and fixed keeping the first")
		{
			Test::EditorTestFixture fixture("ValidatorListeners");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Listeners");
				for (const std::string_view name : { "EarA", "EarB", "EarC" })
				{
					const Entity listener = editor.GetScene().CreateEntity(name);
					REQUIRE(ComponentAccess::AddComponent(listener, "AudioListener", nullptr).has_value());
				}
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			std::vector<const ProjectDiagnostic*> listeners;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == AudioMultiplePrimaryListenersCode)
					listeners.push_back(&diagnostic);
			}
			REQUIRE(listeners.size() == 2);
			CHECK(listeners[0]->Severity == DiagnosticSeverity::Warning);
			CHECK(listeners[0]->AutoFixable);
			CHECK(listeners[0]->Component == "AudioListener");
			CHECK(listeners[0]->Field == "Primary");
			CHECK(std::find(ProjectValidator::GetCodes().begin(), ProjectValidator::GetCodes().end(), AudioMultiplePrimaryListenersCode)
				!= ProjectValidator::GetCodes().end());

			const FixSelection selection{ .All = false, .IdsOrCodes = { std::string(AudioMultiplePrimaryListenersCode) } };
			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, selection);
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK(fixed->Fixed.size() == 2);
			CHECK(FindDiagnostic(fixed->After, AudioMultiplePrimaryListenersCode) == nullptr);
			for (const auto& [name, primary] : { std::pair<std::string_view, bool>{ "/EarA", true }, { "/EarB", false }, { "/EarC", false } })
			{
				CAPTURE(std::string(name));
				const Result<Json> listener = ComponentAccess::GetComponentJson(editor.GetScene().FindEntityByPath(name), "AudioListener");
				REQUIRE(listener.has_value());
				CHECK((*listener)["Primary"] == Json(primary));
			}
			// One undo step restores both.
			REQUIRE(editor.GetHistory().Undo(editor) == 1u);
			const Result<ValidationReport> undone = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(undone.has_value());
			CHECK(FindDiagnostic(*undone, AudioMultiplePrimaryListenersCode) != nullptr);
		}

		TEST_CASE("ProjectValidator: spatial audio sources without a listener or a camera are AUDIO_NO_LISTENER")
		{
			Test::EditorTestFixture fixture("ValidatorNoListener");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				SceneEdit edit(editor, "Speaker");
				const Entity speaker = editor.GetScene().CreateEntity("Speaker");
				REQUIRE(ComponentAccess::AddComponent(speaker, "AudioSource", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			const ProjectDiagnostic* noListener = FindDiagnostic(*report, AudioNoListenerCode);
			REQUIRE(noListener != nullptr);
			CHECK(noListener->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(noListener->AutoFixable);
			CHECK(noListener->File == "Assets/Scenes/Main.scene");
			CHECK_FALSE(noListener->Hint.empty());
		}

		TEST_CASE("ProjectValidator: every code has a severity, a description and a fix statement")
		{
			const auto codes = ProjectValidator::GetCodes();
			const auto infos = ProjectValidator::GetCodeInfos();
			REQUIRE(infos.size() == codes.size());
			for (size_t index = 0; index < codes.size(); ++index)
			{
				CAPTURE(codes[index]);
				CHECK(infos[index].Code == codes[index]);
				CHECK((infos[index].Severity == "Error" || infos[index].Severity == "Warning" || infos[index].Severity == "Warning; Error at the limit"
					|| infos[index].Severity == "Error; Warning for a Luau lint warning"));
				CHECK(infos[index].Description.find_first_not_of(" \t") != std::string_view::npos);
				CHECK(infos[index].Fix.find_first_not_of(" \t") != std::string_view::npos);
			}
			const auto limit = std::ranges::find(infos, std::string_view("PHYSICS_LIMIT_EXCEEDED"), &ValidationCodeInfo::Code);
			REQUIRE(limit != infos.end());
			CHECK(limit->Severity == "Warning; Error at the limit");
			const auto adjacent = std::ranges::find(infos, std::string_view("PHYSICS_ADJACENT_STATIC_BODIES"), &ValidationCodeInfo::Code);
			REQUIRE(adjacent != infos.end());
			CHECK(adjacent->AutoFixable);
		}

		// Docs/Decisions/0027-m17-contract.md: project.validate reports a Luau lint warning as SCRIPT_TYPE_ERROR with severity
		// Warning (here SameLineStatement: two statements on one line), so the code's documented severity (Validation.md, the
		// game-debugging skill's table) names both severities, as PHYSICS_LIMIT_EXCEEDED's does.
		TEST_CASE("ProjectValidator: a Luau lint warning is a SCRIPT_TYPE_ERROR warning, as the code's documented severity says")
		{
			Test::EditorTestFixture fixture("ValidatorLintWarning");
			fixture.CreateAndOpenProject();
			auto& editor = fixture.GetEditor();
			REQUIRE(editor.GetScriptService() != nullptr);
			WriteValidatorFile(editor, "Assets/Clamp.luau", "local function clamp(value: number): number\n\tif value < 0 then value = 0 return value end\n\treturn value\nend\nreturn clamp\n");
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), (report ? std::string() : report.error().ToString()));
			INFO(DescribeDiagnostics(*report));
			const auto* warning = FindFileDiagnostic(*report, "Assets/Clamp.luau", "SCRIPT_TYPE_ERROR");
			REQUIRE(warning != nullptr);
			CHECK(warning->Severity == DiagnosticSeverity::Warning);
			CHECK(warning->Line == 2);
			CHECK(warning->Message.find("same line") != std::string::npos);
			CHECK(std::ranges::none_of(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.File == "Assets/Clamp.luau" && diagnostic.Severity == DiagnosticSeverity::Error;
			}));
			const auto infos = ProjectValidator::GetCodeInfos();
			const auto type = std::ranges::find(infos, std::string_view("SCRIPT_TYPE_ERROR"), &ValidationCodeInfo::Code);
			REQUIRE(type != infos.end());
			CHECK(type->Severity == "Error; Warning for a Luau lint warning");
			CHECK(type->Description.find("lint warning") != std::string_view::npos);
		}

		// M15 (Docs/Decisions/0024-m15-contract.md decision 6, stream B): the suite rule Validate and testing exports share.
		TEST_CASE("ProjectValidator: CheckTestSuites reports a non-suite script and a scene that is not a registered scene")
		{
			Test::EditorTestFixture fixture("ValidatorSuites");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene("Assets/Scenes/Main.scene");
			auto& editor = fixture.GetEditor();
			REQUIRE(editor.GetScriptService() != nullptr);
			WriteValidatorFile(editor, "Assets/Tests/Main.test.luau",
				"--!strict\nreturn Test.Suite(\"Main\", function()\n\tTest.Case(\"passes\", function() end)\nend)\n");
			WriteValidatorFile(editor, "Assets/Plain.luau", "--!strict\nlocal Plain = {}\nreturn Script.Define(\"Plain\", Plain)\n");
			WriteValidatorFile(editor, "Assets/Notes.txt", "not a scene");
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const Json suite = Json{ { "Script", "Assets/Tests/Main.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" } };
			const Json plain = Json{ { "Script", "Assets/Plain.luau" }, { "Scene", "Assets/Scenes/Main.scene" } };
			const Json notAScene = Json{ { "Script", "Assets/Tests/Main.test.luau" }, { "Scene", "Assets/Notes.txt" } };
			const Json emptyScene = Json{ { "Script", "Assets/Tests/Main.test.luau" }, { "Scene", "" } };
			auto settings = ProjectSettingsCommand::CreateFromPatch(editor,
				Json{ { "Testing", Json{ { "Suites", Json::array({ suite, plain, notAScene, emptyScene }) } } } }, "Suites");
			REQUIRE(settings);
			REQUIRE(editor.Execute(std::move(*settings)));

			const auto diagnostics = ProjectValidator::CheckTestSuites(editor);
			REQUIRE_MESSAGE(diagnostics.has_value(), diagnostics.error().ToString());
			REQUIRE(diagnostics->size() == 2);
			CHECK((*diagnostics)[0].Code == "TEST_SUITE_INVALID");
			CHECK((*diagnostics)[0].Field == "Testing.Suites[1]");
			CHECK((*diagnostics)[0].Severity == DiagnosticSeverity::Error);
			CHECK((*diagnostics)[1].Code == "TEST_SUITE_INVALID");
			CHECK((*diagnostics)[1].Field == "Testing.Suites[2]");
			CHECK((*diagnostics)[1].Message.find("Assets/Notes.txt") != std::string::npos);

			// Validate reports exactly these suite diagnostics.
			const auto report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(report.has_value());
			CHECK(std::ranges::count_if(report->Diagnostics, [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.Code == "TEST_SUITE_INVALID";
			}) == 2);
		}

		// Docs/Decisions/0031-m20-contract.md decision 16: project.validate's project scope checks every open scene as it is in
		// memory instead of its file; a problem of a scene other than the addressed one is reported against that scene's file
		// and is not auto-fixable, since the fixes edit the addressed scene. Its hint names a fix that works for that kind of
		// scene: the scene target for another open scene (scene.open refuses a path that is already open), scene.open for a
		// scene file no tab holds, and the fix itself once the scene target addresses the scene.
		TEST_CASE("ProjectValidator: the project scope reads every open scene in memory")
		{
			Test::AutomationFixture setup("OpenScenesValidate");
			EditorContext& editor = setup.GetEditor();
			const OpenSceneId main = editor.GetActiveSceneId();
			static_cast<void>(AddValidatorOpenScene(editor, "Assets/Scenes/Second.scene"));
			const Json camera{ { "Camera", Json{ { "Primary", true } } } };
			REQUIRE(setup.Call("entity.create", Json{ { "name", "First" }, { "components", camera } }));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Other" }, { "components", camera } }));
			REQUIRE(editor.ActivateScene(main).has_value());
			// The diagnostic of Second's two Primary cameras in a report of project.validate with `params`.
			const auto cameras = [&setup](const Json& params)
			{
				const Result<Json> report = setup.Call("project.validate", params);
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				for (const Json& diagnostic : (*report)["diagnostics"])
				{
					if (diagnostic["code"] == Json("SCENE_MULTIPLE_PRIMARY_CAMERAS") && diagnostic["file"] == Json("Assets/Scenes/Second.scene"))
						return diagnostic;
				}
				FAIL("project.validate reports Second's two Primary cameras");
				return Json();
			};
			const auto hint = [](const Json& diagnostic)
			{
				return JsonReader(diagnostic["hint"]).ReadString().value_or(std::string());
			};

			const Json open = cameras(Json{ { "scope", "Project" } });
			CHECK(open["autoFixable"] == Json(false));
			CHECK(hint(open).contains("Assets/Scenes/Second.scene"));
			CHECK_FALSE(hint(open).contains("scene.open"));
			// The file itself holds no camera: the report came from the scene in memory.
			const Result<std::string> file = FileSystem::ReadText(setup.GetEditorFixture().GetProjectRoot() / "Assets/Scenes/Second.scene");
			REQUIRE(file.has_value());
			CHECK_FALSE(file->contains("Camera"));

			// The scene target makes the scene the addressed one, where the problem is fixable.
			const Json target{ { "scope", "Project" }, { "scene", "Assets/Scenes/Second.scene" } };
			const Json addressed = cameras(target);
			CHECK(addressed["autoFixable"] == Json(true));
			CHECK(hint(addressed) != hint(open));

			// Saved and closed, the scene is a file no tab holds, which scene.open opens to fix it.
			REQUIRE(setup.Call("scene.save", Json{ { "scene", "Assets/Scenes/Second.scene" } }));
			REQUIRE(setup.Call("scene.close", Json{ { "scene", "Assets/Scenes/Second.scene" } }));
			const Json closed = cameras(Json{ { "scope", "Project" } });
			CHECK(closed["autoFixable"] == Json(false));
			CHECK(hint(closed).contains("scene.open"));
			CHECK(hint(closed) != hint(open));

			// Open again beside Main, the fix the hint names applies there.
			REQUIRE(setup.Call("scene.open", Json{ { "path", "Assets/Scenes/Second.scene" }, { "keepOpen", true } }));
			REQUIRE(editor.ActivateScene(main).has_value());
			const Json reopened = cameras(Json{ { "scope", "Project" } });
			Json fix = target;
			fix["fix"] = Json::array({ reopened["id"] });
			const Result<Json> fixed = setup.Call("project.validate", fix);
			REQUIRE_MESSAGE(fixed.has_value(), fixed.error().ToString());
			CHECK((*fixed)["fixed"] == Json::array({ reopened["id"] }));
			CHECK(editor.GetActiveSceneId() == main);
		}

		// Docs/Decisions/0030-m19-contract.md decision 21 (B-PRUNE-GAME, stream R): with Export.PruneUnreferenced on, every
		// computed Assets.Load of a script the export would package is a SCRIPT_COMPUTED_ASSET_LOAD warning at its line, not
		// fixable, since a pruned export cannot follow it; a literal load is none, a script Export.Exclude leaves out is not
		// read, and with the setting off nothing is reported.
		TEST_CASE("ProjectValidator: with Export.PruneUnreferenced a computed Assets.Load is a SCRIPT_COMPUTED_ASSET_LOAD warning")
		{
			Test::EditorTestFixture fixture("ValidatorComputedLoads");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const std::string_view source = "local name = \"Beep\"\n"
											"local literal = Assets.Load(\"Assets/Audio/Beep.sfx\")\n"
											"local computed = Assets.Load(\"Assets/Audio/\" .. name .. \".sfx\")\n"
											"return { Literal = literal, Computed = computed }\n";
			WriteValidatorFile(editor, "Assets/Loads.luau", source);
			WriteValidatorFile(editor, "Assets/Tests/Loads.luau", source);
			const auto computedLoads = [&editor]()
			{
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				std::vector<ProjectDiagnostic> found;
				for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
				{
					if (diagnostic.Code == ScriptComputedAssetLoadCode)
						found.push_back(diagnostic);
				}
				return found;
			};
			CHECK(computedLoads().empty());

			Result<Scope<ProjectSettingsCommand>> settings = ProjectSettingsCommand::CreateFromPatch(editor,
				ParseValidatorJson(R"({"Export":{"PruneUnreferenced":true}})"), "Prune unreferenced assets");
			REQUIRE_MESSAGE(settings.has_value(), settings.error().ToString());
			REQUIRE(editor.Execute(std::move(*settings)).has_value());
			const std::vector<ProjectDiagnostic> found = computedLoads();
			REQUIRE(found.size() == 1);
			CHECK(found.front().File == "Assets/Loads.luau");
			CHECK(found.front().Line == 3);
			CHECK(found.front().Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(found.front().AutoFixable);
			CHECK(std::ranges::find(ProjectValidator::GetCodes(), ScriptComputedAssetLoadCode) != ProjectValidator::GetCodes().end());
		}

		// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 30, stream T1): TILEMAP_FRAME_OUT_OF_RANGE, appended after M21's
		// C21.1 codes, on each palette entry of a tilemap file whose frame its sheet lacks.
		TEST_CASE("ProjectValidator: TILEMAP_FRAME_OUT_OF_RANGE names each palette entry whose frame its sheet lacks")
		{
			Test::EditorTestFixture fixture("ValidatorTilemapFrames");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			WriteValidatorFile(editor, "Assets/Sprites/Tiles.spritesheet", R"({"Format": "SpriteSheet", "Version": 1, "Texture": null,
				"Frames": [{"Name": "", "Rect": {"X": 0, "Y": 0, "Width": 8, "Height": 8}}, {"Name": "", "Rect": {"X": 8, "Y": 0, "Width": 8, "Height": 8}}],
				"Clips": []})");
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const std::optional<AssetHandle> sheet = editor.GetAssets().Resolve("Assets/Sprites/Tiles.spritesheet");
			REQUIRE(sheet.has_value());
			// Entry 0's frame 1 exists, entry 1's frame 5 does not, entry 2 has no sheet (no issue).
			WriteValidatorFile(editor, "Assets/Tilemaps/Level.tilemap",
				std::format(R"({{"Format": "Tilemap", "Version": 1, "CellSize": [1, 1], "ChunkSize": 1,
				"Palette": [{{"Sheet": "{0}", "Frame": 1, "Solid": true}}, {{"Sheet": "{0}", "Frame": 5, "Solid": true}}, {{"Sheet": null, "Frame": 9, "Solid": false}}],
				"Chunks": [{{"X": 0, "Y": 0, "Tiles": [2]}}]}})",
					sheet->ToString()));
			REQUIRE(editor.GetAssets().Refresh().has_value());

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* frame = FindDiagnostic(*report, TilemapFrameOutOfRangeCode);
			REQUIRE(frame != nullptr);
			CHECK(frame->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(frame->AutoFixable);
			CHECK(frame->File == "Assets/Tilemaps/Level.tilemap");
			CHECK(frame->Field == "Palette[1].Frame");
			CHECK(std::count_if(report->Diagnostics.begin(), report->Diagnostics.end(), [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.Code == TilemapFrameOutOfRangeCode;
			}) == 1);
			// The code is listed right after M21's C21.1 codes.
			const std::span<const std::string_view> codes = ProjectValidator::GetCodes();
			const auto position = [&codes](std::string_view code)
			{
				return std::find(codes.begin(), codes.end(), code) - codes.begin();
			};
			CHECK(position(Physics2DOffPlaneCode) + 1 == position(TilemapFrameOutOfRangeCode));
		}

		// M24 (Docs/Decisions/0035-m24-contract.md decision 5, stream G-D): the graph checks of the validator's own read of a
		// graph source. A graph naming a kind the library lacks and linking a Number output into a Bool input is one
		// GRAPH_INVALID error per issue, at its JSON pointer and naming its node; its import fails for that cause, which this
		// code reports, never a second ASSET_IMPORT_FAILED.
		TEST_CASE("ProjectValidator: a graph that does not validate is a GRAPH_INVALID error per issue, and its failed import no ASSET_IMPORT_FAILED")
		{
			Test::EditorTestFixture fixture("ValidatorGraphInvalid");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const std::string file = "Assets/Scripts/Broken.graph";
			AssetHandle handle{};
			{
				Test::ExpectLog failed(LogLevel::Error, AssetImportFailedCode);
				handle = WriteValidatorGraph(editor, file,
					MakeValidatorGraph("Broken",
						{ { 1, "Event.OnStart" }, { 2, "Flow.Branchh" }, { 3, "Flow.Branch" }, { 4, "Number.Add", R"({"A": 1, "B": 2})" } },
						{ { 1, "Then", 3, "In" }, { 4, "Result", 3, "Condition" } }));
				CHECK_FALSE(editor.GetAssets().Load(handle).has_value());
				editor.GetAssets().WaitIdle();
			}
			// The asset manager holds the failed import, which the validator reports as the graph's own findings instead.
			CHECK(std::ranges::any_of(editor.GetAssets().GetDiagnostics(), [&handle](const AssetDiagnostic& diagnostic)
			{
				return diagnostic.Asset == handle && diagnostic.Code == AssetImportFailedCode;
			}));

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const std::vector<ProjectDiagnostic> invalid = FindFileDiagnostics(*report, file, GraphInvalidCode);
			REQUIRE(invalid.size() == 2);
			std::set<std::string> pointers;
			for (const ProjectDiagnostic& diagnostic : invalid)
			{
				pointers.insert(diagnostic.Field);
				CHECK(diagnostic.Severity == DiagnosticSeverity::Error);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Asset == handle.ToString());
				CHECK_FALSE(diagnostic.Hint.empty());
			}
			CHECK(pointers == std::set<std::string>{ "/Links/1", "/Nodes/1/Kind" });
			const auto unknown = std::ranges::find(invalid, std::string("/Nodes/1/Kind"), &ProjectDiagnostic::Field);
			REQUIRE(unknown != invalid.end());
			CHECK(unknown->Message.contains("node 2"));
			CHECK(FindFileDiagnostic(*report, file, AssetImportFailedCode) == nullptr);
			// A blocking issue leaves the reachability unchecked (graph.read's rule).
			CHECK(FindFileDiagnostic(*report, file, GraphUnreachableNodeCode) == nullptr);
		}

		TEST_CASE("ProjectValidator: a graph source that does not read is GRAPH_INVALID at its line")
		{
			Test::EditorTestFixture fixture("ValidatorGraphUnreadable");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const std::string file = "Assets/Scripts/Torn.graph";
			{
				Test::ExpectLog failed(LogLevel::Error, AssetImportFailedCode);
				const AssetHandle handle = WriteValidatorGraph(editor, file, "{\n\t\"Format\": \"Graph\",\n\t\"Version\": 1,\n\t\"Name\": \n");
				CHECK_FALSE(editor.GetAssets().Load(handle).has_value());
				editor.GetAssets().WaitIdle();
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const std::vector<ProjectDiagnostic> invalid = FindFileDiagnostics(*report, file, GraphInvalidCode);
			REQUIRE(invalid.size() == 1);
			CHECK(invalid.front().Line == 5);
			CHECK(invalid.front().Severity == DiagnosticSeverity::Error);
			CHECK(FindFileDiagnostic(*report, file, AssetImportFailedCode) == nullptr);
		}

		TEST_CASE("ProjectValidator: a graph statement no event's flow reaches is a GRAPH_UNREACHABLE_NODE warning, and a finished graph reports nothing")
		{
			Test::EditorTestFixture fixture("ValidatorGraphUnreachable");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const std::string file = "Assets/Scripts/Stray.graph";
			const AssetHandle handle = WriteValidatorGraph(editor, file,
				MakeValidatorGraph("Stray", { { 1, "Event.OnStart" }, { 2, "Call.Log.Info", R"({"Values": "started"})" }, { 3, "Call.Log.Info", R"({"Values": "never"})" } },
					{ { 1, "Then", 2, "In" } }));
			Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const std::vector<ProjectDiagnostic> unreachable = FindFileDiagnostics(*report, file, GraphUnreachableNodeCode);
			REQUIRE(unreachable.size() == 1);
			CHECK(unreachable.front().Field == "/Nodes/2");
			CHECK(unreachable.front().Message.contains("node 3"));
			CHECK(unreachable.front().Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(unreachable.front().AutoFixable);
			CHECK(unreachable.front().Asset == handle.ToString());
			CHECK(FindFileDiagnostic(*report, file, GraphInvalidCode) == nullptr);

			// Linked into the start event's flow, the graph is finished and reports nothing.
			WriteValidatorGraph(editor, file,
				MakeValidatorGraph("Stray", { { 1, "Event.OnStart" }, { 2, "Call.Log.Info", R"({"Values": "started"})" }, { 3, "Call.Log.Info", R"({"Values": "never"})" } },
					{ { 1, "Then", 2, "In" }, { 2, "Then", 3, "In" } }));
			report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			CHECK(std::ranges::none_of(report->Diagnostics, [&file](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.File == file;
			}));
		}

		// Docs/Decisions/0035-m24-contract.md decision 5 and its review's finding 5: the Scene scope took every script slot's
		// source to the script service's Luau check, which refuses a .graph path, failing the whole report. A slot's source now
		// goes through the script source rule: a .luau to the Luau check, a .graph to the graph checks.
		TEST_CASE("ProjectValidator: the Scene scope checks a scene's graph slots with the graph checks and its Luau slots with the Luau check")
		{
			Test::EditorTestFixture fixture("ValidatorGraphScene");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			REQUIRE(editor.GetScriptService() != nullptr);
			const Result<VfsPath> luauPath = VfsPath::Create("project", "Assets/Scripts/Typed.luau");
			REQUIRE(luauPath.has_value());
			const auto typed = editor.GetScriptService()->Write(*luauPath, "--!strict\nlocal count: number = \"bad\"\nreturn Script.Define(\"Typed\", {})\n");
			REQUIRE_MESSAGE(typed.has_value(), typed.error().ToString());
			const std::string strayFile = "Assets/Scripts/Stray.graph";
			const AssetHandle stray = WriteValidatorGraph(editor, strayFile,
				MakeValidatorGraph("Stray", { { 1, "Event.OnStart" }, { 2, "Call.Log.Info", R"({"Values": "started"})" }, { 3, "Call.Log.Info", R"({"Values": "never"})" } },
					{ { 1, "Then", 2, "In" } }));
			const std::string brokenFile = "Assets/Scripts/Broken.graph";
			AssetHandle broken{};
			{
				// The broken graph's slot loads it during the scene checks; its failed import is logged once, here.
				Test::ExpectLog failed(LogLevel::Error, AssetImportFailedCode);
				broken = WriteValidatorGraph(editor, brokenFile, MakeValidatorGraph("Broken", { { 1, "Event.OnStart" }, { 2, "Flow.Branchh" } }, {}));
				CHECK_FALSE(editor.GetAssets().Load(broken).has_value());
				editor.GetAssets().WaitIdle();
			}
			const Entity holder = editor.GetScene().CreateEntity("Holder");
			ScriptSlot graphSlot;
			graphSlot.Script = TypedAssetHandle<AssetType::Script>(stray);
			ScriptSlot luauSlot;
			luauSlot.Script = TypedAssetHandle<AssetType::Script>(typed->Script);
			holder.AddComponent<ScriptComponent>(ScriptComponent{ { std::move(graphSlot), std::move(luauSlot) } });
			ScriptSlot brokenSlot;
			brokenSlot.Script = TypedAssetHandle<AssetType::Script>(broken);
			editor.GetScene().CreateEntity("Other").AddComponent<ScriptComponent>(ScriptComponent{ { std::move(brokenSlot) } });

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			// The Luau slot's type error, from the Luau check.
			const ProjectDiagnostic* type = FindFileDiagnostic(*report, "Assets/Scripts/Typed.luau", "SCRIPT_TYPE_ERROR");
			REQUIRE(type != nullptr);
			CHECK(type->Line == 2);
			// The graph slots' findings, from the graph checks alone.
			CHECK(FindFileDiagnostics(*report, strayFile, GraphUnreachableNodeCode).size() == 1);
			CHECK(FindFileDiagnostics(*report, brokenFile, GraphInvalidCode).size() == 1);
			for (const std::string& file : { strayFile, brokenFile })
			{
				CAPTURE(file);
				CHECK(std::ranges::all_of(report->Diagnostics, [&file](const ProjectDiagnostic& diagnostic)
				{
					return diagnostic.File != file || diagnostic.Code.starts_with("GRAPH_");
				}));
			}
		}

		// Docs/Decisions/0035-m24-contract.md decisions 5 and 24: a graph's loads are its transpiled text's, scanned as the
		// exporter scans them. A Load whose reference a Text.Concat computes is named at its node; a literal one is not.
		TEST_CASE("ProjectValidator: with Export.PruneUnreferenced a graph's computed Assets.Load is a SCRIPT_COMPUTED_ASSET_LOAD warning at its node")
		{
			Test::EditorTestFixture fixture("ValidatorGraphComputedLoads");
			fixture.CreateAndOpenProject();
			EditorContext& editor = fixture.GetEditor();
			const std::string file = "Assets/Scripts/Loader.graph";
			WriteValidatorGraph(editor, file,
				MakeValidatorGraph("Loader",
					{ { 1, "Event.OnStart" }, { 2, "Call.Assets.Load" }, { 3, "Text.Concat", R"({"A": "Assets/Textures/", "B": "Grey.png"})" }, { 4, "Call.Log.Info" },
						{ 5, "Call.Assets.Load", R"({"reference": "Assets/Textures/Grey.png"})" }, { 6, "Call.Log.Info" } },
					{ { 1, "Then", 4, "In" }, { 2, "Result", 4, "Values" }, { 3, "Result", 2, "reference" }, { 4, "Then", 6, "In" }, { 5, "Result", 6, "Values" } }));
			Result<Scope<ProjectSettingsCommand>> settings = ProjectSettingsCommand::CreateFromPatch(editor,
				ParseValidatorJson(R"({"Export":{"PruneUnreferenced":true}})"), "Prune unreferenced assets");
			REQUIRE_MESSAGE(settings.has_value(), settings.error().ToString());
			REQUIRE(editor.Execute(std::move(*settings)).has_value());

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			CHECK(FindFileDiagnostic(*report, file, GraphInvalidCode) == nullptr);
			const std::vector<ProjectDiagnostic> computed = FindFileDiagnostics(*report, file, ScriptComputedAssetLoadCode);
			REQUIRE(computed.size() == 1);
			CHECK(computed.front().Field == "/Nodes/1");
			CHECK(computed.front().Message.contains("node 2 (Call.Assets.Load)"));
			CHECK(computed.front().Line > 0);
			CHECK(computed.front().Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(computed.front().AutoFixable);
		}
	}

}
